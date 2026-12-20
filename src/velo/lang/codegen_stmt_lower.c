/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The statement dispatcher: lower_native_stmt and its body
 * lower_native_stmt_body (every statement kind's native lowering, reaching
 * the per-construct helpers in codegen_stmt*.c), the fault-site interning
 * cg_fault_site_index, and cg_arg_temp_flush. The EXPR_STMT family is
 * codegen_stmt_expr.c; elementwise fusion of tensor chains is
 * codegen_stmt_fuse.c. Split out of codegen_stmt.c; see that
 * file's header for the family. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h> /* realloc, free (the fault-site table) */

#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_plan_internal.h"
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/escape.h"     /* velo_lang_store_keep_t */
#include "velo/lang/exit_plan.h"  /* the sync exit edge */
#include "velo/lang/fault_plan.h" /* every fault position */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* `a[i][j] [op]= v`: the container being stored INTO is itself
 * an element read (`a[i]`), so it is not a side-effect-free place the arms
 * below may lower twice. This opens a statement block that evaluates that
 * base ONCE into `velo__nb` -- the inner container is a pointer into the
 * outer's storage, so the store mutates it IN PLACE, as the VM's shared
 * reference does -- and guards the rest on the latch (an out-of-range /
 * missing-key base read faults BEFORE the subscript and the right-hand side
 * run, as in the VM, and yields a NULL the store must never see). Returns the
 * text the arm lowers its base as. nested_store_close ends the block; both
 * are read by the list and dict element-store arms of lower_native_stmt, and
 * the matching gate arms in native_stmt_ok (codegen_gate_stmt.c) admit an
 * INDEX base. */
static cx_node_t *
nested_store_open(cg_t *cg, uint16_t mod, cx_node_t *seq,
                  const velo_ast_node_t *base)
{
    cg_ctype_t bct = ctype_of(base);
    /* CT_DICT_II and CT_DICT_STRUCT share the velo_cgdict_ii storage (the
     * dict arm's own dict_ty says so). */
    const char *ty = bct == CT_LIST_I64  ? "velo_list_i64"
                     : bct == CT_DICT_SI ? "velo_cgdict"
                                         : "velo_cgdict_ii";
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "{\n"));
    cg->indent++;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_textf(cg, "%s *velo__nb = ", ty));
    cx_push(cg, seq, lower_native_expr(cg, mod, base));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
    cg->indent++;
    return cx_text(cg, "velo__nb");
}

static void
nested_store_close(cg_t *cg, cx_node_t *seq)
{
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
}

/* THE READ-FIRST RULE of a compound store `slot += rhs` / `slot -= rhs`
 * (docs/lang/README.md "Numbers"): the slot's CURRENT value is
 * read BEFORE the right-hand side runs. That is Python's order and the VM's
 * (compiler.c loads the target with GET_FIELD / INDEX / TENSOR_INDEX_PEEK /
 * LOAD before it compiles the RHS), so `xs[0] += f(xs)` with `f` storing
 * 100 into `xs[0]` adds to the OLD value. Spelling the store
 * `slot = op(slot, rhs)` would read the slot AFTER the RHS for a
 * temp-held RHS and in unspecified C argument order otherwise.
 *
 * Every FIELD and ELEMENT arm of lower_native_stmt_body's ASSIGN case (a
 * struct field, plain and indexed receiver; a List element; a Dict value,
 * scalar and struct key) emits this declaration of `velo__cold` from
 * @p read -- the slot's current value, already decoded to its arithmetic
 * type (a float slot's velo_cg_slot_to_f64) -- ahead of the RHS, and stores
 * compound_store_value(). The Array arm's velo__rd is the same read, taken
 * through the dtype accessor before its RHS. @p slot_ct is the stored
 * slot's ctype: the checker admits only an int or a float slot (an int or
 * bool slot cannot take a float, a bool slot cannot take the int sum).
 *
 * A LOCAL target (the IDENT arm, and the await / recv compound binds of
 * codegen_async_await.c / codegen_async_park.c) reads itself in place,
 * `op(x, rhs)` (into the store guard's temp when the value may fault): no
 * expression can write a local -- a capture is by value, there is no
 * assignment expression -- so its read is already first. */
static void
compound_old_decl(cg_t *cg, cx_node_t *seq, cg_ctype_t slot_ct, cx_node_t *read)
{
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cx_text(cg, slot_ct == CT_FLOAT ? "double velo__cold = "
                                            : "int64_t velo__cold = "));
    cx_push(cg, seq, read);
    cx_push(cg, seq, cx_text(cg, ";\n"));
}

/* The lowered right-hand side of store @p n; into a double slot
 * (@p to_double) a non-float one goes through an explicit cast, the
 * conversion C makes implicitly, spelled so MSVC's /W4 (C4244) stays quiet.
 * Read by the struct field's compound arms, the local arm, and the double
 * temps of the Dict value, List element and Array element arms. */
static cx_node_t *
lower_store_rhs(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                bool to_double)
{
    cx_node_t *rhs = lower_native_expr(cg, mod, n->b);
    if (!to_double || ctype_of(n->b) == CT_FLOAT) {
        return rhs;
    }
    cx_node_t *w = cx_seq(cg);
    cx_push(cg, w, cx_text(cg, "(double)("));
    cx_push(cg, w, rhs);
    cx_push(cg, w, cx_text(cg, ")"));
    return w;
}

/* The value compound store @p n writes into a slot of ctype @p slot_ct:
 * `velo__cold op (rhs)`, velo__cold being compound_old_decl's read-first
 * temp and @p rhs the lowered right-hand side (a temp or an expression). An
 * int slot goes through cg_int_wrap_fn's wrapping helper (*
 * cg_assign_int_wraps); a float slot is the double operator. The caller
 * re-encodes a float container slot (velo_cg_f64_to_slot). */
static cx_node_t *
compound_store_value(cg_t *cg, const velo_ast_node_t *n, cg_ctype_t slot_ct,
                     cx_node_t *rhs)
{
    cx_node_t *v = cx_seq(cg);
    bool threads_err = false;
    const char *checked = cg_compound_checked_fn(n, slot_ct, &threads_err);
    if (checked != NULL) {
        /* `/= //= %= **=` run the SAME checked helper the binary
         * operator does, so a zero divisor / negative exponent latches the
         * plain operator's fault. */
        cx_push(cg, v, cx_textf(cg, "%s(velo__cold, ", checked));
        cx_push(cg, v, rhs);
        cx_push(cg, v, cx_text(cg, threads_err ? ", velo__err)" : ")"));
    } else if (cg_assign_int_wraps(n, slot_ct)) {
        cx_push(cg, v, cx_textf(cg, "%s(velo__cold, ", cg_int_wrap_fn(n->op)));
        cx_push(cg, v, rhs);
        cx_push(cg, v, cx_text(cg, ")"));
    } else {
        cx_push(cg, v,
                cx_textf(cg, "(velo__cold %c (", cg_compound_c_op(n->op)));
        cx_push(cg, v, rhs);
        cx_push(cg, v, cx_text(cg, "))"));
    }
    return v;
}

/* THE STORE GUARD of assignment @p n into a slot of ctype @p slot_ct: true
 * when its new value may latch a fault, so the arm writes the slot only under
 * `*velo__err == VELO_SUCCESS` and the slot keeps its old value, as the VM's
 * store never runs after a fault. The value may fault when one of @p ops may
 * (cg_seq_operands_may_fault), or when @p n is a compound op whose checked
 * helper latches (`x //= 0`). Read by lower_native_stmt_body's ASSIGN arms:
 * the struct field, the Dict value (augmented), the Array element, the List
 * element (augmented) and the local (IDENT). */
static bool
store_may_fault(const cg_t *cg, const velo_ast_node_t *n, cg_ctype_t slot_ct,
                const velo_ast_node_t *const *ops, size_t count)
{
    bool threads_err = false;
    if (cg->native_has_fallible && n->op != VELO_TOK_ASSIGN &&
        cg_compound_checked_fn(n, slot_ct, &threads_err) != NULL &&
        threads_err) {
        return true;
    }
    return cg_seq_operands_may_fault(cg, ops, count);
}

/* `del d[k]` (native_stmt_ok's DEL arm admits a str-, int- or struct-keyed
 * Dict): the dict, then the key, SEQUENCED in the VM's order, into the
 * dict's del helper, which latches "key not found" on a miss. */
static cx_node_t *
lower_native_del(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *idx = n->a;
    cg_ctype_t dct = ctype_of(idx->a);
    cx_node_t *seq = cx_seq(cg);
    cg_seq_item_t items[2] = {cg_seq_plain(cg, mod, idx->a),
                              cg_seq_key(cg, mod, idx->a, idx->b)};
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, n, items, 2, &pre)) {
        return cx_text(cg, "");
    }
    cx_node_t *call = cx_seq(cg);
    char skdel[160];
    char pargs[96];
    if (dct == CT_DICT_STRUCT) {
        dict_struct_helper_call(skdel, sizeof skdel, cg, idx->a, "del");
        pool_args_string(cg, pargs, sizeof pargs);
        cx_push(cg, call, cx_textf(cg, "%s", skdel)); /* a stack buffer */
    } else {
        cx_push(cg, call,
                cx_text(cg, dct == CT_DICT_II ? "velo_cgdict_ii_del("
                                              : "velo_cgdict_del("));
    }
    cx_push(cg, call, items[0].value);
    cx_push(cg, call, cx_text(cg, ", "));
    cx_push(cg, call, items[1].value);
    cx_push(cg, call,
            dct == CT_DICT_STRUCT
                ? cx_textf(cg, ", velo__arena, %svelo__err)", pargs)
                : cx_text(cg, ", velo__err)"));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cg_seq_finish(cg, pre, call));
    cx_push(cg, seq, cx_text(cg, ";\n"));
    return seq;
}

/* Binding @p n (a LET, or a plain `=` to a name) of a comprehension to
 * @p name: built into a temp, then stored only if it completed. Building
 * straight into the target would replace the value the comprehension may
 * read (`ys = [y + 1 for y in ys]`), and a fault midway would leave a partial
 * list where a defer on the fault edge reads the old one, as the VM does. */
static cx_node_t *
lower_comp_bind(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                const char *name, uint32_t len)
{
    const velo_ast_node_t *bsd = NULL;
    const struct velo_lang_type *blt = NULL;
    cg_ctype_t bct = binding_ctype(cg, n, &bsd, &blt);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, hoist_comprehension_stmt(cg, mod, n->b));
    const char *tmp = cg->comp_hoist_name;
    cg->comp_hoist_node = NULL; /* read back here, not as an expression */
    (void)cg_alloc_bind(cg, name, len, bct, bsd, blt);
    emit_latch_guard_open(cg, seq);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq,
            cg_alloc_spelling(cg, cg_alloc_use(cg, name, len), name, len));
    cx_push(cg, seq, cx_textf(cg, " = %s;\n", tmp));
    emit_latch_guard_close(cg, seq);
    return seq;
}

/* The value @p val of a binding of (@p nm, @p nl) to @p rhs: a `Chan()`
 * mint bound to a name of the current async task that holds its channel
 * alone (cg->chan_holds, collect_chan_hold_bindings) becomes the name's
 * hold, releasing the channel the name held before; any other value is
 * @p val unchanged. */
static cx_node_t *
lower_chan_mint_bind(cg_t *cg, cx_node_t *val, const velo_ast_node_t *rhs,
                     const char *nm, uint32_t nl)
{
    if (cg->chan_holds == NULL || rhs == NULL ||
        !chan_call_named(rhs, "Chan", 4) ||
        !local_seen(cg->chan_holds, nm, nl)) {
        return val;
    }
    char hn[CG_FOR_TEMP_NAME_MAX];
    int m = binding_chan_hold_name(nm, nl, hn, sizeof hn);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "velo_cgchan_rebind_mint(velo__chans, &velo__t->"));
    cx_push(cg, seq, cx_ident(cg, cx_intern(cg, hn, (uint32_t)m), (uint32_t)m));
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, val);
    cx_push(cg, seq,
            cx_text(cg, cg->native_has_fallible ? ", velo__err)" : ", NULL)"));
    return seq;
}

/* Does Dict store @p n mint its sum or protocol value's cell in its
 * long-lived region (a KEPT-AS-IS long-lived store)? A struct-keyed Dict
 * never grows there, so a long-lived store into one would leave its cell in
 * scratch:
 * the shape admits only word or `str` keys, and this refuses anything else
 * loudly rather than mint the cell in `velo__arena`. */
static bool
dict_keep_shared(cg_t *cg, const velo_ast_node_t *n, bool struct_key)
{
    velo_lang_store_keep_t keep = cg_store_keep(cg, n);
    if (struct_key && keep != VELO_LANG_KEEP_NONE) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: a long-lived store into a struct-keyed Dict");
        return false;
    }
    return velo_lang_store_keeps_record(keep);
}

/* Lower statement @p n's body. Kinds not yet converted return a bridge
 * delegate to the original streaming arm. */
static cx_node_t *
lower_native_stmt_body(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_LET: {
        cx_node_t *fused = lower_fused_bind(cg, mod, n, n->text, n->text_len);
        if (fused != NULL) {
            return fused;
        }
        if (n->b != NULL && n->b->kind == VELO_AST_TRYPROP) {
            /* `x: T = f() !` — the gate's TRYPROP-root shape. */
            unsigned k = 0;
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, lower_eu_tryprop_preamble(cg, mod, n->b, &k));
            cx_push(cg, seq, lower_eu_tryprop_ok_bind(cg, mod, n, k));
            return seq;
        }
        if (cg_comp_of(n->b, NULL) != NULL) {
            return lower_comp_bind(cg, mod, n, n->text, n->text_len);
        }
        if (n->b == NULL) {
            /* `mut f: T` with no value: bind the identity and
             * emit nothing; the hoisted declaration is the zero value and
             * the checker refuses a read before an assignment. */
            const velo_ast_node_t *usd = NULL;
            const struct velo_lang_type *ult = NULL;
            cg_ctype_t uct = binding_ctype(cg, n, &usd, &ult);
            cg_alloc_t *ua =
                cg_alloc_bind(cg, n->text, n->text_len, uct, usd, ult);
            /* A name nothing else mentions would be an unused C variable
             * (-Werror=unused-variable): touch it. */
            cx_node_t *useq = cx_seq(cg);
            cx_push(cg, useq, cx_indent(cg));
            cx_push(cg, useq, cx_text(cg, "(void)"));
            cx_push(cg, useq, cg_alloc_spelling(cg, ua, n->text, n->text_len));
            cx_push(cg, useq, cx_text(cg, ";\n"));
            return useq;
        }
        /* Build the value FIRST: a self-referential re-binding
         * (`mut n: str = str(n)`) must read the OLD allocation. */
        cx_node_t *val = lower_chan_mint_bind(
            cg,
            lower_native_expr_to_t(cg, mod, n->b,
                                   n->a != NULL ? annotation_ctype(cg, n->a)
                                                : ctype_of(n->b),
                                   n->a != NULL ? n->a->rtype : n->b->rtype),
            n->b, n->text, n->text_len);
        const velo_ast_node_t *bsd = NULL;
        const struct velo_lang_type *blt = NULL;
        cg_ctype_t bct = binding_ctype(cg, n, &bsd, &blt);
        cg_alloc_t *ba = cg_alloc_bind(cg, n->text, n->text_len, bct, bsd, blt);
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cg_alloc_spelling(cg, ba, n->text, n->text_len));
        cx_push(cg, seq, cx_text(cg, " = "));
        cx_push(cg, seq, val);
        cx_push(cg, seq, cx_text(cg, ";\n"));
        return seq;
    }
    case VELO_AST_FAIL: {
        /* `fail E(...)` — the error value FIRST, then the error-exit defers,
         * then yield the union. In a SYNC fallible fn that is a return; in a
         * spawned fallible CHILD (a task emission) it stores the union into
         * velo__result and drains to terminate — the fulfill machinery then
         * region-copies the error half across the boundary.
         *
         * The FAIL edge is why the value leads: the errdefer/defer
         * bodies may mutate what the expression reads. The hoist and the
         * literal are shared with the Domain-escape arm; see
         * lower_fail_value_open.
         *
         * A `fail` INSIDE an open `with Domain()` does not come here — the
         * async walker takes it, so the block's defers and joins can interleave
         * on the way out (emit_async_branch's FAIL arm). */
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, lower_fail_value_open(cg, mod, n->a));
        cg_sync_edge_join_belt(cg, cg_plan_exit(cg, n));
        cx_push(cg, seq, lower_exit_defers(cg, mod, cg_plan_exit(cg, n)));
        if (cg->in_gen_step_fallible) {
            /* Inside a FALLIBLE generator's STEP the error leaves through the
             * out-parameter, not as a returned union — the step's C return
             * type is velo_gen_outcome_t. The error-exit defers above have
             * already run, exactly as on every other error exit. */
            cx_push(cg, seq,
                    lower_gen_step_failed(cg, lower_fail_proto_expr(cg, n->a)));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            return seq;
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, cg->in_native_main_task ? "velo__t->velo__result = "
                            : cg->in_gen_eager      ? "velo__gen_ret = "
                                                    : "return "));
        cx_push(cg, seq, lower_fail_union_expr(cg, mod, n->a));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        if (cg->in_native_main_task) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
        } else if (cg->in_gen_eager) {
            /* Same reasoning as the
             * lower_native_error_bail arm above — a direct `return` here
             * would skip velo_gen_depth_leave() and leak the level onto
             * the thread-local counter forever. examples/
             * fallible_generator.velo's velo_user_capped (`fail
             * Overflowed(i)`) is exactly this shape. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "goto velo__gen_leave;\n"));
        }
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        return seq;
    }
    case VELO_AST_DEFER: {
        /* Arm it; bodies emit at the exit edges (lower_eu_defer_bodies). */
        if (cg->n_eu_defers >=
            (int)(sizeof cg->eu_defers / sizeof cg->eu_defers[0])) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "too many defer blocks in one task");
            return cx_seq(cg);
        }
        cg->eu_defers[cg->n_eu_defers] = n;
        cg->eu_defer_err[cg->n_eu_defers] = n->flag;
        cg->n_eu_defers++;
        return cx_seq(cg); /* nothing emits here */
    }
    case VELO_AST_ASSIGN: {
        cx_node_t *seq = cx_seq(cg);
        if (n->op == VELO_TOK_ASSIGN && n->a->kind == VELO_AST_IDENT) {
            cx_node_t *fused =
                lower_fused_bind(cg, mod, n, n->a->text, n->a->text_len);
            if (fused != NULL) {
                return fused;
            }
        }
        if (n->a->kind == VELO_AST_ATTR) {
            /* `recv.field = v` -> `(recv)->field = v` (mutation is visible
             * through the shared pointer, matching the reference semantics the
             * interpreters give a struct). native_stmt_ok gated aux >= 0 and a
             * struct receiver; a plain `=` and an augmented op lower apart. */
            const velo_ast_node_t *attr = n->a;
            const velo_ast_node_t *sdecl = expr_struct(attr->a);
            if (sdecl == NULL || attr->aux < 0 ||
                (size_t)attr->aux >= sdecl->items.count) {
                cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                        "unresolved field assignment in the native backend");
                return cx_text(cg, "");
            }
            const velo_ast_node_t *field = sdecl->items.items[attr->aux];
            /* EVERY receiver and EVERY op takes this one arm. The receiver
             * is lowered ONCE into `velo__lv` (lower_native_expr on
             * `attr->a`, whatever depth of ATTR it is, already
             * bounds-checks, faults, and casts to the struct pointer of the
             * receiver's OWN type), then the RHS runs, then the store goes
             * through the temp:
             *
             * - a PLAIN `=`: the VM runs the receiver, then
             *   the RHS, and only then SET_FIELD's None check, so
             *   `p.v = f()` with `p` None runs `f()` before the fault;
             * - an INDEXED receiver `lst[i].field [op]= v`, or an ATTR
             *   receiver whose own chain bottoms out in one (`lst[i].a.b`,
             *   gap 3, LG-S1): lowering the receiver twice would
             *   re-evaluate a side-effecting index (`ps[idx.pop()].x = v`);
             * - an AUGMENTED op on a plain receiver: it must not
             *   lower `(recv)->f = op((recv)->f, rhs)` with the receiver
             *   re-lowered, so a RHS writing the field (`b.v += bump(b)`)
             *   or rebinding a field along the receiver chain
             *   (`b.inner.v += f(b)` with `f` replacing `b.inner`) stored
             *   what the VM's held receiver never sees. The temp holds the
             *   receiver the VM holds, and compound_old_decl reads the
             *   field before the RHS.
             *
             * Eval order matches the VM's bytecode order for BOTH ops,
             * which are NOT the same shape (measured against vm.c): a
             * plain `=`'s SET_FIELD pops its RHS after popping the
             * receiver, so the RHS runs whether or not the element is
             * None; an augmented op's GET_FIELD null-checks BEFORE its
             * right side ever compiles, so that RHS runs only past the
             * check. An out-of-range INDEX itself short-circuits before
             * either RHS runs (VELO_OP_INDEX's own fault latches first,
             * so SET_FIELD/GET_FIELD are never reached) — hence the
             * outer `*velo__err` check below, gating the RHS for BOTH
             * ops, ahead of the None check that only the store itself
             * needs. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "{\n"));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod, sdecl, NULL,
                                 attr->a->rtype, (int)ctype_of(attr->a), NULL));
            cx_push(cg, seq, cx_text(cg, "velo__lv = "));
            cx_push(cg, seq, lower_native_expr(cg, mod, attr->a));
            cx_push(cg, seq, cx_text(cg, ";\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
            cg->indent++;
            if (n->op == VELO_TOK_ASSIGN) {
                /* A plain `=`'s RHS runs unconditionally once the INDEX
                 * read itself succeeds (SET_FIELD's None check runs AFTER
                 * popping it), so it is hoisted here, outside the None
                 * check below — an augmented op instead inlines its RHS
                 * inside that check, matching GET_FIELD's earlier fault.
                 */
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_native_type, mod,
                                     expr_struct(attr), NULL, attr->rtype,
                                     (int)ctype_of(attr), NULL));
                /* The temp is typed from the ATTR USE node, not the field's
                 * declaration annotation: the checker types the use with a
                 * generic's parameter substituted and a float as a float,
                 * where the annotation reads CT_INT / the bare `T`. */
                cx_push(cg, seq, cx_text(cg, "velo__rv = "));
                cx_push(cg, seq,
                        lower_native_expr_to_t(cg, mod, n->b, ctype_of(attr),
                                               attr->rtype));
                cx_push(cg, seq, cx_text(cg, ";\n"));
            }
            /* The store guard: a faulted RHS (or checked compound op)
             * leaves the field alone, and a plain `=` then never reaches
             * SET_FIELD's None check. */
            const velo_ast_node_t *const rhs_op[1] = {n->b};
            bool fguard = store_may_fault(cg, n, ctype_of(attr), rhs_op, 1);
            bool set_guard = fguard && n->op == VELO_TOK_ASSIGN;
            if (set_guard) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
                cg->indent++;
            }
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if (velo__lv != NULL) {\n"));
            cg->indent++;
            if (n->op != VELO_TOK_ASSIGN) {
                /* the field's CURRENT value is read before
                 * the RHS runs (compound_old_decl), so a RHS that writes
                 * this very field (`b.v += bump(b)`) adds to the old
                 * value, as GET_FIELD-then-RHS does on the VM. */
                cx_node_t *rd = cx_seq(cg);
                cx_push(cg, rd, cx_text(cg, "velo__lv->"));
                cx_push(cg, rd, cx_ident(cg, field->text, field->text_len));
                compound_old_decl(cg, seq, ctype_of(attr), rd);
            }
            if (fguard && n->op != VELO_TOK_ASSIGN) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                                     attr->rtype, (int)ctype_of(attr), NULL));
                cx_push(cg, seq, cx_text(cg, "velo__nv = "));
                cx_push(cg, seq,
                        compound_store_value(
                            cg, n, ctype_of(attr),
                            lower_store_rhs(cg, mod, n,
                                            ctype_of(attr) == CT_FLOAT)));
                cx_push(cg, seq, cx_text(cg, ";\n"));
            }
            cx_push(cg, seq, cx_indent(cg));
            if (fguard && n->op != VELO_TOK_ASSIGN) {
                cx_push(cg, seq,
                        cx_text(cg, "if (*velo__err == VELO_SUCCESS) "));
            }
            cx_push(cg, seq, cx_text(cg, "velo__lv->"));
            cx_push(cg, seq, cx_ident(cg, field->text, field->text_len));
            cx_push(cg, seq, cx_text(cg, " = "));
            if (fguard && n->op != VELO_TOK_ASSIGN) {
                cx_push(cg, seq, cx_text(cg, "velo__nv"));
            } else if (n->op == VELO_TOK_ASSIGN &&
                       cg_store_keep(cg, n) == VELO_LANG_KEEP_STR &&
                       !cg_value_placed_long_lived(cg, n->b)) {
                cx_push(cg, seq,
                        cx_textf(cg, "velo_cgstr_dup(%s, velo__rv)",
                                 cg_store_ll_arena(cg, n)));
            } else if (n->op == VELO_TOK_ASSIGN) {
                cx_push(cg, seq, cx_text(cg, "velo__rv"));
            } else {
                cx_push(cg, seq,
                        compound_store_value(
                            cg, n, ctype_of(attr),
                            lower_store_rhs(cg, mod, n,
                                            ctype_of(attr) == CT_FLOAT)));
            }
            cx_push(cg, seq, cx_text(cg, ";\n"));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            /* An augmented op READS the field first (GET_FIELD), so its
             * None fault is the read's text. */
            cx_push(cg, seq,
                    cx_text(cg, n->op == VELO_TOK_ASSIGN
                                    ? "velo_cgfault_kind(velo__err, "
                                      "VELO_LANG_FAULT_NONE_FIELD_SET);\n"
                                    : "velo_cgfault_kind(velo__err, "
                                      "VELO_LANG_FAULT_NONE_FIELD_GET);\n"));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            if (set_guard) {
                cg->indent--;
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "}\n"));
            }
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            return seq;
        }
        if (n->a->kind == VELO_AST_INDEX && ctype_of(n->a->a) == CT_SHARED) {
            return lower_shared_stmt(cg, mod, n);
        }
        if (n->a->kind == VELO_AST_INDEX &&
            (ctype_of(n->a->a) == CT_DICT_SI ||
             ctype_of(n->a->a) == CT_DICT_II ||
             ctype_of(n->a->a) == CT_DICT_STRUCT)) {
            /* `d[k] [op]= v`. Plain `=` inserts/updates via
             * velo_cgdict[_ii]_set;
             * `+= / -=` need an existing key — a statement block that finds it
             * (fault if absent, matching eval) then updates the value slot. The
             * str-keyed (CT_DICT_SI) and int-keyed (CT_DICT_II) forms differ
             * only in the C container type + the set/find helper names; the key
             * is lowered as-is (a velo_cgstr* / an int64) and the value slot
             * store is identical. */
            const velo_ast_node_t *idx = n->a;
            cx_node_t *nb = idx->a->kind == VELO_AST_INDEX
                                ? nested_store_open(cg, mod, seq, idx->a)
                                : NULL;
            bool ii = ctype_of(idx->a) == CT_DICT_II;
            bool sk = ctype_of(idx->a) == CT_DICT_STRUCT;
            const char *dict_ty =
                ii || sk ? "velo_cgdict_ii" : "velo_cgdict"; /* same storage */
            char skbuf[160];
            char skfind[160];
            char pargs[96]; /* pool aliases, struct-helper path only */
            if (sk) {
                dict_struct_helper_call(skbuf, sizeof skbuf, cg, idx->a, "set");
                dict_struct_helper_call(skfind, sizeof skfind, cg, idx->a,
                                        "find");
                pool_args_string(cg, pargs, sizeof pargs);
            }
            const char *set_fn = ii ? "velo_cgdict_ii_set" : "velo_cgdict_set";
            const char *find_fn =
                ii ? "velo_cgdict_ii_find" : "velo_cgdict_find";
            if (n->op == VELO_TOK_ASSIGN) {
                /* SEQUENCED: dict/key/value must not lower
                 * as three independent C call arguments against the VM's
                 * fixed left-to-right source order (compiler.c's shared
                 * INDEX-assignment arm: `compile_expr(ix->a); compile_expr(
                 * ix->b); compile_expr(node->b)`) -- the augmented +=/-= arm
                 * just below already sequences correctly (each operand its
                 * own named C statement, real sequence points), but the
                 * plain `=` form spliced all three straight into one call's
                 * argument list. The value's item is the slot-packed CT_INT
                 * shape a dict literal's value uses. */
                cg_seq_item_t dsitems[3] = {
                    nb != NULL
                        ? (cg_seq_item_t){idx->a, nb, ctype_of(idx->a),
                                          expr_struct(idx->a), idx->a->rtype}
                        : cg_seq_plain(cg, mod, idx->a),
                    cg_seq_key(cg, mod, idx->a, idx->b),
                    {n->b,
                     lower_container_store(cg, mod, idx->a, n->b,
                                           dict_keep_shared(cg, n, sk)
                                               ? cg_store_ll_arena(cg, n)
                                               : NULL),
                     CT_INT, NULL, NULL},
                };
                cx_node_t *dspre = NULL;
                cg_seq_guard_saved_t dsguard = cg_seq_guard_begin(cg);
                bool dsgrouped = cg_seq_group(cg, n, dsitems, 3, &dspre);
                bool dsguarded = cg_seq_guard_end(cg, dsguard);
                if (!dsgrouped) {
                    return cx_text(cg, "");
                }
                cx_push(cg, seq, cx_indent(cg));
                cx_node_t *dscall = cx_seq(cg);
                /* A long-lived store grows the Dict in velo__ll and keeps a
                 * copy of a new str key and of a str value there. */
                bool ll = !sk && cg_store_long_lived(cg, n);
                bool llv = ll && n->a->rtype != NULL &&
                           n->a->rtype->kind == VELO_LT_STRING &&
                           !cg_value_placed_long_lived(cg, n->b);
                /* The per-struct set threads err for its __eq__ calls (the
                 * scalar sets don't), so the opens differ. */
                cx_push(cg, dscall,
                        sk ? cx_textf(cg, "%svelo__arena, %svelo__err, ", skbuf,
                                      pargs)
                        : ll ? cx_textf(cg, "%s(%s, ",
                                        ii ? set_fn : "velo_cgdict_set_ll",
                                        cg_store_ll_arena(cg, n))
                             : cx_textf(cg, "%s(velo__arena, ", set_fn));
                cx_push(cg, dscall, dsitems[0].value);
                cx_push(cg, dscall, cx_text(cg, ", "));
                cx_push(cg, dscall, dsitems[1].value);
                cx_push(cg, dscall, cx_text(cg, ", "));
                if (llv) {
                    cx_push(cg, dscall,
                            cx_textf(cg, "velo_cgstr_keep_slot(%s, ",
                                     cg_store_ll_arena(cg, n)));
                }
                cx_push(cg, dscall, dsitems[2].value);
                cx_push(cg, dscall, cx_text(cg, llv ? "))" : ")"));
                cx_push(cg, seq,
                        cg_seq_finish_guarded(cg, dspre, dscall, dsguarded));
                cx_push(cg, seq, cx_text(cg, ";\n"));
                if (nb != NULL) {
                    nested_store_close(cg, seq);
                }
                return seq;
            }
            /* `d[k] += v` / `d[k] -= v`: find the key (fault if absent,
             * matching the VM's INDEX read), read the value, run the RHS,
             * then STORE through the dict's own set -- the VM's index-read
             * then index-store opcodes. Three orders matter:
             *
             * - the RHS runs only after a HIT: the VM's INDEX read faults a
             *   missing key (or a faulted __eq__) BEFORE the augmented
             *   operand is evaluated, so a side-effecting RHS must not run
             *   on a miss;
             * - the value is read BEFORE the RHS (compound_old_decl):
             * `d["k"] += setd(d)` with `setd` storing into `d["k"]` adds to the
             * old value;
             * - a scalar key stores into the found position `velo__di`
             *   when the RHS has no call: a dict's keys and values live in
             *   a dense, insertion-ordered body, growth and rehash rebuild
             *   only the index (cgkeyed.h), and only a call can `del` an
             *   entry, so the position still names the same entry; only the
             *   `velo__values` pointer may move, and the store re-reads it.
             *   An RHS with a call stores through the dict's own set, which
             *   finds the key again (re-adding it when the call deleted it),
             *   as the VM's index-store does. A struct key (hashed through
             *   the shared probe)
             *   stores through the per-struct _set instead: the VM's
             *   index-store runs a second __hash__, which is observable.
             *
             * The key is evaluated ONCE into `velo__dk`, which both the
             * lookup and the store read. */
            bool dfl = container_elem_ctype(idx->a) == CT_FLOAT;
            cg_ctype_t dvct = container_elem_ctype(idx->a);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "{\n"));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "%s *velo__dd = ", dict_ty));
            cx_push(cg, seq,
                    nb != NULL ? nb : lower_native_expr(cg, mod, idx->a));
            cx_push(cg, seq, cx_text(cg, ";\n"));
            cx_push(cg, seq, cx_indent(cg));
            if (sk) {
                const struct velo_lang_type *dkt =
                    tsubst_resolve(tsubst_resolve(idx->a->rtype)->key);
                char kc[CG_CNAME_BUF_MAX];
                (void)keyed_key_cdecl(cg, dkt, kc, sizeof kc);
                cx_push(cg, seq, cx_textf(cg, "%svelo__dk = ", kc));
            } else {
                cx_push(cg, seq,
                        cx_text(cg, ii ? "int64_t velo__dk = "
                                       : "velo_cgstr *velo__dk = "));
            }
            cx_push(cg, seq, cg_seq_key(cg, mod, idx->a, idx->b).value);
            cx_push(cg, seq, cx_text(cg, ";\n"));
            cx_push(cg, seq, cx_indent(cg));
            if (sk) {
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "int64_t velo__di = %svelo__dd, velo__dk, "
                                 "velo__arena, %svelo__err);\n",
                                 skfind, pargs));
            } else {
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "int64_t velo__di = %s(velo__dd, velo__dk);\n",
                                 find_fn));
            }
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if (velo__di < 0) {\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "    velo_cgfault_kind(velo__err, "
                                "VELO_LANG_FAULT_KEY_NOT_FOUND);\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "} else {\n"));
            cg->indent++;
            compound_old_decl(
                cg, seq, dvct,
                cx_text(cg, dfl ? "velo_cg_slot_to_f64(velo__dd->velo__values["
                                  "velo__di])"
                                : "velo__dd->velo__values[velo__di]"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, dfl ? "double velo__dv = "
                                    : "int64_t velo__dv = "));
            cx_push(cg, seq, lower_store_rhs(cg, mod, n, dfl));
            cx_push(cg, seq, cx_text(cg, ";\n"));
            cx_push(cg, seq, cx_indent(cg));
            /* The per-struct set threads err for its __eq__ calls; a scalar
             * key writes the found position, or re-finds it after an RHS
             * call (see the third bullet above). */
            bool refind = !sk && node_has_call(n->b);
            cx_node_t *dval =
                compound_store_value(cg, n, dvct, cx_text(cg, "velo__dv"));
            if (dfl) {
                cx_node_t *dslot = cx_seq(cg);
                cx_push(cg, dslot, cx_text(cg, "velo_cg_f64_to_slot("));
                cx_push(cg, dslot, dval);
                cx_push(cg, dslot, cx_text(cg, ")"));
                dval = dslot;
            }
            const velo_ast_node_t *const rhs_op[1] = {n->b};
            if (store_may_fault(cg, n, dvct, rhs_op, 1)) {
                cx_push(cg, seq, cx_text(cg, "int64_t velo__nv = "));
                cx_push(cg, seq, dval);
                cx_push(cg, seq, cx_text(cg, ";\n"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "if (*velo__err == VELO_SUCCESS) "));
                dval = cx_text(cg, "velo__nv");
            }
            cx_push(cg, seq,
                    sk ? cx_textf(cg,
                                  "%svelo__arena, %svelo__err, velo__dd, "
                                  "velo__dk, ",
                                  skbuf, pargs)
                    : refind
                        ? cx_textf(cg, "%s(velo__arena, velo__dd, velo__dk, ",
                                   set_fn)
                        : cx_text(cg, "velo__dd->velo__values[velo__di] = "));
            cx_push(cg, seq, dval);
            cx_push(cg, seq, cx_text(cg, sk || refind ? ");\n" : ";\n"));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            if (nb != NULL) {
                nested_store_close(cg, seq);
            }
            return seq;
        }
        if (n->a->kind == VELO_AST_INDEX && ctype_of(n->a->a) == CT_ARRAY) {
            /* `a[i] [op]= v` -> a NARROWING element write.
             *
             * A brace-scoped block that single-evaluates the block and the
             * index, exactly as the list arm below does and for the same
             * reason: `+=` must not evaluate either twice. A PLAIN write
             * evaluates the RHS before the store (an out-of-range write with a
             * side-effecting RHS still runs it); an AUGMENTED op reads first
             * and runs the RHS only if the read did not fault.
             *
             * `+=` / `-=` are a read-modify-write through the SAME accessor
             * pair. On a bounds violation the read latches first-wins and
             * yields 0, and the store then latches again and writes nothing —
             * so the fault is reported once, at this statement, and no
             * out-of-range byte is touched either way. */
            const velo_ast_node_t *aidx = n->a;
            const struct velo_lang_type *at = aidx->a->rtype;
            bool aflt = ctype_of(aidx) == CT_FLOAT;
            const char *dn = array_dtype_name(at);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "{\n"));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo_cgarray *velo__ra = "));
            cx_push(cg, seq, lower_native_expr(cg, mod, aidx->a));
            cx_push(cg, seq, cx_text(cg, ";\n"));
            size_t nrx = 1 + aidx->items.count;
            cx_push(cg, seq, cx_indent(cg));
            /* The whole MULTI-index into one temp array, so `+=` evaluates
             * every component exactly once whatever the rank. */
            cx_push(cg, seq, cx_textf(cg, "int64_t velo__ri[%zu] = {", nrx));
            for (size_t i = 0; i < nrx; i++) {
                cx_push(cg, seq, cx_text(cg, i == 0 ? "(int64_t)(" : ", ("));
                cx_push(cg, seq,
                        lower_native_expr(cg, mod,
                                          i == 0 ? aidx->b
                                                 : aidx->items.items[i - 1]));
                cx_push(cg, seq, cx_text(cg, ")"));
            }
            cx_push(cg, seq, cx_text(cg, "};\n"));
            /* An AUGMENTED op reads first (the VM's TENSOR_INDEX_PEEK /
             * INDEX precedes the operand): the read latches an out-of-range
             * fault, and the operand then runs only if it did not.
             * A plain write keeps the RHS-first order. */
            bool aaug = velo_token_is_augassign(n->op);
            if (aaug) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "%s velo__rd = %s(velo__ra, VELO_DTYPE_%s, "
                                 "velo__ri, %zu, velo__err);\n",
                                 aflt ? "double" : "int64_t",
                                 array_accessor(at, false), dn, nrx));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
                cg->indent++;
            }
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, aflt ? "double velo__rv = "
                                     : "int64_t velo__rv = "));
            cx_push(cg, seq, lower_store_rhs(cg, mod, n, aflt));
            cx_push(cg, seq, cx_text(cg, ";\n"));
            bool a_err = false;
            const char *a_checked =
                aaug ? cg_compound_checked_fn(n, aflt ? CT_FLOAT : CT_INT,
                                              &a_err)
                     : NULL;
            cx_node_t *aval = cx_seq(cg);
            if (a_checked != NULL) {
                /* the plain operator's checked helper. */
                cx_push(cg, aval,
                        cx_textf(cg, "%s(velo__rd, velo__rv%s)", a_checked,
                                 a_err ? ", velo__err" : ""));
            } else if (aaug && cg_assign_int_wraps(n, ctype_of(aidx))) {
                /* an int element wraps through the helper at
                 * int64 (the store then narrows to the dtype, as before). */
                cx_push(cg, aval,
                        cx_textf(cg, "%s(velo__rd, velo__rv)",
                                 cg_int_wrap_fn(n->op)));
            } else if (aaug) {
                cx_push(cg, aval,
                        cx_textf(cg, "velo__rd %c velo__rv",
                                 cg_compound_c_op(n->op)));
            } else {
                cx_push(cg, aval, cx_text(cg, "velo__rv"));
            }
            /* The store guard: a faulted index, value or checked op writes
             * no element (an augmented op's read already gates the rest). */
            const velo_ast_node_t *const rhs_op[1] = {n->b};
            const velo_ast_node_t *const base_ops[2] = {aidx->a, aidx->b};
            bool aguard =
                store_may_fault(cg, n, aflt ? CT_FLOAT : CT_INT, rhs_op, 1) ||
                (!aaug &&
                 (cg_seq_operands_may_fault(cg, base_ops, 2) ||
                  cg_seq_operands_may_fault(
                      cg, (const velo_ast_node_t *const *)aidx->items.items,
                      aidx->items.count)));
            if (aguard) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, aflt ? "double velo__nv = "
                                         : "int64_t velo__nv = "));
                cx_push(cg, seq, aval);
                cx_push(cg, seq, cx_text(cg, ";\n"));
                aval = cx_text(cg, "velo__nv");
            }
            cx_push(cg, seq, cx_indent(cg));
            if (aguard) {
                cx_push(cg, seq,
                        cx_text(cg, "if (*velo__err == VELO_SUCCESS) "));
            }
            cx_push(cg, seq,
                    cx_textf(cg, "%s(velo__ra, VELO_DTYPE_%s, velo__ri, %zu, ",
                             array_accessor(at, true), dn, nrx));
            cx_push(cg, seq, aval);
            cx_push(cg, seq, cx_text(cg, ", velo__err);\n"));
            if (aaug) {
                cg->indent--;
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "}\n"));
            }

            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            return seq;
        }
        if (n->a->kind == VELO_AST_INDEX) {
            /* `xs[i] [op]= v` -> a bounds-checked element write in a statement
             * block (base + index single-evaluated into temps; negative index
             * from the end; out-of-range latches, matching eval_index). A float
             * element holds its bit pattern in the slot, so the value is kept
             * as a double and the arithmetic runs on slot_to_f64 then stores
             * f64_to_slot (a raw int64 `+=` on the bits would be nonsense). */
            const velo_ast_node_t *idx = n->a;
            cx_node_t *nb = idx->a->kind == VELO_AST_INDEX
                                ? nested_store_open(cg, mod, seq, idx->a)
                                : NULL;
            bool fl = container_elem_ctype(idx->a) == CT_FLOAT;
            /* A by-pointer element (str/struct/nested container) stores its
             * pointer as int64 — the gate only admits it for a plain `=`, so
             * the temp casts the RHS pointer to int64 and the store is a plain
             * slot write (no float pun, no read-modify-write). */
            bool ptr = ct_is_ptr(container_elem_ctype(idx->a));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "{\n"));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "velo_list_i64 *velo__al = "));
            cx_push(cg, seq,
                    nb != NULL ? nb : lower_native_expr(cg, mod, idx->a));
            cx_push(cg, seq, cx_text(cg, ";\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "int64_t velo__ai = "));
            cx_push(cg, seq, lower_native_expr(cg, mod, idx->b));
            cx_push(cg, seq, cx_text(cg, ";\n"));
            /* A PLAIN write evaluates the RHS before the bounds check, matching
             * eval/VM order (eval_index does this deliberately) — so an OOB
             * write with a side-effecting RHS still evaluates it. An
             * AUGMENTED op is the opposite: the VM's index READ faults
             * ('index out of range') before the operand is evaluated, so the
             * check comes first and the RHS runs only in range.
             * A cell element (a TUPLE
             * or, since LG-S2, a sum/protocol) mints its arena copy here via
             * lower_slot_store — the by-value TUPLE shape cannot cast to
             * int64 (probing this exact write caught the raw-cast miscompile
             * that motivated the ct_is_ptr(elem) guard below), and neither
             * can a sum/protocol {tag, obj} PAIR: `ptr` above is false for
             * ct_is_cgproto (it is not in ct_is_ptr's by-pointer list), so
             * without this arm the fallthrough would silently store the raw
             * struct pointer of an unwidened operand — a mis-cast, not a
             * decline (this is the exact site LG-S2's fence-lift probe
             * caught: `gap1_list_sum` failed to compile here). */
            if (n->op != VELO_TOK_ASSIGN) {
                /* `xs[i] += v` / `xs[i] -= v`, the VM's DUP2 / INDEX / RHS /
                 * SET_INDEX order: the READ resolves the index
                 * against the list as it is (an out-of-range read faults
                 * BEFORE the RHS runs), the element's CURRENT
                 * value is read before the RHS (compound_old_decl), and the
                 * STORE resolves the SAME raw index again against the list
                 * as the RHS left it -- `xs[-1] += grow(xs)` writes the new
                 * last element, `xs[1] += shrink(xs)` faults the store's
                 * range check, as SET_INDEX does. Only a numeric element, or a
                 * bool one under `&= |= ^=`, reaches here (the gate admits a
                 * by-pointer element for a plain `=` only). */
                cg_ctype_t lect = container_elem_ctype(idx->a);
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "int64_t velo__ar = velo__ai < 0 ? "
                                    "velo__ai + velo__al->velo__len : "
                                    "velo__ai;\n"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "if (velo__ar < 0 || velo__ar >= "
                                    "velo__al->velo__len) {\n"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "    velo_cgfault_kind(velo__err, "
                                    "VELO_LANG_FAULT_INDEX_RANGE);\n"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "} else {\n"));
                cg->indent++;
                compound_old_decl(
                    cg, seq, lect,
                    cx_text(cg, fl ? "velo_cg_slot_to_f64(velo__al->velo__"
                                     "items[velo__ar])"
                                   : "velo__al->velo__items[velo__ar]"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, fl ? "double velo__av = "
                                       : "int64_t velo__av = "));
                cx_push(cg, seq, lower_store_rhs(cg, mod, n, fl));
                cx_push(cg, seq, cx_text(cg, ";\n"));
                cx_node_t *lval =
                    compound_store_value(cg, n, lect, cx_text(cg, "velo__av"));
                if (fl) {
                    cx_node_t *lslot = cx_seq(cg);
                    cx_push(cg, lslot, cx_text(cg, "velo_cg_f64_to_slot("));
                    cx_push(cg, lslot, lval);
                    cx_push(cg, lslot, cx_text(cg, ")"));
                    lval = lslot;
                }
                /* The store guard: the new value first, and SET_INDEX's
                 * range check and write only when it did not fault. */
                const velo_ast_node_t *const rhs_op[1] = {n->b};
                bool lguard = store_may_fault(cg, n, lect, rhs_op, 1);
                if (lguard) {
                    cx_push(cg, seq, cx_indent(cg));
                    cx_push(cg, seq, cx_text(cg, "int64_t velo__nv = "));
                    cx_push(cg, seq, lval);
                    cx_push(cg, seq, cx_text(cg, ";\n"));
                    cx_push(cg, seq, cx_indent(cg));
                    cx_push(cg, seq,
                            cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
                    cg->indent++;
                    lval = cx_text(cg, "velo__nv");
                }
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "if (velo__ai < 0) velo__ai += "
                                    "velo__al->velo__len;\n"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "if (velo__ai < 0 || velo__ai >= "
                                    "velo__al->velo__len) "
                                    "velo_cgfault_kind(velo__err, "
                                    "VELO_LANG_FAULT_LIST_SETINDEX_RANGE);\n"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "else velo__al->velo__items[velo__ai] = "));
                cx_push(cg, seq, lval);
                cx_push(cg, seq, cx_text(cg, ";\n"));
                if (lguard) {
                    cg->indent--;
                    cx_push(cg, seq, cx_indent(cg));
                    cx_push(cg, seq, cx_text(cg, "}\n"));
                }
                cg->indent--;
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "}\n"));
                cg->indent--;
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "}\n"));
                if (nb != NULL) {
                    nested_store_close(cg, seq);
                }
                return seq;
            }
            cx_push(cg, seq, cx_indent(cg));
            if (ct_slot_cell(container_elem_ctype(idx->a))) {
                cx_push(cg, seq, cx_text(cg, "int64_t velo__av = "));
                cx_push(cg, seq,
                        lower_container_store(
                            cg, mod, idx->a, n->b,
                            velo_lang_store_keeps_record(cg_store_keep(cg, n))
                                ? cg_store_ll_arena(cg, n)
                                : NULL));
            } else {
                /* A long-lived store keeps a copy of the str element in
                 * velo__ll (a placed value is built there already). */
                bool llv = ptr && cg_store_keep(cg, n) == VELO_LANG_KEEP_STR &&
                           !cg_value_placed_long_lived(cg, n->b);
                cx_push(cg, seq,
                        fl    ? cx_text(cg, "double velo__av = ")
                        : llv ? cx_textf(cg,
                                         "int64_t velo__av = "
                                         "velo_cgstr_keep_slot(%s, (int64_t)",
                                         cg_store_ll_arena(cg, n))
                        : ptr ? cx_text(cg, "int64_t velo__av = (int64_t)")
                              : cx_text(cg, "int64_t velo__av = "));
                /* The typed-slot seam: `xs[0] = noop(2)` on a
                 * List[Circle] is a `void` call `(int64_t)` cannot cast;
                 * lower_native_expr_to spells it `(call, NULL)`. */
                cx_push(cg, seq,
                        lower_native_expr_to(cg, mod, n->b,
                                             container_elem_ctype(idx->a)));
                if (llv) {
                    cx_push(cg, seq, cx_text(cg, ")"));
                }
            }
            cx_push(cg, seq, cx_text(cg, ";\n"));
            /* An operand that latched a fault leaves the element alone,
             * as the VM's store never runs. */
            const velo_ast_node_t *const store_ops[3] = {idx->a, idx->b, n->b};
            bool store_guard = cg_seq_operands_may_fault(cg, store_ops, 3);
            if (store_guard) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cx_text(cg, "if (*velo__err == VELO_SUCCESS) "
                                    "{\n"));
                cg->indent++;
            }
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "if (velo__ai < 0) velo__ai += "
                                "velo__al->velo__len;\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "if (velo__ai < 0 || velo__ai >= "
                                "velo__al->velo__len) "
                                "velo_cgfault_kind(velo__err, "
                                "VELO_LANG_FAULT_LIST_SETINDEX_RANGE);\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, fl ? "else velo__al->velo__items[velo__ai] = "
                                     "velo_cg_f64_to_slot(velo__av);\n"
                                   : "else velo__al->velo__items[velo__ai] = "
                                     "velo__av;\n"));
            if (store_guard) {
                cg->indent--;
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "}\n"));
            }
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            if (nb != NULL) {
                nested_store_close(cg, seq);
            }
            return seq;
        }
        /* `x = [… for …]` — build the comprehension directly into the target
         * local (mirrors the LET case). */
        if (n->a->kind == VELO_AST_IDENT && n->op == VELO_TOK_ASSIGN &&
            cg_comp_of(n->b, NULL) != NULL) {
            return lower_comp_bind(cg, mod, n, n->a->text, n->a->text_len);
        }
        if (n->b != NULL && n->b->kind == VELO_AST_TRYPROP &&
            n->a->kind == VELO_AST_IDENT && n->op == VELO_TOK_ASSIGN) {
            /* `x = f() !` — the gate's TRYPROP-root shape (plain `=`). A
             * `x += f() !` is NOT this arm: lower_native_stmt
             * already hoisted its `!` as a nested one (stmt_nested_tryprop),
             * and the generic `+=` below reads the hoisted ok half through
             * the tryprop-subst seam. */
            unsigned k = 0;
            cx_push(cg, seq, lower_eu_tryprop_preamble(cg, mod, n->b, &k));
            cx_push(cg, seq, lower_eu_tryprop_ok_bind(cg, mod, n, k));
            return seq;
        }
        /* Value FIRST (a self-referential `n = f(n)` reads the OLD
         * allocation); a plain `=` then BINDS the target, `+=`/`-=` only
         * mutate it (a use, not a binding — matching the gate's visitor). */
        cx_node_t *val;
        if (n->op == VELO_TOK_ASSIGN) {
            /* Plain `=` to a sum/any local wraps a struct into a {tag, obj}
             * value (`+= / -=` are numeric, no wrap). */
            val = lower_native_expr_to_t(cg, mod, n->b, ctype_of(n->a),
                                         n->a->rtype);
            if (n->a->kind == VELO_AST_IDENT) {
                val = lower_chan_mint_bind(cg, val, n->b, n->a->text,
                                           n->a->text_len);
            }
        } else {
            val = lower_store_rhs(cg, mod, n, ctype_of(n->a) == CT_FLOAT);
        }
        /* The target's spelling, built ONCE: a plain `=` BINDS it (the
         * value was lowered first, above), a `+=`/`-=` reads-and-writes the
         * current one (cg_alloc_use_ident: the path-current allocation, or a
         * frame's member by the target's own stamp). */
        cx_node_t *tgt;
        cg_ctype_t lct = ctype_of(n->a);
        const velo_ast_node_t *lsd = NULL;
        const struct velo_lang_type *llt = NULL;
        if (n->op == VELO_TOK_ASSIGN) {
            lct = binding_ctype(cg, n, &lsd, &llt);
            tgt = cg_alloc_spelling(
                cg,
                cg_alloc_bind(cg, n->a->text, n->a->text_len, lct, lsd, llt),
                n->a->text, n->a->text_len);
        } else {
            llt = n->a->rtype;
            tgt = cg_alloc_use_ident(cg, n->a);
        }
        /* The new value, over the target's current one for a compound op (a
         * local: reading it twice is free, and the read is already first):
         * the plain operator's checked helper (`velo_cgfloordiv_i(x, v,
         * velo__err)`), the wrapping one (`velo_lang_imul(x, v)`), or the raw
         * C infix. */
        bool l_err = false;
        const char *l_checked =
            cg_compound_checked_fn(n, ctype_of(n->a), &l_err);
        const char *l_wrap =
            l_checked == NULL && cg_assign_int_wraps(n, ctype_of(n->a))
                ? cg_int_wrap_fn(n->op)
                : NULL;
        const velo_ast_node_t *const rhs_op[1] = {n->b};
        bool guard = store_may_fault(cg, n, ctype_of(n->a), rhs_op, 1);
        cx_node_t *nv = val;
        if (l_checked != NULL || l_wrap != NULL) {
            nv = cx_seq(cg);
            cx_push(
                cg, nv,
                cx_textf(cg, "%s(", l_checked != NULL ? l_checked : l_wrap));
            cx_push(cg, nv, tgt); /* a leaf: shared, written twice */
            cx_push(cg, nv, cx_text(cg, ", "));
            cx_push(cg, nv, val);
            cx_push(
                cg, nv,
                cx_text(cg, l_checked != NULL && l_err ? ", velo__err)" : ")"));
        } else if (n->op != VELO_TOK_ASSIGN && guard) {
            nv = cx_seq(cg);
            cx_push(cg, nv, cx_text(cg, "("));
            cx_push(cg, nv, tgt);
            cx_push(cg, nv, cx_textf(cg, " %c (", cg_compound_c_op(n->op)));
            cx_push(cg, nv, val);
            cx_push(cg, nv, cx_text(cg, "))"));
        }
        if (guard) {
            /* The store guard: the value lands in a temp of the target's
             * type, and the target keeps its old value when it faulted. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "{\n"));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod, lsd, NULL, llt,
                                 (int)lct, NULL));
            cx_push(cg, seq, cx_text(cg, "velo__nv = "));
            cx_push(cg, seq, nv);
            cx_push(cg, seq, cx_text(cg, ";\n"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS) "));
            cx_push(cg, seq, tgt);
            cx_push(cg, seq, cx_text(cg, " = velo__nv;\n"));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            return seq;
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, tgt);
        cx_push(cg, seq,
                n->op == VELO_TOK_ASSIGN || nv != val
                    ? cx_text(cg, " = ")
                    : cx_text(cg, cg_compound_infix(n->op)));
        cx_push(cg, seq, nv);
        cx_push(cg, seq, cx_text(cg, ";\n"));
        return seq;
    }
    case VELO_AST_YIELD: {
        /* Slice-1 scaffold: eager collect into the minted velo__gen_acc (the
         * generator frame in emit_native_task_one) — the append builtin's
         * exact emission, the value stored into the list's int64 slot per
         * the declared element type. The lazy step transform replaces this
         * in the epic's next slice. */
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_text(cg, "velo_cglist_i64_append(velo__arena, "
                            "velo__gen_acc, "));
        cx_push(cg, seq,
                lower_slot_store(cg, mod,
                                 container_elem_ctype_of(
                                     cg_gen_list_type(cg->cur_native_task)),
                                 n->a));
        cx_push(cg, seq, cx_text(cg, ");\n"));
        /* --trace-gen: the collect forms' (eager and
         * spawned) record is the function-local velo__gtr. A `yield` event
         * is a value HANDED OUT (docs/generators-design.md §3.4), so only
         * when the value did not fault (`yield xs[99]`): the VM
         * faults inside the value and never reaches its yield; the append
         * above stored the fault's zero default, which the fault edge that
         * follows this statement discards with the list. Same guard as the
         * lazy mint's (lower_native_stmt's for-in arm). */
        bool tguard = cg->trace_gen && cg->native_has_fallible;
        if (tguard) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
            cg->indent++;
        }
        cx_push(cg, seq, cg_gen_trace_yield(cg, "&velo__gtr"));
        if (tguard) {
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }
        return seq;
    }
    case VELO_AST_RETURN: {
        if (cg->cur_native_task != NULL && cg->cur_native_task->is_generator &&
            n->a == NULL && cg->in_gen_step) {
            /* Exhaustion inside the STEP driver (possibly nested in a
             * yield-free if the ordinary lowering carried here — the gen
             * walker's edge arm only covers WALKED positions, so this
             * same-kind arm needs the same emission; review Blocker: a
             * return here once dropped every armed defer, leaking a
             * with's handle while the RETURN VALUE still agreed with the
             * VM). */
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, lower_exit_defers(cg, mod, cg_plan_exit(cg, n)));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "return VELO_GEN_DONE;\n"));
            return seq;
        }
        if (cg->cur_native_task != NULL && cg->cur_native_task->is_generator &&
            n->a == NULL) {
            /* A generator's bare return is EXHAUSTION: its value is the
             * collected yields (the checker admits no valued return in one).
             * A SPAWNED generator is on the async path (in_native_main_task):
             * store the result and drain to terminate, exactly as a valued
             * return would — a bare `return velo__gen_acc;` there would exit
             * a velo_task_status_t run_fn with a list pointer. Armed defers
             * emit first (the review-Blocker twin of the step exit above). */
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, lower_exit_defers(cg, mod, cg_plan_exit(cg, n)));
            cx_push(cg, seq, cx_indent(cg));
            if (cg->in_native_main_task) {
                cx_push(cg, seq, cx_text(cg, "velo__t->velo__result = "));
                cx_push(cg, seq,
                        cg_gen_acc_value(cg, mod, cg->cur_native_task));
                cx_push(cg, seq, cx_text(cg, ";\n"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
            } else {
                /* This is EXCLUSIVELY reached
                 * with in_native_main_task false, i.e. through
                 * emit_native_task_one's own eager-collecting form (a
                 * SPAWNED generator's bare return takes the branch above
                 * instead) — the same function that emits this generator's
                 * OWN velo_gen_depth_enter() a few lines above its body.
                 * Calling velo_gen_depth_leave() directly here would skip
                 * it on the other exits this generator's body can take (an
                 * automatic guard bail, an explicit `fail`) and leak the
                 * level onto the THREAD-local counter forever.
                 * So this edge joins the SAME single exit every other
                 * one does (in_gen_eager, checked by
                 * lower_native_error_bail and the FAIL arm too), rather
                 * than calling leave() a second, independent way. */
                if (cg->in_gen_eager) {
                    cx_push(cg, seq, cx_text(cg, "velo__gen_ret = "));
                    cx_push(cg, seq,
                            cg_gen_acc_value(cg, mod, cg->cur_native_task));
                    cx_push(cg, seq, cx_text(cg, ";\n"));
                    cx_push(cg, seq, cx_indent(cg));
                    cx_push(cg, seq, cx_text(cg, "goto velo__gen_leave;\n"));
                } else {
                    cx_push(cg, seq, cx_text(cg, "return "));
                    cx_push(cg, seq,
                            cg_gen_acc_value(cg, mod, cg->cur_native_task));
                    cx_push(cg, seq, cx_text(cg, ";\n"));
                }
            }
            return seq;
        }
        cx_node_t *seq = cx_seq(cg);
        cg_ctype_t retct = task_ret_ctype(cg, cg->cur_native_task);
        if (retct == CT_ERRUNION && n->a == NULL &&
            eu_ok_is_none(task_ret_type(cg->cur_native_task))) {
            /* a bare `return` from a `None ! E` task IS
             * `return None` (the VM's spelling-blind answer): lower the
             * valued twin on a copy, so the one ok-wrap
             * (lower_eu_return_value) and every arm below -- the defer
             * hoist, the result store, the sync return -- serve both. The
             * copy is this escape's own edge (cg_plan_exit's copy rule). */
            velo_ast_node_t none_lit = {0};
            none_lit.kind = VELO_AST_NONE;
            none_lit.line = n->line;
            none_lit.col = n->col;
            velo_ast_node_t valued = *n;
            valued.a = &none_lit;
            cx_push(cg, seq, lower_native_stmt_body(cg, mod, &valued));
            return seq;
        }
        if (retct == CT_VOID && n->a != NULL && n->a->kind == VELO_AST_NONE) {
            /* `return None` in a None task — a literal, nothing
             * to run and nothing to fault; just the bare return. */
            velo_ast_node_t bare = *n;
            bare.a = NULL;
            cx_push(cg, seq, lower_native_stmt_body(cg, mod, &bare));
            return seq;
        }
        if (retct == CT_VOID && n->a != NULL) {
            /* `return g(...)` in a `-> None` task, `g` None too —
             * the checker and gate admit it, but a C `void` function (or a
             * void result slot, or a defer-hoist temp) cannot take a void
             * expression as a value. Run the call as a STATEMENT, record the
             * return's fault site exactly as the valued arms do, then
             * lower the bare `return` — which carries the defers, the
             * with-closes and the sync/async exit shape — by recursing on a
             * copy with the value dropped. */
            velo_ast_node_t eval = *n;
            eval.kind = VELO_AST_EXPR_STMT;
            velo_ast_node_t bare = *n;
            bare.a = NULL;
            cx_push(cg, seq, lower_native_stmt_body(cg, mod, &eval));
            cx_push(cg, seq, lower_return_fault_site(cg, mod, n->a));
            cx_push(cg, seq, lower_native_stmt_body(cg, mod, &bare));
            return seq;
        }
        /* What this return owes on its way out — the defers, LIFO per scope
         * — is the exit plan's, read once here. */
        const velo_lang_exit_t *x = cg_plan_exit(cg, n);
        cg_sync_edge_join_belt(cg, x);
        if (cg_comp_of(n->a, NULL) != NULL) {
            /* `return [comp]` — hoist the comprehension into a
             * temp right here, before any of the arms below (the deferred-
             * value hoist, the errunion wrap, the in_native_main_task
             * result-store, the plain `return`) reads n->a; each of those
             * arms is unmodified below and picks the temp back up through
             * the substitution the moment it lowers n->a as an expression
             * again. */
            cx_push(cg, seq, hoist_comprehension_stmt(cg, mod, n->a));
        }
        /* The open file-`with` closes run FIRST (innermost out), then the
         * defers — the VM's unwind-then-defers order. */
        if (n->a != NULL && n->a->kind == VELO_AST_TRYPROP) {
            /* `return f() !` — hoist, propagate, then return the ok value
             * wrapped in the enclosing union (both are unions; the checker
             * gates the error-set superset).
             *
             * in_native_main_task (despite
             * the name, true for ANY run_fn-shaped async task's own body,
             * not literally only `main`; see its set site in
             * codegen_async.c) decides `return` vs `velo__t->velo__result =
             * …; goto velo__terminate;`, EXACTLY as lower_eu_propagate_proto
             * already decides it for this same TRYPROP's ERROR half a few
             * lines up (lower_eu_tryprop_preamble -> lower_eu_rewrap_store).
             * A bare `return` would be a C error
             * ("incompatible types … but 'velo_task_status_t' was
             * expected") once the enclosing task is async and the
             * TRYPROP's callee is REACHABLE (spawned/called), for a scalar
             * ok half every bit as much as a struct one. */
            unsigned k = 0;
            cx_push(cg, seq, lower_eu_tryprop_preamble(cg, mod, n->a, &k));
            cx_push(cg, seq, lower_return_fault_site(cg, mod, n->a));
            cx_push(cg, seq, lower_exit_defers(cg, mod, x));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_text(cg, cg->in_native_main_task
                                    ? "velo__t->velo__result = ("
                                    : "return ("));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL,
                                 task_ret_type(cg->cur_native_task),
                                 CT_ERRUNION, NULL));
            /* A variant struct returned as the task's sum ok half widens
             * into the tagged pointer, as lower_native_expr_to does. */
            const struct velo_lang_type *rt =
                task_ret_type(cg->cur_native_task);
            const struct velo_lang_type *okt = tsubst_resolve(rt->elem);
            const cg_ctype_t okct = ctype_of_type(okt);
            const velo_ast_node_t *okd =
                cg_struct_widens_to_cgproto(okct, n->a);
            if (okd != NULL) {
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "){ .velo__is_err = 0, .velo__ok = "
                                 "(velo_cgproto){%d, velo__eu%u.velo__ok} "
                                 "};\n",
                                 struct_index(cg, okd), k));
            } else {
                /* an int widened to float casts, a T or None into a
                 * `T | None` ok half wraps, as a bound ok half does */
                cx_push(cg, seq,
                        cx_text(cg, "){ .velo__is_err = 0, .velo__ok = "));
                cx_push(
                    cg, seq,
                    lower_eu_ok_into(cg, mod, n->a, okct, okt,
                                     cx_textf(cg, "velo__eu%u.velo__ok", k)));
                cx_push(cg, seq, cx_text(cg, " };\n"));
            }
            if (cg->in_native_main_task) {
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq, cx_text(cg, "goto velo__terminate;\n"));
            }
            return seq;
        }
        /* The hoist's SHAPE test reads the armed set (any defer, an errdefer
         * included), not the plan's obligations: with only an errdefer armed
         * this return owes nothing, and the hoist is then a no-op temp.
         * Narrowing it to cg_exit_owes_defers drops that temp — an --emit-c
         * change in 5 corpus programs. */
        if (cg->n_eu_defers > 0 && n->a != NULL) {
            /* The return VALUE is captured BEFORE the defer
             * bodies run (the VM's — and Zig/Go's — semantics; emitting the
             * defers first read the variable AFTER a defer mutated it:
             * native 0 vs VM 9, a silent divergence). The value is hoisted
             * into a block-scoped temp typed as the return C type, the
             * defers run, then the temp returns/stores — the exact shape
             * the tryprop path already had via its preamble. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "{\n"));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod,
                                 task_ret_struct(cg, cg->cur_native_task), NULL,
                                 task_ret_type(cg->cur_native_task), (int)retct,
                                 NULL));
            cx_push(cg, seq, cx_text(cg, "velo__dret = "));
            if (retct == CT_ERRUNION) {
                cx_push(cg, seq,
                        lower_eu_return_value(
                            cg, mod, task_ret_type(cg->cur_native_task), n->a));
            } else {
                cx_push(
                    cg, seq,
                    lower_native_expr_to_t(cg, mod, n->a, retct,
                                           task_ret_type(cg->cur_native_task)));
            }
            cx_push(cg, seq, cx_text(cg, ";\n"));
            cx_push(cg, seq, lower_return_fault_site(cg, mod, n->a));
            cx_push(cg, seq, lower_exit_defers(cg, mod, x));
            cx_push(cg, seq, lower_call_rewind(cg, "velo__dret"));
            cx_push(cg, seq, cx_indent(cg));
            if (cg->in_native_main_task) {
                cx_push(cg, seq,
                        cx_text(cg, "velo__t->velo__result = velo__dret;\n"));
                cx_push(cg, seq, cx_indent(cg));
                cx_push(cg, seq,
                        cg->implicit_end_label != NULL
                            ? cx_textf(cg, "goto %s;\n", cg->implicit_end_label)
                            : cx_text(cg, "goto velo__terminate;\n"));
            } else {
                cx_push(cg, seq, cx_text(cg, "return velo__dret;\n"));
            }
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            return seq;
        }
        cx_push(cg, seq, lower_exit_defers(cg, mod, x));
        if (!cg->in_native_main_task && retct != CT_VOID &&
            (return_needs_fault_site(cg, n->a) || cg->call_rewinds)) {
            /* a sync `return <expr>` whose expression can fault
             * evaluates into a block-scoped temp first, so the fault SITE can
             * be recorded between the evaluation and the C `return` (see
             * lower_return_fault_site) — the defer arm's shape above,
             * minus the defers. Both value arms (the error-union wrap and the
             * plain/sum-widened value) are the ones the two returns below
             * emit; only where the value lands differs. */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "{\n"));
            cg->indent++;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_native_type, mod,
                                 task_ret_struct(cg, cg->cur_native_task), NULL,
                                 task_ret_type(cg->cur_native_task), (int)retct,
                                 NULL));
            cx_push(cg, seq, cx_text(cg, "velo__rret = "));
            if (retct == CT_ERRUNION) {
                cx_push(cg, seq,
                        lower_eu_return_value(
                            cg, mod, task_ret_type(cg->cur_native_task), n->a));
            } else {
                cx_push(
                    cg, seq,
                    lower_native_expr_to_t(cg, mod, n->a, retct,
                                           task_ret_type(cg->cur_native_task)));
            }
            cx_push(cg, seq, cx_text(cg, ";\n"));
            cx_push(cg, seq, lower_return_fault_site(cg, mod, n->a));
            cx_push(cg, seq, lower_call_rewind(cg, "velo__rret"));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "return velo__rret;\n"));
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
            return seq;
        }
        if (retct == CT_ERRUNION && !cg->in_native_main_task && n->a != NULL) {
            /* A return from a fallible task: an ok value is wrapped, an
             * already-union one passes through (lower_eu_return_value). */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "return "));
            cx_push(cg, seq,
                    lower_eu_return_value(
                        cg, mod, task_ret_type(cg->cur_native_task), n->a));
            cx_push(cg, seq, cx_text(cg, ";\n"));
            return seq;
        }
        if (!cg->in_native_main_task && n->a == NULL) {
            cx_push(cg, seq, lower_call_rewind(cg, NULL));
        }
        cx_push(cg, seq, cx_indent(cg));
        if (cg->in_native_main_task) {
            /* The entry/async task returns its scheduler status; a value goes
             * to the result field the host reads. A value-less `return` (a None
             * task) writes no result — just drain to the success return. */
            if (n->a != NULL) {
                cx_push(cg, seq, cx_text(cg, "velo__t->velo__result = "));
                if (retct == CT_ERRUNION) {
                    /* A spawned fallible child's return: the result field
                     * holds the union, so an ok value is wrapped into it and
                     * an already-union one passes through — the sync-fn
                     * choice, stored instead of returned. */
                    cx_push(
                        cg, seq,
                        lower_eu_return_value(
                            cg, mod, task_ret_type(cg->cur_native_task), n->a));
                } else {
                    /* Coerce to the RETURN ctype so a concrete struct
                     * returned as a SUM is widened into the {tag, obj}
                     * velo_cgproto the result field expects
                     * (lower_native_expr_to is a no-op otherwise). */
                    cx_push(cg, seq,
                            lower_native_expr_to_t(
                                cg, mod, n->a,
                                task_ret_ctype(cg, cg->cur_native_task),
                                task_ret_type(cg->cur_native_task)));
                }
                cx_push(cg, seq, cx_text(cg, ";\n"));
                cx_push(cg, seq, lower_return_fault_site(cg, mod, n->a));
                cx_push(cg, seq, cx_indent(cg));
            }
            cx_push(cg, seq,
                    cg->implicit_end_label != NULL
                        ? cx_textf(cg, "goto %s;\n", cg->implicit_end_label)
                        : cx_text(cg, "goto velo__terminate;\n"));
        } else if (n->a != NULL) {
            cx_push(cg, seq, cx_text(cg, "return "));
            /* Same widening for a sync function returning a struct AS a sum. */
            cx_push(cg, seq,
                    lower_native_expr_to_t(
                        cg, mod, n->a, task_ret_ctype(cg, cg->cur_native_task),
                        task_ret_type(cg->cur_native_task)));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        } else {
            /* A value-less return in a plain `void` helper function (its
             * CALL scope's rewind is emitted above, before the indent). */
            cx_push(cg, seq, cx_text(cg, "return;\n"));
        }
        return seq;
    }
    case VELO_AST_EXPR_STMT:
        return lower_native_expr_stmt(cg, mod, n);
    case VELO_AST_DEL:
        if (ctype_of(n->a->a) == CT_SHARED) {
            return lower_shared_stmt(cg, mod, n);
        }
        return lower_native_del(cg, mod, n);
    case VELO_AST_TRANSACTION:
        return lower_shared_txn(cg, mod, n);
    case VELO_AST_PASS: {
        /* A statement that does nothing. Emitted as a comment, not a bare
         * `;`, which in generated C reads as a typo: an empty branch should
         * say that it is empty ON PURPOSE. */
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "/* pass */\n"));
        return seq;
    }
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE: {
        cx_node_t *seq = cx_seq(cg);
        const char *kw = n->kind == VELO_AST_BREAK ? "break;\n" : "continue;\n";
        /* THE TARGET is the exit plan's: the loop the walk
         * resolved the label to, or the innermost — the level the VM
         * (loop_level_of) and the async walker (loop_ctx_resolve) read too;
         * no label search of this lowering's own. Resolved
         * FIRST so the escape check below runs
         * uniformly before any of the three shapes commits to emitting (the
         * checker bans a break leaving a defer body on every path it sees;
         * this is the backstop for a compile that skipped it — refusing
         * loudly beats re-entering the defer-body lowering already on the
         * call stack without bound). A target no open frame
         * holds is a plan/lowering disagreement, reported before the escape
         * check, which would otherwise read a NULL target as depth 0. */
        const velo_lang_exit_t *x = cg_plan_exit(cg, n);
        if (x == NULL) {
            return seq;
        }
        const struct sync_loop_ctx *target =
            sync_loop_ctx_resolve(cg->sync_loop_chain, x);
        if (target == NULL && cg->sync_outer_lctx != NULL) {
            /* the target is one of the WALKER's loops around
             * this sync-lowered statement — a goto into its goto machine.
             * A jump re-lowered inside a defer body cannot leave it (the
             * checker's rule; NULL reads as "every loop is outside"). */
            if (defer_body_break_escapes(cg, NULL)) {
                cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                        "'break'/'continue' inside a defer body (the type "
                        "check rejects this; emitting it would recurse "
                        "without bound)");
                return seq;
            }
            cx_push(cg, seq, lower_walker_outer_jump(cg, mod, n, x));
            return seq;
        }
        if (target == NULL) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "internal: the exit plan's break/continue target is not "
                    "an open loop of this lowering");
            return seq;
        }
        if (defer_body_break_escapes(cg, target)) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "'break'/'continue' inside a defer body (the type check "
                    "rejects this; emitting it would recurse without "
                    "bound)");
            return seq;
        }
        /* Exited blocks' defers FIRST (inner scopes; the desugar's close defer
         * is the outermost armed one) — non-error, and the armed set is NOT
         * popped (the loop may re-enter; this edge duplicates bodies like every
         * other). Which defers, in what order, and which levels rewind is the
         * exit plan's: the chain down to the TARGET loop's
         * entry, then its per-level REWINDs — the order the VM emits. */
        if (n->text == NULL) {
            /* Unnamed: reads
             * sync_loop_chain only for its rewind (defers,
             * then the innermost loop's rewind, then the C keyword — a raw
             * `continue;` skips the tail rewind, so it owes its own). */
            cx_push(cg, seq, lower_exit_defers(cg, mod, x));
            cx_push(cg, seq,
                    lower_sync_edge_rewinds(cg, x, target, /*with_target=*/true,
                                            /*target_instance=*/false));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, kw));
            return seq;
        }
        if (target == cg->sync_loop_chain) {
            /* A SAME-LEVEL named target (docs/named-loops.md §8 item 1's
             * "ordinary single-loop case, which must still behave
             * identically to today's unlabeled break"): the literal C
             * keyword already does exactly this. */
            cx_push(cg, seq, lower_exit_defers(cg, mod, x));
            cx_push(cg, seq,
                    lower_sync_edge_rewinds(cg, x, target, /*with_target=*/true,
                                            /*target_instance=*/false));
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, kw));
            return seq;
        }
        /* A genuinely multi-level jump. Sync has no per-level operand-stack
         * residue to walk (unlike the VM's pop_on_break/gen_on_break) and no
         * with-Domain()/coop to cross (a task that reaches this backend's
         * break/continue case can contain neither — see sync_loop_ctx's own
         * doc comment) — so the ENTIRE unwind is this ONE plan chain down to
         * the TARGET's entry, mirroring the VM/async S2/S3 finding
         * exactly: the armed-defer set is a flat, monotonic array the loop
         * nesting never partitions, so one call already crosses every
         * intervening level regardless of how many there are. The `goto`
         * itself does the rest for free: C already treats a jump clean out
         * of N nested loops as leaving every one of them without re-running
         * any of their own re-iteration machinery — exactly DEC-63-3's
         * "every intervening level is break-shaped," with no per-level loop
         * needed here at all. */
        cx_push(cg, seq, lower_exit_defers(cg, mod, x));
        /* every level the jump LEAVES ends its pass here,
         * innermost first; a `break` leaves the target too, while a
         * `continue`'s `goto <cont>` lands right before the target's own
         * tail rewind. */
        cx_push(cg, seq,
                lower_sync_edge_rewinds(cg, x, target,
                                        n->kind == VELO_AST_BREAK,
                                        n->kind == VELO_AST_BREAK));
        cx_push(cg, seq, cx_indent(cg));
        const char *label =
            n->kind == VELO_AST_BREAK ? target->brk_label : target->cont_label;
        if (label == NULL) {
            /* Gate-guaranteed impossibility: the target loop's own label was
             * computed from the very subtree this jump lives in
             * (subtree_has_named_ctrl_beneath_nested_loop, at the target's
             * own entry) — fail loudly rather than emit `goto (null)`. */
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "internal: a named break/continue's target loop has no "
                    "goto label (should have been computed when the target "
                    "loop was entered)");
            return seq;
        }
        /* cx_textf copies; cx_text would borrow a stack buffer owned by the
         * target loop's own (still-live, since it's an ancestor call frame)
         * WHILE/FOR case. */
        cx_push(cg, seq, cx_textf(cg, "goto %s;\n", label));
        return seq;
    }
    case VELO_AST_RAISE:
        /* A parse error since the removal; only a synthetic tree. */
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: 'raise' was removed (errors are values)");
        return cx_seq(cg);
    case VELO_AST_IF: {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if ("));
        cx_push(cg, seq, cx_unparen(lower_native_head_cond(cg, mod, n->a)));
        cx_push(cg, seq, cx_text(cg, ") "));
        /* Allocation state mirrors the checker's branch merge: arms build
         * from the entry state; a divergence falls back to entry (any use
         * after it is checker-poisoned). */
        cg_alloc_save_t entry;
        cg_alloc_save(cg, &entry);
        cx_push(cg, seq, lower_native_block(cg, mod, n->b));
        if (n->c != NULL) {
            cg_alloc_save_t post_then;
            cg_alloc_save(cg, &post_then);
            cg_alloc_restore(cg, &entry);
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "else "));
            if (n->c->kind == VELO_AST_IF) {
                cg->indent--; /* keep `else if` inline */
                cx_push(cg, seq, lower_native_stmt(cg, mod, n->c));
                cg->indent++;
            } else {
                cx_push(cg, seq, lower_native_block(cg, mod, n->c));
            }
            cg_alloc_merge(cg, &post_then, &entry);
        } else {
            cg_alloc_merge(cg, &entry, &entry);
        }
        return seq;
    }
    case VELO_AST_WHILE: {
        cx_node_t *seq = cx_seq(cg);
        /* an eligible iteration scope marks the arena ONCE,
         * here, inside a block of its own (so the C local never sits right
         * after a label), and rewinds on every pass's exit edge. */
        unsigned rewind = cg_loop_rewinds(cg, cg->cur_native_task, n, 0);
        char amark_buf[32];
        const char *amark = NULL;
        if (rewind != 0) {
            snprintf(amark_buf, sizeof amark_buf, "velo__amark%u",
                     cg->scope_mark_seq++);
            amark = amark_buf;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "{\n"));
            cg->indent++;
            cx_push(cg, seq, lower_sync_scope_mark(cg, amark));
        }
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "while ("));
        /* AND the error latch in, so a fault in the body ends the loop.
         *
         * THE BRANCH IS LOAD-BEARING, not leftover from the conjunct being
         * inlined here: the else arm emits the condition WITHOUT the wrapping
         * parens. cg_latch_conjunct already returns "" for a fault-free
         * program, so collapsing to an unconditional call looks equivalent and
         * is not — it would emit `while ((cond))` for every program with
         * nothing fallible, changing 145 examples' output for no reason. */
        if (cg->native_has_fallible) {
            cx_push(cg, seq, cx_text(cg, cg_latch_conjunct(cg)));
            cx_push(cg, seq, cx_text(cg, "("));
            cx_push(cg, seq, lower_native_head_cond(cg, mod, n->a));
            cx_push(cg, seq, cx_text(cg, ")"));
        } else {
            cx_push(cg, seq, cx_unparen(lower_native_expr(cg, mod, n->a)));
        }
        cx_push(cg, seq, cx_text(cg, ") "));
        cg_alloc_save_t entry;
        cg_alloc_save(cg, &entry);

        /* push this loop's own frame (labeled or not) so
         * a nested break/continue can resolve to it, and so a same-level
         * resolved target (`target == cg->sync_loop_chain` at the
         * BREAK/CONTINUE case) is always the true innermost loop. Only a
         * LABELED loop can ever be a multi-level TARGET, so only then is it
         * worth asking whether one actually reaches past a nested loop to
         * name it — an unlabeled loop's frame carries label=NULL and no
         * label strings, at zero extra cost. */
        struct sync_loop_ctx frame = {
            .parent = cg->sync_loop_chain,
            .node = n,
            .pl = cg_plan_loop(cg, cg->cur_native_task, n),
            .lazy = false,
            .depth = cg->sync_loop_chain != NULL
                         ? cg->sync_loop_chain->depth + 1
                         : 0,
            .brk_label = NULL,
            .cont_label = NULL,
            .rewind = rewind,
            .amark = amark,
        };
        char brk_buf[32];
        char cont_buf[32];
        if (n->label != NULL) {
            if (subtree_has_named_ctrl_beneath_nested_loop(
                    n->b, VELO_AST_BREAK, n->label, n->label_len)) {
                snprintf(brk_buf, sizeof brk_buf, "velo__loop%u_brk",
                         cg->sync_loop_seq);
                frame.brk_label = brk_buf;
            }
            if (subtree_has_named_ctrl_beneath_nested_loop(
                    n->b, VELO_AST_CONTINUE, n->label, n->label_len)) {
                snprintf(cont_buf, sizeof cont_buf, "velo__loop%u_cont",
                         cg->sync_loop_seq);
                frame.cont_label = cont_buf;
            }
            if (frame.brk_label != NULL || frame.cont_label != NULL) {
                cg->sync_loop_seq++;
            }
        }
        const struct sync_loop_ctx *saved_chain = cg->sync_loop_chain;
        cg->sync_loop_chain = &frame;

        /* The body's own braces, opened/closed by hand (rather than
         * lower_native_block) so a needed `cont` label can be spliced right
         * before the closing brace: falling through to it — by ordinary
         * flow, or by a `goto` from a nested loop — runs this while's own
         * condition re-test next, exactly a continue for THIS loop. */
        cx_push(cg, seq, cx_text(cg, "{\n"));
        cg->indent++;
        cx_push(cg, seq, lower_block_stmts_scoped(cg, mod, n->b));
        if (frame.cont_label != NULL) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "%s:;\n", frame.cont_label));
        }
        /* The fall-through tail: after the body's own defers (emitted by
         * lower_block_stmts_scoped) and the `cont` label a multi-level
         * continue lands on, before the condition re-test. */
        cx_push(cg, seq,
                lower_scope_rewind(cg, rewind, amark, NULL, NULL, frame.node));
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
        if (rewind != 0) {
            cg->indent--;
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_text(cg, "}\n"));
        }

        cg->sync_loop_chain = saved_chain;
        cg_alloc_merge(cg, &entry, &entry); /* the body may run zero times */
        if (frame.brk_label != NULL) {
            /* Outside the loop entirely: an ordinary exit (the condition
             * goes false) falls straight into it too — the same point a
             * multi-level break's goto reaches, since both mean "this loop
             * is done." */
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "%s:;\n", frame.brk_label));
        }
        return seq;
    }
    case VELO_AST_FOR: {
        /* the iteration scope. A LAZY generator pull is never
         * one (the predicate's lazy-pull clause; it is S4's instance scope),
         * and lower_native_for's lazy arm emits no mark — so it is decided
         * here against the SAME classifier that arm uses, never left to the
         * predicate agreeing with it. */
        unsigned rewind = 0;
        unsigned inst_rewind = 0;
        char amark_buf[32];
        const char *amark = NULL;
        /* lazy or not is checked against the exit plan's loop
         * table — the verdict its GEN_FREE / REWIND obligations, and the VM's
         * own loop head, come from. A disagreement is loud: an edge would
         * otherwise owe an instance this lowering does not hold. */
        const bool lazy =
            !n->flag && native_gen_lazy_callee(n->b, NULL) != NULL;
        const velo_lang_exit_loop_t *pl =
            cg_plan_loop(cg, cg->cur_native_task, n);
        if (pl != NULL && pl->lazy != lazy) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "internal: the exit plan and the loop's own lowering "
                    "disagree on a lazy pull");
            return cx_seq(cg);
        }
        if (!lazy) {
            rewind = cg_loop_rewinds(cg, cg->cur_native_task, n, 0);
        } else {
            /* the lazy pull's INSTANCE scope, decided against
             * the same classifier lower_native_for's lazy arm takes. */
            inst_rewind = cg_instance_rewinds(cg, cg->cur_native_task, n);
        }
        if (rewind != 0 || inst_rewind != 0) {
            snprintf(amark_buf, sizeof amark_buf, "velo__amark%u",
                     cg->scope_mark_seq++);
            amark = amark_buf;
        }

        /* Same shape as WHILE above; the label strings need to outlive the
         * lower_native_for call, so they're locals of THIS case, not that
         * function's. */
        struct sync_loop_ctx frame = {
            .parent = cg->sync_loop_chain,
            .node = n,
            .pl = pl,
            .lazy = lazy,
            .depth = cg->sync_loop_chain != NULL
                         ? cg->sync_loop_chain->depth + 1
                         : 0,
            .brk_label = NULL,
            .cont_label = NULL,
            .rewind = rewind,
            .amark = rewind != 0 ? amark : NULL,
            .inst_rewind = inst_rewind,
            .inst_amark = inst_rewind != 0 ? amark : NULL,
        };
        char brk_buf[32];
        char cont_buf[32];
        if (n->label != NULL) {
            if (subtree_has_named_ctrl_beneath_nested_loop(
                    n->c, VELO_AST_BREAK, n->label, n->label_len)) {
                snprintf(brk_buf, sizeof brk_buf, "velo__loop%u_brk",
                         cg->sync_loop_seq);
                frame.brk_label = brk_buf;
            }
            if (subtree_has_named_ctrl_beneath_nested_loop(
                    n->c, VELO_AST_CONTINUE, n->label, n->label_len)) {
                snprintf(cont_buf, sizeof cont_buf, "velo__loop%u_cont",
                         cg->sync_loop_seq);
                frame.cont_label = cont_buf;
            }
            if (frame.brk_label != NULL || frame.cont_label != NULL) {
                cg->sync_loop_seq++;
            }
        }
        const struct sync_loop_ctx *saved_chain = cg->sync_loop_chain;
        cg->sync_loop_chain = &frame;

        /* lower_native_for reads cg->sync_loop_chain itself to splice a
         * needed `cont` label at the right internal point — its own two
         * loop shapes (the lazy-generator pull and the plain indexed for)
         * close their C loop at different textual spots, so it is the one
         * that knows where "just before this loop's own closing brace"
         * actually is. */
        cx_node_t *seq = lower_native_for(cg, mod, &frame, n);

        cg->sync_loop_chain = saved_chain;
        if (frame.brk_label != NULL) {
            cx_push(cg, seq, cx_indent(cg));
            cx_push(cg, seq, cx_textf(cg, "%s:;\n", frame.brk_label));
        }
        return seq;
    }
    case VELO_AST_MATCH:
        return lower_native_match(cg, mod, n);
    case VELO_AST_BLOCK:
        /* A nested block (the `with … as f:` desugar) — its locals are
         * function-scoped; it IS a defer scope like every block. */
        return lower_block_stmts_scoped(cg, mod, n);
    default:
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "statement not supported by the native backend");
        return cx_text(cg, "");
    }
}

/* Free the fault-site table; called once at emit teardown. */
void
cg_fault_sites_fini(cg_t *cg)
{
    free(cg->fault_sites);
    cg->fault_sites = NULL;
    cg->fault_sites_cap = 0;
    cg->nfault_sites = 0;
}

/* Make room for one more row (doubling). False only on allocation failure. */
static bool
fault_sites_reserve(cg_t *cg)
{
    if (cg->nfault_sites < cg->fault_sites_cap) {
        return true;
    }
    int nc = cg->fault_sites_cap == 0 ? VELO_CG_FAULT_SITES_INIT
                                      : cg->fault_sites_cap * 2;
    struct velo_cg_fault_site *g =
        realloc(cg->fault_sites, (size_t)nc * sizeof *cg->fault_sites);
    if (g == NULL) {
        return false;
    }
    cg->fault_sites = g;
    cg->fault_sites_cap = nc;
    return true;
}

const velo_ast_node_t *
cg_fault_blame(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
               const char **path_out)
{
    *path_out = NULL;
    if (n == NULL || cg->failed) {
        return NULL;
    }
    /* THE FAULT PLAN'S ANSWER (fault_plan.h). */
    const velo_lang_fault_site_t *site =
        cg_plan_site(cg, cg->cur_native_task, n);
    const velo_ast_node_t *open = cg->exit_rec_key;
    if (site == NULL && !cg->failed && open != NULL && open != n &&
        open->kind == n->kind && open->line == n->line && open->col == n->col) {
        /* A stack COPY of the open escape (the RETURN arm's
         * `bare` / `eval` shapes) is its original's site. */
        site = cg_plan_site(cg, cg->cur_native_task, open);
    }
    if (cg->failed) {
        return NULL;
    }
    /* ASSERT FIRST, THEN cg_fail (the park-count check's order). */
    bool planned = site != NULL;
    assert(planned);
    if (!planned) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "internal: the fault plan has no row for this node");
        return NULL;
    }
    n = site->blame;
    if (n == NULL || cg_fault_plan_frameless(cg, cg->cur_native_task)) {
        /* no position of its own: a lambda, a bare desugar, a prelude
         * body (the caller's first-write-wins stamp stands) */
        return NULL;
    }
    if (cg->prog != NULL && cg->prog->mod_paths != NULL &&
        (size_t)mod < cg->prog->nmod_paths) {
        *path_out = cg->prog->mod_paths[mod];
    }
    return n;
}

int
cg_fault_site_index(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const char *path = NULL;
    n = cg_fault_blame(cg, mod, n, &path);
    if (n == NULL) {
        return 0;
    }
    /* Row 0 is the reserved "unknown", so real rows start at 1. */
    if (cg->nfault_sites == 0) {
        if (!fault_sites_reserve(cg)) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "out of memory growing the fault-site table");
            return 0;
        }
        cg->fault_sites[0].path = NULL;
        cg->fault_sites[0].line = 0;
        cg->fault_sites[0].col = 0;
        cg->nfault_sites = 1;
    }
    for (int i = 1; i < cg->nfault_sites; i++) {
        if (cg->fault_sites[i].line == n->line &&
            cg->fault_sites[i].col == n->col &&
            cg->fault_sites[i].path == path) {
            return i;
        }
    }
    /* The table grows; only an allocation failure declines. */
    if (!fault_sites_reserve(cg)) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "out of memory growing the fault-site table");
        return 0;
    }
    int idx = cg->nfault_sites++;
    cg->fault_sites[idx].path = path;
    cg->fault_sites[idx].line = n->line;
    cg->fault_sites[idx].col = n->col;
    return idx;
}

/* Contract and rationale in codegen_stmt_internal.h. */
cx_node_t *
lower_native_fault_jump(cg_t *cg, uint16_t mod)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "if (*velo__err != VELO_SUCCESS) {\n"));
    /* THE SAME EDGE THE REST OF THE BACKEND ALREADY TAKES — main jumps to
     * terminate, a void helper bare-returns, a valued one returns its zero,
     * a generator step returns false: one spelling of a leave
     * (lower_native_error_bail), because a second one is what drifts.
     *
     * Before it, the fault's cleanup (lower_fault_defers, §10 of
     * docs/defer-on-cancel-design.md): every armed defer and errdefer,
     * or in an async run the chain head its terminate runs. Never inside
     * a defer body — `jump` is off there, so a body never re-lowers the
     * statement emitting it. */
    cg->indent++;
    /* WHERE the fault happened (T2b), recorded on the fault path only — so
     * the happy path is byte-identical to what it emitted before.
     *
     * THE SITE IS RECORDED WHERE THE LATCH IS OBSERVED, not where it is
     * set, and that is the whole design: the high-frequency classes (an
     * out-of-range index, a missing key, every checked division) latch
     * inside the fixed `static inline` runtime in cgrt.h / cgobj.h, which
     * is handed the error word and no site. Giving those header helpers a
     * site parameter would buy sub-expression columns; observing at the
     * statement buys every class at once, and it is also the granularity
     * the VM stamps, so the two backends name the same line.
     *
     * The async walker's own fault edges (a failed child's await, a refused
     * spawn, a park's already-latched bail) never reach this function; they
     * read the same cursor from emit_fault_bail_goto. */
    if (cg->cur_fault_site > 0) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg, "velo_cgsite(%d);\n", cg->cur_fault_site));
    }
    cx_push(cg, seq, lower_fault_defers(cg, mod));
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, lower_native_error_bail(cg, mod));
    cg->indent--;
    cx_push(cg, seq, cx_indent(cg));
    cx_push(cg, seq, cx_text(cg, "}\n"));
    return seq;
}

/* Fold a statement's source comments around its lowered body. */
cx_node_t *
lower_native_stmt(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* ARG-SEQUENCING DECLARATION WINDOW. Any arg-sequencing temp a call in
     * THIS statement's own expressions reserves lands in cg->arg_temps at an
     * index >= this mark; its declaration is emitted before the statement
     * below. A nested statement (an if/while body, a match arm) resets and
     * restores this mark itself, so its temps never leak up to a parent — the
     * decls a parent emits are exactly the ones its own direct expressions
     * reserved. Only the declaration is hoisted here; the comma-operator
     * assignment stays at the call site (correct under a conditional arm). */
    int arg_temp_start = cg->n_arg_temps;
    int arg_seq_saved = cg->arg_seq_active;
    cg->arg_seq_active = 1;
    /* An inner window: a function-scope drain (cg_fn_seq_drain) must not
     * take this statement's pending reservations. */
    cg->arg_seq_depth++;
    cx_node_t *seq = cx_seq(cg);
    if (n->lead_comment != NULL) {
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_lead_comment, mod, n, NULL, NULL,
                             cg->indent, NULL));
    }
    /* THE FAULT EDGE: a latched fault must stop the WHOLE task, so a faulting
     * statement LEAVES rather than letting every statement after it skip
     * itself. Pre-guard, the statements after a mid-body fault kept running
     * natively (printing!) while the VM was already dead — the fault_then_code
     * pin.
     *
     * IT JUMPS, NOT SKIPS. Skipping would wrap each statement in
     * `if (*velo__err == VELO_SUCCESS) { … }`, which is correct for a
     * STATEMENT but says nothing about anything that is not one — and the
     * async goto machine is full of evaluations that are not statements: a
     * loop condition, a range bound hoisted into a temp, a match scrutinee, a
     * spawn's arguments, a generator's yield value. Each needed its own guard,
     * and the set of them is not enumerable: the
     * emissions needing a guard are exactly the ones that bypass this
     * function.
     *
     * A jump moves the obligation from every CONSUMER — unbounded, and proven
     * so — to the FAULT SOURCE, which is small and enumerable: a faulted task
     * never reaches a condition, a bound, a scrutinee or a park, because it
     * left here. The per-site guards remain as defence in depth; this is what
     * makes them redundant rather than load-bearing.
     *
     * WHERE IT JUMPS TO differs by shape, and both targets already existed: an
     * async run_fn goes to velo__terminate (where every park bail and the
     * `!`/`fail` edges already go), a sync function returns its zero value
     * (what its own ENTRY guard already emits — both go through
     * lower_native_error_bail, which is the one spelling of a leave).
     * The conversion was measured before it was written: 117 of 145 examples
     * lowered and agreed with only the async half, and all 28 failures were
     * this sync half.
     *
     * RETURN and FAIL are still exempt, and the reason SHARPENS under a jump:
     * they are already leaving, and they carry the result. Guarding them would
     * let a valued function fall off its end (C UB); jumping past them would
     * discard the very value the edge exists to deliver. DEFER only registers.
     * Programs with nothing fallible have no velo__err (and no faults). */
    bool guard = cg->native_has_fallible && n->kind != VELO_AST_RETURN &&
                 n->kind != VELO_AST_FAIL && n->kind != VELO_AST_DEFER;
    /* THIS STATEMENT IS THE FAULT SITE for everything lowered beneath it
     * (T2b) — its own fault edge below, and any async bail the subtree emits
     * (emit_fault_bail_goto reads the same cursor). Saved and restored so the
     * enclosing statement is the site again afterwards. */
    int saved_site = cg->cur_fault_site;
    const velo_ast_node_t *saved_site_node = cg->cur_fault_node;
    if (cg->native_has_fallible) {
        cg->cur_fault_site = cg_fault_site_index(cg, mod, n);
        cg->cur_fault_node = n;
    } else if (cg->native_depth_fatal) {
        /* The fatal recursion guard names this statement (no table row). */
        cg->cur_fault_node = n;
        cg->cur_fault_mod = mod;
    }
    /* The exit plan's S0 recorder key (exit_plan.h), restored with the site
     * below. */
    const velo_ast_node_t *saved_rec = cg_exit_rec_stmt(cg, n);
    /* INSIDE A DEFER BODY THE MODEL STAYS SKIP. The jump edge's first act is
     * to emit the armed defer bodies; taken from inside one, that re-lowers
     * the statement that is emitting it, without bound (a measured stack
     * overflow — see lower_eu_defer_bodies_down_to). Skipping is also the
     * RIGHT answer here, not merely the terminating one: these bodies are
     * already running because the task is leaving, so a fault in one has no
     * further exit to take, and re-running every defer would fire each of
     * them twice. This is exactly what a defer-body statement did before the
     * conversion, so the edge is unchanged for this position. */
    /* BOTH EDGES, and the pair is not redundant — each closes what the other
     * cannot:
     *
     *   SKIP (before) — a statement must not RUN while the latch is set. The
     *   jump's premise is "a faulted task never reaches a statement, because
     *   it left at the fault", and that holds only when the fault SOURCE is
     *   itself a statement. It is not always: a match scrutinee, a loop
     *   iterable, an `if` condition are evaluated as part of a statement, and
     *   the next thing to execute is a statement NESTED INSIDE that same one —
     *   an arm, a body — which the enclosing statement's own edge has not been
     *   reached to stop. Measured: `match open(path, "zz")` faults in the
     *   scrutinee, `velo_cgopen_eu` returns {0} so `velo__is_err` is 0, the
     *   `case f:` arm binds f = NULL, and its `close(f)` SEGFAULTS. HEAD skips
     *   that close; the jump-only form ran it and then checked.
     *
     *   JUMP (after) — a statement that RAISES must leave, so the following
     *   statements never had to be individually guarded and the defers run.
     *   That is the conversion and it is what makes the
     *   per-consumer census unnecessary rather than merely long.
     *
     * The skip is the cheap half (one predictable branch on a flag already in
     * cache) and it is the half that is total: it needs no census of which
     * evaluations can fault, because it guards the statement rather than the
     * evaluation. */
    /* A LEAF statement that cannot fault (the shared may-fault rule,
     * fault_plan.h) latches nothing, so no jump follows it. A compound one
     * keeps its jump whatever its head: it also catches what a nested
     * statement latched without leaving. */
    bool leaf_cannot_fault =
        n->kind != VELO_AST_IF && n->kind != VELO_AST_WHILE &&
        !velo_lang_fault_stmt_may_fault(n, cg_fault_tclass);
    bool jump = guard && cg->in_eu_defer_body == 0 && !leaf_cannot_fault;
    if (guard) {
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "if (*velo__err == VELO_SUCCESS) {\n"));
        cg->indent++;
    }
    /* a `!` nested in this statement's value is hoisted here,
     * inside the skip guard, exactly as a root one is (the same preamble:
     * hoist, error-exit defers, re-wrapped propagate), and the value reads
     * the hoisted union's ok half through the tryprop-subst seam. */
    if (n->kind == VELO_AST_RETURN || n->kind == VELO_AST_FAIL) {
        /* --trace-gen: a frame-ending edge ends every open
         * lazy level BEFORE its value is evaluated -- the VM emits its
         * GEN_FREEs there (emit_return_gen_frees). Here, once per
         * statement: the RETURN arm's re-dispatches of a stack copy go
         * through lower_native_stmt_body, not this function. */
        cx_push(cg, seq, cg_gen_frame_levels_end(cg, n));
    }
    const velo_ast_node_t *nested_prop = stmt_nested_tryprop(cg, mod, n);
    const velo_ast_node_t *saved_tp_node = cg->tryprop_subst_node;
    const char *saved_tp_name = cg->tryprop_subst_name;
    /* One the async walker already hoisted (its error edge leaves a
     * `with Domain()`, emit_async_nested_tryprop_open) is read, not
     * hoisted again. */
    if (nested_prop != NULL && nested_prop != cg->tryprop_subst_node) {
        unsigned k = 0;
        cx_push(cg, seq, lower_eu_tryprop_preamble(cg, mod, nested_prop, &k));
        char tbuf[40];
        int tn = snprintf(tbuf, sizeof tbuf, "velo__eu%u.velo__ok", k);
        cg->tryprop_subst_node = nested_prop;
        cg->tryprop_subst_name = cx_intern(cg, tbuf, tn > 0 ? (uint32_t)tn : 0);
    }
    cx_push(cg, seq, lower_native_stmt_body(cg, mod, n));
    cg->tryprop_subst_node = saved_tp_node;
    cg->tryprop_subst_name = saved_tp_name;
    if (guard) {
        cg->indent--;
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq, cx_text(cg, "}\n"));
    }
    if (guard && cg->in_eu_defer_body != 0 && cg->cur_fault_site > 0) {
        /* A DEFER-BODY statement (where no jump is ever emitted): the
         * skip model above, plus the fault's SITE, so a fault inside a defer
         * body is blamed at the defer statement that faulted — the VM's
         * stamp, and the README's "faulting statement's own position" rule.
         * Every defer body reaches here: the normal exit edges (fall-off,
         * `return`, `break`/`continue`, a `fail`/`!` errdefer run, a Domain
         * or loop-iteration scope) and the cancel-time landings
         * (emit_cancel_chain; DEC-DC-4 (a)), where terminate takes the site
         * AFTER the chain ran; a normal-exit defer fault is thus blamed at the
         * defer, not the CALLER's statement. First-wins, so an inner
         * statement's stamp stands against its enclosing one's. THE INVARIANT
         * THIS NEEDS: every edge that runs defer bodies with a possibly-latched
         * fault must stamp its OWN site first (lower_return_fault_site,
         * lower_fail_value_open, emit_fault_bail_goto) — else a defer statement
         * that was skipped, not one that faulted, wins the slot. Never a jump:
         * the task is already leaving. */
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_textf(cg,
                         "if (*velo__err != VELO_SUCCESS) { velo_cgsite(%d); "
                         "}\n",
                         cg->cur_fault_site));
    }
    if (jump) {
        cx_push(cg, seq, lower_native_fault_jump(cg, mod));
    }

    if (n->trail_comment != NULL) {
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_trail_comment, mod, n, NULL, NULL,
                             cg->indent, NULL));
    }
    cg->cur_fault_site = saved_site;
    cg->cur_fault_node = saved_site_node;
    cg->exit_rec_key = saved_rec;
    cg->arg_seq_active = arg_seq_saved;
    cg->arg_seq_depth--;
    /* Prepend this statement's arg-sequencing temp declarations, at the
     * statement's own indent, then restore the mark for the enclosing
     * statement. The temps are function-scoped C locals used only within this
     * statement's expressions (never across a park), initialised to their
     * zero so a compiler cannot warn about the comma-assignment path.
     *
     * WRAPPED IN A BRACED BLOCK, not spliced in as two bare sibling
     * statements — the SINGLE-STATEMENT BODY of an `if`/`else`/`while` with
     * no block (`else: if len(fields) != ncols: …`) accepts exactly ONE C
     * statement, and a bare declaration immediately after it is not one
     * (`else int64_t velo__aseq2 = 0; …` is a syntax error, as binary-operand
     * sequencing reaches operators this common). A `{ … }` compound statement
     * is legal in EVERY statement position — a block already, or a
     * single-statement slot — so this is unconditionally safe, not merely a fix
     * for the one shape that broke. */
    if (cg->n_arg_temps > arg_temp_start) {
        cx_node_t *outer = cx_seq(cg);
        cx_push(cg, outer, cx_indent(cg));
        cx_push(cg, outer, cx_text(cg, "{\n"));
        cg_arg_temp_flush(cg, mod, outer, arg_temp_start);
        /* `seq` is the CHILD (the lowered statement), pushed after the
         * declarations into `outer`; the arguments are not swapped. */
        // NOLINTNEXTLINE(readability-suspicious-call-argument)
        cx_push(cg, outer, seq);
        cx_push(cg, outer, cx_indent(cg));
        cx_push(cg, outer, cx_text(cg, "}\n"));
        return outer;
    }
    return seq;
}

/* codegen_stmt_internal.h's own declaration has the full contract. */
void
cg_arg_temp_flush(cg_t *cg, uint16_t mod, cx_node_t *seq, int start)
{
    for (int ti = start; ti < cg->n_arg_temps; ti++) {
        const struct velo_cg_arg_temp *t = &cg->arg_temps[ti];
        cx_push(cg, seq, cx_indent(cg));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, mod, t->sdecl, NULL,
                             t->ltype, t->ct, NULL));
        cx_push(cg, seq, cx_text(cg, t->name));
        cx_push(cg, seq, cx_textf(cg, " = %s;\n", ct_zero((cg_ctype_t)t->ct)));
    }
    cg->n_arg_temps = start;
}
