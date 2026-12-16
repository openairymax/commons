/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file atomic_compat_platform.h
 * @brief 平台选择与基础原子原语：C11 stdatomic（Linux/macOS）、
 *        Interlocked（Windows）与 __atomic 回退（POSIX）；后两支实现已拆至
 *        atomic_compat_win.h 与 atomic_compat_fallback.h。
 *        Split from atomic_compat.h (0.1.6 大文件拆分).
 */

#ifndef AIRY_RT_ATOMIC_COMPAT_PLATFORM_H
#define AIRY_RT_ATOMIC_COMPAT_PLATFORM_H

/* MSVC：本文件末尾有一对 #pragma warning(pop)，顶部须配对一个
 * push，否则报 C4193（unexpected pop）；/WX 下随即 C2220。GCC-only 的
 * #pragma GCC diagnostic* 均位于排除 _MSC_VER 的分支内，MSVC 不会见到
 * （C4068），此处仍屏蔽未知 pragma 以防后续在非守卫区新增。 */
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4068 4069)
#endif

/* MSVC 不识别 #pragma GCC（C4068），warnings-as-errors 下即 C2220 */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC system_header
#endif

#if defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L) && !defined(_WIN32) && \
    !defined(AIRY_NO_STDATOMIC) && !defined(_MSC_VER)


#ifndef AIRY_COREKERN_STDATOMIC_SHIM
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#include_next <stdatomic.h>
#pragma GCC diagnostic pop
#endif

#define AIRY_USE_STDATOMIC 1

/* C11 分支的窄原语族是三平台统一公开接口（带位宽后缀，与 Windows/POSIX
 * 分支同名同义），products 域直接消费。此处仅保留有真实调用者的成员；
 * 零消费成员（exchange_32/64、CAS_64、8/16 全族）已删除，泛型风格调用
 * 由系统 stdatomic 原语直接承担。 */

static inline int atomic_load_32(volatile _Atomic int *ptr, memory_order order)
{
    return (int)atomic_load_explicit(ptr, order);
}
static inline void atomic_store_32(volatile _Atomic int *ptr, int val, memory_order order)
{
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstringop-overflow="
    atomic_store_explicit(ptr, val, order);
#pragma GCC diagnostic pop
}
static inline int atomic_fetch_add_32(volatile _Atomic int *ptr, int val, memory_order order)
{
    return (int)atomic_fetch_add_explicit(ptr, val, order);
}
static inline int atomic_fetch_sub_32(volatile _Atomic int *ptr, int val, memory_order order)
{
    return (int)atomic_fetch_sub_explicit(ptr, val, order);
}
static inline _Bool atomic_compare_exchange_strong_32(volatile _Atomic int *ptr, int *expected,
                                                      int desired, memory_order succ,
                                                      memory_order fail)
{
    return atomic_compare_exchange_strong_explicit(ptr, expected, desired, succ, fail);
}
static inline int64_t atomic_load_64(volatile _Atomic int64_t *ptr, memory_order order)
{
    return (int64_t)atomic_load_explicit(ptr, order);
}
static inline void atomic_store_64(volatile _Atomic int64_t *ptr, int64_t val, memory_order order)
{
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstringop-overflow="
    atomic_store_explicit(ptr, val, order);
#pragma GCC diagnostic pop
}
static inline int64_t atomic_fetch_add_64(volatile _Atomic int64_t *ptr, int64_t val,
                                          memory_order order)
{
    return (int64_t)atomic_fetch_add_explicit(ptr, val, order);
}
static inline int64_t atomic_fetch_sub_64(volatile _Atomic int64_t *ptr, int64_t val,
                                          memory_order order)
{
    return (int64_t)atomic_fetch_sub_explicit(ptr, val, order);
}

static inline void *atomic_load_ptr(_Atomic(void *) *ptr, memory_order order)
{
    return (void *)atomic_load_explicit(ptr, order);
}
static inline void atomic_store_ptr(_Atomic(void *) *ptr, void *val, memory_order order)
{
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstringop-overflow="
    atomic_store_explicit(ptr, val, order);
#pragma GCC diagnostic pop
}
static inline void *atomic_exchange_ptr(_Atomic(void *) *ptr, void *val, memory_order order)
{
    return (void *)atomic_exchange_explicit(ptr, val, order);
}
static inline _Bool atomic_compare_exchange_strong_ptr(_Atomic(void *) *ptr, void **expected,
                                                       void *desired, memory_order succ,
                                                       memory_order fail)
{
    return atomic_compare_exchange_strong_explicit(ptr, expected, desired, succ, fail);
}

/* Portable name for "atomic void* object" so call sites can cast to
 * (atomic_void_ptr_t *) without spelling _Atomic themselves.  Clang rejects
 * "_Atomic void **" as "pointer to _Atomic void" (ill-formed), and the
 * _Atomic->volatile macro below would corrupt "_Atomic(void *)" when the
 * Windows/fallback branches are active, so each branch defines its own
 * typedef instead. */
typedef _Atomic(void *) atomic_void_ptr_t;

#else


typedef enum {
    memory_order_relaxed = 0,
    memory_order_consume = 1,
    memory_order_acquire = 2,
    memory_order_release = 3,
    memory_order_acq_rel = 4,
    memory_order_seq_cst = 5
} memory_order;

#define AIRY_USE_STDATOMIC 0

#endif

/* Windows 与 POSIX 回退实现分别迁入独立头（0.1.21 §45.200 拆件）：
 * 平台选择只在此处落一次，头文件体积保持在单文件上限内。 */
#if defined(_WIN32)
#include "atomic_compat_win.h"
#elif !AIRY_USE_STDATOMIC
#include "atomic_compat_fallback.h"
#endif

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#endif /* AIRY_RT_ATOMIC_COMPAT_PLATFORM_H */
