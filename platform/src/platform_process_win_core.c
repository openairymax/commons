// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_process_win_core.c
 * @brief Windows 进程后端：启动/等待/终止/收割、命令捕获与派生。
 */

#include "platform_internal.h"

#if AIRY_PLATFORM_WINDOWS

/* CreateProcessA needs one contiguous block of NUL-separated "NAME=VALUE"
 * strings terminated by an empty string; build it from the POSIX-style
 * environment array. Caller frees the result. */
static char *win_env_block(char *const env[])
{
    size_t total = 1;
    for (int i = 0; env && env[i]; i++)
        total += strlen(env[i]) + 1;
    char *block = (char *)malloc(total);
    if (!block)
        return NULL;
    char *p = block;
    for (int i = 0; env && env[i]; i++) {
        size_t len = strlen(env[i]) + 1;
        AIRY_MEMCPY(p, env[i], len);
        p += len;
    }
    *p = '\0';
    return block;
}

/* Wire stdio handles for CreateProcessA: inherit parent stdio by default,
 * create/wire pipes for the requested redirections. Parent-side pipe ends
 * get the inherit flag stripped (a leaked parent end would keep the pipe
 * open in the child and suppress EOF). */
static int win_spawn_stdio(const airy_process_opt_t *opt, STARTUPINFOA *si, int in_pipe[2],
                           int out_pipe[2], int err_pipe[2])
{
    si->dwFlags = STARTF_USESTDHANDLES;
    si->hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si->hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si->hStdError = GetStdHandle(STD_ERROR_HANDLE);

    if (opt && opt->redirect_stdin && airy_pipe_create(in_pipe) != 0)
        return -1;
    if (opt && opt->redirect_stdout && airy_pipe_create(out_pipe) != 0)
        return -1;
    if (opt && opt->redirect_stderr && airy_pipe_create(err_pipe) != 0)
        return -1;

    if (in_pipe[0] >= 0) {
        si->hStdInput = (HANDLE)_get_osfhandle(in_pipe[0]);
        SetHandleInformation((HANDLE)_get_osfhandle(in_pipe[1]), HANDLE_FLAG_INHERIT, 0);
    }
    if (out_pipe[1] >= 0) {
        si->hStdOutput = (HANDLE)_get_osfhandle(out_pipe[1]);
        SetHandleInformation((HANDLE)_get_osfhandle(out_pipe[0]), HANDLE_FLAG_INHERIT, 0);
    }
    if (err_pipe[1] >= 0) {
        si->hStdError = (HANDLE)_get_osfhandle(err_pipe[1]);
        SetHandleInformation((HANDLE)_get_osfhandle(err_pipe[0]), HANDLE_FLAG_INHERIT, 0);
    }
    return 0;
}

int airy_process_start(const char *executable, char *const argv[], char *const envp[],
                       airy_process_info_t *proc)
{
    (void)envp;

    if (!proc)
        return AIRY_EINVAL;
    AIRY_MEMSET(proc, 0, sizeof(airy_process_info_t));

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    AIRY_MEMSET(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    AIRY_MEMSET(&pi, 0, sizeof(pi));

    char cmdline[4096];
    airy_win_build_argv(executable, argv, cmdline, sizeof(cmdline));

    BOOL success =
        CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP,
                       NULL, NULL, &si, &pi);

    if (!success) {
        return AIRY_EINVAL;
    }

    proc->process_handle = (void *)pi.hProcess;
    proc->thread_handle = (void *)pi.hThread;
    proc->pid = pi.dwProcessId;
    proc->job_handle = NULL;

    return 0;
}

int airy_process_wait(airy_process_info_t *proc, uint32_t timeout_ms, int *exit_code)
{
    if (!proc || !proc->process_handle)
        return AIRY_EINVAL;

    HANDLE h_process = (HANDLE)proc->process_handle;
    DWORD result = WaitForSingleObject(h_process, timeout_ms == 0 ? INFINITE : timeout_ms);
    if (result == WAIT_TIMEOUT) {
        return AIRY_ERR_TIMEOUT;
    }
    if (result != WAIT_OBJECT_0) {
        return AIRY_EINVAL;
    }

    DWORD code;
    if (!GetExitCodeProcess(h_process, &code)) {
        return AIRY_EINVAL;
    }

    if (exit_code) {
        *exit_code = (int)code;
    }

    CloseHandle(h_process);
    if (proc->thread_handle) {
        CloseHandle((HANDLE)proc->thread_handle);
        proc->thread_handle = NULL;
    }
    if (proc->job_handle) {
        CloseHandle((HANDLE)proc->job_handle);
        proc->job_handle = NULL;
    }
    proc->process_handle = NULL;

    return 0;
}

int airy_process_kill(airy_process_info_t *proc)
{
    if (!proc || !proc->process_handle)
        return AIRY_EINVAL;
    return TerminateProcess((HANDLE)proc->process_handle, 1) ? 0 : -1;
}

void airy_process_close_pipes(airy_process_info_t *proc)
{
    if (!proc)
        return;
    if (proc->thread_handle) {
        CloseHandle((HANDLE)proc->thread_handle);
        proc->thread_handle = NULL;
    }
    if (proc->job_handle) {
        CloseHandle((HANDLE)proc->job_handle);
        proc->job_handle = NULL;
    }
    if (proc->process_handle) {
        CloseHandle((HANDLE)proc->process_handle);
        proc->process_handle = NULL;
    }
}

/* 摘取输出：drain=0 只取当前就绪的一段（轮询路径），drain=1 阻塞读到 EOF
 * 或缓冲填满（子进程退出后的排空路径）。 */
static size_t win_pull(HANDLE pipe, char *output, size_t output_size, size_t off, int drain)
{
    char buf[4096];
    DWORD avail = 0;
    DWORD got;

    if (!output || output_size == 0)
        return off;
    for (;;) {
        if (!drain && (!PeekNamedPipe(pipe, NULL, 0, NULL, &avail, NULL) || avail == 0))
            return off;
        if (!ReadFile(pipe, buf, sizeof(buf) - 1, &got, NULL) || got == 0)
            return off;
        off = airy_cap_copy(output, output_size, off, buf, (size_t)got);
        if (!drain || off + 1 >= output_size)
            return off;
    }
}

/* 一轮采样：先判取消与超时（两者都直接终止进程并结束循环，残留数据不再
 * 回收），再摘取就绪输出，最后以 50ms 粒度探测退出。 */
static int win_cycle(HANDLE proc, HANDLE pipe, airy_cancel_token_t *tok,
                     uint64_t deadline_ms, int *timed_out, int *canceled,
                     char *output, size_t output_size, size_t *off)
{
    if (tok && airy_cancel_token_is_canceled(tok)) {
        *canceled = 1;
        TerminateProcess(proc, 1);
        return 1;
    }
    if (deadline_ms > 0 && airy_time_ms() >= deadline_ms) {
        *timed_out = 1;
        TerminateProcess(proc, 1);
        return 1;
    }
    *off = win_pull(pipe, output, output_size, *off, 0);
    return (WaitForSingleObject(proc, 50) == WAIT_OBJECT_0) ? 1 : 0;
}

int airy_process_run_capture_ex(const char *executable, char *const argv[], char *const envp[],
                                uint32_t timeout_ms, char *output, size_t output_size,
                                airy_cancel_token_t *cancel_token)
{
    (void)envp;
    char cmdline[4096];
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    HANDLE pipe_read = NULL;
    HANDLE pipe_write = NULL;
    size_t offset = 0;
    uint64_t deadline_ms;
    int timed_out = 0;
    int canceled = 0;
    DWORD exit_code = 1;

    /* 用 CreateProcess + 匿名管道替代 _popen：命令行不经 cmd.exe 解释，
     * 与 POSIX fork/execvp 的行为对齐，也不存在 shell 注入面。 */
    airy_win_build_argv(executable, argv, cmdline, sizeof(cmdline));
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&pipe_read, &pipe_write, &sa, 0))
        return AIRY_ERR_IO;
    SetHandleInformation(pipe_read, HANDLE_FLAG_INHERIT, 0);

    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = pipe_write;
    si.hStdError = pipe_write;
    si.hStdInput = NULL;
    ZeroMemory(&pi, sizeof(pi));

    /* CREATE_NO_WINDOW 与 airy_process_start 对齐，避免拉起控制台程序时闪窗 */
    if (!CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        CloseHandle(pipe_write);
        CloseHandle(pipe_read);
        return AIRY_ERR_EXEC_FAIL;
    }
    CloseHandle(pipe_write);

    airy_cap_seal(output, output_size, 0);
    deadline_ms = (timeout_ms > 0) ? airy_time_ms() + (uint64_t)timeout_ms : 0;
    while (!win_cycle(pi.hProcess, pipe_read, cancel_token, deadline_ms,
                      &timed_out, &canceled, output, output_size, &offset))
        ;
    if (!canceled && !timed_out)
        offset = win_pull(pipe_read, output, output_size, offset, 1);
    airy_cap_seal(output, output_size, offset);

    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pipe_read);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (canceled)
        return AIRY_PROCESS_RC_CANCELED;
    return timed_out ? -2 : (int)exit_code;
}

int airy_run_proc(const char *executable, char *const argv[],
                  const airy_process_opt_t *opt, uint32_t timeout_ms,
                  char *output, size_t output_size, airy_cancel_token_t *cancel_token)
{
    (void)opt;
    return airy_process_run_capture_ex(executable, argv, NULL, timeout_ms,
                                       output, output_size, cancel_token);
}

/* 沙箱启用时先以挂起态创建，加入作业对象后再恢复运行；作业对象关闭
 * 即终止全部子进程，避免逃逸后残留。未启用沙箱时 job 为空且 flags 不变。 */
static int win_job_init(const airy_process_opt_t *opt, DWORD *flags, HANDLE *job)
{
    *job = NULL;
    if (!opt || !opt->sandbox || !opt->sandbox->enabled)
        return 0;
    HANDLE j = CreateJobObjectA(NULL, NULL);
    if (!j)
        return -1;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;
    AIRY_MEMSET(&li, 0, sizeof(li));
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(j, JobObjectExtendedLimitInformation, &li, sizeof(li))) {
        CloseHandle(j);
        return -1;
    }
    *job = j;
    *flags |= CREATE_SUSPENDED;
    return 0;
}

static BOOL win_proc_launch(const char *cmdline, char *env_block, const char *workdir,
                            STARTUPINFOA *si, DWORD flags, HANDLE *job,
                            PROCESS_INFORMATION *pi)
{
    BOOL ok = CreateProcessA(NULL, (LPSTR)cmdline, NULL, NULL, TRUE, flags, env_block,
                             workdir, si, pi);
    if (env_block)
        free(env_block);
    if (ok && *job && !AssignProcessToJobObject(*job, pi->hProcess)) {
        TerminateProcess(pi->hProcess, 1);
        CloseHandle(pi->hProcess);
        CloseHandle(pi->hThread);
        CloseHandle(*job);
        *job = NULL;
        ok = FALSE;
    }
    if (ok && *job)
        ResumeThread(pi->hThread);
    return ok;
}

int airy_process_spawn(const char *executable, char *const argv[],
                       const airy_process_opt_t *opt, airy_process_info_t *proc)
{
    int in_pipe[2], out_pipe[2], err_pipe[2];
    int rc = airy_proc_prep(executable, argv, proc, in_pipe, out_pipe, err_pipe);
    if (rc != 0)
        return rc;

    STARTUPINFOA si;
    AIRY_MEMSET(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (win_spawn_stdio(opt, &si, in_pipe, out_pipe, err_pipe) != 0) {
        airy_pp_close(in_pipe);
        airy_pp_close(out_pipe);
        airy_pp_close(err_pipe);
        return AIRY_ERR_IO;
    }

    char cmdline[4096];
    airy_win_build_argv(executable, argv, cmdline, sizeof(cmdline));

    char *env_block = NULL;
    if (opt && opt->env) {
        env_block = win_env_block(opt->env);
        if (!env_block) {
            airy_pp_close(in_pipe);
            airy_pp_close(out_pipe);
            airy_pp_close(err_pipe);
            return AIRY_ERR_IO;
        }
    }

    PROCESS_INFORMATION pi;
    AIRY_MEMSET(&pi, 0, sizeof(pi));
    const char *workdir = (opt && opt->working_dir) ? opt->working_dir : NULL;
    HANDLE job = NULL;
    DWORD flags = CREATE_NO_WINDOW;
    if (win_job_init(opt, &flags, &job) != 0) {
        if (env_block)
            free(env_block);
        airy_pp_close(in_pipe);
        airy_pp_close(out_pipe);
        airy_pp_close(err_pipe);
        return AIRY_ERR_EXEC_FAIL;
    }
    BOOL ok = win_proc_launch(cmdline, env_block, workdir, &si, flags, &job, &pi);

    /* Child ends are owned by the child now; parent keeps only its ends */
    airy_pipe_close(&in_pipe[0]);
    airy_pipe_close(&out_pipe[1]);
    airy_pipe_close(&err_pipe[1]);

    if (!ok) {
        if (job)
            CloseHandle(job);
        airy_pp_close(in_pipe);
        airy_pp_close(out_pipe);
        airy_pp_close(err_pipe);
        return AIRY_ERR_EXEC_FAIL;
    }

    proc->process_handle = (void *)pi.hProcess;
    proc->thread_handle = (void *)pi.hThread;
    proc->job_handle = (void *)job;
    proc->pid = pi.dwProcessId;
    proc->stdin_fd = in_pipe[1];
    proc->stdout_fd = out_pipe[0];
    proc->stderr_fd = err_pipe[0];
    return 0;
}

int airy_process_reap(airy_process_info_t *proc, airy_exit_status_t *status)
{
    if (!proc || !proc->process_handle)
        return AIRY_EINVAL;

    HANDLE h_process = (HANDLE)proc->process_handle;
    if (WaitForSingleObject(h_process, INFINITE) != WAIT_OBJECT_0)
        return AIRY_EINVAL;

    DWORD code = 1;
    if (!GetExitCodeProcess(h_process, &code))
        return AIRY_EINVAL;

    if (status) {
        status->code = (int)code;
        status->signaled = false;
        status->signal = 0;
    }

    CloseHandle(h_process);
    proc->process_handle = NULL;
    if (proc->job_handle) {
        CloseHandle((HANDLE)proc->job_handle);
        proc->job_handle = NULL;
    }
    if (proc->thread_handle) {
        CloseHandle((HANDLE)proc->thread_handle);
        proc->thread_handle = NULL;
    }
    return 0;
}

#endif
