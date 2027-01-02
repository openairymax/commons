// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_process.c
 * @brief 进程管理域：公共辅助与 POSIX 进程后端（Windows 后端见
 *        platform_process_win_core.c）。
 */

#include "platform_internal.h"

#if !AIRY_PLATFORM_WINDOWS

/* post-fork exec failure diagnostics: snprintf/strerror are unsafe in the
 * forked child of a multithreaded parent (malloc lock), so errno is
 * hand-formatted with plain write() calls; the message is captured by the
 * parent through the stderr pipe. */
static void exec_fail_diag(void)
{
    static const char hdr[] = "[airy] execvp errno=";
    char digits[12];
    int d = 0;
    int v = errno;
    /* write() results are intentionally ignored (best-effort,
     * async-signal-safe); (void) does not silence warn_unused_result,
     * so route through an ignored variable. */
    ssize_t ignored;
    ignored = write(STDERR_FILENO, hdr, sizeof(hdr) - 1);
    (void)ignored;
    if (v == 0)
        digits[d++] = '0';
    while (v > 0 && d < (int)sizeof(digits) - 1) {
        digits[d++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (d > 0) {
        ignored = write(STDERR_FILENO, &digits[--d], 1);
        (void)ignored;
    }
    ignored = write(STDERR_FILENO, "\n", 1);
    (void)ignored;
}

/* Child-side wiring between fork and exec; never returns (_exit).
 * Exit codes: 126 = chdir/sandbox failure ("found but cannot run"),
 * 127 = exec failure (errno diagnostic on stderr). */
static void spawn_child(const char *executable, char *const argv[], const airy_process_opt_t *opt,
                        int in_pipe[2], int out_pipe[2], int err_pipe[2])
{
    /* O-110：子进程自建进程组，超时/取消时父进程可对整组发信号，
     * 避免工具派生的孙进程在父进程退出后成为孤儿并继续占用资源。
     * 失败不致命（可能已被 setpgid 或处于受限环境），继续 exec。 */
    (void)setpgid(0, 0);

    if (opt && opt->working_dir && chdir(opt->working_dir) != 0)
        _exit(126);

    if (in_pipe[0] >= 0) {
        dup2(in_pipe[0], STDIN_FILENO);
        close(in_pipe[0]);
        close(in_pipe[1]);
    }
    if (out_pipe[1] >= 0) {
        close(out_pipe[0]);
        dup2(out_pipe[1], STDOUT_FILENO);
        close(out_pipe[1]);
    }
    if (err_pipe[1] >= 0) {
        close(err_pipe[0]);
        dup2(err_pipe[1], STDERR_FILENO);
        close(err_pipe[1]);
    }

    /* R-3: spawn/start launch external system tools (git, dig,
     * docker/podman, ...). The airymaxrt launcher exports $AIRY_HOME/lib
     * through LD_LIBRARY_PATH for the runtime's own binaries; leaking that
     * into an external tool makes it load ABI-mismatched runtime .so files
     * and fail (e.g. curl: "libcurl.so.4: no version information
     * available"), which surfaces as "various tools unusable / cannot
     * reach the network". Clear it before applying env so an explicit
     * caller-provided value still wins. The daemon process keeps its own
     * LD_LIBRARY_PATH; only the child and its descendants are cleaned. */
    unsetenv("LD_LIBRARY_PATH");
    if (opt && opt->env) {
        for (int i = 0; opt->env[i]; i++)
            putenv(opt->env[i]);
    }

    /* Native sandbox (Landlock + seccomp), applied just before exec;
     * failure aborts the exec (exit 126). Non-Linux reports unsupported
     * when enabled, so a requested boundary is never silently skipped. */
    if (opt && opt->sandbox && opt->sandbox->enabled && airy_native_sandbox_apply(opt->sandbox) != 0)
        _exit(126);

    /* flawfinder: ignore - executable and argv are caller-controlled, not arbitrary user input
     */
    execvp(executable, argv);
    exec_fail_diag();
    _exit(127);
}

int airy_process_start(const char *executable, char *const argv[], char *const envp[],
                       airy_process_info_t *proc)
{
    /* Thin wrapper over spawn: stdout+stderr piped, stdin inherited,
     * no sandbox/working_dir (historical start contract). */
    airy_process_opt_t opt;
    AIRY_MEMSET(&opt, 0, sizeof(opt));
    opt.env = envp;
    opt.redirect_stdout = 1;
    opt.redirect_stderr = 1;
    return airy_process_spawn(executable, argv, &opt, proc);
}

int airy_process_wait(airy_process_info_t *proc, uint32_t timeout_ms, int *exit_code)
{
    int status;
    pid_t result;

    if (timeout_ms == 0) {
        result = waitpid(proc->pid, &status, 0);
    } else {
        /* 单调时钟 deadline 轮询：修复 <1s 超时误报与 ts 不递减导致
         * 超时预算不准（子进程在睡眠期间退出时误报 AIRY_ERR_TIMEOUT，
         * 且子进程未被收割成僵尸）。 */
        uint64_t deadline_ms = airy_time_ms() + (uint64_t)timeout_ms;

        sigset_t mask, old_mask;
        sigemptyset(&mask);
        sigaddset(&mask, SIGCHLD);
        sigprocmask(SIG_BLOCK, &mask, &old_mask);

        for (;;) {
            result = waitpid(proc->pid, &status, WNOHANG);
            if (result != 0)
                break;
            uint64_t now_ms = airy_time_ms();
            if (now_ms >= deadline_ms) {
                result = 0;
                break;
            }
            /* 以 10ms 分片睡眠：整段睡满会在子进程提前退出时把调用方
             * 拖到超时上限，短命令的等待延迟与后台进程的及时收割都受损。 */
            uint64_t remain_ms = deadline_ms - now_ms;
            uint64_t slice_ms = remain_ms < 10 ? remain_ms : 10;
            struct timespec ts;
            ts.tv_sec = (time_t)(slice_ms / 1000);
            ts.tv_nsec = (long)((slice_ms % 1000) * 1000000);
            nanosleep(&ts, NULL);
        }

        sigprocmask(SIG_SETMASK, &old_mask, NULL);

        if (result == 0) {
            return AIRY_ERR_TIMEOUT;
        }
    }

    if (result < 0) {
        return AIRY_EINVAL;
    }

    if (WIFEXITED(status)) {
        if (exit_code) {
            *exit_code = WEXITSTATUS(status);
        }
    } else if (WIFSIGNALED(status)) {
        if (exit_code) {
            *exit_code = -WTERMSIG(status);
        }
    }

    return 0;
}

int airy_process_kill(airy_process_info_t *proc)
{
    pid_t pid;
    int rc;

    if (!proc || proc->pid <= 0)
        return AIRY_EINVAL;
    pid = (pid_t)proc->pid;
    rc = kill(-pid, SIGTERM);
    if (rc != 0)
        rc = kill(pid, SIGTERM);
    if (rc == 0) {
        airy_sleep_ms(50);
        rc = kill(-pid, SIGKILL);
        if (rc != 0)
            rc = kill(pid, SIGKILL);
    }
    if (rc != 0 && errno == ESRCH)
        return 0;
    return rc;
}

void airy_process_close_pipes(airy_process_info_t *proc)
{
    if (!proc)
        return;
    if (proc->stdout_fd >= 0) {
        close(proc->stdout_fd);
        proc->stdout_fd = -1;
    }
    if (proc->stderr_fd >= 0) {
        close(proc->stderr_fd);
        proc->stderr_fd = -1;
    }
    if (proc->stdin_fd >= 0) {
        close(proc->stdin_fd);
        proc->stdin_fd = -1;
    }
}

/* 把仍打开的 stdout/stderr 填入读集；两个都 EOF 时返回 -1。 */
static int posix_rfds(airy_process_info_t *proc, fd_set *rfds)
{
    int max_fd = -1;

    FD_ZERO(rfds);
    if (proc->stdout_fd >= 0) {
        FD_SET(proc->stdout_fd, rfds);
        max_fd = proc->stdout_fd;
    }
    if (proc->stderr_fd >= 0) {
        FD_SET(proc->stderr_fd, rfds);
        if (proc->stderr_fd > max_fd)
            max_fd = proc->stderr_fd;
    }
    return max_fd;
}

/* 分片等待上限 100ms；deadline 更近时收缩到剩余时间。EINTR 交由调用方
 * 重新走一轮，以便重新检查取消与超时。 */
static int posix_wait(int max_fd, fd_set *rfds, uint64_t deadline_ms)
{
    uint32_t slice_ms = 100;
    struct timeval tv;

    if (deadline_ms > 0) {
        uint64_t now = airy_time_ms();
        uint64_t remain = (deadline_ms > now) ? deadline_ms - now : 0;

        if (remain < slice_ms)
            slice_ms = (uint32_t)remain;
    }
    tv.tv_sec = slice_ms / 1000U;
    tv.tv_usec = (slice_ms % 1000U) * 1000U;
    return select(max_fd + 1, rfds, NULL, NULL, &tv);
}

/* 读一段并追加；对端关闭即摘掉该描述符，避免下一轮对 EOF fd 空转。 */
static size_t posix_take(int *fd, char *output, size_t output_size, size_t off)
{
    char buf[4096];
    ssize_t n = read(*fd, buf, sizeof(buf));

    if (n <= 0) {
        close(*fd);
        *fd = -1;
        return off;
    }
    return airy_cap_copy(output, output_size, off, buf, (size_t)n);
}

/* 两个管道都 EOF 后仍需在 deadline 与取消约束内回收：非阻塞 waitpid
 * 轮询，超时先杀进程组再阻塞收割，避免 close(1/2) 的子进程卡死调用方。 */
static int posix_reap(airy_process_info_t *proc, airy_cancel_token_t *tok,
                      uint64_t deadline_ms, int *timed_out)
{
    for (;;) {
        int status = 0;
        pid_t r = waitpid(proc->pid, &status, WNOHANG);

        if (r == proc->pid) {
            if (WIFEXITED(status))
                return WEXITSTATUS(status);
            if (WIFSIGNALED(status))
                return -WTERMSIG(status);
            return -1;
        }
        if (r < 0 && errno != EINTR)
            return -1;
        if (tok && airy_cancel_token_is_canceled(tok)) {
            airy_process_kill(proc);
            (void)waitpid(proc->pid, &status, 0);
            return AIRY_PROCESS_RC_CANCELED;
        }
        if (!*timed_out && deadline_ms > 0 && airy_time_ms() >= deadline_ms) {
            *timed_out = 1;
            airy_process_kill(proc);
        }
        if (*timed_out) {
            (void)waitpid(proc->pid, &status, 0);
            return WIFSIGNALED(status) ? -WTERMSIG(status) : -1;
        }
        airy_sleep_ms(10);
    }
}

/* 一轮事件循环：判取消 → 判超时 → 等可读 → 摘取 → 判 EOF。返回非 0 表示
 * 继续下一轮；返回 0 表示已进终态，*status 带出结果。取消靠短分片 select
 * 轮询实现：cancel_token.h 目前没有注销接口，注册回调会留下悬垂栈上下文。 */
static int posix_cycle(airy_process_info_t *proc, airy_cancel_token_t *tok,
                       uint64_t deadline_ms, int *timed_out, size_t *off,
                       char *output, size_t output_size, int *status)
{
    fd_set rfds;
    int max_fd;
    int ready;

    if (tok && airy_cancel_token_is_canceled(tok)) {
        airy_process_kill(proc);
        airy_process_wait(proc, 0, status);
        *status = AIRY_PROCESS_RC_CANCELED;
        return 0;
    }
    if (!*timed_out && deadline_ms > 0 && airy_time_ms() >= deadline_ms) {
        *timed_out = 1;
        airy_process_kill(proc);
    }
    max_fd = posix_rfds(proc, &rfds);
    if (max_fd < 0) {
        *status = posix_reap(proc, tok, deadline_ms, timed_out);
        return 0;
    }
    ready = posix_wait(max_fd, &rfds, deadline_ms);
    if (ready < 0)
        return (errno == EINTR) ? 1 : 0;
    if (ready == 0)
        return 1;
    if (proc->stdout_fd >= 0 && FD_ISSET(proc->stdout_fd, &rfds))
        *off = posix_take(&proc->stdout_fd, output, output_size, *off);
    if (proc->stderr_fd >= 0 && FD_ISSET(proc->stderr_fd, &rfds))
        *off = posix_take(&proc->stderr_fd, output, output_size, *off);
    return 1;
}

static int posix_capture(airy_process_info_t *proc, uint32_t timeout_ms,
                         airy_cancel_token_t *cancel_token, char *output,
                         size_t output_size)
{
    size_t offset = 0;
    uint64_t deadline_ms = (timeout_ms > 0) ? airy_time_ms() + (uint64_t)timeout_ms : 0;
    int timed_out = 0;
    int status = -1;

    airy_cap_seal(output, output_size, 0);
    while (posix_cycle(proc, cancel_token, deadline_ms, &timed_out,
                       &offset, output, output_size, &status))
        ;
    airy_process_close_pipes(proc);
    airy_cap_seal(output, output_size, offset);
    return timed_out ? -2 : status;
}

int airy_process_run_capture_ex(const char *executable, char *const argv[], char *const envp[],
                                uint32_t timeout_ms, char *output, size_t output_size,
                                airy_cancel_token_t *cancel_token)
{
    airy_process_info_t proc;

    if (airy_process_start(executable, argv, envp, &proc) != 0)
        return AIRY_ERR_EXEC_FAIL;
    return posix_capture(&proc, timeout_ms, cancel_token, output, output_size);
}

int airy_run_proc(const char *executable, char *const argv[],
                  const airy_process_opt_t *opt, uint32_t timeout_ms,
                  char *output, size_t output_size, airy_cancel_token_t *cancel_token)
{
    airy_process_opt_t run_opt;
    airy_process_info_t proc;

    AIRY_MEMSET(&run_opt, 0, sizeof(run_opt));
    if (opt)
        run_opt = *opt;
    run_opt.redirect_stdin = 0;
    run_opt.redirect_stdout = 1;
    run_opt.redirect_stderr = 1;
    if (airy_process_spawn(executable, argv, &run_opt, &proc) != 0)
        return AIRY_ERR_EXEC_FAIL;
    return posix_capture(&proc, timeout_ms, cancel_token, output, output_size);
}

int airy_process_spawn(const char *executable, char *const argv[],
                       const airy_process_opt_t *opt, airy_process_info_t *proc)
{
    int in_pipe[2], out_pipe[2], err_pipe[2];
    int rc = airy_proc_prep(executable, argv, proc, in_pipe, out_pipe, err_pipe);
    if (rc != 0)
        return rc;

    if (opt && opt->redirect_stdin && airy_pipe_create(in_pipe) != 0)
        return AIRY_ERR_IO;
    if (opt && opt->redirect_stdout && airy_pipe_create(out_pipe) != 0)
        goto fail;
    if (opt && opt->redirect_stderr && airy_pipe_create(err_pipe) != 0)
        goto fail;

    pid_t pid = fork();
    if (pid < 0)
        goto fail;
    if (pid == 0)
        spawn_child(executable, argv, opt, in_pipe, out_pipe, err_pipe);

    /* parent: 与子进程竞态收敛到同一进程组，保证 kill(-pid) 一定命中。 */
    (void)setpgid(pid, pid);

    /* parent: drop child ends, keep parent ends */
    airy_pipe_close(&in_pipe[0]);
    airy_pipe_close(&out_pipe[1]);
    airy_pipe_close(&err_pipe[1]);

    proc->pid = pid;
    proc->stdin_fd = in_pipe[1];
    proc->stdout_fd = out_pipe[0];
    proc->stderr_fd = err_pipe[0];
    return 0;

fail:
    airy_pp_close(in_pipe);
    airy_pp_close(out_pipe);
    airy_pp_close(err_pipe);
    return AIRY_ERR_IO;
}

int airy_process_reap(airy_process_info_t *proc, airy_exit_status_t *status)
{
    if (!proc || proc->pid < 0)
        return AIRY_EINVAL;
    int s = 0;
    pid_t ret;
    do {
        ret = waitpid(proc->pid, &s, 0);
    } while (ret < 0 && errno == EINTR);
    if (ret != proc->pid)
        return AIRY_EINVAL;
    if (status) {
        status->signaled = WIFSIGNALED(s) ? true : false;
        status->signal = WIFSIGNALED(s) ? WTERMSIG(s) : 0;
        status->code = WIFEXITED(s) ? WEXITSTATUS(s) : 0;
    }
    proc->pid = (airy_pid_t)-1;
    return 0;
}

#endif

/* Platform-independent: both back ends capture via *_ex; hoisted out of the
 * conditional so the delegate is defined once instead of per platform. */
int airy_process_run_capture(const char *executable, char *const argv[], char *const envp[],
                             uint32_t timeout_ms, char *output, size_t output_size)
{
    return airy_process_run_capture_ex(executable, argv, envp, timeout_ms, output, output_size,
                                       NULL);
}
