/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file alert_manager_int.h
 * @brief 告警管理分域拆件的内部契约头（0.1.21 §45.195）。
 *
 * 仅由 alert_manager.c / alert_manager_eval.c / alert_manager_alert.c
 * 三个实现文件包含：共享全局状态实体 g_am 的类型定义与跨件活动告警查找。
 * 公共 API 仍由 alert_manager.h 承担。
 */

#ifndef AIRY_RT_ALERT_MANAGER_INT_H
#define AIRY_RT_ALERT_MANAGER_INT_H

#include "alert_manager.h"

#include "platform.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AM_MAX_CALLBACKS 8

typedef struct {
    am_alert_callback_t callback;
    void *user_data;
    am_level_t min_level;
} am_callback_entry_t;

typedef struct {
    am_config_t config;
    am_rule_t rules[AM_MAX_RULES];
    uint32_t rule_count;
    am_alert_t active_alerts[AM_MAX_ACTIVE_ALERTS];
    uint32_t active_alert_count;
    am_channel_t channels[AM_MAX_CHANNELS];
    uint32_t channel_count;
    am_callback_entry_t callbacks[AM_MAX_CALLBACKS];
    uint32_t callback_count;
    bool initialized;
    airy_mtx_t mutex;
    struct {
        char name[128];
        double value;
    } latest_metrics[AM_MAX_RULES];
    struct {
        char name[128];
        double values[8];
        uint32_t count;
        uint32_t head;
    } metric_history[AM_MAX_RULES];
    uint32_t metric_count;
} am_state_ctx_t;

extern am_state_ctx_t g_am;

am_alert_t *find_active_alert(const char *name);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_RT_ALERT_MANAGER_INT_H */
