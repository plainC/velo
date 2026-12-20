/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file text_out.h
 * @brief The writers of velo's messages: a line ends where text says '\n',
 *        and these write that end as @ref velo_stdio_text_eol says.
 *
 * In a Windows process velo owns, stdout and stderr are binary
 * (@ref velo_stdio_binary_streams), so a message's '\n' is written "\r\n"; a
 * host that embeds velo keeps its own modes and gets '\n'. Elsewhere these are
 * the stdio calls they replace. Messages only: bytes that are data, generated
 * C, JSON or a protocol keep fwrite or the stdio calls (tools/check_text_eol.py
 * names the exceptions). A stream handed to these must be binary while
 * velo_stdio_text_crlf(): a text-mode one would add a second CR.
 */
#ifndef VELO_TEXT_OUT_H
#define VELO_TEXT_OUT_H

#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>

/** fprintf for a message. */
int velo_text_printf(FILE *out, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;

/** vfprintf for a message. */
int velo_text_vprintf(FILE *out, const char *fmt, va_list args)
#if defined(__GNUC__)
    __attribute__((format(printf, 2, 0)))
#endif
    ;

/** fputs for a message. */
int velo_text_puts(const char *text, FILE *out);

/** fwrite for a message: @p len bytes of @p text, NULs included, in ONE
 *  stdio call. EOF on failure. */
int velo_text_write(const char *text, size_t len, FILE *out);

/** fputc for a message. */
int velo_text_putc(int c, FILE *out);

#endif /* VELO_TEXT_OUT_H */
