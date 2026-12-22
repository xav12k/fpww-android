/* The process the game runs in: guest memory, the image, the PEB, threads with their TEBs, and the entry point.
 *
 * What it does: main() reserves the 4 GiB guest window, loads FireProWrestlingW.exe at its base, builds the PEB and the
 * main thread (TEB + stack), and calls the entry point. CreateThread starts a host pthread with its own CPU, TEB and
 * guest stack. SuspendThread really stops a thread (Mono's garbage collector stops the world with it and reads the
 * registers with GetThreadContext): a thread inside a Windows call keeps its registers exact and stops when the call
 * ends; one running guest code is stopped by a signal. Also TLS, last error and exit.
 * What it does not do: files, sync objects, memory APIs (hle_k32_*.c), modules (modules.c), exceptions (seh.c).
 */
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "hle.h"
#include "interp.h"
#include "thread.h"

char g_game_dir[1024];
char g_data_dir[1024];                                        /* USF_DATA, or ~/.local/share/fpww */
int g_headless;                                               /* USF_HEADLESS=1: no window shown, no sound */
static uint32_t g_peb, g_cmdline_a, g_cmdline_w;
static pthread_mutex_t tls_lock = PTHREAD_MUTEX_INITIALIZER;
#define NTLS 1088u                                            /* 64 slots in the TEB + 1024 expansion slots */
static uint8_t tls_used[NTLS];
static uint32_t next_tid = 0x100;
Thread *g_threads;
static __thread Thread *self_thread;

extern uint32_t g_image_base, g_entry;
int load_image(CPU *c, const char *host, const char *win);
void callsites_init(void);
void usf_interp_thread(CPU *c);

void usf_log(const char *fmt, ...) {
    if (!usf_log_on) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void hle_fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "usf: FATAL: ");
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, "\n");
    _exit(71);
}

/* TEB fields (x86): 0x00 SEH list, 0x04 stack base, 0x08 stack limit, 0x18 self, 0x20 pid, 0x24 tid, 0x2C static TLS,
 * 0x30 PEB, 0x34 last error, 0xE10 TLS slots[64], 0xF94 TLS expansion slots */
uint32_t teb_of(CPU *c) { return c->fs_base; }
void set_last_error(CPU *c, uint32_t e) { W32(c->fs_base + 0x34u, e); }

static uint32_t new_teb(uint32_t stack_lo, uint32_t stack_hi, uint32_t tid) {
    uint32_t teb = gpages(0, 0x3000);
    W32(teb + 0x00, 0xFFFFFFFFu);
    W32(teb + 0x04, stack_hi);
    W32(teb + 0x08, stack_lo);
    W32(teb + 0x18, teb);
    W32(teb + 0x20, 0x1000);
    W32(teb + 0x24, tid);
    W32(teb + 0x2C, teb + 0x2FF0);                             /* no static TLS in this game */
    W32(teb + 0x30, g_peb);
    W32(teb + 0xF94, teb + 0x1000);
    return teb;
}

CPU *cpu_alloc(void) {
    CPU *c = calloc(1, sizeof(CPU));
    c->fpu_cw = 0x027F;                  /* Windows default: 53-bit precision, round to nearest */
    c->mxcsr = 0x1F80;
    return c;
}

static uint32_t cpu_on_new_stack(CPU *c, uint32_t size, uint32_t *lo_out) {
    uint32_t lo = gpages(0, size), tid = __atomic_fetch_add(&next_tid, 4, __ATOMIC_SEQ_CST);
    if (!lo) hle_fatal("no guest memory for a %u-byte stack", size);
    c->fs_base = new_teb(lo, lo + size, tid);
    c->esp = lo + size - 64u;
    *lo_out = lo;
    return tid;
}

/* a CPU with its own guest stack and TEB, for host threads that call game code (sound, timers) */
static Thread *thread_new(uint32_t stack);
static void thread_list_add(Thread *t);
CPU *cpu_guest_thread_context(uint32_t stack);
CPU *cpu_guest_thread_context(uint32_t stack) {
    Thread *t = thread_new(stack);
    t->started = 1;
    t->th = pthread_self();
    thread_list_add(t);
    self_thread = t;
    t->host_base = __builtin_frame_address(0);
    usf_interp_thread(t->c);
    return t->c;
}

/* ---- threads ---- */
static Thread *thread_new(uint32_t stack) {
    Thread *t = calloc(1, sizeof *t);
    t->w.kind = H_THREAD;
    t->w.manual = 1;
    t->w.refs = 1;
    pthread_cond_init(&t->w.cond, NULL);
    t->c = cpu_alloc();
    t->c->thread = t;
    t->tid = cpu_on_new_stack(t->c, stack, &t->stack_lo);
    t->stack_hi = t->stack_lo + stack;
    return t;
}
static void thread_list_add(Thread *t) {
    pthread_mutex_lock(&g_wlock);
    t->next = g_threads;
    g_threads = t;
    pthread_mutex_unlock(&g_wlock);
}
static void thread_list_remove(Thread *t) {
    pthread_mutex_lock(&g_wlock);
    for (Thread **p = &g_threads; *p; p = &(*p)->next) if (*p == t) { *p = t->next; break; }
    pthread_mutex_unlock(&g_wlock);
}
Thread *thread_self(void) { return self_thread; }

/* ---- stopping a thread ---- */
#define STOP_SIGNAL SIGURG
void thread_park(Thread *t) {
    t->stopped = 1;
    struct timespec d = {0, 20000};
    while (__atomic_load_n(&t->stop_req, __ATOMIC_SEQ_CST)) nanosleep(&d, NULL);
    t->stopped = 0;
}
/* The thread stops in the middle of translated code: the game's registers are in the phone's registers and stack frame,
 * not in CPU, and the garbage collector must see the object pointers among them. All of the phone's registers and the
 * last 16 KB of its stack are copied, as 32-bit words, to the far end of the guest stack, and GetThreadContext reports
 * an esp there: the collector then scans the copy and the whole guest stack (conservatively: extra words do no harm). */
#define STASH_AT 0x2000u
static void stash_host_state(Thread *t, void *ctx) {
    ucontext_t *uc = ctx;
    uint32_t at = t->stack_lo + STASH_AT, *out = (uint32_t *)HOST(at), n = 0;
    if (t->c->esp < at + 0x8000u) return;                     /* hardly any stack left */
#if defined(__aarch64__)
    const uint64_t *reg = (const uint64_t *)uc->uc_mcontext.regs, sp = uc->uc_mcontext.sp;
    int nreg = 31;
#else
    const uint64_t *reg = (const uint64_t *)uc->uc_mcontext.gregs, sp = (uint64_t)uc->uc_mcontext.gregs[REG_RSP] - 128u;
    int nreg = 16;
#endif
    uint64_t base = (uint64_t)(uintptr_t)usf_mem, end = sp + 16384u;
    if (end > (uint64_t)(uintptr_t)t->host_base) end = (uint64_t)(uintptr_t)t->host_base;
    for (int i = 0; i < nreg + (int)((end - (sp & ~7ull)) / 8); i++) {
        uint64_t v = i < nreg ? reg[i] : ((const uint64_t *)(uintptr_t)(sp & ~7ull))[i - nreg];
        if (v >= base && v < base + (1ull << 32)) out[n++] = (uint32_t)(v - base);     /* a pointer into guest memory */
        else { out[n++] = (uint32_t)v; if (v >> 32) out[n++] = (uint32_t)(v >> 32); }
    }
    t->stash = at;
}
static void on_stop(int sig, siginfo_t *si, void *uc) {
    int e = errno;
    Thread *t = self_thread;
    (void)sig; (void)si;
    if (t && t->stop_req && !t->c->in_hle) {
        stash_host_state(t, uc);
        thread_park(t);
        t->stash = 0;
    }
    errno = e;
}
static uint32_t suspend_thread(Thread *t) {
    pthread_mutex_lock(&g_wlock);
    uint32_t prev = (uint32_t)t->suspend++;
    int live = t->started && !t->w.signaled;
    pthread_mutex_unlock(&g_wlock);
    if (prev || !live) return prev;
    __atomic_store_n(&t->stop_req, 1, __ATOMIC_SEQ_CST);
    if (t == self_thread) return prev;                        /* stops when this call ends */
    for (int i = 0; !__atomic_load_n(&t->c->in_hle, __ATOMIC_SEQ_CST) && !t->stopped && !t->w.signaled; i++) {
        if (i % 50 == 0) pthread_kill(t->th, STOP_SIGNAL);
        struct timespec d = {0, 20000};
        nanosleep(&d, NULL);
    }
    return prev;
}
static uint32_t resume_thread(Thread *t) {
    pthread_mutex_lock(&g_wlock);
    uint32_t prev = (uint32_t)t->suspend;
    if (t->suspend > 0) t->suspend--;
    int go = !t->suspend;
    if (go) { __atomic_store_n(&t->stop_req, 0, __ATOMIC_SEQ_CST); pthread_cond_broadcast(&t->w.cond); }
    pthread_mutex_unlock(&g_wlock);
    return prev;
}

void usf_perf_thread(void);   /* android_perf.c: the fast cores and the frame-time hints (empty off Android) */
static pthread_t main_thread;
/* the main thread's processor time so far, in ms (the statistics line: the game's own work) */
double usf_main_cpu(void);
double usf_main_cpu(void) {
    clockid_t id;
    struct timespec t;
    if (!main_thread || pthread_getcpuclockid(main_thread, &id) || clock_gettime(id, &t)) return 0;
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}
static void *thread_main(void *p) {
    usf_perf_thread();
    Thread *t = p;
    self_thread = t;
    t->host_base = __builtin_frame_address(0);
    usf_interp_thread(t->c);
    pthread_mutex_lock(&g_wlock);
    while (t->suspend) pthread_cond_wait(&t->w.cond, &g_wlock);  /* CREATE_SUSPENDED */
    t->started = 1;
    pthread_mutex_unlock(&g_wlock);
    thread_attach_modules(t->c, 2);
    uint32_t r = guest_call(t->c, t->start, CONV_STDCALL, 1, t->param);
    thread_attach_modules(t->c, 3);
    t->exit_code = r;
    thread_list_remove(t);
    thread_signal_end(t);
    return NULL;
}

uint32_t k32_CreateThread(CPU *c, uint32_t a) {
    uint32_t stack = (ARG(4) & 0x10000u) && ARG(1) ? ARG(1) : ARG(1) > 0x100000u ? ARG(1) : 0x100000u;
    stack = stack < 0x40000u ? 0x40000u : (stack + 0xFFFFu) & ~0xFFFFu;
    (void)c;
    Thread *t = thread_new(stack);
    t->start = ARG(2);
    t->param = ARG(3);
    t->suspend = (ARG(4) & 4u) != 0;     /* CREATE_SUSPENDED */
    uint32_t h = handle_new(H_THREAD, t);
    if (ARG(5)) W32(ARG(5), t->tid);
    thread_list_add(t);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 8u << 20);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int e = pthread_create(&t->th, &at, thread_main, t);
    if (e) hle_fatal("pthread_create: %s", strerror(e));
    usf_log("CreateThread start %08x param %08x -> handle %x tid %x%s\n", t->start, t->param, h, t->tid, t->suspend ? " (suspended)" : "");
    return h;
}

static Thread *thread_of(uint32_t h) {
    if (h == 0xFFFFFFFEu) return self_thread;
    return handle_get(h, H_THREAD);
}
uint32_t k32_SuspendThread(CPU *c, uint32_t a) { (void)c; Thread *t = thread_of(ARG(0)); return t ? suspend_thread(t) : 0xFFFFFFFFu; }
uint32_t k32_ResumeThread(CPU *c, uint32_t a) { (void)c; Thread *t = thread_of(ARG(0)); return t ? resume_thread(t) : 0xFFFFFFFFu; }

void ctx_store(CPU *c, uint32_t p, uint32_t eip);
uint32_t k32_GetThreadContext(CPU *c, uint32_t a) {
    Thread *t = thread_of(ARG(0));
    if (!t) { set_last_error(c, 6); return 0; }
    uint32_t want = R32(ARG(1));
    IFrame *f = t->c->interp;
    uint32_t eip = t->c->in_hle || !f ? R32(t->c->esp) : (uint32_t)(f->cur - usf_mem);
    if ((want & 0x20u) == 0) {                                 /* the caller gave a CONTEXT without extended registers? */
        uint8_t keep[512];
        memcpy(keep, HOST(ARG(1) + 0xCC), 512);
        ctx_store(t->c, ARG(1), eip);
        memcpy(HOST(ARG(1) + 0xCC), keep, 512);
    } else ctx_store(t->c, ARG(1), eip);
    W32(ARG(1), want);
    if (t->stash && t->stopped) W32(ARG(1) + 0xC4, t->stash);  /* Esp: see stash_host_state */
    return 1;
}

uint32_t k32_GetExitCodeThread(CPU *c, uint32_t a) {
    Thread *t = thread_of(ARG(0));
    (void)c;
    if (!t) return 0;
    W32(ARG(1), t->w.signaled ? t->exit_code : 259u /* STILL_ACTIVE */);
    return 1;
}

uint32_t k32_ExitThread(CPU *c, uint32_t a) {
    uint32_t code = ARG(0);
    Thread *t = self_thread;
    if (t) {
        c->in_hle = 0;
        thread_attach_modules(c, 3);
        t->exit_code = code;
        thread_list_remove(t);
        thread_signal_end(t);
    }
    pthread_exit(NULL);
}

uint32_t k32_GetCurrentThreadId(CPU *c, uint32_t a) { (void)a; return R32(c->fs_base + 0x24); }
uint32_t k32_GetCurrentProcessId(CPU *c, uint32_t a) { (void)c; (void)a; return 0x1000; }
uint32_t k32_GetCurrentThread(CPU *c, uint32_t a) { (void)c; (void)a; return 0xFFFFFFFEu; }
uint32_t k32_GetCurrentProcess(CPU *c, uint32_t a) { (void)c; (void)a; return 0xFFFFFFFFu; }
uint32_t k32_OpenThread(CPU *c, uint32_t a) {
    uint32_t h = 0;
    pthread_mutex_lock(&g_wlock);
    for (Thread *t = g_threads; t; t = t->next) if (t->tid == ARG(2)) { t->w.refs++; h = handle_new(H_THREAD, t); break; }
    pthread_mutex_unlock(&g_wlock);
    if (!h) set_last_error(c, 87);
    return h;
}
uint32_t k32_SetThreadPriority(CPU *c, uint32_t a) { (void)c; Thread *t = thread_of(ARG(0)); if (t) t->priority = (int)ARG(1); return 1; }
uint32_t k32_GetThreadPriority(CPU *c, uint32_t a) { (void)c; Thread *t = thread_of(ARG(0)); return t ? (uint32_t)t->priority : 0; }

static void leave(const char *why, uint32_t code) {
    fprintf(stderr, "usf: %s(%u)\n", why, code);
    if (getenv("USF_LOG_EXIT")) { void usf_dump_state(CPU *, uint32_t); if (self_thread) usf_dump_state(self_thread->c, R32(self_thread->c->esp)); }
    fflush(NULL);
    _exit((int)(code & 0xFF));
}
uint32_t k32_ExitProcess(CPU *c, uint32_t a) { (void)c; leave("ExitProcess", ARG(0)); return 0; }
uint32_t k32_TerminateProcess(CPU *c, uint32_t a) {
    if (ARG(0) != 0xFFFFFFFFu) { set_last_error(c, 5); return 0; }
    leave("TerminateProcess", ARG(1));
    return 0;
}

/* ---- TLS and last error ---- */
static uint32_t tls_slot(CPU *c, uint32_t i) { return i < 64 ? c->fs_base + 0xE10u + 4u * i : c->fs_base + 0x1000u + 4u * (i - 64u); }
uint32_t k32_TlsAlloc(CPU *c, uint32_t a) {
    (void)c; (void)a;
    pthread_mutex_lock(&tls_lock);
    for (uint32_t i = 1; i < NTLS; i++)
        if (!tls_used[i]) { tls_used[i] = 1; pthread_mutex_unlock(&tls_lock); return i; }
    pthread_mutex_unlock(&tls_lock);
    return 0xFFFFFFFFu;
}
uint32_t k32_TlsFree(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(0) >= NTLS) return 0;
    pthread_mutex_lock(&g_wlock);
    for (Thread *t = g_threads; t; t = t->next) W32(tls_slot(t->c, ARG(0)), 0);
    pthread_mutex_unlock(&g_wlock);
    tls_used[ARG(0)] = 0;
    return 1;
}
uint32_t k32_TlsGetValue(CPU *c, uint32_t a) {
    set_last_error(c, 0);
    return ARG(0) < NTLS ? R32(tls_slot(c, ARG(0))) : 0;
}
uint32_t k32_TlsSetValue(CPU *c, uint32_t a) {
    if (ARG(0) >= NTLS) { set_last_error(c, 87); return 0; }
    W32(tls_slot(c, ARG(0)), ARG(1));
    return 1;
}
uint32_t k32_GetLastError(CPU *c, uint32_t a) { (void)a; return R32(c->fs_base + 0x34u); }
uint32_t k32_SetLastError(CPU *c, uint32_t a) { set_last_error(c, ARG(0)); return 0; }

uint32_t k32_GetCommandLineA(CPU *c, uint32_t a) { (void)c; (void)a; return g_cmdline_a; }
uint32_t k32_GetCommandLineW(CPU *c, uint32_t a) { (void)c; (void)a; return g_cmdline_w; }

/* ---- startup ---- */
#define EXE "FireProWrestlingW.exe"

static void build_peb(void) {
    g_peb = gpages(0x20000u, 0x10000);
    if (!g_peb) g_peb = gpages(0, 0x10000);
    W32(g_peb + 0x08, g_image_base);
    W32(g_peb + 0x18, 0x00150000u);          /* ProcessHeap: the handle GetProcessHeap returns */
    W32(g_peb + 0x64, 4);                    /* NumberOfProcessors */
    W32(g_peb + 0xA4, 6); W32(g_peb + 0xA8, 1); W16(g_peb + 0xAC, 7601); W32(g_peb + 0xB0, 2);
    char cl[2048];
    const char *args = getenv("USF_ARGS");
    snprintf(cl, sizeof cl, "\"C:\\FPWW\\" EXE "\" %s", args ? args : "-force-d3d9");
    g_cmdline_a = g_peb + 0x1000;
    memcpy(HOST(g_cmdline_a), cl, strlen(cl) + 1);
    g_cmdline_w = g_peb + 0x2000;
    utf8_to_w(cl, g_cmdline_w, 2048);
    fprintf(stderr, "usf: command line: %s\n", cl);
}

#ifdef __ANDROID__
#include <SDL3/SDL_main.h>      /* main becomes SDL_main, called by SDLActivity: argv = game folder, data folder */
#include <android/log.h>
static int log_pipe[2];
static void *log_thread(void *arg) {     /* stderr -> logcat (tag "fpww") and <data>/log.txt, line by line */
    (void)arg;
    char line[1024], path[1100];
    snprintf(path, sizeof path, "%s/log.txt", g_data_dir);
    FILE *in = fdopen(log_pipe[0], "r"), *out = fopen(path, "w");
    while (in && fgets(line, sizeof line, in)) {
        __android_log_write(ANDROID_LOG_INFO, "fpww", line);
        if (out) { fputs(line, out); fflush(out); }
    }
    return NULL;
}
static void android_log(void) {
    pthread_t t;
    setvbuf(stderr, NULL, _IOLBF, 0);
    if (pipe(log_pipe) == 0) { dup2(log_pipe[1], 2); pthread_create(&t, NULL, log_thread, NULL); }
}
#endif

int main(int argc, char **argv) {
    g_headless = getenv("USF_HEADLESS") != NULL;
    const char *data = getenv("USF_DATA");
    if (!data && argc > 2) data = argv[2];
    if (data) snprintf(g_data_dir, sizeof g_data_dir, "%s", data);
    else snprintf(g_data_dir, sizeof g_data_dir, "%s/.local/share/fpww", getenv("HOME") ? getenv("HOME") : "/tmp");
    mkdir(g_data_dir, 0755);
#ifdef __ANDROID__
    android_log();
#endif
#ifdef __ANDROID__
    setenv("DXVK_FREE_CHUNKS", "1", 0);                       /* a loading peak's memory goes back to the phone */
    setenv("DXVK_CHUNK_MB", "32", 0);
    setenv("USF_ALWAYS_FOCUS", "1", 0);                       /* the game ignores the pad when its window is not in front */
#endif
    for (int k = 0; k < 2; k++) {   /* <data>/env.txt (the launcher's), env_user.txt: lines KEY=VALUE become environment variables */
        char ep[1100], line[1024];
        snprintf(ep, sizeof ep, "%s/%s", g_data_dir, k ? "env_user.txt" : "env.txt");
        FILE *ef = fopen(ep, "r");
        while (ef && fgets(line, sizeof line, ef)) {
            line[strcspn(line, "\r\n")] = 0;
            char *eq = strchr(line, '=');
            if (eq && line[0] != '#') { *eq = 0; setenv(line, eq + 1, 1); }
        }
        if (ef) fclose(ef);
    }
    main_thread = pthread_self();
    usf_perf_thread();                                       /* the main thread runs the game too */
    if (g_headless) setenv("SDL_AUDIO_DRIVER", "dummy", 1);   /* sound is mixed but not played */
    const char *game = getenv("FPWW_GAME");
    snprintf(g_game_dir, sizeof g_game_dir, "%s", game ? game : (argc > 1 ? argv[1] : "."));
    usf_log_on = getenv("USF_LOG") != NULL;
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
    if (mmap(usf_mem, (1ull << 32) + 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0) != (void *)usf_mem) {
        FILE *m = fopen("/proc/self/maps", "r");              /* what is there? */
        char line[300];
        while (m && fgets(line, sizeof line, m)) if (strtoull(line, NULL, 16) >> 32 < 0x20) fputs(line, stderr);
        hle_fatal("the game's memory (4 GiB at %p) is not free: %s", (void *)usf_mem, strerror(errno));
    }
    mprotect(usf_mem, 0x10000, PROT_NONE);  /* null pointer accesses fault */
    heap_init();
    callsites_init();
    struct sigaction sa = {0};
    sa.sa_sigaction = on_stop;
    sa.sa_flags = SA_RESTART | SA_SIGINFO;
    sigaction(STOP_SIGNAL, &sa, NULL);

    Thread *t = thread_new(0x400000u);
    t->started = 1;
    t->th = pthread_self();
    thread_list_add(t);
    self_thread = t;
    t->host_base = __builtin_frame_address(0);
    CPU *c = t->c;
    usf_interp_thread(c);
    char exe[1200];
    snprintf(exe, sizeof exe, "%s/" EXE, g_game_dir);
    int r = load_image(c, exe, "C:\\FPWW\\" EXE);
    if (r) { fprintf(stderr, "usf: cannot load %s (%d)\n", exe, r); return 1; }
    build_peb();
    W32(c->fs_base + 0x30, g_peb);
    W32(g_peb + 0x08, g_image_base);
    fprintf(stderr, "usf: starting " EXE " at %08x (game folder %s)\n", g_entry, g_game_dir);
    uint32_t rc = guest_call(c, g_entry, CONV_STDCALL, 0);
    fprintf(stderr, "usf: entry point returned eax=%08x\n", rc);
    return (int)rc;
}
