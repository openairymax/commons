/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file airy_quality_safe.h
 * @brief 质量保障框架的安全算术与边界检查内联件。
 *
 * 由 airy_quality.h 在既有的宏定义之后包含，承载溢出检测算术、边界判定、
 * 带界内存操作与数值转换内联函数；包含顺序保证依赖的宏与错误码在调用
 * 点可见，对外 API 与原 airy_quality.h 完全等价。
 */

#ifndef AIRY_RT_QUALITY_SAFE_H
#define AIRY_RT_QUALITY_SAFE_H

/**
 * @brief Safe integer addition (detects overflow)
 * @param[in] a Operand a
 * @param[in] b Operand b
 * @param[out] result Result
 * @return 0 on success, -1 on overflow
 */
static inline int safe_add_int(int a, int b, int *result)
{
    if (!result)
        return AIRY_EINVAL;

    if ((b > 0 && a > INT_MAX - b) || (b < 0 && a < INT_MIN - b)) {
        return AIRY_EINVAL;
    }

    *result = a + b;
    return AIRY_SUCCESS;
}

/**
 * @brief Safe integer multiplication (detects overflow)
 * @param[in] a Operand a
 * @param[in] b Operand b
 * @param[out] result Result
 * @return 0 on success, -1 on overflow
 */
static inline int safe_mul_int(int a, int b, int *result)
{
    if (!result)
        return AIRY_EINVAL;

    if (a > 0) {
        if (b > 0 && a > INT_MAX / b)
            return AIRY_EINVAL;
        if (b < 0 && b < INT_MIN / a)
            return AIRY_EINVAL;
    } else if (a < 0) {
        if (b > 0 && a < INT_MIN / b)
            return AIRY_EINVAL;
        if (b < 0 && a > INT_MAX / b)
            return AIRY_EINVAL;
    }

    *result = a * b;
    return AIRY_SUCCESS;
}

/**
 * @brief Safe size_t addition (detects overflow)
 * @param[in] a Operand a
 * @param[in] b Operand b
 * @param[out] result Result
 * @return 0 on success, -1 on overflow
 */
static inline int safe_add_size(size_t a, size_t b, size_t *result)
{
    if (!result)
        return AIRY_EINVAL;

    if (a > SIZE_MAX - b) {
        return AIRY_EINVAL;
    }

    *result = a + b;
    return AIRY_SUCCESS;
}

/**
 * @brief Safe size_t multiplication (detects overflow)
 * @param[in] a Operand a
 * @param[in] b Operand b
 * @param[out] result Result
 * @return 0 on success, -1 on overflow
 */
static inline int safe_mul_size(size_t a, size_t b, size_t *result)
{
    if (!result)
        return AIRY_EINVAL;

    if (b != 0 && a > SIZE_MAX / b) {
        return AIRY_EINVAL;
    }

    *result = a * b;
    return AIRY_SUCCESS;
}

/**
 * @brief Check whether an array access is safe
 * @param[in] index Index
 * @param[in] size Array size
 * @return true if safe, false otherwise
 */
static inline bool is_safe_array_access(size_t index, size_t size)
{
    return index < size;
}

/**
 * @brief Check whether a pointer offset is safe
 * @param[in] ptr Base address pointer
 * @param[in] offset Offset
 * @param[in] size Buffer size
 * @return true if safe, false otherwise
 */
static inline bool is_safe_ptr_offset(const void *ptr, size_t offset, size_t size)
{
    if (!ptr || offset >= size) {
        return false;
    }
    return true;
}

/**
 * @brief Check whether a string copy is safe
 * @param[in] src Source string
 * @param[in] dest Destination buffer
 * @param[in] dest_size Destination buffer size
 * @return true if safe, false otherwise
 */
static inline bool is_safe_str_copy(const char *src, char *dest, size_t dest_size)
{
    if (!src || !dest || dest_size == 0) {
        return false;
    }

    if (strlen(src) >= dest_size) {
        return false;
    }

    return true;
}

/**
 * @brief Safe memory copy (with boundary checks)
 * @param[out] dest Destination buffer
 * @param[in] dest_size Destination buffer size
 * @param[in] src Source data
 * @param[in] src_size Source data size
 * @return 0 on success, -1 on invalid parameters or insufficient buffer
 */
static inline int safe_memcpy(void *dest, size_t dest_size, const void *src, size_t src_size)
{
    if (!dest || !src)
        return AIRY_EINVAL;
    if (src_size > dest_size)
        return AIRY_EINVAL;

    AIRY_MEMCPY(dest, src, src_size);
    return AIRY_SUCCESS;
}

/**
 * @brief Safe memory set (with boundary checks)
 * @param[out] dest Destination buffer
 * @param[in] dest_size Destination buffer size
 * @param[in] value Set value
 * @param[in] count Byte count
 * @return 0 on success, -1 on invalid parameters or out of range
 */
static inline int safe_memset(void *dest, size_t dest_size, int value, size_t count)
{
    if (!dest)
        return AIRY_EINVAL;
    if (count > dest_size)
        return AIRY_EINVAL;

    AIRY_MEMSET(dest, value, count);
    return AIRY_SUCCESS;
}

/**
 * @brief Safe int-to-size_t conversion (checks for negatives)
 * @param[in] value Integer value
 * @param[out] result Conversion result
 * @return 0 on success, -1 on negative overflow
 */
static inline int safe_int_to_size(int value, size_t *result)
{
    if (!result)
        return AIRY_EINVAL;
    if (value < 0)
        return AIRY_EINVAL;
    *result = (size_t)value;
    return AIRY_SUCCESS;
}

/**
 * @brief Safe size_t-to-int conversion (checks the range)
 * @param[in] value size_t value
 * @param[out] result Conversion result
 * @return 0 on success, -1 if out of int range
 */
static inline int safe_size_to_int(size_t value, int *result)
{
    if (!result)
        return AIRY_EINVAL;
    if (value > (size_t)INT_MAX)
        return AIRY_EINVAL;
    *result = (int)value;
    return AIRY_SUCCESS;
}

/**
 * @brief Safe double-to-int conversion (checks the range)
 * @param[in] value double value
 * @param[out] result Conversion result
 * @return 0 on success, -1 if out of range
 */
static inline int safe_double_to_int(double value, int *result)
{
    if (!result)
        return AIRY_EINVAL;
    if (value > (double)INT_MAX || value < (double)INT_MIN)
        return AIRY_EINVAL;
    *result = (int)value;
    return AIRY_SUCCESS;
}

#endif /* AIRY_RT_QUALITY_SAFE_H */
