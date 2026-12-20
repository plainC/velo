/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Native expression lowering, the binary operators: lower_expr_binary sequences
 * the operands once, then picks the C spelling per operator and operand ctype.
 */

#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h"      /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h" /* cg_value_placed_long_lived */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h"  /* velo_dtype_class */
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* The operands of one BINARY node, sequenced once in VM order before any arm
 * runs (lower_expr_binary). A struct, not parameters: every arm reads the same
 * three values and binary_guard_compare rewrites la/lb for the arm after it.
 * @c excluded (and/or, the checked ops) leaves la, lb and pre NULL. */
typedef struct cg_binary_vals {
    cx_node_t *pre; /* the hoisted assignments, NULL when nothing hoisted */
    cx_node_t *la;  /* the C value of n->a */
    cx_node_t *lb;  /* the C value of n->b */
    bool excluded;
} cg_binary_vals_t;

/* Membership `x in c` -> the container's typed lookup (the gate above
 * admits only the containers the backend represents). str is a
 * substring; a List/Set[int] is the list_i64 scan `contains` uses; a
 * Dict lookup is `find(...) >= 0`. Order: contains(container, key). */
static cx_node_t *
lower_binary_in(cg_t *cg, const velo_ast_node_t *n, const cg_binary_vals_t *v)
{
    cg_ctype_t cb = ctype_of(n->b);
    const char *pre = NULL;
    const char *post = ")";
    char sbuf[160]; /* a per-struct helper call: the set's contains,
                       or "(" + the dict's find (fbuf below is sized
                       two under this so the paren always fits) */
    char pargs[96]; /* the pool aliases a per-struct helper threads
                       between arena and err (pool_args_string) */
    pool_args_string(cg, pargs, sizeof pargs);
    char pbuf[224]; /* the built post for the struct arms */
    switch (cb) {
    case CT_STRING:
        /* `int in b` is BYTE membership (type_is_bytes reader 7); a
         * bytes key in a bytes, or a str in a str, is the
         * subsequence/substring test. The checker admits only int/bool
         * or bytes against a bytes, and the gate admits CT_STRING by
         * ctype — this arm is what makes that admission sound for the
         * int key. */
        pre = type_is_bytes(n->b->rtype) && ctype_of(n->a) != CT_STRING
                  ? "velo_cgstr_has_byte("
                  : "velo_cgstr_contains(";
        break;
    case CT_LIST_I64:
        /* A List[str] scans by string VALUE (a linear scan; a
         * Set[str] probes its keyed index instead); a List[float]
         * by FLOAT value (slot_to_f64 + IEEE ==, the census's
         * membership twin of the float-== work); an int/bool list is
         * the raw int64-slot scan. */
        pre = container_elem_ctype(n->b) == CT_STRING
                  ? "velo_cglist_str_contains("
              : container_elem_ctype(n->b) == CT_FLOAT
                  ? "velo_cgset_f64_contains("
                  : "velo_cgset_contains(";
        break;
    case CT_SET_I64:
        /* the keyed probe, not the list scan */
        pre = "velo_cgset_i64_contains(";
        break;
    case CT_SET_STR:
        /* the keyed probe, not the list scan */
        pre = "velo_cgset_str_contains(";
        break;
    case CT_SET_STRUCT:
        /* value membership via the element struct's __eq__ (the
         * per-struct helper takes the extra arena/err it threads). */
        set_struct_helper_call(sbuf, sizeof sbuf, cg, n->b, "contains");
        pre = sbuf;
        snprintf(pbuf, sizeof pbuf, ", velo__arena, %svelo__err)", pargs);
        post = pbuf;
        break;
    case CT_DICT_SI:
        pre = "(velo_cgdict_find(";
        post = ") >= 0)";
        break;
    case CT_DICT_II:
        pre = "(velo_cgdict_ii_find(";
        post = ") >= 0)";
        break;
    case CT_DICT_STRUCT: {
        /* key membership BY VALUE via the key struct's __eq__ (the
         * per-struct helper threads arena/err; find returns an index,
         * hence the >= 0 wrap the scalar dict arms also use). */
        char fbuf[sizeof sbuf - 2]; /* "(" + this fits sbuf */
        dict_struct_helper_call(fbuf, sizeof fbuf, cg, n->b, "find");
        snprintf(sbuf, sizeof sbuf, "(%s", fbuf);
        pre = sbuf;
        snprintf(pbuf, sizeof pbuf, ", velo__arena, %svelo__err) >= 0)", pargs);
        post = pbuf;
        break;
    }
    case CT_ENUM:
        /* `@flags` enum membership: (x & f) == f, in a helper so
         * each operand is evaluated once. */
        pre = "velo_cg_flags_in(";
        break;
    case CT_SHARED:
        pre = "velo_cgshared_has(";
        break;
    default:
        cg_fail(cg, n, VELO_CG_UNSUPPORTED, "unsupported 'in' container");
        return cx_text(cg, "");
    }
    cx_node_t *seq = cx_seq(cg);
    /* cx_textf COPIES (cx_text borrows) — `pre` may be the local sbuf.
     */
    cx_push(cg, seq, cx_textf(cg, "%s", pre));
    cx_push(cg, seq, v->lb); /* the container */
    cx_push(cg, seq, cx_text(cg, ", "));
    /* the key (a shared collection's: its key word). An int key of a float
     * scan is cast to the double parameter explicitly: the conversion the
     * call makes anyway, spelled so MSVC's /W4 (C4244) stays quiet. */
    bool key_widens = cb == CT_LIST_I64 &&
                      container_elem_ctype(n->b) == CT_FLOAT &&
                      ctype_of(n->a) == CT_INT;
    if (key_widens) {
        cx_push(cg, seq, cx_text(cg, "(double)("));
    }
    cx_push(cg, seq,
            cb == CT_SHARED ? lower_shared_key(cg, n->a, v->la) : v->la);
    if (key_widens) {
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    /* cx_textf COPIES — `post` may be the local pbuf. */
    cx_push(cg, seq, cx_textf(cg, "%s", post));
    return cg_seq_finish(cg, v->pre, seq);
}

/* Per-shape structural equality: the _eq helper emitted
 * beside the shape's typedef (a float position compares as a
 * real double — IEEE, the VM's semantics). */
static cx_node_t *
lower_binary_tuple_eq(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                      const cg_binary_vals_t *v)
{
    cx_node_t *seq = cx_seq(cg);
    if (n->op == VELO_TOK_NE) {
        cx_push(cg, seq, cx_text(cg, "!"));
    }
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_tup_cname, mod, NULL, NULL, n->a->rtype,
                         CT_TUPLE, NULL));
    cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "eq("));
    cx_push(cg, seq, v->la);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, v->lb);
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, v->pre, seq);
}

/* `==` / `!=` with a POINTER-payload `T | None` side (DEC-OPT-8): NULL is
 * None. A str / bytes payload compares through velo_cgstr_opt_eq (the VM's
 * EQ_OPT_PTR helper); a container payload meets only None (the checker), so
 * the pointers answer. A None operand is the literal (the checker), NULL. */
static cx_node_t *
lower_binary_opt_ptr_eq(cg_t *cg, const velo_ast_node_t *n,
                        const cg_binary_vals_t *v)
{
    const velo_ast_node_t *on = node_is_nullable(n->a) ? n->a : n->b;
    bool text = ctype_of(on) == CT_STRING;
    bool ne = n->op == VELO_TOK_NE;
    cx_node_t *seq = cx_seq(cg);
    cx_push(
        cg, seq,
        cx_text(cg, text ? (ne ? "!velo_cgstr_opt_eq(" : "velo_cgstr_opt_eq(")
                         : "(("));
    for (int side = 0; side < 2; side++) {
        const velo_ast_node_t *e = side == 0 ? n->a : n->b;
        if (side == 1) {
            cx_push(cg, seq,
                    cx_text(cg, text ? ", " : (ne ? ") != (" : ") == (")));
        }
        if (e->kind == VELO_AST_NONE) {
            cx_push(cg, seq, cx_text(cg, "NULL"));
        } else if (text) {
            cx_push(cg, seq, side == 0 ? v->la : v->lb);
        } else {
            cx_push(cg, seq, cx_text(cg, "(const void *)("));
            cx_push(cg, seq, side == 0 ? v->la : v->lb);
            cx_push(cg, seq, cx_text(cg, ")"));
        }
    }
    cx_push(cg, seq, cx_text(cg, text ? ")" : "))"));
    return cg_seq_finish(cg, v->pre, seq);
}

/* `T | None` `==` / `!=` (docs/optional-design.md DEC-OPT-8). Against a
 * None literal it is the presence test; otherwise both sides as records
 * (a payload value wraps here as `(<name>){true, v}`) through the family's
 * `___I___eq` helper. */
static cx_node_t *
lower_binary_opt_eq(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                    const cg_binary_vals_t *v)
{
    if (node_is_nullable(n->a) || node_is_nullable(n->b)) {
        return lower_binary_opt_ptr_eq(cg, n, v);
    }
    const velo_ast_node_t *on = ctype_of(n->a) == CT_OPTIONAL ? n->a : n->b;
    cx_node_t *seq = cx_seq(cg);
    if (n->a->kind == VELO_AST_NONE || n->b->kind == VELO_AST_NONE) {
        cx_push(cg, seq, cx_text(cg, n->op == VELO_TOK_EQ ? "(!(" : "(("));
        cx_push(cg, seq, on == n->a ? v->la : v->lb);
        cx_push(cg, seq, cx_text(cg, ").velo__present)"));
        return cg_seq_finish(cg, v->pre, seq);
    }
    char name[192];
    if (!opt_cname_buf(cg, on->rtype, name, sizeof name)) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "an optional could not be named natively");
        return cx_text(cg, "");
    }
    cx_push(cg, seq,
            cx_textf(cg, "%s%s" VELO_MANGLE_JOINT_INTERNAL "eq(",
                     n->op == VELO_TOK_NE ? "!" : "", name));
    for (int side = 0; side < 2; side++) {
        const velo_ast_node_t *e = side == 0 ? n->a : n->b;
        cx_node_t *lv = side == 0 ? v->la : v->lb;
        if (side == 1) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        if (ctype_of(e) == CT_OPTIONAL) {
            cx_push(cg, seq, lv);
        } else {
            cx_push(cg, seq, cx_textf(cg, "(%s){true, ", name));
            cx_push(cg, seq, lv);
            cx_push(cg, seq, cx_text(cg, "}"));
        }
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, v->pre, seq);
}

/* Container `==`/`!=` -> the structural-equality helper (the gate
 * admits the int64-slot List/Set and a Dict of int/bool/enum/str
 * value); `!=` negates it. A str VALUE (List[str] / Set[str] /
 * Dict[*,str]) compares by string value; a List is ORDER-dependent, a
 * Set/Dict is not. */
static cx_node_t *
lower_binary_container_eq(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                          const cg_binary_vals_t *v)
{
    cx_node_t *seq = cx_seq(cg);
    if (n->op == VELO_TOK_NE) {
        cx_push(cg, seq, cx_text(cg, "!"));
    }
    bool str_val = container_elem_ctype(n->a) == CT_STRING;
    if (ctype_of(n->a) == CT_SET_STRUCT || ctype_of(n->a) == CT_DICT_STRUCT) {
        /* a composite-keyed Set / Dict (the gate's arm): the family's `eq`,
         * a Dict value by its mode (velo_cgkeyed_dict_eq) */
        bool dict = ctype_of(n->a) == CT_DICT_STRUCT;
        char fbuf[CG_CNAME_BUF_MAX + 64];
        char pargs[96];
        if (dict) {
            dict_struct_helper_call(fbuf, sizeof fbuf, cg, n->a, "eq");
        } else {
            set_struct_helper_call(fbuf, sizeof fbuf, cg, n->a, "eq");
        }
        pool_args_string(cg, pargs, sizeof pargs);
        cx_push(cg, seq, cx_textf(cg, "%s", fbuf));
        cx_push(cg, seq, v->la);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, v->lb);
        if (dict) {
            cx_push(cg, seq,
                    cx_textf(cg, ", %d",
                             str_val                                  ? 1
                             : container_elem_ctype(n->a) == CT_FLOAT ? 2
                                                                      : 0));
        }
        cx_push(cg, seq, cx_textf(cg, ", velo__arena, %svelo__err)", pargs));
        return cg_seq_finish(cg, v->pre, seq);
    }
    /* A float element/value compares per-slot DOUBLES — a raw
     * slot compare is BIT equality, diverging from the VM's
     * IEEE (-0.0/+0.0, NaN). Set[float] does not exist. */
    bool f64_val = container_elem_ctype(n->a) == CT_FLOAT;
    /* a tuple-VALUE container calls the per-shape
     * `_list_eq`/`_dict_eq`/`_dict_ii_eq` helper
     * emit_native_tuple_typedefs emits beside the shape's
     * typedef (the same per-shape `_eq` the bare-tuple arm
     * above calls, wrapped to walk the container) — never a
     * raw slot compare, which would compare the elements'
     * ARENA POINTERS instead of their content. Set[Tuple] does
     * not exist (unhashable), so no CT_SET_* member needs one.
     */
    bool tup_val = container_elem_ctype(n->a) == CT_TUPLE;
    /* a by-value `T | None` element: its family's container `_eq`s, named
     * like the tuple family's (codegen_optional.c) */
    bool opt_val = container_elem_ctype(n->a) == CT_OPTIONAL;
    /* a List/Dict element that is ITSELF a List or
     * Dict — dispatches to the recursive mint
     * (emit_native_nested_container_eq) via emit_nest_cname,
     * called on the OUTER type directly (not the element): the
     * mint IS the whole comparator for that shape, unlike the
     * tuple family just above, which wraps a per-ELEMENT-shape
     * by-value `_eq` and so needs a suffix appended after the
     * element's own name. */
    bool nest_val = container_elem_ctype(n->a) == CT_LIST_I64 ||
                    container_elem_ctype(n->a) == CT_DICT_SI ||
                    container_elem_ctype(n->a) == CT_DICT_II;
    const char *fn = NULL;
    const char *tup_suffix = NULL;
    bool nest_dispatch = false;
    switch (ctype_of(n->a)) {
    case CT_SET_I64:
        fn = "velo_cgset_eq(";
        break;
    case CT_SET_STR:
        fn = "velo_cgset_str_eq(";
        break;
    case CT_DICT_SI:
        if (tup_val || opt_val) {
            tup_suffix = VELO_MANGLE_JOINT_INTERNAL "dict_eq(";
        } else if (nest_val) {
            nest_dispatch = true;
        } else {
            fn = str_val   ? "velo_cgdict_str_eq("
                 : f64_val ? "velo_cgdict_f64_eq("
                           : "velo_cgdict_eq(";
        }
        break;
    case CT_DICT_II:
        if (tup_val || opt_val) {
            tup_suffix = VELO_MANGLE_JOINT_INTERNAL "dict_ii_eq(";
        } else if (nest_val) {
            nest_dispatch = true;
        } else {
            fn = str_val   ? "velo_cgdict_ii_str_eq("
                 : f64_val ? "velo_cgdict_ii_f64_eq("
                           : "velo_cgdict_ii_eq(";
        }
        break;
    default: /* CT_LIST_I64 */
        if (tup_val || opt_val) {
            tup_suffix = VELO_MANGLE_JOINT_INTERNAL "list_eq(";
        } else if (nest_val) {
            nest_dispatch = true;
        } else {
            fn = str_val   ? "velo_cglist_str_eq("
                 : f64_val ? "velo_cglist_f64_eq("
                           : "velo_cglist_i64_eq(";
        }
        break;
    }
    if (nest_dispatch) {
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_nest_cname, mod, NULL, NULL,
                             tsubst_resolve(n->a->rtype), 0, NULL));
        cx_push(cg, seq, cx_text(cg, "("));
    } else if (tup_suffix != NULL && opt_val) {
        char name[VELO_CG_OPT_NAME_BUF];
        if (!opt_cname_buf(cg,
                           container_elem_type_of(tsubst_resolve(n->a->rtype)),
                           name, sizeof name)) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "an optional element type has no C name");
            return cg_seq_finish(cg, v->pre, seq);
        }
        cx_push(cg, seq, cx_copy_n(cg, CX_TEXT, name, (uint32_t)strlen(name)));
        cx_push(cg, seq, cx_text(cg, tup_suffix));
    } else if (tup_suffix != NULL) {
        cx_push(
            cg, seq,
            cx_delegate2(cg, cx_emit_tup_cname, mod, NULL, NULL,
                         container_elem_type_of(tsubst_resolve(n->a->rtype)),
                         CT_TUPLE, NULL));
        cx_push(cg, seq, cx_text(cg, tup_suffix));
    } else {
        cx_push(cg, seq, cx_text(cg, fn));
    }
    cx_push(cg, seq, v->la);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, v->lb);
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, v->pre, seq);
}

/* ELEMENTWISE TENSOR ARITHMETIC — one call into
 * cgarray.h, which mints the result block and runs the SHARED core.
 * The operator is `velo_ast_tensor_binop`'s answer, the same map the
 * gate and the VM compiler read.
 *
 * NOTE the FUSION pass (emit_fused_chain) intercepts a whole CHAIN of
 * these at the STATEMENT level before this arm ever sees the top of
 * it; what reaches here is the unfused form, which is also what the
 * fused statement's own guarded fallback arm emits. */
static cx_node_t *
lower_binary_tensor(cg_t *cg, const velo_ast_node_t *n,
                    const cg_binary_vals_t *v, int top)
{
    bool a_arr = ctype_of(n->a) == CT_ARRAY;
    bool b_arr = ctype_of(n->b) == CT_ARRAY;
    if (a_arr && b_arr) {
        cg->native_has_tensor_kernel = true;
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgtensor_binop(velo__arena, %d, "
                         "VELO_DTYPE_%s, ",
                         top, array_dtype_name(n->rtype)));
        cx_push(cg, seq, v->la);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, v->lb);
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
        return cg_seq_finish(cg, v->pre, seq);
    }
    /* TENSOR-SCALAR BROADCAST. The TENSOR operand is
     * passed as the block and the other as a widened scalar, with the
     * side written as a literal so the helper's branch folds — two of
     * the four operators do not commute, and this is the one place
     * that fact is spelled natively. The cast is what makes an `int`
     * scalar in a float chain round exactly once, at the store, the
     * same widening the VM's I2F performs. A `bool` scalar
     * needs no separate arm here: it is an ordinary C `bool`
     * value with no runtime tag, so the same `(int64_t)`/`(double)`
     * cast converts it exactly like the VM's B2I does explicitly. */
    bool flt = velo_dtype_class((velo_dtype_t)n->rtype->dtype) ==
               VELO_DTYPE_CLASS_FLOAT;
    cx_node_t *seq = cx_seq(cg);
    cg->native_has_tensor_kernel = true;
    cx_push(cg, seq,
            cx_textf(cg,
                     "velo_cgtensor_binop_s%c(velo__arena, %d, "
                     "VELO_DTYPE_%s, ",
                     flt ? 'f' : 'i', top, array_dtype_name(n->rtype)));
    cx_push(cg, seq, a_arr ? v->la : v->lb); /* tn_node */
    cx_push(cg, seq, cx_textf(cg, ", (%s)(", flt ? "double" : "int64_t"));
    cx_push(cg, seq, a_arr ? v->lb : v->la); /* sc_node */
    cx_push(cg, seq, cx_textf(cg, "), %d, velo__err)", a_arr ? 1 : 0));
    return cg_seq_finish(cg, v->pre, seq);
}

/* `s * n`, or `n * s` (@p swapped: the operands were written count first; they
 * are already lowered in source order). */
static cx_node_t *
lower_binary_str_repeat(cg_t *cg, const cg_binary_vals_t *v, bool swapped)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cgstr_repeat(velo__arena, "));
    cx_push(cg, seq, swapped ? v->lb : v->la);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, swapped ? v->la : v->lb);
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, v->pre, seq);
}

/* String `+` (concat) / `==` `!=` (byte compare) / ordering `< <= > >=`
 * (byte-lexicographic, via velo_cgstr_cmp). `!=` negates the eq.
 * (Restricted to these ops so `str or str` still reaches the value-`or`
 * arm below rather than emitting a string equality.) */
static cx_node_t *
lower_binary_str(cg_t *cg, const velo_ast_node_t *n, const cg_binary_vals_t *v)
{
    /* The ordering ops close with a relation against cmp()'s sign; the
     * others are a single call. */
    const char *rel = n->op == VELO_TOK_LT   ? ") < 0)"
                      : n->op == VELO_TOK_LE ? ") <= 0)"
                      : n->op == VELO_TOK_GT ? ") > 0)"
                      : n->op == VELO_TOK_GE ? ") >= 0)"
                                             : ")";
    cx_node_t *seq = cx_seq(cg);
    if (n->op == VELO_TOK_PLUS) {
        /* A long-lived store's value is built straight in its region. */
        bool placed = cg_value_placed_long_lived(cg, n);
        const char *llr = placed ? cg_placed_ll_arena(cg, n) : "velo__arena";
        cx_push(cg, seq,
                n->str_append
                    ? (!placed ? cx_text(cg, "velo_cgstr_append(velo__arena, ")
                               : cx_textf(cg,
                                          "velo_cgstr_append_ll(velo__arena, "
                                          "%s, ",
                                          llr))
                    : cx_textf(cg, "velo_cgstr_concat(%s, ", llr));
    } else if (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) {
        cx_push(cg, seq,
                cx_text(cg, n->op == VELO_TOK_NE ? "!velo_cgstr_eq("
                                                 : "velo_cgstr_eq("));
    } else {
        cx_push(cg, seq, cx_text(cg, "(velo_cgstr_cmp("));
    }
    cx_push(cg, seq, v->la);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, v->lb);
    cx_push(cg, seq, cx_text(cg, rel));
    return cg_seq_finish(cg, v->pre, seq);
}

/* `struct ==/!= None` -> a NULL check on the struct operand; a SUM or
 * PROTOCOL operand is the same test one field in, on the velo_cgproto's
 * obj — the None convention velo_cgproto_copy already reads, and the
 * reason the tag cannot serve is that struct_index starts at 0. */
static cx_node_t *
lower_binary_none_cmp(cg_t *cg, const velo_ast_node_t *n,
                      const cg_binary_vals_t *v)
{
    const velo_ast_node_t *sx = n->a->kind == VELO_AST_NONE ? n->b : n->a;
    cx_node_t *lsx = n->a->kind == VELO_AST_NONE ? v->lb : v->la;
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, lsx);
    if (ct_is_cgproto(ctype_of(sx))) {
        cx_push(cg, seq, cx_text(cg, ".velo__obj"));
    }
    cx_push(cg, seq,
            cx_text(cg, n->op == VELO_TOK_EQ ? " == NULL" : " != NULL"));
    return cg_seq_finish(cg, v->pre, cx_paren(cg, seq));
}

/* A STRUCTURAL sum `==` -> the sum's emitted velo_cgsumeq_<X> helper
 * (emit_native_sum_eq), each operand by value once; a variant struct
 * operand is minted into its {struct_index, pointer} cell. */
static cx_node_t *
lower_binary_sum_eq(cg_t *cg, const velo_ast_node_t *n,
                    const velo_ast_node_t *sum, const cg_binary_vals_t *v)
{
    char fn[CG_CNAME_BUF_MAX + 16];
    sum_eq_cname(fn, sizeof fn, cg, sum);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg, "%s%s(", n->op == VELO_TOK_NE ? "!" : "", fn));
    sum_eq_prefix(cg, seq, false);
    for (int side = 0; side < 2; side++) {
        const velo_ast_node_t *e = side == 0 ? n->a : n->b;
        cx_node_t *lv = side == 0 ? v->la : v->lb;
        if (side == 1) {
            cx_push(cg, seq, cx_text(cg, ", "));
        }
        if (ctype_of(e) == CT_SUM) {
            cx_push(cg, seq, lv);
            continue;
        }
        const struct velo_lang_type *st = tsubst_resolve(e->rtype);
        cx_push(cg, seq,
                cx_textf(cg, "(velo_cgproto){%d, (void *)(",
                         (int)struct_index(cg, st->sdecl)));
        cx_push(cg, seq, lv);
        cx_push(cg, seq, cx_text(cg, ")}"));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, v->pre, seq);
}

/* SAME-SUM `x == y` of an identity sum (or protocol) -> the emitted
 * identity helper (single-eval by value). */
static cx_node_t *
lower_binary_sum_ident(cg_t *cg, const velo_ast_node_t *n,
                       const cg_binary_vals_t *v)
{
    cx_node_t *seq = cx_seq(cg);
    if (n->op == VELO_TOK_NE) {
        cx_push(cg, seq, cx_text(cg, "!"));
    }
    cx_push(cg, seq, cx_text(cg, "velo_cgproto_ident_eq("));
    cx_push(cg, seq, v->la);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, v->lb);
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, v->pre, seq);
}

/* Float `**` -> velo_cgpow_f (cgrt.h -> velo_lang_fpow, float_ops.h,
 * the VM's POW_FLOAT arm; infallible: nan/inf like the interpreter,
 * no error latch), each operand widened to double. An int `**` uses
 * the checked integer power (velo_cgpow_i) below. cgrt.h is in scope
 * here through native_has_math (node_has_math's float `**` arm). */
static cx_node_t *
lower_binary_float_pow(cg_t *cg, const cg_binary_vals_t *v)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cgpow_f((double)("));
    cx_push(cg, seq, v->la);
    cx_push(cg, seq, cx_text(cg, "), (double)("));
    cx_push(cg, seq, v->lb);
    cx_push(cg, seq, cx_text(cg, "))"));
    return cg_seq_finish(cg, v->pre, seq);
}

/* Fallible int/float ops -> a checked helper that latches on its fault
 * (zero divisor / negative exponent / shift out of [0,63]) and
 * single-evaluates each operand. `/` is always float; a float `**`/`//`
 * is handled natively (pow / floor); a float `%` is velo_cgmod_f; the shifts
 * are int-only. The helper short-circuits harmlessly: when it sits under a C
 * `&&`/`||` that never runs it, it is emitted but never evaluated, so `false
 * and (1/0==0)` yields `true` with no latch — do NOT rewrite into an eager
 * form. NULL for any other op; @p takes_doubles says whether the helper's
 * parameters are double. */
static const char *
binary_checked_fn(const velo_ast_node_t *n, bool *takes_doubles)
{
    bool float_arith = ctype_of(n->a) == CT_FLOAT || ctype_of(n->b) == CT_FLOAT;
    *takes_doubles = n->op == VELO_TOK_SLASH ||
                     (float_arith && (n->op == VELO_TOK_SLASHSLASH ||
                                      n->op == VELO_TOK_PERCENT));
    const char *op_fn =
        n->op == VELO_TOK_SLASH ? "velo_cgdiv_f"
        : n->op == VELO_TOK_SLASHSLASH
            ? (float_arith ? "velo_cgfloordiv_f" : "velo_cgfloordiv_i")
        : n->op == VELO_TOK_PERCENT
            ? (float_arith ? "velo_cgmod_f" : "velo_cgmod_i")
        : n->op == VELO_TOK_STARSTAR ? "velo_cgpow_i"
        : n->op == VELO_TOK_SHL      ? "velo_cgshl_i"
        : n->op == VELO_TOK_SHR      ? "velo_cgshr_i"
                                     : NULL;
    return op_fn;
}

static cx_node_t *
lower_binary_checked(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                     const char *op_fn, bool widen)
{
    /* Two call arguments: their evaluation order is unspecified, but
     * correctness does not depend on it — the only side effect is the
     * first-wins error latch (a single VELO_ERROR_LANG_RUNTIME), so the
     * observed result is order-independent. Do not hoist to "fix" it.
     * This is the DELIBERATE exception to the left-to-right sequencing
     * a general task/method/ctor call gets (see call_plan_sequencing,
     * codegen_expr_call.c): these desugared operands carry no user side
     * effect to order, so the temps would be pure noise. A double-parameter
     * helper (@p widen) gets each operand through an explicit cast, the
     * conversion the call makes anyway, so MSVC's /W4 (C4244) stays quiet. */
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, widen ? "%s((double)(" : "%s(", op_fn));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->a));
    cx_push(cg, seq, cx_text(cg, widen ? "), (double)(" : ", "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->b));
    cx_push(cg, seq, cx_text(cg, widen ? "), velo__err)" : ", velo__err)"));
    return seq;
}

/* Hide a comparison's operands from GCC's syntactic -Wtautological-compare and
 * -Wbool-compare patterns: each guard rewrites @p v's operand in place. */
static void
binary_guard_compare(cg_t *cg, const velo_ast_node_t *n, cg_binary_vals_t *v)
{
    /* `(x & C) == C2` / `(x | C) != C2` is a syntactic
     * tautology to GCC's `-Wtautological-compare` ("bitwise comparison
     * always evaluates to true/false") even though `x` is a runtime
     * value — the check is a literal front-end pattern match over the
     * comparison's immediate operands, not an analysis of what the
     * USER'S code can prove. The flag stays fatal in
     * tools/codegen_parity.cflags on purpose (it is what catches an
     * emitter bug collapsing two identities onto one C variable, the
     * SELF-comparison form — `a >= a` — which this leaves untouched), so
     * break only the bitwise-literal match: wrap whichever side is
     * itself `(x & C)`/`(x | C)` in the opaque identity
     * velo_cgbitcmp_opaque (cgrt.h, pulled in by
     * native_has_bitcmp_guard). A plain call is invisible to the front
     * end's STRIP_NOPS (which looks through a cast, not a call) at every
     * optimization level — verified with gcc 15 at -O0 and -O2 — and
     * inlines away, so it costs nothing at runtime. */
    if (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) {
        if (binop_is_literal_bitand_or(n->a)) {
            cx_node_t *wrapped = cx_seq(cg);
            cx_push(cg, wrapped, cx_text(cg, "velo_cgbitcmp_opaque("));
            cx_push(cg, wrapped, v->la);
            cx_push(cg, wrapped, cx_text(cg, ")"));
            v->la = wrapped;
        }
        if (binop_is_literal_bitand_or(n->b)) {
            cx_node_t *wrapped = cx_seq(cg);
            cx_push(cg, wrapped, cx_text(cg, "velo_cgbitcmp_opaque("));
            cx_push(cg, wrapped, v->lb);
            cx_push(cg, wrapped, cx_text(cg, ")"));
            v->lb = wrapped;
        }
    }
    /* `a == a` / `(x & y) == (x & y)` — a genuine
     * self-comparison the user wrote (the SAME pure expression on both
     * sides, node_is_pure_dup) is syntactically a tautology to GCC's
     * `-Wtautological-compare` ("self-comparison always evaluates to
     * true/false") on EVERY one of `==`/`!=`/`<`/`<=`/`>`/`>=` — measured
     * directly (gcc 15, -Wall -Wextra), unlike the bitwise-
     * literal shape just above, which fires only for `==`/`!=`. Kept
     * apart from that guard because neither operand here needs to be a
     * literal at all: `binop_is_literal_bitand_or` is deliberately blind
     * to `(x & y) == (x & y)` (its own doc explains why — that shape is
     * reserved for THIS check, not folded into that one). Only
     * ct_is_selfcmp_wrappable's three ctypes (int/bool/enum) reach this
     * arm — see its own doc for why CT_FLOAT (no warning to defeat in
     * the first place, and the NaN idiom `f == f` must stay a real
     * runtime comparison) falls through to the plain `cop` emission
     * below, unmolested. A CT_STRUCT (pointer-represented)
     * is wrapped in the pointer twin velo_cgptrcmp_opaque instead, which
     * binop_selfcmp_is_ptr selects.
     *
     * Only ONE side needs wrapping — the two sides are, by
     * node_is_pure_dup's own definition, the same value — so this reuses
     * velo_cgbitcmp_opaque (cgrt.h, pulled in by
     * native_has_selfcmp_guard) on `la` alone, same mechanism: a plain
     * call is invisible to the front end's STRIP_NOPS and inlines away at
     * every optimization level. The whole condition is ONE predicate,
     * binop_is_pure_selfcmp, shared with the SCAN above
     * (node_has_selfcmp_guard) so the two cannot drift apart. A
     * `(x & 3) == (x & 3)` can match BOTH this guard and the bitwise
     * one just above, double-wrapping `la` —
     * `velo_cgbitcmp_opaque(velo_cgbitcmp_opaque((x & 3)))` — which is
     * harmless (still an opaque identity, still inlines away) and not
     * worth a special case to avoid. */
    if (binop_is_pure_selfcmp(n)) {
        cx_node_t *wrapped = cx_seq(cg);
        cx_push(cg, wrapped,
                cx_text(cg, binop_selfcmp_is_ptr(n) ? "velo_cgptrcmp_opaque("
                                                    : "velo_cgbitcmp_opaque("));
        cx_push(cg, wrapped, v->la);
        cx_push(cg, wrapped, cx_text(cg, ")"));
        v->la = wrapped;
    }
    /* a bool compared with an int (binop_is_bool_int_cmp,
     * the one predicate the cgrt.h scan reads too) passes the bool side
     * through velo_cgbitcmp_opaque, which widens it to int64_t — the
     * VM's own reading of the bool as 0/1 — and hides it from GCC's
     * `-Wbool-compare` (`b < 7` "always true"), which a plain cast
     * cannot when the bool is itself a comparison or a `!`. */
    if (binop_is_bool_int_cmp(n)) {
        bool a_bool = ctype_of(n->a) == CT_BOOL;
        cx_node_t *wrapped = cx_seq(cg);
        cx_push(cg, wrapped, cx_text(cg, "velo_cgbitcmp_opaque("));
        cx_push(cg, wrapped, a_bool ? v->la : v->lb);
        cx_push(cg, wrapped, cx_text(cg, ")"));
        if (a_bool) {
            v->la = wrapped;
        } else {
            v->lb = wrapped;
        }
    }
    /* `2 ^ 8` (GCC 14+'s -Wxor-used-as-pow keys on two bare
     * integer-constant tokens) needs no guard: every int literal is
     * emitted as `((int64_t)N)` (cx_int64_literal), and a cast operand
     * defeats the heuristic. */
}

/* The right operand of a float `-` goes through velo_lang_fopaque (int_ops.h):
 * GCC folds `0.0 - x` to `-x` when it can prove x is never -0.0 (a converted
 * int or bool, a fabs, a conditional of literals), which is -0.0 for x == +0.0
 * where IEEE 754 and the VM answer +0.0. A literal operand stays bare: the
 * constant fold of `0.0 - 0.0` is exact. */
static void
binary_guard_float_sub(cg_t *cg, const velo_ast_node_t *n, cg_binary_vals_t *v)
{
    const velo_ast_node_t *b = n->b;
    if (b->kind == VELO_AST_UNARY && b->op == VELO_TOK_MINUS) {
        b = b->a;
    }
    if (n->op != VELO_TOK_MINUS || ctype_of(n) != CT_FLOAT ||
        b->kind == VELO_AST_INT || b->kind == VELO_AST_FLOAT) {
        return;
    }
    /* An int or bool converts through an explicit cast, which MSVC's /W4
     * (C4244) needs. */
    bool widen = ctype_of(n->b) != CT_FLOAT;
    cx_node_t *wrapped = cx_seq(cg);
    cx_push(cg, wrapped,
            cx_text(cg, widen ? "velo_lang_fopaque((double)("
                              : "velo_lang_fopaque("));
    cx_push(cg, wrapped, v->lb);
    cx_push(cg, wrapped, cx_text(cg, widen ? "))" : ")"));
    v->lb = wrapped;
}

static cx_node_t *
lower_binary_scalar(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
                    const cg_binary_vals_t *v)
{
    /* `and`/`or` (bool-only) -> C `&&`/`||`. Short-circuit matches the
     * oracle: an un-taken operand's checked division is emitted but
     * never evaluated (so its error latch never fires), so no statement
     * hoisting is needed here. Bitwise `& | ^` map
     * directly; every other native binop maps through native_binop. */
    /* a RUNTIME int64 `+ - *` calls its int_ops.h wrapping
     * helper (cg_binary_int_wraps / cg_int_wrap_fn), the VM's ADD/SUB/
     * MUL_INT: defined wrap with no -fwrapv, and no constant overflow
     * for gcc to fold out of `x - x + INT64_MAX + 1`. The operands were
     * sequenced by lower_expr_binary, so the call's unspecified argument order
     * is moot.
     */
    bool int_wraps =
        n->a == cg->chain_subst_node
            ? !cg->chain_subst_folds && cg_binary_int_wraps_shape(n)
            : cg_binary_int_wraps(n);
    if (int_wraps) {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_textf(cg, "%s(", cg_int_wrap_fn(n->op)));
        cx_push(cg, seq, v->la);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, v->lb);
        cx_push(cg, seq, cx_text(cg, ")"));
        return cg_seq_finish(cg, v->pre, seq);
    }
    const char *cop = n->op == VELO_TOK_KW_AND  ? "&&"
                      : n->op == VELO_TOK_KW_OR ? "||"
                      : n->op == VELO_TOK_AMP   ? "&"
                      : n->op == VELO_TOK_PIPE  ? "|"
                      : n->op == VELO_TOK_CARET ? "^"
                                                : native_binop(n->op);
    cx_node_t *seq = cx_seq(cg);
    /* `and`/`or` are `excluded` (short-circuit — see lower_expr_binary's
     * own comment), so `la`/`lb` are NULL here and must not be read;
     * every other operator reaching this fallback (bitwise `& | ^`, the
     * typed scalar/string/ref comparisons and arithmetic native_binop
     * maps) was sequenced by lower_expr_binary. */
    cx_push(cg, seq, v->excluded ? lower_native_expr(cg, mod, n->a) : v->la);
    cx_push(cg, seq, cx_textf(cg, " %s ", cop));
    cx_push(cg, seq, v->excluded ? lower_native_expr(cg, mod, n->b) : v->lb);
    return cg_seq_finish(cg, v->pre, cx_paren(cg, seq));
}

/* `None == None` / `None != None`: both sides are None, so the answer is the
 * constant True / False. A None-typed call runs first, left to right, for its
 * effect; a None literal or local is not read (no value to lower). Gate:
 * native_expr_ok's BINARY arm (none_operand_ok). */
static cx_node_t *
lower_binary_none_none(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    for (int side = 0; side < 2; side++) {
        const velo_ast_node_t *e = side == 0 ? n->a : n->b;
        if (e->kind == VELO_AST_CALL) {
            cx_push(cg, seq, cx_text(cg, "(void)("));
            cx_push(cg, seq, lower_native_expr(cg, mod, e));
            cx_push(cg, seq, cx_text(cg, "), "));
        }
    }
    cx_push(cg, seq, cx_text(cg, n->op == VELO_TOK_EQ ? "1)" : "0)"));
    return seq;
}

cx_node_t *
lower_expr_binary(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    int64_t wrap_v = 0;
    /* A flat chain's spine node was folded by lower_native_chain_flat. */
    if (n->a != cg->chain_subst_node && cg_fold_wrapped_int(n, &wrap_v)) {
        return cx_int64_literal(cg, wrap_v);
    }
    /* LEFT-TO-RIGHT OPERAND SEQUENCING (native binary-op evaluation
     * order). compiler.c's VELO_AST_BINARY arm always
     * compiles the LEFT operand (`node->a`) before the RIGHT
     * (`node->b`) — the container-equality, tensor, typed-scalar and
     * same-sum-identity arms all do a plain `compile_expr(a);
     * compile_expr(b);` — with exactly ONE exception: `in` pushes the
     * CONTAINER (`node->b`) before the KEY (`node->a`), because
     * MATCH_HASKEY/OP_IN want the key on top. C leaves both a function
     * call's argument order AND most binary operators' own operand
     * order UNSPECIFIED (measured: `nv(1) + nv(2)` happened to agree
     * with the VM on this box, but `-nv(1) + nv(2)` did not — the
     * "small expression, looks safe" case is not a safe case, only an
     * unlucky-to-test one), so an operand with a visible effect can be
     * observed out of order — an f-string's desugared
     * `"" + str(hole0) + "" + str(hole1) + ""` concatenation chain is
     * exactly this shape, one nested `velo_cgstr_concat` call at a
     * time.
     *
     * Sequenced here, ONCE, before any arm runs, using the same
     * mechanism a general call's arguments get (cg_seq_group, shared
     * with the struct-ctor/list/dict literal fixes beside this one):
     * `la`/`lb` are the (possibly hoisted) C values for `n->a`/`n->b`
     * respectively, built in VM order (swapped for `in`), and every arm
     * reads them instead of re-lowering. Deliberately EXCLUDED,
     * so `la`/`lb` stay NULL and the arm must not read them:
     *   - `and`/`or`: short-circuit is the whole point of the C `&&`/
     *     `||` these lower to; eagerly assigning the right operand into
     *     a temp BEFORE the operator would evaluate it even when the
     *     left operand alone decides the result.
     *   - the checked int/float ops (`/` `//` `%` an int `**` `<<`
     *     `>>`): their only shared effect is a first-wins error latch,
     *     already order-independent (see lower_binary_checked) — a
     *     temp there would be pure noise.
     * A float `**` (libc `pow`, no error latch) is NOT excluded: unlike
     * its checked-integer sibling, both operands can carry a real user
     * effect with no shared latch protecting the order.
     *
     * `/ // % **` NEED THE ARRAY CARVE-OUT: velo_ast_tensor_binop maps PLUS,
     * MINUS, STAR, SLASH, SLASHSLASH, PERCENT and STARSTAR to a tensor op, so
     * `a / b` over two Tensor operands is elementwise `velo_cgtensor_binop`/
     * `_binop_s{f,i}` (lower_binary_tensor), NOT the checked scalar
     * `velo_cgdiv_f` this exclusion is about — treating it as excluded left
     * `la`/`lb` NULL for an arm that (like the other tensor arms)
     * unconditionally reads them, a NULL cx_node pushed straight into the
     * output tree (measured: SIGSEGV in cx_write on the very first
     * tensor-division codegen-parity case). SHL/SHR are never in that map, so
     * they need no such carve-out.
     *
     * the exclusion test and the actual gather-hoist-read
     * sequence both now go through the shared default sequencer
     * (cg_binary_excludes_seq / cg_seq_default_group) rather than a copy
     * local to this function -- same operand order, same exclusions, same
     * mechanism. */
    if (n->op == VELO_TOK_KW_IN) {
        cx_node_t *shared_has = lower_shared_list_has(cg, mod, n);
        if (shared_has != NULL) {
            return shared_has;
        }
    }
    if ((n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) &&
        expr_is_none_typed(n->a) && expr_is_none_typed(n->b)) {
        return lower_binary_none_none(cg, mod, n);
    }
    cg_binary_vals_t v = {.excluded = cg_binary_excludes_seq(n)};
    if (!v.excluded && n->op == VELO_TOK_KW_IN &&
        keyed_opt_key_type(n->b) != NULL) {
        /* a `T | None` key: lowered to the key's record (the container
         * first, as the default sequencer orders `in`) */
        cg_seq_item_t ops[2] = {cg_seq_plain(cg, mod, n->b),
                                cg_seq_key(cg, mod, n->b, n->a)};
        if (!cg_seq_group(cg, n, ops, 2, &v.pre)) {
            return cx_text(cg, "");
        }
        v.lb = ops[0].value;
        v.la = ops[1].value;
    } else if (!v.excluded) {
        cx_node_t *bvals[2] = {NULL};
        size_t bcnt = 0;
        if (!cg_seq_default_group(cg, mod, n, bvals, 2, &bcnt, &v.pre)) {
            return cx_text(cg, "");
        }
        assert(bcnt == 2);
        bool in_op = n->op == VELO_TOK_KW_IN;
        v.la = in_op ? bvals[1] : bvals[0];
        v.lb = in_op ? bvals[0] : bvals[1];
    }
    if (n->op == VELO_TOK_KW_IN) {
        return lower_binary_in(cg, n, &v);
    }
    if (n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) {
        cg_ctype_t ct = ctype_of(n->a);
        if (binary_is_optional_eq(n)) {
            return lower_binary_opt_eq(cg, mod, n, &v);
        }
        if (ct == CT_TUPLE && ctype_of(n->b) == CT_TUPLE) {
            return lower_binary_tuple_eq(cg, mod, n, &v);
        }
        if (ct == CT_LIST_I64 || ct == CT_SET_I64 || ct == CT_SET_STR ||
            ct == CT_DICT_SI || ct == CT_DICT_II || ct == CT_SET_STRUCT ||
            ct == CT_DICT_STRUCT) {
            return lower_binary_container_eq(cg, mod, n, &v);
        }
    }
    {
        int top = velo_ast_tensor_binop(n->op);
        if (top >= 0 &&
            (ctype_of(n->a) == CT_ARRAY || ctype_of(n->b) == CT_ARRAY)) {
            return lower_binary_tensor(cg, n, &v, top);
        }
    }
    if ((n->op == VELO_TOK_PLUS || n->op == VELO_TOK_EQ ||
         n->op == VELO_TOK_NE || n->op == VELO_TOK_LT || n->op == VELO_TOK_LE ||
         n->op == VELO_TOK_GT || n->op == VELO_TOK_GE) &&
        ctype_of(n->a) == CT_STRING && ctype_of(n->b) == CT_STRING) {
        return lower_binary_str(cg, n, &v);
    }
    if (n->op == VELO_TOK_STAR &&
        (ctype_of(n->a) == CT_STRING ||
         (ctype_of(n->a) == CT_INT && ctype_of(n->b) == CT_STRING))) {
        return lower_binary_str_repeat(cg, &v, ctype_of(n->a) != CT_STRING);
    }
    if ((n->op == VELO_TOK_EQ || n->op == VELO_TOK_NE) &&
        (n->a->kind == VELO_AST_NONE || n->b->kind == VELO_AST_NONE)) {
        return lower_binary_none_cmp(cg, n, &v);
    }
    const velo_ast_node_t *eq_sum = binary_sum_eq_decl(n);
    if (eq_sum != NULL) {
        return lower_binary_sum_eq(cg, n, eq_sum, &v);
    }
    if (binary_is_same_sum_ident_eq(n)) {
        return lower_binary_sum_ident(cg, n, &v);
    }
    if (n->op == VELO_TOK_STARSTAR &&
        (ctype_of(n->a) == CT_FLOAT || ctype_of(n->b) == CT_FLOAT)) {
        return lower_binary_float_pow(cg, &v);
    }
    bool takes_doubles = false;
    const char *op_fn = binary_checked_fn(n, &takes_doubles);
    if (op_fn != NULL) {
        return lower_binary_checked(cg, mod, n, op_fn, takes_doubles);
    }
    binary_guard_compare(cg, n, &v);
    binary_guard_float_sub(cg, n, &v);
    return lower_binary_scalar(cg, mod, n, &v);
}
