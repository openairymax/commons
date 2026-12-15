/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file unified_metrics_internal.h
 * @brief 统一指标内部契约：全局状态布局与跨单元状态入口
 *
 * unified_metrics.c 独占指标注册表状态（配置/模块表/统计/互斥锁），
 * metrics_export.c 只负责把注册表序列化成 Prometheus 文本与 JSON。导出域
 * 必须看到完整模块表与统计计数，但不能各持一份状态——两份状态会让导出
 * 永远读到空表。因此状态布局集中在本头文件，全局唯一实例仍由
 * unified_metrics.c 定义，导出域只经 um_state() 取句柄；互斥原语直接使用
 * platform.h 的 airy_mtx_t，不再套第二层包装。
 *
 * 本头文件属实现私有契约：安装规则以 PATTERN "*_internal.h" EXCLUDE 排除，
 * 不进入对外头文件集。
 */

#ifndef AIRY_RT_UNIFIED_METRICS_INTERNAL_H
#define AIRY_RT_UNIFIED_METRICS_INTERNAL_H

#include "unified_metrics.h"

#include "platform.h"

typedef struct {
    um_config_t config;
    um_module_metrics_t modules[UM_MAX_MODULES];
    uint32_t module_count;
    um_stats_t stats;
    bool initialized;
    airy_mtx_t mutex;
} um_state_t;

/* 定义在 unified_metrics.c：全局指标注册表唯一实例句柄。 */
um_state_t *um_state(void);

#endif /* AIRY_RT_UNIFIED_METRICS_INTERNAL_H */
