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
 * 子进程直接复用本测试二进制（self-spawn），不经过 shell：Windows 下
 * cmd.exe 的 /c 引号规则会把 "exit 7" 当成命令名，导致用例误报。
 *
 * 两个用例由 ctest 分条注册（commons_test_process_wait_early_exit /
 * commons_test_process_wait_timeout_accuracy），名称与施工卡一致。
 */

#include "platform.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <signal.h>
#include <unistd.h>
#endif

#define TEST_ASSERT(cond, msg)                  \
    do {                                        \
        if (!(cond)) {                          \
            fprintf(stderr, "FAIL: %s\n", msg); \
            return 1;                           \
        }                                       \
    } while (0)

/* 子进程模式：由本二进制自身执行，避免 shell 解释与跨平台命令差异。 */
#define CHILD_QUIT "child_quit"
#define CHILD_SLEEP "child_sleep"
#define CHILD_TREE "child_tree"
#define CHILD_NOPIPE "child_nopipe"

/* 超时用例允许的分片抖动上限。 */
#define CUT_SLACK_MS 900

static const char *g_self;

static void show(const char *tag, int rc, int code, uint64_t ms)
{
    printf("%s: rc=%d code=%d elapsed=%llums\n", tag, rc, code,
           (unsigned long long)ms);
}

static int case_early_exit(void)
{
    char *argv[] = {(char *)g_self, (char *)CHILD_QUIT, NULL};
    airy_process_info_t proc;
    uint64_t t0, dt;
    int code = -1;
    int rc;

    TEST_ASSERT(airy_process_start(g_self, argv, NULL, &proc) == 0,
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


#if !defined(_WIN32)
static int case_group_kill(void)
{
    char path[64];
    char *argv[] = {(char *)g_self, (char *)CHILD_TREE, path, NULL};
    airy_process_info_t proc;
    int code = -1;
    pid_t grand = -1;
    int tries = 0;

    snprintf(path, sizeof(path), "/tmp/airy_pg_%ld", (long)getpid());
    TEST_ASSERT(airy_process_start(g_self, argv, NULL, &proc) == 0, "group: start");
    while (tries++ < 100 && grand <= 0) {
        FILE *f = fopen(path, "r");
        if (f) {
            if (fscanf(f, "%d", (int *)&grand) != 1)
                grand = 0;
            fclose(f);
        }
        if (grand <= 0)
            airy_sleep_ms(20);
    }
    unlink(path);
    TEST_ASSERT(grand > 0, "group: grandchild pid recorded");
    TEST_ASSERT(airy_process_kill(&proc) == 0, "group: kill ok");
    TEST_ASSERT(airy_process_wait(&proc, 5000, &code) == 0, "group: reap child");
    airy_process_close_pipes(&proc);
    airy_sleep_ms(50);
    TEST_ASSERT(kill(grand, 0) != 0 && errno == ESRCH, "group: grandchild killed");
    return 0;
}
#endif


#if !defined(_WIN32)
static int case_capture_pipe_eof(void)
{
    char *argv[] = {(char *)g_self, (char *)CHILD_NOPIPE, NULL};
    char out[64] = "x";
    uint64_t t0 = airy_time_ms();
    int rc = airy_process_run_capture(g_self, argv, NULL, 300, out, sizeof(out));
    uint64_t dt = airy_time_ms() - t0;
    TEST_ASSERT(rc == -2, "capture: pipe EOF must still honor timeout");
    TEST_ASSERT(dt >= 250 && dt < 1200, "capture: timeout prompt");
    return 0;
}
#endif

static int case_timeout(void)
{
    char *argv[] = {(char *)g_self, (char *)CHILD_SLEEP, NULL};
    airy_process_info_t proc;
    uint64_t t0, dt;
    int code = -1;
    int rc;

    TEST_ASSERT(airy_process_start(g_self, argv, NULL, &proc) == 0,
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

#if AIRY_PLATFORM_WINDOWS
/* Windows CRT 命令行转义回归（0.1.21 复审：argv 构造自进程主文件解出）。
 * 该符号只在 Windows 分支编译，故用例只在 Windows 腿注册与执行。 */
void airy_win_build_argv(const char *executable, char *const argv[], char *cmdline, size_t cap);

static int case_win_argv(void)
{
    char *argv[] = {(char *)"app.exe", (char *)"plain", (char *)"with space",
                    (char *)"quote\"inside", (char *)"trail\\",
                    (char *)"C:\\dir with space\\", NULL};
    char line[512];

    airy_win_build_argv("C:\\Program Files\\app.exe", argv, line, sizeof(line));
    TEST_ASSERT(strstr(line, "\"C:\\Program Files\\app.exe\"") != NULL,
                "executable with spaces must be quoted");
    TEST_ASSERT(strstr(line, " plain") != NULL, "plain argument stays bare");
    TEST_ASSERT(strstr(line, "\"with space\"") != NULL, "space argument is quoted");
    TEST_ASSERT(strstr(line, "\"quote\\\"inside\"") != NULL, "embedded quote is escaped");
    TEST_ASSERT(strstr(line, " trail\\") != NULL, "trailing backslash kept when bare");
    TEST_ASSERT(strstr(line, "\"C:\\dir with space\\\\\"") != NULL,
                "tail backslash doubles before the closing quote");
    return 0;
}
#endif

int main(int argc, char **argv)
{
    g_self = argv[0];

#if !defined(_WIN32)
    if (argc > 3 && strcmp(argv[1], CHILD_TREE) == 0) {
        pid_t g = fork();
        if (g == 0) {
            airy_sleep_ms(60000);
            _exit(0);
        }
        FILE *f = fopen(argv[2], "w");
        if (f) {
            fprintf(f, "%d\n", (int)g);
            fclose(f);
        }
        airy_sleep_ms(60000);
        return 0;
    }
#endif
#if !defined(_WIN32)
    if (argc > 1 && strcmp(argv[1], CHILD_NOPIPE) == 0) {
        close(1);
        close(2);
        airy_sleep_ms(5000);
        return 0;
    }
#endif
    if (argc > 1 && strcmp(argv[1], CHILD_QUIT) == 0) {
        return 7;
    }
    if (argc > 1 && strcmp(argv[1], CHILD_SLEEP) == 0) {
        airy_sleep_ms(5000);
        return 0;
    }
    if (argc > 1 && strcmp(argv[1], "early_exit") == 0) {
        return case_early_exit();
    }
    if (argc > 1 && strcmp(argv[1], "timeout_accuracy") == 0) {
        return case_timeout();
    }
#if AIRY_PLATFORM_WINDOWS
    if (argc > 1 && strcmp(argv[1], "win_argv") == 0) {
        return case_win_argv();
    }
#endif
    if (case_early_exit() != 0) {
        return 1;
    }
#if !defined(_WIN32)
    if (case_group_kill() != 0) {
        return 1;
    }
    if (case_capture_pipe_eof() != 0) {
        return 1;
    }
#endif
    return case_timeout();
}
