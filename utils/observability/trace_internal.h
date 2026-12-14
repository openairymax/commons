/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file trace_internal.h
 * @brief 追踪内核内部契约：Span/事件布局与导出域共享的状态入口
 *
 * trace.c 独占 Span 生命周期与全局链表，trace_export.c 只负责把链表序列化
 * 成 JSON。导出域必须看到节点布局与事件字段，但不能各自持有全局状态——两份
 * 状态会让导出永远读到空链表（统计面空转的典型形态）。因此节点布局与容量
 * 上限集中在本头文件，全局状态仍由 trace.c 单独定义，导出域只经 tr_state()
 * 取句柄；互斥原语直接使用 platform.h 的 airy_mtx_t，不再套第二层包装。
 *
 * 本头文件属实现私有契约：安装规则以 PATTERN "*_internal.h" EXCLUDE 排除，
 * 不进入对外头文件集。
 */

#ifndef AIRY_RT_TRACE_INTERNAL_H
#define AIRY_RT_TRACE_INTERNAL_H

#include "trace.h"

#include <stdint.h>

#include "atomic_compat.h"
#include "platform.h"

/* 热路径埋点的容量上限：Span 与事件都必须有界，否则长时间运行必然无界增长。 */
#define MAX_SPANS 1024
#define MAX_EVENTS_PER_SPAN 64
#define MAX_TRACE_ID_LEN 64
#define MAX_SPAN_ID_LEN 32

typedef struct trace_event {
    char name[128];
    int64_t timestamp;
    char attributes[512];
    struct trace_event *next;
} trace_event_t;

struct airy_trace_span {
    char trace_id[MAX_TRACE_ID_LEN];
    char span_id[MAX_SPAN_ID_LEN];
    char parent_id[MAX_SPAN_ID_LEN];
    char name[128];
    int64_t start_time;
    int64_t end_time;
    atomic_int status;
    trace_event_t *events;
    trace_event_t *events_tail;
    int event_count;
    airy_mtx_t mutex;
    struct airy_trace_span *next;
};

typedef struct {
    atomic_uint64_t span_counter;
    atomic_uint64_t trace_counter;
    airy_trace_span_t *head;
    airy_trace_span_t *tail;
    airy_mtx_t mutex;
    int initialized;
    int span_count;
} trace_state_t;

/* 定义在 trace.c：懒初始化（可重入）与全局状态句柄。 */
int tr_init(void);
trace_state_t *tr_state(void);

#endif /* AIRY_RT_TRACE_INTERNAL_H */
