// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file handler_i18n.c
 * @brief 统一错误处理的国际化域：语言选择、i18n 目录注册与多语言错误链
 *        JSON 序列化。自 handler.c 拆出以收敛单文件行数（2026-12-14）。
 */

#include "error.h"
#include "error_catalog_internal.h"
#include "logging.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "airy_memory.h"
#include "string_compat.h"

static airy_language_t g_current_language = AIRY_LANG_EN_US;

static airy_err_i18n_entry_t *g_i18n_entries = NULL;
static size_t g_i18n_entry_count = 0;

airy_err_t airy_err_set_language(airy_language_t lang)
{
    if ((int)lang < 0 || (int)lang > 7) {
        return AIRY_ERR_INVALID_PARAM;
    }

    g_current_language = lang;
    return AIRY_OK;
}

airy_language_t airy_err_get_language(void)
{
    return g_current_language;
}

const char *airy_err_str_i18n(airy_err_t code, airy_language_t lang)
{
    airy_language_t use_lang = lang;
    if ((int)lang < 0) {
        use_lang = g_current_language;
    }

    if ((int)use_lang < 0 || (int)use_lang > 7) {
        use_lang = AIRY_LANG_EN_US;
    }

    /* S-1 收敛（2026-08-14）：与 airy_err_str 一致，输入码经 AIRY_ERR_NEG
     * 归一（正幅值宏取负），保证宏/返回值双视角均命中同一描述。 */
    airy_err_t norm = AIRY_ERR_NEG(code);

    for (size_t i = 0; i < g_i18n_entry_count; i++) {
        if (g_i18n_entries[i].error_code == norm) {
            const char *desc = g_i18n_entries[i].descriptions[use_lang];
            if (desc != NULL) {
                return desc;
            }
        }
    }

    const error_info_t *info = airy_err_find(norm);
    if (info != NULL) {
        switch (use_lang) {
        case AIRY_LANG_ZH_CN:
            return info->description_zh_cn ? info->description_zh_cn : info->description_en;
        default:
            return info->description_en;
        }
    }

    return airy_err_str(code);
}

airy_err_t airy_err_register_i18n(const airy_err_i18n_entry_t *entries, size_t count)
{

    if (entries == NULL || count == 0) {
        return AIRY_ERR_INVALID_PARAM;
    }

    if (g_i18n_entries != NULL) {
        AIRY_FREE(g_i18n_entries);
        g_i18n_entries = NULL;
        g_i18n_entry_count = 0;
    }

    g_i18n_entries = airy_malloc_array(count, sizeof(airy_err_i18n_entry_t));
    if (g_i18n_entries == NULL) {
        return AIRY_ERR_OUT_OF_MEMORY;
    }

    __builtin_memcpy(g_i18n_entries, entries, count * sizeof(airy_err_i18n_entry_t));
    g_i18n_entry_count = count;

    return AIRY_OK;
}

/* 推进 snprintf 偏移；负数或截断都收敛到 buf_size（后续不再追加）。 */
static size_t json_off_advance(int n, size_t offset, size_t buf_size)
{
    if (n < 0)
        return buf_size;
    if ((size_t)n >= buf_size - offset)
        return buf_size;
    return offset + (size_t)n;
}

/* 转义 JSON 字符串中的引号与反斜杠，结果始终以 NUL 结尾。 */
static void json_escape_into(char *dst, size_t dst_size, const char *msg)
{
    size_t k = 0;
    for (size_t j = 0; j < strlen(msg) && k < dst_size - 1; j++) {
        if (msg[j] == '"' || msg[j] == '\\')
            dst[k++] = '\\';
        dst[k++] = msg[j];
    }
    dst[dst_size - 1] = '\0';
}

char *airy_err_chain_to_json_i18n(const airy_err_chain_t *chain, airy_language_t lang)
{

    if (!chain) {
        return AIRY_STRDUP("{\"error\": \"null\"}");
    }

    airy_language_t use_lang = lang;
    if ((int)lang < 0) {
        use_lang = g_current_language;
    }

    size_t buf_size = 4096;
    char *buf = (char *)AIRY_MALLOC(buf_size);
    if (!buf) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    size_t offset = 0;
    int n = snprintf(buf, buf_size,
                     "{\"code\": %d, \"message\": \"%s\", \"depth\": %d, \"contexts\": [",
                     chain->code, airy_err_str_i18n(chain->code, use_lang), chain->depth);
    /* snprintf returns the number of chars "that would have been written",
     * possibly >= remaining space; offset must always stay <= buf_size,
     * otherwise buf_size - offset underflows and writes out of bounds
     * (same protection pattern as AIRY_REPORT_APPEND in resource_guard.c). */
    if (n < 0) {
        offset = buf_size;
    } else if ((size_t)n >= buf_size) {
        offset = buf_size;
    } else {
        offset = (size_t)n;
    }

    for (int i = 0; i < chain->depth && offset < buf_size; i++) {
        const airy_err_context_entry_t *ctx = &chain->contexts[i];

        char escaped_msg[2048] = {0};
        json_escape_into(escaped_msg, sizeof(escaped_msg), ctx->message ? ctx->message : "");

        n = snprintf(buf + offset, buf_size - offset,
                     "%s{\"file\": \"%s\", \"line\": %d, \"function\": \"%s\", \"code\": %d, "
                     "\"message\": \"%s\"}",
                     i > 0 ? ", " : "", ctx->file ? ctx->file : "", ctx->line,
                     ctx->function ? ctx->function : "", ctx->error_code, escaped_msg);
        offset = json_off_advance(n, offset, buf_size);
    }

    if (offset < buf_size) {
        n = snprintf(buf + offset, buf_size - offset, "]}");
        offset = json_off_advance(n, offset, buf_size);
    }

    buf[buf_size - 1] = '\0';

    return buf;
}
