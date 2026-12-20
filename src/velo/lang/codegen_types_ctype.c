/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_types_ctype.c
 * @brief C backend, native types: ctype emission and binding types.
 *
 * emit_native_type / emit_native_zero, the fault-value initialisers, task
 * return and parameter ctypes, the binding visitors behind binding_ctype, and
 * the native int-arithmetic wrap helpers.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/capture_plan.h" /* the one native reader (cg_lambda_caps) */
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_gate_internal.h" /* cg_comp_hoists */
#include "velo/lang/codegen_internal.h"      /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/extern_ffi.h" /* fixed-width field classification */
#include "velo/lang/prelude.h"    /* velo_prelude_call_is_flatten */
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* Emit the C type token for a native value, including its trailing separator so
 * the caller can print the declarator name straight after: a scalar ends in a
 * space (`int64_t `), a struct in a pointer star (`struct velo_user_Point *`) —
 * structs are always by-pointer (an opaque `@extern` handle is by value). @p
 * inst is the struct instance type, for a generic struct's mangled name (NULL
 * for a non-generic struct / non-struct). */

void
emit_native_type(cg_t *cg, uint16_t mod, cg_ctype_t ct,
                 const velo_ast_node_t *sdecl,
                 const struct velo_lang_type *inst)
{
    if (ct == CT_STRUCT) {
        if (sdecl != NULL && sdecl->flag) {      /* an opaque @extern handle */
            emit_extern_handle_cname(cg, sdecl); /* the C type, verbatim */
            fputc(' ', cg->out);                 /* by value, like a scalar */
        } else {
            fputs("struct ", cg->out);
            emit_struct_cname(cg, sdecl, inst);
            fputs(" *", cg->out);
        }
    } else if (ct == CT_ENUM) {
        /* The enum decl comes from @p sdecl when the caller has it, else from
         * the instance TYPE via nominal_decl (the canonical "derive the decl
         * from a resolved type" helper, kind-checked), the same way the struct
         * arm reads its name from @p inst — a caller that resolves only STRUCT
         * decls (a print temp's expr_struct is NULL for an enum) still names
         * the type. */
        const velo_ast_node_t *edecl =
            sdecl != NULL ? sdecl : nominal_decl(inst);
        if (edecl == NULL) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    "an enum value could not be named natively (no decl)");
            return;
        }
        if (velo_ast_enum_wide_member(edecl) != NULL) {
            /* C11 enum constants are `int`, so an enum with a
             * member past that range is plain int64_t storage (its members
             * are #define'd constants, see emit_native_enum_def). */
            fputs("int64_t ", cg->out);
        } else {
            fputs("enum ", cg->out);
            emit_enum_cname(cg, edecl);
            fputc(' ', cg->out);
        }
    } else if (ct == CT_LIST_I64 || ct == CT_SET_I64 || ct == CT_SET_STR ||
               ct == CT_SET_STRUCT) {
        fputs("velo_list_i64 *",
              cg->out); /* a set[int]/set[Struct] reuses the list storage */
    } else if (ct == CT_ARRAY) {
        fputs("velo_cgarray *", cg->out);
    } else if (ct == CT_STRING) {
        fputs("velo_cgstr *", cg->out);
    } else if (ct == CT_DICT_SI) {
        fputs("velo_cgdict *", cg->out);
    } else if (ct == CT_DICT_II || ct == CT_DICT_STRUCT) {
        fputs("velo_cgdict_ii *", cg->out);
    } else if (ct == CT_PROTOCOL || ct == CT_SUM) {
        fputs("velo_cgproto ", cg->out);
    } else if (ct == CT_ERRUNION) {
        emit_eu_cname(cg, inst);
        fputc(' ', cg->out); /* by value, like a scalar */
    } else if (ct == CT_TUPLE) {
        emit_tup_cname(cg, inst);
        fputc(' ', cg->out); /* by value, like a scalar */
    } else if (ct == CT_OPTIONAL) {
        emit_opt_cname(cg, inst);
        fputc(' ', cg->out); /* by value, like a scalar */
    } else if (ct == CT_FILE) {
        fputs("struct velo_lang_file *", cg->out);
    } else if (ct == CT_SOCKET) {
        fputs("struct velo_lang_socket *", cg->out);
    } else if (ct == CT_CHAN) {
        fputs("struct velo_chan *", cg->out);
    } else if (ct == CT_SHARED) {
        fputs("velo_lang_shared_t *", cg->out);
    } else if (ct == CT_SERVED) {
        fputs("velo_lang_served_t *", cg->out);
    } else if (ct == CT_RANGE) {
        fputs("velo_cgrange ", cg->out); /* a small by-value {start,step,len} */
    } else if (ct == CT_FUNC) {
        /* A POINTER to the per-signature record `velo_cgclosure_<m>`
         * (closure.h's {owner, layout, fn} record, one 8-byte slot). The
         * signature must be the registry's: a function type this program never
         * registered has no typedef to name, and spelling one anyway is a C
         * compile error from an `--emit-c` that exited 0 -- so this is a
         * loud emitter failure, which fn_type_native (the same registry
         * test) keeps every gate from reaching. */
        int fi = fn_sig_index(cg, inst);
        if (fi < 0) {
            cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                    inst == NULL
                        ? "internal: a function value with no recorded type "
                          "reached the C type speller"
                        : "internal: a function value's type was not "
                          "registered before its C type was spelled");
            return;
        }
        fprintf(cg->out, "velo_cgclosure_%s *", cg->fnsigs[fi].mangle);
    } else {
        fputs(ct_cname(ct), cg->out);
        fputc(' ', cg->out);
    }
}

/* Whether @p ct's fault-edge value (emit_native_zero) is something other than
 * C's implicit zero — a by-pointer container (its `velo_cg_oom_*` singleton),
 * or a by-value tuple that may carry one in a position. The
 * ONE test emit_native_zero's aggregate arms and emit_struct_fault_init use to
 * decide which members to designate. */
bool
ct_fault_value_nonzero(cg_ctype_t ct)
{
    return ct == CT_LIST_I64 || ct == CT_SET_I64 || ct == CT_SET_STR ||
           ct == CT_SET_STRUCT || ct == CT_ARRAY || ct == CT_STRING ||
           ct == CT_DICT_SI || ct == CT_DICT_II || ct == CT_DICT_STRUCT ||
           ct == CT_TUPLE;
}

/* Whether a tuple position or struct field of ctype @p ct is stored by value
 * as an aggregate (a sum / protocol cell, a range, an error union), whose bare
 * `{0}` as the FIRST member of an all-zero fault value warns -Wmissing-braces
 * once that value sits inside another initializer list. Read by
 * emit_tuple_fault_init and emit_struct_fault_init, which name that member. */
static bool
ct_zero_is_braced_aggregate(cg_ctype_t ct)
{
    return ct_is_cgproto(ct) || ct == CT_RANGE || ct == CT_ERRUNION;
}

/* Does tuple type @p t carry no non-zero fault value at any depth: every
 * position is plain scalar / struct / cell storage whose zero is C's implicit
 * zero? Such a nested tuple is left out of its parent's initializer, since a
 * `{0}` there trips -Wmissing-braces when its first member is itself an
 * aggregate (a sum cell). */
static bool
tuple_fault_all_zero(const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    for (uint32_t i = 0; t != NULL && i < t->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
        cg_ctype_t pct = ctype_of_type(pos);
        if (pct == CT_TUPLE ? !tuple_fault_all_zero(pos)
                            : ct_fault_value_nonzero(pct)) {
            return false;
        }
    }
    return true;
}

/* Emit a native type's FAULT-EDGE value: what a bailing function returns
 * (lower_native_error_bail — the entry guard and every latched-error exit)
 * and what a NULL-receiver field read yields after latching. Every caller is
 * a FAULT edge, so the value is never a program-visible answer — but it IS
 * consumed: the caller's statement keeps evaluating after the call that
 * faulted (`f(a, b).sum()`, `len(g())`, `h()["k"]`), and only the statement's
 * own latch check ends the task. So a by-pointer CONTAINER answers its
 * runtime header's empty `velo_cg_oom_*` singleton, never NULL — the same
 * "never propagate a NULL into the next helper of the same statement"
 * discipline every allocating helper already follows (cgobj.h, cgarray.h),
 * and the singletons are refused by identity wherever a helper could write
 * into one. A NULL there made the VM fault at the callee's line,
 * native dereferenced the NULL in the caller's consuming helper (SIGSEGV).
 *
 * A STRUCT stays a typed NULL — there is no per-type singleton, and every
 * struct consumer is already NULL-guarded (a field read latches and hands
 * back emit_struct_fault_init's fault struct; a method's own entry guard
 * returns before touching `self`; a protocol dispatch thunk tests `obj` and
 * returns THIS value). The kinds are TYPED either way — a bare `NULL` in a C
 * `?:` poisons the common type to `void *`. */
/* @ref emit_tuple_fault_init (codegen_types_internal.h). */
void
emit_tuple_fault_init(cg_t *cg, uint16_t mod, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    bool any = false;
    fputc('{', cg->out);
    for (uint32_t i = 0; t != NULL && i < t->nelems; i++) {
        const struct velo_lang_type *pos = tsubst_resolve(t->elems[i]);
        cg_ctype_t pct = ctype_of_type(pos);
        if (!ct_fault_value_nonzero(pct) ||
            (pct == CT_TUPLE && tuple_fault_all_zero(pos))) {
            continue;
        }
        fprintf(cg->out, "%s.velo__p%u = ", any ? ", " : "", (unsigned)i);
        if (pct == CT_TUPLE) {
            emit_tuple_fault_init(cg, mod, pos);
        } else {
            emit_native_zero(cg, mod, pct, pos != NULL ? pos->sdecl : NULL,
                             pos);
        }
        any = true;
    }
    if (!any && t != NULL && t->nelems > 0) {
        /* All zero: a bare `{0}` warns -Wmissing-braces inside another
         * initializer list when position 0 is an aggregate, so it is named. */
        const struct velo_lang_type *p0 = tsubst_resolve(t->elems[0]);
        cg_ctype_t c0 = ctype_of_type(p0);
        if (c0 == CT_TUPLE) {
            fputs(".velo__p0 = ", cg->out);
            emit_tuple_fault_init(cg, mod, p0);
            any = true;
        } else if (ct_zero_is_braced_aggregate(c0)) {
            fputs(".velo__p0 = {0}", cg->out);
            any = true;
        }
    }
    fputs(any ? "}" : "0}", cg->out);
}

void
emit_native_zero(cg_t *cg, uint16_t mod, cg_ctype_t ct,
                 const velo_ast_node_t *sdecl,
                 const struct velo_lang_type *inst)
{
    if (ct == CT_STRUCT) {
        if (sdecl != NULL && sdecl->flag) { /* an opaque @extern handle */
            fputc('(', cg->out);
            emit_extern_handle_cname(cg, sdecl);
            fputs(")0", cg->out);
        } else {
            fputs("(struct ", cg->out);
            emit_struct_cname(cg, sdecl, inst);
            fputs(" *)0", cg->out);
        }
    } else if (ct == CT_ENUM) {
        if (velo_ast_enum_wide_member(sdecl) != NULL) {
            fputs("(int64_t)0", cg->out);
        } else {
            fputs("(enum ", cg->out);
            emit_enum_cname(cg, sdecl);
            fputs(")0", cg->out);
        }
    } else if (ct == CT_LIST_I64 || ct == CT_SET_I64 || ct == CT_SET_STR ||
               ct == CT_SET_STRUCT) {
        fputs("&velo_cg_oom_list", cg->out);
    } else if (ct == CT_ARRAY) {
        fputs("&velo_cg_oom_array", cg->out);
    } else if (ct == CT_STRING) {
        fputs("&velo_cg_oom_str", cg->out);
    } else if (ct == CT_DICT_SI) {
        fputs("&velo_cg_oom_dict", cg->out);
    } else if (ct == CT_DICT_II || ct == CT_DICT_STRUCT) {
        fputs("&velo_cg_oom_dict_ii", cg->out);
    } else if (ct == CT_RANGE) {
        fputs("(velo_cgrange){0, 0, 0}", cg->out);
    } else if (ct == CT_FUNC) {
        /* A function value is a record POINTER: its zero is
         * NULL, the VM's None-shaped empty slot. */
        fputs("NULL", cg->out);
    } else if (ct == CT_ERRUNION) {
        /* `{0}` is `is_err == 0`, but no consumer reads a fault-edge union's
         * `velo__ok` inside the faulting statement: `!` and `match` take it
         * apart at a statement boundary, after the latch check (a `match` arm
         * and a `!`-bound local both stop first). */
        fputc('(', cg->out);
        emit_eu_cname(cg, inst);
        fputs("){0}", cg->out);
    } else if (ct == CT_TUPLE) {
        /* Position by position (emit_tuple_fault_init): a container / str
         * position gets its singleton, a nested tuple its own braces, every
         * other one the compound literal's implicit zero. */
        fputc('(', cg->out);
        emit_tup_cname(cg, inst);
        fputc(')', cg->out);
        emit_tuple_fault_init(cg, mod, inst);
    } else if (ct == CT_OPTIONAL) {
        fputc('(', cg->out); /* the absent record */
        emit_opt_cname(cg, inst);
        fputs("){0}", cg->out);
    } else {
        fputs(ct_zero(ct), cg->out);
    }
}

/* The brace-initializer (no `(struct T)` prefix, no `&`) of the FAULT-EDGE
 * struct velo_cgnullchk hands back for a None/faulted call-result receiver:
 * every field emit_native_zero would give a non-zero fault value (a container,
 * or a tuple/union carrying one) is designated with it, the rest are the
 * literal's implicit zero. Without it the zero struct's container fields are
 * NULL, and `f().xs` feeds that NULL to the next helper of the statement —
 * the same hazard one field down. Binds the struct's type parameters for
 * the field types exactly as emit_native_struct_def_one does. */
void
emit_struct_fault_init(cg_t *cg, uint16_t mod, const velo_ast_node_t *sdecl,
                       const struct velo_lang_type *inst)
{
    struct tsubst_entry sub[2];
    int nsub = struct_inst_subst(sdecl, inst, sub);
    tsubst_saved_t save = tsubst_bind(sub, nsub);
    bool any = false;
    fputc('{', cg->out);
    for (size_t i = 0; i < sdecl->items.count; i++) {
        const velo_ast_node_t *f = sdecl->items.items[i];
        cg_ctype_t fct = field_ctype(cg, sdecl, inst, f);
        if (!ct_fault_value_nonzero(fct)) {
            continue;
        }
        fputs(any ? ", ." : ".", cg->out);
        emit_ident(cg, f->text, f->text_len);
        fputs(" = ", cg->out);
        emit_native_zero(cg, mod, fct, field_struct(cg, sdecl, inst, f),
                         field_type(sdecl, inst, f));
        any = true;
    }
    if (!any && sdecl->items.count > 0) {
        /* All zero: as emit_tuple_fault_init, field 0 is named when it is an
         * aggregate. */
        const velo_ast_node_t *f0 = sdecl->items.items[0];
        if (ct_zero_is_braced_aggregate(field_ctype(cg, sdecl, inst, f0))) {
            fputs(".", cg->out);
            emit_ident(cg, f0->text, f0->text_len);
            fputs(" = {0}", cg->out);
            any = true;
        }
    }
    fputs(any ? "}" : "0}", cg->out);
    tsubst_restore(save);
}

/* A task's C return type, and (for a struct) its declaration. From the
 * annotation when present; otherwise from the type the checker inferred and
 * recorded on the task node's rtype (an unannotated `task main():` returning a
 * bool is CT_BOOL, not None). */
cg_ctype_t
task_ret_ctype(const cg_t *cg, const velo_ast_node_t *task)
{
    /* A task that returns nothing has domain return type None — a result-less
     * native task (CT_VOID), NOT the CT_OTHER a boxed None value resolves to.
     * Today this is only reached via the inferred-None path (an unannotated
     * body with no value return -> task->rtype): `-> None` does not yet parse,
     * so the explicit task->a->rtype branch is future-proofing for the planned
     * mandatory-return-type work. */
    const struct velo_lang_type *rt =
        task->a != NULL ? task->a->rtype : task->rtype;
    if (rt != NULL && rt->kind == VELO_LT_NONE) {
        return CT_VOID;
    }
    return task->a != NULL ? annotation_ctype(cg, task->a) : ctype_of(task);
}

const velo_ast_node_t *
task_ret_struct(const cg_t *cg, const velo_ast_node_t *task)
{
    /* nominal_decl, not expr_struct, for the UNANNOTATED (inferred) half: it
     * resolves BOTH a struct and an enum return type (annotation_struct
     * already does, via the same helper, for the annotated half) — expr_struct
     * is documented struct-only ("enums resolve elsewhere"), and this was
     * "elsewhere" not actually resolving one. Pre-existing, not new to gitea
     * an unannotated FREE TASK returning an enum through a
     * checker-total, syntactically-non-terminal match (no `else` the C
     * compiler itself can see) hits the same defensive
     * lower_native_error_bail zero-return this fixes, with no method
     * involved — reachable the moment enum methods make "an inferred method
     * returning Color" a natural shape to write, which is what surfaced it. */
    return task->a != NULL ? annotation_struct(cg, task->a)
                           : nominal_decl(task->rtype);
}

/* A task's return TYPE (for a generic struct return's mangled name): the
 * annotation's recorded type, else the inferred type on the task node. */
const struct velo_lang_type *
task_ret_type(const velo_ast_node_t *task)
{
    return task->a != NULL ? task->a->rtype : task->rtype;
}

/* The VELO-FACING return type of a task — for an `@extern` with `Out[T]`
 * parameters, the tuple the checker rewrote its signature to (the C result
 * followed by each out), recorded on the DECL node.
 *
 * `task_ret_type` cannot answer this: it reads the ANNOTATION's recorded type,
 * which still says what the C function returns (`-> i32`) and must, since that
 * is what actually crosses the boundary. The two answers differ ONLY for an
 * out-param extern, which is why this is a named reader rather than a change
 * to task_ret_type. */
const struct velo_lang_type *
extern_velo_ret_type(const velo_ast_node_t *fn)
{
    if (fn->rtype != NULL && velo_lang_extern_decl_has_outs(fn)) {
        return fn->rtype;
    }
    return task_ret_type(fn);
}

uint16_t
bound_arg_mod(const velo_ast_node_t *param, const velo_ast_node_t *arg,
              const velo_ast_node_t *callee, uint16_t caller_mod)
{
    /* Pointer identity against the parameter's default NODE, not a value or an
     * index: `res.fixed[i]` is the caller's own expression for every written
     * argument and is literally `param->b` for an omitted one (velo_ast_bind_
     * call assigns the node itself, no copy), which is what the VM's
     * compile_bound_args tests too. A written argument lives in the CALL
     * subtree and a default in the DECL subtree, and velo_ast_clone deep-copies
     * rather than aliasing, so the two can never collide — and a generic's
     * clone carries its own mod_id, so a monomorphized callee answers for its
     * clone (measured: a generic cross-module default diverges without this
     * and reaches parity with it). */
    if (param != NULL && callee != NULL && arg == param->b) {
        return callee->mod_id;
    }
    return caller_mod;
}

/* A parameter's C type, and (for a struct) its declaration — from the type the
 * checker recorded on the param node (rtype), falling back to the annotation if
 * recording was skipped (best-effort). Reading the resolved type avoids
 * re-matching the annotation's spelling. */
cg_ctype_t
param_ctype(const cg_t *cg, const velo_ast_node_t *param)
{
    /* `*args: T` collects extra positionals into a List[T]; `**kwargs: T`
     * collects extra keywords into a Dict[str,T]. The annotation (param->a)
     * names the element / value type T; the parameter itself has the (element-
     * agnostic) container type. */
    if (param->aux == VELO_AST_PARAM_VARARG) {
        return CT_LIST_I64;
    }
    if (param->aux == VELO_AST_PARAM_KWARGS) {
        return CT_DICT_SI;
    }
    /* A recorded type wins (a method's `self` is unannotated but typed as its
     * struct); a genuinely unannotated + untyped parameter is `any`. */
    if (param->rtype != NULL) {
        return ctype_of(param);
    }
    if (param->a == NULL) {
        return CT_SUM;
    }
    return annotation_ctype(cg, param->a);
}

/* True when any task declares an `any` parameter — carried as a velo_cgproto
 * tagged value, so that typedef must be emitted even without protocols. */
bool
program_has_any_param(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind != VELO_AST_TASK_DECL) {
            continue;
        }
        for (size_t p = 0; p < d->items.count; p++) {
            if (param_ctype(cg, d->items.items[p]) == CT_SUM) {
                return true;
            }
        }
    }
    return false;
}

/* True when the program declares a sum type. A sum value is carried as the same
 * velo_cgproto {tag, obj} tagged pointer as an `any` (a sum-typed local needs
 * it even when no task has an any/sum parameter), so it gates that typedef too.
 */
bool
program_has_sum_decl(const cg_t *cg)
{
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        if (cg->prog->items.items[i]->kind == VELO_AST_SUM_DECL) {
            return true;
        }
    }
    return false;
}

const velo_ast_node_t *
param_struct(const cg_t *cg, const velo_ast_node_t *param)
{
    /* The nominal decl (struct OR enum) behind the param's type, resolving a
     * generic `T` through the active substitution (so a struct-over-T param
     * names the concrete struct). */
    if (param->rtype != NULL) {
        return nominal_decl(param->rtype);
    }
    return annotation_struct(cg, param->a);
}

/* The statement that binds a local named @p name (a `let`, or a `for` loop
 * variable), or NULL. Recurses into nested blocks — the checker's scope is
 * flat, so a name bound in a branch is visible function-wide. */
static const velo_ast_node_t *
scan_block_for_binding(const velo_ast_node_t *block, const char *name,
                       uint32_t len);

static bool pattern_captures_name(const velo_ast_node_t *pat, const char *name,
                                  uint32_t len);

/* The loop var named @p name among those of comprehension @p root, its
 * nested element chain and every comprehension an element builds ahead
 * (cg_comp_hoists): collect_comp_vars' typing twin. Sets @p found and answers
 * @p fn of that level when one is named so. */
static bool
visit_comp_vars(const velo_ast_node_t *root, const char *name, uint32_t len,
                binding_visit_fn fn, void *ctx, bool *found)
{
    for (const velo_ast_node_t *c = cg_comp_of(root, NULL); c != NULL;
         c = cg_comp_of(c->a, NULL)) {
        if (c->text_len == len && memcmp(c->text, name, len) == 0) {
            *found = true;
            return fn(c, ctx); /* typed off ITS comp level (XG2) */
        }
        if (cg_comp_of(c->a, NULL) == NULL) {
            const velo_ast_node_t *hs[CG_MAX_COMP_HOISTS];
            int nh = cg_comp_elem_hoists(c, hs);
            for (int i = 0; i < nh; i++) {
                bool r = visit_comp_vars(hs[i], name, len, fn, ctx, found);
                if (*found) {
                    return r;
                }
            }
        }
    }
    return false;
}

static bool
visit_stmt_bindings(const velo_ast_node_t *s, const char *name, uint32_t len,
                    binding_visit_fn fn, void *ctx, bool captures)
{
    bool found = false;
    switch (s->kind) {
    case VELO_AST_LET:
        if (s->text_len == len && memcmp(s->text, name, len) == 0) {
            if (fn(s, ctx)) {
                return true;
            }
        }
        /* A comprehension's loop var LEAKS as a function local
         * (collect_locals); it is not the LET target but `s->b->text`. Visit
         * the COMPREHENSION so it is typed as the iterable's element (like a
         * `for`). */
        if (s->b != NULL && cg_comp_of(s->b, NULL) != NULL) {
            bool r = visit_comp_vars(s->b, name, len, fn, ctx, &found);
            if (found) {
                return r;
            }
        }
        return false;
    case VELO_AST_ASSIGN:
        /* `name = value` (no `let`) also introduces a local; its type is the
         * value's. (A field / index assign target is not a plain name.)
         *
         * PLAIN `=` only: `+=` / `-=` read the existing local, so they mutate a
         * binding rather than introducing one, and their right-hand type is not
         * the variable's. Treating them as bindings was measured to
         * over-decline — `total: float = 0` then `total += v` compared float
         * against the int `v` and refused a real example. */
        if (s->op == VELO_TOK_ASSIGN && s->a != NULL &&
            s->a->kind == VELO_AST_IDENT && s->a->text_len == len &&
            memcmp(s->a->text, name, len) == 0) {
            if (fn(s, ctx)) {
                return true;
            }
        }
        /* A comprehension's hoisted loop var, `x = [w … for w …]` — as
         * above; nested chain included (XG2). Hoisted under its renamed
         * `w___C___<n>` spelling, so it is no task local's. */
        if (s->b != NULL && cg_comp_of(s->b, NULL) != NULL) {
            bool r = visit_comp_vars(s->b, name, len, fn, ctx, &found);
            if (found) {
                return r;
            }
        }
        return false;
    case VELO_AST_FOR:
        if (s->text_len == len && memcmp(s->text, name, len) == 0) {
            if (fn(s, ctx)) {
                return true;
            }
        }
        /* A multi-target `for k, v in d` binds its VALUE target too (items[0],
         * collect_locals' FOR arm): report the FOR for it, typed by
         * binding_ctype_named -- unreported, an async task's `v` frame field
         * fell to the int fallback (a float value truncated, a sum value's
         * C did not compile). */
        if (s->items.count > 0 && s->items.items[0]->text_len == len &&
            memcmp(s->items.items[0]->text, name, len) == 0) {
            if (fn(s, ctx)) {
                return true;
            }
        }
        /* an inline comprehension as the ITERABLE hoists its loop
         * var(s) too (collect_locals' FOR arm) — the LET/ASSIGN
         * arms' twin. Without it such a var was typed by the int fallback:
         * a float element read back as an int64_t field (a silent
         * divergence), a str one did not compile. */
        if (s->b != NULL && cg_comp_of(s->b, NULL) != NULL) {
            bool r = visit_comp_vars(s->b, name, len, fn, ctx, &found);
            if (found) {
                return r;
            }
        }
        return visit_block_bindings(s->c, name, len, fn, ctx, captures);
    case VELO_AST_IF:
        if (visit_block_bindings(s->b, name, len, fn, ctx, captures)) {
            return true;
        }
        if (s->c != NULL) {
            /* An `elif` is a chained IF, not a BLOCK — recurse as a STATEMENT
             * or the whole chain is skipped. */
            return s->c->kind == VELO_AST_IF
                       ? visit_stmt_bindings(s->c, name, len, fn, ctx, captures)
                       : visit_block_bindings(s->c, name, len, fn, ctx,
                                              captures);
        }
        return false;
        /* Distinct AST kinds that happen to recurse the same way — one arm
         * each, as this backend does everywhere. */
        // NOLINTNEXTLINE(bugprone-branch-clone)
    case VELO_AST_WHILE:
        return visit_block_bindings(s->b, name, len, fn, ctx, captures);
    case VELO_AST_WITH:
        /* A `with Domain()` scope binds spawn futures + await results that stay
         * visible after it (the checker's flat scope) — recurse into its block.
         */
        return visit_block_bindings(s->b, name, len, fn, ctx, captures);
    case VELO_AST_TRANSACTION:
        /* The companion of collect_locals' TRANSACTION arm. */
        return visit_block_bindings(s->b, name, len, fn, ctx, captures);
    case VELO_AST_DEFER:
        /* THE COMPANION OF collect_locals' DEFER CASE, and it must land in the
         * SAME commit. Teaching only the collector about defer bodies yields
         * the NAME without its TYPE, and the miss is silent: native_local_type
         * drives this walk, so an untyped local falls back to CT_INT. Measured
         * — a `float` local in a defer body of a SUSPENDING task then emitted
         * `int64_t f; f = 1.5;` and printed 1 where the VM printed 1.5, with
         * `--emit-c` exiting 0 so the examples-native gate still counted it.
         * That is a backend divergence, and it is strictly worse than the
         * undeclared-C bug being fixed: that one at least failed to compile.
         *
         * The sync + binding-statement path happens to survive without this
         * (the name-allocation engine types it at cg_alloc_bind time, and
         * so does a match capture's own store site) — this
         * DEFER case is what makes a defer body's binding-statement walk see
         * it at all; skip it and native_local_type falls back to CT_INT for
         * any name only bound inside a defer. */
        return visit_block_bindings(s->b, name, len, fn, ctx, captures);
    case VELO_AST_SELECT:
        /* A `case name =` arm binds its capture; like a match capture it is not
         * a binding STATEMENT, so it is reported (as the CASE node) only when
         * the caller asked for captures. native_local_type's
         * select_capture_ctype drives THIS walk (captures=true) to type the
         * capture by the awaited future's element (float/bool/enum/str), not
         * the old CT_INT fallback. Arm bodies are visited like any block. */
        for (size_t i = 0; i < s->items.count; i++) {
            const velo_ast_node_t *arm = s->items.items[i];
            if (captures &&
                (arm->kind == VELO_AST_CASE ||
                 arm->kind == VELO_AST_RECV_ARM) &&
                arm->text_len == len && memcmp(arm->text, name, len) == 0) {
                if (fn(arm, ctx)) {
                    return true;
                }
            }
            if (visit_block_bindings(arm->b, name, len, fn, ctx, captures)) {
                return true;
            }
        }
        return false;
    case VELO_AST_BLOCK:
        /* A nested block (the `with … as f:` desugar) — recurse into it. */
        return visit_block_bindings(s, name, len, fn, ctx, captures);
    case VELO_AST_MATCH:
        /* Each arm binds its pattern's captures and runs a body block —
         * collect_locals counts BOTH as function locals. The bodies are visited
         * like any block. A pattern CAPTURE is reported only when the caller
         * asked for it (@p captures): it is not a binding STATEMENT, so it has
         * no ctype binding_ctype could read, and reporting it to
         * scan_block_for_binding would change how native_local_type types
         * every match-bound local. The gate asks for it and treats it as
         * unrepresentable-alongside-anything-else, which is conservative and
         * closes the hole; typing it properly is native_local_type's
         * pre-existing gap, filed rather than fixed here. */
        for (size_t i = 0; i < s->items.count; i++) {
            const velo_ast_node_t *arm = s->items.items[i];
            if (captures && pattern_captures_name(arm->a, name, len)) {
                if (fn(arm, ctx)) {
                    return true;
                }
            }
            if (visit_block_bindings(arm->c, name, len, fn, ctx, captures)) {
                return true;
            }
        }
        return false;
    case VELO_AST_RETURN:
    case VELO_AST_EXPR_STMT: {
        /* The companions of collect_locals' RETURN and EXPR_STMT arms: the
         * comprehension of `return [comp]` or of a bulk call's source hoists
         * its loop var(s) too. Unreported, native_local_type would type such
         * a var in a parking task's frame by the CT_INT fallback. */
        const velo_ast_node_t *src = s->a;
        if (s->kind == VELO_AST_EXPR_STMT) {
            src = s->a != NULL && s->a->kind == VELO_AST_CALL &&
                          s->a->items.count == 2
                      ? s->a->items.items[1]
                      : NULL;
            /* A call argument's comprehension built ahead (a print()'s,
             * collect_locals' EXPR_STMT arm; a comp var's renamed spelling
             * is its own, so asking of any call names no other). */
            const velo_ast_node_t *hs[CG_MAX_COMP_HOISTS];
            int nh =
                s->a != NULL && s->a->kind == VELO_AST_CALL
                    ? cg_comp_hoists(
                          (const velo_ast_node_t *const *)s->a->items.items,
                          s->a->items.count, hs)
                    : 0;
            for (int i = 0; i < nh; i++) {
                bool r = visit_comp_vars(hs[i], name, len, fn, ctx, &found);
                if (found) {
                    return r;
                }
            }
        }
        if (src != NULL && cg_comp_of(src, NULL) != NULL) {
            bool r = visit_comp_vars(src, name, len, fn, ctx, &found);
            if (found) {
                return r;
            }
        }
        return false;
    }
    default:
        return false;
    }
}

bool
visit_block_bindings(const velo_ast_node_t *block, const char *name,
                     uint32_t len, binding_visit_fn fn, void *ctx,
                     bool captures)
{
    if (block == NULL || block->kind != VELO_AST_BLOCK) {
        return false;
    }
    for (size_t i = 0; i < block->items.count; i++) {
        if (visit_stmt_bindings(block->items.items[i], name, len, fn, ctx,
                                captures)) {
            return true;
        }
    }
    return false;
}

/* Does @p pat capture @p name? Mirrors collect_pattern_captures, which is what
 * puts the name in the local set in the first place. */
static bool
pattern_captures_name(const velo_ast_node_t *pat, const char *name,
                      uint32_t len)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return false;
    }
    switch (pat->aux) {
    case VELO_AST_PAT_CAPTURE:
        return pat->text_len == len && memcmp(pat->text, name, len) == 0;
    case VELO_AST_PAT_STRUCT:
    case VELO_AST_PAT_SEQUENCE:
    case VELO_AST_PAT_OR:
        for (size_t i = 0; i < pat->items.count; i++) {
            if (pattern_captures_name(pat->items.items[i], name, len)) {
                return true;
            }
        }
        /* a variant pattern's binding (NULL on every other kind) */
        return pattern_captures_name(pat->b, name, len);
    case VELO_AST_PAT_MAPPING:
        for (size_t i = 1; i < pat->items.count; i += 2) {
            if (pattern_captures_name(pat->items.items[i], name, len)) {
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

/* Visitor that keeps the FIRST binding and stops. */
static bool
take_first_binding(const velo_ast_node_t *b, void *ctx)
{
    *(const velo_ast_node_t **)ctx = b;
    return true;
}

static const velo_ast_node_t *
scan_block_for_binding(const velo_ast_node_t *block, const char *name,
                       uint32_t len)
{
    const velo_ast_node_t *first = NULL;
    /* captures = false: a match pattern capture is not a binding statement, so
     * reporting it here would change how native_local_type types it. */
    (void)visit_block_bindings(block, name, len, take_first_binding,
                               (void *)&first, false);
    return first;
}

/* Visitor: keep the first `select` `case <name> = await <fut>` arm — a
 * FUTURE-typed CASE node (its arm->a is the awaited future IDENT). A MATCH arm
 * is also reported under captures=true, but its arm->a is a PATTERN (not a
 * future), so the FUTURE-rtype check rejects it; that is what distinguishes a
 * select capture from every other reported binding. */
static bool
take_select_capture(const velo_ast_node_t *b, void *ctx)
{
    if (b->kind == VELO_AST_RECV_ARM && b->rtype != NULL) {
        *(const velo_ast_node_t **)ctx = b; /* `case v = recv(ch)` */
        return true;
    }
    if (b->kind != VELO_AST_CASE || b->a == NULL || b->a->rtype == NULL) {
        return false; /* keep scanning */
    }
    const struct velo_lang_type *ft = tsubst_resolve(b->a->rtype);
    if (ft == NULL || ft->kind != VELO_LT_FUTURE) {
        return false;
    }
    *(const velo_ast_node_t **)ctx = b;
    return true;
}

/* The future-ELEMENT ctype of a `select:`'s `case <name> = await <fut>:`
 * capture (its type is the awaited future's result type; the widened union
 * under `! TaskFault`, select_case_bound_type), or CT_OTHER if @p
 * name is not a select capture. A select capture has no annotation and is not a
 * binding STATEMENT, so native_local_type would otherwise fall back to CT_INT —
 * wrong for a float / bool / enum / str future. Driven off the shared
 * visit_block_bindings walk (captures=true) so it finds a select nested in ANY
 * block — a loop / if / try body inside `with Domain()` — not just a top-level
 * one (the one-traversal rule; a bespoke walk that missed a loop-nested select
 * mistyped its capture). */
static cg_ctype_t
select_capture_ctype(const velo_ast_node_t *body, const char *name,
                     uint32_t len, const velo_ast_node_t **sdecl_out,
                     const struct velo_lang_type **type_out)
{
    const velo_ast_node_t *arm = NULL;
    (void)visit_block_bindings(body, name, len, take_select_capture,
                               (void *)&arm, /*captures=*/true);
    if (arm == NULL) {
        return CT_OTHER;
    }
    const struct velo_lang_type *elem = select_case_bound_type(arm);
    if (sdecl_out != NULL) {
        *sdecl_out = elem != NULL ? elem->sdecl : NULL;
    }
    if (type_out != NULL) {
        *type_out = elem;
    }
    return ctype_of_type(elem);
}

/* The PAT_CAPTURE sub-node named @p name within @p pat (recursing struct /
 * sequence / mapping sub-patterns and or-pattern alternatives), or NULL —
 * mirrors pattern_captures_name but RETURNS the node, which carries the
 * capture's type (the checker stamped the matched-against type on it via
 * record_node_type). */
const velo_ast_node_t *
find_pattern_capture(const velo_ast_node_t *pat, const char *name, uint32_t len)
{
    if (pat == NULL || pat->kind != VELO_AST_PATTERN) {
        return NULL;
    }
    switch (pat->aux) {
    case VELO_AST_PAT_CAPTURE:
        return (pat->text_len == len && memcmp(pat->text, name, len) == 0)
                   ? pat
                   : NULL;
    case VELO_AST_PAT_STRUCT:
    case VELO_AST_PAT_SEQUENCE:
    case VELO_AST_PAT_OR:
        for (size_t i = 0; i < pat->items.count; i++) {
            const velo_ast_node_t *c =
                find_pattern_capture(pat->items.items[i], name, len);
            if (c != NULL) {
                return c;
            }
        }
        /* a variant pattern's binding (NULL on every other kind) */
        return find_pattern_capture(pat->b, name, len);
    case VELO_AST_PAT_MAPPING:
        /* items alternate key expr, value pattern; captures live in the values.
         */
        for (size_t i = 1; i < pat->items.count; i += 2) {
            const velo_ast_node_t *c =
                find_pattern_capture(pat->items.items[i], name, len);
            if (c != NULL) {
                return c;
            }
        }
        return NULL;
    default:
        return NULL;
    }
}

struct mcap_ctx {
    const char *name;
    uint32_t len;
    const velo_ast_node_t *cap;
};

/* Visitor: keep the PAT_CAPTURE node of a MATCH arm capturing the name. A
 * select CASE is also reported under captures=true, but its arm->a is a future
 * IDENT, not a PATTERN, so it is skipped here (select_capture_ctype handles
 * it). */
static bool
take_match_capture(const velo_ast_node_t *b, void *ctx)
{
    struct mcap_ctx *m = ctx;
    if (b->a == NULL || b->a->kind != VELO_AST_PATTERN) {
        return false; /* not a match arm */
    }
    const velo_ast_node_t *cap = find_pattern_capture(b->a, m->name, m->len);
    if (cap == NULL) {
        return false;
    }
    m->cap = cap;
    return true;
}

/* The C type of a `match` pattern capture named @p name — the type the checker
 * stamped on the PAT_CAPTURE node (the whole subject for a top-level capture, a
 * field / element / value type for a nested one), or CT_OTHER if @p name is not
 * a match capture. Without this native_local_type would default a match capture
 * to int64 — right for an int element, WRONG for a str/enum/struct-field
 * capture (a str whole-capture, a non-int struct field, a str list element).
 * Driven off the shared visit_block_bindings walk (captures=true), so it finds
 * a match in ANY block. */
static cg_ctype_t
match_capture_type(const velo_ast_node_t *body, const char *name, uint32_t len,
                   const velo_ast_node_t **sdecl_out,
                   const struct velo_lang_type **type_out)
{
    struct mcap_ctx m = {name, len, NULL};
    (void)visit_block_bindings(body, name, len, take_match_capture, &m,
                               /*captures=*/true);
    if (m.cap == NULL || m.cap->rtype == NULL) {
        return CT_OTHER;
    }
    const struct velo_lang_type *t = tsubst_resolve(m.cap->rtype);
    if (sdecl_out != NULL) {
        *sdecl_out = t != NULL ? t->sdecl : NULL;
    }
    if (type_out != NULL) {
        *type_out = t;
    }
    return ctype_of_type(t);
}

typedef struct {
    const cg_t *cg;
    uint16_t mod;
    const velo_ast_node_t *root;
    const char *name;
    uint32_t len;
    const struct velo_lang_type **out;
} tryprop_union_q_t;

static velo_ast_visit_t
find_tryprop_root_union_visit(const velo_ast_node_t *n, void *ctx)
{
    const tryprop_union_q_t *q = ctx;
    const cg_t *cg = q->cg;
    uint16_t mod = q->mod;
    const velo_ast_node_t *root = q->root;
    const char *name = q->name;
    uint32_t len = q->len;
    {
        char eutmp[CG_FOR_TEMP_NAME_MAX];
        int m = tryprop_root_union_temp(cg, mod, root, n, eutmp, sizeof eutmp);
        if (m > 0 && (uint32_t)m == len && memcmp(eutmp, name, len) == 0) {
            *q->out = n->b->a->rtype; /* tryprop_root_binding's `T ! E` */
            return VELO_AST_VISIT_STOP;
        }
    }
    /* a bare `g() !` statement's hidden union temp — keyed on
     * the CALL SITE plus its occurrence within the task (there is no binding
     * to key on, the callee's bare name alone is not call-site-unique, and
     * inside a macro expansion neither is (line, col) alone: review Blocker
     * 2 and review fix 2, see inline_discard_call_key's doc), the same
     * convention collect_spawn_futures's hoisted_async_call_ok branch
     * already uses for this shape's FUTURE temp. */
    if (n->kind == VELO_AST_EXPR_STMT && n->a != NULL &&
        n->a->kind == VELO_AST_TRYPROP &&
        node_is_async_user_call(cg, mod, n->a->a)) {
        const velo_ast_node_t *callee = n->a->a->a;
        char key[CG_FOR_TEMP_NAME_MAX];
        int km =
            inline_discard_call_key(cg, mod, root, callee, n, key, sizeof key);
        char eutmp[CG_FOR_TEMP_NAME_MAX];
        int m = (km > 0 && (size_t)km < sizeof key)
                    ? inline_tryprop_union_name(key, (uint32_t)km, eutmp,
                                                sizeof eutmp)
                    : -1;
        if (m > 0 && (uint32_t)m == len && memcmp(eutmp, name, len) == 0) {
            *q->out = n->a->a->rtype;
            return VELO_AST_VISIT_STOP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The search for @ref tryprop_root_union_type — @p out is written once
 * (first match) and every later call is then a no-op, matching the walk
 * shape every other collect_ / find_ helper in this family uses. @p root is
 * the ENCLOSING TASK's `->b`, threaded UNCHANGED through the walk
 * (unlike @p n, which walks) so a discard-shape match can hand it
 * straight to inline_discard_call_key as its occurrence-walk root — the same
 * node collect_spawn_futures / collect_tryprop_root_eu_temps re-derive their
 * own copy of via @p body one call up (tryprop_root_union_type), never a
 * value this function computes itself. */
static void
find_tryprop_root_union_type(const cg_t *cg, uint16_t mod,
                             const velo_ast_node_t *root,
                             const velo_ast_node_t *n, const char *name,
                             uint32_t len, const struct velo_lang_type **out)
{
    if (*out != NULL) {
        return;
    }
    tryprop_union_q_t q = {cg, mod, root, name, len, out};
    (void)velo_ast_visit(n, find_tryprop_root_union_visit, &q);
}

/* The synthetic UNION-temp type for a sync-call-to-async TRYPROP root's
 * hidden persisted local (inline_tryprop_union_name): CT_OTHER
 * for any other name, else CT_ERRUNION with @p type_out the callee's own
 * `T ! E` type (the checker's stamp on the CALL node inside the TRYPROP —
 * already canonical, no re-derivation). Re-finds the ORIGINAL statement by
 * re-deriving EVERY root's candidate name and comparing, the same "no
 * side-table, just re-ask the AST" shape select_capture_ctype and
 * match_capture_type already use for their own synthetic-ish lookups —
 * so a synthetic name and its meaning cannot drift apart into two answers.
 * sdecl is always NULL: an error union names no single struct decl (its OK
 * half might; emit_native_type's CT_ERRUNION arm reads type_out, not
 * sdecl_out, exactly as the struct-field loop's other CT_ERRUNION locals
 * already rely on). */
static cg_ctype_t
tryprop_root_union_type(const cg_t *cg, uint16_t mod,
                        const velo_ast_node_t *body, const char *name,
                        uint32_t len, const velo_ast_node_t **sdecl_out,
                        const struct velo_lang_type **type_out)
{
    const struct velo_lang_type *t = NULL;
    find_tryprop_root_union_type(cg, mod, body, body, name, len, &t);
    if (t == NULL) {
        return CT_OTHER;
    }
    if (sdecl_out != NULL) {
        *sdecl_out = NULL;
    }
    if (type_out != NULL) {
        *type_out = t;
    }
    return CT_ERRUNION;
}

/* binding_ctype for the binding of @p name that @p b makes. Identical to
 * binding_ctype except for a multi-target `for k, v in d`: visit_block_bindings
 * reports the FOR node for the VALUE target `v` too, and binding_ctype types a
 * FOR by its loop variable (the KEY) -- so `v` was declared at the key's
 * ctype. The sync emitter binds `v` through cg_alloc_bind at its own type
 * (lower_for_dict_value_bind), but an ASYNC task persists `v` as a frame
 * field typed HERE: a Dict[int, float]'s value truncated to an int64_t (a
 * silent divergence), a Dict[int, <sum>]'s did not compile. The value target
 * carries its own recorded type (the checker stamped it for
 * lower_for_dict_value_bind), read the way the key arm reads the key. Asked by
 * native_local_type and both rebind probes, so the declaration and the
 * one-declaration-per-name gate agree. */
cg_ctype_t
binding_ctype_named(const cg_t *cg, const velo_ast_node_t *b, const char *name,
                    uint32_t len, const velo_ast_node_t **sdecl_out,
                    const struct velo_lang_type **type_out)
{
    if (b->kind == VELO_AST_FOR && b->items.count > 0) {
        const velo_ast_node_t *vt = b->items.items[0];
        if (vt->text_len == len && memcmp(vt->text, name, len) == 0) {
            const struct velo_lang_type *t = tsubst_resolve(vt->rtype);
            if (sdecl_out != NULL) {
                *sdecl_out = t != NULL ? t->sdecl : NULL;
            }
            if (type_out != NULL) {
                *type_out = t;
            }
            return ctype_of_type(t);
        }
    }
    return binding_ctype(cg, b, sdecl_out, type_out);
}

/* The C type of a local (param or body-bound) named @p name in @p task, and —
 * for a struct — its declaration via @p sdecl_out (else set to NULL). A `let`
 * uses its annotation or, failing that, its initializer's recorded type; a
 * `for` var is int; a param uses its annotation; a `select` case capture uses
 * the awaited future's element type; a `match` pattern capture uses the type
 * the checker stamped on the pattern. A native task always binds the name, so
 * an unfound name falls back to int. */

cg_ctype_t
native_local_type(const cg_t *cg, uint16_t mod, const velo_ast_node_t *task,
                  const char *name, uint32_t len,
                  const velo_ast_node_t **sdecl_out,
                  const struct velo_lang_type **type_out)
{
    if (sdecl_out != NULL) {
        *sdecl_out = NULL;
    }
    if (type_out != NULL) {
        *type_out = NULL;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p->text_len == len && memcmp(p->text, name, len) == 0) {
            if (sdecl_out != NULL) {
                *sdecl_out = param_struct(cg, p);
            }
            if (type_out != NULL) {
                *type_out = p->rtype;
            }
            /* param_ctype maps *args / **kwargs to their List/Dict container.
             */
            return param_ctype(cg, p);
        }
    }
    const velo_ast_node_t *b = scan_block_for_binding(task->b, name, len);
    if (b == NULL) {
        /* Not a binding statement — it may be a `select` case capture (typed by
         * the awaited future's element), a `match` pattern capture (typed by
         * the checker's stamp on the pattern), or a
         * sync-call-to-async TRYPROP root's own hidden union temp (typed by
         * the callee's `T ! E`). Otherwise the int fallback (a native task
         * always binds every name). */
        cg_ctype_t sct =
            select_capture_ctype(task->b, name, len, sdecl_out, type_out);
        if (sct != CT_OTHER) {
            return sct;
        }
        cg_ctype_t mct =
            match_capture_type(task->b, name, len, sdecl_out, type_out);
        if (mct != CT_OTHER) {
            return mct;
        }
        cg_ctype_t ect = tryprop_root_union_type(cg, mod, task->b, name, len,
                                                 sdecl_out, type_out);
        return ect != CT_OTHER ? ect : CT_INT;
    }
    return binding_ctype_named(cg, b, name, len, sdecl_out, type_out);
}

const velo_ast_node_t *
cg_comp_of(const velo_ast_node_t *n, size_t *flat)
{
    size_t joins = 0;
    while (velo_prelude_call_is_flatten(n)) {
        n = n->items.items[0];
        joins++;
    }
    const velo_ast_node_t *lvl = n;
    for (size_t i = 0; lvl != NULL && i < joins; i++) {
        lvl = lvl->kind == VELO_AST_COMPREHENSION &&
                      lvl->aux == VELO_AST_COMP_LIST
                  ? lvl->a
                  : NULL;
    }
    if (lvl == NULL || lvl->kind != VELO_AST_COMPREHENSION ||
        (joins > 0 && lvl->aux != VELO_AST_COMP_LIST)) {
        return NULL;
    }
    if (flat != NULL) {
        *flat = joins;
    }
    return n;
}

/* The ctype a single BINDING statement gives its name — a `for`/comprehension
 * loop variable, an inferred `name = value`, or a `let` with or without an
 * annotation. Split out of native_local_type (which finds the binding by name)
 * so the gate can ask the same question of a SECOND binding of one name, which
 * it must do because the emitter declares exactly one C variable per name: two
 * velo bindings at different ctypes cannot both be represented. Factoring the
 * DECISION rather than copying it keeps the two from drifting. */
cg_ctype_t
binding_ctype(const cg_t *cg, const velo_ast_node_t *b,
              const velo_ast_node_t **sdecl_out,
              const struct velo_lang_type **type_out)
{
    if (b->kind == VELO_AST_FOR || b->kind == VELO_AST_COMPREHENSION) {
        /* The loop variable is the iterable's element type: a range (or an
         * int list) yields int; a by-pointer element list yields the element's
         * struct/type so the loop var is declared and bound at that type. A
         * comprehension's iterable is b->c (a `for`'s is b->b), but the element
         * derivation is identical. */
        const velo_ast_node_t *iter = b->kind == VELO_AST_FOR ? b->b : b->c;
        if (iter != NULL && ctype_of(iter) == CT_DICT_SI) {
            return CT_STRING; /* iterating a dict yields its string keys */
        }
        if (iter != NULL &&
            (ctype_of(iter) == CT_DICT_II ||
             ctype_of(iter) == CT_DICT_STRUCT) &&
            iter->rtype != NULL) {
            /* Iterating an int-valued-key dict yields its KEYS at their real
             * type — an enum key must bind at CT_ENUM with its decl (a bare
             * CT_INT here reached emit_enum_cname(NULL), the documented
             * segfault) and a char key at its LT_CHAR type so rendering stays
             * a char. The list/set arm below is the template. */
            const struct velo_lang_type *key = tsubst_resolve(iter->rtype->key);
            if (sdecl_out != NULL) {
                *sdecl_out = key != NULL ? key->sdecl : NULL;
            }
            if (type_out != NULL) {
                *type_out = key;
            }
            return ctype_of_type(key);
        }
        if (iter != NULL && ctype_of(iter) == CT_STRING) {
            /* Iterating a string yields 1-char strings; iterating a BYTES
             * yields each byte as an int (design §4.7 —
             * type_is_bytes reader 2, the checker's iter_elem_type twin). */
            return type_is_bytes(iter->rtype) ? CT_INT : CT_STRING;
        }
        if (iter != NULL && ctype_of(iter) == CT_FILE) {
            return CT_STRING; /* ITER-FILE: `for line in f` yields
                                  each line as a str, newline stripped
                                  (matches iter_elem_type's TY_FILE arm) */
        }
        if (iter != NULL && b->kind == VELO_AST_FOR &&
            ctype_of(iter) == CT_CHAN && iter->rtype != NULL) {
            /* `for msg in ch`: the loop var is the channel's
             * ELEMENT, typed exactly as the `x = recv(ch)` binding it
             * lowers like (the recv call's rtype IS the element type). */
            const struct velo_lang_type *elem =
                tsubst_resolve(iter->rtype->elem);
            if (sdecl_out != NULL) {
                *sdecl_out = elem != NULL ? elem->sdecl : NULL;
            }
            if (type_out != NULL) {
                *type_out = elem;
            }
            return ctype_of_type(elem);
        }
        if (iter != NULL && ctype_of(iter) == CT_ARRAY && iter->rtype != NULL) {
            /* Iterating a rank-1 Array/Tensor yields the WIDENED compute
             * scalar — a bare float or int, never a slot and never a
             * sdecl/type_out (ITER-ARRAY, DEC-ITER-3). array_is_float_class
             * is the ONE site this and array_accessor both read (dtype.h's
             * velo_dtype_class rule), and array_elem_type is the checker's
             * own twin of the same rule, so the loop var's ctype here, the
             * accessor natively emitted for it, and its static type in the
             * checker all agree by construction. */
            return array_is_float_class(iter->rtype) ? CT_FLOAT : CT_INT;
        }
        if (iter != NULL &&
            (ctype_of(iter) == CT_LIST_I64 || ctype_of(iter) == CT_SET_I64 ||
             ctype_of(iter) == CT_SET_STR || ctype_of(iter) == CT_SET_STRUCT) &&
            iter->rtype != NULL) {
            const struct velo_lang_type *elem =
                tsubst_resolve(iter->rtype->elem);
            if (sdecl_out != NULL) {
                *sdecl_out = elem != NULL ? elem->sdecl : NULL;
            }
            if (type_out != NULL) {
                *type_out = elem;
            }
            return ctype_of_type(elem);
        }
        return CT_INT; /* a range loop variable, or a dict[int,int] int key */
    }
    if (b->b == NULL && (b->a == NULL || b->kind != VELO_AST_LET)) {
        /* Unreachable by grammar (a LET/ASSIGN binding has a value, or --
         * the value-less `mut f: T` -- an annotation); stated so
         * the analyzer's null path is closed rather than assumed. */
        return CT_INT;
    }
    if (b->kind == VELO_AST_ASSIGN) {
        /* `name = None` is typed from the TARGET, not the value. A None node
         * carries no useful ctype of its own (ctype_of answers CT_INT), so
         * typing the rebinding from the RHS mints an `int64_t` slot and the
         * emitter — which correctly lowers the value at the TARGET's ctype —
         * then assigns a velo_cgproto (or a struct pointer) into it. That is
         * uncompilable C.
         *
         * Long latent for a struct target (`d = None` emits `d___R___2 = NULL`,
         * an int-from-pointer error) but masked for a sum/protocol, because
         * such a program also had to DECLINE somewhere else; widening the
         * `cgproto == None` gate removed that accidental mask, so the rebinding
         * had to be typed properly rather than left to it.
         *
         * A None-typed CALL is the same value (`c = noop(4)` on a
         * `mut c: Circle` minted `int64_t c___R___2`), when the target takes
         * None — none_call_fills_slot, the predicate lower_native_expr_to
         * lowers it by, so the slot and its `(call, NULL)` agree. */
        if (b->a != NULL && (b->b->kind == VELO_AST_NONE ||
                             none_call_fills_slot(b->b, ctype_of(b->a)))) {
            if (sdecl_out != NULL) {
                *sdecl_out = nominal_decl(b->a->rtype);
            }
            if (type_out != NULL) {
                *type_out = b->a->rtype;
            }
            return ctype_of(b->a);
        }
        /* `name = value` — b->a is the target IDENT, not an annotation; the
         * type is the checker's BINDING STAMP on it: the type
         * the name is bound at after the store -- an annotated local's
         * declared type (a variant into a sum local converts into ITS
         * allocation), an inferred local's retype the value's own (a struct
         * after a sum is a struct variable, never the sum's `velo_cgproto`
         * the later `w.r` cannot read). The compiler's ASSIGN arm reads the
         * same stamp for its row. A FRESH binding carries none (the checker
         * found no symbol to stamp): the value's type is the inferred one.
         * nominal_decl, not expr_struct: an inferred ENUM local (`d =
         * Dir.NORTH`) has an enum decl, which struct-only expr_struct returned
         * NULL for — and emit_enum_cname(NULL) segfaults. */
        const velo_ast_node_t *typed =
            b->a != NULL && b->a->rtype != NULL ? b->a : b->b;
        if (sdecl_out != NULL) {
            *sdecl_out = nominal_decl(typed->rtype);
        }
        if (type_out != NULL) {
            *type_out = typed->rtype;
        }
        return ctype_of(typed);
    }
    if (b->a != NULL) {
        if (sdecl_out != NULL) {
            *sdecl_out = annotation_struct(cg, b->a);
        }
        if (type_out != NULL) {
            *type_out = b->a->rtype;
        }
        return annotation_ctype(cg, b->a);
    }
    if (sdecl_out != NULL) {
        *sdecl_out = nominal_decl(b->b->rtype); /* struct OR enum (see above) */
    }
    if (type_out != NULL) {
        *type_out = b->b->rtype;
    }
    return ctype_of(b->b);
}

/* THE ONE NATIVE READER of the capture plan (capture_plan.h): the set of
 * lambda @p lam -- its captured locals in the order the env struct declares
 * them and `_make` takes them. A lambda the plan does not know is a loud
 * emitter failure (cg_fail, NULL), never an empty set: the gate's LAMBDA arm
 * then declines, and an emitter asking after the gate cannot reach it. */
const velo_lang_capture_set_t *
cg_lambda_caps(const cg_t *cg, const velo_ast_node_t *lam)
{
    const velo_lang_capture_set_t *cs =
        velo_lang_capture_plan_find(cg->capplan, lam);
    if (cs == NULL) {
        cg_fail_const(
            cg, lam, VELO_ERROR_LANG_RUNTIME,
            "internal: the capture plan has no entry for this lambda");
    }
    return cs;
}

/* The C operator for a native-int binary op, or NULL if not native-supported
 * (division / power / bitwise / and-or are excluded: they can error or need
 * value-semantics the plain operator lacks). A comparison yields C `int` 0/1;
 * this matches the interpreters only because the checker keeps a comparison in
 * boolean/condition context and never coerces its result into an `int` slot. */
const char *
native_binop(velo_token_kind_t op)
{
    switch (op) {
    case VELO_TOK_PLUS:
        return "+";
    case VELO_TOK_MINUS:
        return "-";
    case VELO_TOK_STAR:
        return "*";
    case VELO_TOK_LT:
        return "<";
    case VELO_TOK_LE:
        return "<=";
    case VELO_TOK_GT:
        return ">";
    case VELO_TOK_GE:
        return ">=";
    case VELO_TOK_EQ:
        return "==";
    case VELO_TOK_NE:
        return "!=";
    default:
        return NULL;
    }
}

/* The int_ops.h wrapping helper for an int64 `+` / `-` / `*`:
 * "velo_lang_iadd" / "velo_lang_isub" / "velo_lang_imul", the SAME three the
 * VM's ADD/SUB/MUL_INT opcodes call, or NULL for any other operator. `+=` /
 * `-=` map to their operator's helper. A raw C `a + b` on int64_t is UB on
 * overflow (an optimiser licence) unless the C is built with -fwrapv, and when
 * gcc folds a runtime subexpression away (`x - x + INT64_MAX + 1`) it is a
 * constant overflow that -Werror=overflow rejects; the helpers compute
 * unsigned and cast back (portable C11, MSVC included: no -fwrapv needed) and
 * inline to the same add/sub/imul at -O2. Read by every emitter site listed
 * in cg_binary_int_wraps' / cg_unary_int_wraps' / cg_assign_int_wraps' docs.
 */
const char *
cg_int_wrap_fn(velo_token_kind_t op)
{
    switch (op) {
    case VELO_TOK_PLUS:
    case VELO_TOK_PLUSEQ:
        return "velo_lang_iadd";
    case VELO_TOK_MINUS:
    case VELO_TOK_MINUSEQ:
        return "velo_lang_isub";
    case VELO_TOK_STAR:
    case VELO_TOK_STAREQ:
        return "velo_lang_imul";
    default:
        return NULL;
    }
}

/* Is @p ct an int64 arithmetic operand: an `int` (int64_t) or a `bool` (0/1,
 * widened by the helper's int64_t parameter, the VM's B2I)? */
static bool
ct_is_int_operand(cg_ctype_t ct)
{
    return ct == CT_INT || ct == CT_BOOL;
}

/* cg_binary_int_wraps without its constant-subtree test: an int64 `+ - *`
 * over int/bool operands. */
bool
cg_binary_int_wraps_shape(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_BINARY &&
           cg_int_wrap_fn(n->op) != NULL && ctype_of(n) == CT_INT &&
           ct_is_int_operand(ctype_of(n->a)) &&
           ct_is_int_operand(ctype_of(n->b));
}

/* Does BINARY @p n compute a RUNTIME int64 `+ - *` that must lower through
 * cg_int_wrap_fn's helper? An int result over int/bool operands,
 * not a constant subtree: one that folds (velo_ast_fold_int) without wrapping
 * keeps its raw operator, so it stays a C constant expression (a wrapping one
 * already prints its folded value, cg_fold_wrapped_int). Read by the BINARY
 * arm of lower_native_expr; its compound-assignment twin is cg_assign_int_wraps
 * (the `+=` / `-=` stores in codegen_stmt_lower.c / codegen_async_await.c), and
 * the unary `-` twin is cg_unary_int_wraps. */
bool
cg_binary_int_wraps(const velo_ast_node_t *n)
{
    if (!cg_binary_int_wraps_shape(n)) {
        return false;
    }
    velo_ast_fold_ctx_t fc = {0};
    int64_t v = 0;
    return velo_ast_fold_int(n, &fc, &v) != VELO_AST_FOLD_OK;
}

/* Does UNARY @p n negate a RUNTIME int: `-x` of an int/bool
 * operand that is not a constant subtree? Then it lowers through
 * velo_lang_ineg (`-INT64_MIN` wraps to itself, the VM's NEG_INT). A constant
 * operand keeps `(-c)` (the wrapping one prints its fold first). Read by the
 * UNARY arm of lower_native_expr. */
bool
cg_unary_int_wraps(const velo_ast_node_t *n)
{
    if (n == NULL || n->kind != VELO_AST_UNARY || n->op != VELO_TOK_MINUS ||
        ctype_of(n) != CT_INT || !ct_is_int_operand(ctype_of(n->a))) {
        return false;
    }
    velo_ast_fold_ctx_t fc = {0};
    int64_t v = 0;
    return velo_ast_fold_int(n, &fc, &v) != VELO_AST_FOLD_OK;
}

/* Is ASSIGN @p n an int64 `+=` / `-=` whose stored slot has ctype @p slot_ct
 *? Then the store is `slot = velo_lang_iadd/isub(slot, rhs)`
 * (cg_int_wrap_fn) instead of a raw `slot += rhs`. The CALLER names the slot's
 * ctype because each store site knows it differently (a local / field reads
 * ctype_of(n->a); a list / dict / Array element reads its element ctype).
 * Read by every compound store: the local and the two field arms, the list,
 * dict (scalar and struct key) and Array element arms of
 * codegen_stmt_lower.c, and the await / recv compound binds of
 * codegen_async_await.c / codegen_async_park.c. */
bool
cg_assign_int_wraps(const velo_ast_node_t *n, cg_ctype_t slot_ct)
{
    return n != NULL && n->kind == VELO_AST_ASSIGN &&
           cg_int_wrap_fn(n->op) != NULL && slot_ct == CT_INT;
}

/* The checked runtime helper a compound store @p n applies in a slot of ctype
 * @p slot_ct, for the operators that are neither a plain C infix
 * nor an int_ops.h wrap: `/=` (velo_cgdiv_f), `//=` (velo_cgfloordiv_i /
 * _f), `%=` (velo_cgmod_i / _f) and `**=` (velo_cgpow_i / _f) -- the SAME
 * helpers the binary operator lowers to (codegen_expr_binary.c's
 * binary_checked_fn), so the zero-divisor / negative-exponent faults match the
 * plain operators'. NULL for
 * `+= -= *=` (cg_assign_int_wraps' helper, or the raw infix on a float).
 * *@p threads_err says whether the helper takes the trailing `velo__err`
 * (velo_cgpow_f is infallible and does not). The caller spells
 * `fn(old, rhs[, velo__err])`; the old value is the read-first temp / the
 * target itself, as for `+=`. Read by every compound store:
 * compound_store_value and the Array element arm of codegen_stmt_lower.c, the
 * local arm, and store_may_fault (its store guard). */
const char *
cg_compound_checked_fn(const velo_ast_node_t *n, cg_ctype_t slot_ct,
                       bool *threads_err)
{
    *threads_err = true;
    if (n == NULL || n->kind != VELO_AST_ASSIGN) {
        return NULL;
    }
    bool flt = slot_ct == CT_FLOAT;
    switch (n->op) {
    case VELO_TOK_SLASHEQ:
        return "velo_cgdiv_f";
    case VELO_TOK_SLASHSLASHEQ:
        return flt ? "velo_cgfloordiv_f" : "velo_cgfloordiv_i";
    case VELO_TOK_PERCENTEQ:
        return flt ? "velo_cgmod_f" : "velo_cgmod_i";
    case VELO_TOK_STARSTAREQ:
        if (flt) {
            *threads_err = false;
            return "velo_cgpow_f";
        }
        return "velo_cgpow_i";
    case VELO_TOK_SHLEQ:
        return "velo_cgshl_i";
    case VELO_TOK_SHREQ:
        return "velo_cgshr_i";
    default:
        return NULL;
    }
}

/* The C operator character of a compound store that cg_assign_int_wraps and
 * cg_compound_checked_fn both decline: a float `+= -= *=`, or an int `|= &=
 * ^=` (plain C on int64_t, as the VM's BITOR/BITAND/BITXOR_INT). Read by
 * cg_compound_infix and by compound_store_value and the Array element arm of
 * codegen_stmt_lower.c. */
char
cg_compound_c_op(velo_token_kind_t op)
{
    switch (op) {
    case VELO_TOK_PLUSEQ:
        return '+';
    case VELO_TOK_MINUSEQ:
        return '-';
    case VELO_TOK_STAREQ:
        return '*';
    case VELO_TOK_PIPEEQ:
        return '|';
    case VELO_TOK_AMPEQ:
        return '&';
    case VELO_TOK_CARETEQ:
        return '^';
    default:
        assert(false && "internal: a compound store with no raw C infix");
        return '+';
    }
}

/* cg_compound_c_op as a spaced C compound store (` += `, ` |= `, ...). */
const char *
cg_compound_infix(velo_token_kind_t op)
{
    switch (cg_compound_c_op(op)) {
    case '-':
        return " -= ";
    case '*':
        return " *= ";
    case '|':
        return " |= ";
    case '&':
        return " &= ";
    case '^':
        return " ^= ";
    default:
        return " += ";
    }
}

/* Is @p op a compound operator the await / recv PARK binds spell (`x += await
 * h`, `x -= recv(ch)`; codegen_async_await.c / _park.c)? Only `+=` / `-=`:
 * those emitters write a raw `x op= v` and carry no fault latch for a checked
 * helper; any other compound over a park declines (the plain statement gate
 * refuses an await / recv expression). */
bool
cg_park_augassign(velo_token_kind_t op)
{
    return op == VELO_TOK_PLUSEQ || op == VELO_TOK_MINUSEQ;
}
