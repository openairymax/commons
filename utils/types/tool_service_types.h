/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/*
 *
 * tool_service_types.h - Canonical tool service boundary Type Definitions
 *
 * Single source of truth for the tool metadata/execution contract that
 * crosses the atoms <-> tool_d boundary. atoms/coreloopthree builds the
 * execution request and interprets the result; daemons/tool_d implements
 * the service. Both sides MUST include this file instead of defining the
 * types locally (atoms must not include an upper-layer header
 * directly).
 *
 * Only the boundary-crossing subset lives here. The service lifecycle
 * entry points (tool_service_create/destroy/register/get/list/stats and
 * the interactive-approval entry points) stay in
 * daemons/tool_d/include/tool_service.h, which includes this header.
 */

#ifndef AIRY_RT_TOOL_SERVICE_TYPES_H
#define AIRY_RT_TOOL_SERVICE_TYPES_H

#include <stddef.h>
#include <stdint.h>

#include "../../include/airy_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tool_service tool_service_t;

/* O-1：取消令牌不透明前向声明（真正定义在 utils/sync/cancel_token.h）。 */
struct airy_cancel_token;

/**
 * @brief Tool access type (improvement 1 P1d: parallel-tool concurrency gating).
 *
 * READ tools are read-only with no side effects -> concurrency gate read
 * lock (multiple tools run in parallel); WRITE tools have side effects ->
 * concurrency gate write lock (mutually exclusive, serial execution).
 * The first enum entry is WRITE (=0), so zero-initialized defaults to
 * mutually-exclusive serial execution (safe default).
 */
typedef enum {
    TOOL_ACCESS_WRITE = 0,
    TOOL_ACCESS_READ = 1,
} tool_access_t;

/** @brief Tool parameter definition (JSON Schema-format string). */
typedef struct {
    const char *name;
    const char *schema;
    int required; /* Whether required (0=optional, 1=required). Consistent
                   * with the gateway tool schema's required array (SSoT):
                   * fs_list.path is optional (omitted -> list the current
                   * dir), fs_read/fs_write/shell_run are required. */
} tool_param_t;

/** @brief Tool metadata. */
typedef struct {
    char *id;
    char *name;
    char *description;
    char *executable;
    tool_param_t *params;
    size_t param_count;
    int timeout_sec;
    int cacheable;
    tool_access_t access;
    char *permission_rule;
} tool_metadata_t;

/** @brief Tool-execution request. */
typedef struct {
    const char *tool_id;
    const char *params_json;
    int stream;
    /* 授权主体：ACL 与审批门按此判定，缺位时由 tool_d 回落 "tool_d"。
     * 只有明确的代理身份（如 coding_v1）才应填入；运行实例号不得充当主体。 */
    const char *agent_id;
    /* 审计主体（V-05）：作业台账的 agent 位，通常是会话/运行实例号。与
     * 授权主体分离——把实例号当主体会因 ACL 无对应条目而 fail-closed。
     * 缺位时审计回落 agent_id（再缺位回落 "tool_d"）。 */
    const char *audit_id;
    void *user_data;
    /* C-11：本次执行预算（秒）。0 = 用工具元数据 timeout_sec；>0 时由
     * 服务层按策略上限夹取后覆盖本次执行预算（作业句柄与同步执行共用）。 */
    int timeout_sec;
    /* D-9：高危工具（shell_run/tool_create/包管理类命令）的显式放行标记。
     * 0 = 未放行（默认走审批，拒绝则 fail-closed）；1 = 调用方显式声明
     * 接受风险（仍写审计，approval 记为 allow_dangerous）。 */
    int allow_dangerous;
    /* N-9：调用方预指定的审批请求标识。非空时交互审批用它作 pending 键，
     * 裁决回帧才能经同一凭据对上本次执行；缺位时由 tool_d 自生成。 */
    const char *approval_request_id;
    /* O-1：取消令牌（不参与序列化）。非空时执行面把它透传到平台捕获层，
     * 取消会真正终止子进程；NULL = 旧语义（仅协作取消）。 */
    struct airy_cancel_token *cancel_token;
} tool_execute_request_t;

/**
 * @brief Tool-execution failure tiers (improvement 3: Codex
 *        Fatal/RespondToModel/normal three-state).
 *
 * Upper layers (taskflow/work-hall/blueprint scheduling) decide task
 * semantics by tier:
 *   - FATAL             -> terminate the task (fail-closed), cascade-cancel
 *                          related executions
 *   - RESPOND_TO_MODEL  -> return the result to the upper layer, task keeps
 *                          running (start failure/approval denial, etc.)
 *   - NORMAL_FAIL       -> return wrapped success:false, task continues
 *                          (retry configurable)
 */
typedef enum {
    TOOL_RESULT_CLASS_SUCCESS = 0,
    TOOL_RESULT_CLASS_FATAL,
    TOOL_RESULT_CLASS_RESPOND_TO_MODEL,
    TOOL_RESULT_CLASS_NORMAL_FAIL,
} tool_result_class_t;

/** @brief Tool-execution result (non-streaming). */
typedef struct {
    /* C-2：0 = 成功；非 0 = 首个失败原因（AIRY_ERR_* 负值）。字段名承担
     * 类型的全部语义，禁止再以布尔口径读写（历史上 strstr("true") 误判
     * 曾使工具回路恒报失败）。 */
    airy_err_t err_code;
    char *output;
    char *error;
    int exit_code;
    uint64_t duration_ms;
    tool_result_class_t failure_class;
    /* D-9 审计透出：审批来源与沙箱层级（定长，随结果按值复制）。 */
    char approval[32];
    char sandbox[16];
} tool_result_t;

/* 派生只读判据：ok ⇔ err_code == 0。以访问器而非结构字段实现——C 无
 * 只读字段，若把 ok 落成字段，两次赋值之间必然出现与 err_code 不一致的
 * 漂移窗口。 */
static inline int tool_result_ok(const tool_result_t *result)
{
    return result != NULL && result->err_code == 0;
}

/**
 * @brief Streaming-output callback.
 * @param chunk  Output data chunk
 * @param is_stderr Whether it is error output
 * @param user_data User data
 */
typedef void (*tool_stream_callback_t)(const char *chunk, int is_stderr, void *user_data);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_RT_TOOL_SERVICE_TYPES_H */
