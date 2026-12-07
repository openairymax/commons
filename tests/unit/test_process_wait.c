// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_process_wait.c
 * @brief 子进程等待语义回归（0.1.21 §45.23 P0-1）。
 *
 * 旧实现把剩余预算一次睡完：子进程提前退出仍等满 timeout（默认 30s），
 * 是 cupolas e2e 约 20s 延迟的根因。本文件以墙钟断言锁住两条语义：
 *   - early_exit：子进程立即退出、预算 30s，等待须在 500ms 内返回真实码；
 *   - timeout_accuracy：子进程活 5s、预算 500ms，等待须按 deadline 返回，
 *     偏差不超过一个分片，且超时后仍可 SIGKILL 并收割。
 *
 * 两个用例由 ctest 分条注册（commons_test_process_wait_early_exit /
 * commons_test_process_wait_timeout_accuracy），名称与施工卡一致。
 */

#include "platform.h"

#include <stdio.h>
#include <string.h>

#define TEST_ASSERT(cond, msg)                  \
    do {                                        \
        if (!(cond)) {                          \
            fprintf(stderr, "FAIL: %s\n", msg); \
            return 1;                           \
        }                                       \
    } while (0)

#if defined(_WIN32)
#define CASE_EXE "cmd.exe"
#define CASE_FLAG "/c"
#define CASE_QUIT "exit 7"
#define CASE_IDLE "ping -n 6 127.0.0.1 >nul"
#define CUT_SLACK_MS 1500
#else
#define CASE_EXE "/bin/sh"
#define CASE_FLAG "-c"
#define CASE_QUIT "exit 7"
#define CASE_IDLE "sleep 5"
#define CUT_SLACK_MS 900
#endif

static void show(const char *tag, int rc, int code, uint64_t ms)
{
    printf("%s: rc=%d code=%d elapsed=%llums\n", tag, rc, code,
           (unsigned long long)ms);
}

static int case_early_exit(void)
{
    char *argv[] = {(char *)CASE_EXE, (char *)CASE_FLAG, (char *)CASE_QUIT, NULL};
    airy_process_info_t proc;
    uint64_t t0, dt;
    int code = -1;
    int rc;

    TEST_ASSERT(airy_process_start(CASE_EXE, argv, NULL, &proc) == 0,
                "start should succeed");
    t0 = airy_time_ms();
    rc = airy_process_wait(&proc, 30000, &code);
    dt = airy_time_ms() - t0;
    show("early_exit", rc, code, dt);

    TEST_ASSERT(rc == 0, "wait should succeed for exited child");
    TEST_ASSERT(code == 7, "exit code should be propagated");
    TEST_ASSERT(dt < 500, "wait must return promptly, not burn the budget");
#if !defined(_WIN32)
    airy_process_close_pipes(&proc);
#endif
    return 0;
}

static int case_timeout(void)
{
    char *argv[] = {(char *)CASE_EXE, (char *)CASE_FLAG, (char *)CASE_IDLE, NULL};
    airy_process_info_t proc;
    uint64_t t0, dt;
    int code = -1;
    int rc;

    TEST_ASSERT(airy_process_start(CASE_EXE, argv, NULL, &proc) == 0,
                "start should succeed");
    t0 = airy_time_ms();
    rc = airy_process_wait(&proc, 500, &code);
    dt = airy_time_ms() - t0;
    show("timeout_accuracy", rc, code, dt);

    TEST_ASSERT(rc != 0, "short budget should time out");
    TEST_ASSERT(dt >= 400, "wait must not return before the deadline");
    TEST_ASSERT(dt < CUT_SLACK_MS, "timeout should track the budget");

    TEST_ASSERT(airy_process_kill(&proc) == 0, "kill should succeed");
    TEST_ASSERT(airy_process_wait(&proc, 5000, &code) == 0, "reap after kill");
#if !defined(_WIN32)
    airy_process_close_pipes(&proc);
#endif
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "early_exit") == 0) {
        return case_early_exit();
    }
    if (argc > 1 && strcmp(argv[1], "timeout_accuracy") == 0) {
        return case_timeout();
    }
    if (case_early_exit() != 0) {
        return 1;
    }
    return case_timeout();
}
