/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file safe_string_utils.h
 * @brief Safe string handling utilities.
 *
 * Provides safe string operation functions replacing unsafe
 * strcpy/strcat/sprintf/gets etc. All functions perform boundary checks
 * and NULL pointer validation to prevent buffer overflows, following
 * section 3.2.2 of the AgentRT secure coding standard.
 */

#ifndef AIRY_RT_SAFE_STRING_UTILS_H
#define AIRY_RT_SAFE_STRING_UTILS_H

#include "airy_abi.h"

#include <stdarg.h>
#include <stdio.h>

AIRY_ABI_BEGIN


int safe_strcpy(char *dest, const char *src, size_t dest_size);

/**
 * @brief 向定长缓冲区追加格式化内容，返回新的写入偏移。
 *
 * snprintf() 返回的是"本应写入"的长度而非实际写入长度；若把该值直接累加
 * 到偏移上，一旦发生截断 off 就会越过 cap，随后 cap - off 下溢为巨大
 * size_t，导致越界写。本函数在截断时把偏移钳位到 cap - 1，后续追加自动
 * 失效，从而把任意长度的格式化输出收敛在缓冲区内。
 *
 * @param buf 目标缓冲区（非 NULL）
 * @param cap 缓冲区容量（含结尾 NUL）
 * @param off 当前写入偏移；>= cap 时不再写入
 * @param fmt printf 风格格式串
 * @return 新的写入偏移（始终 <= cap - 1；cap 为 0 时返回 0）
 */
static inline size_t safe_fmt_append(char *buf, size_t cap, size_t off, const char *fmt, ...)
{
    if (!buf || cap == 0)
        return 0;
    if (off >= cap)
        return cap - 1;

    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + off, cap - off, fmt, ap);
    va_end(ap);
    if (n < 0)
        return off;
    if ((size_t)n >= cap - off)
        return cap - 1;
    return off + (size_t)n;
}


int safe_strcat(char *dest, const char *src, size_t dest_size);


int safe_sprintf(char *dest, size_t dest_size, const char *fmt, ...);


size_t safe_strlen(const char *str, size_t max_len);


int safe_strcmp(const char *str1, const char *str2, size_t max_len);


char *safe_strdup_with_limit(const char *str, size_t max_copy_len);


void secure_clear(void *buf, size_t size);


bool validate_string_input(const char *str, size_t max_len);


bool validate_pointer(const void *ptr);


bool validate_range(int64_t value, int64_t min_val, int64_t max_val);


bool is_valid_ascii(const char *str, size_t len);


void *safe_malloc(size_t size, const char *purpose);


void *safe_calloc(size_t count, size_t size, const char *purpose);


void *safe_realloc(void *ptr, size_t new_size, const char *purpose);

AIRY_ABI_END

#endif /* AIRY_RT_SAFE_STRING_UTILS_H */
