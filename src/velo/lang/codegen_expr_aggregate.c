/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Native expression lowering, the aggregates: the tuple, list, set and dict
 * literals, and index and slice reads. */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "velo/arena.h" /* the C-expression AST is bump-allocated */
#include "velo/lang/ast.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h" /* VELO_TENSOR_MAX_RANK */
#include "velo/lang/type.h"

/* An EMPTY set of @p n's recorded `Set[T]` type: the one copy read by the empty
 * set literal (the VELO_AST_SET arm) and the bare `set()` call
 * (VELO_AST_CALL_BUILTIN_SET_EMPTY) -- a str set, a struct set
 * (through the per-struct `_new`, which dedups by __eq__) or an int-slot set,
 * chosen by the node's ctype, which the checker stamped from the expected type
 * or the join. The gate admits only those three ctypes. */
cx_node_t *
emit_empty_set(cg_t *cg, const velo_ast_node_t *n)
{
    if (ctype_of(n) == CT_SET_STRUCT) {
        char newfn[160];
        char stype[CG_CNAME_BUF_MAX];
        char pargs[96]; /* pool aliases between arena and err */
        set_struct_helper_call(newfn, sizeof newfn, cg, n, "new");
        pool_args_string(cg, pargs, sizeof pargs);
        const struct velo_lang_type *st = tsubst_resolve(n->rtype);
        const struct velo_lang_type *et =
            st != NULL ? tsubst_resolve(st->elem) : NULL;
        (void)keyed_key_cdecl(cg, et, stype, sizeof stype);
        return cx_textf(cg, "%svelo__arena, %svelo__err, (%s*)0, 0)", newfn,
                        pargs, stype);
    }
    return cx_text(cg,
                   ctype_of(n) == CT_SET_STR
                       ? "velo_cgset_str_new(velo__arena, (velo_cgstr **)0, 0)"
                       : "velo_cgset_new(velo__arena, (const int64_t *)0, 0)");
}

cx_node_t *
lower_expr_sequence_literal(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->kind == VELO_AST_TUPLE && ctype_of(n) == CT_TUPLE) {
        /* A HETEROGENEOUS tuple is a by-value compound literal of its
         * per-shape struct — no arena, no slot packing; each position
         * lowers at ITS OWN ctype (int->float widening included via
         * lower_native_expr_to). A uniform tuple falls through to the
         * shared list body below.
         *
         * SEQUENCED like the list/set/dict literals below: a designated-
         * initializer compound literal's element order is UNSPECIFIED
         * too (C11 6.7.9p23 draws no exception for `.field = ` — it is
         * still "the initialization list expressions", the same clause
         * the vararg/kwargs extras arm already turns on), so a return of
         * two effectful calls as a tuple is exactly as at risk as any
         * other multi-element literal. */
        cg_seq_item_t *titems =
            velo_arena_alloc(&cg->cx_arena, n->items.count * sizeof *titems);
        for (size_t i = 0; i < n->items.count; i++) {
            const struct velo_lang_type *pos =
                n->rtype != NULL && i < n->rtype->nelems
                    ? tsubst_resolve(n->rtype->elems[i])
                    : NULL;
            cg_ctype_t pct = ctype_of_type(pos);
            titems[i] = (cg_seq_item_t){
                n->items.items[i],
                lower_native_expr_to_t(cg, mod, n->items.items[i], pct, pos),
                pct, nominal_decl(pos), pos};
        }
        cx_node_t *tpre = NULL;
        if (!cg_seq_group(cg, n, titems, n->items.count, &tpre)) {
            return cx_text(cg, "");
        }
        cx_node_t *ts = cx_seq(cg);
        cx_push(cg, ts, cx_text(cg, "("));
        cx_push(cg, ts,
                cx_delegate2(cg, cx_emit_native_type, mod, NULL, NULL, n->rtype,
                             CT_TUPLE, NULL));
        cx_push(cg, ts, cx_text(cg, "){"));
        for (size_t i = 0; i < n->items.count; i++) {
            cx_push(cg, ts,
                    cx_textf(cg, "%s.velo__p%zu = ", i > 0 ? ", " : "", i));
            cx_push(cg, ts, titems[i].value);
        }
        cx_push(cg, ts, cx_text(cg, "}"));
        return cg_seq_finish(cg, tpre, ts);
    }
    /* `[a, b, …]` / `(a, b, …)` -> a fresh arena list from a C array
     * literal. An empty list passes a null items pointer (a zero-length
     * compound literal is not valid C). */
    if (n->items.count == 0) {
        return cx_text(
            cg, "velo_cglist_i64_new(velo__arena, (const int64_t *)0, 0)");
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, "velo_cglist_i64_new(velo__arena, (int64_t[]){"));
    /* Each element is stored in the 64-bit slot per the list's declared
     * element type: a by-pointer value as its pointer, a float
     * bit-reinterpreted, int/bool/enum directly.
     *
     * SEQUENCED: this compound literal's element
     * order is UNSPECIFIED (C11 6.7.9p23) exactly like the `*args` array
     * lower_call_general already sequences — a slot-stored temp is always
     * CT_INT (no sdecl/ltype), matching that precedent. */
    cg_ctype_t elem_ct = container_elem_ctype(n);
    cg_seq_item_t *litems =
        velo_arena_alloc(&cg->cx_arena, n->items.count * sizeof *litems);
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *el = n->items.items[i];
        litems[i] = (cg_seq_item_t){
            el,
            elem_ct == CT_ERRUNION
                ? lower_slot_store_eu(cg, mod, n->rtype->elem, el)
                : lower_slot_store(cg, mod, elem_ct, el),
            CT_INT, NULL, NULL};
    }
    cx_node_t *lpre = NULL;
    if (!cg_seq_group(cg, n, litems, n->items.count, &lpre)) {
        return cx_text(cg, "");
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (i > 0) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        cx_push(cg, seq, litems[i].value);
    }
    cx_push(cg, seq, cx_textf(cg, "}, %zu)", n->items.count));
    return cg_seq_finish(cg, lpre, seq);
}

cx_node_t *
lower_expr_set_literal(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* `{a, b, …}` -> a fresh arena set (velo_cgset_new / _str_new dedups
     * the C array — by slot for an integer-valued element, by string value
     * for str). Each int-slot element is stored via lower_slot_store per
     * its declared type (int/char directly, a bool as 0/1, an enum as its
     * integer value) — the same slot store the list literal uses, so
     * bool/enum/char elements convert correctly, not just int. */
    bool sstr = ctype_of(n) == CT_SET_STR;
    bool sstruct = ctype_of(n) == CT_SET_STRUCT;
    /* A struct set builds through its per-struct velo_cgset_<S>___I___new,
     * which dedups by value via the element's __eq__ (hence the extra
     * arena/err); its elements are struct pointers (like a str set's), not
     * int64 slot stores. */
    char newfn[160];
    char stype[CG_CNAME_BUF_MAX];
    char pargs[96]; /* pool aliases between arena and err */
    if (n->items.count == 0) {
        return emit_empty_set(cg, n);
    }
    if (sstruct) {
        set_struct_helper_call(newfn, sizeof newfn, cg, n, "new");
        pool_args_string(cg, pargs, sizeof pargs);
        const struct velo_lang_type *st = tsubst_resolve(n->rtype);
        const struct velo_lang_type *et =
            st != NULL ? tsubst_resolve(st->elem) : NULL;
        (void)keyed_key_cdecl(cg, et, stype, sizeof stype);
    }
    cx_node_t *seq = cx_seq(cg);
    if (sstruct) {
        cx_push(cg, seq,
                cx_textf(cg, "%svelo__arena, %svelo__err, (%s[]){", newfn,
                         pargs, stype));
    } else {
        cx_push(cg, seq,
                cx_text(cg, sstr ? "velo_cgset_str_new(velo__arena, "
                                   "(velo_cgstr *[]){"
                                 : "velo_cgset_new(velo__arena, "
                                   "(int64_t[]){"));
    }
    /* SEQUENCED: the same unspecified-order compound
     * literal as the list arm above. A str/struct element is lowered
     * PLAINLY (its own ctype/sdecl/rtype temp), a scalar element is
     * slot-packed first (a CT_INT temp with no sdecl/ltype, matching the
     * list arm and the `*args` extras). */
    cg_ctype_t elem_ct = container_elem_ctype(n);
    cg_seq_item_t *sitems =
        velo_arena_alloc(&cg->cx_arena, n->items.count * sizeof *sitems);
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *el = n->items.items[i];
        if (sstr || sstruct) {
            sitems[i] = cg_seq_key(cg, mod, n, el);
        } else {
            sitems[i] = (cg_seq_item_t){
                el, lower_slot_store(cg, mod, elem_ct, el), CT_INT, NULL, NULL};
        }
    }
    cx_node_t *spre = NULL;
    if (!cg_seq_group(cg, n, sitems, n->items.count, &spre)) {
        return cx_text(cg, "");
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (i > 0) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        cx_push(cg, seq, sitems[i].value);
    }
    cx_push(cg, seq, cx_textf(cg, "}, %zu)", n->items.count));
    return cg_seq_finish(cg, spre, seq);
}

cx_node_t *
lower_expr_dict_literal(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* A dict literal -> velo_cgdict_new (str keys) or velo_cgdict_ii_new
     * (int keys); items alternate key, value. The key array's C type is
     * `velo_cgstr *` for str keys, `int64_t` for int keys. A value is
     * stored in the int64 value slot per its declared type (a by-pointer
     * value as its pointer, a float bit-reinterpreted) — see
     * lower_slot_store. */
    cg_ctype_t dct = ctype_of(n);
    bool ii = dct == CT_DICT_II;
    size_t pairs = n->items.count / 2;
    if (pairs == 0) {
        /* An empty struct-keyed literal is an empty velo_cgdict_ii — no
         * key to compare, so the plain constructor serves. */
        return cx_text(
            cg, dct != CT_DICT_SI
                    ? "velo_cgdict_ii_new(velo__arena, (const int64_t *)0, "
                      "(const int64_t *)0, 0)"
                    : "velo_cgdict_new(velo__arena, (velo_cgstr **)0, (const "
                      "int64_t *)0, 0)");
    }
    cx_node_t *seq = cx_seq(cg);
    if (dct == CT_DICT_STRUCT) {
        /* velo_cgdict_<S>___I___new(arena, err, (struct S *[]){…},
         * (int64_t[]){…}, n) — build-by-set, so a value-duplicate key
         * collapses (last wins), matching the VM literal. */
        char nbuf[160];
        char pargs[96];
        dict_struct_helper_call(nbuf, sizeof nbuf, cg, n, "new");
        pool_args_string(cg, pargs, sizeof pargs);
        const struct velo_lang_type *dt = tsubst_resolve(n->rtype);
        const struct velo_lang_type *kt =
            dt != NULL ? tsubst_resolve(dt->key) : NULL;
        if (keyed_composite_type(kt)) {
            char kc[CG_CNAME_BUF_MAX];
            (void)keyed_key_cdecl(cg, kt, kc, sizeof kc);
            cx_push(cg, seq,
                    cx_textf(cg, "%svelo__arena, %svelo__err, (%s[]){", nbuf,
                             pargs, kc));
        } else {
            cx_push(cg, seq,
                    cx_textf(cg, "%svelo__arena, %svelo__err, (struct ", nbuf,
                             pargs));
            cx_push(
                cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname,
                             kt != NULL && kt->sdecl != NULL ? kt->sdecl->mod_id
                                                             : mod,
                             kt != NULL ? kt->sdecl : NULL, NULL, kt, 0, NULL));
            cx_push(cg, seq, cx_text(cg, " *[]){"));
        }
    } else {
        cx_push(cg, seq,
                cx_text(cg, ii ? "velo_cgdict_ii_new(velo__arena, "
                                 "(int64_t[]){"
                               : "velo_cgdict_new(velo__arena, (velo_cgstr "
                                 "*[]){"));
    }
    /* SEQUENCED as ONE group over the whole
     * interleaved k0,v0,k1,v1,… run, in that source order — the VM
     * compiles a dict literal the same way (compiler.c: one loop over
     * `items` in order, key then value per pair). The two arrays below
     * are two SEPARATE C function arguments (their own relative order
     * also unspecified, on top of each array's own unspecified internal
     * order), so hoisting every element up front, before either array's
     * text is built, is what keeps a key/value pair's own effects — and
     * the pairs' effects on EACH OTHER — in the VM's order regardless of
     * what order the compiler picks for the two arguments or either
     * array's internals. A key is lowered plainly (its own ctype); a
     * value is slot-packed first (a CT_INT temp, matching the list/set
     * arms above). */
    cg_seq_item_t *ditems =
        velo_arena_alloc(&cg->cx_arena, n->items.count * sizeof *ditems);
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *el = n->items.items[i];
        if ((i % 2) == 0) {
            ditems[i] = cg_seq_key(cg, mod, n, el);
        } else {
            ditems[i] =
                (cg_seq_item_t){el, lower_container_store(cg, mod, n, el, NULL),
                                CT_INT, NULL, NULL};
        }
    }
    cx_node_t *dpre = NULL;
    if (!cg_seq_group(cg, n, ditems, n->items.count, &dpre)) {
        return cx_text(cg, "");
    }
    for (size_t i = 0; i < n->items.count; i += 2) {
        if (i > 0) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        cx_push(cg, seq, ditems[i].value);
    }
    cx_push(cg, seq, cx_text(cg, "}, (int64_t[]){"));
    for (size_t i = 1; i < n->items.count; i += 2) {
        if (i > 1) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        cx_push(cg, seq, ditems[i].value);
    }
    cx_push(cg, seq, cx_textf(cg, "}, %zu)", pairs));
    return cg_seq_finish(cg, dpre, seq);
}

cx_node_t *
lower_expr_index(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* `xs[i]` / `s[i]` -> a bounds-checked get (negative index counts from
     * the end, out-of-range faults via the latch), single-evaluating each
     * operand. A string index needs the arena (a fresh 1-char string).
     *
     * LEFT-TO-RIGHT OPERAND SEQUENCING: every arm
     * below reads the BASE and the index/subscript(s) back as two-or-more
     * separate C function-call arguments (a multi-index tensor read's
     * subscripts additionally ride an UNSPECIFIED-order compound-literal
     * initializer, C11 6.7.9p23 — the exact shape `*args`/`**kwargs`
     * already sequences in lower_call_general), so `xs[f()][g()]` is exactly as
     * at risk as any other multi-operand call: measured, `f()` (the OUTER
     * index) ran before `g()` (the inner base's own index) natively,
     * reversed from the VM's source-order `compile_expr(base);
     * compile_expr(index)`. the operand order (which is
     * always `ivals[0]` = the base, `ivals[1..]` = the index/
     * subscript(s) in source order, empty for the constant-fold CT_TUPLE
     * arm below, which reads `n->b` at COMPILE time and never lowers it)
     * and the gather-hoist-read sequence both now go through the shared
     * default sequencer (cg_expr_operands / cg_seq_default_group) rather
     * than a copy local to this function. */
    cx_node_t *seq = cx_seq(cg);
    bool arr_multi = ctype_of(n->a) == CT_ARRAY;
    cx_node_t *ivals[VELO_TENSOR_MAX_RANK + 2] = {NULL};
    size_t nops = 0;
    cx_node_t *ipre = NULL;
    if (ctype_of(n->a) == CT_DICT_STRUCT && keyed_opt_key_type(n->a) != NULL) {
        /* a `T | None` key: lowered to the key's record */
        cg_seq_item_t kops[2] = {cg_seq_plain(cg, mod, n->a),
                                 cg_seq_key(cg, mod, n->a, n->b)};
        if (!cg_seq_group(cg, n, kops, 2, &ipre)) {
            return cx_text(cg, "");
        }
        ivals[0] = kops[0].value;
        ivals[1] = kops[1].value;
        nops = 2;
    } else if (!cg_seq_default_group(cg, mod, n, ivals,
                                     VELO_TENSOR_MAX_RANK + 2, &nops, &ipre)) {
        return cx_text(cg, "");
    }
    size_t nix = nops - 1;
    cx_node_t *ibase = ivals[0];
    if (arr_multi) {
        /* `a[i]` -> the element WIDENED to a double / an int64. The
         * accessor bounds-checks (negative counts from the end) and
         * latches on a violation, so the statement's fault edge reports
         * it at this line — the same granularity the VM stamps. */
        const struct velo_lang_type *at = n->a->rtype;
        if (velo_ast_tensor_index_is_view(n)) {
            /* `t[i]` at a RUN-TIME index — a RANK-REDUCING
             * VIEW, not an element. `velo_cgarray_row` bounds-checks the
             * named axes through `velo_tensor_offset`, the very function
             * the accessor below calls, so an out-of-range row faults at
             * this line exactly as an out-of-range element does. The
             * multi-index rides the same C11 compound literal. */
            cx_push(cg, seq, cx_text(cg, "velo_cgarray_row(velo__arena, "));
            cx_push(cg, seq, ibase);
            cx_push(cg, seq, cx_text(cg, ", (int64_t[]){"));
            for (size_t i = 0; i < nix; i++) {
                cx_push(cg, seq, cx_text(cg, i == 0 ? "" : ", "));
                cx_push(cg, seq, ivals[1 + i]);
            }
            cx_push(cg, seq, cx_textf(cg, "}, INT64_C(%zu), velo__err)", nix));
            return cg_seq_finish(cg, ipre, seq);
        }
        cx_push(cg, seq, cx_textf(cg, "%s(", array_accessor(at, false)));
        cx_push(cg, seq, ibase);
        cx_push(cg, seq,
                cx_textf(cg, ", VELO_DTYPE_%s, (int64_t[]){",
                         array_dtype_name(at)));
        /* A C11 COMPOUND LITERAL carries the multi-index, which is what
         * lets rank 1 and rank n share ONE accessor family rather than
         * needing a per-rank overload. Its lifetime is the enclosing
         * block, so it outlives the call it is an argument to. */
        for (size_t i = 0; i < nix; i++) {
            cx_push(cg, seq, cx_text(cg, i == 0 ? "" : ", "));
            cx_push(cg, seq, ivals[1 + i]);
        }
        cx_push(cg, seq, cx_textf(cg, "}, %zu, velo__err)", nix));
        return cg_seq_finish(cg, ipre, seq);
    }
    if (ctype_of(n->a) == CT_STRING) {
        /* `s[i]` is a fresh 1-char str; `b[i]` is the byte as an int
         * 0..255 (design §4.2 — type_is_bytes reader 6).
         * Same bounds rule and the same latched fault either way. */
        if (type_is_bytes(n->a->rtype)) {
            cx_push(cg, seq, cx_text(cg, "velo_cgstr_byte("));
            cx_push(cg, seq, ibase);
            cx_push(cg, seq, cx_text(cg, ", "));
            cx_push(cg, seq, ivals[1]);
            cx_push(cg, seq, cx_text(cg, ", velo__err)"));
            return cg_seq_finish(cg, ipre, seq);
        }
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_get(velo__arena, "));
        cx_push(cg, seq, ibase);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, ivals[1]);
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
        return cg_seq_finish(cg, ipre, seq);
    }
    if (ctype_of(n->a) == CT_SHARED) {
        cx_push(cg, seq, lower_shared_index(cg, mod, n, ibase, ivals[1]));
        return cg_seq_finish(cg, ipre, seq);
    }
    if (ctype_of(n->a) == CT_DICT_SI || ctype_of(n->a) == CT_DICT_II ||
        ctype_of(n->a) == CT_DICT_STRUCT) {
        /* The value is read back from its int64 slot per the dict's value
         * type: a by-pointer value cast to its C type, a float
         * bit-reinterpreted (see lower_slot_read_open). A struct-keyed
         * read finds BY VALUE via the per-struct helper (which threads
         * the arena its __eq__ call needs). */
        bool sk = ctype_of(n->a) == CT_DICT_STRUCT;
        char gbuf[160];
        if (sk) {
            dict_struct_helper_call(gbuf, sizeof gbuf, cg, n->a, "get");
        }
        cx_node_t *get = cx_seq(cg);
        cx_push(cg, get,
                sk ? cx_textf(cg, "%s", gbuf)
                   : cx_text(cg, ctype_of(n->a) == CT_DICT_SI
                                     ? "velo_cgdict_get("
                                     : "velo_cgdict_ii_get("));
        cx_push(cg, get, ibase);
        cx_push(cg, get, cx_text(cg, ", "));
        cx_push(cg, get, ivals[1]);
        if (sk) {
            char pargs[96]; /* pools only on the struct-helper path */
            pool_args_string(cg, pargs, sizeof pargs);
            cx_push(cg, get,
                    cx_textf(cg, ", velo__arena, %svelo__err)", pargs));
        } else {
            cx_push(cg, get, cx_text(cg, ", velo__err)"));
        }
        /* A missing key latches *velo__err and returns 0 exactly like an
         * out-of-range list index does — lower_fallible_slot_read is the
         * one dispatch point that guards a CT_TUPLE value against it. */
        cx_push(cg, seq, lower_fallible_slot_read(cg, mod, n, get));
        return cg_seq_finish(cg, ipre, seq);
    }
    if (ctype_of(n->a) == CT_RANGE) {
        cx_push(cg, seq, cx_text(cg, "velo_cgrange_at("));
        cx_push(cg, seq, ibase);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, ivals[1]);
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
        return cg_seq_finish(cg, ipre, seq);
    }
    if (ctype_of(n->a) == CT_TUPLE) {
        /* A constant index into a per-shape tuple is a FIELD READ — the
         * checker bounds-checked the fold, so no runtime index, no
         * velo__err. The gate admits only the constant form: `n->b` is
         * read at COMPILE time (never lowered, never one of
         * cg_expr_operands' CT_TUPLE arm's operands), so there is only
         * the one dynamic operand (the base) and nothing to sequence —
         * `ipre` is always NULL here. */
        uint32_t pos = 0;
        if (!tuple_const_pos(n->a->rtype, n->b, &pos)) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "a tuple index did not fold to a constant position");
            return seq;
        }
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, ibase);
        cx_push(cg, seq, cx_textf(cg, ").velo__p%u", (unsigned)pos));
        return cg_seq_finish(cg, ipre, seq);
    }
    /* The element is read back from its int64 slot per the list's element
     * type: a by-pointer value cast to its C type, a float
     * bit-reinterpreted (see lower_slot_read_open). An out-of-range index
     * latches *velo__err and returns 0 — lower_fallible_slot_read is the
     * one dispatch point that guards a CT_TUPLE element against
     * dereferencing that 0 (the backlog bug this fixes). */
    cx_node_t *get = cx_seq(cg);
    cx_push(cg, get, cx_text(cg, "velo_cglist_i64_get("));
    cx_push(cg, get, ibase);
    cx_push(cg, get, cx_text(cg, ", "));
    cx_push(cg, get, ivals[1]);
    cx_push(cg, get, cx_text(cg, ", velo__err)"));
    cx_push(cg, seq, lower_fallible_slot_read(cg, mod, n, get));
    return cg_seq_finish(cg, ipre, seq);
}

cx_node_t *
lower_expr_slice(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* base[start:stop:step] -> a fresh string / int list over a strided
     * walk of the normalised range (Python semantics). The whole container
     * is the value — no per-element slot read. An omitted bound emits its
     * presence flag 0 (and a 0 placeholder the helper ignores). No step
     * (the common case) calls the never-faulting
     * velo_cg{str,list_i64}_slice; a PRESENT step calls the `_step` twin,
     * which threads velo__err (a dynamic zero step faults —
     * node_has_fallible already armed the latch for this node).
     *
     * LEFT-TO-RIGHT OPERAND SEQUENCING (every arm below must sequence):
     * every arm below reads the BASE and the present bound(s) back as
     * separate C function-call arguments, so `xs[f():g():h()]` is exactly
     * as at risk as an INDEX's base+subscripts — measured, natively
     * evaluating right-to-left (step, stop, start, then base) against the
     * VM's source order `compile_expr(base); compile_expr(start);
     * compile_expr(stop); compile_expr(step)` (compiler.c's SLICE arm; the
     * tensor row-range shape below is `compile_expr(base);
     * compile_expr(lo); compile_expr(hi)`, no step, both bounds always
     * present). Sequenced with the SAME default sequencer the INDEX/BINARY
     * arms use (cg_expr_operands / cg_seq_default_group): the base is
     * always first, an OMITTED bound is simply never a member of the group
     * (it has no node to evaluate and stays the literal `0` placeholder
     * below), so the group is base + whichever of start/stop/step are
     * present, in that order. */
    cx_node_t *shared_win = lower_shared_list_slice(cg, mod, n);
    if (shared_win != NULL) {
        return shared_win;
    }
    bool is_str = ctype_of(n->a) == CT_STRING;
    bool has_step = n->items.count > 0;
    cx_node_t *seq = cx_seq(cg);
    if (velo_ast_tensor_slice_is_rows(n)) {
        /* `t[lo:hi]` — the run-time ROW RANGE, which is
         * `t.slice[lo, hi]()`'s own helper with the bounds lowered as
         * ordinary expressions rather than folded constants. The checker
         * has already required both bounds and refused a step, so the
         * literal 1 below is the only step this spelling can have. */
        cx_node_t *trvals[3] = {NULL};
        size_t trcnt = 0;
        cx_node_t *trpre = NULL;
        if (!cg_seq_default_group(cg, mod, n, trvals, 3, &trcnt, &trpre)) {
            return cx_text(cg, "");
        }
        assert(trcnt == 3);
        cx_push(cg, seq, cx_text(cg, "velo_cgarray_slice(velo__arena, "));
        cx_push(cg, seq, trvals[0]);
        cx_push(cg, seq, cx_text(cg, ", (int64_t)("));
        cx_push(cg, seq, trvals[1]);
        cx_push(cg, seq, cx_text(cg, "), (int64_t)("));
        cx_push(cg, seq, trvals[2]);
        cx_push(cg, seq, cx_text(cg, "), INT64_C(1), velo__err)"));
        return cg_seq_finish(cg, trpre, seq);
    }
    bool has_start = n->b != NULL;
    bool has_stop = n->c != NULL;
    cx_node_t *svals[4] = {NULL};
    size_t nops = 0;
    cx_node_t *spre = NULL;
    if (!cg_seq_default_group(cg, mod, n, svals, 4, &nops, &spre)) {
        return cx_text(cg, "");
    }
    size_t si = 1;
    cx_node_t *start_val = has_start ? svals[si++] : NULL;
    cx_node_t *stop_val = has_stop ? svals[si++] : NULL;
    cx_node_t *step_val = has_step ? svals[si++] : NULL;
    cx_push(cg, seq,
            cx_text(cg, has_step ? (is_str ? "velo_cgstr_slice_step("
                                           : "velo_cglist_i64_slice_step(")
                                 : (is_str ? "velo_cgstr_slice("
                                           : "velo_cglist_i64_slice(")));
    cx_push(cg, seq, cx_text(cg, "velo__arena, "));
    cx_push(cg, seq, svals[0]);
    cx_push(cg, seq, cx_text(cg, has_start ? ", 1, " : ", 0, "));
    if (has_start) {
        cx_push(cg, seq, start_val);
    } else {
        cx_push(cg, seq, cx_text(cg, "0"));
    }
    cx_push(cg, seq, cx_text(cg, has_stop ? ", 1, " : ", 0, "));
    if (has_stop) {
        cx_push(cg, seq, stop_val);
    } else {
        cx_push(cg, seq, cx_text(cg, "0"));
    }
    if (has_step) {
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, step_val);
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    } else {
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    return cg_seq_finish(cg, spre, seq);
}
