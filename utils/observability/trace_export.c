// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file trace_export.c
 * @brief 追踪导出域：把 Span 链表序列化为 OpenTelemetry 风格 JSON
 *
 * 只读快照：遍历 trace.c 维护的全局链表，逐 Span 加锁拷贝字段后追加到
 * 动态缓冲区。容量不足时倍增并从当前 Span 起点重发，保证输出始终是完整
 * 的合法 JSON，不产生半截记录。
 *
 * 与 trace.c 的分工：Span 生命周期（begin/end/add_event/cleanup）留在
 * trace.c，本单元不创建也不销毁节点，状态一律经 tr_state() 取用。
 */

#include "trace_internal.h"

#include <stdarg.h>
#include <stdio.h>

#include "airy_memory.h"
#include "error.h"

/* snprintf 截断时返回「应有长度」而非实际写入量，直接 offset += 会让
 * offset 越过 buffer_size，后续 buffer_size - offset 下溢成巨值，
 * 构成越界写。统一经该包装追加：截断时把 offset 钳到 buffer_size-1
 * （保持 NUL 终止），由导出循环的倍增扩容逻辑接力。 */
static size_t trace_append(char *buffer, size_t buffer_size, size_t offset, const char *fmt, ...)
{
    if (!buffer || offset + 1 >= buffer_size)
        return offset;

    va_list ap;
    va_start(ap, fmt);
    int need = vsnprintf(buffer + offset, buffer_size - offset, fmt, ap);
    va_end(ap);

    if (need < 0)
        return offset;
    if ((size_t)need >= buffer_size - offset)
        return buffer_size - 1;
    return offset + (size_t)need;
}

static size_t tr_emit(char *buffer, size_t buffer_size, size_t offset, trace_event_t *event)
{
    offset = trace_append(buffer, buffer_size, offset, "    \"events\": [\n");

    int first_event = 1;
    while (event) {
        if (!first_event) {
            offset = trace_append(buffer, buffer_size, offset, ",\n");
        }
        first_event = 0;

        offset = trace_append(buffer, buffer_size, offset,
                              "      {\"name\": \"%s\", \"timestamp\": %lld", event->name,
                              (long long)event->timestamp);

        if (event->attributes[0]) {
            offset = trace_append(buffer, buffer_size, offset, ", \"attributes\": %s",
                                  event->attributes);
        }

        offset = trace_append(buffer, buffer_size, offset, "}");
        event = event->next;
    }

    offset = trace_append(buffer, buffer_size, offset, "\n    ]");
    return offset;
}

char *airy_trace_export(void)
{
    if (tr_init() != 0) {
        AIRY_ERROR_NULL(AIRY_ERR_UNKNOWN, "validation failed");
    }

    trace_state_t *st = tr_state();
    airy_mtx_lock(&st->mutex);

    size_t buffer_size = 4096;
    char *buffer = (char *)AIRY_MALLOC(buffer_size);
    if (!buffer) {
        airy_mtx_unlock(&st->mutex);
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    size_t offset = 0;
    offset = trace_append(buffer, buffer_size, offset, "[\n");

    airy_trace_span_t *span = st->head;
    int first = 1;

    while (span) {
        size_t span_start = offset;

    retry_span:
        airy_mtx_lock(&span->mutex);

        if (!first) {
            offset = trace_append(buffer, buffer_size, offset, ",\n");
        }
        first = 0;

        offset = trace_append(buffer, buffer_size, offset, "  {\n");
        offset = trace_append(buffer, buffer_size, offset, "    \"trace_id\": \"%s\",\n",
                              span->trace_id);
        offset = trace_append(buffer, buffer_size, offset, "    \"span_id\": \"%s\",\n",
                              span->span_id);

        if (span->parent_id[0]) {
            offset = trace_append(buffer, buffer_size, offset, "    \"parent_id\": \"%s\",\n",
                                  span->parent_id);
        }

        offset = trace_append(buffer, buffer_size, offset, "    \"name\": \"%s\",\n", span->name);
        offset =
            trace_append(buffer, buffer_size, offset, "    \"start_time\": %lld,\n",
                         (long long)span->start_time);

        if (span->end_time > 0) {
            offset = trace_append(buffer, buffer_size, offset, "    \"end_time\": %lld,\n",
                                  (long long)span->end_time);
            offset = trace_append(buffer, buffer_size, offset, "    \"duration_us\": %lld,\n",
                                  (long long)(span->end_time - span->start_time));
        }

        offset = trace_append(buffer, buffer_size, offset, "    \"status\": \"%s\",\n",
                              atomic_load(&span->status) == 1 ? "ok" :
                              atomic_load(&span->status) == 2 ? "error" :
                                                                "running");

        if (span->event_count > 0) {
            offset = tr_emit(buffer, buffer_size, offset, span->events);
        }

        offset = trace_append(buffer, buffer_size, offset, "\n  }");

        airy_mtx_unlock(&span->mutex);

        /* 截断判定：trace_append 截断时把 offset 钳到 buffer_size-1，此后本
         * span 的追加全部变成空操作——仅靠整条 span 之后的扩容补不回已丢
         * 失的尾段，导出 JSON 会在这里断掉。被钳制即扩容并从本 span 起点
         * 重发，直到完整写入（恰好写满到 size-1 的无损情形只是多一次重发）。 */
        if (offset >= buffer_size - 1) {
            buffer_size *= 2;
            char *new_buffer = (char *)AIRY_REALLOC(buffer, buffer_size);
            if (!new_buffer) {
                airy_mtx_unlock(&st->mutex);
                AIRY_FREE(buffer);
                AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "trace export grow failed");
            }
            buffer = new_buffer;
            offset = span_start;
            goto retry_span;
        }

        span = span->next;

        if (buffer_size > 512 && offset >= buffer_size - 512) {
            buffer_size *= 2;
            char *new_buffer = (char *)AIRY_REALLOC(buffer, buffer_size);
            if (!new_buffer) {
                airy_mtx_unlock(&st->mutex);
                AIRY_FREE(buffer);
                AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
            }
            buffer = new_buffer;
        }
    }

    offset = trace_append(buffer, buffer_size, offset, "\n]");

    airy_mtx_unlock(&st->mutex);

    return buffer;
}
