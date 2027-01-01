#ifndef BLOODYTUBE_WIN_PTHREAD_H
#define BLOODYTUBE_WIN_PTHREAD_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <errno.h>
#include <process.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define BYM_EPOCH_TICKS 116444736000000000ll

typedef HANDLE pthread_t;
typedef SRWLOCK pthread_mutex_t;
typedef CONDITION_VARIABLE pthread_cond_t;
typedef struct { SRWLOCK lock; LONG writing; } pthread_rwlock_t;
typedef struct { void *(*main)(void *); void *arg; } BymThreadStart;

#define PTHREAD_MUTEX_INITIALIZER SRWLOCK_INIT

static inline int clock_gettime(int clock, struct timespec *out) {
    if (clock == CLOCK_MONOTONIC) {
        LARGE_INTEGER rate, now;
        QueryPerformanceFrequency(&rate);
        QueryPerformanceCounter(&now);
        out->tv_sec = (time_t)(now.QuadPart / rate.QuadPart);
        out->tv_nsec = (long)(now.QuadPart % rate.QuadPart * 1000000000 / rate.QuadPart);
        return 0;
    }
    FILETIME ft;
    GetSystemTimePreciseAsFileTime(&ft);
    int64_t ticks = (int64_t)(((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime) - BYM_EPOCH_TICKS;
    out->tv_sec = (time_t)(ticks / 10000000);
    out->tv_nsec = (long)(ticks % 10000000 * 100);
    return 0;
}

static inline int pthread_mutex_init(pthread_mutex_t *m, const void *attr) { (void)attr; InitializeSRWLock(m); return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_mutex_lock(pthread_mutex_t *m) { AcquireSRWLockExclusive(m); return 0; }
static inline int pthread_mutex_unlock(pthread_mutex_t *m) { ReleaseSRWLockExclusive(m); return 0; }

static inline int pthread_cond_init(pthread_cond_t *c, const void *attr) { (void)attr; InitializeConditionVariable(c); return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
static inline int pthread_cond_signal(pthread_cond_t *c) { WakeConditionVariable(c); return 0; }
static inline int pthread_cond_broadcast(pthread_cond_t *c) { WakeAllConditionVariable(c); return 0; }

static inline int pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) {
    return SleepConditionVariableSRW(c, m, INFINITE, 0) ? 0 : EINVAL;
}

static inline int pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *at) {
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    int64_t ns = ((int64_t)at->tv_sec - now.tv_sec) * 1000000000 + (at->tv_nsec - now.tv_nsec);
    if (ns <= 0) return ETIMEDOUT;
    int64_t ms = (ns + 999999) / 1000000;
    if (SleepConditionVariableSRW(c, m, ms > 0x7fffffff ? 0x7fffffffu : (DWORD)ms, 0)) return 0;
    return GetLastError() == ERROR_TIMEOUT ? ETIMEDOUT : EINVAL;
}

static inline int pthread_rwlock_init(pthread_rwlock_t *l, const void *attr) {
    (void)attr;
    InitializeSRWLock(&l->lock);
    l->writing = 0;
    return 0;
}

static inline int pthread_rwlock_destroy(pthread_rwlock_t *l) { (void)l; return 0; }
static inline int pthread_rwlock_rdlock(pthread_rwlock_t *l) { AcquireSRWLockShared(&l->lock); return 0; }

static inline int pthread_rwlock_wrlock(pthread_rwlock_t *l) {
    AcquireSRWLockExclusive(&l->lock);
    l->writing = 1;
    return 0;
}

static inline int pthread_rwlock_unlock(pthread_rwlock_t *l) {
    if (!l->writing) {
        ReleaseSRWLockShared(&l->lock);
        return 0;
    }
    l->writing = 0;
    ReleaseSRWLockExclusive(&l->lock);
    return 0;
}

static inline unsigned __stdcall bym_thread_main(void *raw) {
    BymThreadStart start = *(BymThreadStart *)raw;
    free(raw);
    start.main(start.arg);
    return 0;
}

static inline int pthread_create(pthread_t *out, const void *attr, void *(*main)(void *), void *arg) {
    (void)attr;
    BymThreadStart *start = (BymThreadStart *)malloc(sizeof(*start));
    if (!start) return ENOMEM;
    *start = (BymThreadStart){ main, arg };
    uintptr_t made = _beginthreadex(NULL, 0, bym_thread_main, start, 0, NULL);
    if (made == 0) {
        free(start);
        return EAGAIN;
    }
    *out = (HANDLE)made;
    return 0;
}

static inline int pthread_join(pthread_t th, void **out) {
    if (out) *out = NULL;
    WaitForSingleObject(th, INFINITE);
    CloseHandle(th);
    return 0;
}

static inline int pthread_detach(pthread_t th) { CloseHandle(th); return 0; }

#endif
