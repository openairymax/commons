// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_sandbox_landlock.c
 * @brief Linux 原生沙箱 Landlock 文件系统规则层。
 *
 * 承接 platform_sandbox.c 拆出的 Landlock 域：UAPI 自备、ABI 探测、
 * 路径规则构建与 restrict_self。seccomp BPF 层仍在 platform_sandbox.c，
 * 两层经内部入口 airy_ll_apply 串联；公共 API 与非 Linux 报告语义不变。
 */

#if defined(__linux__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif

#include "platform_internal.h"
#include "platform_sandbox.h"

#if defined(__linux__)

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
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

int airy_ll_apply(const airy_native_sandbox_t *sb)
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

int airy_native_sandbox_landlock_available(void)
{
    return landlock_abi() >= 1;
}

#else /* !__linux__ */

int airy_native_sandbox_landlock_available(void)
{
    return 0;
}

#endif /* __linux__ */
