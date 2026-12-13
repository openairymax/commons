/* SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd. */
/* SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0 */

/**
 * @file cache_string.c
 * @brief C 字符串键值编解码 + 字符串型缓存的便捷入口。
 *
 * 从 cache_common.c 拆出（G24 单文件体量）。切分依据是变更驱动：引擎
 * 随过期/驱逐/并发策略变化，本文件随「键值以何种形态表示」变化——
 * 换成定长键、二进制键、带长度的键都只动这里，引擎的临界区与双容器
 * 摘除逻辑不受影响。
 *
 * 所有函数都是 cache_config_t 的回调实现，签名受公共头约束，故需与
 * 引擎共享桶数（cache_internal.h），不能就地私有取模上界。
 */

#include "cache_common.h"
#include "cache_internal.h"

#include "../memory/memory_common.h"
#include "error.h"

#include <string.h>

cache_config_t cache_create_default_config(void)
{
    cache_config_t manager = {.capacity = 1000,
                              .ttl_sec = 3600,
                              .hash_func = cache_string_hash,
                              .compare_func = cache_string_compare,
                              .key_free_func = cache_string_free,
                              .value_free_func = cache_string_free,
                              .key_copy_func = cache_string_copy,
                              .value_copy_func = cache_string_copy};
    return manager;
}

unsigned int cache_string_hash(const void *key)
{
    const char *str = (const char *)key;
    unsigned int h = 5381;
    while (*str) {
        h = (h << 5) + h + *str++;
    }
    return h % CACHE_HASH_SIZE;
}

int cache_string_compare(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

void *cache_string_copy(const void *data)
{
    if (!data) {
        AIRY_ERROR_NULL(AIRY_ERR_INVALID_PARAM, "null parameter");
    }
    return memory_safe_strdup((const char *)data);
}

void cache_string_free(void *data)
{
    if (data) {
        memory_safe_free(data);
    }
}

cache_t cache_create_string_cache(size_t capacity, int ttl_sec)
{
    cache_config_t manager = cache_create_default_config();
    manager.capacity = capacity;
    manager.ttl_sec = ttl_sec;

    return cache_create(&manager);
}

int cache_get_string(cache_t cache, const char *key, char **out_value)
{
    return cache_get(cache, key, (void **)out_value);
}

void cache_put_string(cache_t cache, const char *key, const char *value)
{
    cache_put(cache, key, value);
}
