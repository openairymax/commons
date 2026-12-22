// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_security.c
 * @brief 共享密码机制件单元测试（g48 R6）：SHA-256 已知向量与流式
 *        一致性、HMAC RFC 4231 向量、常量时间比较、hex 往返与拒解、
 *        base64url 往返/填充容忍/非法拒解、密钥 env 派生确定性、
 *        令牌签名/篡改拒验。
 */

#include "airy_sha256.h"
#include "airy_b64url.h"
#include "airy_secret.h"

#include "airy_memory.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define TEST_SETENV(k, v) _putenv_s((k), (v))
#else
#define TEST_SETENV(k, v) setenv((k), (v), 1)
#endif

#define TEST_ASSERT(condition, message)           \
    do {                                          \
        if (!(condition)) {                       \
            fprintf(stderr, "FAIL: %s\n", message); \
            return 1;                             \
        }                                         \
    } while (0)

/* SHA-256("abc") 与 SHA-256("") 的标准摘要（FIPS 180-4 示例）。 */
#define SHA_ABC "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
#define SHA_EMPTY "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"

static int test_sha_vectors(void)
{
    unsigned char dig[32];
    char hex[65];

    airy_sha256((const unsigned char *)"abc", 3, dig);
    airy_hex_encode(dig, 32, hex);
    TEST_ASSERT(strcmp(hex, SHA_ABC) == 0, "SHA-256(\"abc\") 向量不符");

    airy_sha256((const unsigned char *)"", 0, dig);
    airy_hex_encode(dig, 32, hex);
    TEST_ASSERT(strcmp(hex, SHA_EMPTY) == 0, "SHA-256(\"\") 向量不符");
    return 0;
}

/* 流式接口：分块（1/63/64/余量，覆盖块边界）与一次性结果一致。 */
static int test_sha_stream(void)
{
    unsigned char msg[200], one[32], str[32];
    airy_sha_ctx_t ctx;
    size_t i, off;
    const size_t chunks[] = {1, 63, 64, 72};
    int c;
    char hex1[65], hex2[65];

    for (i = 0; i < sizeof(msg); i++)
        msg[i] = (unsigned char)(i & 0xFFu);
    airy_sha256(msg, sizeof(msg), one);

    airy_sha_init(&ctx);
    off = 0;
    for (c = 0; c < 4; c++) {
        airy_sha_update(&ctx, msg + off, chunks[c]);
        off += chunks[c];
    }
    TEST_ASSERT(off == sizeof(msg), "分块总长应等于消息长");
    airy_sha_final(&ctx, str);
    TEST_ASSERT(memcmp(one, str, 32) == 0, "流式与一次性摘要应一致");

    /* "abc" 拆 "a"+"bc" 仍应命中标准向量 */
    airy_sha_init(&ctx);
    airy_sha_update(&ctx, (const unsigned char *)"a", 1);
    airy_sha_update(&ctx, (const unsigned char *)"bc", 2);
    airy_sha_final(&ctx, str);
    airy_hex_encode(str, 32, hex1);
    airy_sha256((const unsigned char *)"abc", 3, one);
    airy_hex_encode(one, 32, hex2);
    TEST_ASSERT(strcmp(hex1, hex2) == 0, "短消息分块摘要应一致");
    return 0;
}

/* RFC 4231 测试 case 2：key="Jefe"，data="what do ya want for nothing?"。 */
static int test_hmac_rfc4231(void)
{
    unsigned char mac[32];
    char hex[65];

    airy_hmac256((const unsigned char *)"Jefe", 4,
                 (const unsigned char *)"what do ya want for nothing?", 28,
                 mac);
    airy_hex_encode(mac, 32, hex);
    TEST_ASSERT(strcmp(hex,
        "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843") == 0,
        "HMAC-SHA256 RFC 4231 case 2 向量不符");
    return 0;
}

static int test_const_eq(void)
{
    unsigned char a[32], b[32];

    __builtin_memset(a, 0x5A, sizeof(a));
    __builtin_memcpy(b, a, sizeof(b));
    TEST_ASSERT(airy_const_eq(a, b, 32) == 1, "相同缓冲应判等");
    b[31] ^= 0x01;
    TEST_ASSERT(airy_const_eq(a, b, 32) == 0, "末位差异应判不等");
    return 0;
}

static int test_hex_roundtrip(void)
{
    unsigned char dig[32], back[32];
    char hex[65];

    airy_sha256((const unsigned char *)"abc", 3, dig);
    airy_hex_encode(dig, 32, hex);
    TEST_ASSERT(strlen(hex) == 64, "hex 长度应为 64");
    TEST_ASSERT(airy_hex_decode(hex, back, 32) == 0, "合法 hex 应解码成功");
    TEST_ASSERT(memcmp(dig, back, 32) == 0, "hex 往返应逐字节一致");

    TEST_ASSERT(airy_hex_decode("abc", back, 32) == -1, "奇数长度应拒解");
    TEST_ASSERT(airy_hex_decode("zz", back, 1) == -1, "非法字符应拒解");
    TEST_ASSERT(airy_hex_decode(hex, back, 31) == -1, "长度不匹配应拒解");
    return 0;
}

static int test_b64url(void)
{
    static const unsigned char bin[] = {0xFB, 0xFF, 0xBF};
    char *enc;
    char out[8];

    enc = airy_b64url_enc((const unsigned char *)"abc", 3);
    TEST_ASSERT(enc != NULL && strcmp(enc, "YWJj") == 0,
                "base64url(\"abc\") 应为 YWJj");
    AIRY_FREE(enc);

    enc = airy_b64url_enc(bin, sizeof(bin));
    TEST_ASSERT(enc != NULL && strcmp(enc, "-_-_") == 0,
                "URL 安全字母表应输出 -_-_");
    AIRY_FREE(enc);

    TEST_ASSERT(airy_b64url_dec("YWJj", out, sizeof(out)) == 3,
                "解码应返回 3 字节");
    TEST_ASSERT(memcmp(out, "abc", 3) == 0, "解码内容应为 abc");
    TEST_ASSERT(airy_b64url_dec("YWJj=", out, sizeof(out)) == 3,
                "尾部填充应容忍");
    TEST_ASSERT(airy_b64url_dec("YWJj==", out, sizeof(out)) == 3,
                "双填充应容忍");
    TEST_ASSERT(airy_b64url_dec("!!!", out, sizeof(out)) == -1,
                "非法字符应拒解");
    TEST_ASSERT(airy_b64url_dec("YWJj", out, 2) == -1,
                "容量不足应拒解");
    return 0;
}

/* env 路径：≥16 字节 env 值 → key = SHA-256(env)，两次调用确定一致。 */
static int test_secret_env(void)
{
    const char *val = "0123456789abcdef-test-secret";
    unsigned char key[32], again[32], want[32];

    TEST_SETENV("AIRY_TEST_SECRET_ENV", val);
    airy_sha256((const unsigned char *)val, strlen(val), want);
    airy_secret_key("AIRY_TEST_SECRET_ENV", "unused/path", key);
    TEST_ASSERT(memcmp(key, want, 32) == 0, "env 派生密钥应为 SHA-256(env)");
    airy_secret_key("AIRY_TEST_SECRET_ENV", "unused/path", again);
    TEST_ASSERT(memcmp(key, again, 32) == 0, "env 派生应确定可复现");
    return 0;
}

static int test_tok_sign(void)
{
    unsigned char key[32], other[32];
    char *tok;
    size_t len;

    __builtin_memset(key, 0x11, sizeof(key));
    __builtin_memset(other, 0x22, sizeof(other));
    tok = airy_tok_sign(key, "YWJj");
    TEST_ASSERT(tok != NULL, "签名应成功");
    len = strlen(tok);
    TEST_ASSERT(len == 4 + AIRY_TOK_MAC_B64, "令牌长应为 payload+22");
    TEST_ASSERT(airy_tok_verify(key, tok) == 0, "原样应验签通过");
    TEST_ASSERT(airy_tok_verify(other, tok) == -1, "异密钥应拒验");
    TEST_ASSERT(airy_tok_verify(key, "YWJj") == -1, "无 MAC 应拒验");
    tok[len - 1] = (tok[len - 1] == 'A') ? 'B' : 'A';
    TEST_ASSERT(airy_tok_verify(key, tok) == -1, "篡改 MAC 应拒验");
    AIRY_FREE(tok);
    return 0;
}

int main(void)
{
    int rc = 0;

    rc |= test_sha_vectors();
    rc |= test_sha_stream();
    rc |= test_hmac_rfc4231();
    rc |= test_const_eq();
    rc |= test_hex_roundtrip();
    rc |= test_b64url();
    rc |= test_secret_env();
    rc |= test_tok_sign();
    if (rc == 0)
        printf("test_security: all passed\n");
    return rc;
}
