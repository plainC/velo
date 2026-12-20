/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/print_stream.h"

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "velo/exit_restore.h"
#include "velo/lang/file.h" /* velo_lang_file_wait_writable */

/* A compiled unit, not a static inline: the installer (apps layer) and the
 * reader (a generated module's own TU) must reach one seam, and a velo module
 * may be a dlopen'd plugin whose `velo_*` resolve from the host. */

FILE *
velo_lang_print_stream(void)
{
    velo_stdio_stream_t *s = velo_stdio_get(VELO_STDIO_OUT);
    FILE *file = s != NULL ? velo_stdio_stream_file(s) : NULL;
    return file != NULL ? file : stdout;
}

FILE *
velo_lang_set_print_stream(FILE *stream)
{
    velo_stdio_stream_t *cur = velo_stdio_get(VELO_STDIO_OUT);
    FILE *prev = cur != NULL ? velo_stdio_stream_file(cur) : NULL;
    velo_stdio_stream_t *s = stream != NULL && stream != stdout
                                 ? velo_stdio_stream_of_file(stream)
                                 : NULL;
    if ((stream != NULL && stream != stdout && s == NULL) ||
        !velo_stdio_set(VELO_STDIO_OUT, s)) {
        abort(); /* a capture that silently went to stdout loses the output */
    }
    velo_stdio_stream_release(s);
    return prev;
}

const char *
velo_lang_print_text(const char *bytes, size_t len, char *scratch, size_t cap,
                     char **owned, size_t *out_len)
{
    *owned = NULL;
    *out_len = len;
    if (!velo_stdio_text_crlf()) {
        return bytes;
    }
    size_t lines = 0;
    for (size_t i = 0; i < len; i++) {
        lines += bytes[i] == '\n';
    }
    if (lines == 0) {
        return bytes;
    }
    char *text = len + lines <= cap ? scratch : malloc(len + lines);
    if (text == NULL) {
        return NULL;
    }
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        if (bytes[i] == '\n') {
            text[n++] = '\r';
        }
        text[n++] = bytes[i];
    }
    *owned = text != scratch ? text : NULL;
    *out_len = n;
    return text;
}

static velo_stdio_step_t print_put_text(const char *bytes, size_t len);

velo_stdio_step_t
velo_lang_print_put_park(const char *bytes, size_t len)
{
    char scratch[VELO_LANG_PRINT_TEXT_SCRATCH];
    char *owned;
    size_t n;
    const char *text =
        velo_lang_print_text(bytes, len, scratch, sizeof(scratch), &owned, &n);
    if (text == NULL) {
        return VELO_STDIO_ERROR;
    }
    velo_stdio_step_t step = print_put_text(text, n);
    free(owned);
    return step;
}

static velo_stdio_step_t
print_put_text(const char *bytes, size_t len)
{
    velo_stdio_stream_t *s = velo_stdio_get(VELO_STDIO_OUT);
    if (s != NULL && velo_stdio_stream_fd(s) >= 0) {
        return velo_stdio_write(s, bytes, len);
    }
    velo_stdio_write_begin();
    FILE *file = s != NULL ? velo_stdio_stream_file(s) : stdout;
    /* Only a process that ignores SIGPIPE gets here with EPIPE. */
    if (fwrite(bytes, 1, len, file) < len && velo_stdio_write_broke(errno)) {
        return VELO_STDIO_BROKEN;
    }
    return VELO_STDIO_DONE;
}

velo_stdio_step_t
velo_lang_print_put(const char *bytes, size_t len)
{
    velo_stdio_step_t step = velo_lang_print_put_park(bytes, len);
    while (step == VELO_STDIO_WOULDBLOCK) {
        if (!velo_lang_file_wait_writable(velo_stdio_pending_fd())) {
            velo_stdio_pending_clear();
            return VELO_STDIO_ERROR;
        }
        step = velo_stdio_drain();
    }
    return step;
}

velo_stdio_step_t
velo_lang_print_put_nopark(const char *bytes, size_t len)
{
    velo_stdio_step_t step = velo_lang_print_put_park(bytes, len);
    if (step == VELO_STDIO_DONE) {
        return step;
    }
    velo_stdio_pending_clear();
    return velo_task_running_cancelled() ? VELO_STDIO_DONE : step;
}

velo_stdio_step_t
velo_lang_print_flush(struct velo_lang_file *f)
{
    FILE *stream = NULL;
    if (f != NULL) {
        stream = f->closed ? NULL : f->stream;
    } else {
        velo_stdio_stream_t *s = velo_stdio_get(VELO_STDIO_OUT);
        if (s == NULL) {
            stream = stdout;
        } else if (velo_stdio_stream_fd(s) < 0) {
            stream = velo_stdio_stream_file(s);
        }
    }
    if (stream == NULL) {
        return VELO_STDIO_DONE;
    }
    velo_stdio_write_begin();
    if (fflush(stream) == 0) {
        return VELO_STDIO_DONE;
    }
    bool broke = velo_stdio_write_broke(errno);
    return broke && (f == NULL || f->pipe) ? VELO_STDIO_BROKEN
                                           : VELO_STDIO_ERROR;
}

void
velo_lang_print_broken_exit(void)
{
    velo_exit_restore_run();
    _Exit(VELO_EXIT_BROKEN_PIPE);
}

void
velo_lang_print_line_lock(void)
{
#if defined(_WIN32)
    _lock_file(velo_lang_print_stream());
#else
    flockfile(velo_lang_print_stream());
#endif
}

void
velo_lang_print_line_unlock(void)
{
#if defined(_WIN32)
    _unlock_file(velo_lang_print_stream());
#else
    funlockfile(velo_lang_print_stream());
#endif
}
