/* Guest threads and waitable objects, shared by process.c, hle_k32_sync.c and seh.c. */
#ifndef USF_THREAD_H
#define USF_THREAD_H

#include <pthread.h>
#include <stdint.h>

#include "usf/cpu.h"

/* What a Windows handle can wait on: events, mutexes, semaphores, waitable timers, threads. */
typedef struct Waitable {
    int kind;                  /* H_EVENT, H_MUTEX, H_SEMAPHORE, H_THREAD */
    int manual, signaled;      /* events, threads (signaled at the end, manual) */
    int count, max;            /* semaphores */
    struct Thread *owner;      /* mutexes */
    int recursion;
    int abandoned;
    uint32_t pulses;           /* PulseEvent count: a waiter that saw it change was released */
    pthread_cond_t cond;       /* single-object waits on it */
    int waiters;               /* threads in such a wait now */
    int refs;                  /* handles to it (DuplicateHandle) */
    char name[64];             /* named objects (one process: found again by CreateX / OpenX) */
    struct Waitable *next_named;
} Waitable;

typedef struct Apc { uint32_t fn, arg; struct Apc *next; } Apc;

typedef struct Thread {
    Waitable w;                /* first: a thread handle is waited on like any object */
    CPU *c;
    uint32_t start, param, tid;
    pthread_t th;
    uint32_t exit_code;
    int started;
    int suspend;               /* suspend count (under g_wlock) */
    volatile int stop_req;     /* must stop before running more guest code */
    volatile int stopped;      /* is stopped (inside the signal handler or at the end of a Windows call) */
    Apc *apcs;                 /* QueueUserAPC, run by alertable waits (under g_wlock) */
    int priority;
    uint32_t stack_lo, stack_hi;
    void *host_base;           /* the phone's own stack where this thread began to run guest code */
    uint32_t stash;            /* stopped in translated code: guest address of the copied registers (process.c) */
    struct Thread *next;       /* every live thread */
} Thread;

extern pthread_mutex_t g_wlock;
extern Thread *g_threads;
Thread *thread_self(void);
void thread_park(Thread *t);                      /* waits until nobody has it suspended */
void thread_signal_end(Thread *t);                /* wakes everything waiting for its end */
uint32_t handle_dup(uint32_t h);
Waitable *waitable_of(uint32_t h);
void thread_attach_modules(CPU *c, uint32_t reason);   /* DllMain(DLL_THREAD_ATTACH / DETACH) */

#endif
