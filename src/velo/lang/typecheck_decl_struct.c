/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_decl_struct.c
 * @brief Checker: struct and method declarations.
 *
 * `@extern` and native-extern structs, the dunder contract table, struct
 * fields and alignment, and check_method / check_method_body.
 */

#include <stdbool.h>
#include <string.h>

#include "velo/lang/extern_abi.h" /* the POS bits (extern_scalar_spelled) */
#include "velo/lang/extern_ffi.h" /* fixed-width @extern boundary types */
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_decl_internal.h"
#include "velo/lang/typecheck_frozen.h"
#include "velo/lang/typecheck_internal.h"

/* Check a body-less `@extern` struct — an opaque handle to a C type. It has no
 * fields (nothing to validate or record), so this only enforces its `@extern`
 * keys, that it carries no `@derive` (there are no fields to derive from), and
 * that it is not generic (an opaque handle is one concrete C type). It is
 * registered as a nominal type in Pass 0 like any struct, so it can be named.
 */
static void
check_extern_struct(tc_t *tc, const velo_ast_node_t *sd)
{
    uint32_t derives = 0;
    velo_lang_eval_diag_t dd = {0};
    if (velo_lang_meta_derives(sd, &derives, &dd) != VELO_SUCCESS) {
        tc_fail(tc, dd.error, sd, "%s", dd.msg);
        return;
    }
    if (derives != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "cannot '@derive' on an '@extern' handle — its fields (if "
                "any) are read-only C-side views, not velo values to derive "
                "from");
        return;
    }
    velo_lang_meta_extern_t ext;
    velo_lang_eval_diag_t de = {0};
    if (velo_lang_meta_extern(sd, &ext, &de) != VELO_SUCCESS) {
        tc_fail(tc, de.error, sd, "%s", de.msg);
        return;
    }
    if (velo_ast_decl_is_generic(sd)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "an opaque '@extern' handle cannot be generic");
        return;
    }
    if (sd->items.count == 0) {
        return; /* a body-less opaque handle — nothing more to check */
    }
    /* A bodied handle is a VIEW (the entry normalizer set its flag from the
     * starred `name=`): its fields are READ-ONLY views through the pointer,
     * each field name equal to its C member name. Validate the shape here;
     * the ATTR arm resolves reads and the ASSIGN arm refuses writes. */
    size_t nstars = 0;
    for (uint32_t i = 0; i < ext.name_len; i++) {
        nstars += ext.name[i] == '*';
    }
    if (nstars != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "'@extern' view '%.*s': a view through '%.*s' is not "
                "supported — one '*' only (the view reads the pointee's "
                "members)",
                (int)sd->text_len, sd->text, (int)ext.name_len - 2,
                ext.name + 1);
        return;
    }
    if (sd->b != NULL && sd->b->items.count > 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "an '@extern' view is a window onto a C struct and cannot "
                "have methods");
        return;
    }
    if (sd->items.count > VELO_EXTERN_MAX_FIELDS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "an '@extern' view has at most %d fields",
                VELO_EXTERN_MAX_FIELDS);
        return;
    }
    tc->tparam_scope = NULL; /* non-generic */
    /* Near-twin of check_native_extern_struct's loop, DELIBERATELY not
     * shared: the rules differ where it matters. A view field must name
     * the C member's EXACT width — a plain `int`/`float` is refused,
     * because velo has no C prototype here to force a conversion: the VM
     * would read the modelled 8 bytes while the C backend reads the real
     * member, a silent divergence (review-planted: `pw_uid: int` over
     * uid_t read 4294967297000 on the VM, 1000 natively). The native
     * (transparent) struct refuses a plain int/float too
     * (D3); it differs in what else it admits (no `str`). */
    for (size_t f = 0; f < sd->items.count && !tc->failed; f++) {
        const velo_ast_node_t *field = sd->items.items[f];
        type_t ft;
        if (!extern_fixed_width_type(field->a, &ft)) {
            ft = ty_from_annotation(tc, field->a);
        }
        /* A row admitting FIELD, by its NAME (the POS column:
         * `float` is an alias, naming no member width), or `str` by
         * its SPELLING: a refinement of str has the
         * kind but not the view's `const char *` member shape both backends
         * read by name -- refused like a plain int/float. */
        bool admitted =
            (ft.kind == TY_INT || ft.kind == TY_FLOAT || ft.kind == TY_BOOL ||
             ft.kind == TY_STRING) &&
            extern_scalar_spelled(field->a, ft, VELO_EXTERN_POS_FIELD, false);
        if (!tc->failed && !admitted) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, field,
                "field '%.*s' of '@extern' view '%.*s' must be a "
                "fixed-width type (i8..i64 / u8..u64 / c_long / c_ulong / f32 "
                "/ f64) or "
                "'str' — a plain int/float does not name the C member's "
                "width, and the two backends would read different bytes",
                (int)field->text_len, field->text, (int)sd->text_len, sd->text);
        }
        record_node_type(tc, field, ft);
        if (!tc->failed &&
            field_index(sd, field->text, field->text_len) != (int)f) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, field,
                    "duplicate field '%.*s' in struct '%.*s'",
                    (int)field->text_len, field->text, (int)sd->text_len,
                    sd->text);
        }
    }
}

/* Does @p decl carry an `@extern` decorator? A bodied struct with one is a
 * NATIVE (transparent) extern struct; without one it is an ordinary struct. */
bool
has_extern_attr(const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < decl->metas.count; i++) {
        const velo_ast_node_t *m = decl->metas.items[i];
        if (m->text_len == 6 && strncmp(m->text, "extern", 6) == 0) {
            return true;
        }
    }
    return false;
}

/* Check a NATIVE (transparent) `@extern` struct: a bodied struct with an
 * `@extern` decorator, mirroring a plain C record. Its `@extern` keys are
 * validated (header + name, no lib), it must be non-generic and method-less and
 * carry no `@derive`, and EVERY field must be a fixed-width type (i8..i64 /
 * u8..u64 / c_long / c_ulong / f32 / f64), recorded as its velo-facing int /
 * float -- a plain int / float names no C width and is refused
 * (D3).
 * It reuses the ordinary struct value + field opcodes; the C layout lives only
 * at the extern-call boundary (a later slice) and in the C backend. */
static void
check_native_extern_struct(tc_t *tc, const velo_ast_node_t *sd)
{
    uint32_t derives = 0;
    velo_lang_eval_diag_t dd = {0};
    if (velo_lang_meta_derives(sd, &derives, &dd) != VELO_SUCCESS) {
        tc_fail(tc, dd.error, sd, "%s", dd.msg);
        return;
    }
    if (derives != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "cannot '@derive' on a native '@extern' struct");
        return;
    }
    velo_lang_meta_extern_t ext;
    velo_lang_eval_diag_t de = {0};
    if (velo_lang_meta_extern(sd, &ext, &de) != VELO_SUCCESS) {
        tc_fail(tc, de.error, sd, "%s", de.msg);
        return;
    }
    if (velo_ast_decl_is_generic(sd)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "a native '@extern' struct cannot be generic");
        return;
    }
    if (sd->b != NULL && sd->b->items.count > 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "a native '@extern' struct is a plain C record and cannot have "
                "methods");
        return;
    }
    if (sd->items.count == 0) {
        tc_fail(
            tc, VELO_ERROR_LANG_TYPE, sd,
            "a native '@extern' struct needs at least one field (a body-less "
            "'@extern' struct is an opaque handle)");
        return;
    }
    /* The by-pointer marshaller lays out a fixed number of fields; refuse more
     * (else the C-side buffer would be too small for the callee's real struct).
     */
    if (sd->items.count > VELO_EXTERN_MAX_FIELDS) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "a native '@extern' struct has at most %d fields",
                VELO_EXTERN_MAX_FIELDS);
        return;
    }
    tc->tparam_scope = NULL; /* non-generic */
    for (size_t f = 0; f < sd->items.count && !tc->failed; f++) {
        const velo_ast_node_t *field = sd->items.items[f];
        type_t ft;
        if (!extern_fixed_width_type(field->a, &ft)) {
            ft = ty_from_annotation(tc, field->a);
        }
        /* A plain `int` / `float` is refused (D3,
         * DEC-569-3 (a)): it names no C member width, so the VM packed 8
         * bytes at its modelled offset while native converted per member --
         * `w: int` over an int32_t read w=3, h=0 on the VM and 15 natively.
         * The admission is the row's POS column, by NAME:
         * `int`'s row has no FIELD bit, `float` is the f64 row's ALIAS
         * (extern_fixed_width_type admits it, a field must not), and an
         * alias of int (a refinement `type I = int where ...`) names no row
         * -- the VM would classify it a HANDLE. The message quotes the
         * WRITTEN name. */
        bool admitted =
            (ft.kind == TY_INT || ft.kind == TY_FLOAT || ft.kind == TY_BOOL) &&
            extern_scalar_spelled(field->a, ft, VELO_EXTERN_POS_FIELD, false);
        bool plain = !admitted && field->a != NULL && field->a->text != NULL &&
                     field->a->a == NULL &&
                     (ft.kind == TY_INT || ft.kind == TY_FLOAT);
        if (!tc->failed && plain) {
            bool fl = ft.kind == TY_FLOAT;
            tc_fail(tc, VELO_ERROR_LANG_TYPE, field,
                    "field '%.*s' of native '@extern' struct '%.*s': "
                    "'%.*s' names no C member width -- declare one, e.g. "
                    "'%s' or '%s'",
                    (int)field->text_len, field->text, (int)sd->text_len,
                    sd->text, (int)field->a->text_len, field->a->text,
                    fl ? "f64" : "i32", fl ? "f32" : "i64");
        } else if (!tc->failed && !admitted) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, field,
                "field '%.*s' of native '@extern' struct '%.*s' must be a "
                "fixed-width type (i8..i64 / u8..u64 / c_long / c_ulong / f32 "
                "/ f64)",
                (int)field->text_len, field->text, (int)sd->text_len, sd->text);
        }
        record_node_type(tc, field, ft);
        if (!tc->failed &&
            field_index(sd, field->text, field->text_len) != (int)f) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, field,
                    "duplicate field '%.*s' in struct '%.*s'",
                    (int)field->text_len, field->text, (int)sd->text_len,
                    sd->text);
        }
    }
}

static void check_struct_align(tc_t *tc, const velo_ast_node_t *sd);

/* The STRING an enum member declares (`RED = "red"`), or NULL. ONE definition,
 * because two sites read it: the checker's str-enum rules and the synthesis
 * that turns it into the rendered literal. Spelled differently in each, the
 * checker could accept an enum whose synthesis then silently fell back to
 * rendering the identifier. */
const velo_ast_node_t *
enum_member_string(const velo_ast_node_t *mem)
{
    if (mem == NULL || mem->a == NULL || mem->a->kind != VELO_AST_STRING ||
        mem->a->text_len < 2) {
        return NULL;
    }
    return mem->a;
}

/* THE dunder table: every method name the language DISPATCHES
 * IMPLICITLY, how it is reached, and which rules key on it. method_is_dunder,
 * method_is_readonly_dunder, method_has_dunder_contract, dunder_of_binop and
 * dunder_is_dispatched (build_dunder_call's debug check) are all DERIVED from
 * these rows; adding a dunder is one row here plus its rewrite site.
 *
 * Membership rule: a dunder runs as part of whatever task rendered, compared,
 * indexed or iterated the value, so it has no task identity of its own.
 * TWO mechanisms: __str__/__eq__/__hash__ run in a task-less nested sub-VM
 * (vm_call_dunder / vm_render_struct); the rest are
 * checker-REWRITTEN into ordinary calls (build_dunder_call, the
 * __iter__/__len__ rewrites) that execute as a frame inside the CONSUMER's
 * task. Keyed on the real set rather than a `__` prefix, because `__bump` is
 * an ordinary private method that runs in its caller's task.
 *
 * Columns:
 *  - name / dispatch: the spelling and the construct that reaches it.
 *  - op: the binary operator token that rewrites to it (VELO_TOK_EOF = none).
 *  - flags:
 *      DUNDER_READONLY  may not mutate state reachable from its parameters.
 * Every row but __setitem__, whose whole job is
 *                       to mutate `self` (its dispatch demands a `mut`
 *                       receiver, DN3) and __next__, which advances it.
 *      DUNDER_ANNOTATED the narrower membership of method_is_dunder: the
 *                       return annotation is REQUIRED (excluded from the
 *                       return-inference fixpoint, and a generic struct's
 *                       unannotated one is the "annotate its return" error).
 *                       __neg__/__setitem__ are NOT annotated-required:
 *                       they have no contract check, were inferred before,
 *                       and requiring it now would reject correct programs.
 *      DUNDER_NOWAIT    may not SUSPEND, directly or through a call (*
 * tc_check_dunder_waits): the rows the language runs where nothing could resume
 * a park — a render
 *                       (`print`, `str()`, an f-string hole) or a keyed
 *                       set/dict operation. The VM runs those in a nested
 *                       sub-VM with no engine (vm.c's no_park fence: a
 *                       runtime fault), and the C backend emitted a call to
 *                       a sync function the parking method never got —
 *                       uncompilable C behind a successful --emit-c. The
 *                       rule is on the BODY, so an explicit `p.__eq__(q)`
 *                       or `==` (a frame on the VM) is held to it too: one
 *                       rule per method, whatever reaches it. */
enum {
    DUNDER_READONLY = 1,
    DUNDER_ANNOTATED = 2,
    DUNDER_NOWAIT = 4,
};

typedef struct {
    const char *name;
    const char *dispatch;
    velo_token_kind_t op;
    unsigned flags;
} dunder_row_t;

#define DUNDER_RA (DUNDER_READONLY | DUNDER_ANNOTATED)

static const dunder_row_t g_dunders[] = {
    {"__str__", "str(x), print, f-string holes", VELO_TOK_EOF,
     DUNDER_RA | DUNDER_NOWAIT},
    {"__eq__", "== / != on two of the struct", VELO_TOK_EOF,
     DUNDER_RA | DUNDER_NOWAIT},
    {"__hash__", "set element / dict key", VELO_TOK_EOF,
     DUNDER_RA | DUNDER_NOWAIT},
    {"__iter__", "for x in obj", VELO_TOK_EOF, DUNDER_RA},
    {"__next__", "for x in obj (a parking iterator)", VELO_TOK_EOF,
     DUNDER_ANNOTATED},
    {"__len__", "len(x)", VELO_TOK_EOF, DUNDER_RA},
    {"__lt__", "< and > (operand swap)", VELO_TOK_EOF, DUNDER_RA},
    {"__le__", "<= and >= (operand swap)", VELO_TOK_EOF, DUNDER_RA},
    {"__add__", "+ and +=", VELO_TOK_PLUS, DUNDER_RA},
    {"__sub__", "- and -=", VELO_TOK_MINUS, DUNDER_RA},
    {"__mul__", "* and *=", VELO_TOK_STAR, DUNDER_RA},
    {"__truediv__", "/ and /=", VELO_TOK_SLASH, DUNDER_RA},
    {"__floordiv__", "// and //=", VELO_TOK_SLASHSLASH, DUNDER_RA},
    {"__pow__", "** and **=", VELO_TOK_STARSTAR, DUNDER_RA},
    {"__mod__", "% and %=", VELO_TOK_PERCENT, DUNDER_RA},
    {"__getitem__", "obj[i]", VELO_TOK_EOF, DUNDER_RA},
    {"__contains__", "x in obj", VELO_TOK_EOF, DUNDER_RA},
    {"__neg__", "unary -x (DN3)", VELO_TOK_EOF, DUNDER_READONLY},
    {"__setitem__", "obj[i] = v (DN3)", VELO_TOK_EOF, 0},
};

static const dunder_row_t *
dunder_row(const char *name, size_t len)
{
    for (size_t i = 0; i < sizeof g_dunders / sizeof g_dunders[0]; i++) {
        size_t n = strlen(g_dunders[i].name);
        if (len == n && memcmp(name, g_dunders[i].name, n) == 0) {
            return &g_dunders[i];
        }
    }
    return NULL;
}

/* Is @p m a dunder the language dispatches implicitly (any table row)?
 * Readers: check_method (sets cur_dunder, so the set_priority and complex
 * @extern guards cover it). */
static bool
method_is_dunder(const velo_ast_node_t *m)
{
    return dunder_row(m->text, m->text_len) != NULL;
}

/* Is @p m a READ-ONLY dunder? Such a dunder may not mutate state
 * reachable from its parameters (tc_check_dunder_readonly): the VM runs
 * `__str__`/`__eq__`/`__hash__` in a sub-VM that privatises such a write
 * (copy-on-write) while native stores it in place, so a mutating dunder was a
 * silent backend divergence. Every row but `__setitem__` and `__next__`. */
bool
method_is_readonly_dunder(const velo_ast_node_t *m)
{
    const dunder_row_t *r = dunder_row(m->text, m->text_len);
    return r != NULL && (r->flags & DUNDER_READONLY) != 0;
}

/* Is @p m a NO-WAIT dunder? Its body may not suspend, through
 * a call either (tc_check_dunder_waits). The DUNDER_NOWAIT rows. */
bool
method_is_nowait_dunder(const velo_ast_node_t *m)
{
    const dunder_row_t *r = dunder_row(m->text, m->text_len);
    return r != NULL && (r->flags & DUNDER_NOWAIT) != 0;
}

/* Does @p m carry a dunder return CONTRACT — an annotation the checker
 * requires and validates (DUNDER_ANNOTATED rows)? Readers:
 * method_ret_inferable and the generic-struct "no return annotation" error.
 * Deliberately NOT method_is_dunder: `__neg__`/`__setitem__` have no such
 * contract and unannotated ones were always accepted. */
bool
method_has_dunder_contract(const velo_ast_node_t *m)
{
    const dunder_row_t *r = dunder_row(m->text, m->text_len);
    return r != NULL && (r->flags & DUNDER_ANNOTATED) != 0;
}

/* The dunder a binary operator rewrites to, or NULL (the table's `op`
 * column). The one copy behind arith_dunder_of. */
const char *
dunder_of_binop(velo_token_kind_t op)
{
    for (size_t i = 0; i < sizeof g_dunders / sizeof g_dunders[0]; i++) {
        if (g_dunders[i].op != VELO_TOK_EOF && g_dunders[i].op == op) {
            return g_dunders[i].name;
        }
    }
    return NULL;
}

/* Is @p name a table row? build_dunder_call asserts it of every dispatch, so
 * a dispatch whose dunder was never given a row cannot reach a test green. */
bool
dunder_is_dispatched(const char *name, size_t len)
{
    return dunder_row(name, len) != NULL;
}

/* Validate struct @p sd's type-parameter list and field types, RECORD each
 * field's resolved type on its node, and reject duplicate field names. Runs in
 * Pass 0 for every declared struct, and again for each monomorphized clone
 * (whose substituted field annotations must re-resolve — concretely). */
void
check_struct_fields(tc_t *tc, const velo_ast_node_t *sd)
{
    /* Field annotations name types from the module that declared the struct. */
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = sd->mod_id;
    if (sd->flag) { /* an opaque @extern struct — no fields to check */
        check_extern_struct(tc, sd);
        tc->cur_mod = saved_mod;
        return;
    }
    if (has_extern_attr(sd)) { /* a native (transparent) @extern struct */
        check_native_extern_struct(tc, sd);
        tc->cur_mod = saved_mod;
        return;
    }
    if (sd->c != NULL) {
        check_unique_names(tc, sd,
                           (const velo_ast_node_t *const *)sd->c->items.items,
                           sd->c->items.count, "type parameter");
        if (tc->failed) {
            tc->cur_mod = saved_mod;
            return;
        }
    }
    validate_type_params(tc, sd, 2); /* struct args live in elem/key */
    tc->tparam_scope = sd->c; /* the struct's `[T, …]`, so field `T` resolves */
    for (size_t f = 0; f < sd->items.count && !tc->failed; f++) {
        const velo_ast_node_t *field = sd->items.items[f];
        /* `v: T ! E` with T a type parameter: an instantiation at one of the
         * errors would make the result ambiguous, and nothing checks it
         * there. */
        const velo_ast_node_t *fa = field->a;
        if (sd->c != NULL && fa != NULL && fa->kind == VELO_AST_ERRUNION_TYPE &&
            fa->a != NULL && fa->a->kind == VELO_AST_TYPE &&
            fa->a->items.count == 0 && fa->a->a == NULL) {
            for (size_t k = 0; k < sd->c->items.count; k++) {
                const velo_ast_node_t *tp = sd->c->items.items[k];
                if (tp->text_len == fa->a->text_len &&
                    memcmp(tp->text, fa->a->text, tp->text_len) == 0) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, fa,
                            "a field's error union cannot have the type "
                            "parameter '%.*s' as its ok half yet",
                            (int)tp->text_len, tp->text);
                    break;
                }
            }
            if (tc->failed) {
                break;
            }
        }
        /* A fixed-width type is @extern-boundary-only (tc_field_type resolves
         * one to int/float unconditionally, so reject it here on an ordinary
         * struct — a native @extern struct's fields are validated in its own
         * branch).
         */
        if (velo_lang_extern_ann_is_fixed_width(field->a)) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, field,
                "field '%.*s' uses a fixed-width type, which is only allowed "
                "in an '@extern' struct",
                (int)field->text_len, field->text);
            break;
        }
        /* Resolve the field type (rejects an unknown one) and RECORD it on
         * the FIELD node, so a type-directed runtime pass (the COW deep
         * copy) can recurse a struct's fields by their static type instead
         * of the value tag. A generic struct's field type carries type vars
         * (recorded as VELO_LT_VAR); the deep copy skips a generic struct's
         * fields, since resolving them needs the instance's type args. */
        type_t ft = tc_field_type(tc, field);
        /* NO array_fence HERE since an `Array`/`Tensor` STRUCT
         * FIELD crosses a task boundary by ALIGNED DEEP COPY on both backends
         * (the VM's velo_lang_array_copy inside lang_value_deepcopy's struct
         * arm; natively velo_cgarray_copy inside the generated
         * velo_cguser_<S>___I___copy). This is what `struct Model: w:
         * Array[F32]` needs — see docs/classifier-app-design.md §3 G1. */
        record_node_type(tc, field, ft);
        /* A function-typed field named `copy` is shadowed in `s.copy()`
         * by the builtin shallow copy:
         * refused for the reason a method of that name is. */
        if (!tc->failed && ft.kind == TY_FUNC && field->text_len == 4 &&
            memcmp(field->text, "copy", 4) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, field,
                    "a function-typed field cannot be named 'copy': "
                    "`s.copy()` is the builtin shallow copy");
        }
        /* `deepcopy` likewise: `s.deepcopy()` is the builtin. */
        if (!tc->failed && ft.kind == TY_FUNC && field->text_len == 8 &&
            memcmp(field->text, "deepcopy", 8) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, field,
                    "a function-typed field cannot be named 'deepcopy': "
                    "`s.deepcopy()` is the builtin deep copy");
        }
        /* A struct the front end does NOT clone (a methodless generic) cannot
         * hold a monomorphized struct at its own type parameter: the use has
         * no concrete tuple to rewrite to, but the generic it names leaves the
         * program. (A cloned struct's fields substitute concretely, so this
         * never fires for one.) */
        if (!tc->failed && !struct_is_monomorphized(sd) &&
            type_opens_mono_struct(&ft)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, field,
                    "field '%.*s' of generic struct '%.*s' names a generic "
                    "struct with methods at a type parameter; give '%.*s' "
                    "methods, or use the inner struct at a concrete type",
                    (int)field->text_len, field->text, (int)sd->text_len,
                    sd->text, (int)sd->text_len, sd->text);
        }
        if (!tc->failed &&
            field_index(sd, field->text, field->text_len) != (int)f) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, field,
                    "duplicate field '%.*s' in struct '%.*s'",
                    (int)field->text_len, field->text, (int)sd->text_len,
                    sd->text);
        }
    }
    if (!tc->failed) {
        check_struct_align(tc, sd);
    }
    tc->tparam_scope = NULL;
    tc->cur_mod = saved_mod;
}

/* Validate a struct's `@align[N]`: the meta layer said N is a positive power of
 * two within the cap; what needs the TYPE ENVIRONMENT is whether it is a
 * request the emitted C can honour, and that is two things.
 *
 * It must not WEAKEN. A struct is already aligned to its widest member, so an
 * `@align` below that cannot be granted — C11 makes `_Alignas` below a
 * declaration's natural alignment a constraint violation, and the generated C
 * would be rejected by the C compiler rather than by us. Saying it here names
 * the struct, its natural alignment, and the number asked for.
 *
 * And the struct's layout must be MODELLABLE at all: a natural alignment that
 * cannot be computed (a field whose storage this compiler does not describe —
 * see field_storage) is one that cannot be compared against, so the request
 * could be granted only on faith. Refusing keeps `@align` in the same honest
 * position as `@sizeof`, which is also the one that makes the receipt in the
 * emitted C meaningful. */
static void
check_struct_align(tc_t *tc, const velo_ast_node_t *sd)
{
    uint32_t requested = 0;
    velo_lang_eval_diag_t d = {0};
    if (velo_lang_meta_align(sd, &requested, &d) != VELO_SUCCESS) {
        tc_fail(tc, d.error, sd, "%s", d.msg);
        return;
    }
    if (requested == 0) {
        return; /* no `@align` — nothing to honour */
    }
    char why[192];
    why[0] = '\0';
    struct_layout_t layout = {0};
    if (!struct_record_layout(tc, sd, &layout, why, sizeof why)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "'@align' on '%.*s' needs the struct's natural alignment, "
                "which is not modelled: %s",
                (int)sd->text_len, sd->text, why);
        return;
    }
    if ((int64_t)requested < layout.natural) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, sd,
                "'@align[%u]' on '%.*s' is weaker than its natural alignment "
                "of %lld (a struct is already aligned to its widest member) — "
                "'@align' can only raise it",
                requested, (int)sd->text_len, sd->text,
                (long long)layout.natural);
    }
}

static void check_method_body(tc_t *tc, const velo_ast_node_t *sdecl,
                              const velo_ast_node_t *m);

/* A method (or a protocol slot) named `copy` or `deepcopy` is refused:
 * `.copy()` / `.deepcopy()` are the builtin shallow and deep copy on every type
 * a diagnostic of the immutability design can name, so a user method that did
 * something else would make the checker's own advice wrong. Zero declarations
 * in the corpus or the stdlib are affected. */
void
tc_check_method_name_not_copy(tc_t *tc, const velo_ast_node_t *m)
{
    if (m->text_len == 4 && memcmp(m->text, "copy", 4) == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                "a method cannot be named 'copy': `.copy()` is the builtin "
                "shallow copy of every list, dict, set, struct, sum, "
                "protocol and array (name the method for what it does)");
    } else if (m->text_len == 8 && memcmp(m->text, "deepcopy", 8) == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                "a method cannot be named 'deepcopy': `.deepcopy()` is the "
                "builtin deep copy of every list, dict, set, tuple, struct, "
                "sum, protocol and array (name the method for what it does)");
    }
}

/* Is the `self` of method @p m of @p sdecl a MUTABLE binding in its body
 * (docs/mutability-design.md 1.5)? `def m(mut self)` says
 * yes and `def m(self)` no, with two exceptions. An ENUM's self is never
 * mutable (`mut self` is refused there). A DUNDER's self keeps
 * its old implicit mutability: `__setitem__`'s job is mutating its
 * receiver (its dispatch already demands a `mut` receiver), and every
 * other dunder is read-only by its own pass
 * (tc_check_dunder_readonly), whose message names the dunder rule — the
 * `def m(mut self)` advice would be wrong there, since a read-only dunder
 * may not be `mut self`; its OBJECT is still frozen (check_method_body), so
 * a `mut` alias of it may not write. Read by check_method (the D4d message)
 * and check_method_body (the binding). */
static bool
method_self_is_mutable(const velo_ast_node_t *sdecl, const velo_ast_node_t *m)
{
    if (sdecl->kind == VELO_AST_ENUM_DECL) {
        return false;
    }
    if (m->items.count == 0 || m->items.items[0]->flag) {
        return true;
    }
    return method_is_dunder(m);
}

/* Does calling method @p m mutate its receiver (door D4)?
 * A `def m(mut self)` says so; so does `__setitem__`, the one dunder whose
 * implicitly mutable `self` (method_self_is_mutable) is not read-only by
 * its own pass -- its explicit call `g.__setitem__(i, v)` mutates `g` exactly
 * as the index store `g[i] = v` does. Read by check_call_struct_method. */
bool
method_mutates_receiver(const velo_ast_node_t *m)
{
    if (m->items.count > 0 && m->items.items[0]->flag) {
        return true;
    }
    return method_is_dunder(m) && !method_is_readonly_dunder(m);
}

/* check_method_body, with tc->in_mono_clone saying whether @p sdecl is a
 * monomorphized struct clone (see check_task). */
void
check_method(tc_t *tc, const velo_ast_node_t *sdecl, const velo_ast_node_t *m)
{
    check_unique_names(tc, m, (const velo_ast_node_t *const *)m->items.items,
                       m->items.count, "parameter");
    if (tc->failed) {
        return;
    }
    tc_check_method_name_not_copy(tc, m);
    if (tc->failed) {
        return;
    }
    if (!check_generator_shape(tc, m)) {
        return;
    }
    bool saved = tc->in_mono_clone;
    int saved_passes = tc->loop_passes; /* a body's own */
    const velo_ast_node_t *saved_body = tc->cur_body;
    const velo_ast_node_t *saved_self = tc->cur_immut_self_method;
    const velo_ast_node_t *saved_method = tc->cur_method;
    const velo_ast_node_t *saved_ro = tc->cur_ro_dunder;
    tc->in_mono_clone = sdecl->mono_clone;
    tc->loop_passes = 0;
    tc->cur_body = m;
    tc->cur_immut_self_method = method_self_is_mutable(sdecl, m) ? NULL : m;
    tc->cur_method = m;
    tc->cur_ro_dunder = method_is_readonly_dunder(m) ? m : NULL;
    tc_reach_t saved_reach = tc_borrow_enter(tc); /* DEC-802-4 (b) */
    check_method_body(tc, sdecl, m);
    tc_borrow_leave(tc, m, saved_reach);
    tc->in_mono_clone = saved;
    tc->loop_passes = saved_passes;
    tc->cur_body = saved_body;
    tc->cur_immut_self_method = saved_self;
    tc->cur_method = saved_method;
    tc->cur_ro_dunder = saved_ro;
}

/* A method's parameter list beyond its names: no `*args` / `**kwargs`, no
 * default on `self` or on a dunder (the language calls a dunder with its
 * fixed arity), and the defaults a task's parameters take otherwise, checked
 * before any parameter is in scope (tc_check_param_default). */
static void
check_method_param_defaults(tc_t *tc, const velo_ast_node_t *m)
{
    bool seen_default = false;
    for (size_t i = 0; i < m->items.count && !tc->failed; i++) {
        const velo_ast_node_t *p = m->items.items[i];
        if (p->aux != VELO_AST_PARAM_NORMAL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                    "*args / **kwargs parameters are not supported for "
                    "methods");
        } else if (p->b == NULL) {
            if (seen_default && p->op != VELO_TOK_STAR) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                        "required parameter '%.*s' cannot follow an optional "
                        "one",
                        (int)p->text_len, p->text);
            }
        } else if (i == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                    "'self' cannot have a default");
        } else if (method_is_dunder(m)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                    "dunder '%.*s' cannot take a default: the language calls "
                    "it with its fixed parameters",
                    (int)m->text_len, m->text);
        } else {
            seen_default = true;
            tc_check_param_default(tc, p, ty_from_annotation(tc, p->a));
        }
    }
}

/* Check a struct method body: like a task, but its first parameter (`self`) is
 * typed to the owning struct @p sdecl, and remaining params take their
 * annotations. */
static void
check_method_body(tc_t *tc, const velo_ast_node_t *sdecl,
                  const velo_ast_node_t *m)
{
    /* A method body resolves names in the module that wrote it, like any task
     * body — the loader stamps a struct's methods with their module too. */
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = m->mod_id;
    const velo_ast_node_t *saved_dunder = tc->cur_dunder;
    if (method_is_dunder(m)) {
        tc->cur_dunder = m;
    }
    if (m->doc == NULL) {
        tc_note(tc, VELO_ERROR_LANG_TYPE, m, "method '%.*s' has no docstring",
                (int)m->text_len, m->text);
    }
    if (m->items.count == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                "method '%.*s' must take 'self' as its first parameter",
                (int)m->text_len, m->text);
        goto done;
    }
    tc->nsyms = 0;
    tc->n_conc_dead = 0;
    tc->conc_dead_all = false;
    tc->ret_seen = false; /* fresh return-type accumulator per method */
    tc_set_fault_rule(tc, m);
    tc->ret_unresolved = false;
    /* A generic struct's `[T, …]` are in scope in its methods, so `T` in the
     * signature/body resolves and `self` carries the struct's own parameters.
     */
    tc->tparam_scope = sdecl->c;
    tc->in_generator = m->is_generator;
    tc->cur_generator = m->is_generator ? m : NULL;
    tc->gen_elem = scalar(TY_ANY);
    const velo_ast_node_t *m_gen_ann = gen_elem_annotation(m);
    if (m->is_generator && m_gen_ann != NULL && m_gen_ann->items.count == 1) {
        /* List[T]'s single type argument, under the struct's tparam scope.
         * Through the shared predicate, so a fallible generator METHOD
         * unwraps exactly as a fallible generator TASK does -- this is the
         * site that went missing when the unwrap was written twice. */
        tc->gen_elem = ty_from_annotation(tc, m_gen_ann->items.items[0]);
    }
    /* A method's return type: its annotation, else the Pass 1.5 fixpoint's
     * inferred entry (methods joined the return-inference fixpoint the same
     * round-and-widen way tasks always were; the old carve-out — "methods
     * dispatch dynamically and have no provisional pass" — WAS the residue
     * the fixpoint epic closed). Dunders and generic-struct methods still
     * require the annotation (method_ret_inferable). */
    tc->cur_ret = method_ret_type(tc, m);
    /* `__str__` is the stringification interface: `print`/`str` render a struct
     * through it (else the opaque `#<Name>` form). Enforce its contract so
     * every backend can rely on the shape — exactly `self`, returning `str`. */
    if (name_eq(m, "__str__")) {
        if (m->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "__str__ takes only 'self'");
            goto done;
        }
        if (m->a == NULL || tc->cur_ret.kind != TY_STRING) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "__str__ must return str");
            goto done;
        }
    }
    /* `__eq__` is the equality interface: `==` / `!=` on two of this struct's
     * values DISPATCH to it (the checker rewrites `a == b` into the prelude's
     * `_eq_dispatch(a, b)`, which calls `a.__eq__(b)`).
     * Enforce the shape every dispatch relies on — exactly `self` and one
     * `other`, returning bool. `other`'s TYPE is not pinned here: the rewrite
     * only fires for two values of THIS struct, so a wrong `other` type is
     * caught as an argument mismatch at the `==` site (and a method that takes
     * the wrong type is simply never reached by a dispatch). */
    if (name_eq(m, "__eq__")) {
        if (m->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "__eq__ takes 'self' and one 'other' parameter");
            goto done;
        }
        if (m->a == NULL || tc->cur_ret.kind != TY_BOOL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "__eq__ must return bool");
            goto done;
        }
    }
    /* `__hash__` is the hashing interface: a struct usable as a set element
     * needs it (paired with `__eq__` — equal values must hash equal), and it is
     * how a struct hashes (`x.__hash__()`). Enforce the shape every use relies
     * on — exactly `self`, returning int. */
    if (name_eq(m, "__hash__")) {
        if (m->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "__hash__ takes only 'self'");
            goto done;
        }
        if (m->a == NULL || tc->cur_ret.kind != TY_INT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "__hash__ must return int");
            goto done;
        }
    }
    /* `__iter__` is the ITERATION interface: `for x in obj` dispatches to it
     * and then iterates what it returns. Enforce the shape that dispatch
     * relies on — exactly `self`, returning a LIST. The element type is not
     * pinned: it is what the loop variable binds to, and a homogeneous
     * `@derive[iter]` walk returns `List[Self]` while a hand-written one is
     * free to yield anything, so the loop body — not this gate — is where a
     * wrong element type is caught. */
    if (name_eq(m, "__iter__")) {
        if (m->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "__iter__ takes only 'self'");
            goto done;
        }
        if (m->a == NULL || tc->cur_ret.kind != TY_LIST) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "__iter__ must return a list");
            goto done;
        }
    }
    /* `__next__` is the PARKING ITERATOR (docs/periodic-tasks-design.md
     * section 4.4): `for x in obj` calls it once per iteration and it may
     * park. It advances its receiver, so it takes exactly `mut self`; `-> T`
     * never ends and `-> T | None` ends on None (check_for_stmt). A struct
     * with `__iter__` too would give `for` two meanings. */
    if (name_eq(m, "__next__")) {
        if (m->items.count != 1 || !m->items.items[0]->flag) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "__next__ takes only 'mut self': it advances its "
                    "receiver");
            goto done;
        }
        if (m->a == NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, TC_NEXT_NEEDS_RETURN);
            goto done;
        }
        /* No error is loop control: a failing step would end the loop with
         * its `| None` lost under the error union. */
        if (m->a->kind == VELO_AST_ERRUNION_TYPE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "__next__ cannot fail: return T or T | None and handle "
                    "the error inside, or yield a sum");
            goto done;
        }
        if (tc->cur_ret.kind == TY_NONE) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "__next__ must return an element: `-> T` never ends, "
                    "`-> T | None` ends on None");
            goto done;
        }
        if (method_lookup(sdecl, "__iter__", 8) != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "a struct cannot define both __iter__ and __next__: "
                    "`for x in obj` would have two meanings");
            goto done;
        }
    }
    /* `__lt__` / `__le__` are the ORDERING interface: `<`/`>` dispatch to
     * `__lt__` (`a > b` -> `b.__lt__(a)`), `<=`/`>=` to `__le__`. Same shape as
     * `__eq__` — exactly `self` and one `other`, returning bool. */
    if (name_eq(m, "__lt__") || name_eq(m, "__le__")) {
        const char *dn = name_eq(m, "__lt__") ? "__lt__" : "__le__";
        if (m->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "%s takes 'self' and one 'other' parameter", dn);
            goto done;
        }
        if (m->a == NULL || tc->cur_ret.kind != TY_BOOL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "%s must return bool", dn);
            goto done;
        }
    }
    /* `__len__` is the length interface: `len(x)` on this struct DISPATCHES to
     * it (the dunder protocol). Exactly `self`, returning int. */
    if (name_eq(m, "__len__")) {
        if (m->items.count != 1) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "__len__ takes only 'self'");
            goto done;
        }
        if (m->a == NULL || tc->cur_ret.kind != TY_INT) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m, "__len__ must return int");
            goto done;
        }
    }
    /* `__contains__` backs `x in obj`: `self` + one `item`, returning bool. */
    if (name_eq(m, "__contains__")) {
        if (m->items.count != 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "__contains__ takes 'self' and one 'item' parameter");
            goto done;
        }
        if (m->a == NULL || tc->cur_ret.kind != TY_BOOL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "__contains__ must return bool");
            goto done;
        }
    }
    /* `__getitem__` backs `obj[i]`: `self` + one `index`; the return is the
     * element type (any type). */
    if (name_eq(m, "__getitem__") && m->items.count != 2) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                "__getitem__ takes 'self' and one 'index' parameter");
        goto done;
    }
    check_method_param_defaults(tc, m);
    if (tc->failed) {
        goto done;
    }
    for (size_t i = 0; i < m->items.count; i++) {
        const velo_ast_node_t *p = m->items.items[i];
        bool is_enum_self = i == 0 && sdecl->kind == VELO_AST_ENUM_DECL;
        if (is_enum_self && p->flag) {
            /* DEC-68-1: an enum's self is a plain int64 VALUE, by copy — there
             * are no fields to mutate in place, so `mut self` would promise an
             * effect the language cannot produce. A struct's self stays
             * mutable unconditionally (below) since it always may mutate
             * fields. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, p,
                    "enum method '%.*s': 'self' may not be 'mut' — an enum "
                    "value has no fields to mutate",
                    (int)m->text_len, m->text);
            goto done;
        }
        type_t pt = i == 0 ? (is_enum_self ? enum_type(sdecl)
                                           : method_self_type(tc, sdecl))
                           : ty_from_annotation(tc, p->a);
        /* `self` follows `mut self` like any parameter follows its `mut`:
         * a method that mutates its receiver declares it.
         * method_self_is_mutable has the two exceptions (an enum's self is
         * never mutable, DEC-68-1; a dunder's is, see there). */
        bool mutable =
            i == 0 ? method_self_is_mutable(sdecl, m) : (bool)p->flag;
        sym_define(tc, p->text, p->text_len, pt, true, mutable);
        sym_set_owns_handle(tc, p->text, p->text_len, true);
        /* A read-only dunder's `self` is a mutable binding, but its object
         * is the caller's and frozen: a `mut` alias of it may not write. */
        tc_bind_param_frozen(tc, p, pt,
                             mutable && !(i == 0 && tc->cur_ro_dunder == m));
        record_node_type(tc, p, pt);
    }
    /* Every method body reaching here is CONCRETE — a non-generic struct's, or
     * a monomorphized clone's (a generic struct's methods are never checked
     * abstractly; see Pass 2) — so its operators validate like any other code.
     * Provisional only while the return is unknown, as in check_task. */
    tc->infer_pass = (m->a == NULL && method_ret_type(tc, m).kind == TY_ANY);
    check_block(tc, m->b);
    tc->infer_pass = false;
    if (m->is_generator) {
        /* After the fold, as in check_task. */
        gen_body_reject_parks(tc, m->b, "a generator body");
    }
    if (sdecl->kind == VELO_AST_ENUM_DECL) {
        /* An enum method's self has no owning task/region/scheduler
         * infrastructure (DEC-68-8 residue: this slice scopes enum methods to
         * SYNCHRONOUS bodies — no generator, no suspend). Widening to admit
         * either is separate follow-up work, not a rule this feature needs;
         * see gen_body_reject_parks's doc for the identical reasoning it
         * shares with a generator instance. */
        if (m->is_generator) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "enum method '%.*s' may not be a generator (this slice "
                    "admits only synchronous enum methods)",
                    (int)m->text_len, m->text);
            goto done;
        }
        gen_body_reject_parks(tc, m->b, "an enum method body");
    }
    /* The method half of check_task's return inference (see that block for
     * the full 4-way + monotone-join reasoning): persist the return type on
     * the method node — BOTH backends read it: the C backend's
     * task_ret_type (methods lower through the task machinery) and the
     * VM's compile_one, which bakes ret_kind/ret_type into the method's
     * chunk from the decl node's rtype directly (annotated methods now
     * carry a real ret_kind there too, where they baked VELO_LT_ANY
     * before — an improvement, verified against HEAD). Widen the
     * fixpoint entry, and once
     * the fixpoint has settled report a genuinely un-inferrable return as
     * the error it is. A GENERATOR method keeps its List return contract
     * (checked elsewhere); only the plain unannotated form infers. */
    if (!m->is_generator) {
        type_t mret = m->a != NULL         ? tc->cur_ret
                      : tc->ret_seen       ? tc->ret_acc
                      : tc->ret_unresolved ? scalar(TY_ANY)
                                           : scalar(TY_NONE);
        record_node_type(tc, m, mret);
        /* No `is_generator` guard here, unlike check_task's call: this whole
         * block is already inside `if (!m->is_generator)`. Hoisting the call
         * out of it would start rejecting a generator method whose body ends
         * in exhaustion — keep it in. */
        check_definite_return(tc, m, "method", m->b, mret);
        /* The fence has TWO halves (review finding): method_ret_inferable
         * excludes the generic ORIGINAL by its tparams, but a monomorphized
         * CLONE has none — and a clone's methods are checked exactly once,
         * during monomorphization (cur_mono live), with no fixpoint. A
         * widen there would make acceptance DECLARATION-ORDER-DEPENDENT
         * (an earlier method's entry visible to a later one, never the
         * reverse) — the exact single-pass defect the fixpoint exists to
         * remove. So a clone never widens: every generic-struct method
         * keeps requiring its annotation, in both declaration orders
         * (pinned), until a clone-level fixpoint lands (queue item F2). */
        if (tc->cur_mono.idx < 0 && method_ret_inferable(sdecl, m)) {
            mret_widen(tc, m, mret);
        }
        reject_unnamed_container_return(tc, m, mret, "method");
        if (m->a == NULL && tc->ret_seen && mret.kind != TY_ANY) {
            adopt_return_types(tc, m->b, mret);
        }
        if (tc->types != NULL && m->a == NULL && tc->ret_seen &&
            mret.kind == TY_ANY && !tc->failed) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                    "cannot infer a single static return type for method "
                    "'%.*s' — annotate its return type; its returns either "
                    "disagree (unify them under a sum type) or reference a "
                    "value whose type is not known here",
                    (int)m->text_len, m->text);
        }
    } else {
        /* A generator method's declared `List[T]` (its `-> yields T`), on
         * the decl node exactly as check_task records a generator task's:
         * the VM stamps every collected list with T (the chunk's
         * gen_elem_kind), and a method's collect branch is
         * dispatched at run time, so the chunk is the only place it can
         * read it from. */
        record_node_type(tc, m, tc->cur_ret);
    }
done:
    /* One exit, so EVERY scope is restored on every path — the rejects above
     * are latched failures today, but a save/restore that is only mostly total
     * is the kind that rots. */
    tc->tparam_scope = NULL;
    tc->cur_mod = saved_mod;
    tc->cur_dunder = saved_dunder;
}
