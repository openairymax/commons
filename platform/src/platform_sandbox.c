// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_sandbox.c
 * @brief 原生执行沙箱入口：分层分派（Landlock 见 platform_sandbox_landlock.c，
 *        seccomp BPF 见 platform_sandbox_seccomp.c）。
 *
 * 在 fork 子进程 exec 前应用进程内隔离（见 platform_process.c）。纯 C11、
 * 无外部依赖；非 Linux 平台无对应原语，请求隔离时显式返回不支持，
 * enabled=0 保持零开销 no-op。两层经内部入口 sb_ll_apply / sb_sc_apply
 * 串联，任一缺失或架构不支持仅降级该层。
 */

#include "platform_sandbox.h"
#include "platform_internal.h"
#include "logging_compat.h"

#if defined(__APPLE__)
#if defined(__clang__)
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
#include <sandbox.h>
#include <stdarg.h>
#include <stdio.h>
#endif

#if defined(__linux__)

#include <string.h>

void airy_native_sandbox_init(airy_native_sandbox_t *sb)
{
    if (!sb)
        return;
    AIRY_MEMSET(sb, 0, sizeof(*sb));
    sb->global_read = 1; /* 默认 "/" 只读基线（历史行为兼容） */
}

int airy_native_sandbox_apply(const airy_native_sandbox_t *sb)
{
    if (!sb || !sb->enabled)
        return 0; /* 默认关闭 / NULL：零开销 no-op */

    /* fail-closed：enabled=1 表示调用方要求隔离。任何一层失败都不能
     * 静默降级为“部分生效”——尤其 Landlock 失败时文件系统隔离完全缺失，
     * 却返回成功会让调用方误以为沙箱已生效。唯一例外是调用方显式声明
     * allow_no_landlock 且内核根本不支持 Landlock（ABI<1）：此时按契约
     * 降级为 seccomp-only，并由调用方自己记录降级事实。内核支持但应用
     * 失败（EPERM 等）仍必须失败，不得伪装成“不支持”。 */
    int rc_ll = sb_ll_apply(sb);
    int ll_unsupported = (rc_ll != 0) && (airy_native_sandbox_landlock_available() == 0);
    int rc_sc = sb_sc_apply(sb);

    if (rc_ll != 0 && !(sb->allow_no_landlock && ll_unsupported)) {
        AIRY_LOG_ERROR("native sandbox: landlock layer failed rc=%d, refusing fail-open", rc_ll);
        return -1;
    }
    if (rc_ll != 0) {
        AIRY_LOG_WARN("native sandbox: landlock unsupported by kernel, "
                      "degraded to seccomp-only isolation");
    }
    if (rc_sc != 0) {
        AIRY_LOG_ERROR("native sandbox: seccomp layer failed rc=%d, refusing fail-open", rc_sc);
        return -1;
    }
    return 0;
}

#elif defined(__APPLE__)

void airy_native_sandbox_init(airy_native_sandbox_t *sb)
{
    if (!sb)
        return;
    AIRY_MEMSET(sb, 0, sizeof(*sb));
    sb->global_read = 1;
}

static int sb_mac_fmt(char *buf, size_t cap, size_t *off, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf + *off, cap - *off, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - *off)
        return -1;
    *off += (size_t)n;
    return 0;
}

static int sb_mac_quote(char *buf, size_t cap, size_t *off, const char *path)
{
    if (sb_mac_fmt(buf, cap, off, "\"") != 0)
        return -1;
    for (const char *p = path; *p; p++) {
        if (*p == '"' || *p == '\\') {
            if (sb_mac_fmt(buf, cap, off, "\\%c", *p) != 0)
                return -1;
        } else if (sb_mac_fmt(buf, cap, off, "%c", *p) != 0) {
            return -1;
        }
    }
    return sb_mac_fmt(buf, cap, off, "\"");
}

static int sb_mac_paths(char *buf, size_t cap, size_t *off, const char *const *paths,
                        int is_write)
{
    if (!paths)
        return 0;
    for (size_t i = 0; paths[i]; i++) {
        const char *p = paths[i];
        if (!p[0])
            continue;
        const char *kind = (is_write && strcmp(p, "/dev/null") == 0) ? "literal" : "subpath";
        if (sb_mac_fmt(buf, cap, off, " (%s ", kind) != 0 ||
            sb_mac_quote(buf, cap, off, p) != 0 || sb_mac_fmt(buf, cap, off, ")") != 0)
            return -1;
    }
    return 0;
}

static const char *const k_sb_mac_ro[] = {
    "/usr", "/bin", "/sbin", "/System", "/Library", "/etc", "/private/etc",
    "/opt", "/dev", "/private/var/db/dyld", "/tmp", "/private/tmp",
    "/private/var/folders", NULL,
};

/* macOS 原生隔离：seatbelt 默认拒绝，按配置放开只读基线、读写路径与网络。
 * 与 Linux Landlock/seccomp 语义对齐：global_read=1 时全盘只读，否则仅
 * 系统目录 + ro/rw 白名单可读；写权限只授予 rw_paths 及 /dev/null 等。 */
static int sb_mac_apply(const airy_native_sandbox_t *sb)
{
    char prof[4096];
    size_t off = 0;
    if (sb_mac_fmt(prof, sizeof(prof), &off,
                   "(version 1)\n(deny default)\n(allow process-fork)\n"
                   "(allow process-exec*)\n(allow signal (target self))\n"
                   "(allow sysctl-read)\n(allow mach-lookup)\n") != 0) {
        return -1;
    }
    if (sb->global_read) {
        if (sb_mac_fmt(prof, sizeof(prof), &off,
                       "(allow file-read* (subpath \"/\"))\n") != 0) {
            return -1;
        }
    } else {
        if (sb_mac_fmt(prof, sizeof(prof), &off, "(allow file-read*") != 0 ||
            sb_mac_paths(prof, sizeof(prof), &off, k_sb_mac_ro, 0) != 0 ||
            sb_mac_paths(prof, sizeof(prof), &off, sb->ro_paths, 0) != 0 ||
            sb_mac_paths(prof, sizeof(prof), &off, sb->rw_paths, 0) != 0 ||
            sb_mac_fmt(prof, sizeof(prof), &off, ")\n") != 0) {
            return -1;
        }
    }
    if (sb_mac_fmt(prof, sizeof(prof), &off, "(allow file-write*") != 0 ||
        sb_mac_paths(prof, sizeof(prof), &off, sb->rw_paths, 1) != 0 ||
        sb_mac_fmt(prof, sizeof(prof), &off,
                   " (literal \"/dev/null\") (literal \"/dev/stdout\")"
                   " (literal \"/dev/stderr\") (literal \"/dev/tty\")"
                   " (subpath \"/private/tmp\") (subpath \"/private/var/folders\"))\n") != 0) {
        return -1;
    }
    if (!sb->deny_network &&
        sb_mac_fmt(prof, sizeof(prof), &off, "(allow network*)\n") != 0) {
        return -1;
    }
    char *err = NULL;
    if (sandbox_init(prof, 0, &err) != 0) {
        AIRY_LOG_ERROR("native sandbox: seatbelt init failed: %s",
                       err ? err : "unknown");
        if (err)
            sandbox_free_error(err);
        return -1;
    }
    return 0;
}

int airy_native_sandbox_apply(const airy_native_sandbox_t *sb)
{
    if (!sb || !sb->enabled)
        return 0; /* 默认关闭 / NULL：零开销 no-op */
    if (sb_mac_apply(sb) != 0) {
        AIRY_LOG_ERROR("native sandbox: seatbelt profile failed, refusing fail-open");
        return -1;
    }
    return 0;
}

#else /* 其他平台（Windows 等）：无内置文件系统隔离原语，fail-closed */

void airy_native_sandbox_init(airy_native_sandbox_t *sb)
{
    if (!sb)
        return;
    AIRY_MEMSET(sb, 0, sizeof(*sb));
    sb->global_read = 1;
}

int airy_native_sandbox_apply(const airy_native_sandbox_t *sb)
{
    if (!sb || !sb->enabled)
        return 0;

    AIRY_LOG_ERROR("native sandbox: enabled=1 but no native filesystem sandbox "
                   "on this platform");
    return -1;
}

#endif
