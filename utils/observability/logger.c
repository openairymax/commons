// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file logger.c
 * @brief airy_log_* API implementation (built on the unified logging.h).
 *
 * d6 cleanup (IRON-8 compat layer cleanup): the airy_log_* implementation
 * was migrated here from logging_compat.c and the compat wrapper removed;
 * logging_compat.h/.c have been deleted.
 *
 * Design points:
 *   1. AIRY_LOG_LEVEL_* and LOG_LEVEL_* values align exactly
 *      (DEBUG=0/INFO=1/WARN=2/ERROR=3/FATAL=4), so no level conversion is
 *      needed (the old convert_old_level_to_new in logging_compat.c had a
 *      mapping bug, turning AIRY_LOG_LEVEL_ERROR=3 into LOG_LEVEL_DEBUG;
 *      fixed by the migration).
 *   2. log_set_trace_id uses AIRY_THREAD_LOCAL g_tls_trace_id in logging.c,
 *      semantically equivalent to the old _Thread_local g_thread_trace_id
 *      in logging_compat.c, so delegate directly.
 *   3. Auto-init uses atomic_compare_exchange_strong for thread safety.
 */

#include "logger.h"

#include "logging.h"
#include "../logging/logging_internal.h"

#include <stdint.h>
#include <stdarg.h>

/**
 * @brief One-time log module initialization.
 *
 * 以 log_internal_ready() 的 acquire 读作为快路径：未就绪则进入 log_init
 * （内部由生命周期锁串行化并幂等）。不再维护独立的 CAS 标志——那种先
 * 置位再初始化的写法会让其他线程看到“已初始化”而对未就绪的状态写入。
 */
static void ensure_log_initialized(void)
{
    if (!log_internal_ready()) {
        log_init(NULL);
    }
}

const char *airy_log_set_trace_id(const char *trace_id)
{
    ensure_log_initialized();
    return log_set_trace_id(trace_id);
}

const char *airy_log_get_trace_id(void)
{
    ensure_log_initialized();
    return log_get_trace_id();
}

void airy_log_write(int level, const char *file, int line, const char *fmt, ...)
{
    ensure_log_initialized();

    /* AIRY_LOG_LEVEL_* and LOG_LEVEL_* values align exactly, pass through.
     * Fixes the level-mapping bug in the old logging_compat.c
     * convert_old_level_to_new, which mapped 0->ERROR/1->WARN/2->INFO/
     * 3->DEBUG in reverse, contradicting logger.h (DEBUG=0/INFO=1/WARN=2/
     * ERROR=3) and making AIRY_LOG_ERROR actually write at DEBUG level. */
    log_level_t new_level = (log_level_t)level;

    va_list args;
    va_start(args, fmt);
    log_write_va(new_level, file, line, fmt, args);
    va_end(args);
}

/* 0.1.21 P0-1 回归：曾用 __attribute__((constructor)) 在库加载时调用
 * ensure_log_initialized()，而 log_init(NULL) 会经 airy_log_dir() 解析
 * AIRY_HOME/AIRY_LOG_DIR 并 mkdir。构造器早于 main 运行，测试在 main 中
 * 用 setenv 做的 fixture 隔离因此全部失效（路径被固化为宿主 ~/.airymaxrt），
 * 造成守护类用例在开发机成批假失败。改为首条日志惰性初始化：
 * airy_log_write() 自身已调用 ensure_log_initialized()，落盘时机不变。 */
