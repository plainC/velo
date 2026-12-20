/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_struct_closure.c
 * @brief C backend, struct declarations: function types and closures.
 *
 * The function-type typedefs and their forward declarations, the container
 * function duplicates, and the closure prototypes and helpers.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_expr_internal.h"
#include "velo/lang/codegen_gate_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */

/* Thread the closure-call context (matching a native signature: arena, then
 * files, then err) into a closure fn-pointer type / definition / call. */
static cx_node_t *
lower_closure_ctx_params(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo_arena_t *velo__arena"));
    if (cg->native_has_files) {
        cx_push(cg, seq, cx_text(cg, ", velo_lang_file_pool_t *velo__files"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, seq, cx_text(cg, ", velo_chan_pool_t *velo__chans"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, seq,
                cx_text(cg, ", velo_lang_socket_pool_t *velo__sockets"));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_text(cg, ", velo_error_code_t *velo__err"));
    }
    return seq;
}

/* The closure-call context as ARGUMENTS (the names lower_closure_ctx_params
 * declares, in its order): a forwarding call inside a thunk / the call
 * helper passes them on unchanged. */
static cx_node_t *
lower_closure_ctx_args(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "velo__arena"));
    if (cg->native_has_files) {
        cx_push(cg, seq, cx_text(cg, ", velo__files"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, seq, cx_text(cg, ", velo__chans"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, seq, cx_text(cg, ", velo__sockets"));
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq, cx_text(cg, ", velo__err"));
    }
    return seq;
}

/* The C type of recorded type @p t as a cx node (emit_native_type's payload:
 * the resolved type, its nominal decl, its ctype) -- a signature position, a
 * capture, a lambda parameter. Ends in the separator the speller writes. */
static cx_node_t *
cx_lt_type(cg_t *cg, uint16_t mod, const struct velo_lang_type *t)
{
    const struct velo_lang_type *r = tsubst_resolve(t);
    return cx_delegate2(cg, cx_emit_native_type, mod,
                        r != NULL ? r->sdecl : NULL, NULL, r,
                        (int)ctype_of_type(r), NULL);
}

/* The registered mangle of function type @p t, or "" after a cg_fail -- the
 * tail of `velo_cgfn_<m>` / `velo_cgclosure_<m>`. Every closure-helper head
 * names its type through here, so a lambda / thunk / value whose type the
 * registry does not know fails loudly instead of naming a typedef that was
 * never emitted (fn_type_native keeps the gates from admitting one). */
const char *
fn_mangle_of(cg_t *cg, const struct velo_lang_type *t)
{
    int fi = fn_sig_index(cg, t);
    if (fi < 0) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "internal: a function value's type was not registered "
                "before its helper was emitted");
        return "";
    }
    return cg->fnsigs[fi].mangle;
}

/* @ref container_fn_dup_pfx (codegen_stmt_internal.h). */
const char *
container_fn_dup_pfx(cg_ctype_t ft)
{
    switch (ft) {
    case CT_LIST_I64:
        return "velo_cglist_fn_dup_";
    case CT_DICT_SI:
        return "velo_cgdict_si_fn_dup_";
    case CT_DICT_II:
        return "velo_cgdict_ii_fn_dup_";
    default:
        return NULL;
    }
}

/* The container-of-function-value dup of signature @p m for container kind
 * @p ft: `<pfx><m>___I___rec(arena, src, seen)` rebuilds the
 * container, re-minting each element / value record through
 * velo_cgclosure_copy_<m>___I___rec with the SHARED seen-map (a record reached
 * twice copies once; a str key is duped, an int key copied), plus the public
 * `<pfx><m>(arena, src)` seeding a fresh map -- velo_cglist_proto_dup's
 * wrapper / worker split, one element kind over. Both `static inline`: the
 * forward block emits every signature's dups whether or not a crossing uses
 * them; an unused one is covered by the parity flags' demotion (a program)
 * or the helper GC (a library or module unit, codegen_gc.c). */
static void
push_container_fn_dup(cg_t *cg, cx_node_t *seq, cg_ctype_t ft, const char *m)
{
    const char *pfx = container_fn_dup_pfx(ft);
    const char *ctn = container_c_type(ft);
    cx_push(cg, seq,
            cx_textf(cg,
                     "static inline %s *\n%s%s" VELO_MANGLE_JOINT_INTERNAL
                     "rec(velo_arena_t *velo__arena, "
                     "const %s *velo__s, velo_cgdict_ii *velo__seen)\n{\n"
                     "    if (velo__s == NULL) {\n        return NULL;\n"
                     "    }\n"
                     "    %s *velo__hit = (%s *)velo_cgseen_get(velo__seen, "
                     "velo__s);\n"
                     "    if (velo__hit != NULL) {\n"
                     "        return velo__hit;\n    }\n",
                     ctn, pfx, m, ctn, ctn, ctn));
    if (ft == CT_LIST_I64) {
        cx_push(cg, seq,
                cx_text(cg, "    velo_list_i64 *velo__r = velo_cglist_i64_new("
                            "velo__arena, (const int64_t *)0, 0);\n"));
    } else if (ft == CT_DICT_SI) {
        cx_push(cg, seq,
                cx_text(cg,
                        "    velo_cgdict *velo__r = velo_cgdict_new("
                        "velo__arena, (velo_cgstr **)0, (const int64_t *)0, "
                        "0);\n"));
    } else {
        cx_push(cg, seq,
                cx_text(cg,
                        "    velo_cgdict_ii *velo__r = velo_cgdict_ii_new("
                        "velo__arena, (const int64_t *)0, (const int64_t *)0, "
                        "0);\n"));
    }
    /* Recorded before the element loop, as the struct-container
     * copy does. */
    cx_push(cg, seq,
            cx_text(cg, "    (void)velo_cgseen_put(velo__arena, velo__seen, "
                        "velo__s, velo__r);\n"
                        "    for (int64_t velo__k = 0; velo__k < "
                        "velo__s->velo__len; velo__k++) {\n"));
    if (ft == CT_LIST_I64) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "        velo_cglist_i64_append(velo__arena, velo__r, "
                         "(int64_t)(uintptr_t)"
                         "velo_cgclosure_copy_%s" VELO_MANGLE_JOINT_INTERNAL
                         "rec("
                         "velo__arena, (velo_cgclosure_%s *)(uintptr_t)"
                         "velo__s->velo__items[velo__k], velo__seen));\n",
                         m, m));
    } else {
        cx_push(
            cg, seq,
            cx_textf(
                cg,
                ft == CT_DICT_SI
                    ? "        velo_cgdict_copy_entry(velo__arena, velo__r, "
                      "velo__s, velo__k, "
                      "(int64_t)(uintptr_t)"
                      "velo_cgclosure_copy_%s" VELO_MANGLE_JOINT_INTERNAL "rec("
                      "velo__arena, (velo_cgclosure_%s *)(uintptr_t)"
                      "velo__s->velo__values[velo__k], velo__seen));\n"
                    : "        velo_cgdict_ii_set(velo__arena, velo__r, "
                      "velo__s->velo__keys[velo__k], "
                      "(int64_t)(uintptr_t)"
                      "velo_cgclosure_copy_%s" VELO_MANGLE_JOINT_INTERNAL "rec("
                      "velo__arena, (velo_cgclosure_%s *)(uintptr_t)"
                      "velo__s->velo__values[velo__k], velo__seen));\n",
                m, m));
    }
    cx_push(cg, seq,
            cx_textf(cg,
                     "    }\n    return velo__r;\n}\n"
                     "static inline %s *\n%s%s(velo_arena_t *velo__arena, "
                     "const %s *velo__s)\n{\n"
                     "    velo_cgdict_ii *velo__seen = velo_cgdict_ii_new("
                     "velo__arena, (const int64_t *)0, (const int64_t *)0, "
                     "0);\n"
                     "    return %s%s" VELO_MANGLE_JOINT_INTERNAL
                     "rec(velo__arena, velo__s, velo__seen);\n"
                     "}\n",
                     ctn, pfx, m, ctn, pfx, m));
}

/* THE RECORD'S FORWARD NAMES: `typedef struct
 * velo_cgclosure_<m> velo_cgclosure_<m>;` per registered function type,
 * emitted before the tuple typedefs -- a function value is a POINTER to its
 * record, so a tuple position, a struct field and another signature's
 * parameter all name the record before its body exists.
 *
 * THE CROSSING COPY'S ENTRY POINTS (docs/function-values-
 * design.md §3.4) follow the names, since a tuple shape's `_copy`, a struct's
 * copy fn and the spawn / fulfill sites all call them before the record body
 * exists:
 *
 *   struct velo_cgcaplayout { void *(*velo__copy)(arena, const void *, seen) };
 *   static inline velo_cgclosure_<m> *velo_cgclosure_copy_<m>___I___rec(arena,
 *                                        velo_cgclosure_<m> *, seen);
 *   static inline velo_cgclosure_<m> *velo_cgclosure_copy_<m>(arena, c)
 *                                        { seed a seen-map; __rec }
 *   <the List / Dict-of-<m> dups, push_container_fn_dup>
 *
 * A record's `velo__layout` word names its lambda's `struct velo_cgcaplayout`
 * (the native "runtime layout table" closure.h left for S4: one word, the
 * per-lambda copy), NULL for a capture-less static record; the dispatcher
 * `__rec` (defined in emit_fn_typedefs, once the record is complete) shares a
 * NULL-layout record and calls the layout's copy otherwise. Everything here
 * is `static inline`: emitted for every registered signature whether or not
 * the program crosses one (no reachability census to drift), silent when
 * unused. */
void
emit_fn_forward_typedefs(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    for (int i = 0; i < cg->nfnsigs; i++) {
        const char *m = cg->fnsigs[i].mangle;
        cx_push(cg, seq,
                cx_textf(cg,
                         "typedef struct velo_cgclosure_%s "
                         "velo_cgclosure_%s;\n",
                         m, m));
    }
    if (cg->nfnsigs > 0) {
        cx_push(cg, seq,
                cx_text(cg, "struct velo_cgcaplayout {\n"
                            "    void *(*velo__copy)(velo_arena_t *, const "
                            "void *, velo_cgdict_ii *);\n};\n"));
    }
    for (int i = 0; i < cg->nfnsigs; i++) {
        const char *m = cg->fnsigs[i].mangle;
        cx_push(
            cg, seq,
            cx_textf(
                cg,
                "static inline velo_cgclosure_%s *"
                "velo_cgclosure_copy_%s" VELO_MANGLE_JOINT_INTERNAL
                "rec(velo_arena_t *, "
                "velo_cgclosure_%s *, velo_cgdict_ii *);\n"
                "static inline velo_cgclosure_%s *\n"
                "velo_cgclosure_copy_%s(velo_arena_t *velo__arena, "
                "velo_cgclosure_%s *velo__c)\n{\n"
                "    velo_cgdict_ii *velo__seen = velo_cgdict_ii_new("
                "velo__arena, (const int64_t *)0, (const int64_t *)0, "
                "0);\n"
                "    return velo_cgclosure_copy_%s" VELO_MANGLE_JOINT_INTERNAL
                "rec(velo__arena, "
                "velo__c, velo__seen);\n}\n",
                m, m, m, m, m, m, m));
        push_container_fn_dup(cg, seq, CT_LIST_I64, m);
        push_container_fn_dup(cg, seq, CT_DICT_SI, m);
        push_container_fn_dup(cg, seq, CT_DICT_II, m);
    }
    if (cg->nfnsigs > 0) {
        cx_push(cg, seq, cx_text(cg, "\n"));
    }
    cx_write(cg, seq);
}

/* THE TYPED ABI OVER THE RECORD (S3, docs/function-values-
 * design.md §3.1-§3.2): per registered function type, in registry
 * (dependency) order,
 *
 *   typedef R velo_cgfn_<m>(ctx..., velo_cgclosure_<m> *, P0, P1);
 *   struct velo_cgclosure_<m> { const void *velo__owner;
 *                               const void *velo__layout;
 *                               velo_cgfn_<m> *velo__fn;
 *                               int velo__spawn; };
 *   static inline R velo_cgcall_<m>(ctx..., velo_cgclosure_<m> *velo__f,
 *                                   P0 velo__a0, P1 velo__a1)
 *   { return velo__f->velo__fn(ctx..., velo__f, velo__a0, velo__a1); }
 *
 * A function value is a POINTER to its record: the three header words of
 * closure.h's `struct velo_lang_closure` {owner, layout, fn} plus the native
 * SPAWN ENTRY (fnval_spawn_id: 0 runs `fn` in place, else the arm a call
 * that can wait spawns, lower_native_fnval_dispatch_spawn), the captures
 * after them in a per-lambda `struct velo_cgrec_<i>` whose first member is
 * this header (emit_closure_helpers) -- one 8-byte slot in a local, a list
 * / dict element, a tuple position and a struct field alike. The function
 * type is the prototype every helper is declared with (`static
 * velo_cgfn_<m> velo_cglambda_<i>;`), so the C compiler checks each typed
 * head against the ABI its value is called through, and every
 * call goes through velo_cgcall_<m>, which reads the callee ONCE (the
 * function's own parameter) -- any callee expression lowers, not only a
 * place. Emitted after the enum definitions and the tuple typedefs (a
 * position may be either, by value) and before the struct definitions; a
 * struct position is a pointer, so it is forward-declared right here. */
void
emit_fn_typedefs(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    for (int i = 0; i < cg->nfnsigs; i++) {
        const struct velo_lang_type *t = cg->fnsigs[i].type;
        const char *m = cg->fnsigs[i].mangle;
        for (uint32_t k = 0; k <= t->nelems; k++) {
            const struct velo_lang_type *pos =
                tsubst_resolve(k < t->nelems ? t->elems[k] : t->elem);
            if (pos != NULL && ctype_of_type(pos) == CT_STRUCT &&
                pos->sdecl != NULL && !pos->sdecl->flag) {
                cx_push(cg, seq, cx_text(cg, "struct "));
                cx_push(cg, seq,
                        cx_delegate2(cg, cx_emit_struct_cname,
                                     pos->sdecl->mod_id, pos->sdecl, NULL, pos,
                                     0, NULL));
                cx_push(cg, seq, cx_text(cg, ";\n"));
            }
        }
        cx_push(cg, seq, cx_text(cg, "typedef "));
        cx_push(cg, seq, cx_lt_type(cg, 0, t->elem));
        cx_push(cg, seq, cx_textf(cg, "velo_cgfn_%s(", m));
        cx_push(cg, seq, lower_closure_ctx_params(cg));
        cx_push(cg, seq, cx_textf(cg, ", velo_cgclosure_%s *", m));
        for (uint32_t k = 0; k < t->nelems; k++) {
            cx_push(cg, seq, cx_text(cg, ", "));
            cx_push(cg, seq, cx_lt_type(cg, 0, t->elems[k]));
        }
        cx_push(cg, seq,
                cx_textf(cg,
                         ");\nstruct velo_cgclosure_%s {\n"
                         "    const void *velo__owner;\n"
                         "    const void *velo__layout;\n"
                         "    velo_cgfn_%s *velo__fn;\n"
                         "    int velo__spawn;\n"
                         "};\nstatic inline ",
                         m, m));
        cx_push(cg, seq, cx_lt_type(cg, 0, t->elem));
        cx_push(cg, seq, cx_textf(cg, "\nvelo_cgcall_%s(", m));
        cx_push(cg, seq, lower_closure_ctx_params(cg));
        cx_push(cg, seq, cx_textf(cg, ", velo_cgclosure_%s *velo__f", m));
        for (uint32_t k = 0; k < t->nelems; k++) {
            cx_push(cg, seq, cx_text(cg, ", "));
            cx_push(cg, seq, cx_lt_type(cg, 0, t->elems[k]));
            cx_push(cg, seq, cx_textf(cg, "velo__a%u", k));
        }
        /* A NULL callee is a FAULTED callee expression -- `o.f(x)` on a None
         * `o`, `fs[i](x)` out of range: the read set velo__err and handed
         * back the zero pointer (velo_cgfault_kind's comma form). The call
         * must not run (the VM faults before CALL_VALUE), so it yields the
         * zero of its return type and the caller's err check unwinds -- it
         * dereferenced NULL and SEGFAULTED before (found by the
         * F6 review probes; `fs[0](1)` on an empty list was the same
         * pre-existing hole). A function value is never NULL otherwise;
         * should a future path hand one over with no fault latched, the
         * guard latches one rather than return a silent zero (the
         * review's ask) -- loud, never a wrong answer. Without an error
         * channel (no fallible construct in the program) no read can fault,
         * so no NULL can arrive. */
        cx_push(cg, seq, cx_text(cg, ")\n{\n    if (velo__f == NULL) {\n"));
        if (cg->native_has_fallible) {
            cx_push(cg, seq,
                    cx_text(cg, "        if (*velo__err == VELO_SUCCESS) {\n"
                                "            *velo__err = "
                                "VELO_ERROR_LANG_RUNTIME;\n"
                                "        }\n"));
        }
        cx_push(cg, seq, cx_text(cg, "        return ("));
        cx_push(cg, seq, cx_lt_type(cg, 0, t->elem));
        cx_push(cg, seq,
                cx_text(cg, "){0};\n    }\n    return velo__f->velo__fn("));
        cx_push(cg, seq, lower_closure_ctx_args(cg));
        cx_push(cg, seq, cx_text(cg, ", velo__f"));
        for (uint32_t k = 0; k < t->nelems; k++) {
            cx_push(cg, seq, cx_textf(cg, ", velo__a%u", k));
        }
        cx_push(cg, seq, cx_text(cg, ");\n}\n\n"));
        /* THE CROSSING COPY'S DISPATCHER (prototyped in the
         * forward block): a NULL record (a faulted read) or a capture-less
         * STATIC record (owner NULL, immortal) is shared; a minted record
         * copies through its lambda's velo_cgcaplayout. A MINTED record with
         * no layout -- a lambda whose captures are not boundary-copyable
         * (lambda_caps_cross_ok false), which every admission
         * (fn_sig_crosses_boundary_ok) keeps away from here -- is never
         * shared behind the gate's back: it comes back NULL, and a NULL
         * function value faults at its call (velo_cgcall_<m>'s guard; the
         * posture a faulted callee read already has), loud, never a record
         * pointing into a dead arena. The record is complete here, so its
         * words can be read. */
        cx_push(cg, seq,
                cx_textf(cg,
                         "static inline velo_cgclosure_%s *\n"
                         "velo_cgclosure_copy_%s" VELO_MANGLE_JOINT_INTERNAL
                         "rec(velo_arena_t *velo__arena, "
                         "velo_cgclosure_%s *velo__c, velo_cgdict_ii "
                         "*velo__seen)\n{\n"
                         "    if (velo__c == NULL || velo__c->velo__owner == "
                         "NULL) {\n        return velo__c;\n    }\n"
                         "    if (velo__c->velo__layout == NULL) {\n"
                         "        return NULL;\n    }\n"
                         "    return ((const struct velo_cgcaplayout *)"
                         "velo__c->velo__layout)->velo__copy(velo__arena, "
                         "velo__c, velo__seen);\n}\n\n",
                         m, m, m));
    }
    cx_write(cg, seq);
}

/* THE THREE CLOSURE-HELPER HEADS, each written twice
 * by emit_closure_helpers -- once in the prototype block, once above its
 * body -- from this one copy, so the two can never disagree. @p sep sits
 * between the return type and the name: " " in a prototype, "\n" above a
 * body. None writes the closing `;` / body. The function
 * heads are TYPED from the value's recorded function type (a lambda's
 * `rtype`, a value task's read), and the prototype block declares the
 * function helpers through the ABI typedef instead (fn_proto_head). */

/* `static R velo_cglambda_<li>(ctx..., velo_cgclosure_<m> *velo__self, P0
 * p0, P1 p1)`: the parameter types are the lambda's function type's, the
 * names its own; @c velo__self is the record the call went through (its
 * captures follow the header, struct velo_cgrec_<li>). */
static void
push_lambda_fn_head(cg_t *cg, cx_node_t *seq, const char *sep, int li,
                    const velo_ast_node_t *lam)
{
    const struct velo_lang_type *ft = tsubst_resolve(lam->rtype);
    cx_push(cg, seq, cx_text(cg, "static "));
    cx_push(cg, seq, cx_lt_type(cg, 0, ft != NULL ? ft->elem : NULL));
    cx_push(cg, seq, cx_textf(cg, "%svelo_cglambda_%d(", sep, li));
    cx_push(cg, seq, lower_closure_ctx_params(cg));
    cx_push(cg, seq,
            cx_textf(cg, ", velo_cgclosure_%s *velo__self",
                     fn_mangle_of(cg, lam->rtype)));
    for (size_t i = 0; i < lam->items.count; i++) {
        const velo_ast_node_t *prm = lam->items.items[i];
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq,
                cx_lt_type(cg, 0,
                           ft != NULL && ft->elems != NULL && i < ft->nelems
                               ? ft->elems[i]
                               : NULL));
        cx_push(cg, seq, cx_ident(cg, prm->text, prm->text_len));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
}

/* `static velo_cgclosure_<m> *velo_cglambda_<li>_make(velo_arena_t
 * *velo__arena, <C0> <cap0>, ...)`, one typed parameter per capture (the
 * plan's type, the checker's stamp on the read that captures it). */
static void
push_lambda_make_head(cg_t *cg, cx_node_t *seq, const char *sep, int li,
                      const velo_ast_node_t *lam,
                      const velo_lang_capture_set_t *cs)
{
    cx_push(cg, seq,
            cx_textf(cg,
                     "static velo_cgclosure_%s *%svelo_cglambda_%d_make("
                     "velo_arena_t "
                     "*velo__arena",
                     fn_mangle_of(cg, lam->rtype), sep, li));
    for (uint32_t c = 0; c < cs->count; c++) {
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq, cx_lt_type(cg, 0, cs->caps[c].type));
        cx_push(cg, seq, cx_ident(cg, cs->caps[c].name, cs->caps[c].name_len));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
}

/* `static R velo_cgthunk_<task>(ctx..., velo_cgclosure_<m> *velo__self, P0
 * velo__x0, ...)` -- the parameters and return spelled exactly as the
 * task's own prototype spells them (param_struct / param_ctype,
 * task_ret_*), so the forwarding call inside compiles against it unchanged;
 * @p ft is the value's recorded function type (its record's <m>). */
static void
push_thunk_head(cg_t *cg, cx_node_t *seq, const char *sep,
                const velo_ast_node_t *t, const struct velo_lang_type *ft)
{
    cx_push(cg, seq, cx_text(cg, "static "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_type, t->mod_id,
                         task_ret_struct(cg, t), NULL, task_ret_type(t),
                         (int)task_ret_ctype(cg, t), NULL));
    cx_push(cg, seq, cx_text(cg, sep));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, t->mod_id, t,
                         "velo_cgthunk_", NULL, 0, NULL));
    cx_push(cg, seq, cx_text(cg, "("));
    cx_push(cg, seq, lower_closure_ctx_params(cg));
    cx_push(
        cg, seq,
        cx_textf(cg, ", velo_cgclosure_%s *velo__self", fn_mangle_of(cg, ft)));
    for (size_t i = 0; i < t->items.count; i++) {
        const velo_ast_node_t *p = t->items.items[i];
        cx_push(cg, seq, cx_text(cg, ", "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_type, t->mod_id,
                             param_struct(cg, p), NULL, param_type(p),
                             (int)param_ctype(cg, p), NULL));
        cx_push(cg, seq, cx_textf(cg, "velo__x%zu", i));
    }
    cx_push(cg, seq, cx_text(cg, ")"));
}

/* A function helper's PROTOTYPE through its ABI typedef: `static
 * velo_cgfn_<m> <name>;` -- the definition below it spells the typed head,
 * and the C compiler refuses a mismatch ("conflicting types"). @p ft is the
 * value's recorded function type. */
static void
push_fn_proto_head(cg_t *cg, cx_node_t *seq, const struct velo_lang_type *ft)
{
    cx_push(cg, seq,
            cx_textf(cg, "static velo_cgfn_%s ", fn_mangle_of(cg, ft)));
}

/* A thunk's static record name: `velo_cgthunk_<task>_rec` (the thunk's own
 * module-qualified name plus a suffix, so two modules' tasks never share
 * one). */
static void
push_thunk_rec_name(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *t)
{
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_user_name_pfx, t->mod_id, t,
                         "velo_cgthunk_", NULL, 0, NULL));
    cx_push(cg, seq, cx_text(cg, VELO_MANGLE_JOINT_INTERNAL "rec"));
}

/* Whether a lambda with capture set @p cs gets a CROSSING COPY natively:
 * every capture's type is boundary-copyable
 * (capture_type_crosses_boundary_ok, the per-capture half of the FUNC
 * crossing admission fn_sig_crosses_boundary_ok). Read by the prototype
 * block, `_make` (the layout word) and the `_copy` body, so the three agree:
 * a lambda that fails it keeps a NULL layout word, and every crossing of its
 * signature is declined by the gate (the predicate fails for the signature
 * too), so velo_cgclosure_copy_<m>___I___rec never meets its record. */
static bool
lambda_caps_cross_ok(const cg_t *cg, const velo_lang_capture_set_t *cs)
{
    if (cs->count == 0) {
        return false; /* a static record: nothing to copy, layout NULL */
    }
    for (uint32_t c = 0; c < cs->count; c++) {
        if (!capture_type_crosses_boundary_ok(cg, cs->caps[c].type)) {
            return false;
        }
    }
    return true;
}

/* THE PROTOTYPE BLOCK: every lambda function, its
 * `_make` and every thunk is declared before the FIRST helper body, because
 * a body may name a helper defined after it -- an outer lambda's body builds
 * an inner lambda (`velo_cglambda_<outer>_make` comes first: the registry
 * numbers the outer lambda before walking its body, and that index is its
 * name), and a lambda body may build a task's thunk. Without it the C
 * compiler would see an implicit declaration, then conflicting types.
 *
 * It also DEFINES the static records of the capture-less
 * values (closure.h: owner and layout NULL, one per capture-less lambda --
 * `velo_cglambda_<i>_rec` -- and per task read as a value --
 * `velo_cgthunk_<task>_rec`): each needs only its function's prototype,
 * declared just above it, and is never written. */
static void
emit_closure_prototypes(cg_t *cg, cx_node_t *seq)
{
    for (int li = 0; li < cg->nlambdas; li++) {
        const velo_ast_node_t *lam = cg->lambdas[li];
        /* The captures are the plan's (capture_plan.h): the
         * prototype's `_make` parameters are the same entries, in the same
         * order, as the definition's below. */
        const velo_lang_capture_set_t *cs = cg_lambda_caps(cg, lam);
        if (cs == NULL) {
            break;
        }
        if (fn_sig_index(cg, lam->rtype) < 0) {
            continue; /* declined by the gate (fn_type_native): no helper */
        }
        push_fn_proto_head(cg, seq, lam->rtype);
        cx_push(cg, seq, cx_textf(cg, "velo_cglambda_%d;\n", li));
        push_lambda_make_head(cg, seq, "", li, lam, cs);
        cx_push(cg, seq, cx_text(cg, ";\n"));
        if (lambda_caps_cross_ok(cg, cs)) {
            /* The crossing copy and the layout word that names it: the record's
             * `velo__layout` points at this static, the per-signature
             * dispatcher reads the copy off it. */
            cx_push(cg, seq,
                    cx_textf(cg,
                             "static void *velo_cglambda_%d_copy(velo_arena_t "
                             "*, const void *, velo_cgdict_ii *);\n"
                             "static const struct velo_cgcaplayout "
                             "velo_cgcaplayout_%d = {velo_cglambda_%d_copy};\n",
                             li, li, li));
        }
        if (cs->count == 0) {
            const char *m = fn_mangle_of(cg, lam->rtype);
            cx_push(cg, seq,
                    cx_textf(cg,
                             "static velo_cgclosure_%s velo_cglambda_%d_rec = "
                             "{NULL, NULL, velo_cglambda_%d, %d};\n",
                             m, li, li, fnval_spawn_id(cg, li, -1)));
        }
    }
    /* A thunk record is minted for every task a default names, and read
     * only where a call or construction omits that argument, so it may go
     * unread: kept quiet for the generated C's -Werror. */
    if (cg->nvalue_tasks > 0) {
        cx_push(cg, seq,
                cx_text(cg, "#ifndef VELO_CG_MAYBE_UNUSED\n"
                            "#if defined(__GNUC__)\n"
                            "#define VELO_CG_MAYBE_UNUSED "
                            "__attribute__((unused))\n"
                            "#else\n"
                            "#define VELO_CG_MAYBE_UNUSED\n"
                            "#endif\n"
                            "#endif\n"));
    }
    for (int vi = 0; vi < cg->nvalue_tasks; vi++) {
        const velo_ast_node_t *t = cg->value_tasks[vi];
        const struct velo_lang_type *ft = cg->value_task_types[vi];
        if (fn_sig_index(cg, ft) < 0) {
            continue; /* declined by the gate (task_value_native): no thunk */
        }
        push_fn_proto_head(cg, seq, ft);
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, t->mod_id, t,
                             "velo_cgthunk_", NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_push(cg, seq,
                cx_textf(cg, "static VELO_CG_MAYBE_UNUSED velo_cgclosure_%s ",
                         fn_mangle_of(cg, ft)));
        push_thunk_rec_name(cg, seq, t);
        cx_push(cg, seq, cx_text(cg, " = {NULL, NULL, "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, t->mod_id, t,
                             "velo_cgthunk_", NULL, 0, NULL));
        cx_push(cg, seq, cx_textf(cg, ", %d};\n", fnval_spawn_id(cg, -1, vi)));
    }
    cx_push(cg, seq, cx_text(cg, "\n"));
}

/* The body of a helper whose record carries a spawn entry: never called
 * (every call through a value that can reach it takes the dispatch's arm,
 * lower_native_fnval_dispatch_spawn), so it latches a fault and yields the
 * zero of @p ret rather than name a plain symbol the parking task does not
 * have. @p nparams names the parameters to void: @p lam's own, or the
 * thunk's `velo__x<i>`. */
static void
push_spawn_entry_stub(cg_t *cg, cx_node_t *seq, const velo_ast_node_t *lam,
                      size_t nparams, const struct velo_lang_type *ret)
{
    cx_push(cg, seq, cx_text(cg, "    (void)velo__self;\n"));
    cx_push(cg, seq, cx_text(cg, "    (void)velo__arena;\n"));
    if (cg->native_has_files) {
        cx_push(cg, seq, cx_text(cg, "    (void)velo__files;\n"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, seq, cx_text(cg, "    (void)velo__chans;\n"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, seq, cx_text(cg, "    (void)velo__sockets;\n"));
    }
    for (size_t i = 0; i < nparams; i++) {
        if (lam != NULL) {
            const velo_ast_node_t *prm = lam->items.items[i];
            cx_push(cg, seq, cx_text(cg, "    (void)"));
            cx_push(cg, seq, cx_ident(cg, prm->text, prm->text_len));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        } else {
            cx_push(cg, seq, cx_textf(cg, "    (void)velo__x%zu;\n", i));
        }
    }
    if (cg->native_has_fallible) {
        cx_push(cg, seq,
                cx_text(cg, "    if (*velo__err == VELO_SUCCESS) {\n"
                            "        *velo__err = VELO_ERROR_LANG_RUNTIME;\n"
                            "    }\n"));
    } else {
        cx_push(cg, seq, cx_text(cg, "    abort();\n"));
    }
    const struct velo_lang_type *r = tsubst_resolve(ret);
    cx_push(cg, seq, cx_text(cg, "    return "));
    cx_push(cg, seq,
            cx_delegate2(cg, cx_emit_native_zero, 0,
                         r != NULL ? r->sdecl : NULL, NULL, r,
                         (int)ctype_of_type(r), NULL));
    cx_push(cg, seq, cx_text(cg, ";\n}\n"));
}

/* A plain lambda's function body (its record runs `fn` in place): the
 * captures re-materialised as locals, then `return <body>` lowered in the
 * enclosing task's window. */
static void
emit_lambda_plain_body(cg_t *cg, cx_node_t *seq, int li,
                       const velo_ast_node_t *lam, const velo_ast_node_t *encl,
                       const velo_lang_capture_set_t *cs)
{
    uint32_t nc = cs->count;
    const velo_lang_capture_entry_t *caps = cs->caps;
    if (nc > 0) {
        cx_push(cg, seq,
                cx_textf(cg,
                         "    const struct velo_cgenv_%d *velo__env = "
                         "&((struct velo_cgrec_%d *)(void *)velo__self)"
                         "->velo__env;\n",
                         li, li));
        for (uint32_t c = 0; c < nc; c++) {
            cx_push(cg, seq, cx_text(cg, "    "));
            cx_push(cg, seq, cx_lt_type(cg, encl->mod_id, caps[c].type));
            cx_push(cg, seq, cx_ident(cg, caps[c].name, caps[c].name_len));
            cx_push(cg, seq, cx_text(cg, " = velo__env->"));
            cx_push(cg, seq, cx_ident(cg, caps[c].name, caps[c].name_len));
            cx_push(cg, seq, cx_text(cg, ";\n"));
        }
    } else {
        cx_push(cg, seq, cx_text(cg, "    (void)velo__self;\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    (void)velo__arena;\n"));
    if (cg->native_has_files) {
        cx_push(cg, seq, cx_text(cg, "    (void)velo__files;\n"));
    }
    if (cg->native_has_channels) {
        cx_push(cg, seq, cx_text(cg, "    (void)velo__chans;\n"));
    }
    if (cg->native_has_sockets) {
        cx_push(cg, seq, cx_text(cg, "    (void)velo__sockets;\n"));
    }
    /* the body is an EXPRESSION lowered outside any
     * statement window; the function-scope window sequences its
     * operands (the VM evaluates them left-to-right) and declares the
     * temps right here, at the body's top level. */
    int lam_indent = cg->indent;
    cg->indent = 1;
    /* THE LAMBDA'S FAULT SITE is the fault plan's (corollary 2 of the
     * position rule): none of its own — a fault in the body is blamed on
     * the statement that CALLS it, by that statement's own edge — so no
     * site is stamped here, whatever the cursor held from the last body
     * emitted. While the body is lowered cur_native_task is the ENCLOSING
     * task: that is also what chan_close_recyclable and cg_plan_exit would
     * read, safe today only because the checker rejects a `!` inside a
     * lambda. A parameter default's lambda is in the enclosing task's plan
     * too: velo_lang_plan_walk reports a default's lambdas after the body,
     * so a lambda the plan never reported still asserts in
     * cg_fault_site_index here. */
    const velo_ast_node_t *lam_task = cg->cur_native_task;
    int lam_site = cg->cur_fault_site;
    const velo_ast_node_t *lam_site_node = cg->cur_fault_node;
    cg->cur_native_task = encl;
    cg->cur_fault_site = cg_fault_site_index(cg, encl->mod_id, lam);
    cg->cur_fault_node = lam;
    cg_fn_seq_saved_t fn_seq;
    cg_fn_seq_open(cg, seq, encl->mod_id, &fn_seq);
    const struct velo_lang_type *lam_ft = tsubst_resolve(lam->rtype);
    const struct velo_lang_type *lam_ret =
        lam_ft != NULL ? tsubst_resolve(lam_ft->elem) : NULL;
    /* A comprehension in the body is built ahead of the return that
     * reads it, each build guarded by the fault latch as a statement's
     * is; a faulted build leaves the function through the zero return
     * below, as the VM never evaluates the rest of the expression. */
    const velo_ast_node_t *lam_hs[CG_MAX_COMP_HOISTS];
    const velo_ast_node_t *lam_body = lam->a;
    int lam_nh = cg_comp_hoists(&lam_body, 1, lam_hs);
    cx_node_t *lam_pre = NULL;
    cx_node_t *lam_decls = NULL;
    local_set_t lam_locals = {0};
    const local_set_t *lam_saved_locals = cg->locals;
    int lam_mark = 0;
    if (lam_nh > 0) {
        /* The comprehension's loop variables are function-scoped
         * locals of this C function, named and declared through the
         * allocation engine as a task body's are. */
        collect_locals(cg, encl->mod_id, lam->a, &lam_locals);
        cg->locals = &lam_locals;
        cg_alloc_reset(cg);
        lam_pre = cx_seq(cg);
        lam_decls = cx_seq(cg);
        cx_push(cg, seq, lam_decls);
        cg->indent = 1;
        lam_mark = hoist_comprehensions_open(cg, encl->mod_id, lam_pre, lam_hs,
                                             lam_nh);
        cx_push(cg, seq, lam_pre);
    }
    cx_push(cg, seq, cx_text(cg, "    return "));
    /* THE LAMBDA'S OWN RETURN is the one conversion site:
     * a body the checker let ADOPT the expected return (a struct /
     * None into a sum or protocol) is wrapped here, into the
     * signature's return ctype, as a task's `return` is; an int body
     * of a float return converts by C's own return conversion. */
    cx_push(
        cg, seq,
        lower_native_expr_to(cg, encl->mod_id, lam->a, ctype_of_type(lam_ret)));
    if (lam_nh > 0) {
        cx_push(cg, seq, cx_text(cg, ";\n"));
        cx_node_t *post = cx_seq(cg);
        hoist_comprehensions_close(cg, post, lam_nh, lam_mark);
        cx_push(cg, seq, post);
        cx_push(cg, seq, cx_text(cg, "    return "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_native_zero, encl->mod_id,
                             lam_ret != NULL ? lam_ret->sdecl : NULL, NULL,
                             lam_ret, (int)ctype_of_type(lam_ret), NULL));
    }
    if (lam_nh > 0) {
        for (cg_alloc_t *al = cg->alloc_head; al != NULL; al = al->next) {
            cx_push(cg, lam_decls, cx_text(cg, "    "));
            cx_push(cg, lam_decls,
                    cx_delegate2(cg, cx_emit_native_type, encl->mod_id,
                                 al->sdecl, NULL, al->ltype, al->ct, NULL));
            cx_push(cg, lam_decls,
                    cg_alloc_spelling(cg, al, al->name, al->len));
            cx_push(cg, lam_decls,
                    cx_textf(cg, " = %s;\n", ct_zero((cg_ctype_t)al->ct)));
        }
        cg->locals = lam_saved_locals;
        cg_alloc_off(cg);
        local_set_free(&lam_locals);
    }
    cg_fn_seq_close(cg, &fn_seq);
    cg->cur_fault_site = lam_site;
    cg->cur_fault_node = lam_site_node;
    cg->cur_native_task = lam_task;
    cg->indent = lam_indent;
    cx_push(cg, seq, cx_text(cg, ";\n}\n"));
}

/* One record type / function / constructor per lambda, plus a thunk per
 * task-as-value, after the prototype block (docs/function-
 * values-design.md §3.1). A lambda that captures is minted as a
 *
 *   struct velo_cgrec_<i> { velo_cgclosure_<m> velo__hdr;
 *                           struct velo_cgenv_<i> velo__env; };
 *
 * in the arena: the record header FIRST (a pointer to it is the function
 * value, and converts back to the whole record -- C11 6.7.2.1p15, so the
 * env is reached through the record's own type, never a cast-over view),
 * then each captured variable at its own C type (the plan's), re-
 * materialised as a local at the top of the lambda's function so the body
 * lowers like any other. A lambda capturing nothing is its static record
 * (emit_closure_prototypes). */
void
emit_closure_helpers(cg_t *cg)
{
    cx_node_t *seq = cx_seq(cg);
    emit_closure_prototypes(cg, seq);
    for (int li = 0; li < cg->nlambdas; li++) {
        const velo_ast_node_t *lam = cg->lambdas[li];
        const velo_ast_node_t *encl = cg->lambda_tasks[li];
        /* The captures are the plan's (capture_plan.h): the
         * env struct's fields, the re-materialised locals and the `_make`
         * parameters are its entries in its order -- the same order the
         * LAMBDA emit site passes them and the VM's MAKE_CLOSURE pushes
         * them. A registered lambda is gated, so the set is never NULL
         * here; an emitter asked for an unknown one has already failed. */
        const velo_lang_capture_set_t *cs = cg_lambda_caps(cg, lam);
        if (cs == NULL) {
            break;
        }
        /* THE REGISTRY IS THE ONE FILTER: a lambda whose
         * function type never registered (a position that is not native, a
         * read with no recorded type) was declined by the gate's LAMBDA arm
         * through fn_type_native -- the same registry test -- so nothing
         * references its helper, and spelling one would name a typedef that
         * does not exist. The prototype block skips it identically. */
        if (fn_sig_index(cg, lam->rtype) < 0) {
            continue;
        }
        uint32_t nc = cs->count;
        const velo_lang_capture_entry_t *caps = cs->caps;
        const char *m = fn_mangle_of(cg, lam->rtype);
        /* The crossing copy: emitted, and named by the
         * record's layout word, exactly when the prototype block declared it
         * (lambda_caps_cross_ok, the one predicate all three sites read). */
        bool copyable = lambda_caps_cross_ok(cg, cs);
        if (copyable) {
            /* the minted nested-container copies this lambda's
             * `_copy` names, written ahead of the (deferred) helper text. */
            for (uint32_t c = 0; c < nc; c++) {
                cg_copy_value_define(cg, caps[c].type);
            }
        }
        char lay[64];
        snprintf(lay, sizeof lay, "&velo_cgcaplayout_%d", li);
        if (nc > 0) {
            cx_push(cg, seq, cx_textf(cg, "struct velo_cgenv_%d {\n", li));
            for (uint32_t c = 0; c < nc; c++) {
                cx_push(cg, seq, cx_text(cg, "    "));
                cx_push(cg, seq, cx_lt_type(cg, encl->mod_id, caps[c].type));
                cx_push(cg, seq, cx_ident(cg, caps[c].name, caps[c].name_len));
                cx_push(cg, seq, cx_text(cg, ";\n"));
            }
            cx_push(cg, seq,
                    cx_textf(cg,
                             "};\nstruct velo_cgrec_%d {\n"
                             "    velo_cgclosure_%s velo__hdr;\n"
                             "    struct velo_cgenv_%d velo__env;\n"
                             "};\n",
                             li, m, li));
        }
        push_lambda_fn_head(cg, seq, "\n", li, lam);
        cx_push(cg, seq, cx_text(cg, "\n{\n"));
        int spawn_id = fnval_spawn_id(cg, li, -1);
        if (spawn_id != 0) {
            const struct velo_lang_type *sft = tsubst_resolve(lam->rtype);
            push_spawn_entry_stub(cg, seq, lam, lam->items.count,
                                  sft != NULL ? sft->elem : NULL);
        }
        if (spawn_id == 0) {
            emit_lambda_plain_body(cg, seq, li, lam, encl, cs);
        }
        push_lambda_make_head(cg, seq, "\n", li, lam, cs);
        cx_push(cg, seq, cx_text(cg, "\n{\n"));
        if (nc > 0) {
            cx_push(cg, seq,
                    cx_textf(cg,
                             /* CHECKED: the captures are
                                written through this pointer immediately below,
                                and the lambda body reads them back — so an
                                unchecked NULL was a write AND a later read
                                through it. A zeroed static of this record's
                                own shape keeps both well-defined while the
                                latch velo_cgalloc set unwinds the task. It is
                                SHARED: two tasks hitting OOM at once race on
                                it (the pre-S3 env fallback did too); the
                                latch unwinds both before either result is
                                trusted. The native velo__layout word names
                                the lambda's velo_cgcaplayout (its crossing
                                copy) when every capture is
                                boundary-copyable, else NULL: such a lambda's
                                signature never crosses (the gate declines it
                                on the same predicate, lambda_caps_cross_ok). */
                             "    struct velo_cgrec_%d *velo__r = "
                             "velo_cgalloc("
                             "velo__arena, sizeof *velo__r);\n"
                             "    if (velo__r == NULL) {\n"
                             "        static struct velo_cgrec_%d velo__oom;\n"
                             "        velo__r = &velo__oom;\n"
                             "    }\n"
                             "    velo__r->velo__hdr.velo__owner = "
                             "velo__arena;\n"
                             "    velo__r->velo__hdr.velo__layout = %s;\n"
                             "    velo__r->velo__hdr.velo__fn = "
                             "velo_cglambda_%d;\n"
                             "    velo__r->velo__hdr.velo__spawn = %d;\n",
                             li, li,
                             copyable
                                 ? cx_intern(cg, lay, (uint32_t)strlen(lay))
                                 : "NULL",
                             li, spawn_id));
            for (uint32_t c = 0; c < nc; c++) {
                cx_push(cg, seq, cx_text(cg, "    velo__r->velo__env."));
                cx_push(cg, seq, cx_ident(cg, caps[c].name, caps[c].name_len));
                cx_push(cg, seq, cx_text(cg, " = "));
                cx_push(cg, seq, cx_ident(cg, caps[c].name, caps[c].name_len));
                cx_push(cg, seq, cx_text(cg, ";\n"));
            }
            cx_push(cg, seq,
                    cx_text(cg, "    return &velo__r->velo__hdr;\n}\n"));
            if (copyable) {
                /* THE CROSSING COPY (docs/function-values-
                 * design.md §3.4): the struct graph worker's shape
                 * (emit_native_struct_copy_graph) over the record -- the
                 * seen-map keyed by the source record (a record reached by
                 * two paths copies once, a closure capturing a struct that
                 * holds it terminates), the copy recorded BEFORE its
                 * captures are walked, each capture through
                 * cg_copy_value_push by the plan's type. The copy's header
                 * is the source's with the destination arena as owner. An
                 * OOM returns NULL: the latch has fired, and a NULL function
                 * value faults at its call (velo_cgcall_<m>'s guard). */
                cx_push(cg, seq,
                        cx_textf(cg,
                                 "static void *\n"
                                 "velo_cglambda_%d_copy(velo_arena_t "
                                 "*velo__arena, const void *velo__src, "
                                 "velo_cgdict_ii *velo__seen)\n{\n"
                                 "    const struct velo_cgrec_%d *velo__s = "
                                 "velo__src;\n"
                                 "    int64_t velo__key = "
                                 "(int64_t)(uintptr_t)velo__src;\n"
                                 "    int64_t velo__at = velo_cgdict_ii_find("
                                 "velo__seen, velo__key);\n"
                                 "    if (velo__at >= 0) {\n"
                                 "        return (void *)(uintptr_t)"
                                 "velo__seen->velo__values[velo__at];\n"
                                 "    }\n"
                                 "    struct velo_cgrec_%d *velo__r = "
                                 "velo_cgalloc(velo__arena, sizeof *velo__r);\n"
                                 "    if (velo__r == NULL) {\n"
                                 "        return NULL;\n"
                                 "    }\n"
                                 "    velo__r->velo__hdr.velo__owner = "
                                 "velo__arena;\n"
                                 "    velo__r->velo__hdr.velo__layout = %s;\n"
                                 "    velo__r->velo__hdr.velo__fn = "
                                 "velo_cglambda_%d;\n"
                                 "    velo__r->velo__hdr.velo__spawn = %d;\n"
                                 "    velo_cgdict_ii_set(velo__arena, "
                                 "velo__seen, velo__key, "
                                 "(int64_t)(uintptr_t)velo__r);\n",
                                 li, li, li,
                                 cx_intern(cg, lay, (uint32_t)strlen(lay)), li,
                                 spawn_id));
                for (uint32_t c = 0; c < nc; c++) {
                    cx_push(cg, seq, cx_text(cg, "    velo__r->velo__env."));
                    cx_push(cg, seq,
                            cx_ident(cg, caps[c].name, caps[c].name_len));
                    cx_push(cg, seq, cx_text(cg, " = "));
                    cg_copy_value_push(
                        cg, seq, caps[c].type,
                        ctype_of_type(tsubst_resolve(caps[c].type)),
                        "velo__s->velo__env.", caps[c].name, caps[c].name_len,
                        /*threaded=*/true);
                    cx_push(cg, seq, cx_text(cg, ";\n"));
                }
                cx_push(cg, seq, cx_text(cg, "    return velo__r;\n}\n"));
            }
        } else {
            cx_push(cg, seq, cx_text(cg, "    (void)velo__arena;\n"));
            cx_push(cg, seq,
                    cx_textf(cg, "    return &velo_cglambda_%d_rec;\n}\n", li));
        }
    }
    for (int vi = 0; vi < cg->nvalue_tasks; vi++) {
        const velo_ast_node_t *t = cg->value_tasks[vi];
        if (fn_sig_index(cg, cg->value_task_types[vi]) < 0) {
            continue; /* declined by task_value_native: see the lambda loop */
        }
        push_thunk_head(cg, seq, "\n", t, cg->value_task_types[vi]);
        if (fnval_spawn_id(cg, -1, vi) != 0) {
            cx_push(cg, seq, cx_text(cg, "\n{\n"));
            push_spawn_entry_stub(cg, seq, NULL, t->items.count,
                                  task_ret_type(t));
            continue;
        }
        cx_push(cg, seq, cx_text(cg, "\n{\n    (void)velo__self;\n"));
        cx_push(cg, seq, cx_text(cg, "    return "));
        cx_push(cg, seq,
                cx_delegate2(cg, cx_emit_user_name_pfx, t->mod_id, t,
                             cg->user_prefix, NULL, 0, NULL));
        cx_push(cg, seq, cx_text(cg, "("));
        cx_push(cg, seq, lower_closure_ctx_args(cg));
        for (size_t i = 0; i < t->items.count; i++) {
            cx_push(cg, seq, cx_textf(cg, ", velo__x%zu", i));
        }
        cx_push(cg, seq, cx_text(cg, ");\n}\n"));
    }
    cx_push(cg, seq, cx_text(cg, "\n"));
    cx_write(cg, seq);
}
