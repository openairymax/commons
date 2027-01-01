// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file logging_internal.h
 * @brief Unified layered logging system - internal sharing header.
 *
 * 2026-08-27 域拆分：原 logging.c（969 行）按职责拆为四个翻译单元，
 * 全局状态经本头的结构体/访问器声明衔接：
 *   - logging_core.c          日志核心：状态、级别、写入路径、生命周期
 *   - logging_format.c        格式化：控制台行格式化 + 终端/颜色探测
 *   - logging_backend_file.c  输出后端：文件打开/写入 + 轮转管理
 *   - logging_control.c       运行时控制：热加载（配置键值解析）
 * 所有拆分文件沿用 AIRY_COMPLIANCE_IMPL 编译定义（见 commons/CMakeLists.txt）。
 */

#ifndef LOGGING_INTERNAL_H
#define LOGGING_INTERNAL_H

#include "logging.h"

#include <stdio.h>
#include <stdlib.h>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h> /* GetCurrentProcessId */
#include <io.h>
#include <errno.h>
#else
#include <unistd.h>
#include <errno.h>
#endif

/* Unified base library compatibility layer */
#include "atomic_compat.h"
#include "airy_memory.h"
#include "platform.h"
#include "string_compat.h"

#include <stdarg.h>
#include <string.h>
#include <time.h>
#include "../error/error.h"

#define MAX_MESSAGE_LEN 4096

/* 日志生命周期锁：并发首写会同时抵达 log_init，未串行化时会重复
 * InitializeCriticalSection 正在使用的互斥量（Windows 报 0xc0000264）。 */
extern atomic_int g_log_life;

/* 生命周期就绪标志：log_init 完成全部状态与文件后端初始化后才以
 * release 发布，写路径以 acquire 读取；避免对非原子 initialized /
 * fs->mutex_init 的跨线程裸读。 */
extern atomic_int g_log_ready;

#define log_internal_ready() \
    (atomic_load_explicit(&g_log_ready, memory_order_acquire) != 0)

static inline void log_life_lock(void)
{
    while (atomic_exchange(&g_log_life, 1) == 1)
        airy_sleep_ms(1);
}

static inline void log_life_unlock(void)
{
    atomic_store(&g_log_life, 0);
}

/* ==================== Shared state layout ==================== */

typedef struct {

    log_config_t manager;

    bool initialized;

    airy_mtx_t mutex;

    log_config_t default_config;

    struct {
        char pattern[128];
        log_level_t level;
    } module_levels[32];

    size_t module_level_count;
} logging_state_t;

/* logging_core.c 定义的全局状态访问器 */
logging_state_t *log_internal_state(void);
const char *const *log_internal_level_names(size_t *count);
bool log_internal_color_enabled(void);

/* 文件后端状态（logging_backend_file.c 定义） */
typedef struct {
    FILE *file;
    size_t current_size;
    unsigned long write_errors;
    airy_mtx_t mutex;
    bool mutex_init;
} log_file_state_t;

log_file_state_t *log_internal_file_state(void);

/* ==================== logging_format.c ==================== */

bool log_internal_is_terminal(int fd);
/* 行格式化单源（console/file 共用）：color 为渲染策略参数，console 传
 * 颜色探测结果，file 传 false（日志文件不得混入 ANSI 转义序列）。 */
size_t log_fmt_json(const log_record_t *record, char *buffer, size_t buffer_size);
size_t log_internal_format_message(const log_record_t *record, char *buffer, size_t buffer_size,
                                   bool color);

/* ==================== logging_backend_file.c ==================== */

int log_internal_file_open(const char *path);
/* 直写已格式化日志行（含尾换行）；行内容由格式化单源产出。 */
void log_internal_file_write(const char *formatted_message, size_t formatted_len);
void log_internal_file_cleanup(void);

/* ==================== logging_async.c ==================== */

/* 同步输出单条已格式化日志：console 与 file 可分别传入缓冲区。 */
void log_internal_emit(const char *console_msg, size_t console_len, const char *file_msg,
                       size_t file_len);
int log_async_start(size_t capacity);
void log_async_configure(log_config_t *manager);
void log_async_stop(void);
/* 返回 true 表示已接管（入队或按策略丢弃）；false 时调用方回退同步输出。 */
bool log_async_enqueue(log_level_t level, const char *console_msg, size_t console_len,
                       const char *file_msg, size_t file_len);
void log_async_flush(void);
uint64_t log_async_dropped(void);
void log_async_set_paused(bool paused);

#endif /* LOGGING_INTERNAL_H */
