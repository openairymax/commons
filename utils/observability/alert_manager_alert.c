// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file alert_manager_alert.c
 * @brief 告警生命周期域（0.1.21 §45.195 自 alert_manager.c 拆出）。
 *
 * 承载通知分发 dispatch_notifications 与告警的触发/解除/确认
 * （am_fire/am_resolve/am_acknowledge）。状态实体 g_am 归主文件，
 * 本域仅经内部契约头访问；行为与拆件前逐行等价。
 */

#include "alert_manager_int.h"

#include "safe_string_utils.h"
#include "svc_logger.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "error.h"

static void dispatch_notifications(const am_alert_t *alert)
{
    for (uint32_t i = 0; i < g_am.callback_count; i++) {
        if (alert->level >= g_am.callbacks[i].min_level) {
            g_am.callbacks[i].callback(alert, g_am.callbacks[i].user_data);
        }
    }

    for (uint32_t i = 0; i < g_am.channel_count; i++) {
        am_channel_t *ch = &g_am.channels[i];
        if (!ch->enabled || alert->level < ch->min_level)
            continue;

        switch (ch->type) {
        case AM_CHANNEL_LOG:
            AIRY_LOG_WARN("[ALERT][%s] %s: %s (source=%s)", am_level_to_string(alert->level),
                     alert->name, alert->message, alert->source);
            break;
        case AM_CHANNEL_FILE: {
            FILE *fp = fopen(ch->config, "a");
            if (fp) {
                {
                    char _am_buf[1024];
                    snprintf(_am_buf, sizeof(_am_buf), "[%llu][%s] %s: %s (source=%s)\n",
                             (unsigned long long)alert->fired_at, am_level_to_string(alert->level),
                             alert->name, alert->message, alert->source);
                    fputs(_am_buf, fp);
                }
                fclose(fp);
            }
            break;
        }
        default:
            break;
        }
    }
}

AIRY_API int am_fire(const char *name, am_level_t level, const char *message, const char *source,
                     const char *labels)
{
    if (!name)
        return AIRY_ERR_INVALID_PARAM;
    if (!g_am.initialized)
        am_init(NULL);

    airy_mtx_lock(&g_am.mutex);

    am_alert_t *existing = find_active_alert(name);
    if (existing) {
        if (g_am.config.enable_deduplication) {
            existing->trigger_count++;
            existing->last_notified = airy_time_ms();

            if (existing->notification_count < g_am.config.max_notifications_per_alert) {
                dispatch_notifications(existing);
                existing->notification_count++;
            }

            airy_mtx_unlock(&g_am.mutex);
            return 0;
        }

        existing->level = level;
        if (message)
            safe_strcpy(existing->message, message, AM_MAX_MESSAGE_LEN);
        existing->trigger_count++;
        existing->last_notified = airy_time_ms();
        dispatch_notifications(existing);
        existing->notification_count++;

        airy_mtx_unlock(&g_am.mutex);
        return 0;
    }

    if (g_am.active_alert_count >= AM_MAX_ACTIVE_ALERTS) {
        airy_mtx_unlock(&g_am.mutex);
        AIRY_LOG_ERROR("Max active alerts reached");
        return AIRY_ERR_OVERFLOW;
    }

    am_alert_t *alert = &g_am.active_alerts[g_am.active_alert_count];
    __builtin_memset(alert, 0, sizeof(am_alert_t));
    safe_strcpy(alert->name, name, AM_MAX_NAME_LEN);
    alert->level = level;
    alert->state = AM_STATE_FIRING;
    if (message)
        safe_strcpy(alert->message, message, AM_MAX_MESSAGE_LEN);
    if (source)
        safe_strcpy(alert->source, source, sizeof(alert->source));
    if (labels)
        safe_strcpy(alert->labels, labels, sizeof(alert->labels));
    alert->fired_at = airy_time_ms();
    alert->trigger_count = 1;
    alert->notification_count = 1;
    g_am.active_alert_count++;

    dispatch_notifications(alert);

    airy_mtx_unlock(&g_am.mutex);

    AIRY_LOG_WARN("Alert fired: %s [%s] - %s", name, am_level_to_string(level),
             message ? message : "no message");
    return 0;
}

AIRY_API int am_resolve(const char *name)
{
    if (!name)
        return AIRY_ERR_INVALID_PARAM;

    airy_mtx_lock(&g_am.mutex);

    am_alert_t *alert = find_active_alert(name);
    if (!alert) {
        airy_mtx_unlock(&g_am.mutex);
        return AIRY_ERR_NOT_FOUND;
    }

    alert->state = AM_STATE_RESOLVED;
    alert->resolved_at = airy_time_ms();

    uint32_t idx = (uint32_t)(alert - g_am.active_alerts);
    if (idx < g_am.active_alert_count - 1) {
        g_am.active_alerts[idx] = g_am.active_alerts[g_am.active_alert_count - 1];
    }
    __builtin_memset(&g_am.active_alerts[g_am.active_alert_count - 1], 0, sizeof(am_alert_t));
    g_am.active_alert_count--;

    airy_mtx_unlock(&g_am.mutex);

    AIRY_LOG_INFO("Alert resolved: %s", name);
    return 0;
}

AIRY_API int am_acknowledge(const char *name)
{
    if (!name)
        return AIRY_ERR_INVALID_PARAM;

    airy_mtx_lock(&g_am.mutex);

    am_alert_t *alert = find_active_alert(name);
    if (!alert) {
        airy_mtx_unlock(&g_am.mutex);
        return AIRY_ERR_NOT_FOUND;
    }

    alert->acknowledged = true;
    alert->state = AM_STATE_ACKNOWLEDGED;

    airy_mtx_unlock(&g_am.mutex);

    AIRY_LOG_INFO("Alert acknowledged: %s", name);
    return 0;
}
