// =============================================================================
// sync_common.h  --  shared helpers for the L6 (shared-memory + sync) templates
// -----------------------------------------------------------------------------
// Every template in this folder #includes this header. It collects the parts
// that are IDENTICAL across all of them, so the templates only show the
// interesting structure:
//
//   * ERR / TEMP_FAILURE_RETRY / ms_sleep            (the usual lab boilerplate)
//   * init_shared_mutex / init_shared_cond /
//     init_shared_barrier                            (the pshared "attr dance")
//   * lock_robust                                    (EOWNERDEAD-aware locking)
//   * sem_gate_open                                  (named semaphore init gate)
//
// All helpers are `static inline`, so this header can be included by several
// translation units without multiple-definition errors, and an unused helper
// does not trip -Werror.
//
// Link with:  -pthread -lrt
// =============================================================================
#pragma once

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

// Fatal error: print location, the errno message, kill the whole process group
// (so no child is left blocked on a shared mutex), and exit.
#define ERR(source) \
    (fprintf(stderr, "%s:%d\n", __FILE__, __LINE__), perror(source), kill(0, SIGKILL), exit(EXIT_FAILURE))

#ifndef TEMP_FAILURE_RETRY
#define TEMP_FAILURE_RETRY(expression)             \
    (__extension__({                               \
        long int __result;                         \
        do                                         \
            __result = (long int)(expression);     \
        while (__result == -1L && errno == EINTR); \
        __result;                                  \
    }))
#endif

// ----------------------------------------------------------------------------
// Sleep helper (milliseconds). nanosleep restarts itself if a signal hits.
// ----------------------------------------------------------------------------
static inline void ms_sleep(unsigned int milli)
{
    struct timespec ts;
    ts.tv_sec = milli / 1000;
    ts.tv_nsec = (long)(milli % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) == -1)
    {
        if (errno != EINTR)
            ERR("nanosleep");
    }
}

// ----------------------------------------------------------------------------
// Initialize a process-shared mutex living in shared memory.
// Pass robust = 1 when an owner may die (abort / crash / SIGKILL) while holding
// the lock; then lockers must handle EOWNERDEAD (see lock_robust below).
// The mutex object itself MUST already live in a MAP_SHARED region.
// ----------------------------------------------------------------------------
static inline void init_shared_mutex(pthread_mutex_t* m, int robust)
{
    pthread_mutexattr_t attr;
    if (pthread_mutexattr_init(&attr))
        ERR("pthread_mutexattr_init");
    if (pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED))
        ERR("pthread_mutexattr_setpshared");
    if (robust && pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST))
        ERR("pthread_mutexattr_setrobust");
    if (pthread_mutex_init(m, &attr))
        ERR("pthread_mutex_init");
    if (pthread_mutexattr_destroy(&attr))
        ERR("pthread_mutexattr_destroy");
}

// ----------------------------------------------------------------------------
// Initialize a process-shared condition variable in shared memory.
// Always pair it with a process-shared mutex.
// ----------------------------------------------------------------------------
static inline void init_shared_cond(pthread_cond_t* c)
{
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr))
        ERR("pthread_condattr_init");
    if (pthread_condattr_setpshared(&attr, PTHREAD_PROCESS_SHARED))
        ERR("pthread_condattr_setpshared");
    if (pthread_cond_init(c, &attr))
        ERR("pthread_cond_init");
    if (pthread_condattr_destroy(&attr))
        ERR("pthread_condattr_destroy");
}

// ----------------------------------------------------------------------------
// Initialize a process-shared barrier in shared memory for `count` processes.
// Every one of those `count` processes must call pthread_barrier_wait or all
// of them block forever.
// ----------------------------------------------------------------------------
static inline void init_shared_barrier(pthread_barrier_t* b, unsigned count)
{
    pthread_barrierattr_t attr;
    if (pthread_barrierattr_init(&attr))
        ERR("pthread_barrierattr_init");
    if (pthread_barrierattr_setpshared(&attr, PTHREAD_PROCESS_SHARED))
        ERR("pthread_barrierattr_setpshared");
    if (pthread_barrier_init(b, &attr, count))
        ERR("pthread_barrier_init");
    if (pthread_barrierattr_destroy(&attr))
        ERR("pthread_barrierattr_destroy");
}

// ----------------------------------------------------------------------------
// Lock a robust mutex and recover if the previous owner died holding it.
// Returns:
//   0 -> locked normally
//   1 -> previous owner died (EOWNERDEAD); the mutex is now LOCKED by us and has
//        been marked consistent. Shared state guarded by it may be inconsistent.
//
// NUANCE: strictly you should REPAIR the shared state and only THEN call
// pthread_mutex_consistent(). This helper marks it consistent immediately
// (which matches the course examples) and hands you a "1" so you can do the
// repair next. If your invariant repair must happen before consistent(), lock
// with pthread_mutex_lock() directly and inline the recovery instead.
// ----------------------------------------------------------------------------
static inline int lock_robust(pthread_mutex_t* m)
{
    int ret = pthread_mutex_lock(m);
    if (ret == 0)
        return 0;
    if (ret == EOWNERDEAD)
    {
        if (pthread_mutex_consistent(m))
            ERR("pthread_mutex_consistent");
        return 1;
    }
    errno = ret;
    ERR("pthread_mutex_lock");
    return -1;  // unreachable; ERR does not return
}

// ----------------------------------------------------------------------------
// Open (creating if needed) a named semaphore used as a one-time INIT GATE:
// initial value 1, so the first opener passes sem_wait and initializes shared
// memory while everyone else blocks; sem_post then lets the rest through.
// Returns the semaphore; ERR on failure.
// ----------------------------------------------------------------------------
static inline sem_t* sem_gate_open(const char* name)
{
    sem_t* s = sem_open(name, O_CREAT, 0666, 1);
    if (s == SEM_FAILED)
        ERR("sem_open");
    return s;
}
