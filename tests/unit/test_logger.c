// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_logger.c
 * @brief logger.h 单元测试
 */

#include <stdio.h>
#include <stdlib.h>

/* Unified base library compatibility layer */
#include "airy_memory.h"
#include "logger.h"
#include "logging_internal.h"
#include "platform_paths.h"
#include "string_compat.h"

#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#include <io.h>
#include <process.h>
#define TEST_MKDIR(p) _mkdir(p)
#define TEST_SETENV(k, v) _putenv_s((k), (v))
#define TEST_GETPID() _getpid()
#define TEST_RM_ENV(k) _putenv_s((k), "")
#else
#include <sys/stat.h>
#include <unistd.h>
#define TEST_MKDIR(p) mkdir((p), 0700)
#define TEST_SETENV(k, v) setenv((k), (v), 1)
#define TEST_GETPID() getpid()
#define TEST_RM_ENV(k) unsetenv(k)
#endif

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

static void *lazy_worker(void *arg)
{
    (void)arg;
    for (int i = 0; i < 50; i++)
        AIRY_LOG_INFO("concurrent lazy init probe");
    return NULL;
}

static int test_lazy_race(void)
{
    log_cleanup();
    airy_thread_t th[8];
    for (int i = 0; i < 8; i++)
        TEST_ASSERT(airy_platform_thread_create(&th[i], lazy_worker, NULL) == 0,
                    "logger race thread must start");
    for (int i = 0; i < 8; i++)
        airy_platform_thread_join(th[i], NULL);
    TEST_ASSERT(log_internal_state()->initialized, "logger must be initialized once");
    log_cleanup();
    return 0;
}

/* 0.1.21 P0-1：AIRY_LOG_DIR 必须在 C 侧日志实现真正生效。旧实现里
 * platform_paths 只把解析值 setenv 回写，log_init 从不读该变量，直接
 * 启动（无 supervisor 重定向）的进程落盘位置与启动器/监督者读取根分裂。
 * 本用例在任何日志写入之前设定目录，断言主日志文件确实落在该目录下。
 * 路径解析是进程级一次性缓存，靠独立测试可执行文件隔离，故须排首位。 */
static int test_log_dir_env_honored(void)
{
    char dir[512];
    const char *tmp = getenv("TMPDIR");
#if defined(_WIN32)
    if (!tmp || !tmp[0])
        tmp = getenv("TEMP");
#endif
    if (!tmp || !tmp[0])
        tmp = "/tmp";
    snprintf(dir, sizeof(dir), "%s/airy_logdir_%ld", tmp, (long)TEST_GETPID());
    TEST_MKDIR(dir);
    TEST_SETENV("AIRY_LOG_DIR", dir);

    AIRY_LOG_INFO("log dir contract probe");

    const char *exe = airy_exe_name();
    TEST_ASSERT(exe && exe[0], "executable name should resolve");

    char expect[1024];
    snprintf(expect, sizeof(expect), "%s/%s.log", dir, exe);
    FILE *f = fopen(expect, "r");
    TEST_ASSERT(f != NULL, "main log file must be created under AIRY_LOG_DIR");
    fclose(f);

    printf("  AIRY_LOG_DIR honored: %s\n", expect);
    return 0;
}

static int test_log_levels(void)
{
    AIRY_LOG_ERROR("Test error message");
    AIRY_LOG_WARN("Test warning message");
    AIRY_LOG_INFO("Test info message");
    AIRY_LOG_DEBUG("Test debug message");

    printf("  Log levels: OK\n");
    return 0;
}

static int test_trace_id(void)
{
    const char *trace_id = "test-trace-123";

    airy_log_set_trace_id(trace_id);
    const char *retrieved = airy_log_get_trace_id();

    TEST_ASSERT(retrieved != NULL, "Trace ID should not be NULL");
    TEST_ASSERT(strcmp(retrieved, trace_id) == 0, "Trace ID should match");

    printf("  Trace ID: OK\n");
    return 0;
}

static int test_json_contract(void)
{
    TEST_ASSERT(strcmp(log_level_to_string(LOG_LEVEL_AUDIT), "AUDIT") == 0,
                "AUDIT level must render");
    TEST_ASSERT(strcmp(log_level_to_string(LOG_LEVEL_CRITICAL), "CRITICAL") == 0,
                "CRITICAL level must render");
    logging_state_t *st = log_internal_state();
    TEST_ASSERT(st->manager.max_file_size == 100u * 1024u * 1024u,
                "default rotation size must be 100MB");
    TEST_ASSERT(st->manager.max_backup_count == 10, "default backup count must be 10");
    log_record_t rec = {.timestamp = 1767225600000ULL,
                        .level = LOG_LEVEL_AUDIT,
                        .module = "sec\"mod",
                        .message = "line1\napi_key=x",
                        .process_id = 4242,
                        .trace_id = "tr-1"};
    char buf[512];
    size_t n = log_fmt_json(&rec, buf, sizeof(buf));
    TEST_ASSERT(n > 0, "JSON formatter must produce output");
    const char *keys[] = {"\"ts\":", "\"level\":\"AUDIT\"", "\"module\":\"sec\\\"mod\"",
                          "\"pid\":4242", "\"msg\":\"line1\\napi_key=x\"",
                          "\"trace_id\":\"tr-1\""};
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
        TEST_ASSERT(strstr(buf, keys[i]) != NULL, "JSON contract field missing");
    TEST_ASSERT(buf[n - 1] == '\n', "JSON line must end with newline");
    return 0;
}

static int test_log_sanitize_out(void)
{
    AIRY_LOG_ERROR("api_key=sk-live-secret token=abc123");
#ifndef _WIN32
    int saved = dup(STDERR_FILENO);
    FILE *tmp = tmpfile();
    TEST_ASSERT(saved >= 0 && tmp != NULL, "capture setup failed");
    dup2(fileno(tmp), STDERR_FILENO);
    AIRY_LOG_ERROR("api_key=sk-live-secret token=abc123");
    fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);
    rewind(tmp);
    char buf[1024] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1, tmp);
    fclose(tmp);
    TEST_ASSERT(n > 0, "captured log empty");
    TEST_ASSERT(strstr(buf, "***") != NULL, "secret must be masked");
    TEST_ASSERT(strstr(buf, "sk-live-secret") == NULL, "raw secret leaked to log");
#endif
    return 0;
}

static int test_async_ring(void)
{
    char path[512];
    const char *tmp = getenv("TMPDIR");
#if defined(_WIN32)
    if (!tmp || !tmp[0])
        tmp = getenv("TEMP");
#endif
    if (!tmp || !tmp[0])
        tmp = "/tmp";
    snprintf(path, sizeof(path), "%s/airy_async_%ld.log", tmp, (long)TEST_GETPID());
    remove(path);
    log_cleanup();

    log_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.level = LOG_LEVEL_DEBUG;
    cfg.outputs = (1u << LOG_OUTPUT_CONSOLE) | (1u << LOG_OUTPUT_FILE);
    cfg.format = LOG_FORMAT_JSON;
    cfg.file_path = path;
    cfg.max_file_size = 1u << 20;
    cfg.max_backup_count = 1;
    cfg.async_mode = true;
    cfg.async_buffer_size = 1;
    TEST_ASSERT(log_init(&cfg) == 0, "async logger init failed");
    TEST_ASSERT(log_internal_state()->manager.async_mode, "async mode must be active");

    log_async_set_paused(true);
    airy_log_write(AIRY_LOG_LEVEL_DEBUG, __FILE__, __LINE__, "async-drop-1");
    airy_log_write(AIRY_LOG_LEVEL_DEBUG, __FILE__, __LINE__, "async-drop-2");
    airy_log_write(AIRY_LOG_LEVEL_DEBUG, __FILE__, __LINE__, "async-drop-3");
    TEST_ASSERT(log_async_dropped() == 2, "bounded queue must drop non-critical records");
    log_async_set_paused(false);
    AIRY_LOG_AUDIT("async-audit-1");
    AIRY_LOG_AUDIT("async-audit-2");
    log_flush();
    TEST_ASSERT(log_async_dropped() == 2, "audit records must never be dropped");
    log_cleanup();

    FILE *f = fopen(path, "r");
    TEST_ASSERT(f != NULL, "async log file must exist");
    char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = '\0';
    fclose(f);
    remove(path);
    TEST_ASSERT(strstr(buf, "async-audit-1") != NULL, "audit-1 missing from file");
    TEST_ASSERT(strstr(buf, "async-audit-2") != NULL, "audit-2 missing from file");
    TEST_ASSERT(strstr(buf, "dropped 2 records") != NULL, "drop warning missing from file");
    return 0;
}

int main(void)
{
    printf("===========================================\n");
    printf("  agentrt/commons/logger 单元测试\n");
    printf("===========================================\n\n");

    TEST_RUN(test_log_dir_env_honored);
    TEST_RUN(test_log_levels);
    TEST_RUN(test_trace_id);
    TEST_RUN(test_json_contract);
    TEST_RUN(test_log_sanitize_out);
    TEST_RUN(test_lazy_race);
    TEST_RUN(test_async_ring);

    printf("\n===========================================\n");
    printf("  测试结果：%d 通过，%d 失败\n", passed_tests, failed_tests);
    printf("===========================================\n");

    return failed_tests > 0 ? 1 : 0;
}
