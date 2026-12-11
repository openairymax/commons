// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_sandbox.c
 * @brief Native execution sandbox: Landlock (FS rules) + seccomp (BPF).
 *
 * In-process Linux sandboxing primitives, applied in the fork child
 * before exec (see platform_process.c). Pure C11, no external deps;
 * non-Linux platforms have no such primitives and report unsupported
 * when isolation is requested (enabled=0 stays a zero-cost no-op).
 *
 * Landlock requires kernel >= 5.13 and linux/landlock.h; seccomp BPF
 * requires linux/filter.h + linux/seccomp.h + linux/audit.h. Absence of
 * either header or an unsupported architecture degrades that layer only
 * (Landlock-only or seccomp-only operation remains valid).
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

#if defined(__linux__)

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#if defined(__has_include)
#if __has_include(<linux/landlock.h>)
#include <linux/landlock.h>
#define AIRY_HAVE_LANDLOCK 1
#endif
#endif /* __has_include */

/* O-111：Landlock UAPI 自备。focal/buster 的 linux-libc-dev 早于 5.13，
 * 无 <linux/landlock.h>；此前的 __has_include 门控会让整个 Landlock 层
 * 静默退化成 return -1 桩（与 seccomp 同类事故）。UAPI 自 5.13 起稳定，
 * 头文件缺失时以等价常量/结构自备，实现始终参与编译；是否真正生效由
 * 运行期 ABI 探测决定（<5.13 内核 fail-closed）。 */
#ifndef AIRY_HAVE_LANDLOCK
#define AIRY_HAVE_LANDLOCK 1
#define LANDLOCK_CREATE_RULESET_VERSION 1
#define LANDLOCK_RULE_PATH_BENEATH 1
#define LANDLOCK_ACCESS_FS_EXECUTE (1ULL << 0)
#define LANDLOCK_ACCESS_FS_WRITE_FILE (1ULL << 1)
#define LANDLOCK_ACCESS_FS_READ_FILE (1ULL << 2)
#define LANDLOCK_ACCESS_FS_READ_DIR (1ULL << 3)
#define LANDLOCK_ACCESS_FS_REMOVE_DIR (1ULL << 4)
#define LANDLOCK_ACCESS_FS_REMOVE_FILE (1ULL << 5)
#define LANDLOCK_ACCESS_FS_MAKE_CHAR (1ULL << 6)
#define LANDLOCK_ACCESS_FS_MAKE_DIR (1ULL << 7)
#define LANDLOCK_ACCESS_FS_MAKE_REG (1ULL << 8)
#define LANDLOCK_ACCESS_FS_MAKE_SOCK (1ULL << 9)
#define LANDLOCK_ACCESS_FS_MAKE_FIFO (1ULL << 10)
#define LANDLOCK_ACCESS_FS_MAKE_BLOCK (1ULL << 11)
#define LANDLOCK_ACCESS_FS_MAKE_SYM (1ULL << 12)
#define LANDLOCK_ACCESS_FS_REFER (1ULL << 13)
#define LANDLOCK_ACCESS_FS_TRUNCATE (1ULL << 14)
struct landlock_ruleset_attr {
    uint64_t handled_access_fs;
};
struct landlock_path_beneath_attr {
    uint64_t allowed_access;
    int32_t parent_fd;
} __attribute__((packed));
#endif /* !AIRY_HAVE_LANDLOCK */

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

/* Landlock syscall numbers (x86_64 / aarch64 identical). */
#ifndef SYS_landlock_create_ruleset
#define SYS_landlock_create_ruleset 444
#endif
#ifndef SYS_landlock_add_rule
#define SYS_landlock_add_rule 445
#endif
#ifndef SYS_landlock_restrict_self
#define SYS_landlock_restrict_self 446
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

/* Landlock: 默认 "/" 只读 + ro_paths 只读 + rw_paths 读写 */

/* Landlock ABI: 1=5.13, 2=5.19 (REFER), 3=6.2 (TRUNCATE). */
static int landlock_abi(void)
{
    return (int)syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
}

static int landlock_add_path(int ruleset_fd, uint64_t allowed_access, const char *path)
{
    int fd = open(path, O_PATH | O_CLOEXEC);
    if (fd < 0) {
        /* 不存在的路径（架构/部署差异，如 /lib32）跳过：Landlock 对未
         * 列出路径默认拒绝，缺规则不影响隔离正确性。 */
        return errno == ENOENT ? 0 : -1;
    }

    /* 目录专属位（READ_DIR、REMOVE_DIR/FILE、MAKE_* 系列）挂在非目录
     * 文件上会被内核以 EINVAL 拒绝（如 /dev/null 写规则），整个 ruleset
     * 随之失效。按 fstat 裁剪：文件只保留文件级访问位。 */
    uint64_t access = allowed_access;
    struct stat st;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return -1;
    }
    if (!S_ISDIR(st.st_mode)) {
        access &= (uint64_t)LANDLOCK_ACCESS_FS_EXECUTE |
                  (uint64_t)LANDLOCK_ACCESS_FS_WRITE_FILE |
                  (uint64_t)LANDLOCK_ACCESS_FS_READ_FILE |
                  (uint64_t)LANDLOCK_ACCESS_FS_TRUNCATE;
    }

    struct landlock_path_beneath_attr attr;
    AIRY_MEMSET(&attr, 0, sizeof(attr));
    attr.allowed_access = access;
    attr.parent_fd = fd;

    int rc = (int)syscall(SYS_landlock_add_rule, ruleset_fd, LANDLOCK_RULE_PATH_BENEATH, &attr, 0);
    close(fd);
    return rc;
}

static int landlock_apply(const airy_native_sandbox_t *sb)
{
    int abi = landlock_abi();
    if (abi < 1) {
        /* 内核不支持 Landlock：调用方显式启用时视为失败（exec 前置错误）。 */
        return -1;
    }

    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
        return -1;

    uint64_t handled = (uint64_t)LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE |
                       LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR |
                       LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE |
                       LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR |
                       LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK |
                       LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK |
                       LANDLOCK_ACCESS_FS_MAKE_SYM | LANDLOCK_ACCESS_FS_REFER |
                       LANDLOCK_ACCESS_FS_TRUNCATE;
    if (abi == 1)
        handled &= ~(uint64_t)LANDLOCK_ACCESS_FS_REFER;
    if (abi < 3)
        handled &= ~(uint64_t)LANDLOCK_ACCESS_FS_TRUNCATE;

    struct landlock_ruleset_attr ruleset_attr;
    AIRY_MEMSET(&ruleset_attr, 0, sizeof(ruleset_attr));
    ruleset_attr.handled_access_fs = handled;

    int ruleset_fd =
        (int)syscall(SYS_landlock_create_ruleset, &ruleset_attr, sizeof(ruleset_attr), 0);
    if (ruleset_fd < 0)
        return -1;

    /* global_read=1：全盘只读基线（读文件/读目录/执行），rw_paths 叠加
     * 读写后对应目录可写，系统其余保持只读。global_read=0：无全局基线，
     * 仅 ro_paths/rw_paths 白名单路径可达（STRICT 白名单模式）。 */
    const uint64_t read_access = (uint64_t)LANDLOCK_ACCESS_FS_READ_FILE |
                                 LANDLOCK_ACCESS_FS_READ_DIR | LANDLOCK_ACCESS_FS_EXECUTE;

    if (sb->global_read && landlock_add_path(ruleset_fd, read_access, "/") != 0) {
        close(ruleset_fd);
        return -1;
    }

    if (sb->ro_paths) {
        for (size_t i = 0; sb->ro_paths[i] != NULL; i++) {
            if (landlock_add_path(ruleset_fd, read_access, sb->ro_paths[i]) != 0) {
                close(ruleset_fd);
                return -1;
            }
        }
    }

    if (sb->rw_paths) {
        for (size_t i = 0; sb->rw_paths[i] != NULL; i++) {
            if (landlock_add_path(ruleset_fd, handled, sb->rw_paths[i]) != 0) {
                close(ruleset_fd);
                return -1;
            }
        }
    }

    int rc = (int)syscall(SYS_landlock_restrict_self, ruleset_fd, 0);
    close(ruleset_fd);
    return rc;
}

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

int airy_native_sandbox_landlock_available(void)
{
#if defined(AIRY_HAVE_LANDLOCK)
    return landlock_abi() >= 1;
#else
    return 0;
#endif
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
    int rc_ll = landlock_apply(sb);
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

#else /* !__linux__ */

void airy_native_sandbox_init(airy_native_sandbox_t *sb)
{
    if (!sb)
        return;
    AIRY_MEMSET(sb, 0, sizeof(*sb));
    sb->global_read = 1;
}

int airy_native_sandbox_landlock_available(void)
{
    return 0;
}

int airy_native_sandbox_apply(const airy_native_sandbox_t *sb)
{
    if (!sb || !sb->enabled)
        return 0; /* 默认关闭 / NULL：零开销 no-op */

    /* 非 Linux 没有 Landlock/seccomp 原语。请求隔离时若静默返回 0，调用方
     * 会误以为边界已生效（fail-open）。macOS 由 seatbelt
     * （tool_d/os_sandbox_mac.c）、Windows 由作业对象各自承担隔离，本机制
     * 层必须显式报告“此平台无原生机制”，由调用方改用平台路径或中止。 */
    AIRY_LOG_ERROR("native sandbox: enabled=1 but Landlock/seccomp unavailable "
                   "on this platform");
    return -1;
}

int airy_seccomp_install(const airy_seccomp_rule_t *rules, size_t count,
                                int default_allow)
{
    (void)rules;
    (void)count;
    (void)default_allow;
    return -1; /* 非 Linux 无 seccomp BPF：调用方显式感知不可用 */
}

#endif /* __linux__ */
