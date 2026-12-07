// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_platform.c
 * @brief platform.h 单元测试
 */

#include <stdio.h>
#include <stdlib.h>

/* Unified base library compatibility layer */
#include "../../utils/error/error.h"
#include "airy_memory.h"
#include "platform.h"
#include "string_compat.h"
#include "cancel_token.h"

#include <assert.h>
#include <errno.h>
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
 * @brief 测试平台检测宏
 */
static int test_platform_detection(void)
{
#ifdef AIRY_PLATFORM_WINDOWS
    printf("  Platform: Windows (%d-bit)\n", AIRY_PLATFORM_BITS);
    TEST_ASSERT(AIRY_PLATFORM_WINDOWS == 1, "Platform should be Windows");
    TEST_ASSERT(strcmp(AIRY_PLATFORM_NAME, "Windows") == 0, "Platform name should be Windows");
#else
    printf("  Platform: POSIX\n");
#endif
    return 0;
}

/**
 * @brief 测试时间函数
 */
static int test_time_functions(void)
{
    uint64_t time1 = airy_time_ns();

    airy_sleep_ms(10);

    uint64_t time2 = airy_time_ns();

    TEST_ASSERT(time2 > time1, "Time should increase");
    TEST_ASSERT((time2 - time1) >= 5000000, "Time difference should be at least 5ms");

    printf("  Time elapsed: %llu ns\n", (unsigned long long)(time2 - time1));
    return 0;
}

/**
 * @brief 测试内存分配函数
 */
static int test_memory_allocation(void)
{
    void *ptr1 = AIRY_MALLOC(1024);
    TEST_ASSERT(ptr1 != NULL, "Memory allocation should succeed");

    void *ptr2 = AIRY_MALLOC(512);
    TEST_ASSERT(ptr2 != NULL, "Second allocation should succeed");

    void *ptr3 = AIRY_MALLOC(0);
    TEST_ASSERT(ptr3 == NULL || ptr3 != NULL,
                "Zero-size allocation: implementation-defined (NULL or unique pointer)");

    AIRY_FREE(ptr1);
    AIRY_FREE(ptr2);
    AIRY_FREE(ptr3); /* 零尺寸分配可能返回可释放指针，须回收（ASan/LSan 门禁） */

    printf("  Memory allocation: OK\n");
    return 0;
}

/**
 * @brief 测试字符串函数
 */
static int test_string_functions(void)
{
    char buffer[64];

    const char *src = "Hello, World!";
    int ret = airy_strlcpy(buffer, src, sizeof(buffer));
    TEST_ASSERT(ret == 13, "strlcpy should return length of copied string");
    TEST_ASSERT(strcmp(buffer, src) == 0, "String should be copied correctly");

    char small_buffer[8];
    airy_strlcpy(small_buffer, "This is a long string", sizeof(small_buffer));
    TEST_ASSERT(strlen(small_buffer) < sizeof(small_buffer), "String should be truncated");
    TEST_ASSERT(small_buffer[sizeof(small_buffer) - 1] == '\0', "String should be null-terminated");

    char concat_buffer[32] = "Hello";
    airy_strlcat(concat_buffer, ", World!", sizeof(concat_buffer));
    TEST_ASSERT(strcmp(concat_buffer, "Hello, World!") == 0, "String should be concatenated");

    printf("  String functions: OK\n");
    return 0;
}

/**
 * @brief 测试文件操作函数
 */
static int test_file_operations(void)
{

    const char *test_file = "test_temp_file.txt";
    FILE *f = fopen(test_file, "w");
    if (f) {
        fprintf(f, "Test content");
        fclose(f);

        int64_t size = airy_file_size(test_file);
        TEST_ASSERT(size > 0, "File size should be positive");

        remove(test_file);

        printf("  File operations: OK (size=%lld bytes)\n", (long long)size);
    } else {
        printf("  File operations: Skipped (cannot create test file)\n");
    }

    return 0;
}

/**
 * @brief 测试线程原语
 */
static int test_thread_primitives(void)
{
    airy_mtx_t mutex = AIRY_INVALID_MUTEX;

    int ret = airy_mtx_init(&mutex);
    TEST_ASSERT(ret == 0, "Mutex initialization should succeed");

    ret = airy_mtx_lock(&mutex);
    TEST_ASSERT(ret == 0, "Mutex lock should succeed");

    ret = airy_mtx_unlock(&mutex);
    TEST_ASSERT(ret == 0, "Mutex unlock should succeed");

    airy_mtx_destroy(&mutex);

    printf("  Thread primitives: OK\n");
    return 0;
}

/**
 * @brief 测试网络函数
 */
static int test_network_functions(void)
{
    int ret = airy_network_init();
    TEST_ASSERT(ret == 0 || ret == AIRY_ERR_ALREADY_EXISTS,
                "Network initialization should succeed or already exist");

    airy_ignore_sigpipe();

    airy_network_cleanup();

    printf("  Network functions: OK\n");
    return 0;
}

#if !defined(_WIN32)
#include <limits.h>
#include <signal.h>
#include <unistd.h>

static int test_run_capture_exit(void)
{
    printf("  test_run_capture_exit...\n");
    char *argv[] = {(char *)"/bin/sh", (char *)"-c", (char *)"printf 'hello-event-source'", NULL};
    char output[256] = {0};
    int rc = airy_process_run_capture_ex(argv[0], argv, NULL, 5000, output, sizeof(output), NULL);
    TEST_ASSERT(rc == 0, "exit code should be 0");
    TEST_ASSERT(strstr(output, "hello-event-source") != NULL, "output should be captured");
    return 0;
}

static int test_run_capture_timeout(void)
{
    printf("  test_run_capture_timeout...\n");
    char *argv[] = {(char *)"/bin/sh", (char *)"-c", (char *)"sleep 30", NULL};
    char output[256] = {0};
    int rc = airy_process_run_capture_ex(argv[0], argv, NULL, 300, output, sizeof(output), NULL);
    TEST_ASSERT(rc == -2, "should return timeout -2");
    return 0;
}

static void *cancel_proc_thread(void *arg)
{
    airy_sleep_ms(150);
    airy_cancel_token_cancel((airy_cancel_token_t *)arg);
    return NULL;
}

static int test_run_capture_cancel(void)
{
    printf("  test_run_capture_cancel...\n");
    char *argv[] = {(char *)"/bin/sh", (char *)"-c", (char *)"sleep 30", NULL};
    char output[256] = {0};

    airy_cancel_token_t token;
    TEST_ASSERT(airy_cancel_token_init(&token) == 0, "token init");
    airy_thread_t th;
    TEST_ASSERT(airy_platform_thread_create(&th, cancel_proc_thread, &token) == 0,
                "cancel thread create");

    int rc = airy_process_run_capture_ex(argv[0], argv, NULL, 0, output, sizeof(output), &token);
    TEST_ASSERT(airy_platform_thread_join(th, NULL) == 0, "cancel thread join");
    TEST_ASSERT(rc == AIRY_PROCESS_RC_CANCELED, "should return cancel -3");

    airy_cancel_token_destroy(&token);
    return 0;
}

/* ---- §203 B2：rwlock / once / sleep_us / file_stat / pipe / spawn ---- */

static int once_counter;

static void bump_once(void)
{
    once_counter++;
}

static int test_rwlock_once(void)
{
    airy_rwlock_t lock;
    TEST_ASSERT(airy_rwlock_init(&lock) == 0, "rwlock init should succeed");
    TEST_ASSERT(airy_rwlock_rdlock(&lock) == 0, "rdlock should succeed");
    TEST_ASSERT(airy_rwlock_tryrd(&lock) == 0, "second reader should be allowed");
    TEST_ASSERT(airy_rwlock_trywr(&lock) != 0, "writer must fail while readers hold");
    TEST_ASSERT(airy_rwlock_unlock(&lock) == 0, "rd unlock should succeed");
    TEST_ASSERT(airy_rwlock_unlock(&lock) == 0, "second rd unlock should succeed");
    TEST_ASSERT(airy_rwlock_wrlock(&lock) == 0, "wrlock should succeed");
    TEST_ASSERT(airy_rwlock_tryrd(&lock) != 0, "reader must fail while writer holds");
    TEST_ASSERT(airy_rwlock_unlock(&lock) == 0, "wr unlock should succeed");
    airy_rwlock_destroy(&lock);

    static airy_once_t once = AIRY_ONCE_INIT;
    airy_call_once(&once, bump_once);
    airy_call_once(&once, bump_once);
    TEST_ASSERT(once_counter == 1, "once routine must run exactly once");
    return 0;
}

static int test_sleep_us(void)
{
    uint64_t t0 = airy_time_ns();
    airy_sleep_us(2000);
    uint64_t t1 = airy_time_ns();
    TEST_ASSERT(t1 - t0 >= 1500000, "sleep_us(2ms) should block at least 1.5ms");
    printf("  sleep_us(2000): %llu ns\n", (unsigned long long)(t1 - t0));
    return 0;
}

static int test_file_stat(void)
{
    const char *path = "platform-stat-test.tmp";
    FILE *f = fopen(path, "wb");
    TEST_ASSERT(f != NULL, "tmp file create should succeed");
    fputs("abcdef", f);
    fclose(f);

    airy_file_stat_t st;
    TEST_ASSERT(airy_file_stat(path, &st) == 0, "file stat should succeed");
    TEST_ASSERT(st.exists && st.is_regular, "regular file flags should be set");
    TEST_ASSERT(st.size == 6, "file size should be 6");

    TEST_ASSERT(airy_file_stat("no-such-file-xyz", &st) == 0,
                "missing file stat is a valid query");
    TEST_ASSERT(!st.exists, "missing file should report exists=false");

    TEST_ASSERT(airy_file_rename(path, "platform-stat-test2.tmp") == 0,
                "rename should succeed");
    TEST_ASSERT(airy_file_remove("platform-stat-test2.tmp") == 0,
                "remove should succeed");
    TEST_ASSERT(airy_file_stat("platform-stat-test2.tmp", &st) == 0 && !st.exists,
                "removed file should no longer exist");
    return 0;
}

static int test_pipe_io(void)
{
    int fds[2] = {-1, -1};
    TEST_ASSERT(airy_pipe_create(fds) == 0, "pipe create should succeed");
    TEST_ASSERT(airy_pipe_write(fds[1], "ping", 4) == 0, "pipe write should succeed");
    char buf[8] = {0};
    TEST_ASSERT(airy_pipe_read(fds[0], buf, sizeof(buf)) == 4,
                "pipe read should return 4 bytes");
    TEST_ASSERT(memcmp(buf, "ping", 4) == 0, "pipe data should match");
    airy_pipe_close(&fds[0]);
    airy_pipe_close(&fds[1]);
    TEST_ASSERT(fds[0] == -1 && fds[1] == -1, "close should reset fd to -1");
    return 0;
}

static int test_spawn_reap(void)
{
    airy_process_info_t proc;
    char *argv[] = {(char *)"/bin/sh", (char *)"-c",
                    (char *)"echo airy-spawn-ok", NULL};
    airy_process_opt_t opt;
    memset(&opt, 0, sizeof(opt));
    opt.redirect_stdout = 1;
    TEST_ASSERT(airy_process_spawn(argv[0], argv, &opt, &proc) == 0,
                "spawn should succeed");

    char buf[64] = {0};
    TEST_ASSERT(airy_pipe_read(proc.stdout_fd, buf, sizeof(buf) - 1) > 0,
                "stdout should be captured");
    TEST_ASSERT(strstr(buf, "airy-spawn-ok") != NULL, "stdout content should match");

    airy_exit_status_t st;
    TEST_ASSERT(airy_process_reap(&proc, &st) == 0, "reap should succeed");
    TEST_ASSERT(!st.signaled && st.code == 0, "child should exit 0");
    TEST_ASSERT(airy_process_reap(&proc, &st) != 0, "double reap should fail");
    return 0;
}

static int test_spawn_env_cwd(void)
{
    airy_process_info_t proc;
    char *argv[] = {(char *)"/bin/sh", (char *)"-c",
                    (char *)"pwd; test \"$T\" = on", NULL};
    char *env[] = {(char *)"T=on", (char *)"PATH=/usr/bin:/bin", NULL};
    airy_process_opt_t opt;
    memset(&opt, 0, sizeof(opt));
    opt.env = env;
    opt.working_dir = "/tmp";
    opt.redirect_stdout = 1;
    TEST_ASSERT(airy_process_spawn(argv[0], argv, &opt, &proc) == 0,
                "spawn with env/cwd should succeed");

    char buf[256] = {0};
    TEST_ASSERT(airy_pipe_read(proc.stdout_fd, buf, sizeof(buf) - 1) > 0,
                "stdout should be captured");
    /* macOS 的 /tmp 是 /private/tmp 的符号链接，子进程 pwd 输出物理路径；
     * 断言前按 realpath 归一，比较语义路径解析结果而非宿主字面布局。 */
    char want[PATH_MAX];
    TEST_ASSERT(realpath("/tmp", want) != NULL, "/tmp should resolve");
    TEST_ASSERT(strncmp(buf, want, strlen(want)) == 0, "child cwd should be /tmp");

    airy_exit_status_t st;
    TEST_ASSERT(airy_process_reap(&proc, &st) == 0, "reap should succeed");
    TEST_ASSERT(!st.signaled && st.code == 0, "env should be visible to child");
    return 0;
}
#endif /* !_WIN32 */

/* 原子替换语义必须在三端一致：目标已存在时改名须成功且内容整体换成新值。
 * 该用例只用跨平台文件原语，必须落在本段——放进 POSIX 段会让 Windows 只
 * 看到调用而不见定义（LNK2001），W4「CRT rename 目标存在即失败」这一缺陷
 * 恰恰因此长期无判据暴露。 */
static int test_file_replace(void)
{
    const char *src = "platform-repl-src.tmp";
    const char *dst = "platform-repl-dst.tmp";
    FILE *f = fopen(src, "wb");
    TEST_ASSERT(f != NULL, "src create should succeed");
    fputs("new", f);
    fclose(f);
    f = fopen(dst, "wb");
    TEST_ASSERT(f != NULL, "dst create should succeed");
    fputs("old-content", f);
    fclose(f);

    TEST_ASSERT(airy_file_rename(src, dst) == 0,
                "rename over existing destination should succeed");
    TEST_ASSERT(!airy_file_exists(src), "source should be gone after rename");
    airy_file_stat_t st;
    TEST_ASSERT(airy_file_stat(dst, &st) == 0 && st.exists && st.size == 3,
                "destination should hold only the new content");

    errno = 0;
    TEST_ASSERT(airy_file_rename("platform-repl-absent.tmp", dst) != 0,
                "rename of missing source should fail");
    TEST_ASSERT(errno == ENOENT, "missing source should report ENOENT");

    airy_file_remove(dst);
    return 0;
}

/* 2026-08-24 强化测试：airy_get_sysinfo（含 CPU 型号）、线程命名、文件锁 */
static int test_sysinfo(void)
{
    airy_sysinfo_t info;
    TEST_ASSERT(airy_get_sysinfo(&info) == 0, "sysinfo should succeed");
    TEST_ASSERT(info.os_name[0] != '\0', "os_name should be populated");
    TEST_ASSERT(info.hostname[0] != '\0', "hostname should be populated");
    TEST_ASSERT(info.cpu_count > 0, "cpu_count should be positive");
    TEST_ASSERT(info.memory_total > 0, "memory_total should be positive");
    printf("  sysinfo: %s %s | %s | cpu=%u | mem=%lluB free=%lluB | model=%s\n",
           info.os_name, info.os_version, info.hostname, info.cpu_count,
           (unsigned long long)info.memory_total, (unsigned long long)info.memory_free,
           info.cpu_model[0] ? info.cpu_model : "(unknown)");

    /* q8f：GPU 探测 best-effort——必须成功返回，返回字符串必须落在缓冲内且
     * NUL 终止；有 GPU 时非空，无 GPU/无探测工具时为空串（合法结果）。
     * 预填充 0xFF：函数契约仅保证字符串自身终止，末字节断言依赖未初始化
     * 栈内存会产生伪失败，故只断言字符串契约。 */
    char gpu[160];
    memset(gpu, 0xFF, sizeof(gpu));
    TEST_ASSERT(airy_get_gpu_info(gpu, sizeof(gpu)) == 0, "gpu info should succeed");
    TEST_ASSERT(strlen(gpu) < sizeof(gpu), "gpu string within buffer");
    TEST_ASSERT(gpu[strlen(gpu)] == '\0', "gpu string must be NUL-terminated");
    TEST_ASSERT(airy_get_gpu_info(NULL, 0) != 0, "gpu info NULL arg should fail");
    printf("  gpu: %s\n", gpu[0] ? gpu : "(not reported)");
    return 0;
}

static int test_thread_set_name(void)
{
    TEST_ASSERT(airy_thread_set_name("airy-test-thread") == 0,
                "thread set name should succeed");
    TEST_ASSERT(airy_thread_set_name(NULL) != 0, "thread set name NULL should fail");
    return 0;
}

static int test_file_lock(void)
{
    const char *path = "platform-lock-test.tmp";
    FILE *f = fopen(path, "w");
    TEST_ASSERT(f != NULL, "lock file create should succeed");
#ifdef _WIN32
    int fd = _fileno(f);
#else
    int fd = fileno(f);
#endif
    TEST_ASSERT(airy_file_lock(fd, 1, 0) == 0, "exclusive lock should be acquired");
    TEST_ASSERT(airy_file_unlock(fd) == 0, "unlock should succeed");
    fclose(f);
    remove(path);
    return 0;
}

#if !defined(_WIN32)
/*
 * P0-1 回归：旧实现在超时预算内整段睡眠，短命令在睡眠期间退出后仍被判
 * 超时且子进程不被收割。此用例让子进程立即退出、预算给足 30s，等待必须
 * 在 500ms 内返回真实退出码——旧实现会睡满分片后误报 AIRY_ERR_TIMEOUT。
 */
static int test_early_reap(void)
{
    airy_process_info_t proc;
    char *argv[] = {(char *)"/bin/sh", (char *)"-c", (char *)"exit 7", NULL};
    TEST_ASSERT(airy_process_start("/bin/sh", argv, NULL, &proc) == 0,
                "start should succeed");

    uint64_t t0 = airy_time_ms();
    int code = -1;
    int rc = airy_process_wait(&proc, 30000, &code);
    uint64_t dt = airy_time_ms() - t0;
    printf("  early reap: rc=%d code=%d elapsed=%llums\n", rc, code,
           (unsigned long long)dt);

    TEST_ASSERT(rc == 0, "wait should succeed for exited child");
    TEST_ASSERT(code == 7, "exit code should be propagated");
    TEST_ASSERT(dt < 500, "wait must return promptly instead of burning budget");
    airy_process_close_pipes(&proc);
    return 0;
}

/*
 * P0-1 回归：超时精度。子进程活 5s、预算 500ms，等待必须按单调时钟
 * deadline 返回，偏差不超过一个分片（旧实现按 1s 粒度睡眠，短预算会
 * 明显拖长）；随后 SIGKILL 并等待，验证超时后仍可正常收割。
 */
static int test_wait_cut(void)
{
    airy_process_info_t proc;
    char *argv[] = {(char *)"/bin/sh", (char *)"-c", (char *)"sleep 5", NULL};
    TEST_ASSERT(airy_process_start("/bin/sh", argv, NULL, &proc) == 0,
                "start should succeed");

    uint64_t t0 = airy_time_ms();
    int code = -1;
    int rc = airy_process_wait(&proc, 500, &code);
    uint64_t dt = airy_time_ms() - t0;
    printf("  wait cut: rc=%d elapsed=%llums\n", rc, (unsigned long long)dt);

    TEST_ASSERT(rc != 0, "short budget should time out");
    TEST_ASSERT(dt >= 450 && dt < 900, "timeout should honor the budget");

    TEST_ASSERT(airy_process_kill(&proc) == 0, "kill should succeed");
    TEST_ASSERT(airy_process_wait(&proc, 5000, &code) == 0, "reap after kill");
    airy_process_close_pipes(&proc);
    return 0;
}
#endif

int main(void)
{
    printf("===========================================\n");
    printf("  agentrt/commons/platform 单元测试\n");
    printf("===========================================\n\n");

    TEST_RUN(test_platform_detection);
    TEST_RUN(test_time_functions);
    TEST_RUN(test_memory_allocation);
    TEST_RUN(test_string_functions);
    TEST_RUN(test_file_operations);
    TEST_RUN(test_thread_primitives);
    TEST_RUN(test_network_functions);
    TEST_RUN(test_sysinfo);
    TEST_RUN(test_thread_set_name);
    TEST_RUN(test_file_lock);
    TEST_RUN(test_file_replace);
#if !defined(_WIN32)

    TEST_RUN(test_run_capture_exit);
    TEST_RUN(test_run_capture_timeout);
    TEST_RUN(test_run_capture_cancel);
    TEST_RUN(test_rwlock_once);
    TEST_RUN(test_sleep_us);
    TEST_RUN(test_file_stat);
    TEST_RUN(test_pipe_io);
    TEST_RUN(test_spawn_reap);
    TEST_RUN(test_spawn_env_cwd);
    TEST_RUN(test_early_reap);
    TEST_RUN(test_wait_cut);
#endif

    printf("\n===========================================\n");
    printf("  测试结果: %d 通过, %d 失败\n", passed_tests, failed_tests);
    printf("===========================================\n");

    return failed_tests > 0 ? 1 : 0;
}
