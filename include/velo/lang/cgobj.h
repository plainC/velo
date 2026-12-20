/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cgobj.h
 * @brief The C backend's fixed, ARENA-BACKED codegen runtime.
 *
 * The companion to velo/lang/cgrt.h (which holds the arena-free scalar / range
 * support). This header holds the codegen runtime that allocates out of the
 * task's OWN arena (an emitted task embeds a velo_arena_t that lives until the
 * task ends, not the scheduler's per-slice scratch arena; a loop-iteration or
 * generator-instance scope trims it with velo_arena_mark/_rewind): the
 * immutable native string type velo_cgstr, the native
 * List[int] (velo_list_i64, reused as insertion-ordered Set[int] storage), the
 * native Dict[str,int] (velo_cgdict) and Dict[int,int] (velo_cgdict_ii), and
 * the double<->slot bit-pun a float list/dict element round-trips through.
 * Like cgrt.h these are fixed, program-independent `static inline` functions
 * the generated C `#include`s instead of expanding inline, so the definitions
 * live once in a real compiled + tidied header while the compiler still inlines
 * them.
 *
 * The builtins mirror native.c byte-for-byte so both backends agree; the
 * checked accessors (a list/dict getter, string ord/chr/index, str<->int/float
 * parse) latch a first-wins runtime error (yielding a safe empty string / 0) on
 * a bad index, a missing key, or a bad parse. Each container grows its arena
 * buffer geometrically (the old buffer is left for the arena's next rewind, or
 * its task's end, to reclaim; a list body avoids that where it can,
 * velo_arena_grow_last).
 *
 * RUNNING OUT OF ARENA MEMORY IS A FAULT, AND A FAULT IS FATAL. Every
 * allocation here goes through velo_cgalloc, which NULL-checks the arena and
 * latches VELO_ERROR_OUT_OF_MEMORY — the same code the VM reports for the same
 * condition — so the emitted fault edge ends the task at the current statement
 * and the host prints `velo: <path>:<line>:<col>: runtime error`. It is not an
 * error VALUE: no signature grows a `! E`, nothing catches it, and a program
 * cannot recover from it. That is the deliberate contract, not an omission —
 * the alternative, threading a fallible latch through every copy helper, buys
 * a recovery path no `domain.velo` program can express. Writing through the
 * NULL (SIGSEGV) would be worse than either.
 *
 * Boxing-free: it pulls in velo/arena.h + velo/types.h, never the boxed
 * value.h, so the generated C never sees velo_lang_value_t.
 */
#ifndef VELO_LANG_CGOBJ_H
#define VELO_LANG_CGOBJ_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"          /* velo_arena_t + velo_arena_alloc */
#include "velo/exit_restore.h"   /* velo_exit_restore_run before _Exit */
#include "velo/lang/bytesrepr.h" /* print(bytes): the shared b"…" repr */
#include "velo/lang/cgkeyed.h" /* velo_list_i64/velo_cgdict_ii, the keyed probe,
                                  the float slot rule */
#include "velo/lang/cgkeyed_bulk.h" /* the Set algebra (velo_cgset_bulk) */
#include "velo/lang/cgrt.h"     /* velo_cgerr_latch (the OOM fault channel) */
#include "velo/lang/cgstr.h"    /* velo_cgstr + the shared string span core */
#include "velo/lang/cgstruct.h" /* the derived dunders */
#include "velo/lang/fault_print.h" /* velo_lang_fault_print (velo_cgalloc_die) */
#include "velo/lang/faultmsg.h" /* velo_lang_fault_kind_t (velo_cgfault_kind) */
#include "velo/lang/formatlang.h" /* velo_lang_float_shortest_repr */
#include "velo/lang/int_ops.h" /* velo_lang_slice_bounds + the str-key hash */
#include "velo/lang/utf8.h"    /* char() validate + str(char) encode */
#include "velo/types.h"        /* velo_error_code_t */

/**
 * THE UNBOUND ARM of the two checked allocations below: report and stop.
 *
 * Reached only when an OOM has no latch to ride — the running task carries no
 * `velo__status`, so the emitter wrote no fault edge for it and returning would
 * let the host print the program's zero result with exit 0. That silent wrong
 * answer is the one outcome worse than the crash this whole slice replaces, so
 * the process ends here instead: the position-less report (a unit with no fault
 * edge has no fault-site table either) and a non-zero status, no signal.
 *
 * ONE copy, called from both wrappers, so the message text cannot drift — and
 * so the ~35 emitted call sites inline only the two-instruction test, not this.
 */
static inline void
velo_cgalloc_die(void)
{
    /* The message half: a position-less report has no
     * fault-site table to name a line from, but it CAN say what happened —
     * through the VM's own renderer and the VM's own OOM row,
     * so neither the shape nor the wording has a second copy. */
    char velo__msg[VELO_CG_FAULT_MSG_MAX];
    velo_lang_fault_print(stderr, NULL, 0, 0,
                          velo_cgoom_text(velo__msg, sizeof velo__msg));
    /* Flush every stream BEFORE _Exit, which runs no atexit handler: whatever
     * the program already printed is its real output and must not be lost.
     * _Exit rather than exit because other scheduler threads may be mid-slice,
     * and an atexit walk racing them is a hang where this needs a report. */
    fflush(NULL);
    velo_exit_restore_run();
    _Exit(1);
}

/**
 * The ONE checked arena allocation for the generated-code runtime — see the
 * fatal-by-design paragraph at the top of this file.
 *
 * On success it is `velo_arena_alloc` plus one perfectly-predicted branch. On
 * failure it latches VELO_ERROR_OUT_OF_MEMORY on the running task's latch and
 * returns NULL, and every caller in this header (and in cgfile.h / cgsock.h)
 * returns immediately with an EMPTY value of its own type rather than writing
 * through the NULL. The emitted fault edge then ends the task at the statement
 * that was running, which is what positions the report. With no latch bound it
 * does not return at all — see velo_cgalloc_die.
 */
static inline void *
velo_cgalloc(velo_arena_t *velo__arena, size_t velo__n)
{
    void *velo__p = velo_arena_alloc(velo__arena, velo__n);
    if (velo__p == NULL &&
        !velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM)) {
        velo_cgalloc_die();
    }
    return velo__p;
}

/** The ARENA growth rule of a derived `__str__`'s buffer (cgstruct.h's
 *  velo_cgstruct_sb): a fresh bump of @p velo__newcap bytes (the old block is
 *  abandoned in the arena, as every grown native buffer is) carrying the old
 *  bytes; @p velo__ctx is the arena. An OOM takes velo_cgalloc's own arm (the
 *  latch, or velo_cgalloc_die) and returns NULL, which the buffer latches. */
static inline void *
velo_cgstruct_sb_grow_arena(void *velo__ctx, void *velo__old,
                            size_t velo__oldcap, size_t velo__newcap)
{
    void *velo__nb = velo_cgalloc((velo_arena_t *)velo__ctx, velo__newcap);
    if (velo__nb != NULL && velo__old != NULL) {
        memcpy(velo__nb, velo__old, velo__oldcap);
    }
    return velo__nb;
}

/** velo_cgalloc for an over-aligned request (`@align[N]` on a struct): the same
 *  latch, the same unbound arm (velo_cgalloc_die), the aligned bump underneath.
 */
static inline void *
velo_cgalloc_aligned(velo_arena_t *velo__arena, size_t velo__n, size_t velo__a)
{
    void *velo__p = velo_arena_alloc_aligned(velo__arena, velo__n, velo__a);
    if (velo__p == NULL &&
        !velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM)) {
        velo_cgalloc_die();
    }
    return velo__p;
}

/** `x.copy()` of a struct: the SHALLOW copy -- a fresh record of
 *  @p velo__n bytes whose members (an inner list, struct or dict pointer, a
 *  str) are the SAME objects as the original's. @p velo__a is the struct's
 *  requested alignment (0 = the arena's natural one, the cx_struct_alloc
 *  rule). A None (NULL) struct copies to itself; an OOM latches in
 *  velo_cgalloc and answers NULL, which the statement's fault edge ends before
 *  it is read (the struct constructor's posture). */
static inline void *
velo_cgstruct_shallow(velo_arena_t *velo__arena, const void *velo__src,
                      size_t velo__n, size_t velo__a)
{
    if (velo__src == NULL) {
        return NULL;
    }
    void *velo__p = velo__a == 0
                        ? velo_cgalloc(velo__arena, velo__n)
                        : velo_cgalloc_aligned(velo__arena, velo__n, velo__a);
    if (velo__p != NULL) {
        memcpy(velo__p, velo__src, velo__n);
    }
    return velo__p;
}

/* velo_cg_f64_to_slot / velo_cg_slot_to_f64 -- a float's slot rule -- live in
 * velo/lang/cgkeyed.h, shared with the VM's dict value column. */

/* THE FAULTED-READ RULE -- ONE rule for every helper below.
 *
 * A fallible container read (a list/dict index, pop) that FAULTS latches
 * *velo__err and returns the slot 0; the C that reads the value back casts
 * that 0 to its pointer type. A NULL container can therefore appear in the
 * SAME expression as the faulted read, before the fault edge runs
 * (`len(d["missing"])`, `1 in d["missing"]`, a slice, a str method, a
 * spawn argument, a helper's argument): any helper -- or an
 * inline `->velo__len` -- that dereferences it is a SIGSEGV where the VM
 * reports the fault.
 *
 * The rule is enforced at the ONE place the NULL is born, not once per
 * helper: velo_cg_slot_guard (below) hands the read back as that type's FAULT
 * VALUE -- the empty velo_cg_oom_* singleton of its container type (never
 * written: see the roll-call under velo_cg_oom_list) -- whenever *velo__err is
 * set, and the slot unchanged otherwise (a legitimate None / nullable slot is
 * untouched). lower_fallible_slot_read (codegen_seq.c) is the single emitter
 * site; a new fallible read goes through it. The helpers below therefore never
 * see a NULL container from a faulted read, and need no per-helper NULL test
 * (the getters' own `velo__l == NULL` arms, stay as a purely
 * defensive second line). A STRUCT read stays a typed NULL: every struct
 * consumer NULL-guards already (velo_cgnullchk, the `!= NULL ?` field read). */

/* A heterogeneous-tuple element rides its container slot as an arena-minted
 * CELL (LG-S2's precedent for a sum/protocol element): a container's int64
 * slot holds a POINTER to the by-value tuple shape, read back by casting the
 * slot and dereferencing it. Every other slot ctype tolerates a fallible
 * get()'s 0-on-failure return — a float bit-reinterprets it as 0.0, a
 * by-pointer scalar/struct just becomes a NULL nobody dereferences before the
 * fault edge leaves — but a tuple's read is a DEREF, so 0 is a NULL deref,
 * not a harmless placeholder (the codegen.c comment beside
 * velo_cglist_i64_pop names the general rule this is the one exception to).
 *
 * @p velo__slot is a fallible get()'s return (a list/dict index, or pop()) —
 * already evaluated as this call's own argument, so *velo__err reflects
 * THIS read by the time the body below runs (C guarantees every argument is
 * fully evaluated before the call). On success, hand the real slot back
 * unchanged; on failure, hand back @p velo__zero instead — the caller's own
 * `&(T){0}` compound literal, a real, addressable, already-zero-initialised
 * T the caller may safely cast-and-deref in its place. This never
 * dereferences either pointer itself, so it needs no T-shaped instantiation
 * (unlike velo_cgproto_slot_get, one generic function serves every tuple
 * shape) and, being an ordinary function call, composes anywhere an
 * expression may appear — a statement's RHS, a loop condition, a match
 * scrutinee, a spawn argument — with no statement-scoped temp to declare. */
static inline int64_t
velo_cg_slot_guard(int64_t velo__slot, const velo_error_code_t *velo__err,
                   void *velo__zero)
{
    return *velo__err == VELO_SUCCESS ? velo__slot : (int64_t)velo__zero;
}

/* velo_list_i64 (and velo_cgdict_ii) live in velo/lang/cgkeyed.h -- the
 * keyed-container library both backends share -- since a STRUCT
 * set is a velo_list_i64 whose hash and index columns are live. */

/* THE OOM VALUES: what an allocating helper returns once velo_cgalloc has
 * latched. They exist so a failed allocation never propagates a NULL into the
 * NEXT helper in the same statement — a length read on the way to the fault
 * edge finds 0 and an index finds nothing, both of which are already
 * bounds-checked paths.
 *
 * EMPTY AND NEVER WRITTEN, and that is an invariant a new helper can break, so
 * here is the full roll-call of WRITERS to check against:
 *   - the constructors (velo_cglist_i64_new, velo_cgstr_lit/_dup/_concat/…,
 *     velo_cgdict_new, velo_cgdict_ii_new) write only into a FRESH allocation
 *     they just checked — they never receive one of these;
 *   - velo_cglist_i64_append, velo_cglist_i64_append_hashed,
 *     velo_cgset_add, velo_cgset_str_add, velo_cgdict_set, velo_cgdict_ii_set,
 *     velo_cgkeyed_set_add and velo_cgkeyed_dict_set CAN receive one, and
 *     each refuses it by pointer identity;
 *   - velo_cglist_i64_pop, velo_cgset_remove, velo_cgset_str_remove and
 *     velo_cgkeyed_set_remove mutate but are total at len == 0: they latch
 *     (the keyed ones report MISSING -- an empty body has no index) and
 *     write nothing; so do the pop, popitem, discard and clear helpers of
 *     cgdictops.h (velo_cgset_pop, velo_cgkeyed_set_discard,
 *     velo_cgkeyed_dict_pop, velo_cgdict*_pop/_popitem/_clear): an empty
 *     body returns MISSING or skips the clear;
 *   - the emitted `xs[i] op= v` / `d[k] op= v` paths are bounds-/find-guarded,
 *     so a len == 0 object is never stored into.
 * The identity guards are not belt-and-braces: a later, SMALLER allocation in
 * the same statement can still succeed, and a write would then hang arena
 * storage off a program-lifetime object — storage a different task's
 * velo_arena_fini frees underneath it. */
static velo_list_i64 velo_cg_oom_list = {(int64_t *)0, 0, 0, (int64_t *)0,
                                         (int64_t *)0, 0};

static inline velo_list_i64 *
velo_cglist_i64_new(velo_arena_t *velo__arena, const int64_t *velo__src,
                    int64_t velo__n)
{
    velo_list_i64 *velo__l = velo_cgalloc(velo__arena, sizeof *velo__l);
    if (velo__l == NULL) {
        return &velo_cg_oom_list;
    }
    velo__l->velo__len = velo__n;
    velo__l->velo__cap = velo__n;
    velo__l->velo__hashes = (int64_t *)0;
    velo__l->velo__index = (int64_t *)0;
    velo__l->velo__index_cap = 0;
    velo__l->velo__items =
        velo__n > 0
            ? velo_cgalloc(velo__arena, (size_t)velo__n * sizeof(int64_t))
            : (int64_t *)0;
    if (velo__n > 0 && velo__l->velo__items == NULL) {
        return &velo_cg_oom_list;
    }
    velo_cglist_walk(velo__l->velo__items, velo__src, 0, velo__n, 1);
    return velo__l;
}
static inline int64_t
velo_cglist_i64_get(velo_list_i64 *velo__l, int64_t velo__i,
                    velo_error_code_t *velo__err)
{
    int64_t velo__v;
    /* A NULL container is the zero default of an earlier FAULTED read in the
     * same expression (`a[5][0]`: the outer read latched and returned 0);
     * the fault is already latched, first-wins -- never dereference it. */
    if (velo__l == NULL) {
        return 0;
    }
    if (!velo_cglist_get_slot(velo__l, velo__i, &velo__v)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_INDEX_RANGE);
        return 0;
    }
    return velo__v;
}

/* xs.pop(): return the last element's slot and shrink the list. An empty
 * list latches the fault and returns 0 (the caller's read-back of a zero
 * slot is never observed — the latch short-circuits every later op — EXCEPT
 * a heterogeneous-tuple element, whose read-back is a DEREF of the slot
 * rather than a harmless reinterpret; that caller routes the 0 through
 * velo_cg_slot_guard above instead of reading it back raw). */
static inline int64_t
velo_cglist_i64_pop(velo_list_i64 *velo__l, velo_error_code_t *velo__err)
{
    int64_t velo__v;
    if (*velo__err != VELO_SUCCESS) {
        return 0; /* a fault is already latched: the list stays as it is */
    }
    if (!velo_cglist_pop_slot(velo__l, &velo__v)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_LIST_POP_EMPTY);
        return 0;
    }
    return velo__v;
}
static inline void
velo_cglist_i64_append(velo_arena_t *velo__arena, velo_list_i64 *velo__l,
                       int64_t velo__v)
{
    if (velo__l == &velo_cg_oom_list) {
        return; /* the shared OOM value is never written — see its comment */
    }
    if (velo__l->velo__len >= velo__l->velo__cap) {
        int64_t velo__nc = velo_cglist_next_cap(velo__l->velo__cap);
        /* The body may move: a reader goes through the header each time, and
         * the renderer, which crosses user code, re-reads it per element. */
        int64_t *velo__ni =
            velo_arena_grow_last(velo__arena, velo__l->velo__items,
                                 (size_t)velo__l->velo__cap * sizeof(int64_t),
                                 (size_t)velo__nc * sizeof(int64_t));
        if (velo__ni == NULL) {
            velo__ni =
                velo_cgalloc(velo__arena, (size_t)velo__nc * sizeof(int64_t));
            if (velo__ni == NULL) {
                return;
            }
            if (velo__l->velo__len > 0) {
                memcpy(velo__ni, velo__l->velo__items,
                       (size_t)velo__l->velo__len * sizeof(int64_t));
            }
        }
        velo__l->velo__items = velo__ni;
        velo__l->velo__cap = velo__nc;
    }
    velo__l->velo__items[velo__l->velo__len++] = velo__v;
}
/* xs.insert(i, v): append, then rotate the new slot to the clamped position
 * (velo_cglist_insert_pos). An append that latched OOM left the length alone,
 * so nothing rotates. */
static inline void
velo_cglist_i64_insert(velo_arena_t *velo__arena, velo_list_i64 *velo__l,
                       int64_t velo__i, int64_t velo__v)
{
    if (velo__l == &velo_cg_oom_list) {
        return; /* the shared OOM value is never written — see its comment */
    }
    int64_t velo__n = velo__l->velo__len;
    velo_cglist_i64_append(velo__arena, velo__l, velo__v);
    if (velo__l->velo__len != velo__n) {
        velo_cglist_rotate_last_to(velo__l,
                                   velo_cglist_insert_pos(velo__n, velo__i));
    }
}
/* xs.extend(ys): append each of ys's slots as of the call (its length read
 * once, so `xs.extend(xs)` doubles xs), re-reading ys's body per slot since
 * an append may move it when ys is xs. A raw slot copy: a by-pointer element
 * aliases, as Python's does, and a minted cell (a tuple or a sum/protocol
 * element) is never written in place, so sharing one is safe. Stops at the
 * first append that latched OOM. */
static inline void
velo_cglist_i64_extend(velo_arena_t *velo__arena, velo_list_i64 *velo__l,
                       const velo_list_i64 *velo__src)
{
    if (velo__l == &velo_cg_oom_list) {
        return; /* the shared OOM value is never written — see its comment */
    }
    int64_t velo__n = velo__src->velo__len;
    for (int64_t velo__k = 0; velo__k < velo__n; velo__k++) {
        int64_t velo__before = velo__l->velo__len;
        velo_cglist_i64_append(velo__arena, velo__l,
                               velo__src->velo__items[velo__k]);
        if (velo__l->velo__len == velo__before) {
            return;
        }
    }
}
/* Raise a keyed operation's OOM in the emitted C's contract (DEC-412-13):
 * latch VELO_ERROR_OUT_OF_MEMORY with its fault kind on the running task, or
 * -- no latch bound -- report and stop (velo_cgalloc_die), exactly as
 * velo_cgalloc does for every other arena allocation here. */
static inline void
velo_cgkeyed_raise_oom(void)
{
    if (!velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM)) {
        velo_cgalloc_die();
    }
}

/* Append @p velo__v with its CACHED hash @p velo__h to a keyed (struct) set
 * WITHOUT a probe -- the crossing copy's per-element step: the source's
 * members are distinct, so nothing is compared and no dunder runs. The shared
 * grower (velo_cgkeyed_append_hashed) keeps the index current. Refuses the
 * shared OOM value, as velo_cglist_i64_append does. */
static inline void
velo_cglist_i64_append_hashed(velo_arena_t *velo__arena, velo_list_i64 *velo__l,
                              int64_t velo__v, int64_t velo__h)
{
    if (velo__l == &velo_cg_oom_list) {
        return; /* the shared OOM value is never written — see its comment */
    }
    if (velo_cgkeyed_append_hashed(velo__arena, velo__l, velo__v, velo__h,
                                   (velo_cgkeyed_col *)0) == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}

/* THE NATIVE KEYED WRAPPERS: a Set[<S>] / Dict[<S>, V]
 * operation is the shared probe in velo/lang/cgkeyed.h under the emitted
 * C's own contract. Each stops at a fault already latched in @p velo__err
 * (a dunder that faulted, or one latched by an argument) rather than run the
 * next dunder on a zero default; a dunder fault inside the probe is already
 * in @p velo__err (the per-struct trampolines latch through it); an OOM is
 * raised through velo_cgkeyed_raise_oom. The per-struct helpers the emitter
 * writes (velo_cgset_<S>_* / velo_cgdict_<S>_*) build the ops record from the
 * struct's __hash__/__eq__ and call these. */
static inline bool
velo_cgkeyed_set_contains(velo_list_i64 *velo__s, int64_t velo__q,
                          const velo_cgkeyed_ops *velo__o,
                          // uniform latch signature across the emitted runtime
                          // family; siblings write it
                          // NOLINTNEXTLINE(readability-non-const-parameter)
                          velo_error_code_t *velo__err)
{
    int64_t velo__at = -1;
    if (*velo__err != VELO_SUCCESS) {
        return false;
    }
    return velo_cgkeyed_find(velo__s, velo__q, velo__o, &velo__at) ==
               VELO_CGKEYED_OK &&
           velo__at >= 0;
}
static inline void
velo_cgkeyed_set_add(velo_arena_t *velo__arena, velo_list_i64 *velo__s,
                     int64_t velo__q, const velo_cgkeyed_ops *velo__o,
                     // uniform latch signature across the emitted runtime
                     // family; siblings write it
                     // NOLINTNEXTLINE(readability-non-const-parameter)
                     velo_error_code_t *velo__err)
{
    int64_t velo__at = -1;
    if (*velo__err != VELO_SUCCESS || velo__s == &velo_cg_oom_list) {
        return; /* the shared OOM value is never written — see its comment */
    }
    if (velo_cgkeyed_add(velo__arena, velo__s, velo__q, velo__o,
                         (velo_cgkeyed_col *)0,
                         &velo__at) == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}
/* s.remove(x): a miss latches VELO_LANG_FAULT_SET_REMOVE_MISSING, as the
 * VM's remove() faults. */
static inline bool
velo_cgkeyed_set_remove(velo_list_i64 *velo__s, int64_t velo__q,
                        const velo_cgkeyed_ops *velo__o,
                        velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS) {
        return false;
    }
    velo_cgkeyed_rc velo__rc =
        velo_cgkeyed_remove(velo__s, velo__q, velo__o, (velo_cgkeyed_col *)0);
    if (velo__rc == VELO_CGKEYED_MISSING) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SET_REMOVE_MISSING);
    }
    return velo__rc == VELO_CGKEYED_OK;
}

static inline velo_list_i64 *
velo_cglist_i64_slice(velo_arena_t *velo__arena, velo_list_i64 *velo__l,
                      int velo__has_lo, int64_t velo__lo_in, int velo__has_hi,
                      int64_t velo__hi_in)
{
    int64_t velo__lo;
    int64_t velo__hi;
    velo_lang_slice_bounds(velo__l->velo__len, velo__has_lo, velo__lo_in,
                           velo__has_hi, velo__hi_in, 1, &velo__lo, &velo__hi);
    int64_t velo__n = velo_lang_slice_count(velo__lo, velo__hi, 1);
    /* A shallow slot copy — an int64 element, or a by-pointer element's
     * pointer, exactly as the VM copies the element values. */
    return velo_cglist_i64_new(velo__arena, velo__l->velo__items + velo__lo,
                               velo__n);
}

/* `xs[a:b:c]` with a STEP — a fresh int list over a
 * strided walk of the normalised range. Unlike the no-step form above, this
 * one threads `velo__err`: a DYNAMIC zero step (a runtime value, never a
 * literal — the checker rejects a literal zero at compile time) faults,
 * mirroring range()'s own zero-step check. Kept as a SEPARATE function
 * (rather than an always-has-step signature) so a program with only ordinary,
 * never-faulting slices does not have to thread a latch it never needs. */
static inline velo_list_i64 *
velo_cglist_i64_slice_step(velo_arena_t *velo__arena, velo_list_i64 *velo__l,
                           int velo__has_lo, int64_t velo__lo_in,
                           int velo__has_hi, int64_t velo__hi_in,
                           int64_t velo__step, velo_error_code_t *velo__err)
{
    if (velo__step == 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SLICE_STEP_ZERO);
        return velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    }
    int64_t velo__lo;
    int64_t velo__hi;
    velo_lang_slice_bounds(velo__l->velo__len, velo__has_lo, velo__lo_in,
                           velo__has_hi, velo__hi_in, velo__step, &velo__lo,
                           &velo__hi);
    int64_t velo__n = velo_lang_slice_count(velo__lo, velo__hi, velo__step);
    velo_list_i64 *velo__r = velo_cgalloc(velo__arena, sizeof *velo__r);
    if (velo__r == NULL) {
        return &velo_cg_oom_list;
    }
    velo__r->velo__len = velo__n;
    velo__r->velo__cap = velo__n;
    velo__r->velo__hashes = (int64_t *)0;
    velo__r->velo__index = (int64_t *)0;
    velo__r->velo__index_cap = 0;
    velo__r->velo__items =
        velo__n > 0
            ? velo_cgalloc(velo__arena, (size_t)velo__n * sizeof(int64_t))
            : (int64_t *)0;
    if (velo__n > 0 && velo__r->velo__items == NULL) {
        return &velo_cg_oom_list;
    }
    velo_cglist_walk(velo__r->velo__items, velo__l->velo__items, velo__lo,
                     velo__n, velo__step);
    return velo__r;
}

/* `x in xs` for a List[int]/List[bool]/List[enum]: a LINEAR scan by the raw
 * int64 slot -- a LIST's membership. (The name is historical: a Set[int] is a
 * keyed body and probes with velo_cgset_i64_contains.) */
static inline bool
velo_cgset_contains(velo_list_i64 *velo__s, int64_t velo__v)
{
    return velo_cglist_contains_slot(velo__s, velo__v); /* the shared core */
}

/* Float MEMBERSHIP compares by VALUE (velo_cg_slot_to_f64 + IEEE ==): the
 * raw int64-slot compare velo_cgset_contains does would diverge from the VM
 * on +0.0 == -0.0 (bit-distinct, value-equal) and treat two NaN bit patterns
 * as equal where IEEE says nothing equals NaN. The same posture the
 * float-valued container == helpers took. */
static inline bool
velo_cgset_f64_contains(velo_list_i64 *velo__s, double velo__v)
{
    return velo_cglist_f64_contains(velo__s, velo__v); /* the shared core */
}
/* THE NATIVE INT-KEYED SET: a Set[int]/Set[bool]/Set[enum]/
 * Set[char] is a keyed body (velo/lang/cgkeyed.h) probed by the SAME
 * open-addressing probe and int-key rules (velo_cgkeyed_int_ops) the VM's
 * scalar sets run -- O(1) membership, where it was a linear scan. Every
 * writer of a Set[int] body goes through these (add, new, remove, dup), so
 * its hash and index columns stay current; a LIST never does (its
 * velo__hashes stays NULL). The int rules never fault, so only OOM is
 * raised, through velo_cgkeyed_raise_oom. */
static inline bool
velo_cgset_i64_contains(velo_list_i64 *velo__s, int64_t velo__v)
{
    int64_t velo__at = -1;
    return velo_cgkeyed_find(velo__s, velo__v, velo_cgkeyed_int_ops(),
                             &velo__at) == VELO_CGKEYED_OK &&
           velo__at >= 0;
}
static inline void
velo_cgset_add(velo_arena_t *velo__arena, velo_list_i64 *velo__s,
               int64_t velo__v)
{
    int64_t velo__at = -1;
    if (velo__s == &velo_cg_oom_list) {
        return; /* the shared OOM value is never written — see its comment */
    }
    if (velo_cgkeyed_add(velo__arena, velo__s, velo__v, velo_cgkeyed_int_ops(),
                         (velo_cgkeyed_col *)0,
                         &velo__at) == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}

/* List (List[int]/List[bool]) structural equality: same length, element-wise.
 */
static inline bool
velo_cglist_i64_eq(velo_list_i64 *velo__a, velo_list_i64 *velo__b)
{
    return velo_cglist_slots_eq(velo__a, velo__b); /* the shared core */
}

/* Set (Set[int]) equality: same size + every element of a present in b. */
static inline bool
velo_cgset_eq(velo_list_i64 *velo__a, velo_list_i64 *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        if (!velo_cgset_i64_contains(velo__b, velo__a->velo__items[velo__k])) {
            return false;
        }
    }
    return true;
}
static inline velo_list_i64 *
velo_cgset_new(velo_arena_t *velo__arena, const int64_t *velo__src,
               int64_t velo__n)
{
    velo_list_i64 *velo__s =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    for (int64_t velo__k = 0; velo__k < velo__n; velo__k++) {
        velo_cgset_add(velo__arena, velo__s, velo__src[velo__k]);
    }
    return velo__s;
}

/* `set(xs)` of a List[int]/bool/enum/char: the list's slots
 * added in order, so a duplicate keeps its FIRST position (the VM's
 * SET_FROM_LIST order). The list is read at the moment of the call and the set
 * shares nothing with it. */
static inline velo_list_i64 *
velo_cgset_from_list(velo_arena_t *velo__arena, const velo_list_i64 *velo__src)
{
    velo_list_i64 *velo__s =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    if (velo__src == NULL) {
        return velo__s; /* a faulted argument: the fault edge ends the task */
    }
    for (int64_t velo__k = 0; velo__k < velo__src->velo__len; velo__k++) {
        velo_cgset_add(velo__arena, velo__s, velo__src->velo__items[velo__k]);
    }
    return velo__s;
}

/** The empty string an allocating str helper returns after an OOM latch —
 *  the velo_cg_oom_list of the string world (see its comment). */
static velo_cgstr velo_cg_oom_str = {"", 0};

static inline velo_cgstr *
velo_cgstr_lit(velo_arena_t *velo__arena, const char *velo__src,
               int64_t velo__n)
{
    velo_cgstr *velo__s = velo_cgalloc(velo__arena, sizeof *velo__s);
    if (velo__s == NULL) {
        return &velo_cg_oom_str;
    }
    velo__s->velo__bytes = velo__src;
    velo__s->velo__len = velo__n;
    return velo__s;
}
/* `hash(s)` of a native string — THE str / bytes hash of its bytes
 * (velo_lang_hash_bytes, matching nat_hash). A single-argument wrapper so the
 * emitter evaluates the string expression ONCE (bytes + len come from the one
 * pointer). */
static inline int64_t
velo_cghash_str(const velo_cgstr *velo__s)
{
    return velo_lang_hash_bytes(velo__s->velo__bytes,
                                (size_t)velo__s->velo__len);
}
/* Deep-copy a string into @p arena: a fresh header AND a fresh byte buffer, so
 * the copy shares no storage with the source. Unlike velo_cgstr_lit (which
 * ALIASES its bytes), this is what a value must use to cross a task boundary —
 * the source arena is freed underneath it. NULL-safe (a nullable str is None).
 */
static inline velo_cgstr *
velo_cgstr_dup(velo_arena_t *velo__arena, const velo_cgstr *velo__s)
{
    if (velo__s == NULL) {
        return NULL;
    }
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__s->velo__len + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    if (velo__s->velo__len > 0) {
        memcpy(velo__buf, velo__s->velo__bytes, (size_t)velo__s->velo__len);
    }
    velo__buf[velo__s->velo__len] = '\0';
    velo_cgstr *velo__r = velo_cgalloc(velo__arena, sizeof *velo__r);
    if (velo__r == NULL) {
        return &velo_cg_oom_str;
    }
    velo__r->velo__bytes = velo__buf;
    velo__r->velo__len = velo__s->velo__len;
    return velo__r;
}
/* A latched operand (the sentinel a faulted or out-of-memory producer
 * returns) gives the sentinel back, copying nothing: a recursion that faults
 * deep down unwinds through its concatenations in linear, not quadratic,
 * memory. */
static inline velo_cgstr *
velo_cgstr_concat(velo_arena_t *velo__arena, velo_cgstr *velo__x,
                  velo_cgstr *velo__y)
{
    if (velo__x == &velo_cg_oom_str || velo__y == &velo_cg_oom_str) {
        return &velo_cg_oom_str;
    }
    int64_t velo__n = velo__x->velo__len + velo__y->velo__len;
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    if (velo__x->velo__len > 0) {
        memcpy(velo__buf, velo__x->velo__bytes, (size_t)velo__x->velo__len);
    }
    if (velo__y->velo__len > 0) {
        memcpy(velo__buf + velo__x->velo__len, velo__y->velo__bytes,
               (size_t)velo__y->velo__len);
    }
    velo__buf[velo__n] = '\0';
    velo_cgstr *velo__s = velo_cgalloc(velo__arena, sizeof *velo__s);
    if (velo__s == NULL) {
        return &velo_cg_oom_str;
    }
    velo__s->velo__bytes = velo__buf;
    velo__s->velo__len = velo__n;
    return velo__s;
}
/* `s * n`: a count of 0 or below gives "". A result that does not fit takes the
 * allocation failure's own edge, as velo_lang_string_repeat answers on the VM.
 */
static inline velo_cgstr *
velo_cgstr_repeat(velo_arena_t *velo__arena, velo_cgstr *velo__x,
                  int64_t velo__count)
{
    int64_t velo__len = velo__x->velo__len;
    int64_t velo__c = velo__count > 0 ? velo__count : 0;
    if (!velo_lang_repeat_fits(velo__len, velo__c)) {
        if (!velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY,
                                   VELO_LANG_FAULT_OOM)) {
            velo_cgalloc_die();
        }
        return &velo_cg_oom_str;
    }
    int64_t velo__n = velo__len * velo__c;
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    for (int64_t velo__k = 0; velo__k < velo__c && velo__len > 0; velo__k++) {
        memcpy(velo__buf + velo__k * velo__len, velo__x->velo__bytes,
               (size_t)velo__len);
    }
    velo__buf[velo__n] = '\0';
    velo_cgstr *velo__s = velo_cgalloc(velo__arena, sizeof *velo__s);
    if (velo__s == NULL) {
        return &velo_cg_oom_str;
    }
    velo__s->velo__bytes = velo__buf;
    velo__s->velo__len = velo__n;
    return velo__s;
}
/* THE APPEND of `s = s + piece`: the value velo_cgstr_concat gives, on a buffer
 * consecutive appends share, so a run of them copies linearly.
 *
 * A str is its `len` bytes and no more. An append writes only PAST the end of
 * @p velo__x, into the arena's open tail, and only when @p velo__x ends exactly
 * where the tail starts. The tail moves on with the write, so of all the
 * strings over one buffer just one can extend it; any alias, slice or older
 * value keeps its bytes, and a second append to it copies. Nothing about who
 * else holds @p velo__x matters, so no uniqueness has to be known.
 *
 * The first append onto a string copies exactly, as concat would (a string
 * the tail keeps being stolen from pays nothing more); an append that finds
 * the tail full doubles. The bytes past an old string's end stop being NUL, so
 * a C reader goes through velo_cgstr_cstr. */
static inline velo_cgstr *
velo_cgstr_append(velo_arena_t *velo__arena, velo_cgstr *velo__x,
                  velo_cgstr *velo__y)
{
    int64_t velo__n = velo__x->velo__len + velo__y->velo__len;
    const char *velo__end = velo__x->velo__bytes + velo__x->velo__len;
    size_t velo__ylen = (size_t)velo__y->velo__len;
    const char *velo__bytes = velo__x->velo__bytes;
    char *velo__at = velo_arena_tail_take(velo__arena, velo__end, velo__ylen);
    if (velo__at == NULL) {
        size_t velo__cap = (size_t)velo__n * 2;
        if (!velo_arena_tail_at(velo__arena, velo__end)) {
            velo__cap = (size_t)velo__n;
        } else {
            /* the spent tail would hold a slot another accumulator needs */
            velo_arena_tail_close_at(velo__arena, velo__end);
        }
        char *velo__buf = velo_cgalloc(velo__arena, velo__cap + 1);
        if (velo__buf == NULL) {
            return &velo_cg_oom_str;
        }
        if (velo__x->velo__len > 0) {
            memcpy(velo__buf, velo__bytes, (size_t)velo__x->velo__len);
        }
        velo__bytes = velo__buf;
        velo__at = velo__buf + velo__x->velo__len;
        velo_arena_tail_open(velo__arena, velo__buf + velo__n,
                             velo__buf + velo__cap);
    }
    if (velo__ylen > 0) {
        memcpy(velo__at, velo__y->velo__bytes, velo__ylen);
    }
    velo__at[velo__ylen] = '\0';
    velo_cgstr *velo__s = velo_cgalloc(velo__arena, sizeof *velo__s);
    if (velo__s == NULL) {
        return &velo_cg_oom_str;
    }
    velo__s->velo__bytes = velo__bytes;
    velo__s->velo__len = velo__n;
    return velo__s;
}
/* @p velo__s's bytes terminated for a C reader, who may keep the pointer: in
 * place when they already are, else a copy in @p velo__arena. In place closes
 * a tail ending the string, whose next append would write over the terminator.
 * The byte at the length is always readable: a string's buffer holds at least
 * its terminator's room. */
static inline const char *
velo_cgstr_cstr(velo_arena_t *velo__arena, const velo_cgstr *velo__s)
{
    const char *velo__end = velo__s->velo__bytes + velo__s->velo__len;
    if (*velo__end == '\0') {
        velo_arena_tail_close_at(velo__arena, velo__end);
        return velo__s->velo__bytes;
    }
    return velo_cgstr_dup(velo__arena, velo__s)->velo__bytes;
}
/* velo_cgstr_cstr for a caller that must not go on with a wrong string:
 * NULL when the copy ran out of arena (the OOM is latched), where the plain
 * form answers "" and the callee would run on an empty argument. */
static inline const char *
velo_cgstr_cstr_checked(velo_arena_t *velo__arena, const velo_cgstr *velo__s)
{
    const char *velo__end = velo__s->velo__bytes + velo__s->velo__len;
    if (*velo__end == '\0') {
        velo_arena_tail_close_at(velo__arena, velo__end);
        return velo__s->velo__bytes;
    }
    const velo_cgstr *velo__d = velo_cgstr_dup(velo__arena, velo__s);
    return velo__d == &velo_cg_oom_str ? NULL : velo__d->velo__bytes;
}
/* The REPR of a bytes value as a fresh arena string —
 * `b"…"`, through the bytesrepr.h codec render.h's walker (the VM) shares, so
 * print(b) agrees on both backends byte for byte. */
static inline velo_cgstr *
velo_cgstr_repr(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    size_t velo__n =
        velo_bytes_repr_len(velo__s->velo__bytes, (size_t)velo__s->velo__len);
    char *velo__buf = velo_cgalloc(velo__arena, velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    velo_bytes_repr_write(velo__buf, velo__s->velo__bytes,
                          (size_t)velo__s->velo__len);
    velo__buf[velo__n] = '\0';
    velo_cgstr *velo__r = velo_cgalloc(velo__arena, sizeof *velo__r);
    if (velo__r == NULL) {
        return &velo_cg_oom_str;
    }
    velo__r->velo__bytes = velo__buf;
    velo__r->velo__len = (int64_t)velo__n;
    return velo__r;
}
static inline bool
velo_cgstr_eq(velo_cgstr *velo__x, velo_cgstr *velo__y)
{
    return velo_cgstr_span_eq(velo__x->velo__bytes, velo__x->velo__len,
                              velo__y->velo__bytes, velo__y->velo__len);
}
/* THE STR-KEY RULES: a str (or bytes) KEY of a native
 * Set[str] / Dict[str, V] hashes by velo_lang_hash_bytes (THE string hash,
 * the one `hash(s)` returns) and compares by the span core's equality
 * (velo_cgstr_span_eq, cgstr.h). The VM's str-keyed dicts and sets run this
 * SAME record (dict.c's velo_lang_keyed_scalar_ops), a str key's
 * slot being the string's embedded velo_cgstr on both backends, so
 * the two hash and compare a str key identically. Never faults; no ctx.
 *
 * A NULL slot is a None key, a `str | None` / `bytes | None` key's None
 * (docs/optional-design.md 3h): it hashes as 0 and equals only None, never
 * the empty string. */
static inline bool
velo_cgkeyed__str_hash_cb(void *velo__ctx, int64_t velo__slot,
                          int64_t *velo__out)
{
    (void)velo__ctx;
    const velo_cgstr *velo__s = (const velo_cgstr *)(uintptr_t)velo__slot;
    if (velo__s == NULL) {
        *velo__out = 0;
        return true;
    }
    *velo__out =
        velo_lang_hash_bytes(velo__s->velo__bytes, (size_t)velo__s->velo__len);
    return true;
}
static inline bool
velo_cgkeyed__str_eq_cb(void *velo__ctx, int64_t velo__stored,
                        int64_t velo__query, bool *velo__out)
{
    (void)velo__ctx;
    const velo_cgstr *velo__a = (const velo_cgstr *)(uintptr_t)velo__stored;
    const velo_cgstr *velo__b = (const velo_cgstr *)(uintptr_t)velo__query;
    if (velo__a == NULL || velo__b == NULL) {
        *velo__out = velo__a == velo__b;
        return true;
    }
    *velo__out = velo_cgstr_span_eq(velo__a->velo__bytes, velo__a->velo__len,
                                    velo__b->velo__bytes, velo__b->velo__len);
    return true;
}
/** A str / bytes key SLOT's hash and equality as plain functions: a
 *  composite key's str position (docs/composite-keys-design.md). */
static inline int64_t
velo_cgkeyed_str_hash(int64_t velo__slot)
{
    int64_t velo__h = 0;
    (void)velo_cgkeyed__str_hash_cb((void *)0, velo__slot, &velo__h);
    return velo__h;
}
static inline bool
velo_cgkeyed_str_eq(int64_t velo__a, int64_t velo__b)
{
    bool velo__e = false;
    (void)velo_cgkeyed__str_eq_cb((void *)0, velo__a, velo__b, &velo__e);
    return velo__e;
}
/** The str-key rules as an ops record (static storage, never NULL). */
static inline const velo_cgkeyed_ops *
velo_cgkeyed_str_ops(void)
{
    static const velo_cgkeyed_ops velo__ops = {
        velo_cgkeyed__str_hash_cb, velo_cgkeyed__str_eq_cb, (void *)0};
    return &velo__ops;
}
/* `x in xs` for a List[str]: a LINEAR scan by STRING VALUE (velo_cgstr_eq) --
 * a LIST's membership; a raw slot compare would test pointer identity. (A
 * Set[str] probes with velo_cgset_str_contains below.) */
static inline bool
velo_cglist_str_contains(velo_list_i64 *velo__s, velo_cgstr *velo__v)
{
    for (int64_t velo__k = 0; velo__k < velo__s->velo__len; velo__k++) {
        if (velo_cgstr_eq((velo_cgstr *)velo__s->velo__items[velo__k],
                          velo__v)) {
            return true;
        }
    }
    return false;
}
/* THE NATIVE STR-KEYED SET: a Set[str]/Set[bytes] is a keyed
 * body (velo/lang/cgkeyed.h) -- velo_cgstr * pointers in the slots, each
 * element's cached hash and the open-addressing index beside them -- probed
 * with the str-key rules above: O(1) membership, where it was a linear scan.
 * Every writer of a Set[str] body goes through these (add, new, remove, dup),
 * so its hash and index columns stay current. The str rules never fault, so
 * only OOM is raised, through velo_cgkeyed_raise_oom. */
static inline bool
velo_cgset_str_contains(velo_list_i64 *velo__s, velo_cgstr *velo__v)
{
    int64_t velo__at = -1;
    return velo_cgkeyed_find(velo__s, (int64_t)(uintptr_t)velo__v,
                             velo_cgkeyed_str_ops(),
                             &velo__at) == VELO_CGKEYED_OK &&
           velo__at >= 0;
}
static inline void
velo_cgset_str_add(velo_arena_t *velo__arena, velo_list_i64 *velo__s,
                   velo_cgstr *velo__v)
{
    int64_t velo__at = -1;
    if (velo__s == &velo_cg_oom_list) {
        return; /* the shared OOM value is never written — see its comment */
    }
    if (velo_cgkeyed_add(velo__arena, velo__s, (int64_t)(uintptr_t)velo__v,
                         velo_cgkeyed_str_ops(), (velo_cgkeyed_col *)0,
                         &velo__at) == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
}
/* Set (Set[str]) equality: same size + every element of a present in b. */
static inline bool
velo_cgset_str_eq(velo_list_i64 *velo__a, velo_list_i64 *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        if (!velo_cgset_str_contains(
                velo__b, (velo_cgstr *)velo__a->velo__items[velo__k])) {
            return false;
        }
    }
    return true;
}
/* List (List[str]) structural equality: same length, element-wise by STRING
 * VALUE (velo_cgstr_eq) — ORDER-dependent, unlike the set's membership compare;
 * a raw int64-slot compare (velo_cglist_i64_eq) would compare the str POINTERS,
 * so two lists of equal-but-distinct strings would wrongly differ. A
 * `str | None` element is the NULL string, so the str helpers here compare
 * NULL-safe (velo_cgstr_opt_eq). */
static inline bool
velo_cglist_str_eq(velo_list_i64 *velo__a, velo_list_i64 *velo__b)
{
    if (velo__a->velo__len != velo__b->velo__len) {
        return false;
    }
    for (int64_t velo__k = 0; velo__k < velo__a->velo__len; velo__k++) {
        if (!velo_cgstr_opt_eq((velo_cgstr *)velo__a->velo__items[velo__k],
                               (velo_cgstr *)velo__b->velo__items[velo__k])) {
            return false;
        }
    }
    return true;
}
/* List (List[float]) structural equality: element-wise by DOUBLE VALUE —
 * the slots hold double BITS as int64, and a raw slot compare is BIT
 * equality, which diverges from the VM's IEEE double equality on
 * -0.0 vs +0.0 (different bits, equal doubles) and NaN (equal bits,
 * unequal doubles). The VM is the spec: [nan] != [nan], [-0.0] == [0.0]. */
static inline bool
velo_cglist_f64_eq(velo_list_i64 *velo__a, velo_list_i64 *velo__b)
{
    return velo_cglist_f64_slots_eq(velo__a, velo__b); /* the shared core */
}
static inline velo_list_i64 *
velo_cgset_str_new(velo_arena_t *velo__arena, velo_cgstr **velo__src,
                   int64_t velo__n)
{
    velo_list_i64 *velo__s =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    for (int64_t velo__k = 0; velo__k < velo__n; velo__k++) {
        velo_cgset_str_add(velo__arena, velo__s, velo__src[velo__k]);
    }
    return velo__s;
}
/* `set(xs)` of a List[str]: velo_cgset_from_list's str twin --
 * dedup by string VALUE, first occurrence wins. */
static inline velo_list_i64 *
velo_cgset_str_from_list(velo_arena_t *velo__arena,
                         const velo_list_i64 *velo__src)
{
    velo_list_i64 *velo__s =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    if (velo__src == NULL) {
        return velo__s; /* a faulted argument: the fault edge ends the task */
    }
    for (int64_t velo__k = 0; velo__k < velo__src->velo__len; velo__k++) {
        velo_cgset_str_add(
            velo__arena, velo__s,
            (velo_cgstr *)(uintptr_t)velo__src->velo__items[velo__k]);
    }
    return velo__s;
}
/* Deep-copy an INT-slot List[int] into @p arena (fresh header + int64 slot
 * array). The elements are by-value ints, so this is a faithful copy across a
 * task boundary. A Set[int] copies through velo_cgset_i64_dup, which carries
 * the keyed columns. NULL-safe. */
static inline velo_list_i64 *
velo_cglist_i64_dup(velo_arena_t *velo__arena, const velo_list_i64 *velo__s)
{
    if (velo__s == NULL) {
        return NULL;
    }
    return velo_cglist_i64_new(velo__arena, velo__s->velo__items,
                               velo__s->velo__len);
}
/* A list of @p velo__n ZEROED slots the caller fills (the
 * `@export` in-converter of a `List[T]` knows its length up front and converts
 * each host element into its slot in one pass — no per-element append, no
 * geometric regrowth). Zeroed rather than left indeterminate so a caller that
 * stops filling early (a latched status) leaves a list of zero slots, never one
 * of garbage. On OOM the shared velo_cg_oom_list, like every constructor here;
 * the caller reads its latched status rather than the pointer. */
static inline velo_list_i64 *
velo_cglist_i64_blank(velo_arena_t *velo__arena, int64_t velo__n)
{
    /* THE SIZE GUARD (review finding): `(size_t)n * 8` wraps for an n a host
     * lied about (2^61 on a 64-bit target) and for a VALID 2^29-element
     * `List[bool]` on a 32-bit one — the wrapped request succeeds and the
     * caller's fill then writes past its own buffer inside the arena. So an n
     * no size_t can hold is the same graceful OOM an arena that cannot grow
     * is: latched (or, with no latch bound, fatal), the shared sentinel
     * returned. */
    if ((uint64_t)velo__n > (uint64_t)(SIZE_MAX / sizeof(int64_t))) {
        if (!velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY,
                                   VELO_LANG_FAULT_OOM)) {
            velo_cgalloc_die();
        }
        return &velo_cg_oom_list;
    }
    velo_list_i64 *velo__l = velo_cgalloc(velo__arena, sizeof *velo__l);
    if (velo__l == NULL) {
        return &velo_cg_oom_list;
    }
    velo__l->velo__len = velo__n;
    velo__l->velo__cap = velo__n;
    velo__l->velo__hashes = (int64_t *)0;
    velo__l->velo__index = (int64_t *)0;
    velo__l->velo__index_cap = 0;
    velo__l->velo__items =
        velo__n > 0
            ? velo_cgalloc(velo__arena, (size_t)velo__n * sizeof(int64_t))
            : (int64_t *)0;
    if (velo__n > 0 && velo__l->velo__items == NULL) {
        return &velo_cg_oom_list;
    }
    if (velo__n > 0) {
        memset(velo__l->velo__items, 0, (size_t)velo__n * sizeof(int64_t));
    }
    return velo__l;
}
/* Deep-copy a List[str] into @p arena: a fresh slot array AND a fresh copy of
 * every element STRING (velo_cgstr_dup), so no element aliases the source
 * arena. Slots are copied in order and each is duped, so the list's
 * duplicates are preserved. (A Set[str] copies through velo_cgset_str_dup,
 * which carries the keyed columns.) NULL-safe. */
static inline velo_list_i64 *
velo_cglist_str_dup(velo_arena_t *velo__arena, const velo_list_i64 *velo__s)
{
    if (velo__s == NULL) {
        return NULL;
    }
    velo_list_i64 *velo__r =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    for (int64_t velo__k = 0; velo__k < velo__s->velo__len; velo__k++) {
        velo_cgstr *velo__e = velo_cgstr_dup(
            velo__arena, (velo_cgstr *)velo__s->velo__items[velo__k]);
        velo_cglist_i64_append(velo__arena, velo__r, (int64_t)velo__e);
    }
    return velo__r;
}

/* s.remove(x) for a Set[int]: the shared keyed remove (order-preserving,
 * O(the shorter side)); a missing element latches the fault (Python's
 * set.remove contract). */
static inline void
velo_cgset_remove(velo_list_i64 *velo__s, int64_t velo__v,
                  velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__s == NULL) {
        return; /* a fault is already latched: nothing is removed */
    }
    if (velo_cgkeyed_remove(velo__s, velo__v, velo_cgkeyed_int_ops(),
                            (velo_cgkeyed_col *)0) == VELO_CGKEYED_MISSING) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SET_REMOVE_MISSING);
    }
}
/* One step of a `for` over a Dict or Set: true while the key column's
 * structural version @p velo__now is still @p velo__entry, the one the loop
 * read when it began; else latch @p velo__k (the VM's FOR_ITER keyed arms'
 * wording) and false, so the loop ends on the fault. */
static inline bool
velo_cgiter_same(uint64_t velo__now, uint64_t velo__entry,
                 velo_error_code_t *velo__err, velo_lang_fault_kind_t velo__k)
{
    if (velo__now == velo__entry) {
        return true;
    }
    velo_cgfault_kind(velo__err, velo__k);
    return false;
}
/* Deep-copy a Set[int] into @p arena (a crossing): each element appended with
 * its CACHED hash through the shared grower, so the copy is a keyed body
 * whose index is current -- velo_cglist_i64_dup's raw slot copy would leave
 * it with no index, and every probe would miss. The source's members are
 * distinct, so nothing is probed. NULL-safe. */
static inline velo_list_i64 *
velo_cgset_i64_dup(velo_arena_t *velo__arena, const velo_list_i64 *velo__s)
{
    if (velo__s == NULL) {
        return NULL;
    }
    velo_list_i64 *velo__r =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    for (int64_t velo__k = 0; velo__k < velo__s->velo__len; velo__k++) {
        int64_t velo__e = velo__s->velo__items[velo__k];
        /* A body with no hash column (never one these helpers built) is
         * hashed here -- a total-function guard, not a contract. */
        velo_cglist_i64_append_hashed(velo__arena, velo__r, velo__e,
                                      velo__s->velo__hashes != NULL
                                          ? velo__s->velo__hashes[velo__k]
                                          : velo_cgkeyed_int_hash(velo__e));
    }
    return velo__r;
}

/* s.remove(x) for a Set[str]: the shared keyed remove (order-preserving,
 * O(the shorter side)) under the str-key rules; a missing element latches the
 * fault (Python's set.remove contract). */
static inline void
velo_cgset_str_remove(velo_list_i64 *velo__s, velo_cgstr *velo__v,
                      velo_error_code_t *velo__err)
{
    if (*velo__err != VELO_SUCCESS || velo__s == NULL) {
        return; /* a fault is already latched: nothing is removed */
    }
    if (velo_cgkeyed_remove(velo__s, (int64_t)(uintptr_t)velo__v,
                            velo_cgkeyed_str_ops(),
                            (velo_cgkeyed_col *)0) == VELO_CGKEYED_MISSING) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SET_REMOVE_MISSING);
    }
}
/* The Set algebra (cgkeyed_bulk.h) on any set ctype, @p velo__o its keyed
 * ops: @p velo__b is a set body, or with @p velo__b_list a List whose slots
 * are first collected into a scratch set. NEW returns a fresh set, UPDATE
 * @p velo__a, TEST @p velo__a with the answer in *@p velo__out. An OOM
 * raises; a struct dunder's fault is already latched in *@p velo__err. */
static inline velo_list_i64 *
velo_cgset__bulk(velo_arena_t *velo__arena, velo_cgkeyed_bulk_form velo__form,
                 int velo__op, velo_list_i64 *velo__a,
                 const velo_list_i64 *velo__b, bool velo__b_list,
                 const velo_cgkeyed_ops *velo__o, bool *velo__out,
                 const velo_error_code_t *velo__err)
{
    *velo__out = false;
    if (*velo__err != VELO_SUCCESS) {
        return velo__form == VELO_CGKEYED_BULK_NEW ? &velo_cg_oom_list
                                                   : velo__a;
    }
    velo_arena_t velo__scratch;
    velo_list_i64 velo__collected = {(int64_t *)0, 0, 0, (int64_t *)0,
                                     (int64_t *)0, 0};
    velo_cgkeyed_rc velo__rc = VELO_CGKEYED_OK;
    velo_arena_init(&velo__scratch, 0);
    if (velo__b_list) {
        velo__rc = velo_cgkeyed_bulk_collect(&velo__scratch, &velo__collected,
                                             velo__b->velo__items,
                                             velo__b->velo__len, velo__o);
        velo__b = &velo__collected;
    }
    velo_list_i64 *velo__dst = velo__a;
    if (velo__rc == VELO_CGKEYED_OK && velo__form == VELO_CGKEYED_BULK_NEW) {
        velo__dst = velo_cgset_i64_dup(velo__arena, velo__a);
    }
    if (velo__rc == VELO_CGKEYED_OK && velo__dst == &velo_cg_oom_list) {
        velo__rc = VELO_CGKEYED_OOM; /* never written: see its comment */
    } else if (velo__rc == VELO_CGKEYED_OK) {
        velo__rc =
            velo__form == VELO_CGKEYED_BULK_TEST
                ? velo_cgkeyed_bulk_test(velo__a, velo__b,
                                         (velo_cgkeyed_bulk_test_op)velo__op,
                                         velo__o, velo__out)
                : velo_cgkeyed_bulk_apply(
                      velo__arena, &velo__scratch, velo__dst, velo__b,
                      (velo_cgkeyed_bulk_op)velo__op, velo__o);
    }
    velo_arena_fini(&velo__scratch);
    if (velo__rc == VELO_CGKEYED_OOM) {
        velo_cgkeyed_raise_oom();
    }
    return velo__dst;
}
/* velo_cgset__bulk's NEW / UPDATE form: the result set. */
static inline velo_list_i64 *
velo_cgset_bulk(velo_arena_t *velo__arena, velo_cgkeyed_bulk_form velo__form,
                int velo__op, velo_list_i64 *velo__a,
                const velo_list_i64 *velo__b, bool velo__b_list,
                const velo_cgkeyed_ops *velo__o,
                const velo_error_code_t *velo__err)
{
    bool velo__unused = false;
    return velo_cgset__bulk(velo__arena, velo__form, velo__op, velo__a, velo__b,
                            velo__b_list, velo__o, &velo__unused, velo__err);
}
/* velo_cgset__bulk's TEST form: the answer. */
static inline bool
velo_cgset_bulk_is(velo_arena_t *velo__arena, int velo__op,
                   velo_list_i64 *velo__a, const velo_list_i64 *velo__b,
                   bool velo__b_list, const velo_cgkeyed_ops *velo__o,
                   const velo_error_code_t *velo__err)
{
    bool velo__out = false;
    (void)velo_cgset__bulk(velo__arena, VELO_CGKEYED_BULK_TEST, velo__op,
                           velo__a, velo__b, velo__b_list, velo__o, &velo__out,
                           velo__err);
    return velo__out;
}
/* Deep-copy a Set[str] into @p arena (a crossing): a fresh copy of every
 * element STRING (velo_cgstr_dup), each appended with its CACHED hash through
 * the shared grower, so the copy is a keyed body whose index is current --
 * velo_cglist_str_dup (the List[str] copy) would leave it with no index, and
 * every probe would miss. The source's members are distinct, so nothing is
 * probed. NULL-safe. */
static inline velo_list_i64 *
velo_cgset_str_dup(velo_arena_t *velo__arena, const velo_list_i64 *velo__s)
{
    if (velo__s == NULL) {
        return NULL;
    }
    velo_list_i64 *velo__r =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    for (int64_t velo__k = 0; velo__k < velo__s->velo__len; velo__k++) {
        velo_cgstr *velo__e = velo_cgstr_dup(
            velo__arena, (velo_cgstr *)velo__s->velo__items[velo__k]);
        int64_t velo__h = 0;
        /* A body with no hash column (never one these helpers built) is
         * hashed here -- a total-function guard, not a contract. */
        if (velo__s->velo__hashes != NULL) {
            velo__h = velo__s->velo__hashes[velo__k];
        } else {
            (void)velo_cgkeyed__str_hash_cb(
                (void *)0, (int64_t)(uintptr_t)velo__e, &velo__h);
        }
        velo_cglist_i64_append_hashed(velo__arena, velo__r,
                                      (int64_t)(uintptr_t)velo__e, velo__h);
    }
    return velo__r;
}

/* Byte-lexicographic comparison: -1, 0, 1 -- the span core's ordering
 * (cgstr.h), which the VM's velo_lang_str_cmp also is. */
static inline int64_t
velo_cgstr_cmp(velo_cgstr *velo__x, velo_cgstr *velo__y)
{
    return velo_cgstr_span_cmp(velo__x->velo__bytes, velo__x->velo__len,
                               velo__y->velo__bytes, velo__y->velo__len);
}

/** String min/max (byte-lexicographic via velo_cgstr_cmp above — the one
 * ordering `<` on str already lowers through, so min agrees with `<` by
 * construction; DG3a). Here in cgobj.h beside the compare, NOT cgrt.h:
 * the first cut declared them there and broke EVERY generated program
 * that includes cgrt without cgobj (velo_cgstr undeclared). By-pointer,
 * each argument evaluated once per fold step. */
static inline velo_cgstr *
velo_cgmin_str(velo_cgstr *velo__a, velo_cgstr *velo__b)
{
    return velo_cgstr_cmp(velo__b, velo__a) < 0 ? velo__b : velo__a;
}

static inline velo_cgstr *
velo_cgmax_str(velo_cgstr *velo__a, velo_cgstr *velo__b)
{
    return velo_cgstr_cmp(velo__b, velo__a) > 0 ? velo__b : velo__a;
}
static inline velo_cgstr *
velo_cgstr_get(velo_arena_t *velo__arena, velo_cgstr *velo__s, int64_t velo__i,
               velo_error_code_t *velo__err)
{
    velo_cgstr *velo__r = velo_cgalloc(velo__arena, sizeof *velo__r);
    if (velo__r == NULL) {
        return &velo_cg_oom_str;
    }
    if (!velo_cglist_index(velo__s->velo__len, velo__i, &velo__i)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_INDEX_RANGE);
        velo__r->velo__bytes = "";
        velo__r->velo__len = 0;
        return velo__r;
    }
    char *velo__buf = velo_cgalloc(velo__arena, 2);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    velo__buf[0] = velo__s->velo__bytes[velo__i];
    velo__buf[1] = '\0';
    velo__r->velo__bytes = velo__buf;
    velo__r->velo__len = 1;
    return velo__r;
}
/* `b[i]` on a bytes (docs/bytes-design.md §4.2): the byte as
 * an int 0..255 under velo_cgstr_get's bounds rule — a negative index counts
 * from the end, out of range latches the fault (`index out of range` on the
 * VM) and yields 0. The VM's INDEX arm reads `(unsigned char)bytes[i]` the
 * same way, so \xff is 255 on both backends. */
static inline int64_t
velo_cgstr_byte(velo_cgstr *velo__s, int64_t velo__i,
                velo_error_code_t *velo__err)
{
    if (!velo_cglist_index(velo__s->velo__len, velo__i, &velo__i)) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_INDEX_RANGE);
        return 0;
    }
    return (int64_t)(unsigned char)velo__s->velo__bytes[velo__i];
}
/* The k-th byte of a bytes as an int, UNCHECKED: the `for x in b` element
 * bind (design §4.7), whose index every emitter bounds by `->velo__len`
 * itself — the bytes twin of velo_cgstr_char below. */
static inline int64_t
velo_cgstr_byte_at(velo_cgstr *velo__s, int64_t velo__k)
{
    return (int64_t)(unsigned char)velo__s->velo__bytes[velo__k];
}
/* `int in b` (design §4.8, DEC-B-10): byte membership. An int outside
 * 0..255 is simply absent (false, no fault); the VM's OP_IN byte arm runs the
 * identical memchr. */
static inline bool
velo_cgstr_has_byte(velo_cgstr *velo__s, int64_t velo__v)
{
    return velo__v >= 0 && velo__v <= 255 && velo__s->velo__len > 0 &&
           memchr(velo__s->velo__bytes, (int)velo__v,
                  (size_t)velo__s->velo__len) != NULL;
}
static inline velo_cgstr *
velo_cgstr_slice(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                 int velo__has_lo, int64_t velo__lo_in, int velo__has_hi,
                 int64_t velo__hi_in)
{
    int64_t velo__lo;
    int64_t velo__hi;
    velo_lang_slice_bounds(velo__s->velo__len, velo__has_lo, velo__lo_in,
                           velo__has_hi, velo__hi_in, 1, &velo__lo, &velo__hi);
    int64_t velo__n = velo_lang_slice_count(velo__lo, velo__hi, 1);
    velo_cgstr *velo__r = velo_cgalloc(velo__arena, sizeof *velo__r);
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__r == NULL || velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    if (velo__n > 0) {
        memcpy(velo__buf, velo__s->velo__bytes + velo__lo, (size_t)velo__n);
    }
    velo__buf[velo__n] = '\0';
    velo__r->velo__bytes = velo__buf;
    velo__r->velo__len = velo__n;
    return velo__r;
}

/* `s[a:b:c]` with a STEP — a fresh arena string over a
 * strided walk of the normalised range. A SEPARATE function from the no-step
 * form above (rather than an always-has-step signature) for the same reason
 * velo_cglist_i64_slice_step is separate: a program with only ordinary,
 * never-faulting slices never has to thread the `velo__err` latch a dynamic
 * zero step needs. */
static inline velo_cgstr *
velo_cgstr_slice_step(velo_arena_t *velo__arena, velo_cgstr *velo__s,
                      int velo__has_lo, int64_t velo__lo_in, int velo__has_hi,
                      int64_t velo__hi_in, int64_t velo__step,
                      velo_error_code_t *velo__err)
{
    velo_cgstr *velo__r = velo_cgalloc(velo__arena, sizeof *velo__r);
    if (velo__r == NULL) {
        return &velo_cg_oom_str;
    }
    if (velo__step == 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SLICE_STEP_ZERO);
        velo__r->velo__bytes = "";
        velo__r->velo__len = 0;
        return velo__r;
    }
    int64_t velo__lo;
    int64_t velo__hi;
    velo_lang_slice_bounds(velo__s->velo__len, velo__has_lo, velo__lo_in,
                           velo__has_hi, velo__hi_in, velo__step, &velo__lo,
                           &velo__hi);
    int64_t velo__n = velo_lang_slice_count(velo__lo, velo__hi, velo__step);
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    /* Per-element index, no trailing `k += step` (velo_lang_islice_at;
     * the twin of velo_cglist_walk's note). */
    for (int64_t velo__j = 0; velo__j < velo__n; velo__j++) {
        velo__buf[velo__j] = velo__s->velo__bytes[velo_lang_islice_at(
            velo__lo, velo__step, velo__j)];
    }
    velo__buf[velo__n] = '\0';
    velo__r->velo__bytes = velo__buf;
    velo__r->velo__len = velo__n;
    return velo__r;
}
static inline velo_cgstr *
velo_cgstr_char(velo_arena_t *velo__arena, velo_cgstr *velo__s, int64_t velo__k)
{
    velo_cgstr *velo__r = velo_cgalloc(velo__arena, sizeof *velo__r);
    char *velo__buf = velo_cgalloc(velo__arena, 2);
    if (velo__r == NULL || velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    velo__buf[0] = velo__s->velo__bytes[velo__k];
    velo__buf[1] = '\0';
    velo__r->velo__bytes = velo__buf;
    velo__r->velo__len = 1;
    return velo__r;
}
static inline velo_cgstr *
velo_cg_extern_str(velo_arena_t *velo__arena, const void *velo__p)
{
    /* `const void *`, not `const char *`, because C spells "a string" more than
     * one way and the boundary type is velo's `str` either way: sqlite3's
     * column text is `const unsigned char *`, which differs from `const char *`
     * in SIGNEDNESS and so trips -Wpointer-sign — a class the parity suite
     * makes fatal (tools/codegen_parity.cflags demotes it nowhere). This also
     * puts the C backend back beside the VM, which reads an extern str return
     * as an untyped libffi `ret.p`. A non-pointer return is still rejected:
     * integer-to-`void *` is a constraint violation, so a `-> str` bound to an
     * int-returning symbol fails to compile exactly as before. */
    const char *velo__src = velo__p;
    if (velo__src == NULL) {
        velo__src = "";
    }
    int64_t velo__n = (int64_t)strlen(velo__src);
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    if (velo__n > 0) {
        memcpy(velo__buf, velo__src, (size_t)velo__n);
    }
    velo__buf[velo__n] = '\0';
    velo_cgstr *velo__s = velo_cgalloc(velo__arena, sizeof *velo__s);
    if (velo__s == NULL) {
        return &velo_cg_oom_str;
    }
    velo__s->velo__bytes = velo__buf;
    velo__s->velo__len = velo__n;
    return velo__s;
}
/* The ONE place a raw byte buffer becomes a str — every buffer-building helper
 * below ends here, so its NULL check is theirs too: a NULL @p velo__buf can
 * only come from a caller that already latched, and returning the OOM value
 * keeps that single exit honest. */
static inline velo_cgstr *
// velo_cgstr_wrap takes ownership of the buffer and stores it in a mutable
// field
// NOLINTNEXTLINE(readability-non-const-parameter)
velo_cgstr_wrap(velo_arena_t *velo__arena, char *velo__buf, int64_t velo__n)
{
    velo_cgstr *velo__s = velo_cgalloc(velo__arena, sizeof *velo__s);
    if (velo__s == NULL || velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    velo__s->velo__bytes = velo__buf;
    velo__s->velo__len = velo__n;
    return velo__s;
}
/* `format(<int>/<float>/<str>, spec)`, the C backend's three forms. They live
 * HERE, static inline in the generated program's own translation unit, not in
 * formatlang.c: the fault message slot is per-TU (`tl_velo_cg_fault_msg`,
 * cgrt.h), so a message latched from a library unit would never reach the
 * program, and `velo_cgalloc` there would hit that unit's own unbound error
 * word and `_Exit` on an arena OOM instead of raising a catchable fault. They
 * call the shared out-of-line core `velo_lang_format_run` (the VM's own), with
 * a stack errmsg buffer, and on a spec error latch `velo_cgmsgf` (which COPIES;
 * `velo_cgmsg` would store the stack pointer) plus the runtime-error code,
 * returning an empty str. */
static inline velo_cgstr *
velo_cg_format_done(velo_arena_t *velo__arena, long velo__n,
                    const char *velo__buf, const char *velo__errmsg,
                    velo_error_code_t *velo__err)
{
    if (velo__n < 0) {
        velo_cgmsgf("%s", velo__errmsg);
        velo_cgrt_fault(velo__err);
        return &velo_cg_oom_str;
    }
    char *velo__out = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__out == NULL) {
        return &velo_cg_oom_str;
    }
    memcpy(velo__out, velo__buf, (size_t)velo__n + 1);
    return velo_cgstr_wrap(velo__arena, velo__out, velo__n);
}
static inline velo_cgstr *
velo_cg_format_i64(velo_arena_t *velo__arena, int64_t velo__v,
                   velo_cgstr *velo__spec, velo_error_code_t *velo__err)
{
    char velo__buf[VELO_LANG_FORMAT_MAX + 64];
    char velo__msg[VELO_CG_FAULT_MSG_MAX] = "";
    long velo__n = velo_lang_format_run(
        velo__buf, sizeof(velo__buf), VELO_FMT_INT, velo__v, 0.0, NULL, 0,
        velo__spec->velo__bytes, (size_t)velo__spec->velo__len, velo__msg,
        sizeof(velo__msg));
    return velo_cg_format_done(velo__arena, velo__n, velo__buf, velo__msg,
                               velo__err);
}
static inline velo_cgstr *
velo_cg_format_f64(velo_arena_t *velo__arena, double velo__v,
                   velo_cgstr *velo__spec, velo_error_code_t *velo__err)
{
    char velo__buf[VELO_LANG_FORMAT_MAX + 64];
    char velo__msg[VELO_CG_FAULT_MSG_MAX] = "";
    long velo__n = velo_lang_format_run(
        velo__buf, sizeof(velo__buf), VELO_FMT_FLOAT, 0, velo__v, NULL, 0,
        velo__spec->velo__bytes, (size_t)velo__spec->velo__len, velo__msg,
        sizeof(velo__msg));
    return velo_cg_format_done(velo__arena, velo__n, velo__buf, velo__msg,
                               velo__err);
}
static inline velo_cgstr *
velo_cg_format_str(velo_arena_t *velo__arena, velo_cgstr *velo__v,
                   velo_cgstr *velo__spec, velo_error_code_t *velo__err)
{
    char velo__buf[VELO_LANG_FORMAT_MAX + 64];
    char velo__msg[VELO_CG_FAULT_MSG_MAX] = "";
    long velo__n = velo_lang_format_run(
        velo__buf, sizeof(velo__buf), VELO_FMT_STR, 0, 0.0,
        velo__v->velo__bytes, (size_t)velo__v->velo__len,
        velo__spec->velo__bytes, (size_t)velo__spec->velo__len, velo__msg,
        sizeof(velo__msg));
    return velo_cg_format_done(velo__arena, velo__n, velo__buf, velo__msg,
                               velo__err);
}
/* The ASCII class and case tables (velo_cg_cp_*) and the char-receiver
 * velo_cgchar_* predicates live in cgstr.h, the span core the VM shares. */
static inline velo_cgstr *
velo_cgstr_upper(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__s->velo__len + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    velo_cgstr_span_upper(velo__buf, velo__s->velo__bytes, velo__s->velo__len);
    velo__buf[velo__s->velo__len] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__s->velo__len);
}
static inline velo_cgstr *
velo_cgstr_lower(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__s->velo__len + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    velo_cgstr_span_lower(velo__buf, velo__s->velo__bytes, velo__s->velo__len);
    velo__buf[velo__s->velo__len] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__s->velo__len);
}
static inline velo_cgstr *
velo_cgstr_strip(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    int64_t velo__lo = 0;
    int64_t velo__hi = 0;
    velo_cgstr_span_strip_bounds(velo__s->velo__bytes, velo__s->velo__len,
                                 &velo__lo, &velo__hi);
    int64_t velo__m = velo__hi - velo__lo;
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__m + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    memcpy(velo__buf, velo__s->velo__bytes + velo__lo, (size_t)velo__m);
    velo__buf[velo__m] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__m);
}
static inline int64_t
velo_cgstr_find(velo_cgstr *velo__s, velo_cgstr *velo__sub)
{
    return velo_cgstr_span_find(velo__s->velo__bytes, velo__s->velo__len,
                                velo__sub->velo__bytes, velo__sub->velo__len);
}
static inline bool
velo_cgstr_contains(velo_cgstr *velo__s, velo_cgstr *velo__sub)
{
    return velo_cgstr_find(velo__s, velo__sub) >= 0;
}
static inline bool
velo_cgstr_startswith(velo_cgstr *velo__s, velo_cgstr *velo__p)
{
    return velo_cgstr_span_startswith(velo__s->velo__bytes, velo__s->velo__len,
                                      velo__p->velo__bytes, velo__p->velo__len);
}
static inline bool
velo_cgstr_endswith(velo_cgstr *velo__s, velo_cgstr *velo__p)
{
    return velo_cgstr_span_endswith(velo__s->velo__bytes, velo__s->velo__len,
                                    velo__p->velo__bytes, velo__p->velo__len);
}

/* Python str.isX(): non-empty AND every byte satisfies the class. */
static inline bool
velo_cgstr_all(velo_cgstr *velo__s, bool (*velo__pred)(unsigned char))
{
    return velo_cgstr_span_all(velo__s->velo__bytes, velo__s->velo__len,
                               velo__pred);
}
static inline bool
velo_cgstr_isdigit(velo_cgstr *velo__s)
{
    return velo_cgstr_all(velo__s, velo_cg_cp_digit);
}
static inline bool
velo_cgstr_isalpha(velo_cgstr *velo__s)
{
    return velo_cgstr_all(velo__s, velo_cg_cp_alpha);
}
static inline bool
velo_cgstr_isalnum(velo_cgstr *velo__s)
{
    return velo_cgstr_all(velo__s, velo_cg_cp_alnum);
}
static inline bool
velo_cgstr_isspace(velo_cgstr *velo__s)
{
    return velo_cgstr_all(velo__s, velo_cg_cp_space);
}

/* The join getter over a List[str] body: its slots hold velo_cgstr pointers
 * (the checker admits List[str] only). */
static inline void
velo_cgstr_join_elem(const void *velo__ctx, int64_t velo__k,
                     const char **velo__bytes, int64_t *velo__len)
{
    const velo_cgstr *velo__e =
        (const velo_cgstr *)((const velo_list_i64 *)velo__ctx)
            ->velo__items[velo__k];
    *velo__bytes = velo__e->velo__bytes;
    *velo__len = velo__e->velo__len;
}
/* sep.join(xs): the span core's size + fill pair (cgstr.h), linear in the
 * total bytes. */
static inline velo_cgstr *
velo_cgstr_join(velo_arena_t *velo__arena, velo_cgstr *velo__sep,
                velo_list_i64 *velo__xs)
{
    int64_t velo__total =
        velo_cgstr_span_join_len(velo__sep->velo__len, velo__xs->velo__len,
                                 velo_cgstr_join_elem, velo__xs);
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__total + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    (void)velo_cgstr_span_join_fill(velo__buf, velo__sep->velo__bytes,
                                    velo__sep->velo__len, velo__xs->velo__len,
                                    velo_cgstr_join_elem, velo__xs);
    velo__buf[velo__total] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__total);
}

static inline int64_t
velo_cgstr_ord(velo_cgstr *velo__s, velo_error_code_t *velo__err)
{
    if (velo__s->velo__len != 1) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_ORD_SINGLE_CHAR);
        return 0;
    }
    return (unsigned char)velo__s->velo__bytes[0];
}
static inline velo_cgstr *
velo_cgstr_chr(velo_arena_t *velo__arena, int64_t velo__code,
               velo_error_code_t *velo__err)
{
    if (velo__code < 0 || velo__code > 255) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_CHR_BYTE_RANGE);
        char *velo__e = velo_cgalloc(velo__arena, 1);
        if (velo__e == NULL) {
            return &velo_cg_oom_str;
        }
        velo__e[0] = '\0';
        return velo_cgstr_wrap(velo__arena, velo__e, 0);
    }
    char *velo__buf = velo_cgalloc(velo__arena, 2);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    velo__buf[0] = (char)velo__code;
    velo__buf[1] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, 1);
}
/* str(c) of a char: its UTF-8 encoding (1..4 bytes). A char is always a valid
 * scalar value (char() validated it), so this never faults — no error latch,
 * so str(char) is not a fallible op. Matches nat_str's char case (whose fault
 * path is unreachable for the same reason) so both backends render identically.
 */
static inline velo_cgstr *
velo_cgstr_from_char(velo_arena_t *velo__arena, int64_t velo__cp)
{
    char velo__enc[4];
    int velo__n = velo_utf8_encode(velo__cp, velo__enc);
    char *velo__buf =
        velo_cgalloc(velo__arena, (size_t)(velo__n > 0 ? velo__n : 0) + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    for (int velo__k = 0; velo__k < velo__n; velo__k++) {
        velo__buf[velo__k] = velo__enc[velo__k];
    }
    velo__buf[velo__n > 0 ? velo__n : 0] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n > 0 ? velo__n : 0);
}
/* s.chars() -> a List[char] of int-represented code points, decoding
 * through the same utf8.h codec as the VM's velo_lang_build_chars. A
 * compile-VALIDATED literal receiver reaches it directly, a runtime one
 * through the per-program velo_cgchars_eu after validation — so the
 * bad-UTF-8 latch below is defensive, not reachable from admitted
 * programs. */
static inline velo_list_i64 *
velo_cg_chars(velo_arena_t *velo__arena, velo_cgstr *velo__s,
              velo_error_code_t *velo__err)
{
    velo_list_i64 *velo__l =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    size_t velo__pos = 0;
    while (velo__pos < (size_t)velo__s->velo__len) {
        int64_t velo__cp;
        int velo__adv =
            velo_utf8_decode(velo__s->velo__bytes, (size_t)velo__s->velo__len,
                             velo__pos, &velo__cp);
        if (velo__adv == 0) {
            velo_cgfault_kind(velo__err, VELO_LANG_FAULT_CHARS_INVALID_UTF8);
            return velo__l;
        }
        velo_cglist_i64_append(velo__arena, velo__l, velo__cp);
        velo__pos += (size_t)velo__adv;
    }
    return velo__l;
}
/* bytes(xs: List[int]) -> a bytes of one byte per element (*
 * docs/bytes-design.md DEC-B-12). An element outside 0..255 FAULTS `bytes()
 * needs byte values 0..255` (chr()'s posture — the value is the programmer's,
 * never external data, so no union), latched first-wins like velo_cgstr_chr;
 * the empty bytes is returned on a fault so the caller's expression stays
 * well-formed until the latch stops the statement. Mirrors the VM's
 * VELO_OP_BYTES_FROM_LIST byte for byte. The checker already refused a
 * LITERAL list with an out-of-range constant, so this is the runtime half. */
static inline velo_cgstr *
velo_cg_bytes_from_list(velo_arena_t *velo__arena, velo_list_i64 *velo__xs,
                        velo_error_code_t *velo__err)
{
    int64_t velo__n = velo__xs != NULL ? velo__xs->velo__len : 0;
    for (int64_t velo__k = 0; velo__k < velo__n; velo__k++) {
        int64_t velo__v = velo__xs->velo__items[velo__k];
        if (velo__v < 0 || velo__v > 255) {
            velo_cgfault_kind(velo__err, VELO_LANG_FAULT_BYTES_FROM_LIST_RANGE);
            return velo_cgstr_lit(velo__arena, "", 0);
        }
    }
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    for (int64_t velo__k = 0; velo__k < velo__n; velo__k++) {
        velo__buf[velo__k] =
            (char)(unsigned char)velo__xs->velo__items[velo__k];
    }
    velo__buf[velo__n] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n);
}
/* b.hex() -> the str of two lowercase hex digits per byte, "" for b"".
 * Never faults. Mirrors the VM's VELO_OP_BYTES_HEX
 * digit for digit. */
static inline velo_cgstr *
velo_cg_bytes_hex(velo_arena_t *velo__arena, velo_cgstr *velo__b)
{
    static const char velo__hexd[] = "0123456789abcdef";
    int64_t velo__n = velo__b->velo__len;
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n * 2 + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    for (int64_t velo__k = 0; velo__k < velo__n; velo__k++) {
        unsigned char velo__c = (unsigned char)velo__b->velo__bytes[velo__k];
        velo__buf[2 * velo__k] = velo__hexd[velo__c >> 4];
        velo__buf[2 * velo__k + 1] = velo__hexd[velo__c & 0xf];
    }
    velo__buf[velo__n * 2] = '\0';
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n * 2);
}
/* s.split(sep) -> List[str]: split on every
 * non-overlapping occurrence of `sep`, Python semantics — consecutive,
 * leading or trailing separators yield empty elements, `"".split(",")` is
 * `[""]`. `velo__sep`'s length is checked by the checker for a LITERAL
 * empty separator (a compile error); a non-literal one that turns out empty
 * at runtime FAULTS here (first-wins, like `velo_cgstr_slice_step`'s
 * zero-step case) rather than returning a checked union — see
 * VELO_AST_CALL_BUILTIN_SPLIT's doc comment for why. The pieces come from
 * the span core's scanner (cgstr.h), the one velo_lang_build_split_n runs. */
static inline velo_list_i64 *
velo_cg_split(velo_arena_t *velo__arena, velo_cgstr *velo__s,
              velo_cgstr *velo__sep, velo_error_code_t *velo__err)
{
    velo_list_i64 *velo__out =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    if (velo__sep->velo__len == 0) {
        velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SPLIT_EMPTY_SEP);
        return velo__out;
    }
    int64_t velo__pos = 0;
    int64_t velo__lo = 0;
    int64_t velo__hi = 0;
    while (velo_cgstr_span_split_next(
        velo__s->velo__bytes, velo__s->velo__len, velo__sep->velo__bytes,
        velo__sep->velo__len, &velo__pos, &velo__lo, &velo__hi)) {
        velo_cglist_i64_append(velo__arena, velo__out,
                               (int64_t)velo_cgstr_lit(
                                   velo__arena, velo__s->velo__bytes + velo__lo,
                                   velo__hi - velo__lo));
    }
    return velo__out;
}
/* s.splitlines() -> List[str]: split on \n, \r\n and a lone \r, no trailing
 * empty element after a final newline (Python semantics). No argument to
 * validate, so this never faults (no velo__err parameter — unlike split()
 * above). The lines come from the span core's scanner (cgstr.h), the one
 * velo_lang_build_splitlines runs. */
static inline velo_list_i64 *
velo_cg_splitlines(velo_arena_t *velo__arena, velo_cgstr *velo__s)
{
    velo_list_i64 *velo__out =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    int64_t velo__pos = 0;
    int64_t velo__lo = 0;
    int64_t velo__hi = 0;
    while (velo_cgstr_span_line_next(velo__s->velo__bytes, velo__s->velo__len,
                                     &velo__pos, &velo__lo, &velo__hi)) {
        velo_cglist_i64_append(velo__arena, velo__out,
                               (int64_t)velo_cgstr_lit(
                                   velo__arena, velo__s->velo__bytes + velo__lo,
                                   velo__hi - velo__lo));
    }
    return velo__out;
}
/* THE MODULE-MODE ARGV TOKENIZER: split @p velo__line into
 * whitespace-RUN-separated `velo_cgstr *` elements, for a `--emit-module`
 * entry's `main(args: List[str])` — the shell hands a module factory its raw
 * line VERBATIM (see emit_module_surface's own doc), with no equivalent of
 * program mode's already-split OS argv, so THIS is the one place that builds
 * a list from it. Uses the same ASCII whitespace test every other str helper
 * in this header does (velo_cg_cp_space — space/tab/CR/LF/VT/FF): runs of
 * whitespace collapse to one split point and leading/trailing whitespace
 * produces no empty token.
 *
 * QUOTES make a word hold a blank or be empty, as in sh: `'...'` is literal,
 * `"..."` takes `\"` and `\\`, adjacent parts join, and an unclosed quote runs
 * to the end of the line. A backslash outside quotes is a plain byte: a
 * Windows path is a word. The shell's vsh.velo writes these quotes.
 *
 * The tokens share one arena buffer the size of the line, each NUL-ended where
 * its separator stood. NULL-safe (an empty list, not a crash) for the same
 * reason velo_cg_extern_str maps NULL to "" — defensive, since the factory
 * already normalizes NULL to "" before this ever runs. */
static inline velo_list_i64 *
velo_cg_tokenize_list(velo_arena_t *velo__arena, const char *velo__line)
{
    velo_list_i64 *velo__out =
        velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0);
    if (velo__line == NULL) {
        return velo__out;
    }
    size_t velo__n = strlen(velo__line);
    char *velo__buf = velo_cgalloc(velo__arena, velo__n + 1);
    if (velo__buf == NULL) {
        return velo__out;
    }
    size_t velo__i = 0;
    while (velo__i < velo__n) {
        while (velo__i < velo__n &&
               velo_cg_cp_space((unsigned char)velo__line[velo__i])) {
            velo__i++;
        }
        if (velo__i == velo__n) {
            break;
        }
        char *velo__word = velo__buf;
        char velo__quote = '\0';
        for (; velo__i < velo__n; velo__i++) {
            char velo__c = velo__line[velo__i];
            if (velo__quote == '\0' &&
                velo_cg_cp_space((unsigned char)velo__c)) {
                break;
            }
            if (velo__quote == '\0' && (velo__c == '\'' || velo__c == '"')) {
                velo__quote = velo__c;
            } else if (velo__c == velo__quote) {
                velo__quote = '\0';
            } else if (velo__quote == '"' && velo__c == '\\' &&
                       (velo__line[velo__i + 1] == '"' ||
                        velo__line[velo__i + 1] == '\\')) {
                *velo__buf++ = velo__line[++velo__i];
            } else {
                *velo__buf++ = velo__c;
            }
        }
        velo_cglist_i64_append(
            velo__arena, velo__out,
            (int64_t)velo_cgstr_lit(velo__arena, velo__word,
                                    (int64_t)(velo__buf - velo__word)));
        *velo__buf++ = '\0';
    }
    return velo__out;
}
static inline velo_cgstr *
velo_cgstr_from_i64(velo_arena_t *velo__arena, int64_t velo__v)
{
    char velo__tmp[32];
    int velo__n =
        snprintf(velo__tmp, sizeof velo__tmp, "%lld", (long long)velo__v);
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    memcpy(velo__buf, velo__tmp, (size_t)velo__n + 1);
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n);
}
static inline velo_cgstr *
velo_cgstr_from_f64(velo_arena_t *velo__arena, double velo__v)
{
    /* str(float)'s SHORTEST ROUND-TRIP rendering, through the
     * one function the VM's str() and a bare print(x)/f-string share
     * (formatlang.h) — never a second copy of the "%g" spelling
     * here. 64 bytes always suffices (the longest possible render is 25
     * bytes including the NUL), so a negative return is unreachable. */
    char velo__tmp[64];
    long velo__n =
        velo_lang_float_shortest_repr(velo__tmp, sizeof velo__tmp, velo__v);
    if (velo__n < 0) {
        return &velo_cg_oom_str;
    }
    char *velo__buf = velo_cgalloc(velo__arena, (size_t)velo__n + 1);
    if (velo__buf == NULL) {
        return &velo_cg_oom_str;
    }
    memcpy(velo__buf, velo__tmp, (size_t)velo__n + 1);
    return velo_cgstr_wrap(velo__arena, velo__buf, velo__n);
}
static inline velo_cgstr *
velo_cgstr_from_bool(velo_arena_t *velo__arena, bool velo__b)
{
    return velo__b ? velo_cgstr_lit(velo__arena, "True", 4)
                   : velo_cgstr_lit(velo__arena, "False", 5);
}
/* int(s) / float(s): the span core's parse (cgstr.h) -- the one the VM and
 * the checker's compile-time literal verdict call -- through a terminated
 * COPY, because a velo_cgstr's bytes are NOT always followed by a '\0':
 * velo_cgstr_lit ALIASES a slice of a larger buffer (cgfile.h's `lines()`:
 * the byte after a line is the '\n', or the next line's text). Parsing in
 * place read past the string into that neighbour, so `float(line)` rejected
 * every row of a `.vtm`-shaped file, natively only.
 *
 * The copy goes to a stack buffer of VELO_CG_NUMBUF_MAX bytes (a real int64
 * or float literal needs ~25 at most), and a LONGER string -- leading zeros
 * or whitespace cost nothing to make long, and `float("0"*70 + "1.5")` still
 * parses on the VM -- to a malloc'd copy of its exact length (the core's
 * VELO_CGSTR_PARSE_LONG answer). NEVER truncate: dropping bytes was a
 * never-safe backend divergence, caught in review. */
#define VELO_CG_NUMBUF_MAX 64
/* The heap arm's buffer. NULL on failure, after the same latch and the same
 * unbound arm as velo_cgalloc, so an allocation failure here is the OOM fault
 * every other allocation in this header reports -- not a ValueError-shaped
 * "did not parse" (review of C11). */
static inline char *
velo_cg_numbuf_heap(size_t velo__n)
{
    char *velo__big = malloc(velo__n);
    if (velo__big == NULL &&
        !velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY, VELO_LANG_FAULT_OOM)) {
        velo_cgalloc_die();
    }
    return velo__big;
}
/* Parse @p velo__s as an int64 / a double through the span core. False on a
 * bad parse AND after the heap arm's OOM latch (each caller treats both as
 * "did not parse"; the latch is what makes the OOM a fault). */
static inline bool
velo_cg_parse_i64_ok(const velo_cgstr *velo__s, int64_t velo__base,
                     int64_t *velo__out)
{
    char velo__nb[VELO_CG_NUMBUF_MAX];
    velo_cgstr_parse_t velo__r = velo_cgstr_span_parse_i64_base(
        velo__s->velo__bytes, velo__s->velo__len, velo__base, velo__nb,
        sizeof velo__nb, velo__out);
    if (velo__r == VELO_CGSTR_PARSE_LONG) {
        size_t velo__cap = (size_t)velo__s->velo__len + 1;
        char *velo__big = velo_cg_numbuf_heap(velo__cap);
        if (velo__big == NULL) {
            return false;
        }
        velo__r = velo_cgstr_span_parse_i64_base(
            velo__s->velo__bytes, velo__s->velo__len, velo__base, velo__big,
            velo__cap, velo__out);
        free(velo__big);
    }
    return velo__r == VELO_CGSTR_PARSE_OK;
}
/* The float twin of velo_cg_parse_i64_ok (the ERANGE rule is the core's:
 * velo_lang_strtod_erange_ok). */
static inline bool
velo_cg_strtod_ok(const velo_cgstr *velo__s, double *velo__out)
{
    char velo__nb[VELO_CG_NUMBUF_MAX];
    velo_cgstr_parse_t velo__r =
        velo_cgstr_span_parse_f64(velo__s->velo__bytes, velo__s->velo__len,
                                  velo__nb, sizeof velo__nb, velo__out);
    if (velo__r == VELO_CGSTR_PARSE_LONG) {
        size_t velo__cap = (size_t)velo__s->velo__len + 1;
        char *velo__big = velo_cg_numbuf_heap(velo__cap);
        if (velo__big == NULL) {
            return false;
        }
        velo__r =
            velo_cgstr_span_parse_f64(velo__s->velo__bytes, velo__s->velo__len,
                                      velo__big, velo__cap, velo__out);
        free(velo__big);
    }
    return velo__r == VELO_CGSTR_PARSE_OK;
}
/* The fallible conversions' out-param shims (`int(s)/float(s) ->
 * T ! ValueError`): a parse failure (or an int64 overflow) is the EXPECTED
 * error, reported through @p velo__orc for the per-program
 * velo_cgint_eu/velo_cgfloat_eu wrapper to wrap as a ValueError VALUE.
 * The latching velo_cgstr_to_i64/f64 below stay for any non-eu context. */
static inline int64_t
velo_cg_parse_i64(velo_cgstr *velo__s, int64_t velo__base,
                  velo_error_code_t *velo__orc)
{
    int64_t velo__n = 0;
    if (!velo_cg_parse_i64_ok(velo__s, velo__base, &velo__n)) {
        *velo__orc = VELO_ERROR_PARSE_INT;
        return 0;
    }
    return velo__n;
}
static inline double
velo_cg_parse_f64(velo_cgstr *velo__s, velo_error_code_t *velo__orc)
{
    double velo__d = 0.0;
    if (!velo_cg_strtod_ok(velo__s, &velo__d)) {
        *velo__orc = VELO_ERROR_PARSE_FLOAT;
        return 0.0;
    }
    return velo__d;
}
static inline int64_t
velo_cgstr_to_i64(velo_cgstr *velo__s, velo_error_code_t *velo__err)
{
    int64_t velo__n = 0;
    if (!velo_cg_parse_i64_ok(velo__s, 10, &velo__n)) {
        if (*velo__err == VELO_SUCCESS) {
            *velo__err = VELO_ERROR_LANG_RUNTIME;
        }
        return 0;
    }
    return velo__n;
}
static inline double
velo_cgstr_to_f64(velo_cgstr *velo__s, velo_error_code_t *velo__err)
{
    double velo__d = 0.0;
    if (!velo_cg_strtod_ok(velo__s, &velo__d)) {
        if (*velo__err == VELO_SUCCESS) {
            *velo__err = VELO_ERROR_LANG_RUNTIME;
        }
        return 0.0;
    }
    return velo__d;
}

#include "velo/lang/cgcarry.h"   /* a loop pass's carries, over the above */
#include "velo/lang/cgdict.h"    /* before cgdictops.h, cgll.h: they use it */
#include "velo/lang/cgdictops.h" /* Set/Dict discard, pop, popitem, clear */
#include "velo/lang/cglistops.h" /* pop(i), reverse, clear, sort */
#include "velo/lang/cgll.h"      /* the long-lived stores, over the above */
#include "velo/lang/cgstrmeth.h" /* the Python str methods, over the above */

#endif /* VELO_LANG_CGOBJ_H */
