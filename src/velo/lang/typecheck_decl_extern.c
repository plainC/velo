/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_decl_extern.c
 * @brief Checker: the `@extern`, `@native` and export boundary rules.
 *
 * Which types may cross a foreign or exported boundary, the native park and
 * coroutine signatures, the export type refusals, and check_export_task,
 * check_extern_task and main_return_cannot_escape.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/dtype.h"      /* decl_args' storage formats */
#include "velo/lang/extern_abi.h" /* the POS bits (extern_scalar_spelled) */
#include "velo/lang/extern_ffi.h" /* fixed-width @extern boundary types */
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/string.h" /* velo_lang_parse_int_literal */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_decl_internal.h"
#include "velo/lang/typecheck_internal.h"

/* Does annotation @p ty of a SCALAR-kind boundary type @p t (int / float /
 * bool / str) SPELL a type that may cross at position @p pos -- a row whose
 * POS column admits @p pos (velo/lang/extern_abi.h; with @p alias_ok its
 * alias spelling too: `float` is the f64 row), or `str`? THE CHECKER'S ONE
 * READER OF THE POS COLUMN: the parameter, return,
 * `Out[T]` and field rules all ask it, so "bool is not an Out" or "a plain
 * int is not a field" is the row table's bit, the same one the recorded
 * extern plan (extern_plan.c) refuses a slot by -- never a second list here.
 * A refinement or alias of a scalar (`type Pos = int where self > 0`) has
 * the kind but names no C width, and a dotted name (`lib.i32`) never spells
 * a row: both refused here, with a message, rather than reaching the plan as
 * an "internal" refusal. A non-scalar kind (a struct,
 * a list, None) is not this rule's. */
bool
extern_scalar_spelled(const velo_ast_node_t *ty, type_t t, unsigned pos,
                      bool alias_ok)
{
    if (t.kind != TY_INT && t.kind != TY_FLOAT && t.kind != TY_BOOL &&
        t.kind != TY_STRING) {
        return true;
    }
    if (ty == NULL || ty->text == NULL || ty->a != NULL) {
        return ty == NULL; /* a dotted name never spells a row */
    }
    if (ty->text_len == 3 && memcmp(ty->text, "str", 3) == 0) {
        return true;
    }
    int ct = velo_lang_extern_ann_ctype(ty, alias_ok);
    return ct != VELO_EXTERN_NOT_SCALAR &&
           (velo_lang_extern_ctype_positions((velo_extern_ctype_t)ct) & pos) !=
               0;
}

/* A type allowed to cross the `@extern` C boundary: an int / float (velo
 * scalars and the fixed-width names both resolve to these — width lives only at
 * the boundary), a `str` (a `const char *` — bytes in, a copy out), an opaque
 * `@extern` handle (a bare C pointer), a native `@extern` struct (passed by
 * pointer as a parameter, or returned by value — the wrapper rebuilds it), or
 * None (a void return).
 */
static bool
extern_boundary_ok(type_t t)
{
    return t.kind == TY_INT || t.kind == TY_FLOAT || t.kind == TY_BOOL ||
           t.kind == TY_STRING || t.kind == TY_NONE ||
           (t.kind == TY_STRUCT && t.sdecl != NULL &&
            struct_is_extern(t.sdecl));
}

/* Is @p t a native (transparent) `@extern` struct written DOTTED (`m.S`) at
 * annotation @p ty? Refused in an `@extern` signature: native
 * resolves the struct it packs partly by NAME, so a local same-named struct
 * shadows the dotted one -- native then fails to compile and the VM marshals
 * whichever it resolved. Importing the struct by name is the supported
 * spelling; a dotted opaque HANDLE (a bare pointer, no layout) stays legal. */
static bool
extern_dotted_native_struct(const velo_ast_node_t *ty, type_t t)
{
    return ty != NULL && ty->a != NULL && t.kind == TY_STRUCT &&
           t.sdecl != NULL && !t.sdecl->flag && struct_is_extern(t.sdecl);
}

/* A PARAMETER additionally admits `List[str]` (T-CAP b): it crosses as
 * a NULL-terminated `char *[]` the marshaller owns — an ARGUMENT shape
 * only, because a returned array's ownership has no owner-side answer
 * (who frees the array vs its strings differs per API), so returns
 * keep the plain rule. */
static bool
extern_param_boundary_ok(type_t t)
{
    if (t.kind == TY_LIST && t.elem != NULL && t.elem->kind == TY_STRING) {
        return true;
    }
    return extern_boundary_ok(t);
}

/* If @p ty names a FIXED-WIDTH `@extern` boundary type (i8..i64 / u8..u64 /
 * f32 / f64), fill @p out with its VELO-FACING type — `int` for an integer
 * width, `float` for f32/f64 — and return true. Recognised ONLY on the extern
 * signature path (here), so a fixed-width name anywhere else is an unknown
 * type. `int`/`None` are excluded (they resolve normally); `float` IS matched,
 * but to the same TY_FLOAT `ty_from_annotation` gives it, so it is harmless. */
bool
extern_fixed_width_type(const velo_ast_node_t *ty, type_t *out)
{
    /* UNQUALIFIED only: `lib.i32` is module `lib`'s
     * struct named like a row, never the row -- resolved as the struct it
     * is (an opaque handle crosses; a transparent one is refused as
     * dotted), not as a width the plan would then disagree with. */
    int ct = velo_lang_extern_ann_ctype(ty, true);
    if (ct == VELO_EXTERN_NOT_SCALAR || ct == VELO_EXTERN_INT ||
        ct == VELO_EXTERN_VOID || ct == VELO_EXTERN_BOOL) {
        return false; /* a struct/other, or int/bool/None — resolve
                         normally (a boundary bool is TY_BOOL, not a
                         width alias; T-BOOL) */
    }
    *out = velo_lang_extern_ctype_is_float((velo_extern_ctype_t)ct)
               ? scalar(TY_FLOAT)
               : scalar(TY_INT);
    return true;
}

/* Is @p t an OPAQUE `@extern` handle whose C type is EXACTLY @p cname?
 *
 * The airtight form of "this parameter is a TlsConn". A NAME test on the struct
 * decl would not be: a `@native` declaration is ordinary source, so anybody may
 * write `@native[module="tls", name="read_tls"]` over their OWN `struct
 * TlsConn` and the backends would then hand their pointer to
 * `velo_tls_read_step`. The C TYPE is what the shim actually requires, so the C
 * type is what is checked. */
bool
tc_type_is_extern_handle(type_t t, const char *cname)
{
    if (t.kind != TY_STRUCT || t.sdecl == NULL) {
        return false;
    }
    velo_lang_meta_extern_t ext;
    if (velo_lang_meta_extern(t.sdecl, &ext, NULL) != VELO_SUCCESS ||
        ext.name == NULL) {
        return false;
    }
    /* The `name=` slice is QUOTE-INCLUDED (`"velo_tls_conn_t *"`), the same
     * shape velo_lang_extern_struct_is_view reads past its closing quote to
     * find the star. Strip the pair here rather than spelling the quotes into
     * every caller's literal. */
    const char *nm = ext.name;
    uint32_t nlen = ext.name_len;
    if (nlen >= 2 && nm[0] == '"' && nm[nlen - 1] == '"') {
        nm++;
        nlen -= 2;
    }
    size_t n = strlen(cname);
    return nlen == (uint32_t)n && memcmp(nm, cname, n) == 0;
}

/* Does @p sdecl declare an error struct of exactly two `str` fields — the shape
 * BOTH BACKENDS BUILD for a TLS failure (`TlsError{msg, detail}`)?
 *
 * Load-bearing rather than pedantic: the VM mints a two-field
 * `velo_lang_struct` (vm_tls_error) and the C backend emits a two-argument
 * `velo_new_TlsError(arena, msg, detail)` (emit_async_tls_park). Neither reads
 * the declaration's field list, so a third field added to `stdlib/tls.velo`'s
 * `TlsError` would leave both writing a struct of the wrong width — which is a
 * silent memory bug on one side and a compile error in the generated C on the
 * other. Checked HERE, once, where the declaration is in hand. */
static bool
decl_is_two_str_error(const velo_ast_node_t *sdecl)
{
    if (sdecl == NULL || sdecl->kind != VELO_AST_STRUCT_DECL ||
        sdecl->op != VELO_TOK_KW_ERROR || sdecl->items.count != 2) {
        return false;
    }
    for (size_t i = 0; i < 2; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        if (f == NULL || f->kind != VELO_AST_FIELD || f->a == NULL ||
            f->a->text_len != 3 || memcmp(f->a->text, "str", 3) != 0) {
            return false;
        }
    }
    return true;
}

/* Check a PARKING (`velo_nat_park_t`) `@native` declaration's signature.
 *
 * WHY NOT THE arg_kind/ret_kind SWITCH the ordinary rows go through: those
 * describe ONE constraint shared by every position, and these rows' positions
 * differ by construction — an opaque handle, then a `Socket` or an `int` or a
 * `str`. A single kind could only say ANY, and ANY is precisely the answer
 * `check_native_task` refuses to accept for a declaration it cannot otherwise
 * check (the three divergences its own comment records). So the park KIND names
 * the exact signature, spelled once, here.
 *
 * Every row's return is a `T ! TlsError` union whose error half is the
 * two-`str` error struct both backends build. NOT an ambient error: `TlsError`
 * is declared by `stdlib/tls.velo`, so this validates the shape rather than
 * reserving a name.
 *
 * The READ row's ok half and the WRITE row's data parameter admit `bytes` as
 * well as `str`: `read_tls_bytes`/`write_tls_bytes`
 * are declared over the SAME two registry rows, and the backends' step
 * functions take and mint the one shared representation, so the
 * C contract is satisfied by either static kind. Which kind a given
 * declaration chose is what its callers then see -- the checker's ordinary
 * declared-call path types the call from the signature. */
static void
check_native_park_signature(tc_t *tc, const velo_ast_node_t *task,
                            const tc_sig_t *sig, velo_nat_park_t park)
{
    static const char *const CTX_C = "velo_tls_ctx_t *";
    static const char *const CONN_C = "velo_tls_conn_t *";
    bool params_ok = false;
    bool ok_half_ok = false;
    const type_t *okt = sig->ret.elem;
    switch (park) {
    case VELO_NAT_PARK_TLS_ACCEPT:
        params_ok = sig->nparams == 2 &&
                    tc_type_is_extern_handle(sig->params[0], CTX_C) &&
                    sig->params[1].kind == TY_SOCKET;
        ok_half_ok = okt != NULL && tc_type_is_extern_handle(*okt, CONN_C);
        break;
    case VELO_NAT_PARK_TLS_CONNECT:
        params_ok = sig->nparams == 3 &&
                    tc_type_is_extern_handle(sig->params[0], CTX_C) &&
                    sig->params[1].kind == TY_SOCKET &&
                    sig->params[2].kind == TY_STRING;
        ok_half_ok = okt != NULL && tc_type_is_extern_handle(*okt, CONN_C);
        break;
    case VELO_NAT_PARK_TLS_HANDSHAKE:
        params_ok = sig->nparams == 1 &&
                    tc_type_is_extern_handle(sig->params[0], CONN_C);
        ok_half_ok = okt != NULL && okt->kind == TY_BOOL;
        break;
    case VELO_NAT_PARK_TLS_READ:
        params_ok = sig->nparams == 2 &&
                    tc_type_is_extern_handle(sig->params[0], CONN_C) &&
                    sig->params[1].kind == TY_INT;
        ok_half_ok =
            okt != NULL && (okt->kind == TY_STRING || okt->kind == TY_BYTES);
        break;
    case VELO_NAT_PARK_TLS_WRITE:
        params_ok = sig->nparams == 2 &&
                    tc_type_is_extern_handle(sig->params[0], CONN_C) &&
                    (sig->params[1].kind == TY_STRING ||
                     sig->params[1].kind == TY_BYTES);
        ok_half_ok = okt != NULL && okt->kind == TY_INT;
        break;
    case VELO_NAT_PARK_NONE:
    default:
        break;
    }
    if (!params_ok) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@native' task '%.*s' does not declare the parameters its "
                "parking builtin requires",
                (int)task->text_len, task->text);
        return;
    }
    if (sig->ret.kind != TY_ERRUNION || !ok_half_ok ||
        !decl_is_two_str_error(sig->ret.sdecl)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@native' task '%.*s' must return its own result '!' an "
                "error struct of two 'str' fields (the shape both backends "
                "build)",
                (int)task->text_len, task->text);
    }
}

/* Is @p t an Array of storage format @p dt and rank @p ndim? */
static bool
declared_array_is(type_t t, velo_dtype_t dt, uint8_t ndim)
{
    return t.kind == TY_ARRAY && t.ndim == ndim && t.dtype == dt;
}

/* Is @p t the kind letter @p c of decl_args / decl_ret names (native.h)? An
 * unknown letter refuses. */
static bool
declared_kind_ok(char c, type_t t)
{
    switch (c) {
    case 'i':
        return t.kind == TY_INT;
    case 'f':
        return t.kind == TY_FLOAT;
    case 'b':
        return t.kind == TY_BOOL;
    case 's':
        return t.kind == TY_STRING;
    case 'y':
        return t.kind == TY_BYTES;
    case 'U':
        return declared_array_is(t, VELO_DTYPE_U8, 1);
    case 'D':
        return declared_array_is(t, VELO_DTYPE_F64, 1);
    case 'B':
        return declared_array_is(t, VELO_DTYPE_U8, 3);
    case 'W':
        return declared_array_is(t, VELO_DTYPE_U16, 3);
    case 'F':
        return declared_array_is(t, VELO_DTYPE_F32, 3);
    case 'G':
        return declared_array_is(t, VELO_DTYPE_F32, 4);
    case 'L':
        return declared_array_is(t, VELO_DTYPE_I64, 1);
    case 'P':
        return declared_array_is(t, VELO_DTYPE_U8, 3);
    case 'R':
        return declared_array_is(t, VELO_DTYPE_U16, 3);
    default:
        return false;
    }
}

/* Is position @p i of a VELO_NAT_ARG_DECLARED row's declaration @p sig the
 * kind its letter in decl_args names? A missing letter refuses, and so does
 * a position the row writes (`G`, `L`, `P`, `R`) that is not declared
 * `mut`. */
static bool
declared_arg_ok(const velo_lang_native_t *row, const tc_sig_t *sig, size_t i)
{
    const char *want = row->decl_args;
    if (want == NULL || i >= strlen(want) || i >= 32) {
        return false;
    }
    if (strchr("GLPR", want[i]) != NULL && ((sig->mut_params >> i) & 1u) == 0) {
        return false;
    }
    return declared_kind_ok(want[i], sig->params[i]);
}

/* Is @p task declared in the standard module of @p row (its `<name>` path)?
 * A VELO_NAT_ARG_DECLARED row hands its C function raw state (zlib's stream
 * pointers), so only that module's reviewed declarations bind it. */
static bool
declared_row_home(const tc_t *tc, const velo_ast_node_t *task,
                  const velo_lang_native_t *row)
{
    const velo_ast_node_t *prog = tc->program;
    if (row->module == NULL || prog == NULL || prog->mod_paths == NULL ||
        (size_t)task->mod_id >= prog->nmod_paths) {
        return false;
    }
    const char *p = prog->mod_paths[task->mod_id];
    size_t n = strlen(row->module);
    return p != NULL && strlen(p) == n + 2 && p[0] == '<' &&
           memcmp(p + 1, row->module, n) == 0 && p[n + 1] == '>';
}

/* Check a body-less `@native` task: it binds to a row of velo's OWN builtin
 * registry rather than to a foreign library, so unlike `@extern` there is
 * nothing to dlsym and no boundary-type restriction — the row is C velo ships,
 * typed by the velo signature written here.
 *
 * What must hold is that the binding EXISTS and AGREES: an unknown module/name
 * pair, or an arity the row cannot accept, would otherwise surface as a
 * mis-emitted call in whichever backend noticed first. Reported here, once,
 * for both. */
static void
check_native_binding(tc_t *tc, const velo_ast_node_t *task, const tc_sig_t *sig)
{
    int nat = velo_lang_meta_native_index(task);
    if (nat < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@native' task '%.*s' names no known builtin (check its "
                "module=\"...\" and name=\"...\")",
                (int)task->text_len, task->text);
        return;
    }
    const velo_lang_native_t *row = velo_lang_native_at(nat);
    if (row == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task, "'@native' binding is invalid");
        return;
    }
    if (sig->nparams < (int)row->min_argc ||
        sig->nparams > (int)row->max_argc) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@native' task '%.*s' declares %d parameter(s) but the "
                "builtin '%s' takes %u..%u",
                (int)task->text_len, task->text, sig->nparams, row->name,
                (unsigned)row->min_argc, (unsigned)row->max_argc);
        return;
    }
    /* No body to infer a return from — the same reason @extern requires one. */
    if (task->a == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@native' task '%.*s' needs an explicit return type",
                (int)task->text_len, task->text);
        return;
    }
    /* A GENERIC `@native` has no single C function to bind to — the extern
     * checker refuses one for the same reason. */
    if (velo_ast_decl_is_generic(task)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@native' task '%.*s' cannot be generic: it binds one C "
                "function",
                (int)task->text_len, task->text);
        return;
    }
    /* A PARKING row's positions differ from each other, so its signature is
     * validated by the park kind rather than by the one-constraint switch
     * below (check_native_park_signature carries the argument). */
    if (velo_nat_park_is_tls(row->park)) {
        check_native_park_signature(tc, task, sig, row->park);
        return;
    }
    if (row->arg_kind == VELO_NAT_ARG_DECLARED &&
        !declared_row_home(tc, task, row)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@native' task '%.*s': the builtin '%s' is bound only "
                "inside the standard module '%s'",
                (int)task->text_len, task->text, row->name, row->module);
        return;
    }
    /* THE DECLARED TYPES MUST MATCH THE ROW, and this is the check whose
     * absence made `@native` unsafe rather than merely unchecked. All three
     * were reachable from an ordinary program, none needed a stdlib edit:
     *
     *   task pcf(x: float) -> int   DIVERGED  — the VM reads .as.i (the
     *                                           double's bit pattern) while
     *                                           the emitted C converts the
     *                                           value: 3 vs 2.
     *   task pc(x: int) -> str      CRASHED   — the VM rendered an int as a
     *                                           velo_lang_string *.
     *   task pcs(s: str) -> int     LAUNDERED — popcount of a heap POINTER,
     *                                           different every run.
     *
     * The row's arg_kind/ret_kind is the contract its C function was written
     * against, so it is what the declaration is held to. */
    for (int i = 0; i < sig->nparams; i++) {
        bool ok;
        switch (row->arg_kind) {
        case VELO_NAT_ARG_INT:
            ok = sig->params[i].kind == TY_INT;
            break;
        case VELO_NAT_ARG_BOOL:
            ok = sig->params[i].kind == TY_BOOL;
            break;
        case VELO_NAT_ARG_NUMBER:
            ok = sig->params[i].kind == TY_INT ||
                 sig->params[i].kind == TY_FLOAT;
            break;
        case VELO_NAT_ARG_STRING:
            ok = sig->params[i].kind == TY_STRING;
            if (i < 8 && ((row->int_args >> i) & 1u) != 0) {
                ok = sig->params[i].kind == TY_INT; /* an int among the strs */
            }
            break;
        case VELO_NAT_ARG_INT_THEN_STRING:
            ok = sig->params[i].kind ==
                 (i == 0 || (i < 8 && ((row->int_args >> i) & 1u) != 0)
                      ? TY_INT
                      : TY_STRING);
            break;
        case VELO_NAT_ARG_FILE_FIRST:
            ok = sig->params[i].kind ==
                 (i == 0                                      ? TY_FILE
                  : i < 8 && ((row->int_args >> i) & 1u) != 0 ? TY_INT
                                                              : TY_STRING);
            break;
        case VELO_NAT_ARG_FILE_INT_ARRAY:
            /* The Array is any format: the call's checker arm
             * (check_fs_read_into) types it, so the declaration only says
             * which position holds it. */
            ok = sig->params[i].kind == (i == 0   ? TY_FILE
                                         : i == 1 ? TY_INT
                                                  : TY_ARRAY);
            break;
        case VELO_NAT_ARG_DECLARED:
            ok = declared_arg_ok(row, sig, (size_t)i);
            break;
        case VELO_NAT_ARG_CHAN_INT:
            ok = i < 8 && ((row->int_args >> i) & 1u) != 0
                     ? sig->params[i].kind == TY_INT
                     : sig->params[i].kind == TY_CHAN &&
                           sig->params[i].elem != NULL &&
                           sig->params[i].elem->kind == TY_INT &&
                           sig->params[i].key == NULL;
            break;
        default:
            /* A kind no `@native` row uses yet. Refuse rather than admit
             * something unvalidated: a new row must extend this switch, which
             * is the point at which someone thinks about marshalling. */
            ok = false;
            break;
        }
        if (!ok) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "'@native' task '%.*s' parameter %d does not match what "
                    "the builtin '%s' accepts",
                    (int)task->text_len, task->text, i + 1, row->name);
            return;
        }
    }
    bool ret_ok;
    switch (row->ret_kind) {
    case VELO_NAT_RET_INT:
        ret_ok = sig->ret.kind == TY_INT;
        break;
    case VELO_NAT_RET_FLOAT:
        ret_ok = sig->ret.kind == TY_FLOAT;
        break;
    case VELO_NAT_RET_BOOL:
        ret_ok = sig->ret.kind == TY_BOOL;
        break;
    case VELO_NAT_RET_STR:
        ret_ok = sig->ret.kind == TY_STRING;
        break;
    case VELO_NAT_RET_BYTES:
        ret_ok = sig->ret.kind == TY_BYTES;
        break;
    case VELO_NAT_RET_DECLARED_ARRAY:
        ret_ok = row->arg_kind == VELO_NAT_ARG_DECLARED &&
                 declared_kind_ok(row->decl_ret, sig->ret);
        break;
    case VELO_NAT_RET_NONE:
        /* An effect-only native (`-> None` — the deferred-gate setter):
         * the declaration's return is the NONE type. */
        ret_ok = sig->ret.kind == TY_NONE;
        break;
    case VELO_NAT_RET_INT_EU_IO:
        /* `int ! IoError` (fs.read_into): the ambient IoError. */
        ret_ok = sig->ret.kind == TY_ERRUNION && sig->ret.elem != NULL &&
                 sig->ret.elem->kind == TY_INT && sig->ret.sdecl != NULL &&
                 sig->ret.sdecl->text_len == 7 &&
                 memcmp(sig->ret.sdecl->text, "IoError", 7) == 0;
        break;
    default:
        ret_ok = false;
        break;
    }
    if (!ret_ok) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@native' task '%.*s' returns a type the builtin '%s' does "
                "not produce",
                (int)task->text_len, task->text, row->name);
    }
}

/* A registry row is the standard library's private C: its module's velo code
 * is what checks a handle's owner, a path's session, a size's bound, so only a
 * standard module may bind one (any of them: `http` and `sys` bind `os` rows).
 * A user module calls the module's public API. Checked after the binding's own
 * checks (tc_fail is sticky): a malformed binding reports its own mistake
 * first, which keeps the binding checks testable from a test's own module. */
void
check_native_task(tc_t *tc, const velo_ast_node_t *task, const tc_sig_t *sig)
{
    check_native_binding(tc, task, sig);
    if (tc_mod_is_stdlib(tc->program, task->mod_id)) {
        return;
    }
    const velo_lang_native_t *row =
        velo_lang_native_at(velo_lang_meta_native_index(task));
    tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
            "'@native' task '%.*s' binds the standard library's builtin "
            "'%s.%s': only a standard module may declare '@native' (call "
            "the '%s' module instead)",
            (int)task->text_len, task->text, row != NULL ? row->module : "?",
            row != NULL ? row->name : "?", row != NULL ? row->module : "?");
}

/* Check a body-less `@extern` function (a foreign C function): its `@extern`
 * keys, that it is non-generic, has an explicit return type (there is no body
 * to infer one from), and that every parameter and the return are Phase-1
 * boundary types. Registered as an ordinary signature by build_task_sig, so a
 * call to it type-checks like any other; there is no body to walk. */
/* A coroutine `@extern` (coroutine=True) is a spawn-service MODULE task, not a
 * blocking C call: it returns None (it communicates over a channel, so it has
 * no return value) and its parameters are the TYPED SPAWN ARGUMENTS — a
 * Chan[...] to talk over, or an int / float / bool / str config (the
 * velo_module_arg_t kinds velo_module_spawn_v carries). Spawn-only (a direct
 * call is rejected in check_call). */
static void
check_coroutine_extern_task(tc_t *tc, const velo_ast_node_t *task,
                            const tc_sig_t *sig)
{
    /* Checked BEFORE the return test below, which reads `sig->ret` — and with
     * an out parameter that is the REWRITTEN velo-facing shape, not what the
     * declaration says. Without this, `-> None` with an `Out[T]` reported "a
     * coroutine '@extern' returns None" against a declaration that literally
     * says None: the rewrite leaking into a sibling check's diagnostic. The
     * refusal is the right answer anyway — a coroutine is spawned and never
     * yields a value, so there is nothing for an out to come back in. */
    if (sig->extern_has_outs) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "a coroutine '@extern' is spawned and yields no value, so it "
                "cannot carry an 'Out[T]' parameter");
        return;
    }
    if (sig->ret.kind != TY_NONE) {
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, task,
            "a coroutine '@extern' returns None: it is spawned as a service "
            "task and communicates over a channel, so it has no return "
            "value");
        return;
    }
    for (int p = 0; p < sig->nparams && !tc->failed; p++) {
        type_t pt = sig->params[p];
        if (pt.kind != TY_CHAN && pt.kind != TY_INT && pt.kind != TY_FLOAT &&
            pt.kind != TY_BOOL && pt.kind != TY_STRING) {
            const velo_ast_node_t *param = task->items.items[p];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                    "parameter '%.*s' of a coroutine '@extern' must be a "
                    "Chan[...] (to talk over) or an int / float / bool / str "
                    "(a spawn-time config)",
                    (int)param->text_len, param->text);
            return;
        }
    }
}

/* Does the annotation @p ty name a type that crosses an `@export` boundary as
 * a C SCALAR — `int` / `float` / `bool`, or (returns only, @p allow_none)
 * `None`?
 *
 * BY NAME, and by EXACTLY these names. It must not ask
 * velo_lang_extern_scalar_ctype (the `@extern` table), which the two bridges
 * could share as one spelling — but that table also holds the fixed-width
 * `@extern`-only annotations (`i8`..`u64`, `f32`, `f64`), which
 * ty_from_annotation does NOT resolve as builtins, so a user `struct i32:` made
 * `@export task f(a: i32)` pass this test as a "scalar" and reach the C backend
 * as a struct the mirror has no spelling for. The export surface's scalar set
 * is these three words plus None; listing them here is the honest copy, and the
 * C backend's cx_export_mirror_type cg_fails on anything else, so a drift
 * between the two is loud in both directions.
 *
 * `ty->a == NULL` is the UNQUALIFIED test the `Out[T]`/`Emit[T]` predicates
 * carry for the same reason: a module-qualified `mod.T`'s text is the member
 * name alone, so a name scan would read it as the builtin it is not. */
static bool
export_scalar_ok(const velo_ast_node_t *ty, bool allow_none)
{
    static const char *const names[] = {"int", "float", "bool"};
    if (ty == NULL || ty->a != NULL || ty->text == NULL) {
        return false;
    }
    if (allow_none && ty->text_len == 4 && memcmp(ty->text, "None", 4) == 0) {
        return true;
    }
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        if (strlen(names[i]) == ty->text_len &&
            memcmp(names[i], ty->text, ty->text_len) == 0) {
            return true;
        }
    }
    return false;
}

/* Is the annotation @p ty spelled `bytes` (unqualified)? The twin of
 * annotation_is_str below, with the same unqualified-name discipline. */
static bool
annotation_is_bytes(const velo_ast_node_t *ty)
{
    return ty != NULL && ty->a == NULL && ty->text != NULL &&
           ty->text_len == 5 && memcmp(ty->text, "bytes", 5) == 0;
}

/* Append @p piece to @p buf (capacity @p cap), tracking the WOULD-BE length
 * in @p n so a truncated spelling is detectable; the destination pointer is
 * clamped inside the buffer — `buf + n` with `n > cap` is out of range even for
 * a zero-size write. */
static void
spell_cat(char *buf, size_t cap, size_t *n, const char *piece)
{
    if (*n < cap) {
        snprintf(buf + *n, cap - *n, "%s", piece);
    }
    *n += strlen(piece);
}

/* Spell the annotation @p ty for a diagnostic — `List[int]`, `mod.T`,
 * `Dict[str, int]` — into @p buf, truncating with `...` rather than
 * overrunning. A diagnostic that names the PARAMETER but not its TYPE sends
 * the author back to the declaration to see what was refused; the type is the
 * one fact the message exists to carry. */
static void
annotation_spell(const velo_ast_node_t *ty, char *buf, size_t cap)
{
    size_t n = 0;
    char piece[64];
    if (cap == 0) {
        return;
    }
    buf[0] = '\0';
    if (ty != NULL && ty->kind == VELO_AST_OPTIONAL_TYPE) {
        annotation_spell(ty->a, buf, cap > 7 ? cap - 7 : cap);
        n = strlen(buf);
        spell_cat(buf, cap, &n, " | None");
        return;
    }
    if (ty == NULL || ty->text == NULL) {
        spell_cat(buf, cap, &n, "?");
        return;
    }
    if (ty->a != NULL && ty->a->text != NULL) {
        snprintf(piece, sizeof piece, "%.*s.", (int)ty->a->text_len,
                 ty->a->text);
        spell_cat(buf, cap, &n, piece);
    }
    snprintf(piece, sizeof piece, "%.*s", (int)ty->text_len, ty->text);
    spell_cat(buf, cap, &n, piece);
    if (ty->items.count > 0) {
        spell_cat(buf, cap, &n, "[");
        for (size_t i = 0; i < ty->items.count; i++) {
            char sub[64];
            annotation_spell(ty->items.items[i], sub, sizeof sub);
            if (i > 0) {
                spell_cat(buf, cap, &n, ", ");
            }
            spell_cat(buf, cap, &n, sub);
        }
        spell_cat(buf, cap, &n, "]");
    }
    if (n >= cap && cap > 4) {
        memcpy(buf + cap - 4, "...", 4);
    }
}

/* Is the annotation @p ty spelled `str` (unqualified)?
 *
 * TWO READERS, one spelling. `check_export_task` asks (through export_text_ok)
 * in order to ADMIT it: a `str` crosses the `@export` boundary by reference
 * and is not refused BY NAME here.
 * `check_program`'s ENTRY RULE asks in order to
 * ADMIT it too: `main(args: str)` is the one parameter an entry task may take
 * (EMB5).
 *
 * The `ty->a == NULL` term is the UNQUALIFIED test carried for the same reason
 * `export_scalar_ok` carries it: a module-qualified `mod.str`'s text is the
 * member name alone, so a bare name scan would read it as the builtin it is
 * not. */
static bool
annotation_is_str(const velo_ast_node_t *ty)
{
    return ty != NULL && ty->a == NULL && ty->text != NULL &&
           ty->text_len == 3 && memcmp(ty->text, "str", 3) == 0;
}

/* Is @p ty spelled `List[str]` (unqualified)? entry_args_param_ok asks in
 * order to ADMIT `main(args: List[str])` alongside
 * `main(args: str)` (EMB5) — argv as Python's `sys.argv[1:]` gives it,
 * rather than the caller's argument line joined into one string. Mirrors
 * annotation_is_str's unqualified-name discipline for the same reason. */
static bool
annotation_is_str_list(const velo_ast_node_t *ty)
{
    return ty != NULL && ty->a == NULL && ty->text != NULL &&
           ty->text_len == 4 && memcmp(ty->text, "List", 4) == 0 &&
           ty->items.count == 1 && annotation_is_str(ty->items.items[0]);
}

/* Is @p decl's parameter list one of the TWO forms an entry task may have
 * besides empty — a single `args: str` (EMB5) or `args: List[str]`?
 * Asked only after the caller has established that @p decl IS the
 * entry and that it has parameters at all.
 *
 * Every term is load-bearing, because whatever this admits, TWO BACKENDS then
 * fill without re-checking: vm.c binds frame slot 0 and codegen.c emits one
 * field and one prologue arm, each written for exactly this shape.
 *   - `nparams == 1` and one AST param: the backends fill ONE slot.
 *   - NORMAL: a `*args` / `**kwargs` entry has no single slot to fill — the
 *     VM would bind a str/list where the body expects a tuple or a dict.
 *   - `str` or `List[str]`: the two shapes either backend can build from the
 *     recorded argv (velo_os_argc/argv) — the caller's argument line joined
 *     into one string, or the arguments as a list, one element each.
 *   - NO DEFAULT: a default is dead on the entry (nothing calls `main`, so
 *     nothing could omit the argument and let the default apply), and dead
 *     syntax that reads as meaningful is the thing to refuse rather than
 *     silently ignore — the same ruling `Out[T]`'s default already makes. */
bool
entry_args_param_ok(const velo_ast_node_t *decl, const tc_sig_t *sig)
{
    if (sig->nparams != 1 || decl->items.count != 1) {
        return false;
    }
    const velo_ast_node_t *param = decl->items.items[0];
    return param != NULL && param->aux == VELO_AST_PARAM_NORMAL &&
           param->b == NULL &&
           (annotation_is_str(param->a) || annotation_is_str_list(param->a));
}

/* `@module_task`'s rules: an entry beside `main`, so `main`'s rules, plus what
 * only a second entry can get wrong. Reports through tc_fail. A top-level walk
 * calls it, so a method is told apart by its caller. */
bool
tc_check_module_task(tc_t *tc, const velo_ast_node_t *decl, const tc_sig_t *sig)
{
    const char *why = NULL;
    uint32_t base_len = 0;
    const char *base = velo_ast_decl_base_name(decl, &base_len);
    if (decl->mod_id != 0) {
        why = "only the packaged file's own tasks can be entries";
    } else if (tc_decl_is_entry_main(decl)) {
        why = "'main' is already the module's entry";
    } else if (decl->b == NULL) {
        why = "a body-less task has no entry to mint";
    } else if (velo_ast_name_is_private(base, base_len)) {
        why = "a leading `_` makes a name private to its module";
    } else if (velo_lang_meta_is_export(decl)) {
        why = "`@export` is the other packaging of a task";
    } else if (decl->is_generator) {
        why = "a generator has no single result";
    }
    if (why != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, decl, "'@module_task' on '%.*s': %s",
                (int)decl->text_len, decl->text, why);
        return false;
    }
    if (sig != NULL && sig->nparams > 0 && !entry_args_param_ok(decl, sig)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, decl,
                "the module task '%.*s' takes no parameters, `args: str` (the "
                "argument line), or `args: List[str]` (its words)",
                (int)decl->text_len, decl->text);
        return false;
    }
    return true;
}

/* `@test`'s rules (docs/testing-dream.md T1): the runner spawns a test with
 * no arguments and reads only whether it faulted or returned its error, so a
 * test takes no parameters and returns None or `None ! E`. Reports through
 * tc_fail. A top-level walk calls it. */
bool
tc_check_test_task(tc_t *tc, const velo_ast_node_t *decl, const tc_sig_t *sig)
{
    const char *why = NULL;
    type_t ok = sig != NULL ? sig->ret : scalar(TY_ANY);
    if (ok.kind == TY_ERRUNION) {
        ok = ok.elem != NULL ? *ok.elem : scalar(TY_ANY);
    }
    if (decl->b == NULL) {
        why = "a body-less task has nothing to run";
    } else if (decl->c != NULL && decl->c->items.count > 0) {
        why = "a generic task has no one instance to run";
    } else if (decl->is_generator) {
        why = "a generator is not run to an end";
    } else if (decl->items.count > 0) {
        why = "a test takes no parameters";
    } else if (ok.kind != TY_NONE && ok.kind != TY_ANY) {
        why = "a test returns None, or `None ! E` when it can fail";
    } else if (velo_lang_meta_is_export(decl) ||
               velo_lang_meta_is_module_task(decl)) {
        why = "a test is no entry of a build";
    }
    if (why != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, decl, "'@test' on '%.*s': %s",
                (int)decl->text_len, decl->text, why);
        return false;
    }
    /* A budget is a size literal, as Domain's `memory=` is (one floor). The
     * literal is unstamped, so the declaring module names its file. */
    uint16_t saved = tc->cur_mod;
    bool ok_budget = true;
    tc->cur_mod = decl->mod_id;
    for (int vm = 0; ok_budget && vm < 2; vm++) {
        const velo_ast_node_t *m = velo_lang_meta_test_memory(decl, vm != 0);
        int64_t bytes = 0;
        if (m == NULL) {
            continue;
        }
        if (m->text == NULL ||
            !velo_lang_parse_int_literal(m->text, m->text_len, &bytes) ||
            !tc_memory_budget_ok(bytes)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "'@test[%s=%.*s]' on '%.*s': a memory budget is a size "
                    "literal of at least 1MB, or 0 (unbounded)",
                    vm != 0 ? "memory_vm" : "memory", (int)m->text_len, m->text,
                    (int)decl->text_len, decl->text);
            ok_budget = false;
        }
    }
    tc->cur_mod = saved;
    return ok_budget;
}

/* Does the annotation @p ty name a TEXT type that crosses the `@export`
 * boundary by reference — `str` or `bytes`? Both have one native
 * representation and one mirror (`velo_export_str_t`), so the checker admits
 * them on the same terms: `type_is_bytes` is a text-semantics predicate, not a
 * representation one (S1). That lifts two named
 * refusals: the ownership question they recorded as undecided is decided in
 * cgexport.h's contract (arguments borrowed and deep-copied in; returns
 * deep-copied into a caller-owned arena). */
static bool
export_text_ok(const velo_ast_node_t *ty)
{
    return annotation_is_str(ty) || annotation_is_bytes(ty);
}

/* The struct-nesting cap of the `@export` type walk below — the CHECKER's copy
 * of the C backend's VELO_CG_MAX_STRUCT_COPY_DEPTH (codegen_copy_internal.h),
 * which bounds struct_decl_boundary_copyable's own path stack. The two must
 * agree: a struct this walk admits must be one the backend's copy predicate
 * admits (the emit-time cross-check cg_fails otherwise), so a deeper cap here
 * would admit a nesting the backend then refuses. 64 DISTINCT struct types on
 * one field path; a cycle is caught by the path stack long before. */
#define TC_EXPORT_MAX_STRUCT_DEPTH 64

/* The longest `Type.field.field` path and the longest spelled field type a
 * refusal names — sized so the WHOLE message (task + parameter + path + type +
 * reason, every reason ≤ 34 bytes) fits VELO_LANG_EVAL_ERROR_MAX (160 bytes)
 * for ordinary names; a longer path/type is truncated with `...`, never the
 * reason. */
#define TC_EXPORT_PATH_MAX 32
#define TC_EXPORT_TYPE_MAX 24

/* Append @p piece (@p len bytes) to the field path in @p buf (capacity @p cap),
 * truncating with `...` once it does not fit; @p n tracks the would-be
 * length so the caller can restore the path when it backs out of a field. */
static void
export_path_cat(char *buf, size_t cap, size_t *n, const char *piece, size_t len)
{
    if (*n < cap) {
        size_t room = cap - 1 - *n;
        size_t take = len < room ? len : room;
        memcpy(buf + *n, piece, take);
        buf[*n + take] = '\0';
        if (take < len && cap > 4) {
            memcpy(buf + cap - 4, "...", 4);
        }
    }
    *n += len;
}

/* THE RECURSIVE `@export` TYPE RULE (design §6): the reason the
 * resolved type @p t cannot cross the C boundary, or NULL when it can.
 *
 * What crosses: a C scalar (`int`/`float`/`bool`), a text (`str`/`bytes`, by
 * reference as velo_export_str_t), an enum (its mirror enum), and a NON-GENERIC
 * struct every one of whose fields crosses — recursively, through a struct
 * field's own struct, with the path stack @p stack as the cycle guard (a
 * struct already on the path is admitted: the generated converters are
 * map-threaded, so a cycle terminates and a shared node copies once) and
 * TC_EXPORT_MAX_STRUCT_DEPTH as the depth cap. On a refusal inside a struct
 * @p bad names the FIELD whose type was refused (the deepest one), so the
 * caller can spell that field's annotation; it stays NULL when the type
 * handed in was itself the refused one.
 *
 * What crosses since S3/S4: a `List[T]` of any crossing element (by value, as
 * its array mirror) and a SUM every one of whose variants crosses (as a
 * tagged union of variant pointers).
 *
 * What does not, each BY NAME so the author reads why (a `@nocopy` struct among
 * them: a host could pass one value twice): a nested
 * `List[List[T]]` (no by-value mirror for the inner list yet); the kinds
 * ruled out of the
 * epic (Dict/Set, Array/Tensor, Tuple, protocol, function value,
 * refinement type — a refinement's invariant would have to be re-checked on
 * every input); an engine-owned handle (Chan/File/Socket); a generic struct
 * (no one C layout); an `@extern` struct (opaque or C-record — the C side owns
 * its layout already).
 *
 * THE FIELD PATH. @p path accumulates `Type.field.field` as the walk descends,
 * so a refusal three structs down names the field that caused it rather than
 * the parameter that merely reaches it. On a refusal the path is left at the
 * offending field (the caller prints it); on admission each level restores
 * it. The refinement test comes FIRST: a refined type keeps its base's kind
 * (`type Pos = int where …` is TY_INT with `refine` set), so a kind switch
 * alone would admit it.
 *
 * MIRRORED BY THE C BACKEND's struct_decl_boundary_copyable, which the emitter
 * cross-checks at `--emit-lib` time with a cg_fail that names the task — a
 * drift between the two predicates is loud there, never a silent miscompile
 * (the shared-predicate posture). Field types are resolved through
 * tc_field_type, which resolves them in the DECLARING module's scope — an
 * imported struct's fields name types the importer never wrote. */
static const char *
export_type_refusal(tc_t *tc, type_t t, const velo_ast_node_t **stack,
                    int depth, char *path, size_t pathcap, size_t *pathn,
                    const velo_ast_node_t **bad)
{
    if (t.refine != NULL) {
        return "a refinement type (DEC-X-13)";
    }
    switch (t.kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_STRING:
    case TY_BYTES:
        return NULL;
    case TY_ENUM: {
        /* member values span the full 64-bit int range, but the
         * boundary mirrors an enum as a C `enum`, whose constants are `int`.
         * Refused BY NAME until a wide mirror (int64_t constants) is
         * designed (the diagnostic buffer is 160 bytes: keep the reason
         * short, member first). Thread-local: the reason is a `const char *`
         * the caller prints once, immediately. */
        static _Thread_local char wide_why[256];
        const velo_ast_node_t *wm = velo_ast_enum_wide_member(t.sdecl);
        if (wm == NULL) {
            return NULL;
        }
        snprintf(wide_why, sizeof wide_why,
                 "enum member '%.*s' = %lld needs >32 bits (C enum mirror)",
                 (int)wm->text_len, wm->text, (long long)wm->ival);
        return wide_why;
    }
    case TY_STRUCT: {
        const velo_ast_node_t *sd = t.sdecl;
        if (sd == NULL) {
            return "not a C boundary type";
        }
        if (velo_ast_decl_is_generic(sd)) {
            return "a generic struct (no one C layout)";
        }
        if (sd->flag) {
            return "an opaque @extern handle";
        }
        if (has_extern_attr(sd)) {
            return "an @extern C record";
        }
        if (velo_lang_meta_nocopy(sd)) {
            /* Checked before the cycle guard below, so a holder reaches it. */
            return "a @nocopy struct";
        }
        for (int k = 0; k < depth; k++) {
            if (stack[k] == sd) {
                return NULL; /* a cycle: map-threaded copies terminate */
            }
        }
        if (depth >= TC_EXPORT_MAX_STRUCT_DEPTH) {
            return "a struct nested too deeply";
        }
        stack[depth] = sd;
        for (size_t i = 0; i < sd->items.count; i++) {
            const velo_ast_node_t *f = sd->items.items[i];
            size_t saved = *pathn;
            export_path_cat(path, pathcap, pathn, ".", 1);
            export_path_cat(path, pathcap, pathn, f->text, f->text_len);
            const char *why =
                export_type_refusal(tc, tc_field_type(tc, f), stack, depth + 1,
                                    path, pathcap, pathn, bad);
            if (why != NULL) {
                if (*bad == NULL) {
                    *bad = f; /* the deepest refused field names itself */
                }
                return why;
            }
            *pathn = saved;
            if (saved + 4 <= pathcap) {
                path[saved] = '\0';
            }
            /* else: a sibling already truncated the path with `...`; a cut at
             * `saved` would leave a partial `..`, so the marker stays. */
        }
        return NULL;
    }
    case TY_LIST: {
        /* A `List[T]` crosses iff its ELEMENT does,
         * by this same rule — with one element named for what it is rather
         * than by its own reason: a nested list (`List[List[T]]`, which S3
         * spells no by-value mirror for). Anything else the element refuses
         * with its own reason (`a Dict/Set`, `a char (not yet)`,
         * …), and a struct OR sum element (S4) is walked like a struct or sum
         * field — the path grows `[]` for the element step when it already
         * names a struct (`Bag.items[].tags`, `Bag.items[]<Rect>.tags`), and
         * starts at the element's own name when the list is the parameter
         * itself (`Point.tags`, `Shape<Rect>.tags`). */
        const type_t *et = t.elem;
        if (et == NULL) {
            return "not a C boundary type";
        }
        if (et->refine == NULL && et->kind == TY_LIST) {
            return "a nested List (not yet)";
        }
        size_t saved = *pathn;
        if ((et->kind == TY_STRUCT || et->kind == TY_SUM) &&
            et->sdecl != NULL) {
            /* A SUM element takes the same element step a
             * struct element does (`Bag.items[]<Circle>.r`; `Shape<Circle>.r`
             * when the list is the parameter itself) — the sum arm below
             * appends its own `<Variant>` step. */
            if (*pathn == 0) {
                export_path_cat(path, pathcap, pathn, et->sdecl->text,
                                et->sdecl->text_len);
            } else {
                export_path_cat(path, pathcap, pathn, "[]", 2);
            }
        }
        const char *why = export_type_refusal(tc, *et, stack, depth, path,
                                              pathcap, pathn, bad);
        if (why != NULL) {
            return why;
        }
        *pathn = saved;
        if (saved + 4 <= pathcap) {
            path[saved] = '\0';
        }
        return NULL;
    }
    case TY_SUM: {
        /* A SUM `type X = A | B` crosses iff EVERY
         * variant struct does, by this same rule: the mirror is a tagged
         * union of pointers to the variants' mirrors, and the generated
         * converters dispatch on the tag into the variants' own. The SUM_DECL
         * itself goes on the path stack (ONE frame, not one per variant), so
         * a recursive sum (`Expr -> Binary.lhs: Expr`) terminates here
         * exactly as the backend's sum_decl_boundary_copyable_rec does. The
         * path grows `<Variant>` for the variant step (`Holder.v<Circle>.r`)
         * and starts at the sum's own name when the sum is the parameter
         * itself (`Shape<Circle>.r`). A variant is resolved to its struct by
         * (name, mod_id) identity — module_member_struct, the same resolver
         * the match-coverage check uses. */
        const velo_ast_node_t *sd = t.sdecl;
        if (sd == NULL || sd->kind != VELO_AST_SUM_DECL) {
            return "not a C boundary type";
        }
        for (int k = 0; k < depth; k++) {
            if (stack[k] == sd) {
                return NULL; /* a cycle: map-threaded copies terminate */
            }
        }
        if (depth >= TC_EXPORT_MAX_STRUCT_DEPTH) {
            return "a struct nested too deeply";
        }
        stack[depth] = sd;
        size_t saved = *pathn;
        if (*pathn == 0) {
            export_path_cat(path, pathcap, pathn, sd->text, sd->text_len);
        }
        size_t base = *pathn;
        for (size_t i = 0; i < sd->items.count; i++) {
            const velo_ast_node_t *v = sd->items.items[i];
            const velo_ast_node_t *vs =
                module_member_struct(tc, (int)v->mod_id, v->text, v->text_len);
            if (vs == NULL) {
                return "not a C boundary type";
            }
            type_t vt = {.kind = TY_STRUCT, .sdecl = vs};
            *pathn = base;
            if (base + 4 <= pathcap) {
                path[base] = '\0';
            }
            export_path_cat(path, pathcap, pathn, "<", 1);
            export_path_cat(path, pathcap, pathn, v->text, v->text_len);
            export_path_cat(path, pathcap, pathn, ">", 1);
            const char *why = export_type_refusal(tc, vt, stack, depth + 1,
                                                  path, pathcap, pathn, bad);
            if (why != NULL) {
                return why;
            }
        }
        *pathn = saved;
        if (saved + 4 <= pathcap) {
            path[saved] = '\0';
        }
        return NULL;
    }
    case TY_PROTOCOL:
        return "a protocol (export a sum type)";
    case TY_DICT:
    case TY_SET:
        return "a Dict/Set (DEC-X-13)";
    case TY_ARRAY:
        return "an Array (DEC-X-13)";
    case TY_TUPLE:
        return "a Tuple (DEC-X-13)";
    case TY_FUNC:
        return "a function value (DEC-X-13)";
    case TY_CHAN:
    case TY_FILE:
    case TY_SOCKET:
        return "an engine-owned handle";
    case TY_CHAR:
        return "a char (not yet)";
    case TY_NONE:
        return "None is a return, not a value";
    default:
        return "not a C boundary type";
    }
}

/* Refuse the `@export` task @p task's parameter @p param (or, with @p param
 * NULL, its return) whose resolved type @p t cannot cross, naming the reason
 * and — when the refused type sits in a struct FIELD — the field path to it.
 * Returns false when the type crosses (nothing reported). */
static bool
export_type_refused(tc_t *tc, const velo_ast_node_t *task,
                    const velo_ast_node_t *param, const velo_ast_node_t *ann,
                    type_t t)
{
    const velo_ast_node_t *stack[TC_EXPORT_MAX_STRUCT_DEPTH];
    char path[TC_EXPORT_PATH_MAX];
    size_t pathn = 0;
    path[0] = '\0';
    if (t.kind == TY_STRUCT && t.sdecl != NULL) {
        export_path_cat(path, sizeof path, &pathn, t.sdecl->text,
                        t.sdecl->text_len);
    }
    const velo_ast_node_t *field = NULL;
    const char *why =
        export_type_refusal(tc, t, stack, 0, path, sizeof path, &pathn, &field);
    if (why == NULL) {
        return false;
    }
    /* The spelled type is capped at TC_EXPORT_TYPE_MAX in BOTH arms (review
     * finding: S1's 40-byte spelling plus the appended reason overflowed
     * VELO_LANG_EVAL_ERROR_MAX on a long annotation and cut the REASON —
     * `… — a Dict/Set — out of scop`). */
    char spelled[TC_EXPORT_TYPE_MAX];
    if (field != NULL) {
        /* A FIELD was refused: `parameter 'p': Point.tags is List[str] — …`.
         * The type is the field's own annotation, spelled short so the path
         * has room. */
        char fspelled[TC_EXPORT_TYPE_MAX];
        annotation_spell(field->a, fspelled, sizeof fspelled);
        if (param != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                    "'@export' task '%.*s': parameter '%.*s': %s is %s — %s",
                    (int)task->text_len, task->text, (int)param->text_len,
                    param->text, path, fspelled, why);
        } else {
            annotation_spell(ann, spelled, sizeof spelled);
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "'@export' task '%.*s' returns '%s': %s is %s — %s",
                    (int)task->text_len, task->text, spelled, path, fspelled,
                    why);
        }
        return true;
    }
    /* The parameter's / return's OWN type was refused — the S1 message shape,
     * with the reason appended. 82 fixed bytes + 23 spelled + a reason of at
     * most 34 leaves ~20 for the task and parameter names before the 160-byte
     * cap cuts the tail; a longer annotation is truncated with `...`, never
     * the rule text, for ordinary names. */
    annotation_spell(ann, spelled, sizeof spelled);
    if (param != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                "'@export' task '%.*s': parameter '%.*s' has type '%s', which "
                "cannot cross the C boundary — %s",
                (int)task->text_len, task->text, (int)param->text_len,
                param->text, spelled, why);
    } else {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@export' task '%.*s' returns '%s', which cannot cross the C "
                "boundary — %s",
                (int)task->text_len, task->text, spelled, why);
    }
    return true;
}

/* Validate an `@export` task's SHAPE (EMB1) — everything about it that the
 * type environment can answer, which is everything but "does it lower to a
 * plain C symbol". That last one is asynchrony, which only the C backend
 * knows, so the `--emit-lib` gate owns it (codegen.c's export_task_ok).
 *
 * Raised in the CHECKER rather than in `--emit-lib` on purpose, and it is the
 * `@extern` precedent: a declaration whose signature cannot cross a C boundary
 * is wrong in the program, not wrong in one invocation of one backend. So
 * `velo prog.velo` refuses it too, and both backends agree about which
 * programs exist — the invariant the shared checker is for.
 */
void
check_export_task(tc_t *tc, const velo_ast_node_t *task)
{
    if (!velo_lang_meta_is_export(task)) {
        return;
    }
    /* An `@extern`/`@native` task IS already a C function; re-exporting one
     * would emit a wrapper around a symbol the host can call directly. Refused
     * rather than ignored, so the attribute never reads as doing something. */
    if (task->b == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@export' cannot apply to the body-less task '%.*s': its "
                "implementation is already C, so a C host calls it directly",
                (int)task->text_len, task->text);
        return;
    }
    if (velo_ast_decl_is_generic(task)) {
        /* Each instantiation is a separate clone with a separate C symbol, so
         * "the exported function" names none of them. Exporting a named
         * INSTANTIATION is the follow-up this refusal records. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@export' task '%.*s' cannot be generic: each instantiation "
                "is a separate C function, so there is no one symbol to "
                "export",
                (int)task->text_len, task->text);
        return;
    }
    if (task->a == NULL) {
        /* The generated header IS the ABI, so the return type has to be
         * written down rather than inferred: an inferred one would move the
         * host's declaration when the body changed. */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@export' task '%.*s' needs an explicit return type: the "
                "generated header declares it to C",
                (int)task->text_len, task->text);
        return;
    }
    for (size_t p = 0; p < task->items.count && !tc->failed; p++) {
        const velo_ast_node_t *param = task->items.items[p];
        if (param->aux != VELO_AST_PARAM_NORMAL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                    "'@export' task '%.*s' cannot take '%s': a C function has "
                    "no such parameter",
                    (int)task->text_len, task->text,
                    param->aux == VELO_AST_PARAM_VARARG ? "*args" : "**kwargs");
            return;
        }
        /* What may cross: a C scalar BY VALUE, a
         * `str`/`bytes` BY REFERENCE through the caller's result arena
         * (velo_export_str_t, cgexport.h), an enum, or a non-generic struct
         * whose every field crosses (export_type_refusal, recursive). `None`
         * is a return, not a parameter. Everything else is refused BY NAME —
         * the parameter, its type, the reason, and for a struct the FIELD PATH
         * to the offending field — so the author reads what was refused, not
         * merely where. The scalar/text fast path keeps S1's exact admission
         * for the shapes it admitted. */
        if (export_text_ok(param->a) || export_scalar_ok(param->a, false)) {
            continue;
        }
        if (export_type_refused(tc, task, param, param->a,
                                ty_from_annotation(tc, param->a))) {
            return;
        }
    }
    if (tc->failed) {
        return;
    }
    if (export_text_ok(task->a) || export_scalar_ok(task->a, true)) {
        return;
    }
    if (task->a->kind == VELO_AST_ERRUNION_TYPE) {
        /* `-> T ! E` has no name to spell (the node is the union, its `a` the
         * ok type), and it has its own answer: a RUNTIME fault already reaches
         * the host through the error out-parameter, so the honest C shape for
         * a fallible task is a plain return plus that channel (DEC-X-13). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@export' task '%.*s' returns a fallible `T ! E` result, "
                "which does not cross the C boundary — return the plain T; a "
                "fault reaches the host through the error out-parameter",
                (int)task->text_len, task->text);
        return;
    }
    (void)export_type_refused(tc, task, NULL, task->a,
                              ty_from_annotation(tc, task->a));
}

void
check_extern_task(tc_t *tc, const velo_ast_node_t *task, const tc_sig_t *sig)
{
    /* The extern descriptor's fixed-size tables hold at most this many params
     * (build_task_sig's TC_MAX_PARAMS already enforces it, but state the extern
     * bound explicitly so the marshaller's arrays are never overrun). */
    /* The C arity, not the decl arity: an Emit parameter EXPANDS to two
     * C slots (the stub fn + its envelope), and bounding only the decl
     * count let a 16-param declaration with an Emit type-check while
     * the desc builder silently dropped the envelope slot — the C
     * callee then read a garbage user_data (review Blocker, ASan SEGV
     * inside the stub). The builder's own skip is a hard failure now
     * too (the belt), but the contract belongs here, with a message. */
    int extern_c_arity = sig->nparams;
    /* An `Array[U8]` is COUNTED (two C slots) only beside `array_len=`;
     * without it, like every other `Array[T]`, it is one by-address slot.
     * The meta is read again below with its diagnostics. */
    velo_lang_meta_extern_t aext;
    const bool counted_u8_buf =
        velo_lang_meta_extern(task, &aext, NULL) == VELO_SUCCESS &&
        aext.array_len != NULL;
    for (size_t q = 0; q < task->items.count; q++) {
        /* A constant DEFAULT outside its width warns here, once. */
        tc_extern_const_narrowing(tc, task->items.items[q],
                                  task->items.items[q]->b);
        extern_c_arity +=
            velo_lang_extern_emit_type(task->items.items[q]->a, NULL);
        /* T-CAP c: a `List[u8]` parameter ALSO occupies TWO C slots — the
         * array pointer plus the length array_len= auto-supplies, which
         * consumes no velo argument of its own (the mirror of Emit[T]'s
         * envelope slot). */
        if (velo_lang_extern_u8_array_type(task->items.items[q]->a) ||
            (counted_u8_buf &&
             velo_lang_extern_u8_buf_type(task->items.items[q]->a))) {
            extern_c_arity++;
        }
    }
    if (extern_c_arity > VELO_EXTERN_MAX_PARAMS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@extern' '%.*s' exceeds the %d C-parameter limit: an "
                "'Emit[T]' parameter or a 'List[u8]'/'Array[U8]' "
                "(array_len=) parameter "
                "occupies TWO C slots (the callback and its user_data, or "
                "the array and its auto-supplied length)",
                (int)task->text_len, task->text, VELO_EXTERN_MAX_PARAMS);
        return;
    }
    if (sig->nparams > VELO_EXTERN_MAX_PARAMS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "an '@extern' function has at most %d parameters",
                VELO_EXTERN_MAX_PARAMS);
        return;
    }
    velo_lang_meta_extern_t ext;
    velo_lang_eval_diag_t d = {0};
    if (velo_lang_meta_extern(task, &ext, &d) != VELO_SUCCESS) {
        tc_fail(tc, d.error, task, "%s", d.msg);
        return;
    }
    if (velo_ast_decl_is_generic(task)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "an '@extern' function cannot be generic");
        return;
    }
    if (task->a == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "an '@extern' function needs an explicit return type "
                "(use '-> None' for a void C function)");
        return;
    }
    /* A refinement / alias of a scalar names no C width:
     * every plain parameter and the C return must spell its boundary type.
     * The shaped parameters (Out[T] -- its T is checked at the sig build --,
     * Emit[T], the counted buffers) are not plain. */
    for (int p = 0; p < sig->nparams && (size_t)p < task->items.count; p++) {
        const velo_ast_node_t *param = task->items.items[p];
        if (velo_lang_extern_out_type(param->a, NULL) ||
            velo_lang_extern_emit_type(param->a, NULL) ||
            velo_lang_extern_u8_array_type(param->a) ||
            velo_lang_extern_array_ptr_type(param->a, NULL)) {
            continue;
        }
        if (!extern_scalar_spelled(param->a, sig->params[p],
                                   VELO_EXTERN_POS_ARG, true)) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, param,
                "parameter '%.*s': a refinement or alias of int / float "
                "/ bool / str cannot cross the '@extern' boundary -- it "
                "names no C width; declare the base type (a width "
                "i8..i64 / u8..u64 / c_long / c_ulong / f32 / f64, int, float, "
                "bool or str)",
                (int)param->text_len, param->text);
            return;
        }
    }
    if (!extern_scalar_spelled(
            task->a, sig->extern_has_outs ? sig->extern_c_ret : sig->ret,
            VELO_EXTERN_POS_RET, true)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "the return type of '@extern' function '%.*s' is a "
                "refinement or alias of int / float / bool / str, which names "
                "no C width; declare the base type",
                (int)task->text_len, task->text);
        return;
    }
    if (ext.coroutine) {
        check_coroutine_extern_task(tc, task, sig);
        return;
    }
    /* T-CAP c: array_len= couples EXACTLY ONE `List[u8]` parameter to an
     * auto-computed length argument the declaration omits entirely (the
     * length is the list's own count) — checked together because each
     * needs the other: array_len= alone names nothing to couple to, and a
     * `List[u8]` parameter with no array_len= has no way to supply the C
     * function's length argument (and would otherwise fall through to the
     * ordinary "not a boundary type" refusal below, which is correct but
     * would name the wrong reason). */
    {
        int narrays = 0;
        for (size_t p = 0; p < task->items.count; p++) {
            /* BOTH counted shapes share this one rule and this one count
             * (G16 capability 2): a read-only `List[u8]`
             * (T-CAP c) and a writable `Array[U8]` differ in what crosses,
             * not in how the length is supplied, so a declaration may carry
             * exactly one of EITHER -- never one of each, which is what
             * counting them together says. */
            if (velo_lang_extern_u8_array_type(task->items.items[p]->a) ||
                (ext.array_len != NULL &&
                 velo_lang_extern_u8_buf_type(task->items.items[p]->a))) {
                narrays++;
            }
        }
        if (ext.array_len != NULL && narrays == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "'@extern' array_len= requires a 'List[u8]' or "
                    "'Array[U8]' parameter to couple the length to");
            return;
        }
        if (ext.array_len != NULL && narrays > 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "'@extern' array_len= supports only one counted array "
                    "parameter per declaration");
            return;
        }
        if (ext.array_len == NULL && narrays > 0) {
            /* Only a `List[u8]` can reach here: without `array_len=` an
             * `Array[U8]` is the uncounted by-address shape,
             * which the count above leaves out. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "a 'List[u8]' '@extern' parameter needs "
                    "array_len=\"...\" naming the C function's coupled "
                    "length parameter");
            return;
        }
    }
    /* T-CAP b + runtime=: a List[str] argument's bytes are BORROWED
     * from the caller's pools, and a dispatched caller may abandon at a
     * Domain deadline and unwind them under the tier thread (the free=
     * borrow lesson). A checker error HERE, like its neighbours — the
     * marshal-time refusal stays as the belt (review SF3: a runtime
     * error for a declaration-level contradiction dies mid-run).
     *
     * This ALSO covers T-CAP c's `List[u8]` (array_len=): its buffer is
     * a fresh COPY rather than a borrow, so it would in principle be
     * dispatch-safe, but nothing has proven that path yet — the blanket
     * refusal here is conservative-safe (decline-don't-misbind) for
     * every List kind alike, not merely the borrowed one the comment
     * above is about. */
    if (ext.runtime != VELO_LANG_EXTERN_RT_INLINE) {
        for (int p = 0; p < sig->nparams && !tc->failed; p++) {
            if (sig->params[p].kind == TY_LIST) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                        "a List[...] argument cannot cross a runtime= "
                        "dispatch yet (a dispatched caller may abandon "
                        "and unwind the pools the argument rides)");
                return;
            }
        }
        /* a writable Array[U8] crosses as a pointer INTO the
         * run's own array storage (extern_ffi.c, VELO_EXTERN_U8_BUF); a
         * dispatched job (a noreturn loop that keeps the buffer, a complex
         * call whose caller gave up at a deadline) can write it after the
         * run freed it. The marshal arm refuses too, as the belt. */
        for (size_t p = 0; p < task->items.count && !tc->failed; p++) {
            /* Every by-address `Array[T]` (the U8 rule
             * extends to every dtype): the same lifetime, the same refusal. */
            if (velo_lang_extern_array_ptr_type(task->items.items[p]->a,
                                                NULL)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                        "a writable 'Array' argument cannot cross a "
                        "runtime= dispatch: the job outlives the caller's "
                        "buffer and would write it after it is freed");
                return;
            }
        }
    }
    /* Emit[T] (GI 7a): its structural rules, before the generic
     * boundary loop can misname its derived pair type. */
    {
        int nemits = 0;
        for (size_t q = 0; q < task->items.count; q++) {
            if (velo_lang_extern_emit_type(task->items.items[q]->a, NULL)) {
                nemits++;
            }
        }
        if (nemits > 0 && !tc->failed) {
            if (ext.runtime != VELO_LANG_EXTERN_RT_INLINE) {
                /* The envelope is run-owned and the registration is made
                 * on the caller's scheduler thread — a dispatched marshal
                 * runs where no run context exists. The marshal's NULL-ctx
                 * refusal stays as the belt. */
                tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                        "an 'Emit[T]' callback cannot cross a runtime= "
                        "dispatch: its registration belongs to the calling "
                        "run's scheduler");
                return;
            }
            if (nemits > 1) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                        "one 'Emit[T]' parameter per '@extern' declaration "
                        "for now");
                return;
            }
            if (sig->extern_has_outs) {
                /* The desc's C-arg cursor diverges from the decl position
                 * past an Emit; keeping Out out of the same declaration is
                 * what bounds that divergence to one slot (the compiler's
                 * ci comment names this rule). */
                tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                        "'Emit[T]' and 'Out[T]' cannot share an '@extern' "
                        "declaration yet");
                return;
            }
        }
    }
    if (ext.runtime == VELO_LANG_EXTERN_RT_NORETURN) {
        /* Mirrors check_coroutine_extern_task's two rules, for the same
         * reason: the C function NEVER RETURNS, so a return value — and an
         * Out[T] fill — is unreachable by construction. The velo-side call
         * completes immediately and yields None. Out first,
         * like the coroutine check: sig->ret is the REWRITTEN shape, and
         * an Out would otherwise hijack this diagnostic. */
        if (sig->extern_has_outs) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "a runtime=\"noreturn\" '@extern' never returns, so it "
                    "cannot carry an 'Out[T]' parameter (its fill would "
                    "never become observable)");
            return;
        }
        if (sig->ret.kind != TY_NONE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "a runtime=\"noreturn\" '@extern' returns None: a value "
                    "from a function that never returns is unreachable by "
                    "construction");
            return;
        }
    }
    for (int p = 0; p < sig->nparams && !tc->failed; p++) {
        if ((size_t)p < task->items.count &&
            velo_lang_extern_emit_type(task->items.items[p]->a, NULL)) {
            continue; /* the derived (Chan[T], T) pair — validated at the
                         sig build, and deliberately not a boundary type */
        }
        if ((size_t)p < task->items.count &&
            velo_lang_extern_array_ptr_type(task->items.items[p]->a, NULL)) {
            continue; /* G16 capability 2: a WRITABLE
                         `Array[U8]`. Bypassed for the same reason the
                         `List[u8]` arm just below is -- the pairing with
                         array_len= was validated above, and
                         extern_param_boundary_ok would see only a TY_ARRAY
                         it must (and does) keep refusing in every other
                         shape (`Array[F32]`, `Tensor[...]`). */
        }
        if ((size_t)p < task->items.count &&
            velo_lang_extern_u8_array_type(task->items.items[p]->a)) {
            continue; /* T-CAP c: the pairing with array_len= (arity, and
                         that it is the signature's ONE such parameter) was
                         already validated above; extern_param_boundary_ok
                         has no annotation to tell this apart from a plain
                         `List[int]` (still correctly refused) so this
                         check bypasses it directly, the same way the
                         Emit[T] arm just above bypasses it for its own
                         derived, non-boundary shape. */
        }
        if ((size_t)p < task->items.count &&
            extern_dotted_native_struct(task->items.items[p]->a,
                                        sig->params[p])) {
            const velo_ast_node_t *param = task->items.items[p];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                    "parameter '%.*s': a native '@extern' struct named "
                    "through its module ('%.*s.%.*s') is not supported -- "
                    "import it by name ('from %.*s import %.*s')",
                    (int)param->text_len, param->text,
                    (int)param->a->a->text_len, param->a->a->text,
                    (int)param->a->text_len, param->a->text,
                    (int)param->a->a->text_len, param->a->a->text,
                    (int)param->a->text_len, param->a->text);
            return;
        }
        if (sig->params[p].kind == TY_ARRAY) {
            /* An array the by-address shape does not spell: a
             * rank > 1 Tensor, or a fixed-length `Array[T, N]` declaration.
             * Named, rather than the generic list below. */
            const velo_ast_node_t *param = task->items.items[p];
            tc_fail(tc, VELO_ERROR_LANG_TYPE, param,
                    "parameter '%.*s': an '@extern' array is 'Array[T]' "
                    "(rank 1, by address; an 'Array[T, N]' argument passes "
                    "there); a Tensor cannot cross",
                    (int)param->text_len, param->text);
            return;
        }
        if (!extern_param_boundary_ok(sig->params[p])) {
            const velo_ast_node_t *param = task->items.items[p];
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, param,
                "parameter '%.*s' is not an '@extern' boundary type: an "
                "extern function takes int / float / bool, a fixed-width "
                "type (i8..i64 / u8..u64 / c_long / c_ulong / f32 / f64), str, "
                "List[str], "
                "List[u8] (paired with array_len=), Array[T] (by "
                "address), an opaque '@extern' handle, or None",
                (int)param->text_len, param->text);
            return;
        }
    }
    /* The C function's OWN return, not sig->ret — with `Out[T]` parameters the
     * latter is the velo-facing tuple this signature was rewritten to, which is
     * not what crosses the boundary and would be rejected here. */
    type_t cret = sig->extern_has_outs ? sig->extern_c_ret : sig->ret;
    /* free= (T-CAP a): only a `str` C RETURN has transfer-full semantics
     * the copying wrapper can honour in v1 — a scalar needs no free, a
     * handle's lifetime is the refcount arc's, and None has no result.
     * Tested against CRET, not sig->ret (review: an outs-carrying
     * extern skipped the rule entirely, accepting a free= that was a
     * silent no-op — a declaration reading as an ownership claim while
     * releasing nothing). Checked HERE because meta.c has no signature
     * (the @typeof split). */
    if (ext.emit_cast != NULL) {
        bool has_emit = false;
        for (size_t q = 0; q < task->items.count; q++) {
            if (velo_lang_extern_emit_type(task->items.items[q]->a, NULL)) {
                has_emit = true;
                break;
            }
        }
        if (!has_emit) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                    "'@extern' emit_cast= names the C type of an Emit "
                    "callback slot — '%.*s' has no Emit parameter",
                    (int)task->text_len, task->text);
            return;
        }
    }
    if (ext.free_fn != NULL && cret.kind != TY_STRING) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@extern' free= releases a transfer-full str RETURN — "
                "'%.*s' does not return str",
                (int)task->text_len, task->text);
        return;
    }
    if (!tc->failed && extern_dotted_native_struct(task->a, cret)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, task,
                "'@extern' function '%.*s' returns a native '@extern' struct "
                "named through its module ('%.*s.%.*s'), which is not "
                "supported -- import it by name ('from %.*s import %.*s')",
                (int)task->text_len, task->text, (int)task->a->a->text_len,
                task->a->a->text, (int)task->a->text_len, task->a->text,
                (int)task->a->a->text_len, task->a->a->text,
                (int)task->a->text_len, task->a->text);
        return;
    }
    if (!tc->failed && !extern_boundary_ok(cret)) {
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, task,
            "the return type of '@extern' function '%.*s' is not a boundary "
            "type: int / float / bool, a fixed-width type (i8..i64 / u8..u64 "
            "/ c_long / c_ulong / f32 / f64), str, an opaque '@extern' handle, "
            "a native '@extern' struct (returned by value), or None",
            (int)task->text_len, task->text);
    }
}

/* The entry task `main` must return a value that fits its own 64 bits and can
 * ESCAPE to the host — the top-level runner (VM) / host driver (codegen) reads
 * a single result off the finished task, whose per-run arena is then freed.
 * Only a by-VALUE scalar does: int / float / bool / char / an enum (its integer
 * value) / None. Every BY-REFERENCE kind is a pointer into that freed arena and
 * cannot legitimately escape, so `main` returning one is a compile-time error —
 * both backends re-check through this checker, so this is where they agree.
 * That covers the never-None compounds (string / container / channel / range /
 * file / socket / func) AND the nullable struct-family (struct / protocol /
 * sum): even though a nullable value MAY be None, a `main() -> Node` that only
 * ever returns None should say `-> None`, and one that returns an actual struct
 * is a footgun (a heap pointer as a process result). Forbidding the declared
 * TYPE — not the runtime value — keeps the rule static and uniform.
 *
 * TY_ERRUNION (`-> T ! E`) is not a blanket refusal: the
 * driver is main's one and only caller, and it CAN handle an error half —
 * it renders the returned error struct (its `__str__`, else the opaque
 * `#<Name>` form) to stderr and exits nonzero, doing so BEFORE the per-run
 * pool that backs the struct is freed (both backends; see vm.c's
 * lang_vm_render_main_error and codegen.c's emit_main_error_render). So a
 * fallible main's OWN escape rule is about its OK HALF alone — recurse into
 * `elem` and apply the very same by-value-scalar test. The error struct
 * itself is exempt from this test (it is EXPECTED to be pool-owned; the
 * driver's render-before-teardown is what makes that safe), which is why the
 * recursion asks only about `elem`, never about the union as a whole. A
 * `NULL` elem (an unresolved/error type) is treated as escaping — the
 * conservative answer, and unreachable for a program that reaches this rule
 * with no other error already latched.
 *
 * The VM's value-based result_borrows_pool (vm.c) is NOT dead: it still guards
 * a NON-`main` entry (a REPL / embedding that runs some other task as the
 * top-level), which this checker rule does not constrain. TY_ANY / TY_VAR
 * residue is left alone (not rejected) — the default case. */
bool
main_return_cannot_escape(type_t t)
{
    if (t.kind == TY_ERRUNION) {
        return t.elem == NULL || main_return_cannot_escape(*t.elem);
    }
    switch (t.kind) {
    case TY_STRING:
    case TY_BYTES: /* the same arena pointer as a str: MEASURED
                    * before this arm, `main() -> bytes` passed the checker,
                    * the VM refused it at run time ("unsupported result
                    * kind") and the C backend emitted a pointer-to-int
                    * assignment that did not compile — the gate/emitter
                    * drift class this rule exists to close. */
    case TY_LIST:
    case TY_TUPLE:
    case TY_DICT:
    case TY_SET:
    case TY_CHAN:
    case TY_RANGE:
    case TY_FILE:
    case TY_SOCKET:
    case TY_FUNC:
    case TY_FUTURE:
    case TY_STRUCT:
    case TY_PROTOCOL:
    case TY_SUM:
    case TY_ARRAY:
    case TY_OPTIONAL: /* its presence has no single escaping scalar */
        return true;
    default:
        return false;
    }
}
