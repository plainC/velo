/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The expression/statement/block gates of the C backend: the native_*_ok
 * family decides whether a construct can be lowered natively at all; the
 * emitters (codegen.c / codegen_async*.c) trust that decision. GATE AND
 * EMITTER MUST AGREE — if a gate accepts a construct no emitter handles, the
 * emitter walks into it with uninitialised state (see the checklist in
 * CLAUDE.md). The task-level gates (task_inst_is_native / task_is_native in
 * codegen_native.c, program_is_native in codegen.c) stay in the codegen.c
 * family with the g_tsubst generic-substitution state they install
 * (codegen_types.c).
 *
 * The family is split by concern; the cross-file seam is
 * codegen_gate_internal.h. THIS file holds native_expr_ok itself (and the
 * file statics it threads, and the by-name user-task half of its CALL arm).
 * Its siblings: codegen_gate_call.c (the builtin and method-call half of the
 * CALL arm), codegen_gate_pattern.c (the `range(...)` call shapes, the
 * per-subject match-pattern gates and the comprehension gate),
 * codegen_gate_tryprop.c (the postfix-`!` root and park-operand predicates),
 * codegen_gate_spawn.c (spawn, channel recycling and post-join use, select),
 * codegen_gate_domain.c (the Domain body gates), codegen_gate_park.c (park
 * binds, recv/coop/park loops, the async branch/if/match gates),
 * codegen_gate_stmt.c (native_stmt_ok / native_block_ok and the lazy
 * generator body gate) and codegen_gate_escape.c (the per-binding region-slot
 * escape analysis). */

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/capture_plan.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h"       /* VELO_TENSOR_MAX_RANK (the shape bound) */
#include "velo/lang/extern_ffi.h"  /* the runtime= fence's scalar test + the
                                     extern-sink parameter test */
#include "velo/lang/extern_plan.h" /* the recorded @extern plan */
#include "velo/lang/meta.h"        /* velo_lang_meta_extern */
#include "velo/lang/native.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h" /* velo_lang_type fields (VELO_LT_*) */

/* > 0 while the gate walks a LAMBDA's body: the
 * plain-symbol decline a parking callee hits inside one names the lambda,
 * not the symbol. A file static because the gate's cg is const (the same
 * trade g_cg_decline_decl records in codegen.c); the LAMBDA arm restores it
 * on every path. */
static int g_gate_lambda_depth;

/* @ref cg_gate_in_lambda_body (codegen_gate_internal.h). */
bool
cg_gate_in_lambda_body(void)
{
    return g_gate_lambda_depth > 0;
}

/* The comprehensions the statement being gated builds into temps ahead of
 * the expression native_expr_ok walks (cg_gate_comp_hoists_push), a stack so
 * a hoisted comprehension's own element can push its own. It must not change
 * during a native_expr_ok walk: the spine memo assumes the walk is a pure
 * function of the node. */
static const velo_ast_node_t *g_gate_comp_hoists[CG_COMP_HOIST_STACK];
static int g_gate_n_comp_hoists;

int
cg_gate_comp_hoists_push(const velo_ast_node_t *const *comps, int n)
{
    int mark = g_gate_n_comp_hoists;
    for (int i = 0;
         i < n && g_gate_n_comp_hoists < (int)(sizeof g_gate_comp_hoists /
                                               sizeof g_gate_comp_hoists[0]);
         i++) {
        g_gate_comp_hoists[g_gate_n_comp_hoists++] = comps[i];
    }
    return mark;
}

void
cg_gate_comp_hoists_pop(int mark)
{
    g_gate_n_comp_hoists = mark;
}

static bool
gate_comp_hoisted(const velo_ast_node_t *n)
{
    for (int i = 0; i < g_gate_n_comp_hoists; i++) {
        if (g_gate_comp_hoists[i] == n) {
            return true;
        }
    }
    return false;
}

/* The spine node of the operator chain being gated whose verdict is known. */
static cg_spine_memo_t g_expr_ok_memo;

struct expr_ok_ctx {
    const cg_t *cg;
    uint16_t mod;
};

static bool
expr_ok_spine_step(const velo_ast_node_t *n, void *ctx)
{
    const struct expr_ok_ctx *c = ctx;
    return native_expr_ok(c->cg, c->mod, n);
}

static bool
expr_ok_memo_for(const velo_ast_node_t *n, const struct expr_ok_ctx *c)
{
    const struct expr_ok_ctx *k = g_expr_ok_memo.key;
    return cg_spine_hit(&g_expr_ok_memo, n) && k->cg == c->cg &&
           k->mod == c->mod;
}

/* listen(host, port) / listen_shared(host, port): a str host and an int
 * port (lower_call_listen_host sequences the two). */
static bool
native_listen_host_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    return ctype_of(n->items.items[0]) == CT_STRING &&
           ctype_of(n->items.items[1]) == CT_INT &&
           native_expr_ok(cg, mod, n->items.items[0]) &&
           native_expr_ok(cg, mod, n->items.items[1]);
}

/* The source of a bulk call: @p hoisted itself (a comprehension the
 * statement hoists into a temp, stmt_hoisted_comp_src), or a native
 * expression. */
static bool
bulk_src_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *src,
            const velo_ast_node_t *hoisted)
{
    return (hoisted != NULL && src == hoisted) || native_expr_ok(cg, mod, src);
}

bool
native_bulk_call_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                    const velo_ast_node_t *hoisted, bool *handled)
{
    *handled = true;
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_EXTEND)) {
        /* extend(xs, ys): ys's slots copied raw into xs, so both are the
         * slot-bodied List append admits. */
        if (n->items.count != 2 || ctype_of(n->items.items[0]) != CT_LIST_I64 ||
            !ct_slot_storable(container_elem_ctype(n->items.items[0]))) {
            return CG_DECLINE(n, "extend(xs, ys) needs a List whose "
                                 "element is slot-storable");
        }
        if (ctype_of(n->items.items[1]) != CT_LIST_I64) {
            return CG_CHECKER_BELT(n, "extend()'s argument is not a List");
        }
        return native_expr_ok(cg, mod, n->items.items[0]) &&
               bulk_src_ok(cg, mod, n->items.items[1], hoisted);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_BULK)) {
        /* The Set algebra (cgobj.h's velo_cgset_bulk): a native Set with a
         * Set of its own ctype or a slot-bodied List of its element. */
        cg_ctype_t sct =
            n->items.count == 2 ? ctype_of(n->items.items[0]) : CT_OTHER;
        if (sct != CT_SET_I64 && sct != CT_SET_STR && sct != CT_SET_STRUCT) {
            return CG_DECLINE(n, "a Set operation needs a native Set");
        }
        cg_ctype_t bct = ctype_of(n->items.items[1]);
        if (bct != sct && bct != CT_LIST_I64) {
            return CG_CHECKER_BELT(n, "a Set operation's argument is not a "
                                      "Set or a List");
        }
        return native_expr_ok(cg, mod, n->items.items[0]) &&
               bulk_src_ok(cg, mod, n->items.items[1], hoisted);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_DICT_BULK)) {
        /* The Dict merge (cgdict_bulk.h): a native Dict with a Dict of its
         * own ctype or a List of pairs dict_pairs_shape can split. */
        cg_ctype_t dct =
            n->items.count == 2 ? ctype_of(n->items.items[0]) : CT_OTHER;
        if (dct != CT_DICT_SI && dct != CT_DICT_II && dct != CT_DICT_STRUCT) {
            return CG_DECLINE(n, "a Dict merge needs a native Dict");
        }
        if (ctype_of(n->items.items[1]) != dct &&
            dict_pairs_shape(n->items.items[1]) == CG_DICT_PAIRS_NONE) {
            return CG_DECLINE(n, "a Dict merge's List of pairs has no native "
                                 "pair shape");
        }
        return native_expr_ok(cg, mod, n->items.items[0]) &&
               bulk_src_ok(cg, mod, n->items.items[1], hoisted);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SHARED_BULK)) {
        return cg_shared_bulk_ok(cg, mod, n, hoisted);
    }
    *handled = false;
    return false;
}

/* One operand of a `None == None`: the None literal and a None-typed local
 * carry no effect (lower_binary_none_none reads neither); a None-typed call
 * runs for its effect. Anything else None-typed has no lowering. */
static bool
none_operand_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *e)
{
    if (e->kind == VELO_AST_NONE || e->kind == VELO_AST_IDENT) {
        return true;
    }
    if (e->kind == VELO_AST_CALL) {
        return native_expr_ok(cg, mod, e);
    }
    return CG_DECLINE(e, "a None operand of `==` is neither a None, a "
                         "None-typed local nor a call");
}

bool
native_expr_ok(const cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    struct expr_ok_ctx c = {cg, mod};
    if (expr_ok_memo_for(n, &c)) {
        return g_expr_ok_memo.value;
    }
    if (velo_ast_is_chain(n) && !expr_ok_memo_for(n->a, &c)) {
        return cg_spine_eval(&g_expr_ok_memo, n, expr_ok_spine_step, &c);
    }
    if (n->kind == VELO_AST_COMPREHENSION) {
        /* Building one needs a loop, not one C expression: it lowers only
         * where a statement builds it into a local first. */
        if (gate_comp_hoisted(n)) {
            return true; /* built ahead: cg_comp_hoists_ok vetted it */
        }
        return CG_DECLINE(n, "a comprehension lowers only bound to a name, "
                             "as a for iterable, a return value or a bulk "
                             "call's source (extend, |=, update)");
    }
    /* `None` is a native null. Its own rtype is TY_NONE (not native), so accept
     * it before the type gate.
     *
     * What it lowers TO depends on the slot, and this arm deliberately does not
     * know: a struct-typed slot takes a NULL struct pointer, a SUM or PROTOCOL
     * slot takes the None cgproto ({VELO_CGPROTO_NONE_TAG, NULL}).
     * lower_native_expr_to is where that choice lives, because only the
     * consuming site knows the target type.
     *
     * The checker lets it reach a sum/protocol slot as well as a
     * struct-typed one, and a bare NULL in a velo_cgproto VALUE is
     * uncompilable C. A blanket-accept here is only safe while every
     * consumer coerces; that is the invariant to keep. */
    if (n->kind == VELO_AST_NONE) {
        return true;
    }
    if (n->kind == VELO_AST_META_QUOTE) {
        /* `@quote(e)` in expression position: COMPILE-TIME, folded away by
         * the macro expander before either backend runs — same rule as
         * `@if`/`@for` in the statement gate above. Declined explicitly
         * (rather than left to the rtype-based fallback below) for the same
         * reason those two are named: a gate that cannot say why it refused
         * is the thing a decline trace has to interrogate hardest. */
        return CG_CHECKER_BELT(n, "`@quote` is compile-time and never "
                                  "reaches a backend (checker: the macro "
                                  "expander)");
    }
    if (n->kind == VELO_AST_TRYPROP) {
        /* Never admitted as an EXPRESSION: propagation needs statements
         * before the value. A ROOT `!` is admitted by its statement arm
         * (native_tryprop_root_ok), a NESTED one in the shapes
         * stmt_nested_tryprop names, both hoisted ahead of the
         * statement; any other nested `!` declines here. Denied HERE, before
         * the rtype gate below could admit it by its (native) ok type. */
        return CG_DECLINE(n, "a `!` here is not a root or a hoistable nested "
                             "one (statement-level shapes only)");
    }
    /* The hidden struct-invariant fault. HERE, with the
     * other None-returning builtins and above the value-type gate, for exactly
     * their reason: its rtype is None, which is not a native value type, so the
     * gate below would refuse it — measured, and the decline pointed at the
     * ASSIGNMENT whose check had been spliced in (the position stamp working,
     * reporting a real refusal).
     *
     * Admitted unconditionally: its one argument is the invariant's type NAME,
     * a literal the emitter does not even read — the arm latches
     * VELO_ERROR_REFINE and emits nothing else — so there is no operand ctype
     * to confirm and no way for this call to fall a program to boxed. */
    if (call_is(n, VELO_AST_CALL_BUILTIN_INVARIANT_FAULT)) {
        return true;
    }
    /* `fault(msg)`: None-returning like the invariant fault, so admitted
     * here too; its one operand is any native str. */
    if (call_is(n, VELO_AST_CALL_BUILTIN_FAULT)) {
        return n->items.count == 1 &&
               ctype_of(n->items.items[0]) == CT_STRING &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    /* `exit(code=0)`: None-returning, one optional native int. */
    if (call_is(n, VELO_AST_CALL_BUILTIN_EXIT)) {
        return n->items.count == 0 ||
               (n->items.count == 1 && ctype_of(n->items.items[0]) == CT_INT &&
                native_expr_ok(cg, mod, n->items.items[0]));
    }
    /* A shared-collection builtin, None-returning `s.add(x)` among them:
     * before the value-type gate for the same reason. */
    bool shared_call = false;
    bool shared_ok = cg_shared_call_ok(cg, mod, n, &shared_call);
    if (shared_call) {
        return shared_ok;
    }
    bool served_call = false;
    bool served_ok = cg_served_call_ok(cg, mod, n, &served_call);
    if (served_call) {
        return served_ok;
    }
    /* `append(list, x)` returns None but is used as a statement; accept it
     * before the value-type gate when its args are a native int list + int. */
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_ADD)) {
        cg_ctype_t vct =
            n->items.count == 2
                ? keyed_arg_ctype(n->items.items[0], n->items.items[1])
                : CT_OTHER;
        return n->items.count == 2 && ct_set_elem_ok(n->items.items[0], vct) &&
               native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_POP) ||
        call_is(n, VELO_AST_CALL_BUILTIN_DICT_POP) ||
        call_is(n, VELO_AST_CALL_BUILTIN_DICT_POPITEM)) {
        return native_keyed_pop_ok(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_POP)) {
        /* xs.pop() -> the element, read back from its int64 slot per the
         * element type (like an index read). */
        if (n->items.count == 2 && ctype_of(n->items.items[1]) != CT_INT) {
            return CG_CHECKER_BELT(n, "pop()'s index is not an int");
        }
        return (n->items.count == 1 || n->items.count == 2) &&
               ctype_of(n->items.items[0]) == CT_LIST_I64 &&
               ct_slot_storable(container_elem_ctype(n->items.items[0])) &&
               native_expr_ok(cg, mod, n->items.items[0]) &&
               (n->items.count == 1 ||
                native_expr_ok(cg, mod, n->items.items[1]));
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_CONCAT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT_LEFT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT_IN)) {
        /* xs + ys, xs * n, n * xs, xs *= n over List bodies (slot copies). */
        bool concat = call_is(n, VELO_AST_CALL_BUILTIN_LIST_CONCAT);
        bool left = call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT_LEFT);
        if (n->items.count != 2) {
            return CG_DECLINE(n, "a list operator takes two operands");
        }
        const velo_ast_node_t *lst = n->items.items[left ? 1 : 0];
        const velo_ast_node_t *oth = n->items.items[left ? 0 : 1];
        if (ctype_of(lst) != CT_LIST_I64 ||
            ctype_of(oth) != (concat ? CT_LIST_I64 : CT_INT)) {
            return CG_DECLINE(n, "a list operator over a List body and a "
                                 "List or int");
        }
        return native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_INDEX) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_COUNT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REMOVE)) {
        /* index / count / remove(xs, x): the element's own `==` is the slot
         * compare of its ctype (int-like raw, float by value, str by bytes);
         * the key is stored as the element would be. */
        if (n->items.count != 2 || ctype_of(n->items.items[0]) != CT_LIST_I64) {
            return CG_DECLINE(n, "index/count/remove needs a List body");
        }
        cg_ctype_t ect = container_elem_ctype(n->items.items[0]);
        if (ect != CT_INT && ect != CT_BOOL && ect != CT_ENUM &&
            ect != CT_FLOAT && ect != CT_STRING) {
            return CG_DECLINE(n, "index/count/remove of an element the "
                                 "backend has no == for");
        }
        return native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_REVERSE) ||
        call_is(n, VELO_AST_CALL_BUILTIN_CLEAR) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_SORT)) {
        /* reverse / clear / sort(xs [, reverse]): a list body's slots in
         * place (clear also empties a Set or a Dict); sort's `<` is the
         * element's ctype (int, char and bool compare as integers, float by its
         * bits' value, str byte-wise). */
        bool is_sort = call_is(n, VELO_AST_CALL_BUILTIN_LIST_SORT);
        cg_ctype_t cct =
            n->items.count >= 1 ? ctype_of(n->items.items[0]) : CT_OTHER;
        bool keyed_clear = call_is(n, VELO_AST_CALL_BUILTIN_CLEAR) &&
                           (ct_is_set_body(cct) || ct_is_dict_body(cct));
        if (n->items.count < 1 || n->items.count > (is_sort ? 2U : 1U) ||
            (cct != CT_LIST_I64 && !keyed_clear)) {
            return CG_DECLINE(n, "reverse/clear/sort needs a List body");
        }
        cg_ctype_t ect = container_elem_ctype(n->items.items[0]);
        if (is_sort && ect != CT_INT && ect != CT_BOOL && ect != CT_FLOAT &&
            ect != CT_STRING) {
            return CG_DECLINE(n, "sort() of an element the backend has no "
                                 "order for");
        }
        if (n->items.count == 2 && ctype_of(n->items.items[1]) != CT_BOOL) {
            return CG_CHECKER_BELT(n, "sort()'s reverse is not a bool");
        }
        return native_expr_ok(cg, mod, n->items.items[0]) &&
               (n->items.count == 1 ||
                native_expr_ok(cg, mod, n->items.items[1]));
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_INSERT)) {
        /* insert(xs, i, v): append's element rule (the value goes into an
         * int64 slot), plus an int position. */
        if (n->items.count != 3 || ctype_of(n->items.items[0]) != CT_LIST_I64 ||
            !ct_slot_storable(container_elem_ctype(n->items.items[0]))) {
            return CG_DECLINE(n, "insert(xs, i, v) needs a List whose "
                                 "element is slot-storable");
        }
        if (ctype_of(n->items.items[1]) != CT_INT) {
            return CG_CHECKER_BELT(n, "insert()'s index is not an int");
        }
        return native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]) &&
               native_expr_ok(cg, mod, n->items.items[2]);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SUM)) {
        /* sum(it, start): a List[int|float] / Set[int] body or a range value
         * (the shared folds in cgkeyed.h / int_ops.h); start is the checker's
         * own or the caller's, an int start widened into a float sum. */
        if (n->items.count != 2) {
            return CG_CHECKER_BELT(n, "sum() reached the C backend without "
                                      "its start");
        }
        cg_ctype_t it = ctype_of(n->items.items[0]);
        cg_ctype_t rt = ctype_of(n);
        cg_ctype_t et = it == CT_LIST_I64
                            ? container_elem_ctype(n->items.items[0])
                            : CT_INT;
        /* The result is float when the elements or the start are; an int
         * result needs int elements (a float element is never narrowed). */
        bool ok = (it == CT_LIST_I64 || it == CT_SET_I64 || it == CT_RANGE) &&
                  (et == CT_INT || (et == CT_FLOAT && it == CT_LIST_I64)) &&
                  (rt == CT_FLOAT || (rt == CT_INT && et == CT_INT));
        if (!ok) {
            return CG_DECLINE(n, "sum() needs a List of int or float, a "
                                 "Set[int] or a range");
        }
        const velo_ast_node_t *src = n->items.items[0];
        if (it == CT_RANGE && call_is(src, VELO_AST_CALL_BUILTIN_RANGE) &&
            range_step_literal_nonzero(src)) {
            /* The sum folds the range's own count and step, and a literal
             * non-zero step cannot fault, so a negative one is as total as
             * a positive one (a range VALUE elsewhere stays positive-step). */
            return range_args_ok(cg, mod, src) &&
                   native_expr_ok(cg, mod, n->items.items[1]);
        }
        return native_expr_ok(cg, mod, src) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    bool bulk_call = false;
    bool bulk_ok = native_bulk_call_ok(cg, mod, n, NULL, &bulk_call);
    if (bulk_call) {
        return bulk_ok;
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_REMOVE) ||
        call_is(n, VELO_AST_CALL_BUILTIN_SET_DISCARD)) {
        cg_ctype_t vct =
            n->items.count == 2
                ? keyed_arg_ctype(n->items.items[0], n->items.items[1])
                : CT_OTHER;
        return n->items.count == 2 && ct_set_elem_ok(n->items.items[0], vct) &&
               native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_APPEND)) {
        /* append(xs, v): the value goes into the list's int64 slot per its
         * element type — an int/bool/enum directly, a float bit-reinterpreted,
         * a by-pointer element (str / struct / nested container) as its
         * pointer. The admitted set is exactly what emit_slot_store handles
         * (ct_slot_storable); appending only STORES, so a str/struct element is
         * fine here even though `in`/`==` on such a list stay VM-bound (they'd
         * compare the slots as raw int64 = identity, not by value). */
        cg_ctype_t le = container_elem_ctype(n->items.items[0]);
        return n->items.count == 2 &&
               ctype_of(n->items.items[0]) == CT_LIST_I64 &&
               ct_slot_storable(le) &&
               native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    /* print(…) returns None and is native only as a statement (rendered for its
     * side effect). A print in expression position falls the whole program to
     * the boxed backend — no real program uses print's None value. */
    if (call_is_print(cg, mod, n)) {
        return false;
    }
    /* stdin() -> a File handle (fd 0). lines(f) reads a File to EOF through the
     * core API and returns a native List[str]. */
    if (call_is_unshadowed(n, "stdin", 5) ||
        call_is_unshadowed(n, "stdout", 6) ||
        call_is_unshadowed(n, "stderr", 6) ||
        call_is_unshadowed(n, "pipe", 4)) {
        return n->items.count == 0;
    }
    if (call_is_unshadowed(n, "pipe_writer", 11) ||
        call_is_unshadowed(n, "set_stdin", 9) ||
        call_is_unshadowed(n, "set_stdout", 10) ||
        call_is_unshadowed(n, "set_stderr", 10)) {
        return n->items.count == 1 && ctype_of(n->items.items[0]) == CT_FILE &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    if (call_is_unshadowed(n, "lines", 5)) {
        return n->items.count == 1 && ctype_of(n->items.items[0]) == CT_FILE &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    /* read(f, n): at most n bytes as a str, "" at EOF. */
    if (call_is_unshadowed(n, "read", 4) && n->items.count == 2) {
        if (ctype_of(n->items.items[0]) != CT_FILE ||
            ctype_of(n->items.items[1]) != CT_INT) {
            return CG_DECLINE(n, "read(f, n) takes a File and an int");
        }
        return native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    /* read(f) -> the whole remaining file as one str; readline(f) -> the
     * next line, newline excluded, "" at EOF (the last of the G3 family). */
    if (call_is_unshadowed(n, "read", 4) ||
        call_is_unshadowed(n, "readline", 8)) {
        return n->items.count == 1 && ctype_of(n->items.items[0]) == CT_FILE &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    /* open(path[, mode[, perm]]) -> a File (velo_lang_file_open_mode_parse;
     * default read; perm is the checker's rewrite of `perm=`). The helper
     * copies the path to a NUL-terminated buffer, so the path is emitted once.
     */
    if (call_is_unshadowed(n, "open", 4)) {
        if (n->items.count < 1 || n->items.count > 3 ||
            ctype_of(n->items.items[0]) != CT_STRING ||
            !native_expr_ok(cg, mod, n->items.items[0])) {
            return false;
        }
        if (n->items.count >= 2 &&
            (ctype_of(n->items.items[1]) != CT_STRING ||
             !native_expr_ok(cg, mod, n->items.items[1]))) {
            return false;
        }
        return n->items.count < 3 ||
               (ctype_of(n->items.items[2]) == CT_INT &&
                native_expr_ok(cg, mod, n->items.items[2]));
    }
    /* close(ch) on a CHANNEL: statement position only (returns None;
     * EXPR_STMT falls through to this gate). Lowers to velo_cgchan_close —
     * the double-close fault — and arms the program-wide close-aware
     * send/recv forms. MUST precede the File/Socket close arm below, whose
     * non-matching arg answers `return false`, not fall-through (it ate every
     * chan close on the first cut — and claiming the shared name outright
     * declined echo_server on the cut before that). */
    if (node_is_chan_close(n)) {
        return native_expr_ok(cg, mod, n->items.items[0]);
    }
    /* close(f) returns None; write(f, s) writes a string + returns its byte
     * count. Both go through a helper that reads the File / string once. */
    if (call_is_unshadowed(n, "close", 5)) {
        return n->items.count == 1 &&
               (ctype_of(n->items.items[0]) == CT_FILE ||
                ctype_of(n->items.items[0]) == CT_SOCKET) &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    if (call_is_unshadowed(n, "write", 5)) {
        return n->items.count == 2 && ctype_of(n->items.items[0]) == CT_FILE &&
               ctype_of(n->items.items[1]) == CT_STRING &&
               native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    /* Socket ops (non-parking): listen(str|int) / listen(str, int) ->
     * Socket. accept / sock_recv / connect / sock_write / sock_send park and
     * lower only as a LET-rhs park (see native_stmt_ok). */
    if (call_is_unshadowed(n, "listen", 6) && n->items.count == 2) {
        return native_listen_host_ok(cg, mod, n);
    }
    if (call_is_unshadowed(n, "listen", 6)) {
        return n->items.count == 1 &&
               (ctype_of(n->items.items[0]) == CT_STRING ||
                ctype_of(n->items.items[0]) == CT_INT) &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    if (call_is_unshadowed(n, "listen_shared", 13) && n->items.count == 2) {
        return native_listen_host_ok(cg, mod, n);
    }
    if (call_is_unshadowed(n, "listen_shared", 13)) {
        return n->items.count == 1 && ctype_of(n->items.items[0]) == CT_INT &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    if (call_is_unshadowed(n, "subprocess_socket", 17)) {
        return n->items.count == 2 && ctype_of(n->items.items[0]) == CT_INT &&
               ctype_of(n->items.items[1]) == CT_INT &&
               native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    /* sock_port(Socket) -> int: synchronous and infallible,
     * an inline cgsock.h call. */
    if (call_is_unshadowed(n, "sock_port", 9)) {
        return n->items.count == 1 &&
               ctype_of(n->items.items[0]) == CT_SOCKET &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    /* sock_peer(Socket) -> str: synchronous and infallible, an inline
     * cgsock.h call into the arena. */
    if (call_is_unshadowed(n, "sock_peer", 9)) {
        return n->items.count == 1 &&
               ctype_of(n->items.items[0]) == CT_SOCKET &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    /* sock_shutdown_write(Socket) -> int: synchronous and
     * infallible, the same inline-call shape as sock_port above. */
    if (call_is_unshadowed(n, "sock_shutdown_write", 19)) {
        return n->items.count == 1 &&
               ctype_of(n->items.items[0]) == CT_SOCKET &&
               native_expr_ok(cg, mod, n->items.items[0]);
    }
    /* Channel ops (non-parking): Chan() -> a channel, send(ch, scalar)
     * enqueues. recv parks and lowers only as a while-loop recv (see
     * native_stmt_ok). A BY-REFERENCE send needs statements (build a region,
     * copy into it, wrap it in an envelope), so it lowers only in statement
     * position — see chan_byref_send_ok, reached from native_stmt_ok. */
    if (chan_call_named(n, "Chan", 4)) {
        /* Chan(), Chan(N) or Chan(cap=N) — the cap is an int; the kwarg
         * spelling carries it on the VALUE node. */
        if (n->items.count == 0) {
            return true;
        }
        if (n->items.count != 1) {
            return false;
        }
        const velo_ast_node_t *a = n->items.items[0];
        if (a->kind == VELO_AST_KWARG) {
            a = a->a;
        }
        return a != NULL &&
               (a->kind == VELO_AST_INT || native_expr_ok(cg, mod, a));
    }
    if (chan_call_named(n, "send", 4)) {
        /* Under the chan-cap latch a send is a PARK point whose channel
         * expression is emitted three times (closed + full + the wake
         * future), so it must be re-readable — chan_park_operand_ok, the
         * recv park's exact rule. A bounded-free program keeps any place
         * expression. */
        return n->items.count == 2 && ctype_of(n->items.items[0]) == CT_CHAN &&
               !node_is_chan_byref_send(n) &&
               (!cg->native_has_chan_cap ||
                chan_park_operand_ok(n->items.items[0])) &&
               (chan_payload_is_word(ctype_of(n->items.items[1])) ||
                chan_payload_is_counted(ctype_of(n->items.items[1]))) &&
               native_expr_ok(cg, mod, n->items.items[0]) &&
               native_expr_ok(cg, mod, n->items.items[1]);
    }
    if (node_is_chan_recv(n)) {
        /* A recv (or an ask) PARKS, and the sync expression lowerer has no
         * resume state to park in (lower_native_expr's net fails loudly).
         * It lowers only where a park emitter hoists it: a binding
         * (`v = recv(ch)`, recv_bind_ok), a while recv-loop, or a match
         * subject (match_subject_park_hoist_ok) -- each tested BEFORE this
         * arm. Buried in an expression (`print(recv(ch) == None)`) it declines;
         * the bind-first spelling lowers. */
        return CG_DECLINE(n, "a channel recv inside an expression parks "
                             "mid-expression; bind it first "
                             "(`v = recv(ch)`)");
    }
    /* Every native value is a scalar (int/float/bool) or a struct/list pointer;
     * the recorded static type gates it, so a string/dict/None subexpression ->
     * boxed. A void user-task call (returns None) is the exception: its result
     * is discarded in statement position, so let it reach the CALL arm. */
    if (!ct_is_native(ctype_of(n)) && !call_returns_void(cg, mod, n)) {
        if (type_is_tuple_holding_uniform_tuple(n->rtype)) {
            return CG_DECLINE(n, "a mixed-type tuple holding a same-typed "
                                 "tuple of this element type has no native "
                                 "shape");
        }
        return false;
    }
    switch (n->kind) {
    case VELO_AST_INT:
    case VELO_AST_DURATION: /* a whole-ms int constant (sleep duration) */
    case VELO_AST_FLOAT:
    case VELO_AST_CHAR: /* a code-point int constant, rtype char */
    case VELO_AST_BOOL:
    case VELO_AST_STRING: /* a native string literal (arena value) */
    case VELO_AST_BYTES:  /* a bytes literal: the same arena velo_cgstr */
    case VELO_AST_IDENT: {
        /* A bare task name in value position becomes a closure over the task's
         * thunk; the task's signature must lower through the typed
         * function-value ABI (task_value_native) -- any other
         * shape declines by name rather than miscompiling the thunk.
         *
         * ident_value_task_decl (not a raw find_task_by_name) —
         * a LOCAL closure shadowing a same-named task must read back NULL
         * here too, or this gate can pass a shape whose thunk
         * register_closures_walk never mints (the local is not a task
         * value at all), leaving the emitter to reference an undeclared
         * symbol. */
        const velo_ast_node_t *t = ident_value_task_decl(cg, mod, n);
        if (t != NULL) {
            const char *why = task_value_decline_reason(cg, n, t);
            if (why != NULL) {
                return CG_DECLINE(n, why);
            }
        }
        return true;
    }
    case VELO_AST_CHAIN:
        return chain_native_ok(cg, mod, n);
    case VELO_AST_CHAIN_REF:
        /* An operand of the chain whose link this is: lowered by the chain's
         * own emitter (lower_expr_chain). */
        return true;
    case VELO_AST_BINARY:
        /* `and`/`or` are bool-only (the checker's require_bool_cond — the
         * truthiness removal), so C `&&`/`||` is THE form; the value-
         * returning arm below is a tombstone. */
        if (n->op == VELO_TOK_KW_AND || n->op == VELO_TOK_KW_OR) {
            /* Both bool -> C `&&`/`||` (result 0/1, a bool). */
            if (ctype_of(n->a) == CT_BOOL && ctype_of(n->b) == CT_BOOL) {
                return native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
            /* (The value-returning arm died with the truthiness removal —
             * operands are bool by the checker; anything else was already
             * rejected there.) */
            return false;
        }
        if ((n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) &&
            expr_is_none_typed(n->a) && expr_is_none_typed(n->b)) {
            /* a constant: lower_binary_none_none */
            return none_operand_ok(cg, mod, n->a) &&
                   none_operand_ok(cg, mod, n->b);
        }
        if ((n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) &&
            binary_is_optional_eq(n)) {
            /* `T | None` equality (lower_binary_opt_eq): each side an
             * optional, None, or a payload value the record wraps. */
            return native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* Membership `x in c`: native for every container the C backend has a
         * concrete type for AND can compare by value — a str (substring), a
         * Set[int] and a List whose element is an int/bool (both are the
         * int64-slot `list_i64` that `velo_cgset_contains` scans with `==`), a
         * List[str] (scanned by VALUE with velo_cglist_str_contains; a
         * Set[str] probes its keyed index), and a
         * Dict[str,_] / Dict[int,_] (key lookup). CT_LIST_I64 is the ctype of
         * EVERY slot-storable list (List[float]/List[struct] too); the
         * int-slot cgset_contains is a raw int64 compare, so a FLOAT element
         * routes to velo_cgset_f64_contains instead (a per-value DOUBLE
         * compare via slot_to_f64 — the raw scan would be bit-equality and
         * diverge from the VM's IEEE on -0.0/NaN, the dict f64-== posture),
         * while a struct / nested-container element would emit a wrong (or
         * uncompilable) scan and declines here, falling to the VM.
         * Set[int]/Set[str] and the Dict kinds are already element/key-
         * constrained by their ctype. */
        if (n->op == VELO_TOK_KW_IN) {
            cg_ctype_t cb = ctype_of(n->b);
            cg_ctype_t elem = container_elem_ctype(n->b);
            bool ok =
                cb == CT_STRING || cb == CT_SET_I64 || cb == CT_SET_STR ||
                cb == CT_SET_STRUCT || cb == CT_DICT_SI || cb == CT_DICT_II ||
                cb == CT_DICT_STRUCT || cb == CT_SHARED ||
                (cb == CT_LIST_I64 &&
                 (elem == CT_INT || elem == CT_BOOL || elem == CT_STRING ||
                  elem == CT_FLOAT)) ||
                /* `@flags` enum membership -> velo_cg_flags_in (the checker
                 * admits an enum RHS only for a same-enum flags pair). */
                (cb == CT_ENUM && ctype_of(n->a) == CT_ENUM);
            if (cb == CT_SHARED && n->b->rtype != NULL &&
                n->b->rtype->kind == VELO_LT_SHARED_LIST) {
                return CG_CHECKER_BELT(n, "the checker refuses `in` on a "
                                          "shared List");
            }
            return ok && native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* ELEMENTWISE TENSOR ARITHMETIC — `a + b`, `a - b`,
         * `a * b`, `a / b` into a NEW block, with ONE operand allowed to be a
         * BROADCAST SCALAR. The token->kernel map is the ONE copy
         * `velo_ast_tensor_binop`, the same one the VM compiler and the
         * emitter read, so the three cannot disagree about what `-` means. */
        if (velo_ast_tensor_binop(n->op) >= 0 &&
            (ctype_of(n->a) == CT_ARRAY || ctype_of(n->b) == CT_ARRAY)) {
            cg_ctype_t other =
                ctype_of(n->a) == CT_ARRAY ? ctype_of(n->b) : ctype_of(n->a);
            if (n->rtype == NULL || n->rtype->kind != VELO_LT_ARRAY ||
                n->rtype->ndim == 0 || n->rtype->ndim > VELO_TENSOR_MAX_RANK) {
                /* project_type's OOM-degraded descriptor, refused in the same
                 * place both backends refuse it — the reshape arm's rule. */
                return CG_DECLINE(n, "a tensor operator has no recorded shape");
            }
            if (other != CT_ARRAY && other != CT_INT && other != CT_FLOAT &&
                other != CT_BOOL) {
                /* The checker refuses this already; the gate says so anyway
                 * rather than handing the emitter an operand it has no arm
                 * for — the gate/emitter agreement rule (CLAUDE.md). A `bool`
                 * scalar is admitted here too: the emitter's
                 * `(int64_t)`/`(double)` cast converts it exactly like any
                 * other native C `bool` value, no separate arm needed. */
                /* Checker twin: typecheck_expr.c:623 check_tensor_scalar. */
                return CG_CHECKER_BELT(
                    n, "a tensor operator's other operand is not a number "
                       "(checker: check_tensor_scalar)");
            }
            return native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* String `+` (concat), `==`/`!=` (byte compare) and ordering
         * `< <= > >=` (byte-lexicographic via velo_cgstr_cmp): both operands
         * must be native strings. */
        if (n->op == VELO_TOK_PLUS || n->op == VELO_TOK_EQ ||
            n->op == VELO_TOK_NE || n->op == VELO_TOK_LT ||
            n->op == VELO_TOK_LE || n->op == VELO_TOK_GT ||
            n->op == VELO_TOK_GE) {
            if (ctype_of(n->a) == CT_STRING && ctype_of(n->b) == CT_STRING) {
                return native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
        }
        if (n->op == VELO_TOK_STAR &&
            ((ctype_of(n->a) == CT_STRING && ctype_of(n->b) == CT_INT) ||
             (ctype_of(n->a) == CT_INT && ctype_of(n->b) == CT_STRING))) {
            return native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* Enum `==`/`!=` -> a plain C enum comparison. The checker now rejects
         * an enum against anything but the SAME enum (a cross-enum or
         * enum-vs-number
         * `==` is a type error — eq_comparable), so both operands here are the
         * identical enum; the sdecl-equality check is a defensive restatement
         * of that invariant (an unequal pair would never reach codegen).
         * Ordering `< <= > >=` of one non-`@flags` enum (enum_ordered_pair,
         * the checker's) is the same plain C comparison of the values. */
        if (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE ||
            n->op == VELO_TOK_LT || n->op == VELO_TOK_LE ||
            n->op == VELO_TOK_GT || n->op == VELO_TOK_GE) {
            if (ctype_of(n->a) == CT_ENUM && ctype_of(n->b) == CT_ENUM &&
                n->a->rtype->sdecl == n->b->rtype->sdecl) {
                return native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
        }
        /* Container `==`/`!=` -> a structural compare helper, for the
         * int64-slot containers the backend represents: a
         * List[int]/List[bool]/List[enum] (velo_cglist_i64_eq, element-wise —
         * an enum element's slot value IS its value equality), a
         * List[float] (velo_cglist_f64_eq), a List[str] (velo_cglist_str_eq,
         * element-wise by string VALUE — ORDER-dependent), a Set[int]
         * (velo_cgset_eq), a Set[str] (velo_cgset_str_eq, same-size + value
         * membership), and a Dict (velo_cgdict[_ii][_str]_eq — same length,
         * every key present with an equal value; str values compared by value).
         * The dict VALUE must be int/bool/enum (slot compare), str
         * (velo_cgstr_eq), or FLOAT (velo_cgdict[_ii]_f64_eq — a per-value
         * DOUBLE compare; the raw slot compare would be bit-equality and
         * diverge from the VM's IEEE on -0.0/NaN). A tuple /
         * nested-or-struct element still declines to the VM. */
        if (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) {
            cg_ctype_t ct = ctype_of(n->a);
            /* Per-shape tuple ==: both sides the SAME shape (structural type
             * identity), AND every position comparable. The shape check used
             * to be the whole admission, on the ground that every admissible
             * position was a scalar/enum/str — which stopped being true when a
             * STRUCT position was admitted to the shape. It is not enough on
             * its own: two identical shapes holding a struct pass the identity
             * test, and the `_eq` emitter's fallback arm would compare
             * POINTERS. tuple_position_eq_ok is the ONE answer this and that
             * emitter share (the emitter skips `_eq` for a shape it refuses),
             * so the gate and the emitter cannot drift apart on it. */
            if (ct == CT_TUPLE) {
                if (!tuple_shape_eq_ok(n->a->rtype)) {
                    /* tuple_shape_eq_ok is false either for "no shape"
                     * (unreachable: ctype_of_type only answers CT_TUPLE for
                     * one that has positions) or a position that is not
                     * natively comparable — a gate that cannot say why it
                     * refused is the one you interrogate most (CLAUDE.md), so
                     * this stays ONE named decline rather than splitting on a
                     * distinction that cannot occur. */
                    return CG_DECLINE(n, "'==' on a tuple whose shape has no "
                                         "position, or a position that is "
                                         "not natively comparable");
                }
                return ctype_of(n->b) == CT_TUPLE &&
                       velo_lang_type_eq(n->a->rtype, n->b->rtype) &&
                       native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
            if ((ct == CT_SET_STRUCT || ct == CT_DICT_STRUCT) &&
                keyed_composite_type(keyed_key_type(n->a))) {
                /* A composite-keyed Set / Dict: the family's `eq` helper,
                 * a Dict's value compared as a slot, a str or a float
                 * (lower_binary_container_eq). */
                cg_ctype_t vct = container_elem_ctype(n->a);
                if (ct == CT_DICT_STRUCT && vct != CT_INT && vct != CT_BOOL &&
                    vct != CT_ENUM && vct != CT_STRING && vct != CT_FLOAT) {
                    return CG_DECLINE(n, "'==' on a tuple-keyed Dict whose "
                                         "value is not a scalar or a str");
                }
                return ctype_of(n->b) == ct &&
                       velo_lang_type_eq(n->a->rtype, n->b->rtype) &&
                       native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
            if (ct == CT_SET_I64 || ct == CT_SET_STR) {
                /* A Set's element is always a scalar/str (unhashable
                 * anything else is checker-rejected before codegen ever
                 * sees it), so there is no per-element shape to validate —
                 * unlike List/Dict below, which admit a nested container or
                 * tuple VALUE and so need container_value_eq_ok's recursive
                 * check. */
                return native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
            /* Tuple positions and nested List/Dict:
             * a List/Dict whose ELEMENT is itself natively comparable —
             * scalar/str/float directly, a TUPLE shape whose every position
             * is (tuple_shape_eq_ok), or a List/Dict recursing into this
             * SAME rule to any depth (container_value_eq_ok is the one
             * predicate all three cases, and both backends' emitters,
             * share — see its own doc). The element-wise compare the
             * emitter generates for a tuple/nested-container element calls
             * the per-shape helper that check's own recursive step gates
             * the EMISSION of (emit_native_tuple_typedefs /
             * emit_native_nested_container_eq), so a gate admission always
             * has a helper to call. */
            if (ct == CT_LIST_I64 || ct == CT_DICT_SI || ct == CT_DICT_II) {
                const struct velo_lang_type *et =
                    container_elem_type_of(tsubst_resolve(n->a->rtype));
                if (!container_value_eq_ok(et)) {
                    return CG_DECLINE(
                        n, "'==' on a container whose element is not "
                           "natively comparable (a struct/protocol/sum, or a "
                           "nested shape with such a position)");
                }
                return ctype_of(n->b) == ct &&
                       velo_lang_type_eq(n->a->rtype, n->b->rtype) &&
                       native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
        }
        /* Fallible division `/ // %` -> a checked native helper. `/` (true
         * division) is always float and takes any scalar operands. A float `//`
         * is handled by its own arm below (floor helper); a float `%` has
         * its own arm below. The whole program is marked fallible
         * so the error latch is threaded. */
        if (n->op == VELO_TOK_SLASH) {
            return ct_is_scalar(ctype_of(n->a)) &&
                   ct_is_scalar(ctype_of(n->b)) &&
                   native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* Float exponentiation `**` (a float base or exponent) -> C pow(),
         * infallible (nan/inf like the interpreter, no fault). An int `**`
         * (both int-like) stays the checked integer-power helper below. */
        if (n->op == VELO_TOK_STARSTAR &&
            (ctype_of(n->a) == CT_FLOAT || ctype_of(n->b) == CT_FLOAT)) {
            return ct_is_scalar(ctype_of(n->a)) &&
                   ct_is_scalar(ctype_of(n->b)) &&
                   native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* Float floor-division `//` (a float operand) -> floor(a / b) via a
         * checked helper (fallible: a zero divisor faults, matching the
         * interpreter), and a float `%` -> velo_cgmod_f the same way. An int
         * `//` / `%` (both int-like) stays velo_cgfloordiv_i / velo_cgmod_i
         * below. */
        if ((n->op == VELO_TOK_SLASHSLASH || n->op == VELO_TOK_PERCENT) &&
            (ctype_of(n->a) == CT_FLOAT || ctype_of(n->b) == CT_FLOAT)) {
            return ct_is_scalar(ctype_of(n->a)) &&
                   ct_is_scalar(ctype_of(n->b)) &&
                   native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* Int ops: `//` `%` `**` (fallible: zero divisor / negative exponent),
         * the shifts `<<` `>>` (fallible: amount out of [0,63]), and the
         * bitwise `& | ^` (infallible). Each operand must be int-like (int or
         * bool — a bool is 0/1, C promotes it to int in the emitted op). A
         * float operand is a checker error for `&`/shifts; a float
         * `**`/`//`/`%` was already handled above. */
        if (n->op == VELO_TOK_SLASHSLASH || n->op == VELO_TOK_PERCENT ||
            n->op == VELO_TOK_STARSTAR || n->op == VELO_TOK_SHL ||
            n->op == VELO_TOK_SHR || n->op == VELO_TOK_AMP ||
            n->op == VELO_TOK_PIPE || n->op == VELO_TOK_CARET) {
            /* `|`/`&`/`^` on a `@flags` enum pair (checker-guaranteed same
             * enum) -> the same plain C infix; a C enum is an integer type,
             * and assigning the int result back into the enum type is a
             * standard C11 conversion. */
            if ((n->op == VELO_TOK_AMP || n->op == VELO_TOK_PIPE ||
                 n->op == VELO_TOK_CARET) &&
                ctype_of(n->a) == CT_ENUM && ctype_of(n->b) == CT_ENUM) {
                return native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
            return ct_is_int_like(ctype_of(n->a)) &&
                   ct_is_int_like(ctype_of(n->b)) &&
                   native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* `struct == None` / `!= None` -> a NULL check. (A struct value equals
         * None iff it IS None, i.e. a NULL pointer — matching values_equal.)
         * `struct == struct` of the SAME type -> a C pointer compare, which IS
         * the identity semantics all three backends now define (an alias is
         * equal, distinct constructions are not). The `sdecl` guard below is
         * load-bearing: the checker DOES accept cross-type `==` (it types any
         * operands as bool), so without the guard we would emit `(a == b)` on
         * `struct A *` vs `struct B *`, a C type error. A cross-type compare is
         * instead rejected by the native-only backend (the interpreters still
         * evaluate it to the same identity `false`). */
        if (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) {
            bool a_none = n->a->kind == VELO_AST_NONE;
            bool b_none = n->b->kind == VELO_AST_NONE;
            if (ctype_of(n->a) == CT_STRUCT && b_none) {
                return native_expr_ok(cg, mod, n->a);
            }
            if (a_none && ctype_of(n->b) == CT_STRUCT) {
                return native_expr_ok(cg, mod, n->b);
            }
            /* `sum == None` / `protocol == None` -> a NULL check on the
             * velo_cgproto's obj, the same convention velo_cgproto_copy reads.
             * Admitted for the same reason as the struct case above, and needed
             * for the same reason: a native program can now HOLD a None sum
             * (lower_native_expr_to emits the None cgproto), so without this it
             * could construct one and then have no native way to test for it.
             */
            if (ct_is_cgproto(ctype_of(n->a)) && b_none) {
                return native_expr_ok(cg, mod, n->a);
            }
            if (a_none && ct_is_cgproto(ctype_of(n->b))) {
                return native_expr_ok(cg, mod, n->b);
            }
            /* A STRUCTURAL sum `==` (every variant has `__eq__`): the
             * per-sum helper over the variants' plain `__eq__`s. */
            const velo_ast_node_t *eq_sum = binary_sum_eq_decl(n);
            if (eq_sum != NULL) {
                return sum_eq_lowers(cg, eq_sum, n) &&
                       native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
            if (ctype_of(n->a) == CT_STRUCT && ctype_of(n->b) == CT_STRUCT &&
                n->a->rtype != NULL && n->b->rtype != NULL &&
                n->a->rtype->sdecl == n->b->rtype->sdecl) {
                return native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
            /* SAME-SUM `x == y` of a sum none of whose variants declares
             * `__eq__` (the structural form took the arm above): REFERENCE
             * IDENTITY on both backends, so the native form is the exact
             * {tag, obj} pair compare. The checker admits only
             * identical sum types on both sides. PROTOCOL == is the same
             * {tag, obj} shape and the same VM identity semantics — the
             * shared predicate takes ct_is_cgproto now (the tier-2
             * widening), so both lower here; a CROSS-protocol or
             * sum-vs-protocol pair still declines via the same-sdecl
             * guard. */
            if (binary_is_same_sum_ident_eq(n)) {
                return native_expr_ok(cg, mod, n->a) &&
                       native_expr_ok(cg, mod, n->b);
            }
        }
        /* Otherwise both operands must be scalar (arithmetic/ordering require
         * numbers; a non-scalar `==` other than the struct/None cases above
         * falls to the boxed backend). */
        return native_binop(n->op) != NULL && ct_is_scalar(ctype_of(n->a)) &&
               ct_is_scalar(ctype_of(n->b)) && native_expr_ok(cg, mod, n->a) &&
               native_expr_ok(cg, mod, n->b);
    case VELO_AST_UNARY:
        /* Unary `~` (bitwise not) is int-only; `-` (a number) takes a
         * scalar; `not` takes a BOOL (bool-only since the truthiness
         * removal). */
        if (n->op == VELO_TOK_TILDE) {
            /* A `@flags` enum operand lowers to the BOUNDED complement
             * (mask & ~f) — the emitter reads the mask off the enum decl. */
            return (ct_is_int_like(ctype_of(n->a)) ||
                    ctype_of(n->a) == CT_ENUM) &&
                   native_expr_ok(cg, mod, n->a);
        }
        /* `not` negates a BOOL. */
        if (n->op == VELO_TOK_KW_NOT) {
            return ctype_of(n->a) == CT_BOOL && native_expr_ok(cg, mod, n->a);
        }
        return (n->op == VELO_TOK_MINUS || n->op == VELO_TOK_PLUS) &&
               ct_is_scalar(ctype_of(n->a)) && native_expr_ok(cg, mod, n->a);
    case VELO_AST_ATTR:
        /* A module-function value `m.f` -> a closure over the module task's
         * thunk; like the bare task-as-value IDENT, the task's signature
         * must lower through the typed function-value ABI (any other shape
         * refuses native by name, not miscompiles). The gate and the emitter
         * resolve the same decl via module_value_task_decl.
         */
        {
            const velo_ast_node_t *mvt = module_value_task_decl(cg, mod, n);
            if (mvt != NULL) {
                const char *why = task_value_decline_reason(cg, n, mvt);
                if (why != NULL) {
                    return CG_DECLINE(n, why);
                }
                return true;
            }
        }
        /* An enum member `Color.RED` folds to a C enum constant (the checker
         * tagged aux) — native, no receiver to evaluate. The emitter names it
         * through the enum's DECLARATION, so the gate must agree that the
         * declaration is reachable from here: gate and emitter disagreeing is
         * how the emitter walks into uninitialised state. */
        if (n->aux == VELO_AST_ATTR_ENUM_MEMBER) {
            return enum_member_edecl(cg, mod, n) != NULL;
        }
        /* Reflection `<taskname>.__flags__ / __name__ / __doc__` folds to a
         * compile-time constant (an int, or an arena string). */
        if (n->aux == VELO_AST_REFLECT_FLAGS ||
            n->aux == VELO_AST_REFLECT_NAME ||
            n->aux == VELO_AST_REFLECT_DESCRIPTION) {
            return true;
        }
        /* `recv.field` — a concrete struct-field read (aux >= 0 is the resolved
         * field index; aux < 0 is reflection -> boxed). A re-usable receiver
         * (an ident, a field read, a deterministic fallible index like
         * `pts[0]`) is NULL-checked by a double-read — safe to evaluate twice.
         * A receiver that CANNOT be re-evaluated (a call result,
         * `c.unwrap().x`) is instead single-evaluated through velo_cgnullchk;
         * the emitter picks the form by node_has_call, so both are lowerable.
         */
        return n->aux >= 0 && expr_struct(n->a) != NULL &&
               native_expr_ok(cg, mod, n->a);
    case VELO_AST_LAMBDA: {
        /* A closure of any lowerable signature: its function
         * type passes fn_type_native (every parameter and the return lower,
         * the signature is registered), its body lowers, and every captured
         * local's type lowers (each lives in the env struct at its own C
         * type). THE NAMED PREDICATES are the emitter's too
         * (emit_closure_helpers spells the same types from the same reads). */
        if (lambda_index(cg, n) < 0) {
            return CG_DECLINE(n, "a lambda inside an enum or protocol "
                                 "method body, or a generic struct's "
                                 "template, is not registered natively");
        }
        const char *lam_why = fn_type_decline(
            cg, n->rtype,
            "the lambda's function type does not lower natively (a "
            "parameter or return that is not a native value type, a "
            "fallible or None return, or a signature the registry "
            "does not hold)");
        if (lam_why != NULL) {
            return CG_DECLINE(n, lam_why);
        }
        /* A comprehension in the body is built ahead of the `return` that
         * reads it (emit_closure_helpers), as a bound statement builds
         * one: the hoists the body holds are vetted, then read as hoisted. */
        const velo_ast_node_t *hs[CG_MAX_COMP_HOISTS];
        const velo_ast_node_t *body = n->a;
        int nh = cg_comp_hoists(&body, 1, hs);
        if (nh < 0) {
            return CG_DECLINE(n, "a comprehension in the lambda's body "
                                 "cannot be built ahead of it");
        }
        if (!cg_comp_hoists_ok(cg, mod, hs, nh)) {
            return false;
        }
        int mark = cg_gate_comp_hoists_push(hs, nh);
        g_gate_lambda_depth++;
        /* A forwarding lambda whose task parks has no plain body: a call
         * through its value spawns the task (its spawn entry), so its body
         * stands for the spawn's arguments, which the dispatch gate vets at
         * every call (fnval_async_dispatch_ok). */
        bool fwd = fnval_spawn_id(cg, lambda_index(cg, n), -1) != 0;
        if (fwd && fnval_unit_is_separate(cg)) {
            g_gate_lambda_depth--;
            cg_gate_comp_hoists_pop(mark);
            return CG_DECLINE(n, "a lambda whose call can wait is made in a "
                                 "library or module unit (a spawn entry is "
                                 "numbered per unit, so its record cannot "
                                 "cross into another)");
        }
        bool body_ok = fwd || native_expr_ok(cg, mod, n->a);
        g_gate_lambda_depth--;
        cg_gate_comp_hoists_pop(mark);
        if (!body_ok) {
            return CG_DECLINE(n, "the lambda's body does not lower natively");
        }
        /* The captures are the plan's (capture_plan.h): each
         * one's type is the checker's stamp on the read that captures it. */
        const velo_lang_capture_set_t *cs = cg_lambda_caps(cg, n);
        if (cs == NULL) {
            return CG_DECLINE(n, "the capture plan has no entry for the "
                                 "lambda");
        }
        for (uint32_t c = 0; c < cs->count; c++) {
            const struct velo_lang_type *ct = tsubst_resolve(cs->caps[c].type);
            cg_ctype_t cct = ctype_of_type(ct);
            if (!ct_is_native(cct) || cct == CT_VOID || cct == CT_OTHER ||
                cct == CT_ERRUNION) {
                return CG_DECLINE(n, "a local the lambda captures has a type "
                                     "that does not lower natively");
            }
            const char *cap_why =
                cct == CT_FUNC
                    ? fn_type_decline(cg, ct,
                                      "a function value the lambda captures "
                                      "has a signature that does not lower "
                                      "natively")
                    : NULL;
            if (cap_why != NULL) {
                return CG_DECLINE(n, cap_why);
            }
        }
        return true;
    }
    case VELO_AST_CALL: {
        bool handled;
        bool ok = native_call_builtin_ok(cg, mod, n, &handled);
        if (handled) {
            return ok;
        }
        /* Only calls to user tasks (all native here). */
        if (!call_is_user_task(n)) {
            return false;
        }
        {
            /* THE ENTRY is emitted as a runnable task, not a callable function,
             * so a call to it cannot lower. Resolved, not name-matched: an
             * imported module's `main` is an ordinary task and IS callable. */
            const velo_ast_node_t *mc = callee_task_decl(cg, mod, n);
            if (mc != NULL && is_main_task(mc)) {
                return false;
            }
        }
        /* Resolve the call against the callee: keyword arguments are reordered
         * and omitted params take their (native) defaults, giving a positional
         * argument list. *args / **kwargs are not native. A dotted module call
         * (`m.f(x)`) resolves the same way, so it lowers exactly as a flat one.
         */
        {
            const velo_ast_node_t *decl = callee_task_decl(cg, mod, n);
            if (decl == NULL) {
                return false;
            }
            if (decl->b == NULL && extern_out_list_declines(decl)) {
                return CG_DECLINE(n, "an '@extern' out-parameter result whose "
                                     "values share one type does not lower "
                                     "natively (the shape is a list, not a "
                                     "by-value tuple)");
            }
            {
                /* THE S5->S7 FENCE (scheduler-scale), half
                 * lifted by S7a: a NORETURN call is fire-and-forget — no
                 * park — so it lowers (the velo_extnrt_ wrapper over the
                 * core dispatch primitive), scalars, handles, deep-copied
                 * str arguments (S7b-3) and — S7b-3 residue — a native
                 * (transparent) @extern struct argument, packed
                 * field-by-field into the arg block's own embedded
                 * C-layout member and never written back (fire-and-forget
                 * has no caller to hand a mutation to — see
                 * noreturn_extern_signature_ok's doc). A COMPLEX call is a
                 * PARK POINT the VM already dispatches
                 * (S6b) — an un-fenced C backend would call the symbol
                 * INLINE, the silent backend-divergence class — so it
                 * stays declined until S7b's park arm lands, lifted in
                 * that same commit (the fence rule). */
                velo_lang_meta_extern_t rext;
                if (decl->b == NULL &&
                    velo_lang_meta_extern(decl, &rext, NULL) == VELO_SUCCESS &&
                    rext.runtime != VELO_LANG_EXTERN_RT_INLINE) {
                    if (rext.runtime == VELO_LANG_EXTERN_RT_COMPLEX) {
                        /* S7b LIFTED the fence for the BINDING shape
                         * (`v = call(...)`), and GIR1 for the bare
                         * `-> None` STATEMENT (the mainloop shape) —
                         * both short-circuit at the statement gates
                         * (call_to_async_ok / the EXPR_STMT arm) and
                         * never reach here. What still arrives is every
                         * OTHER position — a nested expression, a
                         * value-returning bare statement — the remaining
                         * non-admitted surface. */
                        return CG_DECLINE(
                            n, "a runtime=\"complex\" '@extern' call "
                               "lowers only as a binding (`v = call(...)`) "
                               "or a bare `-> None` statement — this "
                               "position stays on the VM");
                    }
                    /* Each argument as the recorded plan
                     * resolved it -- the same answer the velo_extnrt_
                     * emitter and noreturn_extern_signature_ok read. */
                    const velo_lang_extern_decl_plan_t *rdp =
                        cg_extplan(cg, decl);
                    for (uint8_t c = 0; rdp != NULL && c < rdp->nslots; c++) {
                        velo_extern_ctype_t k = rdp->slots[c].kind;
                        if (k == VELO_EXTERN_STR) {
                            /* S7b-3: LIFTED — the native wrapper now
                             * deep-copies too (velo__extern_strdup, kept
                             * forever, the VM's owned_strs posture). */
                            continue;
                        }
                        if (k == VELO_EXTERN_STR_ARRAY) {
                            /* T-CAP b's review Blocker 3: the call gate
                             * admitted what noreturn_extern_signature_ok
                             * refuses — the wrapper was skipped and the
                             * call named an undeclared velo_extnrt_
                             * symbol. The gate/emitter drift class,
                             * closed the decline-first way. */
                            return CG_DECLINE(
                                n, "a List[str] argument to a "
                                   "runtime=\"noreturn\" '@extern' does "
                                   "not lower yet (the VM runs it)");
                        }
                        if (velo_lang_extern_ctype_c_name(k) == NULL &&
                            k != VELO_EXTERN_HANDLE &&
                            k != VELO_EXTERN_STRUCT_PTR) {
                            /* Unreachable under the checker's contract
                             * (extern_boundary_ok, typecheck_decl_extern.c,
                             * admits only a boundary
                             * scalar or a declared @extern struct here) —
                             * named anyway, per the gate rule: a decline
                             * with no message is the thing interrogated
                             * most and answers least. */
                            return CG_CHECKER_BELT(
                                n, "an '@extern' parameter type resolves to "
                                   "neither a boundary scalar nor a declared "
                                   "struct (checker: extern_boundary_ok)");
                        }
                        /* A handle (a body-less @extern struct, flag set)
                         * is a raw C-owned pointer — fine. A native
                         * (transparent) struct — S7b-3 residue — is fine
                         * too: the wrapper packs it field-by-field into
                         * the arg block's embedded C-layout member
                         * (emit_extern_nrt_wrappers), and a fire-and-forget
                         * dispatch never writes it back, so there is
                         * nothing left to refuse. */
                    }
                    /* noreturn over scalars/handles/native structs:
                     * ADMITTED — the emitter's velo_extnrt_ arm packs
                     * every one of these shapes. */
                }
            }
            /* A PARKING `@native` row has no plain symbol
             * EITHER, and for a reason task_emits_plain_fn structurally
             * cannot see: that predicate reads the DECLARATION, and a
             * `@native` declaration is body-less, so nothing in it is async
             * and it answers "yes, there is a callable". The truth is in the
             * REGISTRY ROW, whose `cname` is NULL for every parking kind
             * (native.c) because both backends emit a bespoke park instead.
             * The emitter read that NULL and handed it to cx_text -> strlen:
             * `match handshake_tls(c):` SEGFAULTED the C backend rather than
             * declining (the gate/emitter drift class, in its loudest form).
             *
             * Keyed on tls_park_kind_of — THE SAME PREDICATE THE EMITTER
             * DISPATCHES ON — so an admitted call is exactly one the emitter
             * has an arm for. The ADMITTED park positions short-circuit
             * before ever reaching here: a `x = <op>(...)` binding at the
             * LET/ASSIGN gate arms, and a `match <op>(...)` SUBJECT at the
             * two match gates (match_subject_park_kind), both of which are
             * lowered by emit_async_tls_park. What arrives HERE is a
             * position the park hoist did not bind (a generator's subject, a
             * statement it refused), so it declines, by name. */
            if (tls_park_kind_of(cg, mod, n) != VELO_NAT_PARK_NONE) {
                return CG_DECLINE(
                    n, "a parking `tls` operation has no plain C symbol — it "
                       "lowers only as a park: bind it (`x = <op>(...)`) or "
                       "`match` it directly, then use the result here");
            }
            /* A task lowered as a state-machine run_fn is not a callable
             * function — a NESTED synchronous call to it has no symbol to
             * resolve, so it declines here. A ROOT-position call (a LET /
             * plain-ASSIGN RHS) to an ASYNC callee is the sync-call-to-async
             * ruling's shape and is admitted by the statement gates via
             * call_to_async_ok, lowering as spawn + immediate await.
             *
             * Keyed on task_emits_plain_fn — THE SAME PREDICATE THE EMITTER
             * READS, which is the entire safety argument here. A call admitted
             * by one rule while the emitter writes symbols by another is
             * uncompilable C, and that is how this shape started: gating on
             * task_is_async_eff let a plain task that was both spawned and
             * called emit `velo_user_twice(...)` against a program defining
             * only `velo_user_twice_run`.
             *
             * Fencing on task_needs_async_lowering instead would decline more
             * than needed. The emit dispatch writes both symbols for a
             * spawned-but-sync task, so the question a call site asks — "does a
             * plain symbol exist" — is its own predicate and implies nothing
             * about the run_fn. */
            if (!task_emits_plain_fn(cg, decl)) {
                if (cg_gate_in_lambda_body()) {
                    /* A lambda whose body can wait lowers as a spawn of
                     * the task it forwards to (lambda_forward_call); any
                     * other body that waits has no state machine. */
                    return CG_DECLINE(
                        n, "a lambda body calls a task that lowers only as "
                           "a state-machine run_fn (a parking callee): a "
                           "lambda whose body can wait lowers natively only "
                           "as one call of a task taking each of its "
                           "parameters once, as a bare name");
                }
                return CG_DECLINE(n, "the callee has no plain symbol (it "
                                     "lowers only as a state-machine run_fn)");
            }
            velo_bind_result_t res;
            char errbuf[128];
            const velo_ast_node_t *at;
            if (velo_ast_bind_call(n, decl, 0, VELO_AST_BIND_MAX, &res, errbuf,
                                   sizeof errbuf, &at) != 0) {
                return false;
            }
            /* *args: T -> List[T] of the extra positionals; **kwargs: T ->
             * Dict[str,T] of the extra keyword values. The element/value type
             * must be slot-storable; each extra arg is native (the checker
             * already validated it is assignable to T, incl. int->float
             * widening — the store handles the widening). */
            if (res.vararg_param != NULL) {
                if (!ct_slot_storable(
                        annotation_ctype(cg, res.vararg_param->a))) {
                    return false;
                }
                for (int e = 0; e < res.nextra_pos; e++) {
                    if (!native_expr_ok(cg, mod, res.extra_pos[e])) {
                        return false;
                    }
                }
            }
            if (res.kwargs_param != NULL) {
                if (!ct_slot_storable(
                        annotation_ctype(cg, res.kwargs_param->a))) {
                    return false;
                }
                for (int e = 0; e < res.nextra_kw; e++) {
                    if (!native_expr_ok(cg, mod, res.extra_kw[e]->a)) {
                        return false;
                    }
                }
            }
            for (int i = 0; i < res.nfixed; i++) {
                /* An `@extern` OUT parameter's slot is NULL — no call-site
                 * argument to gate (the C callee writes through it). This
                 * guard is LOAD-BEARING, not a belt: out-param externs lower
                 * now, so nothing refuses the program before this walk. (It
                 * said otherwise while both backends still declined.) Only a
                 * program that declares `main` BEFORE the extern reaches it —
                 * which is why extern_out_multi_and_bare is written that way.
                 */
                if (res.fixed[i] == NULL) {
                    continue;
                }
                const velo_lang_extern_decl_plan_t *edp = cg_extplan(cg, decl);
                if (edp != NULL && !edp->coroutine &&
                    (size_t)i < edp->nparams &&
                    velo_lang_extern_plan_param(edp, (size_t)i)->kind ==
                        VELO_EXTERN_EMIT_FN) {
                    /* An Emit pair (GI 7a): the emitter DESTRUCTURES the
                     * written literal into the (stub, envelope) C pair —
                     * a computed pair value would double-evaluate, so
                     * only the literal shape lowers. Gate and emitter
                     * land in this same commit (the fence rule). */
                    const velo_ast_node_t *ea = res.fixed[i];
                    if (ea->kind != VELO_AST_TUPLE || ea->items.count != 2 ||
                        !native_expr_ok(cg, mod, ea->items.items[0]) ||
                        !native_expr_ok(cg, mod, ea->items.items[1])) {
                        return CG_DECLINE(
                            n, "an Emit argument lowers only as a written "
                               "(chan, value) pair literal");
                    }
                    continue;
                }
                /* Reader 2: the GATE half of the eager call must ask about the
                 * same expression IN THE SAME MODULE the emitter will lower it
                 * in, or it reasons about a different program. Gating a
                 * callee's default in the CALLER's module over-declined every
                 * lib default naming a lib-local helper the app never declares
                 * — safe, but the over-decline class examples_lower_natively
                 * exists to catch. */
                const velo_ast_node_t *gprm =
                    (size_t)i < decl->items.count ? decl->items.items[i] : NULL;
                const char *fn_why =
                    gprm != NULL
                        ? fn_value_slot_decline(
                              cg, param_type(gprm), res.fixed[i],
                              "a function value is passed to a parameter of a "
                              "wider function type (no adapter is lowered for "
                              "it yet)")
                        : NULL;
                if (fn_why != NULL) {
                    return CG_DECLINE(n, fn_why);
                }
                if (!native_expr_ok(
                        cg, bound_arg_mod(gprm, res.fixed[i], decl, mod),
                        res.fixed[i])) {
                    return false;
                }
                /* An `any` parameter is a velo_cgproto tagged pointer, so it
                 * only accepts a struct (wrapped at the call site) or another
                 * any (forwarded) — the checker lets `any` accept anything, so
                 * a non-struct into an any param must box. */
                if ((size_t)i < decl->items.count &&
                    param_ctype(cg, decl->items.items[i]) == CT_SUM) {
                    cg_ctype_t act = ctype_of(res.fixed[i]);
                    /* A None literal is the third accepted form: it lowers
                     * through lower_native_expr_to into the None cgproto, the
                     * same as into a LET or a return. It has to be spelled out
                     * because a None node's own ctype is neither of the two
                     * above. Without it a `probe(None)` into a SUM param
                     * declined while the identical call into a PROTOCOL param
                     * lowered — an asymmetry in the gate only, since the
                     * emitter always handled both. */
                    if (act != CT_STRUCT && act != CT_SUM &&
                        res.fixed[i]->kind != VELO_AST_NONE) {
                        return false;
                    }
                }
            }
            return true;
        }
    }
    case VELO_AST_SET: {
        /* A set literal — every element matches the set's own element ctype
         * (dedups at emit: by int64 slot for an integer-valued element —
         * int/bool/enum/char — by string VALUE for str). The set's ctype
         * constrains the element, so the pairing cannot mix. */
        cg_ctype_t ect;
        if (ctype_of(n) == CT_SET_I64 || ctype_of(n) == CT_SET_STRUCT) {
            /* int / bool / enum / char; a struct deduped by value via
             * __eq__, or a composite key */
            ect = container_elem_ctype(n);
        } else if (ctype_of(n) == CT_SET_STR) {
            ect = CT_STRING;
        } else {
            return false; /* a boxed set kind (set[float]) */
        }
        for (size_t i = 0; i < n->items.count; i++) {
            if (keyed_arg_ctype(n, n->items.items[i]) != ect ||
                !native_expr_ok(cg, mod, n->items.items[i])) {
                return false;
            }
        }
        return true;
    }
    case VELO_AST_TUPLE:
    case VELO_AST_LIST:
        /* A HETEROGENEOUS tuple literal builds the per-shape by-value struct:
         * each element must be native and match ITS POSITION's ctype (an int
         * in a float position widens; a struct/None position widens into a
         * sum/protocol slot — both mirroring the emitter's
         * lower_native_expr_to, the ONE coercion point that already performs
         * them for every other slot: LET/assign, return, a struct-literal
         * field, a call/spawn argument, an await/select result. This gate
         * was the one caller that never let a struct/None position through
         * to it — LG-S5). A uniform tuple shares the list body below. */
        if (n->kind == VELO_AST_TUPLE && ctype_of(n) == CT_TUPLE) {
            if (n->rtype == NULL || n->rtype->nelems != n->items.count) {
                return false;
            }
            for (size_t i = 0; i < n->items.count; i++) {
                cg_ctype_t pct =
                    ctype_of_type(tsubst_resolve(n->rtype->elems[i]));
                const velo_ast_node_t *item = n->items.items[i];
                cg_ctype_t ect = ctype_of(item);
                const struct velo_lang_type *pt =
                    tsubst_resolve(n->rtype->elems[i]);
                /* a `T | None` position wraps a T or a None
                 * (lower_native_expr_to_t), a pointer one takes NULL */
                bool matches =
                    ect == pct || (pct == CT_FLOAT && ect == CT_INT) ||
                    (ct_is_cgproto(pct) &&
                     (ect == CT_STRUCT || item->kind == VELO_AST_NONE)) ||
                    (pct == CT_OPTIONAL &&
                     (item->kind == VELO_AST_NONE || ct_is_scalar(ect) ||
                      ect == CT_ENUM)) ||
                    (pt != NULL && pt->nullable && item->kind == VELO_AST_NONE);
                if (!matches || !native_expr_ok(cg, mod, item)) {
                    return false;
                }
            }
            return true;
        }
        /* A `List[T]` / uniform-tuple literal — the top gate already required
         * the container itself native (CT_LIST_I64); every element must be
         * slot-storable (an int/bool/enum, or a by-pointer native value). A
         * bare `None` item has NO ctype of its own (ctype_of returns CT_OTHER
         * — TY_NONE has no ctype_of_type arm), so it is checked against the
         * CONTAINER's element type instead (container_elem_takes_none, shared
         * with the dict-value arm below). */
        const bool eu = container_elem_ctype(n) == CT_ERRUNION;
        for (size_t i = 0; i < n->items.count; i++) {
            const velo_ast_node_t *item = n->items.items[i];
            bool storable = item->kind == VELO_AST_NONE
                                ? eu || container_elem_takes_none(n)
                                : ct_slot_storable(ctype_of(item));
            if (eu) {
                /* a stored result: the union, its ok half or an error */
                if (n->rtype == NULL ||
                    cg_eu_value_role(n->rtype->elem, item) == CG_EU_NONE) {
                    return CG_DECLINE(item, "a value that is not this stored "
                                            "result's ok half or one of its "
                                            "errors");
                }
            }
            if (!storable || !native_expr_ok(cg, mod, item)) {
                return false;
            }
        }
        return true;
    case VELO_AST_DICT: {
        /* A dict literal — items alternate key and value. Native for a
         * Dict[str,V] (str keys) or a Dict[int,V] (int keys); the value V is
         * any slot-storable type (an int/bool/enum, or a by-pointer native
         * value like a List — stored as its pointer in the int64 value slot,
         * cast back on read). The literal's own ctype fixes the key type (so an
         * empty `{}` follows its annotation). */
        cg_ctype_t dt = ctype_of(n);
        if (dt != CT_DICT_SI && dt != CT_DICT_II && dt != CT_DICT_STRUCT) {
            return false;
        }
        /* A bare `None` value has no ctype of its
         * own (ctype_of returns CT_OTHER — TY_NONE has no ctype_of_type
         * arm), so it is checked against the dict's VALUE type instead
         * (container_elem_takes_none, the predicate the list-literal arm
         * above asks). */
        const bool eu = container_elem_ctype(n) == CT_ERRUNION;
        for (size_t i = 0; i + 1 < n->items.count; i += 2) {
            const velo_ast_node_t *val = n->items.items[i + 1];
            bool val_storable = val->kind == VELO_AST_NONE
                                    ? eu || container_elem_takes_none(n)
                                    : ct_slot_storable(ctype_of(val));
            if (eu) {
                if (n->rtype == NULL ||
                    cg_eu_value_role(n->rtype->elem, val) == CG_EU_NONE) {
                    return CG_DECLINE(val, "a value that is not this stored "
                                           "result's ok half or one of its "
                                           "errors");
                }
            }
            if (!ct_dict_key_ok(dt, keyed_arg_ctype(n, n->items.items[i])) ||
                !val_storable || !native_expr_ok(cg, mod, n->items.items[i]) ||
                !native_expr_ok(cg, mod, val)) {
                return false;
            }
        }
        return true;
    }
    case VELO_AST_INDEX:
        if (ctype_of(n->a) == CT_SHARED) { /* `d[k]` / `xs[i]`, shared */
            return native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* `d[k]` — a Dict[str,int]/Dict[int,int] indexed by a native str/int (a
         * value lookup, fault on a missing key). */
        if (ctype_of(n->a) == CT_DICT_SI || ctype_of(n->a) == CT_DICT_II ||
            ctype_of(n->a) == CT_DICT_STRUCT) {
            return ct_dict_key_ok(ctype_of(n->a),
                                  keyed_arg_ctype(n->a, n->b)) &&
                   native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b);
        }
        /* `t[K]` on a per-shape tuple: only a CONSTANT index folds to a
         * field — re-fold here (the gate is self-sufficient by contract;
         * the checker proved the bounds, this proves the gate and emitter
         * agree on the fold). */
        if (ctype_of(n->a) == CT_TUPLE) {
            uint32_t pos = 0;
            return tuple_const_pos(n->a->rtype, n->b, &pos) &&
                   native_expr_ok(cg, mod, n->a);
        }
        /* `a[i]` on an Array — the element WIDENS to a double / an int64
         * through the dtype accessor the emitter selects from the format's
         * CLASS. Bounds-checked inside that accessor (cgarray.h), so a
         * violation is the positioned fault the statement's edge reports. */
        if (ctype_of(n->a) == CT_ARRAY) {
            /* Every axis, not just the first: a rank-n index carries axes
             * 1.. in `items`, and a gate that read only `b` would admit
             * `t[i, boxed]` and hand the emitter an operand it cannot lower.
             * The RANK itself is still the checker's — an arity ABOVE it is a
             * compile error there — but an arity BELOW it is
             * a legal rank-reducing VIEW, which the emitter lowers through
             * `velo_cgarray_row` instead of the dtype accessor. Both sides
             * read `velo_ast_tensor_index_is_view`, so neither can decide it
             * alone: with this gate admitting a partial index and the emitter
             * still lowering an element read, the fence lift measured seven
             * programs emitting `velo_cgarray_get_f64(...)` into a
             * `velo_cgarray *` binding and the generated C refusing to
             * compile. Nothing branches here — the index EXPRESSIONS are
             * gated identically either way — but the agreement is stated
             * where a future edit will read it. */
            if (!native_expr_ok(cg, mod, n->a)) {
                return false;
            }
            for (size_t i = 0; i < 1 + n->items.count; i++) {
                const velo_ast_node_t *ix =
                    i == 0 ? n->b : n->items.items[i - 1];
                if (!ct_is_int_like(ctype_of(ix)) ||
                    !native_expr_ok(cg, mod, ix)) {
                    return false;
                }
            }
            return true;
        }
        /* `xs[i]` / `s[i]` / `r[i]` — a native int list, string, or range
         * indexed by an int-like index (int or bool — a bool is 0/1, promoted
         * to int; `xs[true]` is `xs[1]`). Bounds-checked at emit; a list yields
         * the int element, a string a fresh 1-char string, a range its i-th int
         * value. (A dict key goes through ct_dict_key_ok above — any int-valued
         * kind for an II dict, exactly a str for SI.) */
        return (ctype_of(n->a) == CT_LIST_I64 || ctype_of(n->a) == CT_STRING ||
                ctype_of(n->a) == CT_RANGE) &&
               ct_is_int_like(ctype_of(n->b)) &&
               native_expr_ok(cg, mod, n->a) && native_expr_ok(cg, mod, n->b);
    case VELO_AST_SLICE: {
        /* `s[a:b:c]` (a fresh substring) / `xs[a:b:c]` (a fresh int list) — a
         * native string or int list, each PRESENT bound/step int-like. With
         * no step it is clamped and never faults; a STEP
         * can dynamically be zero, which faults (node_has_fallible in
         * codegen_feature.c accounts for the latch). A tuple/range/dict never
         * reaches here (the checker rejects slicing them). */
        const velo_ast_node_t *step =
            n->items.count > 0 ? n->items.items[0] : NULL;
        /* `t[lo:hi]` — the run-time ROW RANGE. Both bounds are
         * present and there is no step (the checker refuses either by name),
         * so this needs only the base and the two bounds; the range FAULTS on
         * a bad one, which node_has_fallible arms through the same
         * predicate. */
        if (velo_ast_tensor_slice_is_rows(n)) {
            return ctype_of(n->a) == CT_ARRAY && n->b != NULL && n->c != NULL &&
                   step == NULL && ct_is_int_like(ctype_of(n->b)) &&
                   ct_is_int_like(ctype_of(n->c)) &&
                   native_expr_ok(cg, mod, n->a) &&
                   native_expr_ok(cg, mod, n->b) &&
                   native_expr_ok(cg, mod, n->c);
        }
        return (ctype_of(n->a) == CT_STRING || ctype_of(n->a) == CT_LIST_I64) &&
               (n->b == NULL || ct_is_int_like(ctype_of(n->b))) &&
               (n->c == NULL || ct_is_int_like(ctype_of(n->c))) &&
               (step == NULL || ct_is_int_like(ctype_of(step))) &&
               native_expr_ok(cg, mod, n->a) &&
               (n->b == NULL || native_expr_ok(cg, mod, n->b)) &&
               (n->c == NULL || native_expr_ok(cg, mod, n->c)) &&
               (step == NULL || native_expr_ok(cg, mod, step));
    }
    case VELO_AST_COND:
        /* `X if C else Y`: native when the condition is a
         * native bool and each arm lowers into the whole expression's ctype
         * (cond_arm_ctype_ok: the same ctype, an int widened under a float,
         * or a struct / None / None-typed-call arm that
         * lower_native_expr_to coerces, which the COND emitter calls per
         * arm). Recursing native_expr_ok into every child is
         * also what makes an await/park hidden in an arm decline by
         * itself: `await` is never admitted through native_expr_ok (it
         * lowers only as a statement-level LET-rhs — see native_stmt_ok),
         * so `x = (await a) if c else b` already declines here through the
         * ordinary recursive rule, with no separate async arm needed
         * (CLAUDE.md's async-arm concern falls out of the existing walk
         * rather than requiring one). The same is true of a sync call to
         * an async task: call_to_async_ok is reached only from the small
         * set of named ROOT positions, never from this recursion, so it
         * declines here too. */
        if (ctype_of(n) == CT_FUNC) {
            for (int arm = 0; arm < 2; arm++) {
                const char *slot_why = fn_value_slot_decline(
                    cg, n->rtype, arm == 0 ? n->b : n->c,
                    "a conditional's function-valued arm is not the "
                    "conditional's own registered signature");
                if (slot_why != NULL) {
                    return CG_DECLINE(n, slot_why);
                }
            }
        }
        return ctype_of(n->a) == CT_BOOL && native_expr_ok(cg, mod, n->a) &&
               cond_arm_ctype_ok(cg, n, n->b) &&
               native_expr_ok(cg, mod, n->b) &&
               cond_arm_ctype_ok(cg, n, n->c) && native_expr_ok(cg, mod, n->c);
    default:
        return false;
    }
}
