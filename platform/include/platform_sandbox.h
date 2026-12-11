/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/*
 * @file platform_sandbox.h
 * @brief 原生执行沙箱（Landlock + seccomp）
 *
 * 去 docker 化的进程隔离：Linux 上叠加 Landlock（文件系统规则）+
 * seccomp（syscall BPF 过滤）两层原生沙箱。由 airy_process_spawn 在
 * fork 子进程 exec 前调用 airy_native_sandbox_apply 挂接；enabled=0（默认）
 * 为零开销 no-op。非 Linux 平台本层无对应原语：enabled=1 时显式返回
 * 不支持，进程隔离须改由各平台原生机制承担（macOS seatbelt、Windows
 * 作业对象）。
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

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Native execution sandbox configuration.
 *
 * @note Thread-safe: N/A (const configuration)
 * @note 仅 Linux 生效；macOS/Windows 上 enabled=1 返回不支持。
 */
typedef struct airy_native_sandbox {
    int enabled;                 /* 0 = disabled（默认，零开销 no-op） */
    int deny_network;            /* 1 = seccomp 拦截 network syscall 族 */
    int global_read;             /* 1 = 默认 "/" 只读基线（白名单叠加写）；
                                    0 = 无全局基线，仅 ro/rw_paths 白名单可达 */
    int allow_no_landlock;       /* 1 = 内核无 Landlock 时降级为 seccomp-only；
                                    0 = 任一机制层缺失即失败（默认，fail-closed） */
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
 * 进程无法回退。enabled=0 或 sb 为 NULL 时返回 0（no-op）。
 * allow_no_landlock=1 且内核无 Landlock 时降级为 seccomp-only 并返回 0；
 * 其余任一层失败仍返回非零。
 * 非 Linux：本层无 Landlock/seccomp 原语，enabled=1 时显式返回非零
 * （fail-closed），调用方应改用平台原生隔离（macOS seatbelt、Windows
 * 作业对象）或中止执行。
 *
 * @param sb [in] sandbox config (may be NULL -> no-op)
 * @return 0 = applied or no-op; non-zero = application failed（调用方
 *         应终止 exec 并上报）
 * @note Thread-safe: N/A（仅 fork 子进程单线程上下文调用）
 */
int airy_native_sandbox_apply(const airy_native_sandbox_t *sb);

/**
 * @brief 单条 seccomp 规则（syscall 号 + 放行/拒绝）。
 */
typedef struct airy_seccomp_rule {
    unsigned int syscall_nr; /**< Linux syscall 号（__NR_*） */
    int allow;               /**< 1 = 放行；0 = 返回 EPERM 拒绝 */
} airy_seccomp_rule_t;

/**
 * @brief 仅安装 seccomp BPF 过滤层（不含 Landlock）。
 *
 * 供需要"策略由调用方定义"的模块（如 cupolas 运行时防护）使用：
 * 按 rules 逐条生成 BPF 判定，未命中时按 default_allow 放行或拒绝。
 * 成功后对当前进程不可回退。
 *
 * @param rules [in] 规则数组（可 NULL，count 须为 0）
 * @param count [in] 规则数（上限 1000，受 BPF 指令数约束）
 * @param default_allow [in] 1 = 默认放行；0 = 默认拒绝（EPERM）
 * @return 0 = 已安装；非 0 = 失败（含平台不支持、规则未知、无 CAP）
 * @note Thread-safe: 否（仅进程单线程上下文调用）
 */
int airy_seccomp_install(const airy_seccomp_rule_t *rules, size_t count,
                                int default_allow);


#ifdef __cplusplus
}
#endif

#endif /* AIRY_RT_PLATFORM_SANDBOX_H */
