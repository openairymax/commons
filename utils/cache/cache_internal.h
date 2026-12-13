/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file cache_internal.h
 * @brief 缓存内部共享常量（不入公共 ABI 头）。
 *
 * 桶数与哈希函数必须同源：哈希函数用桶数取模，桶数组用桶数定长，两者
 * 各写一个 1024 时，改一处就得到「桶外下标」——越界写，且只在容量增长
 * 时才暴露。字符串编解码已独立成 cache_string.c，常量随之提到这里，
 * 由引擎与编解码两个 TU 共用一份定义。
 */

#ifndef AIRY_RT_CACHE_INTERNAL_H
#define AIRY_RT_CACHE_INTERNAL_H

#define CACHE_HASH_SIZE 1024u

#endif /* AIRY_RT_CACHE_INTERNAL_H */
