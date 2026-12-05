// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file test_trace.c
 * @brief trace（Span/事件导出 JSON）单元测试
 *
 * 覆盖：导出截断回归（0.1.21 §45.19 T1）——单条 span 的事件量超过导出
 * 缓冲余量时，trace_append 把 offset 钳到 buffer_size-1，本 span 余下追加
 * 全部丢失，仅靠整条 span 之后的扩容补不回已丢尾段，导出 JSON 在该 span
 * 处断掉。修正后被钳制即扩容并从本 span 起点重发，整份 JSON 完整。
 *
 * 依据：0.1.21 架构改进方案 §45.19（r104 复核残留 T1）。
 */

#include "trace.h"

#include "airy_memory.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_export_empty(void)
{
    printf("  test_export_empty...\n");
    airy_trace_cleanup();

    char *json = airy_trace_export();
    assert(json != NULL);
    assert(strcmp(json, "[\n\n]") == 0);

    AIRY_FREE(json);
    printf("    PASSED\n");
}

static void add_events(airy_trace_span_t *span, const char *prefix, int count, size_t attr_len)
{
    char attrs[600];
    if (attr_len >= sizeof(attrs)) {
        attr_len = sizeof(attrs) - 1;
    }
    /* 合法 JSON 字符串属性：{"k":"xxxx..."} */
    attrs[0] = '\0';
    snprintf(attrs, sizeof(attrs), "{\"k\":\"%0*d\"}", (int)(attr_len > 10 ? attr_len - 10 : 0), 0);

    for (int i = 0; i < count; i++) {
        char name[32];
        snprintf(name, sizeof(name), "%s_%03d", prefix, i);
        airy_trace_add_event(span, name, attrs);
    }
}

static int count_events(const char *json, const char *prefix)
{
    char needle[48];
    snprintf(needle, sizeof(needle), "{\"name\": \"%s_", prefix);
    int n = 0;
    for (const char *p = json; (p = strstr(p, needle)) != NULL; p++) {
        n++;
    }
    return n;
}

static void test_export_large_span(void)
{
    printf("  test_export_large_span...\n");
    airy_trace_cleanup();

    /* 初始导出缓冲 4096，span 之间仅预留 512 字节扩容余量。每条 span 最多
     * 64 条事件，属性最长 ~500 字节：一条满载 span ≈ 30 KB，必然在 span
     * 内部触发截断钳制；前后各放一条小 span，验证重发时分隔符与起点。 */
    airy_trace_span_t *a = airy_trace_begin("span_a", NULL);
    assert(a != NULL);
    add_events(a, "a", 2, 0);
    airy_trace_end(a);

    airy_trace_span_t *b = airy_trace_begin("wide_span", NULL);
    assert(b != NULL);
    add_events(b, "evt", 64, 480);
    airy_trace_end(b);

    airy_trace_span_t *c = airy_trace_begin("span_c", NULL);
    assert(c != NULL);
    add_events(c, "c", 2, 0);
    airy_trace_end(c);

    char *json = airy_trace_export();
    assert(json != NULL);

    /* 尾段完整：三条 span 的首尾事件、status、闭合、顶层数组闭合 */
    assert(strstr(json, "\"name\": \"span_a\"") != NULL);
    assert(strstr(json, "\"name\": \"wide_span\"") != NULL);
    assert(strstr(json, "\"name\": \"span_c\"") != NULL);
    assert(strstr(json, "evt_000") != NULL && strstr(json, "evt_063") != NULL);
    assert(strstr(json, "a_001") != NULL && strstr(json, "c_001") != NULL);
    assert(count_events(json, "evt") == 64);
    assert(count_events(json, "a") == 2 && count_events(json, "c") == 2);
    assert(strstr(json, "\"status\": \"ok\"") != NULL);
    size_t len = strlen(json);
    assert(len > 4096);
    assert(len >= 6 && strcmp(json + len - 6, "\n  }\n]") == 0);

    AIRY_FREE(json);
    airy_trace_cleanup();
    printf("    PASSED\n");
}

int main(void)
{
    printf("test_trace...\n");
    test_export_empty();
    test_export_large_span();
    printf("test_trace: all tests passed\n");
    return 0;
}
