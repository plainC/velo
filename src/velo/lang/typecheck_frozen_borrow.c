/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_frozen_borrow.c
 * @brief Checker: borrowing-return summaries and call records.
 *
 * The call-record and summary tables, reach bit sets, the call share walk,
 * the borrowed-frozen memo and the per-call records the borrowing return
 * reads (D8).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_frozen_internal.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

/* ---- the borrowing return (docs/mutability-design.md DEC-802-4 (b)) ----- */

/* One argument a call record binds: the slot of the callee's reach it
 * fills, and whether it is an extra one a `*args` / `**kwargs` parameter
 * collects (one level below that parameter's own object). */
typedef struct {
    const velo_ast_node_t *arg;
    int slot;
    bool extra;
    /* A Set, or a Dict with mutable-typed keys (tc_type_keyed), whose key
     * the call's result may be, hold or be held by: what the callee returns
     * from below it may be a key, frozen by its type; 1 + its read-out kind
     * (TC_KEY_PURE, a Dict's TC_KEY_PAIR / TC_KEY_PAIR_VALUE), 0 if none. */
    unsigned char keyed;
} tc_callarg_t;

/* One CALL's record: whose summary its result reads (@c key; NULL: the
 * type-directed @c typed), whether an unknown callable may return a value
 * from outside it, and the arguments it binds. */
typedef struct tc_callrec {
    const velo_ast_node_t *call;
    const velo_ast_node_t *key;
    tc_reach_t typed;
    tc_callarg_t *args;
    size_t nargs;
    size_t args_cap;
    bool inert; /* its result's type holds no object: nothing to read */
    /* The generator the call runs, or NULL (gen_owns): a generic one's
     * generic original, whose walk answers (gen_generic). */
    const velo_ast_node_t *gen;
    bool gen_generic;
    const velo_ast_node_t *gen_owner; /* a generic method's struct */
} tc_callrec_t;

/* One callable's summary: its return reach in its own slots. A lambda's
 * also what it returns from its captures, as of its creation: the reach in
 * its creator's slots, whether it reaches a capture at all (@c cap_hit) and
 * the frozen answers of its result's own object and of a member. */
typedef struct {
    const velo_ast_node_t *key;
    tc_reach_t ret;
    bool lambda;
    bool cap_hit;
    tc_reach_t cap;
    tc_frozen_t cap_own;
    tc_frozen_t cap_below;
    /* A generator's: a `yield` may share an object one of its immutable
     * locals owns (D10), so every element of a call of it is frozen. */
    bool yields_owned;
    /* ... or only what one of its DEFAULTED parameters holds (the callee
     * owns a default only when the caller omits the argument): its
     * elements are frozen for a call that leaves a defaulted argument out. */
    bool yields_default;
    /* A method's: its body mutates below `self` (door D4), directly, through
     * a `mut` argument or by a call of a method that does. */
    bool mut_below;
} tc_borrow_t;

/* A node pointer -> index map (open addressing; NULL is the empty key). */
typedef struct {
    const void *key;
    size_t idx;
} ptab_ent_t;

typedef struct {
    ptab_ent_t *ents;
    size_t cap; /* a power of two, or 0 */
    size_t n;
} ptab_t;

/* One call's positions call_share_walk has walked in the current top-level
 * walk (@c gen): bit d * (TC_FROZEN_MAX_DEPTH + 1) + k. */
typedef struct {
    const velo_ast_node_t *call;
    uint32_t gen;
    uint64_t
        bits[((TC_FROZEN_MAX_DEPTH + 1) * (TC_FROZEN_MAX_DEPTH + 1) + 63) / 64];
} share_memo_t;

/* One call's call_borrow_frozen answers in the current top-level query
 * (@c gen), one per depth asked (@c have, a bit per depth). */
typedef struct {
    const velo_ast_node_t *call;
    uint32_t gen;
    uint32_t have;
    tc_frozen_t at[TC_FROZEN_MAX_DEPTH + 1];
} frozen_memo_t;

struct tc_borrow_state {
    share_memo_t *memo;
    size_t memo_cap;
    size_t memo_n;
    uint32_t memo_gen;
    int walk_depth;
    tc_borrow_t *sums;
    size_t nsums;
    size_t sums_cap;
    tc_callrec_t *recs;
    size_t nrecs;
    size_t recs_cap;
    ptab_t sum_idx;
    ptab_t rec_idx;
    /* While a lambda's own answer is computed (tc_lambda_borrow): the
     * table index from which bindings (its parameters) count as fresh. */
    int ignore_from;
    /* While a lambda's body is walked at a call of it: the lambda, whose
     * parameters' names are its arguments' there, not the caller's names. */
    const velo_ast_node_t *skip_lambda;
    /* call_borrow_frozen's answers in the current top-level query. */
    frozen_memo_t *fmemo;
    size_t fmemo_cap;
    size_t fmemo_n;
    uint32_t fmemo_gen;
    int frozen_depth;
    /* The fixpoint stopped at its bound (tc_borrow_saturate): every
     * generator's yields count as owned. */
    bool saturated;
    /* The key READ-OUTS (tc_key_readout), each node mapped to the depth
     * from which its value is a Dict key or Set element, times four, plus
     * its tc_key_kind_t; or to KEY_ORIGIN - kind for a keyed call argument
     * that only names one. Keyed by node address and never cleared, as rec_idx:
     * a node freed mid-check whose address is reused would inherit a mark. */
    ptab_t key_idx;
    /* > 0 while a question must not see the read-outs (a Dict's value). */
    int keys_off;
    /* Each method -> its struct (index) or protocol (nstructs + index),
     * rebuilt when either table has grown (method_owner). */
    ptab_t owner_idx;
    int owner_nstructs;
    int owner_nprotocols;
};

#define KEY_ORIGIN SIZE_MAX
#define KEY_ORIGIN_FIRST (SIZE_MAX - 3)

static bool share_memo_seen(struct tc_borrow_state *st,
                            const velo_ast_node_t *e, int d, int k);

static size_t
ptab_home(const void *k, size_t cap)
{
    uint64_t x = (uint64_t)(uintptr_t)k;
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return (size_t)(x & (uint64_t)(cap - 1));
}

static bool
ptab_get(const ptab_t *t, const void *k, size_t *idx)
{
    if (t->cap == 0) {
        return false;
    }
    for (size_t i = ptab_home(k, t->cap);; i = (i + 1) & (t->cap - 1)) {
        if (t->ents[i].key == NULL) {
            return false;
        }
        if (t->ents[i].key == k) {
            *idx = t->ents[i].idx;
            return true;
        }
    }
}

/* Insert or replace; false on out of memory. */
static bool
ptab_put(ptab_t *t, const void *k, size_t idx)
{
    if ((t->n + 1) * 2 > t->cap) {
        size_t cap = t->cap == 0 ? 64 : t->cap * 2;
        ptab_ent_t *e = calloc(cap, sizeof *e);
        if (e == NULL) {
            return false;
        }
        for (size_t i = 0; i < t->cap; i++) {
            if (t->ents[i].key != NULL) {
                size_t j = ptab_home(t->ents[i].key, cap);
                while (e[j].key != NULL) {
                    j = (j + 1) & (cap - 1);
                }
                e[j] = t->ents[i];
            }
        }
        free(t->ents);
        t->ents = e;
        t->cap = cap;
    }
    size_t i = ptab_home(k, t->cap);
    while (t->ents[i].key != NULL && t->ents[i].key != k) {
        i = (i + 1) & (t->cap - 1);
    }
    if (t->ents[i].key == NULL) {
        t->n++;
    }
    t->ents[i] = (ptab_ent_t){.key = k, .idx = idx};
    return true;
}

/* Is @p s a binding tc_lambda_borrow counts as fresh (a lambda parameter
 * while its own answer is computed)? */
bool
borrow_ignored(const tc_t *tc, const sym_t *s)
{
    return tc->borrow != NULL && tc->borrow->ignore_from >= 0 &&
           (int)(s - tc->syms) >= tc->borrow->ignore_from;
}

/* Is @p e (an IDENT) a parameter of the lambda whose body is being walked at
 * a call of it (struct tc_borrow_state.skip_lambda)? Its argument stands
 * for it; the caller's binding of that name is another one. */
bool
borrow_skipped(const tc_t *tc, const velo_ast_node_t *e)
{
    const velo_ast_node_t *lam =
        tc->borrow != NULL ? tc->borrow->skip_lambda : NULL;
    for (size_t i = 0; lam != NULL && i < lam->items.count; i++) {
        const velo_ast_node_t *p = lam->items.items[i];
        if (p != NULL && p->text_len == e->text_len &&
            memcmp(p->text, e->text, e->text_len) == 0) {
            return true;
        }
    }
    return false;
}

static struct tc_borrow_state *
borrow_state(tc_t *tc, const velo_ast_node_t *at)
{
    if (tc->borrow == NULL) {
        tc->borrow = calloc(1, sizeof *tc->borrow);
        if (tc->borrow == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
            return NULL;
        }
        tc->borrow->ignore_from = -1;
    }
    return tc->borrow;
}

/* ---- Dict keys and Set elements, frozen by their type (DEC-1405 b) ----- */

/* @ref tc_type_keyed (typecheck_frozen.h). */
bool
tc_type_keyed(type_t t)
{
    const type_t *k = t.kind == TY_SET    ? t.elem
                      : t.kind == TY_DICT ? t.key
                                          : NULL;
    return k != NULL && tc_type_freezable(*k);
}

/* The read-out kind of a pair from the Dict @p src: TC_KEY_PAIR_VALUE when
 * its value may be, hold or be held by its key's type, else TC_KEY_PAIR. */
static tc_key_kind_t
pair_kind(tc_t *tc, type_t src)
{
    type_t kt = *src.key;
    type_t vt = src.elem != NULL ? *src.elem : scalar(TY_ANY);
    return may_alias(vt, kt) || type_can_hold(tc, vt, kt) ||
                   type_can_hold(tc, kt, vt)
               ? TC_KEY_PAIR_VALUE
               : TC_KEY_PAIR;
}

/* @ref tc_key_readout (typecheck_frozen.h). */
void
tc_key_readout(tc_t *tc, const velo_ast_node_t *n, type_t src, int depth,
               bool pair)
{
    if (n == NULL || depth < 0 || !tc_type_keyed(src)) {
        return;
    }
    tc_key_kind_t kind =
        pair && src.kind == TY_DICT ? pair_kind(tc, src) : TC_KEY_PURE;
    struct tc_borrow_state *st = borrow_state(tc, n);
    if (st != NULL &&
        !ptab_put(&st->key_idx, n, (size_t)depth * 4 + (size_t)kind)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
    }
}

/* Records @p n (a keyed call argument of read-out @p kind) as a key's
 * origin, unless it is a read-out already. */
static void
key_origin_note(tc_t *tc, const velo_ast_node_t *n, tc_key_kind_t kind)
{
    struct tc_borrow_state *st = borrow_state(tc, n);
    size_t idx = 0;
    if (st != NULL && !ptab_get(&st->key_idx, n, &idx) &&
        !ptab_put(&st->key_idx, n, KEY_ORIGIN - (size_t)kind)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
    }
}

/* @ref key_readout_depth (typecheck_frozen_internal.h). */
int
key_readout_depth(const tc_t *tc, const velo_ast_node_t *e, tc_key_kind_t *kind)
{
    const struct tc_borrow_state *st = tc->borrow;
    size_t idx = 0;
    if (st == NULL || st->key_idx.n == 0 || st->keys_off > 0 ||
        !ptab_get(&st->key_idx, e, &idx) || idx >= KEY_ORIGIN_FIRST) {
        return -1;
    }
    if (kind != NULL) {
        *kind = (tc_key_kind_t)(idx & 3U);
    }
    return (int)(idx / 4);
}

/* @ref tc_key_origin (typecheck_frozen.h). */
bool
tc_key_origin(const tc_t *tc, const velo_ast_node_t *o, tc_key_kind_t *kind)
{
    size_t idx = 0;
    if (o == NULL || tc->borrow == NULL ||
        !ptab_get(&tc->borrow->key_idx, o, &idx)) {
        return false;
    }
    if (kind != NULL) {
        *kind = idx >= KEY_ORIGIN_FIRST ? (tc_key_kind_t)(KEY_ORIGIN - idx)
                                        : (tc_key_kind_t)(idx & 3U);
    }
    return true;
}

/* @ref tc_keys_hide (typecheck_frozen.h). */
bool
tc_keys_hide(tc_t *tc)
{
    if (tc->borrow == NULL) {
        return false; /* no read-out recorded yet */
    }
    tc->borrow->keys_off++;
    return true;
}

/* @ref tc_keys_show (typecheck_frozen.h). */
void
tc_keys_show(tc_t *tc, bool hidden)
{
    if (hidden) {
        tc->borrow->keys_off--;
    }
}

static tc_borrow_t *
sum_find(const tc_t *tc, const velo_ast_node_t *key)
{
    size_t i = 0;
    if (tc->borrow == NULL || key == NULL ||
        !ptab_get(&tc->borrow->sum_idx, key, &i)) {
        return NULL;
    }
    return &tc->borrow->sums[i];
}

/* The summary of @p key, created empty when there is none (NULL: out of
 * memory, reported at @p key). */
static tc_borrow_t *
sum_get(tc_t *tc, const velo_ast_node_t *key)
{
    tc_borrow_t *b = sum_find(tc, key);
    if (b != NULL) {
        return b;
    }
    struct tc_borrow_state *st = borrow_state(tc, key);
    if (st == NULL) {
        return NULL;
    }
    if (st->sums == NULL || st->nsums >= st->sums_cap) {
        size_t cap = st->sums_cap == 0 ? 32 : st->sums_cap * 2;
        tc_borrow_t *g = realloc(st->sums, cap * sizeof *g);
        if (g == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, key, "out of memory");
            return NULL;
        }
        st->sums = g;
        st->sums_cap = cap;
    }
    if (!ptab_put(&st->sum_idx, key, st->nsums)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, key, "out of memory");
        return NULL;
    }
    st->sums[st->nsums] = (tc_borrow_t){.key = key};
    return &st->sums[st->nsums++];
}

const tc_callrec_t *
rec_find(const tc_t *tc, const velo_ast_node_t *call)
{
    size_t i = 0;
    if (tc->borrow == NULL || !ptab_get(&tc->borrow->rec_idx, call, &i)) {
        return NULL;
    }
    return &tc->borrow->recs[i];
}

static tc_callrec_t *
rec_find_mut(tc_t *tc, const velo_ast_node_t *call)
{
    return (tc_callrec_t *)rec_find(tc, call);
}

uint32_t
slot_bit(int slot)
{
    if (slot < 0 || slot > TC_REACH_OUTSIDE) {
        slot = TC_REACH_SLOT_LAST;
    }
    return 1u << (unsigned)slot;
}

static void
reach_or(tc_reach_t *a, tc_reach_t b)
{
    a->own_exact |= b.own_exact;
    a->own_deep |= b.own_deep;
    a->below_exact |= b.below_exact;
    a->below_deep |= b.below_deep;
}

bool
reach_empty(tc_reach_t r)
{
    return (r.own_exact | r.own_deep | r.below_exact | r.below_deep) == 0;
}

/* The four relations of one slot as bits. */
enum { R_OE = 1, R_OD = 2, R_BE = 4, R_BD = 8 };

static unsigned
reach_bits(tc_reach_t r, uint32_t bit)
{
    return ((r.own_exact & bit) != 0 ? R_OE : 0u) |
           ((r.own_deep & bit) != 0 ? R_OD : 0u) |
           ((r.below_exact & bit) != 0 ? R_BE : 0u) |
           ((r.below_deep & bit) != 0 ? R_BD : 0u);
}

static void
reach_set_bits(tc_reach_t *r, uint32_t bit, unsigned b)
{
    if (b & R_OE) {
        r->own_exact |= bit;
    }
    if (b & R_OD) {
        r->own_deep |= bit;
    }
    if (b & R_BE) {
        r->below_exact |= bit;
    }
    if (b & R_BD) {
        r->below_deep |= bit;
    }
}

/* A slot's relations re-read for an EXTRA argument, which sits one level
 * below the collecting parameter's own (fresh) object. */
static unsigned
extra_bits(unsigned b)
{
    unsigned r = 0;
    if (b & R_OE) {
        r |= R_BE;
    }
    if (b & R_OD) {
        r |= R_OE | R_OD;
    }
    if (b & R_BE) {
        r |= R_BE;
    }
    if (b & R_BD) {
        r |= R_BE | R_BD;
    }
    return r;
}

/* What a reach visit collects, and which bindings it counts: every one,
 * only those at or above @c floor (a lambda's parameters), or only those
 * below it (its captures; a call's unknown or captured value counts as
 * one). */
typedef enum { REACH_ALL, REACH_INSIDE, REACH_OUTSIDE } reach_which_t;

typedef struct {
    tc_reach_t r;
    int floor;
    reach_which_t which;
    bool hit; /* a counted binding was reached */
} reach_ctx_t;

/* share_walk's visitor composing a reached binding's reach: its object at
 * @p k below it is the value's object at @p d below. A binding with no name
 * is a call's stand-in for what it returns from outside (call_share_walk). */
static void
reach_visit(tc_t *tc, sym_t *s, int k, int d, void *ctx)
{
    reach_ctx_t *c = ctx;
    bool outside = s->name == NULL || (int)(s - tc->syms) < c->floor;
    if ((c->which == REACH_INSIDE && outside) ||
        (c->which == REACH_OUTSIDE && !outside)) {
        return;
    }
    c->hit = true;
    tc_reach_t r = s->flow.reach;
    uint32_t all = r.own_exact | r.own_deep | r.below_exact | r.below_deep;
    if (k == 0) {
        if (d == 0) {
            c->r.own_exact |= r.own_exact;
            c->r.own_deep |= r.own_deep;
        } else {
            c->r.below_exact |= r.own_exact;
            c->r.below_deep |= r.own_deep;
        }
        c->r.below_exact |= r.below_exact;
        c->r.below_deep |= r.below_deep;
    } else if (d == 0) {
        /* An object below the binding's: below a root; or, where the
         * root's own object sits below the binding's, that object or one
         * above it; or above an object below a root. */
        c->r.own_deep |= all;
        c->r.own_exact |= r.below_exact;
        c->r.below_exact |= r.below_exact;
        c->r.below_deep |= r.below_deep;
    } else {
        c->r.below_deep |= all;
        c->r.below_exact |= r.below_exact;
    }
}

/* The reach of @p e's value at @p d below a new value (0: it is the value). */
tc_reach_t
reach_of(tc_t *tc, const velo_ast_node_t *e, int d, int k)
{
    reach_ctx_t c = {.which = REACH_ALL};
    share_walk(tc, e, d, k, reach_visit, &c);
    return c.r;
}

/* The reach a call's result takes from its callee: the summary of its key,
 * or its type-directed one; NULL @p *sum for the latter (or a key with no
 * summary yet: an empty one, a fresh result). */
static tc_reach_t
rec_reach(const tc_t *tc, const tc_callrec_t *rec, const tc_borrow_t **sum)
{
    *sum = NULL;
    if (rec->key == NULL) {
        return rec->typed;
    }
    *sum = sum_find(tc, rec->key);
    return *sum != NULL ? (*sum)->ret : (tc_reach_t){0};
}

/* Does the call @p rec leave out an argument of a defaulted parameter of
 * the generator it runs? Only an argument that binds the parameter itself
 * (not one a `*args` / `**kwargs` collects) counts as given; a callee slot
 * is its index in the declaration's parameters (`self` is 0). */
static bool
call_omits_default(const tc_callrec_t *rec)
{
    for (size_t i = 0; i < rec->gen->items.count; i++) {
        const velo_ast_node_t *p = rec->gen->items.items[i];
        if (p->kind != VELO_AST_PARAM || p->b == NULL) {
            continue;
        }
        bool given = false;
        for (size_t k = 0; k < rec->nargs && !given; k++) {
            given = !rec->args[k].extra && rec->args[k].slot == (int)i;
        }
        if (!given) {
            return true;
        }
    }
    return false;
}

/* D10: are the elements of the call @p rec's result frozen, because the
 * generator it runs may yield what one of its immutable locals owns? */
static bool
gen_owns(const tc_t *tc, const tc_callrec_t *rec)
{
    if (rec->gen == NULL) {
        return false;
    }
    if (rec->gen_generic) {
        /* Not the summary, nor its saturation: the original's walk is the
         * one answer every check of the tree reads. */
        unsigned g = tc_generic_gen_owns(tc, rec->gen, rec->gen_owner);
        return (g & TC_GEN_OWNED) != 0 ||
               ((g & TC_GEN_DEFAULT) != 0 && call_omits_default(rec));
    }
    if (tc->borrow->saturated) {
        return true;
    }
    const tc_borrow_t *sum = sum_find(tc, rec->gen);
    if (sum == NULL) {
        return false;
    }
    return sum->yields_owned ||
           (sum->yields_default && call_omits_default(rec));
}

/* Does the result of the call @p e (with its record) borrow anything? */
bool
call_borrows(const tc_t *tc, const velo_ast_node_t *e)
{
    const tc_callrec_t *rec = rec_find(tc, e);
    if (rec == NULL) {
        return false;
    }
    if (gen_owns(tc, rec)) {
        return true; /* D10: its elements are frozen */
    }
    const tc_borrow_t *sum = NULL;
    tc_reach_t r = rec_reach(tc, rec, &sum);
    return !reach_empty(r) ||
           (sum != NULL && sum->lambda &&
            (sum->cap_hit || sum->cap_own.frozen || sum->cap_below.frozen));
}

/* Queue one argument the result relates to by @p bits on the walk @p w,
 * the result's object at @p k below it being the new value's at @p d. */
static void
share_arg(velo_ast_walk_t *w, const velo_ast_node_t *arg, unsigned bits, int d,
          int k)
{
    if (bits & R_OE) {
        velo_ast_walk_push(w, arg, SHARE_TAG(d, k));
    }
    if (bits & R_OD) {
        velo_ast_walk_push(w, arg, SHARE_TAG(d, k + 1));
    }
    if (bits & R_BE) {
        if (k == 0) {
            velo_ast_walk_push(w, arg, SHARE_TAG(d + 1, 0));
        } else {
            /* The object at k may be the argument's, below it or above
             * it. */
            velo_ast_walk_push(w, arg, SHARE_TAG(d, 0));
            velo_ast_walk_push(w, arg, SHARE_TAG(d, 1));
            velo_ast_walk_push(w, arg, SHARE_TAG(d + 1, 0));
        }
    }
    if (bits & R_BD) {
        if (k == 0) {
            velo_ast_walk_push(w, arg, SHARE_TAG(d + 1, 1));
        } else {
            /* Below the argument's object, or above an object below it. */
            velo_ast_walk_push(w, arg, SHARE_TAG(d, 1));
            velo_ast_walk_push(w, arg, SHARE_TAG(d + 1, 1));
        }
    }
}

/* A stand-in binding for what a call returns from outside its callee (a
 * capture, an unknown function value's result): reached with @p reach. */
static void
visit_outside(tc_t *tc, tc_reach_t reach, int d, int k, share_fn_t fn,
              void *ctx)
{
    sym_t ghost;
    memset(&ghost, 0, sizeof ghost);
    ghost.flow.reach = reach;
    fn(tc, &ghost, k, d, ctx);
}

/* @ref share_walk_enter (declared above): false when it counted nothing,
 * which its share_walk_leave must be told. */
bool
share_walk_enter(tc_t *tc)
{
    struct tc_borrow_state *st = tc->borrow;
    if (st == NULL) {
        return false; /* no call record: call_share_walk never runs */
    }
    if (st->walk_depth == 0) {
        st->memo_gen++;
        st->memo_n = 0;
    }
    st->walk_depth++;
    return true;
}

/* @ref share_walk_leave (declared above). */
void
share_walk_leave(tc_t *tc, bool counted)
{
    if (counted) {
        tc->borrow->walk_depth--;
    }
}

/* share_walk_step's CALL arm: queues on @p w the arguments the call's
 * callee may return (DEC-802-4 (b)) and visits the stand-in for what it
 * may return from outside; a lambda's body is walked under its own skip. */
void
call_share_walk(velo_ast_walk_t *w, const share_walk_q_t *q,
                const velo_ast_node_t *e, int d, int k)
{
    tc_t *tc = q->tc;
    const tc_callrec_t *rec = rec_find(tc, e);
    if (rec == NULL) {
        return;
    }
    struct tc_borrow_state *st = tc->borrow;
    /* Under a lambda's skip a visit differs from one without it: no memo. */
    if (st->skip_lambda == NULL && share_memo_seen(st, e, d, k)) {
        return;
    }
    const tc_borrow_t *sum = NULL;
    tc_reach_t r = rec_reach(tc, rec, &sum);
    for (size_t i = 0; i < rec->nargs; i++) {
        const tc_callarg_t *a = &rec->args[i];
        unsigned bits = reach_bits(r, slot_bit(a->slot));
        if (a->extra) {
            bits = extra_bits(bits);
        }
        if (q->keys && a->keyed != 0 && a->keyed - 1 != TC_KEY_PAIR_VALUE &&
            (bits & (R_OD | R_BE | R_BD))) {
            bits &= ~(unsigned)(R_OD | R_BE | R_BD); /* a key: frozen */
        }
        if (bits != 0 && a->arg != NULL) {
            share_arg(w, a->arg, bits, d, k);
        }
    }
    uint32_t ob = slot_bit(TC_REACH_OUTSIDE);
    unsigned outb = reach_bits(r, ob);
    if (outb != 0) {
        tc_reach_t o = {0};
        reach_set_bits(&o, ob, outb);
        visit_outside(tc, o, d, k, q->fn, q->ctx);
    }
    if (sum != NULL && sum->lambda && sum->cap_hit) {
        /* What it captured: as of its creation, and the captured bindings
         * as they are now (a store into one since reaches the result). */
        visit_outside(tc, sum->cap, d, k, q->fn, q->ctx);
        const velo_ast_node_t *saved = st->skip_lambda;
        st->skip_lambda = rec->key;
        share_walk(tc, rec->key->a, d, k, q->fn, q->ctx);
        st->skip_lambda = saved;
    }
}

/* tc_expr_frozen for the result of a call with a record: the frozen answer
 * of every argument its callee may return, at the depth it would sit at,
 * and of what it may return from outside. */
static tc_frozen_t call_borrow_compute(tc_t *tc, const velo_ast_node_t *e,
                                       const tc_callrec_t *rec, int depth);

/* The memo slot of the call @p e in the current query (NULL: out of
 * memory, answer without it). */
static frozen_memo_t *
frozen_memo_slot(struct tc_borrow_state *st, const velo_ast_node_t *e)
{
    if ((st->fmemo_n + 1) * 2 > st->fmemo_cap) {
        size_t cap = st->fmemo_cap == 0 ? 32 : st->fmemo_cap * 2;
        frozen_memo_t *g = calloc(cap, sizeof *g);
        if (g == NULL) {
            return NULL;
        }
        for (size_t i = 0; i < st->fmemo_cap; i++) {
            if (st->fmemo[i].call != NULL &&
                st->fmemo[i].gen == st->fmemo_gen) {
                size_t j = ptab_home(st->fmemo[i].call, cap);
                while (g[j].call != NULL) {
                    j = (j + 1) & (cap - 1);
                }
                g[j] = st->fmemo[i];
            }
        }
        free(st->fmemo);
        st->fmemo = g;
        st->fmemo_cap = cap;
    }
    size_t i = ptab_home(e, st->fmemo_cap);
    while (st->fmemo[i].call != NULL && st->fmemo[i].gen == st->fmemo_gen &&
           st->fmemo[i].call != e) {
        i = (i + 1) & (st->fmemo_cap - 1);
    }
    frozen_memo_t *m = &st->fmemo[i];
    if (m->call != e || m->gen != st->fmemo_gen) {
        m->call = e;
        m->gen = st->fmemo_gen;
        m->have = 0;
        st->fmemo_n++;
    }
    return m;
}

/* tc_expr_frozen for the result of a call with a record, memoized per
 * (call, depth) within one top-level query: a chain or nest of borrowing
 * calls asks each one once per depth, not once per path. */
tc_frozen_t
call_borrow_frozen(tc_t *tc, const velo_ast_node_t *e, int depth)
{
    const tc_callrec_t *rec = rec_find(tc, e);
    if (rec == NULL) {
        return frozen_none();
    }
    struct tc_borrow_state *st = tc->borrow;
    if (st->skip_lambda != NULL || depth < 0 || depth > TC_FROZEN_MAX_DEPTH) {
        return call_borrow_compute(tc, e, rec, depth);
    }
    if (st->frozen_depth == 0) {
        st->fmemo_gen++;
        st->fmemo_n = 0;
    }
    frozen_memo_t *m = frozen_memo_slot(st, e);
    if (m != NULL && (m->have & (1u << (unsigned)depth))) {
        return m->at[depth];
    }
    st->frozen_depth++;
    tc_frozen_t r = call_borrow_compute(tc, e, rec, depth);
    st->frozen_depth--;
    m = frozen_memo_slot(st, e); /* the table may have grown */
    if (m != NULL) {
        m->at[depth] = r;
        m->have |= 1u << (unsigned)depth;
    }
    return r;
}

/* call_borrow_frozen's answer, computed. */
static tc_frozen_t
call_borrow_compute(tc_t *tc, const velo_ast_node_t *e, const tc_callrec_t *rec,
                    int depth)
{
    tc_frozen_t r = frozen_none();
    if (depth >= 1 && gen_owns(tc, rec)) {
        /* D10: a yielded element is frozen to its consumer, which may run
         * while the generator is suspended still holding it. ORed first,
         * so the diagnostic names the yield. */
        r = (tc_frozen_t){.frozen = true, .origin = rec->gen};
    }
    const tc_borrow_t *sum = NULL;
    tc_reach_t reach = rec_reach(tc, rec, &sum);
    bool own = false;
    for (size_t i = 0; i < rec->nargs; i++) {
        const tc_callarg_t *a = &rec->args[i];
        unsigned bits = reach_bits(reach, slot_bit(a->slot));
        if (a->extra) {
            bits = extra_bits(bits);
        }
        if (bits == 0 || a->arg == NULL) {
            continue;
        }
        if (a->keyed &&
            ((bits & R_OD) || (depth >= 1 && (bits & (R_BE | R_BD))))) {
            /* DEC-1405 (b): a key read out of a keyed argument. */
            key_origin_note(tc, a->arg, (tc_key_kind_t)(a->keyed - 1));
            r = frozen_or(r, (tc_frozen_t){.frozen = true, .origin = a->arg});
        }
        if (bits & R_OE) {
            r = frozen_or(r, expr_frozen(tc, a->arg, depth));
            own = true;
        }
        if (bits & R_OD) {
            r = frozen_or(r, expr_frozen(tc, a->arg, TC_FROZEN_MAX_DEPTH));
            own = true;
        }
        if (depth >= 1 && (bits & (R_BE | R_BD))) {
            tc_frozen_t f = expr_frozen(
                tc, a->arg, (bits & R_BD) ? TC_FROZEN_MAX_DEPTH : depth - 1);
            f.borrowed = false;
            r = frozen_or(r, f);
        }
    }
    unsigned outb = reach_bits(reach, slot_bit(TC_REACH_OUTSIDE));
    if ((outb & (R_OE | R_OD)) || (depth >= 1 && (outb & (R_BE | R_BD)))) {
        r = frozen_or(r, (tc_frozen_t){.frozen = true, .origin = e});
    }
    if (sum != NULL && sum->lambda) {
        r = frozen_or(r, sum->cap_own);
        if (depth >= 1) {
            r = frozen_or(r, sum->cap_below);
        }
        /* As of its creation: a captured binding is marked shared then
         * (tc_note_captures), so no frozen value is stored into it since. */
        own = own || sum->cap_own.view;
    }
    r.view = own;
    return r;
}

/* The type of the field @p name of the struct type @p st, at its instance
 * (false: no such field, or not a struct). */
static bool
field_type_named(tc_t *tc, type_t st, const char *name, uint32_t len,
                 type_t *out)
{
    const velo_ast_node_t *sd = st.sdecl;
    if (st.kind != TY_STRUCT || sd == NULL ||
        sd->kind != VELO_AST_STRUCT_DECL) {
        return false;
    }
    const velo_ast_node_t *field = NULL;
    for (size_t i = 0; i < sd->items.count && field == NULL; i++) {
        const velo_ast_node_t *f = sd->items.items[i];
        if (f != NULL && f->kind == VELO_AST_FIELD && f->text_len == len &&
            memcmp(f->text, name, len) == 0) {
            field = f;
        }
    }
    if (field == NULL) {
        return false;
    }
    tvar_binding_t *b = NULL;
    int nb = 0;
    if (sd->c != NULL) {
        b = tc_bindings_push(tc);
        if (b == NULL) {
            return false;
        }
        nb = struct_instance_bindings(&st, b);
    }
    const velo_ast_node_t *saved_scope = tc->tparam_scope;
    uint16_t saved_mod = tc->cur_mod;
    tc->tparam_scope = sd->c;
    tc->cur_mod = sd->mod_id;
    type_t ft = tc_field_type(tc, field);
    tc->tparam_scope = saved_scope;
    tc->cur_mod = saved_mod;
    if (b != NULL) {
        ft = subst(tc, ft, b, nb);
        tc_bindings_pop(tc);
    }
    *out = ft;
    return true;
}

/* The static type of the chain @p e (a name, `x.f`, `x[i]`) when the
 * bindings and declarations tell it; false otherwise. */
static bool
chain_type(tc_t *tc, const velo_ast_node_t *e, type_t *out, int hops)
{
    if (e == NULL || hops > TC_FROZEN_MAX_DEPTH) {
        return false;
    }
    type_t t;
    switch (e->kind) {
    case VELO_AST_IDENT: {
        const sym_t *s = sym_find(tc, e->text, e->text_len);
        if (s == NULL) {
            return false;
        }
        *out = s->flow.ty;
        return true;
    }
    case VELO_AST_ATTR:
        return chain_type(tc, e->a, &t, hops + 1) &&
               field_type_named(tc, t, e->text, e->text_len, out);
    case VELO_AST_INDEX:
        if (!chain_type(tc, e->a, &t, hops + 1) || t.elem == NULL ||
            (t.kind != TY_LIST && t.kind != TY_DICT)) {
            return false;
        }
        *out = *t.elem;
        return true;
    default:
        return false;
    }
}

/* Is the chain @p e of a known type that holds no object a mutation or a
 * share can reach (a scalar, a str, a handle; not a function value, which
 * may capture one, nor an unknown or generic type)? */
bool
chain_unfreezable(tc_t *tc, const velo_ast_node_t *e)
{
    type_t t;
    return chain_type(tc, e, &t, 0) && tc_type_inert(t);
}

/* Is the chain @p e a List, Set or Dict of a known type whose every member
 * (element; key and value) is inert (a scalar, a str, a tuple of them)?
 * Then a shallow copy of it shares no object with it. */
bool
chain_members_inert(tc_t *tc, const velo_ast_node_t *e)
{
    type_t t;
    if (!chain_type(tc, e, &t, 0) || t.elem == NULL ||
        !tc_type_inert(*t.elem)) {
        return false;
    }
    switch (t.kind) {
    case TY_LIST:
    case TY_SET:
        return true;
    case TY_DICT:
        return t.key != NULL && tc_type_inert(*t.key);
    default:
        return false;
    }
}

/* Has call_share_walk already walked the call @p e at (@p d, @p k) in this
 * top-level walk? Records it when not: a nest of borrowing calls is walked
 * once per position, not once per path. */
static bool
share_memo_seen(struct tc_borrow_state *st, const velo_ast_node_t *e, int d,
                int k)
{
    unsigned bit = (unsigned)(d * (TC_FROZEN_MAX_DEPTH + 1) + k);
    if ((st->memo_n + 1) * 2 > st->memo_cap) {
        size_t cap = st->memo_cap == 0 ? 64 : st->memo_cap * 2;
        share_memo_t *g = calloc(cap, sizeof *g);
        if (g == NULL) {
            return false; /* walk again: slower, never wrong */
        }
        for (size_t i = 0; i < st->memo_cap; i++) {
            if (st->memo[i].call != NULL && st->memo[i].gen == st->memo_gen) {
                size_t j = ptab_home(st->memo[i].call, cap);
                while (g[j].call != NULL) {
                    j = (j + 1) & (cap - 1);
                }
                g[j] = st->memo[i];
            }
        }
        free(st->memo);
        st->memo = g;
        st->memo_cap = cap;
    }
    size_t i = ptab_home(e, st->memo_cap);
    while (st->memo[i].call != NULL && st->memo[i].gen == st->memo_gen &&
           st->memo[i].call != e) {
        i = (i + 1) & (st->memo_cap - 1);
    }
    share_memo_t *m = &st->memo[i];
    if (m->call != e || m->gen != st->memo_gen) {
        memset(m, 0, sizeof *m);
        m->call = e;
        m->gen = st->memo_gen;
        st->memo_n++;
    }
    uint64_t w = (uint64_t)1 << (bit % 64);
    if (m->bits[bit / 64] & w) {
        return true;
    }
    m->bits[bit / 64] |= w;
    return false;
}

/* @ref tc_borrow_enter (typecheck_internal.h). */
tc_reach_t
tc_borrow_enter(tc_t *tc)
{
    tc_reach_t saved = tc->ret_reach;
    tc->ret_reach = (tc_reach_t){0};
    return saved;
}

/* @ref tc_borrow_leave (typecheck_internal.h). */
void
tc_borrow_leave(tc_t *tc, const velo_ast_node_t *key, tc_reach_t saved)
{
    if (!tc->failed && !reach_empty(tc->ret_reach) &&
        (tc->cur_ret.kind == TY_ANY || tc_borrow_wanted(tc->cur_ret))) {
        tc_borrow_t *b = sum_get(tc, key);
        if (b != NULL) {
            tc_reach_t j = b->ret;
            reach_or(&j, tc->ret_reach);
            if (memcmp(&j, &b->ret, sizeof j) != 0) {
                b->ret = j;
                tc->borrow_changed = true;
            }
        }
    }
    tc->ret_reach = saved;
}

/* owned_visit's context: its answer, and whether the yielded element type
 * can hold a mutable member. */
typedef struct {
    bool owned;
    bool dflt; /* only a defaulted parameter's object was reached */
    bool members_mutable;
} owned_ctx_t;

/* share_walk's visitor for a `yield`'s value: does it reach a binding
 * whose object (or a member) an immutable LOCAL of the generator owns?
 * Not a parameter's without a default (the caller's object: D8 answers for
 * it); one reaching only a DEFAULTED parameter's sets @c dflt (the callee
 * owns it only when the caller omits the argument); and not a
 * call's from outside its callee; an inner generator's yield is its own
 * local's. A hit below the element (@p d >= 1, a `.copy()`) counts only
 * when the element can hold a mutable member. @p ctx: an owned_ctx_t. */
static void
owned_visit(tc_t *tc, sym_t *s, int k, int d, void *ctx)
{
    (void)tc;
    (void)k;
    owned_ctx_t *c = ctx;
    if (d >= 1 && !c->members_mutable) {
        return; /* nothing below the element can be shared */
    }
    int rank = s->flow.frozen ? tc_origin_rank(s->flow.frozen_origin) : 0;
    if (s->flow.interior_frozen &&
        tc_origin_rank(s->flow.interior_origin) > rank) {
        rank = tc_origin_rank(s->flow.interior_origin);
    }
    if (rank == 2 || s->flow.owned_below != NULL) {
        c->owned = true;
    } else if (rank == 1) {
        c->dflt = true;
    }
}

/* @ref tc_note_return (typecheck_internal.h). */
void
tc_note_return(tc_t *tc, const velo_ast_node_t *e, int depth)
{
    if (e == NULL || tc->failed) {
        return;
    }
    reach_or(&tc->ret_reach, reach_of(tc, e, depth, 0));
    if (depth != 1 || tc->cur_generator == NULL) {
        return;
    }
    tc_borrow_t *b = sum_find(tc, tc->cur_generator);
    if (b != NULL && b->yields_owned) {
        return;
    }
    owned_ctx_t c = {
        .members_mutable = type_has_mutable_member(tc, tc->gen_elem),
    };
    share_walk(tc, e, 0, 0, owned_visit, &c);
    if (!c.owned && (!c.dflt || (b != NULL && b->yields_default))) {
        return;
    }
    b = sum_get(tc, tc->cur_generator);
    if (b != NULL) {
        /* A frozen fact keeps one origin, so which defaulted parameter a
         * yield shares is not told apart: yields_default stands for every
         * defaulted parameter of the generator. */
        b->yields_owned = b->yields_owned || c.owned;
        b->yields_default = true;
        tc->borrow_changed = true;
    }
}

/* @ref tc_note_mut_below (typecheck_frozen.h). */
void
tc_note_mut_below(tc_t *tc)
{
    if (tc->cur_method == NULL || tc->failed) {
        return;
    }
    const tc_borrow_t *old = sum_find(tc, tc->cur_method);
    if (old != NULL && old->mut_below) {
        return;
    }
    tc_borrow_t *b = sum_get(tc, tc->cur_method);
    if (b != NULL) {
        b->mut_below = true;
        tc->borrow_changed = true;
    }
}

/* The struct or protocol that declares method @p m, or NULL. */
static const velo_ast_node_t *
method_owner(const tc_t *tc, const velo_ast_node_t *m)
{
    struct tc_borrow_state *st = tc->borrow;
    if (st == NULL) {
        return NULL;
    }
    if (st->owner_nstructs != tc->nstructs ||
        st->owner_nprotocols != tc->nprotocols) {
        free(st->owner_idx.ents);
        st->owner_idx = (ptab_t){0};
        st->owner_nstructs = tc->nstructs;
        st->owner_nprotocols = tc->nprotocols;
        int n = tc->nstructs + tc->nprotocols;
        for (int i = 0; i < n; i++) {
            const velo_ast_node_t *d = i < tc->nstructs
                                           ? tc->structs[i]
                                           : tc->protocols[i - tc->nstructs];
            for (size_t k = 0;
                 d != NULL && d->b != NULL && k < d->b->items.count; k++) {
                if (!ptab_put(&st->owner_idx, d->b->items.items[k],
                              (size_t)i)) {
                    st->owner_nstructs = -1; /* OOM: rebuild next time */
                    return NULL;
                }
            }
        }
    }
    size_t i;
    if (!ptab_get(&st->owner_idx, m, &i)) {
        return NULL;
    }
    return i < (size_t)tc->nstructs ? tc->structs[i]
                                    : tc->protocols[i - (size_t)tc->nstructs];
}

/* D4 for struct @p sd's method @p m: a generic struct's (or a clone's) is
 * its original's walk, which every check of the tree reads alike; any other
 * method's (a mock's too) is its summary bit. */
static bool
struct_method_mut_below(const tc_t *tc, const velo_ast_node_t *sd,
                        const velo_ast_node_t *m)
{
    if (sd != NULL && (velo_ast_decl_is_generic(sd) ||
                       (sd->mono_clone && sd->mono_from != NULL))) {
        return tc_generic_mut_below(tc, m, sd);
    }
    const tc_borrow_t *b = sum_find(tc, m);
    return b != NULL && b->mut_below;
}

/* Does mutating a value of reach @p r at @p depth below it (a receiver
 * call through @p via at depth 0) mutate below `self` (slot 0)? Its own
 * object below `self` always; `self`'s own at depth 1 or through a method
 * mutating below it; an object below it whose own is `self`'s at depth 2
 * (or 1 through such a method), or below `self`'s at depth 1. */
static bool
reach_mutates_below_self(const tc_t *tc, tc_reach_t r, int depth,
                         const velo_ast_node_t *via)
{
    const uint32_t self_bit = 1u; /* `self` is slot 0 */
    if (((r.own_exact | r.own_deep | r.below_exact | r.below_deep) &
         self_bit) == 0) {
        return false;
    }
    if ((r.own_deep & self_bit) != 0) {
        return true;
    }
    if ((r.own_exact & self_bit) != 0 &&
        (depth >= 1 || (via != NULL && tc_method_mut_below(tc, via)))) {
        return true;
    }
    return ((r.below_deep & self_bit) != 0 && depth >= 1) ||
           ((r.below_exact & self_bit) != 0 &&
            (depth >= 2 ||
             (depth == 1 && via != NULL && tc_method_mut_below(tc, via))));
}

/* @ref tc_sym_mutates_below_self (typecheck_frozen.h). */
bool
tc_sym_mutates_below_self(const tc_t *tc, const sym_t *s, int depth,
                          const velo_ast_node_t *via)
{
    if (tc->cur_method == NULL || s == NULL) {
        return false;
    }
    return reach_mutates_below_self(tc, s->flow.reach, depth, via);
}

/* @ref tc_expr_mutates_below_self (typecheck_frozen.h). */
bool
tc_expr_mutates_below_self(tc_t *tc, const velo_ast_node_t *e, int depth,
                           const velo_ast_node_t *via)
{
    if (tc->cur_method == NULL || e == NULL || tc->failed) {
        return false;
    }
    return reach_mutates_below_self(tc, reach_of(tc, e, 0, 0), depth, via);
}

/* @ref tc_method_mut_below (typecheck_frozen.h). */
bool
tc_method_mut_below(const tc_t *tc, const velo_ast_node_t *m)
{
    if (m == NULL) {
        return false;
    }
    const velo_ast_node_t *o = method_owner(tc, m);
    if (o == NULL || o->kind != VELO_AST_PROTOCOL_DECL) {
        return struct_method_mut_below(tc, o, m);
    }
    /* A protocol slot: the receiver's method is any satisfier's. */
    for (int i = 0; i < tc->nstructs; i++) {
        const velo_ast_node_t *sd = tc->structs[i];
        if (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL ||
            !struct_satisfies_protocol(sd, o)) {
            continue;
        }
        const velo_ast_node_t *sm = method_lookup(sd, m->text, m->text_len);
        if (sm != NULL && struct_method_mut_below(tc, sd, sm)) {
            return true;
        }
    }
    return false;
}

/* @ref tc_sym_is_cur_self (typecheck_frozen.h). */
bool
tc_sym_is_cur_self(const tc_t *tc, const sym_t *s)
{
    const velo_ast_node_t *m = tc->cur_method;
    if (m == NULL || s == NULL || tc->nsyms == 0 || s != &tc->syms[0] ||
        m->items.count == 0) {
        return false;
    }
    const velo_ast_node_t *self = m->items.items[0];
    return self->text_len == s->len && memcmp(self->text, s->name, s->len) == 0;
}

/* @ref tc_lambda_borrow (typecheck_internal.h). */
void
tc_lambda_borrow(tc_t *tc, const velo_ast_node_t *lam, int floor)
{
    if (tc->failed || lam->a == NULL) {
        return;
    }
    tc_borrow_t *b = sum_get(tc, lam);
    if (b == NULL) {
        return;
    }
    reach_ctx_t in = {.floor = floor, .which = REACH_INSIDE};
    share_walk(tc, lam->a, 0, 0, reach_visit, &in);
    reach_ctx_t out = {.floor = floor, .which = REACH_OUTSIDE};
    share_walk(tc, lam->a, 0, 0, reach_visit, &out);
    b->lambda = true;
    b->ret = in.r;
    b->cap = out.r;
    b->cap_hit = out.hit;
    /* The frozen answers of what it returns from its captures: its own
     * parameters count as fresh (a call reads its arguments instead). */
    int saved = tc->borrow->ignore_from;
    tc->borrow->ignore_from = floor;
    b->cap_own = expr_frozen(tc, lam->a, 0);
    b->cap_below = members_answer(tc, lam->a);
    tc->borrow->ignore_from = saved;
}

/* @ref tc_borrow_wanted (typecheck_internal.h). */
bool
tc_borrow_wanted(type_t ret)
{
    return tc_type_freezable(ret) || ret.kind == TY_ERRUNION;
}

/* @ref tc_borrow_saturate (typecheck_internal.h). */
void
tc_borrow_saturate(tc_t *tc)
{
    if (tc->borrow == NULL) {
        return;
    }
    for (size_t i = 0; i < tc->borrow->nsums; i++) {
        if (!tc->borrow->sums[i].lambda) {
            tc->borrow->sums[i].ret =
                (tc_reach_t){UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
        }
    }
    tc->borrow->saturated = true;
}

/* @ref tc_borrow_free (typecheck_internal.h). */
void
tc_borrow_free(tc_t *tc)
{
    struct tc_borrow_state *st = tc->borrow;
    if (st == NULL) {
        return;
    }
    for (size_t i = 0; i < st->nrecs; i++) {
        free(st->recs[i].args);
    }
    free(st->recs);
    free(st->sums);
    free(st->sum_idx.ents);
    free(st->rec_idx.ents);
    free(st->key_idx.ents);
    free(st->owner_idx.ents);
    free(st->memo);
    free(st->fmemo);
    free(st);
    tc->borrow = NULL;
}

/* The relations a value of type @p at may have to a result of type @p rt
 * (type-directed: a generic's instance, a protocol slot, an unknown
 * function value). */
static unsigned
typed_bits(tc_t *tc, type_t rt, type_t at)
{
    if (!tc_borrow_wanted(rt)) {
        return 0;
    }
    unsigned b = 0;
    if (may_alias(rt, at) || type_can_hold(tc, at, rt)) {
        b |= R_OE | R_OD;
    }
    if (type_can_hold(tc, rt, at)) {
        b |= R_BE | R_BD;
    }
    return b;
}

/* @ref tc_callrec_open (typecheck_internal.h). */
void
tc_callrec_open(tc_t *tc, const velo_ast_node_t *call,
                const velo_ast_node_t *key, bool outside, type_t ret,
                const velo_ast_node_t *gen, bool gen_generic,
                const velo_ast_node_t *gen_owner)
{
    if (tc->failed) {
        return;
    }
    struct tc_borrow_state *st = borrow_state(tc, call);
    if (st == NULL) {
        return;
    }
    tc_callrec_t *rec = rec_find_mut(tc, call);
    if (rec == NULL) {
        if (st->recs == NULL || st->nrecs >= st->recs_cap) {
            size_t cap = st->recs_cap == 0 ? 64 : st->recs_cap * 2;
            tc_callrec_t *g = realloc(st->recs, cap * sizeof *g);
            if (g == NULL) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
                return;
            }
            st->recs = g;
            st->recs_cap = cap;
        }
        if (!ptab_put(&st->rec_idx, call, st->nrecs)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
            return;
        }
        rec = &st->recs[st->nrecs++];
        *rec = (tc_callrec_t){.call = call};
    }
    rec->key = key;
    rec->nargs = 0;
    rec->typed = (tc_reach_t){0};
    rec->inert = ret.kind != TY_ANY && !tc_borrow_wanted(ret);
    rec->gen = NULL;
    rec->gen_generic = false;
    rec->gen_owner = NULL;
    if (rec->inert) {
        rec->key = NULL; /* a result no binding records the fact of */
        return;
    }
    rec->gen = gen != NULL && gen->is_generator ? gen : NULL;
    rec->gen_generic = gen_generic;
    rec->gen_owner = gen_owner;
    if (gen_generic && gen_owner != NULL && gen_owner->mono_clone &&
        gen_owner->mono_from == NULL) {
        rec->gen = NULL; /* a mock's method: minted, no original to walk */
    }
    while (gen_generic && rec->gen != NULL && rec->gen->mono_from != NULL) {
        rec->gen = rec->gen->mono_from; /* the message names the original */
    }
    if (key == NULL && outside && tc_borrow_wanted(ret)) {
        /* What the unknown callable returns may be a capture's object. */
        reach_set_bits(&rec->typed, slot_bit(TC_REACH_OUTSIDE),
                       R_OE | R_OD | R_BE | R_BD);
    }
}

/* The tc_callarg_t.keyed of an argument of type @p at to a call whose
 * result is of type @p ret: none unless the result may be, hold or be held
 * by @p at's key (`lookup(d, k) -> List[int]` reads a value). */
static unsigned char
arg_keyed(tc_t *tc, type_t at, type_t ret)
{
    if (!tc_type_keyed(at)) {
        return 0;
    }
    type_t kt = at.kind == TY_SET ? *at.elem : *at.key;
    if (!(may_alias(ret, kt) || type_can_hold(tc, ret, kt) ||
          type_can_hold(tc, kt, ret))) {
        return 0;
    }
    return (unsigned char)(1 + (at.kind == TY_SET ? TC_KEY_PURE
                                                  : pair_kind(tc, at)));
}

/* @ref tc_callrec_arg (typecheck_internal.h). */
void
tc_callrec_arg(tc_t *tc, const velo_ast_node_t *call,
               const velo_ast_node_t *arg, int slot, bool extra, type_t ret,
               type_t at)
{
    tc_callrec_t *rec = rec_find_mut(tc, call);
    if (rec == NULL || rec->inert || tc->failed || arg == NULL) {
        return;
    }
    if (rec->key == NULL) {
        /* Type-directed: every argument its own slot. */
        slot = (int)rec->nargs;
        extra = false;
        unsigned b = typed_bits(tc, ret, at);
        int steps = 0;
        if (at.kind == TY_FUNC && at.sig != NULL) {
            /* A function value the callee may call: what it returns may be
             * its capture's object. */
            reach_set_bits(&rec->typed, slot_bit(TC_REACH_OUTSIDE),
                           typed_bits(tc, ret, at.sig->ret));
        } else if (at.kind == TY_FUNC || reaches_func(tc, at, &steps)) {
            reach_set_bits(&rec->typed, slot_bit(TC_REACH_OUTSIDE),
                           tc_borrow_wanted(ret) ? R_OE | R_OD | R_BE | R_BD
                                                 : 0u);
        }
        reach_set_bits(&rec->typed, slot_bit(slot), b);
    }
    if (rec->nargs == rec->args_cap) {
        size_t cap = rec->args_cap == 0 ? 4 : rec->args_cap * 2;
        tc_callarg_t *g = realloc(rec->args, cap * sizeof *g);
        if (g == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, call, "out of memory");
            return;
        }
        rec->args = g;
        rec->args_cap = cap;
    }
    rec->args[rec->nargs++] = (tc_callarg_t){.arg = arg,
                                             .slot = slot,
                                             .extra = extra,
                                             .keyed = arg_keyed(tc, at, ret)};
}

/* A protocol slot's summary, refreshed to the join of what each satisfying
 * struct's method of its name may return (every root, for a generic
 * satisfier or a clone, whose methods are checked after their callers). */
static const velo_ast_node_t *
protocol_slot_key(tc_t *tc, type_t rt, const velo_ast_node_t *slot)
{
    const velo_ast_node_t *pd = rt.sdecl;
    if (pd == NULL || pd->kind != VELO_AST_PROTOCOL_DECL) {
        return NULL;
    }
    tc_reach_t j = {0};
    const tc_satisfiers_t *sat = tc_protocol_satisfiers(tc, pd);
    for (int k = 0; k < (sat != NULL ? sat->n : tc->nstructs); k++) {
        int i = sat != NULL ? sat->rows[k] : k;
        const velo_ast_node_t *sd = tc->structs[i];
        if (sat == NULL && (sd == NULL || sd->kind != VELO_AST_STRUCT_DECL ||
                            !struct_satisfies_protocol(sd, pd))) {
            continue;
        }
        if (sd->mono_clone || velo_ast_decl_is_generic(sd)) {
            j = (tc_reach_t){UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
            break;
        }
        const tc_borrow_t *s =
            sum_find(tc, method_lookup(sd, slot->text, slot->text_len));
        if (s != NULL) {
            reach_or(&j, s->ret);
        }
    }
    tc_borrow_t *b = sum_get(tc, slot);
    if (b == NULL) {
        return NULL;
    }
    b->ret = j;
    return slot;
}

/* @ref tc_callrec_dunder (typecheck_internal.h). */
void
tc_callrec_dunder(tc_t *tc, const velo_ast_node_t *at, type_t rt,
                  const velo_ast_node_t *m, const velo_ast_node_t *recv,
                  const velo_ast_node_t *arg, type_t ret)
{
    bool generic = rt.sdecl != NULL &&
                   (velo_ast_decl_is_generic(rt.sdecl) || rt.sdecl->mono_clone);
    tc_callrec_open(tc, at, tc_method_borrow_key(tc, rt, m), false, ret, m,
                    generic, rt.sdecl);
    tc_callrec_arg(tc, at, recv, 0, false, ret, rt);
    if (arg != NULL) {
        tc_callrec_arg(tc, at, arg, 1, false, ret, scalar(TY_ANY));
    }
}

/* @ref tc_method_borrow_key (typecheck_internal.h). */
const velo_ast_node_t *
tc_method_borrow_key(tc_t *tc, type_t rt, const velo_ast_node_t *m)
{
    if (rt.kind == TY_ENUM) {
        return m;
    }
    if (rt.kind == TY_PROTOCOL) {
        return protocol_slot_key(tc, rt, m);
    }
    if (rt.kind != TY_STRUCT || rt.sdecl == NULL || rt.sdecl->mono_clone ||
        velo_ast_decl_is_generic(rt.sdecl)) {
        return NULL;
    }
    return m;
}

/* The callable @p e (the right-hand side of a function-typed binding) is
 * known to be: a lambda, a non-generic task named bare, or what a local
 * holding one holds. */
const velo_ast_node_t *
fn_source(tc_t *tc, const velo_ast_node_t *e)
{
    if (e == NULL) {
        return NULL;
    }
    if (e->kind == VELO_AST_LAMBDA) {
        return e;
    }
    if (e->kind != VELO_AST_IDENT) {
        return NULL;
    }
    const sym_t *s = sym_find(tc, e->text, e->text_len);
    if (s != NULL) {
        return s->flow.fn_src;
    }
    const tc_sig_t *sig = sig_lookup(tc, e->text, e->text_len);
    if (sig == NULL || sig->decl == NULL || tc_task_is_generic(sig->decl)) {
        return NULL;
    }
    return sig->decl;
}

/* @ref tc_value_borrow_key (typecheck_internal.h). */
const velo_ast_node_t *
tc_value_borrow_key(tc_t *tc, const velo_ast_node_t *callee)
{
    const velo_ast_node_t *k = fn_source(tc, callee);
    if (k != NULL && k->kind == VELO_AST_LAMBDA && tc->in_lambda) {
        /* A lambda's capture answers are its creator's: inside another
         * lambda's body they would be read in the wrong slots. */
        return NULL;
    }
    return k;
}
