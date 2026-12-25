// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file metrics_proc.c
 * @brief 进程级默认指标采样：真实读取 CPU/内存/句柄/线程/运行时长。
 *
 * 平台差异全部收敛在此处；默认指标注册仍在 unified_metrics.c，Prometheus
 * 导出器经 um_sample_proc() 读取同一份采样结果，避免两份抄写。
 */

#include "unified_metrics.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "airy_memory.h"
#include "string_compat.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <psapi.h>
#include <tlhelp32.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <malloc/malloc.h>
#else
/* 合规严格模式 poison 了 malloc.h 中的声明，按 glibc 稳定 ABI 声明
 * mallinfo2，与 airy_mem_block_size 使用 malloc_usable_size 的方式一致。 */
struct airy_mallinfo2 {
    size_t arena;
    size_t ordblks;
    size_t smblks;
    size_t hblks;
    size_t hblkhd;
    size_t usmblks;
    size_t fsmblks;
    size_t uordblks;
    size_t fordblks;
    size_t keepcost;
};
extern struct airy_mallinfo2 mallinfo2(void);
#endif
#endif

static int g_proc_started;
static double g_proc_start_s;

static double proc_now_s(void)
{
#ifdef _WIN32
    LARGE_INTEGER freq, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return freq.QuadPart ? (double)now.QuadPart / (double)freq.QuadPart : 0.0;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
#endif
}

static double proc_cpu_s(void)
{
#ifdef _WIN32
    FILETIME create, exit, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &create, &exit, &kernel, &user))
        return 0.0;
    ULARGE_INTEGER k, u;
    k.LowPart = kernel.dwLowDateTime;
    k.HighPart = kernel.dwHighDateTime;
    u.LowPart = user.dwLowDateTime;
    u.HighPart = user.dwHighDateTime;
    return (double)(k.QuadPart + u.QuadPart) / 1e7;
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0)
        return 0.0;
    return (double)ru.ru_utime.tv_sec + (double)ru.ru_utime.tv_usec / 1e6 +
           (double)ru.ru_stime.tv_sec + (double)ru.ru_stime.tv_usec / 1e6;
#endif
}

#if !defined(_WIN32) && !defined(__APPLE__)
static double linux_rss(void)
{
    FILE *f = fopen("/proc/self/statm", "r");
    char buf[128];
    char *p;
    char *num;
    unsigned long rss;
    double value = 0.0;

    if (!f)
        return 0.0;
    if (fgets(buf, sizeof(buf), f)) {
        p = buf;
        while (*p == ' ' || *p == '\t')
            p++;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n')
            p++;
        while (*p == ' ' || *p == '\t')
            p++;
        num = p;
        rss = strtoul(p, &p, 10);
        if (p != num && rss > 0)
            value = (double)rss * (double)sysconf(_SC_PAGESIZE);
    }
    fclose(f);
    return value;
}

static double linux_threads(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    double threads = 0.0;

    if (!f)
        return 0.0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "Threads:", 8) != 0)
            continue;
        char *p = line + 8;
        while (*p == ' ' || *p == '\t')
            p++;
        char *end = NULL;
        double v = strtod(p, &end);
        if (end != p && v >= 0.0) {
            threads = v;
            break;
        }
    }
    fclose(f);
    return threads;
}
#endif

static double proc_rss_bytes(void)
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return (double)pmc.WorkingSetSize;
    return 0.0;
#elif defined(__APPLE__)
    mach_msg_type_number_t cnt = TASK_VM_INFO_COUNT;
    task_vm_info_data_t vm;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&vm, &cnt) == KERN_SUCCESS)
        return (double)vm.resident_size;
    return 0.0;
#else
    return linux_rss();
#endif
}

static double proc_heap_bytes(void)
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return (double)pmc.PagefileUsage;
    return 0.0;
#elif defined(__APPLE__)
    malloc_statistics_t st;
    malloc_zone_statistics(malloc_default_zone(), &st);
    return (double)st.size_in_use;
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
    struct airy_mallinfo2 mi = mallinfo2();
    return (double)mi.uordblks;
#else
    return 0.0;
#endif
}

static double proc_open_fds(void)
{
#ifdef _WIN32
    DWORD count = 0;
    if (GetProcessHandleCount(GetCurrentProcess(), &count))
        return (double)count;
    return 0.0;
#elif defined(__APPLE__)
    DIR *d = opendir("/dev/fd");
    if (!d)
        return 0.0;
    double count = 0.0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL)
        count += 1.0;
    closedir(d);
    return count > 2.0 ? count - 2.0 : 0.0;
#else
    DIR *d = opendir("/proc/self/fd");
    if (!d)
        return 0.0;
    double count = 0.0;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL)
        count += 1.0;
    closedir(d);
    return count > 2.0 ? count - 2.0 : 0.0;
#endif
}

static double proc_threads(void)
{
#ifdef _WIN32
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te;
    DWORD pid;
    double count = 0.0;
    if (snap == INVALID_HANDLE_VALUE)
        return 0.0;
    AIRY_MEMSET(&te, 0, sizeof(te));
    te.dwSize = sizeof(te);
    pid = GetCurrentProcessId();
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID == pid)
                count += 1.0;
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
    return count;
#elif defined(__APPLE__)
    thread_act_array_t threads = NULL;
    mach_msg_type_number_t count = 0;
    if (task_threads(mach_task_self(), &threads, &count) != KERN_SUCCESS)
        return 0.0;
    for (mach_msg_type_number_t i = 0; i < count; i++)
        mach_port_deallocate(mach_task_self(), threads[i]);
    vm_deallocate(mach_task_self(), (vm_address_t)threads,
                  sizeof(thread_act_t) * (vm_size_t)count);
    return (double)count;
#else
    return linux_threads();
#endif
}

static double proc_pool_util(void)
{
#ifdef _WIN32
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
        return (double)ms.dwMemoryLoad / 100.0;
    return 0.0;
#elif defined(__APPLE__)
    malloc_statistics_t st;
    malloc_zone_statistics(malloc_default_zone(), &st);
    if (st.size_allocated > 0)
        return (double)st.size_in_use / (double)st.size_allocated;
    return 0.0;
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
    struct airy_mallinfo2 mi = mallinfo2();
    size_t total = mi.uordblks + mi.fordblks;
    if (total > 0)
        return (double)mi.uordblks / (double)total;
    return 0.0;
#else
    return 0.0;
#endif
}

static double proc_oom_events(void)
{
#ifdef __linux__
    FILE *f = fopen("/proc/vmstat", "r");
    if (!f)
        return 0.0;
    char line[256];
    double value = 0.0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "oom_kill ", 9) == 0) {
            char *end = NULL;
            double v = strtod(line + 9, &end);
            if (end != line + 9 && v >= 0.0)
                value = v;
            break;
        }
    }
    fclose(f);
    return value;
#else
    return 0.0;
#endif
}

int um_sample_proc(um_proc_sample_t *out)
{
    if (!out)
        return -1;
    AIRY_MEMSET(out, 0, sizeof(*out));
    if (!g_proc_started) {
        g_proc_start_s = proc_now_s();
        g_proc_started = 1;
    }
    out->cpu_seconds = proc_cpu_s();
    out->rss_bytes = proc_rss_bytes();
    out->heap_bytes = proc_heap_bytes();
    out->open_fds = proc_open_fds();
    out->threads = proc_threads();
    out->uptime_seconds = proc_now_s() - g_proc_start_s;
    if (out->uptime_seconds < 0.0)
        out->uptime_seconds = 0.0;
    out->pool_utilization = proc_pool_util();
    out->oom_events = proc_oom_events();
    return 0;
}

AIRY_API void um_update_default_metrics(void)
{
    um_proc_sample_t sample;
    if (um_sample_proc(&sample) != 0)
        return;
    um_gauge_set("system", "process_cpu_seconds", sample.cpu_seconds);
    um_gauge_set("system", "process_memory_bytes", sample.rss_bytes);
    um_gauge_set("system", "process_open_fds", sample.open_fds);
    um_gauge_set("system", "process_threads", sample.threads);
    um_gauge_set("system", "process_uptime_seconds", sample.uptime_seconds);
}
