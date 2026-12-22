// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file airy_b64url.h
 * @brief base64url（RFC 4648 §5，无填充）编解码机制件。
 *
 * 0.1.21 门禁收敛：原 agent_d 续跑令牌域私有实现移入 commons。
 * 令牌会出现在 JSON 字段与 URL query 中，'+' '/' '=' 必须避开，
 * 否则调用方还得再转义一层。
 */

#ifndef AIRY_COMMONS_UTILS_SECURITY_AIRY_B64URL_H
#define AIRY_COMMONS_UTILS_SECURITY_AIRY_B64URL_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 编码：返回新分配无填充 URL 安全串（调用方 AIRY_FREE），OOM 返回 NULL。 */
char *airy_b64url_enc(const unsigned char *src, size_t n);

/* 解码：写入调用方缓冲并补 '\0'，返回字节数。接受无填充也接受尾部 '='；
 * 非法字符、超容（含 '\0' 位置）一律返回 -1，坏输入不得被当成有效数据。 */
int airy_b64url_dec(const char *src, char *dst, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_COMMONS_UTILS_SECURITY_AIRY_B64URL_H */