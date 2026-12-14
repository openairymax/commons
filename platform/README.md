# Platform — 平台抽象层

**模块路径**: `commons/platform/`
**版本**: 0.1.16

## 概述

Platform 是 Airymax AgentRT 的跨平台抽象层，屏蔽 Linux、Windows、macOS 三大操作系统的底层差异，为上层模块提供统一的系统调用 API。该模块是 Commons 基础库的底层基石，所有涉及文件 I/O、线程同步、网络通信的模块均通过此抽象层访问操作系统能力。

## 设计目标

- **平台无关 API**：统一接口隐藏 `#ifdef _WIN32` / `#ifdef __linux__` 等平台条件编译
- **零开销抽象**：内联函数 + 宏定义，编译期优化，无运行时性能损失
- **类型安全**：强类型封装，避免 `void*` 和裸指针的平台差异
- **最小依赖**：仅依赖 C 标准库和 POSIX/Win32 API，不引入第三方库

## 目录结构

```
platform/
├── include/
│   ├── platform.h               # 总入口（聚合头，包含下列各功能域头文件）
│   ├── platform_base.h          # 平台检测与基础定义
│   ├── platform_sync.h          # 同步域声明（线程、互斥锁、条件变量、线程命名）
│   ├── platform_process.h       # 进程域声明（start/wait/kill/run_capture）
│   ├── platform_paths.h         # AIRY_HOME 路径体系声明
│   ├── platform_misc.h          # 杂项域声明（网络/原子/随机/文件系统/字符串/系统信息/文件锁）
│   ├── platform_time.h          # 时间与休眠声明
│   ├── daemon_platform_ext.h    # 守护进程平台扩展
│   └── export.h                 # 符号导出控制（DLL/SO 可见性）
├── compat/
│   ├── stdbool.h                # C99 stdbool 兼容头文件（旧编译器）
│   └── stdint.h                 # C99 stdint 兼容头文件（旧编译器）
├── src/
│   ├── platform.c               # 基础工具实现：网络/原子/时间/随机/文件系统/字符串/系统信息/文件锁
│   ├── platform_compat.c        # 兼容性实现
│   ├── platform_paths.c         # AIRY_HOME 路径体系解析域（bin/lib/run/logs/config/data/tmp/cache/workspace）
│   ├── platform_paths_fs.c      # 路径体系文件系统副作用域（mkdir -p / 陈旧 tmp 清理 / 环境变量回写）
│   ├── platform_process.c       # 进程域（start/wait/kill/run_capture/事件源驱动取消执行）
│   ├── platform_sync.c          # 同步原语域（线程 create/join/detach/set_name、互斥锁、条件变量）
│   ├── platform_time.c          # 时间与休眠实现
│   └── platform_internal.h      # 域间共享头
└── README.md                    # 本文档
```

## 核心组件

### 1. 平台检测 (`platform.h`)

自动识别目标平台并定义对应宏：

| 宏 | 平台 |
|-----|------|
| `AIRY_PLATFORM_LINUX` | Linux |
| `AIRY_PLATFORM_WINDOWS` | Windows (Win32/Win64) |
| `AIRY_PLATFORM_MACOS` | macOS (Darwin) |
| `AIRY_PLATFORM_POSIX` | 任意 POSIX 兼容系统 |

### 2. 线程与同步原语

| 类型 | 说明 |
|------|------|
| `airy_thread_t` | 跨平台线程句柄，封装 `pthread_t` / `HANDLE` |
| `airy_mtx_t` | 跨平台互斥锁，封装 `pthread_mutex_t` / `CRITICAL_SECTION` |
| `airy_cond_t` | 跨平台条件变量，封装 `pthread_cond_t` / `CONDITION_VARIABLE` |

> **注**：读写锁（`sync_rwlock_t`）定义在 Commons 的 sync 模块中，不在 platform 层。

### 3. 平台能力一览（`include/` 各域头 + `src/` 实现）

`platform.h` 为聚合入口，声明按功能域分布于 `platform_base.h` /
`platform_sync.h` / `platform_process.h` / `platform_paths.h` /
`platform_misc.h` / `platform_time.h`：

- **线程管理**：`airy_thread_create` / `airy_thread_join` / `airy_thread_detach`
- **互斥锁**：`airy_mtx_init` / `airy_mtx_lock` / `airy_mtx_trylock` / `airy_mtx_unlock` / `airy_mtx_destroy`
- **条件变量**：`airy_cond_init` / `airy_cond_wait` / `airy_cond_timedwait` / `airy_cond_signal` / `airy_cond_broadcast` / `airy_cond_destroy`
- **Socket 网络**：`airy_sock_tcp` / `airy_sock_unix` / `airy_sock_close` / `airy_sock_set_nonblock` / `airy_sock_set_reuseaddr` / `airy_network_init` / `airy_network_cleanup`
- **进程管理**：`airy_process_start` / `airy_process_wait` / `airy_process_kill` / `airy_process_close_pipes` / `airy_process_run_capture` / `airy_process_run_capture_ex`（事件源驱动 + 取消令牌）
- **线程命名**：`airy_thread_set_name`（Linux pthread_setname_np / macOS / Windows SetThreadDescription）
- **时间与休眠**：`airy_sleep_ms` / `airy_time_ms` / `airy_time_ns` / `airy_localtime_r`
- **文件系统**：`airy_file_exists` / `airy_mkdir_p` / `airy_file_size`
- **文件锁**：`airy_file_lock` / `airy_file_unlock`（跨进程 advisory 锁，daemon 单实例保障）
- **随机数**：`airy_random_init` / `airy_random_uint32` / `airy_random_float` / `airy_random_bytes`（Windows 使用 `BCryptGenRandom`，POSIX 使用 `/dev/urandom`）
- **信号处理**：`airy_ignore_sigpipe`
- **安全字符串**：`airy_strlcpy` / `airy_strlcat`
- **错误诊断**：`airy_get_last_error`
- **系统信息**：`airy_get_sysinfo`（含 CPU 型号识别：Linux /proc/cpuinfo、macOS machdep.cpu.brand_string、Windows ProcessorNameString）
- **原子操作**：`airy_atomic_load` / `airy_atomic_store` / `airy_atomic_fetch_add` / `airy_atomic_fetch_sub`
- **RAII 互斥守卫**：`AIRY_MUTEX_LOCK_GUARD`（GCC/Clang cleanup 属性自动解锁）
- **AIRY_HOME 路径体系**：`airy_paths_init` / `airy_home_dir` / `airy_runtime_dir_socket` / `airy_workspace_root_dir` 等（全部运行时产物收敛于 `$AIRY_HOME`）

### 4. 符号导出控制 (`export.h`)

跨平台 DLL/SO 符号可见性控制：

| 宏 | 说明 |
|-----|------|
| `AIRY_API` | 导出符号（`__declspec(dllexport)` / `__attribute__((visibility("default")))`） |

### 5. 兼容头文件 (`compat/`)

为旧编译器或不完整 C 标准库提供兼容性头文件：

| 文件 | 说明 |
|------|------|
| `stdbool.h` | 提供 `bool`、`true`、`false` 定义（非 C99 编译器） |
| `stdint.h` | 提供 `int8_t`、`uint32_t` 等定宽整数类型 |

## 使用示例

```c
#include "platform.h"

/* 线程创建 */
airy_thread_t thread;
airy_thread_create(&thread, my_thread_func, my_arg);

/* 互斥锁 */
airy_mtx_t mutex;
airy_mtx_init(&mutex);
airy_mtx_lock(&mutex);
/* ... 临界区 ... */
airy_mtx_unlock(&mutex);
airy_mtx_destroy(&mutex);

/* 休眠 */
airy_sleep_ms(100);

/* 文件系统 */
if (!airy_file_exists("/tmp/myapp")) {
    airy_mkdir_p("/tmp/myapp");
}

/* 等待线程完成 */
airy_thread_join(thread, NULL);
```

## 平台差异适配表

| 特性 | Linux | Windows | macOS |
|------|-------|---------|-------|
| 线程 API | pthread | Win32 Thread | pthread |
| 互斥锁 | pthread_mutex_t | CRITICAL_SECTION | pthread_mutex_t |
| Socket | BSD socket | Winsock2 | BSD socket |
| 路径分隔符 | `/` | `\\` | `/` |
| 随机数 | /dev/urandom | BCryptGenRandom | /dev/urandom |

## 依赖关系

| 依赖 | 说明 |
|------|------|
| C 标准库 | `<stdint.h>`、`<stdbool.h>`、`<stddef.h>` |
| POSIX 线程（Linux/macOS） | `libpthread` |
| Win32 API（Windows） | `kernel32.lib`、`ws2_32.lib` |

> Platform 模块不依赖任何 Airymax 内部模块，是 Commons 的零依赖基础层。

---

Copyright (c) 2025-2026 SPHARX Ltd.

SPDX-License-Identifier: `AGPL-3.0-or-later OR Apache-2.0`（双许可，任选其一遵守，
完整文本见仓库根 [LICENSE](../LICENSE)）。
