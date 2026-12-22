/* (From BelmanteGu's USF4 port, used with permission.) Android: keep the game's threads on the fast cores and their clocks up.
 *
 * Why: the game's threads work one after the other within a frame (each waits for the previous one), so no core is
 * busy all the time; the phone's governor then keeps the cores it runs on at a low clock (measured on the Galaxy
 * S23: the mid cores at 1.79 of 2.8 GHz, the prime core at 0.86 of 3.36 GHz, 37 fps with the GPU never waited for).
 * What it does: the game's threads (CreateThread, and the main thread) are kept off the little cores
 * (sched_setaffinity to the cores whose top clock is above the lowest cluster's) when there are 4 fast cores or more;
 * with fewer (Snapdragon 6xx / 7xx: 2 fast cores and 6 little ones) only the main thread is, the others go where
 * the scheduler puts them: all 25 threads on 2 cores (the game's job workers, its render thread, DXVK's, the sound)
 * held a Galaxy Tab S6 Lite's fight at ~30 fps with 6 cores idle. USF_PIN_ALL=1 pins them all anyway. And a
 * performance hint session
 * (ADPF, API 33+, looked up with dlsym) is told the frame target (16.7 ms) and each frame's real duration, so the
 * system raises the clocks when the frames are late. USF_NO_PERF=1 turns it off, USF_PERF_LOG=1 logs it.
 * What it does not do: anything off Android (the functions are empty there).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdint.h>

void usf_perf_thread(void);
void usf_perf_frame(void);
volatile int32_t usf_draw_tid;                            /* the thread making the draw calls (dxvk_bridge.c) */

#ifndef __ANDROID__
#include <unistd.h>
#include <sys/syscall.h>
int32_t usf_gettid(void) { return (int32_t)syscall(SYS_gettid); }
void usf_perf_thread(void) {}
void usf_perf_frame(void) {}
#else
#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

typedef void *(*GetManager)(void);
typedef void *(*CreateSession)(void *manager, const int32_t *tids, size_t n, int64_t target_ns);
typedef int (*ReportDuration)(void *session, int64_t ns);
typedef int (*SetThreads)(void *session, const int32_t *tids, size_t n);
typedef void (*CloseSession)(void *session);

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int32_t tids[64];
static int ntids, session_tids, inited, off, logging;
static cpu_set_t fast;
static int have_fast, nfast;
static void *session;
static GetManager get_manager;
static CreateSession create_session;
static ReportDuration report;
static SetThreads set_threads;
static CloseSession close_session;
static const int64_t TARGET_NS = 16666667;

static long max_freq(int cpu) {
    char p[96];
    snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", cpu);
    FILE *f = fopen(p, "r");
    long v = 0;
    if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}

static void init(void) {
    inited = 1;
    off = getenv("USF_NO_PERF") != NULL;
    logging = getenv("USF_PERF_LOG") != NULL;
    if (off) return;
    long fq[32], lo = 0;
    int n = 0;
    for (int i = 0; i < 32; i++) { fq[i] = max_freq(i); if (fq[i] > 0) { n = i + 1; if (!lo || fq[i] < lo) lo = fq[i]; } }
    CPU_ZERO(&fast);
    for (int i = 0; i < n; i++) if (fq[i] > lo) { CPU_SET(i, &fast); have_fast = 1; nfast++; }
    void *lib = dlopen("libandroid.so", RTLD_NOW);
    if (lib) {
        get_manager = (GetManager)dlsym(lib, "APerformanceHint_getManager");
        create_session = (CreateSession)dlsym(lib, "APerformanceHint_createSession");
        report = (ReportDuration)dlsym(lib, "APerformanceHint_reportActualWorkDuration");
        set_threads = (SetThreads)dlsym(lib, "APerformanceHint_setThreads");
        close_session = (CloseSession)dlsym(lib, "APerformanceHint_closeSession");
    }
    fprintf(stderr, "usf: perf: %d cores, %d fast (%s), ADPF %s\n", n, nfast, nfast >= 4 ? "every game thread on them" : "the main thread on them",
            get_manager && create_session && report ? "available" : "not available");
}

/* Called first thing on each game thread (and once on the main thread). */
void usf_perf_thread(void) {
    pthread_mutex_lock(&lock);
    if (!inited) init();
    if (!off) {
        int32_t tid = gettid();
        int pin = have_fast && (nfast >= 4 || ntids == 0 || getenv("USF_PIN_ALL"));   /* (the main thread is first) */
        cpu_set_t any;                                   /* (a new thread inherits its creator's mask: set it) */
        CPU_ZERO(&any);
        for (int i = 0; i < 32; i++) CPU_SET(i, &any);
        if (have_fast && sched_setaffinity(0, sizeof fast, pin ? &fast : &any) != 0 && logging)
            fprintf(stderr, "usf: perf: affinity of %d refused\n", tid);
        if (ntids < 64) tids[ntids++] = tid;
        if (logging) fprintf(stderr, "usf: perf: thread %d %s\n", tid, pin ? "on the fast cores" : "free");
    }
    pthread_mutex_unlock(&lock);
}

int32_t usf_gettid(void) { return gettid(); }

static int64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* With 2 fast cores (sweep): the thread that presents (the game's render thread) is put on the fast cores too, and
 * every other thread whose mask is only the fast cores (it inherited the main thread's or the render thread's: DXVK's
 * command thread, the GPU driver's, SDL's) is let free, so the 2 fast cores carry the game's two serial threads. Why:
 * on the Galaxy A32 (Helio G80, 2 x A75 + 6 x A55) the render thread ran on the little cores (40-50 ms of CPU a
 * frame in a fight) while DXVK's thread took a fast core next to the main one; the fight's frame rate did not move
 * between 270 and 540 lines (the GPU was not the limit). Done at the first Present and every 2 s (new threads). */
static void sweep(void) {
    static int32_t render;
    if (!have_fast || nfast >= 4 || getenv("USF_PIN_ALL")) return;
    if (!render) {
        render = gettid();
        if (render != (ntids ? tids[0] : 0)) sched_setaffinity(0, sizeof fast, &fast);
        fprintf(stderr, "usf: perf: render thread %d on the fast cores\n", render);
    }
    static int32_t drawer;                               /* the game's draw-call thread, when it is another one */
    if (!drawer && usf_draw_tid && usf_draw_tid != render && !getenv("USF_DRAW_FREE")) {
        drawer = usf_draw_tid;
        sched_setaffinity(drawer, sizeof fast, &fast);
        fprintf(stderr, "usf: perf: draw thread %d on the fast cores\n", drawer);
    }
    cpu_set_t any, cur;
    CPU_ZERO(&any);
    for (int i = 0; i < 32; i++) CPU_SET(i, &any);
    DIR *d = opendir("/proc/self/task");
    struct dirent *e;
    int freed = 0;
    while (d && (e = readdir(d))) {
        int32_t t = atoi(e->d_name);
        if (t <= 0 || t == render || t == drawer || (ntids && t == tids[0])) continue;
        CPU_ZERO(&cur);
        if (sched_getaffinity(t, sizeof cur, &cur) == 0 && CPU_EQUAL(&cur, &fast) && sched_setaffinity(t, sizeof any, &any) == 0)
            freed++;
    }
    if (d) closedir(d);
    if (freed && logging) fprintf(stderr, "usf: perf: %d inherited threads freed from the fast cores\n", freed);
}

/* Called at each Present: the frame's duration goes to the hint session (made, or given the new threads, here). */
void usf_perf_frame(void) {
    static int64_t last, swept;
    if (!off && inited) {
        int64_t t = now_ns();
        if (t - swept > 2000000000LL) { swept = t; sweep(); }
    }
    if (off || !report) { if (!inited) { pthread_mutex_lock(&lock); if (!inited) init(); pthread_mutex_unlock(&lock); } return; }
    int64_t t = now_ns(), d = last ? t - last : 0;
    last = t;
    pthread_mutex_lock(&lock);
    if (ntids != session_tids) {                                /* threads were added since the session was made */
        if (session && set_threads && set_threads(session, tids, (size_t)ntids) == 0) session_tids = ntids;
        else {
            if (session && close_session) close_session(session);
            void *m = get_manager ? get_manager() : NULL;
            session = m ? create_session(m, tids, (size_t)ntids, TARGET_NS) : NULL;
            session_tids = ntids;
            fprintf(stderr, "usf: perf: hint session for %d threads %s\n", ntids, session ? "made" : "refused");
        }
    }
    void *s = session;
    pthread_mutex_unlock(&lock);
    if (s && d > 0 && d < 1000000000LL) report(s, d);
}
#endif
