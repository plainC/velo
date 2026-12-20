/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* Native expression lowering, the builtin calls: the copies, file and text
 * operations, dict reads, list and set operations, conversions and math. Each
 * lower_call_* tier returns NULL for a call that is not its own. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "velo/arena.h" /* the C-expression AST is bump-allocated */
#include "velo/lang/ast.h"
#include "velo/lang/codegen_async_internal.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_arms_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/escape.h" /* velo_lang_store_keep_t */
#include "velo/lang/mangle.h" /* the internal joint of the optional helpers */
#include "velo/lang/set_bulk.h"
#include "velo/lang/shared_lower.h" /* velo_lang_shared_reads_one_copy */
#include "velo/lang/string.h"       /* velo_lang_parse_int_literal */
#include "velo/lang/type.h"
#include "velo/types.h"

/* `set(xs)`: a fresh set built from the list's slots in
 * order, deduplicated as the set literal does -- by slot for an
 * int-valued element, by string value for str, by the struct's
 * __eq__/__hash__ through its per-struct helper. The list is
 * lowered ONCE (a single argument, nothing to sequence). */
static cx_node_t *
lower_call_set_from_list(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cg_ctype_t sct = ctype_of(n);
    cx_node_t *seq = cx_seq(cg);
    if (sct == CT_SET_STRUCT) {
        char fromfn[160];
        char pargs[96]; /* pool aliases between arena and err */
        set_struct_helper_call(fromfn, sizeof fromfn, cg, n, "from_list");
        pool_args_string(cg, pargs, sizeof pargs);
        cx_push(cg, seq,
                cx_textf(cg, "%svelo__arena, %svelo__err, ", fromfn, pargs));
    } else {
        cx_push(cg, seq,
                cx_text(cg, sct == CT_SET_STR
                                ? "velo_cgset_str_from_list("
                                  "velo__arena, "
                                : "velo_cgset_from_list(velo__arena, "));
    }
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* `x.copy()`: the SHALLOW copy, one arm per receiver
 * shape native_copy_shape_ok admits. Every arm reuses the dup the
 * task-crossing copy already owns, EXCEPT where that dup is deep
 * (a struct, a sum / protocol): those take the shallow record copy
 * (velo_cgstruct_shallow, velo_cgproto_shallow). A container's dup
 * copies its slots, so an inner list / struct / dict is the SAME
 * object in both, as the VM's copy shares it. The receiver is
 * lowered ONCE. */
static cx_node_t *
lower_call_copy(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *recv = n->items.items[0];
    assert(native_copy_shape_ok(recv)); /* the gate's predicate */
    cx_node_t *seq = cx_seq(cg);
    switch (ctype_of(recv)) {
    case CT_LIST_I64:
        cx_push(cg, seq, cx_text(cg, "velo_cglist_i64_dup("));
        break;
    case CT_SET_I64:
    case CT_SET_STR:
    case CT_SET_STRUCT:
        /* The keyed dup is element-kind agnostic: it re-appends each
         * slot with its CACHED hash, so a str or struct member is the
         * same object and no user __hash__ runs. */
        cx_push(cg, seq, cx_text(cg, "velo_cgset_i64_dup("));
        break;
    case CT_DICT_SI:
        cx_push(cg, seq, cx_text(cg, "velo_cgdict_si_dup("));
        break;
    case CT_DICT_II:
        cx_push(cg, seq, cx_text(cg, "velo_cgdict_ii_dup("));
        break;
    case CT_DICT_STRUCT:
        /* Keys are shared struct pointers; the copy carries the
         * source's cached hashes (the int dup would re-hash by
         * pointer and break every later struct-ops probe). */
        cx_push(cg, seq, cx_text(cg, "velo_cgdict_keyed_dup("));
        break;
    case CT_PROTOCOL:
    case CT_SUM:
        cx_push(cg, seq, cx_text(cg, "velo_cgproto_shallow("));
        break;
    case CT_ARRAY: {
        const char *dt = cg_array_dtype_name(tsubst_resolve(recv->rtype));
        if (dt == NULL) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "an Array copy could not be named natively");
            return seq;
        }
        cx_push(cg, seq,
                cx_textf(cg,
                         "velo_cgarray_copy(velo__arena, "
                         "VELO_DTYPE_%s, ",
                         dt));
        cx_push(cg, seq, lower_native_expr(cg, mod, recv));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    case CT_STRUCT: {
        const velo_ast_node_t *sd = expr_struct(recv);
        if (sd == NULL) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "an unresolved struct in a native copy");
            return seq;
        }
        const struct velo_lang_type *rinst = tsubst_resolve(recv->rtype);
        cx_push(cg, seq, cx_text(cg, "(struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, mod, sd, NULL, rinst, 0,
                             NULL));
        cx_push(cg, seq, cx_text(cg, " *)velo_cgstruct_shallow(velo__arena, "));
        cx_push(cg, seq, lower_native_expr(cg, mod, recv));
        cx_push(cg, seq, cx_text(cg, ", sizeof(struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, mod, sd, NULL, rinst, 0,
                             NULL));
        cx_push(cg, seq, cx_textf(cg, "), %u)", struct_requested_align(sd)));
        return seq;
    }
    default:
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "x.copy() of a value with no native shallow copy");
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, recv));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* `x.deepcopy()`: the DEEP copy into the task's own
 * arena, by the mechanism the DEEPCOPY crossing cell names (E1's
 * per-shape copy: velo_cguser_<S>___I___copy with its seen map,
 * velo_cgproto_copy, the container dups / __rec copies, a tuple's
 * `_copy`, velo_cgarray_copy) -- push_byref_copy_call, the channel
 * send's own mechanism, never a new copier. Each helper seeds ONE
 * fresh seen map per call, so aliases inside the receiver stay
 * aliases and a cycle terminates. The receiver is lowered ONCE. */
static cx_node_t *
lower_call_deepcopy(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *recv = n->items.items[0];
    arg_copy_kind_t kind = ARG_COPY_NONE;
    bool admitted = native_deepcopy_shape_ok(cg, recv, &kind, NULL);
    assert(admitted); /* the gate's predicate */
    cx_node_t *seq = cx_seq(cg);
    if (!admitted) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "x.deepcopy() of a value with no native deep copy");
        return seq;
    }
    /* A value behind a protocol that may hold a File / Socket is refused by
     * the copy (DEC-ND-6): the window opens once the receiver is evaluated
     * and its close faults the statement, the VM's "cannot deep-copy". */
    bool proto = kind == ARG_COPY_CGPROTO;
    if (!(proto || kind == ARG_COPY_STRUCT) ||
        !program_has_refusal_capable(cg)) {
        push_byref_copy_call(cg, seq, mod, kind, ctype_of(recv),
                             tsubst_resolve(recv->rtype), recv, "velo__arena");
        return seq;
    }
    if (!proto) {
        /* the copy's own pointer type back (the close passes a void *) */
        const velo_ast_node_t *sd = expr_struct(recv);
        if (sd == NULL) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "an unresolved struct in a native deep copy");
            return seq;
        }
        cx_push(cg, seq, cx_text(cg, "(struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, mod, sd, NULL,
                             tsubst_resolve(recv->rtype), 0, NULL));
        cx_push(cg, seq, cx_text(cg, " *)"));
    }
    cx_push(cg, seq,
            cx_text(cg, proto ? "velo_cgcross_deep_proto("
                              : "velo_cgcross_deep_ptr("));
    push_byref_copy_call_armed(cg, seq, mod, kind, ctype_of(recv),
                               tsubst_resolve(recv->rtype), recv, "velo__arena",
                               proto ? "velo_cgcross_arm_deep_proto"
                                     : "velo_cgcross_arm_deep_ptr");
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* The set constructors and the shallow and deep copies. */
cx_node_t *
lower_call_copies(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_EMPTY)) {
        return emit_empty_set(cg, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_FROM_LIST)) {
        return lower_call_set_from_list(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_COPY)) {
        return lower_call_copy(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_DEEPCOPY)) {
        return lower_call_deepcopy(cg, mod, n);
    }
    return NULL;
}

/* lines/read/readline fault on a read ERROR (node_has_fallible marks
 * them), so velo__err is always in scope here. */
static cx_node_t *
lower_call_lines(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cg_lines(velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* read(f, n): at most n bytes as one str, "" at EOF. The two operands
 * are sequenced left to right like a call's arguments (a C call's
 * argument order is unspecified). */
static cx_node_t *
lower_call_read_n(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cg_seq_item_t ritems[2] = {cg_seq_plain(cg, mod, n->items.items[0]),
                               cg_seq_plain(cg, mod, n->items.items[1])};
    cx_node_t *rpre = NULL;
    if (!cg_seq_group(cg, n, ritems, 2, &rpre)) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, cx_text(cg, "velo_cg_read_n(velo__arena, "));
    cx_push(cg, seq, ritems[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, ritems[1].value);
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, rpre, seq);
}

/* read(f): the whole remaining file as one str. */
static cx_node_t *
lower_call_read(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cg_read(velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* readline(f): the next line with its newline, "" at EOF. */
static cx_node_t *
lower_call_readline(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cg_readline(velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* stdin and the file readers. */
cx_node_t *
lower_call_file_reads(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    /* File I/O: stdin() mints a handle on fd 0; lines(f) reads a File to
     * EOF (through the core API) into a native List[str]. */
    if (call_is_unshadowed(n, "stdin", 5)) {
        return cx_text(cg, "velo_cg_stdin(velo__files, velo__err)");
    }
    if (call_is_unshadowed(n, "stdout", 6)) {
        return cx_text(cg, "velo_cg_slot_file(velo__files, VELO_STDIO_OUT, "
                           "velo__err)");
    }
    if (call_is_unshadowed(n, "stderr", 6)) {
        return cx_text(cg, "velo_cg_slot_file(velo__files, VELO_STDIO_ERR, "
                           "velo__err)");
    }
    if (call_is_unshadowed(n, "pipe", 4)) {
        return cx_text(cg, "velo_cg_pipe(velo__files, velo__err)");
    }
    if (call_is_unshadowed(n, "pipe_writer", 11)) {
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "velo_cg_pipe_writer(velo__files, "));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
        return seq;
    }
    static const struct {
        const char *name;
        uint32_t len;
        const char *slot;
    } set_slots[] = {{"set_stdin", 9, "VELO_STDIO_IN"},
                     {"set_stdout", 10, "VELO_STDIO_OUT"},
                     {"set_stderr", 10, "VELO_STDIO_ERR"}};
    for (size_t i = 0; i < sizeof set_slots / sizeof set_slots[0]; i++) {
        if (call_is_unshadowed(n, set_slots[i].name, set_slots[i].len)) {
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, cx_text(cg, "velo_cg_set_slot("));
            cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
            cx_push(cg, seq,
                    cx_textf(cg, ", %s, velo__err)", set_slots[i].slot));
            return seq;
        }
    }
    if (cg->native_has_pipe && !cg->io_park_stmt &&
        (call_is_unshadowed(n, "lines", 5) ||
         call_is_unshadowed(n, "read", 4) ||
         call_is_unshadowed(n, "readline", 8))) {
        /* A read with no fill in front of it would block the scheduler. */
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "a File read in a program with a pipe outside a park position");
        return cx_text(cg, "");
    }
    if (call_is_unshadowed(n, "lines", 5)) {
        return lower_call_lines(cg, mod, n);
    }
    if (call_is_unshadowed(n, "read", 4) && n->items.count == 2) {
        return lower_call_read_n(cg, mod, n);
    }
    if (call_is_unshadowed(n, "read", 4)) {
        return lower_call_read(cg, mod, n);
    }
    if (call_is_unshadowed(n, "readline", 8)) {
        return lower_call_readline(cg, mod, n);
    }
    return NULL;
}

/* s.chars() -> List[char]: decode the str into int-represented code
 * points. Fallible (a str is bytes) — threads velo__err. */
static cx_node_t *
lower_call_chars(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (n->rtype != NULL && n->rtype->kind == VELO_LT_ERRUNION) {
        /* a RUNTIME receiver: the union form (EU_FAM_CHARS) */
        cx_node_t *eu = cx_seq(cg);
        cx_push(cg, eu, cx_text(cg, "velo_cgchars_eu(velo__arena, "));
        cx_push(cg, eu, lower_native_expr(cg, mod, n->items.items[0]));
        cx_push(cg, eu, cx_text(cg, ")"));
        return eu;
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cg_chars(velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* b.decode() (DEC-B-6): a RUNTIME receiver carries `str ! ValueError`
 * and goes through the per-program velo_cgdecode_eu wrapper (the
 * velo_cgint_eu shape; EU_FAM_DECODE); a LITERAL receiver was
 * validated by the CHECKER (literal decidability) and is a plain
 * str — the identity again, nothing left to check at run time. The
 * split is the recorded rtype, exactly as int(s)'s two overloads. */
static cx_node_t *
lower_call_decode(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    if (n->rtype != NULL && n->rtype->kind == VELO_LT_ERRUNION) {
        cx_push(cg, seq, cx_text(cg, "velo_cgdecode_eu(velo__arena, "));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    return lower_native_expr(cg, mod, n->items.items[0]);
}

static cx_node_t *
lower_call_bytes_hex(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cg_bytes_hex(velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* bytes(a: Array[U8]) is the EXACT twin of str(Array[U8]) (DEC-B-9):
 * the same helper, the same strided-view rule; bytes(xs: List[int])
 * copies with the 0..255 check that FAULTS (DEC-B-12 — node_has_
 * fallible marks it, so velo__err is in scope). Told apart by the
 * argument's recorded type, as str()'s own array arm is. */
static cx_node_t *
lower_call_bytes(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *barg = n->items.items[0];
    if (barg->kind == VELO_AST_LIST && barg->items.count == 0) {
        /* The inline `bytes([])`: the gate admits the shape with no
         * element ctype to read, so it is the empty bytes outright
         * (nothing to evaluate, nothing that can fault). */
        return cx_text(cg, "velo_cgstr_lit(velo__arena, \"\", 0)");
    }
    if (barg->rtype != NULL && barg->rtype->kind == VELO_LT_ARRAY) {
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_from_u8_array(velo__arena, "));
        cx_push(cg, seq, lower_native_expr(cg, mod, barg));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "velo_cg_bytes_from_list(velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, barg));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

/* s.split(sep) -> List[str]. Fallible (a non-literal empty sep
 * faults) — threads velo__err.
 *
 * SEQUENCED: the receiver and `sep` must not lower as two
 * independent C function-call arguments, with no ordering guarantee,
 * against the VM's fixed source order (compiler.c's generic native
 * dispatch: `for (i = 0; i < node->items.count; i++)
 * compile_expr(items[i])`, the ONE reference order the whole
 * builtin/method family shares once a method call is rewritten to its
 * free form with the receiver riding items[0]) —
 * `noisy_str("a,b,c",1).split(noisy_str(",",2))` measured native
 * printing `read 2`/`read 1`, the VM `read 1`/`read 2`. Sequenced with
 * Gathered with cg_seq_call_default. */
static cx_node_t *
lower_call_split(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *splitnodes[3] = {
        n->items.items[0], n->items.items[1],
        n->items.count == 3 ? n->items.items[2] : NULL};
    cx_node_t *splitvals[3];
    cx_node_t *splitpre = NULL;
    size_t nargs = n->items.count;
    if (!cg_seq_call_default(cg, mod, n, splitnodes, nargs, splitvals,
                             &splitpre)) {
        return cx_text(cg, "");
    }
    bool rev = call_is(n, VELO_AST_CALL_BUILTIN_RSPLIT);
    bool plain = nargs == 2 && !rev;
    cx_push(cg, seq,
            cx_text(cg, plain ? "velo_cg_split(velo__arena, "
                              : "velo_cg_split_n(velo__arena, "));
    cx_push(cg, seq, splitvals[0]);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, splitvals[1]);
    if (!plain) { /* the maxsplit (-1: all) and the direction */
        cx_push(cg, seq, cx_text(cg, ", "));
        if (nargs == 3) {
            cx_push(cg, seq, splitvals[2]);
        } else {
            cx_push(cg, seq, cx_text(cg, "-1"));
        }
        cx_push(cg, seq, cx_text(cg, rev ? ", true" : ", false"));
    }
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, splitpre, seq);
}

/* s.splitlines() -> List[str]. Never faults (no velo__err arg). */
static cx_node_t *
lower_call_splitlines(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_cg_splitlines(velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* The str and bytes methods that build a list or convert. */
cx_node_t *
lower_call_text(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is(n, VELO_AST_CALL_BUILTIN_CHARS)) {
        return lower_call_chars(cg, mod, n);
    }
    /* The bytes conversions (docs/bytes-design.md §5).
     * s.encode() is the IDENTITY: one representation, so the
     * receiver's own lowering IS the bytes value — no call, no copy. */
    if (call_is(n, VELO_AST_CALL_BUILTIN_ENCODE)) {
        return lower_native_expr(cg, mod, n->items.items[0]);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_DECODE)) {
        return lower_call_decode(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_BYTES_HEX)) {
        return lower_call_bytes_hex(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_BYTES)) {
        return lower_call_bytes(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SPLIT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_RSPLIT)) {
        return lower_call_split(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SPLITLINES)) {
        return lower_call_splitlines(cg, mod, n);
    }
    return NULL;
}

/* d.keys()/d.values() -> a fresh int64-slot list in insertion order. */
static cx_node_t *
lower_call_dict_keys_values(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    /* A struct-keyed dict shares the ii views verbatim — a view
     * copies slots, no key compare runs. */
    bool si = ctype_of(n->items.items[0]) == CT_DICT_SI;
    bool keys = call_is(n, VELO_AST_CALL_BUILTIN_DICT_KEYS);
    cx_push(cg, seq,
            cx_text(cg, si ? (keys ? "velo_cgdict_si_keys(velo__arena, "
                                   : "velo_cgdict_si_values(velo__arena, ")
                           : (keys ? "velo_cgdict_ii_keys(velo__arena, "
                                   : "velo_cgdict_ii_values(velo__arena, ")));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* @ref dict_get_wraps_found (codegen_expr_internal.h). */
bool
dict_get_wraps_found(const velo_ast_node_t *n)
{
    return n->items.count == 2 && ctype_of(n) == CT_OPTIONAL &&
           container_elem_ctype(n->items.items[0]) != CT_OPTIONAL;
}

/* `d.get(k)` over a by-value V (an int column read as `int | None`): the
 * found slot (`___I___get_ptr`, NULL on a miss) wrapped by the family's
 * `___I___from_ptr`. */
static cx_node_t *
lower_call_dict_get_wrapped(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    const velo_ast_node_t *d = n->items.items[0];
    char oname[192];
    char gbuf[160];
    if (!opt_cname_buf(cg, n->rtype, oname, sizeof oname)) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "an optional get() result could not be named");
        return cx_text(cg, "");
    }
    bool sk = ctype_of(d) == CT_DICT_STRUCT;
    if (sk) {
        dict_struct_helper_call(gbuf, sizeof gbuf, cg, d, "get_ptr");
    } else {
        snprintf(gbuf, sizeof gbuf,
                 "velo_cgdict_%s" VELO_MANGLE_JOINT_INTERNAL "get_ptr(",
                 ctype_of(d) == CT_DICT_SI ? "si" : "ii");
    }
    cg_seq_item_t getops[2] = {
        cg_seq_plain(cg, mod, d),                  /* dict */
        cg_seq_key(cg, mod, d, n->items.items[1]), /* key */
    };
    cx_node_t *getpre = NULL;
    if (!cg_seq_group(cg, n, getops, 2, &getpre)) {
        return cx_text(cg, "");
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_textf(cg, "%s" VELO_MANGLE_JOINT_INTERNAL "from_ptr(%s", oname,
                     gbuf));
    cx_push(cg, seq, getops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, getops[1].value);
    if (sk) {
        char pargs[96];
        pool_args_string(cg, pargs, sizeof pargs);
        cx_push(cg, seq, cx_textf(cg, ", velo__arena, %svelo__err))", pargs));
    } else {
        cx_push(cg, seq, cx_text(cg, "))"));
    }
    return cg_seq_finish(cg, getpre, seq);
}

/* d.get(k, default) -> the value slot at k, or the default slot; read
 * back per V (a by-pointer value cast, a float bit-reinterpreted). The
 * default is lowered in SLOT form (like a stored value).
 *
 * SEQUENCED: dict/key/default must not lower as three
 * independent C function-call arguments, unordered against the VM's
 * fixed source order `compile_expr(dict); compile_expr(key);
 * compile_expr(default)` (compiler.c's dedicated `get` arm).
 * Sequenced with the SAME cg_seq_group helper the other builtin
 * arms use; the default's item matches the list/set/dict LITERAL
 * elements' own slot-packed shape (CT_INT, no sdecl/ltype).
 *
 * NOT migrated onto cg_seq_call_default: its ORDER is
 * exactly that function's rule (no receiver, items left-to-right),
 * but the default operand's FORM is a slot store, not a plain
 * lower_native_expr -- the same reason a list/set/dict LITERAL keeps
 * its own cg_seq_group call (cg_expr_operands' own doc). */
static cx_node_t *
lower_call_dict_get(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    bool si = ctype_of(n->items.items[0]) == CT_DICT_SI;
    bool sk = ctype_of(n->items.items[0]) == CT_DICT_STRUCT;
    char gbuf[160];
    bool setdefault = call_is(n, VELO_AST_CALL_BUILTIN_DICT_SETDEFAULT);
    if (sk) {
        dict_struct_helper_call(gbuf, sizeof gbuf, cg, n->items.items[0],
                                setdefault ? "setdefault" : "get_or");
    }
    if (dict_get_wraps_found(n)) {
        return lower_call_dict_get_wrapped(cg, mod, n);
    }
    /* `d.get(k)` over a V that rides the slot as itself (a pointer, a
     * cell, a `T | None` cell): the 0 slot is its None. */
    cg_seq_item_t getops[3] = {
        cg_seq_plain(cg, mod, n->items.items[0]),                  /* dict */
        cg_seq_key(cg, mod, n->items.items[0], n->items.items[1]), /* key */
        n->items.count == 3
            ? (cg_seq_item_t){n->items.items[2],
                              lower_slot_store_as(cg, mod, n,
                                                  n->items.items[2]),
                              CT_INT, NULL, NULL}
            : (cg_seq_item_t){NULL, cx_text(cg, "(int64_t)0"), CT_INT, NULL,
                              NULL}, /* default -> slot */
    };
    cx_node_t *getpre = NULL;
    /* setdefault inserts: it must not run once a fault latched, in an
     * earlier operand of the enclosing expression or in its own. */
    bool guard_it = setdefault && !sk && cg->native_has_fallible;
    cg_seq_guard_saved_t guard = cg_seq_guard_begin(cg);
    bool grouped =
        cg_seq_group(cg, n, getops, n->items.count == 3 ? 3 : 2, &getpre);
    (void)cg_seq_guard_end(cg, guard);
    if (!grouped) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, lower_slot_read_open(cg, mod, n));
    if (guard_it) {
        cx_push(cg, seq, cx_text(cg, "(*velo__err == VELO_SUCCESS ? "));
    }
    cx_push(cg, seq,
            sk           ? cx_textf(cg, "%s", gbuf)
            : setdefault ? cx_text(cg, si ? "velo_cgdict_si_setdefault("
                                          : "velo_cgdict_ii_setdefault(")
                         : cx_text(cg, si ? "velo_cgdict_si_get_or("
                                          : "velo_cgdict_ii_get_or("));
    cx_push(cg, seq, getops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, getops[1].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, getops[2].value);
    if (sk) {
        char pargs[96]; /* pools only on the struct-helper path */
        pool_args_string(cg, pargs, sizeof pargs);
        cx_push(cg, seq, cx_textf(cg, ", velo__arena, %svelo__err)", pargs));
    } else {
        cx_push(cg, seq, cx_text(cg, setdefault ? ", velo__arena)" : ")"));
    }
    if (guard_it) {
        /* The else arm is the (slot-guarded) default, never a NULL a
         * pointer-valued V would be read through. */
        cx_push(cg, seq, cx_text(cg, " : "));
        cx_push(cg, seq, getops[2].value);
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    cx_push(cg, seq, lower_slot_read_close(cg, n));
    return cg_seq_finish(cg, getpre, seq);
}

/* The dict views and d.get. */
cx_node_t *
lower_call_dict_reads(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is(n, VELO_AST_CALL_BUILTIN_DICT_KEYS) ||
        call_is(n, VELO_AST_CALL_BUILTIN_DICT_VALUES)) {
        return lower_call_dict_keys_values(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_DICT_GET) ||
        call_is(n, VELO_AST_CALL_BUILTIN_DICT_SETDEFAULT)) {
        return lower_call_dict_get(cg, mod, n);
    }
    return NULL;
}

static cx_node_t *
lower_call_open(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    /* `open` returns `File ! IoError`: the call lowers to the
     * PER-PROGRAM wrapper velo_cgopen_eu (emitted with the union
     * typedef — cgfile.h is program-independent and cannot name
     * it), which constructs either half; a bad MODE still faults
     * inside it.
     *
     * SEQUENCED when a mode is supplied: path, mode and perm (the
     * checker's rewrite of `perm=`, the third item) must not lower as
     * independent C call arguments against the VM's fixed left-to-right
     * source order (compiler.c's generic native dispatch loop). A
     * single-argument `open(path)` has nothing to sequence (the defaults
     * are literals, not lowered nodes). */
    bool has_mode = n->items.count >= 2;
    bool has_perm = n->items.count == 3;
    const velo_ast_node_t *opennodes[3];
    size_t nopen = 0;
    for (size_t i = 0; i < n->items.count && i < 3; i++) {
        opennodes[nopen++] = n->items.items[i];
    }
    cx_node_t *openvals[3];
    cx_node_t *openpre = NULL;
    if (!cg_seq_call_default(cg, mod, n, opennodes, nopen, openvals,
                             &openpre)) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, cx_text(cg, "velo_cgopen_eu(velo__files, velo__arena, "));
    cx_push(cg, seq, openvals[0]);
    cx_push(cg, seq, cx_text(cg, ", "));
    if (has_mode) {
        cx_push(cg, seq, openvals[1]);
    } else {
        cx_push(cg, seq,
                cx_text(cg, "(velo_cgstr *)0")); /* default read mode */
    }
    cx_push(cg, seq, cx_text(cg, ", "));
    if (has_perm) {
        cx_push(cg, seq, openvals[2]);
    } else {
        cx_push(cg, seq, cx_text(cg, "(int64_t)VELO_LANG_OPEN_PERM_DEFAULT"));
    }
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, openpre, seq);
}

static cx_node_t *
lower_call_close(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    /* close(File) vs close(Socket) vs close(Chan) — dispatch on the
     * argument type (this arm precedes the chan arms, so the CHANNEL
     * case must live HERE: a separate later arm was dead code and the
     * File branch below misclosed the channel). The chan form carries
     * velo__err — the double-close fault, VM-exact code. */
    cg_ctype_t act = ctype_of(n->items.items[0]);
    if (node_is_chan_close(n)) {
        /* Census-approved closes recycle the cell on the spot (the
         * per-iteration reclaim); the rest close and leave the cell
         * pooled for the terminate free. */
        bool rec = chan_close_recyclable(cg, cg->cur_native_task, n);
        cx_push(cg, seq,
                cx_text(cg, rec ? "velo_cgchan_close_recycle("
                                  "velo__chans, "
                                : "velo_cgchan_close("));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
        return seq;
    }
    /* Both wrappers check the fault latch before touching their
     * argument (see their doc comments) — the argument is inlined
     * straight into this call, same shape as write() below. */
    cx_push(cg, seq,
            cx_text(cg, act == CT_SOCKET ? "velo_cg_sock_close("
                                         : "velo_cg_close_file("));
    cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return seq;
}

static cx_node_t *
lower_call_write(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    /* Both arguments are inlined straight into this call (there is
     * no temp-and-check step here, unlike print's render), so a
     * faulting argument sets the latch DURING this expression's own
     * evaluation, before velo_cg_write ever runs — it checks
     * velo__err itself rather than dereference a faulted default.
     *
     * SEQUENCED: the File and the str must not lower as
     * two independent C call arguments against the VM's fixed
     * left-to-right source order (`write(f, s)`'s dedicated opcode,
     * compiler.c: `compile_expr(f); compile_expr(s)`). Sequencing
     * hoists each into an already-evaluated temp before the call, so
     * this comment's own fault-order claim is unaffected: both
     * operands are still fully evaluated before velo_cg_write ever
     * runs, only now in the VM's order rather than C's unspecified
     * one. Gathered with cg_seq_call_default. */
    const velo_ast_node_t *writenodes[2] = {n->items.items[0],
                                            n->items.items[1]};
    cx_node_t *writevals[2];
    cx_node_t *writepre = NULL;
    if (!cg_seq_call_default(cg, mod, n, writenodes, 2, writevals, &writepre)) {
        return cx_text(cg, "");
    }
    bool nopark = cg->native_has_pipe && cg_io_no_park(cg, n);
    if (cg->native_has_pipe && !cg->io_park_stmt && !nopark) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "a write in a program with a pipe outside a park position");
        return NULL;
    }
    cx_push(cg, seq,
            cx_text(cg, nopark ? "velo_cg_write_nopark("
                        : cg->native_has_pipe || cg->io_park_stmt
                            ? "velo_cg_write_park("
                            : "velo_cg_write("));
    cx_push(cg, seq, writevals[0]);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, writevals[1]);
    /* write also faults on a failed drain (a write error, not just a
     * faulting argument), so velo__err is always in scope here. */
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, writepre, seq);
}

/* open, close and write. */
cx_node_t *
lower_call_file_handles(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is_unshadowed(n, "open", 4)) {
        return lower_call_open(cg, mod, n);
    }
    if (call_is_unshadowed(n, "close", 5)) {
        return lower_call_close(cg, mod, n);
    }
    if (call_is_unshadowed(n, "write", 5)) {
        return lower_call_write(cg, mod, n);
    }
    return NULL;
}

/* range(...) as a value -> velo_cgrange_new(start, stop, step); the
 * 1-/2- arg forms default start=0 / step=1.
 *
 * SEQUENCED for the 2-/3-argument forms: the supplied
 * operands must not lower as independent C call arguments against the
 * VM's fixed left-to-right source order (compiler.c's dedicated
 * `range` arm: `for (i = 0; i < node->items.count; i++)
 * compile_expr(items[i])`). The 1-argument form has a single
 * operand (the literal `0` is text, not a lowered node) and nothing
 * to sequence. Gathered with cg_seq_call_default. */
static cx_node_t *
lower_call_range(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    size_t rc = n->items.count; /* 1..3: start[, stop[, step]] */
    const velo_ast_node_t *rgnodes[3];
    for (size_t i = 0; i < rc; i++) {
        rgnodes[i] = n->items.items[i];
    }
    cx_node_t *rgvals[3];
    cx_node_t *rgpre = NULL;
    if (!cg_seq_call_default(cg, mod, n, rgnodes, rc, rgvals, &rgpre)) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, cx_text(cg, "velo_cgrange_new("));
    if (rc == 1) {
        cx_push(cg, seq, cx_text(cg, "0, "));
        cx_push(cg, seq, rgvals[0]);
    } else {
        cx_push(cg, seq, rgvals[0]);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, rgvals[1]);
    }
    cx_push(cg, seq, cx_text(cg, ", "));
    if (rc == 3) {
        cx_push(cg, seq, rgvals[2]);
    } else {
        cx_push(cg, seq, cx_text(cg, "1"));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, rgpre, seq);
}

/* len(xs) -> the length field: `->` for a by-pointer list/string, `.`
 * for a by-value range. */
static cx_node_t *
lower_call_len(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *arg0 = n->items.items[0];
    if (ctype_of(arg0) == CT_TUPLE) {
        /* Arity is part of the type, so a HETEROGENEOUS tuple's len
         * folds to a compile-time constant here.
         *
         * A UNIFORM tuple does NOT reach this arm — it lowers as a
         * list, so it falls through to the runtime `->velo__len` read
         * below and agrees only because the list carries the same
         * count. That is the same representation-standing-in-for-arity
         * shape as the `@extern` out-param bug, benign here by
         * coincidence rather than by design. Folding it too means
         * keying on `rtype->kind == VELO_LT_TUPLE` and asking
         * velo_lang_type_value_count, which changes emitted C and so
         * belongs in its own slice. */
        uint32_t arity = arg0->rtype != NULL ? arg0->rtype->nelems : 0;
        cx_push(cg, seq, cx_text(cg, "((void)("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg0));
        cx_push(cg, seq, cx_textf(cg, "), (int64_t)%u)", (unsigned)arity));
        return seq;
    }
    if (ctype_of(arg0) == CT_CHAN) {
        /* A channel has no length WORD to read: its count lives
         * behind the core accessor, the same one the VM's nat_len
         * calls, so both backends answer the BUFFERED count from one
         * implementation. The (int64_t) cast is load-bearing — the
         * accessor returns size_t — but its WITNESS is a comparison
         * against an int VARIABLE (`len(ch) > lo`,
         * -Werror=sign-compare) or a subtraction driven negative
         * (-Werror=type-limits): `len(ch) == 0` never warns, gcc
         * excuses unsigned comparisons with non-negative CONSTANTS
         * (review-measured — the first pin cited exactly that
         * shape and had no teeth on the cast). */
        cx_push(cg, seq, cx_text(cg, "(int64_t)velo_chan_len("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg0));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (ctype_of(arg0) == CT_ARRAY) {
        /* AXIS 0, not the element total — the answer
         * `nat_len`'s ARRAY arm gives on the VM, and the one a rank-1
         * Array has always given, since there axis 0 IS the block. */
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg0));
        cx_push(cg, seq, cx_text(cg, ")->velo__shape[0]"));
        return seq;
    }
    bool is_range = ctype_of(arg0) == CT_RANGE;
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq, lower_native_expr(cg, mod, arg0));
    cx_push(cg, seq, cx_text(cg, is_range ? ").velo__len" : ")->velo__len"));
    return seq;
}

/* THE STRUCT-INVARIANT FAULT — the bespoke
 * emission arm the registry's NULL `cname` promises.
 *
 * It lowers to the fault every other faulting site here latches, with
 * the VM's exact code so parity keys on it: `velo_cgfault_code_msg`
 * sets `*velo__err` if nothing is latched yet and returns false, and
 * the fault EDGES (threaded because node_has_fallible answers true for
 * this call) carry the task out from there. The ARGUMENT — the
 * invariant's type name — is decoded here (the argument is an ordinary
 * STRING node, `derive_string`'s own comment states it needs no
 * escaping, but it is read through the same `velo_lang_string_unescape`
 * every other STRING literal lowers through below) and baked into the
 * emitted literal, matching the VM's `nat_invariant_fault` wording
 * exactly. */
static cx_node_t *
lower_call_invariant_fault(cg_t *cg, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *velo__namearg =
        n->items.count > 0 ? n->items.items[0] : NULL;
    char *velo__nbytes = NULL;
    size_t velo__nlen = 0;
    if (velo__namearg == NULL ||
        !velo_lang_string_unescape(velo__namearg->text, velo__namearg->text_len,
                                   &velo__nbytes, &velo__nlen)) {
        cg_fail(cg, n, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return cx_text(cg, "");
    }
    /* No `(void)` of its own: this lowers in STATEMENT position and
     * the statement wrapper casts the expression away, so adding one
     * here emits `(void)((void)…)`. */
    cx_push(cg, seq,
            cx_textf(cg,
                     "velo_cgfault_code_msg(velo__err, "
                     "VELO_ERROR_REFINE, \"'%.*s' broke its "
                     "invariant\")",
                     (int)velo__nlen, velo__nbytes));
    free(velo__nbytes);
    return seq;
}

/* append(xs, v) -> a growing in-place push. The value goes into the
 * list's int64 slot per its element type (float bit-reinterpreted).
 *
 * SEQUENCED: the list and the value must not lower as
 * two independent C call arguments against the VM's fixed
 * left-to-right source order (compiler.c's generic native dispatch
 * loop). The value's item is the slot-packed CT_INT shape the
 * list/set/dict literal elements already use.
 *
 * NOT migrated onto cg_seq_call_default: same reason
 * as d.get / chan send above -- the ORDER is that function's rule,
 * only the value's FORM (lower_slot_store) is bespoke. */
static cx_node_t *
lower_call_append(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    /* A long-lived append grows the list in its region (velo__ll, or a
     * destination's), keeps a copy of a str element there, and mints a
     * kept-as-is sum element's cell there. */
    velo_lang_store_keep_t keep = cg_store_keep(cg, n);
    const char *llr =
        keep != VELO_LANG_KEEP_NONE ? cg_store_ll_arena(cg, n) : "velo__arena";
    cg_seq_item_t appops[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        {n->items.items[1],
         lower_container_store(cg, mod, n->items.items[0], n->items.items[1],
                               velo_lang_store_keeps_record(keep) ? llr : NULL),
         CT_INT, NULL, NULL},
    };
    cx_node_t *apppre = NULL;
    cg_seq_guard_saved_t guard = cg_seq_guard_begin(cg);
    bool grouped = cg_seq_group(cg, n, appops, 2, &apppre);
    bool guarded = cg_seq_guard_end(cg, guard);
    if (!grouped) {
        return cx_text(cg, "");
    }
    const velo_lang_type_t *et = n->items.items[1]->rtype;
    bool lls = keep == VELO_LANG_KEEP_STR && et != NULL &&
               et->kind == VELO_LT_STRING &&
               !cg_value_placed_long_lived(cg, n->items.items[1]);
    cx_push(cg, seq, cx_textf(cg, "velo_cglist_i64_append(%s, ", llr));
    cx_push(cg, seq, appops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    if (lls) {
        cx_push(cg, seq, cx_textf(cg, "velo_cgstr_keep_slot(%s, ", llr));
    }
    cx_push(cg, seq, appops[1].value);
    cx_push(cg, seq, cx_text(cg, lls ? "))" : ")"));
    return cg_seq_finish_guarded(cg, apppre, seq, guarded);
}

/* xs.insert(i, v) -> the append-then-rotate push (velo_cglist_i64_insert).
 * Sequenced exactly as append, the position between the list and the value:
 * the VM evaluates list, index, value in source order. */
static cx_node_t *
lower_call_insert(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cg_seq_item_t insops[3] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        cg_seq_plain(cg, mod, n->items.items[1]),
        {n->items.items[2],
         lower_container_store(cg, mod, n->items.items[0], n->items.items[2],
                               NULL),
         CT_INT, NULL, NULL},
    };
    cx_node_t *inspre = NULL;
    cg_seq_guard_saved_t guard = cg_seq_guard_begin(cg);
    bool grouped = cg_seq_group(cg, n, insops, 3, &inspre);
    bool guarded = cg_seq_guard_end(cg, guard);
    if (!grouped) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, cx_text(cg, "velo_cglist_i64_insert(velo__arena, "));
    cx_push(cg, seq, insops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, insops[1].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, insops[2].value);
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish_guarded(cg, inspre, seq, guarded);
}

/* sum(it, start) -> the shared fold for the iterable's shape
 * (velo_cglist_sum_i64 / _f64 / _i64_f64, velo_cgrange_sum / _f64). Sequenced:
 * the iterable, then the start, as the VM evaluates them. */
static cx_node_t *
lower_call_sum(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cg_seq_item_t sumops[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        cg_seq_plain(cg, mod, n->items.items[1]),
    };
    cx_node_t *sumpre = NULL;
    if (!cg_seq_group(cg, n, sumops, 2, &sumpre)) {
        return cx_text(cg, "");
    }
    bool is_range = ctype_of(n->items.items[0]) == CT_RANGE;
    bool fl_elem = !is_range && ctype_of(n->items.items[0]) == CT_LIST_I64 &&
                   container_elem_ctype(n->items.items[0]) == CT_FLOAT;
    bool fl_res = ctype_of(n) == CT_FLOAT;
    const char *fn =
        is_range  ? (fl_res ? "velo_cgrange_sum_f64(" : "velo_cgrange_sum(")
        : fl_elem ? "velo_cglist_sum_f64("
        : fl_res  ? "velo_cglist_sum_i64_f64("
                  : "velo_cglist_sum_i64(";
    cx_push(cg, seq, cx_text(cg, fn));
    cx_push(cg, seq, sumops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, sumops[1].value);
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, sumpre, seq);
}

/* xs.extend(ys) -> velo_cglist_i64_extend, a raw slot copy (both lists
 * share the element type, so no slot is re-packed). Sequenced as append:
 * the VM evaluates the list, then the argument. */
static cx_node_t *
lower_call_extend(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cg_seq_item_t extops[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        cg_seq_plain(cg, mod, n->items.items[1]),
    };
    cx_node_t *extpre = NULL;
    cg_seq_guard_saved_t guard = cg_seq_guard_begin(cg);
    bool grouped = cg_seq_group(cg, n, extops, 2, &extpre);
    bool guarded = cg_seq_guard_end(cg, guard);
    if (!grouped) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, cx_text(cg, "velo_cglist_i64_extend(velo__arena, "));
    cx_push(cg, seq, extops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, extops[1].value);
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish_guarded(cg, extpre, seq, guarded);
}

/* xs.reverse() / xs.clear() / xs.sort(reverse): the slot cores of cgkeyed.h
 * through cglistops.h's wrappers; sort picks its `<` by the element's ctype
 * (the gate admits int/char/bool, float and str). Operands in source order,
 * the list then the flag. */
static cx_node_t *
lower_call_list_inplace(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    bool is_sort = call_is(n, VELO_AST_CALL_BUILTIN_LIST_SORT);
    cg_seq_item_t ops[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        {NULL, NULL, CT_INT, NULL, NULL},
    };
    size_t count = n->items.count;
    if (count == 2) {
        ops[1] = cg_seq_plain(cg, mod, n->items.items[1]);
    }
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, n, ops, count, &pre)) {
        return cx_text(cg, "");
    }
    cx_node_t *seq = cx_seq(cg);
    if (!is_sort) {
        cx_push(cg, seq,
                cx_text(cg, call_is(n, VELO_AST_CALL_BUILTIN_CLEAR)
                                ? "velo_cglist_i64_clear("
                                : "velo_cglist_i64_reverse("));
        cx_push(cg, seq, ops[0].value);
        cx_push(cg, seq, cx_text(cg, ")"));
        return cg_seq_finish(cg, pre, seq);
    }
    cg_ctype_t ect = container_elem_ctype(n->items.items[0]);
    cx_push(cg, seq, cx_text(cg, "velo_cglist_i64_sort(velo__arena, "));
    cx_push(cg, seq, ops[0].value);
    cx_push(cg, seq,
            cx_text(cg, ect == CT_FLOAT    ? ", velo_cglist_less_f64, "
                        : ect == CT_STRING ? ", velo_cglist_less_str, "
                                           : ", velo_cglist_less_int, "));
    if (count == 2) {
        cx_push(cg, seq, ops[1].value);
    } else {
        cx_push(cg, seq, cx_text(cg, "0"));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, pre, seq);
}

/* xs.index(x) / xs.count(x) / xs.remove(x): the cgkeyed.h scans through
 * cglistops.h's wrappers, the key stored as the element would be (a float
 * list widens an int key) and compared by the element ctype's own `==`.
 * Operands in source order, the list then the key. */
static cx_node_t *
lower_call_list_search(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cg_ctype_t ect = container_elem_ctype(n->items.items[0]);
    cg_seq_item_t ops[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        {n->items.items[1], lower_slot_store(cg, mod, ect, n->items.items[1]),
         CT_INT, NULL, NULL},
    };
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, n, ops, 2, &pre)) {
        return cx_text(cg, "");
    }
    bool is_idx = call_is(n, VELO_AST_CALL_BUILTIN_LIST_INDEX);
    bool is_cnt = call_is(n, VELO_AST_CALL_BUILTIN_LIST_COUNT);
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq,
            cx_text(cg, is_idx   ? "velo_cglist_i64_index("
                        : is_cnt ? "velo_cglist_i64_count("
                                 : "velo_cglist_i64_remove("));
    cx_push(cg, seq, ops[0].value);
    cx_push(cg, seq,
            cx_text(cg, ect == CT_FLOAT    ? ", velo_cglist_eq_f64, "
                        : ect == CT_STRING ? ", velo_cglist_eq_str, "
                                           : ", velo_cglist_eq_int, "));
    cx_push(cg, seq, ops[1].value);
    cx_push(cg, seq, cx_text(cg, is_cnt ? ")" : ", velo__err)"));
    return cg_seq_finish(cg, pre, seq);
}

/* xs + ys / xs * n / n * xs / xs *= n: the cglistops.h helpers over the two
 * operands in source order (the count is written first for `n * xs`). */
static cx_node_t *
lower_call_list_ops(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cg_seq_item_t ops[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        cg_seq_plain(cg, mod, n->items.items[1]),
    };
    cx_node_t *pre = NULL;
    if (!cg_seq_group(cg, n, ops, 2, &pre)) {
        return cx_text(cg, "");
    }
    bool left = call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT_LEFT);
    const char *fn = call_is(n, VELO_AST_CALL_BUILTIN_LIST_CONCAT)
                         ? "velo_cglist_i64_concat("
                     : call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT_IN)
                         ? "velo_cglist_i64_repeat_in("
                         : "velo_cglist_i64_repeat(";
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "%svelo__arena, ", fn));
    cx_push(cg, seq, ops[left ? 1 : 0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, ops[left ? 0 : 1].value);
    cx_push(cg, seq, cx_text(cg, ")"));
    return cg_seq_finish(cg, pre, seq);
}

/* xs.pop() -> the last element, shrinking the list; faults when
 * empty. The element reads back from its int64 slot per the element
 * type (the same wrap an index read uses). Popping an empty list
 * latches *velo__err and returns 0 — lower_fallible_slot_read is the
 * one dispatch point that guards a CT_TUPLE element against it. */
static cx_node_t *
lower_call_pop(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cx_node_t *get = cx_seq(cg);
    if (n->items.count == 2) {
        /* xs.pop(i): the list then the position, in source order. */
        cg_seq_item_t ops[2] = {
            cg_seq_plain(cg, mod, n->items.items[0]),
            cg_seq_plain(cg, mod, n->items.items[1]),
        };
        cx_node_t *pre = NULL;
        if (!cg_seq_group(cg, n, ops, 2, &pre)) {
            return cx_text(cg, "");
        }
        cx_push(cg, get, cx_text(cg, "velo_cglist_i64_pop_at("));
        cx_push(cg, get, ops[0].value);
        cx_push(cg, get, cx_text(cg, ", "));
        cx_push(cg, get, ops[1].value);
        cx_push(cg, get, cx_text(cg, ", velo__err)"));
        cx_push(cg, seq, lower_fallible_slot_read(cg, mod, n, get));
        return cg_seq_finish(cg, pre, seq);
    }
    cx_push(cg, get, cx_text(cg, "velo_cglist_i64_pop("));
    cx_push(cg, get, lower_native_expr(cg, mod, n->items.items[0]));
    cx_push(cg, get, cx_text(cg, ", velo__err)"));
    cx_push(cg, seq, lower_fallible_slot_read(cg, mod, n, get));
    return seq;
}

/* s.remove(x) -> an order-preserving delete; faults when x is not a
 * member.
 *
 * SEQUENCED: the set and the value must not lower as two
 * independent C call arguments against the VM's fixed left-to-right
 * source order (compiler.c's generic native dispatch loop). Gathered
 * with cg_seq_group, the element as a key (cg_seq_key). */
static cx_node_t *
lower_call_set_remove(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    cg_ctype_t sct = ctype_of(n->items.items[0]);
    char fnbuf[160];
    if (sct == CT_SET_STRUCT) {
        set_struct_helper_call(fnbuf, sizeof fnbuf, cg, n->items.items[0],
                               "remove");
        cx_push(cg, seq, cx_textf(cg, "%s", fnbuf));
    } else {
        cx_push(cg, seq,
                cx_text(cg, sct == CT_SET_STR ? "velo_cgset_str_remove("
                                              : "velo_cgset_remove("));
    }
    cg_seq_item_t rmops[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        cg_seq_key(cg, mod, n->items.items[0], n->items.items[1])};
    cx_node_t *rmpre = NULL;
    if (!cg_seq_group(cg, n, rmops, 2, &rmpre)) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, rmops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, rmops[1].value);
    /* a struct remove threads arena+pools+err (its __eq__ needs
     * them); pools only on the struct-helper path. */
    if (sct == CT_SET_STRUCT) {
        char pargs[96];
        pool_args_string(cg, pargs, sizeof pargs);
        cx_push(cg, seq, cx_textf(cg, ", velo__arena, %svelo__err)", pargs));
    } else {
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    }
    return cg_seq_finish(cg, rmpre, seq);
}

/* add(set, v) -> a dedup insert; contains(set, v) -> membership.
 *
 * SEQUENCED: same class as remove above, gathered the same way. */
static cx_node_t *
lower_call_set_add_contains(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    bool is_add = call_is(n, VELO_AST_CALL_BUILTIN_SET_ADD);
    cg_ctype_t sct = ctype_of(n->items.items[0]);
    char pargs[96]; /* pool aliases, struct-helper path only */
    pool_args_string(cg, pargs, sizeof pargs);
    if (sct == CT_SET_STRUCT) {
        char fnbuf[160];
        set_struct_helper_call(fnbuf, sizeof fnbuf, cg, n->items.items[0],
                               is_add ? "add" : "contains");
        /* add takes (arena, pools, err, s, v); contains takes (s, v,
         * arena, pools, err) — the per-struct helper param orders
         * (see the emitter). */
        if (is_add) {
            cx_push(cg, seq,
                    cx_textf(cg, "%svelo__arena, %svelo__err, ", fnbuf, pargs));
        } else {
            cx_push(cg, seq, cx_textf(cg, "%s", fnbuf));
        }
    } else {
        /* A long-lived add grows the Set in velo__ll and keeps a copy of a
         * new str element there. */
        bool ll = is_add && cg_store_long_lived(cg, n);
        if (ll) {
            cx_push(cg, seq,
                    cx_textf(cg,
                             sct == CT_SET_STR ? "velo_cgset_str_add_ll(%s, "
                                               : "velo_cgset_add(%s, ",
                             cg_store_ll_arena(cg, n)));
        }
        cx_push(cg, seq,
                cx_text(cg, ll       ? ""
                            : is_add ? (sct == CT_SET_STR
                                            ? "velo_cgset_str_add(velo__arena, "
                                            : "velo_cgset_add(velo__arena, ")
                                     : (sct == CT_SET_STR
                                            ? "velo_cgset_str_contains("
                                            : "velo_cgset_i64_contains(")));
    }
    cg_seq_item_t sops2[2] = {
        cg_seq_plain(cg, mod, n->items.items[0]),
        cg_seq_key(cg, mod, n->items.items[0], n->items.items[1])};
    cx_node_t *sops2pre = NULL;
    cg_seq_guard_saved_t guard = cg_seq_guard_begin(cg);
    bool grouped = cg_seq_group(cg, n, sops2, 2, &sops2pre);
    bool guarded = cg_seq_guard_end(cg, guard) && is_add;
    if (!grouped) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq, sops2[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, sops2[1].value);
    if (sct == CT_SET_STRUCT && !is_add) {
        cx_push(cg, seq, cx_textf(cg, ", velo__arena, %svelo__err)", pargs));
    } else {
        cx_push(cg, seq, cx_text(cg, ")"));
    }
    return cg_seq_finish_guarded(cg, sops2pre, seq, guarded);
}

/* The two operands of a Set or Dict bulk call, sequenced (cg_seq_group).
 * When both are one shared collection's snapshot copy
 * (velo_lang_shared_reads_one_copy), the copy is made once, into a temp, and
 * passed as both. */
static bool
bulk_operands(cg_t *cg, uint16_t mod, const velo_ast_node_t *n,
              cg_seq_item_t ops[2], cx_node_t **pre)
{
    ops[0] = cg_seq_plain(cg, mod, n->items.items[0]);
    if (!velo_lang_shared_reads_one_copy(n)) {
        ops[1] = cg_seq_plain(cg, mod, n->items.items[1]);
        return cg_seq_group(cg, n, ops, 2, pre);
    }
    *pre = NULL;
    const char *tn =
        cg->arg_seq_active
            ? cg_arg_temp_new(cg, ops[0].ct, ops[0].sdecl, ops[0].ltype)
            : NULL;
    if (tn == NULL) {
        cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                "a shared operand read twice: no statement temp "
                "(outside a window)");
        return false;
    }
    cx_node_t *p = cx_seq(cg);
    cg_arg_temp_emit(cg, p, NULL, tn, ops[0].value);
    ops[0].value = cx_text(cg, tn);
    ops[1] = ops[0];
    ops[1].value = cx_text(cg, tn);
    *pre = p;
    return true;
}

/* The Set algebra (velo/lang/set_bulk.h) -> cgobj.h's velo_cgset_bulk (a
 * set: NEW / UPDATE) or velo_cgset_bulk_is (TEST), with the set ctype's keyed
 * ops, or a struct set's per-struct `bulk` / `bulk_is` helper. Sequenced as
 * extend: the VM evaluates the set, then the argument. */
static cx_node_t *
lower_call_set_bulk(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    int op = 0;
    velo_lang_set_bulk_form_t form =
        velo_lang_set_bulk_of(n->a->text, n->a->text_len, &op);
    bool test = form == VELO_LANG_SET_BULK_TEST;
    const char *form_c = form == VELO_LANG_SET_BULK_NEW
                             ? "VELO_CGKEYED_BULK_NEW"
                             : "VELO_CGKEYED_BULK_UPDATE";
    cg_ctype_t sct = ctype_of(n->items.items[0]);
    bool b_list = ctype_of(n->items.items[1]) == CT_LIST_I64;
    cx_node_t *seq = cx_seq(cg);
    cg_seq_item_t ops[2];
    cx_node_t *pre = NULL;
    if (!bulk_operands(cg, mod, n, ops, &pre)) {
        return cx_text(cg, "");
    }
    if (sct == CT_SET_STRUCT) {
        char fnbuf[160];
        char pargs[96];
        pool_args_string(cg, pargs, sizeof pargs);
        set_struct_helper_call(fnbuf, sizeof fnbuf, cg, n->items.items[0],
                               test ? "bulk_is" : "bulk");
        cx_push(cg, seq,
                test ? cx_textf(cg, "%svelo__arena, %svelo__err, %d, ", fnbuf,
                                pargs, op)
                     : cx_textf(cg, "%svelo__arena, %svelo__err, %s, %d, ",
                                fnbuf, pargs, form_c, op));
    } else {
        cx_push(cg, seq,
                test ? cx_textf(cg, "velo_cgset_bulk_is(velo__arena, %d, ", op)
                     : cx_textf(cg, "velo_cgset_bulk(velo__arena, %s, %d, ",
                                form_c, op));
    }
    cx_push(cg, seq, ops[0].value);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, ops[1].value);
    if (sct == CT_SET_STRUCT) {
        cx_push(cg, seq, cx_textf(cg, ", %s)", b_list ? "true" : "false"));
    } else {
        cx_push(cg, seq,
                cx_textf(cg, ", %s, %s, velo__err)", b_list ? "true" : "false",
                         sct == CT_SET_STR ? "velo_cgkeyed_str_ops()"
                                           : "velo_cgkeyed_int_ops()"));
    }
    return cg_seq_finish(cg, pre, seq);
}

/* The Dict merge (velo/lang/set_bulk.h's `union` / `update` on a Dict) ->
 * cgdict_bulk.h's velo_cgdict_bulk / velo_cgdict_ii_bulk, or a struct-keyed
 * dict's per-struct `bulk` helper. The source is a Dict of the receiver's
 * ctype or a List split by its pair function (dict_pairs_shape). Sequenced
 * as extend: the VM evaluates the dict, then the argument. */
/* ljust / rjust / center whose fill is a `char` (the *_char helpers, which
 * cannot fault) rather than a str; read at the three arms of
 * lower_call_strings. */
static bool
justify_char_fill(const velo_ast_node_t *n)
{
    return n->items.count == 3 && n->items.items[2]->rtype != NULL &&
           tsubst_resolve(n->items.items[2]->rtype)->kind == VELO_LT_CHAR;
}

static cx_node_t *
lower_call_dict_bulk(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    velo_lang_set_bulk_form_t form =
        velo_lang_set_bulk_of(n->a->text, n->a->text_len, NULL);
    const char *form_c = form == VELO_LANG_SET_BULK_NEW
                             ? "VELO_CGKEYED_BULK_NEW"
                             : "VELO_CGKEYED_BULK_UPDATE";
    const velo_ast_node_t *src = n->items.items[1];
    cg_ctype_t dct = ctype_of(n->items.items[0]);
    cg_dict_pairs_t pairs =
        ctype_of(src) == dct ? CG_DICT_PAIRS_NONE : dict_pairs_shape(src);
    cx_node_t *pair_fn = cx_seq(cg);
    if (pairs == CG_DICT_PAIRS_UNIFORM) {
        cx_push(cg, pair_fn, cx_text(cg, "velo_cgdict_pair_of_list"));
    } else if (pairs == CG_DICT_PAIRS_SHAPE) {
        const struct velo_lang_type *lt = tsubst_resolve(src->rtype);
        cx_push(cg, pair_fn,
                cx_delegate2(cg, cx_emit_tup_cname, mod, NULL, NULL, lt->elem,
                             CT_TUPLE, NULL));
        cx_push(cg, pair_fn, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "pair"));
    } else {
        cx_push(cg, pair_fn, cx_text(cg, "(velo_cgdict_pair_fn)0"));
    }
    const char *dict_c = dct == CT_DICT_SI ? "velo_cgdict" : "velo_cgdict_ii";
    cx_node_t *seq = cx_seq(cg);
    cg_seq_item_t ops[2];
    cx_node_t *pre = NULL;
    if (!bulk_operands(cg, mod, n, ops, &pre)) {
        return cx_text(cg, "");
    }
    if (dct == CT_DICT_STRUCT) {
        char fnbuf[160];
        char pargs[96];
        pool_args_string(cg, pargs, sizeof pargs);
        dict_struct_helper_call(fnbuf, sizeof fnbuf, cg, n->items.items[0],
                                "bulk");
        cx_push(cg, seq,
                cx_textf(cg, "%svelo__arena, %svelo__err, %s, ", fnbuf, pargs,
                         form_c));
    } else {
        cx_push(cg, seq,
                cx_textf(cg, "%s_bulk(velo__arena, %s, ", dict_c, form_c));
    }
    cx_push(cg, seq, ops[0].value);
    if (pairs == CG_DICT_PAIRS_NONE) {
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, ops[1].value);
        cx_push(cg, seq, cx_text(cg, ", (velo_list_i64 *)0"));
    } else {
        cx_push(cg, seq, cx_textf(cg, ", (%s *)0, ", dict_c));
        cx_push(cg, seq, ops[1].value);
    }
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, pair_fn);
    cx_push(cg, seq,
            cx_text(cg, dct == CT_DICT_STRUCT ? ")"
                        : dct == CT_DICT_SI
                            ? ", velo__err)"
                            : ", velo_cgkeyed_int_ops(), velo__err)"));
    return cg_seq_finish(cg, pre, seq);
}

/* range, len, the invariant fault, and the in-place list and set ops. */
cx_node_t *
lower_call_collections(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is(n, VELO_AST_CALL_BUILTIN_RANGE)) {
        return lower_call_range(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LEN)) {
        return lower_call_len(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_INVARIANT_FAULT)) {
        return lower_call_invariant_fault(cg, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_FAULT)) {
        /* fault(msg): the message is the str's bytes, latched first-wins
         * with VELO_ERROR_LANG_RUNTIME, the VM's nat_fault code. */
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "velo_cgfault_msg_str(velo__err, "));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_EXIT)) {
        /* exit(code=0): the code is requested, then the task faults with the
         * silent VELO_ERROR_LANG_EXIT (velo_cgexit). */
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "velo_cgexit(velo__err, "));
        cx_push(cg, seq,
                n->items.count == 1
                    ? lower_native_expr(cg, mod, n->items.items[0])
                    : cx_text(cg, "0"));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_APPEND)) {
        return lower_call_append(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_INSERT)) {
        return lower_call_insert(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_EXTEND)) {
        return lower_call_extend(cg, mod, n);
    }
    cx_node_t *keyed = lower_call_keyed_removers(cg, mod, n);
    if (keyed != NULL) {
        return keyed;
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_REVERSE) ||
        call_is(n, VELO_AST_CALL_BUILTIN_CLEAR) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_SORT)) {
        return lower_call_list_inplace(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_INDEX) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_COUNT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REMOVE)) {
        return lower_call_list_search(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_LIST_CONCAT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT_LEFT) ||
        call_is(n, VELO_AST_CALL_BUILTIN_LIST_REPEAT_IN)) {
        return lower_call_list_ops(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SUM)) {
        return lower_call_sum(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_POP)) {
        return lower_call_pop(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_REMOVE)) {
        return lower_call_set_remove(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_BULK)) {
        return lower_call_set_bulk(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_DICT_BULK)) {
        return lower_call_dict_bulk(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_SET_ADD) ||
        call_is(n, VELO_AST_CALL_BUILTIN_SET_CONTAINS)) {
        return lower_call_set_add_contains(cg, mod, n);
    }
    return NULL;
}

/* String builtins -> their generated helpers. The str-returning ones
 * take the arena first; the fallible ord/chr take the error latch last;
 * argument order is arena, then the call args, then err. */
cx_node_t *
lower_call_strings(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    const char *fn = NULL;
    bool wants_arena = false;
    bool wants_err = false;
    /* A classification method (isdigit/…) is shared by str and char;
     * the receiver's static type picks the runtime helper — a char
     * (an int64 code point) uses velo_cgchar_*, a str velo_cgstr_*. */
    bool recv_char =
        n->items.count >= 1 && n->items.items[0]->rtype != NULL &&
        tsubst_resolve(n->items.items[0]->rtype)->kind == VELO_LT_CHAR;
    if (call_is(n, VELO_AST_CALL_BUILTIN_UPPER)) {
        fn = "velo_cgstr_upper";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_LOWER)) {
        fn = "velo_cgstr_lower";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_STRIP)) {
        fn =
            n->items.count == 2 ? "velo_cgstr_strip_chars" : "velo_cgstr_strip";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_LSTRIP)) {
        fn = n->items.count == 2 ? "velo_cgstr_lstrip_chars"
                                 : "velo_cgstr_lstrip";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_RSTRIP)) {
        fn = n->items.count == 2 ? "velo_cgstr_rstrip_chars"
                                 : "velo_cgstr_rstrip";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_REMOVEPREFIX)) {
        fn = "velo_cgstr_removeprefix";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_REMOVESUFFIX)) {
        fn = "velo_cgstr_removesuffix";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_TITLE)) {
        fn = "velo_cgstr_title";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_CAPITALIZE)) {
        fn = "velo_cgstr_capitalize";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_SWAPCASE)) {
        fn = "velo_cgstr_swapcase";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_ISLOWER)) {
        fn = "velo_cgstr_islower";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_ISUPPER)) {
        fn = "velo_cgstr_isupper";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_RFIND)) {
        fn = "velo_cgstr_rfind";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_COUNT)) {
        fn = "velo_cgstr_count";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_INDEX)) {
        fn = "velo_cgstr_index";
        wants_err = true; /* a miss faults (ValueError) */
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_RINDEX)) {
        fn = "velo_cgstr_rindex";
        wants_err = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_LJUST)) {
        bool cfill = justify_char_fill(n);
        fn = cfill                 ? "velo_cgstr_ljust_char"
             : n->items.count == 3 ? "velo_cgstr_ljust_fill"
                                   : "velo_cgstr_ljust";
        wants_arena = true;
        wants_err = !cfill; /* a str fill of not one character faults */
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_RJUST)) {
        bool cfill = justify_char_fill(n);
        fn = cfill                 ? "velo_cgstr_rjust_char"
             : n->items.count == 3 ? "velo_cgstr_rjust_fill"
                                   : "velo_cgstr_rjust";
        wants_arena = true;
        wants_err = !cfill; /* a str fill of not one character faults */
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_CENTER)) {
        bool cfill = justify_char_fill(n);
        fn = cfill                 ? "velo_cgstr_center_char"
             : n->items.count == 3 ? "velo_cgstr_center_fill"
                                   : "velo_cgstr_center";
        wants_arena = true;
        wants_err = !cfill; /* a str fill of not one character faults */
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_ZFILL)) {
        fn = "velo_cgstr_zfill";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_REPLACE)) {
        fn =
            n->items.count == 4 ? "velo_cgstr_replace_n" : "velo_cgstr_replace";
        wants_arena = true;
        wants_err = true; /* an empty old faults (DEC-533-7) */
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_JOIN)) {
        fn = "velo_cgstr_join";
        wants_arena = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_CHR)) {
        fn = "velo_cgstr_chr";
        wants_arena = true;
        wants_err = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_FIND)) {
        fn = n->items.count == 3 ? "velo_cgstr_find_from" : "velo_cgstr_find";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_CONTAINS)) {
        fn = "velo_cgstr_contains";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_STARTSWITH)) {
        fn = "velo_cgstr_startswith";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_ENDSWITH)) {
        fn = "velo_cgstr_endswith";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_ISDIGIT)) {
        fn = recv_char ? "velo_cgchar_isdigit" : "velo_cgstr_isdigit";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_ISALPHA)) {
        fn = recv_char ? "velo_cgchar_isalpha" : "velo_cgstr_isalpha";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_ISALNUM)) {
        fn = recv_char ? "velo_cgchar_isalnum" : "velo_cgstr_isalnum";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_ISSPACE)) {
        fn = recv_char ? "velo_cgchar_isspace" : "velo_cgstr_isspace";
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_ORD)) {
        fn = "velo_cgstr_ord";
        wants_err = true;
    } else if (call_is(n, VELO_AST_CALL_BUILTIN_CHAR)) {
        /* char(cp) -> a validated int64 code point; no arena. */
        fn = "velo_cgchar";
        wants_err = true;
    }
    if (fn != NULL) {
        /* SEQUENCED: this family's own operands
         * (replace's s/old/new, join's sep/list, find/contains/
         * startswith/endswith's receiver/needle, …) must not lower as
         * independent C call arguments against the VM's fixed
         * left-to-right source order (compiler.c's generic native
         * dispatch loop) — `velo__arena`/`velo__err` are fixed text,
         * not lowered nodes, so they need no sequencing of their
         * own. Gathered with cg_seq_call_default. */
        const velo_ast_node_t **strnodes =
            (const velo_ast_node_t **)velo_arena_alloc(
                &cg->cx_arena, n->items.count * sizeof *strnodes);
        for (size_t i = 0; i < n->items.count; i++) {
            strnodes[i] = n->items.items[i];
        }
        cx_node_t **strvals = (cx_node_t **)velo_arena_alloc(
            &cg->cx_arena, n->items.count * sizeof *strvals);
        cx_node_t *stroppre = NULL;
        if (!cg_seq_call_default(cg, mod, n, strnodes, n->items.count, strvals,
                                 &stroppre)) {
            return cx_text(cg, "");
        }
        cx_push(cg, seq, cx_textf(cg, "%s(", fn));
        bool first = true;
        if (wants_arena) {
            cx_push(cg, seq, cx_text(cg, "velo__arena"));
            first = false;
        }
        for (size_t i = 0; i < n->items.count; i++) {
            if (!first) {
                cx_push(cg, seq, cx_text(cg, ", "));
            }
            cx_push(cg, seq, strvals[i]);
            first = false;
        }
        if (wants_err) {
            if (!first) {
                cx_push(cg, seq, cx_text(cg, ", "));
            }
            cx_push(cg, seq, cx_text(cg, "velo__err"));
        }
        cx_push(cg, seq, cx_text(cg, ")"));
        return cg_seq_finish(cg, stroppre, seq);
    }
    return NULL;
}

/* Scalar/string conversions. Most are a plain C cast; only str-from-a-
 * number and to-a-number-from-a-string need a helper. str(str) / int of
 * an int are the identity. */
static cx_node_t *
lower_call_str(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *arg = n->items.items[0];
    /* str(char): the char's UTF-8 encoding, NOT the decimal of its code
     * point. A char maps to CT_INT, so this is keyed on the arg's
     * static type. Never faults (the char is a valid scalar value
     * already). */
    if (arg->rtype != NULL && arg->rtype->kind == VELO_LT_ARRAY) {
        /* str(Array[U8]) -> a byte copy. ITS OWN
         * ARM, never folded into the scalar ternary at the tail of
         * this branch: that ternary's else-arm is CT_BOOL, so an
         * array falling through would render as "True"/"False". */
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_from_u8_array(velo__arena, "));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (expr_is_none_typed(arg)) {
        /* str(None) / f"{None}": the text "None", the
         * VM's rendering. ITS OWN ARM for the same reason as the
         * Array one: the scalar ternary's else-arm is the bool
         * renderer. A None-typed CALL is still evaluated (for its
         * effects) and discarded -- a void left operand of the comma
         * is ISO C. */
        if (arg->kind == VELO_AST_NONE) {
            return cx_text(cg, "velo_cgstr_lit(velo__arena, \"None\", 4)");
        }
        cx_push(cg, seq, cx_text(cg, "((void)("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq,
                cx_text(cg, "), velo_cgstr_lit(velo__arena, \"None\", "
                            "4))"));
        return seq;
    }
    if (arg->rtype != NULL && arg->rtype->kind == VELO_LT_CHAR) {
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_from_char(velo__arena, "));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    cg_ctype_t at = ctype_of(arg);
    if (str_render_shape(arg->rtype) && str_render_ct(at)) {
        /* str(List/Set/Dict/sum): the print walker's text; the slot is the
         * object pointer (None is NULL), or for a sum an arena cell of its
         * {tag, obj} pair, the slot a sum element takes in a container (an
         * OOM-latched NULL cell reads as None). The argument is lowered
         * once. */
        uint32_t id = cg_render_desc_intern(cg, mod, at, arg->rtype);
        if (id == UINT32_MAX) {
            return cx_text(cg, ""); /* latched */
        }
        char ix[24];
        snprintf(ix, sizeof ix, "%uu", id);
        cx_push(cg, seq, cg_render_str_call(cg, ix));
        if (at == CT_TUPLE) {
            /* a by-value tuple: the arena copy a container slot holds,
             * which the render descriptor reads as a print does */
            cx_push(cg, seq, lower_slot_store(cg, mod, CT_TUPLE, arg));
            cx_push(cg, seq, cx_text(cg, ")"));
            return seq;
        }
        cx_push(cg, seq,
                cx_text(cg, at == CT_SUM
                                ? "(int64_t)(uintptr_t)velo_cgproto_cell("
                                  "velo__arena, "
                                : "(int64_t)(uintptr_t)("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq, cx_text(cg, "))"));
        return seq;
    }
    if (at == CT_STRING && node_is_nullable(arg)) {
        /* a `str | None`: the string, or `None` for the NULL one */
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_or_none("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    if (at == CT_STRING) {
        return lower_native_expr(cg, mod, arg); /* str(str) is the identity */
    }
    if (at == CT_OPTIONAL) {
        /* a by-value `T | None`: its family's helper, handed the payload's
         * converter (the gate admitted only a payload that has one) */
        char name[192];
        const char *conv = opt_str_converter(arg->rtype);
        if (conv == NULL || !opt_cname_buf(cg, arg->rtype, name, sizeof name)) {
            cg_fail(cg, n, VELO_CG_UNSUPPORTED,
                    "str() of an optional the emitter cannot name");
            return cx_text(cg, "");
        }
        cx_push(cg, seq,
                cx_textf(cg,
                         "%s" VELO_MANGLE_JOINT_INTERNAL "str(velo__arena, ",
                         name));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq, cx_textf(cg, ", %s)", conv));
        return seq;
    }
    if (at == CT_STRUCT) {
        /* str(struct): a null ref (a None-valued struct) renders "None"
         * — matching the interpreters, which see it as VELO_LANG_NONE —
         * and short-circuits before any deref. A non-null struct
         * stringifies through its `__str__` (returns a velo_cgstr*), or
         * the opaque `#<Name>` literal. The opaque form lowers the
         * argument once (the ternary condition); the `__str__` form
         * reads it twice (condition and `self`), so a call-bearing
         * argument goes through a sequencing temp below. */
        const velo_ast_node_t *sd =
            arg->rtype != NULL ? arg->rtype->sdecl : NULL;
        const velo_ast_node_t *strm =
            sd != NULL ? method_of(sd, "__str__", 7) : NULL;
        uint32_t snlen = 6;
        const char *nm =
            sd != NULL ? velo_ast_struct_shown_name(sd, &snlen) : "struct";
        int nlen = (int)snlen;
        /* A `__str__` form reads the argument twice (null test and
         * `self`), so a call-bearing argument is evaluated once into a
         * sequencing temp. */
        const char *stmp = NULL;
        if (strm != NULL && cg->arg_seq_active && node_has_call(arg)) {
            stmp = cg_arg_temp_new(cg, CT_STRUCT, sd, arg->rtype);
            if (stmp == NULL) {
                return cx_text(cg, "");
            }
        }
        cx_push(cg, seq, cx_text(cg, "("));
        if (stmp != NULL) {
            cx_push(cg, seq, cx_textf(cg, "%s = (", stmp));
            cx_push(cg, seq, lower_native_expr(cg, mod, arg));
            cx_push(cg, seq, cx_text(cg, "), "));
            cx_push(cg, seq, cx_text(cg, stmp));
        } else {
            cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        }
        cx_push(cg, seq,
                cx_text(cg, " == NULL ? velo_cgstr_lit(velo__arena, "
                            "\"None\", 4) : "));
        if (strm != NULL) {
            /* sd is non-NULL here by construction: strm came from
             * method_of(sd, …) above, so a NULL sd could not have
             * produced one. */
            cx_push(cg, seq,
                    cx_member_cname(cg, cg->user_prefix, mod, sd, strm->text,
                                    strm->text_len));
            cx_push(cg, seq, cx_text(cg, "("));
            bool first = true;
            if (native_uses_arena(cg)) {
                cx_push(cg, seq, cx_text(cg, "velo__arena"));
                first = false;
            }
            if (cg->native_has_files) {
                cx_push(cg, seq, cx_text(cg, first ? "" : ", "));
                cx_push(cg, seq, cx_text(cg, "velo__files"));
                first = false;
            }
            if (cg->native_has_channels) {
                cx_push(cg, seq, cx_text(cg, first ? "" : ", "));
                cx_push(cg, seq, cx_text(cg, "velo__chans"));
                first = false;
            }
            if (cg->native_has_sockets) {
                cx_push(cg, seq, cx_text(cg, first ? "" : ", "));
                cx_push(cg, seq, cx_text(cg, "velo__sockets"));
                first = false;
            }
            if (cg->native_has_fallible) {
                cx_push(cg, seq, cx_text(cg, first ? "" : ", "));
                cx_push(cg, seq, cx_text(cg, "velo__err"));
                first = false;
            }
            cx_push(cg, seq, cx_text(cg, first ? "" : ", "));
            /* self */
            cx_push(cg, seq,
                    stmp != NULL ? cx_text(cg, stmp)
                                 : lower_native_expr(cg, mod, arg));
            cx_push(cg, seq, cx_text(cg, ")"));
        } else {
            cx_push(cg, seq,
                    cx_textf(cg,
                             "velo_cgstr_lit(velo__arena, \"#%.*s\", "
                             "%d)",
                             nlen, nm, nlen + 1));
        }
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    cx_push(cg, seq,
            cx_text(cg, at == CT_INT ? "velo_cgstr_from_i64(velo__arena, "
                        : at == CT_FLOAT
                            ? "velo_cgstr_from_f64(velo__arena, "
                            : "velo_cgstr_from_bool(velo__arena, "));
    cx_push(cg, seq, lower_native_expr(cg, mod, arg));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

static cx_node_t *
lower_call_format(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    /* format(value, spec): the VALUE is polymorphic (int/float/str),
     * so — exactly like str()/int()/float() above — this picks one of
     * three thin wrappers by the arg's static type rather than
     * calling one fixed C function (formatlang.h's doc explains why
     * `format` cannot be a plain cname row). All three thread
     * velo__err (node_has_fallible admits VELO_AST_CALL_BUILTIN_FORMAT
     * for exactly this reason: a malformed spec is a runtime fault,
     * matching format()'s `-> str` signature with no error union).
     *
     * SEQUENCED: value and spec must not lower as
     * two independent C call arguments against the VM's fixed
     * left-to-right source order (compiler.c's generic native
     * dispatch loop — `format` carries no dedicated opcode arm).
     * Gathered with cg_seq_call_default. */
    const velo_ast_node_t *val = n->items.items[0];
    const velo_ast_node_t *spec = n->items.items[1];
    cg_ctype_t vt = ctype_of(val);
    const velo_ast_node_t *fmtnodes[2] = {val, spec};
    cx_node_t *fmtvals[2];
    cx_node_t *fmtpre = NULL;
    if (!cg_seq_call_default(cg, mod, n, fmtnodes, 2, fmtvals, &fmtpre)) {
        return cx_text(cg, "");
    }
    cx_push(cg, seq,
            cx_text(cg, vt == CT_INT     ? "velo_cg_format_i64(velo__arena, "
                        : vt == CT_FLOAT ? "velo_cg_format_f64(velo__arena, "
                                         : "velo_cg_format_str(velo__arena, "));
    cx_push(cg, seq, fmtvals[0]);
    cx_push(cg, seq, cx_text(cg, ", "));
    cx_push(cg, seq, fmtvals[1]);
    cx_push(cg, seq, cx_text(cg, ", velo__err)"));
    return cg_seq_finish(cg, fmtpre, seq);
}

static cx_node_t *
lower_call_int(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *arg = n->items.items[0];
    if (n->items.count == 2) {
        /* int(s, base): the wrapper takes the base; the VM evaluates the str
         * then the base, so the two are sequenced. */
        const velo_ast_node_t *inodes[2] = {n->items.items[0],
                                            n->items.items[1]};
        cx_node_t *ivals[2];
        cx_node_t *ipre = NULL;
        if (!cg_seq_call_default(cg, mod, n, inodes, 2, ivals, &ipre)) {
            return cx_text(cg, "");
        }
        cx_push(cg, seq, cx_text(cg, "velo_cgint_eu(velo__arena, "));
        cx_push(cg, seq, ivals[0]);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, ivals[1]);
        cx_push(cg, seq, cx_text(cg, ")"));
        return cg_seq_finish(cg, ipre, seq);
    }
    if (ctype_of(arg) == CT_STRING) {
        if (n->rtype != NULL && n->rtype->kind == VELO_LT_ERRUNION) {
            /* The fallible (runtime-str) overload:
             * `int ! ValueError` via the per-program wrapper (base 10). */
            cx_push(cg, seq, cx_text(cg, "velo_cgint_eu(velo__arena, "));
            cx_push(cg, seq, lower_native_expr(cg, mod, arg));
            cx_push(cg, seq, cx_text(cg, ", 10)"));
            return seq;
        }
        /* A compile-time-PROVEN literal (the checker parsed it):
         * plain scalar; the latch shim can never fire. */
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_to_i64("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
        return seq;
    }
    if (ctype_of(arg) == CT_FLOAT) {
        /* A float: velo_cgf2i (cgrt.h -> velo_lang_f2i, float_ops.h),
         * the VM's own rule -- truncate, or FAULT on nan/inf/|x| >=
         * 2^63. node_has_fallible admits this
         * shape, which threads velo__err and forces cgrt.h. */
        cx_push(cg, seq, cx_text(cg, "velo_cgf2i("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "(int64_t)(")); /* int/bool/enum ->
                                                  * int (enum = its
                                                  * value) */
    cx_push(cg, seq, lower_native_expr(cg, mod, arg));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

static cx_node_t *
lower_call_float(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    const velo_ast_node_t *arg = n->items.items[0];
    if (ctype_of(arg) == CT_STRING) {
        if (n->rtype != NULL && n->rtype->kind == VELO_LT_ERRUNION) {
            cx_push(cg, seq, cx_text(cg, "velo_cgfloat_eu(velo__arena, "));
            cx_push(cg, seq, lower_native_expr(cg, mod, arg));
            cx_push(cg, seq, cx_text(cg, ")"));
            return seq;
        }
        cx_push(cg, seq, cx_text(cg, "velo_cgstr_to_f64("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq, cx_text(cg, ", velo__err)"));
        return seq;
    }
    cx_push(cg, seq, cx_text(cg, "(double)(")); /* int/float/bool -> float */
    cx_push(cg, seq, lower_native_expr(cg, mod, arg));
    cx_push(cg, seq, cx_text(cg, ")"));
    return seq;
}

/* str, format, int and float. */
cx_node_t *
lower_call_conversions(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    if (call_is(n, VELO_AST_CALL_BUILTIN_STR)) {
        return lower_call_str(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_FORMAT)) {
        return lower_call_format(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_INT)) {
        return lower_call_int(cg, mod, n);
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_FLOAT)) {
        return lower_call_float(cg, mod, n);
    }
    return NULL;
}

/* Arithmetic builtins -> libm on doubles. round() of a FLOAT is
 * velo_cgfround (cgrt.h -> velo_lang_fround, float_ops.h: rint, then
 * the VM's fit test -- a nan/inf/out-of-range result FAULTS,
 * DEC-548-2, node_has_fallible admits exactly that
 * shape); round() of an int-like (int/bool/enum) is the identity
 * cast, as nat_round's -- never a trip through double. round(x, nd)
 * (a float and an int) is velo_lang_fround_nd and never faults. abs/min/max
 * use a generated helper by the (int/float) result type. */
cx_node_t *
lower_call_math(cg_t *cg, uint16_t mod, const velo_ast_node_t *n)
{
    cx_node_t *seq = cx_seq(cg);
    if (call_is_round(n) && n->items.count == 2) {
        /* round(x, nd): the VM evaluates x then nd; sequenced, never two
         * plain C call arguments. Never faults. */
        const velo_ast_node_t *rnodes[2] = {n->items.items[0],
                                            n->items.items[1]};
        cx_node_t *rvals[2];
        cx_node_t *rpre = NULL;
        if (!cg_seq_call_default(cg, mod, n, rnodes, 2, rvals, &rpre)) {
            return cx_text(cg, "");
        }
        cx_push(cg, seq, cx_text(cg, "velo_lang_fround_nd("));
        cx_push(cg, seq, rvals[0]);
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, rvals[1]);
        cx_push(cg, seq, cx_text(cg, ")"));
        return cg_seq_finish(cg, rpre, seq);
    }
    if (call_is_round(n)) {
        const velo_ast_node_t *arg = n->items.items[0];
        if (ctype_of(arg) == CT_FLOAT) {
            cx_push(cg, seq, cx_text(cg, "velo_cgfround("));
            cx_push(cg, seq, lower_native_expr(cg, mod, arg));
            cx_push(cg, seq, cx_text(cg, ", velo__err)"));
            return seq;
        }
        cx_push(cg, seq, cx_text(cg, "(int64_t)("));
        cx_push(cg, seq, lower_native_expr(cg, mod, arg));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    /* id(x): the object's address AS the identity — an opaque token,
     * only ever compared or hashed. The cast is spelled to match
     * nat_id's CHARACTER FOR CHARACTER so both backends yield the same
     * int for the same object (including None -> a null pointer -> 0);
     * that agreement, not the choice of uintptr_t, is what the parity
     * case pins. (Struct references are stored elsewhere here as a bare
     * `(int64_t)ptr`; identical on any 64-bit target, and the two
     * values are never compared with each other.) */
    if (call_is(n, VELO_AST_CALL_BUILTIN_ID)) {
        cx_push(cg, seq, cx_text(cg, "(int64_t)(uintptr_t)("));
        cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
        cx_push(cg, seq, cx_text(cg, ")"));
        return seq;
    }
    /* hash(x): a hashable scalar's 64-bit hash. A str hashes its bytes
     * (FNV-1a), every other kind is int-represented
     * (int/bool/char/enum) and hashes its int64. Both via int_ops.h's
     * velo_lang_hash_* — the SAME functions nat_hash calls, so
     * `hash(x)` yields the identical int on both backends (the result
     * is user-visible). */
    if (call_is(n, VELO_AST_CALL_BUILTIN_HASH)) {
        const velo_ast_node_t *arg = n->items.items[0];
        if (ctype_of(arg) == CT_STRING) {
            cx_push(cg, seq, cx_text(cg, "velo_cghash_str("));
            cx_push(cg, seq, lower_native_expr(cg, mod, arg));
            cx_push(cg, seq, cx_text(cg, ")"));
        } else {
            cx_push(cg, seq, cx_text(cg, "velo_lang_hash_i64((int64_t)("));
            cx_push(cg, seq, lower_native_expr(cg, mod, arg));
            cx_push(cg, seq, cx_text(cg, "))"));
        }
        return seq;
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_ABS)) {
        if (ctype_of(n) == CT_INT) {
            cx_push(cg, seq, cx_text(cg, "velo_cgabs_i64("));
            cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
            cx_push(cg, seq, cx_text(cg, ")"));
        } else {
            cx_push(cg, seq, cx_text(cg, "fabs((double)("));
            cx_push(cg, seq, lower_native_expr(cg, mod, n->items.items[0]));
            cx_push(cg, seq, cx_text(cg, "))"));
        }
        return seq;
    }
    if (call_is(n, VELO_AST_CALL_BUILTIN_MIN) ||
        call_is(n, VELO_AST_CALL_BUILTIN_MAX)) {
        bool is_max = call_is(n, VELO_AST_CALL_BUILTIN_MAX);
        bool is_int = ctype_of(n) == CT_INT;
        bool is_str = ctype_of(n) == CT_STRING; /* all-str (DG3a) */
        const char *fn = is_max   ? (is_str   ? "velo_cgmax_str"
                                     : is_int ? "velo_cgmax_i64"
                                              : "velo_cgmax_f64")
                         : is_str ? "velo_cgmin_str"
                         : is_int ? "velo_cgmin_i64"
                                  : "velo_cgmin_f64";
        /* Left fold: max(a,b,c) -> cgmax(cgmax(a, b), c). Each
         * lowered argument appears exactly once textually
         * (scalars by value, str by pointer), so each is
         * evaluated once.
         *
         * SEQUENCED: every argument must not lower as an
         * independent C call argument (nested one level per fold
         * step) against the VM's fixed left-to-right source order
         * (compiler.c's generic native dispatch loop) — sequencing
         * the whole group up front, in source order, keeps the
         * fold's own textual nesting from being read as an
         * evaluation-order guarantee C does not give it. Gathered
         * with cg_seq_call_default. */
        size_t count = n->items.count;
        const velo_ast_node_t **mmnodes =
            (const velo_ast_node_t **)velo_arena_alloc(&cg->cx_arena,
                                                       count * sizeof *mmnodes);
        for (size_t i = 0; i < count; i++) {
            mmnodes[i] = n->items.items[i];
        }
        cx_node_t **mmvals = (cx_node_t **)velo_arena_alloc(
            &cg->cx_arena, count * sizeof *mmvals);
        cx_node_t *mmpre = NULL;
        if (!cg_seq_call_default(cg, mod, n, mmnodes, count, mmvals, &mmpre)) {
            return cx_text(cg, "");
        }
        for (size_t i = 1; i < count; i++) {
            cx_push(cg, seq, cx_textf(cg, "%s(", fn));
        }
        cx_push(cg, seq, mmvals[0]);
        for (size_t i = 1; i < count; i++) {
            cx_push(cg, seq, cx_text(cg, ", "));
            cx_push(cg, seq, mmvals[i]);
            cx_push(cg, seq, cx_text(cg, ")"));
        }
        return cg_seq_finish(cg, mmpre, seq);
    }
    return NULL;
}
