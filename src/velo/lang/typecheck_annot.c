/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_annot.c
 * @brief Annotation resolution and the ambient error declarations.
 *
 * Split out of typecheck.c (mechanical move, no logic changes): mapping a
 * VELO_AST_TYPE annotation to a type (builtin, error-union, struct, nominal,
 * function-type and `Array[...]`/`Tensor[...]` bracket spellings) and the
 * ambient error declarations a fallible result is built on. Its siblings:
 * typecheck_annot_reach.c (the task-boundary reach walks),
 * typecheck_annot_subst.c (generic unification and substitution, the
 * recorded-type round trip, the AST recording helpers) and typecheck_sym.c (the
 * per-task symbol table). What one of them calls from another is declared in
 * typecheck_internal.h. See typecheck.c's own top-of-file doc for the two-pass
 * checker this file is a satellite of.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast_module.h" /* velo_ast_private_reaches */
#include "velo/lang/dtype.h"      /* the dtype table (T2 checker half) */
#include "velo/lang/mangle.h" /* the joint a mono clone's name is built on */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h" /* the public dtype helpers */
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_mock.h" /* Mock[P] */
#include "velo/lang/typecheck_served.h"
#include "velo/lang/typecheck_shared.h"

/* Map a VELO_AST_TYPE annotation to a type, and (during the recording check)
 * persist it on the annotation node's rtype so the C backend reads the resolved
 * type instead of re-matching the annotation's spelling / re-scanning struct
 * names. A NULL annotation is "any" and records nothing. */
type_t
ty_from_annotation(tc_t *tc, const velo_ast_node_t *type_node)
{
    tc_mock_rewrite_type(tc, type_node);
    type_t t = ty_from_annotation_impl(tc, type_node);
    if (tc_refuse_nested_optional(tc, type_node, &t)) {
        t = scalar(TY_ANY);
    }
    if (type_node != NULL) {
        record_node_type(tc, type_node, t);
    }
    return t;
}

/* The error STRUCT_DECL behind member @p i of error set @p set: a minted
 * error union's variant IDENT carries it from the mint (resolved_decl), a
 * single-error set IS it. */
static const velo_ast_node_t *
eu_member_decl(const velo_ast_node_t *set, size_t i)
{
    return set->kind == VELO_AST_SUM_DECL ? set->items.items[i]->resolved_decl
                                          : set;
}

/* Every error variant of @p sub is present in @p sup (each side is a single
 * error STRUCT_DECL or a synthesized SUM_DECL over several) — the `!`
 * propagation rule: the enclosing task's error set must be a superset of the
 * propagated expression's. Membership is by declaration identity, as
 * struct_in_sum's: two modules may each declare an `error struct E`, distinct
 * decls with distinct runtime tags, so a spelling match would let one
 * propagate into the other's set and the caller's match would never fire. */
bool
eu_errs_subset(const velo_ast_node_t *sub, const velo_ast_node_t *sup)
{
    if (sub == sup) {
        return true;
    }
    size_t nsub = sub->kind == VELO_AST_SUM_DECL ? sub->items.count : 1;
    size_t nsup = sup->kind == VELO_AST_SUM_DECL ? sup->items.count : 1;
    for (size_t i = 0; i < nsub; i++) {
        const velo_ast_node_t *v = eu_member_decl(sub, i);
        /* The mint stamps each variant and a re-check reuses the minted
         * node. */
        assert(v != NULL);
        bool found = false;
        for (size_t j = 0; j < nsup && !found; j++) {
            found = eu_member_decl(sup, j) == v;
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

/* THE AMBIENT BUILTIN ERROR SET, in one place. Each row is a reserved name
 * and the name of its FIRST field (the second is always `code: int`):
 *
 *   IoError { path: str, code: int }      open/connect/listen
 *   ValueError { text: str, code: int }   int(s)/float(s), chars()
 *   RefineError { name: str, code: int }  <Refine>.of(v)
 *   EOFError { text: str, code: int }     input()
 *   StopIteration { text: str, code: int }  next(it)
 *   TimeoutError { waited: int }          recv(ch, timeout=d)
 *
 * Read by the `! E` annotation arm, which must synthesize an ambient decl a
 * signature names before any call has minted it, and by ambient_error_decl
 * for each row's field types. The rows are data so that adding one is a row
 * rather than a fourth copy of the same six lines. */
static const struct {
    const char *name;
    const char *f0;
    const char *f0type; /* the first field's type */
    bool code;          /* a second field `code: int` */
} g_ambient_errors[] = {
    /* clang-format off */
    {"IoError", "path", "str", true},
    {"ValueError", "text", "str", true},
    {"RefineError", "name", "str", true},
    {"EOFError", "text", "str", true},
    {"StopIteration", "text", "str", true},
    {"TimeoutError", "waited", "int", false},
    /* clang-format on */
};

/* The AMBIENT builtin error structs (the set is g_ambient_errors above;
 * @p f0name is the row's first field; its type and whether a `code: int`
 * follows are the row's, `str` and yes for a name the table lacks) —
 * synthesized on demand (a fallible builtin was referenced, or a refinement's
 * `.of`) as REAL program-owned decls in items, exactly like the
 * multi-error sum below, so both backends emit their ctor/cgproto
 * machinery and user code spells the name in match arms and `! E` sets
 * naturally. A USER-declared struct of any of these names is rejected: the
 * names belong to the builtin surface. NULL on failure (tc->failed set). */
const velo_ast_node_t *
ambient_error_decl(tc_t *tc, const velo_ast_node_t *at, const char *name,
                   const char *f0name)
{
    uint32_t nlen = (uint32_t)strlen(name);
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    /* The ambient decl joins the struct table and items together, after every
     * user decl: the first struct the index answers is the first in items. */
    const velo_ast_node_t *d = struct_lookup_any(tc, name, nlen);
    if (d != NULL) {
        if (d->prog_owned && d->op == VELO_TOK_KW_ERROR) {
            return d; /* ours (a re-check, or a second fallible call) */
        }
        tc_fail(tc, VELO_ERROR_LANG_TYPE, d,
                "'%s' is a builtin error type (the error half of a "
                "fallible builtin, or of a refinement's '.of') — rename "
                "this struct",
                name);
        return NULL;
    }
    velo_ast_node_t *io = derive_named(VELO_AST_STRUCT_DECL, at, name, nlen);
    if (io == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    io->op = VELO_TOK_KW_ERROR;
    const char *f0type = "str";
    size_t nfields = 2;
    for (size_t r = 0;
         r < sizeof(g_ambient_errors) / sizeof(g_ambient_errors[0]); r++) {
        if (strcmp(g_ambient_errors[r].name, name) == 0) {
            f0type = g_ambient_errors[r].f0type;
            nfields = g_ambient_errors[r].code ? 2 : 1;
        }
    }
    const struct {
        const char *fname;
        const char *tname;
    } fields[] = {{f0name, f0type}, {"code", "int"}};
    for (size_t i = 0; i < nfields; i++) {
        velo_ast_node_t *f = derive_named(VELO_AST_FIELD, at, fields[i].fname,
                                          (uint32_t)strlen(fields[i].fname));
        velo_ast_node_t *ty = derive_named(VELO_AST_TYPE, at, fields[i].tname,
                                           (uint32_t)strlen(fields[i].tname));
        if (f == NULL || ty == NULL || !ast_items_append(&io->items, f)) {
            velo_ast_free(f);
            velo_ast_free(ty);
            velo_ast_free(io);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
            return NULL;
        }
        f->a = ty;
        /* Stamped HERE, not left to check_struct_fields: a decl minted after
         * that pass ran (a fallible call's error half, a refinement's `.of`,
         * resolved in the body pass) otherwise reaches the VM's struct
         * layout with an unrecorded field on a program's FIRST check --
         * velo_lang_run_vm over a fresh parse. */
        record_node_type(tc, f, tc_field_type(tc, f));
    }
    io->prog_owned = true;
    /* Reachable from EVERY module through velo_ast_reachable_as's derived
     * arm — the ONE visibility rule the checker and both backends share.
     * A module-scoped lookup would hide the ambient decl from all but its
     * birth module (it is born wherever the first fallible call sits), and
     * a builtin's error half cannot demand an import; the name reservation
     * above is the access control. */
    io->derived = true;
    /* Own LAST: on a partial failure velo_ast_free(io) must not run on a
     * node the program's owned pool (or items) would free again. */
    if (!struct_table_append(tc, io)) {
        io->prog_owned = false;
        velo_ast_free(io);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    if (!ast_items_append(&prog->items, io)) {
        tc->nstructs--;
        tc_nameidx_pop(&tc->struct_idx);
        io->prog_owned = false;
        velo_ast_free(io);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    if (!velo_ast_own(prog, io)) {
        prog->items.count--;
        tc->nstructs--;
        tc_nameidx_pop(&tc->struct_idx);
        io->prog_owned = false;
        velo_ast_free(io);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    return io;
}

/* @ref errunion_ok_holds_error (typecheck_internal.h). */
bool
errunion_ok_holds_error(type_t ok, const velo_ast_node_t *edecl)
{
    type_t okh = ok.kind == TY_OPTIONAL && ok.elem != NULL ? *ok.elem : ok;
    return (okh.kind == TY_STRUCT && okh.sdecl == edecl) ||
           (okh.kind == TY_SUM && struct_in_sum(okh.sdecl, edecl)) ||
           (okh.kind == TY_PROTOCOL &&
            struct_satisfies_protocol(edecl, okh.sdecl));
}

/* The synthesized anonymous SUM_DECL for a multi-error union's error half —
 * a REAL sum appended to program->items, so both backends' existing sum
 * machinery (cgproto crossing, match dispatch, __str__) serves it with no
 * new emitter code. Canonical: variants sorted by (name, mod_id), and the
 * minted name is derived from that sorted set, so `A | B` and `B | A` (and
 * a re-check of the same PROGRAM) resolve to ONE decl — the dedup scans
 * items for the minted name, so the name must be injective over the set:
 * each member is `<len>_<name>_<module id>`, the length fencing a name's own
 * `_`s (`P | Q_0__R` beside `P_0__Q | R`). The name holds the reserved `___`
 * joint, so no user sum can collide. NULL on failure (tc->failed set on
 * OOM). */
const velo_ast_node_t *
errunion_sum_decl(tc_t *tc, const velo_ast_node_t *at,
                  const velo_ast_node_t **edecls, size_t ne)
{
    const velo_ast_node_t *sorted[8];
    for (size_t i = 0; i < ne; i++) {
        sorted[i] = edecls[i];
    }
    for (size_t i = 1; i < ne; i++) { /* insertion sort; ne <= 8 */
        const velo_ast_node_t *v = sorted[i];
        size_t j = i;
        while (j > 0) {
            const velo_ast_node_t *u = sorted[j - 1];
            uint32_t min =
                u->text_len < v->text_len ? u->text_len : v->text_len;
            int c = memcmp(u->text, v->text, min);
            if (c == 0) {
                c = u->text_len < v->text_len ? -1
                    : u->text_len > v->text_len
                        ? 1
                        : (int)u->mod_id - (int)v->mod_id;
            }
            if (c <= 0) {
                break;
            }
            sorted[j] = u;
            j--;
        }
        sorted[j] = v;
    }
    char name[256];
    size_t off =
        (size_t)snprintf(name, sizeof(name), "eu" VELO_MANGLE_JOINT_INTERNAL);
    for (size_t i = 0; i < ne && off < sizeof(name); i++) {
        int w = snprintf(name + off, sizeof(name) - off, "%s%u_%.*s_%u",
                         i > 0 ? "__" : "", (unsigned)sorted[i]->text_len,
                         (int)sorted[i]->text_len, sorted[i]->text,
                         (unsigned)sorted[i]->mod_id);
        off += w > 0 ? (size_t)w : 0;
    }
    if (off >= sizeof(name)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "the error union's synthesized name is too long");
        return NULL;
    }
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_SUM_DECL && d->text_len == (uint32_t)off &&
            memcmp(d->text, name, off) == 0) {
            return d; /* the re-check / another site formed it already */
        }
    }
    const char *owned = velo_ast_own_text(prog, name, off);
    if (owned == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    velo_ast_node_t *sum =
        derive_named(VELO_AST_SUM_DECL, at, owned, (uint32_t)off);
    if (sum == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    /* derive_node stamped `sum->mod_id` from `at`'s OWN mod_id (its general
     * rule: synthesized code belongs to the module it is synthesized INTO),
     * which is right when `at` is a top-level decl the loader stamps
     * directly, but `at` here is a signature's ERRUNION_TYPE annotation node
     * — nested well below the TASK_DECL the loader actually stamps.
     * merge_program only recurses mod_id into a struct's fields/methods, a
     * protocol's signatures, an enum's methods and a sum's variants (each
     * documented at its own stamping site); it never recurses into a task's
     * return-annotation subtree (parse_errunion_tail only ever produces an
     * ERRUNION_TYPE as a `-> T ! E` / `-> yields T ! E` tail, so this is
     * reached from a signature builder — build_task_sig or a method's own —
     * never from a field or a local annotation), so `at->mod_id` is whatever
     * the parser defaulted it to (0 = main) on every module but main's own.
     * This sum is reused across BOTH backends' re-checks of the same
     * PROGRAM (the name-dedup lookup above), and a later pass validates its
     * variants (the sum-variant check, "sum variant '%.*s' is not a
     * declared struct") against whatever module `sum->mod_id` names —
     * main's scope by the inherited default, demanding an unrelated caller
     * import every error struct BY NAME even when it never imports the
     * fallible task that names them. `tc->cur_mod` is the
     * right answer instead: every signature builder that can mint one sets
     * it to the DECLARING module before resolving the annotation — the same
     * rule a sum's own hand-written variants and a struct's fields already
     * follow — and each variant is only ever reached here after
     * ty_from_annotation has already resolved it under that SAME cur_mod, so
     * the module this stamps is always one the variants are visible from.
     * (The dedup lookup above runs BEFORE this stamp, so of two modules
     * minting an identical union the first one's mod_id sticks — still
     * safe, since an identical minted name means an identical variant decl
     * set, and any module that could mint it had already resolved every
     * variant in that set.) */
    sum->mod_id = tc->cur_mod;
    sum->op = VELO_TOK_KW_ERROR; /* synthesized-for-errors marker */
    for (size_t i = 0; i < ne; i++) {
        velo_ast_node_t *v = derive_named(VELO_AST_IDENT, at, sorted[i]->text,
                                          sorted[i]->text_len);
        if (v == NULL || !ast_items_append(&sum->items, v)) {
            velo_ast_free(v);
            velo_ast_free(sum);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
            return NULL;
        }
        v->mod_id = sorted[i]->mod_id;
        /* The variant's own decl, stamped at the mint: the
         * name alone does not identify it outside its module (`! mx.A |
         * mx.B` read in a caller that declares its own `A`), so a backend
         * reads this instead of re-resolving the text. Written on every
         * check, not only a recording one: the node is minted here, from
         * exactly this decl, and the dedup above reuses it. */
        v->resolved_decl = sorted[i];
    }
    /* The loader's merged program frees SHALLOWLY (its items are borrowed
     * from the modules), so a node WE add to items must ride the program's
     * expansion pool or it leaks — the monomorphized-clone pattern
     * (ast.h: velo_ast_own + prog_owned, so the parent's free leaves it to
     * the pool). ASan showed exactly this leak on the driver path. */
    sum->prog_owned = true;
    if (!velo_ast_own(prog, sum) || !ast_items_append(&prog->items, sum)) {
        sum->prog_owned = false;
        velo_ast_free(sum);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
        return NULL;
    }
    return sum;
}

/* Every storage format's spelling, for a diagnostic — built from dtype.h's ONE
 * table rather than re-listed, so a format added there cannot go unmentioned
 * here. Returns @p buf. */
static const char *
dtype_name_list(char *buf, size_t cap)
{
    size_t used = 0;
    buf[0] = '\0';
    for (int i = 0; i < VELO_DTYPE_LIMIT; i++) {
        const char *n = velo_dtype_name((velo_dtype_t)i);
        if (n == NULL) {
            continue;
        }
        int w =
            snprintf(buf + used, cap - used, "%s%s", used > 0 ? ", " : "", n);
        if (w <= 0 || (size_t)w >= cap - used) {
            break;
        }
        used += (size_t)w;
    }
    return buf;
}

/* The index expressions of a subscript, in AXIS ORDER. `n->b` is axis 0 and
 * `n->items` carries axes 1.. (T1 widened VELO_AST_INDEX to hold the extra
 * arguments there). Two tiny accessors rather than the arithmetic inline,
 * because five sites walk a multi-index — the checker's read arm, its write
 * arm, the gate, and both emitters — and `k - 1` written by hand at each is
 * exactly the off-by-one nobody re-derives correctly the fifth time. */
size_t
index_arity(const velo_ast_node_t *n)
{
    return 1 + n->items.count;
}

const velo_ast_node_t *
index_arg(const velo_ast_node_t *n, size_t k)
{
    return k == 0 ? n->b : n->items.items[k - 1];
}

/* STATIC bounds: the compile-error half of the DEC-4-FAULT-SEAM rule for
 * `a[i]` / `t[i, j]` (a violation is a compile error where the compiler can see
 * it, a FAULT where it cannot). Visible only per-axis, and only where that
 * axis's extent is FIXED and that index FOLDS; every other combination is the
 * runtime half and this says nothing about it. Reports and returns false on a
 * violation.
 *
 * THE ARITY IS CHECKED FIRST AND IS ALWAYS STATIC, because the rank is part of
 * the type — but it is an UPPER bound rather than an equality:
 * FEWER indices than the rank names a rank-reducing VIEW (`t[i]` is row `i` of
 * a rank-2 tensor), and the axes it does name are bounds-checked here exactly
 * as a full index's are. MORE than the rank stays the compile error it was.
 * @p is_view reports which of the two this subscript is, so the caller can
 * hand back the element type or the view type from one decision; a WRITE
 * target passes NULL and keeps T4's equality rule, since storing a whole row
 * through `t[i] = row` is a second rule with no consumer.
 *
 * Negative indexing counts from the end of ITS OWN AXIS, extending the rank-1
 * rule rather than adding a second convention — so `t[-1, 0]` is the last row's
 * first element and the emitted bounds check is the same shape at every rank.
 */
bool
tensor_static_index_ok(tc_t *tc, type_t a, const velo_ast_node_t *at,
                       const velo_ast_node_t *sub, bool *is_view)
{
    size_t n = index_arity(sub);
    if (is_view != NULL) {
        *is_view = false;
    }
    if (n > (size_t)a.ndim || (is_view == NULL && n != (size_t)a.ndim)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "%s has rank %u, so it takes %u %s, got %zu", tn(a),
                (unsigned)a.ndim, (unsigned)a.ndim,
                a.ndim == 1 ? "index" : "indices", n);
        return false;
    }
    if (is_view != NULL) {
        *is_view = n < (size_t)a.ndim;
    }
    for (size_t k = 0; k < n; k++) {
        int64_t ci = 0;
        int64_t ext = a.dims[k];
        const velo_ast_node_t *idx = index_arg(sub, k);
        if (ext < 0 || idx == NULL || !const_int_index(idx, &ci)) {
            continue; /* the runtime half's business */
        }
        int64_t pos = ci < 0 ? ci + ext : ci;
        if (pos < 0 || pos >= ext) {
            /* Rank 1 keeps T3's message verbatim — the axis is not a fact a
             * reader of `a[7]` needs — and only a real tensor names one. */
            if (a.ndim == 1) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                        "index %lld is out of range for %s", (long long)ci,
                        tn(a));
            } else {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                        "index %lld is out of range for axis %zu of %s",
                        (long long)ci, k, tn(a));
            }
            return false;
        }
    }
    return true;
}

/* The type of a rank-reducing VIEW of @p a that drops its @p k leading axes —
 * `t[i]`'s result. The remaining extents are inherited verbatim,
 * dynamic ones included, so a row of a `Tensor[F32, [3, 2]]` is a statically
 * shaped `Array[F32, 2]` and a row of a bare `Tensor[F32]` is a dynamic
 * `Array[F32]`. @p k is 1..a.ndim-1 (tensor_static_index_ok has just proved
 * it). */
type_t
tensor_view_drop_axes(type_t a, size_t k)
{
    int64_t dims[VELO_TENSOR_MAX_RANK];
    uint8_t nd = (uint8_t)((size_t)a.ndim - k);
    for (uint8_t i = 0; i < nd; i++) {
        dims[i] = a.dims[k + i];
    }
    return tensor_of(a.dtype, dims, nd);
}

/* Resolve the STORAGE FORMAT argument of an `Array[…]` / `Tensor[…]` bracket.
 * Reports and returns false when @p dt does not name one.
 *
 * THE DTYPE NAMES ARE CONTEXTUAL, and this is the only place they are read
 * (naming.md R12 / DEC-49-R12): `F32` is a spelling recognised INSIDE these
 * brackets, never a keyword and never a reserved name, so a user struct called
 * `F32` keeps compiling. Nothing about that is enforced elsewhere — it holds
 * because no other site ever calls velo_lang_dtype_from_name_n. T4 adding a
 * second bracket spelling is exactly why this became a function: two call sites
 * that each spelled the lookup would be two places for the contextual rule to
 * stop holding.
 *
 * @param what the surface name to blame in the message ("Array" / "Tensor"). */
static bool
dtype_from_bracket_arg(tc_t *tc, const velo_ast_node_t *dt, const char *what,
                       velo_dtype_t *out)
{
    char names[128];
    /* A format is a BARE name: `Array[List[int]]` (items) and `Array[m.F32]`
     * (a module qualifier in `a`) are neither, and saying so beats "'' is not
     * a storage format". */
    bool bare = dt->text != NULL && dt->items.count == 0 &&
                (dt->kind != VELO_AST_TYPE || dt->a == NULL);
    if (!bare || !velo_lang_dtype_from_name_n(dt->text, dt->text_len, out)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, dt,
                "'%.*s' is not a storage format; %s's element format is one "
                "of %s",
                (int)dt->text_len, dt->text != NULL ? dt->text : "", tc_a(what),
                dtype_name_list(names, sizeof names));
        return false;
    }
    return true;
}

/* Is @p e a BARE NAME — the one shape a dimension variable can have? Both node
 * kinds are reachable: a shape LIST's items are parsed as expressions
 * (VELO_AST_IDENT), while an `Array[F32, N]` annotation's length argument CAN
 * begin a type and arrives as a bare VELO_AST_TYPE. Nothing else may be
 * mistaken for a variable — `m.N`, `Box[N]` and `N + 1` are not names. */
static bool
bare_name_node(const velo_ast_node_t *e, const char **s, uint32_t *n)
{
    if (e == NULL || e->text == NULL || e->items.count != 0 || e->a != NULL ||
        (e->kind != VELO_AST_IDENT && e->kind != VELO_AST_TYPE)) {
        return false;
    }
    *s = e->text;
    *n = e->text_len;
    return true;
}

/* Resolve the `device=` keyword of an `Array[…]` / `Tensor[…]` bracket into a
 * @ref velo_lang_device_t id (naming.md R14).
 *
 * THE DEVICE NAMES ARE CONTEXTUAL, and this is the only place they are read —
 * R12's rule for the dtype spellings, inherited whole because the argument is
 * the same one: a device is not a type, it appears only inside this bracket,
 * and it must reserve NOTHING in user scope. `host` here is a spelling, never
 * a keyword and never a reserved name, so a user's variable, struct, field or
 * method called `host` keeps compiling. Nothing enforces that elsewhere; it
 * holds because no other site asks this question.
 *
 * EVERY name but `host` takes the SAME refusal, and the message names the GAP
 * rather than the name: `cuda` is not a typo, it is a device velo cannot place
 * a tensor on yet, and a program that says so deserves to be told that instead
 * of "unknown". That refusal is the whole user-visible surface of T6-1
 * (DEC-T6-8 was ruled (a) narrowly, on the condition that it exist). */
static bool
device_from_bracket_kwarg(tc_t *tc, const velo_ast_node_t *kw, uint8_t *out)
{
    const char *s = NULL;
    uint32_t n = 0;
    if (!bare_name_node(kw->a, &s, &n)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, kw->a != NULL ? kw->a : kw,
                "a device is a bare name: write `device=host`");
        return false;
    }
    if (n == 4 && memcmp(s, "host", 4) == 0) {
        *out = (uint8_t)VELO_LANG_DEVICE_HOST;
        return true;
    }
    /* SHORT ON PURPOSE, and the length was MEASURED from the built binary
     * against diag.h's 160-byte cap (T1's lesson: five diagnostics shipped
     * silently truncated). The gap-naming half is the whole point of the
     * message and it sits AFTER the offending name, so every byte spent
     * enumerating the reserved vocabulary is a byte a long device name would
     * eat first. The literal is 96 bytes, so a device name has 63 characters
     * of headroom — measured at the boundary, not derived. */
    tc_fail(tc, VELO_ERROR_LANG_TYPE, kw->a,
            "'%.*s' is not an available device: `host` is the only one today, "
            "and device backends are future work",
            (int)n, s);
    return false;
}

/* Split an `Array[…]` / `Tensor[…]` bracket's arguments into its POSITIONALS
 * and its optional `device=` keyword.
 *
 * ONE splitter for all four bracket sites — the two annotation arms and the
 * two constructor arms — for the reason dtype_from_bracket_arg became a
 * function in T4: a rule spelled once per spelling is a rule with somewhere to
 * stop holding. @p npos is the TRUE positional count even when it exceeds
 * TC_BRACKET_MAX_POS, so each caller still raises its own "too many" message
 * in its own surface's words (`Array[F32](n)` vs `Array[F32]`).
 *
 * @param what the surface name to blame ("Array" / "Tensor").
 * @param pos  filled with the first TC_BRACKET_MAX_POS positionals; the
 *             untouched slots keep the caller's NULL, which is exactly the
 *             "argument absent" the resolvers already take.
 * @return false on any refusal (reported here). */
bool
bracket_split_device(tc_t *tc, const velo_ast_node_t *const *args, size_t nargs,
                     const char *what,
                     const velo_ast_node_t *pos[TC_BRACKET_MAX_POS],
                     size_t *npos, uint8_t *device)
{
    *npos = 0;
    *device = (uint8_t)VELO_LANG_DEVICE_HOST;
    bool seen = false;
    for (size_t i = 0; i < nargs; i++) {
        const velo_ast_node_t *a = args[i];
        if (a == NULL) {
            continue;
        }
        if (a->kind != VELO_AST_KWARG) {
            /* A positional AFTER the keyword. Refused rather than accepted in
             * either order, so the one bracket keyword the language has reads
             * the way every other keyword argument in it does — last. */
            if (seen) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                        "%s's `device=` comes last, after the storage "
                        "format and the shape",
                        tc_a(what));
                return false;
            }
            if (*npos < TC_BRACKET_MAX_POS) {
                pos[*npos] = a;
            }
            (*npos)++;
            continue;
        }
        if (a->text_len != 6 || a->text == NULL ||
            memcmp(a->text, "device", 6) != 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                    "'%.*s' is not %s bracket keyword; the only one is "
                    "`device=host`",
                    (int)a->text_len, a->text != NULL ? a->text : "",
                    tc_a(what));
            return false;
        }
        if (seen) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, a,
                    "%s takes one `device=`, given twice", tc_a(what));
            return false;
        }
        seen = true;
        if (!device_from_bracket_kwarg(tc, a, device)) {
            return false;
        }
    }
    return true;
}

/* Resolve ONE surface extent of an `Array[…]` / `Tensor[…]` shape:
 * a compile-time constant, or a SYMBOLIC dimension variable.
 *
 * THE ONE PLACE A DIMENSION VARIABLE IS MINTED, shared by both spellings so
 * that `Tensor[F32, [M, K]]` and its rank-1 `Array[F32, N]` cannot disagree
 * about what a name in a shape position means — unification is kind-wide
 * because the kind is one kind.
 *
 * THE THREE ANSWERS, in the order they are asked:
 *
 * 1. A bare name that is a const-generic VALUE parameter of @c dimvar_scope
 *    becomes the extent VELO_LT_DIM_VAR(its position). Asked FIRST: inside the
 *    task that declares it the name is RESERVED (check_value_tparam_name_free),
 *    so nothing else can be meant, and a global `const` of the same name must
 *    not win. In a CLONE the question never arises — subst_tparams has already
 *    rewritten the IDENT into the literal this instantiation binds.
 * 2. Otherwise the ONE constant evaluator (try_fold_int, through T1's wrapper),
 *    unchanged: `Tensor[F32, [2 + 2]]` and `Tensor[F32, [4]]` stay one type.
 * 3. Otherwise a REFUSAL — and the message discriminates, because "must be a
 *    constant" is the least useful true thing that can be said to somebody who
 *    wrote a dimension variable in a position that does not admit one. The four
 *    it tells apart are a value parameter OUT of the signature, a TYPE
 *    parameter used as a dimension, an unbound name, and a genuinely
 *    non-constant expression.
 *
 * PROVENANCE DECIDES, NEVER THE VALUE, and @p symbolic is what carries it. A
 * folded constant and a minted dimension variable come back through the same
 * `int64_t`, and the reserved range is REACHABLE from a program: `Array[F32,
 * -2]` folds to exactly the encoding of dimension variable 0. Asking
 * `VELO_LT_DIM_IS_VAR(n)` about the RESULT therefore cannot tell them apart —
 * it read a user's negative length as a dimension, skipped the range check that
 * would have refused it, and handed a "symbolic" extent to a backend, where
 * both belts aborted (review, MEASURED against master, which reports "an
 * Array's length must be between 1 and 268435456, got -2"). The out-param is
 * the fix that cannot drift: only the mint branch sets it.
 *
 * @param what     "Array" / "Tensor", for the messages.
 * @param out      the extent (a length, or a VELO_LT_DIM_VAR encoding).
 * @param dimvars  set to the `[…]` list when the answer is symbolic, and left
 *                 ALONE otherwise, so a caller can OR the axes together.
 * @param symbolic out: true only when this extent is a dimension VARIABLE.
 * @return false having reported. */
static bool
shape_extent(tc_t *tc, const velo_ast_node_t *e, const char *what, int64_t *out,
             const velo_ast_node_t **dimvars, bool *symbolic)
{
    const char *s = NULL;
    uint32_t n = 0;
    *symbolic = false;
    /* `_` — A DYNAMIC AXIS: an extent the type declines to fix,
     * supplied at the constructor and carried in the descriptor. Asked FIRST,
     * ahead of the dimension-variable lookup, so that a const-generic value
     * parameter a program somehow named `_` could not capture the spelling —
     * and because `_` names no value in any scope, so every later arm would
     * report it as an unbound name rather than as the wildcard it is.
     *
     * THE SENTINEL IS THE RANK-1 ONE, REUSED AT EVERY RANK: T4 reserved
     * VELO_LT_ARRAY_DYNAMIC for exactly this and wrote every reader as
     * `dims[i] < 0` so the day a higher-rank axis could be dynamic would need
     * no sweep. This is that day, and the reservation held — see
     * docs/tensor-design.md's *Dynamic shapes*. */
    if (bare_name_node(e, &s, &n) && n == 1 && s[0] == '_') {
        *out = VELO_LT_ARRAY_DYNAMIC;
        return true;
    }
    if (bare_name_node(e, &s, &n) && tc->dimvar_scope != NULL) {
        for (size_t i = 0; i < tc->dimvar_scope->items.count; i++) {
            const velo_ast_node_t *p = tc->dimvar_scope->items.items[i];
            if (p->text_len != n || memcmp(p->text, s, n) != 0) {
                continue;
            }
            if (!tparam_is_value(p)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
                        "'%.*s' is a TYPE parameter, so it cannot be a "
                        "dimension; a dimension variable is a const-generic "
                        "VALUE parameter — declare it '%.*s: int'",
                        (int)n, s, (int)n, s);
                return false;
            }
            *out = VELO_LT_DIM_VAR(i);
            *dimvars = tc->dimvar_scope;
            *symbolic = true;
            return true;
        }
    }
    if (fold_generic_value_arg(tc, e, out)) {
        return true;
    }
    if (tc->failed) {
        return false;
    }
    /* NO ARM FOR "a value parameter, but out of the signature", deliberately:
     * it would be dead code. In a CLONE every occurrence of the name has
     * already become a literal (subst_tparams), and the generic declaration's
     * own body is walked only by the quiet return-inference pre-pass, where
     * tc_fail is a no-op. A message nothing can print is worse than none — it
     * reads as a rule the compiler enforces. */
    const velo_ast_node_t *tp =
        s != NULL ? tparam_lookup(tc->tparam_scope, s, n) : NULL;
    if (tp != NULL && !tparam_is_value(tp)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
                "'%.*s' is a TYPE parameter, so it cannot be a dimension; a "
                "dimension variable is a const-generic VALUE parameter — "
                "declare it '%.*s: int'",
                (int)n, s, (int)n, s);
        return false;
    }
    if (s != NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
                "'%.*s' is not a constant, so it cannot be %s extent; a "
                "dimension variable must be a const-generic value parameter of "
                "the enclosing task ('task f[%.*s: int](…)')",
                (int)n, s, tc_a(what), (int)n, s);
        return false;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
            "%s's extents must be constant int expressions or dimension "
            "variables of the enclosing task's '[…]' list",
            tc_a(what));
    return false;
}

/* Resolve one `Tensor[d, [dims…]]` bracket into its type.
 *
 * The SHAPE arm of the same two-spelling machinery array_from_bracket serves:
 * an ANNOTATION and the CONSTRUCTOR reach here as different node shapes, and
 * the rules must not be written twice. The shape argument is a LIST node in
 * both — the type-bracket grammar already routes a bracket argument that cannot
 * BEGIN a type through parse_expr (T1's decision), so `[2, 3]` in a type
 * position needed no parser change at all.
 *
 * THE RANK IS ALWAYS A COMPILE-TIME FACT; AN EXTENT IS ONE OF THREE THINGS.
 * A folded CONSTANT; a SYMBOLIC dimension variable naming a const-generic value
 * parameter of the enclosing task's signature (T4b); or
 * `_`, a RUN-TIME extent the descriptor carries and the constructor supplies.
 * shape_extent decides which, and refuses everything else with a message that
 * says what the offending spelling actually is.
 *
 * THE RANK DOES NOT JOIN THAT LIST, and the reason is typeability rather than
 * effort: a rankless tensor makes `t[i]` mean either an element or a row view
 * depending on a fact no static type carries, and the only way to carry it is
 * a run-time tag — the boxing this language does not have. See
 * docs/tensor-design.md's *Dynamic shapes above rank 1*.
 *
 * @param at    where to report.
 * @param dt    the storage-format argument, or NULL if the bracket was empty.
 * @param shape the shape argument, or NULL if the bracket had only a format.
 * @param ok    set false on any refusal (every message is raised here). */
type_t
tensor_from_bracket(tc_t *tc, const velo_ast_node_t *at,
                    const velo_ast_node_t *dt, const velo_ast_node_t *shape,
                    uint8_t device, bool *ok)
{
    int64_t dims[VELO_TENSOR_MAX_RANK];
    velo_dtype_t d = VELO_DTYPE_F64;
    *ok = false;
    if (dt == NULL) {
        char names[128];
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "a Tensor needs a storage format and a shape: "
                "`Tensor[F32, [2, 3]]`; the formats are %s",
                dtype_name_list(names, sizeof names));
        return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
    }
    if (!dtype_from_bracket_arg(tc, dt, "Tensor", &d)) {
        return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
    }
    /* THE SHORTHAND: a bare `Tensor[F32]` IS `Tensor[F32, [_, _]]`
     * — the rank-2 all-dynamic matrix, which is what a dataset, a weight
     * block and a label column all are.
     *
     * WHY RANK 2 AND NOT "ANY RANK": a tensor's RANK is what decides how many
     * indices `t[…]` takes and what `t[i]` would even mean, so a rank-free
     * spelling is not a shape the checker declined to fix — it is a type the
     * checker cannot check, and the only way to carry one is a run-time tag,
     * which is the boxing this language does not have. Rank stays static at
     * every spelling. `Array[F32]` already owns rank 1, so rank 2 is the one
     * rank left with no abbreviation, and rank >= 3 spells its axes out
     * (`Tensor[F32, [_, _, _]]`). See docs/tensor-design.md DEC-T-DYN-2 for
     * the alternative that was weighed (refuse the bare spelling outright) and
     * why the mitigation — tn() always printing the rank — is what makes the
     * default safe. */
    if (shape == NULL) {
        int64_t dyn2[2] = {VELO_LT_ARRAY_DYNAMIC, VELO_LT_ARRAY_DYNAMIC};
        *ok = true;
        type_t bare = tensor_of(d, dyn2, 2);
        bare.device = device;
        return bare;
    }
    if (shape->kind != VELO_AST_LIST) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, shape,
                "a Tensor's shape is a bracketed list of extents, each a "
                "constant or `_` (a run-time extent): `Tensor[%s, [2, 3]]`, "
                "`Tensor[%s, [_, _]]`",
                velo_dtype_name(d) != NULL ? velo_dtype_name(d) : "F32",
                velo_dtype_name(d) != NULL ? velo_dtype_name(d) : "F32");
        return array_of(d, VELO_LT_ARRAY_DYNAMIC);
    }
    if (shape->items.count == 0 || shape->items.count > VELO_TENSOR_MAX_RANK) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, shape,
                "a Tensor's rank must be between 1 and %d, got %zu",
                VELO_TENSOR_MAX_RANK, shape->items.count);
        return array_of(d, VELO_LT_ARRAY_DYNAMIC);
    }
    const velo_ast_node_t *dimvars = NULL;
    for (size_t i = 0; i < shape->items.count; i++) {
        int64_t n = 0;
        bool symbolic = false;
        /* The ONE constant evaluator (through shape_extent, which also mints a
         * T4b dimension variable) — so `Tensor[F32, [2 + 2]]` and
         * `Tensor[F32, [4]]` are the same type and there is no second folder
         * for shapes. */
        if (!shape_extent(tc, shape->items.items[i], "Tensor", &n, &dimvars,
                          &symbolic)) {
            return array_of(d, VELO_LT_ARRAY_DYNAMIC);
        }
        /* A SYMBOLIC extent skips the range check, because there is no value
         * to range-check yet: the call site's argument shape supplies it, and
         * the clone's own signature range-checks the substituted literal. The
         * test is PROVENANCE — a constant that folded into the reserved range
         * (`[-2, 2]`) is a bad length, not a dimension. */
        if (!symbolic && n != VELO_LT_ARRAY_DYNAMIC &&
            (n <= 0 || n > VELO_ARRAY_MAX_LEN)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, shape->items.items[i],
                    "a Tensor's extent must be between 1 and %lld, got %lld",
                    (long long)VELO_ARRAY_MAX_LEN, (long long)n);
            return array_of(d, VELO_LT_ARRAY_DYNAMIC);
        }
        dims[i] = n;
    }
    /* The TOTAL is bounded too, by the same constant a rank-1 length is: a
     * shape whose extents are each legal can still name a block no allocator
     * will produce, and velo_tensor_elems is the one place that arithmetic
     * lives (it is also what the two runtimes call). A SYMBOLIC shape has no
     * total yet; the per-instantiation shape is bounded when the values land.
     */
    type_t shaped = tensor_of(d, dims, (uint8_t)shape->items.count);
    if (dimvars == NULL && tensor_dynamic_axes(&shaped) == 0 &&
        velo_tensor_elems(dims, (uint8_t)shape->items.count) < 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, shape,
                "a Tensor's total element count must not exceed %lld",
                (long long)VELO_ARRAY_MAX_LEN);
        return array_of(d, VELO_LT_ARRAY_DYNAMIC);
    }
    *ok = true;
    type_t t = shaped;
    t.dimvars = dimvars;
    /* THE ONLY WRITE of the device slot on this spelling (with its Array twin
     * below). @p device is already validated — `host`, or the bracket
     * reported and never got here — so this stores HOST today and is the line
     * a real device would flow through. */
    t.device = device;
    return t;
}

/* Resolve one `Array[…]` bracket into its type.
 *
 * ONE resolver for BOTH spellings of the bracket, because the two reach the
 * checker as different node shapes and the rules must not be written twice: an
 * ANNOTATION (`a: Array[F32, 8]`) arrives as TYPE nodes under
 * ty_from_annotation, while the CONSTRUCTOR (`Array[F32, 8]()`) arrives as the
 * INDEX shell of a call, whose bracket contents are EXPRESSIONS. Both carry the
 * format's spelling in `text`/`text_len` and the optional length as a foldable
 * node, which is all this needs.
 *
 * @param at   where to report.
 * @param dt   the storage-format argument, or NULL if the bracket was empty.
 * @param len  the length argument, or NULL for the dynamic `Array[T]` form.
 * @param ok   set false on any refusal (the caller has already reported
 *             nothing; every message is raised here).
 *
 * THE DTYPE NAMES ARE CONTEXTUAL, and this is the only place they are read
 * (naming.md R12 / DEC-49-R12): `F32` is a spelling recognised INSIDE this
 * bracket, never a keyword and never a reserved name, so a user struct called
 * `F32` keeps compiling. Nothing about that is enforced elsewhere — it holds
 * because no other site ever calls velo_lang_dtype_from_name. */
type_t
array_from_bracket(tc_t *tc, const velo_ast_node_t *at,
                   const velo_ast_node_t *dt, const velo_ast_node_t *len,
                   uint8_t device, bool *ok)
{
    char names[128];
    *ok = false;
    if (dt == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "an Array needs a storage format: `Array[F32](n)` (dynamic "
                "length) or `Array[F32, 8]()` (fixed); the formats are %s",
                dtype_name_list(names, sizeof names));
        return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
    }
    velo_dtype_t d = VELO_DTYPE_F64;
    if (!dtype_from_bracket_arg(tc, dt, "Array", &d)) {
        return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
    }
    int64_t n = VELO_LT_ARRAY_DYNAMIC;
    const velo_ast_node_t *dimvars = NULL;
    bool symbolic = false;
    if (len != NULL) {
        /* A SHAPE LIST is the `Tensor[…]` spelling, and `Array` does not take
         * one: two spellings for one shape would be exactly the second surface
         * the unification exists to avoid. Named here because the mistake is a
         * natural one once both spellings exist. */
        if (len->kind == VELO_AST_LIST) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, len,
                    "an Array takes a LENGTH, not a shape list; write "
                    "`Tensor[%s, [...]]` for rank > 1 (an Array is its rank-1 "
                    "spelling)",
                    velo_dtype_name(d) != NULL ? velo_dtype_name(d) : "F32");
            return array_of(d, VELO_LT_ARRAY_DYNAMIC);
        }
        /* The ONE constant evaluator (through shape_extent, which also mints a
         * T4b dimension variable — `Array[F32, N]` is the rank-1 spelling of a
         * symbolic shape and unification is kind-wide), so `Array[F32, 4 + 4]`
         * and `Array[F32, 8]` are the same type and there is no second folder
         * for lengths. */
        if (!shape_extent(tc, len, "Array", &n, &dimvars, &symbolic)) {
            return array_of(d, VELO_LT_ARRAY_DYNAMIC);
        }
        /* A STATIC zero is refused with the rest: that type's only value is
         * empty, so every element use is an out-of-range fault the compiler
         * could have named here (a RUN-TIME length of 0 is a legal value). A
         * SYMBOLIC extent has no value to check yet; a constant that folded
         * into the RESERVED range is still a length, and a bad one — the test
         * is provenance, not the number. */
        if (!symbolic && (n <= 0 || n > VELO_ARRAY_MAX_LEN)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, len,
                    "an Array's length must be between 1 and %lld, got %lld",
                    (long long)VELO_ARRAY_MAX_LEN, (long long)n);
            return array_of(d, VELO_LT_ARRAY_DYNAMIC);
        }
    }
    *ok = true;
    type_t t = array_of(d, n);
    t.dimvars = dimvars;
    t.device = device; /* see tensor_from_bracket's twin */
    return t;
}

/* Refuses (true) a Set element / Dict key annotation @p ann written
 * `P | None` over a struct (@p t, already admitted as a key): the slot is
 * `P` itself (DEC-OPT-3), and a None struct has no `__hash__`. */
static bool
optional_struct_key_refused(tc_t *tc, const velo_ast_node_t *ann, type_t t,
                            const velo_ast_node_t *at, const char *what)
{
    if (ann == NULL || ann->kind != VELO_AST_OPTIONAL_TYPE ||
        t.kind != TY_STRUCT) {
        return false;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
            "%s cannot be '%s | None': a None struct has no __hash__; "
            "use '%s' and insert only a present value",
            tc_a(what), tn(t), tn(t));
    return true;
}

/* Map a VELO_AST_TYPE annotation to a type. Sets tc->failed on an unknown name
 * (e.g. `str`, not yet a value type). A NULL annotation is "any". */
/* Builtin type names for a bare (non-dotted) annotation (split out of
 * ty_from_annotation_impl, whose own ~240-line arm here was the dominant
 * contributor to a frame well over budget). Sets *handled when @p s/@p n name a
 * builtin; the caller falls through to nominal
 * (struct/enum/protocol/sum/refine) resolution otherwise. */
static type_t
ty_from_annotation_builtin(tc_t *tc, const velo_ast_node_t *type_node,
                           const char *s, uint32_t n, int qmod, bool *handled)
{
    *handled = false;
    if (qmod < 0) {
        if (n == 3 && memcmp(s, "int", 3) == 0) {
            *handled = true;
            return scalar(TY_INT);
        }
        if (n == 5 && memcmp(s, "float", 5) == 0) {
            *handled = true;
            return scalar(TY_FLOAT);
        }
        if (n == 4 && memcmp(s, "bool", 4) == 0) {
            *handled = true;
            return scalar(TY_BOOL);
        }
        if (n == 4 && memcmp(s, "char", 4) == 0) {
            *handled = true;
            return scalar(TY_CHAR);
        }
        if (n == 5 && memcmp(s, "bytes", 5) == 0) {
            *handled = true;
            return scalar(TY_BYTES);
        }
        if (n == 4 && memcmp(s, "None", 4) == 0) {
            *handled = true;
            return scalar(TY_NONE);
        }
        if (n == 5 && memcmp(s, "range", 5) == 0) {
            *handled = true;
            return scalar(TY_RANGE);
        }
        if (n == 4 && memcmp(s, "File", 4) == 0) {
            *handled = true;
            return scalar(TY_FILE);
        }
        if (n == 6 && memcmp(s, "Socket", 6) == 0) {
            *handled = true;
            return scalar(TY_SOCKET);
        }
        if (n == 4 && memcmp(s, "Func", 4) == 0) {
            /* RESERVED-ONLY (the `any` precedent,
             * docs/lang/naming.md). The opaque function type carried no
             * signature, so a call through it yielded `any`, which the
             * static checker refuses: the name was unusable, and it was the
             * one way a call's result escaped the signature (a `Func`
             * holding an `(int) -> int`, read into a float slot, printed
             * garbage on the VM). Name the signature instead. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "`Func` is reserved, not a type: name the function's "
                    "signature, e.g. `(int) -> int`");
            *handled = true;
            return scalar(TY_ANY);
        }
        if (n == 3 && memcmp(s, "str", 3) == 0) {
            *handled = true;
            return scalar(TY_STRING);
        }
        if (n == 4 && memcmp(s, "list", 4) == 0) {
            /* The naming freeze (docs/lang/naming.md R2): containers are
             * CapWords-only in TYPE positions; the lowercase twins were
             * dual-accepted spellings and are tombstoned with a hint. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "`List[...]` was renamed — containers are CapWords: "
                    "`List[...]` (the naming freeze, docs/lang/naming.md R2)");
            *handled = true;
            return list_of(NULL);
        }
        if (n == 4 && memcmp(s, "List", 4) == 0) {
            /* `List[T]` records the element type (recursive); a bare `List`
             * is element-untyped. More than one type argument is an error. */
            if (type_node->items.count > 1) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "a list takes a single element type");
                *handled = true;
                return list_of(NULL);
            }
            if (type_node->items.count == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "a bare `List` is untyped; annotate the element type "
                        "(e.g. `List[int]`)");
                *handled = true;
                return list_of(NULL);
            }
            type_t et = ty_from_annotation(tc, type_node->items.items[0]);
            *handled = true;
            return list_of(elem_ptr(tc, et));
        }
        if (n == 5 && memcmp(s, "tuple", 5) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "`Tuple[...]` was renamed — containers are CapWords: "
                    "`Tuple[...]` (the naming freeze, docs/lang/naming.md "
                    "R2)");
            *handled = true;
            return tuple_of(NULL);
        }
        if (n == 5 && memcmp(s, "Tuple", 5) == 0) {
            /* `Tuple[T1, ..., Tn]` — a fixed-arity product type: one type per
             * position, heterogeneity welcome, and the ARITY is part of the
             * type (`Tuple[int]` is the 1-tuple of int, not "any number of
             * ints"). A bare `Tuple` is untyped. */
            if (type_node->items.count == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "a bare `Tuple` is untyped; annotate one type per "
                        "position (e.g. `Tuple[int, str]`)");
                *handled = true;
                return tuple_of(NULL);
            }
            if (type_node->items.count > TC_MAX_TUPLE_ARITY) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "a tuple is limited to %d elements",
                        TC_MAX_TUPLE_ARITY);
                *handled = true;
                return tuple_of(NULL);
            }
            const type_t *pos[TC_MAX_PARAMS];
            for (size_t i = 0; i < type_node->items.count; i++) {
                type_t pt = ty_from_annotation(tc, type_node->items.items[i]);
                if (array_fence(tc, pt, type_node, "a tuple position")) {
                    *handled = true;
                    return tuple_of(NULL);
                }
                pos[i] = elem_ptr(tc, pt);
            }
            *handled = true;
            return tuple_of_n(tc, pos, (uint32_t)type_node->items.count);
        }
        if (tc_shared_tombstone(tc, type_node, s, n)) {
            *handled = true;
            return scalar(TY_ANY);
        }
        if (n == 4 && memcmp(s, "dict", 4) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "`Dict[...]` was renamed — containers are CapWords: "
                    "`Dict[...]` (the naming freeze, docs/lang/naming.md R2)");
            *handled = true;
            return dict_of(NULL, NULL);
        }
        if (n == 4 && memcmp(s, "Dict", 4) == 0) {
            /* `Dict[K, V]` records the key + value types; a bare `Dict` is
             * untyped. Anything other than 0 or 2 type arguments is an error.
             */
            if (type_node->items.count != 0 && type_node->items.count != 2) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "a dict takes a key and a value type (Dict[K, V])");
                *handled = true;
                return dict_of(NULL, NULL);
            }
            if (type_node->items.count == 0) {
                tc_fail(
                    tc, VELO_ERROR_LANG_TYPE, type_node,
                    "a bare `Dict` is untyped; annotate the key/value types "
                    "(e.g. `Dict[str, int]`)");
                *handled = true;
                return dict_of(NULL, NULL);
            }
            const type_t *key = NULL;
            const type_t *val = NULL;
            if (type_node->items.count == 2) {
                type_t kt = ty_from_annotation(tc, type_node->items.items[0]);
                type_t vt = ty_from_annotation(tc, type_node->items.items[1]);
                if (array_fence(tc, kt, type_node, "a dict key")) {
                    *handled = true;
                    return dict_of(NULL, NULL);
                }
                val = elem_ptr(tc, vt);
                if (!hashable_key_ok(tc, kt, type_node, "dict key") ||
                    optional_struct_key_refused(tc, type_node->items.items[0],
                                                kt, type_node, "dict key")) {
                    *handled = true;
                    return dict_of(NULL, val);
                }
                key = elem_ptr(tc, kt);
            }
            *handled = true;
            return dict_of(key, val);
        }
        if (n == 3 && memcmp(s, "set", 3) == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "`Set[...]` was renamed — containers are CapWords: "
                    "`Set[...]` (the naming freeze, docs/lang/naming.md R2)");
            *handled = true;
            return set_of(NULL);
        }
        if (n == 3 && memcmp(s, "Set", 3) == 0) {
            /* `Set[T]` records the element type (set_element_ok); a bare `Set`
             * is element-untyped. More than one type argument is an error. */
            if (type_node->items.count > 1) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "a set takes a single element type");
                *handled = true;
                return set_of(NULL);
            }
            if (type_node->items.count == 0) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "a bare `Set` is untyped; annotate the element type "
                        "(e.g. `Set[int]`)");
                *handled = true;
                return set_of(NULL);
            }
            const type_t *elem = NULL;
            if (type_node->items.count == 1) {
                type_t et = ty_from_annotation(tc, type_node->items.items[0]);
                if (!set_element_ok(tc, et, type_node) ||
                    optional_struct_key_refused(tc, type_node->items.items[0],
                                                et, type_node, "set element")) {
                    *handled = true;
                    return set_of(NULL);
                }
                elem = elem_ptr(tc, et);
            }
            *handled = true;
            return set_of(elem);
        }
        if (n == 5 && memcmp(s, "Array", 5) == 0) {
            /* `Array[F32]` (dynamic length) / `Array[F32, 8]` (fixed) — gitea
             * The bracket's rules are array_from_bracket's, shared
             * verbatim with the `Array[F32](n)` constructor so the two cannot
             * disagree about what a format or a length is. */
            const velo_ast_node_t *pos[TC_BRACKET_MAX_POS] = {NULL, NULL};
            size_t npos = 0;
            uint8_t dev = 0;
            if (!bracket_split_device(
                    tc, (const velo_ast_node_t *const *)type_node->items.items,
                    type_node->items.count, "Array", pos, &npos, &dev)) {
                *handled = true;
                return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
            }
            if (npos > TC_BRACKET_MAX_POS) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "an Array takes a storage format and an optional "
                        "length (Array[F32] or Array[F32, 8])");
                *handled = true;
                return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
            }
            bool aok = false;
            *handled = true;
            return array_from_bracket(tc, type_node, pos[0], pos[1], dev, &aok);
        }
        if (n == 6 && memcmp(s, "Tensor", 6) == 0) {
            /* `Tensor[F32, [2, 3]]`. Rules shared verbatim with
             * the `Tensor[F32, [2, 3]]()` constructor, exactly as the Array
             * arm above shares array_from_bracket. */
            const velo_ast_node_t *pos[TC_BRACKET_MAX_POS] = {NULL, NULL};
            size_t npos = 0;
            uint8_t dev = 0;
            if (!bracket_split_device(
                    tc, (const velo_ast_node_t *const *)type_node->items.items,
                    type_node->items.count, "Tensor", pos, &npos, &dev)) {
                *handled = true;
                return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
            }
            if (npos > TC_BRACKET_MAX_POS) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "a Tensor takes a storage format and a shape list "
                        "(Tensor[F32, [2, 3]])");
                *handled = true;
                return array_of(VELO_DTYPE_F64, VELO_LT_ARRAY_DYNAMIC);
            }
            bool tok = false;
            *handled = true;
            return tensor_from_bracket(tc, type_node, pos[0], pos[1], dev,
                                       &tok);
        }
        if (n == 3 && memcmp(s, "Out", 3) == 0) {
            /* `Out[T]` is recognised ONLY on the extern-signature path, which
             * consumes it before ever reaching here (see the sig builder). So
             * arriving here means it was written somewhere it has no meaning —
             * say that, rather than letting it fall through to the generic
             * `unknown type 'Out'`, which reads as a typo. */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "'Out[T]' is only valid as an '@extern' parameter type: it "
                    "marks a parameter the C callee WRITES THROUGH, and its "
                    "value comes back in the call's result");
            *handled = true;
            return scalar(TY_ANY);
        }
        if (n == 4 && memcmp(s, "Emit", 4) == 0) {
            /* Like `Out`, recognised ONLY on the extern-signature path,
             * which consumes it first — reaching here means the wrong
             * position (a return, a plain task, a local). */
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "'Emit[T]' is only valid as an '@extern' parameter type: "
                    "it declares a C callback slot that forwards events to a "
                    "velo channel (docs/gi-binder.md)");
            *handled = true;
            return scalar(TY_ANY);
        }
        if (n == 4 && memcmp(s, "Chan", 4) == 0) {
            /* `Chan[T]` carries a T that can cross a task boundary: a scalar by
             * value, a by-reference value through a transferable region.
             * `Chan[Req, Resp]` is a REQUEST channel: every
             * call is `ask`ed and answered with one `reply` — BOTH types cross
             * (the request at the ask, the reply at the fulfil), so both go
             * through the same element admission. */
            if (type_node->items.count != 1 && type_node->items.count != 2) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "a channel takes an element type (Chan[T]) or a "
                        "request and a reply type (Chan[Req, Resp])");
                *handled = true;
                return chan_of(NULL);
            }
            type_t et = ty_from_annotation(tc, type_node->items.items[0]);
            /* A type variable is checked once bound: a generic task's or a
             * cloned struct's `Chan[T]` when its clone re-resolves the
             * annotation, a field's channel again at every send, recv and
             * `for`. */
            if (et.kind != TY_VAR &&
                !chan_elem_boundary_ok(tc, et, type_node)) {
                *handled = true;
                return chan_of(NULL);
            }
            if (type_node->items.count == 2) {
                type_t rt = ty_from_annotation(tc, type_node->items.items[1]);
                if (rt.kind != TY_VAR &&
                    !chan_elem_boundary_ok(tc, rt, type_node)) {
                    *handled = true;
                    return chan_of(NULL);
                }
                /* The call cell and the reply count no channel's
                 * references, so a channel there, or inside either, could
                 * outlive the task that minted it. */
                type_t hit;
                if (tc_type_chan_member(tc, et, NULL, &hit) ||
                    tc_type_chan_member(tc, rt, NULL, &hit)) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                            "a request channel's request or reply cannot be "
                            "or hold a channel (send a channel on a "
                            "Chan[Chan[T]])");
                    *handled = true;
                    return chan_of(NULL);
                }
                *handled = true;
                return chan_req_of(elem_ptr(tc, et), elem_ptr(tc, rt));
            }
            *handled = true;
            return chan_of(elem_ptr(tc, et));
        }
    } /* end `qmod < 0` builtin-name guard */
    return scalar(TY_ANY);
}

/* T ! E1 | E2 -- a fallible return annotation (split out
 * of ty_from_annotation_impl, whose own frame was still over budget
 * after the builtin-name arm moved out). Always returns. */
static type_t
ty_from_annotation_errunion(tc_t *tc, const velo_ast_node_t *type_node,
                            bool *handled)
{
    *handled = false;
    if (type_node->kind == VELO_AST_ERRUNION_TYPE) {
        type_t ok = ty_from_annotation(tc, type_node->a);
        if (tc->failed) {
            *handled = true;
            return scalar(TY_ANY);
        }
        if (ok.kind == TY_ERRUNION) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "an error union cannot nest ('(T ! E1) ! E2')");
            *handled = true;
            return scalar(TY_ANY);
        }
        enum { EU_MAX_ERRS = 8 };
        const velo_ast_node_t *edecls[EU_MAX_ERRS];
        size_t ne = type_node->items.count;
        if (ne == 0 || ne > EU_MAX_ERRS) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "an error union takes 1 to %d error types, got %zu",
                    EU_MAX_ERRS, ne);
            *handled = true;
            return scalar(TY_ANY);
        }
        for (size_t i = 0; i < ne; i++) {
            const velo_ast_node_t *en = type_node->items.items[i];
            if (en->kind == VELO_AST_OPTIONAL_TYPE) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, en,
                        "an error set cannot name None; an optional ok "
                        "value is spelled `-> T | None ! E`");
                *handled = true;
                return scalar(TY_ANY);
            }
            /* The AMBIENT builtin errors (`! IoError` / `! ValueError` /
             * `! RefineError`) may be written in a signature BEFORE anything
             * has synthesized the decl (signatures resolve first) —
             * synthesize here on name match, idempotently. A user's own decl
             * of one of these names is rejected inside.
             *
             * ONE TABLE, not an arm per name: the first two were a copied
             * pair, and the third would have been a copy of a copy — each
             * carrying its own length literal and its own field name, which
             * is exactly the shape that drifts. g_ambient_errors is the one
             * place the ambient set is spelled. */
            for (size_t a = 0;
                 a < sizeof(g_ambient_errors) / sizeof(g_ambient_errors[0]);
                 a++) {
                const char *an = g_ambient_errors[a].name;
                size_t alen = strlen(an);
                if (en->kind != VELO_AST_TYPE || en->a != NULL ||
                    en->text_len != alen || memcmp(en->text, an, alen) != 0) {
                    continue;
                }
                (void)ambient_error_decl(tc, en, an, g_ambient_errors[a].f0);
                if (tc->failed) {
                    *handled = true;
                    return scalar(TY_ANY);
                }
            }
            type_t et = ty_from_annotation(tc, type_node->items.items[i]);
            if (tc->failed) {
                *handled = true;
                return scalar(TY_ANY);
            }
            if (et.kind != TY_STRUCT || et.sdecl == NULL ||
                et.sdecl->op != VELO_TOK_KW_ERROR) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node->items.items[i],
                        "the error half of '!' names 'error struct' types; "
                        "%s is not one",
                        tn(et));
                *handled = true;
                return scalar(TY_ANY);
            }
            /* The union names the error by its decl alone, so an instance's
             * arguments would leave the type here and its fields read as T. */
            if (velo_ast_decl_is_generic(et.sdecl)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node->items.items[i],
                        "the error half of '!' cannot name the generic error "
                        "struct '%.*s': a fallible result keeps no type "
                        "argument",
                        (int)et.sdecl->text_len, et.sdecl->text);
                *handled = true;
                return scalar(TY_ANY);
            }
            for (size_t j = 0; j < i; j++) {
                if (edecls[j] == et.sdecl) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node->items.items[i],
                            "duplicate error type '%.*s' in the union",
                            (int)et.sdecl->text_len, et.sdecl->text);
                    *handled = true;
                    return scalar(TY_ANY);
                }
            }
            edecls[i] = et.sdecl;
        }
        /* The ok half must not hold one of the errors (the error struct, a
         * sum naming it, a protocol it satisfies): a stored or returned
         * value could not say which half it is. */
        for (size_t i = 0; i < ne; i++) {
            if (errunion_ok_holds_error(ok, edecls[i])) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "the ok half %s can hold the error '%.*s', so a "
                        "result could not tell them apart",
                        tn(ok), (int)edecls[i]->text_len, edecls[i]->text);
                *handled = true;
                return scalar(TY_ANY);
            }
        }
        const velo_ast_node_t *err = edecls[0];
        if (ne > 1) {
            err = errunion_sum_decl(tc, type_node, edecls, ne);
            if (err == NULL) {
                *handled = true;
                return scalar(TY_ANY); /* tc->failed set (or OOM) */
            }
        }
        /* The OK HALF of `T ! E` travels exactly as a T does — it is the
         * value the union carries, and a fallible SPAWN resolves its future
         * with it. The spawn fence reads the callee's declared return type,
         * which for a fallible task is the UNION, so without this an
         * `Array[F32] ! IoError` result crossed a boundary the plain
         * `Array[F32]` one is refused at. */
        const type_t *okp = intern(tc, ok);
        if (okp == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, type_node, "out of memory");
            *handled = true;
            return scalar(TY_ANY);
        }
        *handled = true;
        return (type_t){.kind = TY_ERRUNION, .elem = okp, .sdecl = err};
    }
    return scalar(TY_ANY);
}

/* A resolved struct name (bare or generic instantiation),
 * split out of ty_from_annotation_impl for the same reason as
 * the builtin-name and error-union arms. Always returns. */
static type_t
ty_from_annotation_struct(tc_t *tc, const velo_ast_node_t *type_node,
                          const char *s, uint32_t n,
                          const velo_ast_node_t *sdecl, bool *handled)
{
    *handled = false;
    if (sdecl != NULL) {
        record_named_decl(tc, type_node, sdecl);
        /* A generic struct instantiation `Box[T0, T1]`: bind the type arguments
         * into elem (param 0) and key (param 1). At most 2 params are storable;
         * a bare `Box` (no args) leaves the params untyped. */
        size_t nparams = sdecl->c != NULL ? sdecl->c->items.count : 0;
        if (type_node->items.count == 0) {
            /* A bare name for a MONOMORPHIZED struct is an error: there is no
             * single declaration it could mean — each instantiation is its own
             * clone, and the generic original leaves the program. (A bare
             * methodless generic stays representable: its fields project per
             * instance, though a use that needs the argument still fails where
             * it is used.) */
            if (nparams > 0 && struct_is_monomorphized(sdecl)) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "generic struct '%.*s' defines methods, so a bare "
                        "'%.*s' names no single instantiation; write the type "
                        "arguments (e.g. '%.*s[int]')",
                        (int)n, s, (int)n, s, (int)n, s);
            }
            *handled = true;
            return struct_type(sdecl); /* non-generic, or untyped generic */
        }
        if (nparams == 0) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "'%.*s' is not generic (takes no type arguments)", (int)n,
                    s);
            *handled = true;
            return struct_type(sdecl);
        }
        if (type_node->items.count != nparams || nparams > 2) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "'%.*s' takes %zu type argument(s)%s", (int)n, s, nparams,
                    nparams > 2 ? " (at most 2 supported)" : "");
            *handled = true;
            return struct_type(sdecl);
        }
        type_t ty = struct_type(sdecl);
        /* A TYPE ARGUMENT is a struct-field position once removed: the
         * generic's own field annotation names `T`, which resolves to a type
         * VARIABLE, so check_struct_fields' array_fence sees TY_VAR and lets
         * it past — the concrete argument is only known HERE. Found by probe:
         * without this, `Box[Array[F32]]` crossed a spawn boundary and ran,
         * because the spawn fence reads the callee's parameter type (a
         * STRUCT) and never what the struct was instantiated at. */
        type_t a0 = ty_from_annotation(tc, type_node->items.items[0]);
        if (array_fence(tc, a0, type_node,
                        "a generic struct's type argument")) {
            *handled = true;
            return struct_type(sdecl);
        }
        ty.elem = elem_ptr(tc, a0);
        if (nparams == 2) {
            type_t a1 = ty_from_annotation(tc, type_node->items.items[1]);
            if (array_fence(tc, a1, type_node,
                            "a generic struct's type argument")) {
                *handled = true;
                return struct_type(sdecl);
            }
            ty.key = elem_ptr(tc, a1);
        }
        /* One of the two points where a monomorphized struct's instantiation
         * is FORMED (the other is its constructor): record it, and this
         * annotation node as the use to rewrite (`Box[int]` -> `Box__int`). */
        if (ty.elem != NULL && (nparams < 2 || ty.key != NULL)) {
            type_t tuple[2];
            int nt = 0;
            tuple[nt++] = *ty.elem;
            if (nparams == 2) {
                tuple[nt++] = *ty.key;
            }
            record_struct_binding(tc, type_node, sdecl, tuple, nt, false);
        }
        *handled = true;
        return ty;
    }
    return scalar(TY_ANY);
}

/* The nominal (protocol/enum/sum/refinement) resolution tail of
 * ty_from_annotation_impl, plus the final "unknown type" fallback
 * (split out for the same reason as the builtin-name,
 * error-union and struct arms -- this function was still over
 * budget with just those three moved out). Always returns. */
static type_t
ty_from_annotation_nominal(tc_t *tc, const velo_ast_node_t *type_node,
                           const char *s, uint32_t n, int qmod)
{
    const velo_ast_node_t *proto = qmod >= 0
                                       ? module_member_protocol(tc, qmod, s, n)
                                       : protocol_lookup(tc, s, n);
    if (proto != NULL) {
        record_named_decl(tc, type_node, proto);
        return protocol_type(proto);
    }
    const velo_ast_node_t *edecl =
        qmod >= 0 ? module_member_enum(tc, qmod, s, n) : enum_lookup(tc, s, n);
    if (edecl != NULL) {
        record_named_decl(tc, type_node, edecl);
        return enum_type(edecl);
    }
    const velo_ast_node_t *sum =
        qmod >= 0 ? module_member_sum(tc, qmod, s, n) : sum_lookup(tc, s, n);
    if (sum != NULL) {
        record_named_decl(tc, type_node, sum);
        return sum_type(sum);
    }
    const velo_ast_node_t *ref = qmod >= 0
                                     ? module_member_refine(tc, qmod, s, n)
                                     : refine_lookup(tc, s, n);
    if (ref != NULL) {
        record_named_decl(tc, type_node, ref);
        /* TERMINATION IS BY RE-ENTRY, not by inspecting the base's spelling.
         *
         * A name test only sees a base that IS a refinement; a base that
         * CONTAINS one recurses through its element and blows the C stack.
         * MEASURED on the first version of this: `type A = List[A] where True`
         * (and the Dict/Set/mutual-through-a-container variants) SEGFAULTED the
         * compiler. So the arm records the declaration it is inside and refuses
         * to enter it twice, which is total — it covers a container base, a
         * dotted base and a base reached through an import alike.
         *
         * REJECTION IS THE DECLARATION PASS'S JOB, not this arm's: refining a
         * refinement is caught there, where it fires whether or not anything
         * uses the name. This arm exists to TERMINATE, and reports only the
         * case the declaration pass cannot reach — a recursion that is not a
         * plain refinement-of-a-refinement. */
        for (int k = 0; k < tc->nrefine_active; k++) {
            if (tc->refine_active[k] == ref) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                        "'%.*s' is defined in terms of itself", (int)n, s);
                return scalar(TY_ANY);
            }
        }
        if (tc->nrefine_active >= VELO_TC_MAX_REFINE_DEPTH) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "refinement types nest too deeply here");
            return scalar(TY_ANY);
        }
        tc->refine_active[tc->nrefine_active++] = ref;
        /* The BASE is spelled in the module that DECLARED the refinement, not
         * the one resolving it: a main-module `type Good = P`
         * reached from a clone in another module read `P` there and failed
         * "unknown type". Same save/restore as tc_field_type. */
        const uint16_t saved_mod = tc->cur_mod;
        tc->cur_mod = ref->mod_id;
        type_t base = ty_from_annotation_impl(tc, ref->a);
        tc->cur_mod = saved_mod;
        tc->nrefine_active--;
        base.refine = ref;
        return base;
    }
    if (qmod >= 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                "module '%.*s' has no type '%.*s'", (int)type_node->a->text_len,
                type_node->a->text, (int)n, s);
        return scalar(TY_ANY);
    }
    if (n == 8 && memcmp(s, "Optional", 8) == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                "velo spells an optional `T | None`, not `Optional[T]`");
        return scalar(TY_ANY);
    }
    if (n == 8 && memcmp(s, "Nullable", 8) == 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                "velo spells an optional `T | None`, not `Nullable[T]`");
        return scalar(TY_ANY);
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node, "unknown type '%.*s'", (int)n,
            s);
    return scalar(TY_ANY);
}

/* (T0, ...) -> R -- a fully-typed TY_FUNC annotation (split out of
 * ty_from_annotation_impl). MEASURED: this arm alone, left inline, put the
 * caller at ~5.2 KiB even with its tc_sig_t pooled
 * -- GCC accounts a recursive functions own frame generously when a
 * loop inside it calls back into the same recursion (here, via
 * ty_from_annotation on each parameter); moving the loop to a
 * separate function contains that cost to the callee instead.
 * Always returns. */
static type_t
ty_from_annotation_func_type(tc_t *tc, const velo_ast_node_t *type_node,
                             bool *handled)
{
    *handled = false;
    if (type_node->kind == VELO_AST_FUNC_TYPE) {
        if (type_node->items.count > TC_MAX_PARAMS) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "a function type takes at most %d parameters",
                    TC_MAX_PARAMS);
            *handled = true;
            return scalar(TY_FUNC);
        }
        /* fs comes from tc's sig-scratch pool: tc_sig_t is over
         * 2.5 KiB, and this function is on the recursive annotation-
         * resolving path. Popped before the return below. */
        tc_sig_t *fs = tc_sig_push(tc);
        if (fs == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, type_node, "out of memory");
            *handled = true;
            return scalar(TY_ANY);
        }
        *fs = (tc_sig_t){0};
        fs->nparams = (int)type_node->items.count;
        for (int i = 0; i < fs->nparams; i++) {
            fs->params[i] = ty_from_annotation(tc, type_node->items.items[i]);
        }
        /* `(mut T) -> R`: the parser's per-position bits. A
         * FUNC_TYPE some other producer derived (a macro, the ast value
         * round trip) keeps the -1 "unset" aux: no `mut` positions. */
        fs->mut_params =
            type_node->aux < 0
                ? 0u
                : (uint32_t)type_node->aux &
                      ((fs->nparams >= 32 ? 0u : 1u << fs->nparams) - 1u);
        fs->ret = ty_from_annotation(tc, type_node->a);
        /* `(T) parks mutates -> R`: the written effect set (DEC-FX-1); an
         * unwritten one is pure (DEC-FX-2). */
        fs->effects = (uint8_t)(type_node->ival &
                                (VELO_LANG_FX_PARKS | VELO_LANG_FX_MUTATES));
        const struct sig_s *interned = intern_sig(tc, fs);
        tc_sig_pop(tc);
        *handled = true;
        return (type_t){.kind = TY_FUNC, .sig = interned};
    }
    return scalar(TY_ANY);
}

const velo_ast_node_t *
tc_ann_strip_optional(const velo_ast_node_t *ann)
{
    while (ann != NULL && ann->kind == VELO_AST_OPTIONAL_TYPE) {
        ann = ann->a;
    }
    return ann;
}

/* `T | None` (docs/optional-design.md). A struct, sum or protocol slot is
 * already nullable, so `P | None` IS `P` (DEC-OPT-3), and a nested optional
 * flattens through that same identity. A by-value scalar payload or a
 * pointer one (tc_opt_rides_null_niche) mints a TY_OPTIONAL; every other
 * payload is refused by name until its representation lowers on both
 * backends. */
static type_t
ty_from_annotation_optional(tc_t *tc, const velo_ast_node_t *type_node)
{
    type_t held = ty_from_annotation(tc, type_node->a);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    char why[256];
    if (tc_optional_payload_refused(held, why, sizeof why)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node, "%s", why);
        return scalar(TY_ANY);
    }
    switch (held.kind) {
    case TY_STRUCT:
    case TY_SUM:
    case TY_PROTOCOL:
    case TY_OPTIONAL: /* `(T | None) | None`, a generic's T bound to one */
        return held;
    default: {
        /* A by-value payload (DEC-OPT-4 (b)) or a pointer one (a)
         * (tc_opt_rides_null_niche); the projection tells them apart. */
        const type_t *elem = intern(tc, held);
        if (elem == NULL) {
            return scalar(TY_ANY);
        }
        return (type_t){.kind = TY_OPTIONAL, .elem = elem};
    }
    }
}

type_t
ty_from_annotation_impl(tc_t *tc, const velo_ast_node_t *type_node)
{
    if (type_node == NULL) {
        return scalar(TY_ANY);
    }
    /* A bracket KEYWORD argument that reached a TYPE position.
     * The parser admits `name = value` in any type bracket past
     * position 0 and leaves the meaning to here, exactly as it does for a
     * bracket VALUE — so `List[int, device=host]` and `Box[T, k=1]` arrive as
     * a KWARG node in an element slot. Named here rather than left to the
     * fall-through, which would say `unknown type 'device'`. */
    if (type_node->kind == VELO_AST_KWARG) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                "'%.*s=' is a keyword argument, and the only bracket that "
                "takes one is `Array[…]` / `Tensor[…]`'s `device=host`",
                (int)type_node->text_len,
                type_node->text != NULL ? type_node->text : "");
        return scalar(TY_ANY);
    }
    /* `@typeof(x)` / `@field_type(T, "name")` — a COMPILE-TIME type. (Checked
     * before the name reads below: a META node's `text` is the attribute's
     * name, not a type's.) */
    if (type_node->kind == VELO_AST_META) {
        return meta_type_expr(tc, type_node);
    }
    /* A function type `(T0, …) -> R` -> a fully-typed TY_FUNC. (Checked before
     * the name reads below: a FUNC_TYPE node carries no `text`.) */
    {
        bool arm_handled = false;
        type_t arm_r =
            ty_from_annotation_func_type(tc, type_node, &arm_handled);
        if (arm_handled) {
            return arm_r;
        }
    }
    /* `T ! E1 | E2` — a fallible return (docs/lang/error-model.md). Checked
     * before the name reads below: an ERRUNION_TYPE node carries no `text`.
     * elem = the ok type; sdecl = the single error struct, or a SYNTHESIZED
     * anonymous SUM_DECL over several (appended to program->items so both
     * backends' existing sum machinery — cgproto, match dispatch — serves
     * the error half; deduplicated by minted name, so velo_lang_run_vm's
     * re-check of the same PROGRAM does not append twice). */
    {
        bool arm_handled = false;
        type_t arm_r = ty_from_annotation_errunion(tc, type_node, &arm_handled);
        if (arm_handled) {
            return arm_r;
        }
    }
    if (type_node->kind == VELO_AST_OPTIONAL_TYPE) {
        return ty_from_annotation_optional(tc, type_node);
    }
    /* The grammar lets a type bracket carry a compile-time VALUE (`Array[F32,
     * 8]`), and every arm that takes one consumes it BEFORE recursing here —
     * so a value reaching this point stands where a type was required
     * (`List[3]`). Said before the name reads below, which would otherwise
     * read an INT node's `text` as a type's. */
    if (type_node->kind != VELO_AST_TYPE) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                "expected a type here, not a value");
        return scalar(TY_ANY);
    }
    /* `shared T` (DEC-68-24): the qualifier's own table decides T. */
    if (type_node->flag) {
        return type_node->ival == VELO_AST_TYPE_SERVED
                   ? tc_served_annotation(tc, type_node)
                   : tc_shared_annotation(tc, type_node);
    }
    const char *s = type_node->text;
    uint32_t n = type_node->text_len;
    /* A dotted type `module.Name`: the parser stored the module
     * in `a`. Name is a struct or enum in THAT module, resolved by module id
     * (qmod) below instead of by scope (it is not flat-visible). A dotted name
     * is never a type parameter (that check is skipped) NOR a builtin — dotting
     * is module-qualified, and the builtin names below are guarded on
     * `qmod < 0`. (A module cannot declare a builtin-named type anyway — those
     * names are reserved, is_builtin_type_name — so a dotted `coll.List` simply
     * reports that `coll` has no type `List`.) */
    int qmod = -1;
    if (type_node->a != NULL) {
        if (type_node->a->mono_clone) {
            /* A FRONT-END-SYNTHESIZED qualifier (monomorphization's clone
             * fields, `@typeof`/`@field_type`): it carries the module id
             * directly rather than re-earning scope through module_lookup, and
             * skips the private check — the reference was authorized at the
             * ORIGINAL use, then this spelling was minted to round-trip it.
             * This is the annotation-side twin of a mono_clone NAME's exemption
             * from the import scope (velo_ast_visible_from). */
            qmod = (int)type_node->a->import_from;
        } else {
            qmod =
                module_lookup(tc, type_node->a->text, type_node->a->text_len);
            if (qmod < 0) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, type_node,
                        "unknown module '%.*s' — did you `import` it?",
                        (int)type_node->a->text_len, type_node->a->text);
                return scalar(TY_ANY);
            }
            if (velo_ast_name_is_private(s, n) &&
                !velo_ast_private_reaches(tc->program, (uint16_t)qmod,
                                          tc->cur_mod)) {
                tc_fail(tc, VELO_ERROR_LANG_NAME, type_node,
                        "'%.*s' is private to module '%.*s'", (int)n, s,
                        (int)type_node->a->text_len, type_node->a->text);
                return scalar(TY_ANY);
            }
        }
    }
    /* A generic type parameter in scope (`T`) resolves to a type variable. */
    const velo_ast_node_t *tp =
        qmod < 0 ? tparam_lookup(tc->tparam_scope, s, n) : NULL;
    if (tp != NULL) {
        /* …but a CONST-GENERIC VALUE parameter is not a type. The name-hygiene
         * scan (check_value_tparam_name_free) already refuses this inside the
         * task that declares it; this is the BELT for any annotation resolved
         * under a tparam_scope the scan does not walk. */
        if (tparam_is_value(tp)) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, type_node,
                    "'%.*s' is a const-generic VALUE parameter (declared "
                    "'%.*s: int'), not a type",
                    (int)n, s, (int)n, s);
            return scalar(TY_ANY);
        }
        return tvar_of(tp);
    }
    /* Builtin type names — only for a BARE (non-dotted) type. A dotted
     * `coll.Name` is module-qualified and is never a builtin, so it falls
     * through to the nominal resolution below (which then reports if the module
     * has no such type — a module cannot declare a builtin-named type either,
     * they are reserved). */
    {
        bool arm_handled = false;
        type_t arm_r =
            ty_from_annotation_builtin(tc, type_node, s, n, qmod, &arm_handled);
        if (arm_handled) {
            return arm_r;
        }
    }
    const velo_ast_node_t *sdecl = qmod >= 0
                                       ? module_member_struct(tc, qmod, s, n)
                                       : struct_lookup(tc, s, n);
    {
        bool arm_handled = false;
        type_t arm_r =
            ty_from_annotation_struct(tc, type_node, s, n, sdecl, &arm_handled);
        if (arm_handled) {
            return arm_r;
        }
    }
    /* Struct (above), enum, protocol, and sum all resolve module-aware: a
     * dotted `mod.Name` goes through the by-module-id lookup, a bare name
     * through the flat scoped one — the backends emit off the resolved DECL
     * either way, so a dotted protocol/sum needs only this resolution.
     * Deconstructing a dotted SUM still needs its variant
     * structs in scope: a dotted struct PATTERN (`case mod.Square:`) is a
     * further follow-up, so flat-import the variants to `match` one today. */
    return ty_from_annotation_nominal(tc, type_node, s, n, qmod);
}

/* A struct field's declared type (FIELD node: text=name, a=type). A native
 * `@extern` struct's field is a fixed-width boundary type, resolving to its
 * velo-facing int/float. Ordinary code cannot name a fixed-width type, so a
 * fixed-width field only reaches here for a native extern struct — a normal
 * struct's fixed-width field is rejected up front by check_struct_fields. */
type_t
tc_field_type(tc_t *tc, const velo_ast_node_t *field)
{
    type_t fw;
    if (field->a != NULL && extern_fixed_width_type(field->a, &fw)) {
        return fw;
    }
    /* In the module that DECLARED the field, not the one asking. This is
     * resolved lazily — an importer writing `o.i.v` lands here — and the type
     * it names is the declaring module's business: the importer never wrote it
     * and cannot be asked to import it. Centralised here because every one of
     * tc_field_type's callers is such a use site. */
    uint16_t saved_mod = tc->cur_mod;
    tc->cur_mod = field->mod_id;
    type_t t = ty_from_annotation(tc, field->a);
    tc->cur_mod = saved_mod;
    return t;
}

const velo_lang_type_t *
tc_field_rtype(const velo_ast_node_t *field)
{
    if (field->a != NULL && field->a->rtype != NULL) {
        return field->a->rtype;
    }
    return field->rtype;
}
