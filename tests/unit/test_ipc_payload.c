// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_ipc_payload.c
 * @brief 类型化 IPC 载荷编码件单元测试：JSON-RPC 直通/文本加帧往返、
 *        非帧输入按首字符归类、帧损坏拒解、is_framed 判别与 name 映射。
 */

#include "ipc_payload.h"

#include "airy_memory.h"

#include <stdio.h>
#include <string.h>

#define TEST_ASSERT(condition, message)           \
    do {                                          \
        if (!(condition)) {                       \
            fprintf(stderr, "✗FAIL: %s\n", message); \
            return 1;                             \
        }                                         \
    } while (0)

static int passed_tests = 0;
static int failed_tests = 0;

/* 断言 encode 成功且输出为 9 字节自描述帧：magic/version/type/LE24 长度
 * 逐字节核对，帧内负载与原文一致。payload_text 必须是字符串字面量。 */
#define ASSERT_ENCODED_FRAME(type, payload_text)                             \
    do {                                                                     \
        static const uint8_t p_[] = payload_text;                            \
        size_t pl_ = sizeof(p_) - 1;                                         \
        void *w_ = NULL;                                                     \
        size_t wl_ = 0;                                                      \
        TEST_ASSERT(airy_ipc_pt_encode((type), p_, pl_, &w_, &wl_) == 0,     \
                    "encode 应成功");                                        \
        TEST_ASSERT(wl_ == AIRY_IPC_PT_HEADER_SIZE + pl_,                    \
                    "帧长应为 9+len");                                       \
        const uint8_t *b_ = (const uint8_t *)w_;                             \
        TEST_ASSERT(b_[0] == AIRY_IPC_PT_MAGIC0 &&                           \
                        b_[1] == AIRY_IPC_PT_MAGIC1,                         \
                    "帧头 magic 应为 'A''P'");                               \
        TEST_ASSERT(b_[2] == AIRY_IPC_PT_VERSION, "帧版本应为 1");           \
        TEST_ASSERT(b_[3] == ((unsigned)(type) & 0xFFu) &&                   \
                        b_[4] == ((unsigned)(type) >> 8),                    \
                    "type 应为小端 u16");                                    \
        TEST_ASSERT(b_[5] == (pl_ & 0xFFu) && b_[6] == 0 &&                  \
                        b_[7] == 0 && b_[8] == 0,                            \
                    "负载长应为小端 u32");                                   \
        TEST_ASSERT(memcmp(b_ + AIRY_IPC_PT_HEADER_SIZE, p_, pl_) == 0,      \
                    "帧内负载应与原文一致");                                 \
        TEST_ASSERT(airy_ipc_pt_is_framed(w_, wl_) == 1,                     \
                    "输出应被 is_framed 识别为帧");                          \
        AIRY_FREE(w_);                                                       \
    } while (0)

static int test_encode_jsonrpc_passthrough(void)
{
    const char *payload = "{\"method\":\"ping\"}";
    void *wire = NULL;
    size_t wire_len = 0;

    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_JSONRPC, payload,
                                   strlen(payload), &wire, &wire_len) == 0,
                "JSON-RPC encode 应成功");
    TEST_ASSERT(wire_len == strlen(payload), "JSON-RPC 应按原文直通复制");
    TEST_ASSERT(memcmp(wire, payload, wire_len) == 0, "直通内容应逐字节一致");
    TEST_ASSERT(airy_ipc_pt_is_framed(wire, wire_len) == 0,
                "JSON-RPC 直通不应带帧头");
    AIRY_FREE(wire);

    /* JSON-RPC 空正文无意义：拒绝 */
    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_JSONRPC, NULL, 0, &wire,
                                   &wire_len) == -1,
                "JSON-RPC 零长度应拒绝");
    TEST_ASSERT(wire == NULL, "失败时输出应为 NULL");
    return 0;
}

static int test_encode_frames_all_frame_types(void)
{
    ASSERT_ENCODED_FRAME(AIRY_IPC_PT_TEXT, "step 1 done");
    ASSERT_ENCODED_FRAME(AIRY_IPC_PT_BINARY, "\x00\x01\xff");
    ASSERT_ENCODED_FRAME(AIRY_IPC_PT_CONTROL, "stop");
    ASSERT_ENCODED_FRAME(AIRY_IPC_PT_STATUS, "ok");

    /* 帧类型允许零长度负载（仅 9 字节帧头），与 JSON-RPC 语义相反 */
    void *wire = NULL;
    size_t wire_len = 0;
    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_TEXT, NULL, 0, &wire,
                                   &wire_len) == 0,
                "TEXT 零长度应允许（空帧）");
    TEST_ASSERT(wire_len == AIRY_IPC_PT_HEADER_SIZE, "空帧应仅含帧头");
    AIRY_FREE(wire);
    return 0;
}

static int test_encode_rejects_bad_input(void)
{
    const char *payload = "x";
    void *wire = (void *)0x1; /* 非零哨兵，验证失败时被置 NULL */
    size_t wire_len = 99;

    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_UNKNOWN, payload, 1, &wire,
                                   &wire_len) == -1,
                "UNKNOWN 类型应拒绝");
    TEST_ASSERT(airy_ipc_pt_encode((airy_ipc_payload_type_t)0x99, payload, 1,
                                   &wire, &wire_len) == -1,
                "未定义类型值应拒绝");
    /* 两类类型错误在参数检查之后返回，实现保证输出已被清零 */
    TEST_ASSERT(wire == NULL && wire_len == 0, "类型拒绝时输出应清零");
    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_TEXT, NULL, 1, &wire,
                                   &wire_len) == -1,
                "len>0 且 payload=NULL 应拒绝");
    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_TEXT, payload, 1, NULL,
                                   &wire_len) == -1,
                "out=NULL 应拒绝");
    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_TEXT, payload, 1, &wire,
                                   NULL) == -1,
                "out_len=NULL 应拒绝");
    return 0;
}

static int test_decode_roundtrip(void)
{
    /* TEXT 帧往返：解码类型/切片内容/切片长度逐项核对 */
    const char *text = "phase: restore";
    void *wire = NULL;
    size_t wire_len = 0;
    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_TEXT, text, strlen(text), &wire,
                                   &wire_len) == 0,
                "encode 应成功");
    airy_ipc_payload_type_t type = AIRY_IPC_PT_UNKNOWN;
    const void *slice = NULL;
    size_t slice_len = 0;
    TEST_ASSERT(airy_ipc_pt_decode(wire, wire_len, &type, &slice,
                                   &slice_len) == 0,
                "帧 decode 应成功");
    TEST_ASSERT(type == AIRY_IPC_PT_TEXT, "解码类型应为 TEXT");
    TEST_ASSERT(slice_len == strlen(text), "切片长应等于原文长");
    TEST_ASSERT(slice != NULL && memcmp(slice, text, slice_len) == 0,
                "切片内容应与原文一致");
    AIRY_FREE(wire);

    /* BINARY 含 NUL 的往返：长度保持，不按 C 串截断 */
    const uint8_t blob[] = {0x00, 0xA5, 0x00, 0x5A};
    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_BINARY, blob, sizeof(blob),
                                   &wire, &wire_len) == 0,
                "BINARY encode 应成功");
    TEST_ASSERT(airy_ipc_pt_decode(wire, wire_len, &type, &slice,
                                   &slice_len) == 0,
                "BINARY decode 应成功");
    TEST_ASSERT(type == AIRY_IPC_PT_BINARY, "解码类型应为 BINARY");
    TEST_ASSERT(slice_len == sizeof(blob), "二进制切片应保留完整长度");
    TEST_ASSERT(memcmp(slice, blob, sizeof(blob)) == 0, "二进制内容应一致");
    AIRY_FREE(wire);
    return 0;
}

static int test_decode_classifies_raw_input(void)
{
    airy_ipc_payload_type_t type = AIRY_IPC_PT_UNKNOWN;
    const void *slice = NULL;
    size_t slice_len = 0;

    /* 裸 JSON 对象：整段归为 JSON-RPC（不带帧头也能解码） */
    const char *raw_json = "{\"id\":1}";
    TEST_ASSERT(airy_ipc_pt_decode(raw_json, strlen(raw_json), &type, &slice,
                                   &slice_len) == 0,
                "裸 JSON 对象 decode 应成功");
    TEST_ASSERT(type == AIRY_IPC_PT_JSONRPC, "裸 JSON 对象应归类 JSON-RPC");
    TEST_ASSERT(slice == (const void *)raw_json && slice_len == 8,
                "JSON-RPC 切片应为整段原文");

    /* 裸 JSON 数组同样按 JSON-RPC 归类 */
    const char *raw_arr = "[1,2]";
    TEST_ASSERT(airy_ipc_pt_decode(raw_arr, strlen(raw_arr), &type, &slice,
                                   &slice_len) == 0,
                "裸 JSON 数组 decode 应成功");
    TEST_ASSERT(type == AIRY_IPC_PT_JSONRPC, "裸 JSON 数组应归类 JSON-RPC");

    /* 前导空白后接 '{'：跳过空白仍归类 JSON-RPC */
    const char *ws_json = "  \t {\"a\":1}";
    TEST_ASSERT(airy_ipc_pt_decode(ws_json, strlen(ws_json), &type, &slice,
                                   &slice_len) == 0,
                "前导空白 JSON decode 应成功");
    TEST_ASSERT(type == AIRY_IPC_PT_JSONRPC, "跳过空白后应归类 JSON-RPC");

    /* 其余非帧内容归为 TEXT */
    const char *plain = "hello ipc";
    TEST_ASSERT(airy_ipc_pt_decode(plain, strlen(plain), &type, &slice,
                                   &slice_len) == 0,
                "纯文本 decode 应成功");
    TEST_ASSERT(type == AIRY_IPC_PT_TEXT, "非帧非 JSON 应归类 TEXT");
    TEST_ASSERT(slice_len == strlen(plain), "TEXT 切片应为整段原文");
    return 0;
}

static int test_decode_rejects_corrupt_and_bad_input(void)
{
    airy_ipc_payload_type_t type = AIRY_IPC_PT_UNKNOWN;
    const void *slice = NULL;
    size_t slice_len = 0;

    /* 合法 TEXT 帧作为改造基底 */
    void *wire = NULL;
    size_t wire_len = 0;
    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_TEXT, "payload", 7, &wire,
                                   &wire_len) == 0,
                "encode 应成功");
    uint8_t *bytes = (uint8_t *)wire;

    /* 帧头被截短（<9 字节）应拒解 */
    TEST_ASSERT(airy_ipc_pt_decode(wire, AIRY_IPC_PT_HEADER_SIZE - 1, &type,
                                   &slice, &slice_len) == -1,
                "截短帧头应拒解");

    /* 版本字节非 1 应拒解 */
    bytes[2] = 2;
    TEST_ASSERT(airy_ipc_pt_decode(wire, wire_len, &type, &slice,
                                   &slice_len) == -1,
                "版本不符应拒解");
    bytes[2] = AIRY_IPC_PT_VERSION;

    /* 声明的负载长超出实际剩余字节应拒解 */
    bytes[6] = 0xFF;
    TEST_ASSERT(airy_ipc_pt_decode(wire, wire_len, &type, &slice,
                                   &slice_len) == -1,
                "负载长越界应拒解");
    AIRY_FREE(wire);

    /* 全空白输入应拒绝（无法归类） */
    const char *blank = "  \t\r\n ";
    TEST_ASSERT(airy_ipc_pt_decode(blank, strlen(blank), &type, &slice,
                                   &slice_len) == -1,
                "全空白输入应拒绝");

    /* 参数非法面：NULL 缓冲、零长度、输出指针缺失 */
    TEST_ASSERT(airy_ipc_pt_decode(NULL, 5, &type, &slice, &slice_len) == -1,
                "buf=NULL 应拒绝");
    TEST_ASSERT(airy_ipc_pt_decode("abc", 0, &type, &slice, &slice_len) == -1,
                "len=0 应拒绝");
    TEST_ASSERT(airy_ipc_pt_decode("abc", 3, NULL, &slice, &slice_len) == -1,
                "out_type=NULL 应拒绝");
    TEST_ASSERT(airy_ipc_pt_decode("abc", 3, &type, NULL, &slice_len) == -1,
                "out_payload=NULL 应拒绝");
    TEST_ASSERT(airy_ipc_pt_decode("abc", 3, &type, &slice, NULL) == -1,
                "out_len=NULL 应拒绝");
    return 0;
}

static int test_is_framed_discrimination(void)
{
    void *frame = NULL;
    size_t frame_len = 0;
    TEST_ASSERT(airy_ipc_pt_encode(AIRY_IPC_PT_CONTROL, "go", 2, &frame,
                                   &frame_len) == 0,
                "encode 应成功");
    TEST_ASSERT(airy_ipc_pt_is_framed(frame, frame_len) == 1,
                "自描述帧应判为 framed");
    TEST_ASSERT(airy_ipc_pt_is_framed(frame, 2) == 1,
                "仅 magic 两字节也应判为 framed");
    AIRY_FREE(frame);

    const char *raw = "{\"a\":1}";
    TEST_ASSERT(airy_ipc_pt_is_framed(raw, strlen(raw)) == 0,
                "裸 JSON 不应判为 framed");
    TEST_ASSERT(airy_ipc_pt_is_framed("A", 1) == 0, "不足两字节应判 0");
    TEST_ASSERT(airy_ipc_pt_is_framed("APX", 3) == 1,
                "判别只看前两字节：'AP' 前缀即 framed");
    TEST_ASSERT(airy_ipc_pt_is_framed("BQ", 2) == 0,
                "非 'AP' 前缀应判 0");
    TEST_ASSERT(airy_ipc_pt_is_framed(NULL, 9) == 0, "NULL 应判 0");
    TEST_ASSERT(airy_ipc_pt_is_framed("AP", 0) == 0, "len=0 应判 0");
    return 0;
}

static int test_name_mapping(void)
{
    TEST_ASSERT(strcmp(airy_ipc_pt_name(AIRY_IPC_PT_UNKNOWN), "unknown") == 0,
                "UNKNOWN 应映射 unknown");
    TEST_ASSERT(strcmp(airy_ipc_pt_name(AIRY_IPC_PT_JSONRPC), "jsonrpc") == 0,
                "JSONRPC 名称映射不符");
    TEST_ASSERT(strcmp(airy_ipc_pt_name(AIRY_IPC_PT_TEXT), "text") == 0,
                "TEXT 名称映射不符");
    TEST_ASSERT(strcmp(airy_ipc_pt_name(AIRY_IPC_PT_BINARY), "binary") == 0,
                "BINARY 名称映射不符");
    TEST_ASSERT(strcmp(airy_ipc_pt_name(AIRY_IPC_PT_CONTROL), "control") == 0,
                "CONTROL 名称映射不符");
    TEST_ASSERT(strcmp(airy_ipc_pt_name(AIRY_IPC_PT_STATUS), "status") == 0,
                "STATUS 名称映射不符");
    TEST_ASSERT(strcmp(airy_ipc_pt_name((airy_ipc_payload_type_t)0x7F),
                       "unknown") == 0,
                "越界类型应回退 unknown");
    return 0;
}

int main(void)
{
    struct {
        const char *name;
        int (*fn)(void);
    } tests[] = {
        {"encode_jsonrpc_passthrough", test_encode_jsonrpc_passthrough},
        {"encode_frames_all_frame_types", test_encode_frames_all_frame_types},
        {"encode_rejects_bad_input", test_encode_rejects_bad_input},
        {"decode_roundtrip", test_decode_roundtrip},
        {"decode_classifies_raw_input", test_decode_classifies_raw_input},
        {"decode_rejects_corrupt_and_bad_input",
         test_decode_rejects_corrupt_and_bad_input},
        {"is_framed_discrimination", test_is_framed_discrimination},
        {"name_mapping", test_name_mapping},
    };
    for (size_t i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        printf("🧪 Running %s...\n", tests[i].name);
        if (tests[i].fn() != 0) {
            fprintf(stderr, "✗Test failed: %s\n", tests[i].name);
            failed_tests++;
        } else {
            printf("✔PASS: %s\n", tests[i].name);
            passed_tests++;
        }
    }
    printf("\n结果: %d 通过, %d 失败\n", passed_tests, failed_tests);
    return failed_tests == 0 ? 0 : 1;
}
