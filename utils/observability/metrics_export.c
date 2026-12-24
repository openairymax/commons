// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file metrics_export.c
 * @brief 统一指标导出域：Prometheus 文本与 JSON 序列化
 *
 * 只读快照：持有全局指标表互斥锁期间遍历模块与条目，按 Prometheus 文本
 * 或 JSON 形态追加到动态缓冲区。容量不足时倍增扩容，保证输出完整。
 *
 * 与 unified_metrics.c 的分工：注册表状态与采集语义留在 unified_metrics.c，
 * 本单元不持有任何全局状态，一律经 um_state() 取唯一实例。
 */

#include "unified_metrics_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "airy_memory.h"
#include "error.h"
#include "safe_string_utils.h"
#include "svc_logger.h"

static bool um_sep_char_ok(char ch)
{
    return ch == '.' || ch == '-' || ch == ' ';
}

static int sanitize_prom_name(const char *in, char *out, size_t out_size)
{
    if (!in || !out || out_size == 0)
        return AIRY_ERR_INVALID_PARAM;
    size_t j = 0;
    for (size_t i = 0; in[i] && j < out_size - 1; i++) {
        char ch = in[i];
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
            ch == '_') {
            out[j++] = ch;
        } else if (um_sep_char_ok(ch)) {
            out[j++] = '_';
        }
    }
    out[j] = '\0';
    return (j > 0) ? 0 : AIRY_ERR_INVALID_PARAM;
}

static const char *prom_name(const char *module_name, const char *safe_name, char *prefixed,
                             size_t prefixed_size)
{
    if (strncmp(safe_name, "airy_", 5) == 0) {
        snprintf(prefixed, prefixed_size, "%s", safe_name);
        return prefixed;
    }
    snprintf(prefixed, prefixed_size, "airy_%s_%s", module_name, safe_name);
    return prefixed;
}

static void prom_labels(const char *labels, char *out, size_t out_size)
{
    out[0] = '\0';
    if (!labels || !labels[0])
        return;
    if (strchr(labels, '=')) {
        snprintf(out, out_size, "%s", labels);
        return;
    }
    size_t used = 0;
    const char *p = labels;
    while (*p && used + 8 < out_size) {
        const char *comma = strchr(p, ',');
        size_t len = comma ? (size_t)(comma - p) : strlen(p);
        if (used > 0)
            used += (size_t)snprintf(out + used, out_size - used, ",");
        used += (size_t)snprintf(out + used, out_size - used, "%.*s=\"\"", (int)len, p);
        if (!comma)
            break;
        p = comma + 1;
    }
}

static const char *metric_type_string(um_metric_type_t type)
{
    switch (type) {
    case UM_TYPE_COUNTER:
        return "counter";
    case UM_TYPE_GAUGE:
        return "gauge";
    case UM_TYPE_HISTOGRAM:
        return "histogram";
    case UM_TYPE_SUMMARY:
        return "summary";
    default:
        return "untyped";
    }
}

AIRY_API char *um_export_prometheus(void)
{
    return um_export_prometheus_module(NULL);
}

AIRY_API char *um_export_prometheus_module(const char *module_name)
{
    um_state_t *st = um_state();
    if (!st->initialized) {
        SVC_LOG_ERROR("um_export_prometheus_module: metrics not initialized");
        AIRY_ERROR_NULL(AIRY_ERR_UNKNOWN, "validation failed");
    }

    um_update_default_metrics();
    airy_mtx_lock(&st->mutex);

    size_t buf_size = 8192;
    char *buf = (char *)AIRY_MALLOC(buf_size);
    if (!buf) {
        airy_mtx_unlock(&st->mutex);
        SVC_LOG_ERROR("um_export_prometheus_module: memory allocation failed for export buffer");
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }
    size_t pos = 0;

#define PAPPEND(fmt, ...)                                                                          \
    do {                                                                                           \
        int w =                                                                                    \
            snprintf(buf + pos, buf_size - pos, fmt,                                               \
                     ##__VA_ARGS__); /* flawfinder: ignore - bounded snprintf in PAPPEND macro */  \
        if (w < 0) {                                                                               \
            AIRY_FREE(buf);                                                                        \
            airy_mtx_unlock(&st->mutex);                                                           \
            return NULL;                                                                           \
        }                                                                                          \
        if ((size_t)w >= buf_size - pos) {                                                         \
            buf_size *= 2;                                                                         \
            char *nb = (char *)AIRY_MALLOC(buf_size);                                              \
            if (!nb) {                                                                             \
                AIRY_FREE(buf);                                                                    \
                airy_mtx_unlock(&st->mutex);                                                       \
                return NULL;                                                                       \
            }                                                                                      \
            __builtin_memcpy(nb, buf, pos);                                                        \
            AIRY_FREE(buf);                                                                        \
            buf = nb;                                                                              \
            w = snprintf(buf + pos, buf_size - pos, fmt,                                           \
                         ##__VA_ARGS__); /* flawfinder: ignore - bounded realloc+snprintf retry */ \
            if (w < 0 || (size_t)w >= buf_size - pos) {                                            \
                AIRY_FREE(buf);                                                                    \
                airy_mtx_unlock(&st->mutex);                                                       \
                return NULL;                                                                       \
            }                                                                                      \
        }                                                                                          \
        pos += (size_t)w;                                                                          \
    } while (0)

    char safe_name[256];
    char prefixed_name[384];

    for (uint32_t m = 0; m < st->module_count; m++) {
        um_module_metrics_t *mod = &st->modules[m];

        if (module_name && strcmp(mod->module_name, module_name) != 0)
            continue;

        for (uint32_t i = 0; i < mod->metric_count; i++) {
            um_metric_entry_t *entry = &mod->metrics[i];

            if (sanitize_prom_name(entry->name, safe_name, sizeof(safe_name)) != 0)
                continue;

            const char *export_name =
                prom_name(mod->module_name, safe_name, prefixed_name, sizeof(prefixed_name));

            if (entry->help[0]) {
                PAPPEND("# HELP %s %s\n", export_name, entry->help);
            }
            PAPPEND("# TYPE %s %s\n", export_name, metric_type_string(entry->type));

            char labelbuf[256];
            prom_labels(entry->labels, labelbuf, sizeof(labelbuf));
            if (labelbuf[0]) {
                PAPPEND("%s{%s,module=\"%s\",instance=\"%s\"}", export_name, labelbuf,
                        mod->module_name, mod->instance_id);
            } else {
                PAPPEND("%s{module=\"%s\",instance=\"%s\"}", export_name, mod->module_name,
                        mod->instance_id);
            }

            switch (entry->type) {
            case UM_TYPE_COUNTER:
                PAPPEND(" %.17g\n", entry->value);
                break;
            case UM_TYPE_GAUGE:
                PAPPEND(" %.17g\n", entry->value);
                break;
            case UM_TYPE_HISTOGRAM:
            case UM_TYPE_SUMMARY:
                PAPPEND("_sum %.17g\n%s_count{module=\"%s\",instance=\"%s\"} %llu\n", entry->sum,
                        prefixed_name, mod->module_name, mod->instance_id,
                        (unsigned long long)entry->count);
                break;
            }
        }
    }

#undef PAPPEND

    st->stats.total_exports++;
    airy_mtx_unlock(&st->mutex);

    return buf;
}

AIRY_API char *um_export_json(void)
{
    um_state_t *st = um_state();
    if (!st->initialized) {
        SVC_LOG_ERROR("um_export_json: metrics not initialized");
        AIRY_ERROR_NULL(AIRY_ERR_UNKNOWN, "validation failed");
    }

    um_update_default_metrics();
    airy_mtx_lock(&st->mutex);

    size_t buf_size = 8192;
    char *buf = (char *)AIRY_MALLOC(buf_size);
    if (!buf) {
        airy_mtx_unlock(&st->mutex);
        SVC_LOG_ERROR("um_export_json: memory allocation failed for export buffer");
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }
    size_t pos = 0;

    pos = safe_fmt_append(buf, buf_size, pos, "{\"service\":\"%s\",\"modules\":{",
                          st->config.service_name);

    for (uint32_t m = 0; m < st->module_count; m++) {
        um_module_metrics_t *mod = &st->modules[m];
        if (m > 0)
            pos = safe_fmt_append(buf, buf_size, pos, ",");
        pos = safe_fmt_append(buf, buf_size, pos, "\"%s\":{", mod->module_name);

        for (uint32_t i = 0; i < mod->metric_count; i++) {
            um_metric_entry_t *entry = &mod->metrics[i];
            if (i > 0)
                pos = safe_fmt_append(buf, buf_size, pos, ",");
            pos = safe_fmt_append(buf, buf_size, pos,
                                  "\"%s\":{\"type\":\"%s\",\"value\":%.17g,\"count\":%llu}",
                                  entry->name, metric_type_string(entry->type), entry->value,
                                  (unsigned long long)entry->count);
        }
        pos = safe_fmt_append(buf, buf_size, pos, "}");
    }

    pos = safe_fmt_append(buf, buf_size, pos, "}}");

    st->stats.total_exports++;
    airy_mtx_unlock(&st->mutex);

    return buf;
}
