/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_types_diag.c
 * @brief Checker: type spelling, diagnostics, type equality and assignability.
 *
 * tn and its renderer (a type's spelling in a diagnostic), the tc_fail /
 * tc_note / tc_warning emitters, invariant type equality and the
 * one-directional assignability rule.
 */

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast.h" /* velo_ast_fold_int (const_int_index) */
#include "velo/lang/diag.h"
#include "velo/lang/dtype.h"    /* the dtype table (T2 checker half) */
#include "velo/lang/faultmsg.h" /* the Domain deadline range text */
#include "velo/lang/mangle.h"   /* the joint a mono clone's name is built on */
#include "velo/lang/string.h"   /* velo_lang_size_suffix_shift */
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck_derive.h" /* derive_named (the session read) */
#include "velo/lang/typecheck_errunion.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h" /* tc_kind_is_shared */
#include "velo/lang/typecheck_types_internal.h"
#include "velo/memory_budget.h" /* VELO_MEMORY_BUDGET_FLOOR */

/* Slot size of a rendered type name (one diagnostic line's worth). */
#define TN_BUF 96

void
errset_name(const velo_ast_node_t *sdecl, char *buf, size_t cap)
{
    size_t off = 0;
    buf[0] = '\0';
    if (sdecl == NULL) {
        return;
    }
    if (sdecl->kind != VELO_AST_SUM_DECL || sdecl->op != VELO_TOK_KW_ERROR) {
        snprintf(buf, cap, "%.*s", (int)sdecl->text_len, sdecl->text);
        return;
    }
    for (size_t i = 0; i < sdecl->items.count && off < cap; i++) {
        const velo_ast_node_t *v = sdecl->items.items[i];
        int w = snprintf(buf + off, cap - off, "%s%.*s", i > 0 ? " | " : "",
                         (int)v->text_len, v->text);
        off += w > 0 ? (size_t)w : 0;
    }
}

/* Render @p t into @p b (TN_BUF bytes). Nested types render through tn(),
 * which hands out NESTED slots (see tn) -- never a top-level one. */
static const char *
tn_render(type_t t, char *b)
{
    /* A REFINEMENT RENDERS BY ITS OWN NAME, and it must be tested FIRST.
     *
     * Its `kind` is its base's, by design (that is what makes it erase), so
     * every arm below would render it as the base — and a mismatch diagnostic
     * then reads "cannot assign int to 'p' of type int", which is worse than
     * unhelpful: it states something false about the very distinction the
     * error is about. Measured before this arm existed. */
    if (t.refine != NULL) {
        snprintf(b, TN_BUF, "%.*s", (int)t.refine->text_len, t.refine->text);
        return b;
    }
    /* An untyped element/key renders as "any". Recurse into the pooled element
     * types (each tn call grabs the next rotating buffer). */
    if (t.kind == TY_ERRUNION && t.sdecl != NULL &&
        t.sdecl->kind == VELO_AST_SUM_DECL &&
        t.sdecl->op == VELO_TOK_KW_ERROR) {
        /* A multi-error union renders its VARIANT LIST — the minted sum name
         * (`eu___I___…`) is an implementation detail, not surface syntax. */
        char errs[56];
        errset_name(t.sdecl, errs, sizeof(errs));
        snprintf(b, TN_BUF, "%s ! %s", tn(deref_or_any(t.elem)), errs);
    } else if (t.kind == TY_STRUCT && t.sdecl != NULL && t.elem != NULL) {
        /* a generic struct instance renders its type arguments */
        if (t.key != NULL) {
            snprintf(b, TN_BUF, "%.*s[%s, %s]", (int)t.sdecl->text_len,
                     t.sdecl->text, tn(*t.elem), tn(*t.key));
        } else {
            snprintf(b, TN_BUF, "%.*s[%s]", (int)t.sdecl->text_len,
                     t.sdecl->text, tn(*t.elem));
        }
    } else if (t.kind == TY_ERRUNION || t.kind == TY_OPTIONAL) {
        /* `T | None`, or `T ! E` / `T ! <sum>` — render the held half and
         * the error decl's name (the synthesized sum's minted name is not
         * surface syntax, but it is unambiguous and greppable). One tn()
         * call for both: each call site costs this frame a type_t. */
        const char *held = tn(deref_or_any(t.elem));
        if (t.kind == TY_OPTIONAL) {
            snprintf(b, TN_BUF, "%s | None", held);
        } else {
            snprintf(b, TN_BUF, "%s ! %.*s", held,
                     t.sdecl != NULL ? (int)t.sdecl->text_len : 3,
                     t.sdecl != NULL ? t.sdecl->text : "any");
        }
    } else if ((t.kind == TY_VAR || t.kind == TY_STRUCT ||
                t.kind == TY_PROTOCOL || t.kind == TY_ENUM ||
                t.kind == TY_SUM) &&
               t.sdecl != NULL) {
        /* a type variable, or a bare struct/protocol/enum/sum: just its name
         * (a front-end struct's as written, `Mock[Clock].calls`) */
        bool shown = t.kind == TY_STRUCT && t.sdecl->src_name != NULL;
        snprintf(b, TN_BUF, "%.*s",
                 shown ? (int)t.sdecl->src_name_len : (int)t.sdecl->text_len,
                 shown ? t.sdecl->src_name : t.sdecl->text);
    } else if (t.kind == TY_ARRAY) {
        /* Every spelling renders as itself — an assignability message about
         * `Array[F32, 8]` vs `Array[F32, 9]` is unreadable if both print as
         * "Array". velo_dtype_name is the ONE table, so a format cannot render
         * under a name the annotation would not accept.
         *
         * RANK PICKS THE SPELLING, and that is the one place the unification
         * shows: rank 1 prints `Array[…]` and rank >= 2 prints `Tensor[…]`,
         * because the two names denote ONE type (velo_lang_type_eq's array arm)
         * and a diagnostic has to choose. Rank 1 gets `Array` so that every T3
         * message stays byte-identical and so that the shorter spelling names
         * the shorter shape; a program that wrote `Tensor[F32, [8]]` is told
         * `Array[F32, 8]`, which is true rather than merely convenient. */
        const char *dn = velo_dtype_name(t.dtype);
        /* A SYMBOLIC extent renders as the VARIABLE'S NAME, at
         * every rank: `Tensor[F32, [M, K]]` is what the programmer wrote, and
         * a message about a shape that printed the internal negative encoding
         * — or a `?` — would be about a different program than theirs.
         *
         * A DYNAMIC extent renders as `_`, which is the surface
         * spelling that produces it — so a message names a shape the program
         * could have written, for the same reason. The SHORTHAND is
         * deliberately not rendered: a bare `Tensor[F32]` prints as
         * `Tensor[F32, [_, _]]`, so the rank the shorthand fixes is visible in
         * the first diagnostic rather than hidden behind the abbreviation that
         * chose it. Rank 1 keeps `Array[F32]`, which IS the surface spelling
         * there and is byte-identical to every T3 message. */
        uint32_t vn_len = 0;
        const char *vn = NULL;
        if (t.ndim > 1) {
            int off =
                snprintf(b, TN_BUF, "Tensor[%s, [", dn != NULL ? dn : "?");
            for (uint8_t i = 0; i < t.ndim && off > 0 && (size_t)off < TN_BUF;
                 i++) {
                vn = dim_var_name(t.dimvars, t.dims[i], &vn_len);
                off += vn != NULL
                           ? snprintf(b + off, TN_BUF - (size_t)off, "%s%.*s",
                                      i == 0 ? "" : ", ", (int)vn_len, vn)
                       : t.dims[i] == VELO_LT_ARRAY_DYNAMIC
                           ? snprintf(b + off, TN_BUF - (size_t)off, "%s_",
                                      i == 0 ? "" : ", ")
                           : snprintf(b + off, TN_BUF - (size_t)off, "%s%lld",
                                      i == 0 ? "" : ", ", (long long)t.dims[i]);
            }
            if (off > 0 && (size_t)off < TN_BUF) {
                snprintf(b + off, TN_BUF - (size_t)off, "]]");
            }
        } else {
            vn = dim_var_name(t.dimvars, t.dims[0], &vn_len);
            if (vn != NULL) {
                snprintf(b, TN_BUF, "Array[%s, %.*s]", dn != NULL ? dn : "?",
                         (int)vn_len, vn);
            } else if (t.dims[0] < 0) {
                snprintf(b, TN_BUF, "Array[%s]", dn != NULL ? dn : "?");
            } else {
                snprintf(b, TN_BUF, "Array[%s, %lld]", dn != NULL ? dn : "?",
                         (long long)t.dims[0]);
            }
        }
    } else if (t.kind == TY_LIST || t.kind == TY_SHARED_LIST) {
        snprintf(b, TN_BUF, "%s[%s]",
                 t.kind == TY_LIST ? "List" : "shared List",
                 tn(deref_or_any(t.elem)));
    } else if (t.kind == TY_DICT || t.kind == TY_SHARED_DICT ||
               t.kind == TY_SERVED_DICT) {
        snprintf(b, TN_BUF, "%s[%s, %s]",
                 t.kind == TY_DICT          ? "Dict"
                 : t.kind == TY_SERVED_DICT ? "served Dict"
                                            : "shared Dict",
                 tn(deref_or_any(t.key)), tn(deref_or_any(t.elem)));
    } else if (t.kind == TY_SET || t.kind == TY_SHARED_SET) {
        snprintf(b, TN_BUF, "%s[%s]", t.kind == TY_SET ? "Set" : "shared Set",
                 tn(deref_or_any(t.elem)));
    } else if (t.kind == TY_CHAN && t.key != NULL) {
        /* A request channel: copy the element's name out before the reply's
         * tn() can rotate onto the same buffer (the TY_FUNC discipline). */
        char req[64]; /* the whole render is TN_BUF-bounded (96) anyway */
        snprintf(req, sizeof req, "%s", tn(deref_or_any(t.elem)));
        snprintf(b, TN_BUF, "Chan[%s, %s]", req, tn(deref_or_any(t.key)));
    } else if (t.kind == TY_CHAN) {
        snprintf(b, TN_BUF, "Chan[%s]", tn(deref_or_any(t.elem)));
    } else if (t.kind == TY_TUPLE && t.elems != NULL) {
        /* `Tuple[a, b, c]` — every position. Nested tn() results are copied
         * out immediately (the TY_FUNC discipline below) so the rotating
         * buffers never alias; a very deep/wide tuple just elides. */
        char pos[72];
        size_t off = 0;
        pos[0] = '\0';
        for (uint32_t i = 0; i < t.nelems && off < sizeof(pos); i++) {
            if (i == 4) {
                /* Bound the rotating-buffer burn: a wide tuple would consume
                 * a buffer per position and clobber a sibling tn() in a
                 * two-%s diagnostic. Elide the tail. */
                (void)snprintf(pos + off, sizeof(pos) - off, ", …");
                break;
            }
            int w = snprintf(pos + off, sizeof(pos) - off, "%s%s",
                             i > 0 ? ", " : "", tn(deref_or_any(t.elems[i])));
            off += w > 0 ? (size_t)w : 0;
        }
        snprintf(b, TN_BUF, "Tuple[%s]", pos);
    } else if (t.kind == TY_TUPLE) {
        snprintf(b, TN_BUF, "Tuple[%s]", tn(deref_or_any(t.elem)));
    } else if (t.kind == TY_FUNC && t.sig != NULL) {
        /* `(P0, P1) -> R`. Each nested tn() result is copied out immediately so
         * the rotating buffers never alias across the many recursions. Sizes
         * are kept within the 96-byte slot (a very deep type just elides). */
        char params[48];
        size_t off = 0;
        params[0] = '\0';
        for (int i = 0; i < t.sig->nparams && off < sizeof(params); i++) {
            int w = snprintf(params + off, sizeof(params) - off, "%s%s%s",
                             i > 0 ? ", " : "",
                             (t.sig->mut_params >> i) & 1u ? "mut " : "",
                             tn(t.sig->params[i]));
            off += w > 0 ? (size_t)w : 0;
        }
        char ret[40];
        snprintf(ret, sizeof(ret), "%s", tn(t.sig->ret));
        /* The effects are words between `)` and `->` (DEC-FX-1). */
        snprintf(b, TN_BUF, "(%s)%s%s -> %s", params,
                 (t.sig->effects & VELO_LANG_FX_PARKS) != 0 ? " parks" : "",
                 (t.sig->effects & VELO_LANG_FX_MUTATES) != 0 ? " mutates" : "",
                 ret);
    } else {
        snprintf(b, TN_BUF, "%s", kind_name(t.kind));
    }
    return b;
}

/* Render a type for a diagnostic. Two pools of rotating buffers so several
 * calls compose in one format string (single-threaded checker).
 *
 * The OUTERMOST call takes a slot of the top pool; every call made while it
 * renders (the element of a Dict, the parameters of a function type) takes
 * from a separate nested pool, reset when a new outermost call starts. One
 * pool is not enough: `tn(a), tn(b)` in one format string with a nested type
 * like `Dict[str, (int) -> float]` consumed 5 slots per argument, so the
 * second argument's inner renders wrapped the 8-slot ring and overwrote the
 * FIRST argument's outer buffer -- the diagnostic printed the declared type
 * as the other side's element ("of type int" for a declared
 * `Dict[str, (int) -> float]`). The top pool is only ever consumed one slot
 * per outermost call, so a diagnostic's own arguments cannot clobber each
 * other. */
const char *
tn(type_t t)
{
    static char top[8][TN_BUF];
    static char nested[48][TN_BUF];
    static unsigned top_idx;
    static unsigned nest_idx;
    static unsigned depth;
    char *b;
    if (depth == 0) {
        b = top[top_idx++ & 7U];
        nest_idx = 0;
    } else {
        b = nested[nest_idx++ % 48U];
    }
    depth++;
    (void)tn_render(t, b);
    depth--;
    return b;
}

/* "a X" or "an X": "an" before a, e, i, o, and before a u except where it
 * sounds like "you" (uni..., us..., u and a digit). */
const char *
tc_a(const char *name)
{
    static char ring[8][TN_BUF + 4];
    static unsigned idx;
    char c = name[0];
    bool an = c == 'a' || c == 'A' || c == 'e' || c == 'E' || c == 'i' ||
              c == 'I' || c == 'o' || c == 'O';
    if (c == 'u' || c == 'U') {
        char d = name[1];
        char e2 = '\0';
        if (d != '\0') {
            e2 = name[2];
        }
        an = !(d == 's' || d == 'S' || (d >= '0' && d <= '9') ||
               ((d == 'n' || d == 'N') && (e2 == 'i' || e2 == 'I')));
    }
    char *b = ring[idx++ & 7U];
    (void)snprintf(b, TN_BUF + 4, "%s %s", an ? "an" : "a", name);
    return b;
}

/* The source file module @p mod was written in, or NULL when the reporter's
 * own path is already right.
 *
 * A malformed attribute on a declaration reaches it through `fail_mod` too:
 * velo_lang_meta_check hands back its declaration's module. KNOWN RESIDUE:
 * meta.c's deprecated-task warning goes through the path-less
 * velo_lang_diag_add, so it reports against the main file. (A module-level
 * attribute is checked by the loader, per file.)
 *
 * A stdlib module's diagnostic renders with the loader's synthetic path
 * (`<math>`), which is what the loader already does for its own.
 *
 * NULL for module 0 — the main file, whose path the caller passes to
 * velo_lang_diag_report — and for a program the loader never merged, whose
 * declarations are all module 0 anyway. Keeping module 0 on the NULL path is
 * what leaves every single-file diagnostic byte-identical. */
const char *
module_path(const tc_t *tc, uint16_t mod)
{
    if (mod == 0 || tc->program == NULL || tc->program->mod_paths == NULL ||
        (size_t)mod >= tc->program->nmod_paths) {
        return NULL;
    }
    return tc->program->mod_paths[mod];
}

/* Which file @p at's line/col belong to — tc_fail/tc_note's shared rule
 * (extends the mod_id/cur_mod one, documented on
 * tc_fail's own `fail_mod` assignment below). @c expanded_from wins over
 * both: a node inside a macro's `@quote` template is textually part of the
 * MACRO's own module, never the caller's — its @c mod_id is unstamped
 * either way (the loader only stamps declarations), so falling through to
 * `cur_mod` would misattribute it to whichever module is currently being
 * checked, which — once the expansion is spliced in — is the CALLER's.
 * A procedural macro's frame names the caller's file there instead
 * (macro_push_expansion_frame): its nodes carry the call's positions. */
uint16_t
node_fail_mod(const tc_t *tc, const velo_ast_node_t *at)
{
    if (at != NULL && at->expanded_from != NULL) {
        return at->expanded_from->macro_mod;
    }
    return (at != NULL && at->mod_id != 0) ? at->mod_id : tc->cur_mod;
}

/* The POSITION half of node_fail_mod's rule: @p at's own @c
 * line/@c col are the CALL site once a macro has expanded it (every other
 * consumer needs that), so a checker diagnostic — which wants to point at
 * the template line that actually misbehaved — reads @c tmpl_line/@c
 * tmpl_col instead whenever @c expanded_from is set. Ordinary source (no
 * expansion) has @c tmpl_line/@c tmpl_col at zero, so this must check
 * @c expanded_from first, exactly like node_fail_mod. */
uint32_t
node_fail_line(const velo_ast_node_t *at)
{
    if (at == NULL) {
        return 0;
    }
    return at->expanded_from != NULL ? at->tmpl_line : at->line;
}

uint32_t
node_fail_col(const velo_ast_node_t *at)
{
    if (at == NULL) {
        return 0;
    }
    return at->expanded_from != NULL ? at->tmpl_col : at->col;
}

/* Strip every hygiene-rename joint (mangle.h's unforgeable
 * VELO_MANGLE_JOINT_EXPANSION, plus the expansion-id digits macro_expand
 * mints after it) out of a diagnostic message IN PLACE:
 * `n___X___1` reads as `n`, the name the programmer actually wrote, never
 * the checker's own unforgeable rename of it. Safe on every message that
 * never named a hygiene-renamed local — the joint is RESERVED (mangle.h), so
 * no genuine source identifier can ever contain it, making this a no-op on
 * them — and it is the ONE place every checker diagnostic's text is
 * finished (tc_fail below, and tc_note), so a future call site gets this
 * for free rather than needing its own fix. */
static void
scrub_joint(char *msg, const char *joint, size_t joint_len)
{
    char *p = msg;
    while ((p = strstr(p, joint)) != NULL) {
        char *digits_end = p + joint_len;
        while (*digits_end >= '0' && *digits_end <= '9') {
            digits_end++;
        }
        memmove(p, digits_end, strlen(digits_end) + 1);
    }
}

/* ...and the comprehension binder's rename (`x___C___<n>`),
 * minted by the parser on the same unforgeable-joint principle. */
static void
scrub_macro_joint(char *msg)
{
    scrub_joint(msg, VELO_MANGLE_JOINT_EXPANSION,
                VELO_MANGLE_JOINT_EXPANSION_LEN);
    scrub_joint(msg, VELO_MANGLE_JOINT_COMPREHENSION,
                VELO_MANGLE_JOINT_COMPREHENSION_LEN);
    /* a tail loop's copy of a parameter reads as the parameter */
    scrub_joint(msg, VELO_MANGLE_TAIL_LOCAL, VELO_MANGLE_TAIL_LOCAL_LEN);
}

void
tc_fail(tc_t *tc, velo_error_code_t code, const velo_ast_node_t *at,
        const char *fmt, ...)
{
    /* The return-inference pre-pass checks bodies only to infer return types;
     * it reports nothing (a not-yet-resolved forward reference is not an error
     * yet). Pass 2 re-checks every body for real and reports authoritatively.
     */
    if (tc->quiet || tc->failed) {
        return;
    }
    tc->failed = true;
    tc->error = code;
    /* node_fail_line/node_fail_col prefer the TEMPLATE position
     * (@c tmpl_line/@c tmpl_col) over @p at's own @c line/@c col when @p at
     * was produced by a `@macro` expansion — @c line/@c col themselves are
     * the call site, needed by every OTHER consumer of a node's position, so
     * the checker alone reads the template coordinates instead. */
    tc->line = node_fail_line(at);
    tc->col = node_fail_col(at);
    /* WHICH FILE the position belongs to. A merged program has one AST and
     * several sources, so a line and column alone are not a location — and
     * reporting them against the main file lands on a plausible-looking WRONG
     * line, which is worse than no position at all.
     *
     * THE NODE'S OWN `mod_id` IS NOT ENOUGH: the loader stamps DECLARATIONS
     * (and a struct's fields and methods), not the nodes inside a body, so an
     * expression that fails deep in an imported task reads 0. `cur_mod` is
     * what covers those — check_task, check_method, build_task_sig and the
     * field walk all set it to the declaring module precisely so NAME
     * RESOLUTION happens in that module's scope, which means it is already
     * correct wherever a body is being checked.
     *
     * THE NODE STILL WINS WHEN IT HAS AN ID, and that term is not a
     * refinement of the other — it is the sole cover for the TOP-LEVEL LOOPS
     * (Pass 0's builtin-name check, the sum loop's arity check, Pass 1's
     * task/struct collision, the uninstantiated-generic sweep), which run with
     * `cur_mod` back at 0 and report on a stamped declaration. Deleting it
     * sends four real diagnostics back to the main file;
     * test_load_declaration_diagnostic_names_the_imported_file is its pin.
     *
     * Reading 0 as "ask cur_mod" conflates "unstamped" with "main", which is
     * harmless only because every `cur_mod` switch site RESTORES BEFORE
     * REPORTING on a caller-side node (audited across all 14 save/restore
     * pairs and the six deliberate switches). That is an obligation on new
     * code, not a property of the design: a switch that reported on a
     * caller-side node while an imported module was current would produce a
     * confidently WRONG path, which is worse than the always-main behaviour
     * this replaces.
     *
     * @c expanded_from (checked first, inside node_fail_mod)
     * extends this same rule to a node produced by expanding a `@macro`
     * invocation — see that function's own doc. */
    tc->fail_mod = node_fail_mod(tc, at);
    /* name every expansion @p at sits inside, read once the
     * check is over to append an "in expansion of" note per frame,
     * innermost first (module_path's own doc, above tc_fail's caller). */
    tc->fail_expanded_from = at != NULL ? at->expanded_from : NULL;
    va_list ap;
    va_start(ap, fmt);
    velo_lang_diag_vformat(tc->msg, sizeof(tc->msg), fmt, ap);
    va_end(ap);
    scrub_macro_joint(tc->msg);
}

/* Prefix the sticky error with @p fmt's context. The prefix is cut first
 * when the two overrun the message, so the error itself stays readable. */
void
tc_fail_context(tc_t *tc, const char *fmt, ...)
{
    if (tc->quiet || !tc->failed) {
        return;
    }
    char ctx[VELO_LANG_EVAL_ERROR_MAX];
    va_list ap;
    va_start(ap, fmt);
    velo_lang_diag_vformat(ctx, sizeof(ctx), fmt, ap);
    va_end(ap);
    char was[sizeof tc->msg];
    memcpy(was, tc->msg, sizeof was);
    size_t keep = strlen(was);
    size_t room = sizeof tc->msg - 1;
    size_t clen = strlen(ctx);
    size_t cap = keep < room / 2 ? room - keep : room / 2;
    if (clen > cap) {
        clen = cap;
    }
    if (clen + keep > room) {
        keep = room - clen;
    }
    memcpy(tc->msg, ctx, clen);
    memcpy(tc->msg + clen, was, keep);
    tc->msg[clen + keep] = '\0';
}

/* tc_note / tc_warning's one body: a NON-sticky diagnostic of @p sev. Silent
 * under the quiet pre-pass, after an error, and in a divergence re-check
 * (suppress_notes), so each still fires once per real visit. @p once
 * (tc_note_once) lifts the re-check silence and drops a repeat instead. */
static void
tc_soft_diag(tc_t *tc, velo_lang_severity_t sev, velo_error_code_t code,
             const velo_ast_node_t *at, bool once, const char *fmt, va_list ap)
{
    if (tc->quiet || tc->failed || (tc->suppress_notes && !once)) {
        return;
    }
    char msg[VELO_LANG_EVAL_ERROR_MAX];
    velo_lang_diag_vformat(msg, sizeof(msg), fmt, ap);
    scrub_macro_joint(msg); /* same rule as tc_fail's own copy */
    /* A WARNING is about a source position, and some positions are checked
     * more than once in one real pass -- a call in a generic body, once per
     * monomorphized clone. An identical warning already
     * raised at the same place is dropped; notes keep their own contract. */
    if ((sev == VELO_LANG_SEVERITY_WARNING || once) && tc->diags != NULL) {
        const char *path = module_path(tc, node_fail_mod(tc, at));
        for (size_t i = 0; i < tc->diags->count; i++) {
            const velo_lang_diag_t *d = &tc->diags->items[i];
            if (d->severity == sev && d->line == node_fail_line(at) &&
                d->col == node_fail_col(at) && strcmp(d->msg, msg) == 0 &&
                (d->path == NULL
                     ? path == NULL
                     : path != NULL && strcmp(d->path, path) == 0)) {
                return;
            }
        }
    }
    /* node_fail_line/node_fail_col, same rule as tc_fail's own
     * tc->line/tc->col above — the template position, not the call site. */
    if (!velo_lang_diag_add_in(
            tc->diags, module_path(tc, node_fail_mod(tc, at)), sev, code,
            node_fail_line(at), node_fail_col(at), "%s", msg)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, at, "out of memory");
    }
}

/* Raise a NOTE: a lint remark that does not reject the program (the caller's
 * --notes-as-errors decides that, later and elsewhere). Unlike tc_fail it does
 * not latch tc->failed, so the check runs on and every note is collected.
 *
 * The `quiet` guard is not cosmetic: the return-inference pre-pass re-checks
 * each unannotated task body once per fixpoint round, so an unguarded note
 * there would be raised many times over for one source-level lint. Pass 2
 * visits each non-generic body once and reports authoritatively — the same
 * contract tc_fail has (a generic body is visited once per clone). */
void
tc_note(tc_t *tc, velo_error_code_t code, const velo_ast_node_t *at,
        const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    tc_soft_diag(tc, VELO_LANG_SEVERITY_NOTE, code, at, false, fmt, ap);
    va_end(ap);
}

/* A NOTE raised from inside a divergence re-check too, once per position and
 * text (a nested loop is re-checked once per outer pass). */
void
tc_note_once(tc_t *tc, velo_error_code_t code, const velo_ast_node_t *at,
             const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    tc_soft_diag(tc, VELO_LANG_SEVERITY_NOTE, code, at, true, fmt, ap);
    va_end(ap);
}

/* Raise a WARNING: tc_note's twin one severity up (accepted, probably a
 * mistake; --warnings-as-errors promotes it). An identical warning at the
 * same position is raised once (tc_soft_diag). */
void
tc_warning(tc_t *tc, velo_error_code_t code, const velo_ast_node_t *at,
           const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    tc_soft_diag(tc, VELO_LANG_SEVERITY_WARNING, code, at, false, fmt, ap);
    va_end(ap);
}

/* Exact match, plus int->float widening; TY_ANY is permissive. */
static bool
kind_assignable(ty_kind_t from, ty_kind_t to)
{
    if (to == TY_ANY || from == TY_ANY) {
        return true;
    }
    if (from == to) {
        return true;
    }
    return from == TY_INT && to == TY_FLOAT;
}

/* Are two element/key types the same for INVARIANT container matching? A NULL
 * (untyped) on either side is the permissive wildcard; otherwise same kind, and
 * recursively the same element/key (containers) or the same decl (struct/enum/
 * protocol). */
static bool fn_position_eq(const type_t *a, const type_t *b);

static bool
type_invariant_eq(const type_t *a, const type_t *b)
{
    if (a == NULL || b == NULL) {
        return true;
    }
    /* A bare type variable is invariantly equal only to the SAME variable, not
     * to an arbitrary concrete element — otherwise `ys: List[int] = xs` inside
     * `leak[T](xs: List[T])` would be accepted, aliasing a `List[str]` as a
     * `List[int]` and reading a str pointer as an int (a garbage deref once the
     * value is tagless). At CALL boundaries an unbound `List[T]` param has
     * already been substituted to a NULL-element list (`elem_ptr(any) ==
     * NULL`), so element inference goes through the NULL wildcard above, NOT
     * this branch; this branch fires only for still-un-substituted vars inside
     * a generic body, exactly where the concrete/var mismatch must be rejected.
     */
    if (a->kind == TY_VAR || b->kind == TY_VAR) {
        return a->kind == TY_VAR && b->kind == TY_VAR && a->sdecl == b->sdecl;
    }
    /* A REFINEMENT IS INVARIANT LIKE ANY OTHER ELEMENT TYPE.
     *
     * assignable()'s one-directional rule sees only the TOP-LEVEL type, so
     * without this the refusal stopped at the outermost layer and every
     * parameterised type was a way in — MEASURED: `xs: List[Pos] = [1, -2, 3]`
     * was accepted with an element that violates the predicate, and
     * `zs: List[Pos] = ys` aliased a `List[int]` in BOTH directions. Worse, the
     * store site (`xs.append(-9)`) refused correctly, so the guarantee held
     * exactly where it was easiest to bypass.
     *
     * Here rather than in assignable(): this is the ONE place element, key,
     * tuple-position, type-argument and function-signature types are compared,
     * so list/set/chan/tuple/dict/generic-struct/func are all covered at once.
     * Note this is deliberately SYMMETRIC — an element is invariant, so
     * `List[Pos]` and `List[int]` are simply different types in either
     * direction; the one-directional widening applies only to a scalar. */
    if (a->refine != b->refine) {
        return false;
    }
    if (a->kind != b->kind) {
        return false;
    }
    switch (a->kind) {
    case TY_LIST:
    case TY_SET:
    case TY_SHARED_SET:
    case TY_SHARED_LIST:
    case TY_OPTIONAL:
        return type_invariant_eq(a->elem, b->elem);
    case TY_SHARED_DICT:
    case TY_SERVED_DICT:
        return type_invariant_eq(a->key, b->key) &&
               type_invariant_eq(a->elem, b->elem);
    case TY_CHAN:
        return chan_request_shape_agrees(a, b) &&
               type_invariant_eq(a->elem, b->elem) &&
               type_invariant_eq(a->key, b->key);
    case TY_TUPLE: {
        /* Arity is part of the type; two uniform tuples of the same element
         * still differ by arity, so the position vector is the authority. An
         * untyped tuple (no vector — error recovery) is a wildcard, matching
         * the NULL-element convention above. */
        if (a->elems == NULL || b->elems == NULL) {
            return type_invariant_eq(a->elem, b->elem);
        }
        if (a->nelems != b->nelems) {
            return false;
        }
        for (uint32_t i = 0; i < a->nelems; i++) {
            if (!type_invariant_eq(a->elems[i], b->elems[i])) {
                return false;
            }
        }
        return true;
    }
    case TY_DICT:
        return type_invariant_eq(a->key, b->key) &&
               type_invariant_eq(a->elem, b->elem);
    case TY_ARRAY:
        /* Format AND shape: what makes Array[F32, 8], Array[F32, 9],
         * Array[F32] and Tensor[F32, [2, 4]] four types (tensor_same, and
         * velo_lang_type_eq's twin on the public descriptor).
         *
         * DEC-49-WIDEN DOES NOT REACH HERE, and the refinement precedent
         * two arms up is exactly why: an element position is INVARIANT, so a
         * `List[Array[F32, 8]]` is not a `List[Array[F32]]` even though the
         * elements widen — the container is mutable, and a store through the
         * widened alias would put a wrong-length block in the fixed list. Today
         * that is belt over braces (array_fence refuses an array in every
         * element position, so no such container can be spelled at all), and it
         * stays written the sound way so the fence is the only thing that has
         * to be re-decided if it ever lifts. */
        return tensor_same(a, b);
    case TY_STRUCT:
        /* Nominal and invariant in the type arguments, as assignable()'s
         * top-level arm: a List[G[int]] is not a List[G[str]]. */
        return a->sdecl == b->sdecl && type_invariant_eq(a->elem, b->elem) &&
               type_invariant_eq(a->key, b->key);
    case TY_ENUM:
    case TY_PROTOCOL:
    case TY_SUM:
        return a->sdecl == b->sdecl;
    case TY_ERRUNION:
        /* Same error decl (nominal — the synthesized sum is canonical by
         * sorted variant set) and invariantly equal ok halves. */
        return a->sdecl == b->sdecl && type_invariant_eq(a->elem, b->elem);
    case TY_FUNC: {
        /* Two function types match structurally: same arity, and each param +
         * the return invariantly equal, an `any` POSITION being a wildcard
         * (fn_position_eq): that is an unbound generic `(T) -> int`
         * substituted to `(any) -> int`, which a container of functions
         * (`fs: List[(T) -> int]`) must still accept the argument
         * that binds T. An opaque side (no sig) is a wildcard. */
        if (a->sig == NULL || b->sig == NULL) {
            return true;
        }
        if (a->sig->nparams != b->sig->nparams ||
            a->sig->mut_params != b->sig->mut_params ||
            tc_fx_cmp(a->sig) != tc_fx_cmp(b->sig)) {
            return false; /* `mut` positions and effects are invariant */
        }
        for (int i = 0; i < a->sig->nparams; i++) {
            if (!fn_position_eq(&a->sig->params[i], &b->sig->params[i])) {
                return false;
            }
        }
        return fn_position_eq(&a->sig->ret, &b->sig->ret);
    }
    default:
        return true; /* same scalar kind */
    }
}

/* Strict structural equality, for detecting whether the inference fixpoint
 * actually changed a task's inferred return type. Unlike type_invariant_eq,
 * TY_VAR and NULL are NOT wildcards: widening TY_ANY -> a type variable `T`
 * (a generic task's inferred return), or a container element gaining a type,
 * is a real change that must re-arm the fixpoint — a false "equal" would stop
 * it early with an under-resolved (still TY_ANY) signature. Missing a change is
 * unsound (stops early); reporting a spurious change only costs an extra round,
 * so the TY_FUNC pointer compare (below) is deliberately conservative.
 *
 * `refine` is deliberately NOT compared. A missed refinement can
 * only LOSE it, which is the permitted direction — a refined value widens to
 * its base — and the reverse is caught by assignable() in Pass 2. Contrast
 * type_invariant_eq, which DOES compare it: an element is invariant, so there
 * the same loss would be unsound. */
bool
type_same(const type_t *a, const type_t *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    if (a->kind != b->kind) {
        return false;
    }
    switch (a->kind) {
    case TY_LIST:
    case TY_SET:
    case TY_SHARED_SET:
    case TY_SHARED_LIST:
    case TY_OPTIONAL:
        return type_same(a->elem, b->elem);
    case TY_SHARED_DICT:
    case TY_SERVED_DICT:
        return type_same(a->key, b->key) && type_same(a->elem, b->elem);
    case TY_CHAN:
        return type_same(a->elem, b->elem) && type_same(a->key, b->key);
    case TY_TUPLE: {
        /* Strict: gaining/losing the position vector, or a position changing,
         * is a real change (re-arms the inference fixpoint). */
        if (a->nelems != b->nelems ||
            (a->elems == NULL) != (b->elems == NULL)) {
            return false;
        }
        if (a->elems == NULL || b->elems == NULL) {
            return type_same(a->elem, b->elem); /* both vector-less */
        }
        for (uint32_t i = 0; i < a->nelems; i++) {
            if (!type_same(a->elems[i], b->elems[i])) {
                return false;
            }
        }
        return type_same(a->elem, b->elem);
    }
    case TY_DICT:
        return type_same(a->key, b->key) && type_same(a->elem, b->elem);
    case TY_ARRAY:
        return tensor_same(a, b);
    case TY_STRUCT:
    case TY_ENUM:
    case TY_PROTOCOL:
    case TY_SUM:
    case TY_VAR:
        return a->sdecl == b->sdecl;
    case TY_ERRUNION:
        return a->sdecl == b->sdecl && type_same(a->elem, b->elem);
    case TY_FUNC:
        return a->sig == b->sig; /* conservative: differing sigs -> a round */
    default:
        return true; /* same scalar kind */
    }
}

/* One position (a parameter or the return) of two function signatures,
 * compared for assignable()'s TY_FUNC arm: INVARIANT, except an
 * `any` on either side stays the gradual wildcard it was under the former
 * variant rule. */
static bool
fn_position_eq(const type_t *a, const type_t *b)
{
    if (a->kind == TY_ANY || b->kind == TY_ANY) {
        return true;
    }
    return type_invariant_eq(a, b);
}

VELO_THREAD_LOCAL bool tc_fx_probing;

uint8_t
tc_fx_cmp(const struct sig_s *s)
{
    return tc_fx_probing ? 0 : s->effects;
}

/* @ref fn_sig_positions_eq (typecheck_internal.h). */
bool
fn_sig_positions_eq(const struct sig_s *a, const struct sig_s *b)
{
    if (a->nparams != b->nparams) {
        return false;
    }
    for (int i = 0; i < a->nparams; i++) {
        if (!fn_position_eq(&a->params[i], &b->params[i])) {
            return false;
        }
    }
    return fn_position_eq(&a->ret, &b->ret);
}

/* @ref errunion_holds_error (typecheck_internal.h). */
bool
errunion_holds_error(type_t from, type_t to)
{
    if (to.kind != TY_ERRUNION || to.sdecl == NULL) {
        return false;
    }
    if (from.kind == TY_STRUCT && from.sdecl != NULL) {
        return from.sdecl == to.sdecl || (to.sdecl->kind == VELO_AST_SUM_DECL &&
                                          struct_in_sum(to.sdecl, from.sdecl));
    }
    return from.kind == TY_SUM && from.sdecl == to.sdecl;
}

/* Is a value of type @p from usable where @p to is expected? List element types
 * are INVARIANT (exact match, or either side untyped): lists are mutable, so
 * aliasing a `List[int]` as a `List[float]` and then storing a float would
 * corrupt the int list — covariance is unsound. (Write a float literal for a
 * float list.) A single element store/append is separately allowed to widen an
 * int into a float slot, which is sound. */
bool
assignable(type_t from, type_t to)
{
    if (to.kind == TY_ANY) {
        return true; /* an `any` slot accepts any value */
    }
    if (from.kind == TY_ANY) {
        /* An `any` VALUE flows into a typed slot EXCEPT a struct-represented
         * one (struct / sum / protocol). Those are nullable pointer slots, and
         * the interpreters' de-box needs a struct slot to be provably
         * struct-or-None (None == a NULL pointer): a non-struct `any` slipped
         * in would read as a garbage/NULL struct pointer and could not be told
         * apart from None. Narrow the `any` at its source instead (e.g.
         * annotate `*args: T`). */
        return to.kind != TY_STRUCT && to.kind != TY_SUM &&
               to.kind != TY_PROTOCOL;
    }
    /* A bare type variable T is an OPAQUE type. The interpreters do NOT
     * monomorphize a generic body — it runs with the caller's concrete runtime
     * value — so T is effectively a runtime `any` with the same soundness
     * exposure: a CONCRETE value must not satisfy a caller-chosen T (else
     * `coerce[T](x: T) -> T: return 5` returns an int the caller reads as its
     * bound struct type — a garbage pointer deref), and a T-value must not flow
     * into a concrete slot. So a T-slot accepts only a same-T value, and a
     * T-value goes only into a same-T slot (an `any` slot is handled above).
     * Argument BINDING is unaffected: a param var unbound so far substitutes to
     * `any` before this check (check_call / the struct ctor), so `f[T](x: T)`
     * and `Box[T](x)` still INFER T from a concrete argument. */
    if (to.kind == TY_VAR) {
        return from.kind == TY_VAR && from.sdecl == to.sdecl;
    }
    if (from.kind == TY_VAR) {
        return false; /* to is concrete (not any/var): a T-value can't fit */
    }
    /* REFINEMENTS ARE ONE-DIRECTIONAL.
     *
     * A refined value IS a value of its base — every `Pos` genuinely is an int
     * — so it flows OUT freely and the check below never sees it. What must be
     * refused is the way IN: a plain `int` does not satisfy a `Pos` slot, or
     * the predicate would be a suggestion. `Pos.of(n)` and `case Pos as p:`
     * (slices 3 and 2) are the ways in.
     *
     * NOMINAL, not structural: two refinements over the same base are distinct,
     * so the DECLS must match, not merely "both refined". Placed after the
     * any/var arms because those answer about slots this rule has nothing to
     * say about, and before the kind check because it is a NARROWER question
     * than "are these the same kind" — Pos and int are the same kind by
     * construction.
     *
     * The ERASURE is exactly this asymmetry: nothing below this point, and
     * nothing in either backend, can tell a refined int from an int. */
    if (to.refine != NULL && from.refine != to.refine) {
        return false;
    }
    /* `T | None` (docs/optional-design.md DEC-OPT-5): None and a T wrap in;
     * an optional flows only into an optional of the same payload (its
     * representation is the payload's: no int -> float widening across
     * the wrap), and never OUT to a bare T: a read proved present is typed T
     * by the checker (the `present` flow fact), so it never reaches here as
     * an optional. */
    if (to.kind == TY_OPTIONAL) {
        if (from.kind == TY_NONE) {
            return true;
        }
        if (to.elem == NULL) {
            return false;
        }
        if (from.kind == TY_OPTIONAL) {
            return from.elem != NULL && from.elem->kind == to.elem->kind &&
                   assignable(*from.elem, *to.elem);
        }
        return assignable(from, *to.elem);
    }
    if (from.kind == TY_OPTIONAL) {
        /* into an error union whose ok half is that optional (`return
         * f()!` in a `T | None ! E` task); never out to a bare T */
        return to.kind == TY_ERRUNION && to.elem != NULL &&
               assignable(from, *to.elem);
    }
    if (from.kind == TY_LIST && to.kind == TY_LIST) {
        return type_invariant_eq(from.elem, to.elem); /* invariant (mutable) */
    }
    if (from.kind == TY_DICT && to.kind == TY_DICT) {
        return type_invariant_eq(from.key, to.key) &&
               type_invariant_eq(from.elem, to.elem);
    }
    if (from.kind == TY_SET && to.kind == TY_SET) {
        return type_invariant_eq(from.elem, to.elem);
    }
    if (from.kind == to.kind && tc_kind_is_shared(from.kind)) {
        return type_invariant_eq(from.key, to.key) &&
               type_invariant_eq(from.elem, to.elem);
    }
    if (from.kind == TY_CHAN && to.kind == TY_CHAN) {
        return chan_request_shape_agrees(&from, &to) &&
               type_invariant_eq(from.elem, to.elem) &&
               type_invariant_eq(from.key, to.key);
    }
    if (from.kind == TY_TUPLE && to.kind == TY_TUPLE) {
        /* Invariant per position, and the arity is part of the type. An
         * untyped side (no vector — error recovery) is a wildcard. */
        if (from.elems == NULL || to.elems == NULL) {
            return type_invariant_eq(from.elem, to.elem);
        }
        if (from.nelems != to.nelems) {
            return false;
        }
        for (uint32_t i = 0; i < from.nelems; i++) {
            if (!type_invariant_eq(from.elems[i], to.elems[i])) {
                return false;
            }
        }
        return true;
    }
    if (from.kind == TY_RANGE && to.kind == TY_RANGE) {
        return true; /* a range has no element parameter (always int) */
    }
    if (from.kind == TY_ARRAY && to.kind == TY_ARRAY) {
        /* ONE-DIRECTIONAL, FIXED -> DYNAMIC (ruled 2026-08-29). `Array[F32, 8]`
         * assigns into `Array[F32]`; the reverse does not, and there is no
         * FORMAT widening at all — F32 -> F64 would have to COPY, and a silent
         * copy of a block is exactly the cost this type exists to make visible.
         * The rule and the argument for its asymmetry live on tensor_widens_to;
         * what belongs here is only that this is where a shape decides an
         * assignment.
         *
         * T4 GENERALISES THE RULE WITHOUT CHANGING ITS SHAPE: extents are
         * compared per axis over the whole rank, so `Tensor[F32, [2, 4]]` does
         * not assign to `Tensor[F32, [4, 2]]` and rank never widens.
         * `Array[F32, 8]` and `Tensor[F32, [8]]` pass not because a relation
         * was added but because they are the SAME descriptor.
         *
         * IDENTITY IS UNTOUCHED. type_invariant_eq and type_same still call
         * tensor_same, so an element position stays invariant and the
         * inference fixpoint still sees a shape change as a change. This is
         * assignability and nothing else. */
        if (type_has_dim_var(&to)) {
            /* A SIGNATURE'S SYMBOLIC SHAPE. A dimension
             * variable stands for whatever extent the argument brings, so it
             * matches any of them HERE — and the extent it actually takes is
             * decided once, by resolve_value_gargs, which is the only thing
             * that can see every occurrence at once and is therefore the only
             * thing that can report `K is 4 from 'a' but 3 from 'b'`. The
             * literal axes of a MIXED shape (`Tensor[F32, [M, 3]]`) are still
             * compared here, so a wrong constant is caught by the ordinary
             * argument message.
             *
             * SOUND ONLY BECAUSE A SYMBOLIC EXTENT CANNOT ESCAPE THE FRONT
             * END: it exists in a generic task's signature types and nowhere
             * else (shape_extent mints one only under dimvar_scope), and
             * monomorphization erases every one of them. */
            if (from.dtype != to.dtype || from.ndim != to.ndim ||
                from.device != to.device) {
                return false;
            }
            for (uint8_t i = 0; i < to.ndim; i++) {
                if (!VELO_LT_DIM_IS_VAR(to.dims[i]) &&
                    from.dims[i] != to.dims[i]) {
                    return false;
                }
            }
            return true;
        }
        return tensor_widens_to(&from, &to);
    }
    if (from.kind == TY_STRUCT && to.kind == TY_STRUCT) {
        /* Nominal + invariant in the type arguments (a Box[int] is not a
         * Box[str]); an untyped `Box` (NULL args) or a type variable matches.
         */
        return from.sdecl == to.sdecl &&
               type_invariant_eq(from.elem, to.elem) &&
               type_invariant_eq(from.key, to.key);
    }
    if (from.kind == TY_ENUM && to.kind == TY_ENUM) {
        return from.sdecl == to.sdecl; /* the same enum only */
    }
    /* A protocol slot accepts any struct that structurally satisfies it (has
     * matching methods), the same protocol, or None (nullable). */
    if (to.kind == TY_PROTOCOL) {
        if (from.kind == TY_PROTOCOL) {
            return from.sdecl == to.sdecl;
        }
        if (from.kind == TY_STRUCT) {
            return struct_satisfies_protocol(from.sdecl, to.sdecl);
        }
        if (from.kind == TY_SUM) {
            return sum_satisfies_protocol(from.sdecl, to.sdecl);
        }
        return from.kind == TY_NONE;
    }
    /* An error-union slot accepts the SAME union (nominal error decl +
     * invariant ok half), a value of its OK type, or one of its errors: a
     * stored result (`xs: List[int ! Down] = [1, Down("x")]`). A `return`
     * refuses the error (errunion_holds_error): a task fails with `fail`
     * (docs/lang/error-model.md). */
    if (to.kind == TY_ERRUNION) {
        if (from.kind == TY_ERRUNION) {
            return from.sdecl == to.sdecl &&
                   type_invariant_eq(from.elem, to.elem);
        }
        return assignable(from, deref_or_any(to.elem)) ||
               errunion_holds_error(from, to);
    }
    if (from.kind == TY_ERRUNION) {
        return false; /* a union never narrows implicitly; use match / `!` */
    }
    /* A sum slot accepts one of its variant structs (nominal membership), the
     * same sum, or None (nullable, like any struct reference). */
    if (to.kind == TY_SUM) {
        if (from.kind == TY_SUM) {
            return from.sdecl == to.sdecl;
        }
        if (from.kind == TY_STRUCT) {
            return struct_in_sum(to.sdecl, from.sdecl);
        }
        return from.kind == TY_NONE;
    }
    /* A struct reference is nullable (Python-like): None fits any struct slot —
     * field, param, return, or local — so recursive structs can terminate
     * (`next: Node` = None). Reading a field of a None is a runtime error, and
     * `n == None` is the guard. */
    if (from.kind == TY_NONE && to.kind == TY_STRUCT) {
        return true;
    }
    if (from.kind == TY_FUNC && to.kind == TY_FUNC) {
        /* Same arity, and every param and the return INVARIANTLY equal.
         *
         * The textbook rule (contravariant params, covariant return) is sound
         * only when a widening is free at run time, and here it is not: an
         * int and a float are different bits. MEASURED: `f: (int) -> float =
         * dbl` with `dbl(x: int) -> int` printed `1.5e-323` on the VM (the
         * int result read as a double), and native had to decline the store
         * (the slot rule). Calling through the slot reaches the function
         * WITHOUT a conversion, so nothing can widen the value on the way —
         * the same reason a container element is invariant. A widening
         * that wants an adapter is spelled as one: a lambda that converts.
         *
         * A function type with NO signature is not writable: the
         * opaque `Func` that spelled one is RESERVED-ONLY (DEC-567-5), and
         * the only other producer is a lambda / function type over
         * TC_MAX_PARAMS, which has already failed the check. Its former
         * "gradual escape" (an opaque value fits any typed slot) is retired: a
         * sig-less type fits only another sig-less one. An `any` POSITION
         * inside a signature stays a wildcard (fn_position_eq) -- that is how
         * an unbound generic `(T) -> T` parameter, substituted to `(any) ->
         * any`, admits the argument that binds T. */
        if (from.sig == NULL || to.sig == NULL) {
            return from.sig == to.sig;
        }
        if (from.sig->nparams != to.sig->nparams) {
            return false;
        }
        /* A `mut` parameter is part of the type (DEC-802-8
         * (a)): a function that may mutate its argument never fits a slot
         * whose callers pass it immutable values -- the call through the
         * slot would not see the `mut` (door D3f). CONTRAVARIANT, unlike
         * the positions' types: a function that promises not to mutate
         * fits a `(mut T)` slot (the caller then hands over only values it
         * may mutate, which a read-only callee does not mind). */
        if ((from.sig->mut_params & ~to.sig->mut_params) != 0) {
            return false;
        }
        /* The EFFECT SET widens (DEC-FX-3): pure <= {parks} <= {parks,
         * mutates}, so a pure function fits an effectful slot and never the
         * reverse. A slot whose type omits an effect is a promise every
         * caller through it relies on (a dunder's no-suspend rule, the
         * read-only rule). */
        if ((tc_fx_cmp(from.sig) & ~tc_fx_cmp(to.sig)) != 0) {
            return false;
        }
        for (int i = 0; i < from.sig->nparams; i++) {
            if (!fn_position_eq(&from.sig->params[i], &to.sig->params[i])) {
                return false;
            }
        }
        return fn_position_eq(&from.sig->ret, &to.sig->ret);
    }
    return kind_assignable(from.kind, to.kind);
}

bool
tc_is_size_literal(const velo_ast_node_t *e)
{
    unsigned shift = 0;
    return e != NULL && e->kind == VELO_AST_INT && e->text != NULL &&
           velo_lang_size_suffix_shift(e->text, e->text_len, &shift) > 0;
}

bool
tc_memory_budget_ok(int64_t bytes)
{
    return bytes == 0 || bytes >= VELO_MEMORY_BUDGET_FLOOR;
}

/* A deadline literal's value in ms: a duration (`50ms`), an int, or a `-`
 * or a `-`/`+` of either; false for anything else (a computed value). */
static bool
deadline_literal_ms(const velo_ast_node_t *e, int64_t *ms)
{
    if (e != NULL && e->kind == VELO_AST_UNARY &&
        (e->op == VELO_TOK_MINUS || e->op == VELO_TOK_PLUS)) {
        int64_t inner = 0;
        if (!deadline_literal_ms(e->a, &inner)) {
            return false;
        }
        *ms = e->op == VELO_TOK_MINUS ? -inner : inner;
        return true;
    }
    if (e == NULL || e->text == NULL) {
        return false;
    }
    if (e->kind == VELO_AST_DURATION) {
        return velo_lang_parse_duration_ms(e->text, e->text_len, ms);
    }
    return e->kind == VELO_AST_INT && !tc_is_size_literal(e) &&
           velo_lang_parse_int_literal(e->text, e->text_len, ms);
}

void
tc_check_domain_deadline_literal(tc_t *tc, const velo_ast_node_t *deadline)
{
    int64_t ms = 0;
    if (tc->failed || !deadline_literal_ms(deadline, &ms)) {
        return; /* a computed deadline keeps its run-time fault */
    }
    if (ms < 1 || ms > (int64_t)UINT32_MAX) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, deadline,
                "%s, got a literal of %lld ms",
                velo_lang_fault_text(VELO_LANG_FAULT_DOMAIN_DEADLINE_RANGE),
                (long long)ms);
    }
}

void
tc_refuse_size_as_duration(tc_t *tc, const velo_ast_node_t *e, const char *what)
{
    /* Through a sign (`-4KB`, `+4KB`): a parenthesis leaves no node. */
    while (e != NULL && e->kind == VELO_AST_UNARY &&
           (e->op == VELO_TOK_MINUS || e->op == VELO_TOK_PLUS)) {
        e = e->a;
    }
    if (tc->failed || !tc_is_size_literal(e)) {
        return;
    }
    tc_fail(tc, VELO_ERROR_LANG_TYPE, e,
            "%s takes a duration, got the size %.*s: a size literal is an "
            "int of bytes, never milliseconds",
            what, (int)e->text_len, e->text);
}

void
tc_check_timeout(tc_t *tc, const velo_ast_node_t *kw,
                 const velo_ast_node_t *callee)
{
    type_t td = check_expr(tc, kw->a);
    if (kw->a->kind == VELO_AST_NONE) {
        return;
    }
    tc_refuse_size_as_duration(tc, kw->a, "timeout=");
    bool opt_int =
        td.kind == TY_OPTIONAL && td.elem != NULL && td.elem->kind == TY_INT;
    if (!tc->failed && td.kind != TY_ANY && td.kind != TY_INT && !opt_int) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, kw,
                "%.*s() timeout requires a duration, an int | None or the "
                "literal None, got %s",
                (int)callee->text_len, callee->text, tn(td));
    }
}

/* The `@positive[...]` names of @p task, calling @p fn(meta arg) for each
 * until it returns false. */
static bool
positive_each_name(const velo_ast_node_t *task,
                   bool (*fn)(const velo_ast_node_t *arg, void *ctx), void *ctx)
{
    for (size_t i = 0; i < task->metas.count; i++) {
        const velo_ast_node_t *meta = task->metas.items[i];
        if (meta->text_len != 8 || strncmp(meta->text, "positive", 8) != 0) {
            continue;
        }
        for (size_t k = 0; k < meta->items.count; k++) {
            if (!fn(meta->items.items[k], ctx)) {
                return false;
            }
        }
    }
    return true;
}

typedef struct {
    tc_t *tc;
    const velo_ast_node_t *task;
    const velo_bind_result_t *res; /* NULL when validating the declaration */
} positive_ctx_t;

/* Index of @p task's parameter named by @p arg, or -1. */
static int
positive_param_index(const velo_ast_node_t *task, const velo_ast_node_t *arg)
{
    if (arg->kind != VELO_AST_IDENT) {
        return -1;
    }
    for (size_t i = 0; i < task->items.count; i++) {
        const velo_ast_node_t *p = task->items.items[i];
        if (p->kind == VELO_AST_PARAM && p->text_len == arg->text_len &&
            strncmp(p->text, arg->text, p->text_len) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static bool
positive_check_name(const velo_ast_node_t *arg, void *vctx)
{
    positive_ctx_t *c = vctx;
    int i = positive_param_index(c->task, arg);
    if (c->res == NULL) {
        if (i < 0) {
            uint32_t nl = 0;
            const char *nm = decl_name(c->task, &nl);
            tc_fail(c->tc, VELO_ERROR_LANG_TYPE, arg,
                    "'@positive' names '%.*s', which is not a parameter of "
                    "task '%.*s'",
                    (int)(arg->kind == VELO_AST_IDENT ? arg->text_len : 0),
                    arg->kind == VELO_AST_IDENT ? arg->text : "", (int)nl, nm);
        }
        return i >= 0;
    }
    if (i < 0 || i >= c->res->nfixed) {
        return true; /* refused at the declaration */
    }
    const velo_ast_node_t *p = c->task->items.items[i];
    const velo_ast_node_t *v = c->res->fixed[i];
    int64_t ms = 0;
    if (v == NULL || v == p->b || !deadline_literal_ms(v, &ms) || ms >= 1) {
        return true; /* absent, computed, or positive */
    }
    uint32_t nl = 0;
    const char *nm = decl_name(c->task, &nl);
    tc_fail(c->tc, VELO_ERROR_LANG_TYPE, v,
            "'%.*s' of '%.*s' must be positive (the run time faults on it), "
            "got the literal %lld",
            (int)p->text_len, p->text, (int)nl, nm, (long long)ms);
    return false;
}

void
tc_check_positive_decl(tc_t *tc, const velo_ast_node_t *task)
{
    positive_ctx_t c = {tc, task, NULL};
    positive_each_name(task, positive_check_name, &c);
}

void
tc_check_positive_args(tc_t *tc, const velo_ast_node_t *task,
                       const velo_bind_result_t *res)
{
    if (tc->failed || task->metas.count == 0) {
        return;
    }
    positive_ctx_t c = {tc, task, res};
    positive_each_name(task, positive_check_name, &c);
}

void
tc_check_domain_memory(tc_t *tc, velo_ast_node_t *with)
{
    const velo_ast_node_t *m = NULL;
    for (size_t i = 0; i < with->items.count; i++) {
        const velo_ast_node_t *it = with->items.items[i];
        if (it->kind == VELO_AST_KWARG) {
            continue; /* the `session=` */
        }
        if (m != NULL) {
            tc_fail(tc, VELO_ERROR_LANG_TYPE, it, "Domain takes one 'memory='");
            return;
        }
        m = it;
    }
    if (m == NULL) {
        return;
    }
    type_t t = check_expr(tc, m);
    if (tc->failed) {
        return;
    }
    if (m->kind == VELO_AST_DURATION) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                "Domain's 'memory' takes a size in bytes, got the duration "
                "%.*s",
                (int)m->text_len, m->text);
        return;
    }
    /* A literal, as `isolate=` is: the budget is a property of the code. */
    int64_t bytes = 0;
    if (t.kind != TY_INT || m->kind != VELO_AST_INT || m->text == NULL ||
        !velo_lang_parse_int_literal(m->text, m->text_len, &bytes)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                "Domain's 'memory' takes a size literal (64MB) or 0");
        return;
    }
    if (!tc_memory_budget_ok(bytes)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, m,
                "Domain's memory budget %.*s is below the 1MB floor (0 is "
                "unbounded)",
                (int)m->text_len, m->text);
        return;
    }
    with->ival = bytes;
}

/* The `os` module's `Session` struct (os.velo), by its declaring module: the
 * stdlib's `<os>` path, which no user file can take. */
static bool
type_is_os_session(const tc_t *tc, type_t t)
{
    const velo_ast_node_t *d = t.sdecl;
    if (t.kind != TY_STRUCT || d == NULL || d->text_len != 7 ||
        memcmp(d->text, "Session", 7) != 0) {
        return false;
    }
    const char *p = module_path(tc, d->mod_id);
    return p != NULL && strcmp(p, "<os>") == 0;
}

void
tc_check_domain_session(tc_t *tc, velo_ast_node_t *with)
{
    velo_ast_node_t *kw = (velo_ast_node_t *)velo_ast_with_session(with);
    if (kw == NULL || kw->a == NULL) {
        return;
    }
    /* Rewritten already (a re-check): the value is the read's base. */
    velo_ast_node_t *value = kw->flag ? kw->a->a : kw->a;
    const size_t armed = tc->narmed;
    type_t t = check_expr(tc, value);
    if (tc->failed) {
        return;
    }
    if (!type_is_os_session(tc, t)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, value,
                "Domain's 'session' takes an os.Session, got %s%s", tn(t),
                t.kind == TY_STRUCT ? " (a struct not from `os`)" : "");
        return;
    }
    if (!kw->flag) {
        velo_ast_node_t *id = derive_named(VELO_AST_ATTR, value, "_id", 3);
        if (id == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, value, "out of memory");
            return;
        }
        id->a = value;
        id->derived = true; /* the checker's read of os's private field */
        kw->a = id;
        kw->flag = true;
    }
    /* The read takes its base armed: the value is walked once. */
    tc_arm_checked_arg(tc, value, t);
    (void)check_expr(tc, kw->a);
    tc->narmed = armed;
}
