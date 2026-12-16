/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file atomic_compat_fallback.h
 * @brief POSIX 回退路径的 GCC/Clang __atomic 原子原语实现（由
 *        atomic_compat_platform.h 按平台选择引入）。
 */

#ifndef AIRY_RT_ATOMIC_COMPAT_FALLBACK_H
#define AIRY_RT_ATOMIC_COMPAT_FALLBACK_H

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC system_header
#endif

/* ====================================================================
 * POSIX fallback implementation: GCC/Clang __atomic builtins
 * Used when AIRY_USE_STDATOMIC=0 and not Windows
 * ==================================================================== */
#if !AIRY_USE_STDATOMIC

#define _Atomic volatile

/* See C11 branch: call sites cast to (atomic_void_ptr_t *) only. */
typedef void *volatile atomic_void_ptr_t;

static inline char atomic_load_8(volatile char *ptr, memory_order order)
{
    return __atomic_load_n(ptr, (int)order);
}
static inline void atomic_store_8(volatile char *ptr, char value, memory_order order)
{
    __atomic_store_n(ptr, value, (int)order);
}
static inline char atomic_exchange_8(volatile char *ptr, char desired, memory_order order)
{
    return (char)__atomic_exchange_n(ptr, desired, (int)order);
}
static inline int atomic_compare_exchange_strong_8(volatile char *ptr, char *expected, char desired,
                                                   memory_order success, memory_order failure)
{
    return __atomic_compare_exchange_n(ptr, expected, desired, 0, (int)success, (int)failure);
}
static inline char atomic_fetch_add_8(volatile char *ptr, char value, memory_order order)
{
    return (char)__atomic_fetch_add(ptr, value, (int)order);
}
static inline char atomic_fetch_sub_8(volatile char *ptr, char value, memory_order order)
{
    return (char)__atomic_fetch_sub(ptr, value, (int)order);
}

static inline short atomic_load_16(volatile short *ptr, memory_order order)
{
    return __atomic_load_n(ptr, (int)order);
}
static inline void atomic_store_16(volatile short *ptr, short value, memory_order order)
{
    __atomic_store_n(ptr, value, (int)order);
}
static inline short atomic_exchange_16(volatile short *ptr, short desired, memory_order order)
{
    return (short)__atomic_exchange_n(ptr, desired, (int)order);
}
static inline int atomic_compare_exchange_strong_16(volatile short *ptr, short *expected,
                                                    short desired, memory_order success,
                                                    memory_order failure)
{
    return __atomic_compare_exchange_n(ptr, expected, desired, 0, (int)success, (int)failure);
}
static inline short atomic_fetch_add_16(volatile short *ptr, short value, memory_order order)
{
    return (short)__atomic_fetch_add(ptr, value, (int)order);
}
static inline short atomic_fetch_sub_16(volatile short *ptr, short value, memory_order order)
{
    return (short)__atomic_fetch_sub(ptr, value, (int)order);
}

static inline long atomic_load_32(volatile long *ptr, memory_order order)
{
    return __atomic_load_n(ptr, (int)order);
}
static inline void atomic_store_32(volatile long *ptr, long value, memory_order order)
{
    __atomic_store_n(ptr, value, (int)order);
}
static inline long atomic_exchange_32(volatile long *ptr, long desired, memory_order order)
{
    return __atomic_exchange_n(ptr, desired, (int)order);
}
static inline int atomic_compare_exchange_strong_32(volatile long *ptr, long *expected,
                                                    long desired, memory_order success,
                                                    memory_order failure)
{
    return __atomic_compare_exchange_n(ptr, expected, desired, 0, (int)success, (int)failure);
}
static inline long atomic_fetch_add_32(volatile long *ptr, long value, memory_order order)
{
    return __atomic_fetch_add(ptr, value, (int)order);
}
static inline long atomic_fetch_sub_32(volatile long *ptr, long value, memory_order order)
{
    return __atomic_fetch_sub(ptr, value, (int)order);
}

static inline int64_t atomic_load_64(volatile int64_t *ptr, memory_order order)
{
    return __atomic_load_n(ptr, (int)order);
}
static inline void atomic_store_64(volatile int64_t *ptr, int64_t value, memory_order order)
{
    __atomic_store_n(ptr, value, (int)order);
}
static inline int64_t atomic_exchange_64(volatile int64_t *ptr, int64_t desired, memory_order order)
{
    return __atomic_exchange_n(ptr, desired, (int)order);
}
static inline int atomic_compare_exchange_strong_64(volatile int64_t *ptr, int64_t *expected,
                                                    int64_t desired, memory_order success,
                                                    memory_order failure)
{
    return __atomic_compare_exchange_n(ptr, expected, desired, 0, (int)success, (int)failure);
}
static inline int64_t atomic_fetch_add_64(volatile int64_t *ptr, int64_t value, memory_order order)
{
    return __atomic_fetch_add(ptr, value, (int)order);
}
static inline int64_t atomic_fetch_sub_64(volatile int64_t *ptr, int64_t value, memory_order order)
{
    return __atomic_fetch_sub(ptr, value, (int)order);
}

static inline void *atomic_load_ptr(void *volatile *ptr, memory_order order)
{
    return __atomic_load_n(ptr, (int)order);
}
static inline void atomic_store_ptr(void *volatile *ptr, void *value, memory_order order)
{
    __atomic_store_n(ptr, value, (int)order);
}
static inline void *atomic_exchange_ptr(void *volatile *ptr, void *desired, memory_order order)
{
    return __atomic_exchange_n(ptr, desired, (int)order);
}
static inline int atomic_compare_exchange_strong_ptr(void *volatile *ptr, void **expected,
                                                     void *desired, memory_order success,
                                                     memory_order failure)
{
    return __atomic_compare_exchange_n(ptr, expected, desired, 0, (int)success, (int)failure);
}

#define atomic_fetch_add_size(p, v, o) __atomic_fetch_add(p, v, (int)o)
#define atomic_fetch_sub_size(p, v, o) __atomic_fetch_sub(p, v, (int)o)
#define atomic_load_size(p, o) __atomic_load_n(p, (int)o)
#define atomic_store_size(p, v, o) __atomic_store_n(p, v, (int)o)

static inline double atomic_load_double(volatile double *ptr, memory_order order)
{
    double val;
    __atomic_load((const double *)ptr, &val, (int)order);
    return val;
}
static inline void atomic_store_double(volatile double *ptr, double value, memory_order order)
{
    __atomic_store(ptr, &value, (int)order);
}
static inline double atomic_fetch_add_double(volatile double *ptr, double value, memory_order order)
{
    double old;
    __atomic_load((const double *)ptr, &old, (int)memory_order_relaxed);
    double new_val;
    do {
        new_val = old + value;
    } while (
        !__atomic_compare_exchange_n(ptr, &old, new_val, 0, (int)order, (int)memory_order_relaxed));
    return old;
}

#endif /* Platform selection */

#endif /* AIRY_RT_ATOMIC_COMPAT_FALLBACK_H */
