// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/*
 *
 * @file platform_internal.h
 * @brief Platform 模块内部共享前置声明（家族 prelude）。
 *
 * 聚合家族内各实现文件共同依赖的标准头、OS 系统头与项目公共头；平台家族
 * 的实现文件只需包含本头，即可获得完整的前置声明环境。OS 系统头按
 * Windows / macOS / POSIX 三支取家族并集，保证跨平台一致性。
 *
 * @note platform_compat.c 因须先包含 atomic_compat.h 且依赖 cjson，不纳入
 *       本 prelude，为家族内的合理例外。
 */

#ifndef AIRY_PLATFORM_INTERNAL_H
#define AIRY_PLATFORM_INTERNAL_H

/* ==================== 标准 C 头 ==================== */
#include <time.h>
#ifndef _WIN32
#include <unistd.h>
#endif

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ==================== OS 系统头（三平台并集） ==================== */
#if defined(_WIN32) || defined(_WIN64)
/* WIN32_LEAN_AND_MEAN 先行定义：避免 windows.h 默认拉入 winsock.h 与
 * platform.h 引入的 winsock2.h 冲突（MSVC C2011 结构体重定义）。 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <bcrypt.h>
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#include <windows.h>
#ifndef EEXIST
#define EEXIST 17
#endif
#ifndef strdup
#define strdup _strdup
#endif
#ifndef access
#define access _access /* flawfinder: ignore */
#endif
/* MSVC 未提供 S_ISDIR/S_ISREG；以 _S_IFMT 宏补齐（对齐 utils/io file_utils.c）。 */
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef S_ISREG
#define S_ISREG(m) (((m) & _S_IFMT) == _S_IFREG)
#endif
/* 管道 fd 统一：_pipe 产出 lowio 描述符，读写关闭经 UCRT 映射，
 * 消费代码在两平台共用同一套 read/write/close 调用形态。 */
#ifndef read
#define read _read /* flawfinder: ignore */
#endif
#ifndef write
#define write _write /* flawfinder: ignore */
#endif
#ifndef close
#define close _close /* flawfinder: ignore */
#endif
#pragma comment(lib, "bcrypt.lib")
#elif defined(__APPLE__) && defined(__MACH__)
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#endif

/* ==================== 项目公共头 ==================== */
#include "error.h"
#include "platform.h"
#include "cancel_token.h"

#include "airy_memory.h"

/* 进程域内部协作：Windows 命令行转义的唯一实现（platform_process_win.c），
 * 供同域的 start/run_capture/spawn 三处调用点共用。 */
void airy_win_build_argv(const char *executable, char *const argv[], char *cmdline, size_t cap);

/* 进程域公共辅助：POSIX 与 Windows 后端（platform_process_win_core.c）
 * 共用的管道收尾、参数校验与捕获缓冲写点。 */
static inline void airy_pp_close(int fds[2])
{
    airy_pipe_close(&fds[0]);
    airy_pipe_close(&fds[1]);
}

static inline int airy_proc_prep(const char *exe, char *const argv[],
                                 airy_process_info_t *proc, int in_pipe[2],
                                 int out_pipe[2], int err_pipe[2])
{
    if (!exe || !argv || !proc)
        return AIRY_EINVAL;
    AIRY_MEMSET(proc, 0, sizeof(airy_process_info_t));
    proc->stdin_fd = -1;
    proc->stdout_fd = -1;
    proc->stderr_fd = -1;
    in_pipe[0] = in_pipe[1] = -1;
    out_pipe[0] = out_pipe[1] = -1;
    err_pipe[0] = err_pipe[1] = -1;
    return 0;
}

static inline size_t airy_cap_copy(char *dst, size_t cap, size_t off,
                                   const char *src, size_t n)
{
    if (!dst || cap == 0 || off + 1 >= cap)
        return off;
    if (n > cap - 1 - off)
        n = cap - 1 - off;
    __builtin_memcpy(dst + off, src, n);
    return off + n;
}

static inline void airy_cap_seal(char *output, size_t output_size, size_t off)
{
    if (output && output_size > 0)
        output[off] = '\0';
}

/* 沙箱 Landlock/seccomp 域协作：platform_sandbox.c 经这些入口挂接
 * platform_sandbox_landlock.c 与 platform_sandbox_seccomp.c。 */
int sb_ll_apply(const airy_native_sandbox_t *sb);
int sb_sc_apply(const airy_native_sandbox_t *sb);

#endif /* AIRY_PLATFORM_INTERNAL_H */
