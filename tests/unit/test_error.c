// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_error.c
 * @brief error.h 单元测试
 */

#include "airy_memory.h"
#include "airy_types.h"
#include "error.h"
#include "platform.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_ASSERT(condition, message)              \
    do {                                             \
        if (!(condition)) {                          \
            fprintf(stderr, "✗FAIL: %s\n", message); \
            return 1;                                \
        }                                            \
    } while (0)

#define TEST_RUN(test_func)                                    \
    do {                                                       \
        printf("🧪 Running %s...\n", #test_func);              \
        if (test_func() != 0) {                                \
            fprintf(stderr, "✗Test failed: %s\n", #test_func); \
            failed_tests++;                                    \
        } else {                                               \
            printf("✔PASS: %s\n", #test_func);                 \
            passed_tests++;                                    \
        }                                                      \
    } while (0)

static int passed_tests = 0;
static int failed_tests = 0;

/**
 * @brief 测试错误码定义
 */
static int test_error_codes(void)
{
    TEST_ASSERT(AIRY_SUCCESS == 0, "AIRY_SUCCESS should be 0");
    TEST_ASSERT(AIRY_EUNKNOWN != 0, "AIRY_EUNKNOWN should be non-zero");
    TEST_ASSERT(AIRY_EINVAL != 0, "AIRY_EINVAL should be non-zero");
    TEST_ASSERT(AIRY_ENOMEM != 0, "AIRY_ENOMEM should be non-zero");

    printf("  Error codes: OK\n");
    return 0;
}

/**
 * @brief 测试错误字符串转换
 */
static int test_error_strings(void)
{
    const char *str;

    str = airy_strerror(AIRY_SUCCESS);
    TEST_ASSERT(str != NULL, "Error string for SUCCESS should not be NULL");

    str = airy_strerror(AIRY_EUNKNOWN);
    TEST_ASSERT(str != NULL, "Error string for EUNKNOWN should not be NULL");

    str = airy_strerror(AIRY_EINVAL);
    TEST_ASSERT(str != NULL, "Error string for EINVAL should not be NULL");

    str = airy_strerror(AIRY_ENOMEM);
    TEST_ASSERT(str != NULL, "Error string for ENOMEM should not be NULL");

    str = airy_strerror(-999);
    TEST_ASSERT(str != NULL, "Error string for unknown code should not be NULL");

    printf("  Error strings: OK\n");
    return 0;
}

static void *stats_race_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < 200; i++) {
        airy_err_push_ex(AIRY_ERR_NEG(AIRY_EINVAL), __FILE__, __LINE__, __func__,
                         "error stats race probe");
    }
    airy_err_thread_cleanup();
    return NULL;
}

static int test_error_stats_thread_safety(void)
{
    airy_err_stats_t before;
    airy_err_get_stats(&before);

    airy_thread_t th[8];
    for (int i = 0; i < 8; i++) {
        TEST_ASSERT(airy_platform_thread_create(&th[i], stats_race_worker, NULL) == 0,
                    "error stats race thread must start");
    }
    for (int i = 0; i < 8; i++) {
        airy_platform_thread_join(th[i], NULL);
    }

    airy_err_stats_t after;
    airy_err_get_stats(&after);
    TEST_ASSERT(after.total_errors == before.total_errors + 8 * 200,
                "all concurrent error pushes must be counted exactly once");

    printf("  Error stats thread safety: OK\n");
    return 0;
}

int main(void)
{
    printf("===========================================\n");
    printf("  agentrt/commons/error unit tests\n");
    printf("===========================================\n\n");

    TEST_RUN(test_error_codes);
    TEST_RUN(test_error_strings);
    TEST_RUN(test_error_stats_thread_safety);

    printf("\n===========================================\n");
    printf("  Results: %d passed, %d failed\n", passed_tests, failed_tests);
    printf("===========================================\n");

    return failed_tests > 0 ? 1 : 0;
}
