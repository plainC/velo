/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lisp.c
 * @brief Value layer for the Velo Lisp: heap arena, interning, reader, printer.
 *
 * See docs/lisp/README.md for the design. This file has no task coupling; the
 * cooperative evaluator is a separate, later layer.
 */

#include "velo/formats/lisp.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========================================================================== */
/* HEAP: MARK-SWEEP GC + SYMBOL INTERNING                                     */
/* ========================================================================== */

/** Smallest live-object count below which @ref lisp_gc_maybe_collect is a
 * no-op, and the floor for the post-collection growth threshold. */
#define LISP_GC_MIN_THRESHOLD 1024

/** Reader nesting limit: the depth of the reader's explicit frame stack, beyond
 * which input is rejected with LISP_ERR_DEPTH (no C-stack recursion). */
#define LISP_READ_MAX_DEPTH 200

/** Printer nesting limit; deeper structure is elided as "...". Evaluator-built
 * values (via cons/list) are not bound by the reader limit, so the printer
 * guards its own car-recursion against a C-stack smash. */
#define LISP_PRINT_MAX_DEPTH 200

/*
 * Per-object GC header, placed immediately before each collectable allocation's
 * payload (the tagged pointer still points at the payload, so value accessors
 * are unchanged). The intrusive next pointer carries the mark bit in its low
 * bit — allocations are >= 8-byte aligned, so it is free.
 */
struct lisp_gc_object {
    uintptr_t next_marked;
};

#define LISP_GC_MARK_BIT ((uintptr_t)1)

/* Phases of an in-progress incremental collection (heap->gc_phase). */
typedef enum {
    LISP_GC_IDLE = 0,
    LISP_GC_MARK,
    LISP_GC_SWEEP,
} lisp_gc_phase_t;

static lisp_gc_object_t *
gc_next(lisp_gc_object_t *obj)
{
    return (lisp_gc_object_t *)(obj->next_marked & ~LISP_GC_MARK_BIT);
}

static bool
gc_is_marked(const lisp_gc_object_t *obj)
{
    return (obj->next_marked & LISP_GC_MARK_BIT) != 0;
}

/* Recover the GC header sitting just before a collectable value's payload. */
static lisp_gc_object_t *
gc_header_of(lisp_value_t v)
{
    char *payload = LISP_UNTAG(char, v);
    return (lisp_gc_object_t *)(payload - sizeof(lisp_gc_object_t));
}

/* Free an intrusive object chain (each node's next reached via gc_next). */
static void
gc_free_chain(lisp_gc_object_t *obj)
{
    while (obj != NULL) {
        lisp_gc_object_t *next = gc_next(obj);
        free(obj);
        obj = next;
    }
}

void
lisp_heap_init(lisp_heap_t *heap)
{
    if (heap == NULL) {
        return;
    }
    heap->objects = NULL;
    heap->symbols = NULL;
    heap->object_count = 0;
    heap->gc_threshold = LISP_GC_MIN_THRESHOLD;
    heap->oom = false;
    heap->gc_phase = LISP_GC_IDLE;
    heap->gc_mark_stack = NULL;
    heap->gc_mark_len = 0;
    heap->gc_mark_cap = 0;
    heap->gc_mark_failed = false;
    heap->gc_sweep_cur = NULL;
    heap->gc_survivors = NULL;
    heap->gc_live = 0;
}

void
lisp_heap_destroy(lisp_heap_t *heap)
{
    if (heap == NULL) {
        return;
    }
    /* If a collection was interrupted mid-sweep, the live objects are split
     * between the survivors built so far and the un-swept remainder; heap->
     * objects is a stale head whose chain is partly rewired, so free the two
     * partial lists instead. (In normal use the heap is idle here.) */
    free((void *)heap->gc_mark_stack);
    heap->gc_mark_stack = NULL;
    if (heap->gc_phase == LISP_GC_SWEEP) {
        gc_free_chain(heap->gc_survivors);
        gc_free_chain(heap->gc_sweep_cur);
    } else {
        gc_free_chain(heap->objects);
    }
    lisp_symbol_t *sym = heap->symbols;
    while (sym != NULL) {
        lisp_symbol_t *next = sym->next;
        free(sym);
        sym = next;
    }
    heap->objects = NULL;
    heap->symbols = NULL;
    heap->object_count = 0;
    heap->oom = false;
}

/*
 * Allocate a collectable object: one malloc carrying a GC header plus @p size
 * payload bytes, threaded onto the heap's object list. Returns the payload (the
 * value pointer), or NULL with heap->oom latched on failure.
 */
static void *
lisp_heap_alloc(lisp_heap_t *heap, size_t size)
{
    /* No allocation during a collection: a new node would be unmarked (swept)
     * or lost when the sweep republishes heap->objects. The single-owner heap's
     * owner steps the GC rather than allocating while one is in flight. */
    assert(heap->gc_phase == LISP_GC_IDLE);
    lisp_gc_object_t *obj = malloc(sizeof(lisp_gc_object_t) + size);
    if (obj == NULL) {
        heap->oom = true;
        return NULL;
    }
    obj->next_marked = (uintptr_t)heap->objects; /* mark bit clear */
    heap->objects = obj;
    heap->object_count++;
    return (char *)obj + sizeof(lisp_gc_object_t);
}

lisp_value_t
lisp_cons(lisp_heap_t *heap, lisp_value_t car, lisp_value_t cdr)
{
    lisp_cons_t *cell = lisp_heap_alloc(heap, sizeof(*cell));
    if (cell == NULL) {
        return LISP_NIL;
    }
    cell->car = car;
    cell->cdr = cdr;
    return LISP_TAG_PTR(cell, LISP_TAG_CONS);
}

lisp_value_t
lisp_intern(lisp_heap_t *heap, const char *name, size_t len)
{
    for (lisp_symbol_t *sym = heap->symbols; sym != NULL; sym = sym->next) {
        if (sym->len == len && memcmp(sym->name, name, len) == 0) {
            return LISP_TAG_PTR(sym, LISP_TAG_SYMBOL);
        }
    }

    /* Symbols are permanent (identity-significant) and never collected, so they
     * are malloc'd directly onto their own chain, without a GC header. */
    lisp_symbol_t *sym = malloc(sizeof(*sym) + len + 1);
    if (sym == NULL) {
        heap->oom = true;
        return LISP_NIL;
    }
    sym->len = len;
    memcpy(sym->name, name, len);
    sym->name[len] = '\0';
    sym->next = heap->symbols;
    heap->symbols = sym;
    return LISP_TAG_PTR(sym, LISP_TAG_SYMBOL);
}

lisp_value_t
lisp_string(lisp_heap_t *heap, const char *chars, size_t len)
{
    lisp_string_t *str = lisp_heap_alloc(heap, sizeof(*str) + len + 1);
    if (str == NULL) {
        return LISP_NIL;
    }
    str->obj.type = LISP_OBJ_STRING;
    str->obj.n_refs = 0; /* bytes only, no GC references */
    str->len = len;
    memcpy(str->data, chars, len);
    str->data[len] = '\0';
    return LISP_TAG_PTR(str, LISP_TAG_OBJECT);
}

lisp_value_t
lisp_alloc_object(lisp_heap_t *heap, size_t size, lisp_obj_type_t type,
                  uint32_t n_refs)
{
    lisp_obj_header_t *obj = lisp_heap_alloc(heap, size);
    if (obj == NULL) {
        return LISP_NIL;
    }
    obj->type = type;
    obj->n_refs = n_refs;
    return LISP_TAG_PTR(obj, LISP_TAG_OBJECT);
}

/* ========================================================================== */
/* GARBAGE COLLECTOR (mark-sweep)                                             */
/* ========================================================================== */

/* True for values that live as collectable objects (have a GC header). Symbols
 * are permanent; fixnums and immediates are not pointers. */
static bool
gc_is_collectable(lisp_value_t v)
{
    lisp_tag_t tag = LISP_TAGOF(v);
    return tag == LISP_TAG_CONS || tag == LISP_TAG_OBJECT;
}

/* Mark @p v reachable and queue it for tracing if it was newly marked. The
 * worklist is heap-resident so a collection can be paused and resumed. */
static void
gc_mark(lisp_heap_t *heap, lisp_value_t v)
{
    if (!gc_is_collectable(v)) {
        return;
    }
    lisp_gc_object_t *obj = gc_header_of(v);
    if (gc_is_marked(obj)) {
        return;
    }
    obj->next_marked |= LISP_GC_MARK_BIT;

    if (heap->gc_mark_len == heap->gc_mark_cap) {
        size_t cap = heap->gc_mark_cap != 0 ? heap->gc_mark_cap * 2 : 64;
        /* lisp_value_t is void*, so the stack is void**; cast through void*. */
        lisp_value_t *items = (lisp_value_t *)realloc(
            (void *)heap->gc_mark_stack, cap * sizeof(*items));
        if (items == NULL) {
            heap->gc_mark_failed = true;
            return;
        }
        heap->gc_mark_stack = items;
        heap->gc_mark_cap = cap;
    }
    heap->gc_mark_stack[heap->gc_mark_len++] = v;
}

/* Trace a value's outgoing references onto the worklist. */
static void
gc_trace(lisp_heap_t *heap, lisp_value_t v)
{
    if (LISP_TAGOF(v) == LISP_TAG_CONS) {
        gc_mark(heap, lisp_car(v));
        gc_mark(heap, lisp_cdr(v));
        return;
    }
    /* Boxed object: trace its self-described leading reference fields. */
    lisp_obj_header_t *obj = LISP_UNTAG(lisp_obj_header_t, v);
    lisp_value_t *refs = (lisp_value_t *)(obj + 1);
    for (uint32_t i = 0; i < obj->n_refs; i++) {
        gc_mark(heap, refs[i]);
    }
}

/* Clear the mark bit on every object (to undo a partial, aborted mark). */
static void
gc_clear_all_marks(lisp_heap_t *heap)
{
    for (lisp_gc_object_t *obj = heap->objects; obj != NULL;
         obj = gc_next(obj)) {
        obj->next_marked &= ~LISP_GC_MARK_BIT;
    }
}

/* Drop the mark worklist buffer and reset its bookkeeping. */
static void
gc_free_mark_stack(lisp_heap_t *heap)
{
    free((void *)heap->gc_mark_stack);
    heap->gc_mark_stack = NULL;
    heap->gc_mark_len = 0;
    heap->gc_mark_cap = 0;
}

/* Re-arm: collect again only after the live set roughly doubles, never below
 * the floor. */
static void
gc_rearm_threshold(lisp_heap_t *heap)
{
    size_t doubled = heap->object_count * 2;
    heap->gc_threshold =
        doubled > LISP_GC_MIN_THRESHOLD ? doubled : LISP_GC_MIN_THRESHOLD;
}

void
lisp_gc_start(lisp_heap_t *heap, const lisp_value_t *roots, size_t n_roots)
{
    if (heap == NULL) {
        return;
    }
    assert(heap->gc_phase == LISP_GC_IDLE); /* one collection per heap */
    heap->gc_mark_len = 0;
    heap->gc_mark_failed = false;
    heap->gc_survivors = NULL;
    heap->gc_sweep_cur = NULL;
    heap->gc_live = 0;
    for (size_t i = 0; i < n_roots; i++) {
        gc_mark(heap, roots[i]);
    }
    heap->gc_phase = LISP_GC_MARK;
}

bool
lisp_gc_step(lisp_heap_t *heap, size_t budget)
{
    if (heap == NULL || heap->gc_phase == LISP_GC_IDLE) {
        return true;
    }
    size_t work = budget;

    if (heap->gc_phase == LISP_GC_MARK) {
        while (work > 0 && heap->gc_mark_len > 0 && !heap->gc_mark_failed) {
            gc_trace(heap, heap->gc_mark_stack[--heap->gc_mark_len]);
            work--;
        }
        if (heap->gc_mark_failed) {
            /* OOM mid-mark: abort conservatively, retaining everything. */
            gc_clear_all_marks(heap);
            gc_free_mark_stack(heap);
            heap->gc_phase = LISP_GC_IDLE;
            gc_rearm_threshold(heap);
            return true;
        }
        if (heap->gc_mark_len > 0) {
            return false; /* more to mark; budget spent */
        }
        /* Marking complete: begin sweeping the original object list. */
        gc_free_mark_stack(heap);
        heap->gc_sweep_cur = heap->objects;
        heap->gc_survivors = NULL;
        heap->gc_live = 0;
        heap->gc_phase = LISP_GC_SWEEP;
    }

    /* Sweep: rebuild the object list from the marked survivors, freeing the
     * rest and clearing marks for the next cycle. The cursor advances over the
     * original list (the next pointer is captured before any rewrite), so it is
     * safe across yields — a single-owner heap is not mutated while collecting.
     */
    while (work > 0 && heap->gc_sweep_cur != NULL) {
        lisp_gc_object_t *obj = heap->gc_sweep_cur;
        lisp_gc_object_t *next = gc_next(obj);
        if (gc_is_marked(obj)) {
            obj->next_marked =
                (uintptr_t)heap->gc_survivors; /* keep; cleared */
            heap->gc_survivors = obj;
            heap->gc_live++;
        } else {
            free(obj);
        }
        heap->gc_sweep_cur = next;
        work--;
    }
    if (heap->gc_sweep_cur != NULL) {
        return false; /* more to sweep; budget spent */
    }

    /* Sweep complete: publish survivors and re-arm the growth threshold. */
    heap->objects = heap->gc_survivors;
    heap->object_count = heap->gc_live;
    heap->gc_survivors = NULL;
    heap->gc_phase = LISP_GC_IDLE;
    gc_rearm_threshold(heap);
    return true;
}

void
lisp_gc_collect(lisp_heap_t *heap, const lisp_value_t *roots, size_t n_roots)
{
    if (heap == NULL) {
        return;
    }
    /* Synchronous drive: an unbounded step finishes the whole collection. */
    lisp_gc_start(heap, roots, n_roots);
    while (!lisp_gc_step(heap, SIZE_MAX)) {
        /* drive to completion */
    }
}

bool
lisp_gc_collect_needed(const lisp_heap_t *heap)
{
    return heap != NULL && heap->gc_phase == LISP_GC_IDLE &&
           heap->object_count > heap->gc_threshold;
}

bool
lisp_gc_maybe_collect(lisp_heap_t *heap, const lisp_value_t *roots,
                      size_t n_roots)
{
    if (!lisp_gc_collect_needed(heap)) {
        return false;
    }
    lisp_gc_collect(heap, roots, n_roots);
    return true;
}

size_t
lisp_heap_object_count(const lisp_heap_t *heap)
{
    return heap != NULL ? heap->object_count : 0;
}

const char *
lisp_symbol_name(lisp_value_t v)
{
    if (!lisp_is_symbol(v)) {
        return NULL;
    }
    return LISP_UNTAG(lisp_symbol_t, v)->name;
}

const char *
lisp_string_data(lisp_value_t v)
{
    if (!lisp_is_string(v)) {
        return NULL;
    }
    return LISP_UNTAG(lisp_string_t, v)->data;
}

size_t
lisp_string_len(lisp_value_t v)
{
    if (!lisp_is_string(v)) {
        return 0;
    }
    return LISP_UNTAG(lisp_string_t, v)->len;
}

/* ========================================================================== */
/* READER                                                                     */
/* ========================================================================== */

/** True if @p c terminates an atom or string token. */
static bool
lisp_is_delim(char c)
{
    return c == '\0' || c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
           c == '(' || c == ')' || c == ';' || c == '"' || c == '\'';
}

/*
 * Advances *pos past whitespace and `;` line comments within buf[0, len). When
 * a comment runs to the end of the buffer with no newline and more input may
 * still arrive (!finished), it stops at the `;` and reports LISP_INCOMPLETE so
 * the unfinished comment is reconsidered once more bytes are fed; otherwise it
 * returns LISP_OK with *pos at the next token (or at len).
 */
static lisp_status_t
reader_skip_ws(const char *buf, size_t len, size_t *pos, bool finished)
{
    size_t i = *pos;
    for (;;) {
        while (i < len && (buf[i] == ' ' || buf[i] == '\t' || buf[i] == '\n' ||
                           buf[i] == '\r')) {
            i++;
        }
        if (i < len && buf[i] == ';') {
            size_t j = i + 1;
            while (j < len && buf[j] != '\n') {
                j++;
            }
            if (j == len && !finished) {
                *pos = i; /* resume from the `;` when more input arrives */
                return LISP_INCOMPLETE;
            }
            i = j; /* at the newline (consumed next loop) or len (EOF ends it)
                    */
            continue;
        }
        break;
    }
    *pos = i;
    return LISP_OK;
}

/** Parses @p n bytes of @p s as a base-10 integer; false if not an integer. */
static bool
lisp_parse_integer(const char *s, size_t n, intptr_t *out)
{
    if (n == 0) {
        return false;
    }
    size_t i = 0;
    bool neg = false;
    if (s[0] == '+' || s[0] == '-') {
        neg = (s[0] == '-');
        i = 1;
        if (i == n) {
            return false;
        }
    }
    intptr_t val = 0;
    for (; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
        val = val * 10 + (s[i] - '0');
    }
    *out = neg ? -val : val;
    return true;
}

/*
 * Reads an atom token from buf[*pos, len): fixnum, nil, t, or interned symbol.
 * The token runs up to the next delimiter; if the buffer ends first and more
 * input may arrive (!finished), returns LISP_INCOMPLETE without consuming, so
 * the token can be completed once the rest is fed.
 */
static lisp_status_t
reader_atom(lisp_heap_t *heap, const char *buf, size_t len, size_t *pos,
            bool finished, lisp_value_t *out)
{
    size_t start = *pos;
    size_t i = start;
    while (i < len && !lisp_is_delim(buf[i])) {
        i++;
    }
    if (i == len && !finished) {
        return LISP_INCOMPLETE; /* token may continue; leave *pos at its start
                                 */
    }
    size_t n = i - start;
    *pos = i;

    intptr_t ival;
    if (lisp_parse_integer(buf + start, n, &ival)) {
        *out = lisp_fixnum(ival);
        return LISP_OK;
    }
    if (n == 3 && memcmp(buf + start, "nil", 3) == 0) {
        *out = LISP_NIL;
        return LISP_OK;
    }
    if (n == 1 && buf[start] == 't') {
        *out = LISP_T;
        return LISP_OK;
    }
    *out = lisp_intern(heap, buf + start, n);
    return heap->oom ? LISP_ERR_OOM : LISP_OK;
}

/*
 * Reads a `"..."` string literal from buf[*pos, len), decoding standard
 * escapes. If the closing quote is not in the buffer yet and more input may
 * arrive
 * (!finished), returns LISP_INCOMPLETE without consuming; once finished, a
 * missing close is LISP_ERR_SYNTAX.
 */
static lisp_status_t
reader_string(lisp_heap_t *heap, const char *buf, size_t len, size_t *pos,
              bool finished, lisp_value_t *out)
{
    size_t start = *pos + 1; /* past the opening quote */
    size_t scan = start;
    size_t decoded = 0;
    while (scan < len && buf[scan] != '"') {
        if (buf[scan] == '\\') {
            if (scan + 1 >= len) {
                break; /* escape target not buffered yet; handled below */
            }
            scan++; /* skip the escaped character */
        }
        scan++;
        decoded++;
    }
    if (scan >= len || buf[scan] != '"') {
        if (!finished) {
            return LISP_INCOMPLETE; /* leave *pos at the opening quote */
        }
        return LISP_ERR_SYNTAX; /* unterminated string */
    }

    char *tmp = malloc(decoded + 1);
    if (tmp == NULL) {
        heap->oom = true;
        return LISP_ERR_OOM;
    }
    size_t out_i = 0;
    for (size_t k = start; k < scan;) {
        char c = buf[k++];
        if (c == '\\' && k < scan) {
            char e = buf[k++];
            switch (e) {
            case 'n':
                c = '\n';
                break;
            case 't':
                c = '\t';
                break;
            case 'r':
                c = '\r';
                break;
            default:
                c = e; /* \\ and \" and any other: literal next char */
                break;
            }
        }
        tmp[out_i++] = c;
    }
    *pos = scan + 1; /* past the closing quote */

    *out = lisp_string(heap, tmp, out_i);
    free(tmp);
    return heap->oom ? LISP_ERR_OOM : LISP_OK;
}

/*
 * The reader is an explicit shift-reduce machine rather than recursive descent,
 * so nesting is bounded by an on-stack frame array (a clean LISP_ERR_DEPTH at
 * the limit) instead of the C call stack. Leaves (atoms, strings) are read
 * directly; every open `(` or `'` pushes a frame, and each completed value is
 * "delivered" up the stack: appended to the enclosing list, or wrapped by a
 * pending quote, until the top-level form is complete.
 */

/** @brief Kind of a pending reader frame. */
typedef enum {
    READ_FRAME_LIST,  /**< An open `(` collecting elements. */
    READ_FRAME_QUOTE, /**< A pending `'` awaiting its single form. */
} read_frame_kind_t;

/** @brief One open container on the reader's explicit stack. Field order keeps
 * the 8-byte values first so the struct carries no excess padding. */
typedef struct {
    lisp_value_t head; /**< LIST: first cons, or LISP_NIL while still empty. */
    lisp_value_t last; /**< LIST: most recent cons (valid once head != nil). */
    read_frame_kind_t kind;
    bool dotted;     /**< LIST: a `.` separator has been consumed. */
    bool dot_filled; /**< LIST: the dotted-tail value has been stored. */
} read_frame_t;

/** Builds the `(quote <inner>)` form. Sets heap->oom (returns nil) on failure.
 */
static lisp_value_t
read_make_quote(lisp_heap_t *heap, lisp_value_t inner)
{
    lisp_value_t qsym = lisp_intern(heap, "quote", 5);
    lisp_value_t tail = lisp_cons(heap, inner, LISP_NIL);
    return lisp_cons(heap, qsym, tail);
}

/*
 * Delivers a completed @p value to the top of the frame stack: wrap through any
 * pending quotes (popping them), then append to or close off the enclosing
 * list. Sets *done when the value completes the top-level form (stack empty),
 * writing it to *out; otherwise the value was consumed into an open list and
 * reading continues. Returns an error on OOM or a malformed dotted tail.
 */
static lisp_status_t
read_deliver(lisp_heap_t *heap, read_frame_t *stack, int *sp,
             lisp_value_t value, lisp_value_t *out, bool *done)
{
    for (;;) {
        if (*sp == 0) {
            *out = value;
            *done = true;
            return LISP_OK;
        }
        read_frame_t *frame = &stack[*sp - 1];

        if (frame->kind == READ_FRAME_QUOTE) {
            (*sp)--;
            value = read_make_quote(heap, value);
            if (heap->oom) {
                return LISP_ERR_OOM;
            }
            continue;
        }

        /* LIST frame. */
        if (frame->dotted) {
            if (frame->dot_filled) {
                return LISP_ERR_SYNTAX; /* a second form after the `.` */
            }
            if (lisp_is_nil(frame->head)) {
                frame->head = value; /* "( . x)" reads as x, as before. */
            } else {
                LISP_UNTAG(lisp_cons_t, frame->last)->cdr = value;
            }
            frame->dot_filled = true;
            *done = false;
            return LISP_OK; /* keep the frame open; only `)` may follow. */
        }

        lisp_value_t cell = lisp_cons(heap, value, LISP_NIL);
        if (lisp_is_nil(cell)) {
            return LISP_ERR_OOM; /* lisp_cons returns nil only on OOM. */
        }
        if (lisp_is_nil(frame->head)) {
            frame->head = cell;
        } else {
            LISP_UNTAG(lisp_cons_t, frame->last)->cdr = cell;
        }
        frame->last = cell;
        *done = false;
        return LISP_OK;
    }
}

/*
 * Reads exactly one complete top-level form from buf[*pos, len), advancing *pos
 * and resuming against the caller's persistent frame stack (@p stack / @p sp).
 * This is the shared core of both the one-shot @ref lisp_read (finished = true,
 * so it never returns LISP_INCOMPLETE) and the streaming @ref lisp_reader_t
 * (finished tracks lisp_reader_finish). Returns LISP_OK (form in *out),
 * LISP_END (only whitespace remained and input is finished), LISP_INCOMPLETE
 * (more input needed), or an error.
 */
static lisp_status_t
read_dispatch(lisp_heap_t *heap, const char *buf, size_t len, size_t *pos,
              bool finished, read_frame_t *stack, int *sp, lisp_value_t *out)
{
    lisp_value_t value;
    bool done = false;

    for (;;) {
        lisp_status_t st = reader_skip_ws(buf, len, pos, finished);
        if (st != LISP_OK) {
            return st; /* LISP_INCOMPLETE: stopped inside a comment. */
        }
        if (*pos == len) {
            /* Out of buffered input: clean end only if nothing is still open.
             */
            if (*sp == 0) {
                return finished ? LISP_END : LISP_INCOMPLETE;
            }
            return finished ? LISP_ERR_SYNTAX : LISP_INCOMPLETE;
        }
        char c = buf[*pos];

        if (c == ')') {
            if (*sp == 0 || stack[*sp - 1].kind != READ_FRAME_LIST) {
                return LISP_ERR_SYNTAX; /* stray `)` or `)` after `'`. */
            }
            read_frame_t *frame = &stack[*sp - 1];
            if (frame->dotted && !frame->dot_filled) {
                return LISP_ERR_SYNTAX; /* "(a . )" */
            }
            (*pos)++;
            value = frame->head;
            (*sp)--;
            st = read_deliver(heap, stack, sp, value, out, &done);
            if (st != LISP_OK || done) {
                return st;
            }
            continue;
        }
        if (c == '.') {
            /* A `.` is a dotted separator only when followed by a delimiter;
             * the lookahead must be buffered to tell it from an atom like ".5".
             */
            if (*pos + 1 >= len && !finished) {
                return LISP_INCOMPLETE;
            }
            char next = '\0'; /* past end (finished): EOF acts as a delimiter */
            if (*pos + 1 < len) {
                next = buf[*pos + 1];
            }
            if (lisp_is_delim(next) && *sp > 0 &&
                stack[*sp - 1].kind == READ_FRAME_LIST &&
                !stack[*sp - 1].dotted) {
                (*pos)++;
                stack[*sp - 1].dotted = true;
                continue;
            }
            /* Otherwise it begins an atom; fall through to the leaf reader. */
        }
        if (c == '(' || c == '\'') {
            /* Depth is charged per open container (`(`/`'`); leaves and dotted
             * tails do not nest, so they need no level. */
            if (*sp > LISP_READ_MAX_DEPTH) {
                return LISP_ERR_DEPTH;
            }
            (*pos)++;
            stack[*sp].kind = (c == '(') ? READ_FRAME_LIST : READ_FRAME_QUOTE;
            stack[*sp].head = LISP_NIL;
            stack[*sp].last = LISP_NIL;
            stack[*sp].dotted = false;
            stack[*sp].dot_filled = false;
            (*sp)++;
            continue;
        }

        /* A leaf: string literal or atom token. */
        if (c == '"') {
            st = reader_string(heap, buf, len, pos, finished, &value);
        } else {
            st = reader_atom(heap, buf, len, pos, finished, &value);
        }
        if (st != LISP_OK) {
            return st; /* LISP_INCOMPLETE or an error. */
        }
        st = read_deliver(heap, stack, sp, value, out, &done);
        if (st != LISP_OK || done) {
            return st;
        }
        /* Value consumed into an open list; keep reading its elements. */
    }
}

lisp_status_t
lisp_read(lisp_heap_t *heap, const char *src, const char **end,
          lisp_value_t *out)
{
    read_frame_t stack[LISP_READ_MAX_DEPTH + 1];
    int sp = 0;
    size_t pos = 0;
    size_t len = strlen(src);
    /* finished = true: the whole form is present, so INCOMPLETE never escapes —
     * an unterminated list/string becomes LISP_ERR_SYNTAX, as before. */
    lisp_status_t st =
        read_dispatch(heap, src, len, &pos, true, stack, &sp, out);
    if (end != NULL) {
        *end = src + pos;
    }
    return st;
}

/* ========================================================================== */
/* STREAMING READER                                                           */
/* ========================================================================== */

struct lisp_reader {
    lisp_heap_t *heap; /* borrowed; supplies allocations and must outlive us */
    char *buf;         /* owned, growable copy of the still-live input */
    size_t len;        /* valid bytes in buf */
    size_t cap;        /* allocated capacity of buf */
    size_t pos;        /* parse cursor within buf */
    bool finished;     /* lisp_reader_finish was called */
    lisp_status_t error; /* sticky terminal error, or LISP_OK */
    int sp;              /* persistent frame-stack depth */
    read_frame_t stack[LISP_READ_MAX_DEPTH + 1];
};

lisp_reader_t *
lisp_reader_create(lisp_heap_t *heap)
{
    lisp_reader_t *reader = malloc(sizeof(*reader));
    if (reader == NULL) {
        return NULL;
    }
    reader->heap = heap;
    reader->buf = NULL;
    reader->len = 0;
    reader->cap = 0;
    reader->pos = 0;
    reader->finished = false;
    reader->error = LISP_OK;
    reader->sp = 0;
    return reader;
}

void
lisp_reader_destroy(lisp_reader_t *reader)
{
    if (reader == NULL) {
        return;
    }
    free(reader->buf);
    free(reader);
}

void
lisp_reader_feed(lisp_reader_t *reader, const char *src, size_t len)
{
    if (reader == NULL || reader->finished || len == 0) {
        return;
    }
    /* Drop already-consumed bytes first so the buffer tracks only live input.
     * The frame stack holds heap pointers, not buffer offsets, so partly built
     * structure survives this compaction untouched. */
    if (reader->pos > 0) {
        memmove(reader->buf, reader->buf + reader->pos,
                reader->len - reader->pos);
        reader->len -= reader->pos;
        reader->pos = 0;
    }
    if (len > SIZE_MAX - reader->len) {
        reader->error = LISP_ERR_OOM; /* size overflow: cannot hold this much */
        return;
    }
    size_t need = reader->len + len;
    if (need > reader->cap) {
        size_t cap = reader->cap != 0 ? reader->cap : 64;
        while (cap < need) {
            if (cap > SIZE_MAX / 2) {
                cap = need; /* avoid doubling past the limit */
                break;
            }
            cap *= 2;
        }
        char *buf = realloc(reader->buf, cap);
        if (buf == NULL) {
            /* A buffer-growth failure is the reader's own; latch it here. The
             * heap->oom flag is reserved for value-allocation failures. */
            reader->error = LISP_ERR_OOM;
            return;
        }
        reader->buf = buf;
        reader->cap = cap;
    }
    memcpy(reader->buf + reader->len, src, len);
    reader->len += len;
}

void
lisp_reader_finish(lisp_reader_t *reader)
{
    if (reader != NULL) {
        reader->finished = true;
    }
}

lisp_status_t
lisp_reader_next(lisp_reader_t *reader, lisp_value_t *out)
{
    if (reader == NULL) {
        return LISP_ERR_SYNTAX;
    }
    if (reader->error != LISP_OK) {
        return reader->error; /* a prior error latched the reader. */
    }
    lisp_status_t st =
        read_dispatch(reader->heap, reader->buf, reader->len, &reader->pos,
                      reader->finished, reader->stack, &reader->sp, out);
    /* INCOMPLETE and END are normal terminal/transient outcomes; any other
     * non-OK result is a hard error, so latch it. */
    if (st != LISP_OK && st != LISP_INCOMPLETE && st != LISP_END) {
        reader->error = st;
    }
    return st;
}

/* ========================================================================== */
/* PRINTER                                                                    */
/* ========================================================================== */

/** snprintf-style sink: counts the full length even past @c cap. */
typedef struct {
    char *buf;
    size_t cap;
    size_t pos;
} lisp_fmt_t;

static void
lisp_fmt_char(lisp_fmt_t *f, char c)
{
    if (f->pos < f->cap) {
        f->buf[f->pos] = c;
    }
    f->pos++;
}

static void
lisp_fmt_str(lisp_fmt_t *f, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        lisp_fmt_char(f, s[i]);
    }
}

static void
lisp_fmt_string_literal(lisp_fmt_t *f, const char *s, size_t n)
{
    lisp_fmt_char(f, '"');
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        switch (c) {
        case '"':
            lisp_fmt_str(f, "\\\"", 2);
            break;
        case '\\':
            lisp_fmt_str(f, "\\\\", 2);
            break;
        case '\n':
            lisp_fmt_str(f, "\\n", 2);
            break;
        case '\t':
            lisp_fmt_str(f, "\\t", 2);
            break;
        case '\r':
            lisp_fmt_str(f, "\\r", 2);
            break;
        default:
            lisp_fmt_char(f, c);
            break;
        }
    }
    lisp_fmt_char(f, '"');
}

static void
lisp_fmt_value(lisp_fmt_t *f, lisp_value_t v, int depth)
{
    if (depth > LISP_PRINT_MAX_DEPTH) {
        lisp_fmt_str(f, "...", 3);
        return;
    }
    switch (LISP_TAGOF(v)) {
    case LISP_TAG_FIXNUM: {
        char tmp[24];
        int n =
            snprintf(tmp, sizeof(tmp), "%lld", (long long)lisp_fixnum_value(v));
        if (n > 0) {
            lisp_fmt_str(f, tmp, (size_t)n);
        }
        break;
    }
    case LISP_TAG_SYMBOL: {
        lisp_symbol_t *sym = LISP_UNTAG(lisp_symbol_t, v);
        lisp_fmt_str(f, sym->name, sym->len);
        break;
    }
    case LISP_TAG_IMMEDIATE:
        if (v == LISP_NIL) {
            lisp_fmt_str(f, "nil", 3);
        } else if (v == LISP_T) {
            lisp_fmt_char(f, 't');
        } else {
            lisp_fmt_str(f, "#<imm>", 6);
        }
        break;
    case LISP_TAG_CONS:
        lisp_fmt_char(f, '(');
        for (;;) {
            lisp_fmt_value(f, lisp_car(v), depth + 1);
            lisp_value_t rest = lisp_cdr(v);
            if (lisp_is_nil(rest)) {
                break;
            }
            if (lisp_is_cons(rest)) {
                lisp_fmt_char(f, ' ');
                v = rest;
                continue;
            }
            lisp_fmt_str(f, " . ", 3);
            lisp_fmt_value(f, rest, depth + 1);
            break;
        }
        lisp_fmt_char(f, ')');
        break;
    case LISP_TAG_OBJECT:
        switch (LISP_UNTAG(lisp_obj_header_t, v)->type) {
        case LISP_OBJ_STRING:
            lisp_fmt_string_literal(f, lisp_string_data(v), lisp_string_len(v));
            break;
        case LISP_OBJ_CLOSURE:
            lisp_fmt_str(f, "#<closure>", 10);
            break;
        case LISP_OBJ_BUILTIN:
            lisp_fmt_str(f, "#<builtin>", 10);
            break;
        default:
            lisp_fmt_str(f, "#<object>", 9);
            break;
        }
        break;
    default:
        lisp_fmt_str(f, "#<?>", 4);
        break;
    }
}

size_t
lisp_format(char *buf, size_t cap, lisp_value_t v)
{
    lisp_fmt_t f = {.buf = buf, .cap = cap, .pos = 0};
    lisp_fmt_value(&f, v, 0);
    if (cap > 0) {
        buf[f.pos < cap ? f.pos : cap - 1] = '\0';
    }
    return f.pos;
}
