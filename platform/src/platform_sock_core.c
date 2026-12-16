// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_sock_core.c
 * @brief 套接字平台扩展实现（初始化、TCP 端点与 AF_UNIX 端点辅助）。
 *
 * 0.1.21 G24：套接字域自 platform_compat.c 拆入本翻译单元，声明见
 * platform/include/daemon_platform_ext.h，公共 API 与条件编译分支不变。
 */

#include "atomic_compat.h"
#include "daemon_platform_ext.h"
#include "airy_memory.h"
#include "error.h"

#include <string.h>
#include <errno.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
/* macOS/BSD compatibility: SOCK_NONBLOCK / MSG_NOSIGNAL / MSG_DONTWAIT are
   Linux-specific flags; defined as 0 on non-Linux POSIX platforms; after
   socket creation, fcntl / SO_NOSIGPIPE are used instead. */
#ifndef __linux__
#ifndef SOCK_NONBLOCK
#define SOCK_NONBLOCK 0
#endif
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#ifndef MSG_DONTWAIT
#define MSG_DONTWAIT 0
#endif
#endif
#else

#ifndef _WINSOCK2API_
#include <winsock2.h>
#endif
#ifndef _WS2TCPIP_H_
#include <ws2tcpip.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#ifndef MSG_DONTWAIT
#define MSG_DONTWAIT 0
#endif
#endif

static atomic_int g_socket_initialized = 0;

int airy_sock_init(void)
{
    int expected = 0;
    atomic_compare_exchange_strong_explicit(&g_socket_initialized, &expected, 1,
                                            memory_order_seq_cst, memory_order_seq_cst);
#ifdef _WIN32
    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0)
        return AIRY_ERR_IO;
#endif
    return 0;
}

void airy_sock_cleanup(void)
{
    atomic_store_explicit(&g_socket_initialized, 0, memory_order_seq_cst);
#ifdef _WIN32
    WSACleanup();
#endif
}

#if AIRY_PLATFORM_POSIX
/* 新建/接受套接字的统一调优：SOCK_NONBLOCK 在 macOS/BSD 上为空定义，
 * 且 accept() 不继承监听 fd 的非阻塞标志，故此处以 fcntl 统一补齐；
 * SO_NOSIGPIPE 存在时抑制对端关闭引发的 SIGPIPE。
 * 0.1.21 D1：同时置 FD_CLOEXEC——守护派生子进程（agent_d fork+exec、
 * 工具执行器等）不得继承守护的 RPC 连接/监听 fd，否则父进程 close 后
 * 对端收不到 EOF，以 EOF 判完成的客户端会挂到子进程退出。 */
static void airy_sock_tune(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int fdflags = fcntl(fd, F_GETFD, 0);
    if (fdflags >= 0)
        (void)fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    int nosig_on = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE,
               (const char *)&nosig_on, sizeof(nosig_on));
#endif
}
#endif

airy_sock_t airy_sock_create_tcp_server(const char *host, uint16_t port)
{
    if (!host)
        return AIRY_ERR_INVALID_PARAM;

#ifdef _WIN32
    SOCKET fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCKET)
        return AIRY_INVALID_SOCKET;
    /* 0.1.21 D1：守护派生子进程时 CreateProcess 会继承所有可继承句柄，
     * 这里把监听套接字置为非继承，避免 agent 子进程持有 RPC 监听端。 */
    (void)SetHandleInformation((HANDLE)fd, HANDLE_FLAG_INHERIT, 0);
    {
        u_long mode = 1;
        ioctlsocket(fd, FIONBIO, &mode);
    }
#else
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, IPPROTO_TCP);
    if (fd < 0)
        return AIRY_ERR_IO;
    airy_sock_tune(fd);
#endif

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&opt, sizeof(opt));
    /* 对外 TCP 长连接开内核 keepalive——半开连接（客户端崩溃/
     * 网络闪断）由内核探活回收，避免连接数只增不减。服务端 listen fd
     * 的 keepalive 会经 accept 继承到每个连接。 */
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, (const char *)&opt, sizeof(opt));
#if defined(__APPLE__) && defined(__MACH__)
    {
        /* macOS 用户态无 struct tcp_keepalive（netinet/tcp.h 中该结构体
         * 位于 _KERNEL 段，仅内核可见）。Apple TN1446 方案：TCP_KEEPALIVE
         * 选项直接收 int 秒数（等价 Linux TCP_KEEPIDLE）；探测间隔与次数
         * 自 10.2 起分别经 TCP_KEEPINTVL/TCP_KEEPCNT 提供，按存在性设置。 */
        int idle = 30; /* 空闲 30s 后开始探测 */
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, (const char *)&idle, sizeof(idle));
#ifdef TCP_KEEPINTVL
        int intvl = 10; /* 每 10s 重试 */
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, (const char *)&intvl, sizeof(intvl));
#endif
#ifdef TCP_KEEPCNT
        int cnt = 3; /* 3 次失败判死 */
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, (const char *)&cnt, sizeof(cnt));
#endif
    }
#elif defined(__linux__) || defined(__FreeBSD__)
    {
        int idle = 30;   /* 空闲 30s 后开始探测 */
        int intvl = 10;  /* 每 10s 重试 */
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, (const char *)&idle, sizeof(idle));
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, (const char *)&intvl, sizeof(intvl));
#ifdef TCP_KEEPCNT
        int cnt = 3; /* 3 次失败判死 */
        setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, (const char *)&cnt, sizeof(cnt));
#endif
    }
#endif

    struct sockaddr_in addr;
    __builtin_memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);

    if (inet_pton(AF_INET, host, &addr.sin_addr) <= 0) {
        addr.sin_addr.s_addr = INADDR_ANY;
    }

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
#ifdef _WIN32
        closesocket(fd);
        return AIRY_INVALID_SOCKET;
#else
        close(fd);
        return AIRY_ERR_IO;
#endif
    }

    if (listen(fd, SOMAXCONN) != 0) {
#ifdef _WIN32
        closesocket(fd);
        return AIRY_INVALID_SOCKET;
#else
        close(fd);
        return AIRY_ERR_IO;
#endif
    }

    return fd;
}

#if AIRY_PLATFORM_POSIX
/* 填充 sockaddr_un 并做超长判定。sun_path 是 108 字节定长数组，超长路径
 * 不得静默截断——截断后 bind 与 unlink/connect 指向不同 inode，同机多
 * 实例会互相踢掉。成功返回 0，失败返回 -1 并置 errno（驱动调用方分流）。 */
static int unix_addr_fill(const char *path, struct sockaddr_un *addr)
{
    if (!path || !path[0]) {
        errno = EINVAL;
        return -1;
    }
    __builtin_memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr->sun_path)) {
        errno = ENAMETOOLONG;
        return -1;
    }
    AIRY_STRNCPY_TERM(addr->sun_path, path, sizeof(addr->sun_path));
    return 0;
}

/* 建端点前逐级补创父目录（尽力而为：失败时由 bind 给出最终判据）。 */
static void unix_mkdir_parent(const char *path)
{
    char dir_buf[256];
    size_t len = strlen(path);
    if (len >= sizeof(dir_buf))
        return;
    AIRY_MEMCPY(dir_buf, path, len + 1);
    char *slash = strrchr(dir_buf, '/');
    if (!slash)
        return;
    *slash = '\0';
    (void)airy_mkdir_p(dir_buf);
}

/* AF_UNIX 服务端端点：清理同名陈旧节点 → bind →（mode>0 时）chmod → listen。
 * 返回阻塞态 fd；失败返回 AIRY_ERR_* 负值并回收已占用路径。backlog<=0 时按
 * 1 兜底，避免 listen(0) 的平台差异。 */
airy_sock_t airy_sock_bind_unix(const char *path, int backlog, int mode)
{
    struct sockaddr_un addr;
    if (unix_addr_fill(path, &addr) != 0)
        return AIRY_ERR_INVALID_PARAM;

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return AIRY_ERR_IO;

    unlink(path);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        (mode > 0 && chmod(path, (mode_t)mode) != 0) ||
        listen(fd, backlog > 0 ? backlog : 1) != 0) {
        int saved = errno;
        close(fd);
        unlink(path);
        errno = saved;
        return AIRY_ERR_IO;
    }
    return fd;
}

/* 非阻塞 server 面：建目录 + 绑定后补齐非阻塞与 SO_NOSIGPIPE。 */
airy_sock_t airy_sock_create_unix_server(const char *path)
{
    if (!path || !path[0])
        return AIRY_ERR_INVALID_PARAM;
    unix_mkdir_parent(path);
    airy_sock_t fd = airy_sock_bind_unix(path, SOMAXCONN, 0);
    if (fd >= 0)
        airy_sock_tune((int)fd);
    return fd;
}

/* 记录/复核监听节点身份（0.1.21 手册 D）。路径不存在或身份不符都返回
 * 失败，调用方据此放弃 unlink。 */
int airy_sock_path_ident(const char *path, uint64_t *dev, uint64_t *ino)
{
    if (!path || !path[0] || !dev || !ino)
        return -1;
    struct stat st;
    if (stat(path, &st) != 0)
        return -1;
    *dev = (uint64_t)st.st_dev;
    *ino = (uint64_t)st.st_ino;
    return 0;
}

int airy_sock_path_owned(const char *path, uint64_t dev, uint64_t ino)
{
    uint64_t d = 0, i = 0;
    return airy_sock_path_ident(path, &d, &i) == 0 && d == dev && i == ino;
}

/* 非阻塞连接并 poll 等待就绪；成功返回 0 且 fd 恢复原标志，失败返回
 * AIRY_ERR_IO / AIRY_ERR_TIMEOUT 并置 errno（由调用方统一关闭 fd）。 */
static int unix_connect_wait(int fd, const struct sockaddr_un *addr,
                             uint32_t timeout_ms)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    int rc;
    do {
        rc = connect(fd, (const struct sockaddr *)addr, sizeof(*addr));
    } while (rc != 0 && errno == EINTR);
    if (rc != 0 && errno != EINPROGRESS)
        return AIRY_ERR_IO;

    if (rc != 0) {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        do {
            rc = poll(&pfd, 1, (int)timeout_ms);
        } while (rc < 0 && errno == EINTR);
        if (rc == 0) {
            errno = ETIMEDOUT;
            return AIRY_ERR_TIMEOUT;
        }
        if (rc < 0)
            return AIRY_ERR_IO;
        int so_error = 0;
        socklen_t len = sizeof(so_error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &len) != 0)
            return AIRY_ERR_IO;
        if (so_error != 0) {
            errno = so_error;
            return AIRY_ERR_IO;
        }
    }
    if (flags >= 0)
        (void)fcntl(fd, F_SETFL, flags);
    return 0;
}

/* AF_UNIX 客户端连接。timeout_ms==0 走阻塞连接，>0 走非阻塞连接 + poll 等
 * 就绪；成功返回阻塞态 fd，失败返回 AIRY_ERR_* 负值（errno 保留，便于调用
 * 方区分「路径超长」与「端点不可达」）。sun_path 的填充与超长判定只留在
 * 本文件，调用点不再各写一份（此前 9 处生产代码各写一份，超长处理分歧）。 */
airy_sock_t airy_sock_conn_unix(const char *path, uint32_t timeout_ms)
{
    struct sockaddr_un addr;
    if (unix_addr_fill(path, &addr) != 0)
        return AIRY_ERR_INVALID_PARAM;

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return AIRY_ERR_IO;

    int rc = (timeout_ms == 0)
                 ? connect(fd, (struct sockaddr *)&addr, sizeof(addr))
                 : unix_connect_wait(fd, &addr, timeout_ms);
    if (rc != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return rc;
    }
    /* 0.1.21 D1：客户端连接同样不得被守护派生的子进程继承。 */
    {
        int flags = fcntl(fd, F_GETFD, 0);
        if (flags >= 0)
            (void)fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
    }
    return fd;
}
#endif

airy_sock_t airy_sock_accept(airy_sock_t server_fd, uint32_t timeout_ms)
{
#ifdef _WIN32
    if (server_fd == AIRY_INVALID_SOCKET)
        return AIRY_ERR_INVALID_PARAM;

    fd_set read_set;
    FD_ZERO(&read_set);
    FD_SET(server_fd, &read_set);

    struct timeval tv;
    struct timeval *ptv = NULL;
    if (timeout_ms > 0) {
        tv.tv_sec = (long)(timeout_ms / 1000);
        tv.tv_usec = (long)((timeout_ms % 1000) * 1000);
        ptv = &tv;
    }

    int ret = select(0, &read_set, NULL, NULL, ptv);
    if (ret <= 0 || !FD_ISSET(server_fd, &read_set))
        return AIRY_INVALID_SOCKET;

    struct sockaddr_in client_addr;
    int client_len = sizeof(client_addr);
    SOCKET client_fd = accept(server_fd, (struct sockaddr *)&client_addr, &client_len);

    if (client_fd != INVALID_SOCKET) {
        /* 0.1.21 D1：同监听套接字，连接句柄亦不得被子进程继承。 */
        (void)SetHandleInformation((HANDLE)client_fd, HANDLE_FLAG_INHERIT, 0);
        u_long mode = 1;
        ioctlsocket(client_fd, FIONBIO, &mode);
    }

    return client_fd;
#else
    if (server_fd < 0)
        return AIRY_ERR_INVALID_PARAM;

    struct pollfd pfd;
    pfd.fd = server_fd;
    pfd.events = POLLIN;

    /* timeout_ms==0 means a non-blocking probe (return immediately), not an
     * infinite block: historical defect — 0 was mapped to poll(-1) infinite
     * wait; when a signal (e.g. SIGTERM) arrived exactly while the
     * event-loop thread was in accept, poll returned EINTR and then re-entered
     * infinite blocking, so the loop could never check stop_requested and the
     * daemon could not exit gracefully. */
    int timeout = timeout_ms == 0 ? 0 : (int)timeout_ms;
    int ret;
    do {
        ret = poll(&pfd, 1, timeout);
    } while (ret < 0 && errno == EINTR);

    if (ret <= 0 || !(pfd.revents & POLLIN))
        return AIRY_ERR_IO;

    struct sockaddr_in client_addr;
    socklen_t client_len = sizeof(client_addr);
    int client_fd = accept(server_fd, (struct sockaddr *)&client_addr, &client_len);

    if (client_fd >= 0)
        airy_sock_tune(client_fd);

    return client_fd;
#endif
}

ssize_t airy_sock_recv(airy_sock_t sock, void *buf, size_t len)
{
#ifdef _WIN32
    if (sock == AIRY_INVALID_SOCKET || !buf || len == 0)
        return AIRY_ERR_INVALID_PARAM;
    ssize_t ret = recv(sock, buf, (int)len, 0);
    if (ret < 0 && WSAGetLastError() == WSAEWOULDBLOCK)
        return 0;
    return ret;
#else
    if (sock < 0 || !buf || len == 0)
        return AIRY_ERR_INVALID_PARAM;
    ssize_t ret = recv(sock, buf, len, MSG_DONTWAIT);
    if (ret < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        return 0;
    return ret;
#endif
}

ssize_t airy_sock_send(airy_sock_t sock, const void *buf, size_t len)
{
#ifdef _WIN32
    if (sock == AIRY_INVALID_SOCKET || !buf || len == 0)
        return AIRY_ERR_INVALID_PARAM;
    ssize_t total_sent = 0;
    const uint8_t *ptr = (const uint8_t *)buf;

    while (total_sent < (ssize_t)len) {
        ssize_t sent = send(sock, ptr + total_sent, (int)(len - total_sent), 0);
        if (sent <= 0) {
            if (total_sent > 0)
                break;
            return sent;
        }
        total_sent += sent;
    }
    return total_sent;
#else
    if (sock < 0 || !buf || len == 0)
        return AIRY_ERR_INVALID_PARAM;
    ssize_t total_sent = 0;
    const uint8_t *ptr = (const uint8_t *)buf;

    while (total_sent < (ssize_t)len) {
        ssize_t sent = send(sock, ptr + total_sent, len - total_sent, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (sent <= 0) {
            if (total_sent > 0)
                break;
            return sent;
        }
        total_sent += sent;
    }
    return total_sent;
#endif
}
