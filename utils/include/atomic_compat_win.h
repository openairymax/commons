/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file atomic_compat_win.h
 * @brief Windows Interlocked 原子原语实现（由 atomic_compat_platform.h
 *        按平台选择引入）。
 */

#ifndef AIRY_RT_ATOMIC_COMPAT_WIN_H
#define AIRY_RT_ATOMIC_COMPAT_WIN_H

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC system_header
#endif

/* ====================================================================
 * Windows implementation: Interlocked API
 * ==================================================================== */
#if defined(_WIN32)

#include <intrin.h>
#include <stdint.h>
#include <windows.h>

#define _Atomic volatile

/* See C11 branch: call sites cast to (atomic_void_ptr_t *) only. */
typedef void *volatile atomic_void_ptr_t;

static inline char atomic_load_8(volatile char *ptr, memory_order order)
{
    (void)order;
    return *ptr;
}

static inline void atomic_store_8(volatile char *ptr, char value, memory_order order)
{
    (void)order;
    *ptr = value;
}

/* 8/16-bit Interlocked* helpers are x64-only Windows SDK inline functions; on
 * x86 they are undeclared (C4013 -> /WX C2220, G3 probe run 34196374140).
 * Emulate them with a CAS loop over the containing aligned 32-bit word,
 * touching only the masked byte/half field.
 *
 * The _8 family uses the CAS emulation on BOTH ABIs: the x64 SDK helpers act
 * on the enclosing 16-bit unit, so sign-extension and inter-byte carry corrupt
 * the neighbour byte, and the previous hand-rolled 8-bit CAS was a
 * non-atomic check-then-set.  The _16 family keeps the x64 SDK helpers (a
 * 16-bit RMW on a 16-bit-aligned short is in-domain and atomic). */
static inline char atomic_exchange_8(volatile char *ptr, char desired, memory_order order)
{
    (void)order;
    volatile LONG *word = (volatile LONG *)((uintptr_t)ptr & ~(uintptr_t)3);
    const int shift = (int)((uintptr_t)ptr & 3u) * 8;
    const LONG mask = 0xFFL << shift;
    LONG old = *word, prev, next;
    for (;;) {
        next = (old & ~mask) | ((LONG)(unsigned char)desired << shift);
        prev = InterlockedCompareExchange(word, next, old);
        if (prev == old)
            return (char)(((unsigned long)prev & (unsigned long)mask) >> shift);
        old = prev;
    }
}

static inline int atomic_compare_exchange_strong_8(volatile char *ptr, char *expected, char desired,
                                                   memory_order success, memory_order failure)
{
    (void)success;
    (void)failure;
    volatile LONG *word = (volatile LONG *)((uintptr_t)ptr & ~(uintptr_t)3);
    const int shift = (int)((uintptr_t)ptr & 3u) * 8;
    const LONG mask = 0xFFL << shift;
    LONG old = *word, prev, next;
    for (;;) {
        const char cur = (char)(((unsigned long)old & (unsigned long)mask) >> shift);
        if (cur != *expected) {
            *expected = cur;
            return 0;
        }
        next = (old & ~mask) | ((LONG)(unsigned char)desired << shift);
        prev = InterlockedCompareExchange(word, next, old);
        if (prev == old)
            return 1;
        old = prev;
    }
}

static inline char atomic_fetch_add_8(volatile char *ptr, char value, memory_order order)
{
    (void)order;
    volatile LONG *word = (volatile LONG *)((uintptr_t)ptr & ~(uintptr_t)3);
    const int shift = (int)((uintptr_t)ptr & 3u) * 8;
    const LONG mask = 0xFFL << shift;
    LONG old = *word, prev, next;
    for (;;) {
        const char cur = (char)(((unsigned long)old & (unsigned long)mask) >> shift);
        next = (old & ~mask) | ((LONG)(unsigned char)(cur + value) << shift);
        prev = InterlockedCompareExchange(word, next, old);
        if (prev == old)
            return cur;
        old = prev;
    }
}

static inline char atomic_fetch_sub_8(volatile char *ptr, char value, memory_order order)
{
    (void)order;
    volatile LONG *word = (volatile LONG *)((uintptr_t)ptr & ~(uintptr_t)3);
    const int shift = (int)((uintptr_t)ptr & 3u) * 8;
    const LONG mask = 0xFFL << shift;
    LONG old = *word, prev, next;
    for (;;) {
        const char cur = (char)(((unsigned long)old & (unsigned long)mask) >> shift);
        next = (old & ~mask) | ((LONG)(unsigned char)(cur - value) << shift);
        prev = InterlockedCompareExchange(word, next, old);
        if (prev == old)
            return cur;
        old = prev;
    }
}


static inline short atomic_load_16(volatile short *ptr, memory_order order)
{
    (void)order;
    return *ptr;
}

static inline void atomic_store_16(volatile short *ptr, short value, memory_order order)
{
    (void)order;
    *ptr = value;
}

static inline short atomic_exchange_16(volatile short *ptr, short desired, memory_order order)
{
    (void)order;
#ifdef _WIN64
    return (short)InterlockedExchange16((volatile SHORT *)ptr, desired);
#else
    volatile LONG *word = (volatile LONG *)((uintptr_t)ptr & ~(uintptr_t)3);
    const int shift = (int)((uintptr_t)ptr & 2u) * 8;
    const LONG mask = 0xFFFFL << shift;
    LONG old = *word, prev, next;
    for (;;) {
        next = (old & ~mask) | ((LONG)(unsigned short)desired << shift);
        prev = InterlockedCompareExchange(word, next, old);
        if (prev == old)
            return (short)(((unsigned long)prev & (unsigned long)mask) >> shift);
        old = prev;
    }
#endif
}

static inline int atomic_compare_exchange_strong_16(volatile short *ptr, short *expected,
                                                    short desired, memory_order success,
                                                    memory_order failure)
{
    (void)success;
    (void)failure;
#ifdef _WIN64
    short old = (short)InterlockedCompareExchange16((volatile SHORT *)ptr, desired, *expected);
    if (old == *expected)
        return 1;
    *expected = old;
    return 0;
#else
    volatile LONG *word = (volatile LONG *)((uintptr_t)ptr & ~(uintptr_t)3);
    const int shift = (int)((uintptr_t)ptr & 2u) * 8;
    const LONG mask = 0xFFFFL << shift;
    LONG old = *word, prev, next;
    for (;;) {
        const short cur = (short)(((unsigned long)old & (unsigned long)mask) >> shift);
        if (cur != *expected) {
            *expected = cur;
            return 0;
        }
        next = (old & ~mask) | ((LONG)(unsigned short)desired << shift);
        prev = InterlockedCompareExchange(word, next, old);
        if (prev == old)
            return 1;
        old = prev;
    }
#endif
}

static inline short atomic_fetch_add_16(volatile short *ptr, short value, memory_order order)
{
    (void)order;
#ifdef _WIN64
    return (short)InterlockedExchangeAdd16((volatile SHORT *)ptr, value);
#else
    volatile LONG *word = (volatile LONG *)((uintptr_t)ptr & ~(uintptr_t)3);
    const int shift = (int)((uintptr_t)ptr & 2u) * 8;
    const LONG mask = 0xFFFFL << shift;
    LONG old = *word, prev, next;
    for (;;) {
        const short cur = (short)(((unsigned long)old & (unsigned long)mask) >> shift);
        next = (old & ~mask) | ((LONG)(unsigned short)(cur + value) << shift);
        prev = InterlockedCompareExchange(word, next, old);
        if (prev == old)
            return cur;
        old = prev;
    }
#endif
}

static inline short atomic_fetch_sub_16(volatile short *ptr, short value, memory_order order)
{
    (void)order;
#ifdef _WIN64
    return (short)InterlockedExchangeAdd16((volatile SHORT *)ptr, -value);
#else
    volatile LONG *word = (volatile LONG *)((uintptr_t)ptr & ~(uintptr_t)3);
    const int shift = (int)((uintptr_t)ptr & 2u) * 8;
    const LONG mask = 0xFFFFL << shift;
    LONG old = *word, prev, next;
    for (;;) {
        const short cur = (short)(((unsigned long)old & (unsigned long)mask) >> shift);
        next = (old & ~mask) | ((LONG)(unsigned short)(cur - value) << shift);
        prev = InterlockedCompareExchange(word, next, old);
        if (prev == old)
            return cur;
        old = prev;
    }
#endif
}


static inline long atomic_load_32(volatile long *ptr, memory_order order)
{
    (void)order;
    MemoryBarrier();
    return *ptr;
}

static inline void atomic_store_32(volatile long *ptr, long value, memory_order order)
{
    (void)order;
    *ptr = value;
    MemoryBarrier();
}

static inline long atomic_exchange_32(volatile long *ptr, long desired, memory_order order)
{
    (void)order;
    return (long)InterlockedExchange((volatile LONG *)ptr, desired);
}

static inline int atomic_compare_exchange_strong_32(volatile long *ptr, long *expected,
                                                    long desired, memory_order success,
                                                    memory_order failure)
{
    (void)success;
    (void)failure;
    long old = (long)InterlockedCompareExchange((volatile LONG *)ptr, desired, *expected);
    if (old == *expected)
        return 1;
    *expected = old;
    return 0;
}

static inline long atomic_fetch_add_32(volatile long *ptr, long value, memory_order order)
{
    (void)order;
    return (long)InterlockedExchangeAdd((volatile LONG *)ptr, value);
}

static inline long atomic_fetch_sub_32(volatile long *ptr, long value, memory_order order)
{
    (void)order;
    return (long)InterlockedExchangeAdd((volatile LONG *)ptr, -value);
}


static inline __int64 atomic_load_64(volatile __int64 *ptr, memory_order order)
{
    (void)order;
    MemoryBarrier();
    return *ptr;
}

static inline void atomic_store_64(volatile __int64 *ptr, __int64 value, memory_order order)
{
    (void)order;
    *ptr = value;
    MemoryBarrier();
}

static inline __int64 atomic_exchange_64(volatile __int64 *ptr, __int64 desired, memory_order order)
{
    (void)order;
    return (__int64)InterlockedExchange64((volatile LONGLONG *)ptr, desired);
}

static inline int atomic_compare_exchange_strong_64(volatile __int64 *ptr, __int64 *expected,
                                                    __int64 desired, memory_order success,
                                                    memory_order failure)
{
    (void)success;
    (void)failure;
    __int64 old =
        (__int64)InterlockedCompareExchange64((volatile LONGLONG *)ptr, desired, *expected);
    if (old == *expected)
        return 1;
    *expected = old;
    return 0;
}

static inline __int64 atomic_fetch_add_64(volatile __int64 *ptr, __int64 value, memory_order order)
{
    (void)order;
    return (__int64)InterlockedExchangeAdd64((volatile LONGLONG *)ptr, value);
}

static inline __int64 atomic_fetch_sub_64(volatile __int64 *ptr, __int64 value, memory_order order)
{
    (void)order;
    return (__int64)InterlockedExchangeAdd64((volatile LONGLONG *)ptr, -value);
}


static inline void *atomic_load_ptr(void *volatile *ptr, memory_order order)
{
    (void)order;
    MemoryBarrier();
    return *ptr;
}

static inline void atomic_store_ptr(void *volatile *ptr, void *value, memory_order order)
{
    (void)order;
    *ptr = value;
    MemoryBarrier();
}

static inline void *atomic_exchange_ptr(void *volatile *ptr, void *desired, memory_order order)
{
    (void)order;
    return InterlockedExchangePointer(ptr, desired);
}

static inline int atomic_compare_exchange_strong_ptr(void *volatile *ptr, void **expected,
                                                     void *desired, memory_order success,
                                                     memory_order failure)
{
    (void)success;
    (void)failure;
    void *old = InterlockedCompareExchangePointer(ptr, desired, *expected);
    if (old == *expected)
        return 1;
    *expected = old;
    return 0;
}


#ifdef _WIN64
#define atomic_fetch_add_size(p, v, o) (__int64)atomic_fetch_add_64((__int64 *)(p), (__int64)(v), o)
#define atomic_fetch_sub_size(p, v, o) (__int64)atomic_fetch_sub_64((__int64 *)(p), (__int64)(v), o)
#define atomic_load_size(p, o) (size_t)atomic_load_64((__int64 *)(p), o)
#define atomic_store_size(p, v, o) atomic_store_64((__int64 *)(p), (__int64)(v), o)
#else
#define atomic_fetch_add_size(p, v, o) (long)atomic_fetch_add_32((long *)(p), (long)(v), o)
#define atomic_fetch_sub_size(p, v, o) (long)atomic_fetch_sub_32((long *)(p), (long)(v), o)
#define atomic_load_size(p, o) (size_t)atomic_load_32((long *)(p), o)
#define atomic_store_size(p, v, o) atomic_store_32((long *)(p), (long)(v), o)
#endif


static inline double atomic_load_double(volatile double *ptr, memory_order order)
{
    (void)order;
    return *ptr;
}

static inline void atomic_store_double(volatile double *ptr, double value, memory_order order)
{
    (void)order;
    *ptr = value;
}

static inline double atomic_fetch_add_double(volatile double *ptr, double value, memory_order order)
{
    (void)order;
    double old = *ptr;
    *ptr += value;
    return old;
}

#endif /* _WIN32 */

#endif /* AIRY_RT_ATOMIC_COMPAT_WIN_H */
