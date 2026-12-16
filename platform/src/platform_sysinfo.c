// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file platform_sysinfo.c
 * @brief 系统信息与硬件画像域：OS/CPU/内存探测、GPU 识别与硬件画像分类。
 *
 * 从 platform.c 拆出——系统信息采集、GPU 探测与硬件画像为独立的平台能力
 * 域，自包含于 sysconf、/proc、sysctl 与外部探测工具，单独成件便于维护。
 */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "platform_internal.h"

#if AIRY_PLATFORM_WINDOWS
static void sysinfo_win(airy_sysinfo_t *info)
{
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    info->cpu_count = si.dwNumberOfProcessors;
    AIRY_STRNCPY_TERM(info->os_name, "Windows", sizeof(info->os_name));
    AIRY_STRNCPY_TERM(info->os_version, "10.0", sizeof(info->os_version));
    DWORD hn = (DWORD)sizeof(info->hostname);
    if (GetComputerNameA(info->hostname, &hn) == 0)
        AIRY_STRNCPY_TERM(info->hostname, "unknown", sizeof(info->hostname));
    MEMORYSTATUSEX ms;
    AIRY_MEMSET(&ms, 0, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        info->memory_total = ms.ullTotalPhys;
        info->memory_free = ms.ullAvailPhys;
    }
    HKEY hk = NULL;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                      "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ,
                      &hk) == ERROR_SUCCESS) {
        DWORD type = REG_SZ;
        DWORD sz = (DWORD)sizeof(info->cpu_model);
        RegQueryValueExA(hk, "ProcessorNameString", NULL, &type, (LPBYTE)info->cpu_model, &sz);
        RegCloseKey(hk);
    }
}
#elif defined(__APPLE__) && defined(__MACH__)
static void sysinfo_mac(airy_sysinfo_t *info)
{
    AIRY_STRNCPY_TERM(info->os_name, "Darwin", sizeof(info->os_name));
    char ver[64];
    size_t ver_len = sizeof(ver);
    if (sysctlbyname("kern.osrelease", ver, &ver_len, NULL, 0) == 0)
        AIRY_STRNCPY_TERM(info->os_version, ver, sizeof(info->os_version));
    if (gethostname(info->hostname, sizeof(info->hostname)) != 0)
        AIRY_STRNCPY_TERM(info->hostname, "unknown", sizeof(info->hostname));
    int ncpu = 0;
    size_t ncpu_len = sizeof(ncpu);
    if (sysctlbyname("hw.ncpu", &ncpu, &ncpu_len, NULL, 0) == 0)
        info->cpu_count = (uint32_t)ncpu;
    uint64_t mem = 0;
    size_t mem_len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &mem_len, NULL, 0) == 0)
        info->memory_total = mem;
    uint32_t pages = 0;
    size_t pages_len = sizeof(pages);
    if (sysctlbyname("vm.page_free_count", &pages, &pages_len, NULL, 0) == 0)
        info->memory_free = (uint64_t)pages * 4096;
    char brand[128];
    size_t brand_len = sizeof(brand);
    if (sysctlbyname("machdep.cpu.brand_string", brand, &brand_len, NULL, 0) == 0)
        AIRY_STRNCPY_TERM(info->cpu_model, brand, sizeof(info->cpu_model));
}
#else
/* Linux/POSIX：uname + sysconf + /proc 单源 */
static void posix_os(airy_sysinfo_t *info)
{
    struct utsname un;
    if (uname(&un) == 0) {
        AIRY_STRNCPY_TERM(info->os_name, un.sysname, sizeof(info->os_name));
        AIRY_STRNCPY_TERM(info->os_version, un.release, sizeof(info->os_version));
    }
    if (gethostname(info->hostname, sizeof(info->hostname)) != 0)
        AIRY_STRNCPY_TERM(info->hostname, "unknown", sizeof(info->hostname));
}

/* 型号取 /proc/cpuinfo 首个 "model name"，截去行尾换行与超长部分。 */
static void posix_cpu(airy_sysinfo_t *info)
{
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    if (ncpu > 0)
        info->cpu_count = (uint32_t)ncpu;

    FILE *cf = fopen("/proc/cpuinfo", "r");
    if (!cf)
        return;
    char line[256];
    while (fgets(line, sizeof(line), cf)) {
        if (strncmp(line, "model name", 10) != 0)
            continue;
        const char *colon = strchr(line, ':');
        if (colon) {
            const char *p = colon + 1;
            while (*p == ' ' || *p == '\t')
                p++;
            size_t n = strlen(p);
            while (n > 0 && (p[n - 1] == '\n' || p[n - 1] == '\r'))
                n--;
            size_t cap = sizeof(info->cpu_model) - 1;
            if (n > cap)
                n = cap;
            __builtin_memcpy(info->cpu_model, p, n);
            info->cpu_model[n] = '\0';
        }
        break;
    }
    fclose(cf);
}

static void posix_mem(airy_sysinfo_t *info)
{
    long pages = sysconf(_SC_PHYS_PAGES);
    long page_size = sysconf(_SC_PAGESIZE);
    if (pages > 0 && page_size > 0)
        info->memory_total = (uint64_t)pages * (uint64_t)page_size;

    FILE *f = fopen("/proc/meminfo", "r");
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "MemAvailable:", 13) == 0) {
            unsigned long kb = strtoul(line + 13, NULL, 10);
            info->memory_free = (uint64_t)kb * 1024;
            break;
        }
    }
    fclose(f);
}
#endif

int airy_get_sysinfo(airy_sysinfo_t *info)
{
    if (!info)
        return AIRY_EINVAL;
    AIRY_MEMSET(info, 0, sizeof(*info));

#if AIRY_PLATFORM_WINDOWS
    sysinfo_win(info);
#elif defined(__APPLE__) && defined(__MACH__)
    sysinfo_mac(info);
#else
    posix_os(info);
    posix_cpu(info);
    posix_mem(info);
#endif
    return AIRY_SUCCESS;
}

/* GPU 探测（q8f）：F2 硬件面板与硬件自动裁剪共用。best-effort——
 * 未探测到 GPU 写空串返回 SUCCESS（"无 GPU"是合法结果，非错误）。
 * 探测顺序：nvidia-smi → /proc/driver/nvidia/version → lspci。 */
#if !defined(_WIN32) && !(defined(__APPLE__) && defined(__MACH__))
static void gpu_copy(char *out, size_t cap, const char *src, size_t len)
{
    while (len > 0 && (src[len - 1] == '\n' || src[len - 1] == '\r'))
        len--;
    if (len == 0)
        return;
    if (len >= cap)
        len = cap - 1;
    __builtin_memcpy(out, src, len);
    out[len] = '\0';
}

/* nvidia-smi -L 输出形如 "GPU 0: NVIDIA GeForce RTX 4090 (UUID: ...)"，
 * 截取 "GPU 0: " 之后、" (UUID" 之前为型号。 */
static bool gpu_probe_smi(char *out, size_t cap)
{
    FILE *fp = popen("nvidia-smi -L 2>/dev/null | head -1", "r");
    if (!fp)
        return false;

    char line[256];
    bool found = false;
    if (fgets(line, sizeof(line), fp)) {
        const char *p = strstr(line, "GPU 0: ");
        const char *start = p ? p + 7 : line;
        const char *uuid = strstr(start, " (UUID");
        gpu_copy(out, cap, start, uuid ? (size_t)(uuid - start) : strlen(start));
        found = out[0] != '\0';
    }
    pclose(fp);
    return found;
}

/* NVIDIA 驱动存在但无 nvidia-smi：/proc/driver/nvidia/version 首行含驱动
 * 版本，型号不可得，仅标注 NVIDIA 驱动。 */
static bool gpu_probe_proc(char *out, size_t cap)
{
    FILE *fp = fopen("/proc/driver/nvidia/version", "r");
    if (!fp)
        return false;

    char line[256];
    bool found = false;
    if (fgets(line, sizeof(line), fp)) {
        const char *p = strstr(line, "NVIDIA");
        if (p) {
            AIRY_STRNCPY_TERM(out, p, cap);
            found = true;
        }
    }
    fclose(fp);
    return found;
}

/* 通用 PCI 探测：VGA/3D/Display 控制器（AMD/Intel/虚拟 GPU）。
 * lspci 输出如 "01:00.0 VGA compatible controller: NVIDIA ..."。 */
static bool gpu_probe_pci(char *out, size_t cap)
{
    FILE *fp = popen("lspci 2>/dev/null | grep -iE 'vga|3d|display' | head -1", "r");
    if (!fp)
        return false;

    char line[256];
    bool found = false;
    if (fgets(line, sizeof(line), fp)) {
        const char *colon = strchr(line, ':');
        if (colon) {
            const char *start = colon + 1;
            if (*start == ' ')
                start++;
            gpu_copy(out, cap, start, strlen(start));
            found = out[0] != '\0';
        }
    }
    pclose(fp);
    return found;
}
#endif

int airy_get_gpu_info(char *out, size_t cap)
{
    if (!out || cap < 2)
        return AIRY_EINVAL;
    out[0] = '\0';

#if defined(_WIN32)
    (void)cap;
    /* Windows：nvidia-smi 常驻 NVIDIA 驱动目录；用 `where` 探测不可靠，
     * 保持空串（后续可接入 WMI 视频控制器查询）。 */
#elif defined(__APPLE__) && defined(__MACH__)
    (void)cap;
    /* macOS：无 nvidia-smi；system_profiler 慢（数秒），不在此路径执行，
     * 保持空串（F2 面板显示"未报告 GPU"）。 */
#else
    if (!gpu_probe_smi(out, cap) && !gpu_probe_proc(out, cap))
        gpu_probe_pci(out, cap);
#endif
    return AIRY_SUCCESS;
}

/* 硬件画像（0.1.6 P1-3/d）：CPU/内存/加速器聚合 + minimal/full 分类。
 * 与 install.sh/airymaxrt assess_hardware() 同口径（SSoT 单一判据）。
 * 供 monit_d info 模块与上层自动裁剪/监控复用：外设增强（插卡/扩容）后
 * 调用方可据此恢复被裁剪的能力。 */
int airy_get_hw_profile(airy_hw_profile_t *out)
{
    if (!out)
        return AIRY_EINVAL;
    AIRY_MEMSET(out, 0, sizeof(*out));

    airy_sysinfo_t si;
    if (airy_get_sysinfo(&si) == AIRY_SUCCESS) {
        out->cpu_count = si.cpu_count;
        /* airy_get_sysinfo 的内存单位为字节，画像判据使用 KiB */
        out->mem_total_kib = si.memory_total / 1024;
        out->mem_avail_kib = si.memory_free / 1024;
    }

    out->profile = (out->mem_total_kib >= AIRY_HW_MIN_MEM_TOTAL_KIB &&
                    out->mem_avail_kib >= AIRY_HW_MIN_MEM_AVAIL_KIB &&
                    out->cpu_count >= AIRY_HW_MIN_CPU_COUNT)
                       ? AIRY_HW_PROFILE_FULL
                       : AIRY_HW_PROFILE_MINIMAL;

    char gpu[128];
    if (airy_get_gpu_info(gpu, sizeof(gpu)) == AIRY_SUCCESS && gpu[0]) {
        out->accel_present = 1;
        out->accel_count = 1;
        AIRY_STRNCPY_TERM(out->accel_model, gpu, sizeof(out->accel_model));
    }
    return AIRY_SUCCESS;
}
