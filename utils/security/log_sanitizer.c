// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file log_sanitizer.c
 * @brief Log sanitization filter implementation.
 *
 * 0.1.9 0c (IRON-6 归位)：实现从 daemons/common/src/util/ 迁入
 * commons/utils/security，日志统一收敛 commons AIRY_LOG_*。
 */

#include "airy_memory.h"
#include "atomic_compat.h"
#include "error.h"
#include "log_sanitizer.h"
#include "platform.h"
#include "svc_logger.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const sensitive_field_t default_patterns[] = {
    {"api_key", "***"},     {"apikey", "***"},        {"api-key", "***"},
    {"password", "***"},    {"passwd", "***"},        {"secret", "***"},
    {"token", "***"},       {"access_token", "***"},  {"refresh_token", "***"},
    {"auth_token", "***"},  {"bearer", "***"},        {"credential", "***"},
    {"private_key", "***"}, {"authorization", "***"}, {"x-api-key", "***"},
};

static sensitive_field_t *g_patterns = NULL;
static size_t g_pattern_count = 0;
static size_t g_pattern_capacity = 0;
static airy_mtx_t g_mutex;
static airy_once_t g_mutex_once = AIRY_ONCE_INIT;
static atomic_int g_initialized = 0;

#define DEFAULT_REPLACEMENT "***"
#define MAX_LINE_LENGTH 4096
#define DEFAULT_PATTERN_CAPACITY 32

/* 互斥量用一次性语义初始化：CAS 提前发布标志会让后到线程对未初始化
 *（macOS 上非全零合法值）的互斥量加锁，再与胜者 pthread_mutex_init /
 * InitializeCriticalSection 相撞。 */
static void mutex_init_once(void)
{
    (void)airy_mtx_init(&g_mutex);
}

/** @brief Thread-safe initialization. */
static void ensure_initialized(void)
{
    if (atomic_load_explicit(&g_initialized, memory_order_acquire))
        return;
    airy_call_once(&g_mutex_once, mutex_init_once);
    airy_mtx_lock(&g_mutex);
    if (!atomic_load_explicit(&g_initialized, memory_order_acquire)) {
        g_pattern_capacity = DEFAULT_PATTERN_CAPACITY;
        g_patterns = AIRY_CALLOC(g_pattern_capacity, sizeof(sensitive_field_t));
        for (size_t i = 0; i < sizeof(default_patterns) / sizeof(default_patterns[0]) &&
                           g_patterns && i < g_pattern_capacity; i++) {
            g_patterns[i] = default_patterns[i];
            g_pattern_count = i + 1;
        }
        /* 先发布 initialized 再解锁，最后才允许打日志：若在持锁时记
         * SVC_LOG_*，日志路径会回调 sanitize_core 重新加锁而死锁。 */
        atomic_store_explicit(&g_initialized, 1, memory_order_release);
        airy_mtx_unlock(&g_mutex);
        if (!g_patterns)
            SVC_LOG_ERROR("C-L02: SANITIZER: ALLOC-FAIL capacity=%zu", g_pattern_capacity);
        return;
    }
    airy_mtx_unlock(&g_mutex);
}

/** @brief Simple case-insensitive string comparison. */
static const char *log_strcasestr(const char *haystack, const char *needle)
{
    if (!haystack || !needle) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    size_t haystack_len = strlen(haystack);
    size_t needle_len = strlen(needle);

    if (needle_len > haystack_len) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    for (size_t i = 0; i <= haystack_len - needle_len; i++) {
        int match = 1;
        for (size_t j = 0; j < needle_len; j++) {
            if (tolower((unsigned char)haystack[i + j]) != tolower((unsigned char)needle[j])) {
                match = 0;
                break;
            }
        }
        if (match)
            return &haystack[i];
    }
    AIRY_ERROR_NULL(AIRY_ERR_UNKNOWN, "operation failed");
}

/** @brief Find the start position of a matching pattern. */
static const char *find_pattern(const char *message, const sensitive_field_t *pattern)
{
    const char *pos = message;
    while ((pos = log_strcasestr(pos, pattern->pattern)) != NULL) {

        if (pos > message) {
            char prev = *(pos - 1);
            /* '?' '&' ';' '/' 是 URL/查询串字段边界：?token=xxx、&access_token=yyy
             * 若按普通标识符前缀判定会被整体跳过，导致查询串凭证不脱敏。 */
            if (!isspace(prev) && prev != '"' && prev != '\'' && prev != ',' && prev != '?' &&
                prev != '&' && prev != ';' && prev != '/') {
                pos++;
                continue;
            }
        }

        const char *after = pos + strlen(pattern->pattern);
        if (*after && *after != '=' && *after != ':' && *after != ' ' && *after != '"' &&
            *after != '\'' && *after != '\n' && *after != '&') {
            pos++;
            continue;
        }

        return pos;
    }
    AIRY_ERROR_NULL(AIRY_ERR_UNKNOWN, "operation failed");
}

/** @brief Find the end position of a field value. */
static const char *find_value_end(const char *value_start)
{
    if (!value_start || !*value_start) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    char quote = 0;
    if (*value_start == '"' || *value_start == '\'') {
        quote = *value_start;
        value_start++;
    }

    if (quote) {
        const char *end = strchr(value_start, quote);
        return end ? end + 1 : NULL;
    }

    const char *end = value_start;
    while (*end && !isspace(*end) && *end != ',' && *end != '&' && *end != '"')
        end++;
    return end;
}

/** @brief 跳过字段名后的分隔符与空白。 */
static const char *sanitize_value_start(const char *p)
{
    while (*p && (isspace((unsigned char)*p) || *p == '=' || *p == ':')) {
        p++;
    }
    return p;
}

/* 脱敏单个命中字段：写入替换并返回下一扫描位置；空间不足返回 NULL。 */
static const char *sanitize_emit(const sensitive_field_t *field, const char *pos,
                                 char *out, char *out_end, size_t *needed)
{
    const char *after = pos + strlen(field->pattern);
    const char *vstart = sanitize_value_start(after), *vend = find_value_end(vstart);
    size_t name_len = (size_t)(after - pos);
    *needed = name_len + 1 + strlen(field->replacement) + 1;
    if ((size_t)(out_end - out) < *needed)
        return NULL;
    __builtin_memcpy(out, pos, name_len);
    out[name_len] = '=';
    __builtin_memcpy(out + name_len + 1, field->replacement, strlen(field->replacement));
    out[*needed - 1] = '\0';
    return vend ? vend : vstart + strlen(vstart);
}

/** @brief Core sanitization logic. */
static int sanitize_core(const char *message, char *buffer, size_t buffer_size)
{
    if (!message || !buffer || buffer_size == 0) {
        SVC_LOG_ERROR("C-L02: SANITIZER: SANITIZE-FAIL reason=invalid_param");
        return AIRY_ERR_INVALID_PARAM;
    }

    ensure_initialized();
    airy_mtx_lock(&g_mutex);

    char *out = buffer;
    char *out_end = buffer + buffer_size - 1;
    const char *pos = message;
    size_t fail_needed = 0;

    while (*pos && out < out_end && fail_needed == 0) {
        const sensitive_field_t *hit = NULL;
        for (size_t i = 0; i < g_pattern_count && !hit; i++) {
            const char *match = find_pattern(pos, &g_patterns[i]);
            if (match && match == pos)
                hit = &g_patterns[i];
        }
        if (!hit) {
            *out++ = *pos++;
            continue;
        }
        size_t needed = 0;
        const char *next = sanitize_emit(hit, pos, out, out_end, &needed);
        if (!next) {
            fail_needed = needed;
            break;
        }
        out += needed - 1;
        pos = next;
    }

    *out = '\0';
    int result = fail_needed ? AIRY_ERR_OVERFLOW : (int)(out - buffer);
    airy_mtx_unlock(&g_mutex);
    if (fail_needed)
        SVC_LOG_ERROR("C-L02: SANITIZER: SANITIZE-FAIL reason=overflow buffer_size=%zu "
                      "needed=%zu",
                      buffer_size, fail_needed);
    return result;
}

void log_sanitizer_init(size_t max_fields)
{
    airy_call_once(&g_mutex_once, mutex_init_once);
    airy_mtx_lock(&g_mutex);

    if (g_patterns) {
        AIRY_FREE(g_patterns);
    }

    size_t cap = max_fields > 0 ? max_fields : DEFAULT_PATTERN_CAPACITY;
    g_patterns = AIRY_CALLOC(cap, sizeof(sensitive_field_t));
    g_pattern_count = 0;
    g_pattern_capacity = g_patterns ? cap : 0;

    if (!g_patterns) {
        /* 分配失败：不得进入下面的写入循环（对 NULL 下标写会崩溃），
         * 以零模式降级：后续脱敏按"无命中"处理。 */
        atomic_store_explicit(&g_initialized, 1, memory_order_release);
        airy_mtx_unlock(&g_mutex);
        SVC_LOG_ERROR("C-L02: SANITIZER: allocation failed, running without patterns");
        return;
    }

    for (size_t i = 0; i < sizeof(default_patterns) / sizeof(default_patterns[0]) &&
                       g_pattern_count < g_pattern_capacity; i++)
        g_patterns[g_pattern_count++] = default_patterns[i];

    atomic_store_explicit(&g_initialized, 1, memory_order_release);
    size_t count = g_pattern_count;
    size_t capacity = g_pattern_capacity;
    airy_mtx_unlock(&g_mutex);

    SVC_LOG_INFO("C-L02: SANITIZER: INIT count=%zu capacity=%zu", count, capacity);
}

void log_sanitizer_destroy(void)
{
    airy_call_once(&g_mutex_once, mutex_init_once);
    airy_mtx_lock(&g_mutex);

    if (g_patterns) {
        AIRY_FREE(g_patterns);
        g_patterns = NULL;
    }
    g_pattern_count = 0;
    g_pattern_capacity = 0;
    atomic_store_explicit(&g_initialized, 0, memory_order_release);

    /* 静态互斥量活到进程结束：销毁它会让并发中的 sanitize_core 落到
     * 已删除/未初始化的锁上；下次脱敏时 ensure_initialized 重建默认表。 */
    airy_mtx_unlock(&g_mutex);
    SVC_LOG_INFO("C-L02: SANITIZER: DESTROY");
}

bool log_sanitizer_add_pattern(const char *pattern, const char *replacement)
{
    if (!pattern)
        return false;

    ensure_initialized();
    airy_mtx_lock(&g_mutex);

    if (g_pattern_count >= g_pattern_capacity) {
        size_t count = g_pattern_count;
        size_t capacity = g_pattern_capacity;
        airy_mtx_unlock(&g_mutex);
        SVC_LOG_ERROR("C-L02: SANITIZER: ADD-PATTERN-FAIL pattern=%s count=%zu capacity=%zu",
                      pattern, count, capacity);
        return false;
    }

    g_patterns[g_pattern_count].pattern = pattern;
    g_patterns[g_pattern_count].replacement = replacement ? replacement : DEFAULT_REPLACEMENT;
    g_pattern_count++;

    airy_mtx_unlock(&g_mutex);
    return true;
}

int log_sanitize(const char *message, char *buffer, size_t buffer_size)
{
    return sanitize_core(message, buffer, buffer_size);
}

char *log_sanitize_dup(const char *message)
{
    if (!message) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    size_t alloc_size = strlen(message) + 1;
    if (alloc_size < MAX_LINE_LENGTH)
        alloc_size = MAX_LINE_LENGTH;

    char *buffer = AIRY_MALLOC(alloc_size);
    if (!buffer) {
        SVC_LOG_ERROR("C-L02: SANITIZER: DUP-FAIL reason=alloc alloc_size=%zu", alloc_size);
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    int result = sanitize_core(message, buffer, alloc_size);
    if (result < 0) {
        SVC_LOG_ERROR(
            "C-L02: SANITIZER: SANITIZE-FAIL reason=sanitize_core_error result=%d alloc_size=%zu",
            result, alloc_size);
        AIRY_FREE(buffer);
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    return buffer;
}

bool log_contains_sensitive(const char *message)
{
    if (!message)
        return false;

    ensure_initialized();
    airy_mtx_lock(&g_mutex);
    bool found = false;
    for (size_t i = 0; i < g_pattern_count; i++) {
        if (find_pattern(message, &g_patterns[i])) {
            found = true;
            break;
        }
    }
    airy_mtx_unlock(&g_mutex);
    return found;
}

const sensitive_field_t *log_get_default_patterns(size_t *count)
{
    *count = sizeof(default_patterns) / sizeof(default_patterns[0]);
    return default_patterns;
}
