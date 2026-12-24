// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_platform_run.c
 * @brief airy_run_proc 选项化捕获执行的行为回归：输出/工作目录/超时/取消。
 */

#include "platform.h"
#include "cancel_token.h"

#include <stdio.h>
#include <string.h>

#if !defined(_WIN32)
#include <stdlib.h>
#include <unistd.h>

#define TEST_ASSERT(cond, msg)                 \
    do {                                       \
        if (!(cond)) {                         \
            fprintf(stderr, "FAIL: %s\n", msg); \
            return 1;                          \
        }                                      \
    } while (0)

#define TEST_RUN(fn)                                       \
    do {                                                   \
        printf("  %s...\n", #fn);                          \
        if (fn() != 0) {                                   \
            fprintf(stderr, "FAILED: %s\n", #fn);          \
            failures++;                                    \
        }                                                  \
    } while (0)

static int test_run_proc_ok(void)
{
    char *argv[] = {(char *) "/bin/sh", (char *) "-c", (char *) "printf 'runner-ok'", NULL};
    airy_process_opt_t opt = {0};
    char output[128] = {0};

    opt.redirect_stdout = 1;
    opt.redirect_stderr = 1;
    int rc = airy_run_proc(argv[0], argv, &opt, 5000, output, sizeof(output), NULL);

    TEST_ASSERT(rc == 0, "exit code should be 0");
    TEST_ASSERT(strstr(output, "runner-ok") != NULL, "stdout must be captured");
    return 0;
}

static int test_proc_cwd(void)
{
    char dir[] = "/tmp/airy-run-proc-XXXXXX";
    char output[512] = {0};
    TEST_ASSERT(mkdtemp(dir) != NULL, "temp dir");

    char *argv[] = {(char *) "/bin/sh", (char *) "-c", (char *) "pwd", NULL};
    airy_process_opt_t opt = {0};
    opt.working_dir = dir;
    opt.redirect_stdout = 1;
    int rc = airy_run_proc(argv[0], argv, &opt, 5000, output, sizeof(output), NULL);

    rmdir(dir);
    TEST_ASSERT(rc == 0, "pwd should succeed");
    TEST_ASSERT(strstr(output, dir) != NULL, "child must start in working_dir");
    return 0;
}

static int test_proc_tmo(void)
{
    char *argv[] = {(char *) "/bin/sh", (char *) "-c", (char *) "sleep 30", NULL};
    char output[64] = {0};

    int rc = airy_run_proc(argv[0], argv, NULL, 300, output, sizeof(output), NULL);
    TEST_ASSERT(rc == -2, "timeout must return -2");
    return 0;
}

static void *cancel_fire(void *arg)
{
    airy_sleep_ms(150);
    airy_cancel_token_cancel((airy_cancel_token_t *) arg);
    return NULL;
}

static int test_proc_cancel(void)
{
    char *argv[] = {(char *) "/bin/sh", (char *) "-c", (char *) "sleep 30", NULL};
    char output[64] = {0};
    airy_cancel_token_t token;
    airy_thread_t th;

    TEST_ASSERT(airy_cancel_token_init(&token) == 0, "token init");
    TEST_ASSERT(airy_platform_thread_create(&th, cancel_fire, &token) == 0, "thread create");
    int rc = airy_run_proc(argv[0], argv, NULL, 0, output, sizeof(output), &token);
    TEST_ASSERT(airy_platform_thread_join(th, NULL) == 0, "thread join");
    airy_cancel_token_destroy(&token);
    TEST_ASSERT(rc == AIRY_PROCESS_RC_CANCELED, "cancel must return -3");
    return 0;
}

int main(void)
{
    int failures = 0;

    printf("=== airy_run_proc tests ===\n");
    TEST_RUN(test_run_proc_ok);
    TEST_RUN(test_proc_cwd);
    TEST_RUN(test_proc_tmo);
    TEST_RUN(test_proc_cancel);
    printf("=== %s ===\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
#else
int main(void)
{
    printf("SKIP: airy_run_proc tests not applicable on Windows\n");
    return 0;
}
#endif
