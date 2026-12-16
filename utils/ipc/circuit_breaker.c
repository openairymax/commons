// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file circuit_breaker.c
 * @brief Circuit-breaker and self-healing framework implementation.
 *
 * Implements the three-state circuit-breaker pattern, supporting automatic
 * fault detection, gradual recovery and failover.
 *
 * 0.1.9 0c (IRON-6 归位 + SSoT 收敛)：实现从
 * daemons/common/src/util/circuit_breaker.c 迁入 commons/utils/ipc，
 * 与权威头 commons/utils/ipc/circuit_breaker.h 同域；日志/内存/
 * 字符串原语统一收敛 commons 层；daemons/common 仅留 re-export 兼容头；
 * atoms/syscall 的 airy_sys_cbrk_* 副本零调用零声明，判定死代码删除；
 * cupolas 版为独立 call-with-timeout/registry 语义（见 cupolas/
 * src/circuit_breaker.h），API 不重叠，保留。
 *
 * 0.1.21 §45.201：按职责拆件，本文件保留默认配置、管理器与实例的
 * 生命周期注册面及查询/枚举出口；请求准入、统计记账、状态迁移与
 * 故障转移迁入 circuit_breaker_state.c，内部共享类型与辅助由
 * circuit_breaker_internal.h 承载，对外 API/ABI 不变。
 *
 * @see circuit_breaker.h
 */

#include "circuit_breaker_internal.h"

AIRY_API cb_config_t cb_create_default_config(void)
{
    cb_config_t config;
    __builtin_memset(&config, 0, sizeof(cb_config_t));
    config.failure_threshold = CB_DEFAULT_FAILURE_THRESHOLD;
    config.success_threshold = CB_DEFAULT_SUCCESS_THRESHOLD;
    config.timeout_ms = CB_DEFAULT_TIMEOUT_MS;
    config.half_open_max_calls = CB_DEFAULT_HALF_OPEN_MAX;
    config.window_size_ms = AIRY_CB_WINDOW_SIZE_MS;
    config.slow_call_duration_ms = AIRY_CB_SLOW_CALL_MS;
    config.slow_call_rate_threshold = AIRY_CB_SLOW_CALL_RATE_PCT;
    config.failure_rate_threshold = AIRY_CB_FAILURE_RATE_PCT;
    config.enable_slow_call_detection = true;
    config.enable_auto_failover = false;
    return config;
}

AIRY_API cb_failover_config_t cb_create_default_failover_config(void)
{
    cb_failover_config_t config;
    __builtin_memset(&config, 0, sizeof(cb_failover_config_t));
    config.strategy = CB_FAILOVER_RETRY;
    config.max_retries = AIRY_DEFAULT_MAX_RETRIES;
    config.retry_delay_ms = AIRY_DEFAULT_RETRY_DELAY_MS;
    config.retry_backoff_factor = AIRY_DEFAULT_BACKOFF_FACTOR;
    return config;
}

AIRY_API cb_manager_t cb_manager_create(void)
{
    cb_manager_internal_t *mgr =
        (cb_manager_internal_t *)AIRY_CALLOC(1, sizeof(cb_manager_internal_t));
    if (!mgr) {
        SVC_LOG_ERROR("cb_manager_create: memory allocation failed");
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    airy_err_t err = airy_mtx_init(&mgr->mutex);
    if (err != AIRY_SUCCESS) {
        SVC_LOG_ERROR("cb_manager_create: mutex init failed err=%d", err);
        AIRY_FREE(mgr);
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    AIRY_LOG_INFO("Circuit breaker manager created");
    return (cb_manager_t)mgr;
}

AIRY_API void cb_manager_destroy(cb_manager_t manager)
{
    if (!manager)
        return;

    cb_manager_internal_t *mgr = (cb_manager_internal_t *)manager;
    cb_internal_t *retired;

    /* 与在途操作串行：先持各 breaker 的锁置销毁位，再销毁互斥锁/释放。
     * manager 销毁是最终静默点，调用方须保证此后不再发起新请求。 */
    airy_mtx_lock(&mgr->mutex);
    for (uint32_t i = 0; i < mgr->breaker_count; i++) {
        cb_internal_t *b = mgr->breakers[i];
        if (!b)
            continue;
        airy_mtx_lock(&b->mutex);
        b->destroying = true;
        airy_mtx_unlock(&b->mutex);
        airy_mtx_destroy(&b->mutex);
        AIRY_FREE(b);
        mgr->breakers[i] = NULL;
    }
    mgr->breaker_count = 0;
    retired = mgr->retired;
    mgr->retired = NULL;
    airy_mtx_unlock(&mgr->mutex);

    while (retired) {
        cb_internal_t *next = retired->retired_next;
        airy_mtx_lock(&retired->mutex);
        retired->destroying = true;
        airy_mtx_unlock(&retired->mutex);
        airy_mtx_destroy(&retired->mutex);
        AIRY_FREE(retired);
        retired = next;
    }

    airy_mtx_destroy(&mgr->mutex);
    AIRY_FREE(mgr);

    AIRY_LOG_INFO("Circuit breaker manager destroyed");
}

AIRY_API circuit_breaker_t cb_create(cb_manager_t manager, const char *name,
                                     const cb_config_t *config)
{
    if (!manager || !name) {
        SVC_LOG_ERROR("cb_create: null parameter manager=%p name=%p", (void *)manager,
                      (void *)name);
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    cb_manager_internal_t *mgr = (cb_manager_internal_t *)manager;

    airy_mtx_lock(&mgr->mutex);

    if (mgr->breaker_count >= CB_MAX_BREAKERS) {
        airy_mtx_unlock(&mgr->mutex);
        SVC_LOG_ERROR("cb_create: max circuit breakers reached count=%u max=%u", mgr->breaker_count,
                      CB_MAX_BREAKERS);
        AIRY_ERROR_NULL(AIRY_ERR_OVERFLOW, "limit exceeded");
    }

    for (uint32_t i = 0; i < mgr->breaker_count; i++) {
        if (strcmp(mgr->breakers[i]->name, name) == 0) {
            airy_mtx_unlock(&mgr->mutex);
            return (circuit_breaker_t)mgr->breakers[i];
        }
    }

    cb_internal_t *cb = (cb_internal_t *)AIRY_CALLOC(1, sizeof(cb_internal_t));
    if (!cb) {
        airy_mtx_unlock(&mgr->mutex);
        SVC_LOG_ERROR("cb_create: memory allocation failed for breaker '%s'", name);
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    safe_strcpy(cb->name, name, CB_MAX_NAME_LEN);

    if (config) {
        __builtin_memcpy(&cb->config, config, sizeof(cb_config_t));
    } else {
        cb->config = cb_create_default_config();
    }

    cb->failover_config = cb_create_default_failover_config();
    cb->state = CB_STATE_CLOSED;
    cb->state_changed_at = airy_time_ms();
    cb->window_start = airy_time_ms();
    cb->manager = mgr;

    airy_err_t err = airy_mtx_init(&cb->mutex);
    if (err != AIRY_SUCCESS) {
        SVC_LOG_ERROR("cb_create: mutex init failed for breaker '%s' err=%d", name, err);
        AIRY_FREE(cb);
        airy_mtx_unlock(&mgr->mutex);
        AIRY_ERROR_NULL(AIRY_ERR_UNKNOWN, "validation failed");
    }

    mgr->breakers[mgr->breaker_count] = cb;
    mgr->breaker_count++;

    airy_mtx_unlock(&mgr->mutex);

    AIRY_LOG_INFO("Circuit breaker '%s' created (failure_threshold=%u, timeout=%ums)", name,
             cb->config.failure_threshold, cb->config.timeout_ms);
    return (circuit_breaker_t)cb;
}

AIRY_API void cb_destroy(circuit_breaker_t breaker)
{
    if (!breaker)
        return;

    cb_internal_t *cb = (cb_internal_t *)breaker;

    if (cb->manager) {
        cb_manager_internal_t *mgr = cb->manager;
        bool removed = false;

        /* 同一把 mgr->mutex 保护「摘链 + 置销毁位 + 挂入 retired」。
         * 不在此处释放对象：并发 cb_allow_request/cb_record_* 可能已经拿到
         * 指针并在等待 cb->mutex，立即销毁互斥锁/释放内存会造成 UAF。
         * retired 对象保活到 cb_manager_destroy（最终静默点）再统一回收。 */
        airy_mtx_lock(&mgr->mutex);
        for (uint32_t i = 0; i < mgr->breaker_count; i++) {
            if (mgr->breakers[i] == cb) {
                for (uint32_t j = i; j < mgr->breaker_count - 1; j++) {
                    mgr->breakers[j] = mgr->breakers[j + 1];
                }
                mgr->breaker_count--;
                mgr->breakers[mgr->breaker_count] = NULL;
                removed = true;
                break;
            }
        }
        airy_mtx_lock(&cb->mutex);
        if (removed && !cb->destroying) {
            cb->destroying = true;
            cb->retired_next = mgr->retired;
            mgr->retired = cb;
        }
        airy_mtx_unlock(&cb->mutex);
        airy_mtx_unlock(&mgr->mutex);
    } else {
        airy_mtx_lock(&cb->mutex);
        cb->destroying = true;
        airy_mtx_unlock(&cb->mutex);
        AIRY_LOG_INFO("Circuit breaker '%s' destroyed", cb->name);
        airy_mtx_destroy(&cb->mutex);
        AIRY_FREE(cb);
        return;
    }

    AIRY_LOG_INFO("Circuit breaker '%s' destroyed", cb->name);
}

AIRY_API airy_err_t cb_register_event_callback(cb_manager_t manager, cb_event_callback_t callback,
                                               void *user_data)
{
    if (!manager || !callback) {
        SVC_LOG_ERROR("cb_register_event_callback: null parameter manager=%p callback=%p",
                      (void *)manager, (void *)(uintptr_t)callback);
        return AIRY_EINVAL;
    }

    cb_manager_internal_t *mgr = (cb_manager_internal_t *)manager;

    airy_mtx_lock(&mgr->mutex);

    if (mgr->callback_count >= CB_MAX_CALLBACKS) {
        airy_mtx_unlock(&mgr->mutex);
        SVC_LOG_ERROR("cb_register_event_callback: max callbacks reached count=%u max=%u",
                      mgr->callback_count, CB_MAX_CALLBACKS);
        return AIRY_ENOMEM;
    }

    mgr->callbacks[mgr->callback_count].callback = callback;
    mgr->callbacks[mgr->callback_count].user_data = user_data;
    mgr->callback_count++;

    airy_mtx_unlock(&mgr->mutex);

    return AIRY_SUCCESS;
}

AIRY_API circuit_breaker_t cb_find(cb_manager_t manager, const char *name)
{
    if (!manager || !name) {
        SVC_LOG_ERROR("cb_find: null parameter manager=%p name=%p", (void *)manager, (void *)name);
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    cb_manager_internal_t *mgr = (cb_manager_internal_t *)manager;

    airy_mtx_lock(&mgr->mutex);

    for (uint32_t i = 0; i < mgr->breaker_count; i++) {
        if (strcmp(mgr->breakers[i]->name, name) == 0) {
            airy_mtx_unlock(&mgr->mutex);
            return (circuit_breaker_t)mgr->breakers[i];
        }
    }

    airy_mtx_unlock(&mgr->mutex);
    SVC_LOG_WARN("cb_find: breaker '%s' not found", name);
    AIRY_ERROR_NULL(AIRY_ERR_UNKNOWN, "operation failed");
}

AIRY_API uint32_t cb_count(cb_manager_t manager)
{
    if (!manager) {
        SVC_LOG_ERROR("cb_count: null manager parameter");
        return 0;
    }
    cb_manager_internal_t *mgr = (cb_manager_internal_t *)manager;
    return mgr->breaker_count;
}

AIRY_API const char *cb_state_to_string(cb_state_t state)
{
    static const char *state_strings[] = {"CLOSED", "OPEN", "HALF_OPEN"};

    if (state < 0 || state > CB_STATE_HALF_OPEN) {
        SVC_LOG_WARN("cb_state_to_string: invalid state=%d", state);
        return "UNKNOWN";
    }
    return state_strings[state];
}
