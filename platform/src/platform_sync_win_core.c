// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_sync_win_core.c
 * @brief Windows 同步后端：线程创建/回收与互斥量、条件变量。
 */

#include "platform_internal.h"

#include <errno.h>

#if AIRY_PLATFORM_WINDOWS

/* CreateThread 回调必须是 __stdcall（LPTHREAD_START_ROUTINE），而
 * airy_thread_func_t 为默认 __cdecl；x86 上直接强转会调用约定不匹配
 * 导致栈不平衡。经参数块转发：param 指向 {func, arg, ...}。
 *
 * POSIX 语义中 pthread_join 可回填线程入口返回值（retval）；CreateThread
 * 仅提供 DWORD 退出码，无法承载 void* 返回值。此处以 registry 记录
 * 每个存活线程的上下文：入口返回后先写 ctx->result 再置 state=done，
 * join 等待句柄就绪后即可读取并释放；detach 通过 state 状态机协调由
 * 线程自释或 detach 侧释放，保证上下文恰好释放一次。 */
typedef struct airy_thread_win_ctx {
    airy_thread_func_t func;
    void *arg;
    void *result;
    HANDLE h;
    /* 0=running, 1=done（入口已返回）, 2=detach 已请求（线程退出时自释）,
     * 3=已释放 */
    volatile LONG state;
    struct airy_thread_win_ctx *next;
} airy_thread_win_ctx_t;

static SRWLOCK g_airy_thread_win_guard = SRWLOCK_INIT;
static airy_thread_win_ctx_t *g_airy_thread_win_list = NULL;

static void airy_thread_win_register(airy_thread_win_ctx_t *c)
{
    AcquireSRWLockExclusive(&g_airy_thread_win_guard);
    c->next = g_airy_thread_win_list;
    g_airy_thread_win_list = c;
    ReleaseSRWLockExclusive(&g_airy_thread_win_guard);
}

static airy_thread_win_ctx_t *airy_thread_win_unlink(HANDLE thread)
{
    airy_thread_win_ctx_t *c = NULL;
    AcquireSRWLockExclusive(&g_airy_thread_win_guard);
    airy_thread_win_ctx_t **pp = &g_airy_thread_win_list;
    while (*pp != NULL) {
        if ((*pp)->h == thread) {
            c = *pp;
            *pp = c->next;
            break;
        }
        pp = &(*pp)->next;
    }
    ReleaseSRWLockExclusive(&g_airy_thread_win_guard);
    return c;
}

static DWORD WINAPI airy_thread_start_routine(LPVOID param)
{
    airy_thread_win_ctx_t *ctx = (airy_thread_win_ctx_t *)param;
    ctx->result = ctx->func(ctx->arg);
    /* 先记 done 再释放：join 只有在句柄 signaled（入口已返回）后才会读
     * result，此时 state 必然 >= 1；detach 若先行请求（prev==2）则由本
     * 线程完成自释。 */
    LONG prev = InterlockedExchange(&ctx->state, 1);
    if (prev == 2) {
        InterlockedExchange(&ctx->state, 3);
        AIRY_FREE(ctx);
    }
    return 0;
}

/* 回收已从 registry 摘出的线程上下文：线程尚存则请其退出时自释
 * （state 0→2），已退出则本侧直接释放（state 1→3）。恰好一次。 */
static void airy_thread_win_reclaim(airy_thread_win_ctx_t *ctx)
{
    for (;;) {
        LONG s = ctx->state;
        if (s == 0) {
            if (InterlockedCompareExchange(&ctx->state, 2, 0) == 0)
                break; /* 线程退出时自释（routine prev==2 分支） */
        } else if (s == 1) {
            if (InterlockedCompareExchange(&ctx->state, 3, 1) == 1) {
                AIRY_FREE(ctx);
                break;
            }
        } else if (s == 3) {
            break;
        } else if (s == 2) {
            break;
        }
    }
}

int airy_platform_thread_create(airy_thread_t *thread, airy_thread_func_t func, void *arg)
{
    airy_thread_win_ctx_t *ctx =
        (airy_thread_win_ctx_t *)AIRY_MALLOC(sizeof(airy_thread_win_ctx_t));
    if (!ctx)
        return AIRY_ENOMEM;
    ctx->func = func;
    ctx->arg = arg;
    ctx->result = NULL;
    ctx->h = NULL;
    ctx->state = 0;
    ctx->next = NULL;
    /* 先入 registry 再 CreateThread：即使线程瞬间跑完，join 也能命中 */
    airy_thread_win_register(ctx);
    HANDLE h = CreateThread(NULL, 0, airy_thread_start_routine, ctx, 0, NULL);
    if (h == NULL) {
        DWORD err = GetLastError();
        AcquireSRWLockExclusive(&g_airy_thread_win_guard);
        airy_thread_win_ctx_t **pp = &g_airy_thread_win_list;
        while (*pp != NULL && *pp != ctx)
            pp = &(*pp)->next;
        if (*pp == ctx)
            *pp = ctx->next;
        ReleaseSRWLockExclusive(&g_airy_thread_win_guard);
        AIRY_FREE(ctx);
        return (int)err;
    }
    ctx->h = h;
    *thread = h;
    return 0;
}

int airy_platform_thread_join(airy_thread_t thread, void **retval)
{
    if (!thread)
        return AIRY_EINVAL;
    airy_thread_win_ctx_t *ctx = airy_thread_win_unlink(thread);
    DWORD result = WaitForSingleObject(thread, INFINITE);
    if (result != WAIT_OBJECT_0) {
        if (ctx)
            airy_thread_win_reclaim(ctx);
        CloseHandle(thread);
        return AIRY_EINVAL;
    }
    if (retval && ctx)
        *retval = ctx->result;
    if (ctx) {
        InterlockedExchange(&ctx->state, 3);
        AIRY_FREE(ctx);
    }
    CloseHandle(thread);
    return 0;
}

int airy_platform_thread_detach(airy_thread_t thread)
{
    /* Windows has no pthread_detach equivalent: closing the thread handle
     * drops our reference; the thread keeps running and its resources are
     * reclaimed by the system when it exits. After detach the thread must
     * not be joined. 上下文经 state 状态机由运行线程退出时自释（detach 在
     * 线程尚存时置 state=2），或由本函数在线程已退出后直接回收。 */
    airy_thread_win_ctx_t *ctx = airy_thread_win_unlink(thread);
    if (ctx) {
        airy_thread_win_reclaim(ctx);
    }
    if (thread != NULL) {
        CloseHandle(thread);
    }
    return 0;
}

/* CRITICAL_SECTION 零初始化兼容（Windows）。
 *
 * POSIX 端 pthread_mutex_t 全零 == PTHREAD_MUTEX_INITIALIZER，既有代码
 * 大量以 `static airy_mtx_t lock;` 声明互斥量后直接 airy_mtx_lock()。
 * Windows 的 CRITICAL_SECTION 必须经 InitializeCriticalSection 才能使用。
 * 初始化状态不能用 DebugInfo==NULL 判断：Windows 默认不在 CS 中保留调试
 * 信息，导致每次加锁都重复 InitializeCriticalSection，重置仍被其他线程
 * 持有的临界区（Owner 变 0，退出时报 0xC0000264）。
 *
 * 以登记表记录已 Initialize 的实例（含 create 的非递归标记，因为
 * CRITICAL_SECTION 恒递归，trylock 需自属检测模拟 POSIX 非递归语义）。
 * 零初始化对象按需补做一次初始化；已持有对象由 OwningThread 快速跳过。 */
typedef struct {
    airy_mtx_t *mutex;
    bool nonrecursive;
} airy_mtx_slot_t;

typedef struct {
    SRWLOCK guard;
    airy_mtx_slot_t *items;
    size_t count;
    size_t cap;
} airy_mtx_registry_t;

static airy_mtx_registry_t g_airy_mtx_reg = {SRWLOCK_INIT, NULL, 0, 0};

static bool airy_mtx_reg_store(airy_mtx_t *mutex, bool nonrecursive)
{
    for (size_t i = 0; i < g_airy_mtx_reg.count; i++) {
        if (g_airy_mtx_reg.items[i].mutex == mutex) {
            g_airy_mtx_reg.items[i].nonrecursive = nonrecursive;
            return true;
        }
    }
    if (g_airy_mtx_reg.count == g_airy_mtx_reg.cap) {
        size_t ncap = g_airy_mtx_reg.cap ? g_airy_mtx_reg.cap * 2 : 16;
        airy_mtx_slot_t *ni = (airy_mtx_slot_t *)AIRY_MALLOC(ncap * sizeof(*ni));
        if (!ni)
            return false;
        if (g_airy_mtx_reg.items) {
            for (size_t i = 0; i < g_airy_mtx_reg.count; i++)
                ni[i] = g_airy_mtx_reg.items[i];
            AIRY_FREE(g_airy_mtx_reg.items);
        }
        g_airy_mtx_reg.items = ni;
        g_airy_mtx_reg.cap = ncap;
    }
    g_airy_mtx_reg.items[g_airy_mtx_reg.count].mutex = mutex;
    g_airy_mtx_reg.items[g_airy_mtx_reg.count].nonrecursive = nonrecursive;
    g_airy_mtx_reg.count++;
    return true;
}

static bool airy_mtx_reg_add(airy_mtx_t *mutex, bool nonrecursive)
{
    AcquireSRWLockExclusive(&g_airy_mtx_reg.guard);
    bool done = airy_mtx_reg_store(mutex, nonrecursive);
    ReleaseSRWLockExclusive(&g_airy_mtx_reg.guard);
    return done;
}

static bool airy_mtx_reg_remove(airy_mtx_t *mutex)
{
    bool found = false;
    AcquireSRWLockExclusive(&g_airy_mtx_reg.guard);
    for (size_t i = 0; i < g_airy_mtx_reg.count; i++) {
        if (g_airy_mtx_reg.items[i].mutex == mutex) {
            g_airy_mtx_reg.items[i] = g_airy_mtx_reg.items[--g_airy_mtx_reg.count];
            found = true;
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_airy_mtx_reg.guard);
    return found;
}

static bool airy_mtx_reg_get(airy_mtx_t *mutex, bool *nonrecursive)
{
    bool found = false;
    AcquireSRWLockShared(&g_airy_mtx_reg.guard);
    for (size_t i = 0; i < g_airy_mtx_reg.count; i++) {
        if (g_airy_mtx_reg.items[i].mutex == mutex) {
            if (nonrecursive)
                *nonrecursive = g_airy_mtx_reg.items[i].nonrecursive;
            found = true;
            break;
        }
    }
    ReleaseSRWLockShared(&g_airy_mtx_reg.guard);
    return found;
}

static void airy_mtx_ensure_initialized(airy_mtx_t *mutex)
{
    if (!mutex || mutex->OwningThread != NULL)
        return;
    AcquireSRWLockExclusive(&g_airy_mtx_reg.guard);
    bool known = false;
    for (size_t i = 0; i < g_airy_mtx_reg.count; i++) {
        if (g_airy_mtx_reg.items[i].mutex == mutex) {
            known = true;
            break;
        }
    }
    if (!known) {
        InitializeCriticalSection(mutex);
        if (!airy_mtx_reg_store(mutex, false))
            DeleteCriticalSection(mutex);
    }
    ReleaseSRWLockExclusive(&g_airy_mtx_reg.guard);
}

int airy_mtx_init_ex(airy_mtx_t *mutex, bool recursive)
{
    /* CRITICAL_SECTION 天生递归：recursive=false 无法在 Windows 落地，
     * 请求方只能得到递归语义（与 POSIX 端 init_ex 的严格分型不同）。 */
    (void)recursive;
    if (!mutex)
        return -1;
    InitializeCriticalSection(mutex);
    if (!airy_mtx_reg_add(mutex, false)) {
        DeleteCriticalSection(mutex);
        return -1;
    }
    return 0;
}

int airy_mtx_init(airy_mtx_t *mutex)
{
    return airy_mtx_init_ex(mutex, true);
}

int airy_mtx_lock(airy_mtx_t *mutex)
{
    airy_mtx_ensure_initialized(mutex);
    EnterCriticalSection(mutex);
    return 0;
}

int airy_mtx_trylock(airy_mtx_t *mutex)
{
    if (!mutex)
        return -1;
    airy_mtx_ensure_initialized(mutex);
    bool nonrecursive = false;
    if (airy_mtx_reg_get(mutex, &nonrecursive) && nonrecursive &&
        mutex->OwningThread == (HANDLE)(uintptr_t)GetCurrentThreadId()) {
        return EBUSY;
    }
    return TryEnterCriticalSection(mutex) ? 0 : EBUSY;
}

int airy_mtx_unlock(airy_mtx_t *mutex)
{
    LeaveCriticalSection(mutex);
    return 0;
}

int airy_mtx_timed(airy_mtx_t *mutex, uint32_t timeout_ms)
{
    DWORD start_tick = GetTickCount();
    while (!TryEnterCriticalSection(mutex)) {
        if (GetTickCount() - start_tick >= (DWORD)timeout_ms) {
            return ETIMEDOUT;
        }
        Sleep(1);
    }
    return 0;
}

void airy_mtx_destroy(airy_mtx_t *mutex)
{
    if (!mutex)
        return;
    airy_mtx_reg_remove(mutex);
    DeleteCriticalSection(mutex);
}

airy_mtx_t *airy_mtx_create(void)
{
    airy_mtx_t *mutex = (airy_mtx_t *)AIRY_MALLOC(sizeof(airy_mtx_t));
    if (mutex) {
        InitializeCriticalSection(mutex);
        if (!airy_mtx_reg_add(mutex, true)) {
            DeleteCriticalSection(mutex);
            AIRY_FREE(mutex);
            return NULL;
        }
    }
    return mutex;
}

void airy_mtx_free(airy_mtx_t *mutex)
{
    if (mutex) {
        airy_mtx_reg_remove(mutex);
        DeleteCriticalSection(mutex);
        AIRY_FREE(mutex);
    }
}

int airy_cond_init(airy_cond_t *cond)
{
    InitializeConditionVariable(cond);
    return 0;
}

int airy_cond_wait(airy_cond_t *cond, airy_mtx_t *mutex)
{
    airy_mtx_ensure_initialized(mutex);
    return SleepConditionVariableCS(cond, mutex, INFINITE) ? 0 : -1;
}

int airy_cond_timedwait(airy_cond_t *cond, airy_mtx_t *mutex, uint32_t timeout_ms)
{
    airy_mtx_ensure_initialized(mutex);
    BOOL result = SleepConditionVariableCS(cond, mutex, timeout_ms);
    if (!result) {
        DWORD err = GetLastError();
        if (err == ERROR_TIMEOUT) {
            return AIRY_ERR_TIMEOUT;
        }
        return AIRY_EINVAL;
    }
    return 0;
}

int airy_cond_signal(airy_cond_t *cond)
{
    WakeConditionVariable(cond);
    return 0;
}

int airy_cond_broadcast(airy_cond_t *cond)
{
    WakeAllConditionVariable(cond);
    return 0;
}

void airy_cond_destroy(airy_cond_t *cond)
{
    (void)cond;
}

airy_cond_t *airy_cond_create(void)
{
    airy_cond_t *cond = (airy_cond_t *)AIRY_MALLOC(sizeof(airy_cond_t));
    if (cond) {
        InitializeConditionVariable(cond);
    }
    return cond;
}

void airy_cond_free(airy_cond_t *cond)
{
    if (cond) {
        AIRY_FREE(cond);
    }
}

#endif
