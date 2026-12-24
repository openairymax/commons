// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file trace.c
 * @brief 追踪内核：Span 生命周期、事件挂载与全局链表治理
 *
 * 本单元独占全局状态（trace_state_t）与懒初始化：创建/结束 Span、追加事件、
 * 清理链表都在此完成。JSON 序列化在 trace_export.c，两者经 trace_internal.h
 * 共享节点布局，全局状态只有一份——各持一份会让导出永远读到空链表。
 *
 * 容量上限（MAX_SPANS / MAX_EVENTS_PER_SPAN）是热路径兜底：超限丢弃新样本
 * 而不阻塞调用方，保证长时间运行不无界增长。
 */

#include "trace_internal.h"

#include <time.h>

/* Unified base library compatibility layer */
#include "airy_memory.h"
#include "string_compat.h"

#include "error.h"

static trace_state_t g_trace_state;

int tr_init(void)
{
    if (g_trace_state.initialized) {
        return 0;
    }

    if (airy_mtx_init(&g_trace_state.mutex) != 0) {
        return AIRY_EINVAL;
    }

    atomic_init(&g_trace_state.span_counter, 0);
    atomic_init(&g_trace_state.trace_counter, 0);
    g_trace_state.head = NULL;
    g_trace_state.tail = NULL;
    g_trace_state.span_count = 0;
    g_trace_state.initialized = 1;
    return 0;
}

trace_state_t *tr_state(void)
{
    return &g_trace_state;
}

static void generate_id(char *buffer, size_t size, uint64_t counter, const char *prefix)
{
    snprintf(buffer, size, "%s-%016llx-%08llx", prefix, (unsigned long long)time(NULL),
             (unsigned long long)counter);
}

static trace_event_t *create_event(const char *name, const char *attributes)
{
    trace_event_t *event = (trace_event_t *)AIRY_MALLOC(sizeof(trace_event_t));
    if (!event) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    AIRY_MEMSET(event, 0, sizeof(trace_event_t));

    if (name) {
        AIRY_STRNCPY_TERM(event->name, name, sizeof(event->name));
        event->name[sizeof(event->name) - 1] = '\0';
    }

    event->timestamp = (int64_t)(airy_time_ns() / 1000);

    if (attributes) {
        AIRY_STRNCPY_TERM(event->attributes, attributes, sizeof(event->attributes));
        event->attributes[sizeof(event->attributes) - 1] = '\0';
    }

    return event;
}

static void free_events(trace_event_t *head)
{
    while (head) {
        trace_event_t *next = head->next;
        AIRY_FREE(head);
        head = next;
    }
}

/* Caller holds g_trace_state.mutex. Reclaim the oldest completed span so a
 * long-running daemon keeps recording recent traces instead of permanently
 * dropping every span once the cap is reached. */
static int trace_reclaim_locked(void)
{
    airy_trace_span_t *prev = NULL;
    airy_trace_span_t *cur = g_trace_state.head;
    while (cur) {
        airy_mtx_lock(&cur->mutex);
        int finished = atomic_load(&cur->status) != 0;
        airy_mtx_unlock(&cur->mutex);
        if (finished) {
            if (prev)
                prev->next = cur->next;
            else
                g_trace_state.head = cur->next;
            if (g_trace_state.tail == cur)
                g_trace_state.tail = prev;
            free_events(cur->events);
            airy_mtx_destroy(&cur->mutex);
            AIRY_FREE(cur);
            if (g_trace_state.span_count > 0)
                g_trace_state.span_count--;
            return 1;
        }
        prev = cur;
        cur = cur->next;
    }
    return 0;
}

airy_trace_span_t *airy_trace_begin(const char *name, const char *parent_id)
{
    if (!name) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    if (tr_init() != 0) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    airy_trace_span_t *span = (airy_trace_span_t *)AIRY_MALLOC(sizeof(airy_trace_span_t));
    if (!span) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    AIRY_MEMSET(span, 0, sizeof(airy_trace_span_t));

    uint64_t trace_id = atomic_fetch_add(&g_trace_state.trace_counter, 1);
    uint64_t span_id = atomic_fetch_add(&g_trace_state.span_counter, 1);

    generate_id(span->trace_id, sizeof(span->trace_id), trace_id, "tr");
    generate_id(span->span_id, sizeof(span->span_id), span_id, "sp");

    if (parent_id) {
        AIRY_STRNCPY_TERM(span->parent_id, parent_id, sizeof(span->parent_id));
        span->parent_id[sizeof(span->parent_id) - 1] = '\0';
    } else {
        span->parent_id[0] = '\0';
    }

    AIRY_STRNCPY_TERM(span->name, name, sizeof(span->name));
    span->name[sizeof(span->name) - 1] = '\0';

    span->start_time = (int64_t)(airy_time_ns() / 1000);
    span->end_time = 0;
    atomic_init(&span->status, 0);
    span->events = NULL;
    span->events_tail = NULL;
    span->event_count = 0;

    if (airy_mtx_init(&span->mutex) != 0) {
        AIRY_FREE(span);
        AIRY_ERROR_NULL(AIRY_ERR_OVERFLOW, "limit exceeded");
    }

    airy_mtx_lock(&g_trace_state.mutex);

    /* 热路径埋点必须可长期运行：达到上限先回收最旧的已结束 span，
     * 仅当全部在途时丢弃新 span，保证有界且不永久失明。 */
    if (g_trace_state.span_count >= MAX_SPANS && !trace_reclaim_locked()) {
        airy_mtx_unlock(&g_trace_state.mutex);
        airy_mtx_destroy(&span->mutex);
        AIRY_FREE(span);
        return NULL;
    }

    span->next = NULL;
    if (g_trace_state.tail) {
        g_trace_state.tail->next = span;
        g_trace_state.tail = span;
    } else {
        g_trace_state.head = span;
        g_trace_state.tail = span;
    }
    g_trace_state.span_count++;

    airy_mtx_unlock(&g_trace_state.mutex);

    return span;
}

void airy_trace_end(airy_trace_span_t *span)
{
    if (!span) {
        return;
    }

    airy_mtx_lock(&span->mutex);

    if (atomic_load(&span->status) != 0) {
        airy_mtx_unlock(&span->mutex);
        return;
    }

    span->end_time = (int64_t)(airy_time_ns() / 1000);
    atomic_store(&span->status, 1);

    airy_mtx_unlock(&span->mutex);
}

void airy_trace_add_event(airy_trace_span_t *span, const char *name, const char *attributes)
{
    if (!span || !name) {
        return;
    }

    airy_mtx_lock(&span->mutex);

    if (atomic_load(&span->status) == 2) {
        airy_mtx_unlock(&span->mutex);
        return;
    }

    if (span->event_count >= MAX_EVENTS_PER_SPAN) {
        airy_mtx_unlock(&span->mutex);
        return;
    }

    trace_event_t *event = create_event(name, attributes);
    if (!event) {
        airy_mtx_unlock(&span->mutex);
        return;
    }

    if (span->events_tail) {
        span->events_tail->next = event;
        span->events_tail = event;
    } else {
        span->events = event;
        span->events_tail = event;
    }

    span->event_count++;

    airy_mtx_unlock(&span->mutex);
}

void airy_trace_cleanup(void)
{
    if (!g_trace_state.initialized) {
        return;
    }

    airy_mtx_lock(&g_trace_state.mutex);

    airy_trace_span_t *span = g_trace_state.head;
    while (span) {
        airy_trace_span_t *next = span->next;

        airy_mtx_lock(&span->mutex);
        span->end_time = (int64_t)(airy_time_ns() / 1000);
        atomic_store(&span->status, 1);
        free_events(span->events);
        airy_mtx_unlock(&span->mutex);

        airy_mtx_destroy(&span->mutex);
        AIRY_FREE(span);

        span = next;
    }

    g_trace_state.head = NULL;
    g_trace_state.tail = NULL;
    g_trace_state.span_count = 0;

    airy_mtx_unlock(&g_trace_state.mutex);
}

int airy_trace_get_span_count(void)
{
    if (!g_trace_state.initialized) {
        return 0;
    }

    airy_mtx_lock(&g_trace_state.mutex);

    int count = 0;
    airy_trace_span_t *span = g_trace_state.head;
    while (span) {
        count++;
        span = span->next;
    }

    airy_mtx_unlock(&g_trace_state.mutex);

    return count;
}

const char *airy_trace_span_get_trace_id(const airy_trace_span_t *span)
{
    return span ? span->trace_id : NULL;
}

const char *airy_trace_span_get_span_id(const airy_trace_span_t *span)
{
    return span ? span->span_id : NULL;
}

const char *airy_trace_span_get_parent_id(const airy_trace_span_t *span)
{
    return span ? span->parent_id : NULL;
}

const char *airy_trace_span_get_name(const airy_trace_span_t *span)
{
    return span ? span->name : NULL;
}

int64_t airy_tspan_get_start_time_us(const airy_trace_span_t *span)
{
    return span ? span->start_time : 0;
}

int64_t airy_tspan_get_end_time_us(const airy_trace_span_t *span)
{
    return span ? span->end_time : 0;
}

/* Historical naming difference: the header declares airy_trace_span_get_*
 * (called by telemetry.c etc.) while the implementation long used
 * airy_tspan_get_* definitions. Add the long-name definitions here so
 * linking and API stay consistent. */
int64_t airy_trace_span_get_start_time_us(const airy_trace_span_t *span)
{
    return airy_tspan_get_start_time_us(span);
}

int64_t airy_trace_span_get_end_time_us(const airy_trace_span_t *span)
{
    return airy_tspan_get_end_time_us(span);
}

int airy_trace_span_get_status(const airy_trace_span_t *span)
{
    return span ? atomic_load(&span->status) : 0;
}
