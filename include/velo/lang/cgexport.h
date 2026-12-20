/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgexport.h
 * @brief The C-embedding surface of `velo --emit-lib`: how a HOST calls an
 *        `@export`ed velo task, reads a fault out of it, and OWNS what crosses.
 *
 * `--emit-lib` emits the same native C `--emit-c` does, minus the driver
 * `main`, plus one exported wrapper per `@export` task and a generated header
 * that declares them. The wrapper mirrors its velo signature in plain C types
 * and takes ONE extra trailing parameter — a `velo_export_err_t *`, which is
 * how a fault reaches the host instead of killing it. A signature that carries
 * a BY-REFERENCE type (`str` / `bytes` as `velo_export_str_t`; a non-generic
 * struct as a pointer to its generated C MIRROR, `struct <stem>_<Type>`; a
 * `List[T]` as its plain array mirror `struct <stem>_List_<T> { <elem> *items;
 * int64_t len; }` by value; a sum `type X = A | B` as its tagged union
 * `struct <stem>_X { enum <stem>_X_tag tag; union { struct <stem>_A *A; ... }
 * as; }` by value, the tag the variant's 1-based declaration order and 0 =
 * None) takes one extra LEADING parameter too — a `velo_export_arena_t *`,
 * the caller-owned arena its result is copied into. Scalar-only signatures
 * are unchanged, and an enum crosses by value as its mirror
 * `enum <stem>_<Type>`.
 *
 * THIS HEADER IS SHARED BY EVERY GENERATED LIBRARY. The arena and string types
 * live here rather than per `<stem>` so that a host linking two velo libraries
 * can hand ONE arena to both. Everything in it is
 * header-only (`static inline` over velo_core's `velo_arena_*`), so a host TU
 * needs no extra library beyond the runtime the generated unit already links.
 *
 * It is deliberately free of cgrt.h / cgobj.h: those headers' latches are
 * `static VELO_THREAD_LOCAL`, so a host TU including them would get its own
 * private copies of slots it must never read; and their `velo_cgstr` is the
 * generated code's INTERNAL string representation, which is recorded as not
 * final. The host sees `velo_export_str_t` only — the wrapper's in/out copies
 * ARE the translation (an independent plain-C mirror).
 *
 * WHY THE FAULT IS AN OUT-PARAMETER AND NOT AN ERRNO-STYLE LATCH. The emitted
 * fault seam is per-call (a `velo_error_code_t` the callee writes) and its
 * POSITION is a THREAD-LOCAL slot (cgrt.h's `tl_velo_cg_fault_site`). An
 * errno-style global would have to survive past the call, which makes two hosts
 * on two threads share one report and makes "was that code from MY call?"
 * unanswerable. The out-parameter puts the report where the caller says, so it
 * is thread-safe by construction and explicit at every call site.
 *
 * The error parameter MAY be NULL — for a call the host has established cannot
 * fault. A fault is then indistinguishable from a zero result, which is why the
 * generated header doc-comments each function with whether its velo body can
 * fault at all. NOTE that a by-reference call can ALWAYS fault — its in-copy
 * and out-copy allocate, and the arguments are validated — so NULL is never
 * the safe choice there.
 *
 * ---------------------------------------------------------------------------
 * THE OWNERSHIP CONTRACT (the one copy — the generated header
 * points here, and every by-reference type inherits these five rules)
 * ---------------------------------------------------------------------------
 *
 * 1. ARGUMENTS. Every by-reference argument is BORROWED by the callee for the
 *    duration of the call and never retained: the wrapper deep-copies it into
 *    the library's own arena before the body runs, so the body never sees host
 *    memory. The host may free or reuse its memory the moment the call
 *    returns. A struct pointer argument that is NULL means None; a struct
 *    FIELD that is NULL means None; a struct ELEMENT of a list that is NULL
 *    means None. (There is no None for a string or a list, see
 *    `velo_export_str_t`; a list's `{NULL, 0}` is the EMPTY list.) The copy
 *    is MAP-THREADED: a struct reachable twice — through two fields, two list
 *    slots, or under two parameters of one call — is one object inside, and a
 *    cycle (through fields or through a list back to its owner) terminates.
 *    A list's `items` may be any memory the host likes (a stack array, its own
 *    malloc, a result arena) — the wrapper copies the elements, never the
 *    array, and never writes through `items` (the mirror spells it non-const
 *    because one mirror serves both directions; a host holding `const` data
 *    casts). A list's own identity is NOT preserved: it is a by-value mirror,
 *    so a list reachable twice is two lists inside; only structs are mapped.
 *    A SUM is a by-value `{tag, as}` pair: `tag` names the
 *    variant (its 1-based order in the `type X = A | B` declaration — the
 *    `enum <stem>_X_tag` members `<stem>_X_<A>` …; `<stem>_X_NONE`, 0, is
 *    None) and `as.<A>` points at the variant's mirror. A zero-initialised
 *    sum is None; a NULL `as.*` under ANY tag is None too (so a host need not
 *    zero a tag it clears), and a `<stem>_X_NONE` tag is None whatever
 *    `as.*` holds; the
 *    payload struct is identity-mapped like every struct, so a node under two
 *    sum slots is one object inside and a cycle closing through a sum field
 *    terminates. A sum element of a list is the same pair by value.
 *
 * 2. RETURNS. Every by-reference return is DEEP-COPIED into the
 *    `velo_export_arena_t` the host passed as the FIRST argument. It stays
 *    valid until the host calls `velo_export_arena_reset` or
 *    `velo_export_arena_destroy` on that arena — NOT merely until the next
 *    call. Nothing returned aliases library memory or argument memory. Several
 *    results may accumulate in one arena. A returned struct graph keeps the
 *    body's sharing and cycles (the same map-threaded copy); a velo None
 *    struct returns as NULL. A returned list's `items` array and everything
 *    it points to live in that arena; an empty velo list returns as
 *    `{NULL, 0}`. A returned sum is `{<stem>_X_<A>, {the payload}}` with the
 *    tag translated back to the public numbering; a velo None sum returns as
 *    `{<stem>_X_NONE, {NULL}}` — and so does a payload the library could not
 *    materialise, since `as.*` is what says None, never `tag` alone.
 *
 * 3. FAULTS. On a fault the by-reference return is the type's ZERO value
 *    (`{"", 0}` for a string: `bytes` always dereferenceable, `len` 0; NULL
 *    for a struct; `{NULL, 0}` for a list; `{<stem>_X_NONE, {NULL}}` for a
 *    sum; `0` for a by-value enum — which
 *    need not be one of its members, so read `code` first) and
 *    NOTHING is left allocated in the caller's arena beyond what was there
 *    before the call. The out-copy runs only on success; an out-of-memory
 *    DURING the out-copy is reported as the fault (`VELO_ERROR_OUT_OF_MEMORY`,
 *    no position) with the caller's arena rewound to its pre-call mark. The
 *    library's post-OOM sentinels never reach a host.
 *
 * 4. LIBRARY LIFETIME. The library's arena is marked on entry and rewound on
 *    exit of every call, exactly as for a scalar-only library; that remains
 *    sound because the out-copy is what escapes, and it escapes into the
 *    caller's arena.
 *
 * 5. UNDEFINED — and NAMED FAULTS. Undefined: mutating a value through a
 *    pointer the library returned (returned values are logically `const`; the
 *    header spells them non-`const` for host convenience); using a
 *    returned value after the arena it lives in is reset or freed; calling an
 *    exported function from two threads at once (one library context, one host
 *    thread at a time). NAMED FAULTS (`VELO_ERROR_INVALID_ARGUMENT`, never UB):
 *    calling an export before `<stem>_init` / after `<stem>_fini`; calling one
 *    RE-ENTRANTLY (from a C callback the body reached through `@extern`, or a
 *    signal handler) — the library context carries a busy flag;
 *    passing NULL where a `velo_export_arena_t *` is required; passing a
 *    `velo_export_str_t` — as an argument or as a struct FIELD — with
 *    `len < 0` or with `bytes == NULL && len != 0` (the same two shapes for a
 *    list's `{items, len}`, as an argument, a field, or a list of strings'
 *    element); passing an enum ordinal (as an argument, a field, or a list
 *    element) the declaration does not have; passing a sum whose `tag` is
 *    outside its enum (as an argument, a field, or a list element) — the
 *    converter's `default:` arm latches before anything is allocated, so the
 *    caller's arena is untouched. A `bool` struct FIELD is an
 *    `int64_t` in the mirror and is NORMALISED on input (any non-zero reads as
 *    true); a `bool` list element is a C `bool`.
 *    A re-entrant `<stem>_fini` (from the same callback) is REFUSED too — it
 *    returns without tearing anything down, because the running call's arena
 *    and latch are live — so "a re-entrant call is refused" holds for the boot
 *    pair as well as for the exports.
 *
 * LIMITS (recorded, not solved): the struct converters are recursive C — one
 * frame per level of struct NESTING along a chain of struct pointers (two per
 * level when the chain runs through a List field: the struct's converter
 * calls the list's, which calls the element's; likewise two through a sum
 * field, whose converter calls the variant's — so an `ast` expression tree
 * costs two frames per nesting level), so a chain some hundred
 * thousand structs deep can overflow the host's stack where a velo caller
 * (which shares, and copies nothing) would not. A list's LENGTH adds no
 * depth: its converter walks the elements iteratively from one frame, so a
 * list of any length is bounded only by memory (a `len` no size_t can hold
 * is a graceful VELO_ERROR_OUT_OF_MEMORY, never a wrapped allocation). The
 * identity map is hashed (S2's was a linear scan, O(n^2) in
 * nodes), so a crossing is O(n): a 10^5-element list of structs measures ~10 ms
 * each way, ~40 ms under ASan.
 *
 * Rejected alternatives, so they are not re-proposed: a library-owned "valid
 * until the next call" buffer (a compiler pass holds many results at once);
 * per-value `free` functions (a shared or cyclic graph makes a deep free either
 * leak or double-free without the same src→copy map the copy needs); malloc
 * per value with host `free()` (fragments the hot path).
 *
 * MULTI-CORE: a `--emit-module` / `--emit-lib` unit never boots
 * a cluster — the HOST thread calls the exports and drives the engine it
 * made — so a placed spawn inside an exported task is impossible by
 * construction (velo_lang_cluster_place answers NULL with no cluster, and
 * the spawn runs locally exactly as before S1). `VELO_CORES` is read only by
 * an emitted PROGRAM's velo_cg_run_task (cg_engine.h).
 */
#ifndef VELO_LANG_CGEXPORT_H
#define VELO_LANG_CGEXPORT_H

#include <stdbool.h>
#include <stddef.h> /* NULL — every entry here is NULL-safe; size_t */
#include <stdint.h>
#include <stdlib.h> /* malloc / free — the arena's own block */
#include <string.h> /* memcpy / strlen — the string copy */

#include "velo/arena.h" /* velo_arena_t and the bump allocator under it */
#include "velo/types.h" /* velo_error_code_t */

/**
 * @brief `@align[N]` on a velo struct, carried onto member 0 of its C mirror
 *        in the generated header so a host that allocates one gets the
 *        alignment the velo type promises — `_Alignas` in C11, `alignas` for
 *        a C++ translation unit, where `_Alignas` is not a keyword.
 */
#if defined(__cplusplus)
#define VELO_EXPORT_ALIGNAS(n) alignas(n)
#else
#define VELO_EXPORT_ALIGNAS(n) _Alignas(n)
#endif

/**
 * @brief What an exported call reports back: whether it faulted, and where.
 *
 * `code == VELO_SUCCESS` means the call ran to completion and the function's
 * return value is its result. Anything else means the call FAULTED (an index
 * out of range, a zero divisor, an arena that could not grow); the return
 * value is then the zero value of its type and carries no meaning.
 */
typedef struct velo_export_err {
    /** VELO_SUCCESS, or the fault's code. */
    velo_error_code_t code;
    /** Source file of the fault site, or NULL when the emitter had none. */
    const char *path;
    /** 1-based line of the fault site; 0 = no position was recorded. */
    uint32_t line;
    /** 1-based column of the fault site. */
    uint32_t col;
} velo_export_err_t;

/** @brief Reset @p err to "no fault". NULL-safe — every wrapper's first act. */
static inline void
velo_export_err_clear(velo_export_err_t *err)
{
    if (err == NULL) {
        return;
    }
    err->code = VELO_SUCCESS;
    err->path = NULL;
    err->line = 0;
    err->col = 0;
}

/**
 * @brief Record a fault. NULL-safe (a host that passed NULL wanted no report).
 *
 * @p path / @p line / @p col come from the emitted fault-site table row the
 * thread-local site index selected; a row the emitter could not position has
 * `line == 0`, which a host reports position-lessly.
 */
static inline void
velo_export_err_set(velo_export_err_t *err, velo_error_code_t code,
                    const char *path, uint32_t line, uint32_t col)
{
    if (err == NULL) {
        return;
    }
    err->code = code;
    err->path = path;
    err->line = line;
    err->col = col;
}

/**
 * @brief A string crossing the boundary — a velo `str` or `bytes` (DEC-X-2).
 *
 * `bytes[0..len)` are the bytes (UTF-8 for a `str`; arbitrary, NUL included,
 * for a `bytes`). `len` is the count of bytes, not of characters.
 *
 * OUTPUT (anything an exported function returns): `bytes[len] == '\0'` is
 * GUARANTEED, so the C string idiom works whenever the value cannot contain an
 * embedded NUL; the bytes live in the caller's result arena (rule 2 above).
 * A velo None string and a faulted call both come back as `{"", 0}` — `bytes`
 * is always dereferenceable; the mirror has no separate None state for a
 * string, the same way the language has no optional scalar type.
 *
 * INPUT (anything the host passes): `len` is authoritative; a NUL terminator is
 * NOT required and embedded NULs are preserved. `len` must be >= 0, and `bytes`
 * may be NULL only with `len == 0` (`len < 0` and `bytes == NULL && len != 0`
 * are each a named fault, rule 5).
 */
typedef struct velo_export_str {
    const char *bytes;
    int64_t len;
} velo_export_str_t;

/** @brief The zero value of `velo_export_str_t`: `{"", 0}`. What a faulted
 *  call returns, and the right initialiser for a host's own empty string. */
static inline velo_export_str_t
velo_export_str_empty(void)
{
    velo_export_str_t s;
    s.bytes = "";
    s.len = 0;
    return s;
}

/** @brief View a NUL-terminated C string as a boundary string (no copy; the
 *  caller's bytes are borrowed for the call, rule 1). NULL views as empty. */
static inline velo_export_str_t
velo_export_str_from_cstr(const char *cstr)
{
    velo_export_str_t s;
    s.bytes = cstr != NULL ? cstr : "";
    s.len = cstr != NULL ? (int64_t)strlen(cstr) : 0;
    return s;
}

/**
 * @brief The caller-owned result arena (DEC-X-1): where every by-reference
 *        return is deep-copied, freed or reset by the host all at once.
 *
 * One per host-side lifetime — a request, a compiler pass, a test case.
 * velo_export_arena_create it, hand it to any exported function whose first
 * parameter is `velo_export_arena_t *` (any library's — the type is shared),
 * read the results, then velo_export_arena_reset to drop them all and reuse the
 * arena, or velo_export_arena_destroy it when done. (`create`/`destroy`, the
 * runtime's own pair for "allocates and initialises" / "releases everything":
 * CLAUDE.md's naming policy.)
 *
 * The member is the generated code's, not the host's: a wrapper copies into it
 * and may rewind it to a pre-call mark on a fault (rule 3). A host reads
 * results through the values it was returned, never through the arena.
 */
typedef struct velo_export_arena {
    velo_arena_t velo__arena;
} velo_export_arena_t;

/** @brief Allocate and initialise an empty result arena. NULL on allocation
 *  failure. The caller owns it and ends it with velo_export_arena_destroy. */
static inline velo_export_arena_t *
velo_export_arena_create(void)
{
    velo_export_arena_t *a = (velo_export_arena_t *)malloc(sizeof *a);
    if (a == NULL) {
        return NULL;
    }
    velo_arena_init(&a->velo__arena, 0);
    return a;
}

/** @brief Drop every value in @p a, keeping its memory for reuse (no free, no
 *  malloc). Every pointer the arena handed out is INVALID afterwards.
 * NULL-safe.
 */
static inline void
velo_export_arena_reset(velo_export_arena_t *a)
{
    if (a == NULL) {
        return;
    }
    velo_arena_reset(&a->velo__arena);
}

/** @brief Release @p a and everything in it. NULL-safe. */
static inline void
velo_export_arena_destroy(velo_export_arena_t *a)
{
    if (a == NULL) {
        return;
    }
    velo_arena_fini(&a->velo__arena);
    free(a);
}

/**
 * @brief Copy @p len bytes at @p bytes into @p a as a NUL-terminated boundary
 *        string, writing it to @p out.
 *
 * The OUT-COPY every exported string return goes through (rule 2), and a
 * convenience for a host that wants a string to live as long as the arena.
 * Allocates `len + 1` bytes: the terminator is what makes the output guarantee
 * hold (the internal representation does not promise one).
 *
 * @return false on allocation failure, a NULL @p a, or a malformed input
 *         (`len < 0`, `bytes == NULL` with `len > 0`, or a `len` a 32-bit
 *         `size_t` cannot hold), with @p out set to the zero value `{"", 0}`
 *         so it is never left indeterminate. The caller decides what the
 *         failure means — the generated wrapper validates its inputs first and
 *         so reports a false here as `VELO_ERROR_OUT_OF_MEMORY`, rewinding the
 *         arena (rule 3).
 */
static inline bool
velo_export_str_copy(velo_export_arena_t *a, const char *bytes, int64_t len,
                     velo_export_str_t *out)
{
    *out = velo_export_str_empty();
    if (a == NULL || len < 0 || (bytes == NULL && len > 0) ||
        (uint64_t)len >= (uint64_t)SIZE_MAX) {
        return false;
    }
    char *buf = (char *)velo_arena_alloc(&a->velo__arena, (size_t)len + 1);
    if (buf == NULL) {
        return false;
    }
    if (len > 0) {
        memcpy(buf, bytes, (size_t)len);
    }
    buf[len] = '\0';
    out->bytes = buf;
    out->len = len;
    return true;
}

/* ---------------------------------------------------------------------------
 * THE SHAPE TABLES (design §4)
 * ---------------------------------------------------------------------------
 *
 * Beside every mirror the generated header declares a SHAPE TABLE — a
 * read-only description of the mirror's layout in terms of field KINDS and
 * OFFSETS, never field names' meanings: `extern const velo_export_shape_t
 * <stem>_shape_<Type>;` for a struct and `extern const velo_export_sum_t
 * <stem>_sum_<X>;` for a sum, defined in the unit from the SAME declaration
 * walk that spells the mirror, every offset and size pinned with `offsetof` /
 * `sizeof` on the mirror itself so a table that disagreed with its mirror
 * could not compile. A host needs none of this to call an export; it is what
 * lets a GENERIC reader (velo/lang/exportvalue.h — the compiler's bridge
 * between the VM's `velo_lang_value_t` and a mirror) convert ANY exported
 * value without a per-type converter of its own, which is the whole point:
 * `astvalue.c` stays the one copy of how a `velo_ast_node_t` maps to the
 * curated `ast` structs, and this table carries that mapping to the C mirror
 * without a second marshaller that could drift.
 *
 * The table knows exactly as much as a converter needs: a field's byte
 * offset, its storage width, its kind, and — for a struct pointer, a list or
 * a sum — the shape (or sum table) of what it points at or contains. A LIST
 * field or element is read through `velo_export_list_view_t`, the one layout
 * every `struct <stem>_List_<T>` shares (pinned per list mirror in the unit).
 */

/** @brief What one mirror field (or list element) holds. The STORAGE width is
 *  the field's own `size` (a velo `bool` struct FIELD is an `int64_t`, a bool
 *  list ELEMENT a C `bool`; an enum is its C enum's width), never implied by
 *  the kind. */
typedef enum velo_export_kind {
    VELO_EXPORT_KIND_INT = 0, /**< a velo `int`: `int64_t`. */
    VELO_EXPORT_KIND_FLOAT,   /**< a velo `float`: `double`. */
    VELO_EXPORT_KIND_BOOL,    /**< a velo `bool`: 0 / 1 in `size` bytes. */
    VELO_EXPORT_KIND_ENUM,    /**< a velo enum: its member's ordinal in the
                               *   mirror enum's `size` bytes. */
    VELO_EXPORT_KIND_STR,     /**< a velo `str` / `bytes`: velo_export_str_t
                               *   by value. */
    VELO_EXPORT_KIND_STRUCT,  /**< a non-generic struct: a POINTER to its
                               *   mirror (NULL = None); `sub` is its shape. */
    VELO_EXPORT_KIND_LIST,    /**< a `List[T]`: its list mirror by value;
                               *   `elem_kind` / `elem_size` / `sub` / `sum`
                               *   describe T. Never itself an element. */
    VELO_EXPORT_KIND_SUM      /**< a sum `type X = A | B`: its tagged-union
                               *   mirror by value; `sum` is its table. */
} velo_export_kind_t;

struct velo_export_shape;
struct velo_export_sum;

/** @brief An enum's legal ordinals, for an ENUM field or list element — the
 *  shape-table twin of the enum's `enum_ok` validator in the unit
 *  (cx_export_helper_name): a plain enum admits exactly its members' values
 *  (two members may share one, in a non-`@unique` enum), a `@flags` enum any
 *  subset of its members' bits. A reader refuses what the validator would. */
typedef struct velo_export_enum {
    const char *velo_name; /**< `Color`, or `ast.BinOp`. */
    uint32_t nmembers;
    const int64_t *values; /**< `nmembers` member values, declaration order. */
    bool flags;            /**< `@flags`: any subset of the values' bits. */
} velo_export_enum_t;

/** @brief One field of a mirror struct — or, through `elem_*`, one element of
 *  a list. `offset` / `size` are the generated unit's `offsetof` / `sizeof`
 *  of the mirror's own member. */
typedef struct velo_export_field {
    const char *name;   /**< The velo field name (diagnostics only). */
    uint32_t offset;    /**< `offsetof(struct <stem>_S, <field>)`. */
    uint32_t size;      /**< `sizeof` the member: the scalar's storage width, a
                         *   pointer's, or the by-value list / sum mirror's. */
    uint8_t kind;       /**< A velo_export_kind_t. */
    uint8_t elem_kind;  /**< LIST only: the element's velo_export_kind_t. */
    uint32_t elem_size; /**< LIST only: `sizeof(*items)`. */
    /** STRUCT: the pointee's shape. LIST of STRUCT: the element's. Else NULL.
     */
    const struct velo_export_shape *sub;
    /** SUM: the sum's table. LIST of SUM: the element's. Else NULL. */
    const struct velo_export_sum *sum;
    /** ENUM: the enum's table. LIST of ENUM: the element's. Else NULL. */
    const velo_export_enum_t *enm;
} velo_export_field_t;

/** @brief A mirror struct's layout: its fields in velo DECLARATION order —
 *  the same order a VM struct value stores them in, which is what makes a
 *  positional, kind-driven conversion possible. */
typedef struct velo_export_shape {
    const char *velo_name; /**< `Point`, or `ast.Binary` for an imported
                            *   module's type. */
    uint32_t size;         /**< `sizeof(struct <stem>_S)`. */
    uint32_t align;        /**< `_Alignof(struct <stem>_S)` — carries an
                            *   `@align[N]` to a reader that allocates one. */
    uint32_t nfields;      /**< 0 for a field-less struct (whose mirror holds
                            *   only the ISO C placeholder member). */
    const velo_export_field_t *fields; /**< `nfields` entries, or NULL. */
} velo_export_shape_t;

/** @brief A sum mirror's layout: where its `tag` and `as` members live, and
 *  the variant shapes by PUBLIC tag (`variants[tag - 1]`; tag 0 is None). */
typedef struct velo_export_sum {
    const char *velo_name; /**< `Shape`, or `ast.Expr`. */
    uint32_t size;         /**< `sizeof(struct <stem>_X)`. */
    uint32_t tag_offset;   /**< `offsetof(struct <stem>_X, tag)`. */
    uint32_t tag_size;     /**< `sizeof` the tag enum member. */
    uint32_t as_offset;    /**< `offsetof(struct <stem>_X, as)`: the union of
                            *   variant POINTERS, one pointer wide. */
    uint32_t nvariants;
    const velo_export_shape_t *const *variants; /**< `nvariants` entries. */
} velo_export_sum_t;

/** @brief The layout every `struct <stem>_List_<T>` shares: `items` then
 *  `len`. The generated unit pins each list mirror against it, so a
 *  shape-driven reader may view any list mirror through this type. */
typedef struct velo_export_list_view {
    void *items;
    int64_t len;
} velo_export_list_view_t;

#endif /* VELO_LANG_CGEXPORT_H */
