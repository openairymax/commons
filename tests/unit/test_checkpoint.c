// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_checkpoint.c
 * @brief 任务检查点读回件单元测试（O-49）：参数校验、save→load 往返
 *        字段一致、损坏/篡改文件拒载（ERR_CHECKSUM）、多版本目录取
 *        最大序号（数值序而非字典序）。
 */

#include "checkpoint.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TEST_ASSERT(condition, message)              \
    do {                                             \
        if (!(condition)) {                          \
            fprintf(stderr, "✗FAIL: %s\n", message); \
            return 1;                                \
        }                                            \
    } while (0)

static int passed_tests = 0;
static int failed_tests = 0;

static char g_dir[256]; /* 本进程专属检查点目录 */

/* 构造 <dir>/checkpoint_<task>_<seq>.json 落盘路径（与仓内文件名 SSoT
 * checkpoint_{task_id}_{seq}.json 一致）。 */
static void build_path(char *buf, size_t size, const char *task, unsigned long long seq)
{
    snprintf(buf, size, "%s/checkpoint_%s_%llu.json", g_dir, task, seq);
}

/* 读取整个文件到堆缓冲；调用方 AIRY_FREE 释放。失败返回 NULL。 */
static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long n = ftell(f);
    if (n < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        fclose(f);
        free(buf);
        return NULL;
    }
    fclose(f);
    buf[n] = '\0';
    return buf;
}

static int write_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    size_t n = strlen(content);
    int rc = fwrite(content, 1, n, f) == n ? 0 : -1;
    fclose(f);
    return rc;
}

/* 在已保存文件内把 "key": <数字> 的首位数字递增（必改变数值且等长，
 * 不破坏布局）；成功返回 0。 */
static int bump_u64_key(const char *path, const char *key)
{
    char *buf = read_file(path);
    if (!buf)
        return -1;
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    char *p = strstr(buf, pat);
    if (!p) {
        free(buf);
        return -1;
    }
    p += strlen(pat);
    while (*p == ' ')
        p++;
    if (*p < '0' || *p > '9') {
        free(buf);
        return -1;
    }
    *p = (*p == '9') ? '0' : (char)(*p + 1);
    int rc = write_file(path, buf);
    free(buf);
    return rc;
}

/* 递归清理测试目录（布局扁平：仅一层检查点文件）。 */
static void remove_dir(const char *path)
{
    DIR *d = opendir(path);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        char child[512];
        snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
        unlink(child);
    }
    closedir(d);
    rmdir(path);
}

/* 未初始化即读：必须 ENOTINIT 而非崩溃；init 后参数非法面逐项 EINVAL。 */
static int test_load_arg_validation(void)
{
    airy_task_checkpoint_t *cp = NULL;

    /* 冷启动（进程内未 init）：读回接口直接拒绝 */
    airy_checkpoint_shutdown();
    TEST_ASSERT(airy_checkpoint_load("t", 1, &cp) == AIRY_ENOTINIT,
                "未初始化 load 应返回 ENOTINIT");
    TEST_ASSERT(airy_checkpoint_load_latest("t", &cp) == AIRY_ENOTINIT,
                "未初始化 load_latest 应返回 ENOTINIT");

    snprintf(g_dir, sizeof(g_dir), "/tmp/airy_ckpt_test_%d", (int)getpid());
    remove_dir(g_dir);
    TEST_ASSERT(mkdir(g_dir, 0700) == 0, "测试目录应创建成功");
    TEST_ASSERT(airy_checkpoint_init(g_dir) == AIRY_SUCCESS, "init 应成功");

    TEST_ASSERT(airy_checkpoint_load(NULL, 1, &cp) == AIRY_EINVAL,
                "task_id=NULL 应 EINVAL");
    TEST_ASSERT(airy_checkpoint_load("", 1, &cp) == AIRY_EINVAL,
                "task_id 空串应 EINVAL");
    TEST_ASSERT(airy_checkpoint_load("t", 1, NULL) == AIRY_EINVAL,
                "out=NULL 应 EINVAL");
    TEST_ASSERT(airy_checkpoint_load_latest(NULL, &cp) == AIRY_EINVAL,
                "load_latest task_id=NULL 应 EINVAL");
    TEST_ASSERT(airy_checkpoint_load_latest("", &cp) == AIRY_EINVAL,
                "load_latest task_id 空串应 EINVAL");
    TEST_ASSERT(airy_checkpoint_load_latest("t", NULL) == AIRY_EINVAL,
                "load_latest out=NULL 应 EINVAL");
    return 0;
}

/* save→load 往返：落盘字段与内存态逐项一致；缺文件返回 ENOENT。 */
static int test_load_roundtrip(void)
{
    const char *state = "{\"plan\":\"alpha\",\"step\":2}";
    airy_task_checkpoint_t *cp = NULL;

    TEST_ASSERT(airy_checkpoint_create("ld_rt", "sess_rt", 3, state, NULL, 0,
                                       NULL, 0, &cp) == AIRY_SUCCESS,
                "create 应成功");
    TEST_ASSERT(cp != NULL && cp->state == CHECKPOINT_STATE_PENDING,
                "新建检查点应为 PENDING");
    TEST_ASSERT(cp->checksum != 0, "create 应计算 CRC32 校验和");

    TEST_ASSERT(airy_checkpoint_save(cp) == AIRY_SUCCESS, "save 应成功");
    TEST_ASSERT(cp->state == CHECKPOINT_STATE_COMPLETED,
                "save 后检查点应为 COMPLETED");

    airy_task_checkpoint_t *ld = NULL;
    TEST_ASSERT(airy_checkpoint_load("ld_rt", 3, &ld) == AIRY_SUCCESS,
                "load 已保存序号应成功");
    TEST_ASSERT(ld != NULL, "load 成功应产出检查点对象");
    TEST_ASSERT(strcmp(ld->task_id, "ld_rt") == 0, "task_id 应一致");
    TEST_ASSERT(strcmp(ld->session_id, "sess_rt") == 0, "session_id 应一致");
    TEST_ASSERT(ld->sequence_num == 3, "sequence_num 应一致");
    TEST_ASSERT(ld->state == CHECKPOINT_STATE_COMPLETED, "落盘态应为 COMPLETED");
    TEST_ASSERT(ld->state_json != NULL &&
                    strcmp(ld->state_json, state) == 0,
                "state_json 应原文回读");
    TEST_ASSERT(ld->state_size == strlen(state), "state_size 应与正文一致");
    TEST_ASSERT(ld->checksum == cp->checksum, "回读校验和应与保存一致");
    TEST_ASSERT(ld->completed_count == 0 && ld->completed_nodes == NULL,
                "空完成列表回读应为空");
    TEST_ASSERT(ld->pending_count == 0 && ld->pending_nodes == NULL,
                "空待办列表回读应为空");
    TEST_ASSERT(ld->metadata[0] == '\0', "无元数据应回读空串");
    TEST_ASSERT(airy_checkpoint_destroy(ld) == AIRY_SUCCESS, "destroy 应成功");

    TEST_ASSERT(airy_checkpoint_load("ld_rt", 9, &ld) == AIRY_ENOENT,
                "未保存序号应 ENOENT");
    TEST_ASSERT(airy_checkpoint_destroy(cp) == AIRY_SUCCESS, "destroy 应成功");
    return 0;
}

/* 损坏拒载：校验和篡改、版本不符、内容残缺均判 ERR_CHECKSUM。 */
static int test_load_rejects_corrupt(void)
{
    airy_task_checkpoint_t *cp = NULL;
    char path[512];
    build_path(path, sizeof(path), "ld_cor", 5);

    TEST_ASSERT(airy_checkpoint_create("ld_cor", "s", 5, "{\"a\":1}", NULL, 0,
                                       NULL, 0, &cp) == AIRY_SUCCESS,
                "create 应成功");
    TEST_ASSERT(airy_checkpoint_save(cp) == AIRY_SUCCESS, "save 应成功");
    TEST_ASSERT(airy_checkpoint_destroy(cp) == AIRY_SUCCESS, "destroy 应成功");

    char *orig = read_file(path);
    TEST_ASSERT(orig != NULL, "已保存文件应可读取");

    /* 篡改 checksum 字段：与正文重算值不再一致 → 拒载 */
    TEST_ASSERT(bump_u64_key(path, "checksum") == 0, "checksum 篡改应生效");
    TEST_ASSERT(airy_checkpoint_load("ld_cor", 5, &cp) == AIRY_ERR_CHECKSUM,
                "校验和不一致应 ERR_CHECKSUM");

    /* 还原后应可重新载入（篡改确为致因） */
    TEST_ASSERT(write_file(path, orig) == 0, "还原应生效");
    TEST_ASSERT(airy_checkpoint_load("ld_cor", 5, &cp) == AIRY_SUCCESS,
                "还原后应可重新载入");
    TEST_ASSERT(airy_checkpoint_destroy(cp) == AIRY_SUCCESS, "destroy 应成功");

    /* 篡改 version 字段：版本不符 → 拒载 */
    TEST_ASSERT(bump_u64_key(path, "version") == 0, "version 篡改应生效");
    TEST_ASSERT(airy_checkpoint_load("ld_cor", 5, &cp) == AIRY_ERR_CHECKSUM,
                "版本不符应 ERR_CHECKSUM");

    /* 内容残缺（缺全部字段）：按损坏处理而非崩溃 */
    TEST_ASSERT(write_file(path, "not-a-checkpoint") == 0,
                "写入残缺文件应生效");
    TEST_ASSERT(airy_checkpoint_load("ld_cor", 5, &cp) == AIRY_ERR_CHECKSUM,
                "残缺文件应 ERR_CHECKSUM");
    free(orig);
    return 0;
}

/* 多版本目录取最新：按序号数值最大者（seq 10 > 2，非字典序）。 */
static int test_load_latest(void)
{
    airy_task_checkpoint_t *cp = NULL;

    TEST_ASSERT(airy_checkpoint_create("lat_t", "s", 2, "{\"gen\":2}", NULL, 0,
                                       NULL, 0, &cp) == AIRY_SUCCESS,
                "create seq2 应成功");
    TEST_ASSERT(airy_checkpoint_save(cp) == AIRY_SUCCESS, "save seq2 应成功");
    TEST_ASSERT(airy_checkpoint_destroy(cp) == AIRY_SUCCESS, "destroy 应成功");
    TEST_ASSERT(airy_checkpoint_create("lat_t", "s", 10, "{\"gen\":10}",
                                       NULL, 0, NULL, 0, &cp) == AIRY_SUCCESS,
                "create seq10 应成功");
    TEST_ASSERT(airy_checkpoint_save(cp) == AIRY_SUCCESS, "save seq10 应成功");
    TEST_ASSERT(airy_checkpoint_destroy(cp) == AIRY_SUCCESS, "destroy 应成功");

    airy_task_checkpoint_t *ld = NULL;
    TEST_ASSERT(airy_checkpoint_load_latest("lat_t", &ld) == AIRY_SUCCESS,
                "load_latest 应成功");
    TEST_ASSERT(ld != NULL && ld->sequence_num == 10,
                "应取最大序号 10（数值序）");
    TEST_ASSERT(ld->state_json != NULL &&
                    strcmp(ld->state_json, "{\"gen\":10}") == 0,
                "取到应是 seq10 的正文");
    TEST_ASSERT(airy_checkpoint_destroy(ld) == AIRY_SUCCESS, "destroy 应成功");

    /* 目录内无该任务的任何检查点 → ENOENT（其他任务文件不干扰） */
    TEST_ASSERT(airy_checkpoint_load_latest("ghost", &ld) == AIRY_ENOENT,
                "无检查点任务应 ENOENT");

    TEST_ASSERT(airy_checkpoint_shutdown() == AIRY_SUCCESS, "shutdown 应成功");
    remove_dir(g_dir);
    return 0;
}

int main(void)
{
    struct {
        const char *name;
        int (*fn)(void);
    } tests[] = {
        {"load_arg_validation", test_load_arg_validation},
        {"load_roundtrip", test_load_roundtrip},
        {"load_rejects_corrupt", test_load_rejects_corrupt},
        {"load_latest", test_load_latest},
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        printf("🧪 Running %s...\n", tests[i].name);
        if (tests[i].fn() != 0) {
            fprintf(stderr, "✗Test failed: %s\n", tests[i].name);
            failed_tests++;
        } else {
            printf("✔PASS: %s\n", tests[i].name);
            passed_tests++;
        }
    }
    printf("\n结果: %d 通过, %d 失败\n", passed_tests, failed_tests);
    return failed_tests == 0 ? 0 : 1;
}
