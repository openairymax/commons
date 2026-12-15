// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file checkpoint_save.c
 * @brief AgentRT task checkpoint - save-side JSON serialization and atomic persist.
 */

#include "checkpoint_internal.h"

static void write_json_escaped_str(FILE *fp, const char *str)
{
    if (!str)
        return;
    for (const char *p = str; *p; p++) {
        switch (*p) {
        case '"':
            fputs("\\\"", fp);
            break;
        case '\\':
            fputs("\\\\", fp);
            break;
        case '\n':
            fputs("\\n", fp);
            break;
        case '\r':
            fputs("\\r", fp);
            break;
        case '\t':
            fputs("\\t", fp);
            break;
        default:
            fputc(*p, fp);
            break;
        }
    }
}

/* JSON 字符串值写出机制件：转义串外包引号构成完整 JSON 值，NULL
 * 写出 null 字面量。转义本体复用 write_json_escaped_str。 */
static void write_json_value(FILE *fp, const char *str)
{
    if (!str) {
        fputs("null", fp);
        return;
    }
    fputc('"', fp);
    write_json_escaped_str(fp, str);
    fputc('"', fp);
}

airy_err_t airy_checkpoint_save(airy_task_checkpoint_t *cp)
{
    if (!g_checkpoint_initialized)
        return AIRY_ENOTINIT;
    if (!cp || !cp->task_id[0])
        return AIRY_EINVAL;

    char filepath[MAX_CHECKPOINT_PATH];
    if (build_filepath_with_seq(cp->task_id, cp->sequence_num, filepath, sizeof(filepath)) != 0)
        return AIRY_EINVAL;

    char tmppath[MAX_CHECKPOINT_PATH];
    snprintf(tmppath, sizeof(tmppath), "%s.tmp", filepath);

    FILE *fp = fopen(tmppath, "w");
    if (!fp) {
        airy_mtx_lock(&g_checkpoint_mutex);
        g_checkpoint_stats.failed_checkpoints++;
        airy_mtx_unlock(&g_checkpoint_mutex);
        AIRY_LOG_ERROR("C-L07: Checkpoint: SAVE-FAIL — cannot open file "
                  "path=%s task_id=%s errno=%d",
                  tmppath, cp->task_id, errno);
        return AIRY_EIO;
    }

    char _cp_buf[2048];
    fputs("{\n", fp);
    snprintf(_cp_buf, sizeof(_cp_buf), "  \"version\": %d,\n", CHECKPOINT_VERSION);
    fputs(_cp_buf, fp);
    fputs("  \"task_id\": \"", fp);
    write_json_escaped_str(fp, cp->task_id);
    fputs("\",\n", fp);
    fputs("  \"session_id\": \"", fp);
    write_json_escaped_str(fp, cp->session_id);
    fputs("\",\n", fp);
    snprintf(_cp_buf, sizeof(_cp_buf), "  \"sequence_num\": %lu,\n",
             (unsigned long)cp->sequence_num);
    fputs(_cp_buf, fp);
    snprintf(_cp_buf, sizeof(_cp_buf), "  \"timestamp\": %lu,\n", (unsigned long)cp->timestamp);
    fputs(_cp_buf, fp);
    /* 落盘态恒为 completed：本函数的输出物就是「已完整存档的检查点」，
     * rename 成功后内存态同步置 COMPLETED（:328）。写盘时 cp->state 仍
     * 是入场态（PENDING 等），照抄会把已保存的检查点写坏成 pending，
     * load 回读即与内存终态分叉（CI B&T load_roundtrip 实证）。 */
    fputs("  \"state\": \"completed\",\n", fp);
    snprintf(_cp_buf, sizeof(_cp_buf), "  \"checksum\": %u,\n", cp->checksum);
    fputs(_cp_buf, fp);
    snprintf(_cp_buf, sizeof(_cp_buf), "  \"state_size\": %zu,\n", cp->state_size);
    fputs(_cp_buf, fp);

    fputs("  \"state_json\": ", fp);
    write_json_value(fp, cp->state_json);
    fputs(",\n", fp);

    snprintf(_cp_buf, sizeof(_cp_buf), "  \"completed_count\": %zu,\n", cp->completed_count);
    fputs(_cp_buf, fp);
    snprintf(_cp_buf, sizeof(_cp_buf), "  \"pending_count\": %zu,\n", cp->pending_count);
    fputs(_cp_buf, fp);
    fputs("  \"metadata\": \"", fp);
    write_json_escaped_str(fp, cp->metadata);
    fputs("\"\n", fp);
    fputs("}\n", fp);
    fclose(fp);

    if (airy_file_rename(tmppath, filepath) != 0) {
        unlink(tmppath);
        airy_mtx_lock(&g_checkpoint_mutex);
        g_checkpoint_stats.failed_checkpoints++;
        airy_mtx_unlock(&g_checkpoint_mutex);
        AIRY_LOG_ERROR("C-L07: Checkpoint: SAVE-FAIL — rename failed "
                  "tmp=%s dst=%s task_id=%s errno=%d",
                  tmppath, filepath, cp->task_id, errno);
        return AIRY_EIO;
    }

    airy_mtx_lock(&g_checkpoint_mutex);
    cp->state = CHECKPOINT_STATE_COMPLETED;
    g_checkpoint_stats.successful_checkpoints++;
    g_checkpoint_stats.total_checkpoints++;
    g_checkpoint_stats.last_checkpoint_time = cp->timestamp;

    if (g_checkpoint_stats.total_checkpoints > 0) {
        g_checkpoint_stats.avg_checkpoint_size =
            (g_checkpoint_stats.avg_checkpoint_size * (g_checkpoint_stats.total_checkpoints - 1) +
             cp->state_size) /
            g_checkpoint_stats.total_checkpoints;
    } else {
        g_checkpoint_stats.avg_checkpoint_size = cp->state_size;
    }
    airy_mtx_unlock(&g_checkpoint_mutex);

    AIRY_LOG_DEBUG("C-L07: Checkpoint: SAVE-OK task_id=%s seq=%llu size=%zu", cp->task_id,
              (unsigned long long)cp->sequence_num, cp->state_size);
    return AIRY_SUCCESS;
}
