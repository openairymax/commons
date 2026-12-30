// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_sandbox.c
 * @brief 原生执行沙箱：seccomp BPF 层与分层分派（Landlock 见 platform_sandbox_landlock.c）。
 *
 * 在 fork 子进程 exec 前应用进程内隔离（见 platform_process.c）。纯 C11、
 * 无外部依赖；非 Linux 平台无对应原语，请求隔离时显式返回不支持，
 * enabled=0 保持零开销 no-op。
 *
 * seccomp BPF 依赖 linux/filter.h + linux/seccomp.h + linux/audit.h，头文件
 * 缺失即构建错误；Landlock 文件系统规则层位于 platform_sandbox_landlock.c，
 * 经内部入口 sb_ll_apply 串联，任一缺失或架构不支持仅降级该层。
 */

#if defined(__linux__)
/* O_PATH / O_CLOEXEC 等 GNU 扩展需在系统头之前定义（项目 flags 可能已定义）。 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif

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

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>

/* seccomp BPF 是 Linux 构建的硬依赖：linux-libc-dev 与 libc6-dev 必然
 * 提供 linux/filter.h、linux/seccomp.h、linux/audit.h 与 sys/prctl.h。
 * 此处不做 `__has_include` 门控：发布构建跑在 focal GCC 9.4 上，该
 * 工具链实测对 `__has_include(<linux/audit.h>)`、`<linux/seccomp.h>`、
 * `<linux/filter.h>` 返回假（头文件实际存在且可直接 #include），门控
 * 把整块 seccomp 静默编成 return -1 桩，安全穹顶随即 fail-closed 拒绝
 * 启动（0.1.21 e2e 事故）。头文件缺失应表现为构建错误，不允许静默
 * 降级。 */
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#define AIRY_HAVE_SECCOMP 1

#ifndef PR_SET_NO_NEW_PRIVS
#define PR_SET_NO_NEW_PRIVS 38
#endif

#if defined(__x86_64__)
#define AIRY_SANDBOX_AUDIT_ARCH AUDIT_ARCH_X86_64
#elif defined(__i386__)
/* 32 位 x86 发布腿（debian-i386）：seccomp_data.arch 为 AUDIT_ARCH_I386；
 * 缺此映射时 ARCH 判为 0，安装必然失败，穹顶 fail-closed 拒启。 */
#define AIRY_SANDBOX_AUDIT_ARCH AUDIT_ARCH_I386
#elif defined(__aarch64__)
#define AIRY_SANDBOX_AUDIT_ARCH AUDIT_ARCH_AARCH64
#elif defined(__arm__)
/* armhf 发布腿：32 位 ARM 的 audit 架构号。 */
#define AIRY_SANDBOX_AUDIT_ARCH AUDIT_ARCH_ARM
#elif defined(__riscv) && (__riscv_xlen == 64)
#define AIRY_SANDBOX_AUDIT_ARCH AUDIT_ARCH_RISCV64
#else
#define AIRY_SANDBOX_AUDIT_ARCH 0
#endif

void airy_native_sandbox_init(airy_native_sandbox_t *sb)
{
    if (!sb)
        return;
    AIRY_MEMSET(sb, 0, sizeof(*sb));
    sb->global_read = 1; /* 默认 "/" 只读基线（历史行为兼容） */
}

/* Landlock 文件系统规则层见 platform_sandbox_landlock.c（内部入口 sb_ll_apply）。 */

/* ============================================================================
 * seccomp BPF: deny-list 特权/危险 syscall + 可选网络族
 * ============================================================================ */

#if defined(AIRY_HAVE_SECCOMP)

#define AIRY_SANDBOX_FILTER_MAX 192

/* Linux >= 6.4 的 <linux/filter.h> 将 BPF_STMT/BPF_JUMP 改为 C++ 兼容的
 * 双重括号复合字面量，在纯 C 中不合法。此处自定义等价宏，使用位置
 * 初始化（struct sock_filter 顺序：code/jt/jf/k，避免 designator 兼容性
 * 差异）。 */
#define AIRY_SANDBOX_BPF_STMT(code, k) \
    ((struct sock_filter){(code), 0, 0, (k)})
#define AIRY_SANDBOX_BPF_JUMP(code, k, jt, jf) \
    ((struct sock_filter){(code), (jt), (jf), (k)})

/* 预计算 seccomp_data 偏移（offsetof 的逗号会破坏宏参数，故提前取出）。 */
#define AIRY_SANDBOX_DENY(filter, n, off_nr, nr)     \
    do {                                             \
        (filter)[(n)++] =                            \
            AIRY_SANDBOX_BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (off_nr)); \
        (filter)[(n)++] =                            \
            AIRY_SANDBOX_BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (nr), 0, 1); \
        (filter)[(n)++] =                            \
            AIRY_SANDBOX_BPF_STMT(BPF_RET | BPF_K,   \
                                  SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA)); \
    } while (0)

static int seccomp_apply(const airy_native_sandbox_t *sb)
{
#if AIRY_SANDBOX_AUDIT_ARCH
    struct sock_filter filter[AIRY_SANDBOX_FILTER_MAX];
    const size_t off_arch = offsetof(struct seccomp_data, arch);
    const size_t off_nr = offsetof(struct seccomp_data, nr);
    size_t n = 0;

    /* 架构校验：非本架构一律终止（防 32 位 compat 绕过）。 */
    filter[n++] = AIRY_SANDBOX_BPF_STMT(BPF_LD | BPF_W | BPF_ABS, off_arch);
    filter[n++] = AIRY_SANDBOX_BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K,
                                        AIRY_SANDBOX_AUDIT_ARCH, 1, 0);
    filter[n++] = AIRY_SANDBOX_BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);

    /* 特权/危险 syscall deny-list（默认拒绝，返回 EPERM）。清单为
     * 全项目统一口径（tool_d shell 沙箱旧清单并集，机制归位 SSoT）。
     * 各架构 syscall 号不同：i386 无 __NR_kexec_file_load，也没有独立的
     * __NR_accept（其 accept 走 __NR_socketcall），故逐条按宏存在性编入，
     * 缺失即跳过——seccomp BPF 属按号匹配，跳过不改变其余条目语义。 */
#ifdef __NR_ptrace
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_ptrace);
#endif
#ifdef __NR_bpf
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_bpf);
#endif
#ifdef __NR_perf_event_open
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_perf_event_open);
#endif
#ifdef __NR_init_module
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_init_module);
#endif
#ifdef __NR_finit_module
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_finit_module);
#endif
#ifdef __NR_delete_module
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_delete_module);
#endif
#ifdef __NR_kexec_load
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_kexec_load);
#endif
#ifdef __NR_kexec_file_load
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_kexec_file_load);
#endif
#ifdef __NR_process_vm_readv
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_process_vm_readv);
#endif
#ifdef __NR_process_vm_writev
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_process_vm_writev);
#endif
#ifdef __NR_reboot
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_reboot);
#endif
#ifdef __NR_swapon
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_swapon);
#endif
#ifdef __NR_swapoff
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_swapoff);
#endif
#ifdef __NR_setns
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_setns);
#endif
#ifdef __NR_unshare
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_unshare);
#endif
#ifdef __NR_mount
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_mount);
#endif
#ifdef __NR_umount2
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_umount2);
#endif
#ifdef __NR_pivot_root
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_pivot_root);
#endif
#ifdef __NR_acct
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_acct);
#endif
#ifdef __NR_sethostname
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_sethostname);
#endif
#ifdef __NR_setdomainname
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_setdomainname);
#endif
#ifdef __NR_open_by_handle_at
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_open_by_handle_at);
#endif
#ifdef __NR_name_to_handle_at
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_name_to_handle_at);
#endif
#ifdef __NR_keyctl
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_keyctl);
#endif
#ifdef __NR_add_key
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_add_key);
#endif
#ifdef __NR_request_key
    AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_request_key);
#endif

    if (sb->deny_network) {
#ifdef __NR_socket
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_socket);
#endif
#ifdef __NR_socketpair
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_socketpair);
#endif
#ifdef __NR_socketcall
        /* i386 的 socket/connect/accept/bind/listen/send/recv 全族经此入口，
         * 只按直调号拦截会漏掉整族，故一并拒绝。 */
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_socketcall);
#endif
#ifdef __NR_connect
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_connect);
#endif
#ifdef __NR_accept
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_accept);
#endif
#ifdef __NR_accept4
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_accept4);
#endif
#ifdef __NR_bind
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_bind);
#endif
#ifdef __NR_listen
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_listen);
#endif
#ifdef __NR_sendto
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_sendto);
#endif
#ifdef __NR_recvfrom
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_recvfrom);
#endif
#ifdef __NR_sendmsg
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_sendmsg);
#endif
#ifdef __NR_recvmsg
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_recvmsg);
#endif
#ifdef __NR_sendmmsg
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_sendmmsg);
#endif
#ifdef __NR_recvmmsg
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_recvmmsg);
#endif
#ifdef __NR_setsockopt
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_setsockopt);
#endif
#ifdef __NR_getsockopt
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_getsockopt);
#endif
#ifdef __NR_shutdown
        AIRY_SANDBOX_DENY(filter, n, off_nr, __NR_shutdown);
#endif
    }

    filter[n++] = AIRY_SANDBOX_BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);

    if (n > AIRY_SANDBOX_FILTER_MAX)
        return -1; /* 防御：指令数超上限（编译期常量路径，理论不可达） */

    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
        return -1;

    struct sock_fprog prog;
    prog.len = (unsigned short)n;
    prog.filter = filter;
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog);
#else
    (void)sb;
    return 0; /* 未知架构：seccomp 不启用（Landlock 仍可提供隔离） */
#endif
}

#else /* !AIRY_HAVE_SECCOMP */

static int seccomp_apply(const airy_native_sandbox_t *sb)
{
    (void)sb;
    return 0; /* 无 linux/filter.h：seccomp 层不可用，Landlock 独立生效 */
}

#endif /* AIRY_HAVE_SECCOMP */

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
    int rc_sc = seccomp_apply(sb);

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

#if defined(AIRY_HAVE_SECCOMP)

int airy_seccomp_install(const airy_seccomp_rule_t *rules, size_t count,
                                int default_allow)
{
#if AIRY_SANDBOX_AUDIT_ARCH
    if (!rules && count != 0)
        return -1;
    /* BPF 指令上限 4096：3 arch + 3*count + 1 尾部。 */
    if (count > 1000)
        return -1;

    size_t need = 3 * count + 4;
    struct sock_filter *filter =
        (struct sock_filter *)AIRY_CALLOC(need, sizeof(struct sock_filter));
    if (!filter)
        return -1;

    const size_t off_arch = offsetof(struct seccomp_data, arch);
    const size_t off_nr = offsetof(struct seccomp_data, nr);
    size_t n = 0;

    filter[n++] = AIRY_SANDBOX_BPF_STMT(BPF_LD | BPF_W | BPF_ABS, off_arch);
    filter[n++] = AIRY_SANDBOX_BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K,
                                        AIRY_SANDBOX_AUDIT_ARCH, 1, 0);
    filter[n++] = AIRY_SANDBOX_BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS);

    for (size_t i = 0; i < count; i++) {
        uint32_t ret = rules[i].allow
                           ? (uint32_t)SECCOMP_RET_ALLOW
                           : (uint32_t)(SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA));
        filter[n++] = AIRY_SANDBOX_BPF_STMT(BPF_LD | BPF_W | BPF_ABS, off_nr);
        filter[n++] = AIRY_SANDBOX_BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K,
                                            (uint32_t)rules[i].syscall_nr, 0, 1);
        filter[n++] = AIRY_SANDBOX_BPF_STMT(BPF_RET | BPF_K, ret);
    }

    filter[n++] = AIRY_SANDBOX_BPF_STMT(
        BPF_RET | BPF_K,
        default_allow ? (uint32_t)SECCOMP_RET_ALLOW
                      : (uint32_t)(SECCOMP_RET_ERRNO | (EPERM & SECCOMP_RET_DATA)));

    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        AIRY_FREE(filter);
        return -1;
    }

    struct sock_fprog prog;
    prog.len = (unsigned short)n;
    prog.filter = filter;
    int rc = prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog);
    AIRY_FREE(filter);
    return rc;
#else
    (void)rules;
    (void)count;
    (void)default_allow;
    return -1; /* 未知架构：无法生成审计架构校验，显式失败 */
#endif
}

#else /* !AIRY_HAVE_SECCOMP */

int airy_seccomp_install(const airy_seccomp_rule_t *rules, size_t count,
                                int default_allow)
{
    (void)rules;
    (void)count;
    (void)default_allow;
    return -1; /* 无 seccomp 头文件：调用方显式感知不可用 */
}

#endif /* AIRY_HAVE_SECCOMP */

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

int airy_seccomp_install(const airy_seccomp_rule_t *rules, size_t count,
                                int default_allow)
{
    (void)rules;
    (void)count;
    (void)default_allow;
    return -1; /* 非 Linux 无 seccomp BPF：调用方显式感知不可用 */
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

int airy_seccomp_install(const airy_seccomp_rule_t *rules, size_t count,
                                int default_allow)
{
    (void)rules;
    (void)count;
    (void)default_allow;
    return -1;
}

#endif /* __linux__ */
