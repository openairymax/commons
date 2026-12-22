// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file airy_b64url.c
 * @brief base64url 无填充编解码（实现自 agent_d 续跑令牌域原样搬移）。
 */

#include "airy_b64url.h"

#include "airy_memory.h"

#include <string.h>

static const char b64url_tbl[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

char *airy_b64url_enc(const unsigned char *src, size_t n)
{
    char *out = (char *)AIRY_MALLOC((n + 2) / 3 * 4 + 1);
    if (!out)
        return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = (unsigned)src[i] << 16;
        if (i + 1 < n)
            v |= (unsigned)src[i + 1] << 8;
        if (i + 2 < n)
            v |= src[i + 2];
        out[o++] = b64url_tbl[(v >> 18) & 63];
        out[o++] = b64url_tbl[(v >> 12) & 63];
        if (i + 1 < n)
            out[o++] = b64url_tbl[(v >> 6) & 63];
        if (i + 2 < n)
            out[o++] = b64url_tbl[v & 63];
    }
    out[o] = '\0';
    return out;
}

int airy_b64url_dec(const char *src, char *dst, size_t cap)
{
    unsigned acc = 0;
    int bits = 0;
    size_t o = 0;
    for (const char *p = src; p && *p && *p != '='; p++) {
        const char *pos = strchr(b64url_tbl, *p);
        if (!pos || o + 1 >= cap)
            return -1;
        acc = (acc << 6) | (unsigned)(pos - b64url_tbl);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            dst[o++] = (char)((acc >> bits) & 0xFF);
        }
    }
    dst[o] = '\0';
    return (int)o;
}