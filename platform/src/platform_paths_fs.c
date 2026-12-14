// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_paths_fs.c
 * @brief AIRY_HOME 路径体系的文件系统副作用域：
 *        目录创建（mkdir -p）、陈旧 tmp 清理与环境变量回写。
 *
 * 由 platform_paths.c 按「纯解析 / 建目录」职责拆出（G24 单文件行数收敛）。
 * 解析结果一律经平台公共访问器取得，本文件不持有路径状态。
 */

#include "platform_internal.h"
#include "airy_dirent.h"

/* stat 类型/调用按平台封装（文件级，所有平台可见）：
 * Windows 用 struct _stat + _stat()（MSVC 无 POSIX struct stat），
 * POSIX 用 struct stat + stat()。 */
#if defined(_WIN32)
#define PLATFORM_STAT_STRUCT struct _stat
#define PLATFORM_STAT(p, st) _stat((p), (st))
/* Windows 无 lstat；_stat 不跟随 reparse point 的语义差异在删除场景可接受，
 * 且 remove() 删除的是链接本身。 */
#define PLATFORM_LSTAT(p, st) _stat((p), (st))
#else
#define PLATFORM_STAT_STRUCT struct stat
#define PLATFORM_STAT(p, st) stat((p), (st))
/* 目录树删除必须用 lstat：stat 会跟随软链，把链外目录当作本树子树递归
 * 删除，造成越界删除。 */
#define PLATFORM_LSTAT(p, st) lstat((p), (st))
#endif

/* 创建末级目录：EEXIST 视为成功。 */
static int paths_mkdir(const char *tmp)
{
#if AIRY_PLATFORM_WINDOWS
    if (_mkdir(tmp) != 0 && errno != EEXIST)
        return -1;
#else
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST)
        return -1;
#endif
    return 0;
}

static int paths_mkdir_p(const char *path)
{
    if (!path || path[0] == '\0')
        return AIRY_ERR_INVALID_PARAM;

    char tmp[AIRY_PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0)
        return AIRY_ERR_INVALID_PARAM;

    while (len > 1 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\'))
        tmp[--len] = '\0';

    /* 同时识别 '/' 与 '\\'，兼容 Windows 风格 AIRY_HOME 路径 */
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/' && *p != '\\')
            continue;
        *p = '\0';
#if AIRY_PLATFORM_WINDOWS
        _mkdir(tmp);
#else
        mkdir(tmp, 0755);
#endif
        *p = '/';
    }
    if (paths_mkdir(tmp) != 0)
        return AIRY_ERR_SYS_FILE;
    return AIRY_SUCCESS;
}

/* ==================== stale tmp cleanup ====================
 *
 * 2.1.2.4：$AIRY_HOME/tmp 陈旧条目自动维护。工作大厅取消执行、测试残留
 * 等会在 tmp 下留下临时目录；长期运行后累积污染运行时根。每次路径初始化
 * 时清理 mtime 超过阈值（7 天）的条目，并设单次扫描上限，避免大目录
 * 拖慢任何进程的启动（platform 是所有进程的公共底座）。 */

#define AIRY_TMP_STALE_DAYS 7
#define AIRY_TMP_CLEAN_CAP 256

/* 递归删除目录树（内联实现，避免 platform→utils/io 的层次倒置）。 */
static int paths_rm_rf(const char *path);

/* "." 与 ".." 目录项判定。 */
static int path_is_dot(const char *name)
{
    return name[0] == '.' && (name[1] == '\0' || (name[1] == '.' && name[2] == '\0'));
}

/* 删除 path 下的单个条目：0=成功/已消失，-1=失败。 */
static int paths_rm_entry(const char *path, const char *name)
{
    char child[AIRY_PATH_MAX];
    snprintf(child, sizeof(child), "%s/%s", path, name);
    PLATFORM_STAT_STRUCT cst;
    if (PLATFORM_LSTAT(child, &cst) != 0)
        return 0;
    if (S_ISDIR(cst.st_mode))
        return paths_rm_rf(child);
    return (remove(child) == 0) ? 0 : -1;
}

static int paths_rm_rf(const char *path)
{
    if (!path || !path[0])
        return -1;
    PLATFORM_STAT_STRUCT st;
    if (PLATFORM_LSTAT(path, &st) != 0)
        return 0; /* not exists → idempotent */
    if (!S_ISDIR(st.st_mode))
        return (remove(path) == 0) ? 0 : -1;

    DIR *dir = opendir(path);
    if (!dir)
        return -1;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (path_is_dot(entry->d_name))
            continue;
        if (paths_rm_entry(path, entry->d_name) != 0) {
            closedir(dir);
            return -1;
        }
    }
    closedir(dir);
#ifdef _WIN32
    if (_rmdir(path) != 0)
        return -1;
#else
    if (rmdir(path) != 0)
        return -1;
#endif
    return 0;
}

static void paths_tmp_sweep(void)
{
    const time_t cutoff = time(NULL) - (time_t)AIRY_TMP_STALE_DAYS * 24 * 3600;
    const char *tmp_dir = airy_tmp_dir();
    DIR *dir = opendir(tmp_dir);
    if (!dir)
        return;
    struct dirent *entry;
    char full[AIRY_PATH_MAX];
    int cleaned = 0;
    while (cleaned < AIRY_TMP_CLEAN_CAP && (entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] == '.')
            continue;
        snprintf(full, sizeof(full), "%s/%s", tmp_dir, entry->d_name);
        PLATFORM_STAT_STRUCT st;
        if (PLATFORM_STAT(full, &st) != 0)
            continue;
        if (st.st_mtime >= cutoff)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (paths_rm_rf(full) == 0)
                cleaned++;
        } else if (remove(full) == 0) {
            cleaned++;
        }
    }
    closedir(dir);
}

int airy_paths_init(void)
{
    const char *dirs[] = {
        airy_home_dir(),          airy_bin_dir(),  airy_lib_dir(),   airy_runtime_dir(),
        airy_log_dir(),           airy_config_dir(), airy_data_dir(), airy_tmp_dir(),
        airy_cache_dir(),         airy_workspace_root_dir(),
    };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        int rc = paths_mkdir_p(dirs[i]);
        if (rc != AIRY_SUCCESS)
            return rc;
    }

    /* setenv compatibility variables so existing getenv-style consumers
     * (including runtime overrides of compile-time macros) take effect.
     * Windows has no setenv; use _putenv_s (preprocessor branch). */
#if AIRY_PLATFORM_WINDOWS
#define AIRY_SETENV(key, val) _putenv_s((key), (val))
#else
#define AIRY_SETENV(key, val) setenv((key), (val), 1)
#endif
    AIRY_SETENV("AIRY_HOME", airy_home_dir());
    AIRY_SETENV("AIRY_BIN_DIR", airy_bin_dir());
    AIRY_SETENV("AIRY_LIB_DIR", airy_lib_dir());
    AIRY_SETENV("AIRY_RUNTIME_DIR", airy_runtime_dir());
    AIRY_SETENV("AIRY_LOG_DIR", airy_log_dir());
    AIRY_SETENV("AIRY_CONFIG_DIR", airy_config_dir());
    AIRY_SETENV("AIRY_DATA_DIR", airy_data_dir());
    AIRY_SETENV("AIRY_TMP_DIR", airy_tmp_dir());
    AIRY_SETENV("AIRY_CACHE_DIR", airy_cache_dir());
    AIRY_SETENV("AIRY_WORKSPACE_DIR", airy_workspace_root_dir());
#undef AIRY_SETENV

    /* 2.1.2.4：tmp 目录就绪后自动清理陈旧条目（7 天以上），
     * 保持运行时根干净（幂等，失败不影响初始化）。 */
    paths_tmp_sweep();

    return AIRY_SUCCESS;
}
