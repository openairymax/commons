/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/*
 *
 * @file types.h
 * @brief AgentRT unified type definitions: core basic types.
 *
 * @details
 * This file defines all core data types used across the AgentRT system.
 * Follows the ARCHITECTURAL_PRINCIPLES.md design principles:
 * - K-2 interface contracts: every type has clear semantics and ownership
 *   rules
 * - E-5 semantic naming: type names precisely express their purpose
 *
 * Type categories:
 * 1. Basic types: error codes, state enums, result types
 * 2. Task types: task state, priority, results
 * 3. Memory types: memory layers, storage structures
 * 4. Session types: session state, context
 * 5. Agent types: agent contract, capability definitions
 * 6. Observability types: metrics, traces, logs
 *
 * @note Thread safety: the types defined here are value types or immutable
 *       types; thread-safe
 * @see ARCHITECTURAL_PRINCIPLES.md K-2 interface contract principle
 * @see syscall_api_contract.md syscall API contract
 * @see agent_contract.md agent contract specification
 */

#ifndef AIRY_RT_TYPES_H
#define AIRY_RT_TYPES_H

#include "../../include/airy_types.h"

#include "airy_abi.h"

AIRY_ABI_BEGIN

/*
 * Part 1: Basic type definitions
 */

/**
 * @defgroup BasicTypes Basic types
 * @brief Basic data types used system-wide
 * @{
 */

/**
 * @brief Error code type
 * @details S-1 收敛 (2026-08-14): airy_err_t 唯一权威为 [SC] airymax/error.h
 *          （typedef __s32 airy_err_t，经 airy_types.h 引入），此处不再重复定义。
 *          A-UEF 语义：宏为正幅值，函数返回 -AIRY_E* 产生负值错误。
 */
#define AIRY_SUCCESS 0

/**
 * @brief Generic error code definitions
 *
 * S-1 收敛 (2026-08-14): AIRY_E* 错误码不再本地定义（原 #ifndef 守卫版本
 * 依赖 airy_types.h 的 POSIX 负值优先，且值域与 [SC] 正幅值空间不一致）。
 * 唯一权威为 [SC] airymax/error.h（正幅值 10 子空间 + AIRY_FAULT_* Fault 码，
 * 返回 -AIRY_E*），经 airy_types.h 引入。用户态扩展码 AIRY_ERR_* 权威源为
 * commons/utils/error/error_codes.h。
 */

/**
 * @brief Timestamp type (nanoseconds)
 * @details Unix timestamp with nanosecond precision
 */
typedef uint64_t airy_timestamp_t;

/**
 * @brief Millisecond time type
 */
typedef uint64_t airy_millis_t;

/**
 * @brief Unique identifier type
 * @details Used for task_id, session_id, agent_id, etc.
 */
typedef char airy_uuid_t[37];

/**
 * @brief Priority enumeration
 */
typedef enum {
    AIRY_PRIORITY_LOW = 0,
    AIRY_PRIORITY_NORMAL = 1,
    AIRY_PRIORITY_HIGH = 2,
    AIRY_PRIORITY_CRITICAL = 3
} airy_priority_t;

/**
 * @brief Generic result type
 * @details Used to return operation results and error information
 */
typedef struct {
    airy_err_t code;
    const char *message;
    const char *detail;
} airy_result_t;

/** @} */ /* end of BasicTypes */
/*
 * Part 2: Task type definitions
 */

/**
 * @defgroup TaskTypes Task types
 * @brief Data types related to task management
 * @{
 */

/**
 * @brief Task state enumeration
 * @details Defines the task lifecycle states
 */
#ifndef AIRY_TASK_STATUS_T_DEFINED
#define AIRY_TASK_STATUS_T_DEFINED
typedef enum {
    AIRY_TASK_PENDING = 0,
    AIRY_TASK_RUNNING = 1,
    AIRY_TASK_SUCCEEDED = 2,
    AIRY_TASK_FAILED = 3,
    AIRY_TASK_CANCELLED = 4,
    AIRY_TASK_TIMEOUT = 5,
    AIRY_TASK_RETRYING = 6
} airy_task_status_t;


#define TASK_STATUS_PENDING AIRY_TASK_PENDING
#define TASK_STATUS_RUNNING AIRY_TASK_RUNNING
#define TASK_STATUS_SUCCEEDED AIRY_TASK_SUCCEEDED
#define TASK_STATUS_FAILED AIRY_TASK_FAILED
#define TASK_STATUS_CANCELLED AIRY_TASK_CANCELLED
#define TASK_STATUS_TIMEOUT AIRY_TASK_TIMEOUT
#define TASK_STATUS_RETRYING AIRY_TASK_RETRYING
#endif

/**
 * @brief Task type enumeration
 */
typedef enum {
    AIRY_TASKTYPE_ONESHOT = 0,
    AIRY_TASKTYPE_RECURRING = 1,
    AIRY_TASKTYPE_CONDITIONAL = 2
} airy_task_type_t;

/**
 * @brief Task handle type
 * @details Used to reference task instances
 */
#ifndef AIRY_TASK_T_DEFINED
#define AIRY_TASK_T_DEFINED
typedef struct airy_task airy_task_t;
#endif

/**
 * @brief Task configuration structure
 */
typedef struct {
    const char *input;
    size_t input_len;
    uint32_t timeout_ms;
    airy_priority_t priority;
    airy_task_type_t type;
    const char *agent_id;
    const char *session_id;
    const char *parent_task_id;
} airy_task_config_t;

/**
 * @brief Task result structure
 */
typedef struct {
    char *task_id;
    airy_task_status_t status;
    char *output;
    size_t output_len;
    airy_timestamp_t start_time;
    airy_timestamp_t end_time;
    uint32_t tokens_used;
    double cost_usd;
    airy_err_t error_code;
    char *error_message;
} airy_task_result_t;

/** @} */ /* end of TaskTypes */
/*
 * Part 3: Memory type definitions
 */

/**
 * @defgroup MemoryTypes Memory types
 * @brief Data types related to memory management
 * @{
 */

/**
 * @brief Memory type enumeration
 *
 * 记忆分层词汇（L1 原始/L2 特征/L3 结构/L4 模式）的唯一权威在
 * atoms/memory/provider.h 的 airy_memory_capabilities_t，本头文件
 * 不再定义第二套分层命名。
 */
#ifndef AIRY_MEMORY_TYPE_T_DEFINED
#define AIRY_MEMORY_TYPE_T_DEFINED
typedef enum {
    AIRY_MEMTYPE_TEXT = 0,
    AIRY_MEMTYPE_EMBEDDING = 1,
    AIRY_MEMTYPE_STRUCTURED = 2,
    AIRY_MEMTYPE_BINARY = 3
} airy_memory_type_t;
#endif

/**
 * @brief Memory handle type - forward declaration (defined in
 *        provider.h)
 */
struct airy_memory;
typedef struct airy_memory airy_memory_t;

/** @} */ /* end of MemoryTypes */
/*
 * Part 4: Session type definitions
 */

/**
 * @defgroup SessionTypes Session types
 * @brief Data types related to session management
 * @{
 */

/**
 * @brief Session state enumeration
 */
typedef enum {
    AIRY_SESSION_ACTIVE = 0,
    AIRY_SESSION_IDLE = 1,
    AIRY_SESSION_CLOSED = 2,
    AIRY_SESSION_EXPIRED = 3
} airy_session_status_t;

/**
 * @brief Session handle type
 */
typedef struct airy_session *airy_session_t;

/**
 * @brief Session configuration structure
 */
typedef struct {
    const char *user_id;
    const char *project_id;
    const char *context;
    uint32_t ttl_seconds;
    airy_priority_t priority;
} airy_session_config_t;

/**
 * @brief Session information structure
 */
typedef struct {
    char *session_id;
    airy_session_status_t status;
    char *user_id;
    char *project_id;
    airy_timestamp_t created_at;
    airy_timestamp_t last_active;
    uint32_t ttl_seconds; /**< TTL */
    uint32_t task_count;
    uint32_t memory_count;
    uint64_t tokens_used;
    double cost_usd;
} airy_session_info_t;

/**
 * @brief Execution context structure
 * @details Carries context information along the request chain
 */
typedef struct {
    char *agent_id; /**< Agent ID */
    char *session_id;
    char *trace_id;
    char *parent_span_id;
    airy_timestamp_t timestamp;
    airy_priority_t priority;
    char *user_id;
    char *project_id;
    void *user_data;
} airy_context_t;

/** @} */ /* end of SessionTypes */
/*
 * Part 5: Agent type definitions
 */

/**
 * @defgroup AgentTypes Agent types
 * @brief Data types related to agent contracts and capabilities
 * @{
 */

/**
 * @brief Agent maintenance level enumeration
 */
typedef enum {
    AIRY_AGENT_COMMUNITY = 0,
    AIRY_AGENT_VERIFIED = 1,
    AIRY_AGENT_OFFICIAL = 2
} airy_agent_level_t;

#ifndef AIRY_CAPABILITY_T_DEFINED
#define AIRY_CAPABILITY_T_DEFINED
/**
 * @brief Agent capability structure
 */
typedef struct {
    char *name;
    char *description;
    char *input_schema;
    char *output_schema;
    uint32_t estimated_tokens;
    uint32_t avg_duration_ms;
    float success_rate;
} airy_capability_t;
#endif

/**
 * @brief Agent cost overview
 */
typedef struct {
    uint32_t token_per_task_avg;
    double api_cost_per_task;
    airy_agent_level_t level;
} airy_cost_profile_t;

/**
 * @brief Agent trust metrics
 */
typedef struct {
    uint32_t install_count;
    float rating;
    bool verified_provider;
    char *last_audit;
} airy_trust_metrics_t;

/**
 * @brief Agent contract structure
 * @details Complete agent metadata definition
 */
typedef struct {
    char *schema_version;
    char *agent_id; /**< Agent ID */
    char *agent_name;
    char *version;
    char *role;
    char *description;
    airy_capability_t *capabilities;
    size_t capability_count;
    char **required_permissions;
    size_t permission_count;
    airy_cost_profile_t cost;
    airy_trust_metrics_t trust;
    char *extensions;
} airy_agent_contract_t;

/** @} */ /* end of AgentTypes */

#include "types_ext.h"

AIRY_ABI_END

#endif /* AIRY_RT_TYPES_H */
