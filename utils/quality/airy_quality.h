/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file airy_quality.h
 * @brief AgentRT code quality assurance framework.
 *
 * Provides standardized code quality assurance utilities:
 * - Input validation macros (NULL check, range check, type check)
 * - Error handling macros (safe return, error propagation)
 * - Resource management macros (RAII pattern, automatic cleanup)
 * - Boundary check macros (array bounds, integer overflow)
 *
 * Follows the E-1 security-by-design, E-3 resource determinism, and E-6
 * error traceability principles.
 */

#ifndef AIRY_RT_QUALITY_H
#define AIRY_RT_QUALITY_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include "error.h"


void *airy_malloc(size_t size);
void *airy_calloc(size_t num, size_t size);
void airy_free(const void *ptr);

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @addtogroup quality_assurance
 * @{
 */


/**
 * @brief Check that a pointer is not NULL; return the error code if it is
 */
#ifndef AIRY_CHECK_NULL
#define AIRY_CHECK_NULL(ptr, error_code) \
    do {                                 \
        if ((ptr) == NULL) {             \
            return (error_code);         \
        }                                \
    } while (0)
#endif

/**
 * @brief Check that a pointer is not NULL; jump to the error label if it is
 */
#define AIRY_CHECK_NULL_GOTO(ptr, label, error_code) \
    do {                                             \
        if ((ptr) == NULL) {                         \
            err = (error_code);                      \
            goto label;                              \
        }                                            \
    } while (0)

/**
 * @brief Check a condition; return the error code if it does not hold
 */
#define AIRY_CHECK_CONDITION(cond, error_code) \
    do {                                       \
        if (!(cond)) {                         \
            return (error_code);               \
        }                                      \
    } while (0)

/**
 * @brief Check a condition; jump to the error label if it does not hold
 */
#define AIRY_CHECK_CONDITION_GOTO(cond, label, error_code) \
    do {                                                   \
        if (!(cond)) {                                     \
            err = (error_code);                            \
            goto label;                                    \
        }                                                  \
    } while (0)

/**
 * @brief Check that a value is within [min, max]
 */
#define AIRY_CHECK_RANGE(value, min_val, max_val, error_code) \
    do {                                                      \
        if ((value) < (min_val) || (value) > (max_val)) {     \
            return (error_code);                              \
        }                                                     \
    } while (0)

/**
 * @brief Check that a value is at least the minimum
 */
#define AIRY_CHECK_MIN(value, min_val, error_code) \
    do {                                           \
        if ((value) < (min_val)) {                 \
            return (error_code);                   \
        }                                          \
    } while (0)

/**
 * @brief Check that a value is at most the maximum
 */
#define AIRY_CHECK_MAX(value, max_val, error_code) \
    do {                                           \
        if ((value) > (max_val)) {                 \
            return (error_code);                   \
        }                                          \
    } while (0)

/**
 * @brief Check that a string's length is within the allowed range
 */
#define AIRY_CHECK_STR_LEN(str, max_len, error_code) \
    do {                                             \
        if (!(str) || strlen((str)) > (max_len)) {   \
            return (error_code);                     \
        }                                            \
    } while (0)

/**
 * @brief Check that an array index is valid
 */
#define AIRY_CHECK_ARRAY_INDEX(index, array_size, error_code) \
    do {                                                      \
        if ((index) >= (array_size)) {                        \
            return (error_code);                              \
        }                                                     \
    } while (0)

/**
 * @brief Check that a string is neither NULL nor empty
 */
#define AIRY_CHECK_EMPTY(str, error_code)        \
    do {                                         \
        if ((str) == NULL || (str)[0] == '\0') { \
            return (error_code);                 \
        }                                        \
    } while (0)

/**
 * @brief Check that an array index is in bounds (compatibility macro)
 */
#define AIRY_CHECK_BOUNDS(idx, size, error_code) AIRY_CHECK_ARRAY_INDEX((idx), (size), (error_code))


/**
 * @brief Execute an operation safely; jump to the cleanup label on failure
 */
#define AIRY_SAFE_EXEC(expr, cleanup_label, error_var) \
    do {                                               \
        int _ret = (expr);                             \
        if (_ret != 0) {                               \
            (error_var) = _ret;                        \
            goto cleanup_label;                        \
        }                                              \
    } while (0)

/**
 * @brief Allocate memory safely; jump to the cleanup label on failure
 */
#define AIRY_SAFE_ALLOC(var, size, cleanup_label, error_var) \
    do {                                                     \
        (var) = airy_malloc((size));                         \
        if (!(var)) {                                        \
            (error_var) = -1;                                \
            goto cleanup_label;                              \
        }                                                    \
    } while (0)

/**
 * @brief Allocate and zero memory safely; jump to the cleanup label on failure
 */
#define AIRY_SAFE_CALLOC(var, size, cleanup_label, error_var) \
    do {                                                      \
        (var) = airy_calloc(1, (size));                       \
        if (!(var)) {                                         \
            (error_var) = -1;                                 \
            goto cleanup_label;                               \
        }                                                     \
    } while (0)

/**
 * @brief Log an error and return
 */
#define AIRY_LOG_ERROR_AND_RETURN(error_code, fmt, ...) \
    do {                                                \
        /* log the error */                             \
        return (error_code);                            \
    } while (0)


/**
 * @brief Begin a RAII-style resource guard scope
 */
#define AIRY_RESOURCE_GUARD_SCOPE_BEGIN() {

/**
 * @brief End a RAII-style resource guard scope
 */
#define AIRY_RESOURCE_GUARD_SCOPE_END() }

/**
 * @brief Macro for automatic resource release (for local variables)
 */
#ifndef AIRY_AUTO_FREE
#define AIRY_AUTO_FREE(ptr) \
    __attribute__((cleanup(airy_auto_free))) char **_auto_##ptr = &(char *)(ptr)
#endif

/**
 * @brief Macro for automatic file-descriptor close
 */
#define AIRY_AUTO_CLOSE(fd) __attribute__((cleanup(airy_auto_close))) int *_auto_##fd = &(fd)

/**
 * @brief Free memory safely and set the pointer to NULL
 */
#define AIRY_SAFE_FREE(ptr)   \
    do {                      \
        if ((ptr) != NULL) {  \
            airy_free((ptr)); \
            (ptr) = NULL;     \
        }                     \
    } while (0)

/**
 * @brief Free memory securely: zero it before releasing (SEC-15 compliance)
 *
 * Used for memory holding sensitive data (API keys, tokens, passwords,
 * etc.), preventing data remnants on the heap from leaking.
 *
 * @note Only valid for memory allocated via airy_mem_alloc/malloc
 * @note Sets the pointer to NULL after freeing, preventing use-after-free
 *
 * BAN-247: sensitive data must be zeroed before release
 */
#ifndef AIRY_SECURE_FREE
#define AIRY_SECURE_FREE(ptr, size)                 \
    do {                                            \
        if ((ptr) != NULL) {                        \
            if ((size) > 0) {                       \
                airy_explicit_bzero((ptr), (size)); \
            }                                       \
            free((ptr));                            \
            (ptr) = NULL;                           \
        }                                           \
    } while (0)
#endif

/**
 * @brief Securely free memory (auto-size version for known types)
 *
 * Usage: AIRY_SECURE_FREE_T(my_struct_ptr, my_struct_t)
 */
#define AIRY_SECURE_FREE_T(ptr, type) AIRY_SECURE_FREE((ptr), sizeof(type))

/**
 * @brief Explicit memory zeroing (prevents the compiler from optimizing
 *        away the memset)
 *
 * Uses a volatile function pointer so the compiler cannot optimize away
 * the zeroing. This is critical for erasing security-sensitive data.
 */
static inline void airy_explicit_bzero(void *s, size_t n)
{
    if (s == NULL || n == 0)
        return;
    volatile unsigned char *p = (volatile unsigned char *)s;
    while (n--) {
        *p++ = 0;
    }
}


/**
 * @brief Validate that a value is non-negative
 */
static inline bool airy_validate_non_negative(int value)
{
    return value >= 0;
}

/**
 * @brief Validate that a value is positive
 */
static inline bool airy_validate_positive(int value)
{
    return value > 0;
}

/**
 * @brief Validate that a value is a valid percentage [0, 100]
 */
static inline bool airy_validate_percentage(float value)
{
    return value >= 0.0f && value <= 100.0f;
}

/**
 * @brief Validate that a value is a valid probability [0, 1]
 */
static inline bool airy_validate_probability(float value)
{
    return value >= 0.0f && value <= 1.0f;
}

/**
 * @brief Validate that a priority is within the valid range
 */
static inline bool airy_validate_priority(int priority, int min_val, int max_val)
{
    return priority >= min_val && priority <= max_val;
}


#include "airy_quality_safe.h"

/** @} */
#ifdef __cplusplus
}
#endif

#endif /* AIRY_RT_QUALITY_H */
