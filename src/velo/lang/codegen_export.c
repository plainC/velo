/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_export.c
 * @brief C backend, `--emit-lib`: the export gate, names and type closure.
 *
 * The `--emit-lib` C-embedding surface (EMB1): which `@export` tasks a unit can
 * export, the C names of the mirrors and lists its signatures reach, the
 * exported type closure and its collision check, and emit_export_surface. Split
 * out of codegen_stmt.c; see that file's header for the family. Its siblings:
 * codegen_export_convert.c (the mirrors and in / out converters) and
 * codegen_export_wrap.c (the shape tables, boot, wrappers and header); the seam
 * they share is codegen_export_internal.h.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_copy_internal.h"
#include "velo/lang/codegen_export_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_stmt_internal.h"
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_INTERNAL */
#include "velo/lang/mangle_reserved.h"
#include "velo/lang/meta.h"
#include "velo/lang/type.h"
#include "velo/lang/value.h"

/* ---------------------------------------------------------------------------
 * `--emit-lib` — the C-embedding surface (EMB1)
 *
 * A library unit is the SAME emitted C, minus the driver `main`, plus two
 * things: a per-`@export` wrapper with a C-shaped signature, and the
 * `<stem>_init` / `<stem>_fini` pair that stands in for the boot the driver
 * does. The boot factoring is a SUBTRACTION, not a port — see
 * emit_export_boot for what survived of it and why the rest could not.
 * ------------------------------------------------------------------------ */

/* Is @p d an `@export`ed task this unit must emit a wrapper for? PRESENCE only
 * — export_task_ok below rules on whether it CAN be exported, and every walk
 * that writes a symbol (the boot's, the wrapper's, the header's) must agree
 * with the gate's, so all four ask these two functions and nothing else. */
bool
is_export_task(const velo_ast_node_t *d)
{
    return d->kind == VELO_AST_TASK_DECL && velo_lang_meta_is_export(d);
}

/* Does a list of @p e thread the call's identity MAP through its converters —
 * a STRUCT element (its nodes are identity-mapped) or a SUM element (its
 * payload is a struct, reached through the sum's converter)? The ONE test the
 * list converter signatures, the struct converters' list arms and the
 * wrapper's map seeding ask, so they cannot disagree
 * about which lists carry a map. */
bool
export_elem_mapped(const export_elem_t *e)
{
    return e->ct == CT_STRUCT || e->ct == CT_SUM;
}

/* THE `--emit-lib` GATE for one `@export` task: everything the CHECKER could
 * not answer, which is exactly the two facts that live in this backend.
 *
 * 1. It must lower to a PLAIN C SYMBOL. task_emits_plain_fn is the same
 *    predicate the call gate and the emission dispatch read (see its contract)
 *    — an async task lowers to a state machine whose run_fn a scheduler
 *    drives, and there is no function for a C host to call. Reusing that
 *    predicate rather than re-deriving "does it park" is what keeps the header
 *    from declaring a symbol this unit never defines.
 * 2. It must be the MAIN module's. An imported module's task is in the same
 *    translation unit but its velo name is module-qualified, and the export
 *    prefix is the main file's stem — two modules with a same-named task would
 *    claim one C symbol. Exporting through an import is the recorded follow-up.
 *
 * Reports through cg_fail (so `--emit-lib` fails loudly), not CG_DECLINE: a
 * decline means "the program does not lower", and this program does — the
 * author asked for something the export surface cannot give. */
bool
export_task_ok(cg_t *cg, const velo_ast_node_t *d)
{
    if (d->mod_id != 0) {
        cg_fail(cg, d, VELO_CG_UNSUPPORTED,
                "'@export' works only on a task of the file being compiled, "
                "not on one reached through an import");
        return false;
    }
    /* THE BOOT PAIR OWNS TWO NAMES. `cx_export_cname` spells an export
     * `<stem>_<task>`, so an `@export task init(...)` claims the very symbol
     * emit_export_boot writes — and without this the emit exited 0 and the
     * failure surfaced as `conflicting types for '<stem>_init'` inside the
     * GENERATED header, which the author cannot edit. Every other export
     * refusal is named by this gate; this one was the exception, which is the
     * same argument the no-`@export` refusal makes. */
    if ((d->text_len == 4 && memcmp(d->text, "init", 4) == 0) ||
        (d->text_len == 4 && memcmp(d->text, "fini", 4) == 0)) {
        cg_fail(cg, d, VELO_CG_UNSUPPORTED,
                "'@export' cannot name a task `init` or `fini`: the generated "
                "header already declares that pair as the library's boot");
        return false;
    }
    if (!task_emits_plain_fn(cg, d)) {
        cg_fail(cg, d, VELO_CG_UNSUPPORTED,
                "'@export' needs a task that lowers to a plain C function; "
                "this one is asynchronous (it spawns, awaits or parks) and "
                "lowers to a state machine instead");
        return false;
    }
    /* THE SHARED-PREDICATE CROSS-CHECK (design §6). The
     * checker's export_type_refusal admits a struct iff every field crosses;
     * this backend's struct_decl_boundary_copyable is the ONE rule for "can
     * this value be deep-copied across a boundary" — the rule spawn arguments
     * obey — and the generated converters are that copy with a mirror on one
     * side. A struct the checker admits and this predicate declines would
     * emit a converter over a field the copy machinery cannot clone; never
     * reached on a checked program, present so a drift between the two is
     * loud here (the shared-predicate posture) rather than a miscompile in a
     * host. */
    for (size_t i = 0; i <= d->items.count; i++) {
        bool is_ret = i == d->items.count;
        cg_ctype_t ct =
            is_ret ? task_ret_ctype(cg, d) : param_ctype(cg, d->items.items[i]);
        const struct velo_lang_type *lt =
            is_ret ? task_ret_type(d) : export_param_type(d->items.items[i]);
        if (ct == CT_LIST_I64) {
            /* A list: its ELEMENT must be one this slice spells, and a struct
             * (or sum, S4) element must be boundary-copyable like a struct
             * (sum) parameter. */
            export_elem_t e = export_list_elem(lt);
            if (e.ct == CT_OTHER ||
                (e.ct == CT_STRUCT &&
                 !struct_decl_boundary_copyable(cg, e.decl)) ||
                (e.ct == CT_SUM && !cgproto_elem_type_crosses_boundary_ok(
                                       cg, lt != NULL ? lt->elem : NULL))) {
                cg_fail(cg, d, VELO_CG_UNSUPPORTED,
                        "'@export' signature names a List the C backend "
                        "cannot deep-copy across a boundary (the checker "
                        "should have refused it)");
                return false;
            }
            continue;
        }
        if (ct == CT_SUM) {
            /* A sum (S4): every variant must be boundary-copyable — the
             * sum-level twin of the struct rule, asked through the backend's
             * own cgproto predicate (sum_decl_boundary_copyable_rec). */
            if (sum_decl_of_type(lt) == NULL ||
                !cgproto_elem_type_crosses_boundary_ok(cg, lt)) {
                cg_fail(cg, d, VELO_CG_UNSUPPORTED,
                        "'@export' signature names a sum the C backend "
                        "cannot deep-copy across a boundary (the checker "
                        "should have refused it)");
                return false;
            }
            continue;
        }
        if (ct != CT_STRUCT) {
            continue;
        }
        const velo_ast_node_t *sd =
            is_ret ? task_ret_struct(cg, d)
                   : export_param_decl(cg, d->items.items[i]);
        if (sd == NULL || !struct_decl_boundary_copyable(cg, sd)) {
            cg_fail(cg, d, VELO_CG_UNSUPPORTED,
                    "'@export' signature names a struct the C backend cannot "
                    "deep-copy across a boundary (the checker should have "
                    "refused it)");
            return false;
        }
    }
    return true;
}

/* The exported C name of @p task: `<stem>_<task>`. The stem prefix is what
 * makes the result a valid C identifier whatever the task is called — a velo
 * name that happens to be a C keyword (`switch`) is `mylib_switch`, which is
 * not — so no keyword escape is needed here, unlike cx_ident's. */
cx_node_t *
cx_export_cname(cg_t *cg, const velo_ast_node_t *task)
{
    return cx_textf(cg, "%s_%.*s", cg->lib_prefix, (int)task->text_len,
                    task->text);
}

/* The STRUCT, ENUM or SUM declaration behind an exported parameter's type, or
 * NULL for a scalar / text / list — from the type the checker recorded on the
 * parameter, exactly as param_ctype reads its category, falling back to the
 * annotation. A SUM_DECL comes through sum_decl_of_type, since
 * nominal_decl answers only a struct or an enum. */
const velo_ast_node_t *
export_param_decl(const cg_t *cg, const velo_ast_node_t *p)
{
    const velo_ast_node_t *d =
        p->rtype != NULL ? nominal_decl(p->rtype) : annotation_struct(cg, p->a);
    if (d != NULL) {
        return d;
    }
    return sum_decl_of_type(p->rtype != NULL ? p->rtype
                            : p->a != NULL   ? p->a->rtype
                                             : NULL);
}

/* The STRUCT, ENUM or SUM declaration behind @p task's return type, or NULL —
 * task_ret_struct widened to a sum exactly as export_param_decl is. */
const velo_ast_node_t *
export_ret_decl(const cg_t *cg, const velo_ast_node_t *task)
{
    const velo_ast_node_t *d = task_ret_struct(cg, task);
    return d != NULL ? d : sum_decl_of_type(task_ret_type(task));
}

/* The resolved TYPE behind an exported parameter — the checker's recording on
 * the parameter node, else the annotation's (the same two sources
 * export_param_decl reads, one level up). What the `List[T]` spellings read:
 * a list's element lives on the TYPE, not on a declaration. */
const struct velo_lang_type *
export_param_type(const velo_ast_node_t *p)
{
    if (p->rtype != NULL) {
        return p->rtype;
    }
    return p->a != NULL ? p->a->rtype : NULL;
}

/* @p decl's `<module>_<Name>` as a PUBLIC header spells it into @p buf
 * (@p cap bytes): a package path's dots become single underscores
 * (`gpu_cuda_Device`, docs/packages-design.md DEC-PKG-12), readable rather
 * than unforgeable, like every public name here; the mirror and
 * ordinary-namespace guards refuse two spellings that meet. Just `<Name>`
 * for the main module's. Owned; NULL on OOM. */
static char *
export_public_tail(const cg_t *cg, const velo_ast_node_t *decl)
{
    const char *mod = NULL;
    const char *name = NULL;
    uint32_t modlen = 0;
    uint32_t namelen = 0;
    user_name_parts_dotted(cg, decl, &mod, &modlen, &name, &namelen);
    size_t n = (mod != NULL ? (size_t)modlen + 1 : 0) + namelen;
    char *r = malloc(n + 1);
    if (r == NULL) {
        return NULL;
    }
    if (mod != NULL) {
        snprintf(r, n + 1, "%.*s_%.*s", (int)modlen, mod, (int)namelen, name);
        for (uint32_t i = 0; i < modlen; i++) {
            if (r[i] == '.') {
                r[i] = '_';
            }
        }
    } else {
        snprintf(r, n + 1, "%.*s", (int)namelen, name);
    }
    return r;
}

/* The TAIL of a mirror's public name: `<Type>` for the
 * main module's own declaration, `<module>_<Type>` for an imported module's —
 * single underscores, no mangling joint, so a host writes `passlib_ast_Binary`
 * and never sees `velo_user_ast___M___Binary`. Keyed on the export STEM rather
 * than `@abi[prefix=]` (which names the unit's INTERNAL linkage), by every
 * caller prefixing cg->lib_prefix: the mirror type (`<stem>_<tail>`) and
 * every unit-private helper of it (cx_export_helper_name: the converters, an
 * enum's validator and tables) all derive from this one spelling. */
cx_node_t *
cx_export_mirror_tail(cg_t *cg, const velo_ast_node_t *decl)
{
    char *tail = export_public_tail(cg, decl);
    if (tail == NULL) {
        cg_fail(cg, decl, VELO_ERROR_OUT_OF_MEMORY, "out of memory");
        return cx_text_n(cg, decl->text, decl->text_len);
    }
    cx_node_t *n = cx_textf(cg, "%s", tail);
    free(tail);
    return n;
}

/* `<stem>_<tail>` — the PUBLIC C name of @p decl's mirror type. The `struct ` /
 * `enum ` keyword is the caller's, as with emit_struct_cname. */
cx_node_t *
cx_export_mirror_name(cg_t *cg, const velo_ast_node_t *decl)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "%s_", cg->lib_prefix));
    cx_push(cg, seq, cx_export_mirror_tail(cg, decl));
    return seq;
}

/* `<stem>_<tail>` VELO_MANGLE_JOINT_INTERNAL `<what>` — a unit-private helper
 * of the export surface for @p decl: @p what is `in` / `out` (a struct's or a
 * sum's converters), `enum_ok` (an enum's input validator), `enum` /
 * `enumvals` (an enum's table) or `fields` / `variants` (a struct's or a sum's
 * shape-table array). The joint is the reserved run, so no `<stem>_<task>`
 * export can spell one; the tail is unique per mirror (the collision guard),
 * so two helpers of one family cannot meet either. */
cx_node_t *
cx_export_helper_name(cg_t *cg, const char *what, const velo_ast_node_t *decl)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "%s_", cg->lib_prefix));
    cx_push(cg, seq, cx_export_mirror_tail(cg, decl));
    cx_push(cg, seq, cx_textf(cg, VELO_MANGLE_JOINT_INTERNAL "%s", what));
    return seq;
}

/* `<stem>` VELO_MANGLE_JOINT_INTERNAL `in_str` — the unit's one str/bytes
 * in-copy for a field or a list element, on cx_export_helper_name's rule. */
cx_node_t *
cx_export_in_str_name(cg_t *cg)
{
    return cx_textf(cg, "%s" VELO_MANGLE_JOINT_INTERNAL "in_str",
                    cg->lib_prefix);
}

/* ---------------------------------------------------------------------------
 * A SUM `type X = A | B | …` at the boundary
 *
 * A sum crosses BY VALUE as a tagged union of POINTERS to its variants'
 * mirrors:
 *
 *     enum <stem>_X_tag { <stem>_X_NONE = 0, <stem>_X_A = 1, <stem>_X_B = 2 };
 *     struct <stem>_X { enum <stem>_X_tag tag; union { struct <stem>_A *A;
 *                                                       struct <stem>_B *B; }
 * as; };
 *
 * THE TAG IS THE VARIANT'S 1-BASED ORDER IN THE DECLARATION, with 0 = None —
 * so a zero-initialised value is None (the C idiom) and adding an unrelated
 * struct to the program cannot renumber a host's `switch`. Internally a sum
 * is a `velo_cgproto {tag, obj}` whose tag is struct_index — the struct's
 * declaration-order index among ALL structs of the merged program, unit-local
 * and order-sensitive by construction — so the two converters TRANSLATE
 * through a generated `switch` each way, and a `_Static_assert` in the unit
 * pins the enum's last member against the variant count. `obj` IS THE NONE
 * TEST, never the tag: the internal `{VELO_CGPROTO_NONE_TAG, NULL}`
 * and an OOM-latched `{tag, NULL}` both export as NONE with a NULL payload,
 * and on input a NULL payload is None whatever the tag says — while a tag the
 * enum does not have is a NAMED fault (VELO_ERROR_INVALID_ARGUMENT), never a
 * walk into an uninitialised union arm.
 *
 * A sum VALUE is never identity-mapped (it is two words by value, like a list
 * mirror); its PAYLOAD struct is, through the variant's own converter with
 * the call's one map — so a struct reached through a sum edge and through a
 * plain struct edge is one object, and a cycle closing through a sum
 * terminates, exactly as velo_cgproto_copy__rec threads the map internally.
 * A `List[<sum>]` is an array of the by-value mirror (`struct <stem>_X
 * *items`), its converters threading the same map (export_elem_mapped).
 * Protocols are refused by the checker: their variant set is open.
 * ------------------------------------------------------------------------ */

/* `<stem>_<X>_tag` — the PUBLIC tag enum of sum @p sumdecl (the `enum `
 * keyword is the caller's, as with cx_export_mirror_name). */
cx_node_t *
cx_export_sum_tag_name(cg_t *cg, const velo_ast_node_t *sumdecl)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_export_mirror_name(cg, sumdecl));
    cx_push(cg, seq, cx_text(cg, "_tag"));
    return seq;
}

/* `<stem>_<X>_<V>` — the PUBLIC tag constant of variant @p v (an IDENT of the
 * SUM_DECL's `items`, spelled as the author wrote it) of sum @p sumdecl; @p v
 * NULL spells `<stem>_<X>_NONE`. */
cx_node_t *
cx_export_sum_tag_const(cg_t *cg, const velo_ast_node_t *sumdecl,
                        const velo_ast_node_t *v)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_export_mirror_name(cg, sumdecl));
    if (v == NULL) {
        cx_push(cg, seq, cx_text(cg, "_NONE"));
    } else {
        cx_push(cg, seq, cx_textf(cg, "_%.*s", (int)v->text_len, v->text));
    }
    return seq;
}

/* The STRUCT_DECL behind variant @p i of sum @p sumdecl — resolved by (name,
 * mod_id) exactly as sum_decl_boundary_copyable_rec resolves it. NULL only on
 * a program no checker saw. */
const velo_ast_node_t *
export_sum_variant(const cg_t *cg, const velo_ast_node_t *sumdecl, size_t i)
{
    const velo_ast_node_t *v = sumdecl->items.items[i];
    return find_struct_by_name(cg, v->mod_id, v->text, v->text_len);
}

/* ---------------------------------------------------------------------------
 * `List[T]` at the boundary
 *
 * A list crosses BY VALUE as a plain array mirror, `struct <stem>_List_<T> {
 * <elem> *items; int64_t len; }`, one mirror per DISTINCT element kind the
 * export signatures reach (a parameter, a return, or a struct field,
 * transitively).
 * `{NULL, 0}` is the empty list. The element kinds admitted are the ones a
 * struct field admits — int / float / bool / str / bytes / enum / non-generic
 * struct — and a struct element is a POINTER (`struct <stem>_S **items`), as
 * internally: NULL is None, and two slots naming one struct stay one struct
 * through the map-threaded copy. The INTERNAL representation (one
 * `velo_list_i64` of int64 slots: a float bit-punned, a pointer cast, a bool
 * 0/1) never reaches the header; the list converters are the translation,
 * exactly as the struct converters are for a struct.
 *
 * THE LIST WALK IS ITERATIVE. A list of n struct elements costs n calls of the
 * element's converter from ONE frame, so the C stack depth is bounded by struct
 * NESTING (a struct whose field is a struct whose field…), never by a list's
 * length — the recorded limit of the recursive struct converters is unchanged
 * and a list adds nothing to it. The identity map is the hashed velo_cgptrmap,
 * so the crossing is O(n) in nodes (S2's linear scan was O(n^2), which a
 * 10^5-element list cannot pay).
 *
 * NOT ADMITTED, and the checker says so by name: a `List[List[T]]` (its
 * element has no by-value mirror this slice spells) and every DEC-X-13 kind.
 * A sum element is admitted (S4): an array of the by-value sum mirror. A
 * list's own IDENTITY is not preserved — the mirror is by value, so a list
 * reachable twice in a graph is two independent copies on the host side (and
 * two internal lists on the way in); only STRUCT nodes are identity-mapped (a
 * sum element's PAYLOAD is one, through the sum converter).
 * ------------------------------------------------------------------------ */

/* @ref export_elem_t. A `char` element is excluded here although its ctype is
 * CT_INT: the checker refuses it ("a char (not yet)") and the mirror has no
 * decision for it. */
export_elem_t
export_list_elem(const struct velo_lang_type *lt)
{
    export_elem_t e = {CT_OTHER, NULL, false};
    const struct velo_lang_type *et = lt != NULL && lt->kind == VELO_LT_LIST
                                          ? tsubst_resolve(lt->elem)
                                          : NULL;
    if (et == NULL || et->kind == VELO_LT_CHAR) {
        return e;
    }
    cg_ctype_t ct = ctype_of_type(et);
    switch (ct) {
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
    case CT_STRING:
        e.ct = ct;
        e.is_bytes = type_is_bytes(et);
        return e;
    case CT_ENUM:
    case CT_STRUCT:
        e.decl = nominal_decl(et);
        e.ct = e.decl != NULL ? ct : CT_OTHER;
        return e;
    case CT_SUM:
        /* A SUM element: by value, as the sum's tagged-union
         * mirror. CT_SUM also names a protocol-free `any`, which the checker
         * refuses at the boundary, so a NULL sum decl is the drift class. */
        e.decl = sum_decl_of_type(et);
        e.ct = e.decl != NULL ? ct : CT_OTHER;
        return e;
    default:
        return e;
    }
}

/* Two list elements that share ONE mirror (and one pair of converters). */
static bool
export_elem_same(const export_elem_t *a, const export_elem_t *b)
{
    return a->ct == b->ct && a->decl == b->decl && a->is_bytes == b->is_bytes;
}

/* The TAIL of a list mirror's name — `<stem>_List_<tail>`: `int` / `float` /
 * `bool` / `str` / `bytes` for a scalar or string element, the element's own
 * mirror tail (cx_export_mirror_tail: `Point`, `ast_Ident`) for an enum or
 * struct one. Also the `<T>` a drift pin's message spells. */
cx_node_t *
cx_export_elem_tail(cg_t *cg, const export_elem_t *e)
{
    switch (e->ct) {
    case CT_INT:
        return cx_text(cg, "int");
    case CT_FLOAT:
        return cx_text(cg, "float");
    case CT_BOOL:
        return cx_text(cg, "bool");
    case CT_STRING:
        return cx_text(cg, e->is_bytes ? "bytes" : "str");
    default:
        return cx_export_mirror_tail(cg, e->decl);
    }
}

/* `struct <stem>_List_<tail>` — the PUBLIC mirror of a List whose element is
 * @p e, `struct ` keyword included: a list mirror is spelled by VALUE in a
 * parameter, a return and a field alike, so there is one spelling. */
cx_node_t *
cx_export_list_name(cg_t *cg, const export_elem_t *e)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "struct %s_List_", cg->lib_prefix));
    cx_push(cg, seq, cx_export_elem_tail(cg, e));
    return seq;
}

/* `<stem>_List_<tail>` VELO_MANGLE_JOINT_INTERNAL `<what>` — a list
 * converter's unit-private name (@p what `in` / `out`), on
 * cx_export_helper_name's rule: the list mirror's own name, then the joint. */
cx_node_t *
cx_export_list_helper_name(cg_t *cg, const char *what, const export_elem_t *e)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_textf(cg, "%s_List_", cg->lib_prefix));
    cx_push(cg, seq, cx_export_elem_tail(cg, e));
    cx_push(cg, seq, cx_textf(cg, VELO_MANGLE_JOINT_INTERNAL "%s", what));
    return seq;
}

/* The mirror C type of ONE element of a list of @p e — the `items` array's
 * pointee: `int64_t` / `double` / `bool` / `velo_export_str_t` / `enum
 * <stem>_E` / `struct <stem>_S *`. No trailing separator. */
cx_node_t *
cx_export_elem_type(cg_t *cg, const export_elem_t *e)
{
    cx_node_t *seq;
    switch (e->ct) {
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
        return cx_text(cg, ct_cname(e->ct));
    case CT_STRING:
        return cx_text(cg, "velo_export_str_t");
    default:
        seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, e->ct == CT_ENUM ? "enum " : "struct "));
        cx_push(cg, seq, cx_export_mirror_name(cg, e->decl));
        if (e->ct == CT_STRUCT) {
            cx_push(cg, seq, cx_text(cg, " *"));
        }
        return seq;
    }
}

/* THE ONE SPELLING of a type in an exported signature: the C type a HOST sees
 * for a velo type at the `@export` boundary, read by the header's declaration,
 * the wrapper's definition and the wrapper's result local alike. It must not
 * be two spellings — `ct_cname(param_ctype(...))` in the export half while the
 * emitted native function spells its own parameters through
 * cx_emit_native_type — which would be safe only for int / float / bool, where
 * the two cannot differ; one spelling lets the whitelist widen without a
 * second place to keep in step.
 *
 * S2 widened it to the nominal types: an enum is `enum <stem>_E` by value, a
 * struct is a POINTER to its mirror — `const struct <stem>_S *` in a parameter
 * (the host's value is borrowed and deep-copied, rule 1), plain `struct
 * <stem>_S *` in a return (logically const, spelled non-const for the
 * host's convenience). @p decl is the nominal declaration for those two
 * categories and ignored for the rest. S3 added the list: `struct
 * <stem>_List_<T>` BY VALUE in both positions (two words, like
 * velo_export_str_t), spelled from @p lt — the resolved type, which is where
 * a list's element lives; ignored for every other category. The spelling
 * carries NO trailing separator; cx_export_type_sep supplies the one a
 * following identifier needs.
 *
 * Reports through cg_fail rather than guessing: the CHECKER (check_export_task)
 * owns what may cross, so a type reaching the default arm is a drift between
 * the two predicates, which must be loud (the shared-predicate posture),
 * never a silently-wrong C declaration. */
cx_node_t *
cx_export_mirror_type(cg_t *cg, const velo_ast_node_t *task, cg_ctype_t ct,
                      const velo_ast_node_t *decl,
                      const struct velo_lang_type *lt, bool param)
{
    cx_node_t *seq;
    switch (ct) {
    case CT_LIST_I64: {
        export_elem_t e = export_list_elem(lt);
        if (e.ct == CT_OTHER) {
            break;
        }
        return cx_export_list_name(cg, &e);
    }
    case CT_INT:
    case CT_FLOAT:
    case CT_BOOL:
    case CT_VOID:
        return cx_text(cg, ct_cname(ct));
    case CT_STRING:
        /* A `str` OR a `bytes` — one internal representation (velo_cgstr),
         * one mirror: `{const char *bytes; int64_t len}`
         * by value, NUL-terminated on output, `len` authoritative on input. */
        return cx_text(cg, "velo_export_str_t");
    case CT_SUM:
        /* A SUM (S4): its tagged-union mirror BY VALUE in both positions (two
         * words, like velo_export_str_t); @p decl is its SUM_DECL. */
        if (decl == NULL || decl->kind != VELO_AST_SUM_DECL) {
            break;
        }
        seq = cx_seq(cg);
        cx_push(cg, seq, cx_text(cg, "struct "));
        cx_push(cg, seq, cx_export_mirror_name(cg, decl));
        return seq;
    case CT_ENUM:
    case CT_STRUCT:
        if (decl == NULL) {
            break;
        }
        seq = cx_seq(cg);
        cx_push(cg, seq,
                cx_text(cg, ct == CT_ENUM ? "enum "
                            : param       ? "const struct "
                                          : "struct "));
        cx_push(cg, seq, cx_export_mirror_name(cg, decl));
        if (ct == CT_STRUCT) {
            cx_push(cg, seq, cx_text(cg, " *"));
        }
        return seq;
    default:
        break;
    }
    cg_fail(cg, task, VELO_CG_UNSUPPORTED,
            "'@export' signature carries a type the C boundary has no "
            "spelling for (the checker should have refused it)");
    return cx_text(cg, "void");
}

/* The separator between a mirror type and the identifier it declares: nothing
 * after a pointer's `*`, one space otherwise (`int64_t a`, `struct S *p`). */
const char *
cx_export_type_sep(cg_ctype_t ct)
{
    return ct == CT_STRUCT ? "" : " ";
}

/* Does @p ct cross the `@export` boundary BY REFERENCE — through the caller's
 * result arena rather than as a C scalar? The string shape (`str`/`bytes`, S1),
 * a struct (S2) and a list (S3 — its `items` array lives in an arena even
 * though the two-word mirror is passed by value); sums too. The ONE test every
 * export walk asks, so the arena parameter, the in-copy, the out-copy and the
 * header's contract paragraph cannot disagree about which types are
 * by-reference. An enum is NOT by-reference: it crosses by value as its mirror
 * enum, a C scalar with a name. */
bool
export_ct_byref(cg_ctype_t ct)
{
    return ct == CT_STRING || ct == CT_STRUCT || ct == CT_LIST_I64 ||
           ct == CT_SUM;
}

/* Does @p task's exported signature carry a by-reference type ANYWHERE — a
 * parameter or the return? When it does, the exported C function takes the
 * caller-owned `velo_export_arena_t *` as its FIRST parameter (DEC-X-1); a
 * scalar-only signature keeps today's exact shape, so no existing host moves.
 * Read by cx_export_params (the parameter), emit_export_wrapper (the NULL-arena
 * guard, the latch, the out-copy) and emit_export_header (the contract
 * paragraph) — three sites, one predicate. */
bool
export_sig_has_byref(cg_t *cg, const velo_ast_node_t *task)
{
    if (export_ct_byref(task_ret_ctype(cg, task))) {
        return true;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        if (export_ct_byref(param_ctype(cg, task->items.items[i]))) {
            return true;
        }
    }
    return false;
}

/* The C expression for the MIRROR zero of @p ct — what a wrapper returns on
 * every refused or faulted path (cgexport.h's rule 3: the type's zero value,
 * `{"", 0}` for a string so `bytes` is always dereferenceable, NULL for a
 * struct — the one by-reference mirror whose zero IS the null pointer, since
 * NULL is its None). ct_zero's `NULL` for a STRING is the INTERNAL zero of the
 * by-pointer representation and must never reach a host. A LIST's zero is
 * `{NULL, 0}`, and there is one per element type with no portable expression
 * for it (a compound literal is the thing S1 avoided for MSVC C mode), so a
 * list-returning wrapper declares its result `velo__o` zeroed as its FIRST
 * statement and every refused path returns that. A SUM's zero is
 * `{<stem>_X_NONE, {NULL}}` (S4), declared first the same way. */
static const char *
cx_export_zero(cg_ctype_t ct)
{
    if (ct == CT_LIST_I64 || ct == CT_SUM) {
        return "velo__o";
    }
    return ct == CT_STRING ? "velo_export_str_empty()" : ct_zero(ct);
}

/* One entry guard of a wrapper: `if (<cond>) { report INVALID_ARGUMENT, return
 * the mirror zero }`. Every refusal a wrapper makes before running the body
 * takes this shape — not initialised, re-entered, no result arena, a malformed
 * string, an enum ordinal outside the declaration — so the shape is written
 * once. */
void
cx_export_refuse(cg_t *cg, cx_node_t *seq, cg_ctype_t ret, cx_node_t *cond)
{
    cx_push(cg, seq, cx_text(cg, "    if ("));
    cx_push(cg, seq, cond);
    cx_push(cg, seq,
            cx_text(cg, ") {\n"
                        "        velo_export_err_set(velo__eout,\n"
                        "                            "
                        "VELO_ERROR_INVALID_ARGUMENT, NULL, 0, 0);\n"));
    if (ret != CT_VOID) {
        cx_push(cg, seq,
                cx_textf(cg, "        return %s;\n", cx_export_zero(ret)));
    } else {
        cx_push(cg, seq, cx_text(cg, "        return;\n"));
    }
    cx_push(cg, seq, cx_text(cg, "    }\n"));
}

/* One exported wrapper's PARAMETER LIST, written identically into the
 * definition and into the generated header's declaration — LITERALLY one
 * spelling, names included, which is why this takes no "declaration or
 * definition?" flag: the reason the file's whole export half exists is that a
 * header disagreeing with its unit is a miscall the compiler cannot see from
 * either side alone.
 *
 * The trailing `velo_export_err_t *` is the fault channel (cgexport.h carries
 * the design). It is on EVERY exported function, including one whose body
 * cannot fault, so the ABI does not move when a body gains an index
 * expression. Its name carries the `velo__` prefix the lexer cannot forge, so
 * it can never collide with a velo parameter beside it.
 *
 * The LEADING `velo_export_arena_t *velo__out` appears exactly when the
 * signature carries a by-reference type (export_sig_has_byref): it is the
 * caller-owned arena the result is deep-copied into (cgexport.h, rule 2). A
 * scalar-only export has no such parameter, so its ABI is unchanged.
 *
 * The parameter TYPES are spelled through cx_export_mirror_type — the ONE
 * spelling of a boundary type, shared with the wrapper's return type. */
cx_node_t *
cx_export_params(cg_t *cg, const velo_ast_node_t *task)
{
    cx_node_t *seq = cx_seq(cg);
    cx_push(cg, seq, cx_text(cg, "("));
    if (export_sig_has_byref(cg, task)) {
        cx_push(cg, seq, cx_text(cg, "velo_export_arena_t *velo__out, "));
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        cg_ctype_t ct = param_ctype(cg, p);
        cx_push(cg, seq,
                cx_export_mirror_type(cg, task, ct, export_param_decl(cg, p),
                                      export_param_type(p), true));
        cx_push(cg, seq, cx_text(cg, cx_export_type_sep(ct)));
        cx_push(cg, seq, cx_ident(cg, p->text, p->text_len));
        cx_push(cg, seq, cx_text(cg, ", "));
    }
    cx_push(cg, seq, cx_text(cg, "velo_export_err_t *velo__eout)"));
    return seq;
}

/* ---------------------------------------------------------------------------
 * The STRUCT / ENUM MIRRORS and their converters
 *
 * A non-generic struct crosses the `@export` boundary as a POINTER to an
 * INDEPENDENT plain-C mirror of its declaration: `struct <stem>_S`
 * in the generated header, with the velo field names and these field types —
 * int64_t / double / bool, `enum <stem>_E` for an enum, velo_export_str_t for a
 * str/bytes, `struct <stem>_T *` for a struct (NULL = None). The host never
 * sees `velo_cgstr` or the internal `struct velo_user_S`, so the header stays
 * free of cgobj.h and the internal representation stays free to evolve.
 *
 * WHY THE MIRROR CANNOT DRIFT FROM THE VELO TYPE. The mirror definition, the
 * in-converter and the out-converter are three spellings of ONE walk over the
 * same STRUCT_DECL's fields, by the same emitter that writes the internal
 * definition — and the unit `#include`s its own header and assigns every
 * field BY NAME across the two (`velo__o->x = velo__src->x`), so a header that
 * disagreed with its unit is a C compile error IN THE UNIT, the same guarantee
 * the exported signatures already enjoy.
 *
 * THE CONVERTERS ARE THE OWNERSHIP MECHANISM (cgexport.h rules 1-3): the
 * in-converter deep-copies a host value into the LIBRARY arena before the body
 * runs, the out-converter deep-copies the body's result into the CALLER's
 * arena after it, and both are MAP-THREADED — a `velo_cgdict_ii` src->copy map
 * seeded per call and shared across every argument / the whole result — so a
 * node reachable twice copies once and a cycle terminates: a host that hands
 * in a DAG (or the same struct under two parameters) gets the same sharing
 * inside, and gets a DAG back. This is velo_cguser_<S>___I___copy[___I___rec]'s
 * exact shape (emit_native_struct_copy_graph) with the mirror on one side.
 *
 * WHICH TYPES GET A MIRROR: the CLOSURE of every export signature — each
 * struct/enum a parameter or return names, and every struct/enum reachable
 * from those through struct fields (export_types_collect). Each converter is
 * emitted only in the DIRECTION(S) its struct is reached in (a parameter-only
 * struct gets `in`, a return-only one `out`), so no converter is left unused;
 * the other helpers a unit writes for every type are dropped by the helper GC
 * (codegen_gc.c) when nothing calls them.
 *
 * WHAT A CONVERTER REFUSES: the in-converter validates what cgexport.h names as
 * faults — a malformed velo_export_str_t field and an enum ordinal outside the
 * declaration — by latching VELO_ERROR_INVALID_ARGUMENT into the wrapper's
 * status, which skips the body exactly as an in-copy OOM does. The
 * out-converter allocates through velo_cgalloc under a latch bound to its own
 * status, so an out-of-memory in the caller's arena is a reported fault with
 * the caller's arena rewound (rule 3), never an _Exit.
 * ------------------------------------------------------------------------ */

static void export_lists_mark(cg_t *cg, export_types_t *et,
                              const struct velo_lang_type *lt, uint8_t dir);
static void export_types_check_collisions(cg_t *cg, const export_types_t *et);
static void export_check_ordinary_names(cg_t *cg, const export_types_t *et);

/* Mark @p decl (a STRUCT_DECL or ENUM_DECL; anything else is ignored) as
 * crossed in direction @p dir, and recurse into a struct's struct/enum fields
 * with the same direction — and through a LIST field into its element (S3). A
 * decl already marked in @p dir ends the recursion, which is what terminates
 * on a cyclic struct graph. */
static void
export_types_mark(cg_t *cg, export_types_t *et, const velo_ast_node_t *decl,
                  uint8_t dir)
{
    if (decl == NULL ||
        (decl->kind != VELO_AST_STRUCT_DECL &&
         decl->kind != VELO_AST_ENUM_DECL && decl->kind != VELO_AST_SUM_DECL)) {
        return;
    }
    size_t idx = et->count;
    for (size_t i = 0; i < et->count; i++) {
        if (cg->prog->items.items[i] == decl) {
            idx = i;
            break;
        }
    }
    if (idx == et->count || (et->dirs[idx] & dir) != 0) {
        return;
    }
    et->dirs[idx] |= dir;
    if (decl->kind == VELO_AST_SUM_DECL) {
        /* A sum (S4): every variant struct is crossed in the same direction
         * — the sum's converters dispatch into the variants' own. */
        for (size_t i = 0; i < decl->items.count; i++) {
            export_types_mark(cg, et, export_sum_variant(cg, decl, i), dir);
        }
        return;
    }
    if (decl->kind != VELO_AST_STRUCT_DECL) {
        return;
    }
    for (size_t i = 0; i < decl->items.count; i++) {
        const velo_ast_node_t *f = decl->items.items[i];
        cg_ctype_t ft = field_ctype(cg, decl, NULL, f);
        if (ft == CT_STRUCT || ft == CT_ENUM) {
            export_types_mark(cg, et, field_struct(cg, decl, NULL, f), dir);
        } else if (ft == CT_SUM) {
            /* A sum FIELD (S4): by value, the sum's mirror. */
            export_types_mark(cg, et,
                              sum_decl_of_type(field_type(decl, NULL, f)), dir);
        } else if (ft == CT_LIST_I64) {
            export_lists_mark(cg, et, field_type(decl, NULL, f), dir);
        }
    }
}

/* The list table's row for element @p e, or NULL. */
static export_list_t *
export_lists_find(const export_types_t *et, const export_elem_t *e)
{
    for (size_t i = 0; i < et->nlists; i++) {
        if (export_elem_same(&et->lists[i].elem, e)) {
            return &et->lists[i];
        }
    }
    return NULL;
}

/* Mark the List type @p lt as crossed in @p dir: its element kind joins the
 * list table (one row per DISTINCT element, so `List[Point]` reached from two
 * signatures is one mirror), and an enum / struct element is marked exactly
 * as a field of that kind is — through export_types_mark, so a struct element's
 * own fields (and their lists) are walked too. An element this emitter cannot
 * spell (CT_OTHER) is left out here and reported where it is spelled; a
 * `List[List[T]]` never reaches this (the checker refuses it by name). */
static void
export_lists_mark(cg_t *cg, export_types_t *et, const struct velo_lang_type *lt,
                  uint8_t dir)
{
    export_elem_t e = export_list_elem(lt);
    if (e.ct == CT_OTHER) {
        return;
    }
    export_list_t *l = export_lists_find(et, &e);
    if (l == NULL) {
        if (et->nlists == et->lists_cap) {
            size_t cap = et->lists_cap == 0 ? 8 : et->lists_cap * 2;
            export_list_t *grown = realloc(et->lists, cap * sizeof *grown);
            if (grown == NULL) {
                cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                        "out of memory collecting the '@export' type closure");
                return;
            }
            et->lists = grown;
            et->lists_cap = cap;
        }
        l = &et->lists[et->nlists++];
        /* et->lists is non-NULL here: nlists < lists_cap only once the
         * realloc above has stored a grown block. The analyzer, entering this
         * function in its own TU, cannot tie
         * lists_cap to lists. */
        // NOLINTNEXTLINE(clang-analyzer-core.NullDereference)
        l->elem = e;
        l->dirs = 0;
    }
    if ((l->dirs & dir) != 0) {
        return;
    }
    l->dirs |= dir;
    if (e.ct == CT_STRUCT || e.ct == CT_ENUM || e.ct == CT_SUM) {
        export_types_mark(cg, et, e.decl, dir);
    }
}

/* Fill @p et from every `@export` task's signature: parameters mark IN,
 * returns mark OUT. False (with cg_fail) when the table could not be
 * allocated or a public C name is refused; the caller ends the table with
 * export_types_fini. */
static bool
export_types_collect(cg_t *cg, export_types_t *et)
{
    et->count = cg->prog->items.count;
    et->dirs = calloc(et->count > 0 ? et->count : 1, sizeof *et->dirs);
    if (et->dirs == NULL) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "out of memory collecting the '@export' type closure");
        return false;
    }
    for (size_t i = 0; i < et->count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (!is_export_task(d)) {
            continue;
        }
        for (size_t p = 0; p < d->items.count; p++) {
            const velo_ast_node_t *param = d->items.items[p];
            if (param_ctype(cg, param) == CT_LIST_I64) {
                export_lists_mark(cg, et, export_param_type(param),
                                  EXPORT_DIR_IN);
            } else {
                export_types_mark(cg, et, export_param_decl(cg, param),
                                  EXPORT_DIR_IN);
            }
        }
        if (task_ret_ctype(cg, d) == CT_LIST_I64) {
            export_lists_mark(cg, et, task_ret_type(d), EXPORT_DIR_OUT);
        } else {
            export_types_mark(cg, et, export_ret_decl(cg, d), EXPORT_DIR_OUT);
        }
    }
    if (!cg->failed) {
        export_types_check_collisions(cg, et);
    }
    if (!cg->failed) {
        /* Not inside the tag check: that one returns early on a closure with
         * no types, while an export alone still spells an ordinary name. */
        export_check_ordinary_names(cg, et);
    }
    return !cg->failed;
}

/* The TAIL of a list element's mirror as a malloc'd C string — `int` / … /
 * `Point` / `ast_Ident` — the string twin of cx_export_elem_tail, for the
 * collision guard below (a cx node renders only into cg->out). NULL on OOM. */
static char *
export_elem_tail_str(const cg_t *cg, const export_elem_t *e)
{
    const char *fixed = NULL;
    switch (e->ct) {
    case CT_INT:
        fixed = "int";
        break;
    case CT_FLOAT:
        fixed = "float";
        break;
    case CT_BOOL:
        fixed = "bool";
        break;
    case CT_STRING:
        fixed = e->is_bytes ? "bytes" : "str";
        break;
    default:
        break;
    }
    if (fixed != NULL) {
        char *r = malloc(strlen(fixed) + 1);
        if (r != NULL) {
            memcpy(r, fixed, strlen(fixed) + 1);
        }
        return r;
    }
    return export_public_tail(cg, e->decl);
}

/* THE MIRROR-NAME COLLISION GUARD (review finding). Every
 * public mirror is `<stem>_<tail>`: a struct's or enum's tail is its velo name
 * (or `<module>_<Name>`), a list's is `List_<elem tail>`. Those spellings are
 * readable rather than unforgeable, so two different velo types CAN
 * spell one C name — a main-module `struct List_int` beside a `List[int]`
 * parameter; a module `List` exporting `Point` beside a `List[Point]`; S2's
 * recorded `ast_Binary` vs `ast.Binary`. Without this the header redefined
 * the tag and `--emit-lib` still exited 0 — the failure surfaced in the
 * host's compile, naming generated text the author never wrote. So the
 * closure's tails are spelled once here and a duplicate is a cg_fail that
 * names both velo types. O(n^2) in strcmp over a handful of names. */
static void
export_types_check_collisions(cg_t *cg, const export_types_t *et)
{
    size_t cap = et->nlists;
    for (size_t i = 0; i < et->count; i++) {
        /* A sum spells TWO tags (S4): its mirror and the derived
         * `<tail>_tag` enum, which shares C's tag namespace with a struct or
         * enum mirror that happens to be named `<X>_tag`. */
        cap += et->dirs[i] != 0;
        cap += et->dirs[i] != 0 &&
               cg->prog->items.items[i]->kind == VELO_AST_SUM_DECL;
    }
    if (cap == 0) {
        return;
    }
    char **tails = (char **)calloc(cap, sizeof *tails);
    const char **what = (const char **)calloc(cap, sizeof *what);
    size_t n = 0;
    bool oom = tails == NULL || what == NULL;
    for (size_t i = 0; i < et->count && !oom; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (et->dirs[i] == 0) {
            continue;
        }
        export_elem_t e = {CT_STRUCT, d, false};
        tails[n] = export_elem_tail_str(cg, &e);
        what[n] = d->kind == VELO_AST_ENUM_DECL  ? "enum"
                  : d->kind == VELO_AST_SUM_DECL ? "sum"
                                                 : "struct";
        oom = tails[n] == NULL;
        n++;
        if (oom || d->kind != VELO_AST_SUM_DECL) {
            continue;
        }
        /* A variant spelled `NONE` would mint `<stem>_<X>_NONE` twice (the
         * None member and the variant's constant). export_check_ordinary_names
         * would refuse it too; this arm runs first for its sharper message. */
        for (size_t v = 0; v < d->items.count; v++) {
            const velo_ast_node_t *vn = d->items.items[v];
            if (vn->text_len == 4 && memcmp(vn->text, "NONE", 4) == 0) {
                char msg[VELO_LANG_EVAL_ERROR_MAX];
                snprintf(msg, sizeof msg,
                         "'@export' reaches the sum '%.*s', whose variant "
                         "'NONE' would share the C tag constant "
                         "'%s_%s_NONE' with the sum's None member: rename "
                         "the variant",
                         (int)d->text_len, d->text, cg->lib_prefix,
                         tails[n - 1]);
                cg_fail(cg, d, VELO_CG_UNSUPPORTED, msg);
                oom = true; /* stop spelling; the loops below free */
                break;
            }
        }
        if (oom) {
            break;
        }
        tails[n] = malloc(strlen(tails[n - 1]) + 5);
        if (tails[n] != NULL) {
            snprintf(tails[n], strlen(tails[n - 1]) + 5, "%s_tag",
                     tails[n - 1]);
        }
        what[n] = "sum's tag enum";
        oom = tails[n] == NULL;
        n++;
    }
    for (size_t i = 0; i < et->nlists && !oom; i++) {
        char *elem = export_elem_tail_str(cg, &et->lists[i].elem);
        if (elem == NULL) {
            oom = true;
            break;
        }
        tails[n] = malloc(strlen(elem) + 6);
        if (tails[n] != NULL) {
            snprintf(tails[n], strlen(elem) + 6, "List_%s", elem);
        }
        what[n] = "List";
        oom = tails[n] == NULL;
        free(elem);
        n++;
    }
    if (oom && !cg->failed) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "out of memory checking the '@export' mirror names");
    }
    for (size_t i = 0; i < n && !cg->failed; i++) {
        for (size_t j = i + 1; j < n; j++) {
            if (strcmp(tails[i], tails[j]) == 0) {
                char msg[VELO_LANG_EVAL_ERROR_MAX];
                snprintf(msg, sizeof msg,
                         "'@export' reaches two types whose C mirrors would "
                         "share the name '%s_%s' (a %s and a %s): rename one "
                         "of them",
                         cg->lib_prefix, tails[i], what[i], what[j]);
                cg_fail(cg, NULL, VELO_CG_UNSUPPORTED, msg);
                break;
            }
        }
    }
    for (size_t i = 0; i < n; i++) {
        free(tails[i]);
    }
    free((void *)tails);
    free((void *)what);
}

/* One name the unit or its header defines in C's ORDINARY identifier
 * namespace: @p name the C spelling, @p what the velo declaration it comes
 * from (for the diagnostic), @p at where to report it (NULL for an imported
 * declaration), @p task true for an exported function, @p tag_only true for a
 * mirror's tag (checked for the reserved run, not against this namespace).
 * Both strings are owned. */
typedef struct {
    char *name;
    char *what;
    const velo_ast_node_t *at;
    bool task;
    bool tag_only;
} export_name_t;

/* printf into a fresh malloc'd string, or NULL. */
static char *export_strf(const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

static char *
export_strf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int len = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (len < 0) {
        return NULL;
    }
    char *r = malloc((size_t)len + 1);
    if (r != NULL) {
        va_start(ap, fmt);
        vsnprintf(r, (size_t)len + 1, fmt, ap);
        va_end(ap);
    }
    return r;
}

/* Append (@p name, @p what), taking both (either may be NULL from a failed
 * export_strf), to @p names, grown by doubling. False on OOM, with both
 * freed. */
static bool
export_names_push(export_name_t **names, size_t *n, size_t *cap, char *name,
                  char *what, const velo_ast_node_t *at, bool task)
{
    if (name != NULL && what != NULL && *n == *cap) {
        size_t ncap = *cap == 0 ? 32 : *cap * 2;
        export_name_t *grown = realloc(*names, ncap * sizeof *grown);
        if (grown != NULL) {
            *names = grown;
            *cap = ncap;
        }
    }
    if (name == NULL || what == NULL || *n == *cap) {
        free(name);
        free(what);
        return false;
    }
    (*names)[*n] = (export_name_t){name, what, at, task, false};
    (*n)++;
    return true;
}

/* The velo spelling of @p d's name for a diagnostic, malloc'd: `Name`, or
 * `module.Name` for an imported declaration; NULL on OOM. */
static char *
export_velo_name_str(const cg_t *cg, const velo_ast_node_t *d)
{
    const char *mod = NULL;
    const char *name = NULL;
    uint32_t modlen = 0;
    uint32_t namelen = 0;
    user_name_parts_dotted(cg, d, &mod, &modlen, &name, &namelen);
    if (mod != NULL) {
        return export_strf("%.*s.%.*s", (int)modlen, mod, (int)namelen, name);
    }
    return export_strf("%.*s", (int)namelen, name);
}

/* Is @p d declared in an imported module? Its position then belongs to that
 * module's file, which a diagnostic of the main unit cannot name. */
static bool
export_decl_imported(const cg_t *cg, const velo_ast_node_t *d)
{
    const char *mod = NULL;
    const char *name = NULL;
    uint32_t modlen = 0;
    uint32_t namelen = 0;
    user_name_parts(cg, d, &mod, &modlen, &name, &namelen);
    return mod != NULL;
}

/* THE ORDINARY-NAMESPACE GUARD. The mirrors' tags are one C namespace (the
 * check above); everything else the header spells public shares the OTHER
 * one, with the exports: `<stem>_<task>` per export, `<stem>_<E>_<M>` per enum
 * member, `<stem>_<X>_NONE` / `<stem>_<X>_<V>` per sum tag constant, and
 * `<stem>_shape_<S>` / `<stem>_sum_<X>` per shape table. Those spellings are
 * readable rather than unforgeable (a single `_` joins velo names that may
 * hold `_`), so enum `E` member `M_N` and enum `E_M` member `N`, or an export
 * `E_M` beside enum `E`'s `M`, spell one C name. Each name is spelled once
 * here and a duplicate is refused naming both velo declarations, rather than
 * left to the host's compile. A public name that holds the reserved run is
 * refused too: a velo name that starts or ends with `_` can rebuild a joint at
 * a `_` boundary (enum `__I_` member `_in_str` spells the unit's private str
 * in-copy), and the run is what keeps those helpers apart from every public
 * name. A diagnostic is positioned at a main-module declaration of the pair,
 * never at an imported one (its line belongs to another file); a refusal
 * naming only an imported declaration has no position. A message too long
 * for the diagnostic drops the C name, never the advice. */
static void
export_check_ordinary_names(cg_t *cg, const export_types_t *et)
{
    const char *stem = cg->lib_prefix;
    export_name_t *names = NULL;
    size_t n = 0;
    size_t cap = 0;
    bool ok = true;
    for (size_t i = 0; i < et->count && ok; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        int dl = (int)d->text_len;
        if (is_export_task(d)) {
            ok = export_names_push(
                &names, &n, &cap, export_strf("%s_%.*s", stem, dl, d->text),
                export_strf("task '%.*s'", dl, d->text), d, true);
            continue;
        }
        if (et->dirs[i] == 0) {
            continue;
        }
        export_elem_t e = {CT_STRUCT, d, false};
        char *tail = export_elem_tail_str(cg, &e);
        char *vn = export_velo_name_str(cg, d);
        const velo_ast_node_t *at = export_decl_imported(cg, d) ? NULL : d;
        const char *kind = d->kind == VELO_AST_STRUCT_DECL ? "struct"
                           : d->kind == VELO_AST_SUM_DECL  ? "sum"
                                                           : "enum";
        ok = tail != NULL && vn != NULL &&
             /* The mirror's own tag, `<stem>_<tail>`: checked for the run
              * only (the tag namespace's duplicates are the check above). */
             export_names_push(&names, &n, &cap,
                               export_strf("%s_%s", stem, tail),
                               export_strf("the %s '%s'", kind, vn), at, false);
        if (ok) {
            names[n - 1].tag_only = true;
        }
        if (ok && d->kind != VELO_AST_ENUM_DECL) {
            ok = export_names_push(
                &names, &n, &cap,
                export_strf("%s_%s_%s", stem,
                            d->kind == VELO_AST_SUM_DECL ? "sum" : "shape",
                            tail),
                export_strf("the shape table of the %s '%s'", kind, vn), at,
                false);
        }
        if (ok && d->kind == VELO_AST_SUM_DECL) {
            ok = export_names_push(
                &names, &n, &cap, export_strf("%s_%s_NONE", stem, tail),
                export_strf("the None tag of the sum '%s'", vn), at, false);
        }
        /* An enum's members and a sum's variants, as the header spells them
         * (emit_export_mirror_enum, cx_export_sum_tag_const). */
        bool sum = d->kind == VELO_AST_SUM_DECL;
        if (sum || d->kind == VELO_AST_ENUM_DECL) {
            for (size_t m = 0; m < d->items.count && ok; m++) {
                const velo_ast_node_t *mn = d->items.items[m];
                int ml = (int)mn->text_len;
                ok = export_names_push(
                    &names, &n, &cap,
                    export_strf("%s_%s_%.*s", stem, tail, ml, mn->text),
                    export_strf(sum ? "sum '%s' variant '%.*s'"
                                    : "enum '%s' member '%.*s'",
                                vn, ml, mn->text),
                    at, false);
            }
        }
        free(tail);
        free(vn);
    }
    if (!ok) {
        cg_fail(cg, NULL, VELO_CG_UNSUPPORTED,
                "out of memory checking the '@export' C names");
    }
    size_t stemlen = strlen(stem);
    for (size_t i = 0; i < n && !cg->failed; i++) {
        if (strstr(names[i].name + stemlen, VELO_MANGLE_SEP) != NULL) {
            char msg[VELO_LANG_EVAL_ERROR_MAX];
            const char *more = names[i].at == NULL ? " or its module" : "";
            int len =
                snprintf(msg, sizeof msg,
                         "'@export' reaches %s, whose C name '%s' holds "
                         "the reserved run '%s': rename it%s",
                         names[i].what, names[i].name, VELO_MANGLE_SEP, more);
            if (len < 0 || (size_t)len >= sizeof msg) {
                /* Too long for the diagnostic: drop the C name so the
                 * advice survives. */
                snprintf(msg, sizeof msg,
                         "'@export' reaches %s, whose C name holds '%s': "
                         "rename it%s",
                         names[i].what, VELO_MANGLE_SEP, more);
            }
            cg_fail(cg, names[i].at, VELO_CG_UNSUPPORTED, msg);
        }
    }
    for (size_t i = 0; i < n && !cg->failed; i++) {
        if (names[i].tag_only) {
            continue;
        }
        for (size_t j = i + 1; j < n; j++) {
            if (names[j].tag_only ||
                strcmp(names[i].name, names[j].name) != 0) {
                continue;
            }
            /* A task is renamed most cheaply, so a pair holding one says so
             * in the S5 form; any other pair names both declarations. */
            const export_name_t *t = names[i].task   ? &names[i]
                                     : names[j].task ? &names[j]
                                                     : NULL;
            const export_name_t *o = t == &names[i] ? &names[j] : &names[i];
            char msg[VELO_LANG_EVAL_ERROR_MAX];
            int len;
            if (t != NULL) {
                len = snprintf(msg, sizeof msg,
                               "'@export' %s would share the C name '%s' with "
                               "%s: rename the task",
                               t->what, t->name, o->what);
            } else {
                len = snprintf(msg, sizeof msg,
                               "'@export' reaches %s and %s, both spelled "
                               "'%s' in C: rename one",
                               names[i].what, names[j].what, names[i].name);
            }
            if (len < 0 || (size_t)len >= sizeof msg) {
                /* Too long for the diagnostic: drop the C name so the
                 * advice survives. */
                if (t != NULL) {
                    snprintf(msg, sizeof msg,
                             "'@export' %s shares one C name with %s: rename "
                             "the task",
                             t->what, o->what);
                } else {
                    snprintf(msg, sizeof msg,
                             "'@export' reaches %s and %s, which share one C "
                             "name: rename one",
                             names[i].what, names[j].what);
                }
            }
            cg_fail(cg,
                    t != NULL             ? t->at
                    : names[j].at != NULL ? names[j].at
                                          : names[i].at,
                    VELO_CG_UNSUPPORTED, msg);
            break;
        }
    }
    for (size_t i = 0; i < n; i++) {
        free(names[i].name);
        free(names[i].what);
    }
    free(names);
}

static void
export_types_fini(export_types_t *et)
{
    free(et->dirs);
    et->dirs = NULL;
    et->count = 0;
    free(et->lists);
    et->lists = NULL;
    et->nlists = 0;
    et->lists_cap = 0;
}

/* Does the closure @p et hold any type at all (so the header gets a mirrors
 * section and the unit its converters)? */
bool
export_types_any(const export_types_t *et)
{
    if (et->nlists > 0) {
        return true;
    }
    for (size_t i = 0; i < et->count; i++) {
        if (et->dirs[i] != 0) {
            return true;
        }
    }
    return false;
}

/* Does the closure @p et reach a SUM (S4)? Read where the header's shared
 * prose gains its sum sentences — conditionally, so a sum-free library's
 * header stays byte-identical to S3's. */
bool
export_types_any_sum(const cg_t *cg, const export_types_t *et)
{
    for (size_t i = 0; i < et->count; i++) {
        if (et->dirs[i] != 0 &&
            cg->prog->items.items[i]->kind == VELO_AST_SUM_DECL) {
            return true;
        }
    }
    return false;
}

/* Does the IN side of @p et carry a str/bytes anywhere a helper copies it — a
 * struct FIELD, or a list ELEMENT — so the unit needs the shared
 * `in_str` in-copy (cx_export_in_str_name)? Only the IN side has a helper; the
 * out-copy of a string is velo_export_str_copy (cgexport.h), which is public
 * already. */
bool
export_types_need_in_str(const cg_t *cg, const export_types_t *et)
{
    for (size_t i = 0; i < et->nlists; i++) {
        if ((et->lists[i].dirs & EXPORT_DIR_IN) != 0 &&
            et->lists[i].elem.ct == CT_STRING) {
            return true;
        }
    }
    for (size_t i = 0; i < et->count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if ((et->dirs[i] & EXPORT_DIR_IN) == 0 ||
            d->kind != VELO_AST_STRUCT_DECL) {
            continue;
        }
        for (size_t f = 0; f < d->items.count; f++) {
            if (field_ctype(cg, d, NULL, d->items.items[f]) == CT_STRING) {
                return true;
            }
        }
    }
    return false;
}

/* The whole export surface, emitted LAST: the wrappers call
 * velo_cg_fault_site, which emit_fault_site_table has by then declared and
 * defined. The struct converters come first (the wrappers call them), the
 * header last (it needs nothing from the unit, and emitting it only after
 * every wrapper succeeded keeps a failed emit from leaving a header behind). */
void
emit_export_surface(cg_t *cg)
{
    if (cg->failed) {
        return;
    }
    export_types_t et = {NULL, 0, NULL, 0, 0};
    if (!export_types_collect(cg, &et)) {
        /* The dirs table may already be allocated when the list table's
         * growth fails (S3) — end the whole table either way. */
        export_types_fini(&et);
        return;
    }
    emit_export_converters(cg, &et);
    if (!cg->failed) {
        /* The shape tables (S5) after the converters: both read the mirrors,
         * which the unit's own header include already declared. */
        emit_export_shape_tables(cg, &et);
    }
    if (!cg->failed) {
        emit_export_boot(cg);
    }
    for (size_t i = 0; i < cg->prog->items.count && !cg->failed; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (is_export_task(d)) {
            emit_export_wrapper(cg, d);
        }
    }
    if (!cg->failed) {
        emit_export_header(cg, &et);
    }
    export_types_fini(&et);
}
