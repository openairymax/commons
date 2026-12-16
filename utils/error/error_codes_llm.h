/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/*
 *
 * @file error_codes_llm.h
 * @brief LLM/AI 服务层错误码（-400 到 -418）。
 *
 * 由 error_codes.h 统一引入；每个宏沿用冲突检测式守卫（#ifdef 命中即
 * #error），取值以本头为唯一权威（SSoT）。
 */

#ifndef AIRY_RT_UTILS_ERROR_CODES_LLM_H
#define AIRY_RT_UTILS_ERROR_CODES_LLM_H

#ifdef AIRY_ERR_LLM_BASE
#error "AIRY_ERR_LLM_BASE: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_BASE (-400)
#ifdef AIRY_ERR_LLM_NO_PROVIDER
#error "AIRY_ERR_LLM_NO_PROVIDER: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_NO_PROVIDER (-401)
#ifdef AIRY_ERR_LLM_PROVIDER_FAIL
#error "AIRY_ERR_LLM_PROVIDER_FAIL: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_PROVIDER_FAIL (-402)
#ifdef AIRY_ERR_LLM_RATE_LIMIT
#error "AIRY_ERR_LLM_RATE_LIMIT: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_RATE_LIMIT (-403)
#ifdef AIRY_ERR_LLM_CONTEXT_LEN
#error "AIRY_ERR_LLM_CONTEXT_LEN: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_CONTEXT_LEN (-404)
#ifdef AIRY_ERR_LLM_INVALID_MODEL
#error "AIRY_ERR_LLM_INVALID_MODEL: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_INVALID_MODEL (-405)
#ifdef AIRY_ERR_LLM_AUTH_FAIL
#error "AIRY_ERR_LLM_AUTH_FAIL: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_AUTH_FAIL (-406)
#ifdef AIRY_ERR_LLM_TOKEN_LIMIT
#error "AIRY_ERR_LLM_TOKEN_LIMIT: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_TOKEN_LIMIT (-407)
#ifdef AIRY_ERR_LLM_PARSE_RESP
#error "AIRY_ERR_LLM_PARSE_RESP: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_PARSE_RESP (-408)
#ifdef AIRY_ERR_LLM_EMPTY_RESP
#error "AIRY_ERR_LLM_EMPTY_RESP: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_EMPTY_RESP (-409)
#ifdef AIRY_ERR_LLM_COST_EXCEED
#error "AIRY_ERR_LLM_COST_EXCEED: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_COST_EXCEED (-410)

/* GCCP 目标完备确认（-411）：控制流信号，非真实错误。
 *
 * 认知引擎 Phase 0 在 airy_gccp_probe 判定 need_interaction=1 且产品层
 * 交互回调返回 AIRY_GCCP_INTERACT_PENDING 哨兵时返回本码，表示"本轮处理
 * 挂起，等待用户补充答案"：引擎中止后续 Phase（1~4）避免在降级目标上
 * 浪费 token；调用方（think_d 等）捕获后把问题集回给客户端，待答案就绪
 * 携带 gccp_answers 重新发起处理（两段式交互协议）。 */
#ifdef AIRY_ERR_GCCP_INTERACTION
#error "AIRY_ERR_GCCP_INTERACTION: duplicate SSoT definition"
#endif
#define AIRY_ERR_GCCP_INTERACTION (-411)

/* Provider 请求体被拒绝（HTTP 400/422）：请求非法（如消息含无效 UTF-8
 * 或 JSON 结构错误），属确定性失败——重试不会成功，且与"网络不可达"
 * 有本质区别（见 llm_d 的 openai_rate_limit.c / provider_stream.c）。
 * 取值 -412 紧随 LLM 块（-400..-410；-411 已由 GCCP 交互信号占用），
 * 不复用 -402 AIRY_ERR_LLM_PROVIDER_FAIL：后者在 sched_d DAG 被归类为
 * 瞬态可重试，复用会让非法请求体被反复重试。 */
#ifdef AIRY_ERR_LLM_BAD_REQUEST
#error "AIRY_ERR_LLM_BAD_REQUEST: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_BAD_REQUEST (-412)

/* C11 输出完整性契约（0.1.20 批次 1b）：流式传输与终结原因的四类违约。
 * 机制面只报告事实（哪一类不完整），处置策略（重试/降级/拒收）归调用方。
 * AIRY_ERR_LLM_STREAM_UNDONE：SSE 流结束但未收到 data: [DONE] 终结哨兵，
 * 接收体可能被静默截断，不得当作完整回复（主动取消豁免，不算断流）。
 * AIRY_ERR_LLM_TRUNCATED：finish_reason=length，输出撞到 max_tokens/
 * 槽位上限被服务端截断，正文不完整。
 * AIRY_ERR_LLM_NO_FINISH：流正常终结但缺失 finish_reason/stop_reason，
 * 协议违约，完整性不可证。
 * AIRY_ERR_LLM_CONTENT_FILTERED：finish_reason=content_filter，服务端
 * 内容安全拦截，回复被截停，重试无益。 */
#ifdef AIRY_ERR_LLM_STREAM_UNDONE
#error "AIRY_ERR_LLM_STREAM_UNDONE: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_STREAM_UNDONE (-413)
#ifdef AIRY_ERR_LLM_TRUNCATED
#error "AIRY_ERR_LLM_TRUNCATED: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_TRUNCATED (-414)
#ifdef AIRY_ERR_LLM_NO_FINISH
#error "AIRY_ERR_LLM_NO_FINISH: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_NO_FINISH (-415)
#ifdef AIRY_ERR_LLM_CONTENT_FILTERED
#error "AIRY_ERR_LLM_CONTENT_FILTERED: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_CONTENT_FILTERED (-416)

/* D2-9 传输侧断流（0.1.20 批次 6-2，方案别名 AIRY_ESTREAM）。
 * read 空闲间隔超过 read_idle_ms 说明连接仍在但上游停止产出——与
 * AIRY_ERR_LLM_STREAM_UNDONE 分界：后者流已自然结束却缺 [DONE] 哨兵，
 * 属协议违约；本码是传输中途停滞，上游未宣告结束。两者处置不同：
 * 停滞可重试（幂等前提成立时），缺哨兵不得当作完整回复。 */
#ifdef AIRY_ERR_LLM_STREAM_STALL
#error "AIRY_ERR_LLM_STREAM_STALL: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_STREAM_STALL (-417)

/* B-2（0.1.21）：provider 声明了加速器能力，但后端地址未配置。
 * 与 AIRY_ERR_LLM_PROVIDER_FAIL 分界：后者是「已连上后端但调用失败」，
 * 本码是「没有可连的后端」——请求在发出任何网络 I/O 前即返回，调用方
 * 据此走降级或给出配置指引，不得重试同一端点。 */
#ifdef AIRY_ERR_LLM_BACKEND_UNCONFIGURED
#error "AIRY_ERR_LLM_BACKEND_UNCONFIGURED: duplicate SSoT definition"
#endif
#define AIRY_ERR_LLM_BACKEND_UNCONFIGURED (-418)

#endif /* AIRY_RT_UTILS_ERROR_CODES_LLM_H */
