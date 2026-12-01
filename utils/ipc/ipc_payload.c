// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file ipc_payload.c
 * @brief A-IPC 类型化 payload 编解码实现。
 */

#include "ipc_payload.h"

#include "airy_memory.h"

#include <string.h>

static void ipc_put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void ipc_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint16_t ipc_get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t ipc_get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

int airy_ipc_pt_is_framed(const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;

    return p && len >= 2u && p[0] == AIRY_IPC_PT_MAGIC0 &&
           p[1] == AIRY_IPC_PT_MAGIC1;
}

const char *airy_ipc_pt_name(airy_ipc_payload_type_t type)
{
    switch (type) {
    case AIRY_IPC_PT_JSONRPC:
        return "jsonrpc";
    case AIRY_IPC_PT_TEXT:
        return "text";
    case AIRY_IPC_PT_BINARY:
        return "binary";
    case AIRY_IPC_PT_CONTROL:
        return "control";
    case AIRY_IPC_PT_STATUS:
        return "status";
    case AIRY_IPC_PT_UNKNOWN:
    default:
        return "unknown";
    }
}

int airy_ipc_pt_encode(airy_ipc_payload_type_t type, const void *payload,
                       size_t len, void **out, size_t *out_len)
{
    uint8_t *wire;
    size_t total;

    if (!out || !out_len || (len > 0u && !payload))
        return -1;
    *out = NULL;
    *out_len = 0;

    if (type == AIRY_IPC_PT_UNKNOWN)
        return -1;

    /* JSON-RPC 线上保持裸正文：daemon 端按既有契约解析，不加二进制帧头。 */
    if (type == AIRY_IPC_PT_JSONRPC) {
        if (len == 0u)
            return -1;
        wire = (uint8_t *)AIRY_MALLOC(len);
        if (!wire)
            return -1;
        AIRY_MEMCPY(wire, payload, len);
        *out = wire;
        *out_len = len;
        return 0;
    }

    if (type != AIRY_IPC_PT_TEXT && type != AIRY_IPC_PT_BINARY &&
        type != AIRY_IPC_PT_CONTROL && type != AIRY_IPC_PT_STATUS)
        return -1;

    total = AIRY_IPC_PT_HEADER_SIZE + len;
    wire = (uint8_t *)AIRY_MALLOC(total);
    if (!wire)
        return -1;
    wire[0] = AIRY_IPC_PT_MAGIC0;
    wire[1] = AIRY_IPC_PT_MAGIC1;
    wire[2] = (uint8_t)AIRY_IPC_PT_VERSION;
    wire[3] = 0; /* reserved */
    ipc_put_u16(wire + 4, (uint16_t)type);
    ipc_put_u32(wire + 6, (uint32_t)len);
    if (len > 0u)
        AIRY_MEMCPY(wire + AIRY_IPC_PT_HEADER_SIZE, payload, len);

    *out = wire;
    *out_len = total;
    return 0;
}

int airy_ipc_pt_decode(const void *buf, size_t len,
                       airy_ipc_payload_type_t *out_type,
                       const void **out_payload, size_t *out_len)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t payload_off;
    size_t payload_len;
    airy_ipc_payload_type_t type;

    if (!buf || len == 0u || !out_type || !out_payload || !out_len)
        return -1;
    *out_type = AIRY_IPC_PT_UNKNOWN;
    *out_payload = NULL;
    *out_len = 0;

    if (airy_ipc_pt_is_framed(buf, len)) {
        if (len < AIRY_IPC_PT_HEADER_SIZE)
            return -1;
        if (p[2] != (uint8_t)AIRY_IPC_PT_VERSION)
            return -1;
        type = (airy_ipc_payload_type_t)ipc_get_u16(p + 4);
        payload_len = (size_t)ipc_get_u32(p + 6);
        payload_off = AIRY_IPC_PT_HEADER_SIZE;
        if (payload_len > len - payload_off)
            return -1;
        *out_type = type;
        *out_payload = (const void *)(p + payload_off);
        *out_len = payload_len;
        return 0;
    }

    /* 无帧头：按内容归类，JSON 正文即 JSON-RPC 负载。 */
    {
        size_t i = 0;

        while (i < len && (p[i] == ' ' || p[i] == '\t' || p[i] == '\n' ||
                           p[i] == '\r'))
            i++;
        if (i == len)
            return -1;
        type = (p[i] == '{' || p[i] == '[') ? AIRY_IPC_PT_JSONRPC
                                            : AIRY_IPC_PT_TEXT;
    }
    *out_type = type;
    *out_payload = buf;
    *out_len = len;
    return 0;
}
