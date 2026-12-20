/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file lisp.h
 * @brief Lisp value representation, per-heap arena, reader and printer.
 *
 * This is the value layer of the Velo Lisp (see docs/lisp/README.md). It is
 * pure data with no task coupling: values, a per-heap garbage-collected store,
 * symbol interning, a reader (text -> values) and a printer (values -> text).
 * The cooperative evaluator that runs on top is a separate, later layer.
 *
 * ### Value representation
 * A @ref lisp_value_t is a tagged machine word. The tag lives in the low three
 * bits (heap allocations are 8-byte aligned, leaving them free):
 *
 * | Tag (binary) | Meaning                                            |
 * |--------------|----------------------------------------------------|
 * | `000`        | Boxed object; a 1-word header discriminates type   |
 * | `001`        | Immediate 61-bit signed fixnum (never allocates)   |
 * | `010`        | Interned symbol pointer                            |
 * | `011`        | Cons cell pointer (no header; 16 bytes)            |
 * | `100`        | Immediate constant (`nil`, `t`, ...)               |
 *
 * `cons` and `symbol` — the hot, simple types — get direct tags. Every other
 * boxed type (currently just `string`) shares the object tag and is told apart
 * by its header, so new boxed types cost no tag bits. Fixnums, `nil` and `t`
 * are immediates and never touch the heap.
 *
 * ### Memory
 * All non-immediate values are allocated from a @ref lisp_heap_t (one heap per
 * evaluator task). Collectable values (cons, string, closure, builtin) are
 * mark-swept by @ref lisp_gc_collect from a caller-supplied root set; interned
 * symbols are permanent. The whole heap is also freed wholesale by
 * @ref lisp_heap_destroy.
 *
 * @note 🔒 Light formats header. Only `<stdbool.h>`, `<stddef.h>`,
 * `<stdint.h>`. No `<stdio.h>` — the printer writes into a caller buffer, not a
 * FILE*.
 */
#ifndef VELO_LISP_H
#define VELO_LISP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ========================================================================== */
/* TAGGED VALUE REPRESENTATION                                                */
/* ========================================================================== */

/** @brief A tagged Lisp value: a heap pointer or an immediate, in one word. */
typedef void *lisp_value_t;

/** @brief Low-bit type tags carried by every @ref lisp_value_t. */
typedef enum {
    LISP_TAG_OBJECT = 0,    /**< 0b000: boxed object; header discriminates.  */
    LISP_TAG_FIXNUM = 1,    /**< 0b001: immediate 61-bit signed integer.     */
    LISP_TAG_SYMBOL = 2,    /**< 0b010: interned symbol pointer.             */
    LISP_TAG_CONS = 3,      /**< 0b011: cons cell pointer (no header).       */
    LISP_TAG_IMMEDIATE = 4, /**< 0b100: nil / t / other tag-encoded consts.  */
} lisp_tag_t;

#define LISP_TAG_BITS 3
#define LISP_TAG_MASK ((uintptr_t)0x7)

/** @brief Extracts the low-bit tag of a value. */
#define LISP_TAGOF(v) ((lisp_tag_t)((uintptr_t)(v) & LISP_TAG_MASK))

/** @brief Recovers a typed pointer from a tagged pointer value. */
#define LISP_UNTAG(T, v) ((T *)((uintptr_t)(v) & ~LISP_TAG_MASK))

/** @brief Tags an aligned pointer @p p with tag @p tag. */
#define LISP_TAG_PTR(p, tag) ((lisp_value_t)((uintptr_t)(p) | (uintptr_t)(tag)))

/** @brief Builds an immediate constant from a small payload @p n. */
#define LISP_IMMEDIATE(n)                                                      \
    ((lisp_value_t)(((uintptr_t)(n) << LISP_TAG_BITS) | LISP_TAG_IMMEDIATE))

/** @brief The empty list / canonical false. Non-zero, distinct from NULL. */
#define LISP_NIL LISP_IMMEDIATE(0)

/** @brief The canonical true value. */
#define LISP_T LISP_IMMEDIATE(1)

/* ========================================================================== */
/* BOXED OBJECTS, CONS, SYMBOL, STRING                                        */
/* ========================================================================== */

/** @brief Concrete type of a @ref LISP_TAG_OBJECT boxed allocation. */
typedef enum {
    LISP_OBJ_STRING = 0,  /**< @ref lisp_string_t. */
    LISP_OBJ_CLOSURE = 1, /**< Lambda closure (defined by the evaluator). */
    LISP_OBJ_BUILTIN = 2, /**< Native primitive (defined by the evaluator). */
} lisp_obj_type_t;

/** @brief One-word header prefixing every boxed (@ref LISP_TAG_OBJECT) value.
 */
typedef struct {
    uint32_t type; /**< @ref lisp_obj_type_t discriminator. */
    /**
     * @brief Number of leading @ref lisp_value_t fields, immediately after this
     * header, that are GC references.
     *
     * Makes boxed objects self-describing so the garbage collector can trace
     * them without knowing concrete layouts: a closure stores its captured
     * values first and sets @c n_refs to their count; strings and builtins hold
     * no @ref lisp_value_t and set it to 0.
     */
    uint32_t n_refs;
} lisp_obj_header_t;

/** @brief A cons cell. Reached via a @ref LISP_TAG_CONS pointer; no header. */
typedef struct {
    lisp_value_t car;
    lisp_value_t cdr;
} lisp_cons_t;

/**
 * @brief An interned symbol. Reached via a @ref LISP_TAG_SYMBOL pointer.
 *
 * Symbols are interned per-heap and live for the heap's lifetime; identity
 * (pointer equality) within one heap is therefore a valid `eq` test. The name
 * is stored inline and NUL-terminated.
 */
typedef struct lisp_symbol {
    struct lisp_symbol *next; /**< Next symbol in the heap's intern chain. */
    size_t len;               /**< Name length, excluding the NUL. */
    char name[];              /**< Inline NUL-terminated name. */
} lisp_symbol_t;

/** @brief A boxed string. Reached via a @ref LISP_TAG_OBJECT pointer. */
typedef struct {
    lisp_obj_header_t obj; /**< type == @ref LISP_OBJ_STRING. */
    size_t len;            /**< Byte length, excluding the NUL. */
    char data[];           /**< Inline NUL-terminated bytes. */
} lisp_string_t;

/* ========================================================================== */
/* VALUE PREDICATES AND IMMEDIATE ACCESSORS                                   */
/* ========================================================================== */

static inline bool
lisp_is_fixnum(lisp_value_t v)
{
    return LISP_TAGOF(v) == LISP_TAG_FIXNUM;
}

static inline bool
lisp_is_symbol(lisp_value_t v)
{
    return LISP_TAGOF(v) == LISP_TAG_SYMBOL;
}

static inline bool
lisp_is_cons(lisp_value_t v)
{
    return LISP_TAGOF(v) == LISP_TAG_CONS;
}

static inline bool
lisp_is_object(lisp_value_t v)
{
    return LISP_TAGOF(v) == LISP_TAG_OBJECT;
}

static inline bool
lisp_is_nil(lisp_value_t v)
{
    return v == LISP_NIL;
}

/** @brief Lisp truthiness: everything except @ref LISP_NIL is true. */
static inline bool
lisp_truthy(lisp_value_t v)
{
    return v != LISP_NIL;
}

static inline bool
lisp_is_string(lisp_value_t v)
{
    return lisp_is_object(v) &&
           LISP_UNTAG(lisp_obj_header_t, v)->type == LISP_OBJ_STRING;
}

/** @brief Wraps a native integer as an immediate fixnum. */
static inline lisp_value_t
lisp_fixnum(intptr_t n)
{
    return (lisp_value_t)(((uintptr_t)n << LISP_TAG_BITS) | LISP_TAG_FIXNUM);
}

/** @brief Recovers the native integer from a fixnum value (sign-extending). */
static inline intptr_t
lisp_fixnum_value(lisp_value_t v)
{
    return ((intptr_t)(uintptr_t)v) >> LISP_TAG_BITS;
}

/** @brief Returns the car of a cons. Undefined unless @p v is a cons. */
static inline lisp_value_t
lisp_car(lisp_value_t v)
{
    return LISP_UNTAG(lisp_cons_t, v)->car;
}

/** @brief Returns the cdr of a cons. Undefined unless @p v is a cons. */
static inline lisp_value_t
lisp_cdr(lisp_value_t v)
{
    return LISP_UNTAG(lisp_cons_t, v)->cdr;
}

/* ========================================================================== */
/* HEAP (PER-TASK ARENA + SYMBOL INTERN TABLE)                                */
/* ========================================================================== */

typedef struct lisp_gc_object lisp_gc_object_t;

/**
 * @brief A self-contained, garbage-collected Lisp heap plus an intern table.
 *
 * Initialise in place with @ref lisp_heap_init and release everything with
 * @ref lisp_heap_destroy. One heap backs one evaluator task; values must not be
 * shared across heaps.
 *
 * Collectable allocations (cons, string, closure, builtin) are individually
 * malloc'd, each prefixed with an 8-byte GC header and threaded onto @c
 * objects;
 * @ref lisp_gc_collect mark-sweeps them from a caller-supplied root set.
 * Symbols are interned and never collected (identity-significant): they live on
 * the separate @c symbols chain for the heap's lifetime.
 */
typedef struct lisp_heap {
    lisp_gc_object_t
        *objects;           /**< Intrusive list of collectable allocations. */
    lisp_symbol_t *symbols; /**< Permanent interned-symbol chain. */
    size_t object_count;    /**< Live collectable objects (GC trigger input).*/
    size_t gc_threshold;    /**< Collect once object_count exceeds this. */
    bool oom;               /**< Set if any allocation has failed. */

    /*
     * Incremental-GC state. A collection can be driven in slices
     * (@ref lisp_gc_start then repeated @ref lisp_gc_step) so it need not be a
     * stop-the-world pause; the in-progress mark worklist and sweep cursor live
     * here. Correct without a write barrier because each heap is single-owner
     * and its owner performs GC — not mutation — while a collection is in
     * flight. Zeroed when idle.
     */
    uint8_t gc_phase; /**< Idle / marking / sweeping (private enum). */
    lisp_value_t *gc_mark_stack; /**< Mark worklist (grows during marking). */
    size_t gc_mark_len;          /**< Items pending trace. */
    size_t gc_mark_cap;          /**< Allocated worklist capacity. */
    bool gc_mark_failed;         /**< Worklist growth OOM; abort, retain all. */
    lisp_gc_object_t
        *gc_sweep_cur; /**< Next unvisited node of the orig list. */
    lisp_gc_object_t *gc_survivors; /**< Marked nodes kept so far this sweep. */
    size_t gc_live; /**< Survivor count accumulated this sweep. */
} lisp_heap_t;

/** @brief Reader / evaluator status codes. */
typedef enum {
    LISP_OK = 0,     /**< A value was produced. */
    LISP_END,        /**< Input held only whitespace/comments; no value. */
    LISP_ERR_SYNTAX, /**< Malformed input. */
    LISP_ERR_DEPTH,  /**< Nesting exceeded the reader's depth limit. */
    LISP_ERR_OOM,    /**< The heap could not satisfy an allocation. */
    LISP_INCOMPLETE, /**< Streaming reader: input ended mid-form; feed more. */
} lisp_status_t;

/**
 * @brief Initialises a heap in place. No allocation occurs until first use.
 * @param heap Heap to initialise. No-op if NULL.
 */
void lisp_heap_init(lisp_heap_t *heap);

/**
 * @brief Releases every object and symbol owned by @p heap. NULL-safe.
 *
 * All values allocated from the heap become dangling; the caller
 * must have copied out anything it still needs.
 */
void lisp_heap_destroy(lisp_heap_t *heap);

/**
 * @brief Mark-sweep the heap, freeing every collectable object not reachable
 *        from @p roots.
 *
 * Tracing follows cons cars/cdrs and the @c n_refs leading references of boxed
 * objects; symbols are permanent and always retained. Call only at a safe point
 * where every live value is reachable from @p roots (e.g. between evaluations,
 * with the evaluator's work stacks empty) — values held only in C locals or in
 * unrooted task stacks would be freed.
 *
 * @param heap     Heap to collect. No-op if NULL.
 * @param roots    Array of root values whose reachable graph is retained.
 * @param n_roots  Number of entries in @p roots.
 */
void lisp_gc_collect(lisp_heap_t *heap, const lisp_value_t *roots,
                     size_t n_roots);

/**
 * @brief Runs @ref lisp_gc_collect only if the live-object count has crossed
 * the heap's growth threshold; raises the threshold relative to survivors.
 *
 * @return true if a collection ran, false if it was skipped as unnecessary.
 */
bool lisp_gc_maybe_collect(lisp_heap_t *heap, const lisp_value_t *roots,
                           size_t n_roots);

/**
 * @brief True if a collection is warranted (live count over threshold) and none
 *        is already in progress — the gate for the incremental driver below.
 */
bool lisp_gc_collect_needed(const lisp_heap_t *heap);

/**
 * @brief Begins an incremental collection, seeding the mark set from @p roots.
 *
 * The roots are captured now; advance the collection with @ref lisp_gc_step.
 * Same safe-point contract as @ref lisp_gc_collect, and additionally the heap
 * must not be mutated (no allocation) between steps — the owner drives the GC
 * rather than the mutator until it completes. One collection per heap at a
 * time.
 */
void lisp_gc_start(lisp_heap_t *heap, const lisp_value_t *roots,
                   size_t n_roots);

/**
 * @brief Advances an in-progress collection by up to @p budget units of work
 *        (mark traces or sweep visits).
 *
 * @return true when the collection has completed (the heap returns to idle and
 *         its growth threshold is re-armed); false if more steps remain.
 * Returns true immediately if no collection is in progress.
 */
bool lisp_gc_step(lisp_heap_t *heap, size_t budget);

/** @brief Number of live collectable objects currently in @p heap (0 if NULL).
 */
size_t lisp_heap_object_count(const lisp_heap_t *heap);

/**
 * @brief Allocates a cons cell.
 * @return A @ref LISP_TAG_CONS value, or @ref LISP_NIL if the heap is OOM
 *         (which also sets @c heap->oom).
 */
lisp_value_t lisp_cons(lisp_heap_t *heap, lisp_value_t car, lisp_value_t cdr);

/**
 * @brief Interns a symbol by name, returning the existing one if present.
 * @param name Symbol text (need not be NUL-terminated).
 * @param len  Number of bytes of @p name to use.
 * @return A @ref LISP_TAG_SYMBOL value, or @ref LISP_NIL on OOM.
 */
lisp_value_t lisp_intern(lisp_heap_t *heap, const char *name, size_t len);

/**
 * @brief Allocates a boxed string by copying @p len bytes of @p chars.
 * @return A @ref LISP_TAG_OBJECT string value, or @ref LISP_NIL on OOM.
 */
lisp_value_t lisp_string(lisp_heap_t *heap, const char *chars, size_t len);

/**
 * @brief Allocates a boxed object of @p size bytes with its header set.
 *
 * The allocation begins with a @ref lisp_obj_header_t (type set to @p type,
 * @c n_refs to @p n_refs); the caller fills the remaining fields of its
 * concrete struct. The @p n_refs leading @ref lisp_value_t fields after the
 * header are traced by the garbage collector, so a concrete type must place
 * exactly its GC references there, first. Used by the evaluator for closures
 * and builtins.
 *
 * @param n_refs Count of leading @ref lisp_value_t fields the GC should trace.
 * @return A @ref LISP_TAG_OBJECT value, or @ref LISP_NIL on OOM.
 */
lisp_value_t lisp_alloc_object(lisp_heap_t *heap, size_t size,
                               lisp_obj_type_t type, uint32_t n_refs);

/** @brief Returns a symbol's NUL-terminated name. NULL if @p v is no symbol. */
const char *lisp_symbol_name(lisp_value_t v);

/** @brief Returns a string's inline bytes. NULL if @p v is no string. */
const char *lisp_string_data(lisp_value_t v);

/** @brief Returns a string's byte length, or 0 if @p v is no string. */
size_t lisp_string_len(lisp_value_t v);

/* ========================================================================== */
/* READER AND PRINTER                                                         */
/* ========================================================================== */

/**
 * @brief Reads one Lisp form from @p src into @p out.
 *
 * Skips leading whitespace and `;` line comments. Recognises lists `(...)`,
 * dotted pairs `(a . b)`, the `'` quote shorthand, integers, `"strings"`, the
 * tokens `nil` and `t`, and other symbols. Allocations come from @p heap.
 *
 * @param heap Heap that owns the produced values.
 * @param src  NUL-terminated source text.
 * @param end  If non-NULL, receives a pointer just past the consumed form
 *             (suitable for reading the next form in a sequence).
 * @param out  Receives the parsed value on @ref LISP_OK.
 * @return @ref LISP_OK, @ref LISP_END (no form before end of input), or an
 *         error code.
 */
lisp_status_t lisp_read(lisp_heap_t *heap, const char *src, const char **end,
                        lisp_value_t *out);

/* ========================================================================== */
/* STREAMING READER                                                           */
/* ========================================================================== */

/**
 * @brief An incremental reader: parse forms from input fed in chunks.
 *
 * Where @ref lisp_read needs a whole NUL-terminated form up front, a
 * @ref lisp_reader_t accepts input piecemeal (@ref lisp_reader_feed) and yields
 * complete forms one at a time (@ref lisp_reader_next), reporting
 * @ref LISP_INCOMPLETE when the bytes so far end in the middle of a form. It is
 * the same explicit-stack machine as @ref lisp_read, but its frame stack and
 * input cursor persist across calls, so a form may span any number of chunks.
 *
 * Values are allocated from the borrowed heap, which must outlive the reader.
 *
 * @warning A partial form in progress (after @ref lisp_reader_next returned
 * @ref LISP_INCOMPLETE) is held in the reader's frames but is **not** rooted
 * for the garbage collector. Do not collect the reader's heap until
 * @ref lisp_reader_next has returned a complete form or @ref LISP_END.
 */
typedef struct lisp_reader lisp_reader_t;

/**
 * @brief Allocates a streaming reader bound to @p heap.
 * @return A new reader (caller owns it; release with @ref lisp_reader_destroy),
 *         or NULL on allocation failure.
 */
lisp_reader_t *lisp_reader_create(lisp_heap_t *heap);

/** @brief Releases a reader and its input buffer. NULL-safe. */
void lisp_reader_destroy(lisp_reader_t *reader);

/**
 * @brief Appends @p len bytes of source to the reader's pending input.
 *
 * The bytes are copied, so @p src need not outlive the call. A no-op after
 * @ref lisp_reader_finish.
 */
void lisp_reader_feed(lisp_reader_t *reader, const char *src, size_t len);

/**
 * @brief Signals that no further input will be fed.
 *
 * After this, a trailing atom is terminated by end-of-input, an unterminated
 * list or string becomes @ref LISP_ERR_SYNTAX, and an exhausted reader returns
 * @ref LISP_END instead of @ref LISP_INCOMPLETE.
 */
void lisp_reader_finish(lisp_reader_t *reader);

/**
 * @brief Reads the next complete form from the fed input.
 *
 * @param reader The reader.
 * @param out    Receives the parsed value on @ref LISP_OK.
 * @return @ref LISP_OK (a form was produced), @ref LISP_INCOMPLETE (need more
 *         input — call @ref lisp_reader_feed, or @ref lisp_reader_finish),
 *         @ref LISP_END (input finished and fully consumed), or an error code
 *         (which then latches: further calls return the same error).
 */
lisp_status_t lisp_reader_next(lisp_reader_t *reader, lisp_value_t *out);

/**
 * @brief Renders @p v into @p buf using `snprintf`-style truncation semantics.
 *
 * Always NUL-terminates when @p cap > 0. The return value is the number of
 * bytes that the full rendering would occupy (excluding the NUL), so a return
 * >= @p cap signals truncation and the needed buffer size.
 *
 * @param buf Destination buffer (may be NULL only if @p cap is 0).
 * @param cap Capacity of @p buf in bytes.
 * @param v   Value to render.
 * @return Length of the full rendering, excluding the terminating NUL.
 */
size_t lisp_format(char *buf, size_t cap, lisp_value_t v);

#endif /* VELO_LISP_H */
