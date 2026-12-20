/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The emitter's half of the helper GC (velo/lang/section_gc.h): capture a
 * library or module unit, record the spans its helper emitters mark, and run
 * velo_lang_section_gc over the finished text. The spans are byte offsets
 * kept beside the stream, so nothing in-band ever reaches the output. */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/lang/codegen_internal.h"
#include "velo/lang/section_gc.h"
#if defined(_WIN32)
#include "velo/lang/scratch_file.h"
#endif

struct cg_gc {
    FILE *saved_out; /* the caller's stream, restored at close */
    FILE *cap;       /* the capture cg->out writes into */
#if !defined(_WIN32)
    char *mem; /* open_memstream's buffer */
    size_t memlen;
#endif
    velo_lang_gc_span_t *spans;
    size_t nspans;
    size_t cap_spans;
    long open_at; /* the outermost open span's start */
    int depth;
    bool oom;
};

/* @ref cg_gc_open (codegen_internal.h). */
bool
cg_gc_open(cg_t *cg)
{
    struct cg_gc *gc = calloc(1, sizeof *gc);
    if (gc == NULL) {
        return false;
    }
#if !defined(_WIN32)
    gc->cap = open_memstream(&gc->mem, &gc->memlen);
#else
    /* No memory stream here: a scratch file holds the unit until the GC. */
    gc->cap = velo_lang_scratch_file();
#endif
    if (gc->cap == NULL) {
        free(gc);
        return false;
    }
    gc->saved_out = cg->out;
    cg->out = gc->cap;
    cg->gc = gc;
    return true;
}

/* The captured text, as one heap buffer the caller frees; closes the
 * capture. */
static char *
gc_take_text(struct cg_gc *gc, size_t *len)
{
#if !defined(_WIN32)
    if (fclose(gc->cap) != 0) {
        gc->cap = NULL;
        return NULL;
    }
    gc->cap = NULL;
    *len = gc->memlen;
    char *text = gc->mem;
    gc->mem = NULL;
    return text;
#else
    FILE *f = gc->cap;
    gc->cap = NULL;
    long n = -1;
    if (fflush(f) == 0 && fseek(f, 0, SEEK_END) == 0) {
        n = ftell(f);
    }
    char *text = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (text != NULL) {
        if (fseek(f, 0, SEEK_SET) != 0 ||
            fread(text, 1, (size_t)n, f) != (size_t)n) {
            free(text);
            text = NULL;
        }
    }
    fclose(f);
    *len = text != NULL ? (size_t)n : 0;
    return text;
#endif
}

/* @ref cg_gc_close (codegen_internal.h). */
bool
cg_gc_close(cg_t *cg, FILE *out, bool write)
{
    struct cg_gc *gc = cg->gc;
    if (gc == NULL) {
        return true;
    }
    cg->out = gc->saved_out;
    cg->gc = NULL;
    size_t len = 0;
    char *text = gc_take_text(gc, &len);
    bool ok = text != NULL && !gc->oom;
    if (ok && write) {
        ok = velo_lang_section_gc(out, text, len, gc->spans, gc->nspans);
    }
    free(text);
#if !defined(_WIN32)
    free(gc->mem);
#endif
    free(gc->spans);
    free(gc);
    return ok;
}

/* The capture's write position, or -1 when cg->out is not the capture (the
 * header is being written) or the position is unknown. */
static long
gc_pos(const cg_t *cg)
{
    if (cg->gc == NULL || cg->out != cg->gc->cap) {
        return -1;
    }
    return ftell(cg->out);
}

/* @ref cg_gc_begin (codegen_internal.h). */
void
cg_gc_begin(cg_t *cg)
{
    struct cg_gc *gc = cg->gc;
    if (gc == NULL) {
        return;
    }
    if (gc->depth++ == 0) {
        gc->open_at = gc_pos(cg);
    }
}

/* @ref cg_gc_end (codegen_internal.h). */
void
cg_gc_end(cg_t *cg)
{
    struct cg_gc *gc = cg->gc;
    if (gc == NULL || gc->depth == 0) {
        return;
    }
    gc->depth--;
    if (gc->depth > 0) {
        return;
    }
    long end = gc_pos(cg);
    if (gc->open_at < 0 || end < gc->open_at) {
        return; /* not a span of the capture: left as roots */
    }
    if (gc->nspans == gc->cap_spans) {
        size_t cap = gc->cap_spans == 0 ? 32 : gc->cap_spans * 2;
        velo_lang_gc_span_t *s = realloc(gc->spans, cap * sizeof *s);
        if (s == NULL) {
            gc->oom = true;
            return;
        }
        gc->spans = s;
        gc->cap_spans = cap;
    }
    gc->spans[gc->nspans++] =
        (velo_lang_gc_span_t){(size_t)gc->open_at, (size_t)end};
}

static void
cx_emit_gc_begin(cg_t *cg, const cx_node_t *self)
{
    (void)self;
    cg_gc_begin(cg);
}

static void
cx_emit_gc_end(cg_t *cg, const cx_node_t *self)
{
    (void)self;
    cg_gc_end(cg);
}

/* @ref cx_gc_begin (codegen_internal.h). */
cx_node_t *
cx_gc_begin(cg_t *cg)
{
    return cx_delegate(cg, cx_emit_gc_begin, 0, NULL);
}

/* @ref cx_gc_end (codegen_internal.h). */
cx_node_t *
cx_gc_end(cg_t *cg)
{
    return cx_delegate(cg, cx_emit_gc_end, 0, NULL);
}
