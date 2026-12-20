/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* @extern C-FFI wrapper emission: the C type spellings of an @extern
 * signature, the plain, no-runtime and complex wrapper families
 * (emit_extern_wrappers / _nrt_ / _cpx_), the strdup helper, the per-program
 * system-header include list (emit_extern_includes, cg_sys_header_seen) and
 * the wrapper-shape predicates. Split out of codegen.c; see that
 * file's header for the family. */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/dtype.h"       /* an Array[T] param's dtype */
#include "velo/lang/extern_ffi.h"  /* fixed-width field classification */
#include "velo/lang/extern_plan.h" /* the recorded plan */
#include "velo/lang/faultmsg.h"    /* EXTERN_NO_SCHEDULER, _STRIDED_BUF */
#include "velo/lang/meta.h"
#include "velo/lang/type.h"
#include "velo/lang/value.h" /* VELO_LANG_EVAL_ERROR_MAX */
#include "velo/types.h"

static bool extern_has_u8_array_param(const cg_t *cg,
                                      const velo_ast_node_t *decl);

static bool extern_has_str_list_param(const cg_t *cg,
                                      const velo_ast_node_t *decl);
static bool extern_has_str_param(const cg_t *cg, const velo_ast_node_t *decl);

/* Emit the unquoted body of an `@extern` string-literal slice (a `name=` C
 * identifier / type, used verbatim — these are C symbols, not escaped text). */
void
emit_extern_lit(FILE *out, const char *lit, uint32_t len)
{
    if (len >= 2) { /* strip the surrounding quotes */
        fwrite(lit + 1, 1, (size_t)(len - 2), out);
    }
}

/* Emit the C type of an opaque `@extern` handle struct: its `name=` (the
 * header-provided handle type) verbatim. Still a streaming spelling authority
 * — emit_native_type spells handle types through it at write time.
 *
 * `name=` must denote a POINTER type — a header's pointer typedef, or an
 * explicit `"T *"`. Nothing here can check that (the string is a C type name,
 * and only a C compiler knows what a typedef means), so the check is emitted
 * alongside the program: see emit_extern_handle_pins. */
void
emit_extern_handle_cname(cg_t *cg, const velo_ast_node_t *sdecl)
{
    velo_lang_meta_extern_t ext;
    if (velo_lang_meta_extern(sdecl, &ext, NULL) == VELO_SUCCESS) {
        emit_extern_lit(cg->out, ext.name, ext.name_len);
    }
}

/* cx_emit_ctor_cname: declared in codegen_expr_internal.h —
 * codegen_async_await.c's Slice B struct-RESULT read
 * (emit_await_complex_struct_result) names the arena constructor through it
 * too. */

/* The same spelling as a build-time node (a write-time delegate re-reading the
 * meta, the same shape as a call site's extern symbol). */
cx_node_t *
lower_extern_handle_cname(cg_t *cg, const velo_ast_node_t *sdecl)
{
    return cx_delegate(cg, cx_emit_extern_lit, 0, sdecl);
}

/* The `@extern` no-free-scheduler fault's wording, FORMATTED
 * HERE at compile time and emitted as a string literal: the
 * runtime kind and the C symbol are both known now, and a literal rides a
 * sync-call callee's failed future as a POINTER (velo_cgfault_adopt), so the
 * caller prints it whole as the VM does -- a runtime-formatted copy would be
 * cut to the carried-text bound (VELO_LANG_FAULT_CARRY_TEXT_MAX). Formatted by
 * the VM's own row (extern_ffi.c) into the VM's own message capacity. */
static cx_node_t *
extern_no_scheduler_msg(cg_t *cg, const velo_ast_node_t *fn, const char *kind)
{
    velo_lang_meta_extern_t ext;
    char sym[VELO_LANG_EVAL_ERROR_MAX] = "";
    if (velo_lang_meta_extern(fn, &ext, NULL) == VELO_SUCCESS &&
        ext.name_len >= 2) {
        /* The unquoted body, as emit_extern_lit: `name=` is a C identifier,
         * so it carries no escape the VM's decoded symbol would differ by. */
        (void)snprintf(sym, sizeof sym, "%.*s", (int)(ext.name_len - 2),
                       ext.name + 1);
    }
    char msg[VELO_LANG_EVAL_ERROR_MAX];
    int n = snprintf(msg, sizeof msg, VELO_LANG_FAULT_EXTERN_NO_SCHEDULER_FMT,
                     kind, sym);
    size_t len = n < 0                    ? 0
                 : (size_t)n < sizeof msg ? (size_t)n
                                          : sizeof msg - 1;
    return cx_copy_n(cg, CX_CSTR, msg, (uint32_t)len);
}

/* @ref cg_xrec_begin (codegen_feature_internal.h). */
void
cg_xrec_begin(const velo_ast_node_t *fn)
{
    if (!VELO_LANG_EXTERN_REC_ON()) {
        return;
    }
    velo_lang_extern_rec_event_t ev = {.kind = VELO_LANG_EXTERN_REC_BEGIN,
                                       .backend = VELO_LANG_EXTERN_REC_NATIVE,
                                       .decl = fn};
    velo_lang_extern_rec_note(&ev);
}

/* @ref cg_xrec_slot (codegen_feature_internal.h). */
void
cg_xrec_slot(const velo_ast_node_t *fn, uint32_t c, int kind, size_t p,
             const velo_ast_node_t *sd, bool out, int out_kind)
{
    if (!VELO_LANG_EXTERN_REC_ON()) {
        return;
    }
    velo_lang_extern_rec_event_t ev = {.kind = VELO_LANG_EXTERN_REC_SLOT,
                                       .backend = VELO_LANG_EXTERN_REC_NATIVE,
                                       .decl = fn,
                                       .c_index = c,
                                       .ctype = (velo_extern_ctype_t)kind,
                                       .out = out,
                                       .out_kind =
                                           (velo_extern_ctype_t)out_kind,
                                       .param = (uint32_t)p,
                                       .sdecl = sd};
    velo_lang_extern_rec_note(&ev);
}

/* Records the C result's kind for @p fn, as cg_xrec_slot does a parameter's. */
static void
cg_xrec_ret(const velo_ast_node_t *fn, int kind, const velo_ast_node_t *sd)
{
    if (!VELO_LANG_EXTERN_REC_ON()) {
        return;
    }
    velo_lang_extern_rec_event_t ev = {.kind = VELO_LANG_EXTERN_REC_RET,
                                       .backend = VELO_LANG_EXTERN_REC_NATIVE,
                                       .decl = fn,
                                       .ctype = (velo_extern_ctype_t)kind,
                                       .sdecl = sd};
    velo_lang_extern_rec_note(&ev);
}

/* @ref cg_extplan (codegen_feature_internal.h). */
const velo_lang_extern_decl_plan_t *
cg_extplan(const cg_t *cg, const velo_ast_node_t *fn)
{
    return velo_lang_extern_plan_find(cg->extplan, fn);
}

/* @ref cg_extern_view_field_kind (codegen_feature_internal.h). */
unsigned
cg_extern_view_field_kind(const velo_ast_node_t *sdecl, size_t idx)
{
    velo_extern_struct_layout_t lay;
    velo_lang_extern_view_model(sdecl, &lay);
    /* The checker caps a view at VELO_EXTERN_MAX_FIELDS fields and resolved
     * the read's index, so a miss is unreachable; HANDLE reads as int. */
    return idx < lay.nfields ? lay.field_kinds[idx] : VELO_EXTERN_HANDLE;
}

/* The plan of BLOCKING `@extern` @p fn (NULL for a coroutine extern, a
 * `@native` or anything else): what every wrapper-shape predicate, gate and
 * emitter below reads. */
static const velo_lang_extern_decl_plan_t *
xplan_blocking(const cg_t *cg, const velo_ast_node_t *fn)
{
    const velo_lang_extern_decl_plan_t *dp = cg_extplan(cg, fn);
    return dp != NULL && !dp->coroutine ? dp : NULL;
}

static cx_node_t *extern_world_check(cg_t *cg, const velo_ast_node_t *fn,
                                     const char *bail);

/* The exact C type a ROW crosses as (`int8_t`): the row's own C spelling
 * (velo/lang/extern_abi.h); a shape keeps the velo-facing
 * `int64_t` the former `default:` arm gave it (no admitted path asks). */
static const char *
extern_c_of(velo_extern_ctype_t ct)
{
    const char *c = velo_lang_extern_ctype_c_name(ct);
    return c != NULL ? c : "int64_t";
}

/* The VELO-FACING C type a row is carried as in a wrapper (`int64_t` /
 * `double`, the row's value kind) -- the one copy of the `"double" : "int64_t"`
 * choice; a shape answers `int64_t`. */
static const char *
extern_velo_c_of(velo_extern_ctype_t ct)
{
    const char *c = velo_lang_extern_ctype_velo_c_name(ct);
    return c != NULL ? c : "int64_t";
}

/* @ref lower_extern_arg_cast (codegen_feature_internal.h). */
cx_node_t *
lower_extern_arg_cast(cg_t *cg, int kind)
{
    const char *c = velo_lang_extern_ctype_c_name((velo_extern_ctype_t)kind);
    return c != NULL ? cx_textf(cg, "(%s)", c) : NULL;
}

/* The C type a native extern struct passed BY POINTER (or, since
 * scheduler-scale Slice B, RETURNED by a complex extern) wraps in generated
 * C: its `@extern[name=...]` (the header's real struct type). Non-static:
 * codegen_async_await.c's Slice B struct-RESULT read
 * (emit_await_complex_struct_result) names the same type for its transient
 * unpack local. */
cx_node_t *
lower_native_struct_c_type(cg_t *cg, uint16_t mod, const velo_ast_node_t *sdecl)
{
    (void)mod;
    velo_lang_meta_extern_t ext;
    velo_error_code_t rc = velo_lang_meta_extern(sdecl, &ext, NULL);
    /* The 2b-i checker guarantees a native extern struct param carries @extern
     * meta; without it the temp decl would emit no type name (broken C). */
    assert(rc == VELO_SUCCESS);
    (void)rc;
    return cx_delegate(cg, cx_emit_extern_lit, 0, sdecl);
}

/* The wrapper's velo-facing return C type for @p dp's C return (a row, a
 * handle or None); *has_ret reports whether there is one at all -- None is
 * void. A str / by-value struct return never reaches here
 * (push_extern_wrapper_ret_type answers those first). */
static cx_node_t *
lower_extern_wrapper_ret_type(cg_t *cg, const velo_lang_extern_decl_plan_t *dp,
                              bool *has_ret)
{
    if (dp->ret.kind == VELO_EXTERN_VOID) {
        *has_ret = false;
        return cx_text(cg, "void");
    }
    *has_ret = true;
    if (dp->ret.kind == VELO_EXTERN_HANDLE) { /* an opaque handle return */
        return lower_extern_handle_cname(cg, dp->ret.sdecl);
    }
    return cx_text(cg, extern_velo_c_of(dp->ret.kind));
}

/* Does the C symbol behind @p dp return a VALUE (as opposed to `-> None`)?
 * With `Out[T]` parameters that question differs from "does the
 * wrapper return something": the wrapper always does, and this decides only
 * whether the C result occupies position 0 of the derived tuple. The plan's
 * return, the same answer the VM's descriptor copies. */
static bool
extern_c_return_is_value(const velo_lang_extern_decl_plan_t *dp)
{
    return dp->ret.kind != VELO_EXTERN_VOID;
}

/* How many values an `@extern` with `Out[T]` parameters hands back: the C
 * result (when it has one) plus one per out. THE decision for bare-vs-many,
 * and it must be this COUNT rather than "does the derived type lower as
 * CT_TUPLE" — a HOMOGENEOUS tuple (`Tuple[int, int]`, the shape an `-> i32`
 * with an `Out[i32]` produces, which is an extremely common C signature) is
 * runtime-identical to a list and does NOT lower as CT_TUPLE. */
static int
extern_out_value_count(const velo_ast_node_t *fn)
{
    /* Asked of the DERIVED RETURN TYPE the checker recorded, not re-counted
     * from the declaration: one source, so the count cannot drift from the
     * checker's.
     *
     * velo_lang_type_value_count is a SEMANTIC accessor — it reads `nelems`
     * and ignores representation. That is the whole point here: the test this
     * replaced asked `ctype_of_type(vrt) == CT_TUPLE`, and a UNIFORM derived
     * return (an `-> i32` with an `Out[i32]`) is a list, not a by-value tuple,
     * so the ctype answered "one value" for two and the wrapper dropped the C
     * result. */
    const struct velo_lang_type *vrt = extern_velo_ret_type(fn);
    if (vrt == NULL) {
        /* UNKNOWN, and it must not fall through as "one value". With outs
         * present the checker records a derived return; a missing one means
         * the recording failed (project_type's OOM path), and answering 1 sent
         * the wrapper down the BARE arm — dropping the C result and emitting C
         * that does not compile, from an --emit-c that exits 0. Answering MANY
         * routes it to the decline the gate already has. */
        return velo_lang_extern_decl_has_outs(fn) ? 2 : 1;
    }
    return (int)velo_lang_type_value_count(vrt);
}

/* An `@extern` whose derived return has several values of ONE type (an `-> i32`
 * with an `Out[i32]`): runtime-identical to a list, with no by-value C tuple
 * for the wrapper to build. Read by extern_out_lowers_as_list and
 * extern_out_list_declines below. */
static bool
extern_out_is_list_shaped(const velo_ast_node_t *fn)
{
    if (!velo_lang_extern_decl_has_outs(fn) ||
        extern_out_value_count(fn) <= 1) {
        return false;
    }
    const struct velo_lang_type *vrt = extern_velo_ret_type(fn);
    /* `vrt == NULL` is REACHABLE only because the count above reports MANY for
     * it (see extern_out_value_count). */
    return vrt == NULL || ctype_of_type(vrt) != CT_TUPLE;
}

/* A list-shaped derived return that DOES lower: its type is the
 * backend's i64-slot list (CT_LIST_I64), so the wrapper returns that list,
 * built in the arena. Read by: push_extern_wrapper_ret_type (the type),
 * emit_extern_wrappers (the assembly, the fault bail, the skip),
 * extern_wrapper_takes_arena, and the call gate in native_expr_ok. */
static bool
extern_out_lowers_as_list(const velo_ast_node_t *fn)
{
    if (!extern_out_is_list_shaped(fn)) {
        return false;
    }
    /* The backend's OWN representation of a uniform tuple (ctype_of_type's
     * VELO_LT_TUPLE arm with `elem` set): the i64-slot list a user task's
     * `-> Tuple[int, int]` returns too, so every reader of the derived type
     * (a destructuring, an index, a print) already reads it. A by-value
     * record here would disagree with all of them. A NULL type (the
     * recording failed) or an element no slot stores stays declined. */
    const struct velo_lang_type *vrt = extern_velo_ret_type(fn);
    return vrt != NULL && ctype_of_type(vrt) == CT_LIST_I64;
}

bool
extern_out_list_declines(const velo_ast_node_t *fn)
{
    return extern_out_is_list_shaped(fn) && !extern_out_lowers_as_list(fn);
}

bool
extern_wrapper_takes_arena(const cg_t *cg, uint16_t mod,
                           const velo_ast_node_t *fn)
{
    return extern_returns_str(cg, fn) ||
           extern_returns_native_struct(cg, mod, fn) != NULL ||
           extern_has_str_list_param(cg, fn) || extern_has_str_param(cg, fn) ||
           extern_has_u8_array_param(cg, fn) || extern_out_lowers_as_list(fn);
}

/* One value of a list-shaped derived return, encoded into its i64 slot: the
 * element's ctype decides, as lower_slot_store's does for a literal (a float
 * is bit-reinterpreted, a handle stores its pointer, int/bool as they are).
 * @p expr is the C spelling of the value at velo width. */
static void
push_list_out_slot(cg_t *cg, cx_node_t *seq, cg_ctype_t elem_ct,
                   cx_node_t *expr)
{
    if (elem_ct == CT_FLOAT) {
        cx_push(cg, seq, cx_text(cg, "velo_cg_f64_to_slot((double)("));
        cx_push(cg, seq, expr);
        cx_push(cg, seq, cx_text(cg, "))"));
        return;
    }
    cx_push(cg, seq,
            cx_text(cg, ct_is_ptr(elem_ct) ? "(int64_t)(uintptr_t)("
                                           : "(int64_t)("));
    cx_push(cg, seq, expr);
    cx_push(cg, seq, cx_text(cg, ")"));
}

/* The VELO-FACING C type of out slot @p sl's value — what the wrapper
 * RETURNS it as. A handle keeps its header type (velo passes the pointer
 * through untouched; the plan holds the checker's resolution, so a DOTTED
 * `Out[mod.H]` is no special case); a fixed-width scalar widens to velo's own
 * int64_t / double, exactly as an ordinary scalar boundary value does.
 * Distinct from the TEMP's type, which must be the C width the callee
 * actually writes. */
static cx_node_t *
lower_out_velo_type(cg_t *cg, const velo_lang_extern_slot_t *sl)
{
    if (sl->out_kind == VELO_EXTERN_HANDLE) {
        return lower_extern_handle_cname(cg, sl->sdecl);
    }
    return cx_text(cg, extern_velo_c_of(sl->out_kind));
}

/* Emit a marshalling wrapper for every `@extern` function that takes a native
 * (transparent) struct BY POINTER: velo passes the struct's own value (velo
 * int/float fields); the wrapper packs those into a header-typed C temp, calls
 * the real C symbol with `&temp`, then copies the callee's writes back into the
 * velo struct — the real marshalling, no aliasing cast. A call site routes to
 * `velo_extwrap_<name>` instead of the C symbol.
 *
 * Contract: marshalling is BY NAME — each velo field name must equal the C
 * header member's name; a mismatch is a loud C compile error (unknown member).
 * The VM marshals BY its modelled OFFSET, so ORDER and WIDTH matter too: the
 * per-field _Static_asserts of emit_extern_layout_asserts make a mismatch a
 * named compile error as well, never silent-wrong. */

/* Push the `velo_extwrap_` wrapper's RETURN TYPE onto @p seq, and report
 * through @p out_has_ret whether there is one at all.
 *
 * Extracted so it has exactly ONE caller-visible definition read TWICE: the
 * signature, and the zero-valued bail an `Array[U8]` argument's contiguity
 * refusal returns. A second, hand-kept copy of
 * this four-way choice is the drift this file's own `extern_has_*` comments
 * warn about — and here it would be worse than usual, because the two copies
 * would disagree only for the declarations that can actually fault. */
static void
push_extern_wrapper_ret_type(cg_t *cg, cx_node_t *seq,
                             const velo_ast_node_t *fn,
                             const velo_lang_extern_decl_plan_t *dp,
                             bool *out_has_ret)
{
    if (dp->ret.kind == VELO_EXTERN_STR && dp->nouts == 0) {
        /* a velo string (a copy); with outs it rides the derived tuple */
        cx_push(cg, seq, cx_text(cg, "velo_cgstr *"));
        *out_has_ret = true;
    } else if (dp->ret.kind == VELO_EXTERN_STRUCT_VAL) { /* a velo struct */
        cx_push(cg, seq, cx_text(cg, "struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_struct_cname, fn->mod_id,
                             dp->ret.sdecl, NULL, NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, " *"));
        *out_has_ret = true;
    } else if (dp->nouts > 0) {
        /* The DERIVED return: the C result followed by each out. One value
         * (a void C return with a single out) stays BARE — the checker
         * made the same choice, so the two agree by reading one type. */
        const struct velo_lang_type *vrt = extern_velo_ret_type(fn);
        if (extern_out_lowers_as_list(fn)) {
            /* A UNIFORM derived return: the slot list. */
            cx_push(cg, seq, cx_text(cg, "velo_list_i64 *"));
        } else if (extern_out_value_count(fn) > 1) {
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_tup_cname, fn->mod_id, NULL, NULL,
                                 vrt, 0, NULL));
        } else {
            /* A void C return with ONE out: the value comes back bare. */
            for (uint8_t c = 0; c < dp->nslots; c++) {
                if (dp->slots[c].out) {
                    cx_push(cg, seq, lower_out_velo_type(cg, &dp->slots[c]));
                    break;
                }
            }
        }
        *out_has_ret = true;
    } else {
        cx_push(cg, seq, lower_extern_wrapper_ret_type(cg, dp, out_has_ret));
    }
}

void
emit_extern_wrappers(cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *fn = cg->prog->items.items[i];
        /* Never a COROUTINE extern: it is a module spawn, not a C symbol --
         * a wrapper for it would call an undeclared C function of the velo
         * task's name. */
        if (fn->kind != VELO_AST_TASK_DECL || fn->b != NULL ||
            !extern_needs_wrapper(cg, fn->mod_id, fn)) {
            continue;
        }
        if (extern_out_list_declines(fn)) {
            continue; /* no lowering (a call declines) */
        }
        velo_lang_meta_extern_t ext;
        if (velo_lang_meta_extern(fn, &ext, NULL) != VELO_SUCCESS) {
            continue;
        }
        /* THE RECORDED PLAN: every parameter's shape, the
         * struct it marshals and the return come from it -- this emitter
         * classifies no annotation and looks no struct up by name. */
        const velo_lang_extern_decl_plan_t *dp = xplan_blocking(cg, fn);
        /* Never a `runtime=` declaration: its call
         * routes to its dispatch trampoline (velo_extnrt_ /
         * velo_extcpx_, emit_extern_nrt_wrappers / _cpx_), which marshals
         * itself -- a velo_extwrap_ beside it would be uncalled C. */
        if (dp->runtime != VELO_LANG_EXTERN_RT_INLINE) {
            continue;
        }
        bool ret_str = dp->ret.kind == VELO_EXTERN_STR;
        bool has_str_array = extern_has_str_list_param(cg, fn);
        bool has_u8_array = extern_has_u8_array_param(cg, fn);
        bool has_u8_buf = extern_has_array_buf_param(cg, fn);
        const bool refusable = extern_world_refusable(cg, fn);
        const bool takes_err = extern_wrapper_takes_err(cg, fn);
        const bool has_outs = dp->nouts > 0;
        const velo_ast_node_t *ret_struct =
            extern_returns_native_struct(cg, fn->mod_id, fn);
        cx_node_t *seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "static "));
        bool has_ret;
        push_extern_wrapper_ret_type(cg, seq, fn, dp, &has_ret);
        cx_push(cg, seq, cx_text(cg, " "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo_extwrap_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, "("));
        bool first_param = true;
        if (takes_err) {
            /* THE FAULT LATCH: an `Array[U8]` argument must be a contiguous
             * byte block, and a strided view is refused HERE rather than
             * degraded; and a World refuses the call
             * itself (extern_world_refusable). Leading, the way velo_extnrt_'s
             * dispatch wrapper takes it, so the position in the argument list
             * does not depend on which other marshalling this declaration
             * happens to need. */
            cx_push(cg, seq, cx_text(cg, "velo_error_code_t *velo__err"));
            first_param = false;
        }
        /* Copies, the char*[]/uint8_t[] temps and a uniform derived
         * return's slot list are arena-allocated; the call site asks the
         * SAME predicate, so the two cannot drift. */
        const bool list_ret = extern_out_lowers_as_list(fn);
        if (extern_wrapper_takes_arena(cg, fn->mod_id, fn)) {
            if (!first_param) {
                cx_push(cg, seq, cx_text(cg, ", "));
            }
            cx_push(cg, seq, cx_text(cg, "velo_arena_t *velo__arena"));
            first_param = false;
        }
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            if (sl->out) {
                continue; /* the callee writes it; the wrapper owns the temp */
            }
            if (!first_param) {
                cx_push(cg, seq, cx_text(cg, ", "));
            }
            first_param = false;
            if (sl->kind == VELO_EXTERN_STR) { /* the wrapper takes a cgstr */
                cx_push(cg, seq, cx_textf(cg, "velo_cgstr *velo__a%zu", p));
            } else if (sl->kind == VELO_EXTERN_U8_BUF ||
                       sl->kind == VELO_EXTERN_ARRAY_PTR) {
                /* The array object itself, so
                 * the wrapper can reach its storage. NOT the i64-slot list
                 * the two arms below ride -- an Array is not a container of
                 * boxed elements (array.h), which is precisely why it can be
                 * a writable buffer at all. */
                cx_push(cg, seq, cx_textf(cg, "velo_cgarray *velo__a%zu", p));
            } else if (sl->kind == VELO_EXTERN_STR_ARRAY ||
                       sl->kind == VELO_EXTERN_U8_ARRAY) {
                /* List[str] and List[u8] both ride the i64-slot list (a
                 * List[str] element is a velo_cgstr * stored as int64 —
                 * the containers-carry-pointers model; a List[u8]
                 * element is a plain int64 slot holding a 0..255 value —
                 * containers are uniform regardless of element type). */
                cx_push(cg, seq, cx_textf(cg, "velo_list_i64 *velo__a%zu", p));
            } else if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                /* native struct -> velo struct ptr */
                cx_push(cg, seq, cx_text(cg, "struct "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_struct_cname, fn->mod_id,
                                     sl->sdecl, NULL, NULL, 0, NULL));
                cx_push(cg, seq, cx_textf(cg, " *velo__a%zu", p));
            } else if (sl->kind == VELO_EXTERN_EMIT_FN) {
                /* The Emit pair fans out to TWO wrapper parameters — the
                 * call site already passes (stub, envelope). Collapsed to
                 * one int64 this was uncompilable C behind a green
                 * --emit-c (the 7b implementer's latent-find, live the
                 * moment a str param forced the wrapper — every signal
                 * binding's shape). The fn param carries the stub's REAL
                 * type so a matching C slot (GSourceFunc) needs no cast;
                 * emit_cast= supplies one when the slot is GCallback. */
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "int (*velo__a%zu_fn)(void *), "
                                 "void *velo__a%zu_env",
                                 p, p));
            } else if (sl->kind == VELO_EXTERN_HANDLE) { /* opaque handle */
                cx_push(cg, seq, lower_extern_handle_cname(cg, sl->sdecl));
                cx_push(cg, seq, cx_textf(cg, " velo__a%zu", p));
            } else { /* a scalar velo value: int64 / double */
                cx_push(cg, seq,
                        cx_textf(cg, "%s ", extern_velo_c_of(sl->kind)));
                cx_push(cg, seq, cx_textf(cg, "velo__a%zu", p));
            }
        }
        if (first_param) {
            /* `()` declares no prototype in C11 (clang: -Wstrict-prototypes).
             */
            cx_push(cg, seq, cx_text(cg, "void"));
        }
        cx_push(cg, seq, cx_text(cg, ")\n{\n"));
        if (refusable) {
            cx_push(cg, seq, extern_world_check(cg, fn, "goto velo__extbail;"));
        }
        /* One TEMP per `Out[T]`, zero-initialised. Typed by what the CALLEE
         * writes (the header's own width for a scalar, the handle type for a
         * pointer) — not by velo's int64_t, which would be the wrong object
         * for the callee to write four bytes into. */
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            if (!sl->out) {
                continue;
            }
            cx_push(cg, seq, cx_text(cg, "    "));
            if (sl->out_kind == VELO_EXTERN_HANDLE) {
                cx_push(cg, seq, lower_extern_handle_cname(cg, sl->sdecl));
                cx_push(cg, seq, cx_textf(cg, " velo__o%zu = NULL;\n", p));
            } else {
                cx_push(cg, seq,
                        cx_textf(cg, "%s velo__o%zu = 0;\n",
                                 extern_c_of(sl->out_kind), p));
            }
        }
        /* Build + fill each struct temp from the velo struct's fields. */
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            if (sl->kind != VELO_EXTERN_STRUCT_PTR) {
                continue;
            }
            const velo_ast_node_t *ps = sl->sdecl;
            cx_push(cg, seq, cx_text(cg, "    "));
            cx_push(cg, seq, lower_native_struct_c_type(cg, fn->mod_id, ps));
            /* Zero-init: a velo struct may mirror only a SUBSET of the C
             * struct's members, so any C-only field is defined garbage on the
             * way in without this. */
            cx_push(cg, seq, cx_textf(cg, " velo__c%zu = {0};\n", p));
            for (size_t f = 0; f < ps->items.count; f++) {
                const velo_ast_node_t *fld = ps->items.items[f];
                /* The C-temp member is named RAW (it is the header's C member,
                 * whose spelling equals the velo field name by contract); the
                 * velo-side accessor goes through cx_ident (keyword-suffixed)
                 * to match how the velo struct member was emitted. */
                cx_push(cg, seq, cx_textf(cg, "    velo__c%zu.", p));
                cx_push(cg, seq, cx_text_n(cg, fld->text, fld->text_len));
                cx_push(cg, seq,
                        cx_textf(cg, " = (%s)velo__a%zu->",
                                 extern_c_of((velo_extern_ctype_t)
                                                 sl->layout->field_kinds[f]),
                                 p));
                cx_push(cg, seq, cx_ident(cg, fld->text, fld->text_len));
                cx_push(cg, seq, cx_text(cg, ";\n"));
            }
        }
        /* Each List[str] param becomes an arena-allocated NULL-terminated
         * char*[] (T-CAP b): elements are velo_cgstr* riding int64 slots
         * (the containers-carry-pointers model), bytes borrowed — the
         * inline call is synchronous, so the arena outlives it. Arena,
         * not malloc: the wrapper has no error channel for a free path,
         * and slice lifetime is exactly the call's. */
        for (size_t p = 0; p < fn->items.count; p++) {
            if (velo_lang_extern_plan_param(dp, p)->kind !=
                VELO_EXTERN_STR_ARRAY) {
                continue;
            }
            /* CHECKED. An arena that cannot hold the vector or one element's
             * copy skips the C call (velo__extbail): the call would run on
             * an argv shorter than its parallel arrays, or on an empty
             * argument, and its effects cannot be undone. velo_cgalloc has
             * latched the OOM, which ends the task at this statement. */
            cx_push(
                cg, seq,
                cx_textf(cg,
                         "    char **velo__arr%zu = velo_cgalloc("
                         "velo__arena,\n"
                         "        ((size_t)velo__a%zu->velo__len + 1) * "
                         "sizeof(char *));\n"
                         "    if (velo__arr%zu == NULL) {\n"
                         "        goto velo__extbail;\n"
                         "    }\n"
                         "    for (int64_t velo__k%zu = 0; velo__k%zu < "
                         "velo__a%zu->velo__len; velo__k%zu++) {\n"
                         "        velo_cgstr *velo__es%zu = "
                         "(velo_cgstr *)"
                         "(uintptr_t)velo__a%zu->velo__items[velo__k%zu];\n"
                         "        const char *velo__cs%zu = \"\";\n"
                         "        if (velo__es%zu != NULL) {\n"
                         "            velo__cs%zu = velo_cgstr_cstr_checked("
                         "velo__arena, velo__es%zu);\n"
                         "            if (velo__cs%zu == NULL) {\n"
                         "                goto velo__extbail;\n"
                         "            }\n"
                         "        }\n"
                         "        velo__arr%zu[velo__k%zu] = "
                         "(char *)velo__cs%zu;\n"
                         "    }\n"
                         "    velo__arr%zu[velo__a%zu->velo__len] = NULL;\n",
                         p, p, p, p, p, p, p, p, p, p, p, p, p, p, p, p, p, p,
                         p, p));
        }
        /* Each plain `str` param is terminated for the C reader here, CHECKED
         * like the arrays around it: a copy that ran out of arena skips the
         * call rather than handing the callee an empty string. */
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            if (sl->out || sl->kind != VELO_EXTERN_STR) {
                continue;
            }
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    const char *velo__s%zu = "
                             "velo_cgstr_cstr_checked(velo__arena, "
                             "velo__a%zu);\n"
                             "    if (velo__s%zu == NULL) {\n"
                             "        goto velo__extbail;\n"
                             "    }\n",
                             p, p, p));
        }
        /* Each List[u8] param becomes an arena-allocated `uint8_t[]` buffer
         * (T-CAP c, array_len=): elements are plain int64 slots (0..255,
         * the containers-carry-pointers model applies only to POINTER
         * element types), and every byte is COPIED — never borrowed, since
         * the value itself (not a pointee) is what crosses. The paired
         * auto-supplied LENGTH argument at the call site below reads
         * `velo__arrn%zu`. Arena, not malloc, for the same reason the
         * str-array temp is: slice lifetime is exactly the call's. An
         * allocation that fails skips the call (velo__extbail). */
        for (size_t p = 0; p < fn->items.count; p++) {
            if (velo_lang_extern_plan_param(dp, p)->kind !=
                VELO_EXTERN_U8_ARRAY) {
                continue;
            }
            cx_push(
                cg, seq,
                cx_textf(cg,
                         "    uint8_t *velo__arr%zu = velo_cgalloc("
                         "velo__arena,\n"
                         "        (size_t)velo__a%zu->velo__len > 0 ? "
                         "(size_t)velo__a%zu->velo__len : 1);\n"
                         "    if (velo__arr%zu == NULL) {\n"
                         "        goto velo__extbail;\n"
                         "    }\n"
                         "    int64_t velo__arrn%zu = velo__a%zu->velo__len;\n"
                         "    for (int64_t velo__k%zu = 0; velo__k%zu < "
                         "velo__a%zu->velo__len; velo__k%zu++) {\n"
                         "        velo__arr%zu[velo__k%zu] = (uint8_t)"
                         "velo__a%zu->velo__items[velo__k%zu];\n"
                         "    }\n",
                         p, p, p, p, p, p, p, p, p, p, p, p, p, p));
        }
        /* Each Array[U8] param becomes a BORROWED base pointer and a length.
         * Nothing is allocated: the callee
         * WRITES through this pointer, so a copy would be thrown away on
         * return -- the opposite of the `List[u8]` loop just above, which must
         * copy because a list's elements are boxed int64 slots. The mirror is
         * extern_ffi.c's VELO_EXTERN_U8_BUF marshal arm, and the two agree
         * byte for byte, including the refusal:
         *
         * A NON-CONTIGUOUS VIEW FAULTS: crossing as an empty buffer would be a
         * silent wrong answer ("0 bytes moved" is indistinguishable from a
         * peer that sent nothing). What crosses is
         * a bare pointer and a length, i.e. a promise that those bytes are
         * consecutive at that address, and a strided view cannot keep it. The
         * CODE is the one extern_ffi.c returns for the same argument, so the
         * two backends report the same class; the POSITION comes from the
         * statement's own velo_cgsite, threaded because node_has_fallible
         * answers true for a call with this parameter kind. `velo_cgfault_code`
         * is first-wins, so a latch already set is left alone, and the bail
         * returns the zero every faulted helper in this file returns (the
         * "faulted: the latch stops the caller" compound literal), reached
         * through ONE label so the four-way return type is spelled once.
         *
         * velo_tensor_ref_is_byte_block is the ONE predicate, shared with the
         * VM marshaller and both `str(Array[U8])` arms. `velo__off` is in
         * ELEMENTS and U8 is one byte wide, so the base is a plain addition.
         * `str()` does the OPPOSITE with the same predicate and copies through
         * the strides -- it is a read, so the correct value exists there.
         *
         * An UNCOUNTED `Array[T]` (ARRAY_PTR) takes the same arm
         * with three differences: the dtype is the declaration's (any
         * numeric one; the annotation the plan recorded), the predicate is
         * velo_tensor_ref_is_flat_block (the byte-block rule minus `U8`), and
         * the base scales `velo__off` by the element width. No length. */
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *bsl =
                velo_lang_extern_plan_param(dp, p);
            const bool counted = bsl->kind == VELO_EXTERN_U8_BUF;
            int bdt = VELO_DTYPE_U8;
            if (!counted &&
                (bsl->kind != VELO_EXTERN_ARRAY_PTR ||
                 !velo_lang_extern_array_ptr_type(bsl->ann, &bdt))) {
                continue;
            }
            const char *bdn = velo_dtype_name((velo_dtype_t)bdt);
            /* The VM's wording names the @extern SYMBOL (`ext.name`, the
             * `name=` kwarg, mandatory on a function extern) -- known
             * statically here, baked into the emitted literal
             * exactly as the struct-invariant fault above bakes its type
             * name. NOT `fn->text`: that is the velo-side task name, which
             * can (and in the pinning case does) differ from the real C
             * symbol. `ext.name` is quote-included like every string key
             * here (meta.h), so it is stripped the same way
             * `emit_extern_lit` strips it for an identifier. */
            uint32_t velo__symlen = ext.name_len >= 2 ? ext.name_len - 2 : 0;
            const char *velo__sym = ext.name_len >= 2 ? ext.name + 1 : ext.name;
            /* The wording is faultmsg.h's row, formatted HERE and baked
             * into the emitted literal (the row is `"`/`\`-free; the symbol
             * is a C identifier). */
            char velo__symz[VELO_LANG_EVAL_ERROR_MAX];
            (void)snprintf(velo__symz, sizeof velo__symz, "%.*s",
                           (int)velo__symlen, velo__sym);
            /* Room for the whole wording: the runtime latch truncates to
             * its own buffer, as the VM's errbuf does. */
            char velo__msg[2 * VELO_LANG_EVAL_ERROR_MAX];
            (void)snprintf(velo__msg, sizeof velo__msg,
                           VELO_LANG_FAULT_EXTERN_STRIDED_BUF_FMT, velo__symz,
                           bdn);
            if (!counted) {
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "    velo_tensor_ref_t velo__bufr%zu =\n"
                                 "        (velo__a%zu != NULL)\n"
                                 "            ? velo_cgarray_ref(velo__a%zu, "
                                 "VELO_DTYPE_%s)\n"
                                 "            : (velo_tensor_ref_t){0};\n"
                                 "    if (!velo_tensor_ref_is_flat_block("
                                 "&velo__bufr%zu)) {\n"
                                 "        velo_cgfault_code_msg(velo__err, "
                                 "VELO_ERROR_LANG_RUNTIME, \"%s\");\n"
                                 "        goto velo__extbail;\n"
                                 "    }\n"
                                 "    void *velo__buf%zu = "
                                 "velo__a%zu->velo__data + "
                                 "(size_t)velo__a%zu->velo__off * %zuu;\n",
                                 p, p, p, bdn, p, velo__msg, p, p, p,
                                 velo_dtype_size((velo_dtype_t)bdt)));
                continue;
            }
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    velo_tensor_ref_t velo__bufr%zu =\n"
                             "        (velo__a%zu != NULL)\n"
                             "            ? velo_cgarray_ref(velo__a%zu, "
                             "VELO_DTYPE_U8)\n"
                             "            : (velo_tensor_ref_t){0};\n"
                             "    if (!velo_tensor_ref_is_byte_block("
                             "&velo__bufr%zu)) {\n"
                             "        velo_cgfault_code_msg(velo__err, "
                             "VELO_ERROR_LANG_RUNTIME, \"%s\");\n"
                             "        goto velo__extbail;\n"
                             "    }\n"
                             "    unsigned char *velo__buf%zu = "
                             "velo__a%zu->velo__data + velo__a%zu->velo__off;\n"
                             "    int64_t velo__bufn%zu = "
                             "velo__a%zu->velo__count;\n",
                             p, p, p, p, velo__msg, p, p, p, p, p));
        }
        /* The real C call. A str return comes back as `const char *` (the C
         * type), distinct from the wrapper's velo-facing `velo_cgstr *`. */
        cx_push(cg, seq, cx_text(cg, "    "));
        if (ret_str) {
            /* `const void *`: see velo_cg_extern_str — the C symbol may
             * return any spelling of a string (`const unsigned char *` is
             * sqlite3's), and velo copies the bytes out either way. */
            cx_push(cg, seq, cx_text(cg, "const void *velo__r = "));
        } else if (ret_struct != NULL) {
            /* The C symbol returns the header struct BY VALUE. */
            cx_push(cg, seq,
                    lower_native_struct_c_type(cg, fn->mod_id, ret_struct));
            cx_push(cg, seq, cx_text(cg, " velo__r = "));
        } else if (has_ret && (!has_outs || extern_c_return_is_value(dp))) {
            /* The C RESULT temp, which with outs differs from
             * "does the wrapper return something": the wrapper
             * always does then, while a `-> None` callee still has no value to
             * catch. Keying this on has_ret alone emitted `void velo__r = …`.
             */
            bool dummy;
            cx_push(cg, seq, lower_extern_wrapper_ret_type(cg, dp, &dummy));
            cx_push(cg, seq, cx_text(cg, " velo__r = "));
        }
        cx_push(cg, seq, cx_delegate(cg, cx_emit_extern_lit, 0, fn));
        cx_push(cg, seq, cx_text(cg, "("));
        cg_xrec_begin(fn);
        uint32_t xc = 0; /* the C argument count (the recorder's) */
        for (size_t p = 0; p < fn->items.count; p++) {
            /* One declared parameter at a time: a counted buffer and an
             * Emit pair fan out to their TWO C arguments HERE (the recorder
             * notes both, so a plan missing either second slot disagrees
             * with this lowering). */
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            if (p > 0) {
                cx_push(cg, seq, cx_text(cg, ", "));
            }
            if (sl->out) {
                cg_xrec_slot(fn, xc++, VELO_EXTERN_HANDLE, p, sl->sdecl, true,
                             sl->out_kind);
                /* A 64-bit integer out goes through `(void *)`: LP64 C has
                 * TWO 64-bit spellings (`long` and `long long`), the row
                 * picks `int64_t`/`uint64_t`, and a header that typedefs
                 * the other one (CUDA's `CUdeviceptr` is `unsigned long
                 * long`) is a fatal -Wincompatible-pointer-types for the
                 * same 8 bytes. The width stays the row's: the temp is
                 * exactly that object. Every other out keeps its typed
                 * pointer, so a narrower mismatch is still a compile
                 * error. The trade-off: a WRONG 64-bit binding (`Out[i64]`
                 * against an `int32_t *`, or a Windows LLP64 `long *`) now
                 * compiles, and the callee writes 4 of the 8 zeroed bytes
                 * -- a negative value loses its sign -- on BOTH backends
                 * alike (the VM's libffi slot is 8 bytes too). */
                const bool wide_int = sl->out_kind == VELO_EXTERN_I64 ||
                                      sl->out_kind == VELO_EXTERN_U64;
                cx_push(
                    cg, seq,
                    cx_textf(cg,
                             wide_int ? "(void *)&velo__o%zu" : "&velo__o%zu",
                             p));
            } else if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                cg_xrec_slot(fn, xc++, VELO_EXTERN_STRUCT_PTR, p, sl->sdecl,
                             false, 0);
                cx_push(cg, seq, cx_textf(cg, "&velo__c%zu", p));
            } else if (sl->kind == VELO_EXTERN_STR) {
                cg_xrec_slot(fn, xc++, VELO_EXTERN_STR, p, NULL, false, 0);
                /* velo_cgstr -> a C string, terminated above. */
                cx_push(cg, seq, cx_textf(cg, "velo__s%zu", p));
            } else if (sl->kind == VELO_EXTERN_STR_ARRAY) {
                cg_xrec_slot(fn, xc++, VELO_EXTERN_STR_ARRAY, p, NULL, false,
                             0);
                /* (void *): C has no implicit qualification conversion
                 * at the second pointer level, so a bare char** into a
                 * `const char *const *` parameter (PQexecParams) is a
                 * fatal -Wincompatible-pointer-types — void* converts
                 * to any object pointer, the velo_cg_extern_str
                 * posture. */
                cx_push(cg, seq, cx_textf(cg, "(void *)velo__arr%zu", p));
            } else if (sl->kind == VELO_EXTERN_U8_BUF) {
                cg_xrec_slot(fn, xc++, VELO_EXTERN_U8_BUF, p, NULL, false, 0);
                cg_xrec_slot(fn, xc++, VELO_EXTERN_ARRAY_LEN, p, NULL, false,
                             0);
                /* The borrowed base and its AUTO-SUPPLIED length: one velo
                 * argument, two physical C arguments, the same fan-out the
                 * counted `List[u8]` arm below performs -- and the same
                 * `(size_t)` length spelling, so the two counted shapes
                 * cannot disagree about the width the callee sees. */
                cx_push(
                    cg, seq,
                    cx_textf(cg, "velo__buf%zu, (size_t)velo__bufn%zu", p, p));
            } else if (sl->kind == VELO_EXTERN_ARRAY_PTR) {
                /* the borrowed base alone -- one velo argument,
                 * one C argument; `void *` converts to the callee's object
                 * pointer type (`const float *`, `const void *`). */
                cg_xrec_slot(fn, xc++, VELO_EXTERN_ARRAY_PTR, p, NULL, false,
                             0);
                cx_push(cg, seq, cx_textf(cg, "velo__buf%zu", p));
            } else if (sl->kind == VELO_EXTERN_U8_ARRAY) {
                cg_xrec_slot(fn, xc++, VELO_EXTERN_U8_ARRAY, p, NULL, false, 0);
                cg_xrec_slot(fn, xc++, VELO_EXTERN_ARRAY_LEN, p, NULL, false,
                             0);
                /* The typed buffer (a plain `uint8_t *` -> `const
                 * guchar *`/`const uint8_t *` needs no cast — adding
                 * `const` at the top level is always an implicit
                 * conversion, unlike str-list's double-pointer case
                 * above) followed by its AUTO-SUPPLIED length (T-CAP c,
                 * array_len=): ONE velo argument fans out to the two
                 * physical C arguments the real symbol declares. */
                cx_push(
                    cg, seq,
                    cx_textf(cg, "velo__arr%zu, (size_t)velo__arrn%zu", p, p));
            } else if (sl->kind == VELO_EXTERN_EMIT_FN) {
                cg_xrec_slot(fn, xc++, VELO_EXTERN_EMIT_FN, p, NULL, false, 0);
                cg_xrec_slot(fn, xc++, VELO_EXTERN_EMIT_ENV, p, NULL, false, 0);
                /* The declared slot type (GObject types every signal
                 * handler GCallback; ISO C cannot spell "the type of
                 * parameter N" — the binding author can, GI 7b). The
                 * WRAPPER is the cast's one owner when it exists. */
                push_emit_cast(cg, seq, fn);
                cx_push(cg, seq, cx_textf(cg, "velo__a%zu_fn", p));
                cx_push(cg, seq, cx_textf(cg, ", velo__a%zu_env", p));
            } else {
                /* A scalar crosses with its row's explicit cast; a
                 * handle (NULL cast) passes as it is. */
                cx_node_t *cast = lower_extern_arg_cast(cg, sl->kind);
                if (cast != NULL) {
                    cx_push(cg, seq, cast);
                }
                cg_xrec_slot(fn, xc++, sl->kind, p, sl->sdecl, false, 0);
                cx_push(cg, seq, cx_textf(cg, "velo__a%zu", p));
            }
        }
        cx_push(cg, seq, cx_text(cg, ");\n"));
        {
            /* The return as this wrapper lowered it (the recorder's). */
            velo_extern_ctype_t xrk = ret_str ? VELO_EXTERN_STR
                                      : ret_struct != NULL
                                          ? VELO_EXTERN_STRUCT_VAL
                                          : dp->ret.kind;
            cg_xrec_ret(fn, (int)xrk,
                        ret_struct != NULL ? ret_struct : dp->ret.sdecl);
        }
        /* Copy each temp's fields back into the velo struct. */
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            if (sl->kind != VELO_EXTERN_STRUCT_PTR) {
                continue;
            }
            const velo_ast_node_t *ps = sl->sdecl;
            for (size_t f = 0; f < ps->items.count; f++) {
                const velo_ast_node_t *fld = ps->items.items[f];
                cx_push(cg, seq, cx_textf(cg, "    velo__a%zu->", p));
                cx_push(cg, seq, cx_ident(cg, fld->text, fld->text_len));
                cx_push(cg, seq, cx_textf(cg, " = velo__c%zu.", p));
                cx_push(cg, seq, cx_text_n(cg, fld->text, fld->text_len));
                cx_push(cg, seq, cx_text(cg, ";\n"));
            }
        }
        if (ret_str) {
            /* Copy the returned C string into the arena (velo owns the
             * copy) — and when the binding declares free= (T-CAP a), the
             * result is TRANSFER-FULL: release the C pointer right after
             * the copy, mirroring the VM's unmarshal (without it
             * PQescapeLiteral leaked per call past a green ladder — the
             * exact class the arc closes). The copy must land in a temp
             * FIRST: velo_cg_extern_str reads velo__r, so freeing before
             * the return expression evaluates would be a use-after-free
             * in the emitted C. The cast drops the wrapper's own const
             * view — the declared releaser (free/PQfreemem/g_free) takes
             * the pointer non-const by its own prototype, and declaring
             * free= IS the claim that the result is owned. */
            if (ext.free_fn != NULL) {
                /* NULL-GUARDED like the VM's arm — the two backends
                 * must not disagree about when the releaser runs
                 * (free= accepts ANY symbol; only the common libc-family
                 * ones tolerate NULL). */
                cx_push(cg, seq,
                        cx_text(cg, "    velo_cgstr *velo__copy = "
                                    "velo_cg_extern_str(velo__arena, "
                                    "velo__r);\n"
                                    "    if (velo__r != NULL) {\n"
                                    "        "));
                cx_push(cg, seq,
                        cx_delegate(cg, cx_emit_extern_free_lit, 0, fn));
                cx_push(cg, seq,
                        cx_text(cg, "((void *)(uintptr_t)velo__r);\n"
                                    "    }\n"));
            } else {
                cx_push(cg, seq,
                        cx_text(cg, "    velo_cgstr *velo__copy = "
                                    "velo_cg_extern_str(velo__arena, "
                                    "velo__r);\n"));
            }
        }
        if (ret_str && !has_outs) {
            cx_push(cg, seq, cx_text(cg, "    return velo__copy;\n"));
        } else if (ret_struct != NULL) {
            /* Rebuild the returned C struct as a velo struct (BY NAME, field by
             * field) through its arena constructor — the reverse of the
             * by-pointer pack. The C member is read RAW (its header spelling ==
             * the velo field name by contract). */
            cx_push(cg, seq, cx_text(cg, "    return "));
            cx_push(cg, seq,
                    cx_delegate2(cg, cx_emit_ctor_cname, fn->mod_id, ret_struct,
                                 NULL, NULL, 0, NULL));
            cx_push(cg, seq, cx_text(cg, "(velo__arena"));
            for (size_t f = 0; f < ret_struct->items.count; f++) {
                const velo_ast_node_t *fld = ret_struct->items.items[f];
                cx_push(cg, seq, cx_text(cg, ", velo__r."));
                cx_push(cg, seq, cx_text_n(cg, fld->text, fld->text_len));
            }
            cx_push(cg, seq, cx_text(cg, ");\n"));
        } else if (has_outs) {
            /* Assemble the DERIVED return: the C result at position 0 (when
             * there is one), then each out in DECLARATION order — the same
             * order the checker built the tuple in. A scalar out widens to
             * velo's int64_t/double here; a handle passes through. */
            const struct velo_lang_type *vrt = extern_velo_ret_type(fn);
            bool as_tuple = extern_out_value_count(fn) > 1;
            if (list_ret) {
                /* the UNIFORM derived return (`-> i32` with an
                 * `Out[i32]`), built as the slot list ctype_of_type gives
                 * that type -- the C result first, then each out in
                 * declaration order, the VM's order. */
                const cg_ctype_t ect = ctype_of_type(tsubst_resolve(vrt->elem));
                int64_t nvals = 0;
                cx_push(cg, seq,
                        cx_text(cg, "    return velo_cglist_i64_new("
                                    "velo__arena, (int64_t[]){"));
                if (extern_c_return_is_value(dp)) {
                    push_list_out_slot(cg, seq, ect, cx_text(cg, "velo__r"));
                    nvals++;
                }
                for (size_t p = 0; p < fn->items.count; p++) {
                    const velo_lang_extern_slot_t *sl =
                        velo_lang_extern_plan_param(dp, p);
                    if (!sl->out) {
                        continue;
                    }
                    if (nvals > 0) {
                        cx_push(cg, seq, cx_text(cg, ", "));
                    }
                    cx_node_t *ov = cx_seq(cg);
                    cx_push(cg, ov, cx_text(cg, "("));
                    cx_push(cg, ov, lower_out_velo_type(cg, sl));
                    cx_push(cg, ov, cx_textf(cg, ")velo__o%zu", p));
                    push_list_out_slot(cg, seq, ect, ov);
                    nvals++;
                }
                cx_push(cg, seq, cx_textf(cg, "}, %lld);\n", (long long)nvals));
            } else if (!as_tuple) {
                /* One value: return the single out directly. */
                for (size_t p = 0; p < fn->items.count; p++) {
                    if (velo_lang_extern_plan_param(dp, p)->out) {
                        cx_push(cg, seq,
                                cx_textf(cg, "    return velo__o%zu;\n", p));
                        break;
                    }
                }
            } else {
                bool c_returns = extern_c_return_is_value(dp);
                cx_push(cg, seq, cx_text(cg, "    "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_tup_cname, fn->mod_id, NULL,
                                     NULL, vrt, 0, NULL));
                cx_push(cg, seq, cx_text(cg, " velo__t;\n"));
                unsigned slot = 0;
                if (c_returns) {
                    cx_push(cg, seq,
                            cx_text(cg, ret_str ? "    velo__t.velo__p0 = "
                                                  "velo__copy;\n"
                                                : "    velo__t.velo__p0 = "
                                                  "velo__r;\n"));
                    slot = 1;
                }
                for (size_t p = 0; p < fn->items.count; p++) {
                    const velo_lang_extern_slot_t *sl =
                        velo_lang_extern_plan_param(dp, p);
                    if (!sl->out) {
                        continue;
                    }
                    cx_push(cg, seq,
                            cx_textf(cg, "    velo__t.velo__p%u = ", slot++));
                    cx_push(cg, seq, cx_text(cg, "("));
                    cx_push(cg, seq, lower_out_velo_type(cg, sl));
                    cx_push(cg, seq, cx_textf(cg, ")velo__o%zu;\n", p));
                }
                cx_push(cg, seq, cx_text(cg, "    return velo__t;\n"));
            }
        } else if (has_ret) {
            cx_push(cg, seq, cx_text(cg, "    return velo__r;\n"));
        }
        if (takes_err || has_str_array || has_u8_array ||
            extern_has_str_param(cg, fn)) {
            /* The landing pad of the contiguity and World refusals and of an
             * arena OOM while marshalling an argument. ONE label rather
             * than a `return` at each check, so the four-way return type is
             * spelled once -- through the same push_extern_wrapper_ret_type the
             * signature used, which is what keeps the zero's type from drifting
             * from the function's.
             *
             * `(T){0}` is the idiom every faulted helper in this file already
             * returns, and it is universal: a brace initializer is valid for a
             * scalar, a pointer and a struct alike. A `void` wrapper takes the
             * bare `return;` arm instead. The label sits AFTER the normal
             * return, so the normal path never falls into it. */
            cx_push(cg, seq, cx_text(cg, "velo__extbail:\n"));
            if (list_ret) {
                /* The OOM list, the faulted-list idiom (cgobj.h). */
                cx_push(cg, seq,
                        cx_text(cg, "    return &velo_cg_oom_list; /* faulted: "
                                    "the latch stops the caller */\n"));
            } else if (ret_str && !has_outs) {
                /* A caller reads the string before any latch check: the
                 * faulted-string idiom, never NULL. */
                cx_push(cg, seq,
                        cx_text(cg, "    return &velo_cg_oom_str; /* faulted: "
                                    "the latch stops the caller */\n"));
            } else if (ret_str && has_outs) {
                /* The derived tuple carries the C string at position 0. */
                bool bail_has_ret;
                cx_push(cg, seq, cx_text(cg, "    return ("));
                push_extern_wrapper_ret_type(cg, seq, fn, dp, &bail_has_ret);
                cx_push(cg, seq,
                        cx_text(cg, "){.velo__p0 = &velo_cg_oom_str}; /* "
                                    "faulted: the latch stops the caller "
                                    "*/\n"));
            } else if (has_ret) {
                cx_push(cg, seq, cx_text(cg, "    return ("));
                bool bail_has_ret;
                push_extern_wrapper_ret_type(cg, seq, fn, dp, &bail_has_ret);
                cx_push(cg, seq,
                        cx_text(cg, "){0}; /* faulted: the latch stops the "
                                    "caller */\n"));
            } else {
                cx_push(cg, seq,
                        cx_text(cg, "    return; /* faulted: the latch stops "
                                    "the caller */\n"));
            }
        }
        cx_push(cg, seq, cx_text(cg, "}\n\n"));
        cx_write(cg, seq);
    }
}

/* The NATIVE noreturn dispatch wrappers (scheduler-scale S7a): one arg
 * block + trampoline + velo_extnrt_ wrapper per runtime="noreturn"
 * declaration, called or not (an unused static is a non-fatal warning —
 * emit_extern_wrappers' own posture). The wrapper takes velo__err FIRST
 * (a dispatch can fail: pool empty is the no-inline-fallback error,
 * surfaced through the ordinary fault latch), then the user arguments in
 * the extern calling convention — the call site swaps the callee name
 * and prefixes the latch, nothing else. Scalars ride at velo width
 * (int64_t/double; the C prototype from header= converts at the
 * trampoline's call exactly as it does at a direct call site); a handle
 * keeps its C pointer type; a str argument is DEEP-COPIED into the
 * block (velo__extern_strdup, S7b-3) and kept forever — the mainloop
 * borrows it, the VM's owned_strs posture. A native (transparent)
 * @extern struct argument (S7b-3 residue) is embedded BY VALUE and
 * packed field-by-field from the caller's velo struct, mirroring the
 * sync wrapper's stack temp; the trampoline passes its ADDRESS to the
 * real C symbol. Never written back — fire-and-forget has no caller to
 * hand a mutation to. The arg block is
 * heap-owned by the job FOREVER — the deliberate noreturn leak posture
 * (extern_pool.h) — which is what makes the embedded struct copy safe to
 * leak right along with it. */
/* Will some EMITTED wrapper reference velo__extern_strdup? This mirrors
 * the two wrapper loops' admission EXACTLY — the same signature authority
 * AND the same latch per family (futures for complex, extern_rt for
 * noreturn) — so the helper is emitted iff a call site is (review SF2:
 * an authority-only version over-emitted when a str-param complex decl
 * existed under native_has_futures == false; harmless in practice —
 * unused-function is a DEMOTED class in tools/codegen_parity.cflags, by
 * measured design — but a mirror that cannot diverge beats a hygiene
 * argument). Under-emission is impossible either way: each family's
 * latch is implied by a runtime-extern declaration existing. */
static bool
runtime_extern_has_str_param(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *fn = cg->prog->items.items[i];
        velo_lang_meta_extern_t ext;
        if (fn->kind != VELO_AST_TASK_DECL || fn->b != NULL ||
            velo_lang_meta_extern(fn, &ext, NULL) != VELO_SUCCESS) {
            continue;
        }
        if ((cg->native_has_futures &&
             ext.runtime == VELO_LANG_EXTERN_RT_COMPLEX &&
             complex_extern_signature_ok(cg, fn->mod_id, fn)) ||
            (cg->native_has_extern_rt &&
             ext.runtime == VELO_LANG_EXTERN_RT_NORETURN &&
             noreturn_extern_signature_ok(cg, fn->mod_id, fn))) {
            const velo_lang_extern_decl_plan_t *dp = xplan_blocking(cg, fn);
            for (uint8_t c = 0; dp != NULL && c < dp->nslots; c++) {
                if (dp->slots[c].kind == VELO_EXTERN_STR) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* The ONE deep-copy spelling both runtime-extern wrapper families emit
 * calls to (S7b-3): a dispatched job must never borrow the caller's
 * arena-backed cgstr bytes — the caller may resume, fault at a deadline
 * and unwind, or be cancelled while the tier thread still reads them
 * (the VM's dispatcher deep-copies for the same reason). NULL cgstr ==
 * empty, mirroring the VM's marshal; an embedded NUL truncates the C
 * view, also mirroring it. Returns NULL on OOM. */
void
emit_extern_strdup_helper(cg_t *cg)
{
    if (!runtime_extern_has_str_param(cg)) {
        return; /* the predicate carries both families' latches */
    }
    cx_node_t *seq = cx_seq(cg);
    cx_push(
        cg, seq,
        cx_text(cg,
                "static char *\n"
                "velo__extern_strdup(const velo_cgstr *velo__s)\n"
                "{\n"
                "    const char *velo__b =\n"
                "        velo__s != NULL ? velo__s->velo__bytes : \"\";\n"
                "    size_t velo__n =\n"
                "        velo__s != NULL ? (size_t)velo__s->velo__len : 0;\n"
                "    const char *velo__z =\n"
                "        velo__n > 0 ? memchr(velo__b, 0, velo__n) : NULL;\n"
                "    if (velo__z != NULL) {\n"
                "        velo__n = (size_t)(velo__z - velo__b);\n"
                "    }\n"
                "    char *velo__c = malloc(velo__n + 1);\n"
                "    if (velo__c != NULL) {\n"
                "        if (velo__n > 0) {\n"
                "            memcpy(velo__c, velo__b, velo__n);\n"
                "        }\n"
                "        velo__c[velo__n] = '\\0';\n"
                "    }\n"
                "    return velo__c;\n"
                "}\n\n"));
    cx_write(cg, seq);
}

void
emit_extern_nrt_wrappers(cg_t *cg)
{
    if (!cg->native_has_extern_rt) {
        return;
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *fn = cg->prog->items.items[i];
        velo_lang_meta_extern_t ext;
        if (fn->kind != VELO_AST_TASK_DECL || fn->b != NULL ||
            velo_lang_meta_extern(fn, &ext, NULL) != VELO_SUCCESS ||
            ext.runtime != VELO_LANG_EXTERN_RT_NORETURN ||
            !noreturn_extern_signature_ok(cg, fn->mod_id, fn)) {
            /* Same skip discipline as the complex twin (the review
             * reproduced this S7a hole verbatim with an uncalled
             * str-param noreturn declaration). */
            continue;
        }
        /* THE RECORDED PLAN: each argument's shape and
         * struct come from it, never from the annotation or a name scan. */
        const velo_lang_extern_decl_plan_t *dp = xplan_blocking(cg, fn);
        cx_node_t *seq = cx_seq(cg);
        /* The arg block ({int velo__unused;} when empty — an empty
         * struct is not ISO C). */
        cx_push(cg, seq, cx_text(cg, "struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__nrta_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, " {\n"));
        if (fn->items.count == 0) {
            cx_push(cg, seq, cx_text(cg, "    int velo__unused;\n"));
        }
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            const velo_ast_node_t *ps = sl->sdecl;
            cx_push(cg, seq, cx_text(cg, "    "));
            if (sl->kind == VELO_EXTERN_STR) {
                /* The job's OWN deep copy (S7b-3), kept FOREVER — the
                 * mainloop borrows it for the process's lifetime, the
                 * same posture as the VM dispatcher's owned_strs. */
                cx_push(cg, seq, cx_text(cg, "char *"));
            } else if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                /* S7b-3 STRUCT (residue): a native (transparent) @extern
                 * struct is embedded BY VALUE — the whole block is
                 * calloc'd, so this member arrives zero-initialised with
                 * no separate {0} needed, unlike the sync wrapper's stack
                 * temp. Packed field-by-field below; never written back
                 * (fire-and-forget). */
                cx_push(cg, seq,
                        lower_native_struct_c_type(cg, fn->mod_id, ps));
            } else if (sl->kind == VELO_EXTERN_HANDLE) { /* opaque handle */
                cx_push(cg, seq, lower_extern_handle_cname(cg, ps));
            } else {
                cx_push(cg, seq, cx_text(cg, extern_velo_c_of(sl->kind)));
            }
            cx_push(cg, seq, cx_textf(cg, " velo__a%zu;\n", p));
        }
        cx_push(cg, seq, cx_text(cg, "};\n"));
        /* The trampoline the tier thread runs: unpack + the direct call
         * of the C symbol (the header= prototype converts each argument,
         * exactly as at an inline call site). */
        cx_push(cg, seq, cx_text(cg, "static void "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__nrtramp_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, "(void *velo__p)\n{\n"));
        cx_push(cg, seq, cx_text(cg, "    struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__nrta_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, " *velo__a = velo__p;\n"));
        if (fn->items.count == 0) {
            cx_push(cg, seq, cx_text(cg, "    (void)velo__a;\n"));
        }
        /* (void): a value-returning symbol mislabeled noreturn would
         * otherwise be a statement with no effect — -Wunused-value is a
         * -Wall class the parity cflags do NOT demote, and the inline
         * call site casts identically (review-measured exit 4 without
         * this). */
        cx_push(cg, seq, cx_text(cg, "    (void)"));
        cx_push(cg, seq, cx_delegate(cg, cx_emit_extern_lit, 0, fn));
        cx_push(cg, seq, cx_text(cg, "("));
        cg_xrec_begin(fn);
        for (size_t p = 0; p < fn->items.count; p++) {
            if (p > 0) {
                cx_push(cg, seq, cx_text(cg, ", "));
            }
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                cg_xrec_slot(fn, (uint32_t)p, VELO_EXTERN_STRUCT_PTR, p,
                             sl->sdecl, false, 0);
                /* The real C symbol takes the header struct BY POINTER —
                 * the address of the arg block's own embedded copy, never
                 * a pointer into the caller's velo struct (which this
                 * thread must never touch). */
                cx_push(cg, seq, cx_textf(cg, "&velo__a->velo__a%zu", p));
            } else {
                /* The row's explicit cast, as the sync wrapper. */
                cx_node_t *cast = lower_extern_arg_cast(cg, sl->kind);
                if (cast != NULL) {
                    cx_push(cg, seq, cast);
                }
                cg_xrec_slot(fn, (uint32_t)p, sl->kind, p, sl->sdecl, false, 0);
                cx_push(cg, seq, cx_textf(cg, "velo__a->velo__a%zu", p));
            }
        }
        cg_xrec_ret(fn, VELO_EXTERN_VOID, NULL);
        cx_push(cg, seq, cx_text(cg, ");\n}\n"));
        /* The dispatch wrapper the call site names. */
        cx_push(cg, seq, cx_text(cg, "static void "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo_extnrt_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, "(velo_error_code_t *velo__err"));
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            const velo_ast_node_t *ps = sl->sdecl;
            cx_push(cg, seq, cx_text(cg, ", "));
            if (sl->kind == VELO_EXTERN_STR) {
                cx_push(cg, seq, cx_text(cg, "velo_cgstr *"));
            } else if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                /* A pointer to the CALLER's velo struct — the same shape
                 * as the sync wrapper's own struct param (S7b-3 residue):
                 * packed field-by-field below, never retained past this
                 * function. */
                cx_push(cg, seq, cx_text(cg, "struct "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_struct_cname, fn->mod_id, ps,
                                     NULL, NULL, 0, NULL));
                cx_push(cg, seq, cx_text(cg, " *"));
            } else if (sl->kind == VELO_EXTERN_HANDLE) {
                cx_push(cg, seq, lower_extern_handle_cname(cg, ps));
                cx_push(cg, seq, cx_text(cg, " "));
            } else {
                cx_push(cg, seq,
                        cx_textf(cg, "%s ", extern_velo_c_of(sl->kind)));
            }
            cx_push(cg, seq, cx_textf(cg, "velo__p%zu", p));
        }
        cx_push(cg, seq, cx_text(cg, ")\n{\n"));
        if (extern_world_refusable(cg, fn)) {
            cx_push(cg, seq, extern_world_check(cg, fn, "return;"));
        }
        cx_push(cg, seq, cx_text(cg, "    struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__nrta_", NULL, 0, NULL));
        cx_push(cg, seq,
                cx_text(cg, " *velo__a = calloc(1, sizeof *velo__a);\n"
                            "    if (velo__a == NULL) {\n"
                            "        *velo__err = VELO_ERROR_OUT_OF_MEMORY;\n"
                            "        return;\n    }\n"));
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            /* Ordered like the member/wrapper-param/trampoline loops above
             * (str, then struct, then everything else) — one axis, one
             * order, so the four sites cannot silently drift apart. */
            if (sl->kind != VELO_EXTERN_STR) {
                const velo_ast_node_t *ps = sl->sdecl;
                if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                    /* Pack field-by-field into the arg block's OWN
                     * embedded member — the same shape as
                     * emit_extern_wrappers' stack temp, minus the {0}
                     * init (the whole block is calloc'd above). Never
                     * touches the caller's struct again after this: the
                     * tier thread that runs the raw call sees only this
                     * copy, and nothing reads it back (S7b-3 residue). */
                    for (size_t f = 0; f < ps->items.count; f++) {
                        const velo_ast_node_t *fld = ps->items.items[f];
                        cx_push(cg, seq,
                                cx_textf(cg, "    velo__a->velo__a%zu.", p));
                        cx_push(cg, seq,
                                cx_text_n(cg, fld->text, fld->text_len));
                        cx_push(cg, seq,
                                cx_textf(
                                    cg, " = (%s)velo__p%zu->",
                                    extern_c_of((velo_extern_ctype_t)
                                                    sl->layout->field_kinds[f]),
                                    p));
                        cx_push(cg, seq,
                                cx_ident(cg, fld->text, fld->text_len));
                        cx_push(cg, seq, cx_text(cg, ";\n"));
                    }
                    continue;
                }
                cx_push(cg, seq,
                        cx_textf(cg, "    velo__a->velo__a%zu = velo__p%zu;\n",
                                 p, p));
                continue;
            }
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    velo__a->velo__a%zu = "
                             "velo__extern_strdup(velo__p%zu);\n"
                             "    if (velo__a->velo__a%zu == NULL) {\n",
                             p, p, p));
            for (size_t q = 0; q < fn->items.count; q++) {
                /* q == p just tested NULL — freeing it would be dead
                 * code in the emitted C. */
                if (q != p && velo_lang_extern_plan_param(dp, q)->kind ==
                                  VELO_EXTERN_STR) {
                    cx_push(cg, seq,
                            cx_textf(cg, "        free(velo__a->velo__a%zu);\n",
                                     q));
                }
            }
            cx_push(cg, seq,
                    cx_text(cg,
                            "        free(velo__a);\n"
                            "        *velo__err = VELO_ERROR_OUT_OF_MEMORY;\n"
                            "        return;\n    }\n"));
        }
        cx_push(cg, seq,
                cx_text(cg, "    if (!velo_extern_pool_dispatch_"
                            "noreturn("));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__nrtramp_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, ", velo__a, \""));
        cx_push(cg, seq, cx_delegate(cg, cx_emit_extern_lit, 0, fn));
        cx_push(cg, seq, cx_text(cg, "\")) {\n"));
        for (size_t p = 0; p < fn->items.count; p++) {
            if (velo_lang_extern_plan_param(dp, p)->kind == VELO_EXTERN_STR) {
                cx_push(
                    cg, seq,
                    cx_textf(cg, "        free(velo__a->velo__a%zu);\n", p));
            }
        }
        cx_push(cg, seq,
                cx_text(cg,
                        "        free(velo__a);\n"
                        "        if (*velo__err == VELO_SUCCESS) {\n"
                        "            *velo__err = VELO_ERROR_LANG_RUNTIME;\n"
                        "            velo_cgmsg("));
        cx_push(cg, seq, extern_no_scheduler_msg(cg, fn, "noreturn"));
        cx_push(cg, seq,
                cx_text(cg, ");\n"
                            "        }\n"
                            "    }\n}\n\n"));
        cx_write(cg, seq);
    }
}

/* The runtime="complex" dispatch wrappers (S7b): ret-first arg block,
 * trampoline computing INTO it, and a velo_extcpx_ wrapper that mints
 * the future from the TASK's own pool (so the await machinery's recycle
 * works unchanged — the job's own reference is what keeps the recycle's
 * single-core precondition satisfied under a tier-thread producer, see
 * future_pool.h), packs, dispatches, and returns the future — or NULL
 * with *velo__err set, which the await park's pre-fault guard turns
 * into a clean bail without a park. Scalars, handles and — since
 * S7b-3 — str arguments (deep-copied into the block via
 * velo__extern_strdup, freed by the trampoline after the raw call; a
 * str RETURN stays declined, the tier thread cannot mint a pool
 * allocation); the raw 8-byte fulfil is read by velo_future_get into
 * the typed binding local (LP64; a 32-bit handle read would take the
 * low half — noted, untargeted). */
void
emit_extern_cpx_wrappers(cg_t *cg)
{
    /* native_has_futures, NOT the declare latch: the wrapper references
     * the future-pool machinery, whose includes ride that latch — a
     * DECLARE-only program emits no wrapper (nothing could call it) and
     * stays compilable. */
    if (!cg->native_has_futures) {
        return;
    }
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *fn = cg->prog->items.items[i];
        velo_lang_meta_extern_t ext;
        if (fn->kind != VELO_AST_TASK_DECL || fn->b != NULL ||
            velo_lang_meta_extern(fn, &ext, NULL) != VELO_SUCCESS ||
            ext.runtime != VELO_LANG_EXTERN_RT_COMPLEX ||
            !complex_extern_signature_ok(cg, fn->mod_id, fn)) {
            /* The signature authority gates the WRAPPER too (review
             * Blocker: an uncalled `-> None` declaration emitted
             * `(int64_t)<void call>` behind a green --emit-c). Skipping
             * is safe: the call gate reads the same predicate, so
             * nothing can call what is skipped. */
            continue;
        }
        /* Slice B: a native (transparent) struct RESULT rides its own
         * union member, embedded by value. The GATE's bound
         * (extern_native_struct_c_size) is a MODEL over the declared
         * fields, not the real C type's own sizeof — DEC-CX-4 legitimately
         * allows a transparent struct to declare only a leading PREFIX of
         * the real C record (the same rule the noreturn/sync struct-ARG
         * admissions already lean on), so the modelled size can be smaller
         * than sizeof(the real header type) this union member actually
         * embeds. The `_Static_assert` emitted right after this struct
         * (below) is the backstop that catches that gap — it is the only
         * place the REAL size is knowable, since only a C compiler reads
         * the header. Computed once and reused by both the union decl and
         * the trampoline's result store, so the two cannot drift on what
         * "the return is a native struct" means. */
        const velo_lang_extern_decl_plan_t *dp = xplan_blocking(cg, fn);
        const velo_ast_node_t *ret_struct = dp->ret.sdecl;
        bool ret_is_native_struct = dp->ret.kind == VELO_EXTERN_STRUCT_VAL;
        cx_node_t *seq = cx_seq(cg);
        /* The arg block, RET FIRST (the job fulfils with the union's own
         * sizeof, computed by the emitted C — see the dispatch call). */
        cx_push(cg, seq, cx_text(cg, "struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__cpxa_", NULL, 0, NULL));
        cx_push(cg, seq,
                cx_text(cg, " {\n    union {\n        int64_t velo__i;\n"
                            "        double velo__f;\n"
                            "        void *velo__p;\n"));
        if (ret_is_native_struct) {
            cx_push(cg, seq, cx_text(cg, "        "));
            cx_push(cg, seq,
                    lower_native_struct_c_type(cg, fn->mod_id, ret_struct));
            cx_push(cg, seq, cx_text(cg, " velo__s;\n"));
        }
        cx_push(cg, seq, cx_text(cg, "    } velo__ret;\n"));
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            const velo_ast_node_t *ps = sl->sdecl;
            cx_push(cg, seq, cx_text(cg, "    "));
            if (sl->kind == VELO_EXTERN_STR) {
                /* The job's OWN deep copy (S7b-3): never the caller's
                 * arena-backed bytes — the caller may unwind (deadline
                 * abandon, cancel) while the tier thread reads them. */
                cx_push(cg, seq, cx_text(cg, "char *"));
            } else if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                /* scheduler-scale Slice A: a native (transparent) @extern
                 * struct ARG is embedded BY VALUE — the whole block is
                 * calloc'd below, so this member arrives zero-initialised
                 * with no separate {0} needed. Packed field-by-field
                 * below; never written back to the caller (input-only,
                 * DEC-CX-3 — see complex_extern_signature_ok's doc). */
                cx_push(cg, seq,
                        lower_native_struct_c_type(cg, fn->mod_id, ps));
            } else if (sl->kind == VELO_EXTERN_HANDLE) { /* opaque handle */
                cx_push(cg, seq, lower_extern_handle_cname(cg, ps));
            } else {
                cx_push(cg, seq, cx_text(cg, extern_velo_c_of(sl->kind)));
            }
            cx_push(cg, seq, cx_textf(cg, " velo__a%zu;\n", p));
        }
        cx_push(cg, seq, cx_text(cg, "};\n"));
        if (ret_is_native_struct) {
            /* THE REAL backstop for DEC-CX-5 (review Blocker): the GATE's
             * bound (extern_native_struct_c_size) models only the DECLARED
             * fields, and DEC-CX-4 legitimately allows those to be a
             * leading PREFIX of the real C record — so the modelled size
             * can pass while the real header type (what velo__ret.velo__s
             * actually embeds) is bigger than the future's payload cell.
             * Only a C compiler reading the real header knows that size,
             * so this is the ONE place the check can be made exact. A
             * build that trips it needs a smaller declared prefix or is
             * naming a genuinely oversize real struct — there is no
             * runtime recovery for a type this large (see
             * velo_extern_pool_dispatch_complex's own defensive check in
             * extern_pool.c for the belt to this assert's suspenders). */
            cx_push(cg, seq, cx_text(cg, "_Static_assert(sizeof("));
            cx_push(cg, seq,
                    lower_native_struct_c_type(cg, fn->mod_id, ret_struct));
            cx_push(cg, seq, cx_text(cg, ") <= VELO_CONFIG_PAYLOAD_MAX, \""));
            cx_push(cg, seq, cx_delegate(cg, cx_emit_extern_lit, 0, fn));
            cx_push(cg, seq,
                    cx_text(cg, " returns a native struct larger than the "
                                "future's payload cell "
                                "(VELO_CONFIG_PAYLOAD_MAX)\");\n"));
        }
        /* The trampoline the tier thread runs. */
        cx_push(cg, seq, cx_text(cg, "static void "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__cpxtramp_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, "(void *velo__p)\n{\n"));
        cx_push(cg, seq, cx_text(cg, "    struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__cpxa_", NULL, 0, NULL));
        /* The (void) is UNCONDITIONAL (a zero-arg VOID trampoline reads
         * nothing) where the noreturn twin gates its identical cast on
         * items.count — the safer non-drifting direction, noted so the
         * twins reading differently is a choice, not an accident. */
        cx_push(cg, seq,
                cx_text(cg, " *velo__a = velo__p;\n    (void)velo__a;\n    "));
        {
            velo_extern_ctype_t rk = dp->ret.kind;
            /* A bool return stores RAW (the int64 cast of e.g. glibc's
             * 1024) — deliberately NOT normalized here: the await side's
             * width-agnostic read (emit_await_get_bool) is the ONE
             * normalization point, which keeps that read load-bearing
             * and its pin (extern_complex_bool.velo) able to fail
             * (review: a trampoline-side normalize made the two
             * redundant belts, and the pin could not fail either alone).
             */
            if (rk == VELO_EXTERN_VOID) {
                /* GIR1: a None return stores NOTHING — the await side
                 * discards. An assignment prefix here was the recorded
                 * `(int64_t)<void call>` uncompilable-C Blocker. */
                ;
            } else if (rk == VELO_EXTERN_STRUCT_VAL) {
                /* Slice B: the real C symbol returns the struct BY VALUE —
                 * stored straight into the union's struct member, never a
                 * pointer cast (unlike the handle arm below). */
                cx_push(cg, seq, cx_text(cg, "velo__a->velo__ret.velo__s = "));
            } else if (rk == VELO_EXTERN_HANDLE) { /* handle return */
                cx_push(cg, seq, cx_text(cg, "velo__a->velo__ret.velo__p = "));
            } else if (velo_lang_extern_ctype_is_float(rk)) {
                cx_push(cg, seq,
                        cx_text(cg, "velo__a->velo__ret.velo__f = (double)"));
            } else {
                cx_push(cg, seq,
                        cx_text(cg, "velo__a->velo__ret.velo__i = (int64_t)"));
            }
        }
        cx_push(cg, seq, cx_delegate(cg, cx_emit_extern_lit, 0, fn));
        cx_push(cg, seq, cx_text(cg, "("));
        cg_xrec_begin(fn);
        for (size_t p = 0; p < fn->items.count; p++) {
            if (p > 0) {
                cx_push(cg, seq, cx_text(cg, ", "));
            }
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                cg_xrec_slot(fn, (uint32_t)p, VELO_EXTERN_STRUCT_PTR, p,
                             sl->sdecl, false, 0);
                /* The real C symbol takes the header struct BY POINTER —
                 * the address of the arg block's own embedded copy, never
                 * a pointer into the caller's velo struct (which this
                 * thread must never touch). */
                cx_push(cg, seq, cx_textf(cg, "&velo__a->velo__a%zu", p));
            } else {
                /* The row's explicit cast, as the sync wrapper. */
                cx_node_t *cast = lower_extern_arg_cast(cg, sl->kind);
                if (cast != NULL) {
                    cx_push(cg, seq, cast);
                }
                cg_xrec_slot(fn, (uint32_t)p, sl->kind, p, sl->sdecl, false, 0);
                cx_push(cg, seq, cx_textf(cg, "velo__a->velo__a%zu", p));
            }
        }
        cg_xrec_ret(fn, dp->ret.kind, ret_struct);
        cx_push(cg, seq, cx_text(cg, ");\n"));
        /* The str copies are inputs only (a str RETURN stays declined),
         * done with once the call returns — freed HERE, on the tier
         * thread, before the fulfil publishes the block's ret bytes.
         * The noreturn twin keeps its copies forever (the mainloop
         * borrows them), mirroring the VM's posture on both counts. */
        for (size_t p = 0; p < fn->items.count; p++) {
            if (velo_lang_extern_plan_param(dp, p)->kind == VELO_EXTERN_STR) {
                cx_push(cg, seq,
                        cx_textf(cg, "    free(velo__a->velo__a%zu);\n", p));
            }
        }
        cx_push(cg, seq, cx_text(cg, "}\n"));
        /* The dispatch wrapper the emission arm names. */
        cx_push(cg, seq, cx_text(cg, "static velo_future_t *"));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo_extcpx_", NULL, 0, NULL));
        cx_push(cg, seq,
                cx_text(cg, "(velo_error_code_t *velo__err, "
                            "velo_lang_future_pool_t *velo__fp"));
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            const velo_ast_node_t *ps = sl->sdecl;
            cx_push(cg, seq, cx_text(cg, ", "));
            if (sl->kind == VELO_EXTERN_STR) {
                cx_push(cg, seq, cx_text(cg, "velo_cgstr *"));
            } else if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                /* A pointer to the CALLER's velo struct — the same shape
                 * as the sync wrapper's own struct param and the noreturn
                 * dispatch wrapper's (scheduler-scale Slice A): packed
                 * field-by-field below, never retained past this
                 * function. */
                cx_push(cg, seq, cx_text(cg, "struct "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_struct_cname, fn->mod_id, ps,
                                     NULL, NULL, 0, NULL));
                cx_push(cg, seq, cx_text(cg, " *"));
            } else if (sl->kind == VELO_EXTERN_HANDLE) {
                cx_push(cg, seq, lower_extern_handle_cname(cg, ps));
                cx_push(cg, seq, cx_text(cg, " "));
            } else {
                cx_push(cg, seq,
                        cx_textf(cg, "%s ", extern_velo_c_of(sl->kind)));
            }
            cx_push(cg, seq, cx_textf(cg, "velo__p%zu", p));
        }
        cx_push(cg, seq, cx_text(cg, ")\n{\n"));
        if (extern_world_refusable(cg, fn)) {
            cx_push(cg, seq, extern_world_check(cg, fn, "return NULL;"));
        }
        cx_push(cg, seq,
                cx_text(cg, "    velo_future_t *velo__f = "
                            "velo_lang_future_new(velo__fp);\n"
                            "    if (velo__f == NULL) {\n"
                            "        *velo__err = VELO_ERROR_OUT_OF_MEMORY;\n"
                            "        return NULL;\n    }\n"
                            "    struct "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__cpxa_", NULL, 0, NULL));
        cx_push(cg, seq,
                cx_text(cg, " *velo__a = calloc(1, sizeof *velo__a);\n"
                            "    if (velo__a == NULL) {\n"
                            "        velo_lang_future_recycle(velo__fp, "
                            "velo__f);\n"
                            "        *velo__err = VELO_ERROR_OUT_OF_MEMORY;\n"
                            "        return NULL;\n    }\n"));
        for (size_t p = 0; p < fn->items.count; p++) {
            const velo_lang_extern_slot_t *sl =
                velo_lang_extern_plan_param(dp, p);
            if (sl->kind != VELO_EXTERN_STR) {
                const velo_ast_node_t *ps = sl->sdecl;
                if (sl->kind == VELO_EXTERN_STRUCT_PTR) {
                    /* scheduler-scale Slice A: pack field-by-field into
                     * the arg block's OWN embedded member, mirroring the
                     * noreturn dispatch wrapper's identical loop (kept in
                     * str/struct/everything-else order across all four
                     * sites so they cannot silently drift). Never touches
                     * the caller's struct again after this: the tier
                     * thread that runs the raw call sees only this copy,
                     * and per DEC-CX-3 nothing reads it back into the
                     * caller — the VM's own post-await unmarshal is what
                     * this slice suppresses to match. */
                    for (size_t f = 0; f < ps->items.count; f++) {
                        const velo_ast_node_t *fld = ps->items.items[f];
                        cx_push(cg, seq,
                                cx_textf(cg, "    velo__a->velo__a%zu.", p));
                        cx_push(cg, seq,
                                cx_text_n(cg, fld->text, fld->text_len));
                        cx_push(cg, seq,
                                cx_textf(
                                    cg, " = (%s)velo__p%zu->",
                                    extern_c_of((velo_extern_ctype_t)
                                                    sl->layout->field_kinds[f]),
                                    p));
                        cx_push(cg, seq,
                                cx_ident(cg, fld->text, fld->text_len));
                        cx_push(cg, seq, cx_text(cg, ";\n"));
                    }
                    continue;
                }
                cx_push(cg, seq,
                        cx_textf(cg, "    velo__a->velo__a%zu = velo__p%zu;\n",
                                 p, p));
                continue;
            }
            cx_push(cg, seq,
                    cx_textf(cg,
                             "    velo__a->velo__a%zu = "
                             "velo__extern_strdup(velo__p%zu);\n"
                             "    if (velo__a->velo__a%zu == NULL) {\n",
                             p, p, p));
            for (size_t q = 0; q < fn->items.count; q++) {
                /* q == p just tested NULL — freeing it would be dead
                 * code in the emitted C. */
                if (q != p && velo_lang_extern_plan_param(dp, q)->kind ==
                                  VELO_EXTERN_STR) {
                    cx_push(cg, seq,
                            cx_textf(cg, "        free(velo__a->velo__a%zu);\n",
                                     q));
                }
            }
            cx_push(cg, seq,
                    cx_text(cg,
                            "        free(velo__a);\n"
                            "        velo_lang_future_recycle(velo__fp, "
                            "velo__f);\n"
                            "        *velo__err = VELO_ERROR_OUT_OF_MEMORY;\n"
                            "        return NULL;\n    }\n"));
        }
        cx_push(cg, seq,
                cx_text(cg, "    if (!velo_extern_pool_dispatch_complex("));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, fn->mod_id, fn,
                             "velo__cpxtramp_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, ", velo__a, velo__f, \""));
        cx_push(cg, seq, cx_delegate(cg, cx_emit_extern_lit, 0, fn));
        /* sizeof(velo__ret) — the REAL C compiler's answer, not a codegen
         * estimate — is what the job fulfils with (scheduler-scale Slice
         * B): 8 bytes for every scalar/handle return exactly as before
         * (the union's smallest members keep it at 8), or the native
         * struct member's size when ret_is_native_struct, always within
         * the gate's 128-byte bound. */
        cx_push(cg, seq, cx_text(cg, "\", sizeof velo__a->velo__ret)) {\n"));
        for (size_t p = 0; p < fn->items.count; p++) {
            if (velo_lang_extern_plan_param(dp, p)->kind == VELO_EXTERN_STR) {
                cx_push(
                    cg, seq,
                    cx_textf(cg, "        free(velo__a->velo__a%zu);\n", p));
            }
        }
        cx_push(cg, seq,
                cx_text(cg,
                        "        free(velo__a);\n"
                        "        velo_lang_future_recycle(velo__fp, "
                        "velo__f);\n"
                        "        if (*velo__err == VELO_SUCCESS) {\n"
                        "            *velo__err = VELO_ERROR_LANG_RUNTIME;\n"
                        "            velo_cgmsg("));
        cx_push(cg, seq, extern_no_scheduler_msg(cg, fn, "complex"));
        cx_push(cg, seq,
                cx_text(cg, ");\n"
                            "        }\n"
                            "        return NULL;\n    }\n"
                            "    return velo__f;\n}\n\n"));
        cx_write(cg, seq);
    }
}

/* Is native struct @p s passed BY POINTER to some extern function -- a
 * STRUCT_PTR slot of the recorded plan naming it (the checker's resolution,
 * never a name match)? Only then does the wrapper name its C type, so only
 * then does its header matter. */
static bool
struct_is_extern_param(const cg_t *cg, const velo_ast_node_t *s)
{
    for (size_t i = 0; cg->extplan != NULL && i < cg->extplan->n_decls; i++) {
        const velo_lang_extern_decl_plan_t *dp = &cg->extplan->decls[i];
        for (uint8_t c = 0; c < dp->nslots; c++) {
            if (dp->slots[c].kind == VELO_EXTERN_STRUCT_PTR &&
                dp->slots[c].sdecl == s) {
                return true;
            }
        }
    }
    return false;
}

/* Does declaration @p d contribute a `#include` header, and if so fill @p out?
 * A header comes from an extern TASK (its prototype), an opaque handle STRUCT
 * (its C type), OR a native (transparent) struct that is PASSED to an extern fn
 * (the wrapper names its C type). A native struct used only velo-side does NOT
 * (its header may not even exist), and neither does a COROUTINE extern — it
 * binds a registered module (module=), not a C header. */
static bool
extern_decl_header(const cg_t *cg, const velo_ast_node_t *d,
                   velo_lang_meta_extern_t *out)
{
    if (velo_lang_meta_extern(d, out, NULL) != VELO_SUCCESS) {
        return false;
    }
    if (out->coroutine) {
        return false; /* a module task has no C header to include */
    }
    if (decl_is_extern(d)) {
        return true;
    }
    return d->kind == VELO_AST_STRUCT_DECL && !d->flag &&
           struct_is_extern_param(cg, d);
}

/* True the FIRST time the angle-bracket system header @p header (length
 * @p header_len, spelled WITH its `<`/`>`, e.g. "<stdlib.h>") is asked
 * for on this cg_t — and records it; false (already emitted) every
 * subsequent time. Registered rather than merely checked: the CALLER emits
 * the `#include` only when this returns false, so the registry and the
 * actual output can never drift apart. @p at positions the overflow
 * diagnostic below — the offending `@extern` declaration when the caller
 * has one, else the whole-program node (the fixed-push call sites have no
 * single declaration to name, and in practice can never overflow the
 * 64-slot cap by themselves — the 8-header closed set is nowhere close).
 *
 * THE ONE SHARED REGISTRY between
 * emit_native_program's own fixed `#include <...>` pushes (stdbool.h,
 * stdint.h, math.h, ctype.h, errno.h, stdio.h, stdlib.h, string.h — a
 * closed set of 8) and emit_extern_includes' `@extern[header="<...>"]`
 * rows below, the two independent passes that can otherwise both reach
 * for the SAME standard header: a program with (say) `native_has_strings`
 * AND its own `@extern[header="<string.h>"]` row would get the line
 * twice without this registry. Every
 * call site borrows its `header` pointer (a string literal at the
 * fixed-push call sites, an AST lexeme slice at the extern-row one)
 * rather than copying it, which is safe because both outlive this cg_t
 * (the program source and this TU's static storage).
 *
 * THE CAP IS LOUD, NOT SILENT, and
 * it is NOT an `assert`-guarded "cannot happen" canary (valid input
 * can reach it, so an `assert` would be wrong) — VELO_CG_MAX_SYS_HEADERS is
 * a REAL resource limit a GI-binding-style program's FFI surface can
 * legitimately reach). The posture matches this file's other
 * user-input-shaped ceilings (VELO_CG_MAX_INSTS, VELO_CG_MAX_PROTO_IMPLS):
 * a bounds check with a REAL diagnostic, no `assert` — an `assert` here
 * would abort a DEBUG build on a legitimate large program, which is
 * exactly the crash CLAUDE.md's "no `.velo` program reaches it" caveat
 * describes for the caps that DO pair one; this one is written the other
 * way round on purpose, because a `.velo` program (this file's own
 * `sys_headers_overflow_declines` test case) reaches it directly. See
 * VELO_CG_MAX_SYS_HEADERS' own doc comment for the capacity reasoning.
 * Past the cap this returns true (as if already seen) so the caller skips
 * emitting yet another copy of a header this registry cannot
 * track — a bounded refusal, never an unbounded duplicate, and
 * cg->failed is already set by then so no more of this program's C will
 * reach @p out regardless. */
bool
cg_sys_header_seen(cg_t *cg, const velo_ast_node_t *at, const char *header,
                   size_t header_len)
{
    for (size_t i = 0; i < cg->n_sys_headers_seen; i++) {
        if (cg->sys_headers_seen_len[i] == header_len &&
            memcmp(cg->sys_headers_seen[i], header, header_len) == 0) {
            return true;
        }
    }
    if (cg->n_sys_headers_seen >= VELO_CG_MAX_SYS_HEADERS) {
        cg_fail(cg, at, VELO_CG_UNSUPPORTED,
                "too many distinct system headers (max 64)");
        return true;
    }
    cg->sys_headers_seen[cg->n_sys_headers_seen] = header;
    cg->sys_headers_seen_len[cg->n_sys_headers_seen] = header_len;
    cg->n_sys_headers_seen++;
    return false;
}

/* Emit a `#include` for each DISTINCT header the program's extern surface names
 * (the header slice is quote-included, so it is written verbatim: `#include
 * "h.h"`). A native struct passed by pointer contributes its OWN header too —
 * normally the SAME header as the consuming fn (deduped to one include), but a
 * DIVERGENT struct header (struct in one header, fn in another) is emitted too,
 * so the wrapper's full struct definition is available even when the fn's
 * header only forward-declares the type — rather than leaving a downstream `cc`
 * error.
 *
 * Emission order is NOT load-bearing: it is simply DECLARATION
 * order — the order `@extern` rows appear in the program, first occurrence
 * wins the dedup below — with no sort pass over it (nothing downstream
 * reads this list expecting sorted order). So an `@extern` header must be
 * self-contained (pull its own dependencies) and include-guarded —
 * standard C, and this codebase's IWYU norm; the header order in the source is
 * not something the backend can (or does) preserve. O(n^2) dedup — a handful of
 * extern decls at most. */
void
emit_extern_includes(cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        velo_lang_meta_extern_t ext;
        if (!extern_decl_header(cg, cg->prog->items.items[i], &ext)) {
            continue;
        }
        bool seen = false;
        for (size_t k = 0; k < i && !seen; k++) {
            velo_lang_meta_extern_t pe;
            if (extern_decl_header(cg, cg->prog->items.items[k], &pe) &&
                pe.header_len == ext.header_len &&
                memcmp(pe.header, ext.header, ext.header_len) == 0) {
                seen = true;
            }
        }
        if (!seen) {
            /* The lexeme still carries its source quotes. A header written as
             * `header="<math.h>"` asks for an ANGLE include — emit the inner
             * `<...>` without the quotes, so the system header wins over a
             * same-named file beside the generated C (a quoted include could
             * never say that). Anything else keeps the quoted spelling. The
             * meta layer has already held the lexeme to one path, whole
             * `<...>` or no bracket at all (meta.c's extern_header_ok), so
             * the line written here is exactly one `#include`. */
            bool angle = ext.header_len >= 4 && ext.header[1] == '<' &&
                         ext.header[ext.header_len - 2] == '>';
            /* CROSS-BOUNDARY DEDUP (angle and quoted headers alike):
             * emit_native_program's
             * own fixed pushes (already written into `pre`/`pre2`, before or
             * after this function runs) can have emitted this EXACT header
             * for an unrelated built-in feature — an `@extern[header="
             * <string.h>"]` row beside `native_has_strings` is
             * the angle case, and `datetime.velo`'s
             * `header="velo/timer.h"` beside `native_has_async`'s own fixed
             * push (emit_sys_include_quoted, codegen_program.c) is a QUOTED
             * one: a quoted header can name one of the fixed pushes too
             * (`http.velo` imports `datetime`). The slice below
             * (ext.header + 1 / ext.header_len - 2) already computes the right
             * registry key either way — `<math.h>` keeps its own brackets
             * (matching a fixed angle push's own registered spelling), a quoted
             * header strips to bare `velo/timer.h` (matching
             * emit_sys_include_quoted's own bare registration) — so no `angle
             * &&` guard is needed; marking it here — even on the branch that
             * skips emitting — is what lets a LATER fixed push (pre2's, built
             * after this function returns) see it too. */
            if (cg_sys_header_seen(cg, cg->prog->items.items[i], ext.header + 1,
                                   ext.header_len - 2)) {
                continue;
            }
            cx_node_t *seq = cx_seq(cg);
            cx_push(cg, seq, cx_text(cg, "#include "));
            if (angle) {
                cx_push(cg, seq,
                        cx_text_n(cg, ext.header + 1, ext.header_len - 2));
            } else {
                cx_push(cg, seq, cx_text_n(cg, ext.header, ext.header_len));
            }
            cx_push(cg, seq, cx_text(cg, "\n"));
            cx_write(cg, seq);
        }
    }
}

/* Does native struct @p s cross a C call? Every NON-coroutine `@extern` of
 * the recorded plan is scanned (sync, runtime="noreturn" and
 * runtime="complex" all pack it by member name); *by_value is set when one
 * RETURNS it by value. */
static bool
extern_struct_crosses(const cg_t *cg, const velo_ast_node_t *s, bool *by_value)
{
    bool crosses = false;
    *by_value = false;
    for (size_t i = 0; cg->extplan != NULL && i < cg->extplan->n_decls; i++) {
        const velo_lang_extern_decl_plan_t *dp = &cg->extplan->decls[i];
        if (dp->coroutine) {
            continue;
        }
        if (dp->ret.kind == VELO_EXTERN_STRUCT_VAL && dp->ret.sdecl == s) {
            crosses = true;
            *by_value = true;
        }
        for (uint8_t c = 0; c < dp->nslots && !crosses; c++) {
            crosses = dp->slots[c].kind == VELO_EXTERN_STRUCT_PTR &&
                      dp->slots[c].sdecl == s;
        }
    }
    return crosses;
}

/* The C pointee type a handle VIEW's `name=` points at: the quoted spelling
 * minus the quotes and the final `*` (`"struct lconv *"` -> `struct lconv`).
 * Stored through @p text / @p len; false when nothing is left (not a
 * pointer spelling -- the handle pin rejects that elsewhere). */
static bool
view_pointee_spelling(const velo_lang_meta_extern_t *ext, const char **text,
                      uint32_t *len)
{
    if (ext->name_len < 4) {
        return false;
    }
    const char *p = ext->name + 1;
    uint32_t n = ext->name_len - 2;
    while (n > 0 && p[n - 1] == ' ') {
        n--;
    }
    if (n == 0 || p[n - 1] != '*') {
        return false;
    }
    n--;
    while (n > 0 && p[n - 1] == ' ') {
        n--;
    }
    *text = p;
    *len = n;
    return n > 0;
}

/* The layout asserts of a handle VIEW (the view twin of the
 * transparent-struct asserts above, same three per field). A view's fields
 * must be the C pointee's leading members in order at their exact widths:
 * the VM reads them through the modelled offsets (velo_lang_extern_view_model,
 * natural alignment) while the C backend names the real member, so a mismatch
 * is a silent VM/native divergence the member access alone never shows. Per
 * field:
 *   _Static_assert(offsetof(<pointee>, m) == <modelled offset>, ...)
 *   _Static_assert(sizeof(((<handle>)0)->m) == <row size>, ...)
 *   _Static_assert(_Generic(((<handle>)0)->m, ...) == <class>, ...)
 * where the class is float / integer for a numeric row and "a char or void
 * pointer" for a `str` field (a str is a pointer-sized slot; the C member
 * must be a pointer the string copy can read). */
static void
emit_extern_view_asserts(cg_t *cg, const velo_ast_node_t *s,
                         const velo_lang_meta_extern_t *ext)
{
    const char *pt = NULL;
    uint32_t ptlen = 0;
    if (!view_pointee_spelling(ext, &pt, &ptlen)) {
        return;
    }
    cx_node_t *seq = cx_seq(cg);
    velo_extern_struct_layout_t lay;
    velo_lang_extern_view_model(s, &lay);
    for (size_t f = 0; f < s->items.count; f++) {
        const velo_ast_node_t *fld = s->items.items[f];
        velo_extern_ctype_t ct =
            (velo_extern_ctype_t)cg_extern_view_field_kind(s, f);
        bool is_str = ct == VELO_EXTERN_STR;
        bool fl = velo_lang_extern_ctype_is_float(ct);
        cx_push(cg, seq, cx_text(cg, "_Static_assert(offsetof("));
        cx_push(cg, seq, cx_text_n(cg, pt, ptlen));
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, cx_text_n(cg, fld->text, fld->text_len));
        cx_push(cg, seq,
                cx_textf(cg,
                         ") == %u, \"@extern view %.*s, field %.*s: the C "
                         "member is not at the modelled offset %u -- declare "
                         "the leading C members, in order\");\n",
                         (unsigned)lay.field_offsets[f], (int)s->text_len,
                         s->text, (int)fld->text_len, fld->text,
                         (unsigned)lay.field_offsets[f]));
        cx_push(cg, seq, cx_text(cg, "_Static_assert(sizeof((("));
        cx_push(cg, seq, lower_extern_handle_cname(cg, s));
        cx_push(cg, seq, cx_text(cg, ")0)->"));
        cx_push(cg, seq, cx_text_n(cg, fld->text, fld->text_len));
        cx_push(cg, seq,
                cx_textf(cg,
                         ") == %zu, \"@extern view %.*s, field %.*s: the C "
                         "member is not %zu bytes (%.*s) -- declare its C "
                         "width\");\n",
                         velo_lang_extern_ctype_size(ct), (int)s->text_len,
                         s->text, (int)fld->text_len, fld->text,
                         velo_lang_extern_ctype_size(ct), (int)fld->a->text_len,
                         fld->a->text));
        cx_push(cg, seq, cx_text(cg, "_Static_assert(_Generic((("));
        cx_push(cg, seq, lower_extern_handle_cname(cg, s));
        cx_push(cg, seq, cx_text(cg, ")0)->"));
        cx_push(cg, seq, cx_text_n(cg, fld->text, fld->text_len));
        if (is_str) {
            cx_push(cg, seq,
                    cx_textf(cg,
                             ", char *: 1, const char *: 1, signed char *: 1, "
                             "const signed char *: 1, unsigned char *: 1, "
                             "const unsigned char *: 1, void *: 1, "
                             "const void *: 1, default: 0) == 1, "
                             "\"@extern view %.*s, field %.*s: the C member "
                             "is not a char / void pointer (str)\");\n",
                             (int)s->text_len, s->text, (int)fld->text_len,
                             fld->text));
        } else {
            cx_push(cg, seq,
                    cx_textf(cg,
                             ", float: 1, double: 1, long double: 1, "
                             "default: 0) == %d, \"@extern view %.*s, field "
                             "%.*s: the C member is not %s type (%.*s)\");\n",
                             fl ? 1 : 0, (int)s->text_len, s->text,
                             (int)fld->text_len, fld->text,
                             fl ? "a floating" : "an integer",
                             (int)fld->a->text_len, fld->a->text));
        }
    }
    cx_write(cg, seq);
}

/* ONE LAYOUT RULE, checked where it can be (D2 / D4; design
 * §3.3). Native packs a transparent struct BY MEMBER NAME and the C compiler
 * places each member; the VM packs BY its MODELLED offsets
 * (velo_lang_extern_struct_model: declaration order, natural alignment) and
 * libffi classifies a by-value return from the modelled fields alone. The two
 * agree only when the declared fields are the C struct's leading members, in
 * order, at their exact widths — and, for a BY-VALUE RETURN, when they are
 * EVERY member (a prefix there is an ABI mismatch: the VM SIGSEGVed in the
 * callee, sret never passed; DEC-569-6 (a)). So for each struct that crosses a
 * C call this emits, from the SAME model the VM uses, per field:
 *   _Static_assert(offsetof(T, m) == <modelled offset>, ...)
 *   _Static_assert(sizeof(((T *)0)->m) == <row size>, ...)
 *   _Static_assert(_Generic(((T *)0)->m, float/double/long double: 1,
 *                  default: 0) == <row is float>, ...)
 * (the width: an i64 over an LLP64 `long` keeps its offset and changes size;
 * the class: f32 over int32_t is the same size in another libffi class), plus
 * _Static_assert(sizeof(T) == <modelled size>) for a by-value return. A layout
 * the VM would mis-read is then a named C compile error on every build that
 * compiles the native C (each parity run, `--emit-c --check`, per platform);
 * a VM-only run keeps the documented contract (README, the named residue).
 * A by-POINTER prefix stays legal: the VM's buffer carries 256 bytes of slack
 * for the members it does not model. */
void
emit_extern_layout_asserts(cg_t *cg)
{
    bool stddef_done = false;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *s = cg->prog->items.items[i];
        bool by_value = false;
        velo_extern_struct_layout_t lay;
        velo_lang_meta_extern_t ext;
        if (s->kind == VELO_AST_STRUCT_DECL && s->flag && s->items.count > 0 &&
            velo_lang_meta_extern(s, &ext, NULL) == VELO_SUCCESS) {
            /* A handle VIEW: every one, crossing or not -- its
             * accessors are emitted for all of them. */
            if (!stddef_done) {
                stddef_done = true;
                if (!cg_sys_header_seen(cg, s, "<stddef.h>", 10)) {
                    cx_node_t *inc = cx_seq(cg);
                    cx_push(cg, inc, cx_text(cg, "#include <stddef.h>\n"));
                    cx_write(cg, inc);
                }
            }
            emit_extern_view_asserts(cg, s, &ext);
            continue;
        }
        if (s->kind != VELO_AST_STRUCT_DECL || s->flag || s->items.count == 0 ||
            velo_lang_meta_extern(s, &ext, NULL) != VELO_SUCCESS ||
            !extern_struct_crosses(cg, s, &by_value) ||
            !velo_lang_extern_struct_model(s, &lay)) {
            continue;
        }
        cx_node_t *seq = cx_seq(cg);
        if (!stddef_done) {
            stddef_done = true;
            if (!cg_sys_header_seen(cg, s, "<stddef.h>", 10)) {
                cx_push(cg, seq, cx_text(cg, "#include <stddef.h>\n"));
            }
        }
        for (size_t f = 0; f < s->items.count; f++) {
            const velo_ast_node_t *fld = s->items.items[f];
            velo_extern_ctype_t ct = (velo_extern_ctype_t)lay.field_kinds[f];
            bool fl = velo_lang_extern_ctype_is_float(ct);
            /* offsetof(T, m) */
            cx_push(cg, seq, cx_text(cg, "_Static_assert(offsetof("));
            cx_push(cg, seq, lower_native_struct_c_type(cg, s->mod_id, s));
            cx_push(cg, seq, cx_text(cg, ", "));
            cx_push(cg, seq, cx_text_n(cg, fld->text, fld->text_len));
            cx_push(cg, seq,
                    cx_textf(cg,
                             ") == %u, \"@extern struct %.*s, field %.*s: "
                             "the C member is not at the modelled offset %u "
                             "-- declare the leading C members, in "
                             "order\");\n",
                             (unsigned)lay.field_offsets[f], (int)s->text_len,
                             s->text, (int)fld->text_len, fld->text,
                             (unsigned)lay.field_offsets[f]));
            /* sizeof(((T *)0)->m) */
            cx_push(cg, seq, cx_text(cg, "_Static_assert(sizeof((("));
            cx_push(cg, seq, lower_native_struct_c_type(cg, s->mod_id, s));
            cx_push(cg, seq, cx_text(cg, " *)0)->"));
            cx_push(cg, seq, cx_text_n(cg, fld->text, fld->text_len));
            cx_push(cg, seq,
                    cx_textf(cg,
                             ") == %zu, \"@extern struct %.*s, field %.*s: "
                             "the C member is not %zu bytes (%.*s) -- declare "
                             "its C width\");\n",
                             velo_lang_extern_ctype_size(ct), (int)s->text_len,
                             s->text, (int)fld->text_len, fld->text,
                             velo_lang_extern_ctype_size(ct),
                             (int)fld->a->text_len, fld->a->text));
            /* _Generic(((T *)0)->m, ...) */
            cx_push(cg, seq, cx_text(cg, "_Static_assert(_Generic((("));
            cx_push(cg, seq, lower_native_struct_c_type(cg, s->mod_id, s));
            cx_push(cg, seq, cx_text(cg, " *)0)->"));
            cx_push(cg, seq, cx_text_n(cg, fld->text, fld->text_len));
            cx_push(cg, seq,
                    cx_textf(cg,
                             ", float: 1, double: 1, long double: 1, "
                             "default: 0) == %d, \"@extern struct %.*s, "
                             "field %.*s: the C member is not %s type "
                             "(%.*s)\");\n",
                             fl ? 1 : 0, (int)s->text_len, s->text,
                             (int)fld->text_len, fld->text,
                             fl ? "a floating" : "an integer",
                             (int)fld->a->text_len, fld->a->text));
        }
        if (by_value) {
            cx_push(cg, seq, cx_text(cg, "_Static_assert(sizeof("));
            cx_push(cg, seq, lower_native_struct_c_type(cg, s->mod_id, s));
            cx_push(cg, seq,
                    cx_textf(cg,
                             ") == %u, \"@extern struct %.*s is returned by "
                             "value, so its fields must be EVERY C member: "
                             "they model %u bytes and the C struct size "
                             "differs (a prefix is legal by pointer "
                             "only)\");\n",
                             (unsigned)lay.size, (int)s->text_len, s->text,
                             (unsigned)lay.size));
        }
        cx_write(cg, seq);
    }
}

bool
extern_world_refusable(const cg_t *cg, const velo_ast_node_t *decl)
{
    return cg->native_has_refusable_extern &&
           xplan_blocking(cg, decl) != NULL &&
           !velo_lang_meta_is_contained_extern(decl);
}

bool
extern_wrapper_takes_err(const cg_t *cg, const velo_ast_node_t *decl)
{
    return extern_has_array_buf_param(cg, decl) ||
           extern_world_refusable(cg, decl);
}

cx_node_t *
extern_world_refused_call(cg_t *cg, const velo_ast_node_t *fn)
{
    velo_lang_meta_extern_t ext;
    if (velo_lang_meta_extern(fn, &ext, NULL) != VELO_SUCCESS) {
        return cx_text(cg, "false");
    }
    /* The name is quote-included (meta.h) and a C identifier, so it bakes
     * into a literal as it is; the wording is faultmsg.h's `"`-free row. */
    char sym[VELO_LANG_EVAL_ERROR_MAX];
    (void)snprintf(sym, sizeof sym, "%.*s",
                   (int)(ext.name_len >= 2 ? ext.name_len - 2 : 0),
                   ext.name_len >= 2 ? ext.name + 1 : ext.name);
    char msg[2 * VELO_LANG_EVAL_ERROR_MAX];
    (void)snprintf(msg, sizeof msg, VELO_LANG_FAULT_EXTERN_WORLD_FMT, sym);
    /* True when the latch already holds a fault (an argument's: the call
     * must not run, and the VM never reached it) or the World refused and the
     * latch now holds that; velo_cgfault_code_msg answers false. */
    return cx_textf(
        cg,
        "(*velo__err != VELO_SUCCESS || "
        "(velo_lang_extern_world_refused(\"%s\") && "
        "!velo_cgfault_code_msg(velo__err, VELO_ERROR_LANG_RUNTIME, "
        "\"%s\")))",
        sym, msg);
}

/* The World's refusal of @p fn's call as a statement at the top of a wrapper
 * that takes the latch, ending in @p bail. */
static cx_node_t *
extern_world_check(cg_t *cg, const velo_ast_node_t *fn, const char *bail)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "    if ("));
    cx_push(cg, seq, extern_world_refused_call(cg, fn));
    cx_push(cg, seq, cx_textf(cg, ") {\n        %s\n    }\n", bail));
    return seq;
}

/* Does the extern function @p decl need a marshalling wrapper (velo_extwrap_*)
 * rather than a direct C-symbol call? It does when a value crosses the boundary
 * in a shape velo's is not: a native (transparent) `@extern` struct passed BY
 * POINTER (a struct param is either an opaque handle, flag=true, passed as-is,
 * or a native struct, flag=false, which the wrapper packs), a `str` PARAM (velo
 * passes a velo_cgstr, the C symbol wants a const char *), or a `str` RETURN
 * (the C string is copied into a velo_cgstr). A scalar/handle-only fn is called
 * directly.
 *
 * An `Out[T]` parameter ALWAYS needs one, and the wrapper is the only place it
 * could live: the callee writes through a pointer to a temp, and a C
 * EXPRESSION cannot declare a temp. The wrapper drops the out from its own
 * parameter list, declares one local per out, passes `&local` at the C
 * position, and returns the tuple the checker rewrote the signature to.
 *
 * A `runtime=` declaration answers the same (the call site reads it for the
 * argument shape: the arena, the Emit cast) but gets NO velo_extwrap_:
 * its calls route to the dispatch trampoline -- the
 * noreturn arm comes first at the call site, and the gate declines every
 * complex call position that is not the parking binding. */
bool
extern_needs_wrapper(const cg_t *cg, uint16_t mod, const velo_ast_node_t *decl)
{
    (void)mod;
    const velo_lang_extern_decl_plan_t *dp = xplan_blocking(cg, decl);
    if (dp == NULL) {
        return false; /* a coroutine extern is a module spawn, no C call */
    }
    if (dp->ret.kind == VELO_EXTERN_STR || dp->nouts > 0 ||
        dp->ret.kind == VELO_EXTERN_STRUCT_VAL) {
        return true;
    }
    for (uint8_t c = 0; c < dp->nslots; c++) {
        velo_extern_ctype_t k = dp->slots[c].kind;
        if (k == VELO_EXTERN_STR || k == VELO_EXTERN_STR_ARRAY ||
            k == VELO_EXTERN_U8_ARRAY || k == VELO_EXTERN_U8_BUF ||
            k == VELO_EXTERN_ARRAY_PTR || k == VELO_EXTERN_STRUCT_PTR) {
            return true;
        }
    }
    return false;
}

/* Push `(<emit_cast>)` for @p fn's declared callback-slot type, or
 * nothing. THE one spelling of the quote-strip AND of the who-casts
 * rule: the cast is applied at EXACTLY ONE of the two stub-passing
 * sites — inside the marshalling wrapper when one exists, else at the
 * direct call site. Applied at both, the call INTO the wrapper handed
 * a void(*)(void) where the wrapper's typed int(*)(void*) parameter
 * expected the bare stub — uncompilable C behind a green --emit-c
 * (review Blocker; one str parameter away from the shipped fixture). */
void
push_emit_cast(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *fn)
{
    velo_lang_meta_extern_t ext;
    if (velo_lang_meta_extern(fn, &ext, NULL) != VELO_SUCCESS ||
        ext.emit_cast == NULL) {
        return;
    }
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq,
            cx_copy_n(cg, CX_TEXT, ext.emit_cast + 1, ext.emit_cast_len - 2));
    cx_push(cg, seq, cx_text(cg, ")"));
}

/* Is @p ty the `str` type annotation? (A boundary `str` marshals to/from
 * `const char *` through the extern wrapper — velo_cgstr <-> the C string.) */
static bool
extern_type_is_str(const velo_ast_node_t *ty)
{
    return ty != NULL && ty->text_len == 3 && memcmp(ty->text, "str", 3) == 0;
}

/* A `List[str]` boundary PARAMETER (T-CAP b) — the checker admits only
 * the str element, so the name + arity identifies it. Exported in
 * codegen_feature_internal.h: the noreturn call gate (codegen_gate.c) reads it
 * too, the one-spelling rule. */
bool
extern_type_is_str_list(const velo_ast_node_t *ty)
{
    return ty != NULL && ty->text_len == 4 &&
           memcmp(ty->text, "List", 4) == 0 && ty->items.count == 1 &&
           extern_type_is_str(ty->items.items[0]);
}

/* Does blocking `@extern` @p decl have a C slot of @p kind in the recorded
 * plan? The one spelling behind the extern_has_*_param predicates below. */
static bool
extern_has_slot(const cg_t *cg, const velo_ast_node_t *decl,
                velo_extern_ctype_t kind)
{
    const velo_lang_extern_decl_plan_t *dp = xplan_blocking(cg, decl);
    for (uint8_t c = 0; dp != NULL && c < dp->nslots; c++) {
        if (dp->slots[c].kind == kind) {
            return true;
        }
    }
    return false;
}

/* Does inline @p decl carry a `str` parameter? A copy may be needed to
 * terminate it (velo_cgstr_cstr_checked), so its wrapper takes the arena. A
 * `runtime=` trampoline deep-copies its strs itself and takes none. */
static bool
extern_has_str_param(const cg_t *cg, const velo_ast_node_t *decl)
{
    const velo_lang_extern_decl_plan_t *dp = xplan_blocking(cg, decl);
    return dp != NULL && dp->runtime == VELO_LANG_EXTERN_RT_INLINE &&
           extern_has_slot(cg, decl, VELO_EXTERN_STR);
}

/* Does @p decl carry any `List[str]` parameter? ONE predicate for the
 * three emitter readers that must agree (the review's four Blockers
 * were exactly this drift — two readers missing, one inline):
 * the wrapper's SIGNATURE (the arena-forcing term in
 * emit_extern_wrappers), the CALL SITE's arena argument
 * (extern_wrap_arena), and extern_needs_wrapper (an extern whose only
 * marshalling shape is the array still needs the wrapper — without it
 * the velo_list_i64* went straight to the C symbol behind a green
 * --emit-c). */
static bool
extern_has_str_list_param(const cg_t *cg, const velo_ast_node_t *decl)
{
    return extern_has_slot(cg, decl, VELO_EXTERN_STR_ARRAY);
}

/* Does @p decl carry the ONE `List[u8]` counted-array parameter (T-CAP c)?
 * Mirrors extern_has_str_list_param exactly, same three readers: a U8_ARRAY
 * slot of the recorded plan. */
static bool
extern_has_u8_array_param(const cg_t *cg, const velo_ast_node_t *decl)
{
    return extern_has_slot(cg, decl, VELO_EXTERN_U8_ARRAY);
}

/* Does @p decl take an `Array` BY ADDRESS -- the counted `Array[U8]` (U8_BUF)
 * or an uncounted `Array[T]` (ARRAY_PTR)? Either may FAULT (a strided view), so
 * this is what gives the wrapper its fault latch and bail label: read by the
 * wrapper's signature and body (emit_extern_wrappers) and the call site's latch
 * argument (codegen_expr_call.c), which must agree or the C does not compile.
 * Slots of the recorded plan, the answer the VM's descriptor copies. */
bool
extern_has_array_buf_param(const cg_t *cg, const velo_ast_node_t *decl)
{
    return extern_has_slot(cg, decl, VELO_EXTERN_U8_BUF) ||
           extern_has_slot(cg, decl, VELO_EXTERN_ARRAY_PTR);
}

/* Does extern function @p fn RETURN a `str`? Then its wrapper returns a
 * `velo_cgstr *` (a COPY of the C string) and takes the arena as its first
 * parameter to allocate that copy. */
bool
extern_returns_str(const cg_t *cg, const velo_ast_node_t *fn)
{
    const velo_lang_extern_decl_plan_t *dp = xplan_blocking(cg, fn);
    return dp != NULL && dp->ret.kind == VELO_EXTERN_STR;
}

/* Does extern function @p fn RETURN a native (transparent) `@extern` struct BY
 * VALUE? Then its wrapper returns a `struct velo_user_<Name> *` built from the
 * returned C struct's fields, and takes the arena as its first parameter to
 * allocate it. Returns the struct's decl (the plan's, the checker's
 * resolution), or NULL (str / scalar / handle / None). */
const velo_ast_node_t *
extern_returns_native_struct(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *fn)
{
    (void)mod;
    const velo_lang_extern_decl_plan_t *dp = xplan_blocking(cg, fn);
    return dp != NULL && dp->ret.kind == VELO_EXTERN_STRUCT_VAL ? dp->ret.sdecl
                                                                : NULL;
}

/* Does the program declare a coroutine `@extern` (coroutine=True)? The native
 * backend spawns one via velo_module_spawn_v, so its generated C needs
 * velo/module.h. */
bool
program_has_coroutine_extern(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (velo_lang_meta_is_coroutine_extern(cg->prog->items.items[i])) {
            return true;
        }
    }
    return false;
}
