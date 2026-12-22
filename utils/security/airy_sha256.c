// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file airy_sha256.c
 * @brief SHA-256 / HMAC-SHA256 自包含实现（FIPS 180-4 / RFC 2104）。
 *
 * 实现自 agent_d 续跑令牌签名域原样搬移收敛（0.1.21 门禁修复），
 * 算法常量与分组布局保持原状，摘要值与旧实现逐字节一致。
 */

#include "airy_sha256.h"

#include "airy_memory.h"

#include <string.h>

static uint32_t sha_rotr(uint32_t x, int n)
{
    return (x >> n) | (x << (32 - n));
}

static void sha_block(airy_sha_ctx_t *c, const unsigned char *p)
{
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
        0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
        0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
        0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
        0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
        0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = sha_rotr(w[i - 15], 7) ^ sha_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = sha_rotr(w[i - 2], 17) ^ sha_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], d0 = c->h[2], d1 = c->h[3];
    uint32_t e = c->h[4], f = c->h[5], g = c->h[6], hh = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = sha_rotr(e, 6) ^ sha_rotr(e, 11) ^ sha_rotr(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = hh + s1 + ch + k[i] + w[i];
        uint32_t s0 = sha_rotr(a, 2) ^ sha_rotr(a, 13) ^ sha_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & d0) ^ (b & d0);
        uint32_t t2 = s0 + maj;
        hh = g;
        g = f;
        f = e;
        e = d1 + t1;
        d1 = d0;
        d0 = b;
        b = a;
        a = t1 + t2;
    }
    c->h[0] += a;
    c->h[1] += b;
    c->h[2] += d0;
    c->h[3] += d1;
    c->h[4] += e;
    c->h[5] += f;
    c->h[6] += g;
    c->h[7] += hh;
}

void airy_sha_init(airy_sha_ctx_t *c)
{
    c->h[0] = 0x6a09e667u;
    c->h[1] = 0xbb67ae85u;
    c->h[2] = 0x3c6ef372u;
    c->h[3] = 0xa54ff53au;
    c->h[4] = 0x510e527fu;
    c->h[5] = 0x9b05688cu;
    c->h[6] = 0x1f83d9abu;
    c->h[7] = 0x5be0cd19u;
    c->total = 0;
    c->fill = 0;
}

void airy_sha_update(airy_sha_ctx_t *c, const unsigned char *data, size_t n)
{
    c->total += (uint64_t)n;
    while (n > 0) {
        size_t take = 64 - c->fill;
        if (take > n)
            take = n;
        AIRY_MEMCPY(c->buf + c->fill, data, take);
        c->fill += take;
        data += take;
        n -= take;
        if (c->fill == 64) {
            sha_block(c, c->buf);
            c->fill = 0;
        }
    }
}

void airy_sha_final(airy_sha_ctx_t *c, unsigned char out[32])
{
    uint64_t bits = c->total * 8u;
    unsigned char pad = 0x80;
    airy_sha_update(c, &pad, 1);
    unsigned char zero = 0;
    while (c->fill != 56)
        airy_sha_update(c, &zero, 1);
    unsigned char len[8];
    for (int i = 0; i < 8; i++)
        len[i] = (unsigned char)(bits >> (56 - i * 8));
    airy_sha_update(c, len, 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(c->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)c->h[i];
    }
}

void airy_sha256(const unsigned char *data, size_t n, unsigned char out[32])
{
    airy_sha_ctx_t c;
    airy_sha_init(&c);
    airy_sha_update(&c, data, n);
    airy_sha_final(&c, out);
}

void airy_hmac256(const unsigned char *key, size_t klen, const unsigned char *msg,
                  size_t len, unsigned char out[32])
{
    unsigned char k[64];
    AIRY_MEMSET(k, 0, sizeof(k));
    if (klen > sizeof(k))
        airy_sha256(key, klen, k);
    else
        AIRY_MEMCPY(k, key, klen);
    unsigned char ipad[64], opad[64], ih[32];
    for (int i = 0; i < 64; i++) {
        ipad[i] = (unsigned char)(k[i] ^ 0x36);
        opad[i] = (unsigned char)(k[i] ^ 0x5c);
    }
    airy_sha_ctx_t c;
    airy_sha_init(&c);
    airy_sha_update(&c, ipad, 64);
    airy_sha_update(&c, msg, len);
    airy_sha_final(&c, ih);
    airy_sha_init(&c);
    airy_sha_update(&c, opad, 64);
    airy_sha_update(&c, ih, 32);
    airy_sha_final(&c, out);
}

int airy_const_eq(const void *a, const void *b, size_t n)
{
    const unsigned char *x = (const unsigned char *)a;
    const unsigned char *y = (const unsigned char *)b;
    unsigned char d = 0;
    for (size_t i = 0; i < n; i++)
        d |= (unsigned char)(x[i] ^ y[i]);
    return d == 0;
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

int airy_hex_decode(const char *hex, unsigned char *out, size_t n)
{
    if (!hex || strlen(hex) != n * 2)
        return -1;
    for (size_t i = 0; i < n; i++) {
        int hi = hex_val(hex[i * 2]);
        int lo = hex_val(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0)
            return -1;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return 0;
}

void airy_hex_encode(const unsigned char *src, size_t n, char *out)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = digits[src[i] >> 4];
        out[i * 2 + 1] = digits[src[i] & 0x0f];
    }
    out[n * 2] = '\0';
}