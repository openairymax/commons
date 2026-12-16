// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_sync.c
 * @brief 同步原语域：线程命名公共实现与 POSIX 后端（Windows 后端见
 *        platform_sync_win_core.c 与 platform_sync_win_rwlock.c）。
 */

/* pthread_setname_np（Linux）需 _GNU_SOURCE；必须在任何系统头之前定义 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "platform_internal.h"

#include <errno.h> /* ETIMEDOUT / EBUSY（timed 原语 POSIX 裸码约定） */

#if !AIRY_PLATFORM_WINDOWS

int airy_platform_thread_create(airy_thread_t *thread, airy_thread_func_t func, void *arg)
{
    return pthread_create(thread, NULL, func, arg);
}

int airy_platform_thread_join(airy_thread_t thread, void **retval)
{
    return pthread_join(thread, retval);
}

int airy_platform_thread_detach(airy_thread_t thread)
{
    return pthread_detach(thread);
}

#endif

int airy_thread_set_name(const char *name)
{
    if (!name)
        return AIRY_EINVAL;
#if AIRY_PLATFORM_WINDOWS
    int wlen = MultiByteToWideChar(CP_UTF8, 0, name, -1, NULL, 0);
    if (wlen <= 0)
        return AIRY_EINVAL;
    wchar_t *wname = (wchar_t *)AIRY_MALLOC((size_t)wlen * sizeof(wchar_t));
    if (!wname)
        return AIRY_ENOMEM;
    MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, wlen);
    HRESULT hr = SetThreadDescription(GetCurrentThread(), wname);
    AIRY_FREE(wname);
    return SUCCEEDED(hr) ? 0 : AIRY_EINVAL;
#elif defined(__linux__)
    /* Linux 内核线程名上限 15 字节（含 NUL），超长截断 */
    char tmp[16];
    AIRY_STRNCPY_TERM(tmp, name, sizeof(tmp));
    return pthread_setname_np(pthread_self(), tmp) == 0 ? 0 : AIRY_EINVAL;
#else
    /* macOS */
    return pthread_setname_np(name) == 0 ? 0 : AIRY_EINVAL;
#endif
}

#if !AIRY_PLATFORM_WINDOWS

/* 绝对超时时刻的唯一构造点：mtx/rwlock 的 timed 原语共用。 */
static void make_deadline(uint32_t timeout_ms, struct timespec *ts)
{
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += (time_t)(timeout_ms / 1000);
    ts->tv_nsec += (long)((timeout_ms % 1000) * 1000000L);
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec += 1;
        ts->tv_nsec -= 1000000000L;
    }
}

int airy_mtx_init_ex(airy_mtx_t *mutex, bool recursive)
{
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    if (recursive) {
        pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    }
    int ret = pthread_mutex_init(mutex, &attr);
    pthread_mutexattr_destroy(&attr);
    return ret;
}

int airy_mtx_init(airy_mtx_t *mutex)
{
    return airy_mtx_init_ex(mutex, true);
}

int airy_mtx_lock(airy_mtx_t *mutex)
{
    return pthread_mutex_lock(mutex);
}

int airy_mtx_trylock(airy_mtx_t *mutex)
{
    return pthread_mutex_trylock(mutex);
}

int airy_mtx_unlock(airy_mtx_t *mutex)
{
    return pthread_mutex_unlock(mutex);
}

int airy_mtx_timed(airy_mtx_t *mutex, uint32_t timeout_ms)
{
#if defined(__APPLE__) && defined(__MACH__)
    int rc = EBUSY;
    int64_t remaining_ms = (int64_t)timeout_ms;
    while (rc == EBUSY && remaining_ms-- > 0) {
        rc = pthread_mutex_trylock(mutex);
        if (rc == EBUSY) {
            struct timespec nap = {0, 1000000L};
            nanosleep(&nap, NULL);
        }
    }
    return (rc == EBUSY) ? ETIMEDOUT : rc;
#else
    struct timespec ts;
    make_deadline(timeout_ms, &ts);
    return pthread_mutex_timedlock(mutex, &ts);
#endif
}

void airy_mtx_destroy(airy_mtx_t *mutex)
{
    pthread_mutex_destroy(mutex);
}

airy_mtx_t *airy_mtx_create(void)
{
    airy_mtx_t *mutex = (airy_mtx_t *)AIRY_MALLOC(sizeof(airy_mtx_t));
    if (mutex) {
        /* 非递归互斥量（与 airy_mtx_init 的递归属性为有意差异）：
         * corekern 同步测试契约依赖 create 路径的非递归语义
         * （已持有锁时 trylock 必须失败）。 */
        pthread_mutex_init(mutex, NULL);
    }
    return mutex;
}

void airy_mtx_free(airy_mtx_t *mutex)
{
    if (mutex) {
        pthread_mutex_destroy(mutex);
        AIRY_FREE(mutex);
    }
}

int airy_cond_init(airy_cond_t *cond)
{
    return pthread_cond_init(cond, NULL);
}

int airy_cond_wait(airy_cond_t *cond, airy_mtx_t *mutex)
{
    return pthread_cond_wait(cond, mutex);
}

int airy_cond_timedwait(airy_cond_t *cond, airy_mtx_t *mutex, uint32_t timeout_ms)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += timeout_ms / 1000;
    ts.tv_nsec += (timeout_ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) {
        ts.tv_sec++;
        ts.tv_nsec -= 1000000000;
    }
    int ret = pthread_cond_timedwait(cond, mutex, &ts);
    if (ret == ETIMEDOUT) {
        return AIRY_ERR_TIMEOUT;
    }
    return ret;
}

int airy_cond_signal(airy_cond_t *cond)
{
    return pthread_cond_signal(cond);
}

int airy_cond_broadcast(airy_cond_t *cond)
{
    return pthread_cond_broadcast(cond);
}

void airy_cond_destroy(airy_cond_t *cond)
{
    pthread_cond_destroy(cond);
}

airy_cond_t *airy_cond_create(void)
{
    airy_cond_t *cond = (airy_cond_t *)AIRY_MALLOC(sizeof(airy_cond_t));
    if (cond) {
        pthread_cond_init(cond, NULL);
    }
    return cond;
}

void airy_cond_free(airy_cond_t *cond)
{
    if (cond) {
        pthread_cond_destroy(cond);
        AIRY_FREE(cond);
    }
}

int airy_rwlock_init(airy_rwlock_t *lock)
{
    return lock ? pthread_rwlock_init(lock, NULL) : AIRY_EINVAL;
}

void airy_rwlock_destroy(airy_rwlock_t *lock)
{
    if (lock)
        pthread_rwlock_destroy(lock);
}

int airy_rwlock_rdlock(airy_rwlock_t *lock)
{
    return lock ? pthread_rwlock_rdlock(lock) : AIRY_EINVAL;
}

int airy_rwlock_wrlock(airy_rwlock_t *lock)
{
    return lock ? pthread_rwlock_wrlock(lock) : AIRY_EINVAL;
}

int airy_rwlock_tryrd(airy_rwlock_t *lock)
{
    return lock ? pthread_rwlock_tryrdlock(lock) : AIRY_EINVAL;
}

int airy_rwlock_trywr(airy_rwlock_t *lock)
{
    return lock ? pthread_rwlock_trywrlock(lock) : AIRY_EINVAL;
}

int airy_rwlock_timed(airy_rwlock_t *lock, bool write, uint32_t timeout_ms)
{
    if (!lock)
        return AIRY_EINVAL;
#if defined(__APPLE__) && defined(__MACH__)
    int rc = EBUSY;
    int64_t remaining_ms = (int64_t)timeout_ms;
    while (rc == EBUSY && remaining_ms-- > 0) {
        rc = write ? pthread_rwlock_trywrlock(lock) : pthread_rwlock_tryrdlock(lock);
        if (rc == EBUSY) {
            struct timespec nap = {0, 1000000L};
            nanosleep(&nap, NULL);
        }
    }
    return (rc == EBUSY) ? ETIMEDOUT : rc;
#else
    struct timespec ts;
    make_deadline(timeout_ms, &ts);
    return write ? pthread_rwlock_timedwrlock(lock, &ts)
                 : pthread_rwlock_timedrdlock(lock, &ts);
#endif
}

int airy_rwlock_unlock(airy_rwlock_t *lock)
{
    return lock ? pthread_rwlock_unlock(lock) : AIRY_EINVAL;
}

void airy_call_once(airy_once_t *once, void (*func)(void))
{
    pthread_once(once, func);
}

#endif
