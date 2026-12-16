// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file alert_manager.c
 * @brief Intelligent alert-management system implementation.
 *
 * 0.1.9 0c (IRON-6 归位)：实现从 daemons/common/src/util/ 迁入
 * commons/utils/observability。
 *
 * 0.1.21 §45.195 分域拆件：告警生命周期（触发/解除/确认与通知分发）迁至
 * alert_manager_alert.c，规则评估与指标记账迁至 alert_manager_eval.c；
 * 本文件保留全局状态实体 g_am、初始化/关闭、规则与通道/回调登记、查询与
 * 字符串转换。共享面收口于 alert_manager_int.h，公共 API/ABI 不变。
 *
 * @see alert_manager.h
 */

#include "alert_manager_int.h"

#include "safe_string_utils.h"
#include "svc_logger.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "error.h"

am_state_ctx_t g_am = {0};

am_alert_t *find_active_alert(const char *name)
{
    for (uint32_t i = 0; i < g_am.active_alert_count; i++) {
        if (strcmp(g_am.active_alerts[i].name, name) == 0)
            return &g_am.active_alerts[i];
    }
    AIRY_ERROR_NULL(AIRY_ERR_OVERFLOW, "limit exceeded");
}

static am_rule_t *find_rule(const char *name)
{
    for (uint32_t i = 0; i < g_am.rule_count; i++) {
        if (strcmp(g_am.rules[i].name, name) == 0)
            return &g_am.rules[i];
    }
    AIRY_ERROR_NULL(AIRY_ERR_OVERFLOW, "limit exceeded");
}

AIRY_API am_config_t am_create_default_config(void)
{
    am_config_t config;
    __builtin_memset(&config, 0, sizeof(am_config_t));
    config.evaluation_interval_ms = 10000;
    config.default_cooldown_ms = 60000;
    config.max_notifications_per_alert = 10;
    config.escalation_timeout_ms = 300000;
    config.enable_deduplication = true;
    config.enable_suppression = true;
    return config;
}

AIRY_API int am_init(const am_config_t *config)
{
    if (g_am.initialized)
        return 0;

    if (config) {
        __builtin_memcpy(&g_am.config, config, sizeof(am_config_t));
    } else {
        g_am.config = am_create_default_config();
    }

    airy_err_t err = airy_mtx_init(&g_am.mutex);
    if (err != AIRY_SUCCESS)
        return AIRY_ERR_UNKNOWN;

    __builtin_memset(g_am.rules, 0, sizeof(g_am.rules));
    g_am.rule_count = 0;
    __builtin_memset(g_am.active_alerts, 0, sizeof(g_am.active_alerts));
    g_am.active_alert_count = 0;
    g_am.channel_count = 0;
    g_am.callback_count = 0;
    g_am.initialized = true;

    am_channel_t log_channel;
    __builtin_memset(&log_channel, 0, sizeof(am_channel_t));
    log_channel.type = AM_CHANNEL_LOG;
    safe_strcpy(log_channel.name, "default_log", AM_MAX_NAME_LEN);
    log_channel.min_level = AM_LEVEL_WARNING;
    log_channel.enabled = true;
    am_register_channel(&log_channel);

    AIRY_LOG_INFO("Alert manager initialized (eval_interval=%ums, dedup=%s)",
             g_am.config.evaluation_interval_ms, g_am.config.enable_deduplication ? "on" : "off");
    return 0;
}

AIRY_API void am_shutdown(void)
{
    if (!g_am.initialized)
        return;

    airy_mtx_lock(&g_am.mutex);
    g_am.initialized = false;
    airy_mtx_unlock(&g_am.mutex);

    airy_mtx_destroy(&g_am.mutex);

    AIRY_LOG_INFO("Alert manager shutdown");
}

AIRY_API int am_add_rule(const am_rule_t *rule)
{
    if (!rule)
        return AIRY_ERR_INVALID_PARAM;
    if (!g_am.initialized)
        am_init(NULL);

    airy_mtx_lock(&g_am.mutex);

    if (find_rule(rule->name)) {
        am_rule_t *existing = find_rule(rule->name);
        __builtin_memcpy(existing, rule, sizeof(am_rule_t));
        airy_mtx_unlock(&g_am.mutex);
        return 0;
    }

    if (g_am.rule_count >= AM_MAX_RULES) {
        airy_mtx_unlock(&g_am.mutex);
        return AIRY_ERR_OVERFLOW;
    }

    __builtin_memcpy(&g_am.rules[g_am.rule_count], rule, sizeof(am_rule_t));
    g_am.rule_count++;

    airy_mtx_unlock(&g_am.mutex);

    AIRY_LOG_INFO("Alert rule added: %s (type=%d, level=%s)", rule->name, rule->type,
             am_level_to_string(rule->level));
    return 0;
}

AIRY_API int am_remove_rule(const char *name)
{
    if (!name)
        return AIRY_ERR_INVALID_PARAM;

    airy_mtx_lock(&g_am.mutex);

    for (uint32_t i = 0; i < g_am.rule_count; i++) {
        if (strcmp(g_am.rules[i].name, name) == 0) {
            if (i < g_am.rule_count - 1) {
                g_am.rules[i] = g_am.rules[g_am.rule_count - 1];
            }
            __builtin_memset(&g_am.rules[g_am.rule_count - 1], 0, sizeof(am_rule_t));
            g_am.rule_count--;
            airy_mtx_unlock(&g_am.mutex);
            return 0;
        }
    }

    airy_mtx_unlock(&g_am.mutex);
    return AIRY_ERR_NOT_FOUND;
}

AIRY_API int am_set_rule_enabled(const char *name, bool enabled)
{
    if (!name)
        return AIRY_ERR_INVALID_PARAM;

    airy_mtx_lock(&g_am.mutex);

    am_rule_t *rule = find_rule(name);
    if (!rule) {
        airy_mtx_unlock(&g_am.mutex);
        return AIRY_ERR_NOT_FOUND;
    }

    rule->enabled = enabled;
    airy_mtx_unlock(&g_am.mutex);

    return 0;
}

AIRY_API int am_register_channel(const am_channel_t *channel)
{
    if (!channel)
        return AIRY_ERR_INVALID_PARAM;

    airy_mtx_lock(&g_am.mutex);

    if (g_am.channel_count >= AM_MAX_CHANNELS) {
        airy_mtx_unlock(&g_am.mutex);
        return AIRY_ERR_OVERFLOW;
    }

    __builtin_memcpy(&g_am.channels[g_am.channel_count], channel, sizeof(am_channel_t));
    g_am.channel_count++;

    airy_mtx_unlock(&g_am.mutex);

    AIRY_LOG_INFO("Alert channel registered: %s (type=%d)", channel->name, channel->type);
    return 0;
}

AIRY_API int am_register_callback(am_alert_callback_t callback, void *user_data,
                                  am_level_t min_level)
{
    if (!callback)
        return AIRY_ERR_INVALID_PARAM;

    airy_mtx_lock(&g_am.mutex);

    if (g_am.callback_count >= AM_MAX_CALLBACKS) {
        airy_mtx_unlock(&g_am.mutex);
        return AIRY_ERR_OVERFLOW;
    }

    g_am.callbacks[g_am.callback_count].callback = callback;
    g_am.callbacks[g_am.callback_count].user_data = user_data;
    g_am.callbacks[g_am.callback_count].min_level = min_level;
    g_am.callback_count++;

    airy_mtx_unlock(&g_am.mutex);

    return 0;
}

AIRY_API int am_get_active_alerts(am_alert_t *alerts, uint32_t max_count, uint32_t *found_count)
{
    if (!alerts || !found_count)
        return AIRY_ERR_INVALID_PARAM;

    airy_mtx_lock(&g_am.mutex);

    uint32_t count = g_am.active_alert_count < max_count ? g_am.active_alert_count : max_count;
    __builtin_memcpy(alerts, g_am.active_alerts, count * sizeof(am_alert_t));
    *found_count = count;

    airy_mtx_unlock(&g_am.mutex);
    return 0;
}

AIRY_API int am_get_alerts_by_level(am_level_t level, am_alert_t *alerts, uint32_t max_count,
                                    uint32_t *found_count)
{
    if (!alerts || !found_count)
        return AIRY_ERR_INVALID_PARAM;

    airy_mtx_lock(&g_am.mutex);

    uint32_t count = 0;
    for (uint32_t i = 0; i < g_am.active_alert_count && count < max_count; i++) {
        if (g_am.active_alerts[i].level == level) {
            __builtin_memcpy(&alerts[count], &g_am.active_alerts[i], sizeof(am_alert_t));
            count++;
        }
    }
    *found_count = count;

    airy_mtx_unlock(&g_am.mutex);
    return 0;
}

AIRY_API uint32_t am_active_alert_count(void)
{
    return g_am.active_alert_count;
}

AIRY_API const char *am_level_to_string(am_level_t level)
{
    static const char *level_strings[] = {"INFO", "WARNING", "CRITICAL", "EMERGENCY"};
    if (level < 0 || level > AM_LEVEL_EMERGENCY)
        return "UNKNOWN";
    return level_strings[level];
}

AIRY_API const char *am_state_to_string(am_state_t state)
{
    static const char *state_strings[] = {"PENDING", "FIRING", "RESOLVED", "SUPPRESSED",
                                          "ACKNOWLEDGED"};
    if (state < 0 || state > AM_STATE_ACKNOWLEDGED)
        return "UNKNOWN";
    return state_strings[state];
}
