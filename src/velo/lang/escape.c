/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The scoped-pool escape predicate. Design and every clause's
 * reasoning: docs/scoped-pools-design.md §3; the contract is escape.h's.
 *
 * HOW THE PROOF IS SHAPED. Every by-reference expression gets a CLASS, a
 * two-bit set:
 *
 *   FRESH  the value MAY have been minted inside the scope (after the mark);
 *   OUTER  the value MAY alias storage that existed before the mark.
 *
 * The two bits answer two different questions, and the design's single
 * word "fresh" conflated them (recorded in §9 as B8): a SINK — a position
 * that keeps a value past the scope — is an escape when the value MAY be
 * fresh (the FRESH bit), while a MUTATION — a store into, or growth of, a
 * container or struct — is safe only when the target is PRIVATE to the scope
 * (FRESH and NOT OUTER). `x = outer if c else []` followed by `append(x, s)`
 * mutates the outer list on one path; a "fresh by default" rule admitted it.
 * Words (int/float/bool/enum/char/None) have class 0 and are never tracked.
 *
 * Bindings are FLAT (the checker has no block scopes), so a binding is
 * ITERATION-FRESH ("local") only when every read of it in the task lies inside
 * the scope and is DEFINITELY ASSIGNED earlier in the same pass (a small
 * must-assignment dataflow, da_*). A local binding's class is the join of
 * every value written to it (a fixpoint, fix_*); any other binding reads as
 * OUTER and every FRESH value written to it is a sink.
 *
 * A user callee is walked under the shared interprocedural discipline
 * (velo_lang_escape_callee_visit) as a CALLEE FRAME: its parameters (a
 * method's `self` included) carry the call site's argument classes, its own
 * bindings are frame-local (they die with the frame, so writing to them is no
 * sink), its returns and yields become the call's result (which the caller
 * reads as FRESH|OUTER). The mutation and handle rules hold in every frame. A
 * protocol method call walks every satisfier's method; a call that cycles
 * back into a callee frame the walk is in is admitted only when that frame's
 * classes cover it (cycle_covered), else the frame is walked again with the
 * classes the call brought (callee_body's fixpoint).
 *
 * DEEP MODE. A field or element read out of a fresh value is MIXED by
 * default: the container may hold a value from before the mark. The predicate
 * first walks in DEEP mode, where a third bit, REACH, marks a fresh value
 * whose interior may reach mutable storage from before the mark (set where a
 * literal, a constructor or a task's return builds one from such a value),
 * and a read out of a fresh value WITHOUT it is fresh too. That holds only
 * while no store puts a value reaching outer storage into a container after
 * it was built (the class does not follow a store), so DEEP mode refuses any
 * such store (deep_break) and the predicate then walks again without DEEP
 * mode. A user task's call is classed by what its returns
 * build (escape_returns_cls) in DEEP mode only.
 *
 * Every node kind without an arm is an escape (UNKNOWN_NODE): the default is
 * the decline, never the admission.
 *
 * The binders, the class fixpoint, the iteration-freshness dataflow and a
 * task's DEEP return class are escape_flow.c, the callee-frame walk and its
 * cycle fixpoint escape_callee.c, the hidden-spawn facts a call binds its
 * parameters by escape_spawn.c; the walk state these files share is
 * escape_internal.h. */

#include "velo/lang/escape.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/config.h" /* VELO_STRINGIFY */
#include "velo/lang/ast.h"
#include "velo/lang/crossing.h" /* the shared cells (velo_lang_cross_class_of) */
#include "velo/lang/escape_internal.h"
#include "velo/lang/exit_kind.h"
#include "velo/lang/exit_plan.h" /* velo_lang_exit_rewinds_loops */
#include "velo/lang/meta.h"
#include "velo/lang/native.h" /* velo_nat_park_timed_operands, the rows */
#include "velo/lang/slot.h"   /* velo_lang_type_is_extern_handle */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/value.h" /* VELO_LANG_MAX_ARGS */
#include "velo/lang/waits.h" /* velo_lang_waits_destroy */

#include "typecheck_internal.h" /* struct_satisfies_protocol: the checker's rule */

/* ------------------------------------------------------------ reasons --- */

static const struct {
    const char *id;
    const char *text;
} g_reasons[VELO_LANG_ESCAPE_REASON_COUNT] = {
    [VELO_LANG_ESCAPE_NONE] = {"none", "nothing escapes"},
    [VELO_LANG_ESCAPE_NOT_A_SCOPE] = {"not-a-scope",
                                      "not a loop of this declaration (or an "
                                      "instance scope that is not a `for`)"},
    [VELO_LANG_ESCAPE_PARALLEL_LOOP] = {"parallel-loop",
                                        "a `parallel` loop is not a rewind "
                                        "scope"},
    [VELO_LANG_ESCAPE_YIELD_IN_SCOPE] = {"yield-in-scope",
                                         "the scope suspends at a `yield` "
                                         "while its consumer mints into the "
                                         "same storage"},
    [VELO_LANG_ESCAPE_LAZY_PULL] = {"lazy-pull",
                                    "an iteration over a lazy generator pull "
                                    "(the generator's state is minted by an "
                                    "earlier pass; see the instance scope)"},
    [VELO_LANG_ESCAPE_AWAIT_OUTER_FUTURE] =
        {"await-outer-future",
         "the scope awaits a future it did not mint this pass: the VM caches "
         "the first await's result copy in the cell, which outlives the "
         "pass"},
    [VELO_LANG_ESCAPE_RETURN] = {"return",
                                 "a value minted in the scope is returned"},
    [VELO_LANG_ESCAPE_FAIL] = {"fail",
                               "a value minted in the scope is failed or "
                               "raised"},
    [VELO_LANG_ESCAPE_PROPAGATE] = {"propagate",
                                    "a `!` propagates an error value out of "
                                    "the scope"},
    [VELO_LANG_ESCAPE_OUTER_BINDING] = {"outer-binding",
                                        "a value minted in the scope is bound "
                                        "to a name that outlives the pass"},
    [VELO_LANG_ESCAPE_OUTER_MUTATION] = {"outer-mutation",
                                         "a store into, or growth of, a list "
                                         "or struct not private to the scope"},
    [VELO_LANG_ESCAPE_DICT_SET_STORE] = {"dict-set-store",
                                         "a dict/set store into one not "
                                         "private to the scope (it keeps the "
                                         "key and grows)"},
    [VELO_LANG_ESCAPE_OUTER_RECEIVER] = {"outer-receiver",
                                         "an implicit dunder runs on a "
                                         "receiver not private to the scope"},
    [VELO_LANG_ESCAPE_DISPATCH] = {"dispatch",
                                   "a method dispatch whose targets cannot "
                                   "be judged (a sum receiver, a generic or "
                                   "a missing target)"},
    [VELO_LANG_ESCAPE_FUNC_VALUE_CALL] = {"func-value-call",
                                          "a call through a function value "
                                          "cannot be walked"},
    [VELO_LANG_ESCAPE_SHARED_ARG] = {"shared-arg",
                                     "a mutable value not private to the "
                                     "scope is handed to a callee that may "
                                     "change it"},
    [VELO_LANG_ESCAPE_UNKNOWN_CALLEE] = {"unknown-callee",
                                         "a call whose target the walk cannot "
                                         "resolve"},
    [VELO_LANG_ESCAPE_CALLEE_CYCLE] = {"callee-cycle",
                                       "a recursive call its open frame does "
                                       "not cover (an unresolved proof "
                                       "escapes)"},
    [VELO_LANG_ESCAPE_CALLEE_DEPTH] = {"callee-depth",
                                       "the call chain is deeper than "
                                       "VELO_LANG_ESCAPE_MAX_DEPTH"},
    [VELO_LANG_ESCAPE_EXTERN_ARG] = {"extern-arg",
                                     "a value from the scope is handed to "
                                     "`@extern` C code"},
    [VELO_LANG_ESCAPE_RETAINING_BUILTIN] = {"retaining-builtin",
                                            "a value minted in the scope is "
                                            "handed to a builtin not known to "
                                            "only read it"},
    [VELO_LANG_ESCAPE_SPAWN_SHARES] = {"spawn-shares",
                                       "a value minted in the scope crosses a "
                                       "spawn shared, not copied"},
    [VELO_LANG_ESCAPE_SEND_SHARES] = {"send-shares",
                                      "a value minted in the scope crosses a "
                                      "channel shared, not copied"},
    [VELO_LANG_ESCAPE_MINTS_HANDLE] = {"mints-handle",
                                       "the scope mints a channel or a "
                                       "closure"},
    [VELO_LANG_ESCAPE_CARRY_CAP] = {"carry-cap",
                                    "more bindings and fields would carry "
                                    "across the rewind than a scope carries "
                                    "(" VELO_STRINGIFY(
                                        VELO_LANG_SCOPE_MAX_CARRY) ")"},
    [VELO_LANG_ESCAPE_UNKNOWN_NODE] = {"unknown-node",
                                       "a construct the escape walk has no "
                                       "rule for"},
    [VELO_LANG_ESCAPE_BUDGET] = {"budget",
                                 "the interprocedural walk budget ran out"},
    [VELO_LANG_ESCAPE_OOM] = {"oom", "out of memory while proving the scope"},
};

const char *
velo_lang_escape_reason_id(velo_lang_escape_reason_t reason)
{
    if ((unsigned)reason >= (unsigned)VELO_LANG_ESCAPE_REASON_COUNT) {
        return "unknown";
    }
    return g_reasons[reason].id;
}

const char *
velo_lang_escape_reason_text(velo_lang_escape_reason_t reason)
{
    if ((unsigned)reason >= (unsigned)VELO_LANG_ESCAPE_REASON_COUNT) {
        return "unknown reason";
    }
    return g_reasons[reason].text;
}

/* ------------------------------------------------ the shared discipline --- */

velo_lang_callee_admit_t
velo_lang_escape_callee_visit(const velo_ast_node_t *callee,
                              const velo_ast_node_t *const *seen, int nseen,
                              velo_lang_escape_body_fn body, void *ctx,
                              bool *escapes)
{
    if (callee == NULL) {
        return VELO_LANG_CALLEE_UNRESOLVED;
    }
    if (callee->b == NULL) {
        return velo_lang_meta_is_native(callee) ? VELO_LANG_CALLEE_TRUSTED
                                                : VELO_LANG_CALLEE_EXTERN;
    }
    for (int i = 0; i < nseen; i++) {
        if (seen[i] == callee) {
            return VELO_LANG_CALLEE_CYCLE;
        }
    }
    if (nseen >= VELO_LANG_ESCAPE_MAX_DEPTH) {
        return VELO_LANG_CALLEE_DEPTH;
    }
    const velo_ast_node_t *seen2[VELO_LANG_ESCAPE_MAX_DEPTH + 1];
    for (int i = 0; i < nseen; i++) {
        seen2[i] = seen[i];
    }
    seen2[nseen] = callee;
    *escapes = body(ctx, callee, seen2, nseen + 1);
    return VELO_LANG_CALLEE_WALKED;
}

/* ----------------------------------------------------- type-kind facts --- */

static velo_lang_type_kind_t
tkind(const velo_lang_type_t *t)
{
    return t != NULL ? t->kind : VELO_LT_ANY;
}

/* A self-contained machine word: reading, copying or storing one carries no
 * pointer into any pool or arena. A NULL (unrecorded) type is NOT a word. */
bool
escape_t_word(const velo_lang_type_t *t)
{
    switch (tkind(t)) {
    case VELO_LT_INT:
    case VELO_LT_FLOAT:
    case VELO_LT_BOOL:
    case VELO_LT_NONE:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        return t != NULL;
    default:
        return false;
    }
}

/* A `str` or `bytes`: one string object, which a carry copies across a
 * rewind as one (cgcarry.h natively, the string pool on the VM). */
bool
escape_t_text(const velo_lang_type_t *t)
{
    return tkind(t) == VELO_LT_STRING || tkind(t) == VELO_LT_BYTES;
}

static bool
t_byref(const velo_lang_type_t *t)
{
    return !escape_t_word(t);
}

/* DEC-SP-5's handle kinds: a file / socket / channel is minted into the VM's
 * handle pools / native handle tables, which a scope mark does not cover (a
 * File or Socket mint is admitted: t_pool_handle). A FUNCTION VALUE is
 * different: its record lives in the VM's struct arena / native's task arena
 * -- exactly what a rewind reclaims -- so declining a scope that mints one
 * (directly, or through a callee returning one) is what keeps a rewind from
 * freeing a LIVE record (a use-after-free), not bookkeeping. Pinned:
 * esc_mints_closure, esc_mints_closure_via_callee
 * (tests/lang_cases/escape.velo). */
static bool
t_handle_kind(velo_lang_type_kind_t k)
{
    return k == VELO_LT_FILE || k == VELO_LT_SOCKET || k == VELO_LT_CHAN ||
           k == VELO_LT_FUNC;
}

/* A POOL HANDLE: a File or a Socket. Its record is malloc'd into the task's
 * handle pool (velo_lang_file_new / velo_lang_socket_new, the same calls on
 * both backends), which no scope mark covers and only the task's teardown
 * frees; a spawn MOVES it to the child's pool. So a scope may mint one, hand
 * it to any builtin and move it into a spawn: the rewind frees nothing it
 * points at, and no close moves (DEC-SP-5 (c),
 * docs/memory-management-v3-design.md §2.6). */
static bool
t_pool_handle(const velo_lang_type_t *t)
{
    velo_lang_type_kind_t k = tkind(t);
    return k == VELO_LT_FILE || k == VELO_LT_SOCKET;
}

/* A by-ref value no callee can GROW or store a scope value into: an
 * immutable str/bytes/range, or a handle (a file/socket/channel lives
 * outside the pools and arena a rewind touches; a channel's buffer is
 * malloc'd and a send COPIES — the send sink judges that; a closure's record
 * is IMMUTABLE once minted -- its captures are a snapshot -- so nothing can
 * be stored into it, though it lives in the arena: an
 * OUTER one was minted below the scope's mark and survives the rewind), or
 * an opaque `@extern` handle (a foreign pointer whose pointee velo never
 * reads, so nothing stored there reaches a velo value again; a callee keeping
 * a fresh ARGUMENT is the extern-arg rule's).
 * Handing an OUTER one of these to a callee is not DEC-SP-9's
 * shared-argument hazard. */
static bool
t_immutable(const velo_lang_type_t *t)
{
    velo_lang_type_kind_t k = tkind(t);
    return k == VELO_LT_STRING || k == VELO_LT_BYTES || k == VELO_LT_RANGE ||
           (t != NULL && t_handle_kind(k)) ||
           velo_lang_type_is_extern_handle(t);
}

/* Does @p t carry a channel or a function value anywhere in its element
 * structure (an error union's ok type included)? A pool handle is no such
 * mint (t_pool_handle). A FUNC's recorded signature (its `elems` / `elem`)
 * is walked too. */
static bool
t_contains_handle(const velo_lang_type_t *t, int depth)
{
    if (t == NULL || depth > 8) {
        return t == NULL ? false : true;
    }
    if (t_handle_kind(t->kind) && !t_pool_handle(t)) {
        return true;
    }
    if (t_contains_handle(t->elem, depth + 1) ||
        t_contains_handle(t->key, depth + 1)) {
        return true;
    }
    for (uint32_t i = 0; i < t->nelems; i++) {
        if (t_contains_handle(t->elems[i], depth + 1)) {
            return true;
        }
    }
    return false;
}

/* A value of @p t holds no mutable storage anywhere inside it: a word, an
 * immutable str/bytes/range, a file/socket/channel handle (a channel's queue
 * is outside every pool and arena), or a tuple of those. Its interior is
 * never REACH. A NULL type is not a leaf. */
static bool
t_leaf(const velo_lang_type_t *t, int depth)
{
    if (t == NULL || depth > 8) {
        return false;
    }
    if (escape_t_word(t)) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
    case VELO_LT_RANGE:
    case VELO_LT_FILE:
    case VELO_LT_SOCKET:
    case VELO_LT_CHAN:
        return true;
    case VELO_LT_TUPLE:
        for (uint32_t i = 0; i < t->nelems; i++) {
            if (!t_leaf(t->elems[i], depth + 1)) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}

/* A container kind whose elements all exist before a `for` over it starts:
 * its loop variable aliases pre-existing storage and is minted by nothing. A
 * str (one fresh char string per pass), a channel (a recv per pass) or
 * anything else is a PER-PASS mint. */
static bool
t_materialised(const velo_lang_type_t *t)
{
    switch (tkind(t)) {
    case VELO_LT_LIST:
    case VELO_LT_TUPLE:
    case VELO_LT_SET:
    case VELO_LT_DICT:
    case VELO_LT_ARRAY:
    case VELO_LT_RANGE:
        return t != NULL;
    default:
        return false;
    }
}

/* Could an operation on a value of @p t run a user dunder on a struct inside
 * it (struct equality / hashing / rendering / ordering)? A FUNC's signature
 * positions are walked like a tuple's: conservative. A channel is not: what
 * a builtin does with one (`len`, `close`, a receive, its rendering and
 * identity) never touches a queued message's value; a send's message is its
 * own argument. */
static bool
t_struct_bearing(const velo_lang_type_t *t, int depth)
{
    if (t == NULL || depth > 8) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_CHAN:
        return false;
    case VELO_LT_STRUCT:
        return t->sdecl == NULL || !t->sdecl->flag; /* an @extern handle has
                                                     * no velo methods */
    case VELO_LT_SUM:
    case VELO_LT_PROTOCOL:
    case VELO_LT_ANY:
    case VELO_LT_VAR:
        return true;
    default:
        break;
    }
    if ((t->elem != NULL && t_struct_bearing(t->elem, depth + 1)) ||
        (t->key != NULL && t_struct_bearing(t->key, depth + 1))) {
        return true;
    }
    for (uint32_t i = 0; i < t->nelems; i++) {
        if (t_struct_bearing(t->elems[i], depth + 1)) {
            return true;
        }
    }
    return false;
}

/* ---------------------------------------------------- copy-class table --- */

velo_lang_cross_class_t
velo_lang_cross_class_of(velo_lang_cross_edge_t edge,
                         const struct velo_lang_type *t)
{
    if (escape_t_word(t)) {
        return VELO_LANG_CROSS_WORD;
    }
    /* COPIED is exactly a COPY cell of the shared crossing
     * table (crossing.c) — the cells the VM's spawn snapshot / channel
     * envelope and native's E1/E7 read (a native DECLINE is vacuous: the
     * program then never runs natively). On a spawn a str SHARES and a
     * Socket/File MOVES, on a channel an Array is REFUSED: none of them is
     * COPIED. The one MECHANISM override: an `@extern` handle is a bare C
     * pointer, never a velo struct, so neither backend copies it (the VM's
     * spawn copy skips its EXTERN tag, native's byref_copy_kind shares it).
     * A NULL / gradual type is an unresolved row, SHARED. */
    if (tkind(t) == VELO_LT_STRUCT && t->sdecl != NULL && t->sdecl->flag) {
        return VELO_LANG_CROSS_SHARED;
    }
    return velo_lang_crossing(edge, velo_lang_cross_row_of(tkind(t))).mode ==
                   VELO_LANG_CROSS_MODE_COPY
               ? VELO_LANG_CROSS_COPIED
               : VELO_LANG_CROSS_SHARED;
}

/* ------------------------------------------------------- the walk state --- */

/* A value read OUT OF a value of class @p c: an element of a fresh container
 * may itself be a pre-existing value that was stored into it, unless DEEP
 * mode knows its interior is fresh. */
cls_t
escape_elem_of(const frame_t *f, cls_t c)
{
    if ((c & CLS_FRESH) == 0) {
        return c;
    }
    if (f->deep && (c & (CLS_OUTER | CLS_REACH)) == 0) {
        return CLS_FRESH;
    }
    return CLS_MIXED;
}

/* A value of class @p c is PRIVATE to the scope: minted in it and not
 * possibly pre-existing (its interior may still reach outer storage). */
static bool
cls_private(cls_t c)
{
    return (c & (CLS_FRESH | CLS_OUTER)) == CLS_FRESH;
}

/* The REACH a value of class @p v and type @p t lends a container built
 * around it. */
static cls_t
reach_of(cls_t v, const velo_lang_type_t *t)
{
    return !t_leaf(t, 0) && (v & (CLS_OUTER | CLS_REACH)) != 0 ? CLS_REACH : 0u;
}

bool
escape_refuse(ctx_t *c, const frame_t *f, velo_lang_escape_reason_t r,
              const velo_ast_node_t *n)
{
    if (c->why.reason == VELO_LANG_ESCAPE_NONE) {
        c->why.reason = r;
        c->why.node = n;
        c->why.decl = f != NULL ? f->decl : c->task;
    }
    return true;
}

static bool
text_eq(const char *a, uint32_t al, const char *b, uint32_t bl)
{
    return al == bl && (al == 0 || memcmp(a, b, al) == 0);
}

nm_t *
escape_nm_find(const frame_t *f, const char *t, uint32_t l)
{
    for (size_t i = 0; i < f->n; i++) {
        if (text_eq(f->names[i].text, f->names[i].len, t, l)) {
            return &f->names[i];
        }
    }
    return NULL;
}

bool
escape_nm_add(frame_t *f, const char *t, uint32_t l, bool local, cls_t cls)
{
    if (t == NULL || l == 0 || escape_nm_find(f, t, l) != NULL) {
        return true;
    }
    if (f->n == f->cap) {
        size_t nc = f->cap == 0 ? 16 : f->cap * 2;
        nm_t *g = realloc(f->names, nc * sizeof(*g));
        if (g == NULL) {
            return false;
        }
        f->names = g;
        f->cap = nc;
    }
    f->names[f->n++] = (nm_t){.text = t, .len = l, .cls = cls, .local = local};
    return true;
}

ptrdiff_t
escape_nm_index(const frame_t *f, const char *t, uint32_t l)
{
    for (size_t i = 0; i < f->n; i++) {
        if (text_eq(f->names[i].text, f->names[i].len, t, l)) {
            return (ptrdiff_t)i;
        }
    }
    return -1;
}

/* The class a READ of name @p t yields in frame @p f. A CARRIED binding may
 * hold a value from before the mark (the first, or one kept) or one minted in
 * the scope (a write, or the copy put back after a rewind) on any pass. A
 * CARRIED FUTURE is read in the region only after the pass wrote it: the
 * class of what it wrote. */
static cls_t
name_cls(const frame_t *f, const char *t, uint32_t l)
{
    const nm_t *e = escape_nm_find(f, t, l);
    if (e != NULL && e->carried) {
        return e->fut ? e->cls : CLS_MIXED;
    }
    if (e == NULL || !e->local) {
        return CLS_OUTER;
    }
    return e->cls;
}

/* ------------------------------------------------------ AST resolution --- */

static const velo_ast_node_t *
method_of(const velo_ast_node_t *decl, const char *name, uint32_t len)
{
    if (decl == NULL || decl->b == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < decl->b->items.count; i++) {
        const velo_ast_node_t *m = decl->b->items.items[i];
        if (m != NULL && m->kind == VELO_AST_TASK_DECL &&
            text_eq(m->text, m->text_len, name, len)) {
            return m;
        }
    }
    return NULL;
}

static bool
name_is_dunder(const char *t, uint32_t l)
{
    return l > 4 && t[0] == '_' && t[1] == '_' && t[l - 1] == '_' &&
           t[l - 2] == '_';
}

/* Can the dunder named @p t run IMPLICITLY (a builtin's argument, an
 * operator, a key, a crossing)? Every dunder but `__iter__`: the checker
 * lowers each `for` and comprehension over a struct to an explicit
 * `.__iter__()` call, and no iterable-taking builtin accepts a struct, so
 * iteration is only ever the explicit method call dunder_check never sees. */
static bool
dunder_runs_implicitly(const char *t, uint32_t l)
{
    return name_is_dunder(t, l) && !text_eq(t, l, "__iter__", 8);
}

/* Does @p n lie in @p root's subtree (pointer identity)? */
typedef struct {
    const velo_ast_node_t *n;
} subtree_has_q_t;

static velo_ast_visit_t
subtree_has_visit(const velo_ast_node_t *root, void *ctx)
{
    const velo_ast_node_t *n = ((subtree_has_q_t *)ctx)->n;
    if (root == n) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has(const velo_ast_node_t *root, const velo_ast_node_t *n)
{
    subtree_has_q_t q = {n};
    return velo_ast_visit(root, subtree_has_visit, &q);
}

typedef struct {
    velo_ast_kind_t k;
} subtree_has_kind_q_t;

static velo_ast_visit_t
subtree_has_kind_visit(const velo_ast_node_t *n, void *ctx)
{
    velo_ast_kind_t k = ((subtree_has_kind_q_t *)ctx)->k;
    if (n->kind == k) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_has_kind(const velo_ast_node_t *n, velo_ast_kind_t k)
{
    subtree_has_kind_q_t q = {k};
    return velo_ast_visit(n, subtree_has_kind_visit, &q);
}

/* A pattern binds a name: a capture, or a refinement `T as name`.
 * (velo_ast_subtree_writes_name lists both forms too.) */
bool
escape_pattern_binds(const velo_ast_node_t *p)
{
    return p != NULL && p->kind == VELO_AST_PATTERN && p->text_len > 0 &&
           (p->aux == VELO_AST_PAT_CAPTURE || p->aux == VELO_AST_PAT_REFINE);
}

/* Is @p name a value binding of @p decl (a parameter, or written anywhere in
 * its body)? A CALL whose callee IDENT is one is a call through a function
 * value, not a builtin. */
static bool decl_binds_name(const velo_ast_node_t *decl, const char *t,
                            uint32_t l);
static bool frame_binds_name(const frame_t *f, const char *t, uint32_t l);

typedef struct {
    const char *t;
    uint32_t l;
} subtree_binds_name_q_t;

static velo_ast_visit_t
subtree_binds_name_visit(const velo_ast_node_t *n, void *ctx)
{
    const char *t = ((subtree_binds_name_q_t *)ctx)->t;
    uint32_t l = ((subtree_binds_name_q_t *)ctx)->l;
    if (escape_pattern_binds(n) && text_eq(n->text, n->text_len, t, l)) {
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_LAMBDA) {
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *p = n->items.items[i];
            if (p != NULL && text_eq(p->text, p->text_len, t, l)) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_binds_name(const velo_ast_node_t *n, const char *t, uint32_t l)
{
    subtree_binds_name_q_t q = {t, l};
    return velo_ast_visit(n, subtree_binds_name_visit, &q);
}

static bool
decl_binds_name(const velo_ast_node_t *decl, const char *t, uint32_t l)
{
    if (decl == NULL || decl->kind != VELO_AST_TASK_DECL) {
        return false;
    }
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *p = decl->items.items[i];
        if (p != NULL && text_eq(p->text, p->text_len, t, l)) {
            return true;
        }
    }
    return velo_ast_subtree_writes_name(decl->b, t, l) ||
           subtree_binds_name(decl->b, t, l);
}

/* decl_binds_name for @p f's decl, through the frame's memo when it has one
 * (bind_memo_t). */
static bool
frame_binds_name(const frame_t *f, const char *t, uint32_t l)
{
    bind_memo_t *m = f->memo;
    if (m == NULL) {
        return decl_binds_name(f->decl, t, l);
    }
    for (unsigned i = 0; i < m->n; i++) {
        if (text_eq(m->e[i].text, m->e[i].len, t, l)) {
            return m->e[i].binds;
        }
    }
    bool binds = decl_binds_name(f->decl, t, l);
    unsigned slot;
    if (m->n < BIND_MEMO_LEN) {
        slot = m->n++;
    } else {
        slot = m->next;
        m->next = (m->next + 1) % BIND_MEMO_LEN;
    }
    m->e[slot].text = t;
    m->e[slot].len = l;
    m->e[slot].binds = binds;
    return binds;
}

static bool
call_is_kind(const velo_ast_node_t *n, velo_ast_call_kind_t k)
{
    return n != NULL && n->kind == VELO_AST_CALL &&
           velo_ast_call_kind_applies(n) && n->aux == (int32_t)k;
}

/* The generator declaration a `for` iterable lazily pulls, or NULL — the
 * flat/dotted task form and the concrete-struct method form, the same two
 * the VM's for_iter_gen_fn recognises (native_gen_lazy_callee reads this
 * TU's rule). Wider than
 * the VM's for_iter_gen_fn and velo_lang_iter_lazy_pull_lowered (it ignores
 * the binding/coop conditions that make a backend collect eagerly): reading a
 * pull where a backend collects only ever declines an ITERATION. */
const velo_ast_node_t *
escape_lazy_pull_decl(const velo_ast_node_t *it)
{
    if (it != NULL && it->kind == VELO_AST_TRYPROP) {
        it = it->a;
    }
    if (it == NULL || it->kind != VELO_AST_CALL || it->a == NULL) {
        return NULL;
    }
    const velo_ast_node_t *d = NULL;
    if (call_is_kind(it, VELO_AST_CALL_USER_TASK)) {
        d = it->resolved_decl;
    } else if (it->a->kind == VELO_AST_ATTR &&
               it->a->aux != VELO_AST_ATTR_MODULE_MEMBER && it->a->a != NULL &&
               it->a->a->rtype != NULL &&
               it->a->a->rtype->kind == VELO_LT_STRUCT) {
        d = method_of(it->a->a->rtype->sdecl, it->a->text, it->a->text_len);
    }
    return d != NULL && d->is_generator ? d : NULL;
}

/**
 * @brief The generator declaration FOR @p loop pulls LAZILY, or NULL:
 * its iterable — through a fallible pull's `!` — is a call to a
 * generator task (flat or module-dotted) or to a generator METHOD of a
 * concrete struct, and the loop is neither `coop` nor `parallel`. The rule
 * the VM's for_iter_gen_fn applies; only meaningful after the recording
 * check (it reads the call stamps and @c rtype).
 *
 * WIDER than what a backend LOWERS lazily (it ignores the binding
 * conditions that make one collect eagerly) — see
 * @ref velo_lang_for_lazy_pull_lowered for that.
 *
 * READERS (keep this list exact):
 *   - escape.c  velo_lang_for_lazy_pull_lowered (escape.c's own rewind
 *     predicate reads the static lazy_pull_decl it wraps)
 */
static const velo_ast_node_t *
velo_lang_for_lazy_pull_decl(const velo_ast_node_t *loop)
{
    if (loop == NULL || loop->kind != VELO_AST_FOR || loop->flag ||
        loop->is_parallel) {
        return NULL;
    }
    return escape_lazy_pull_decl(loop->b);
}

/* The tparam test rejects only the generic TEMPLATE: call sites resolve to
 * the monomorphized clone (empty tparam list), so a generic generator pulls
 * lazily per instantiation on both backends. A FALLIBLE generator pulls
 * lazily too (since FALLIBLE-GEN slice 2b): its failure travels the step's
 * third outcome and the pull site propagates at the loop's exit. Module-
 * dotted pulls are lazy (the call's USER_TASK stamp covers both spellings). */
const velo_ast_node_t *
velo_lang_iter_lazy_pull_lowered(const velo_ast_node_t *it)
{
    const velo_ast_node_t *d = escape_lazy_pull_decl(it);
    if (d == NULL || d->b == NULL || velo_ast_decl_is_generic(d)) {
        return NULL;
    }
    const velo_ast_node_t *call = it;
    if (call->kind == VELO_AST_TRYPROP) {
        call = call->a;
    }
    /* The method form binds after `self`; a task call from parameter 0. */
    size_t self_off = call_is_kind(call, VELO_AST_CALL_USER_TASK) ? 0u : 1u;
    velo_bind_result_t res;
    char errbuf[128];
    const velo_ast_node_t *at = NULL;
    if (d->items.count < self_off ||
        velo_ast_bind_call(call, d, self_off, VELO_LANG_MAX_ARGS, &res, errbuf,
                           sizeof errbuf, &at) < 0 ||
        res.vararg_param != NULL || res.kwargs_param != NULL) {
        return NULL;
    }
    return d;
}

const velo_ast_node_t *
velo_lang_for_lazy_pull_lowered(const velo_ast_node_t *loop)
{
    if (velo_lang_for_lazy_pull_decl(loop) == NULL) {
        return NULL; /* not a FOR, coop / parallel, or no lazy shape */
    }
    return velo_lang_iter_lazy_pull_lowered(loop->b);
}

/* -------------------------------------------------- expression classes --- */

static bool
call_is_array_new(const velo_ast_node_t *n)
{
    return n->a != NULL && n->a->kind == VELO_AST_INDEX &&
           n->aux == (int32_t)VELO_AST_CALL_BUILTIN_ARRAY_NEW;
}

/* `set()` / `dict()` / `list()` with no argument: a new, empty container —
 * as private as the `[]` / `{}` literal (unless the name is a local binding,
 * i.e. a call through a function value). */
static bool
call_is_empty_ctor(const frame_t *f, const velo_ast_node_t *n)
{
    const velo_ast_node_t *c = n->a;
    if (c == NULL || c->kind != VELO_AST_IDENT || n->items.count != 0 ||
        frame_binds_name(f, c->text, c->text_len)) {
        return false;
    }
    return text_eq(c->text, c->text_len, "set", 3) ||
           text_eq(c->text, c->text_len, "dict", 4) ||
           text_eq(c->text, c->text_len, "list", 4);
}

typedef struct {
    int returns;
    bool all_fresh;
} ret_scan_t;

static velo_ast_visit_t
ret_scan_visit(const velo_ast_node_t *n, void *ctx)
{
    ret_scan_t *q = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* its returns are not the task's */
    }
    if (n->kind == VELO_AST_RETURN) {
        q->returns++;
        const velo_ast_node_t *e = n->a;
        if (e == NULL || e->kind != VELO_AST_CALL ||
            !velo_ast_call_kind_applies(e) ||
            e->aux != (int32_t)VELO_AST_CALL_STRUCT_CTOR) {
            q->all_fresh = false;
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Does every `return` of user task @p d hand back a struct CONSTRUCTED right
 * there? Then a call's result is a fresh object of the caller's scope however
 * the arguments flowed, as a constructor written in the scope is. */
static bool
task_returns_fresh_struct(const velo_ast_node_t *d)
{
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
        d->is_generator || velo_ast_decl_is_generic(d)) {
        return false;
    }
    ret_scan_t q = {0, true};
    (void)velo_ast_visit(d->b, ret_scan_visit, &q);
    return q.returns > 0 && q.all_fresh;
}

static const velo_ast_node_t *arg_value(const velo_ast_node_t *a);

/* The REACH of a literal / constructor built from @p n's items (a DICT's
 * keys and values alike). */
static cls_t
items_reach(const frame_t *f, const velo_ast_node_t *n)
{
    cls_t r = 0;
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *a = arg_value(n->items.items[i]);
        if (a != NULL) {
            r |= reach_of(escape_ecls(f, a), a->rtype);
        }
    }
    return r;
}

/* Does a construction of struct @p t run a field DEFAULT whose value may
 * reach storage from before the mark? Each default is classed in an empty
 * frame (a name it reads is OUTER), whether or not this call omits it:
 * conservative. A default nested past ESCAPE_DEFAULT_DEPTH answers yes. */
#define ESCAPE_DEFAULT_DEPTH 8

static bool
ctor_default_reaches(const frame_t *f, const velo_lang_type_t *t)
{
    const velo_ast_node_t *sd = t != NULL ? t->sdecl : NULL;
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL || f->ctx == NULL ||
        f->ctx->default_depth >= ESCAPE_DEFAULT_DEPTH) {
        return true;
    }
    frame_t df = {.ctx = f->ctx, .deep = f->deep, .decl = sd};
    bool hit = false;
    f->ctx->default_depth++;
    for (size_t i = 0; !hit && i < sd->items.count; i++) {
        const velo_ast_node_t *fd = sd->items.items[i];
        if (fd != NULL && fd->kind == VELO_AST_FIELD && fd->b != NULL &&
            !t_leaf(fd->rtype, 0)) {
            hit = (escape_ecls(&df, fd->b) & (CLS_OUTER | CLS_REACH)) != 0;
        }
    }
    f->ctx->default_depth--;
    return hit;
}

/* A container type whose elements (a Dict's keys and values) are leaves. */
static bool
t_leaf_elems(const velo_lang_type_t *t)
{
    return t != NULL && (t->elem == NULL || t_leaf(t->elem, 0)) &&
           (t->key == NULL || t_leaf(t->key, 0));
}

/* DEEP mode's class of free call @p n of a user task: what its
 * returns hand back with each parameter bound to the class the call itself
 * binds it to (escape_call_param_cls), so a task handing back its parameter
 * keeps the argument's class, not every argument's. A parameter bound to a
 * scope's carried root binds MIXED|REACH: a returns frame does not model the
 * carried field reads the callee walk classes MIXED. A call that is a hidden
 * spawn natively answers FRESH too, whatever its returns: its result is a
 * copy the caller adopts in the pass. */
static cls_t
call_returns_cls(const frame_t *f, const velo_ast_node_t *n)
{
    ctx_t *c = f->ctx;
    const velo_ast_node_t *d = n->resolved_decl;
    velo_bind_result_t res = {0};
    char errbuf[96];
    const velo_ast_node_t *at = NULL;
    cls_t r;
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
        velo_ast_decl_is_generic(d) ||
        velo_ast_bind_call(n, d, 0, VELO_AST_BIND_MAX, &res, errbuf,
                           sizeof errbuf, &at) != 0) {
        r = escape_returns_cls(c, d, NULL, 0);
    } else {
        cls_t pcls[VELO_AST_BIND_MAX + 3];
        size_t np = escape_call_param_cls(c, f, n, d, NULL, &res, pcls);
        for (int i = 0; i < res.nfixed && (size_t)i < np; i++) {
            if (res.fixed_src[i] >= 0 &&
                escape_names_carried_root(c, f, arg_value(res.fixed[i]))) {
                pcls[i] = CLS_MIXED | CLS_REACH;
            }
        }
        r = escape_returns_cls(c, d, pcls, np);
    }
    return escape_call_hides_spawn(c, n) ? r | CLS_FRESH : r;
}

/* DEEP mode: is @p n a call to a fallible user task? Then @p *ok is the
 * class of its OK half: exactly what the task's `return`s hand back (an
 * error leaves by a failed exit, never by a `return`), so it is classed as
 * a call of an infallible task is. Only a binding of that half alone may use
 * it (escape_arm_subject_cls); the whole value stays MIXED. */
static bool
fallible_ok_cls(const frame_t *f, const velo_ast_node_t *n, cls_t *ok)
{
    if (n == NULL || n->kind != VELO_AST_CALL || !f->deep || f->ctx == NULL ||
        tkind(n->rtype) != VELO_LT_ERRUNION ||
        !call_is_kind(n, VELO_AST_CALL_USER_TASK)) {
        return false;
    }
    *ok = call_returns_cls(f, n);
    return true;
}

cls_t
escape_arm_subject_cls(const frame_t *f, const velo_ast_node_t *match,
                       const velo_ast_node_t *pat, cls_t subj)
{
    cls_t ok = 0;
    if (match == NULL || pat == NULL || pat->kind != VELO_AST_PATTERN ||
        pat->aux != VELO_AST_PAT_CAPTURE ||
        !fallible_ok_cls(f, match->a, &ok)) {
        return subj;
    }
    for (size_t i = 0; i < match->items.count; i++) {
        const velo_ast_node_t *arm = match->items.items[i];
        if (arm != NULL && arm->a == pat) {
            return ok;
        }
    }
    return subj;
}

cls_t
escape_ecls(const frame_t *f, const velo_ast_node_t *n)
{
    if (n == NULL || escape_t_word(n->rtype)) {
        return 0;
    }
    switch (n->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_CHAR:
    case VELO_AST_DURATION:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
        return 0;
    case VELO_AST_STRING:
    case VELO_AST_FSTRING:
    case VELO_AST_BYTES:
        return CLS_FRESH;
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_DICT:
    case VELO_AST_SET:
        return CLS_FRESH | items_reach(f, n);
    case VELO_AST_COMPREHENSION:
        return CLS_FRESH | (t_leaf_elems(n->rtype) ? 0u : CLS_REACH);
    case VELO_AST_LAMBDA:
    case VELO_AST_SPAWN:
        return CLS_FRESH | CLS_REACH;
    case VELO_AST_IDENT:
        if (n->resolved_decl != NULL) {
            /* a task used as a value: a minted closure */
            return CLS_FRESH | CLS_REACH;
        }
        return name_cls(f, n->text, n->text_len);
    case VELO_AST_ATTR:
        if (n->aux == VELO_AST_ATTR_ENUM_MEMBER) {
            return 0;
        }
        if (n->aux == VELO_AST_ATTR_MODULE_MEMBER || n->aux < -1) {
            /* a function value / a reflected string */
            return CLS_FRESH | CLS_REACH;
        }
        if (escape_field_carried(f->ctx, f, n) >= 0) {
            return CLS_MIXED; /* a carried field, as a carried name */
        }
        return escape_elem_of(f, escape_ecls(f, n->a));
    case VELO_AST_INDEX:
        if (tkind(n->a->rtype) == VELO_LT_SHARED_DICT ||
            tkind(n->a->rtype) == VELO_LT_SHARED_LIST) {
            /* a read answers a copy (shared_coll.h) */
            return CLS_FRESH | (t_leaf(n->rtype, 0) ? 0u : CLS_REACH);
        }
        if (tkind(n->a->rtype) == VELO_LT_STRING) {
            /* `s[i]` mints a one-char str, as a `for` over a str does */
            return CLS_FRESH;
        }
        return escape_elem_of(f, escape_ecls(f, n->a));
    case VELO_AST_CALL:
        if (call_is_kind(n, VELO_AST_CALL_STRUCT_CTOR)) {
            return CLS_FRESH | items_reach(f, n) |
                   (ctor_default_reaches(f, n->rtype) ? CLS_REACH : 0u);
        }
        if (call_is_array_new(n) || call_is_empty_ctor(f, n) ||
            velo_ast_call_is_from_le_bytes(n)) {
            return CLS_FRESH;
        }
        if (call_is_kind(n, VELO_AST_CALL_BUILTIN_COPY) && n->items.count > 0) {
            /* a new top-level value sharing the receiver's members */
            cls_t rv = escape_ecls(f, n->items.items[0]);
            return CLS_FRESH | reach_of(rv == 0 ? CLS_MIXED : rv, n->rtype);
        }
        if (call_is_kind(n, VELO_AST_CALL_BUILTIN_DEEPCOPY)) {
            /* a new value at every depth but for the members it shares
             * (conduits, handles, an immutable leaf: crossing.c's
             * cross_deepcopy and codegen_copy.c) */
            return CLS_FRESH | (t_leaf(n->rtype, 0) ? 0u : CLS_REACH);
        }
        if (call_is_kind(n, VELO_AST_CALL_USER_TASK)) {
            /* a fallible call's result may be a failed exit's error value,
             * which no `return` builds */
            if (f->deep && f->ctx != NULL &&
                tkind(n->rtype) != VELO_LT_ERRUNION) {
                return call_returns_cls(f, n);
            }
            if (task_returns_fresh_struct(n->resolved_decl)) {
                return CLS_FRESH | CLS_REACH;
            }
        }
        return CLS_MIXED;
    case VELO_AST_BINARY:
        if (n->op == VELO_TOK_KW_AND || n->op == VELO_TOK_KW_OR) {
            /* An `and` / `or` chain: the operands' classes
             * joined, down the spine in a loop. */
            cls_t acc = 0;
            const velo_ast_node_t *c = n;
            while (c != NULL && c->kind == VELO_AST_BINARY &&
                   (c->op == VELO_TOK_KW_AND || c->op == VELO_TOK_KW_OR)) {
                acc |= escape_ecls(f, c->b);
                c = c->a;
            }
            return acc | escape_ecls(f, c);
        }
        return tkind(n->rtype) == VELO_LT_STRING ? CLS_FRESH : CLS_MIXED;
    case VELO_AST_COND:
        return escape_ecls(f, n->b) | escape_ecls(f, n->c);
    case VELO_AST_TRYPROP:
    case VELO_AST_KWARG:
        return escape_ecls(f, n->a);
    default:
        return CLS_MIXED;
    }
}

/* The class a `for` loop variable (or a dict-pair value target) is bound to
 * on each pass. The ITERATION scope's OWN loop's iterable was evaluated
 * before the mark, so a materialised one yields pre-existing values. */
cls_t
escape_loop_var_cls(const ctx_t *c, const frame_t *f,
                    const velo_ast_node_t *forn)
{
    const velo_ast_node_t *it = forn->b;
    cls_t base =
        (f->scope && forn == c->scope && c->kind == VELO_LANG_SCOPE_ITERATION)
            ? CLS_OUTER
            : escape_ecls(f, it);
    cls_t v = escape_elem_of(f, base);
    if (!t_materialised(it != NULL ? it->rtype : NULL)) {
        v |= CLS_FRESH; /* minted per pass */
    }
    return v;
}

cls_t
escape_comp_var_cls(const frame_t *f, const velo_ast_node_t *comp)
{
    cls_t v = escape_elem_of(f, escape_ecls(f, comp->c));
    if (!t_materialised(comp->c != NULL ? comp->c->rtype : NULL)) {
        v |= CLS_FRESH;
    }
    return v;
}

/* ------------------------------------------------------------ the check --- */

static bool chk_stmt(ctx_t *c, frame_t *f, const velo_ast_node_t *n);
static bool chk_expr(ctx_t *c, frame_t *f, const velo_ast_node_t *n);
static bool deep_break(ctx_t *c, frame_t *f, const velo_ast_node_t *v);

/* A FRESH by-ref value written to a name that is not iteration-fresh. Only
 * the root (scope) frame has outer names; a callee's bindings are its own. */
static bool
sink_bind(ctx_t *c, frame_t *f, const char *t, uint32_t l, cls_t v,
          const velo_lang_type_t *vt, const velo_ast_node_t *at)
{
    if (!f->scope || t == NULL || l == 0) {
        return false;
    }
    nm_t *e = escape_nm_find(f, t, l);
    if (e != NULL && e->carried) {
        if (t_byref(vt) && (v & CLS_FRESH) != 0) {
            e->carry_used = true; /* copied across the rewind */
        }
        return false;
    }
    if (e != NULL && e->local) {
        return false;
    }
    if (t_byref(vt) && (v & CLS_FRESH) != 0) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_OUTER_BINDING, at);
    }
    return false;
}

bool
escape_chk_block(ctx_t *c, frame_t *f, const velo_ast_node_t *b)
{
    if (b == NULL) {
        return false;
    }
    if (b->kind != VELO_AST_BLOCK) {
        return chk_stmt(c, f, b);
    }
    for (size_t i = 0; i < b->items.count; i++) {
        if (chk_stmt(c, f, b->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* Every user dunder method in the program (`__eq__`, `__hash__`, `__str__`,
 * …) — the code a builtin or an operator may run IMPLICITLY on a struct value
 * (set dedup, dict keys, rendering, structural equality of a field). */
static bool
collect_dunders(ctx_t *c)
{
    if (c->dunders_done) {
        return true;
    }
    c->dunders_done = true;
    size_t cap = 0;
    for (size_t i = 0; i < c->prog->items.count; i++) {
        const velo_ast_node_t *d = c->prog->items.items[i];
        if (d == NULL ||
            (d->kind != VELO_AST_STRUCT_DECL &&
             d->kind != VELO_AST_ENUM_DECL) ||
            d->b == NULL || velo_ast_decl_is_generic(d)) {
            continue;
        }
        for (size_t j = 0; j < d->b->items.count; j++) {
            const velo_ast_node_t *m = d->b->items.items[j];
            if (m == NULL || m->kind != VELO_AST_TASK_DECL || m->b == NULL ||
                !dunder_runs_implicitly(m->text, m->text_len)) {
                continue;
            }
            if (c->ndunders == cap) {
                size_t nc = cap == 0 ? 8 : cap * 2;
                const velo_ast_node_t **g = (const velo_ast_node_t **)realloc(
                    (void *)c->dunders, nc * sizeof(*g));
                if (g == NULL) {
                    return false;
                }
                c->dunders = g;
                cap = nc;
            }
            c->dunders[c->ndunders++] = m;
        }
    }
    return true;
}

#define DUNDER_REACH_DEPTH 8

/* The declarations an in-progress reach walk is inside (a cycle answers
 * false: its first visit decides, the other fields on the path still
 * decide), and the walk's depth. */
typedef struct {
    const ctx_t *c;
    const velo_ast_node_t *seen[DUNDER_REACH_DEPTH];
    int nseen;
} reach_t;

static bool dunder_reach_type(reach_t *q, const velo_lang_type_t *t, int depth);

/* Does a method of @p d (a struct or enum decl) have a dunder with a body? */
static bool
decl_has_dunder(const velo_ast_node_t *d)
{
    if (d->b == NULL) {
        return false;
    }
    for (size_t j = 0; j < d->b->items.count; j++) {
        const velo_ast_node_t *m = d->b->items.items[j];
        if (m != NULL && m->kind == VELO_AST_TASK_DECL && m->b != NULL &&
            dunder_runs_implicitly(m->text, m->text_len)) {
            return true;
        }
    }
    return false;
}

static bool dunder_reach_decl(reach_t *q, const velo_ast_node_t *d);

/* A sum's variants are struct NAMES: every struct of the program with that
 * name is a candidate; a variant with none is unresolvable. */
static bool
dunder_reach_sum(reach_t *q, const velo_ast_node_t *d)
{
    for (size_t i = 0; i < d->items.count; i++) {
        const velo_ast_node_t *v = d->items.items[i];
        bool found = false;
        for (size_t k = 0; v != NULL && k < q->c->prog->items.count; k++) {
            const velo_ast_node_t *s = q->c->prog->items.items[k];
            if (s != NULL && s->kind == VELO_AST_STRUCT_DECL &&
                text_eq(s->text, s->text_len, v->text, v->text_len)) {
                found = true;
                if (dunder_reach_decl(q, s)) {
                    return true;
                }
            }
        }
        if (!found) {
            return true;
        }
    }
    return false;
}

/* Could an operation on a value of declaration @p d reach a user dunder: its
 * own, or one of a struct held in a field or a sum variant? Anything the walk
 * cannot see through answers true. */
static bool
dunder_reach_decl(reach_t *q, const velo_ast_node_t *d)
{
    if (d == NULL || q->nseen >= DUNDER_REACH_DEPTH) {
        return true;
    }
    for (int i = 0; i < q->nseen; i++) {
        if (q->seen[i] == d) {
            return false;
        }
    }
    if (d->kind == VELO_AST_ENUM_DECL) {
        return decl_has_dunder(d);
    }
    if (d->kind == VELO_AST_STRUCT_DECL && d->flag) {
        return false; /* an @extern handle has no velo methods */
    }
    if (d->kind == VELO_AST_STRUCT_DECL &&
        (velo_ast_decl_is_generic(d) || decl_has_dunder(d))) {
        return true;
    }
    if (d->kind != VELO_AST_STRUCT_DECL && d->kind != VELO_AST_SUM_DECL) {
        return true;
    }
    q->seen[q->nseen++] = d;
    bool hit = false;
    if (d->kind == VELO_AST_SUM_DECL) {
        hit = dunder_reach_sum(q, d);
    }
    for (size_t i = 0;
         !hit && d->kind == VELO_AST_STRUCT_DECL && i < d->items.count; i++) {
        const velo_ast_node_t *f = d->items.items[i];
        hit = f != NULL && f->kind == VELO_AST_FIELD &&
              dunder_reach_type(q, f->rtype, 0);
    }
    q->nseen--;
    return hit;
}

/* Could an operation on a value of @p t (equality, hashing, rendering,
 * ordering, a deep copy) run a user dunder? The same walk as
 * t_struct_bearing, narrowed to the dunders a struct inside @p t can reach:
 * a program's other types' dunders are not candidates. */
static bool
dunder_reach_type(reach_t *q, const velo_lang_type_t *t, int depth)
{
    if (t == NULL || depth > DUNDER_REACH_DEPTH) {
        return true;
    }
    switch (t->kind) {
    case VELO_LT_STRUCT:
    case VELO_LT_SUM:
    case VELO_LT_ENUM:
        return dunder_reach_decl(q, t->sdecl);
    case VELO_LT_PROTOCOL:
    case VELO_LT_ANY:
    case VELO_LT_VAR:
    case VELO_LT_FUNC:
    case VELO_LT_ERRUNION:
        return true;
    default:
        break;
    }
    if ((t->elem != NULL && dunder_reach_type(q, t->elem, depth + 1)) ||
        (t->key != NULL && dunder_reach_type(q, t->key, depth + 1))) {
        return true;
    }
    for (uint32_t i = 0; i < t->nelems; i++) {
        if (dunder_reach_type(q, t->elems[i], depth + 1)) {
            return true;
        }
    }
    return false;
}

/* An operation on @p n that may run a user dunder IMPLICITLY (a builtin's
 * argument, a comparison operand, a dict/set key, a crossing's deep copy).
 * Which dunder runs is not visible in the AST, so every one in the program is
 * a candidate: a site whose type reaches no dunder-defining struct
 * (dunder_reach_type) is no site at all; at any other, a receiver not private
 * to the scope escapes (DEC-SP-9 (a), as
 * for an explicit method); a private one has every candidate walked with self
 * private and the other operand mixed. */
static bool
dunder_check(ctx_t *c, frame_t *f, const velo_ast_node_t *n)
{
    if (n == NULL || !t_struct_bearing(n->rtype, 0)) {
        return false;
    }
    if (!collect_dunders(c)) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_OOM, n);
    }
    if (c->ndunders == 0) {
        return false;
    }
    reach_t q = {.c = c};
    if (!dunder_reach_type(&q, n->rtype, 0)) {
        return false;
    }
    cls_t v = escape_ecls(f, n);
    velo_lang_type_kind_t k = tkind(n->rtype);
    cls_t recv =
        (k == VELO_LT_STRUCT || k == VELO_LT_SUM || k == VELO_LT_PROTOCOL)
            ? v
            : escape_elem_of(f, v);
    if (v == 0) {
        recv = CLS_MIXED; /* unknown: assume the worst */
    }
    if ((recv & CLS_OUTER) != 0) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_OUTER_RECEIVER, n);
    }
    for (size_t i = 0; i < c->ndunders; i++) {
        const velo_ast_node_t *m = c->dunders[i];
        cls_t pcls[VELO_AST_BIND_MAX];
        size_t np = m->items.count < VELO_AST_BIND_MAX ? m->items.count
                                                       : VELO_AST_BIND_MAX;
        for (size_t j = 0; j < np; j++) {
            /* self keeps the receiver's REACH: its interior is no more
             * private than the value's */
            pcls[j] = j == 0 ? CLS_FRESH | (recv & CLS_REACH) : CLS_MIXED;
        }
        if (escape_walk_callee(c, f, n, m, pcls, np, 0)) {
            return true;
        }
    }
    return false;
}

/* A struct with an INVARIANT runs its predicate (user code over `self`) on
 * construction and on every field store: walk it with self mixed. */
static bool
invariant_check(ctx_t *c, frame_t *f, const velo_lang_type_t *t,
                const velo_ast_node_t *at)
{
    const velo_ast_node_t *sd = t != NULL ? t->sdecl : NULL;
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL || sd->a == NULL) {
        return false;
    }
    frame_t nf = {.ctx = c,
                  .deep = c->deep,
                  .decl = sd,
                  .scope = false,
                  .seen = f->seen,
                  .nseen = f->nseen};
    bool ok = escape_nm_add(&nf, "self", 4, true, CLS_MIXED);
    bool r = !ok ? escape_refuse(c, f, VELO_LANG_ESCAPE_OOM, at)
                 : chk_expr(c, &nf, sd->a->b);
    free(nf.names);
    return r;
}

/* A struct's FIELD DEFAULTS run on every construction that omits the field —
 * user code the walk must see (B14). Walked whether or not this call omits
 * the field: conservative, and the defaults are rare. */
static bool
field_defaults_check(ctx_t *c, frame_t *f, const velo_lang_type_t *t)
{
    const velo_ast_node_t *sd = t != NULL ? t->sdecl : NULL;
    if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL) {
        return false;
    }
    for (size_t i = 0; i < sd->items.count; i++) {
        const velo_ast_node_t *fd = sd->items.items[i];
        if (fd == NULL || fd->kind != VELO_AST_FIELD || fd->b == NULL) {
            continue;
        }
        frame_t df = {.ctx = c,
                      .deep = c->deep,
                      .decl = sd,
                      .scope = false,
                      .seen = f->seen,
                      .nseen = f->nseen};
        bool r = chk_expr(c, &df, fd->b);
        free(df.names);
        if (r) {
            return true;
        }
    }
    return false;
}

/* Does an `await` / a `select` case read a future the scope did not mint
 * THIS pass (anything but a provably iteration-fresh value — an outer or
 * loop-carried binding, a parameter, an element read out of any container)?
 * The VM's first consumption of a cell copies the result out of the cell's
 * holder into this task's pools and CACHES that copy as the cell's payload
 * (vm_cow.inc result_holder_adopt), so a later await of the same
 * cell reads the same value. Consumed inside a scope, that copy sits above
 * the scope's mark, and a cell minted outside the scope outlives the rewind
 * that frees it — the next await would read freed memory. A cell minted IN
 * the pass dies with the pass (it is settled once consumed, and the future
 * rewind releases it), so its cached copy has no later reader. This is the
 * whole of what replaced the parks-with-pending-child clause (B4/B7) when
 * DEC-SP-10 (a) moved the child's copy out of the parent's pools. */
static bool
await_outer_future(const frame_t *f, const velo_ast_node_t *fut)
{
    return fut == NULL || !cls_private(escape_ecls(f, fut));
}

static const velo_ast_node_t *
arg_value(const velo_ast_node_t *a)
{
    return a != NULL && a->kind == VELO_AST_KWARG ? a->a : a;
}

/* A shared-collection operation that copies what it stores and answers a
 * copy (velo/lang/shared_coll.h: a str key or value is held as the trie's own
 * malloc'd record, every other key or value as its word), so it keeps nothing
 * of the scope. A new handle (SHARED_NEW, SHARED_OF) is not one of these. */
static bool
call_is_shared_copying(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_CALL &&
           velo_ast_call_kind_applies(n) &&
           velo_ast_call_kind_is_shared_op(n->aux);
}

static bool
builtin_call(ctx_t *c, frame_t *f, const velo_ast_node_t *n)
{
    if (call_is_kind(n, VELO_AST_CALL_BUILTIN_INVARIANT_FAULT)) {
        return false; /* the checker's own fault report: reads a literal */
    }
    if (call_is_shared_copying(n)) {
        return false;
    }
    bool known = false;
    unsigned fl = escape_builtin_flags(n->a->text, n->a->text_len, &known);
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *a = arg_value(n->items.items[i]);
        if (a == NULL || !t_byref(a->rtype) || t_pool_handle(a->rtype)) {
            continue;
        }
        if ((fl & BI_NO_USER_CODE) == 0 && dunder_check(c, f, a)) {
            return true;
        }
        cls_t v = escape_ecls(f, a);
        if (!known) {
            if (!t_immutable(a->rtype) && (v & CLS_OUTER) != 0) {
                return escape_refuse(c, f, VELO_LANG_ESCAPE_SHARED_ARG, a);
            }
            if ((v & CLS_FRESH) != 0) {
                return escape_refuse(c, f, VELO_LANG_ESCAPE_RETAINING_BUILTIN,
                                     a);
            }
            continue;
        }
        if ((fl & BI_SHRINKS) != 0) {
            continue; /* removes from argument 0, stores nothing (T0) */
        }
        if ((fl & BI_MUTATES) != 0 && i == 0 && !cls_private(v) &&
            escape_store_long_lived(c, f, n)) {
            continue; /* the element and the growth go long-lived */
        }
        if ((fl & BI_MUTATES) != 0 && i == 0 && !cls_private(v)) {
            velo_lang_type_kind_t k = tkind(a->rtype);
            return escape_refuse(c, f,
                                 k == VELO_LT_DICT || k == VELO_LT_SET
                                     ? VELO_LANG_ESCAPE_DICT_SET_STORE
                                     : VELO_LANG_ESCAPE_OUTER_MUTATION,
                                 n);
        }
        if ((fl & BI_MUTATES) != 0 && i > 0 && deep_break(c, f, a)) {
            return true;
        }
        if ((fl & BI_SEND) != 0 && i == 1 && (v & CLS_FRESH) != 0 &&
            velo_lang_cross_class_of(VELO_LANG_CROSS_CHAN_ELEM, a->rtype) !=
                VELO_LANG_CROSS_COPIED) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_SEND_SHARES, a);
        }
    }
    return false;
}

/* --------------------------------------------------------- user calls --- */

/* Is @p a one of @p call's own written argument nodes (a positional or a
 * keyword argument's value)? A bound parameter that is NOT is a DEFAULT. */
static bool
is_written_arg(const velo_ast_node_t *call, const velo_ast_node_t *a)
{
    for (size_t i = 0; i < call->items.count; i++) {
        const velo_ast_node_t *w = call->items.items[i];
        if (w == a || arg_value(w) == a) {
            return true;
        }
    }
    return false;
}

/* A parameter DEFAULT is user code the CALLER evaluates on every call that
 * omits the argument (the VM's compile_bound_args, natively the same), so it
 * is walked like any expression of the scope — in a frame of the callee,
 * whose declaration it is written in (review finding, §9 B14). */
static bool
chk_defaults(ctx_t *c, frame_t *f, const velo_ast_node_t *call,
             const velo_ast_node_t *d, const velo_bind_result_t *res)
{
    for (int i = 0; i < res->nfixed; i++) {
        const velo_ast_node_t *a = res->fixed[i];
        if (a == NULL || is_written_arg(call, a)) {
            continue;
        }
        frame_t df = {.ctx = c,
                      .deep = c->deep,
                      .decl = d,
                      .scope = false,
                      .seen = f->seen,
                      .nseen = f->nseen};
        bool r = chk_expr(c, &df, arg_value(a));
        free(df.names);
        if (r) {
            return true;
        }
    }
    return false;
}

/* The base operands of a TIMED `tls` operation @p n of @p d (`read_tls(c,
 * n, timeout=t)`): the checker admits the one `timeout=` keyword past the
 * declaration's signature (check_tls_timed_call), so the call does not bind
 * against it. 0 for any other call. The keyword is an int: nothing escapes
 * through it. */
static size_t
timed_operands(const velo_ast_node_t *d, const velo_ast_node_t *n)
{
    int row = d->b == NULL ? velo_lang_meta_native_index(d) : -1;
    size_t base =
        row >= 0 ? velo_nat_park_timed_operands(velo_lang_native_at(row)->park)
                 : 0;
    if (base == 0 || n->items.count != base + 1) {
        return 0;
    }
    const velo_ast_node_t *kw = n->items.items[base];
    return kw != NULL && kw->kind == VELO_AST_KWARG &&
                   text_eq(kw->text, kw->text_len, "timeout", 7)
               ? base
               : 0;
}

/* Is body-less @p d bound to a registry row that writes its Array arguments
 * in place and keeps none (velo_lang_native_t.array_in_place)? */
static bool
native_writes_in_place(const velo_ast_node_t *d)
{
    const velo_lang_native_t *row =
        velo_lang_native_at(velo_lang_meta_native_index(d));
    return row != NULL && row->array_in_place;
}

/* A call to user task/method @p d. @p recv is the method receiver (bound to
 * the first parameter) or NULL.
 *
 * A HIDDEN SPAWN COPIES. Natively a call that is a hidden spawn
 * (escape_call_hides_spawn) copies each by-ref argument it does not borrow
 * into a region of the child, and a frame-borrowing child hands that region
 * to this task's region pool (codegen's arg_region_joins_frame), so the
 * callee's parameter holds a value minted in the pass: a parameter the spawn
 * may copy (velo_lang_hidden_spawn_binds_fresh, a read-only receiver
 * included) is bound with CLS_FRESH added, whatever the argument's class. A
 * `mut` struct or container keeps the argument's class; codegen fails a
 * hidden spawn whose copied argument's region joins the pool where this binds
 * no FRESH (codegen_async_spawn.c's copy_joins_pool_unproved). */
static bool
user_call(ctx_t *c, frame_t *f, const velo_ast_node_t *n,
          const velo_ast_node_t *d, const velo_ast_node_t *recv)
{
    if (velo_ast_decl_is_generic(d)) {
        /* a generic TEMPLATE: its body was never type-recorded (only its
         * clones are), so nothing in it can be judged */
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
    }
    velo_bind_result_t res = {0};
    char errbuf[96];
    const velo_ast_node_t *at = NULL;
    size_t self_off = recv != NULL ? 1u : 0u;
    size_t timed = timed_operands(d, n);
    if (timed == 0 &&
        (d->items.count < self_off ||
         velo_ast_bind_call(n, d, self_off, VELO_AST_BIND_MAX, &res, errbuf,
                            sizeof errbuf, &at) != 0)) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
    }
    if (timed == 0 && chk_defaults(c, f, n, d, &res)) {
        return true;
    }
    if (d->b == NULL) {
        bool native = velo_lang_meta_is_native(d);
        bool borrows = velo_lang_meta_is_borrowing_extern(d);
        const velo_ast_node_t *all[3 * VELO_AST_BIND_MAX + 1];
        size_t na = 0;
        if (recv != NULL) {
            all[na++] = recv;
        }
        for (size_t i = 0; i < timed; i++) {
            all[na++] = arg_value(n->items.items[i]);
        }
        for (int i = 0; i < res.nfixed; i++) {
            all[na++] = arg_value(res.fixed[i]);
        }
        for (int i = 0; i < res.nextra_pos; i++) {
            all[na++] = arg_value(res.extra_pos[i]);
        }
        for (int i = 0; i < res.nextra_kw; i++) {
            all[na++] = arg_value(res.extra_kw[i]);
        }
        for (size_t i = 0; i < na; i++) {
            const velo_ast_node_t *a = all[i];
            if (a == NULL || !t_byref(a->rtype)) {
                continue;
            }
            cls_t v = escape_ecls(f, a);
            /* A row audited to write only within its Array arguments'
             * bytes, never a growth (DEC-SP-6's word store), and to keep no
             * pointer outside them or to them past the call
             * (array_in_place, velo/lang/native.h). */
            bool word_writes = native && tkind(a->rtype) == VELO_LT_ARRAY &&
                               native_writes_in_place(d);
            if (!t_immutable(a->rtype) && (v & CLS_OUTER) != 0 &&
                !word_writes) {
                return escape_refuse(c, f, VELO_LANG_ESCAPE_SHARED_ARG, a);
            }
            if (!native && !borrows && (v & CLS_FRESH) != 0) {
                return escape_refuse(c, f, VELO_LANG_ESCAPE_EXTERN_ARG, a);
            }
        }
        return false;
    }
    /* The packed `*args` list / `**kwargs` dict is minted per call; its
     * ELEMENTS are the extra arguments, which must clear the same rule. */
    for (int i = 0; i < res.nextra_pos; i++) {
        const velo_ast_node_t *a = arg_value(res.extra_pos[i]);
        if (a != NULL && t_byref(a->rtype) && !t_immutable(a->rtype) &&
            (escape_ecls(f, a) & CLS_OUTER) != 0) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_SHARED_ARG, a);
        }
    }
    for (int i = 0; i < res.nextra_kw; i++) {
        const velo_ast_node_t *a = arg_value(res.extra_kw[i]);
        if (a != NULL && t_byref(a->rtype) && !t_immutable(a->rtype) &&
            (escape_ecls(f, a) & CLS_OUTER) != 0) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_SHARED_ARG, a);
        }
    }
    /* A receiver or a mutable argument not private to the scope is no
     * refusal here: the callee frame binds `self` and each parameter to the
     * value's class, and the mutation rules judge every store and growth
     * through it there. */
    cls_t pcls[VELO_AST_BIND_MAX + 3];
    size_t np = escape_call_param_cls(c, f, n, d, recv, &res, pcls);
    uint16_t lldest = timed == 0 ? escape_call_lldest(c, f, n, d) : 0;
    return escape_walk_callee(c, f, n, d, pcls, np, lldest);
}

/* One target of a dispatch: struct @p sd's method of the call's name, walked
 * as a call on the receiver. A target without the method, or a generic
 * template (its body was never type-recorded), cannot be judged. */
static bool
dispatch_target(ctx_t *c, frame_t *f, const velo_ast_node_t *n,
                const velo_ast_node_t *sd)
{
    const velo_ast_node_t *callee = n->a;
    const velo_ast_node_t *md =
        sd != NULL && !velo_ast_decl_is_generic(sd)
            ? method_of(sd, callee->text, callee->text_len)
            : NULL;
    if (md == NULL) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_DISPATCH, n);
    }
    return user_call(c, f, n, md, callee->a);
}

/* A method call on a protocol value @p owner: every target it can reach is
 * walked, each with the receiver's class bound to `self`. The targets are
 * the program's structs that satisfy it (the checker's rule: only a struct,
 * or a sum of structs, converts to a protocol). */
static bool
dispatch_call(ctx_t *c, frame_t *f, const velo_ast_node_t *n,
              const velo_ast_node_t *owner)
{
    if (owner == NULL || owner->kind != VELO_AST_PROTOCOL_DECL) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_DISPATCH, n);
    }
    for (size_t i = 0; i < c->prog->items.count; i++) {
        const velo_ast_node_t *d = c->prog->items.items[i];
        if (d != NULL && d->kind == VELO_AST_STRUCT_DECL &&
            struct_satisfies_protocol(d, owner) &&
            dispatch_target(c, f, n, d)) {
            return true;
        }
    }
    return false;
}

static bool
call_check(ctx_t *c, frame_t *f, const velo_ast_node_t *n)
{
    const velo_ast_node_t *callee = n->a;
    if (callee == NULL) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
    }
    bool is_method = callee->kind == VELO_AST_ATTR &&
                     callee->aux != VELO_AST_ATTR_MODULE_MEMBER;
    /* Evaluate the receiver and every argument first: each is its own
     * expression with its own sinks. */
    if (is_method && chk_expr(c, f, callee->a)) {
        return true;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (chk_expr(c, f, n->items.items[i])) {
            return true;
        }
    }
    if (call_is_kind(n, VELO_AST_CALL_STRUCT_CTOR)) {
        return field_defaults_check(c, f, n->rtype) ||
               invariant_check(c, f, n->rtype, n);
    }
    if (call_is_array_new(n) || velo_ast_call_is_from_le_bytes(n)) {
        return false; /* a new Array; from_le_bytes copies its bytes */
    }
    if (call_is_kind(n, VELO_AST_CALL_USER_TASK)) {
        if (n->resolved_decl == NULL) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
        }
        return user_call(c, f, n, n->resolved_decl, NULL);
    }
    if (is_method) {
        const velo_ast_node_t *recv = callee->a;
        velo_lang_type_kind_t rk = tkind(recv->rtype);
        if (rk == VELO_LT_STRUCT || rk == VELO_LT_ENUM) {
            const velo_ast_node_t *owner = recv->rtype->sdecl;
            if (owner != NULL && velo_ast_decl_is_generic(owner)) {
                return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
            }
            const velo_ast_node_t *md =
                method_of(owner, callee->text, callee->text_len);
            if (md != NULL) {
                return user_call(c, f, n, md, recv);
            }
            if (tkind(callee->rtype) == VELO_LT_FUNC) {
                return escape_refuse(c, f, VELO_LANG_ESCAPE_FUNC_VALUE_CALL, n);
            }
            return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
        }
        if (rk == VELO_LT_PROTOCOL) {
            return dispatch_call(c, f, n, recv->rtype->sdecl);
        }
        if (rk == VELO_LT_SUM) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_DISPATCH, n);
        }
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
    }
    if (callee->kind == VELO_AST_IDENT) {
        if (frame_binds_name(f, callee->text, callee->text_len)) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_FUNC_VALUE_CALL, n);
        }
        return builtin_call(c, f, n);
    }
    return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
}

static bool
spawn_check(ctx_t *c, frame_t *f, const velo_ast_node_t *n)
{
    if (n->pfor_spawn) {
        /* a parallel-for child shares its result buffer by pointer */
        return escape_refuse(c, f, VELO_LANG_ESCAPE_PARALLEL_LOOP, n);
    }
    if (chk_expr(c, f, n->b)) { /* the `priority <expr>` band */
        return true;
    }
    const velo_ast_node_t *call = n->a;
    if (call == NULL || call->kind != VELO_AST_CALL) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_NODE, n);
    }
    for (size_t i = 0; i < call->items.count; i++) {
        if (chk_expr(c, f, call->items.items[i])) {
            return true;
        }
    }
    const velo_ast_node_t *d = call->resolved_decl;
    if (!call_is_kind(call, VELO_AST_CALL_USER_TASK) || d == NULL) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
    }
    bool coroutine = velo_lang_meta_is_coroutine_extern(d);
    velo_bind_result_t res;
    char errbuf[96];
    const velo_ast_node_t *at = NULL;
    if (velo_ast_bind_call(call, d, 0, VELO_AST_BIND_MAX, &res, errbuf,
                           sizeof errbuf, &at) != 0) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_CALLEE, n);
    }
    if (chk_defaults(c, f, call, d, &res)) {
        return true;
    }
    /* Every value that crosses: the written arguments AND the defaults the
     * parent evaluates for omitted ones (B14 — a default str is minted in
     * the PARENT's pools and shared with the child). */
    const velo_ast_node_t *all[3 * VELO_AST_BIND_MAX];
    size_t na = 0;
    for (int i = 0; i < res.nfixed; i++) {
        all[na++] = res.fixed[i];
    }
    for (int i = 0; i < res.nextra_pos; i++) {
        all[na++] = res.extra_pos[i];
    }
    for (int i = 0; i < res.nextra_kw; i++) {
        all[na++] = res.extra_kw[i];
    }
    for (size_t i = 0; i < na; i++) {
        const velo_ast_node_t *a = arg_value(all[i]);
        if (a == NULL || !t_byref(a->rtype)) {
            continue;
        }
        if (dunder_check(c, f, a)) {
            return true;
        }
        if ((escape_ecls(f, a) & CLS_FRESH) != 0 &&
            (coroutine ||
             (!t_pool_handle(a->rtype) &&
              velo_lang_cross_class_of(VELO_LANG_CROSS_SPAWN_ARG, a->rtype) !=
                  VELO_LANG_CROSS_COPIED))) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_SPAWN_SHARES, a);
        }
    }
    return false;
}

/* A node that MINTS a value: a call, a lambda, a task or module member used
 * as a value. A channel or function-value mint is DEC-SP-5's decline. */
static bool
node_mints(const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_CALL:
    case VELO_AST_LAMBDA:
        return true;
    case VELO_AST_IDENT:
        return n->resolved_decl != NULL;
    case VELO_AST_ATTR:
        return n->aux == VELO_AST_ATTR_MODULE_MEMBER;
    default:
        return false;
    }
}

/* Does the scope keep a value its pass carries out on a frame-ending edge
 * of @p kind (`return`, `fail`, `!`)? An ITERATION scope does: no rewind
 * runs on that edge (velo_lang_exit_rewinds_loops), so whatever encloses
 * the activation judges the value where it lands. A CALL scope rewinds at
 * a normal exit and an INSTANCE scope frees its generator on the edge, so
 * those keep the escape (docs/memory-management-v3-design.md §2.4). A
 * CALL_RESULT scope's caller rewinds only after copying a normal result, so
 * an error edge (`fail`, `!`) keeps. */
static bool
exit_edge_keeps(const ctx_t *c, velo_lang_exit_kind_t kind)
{
    if (c->kind == VELO_LANG_SCOPE_CALL_RESULT) {
        return kind != VELO_LANG_EXIT_RETURN;
    }
    return c->kind == VELO_LANG_SCOPE_ITERATION &&
           !velo_lang_exit_rewinds_loops(kind);
}

static bool
chk_children(ctx_t *c, frame_t *f, const velo_ast_node_t *n)
{
    if (chk_expr(c, f, n->a) || chk_expr(c, f, n->b) || chk_expr(c, f, n->c)) {
        return true;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (chk_expr(c, f, n->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* A flat operator chain, checked without recursing down its
 * left spine: every spine node's own handle-minting test top-down (chk_expr
 * ran the top's), the leftmost operand, then each node's other children and
 * its two dunder checks bottom-up -- the order the recursion made them in. */
static bool
chk_chain(ctx_t *c, frame_t *f, const velo_ast_node_t *top)
{
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    if (!velo_ast_spine_collect(top, &spine, &ns)) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_OOM, top);
    }
    bool hit = false;
    for (size_t k = 1; k < ns && !hit; k++) {
        if (node_mints(spine[k]) && t_contains_handle(spine[k]->rtype, 0)) {
            hit = escape_refuse(c, f, VELO_LANG_ESCAPE_MINTS_HANDLE, spine[k]);
        }
    }
    hit = hit || chk_expr(c, f, spine[ns - 1]->a);
    for (size_t k = ns; k-- > 0 && !hit;) {
        const velo_ast_node_t *s = spine[k];
        hit = chk_expr(c, f, s->b) || chk_expr(c, f, s->c);
        for (size_t i = 0; !hit && i < s->items.count; i++) {
            hit = chk_expr(c, f, s->items.items[i]);
        }
        hit = hit || dunder_check(c, f, s->a) || dunder_check(c, f, s->b);
    }
    free((void *)spine);
    return hit;
}

static bool
chk_expr(ctx_t *c, frame_t *f, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return false;
    }
    if (n->kind == VELO_AST_LAMBDA ||
        (node_mints(n) && t_contains_handle(n->rtype, 0))) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_MINTS_HANDLE, n);
    }
    switch (n->kind) {
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_DURATION:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
    case VELO_AST_IDENT:
    case VELO_AST_CHAIN_REF: /* its operand is checked in the chain's items */
        return false;
    case VELO_AST_FSTRING:
    case VELO_AST_SLICE:
    case VELO_AST_UNARY:
    case VELO_AST_COND:
    case VELO_AST_KWARG:
        return chk_children(c, f, n);
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_SET:
    case VELO_AST_DICT:
        if (chk_children(c, f, n)) {
            return true;
        }
        if (n->kind == VELO_AST_SET || n->kind == VELO_AST_DICT) {
            /* hashing a struct element/key may run a user dunder */
            for (size_t i = 0; i < n->items.count;
                 i += n->kind == VELO_AST_DICT ? 2 : 1) {
                if (dunder_check(c, f, n->items.items[i])) {
                    return true;
                }
            }
        }
        return false;
    case VELO_AST_ATTR:
        return chk_expr(c, f, n->a);
    case VELO_AST_INDEX: {
        if (chk_children(c, f, n)) {
            return true;
        }
        velo_lang_type_kind_t bk = tkind(n->a != NULL ? n->a->rtype : NULL);
        if (bk == VELO_LT_DICT || bk == VELO_LT_SET) {
            return dunder_check(c, f, n->b);
        }
        return false;
    }
    case VELO_AST_BINARY:
        if (velo_ast_is_chain(n)) {
            return chk_chain(c, f, n);
        }
        if (chk_children(c, f, n)) {
            return true;
        }
        return dunder_check(c, f, n->a) || dunder_check(c, f, n->b);
    case VELO_AST_CHAIN:
        if (chk_children(c, f, n)) {
            return true;
        }
        for (size_t i = 0; i < n->items.count; i++) {
            if (dunder_check(c, f, n->items.items[i])) {
                return true;
            }
        }
        return false;
    case VELO_AST_AWAIT:
        if (await_outer_future(f, n->a)) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_AWAIT_OUTER_FUTURE, n);
        }
        return chk_expr(c, f, n->a);
    case VELO_AST_SPAWN:
        return spawn_check(c, f, n);
    case VELO_AST_CALL:
        return call_check(c, f, n);
    case VELO_AST_COMPREHENSION:
        if (chk_expr(c, f, n->c)) {
            return true;
        }
        if (sink_bind(c, f, n->text, n->text_len, escape_comp_var_cls(f, n),
                      n->c != NULL && n->c->rtype != NULL ? n->c->rtype->elem
                                                          : NULL,
                      n)) {
            return true;
        }
        if (chk_expr(c, f, n->a) || chk_expr(c, f, n->b) ||
            (n->items.count > 0 && chk_expr(c, f, n->items.items[0]))) {
            return true;
        }
        /* a set element / dict key is hashed: a user dunder may run, the
         * literal's own rule */
        return n->aux != VELO_AST_COMP_LIST && dunder_check(c, f, n->a);
    case VELO_AST_TRYPROP:
        if (chk_expr(c, f, n->a)) {
            return true;
        }
        return f->scope && !exit_edge_keeps(c, VELO_LANG_EXIT_PROPAGATE)
                   ? escape_refuse(c, f, VELO_LANG_ESCAPE_PROPAGATE, n)
                   : false;
    default:
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_NODE, n);
    }
}

/* DEEP mode: a store or growth that puts value @p v into a container after
 * the container was built. A value that may reach storage from before the
 * mark would make a container its class calls deep-fresh reach it, so DEEP
 * mode stops here (the predicate re-walks without it, where this store is
 * judged by the mutation rules alone). */
static bool
deep_break(ctx_t *c, frame_t *f, const velo_ast_node_t *v)
{
    if (!f->deep || v == NULL || t_leaf(v->rtype, 0) ||
        (escape_ecls(f, v) & (CLS_OUTER | CLS_REACH)) == 0) {
        return false;
    }
    c->deep_broken = true;
    return escape_refuse(c, f, VELO_LANG_ESCAPE_OUTER_MUTATION, v);
}

/* A store through a field or an index (DEC-SP-6's whitelist lives here). */
static bool
chk_store(ctx_t *c, frame_t *f, const velo_ast_node_t *n)
{
    const velo_ast_node_t *tgt = n->a;
    if (chk_expr(c, f, tgt->a) || chk_expr(c, f, n->b)) {
        return true;
    }
    cls_t base = escape_ecls(f, tgt->a);
    bool word_val =
        escape_t_word(tgt->rtype) ||
        (tgt->rtype == NULL && n->b != NULL && escape_t_word(n->b->rtype));
    if (tgt->kind == VELO_AST_ATTR) {
        if (invariant_check(c, f, tgt->a->rtype, n)) {
            return true;
        }
        int cf = escape_field_carried(c, f, tgt);
        if (cf >= 0) {
            c->cfield_used[cf] = true; /* copied across the rewind */
            return false;
        }
        if (word_val) {
            return false; /* a word into an existing field (DEC-SP-6 (b)) */
        }
        if (cls_private(base)) {
            return deep_break(c, f, n->b); /* a private struct */
        }
        if (escape_store_long_lived(c, f, n)) {
            return false; /* the str is copied into the long-lived region */
        }
        return escape_refuse(c, f, VELO_LANG_ESCAPE_OUTER_MUTATION, n);
    }
    /* INDEX */
    if (chk_expr(c, f, tgt->b)) {
        return true;
    }
    velo_lang_type_kind_t bk = tkind(tgt->a->rtype);
    if (bk == VELO_LT_SHARED_DICT) {
        return false; /* it stores copies (shared_coll.h) */
    }
    if (bk == VELO_LT_DICT || bk == VELO_LT_SET) {
        if (dunder_check(c, f, tgt->b)) {
            return true;
        }
        if (!cls_private(base)) {
            if (escape_store_long_lived(c, f, n)) {
                return false; /* key, value and growth go long-lived */
            }
            return escape_refuse(c, f, VELO_LANG_ESCAPE_DICT_SET_STORE, n);
        }
        return deep_break(c, f, tgt->b) || deep_break(c, f, n->b);
    }
    if (bk == VELO_LT_LIST || bk == VELO_LT_ARRAY) {
        if (word_val) {
            return false; /* an existing index never grows (DEC-SP-6) */
        }
        if (cls_private(base)) {
            return deep_break(c, f, n->b);
        }
        if (escape_store_long_lived(c, f, n)) {
            return false; /* the str element is copied long-lived */
        }
        return escape_refuse(c, f, VELO_LANG_ESCAPE_OUTER_MUTATION, n);
    }
    return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_NODE, n);
}

static bool
chk_pattern_binds(ctx_t *c, frame_t *f, const velo_ast_node_t *p, cls_t subj)
{
    if (p == NULL) {
        return false;
    }
    if (escape_pattern_binds(p) &&
        sink_bind(c, f, p->text, p->text_len, escape_elem_of(f, subj), p->rtype,
                  p)) {
        return true;
    }
    if (p->kind == VELO_AST_PATTERN && p->aux == VELO_AST_PAT_LITERAL) {
        return chk_expr(c, f, p->a);
    }
    if (p->kind == VELO_AST_PATTERN && p->aux == VELO_AST_PAT_MAPPING) {
        for (size_t i = 0; i < p->items.count; i++) {
            const velo_ast_node_t *k = p->items.items[i];
            if (i % 2 == 0 ? chk_expr(c, f, k)
                           : chk_pattern_binds(c, f, k, subj)) {
                return true;
            }
        }
        return false;
    }
    for (size_t i = 0; i < p->items.count; i++) {
        if (chk_pattern_binds(c, f, p->items.items[i], subj)) {
            return true;
        }
    }
    /* a variant pattern's binding of the matched object */
    return p->kind == VELO_AST_PATTERN && p->aux == VELO_AST_PAT_STRUCT &&
           chk_pattern_binds(c, f, p->b, subj);
}

/* @p n is the instance scope's own loop and pulls with a `!`. */
static bool
fallible_pull_of_instance(const ctx_t *c, const frame_t *f,
                          const velo_ast_node_t *n)
{
    return f->scope && c->kind == VELO_LANG_SCOPE_INSTANCE && n == c->scope &&
           n->b != NULL && n->b->kind == VELO_AST_TRYPROP;
}

static bool
chk_stmt(ctx_t *c, frame_t *f, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return false;
    }
    switch (n->kind) {
    case VELO_AST_BLOCK:
        return escape_chk_block(c, f, n);
    case VELO_AST_LET:
        if (chk_expr(c, f, n->b)) {
            return true;
        }
        return n->b != NULL && sink_bind(c, f, n->text, n->text_len,
                                         escape_ecls(f, n->b), n->b->rtype, n);
    case VELO_AST_ASSIGN: {
        const velo_ast_node_t *tgt = n->a;
        if (tgt == NULL) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_NODE, n);
        }
        if (tgt->kind == VELO_AST_IDENT) {
            if (chk_expr(c, f, n->b)) {
                return true;
            }
            cls_t v = escape_ecls(f, n->b);
            if (n->op != VELO_TOK_ASSIGN && t_byref(tgt->rtype)) {
                if (!t_immutable(tgt->rtype) &&
                    !cls_private(escape_ecls(f, tgt))) {
                    /* an in-place grow of a container not private */
                    return escape_refuse(c, f, VELO_LANG_ESCAPE_OUTER_MUTATION,
                                         n);
                }
                if (!t_immutable(tgt->rtype) && deep_break(c, f, n->b)) {
                    return true;
                }
                v |= CLS_FRESH;
            }
            if (escape_store_long_lived(c, f, n)) {
                return false; /* an accumulator's append builds long-lived */
            }
            return sink_bind(c, f, tgt->text, tgt->text_len, v,
                             tgt->rtype != NULL ? tgt->rtype
                             : n->b != NULL     ? n->b->rtype
                                                : NULL,
                             n);
        }
        if (tgt->kind == VELO_AST_ATTR || tgt->kind == VELO_AST_INDEX) {
            return chk_store(c, f, n);
        }
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_NODE, n);
    }
    case VELO_AST_EXPR_STMT:
    case VELO_AST_DEL: /* `del d[k]` reads the Dict and key, as `d[k]` does,
                        * and stores nothing into the Dict */
        return chk_expr(c, f, n->a);
    case VELO_AST_RETURN:
        if (chk_expr(c, f, n->a)) {
            return true;
        }
        if (f->scope && c->kind == VELO_LANG_SCOPE_CALL && n->a != NULL &&
            velo_lang_call_scope_carries_result(c->task)) {
            return false; /* the result is copied across the rewind */
        }
        if (f->scope && c->kind == VELO_LANG_SCOPE_CALL_RESULT) {
            return false; /* the caller copies it before it rewinds */
        }
        if (f->scope && !exit_edge_keeps(c, VELO_LANG_EXIT_RETURN) &&
            n->a != NULL && t_byref(n->a->rtype) &&
            (escape_ecls(f, n->a) & CLS_FRESH) != 0) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_RETURN, n);
        }
        return false;
    case VELO_AST_FAIL:
    case VELO_AST_RAISE:
        if (chk_expr(c, f, n->a)) {
            return true;
        }
        if (f->scope && !exit_edge_keeps(c, VELO_LANG_EXIT_FAIL) &&
            n->a != NULL && t_byref(n->a->rtype) &&
            (escape_ecls(f, n->a) & CLS_FRESH) != 0) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_FAIL, n);
        }
        return false;
    case VELO_AST_YIELD:
        if (f->scope) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_YIELD_IN_SCOPE, n);
        }
        return chk_expr(c, f, n->a);
    case VELO_AST_IF:
        return chk_expr(c, f, n->a) || escape_chk_block(c, f, n->b) ||
               escape_chk_block(c, f, n->c);
    case VELO_AST_WHILE:
        if (n->is_parallel) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_PARALLEL_LOOP, n);
        }
        return chk_expr(c, f, n->a) || escape_chk_block(c, f, n->b);
    case VELO_AST_FOR: {
        if (n->is_parallel) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_PARALLEL_LOOP, n);
        }
        /* An instance's own fallible pull: its `!` is not a walk of the
         * PROPAGATE clause, because both backends take the failed exit
         * before the rewind, so the error value keeps its storage. */
        if (chk_expr(c, f,
                     fallible_pull_of_instance(c, f, n) ? n->b->a : n->b)) {
            return true;
        }
        cls_t v = escape_loop_var_cls(c, f, n);
        if (sink_bind(c, f, n->text, n->text_len, v, n->rtype, n)) {
            return true;
        }
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *t = n->items.items[i];
            if (sink_bind(c, f, t->text, t->text_len, v, t->rtype, n)) {
                return true;
            }
        }
        return escape_chk_block(c, f, n->c);
    }
    case VELO_AST_MATCH: {
        if (chk_expr(c, f, n->a)) {
            return true;
        }
        cls_t s = escape_ecls(f, n->a);
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            if (arm == NULL) {
                continue;
            }
            if (arm->a != NULL && arm->a->kind == VELO_AST_PATTERN &&
                arm->a->aux == VELO_AST_PAT_LITERAL &&
                dunder_check(c, f, n->a)) {
                return true; /* a literal arm compares the subject */
            }
            if (chk_pattern_binds(c, f, arm->a, s) || chk_expr(c, f, arm->b) ||
                escape_chk_block(c, f, arm->c)) {
                return true;
            }
        }
        return false;
    }
    case VELO_AST_SELECT:
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *arm = n->items.items[i];
            if (arm == NULL) {
                continue;
            }
            if (arm->kind == VELO_AST_CASE && await_outer_future(f, arm->a)) {
                return escape_refuse(c, f, VELO_LANG_ESCAPE_AWAIT_OUTER_FUTURE,
                                     arm);
            }
            if (chk_expr(c, f, arm->a)) {
                return true;
            }
            if ((arm->kind == VELO_AST_CASE ||
                 arm->kind == VELO_AST_RECV_ARM) &&
                sink_bind(c, f, arm->text, arm->text_len, CLS_MIXED, arm->rtype,
                          arm)) {
                return true;
            }
            if (escape_chk_block(c, f, arm->b)) {
                return true;
            }
        }
        return false;
    case VELO_AST_WITH:
        return chk_expr(c, f, n->a) || chk_expr(c, f, n->c) ||
               (velo_ast_with_session(n) != NULL &&
                chk_expr(c, f, velo_ast_with_session(n)->a)) ||
               escape_chk_block(c, f, n->b);
    case VELO_AST_TRANSACTION:
        return chk_expr(c, f, n->a) || escape_chk_block(c, f, n->b);
    case VELO_AST_DEFER:
        return escape_chk_block(c, f, n->b);
    case VELO_AST_SLEEP:
        return chk_expr(c, f, n->a);
    case VELO_AST_CANCEL:
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
    case VELO_AST_PASS:
        return false;
    default:
        return escape_refuse(c, f, VELO_LANG_ESCAPE_UNKNOWN_NODE, n);
    }
}

/* ------------------------------------------------------- the predicate --- */

/* The result type of TASK_DECL @p d: its annotation's, else the inferred
 * one (codegen's task_ret_type). */
static const velo_lang_type_t *
decl_ret_type(const velo_ast_node_t *d)
{
    return d->a != NULL ? d->a->rtype : d->rtype;
}

/* A CALL scope's result: a word (nothing to copy) or a `str` / `bytes` (one
 * copy across the rewind). Anything else, a fallible union included, is not
 * a CALL scope: its value would have to be copied deep. */
static bool
call_result_ok(const velo_ast_node_t *d)
{
    const velo_lang_type_t *t = decl_ret_type(d);
    return escape_t_word(t) || tkind(t) == VELO_LT_STRING ||
           tkind(t) == VELO_LT_BYTES;
}

/* A CALL_RESULT scope's result: a `str` or `bytes`, bare or the success of
 * a fallible union (its error leaves through the caller's `!`, unrewound). */
static bool
call_result_kept_ok(const velo_ast_node_t *d)
{
    const velo_lang_type_t *t = decl_ret_type(d);
    if (tkind(t) == VELO_LT_ERRUNION) {
        t = t->elem;
    }
    return tkind(t) == VELO_LT_STRING || tkind(t) == VELO_LT_BYTES;
}

bool
velo_lang_call_scope_carries_result(const velo_ast_node_t *task)
{
    if (task == NULL || task->kind != VELO_AST_TASK_DECL) {
        return false;
    }
    velo_lang_type_kind_t k = tkind(decl_ret_type(task));
    return k == VELO_LT_STRING || k == VELO_LT_BYTES;
}

/* The CALL scope's walk (velo_lang_call_scope_escapes): the root frame is
 * the task's body, every name it binds dies with the call, and a parameter
 * holds a value from before the mark (OUTER), as a callee frame entered with
 * OUTER arguments sees it. */
static bool
call_walk(ctx_t *c, frame_t *f)
{
    const velo_ast_node_t *task = c->task;
    if (velo_ast_decl_is_generic(task)) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_NOT_A_SCOPE,
                             task); /* generic */
    }
    if (task->is_generator || subtree_has_kind(task->b, VELO_AST_YIELD)) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_YIELD_IN_SCOPE, task);
    }
    if (c->kind == VELO_LANG_SCOPE_CALL_RESULT ? !call_result_kept_ok(task)
                                               : !call_result_ok(task)) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_RETURN, task);
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (!escape_nm_add(f, p->text, p->text_len, true, CLS_OUTER)) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_OOM, task);
        }
    }
    if (!escape_collect_binders(f, task->b, true)) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_OOM, task);
    }
    {
        bool *cov = calloc(f->n + 1, sizeof(bool));
        if (cov == NULL) {
            return escape_refuse(c, f, VELO_LANG_ESCAPE_OOM, task);
        }
        for (size_t i = 0; i < task->items.count; i++) {
            escape_cov_set(f, cov, task->items.items[i]->text,
                           task->items.items[i]->text_len);
        }
        escape_da_block(f, task->b, cov);
        free(cov);
    }
    escape_fix_classes(c, f, task->b);
    /* The root is a full frame of the task, entered with OUTER arguments: a
     * recursive call whose arguments those cover is judged by this walk
     * (cycle_covered), as a call back into an open callee frame is. */
    cls_t *pcls = calloc(task->items.count + 1, sizeof *pcls);
    if (pcls == NULL) {
        return escape_refuse(c, f, VELO_LANG_ESCAPE_OOM, task);
    }
    for (size_t i = 0; i < task->items.count; i++) {
        pcls[i] = CLS_OUTER | CLS_REACH;
    }
    c->active[c->nactive++] = (active_t){
        .decl = task, .pcls = pcls, .npcls = task->items.count, .want = NULL};
    bool r = escape_chk_block(c, f, task->b);
    c->nactive--;
    free(pcls);
    return r;
}

/* One walk of the predicate over @p c's scope, in @p c's mode; the first
 * escape lands in @p c->why. */
static bool
scope_walk(ctx_t *c)
{
    const velo_ast_node_t *program = c->prog;
    const velo_ast_node_t *task = c->task;
    const velo_ast_node_t *scope = c->scope;
    velo_lang_scope_kind_t kind = c->kind;
    bool call =
        kind == VELO_LANG_SCOPE_CALL || kind == VELO_LANG_SCOPE_CALL_RESULT;
    /* A loop scope's task starts off the path: a call from the pass back
     * into it runs a whole new activation inside the pass, so it is walked
     * like any callee, entered with the call's argument classes. */
    const velo_ast_node_t *seen[1] = {task};
    bind_memo_t memo = {0};
    frame_t f = {.ctx = c,
                 .deep = c->deep,
                 .decl = task,
                 .memo = &memo,
                 .scope = true,
                 .seen = seen,
                 .nseen = call ? 1 : 0};
    bool r = false;
    if (call) {
        if (program == NULL || task == NULL ||
            task->kind != VELO_AST_TASK_DECL || task->b == NULL ||
            scope != task) {
            r = escape_refuse(c, &f, VELO_LANG_ESCAPE_NOT_A_SCOPE, scope);
        } else {
            r = call_walk(c, &f);
        }
        goto out;
    }
    if (program == NULL || task == NULL || task->kind != VELO_AST_TASK_DECL ||
        task->b == NULL || scope == NULL ||
        (scope->kind != VELO_AST_FOR && scope->kind != VELO_AST_WHILE) ||
        (kind == VELO_LANG_SCOPE_INSTANCE && scope->kind != VELO_AST_FOR) ||
        !subtree_has(task->b, scope)) {
        r = escape_refuse(c, &f, VELO_LANG_ESCAPE_NOT_A_SCOPE, scope);
        goto out;
    }
    if (scope->is_parallel) {
        r = escape_refuse(c, &f, VELO_LANG_ESCAPE_PARALLEL_LOOP, scope);
        goto out;
    }
    /* The REGION: what runs after the mark and before the rewind. */
    bool inst = kind == VELO_LANG_SCOPE_INSTANCE;
    bool is_for = scope->kind == VELO_AST_FOR;
    const velo_ast_node_t *body = is_for ? scope->c : scope->b;
    const velo_ast_node_t *head = is_for ? (inst ? scope->b : NULL) : scope->a;
    if (subtree_has_kind(body, VELO_AST_YIELD) ||
        subtree_has_kind(head, VELO_AST_YIELD)) {
        r = escape_refuse(c, &f, VELO_LANG_ESCAPE_YIELD_IN_SCOPE, scope);
        goto out;
    }
    if (!inst && is_for && escape_lazy_pull_decl(scope->b) != NULL) {
        r = escape_refuse(c, &f, VELO_LANG_ESCAPE_LAZY_PULL, scope);
        goto out;
    }
    /* Candidate names: everything written in the region (the loop header's
     * own targets included). */
    if (!escape_collect_binders(&f, inst ? scope : body, true) ||
        !escape_collect_binders(&f, head, true) ||
        (is_for && !escape_nm_add(&f, scope->text, scope->text_len, true, 0))) {
        r = escape_refuse(c, &f, VELO_LANG_ESCAPE_OOM, scope);
        goto out;
    }
    for (size_t i = 0; is_for && i < scope->items.count; i++) {
        if (!escape_nm_add(&f, scope->items.items[i]->text,
                           scope->items.items[i]->text_len, true, 0)) {
            r = escape_refuse(c, &f, VELO_LANG_ESCAPE_OOM, scope);
            goto out;
        }
    }
    /* Not iteration-fresh: a parameter; a name read anywhere outside the
     * region; a read inside it not definitely assigned earlier in the pass. */
    for (size_t i = 0; i < task->items.count; i++) {
        nm_t *e = escape_nm_find(&f, task->items.items[i]->text,
                                 task->items.items[i]->text_len);
        if (e != NULL) {
            e->local = false;
        }
    }
    {
        bool *cov = calloc(f.n + 1, sizeof(bool));
        if (cov == NULL) {
            r = escape_refuse(c, &f, VELO_LANG_ESCAPE_OOM, scope);
            goto out;
        }
        if (inst) {
            escape_da_reads(&f, scope->b, cov);
        } else if (!is_for) {
            escape_da_reads(&f, scope->a, cov);
        }
        if (is_for) {
            escape_cov_set(&f, cov, scope->text, scope->text_len);
            for (size_t i = 0; i < scope->items.count; i++) {
                escape_cov_set(&f, cov, scope->items.items[i]->text,
                               scope->items.items[i]->text_len);
            }
        }
        escape_da_block(&f, body, cov);
        free(cov);
    }
    /* PASS-FRESH: every read in the region definitely assigned earlier in
     * the pass, whatever reads it outside (a carried future's reads). */
    for (size_t i = 0; i < f.n; i++) {
        f.names[i].pass_fresh = f.names[i].local;
    }
    if (inst) {
        escape_outside_reads(&f, task->b, scope, NULL);
    } else if (is_for) {
        escape_outside_reads(&f, task->b, body, NULL);
    } else {
        escape_outside_reads(&f, task->b, scope->a, body);
    }
    escape_mark_carried(c, &f);
    if (c->carry_over) {
        /* rewinding with one of them long-lived would grow the loop */
        r = escape_refuse(c, &f, VELO_LANG_ESCAPE_CARRY_CAP, scope);
        goto out;
    }
    if (!inst && is_for) {
        /* The root loop's own header binding is written on every pass with a
         * value its pre-mark iterable produced (or minted per pass). */
        cls_t v = escape_loop_var_cls(c, &f, scope);
        (void)escape_join_name(&f, scope->text, scope->text_len, v);
        for (size_t i = 0; i < scope->items.count; i++) {
            (void)escape_join_name(&f, scope->items.items[i]->text,
                                   scope->items.items[i]->text_len, v);
        }
    }
    escape_fix_classes(c, &f, inst ? scope : body);
    if (!is_for && head != NULL) {
        escape_fix_classes(c, &f, head);
    }
    if (!inst && is_for) {
        cls_t v = escape_loop_var_cls(c, &f, scope);
        if (sink_bind(c, &f, scope->text, scope->text_len, v, scope->rtype,
                      scope)) {
            r = true;
            goto out;
        }
        for (size_t i = 0; i < scope->items.count; i++) {
            const velo_ast_node_t *t = scope->items.items[i];
            if (sink_bind(c, &f, t->text, t->text_len, v, t->rtype, scope)) {
                r = true;
                goto out;
            }
        }
        r = escape_chk_block(c, &f, body);
    } else if (inst) {
        r = chk_stmt(c, &f, scope);
    } else {
        r = chk_expr(c, &f, scope->a) || escape_chk_block(c, &f, body);
    }
    if (!r && !escape_collect_carried(c, &f)) {
        r = escape_refuse(c, &f, VELO_LANG_ESCAPE_CARRY_CAP, scope);
    }
out:
    free(f.names);
    return r;
}

bool
velo_lang_scope_value_escapes_carrying(const velo_ast_node_t *program,
                                       const velo_ast_node_t *task,
                                       const velo_ast_node_t *scope,
                                       velo_lang_scope_kind_t kind,
                                       velo_lang_escape_why_t *why,
                                       velo_lang_scope_carries_t *carries)
{
    if (carries == NULL && (kind == VELO_LANG_SCOPE_ITERATION ||
                            kind == VELO_LANG_SCOPE_INSTANCE)) {
        /* a caller that copies nothing is refused what the carrying answer
         * refuses for the cap: past it the walk without carries would keep
         * the extra ones long-lived */
        velo_lang_scope_carries_t probe = {.count = 0};
        velo_lang_escape_why_t pw;
        if (velo_lang_scope_value_escapes_carrying(program, task, scope, kind,
                                                   &pw, &probe) &&
            pw.reason == VELO_LANG_ESCAPE_CARRY_CAP) {
            if (why != NULL) {
                *why = pw;
            }
            return true;
        }
    }
    ctx_t *c = calloc(1, sizeof *c);
    if (c == NULL) {
        if (why != NULL) {
            *why = (velo_lang_escape_why_t){
                .reason = VELO_LANG_ESCAPE_OOM, .node = scope, .decl = task};
        }
        if (carries != NULL) {
            carries->count = 0;
        }
        return true;
    }
    bool r = false;
    /* Why the walk that let names carry escaped: what refused the carry,
     * which the walk without them reports as the outer binding it left. */
    velo_lang_escape_why_t carry_why = {0};
    /* DEEP mode first; a store it cannot follow sends the walk round again
     * without it. Every other escape it finds the plain walk finds too (the
     * checks are monotone in the bits, and DEEP mode only clears bits). A
     * walk that let names carry and still escaped is repeated without them:
     * a carried name's reads are FRESH, which can refuse what reading it
     * OUTER admits. */
    for (int mode = carries != NULL ? 0 : 1; mode < 2; mode++) {
        for (int pass = 0; pass < 2; pass++) {
            free((void *)c->dunders);
            velo_lang_waits_t *waits = c->waits;
            *c = (ctx_t){.prog = program,
                         .waits = waits,
                         .task = task,
                         .scope = scope,
                         .kind = kind,
                         .budget = ESCAPE_WALK_BUDGET,
                         .ret_budget = ESCAPE_WALK_BUDGET,
                         .deep = pass == 0,
                         .carries = mode == 0 ? carries : NULL,
                         .ret_low = UINT_MAX};
            if (carries != NULL) {
                carries->count = 0;
            }
            r = scope_walk(c);
            if (!r || !c->deep_broken) {
                break;
            }
        }
        if (!r || mode != 0 || c->ncarry_cand == 0 ||
            c->why.reason == VELO_LANG_ESCAPE_CARRY_CAP) {
            break;
        }
        carry_why = c->why;
    }
    if (why != NULL) {
        *why = c->why;
        if (r && carry_why.reason != VELO_LANG_ESCAPE_NONE &&
            why->reason == VELO_LANG_ESCAPE_OUTER_BINDING) {
            *why = carry_why;
        }
        if (!r) {
            why->reason = VELO_LANG_ESCAPE_NONE;
            why->node = NULL;
            why->decl = NULL;
        }
    }
    if (r && carries != NULL) {
        carries->count = 0;
    }
    free((void *)c->dunders);
    velo_lang_waits_destroy(c->waits);
    free(c);
    return r;
}

bool
velo_lang_call_result_scope_escapes(const velo_ast_node_t *program,
                                    const velo_ast_node_t *task)
{
    return velo_lang_scope_value_escapes_carrying(
        program, task, task, VELO_LANG_SCOPE_CALL_RESULT, NULL, NULL);
}

bool
velo_lang_call_scope_escapes(const velo_ast_node_t *program,
                             const velo_ast_node_t *task,
                             velo_lang_escape_why_t *why)
{
    return velo_lang_scope_value_escapes_carrying(
        program, task, task, VELO_LANG_SCOPE_CALL, why, NULL);
}
