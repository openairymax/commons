/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/*
 *
 * @file error_codes_sec.h
 * @brief 安全/沙箱与 Cupolas 专属错误码（-700 到 -726）。
 *
 * 由 error_codes.h 统一引入；每个宏沿用冲突检测式守卫（#ifdef 命中即
 * #error），取值以本头为唯一权威（SSoT）。
 */

#ifndef AIRY_RT_UTILS_ERROR_CODES_SEC_H
#define AIRY_RT_UTILS_ERROR_CODES_SEC_H

#ifdef AIRY_ERR_SEC_BASE
#error "AIRY_ERR_SEC_BASE: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_BASE (-700)
#ifdef AIRY_ERR_SEC_VIOLATION
#error "AIRY_ERR_SEC_VIOLATION: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_VIOLATION (-701)
#ifdef AIRY_ERR_SEC_SANITIZE
#error "AIRY_ERR_SEC_SANITIZE: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_SANITIZE (-702)
#ifdef AIRY_ERR_SEC_AUDIT
#error "AIRY_ERR_SEC_AUDIT: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_AUDIT (-703)
#ifdef AIRY_ERR_SEC_PERMISSION
#error "AIRY_ERR_SEC_PERMISSION: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_PERMISSION (-704)
#ifdef AIRY_ERR_SEC_VALIDATION
#error "AIRY_ERR_SEC_VALIDATION: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_VALIDATION (-705)
#ifdef AIRY_ERR_SEC_QUOTA
#error "AIRY_ERR_SEC_QUOTA: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_QUOTA (-706)
#ifdef AIRY_ERR_SEC_TEMP_DIR
#error "AIRY_ERR_SEC_TEMP_DIR: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_TEMP_DIR (-707)
#ifdef AIRY_ERR_SEC_SYMLINK
#error "AIRY_ERR_SEC_SYMLINK: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_SYMLINK (-708)
#ifdef AIRY_ERR_SEC_PATH_TRAV
#error "AIRY_ERR_SEC_PATH_TRAV: duplicate SSoT definition"
#endif
#define AIRY_ERR_SEC_PATH_TRAV (-709)
#ifdef AIRY_ERR_ESECURITY
#error "AIRY_ERR_ESECURITY: duplicate SSoT definition"
#endif
#define AIRY_ERR_ESECURITY (-710)
#ifdef AIRY_ERR_ESANITIZE
#error "AIRY_ERR_ESANITIZE: duplicate SSoT definition"
#endif
#define AIRY_ERR_ESANITIZE (-711)

/* Cupolas 安全穹顶专属错误码 (-712 到 -799)
 *
 * P0.25.4 (ACC-STD06)：任务清单原要求 -700~-705 段，但 -700~-711 已被
 * AIRY_ERR_SEC_* 占用（v3.4 之前已定义）。为避免数值冲突，Cupolas 专属
 * 错误码段调整为 -712~-799。Cupolas 公共 API 仍可通过 cupolas_ERR_* enum
 * （数值与 AIRY_ERR_* 通用码一致，如 cupolas_ERR_OUT_OF_MEMORY=-59）
 * 返回通用错误码；本段仅定义 Cupolas 特有的语义错误（如沙箱隔离、策略拒绝、
 * 审计失败等），供 cupolas 模块内部和调用方区分错误来源。
 *
 * 段分配：
 *   -712  AIRY_ERR_CUPOLAS_BASE       段基址
 *   -713  AIRY_ERR_CUPOLAS_DENIED     权限/策略拒绝（Cupolas 决策）
 *   -714  AIRY_ERR_CUPOLAS_QUARANTINE 隔离/隔离区
 *   -715  AIRY_ERR_CUPOLAS_POLICY     策略评估失败
 *   -716  AIRY_ERR_CUPOLAS_SANDBOX    沙箱执行失败/逃逸检测
 *   -717  AIRY_ERR_CUPOLAS_AUDIT      审计日志写入失败
 *   -718  AIRY_ERR_CUPOLAS_TAMPERED   篡改检测
 *   -719  AIRY_ERR_CUPOLAS_SIGNATURE  签名验证失败
 *   -720  AIRY_ERR_CUPOLAS_VAULT      Vault 凭据访问失败
 *   -721  AIRY_ERR_CUPOLAS_ENTITLEMENT 权限声明无效
 *   -722  AIRY_ERR_CUPOLAS_RUNTIME    运行时保护违规
 *   -723  AIRY_ERR_CUPOLAS_NETWORK    网络安全策略拒绝
 *   -724~-799 预留扩展
 */
#ifdef AIRY_ERR_CUPOLAS_BASE
#error "AIRY_ERR_CUPOLAS_BASE: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_BASE (-712)
#ifdef AIRY_ERR_CUPOLAS_DENIED
#error "AIRY_ERR_CUPOLAS_DENIED: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_DENIED (-713)
#ifdef AIRY_ERR_CUPOLAS_QUARANTINE
#error "AIRY_ERR_CUPOLAS_QUARANTINE: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_QUARANTINE (-714)
#ifdef AIRY_ERR_CUPOLAS_POLICY
#error "AIRY_ERR_CUPOLAS_POLICY: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_POLICY (-715)
#ifdef AIRY_ERR_CUPOLAS_SANDBOX
#error "AIRY_ERR_CUPOLAS_SANDBOX: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_SANDBOX (-716)
#ifdef AIRY_ERR_CUPOLAS_AUDIT
#error "AIRY_ERR_CUPOLAS_AUDIT: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_AUDIT (-717)
#ifdef AIRY_ERR_CUPOLAS_TAMPERED
#error "AIRY_ERR_CUPOLAS_TAMPERED: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_TAMPERED (-718)
#ifdef AIRY_ERR_CUPOLAS_SIGNATURE
#error "AIRY_ERR_CUPOLAS_SIGNATURE: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_SIGNATURE (-719)
#ifdef AIRY_ERR_CUPOLAS_VAULT
#error "AIRY_ERR_CUPOLAS_VAULT: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_VAULT (-720)
#ifdef AIRY_ERR_CUPOLAS_ENTITLEMENT
#error "AIRY_ERR_CUPOLAS_ENTITLEMENT: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_ENTITLEMENT (-721)
#ifdef AIRY_ERR_CUPOLAS_RUNTIME
#error "AIRY_ERR_CUPOLAS_RUNTIME: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_RUNTIME (-722)
#ifdef AIRY_ERR_CUPOLAS_NETWORK
#error "AIRY_ERR_CUPOLAS_NETWORK: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_NETWORK (-723)
#ifdef AIRY_ERR_CUPOLAS_AUTH_FAILED
#error "AIRY_ERR_CUPOLAS_AUTH_FAILED: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_AUTH_FAILED (-724)
#ifdef AIRY_ERR_CUPOLAS_CERT_INVALID
#error "AIRY_ERR_CUPOLAS_CERT_INVALID: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_CERT_INVALID (-725)
#ifdef AIRY_ERR_CUPOLAS_CERT_EXPIRED
#error "AIRY_ERR_CUPOLAS_CERT_EXPIRED: duplicate SSoT definition"
#endif
#define AIRY_ERR_CUPOLAS_CERT_EXPIRED (-726)

#endif /* AIRY_RT_UTILS_ERROR_CODES_SEC_H */
