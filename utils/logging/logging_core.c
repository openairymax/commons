// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file logging_core.c
 * @brief Unified layered logging system - core layer implementation.
 *
 * 2026-08-27 域拆分（原 logging.c）：日志核心——级别管理、系统初始化、
 * 基础写入路径（控制台 + 文件后端）、trace/span ID（TLS）、模块级过滤、
 * 生命周期清理。格式化见 logging_format.c，文件后端见
 * logging_backend_file.c，节流/采样/热加载见 logging_control.c。
 */

#include "logging_internal.h"
#include "platform.h"
#include <stdlib.h>
#include "../security/log_sanitizer.h"

static AIRY_THREAD_LOCAL char g_tls_trace_id[128] = {0};
static AIRY_THREAD_LOCAL char g_tls_span_id[64] = {0};

static const char *LEVEL_NAMES[] = {"DEBUG", "INFO", "WARN", "ERROR", "FATAL", "AUDIT",
                                    "CRITICAL"};

static const size_t LEVEL_NAMES_COUNT = sizeof(LEVEL_NAMES) / sizeof(LEVEL_NAMES[0]);

static bool g_log_use_color = true;
atomic_int g_log_life = 0;
atomic_int g_log_ready = 0;

static const log_level_t DEFAULT_LOG_LEVEL = LOG_LEVEL_INFO;

static const log_format_t DEFAULT_LOG_FORMAT = LOG_FORMAT_JSON;

static logging_state_t g_logging_state = {.initialized = false, .module_level_count = 0};

/* 0.1.21 P0-1：默认日志路径必须活到进程结束（log_config_t.file_path
 * 只保存指针，不拷贝内容）。 */
static char g_default_log_path[AIRY_PATH_MAX];

/* ==================== Internal accessors ==================== */

logging_state_t *log_internal_state(void)
{
    return &g_logging_state;
}

const char *const *log_internal_level_names(size_t *count)
{
    if (count)
        *count = LEVEL_NAMES_COUNT;
    return LEVEL_NAMES;
}

bool log_internal_color_enabled(void)
{
    return g_log_use_color;
}

/* ==================== Context helpers ==================== */

static uint64_t get_current_thread_id(void)
{
    return airy_thread_id();
}

static uint32_t get_current_process_id(void)
{
#if defined(_WIN32)
    return (uint32_t)GetCurrentProcessId();
#else
    return (uint32_t)getpid();
#endif
}

/* ==================== Level & module filtering ==================== */

static bool should_log(log_level_t level, const char *module)
{
    if (level < g_logging_state.manager.level) {
        return false;
    }

    if (!module)
        return true;

    for (size_t i = 0; i < g_logging_state.module_level_count; i++) {
        const char *pattern = g_logging_state.module_levels[i].pattern;
        if (pattern[0] == '*') {
            size_t plen = strlen(pattern);
            if (plen == 1)
                return level >= g_logging_state.module_levels[i].level;
            const char *suffix = pattern + 1;
            size_t slen = strlen(suffix);
            size_t mlen = strlen(module);
            if (mlen >= slen && strcmp(module + mlen - slen, suffix) == 0)
                return level >= g_logging_state.module_levels[i].level;
        } else if (strcmp(pattern, module) == 0) {
            return level >= g_logging_state.module_levels[i].level;
        }
    }

    return true;
}

/* ==================== Lifecycle ==================== */

static bool log_color_from_env(void)
{
    const char *env_color = getenv("AIRY_LOG_COLOR");
    if (env_color) {
        return !(strcmp(env_color, "0") == 0 || strcmp(env_color, "no") == 0 ||
                 strcmp(env_color, "false") == 0 || strcmp(env_color, "off") == 0 ||
                 strcmp(env_color, "never") == 0);
    }
#if defined(_WIN32)
    /* log_internal_is_terminal() 在 Windows 分支恒返回 false，且 UCRT
     * 不提供 POSIX fd 宏（STDOUT_FILENO/STDERR_FILENO），此处直接
     * 关闭颜色，避免引用未声明标识符（C2065）。 */
    return false;
#else
    return log_internal_is_terminal(STDOUT_FILENO) || log_internal_is_terminal(STDERR_FILENO);
#endif
}

int log_init(const log_config_t *manager)
{
    log_life_lock();
    if (g_logging_state.initialized || airy_mtx_init(&g_logging_state.mutex) != 0) {
        log_life_unlock();
        return g_logging_state.initialized ? 0 : AIRY_EINVAL;
    }

    log_file_state_t *fs = log_internal_file_state();
    if (!fs->mutex_init) {
        if (airy_mtx_init(&fs->mutex) == 0) {
            fs->mutex_init = true;
        }
    }

    g_tls_trace_id[0] = '\0';
    g_tls_span_id[0] = '\0';

    g_log_use_color = log_color_from_env();

    if (manager) {
        __builtin_memcpy(&g_logging_state.manager, manager, sizeof(log_config_t));
    } else {
        g_logging_state.manager.level = DEFAULT_LOG_LEVEL;
        g_logging_state.manager.outputs = 1 << LOG_OUTPUT_CONSOLE;
        g_logging_state.manager.format = DEFAULT_LOG_FORMAT;
        g_logging_state.manager.async_mode = false;
        g_logging_state.manager.enable_statistics = false;
        /* 0.1.21 P0-1：默认配置也要有主日志文件。旧实现只开控制台，落盘
         * 完全依赖 supervisor 把 stdout 重定向成 <daemon>.out；直接启动
         * 或 supervisor 未接管时，用户设的 AIRY_LOG_DIR 形同虚设。文件名
         * 取进程名，避免多守护共写一份。 */
        const char *log_dir = airy_log_dir();
        const char *exe = airy_exe_name();
        if (log_dir && log_dir[0] && exe && exe[0] && airy_mkdir_p(log_dir) == 0) {
            snprintf(g_default_log_path, sizeof(g_default_log_path), "%s/%s.log", log_dir,
                     exe);
            g_logging_state.manager.outputs |= 1 << LOG_OUTPUT_FILE;
            g_logging_state.manager.file_path = g_default_log_path;
            g_logging_state.manager.max_file_size = 100u * 1024u * 1024u;
            g_logging_state.manager.max_backup_count = 10;
        }
    }
    {
        const char *env_size = getenv("AIRY_LOG_MAX_SIZE");
        const char *env_keep = getenv("AIRY_LOG_MAX_BACKUPS");
        if (env_size && strtoull(env_size, NULL, 10) > 0)
            g_logging_state.manager.max_file_size = (size_t)strtoull(env_size, NULL, 10);
        if (env_keep && atoi(env_keep) > 0)
            g_logging_state.manager.max_backup_count = atoi(env_keep);
        if (g_logging_state.manager.max_file_size == 0)
            g_logging_state.manager.max_file_size = 100u * 1024u * 1024u;
        if (g_logging_state.manager.max_backup_count <= 0)
            g_logging_state.manager.max_backup_count = 10;
    }

    {
        const char *env_level = getenv("AIRY_LOG_LEVEL");
        if (env_level && env_level[0]) {
            g_logging_state.manager.level = log_level_from_string(env_level);
        }
    }

    if ((g_logging_state.manager.outputs & (1 << LOG_OUTPUT_FILE)) &&
        g_logging_state.manager.file_path && fs->mutex_init) {
        if (log_internal_file_open(g_logging_state.manager.file_path) != 0) {

            g_logging_state.manager.outputs &= ~(1 << LOG_OUTPUT_FILE);
        }
    }

    log_async_configure(&g_logging_state.manager);

    g_logging_state.initialized = true;
    atomic_store_explicit(&g_log_ready, 1, memory_order_release);
    log_life_unlock();

    return 0;
}

int log_set_default_config(const log_config_t *manager)
{
    if (!manager) {
        return AIRY_EINVAL;
    }

    airy_mtx_lock(&g_logging_state.mutex);
    __builtin_memcpy(&g_logging_state.default_config, manager, sizeof(log_config_t));
    airy_mtx_unlock(&g_logging_state.mutex);

    return 0;
}

/* ==================== Write path ==================== */

/* D2-8 单调时钟：record 的 mono_ms 取 g_mono_floor 与当前 monotonic 值
 * 的较大者，保证同进程内行序单调不减。下界用 CAS 推进——多线程同时
 * 打日志时并发读同一下界，只有一方能把下界抬高，另一方重试后取新值。
 * 注意不能走 atomic_load_explicit：MSVC/WIN32 分支把它截断成 int。 */
static atomic_uint64_t g_mono_floor = 0;

static uint64_t log_mono_now(void)
{
    uint64_t now = airy_time_ms();
    uint64_t cur = g_mono_floor;

    for (;;) {
        if (now < cur)
            return cur; /* 时间源回退（极端时钟异常）：沿用下界保持单调 */
        if (atomic_compare_exchange_weak_explicit(&g_mono_floor, &cur, now, memory_order_acq_rel,
                                                  memory_order_acquire))
            return now;
    }
}

void log_internal_emit(const char *console_msg, size_t console_len,
                       const char *file_msg, size_t file_len)
{
    if (console_msg && console_len > 0) {
        fwrite(console_msg, 1, console_len, stderr);
        fflush(stderr);
    }
    if (file_msg && file_len > 0)
        log_internal_file_write(file_msg, file_len);
}

static void log_write_core(log_level_t level, const char *module, int line,
                           const char *fmt, va_list args)
{
    if (!atomic_load_explicit(&g_log_ready, memory_order_acquire)) {
        log_init(NULL);
    }

    if (!should_log(level, module)) {
        return;
    }

    const char *trace_id = log_get_trace_id();
    const char *span_id = log_get_span_id();

    char message_buffer[MAX_MESSAGE_LEN];
    vsnprintf(message_buffer, sizeof(message_buffer), fmt,
              args); /* flawfinder: ignore - variadic logging wrapper */
    char sanitized[MAX_MESSAGE_LEN];
    if (log_sanitize(message_buffer, sanitized, sizeof(sanitized)) < 0) {
        AIRY_STRNCPY_TERM(sanitized, "[log message omitted: sanitizer failure]",
                          sizeof(sanitized));
    }

    log_record_t record = {.timestamp = airy_time_wall_ms(),
                           .mono_ms = log_mono_now(),
                           .level = level,
                           .module = module,
                           .line = line,
                           .trace_id = trace_id,
                           .span_id = span_id,
                           .message = sanitized,
                           .thread_id = get_current_thread_id(),
                           .process_id = get_current_process_id()};

    bool colored = log_internal_color_enabled();
    char formatted_buffer[MAX_MESSAGE_LEN * 2];
    size_t formatted_len;
    if (g_logging_state.manager.format == LOG_FORMAT_JSON) {
        formatted_len = log_fmt_json(&record, formatted_buffer,
                                                 sizeof(formatted_buffer));
    } else {
        formatted_len = log_internal_format_message(&record, formatted_buffer,
                                                    sizeof(formatted_buffer), colored);
    }

    if (formatted_len > 0) {
        const char *file_msg = NULL;
        size_t file_len = 0;
        char plain_buffer[MAX_MESSAGE_LEN * 2];
        if (g_logging_state.manager.outputs & (1 << LOG_OUTPUT_FILE)) {
            file_msg = formatted_buffer;
            file_len = formatted_len;
            if (colored && g_logging_state.manager.format != LOG_FORMAT_JSON) {
                file_len = log_internal_format_message(&record, plain_buffer,
                                                       sizeof(plain_buffer), false);
                file_msg = plain_buffer;
            }
        }
        if (!(g_logging_state.manager.async_mode &&
              log_async_enqueue(level, formatted_buffer, formatted_len, file_msg, file_len))) {
            log_internal_emit(formatted_buffer, formatted_len, file_msg, file_len);
        }
    }
}

void log_write(log_level_t level, const char *module, int line, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    log_write_core(level, module, line, fmt, args);
    va_end(args);
}

void log_write_va(log_level_t level, const char *module, int line, const char *fmt, va_list args)
{
    log_write_core(level, module, line, fmt, args);
}

/* ==================== Trace / span ID (TLS) ==================== */

const char *log_set_trace_id(const char *trace_id)
{
    if (!g_logging_state.initialized)
        return NULL;

    if (trace_id) {
        AIRY_STRNCPY_TERM(g_tls_trace_id, trace_id, sizeof(g_tls_trace_id));
        g_tls_trace_id[sizeof(g_tls_trace_id) - 1] = '\0';
    } else {
        g_tls_trace_id[0] = '\0';
    }

    return g_tls_trace_id;
}

const char *log_get_trace_id(void)
{
    if (!g_logging_state.initialized)
        return NULL;
    return g_tls_trace_id[0] ? g_tls_trace_id : NULL;
}

const char *log_set_span_id(const char *span_id)
{
    if (!g_logging_state.initialized)
        return NULL;

    if (span_id) {
        AIRY_STRNCPY_TERM(g_tls_span_id, span_id, sizeof(g_tls_span_id));
        g_tls_span_id[sizeof(g_tls_span_id) - 1] = '\0';
    } else {
        g_tls_span_id[0] = '\0';
    }

    return g_tls_span_id;
}

const char *log_get_span_id(void)
{
    if (!g_logging_state.initialized)
        return NULL;
    return g_tls_span_id[0] ? g_tls_span_id : NULL;
}

/* ==================== Module level management ==================== */

int log_set_module_level(const char *module_pattern, log_level_t level)
{
    if (!g_logging_state.initialized || !module_pattern) {
        return AIRY_EINVAL;
    }

    airy_mtx_lock(&g_logging_state.mutex);

    for (size_t i = 0; i < g_logging_state.module_level_count; i++) {
        if (strcmp(g_logging_state.module_levels[i].pattern, module_pattern) == 0) {
            g_logging_state.module_levels[i].level = level;
            airy_mtx_unlock(&g_logging_state.mutex);
            return 0;
        }
    }

    if (g_logging_state.module_level_count <
        sizeof(g_logging_state.module_levels) / sizeof(g_logging_state.module_levels[0])) {
        AIRY_STRNCPY_TERM(g_logging_state.module_levels[g_logging_state.module_level_count].pattern,
                          module_pattern, sizeof(g_logging_state.module_levels[0].pattern));
        g_logging_state.module_levels[g_logging_state.module_level_count]
            .pattern[sizeof(g_logging_state.module_levels[0].pattern) - 1] = '\0';
        g_logging_state.module_levels[g_logging_state.module_level_count].level = level;
        g_logging_state.module_level_count++;
        airy_mtx_unlock(&g_logging_state.mutex);
        return 0;
    }

    airy_mtx_unlock(&g_logging_state.mutex);
    return AIRY_ERR_NOT_FOUND;
}

size_t log_get_module_count(void)
{
    if (!g_logging_state.initialized) {
        return 0;
    }

    airy_mtx_lock(&g_logging_state.mutex);
    size_t count = g_logging_state.module_level_count;
    airy_mtx_unlock(&g_logging_state.mutex);
    return count;
}

size_t log_get_module_info(log_module_info_t *out_info, size_t max_count)
{
    if (!g_logging_state.initialized || out_info == NULL || max_count == 0) {
        return 0;
    }

    airy_mtx_lock(&g_logging_state.mutex);
    size_t copy_count = g_logging_state.module_level_count;
    if (copy_count > max_count) {
        copy_count = max_count;
    }
    for (size_t i = 0; i < copy_count; i++) {
        AIRY_STRNCPY_TERM(out_info[i].pattern, g_logging_state.module_levels[i].pattern,
                          sizeof(out_info[i].pattern));
        out_info[i].pattern[sizeof(out_info[i].pattern) - 1] = '\0';
        out_info[i].level = g_logging_state.module_levels[i].level;
    }
    airy_mtx_unlock(&g_logging_state.mutex);
    return copy_count;
}

/* ==================== Flush & cleanup ==================== */

void log_flush(void)
{
    log_async_flush();
    fflush(stdout);
    fflush(stderr);

    log_file_state_t *fs = log_internal_file_state();
    if (fs->file) {
        fflush(fs->file);
    }
}

void log_cleanup(void)
{
    log_life_lock();
    if (!g_logging_state.initialized) {
        log_life_unlock();
        return;
    }

    airy_mtx_lock(&g_logging_state.mutex);

    g_tls_trace_id[0] = '\0';
    g_tls_span_id[0] = '\0';

    for (size_t i = 0; i < g_logging_state.module_level_count; i++) {
        AIRY_MEMSET(&g_logging_state.module_levels[i], 0, sizeof(g_logging_state.module_levels[i]));
    }
    g_logging_state.module_level_count = 0;

    g_logging_state.initialized = false;
    atomic_store_explicit(&g_log_ready, 0, memory_order_release);

    airy_mtx_unlock(&g_logging_state.mutex);
    airy_mtx_destroy(&g_logging_state.mutex);

    log_async_stop();
    log_internal_file_cleanup();

    AIRY_MEMSET(&g_logging_state, 0, sizeof(g_logging_state));
    log_life_unlock();
}
