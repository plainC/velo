/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_decl.c
 * @brief Generic monomorphization.
 *
 * Front-end MONOMORPHIZATION: name mangling, cloning a generic task/struct once
 * per concrete instantiation, retargeting calls and struct-instance uses at
 * their clone, and dropping the now-unreachable generic originals, `@macro`
 * tasks and unused refinement constructors. The declaration checks are in
 * typecheck_decl_extern.c, typecheck_decl_task.c and typecheck_decl_struct.c
 * (seam: typecheck_decl_internal.h). See typecheck.c's own top-of-file doc for
 * the two-pass checker these files are satellites of.
 */

#include "velo/lang/typecheck_decl.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/mangle.h" /* the joint a mono clone's name is built on */
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h" /* tc_kind_is_shared */

/* ---- MONOMORPHIZATION ----------------------------------------------------
 *
 * A generic task's body is checked ONCE PER INSTANTIATION, against its OWN copy
 * of the tree. That is the whole of it, and everything else follows:
 *
 *   - `@typeof(x)` inside a generic body works, because inside a clone `x` IS
 * an int. Compile-time specialisation is not a feature bolted on here; it is
 *     what checking a concrete body means.
 *   - a node carries ONE `rtype` and ONE `aux`, so two instantiations cannot
 *     record their answers on the same node — which is exactly why the body
 * must be cloned rather than re-walked. A generic STRUCT that defines methods
 * is cloned the same way, for the same reason (its method bodies are its
 * `T`-carrying code); a methodless generic struct is not — its fields project
 * per instance through the recorded type's elem/key, which the backends
 * already lower.
 *   - the backends need NO changes: after this pass the program holds only
 *     CONCRETE tasks, so their own monomorphization simply finds no generics.
 */

/* Append to a fixed buffer, REPORTING truncation instead of pretending. What
 * this replaces used snprintf's return — the length it WOULD have written — as
 * though it were the length written, and memcpy'd past the buffer. */
static size_t
name_append(char *buf, size_t cap, size_t len, const char *src, size_t n,
            bool *cut)
{
    for (size_t i = 0; i < n; i++) {
        if (len + 1 >= cap) {
            *cut = true;
            return len;
        }
        buf[len++] = src[i];
    }
    buf[len] = '\0';
    return len;
}

/* The generic family's joint, which precedes every nested type argument. */
static size_t
nest_joint(char *buf, size_t cap, size_t len, bool *cut)
{
    return name_append(buf, cap, len, VELO_MANGLE_JOINT_GENERIC,
                       VELO_MANGLE_JOINT_GENERIC_LEN, cut);
}

/* A variable-arity head's argument COUNT, as its own joint-delimited token of
 * digits only: no type name starts with a digit, so the count is never read
 * as a type, and the arguments that follow cannot re-parse. */
static size_t
nest_count(char *buf, size_t cap, size_t len, uint32_t n, bool *cut)
{
    char num[16];
    int w = snprintf(num, sizeof num, "%u", (unsigned)n);
    if (w <= 0 || (size_t)w >= sizeof num) {
        *cut = true;
        return len;
    }
    len = nest_joint(buf, cap, len, cut);
    return name_append(buf, cap, len, num, (size_t)w, cut);
}

/* A type, as a C-identifier-safe token: `int`, `List___G___int`,
 * `Dict___G___str___G___int`, `Point`. This is what makes the clone's name a
 * name a backend can emit.
 *
 * INJECTIVE BY CONSTRUCTION, read as prefix notation: a head token, then each
 * of its arguments behind the generic joint. A head's arity is fixed by the
 * head itself (a builtin's, or a nominal's declaration, which its possibly
 * module-qualified name determines), except Tuple / Func / Chan, which write
 * their count first (nest_count). Every builtin head is a reserved type name
 * and no source name holds the joint's run, so no user name forges a nested
 * spelling: `Box[int]` is `Box___G___int`, a struct `Box_int` stays
 * `Box_int`. */
static void
mangle_type(const tc_t *tc, type_t t, char *buf, size_t cap, size_t *len,
            bool *cut)
{
    /* A function type is spelled by its SHAPE: `Func`, the parameter count,
     * each parameter, then the return. An opaque `Func` has no honest name. */
    if (t.kind == TY_FUNC) {
        *len = name_append(buf, cap, *len, "Func", 4, cut);
        if (t.sig == NULL) {
            *cut = true;
            return;
        }
        *len = nest_count(buf, cap, *len, (uint32_t)t.sig->nparams, cut);
        for (int i = 0; i < t.sig->nparams; i++) {
            *len = nest_joint(buf, cap, *len, cut);
            mangle_type(tc, t.sig->params[i], buf, cap, len, cut);
        }
        *len = nest_joint(buf, cap, *len, cut);
        mangle_type(tc, t.sig->ret, buf, cap, len, cut);
        return;
    }
    /* `T | None` is spelled `Opt` then its payload, so `pick[int | None]`
     * and `pick[int]` stay two symbols. */
    if (t.kind == TY_OPTIONAL) {
        *len = name_append(buf, cap, *len, "Opt", 3, cut);
        if (t.elem == NULL) {
            *cut = true;
            return;
        }
        *len = nest_joint(buf, cap, *len, cut);
        mangle_type(tc, *t.elem, buf, cap, len, cut);
        return;
    }
    /* A REFINEMENT mangles as its own (module-qualified) NAME, whole:
     * the clone key counts the refinement, so `ident[int]` and
     * `ident[Pos]` are two bodies and need two symbols. The name alone, as
     * type_to_annotation spells it -- no element arguments follow. */
    if (t.refine != NULL) {
        const char *rmod = NULL;
        uint32_t rmodlen = 0;
        if (mod_qualifier_c(tc, t.refine->mod_id, &rmod, &rmodlen)) {
            *len = name_append(buf, cap, *len, rmod, rmodlen, cut);
            *len = name_append(buf, cap, *len, VELO_MANGLE_JOINT_MODULE,
                               VELO_MANGLE_JOINT_MODULE_LEN, cut);
        }
        *len = name_append(buf, cap, *len, t.refine->text, t.refine->text_len,
                           cut);
        return;
    }
    uint32_t nlen = 0;
    const char *name = ty_spelling(t, &nlen);
    /* `shared Dict` spells `Dict`: the clone name keeps the qualifier, so
     * `f[Dict[int, int]]` and `f[shared Dict[int, int]]` stay two symbols. */
    if (tc_kind_is_shared(t.kind)) {
        name = t.kind == TY_SHARED_DICT  ? "SharedDict"
               : t.kind == TY_SHARED_SET ? "SharedSet"
                                         : "SharedList";
        nlen = (uint32_t)strlen(name);
    } else if (t.kind == TY_SERVED_DICT) {
        name = "ServedDict";
        nlen = (uint32_t)strlen(name);
    }
    if (name == NULL) {
        /* No spelling at all (a future, `any`): there is no honest name to give
         * this clone, and inventing a shared one is what the bug above was. */
        *cut = true;
        return;
    }
    /* A nominal in a NON-MAIN module carries its module qualifier, so two
     * modules' same-named args (Box[a.Point] / Box[b.Point]) mangle to DISTINCT
     * clone names instead of colliding on the specialized-name check. The front
     * end's twin of slice 2g's codegen suffix, using the SAME module joint. */
    if ((t.kind == TY_STRUCT || t.kind == TY_ENUM || t.kind == TY_PROTOCOL ||
         t.kind == TY_SUM) &&
        t.sdecl != NULL) {
        const char *mod = NULL;
        uint32_t modlen = 0;
        /* A clone's own name already carries its module (mono_base_name). */
        if (!t.sdecl->mono_clone &&
            mod_qualifier_c(tc, t.sdecl->mod_id, &mod, &modlen)) {
            *len = name_append(buf, cap, *len, mod, modlen, cut);
            *len = name_append(buf, cap, *len, VELO_MANGLE_JOINT_MODULE,
                               VELO_MANGLE_JOINT_MODULE_LEN, cut);
        }
    }
    for (uint32_t i = 0; i < nlen; i++) {
        if (*len + 1 >= cap) {
            *cut = true;
            break;
        }
        buf[(*len)++] = name[i];
    }
    /* A tuple mangles its arity and EVERY position: `Tuple[int, str]` ->
     * `Tuple___G___2___G___int___G___str`. The uniform-elem path below would
     * collapse every arity of `Tuple[int, ...]` onto one clone name. */
    if (t.kind == TY_TUPLE && t.elems != NULL) {
        *len = nest_count(buf, cap, *len, t.nelems, cut);
        for (uint32_t i = 0; i < t.nelems; i++) {
            *len = nest_joint(buf, cap, *len, cut);
            if (t.elems[i] != NULL) {
                mangle_type(tc, *t.elems[i], buf, cap, len, cut);
            } else {
                *cut = true; /* an untyped position has no honest name */
            }
        }
        return;
    }
    const type_t *args[2] = {NULL, NULL};
    int nargs = 0;
    if (t.kind == TY_DICT || t.kind == TY_SHARED_DICT ||
        t.kind == TY_SERVED_DICT) {
        args[nargs++] = t.key;
        args[nargs++] = t.elem;
    } else {
        if ((t.kind == TY_STRUCT || t.kind == TY_CHAN) && t.key != NULL) {
            /* A second argument (a request channel's REPLY type): `Chan[int]`
             * and `Chan[int, int]` are distinct types and must specialize
             * to distinct names. Both slots go in, so a missing first one
             * cuts below instead of shifting the second into its place. */
            args[nargs++] = t.elem;
            args[nargs++] = t.key;
        } else if (t.elem != NULL) {
            args[nargs++] = t.elem;
        }
    }
    if (t.kind == TY_CHAN) {
        /* `Chan[int]` and the request channel `Chan[int, int]` share a head,
         * so the count says which. */
        *len = nest_count(buf, cap, *len, (uint32_t)nargs, cut);
    }
    for (int i = 0; i < nargs; i++) {
        *len = nest_joint(buf, cap, *len, cut);
        if (args[i] != NULL) {
            mangle_type(tc, *args[i], buf, cap, len, cut);
        } else {
            *cut = true; /* an untyped argument has no honest name */
        }
    }
}

/* ONE generic ARGUMENT, as a C-identifier-safe token — the mangle half of
 * garg_same, and the only place a value's spelling exists.
 *
 * A VALUE spells as `n<digits>`, with `m` for a negative sign (`n8`, `nm3`):
 * a leading letter keeps every joint-delimited run a valid identifier
 * fragment, and the digits are the FOLDED value, which is what makes
 * `f[4 + 4]` and `f[8]` mangle — and therefore clone — the same. A user type
 * that happens to spell `n8` collides, and make_clone's existing
 * two-instantiations-one-name guard REPORTS that rather than letting two
 * bodies share a symbol. */
static void
mangle_garg(const tc_t *tc, const tc_garg_t *g, char *buf, size_t cap,
            size_t *len, bool *cut)
{
    if (!g->is_value) {
        mangle_type(tc, g->ty, buf, cap, len, cut);
        return;
    }
    char num[24];
    /* INT64_MIN has no positive counterpart, so the digits come from the
     * UNSIGNED magnitude rather than from negating the value. */
    uint64_t mag = g->val < 0 ? ~(uint64_t)g->val + 1u : (uint64_t)g->val;
    int nn = snprintf(num, sizeof num, "n%s%llu", g->val < 0 ? "m" : "",
                      (unsigned long long)mag);
    if (nn < 0 || (size_t)nn >= sizeof num) {
        *cut = true;
        return;
    }
    *len = name_append(buf, cap, *len, num, (size_t)nn, cut);
}

/* Substitute the generic parameters out of a CLONE: every annotation naming `T`
 * becomes the annotation for the type this instantiation binds it to, and every
 * expression IDENT naming a const-generic value parameter `N` becomes the INT
 * LITERAL this instantiation binds it to. After this the clone has no generic
 * parameters left — it is an ordinary concrete task, and it CHECKS like one.
 *
 * THE VALUE SPLICE IS SOUND ONLY BECAUSE THE NAME IS RESERVED. Nothing in the
 * task may re-bind `N` (check_value_tparam_name_free refuses the whole class
 * on the generic declaration, before any clone exists), so every IDENT
 * spelling it is a READ of the parameter and the literal cannot land on some
 * other variable's use. The literal itself captures nothing — it is a leaf. */
static bool
subst_tparams(tc_t *tc, velo_ast_node_t *n, const velo_ast_node_t *tparams,
              const tc_garg_t *tuple, int ntuple)
{
    if (n == NULL) {
        return true;
    }
    /* A VALUE parameter's name, as an expression IDENT — or, since T4b, as the
     * bare VELO_AST_TYPE an `Array[F32, N]` bracket parses its extent into. The
     * two are ONE arm because they are one thing: a dimension is a value, and
     * which node kind the parser produced for it is an accident of whether the
     * spelling could have begun a type. Splicing the literal over the TYPE node
     * is what makes the clone's shape concrete — without it the clone's
     * signature still says `Array[F32, N]`, build_task_sig re-resolves it with
     * no dimvar_scope, and the phase's own refusal fires on generated code. */
    if ((n->kind == VELO_AST_IDENT ||
         (n->kind == VELO_AST_TYPE && n->items.count == 0 && n->a == NULL)) &&
        n->text != NULL) {
        for (int k = 0; k < ntuple && k < (int)tparams->items.count; k++) {
            const velo_ast_node_t *tv = tparams->items.items[k];
            if (!tuple[k].is_value || tv->text_len != n->text_len ||
                memcmp(tv->text, n->text, n->text_len) != 0) {
                continue;
            }
            char lit[24];
            int nn = snprintf(lit, sizeof lit, "%lld", (long long)tuple[k].val);
            if (nn < 0 || (size_t)nn >= sizeof lit) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                        "const-generic value does not spell as a literal");
                return false;
            }
            /* The lexeme exists in NO source file, so the PROGRAM owns it —
             * the same pool a `@typename` expansion's string comes from. A
             * NEGATIVE value spells as a unary minus applied to a literal in
             * source, but the lexer never sees this one: the INT node's text
             * is parsed by velo_lang_parse_int_literal, which accepts the
             * sign, so one node is enough and the tree stays a leaf. */
            const char *owned = velo_ast_own_text(
                (velo_ast_node_t *)tc->program, lit, (size_t)nn);
            if (owned == NULL) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
                return false;
            }
            n->kind = VELO_AST_INT;
            n->text = owned;
            n->text_len = (uint32_t)nn;
            return true;
        }
    }
    if (n->kind == VELO_AST_TYPE && n->text != NULL) {
        for (int k = 0; k < ntuple && k < (int)tparams->items.count; k++) {
            const velo_ast_node_t *tv = tparams->items.items[k];
            if (tuple[k].is_value || tv->text_len != n->text_len ||
                memcmp(tv->text, n->text, n->text_len) != 0) {
                continue;
            }
            velo_ast_node_t *spelled =
                type_to_annotation(tc, tuple[k].ty, n->line, n->col);
            if (spelled == NULL) {
                tc_fail(tc, VELO_ERROR_LANG_TYPE, n,
                        "'%s' has no spelling as an annotation, so '%.*s' "
                        "cannot be instantiated with it",
                        tn(tuple[k].ty), (int)tv->text_len, tv->text);
                return false;
            }
            /* In place, whole — kind included: a function type is spelled by
             * its SHAPE, not a name (see meta_spell_type, which learned this
             * the hard way). The replacement is TOTAL: aux/op/flag come from
             * the spelled node too, so nothing of the `T` annotation leaks
             * into the clone's — a half-replaced node is the kind of drift
             * that surfaces two passes later, in whichever walk reads the
             * field the swap forgot. */
            for (size_t i = 0; i < n->items.count; i++) {
                velo_ast_free(n->items.items[i]);
            }
            free((void *)n->items.items);
            velo_ast_free(n->a);
            n->kind = spelled->kind;
            n->text = spelled->text;
            n->text_len = spelled->text_len;
            n->items = spelled->items;
            n->a = spelled->a;
            n->aux = spelled->aux;
            n->ival = spelled->ival; /* a function type's effects */
            n->op = spelled->op;
            n->flag = spelled->flag;
            n->tparam_spelled = true;
            spelled->items = (velo_ast_list_t){0};
            spelled->a = NULL;
            free(spelled);
            return true; /* the substituted annotation is already concrete */
        }
    }
    if (velo_ast_is_chain(n)) {
        /* A flat operator chain: its children in a loop. */
        const velo_ast_node_t **kids = NULL;
        size_t nk = 0;
        if (!velo_ast_chain_children(n, &kids, &nk)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
            return false;
        }
        bool ok = true;
        for (size_t i = 0; i < nk && ok; i++) {
            /* The walk edits a child in place, hence the cast the recursion
             * below makes through its own (non-const) parameter. */
            ok = subst_tparams(tc, (velo_ast_node_t *)kids[i], tparams, tuple,
                               ntuple);
        }
        free((void *)kids);
        return ok;
    }
    if (!subst_tparams(tc, n->a, tparams, tuple, ntuple) ||
        !subst_tparams(tc, n->b, tparams, tuple, ntuple) ||
        !subst_tparams(tc, n->c, tparams, tuple, ntuple)) {
        return false;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (!subst_tparams(tc, n->items.items[i], tparams, tuple, ntuple)) {
            return false;
        }
    }
    return true;
}

/* Is @p decl a generic task (it declares `[T, …]`)? */
bool
tc_task_is_generic(const velo_ast_node_t *decl)
{
    return decl->kind == VELO_AST_TASK_DECL && velo_ast_decl_is_generic(decl);
}

/* The BASE of a monomorphized clone's name — the generic's own name, preceded
 * by its DECLARING module's qualifier when that is not main. The
 * specialized-name guard is a symbol question, and two modules may each declare
 * a generic `Box` / `pick` and instantiate it at the same arguments: without
 * the qualifier both mint `Box___G___int` and the second is refused as taken.
 * The same module joint mangle_type puts on a nominal ARGUMENT, so a name is
 * qualified by its declaration's module wherever it is minted. ONE copy, read
 * by make_clone (tasks) and make_struct_clone (structs). */
static size_t
mono_base_name(const tc_t *tc, const velo_ast_node_t *g, char *buf, size_t cap,
               bool *cut)
{
    size_t len = 0;
    const char *mod = NULL;
    uint32_t modlen = 0;
    if (mod_qualifier_c(tc, g->mod_id, &mod, &modlen)) {
        len = name_append(buf, cap, len, mod, modlen, cut);
        len = name_append(buf, cap, len, VELO_MANGLE_JOINT_MODULE,
                          VELO_MANGLE_JOINT_MODULE_LEN, cut);
    }
    return name_append(buf, cap, len, g->text, g->text_len, cut);
}

/* Drop every int->float widening mark a monomorphized clone inherited from its
 * generic. velo_ast_clone copies the whole node, and widen_float
 * is STICKY (mark_widen only ever sets it): a generic's parameter DEFAULT is
 * bound — and marked — at every call site against that call's solved type, so
 * one instantiation at `float` left the shared generic node marked and every
 * LATER clone (`int` included) inherited an I2F the VM then ran on an int
 * default. A clone is an ordinary concrete task re-checked from scratch, so
 * its own check (and its callers' re-bind against its signature) re-marks
 * exactly the nodes its instantiation widens — the same reason velo_ast_clone
 * clears rtype. `metas` is not walked: a meta node never reaches a backend,
 * which is the only reader of the mark. */
static void
clear_widen_stamps(velo_ast_node_t *node)
{
    if (node == NULL) {
        return;
    }
    /* A flat operator chain: the spine in a loop. Nothing here
     * depends on the visit order, so each BINARY node is cleared and its
     * other children walked on the way down, then the leftmost operand. */
    while (velo_ast_is_chain(node)) {
        node->widen_float = false;
        clear_widen_stamps(node->b);
        clear_widen_stamps(node->c);
        clear_widen_stamps(node->result_type);
        for (size_t i = 0; i < node->items.count; i++) {
            clear_widen_stamps(node->items.items[i]);
        }
        node = node->a;
    }
    if (node == NULL) {
        return;
    }
    node->widen_float = false;
    clear_widen_stamps(node->a);
    clear_widen_stamps(node->b);
    clear_widen_stamps(node->c);
    clear_widen_stamps(node->result_type);
    for (size_t i = 0; i < node->items.count; i++) {
        clear_widen_stamps(node->items.items[i]);
    }
}

/* The clone of generic task @p g for instantiation @p tuple: a deep copy of the
 * tree, with `T` substituted out of every annotation, renamed, and handed to
 * the program to own. It is an ORDINARY CONCRETE TASK when this returns — it
 * has no type parameters, and it checks like any other. NULL on failure. */
static velo_ast_node_t *
make_clone(tc_t *tc, velo_ast_node_t *program, const velo_ast_node_t *g,
           const tc_garg_t *tuple, int ntuple)
{
    velo_ast_node_t *clone = velo_ast_clone(g);
    if (clone == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, g, "out of memory");
        return NULL;
    }
    clear_widen_stamps(clone); /* this instantiation re-marks */
    /* The clone's OWN parameter list goes first, and it must: subst_tparams
     * walks the whole subtree, and a value parameter's IDENT sits in there
     * spelling the very name the splice replaces. Freeing it here is what the
     * tail of this function would do a few lines later — behaviour-neutral
     * for type parameters, and the difference between a splice and a
     * self-substitution for value ones. `g->c` (the GENERIC's list, which is
     * what subst reads) is untouched. */
    velo_ast_free(clone->c);
    clone->c = NULL;
    /* The type arguments are spelled for the clone's body, which resolves in
     * the GENERIC's module, not the caller's. */
    const uint16_t saved_dest = tc->spell_dest_mod;
    tc->spell_dest_mod = g->mod_id;
    bool substituted = subst_tparams(tc, clone, g->c, tuple, ntuple);
    tc->spell_dest_mod = saved_dest;
    if (!substituted) {
        velo_ast_free(clone);
        return NULL;
    }
    /* Two names. The MANGLED one is what the clone is called from here on, and
     * what a backend emits as a symbol (`velo_user_max___G___int`). The
     * SOURCE one
     * is what the programmer wrote (`max[int]`), and it is what the runtime
     * shows — `ps` should say what the source says, not leak the mangling. */
    char mangled[TC_MONO_NAME_MAX];
    char pretty[TC_MONO_NAME_MAX];
    size_t plen = 0;
    bool cut = false;
    size_t mlen = mono_base_name(tc, g, mangled, sizeof(mangled), &cut);
    plen =
        name_append(pretty, sizeof(pretty), plen, g->text, g->text_len, &cut);
    plen = name_append(pretty, sizeof(pretty), plen, "[", 1, &cut);
    for (int k = 0; k < ntuple; k++) {
        /* The GENERIC family's joint (mangle.h) — not the bare separator. It
         * is what makes this name unforgeable rather than merely unusual (the
         * lexer rejects any identifier holding the reserved run, which every
         * joint is built from), AND what keeps a specialization distinct from a
         * MODULE-qualified name: both families joined with `___` meant generic
         * `foo` at type `bar` and module `foo`'s task `bar` minted one name. */
        mlen = name_append(mangled, sizeof(mangled), mlen,
                           VELO_MANGLE_JOINT_GENERIC,
                           VELO_MANGLE_JOINT_GENERIC_LEN, &cut);
        mangle_garg(tc, &tuple[k], mangled, sizeof(mangled), &mlen, &cut);
        if (k > 0) {
            plen = name_append(pretty, sizeof(pretty), plen, ", ", 2, &cut);
        }
        char vbuf[24];
        const char *pn = tn(tuple[k].ty);
        if (tuple[k].is_value) {
            int vn =
                snprintf(vbuf, sizeof vbuf, "%lld", (long long)tuple[k].val);
            if (vn < 0 || (size_t)vn >= sizeof vbuf) {
                cut = true;
                vn = 0;
            }
            vbuf[vn] = '\0';
            pn = vbuf;
        }
        plen = name_append(pretty, sizeof(pretty), plen, pn, strlen(pn), &cut);
    }
    plen = name_append(pretty, sizeof(pretty), plen, "]", 1, &cut);
    /* A TRUNCATED name is not cosmetic: two instantiations whose types differ
     * only past the cut would mangle to the SAME name and share a signature —
     * the wrong body would be called. Refuse rather than guess. */
    if (cut) {
        velo_ast_free(clone);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, g,
                "generic task '%.*s' is instantiated at arguments whose names "
                "are too long to specialize (over %d characters)",
                (int)g->text_len, g->text, TC_MONO_NAME_MAX);
        return NULL;
    }
    const char *mono = velo_ast_own_text(program, mangled, mlen);
    const char *src = velo_ast_own_text(program, pretty, plen);
    if (mono == NULL || src == NULL) {
        velo_ast_free(clone);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, g, "out of memory");
        return NULL;
    }
    /* _any, not the scoped lookup: this asks whether the SYMBOL is taken, which
     * is not a question about who can see it — the backends emit one C symbol
     * per name however narrow its scope. Through the scoped lookup the guard
     * would quietly stop guarding whenever the clash sat in another module. */
    if (sig_lookup_any(tc, mono, (uint32_t)mlen) != NULL) {
        /* Two instantiations mangled to one name. That must not happen — and if
         * it ever does, it must be an ERROR, not two bodies quietly sharing a
         * signature (which is what a function type's `x` fallback would do).
         */
        velo_ast_free(clone);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, g,
                "generic task '%.*s' has two instantiations that specialize to "
                "the same name ('%s')",
                (int)g->text_len, g->text, mono);
        return NULL;
    }
    clone->text = mono;
    clone->text_len = (uint32_t)mlen;
    clone->src_name = src;
    clone->src_name_len = (uint32_t)plen;
    /* No generic parameters: that is what makes it concrete (freed above,
     * before the substitution walk). */
    clone->prog_owned = true;
    /* Its NAME (`ident___int`) is the front end's, in no module's source and no
     * import list — so it is exempt from the import scope. Its mod_id still
     * says the generic's module, which is where its BODY resolves. */
    clone->mono_clone = true;
    clone->mono_from = g;
    if (!velo_ast_own(program, clone)) {
        velo_ast_free(clone);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, g, "out of memory");
        return NULL;
    }
    return clone;
}

/* The outermost instantiating use in user code above @p site: a clone made
 * while another clone (a task's or a struct method's) was being checked,
 * through its @p parent chain, is blamed on the use that instantiated the
 * outermost one. */
static tc_site_t
outermost_site(const tc_t *tc, tc_site_t site, tc_mono_ref_t parent)
{
    /* A parent is always an older mono, so the chain cannot cycle and is at
     * most every mono long. */
    for (int hops = 0; hops < tc->nmonos + tc->nstruct_monos && parent.idx >= 0;
         hops++) {
        tc_site_t up;
        tc_mono_ref_t next;
        if (parent.is_struct && parent.idx < tc->nstruct_monos) {
            up = tc->struct_monos[parent.idx].site;
            next = tc->struct_monos[parent.idx].parent;
        } else if (!parent.is_struct && parent.idx < tc->nmonos) {
            up = tc->monos[parent.idx].site;
            next = tc->monos[parent.idx].parent;
        } else {
            break;
        }
        if (up.line == 0) {
            break;
        }
        site = up;
        parent = next;
    }
    return site;
}

/* A failure inside a clone's body (generic task @p generic's, or generic
 * struct @p generic's with @p method the method checked, NULL for its fields)
 * is reported at the use that instantiated it, since that is the position the
 * user can change; the generic body's own position rides on as a note. */
static void
blame_instantiating_site(tc_t *tc, tc_site_t site, tc_mono_ref_t parent,
                         const velo_ast_node_t *generic,
                         const velo_ast_node_t *method)
{
    if (!tc->failed || site.line == 0) {
        return;
    }
    tc_site_t origin = outermost_site(tc, site, parent);
    tc->fail_generic = generic;
    tc->fail_method = method;
    tc->fail_body =
        (tc_site_t){.line = tc->line, .col = tc->col, .mod = tc->fail_mod};
    tc->line = origin.line;
    tc->col = origin.col;
    tc->fail_mod = origin.mod;
    tc->fail_expanded_from = NULL;
}

/* Append @p decl to the program's declarations (where every backend looks). */
bool
program_append(tc_t *tc, velo_ast_node_t *program, velo_ast_node_t *decl)
{
    if (program->items.count == program->items.cap) {
        size_t newcap = program->items.cap == 0 ? 8 : program->items.cap * 2;
        velo_ast_node_t **grown = (velo_ast_node_t **)realloc(
            (void *)program->items.items, newcap * sizeof(velo_ast_node_t *));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, decl, "out of memory");
            return false;
        }
        program->items.items = grown;
        program->items.cap = newcap;
    }
    program->items.items[program->items.count++] = decl;
    return true;
}

/* Has generic @p g already been cloned for @p tuple? */
static velo_ast_node_t *
clone_for(tc_t *tc, const velo_ast_node_t *g, const tc_garg_t *tuple,
          int ntuple)
{
    for (int i = 0; i < tc->nmonos; i++) {
        if (tc->monos[i].from != g || tc->monos[i].ntuple != ntuple) {
            continue;
        }
        /* STRUCTURAL identity, not native class. tc_inst_arg_same asks "would
         * the backend emit one C variant for these?" — under which List[int]
         * and List[str] are the SAME. A clone bakes the source annotation in,
         * so two such instantiations are two different bodies, and matching
         * them by native class silently collapses them onto one clone (and
         * stops the fixpoint dead, which is why polymorphic recursion never hit
         * its cap). */
        if (garg_tuple_same(tc->monos[i].tuple, tuple, ntuple)) {
            return tc->monos[i].clone;
        }
    }
    return NULL;
}

static bool
remember_mono(tc_t *tc, const velo_ast_node_t *g, velo_ast_node_t *clone,
              const tc_garg_t *tuple, int ntuple)
{
    if (tc->nmonos == tc->monos_cap) {
        int newcap = tc->monos_cap == 0 ? 8 : tc->monos_cap * 2;
        tc_mono_t *grown = realloc(tc->monos, (size_t)newcap * sizeof(*grown));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, g, "out of memory");
            return false;
        }
        tc->monos = grown;
        tc->monos_cap = newcap;
    }
    assert(tc->nmonos >= 0 && tc->nmonos < tc->monos_cap);
    tc_mono_t *m = &tc->monos[tc->nmonos++];
    m->from = g;
    m->clone = clone;
    m->ntuple = ntuple;
    m->sig_idx = -1; /* the caller stores the built sig's index right after */
    m->parent.idx = -1; /* …and the instantiation's parent (ancestry) */
    m->parent.is_struct = false;
    m->site = (tc_site_t){0};
    for (int k = 0; k < ntuple; k++) {
        m->tuple[k] = tuple[k];
    }
    return true;
}

/* Has monomorphized struct @p g already been cloned for @p tuple? Structural
 * identity counting refinements, like a task clone's key: Box[Pos] and
 * Box[int] are two clones. */
static velo_ast_node_t *
struct_clone_for(tc_t *tc, const velo_ast_node_t *g, const type_t *tuple,
                 int ntuple)
{
    for (int i = 0; i < tc->nstruct_monos; i++) {
        if (tc->struct_monos[i].from != g ||
            tc->struct_monos[i].ntuple != ntuple) {
            continue;
        }
        bool same = true;
        for (int k = 0; k < ntuple && same; k++) {
            same = inst_type_same_refined(&tc->struct_monos[i].tuple[k],
                                          &tuple[k]);
        }
        if (same) {
            return tc->struct_monos[i].clone;
        }
    }
    return NULL;
}

static bool
remember_struct_mono(tc_t *tc, const velo_ast_node_t *g, velo_ast_node_t *clone,
                     const type_t *tuple, int ntuple)
{
    if (tc->nstruct_monos == tc->struct_monos_cap) {
        int newcap = tc->struct_monos_cap == 0 ? 8 : tc->struct_monos_cap * 2;
        tc_struct_mono_t *grown =
            realloc(tc->struct_monos, (size_t)newcap * sizeof(*grown));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, g, "out of memory");
            return false;
        }
        tc->struct_monos = grown;
        tc->struct_monos_cap = newcap;
    }
    assert(tc->nstruct_monos >= 0 && tc->nstruct_monos < tc->struct_monos_cap);
    tc_struct_mono_t *m = &tc->struct_monos[tc->nstruct_monos++];
    m->from = g;
    m->clone = clone;
    m->ntuple = ntuple;
    m->parent.idx = -1; /* the caller stores the instantiation's parent */
    m->parent.is_struct = false;
    m->site = (tc_site_t){0};
    for (int k = 0; k < ntuple; k++) {
        m->tuple[k] = tuple[k];
    }
    return true;
}

/* Append @p sd to the struct table (which struct_lookup scans), growing it —
 * the table was sized to the program's declarations, and a clone is a struct
 * the program did not contain a moment ago. */
bool
struct_table_append(tc_t *tc, const velo_ast_node_t *sd)
{
    if (tc->nstructs == tc->structs_cap) {
        int newcap = tc->structs_cap == 0 ? 8 : tc->structs_cap * 2;
        const velo_ast_node_t **grown = (const velo_ast_node_t **)realloc(
            (void *)tc->structs, (size_t)newcap * sizeof(*grown));
        if (grown == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
            return false;
        }
        tc->structs = grown;
        tc->structs_cap = newcap;
    }
    assert(tc->nstructs >= 0 && tc->nstructs < tc->structs_cap);
    if (!tc_nameidx_add(&tc->struct_idx, sd->text, sd->text_len)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, sd, "out of memory");
        return false;
    }
    tc->structs[tc->nstructs++] = sd;
    return true;
}

/* Each method of struct clone @p clone names its original in @p g, for what
 * D10 reads off it (tc_generic_gen_owns). The clone is an in-order deep copy,
 * so a method is linked to the one at its index, named as it is. */
static void
link_method_originals(velo_ast_node_t *clone, const velo_ast_node_t *g)
{
    for (size_t m = 0; clone->b != NULL && g->b != NULL &&
                       m < clone->b->items.count && m < g->b->items.count;
         m++) {
        velo_ast_node_t *cm = clone->b->items.items[m];
        const velo_ast_node_t *gm = g->b->items.items[m];
        if (cm->kind == VELO_AST_TASK_DECL && gm->kind == cm->kind &&
            gm->text_len == cm->text_len &&
            memcmp(gm->text, cm->text, cm->text_len) == 0) {
            cm->mono_from = gm;
        }
    }
}

/* The clone of monomorphized struct @p g for instantiation @p tuple: a deep
 * copy with `T` substituted out of its FIELDS AND METHODS, renamed
 * (`Box__int`), and handed to the program to own. Its fields and method bodies
 * check like any concrete struct's — and codegen's method naming
 * (`velo_user_` + owner->text + `_get`) specializes for free. NULL on failure.
 */
static velo_ast_node_t *
make_struct_clone(tc_t *tc, velo_ast_node_t *program, const velo_ast_node_t *g,
                  const type_t *tuple, int ntuple)
{
    velo_ast_node_t *clone = velo_ast_clone(g);
    if (clone == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, g, "out of memory");
        return NULL;
    }
    clear_widen_stamps(clone); /* this instantiation re-marks */
    tc_garg_t gargs[2];
    garg_from_types(tuple, ntuple < 2 ? ntuple : 2, gargs);
    const uint16_t saved_dest = tc->spell_dest_mod; /* see make_clone */
    tc->spell_dest_mod = g->mod_id;
    bool substituted = subst_tparams(tc, clone, g->c, gargs, ntuple);
    tc->spell_dest_mod = saved_dest;
    if (!substituted) {
        velo_ast_free(clone);
        return NULL;
    }
    char mangled[TC_MONO_NAME_MAX];
    char pretty[TC_MONO_NAME_MAX];
    size_t plen = 0;
    bool cut = false;
    size_t mlen = mono_base_name(tc, g, mangled, sizeof(mangled), &cut);
    plen =
        name_append(pretty, sizeof(pretty), plen, g->text, g->text_len, &cut);
    plen = name_append(pretty, sizeof(pretty), plen, "[", 1, &cut);
    for (int k = 0; k < ntuple; k++) {
        /* The GENERIC family's joint (mangle.h) — not the bare separator. It
         * is what makes this name unforgeable rather than merely unusual (the
         * lexer rejects any identifier holding the reserved run, which every
         * joint is built from), AND what keeps a specialization distinct from a
         * MODULE-qualified name: both families joined with `___` meant generic
         * `foo` at type `bar` and module `foo`'s task `bar` minted one name. */
        mlen = name_append(mangled, sizeof(mangled), mlen,
                           VELO_MANGLE_JOINT_GENERIC,
                           VELO_MANGLE_JOINT_GENERIC_LEN, &cut);
        mangle_type(tc, tuple[k], mangled, sizeof(mangled), &mlen, &cut);
        if (k > 0) {
            plen = name_append(pretty, sizeof(pretty), plen, ", ", 2, &cut);
        }
        const char *pn = tn(tuple[k]);
        plen = name_append(pretty, sizeof(pretty), plen, pn, strlen(pn), &cut);
    }
    plen = name_append(pretty, sizeof(pretty), plen, "]", 1, &cut);
    if (cut) {
        /* Truncation is not cosmetic — see make_clone. */
        velo_ast_free(clone);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, g,
                "generic struct '%.*s' is instantiated at types whose names "
                "are too long to specialize (over %d characters)",
                (int)g->text_len, g->text, TC_MONO_NAME_MAX);
        return NULL;
    }
    const char *mono = velo_ast_own_text(program, mangled, mlen);
    const char *src = velo_ast_own_text(program, pretty, plen);
    if (mono == NULL || src == NULL) {
        velo_ast_free(clone);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, g, "out of memory");
        return NULL;
    }
    /* The clone's name must be NEW — colliding with a declared struct or task
     * (or a prior clone) would quietly merge two bodies under one name. _any:
     * a symbol question, not a scope one (see the sig_lookup_any above). */
    if (struct_lookup_any(tc, mono, (uint32_t)mlen) != NULL ||
        sig_lookup_any(tc, mono, (uint32_t)mlen) != NULL) {
        velo_ast_free(clone);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, g,
                "generic struct '%.*s' has an instantiation whose specialized "
                "name ('%s') is already taken",
                (int)g->text_len, g->text, mono);
        return NULL;
    }
    clone->text = mono;
    clone->text_len = (uint32_t)mlen;
    clone->src_name = src;
    clone->src_name_len = (uint32_t)plen;
    /* No type parameters: that is what makes it concrete. */
    velo_ast_free(clone->c);
    clone->c = NULL;
    clone->prog_owned = true;
    /* Its NAME (`ident___int`) is the front end's, in no module's source and no
     * import list — so it is exempt from the import scope. Its mod_id still
     * says the generic's module, which is where its BODY resolves. */
    clone->mono_clone = true;
    clone->mono_from = g;
    link_method_originals(clone, g);
    {
        const uint16_t saved = tc->spell_dest_mod;
        tc->spell_dest_mod = g->mod_id;
        prune_underivable_hash(tc, clone);
        tc->spell_dest_mod = saved;
    }
    if (!velo_ast_own(program, clone)) {
        velo_ast_free(clone);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, g, "out of memory");
        return NULL;
    }
    return clone;
}

/* THE PASS. Clone every generic task once per instantiation and check each
 * clone as concrete code — repeating until no NEW instantiation appears,
 * because a clone's body is concrete and may therefore call another generic
 * (which the abstract check had to reject outright: it could not name the
 * instantiation).
 *
 * Bounded: a generic admits at most TC_MAX_TASK_INSTS distinct instantiations,
 * which is what stops polymorphic recursion (`f[T]` calling `f[List[T]]`) from
 * cloning forever — it reports instead. */
void
monomorphize(tc_t *tc, velo_ast_node_t *program)
{
    bool progress = true;
    while (progress && !tc->failed) {
        progress = false;
        int first_new = tc->nmonos;
        /* Clone whatever the last round's checking discovered. */
        for (int i = 0; i < tc->ntask_insts && !tc->failed; i++) {
            const tc_task_inst_t *in = &tc->task_insts[i];
            if (clone_for(tc, in->decl, in->tuple, in->ntuple) != NULL) {
                continue;
            }
            /* POLYMORPHIC RECURSION is what this bound is really for: `f[T]`
             * calling `f[List[T]]` names a NEW type every round and would clone
             * forever. Say that, rather than let it run to the cap and surface
             * as a baffling argument mismatch deep in the last clone made. */
            int n = 0;
            for (int k = 0; k < tc->ntask_insts; k++) {
                if (tc->task_insts[k].decl == in->decl) {
                    n++;
                }
            }
            if (n > TC_MAX_TASK_INSTS) {
                tc_fail(
                    tc, VELO_ERROR_LANG_TYPE, in->decl,
                    "generic task '%.*s' is instantiated at %d distinct "
                    "types; at most %d are supported (a generic that calls "
                    "itself at a BIGGER type — f(x) -> f([x]) — never stops "
                    "instantiating)",
                    (int)in->decl->text_len, in->decl->text, n,
                    TC_MAX_TASK_INSTS);
                return;
            }
            velo_ast_node_t *clone =
                make_clone(tc, program, in->decl, in->tuple, in->ntuple);
            if (clone == NULL ||
                !remember_mono(tc, in->decl, clone, in->tuple, in->ntuple) ||
                !program_append(tc, program, clone)) {
                return;
            }
            int sig_idx = build_task_sig(tc, clone);
            if (sig_idx < 0) {
                return;
            }
            tc->monos[tc->nmonos - 1].sig_idx = sig_idx;
            tc->monos[tc->nmonos - 1].parent = in->parent;
            tc->monos[tc->nmonos - 1].site = in->site;
            progress = true;
        }
        /* …then CHECK them. This is where `@typeof(x)` finally sees an int, and
         * where a clone's own calls record the next round's instantiations. */
        for (int i = first_new; i < tc->nmonos && !tc->failed; i++) {
            velo_ast_node_t *clone = tc->monos[i].clone;
            const tc_sig_t *sig = tc->sigs[tc->monos[i].sig_idx];
            tc->cur_mono = (tc_mono_ref_t){.idx = i, .is_struct = false};
            check_task(tc, clone, sig);
            blame_instantiating_site(tc, tc->monos[i].site, tc->monos[i].parent,
                                     tc->monos[i].from, NULL);
        }
        tc->cur_mono.idx = -1;
        /* The STRUCT side of the same fixpoint: clone each monomorphized
         * struct the checking so far instantiated. (A task clone's body may
         * construct `Box(x)` at a fresh type; a struct clone's method may call
         * a generic task — either re-arms the round.) Recursion through a
         * struct is bounded in record_struct_inst (depth + count), the same
         * caps the task side carries. */
        int first_new_struct = tc->nstruct_monos;
        for (int i = 0; i < tc->nstruct_insts && !tc->failed; i++) {
            const tc_struct_inst_t *in = &tc->struct_insts[i];
            /* A METHODLESS generic's instantiations are recorded too (for
             * record_struct_inst's distinct-count cap) but never cloned —
             * the backends monomorphize those themselves. */
            if (!struct_is_monomorphized(in->decl)) {
                continue;
            }
            if (struct_clone_for(tc, in->decl, in->tuple, in->ntuple) != NULL) {
                continue;
            }
            velo_ast_node_t *clone =
                make_struct_clone(tc, program, in->decl, in->tuple, in->ntuple);
            if (clone == NULL ||
                !remember_struct_mono(tc, in->decl, clone, in->tuple,
                                      in->ntuple) ||
                !program_append(tc, program, clone) ||
                !struct_table_append(tc, clone)) {
                return;
            }
            tc->struct_monos[tc->nstruct_monos - 1].parent = in->parent;
            tc->struct_monos[tc->nstruct_monos - 1].site = in->site;
            progress = true;
        }
        /* …and check each struct clone: its fields re-resolve (concretely
         * now), and every METHOD body is checked as ordinary code — where
         * `@typeof(self.value)` sees an int, and where the body's own
         * calls and constructions record the next round's instantiations. */
        for (int i = first_new_struct; i < tc->nstruct_monos && !tc->failed;
             i++) {
            velo_ast_node_t *clone = tc->struct_monos[i].clone;
            tc->cur_mono = (tc_mono_ref_t){.idx = i, .is_struct = true};
            check_struct_fields(tc, clone);
            const velo_ast_node_t *method = NULL;
            for (size_t m = 0;
                 clone->b != NULL && m < clone->b->items.count && !tc->failed;
                 m++) {
                method = clone->b->items.items[m];
                check_method(tc, clone, method);
            }
            blame_instantiating_site(tc, tc->struct_monos[i].site,
                                     tc->struct_monos[i].parent,
                                     tc->struct_monos[i].from, method);
        }
        tc->cur_mono.idx = -1;
        /* A clone's Array comprehension made a chunk task after the
         * declaration pass: check it here, where its own calls can still
         * record instantiations for the next round. */
        if (tc_par_check_pending(tc)) {
            progress = true;
        }
    }
}

/* Point every call at the clone it binds: `max(1, 2)` names `max__int` now.
 * This runs LAST, because the clone must exist and nothing may re-resolve the
 * call afterwards (the generic's name is about to leave the program).
 *
 * An EXPLICIT instantiation (`f[8](x)`) has an INDEX standing in
 * the callee slot; it is COLLAPSED here, so what survives is the same plain
 * IDENT an inferred call leaves behind and no backend ever meets the bracket.
 * The shell and its argument expressions are ORPHANED onto the program rather
 * than freed — recorded rtypes point into those subtrees, exactly as
 * retarget_struct_uses' annotation children do — and the collapse is
 * IDEMPOTENT: a second pass over the same site finds an IDENT and only
 * re-stamps the name. */
/* does the type argument @p got (a call site's) fit the
 * clone's @p have, which the monomorphization identity matched while
 * ignoring a function type's `mut` positions and effects? At the top a
 * function with FEWER `mut` positions (a read-only task in a `(mut T)` slot)
 * or fewer effects (a pure one in a `parks` slot) fits; a nested position
 * must match exactly (an element is invariant). On a misfit, @p *effects
 * says whether the effects (rather than the `mut` positions) were the
 * reason. */
static bool
func_positions_fit(const type_t *got, const type_t *have, bool top,
                   bool *effects)
{
    if (got == NULL || have == NULL) {
        return true;
    }
    if (got->kind == TY_FUNC) {
        if (got->sig == NULL || have->sig == NULL) {
            return true;
        }
        uint32_t g = got->sig->mut_params;
        uint32_t h = have->sig->mut_params;
        if (top ? (g & ~h) != 0 : g != h) {
            *effects = false;
            return false;
        }
        uint32_t ge = tc_fx_cmp(got->sig); /* effects: the same rule */
        uint32_t he = tc_fx_cmp(have->sig);
        if (top ? (ge & ~he) != 0 : ge != he) {
            *effects = true;
            return false;
        }
        for (int i = 0; i < got->sig->nparams && i < have->sig->nparams; i++) {
            if (!func_positions_fit(&got->sig->params[i], &have->sig->params[i],
                                    false, effects)) {
                return false;
            }
        }
        return func_positions_fit(&got->sig->ret, &have->sig->ret, false,
                                  effects);
    }
    if (got->kind == TY_TUPLE && got->elems != NULL && have->elems != NULL) {
        for (uint32_t i = 0; i < got->nelems && i < have->nelems; i++) {
            if (!func_positions_fit(got->elems[i], have->elems[i], false,
                                    effects)) {
                return false;
            }
        }
    }
    return func_positions_fit(got->elem, have->elem, false, effects) &&
           func_positions_fit(got->key, have->key, false, effects);
}

/* The clone @p clone of generic @p g that call site @p cs binds was made
 * for an EARLIER instantiation whose function-typed arguments may have had
 * fewer `mut` positions or fewer effects (the clone identity ignores both):
 * refuse the call here, in the front end, rather than leave it to the
 * backends' re-check (the two checker entries must agree). A documented
 * open restriction: instantiate with the mutating / effectful function
 * first. */
static void
check_clone_func_positions(tc_t *tc, const tc_call_site_t *cs)
{
    for (int i = 0; i < tc->nmonos; i++) {
        const tc_mono_t *m = &tc->monos[i];
        if (m->from != cs->decl || m->ntuple != cs->ntuple ||
            !garg_tuple_same(m->tuple, cs->tuple, cs->ntuple)) {
            continue;
        }
        for (int k = 0; k < cs->ntuple; k++) {
            bool effects = false;
            if (!cs->tuple[k].is_value &&
                !func_positions_fit(&cs->tuple[k].ty, &m->tuple[k].ty, true,
                                    &effects)) {
                if (effects) {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, cs->call,
                            "an earlier call instantiated generic '%.*s' "
                            "with a function of fewer effects; this function "
                            "does not fit it (call the parking / mutating one "
                            "first)",
                            (int)cs->decl->text_len, cs->decl->text);
                } else {
                    tc_fail(tc, VELO_ERROR_LANG_TYPE, cs->call,
                            "an earlier call instantiated generic '%.*s' "
                            "with fewer `mut` parameters; this function does "
                            "not fit it (call the mutating one first)",
                            (int)cs->decl->text_len, cs->decl->text);
                }
                return;
            }
        }
        return;
    }
}

void
retarget_calls(tc_t *tc, velo_ast_node_t *program)
{
    for (int i = 0; i < tc->ncall_sites && !tc->failed; i++) {
        const tc_call_site_t *cs = &tc->call_sites[i];
        velo_ast_node_t *clone = clone_for(tc, cs->decl, cs->tuple, cs->ntuple);
        if (clone == NULL || cs->call->a == NULL) {
            continue; /* an unspecialized call: already an error elsewhere */
        }
        check_clone_func_positions(tc, cs);
        if (tc->failed) {
            return;
        }
        if (cs->call->a->kind == VELO_AST_INDEX && cs->call->a->a != NULL) {
            velo_ast_node_t *idx = cs->call->a;
            velo_ast_node_t *base = idx->a;
            /* OWN FIRST, DETACH SECOND. Detaching first and failing the own
             * would strand the shell in no tree at all — the leak the
             * neighbouring orphan-and-own sites avoid by the same ordering. */
            if (!velo_ast_own(program, idx)) {
                tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, base, "out of memory");
                return;
            }
            idx->prog_owned = true;
            idx->a = NULL; /* the base moves up; not freed with the shell */
            cs->call->a = base;
        }
        cs->call->a->text = clone->text;
        cs->call->a->text_len = clone->text_len;
        /* ...and the recorded callee with it: left alone it
         * names the GENERIC ORIGINAL, whose template body carries no recorded
         * stamps, so a front-end pass that follows calls (the defer-wait walk)
         * would read the wrong body on this first check. A later re-check
         * stamps exactly this clone anyway. Recording-only, like every
         * resolved_decl write (record_resolved_decl). */
        if (tc->types != NULL) {
            cs->call->resolved_decl = clone;
        }
    }
}

/* Rewrite every recorded USE of a monomorphized struct at the clone it binds:
 * a constructor's callee lexeme becomes the clone's name, and a `Box[int]`
 * annotation becomes the plain name `Box__int` (its type-argument children are
 * ORPHANED into the program's pool, never freed — recorded rtypes still point
 * into their subtrees). Runs LAST, with retarget_calls: the clones exist, and
 * nothing re-resolves a name afterwards. */
void
retarget_struct_uses(tc_t *tc, velo_ast_node_t *program)
{
    for (int i = 0; i < tc->nstruct_uses && !tc->failed; i++) {
        const tc_struct_use_t *u = &tc->struct_uses[i];
        velo_ast_node_t *clone =
            struct_clone_for(tc, u->decl, u->tuple, u->ntuple);
        if (clone == NULL) {
            continue; /* an unspecialized use: already an error elsewhere */
        }
        velo_ast_node_t *n = u->ctor ? u->node->a : u->node;
        if (n == NULL) {
            continue;
        }
        n->text = clone->text;
        n->text_len = clone->text_len;
        /* A constructor CALL's recorded STRUCT_DECL follows the name to the
         * clone, as retarget_calls' resolved_decl does for a
         * task call; so does a struct PATTERN's (codegen's
         * pattern_struct_decl reads it). Recording-only. */
        if ((u->ctor || u->pattern) && tc->types != NULL) {
            ((velo_ast_node_t *)u->node)->resolved_decl = clone;
        }
        if (u->pattern) {
            continue; /* a rename only: its sub-patterns stay */
        }
        if (!u->ctor) {
            for (size_t k = 0; k < n->items.count; k++) {
                if (!velo_ast_own(program, n->items.items[k])) {
                    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
                    return;
                }
                n->items.items[k]->prog_owned = true;
            }
            if (n->items.count != 0) {
                n->spelled_args = n->items;
                n->items = (velo_ast_list_t){0};
            }
        }
    }
}

/* True if @p t names no type variable anywhere (a fully concrete type) — a
 * Box[int], not a Box[T] inside a generic body. */
static bool
rtype_concrete(const velo_lang_type_t *t)
{
    if (t == NULL) {
        return true;
    }
    if (t->kind == VELO_LT_VAR) {
        return false;
    }
    return rtype_concrete(t->elem) && rtype_concrete(t->key);
}

/* inst_type_same_refined at the resolution a RECORDED descriptor can
 * distinguish. A velo_lang_type_t keeps a function signature, so two TY_FUNCs
 * compare by signature; a refinement is compared too. Two uses: the repoint
 * pass matches a descriptor against clone tuples with it (and requires a
 * UNIQUE match), and
 * record_struct_inst uses it to REJECT a pair of instantiations a descriptor
 * could not tell apart -- before the repoint pass could mis-bind one. */
bool
desc_type_same(const type_t *a, const type_t *b)
{
    if (a == NULL || b == NULL) {
        return a == b;
    }
    if (a->refine != b->refine) {
        return false; /* the descriptor carries the refinement */
    }
    if (a->kind == TY_FUNC && b->kind == TY_FUNC) {
        /* The descriptor keeps the signature to compare it position by
         * position. */
        if (a->sig == NULL || b->sig == NULL) {
            return a->sig == b->sig;
        }
        if (a->sig->nparams != b->sig->nparams) {
            return false;
        }
        for (int i = 0; i < a->sig->nparams; i++) {
            if (!desc_type_same(&a->sig->params[i], &b->sig->params[i])) {
                return false;
            }
        }
        return desc_type_same(&a->sig->ret, &b->sig->ret);
    }
    if (a->kind != b->kind || a->sdecl != b->sdecl) {
        return false;
    }
    if (a->kind == TY_ARRAY && !tensor_same(a, b)) {
        return false; /* the descriptor carries dtype/dims/device */
    }
    if (a->kind == TY_TUPLE) {
        /* Arity + per-position, or the repoint pass's unique-match rule sees
         * Tuple[int,int] ≡ Tuple[int,int,int] (inst_type_same's B1 collapse,
         * at descriptor resolution — a descriptor CAN tell these apart:
         * velo_lang_type_eq carries elems). */
        if (a->nelems != b->nelems ||
            (a->elems == NULL) != (b->elems == NULL)) {
            return false;
        }
        for (uint32_t i = 0; a->elems != NULL && i < a->nelems; i++) {
            if (!desc_type_same(a->elems[i], b->elems[i])) {
                return false;
            }
        }
    }
    return desc_type_same(a->elem, b->elem) && desc_type_same(a->key, b->key);
}

/* Rewrite @p t into CLONE form: every monomorphized-struct instance in it
 * (at any depth) becomes the plain clone type, arguments dropped. The clone
 * lookup runs on the node's ORIGINAL-form arguments BEFORE they are
 * themselves normalized — mono tuples are recorded in original form, and
 * looking a node up by half-normalized arguments would miss. */
static type_t
normalize_inst_type(tc_t *tc, type_t t)
{
    if (t.kind == TY_STRUCT && t.sdecl != NULL &&
        struct_is_monomorphized(t.sdecl) && !type_has_var(&t)) {
        int np = (int)t.sdecl->c->items.count;
        type_t tuple[2];
        int nt = 0;
        if (t.elem != NULL && nt < np) {
            tuple[nt++] = *t.elem;
        }
        if (t.key != NULL && nt < np) {
            tuple[nt++] = *t.key;
        }
        const velo_ast_node_t *clone = struct_clone_for(tc, t.sdecl, tuple, nt);
        if (clone != NULL) {
            type_t r = {0};
            r.kind = TY_STRUCT;
            r.sdecl = clone;
            r.refine = t.refine; /* a refinement OVER the instance survives */
            return r;
        }
        return t; /* no clone: the repoint walk reports it, loudly */
    }
    type_t r = t;
    if (t.elem != NULL) {
        r.elem = elem_ptr(tc, normalize_inst_type(tc, *t.elem));
    }
    if (t.key != NULL) {
        r.key = elem_ptr(tc, normalize_inst_type(tc, *t.key));
    }
    if (t.kind == TY_TUPLE && t.elems != NULL && t.nelems > 0 &&
        t.nelems <= TC_MAX_PARAMS) {
        /* Normalize every position, and rebuild through tuple_of_n so the
         * uniform-elem cache stays consistent with the vector. */
        const type_t *pos[TC_MAX_PARAMS];
        for (uint32_t i = 0; i < t.nelems; i++) {
            pos[i] = t.elems[i] != NULL
                         ? elem_ptr(tc, normalize_inst_type(tc, *t.elems[i]))
                         : NULL;
        }
        return tuple_of_n(tc, pos, t.nelems);
    }
    return r;
}

/* Fill every struct mono's norm_tuple (see tc_struct_mono_t): runs ONCE, after
 * the fixpoint settled and every clone exists, and writes into separate
 * storage so the original-form tuples stay valid for the lookups the
 * normalization itself performs. */
void
normalize_struct_monos(tc_t *tc)
{
    for (int i = 0; i < tc->nstruct_monos; i++) {
        tc_struct_mono_t *m = &tc->struct_monos[i];
        for (int k = 0; k < m->ntuple; k++) {
            m->norm_tuple[k] = normalize_inst_type(tc, m->tuple[k]);
        }
    }
}

/* Repoint one recorded type descriptor (in place — each descriptor is a
 * private deep copy, see project_type) wherever it names a monomorphized
 * struct at concrete arguments: sdecl moves to the clone, and the argument
 * slots empty (the clone is not generic). Recurses into element/key
 * descriptors first (a List[Box[int]] carries the instance one level down) —
 * which is why the match below runs against the CLONE-form norm_tuple: a
 * nested methodful instance (Box[Box[int]]) has already had its inner
 * descriptor rewritten to the clone by the time the outer node is matched. */
static void
repoint_rtype(tc_t *tc, const velo_ast_node_t *at, const velo_lang_type_t *crt)
{
    velo_lang_type_t *rt = (velo_lang_type_t *)crt;
    if (rt == NULL || tc->failed) {
        return;
    }
    repoint_rtype(tc, at, rt->elem);
    repoint_rtype(tc, at, rt->key);
    if (rt->kind != VELO_LT_STRUCT || rt->sdecl == NULL ||
        !struct_is_monomorphized(rt->sdecl) || !rtype_concrete(rt)) {
        return;
    }
    int np = (int)rt->sdecl->c->items.count;
    type_t tuple[2];
    int nt = 0;
    if (rt->elem != NULL && nt < np) {
        tuple[nt++] = type_from_rtype(tc, rt->elem);
    }
    if (rt->key != NULL && nt < np) {
        tuple[nt++] = type_from_rtype(tc, rt->key);
    }
    /* A unique clone must own this instance. Zero matches means a use the
     * eager recording missed — fail LOUDLY here, where it names the program's
     * bug, rather than hand a backend a pointer to a declaration that is no
     * longer in the program. */
    velo_ast_node_t *found = NULL;
    int nfound = 0;
    for (int i = 0; i < tc->nstruct_monos; i++) {
        if (tc->struct_monos[i].from != rt->sdecl ||
            tc->struct_monos[i].ntuple != nt) {
            continue;
        }
        bool same = true;
        for (int k = 0; k < nt && same; k++) {
            same =
                desc_type_same(&tc->struct_monos[i].norm_tuple[k], &tuple[k]);
        }
        if (same) {
            found = tc->struct_monos[i].clone;
            nfound++;
        }
    }
    if (nfound != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, at,
                "internal: %s specialization of generic struct '%.*s' for a "
                "recorded use",
                nfound == 0 ? "no" : "no unique", (int)rt->sdecl->text_len,
                rt->sdecl->text);
        return;
    }
    rt->sdecl = found;
    rt->elem = NULL;
    rt->key = NULL;
}

/* Walk the (final, post-drop) program repointing every reachable recorded
 * type at the struct clone it binds — the last leg of struct
 * monomorphization: uses were rewritten by name; this moves the recorded
 * TYPES the C backend navigates by (rtype->sdecl). Reachable-only on purpose:
 * the typeinfo pool also holds descriptors orphaned by re-checks (the quiet
 * inference rounds), whose stale mid-fixpoint argument types must not be
 * chased. */
void
repoint_struct_rtypes(tc_t *tc, const velo_ast_node_t *n)
{
    if (n == NULL || tc->failed) {
        return;
    }
    if (velo_ast_is_chain(n)) {
        /* A flat operator chain: every spine node first, then
         * the leftmost operand and each node's other children bottom-up --
         * the order the recursion below visits them in. */
        const velo_ast_node_t **spine = NULL;
        size_t ns = 0;
        if (!velo_ast_spine_collect(n, &spine, &ns)) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, n, "out of memory");
            return;
        }
        for (size_t k = 0; k < ns; k++) {
            repoint_rtype(tc, spine[k], spine[k]->rtype);
        }
        repoint_struct_rtypes(tc, spine[ns - 1]->a);
        for (size_t k = ns; k-- > 0;) {
            repoint_struct_rtypes(tc, spine[k]->b);
            repoint_struct_rtypes(tc, spine[k]->c);
            for (size_t i = 0; i < spine[k]->items.count; i++) {
                repoint_struct_rtypes(tc, spine[k]->items.items[i]);
            }
            for (size_t i = 0; i < spine[k]->metas.count; i++) {
                repoint_struct_rtypes(tc, spine[k]->metas.items[i]);
            }
        }
        free((void *)spine);
        return;
    }
    repoint_rtype(tc, n, n->rtype);
    repoint_struct_rtypes(tc, n->a);
    repoint_struct_rtypes(tc, n->b);
    repoint_struct_rtypes(tc, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        repoint_struct_rtypes(tc, n->items.items[i]);
    }
    for (size_t i = 0; i < n->metas.count; i++) {
        repoint_struct_rtypes(tc, n->metas.items[i]);
    }
}

/* The declaration-order index of @p sdecl among the FINAL program's struct
 * declarations — the inverse of codegen's struct_by_index, which is exactly
 * the reader of the method-call aux recomputed below. */
static int32_t
final_struct_index(const velo_ast_node_t *program, const velo_ast_node_t *sdecl)
{
    int32_t seen = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL) {
            if (d == sdecl) {
                return seen;
            }
            seen++;
        }
    }
    return -1;
}

/* Recompute every method call's receiver-struct index (its aux). The value
 * recorded during checking counts struct declarations in PRE-monomorphization
 * program order; dropping the generic originals shifts every later struct
 * down, and one recorded index cannot name two clones. The receiver's rtype
 * is repointed by now, so the index is read straight off it. Only the C
 * backend consumes this aux (the VM dispatches on the runtime class); a
 * protocol receiver stays untouched (its aux is deliberately < 0). */
void
reannotate_method_calls(const velo_ast_node_t *program,
                        const velo_ast_node_t *n)
{
    if (n == NULL) {
        return;
    }
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        n->a->kind == VELO_AST_ATTR && n->a->a != NULL &&
        n->a->a->rtype != NULL && n->a->a->rtype->kind == VELO_LT_STRUCT &&
        n->a->a->rtype->sdecl != NULL) {
        int32_t idx = final_struct_index(program, n->a->a->rtype->sdecl);
        if (idx >= 0) {
            annotate(n, idx);
        }
    }
    /* A flat operator chain: the spine in a loop. The visit
     * order does not matter here (each call annotates only itself). */
    while (n != NULL && velo_ast_is_chain(n)) {
        reannotate_method_calls(program, n->b);
        reannotate_method_calls(program, n->c);
        for (size_t i = 0; i < n->items.count; i++) {
            reannotate_method_calls(program, n->items.items[i]);
        }
        n = n->a;
    }
    if (n == NULL) {
        return;
    }
    reannotate_method_calls(program, n->a);
    reannotate_method_calls(program, n->b);
    reannotate_method_calls(program, n->c);
    for (size_t i = 0; i < n->items.count; i++) {
        reannotate_method_calls(program, n->items.items[i]);
    }
}

/* Drop the generic originals: after monomorphization they name nothing that
 * runs — every call has been retargeted at a clone — and leaving them in would
 * hand both backends a task whose body still says `T`. Struct originals the
 * pass cloned (generic + methods) leave the same way. The program is left
 * holding ONLY concrete declarations, which is what lets the backends stay
 * untouched. */
void
drop_generics(velo_ast_node_t *program)
{
    size_t out = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        if (tc_task_is_generic(d) || struct_is_monomorphized(d)) {
            /* Only mark it owned if the pool ACTUALLY took it: on OOM the node
             * would otherwise be unlinked here, skipped by its parent's free,
             * and reaped by nobody. A generic an item macro synthesized is
             * the pool's already (owning it twice frees it twice). */
            if (d->prog_owned || velo_ast_own(program, d)) {
                d->prog_owned = true;
                continue;
            }
        }
        program->items.items[out++] = d;
    }
    program->items.count = out;
}

/* Drop every `@macro` task (docs/macros-design.md, macro system S2): once
 * expansion is done it names nothing a backend would ever run — its body is
 * a template, not code, and every invocation that named it has already been
 * replaced by its expansion (or the check failed before getting here). The
 * `drop_generics` shape exactly: neither backend, nor the
 * `examples_lower_natively` gate, is ever asked to lower a task over `ast`
 * values it has no use for. */
void
drop_macro_decls(velo_ast_node_t *program)
{
    size_t out = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && has_macro_attr(d)) {
            /* As drop_generics: a macro an item macro synthesized is the
             * pool's already. */
            if (d->prog_owned || velo_ast_own(program, d)) {
                d->prog_owned = true;
                continue;
            }
        }
        program->items.items[out++] = d;
    }
    program->items.count = out;
}

/* Does any node in @p node's subtree carry the lexeme @p name? (Skipping
 * @p except, so a declaration is not counted as a reference to itself.)
 *
 * A deliberately BLUNT test — a type annotation, a match pattern and a bare
 * identifier all count — because it decides whether it is safe to REMOVE a
 * declaration, and the conservative direction there is to keep it. */
typedef struct {
    const velo_ast_node_t *except;
    const char *name;
    uint32_t len;
} subtree_mentions_q_t;

static velo_ast_visit_t
subtree_mentions_visit(const velo_ast_node_t *node, void *ctx)
{
    const velo_ast_node_t *except = ((subtree_mentions_q_t *)ctx)->except;
    const char *name = ((subtree_mentions_q_t *)ctx)->name;
    uint32_t len = ((subtree_mentions_q_t *)ctx)->len;
    if (node == except) {
        return VELO_AST_VISIT_SKIP;
    }
    if (node->text != NULL && node->text_len == len &&
        memcmp(node->text, name, len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_mentions(const velo_ast_node_t *node, const velo_ast_node_t *except,
                 const char *name, uint32_t len)
{
    subtree_mentions_q_t q = {except, name, len};
    return velo_ast_visit(node, subtree_mentions_visit, &q);
}

/* True if @p decl's name is mentioned anywhere in @p program OUTSIDE @p decl
 * itself and any `import` statement naming it -- used only by the dead-
 * generic-struct drop below (typecheck_impl) to tell a genuinely UNUSED
 * import (worth a nudge) apart from a name REFERENCED some other way that
 * never happens to concretely instantiate it (a macro splicing the name as
 * `ast` DATA rather than writing a real call -- the `query_as`
 * shape). An `import` is skipped wholesale (it always mentions every name it
 * imports; that is not a USE). Otherwise the same blunt whole-lexeme test as
 * `subtree_mentions` (a quoted string literal's `text` includes its quotes,
 * so it never matches a bare name -- a macro that only ever builds
 * `ast.Ident("Holder")` reads as "not referenced" here too, which is a
 * documented tradeoff: it costs a nudge that would have been misleading
 * anyway, never a wrong drop or a wrong error). */
bool
generic_mentioned_outside(const velo_ast_node_t *program,
                          const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *it = program->items.items[i];
        if (it == decl || it->kind == VELO_AST_IMPORT) {
            continue;
        }
        if (subtree_mentions(it, NULL, decl->text, decl->text_len)) {
            return true;
        }
    }
    return false;
}

/* The `from X import <Name>` IDENT node (if any) that names @p decl by its
 * bare name -- so a "you imported this and never used it" nudge can point at
 * the import LINE the user actually wrote, not at @p decl's own declaration
 * (which, for a stdlib generic, sits in a stdlib source the note's reader
 * did not write and has no reason to open). Returns NULL when nothing
 * imports @p decl by that name -- a program that declares the generic
 * itself, or reaches it only through a dotted `import X` module qualifier
 * (whose `items` names no member) -- and the caller falls back to @p decl's
 * own position, exactly as before this existed. */
const velo_ast_node_t *
find_import_of(const velo_ast_node_t *program, const velo_ast_node_t *decl)
{
    for (size_t i = 0; i < program->items.count; i++) {
        const velo_ast_node_t *it = program->items.items[i];
        if (it->kind != VELO_AST_IMPORT) {
            continue;
        }
        for (size_t j = 0; j < it->items.count; j++) {
            const velo_ast_node_t *nm = it->items.items[j];
            if (nm->text_len == decl->text_len &&
                memcmp(nm->text, decl->text, decl->text_len) == 0) {
                return nm;
            }
        }
    }
    return NULL;
}

/* Remove every `.of` constructor no call site resolved to.
 *
 * A DEAD CONSTRUCTOR IS NOT MERELY DEAD CODE. Its body is a `match` on the
 * refinement's base, and a `match` on a float or a struct scrutinee does not
 * lower natively — so leaving one in turns a program that lowered into one
 * that DECLINES. Measured, on a program containing no refinement constructor
 * call at all: a local named like the refinement, with a `.of` method of its
 * own, made the whole program non-native. That is the over-decline class
 * `examples_lower_natively` exists to catch, and it could not have caught this
 * one — the shape is not in examples/.
 *
 * The pre-scan that mints is deliberately scope-blind (it runs before Pass 1,
 * so a signature exists by the time a body is checked); this is the other half
 * of that trade. It runs after the body pass, where "used" means a call site
 * resolved to it WITH FULL SCOPE — the pre-scan's superset, minus the sites a
 * local shadowed and the arms `@if` dropped.
 *
 * Unlinking only, never freeing: the node is already owned by the program's
 * expansion pool, and a recorded type may still point into its body. Same
 * shape, and the same prog_owned caution, as drop_generics above.
 *
 * It covers the INVARIANT-struct constructors too, which
 * share the table: for those the routine unused case is not a shadowed name
 * but a construction whose arguments all FOLDED, deciding the invariant at
 * compile time and never calling the constructor at all. */
void
drop_unused_refine_ctors(tc_t *tc)
{
    velo_ast_node_t *program = (velo_ast_node_t *)tc->program;
    size_t out = 0;
    /* The unused constructors' tasks as a pointer-keyed set, so the sweep over
     * the program's items is not a scan of the table per item. */
    tc_ptrmap_t unused = {0};
    bool have_set = true;
    for (int k = 0; k < tc->nrefine_ctors; k++) {
        if (!tc->refine_ctors[k].used &&
            !tc_ptrmap_put(&unused, tc->refine_ctors[k].task, k)) {
            have_set = false;
            break;
        }
    }
    for (size_t i = 0; i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        bool dead = false;
        if (have_set) {
            dead = tc_ptrmap_get(&unused, d) >= 0;
        } else {
            for (int k = 0; k < tc->nrefine_ctors; k++) {
                dead = dead || (tc->refine_ctors[k].task == d &&
                                !tc->refine_ctors[k].used);
            }
        }
        /* prog_owned is the pool's receipt: an own() that failed under OOM
         * leaves the node reachable ONLY from items, so unlinking it there
         * would leave it reaped by nobody (drop_generics' caution). */
        if (dead && d->prog_owned) {
            continue;
        }
        program->items.items[out++] = d;
    }
    program->items.count = out;
    tc_ptrmap_free(&unused);
    /* AND THE `RefineError` IT DRAGGED IN. Resolving a constructor's
     * `-> <Refine> ! RefineError` synthesizes the ambient error struct in
     * Pass 1, and removing the constructor afterwards does not take it back:
     * a program that constructs nothing still emitted the struct, its
     * constructor and its copy helper (measured: 3831 bytes of C against 2883
     * for the same program without the shadowed `.of`), which is precisely
     * the claim "the constructor appears only when something calls it" that
     * this pass exists to keep true.
     *
     * Removed only when NOTHING LEFT MENTIONS THE NAME — a surviving
     * constructor, a user's own `-> T ! RefineError`, a match arm. The test is
     * blunt on purpose (see subtree_mentions): keeping a live declaration is
     * free, removing a referenced one is not. */
    velo_ast_node_t *ambient = NULL;
    for (size_t i = 0; i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_STRUCT_DECL && d->derived && d->prog_owned &&
            d->op == VELO_TOK_KW_ERROR && d->text_len == 11 &&
            memcmp(d->text, "RefineError", 11) == 0) {
            ambient = d;
            break;
        }
    }
    if (ambient == NULL ||
        subtree_mentions(program, ambient, "RefineError", 11)) {
        return;
    }
    out = 0;
    for (size_t i = 0; i < program->items.count; i++) {
        velo_ast_node_t *d = program->items.items[i];
        if (d != ambient) {
            program->items.items[out++] = d;
        }
    }
    program->items.count = out;
}
