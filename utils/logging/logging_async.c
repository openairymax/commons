// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.

/**
 * @file logging_async.c
 * @brief 异步日志环形链路：有界队列、单后台线程与满队列分级策略
 */

#include "logging_internal.h"

#include <string.h>

#define ASYNC_DEFAULT_CAP 1024u

typedef struct log_async_node {
    struct log_async_node *next;
    log_level_t level;
    size_t console_len;
    size_t file_len;
    char payload[1];
} log_async_node_t;

typedef struct {
    bool mutex_ok;
    bool running;
    bool stop;
    bool paused;
    bool busy;
    size_t capacity;
    size_t count;
    uint64_t dropped;
    log_async_node_t *head;
    log_async_node_t *tail;
    airy_mtx_t lock;
    airy_cond_t work;
    airy_cond_t space;
    airy_thread_t thread;
} log_async_state_t;

static log_async_state_t g_async;

static void async_warn(uint64_t dropped)
{
    char msg[128];
    snprintf(msg, sizeof(msg), "async log queue full: dropped %llu records",
             (unsigned long long)dropped);
    log_record_t record = {.timestamp = airy_time_wall_ms(),
                           .mono_ms = airy_time_ms(),
                           .level = LOG_LEVEL_WARN,
                           .module = "logging.async",
                           .line = 0,
                           .trace_id = NULL,
                           .span_id = NULL,
                           .message = msg,
                           .thread_id = 0,
                           .process_id = 0};
    char buffer[MAX_MESSAGE_LEN * 2];
    size_t len = log_fmt_json(&record, buffer, sizeof(buffer));
    if (len == 0)
        return;
    log_emit_raw(buffer, len, buffer, len);
}

static void *async_worker(void *arg)
{
    (void)arg;
    for (;;) {
        airy_mtx_lock(&g_async.lock);
        while ((g_async.count == 0 || g_async.paused) && !g_async.stop)
            airy_cond_wait(&g_async.work, &g_async.lock);
        if (g_async.stop && g_async.count == 0) {
            airy_mtx_unlock(&g_async.lock);
            break;
        }
        log_async_node_t *node = g_async.head;
        g_async.head = node->next;
        if (!g_async.head)
            g_async.tail = NULL;
        g_async.count--;
        g_async.busy = true;
        airy_cond_broadcast(&g_async.space);
        airy_mtx_unlock(&g_async.lock);

        log_emit_raw(node->payload, node->console_len, node->payload + node->console_len,
                     node->file_len);
        AIRY_FREE(node);

        airy_mtx_lock(&g_async.lock);
        g_async.busy = false;
        airy_cond_broadcast(&g_async.space);
        airy_mtx_unlock(&g_async.lock);
    }
    return NULL;
}

int log_async_start(size_t capacity)
{
    /* 同步原语为进程级单例并在停启间复用，避免停机时等待者访问已销毁对象 */
    if (!g_async.mutex_ok) {
        if (airy_mtx_init(&g_async.lock) != 0)
            return AIRY_EINVAL;
        if (airy_cond_init(&g_async.work) != 0) {
            airy_mtx_destroy(&g_async.lock);
            return AIRY_EINVAL;
        }
        if (airy_cond_init(&g_async.space) != 0) {
            airy_cond_destroy(&g_async.work);
            airy_mtx_destroy(&g_async.lock);
            return AIRY_EINVAL;
        }
        g_async.mutex_ok = true;
    }
    airy_mtx_lock(&g_async.lock);
    if (g_async.running) {
        airy_mtx_unlock(&g_async.lock);
        return 0;
    }
    g_async.stop = false;
    g_async.paused = false;
    g_async.busy = false;
    g_async.count = 0;
    g_async.dropped = 0;
    g_async.head = NULL;
    g_async.tail = NULL;
    g_async.capacity = capacity == 0 ? ASYNC_DEFAULT_CAP : capacity;
    g_async.running = true;
    airy_mtx_unlock(&g_async.lock);
    if (airy_thread_create(&g_async.thread, async_worker, NULL) != 0) {
        airy_mtx_lock(&g_async.lock);
        g_async.running = false;
        airy_mtx_unlock(&g_async.lock);
        return AIRY_EINVAL;
    }
    return 0;
}

void log_async_stop(void)
{
    if (!g_async.mutex_ok)
        return;
    airy_mtx_lock(&g_async.lock);
    if (!g_async.running) {
        airy_mtx_unlock(&g_async.lock);
        return;
    }
    g_async.stop = true;
    g_async.paused = false;
    airy_cond_broadcast(&g_async.work);
    airy_cond_broadcast(&g_async.space);
    airy_mtx_unlock(&g_async.lock);

    airy_thread_join(g_async.thread, NULL);

    airy_mtx_lock(&g_async.lock);
    g_async.running = false;
    uint64_t dropped = g_async.dropped;
    airy_mtx_unlock(&g_async.lock);
    if (dropped > 0)
        async_warn(dropped);
}

static log_async_node_t *async_node_new(log_level_t level, const char *console_msg,
                                        size_t console_len, const char *file_msg, size_t file_len)
{
    log_async_node_t *node =
        (log_async_node_t *)AIRY_MALLOC(sizeof(log_async_node_t) + console_len + file_len);
    if (!node)
        return NULL;
    node->next = NULL;
    node->level = level;
    node->console_len = console_len;
    node->file_len = file_len;
    __builtin_memcpy(node->payload, console_msg, console_len);
    if (file_msg && file_len > 0)
        __builtin_memcpy(node->payload + console_len, file_msg, file_len);
    return node;
}

static void async_note_drop(void)
{
    airy_mtx_lock(&g_async.lock);
    g_async.dropped++;
    airy_mtx_unlock(&g_async.lock);
}

void log_async_cfg(log_config_t *manager)
{
    if (!manager || !manager->async_mode)
        return;
    if (log_async_start(manager->async_buffer_size) != 0)
        manager->async_mode = false;
}

static bool async_link(log_async_node_t *node, log_level_t level)
{
    airy_mtx_lock(&g_async.lock);
    while (g_async.running && !g_async.stop && g_async.count >= g_async.capacity) {
        if (level >= LOG_LEVEL_AUDIT) {
            airy_cond_wait(&g_async.space, &g_async.lock);
            continue;
        }
        g_async.dropped++;
        airy_mtx_unlock(&g_async.lock);
        AIRY_FREE(node);
        return true;
    }
    if (!g_async.running || g_async.stop) {
        airy_mtx_unlock(&g_async.lock);
        AIRY_FREE(node);
        return false;
    }
    if (g_async.tail)
        g_async.tail->next = node;
    else
        g_async.head = node;
    g_async.tail = node;
    g_async.count++;
    if (g_async.count == 1)
        airy_cond_broadcast(&g_async.work);
    airy_mtx_unlock(&g_async.lock);
    return true;
}

bool log_async_push(log_level_t level, const char *console_msg, size_t console_len,
                    const char *file_msg, size_t file_len)
{
    if (!console_msg || console_len == 0)
        return true;
    if (!g_async.mutex_ok)
        return false;

    log_async_node_t *node = async_node_new(level, console_msg, console_len, file_msg, file_len);
    if (!node) {
        if (level >= LOG_LEVEL_AUDIT)
            return false;
        async_note_drop();
        return true;
    }
    return async_link(node, level);
}

void log_async_flush(void)
{
    if (!g_async.mutex_ok)
        return;
    airy_mtx_lock(&g_async.lock);
    while (g_async.running && (g_async.count > 0 || g_async.busy))
        airy_cond_wait(&g_async.space, &g_async.lock);
    airy_mtx_unlock(&g_async.lock);
}

uint64_t log_async_drop(void)
{
    if (!g_async.mutex_ok)
        return 0;
    airy_mtx_lock(&g_async.lock);
    uint64_t dropped = g_async.dropped;
    airy_mtx_unlock(&g_async.lock);
    return dropped;
}

void log_async_pause(bool paused)
{
    if (!g_async.mutex_ok)
        return;
    airy_mtx_lock(&g_async.lock);
    g_async.paused = paused;
    if (!paused)
        airy_cond_broadcast(&g_async.work);
    airy_mtx_unlock(&g_async.lock);
}
