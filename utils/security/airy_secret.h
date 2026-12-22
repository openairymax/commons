// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file airy_secret.h
 * @brief 服务密钥获取与密钥令牌完整性机制件。
 *
 * 0.1.21 门禁收敛：原 agent_d 续跑令牌的密钥管理与 MAC 签名/校验移入
 * commons。令牌形状 `<payload_b64><mac_b64>`：给已编码 payload 追加固定
 * 22 字符（16 字节）base64url HMAC-SHA256 MAC，两段都在 URL 安全字母表
 * 内（无 '.'、'/'、'='）。未签名或篡改的令牌整体作废。
 *
 * 密钥来源优先级：环境变量（>=16 字节，取 SHA-256，供多实例/测试共享）
 * → 数据目录落盘 hex（首次随机生成、0600，重启后仍可校验旧令牌）→
 * 进程内随机（数据目录不可用时的退化态）。
 */

#ifndef AIRY_COMMONS_UTILS_SECURITY_AIRY_SECRET_H
#define AIRY_COMMONS_UTILS_SECURITY_AIRY_SECRET_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIRY_SECRET_KEY_LEN 32
#define AIRY_TOK_MAC_LEN 16
#define AIRY_TOK_MAC_B64 22

/* 获取 32 字节密钥：env_name 环境变量 >=16 字节时取其 SHA-256；否则读
 * <airy_data_dir()>/<rel_path> 的 hex（容忍尾部空白）；再否则随机生成并
 * 尝试落盘（目录 0700、文件 0600）。随机源失败时退化为时间+指针种子哈希，
 * 保证任何环境下都有确定输出。调用方自行保证只初始化一次。 */
void airy_secret_key(const char *env_name, const char *rel_path,
                     unsigned char key[AIRY_SECRET_KEY_LEN]);

/* 给 payload_b64 追加 MAC：返回新串（调用方 AIRY_FREE），失败返回 NULL。 */
char *airy_tok_sign(const unsigned char key[AIRY_SECRET_KEY_LEN], const char *payload_b64);

/* 校验 tok 尾部 22 字符 MAC：通过返回 0，长度不足/不匹配返回 -1。 */
int airy_tok_verify(const unsigned char key[AIRY_SECRET_KEY_LEN], const char *tok);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_COMMONS_UTILS_SECURITY_AIRY_SECRET_H */