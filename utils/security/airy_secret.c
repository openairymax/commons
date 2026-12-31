// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file airy_secret.c
 * @brief 密钥获取与令牌 MAC 实现（自 agent_d 续跑令牌域原样搬移收敛）。
 */

#include "airy_secret.h"

#include "airy_b64url.h"
#include "airy_memory.h"
#include "airy_sha256.h"
#include "io.h"
#include "platform_misc.h"
#include "platform_paths.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <sys/stat.h>
#endif

static int secret_path(char *buf, size_t cap, const char *rel_path)
{
    const char *root = airy_data_dir();
    if (!root || !root[0])
        return -1;
    int w = snprintf(buf, cap, "%s/%s", root, rel_path);
    return (w > 0 && (size_t)w < cap) ? 0 : -1;
}

static int secret_load(const char *rel_path, unsigned char key[AIRY_SECRET_KEY_LEN])
{
    char path[AIRY_PATH_MAX];
    char *buf = NULL;
    if (secret_path(path, sizeof(path), rel_path) != 0)
        return -1;
    if (airy_io_read_file(path, &buf, NULL) != 0)
        return -1;
    size_t len = buf ? strlen(buf) : 0;
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r' || buf[len - 1] == ' '))
        buf[--len] = '\0';
    int rc = airy_hex_decode(buf, key, AIRY_SECRET_KEY_LEN);
    AIRY_FREE(buf);
    return rc;
}

static void secret_store(const char *rel_path, const unsigned char key[AIRY_SECRET_KEY_LEN])
{
    char path[AIRY_PATH_MAX];
    char dir[AIRY_PATH_MAX];
    char hex[AIRY_SECRET_KEY_LEN * 2 + 1];
    if (secret_path(path, sizeof(path), rel_path) != 0)
        return;
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (!slash)
        return;
    *slash = '\0';
    if (airy_io_mkdir_p(dir, 0700) != 0)
        return;
    airy_hex_encode(key, AIRY_SECRET_KEY_LEN, hex);
    if (airy_io_write_file(path, hex, AIRY_SECRET_KEY_LEN * 2) == 0) {
#ifndef _WIN32
        (void)chmod(path, 0600);
#endif
    }
}

void airy_secret_key(const char *env_name, const char *rel_path,
                     unsigned char key[AIRY_SECRET_KEY_LEN])
{
    const char *env = getenv(env_name);
    if (env && strlen(env) >= 16) {
        airy_sha256((const unsigned char *)env, strlen(env), key);
        return;
    }
    if (secret_load(rel_path, key) == 0)
        return;
    if (airy_random_bytes(key, AIRY_SECRET_KEY_LEN) != 0) {
        char seed[96];
        snprintf(seed, sizeof(seed), "airy-secret-%llu-%p", (unsigned long long)time(NULL),
                 (void *)&seed);
        airy_sha256((const unsigned char *)seed, strlen(seed), key);
    }
    secret_store(rel_path, key);
}

char *airy_tok_sign(const unsigned char key[AIRY_SECRET_KEY_LEN], const char *payload_b64)
{
    if (!payload_b64)
        return NULL;
    unsigned char mac[32];
    airy_hmac256(key, AIRY_SECRET_KEY_LEN, (const unsigned char *)payload_b64,
                 strlen(payload_b64), mac);
    char *tag = airy_b64url_enc(mac, AIRY_TOK_MAC_LEN);
    if (!tag)
        return NULL;
    size_t plen = strlen(payload_b64);
    size_t tlen = strlen(tag);
    char *out = (char *)AIRY_MALLOC(plen + tlen + 1);
    if (out) {
        AIRY_MEMCPY(out, payload_b64, plen);
        AIRY_MEMCPY(out + plen, tag, tlen + 1);
    }
    AIRY_FREE(tag);
    return out;
}

int airy_tok_verify(const unsigned char key[AIRY_SECRET_KEY_LEN], const char *tok)
{
    if (!key || !tok)
        return -1;
    size_t len = strlen(tok);
    if (len <= AIRY_TOK_MAC_B64)
        return -1;
    size_t plen = len - AIRY_TOK_MAC_B64;
    unsigned char mac[32];
    airy_hmac256(key, AIRY_SECRET_KEY_LEN, (const unsigned char *)tok, plen, mac);
    char *exp = airy_b64url_enc(mac, AIRY_TOK_MAC_LEN);
    if (!exp)
        return -1;
    int ok = strlen(exp) == AIRY_TOK_MAC_B64 && airy_const_eq(exp, tok + plen, AIRY_TOK_MAC_B64);
    AIRY_FREE(exp);
    return ok ? 0 : -1;
}