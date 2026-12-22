// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file airy_sha256.h
 * @brief SHA-256 / HMAC-SHA256 与配套十六进制、常量时间比较机制件。
 *
 * 0.1.21 门禁收敛：agent_d 续跑令牌、airy_cli status 文件实测、mem_d
 * 语义缓存键此前各自内嵌一份 SHA-256（FIPS 180-4），三份副本布局漂移
 * 且克隆门禁命中。统一收敛到本件，无外部加密库依赖，全平台可编译。
 */

#ifndef AIRY_COMMONS_UTILS_SECURITY_AIRY_SHA256_H
#define AIRY_COMMONS_UTILS_SECURITY_AIRY_SHA256_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t h[8];
    uint64_t total; /* 已吸收字节数 */
    unsigned char buf[64];
    size_t fill;
} airy_sha_ctx_t;

void airy_sha_init(airy_sha_ctx_t *c);
void airy_sha_update(airy_sha_ctx_t *c, const unsigned char *data, size_t n);
void airy_sha_final(airy_sha_ctx_t *c, unsigned char out[32]);

/* 一次性摘要（等价 init/update/final 三连）。 */
void airy_sha256(const unsigned char *data, size_t n, unsigned char out[32]);

/* HMAC-SHA256（RFC 2104）；key 超过 64 字节先取摘要。 */
void airy_hmac256(const unsigned char *key, size_t klen, const unsigned char *msg,
                  size_t len, unsigned char out[32]);

/* 常量时间比较：相等返回 1。MAC 校验不得用 memcmp 短路比较。 */
int airy_const_eq(const void *a, const void *b, size_t n);

/* hex 解码：strlen(hex) 必须恰为 2n，非法字符返回 -1，成功返回 0。 */
int airy_hex_decode(const char *hex, unsigned char *out, size_t n);

/* hex 编码：小写，out 容量须 >= 2n+1，写入尾部 '\0'。 */
void airy_hex_encode(const unsigned char *src, size_t n, char *out);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_COMMONS_UTILS_SECURITY_AIRY_SHA256_H */