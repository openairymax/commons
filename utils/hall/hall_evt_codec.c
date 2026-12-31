// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file hall_evt_codec.c
 * @brief 任务大厅事件 JSON 组装与字符串转义（写侧编码件）。
 */

#include "hall_event.h"

#include <stdio.h>
#include <string.h>

#define EVT_SCHEMA "task-file-v1"
#define EVT_OWNER  "cognition"

static const char g_esc_ch[256][3] = {
    ['\n'] = "\\n", ['\r'] = "\\r", ['\t'] = "\\t", ['"'] = "\\\"", ['\\'] = "\\\\"
};

static int evt_json_esc(const char *in, char *out, size_t cap)
{
    if (!in || !out || !cap)
        return -1;
    size_t j = 0;
    for (size_t i = 0; in[i]; i++) {
        unsigned char c = (unsigned char)in[i];
        const char *esc = g_esc_ch[c];
        if (esc[0]) {
            if (j + 2 >= cap)
                return -1;
            out[j++] = esc[0];
            out[j++] = esc[1];
            continue;
        }
        if (c < 0x20) {
            if (j + 6 >= cap)
                return -1;
            int n = snprintf(out + j, cap - j, "\\u%04x", c);
            if (n != 6)
                return -1;
            j += (size_t)n;
            continue;
        }
        if (j + 1 >= cap)
            return -1;
        out[j++] = (char)c;
    }
    out[j] = '\0';
    return 0;
}

typedef struct {
    char id[HALL_EVT_ID_MAX * 2];
    char tenant[256];
    char task[256];
    char category[256];
    char node[256];
    char owner[128];
    char prev[HALL_EVT_ID_MAX * 2];
} evt_esc_t;

static int evt_esc_all(const hall_evt_t *evt, const char *id, evt_esc_t *e)
{
    const char *node = evt->node ? evt->node : "";
    const char *owner = (evt->owner && evt->owner[0]) ? evt->owner : EVT_OWNER;
    const char *prev = evt->prev ? evt->prev : "";
    const char *src[7] = {id, evt->tenant, evt->task, evt->category, node, owner, prev};
    char *dst[7] = {e->id, e->tenant, e->task, e->category, e->node, e->owner, e->prev};
    const size_t cap[7] = {sizeof(e->id),  sizeof(e->tenant), sizeof(e->task), sizeof(e->category),
                           sizeof(e->node), sizeof(e->owner),  sizeof(e->prev)};
    for (size_t i = 0; i < 7; i++) {
        if (evt_json_esc(src[i], dst[i], cap[i]) != 0)
            return -1;
    }
    return 0;
}

int hall_evt_build(const hall_evt_t *evt, char *out, size_t out_sz)
{
    if (!out || out_sz == 0 || !evt || !evt->content)
        return -1;
    char id[HALL_EVT_ID_MAX];
    if (hall_evt_name(id, sizeof(id), evt) != 0)
        return -1;
    evt_esc_t e;
    if (evt_esc_all(evt, id, &e) != 0)
        return -1;
    int n = snprintf(out, out_sz,
                     "{\"file\":{\"id\":\"%s\",\"category\":\"%s\",\"schema\":\"%s\","
                     "\"tenant_id\":\"%s\",\"task_id\":\"%s\",\"node_id\":\"%s\","
                     "\"ts_utc\":\"%s\",\"seq\":%u,\"gseq\":%llu,\"prev_file\":\"%s\"},"
                     "\"access\":{\"owner_role\":\"%s\",\"write_roles\":%s,"
                     "\"read_roles\":[\"cognition\"]},\"content\":%s}",
                     e.id, e.category, EVT_SCHEMA, e.tenant, e.task, e.node, evt->ts_utc,
                     evt->seq, evt->gseq, e.prev, e.owner,
                     hall_roles_of(evt->category), evt->content);
    return (n < 0 || (size_t)n >= out_sz) ? -1 : 0;
}
