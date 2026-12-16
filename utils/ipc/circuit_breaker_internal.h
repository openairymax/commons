// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file circuit_breaker_internal.h
 * @brief 熔断器家族内部共享类型、状态迁移与失败记账辅助。
 *
 * 仅由 commons 的 circuit_breaker.c 与 circuit_breaker_state.c 包含；
 * 对外契约仍由 circuit_breaker.h 唯一承载。
 */

#ifndef AIRY_CIRCUIT_BREAKER_INTERNAL_H
#define AIRY_CIRCUIT_BREAKER_INTERNAL_H

#include "circuit_breaker.h"

#include "airy_defaults.h"
#include "error.h"
#include "airy_memory.h"
#include "safe_string_utils.h"
#include "svc_logger.h"

#include <platform.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    cb_event_callback_t callback;
    void *user_data;
} cb_callback_entry_t;

#define CB_MAX_CALLBACKS 8

typedef struct circuit_breaker_s {
    char name[CB_MAX_NAME_LEN];
    cb_config_t config;
    cb_failover_config_t failover_config;
    cb_state_t state;
    cb_stats_t stats;
    uint64_t state_changed_at;
    uint32_t half_open_calls;
    uint64_t window_start;
    uint32_t window_failures;
    uint32_t window_calls;
    bool destroying;
    struct cb_manager_s *manager;
    struct circuit_breaker_s *retired_next; /* 已 cb_destroy、延后到 manager 销毁时回收 */
    airy_mtx_t mutex;
} cb_internal_t;

typedef struct cb_manager_s {
    cb_internal_t *breakers[CB_MAX_BREAKERS];
    cb_internal_t *retired; /* cb_destroy 摘下的对象链表：保活到 manager 销毁 */
    uint32_t breaker_count;
    cb_callback_entry_t callbacks[CB_MAX_CALLBACKS];
    uint32_t callback_count;
    airy_mtx_t mutex;
} cb_manager_internal_t;

static inline void notify_event(cb_manager_internal_t *mgr, const cb_event_t *event)
{
    if (!mgr)
        return;
    for (uint32_t i = 0; i < mgr->callback_count; i++) {
        if (mgr->callbacks[i].callback) {
            mgr->callbacks[i].callback(event, mgr->callbacks[i].user_data);
        }
    }
}

static inline void transition_state(cb_internal_t *cb, cb_manager_internal_t *mgr,
                                    cb_state_t new_state)
{
    cb_state_t old_state = cb->state;
    if (old_state == new_state)
        return;

    cb->state = new_state;
    cb->state_changed_at = airy_time_ms();
    cb->stats.state_transitions++;
    cb->stats.last_state_change_time = cb->state_changed_at;

    if (new_state == CB_STATE_HALF_OPEN) {
        cb->half_open_calls = 0;
        cb->stats.consecutive_successes = 0;
    }

    if (new_state == CB_STATE_CLOSED) {
        cb->stats.consecutive_failures = 0;
        cb->stats.consecutive_successes = 0;
        cb->window_failures = 0;
        cb->window_calls = 0;
        cb->window_start = airy_time_ms();
    }

    cb_event_t event;
    __builtin_memset(&event, 0, sizeof(event));
    event.type = CB_EVENT_STATE_CHANGE;
    safe_strcpy(event.breaker_name, cb->name, CB_MAX_NAME_LEN);
    event.old_state = old_state;
    event.new_state = new_state;
    event.timestamp = cb->state_changed_at;

    char msg[128];
    snprintf(msg, sizeof(msg), "State: %s -> %s", cb_state_to_string(old_state),
             cb_state_to_string(new_state));
    event.message = msg;

    AIRY_LOG_INFO("Circuit breaker '%s': %s", cb->name, msg);
    notify_event(mgr, &event);
}

/* 入口存活性守卫的唯一实现：加锁并校验销毁态。
 * 返回 true 表示已持锁且可继续，调用者在返回前负责解锁；
 * 返回 false 表示已自行解锁，调用者按其返回类型退出。 */
static inline bool cb_lock_alive(cb_internal_t *cb, const char *what)
{
    airy_mtx_lock(&cb->mutex);
    if (cb->destroying) {
        SVC_LOG_WARN("%s: breaker is being destroyed", what);
        airy_mtx_unlock(&cb->mutex);
        return false;
    }
    return true;
}

static inline void check_window_reset(cb_internal_t *cb)
{
    uint64_t now = airy_time_ms();
    if (cb->config.window_size_ms > 0 && (now - cb->window_start) >= cb->config.window_size_ms) {
        cb->window_start = now;
        cb->window_failures = 0;
        cb->window_calls = 0;
    }
}

static inline bool should_trip(cb_internal_t *cb)
{
    if (cb->stats.consecutive_failures >= cb->config.failure_threshold)
        return true;

    if (cb->config.failure_rate_threshold > 0 && cb->window_calls > 0) {
        double rate = (double)cb->window_failures * 100.0 / cb->window_calls;
        if (rate >= cb->config.failure_rate_threshold)
            return true;
    }

    if (cb->config.enable_slow_call_detection && cb->stats.total_calls > 0 &&
        cb->config.slow_call_rate_threshold > 0) {
        if (cb->stats.slow_call_rate >= cb->config.slow_call_rate_threshold)
            return true;
    }

    return false;
}

/* Shared failure/timeout accounting: window bookkeeping, trip evaluation and
 * OPEN transition. Caller must hold cb->mutex and have already bumped the
 * type-specific counters (failed_calls / timeout_calls). */
static inline void note_failure_locked(cb_internal_t *cb, const char *what, int32_t error_code)
{
    cb->stats.last_failure_time = airy_time_ms();
    cb->stats.consecutive_failures++;
    cb->stats.consecutive_successes = 0;

    cb->window_calls++;
    cb->window_failures++;
    check_window_reset(cb);

    if (cb->window_calls > 0) {
        cb->stats.failure_rate = (double)cb->window_failures * 100.0 / cb->window_calls;
    }

    if (cb->state == CB_STATE_CLOSED) {
        if (should_trip(cb)) {
            SVC_LOG_WARN("cb_record_%s: breaker '%s' tripping to OPEN (consecutive_failures=%u, "
                         "failure_rate=%.1f%%, error_code=%d)",
                         what, cb->name, cb->stats.consecutive_failures, cb->stats.failure_rate,
                         error_code);
            transition_state(cb, cb->manager, CB_STATE_OPEN);
        }
    } else if (cb->state == CB_STATE_HALF_OPEN) {
        SVC_LOG_WARN("cb_record_%s: breaker '%s' failed in HALF_OPEN, reopening", what, cb->name);
        transition_state(cb, cb->manager, CB_STATE_OPEN);
    }
}

#endif /* AIRY_CIRCUIT_BREAKER_INTERNAL_H */
