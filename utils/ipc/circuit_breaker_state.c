// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file circuit_breaker_state.c
 * @brief 熔断器请求准入、统计记账、状态迁移与故障转移执行。
 *
 * 0.1.21 §45.201：自 circuit_breaker.c 按职责拆出，与默认配置、管理器
 * 与实例注册面分离；共享类型与记账辅助来自 circuit_breaker_internal.h，
 * 对外 API/ABI 与行为逐行等价。
 *
 * @see circuit_breaker.h
 */

#include "circuit_breaker_internal.h"

AIRY_API bool cb_allow_request(circuit_breaker_t breaker)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_allow_request: null breaker parameter");
        return false;
    }

    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_allow_request"))
        return false;

    switch (cb->state) {
    case CB_STATE_CLOSED:
        airy_mtx_unlock(&cb->mutex);
        return true;

    case CB_STATE_OPEN: {
        uint64_t now = airy_time_ms();
        if (now - cb->state_changed_at >= cb->config.timeout_ms) {
            transition_state(cb, cb->manager, CB_STATE_HALF_OPEN);
            airy_mtx_unlock(&cb->mutex);
            return true;
        }
        cb->stats.rejected_calls++;
        airy_mtx_unlock(&cb->mutex);
        return false;
    }

    case CB_STATE_HALF_OPEN:
        if (cb->half_open_calls < cb->config.half_open_max_calls) {
            cb->half_open_calls++;
            airy_mtx_unlock(&cb->mutex);
            return true;
        }
        cb->stats.rejected_calls++;
        airy_mtx_unlock(&cb->mutex);
        return false;

    default:
        airy_mtx_unlock(&cb->mutex);
        return false;
    }
}

AIRY_API void cb_record_success(circuit_breaker_t breaker, uint32_t duration_ms)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_record_success: null breaker parameter");
        return;
    }

    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_record_success"))
        return;

    cb->stats.total_calls++;
    cb->stats.successful_calls++;
    cb->stats.last_success_time = airy_time_ms();
    cb->stats.consecutive_failures = 0;
    cb->stats.consecutive_successes++;

    cb->window_calls++;
    check_window_reset(cb);

    if (cb->config.enable_slow_call_detection && duration_ms > cb->config.slow_call_duration_ms) {
        cb->stats.slow_calls++;
        if (cb->stats.total_calls > 0) {
            cb->stats.slow_call_rate = (double)cb->stats.slow_calls * 100.0 / cb->stats.total_calls;
        }
    }

    if (cb->state == CB_STATE_HALF_OPEN) {
        if (cb->stats.consecutive_successes >= cb->config.success_threshold) {
            transition_state(cb, cb->manager, CB_STATE_CLOSED);
        }
    }

    airy_mtx_unlock(&cb->mutex);
}

AIRY_API void cb_record_failure(circuit_breaker_t breaker, int32_t error_code)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_record_failure: null breaker parameter");
        return;
    }

    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_record_failure"))
        return;

    cb->stats.total_calls++;
    cb->stats.failed_calls++;
    note_failure_locked(cb, "failure", error_code);

    airy_mtx_unlock(&cb->mutex);

    AIRY_LOG_DEBUG("Circuit breaker '%s': failure recorded (error=%d, consecutive=%u)", cb->name,
              error_code, cb->stats.consecutive_failures);
}

AIRY_API void cb_record_timeout(circuit_breaker_t breaker)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_record_timeout: null breaker parameter");
        return;
    }

    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_record_timeout"))
        return;

    cb->stats.total_calls++;
    cb->stats.timeout_calls++;
    cb->stats.failed_calls++;
    note_failure_locked(cb, "timeout", 0);

    airy_mtx_unlock(&cb->mutex);

    AIRY_LOG_DEBUG("Circuit breaker '%s': timeout recorded", cb->name);
}

AIRY_API cb_state_t cb_get_state(circuit_breaker_t breaker)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_get_state: null breaker parameter");
        return CB_STATE_OPEN;
    }
    cb_internal_t *cb = (cb_internal_t *)breaker;
    return cb->state;
}

AIRY_API const char *cb_get_name(circuit_breaker_t breaker)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_get_name: null breaker parameter");
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }
    cb_internal_t *cb = (cb_internal_t *)breaker;
    return cb->name;
}

AIRY_API airy_err_t cb_get_stats(circuit_breaker_t breaker, cb_stats_t *stats)
{
    if (!breaker || !stats) {
        SVC_LOG_ERROR("cb_get_stats: null parameter breaker=%p stats=%p", (void *)breaker,
                      (void *)stats);
        return AIRY_EINVAL;
    }

    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_get_stats"))
        return AIRY_EINVAL;
    __builtin_memcpy(stats, &cb->stats, sizeof(cb_stats_t));
    airy_mtx_unlock(&cb->mutex);

    return AIRY_SUCCESS;
}

AIRY_API void cb_reset(circuit_breaker_t breaker)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_reset: null breaker parameter");
        return;
    }

    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_reset"))
        return;

    cb_state_t old = cb->state;
    cb->state = CB_STATE_CLOSED;
    cb->state_changed_at = airy_time_ms();
    cb->stats.consecutive_failures = 0;
    cb->stats.consecutive_successes = 0;
    cb->window_failures = 0;
    cb->window_calls = 0;
    cb->window_start = airy_time_ms();
    cb->half_open_calls = 0;

    if (old != CB_STATE_CLOSED) {
        cb->stats.state_transitions++;
        cb->stats.last_state_change_time = cb->state_changed_at;
    }

    airy_mtx_unlock(&cb->mutex);

    AIRY_LOG_INFO("Circuit breaker '%s' reset to CLOSED", cb->name);
}

AIRY_API void cb_force_open(circuit_breaker_t breaker)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_force_open: null breaker parameter");
        return;
    }
    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_force_open"))
        return;
    transition_state(cb, cb->manager, CB_STATE_OPEN);
    airy_mtx_unlock(&cb->mutex);
}

AIRY_API void cb_force_close(circuit_breaker_t breaker)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_force_close: null breaker parameter");
        return;
    }
    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_force_close"))
        return;
    transition_state(cb, cb->manager, CB_STATE_CLOSED);
    airy_mtx_unlock(&cb->mutex);
}

AIRY_API airy_err_t cb_set_failover_config(circuit_breaker_t breaker,
                                           const cb_failover_config_t *config)
{
    if (!breaker || !config) {
        SVC_LOG_ERROR("cb_set_failover_config: null parameter breaker=%p config=%p",
                      (void *)breaker, (void *)config);
        return AIRY_EINVAL;
    }

    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_set_failover_config"))
        return AIRY_EINVAL;
    __builtin_memcpy(&cb->failover_config, config, sizeof(cb_failover_config_t));
    airy_mtx_unlock(&cb->mutex);

    AIRY_LOG_INFO("Circuit breaker '%s': failover config updated (strategy=%d)", cb->name,
             config->strategy);
    return AIRY_SUCCESS;
}

AIRY_API airy_err_t cb_execute_failover(circuit_breaker_t breaker, int32_t original_error,
                                        char *fallback_result, size_t result_size)
{
    if (!breaker) {
        SVC_LOG_ERROR("cb_execute_failover: null breaker parameter");
        return AIRY_EINVAL;
    }

    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (!cb_lock_alive(cb, "cb_execute_failover"))
        return AIRY_EINVAL;

    cb_failover_config_t *fc = &cb->failover_config;
    airy_err_t err = AIRY_ERR_UNKNOWN;

    switch (fc->strategy) {
    case CB_FAILOVER_RETRY:
        snprintf(fallback_result, result_size,
                 "{\"failover\":\"retry\",\"service\":\"%s\",\"retries\":%u,\"delay_ms\":%u}",
                 cb->name, fc->max_retries, fc->retry_delay_ms);
        err = AIRY_SUCCESS;
        break;

    case CB_FAILOVER_FALLBACK:
        snprintf(fallback_result, result_size,
                 "{\"failover\":\"fallback\",\"service\":\"%s\",\"fallback\":\"%s\"}", cb->name,
                 fc->fallback_service);
        err = AIRY_SUCCESS;
        break;

    case CB_FAILOVER_REDIRECT:
        snprintf(fallback_result, result_size,
                 "{\"failover\":\"redirect\",\"service\":\"%s\",\"target\":\"%s\"}", cb->name,
                 fc->fallback_service);
        err = AIRY_SUCCESS;
        break;

    case CB_FAILOVER_CACHE:
        snprintf(fallback_result, result_size,
                 "{\"failover\":\"cache\",\"service\":\"%s\",\"error\":%d}", cb->name,
                 original_error);
        err = AIRY_SUCCESS;
        break;

    default:
        SVC_LOG_WARN("cb_execute_failover: unknown failover strategy=%d for breaker '%s'",
                     fc->strategy, cb->name);
        snprintf(fallback_result, result_size,
                 "{\"failover\":\"none\",\"service\":\"%s\",\"error\":%d}", cb->name,
                 original_error);
        break;
    }

    airy_mtx_unlock(&cb->mutex);

    AIRY_LOG_INFO("Circuit breaker '%s': failover executed (strategy=%d, error=%d)", cb->name,
             fc->strategy, original_error);
    return err;
}
