// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/*
 * @file platform_process_win.c
 * @brief Windows CreateProcess 命令行转义（CRT argv 解析规则）。
 *
 * 与 platform_process.c 分离是文件行数门禁（G24 ≤800 行）要求：转义
 * 逻辑含引号/反斜杠状态机，留在进程管理主干会把该文件推过上限。
 */

#include "platform_internal.h"

#if AIRY_PLATFORM_WINDOWS

/* 按 CRT 解析规则追加一个参数：空串、含空白或引号时整体加引号；引号前
 * 的反斜杠加倍，闭引号前的尾部反斜杠也加倍，否则参数会被拆开或尾部
 * 反斜杠吞掉闭引号。缓冲不足时截断并保持 NUL 结尾。 */
static size_t win_quote_arg(char *dst, size_t cap, size_t off, const char *arg)
{
    int need_quote = (arg[0] == '\0');
    for (const char *p = arg; *p; p++) {
        if (*p == ' ' || *p == '\t' || *p == '"') {
            need_quote = 1;
            break;
        }
    }
    if (off + 1 >= cap)
        return off;
    if (need_quote)
        dst[off++] = '"';

    size_t bs = 0;
    for (const char *p = arg; *p; p++) {
        if (*p == '\\') {
            bs++;
            continue;
        }
        size_t run = (*p == '"') ? bs * 2 + 1 : bs;
        for (size_t i = 0; i < run && off + 1 < cap; i++)
            dst[off++] = '\\';
        if (off + 1 < cap)
            dst[off++] = *p;
        bs = 0;
    }
    size_t tail = need_quote ? bs * 2 : bs;
    for (size_t i = 0; i < tail && off + 1 < cap; i++)
        dst[off++] = '\\';
    if (need_quote && off + 1 < cap)
        dst[off++] = '"';
    dst[off] = '\0';
    return off;
}

void airy_win_build_cmdline(const char *executable, char *const argv[], char *cmdline, size_t cap)
{
    if (cap == 0)
        return;
    cmdline[0] = '\0';
    size_t off = win_quote_arg(cmdline, cap, 0, executable);
    for (int i = 1; argv && argv[i]; i++) {
        if (off + 1 < cap)
            cmdline[off++] = ' ';
        off = win_quote_arg(cmdline, cap, off, argv[i]);
    }
}

#endif /* AIRY_PLATFORM_WINDOWS */
