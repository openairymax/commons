/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/*
 *
 * @file error_codes_exec.h
 * @brief 执行/工具层错误码（-500 到 -512）。
 *
 * 由 error_codes.h 统一引入；每个宏沿用冲突检测式守卫（#ifdef 命中即
 * #error），取值以本头为唯一权威（SSoT）。
 */

#ifndef AIRY_RT_UTILS_ERROR_CODES_EXEC_H
#define AIRY_RT_UTILS_ERROR_CODES_EXEC_H

#ifdef AIRY_ERR_EXEC_BASE
#error "AIRY_ERR_EXEC_BASE: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_BASE (-500)
#ifdef AIRY_ERR_EXEC_NOT_FOUND
#error "AIRY_ERR_EXEC_NOT_FOUND: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_NOT_FOUND (-501)
#ifdef AIRY_ERR_EXEC_FAIL
#error "AIRY_ERR_EXEC_FAIL: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_FAIL (-502)
#ifdef AIRY_ERR_EXEC_TIMEOUT
#error "AIRY_ERR_EXEC_TIMEOUT: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_TIMEOUT (-503)
#ifdef AIRY_ERR_EXEC_VALIDATION
#error "AIRY_ERR_EXEC_VALIDATION: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_VALIDATION (-504)
#ifdef AIRY_ERR_EXEC_SANDBOX
#error "AIRY_ERR_EXEC_SANDBOX: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_SANDBOX (-505)
#ifdef AIRY_ERR_EXEC_PERMISSION
#error "AIRY_ERR_EXEC_PERMISSION: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_PERMISSION (-506)
#ifdef AIRY_ERR_EXEC_ARGS
#error "AIRY_ERR_EXEC_ARGS: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_ARGS (-507)
#ifdef AIRY_ERR_EXEC_ENV
#error "AIRY_ERR_EXEC_ENV: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_ENV (-508)
#ifdef AIRY_ERR_EXEC_CYCLE
#error "AIRY_ERR_EXEC_CYCLE: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_CYCLE (-509)
#ifdef AIRY_ERR_EXEC_PARTIAL
#error "AIRY_ERR_EXEC_PARTIAL: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_PARTIAL (-510)
#ifdef AIRY_ERR_EXEC_INPUT
#error "AIRY_ERR_EXEC_INPUT: duplicate SSoT definition"
#endif
#define AIRY_ERR_EXEC_INPUT (-511)
#ifdef AIRY_ERR_SANDBOX_UNAVAILABLE
#error "AIRY_ERR_SANDBOX_UNAVAILABLE: duplicate SSoT definition"
#endif
#define AIRY_ERR_SANDBOX_UNAVAILABLE (-512)

#endif /* AIRY_RT_UTILS_ERROR_CODES_EXEC_H */
