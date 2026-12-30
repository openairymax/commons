// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_platform_sandbox.c
 * @brief platform_sandbox 单元测试（机制 SSoT 唯一测试，§204 自 cupolas 迁入）
 *
 * 覆盖：配置契约（init 清零 / global_read 默认 / NULL 与 disabled 零开销
 * no-op）与真实 Landlock/seccomp 行为（fork 子进程 exec、rw_paths 写
 * 放行 + 外部写拒绝、deny_network 下网络调用被拒）。macOS 走 seatbelt
 * 探测 connect 拒绝；无原生机制的平台按失败语义测试。
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

#ifdef __linux__
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define TEST_ASSERT(condition, message)              \
    do {                                             \
        if (!(condition)) {                          \
            fprintf(stderr, "FAIL: %s\n", message);  \
            return 1;                                \
        }                                            \
    } while (0)

#define TEST_RUN(test_func)                                    \
    do {                                                       \
        printf("Running %s...\n", #test_func);                 \
        if (test_func() != 0) {                                \
            fprintf(stderr, "Test failed: %s\n", #test_func); \
            failed_tests++;                                    \
        } else {                                               \
            printf("PASS: %s\n", #test_func);                  \
            passed_tests++;                                    \
        }                                                      \
    } while (0)

static int passed_tests = 0;
static int failed_tests = 0;

static int test_sandbox_init(void)
{
    airy_native_sandbox_t sb;
    airy_native_sandbox_init(&sb);
    TEST_ASSERT(sb.enabled == 0, "init clears enabled");
    TEST_ASSERT(sb.deny_network == 0, "init clears deny_network");
    TEST_ASSERT(sb.global_read == 1, "init defaults global_read to 1");
    TEST_ASSERT(sb.ro_paths == NULL && sb.rw_paths == NULL,
                "init clears path lists");
    airy_native_sandbox_init(NULL); /* NULL 安全 */
    return 0;
}

static int test_sandbox_noop(void)
{
    airy_native_sandbox_t sb;
    airy_native_sandbox_init(&sb);
    TEST_ASSERT(airy_native_sandbox_apply(&sb) == 0,
                "disabled sandbox apply must be a no-op");
    return 0;
}

/* 规则数超上限（>1000，受 BPF 指令数约束）必须在安装前拒绝，
 * 避免装到一半的过滤器；无 seccomp 头文件与非 Linux 平台同样显式
 * 返回非 0，调用方可感知不可用。 */
static int test_seccomp_guard(void)
{
    TEST_ASSERT(airy_seccomp_install(NULL, 1001, 1) != 0,
                "oversized rule set must be rejected");
    return 0;
}

#ifdef __linux__
/* seccomp 真实安装回归（0.1.21 focal GCC 9 事故）：构建期能力探测失败时
 * airy_seccomp_install 被静默编成恒返回 -1 的桩，而旧用例把 apply 失败一律
 * 当 SKIP，CI 因此长期绿、发布 e2e 却因安全穹顶 fail-closed 拒绝启动。
 * 此用例对「编译期丢失」硬失败：子进程装一条 getppid 拒绝规则并验证 EPERM。 */
static int test_seccomp_real_install(void)
{
    pid_t pid = fork();
    if (pid < 0)
        return 1;
    if (pid == 0) {
        airy_seccomp_rule_t rule = {(unsigned int)SYS_getppid, 0};
        if (airy_seccomp_install(&rule, 1, 1) != 0)
            _exit(125); /* 构建期未编入或运行环境拒绝安装 */
        errno = 0;
        long rc = syscall(SYS_getppid);
        if (rc != -1 || errno != EPERM)
            _exit(126); /* 过滤器已装但规则未生效 */
        _exit(0);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0)
        return 1;
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    TEST_ASSERT(code != 125,
                "seccomp BPF must be compiled in (build/CI capability loss)");
    TEST_ASSERT(code == 0, "deny rule must return EPERM");
    return 0;
}
#endif

static int test_sandbox_null(void)
{
    TEST_ASSERT(airy_native_sandbox_apply(NULL) == 0, "NULL sandbox must be a no-op");
    TEST_ASSERT(airy_native_sandbox_landlock_available() == 0 ||
                    airy_native_sandbox_landlock_available() == 1,
                "landlock_available must return a boolean");
    return 0;
}

#if defined(__linux__)

/* 子进程内应用沙箱并执行命令；返回子进程退出码（-1 = fork/wait 失败）。 */
static int run_in_sandbox(const airy_native_sandbox_t *sb, char *const argv[])
{
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        if (airy_native_sandbox_apply(sb) != 0)
            _exit(126); /* 沙箱应用失败（如内核不支持 Landlock） */
        execvp(argv[0], argv);
        _exit(127); /* exec 失败 */
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0)
        return -1;
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    return -2; /* signaled */
}

/* 子进程内：验证 rw_paths 可写（目录 + 非目录文件）+ 外部只读路径写被拒。
 * 退出码：0 = 断言全部成立；其他 = 失败类型。 */
static void probe_write(const char *rw_file, const char *rw_node,
                        const char *outside_file)
{
    int fd = open(rw_file, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd < 0)
        _exit(21); /* rw_paths 内写入被拒 */
    close(fd);

    fd = open(rw_node, O_WRONLY);
    if (fd < 0)
        _exit(23); /* 非目录 rw 路径写入被拒（目录专属位未正确裁剪） */
    close(fd);

    fd = open(outside_file, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd >= 0) {
        close(fd);
        unlink(outside_file);
        _exit(22); /* 外部路径本应被 Landlock 拒绝 */
    }
    _exit(0);
}

static int test_sandbox_enabled_exec(void)
{
    char *const argv[] = {"/bin/echo", "sandbox-ok", NULL};
    const char *rw_paths[] = {"/tmp", NULL};
    airy_native_sandbox_t sb;
    airy_native_sandbox_init(&sb);
    sb.enabled = 1;
    sb.rw_paths = rw_paths;

    int code = run_in_sandbox(&sb, argv);
    if (code == 126) {
        printf("SKIP: enabled exec (Landlock unavailable)\n");
        return 0;
    }
    TEST_ASSERT(code == 0, "echo succeeds inside sandbox");
    return 0;
}

static int test_sandbox_write_restriction(void)
{
    char rw_dir[] = "/tmp/sandbox_rw_XXXXXX";
    if (mkdtemp(rw_dir) == NULL) {
        printf("SKIP: write restriction (mkdtemp failed)\n");
        return 0;
    }
    char rw_file[256];
    char outside_file[] = "/tmp/sandbox_outside_denied.txt";
    snprintf(rw_file, sizeof(rw_file), "%s/probe.txt", rw_dir);

    /* "/dev/null" 为非目录 rw 路径：回归目录专属位 EINVAL 裁剪（§204）。 */
    const char *rw_paths[] = {rw_dir, "/dev/null", NULL};
    airy_native_sandbox_t sb;
    airy_native_sandbox_init(&sb);
    sb.enabled = 1;
    sb.rw_paths = rw_paths;

    pid_t pid = fork();
    if (pid == 0) {
        if (airy_native_sandbox_apply(&sb) != 0)
            _exit(126); /* 内核不支持 Landlock：父进程 SKIP */
        probe_write(rw_file, "/dev/null", outside_file);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;

    unlink(rw_file);
    rmdir(rw_dir);
    unlink(outside_file);

    if (code == 126) {
        printf("SKIP: write restriction (Landlock unavailable)\n");
        return 0;
    }
    TEST_ASSERT(code == 0, "rw_paths writable, outside read-only denied");
    return 0;
}

static int test_sandbox_deny_network(void)
{
    airy_native_sandbox_t sb;
    airy_native_sandbox_init(&sb);
    sb.enabled = 1;
    sb.deny_network = 1;

    pid_t pid = fork();
    if (pid == 0) {
        if (airy_native_sandbox_apply(&sb) != 0)
            _exit(126);
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd >= 0) {
            close(fd);
            _exit(31); /* 网络未被阻止 */
        }
        _exit(errno == EPERM ? 0 : 32); /* 0 = seccomp 返回 EPERM */
    }
    int status = 0;
    waitpid(pid, &status, 0);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;

    if (code == 126) {
        printf("SKIP: deny_network (sandbox apply unavailable)\n");
        return 0;
    }
    TEST_ASSERT(code == 0, "socket() denied with EPERM under deny_network");
    return 0;
}

static int test_sandbox_unsupported(void)
{
    printf("SKIP: unsupported-platform report (Linux has native mechanism)\n");
    return 0;
}

#elif defined(__APPLE__)

static int test_seccomp_real_install(void)
{
    printf("SKIP: seccomp install (non-Linux)\n");
    return 0;
}

static int test_sandbox_enabled_exec(void)
{
    printf("SKIP: enabled exec (non-Linux)\n");
    return 0;
}

static int test_sandbox_write_restriction(void)
{
    printf("SKIP: write restriction (non-Linux)\n");
    return 0;
}

static int test_sandbox_deny_network(void)
{
    printf("SKIP: deny_network (non-Linux)\n");
    return 0;
}

/* Apple 使用 seatbelt：fork 子进程应用 enabled 配置后对外连接必须被拒绝。
 * seatbelt 在 deny default 下仍可能放行 socket() 建描述符，网络门禁实际
 * 在 connect/bind 的 network-outbound/network-inbound 判定上，因此探测
 * 落在 connect()；socket() 本身被拒视为同样满足隔离。 */
static int test_sandbox_unsupported(void)
{
    airy_native_sandbox_t sb;
    airy_native_sandbox_init(&sb);
    TEST_ASSERT(airy_native_sandbox_apply(&sb) == 0,
                "disabled sandbox stays a no-op");
    sb.enabled = 1;
    sb.deny_network = 1;

    pid_t pid = fork();
    if (pid == 0) {
        struct sockaddr_in sa;
        int fd;
        int rc;
        if (airy_native_sandbox_apply(&sb) != 0)
            _exit(126);
        fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0)
            _exit(0);
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_port = htons(1);
        sa.sin_addr.s_addr = htonl(0x7f000001u);
        rc = connect(fd, (struct sockaddr *) &sa, sizeof(sa));
        close(fd);
        _exit(rc < 0 ? 0 : 31);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    if (code == 126) {
        printf("SKIP: seatbelt unavailable in this environment\n");
        return 0;
    }
    TEST_ASSERT(code == 0, "network connect denied under seatbelt deny_network");
    return 0;
}

#else /* !__linux__ && !__APPLE__ */

static int test_seccomp_real_install(void)
{
    printf("SKIP: seccomp install (non-Linux)\n");
    return 0;
}

static int test_sandbox_enabled_exec(void)
{
    printf("SKIP: enabled exec (non-Linux)\n");
    return 0;
}

static int test_sandbox_write_restriction(void)
{
    printf("SKIP: write restriction (non-Linux)\n");
    return 0;
}

static int test_sandbox_deny_network(void)
{
    printf("SKIP: deny_network (non-Linux)\n");
    return 0;
}

/* 非 Linux 没有 Landlock/seccomp 原语：请求隔离必须显式失败，禁止
 * 静默返回 0 让调用方误以为边界已生效（fail-open）。 */
static int test_sandbox_unsupported(void)
{
    airy_native_sandbox_t sb;
    airy_native_sandbox_init(&sb);
    TEST_ASSERT(airy_native_sandbox_apply(&sb) == 0,
                "disabled sandbox stays a no-op on non-Linux");
    sb.enabled = 1;
    TEST_ASSERT(airy_native_sandbox_apply(&sb) != 0,
                "enabled sandbox must report unsupported on non-Linux");
    return 0;
}

#endif /* __linux__ */

int main(void)
{
    printf("===========================================\n");
    printf("  agentrt/commons/platform_sandbox 单元测试\n");
    printf("===========================================\n\n");

    TEST_RUN(test_sandbox_init);
    TEST_RUN(test_sandbox_noop);
    TEST_RUN(test_seccomp_guard);
    TEST_RUN(test_seccomp_real_install);
    TEST_RUN(test_sandbox_null);
    TEST_RUN(test_sandbox_enabled_exec);
    TEST_RUN(test_sandbox_write_restriction);
    TEST_RUN(test_sandbox_deny_network);
    TEST_RUN(test_sandbox_unsupported);

    printf("\n===========================================\n");
    printf("  测试结果: %d 通过, %d 失败\n", passed_tests, failed_tests);
    printf("===========================================\n");

    return failed_tests > 0 ? 1 : 0;
}
