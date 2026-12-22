/* kernel32 synchronisation: critical sections, events, mutexes, semaphores, waits, APCs, Interlocked*, timers.
 *
 * What it does: a CRITICAL_SECTION in guest memory is tied (by its guest address) to a host recursive mutex in a hash
 * table; events, mutexes, semaphores, waitable timers and threads are one host "waitable" behind a handle. Each object
 * has a condition variable of its own, broadcast only when a thread waits on it; multi-object and alertable waits
 * share one more. Named objects are found again by name (Mono names some of its events and mutexes).
 * What it does not do: share objects between processes.
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "hle.h"
#include "unaligned.h"
#include "thread.h"

/* ---- critical sections ---- */
#define CS_BUCKETS 4096
typedef struct CsEnt { uint32_t addr; pthread_mutex_t m; struct CsEnt *next; } CsEnt;
static CsEnt *cs_tab[CS_BUCKETS];
static pthread_mutex_t cs_lock = PTHREAD_MUTEX_INITIALIZER;

/* the host mutex of a guest CRITICAL_SECTION. Lookups take no lock (every Enter / Leave does one, from many
 * threads): entries are only ever added, at a bucket's head, published with a release store. */
static pthread_mutex_t *cs_get(uint32_t addr) {
    uint32_t b = (addr >> 3) % CS_BUCKETS;
    for (CsEnt *e = __atomic_load_n(&cs_tab[b], __ATOMIC_ACQUIRE); e; e = e->next)
        if (e->addr == addr) return &e->m;
    pthread_mutex_lock(&cs_lock);
    CsEnt *e = cs_tab[b];
    while (e && e->addr != addr) e = e->next;
    if (!e) {
        e = calloc(1, sizeof *e);
        e->addr = addr;
        pthread_mutexattr_t at;
        pthread_mutexattr_init(&at);
        pthread_mutexattr_settype(&at, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&e->m, &at);
        e->next = cs_tab[b];
        __atomic_store_n(&cs_tab[b], e, __ATOMIC_RELEASE);
    }
    pthread_mutex_unlock(&cs_lock);
    return &e->m;
}

uint32_t k32_InitializeCriticalSection(CPU *c, uint32_t a) {
    (void)c;
    memset(HOST(ARG(0)), 0, 24);
    W32(ARG(0) + 4, 0xFFFFFFFFu);        /* LockCount = -1, as Windows leaves it */
    cs_get(ARG(0));
    return 0;
}
uint32_t k32_InitializeCriticalSectionAndSpinCount(CPU *c, uint32_t a) { k32_InitializeCriticalSection(c, a); return 1; }
uint32_t k32_DeleteCriticalSection(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }
uint32_t k32_EnterCriticalSection(CPU *c, uint32_t a) { (void)c; pthread_mutex_lock(cs_get(ARG(0))); return 0; }
uint32_t k32_LeaveCriticalSection(CPU *c, uint32_t a) { (void)c; pthread_mutex_unlock(cs_get(ARG(0))); return 0; }
uint32_t k32_TryEnterCriticalSection(CPU *c, uint32_t a) { (void)c; return pthread_mutex_trylock(cs_get(ARG(0))) == 0; }

/* ---- waitable objects ---- */
pthread_mutex_t g_wlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wcond = PTHREAD_COND_INITIALIZER;   /* multi-object and alertable waits */
static int multi_waiters;
static Waitable *named;

static void obj_name(uint32_t p, int wide, char *out, size_t n) {
    char tmp[256];
    out[0] = 0;
    if (!p) return;
    if (wide) w2utf8(p, tmp, sizeof tmp); else snprintf(tmp, sizeof tmp, "%s", STR(p));
    snprintf(out, n, "%.63s", tmp);
}
static Waitable *find_named(const char *name, int kind) {       /* with g_wlock held */
    if (name[0]) for (Waitable *w = named; w; w = w->next_named) if (w->kind == kind && !strcmp(w->name, name)) return w;
    return NULL;
}
static uint32_t new_waitable(CPU *c, int kind, int manual, int signaled, int count, int max, uint32_t name, int wide) {
    char nm[64];
    obj_name(name, wide, nm, sizeof nm);
    pthread_mutex_lock(&g_wlock);
    Waitable *w = find_named(nm, kind);
    set_last_error(c, w ? 183u : 0u);                         /* ERROR_ALREADY_EXISTS */
    if (w) w->refs++;
    else {
        w = calloc(1, sizeof *w);
        w->kind = kind; w->manual = manual; w->signaled = signaled; w->count = count; w->max = max; w->refs = 1;
        pthread_cond_init(&w->cond, NULL);
        if (nm[0]) { memcpy(w->name, nm, sizeof nm); w->next_named = named; named = w; }
    }
    pthread_mutex_unlock(&g_wlock);
    return handle_new(kind, w);
}
static uint32_t open_named(CPU *c, int kind, uint32_t name, int wide) {
    char nm[64];
    obj_name(name, wide, nm, sizeof nm);
    pthread_mutex_lock(&g_wlock);
    Waitable *w = find_named(nm, kind);
    if (w) w->refs++;
    pthread_mutex_unlock(&g_wlock);
    if (!w) { set_last_error(c, 2); return 0; }
    return handle_new(kind, w);
}
/* with g_wlock held: wake the threads that wait on w (alone, or among others) */
static void wake(Waitable *w) {
    if (w->waiters) pthread_cond_broadcast(&w->cond);
    if (multi_waiters) pthread_cond_broadcast(&wcond);
}
void thread_signal_end(Thread *t) {
    pthread_mutex_lock(&g_wlock);
    for (Waitable *w = named; w; w = w->next_named) if (w->kind == H_MUTEX && w->owner == t) { w->owner = NULL; w->recursion = 0; w->abandoned = 1; wake(w); }
    t->w.signaled = 1;
    pthread_cond_broadcast(&t->w.cond);
    if (multi_waiters) pthread_cond_broadcast(&wcond);
    pthread_mutex_unlock(&g_wlock);
}

uint32_t k32_CreateEventA(CPU *c, uint32_t a) { return new_waitable(c, H_EVENT, ARG(1) != 0, ARG(2) != 0, 0, 0, ARG(3), 0); }
uint32_t k32_CreateEventW(CPU *c, uint32_t a) { return new_waitable(c, H_EVENT, ARG(1) != 0, ARG(2) != 0, 0, 0, ARG(3), 1); }
uint32_t k32_CreateSemaphoreA(CPU *c, uint32_t a) { return new_waitable(c, H_SEMAPHORE, 0, 0, (int)ARG(1), (int)ARG(2), ARG(3), 0); }
uint32_t k32_CreateSemaphoreW(CPU *c, uint32_t a) { return new_waitable(c, H_SEMAPHORE, 0, 0, (int)ARG(1), (int)ARG(2), ARG(3), 1); }
static uint32_t create_mutex(CPU *c, uint32_t a, int wide) {
    uint32_t h = new_waitable(c, H_MUTEX, 0, 0, 0, 0, ARG(2), wide);
    Waitable *w = handle_get(h, H_MUTEX);
    pthread_mutex_lock(&g_wlock);
    if (ARG(1) && !w->owner) { w->recursion = 1; w->owner = thread_self(); }
    pthread_mutex_unlock(&g_wlock);
    return h;
}
uint32_t k32_CreateMutexA(CPU *c, uint32_t a) { return create_mutex(c, a, 0); }
uint32_t k32_CreateMutexW(CPU *c, uint32_t a) { return create_mutex(c, a, 1); }
uint32_t k32_OpenEventA(CPU *c, uint32_t a) { return open_named(c, H_EVENT, ARG(2), 0); }
uint32_t k32_OpenEventW(CPU *c, uint32_t a) { return open_named(c, H_EVENT, ARG(2), 1); }
uint32_t k32_OpenMutexW(CPU *c, uint32_t a) { return open_named(c, H_MUTEX, ARG(2), 1); }
uint32_t k32_OpenSemaphoreW(CPU *c, uint32_t a) { return open_named(c, H_SEMAPHORE, ARG(2), 1); }

Waitable *waitable_of(uint32_t h) {
    if (h == 0xFFFFFFFEu) return (Waitable *)thread_self();
    Waitable *w = handle_get(h, H_EVENT);
    if (!w) w = handle_get(h, H_SEMAPHORE);
    if (!w) w = handle_get(h, H_MUTEX);
    if (!w) w = handle_get(h, H_THREAD);
    return w;
}

static uint32_t set_event(CPU *c, uint32_t h, int state, int pulse) {
    Waitable *w = handle_get(h, H_EVENT);
    if (!w) { if (c) set_last_error(c, 6); return 0; }
    pthread_mutex_lock(&g_wlock);
    w->signaled = state;
    if (pulse) { w->pulses++; w->signaled = 0; }   /* releases the threads waiting now (see wait_many) */
    if (state || pulse) wake(w);
    pthread_mutex_unlock(&g_wlock);
    return 1;
}
uint32_t k32_SetEvent(CPU *c, uint32_t a) { return set_event(c, ARG(0), 1, 0); }
uint32_t k32_ResetEvent(CPU *c, uint32_t a) { return set_event(c, ARG(0), 0, 0); }
uint32_t k32_PulseEvent(CPU *c, uint32_t a) { return set_event(c, ARG(0), 1, 1); }
int k32_set_event_handle(uint32_t h);
int k32_set_event_handle(uint32_t h) { return (int)set_event(NULL, h, 1, 0); }   /* from the runtime's own threads */

uint32_t k32_ReleaseSemaphore(CPU *c, uint32_t a) {
    Waitable *w = handle_get(ARG(0), H_SEMAPHORE);
    if (!w) { set_last_error(c, 6); return 0; }
    pthread_mutex_lock(&g_wlock);
    int64_t n = (int64_t)w->count + (int32_t)ARG(1), ok = !w->max || n <= w->max;
    if (ok) {
        if (ARG(2)) W32(ARG(2), (uint32_t)w->count);
        w->count = (int)n;
        wake(w);
    }
    pthread_mutex_unlock(&g_wlock);
    if (!ok) set_last_error(c, 298);                          /* ERROR_TOO_MANY_POSTS */
    return (uint32_t)ok;
}

uint32_t k32_ReleaseMutex(CPU *c, uint32_t a) {
    Waitable *w = handle_get(ARG(0), H_MUTEX);
    if (!w) { set_last_error(c, 6); return 0; }
    pthread_mutex_lock(&g_wlock);
    int ok = w->owner && w->owner == thread_self();
    if (ok && --w->recursion == 0) { w->owner = NULL; wake(w); }
    pthread_mutex_unlock(&g_wlock);
    if (!ok) set_last_error(c, 288);                          /* ERROR_NOT_OWNER */
    return (uint32_t)ok;
}

/* With g_wlock held: is it signaled for this thread? If take, consume it (auto-reset event, semaphore, mutex). */
static int ready(Waitable *w, int take) {
    switch (w->kind) {
    case H_THREAD: return w->signaled;
    case H_EVENT:
        if (!w->signaled) return 0;
        if (take && !w->manual) w->signaled = 0;
        return 1;
    case H_SEMAPHORE:
        if (w->count <= 0) return 0;
        if (take) w->count--;
        return 1;
    case H_MUTEX:
        if (w->owner && w->owner != thread_self()) return 0;
        if (take) { w->owner = thread_self(); w->recursion++; w->abandoned = 0; }
        return 1;
    }
    return 0;
}

static void deadline(struct timespec *ts, uint32_t ms) {
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += ms / 1000;
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) { ts->tv_sec++; ts->tv_nsec -= 1000000000L; }
}

/* Runs the APCs queued to this thread; 1 if there was one. Called without the lock. */
static int run_apcs(CPU *c) {
    Thread *t = thread_self();
    int n = 0;
    for (;;) {
        pthread_mutex_lock(&g_wlock);
        Apc *p = t ? t->apcs : NULL;
        if (p) t->apcs = p->next;
        pthread_mutex_unlock(&g_wlock);
        if (!p) return n;
        uint32_t fn = p->fn, arg = p->arg;
        free(p);
        n = 1;
        guest_call(c, fn, CONV_STDCALL, 1, arg);
    }
}

/* Returns WAIT_OBJECT_0 + i, WAIT_TIMEOUT (0x102), WAIT_IO_COMPLETION (0xC0) or WAIT_FAILED. n may be 0 (SleepEx). A
 * single object is waited for on its own condition variable; several, or an alertable wait, on the shared one. */
static uint32_t wait_many(CPU *c, uint32_t n, const uint32_t *hs, int all, uint32_t ms, int alertable) {
    Waitable *ws[64];
    if (n > 64) { set_last_error(c, 87); return 0xFFFFFFFFu; }
    for (uint32_t i = 0; i < n; i++)
        if (!(ws[i] = waitable_of(hs[i]))) {
            usf_log("wait on %08x: not an object that can be waited for\n", hs[i]);
            set_last_error(c, 6);
            return 0xFFFFFFFFu;
        }
    struct timespec ts;
    if (ms != 0xFFFFFFFFu) deadline(&ts, ms);
    Thread *self = thread_self();
    pthread_mutex_lock(&g_wlock);
    uint32_t snap[64];
    for (uint32_t i = 0; i < n; i++) snap[i] = ws[i]->pulses;
    Waitable *one = n == 1 && !alertable ? ws[0] : NULL;
    for (;;) {
        if (alertable && self && self->apcs) { pthread_mutex_unlock(&g_wlock); run_apcs(c); return 0xC0u; }
        int got = -1, all_ok = n > 0;
        for (uint32_t i = 0; i < n; i++) {
            Waitable *w = ws[i];
            if (ready(w, 0) || (w->kind == H_EVENT && w->pulses != snap[i])) { if (got < 0) got = (int)i; if (!all) break; }
            else { all_ok = 0; if (all) break; }
        }
        if (!all && got >= 0) {
            uint32_t ab = ws[got]->kind == H_MUTEX && ws[got]->abandoned ? 0x80u : 0u;
            ready(ws[got], 1);
            pthread_mutex_unlock(&g_wlock);
            return (uint32_t)got + ab;
        }
        if (all && all_ok) {
            for (uint32_t i = 0; i < n; i++) ready(ws[i], 1);
            pthread_mutex_unlock(&g_wlock);
            return 0;
        }
        if (ms == 0) { pthread_mutex_unlock(&g_wlock); return 0x102u; }
        pthread_cond_t *cv = one ? &one->cond : &wcond;
        if (one) one->waiters++; else multi_waiters++;
        int r = ms == 0xFFFFFFFFu ? pthread_cond_wait(cv, &g_wlock) : pthread_cond_timedwait(cv, &g_wlock, &ts);
        if (one) one->waiters--; else multi_waiters--;
        if (r == ETIMEDOUT) ms = 0;                           /* one last look */
    }
}
static uint32_t wait_guest(CPU *c, uint32_t n, uint32_t handles_addr, int all, uint32_t ms, int alertable) {
    uint32_t hs[64];
    for (uint32_t i = 0; i < n && i < 64; i++) hs[i] = R32(handles_addr + 4u * i);
    return wait_many(c, n, hs, all, ms, alertable);
}

uint32_t k32_WaitForSingleObject(CPU *c, uint32_t a) { uint32_t h = ARG(0); return wait_many(c, 1, &h, 0, ARG(1), 0); }
uint32_t k32_WaitForSingleObjectEx(CPU *c, uint32_t a) { uint32_t h = ARG(0); return wait_many(c, 1, &h, 0, ARG(1), ARG(2) != 0); }
uint32_t k32_WaitForMultipleObjects(CPU *c, uint32_t a) { return wait_guest(c, ARG(0), ARG(1), ARG(2) != 0, ARG(3), 0); }
uint32_t k32_WaitForMultipleObjectsEx(CPU *c, uint32_t a) { return wait_guest(c, ARG(0), ARG(1), ARG(2) != 0, ARG(3), ARG(4) != 0); }
uint32_t x_WSAWaitForMultipleEvents(CPU *c, uint32_t a) { return wait_guest(c, ARG(0), ARG(1), ARG(2) != 0, ARG(3), ARG(4) != 0); }
uint32_t k32_SleepEx(CPU *c, uint32_t a) {
    extern uint32_t k32_Sleep(CPU *, uint32_t);
    if (!ARG(1)) { k32_Sleep(c, a); return 0; }
    uint32_t r = wait_many(c, 0, NULL, 0, ARG(0), 1);
    return r == 0xC0u ? r : 0;
}
uint32_t k32_SignalObjectAndWait(CPU *c, uint32_t a) {
    uint32_t h = ARG(0), w = ARG(1);
    Waitable *s = waitable_of(h);
    if (!s) { set_last_error(c, 6); return 0xFFFFFFFFu; }
    pthread_mutex_lock(&g_wlock);
    if (s->kind == H_EVENT) s->signaled = 1;
    else if (s->kind == H_SEMAPHORE) s->count++;
    else if (s->kind == H_MUTEX && s->owner == thread_self() && --s->recursion == 0) s->owner = NULL;
    wake(s);
    pthread_mutex_unlock(&g_wlock);
    return wait_many(c, 1, &w, 0, ARG(2), ARG(3) != 0);
}
uint32_t k32_QueueUserAPC(CPU *c, uint32_t a) {
    Thread *t = ARG(1) == 0xFFFFFFFEu ? thread_self() : handle_get(ARG(1), H_THREAD);
    if (!t || t->w.signaled) { set_last_error(c, 6); return 0; }
    Apc *p = calloc(1, sizeof *p);
    p->fn = ARG(0); p->arg = ARG(2);
    pthread_mutex_lock(&g_wlock);
    Apc **q = &t->apcs;
    while (*q) q = &(*q)->next;
    *q = p;
    if (multi_waiters) pthread_cond_broadcast(&wcond);
    pthread_mutex_unlock(&g_wlock);
    return 1;
}

uint32_t u32_MsgWaitForMultipleObjects(CPU *c, uint32_t a) {
    uint32_t ms = ARG(3) > 5u ? 5u : ARG(3);                   /* wake regularly so the message loop runs */
    if (!ARG(0)) { struct timespec t = {0, (long)ms * 1000000L}; nanosleep(&t, NULL); return 0; }
    uint32_t r = wait_guest(c, ARG(0), ARG(1), ARG(2) != 0, ms, 0);
    return r == 0x102u ? ARG(0) : r;                          /* "input available" lets the game pump messages */
}

/* waitable timers: a host thread signals the object */
typedef struct { uint32_t h; Waitable *w; uint64_t ms; uint32_t period; uint32_t gen; } TimerRun;
static void *waitable_timer(void *p) {
    TimerRun *r = p;
    for (;;) {
        struct timespec d = {(time_t)(r->ms / 1000), (long)(r->ms % 1000) * 1000000L};
        nanosleep(&d, NULL);
        pthread_mutex_lock(&g_wlock);
        int live = r->w->pulses == r->gen;                    /* re-armed or cancelled meanwhile? */
        if (live) { r->w->signaled = 1; wake(r->w); }
        pthread_mutex_unlock(&g_wlock);
        if (!live || !r->period) break;
        r->ms = r->period;
    }
    free(r);
    return NULL;
}
uint32_t k32_CreateWaitableTimerA(CPU *c, uint32_t a) { return new_waitable(c, H_EVENT, ARG(1) != 0, 0, 0, 0, ARG(2), 0); }
uint32_t k32_SetWaitableTimer(CPU *c, uint32_t a) {
    Waitable *w = handle_get(ARG(0), H_EVENT);
    if (!w) { set_last_error(c, 6); return 0; }
    int64_t due = (int64_t)R64(ARG(1));                       /* negative: relative, in 100 ns */
    TimerRun *r = calloc(1, sizeof *r);
    r->w = w; r->ms = due < 0 ? (uint64_t)(-due + 9999) / 10000 : 0; r->period = ARG(2);
    pthread_mutex_lock(&g_wlock);
    w->signaled = 0;
    r->gen = w->pulses;
    pthread_mutex_unlock(&g_wlock);
    pthread_t t;
    if (pthread_create(&t, NULL, waitable_timer, r)) { free(r); return 0; }
    pthread_detach(t);
    return 1;
}

int file_close_handle(uint32_t h);
int handle_kind(uint32_t h);
uint32_t k32_CloseHandle(CPU *c, uint32_t a) {
    uint32_t h = ARG(0);
    if (h >= 0xFFFFFFFEu || h == 0x10u || h == 0x14u || h == 0x18u) return 1;    /* pseudo handles, std handles */
    if (!handle_kind(h)) { set_last_error(c, 6); return 0; }
    if (file_close_handle(h)) return 1;
    Waitable *w = waitable_of(h);
    if (w) { pthread_mutex_lock(&g_wlock); w->refs--; pthread_mutex_unlock(&g_wlock); }
    handle_close(h);                                          /* the object itself stays: a waiter may still use it */
    return 1;
}
uint32_t k32_DuplicateHandle(CPU *c, uint32_t a) {
    uint32_t h = ARG(1), out = ARG(3), n = 0;
    if (h == 0xFFFFFFFFu) n = h;                              /* the process */
    else {
        Waitable *w = waitable_of(h);
        if (w) { pthread_mutex_lock(&g_wlock); w->refs++; pthread_mutex_unlock(&g_wlock); n = handle_new(w->kind, w); }
        else { uint32_t file_dup(uint32_t); n = file_dup(h); }
    }
    if (!n) { set_last_error(c, 6); return 0; }
    if (out) W32(out, n);
    if (ARG(6) & 1u) { uint32_t keep = ARG(0); W32(a, h); k32_CloseHandle(c, a); W32(a, keep); }   /* DUPLICATE_CLOSE_SOURCE */
    return 1;
}
uint32_t k32_SetHandleInformation(CPU *c, uint32_t a) { (void)c; (void)a; return 1; }

/* ---- thread odds and ends ---- */
uint32_t k32_SetThreadAffinityMask(CPU *c, uint32_t a) { (void)c; (void)a; return 0xF; }
uint32_t k32_SetThreadIdealProcessor(CPU *c, uint32_t a) { (void)c; (void)a; return 0; }

/* ---- SList: a lock-free stack in guest memory; here one lock for all (rarely used) ---- */
static pthread_mutex_t slist_lock = PTHREAD_MUTEX_INITIALIZER;
uint32_t k32_InitializeSListHead(CPU *c, uint32_t a) { (void)c; W64(ARG(0), 0); return 0; }
uint32_t k32_InterlockedPushEntrySList(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&slist_lock);
    uint32_t old = R32(ARG(0));
    W32(ARG(1), old); W32(ARG(0), ARG(1)); W32(ARG(0) + 4, R32(ARG(0) + 4) + 0x10001u);
    pthread_mutex_unlock(&slist_lock);
    return old;
}
uint32_t k32_InterlockedPopEntrySList(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&slist_lock);
    uint32_t e = R32(ARG(0));
    if (e) { W32(ARG(0), R32(e)); W32(ARG(0) + 4, R32(ARG(0) + 4) + 0xFFFFu); }
    pthread_mutex_unlock(&slist_lock);
    return e;
}
uint32_t k32_InterlockedFlushSList(CPU *c, uint32_t a) {
    (void)c;
    pthread_mutex_lock(&slist_lock);
    uint32_t e = R32(ARG(0));
    W32(ARG(0), 0); W32(ARG(0) + 4, R32(ARG(0) + 4) & 0xFFFF0000u);
    pthread_mutex_unlock(&slist_lock);
    return e;
}

/* ---- Interlocked (exported functions; the inline `lock` forms are lifted directly) ---- */
#define P32(x) ((uint32_t *)HOST(x))
static uint32_t ilock(uint32_t at, int op, uint32_t v, uint32_t expected) {      /* returns the old value */
    if (at & 3u) return usf_unaligned_op(HOST(at), op, v, expected);
    if (op == UA_XCHG) return __atomic_exchange_n(P32(at), v, __ATOMIC_SEQ_CST);
    if (op == UA_ADD) return __atomic_fetch_add(P32(at), v, __ATOMIC_SEQ_CST);
    __atomic_compare_exchange_n(P32(at), &expected, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return expected;
}
uint32_t k32_InterlockedIncrement(CPU *c, uint32_t a) { (void)c; return ilock(ARG(0), UA_ADD, 1u, 0) + 1u; }
uint32_t k32_InterlockedDecrement(CPU *c, uint32_t a) { (void)c; return ilock(ARG(0), UA_ADD, 0xFFFFFFFFu, 0) - 1u; }
uint32_t k32_InterlockedExchange(CPU *c, uint32_t a) { (void)c; return ilock(ARG(0), UA_XCHG, ARG(1), 0); }
uint32_t k32_InterlockedExchangeAdd(CPU *c, uint32_t a) { (void)c; return ilock(ARG(0), UA_ADD, ARG(1), 0); }
uint32_t k32_InterlockedCompareExchange(CPU *c, uint32_t a) { (void)c; return ilock(ARG(0), UA_CAS, ARG(1), ARG(2)); }

/* ---- winmm multimedia timers: a host thread calling the game's callback ---- */
typedef struct { uint32_t delay, cb, user, periodic, flags, id; volatile int stop; CPU *c; pthread_t th; } MmTimer;
static MmTimer *timers[64];
CPU *cpu_guest_thread_context(uint32_t stack);

static void *timer_main(void *p) {
    MmTimer *t = p;
    t->c = cpu_guest_thread_context(0x40000u);
    t->c->in_hle = 1;
    do {
        struct timespec d = {t->delay / 1000, (long)(t->delay % 1000) * 1000000L};
        nanosleep(&d, NULL);
        if (t->stop) break;
        if (t->flags & 0x10u) k32_set_event_handle(t->cb);        /* TIME_CALLBACK_EVENT_SET */
        else if (t->flags & 0x20u) { k32_set_event_handle(t->cb); } /* TIME_CALLBACK_EVENT_PULSE */
        else guest_call(t->c, t->cb, CONV_STDCALL, 5, t->id, 0u, t->user, 0u, 0u);
    } while (t->periodic && !t->stop);
    return NULL;
}

uint32_t x_timeSetEvent(CPU *c, uint32_t a) {
    (void)c;
    for (uint32_t i = 1; i < 64; i++)
        if (!timers[i]) {
            MmTimer *t = calloc(1, sizeof *t);
            t->delay = ARG(0) ? ARG(0) : 1; t->cb = ARG(2); t->user = ARG(3); t->periodic = ARG(4) & 1u; t->flags = ARG(4); t->id = i;
            timers[i] = t;
            pthread_create(&t->th, NULL, timer_main, t);
            return i;
        }
    return 0;
}
uint32_t x_timeKillEvent(CPU *c, uint32_t a) {
    (void)c;
    if (ARG(0) < 64 && timers[ARG(0)]) { timers[ARG(0)]->stop = 1; timers[ARG(0)] = NULL; }
    return 0;
}
