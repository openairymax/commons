// SPDX-FileCopyrightText: 2025-2026 SPHARX Ltd.
// SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0

/**
 * @file yaml_minimal_lexer.c
 * @brief YAML 1.1 parser - lexing.
 *
 * Implements the YAML lexical layer: char stream cursor, whitespace/
 * indentation skipping, quoted/plain/tag/anchor scanning and error
 * recording, single responsibility.
 */

#include "yaml_minimal.h"

#include "yaml_minimal_internal.h"

#include "airy_memory.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "error.h"

void *yaml_safe_realloc(void *ptr, size_t size)
{
    void *tmp = AIRY_REALLOC(ptr, size);
    if (!tmp) {
        AIRY_FREE(ptr);
    }
    return tmp;
}

struct yaml_mapping_entry *yaml_mapping_grow(struct yaml_mapping_entry *entries, size_t used,
                                             size_t new_capacity)
{
    struct yaml_mapping_entry *grown = (struct yaml_mapping_entry *)yaml_safe_realloc(
        entries, new_capacity * sizeof(struct yaml_mapping_entry));
    if (!grown)
        return NULL;

    /* AIRY_REALLOC() leaves the new tail untouched, but both yaml_size()
     * and free_node() walk a mapping until its first NULL key: without
     * clearing, the freshly exposed slots keep whatever the previous
     * owner left there and the mapping looks longer than it is, which
     * makes free_node() release those stale pointers.  Callers must keep
     * new_capacity above the used count, so at least one cleared slot
     * always terminates the walk. */
    AIRY_MEMSET(&grown[used], 0, (new_capacity - used) * sizeof(struct yaml_mapping_entry));
    return grown;
}

/* Make room for one more byte plus the trailing NUL.  yaml_safe_realloc()
 * releases the old block when it fails, so a false result leaves no live
 * allocation behind and the caller simply propagates the failure. */
static bool buf_reserve(char **buf, size_t *cap, size_t len)
{
    if (len + 2 < *cap)
        return true;
    size_t next = *cap * 2;
    char *grown = (char *)yaml_safe_realloc(*buf, next);
    if (!grown)
        return false;
    *buf = grown;
    *cap = next;
    return true;
}

/* Tags and anchors share one character class: everything up to the first
 * separator.  Only the leading sigil differs, and the caller consumes it
 * before handing control here. */
static char *name_scan(struct parse_ctx *ctx)
{
    size_t cap = 64;
    size_t len = 0;
    char *buf = (char *)AIRY_MALLOC(cap);
    if (!buf)
        return NULL;
    while (!at_end(ctx)) {
        char c = peek(ctx);
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ':')
            break;
        advance(ctx);
        if (!buf_reserve(&buf, &cap, len))
            return NULL;
        buf[len++] = c;
    }
    buf[len] = '\0';
    return buf;
}

char *parse_tag(struct parse_ctx *ctx)
{
    if (peek(ctx) != '!')
        return NULL;
    advance(ctx);
    if (peek(ctx) == '!')
        advance(ctx);
    return name_scan(ctx);
}

char *parse_anchor_name(struct parse_ctx *ctx)
{
    return name_scan(ctx);
}

void set_error(struct parse_ctx *ctx, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    AIRY_FREE(ctx->doc->error_msg);
    ctx->doc->error_msg = AIRY_STRDUP(buf);
}

char peek(struct parse_ctx *ctx)
{
    if (ctx->pos >= ctx->len)
        return '\0';
    return ctx->src[ctx->pos];
}

char advance(struct parse_ctx *ctx)
{
    if (ctx->pos >= ctx->len)
        return '\0';
    char c = ctx->src[ctx->pos++];
    if (c == '\n') {
        ctx->line++;
        ctx->line_pos = 0;
    } else {
        ctx->line_pos++;
    }
    return c;
}

bool at_end(struct parse_ctx *ctx)
{
    return ctx->pos >= ctx->len;
}

void skip_ws(struct parse_ctx *ctx)
{
    while (!at_end(ctx)) {
        char c = peek(ctx);
        if (c == ' ' || c == '\t')
            advance(ctx);
        else
            break;
    }
}

void skip_ws_and_nl(struct parse_ctx *ctx)
{
    while (!at_end(ctx)) {
        char c = peek(ctx);
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            advance(ctx);
        else
            break;
    }
}

/* Skip inter-line whitespace plus whole-line comments.  A comment starts
 * with '#' in the first non-blank column and runs to end of line; it must
 * not be consumed as part of a scalar. */
void skip_ws_nl_comments(struct parse_ctx *ctx)
{
    for (;;) {
        skip_ws_and_nl(ctx);
        if (at_end(ctx) || peek(ctx) != '#')
            break;
        while (!at_end(ctx) && peek(ctx) != '\n' && peek(ctx) != '\r')
            advance(ctx);
    }
}

int count_indent(struct parse_ctx *ctx)
{
    int indent = 0;
    while (!at_end(ctx)) {
        char c = peek(ctx);
        if (c == ' ') {
            indent++;
            advance(ctx);
        } else if (c == '\t') {
            set_error(ctx, "line %d: YAML forbids tabs for indentation", ctx->line);
            advance(ctx);
            indent += 2;
        } else
            break;
    }
    return indent;
}

/* Return the indentation of the line containing the current cursor without
 * moving it.  Callers that skip inter-line whitespace land on the first
 * non-blank character, so scanning back to the line start yields the true
 * line indentation even when the leading blanks were already consumed. */
int line_indent(struct parse_ctx *ctx)
{
    size_t p = ctx->pos;
    while (p > 0 && ctx->src[p - 1] != '\n' && ctx->src[p - 1] != '\r')
        p--;
    int indent = 0;
    while (p < ctx->pos && ctx->src[p] == ' ') {
        indent++;
        p++;
    }
    return indent;
}

bool is_plain_scalar_char(char c)
{
    static const char k_chars[] = "{}[],&*#|>\"'%@`\n\r";
    return !(c != '\0' && memchr(k_chars, c, sizeof(k_chars) - 1) != NULL) &&
           !isspace((unsigned char)c);
}

char *parse_quoted_string(struct parse_ctx *ctx, char quote)
{
    advance(ctx);
    size_t cap = 128;
    size_t len = 0;
    char *buf = (char *)AIRY_MALLOC(cap);
    if (!buf)
        return NULL;

    while (!at_end(ctx)) {
        char c = advance(ctx);
        if (c == quote && (len == 0 || buf[len - 1] != '\\'))
            break;
        if (c == '\\' && !at_end(ctx)) {
            char next = advance(ctx);
            switch (next) {
            case 'n':
                c = '\n';
                break;
            case 't':
                c = '\t';
                break;
            case 'r':
                c = '\r';
                break;
            case '\\':
                c = '\\';
                break;
            case '\'':
                c = '\'';
                break;
            case '"':
                c = '"';
                break;
            default: /* keep both */
                break;
            }
        }
        if (!buf_reserve(&buf, &cap, len))
            return NULL;
        buf[len++] = c;
    }
    buf[len] = '\0';
    return buf;
}

static bool plain_colon_break(const struct parse_ctx *ctx, char c)
{
    if (c != ':')
        return false;
    if (ctx->pos + 1 >= ctx->len)
        return true;
    char next = ctx->src[ctx->pos + 1];
    return next == ' ' || next == '\t' || next == '\n' || next == '\r';
}

char *parse_plain_scalar(struct parse_ctx *ctx, int end_indent)
{
    size_t cap = 256;
    size_t len = 0;
    char *buf = (char *)AIRY_MALLOC(cap);
    if (!buf)
        return NULL;

    while (!at_end(ctx)) {
        char c = peek(ctx);

        /* ':' separates a key from its value only when followed by
         * whitespace or the end of the input; anywhere else it is an
         * ordinary scalar character, so plain scalars such as URLs
         * ("https://host:port/path") survive intact. */
        if (plain_colon_break(ctx, c))
            break;
        if (c == '#' && len > 0 && buf[len - 1] == ' ')
            break;
        if (c == '\n' || c == '\r')
            break;
        /* YAML 的纯量允许内部含空格（如 name: 禁止 shell 逃逸型执行）。
         * 空格只有在后接 '#'（行内注释，上一分支已处理）或处于末尾时才有
         * 结构含义，故此处按普通字符累积，末尾统一裁剪。 */
        if (c == ' ' || c == '\t') {
            advance(ctx);
            if (!buf_reserve(&buf, &cap, len))
                return NULL;
            buf[len++] = c;
            continue;
        }
        if (!is_plain_scalar_char(c))
            break;

        advance(ctx);
        if (!buf_reserve(&buf, &cap, len))
            return NULL;
        buf[len++] = c;
    }

    while (len > 0 && (buf[len - 1] == ' ' || buf[len - 1] == '\t'))
        len--;
    buf[len] = '\0';

    if (len == 0) {
        AIRY_FREE(buf);
        return AIRY_STRDUP("");
    }
    return buf;
}
