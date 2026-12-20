/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* THE NESTED PARKING-CALL HOIST. A state machine parks only at a statement's
 * root (`x = f()`, a bare `f()`, `return f()`, `if f():`, `match f():`), so a
 * call with no plain symbol nested deeper has nowhere to lower. This pass
 * makes every such call a root: in A-normal form, `print(h(), f() + 1)` is
 *
 *     t0 = h()
 *     t1 = f()
 *     print(t0, t1 + 1)
 *
 * and each `tN` is an ordinary local, so every gate, emitter, park count and
 * crossing rule of the binding form applies, in every block context, with
 * nothing to agree on. No boxing and no new statement kind.
 *
 * THE ORDER CONTRACT. The VM evaluates left to right (`in` reads its container
 * first), so everything it evaluates BEFORE a hoisted call must be evaluated
 * before that call here too: a sibling to the left is spilled into its own
 * temp unless it is trivial (ph_trivial: a literal, or a name, which no callee
 * can rebind: there are no mutable globals, and a callee reaches an object
 * through a name, never the name itself). A sibling to the right stays in the
 * residual expression, which still runs after every park. A conditional operand
 * runs inside an `if` that keeps its condition: `and`/`or` and a ternary
 * become one, and so does a chain's third or later operand (ph_lazy_chain). A
 * comprehension whose element parks becomes its own loop over a temp
 * (ph_lazy_comp), and a sibling whose position types it is spilled into a
 * temp annotated with that type (ph_type_node); a type this pass cannot spell
 * leaves the statement unrewritten and it declines as it always did.
 * Keyword arguments run in source order; a store runs its value, then its
 * base and index (ph_store_target), a compound store its base, index and old
 * value before its value (ph_compound_target).
 *
 * An `await` whose result the expression lowering cannot hold (anything but
 * an int, float or bool: `match await h:`, `print(await h)`), and every
 * `await` in a `return` value, is a unit the same way: `t = await h` is the one
 * form every result type lowers through. A scalar await elsewhere keeps its
 * expression lowering.
 *
 * A comprehension is a unit too, in every task the program runs: it lowers
 * only built into a local, so `print([f(x) for x in xs])` is
 * `t = [f(x) for x in xs]` then `print(t)`. Its temp is typed by the
 * comprehension alone, so one whose type its position settles stays put
 * (ph_comp_types_itself). Where it already builds straight into its
 * destination (the whole value bound to a name, returned or iterated by a
 * `for`, or a bulk call's source) it is left alone. A multi-`for` one is one
 * unit with its `_flatten` joins (cg_comp_of), so it builds into its
 * destination the same way.
 *
 * A `!` over a call that does not park is a unit where its statement does
 * not lower it in place (ph_is_tryprop_unit): `g(f()!)` is `t = f()!` then
 * `g(t)`, the binding root that owns the error edge. At the root of an
 * `if`/`elif`/`while` condition, a `for` iterable or a `match` subject a `!`
 * is a unit too, over a parking call or not (`match f()!:` is `t = f()!` then
 * `match t:`): none of them owns an error edge of its own. A `while` head's
 * temps re-run on every pass (ph_while); a `for` over a lazily pulled
 * generator keeps its `!` in the head, where each pass pulls.
 *
 * A call of a task that returns None, used as a value (`print(f())`), is a
 * unit as well: it runs as the statement `f()` and its place reads `None`.
 * And a LOCAL that is None at a point holds the one value None, which no
 * slot of its binding's type can store (ph_erase, before the walk): the
 * store goes, its value running as a statement if it is a call, and each
 * read the checker typed None becomes the literal.
 *
 * A statement is rewritten whole or not at all: ph_stmt_head runs ph_expr
 * dry first. The one exception is a channel park's channel operand
 * (ph_chan_operand), bound even where the head is not rewritten: it is the
 * statement's leftmost operand, so its temp keeps the VM's order either way.
 * codegen_emit re-checks the tree after a rewrite, so the temps are typed
 * exactly as written bindings are.
 *
 * A served Dict op is a parking call too, and a unit everywhere but at the
 * roots its park lowers at (stmt_served_call: a bare op, a `=` binding), so
 * `return d[k]`, `if k in d:` and `match d[k]:` bind it first.
 *
 * A File read stamped a FILE PARK SITE inside an expression is a parking call
 * here, and so is every File read under the pipe latch (node_is_pipe_read) and
 * every File write (node_is_pipe_write; a returned or reassigned one is bound
 * first, a LET's and a bare statement's stays). The
 * plan stamps one only in THE NESTED READ SHAPE (file_park_plan.c's
 * nested_read_shape), a strict subset of what this pass orders without a
 * refusal: a read left unhoisted would decline the task. A new refusal here
 * must narrow that shape too. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>  /* snprintf */
#include <stdlib.h> /* calloc, free, malloc, realloc */
#include <string.h> /* memcmp */

#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* Deeper than this a statement stays unrewritten: the walk below recurses. */
#define PH_MAX_EXPR_DEPTH 256

typedef struct {
    cg_t *cg;
    uint16_t mod;
    velo_ast_node_t *program; /* owns the minted names */
    bool dry;                 /* ph_expr decides, and changes nothing */
    bool refused;             /* the dry run met a shape it cannot order */
    bool changed;
    bool await_all; /* the head is a `return` value: every await is a unit */
    bool sync;      /* a task that does not park: no park or await unit */
    bool none_root; /* a None-typed call at the head's root is a unit too */
    const velo_ast_node_t *task; /* the task being rewritten */
    velo_ast_list_t erased; /* minted IDENTs naming this task's erased locals */
    velo_ast_node_t **head; /* the statement head's slot */
    const velo_ast_node_t *comp_root; /* a bulk call's comprehension source */
    bool comp_head_lowers; /* the head is a root a comprehension lowers at */
    bool parks_only;     /* ph_has_park asks about parks, not comprehensions */
    bool tryprop_lowers; /* the statement's nested `!` lowers where it is */
    bool tryprop_root_unit;      /* a `!` at the head's root is a unit too */
    unsigned seq;                /* the temps' numbering */
    velo_ast_list_t pending;     /* the head's temps, in evaluation order */
    const velo_ast_node_t *stmt; /* the statement being rewritten */
} ph_t;

static void
ph_oom(ph_t *h)
{
    cg_fail(h->cg, h->program, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
}

static velo_ast_node_t *
ph_new(ph_t *h, velo_ast_kind_t kind, const velo_ast_node_t *at)
{
    velo_ast_node_t *n = calloc(1, sizeof *n);
    if (n == NULL) {
        ph_oom(h);
        return NULL;
    }
    n->kind = kind;
    n->line = at->line;
    n->col = at->col;
    n->mod_id = at->mod_id;
    n->expanded_from = at->expanded_from;
    n->aux = -1;
    return n;
}

static void
ph_append(ph_t *h, velo_ast_list_t *list, velo_ast_node_t *n)
{
    if (list->count == list->cap) {
        size_t cap = list->cap == 0 ? 4 : list->cap * 2;
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)list->items, cap * sizeof(velo_ast_node_t *));
        if (grown == NULL) {
            ph_oom(h);
            return;
        }
        list->items = grown;
        list->cap = cap;
    }
    list->items[list->count++] = n;
}

/* Is @p n a call that lowers only at a statement's root: a task with no plain
 * symbol, or a parking builtin? A generator call is not: it parks nothing where
 * it is called, and binding it is the VM's lazy object either way. */
static bool
ph_is_park_call(const ph_t *h, const velo_ast_node_t *n)
{
    if (h->sync) {
        return false;
    }
    if (node_is_chan_recv(n) || node_is_socket_park(n) ||
        node_is_served_op(n) || node_is_file_read_site(h->cg, n) ||
        node_is_pipe_read(h->cg, n) || node_is_pipe_write(h->cg, n) ||
        tls_park_kind_of(h->cg, h->mod, n) != VELO_NAT_PARK_NONE) {
        return true;
    }
    if (!node_is_async_user_call(h->cg, h->mod, n)) {
        return false;
    }
    const velo_ast_node_t *d = callee_async_target_decl(h->cg, h->mod, n);
    return d == NULL || !d->is_generator;
}

/* Is @p n a call through a function value that can wait? It lowers only
 * bound to a name (`t = f(x)`: its in-place arm writes the binding), so at
 * any other root it is a unit too. */
static bool
ph_is_fnval_park(const ph_t *h, const velo_ast_node_t *n)
{
    return !h->sync && n != NULL && node_is_fnval_async_call(h->cg, n);
}

/* Is @p n an `await` that lowers only bound to a name (the file doc)? */
static bool
ph_is_await_unit(const ph_t *h, const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_AWAIT || h->sync) {
        return false;
    }
    return h->await_all || !ct_is_scalar(ctype_of(n));
}

/* Is @p n a comprehension that lowers only bound to a name? */
static bool
ph_is_comp_unit(const ph_t *h, const velo_ast_node_t *n)
{
    return cg_comp_of(n, NULL) != NULL && n != h->comp_root && !h->parks_only;
}

/* Is @p n a call of a task that returns None, read as a value? */
static bool
ph_is_none_call_unit(const ph_t *h, const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_CALL && !h->parks_only && call_is_user_task(n) &&
           expr_is_none_typed(n);
}

/* Is @p n a `!` over a call that does not park, in a statement whose nested
 * `!` does not lower where it stands (stmt_nested_tryprop names the shapes
 * that do: `f()! + 1`, a print's argument)? It lowers as the root of its own
 * binding, `t = f()!`; at the head's root it is that root's own (ph_expr). */
static bool
ph_is_tryprop_unit(const ph_t *h, const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_TRYPROP && !h->parks_only &&
           !h->tryprop_lowers && n->a != NULL && n->a->kind == VELO_AST_CALL &&
           !ph_is_park_call(h, n->a);
}

/* A hoisted value: a parking call, or its `!`, which stays with its call since
 * the `x = f()!` root is the shape that owns the error edge. */
static bool
ph_is_unit(const ph_t *h, const velo_ast_node_t *n)
{
    return ph_is_park_call(h, n) || ph_is_await_unit(h, n) ||
           ph_is_comp_unit(h, n) || ph_is_none_call_unit(h, n) ||
           ph_is_tryprop_unit(h, n) ||
           (n->kind == VELO_AST_TRYPROP && ph_is_park_call(h, n->a));
}

/* ph_append for a node this pass minted, which nothing else owns yet. */
static void
ph_adopt(ph_t *h, velo_ast_list_t *list, velo_ast_node_t *n)
{
    size_t before = list->count;
    ph_append(h, list, n);
    if (list->count == before) {
        velo_ast_free(n);
    }
}

static bool ph_has_park(const ph_t *h, const velo_ast_node_t *n);

static velo_ast_visit_t
ph_has_await_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* another frame */
    }
    return n->kind == VELO_AST_AWAIT ? VELO_AST_VISIT_STOP
                                     : VELO_AST_VISIT_DESCEND;
}

/* A ternary with an `await` in an arm. A scalar await keeps its expression
 * lowering elsewhere, but an arm runs conditionally, so it is a park there:
 * the ternary becomes an `if` whose arms bind it (ph_lazy_cond). */
static bool
ph_is_await_cond(const ph_t *h, const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_COND && !h->sync &&
           ((n->b != NULL && velo_ast_visit(n->b, ph_has_await_visit, NULL)) ||
            (n->c != NULL && velo_ast_visit(n->c, ph_has_await_visit, NULL)));
}

static velo_ast_visit_t
ph_has_park_visit(const velo_ast_node_t *n, void *ctx)
{
    const ph_t *h = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP; /* another frame */
    }
    if (n->kind == VELO_AST_SPAWN) {
        /* The spawned call itself never parks this frame; its arguments
         * are this frame's. */
        const velo_ast_node_t *call = n->a;
        if (call != NULL && ph_has_park(h, call->a)) {
            return VELO_AST_VISIT_STOP;
        }
        for (size_t i = 0; call != NULL && i < call->items.count; i++) {
            if (ph_has_park(h, call->items.items[i])) {
                return VELO_AST_VISIT_STOP;
            }
        }
        return VELO_AST_VISIT_SKIP;
    }
    return ph_is_park_call(h, n) || ph_is_await_unit(h, n) ||
                   ph_is_comp_unit(h, n) || ph_is_none_call_unit(h, n) ||
                   ph_is_tryprop_unit(h, n) || ph_is_await_cond(h, n)
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

static bool
ph_has_park(const ph_t *h, const velo_ast_node_t *n)
{
    return n != NULL && velo_ast_visit(n, ph_has_park_visit, (void *)h);
}

/* A number, or +, -, * and a sign over numbers. Spilling it would also fix a
 * type a sibling's signature still has to settle (`-1 + f()` with a float
 * parameter: the temp would be an int). */
static bool
ph_literal(const velo_ast_node_t *n)
{
    if (n->kind == VELO_AST_UNARY) {
        return ph_literal(n->a);
    }
    if (n->kind == VELO_AST_BINARY) {
        /* The other operators can fault, and a fault has a place in the order.
         */
        return (n->op == VELO_TOK_PLUS || n->op == VELO_TOK_MINUS ||
                n->op == VELO_TOK_STAR) &&
               ph_literal(n->a) && ph_literal(n->b);
    }
    return n->kind == VELO_AST_INT || n->kind == VELO_AST_FLOAT;
}

/* Evaluating @p n later, across a park, is indistinguishable from evaluating
 * it where it stands (the file doc's ORDER CONTRACT). */
static bool
ph_trivial(const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_DURATION:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
    case VELO_AST_LAMBDA:
        return true;
    case VELO_AST_LIST:
    case VELO_AST_DICT:
    case VELO_AST_SET:
        return n->items.count == 0;
    case VELO_AST_ATTR:
        return n->aux == VELO_AST_ATTR_ENUM_MEMBER ||
               n->aux == VELO_AST_ATTR_MODULE_MEMBER;
    case VELO_AST_UNARY:
    case VELO_AST_BINARY:
        return ph_literal(n);
    default:
        return false;
    }
}

/* Does call @p n have one type wherever it stands? A method or a task answers
 * from its own signature, a plain struct constructor from its name, and a
 * builtin that yields a scalar or a str from its name. Anything else may be
 * waiting for its position: `Box([])` of a generic struct, `Chan(3)`, `set()`.
 * A whitelist, so a shape nobody thought of declines. */
static bool
ph_call_types_itself(const velo_ast_node_t *n)
{
    if ((n->a->kind == VELO_AST_ATTR &&
         n->a->aux != VELO_AST_ATTR_MODULE_MEMBER) ||
        call_is(n, VELO_AST_CALL_USER_TASK)) {
        return true;
    }
    if (call_is(n, VELO_AST_CALL_STRUCT_CTOR)) {
        const velo_ast_node_t *d = nominal_decl(n->rtype);
        return d != NULL && !d->mono_clone && d->c == NULL;
    }
    cg_ctype_t ct = ctype_of(n);
    return ct_is_scalar(ct) || ct == CT_ENUM || ct == CT_STRING;
}

/* Is @p n's static type settled by the position it stands in? A temp's type
 * comes from its initialiser alone, so such an operand cannot be spilled:
 * `[mk()]` in a List[Shape] parameter would bind a List[Box]. */
static bool
ph_takes_expected_type(const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_SET:
    case VELO_AST_DICT:
    case VELO_AST_COND:
    case VELO_AST_COMPREHENSION:
        return true;
    case VELO_AST_CALL:
        return cg_comp_of(n, NULL) != NULL || !ph_call_types_itself(n);
    default:
        return false;
    }
}

static bool ph_comp_types_itself(const velo_ast_node_t *n);

/* Does element @p e, typed @p want inside a comprehension, have that type by
 * itself? A ternary does when both arms do, a comprehension when its parts
 * do. */
static bool
ph_elem_types_itself(const velo_ast_node_t *e, const velo_lang_type_t *want)
{
    if (e == NULL || want == NULL || e->rtype == NULL ||
        e->kind == VELO_AST_NONE || !velo_lang_type_eq(e->rtype, want)) {
        return false;
    }
    if (cg_comp_of(e, NULL) != NULL) {
        return ph_comp_types_itself(e);
    }
    switch (e->kind) {
    case VELO_AST_COND:
        return ph_elem_types_itself(e->b, want) &&
               ph_elem_types_itself(e->c, want);
    default:
        return !ph_takes_expected_type(e);
    }
}

/* Is comprehension @p n's type the one its own parts give it, so a temp it
 * initialises is typed as the position read it? One whose element took its
 * type from the position (a `None`, an empty literal) is not. A multi-`for`
 * one's elements are its innermost level's. */
static bool
ph_comp_types_itself(const velo_ast_node_t *n)
{
    const velo_lang_type_t *t = n->rtype;
    size_t flat = 0;
    const velo_ast_node_t *lvl = cg_comp_of(n, &flat);
    if (t == NULL || lvl == NULL) {
        return false;
    }
    if (flat > 0) {
        while (flat-- > 0) {
            lvl = lvl->a;
        }
        return t->kind == VELO_LT_LIST && ph_elem_types_itself(lvl->a, t->elem);
    }
    switch (n->aux) {
    case VELO_AST_COMP_LIST:
        return t->kind == VELO_LT_LIST && ph_elem_types_itself(n->a, t->elem);
    case VELO_AST_COMP_SET:
        return t->kind == VELO_LT_SET && ph_elem_types_itself(n->a, t->elem);
    case VELO_AST_COMP_DICT:
        return t->kind == VELO_LT_DICT && ph_elem_types_itself(n->a, t->key) &&
               ph_elem_types_itself(n->b, t->elem);
    default:
        return false;
    }
}

/* Does a conditionally-evaluated part of @p n park? */
static bool
ph_cond_part_parks(ph_t *h, const velo_ast_node_t *n)
{
    const velo_ast_node_t *comp = cg_comp_of(n, NULL);
    n = comp != NULL ? comp : n; /* a multi-`for` one's outer level */
    switch (n->kind) {
    case VELO_AST_CHAIN:
        for (size_t i = 2; i < n->items.count; i++) {
            if (ph_has_park(h, n->items.items[i])) {
                return true;
            }
        }
        return false;
    case VELO_AST_COMPREHENSION: {
        /* A comprehension in its element lowers inside it: only a park
         * there has nowhere to go. */
        bool parks_only = h->parks_only;
        h->parks_only = true;
        bool parks = ph_has_park(h, n->a) || ph_has_park(h, n->b);
        for (size_t i = 0; !parks && i < n->items.count; i++) {
            parks = ph_has_park(h, n->items.items[i]);
        }
        h->parks_only = parks_only;
        return parks;
    }
    default:
        return false;
    }
}

/* Append a CALL's operands to @p slots in the VM's order. A constructor's
 * TYPE callee (`shared List[int](..)`, `Box[int](..)`) evaluates nothing, as
 * a name does. Keyword arguments run in SOURCE order, as positional ones do,
 * whatever parameter each fills. False for a shape whose order this pass does
 * not know: a callee that is itself a value. */
static bool
ph_call_operands(velo_ast_node_t *call, velo_ast_node_t ***slots, size_t *k)
{
    velo_ast_node_t *callee = call->a;
    if (callee == NULL || velo_ast_call_is_field_value(call)) {
        return false;
    }
    if (callee->kind == VELO_AST_ATTR) {
        if (callee->aux != VELO_AST_ATTR_MODULE_MEMBER) {
            slots[(*k)++] = &callee->a; /* the receiver comes first */
        }
    } else if (callee->kind != VELO_AST_IDENT &&
               callee->kind != VELO_AST_TYPE) {
        return false;
    }
    for (size_t i = 0; i < call->items.count; i++) {
        velo_ast_node_t *arg = call->items.items[i];
        slots[(*k)++] =
            arg->kind == VELO_AST_KWARG ? &arg->a : &call->items.items[i];
    }
    return true;
}

/* @p n's unconditionally-evaluated operands, in the VM's order, as slots.
 * @p slots holds their count + 4. False for a kind this pass cannot order.
 */
static bool
ph_operands(velo_ast_node_t *n, velo_ast_node_t ***slots, size_t *k)
{
    *k = 0;
    if (n->kind == VELO_AST_CALL && cg_comp_of(n, NULL) != NULL) {
        /* A multi-`for` comprehension evaluates its outer level's iterable
         * first, as a plain one does. */
        n = (velo_ast_node_t *)cg_comp_of(n, NULL);
    }
    switch (n->kind) {
    case VELO_AST_BINARY:
        if (n->op == VELO_TOK_KW_IN) {
            slots[(*k)++] = &n->b; /* the container first */
            slots[(*k)++] = &n->a;
        } else {
            slots[(*k)++] = &n->a;
            if (n->op != VELO_TOK_KW_AND && n->op != VELO_TOK_KW_OR) {
                slots[(*k)++] = &n->b;
            }
        }
        return true;
    case VELO_AST_UNARY:
    case VELO_AST_TRYPROP:
    case VELO_AST_AWAIT:
    case VELO_AST_COND:
        slots[(*k)++] = &n->a;
        return true;
    case VELO_AST_ATTR:
        if (!ph_trivial(n)) {
            slots[(*k)++] = &n->a;
        }
        return true;
    case VELO_AST_INDEX:
    case VELO_AST_SLICE:
        slots[(*k)++] = &n->a;
        if (n->b != NULL) {
            slots[(*k)++] = &n->b;
        }
        if (n->kind == VELO_AST_SLICE && n->c != NULL) {
            slots[(*k)++] = &n->c;
        }
        for (size_t i = 0; i < n->items.count; i++) {
            slots[(*k)++] = &n->items.items[i];
        }
        return true;
    case VELO_AST_CHAIN:
        slots[(*k)++] = &n->items.items[0];
        slots[(*k)++] = &n->items.items[1];
        return true;
    case VELO_AST_LIST:
    case VELO_AST_TUPLE:
    case VELO_AST_SET:
    case VELO_AST_DICT:
        for (size_t i = 0; i < n->items.count; i++) {
            slots[(*k)++] = &n->items.items[i];
        }
        return true;
    case VELO_AST_COMPREHENSION:
        slots[(*k)++] = &n->c;
        return true;
    case VELO_AST_CALL:
        return ph_call_operands(n, slots, k);
    case VELO_AST_SPAWN:
        return n->b == NULL && n->a != NULL && n->a->kind == VELO_AST_CALL &&
               ph_call_operands(n->a, slots, k);
    default:
        return false;
    }
}

/* Replace *@p slot with a fresh temp, bound to what it held by a LET queued
 * on the statement's head, annotated @p type (taken; NULL: none). `mut`, so a
 * receiver spilled here takes the same mutating methods the expression it came
 * from did. */
static void
ph_bind_typed_temp(ph_t *h, velo_ast_node_t **slot, velo_ast_node_t *type)
{
    velo_ast_node_t *e = *slot;
    const velo_ast_node_t *call = e->kind == VELO_AST_TRYPROP ? e->a : e;
    if (call->kind == VELO_AST_CALL && expr_is_none_typed(e)) {
        /* No slot holds a None: the call runs as a statement. */
        velo_ast_free(type);
        velo_ast_node_t *run = ph_new(h, VELO_AST_EXPR_STMT, h->stmt);
        velo_ast_node_t *none = ph_new(h, VELO_AST_NONE, e);
        if (run == NULL || none == NULL) {
            free(run);
            free(none);
            return;
        }
        run->a = e;
        *slot = none;
        ph_adopt(h, &h->pending, run);
        h->changed = true;
        return;
    }
    char name[48];
    int nl = snprintf(name, sizeof name,
                      "hoist" VELO_MANGLE_JOINT_INTERNAL "%u", h->seq++);
    const char *text = velo_ast_own_text(h->program, name, (size_t)nl);
    /* At the statement: a fault in a park is reported there, as on the VM. */
    velo_ast_node_t *let = ph_new(h, VELO_AST_LET, h->stmt);
    velo_ast_node_t *use = ph_new(h, VELO_AST_IDENT, e);
    if (text == NULL || let == NULL || use == NULL) {
        free(let);
        free(use);
        velo_ast_free(type);
        ph_oom(h);
        return;
    }
    let->text = text;
    let->text_len = (uint32_t)nl;
    let->a = type;
    let->b = e;
    let->flag = true;
    use->text = text;
    use->text_len = (uint32_t)nl;
    *slot = use;
    ph_adopt(h, &h->pending, let);
    h->changed = true;
}

/* ph_bind_typed_temp with no annotation: the temp's initialiser types it. */
static void
ph_bind_temp(ph_t *h, velo_ast_node_t **slot)
{
    ph_bind_typed_temp(h, slot, NULL);
}

/* A TYPE annotation spelling @p t, or NULL where this pass cannot spell it: a
 * builtin scalar, str, a List / Set / Dict / Chan / Tuple of spellable types,
 * and a non-generic struct, sum or enum declared in the module being
 * rewritten (its name resolves there). A refinement, an optional, a function
 * type and a generic instance are not spelled: the statement keeps its
 * decline. */
static velo_ast_node_t *
ph_type_node(ph_t *h, const velo_lang_type_t *t, const velo_ast_node_t *at)
{
    if (t == NULL || t->refine != NULL || t->nullable) {
        return NULL;
    }
    const char *name = NULL;
    size_t len = 0;
    const velo_lang_type_t *one[2] = {NULL, NULL};
    const velo_lang_type_t *const *args = one;
    size_t nargs = 0;
    switch (t->kind) {
    case VELO_LT_INT:
        name = "int";
        break;
    case VELO_LT_FLOAT:
        name = "float";
        break;
    case VELO_LT_BOOL:
        name = "bool";
        break;
    case VELO_LT_STRING:
        name = "str";
        break;
    case VELO_LT_CHAR:
        name = "char";
        break;
    case VELO_LT_LIST:
        name = "List";
        one[0] = t->elem;
        nargs = 1;
        break;
    case VELO_LT_SET:
        name = "Set";
        one[0] = t->elem;
        nargs = 1;
        break;
    case VELO_LT_CHAN:
        name = "Chan";
        one[0] = t->elem;
        nargs = 1;
        break;
    case VELO_LT_DICT:
        name = "Dict";
        one[0] = t->key;
        one[1] = t->elem;
        nargs = 2;
        break;
    case VELO_LT_TUPLE:
        name = "Tuple";
        args = t->elems;
        nargs = t->nelems;
        if (nargs == 0) {
            return NULL;
        }
        break;
    case VELO_LT_STRUCT:
    case VELO_LT_SUM:
    case VELO_LT_ENUM: {
        const velo_ast_node_t *d = t->sdecl;
        if (d == NULL || d->mono_clone || d->mod_id != h->mod ||
            (d->kind == VELO_AST_STRUCT_DECL && d->c != NULL)) {
            return NULL;
        }
        name = d->text;
        len = d->text_len;
        break;
    }
    default:
        return NULL;
    }
    if (len == 0) {
        len = strlen(name);
    }
    velo_ast_node_t *n = ph_new(h, VELO_AST_TYPE, at);
    if (n == NULL) {
        return NULL;
    }
    n->text = name;
    n->text_len = (uint32_t)len;
    for (size_t i = 0; i < nargs; i++) {
        velo_ast_node_t *a = ph_type_node(h, args[i], at);
        if (a == NULL) {
            velo_ast_free(n);
            return NULL;
        }
        ph_adopt(h, &n->items, a);
    }
    return n;
}

/* Can ph_type_node spell @p n's checked type? */
static bool
ph_type_spellable(ph_t *h, const velo_ast_node_t *n)
{
    velo_ast_node_t *t = ph_type_node(h, n->rtype, n);
    bool ok = t != NULL;
    velo_ast_free(t);
    return ok;
}

static void ph_expr(ph_t *h, velo_ast_node_t **slot, bool keep);

/* The comprehension loop variable's renaming: every read of @c from in an
 * element, value or filter reads @c to. A lambda or a nested comprehension
 * that could rebind the name is a clash (refused, dry). */
typedef struct {
    const char *from;
    uint32_t from_len;
    const char *to;
    uint32_t to_len;
    bool clash;
} ph_rename_t;

static velo_ast_visit_t
ph_rename_visit(const velo_ast_node_t *n, void *ctx)
{
    ph_rename_t *r = ctx;
    bool same = n->text != NULL && n->text_len == r->from_len &&
                memcmp(n->text, r->from, r->from_len) == 0;
    if (n->kind == VELO_AST_LAMBDA ||
        (n->kind == VELO_AST_COMPREHENSION && same)) {
        r->clash = true;
        return VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_IDENT && same && r->to != NULL) {
        velo_ast_node_t *w = (velo_ast_node_t *)n; /* the pass owns the tree */
        w->text = r->to;
        w->text_len = r->to_len;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Rename (or, @p r->to NULL, only test) the comprehension @p n's parts. */
static bool
ph_comp_rename(velo_ast_node_t *n, ph_rename_t *r)
{
    velo_ast_node_t *parts[2] = {n->a, n->b};
    for (size_t i = 0; i < 2 && !r->clash; i++) {
        if (parts[i] != NULL) {
            (void)velo_ast_visit(parts[i], ph_rename_visit, r);
        }
    }
    for (size_t i = 0; i < n->items.count && !r->clash; i++) {
        (void)velo_ast_visit(n->items.items[i], ph_rename_visit, r);
    }
    return !r->clash;
}

/* A one-level comprehension whose element, value or filter parks. */
static bool
ph_is_lazy_comp(ph_t *h, const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_COMPREHENSION) {
        return false;
    }
    bool parks_only = h->parks_only;
    h->parks_only = true;
    bool parks = ph_has_park(h, n->a) || ph_has_park(h, n->b);
    for (size_t i = 0; !parks && i < n->items.count; i++) {
        parks = ph_has_park(h, n->items.items[i]);
    }
    h->parks_only = parks_only;
    return parks;
}

/* Walk a statement this pass minted: its head's temps land in @p out ahead of
 * it, as a written statement's do; @p st joins @p out after them. */
static void
ph_minted_stmt(ph_t *h, velo_ast_node_t *st, velo_ast_node_t **slot,
               velo_ast_list_t *out)
{
    velo_ast_list_t outer = h->pending;
    velo_ast_node_t **head = h->head;
    bool tryprop_lowers = h->tryprop_lowers;
    bool tryprop_root_unit = h->tryprop_root_unit;
    bool comp_head_lowers = h->comp_head_lowers;
    h->pending = (velo_ast_list_t){0};
    h->head = slot;
    h->tryprop_lowers = false; /* a nested `!` is bound at its own root */
    /* An `if` owns no error edge: a `!` at its head's root is bound too. */
    h->tryprop_root_unit = st->kind == VELO_AST_IF;
    h->comp_head_lowers = false;
    ph_expr(h, slot, /*keep=*/false);
    for (size_t i = 0; i < h->pending.count; i++) {
        ph_append(h, out, h->pending.items[i]);
    }
    free((void *)h->pending.items);
    h->pending = outer;
    h->head = head;
    h->tryprop_lowers = tryprop_lowers;
    h->tryprop_root_unit = tryprop_root_unit;
    h->comp_head_lowers = comp_head_lowers;
    ph_adopt(h, out, st);
}

/* Mint a fresh internal name (the temps' spelling). */
static const char *
ph_mint_name(ph_t *h, uint32_t *len)
{
    char name[48];
    int nl = snprintf(name, sizeof name,
                      "hoist" VELO_MANGLE_JOINT_INTERNAL "%u", h->seq++);
    *len = (uint32_t)nl;
    const char *text = velo_ast_own_text(h->program, name, (size_t)nl);
    if (text == NULL) {
        ph_oom(h);
    }
    return text;
}

/* The store of one comprehension element into temp @p t, walked into @p out:
 * `t.append(e)`, `t.add(e)`, or `k = key` then `t[k] = value` (the VM runs a
 * dict's key before its value; a store runs its value first). Takes the
 * parts out of @p n. */
static void
ph_comp_store(ph_t *h, velo_ast_node_t *n, const char *t, uint32_t tl,
              velo_ast_list_t *out)
{
    velo_ast_node_t *tref = ph_new(h, VELO_AST_IDENT, n);
    if (tref == NULL) {
        return;
    }
    tref->text = t;
    tref->text_len = tl;
    if (n->aux == VELO_AST_COMP_DICT) {
        uint32_t kl = 0;
        const char *k = ph_mint_name(h, &kl);
        velo_ast_node_t *let = ph_new(h, VELO_AST_LET, h->stmt);
        velo_ast_node_t *store = ph_new(h, VELO_AST_ASSIGN, n);
        velo_ast_node_t *ix = ph_new(h, VELO_AST_INDEX, n);
        velo_ast_node_t *kref = ph_new(h, VELO_AST_IDENT, n);
        if (k == NULL || let == NULL || store == NULL || ix == NULL ||
            kref == NULL) {
            free(tref);
            free(let);
            free(store);
            free(ix);
            free(kref);
            ph_oom(h);
            return;
        }
        let->text = k;
        let->text_len = kl;
        let->a = n->rtype != NULL ? ph_type_node(h, n->rtype->key, n) : NULL;
        let->b = n->a;
        n->a = NULL;
        kref->text = k;
        kref->text_len = kl;
        ix->a = tref;
        ix->b = kref;
        store->op = VELO_TOK_ASSIGN;
        store->a = ix;
        store->b = n->b;
        n->b = NULL;
        ph_minted_stmt(h, let, &let->b, out);
        ph_minted_stmt(h, store, &store->b, out);
        return;
    }
    bool set = n->aux == VELO_AST_COMP_SET;
    velo_ast_node_t *run = ph_new(h, VELO_AST_EXPR_STMT, h->stmt);
    velo_ast_node_t *call = ph_new(h, VELO_AST_CALL, n);
    velo_ast_node_t *meth = ph_new(h, VELO_AST_ATTR, n);
    if (run == NULL || call == NULL || meth == NULL) {
        free(tref);
        free(run);
        free(call);
        free(meth);
        ph_oom(h);
        return;
    }
    meth->text = set ? "add" : "append";
    meth->text_len = set ? 3 : 6;
    meth->a = tref;
    call->a = meth;
    ph_adopt(h, &call->items, n->a);
    n->a = NULL;
    run->a = call;
    ph_minted_stmt(h, run, &run->a, out);
}

/* `[e for x in it if c]` whose element, value or filter parks: each pass of
 * the VM's loop runs the filter, then the element (a dict's key, then its
 * value), so the comprehension becomes that loop over a temp ANNOTATED with
 * the comprehension's type (an empty literal types nothing by itself):
 *     t: List[E] = []
 *     for x' in it:
 *         if c:
 *             t.append(e)
 * and the expression reads t. The loop variable is renamed (it is the
 * comprehension's own, never the task's). A tuple target, a lambda in a part
 * or a type this pass cannot spell (ph_type_node) refuses. */
static void
ph_lazy_comp(ph_t *h, velo_ast_node_t **slot)
{
    velo_ast_node_t *n = *slot;
    ph_rename_t test = {n->text, n->text_len, NULL, 0, false};
    velo_ast_node_t *ty = ph_type_node(h, n->rtype, n);
    if (n->ival != 0 || n->c == NULL || n->items.count > 1 || ty == NULL ||
        !ph_comp_rename(n, &test)) {
        velo_ast_free(ty);
        h->refused = true;
        return;
    }
    ph_expr(h, &n->c, /*keep=*/false); /* the iterable runs first, once */
    if (h->dry) {
        velo_ast_free(ty);
        velo_ast_list_t outer = h->pending;
        h->pending = (velo_ast_list_t){0};
        velo_ast_node_t **parts[3] = {
            n->items.count > 0 ? &n->items.items[0] : NULL, &n->a, &n->b};
        for (size_t i = 0; i < 3 && !h->refused; i++) {
            if (parts[i] != NULL) {
                ph_expr(h, parts[i], /*keep=*/false);
            }
        }
        free((void *)h->pending.items);
        h->pending = outer;
        return;
    }
    if (h->refused || h->cg->failed) {
        velo_ast_free(ty);
        return;
    }
    uint32_t tl = 0;
    uint32_t vl = 0;
    const char *t = ph_mint_name(h, &tl);
    const char *var = t != NULL ? ph_mint_name(h, &vl) : NULL;
    bool set = n->aux == VELO_AST_COMP_SET;
    bool dict = n->aux == VELO_AST_COMP_DICT;
    velo_ast_node_t *let = ph_new(h, VELO_AST_LET, h->stmt);
    velo_ast_node_t *empty = ph_new(h,
                                    set    ? VELO_AST_CALL
                                    : dict ? VELO_AST_DICT
                                           : VELO_AST_LIST,
                                    n);
    velo_ast_node_t *setname = set ? ph_new(h, VELO_AST_IDENT, n) : NULL;
    velo_ast_node_t *loop = ph_new(h, VELO_AST_FOR, n);
    velo_ast_node_t *body = ph_new(h, VELO_AST_BLOCK, n);
    velo_ast_node_t *use = ph_new(h, VELO_AST_IDENT, n);
    if (var == NULL || let == NULL || empty == NULL ||
        (set && setname == NULL) || loop == NULL || body == NULL ||
        use == NULL) {
        velo_ast_free(ty);
        free(let);
        free(empty);
        free(setname);
        free(loop);
        free(body);
        free(use);
        ph_oom(h);
        return;
    }
    if (set) {
        setname->text = "set";
        setname->text_len = 3;
        empty->a = setname;
    }
    let->text = t;
    let->text_len = tl;
    let->a = ty;
    let->b = empty;
    let->flag = true;
    ph_adopt(h, &h->pending, let);
    ph_rename_t r = {n->text, n->text_len, var, vl, false};
    (void)ph_comp_rename(n, &r);
    /* The pass's per-element statements. */
    velo_ast_list_t *out = &body->items;
    velo_ast_node_t *filter_if = NULL;
    if (n->items.count > 0) {
        filter_if = ph_new(h, VELO_AST_IF, n);
        velo_ast_node_t *then = ph_new(h, VELO_AST_BLOCK, n);
        if (filter_if == NULL || then == NULL) {
            free(filter_if);
            free(then);
            velo_ast_free(loop);
            velo_ast_free(body);
            free(use);
            ph_oom(h);
            return;
        }
        filter_if->a = n->items.items[0];
        n->items.items[0] = NULL;
        n->items.count = 0;
        filter_if->b = then;
        ph_minted_stmt(h, filter_if, &filter_if->a, out);
        out = &then->items;
    }
    ph_comp_store(h, n, t, tl, out);
    loop->text = var;
    loop->text_len = vl;
    loop->b = n->c;
    loop->c = body;
    n->c = NULL;
    ph_adopt(h, &h->pending, loop);
    use->text = t;
    use->text_len = tl;
    if (h->comp_root == n) {
        h->comp_root = NULL;
    }
    velo_ast_free(n);
    *slot = use;
    h->changed = true;
}

/* A channel park (a recv, an ask, a send under the chan-cap latch) re-reads
 * its channel operand at each of its states, so the gates admit only a
 * re-readable one (chan_park_operand_ok). Any other channel expression (a
 * container read `recv(xs[i])`, `send(d[k], v)`, or a call) is evaluated
 * once into a temp ahead of the park: it is the operand the VM evaluates
 * first, and a fault in it (an index out of range, a missing key) is raised
 * by that binding before any channel call. */
static void
ph_chan_operand(ph_t *h, velo_ast_node_t *call)
{
    if (call->items.count == 0) {
        return;
    }
    velo_ast_node_t **op = &call->items.items[0];
    if (ctype_of(*op) == CT_CHAN && !ph_trivial(*op) &&
        !chan_park_operand_ok(*op)) {
        ph_bind_temp(h, op);
    }
}

/* An `and`/`or` whose right side parks. */
static bool
ph_is_lazy_logical(const ph_t *h, const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_BINARY &&
           (n->op == VELO_TOK_KW_AND || n->op == VELO_TOK_KW_OR) &&
           ph_has_park(h, n->b);
}

/* `a and <parks>` keeps its short circuit as a statement, since the right side
 * cannot leave its condition any other way:
 *     t = False      (True for `or`)
 *     if a:          (`if not a:` for `or`)
 *         t = <parks>
 * and the expression reads t. `a` stays the `if`'s own condition so what it
 * narrows still reaches the right side. */
static void
ph_lazy_logical(ph_t *h, velo_ast_node_t **slot)
{
    velo_ast_node_t *n = *slot;
    ph_expr(h, &n->a, /*keep=*/false);
    /* The right side's temps belong to the `if`'s block. */
    velo_ast_list_t outer = h->pending;
    h->pending = (velo_ast_list_t){0};
    ph_expr(h, &n->b, /*keep=*/true);
    velo_ast_list_t inner = h->pending;
    h->pending = outer;
    if (h->dry || h->refused || h->cg->failed) {
        free((void *)inner.items);
        return;
    }
    bool is_and = n->op == VELO_TOK_KW_AND;
    velo_ast_node_t *test = ph_new(h, VELO_AST_IF, n);
    velo_ast_node_t *then = ph_new(h, VELO_AST_BLOCK, n);
    velo_ast_node_t *store = ph_new(h, VELO_AST_ASSIGN, n);
    velo_ast_node_t *target = ph_new(h, VELO_AST_IDENT, n);
    velo_ast_node_t *use = ph_new(h, VELO_AST_IDENT, n);
    velo_ast_node_t *neg = ph_new(h, VELO_AST_UNARY, n);
    velo_ast_node_t *seed = ph_new(h, VELO_AST_BOOL, n);
    if (test == NULL || then == NULL || store == NULL || target == NULL ||
        use == NULL || neg == NULL || seed == NULL) {
        free(test);
        free(then);
        free(store);
        free(target);
        free(use);
        free(neg);
        free(seed);
        free((void *)inner.items);
        return;
    }
    seed->flag = !is_and;
    ph_bind_temp(h, &seed); /* seed: now the temp's IDENT */
    target->text = use->text = seed->text;
    target->text_len = use->text_len = seed->text_len;
    free(seed);
    store->a = target;
    store->b = n->b;
    store->op = VELO_TOK_ASSIGN;
    then->items = inner;
    ph_adopt(h, &then->items, store);
    neg->op = VELO_TOK_KW_NOT;
    neg->a = n->a;
    test->a = is_and ? n->a : neg;
    test->b = then;
    if (is_and) {
        free(neg);
    }
    ph_adopt(h, &h->pending, test);
    n->a = NULL;
    n->b = NULL;
    velo_ast_free(n);
    *slot = use;
}

/* A comparison chain whose third or later operand parks (a range tail, whose
 * links are not comparisons of its operands, is not one). */
static bool
ph_is_lazy_chain(const ph_t *h, const velo_ast_node_t *n)
{
    if (n->kind != VELO_AST_CHAIN || n->op == VELO_TOK_KW_IN) {
        return false;
    }
    for (size_t i = 2; i <= (size_t)n->aux && i < n->items.count; i++) {
        if (ph_has_park(h, n->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* Comparison @p code of a chain over @p a and @p b, as the parser spells a
 * lone one (`not in` is `not (a in b)`). Takes both; NULL on OOM. */
static velo_ast_node_t *
ph_chain_cmp(ph_t *h, velo_ast_chain_op_t code, const velo_ast_node_t *at,
             velo_ast_node_t *a, velo_ast_node_t *b)
{
    static const velo_token_kind_t k_tok[] = {
        [VELO_AST_CHAIN_OP_LT] = VELO_TOK_LT,
        [VELO_AST_CHAIN_OP_LE] = VELO_TOK_LE,
        [VELO_AST_CHAIN_OP_GT] = VELO_TOK_GT,
        [VELO_AST_CHAIN_OP_GE] = VELO_TOK_GE,
        [VELO_AST_CHAIN_OP_EQ] = VELO_TOK_EQ,
        [VELO_AST_CHAIN_OP_NE] = VELO_TOK_NE,
        [VELO_AST_CHAIN_OP_IN] = VELO_TOK_KW_IN,
        [VELO_AST_CHAIN_OP_NOT_IN] = VELO_TOK_KW_IN,
    };
    velo_ast_node_t *bin = ph_new(h, VELO_AST_BINARY, at);
    velo_ast_node_t *neg =
        code == VELO_AST_CHAIN_OP_NOT_IN ? ph_new(h, VELO_AST_UNARY, at) : NULL;
    if (bin == NULL || (code == VELO_AST_CHAIN_OP_NOT_IN && neg == NULL)) {
        free(bin);
        free(neg);
        velo_ast_free(a);
        velo_ast_free(b);
        return NULL;
    }
    bin->op = k_tok[code];
    bin->a = a;
    bin->b = b;
    if (neg == NULL) {
        return bin;
    }
    neg->op = VELO_TOK_KW_NOT;
    neg->a = bin;
    return neg;
}

static bool ph_is_lazy_cond(const ph_t *h, const velo_ast_node_t *n);

/* `o0 c0 o1 c1 o2 ...` whose operand two or later parks: the VM evaluates o0
 * and o1, then each later operand only while every comparison before it held.
 * o0 and o1 are spilled in order (unless trivial), and the chain becomes
 *     (t0 c0 t1) and (t1 c1 o2 ...)
 * whose right side ph_lazy_logical moves into an `if`; a tail that still
 * parks past its own second operand splits again there. */
static void
ph_lazy_chain(ph_t *h, velo_ast_node_t **slot)
{
    velo_ast_node_t *n = *slot;
    size_t ncmp = (size_t)n->aux;
    for (size_t i = 0; i < 2 && !h->refused; i++) {
        velo_ast_node_t **op = &n->items.items[i];
        ph_expr(h, op, /*keep=*/false);
        if (h->refused || *op == NULL || ph_trivial(*op)) {
            continue;
        }
        if (h->dry) {
            h->refused = !ph_is_comp_unit(h, *op) &&
                         ph_takes_expected_type(*op) &&
                         !ph_is_lazy_cond(h, *op);
        } else {
            ph_bind_temp(h, op);
        }
    }
    if (h->dry) {
        /* What the splits below would spill, and what the `if` bodies hold. */
        velo_ast_list_t outer = h->pending;
        h->pending = (velo_ast_list_t){0};
        for (size_t i = 2; i <= ncmp && !h->refused; i++) {
            velo_ast_node_t **op = &n->items.items[i];
            h->refused = i < ncmp && *op != NULL && !ph_trivial(*op) &&
                         ph_takes_expected_type(*op);
            ph_expr(h, op, /*keep=*/false);
        }
        free((void *)h->pending.items);
        h->pending = outer;
        return;
    }
    if (h->refused || h->cg->failed) {
        return;
    }
    velo_ast_node_t *mid = velo_ast_clone(n->items.items[1]);
    velo_ast_node_t *rest = NULL;
    if (mid != NULL && ncmp == 2) {
        rest =
            ph_chain_cmp(h, velo_ast_chain_op(n, 1), n, mid, n->items.items[2]);
        n->items.items[2] = NULL; /* taken, or freed on failure */
    } else if (mid != NULL) {
        rest = ph_new(h, VELO_AST_CHAIN, n);
        if (rest == NULL) {
            velo_ast_free(mid);
        } else {
            rest->aux = (int32_t)(ncmp - 1);
            rest->ival = (int64_t)((uint64_t)n->ival >> 3);
            ph_adopt(h, &rest->items, mid);
            for (size_t i = 2; i <= ncmp && !h->cg->failed; i++) {
                ph_append(h, &rest->items, n->items.items[i]);
                n->items.items[i] = h->cg->failed ? n->items.items[i] : NULL;
            }
        }
    }
    if (rest == NULL || h->cg->failed) {
        velo_ast_free(rest);
        ph_oom(h);
        return;
    }
    velo_ast_node_t *head = ph_chain_cmp(h, velo_ast_chain_op(n, 0), n,
                                         n->items.items[0], n->items.items[1]);
    n->items.items[0] = n->items.items[1] = NULL; /* taken, or freed */
    velo_ast_node_t *both = head == NULL ? NULL : ph_new(h, VELO_AST_BINARY, n);
    if (both == NULL) {
        velo_ast_free(head);
        velo_ast_free(rest);
        ph_oom(h);
        return;
    }
    both->op = VELO_TOK_KW_AND;
    both->a = head;
    both->b = rest;
    velo_ast_free(n); /* its links; the operands moved out above */
    *slot = both;
    ph_lazy_logical(h, slot);
}

/* A ternary with a parking arm. */
static bool
ph_is_lazy_cond(const ph_t *h, const velo_ast_node_t *n)
{
    return n->kind == VELO_AST_COND &&
           (ph_has_park(h, n->b) || ph_has_park(h, n->c) ||
            ph_is_await_cond(h, n));
}

/* Can an arm's own value initialise the temp the ternary @p cond reads? Only
 * when the arm has the ternary's type by itself: `None if c else f()` has
 * none, and a temp is typed by its initialiser alone. */
static bool
ph_arm_types_cond(const velo_ast_node_t *arm, const velo_ast_node_t *cond)
{
    return (arm->kind == VELO_AST_COND || !ph_takes_expected_type(arm)) &&
           arm->rtype != NULL && cond->rtype != NULL &&
           velo_lang_type_eq(arm->rtype, cond->rtype);
}

/* One arm of a ternary: its temps, then the LET of the temp named @p name. */
static velo_ast_node_t *
ph_cond_arm(ph_t *h, velo_ast_node_t **arm, const char *name, uint32_t len)
{
    velo_ast_list_t outer = h->pending;
    h->pending = (velo_ast_list_t){0};
    /* An arm's await, scalar or not, is a unit (ph_is_await_cond). */
    bool await_all = h->await_all;
    h->await_all = true;
    ph_expr(h, arm, /*keep=*/true);
    h->await_all = await_all;
    velo_ast_list_t inner = h->pending;
    h->pending = outer;
    if (h->dry || h->refused || h->cg->failed || *arm == NULL) {
        free((void *)inner.items);
        return NULL;
    }
    velo_ast_node_t *block = ph_new(h, VELO_AST_BLOCK, *arm);
    velo_ast_node_t *let = ph_new(h, VELO_AST_LET, h->stmt);
    if (block == NULL || let == NULL) {
        free(block);
        free(let);
        free((void *)inner.items);
        return NULL;
    }
    let->text = name;
    let->text_len = len;
    let->b = *arm;
    let->flag = true;
    *arm = NULL;
    block->items = inner;
    ph_adopt(h, &block->items, let);
    return block;
}

/* `a if c else b` with a parking arm:
 *     if c:
 *         t = a
 *     else:
 *         t = b
 * and the expression reads t. The arms bind one temp, which an `if` whose
 * every arm binds a name leaves bound. */
static void
ph_lazy_cond(ph_t *h, velo_ast_node_t **slot)
{
    velo_ast_node_t *n = *slot;
    if (!ph_arm_types_cond(n->b, n) || !ph_arm_types_cond(n->c, n)) {
        h->refused = true;
        return;
    }
    ph_expr(h, &n->a, /*keep=*/false);
    if (h->dry) {
        (void)ph_cond_arm(h, &n->b, NULL, 0);
        (void)ph_cond_arm(h, &n->c, NULL, 0);
        return;
    }
    char name[48];
    int nl = snprintf(name, sizeof name,
                      "hoist" VELO_MANGLE_JOINT_INTERNAL "%u", h->seq++);
    const char *text = velo_ast_own_text(h->program, name, (size_t)nl);
    velo_ast_node_t *test = ph_new(h, VELO_AST_IF, n);
    velo_ast_node_t *use = ph_new(h, VELO_AST_IDENT, n);
    if (text == NULL || test == NULL || use == NULL) {
        free(test);
        free(use);
        ph_oom(h);
        return;
    }
    use->text = text;
    use->text_len = (uint32_t)nl;
    test->b = ph_cond_arm(h, &n->b, text, (uint32_t)nl);
    test->c = ph_cond_arm(h, &n->c, text, (uint32_t)nl);
    test->a = n->a;
    n->a = NULL;
    ph_adopt(h, &h->pending, test);
    velo_ast_free(n);
    *slot = use;
    h->changed = true;
}

/* Does a parking call sit below the parking call @p n (a unit)? */
static bool
ph_operand_parks(const ph_t *h, const velo_ast_node_t *n)
{
    const velo_ast_node_t *call = n->kind == VELO_AST_TRYPROP ? n->a : n;
    if (call->a != NULL && call->a->kind == VELO_AST_ATTR &&
        ph_has_park(h, call->a->a)) {
        return true;
    }
    for (size_t i = 0; i < call->items.count; i++) {
        if (ph_has_park(h, call->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* Hoist what *@p slot's value needs before it can be read (the file doc's
 * ORDER CONTRACT); the temp of a parking call in it is queued last. @p keep:
 * *@p slot stands at a root position, so a parking call stays where it is. */
static void
ph_expr(ph_t *h, velo_ast_node_t **slot, bool keep)
{
    velo_ast_node_t *n = *slot;
    if (n == NULL || h->refused || h->cg->failed || !ph_has_park(h, n)) {
        return;
    }
    if (ph_is_lazy_chain(h, n)) {
        ph_lazy_chain(h, slot);
        return;
    }
    if (ph_is_lazy_comp(h, n)) {
        ph_lazy_comp(h, slot);
        return;
    }
    if (ph_cond_part_parks(h, n)) {
        h->refused = true;
        return;
    }
    if (ph_is_lazy_logical(h, n)) {
        ph_lazy_logical(h, slot);
        return;
    }
    if (ph_is_lazy_cond(h, n)) {
        ph_lazy_cond(h, slot);
        return;
    }
    /* A `!` at the head's root is that root's own (`x = f()!`). */
    bool unit =
        ph_is_unit(h, n) &&
        !(slot == h->head && !h->tryprop_root_unit && ph_is_tryprop_unit(h, n));
    /* A spawn's operands are its call's. */
    size_t cap = n->kind == VELO_AST_SPAWN && n->a != NULL ? n->a->items.count
                                                           : n->items.count;
    velo_ast_node_t ***ops =
        (velo_ast_node_t ***)malloc((cap + 4) * sizeof(velo_ast_node_t **));
    if (ops == NULL) {
        ph_oom(h);
        return;
    }
    size_t k = 0;
    if (!ph_operands(n, ops, &k)) {
        /* A unit that holds no further park needs no order of its own. */
        k = 0;
        if (!unit || ph_operand_parks(h, n)) {
            h->refused = true;
            free((void *)ops);
            return;
        }
    }
    size_t last = 0; /* one past the last operand that parks */
    for (size_t i = 0; i < k; i++) {
        last = ph_has_park(h, *ops[i]) ? i + 1 : last;
    }
    for (size_t i = 0; i < last && !h->refused; i++) {
        ph_expr(h, ops[i], n->kind == VELO_AST_TRYPROP && unit);
        if (h->refused || i + 1 == last || ph_trivial(*ops[i])) {
            continue;
        }
        if (h->dry) {
            /* A comprehension is bound by its own arm below; an operand its
             * position types is bound under that type, spelled. */
            h->refused = !ph_is_comp_unit(h, *ops[i]) &&
                         ph_takes_expected_type(*ops[i]) &&
                         !ph_is_lazy_cond(h, *ops[i]) &&
                         !ph_type_spellable(h, *ops[i]);
        } else if (ph_takes_expected_type(*ops[i])) {
            ph_bind_typed_temp(h, ops[i],
                               ph_type_node(h, (*ops[i])->rtype, *ops[i]));
        } else {
            ph_bind_temp(h, ops[i]);
        }
    }
    free((void *)ops);
    if (node_is_chan_recv(n) && !h->dry && !h->refused) {
        ph_chan_operand(h, n);
    }
    if (ph_is_none_call_unit(h, n) && slot == h->head) {
        if (!h->none_root) {
            return; /* a statement's own call, or a binding ph_erase drops */
        }
        keep = false;
    }
    if (ph_is_comp_unit(h, n)) {
        if (slot == h->head && h->comp_head_lowers) {
            return; /* it lowers where it stands */
        }
        h->refused = h->refused || !ph_comp_types_itself(n);
        keep = false;
    }
    if (unit && !keep && !h->dry && !h->refused) {
        ph_bind_temp(h, slot);
    }
}

/* Would the head expression in *@p slot hoist? Decided dry, so a statement
 * is rewritten whole or not at all. */
static bool
ph_head_hoists(ph_t *h, velo_ast_node_t **slot, bool keep)
{
    /* A statement holding a `! TaskFault` view is not rewritten: the view
     * lowers only as a binding's whole right side, which the fence names. */
    if (*slot == NULL || !ph_has_park(h, *slot) || node_has_fault_view(*slot) ||
        velo_ast_depth_exceeds(*slot, PH_MAX_EXPR_DEPTH)) {
        return false;
    }
    h->refused = false;
    h->head = slot;
    h->dry = true;
    ph_expr(h, slot, keep);
    h->dry = false;
    return !h->refused;
}

/* Hoist the head expression in *@p slot; its temps wait in h->pending for the
 * caller to place. */
static void
ph_stmt_head(ph_t *h, velo_ast_node_t **slot, bool keep)
{
    if (ph_head_hoists(h, slot, keep)) {
        ph_expr(h, slot, keep);
    }
}

/* ph_stmt_head for the head of an `if`/`elif`, `while`, `for` (but a lazy
 * generator pull's) or `match`, none of which owns an error edge: a `!` at
 * its root is bound too
 * (`if f()!:` is `t = f()!` then `if t:`), over a parking call or not. */
static void
ph_branch_head(ph_t *h, velo_ast_node_t **slot, bool keep)
{
    h->tryprop_root_unit = true;
    ph_stmt_head(h, slot,
                 keep && *slot != NULL && (*slot)->kind != VELO_AST_TRYPROP);
    h->tryprop_root_unit = false;
}

/* Move the pending temps to the end of @p out. */
static void
ph_flush(ph_t *h, velo_ast_list_t *out)
{
    for (size_t i = 0; i < h->pending.count; i++) {
        ph_append(h, out, h->pending.items[i]);
    }
    h->pending.count = 0;
}

/* Can the store target part or value in *@p slot be walked at all (what
 * ph_head_hoists asks of a head)? */
static bool
ph_store_part_ok(velo_ast_node_t *const *slot)
{
    return *slot == NULL || (!node_has_fault_view(*slot) &&
                             !velo_ast_depth_exceeds(*slot, PH_MAX_EXPR_DEPTH));
}

/* Walk @p k store operands in the VM's order (the value first), spilling
 * each one evaluated before a later park (the generic loop of ph_expr, over
 * a statement's parts). Dry first, then for real, so the store is rewritten
 * whole or not at all; false when it is refused. */
static bool
ph_store_parts(ph_t *h, velo_ast_node_t **ops[], size_t k)
{
    size_t last = 0;
    for (size_t i = 0; i < k; i++) {
        if (!ph_store_part_ok(ops[i])) {
            return false;
        }
        last = ph_has_park(h, *ops[i]) ? i + 1 : last;
    }
    h->refused = false;
    h->head = ops[0]; /* the stored value */
    for (int pass = 0; pass < 2 && !h->refused && !h->cg->failed; pass++) {
        h->dry = pass == 0;
        for (size_t i = 0; i < last && !h->refused; i++) {
            ph_expr(h, ops[i], /*keep=*/false);
            if (h->refused || i + 1 == last || *ops[i] == NULL ||
                ph_trivial(*ops[i])) {
                continue;
            }
            if (h->dry) {
                h->refused = ph_takes_expected_type(*ops[i]);
            } else {
                ph_bind_temp(h, ops[i]);
            }
        }
    }
    h->dry = false;
    return !h->refused;
}

/* `base.f = v` / `base[i] = v`. The VM evaluates the value, then the base,
 * then the index, then stores. With no park in the target, the base and the
 * index spill ahead of the value's own temps (their evaluation reads nothing
 * the value's parks can change: a name no callee rebinds). */
static void
ph_store_target(ph_t *h, velo_ast_node_t *st, bool indexed)
{
    velo_ast_node_t *t = st->a;
    if (ph_has_park(h, t)) {
        velo_ast_node_t **ops[3] = {&st->b, &t->a, &t->b};
        (void)ph_store_parts(h, ops, indexed ? 3 : 2);
        return;
    }
    if (!ph_head_hoists(h, &st->b, /*keep=*/false)) {
        return;
    }
    if (ph_takes_expected_type(t->a) ||
        (indexed && ph_takes_expected_type(t->b))) {
        return;
    }
    if (!ph_trivial(t->a)) {
        ph_bind_temp(h, &t->a);
    }
    if (indexed && !ph_trivial(t->b)) {
        ph_bind_temp(h, &t->b);
    }
    ph_expr(h, &st->b, /*keep=*/false);
}

/* `base.f op= v` / `base[i] op= v` over a scalar (the checker admits no
 * other; a str arm is a belt). The VM evaluates the
 * base, the index, reads the old value, then the value, so
 *     t0 = base; t1 = i; t2 = t0[t1]; t0[t1] = t2 op v
 * and the value's own parks land after the read. */
static void
ph_compound_target(ph_t *h, velo_ast_node_t *st, bool indexed)
{
    velo_ast_node_t *t = st->a;
    velo_token_kind_t binop = velo_token_augassign_binop(st->op);
    cg_ctype_t ct = ctype_of(t);
    velo_ast_node_t **parts[2] = {&t->a, &t->b};
    size_t k = indexed ? 2 : 1;
    if (binop == VELO_TOK_EOF || !(ct_is_scalar(ct) || ct == CT_STRING) ||
        (!ph_has_park(h, t) && !ph_has_park(h, st->b)) ||
        !ph_store_part_ok(&st->b)) {
        return;
    }
    for (size_t i = 0; i < k; i++) {
        if (!ph_store_part_ok(parts[i])) {
            return;
        }
    }
    h->refused = false;
    h->head = &st->b;
    for (int pass = 0; pass < 2 && !h->refused && !h->cg->failed; pass++) {
        h->dry = pass == 0;
        /* Every target part is evaluated before the read: spilled even when
         * nothing in it parks. */
        for (size_t i = 0; i < k && !h->refused; i++) {
            ph_expr(h, parts[i], /*keep=*/false);
            if (h->refused || *parts[i] == NULL || ph_trivial(*parts[i])) {
                continue;
            }
            if (h->dry) {
                h->refused = ph_takes_expected_type(*parts[i]);
            } else {
                ph_bind_temp(h, parts[i]);
            }
        }
        if (h->dry && !h->refused) {
            ph_expr(h, &st->b, /*keep=*/false);
        }
    }
    h->dry = false;
    if (h->refused || h->cg->failed) {
        return;
    }
    velo_ast_node_t *read = velo_ast_clone(t);
    velo_ast_node_t *bin = ph_new(h, VELO_AST_BINARY, st->b);
    if (read == NULL || bin == NULL) {
        velo_ast_free(read);
        free(bin);
        ph_oom(h);
        return;
    }
    ph_bind_temp(h, &read); /* read: now the old value's temp */
    bin->op = binop;
    bin->a = read;
    bin->b = st->b;
    st->b = bin;
    st->op = VELO_TOK_ASSIGN;
    ph_expr(h, &st->b, /*keep=*/false);
}

/* A store to a field or an index (the ASSIGN arm's non-name targets). */
static void
ph_assign_target(ph_t *h, velo_ast_node_t *st)
{
    velo_ast_node_t *t = st->a;
    bool indexed = t->kind == VELO_AST_INDEX && t->items.count == 0;
    if (t->kind != VELO_AST_ATTR && !indexed) {
        return;
    }
    if (st->op == VELO_TOK_ASSIGN) {
        ph_store_target(h, st, indexed);
    } else {
        ph_compound_target(h, st, indexed);
    }
}

static void ph_block(ph_t *h, velo_ast_node_t *block);

/* The chain's own bodies and its elifs; an elif's head needs a block of its
 * own to land in, so `elif c:` becomes `else:` over the temps and an `if`. */
static void
ph_if_tail(ph_t *h, velo_ast_node_t *st)
{
    ph_block(h, st->b);
    velo_ast_node_t *c = st->c;
    if (c == NULL || c->kind != VELO_AST_IF) {
        ph_block(h, c);
        return;
    }
    /* The then-block's statements left their own per-statement state. */
    h->stmt = c;
    h->comp_root = stmt_hoisted_comp_src(h->cg, h->mod, c);
    h->comp_head_lowers = false;
    h->tryprop_lowers = stmt_nested_tryprop(h->cg, h->mod, c) != NULL;
    ph_branch_head(h, &c->a, /*keep=*/!node_is_served_op(c->a));
    if (h->pending.count > 0) {
        velo_ast_node_t *blk = ph_new(h, VELO_AST_BLOCK, c);
        if (blk == NULL) {
            return;
        }
        ph_flush(h, &blk->items);
        ph_append(h, &blk->items, c);
        st->c = blk;
    }
    ph_if_tail(h, c);
}

/* `while <cond>:` with a hoisted cond re-runs the temps on every pass, so they
 * move into the loop:
 *     go = True
 *     while go:
 *         <temps>
 *         if <cond>:
 *             <body>
 *         else:
 *             go = False
 * The `if` keeps what <cond> narrows, and `continue` lands back on the temps.
 * `go` waits in h->pending for the caller to place before the loop. */
static void
ph_while(ph_t *h, velo_ast_node_t *st)
{
    ph_branch_head(h, &st->a, /*keep=*/false);
    velo_ast_list_t temps = h->pending;
    h->pending = (velo_ast_list_t){0};
    ph_block(h, st->b);
    if (temps.count == 0) {
        free((void *)temps.items);
        return;
    }
    velo_ast_node_t *body = ph_new(h, VELO_AST_BLOCK, st);
    velo_ast_node_t *test = ph_new(h, VELO_AST_IF, st);
    velo_ast_node_t *off = ph_new(h, VELO_AST_BLOCK, st);
    velo_ast_node_t *store = ph_new(h, VELO_AST_ASSIGN, st);
    velo_ast_node_t *target = ph_new(h, VELO_AST_IDENT, st);
    velo_ast_node_t *no = ph_new(h, VELO_AST_BOOL, st);
    velo_ast_node_t *go = ph_new(h, VELO_AST_BOOL, st);
    if (body == NULL || test == NULL || off == NULL || store == NULL ||
        target == NULL || no == NULL || go == NULL) {
        free(body);
        free(test);
        free(off);
        free(store);
        free(target);
        free(no);
        free(go);
        free((void *)temps.items);
        return;
    }
    go->flag = true;
    h->stmt = st;
    ph_bind_temp(h, &go); /* go: now the temp's IDENT */
    target->text = go->text;
    target->text_len = go->text_len;
    store->a = target;
    store->b = no;
    store->op = VELO_TOK_ASSIGN;
    ph_adopt(h, &off->items, store);
    test->a = st->a;
    test->b = st->b;
    test->c = off;
    body->items = temps;
    ph_adopt(h, &body->items, test);
    st->a = go;
    st->b = body;
}

/* UNIT-LOCAL ERASURE (the file doc). A name qualifies when no mention of it
 * may hold None beside other values (an optional, a nullable slot: there
 * the None is a value the slot keeps) and no lambda reads it (a closure
 * reads the variable, not one point's type). */
typedef struct {
    ph_t *h;
    const velo_ast_node_t *name; /* any node carrying the name's text */
    bool ok;
    velo_ast_list_t reads; /* the None-typed reads and captures */
} ph_erase_t;

static bool
ph_same_name(const velo_ast_node_t *n, const velo_ast_node_t *name)
{
    return n->text != NULL && n->text_len == name->text_len &&
           memcmp(n->text, name->text, name->text_len) == 0;
}

/* A mention of the name: a read, or a capture that binds it. */
static bool
ph_mentions(const velo_ast_node_t *n, const velo_ast_node_t *name)
{
    return (n->kind == VELO_AST_IDENT ||
            (n->kind == VELO_AST_PATTERN && n->aux == VELO_AST_PAT_CAPTURE)) &&
           ph_same_name(n, name);
}

static velo_ast_visit_t
ph_mention_visit(const velo_ast_node_t *n, void *ctx)
{
    const ph_erase_t *e = ctx;
    return ph_mentions(n, e->name) ? VELO_AST_VISIT_STOP
                                   : VELO_AST_VISIT_DESCEND;
}

/* May @p n hold None as one of several values? */
static bool
ph_may_hold_none(const velo_ast_node_t *n)
{
    cg_ctype_t ct = ctype_of(n);
    return ct == CT_OPTIONAL || ct_slot_takes_none(ct) || node_is_nullable(n);
}

static velo_ast_visit_t
ph_erase_visit(const velo_ast_node_t *n, void *ctx)
{
    ph_erase_t *e = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        e->ok = !velo_ast_visit(n, ph_mention_visit, e);
        return e->ok ? VELO_AST_VISIT_SKIP : VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_ASSIGN && n->a != NULL &&
        n->a->kind == VELO_AST_IDENT && ph_same_name(n->a, e->name)) {
        /* A store: its target is no read. */
        e->ok = expr_is_none_typed(n->a) || !ph_may_hold_none(n->a);
        if (e->ok && n->b != NULL) {
            (void)velo_ast_visit(n->b, ph_erase_visit, e);
        }
        return e->ok ? VELO_AST_VISIT_SKIP : VELO_AST_VISIT_STOP;
    }
    if (n->kind == VELO_AST_ASSIGN && n->a != NULL &&
        (n->a->kind == VELO_AST_TUPLE || n->a->kind == VELO_AST_LIST) &&
        velo_ast_visit(n->a, ph_mention_visit, e)) {
        e->ok = false; /* an unpacking store names it as a target */
        return VELO_AST_VISIT_STOP;
    }
    if (!ph_mentions(n, e->name)) {
        return VELO_AST_VISIT_DESCEND;
    }
    if (expr_is_none_typed(n)) {
        size_t before = e->reads.count;
        ph_append(e->h, &e->reads, (velo_ast_node_t *)n);
        e->ok = e->reads.count > before;
    } else {
        e->ok = !ph_may_hold_none(n);
    }
    return e->ok ? VELO_AST_VISIT_DESCEND : VELO_AST_VISIT_STOP;
}

/* Erase the local @p name names in @p task's body, if it qualifies. */
static void
ph_erase_name(ph_t *h, velo_ast_node_t *body, const velo_ast_node_t *name)
{
    for (size_t i = 0; i < h->erased.count; i++) {
        if (ph_same_name(h->erased.items[i], name)) {
            return;
        }
    }
    ph_erase_t e = {.h = h, .name = name, .ok = true};
    (void)velo_ast_visit(body, ph_erase_visit, &e);
    if (e.ok && !h->cg->failed) {
        for (size_t i = 0; i < e.reads.count; i++) {
            velo_ast_node_t *r = e.reads.items[i];
            /* The re-check stamps the rewritten node afresh; the old stamp
             * lives in the type arena that check frees. */
            r->rtype = NULL;
            if (r->kind == VELO_AST_PATTERN) {
                r->aux = VELO_AST_PAT_WILDCARD;
            } else {
                r->kind = VELO_AST_NONE;
            }
            r->text = NULL;
            r->text_len = 0;
        }
        /* A copy: the walk frees the stores that name the local. */
        velo_ast_node_t *copy = ph_new(h, VELO_AST_IDENT, name);
        if (copy != NULL) {
            copy->text = name->text;
            copy->text_len = name->text_len;
            ph_adopt(h, &h->erased, copy);
        }
        h->changed = h->changed || e.reads.count > 0;
    }
    free((void *)e.reads.items);
}

/* A capture of a None, or a store of one into a local whose slot cannot
 * keep it (a fresh name, or one bound at a type with no None). */
static bool
ph_none_binding(const velo_ast_node_t *n)
{
    if (n->kind == VELO_AST_PATTERN) {
        return n->aux == VELO_AST_PAT_CAPTURE && n->text != NULL &&
               expr_is_none_typed(n);
    }
    return n->kind == VELO_AST_ASSIGN && n->a != NULL &&
           n->a->kind == VELO_AST_IDENT && n->op == VELO_TOK_ASSIGN &&
           n->b != NULL && expr_is_none_typed(n->b) &&
           (n->a->rtype == NULL || expr_is_none_typed(n->a) ||
            !ph_may_hold_none(n->a));
}

typedef struct {
    ph_t *h;
    velo_ast_list_t names; /* a node carrying each binding's name */
} ph_none_bindings_t;

static velo_ast_visit_t
ph_none_binding_visit(const velo_ast_node_t *n, void *ctx)
{
    ph_none_bindings_t *b = ctx;
    if (n->kind == VELO_AST_LAMBDA) {
        return VELO_AST_VISIT_SKIP;
    }
    if (ph_none_binding(n)) {
        ph_append(b->h, &b->names,
                  (velo_ast_node_t *)(n->kind == VELO_AST_PATTERN ? n : n->a));
    }
    return b->h->cg->failed ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* Erase every qualifying None-typed local of @p task. */
static void
ph_erase(ph_t *h, velo_ast_node_t *task)
{
    ph_none_bindings_t b = {.h = h};
    (void)velo_ast_visit(task->b, ph_none_binding_visit, &b);
    for (size_t i = 0; i < b.names.count && !h->cg->failed; i++) {
        ph_erase_name(h, task->b, b.names.items[i]);
    }
    free((void *)b.names.items);
}

/* Forget the erased names of the task just walked. */
static void
ph_free_erased(ph_t *h)
{
    for (size_t i = 0; i < h->erased.count; i++) {
        velo_ast_free(h->erased.items[i]);
    }
    h->erased.count = 0;
}

/* Is @p st a store to an erased local? */
static bool
ph_stores_erased(const ph_t *h, const velo_ast_node_t *st)
{
    if (st->kind != VELO_AST_ASSIGN || st->a->kind != VELO_AST_IDENT ||
        st->op != VELO_TOK_ASSIGN || !expr_is_none_typed(st->b)) {
        return false;
    }
    for (size_t i = 0; i < h->erased.count; i++) {
        if (ph_same_name(st->a, h->erased.items[i])) {
            return true;
        }
    }
    return false;
}

/* THE MATCH SPLIT BY FAMILY. A `match` over a `T ! E` subject lowers its
 * error arms and a capture of the ok half, not a pattern on the ok value, so
 *
 *     match r:                         match r:
 *         case Bad(m): A                   case Bad(m): A
 *         case Sq(s) if s > 9: B   =>      case t:
 *         case Ci(c): C                        match t:
 *         case _: D                                case Sq(s) if s > 9: B
 *                                                  case Ci(c): C
 *                                                  case _: D
 *
 * The two families are disjoint (an error value matches no ok pattern, an ok
 * value no error pattern, and a guard runs only once its pattern matched), so
 * each family keeps its own order and nothing observable moves. A catch-all
 * (`_` or a capture) matches both families, so it is admitted only as the
 * last arm, where the checker's coverage rule has already given every error
 * variant an unconditional arm before it; it goes to the ok family. The
 * subject is evaluated once, as before. */
static void
ph_match_split(ph_t *h, velo_ast_node_t *st)
{
    const velo_lang_type_t *ut =
        st->a->rtype != NULL ? tsubst_resolve(st->a->rtype) : NULL;
    if (ut == NULL || ut->kind != VELO_LT_ERRUNION || ut->sdecl == NULL ||
        eu_ok_is_none(ut)) {
        return;
    }
    size_t n = st->items.count;
    const velo_ast_node_t *first_ok = NULL;
    bool refutable = false;
    for (size_t i = 0; i < n; i++) {
        const velo_ast_node_t *pat = st->items.items[i]->a;
        if (cg_eu_pattern_names_error(h->cg, h->mod, pat, ut->sdecl)) {
            continue;
        }
        if (pat->aux == VELO_AST_PAT_CAPTURE ||
            pat->aux == VELO_AST_PAT_WILDCARD) {
            if (i + 1 != n) {
                return;
            }
        } else {
            refutable = true;
        }
        if (first_ok == NULL) {
            first_ok = st->items.items[i];
        }
    }
    if (!refutable) {
        return;
    }
    char name[48];
    int nl = snprintf(name, sizeof name,
                      "split" VELO_MANGLE_JOINT_INTERNAL "%u", h->seq++);
    const char *text = velo_ast_own_text(h->program, name, (size_t)nl);
    velo_ast_node_t *arm = ph_new(h, VELO_AST_MATCH_CASE, first_ok);
    velo_ast_node_t *cap = ph_new(h, VELO_AST_PATTERN, first_ok->a);
    velo_ast_node_t *body = ph_new(h, VELO_AST_BLOCK, first_ok);
    velo_ast_node_t *inner = ph_new(h, VELO_AST_MATCH, first_ok);
    velo_ast_node_t *subj = ph_new(h, VELO_AST_IDENT, first_ok->a);
    if (text == NULL || arm == NULL || cap == NULL || body == NULL ||
        inner == NULL || subj == NULL) {
        free(arm);
        free(cap);
        free(body);
        free(inner);
        free(subj);
        ph_oom(h);
        return;
    }
    cap->aux = VELO_AST_PAT_CAPTURE;
    cap->text = text;
    cap->text_len = (uint32_t)nl;
    subj->text = text;
    subj->text_len = (uint32_t)nl;
    arm->a = cap;
    arm->c = body;
    inner->a = subj;
    ph_adopt(h, &body->items, inner);
    size_t kept = 0;
    for (size_t i = 0; i < n; i++) {
        velo_ast_node_t *a = st->items.items[i];
        if (cg_eu_pattern_names_error(h->cg, h->mod, a->a, ut->sdecl)) {
            st->items.items[kept++] = a;
        } else {
            ph_append(h, &inner->items, a);
        }
    }
    st->items.count = kept;
    ph_adopt(h, &st->items, arm);
    h->changed = true;
}

/* Under the pipe latch a File read statement fills before it runs and names
 * its operands again (stmt_is_io_park), so an operand that would not read the
 * same twice, `readline(stdin())`, is bound first, and so is every non-trivial
 * operand to its left (the ORDER CONTRACT). A store to a field or an index
 * (`xs[i] = readline(...)`) leaves the statement as it was. */
static void
ph_io_read_operands(ph_t *h, velo_ast_node_t *st)
{
    if (h->sync || !h->cg->native_has_pipe ||
        (st->kind == VELO_AST_ASSIGN &&
         (st->a->kind != VELO_AST_IDENT || st->op != VELO_TOK_ASSIGN))) {
        return;
    }
    velo_ast_node_t *rd = (velo_ast_node_t *)stmt_io_park_read(st);
    if (rd == NULL) {
        return;
    }
    size_t upto = 0;
    for (size_t i = 0; i < rd->items.count; i++) {
        const velo_ast_node_t *a = rd->items.items[i];
        if (a->kind != VELO_AST_INT && !chan_park_operand_ok(a)) {
            upto = i + 1;
        }
    }
    for (size_t i = 0; i < upto; i++) {
        if (!ph_trivial(rd->items.items[i])) {
            ph_bind_temp(h, &rd->items.items[i]);
        }
    }
}

static void ph_stmt(ph_t *h, velo_ast_node_t *st, velo_ast_list_t *out);

/* Does pattern @p pat match the None a None-typed subject holds: 1 always, 0
 * never (a scalar literal of another type, compared by `==`), -1 a shape the
 * rewrite does not decide (a capture ph_erase kept, an enum member, ...)? */
static int
ph_none_pattern_matches(const velo_ast_node_t *pat)
{
    if (pat->aux == VELO_AST_PAT_WILDCARD || velo_ast_pattern_is_none(pat)) {
        return 1;
    }
    if (pat->aux == VELO_AST_PAT_LITERAL && pat->a != NULL) {
        velo_ast_kind_t k = pat->a->kind;
        bool scalar = k == VELO_AST_INT || k == VELO_AST_FLOAT ||
                      k == VELO_AST_STRING || k == VELO_AST_CHAR ||
                      k == VELO_AST_BYTES || k == VELO_AST_BOOL;
        return scalar ? 0 : -1;
    }
    if (pat->aux != VELO_AST_PAT_OR) {
        return -1;
    }
    int any = 0;
    for (size_t i = 0; i < pat->items.count; i++) {
        int m = ph_none_pattern_matches(pat->items.items[i]);
        if (m < 0) {
            return -1;
        }
        any |= m;
    }
    return any;
}

/* A `match` over a None-typed subject (`match g()!:`, `g` a `None ! E`
 * task) has one value to test, so its arms are decided here: the subject
 * runs as a statement and the arms whose pattern matches None become an
 * `if`/`elif`/`else` chain on their guards. ph_erase has already made a
 * capture of the None a `_`. Every statement it leaves is rewritten in
 * turn; false leaves @p st as it is (an allocation failure has failed the
 * compile as well). */
static bool
ph_none_match(ph_t *h, velo_ast_node_t *st, velo_ast_list_t *out)
{
    velo_ast_node_t *subj = st->a;
    if (subj == NULL || !expr_is_none_typed(subj) ||
        !(subj->kind == VELO_AST_CALL || subj->kind == VELO_AST_TRYPROP ||
          subj->kind == VELO_AST_NONE || subj->kind == VELO_AST_IDENT)) {
        return false;
    }
    for (size_t i = 0; i < st->items.count; i++) {
        if (ph_none_pattern_matches(st->items.items[i]->a) < 0) {
            return false;
        }
    }
    /* Every node first, so a failed allocation leaves @p st as it was. */
    bool runs = subj->kind == VELO_AST_CALL || subj->kind == VELO_AST_TRYPROP;
    size_t ntests = 0;
    for (size_t i = 0; i < st->items.count; i++) {
        const velo_ast_node_t *arm = st->items.items[i];
        if (ph_none_pattern_matches(arm->a) == 1) {
            if (arm->b == NULL) {
                break;
            }
            ntests++;
        }
    }
    /* made[0..ntests) the chain's tests, made[ntests] the subject's run. */
    velo_ast_node_t **made =
        (velo_ast_node_t **)calloc(ntests + 1, sizeof(velo_ast_node_t *));
    if (made == NULL) {
        ph_oom(h);
        return false;
    }
    bool ok = true;
    for (size_t i = 0; ok && i < ntests; i++) {
        made[i] = ph_new(h, VELO_AST_IF, st);
        ok = made[i] != NULL;
    }
    if (ok && runs) {
        made[ntests] = ph_new(h, VELO_AST_EXPR_STMT, subj);
        ok = made[ntests] != NULL;
    }
    if (!ok) { /* ph_new has failed the compile */
        for (size_t i = 0; i < ntests + 1; i++) {
            free(made[i]);
        }
        free((void *)made);
        return false;
    }
    velo_ast_node_t *run = made[ntests];
    if (run != NULL) {
        run->a = subj;
        st->a = NULL;
    }
    /* The chain: `top` its first statement, `*tail` where the next arm
     * hangs (an `if`'s else slot). An unguarded arm ends it. */
    velo_ast_node_t *top = NULL;
    velo_ast_node_t **tail = &top;
    size_t used = 0;
    for (size_t i = 0; i < st->items.count; i++) {
        velo_ast_node_t *arm = st->items.items[i];
        if (ph_none_pattern_matches(arm->a) == 0) {
            continue;
        }
        if (arm->b == NULL) {
            *tail = arm->c;
            arm->c = NULL;
            break;
        }
        /* The count above made exactly one test per such arm. */
        velo_ast_node_t *test = used < ntests ? made[used++] : NULL;
        if (test == NULL) {
            break;
        }
        test->a = arm->b;
        test->b = arm->c;
        arm->b = NULL;
        arm->c = NULL;
        *tail = test;
        tail = &test->c;
    }
    free((void *)made);
    h->changed = true;
    if (run != NULL) {
        ph_stmt(h, run, out);
    }
    if (top != NULL && top->kind == VELO_AST_BLOCK) {
        /* An unguarded first arm: its statements run in place (a block's
         * locals are the task's anyway). */
        for (size_t i = 0; i < top->items.count && !h->cg->failed; i++) {
            ph_stmt(h, top->items.items[i], out);
        }
        top->items.count = 0;
        velo_ast_free(top);
    } else if (top != NULL && !h->cg->failed) {
        ph_stmt(h, top, out);
    }
    /* On a failure ph_block keeps the block's old statements, @p st among
     * them: it stays, emptied, for the tree's own teardown. */
    if (!h->cg->failed) {
        velo_ast_free(st);
    }
    return true;
}

/* Rewrite @p st; what its head hoisted lands in @p out, before it. */
static void
ph_stmt(ph_t *h, velo_ast_node_t *st, velo_ast_list_t *out)
{
    h->stmt = st;
    if (ph_stores_erased(h, st)) {
        /* The store goes; a value that does work runs as a statement. */
        h->changed = true;
        velo_ast_node_t *v = st->b;
        if (v->kind == VELO_AST_NONE || v->kind == VELO_AST_IDENT) {
            velo_ast_free(st);
            return;
        }
        velo_ast_free(st->a);
        st->rtype = NULL;
        st->kind = VELO_AST_EXPR_STMT;
        st->a = v;
        st->b = NULL;
        st->op = 0;
    }
    ph_io_read_operands(h, st);
    h->comp_root = stmt_hoisted_comp_src(h->cg, h->mod, st);
    h->tryprop_lowers = stmt_nested_tryprop(h->cg, h->mod, st) != NULL;
    /* A comprehension builds straight into a binding's local, a `return`'s
     * value or a `for`'s iterable; at any other head it is hoisted too. */
    h->comp_head_lowers =
        st->kind == VELO_AST_LET || st->kind == VELO_AST_RETURN ||
        st->kind == VELO_AST_FOR ||
        (st->kind == VELO_AST_ASSIGN && st->a->kind == VELO_AST_IDENT &&
         st->op == VELO_TOK_ASSIGN);
    switch (st->kind) {
    case VELO_AST_EXPR_STMT:
    case VELO_AST_RETURN:
        /* A socket park lowers only as a binding, or under `!`: bind a bare
         * or returned one (a bare `sock_send`, whose None binds nothing, is
         * the root of its own park). A recv, an await or a `tls` park returns
         * through a binding too; bare, each is a root of its own. */
        h->await_all = st->kind == VELO_AST_RETURN;
        /* A `None ! E` task's ok-wrap spells no value: `return f()` runs
         * `f()` and returns None. */
        h->none_root = st->kind == VELO_AST_RETURN &&
                       eu_ok_is_none(task_ret_type(h->task));
        ph_stmt_head(
            h, &st->a,
            /*keep=*/st->a != NULL &&
                (!node_is_socket_park(st->a) ||
                 (st->kind == VELO_AST_EXPR_STMT &&
                  node_is_sock_send_call(st->a))) &&
                !ph_is_fnval_park(h, st->a) &&
                !(st->kind == VELO_AST_RETURN &&
                  (node_is_chan_recv(st->a) || node_is_served_op(st->a) ||
                   node_is_pipe_write(h->cg, st->a) ||
                   st->a->kind == VELO_AST_AWAIT ||
                   tls_park_kind_of(h->cg, h->mod, st->a) !=
                       VELO_NAT_PARK_NONE)));
        h->await_all = false;
        h->none_root = false;
        /* Under the chan-cap latch every send parks. A value operand that
         * parks has already spilled the channel ahead of itself (ph_expr's
         * order), so a temp minted here is the statement's only one. */
        if (!h->sync && h->cg->native_has_chan_cap && stmt_is_chan_send(st)) {
            ph_chan_operand(h, st->a);
        }
        break;
    case VELO_AST_YIELD:
    case VELO_AST_SLEEP:
    case VELO_AST_FAIL:
    case VELO_AST_RAISE:
        ph_stmt_head(h, &st->a, /*keep=*/false);
        break;
    case VELO_AST_LET:
        ph_stmt_head(h, &st->b, /*keep=*/true);
        break;
    case VELO_AST_ASSIGN:
        if (st->a->kind == VELO_AST_IDENT) {
            /* `t += recv(c)` is a root of its own. A pipe write parks before
             * the store (the VM parks inside the call), so `m = write(..)` to
             * an existing name binds a temp first; only a LET binds it. */
            ph_stmt_head(h, &st->b,
                         /*keep=*/
                         (st->op == VELO_TOK_ASSIGN &&
                          !node_is_pipe_write(h->cg, st->b)) ||
                             node_is_chan_recv(st->b));
        } else {
            ph_assign_target(h, st);
        }
        break;
    case VELO_AST_IF:
        /* A served op lowers bare or bound only (stmt_served_call). */
        ph_branch_head(h, &st->a, /*keep=*/!node_is_served_op(st->a) &&
                                      !ph_is_fnval_park(h, st->a));
        ph_flush(h, out);
        ph_if_tail(h, st);
        break;
    case VELO_AST_WHILE:
        ph_while(h, st);
        break;
    case VELO_AST_FOR:
        /* A lazily pulled generator's `!` is pulled per pass, in the head:
         * binding it would collect the generator before the loop. */
        if (native_gen_lazy_callee(st->b, NULL) != NULL) {
            ph_stmt_head(h, &st->b, /*keep=*/false);
        } else {
            ph_branch_head(h, &st->b, /*keep=*/false);
        }
        h->parks_only = true;
        /* The head reads it on every pass, and under the pipe latch the head
         * itself parks. */
        if (node_is_file_for(st) && !ph_trivial(st->b) &&
            ((!h->sync && h->cg->native_has_pipe) || ph_has_park(h, st->c))) {
            ph_bind_temp(h, &st->b);
        }
        /* `for v in xs[i]`, `for v in self.ch`: the VM reads the channel
         * once, at loop entry, whatever the body rebinds. */
        if (!h->sync && st->b != NULL && ctype_of(st->b) == CT_CHAN &&
            !ph_trivial(st->b)) {
            ph_bind_temp(h, &st->b);
        }
        h->parks_only = false;
        ph_flush(h, out);
        ph_block(h, st->c);
        break;
    case VELO_AST_MATCH:
        if (ph_none_match(h, st, out)) {
            return;
        }
        ph_match_split(h, st);
        /* An await subject is bound, and so is a `!` one (ph_branch_head).
         * A parking call stays the root. */
        ph_branch_head(h, &st->a, /*keep=*/!ph_is_await_unit(h, st->a) &&
                                      !node_is_served_op(st->a) &&
                                      !ph_is_fnval_park(h, st->a));
        ph_flush(h, out);
        for (size_t i = 0; i < st->items.count; i++) {
            ph_block(h, st->items.items[i]->c);
        }
        break;
    case VELO_AST_WITH: {
        /* The deadline is evaluated once, at entry: a parking one is bound
         * ahead of the Domain. A session operand, evaluated beside it, keeps
         * the deadline where it is. */
        const velo_ast_node_t *session = velo_ast_with_session(st);
        if (session == NULL || (session->a != NULL && ph_trivial(session->a))) {
            ph_stmt_head(h, &st->a, /*keep=*/false);
            ph_flush(h, out);
        }
        ph_block(h, st->b);
        break;
    }
    case VELO_AST_BLOCK:
        ph_block(h, st);
        break;
    case VELO_AST_SELECT:
        for (size_t i = 0; i < st->items.count; i++) {
            ph_block(h, st->items.items[i]->b);
        }
        break;
    default:
        break;
    }
    ph_flush(h, out);
    ph_append(h, out, st);
}

static void
ph_block(ph_t *h, velo_ast_node_t *block)
{
    if (block == NULL || block->kind != VELO_AST_BLOCK) {
        return;
    }
    velo_ast_list_t out = {0};
    for (size_t i = 0; i < block->items.count && !h->cg->failed; i++) {
        ph_stmt(h, block->items.items[i], &out);
    }
    if (out.count == 0 && block->items.count > 0 && !h->cg->failed) {
        /* Every statement was an erased store. */
        velo_ast_node_t *pass = ph_new(h, VELO_AST_PASS, block);
        if (pass != NULL) {
            ph_adopt(h, &out, pass);
        }
    }
    if (h->cg->failed) {
        free((void *)out.items);
        return;
    }
    free((void *)block->items.items);
    block->items = out;
}

/* Every task with a body is rewritten, reached or not: the gate reads every
 * task (program_is_native), so an unreached one left unhoisted would decline
 * its whole program. A task that does not park has no parking-call edge, so
 * only its comprehensions, None calls and `!` units hoist. */
static void
ph_task(ph_t *h, velo_ast_node_t *task)
{
    bool sync = !task_is_async_eff(h->cg, task->mod_id, task);
    if (task->b != NULL) {
        h->sync = sync;
        h->task = task;
        ph_free_erased(h);
        ph_erase(h, task);
        ph_block(h, task->b);
        h->sync = false;
    }
}

/* Rewriting a tree the gates read as const: the recording check's own cast
 * (prune.c says why a PROGRAM is an in-out structure for a compile). */
bool
cg_park_hoist_apply(cg_t *cg)
{
    velo_ast_node_t *program = (velo_ast_node_t *)cg->prog;
    ph_t h = {.cg = cg, .program = program};
    for (size_t i = 0; i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        h.mod = d->mod_id;
        if (d->kind == VELO_AST_TASK_DECL) {
            ph_task(&h, d);
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL) {
            for (size_t j = 0; j < d->b->items.count; j++) {
                velo_ast_node_t *m = d->b->items.items[j];
                if (m->kind == VELO_AST_TASK_DECL) {
                    ph_task(&h, m);
                }
            }
        }
    }
    free((void *)h.pending.items);
    ph_free_erased(&h);
    free((void *)h.erased.items);
    if (h.changed) {
        /* The re-check only counts the stamps (velo/lang/file_park_plan.h):
         * a read the hoist moved keeps the flag the plan gave it. */
        program->ival = 1;
    }
    return h.changed;
}
