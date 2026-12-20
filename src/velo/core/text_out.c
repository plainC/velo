/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/text_out.h"

#include <stdlib.h>
#include <string.h>

#include "velo/task_stdio.h"

/* Room for a usual message before a heap copy. */
#define TEXT_OUT_STACK 512

/* @p len bytes of @p text with each '\n' as "\r\n", in ONE fwrite: on
 * unbuffered stderr each call is one write(2), so a line stays whole when
 * another thread writes too. */
static int
text_write_crlf(FILE *out, const char *text, size_t len)
{
    size_t lines = 0;
    for (size_t i = 0; i < len; i++) {
        lines += text[i] == '\n';
    }
    if (lines == 0) {
        return fwrite(text, 1, len, out) == len ? (int)len : EOF;
    }
    char stk[TEXT_OUT_STACK];
    size_t need = len + lines;
    char *buf = need <= sizeof(stk) ? stk : malloc(need);
    if (buf == NULL) {
        return EOF;
    }
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        if (text[i] == '\n') {
            buf[n++] = '\r';
        }
        buf[n++] = text[i];
    }
    int wrote = fwrite(buf, 1, n, out) == n ? (int)len : EOF;
    if (buf != stk) {
        free(buf);
    }
    return wrote;
}

int
velo_text_vprintf(FILE *out, const char *fmt, va_list args)
{
    if (!velo_stdio_text_crlf()) {
        return vfprintf(out, fmt, args);
    }
    char stk[TEXT_OUT_STACK];
    va_list again;
    va_copy(again, args);
    int n = vsnprintf(stk, sizeof(stk), fmt, args);
    if (n < 0) {
        va_end(again);
        return n;
    }
    char *text = stk;
    if ((size_t)n >= sizeof(stk)) {
        text = malloc((size_t)n + 1);
        if (text == NULL) {
            va_end(again);
            return EOF;
        }
        (void)vsnprintf(text, (size_t)n + 1, fmt, again);
    }
    va_end(again);
    int wrote = text_write_crlf(out, text, (size_t)n);
    if (text != stk) {
        free(text);
    }
    return wrote;
}

int
velo_text_printf(FILE *out, const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    int n = velo_text_vprintf(out, fmt, args);
    va_end(args);
    return n;
}

int
velo_text_write(const char *text, size_t len, FILE *out)
{
    if (!velo_stdio_text_crlf()) {
        return fwrite(text, 1, len, out) == len ? (int)len : EOF;
    }
    return text_write_crlf(out, text, len);
}

int
velo_text_puts(const char *text, FILE *out)
{
    if (!velo_stdio_text_crlf()) {
        return fputs(text, out);
    }
    return text_write_crlf(out, text, strlen(text)) == EOF ? EOF : 0;
}

int
velo_text_putc(int c, FILE *out)
{
    if (c == '\n' && velo_stdio_text_crlf()) {
        return fputs("\r\n", out) == EOF ? EOF : c;
    }
    return fputc(c, out);
}
