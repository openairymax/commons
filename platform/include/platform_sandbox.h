/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/*
 * @file platform_sandbox.h
 * @brief 原生执行沙箱（Landlock + seccomp）
 *
 * 去 docker 化的进程隔离：Linux 上叠加 Landlock（文件系统规则）+
 * seccomp（syscall BPF 过滤）两层原生沙箱。由 airy_process_spawn 在
 * fork 子进程 exec 前调用 airy_native_sandbox_apply 挂接；enabled=0（默认）
 * 为零开销 no-op，非 Linux 平台（macOS/Windows）也为 no-op，进程隔离
 * 由各平台原生机制承担。
 *
 * 安全模型（默认只读）：
 *   - Landlock：restrict 后进程只能访问显式允许的路径。默认允许
 *     "/" 只读（读文件/读目录/执行），rw_paths 叠加读写权限，
 *     ro_paths 叠加额外只读路径。
 *   - seccomp：deny-list 拦截特权/危险 syscall（ptrace、模块加载、
 *     内核执行、进程内存写入等）；deny_network=1 时额外拦截网络族。
 *
 * @see platform.h aggregate entry
 */

#ifndef AIRY_RT_PLATFORM_SANDBOX_H
#define AIRY_RT_PLATFORM_SANDBOX_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Native execution sandbox configuration.
 *
 * @note Thread-safe: N/A (const configuration)
 * @note 仅 Linux 生效；macOS/Windows 恒为 no-op。
 */
typedef struct airy_native_sandbox {
    int enabled;                 /* 0 = disabled（默认，零开销 no-op） */
    int deny_network;            /* 1 = seccomp 拦截 network syscall 族 */
    int global_read;             /* 1 = 默认 "/" 只读基线（白名单叠加写）；
                                    0 = 无全局基线，仅 ro/rw_paths 白名单可达 */
    const char *const *ro_paths; /* Landlock 追加只读路径（NULL 结尾数组，可 NULL） */
    const char *const *rw_paths; /* Landlock 读写路径（NULL 结尾数组，可 NULL） */
} airy_native_sandbox_t;

/**
 * @brief Initialize a sandbox config to the disabled default.
 * @param sb [in/out] sandbox config (must not be NULL)
 */
void airy_native_sandbox_init(airy_native_sandbox_t *sb);

/**
 * @brief Probe Landlock availability (kernel >= 5.13 with UAPI header).
 * @return 1 = available; 0 = unavailable（含非 Linux 平台）。调用方按
 *         自身策略决定 fail-closed 或降级。
 */
int airy_native_sandbox_landlock_available(void);

/**
 * @brief Apply the sandbox to the current process (fork child, pre-exec).
 *
 * Linux: enabled=1 时应用 Landlock 规则 + seccomp filter。成功后当前
 * 进程无法回退。enabled=0 或非 Linux 平台返回 0（no-op）。
 *
 * @param sb [in] sandbox config (may be NULL -> no-op)
 * @return 0 = applied or no-op; non-zero = application failed（调用方
 *         应终止 exec 并上报）
 * @note Thread-safe: N/A（仅 fork 子进程单线程上下文调用）
 */
int airy_native_sandbox_apply(const airy_native_sandbox_t *sb);

/**
 * @brief 调用方自备的 seccomp 规则（策略在调用方，机制在本层）。
 */
#define AIRY_SECCOMP_RULES_MAX 256u

typedef struct airy_seccomp_rule {
    unsigned int syscall_nr; /* __NR_* 系统调用号 */
    int allow;               /* 1 = 允许；0 = 拒绝（EPERM） */
} airy_seccomp_rule_t;

/**
 * @brief 按调用方规则集安装 seccomp BPF 过滤器（仅 Linux 生效）。
 *
 * 过滤器先做架构校验（非本架构 kill），再按 default_allow 裁决：
 * default_allow=1 时命中 allow=0 的规则返回 EPERM，其余放行；
 * default_allow=0 时命中 allow=1 的规则放行，其余返回 EPERM。
 * 与默认裁决同向的规则不下发指令（内核过滤器按最坏情况定尺）。
 *
 * @param rules [in] 规则数组（可 NULL，仅当 count=0）
 * @param count [in] 规则条数（上限 AIRY_SECCOMP_RULES_MAX）
 * @param default_allow [in] 未命中规则的裁决：1 = 放行，0 = 拒绝
 * @return 0 = 已安装或本平台无 seccomp 层；非 0 = 安装失败（fail-closed，
 *         调用方须据此拒绝继续执行，不得当作已启用）
 * @note Thread-safe: N/A（安装后对当前进程不可逆）
 * @note 非 Linux：返回 0（进程隔离由平台原生机制承担）
 */
int airy_seccomp_install(const airy_seccomp_rule_t *rules, size_t count, int default_allow);

#ifdef __cplusplus
}
#endif

#endif /* AIRY_RT_PLATFORM_SANDBOX_H */
