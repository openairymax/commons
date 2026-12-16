// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file alert_manager_eval.c
 * @brief 告警规则评估域（0.1.21 §45.195 自 alert_manager.c 拆出）。
 *
 * 承载条件/趋势判定与指标记账、规则评估、全量评估
 * （am_evaluate/am_record_metric/am_evaluate_all）。规则与指标状态仍在
 * 主文件的 g_am 内，本域经内部契约头访问；行为与拆件前逐行等价。
 */

#include "alert_manager_int.h"

#include "safe_string_utils.h"
#include "svc_logger.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "error.h"

static bool evaluate_condition(double value, am_comparison_t op, double threshold)
{
    switch (op) {
    case AM_OP_GT:
        return value > threshold;
    case AM_OP_GTE:
        return value >= threshold;
    case AM_OP_LT:
        return value < threshold;
    case AM_OP_LTE:
        return value <= threshold;
    case AM_OP_EQ:
        return value == threshold;
    case AM_OP_NEQ:
        return value != threshold;
    default:
        return false;
    }
}

static bool evaluate_trend(const char *metric_name, am_comparison_t op, double threshold)
{
    for (uint32_t i = 0; i < g_am.metric_count; i++) {
        if (strcmp(g_am.metric_history[i].name, metric_name) != 0)
            continue;
        if (g_am.metric_history[i].count < 2)
            return false;

        uint32_t n = g_am.metric_history[i].count;

        double first_half_sum = 0.0, second_half_sum = 0.0;
        uint32_t half = n / 2;
        for (uint32_t j = 0; j < half; j++) {
            uint32_t idx = (g_am.metric_history[i].head + j) % 8;
            first_half_sum += g_am.metric_history[i].values[idx];
        }
        for (uint32_t j = half; j < n; j++) {
            uint32_t idx = (g_am.metric_history[i].head + j) % 8;
            second_half_sum += g_am.metric_history[i].values[idx];
        }
        double first_avg = half > 0 ? first_half_sum / half : 0.0;
        double second_avg = (n - half) > 0 ? second_half_sum / (n - half) : 0.0;
        double trend_delta = second_avg - first_avg;

        return evaluate_condition(trend_delta, op, threshold);
    }
    return false;
}

static bool am_rule_match(const am_rule_t *rule, const char *metric_name, uint64_t now)
{
    if (!rule->enabled)
        return false;

    if (strcmp(rule->metric_name, metric_name) != 0)
        return false;

    if (rule->last_triggered > 0 &&
        (now - rule->last_triggered) < (uint64_t)rule->cooldown_seconds * 1000)
        return false;

    return true;
}

AIRY_API int am_evaluate(const char *metric_name, double value)
{
    if (!metric_name)
        return 0;
    if (!g_am.initialized)
        am_init(NULL);

    airy_mtx_lock(&g_am.mutex);

    int triggered = 0;
    uint64_t now = airy_time_ms();

    for (uint32_t i = 0; i < g_am.rule_count; i++) {
        am_rule_t *rule = &g_am.rules[i];
        if (!am_rule_match(rule, metric_name, now))
            continue;

        bool condition_met = false;
        switch (rule->type) {
        case AM_RULE_THRESHOLD:
            condition_met = evaluate_condition(value, rule->comparison, rule->threshold);
            break;
        case AM_RULE_TREND:
            condition_met = evaluate_trend(metric_name, rule->comparison, rule->threshold);
            break;
        default:
            condition_met = evaluate_condition(value, rule->comparison, rule->threshold);
            break;
        }

        if (condition_met) {
            rule->last_triggered = now;
            triggered++;

            char message[AM_MAX_MESSAGE_LEN];
            snprintf(message, sizeof(message), "Metric %s value %.2f %s threshold %.2f",
                     metric_name, value,
                     rule->comparison == AM_OP_GT  ? ">" :
                     rule->comparison == AM_OP_GTE ? ">=" :
                     rule->comparison == AM_OP_LT  ? "<" :
                     rule->comparison == AM_OP_LTE ? "<=" :
                     rule->comparison == AM_OP_EQ  ? "==" :
                                                     "!=",
                     rule->threshold);

            am_alert_t *existing = find_active_alert(rule->name);
            if (existing) {
                existing->trigger_count++;
                existing->last_notified = now;
            } else {
                airy_mtx_unlock(&g_am.mutex);
                am_fire(rule->name, rule->level, message, "rule_engine", metric_name);
                airy_mtx_lock(&g_am.mutex);
            }
        }
    }

    airy_mtx_unlock(&g_am.mutex);
    return triggered;
}

AIRY_API int am_record_metric(const char *metric_name, double value)
{
    if (!metric_name)
        return AIRY_ERR_INVALID_PARAM;
    if (!g_am.initialized)
        am_init(NULL);

    airy_mtx_lock(&g_am.mutex);

    for (uint32_t i = 0; i < g_am.metric_count; i++) {
        if (strcmp(g_am.latest_metrics[i].name, metric_name) == 0) {
            g_am.latest_metrics[i].value = value;
            uint32_t tail = (g_am.metric_history[i].head + g_am.metric_history[i].count) % 8;
            g_am.metric_history[i].values[tail] = value;
            if (g_am.metric_history[i].count < 8)
                g_am.metric_history[i].count++;
            else
                g_am.metric_history[i].head = (g_am.metric_history[i].head + 1) % 8;
            airy_mtx_unlock(&g_am.mutex);
            /* 指标更新即触发一次规则评估，避免评估函数无人调用。 */
            am_evaluate(metric_name, value);
            return 0;
        }
    }

    if (g_am.metric_count < AM_MAX_RULES) {
        AIRY_STRNCPY_TERM(g_am.latest_metrics[g_am.metric_count].name, metric_name,
                          sizeof(g_am.latest_metrics[g_am.metric_count].name));
        g_am.latest_metrics[g_am.metric_count].value = value;

        AIRY_STRNCPY_TERM(g_am.metric_history[g_am.metric_count].name, metric_name,
                          sizeof(g_am.metric_history[g_am.metric_count].name));
        g_am.metric_history[g_am.metric_count].values[0] = value;
        g_am.metric_history[g_am.metric_count].count = 1;
        g_am.metric_history[g_am.metric_count].head = 0;
        g_am.metric_count++;
    }

    airy_mtx_unlock(&g_am.mutex);
    am_evaluate(metric_name, value);
    return 0;
}

static double am_get_latest_metric_value(const char *metric_name)
{
    for (uint32_t i = 0; i < g_am.metric_count; i++) {
        if (strcmp(g_am.latest_metrics[i].name, metric_name) == 0) {
            return g_am.latest_metrics[i].value;
        }
    }
    return 0.0;
}

AIRY_API int am_evaluate_all(void)
{
    if (!g_am.initialized)
        am_init(NULL);

    airy_mtx_lock(&g_am.mutex);

    int total_triggered = 0;
    uint64_t now = airy_time_ms();

    for (uint32_t i = 0; i < g_am.rule_count; i++) {
        am_rule_t *rule = &g_am.rules[i];
        if (!rule->enabled)
            continue;

        if (rule->last_triggered > 0 &&
            (now - rule->last_triggered) < (uint64_t)rule->cooldown_seconds * 1000)
            continue;

        if (rule->metric_name[0] != '\0') {
            double value = am_get_latest_metric_value(rule->metric_name);
            airy_mtx_unlock(&g_am.mutex);
            int result = am_evaluate(rule->metric_name, value);
            airy_mtx_lock(&g_am.mutex);
            if (result > 0)
                total_triggered += result;
        }
    }

    airy_mtx_unlock(&g_am.mutex);
    return total_triggered;
}
