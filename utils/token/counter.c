// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file counter.c
 * @brief Token counter implementation.
 *
 * Implements token counting and budget management:
 * - Character-level heuristic approximation (word/CJK/punctuation tokenization)
 * - Tokenizer family coefficient adjustment (generic/bpe/spm/uniform)
 * - Batch counting and truncation
 * - Thread-safe counter operations
 *
 * @note This implementation uses a lightweight character heuristic, not a
 * full BPE encoder. For high-precision production needs, consider
 * integrating TikToken or an equivalent library.
 */

#include "../../platform/include/platform.h"
#include "token.h"
#include "token_standard.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../memory/airy_memory.h"
#include "../string/string_compat.h"
#include "error.h"

#define MAX_FAMILY_NAME 16

/**
 * @brief Token counter internal structure.
 */
struct airy_token_counter {
    char family[MAX_FAMILY_NAME];
    airy_token_model_t type;
    airy_mtx_t mutex;
    size_t total_count;
    uint64_t request_count;
    size_t max_token_length;
};

static int family_lookup(const char *name, airy_token_model_t *out)
{
    static const struct {
        const char *name;
        airy_token_model_t type;
    } table[] = {
        {"generic", AIRY_TOKEN_MODEL_GENERIC},
        {"bpe", AIRY_TOKEN_MODEL_BPE},
        {"spm", AIRY_TOKEN_MODEL_SPM},
        {"uniform", AIRY_TOKEN_MODEL_UNIFORM},
    };

    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) {
        if (strcmp(name, table[i].name) == 0) {
            *out = table[i].type;
            return 0;
        }
    }
    return -1;
}

static size_t count_tok_family(airy_token_model_t type, const char *text,
                                     size_t length)
{
    airy_token_config_t config = AIRY_TOKEN_CONFIG_DEFAULT;

    config.model_type = type;
    /* 族系数只在 ACCURATE 路径生效（ACCURATE/ESTIMATE 互斥）；声明了具体族
     * 就切到 ACCURATE，未声明族保持启发式估计。 */
    if (type != AIRY_TOKEN_MODEL_GENERIC) {
        config.flags = AIRY_TOKEN_FLAG_ACCURATE;
    }

    return airy_token_standard_count(text, length, &config);
}

airy_token_counter_t *airy_token_counter_create(const char *family_name)
{
    if (!family_name) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    airy_token_model_t type;
    if (family_lookup(family_name, &type) != 0) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "unknown token family");
    }

    airy_token_counter_t *counter =
        (airy_token_counter_t *)AIRY_MALLOC(sizeof(airy_token_counter_t));
    if (!counter) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }

    AIRY_MEMSET(counter, 0, sizeof(airy_token_counter_t));

    AIRY_STRNCPY_TERM(counter->family, family_name, MAX_FAMILY_NAME);
    counter->family[MAX_FAMILY_NAME - 1] = '\0';
    counter->type = type;

    if (airy_mtx_init(&counter->mutex) != 0) {
        AIRY_FREE(counter);
        AIRY_ERROR_NULL(AIRY_ERR_OVERFLOW, "limit exceeded");
    }

    counter->total_count = 0;
    counter->request_count = 0;
    counter->max_token_length = 128 * 1024;

    return counter;
}

void airy_token_counter_destroy(airy_token_counter_t *counter)
{
    if (!counter) {
        return;
    }

    airy_mtx_destroy(&counter->mutex);
    AIRY_FREE(counter);
}

size_t airy_token_counter_count(airy_token_counter_t *counter, const char *text)
{
    if (!counter || !text) {
        return (size_t)-1;
    }

    size_t length = strlen(text);
    if (length == 0) {
        return 0;
    }

    airy_mtx_lock(&counter->mutex);

    size_t token_count = count_tok_family(counter->type, text, length);
    counter->total_count += token_count;
    counter->request_count++;

    airy_mtx_unlock(&counter->mutex);

    return token_count;
}

size_t airy_token_counter_count_batch(airy_token_counter_t *counter, const char **texts,
                                      size_t count, size_t *out_counts)
{
    if (!counter || !texts || !out_counts) {
        return (size_t)-1;
    }

    airy_mtx_lock(&counter->mutex);

    size_t total = 0;
    for (size_t i = 0; i < count; i++) {
        if (texts[i]) {
            size_t len = strlen(texts[i]);
            out_counts[i] = count_tok_family(counter->type, texts[i], len);
            total += out_counts[i];
        } else {
            out_counts[i] = 0;
        }
    }

    counter->total_count += total;
    counter->request_count += count;

    airy_mtx_unlock(&counter->mutex);

    return 0;
}

/* 截断切点吸附到 UTF-8 字符边界（CJK-R，0.1.21 P2）：按字节比例切割
 * 会把多字节字符拦腰切断，产出非法 UTF-8。切点前回退/后前进至多 3 步
 * （UTF-8 序列最长 4 字节），pos 边界保护保证非法输入不越界。 */
static size_t utf8_snap_back(const char *s, size_t pos)
{
    int step = 0;

    while (pos > 0 && step < 3 && ((unsigned char)s[pos] & 0xC0) == 0x80) {
        pos--;
        step++;
    }
    return pos;
}

static size_t utf8_snap_fwd(const char *s, size_t len, size_t pos)
{
    int step = 0;

    while (pos < len && step < 3 && ((unsigned char)s[pos] & 0xC0) == 0x80) {
        pos++;
        step++;
    }
    return pos;
}

/* 默认：保留头部并追加省略号（切点吸附 UTF-8 边界）。 */
static char *trunc_keep_head(const char *text, size_t target_chars)
{
    target_chars = utf8_snap_back(text, target_chars);
    char *result = AIRY_MALLOC(target_chars + 4);
    if (result) {
        __builtin_memcpy(result, text, target_chars);
        result[target_chars] = '\0';
        snprintf(result + target_chars, 4, "...");
    }
    return result;
}

char *airy_token_counter_truncate(airy_token_counter_t *counter, const char *text,
                                  size_t max_tokens, const char *side)
{
    if (!counter || !text || max_tokens == 0) {
        AIRY_ERROR_NULL(AIRY_ERR_OVERFLOW, "limit exceeded");
    }

    size_t length = strlen(text);
    if (length == 0) {
        return AIRY_STRDUP("");
    }

    airy_mtx_lock(&counter->mutex);

    size_t current_tokens = count_tok_family(counter->type, text, length);

    if (current_tokens <= max_tokens) {
        airy_mtx_unlock(&counter->mutex);
        return AIRY_STRDUP(text);
    }

    size_t target_chars = (length * max_tokens) / current_tokens;
    if (target_chars > length) {
        target_chars = length;
    }

    char *result = NULL;

    if (side && strcmp(side, "left") == 0) {
        /* 尾段起点向后吸附 UTF-8 边界：禁止从多字节字符中间开始保留。 */
        size_t tail_from = utf8_snap_fwd(text, length, length - target_chars);
        size_t keep = length - tail_from;
        result = AIRY_MALLOC(keep + 4);
        if (result) {
            __builtin_memcpy(result, text + tail_from, keep);
            result[keep] = '\0';
            snprintf(result + keep, 4, "...");
        }
    } else if (side && strcmp(side, "middle") == 0) {
        /* 头段终点向前吸附、尾段起点向后吸附（CJK-R）；先判容量再取余
         * 量，避免极小 target 下 remaining_space 无符号下溢导致越界写。 */
        size_t half = utf8_snap_back(text, target_chars / 2);
        size_t tail_from = utf8_snap_fwd(text, length, length - (target_chars - half));
        size_t tail_len = length - tail_from;
        size_t used = half + 15; /* "...[truncated]..." 占位长度 */
        result = AIRY_MALLOC(target_chars + 8);
        if (!result) {
            airy_mtx_unlock(&counter->mutex);
            return NULL;
        }
        __builtin_memcpy(result, text, half);
        result[half] = '\0';
        snprintf(result + half, target_chars + 8 - half, "...[truncated]...");
        if (used + 1 <= target_chars + 8 && tail_len > 0) {
            size_t room = target_chars + 8 - used - 1; /* 留 1 字节给 NUL */
            /* 余量耗尽时截尾终点吸附回字符边界：宁可整字符放弃，
             * 不可在多字节字符腰上结束（否则结果仍是非法 UTF-8）。 */
            size_t copy_end = utf8_snap_back(text, tail_from +
                                             (tail_len < room ? tail_len : room));
            size_t copy_len = copy_end > tail_from ? copy_end - tail_from : 0;
            if (copy_len > 0) {
                __builtin_memcpy(result + used, text + tail_from, copy_len);
                result[used + copy_len] = '\0';
            }
        }
    } else {
        result = trunc_keep_head(text, target_chars);
    }

    airy_mtx_unlock(&counter->mutex);

    return result;
}
