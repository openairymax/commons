# commons 模块测试 CMakeLists.txt

# 测试代码豁免 BAN 严格合规：测试允许使用裸 malloc/free/memset 等函数
add_compile_definitions(AIRY_COMPLIANCE_IMPL)

enable_testing()

set(COMMONS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")

# 测试源文件
set(UNIT_TEST_SOURCES
    unit/test_platform.c
    # 选项化捕获执行（0.1.21 沙箱接线）：输出/工作目录/超时/取消四态
    unit/test_platform_run.c
    # 时间服务：逻辑墙钟 / 时区 / SNTP 校对 / 周期同步（2026-08-30）
    unit/test_platform_time.c
    # 加速器能力探测（0.1.21 B-0）：归类/虚拟排除/三值完备/可重复
    unit/test_platform_gpu.c
    unit/test_error.c
    unit/test_logger.c
    unit/test_token.c
    # 统一类型定义（含 IPC 类型/错误码/宏契约）；已适配 cmocka_stub
    unit/test_types.c
    # 改进1（异步可中断）：取消令牌（原子标志 + 回调唤醒链 + 跨线程唤醒）
    unit/test_cancel_token.c
    # 阶段 2: 统一扩展注册表 + 四域 provider 契约
    unit/test_airy_ext.c
    # 阶段 3: 品牌化 ID（trace_id/msg_id 结构化命名）
    unit/test_airy_id.c
    # Windows POSIX ERE 引擎（Linux 上直测 airy_re_* API）
    unit/test_airy_regex.c
    # 文件增删改查（CRUD）跨平台往返（coding 场景基础能力）
    unit/test_io.c
    # 统一 LRU 缓存（B16-S6 表二 #1 下沉：实现+测试自 llm_d cache 收敛至此）
    unit/test_cache_common.c
    # UTF-8 校验（RFC 3629）与非法序列清洗（U+FFFD 替换）
    unit/test_string_utf8.c
    # 回填预算（C-23：默认 8 KB 可配 + 头尾保留 + UTF-8 边界回退）
    unit/test_text_budget.c
    # 关键词切分（0.1.21 C-13：码点计数、CJK 分隔、单字虚词出局）
    unit/test_text_keywords.c
    # JSON 键定位（0.1.21 D-5：层级路径/字符串内嵌键不误匹配/歧义可区分）
    unit/test_json_key.c
    # 跨进程服务发现（g14 随权威实现自 daemons 迁入；自含测试框架）
    unit/test_service_discovery.c
    # 任务大厅事件磁盘格式 SSoT（§60 hall 事件写侧契约：命名/gseq 续接/prev_file/ACL）
    unit/test_hall_event.c
    # 字符串→下标哈希索引 SSoT（§130 djb2 + 墓碑删除 + 压实；含探测链回归）
    unit/test_hindex.c
    # 统一配置（§72 schema 默认值施加契约：按类型填充/幂等/既有键保持/服务接线）
    unit/test_config_unified.c
    # 配置生效自证（0.1.21 A-8）：三值判定/逃生开关/指纹可复现与可区分
    unit/test_config_attest.c
    # 超时预算树（0.1.21 C-21）：档位解析/env 覆盖/单调钳制/think 余量
    unit/test_budget.c
    # AIRY_HOME 路径体系（运行时目录覆盖优先级：显式 AIRY_RUNTIME_DIR 权威，
    # 未设置时派生；解析为进程级一次性状态，故下方按环境分两次注册）
    unit/test_platform_paths.c
    # AF_UNIX 连接/绑定原语（0.1.21 §33.2 #13）：端点建立与权限位、阻塞与
    # 非阻塞+poll 两条连接路径、错误分流（ENOENT 保留 / ENAMETOOLONG 判非法）、
    # 陈旧节点回收与 backlog 兜底
    unit/test_platform_unix_sock.c
    # svc 生命周期机制族（0.1.19 S74 随权威实现自 daemons 迁入；自含测试）
    unit/test_svc_common.c
    unit/test_svc_stop.c
    # JSON-RPC 2.0 母件面（0.1.19 u76 随 gateway jsonrpc.c 下沉归一迁入；
    # validate_strict / create_success / create_error 协议合规）
    unit/test_jsonrpc.c
    # 原生执行沙箱机制 SSoT（§204：global_read 双模式 + Landlock/seccomp
    # fork 真实行为 + deny-list 网络拦截，全项目唯一沙箱机制测试）
    unit/test_platform_sandbox.c
    # ErrorModel v1 错误分类 SSoT（0.1.19 §3.7.2 N1：五类 golden +
    # class/JSON 信封往返；直断 cJSON，需自链 cjson）
    unit/test_err_class.c
    # A-IPC 类型化载荷编解码（g48 R6：JSON-RPC 直通/文本加帧往返、
    # 非帧归类、帧损坏拒解、is_framed 判别与 name 映射）
    unit/test_ipc_payload.c
    # trace 导出 JSON 截断回归（0.1.21 §45.19 T1：单 span 超余量时扩容重发）
    unit/test_trace.c
    # 子进程等待墙钟回归（0.1.21 §45.23 P0-1：早退不烧预算、超时按 deadline）
    unit/test_process_wait.c
    # 共享密码机制件（g48 R6）：SHA-256/HMAC 已知向量、流式一致性、
    # hex/base64url 往返与拒解、密钥 env 派生、令牌签名/篡改拒验
    unit/test_security.c
)

# 任务检查点读回（g48 R6：save→load 往返一致、损坏/篡改拒载、
# 多版本目录取最大序号）；目录遍历与临时目录依赖 POSIX（dirent、
# /tmp、mkdir(2)），Windows 腿暂不编译（实现本体已含 _WIN32
# FindFirstFileA 分支，读回 Windows 回归后续单独补）。
if(NOT WIN32)
    list(APPEND UNIT_TEST_SOURCES unit/test_checkpoint.c)
endif()

# 旧 IPC 通道族测试随实现于 0.1.20 退役（实现零生产消费者，见 commons/CMakeLists.txt）。

# 单元测试可执行文件
foreach(test_source ${UNIT_TEST_SOURCES})
    get_filename_component(test_name ${test_source} NAME_WE)

    add_executable(${test_name} ${test_source})

    # test_service_discovery.c 已按功能域拆分，需一并编译各域文件
    if(test_source STREQUAL "unit/test_service_discovery.c")
        target_sources(${test_name} PRIVATE
            unit/test_service_discovery_lifecycle.c
            unit/test_service_discovery_discover.c
            unit/test_service_discovery_select.c
            unit/test_service_discovery_health.c
            unit/test_service_discovery_misc.c
        )
    endif()

    # test_jsonrpc 直接断言 cJSON 结构（airy_common 为 PRIVATE 链接 cjson，
    # 符号不传播），需自链 cjson 并取 cjson_helpers 头路径；
    # test_hall_event 的读侧压平原语（hall_event_wire.c）同样经 cjson 出符号。
    if(test_source STREQUAL "unit/test_jsonrpc.c" OR
       test_source STREQUAL "unit/test_err_class.c" OR
       test_source STREQUAL "unit/test_hall_event.c")
        target_include_directories(${test_name} PRIVATE
            ${COMMONS_ROOT}/utils/cjson)
        if(AIRY_HAS_CJSON)
            target_link_libraries(${test_name} PRIVATE cjson)
        endif()
    endif()

    # test_checkpoint 直测 execution 域头（checkpoint.h，读回侧 O-49），
    # 该目录属内部头不外扬，公共 include 列表未含，故单独补路径。
    if(test_source STREQUAL "unit/test_checkpoint.c")
        target_include_directories(${test_name} PRIVATE
            ${COMMONS_ROOT}/utils/execution)
    endif()

    target_include_directories(${test_name} PRIVATE
        ${COMMONS_ROOT}/include
        ${COMMONS_ROOT}/platform/include
        ${COMMONS_ROOT}/utils/logging
        ${COMMONS_ROOT}/utils/error
        ${COMMONS_ROOT}/utils/string
        ${COMMONS_ROOT}/utils/observability
        ${COMMONS_ROOT}/utils/types
        ${COMMONS_ROOT}/utils/token
        ${COMMONS_ROOT}/utils/ipc
        ${COMMONS_ROOT}/utils/sd
        ${COMMONS_ROOT}/utils/svc
        ${COMMONS_ROOT}/utils/memory
        ${COMMONS_ROOT}/utils/sync
        ${COMMONS_ROOT}/utils/cache
        ${COMMONS_ROOT}/utils/ext
        ${COMMONS_ROOT}/utils/io
        ${COMMONS_ROOT}/utils/hall
        ${COMMONS_ROOT}/utils/ds
        ${COMMONS_ROOT}/utils/config_unified
        ${COMMONS_ROOT}/tests/utils
        ${CMAKE_CURRENT_SOURCE_DIR}
    )

    target_link_libraries(${test_name} PRIVATE
        airy_common
        airy_core
    )

    # 路径体系与等待回归均按用例分条注册（见文件末尾），跳过通用注册以免
    # 同名可执行体被整体重复执行、并让 ctest 名称与施工卡一致。
    if(NOT test_source STREQUAL "unit/test_platform_paths.c" AND
       NOT test_source STREQUAL "unit/test_process_wait.c")
        add_test(
            NAME "commons_test_${test_name}"
            COMMAND ${test_name}
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        )
    endif()
endforeach()

# AIRY_HOME 路径体系：同一可执行体、两套环境（解析为进程级一次性状态）。
if(TARGET test_platform_paths)
    set(AIRY_PATHS_TEST_HOME "${CMAKE_CURRENT_BINARY_DIR}/paths-test-home")
    add_test(NAME commons_test_platform_paths_derive
             COMMAND test_platform_paths
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(commons_test_platform_paths_derive PROPERTIES
        ENVIRONMENT "AIRY_HOME=${AIRY_PATHS_TEST_HOME};AIRY_RUNTIME_DIR=")

    add_test(NAME commons_test_platform_paths_override
             COMMAND test_platform_paths
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    set_tests_properties(commons_test_platform_paths_override PROPERTIES
        ENVIRONMENT "AIRY_HOME=${AIRY_PATHS_TEST_HOME};AIRY_RUNTIME_DIR=${CMAKE_CURRENT_BINARY_DIR}/paths-test-run")
endif()

# P0-1 等待语义：同一可执行体按用例名分两条注册，名称与 §45.23 施工卡一致。
if(TARGET test_process_wait)
    add_test(NAME commons_test_process_wait_early_exit
             COMMAND test_process_wait early_exit
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    add_test(NAME commons_test_process_wait_timeout_accuracy
             COMMAND test_process_wait timeout_accuracy
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()

# argv 转义（0.1.21 复审：Windows CRT 引号规则；实现只在 Windows 腿编译）。
if(WIN32 AND TARGET test_process_wait)
    add_test(NAME commons_test_process_wait_win_argv
             COMMAND test_process_wait win_argv
             WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
endif()
