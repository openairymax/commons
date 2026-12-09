// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file checkpoint_persist.c
 * @brief AgentRT task checkpoint - persistence domain.
 *
 * Handles checkpoint save: file path construction, sequence number
 * parsing, directory scanning for task ids and JSON serialization write.
 */

#include "checkpoint_internal.h"

/* Build the checkpoint file path including the sequence number.
 *
 * v0.1.1 change: file name went from checkpoint_{task_id}.json to
 * checkpoint_{task_id}_{seq}.json so each sequence number is persisted
 * independently instead of overwriting the same file. This is the
 * correctness basis for list/restore_seq - the old format overwrote the
 * file on every save, keeping only 1 checkpoint per task. */
int build_filepath_with_seq(const char *task_id, uint64_t seq, char *buf, size_t size)
{
    if (!task_id || !buf || size == 0)
        return AIRY_ERR_INVALID_PARAM;
    int n = snprintf(buf, size, "%s/%s%s_%llu%s", g_checkpoint_storage_path, CHECKPOINT_FILE_PREFIX,
                     task_id, (unsigned long long)seq, CHECKPOINT_FILE_EXTENSION);
    return (n > 0 && (size_t)n < size) ? 0 : AIRY_ERR_OVERFLOW;
}

static bool cp_parse_seq(const char *mid, size_t sep, size_t mid_len, uint64_t *out_seq)
{
    uint64_t seq = 0;
    for (size_t i = sep; i < mid_len; i++) {
        char c = mid[i];
        if (c < '0' || c > '9')
            return false;
        seq = seq * 10 + (uint64_t)(c - '0');
    }
    *out_seq = seq;
    return true;
}

/* File name format checkpoint_{task_id}_{seq}.json. task_id may itself
 * contain '_', so the sequence number is the trailing segment after the
 * last '_' and must be all digits; task_id is everything before it. This
 * is the single SSoT parser shared by every directory scan below. */
static bool parse_cp_name(const char *name, char *tid, size_t tid_sz, uint64_t *out_seq)
{
    if (!name || !tid || tid_sz == 0 || !out_seq)
        return false;

    const size_t pfx = sizeof(CHECKPOINT_FILE_PREFIX) - 1;
    const size_t sfx = sizeof(CHECKPOINT_FILE_EXTENSION) - 1;
    size_t nlen = strlen(name);
    if (nlen < pfx + sfx + 2)
        return false;
    if (strncmp(name, CHECKPOINT_FILE_PREFIX, pfx) != 0)
        return false;
    if (strcmp(name + nlen - sfx, CHECKPOINT_FILE_EXTENSION) != 0)
        return false;

    const char *mid = name + pfx;
    size_t mid_len = nlen - pfx - sfx;

    size_t sep = mid_len;
    while (sep > 0 && mid[sep - 1] != '_')
        sep--;
    if (sep == 0 || sep == mid_len)
        return false;

    size_t tlen = sep - 1;
    if (tlen == 0 || tlen >= tid_sz)
        return false;

    uint64_t seq = 0;
    if (!cp_parse_seq(mid, sep, mid_len, &seq))
        return false;

    AIRY_MEMCPY(tid, mid, tlen);
    tid[tlen] = '\0';
    *out_seq = seq;
    return true;
}

typedef bool (*cp_entry_fn)(const char *task_id, uint64_t seq, void *ctx);

/* Single directory-scan底座 shared by all collectors: enumerate the
 * checkpoint directory and hand each valid {task_id, seq} to fn. fn
 * returns false to stop early (e.g. on allocation failure). */
static void scan_cp_entries(cp_entry_fn fn, void *ctx)
{
#ifdef _WIN32
    char pattern[MAX_CHECKPOINT_PATH];
    snprintf(pattern, sizeof(pattern), "%s/%s*.json", g_checkpoint_storage_path,
             CHECKPOINT_FILE_PREFIX);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        char tid[128];
        uint64_t seq;
        if (parse_cp_name(fd.cFileName, tid, sizeof(tid), &seq) && !fn(tid, seq, ctx))
            break;
    } while (FindNextFile(h, &fd));
    FindClose(h);
#else
    DIR *dir = opendir(g_checkpoint_storage_path);
    if (!dir)
        return;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        char tid[128];
        uint64_t seq;
        if (parse_cp_name(entry->d_name, tid, sizeof(tid), &seq) && !fn(tid, seq, ctx))
            break;
    }
    closedir(dir);
#endif
}

/* 增长型收集器：SSoT 扩容机制件，seq/id 两个 collector 共用。 */
typedef struct {
    void *items;
    size_t count;
    size_t cap;
    size_t item_size;
} grow_t;

static void *grow_push(grow_t *g)
{
    if (g->count == g->cap) {
        size_t ncap = g->cap ? g->cap * 2 : 16;
        void *ni = AIRY_REALLOC(g->items, ncap * g->item_size);
        if (!ni)
            return NULL;
        g->items = ni;
        g->cap = ncap;
    }
    return (char *)g->items + (g->count++) * g->item_size;
}

typedef struct {
    grow_t buf;
    bool failed;
} id_sink_t;

static bool id_visitor(const char *task_id, uint64_t seq, void *ctx)
{
    id_sink_t *s = (id_sink_t *)ctx;
    (void)seq;
    if (s->failed)
        return false;
    char **base = (char **)s->buf.items;
    for (size_t i = 0; i < s->buf.count; i++) {
        if (strcmp(base[i], task_id) == 0)
            return true;
    }
    char *dup = AIRY_STRDUP(task_id);
    if (!dup) {
        s->failed = true;
        return false;
    }
    char **slot = (char **)grow_push(&s->buf);
    if (!slot) {
        AIRY_FREE(dup);
        s->failed = true;
        return false;
    }
    *slot = dup;
    return true;
}

/* Collect the distinct task_ids that own at least one checkpoint. Returns an
 * AIRY_MALLOC-allocated string array (caller frees each entry plus the
 * array) with *out_count set; returns NULL and *out_count=0 when empty. */
char **collect_task_ids(size_t *out_count)
{
    *out_count = 0;

    id_sink_t s = {{NULL, 0, 0, sizeof(char *)}, false};
    scan_cp_entries(id_visitor, &s);
    if (s.failed) {
        char **base = (char **)s.buf.items;
        for (size_t i = 0; i < s.buf.count; i++)
            AIRY_FREE(base[i]);
        AIRY_FREE(s.buf.items);
        return NULL;
    }
    *out_count = s.buf.count;
    return (char **)s.buf.items;
}

/* 最近序号收集器（O-49 load_latest 用）：对指定 task_id 跟踪最大 seq。 */
typedef struct {
    const char *want_task;
    uint64_t seq;
    bool found;
    bool failed;
} latest_sink_t;

static bool latest_visitor(const char *task_id, uint64_t seq, void *ctx)
{
    latest_sink_t *s = (latest_sink_t *)ctx;
    if (strcmp(task_id, s->want_task) != 0)
        return true;
    if (!s->found || seq > s->seq) {
        s->seq = seq;
        s->found = true;
    }
    return true;
}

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

/* ==================== 加载（读回侧，O-49） ==================== */

/* 整文件读入堆缓冲（调用者 AIRY_FREE）。文件不存在返回 AIRY_ENOENT。 */
static airy_err_t cp_read_file(const char *path, char **out_buf, size_t *out_len)
{
    *out_buf = NULL;
    *out_len = 0;
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return AIRY_ENOENT;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return AIRY_EIO;
    }
    long sz = ftell(fp);
    if (sz < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return AIRY_EIO;
    }
    char *buf = (char *)AIRY_MALLOC((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return AIRY_ENOMEM;
    }
    size_t n = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    if (n == 0 && sz > 0) {
        AIRY_FREE(buf);
        return AIRY_EIO;
    }
    buf[n] = '\0';
    *out_buf = buf;
    *out_len = n;
    return AIRY_SUCCESS;
}

/* 在扁平 save 布局内定位 `"key"`：返回键名后的冒号前位置，未找到返回 NULL。
 * 只做键定位（键名带引号精确匹配，"state" 不会命中 "state_json"）。 */
static const char *cp_find_key(const char *buf, const char *key)
{
    char pat[64];
    if (snprintf(pat, sizeof(pat), "\"%s\"", key) >= (int)sizeof(pat))
        return NULL;
    return strstr(buf, pat);
}

static const char *cp_value_start(const char *buf, const char *key)
{
    const char *p = cp_find_key(buf, key);
    if (!p)
        return NULL;
    p += strlen(key) + 2;
    p = strchr(p, ':');
    if (!p)
        return NULL;
    p++;
    while (*p == ' ' || *p == '\t')
        p++;
    return p;
}

/* 解析 `"key": <无符号整数>`，成功返回 0。 */
static int cp_load_u64(const char *buf, const char *key, uint64_t *out)
{
    const char *p = cp_value_start(buf, key);
    if (!p || *p < '0' || *p > '9')
        return -1;
    uint64_t v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + (uint64_t)(*p - '0');
        p++;
    }
    *out = v;
    return 0;
}

/* 反转义扫描公共体：从已越过开引号的 p 扫描到闭引号，逐字符反转义写入 out
 * （至多写 cap 字节，cap 语义由调用方定以覆盖截断/不截断两种用法，不补 NUL）。
 * 写入字节数记 *out_len，*end 置闭引号位置；遇串尾 NUL 未闭引号返回 -1。 */
static int cp_scan_escaped(const char *p, char *out, size_t cap, size_t *out_len,
                           const char **end)
{
    size_t o = 0;
    while (*p && *p != '"') {
        char c = *p;
        if (c == '\\' && p[1]) {
            p++;
            switch (*p) {
            case '"': c = '"'; break;
            case '\\': c = '\\'; break;
            case 'n': c = '\n'; break;
            case 'r': c = '\r'; break;
            case 't': c = '\t'; break;
            default: c = *p; break;
            }
        }
        if (o < cap)
            out[o++] = c;
        p++;
    }
    if (*p != '"')
        return -1;
    *end = p;
    *out_len = o;
    return 0;
}

/* 解析 `"key": "<escaped>"`（反转义写入 out，超长截断）；null 字面量按空串
 * 处理。成功返回 0，键缺失/格式错返回 -1。 */
static int cp_load_str(const char *buf, const char *key, char *out, size_t out_sz)
{
    const char *p = cp_value_start(buf, key);
    if (!p)
        return -1;
    if (*p == 'n' && strncmp(p, "null", 4) == 0) {
        out[0] = '\0';
        return 0;
    }
    if (*p != '"')
        return -1;
    size_t o = 0;
    const char *end = NULL;
    if (cp_scan_escaped(p + 1, out, out_sz ? out_sz - 1 : 0, &o, &end) != 0)
        return -1;
    out[o] = '\0';
    return 0;
}

/* 解析 `"state_json": "<escaped>"` 到堆缓冲（反转义长度必不超文件长度）。
 * null 字面量产出 NULL。成功返回 0。 */
static int cp_load_state_json(const char *buf, size_t buf_len, char **out)
{
    const char *p = cp_value_start(buf, "state_json");
    *out = NULL;
    if (!p)
        return -1;
    if (*p == 'n' && strncmp(p, "null", 4) == 0)
        return 0;
    if (*p != '"')
        return -1;
    char *sj = (char *)AIRY_MALLOC(buf_len + 1);
    if (!sj)
        return -1;
    /* 反转义长度必不超文件长度，cap 取 SIZE_MAX 等价于不截断。 */
    size_t o = 0;
    const char *end = NULL;
    if (cp_scan_escaped(p + 1, sj, (size_t)-1, &o, &end) != 0) {
        AIRY_FREE(sj);
        return -1;
    }
    sj[o] = '\0';
    *out = sj;
    return 0;
}

airy_err_t airy_checkpoint_load(const char *task_id, uint64_t sequence_num,
                                airy_task_checkpoint_t **out_checkpoint)
{
    if (!g_checkpoint_initialized)
        return AIRY_ENOTINIT;
    if (!task_id || !task_id[0] || !out_checkpoint)
        return AIRY_EINVAL;
    *out_checkpoint = NULL;

    char filepath[MAX_CHECKPOINT_PATH];
    if (build_filepath_with_seq(task_id, sequence_num, filepath, sizeof(filepath)) != 0)
        return AIRY_EINVAL;

    char *buf = NULL;
    size_t blen = 0;
    airy_err_t err = cp_read_file(filepath, &buf, &blen);
    if (err != AIRY_SUCCESS)
        return err;

    /* 逐字段回读（save 侧扁平布局的逆过程）；任一字段缺失即判损坏 */
    uint64_t version = 0, fseq = 0, ts = 0, cksum = 0, ssize = 0, ccount = 0, pcount = 0;
    char tid[128], sid[128], statestr[16], meta[512];
    char *sj = NULL;
    int bad = 0;
    bad |= cp_load_u64(buf, "version", &version);
    bad |= cp_load_str(buf, "task_id", tid, sizeof(tid));
    bad |= cp_load_str(buf, "session_id", sid, sizeof(sid));
    bad |= cp_load_u64(buf, "sequence_num", &fseq);
    bad |= cp_load_u64(buf, "timestamp", &ts);
    bad |= cp_load_str(buf, "state", statestr, sizeof(statestr));
    bad |= cp_load_u64(buf, "checksum", &cksum);
    bad |= cp_load_u64(buf, "state_size", &ssize);
    bad |= cp_load_u64(buf, "completed_count", &ccount);
    bad |= cp_load_u64(buf, "pending_count", &pcount);
    bad |= cp_load_str(buf, "metadata", meta, sizeof(meta));
    bad |= cp_load_state_json(buf, blen, &sj);
    AIRY_FREE(buf);
    if (bad) {
        AIRY_FREE(sj);
        AIRY_LOG_WARN("C-L07: Checkpoint: LOAD-FAIL — malformed file task_id=%s seq=%llu",
                      task_id, (unsigned long long)sequence_num);
        return AIRY_ERR_CHECKSUM;
    }
    if (version != CHECKPOINT_VERSION) {
        AIRY_FREE(sj);
        AIRY_LOG_WARN("C-L07: Checkpoint: LOAD-FAIL — version mismatch got=%llu want=%d",
                      (unsigned long long)version, CHECKPOINT_VERSION);
        return AIRY_ERR_CHECKSUM;
    }

    /* 读回侧强校验：checksum 与 state_size 必须与内容一致 */
    size_t sj_len = sj ? strlen(sj) : 0;
    if ((uint64_t)calculate_checksum(sj, sj_len) != cksum || (uint64_t)sj_len != ssize) {
        AIRY_FREE(sj);
        AIRY_LOG_WARN("C-L07: Checkpoint: LOAD-FAIL — checksum/size mismatch "
                      "task_id=%s seq=%llu",
                      task_id, (unsigned long long)sequence_num);
        return AIRY_ERR_CHECKSUM;
    }

    airy_task_checkpoint_t *cp = (airy_task_checkpoint_t *)AIRY_CALLOC(
        1, sizeof(airy_task_checkpoint_t));
    if (!cp) {
        AIRY_FREE(sj);
        return AIRY_ENOMEM;
    }
    AIRY_STRNCPY_TERM(cp->task_id, tid, sizeof(cp->task_id));
    AIRY_STRNCPY_TERM(cp->session_id, sid, sizeof(cp->session_id));
    cp->sequence_num = fseq;
    cp->timestamp = ts;
    cp->state_json = sj;
    cp->state_size = sj_len;
    /* save 侧只落盘 completed/pending 的计数（不含节点列表），数组无从
     * 重建，按 destroy 的 NULL 数组约定保留计数（信息性元数据）。 */
    cp->completed_count = ccount;
    cp->pending_count = pcount;
    cp->state = (strcmp(statestr, "completed") == 0)   ? CHECKPOINT_STATE_COMPLETED
                : (strcmp(statestr, "failed") == 0)    ? CHECKPOINT_STATE_FAILED
                : (strcmp(statestr, "pending") == 0)   ? CHECKPOINT_STATE_PENDING
                                                       : CHECKPOINT_STATE_INVALID;
    cp->checksum = (uint32_t)cksum;
    AIRY_STRNCPY_TERM(cp->metadata, meta, sizeof(cp->metadata));

    *out_checkpoint = cp;
    AIRY_LOG_DEBUG("C-L07: Checkpoint: LOAD-OK task_id=%s seq=%llu size=%zu", cp->task_id,
                   (unsigned long long)cp->sequence_num, cp->state_size);
    return AIRY_SUCCESS;
}

airy_err_t airy_checkpoint_load_latest(const char *task_id,
                                       airy_task_checkpoint_t **out_checkpoint)
{
    if (!g_checkpoint_initialized)
        return AIRY_ENOTINIT;
    if (!task_id || !task_id[0] || !out_checkpoint)
        return AIRY_EINVAL;
    *out_checkpoint = NULL;

    /* 目录扫描取该任务的最大 seq（复用 scan_cp_entries 单一 SSoT 底座） */
    latest_sink_t sink = {task_id, 0, false};
    scan_cp_entries(latest_visitor, &sink);
    if (sink.failed)
        return AIRY_EIO;
    if (!sink.found)
        return AIRY_ENOENT;
    return airy_checkpoint_load(task_id, sink.seq, out_checkpoint);
}
