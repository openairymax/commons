/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file types_ext.h
 * @brief AgentRT extension type definitions: observability, IPC and network.
 *
 * 2026-12-16 G24 域拆分自 types.h（659 行拆分）：可观测性类型（指标/跨度/
 * 遥测）、IPC 类型、网络类型与通用辅助宏迁入本头；types.h 保留基础/任务/
 * 记忆/会话/Agent 类型并包含本头，保持单头引入兼容。
 */

#ifndef AIRY_RT_TYPES_EXT_H
#define AIRY_RT_TYPES_EXT_H

#include "../../include/airy_types.h"

#include "airy_abi.h"

AIRY_ABI_BEGIN

/*
 * Part 6: Observability type definitions
 */

/**
 * @defgroup ObservabilityTypes Observability types
 * @brief Data types related to metrics, traces, and logs
 * @{
 */

/**
 * @brief Log level enumeration
 *
 * A-ULP SSoT (S-2 收敛, 2026-08-14): 5 级日志枚举的唯一权威源为
 * [SC] 共享契约头 airymax/log_types.h 的 enum airy_log_level
 * （AIRY_LOG_DEBUG=0 .. AIRY_LOG_FATAL=4）。用户态类型别名由
 * utils/logging/svc_logger.h 提供（typedef log_level_t
 * airy_log_level_t），数值与 [SC] 严格一致，此处不再重复定义。
 */

/**
 * @brief Metric type enumeration
 */
#ifndef AIRY_METRIC_TYPE_T_DEFINED
#define AIRY_METRIC_TYPE_T_DEFINED
typedef enum {
    AIRY_METRIC_COUNTER_E = 0,
    AIRY_METRIC_GAUGE_E = 1,
    AIRY_METRIC_HISTOGRAM_E = 2,
    AIRY_METRIC_SUMMARY_E = 3
} airy_metric_type_t;
#endif

/**
 * @brief Span type enumeration
 */
typedef enum {
    AIRY_SPAN_INTERNAL = 0,
    AIRY_SPAN_CLIENT = 1,
    AIRY_SPAN_SERVER = 2,
    AIRY_SPAN_PRODUCER = 3,
    AIRY_SPAN_CONSUMER = 4
} airy_span_kind_t;

/**
 * @brief Span state enumeration
 */
typedef enum { AIRY_SPAN_UNSET = 0, AIRY_SPAN_OK = 1, AIRY_SPAN_ERROR = 2 } airy_span_status_t;

/**
 * @brief Metric data structure
 */
typedef struct {
    char *name;
    airy_metric_type_t type;
    char *description;
    char *unit;
    double value;
    char **labels;
    size_t label_count;
    airy_timestamp_t timestamp;
} airy_metric_t;

/**
 * @brief Span data structure
 */
typedef struct {
    char *trace_id;
    char *span_id; /**< Span ID */
    char *parent_span_id;
    char *name;
    airy_span_kind_t kind;
    airy_timestamp_t start_time;
    airy_timestamp_t end_time;
    airy_span_status_t status;
    char *status_message;
    char **attributes;
    size_t attribute_count;
    char *events;
} airy_span_t;

/**
 * @brief Telemetry data structure
 */
typedef struct {
    airy_metric_t *metrics;
    size_t metric_count;
    airy_span_t *spans;
    size_t span_count;
    char *logs;
} airy_telemetry_t;

/** @} */ /* end of ObservabilityTypes */
/*
 * Part 7: IPC type definitions
 */

/**
 * @defgroup IPCTypes IPC types
 * @brief Data types related to inter-process communication
 * @{
 */

/**
 * @brief IPC channel type enumeration
 */
typedef enum {
    AIRY_IPC_PIPE = 0,
    AIRY_IPC_SOCKET = 1, /**< Unix Socket / Named Pipe */
    AIRY_IPC_SHM = 2,
    AIRY_IPC_MQ = 3,
    AIRY_IPC_RPC = 4
} airy_ipc_type_t;

/**
 * @brief IPC message flags
 */
typedef enum {
    AIRY_IPC_FLAG_NONE = 0,
    AIRY_IPC_FLAG_NONBLOCK = 1,
    AIRY_IPC_FLAG_PRIORITY = 2,
    AIRY_IPC_FLAG_BROADCAST = 4
} airy_ipc_flag_t;


/**
 * @brief IPC channel handle type
 * @note Kernel-level IPC channel type; full definition in
 *       corekern/include/kern_ipc.h. Application layers should use
 *       ipc_channel_t from commons/utils/ipc/ipc_common.h
 */

/**
 * @brief IPC channel configuration
 */
typedef struct {
    airy_ipc_type_t type;
    const char *name;
    uint32_t buffer_size;
    uint32_t max_message_size;
    uint32_t timeout_ms;
    bool nonblocking;
} airy_ipc_config_t;

/** @} */ /* end of IPCTypes */
/*
 * Part 8: Network type definitions
 */

/**
 * @defgroup NetworkTypes Network types
 * @brief Data types related to network communication
 * @{
 */

/**
 * @brief Protocol type enumeration
 */
typedef enum {
    AIRY_PROTO_TCP = 0,
    AIRY_PROTO_UDP = 1,
    AIRY_PROTO_HTTP = 2,
    AIRY_PROTO_HTTPS = 3,
    AIRY_PROTO_WS = 4,
    AIRY_PROTO_WSS = 5
} airy_protocol_t;

/**
 * @brief Connection state enumeration
 */
typedef enum {
    AIRY_CONN_DISCONNECTED = 0,
    AIRY_CONN_CONNECTING = 1,
    AIRY_CONN_CONNECTED = 2,
    AIRY_CONN_CLOSING = 3,
    AIRY_CONN_ERROR = 4
} airy_conn_state_t;

/**
 * @brief Socket handle type
 * Defined in platform.h
 */
/* typedef struct airy_socket* airy_sock_t; */

/**
 * @brief Connection endpoint structure
 */
typedef struct {
    char *host;
    uint16_t port;
    airy_protocol_t protocol;
    char *path;
} airy_endpoint_t;

/**
 * @brief Connection configuration structure
 */
typedef struct {
    airy_endpoint_t remote;
    uint32_t timeout_ms;
    uint32_t read_timeout_ms;
    uint32_t write_timeout_ms;
    uint32_t max_retries;
    uint32_t retry_delay_ms;
    bool keepalive;
    bool verify_ssl;
    char *ssl_cert_path;
    char *ssl_key_path;
} airy_conn_config_t;

/**
 * @brief HTTP request structure
 */
typedef struct {
    const char *method;
    const char *path;
    const char **headers;
    size_t header_count;
    const void *body;
    size_t body_len;
    uint32_t timeout_ms;
} airy_http_request_t;

/**
 * @brief HTTP response structure
 */
typedef struct {
    int status_code;
    char **headers;
    size_t header_count;
    void *body;
    size_t body_len;
    airy_err_t error;
} airy_http_response_t;

/** @} */ /* end of NetworkTypes */
/*
 * Part 9: Helper macro definitions
 */

/**
 * @defgroup HelperMacros Helper macros
 * @brief Common helper macro definitions
 * @{
 */

/**
 * @brief Array element count
 */
#define AIRY_ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))

/**
 * @brief Minimum-value macro
 */
#define AIRY_MIN(a, b) ((a) < (b) ? (a) : (b))

/**
 * @brief Maximum-value macro
 */
#define AIRY_MAX(a, b) ((a) > (b) ? (a) : (b))

/**
 * @brief Alignment macro
 */
#define AIRY_ALIGN_UP(x, align) (((x) + (align) - 1) & ~((align) - 1))

/**
 * @brief Stringification macros
 */
#define AIRY_STRINGIFY(x) #x
#define AIRY_TOSTRING(x) AIRY_STRINGIFY(x)

/**
 * @brief Concatenation macros
 */
#define AIRY_CONCAT(a, b) a##b
#define AIRY_CONCAT3(a, b, c) a##b##c

/**
 * @brief Time conversion macros
 */
#define AIRY_MS_TO_NS(ms) ((uint64_t)(ms) * 1000000ULL)
#define AIRY_SEC_TO_MS(s) ((uint64_t)(s) * 1000ULL)
#define AIRY_SEC_TO_NS(s) ((uint64_t)(s) * 1000000000ULL)

/** @} */ /* end of HelperMacros */
AIRY_ABI_END

#endif /* AIRY_RT_TYPES_EXT_H */
