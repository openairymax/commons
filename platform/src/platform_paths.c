// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_paths.c
 * @brief AIRY_HOME 路径体系解析域：运行时目录解析与只读查询。
 *        目录创建、陈旧 tmp 清理与环境变量回写在 platform_paths_fs.c。
 */

#include "platform_internal.h"

/* ==================== AIRY_HOME path system ====================
 *
 * Unified install root: $AIRY_HOME or $HOME/.airymaxrt (consistent with
 * the ~/.<tool> convention of mainstream CLIs such as Claude Code). All
 * runtime artifacts are consolidated under it, keeping non-root
 * deployments, containerization and uninstall clean. airy_paths_init()
 * also setenvs compatibility variables so existing getenv-style consumers
 * (AIRY_RUNTIME_DIR etc.) take effect immediately. */

static airy_mtx_t g_paths_lock;
/* P3-4：double-checked locking 外层读必须原子，C11 下非原子读是数据竞争 */
static atomic_int g_paths_initialized = 0;
static char g_home_dir[AIRY_PATH_MAX];
static char g_bin_dir[AIRY_PATH_MAX];
static char g_lib_dir[AIRY_PATH_MAX];
static char g_run_dir[AIRY_PATH_MAX];
static char g_log_dir[AIRY_PATH_MAX];
static char g_cfg_dir[AIRY_PATH_MAX];
static char g_data_dir[AIRY_PATH_MAX];
static char g_tmp_dir[AIRY_PATH_MAX];
static char g_cache_dir[AIRY_PATH_MAX];
static char g_workspace_dir[AIRY_PATH_MAX];
static char g_exe_name[AIRY_PATH_MAX];

static void paths_one(const char *subdir, char *out, size_t out_size)
{
    if (subdir && subdir[0] != '\0')
        snprintf(out, out_size, "%s/%s", g_home_dir, subdir);
    else
        snprintf(out, out_size, "%s", g_home_dir);
}

/* 运行时目录是唯一接受外部覆盖的子目录：部署方常把 socket/pid 放到
 * tmpfs 或 /var/run（bootstrap -r 即此契约），而分发物（bin/lib）与用户面
 * （config/data/log/work/cache/tmp）必须与安装根同源，跨根会撕裂安装。
 * 旧实现无条件用 $AIRY_HOME/run 覆盖，使 -r 被静默丢弃：daemon 绑定
 * $AIRY_HOME/run，而编排脚本按 -r 探测 socket，健康检查必红并群停。
 * 显式非空 AIRY_RUNTIME_DIR 即权威；未设置（或空串）时回落到安装根派生。
 * 0.1.6c 的父环境残留保护不受影响——bootstrap 在 spawn 前已从 AIRY_HOME
 * 强制派生并 export，进入本函数的值已是归一化后的最终目录。 */
static void paths_run(void)
{
    const char *run_env = getenv("AIRY_RUNTIME_DIR");
    if (!run_env || run_env[0] == '\0') {
        paths_one(AIRY_HOME_SUBDIR_RUN, g_run_dir, sizeof(g_run_dir));
        return;
    }
    snprintf(g_run_dir, sizeof(g_run_dir), "%s", run_env);
    size_t n = strlen(g_run_dir);
    while (n > 1 && (g_run_dir[n - 1] == '/' || g_run_dir[n - 1] == '\\'))
        g_run_dir[--n] = '\0';
}

/* 日志目录与运行时目录同构：显式非空 AIRY_LOG_DIR 即权威（部署方常把
 * 日志放到独立卷或采集目录），未设置（或空串）时回落到安装根派生。
 * 旧实现无条件用 AIRY_HOME 派生值覆盖，用户导出的 AIRY_LOG_DIR 被
 * setenv 反写丢弃，C 守护落盘位置与启动器/监督者读取根分裂。 */
static void paths_log(void)
{
    const char *log_env = getenv("AIRY_LOG_DIR");
    if (!log_env || log_env[0] == '\0') {
        paths_one(AIRY_HOME_SUBDIR_LOG, g_log_dir, sizeof(g_log_dir));
        return;
    }
    snprintf(g_log_dir, sizeof(g_log_dir), "%s", log_env);
    size_t n = strlen(g_log_dir);
    while (n > 1 && (g_log_dir[n - 1] == '/' || g_log_dir[n - 1] == '\\'))
        g_log_dir[--n] = '\0';
}

static void paths_all(void)
{
    paths_one(AIRY_HOME_SUBDIR_BIN, g_bin_dir, sizeof(g_bin_dir));
    paths_one(AIRY_HOME_SUBDIR_LIB, g_lib_dir, sizeof(g_lib_dir));
    paths_run();
    paths_log();
    paths_one(AIRY_HOME_SUBDIR_CONFIG, g_cfg_dir, sizeof(g_cfg_dir));
    paths_one(AIRY_HOME_SUBDIR_DATA, g_data_dir, sizeof(g_data_dir));
    paths_one(AIRY_HOME_SUBDIR_TMP, g_tmp_dir, sizeof(g_tmp_dir));
    paths_one(AIRY_HOME_SUBDIR_CACHE, g_cache_dir, sizeof(g_cache_dir));
    paths_one(AIRY_HOME_SUBDIR_WORKSPACE, g_workspace_dir, sizeof(g_workspace_dir));
}

/* 当前可执行文件绝对路径（用于自目录定位与默认日志文件名）。
 * 返回 1=成功，0=失败。 */
static int paths_self_exe(char *out, size_t out_size)
{
#if defined(_WIN32) || defined(_WIN64)
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)out_size);
    if (n == 0 || n >= out_size)
        return 0;
    return 1;
#elif defined(__APPLE__)
    uint32_t size = (uint32_t)out_size;
    return (_NSGetExecutablePath(out, &size) == 0) ? 1 : 0;
#else
    ssize_t n = readlink("/proc/self/exe", out, out_size - 1);
    if (n <= 0 || (size_t)n >= out_size - 1)
        return 0;
    out[n] = '\0';
    return 1;
#endif
}

static char *paths_last_sep(char *s);

/* 当前可执行文件所在目录（用于定位安装根 install.env：安装布局为
 * $AIRY_HOME/bin/<bin> 与 $AIRY_HOME/config/install.env 同级上溯）。
 * 返回 1=成功（out 填充目录，不含尾斜杠），0=失败。 */
static int paths_self_dir(char *out, size_t out_size)
{
    char exe[AIRY_PATH_MAX];
    if (!paths_self_exe(exe, sizeof(exe)))
        return 0;
    char *slash = paths_last_sep(exe);
    if (!slash)
        return 0;
    size_t dlen = (size_t)(slash - exe);
    if (dlen == 0 || dlen >= out_size)
        return 0;
    __builtin_memcpy(out, exe, dlen);
    out[dlen] = '\0';
    return 1;
}

/* 读取单个 install.env 文件的 AIRY_HOME= 行（去引号/换行）。 */
static int paths_env_home(const char *path, char *out, size_t out_size);

/* 最后一个路径分隔符（Windows 兼容 '\\' 与 '/'，POSIX 仅 '/'）。 */
static char *paths_last_sep(char *s)
{
    char *last = NULL;
    for (; *s; s++) {
        if (*s == '/' || *s == '\\')
            last = s;
    }
    return last;
}

/* 从可执行文件位置逐级上溯查找 config/install.env。覆盖两种布局：
 *   安装布局  $AIRY_HOME/bin/<bin>                → $AIRY_HOME/config/install.env
 *   dev 布局  <runtime_root>/build/<sub>/<bin>    → <runtime_root>/config/install.env
 * 上溯上限 6 级防误伤；仅匹配含 AIRY_HOME= 的 install.env（文件内容特异性高）。 */
static int paths_walkup(char *out, size_t out_size)
{
    char dir[AIRY_PATH_MAX];
    if (!paths_self_dir(dir, sizeof(dir)))
        return 0;
    for (int depth = 0; depth < 6; depth++) {
        char cand[AIRY_PATH_MAX * 2];
        snprintf(cand, sizeof(cand), "%s/config/install.env", dir);
        if (paths_env_home(cand, out, out_size))
            return 1;
        char *sep = paths_last_sep(dir);
        if (!sep || sep == dir)
            break;
        *sep = '\0';
    }
    return 0;
}

/* 用户主目录：Windows 用 USERPROFILE（HOME 通常未设置），POSIX 用 HOME。 */
static const char *paths_user_home(void)
{
#if AIRY_PLATFORM_WINDOWS
    const char *h = getenv("USERPROFILE");
    if (h && h[0] != '\0')
        return h;
#endif
    return getenv("HOME");
}

/* S-P1-02：既无 AIRY_HOME 也无用户主目录时，绝不能回退 CWD 相对路径——
 * daemon 与客户端 cwd 不同会把同一份数据写成两个根。兜底根取系统临时
 * 目录下的 uid 隔离目录（绝对路径，同机多用户不互相覆盖），与 Rust/TUI
 * 侧 paths.rs 的规则保持一致。 */
static void paths_tmp_home(char *out, size_t out_size)
{
#if AIRY_PLATFORM_WINDOWS
    char tmp[MAX_PATH];
    DWORD k = GetTempPathA((DWORD)sizeof(tmp), tmp);
    if (k == 0 || k >= (DWORD)sizeof(tmp))
        snprintf(tmp, sizeof(tmp), "%s", ".\\");
    snprintf(out, out_size, "%s%s", tmp, AIRY_DEFAULT_HOME_DIR);
#else
    const char *tmp = getenv("TMPDIR");
    size_t len;
    if (!tmp || !tmp[0])
        tmp = "/tmp";
    len = strlen(tmp);
    while (len > 1 && tmp[len - 1] == '/')
        len--;
    snprintf(out, out_size, "%.*s/%s-%ld",
             (int)len, tmp, AIRY_DEFAULT_HOME_DIR, (long)getuid());
#endif
}

/* 从 install.env（build.sh/install.sh 生成的安装信息文件）发现固化安装根。
 * 自锚定 SSoT（2026-09-16）：仅以可执行文件位置逐级上溯 install.env
 * （安装布局 $AIRY_HOME/bin/<bin>、dev 布局 <root>/build/<sub>/<bin>），
 * 与 latest/airymaxrt、install.sh 内嵌启动器两份 shell 副本口径一致。
 * 历史故障：旧版把 $HOME/.airymaxrt/config/install.env 与
 * $HOME/.local/share/airymaxrt/config/install.env 列为兜底候选，装在非默认
 * 前缀的实例会被静默劫持到默认根——更新读到另一套实例的版本号（“刚装
 * vX 却提示当前 vY”），运行期数据写进幽灵根；候选已全部移除。
 * 返回 1 表示发现（out 填充 home 路径），0 表示未发现。 */
static int paths_discover(char *out, size_t out_size)
{
    return paths_walkup(out, out_size);
}

/* 读取单个 install.env 文件的 AIRY_HOME= 行（去引号/换行）。 */
static int paths_env_home(const char *path, char *out, size_t out_size)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    char line[512];
    while (fgets(line, sizeof(line), f) != NULL) {
        if (strncmp(line, "AIRY_HOME=", 10) != 0)
            continue;
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';
        const char *v = line + 10;
        size_t vl = strlen(v);
        /* 去掉可能存在的引号（install.env 生成时可能带引号） */
        if (vl >= 2 && v[0] == '"' && v[vl - 1] == '"') {
            v++;
            vl -= 2;
        }
        if (vl > 0 && vl < out_size) {
            __builtin_memcpy(out, v, vl);
            out[vl] = '\0';
        }
        fclose(f);
        return 1;
    }
    fclose(f);
    return 0;
}

/* 默认安装根（仅在既无 $AIRY_HOME 也无法从 install.env 发现时使用）：
 *   Windows  %LOCALAPPDATA%\airymaxrt → %USERPROFILE%\.airymaxrt → 临时根
 *   POSIX    $HOME/.airymaxrt → 临时根
 * Windows 优先本地数据根是 S-P1-04 的判据：点前缀目录在 Windows 不隐藏，
 * 且用户级数据应随 LOCALAPPDATA 的清理/迁移策略走。返回 0 表示需要临时根。 */
static int paths_default(char *out, size_t out_size)
{
#if AIRY_PLATFORM_WINDOWS
    const char *local = getenv("LOCALAPPDATA");
    if (local && local[0] != '\0') {
        snprintf(out, out_size, "%s/%s", local, AIRY_WIN_HOME_DIR);
        return 1;
    }
#endif
    const char *user_home = paths_user_home();
    if (user_home && user_home[0] != '\0') {
        snprintf(out, out_size, "%s/%s", user_home, AIRY_DEFAULT_HOME_DIR);
        return 1;
    }
    return 0;
}

/* 可执行文件名在 paths_ensure 的临界区内一次性解析：旧实现每次调用都
 * 往共享的 static 缓冲写入，多线程并发解析会互相覆盖。 */
static void paths_exe_name(void)
{
    char exe[AIRY_PATH_MAX];
    if (!paths_self_exe(exe, sizeof(exe))) {
        g_exe_name[0] = '\0';
        return;
    }
    char *base = paths_last_sep(exe);
    snprintf(g_exe_name, sizeof(g_exe_name), "%s", base ? base + 1 : exe);
}

static void paths_ensure(void)
{
    if (atomic_load_explicit(&g_paths_initialized, memory_order_acquire))
        return;
    airy_mtx_lock(&g_paths_lock);
    if (!atomic_load_explicit(&g_paths_initialized, memory_order_acquire)) {
        const char *home_env = getenv("AIRY_HOME");
        if (home_env && home_env[0] != '\0') {
            snprintf(g_home_dir, sizeof(g_home_dir), "%s", home_env);
        } else if (paths_discover(g_home_dir, sizeof(g_home_dir))) {
            /* 安装根发现（install.env）：解析完成，跳过默认值分支 */
        } else if (!paths_default(g_home_dir, sizeof(g_home_dir))) {
            paths_tmp_home(g_home_dir, sizeof(g_home_dir));
        }
        paths_all();
        paths_exe_name();
        atomic_store_explicit(&g_paths_initialized, 1, memory_order_release);
    }
    airy_mtx_unlock(&g_paths_lock);
}

const char *airy_home_dir(void)
{
    paths_ensure();
    return g_home_dir;
}

const char *airy_user_home_dir(void)
{
    return paths_user_home();
}

const char *airy_bin_dir(void)
{
    paths_ensure();
    return g_bin_dir;
}

const char *airy_lib_dir(void)
{
    paths_ensure();
    return g_lib_dir;
}

const char *airy_runtime_dir(void)
{
    paths_ensure();
    return g_run_dir;
}

const char *airy_runtime_dir_socket(const char *name)
{
    /* 线程局部缓冲：daemon 多线程并发构造 socket 路径时互不覆盖
     * （P1-1：原 static 共享可变缓冲存在数据竞争）。 */
    static AIRY_THREAD_LOCAL char g_sock_buf[AIRY_PATH_MAX];
    if (!name || name[0] == '\0')
        return airy_runtime_dir();
    snprintf(g_sock_buf, sizeof(g_sock_buf), "%s/%s", airy_runtime_dir(), name);
    return g_sock_buf;
}

const char *airy_log_dir(void)
{
    paths_ensure();
    return g_log_dir;
}

/* 当前进程可执行文件名（不含目录），供日志/审计等默认命名使用。
 * 解析失败返回空串（调用方据此跳过按进程名命名的落盘）。 */
const char *airy_exe_name(void)
{
    paths_ensure();
    return g_exe_name;
}

const char *airy_config_dir(void)
{
    paths_ensure();
    return g_cfg_dir;
}

const char *airy_data_dir(void)
{
    paths_ensure();
    return g_data_dir;
}

const char *airy_tmp_dir(void)
{
    paths_ensure();
    return g_tmp_dir;
}

const char *airy_cache_dir(void)
{
    paths_ensure();
    return g_cache_dir;
}

const char *airy_workspace_root_dir(void)
{
    paths_ensure();
    return g_workspace_dir;
}

/* 0.1.21 A-6：路径体系唯一查询入口（只读快照）。
 * 与 airy_paths_init 的分工：init 建目录并回写环境变量（有副作用），
 * query 只解析并返回指针（无副作用），供自检/门禁等只读消费方使用。 */
int airy_paths_query(airy_paths_view_t *out)
{
    if (!out)
        return AIRY_EINVAL;
    paths_ensure();
    out->home = g_home_dir;
    out->bin = g_bin_dir;
    out->lib = g_lib_dir;
    out->run = g_run_dir;
    out->log = g_log_dir;
    out->config = g_cfg_dir;
    out->data = g_data_dir;
    out->tmp = g_tmp_dir;
    out->cache = g_cache_dir;
    out->workspace = g_workspace_dir;
    return AIRY_SUCCESS;
}
