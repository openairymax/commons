
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(SOURCES
    # platform 兼容层按功能域拆分：主文件/同步原语/进程/路径
    # 2026-08-27 目录整理：实现集中到 src/，include/ 仅保留公共头
    platform/src/platform.c
    # 系统信息与硬件画像域（0.1.21 G24 拆件）：OS/CPU/内存/GPU 探测
    platform/src/platform_sysinfo.c
    # 文件级原语域：删除与原子替换改名（全树落盘替换唯一入口）
    platform/src/platform_file.c
    platform/src/platform_sync.c
    # Windows 同步后端（0.1.21 §45.199 自 platform_sync.c 拆出）：线程/互斥量/条件变量
    platform/src/platform_sync_win_core.c
    # Windows 读写锁与一次性初始化后端（0.1.21 §45.199 自 platform_sync.c 拆出）
    platform/src/platform_sync_win_rwlock.c
    platform/src/platform_process.c
    # Windows 进程后端（0.1.21 §45.198 自 platform_process.c 拆出）
    platform/src/platform_process_win_core.c
    # Windows 命令行转义（CRT argv 规则）：从进程主文件解出以守住 G24 行数
    platform/src/platform_process_win.c
    # 匿名管道原语域（0.1.19 §224: 从进程域解出，G24 文件长度收敛）
    platform/src/platform_pipe.c
    # 子进程沙箱（seccomp / seatbelt）（2026-09 §203 B2）
    platform/src/platform_sandbox.c
    platform/src/platform_sandbox_seccomp.c
    # 沙箱 Landlock 文件系统规则层（0.1.21 G24 拆件）
    platform/src/platform_sandbox_landlock.c
    # AIRY_HOME 路径体系：解析域（platform_paths.c）与文件系统副作用域
    # （platform_paths_fs.c：mkdir -p / 陈旧 tmp 清理 / 环境变量回写）
    platform/src/platform_paths.c
    platform/src/platform_paths_fs.c
    # 时间服务：逻辑墙钟 / 时区 / SNTP 校对 / 周期同步（2026-08-30）
    platform/src/platform_time.c
    # 加速器能力探测（0.1.21 B-0）：sysfs/drm 硬件层 + OpenAI 兼容端点层
    platform/src/platform_gpu.c
    # 0c A 类直搬：平台扩展实现（airy_dl_*/airy_sock_*/进程/线程别名等，
    # 声明在 platform/include/daemon_platform_ext.h，从 daemons 迁入）
    platform/src/platform_compat.c
    # 0.1.21 §45.197：套接字扩展域（初始化、TCP/AF_UNIX 端点与收发原语，
    # 自 platform_compat.c 拆入独立翻译单元）
    platform/src/platform_sock_core.c
    # 出站连接与阻塞整包收发（0.1.21 N-2：A-IPC 客户端唯一平台出口）
    platform/src/platform_sock_conn.c
    utils/token/counter.c
    utils/token/token_standard.c
    # 0.1.19 §164: UTF-8 词流扫描机制件（mem_d compress/cache 词法 SSoT）
    utils/token/scan.c
    utils/observability/logger.c
    utils/observability/trace.c
    # 追踪导出域：JSON 序列化（内部契约 trace_internal.h，全局状态仍归 trace.c）
    utils/observability/trace_export.c
    utils/error/handler.c
    # 国际化域：语言选择、i18n 目录注册与多语言错误链 JSON 序列化（2026-12-14 G24 拆件）
    utils/error/handler_i18n.c
    # 错误码目录表拆分：纯静态映射单元（内部契约 error_catalog_internal.h）
    utils/error/error_catalog.c
    # 0.1.19 §3.7.2 N1：ErrorModel v1 错误分类 SSoT（class/JSON 契约）
    utils/error/err_class.c
    utils/io/file_utils.c
    # logging 核心按功能域拆分：核心/格式化/文件后端（2026-08-27）
    utils/logging/logging_core.c
    utils/logging/logging_format.c
    utils/logging/logging_backend_file.c
    utils/logging/logging_async.c
    # memory 核心层按功能域拆分：状态机+分配 / 调试核心
    utils/memory/memory_core.c
    utils/memory/memory_debug_core.c
    utils/memory/memory_common.c
    utils/memory/memory_stats_reporter.c
    utils/memory/memory_prealloc.c
    utils/string/safe_string_utils.c
    utils/string/safe_utf8.c
    # 0.1.19 §263：通用文本算法 SSoT（大小写/子串搜索/相似度/关键词切分）
    utils/string/text_utils.c
    # 0.1.19 §60：任务大厅事件磁盘格式 SSoT（写侧机制件）
    utils/hall/hall_event.c
    # 0.1.21 B11-08：hall 事件 JSON 组装与转义（写侧编码件）
    utils/hall/hall_evt_codec.c
    # 0.1.21 R15：gseq 编号机制（水位线预留 + 跨进程分配）
    utils/hall/hall_evt_gseq.c
    # 0.1.19 §130：字符串→下标开放寻址哈希索引 SSoT（djb2 + 墓碑）
    utils/ds/hindex.c
    utils/sync/sync.c
    utils/sync/sync_internal.c
    utils/sync/sync_mutex.c
    utils/sync/sync_rwlock.c
    utils/sync/sync_condition.c
    # 改进1（异步可中断）：取消令牌（原子标志 + 回调唤醒链）
    utils/sync/cancel_token.c
    utils/sync/thread_pool.c
    utils/cache/cache_common.c
    # 字符串键值编解码与字符串型缓存入口（G24 拆分：与引擎的变更驱动不同）
    utils/cache/cache_string.c
    utils/compat/compat.c
    # POSIX ERE engine for Windows (no <regex.h>); compiled everywhere so
    # the engine itself is unit-tested on Linux too. POSIX callers use the
    # system <regex.h> via airy_regex.h and never call airy_re_* symbols.
    utils/compat/airy_regex.c
    # airy_regex ERE 引擎按功能域拆分：公共 API+VM/解析/编译（2026-08-27）
    utils/compat/airy_regex_parse.c
    utils/compat/airy_regex_compile.c
    utils/cognition/agent_vocab.c
    utils/uuid/uuid_generator.c
    # config_unified 按功能域组织（2026-08-27）：core（核心上下文）/service（配置服务）/source（配置源）/parse（格式解析）
    utils/config_unified/core_config.c
    # core_config 按功能域拆分：上下文/value 值对象/字符串化与调试（2026-08-27）
    utils/config_unified/core_config_value.c
    utils/config_unified/config_service.c
    utils/config_unified/config_service_validator.c
    # 配置生效自证（0.1.21 A-8）：声明 = 注册 = 生效 三段对账 + 生效指纹
    utils/config_unified/config_attest.c
    # 超时预算树（0.1.21 C-21）：单一预算源 + 层间单调钳制 + think 余量
    utils/config_unified/airy_budget.c
    utils/config_unified/config_source.c
    utils/config_unified/config_source_env.c
    utils/config_unified/config_source_memory.c
    # config_parse 按格式域拆分：INI（本文件）/JSON/YAML 拍平（YAML 语法唯一实现为 yaml_minimal）
    utils/config_unified/config_parse.c
    utils/config_unified/config_parse_json.c
    utils/config_unified/config_parse_yaml.c
    utils/config_unified/yaml_minimal.c
    utils/config_unified/yaml_minimal_lexer.c
    utils/config_unified/yaml_minimal_parser.c
    # yaml parser 按功能域拆分：块结构/节点与锚点注册/标量与流值（2026-08-27）
    utils/config_unified/yaml_minimal_anchor.c
    utils/config_unified/yaml_minimal_value.c
    utils/config_unified/yaml_minimal_node.c
    utils/config_unified/yaml_minimal_scalar.c
    utils/config_unified/yaml_minimal_serialize.c
    # execution/checkpoint 模块按功能域拆分：生命周期/持久化/会话管理
    utils/execution/checkpoint.c
    utils/execution/checkpoint_persist.c
    utils/execution/checkpoint_save.c
    utils/execution/checkpoint_session.c
    utils/task/task_desc.c
    # 阶段 2: 统一扩展注册表 + 四域 provider 注册辅助（memory/llm/tool/storage/sandbox）
    utils/ext/airy_ext.c
    utils/ext/airy_providers.c
    # 阶段 3: 品牌化 ID（trace_id/msg_id 结构化命名，类型层不可互赋）
    utils/id/airy_id.c
    # 0c A 类直搬（daemons/common → commons，IRON-6 归位；原在 svc_common 全平台编译）
    utils/ipc/jsonrpc_helpers.c    # JSON-RPC 2.0 辅助
    # O-5: IPC 类型化 payload 编解码（显式类型 + 自描述帧，JSON-RPC 裸正文兼容）
    utils/ipc/ipc_payload.c
    utils/ipc/method_dispatcher.c  # 方法分发器（注册表模式）
    utils/ipc/param_validator.c    # JSON-RPC 参数校验
    # 0.1.19 §80: daemon JSON-RPC 请求线格式构建单点（socket 路径与 L2 桥
    # 共用；分属不同静态库，机制件居公共下游，符号经 airy_common 提供）
    utils/ipc/daemon_rpc_req.c
    # 0.1.19 §333: daemon health/stats 回信机制件（错置件消解取一：
    # tool_d 与 cupolas_d 跨层同形样板，信封与文案单一事实源）
    utils/ipc/daemon_replies.c
    # 0c A 类直搬：airy_event_loop 全家族（三后端各自 #if 守卫，全平台编译）
    utils/sync/airy_event_loop.c
    # 0.1.19 §139: POSIX 两后端共享机制（epoll/kqueue fd 表 + 就绪分发 + 计数）
    utils/sync/airy_event_loop_posix.c
    utils/sync/airy_event_loop_epoll.c
    utils/sync/airy_event_loop_win.c
    utils/sync/airy_event_loop_kqueue.c
    utils/sync/airy_event_timer.c
    # 0c A 类直搬：observability 域
    utils/observability/unified_metrics.c
    utils/observability/metrics_proc.c
    # 统一指标导出域：Prometheus/JSON 序列化（内部契约 unified_metrics_internal.h）
    utils/observability/metrics_export.c
    utils/observability/alert_manager.c
    utils/observability/alert_manager_eval.c
    utils/observability/alert_manager_alert.c
    # 0c A 类直搬：security 域（log_sanitizer）
    utils/security/log_sanitizer.c
    # 0.1.21 门禁收敛：SHA-256/HMAC、base64url、密钥与令牌 MAC 机制件
    # （agent_d 续跑令牌 / airy_cli status / mem_d 缓存键三份副本取一）
    utils/security/airy_sha256.c
    utils/security/airy_b64url.c
    utils/security/airy_secret.c
    # 0c A 类直搬：跨进程服务发现全家族（g14 补完 P0.17 phase 4 半程迁移，
    # daemons src/discovery 权威实现落位，符号经 airy_common 提供）
    utils/sd/service_discovery.c
    utils/sd/service_discovery_lb.c
    utils/sd/service_discovery_api.c
    utils/sd/service_discovery_stats.c
    utils/sd/service_discovery_backend_shm.c
    utils/sd/service_discovery_backend_file.c
    utils/sd/service_discovery_helper.c
    # g14b 补全：daemon_bootstrap_sd 一键引导实现归位（公开头 daemon_bootstrap_sd.h
    # 同址），daemons 侧同名源删除，符号经 airy_common PUBLIC 提供
    utils/sd/daemon_bootstrap_sd.c
    # 0c A 类直搬：svc 生命周期机制族归位（0.1.19 S74 层界错置回位，
    # daemons src/svc 同名三源删除，符号经 airy_common PUBLIC 提供）
    utils/svc/svc_common.c
    utils/svc/svc_common_registry.c
    utils/svc/svc_common_ops.c
)

if(ENABLE_COVERAGE)
    # fork 子进程在 exec 前仅允许异步信号安全调用：关闭进程派生原语的覆盖率插桩，
    # 避免编译器 gcov 运行时在子进程内 dump 计数（写入沙箱外路径失败时会把诊断输出
    # 混入被捕获的 stderr）；覆盖率仍由父进程与其余翻译单元正常采集。
    set_source_files_properties(platform/src/platform_process.c PROPERTIES
        COMPILE_OPTIONS "-fno-profile-arcs;-fno-test-coverage")
endif()
# 旧 IPC 通道族（channel/server/client/shm/mq/rpc + common）已于 0.1.20 退役：
# A-IPC 收口后生产侧唯一通道为 daemon_rpc_client（unix socket + JSON-RPC），
# 旧族全仓零生产消费者（仅自身单测），且 POSIX-only 与三端屏蔽目标背离。
# 熔断器（circuit_breaker）全平台编译：仅依赖 airy_mtx_t 与标准库，无
# POSIX 依赖（原误并入上方 NOT WIN32 组）。#118 实证 MSVC 下
# airy_coreloopthree orchestrator 引用 cb_*（cb_manager_create 等）时
# think_d 12×LNK2001——Windows 同样需要熔断能力，从 ipc_common 组剥离。
list(APPEND SOURCES utils/ipc/circuit_breaker.c
     utils/ipc/circuit_breaker_state.c)
# 0.1.19 §3.6 D7: IPC 重连退避 + 失败窗口聚合原语全平台编译：纯算术状态机，
# 无 POSIX/日志依赖（gateway PEP epoch 观察线程为当前唯一消费方）。
list(APPEND SOURCES utils/ipc/ipc_backoff.c)

# 0.1.21 S30-P1-5: hall 读侧线上事件形态（磁盘 envelope → 扁平事件）收敛
# 到 commons 单点。cJSON 依赖只落在本件，写侧对象保持无 cJSON 可编译，
# 故仅在 AIRY_HAS_CJSON 时入编译单元列表。
if(AIRY_HAS_CJSON)
    list(APPEND SOURCES utils/hall/hall_event_wire.c)
endif()

add_library(airy_common STATIC ${SOURCES})

# 8.2.3 (SSoT): monotonic clock single source — corekern clock.c is compiled
# into airy_common so every airy_common consumer resolves airy_time_ns/ms
# without a reverse link edge to atoms (single-pass GNU ld ordering keeps
# corekern members before commons; see atoms/CMakeLists.txt note).
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../atoms/corekern/src/time/clock.c")
    target_sources(airy_common PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../atoms/corekern/src/time/clock.c)
    # clock.c include closure (airy_time.h -> error.h + export.h) lives in
    # the corekern include tree; PRIVATE so consumers are unaffected.
    target_include_directories(airy_common PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/../atoms/corekern/include)
else()
    # prebuilt atoms mode: sources are stripped from the delivery tree; the
    # symbols then resolve from prebuilt libairy_core.a instead.
    message(WARNING
        "atoms corekern clock.c not found (prebuilt mode?) — "
        "airy_time_ns/ms will resolve from prebuilt libairy_core.a")
endif()

# 验证源文件存在性
airy_print_info("[COMMONS] Verifying source files...")
set(_missing_count 0)
foreach(_src ${SOURCES})
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_src}")
        airy_print_warn("[COMMONS]   [MISSING] ${_src}")
        math(EXPR _missing_count "${_missing_count} + 1")
    endif()
endforeach()
if(_missing_count EQUAL 0)
    airy_print_info("[COMMONS]   All source files verified OK")
else()
    airy_print_warn("[COMMONS]   ${_missing_count} source file(s) MISSING!")
endif()

# 验证 include 目录存在性
airy_print_info("[COMMONS] Verifying include directories...")
set(_inc_dirs
    platform/include
    utils/types
    utils/logging
    utils/error
    utils/sync
    utils/include
    utils/memory
    utils/string
    utils/compat
    utils/token
    utils/observability
    utils/io
    utils/security
    utils/cache
    utils/platform
    utils/config_unified
    utils/execution
    utils/cognition
    utils/ipc
    utils/sd
    utils/svc
    utils/uuid
    # 0.1.19 §60: 任务大厅事件磁盘格式 SSoT
    utils/hall
    # 0.1.19 §130: 字符串→下标哈希索引 SSoT
    utils/ds
    # P0.18.2: cJSON 三步曲宏化辅助头文件（header-only）
    utils/cjson
    # 阶段 2: 统一扩展注册表头
    utils/ext
    # P0-01: [SC] 共享契约层头文件（IRON-9 v2）
    include
)
set(_inc_missing 0)
foreach(_inc ${_inc_dirs})
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${_inc}")
        airy_print_ok("[COMMONS]   [OK] ${_inc}")
    else()
        airy_print_warn("[COMMONS]   [MISSING] ${_inc}")
        math(EXPR _inc_missing "${_inc_missing} + 1")
    endif()
endforeach()
if(_inc_missing GREATER 0)
    airy_print_warn("[COMMONS]   ${_inc_missing} include directory(ies) MISSING!")
endif()

set_source_files_properties(
    # memory 核心层按功能域拆分：状态机+分配 / 调试核心
    utils/memory/memory_core.c
    utils/memory/memory_debug_core.c
    utils/memory/memory_common.c
    utils/memory/memory_stats_reporter.c
    utils/memory/memory_prealloc.c
    utils/logging/logging_core.c
    utils/logging/logging_format.c
    utils/logging/logging_backend_file.c
    utils/logging/logging_async.c
    PROPERTIES COMPILE_DEFINITIONS "AIRY_COMPLIANCE_IMPL"
)

if(MSVC)
    target_compile_options(airy_common PRIVATE /std:c11 /utf-8 /W3 /wd4819 /wd4005 /D_ENABLE_ATOMIC_ALIGNMENT_FIX)
endif()

target_include_directories(airy_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/include
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/types
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/logging
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/error
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/sync
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/include
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/memory
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/string
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/compat
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/token
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/observability
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/io
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/security
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/cache
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/platform
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/config_unified
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/execution
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/cognition
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/ipc
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/sd
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/svc
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/uuid
    # 0.1.19 §60: 任务大厅事件磁盘格式 SSoT
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/hall
    # 0.1.19 §130: 字符串→下标哈希索引 SSoT
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/ds
    # P0.18.2: cJSON 三步曲宏化辅助头文件（header-only）
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/cjson
    # 阶段 2: 统一扩展注册表头
    ${CMAKE_CURRENT_SOURCE_DIR}/utils/ext
    # P0-01: [SC] 共享契约层头文件（IRON-9 v2，6 核心 + 1 补充 + uapi_compat）
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(APPLE)
    # macOS：特性宏由上层（cmake/platform.cmake 的 APPLE 分支
    # _POSIX_C_SOURCE=200112L + _DARWIN_C_SOURCE）统一决定；target 级
    # 重定义 200809L 会把 SDK 收紧成 glibc 语义，隐藏 Darwin 平台声明。
    target_compile_definitions(airy_common PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_definitions(airy_common PRIVATE _CRT_SECURE_NO_WARNINGS _GNU_SOURCE _POSIX_C_SOURCE=200809L _XOPEN_SOURCE=700)
endif()
if(NOT AIRY_HAS_CJSON)
    target_compile_definitions(airy_common PRIVATE AIRY_NO_CJSON)
endif()

# 版本宏不在此注入：唯一权威为顶层 CMakeLists.txt 的
# add_compile_definitions(AIRYRT_VERSION=...)（源自 VERSION 文件），
# compat.c 直接消费 AIRYRT_VERSION（commons/include/airyrt_version.h）。

target_link_libraries(airy_common
    PUBLIC Threads::Threads
    PUBLIC airy_compile_defs
)

if(AIRY_HAS_CJSON)
    if(cJSON_FOUND)
        target_link_libraries(airy_common PRIVATE cjson)
        if(cJSON_INCLUDE_DIRS)
            target_include_directories(airy_common PRIVATE ${cJSON_INCLUDE_DIRS})
        endif()
    elseif(CJSON_FOUND)
        target_link_libraries(airy_common PRIVATE ${CJSON_LIBRARIES})
        if(CJSON_INCLUDE_DIRS)
            target_include_directories(airy_common PRIVATE ${CJSON_INCLUDE_DIRS})
        endif()
    endif()
endif()

install(TARGETS airy_common DESTINATION lib)
install(DIRECTORY platform/include/ DESTINATION include/agentrt/platform)
# 扁平化：utils/<X>/ 平铺后仅安装公共头（*.h），排除 _internal.h
install(DIRECTORY utils/token/ DESTINATION include/agentrt/utils/token
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/observability/ DESTINATION include/agentrt/utils/observability
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/logging/ DESTINATION include/agentrt/utils/logging
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/error/ DESTINATION include/agentrt/utils/error
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/config_unified/ DESTINATION include/agentrt/utils/config_unified
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/execution/ DESTINATION include/agentrt/utils/execution
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/io/ DESTINATION include/agentrt/utils/io
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/types/ DESTINATION include/agentrt/utils/types
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/security/ DESTINATION include/agentrt/utils/security
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/memory/ DESTINATION include/agentrt/utils/memory
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/string/ DESTINATION include/agentrt/utils/string
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/hall/ DESTINATION include/agentrt/utils/hall
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/ds/ DESTINATION include/agentrt/utils/ds
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/sync/ DESTINATION include/agentrt/utils/sync
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/cache/ DESTINATION include/agentrt/utils/cache
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/compat/ DESTINATION include/agentrt/utils/compat
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/ipc/ DESTINATION include/agentrt/utils/ipc
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/sd/ DESTINATION include/agentrt/utils/sd
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/svc/ DESTINATION include/agentrt/utils/svc
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/platform/ DESTINATION include/agentrt/utils/platform
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/cognition/ DESTINATION include/agentrt/utils/cognition
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/cjson/ DESTINATION include/agentrt/utils/cjson
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
install(DIRECTORY utils/ext/ DESTINATION include/agentrt/utils/ext
        FILES_MATCHING PATTERN "*.h" PATTERN "*_internal.h" EXCLUDE)
# P0-01: [SC] 共享契约层头文件（IRON-9 v2；物理宿主 = kernel UAPI 路径）
install(DIRECTORY include/linux/airymax/ DESTINATION include/linux/airymax)
# M1-1a: 工具目录 OpenAI tools schema 单一权威（agent_d/gateway/tool_d 共引）
install(FILES include/airy_tool_schema.h DESTINATION include/agentrt)
# M1-1d: agent.run_stream v1 事件帧协议 schema 单一权威（agent_d/gateway/sdk-rust 共引）
install(FILES include/airy_run_stream.h DESTINATION include/agentrt)
# B2: llm_d complete_stream 的 RS 分帧协议单一权威（llm_d/atoms/agent_d 共引）
install(FILES include/airy_llm_stream.h DESTINATION include/agentrt)

option(BUILD_TESTS "Build unit tests" ON)
if(BUILD_TESTS)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests")
        add_subdirectory(tests)
    endif()
endif()
