/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_enum_of.c
 * @brief Checker: `<Enum>.of(n)`, an enum value from an int,
 *        `<Enum>.all()`, a `@flags` enum's every member, a value's `.name` /
 *        `.value`, and the tail of an enum's minted text task.
 *
 * The call is rewritten to a task minted in the language (an if-chain over
 * the members), so neither backend learns that `.of` exists: the same
 * expand-it-away answer the refinement constructor gives (typecheck_derive_
 * refine.c). A plain enum returns `<Enum> ! ValueError` (an int naming no
 * member is data, not a fault). An `@flags` enum is as strict: it returns the
 * union of the members inside the int (0 is the empty set) and fails when n is
 * not a union of members (a bit no member holds, a bit held only inside a
 * larger member, or a negative n). `<Enum>.all()` (`@flags` only) is minted
 * the same way: a task returning the bounded complement of the empty set,
 * so `int(E.all())` is the mask `~` already bounds every complement to.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/ast_module.h" /* velo_ast_private_reaches */
#include "velo/lang/mangle.h"
#include "velo/lang/meta.h"
#include "velo/lang/token.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"

/* The enum a `<Enum>.<name>` / `<mod>.<Enum>.<name>` callee names, or NULL
 * when the callee is not one: a local of that name, an enum member or method
 * named @p name, or no such enum. Scope-aware, like refine_of_target. */
static const velo_ast_node_t *
enum_named_target(tc_t *tc, const velo_ast_node_t *callee, const char *name)
{
    const velo_ast_node_t *b = callee->a;
    const velo_ast_node_t *ed = NULL;
    uint32_t nlen = (uint32_t)strlen(name);
    if (b == NULL || !name_eq(callee, name)) {
        return NULL;
    }
    if (b->kind == VELO_AST_IDENT &&
        sym_find(tc, b->text, b->text_len) == NULL) {
        ed = enum_lookup(tc, b->text, b->text_len);
    } else if (b->kind == VELO_AST_ATTR) {
        int mmod = tc_module_base(tc, b->a);
        if (mmod >= 0) {
            ed = module_member_enum(tc, mmod, b->text, b->text_len);
        }
    }
    if (ed != NULL && (enum_member_lookup(ed, name, nlen) != NULL ||
                       method_lookup(ed, name, nlen) != NULL)) {
        return NULL;
    }
    return ed;
}

const velo_ast_node_t *
enum_iterable_target(tc_t *tc, const velo_ast_node_t *n)
{
    if (n == NULL) {
        return NULL;
    }
    /* Only a name that would otherwise be unbound: a local, a const or a
     * task of that name keeps the meaning it has as a value. */
    if (n->kind == VELO_AST_IDENT &&
        sym_find(tc, n->text, n->text_len) == NULL &&
        const_lookup(tc, n->text, n->text_len) == NULL &&
        sig_lookup(tc, n->text, n->text_len) == NULL) {
        return enum_lookup(tc, n->text, n->text_len);
    }
    if (n->kind == VELO_AST_ATTR) {
        int mmod = tc_module_base(tc, n->a);
        if (mmod >= 0 &&
            module_member_const(tc, mmod, n->text, n->text_len) == NULL &&
            module_member_sig(tc, mmod, n->text, n->text_len) == NULL) {
            return module_member_enum(tc, mmod, n->text, n->text_len);
        }
    }
    return NULL;
}

/* Whether `for m in E` visits member @p i of @p ed: not an alias (a value an
 * earlier member already has), and in a `@flags` enum a single bit, so a
 * composite member (`RW = R | W`) and a zero member are left out, as Python's
 * Flag iteration leaves them. */
static bool
enum_member_iterated(const velo_ast_node_t *ed, size_t i, bool flags)
{
    int64_t v = ed->items.items[i]->ival;
    if (flags && (v <= 0 || (v & (v - 1)) != 0)) {
        return false;
    }
    for (size_t j = 0; j < i; j++) {
        if (ed->items.items[j]->ival == v) {
            return false;
        }
    }
    return true;
}

bool
enum_iterable_rewrite(tc_t *tc, velo_ast_node_t **slot,
                      const velo_ast_node_t *ed)
{
    velo_ast_node_t *orig = *slot;
    velo_ast_node_t *lst = derive_node(VELO_AST_LIST, orig);
    if (lst == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, orig, "out of memory");
        return false;
    }
    bool flags = enum_is_flags(ed);
    for (size_t i = 0; i < ed->items.count; i++) {
        if (!enum_member_iterated(ed, i, flags)) {
            continue;
        }
        const velo_ast_node_t *mem = ed->items.items[i];
        velo_ast_node_t *attr =
            derive_named(VELO_AST_ATTR, orig, mem->text, mem->text_len);
        velo_ast_node_t *base = velo_ast_clone(orig);
        if (attr == NULL || base == NULL) {
            velo_ast_free(attr);
            velo_ast_free(base);
            velo_ast_free(lst);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, orig, "out of memory");
            return false;
        }
        attr->a = base;
        if (!ast_items_append(&lst->items, attr)) {
            velo_ast_free(attr);
            velo_ast_free(lst);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, orig, "out of memory");
            return false;
        }
    }
    if (lst->items.count == 0) {
        velo_ast_free(lst);
        tc_fail(tc, VELO_ERROR_LANG_TYPE, orig,
                "enum '%.*s' has no member to iterate (a @flags enum "
                "visits its single-bit members)",
                (int)ed->text_len, ed->text);
        return false;
    }
    /* Handed to the program rather than freed in place, as every splice
     * here does: a recorded reference may still name it. */
    *slot = lst;
    if (!velo_ast_own((velo_ast_node_t *)tc->program, orig)) {
        velo_ast_free(orig);
    }
    return true;
}

const velo_ast_node_t *
enum_of_target(tc_t *tc, const velo_ast_node_t *callee)
{
    return enum_named_target(tc, callee, "of");
}

const velo_ast_node_t *
enum_all_target(tc_t *tc, const velo_ast_node_t *callee)
{
    return enum_named_target(tc, callee, "all");
}

/* `<Enum>.<member>` */
static velo_ast_node_t *
eo_member(const velo_ast_node_t *ed, const velo_ast_node_t *mem)
{
    velo_ast_node_t *attr =
        derive_named(VELO_AST_ATTR, ed, mem->text, mem->text_len);
    velo_ast_node_t *base = derive_ident(ed, ed->text, ed->text_len);
    if (attr == NULL || base == NULL) {
        velo_ast_free(attr);
        velo_ast_free(base);
        return NULL;
    }
    attr->a = base;
    return attr;
}

/* A block holding @p stmt (freed on failure). */
static velo_ast_node_t *
eo_block1(const velo_ast_node_t *at, velo_ast_node_t *stmt)
{
    velo_ast_node_t *blk = derive_node(VELO_AST_BLOCK, at);
    if (blk == NULL || !derive_stmt(blk, stmt)) {
        velo_ast_free(blk);
        return NULL;
    }
    return blk;
}

/* `fail ValueError(str(v), 1603)`, appended to @p body. */
static bool
eo_fail_stmt(tc_t *tc, const velo_ast_node_t *ed, velo_ast_node_t *body,
             const char *v_lex, uint32_t v_len, const char *err_lex,
             uint32_t err_len)
{
    velo_ast_node_t *call = derive_node(VELO_AST_CALL, ed);
    velo_ast_node_t *ctor = derive_named(VELO_AST_IDENT, ed, err_lex, err_len);
    velo_ast_node_t *text =
        derive_builtin_call(ed, "str", 3, derive_ident(ed, v_lex, v_len));
    velo_ast_node_t *code = derive_int(tc, ed, VELO_ERROR_ENUM_VALUE);
    velo_ast_node_t *fl = derive_node(VELO_AST_FAIL, ed);
    if (call == NULL || ctor == NULL || text == NULL || code == NULL ||
        fl == NULL) {
        velo_ast_free(call);
        velo_ast_free(ctor);
        velo_ast_free(text);
        velo_ast_free(code);
        velo_ast_free(fl);
        return false;
    }
    call->a = ctor;
    if (!derive_stmt(call, text)) {
        velo_ast_free(code);
        velo_ast_free(call);
        velo_ast_free(fl);
        return false;
    }
    if (!derive_stmt(call, code)) {
        velo_ast_free(call);
        velo_ast_free(fl);
        return false;
    }
    fl->a = call;
    return derive_stmt(body, fl);
}

/* The plain enum's body: `if v == <value>: return <Enum>.<member>` per
 * member, then `fail ValueError(str(v), 1603)`. */
static bool
eo_plain_body(tc_t *tc, const velo_ast_node_t *ed, velo_ast_node_t *body,
              const char *v_lex, uint32_t v_len, const char *err_lex,
              uint32_t err_len)
{
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *mem = ed->items.items[i];
        velo_ast_node_t *cond =
            derive_bin(ed, VELO_TOK_EQ, derive_ident(ed, v_lex, v_len),
                       derive_int(tc, ed, mem->ival));
        velo_ast_node_t *blk =
            eo_block1(ed, derive_return(ed, eo_member(ed, mem)));
        if (!derive_stmt(body, derive_if(ed, cond, blk, NULL, false))) {
            return false;
        }
    }
    return eo_fail_stmt(tc, ed, body, v_lex, v_len, err_lex, err_len);
}

/* The @flags body: `mut r: <Enum> = <M0> ^ <M0>` (the empty set) and
 * `mut cov: int = 0`, then `if (v & b) == b: r = r | <Enum>.<member>; cov =
 * cov | b` per member with bits, then `if cov != v: fail ValueError(str(v),
 * 1603)` (a bit no member covers, or a negative v), then `return r`. */
static bool
eo_flags_body(tc_t *tc, const velo_ast_node_t *ed, velo_ast_node_t *body,
              const char *v_lex, uint32_t v_len, const char *err_lex,
              uint32_t err_len)
{
    static const char r_name[] = "r" VELO_MANGLE_JOINT_INTERNAL "set";
    static const char c_name[] = "c" VELO_MANGLE_JOINT_INTERNAL "ov";
    const uint32_t r_len = (uint32_t)(sizeof r_name - 1);
    const uint32_t c_len = (uint32_t)(sizeof c_name - 1);
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    const char *r_lex = velo_ast_own_text(prog, r_name, r_len);
    const char *c_lex = velo_ast_own_text(prog, c_name, c_len);
    const char *int_lex = velo_ast_own_text(prog, "int", 3);
    if (r_lex == NULL || c_lex == NULL || int_lex == NULL ||
        ed->items.count == 0) {
        return false;
    }
    const velo_ast_node_t *m0 = ed->items.items[0];
    velo_ast_node_t *empty =
        derive_bin(ed, VELO_TOK_CARET, eo_member(ed, m0), eo_member(ed, m0));
    if (!derive_stmt(body, derive_let(ed, r_lex, r_len,
                                      derive_named(VELO_AST_TYPE, ed, ed->text,
                                                   ed->text_len),
                                      empty, true)) ||
        !derive_stmt(body,
                     derive_let(ed, c_lex, c_len,
                                derive_named(VELO_AST_TYPE, ed, int_lex, 3),
                                derive_int(tc, ed, 0), true))) {
        return false;
    }
    for (size_t i = 0; i < ed->items.count; i++) {
        const velo_ast_node_t *mem = ed->items.items[i];
        if (mem->ival == 0) {
            continue;
        }
        velo_ast_node_t *cond = derive_bin(
            ed, VELO_TOK_EQ,
            derive_bin(ed, VELO_TOK_AMP, derive_ident(ed, v_lex, v_len),
                       derive_int(tc, ed, mem->ival)),
            derive_int(tc, ed, mem->ival));
        velo_ast_node_t *set = derive_assign(
            ed, derive_ident(ed, r_lex, r_len),
            derive_bin(ed, VELO_TOK_PIPE, derive_ident(ed, r_lex, r_len),
                       eo_member(ed, mem)));
        velo_ast_node_t *cover = derive_assign(
            ed, derive_ident(ed, c_lex, c_len),
            derive_bin(ed, VELO_TOK_PIPE, derive_ident(ed, c_lex, c_len),
                       derive_int(tc, ed, mem->ival)));
        velo_ast_node_t *blk = eo_block1(ed, set);
        if (blk == NULL) {
            velo_ast_free(cover);
            velo_ast_free(cond);
            return false;
        }
        if (!derive_stmt(blk, cover)) {
            velo_ast_free(cond);
            velo_ast_free(blk);
            return false;
        }
        if (!derive_stmt(body, derive_if(ed, cond, blk, NULL, false))) {
            return false;
        }
    }
    velo_ast_node_t *gap =
        derive_bin(ed, VELO_TOK_NE, derive_ident(ed, c_lex, c_len),
                   derive_ident(ed, v_lex, v_len));
    velo_ast_node_t *fblk = derive_node(VELO_AST_BLOCK, ed);
    if (fblk == NULL ||
        !eo_fail_stmt(tc, ed, fblk, v_lex, v_len, err_lex, err_len)) {
        velo_ast_free(gap);
        velo_ast_free(fblk);
        return false;
    }
    if (!derive_stmt(body, derive_if(ed, gap, fblk, NULL, false))) {
        return false;
    }
    return derive_stmt(body, derive_return(ed, derive_ident(ed, r_lex, r_len)));
}

/* Does an item of the program declare the task @p minted (tc->item_idx,
 * synced by the caller)? */
static bool
item_task_named(const tc_t *tc, const char *minted, uint32_t mlen)
{
    for (int e = tc_items_idx_next(tc, -1, minted, mlen); e >= 0;
         e = tc_items_idx_next(tc, e, minted, mlen)) {
        if (tc->program->items.items[e]->kind == VELO_AST_TASK_DECL) {
            return true;
        }
    }
    return false;
}

/* Build and append the `.of` task of enum @p ed:
 *
 *     task <Enum>___I___of<mod>(v___I___arg: int) -> <Enum> ! ValueError
 *
 * Idempotent: a second `.of` site, or a
 * re-check of the same tree, finds the task by name. */
static velo_error_code_t
synthesize_enum_of_task(tc_t *tc, const velo_ast_node_t *ed)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    const char *minted = derived_task_lex(tc, ed, "of");
    if (minted == NULL) {
        goto oom;
    }
    const uint32_t mlen = (uint32_t)strlen(minted);
    if (!tc_items_idx_sync(tc)) {
        goto oom;
    }
    if (item_task_named(tc, minted, mlen)) {
        return VELO_SUCCESS;
    }
    const bool flags = enum_is_flags(ed);
    static const char arg_name[] = "v" VELO_MANGLE_JOINT_INTERNAL "arg";
    static const char doc[] = "\"\"\"Derived: the `.of` constructor of an "
                              "enum.\"\"\"";
    const uint32_t arg_len = (uint32_t)(sizeof arg_name - 1);
    const char *arg_lex = velo_ast_own_text(prog, arg_name, arg_len);
    const char *int_lex = velo_ast_own_text(prog, "int", 3);
    const char *err_lex = velo_ast_own_text(prog, "ValueError", 10);
    const char *doc_lex = velo_ast_own_text(prog, doc, sizeof doc - 1);
    const char *shown = tc_dotted_shown(tc, ed, "of", 2);
    if (arg_lex == NULL || int_lex == NULL || err_lex == NULL ||
        doc_lex == NULL || shown == NULL) {
        goto oom;
    }
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, ed);
    if (body == NULL) {
        goto oom;
    }
    if (!(flags ? eo_flags_body(tc, ed, body, arg_lex, arg_len, err_lex, 10)
                : eo_plain_body(tc, ed, body, arg_lex, arg_len, err_lex, 10))) {
        velo_ast_free(body);
        goto oom;
    }
    velo_ast_node_t *param = derive_named(VELO_AST_PARAM, ed, arg_lex, arg_len);
    velo_ast_node_t *pty = derive_named(VELO_AST_TYPE, ed, int_lex, 3);
    velo_ast_node_t *okty =
        derive_named(VELO_AST_TYPE, ed, ed->text, ed->text_len);
    velo_ast_node_t *task = derive_named(VELO_AST_TASK_DECL, ed, minted, mlen);
    velo_ast_node_t *ret = okty;
    if (okty != NULL) {
        velo_ast_node_t *errty = derive_named(VELO_AST_TYPE, ed, err_lex, 10);
        velo_ast_node_t *eu = derive_node(VELO_AST_ERRUNION_TYPE, ed);
        if (errty == NULL || eu == NULL) {
            velo_ast_free(errty);
            velo_ast_free(eu);
            velo_ast_free(okty);
            ret = NULL;
        } else {
            eu->a = okty;
            if (!derive_stmt(eu, errty)) {
                ret = NULL;
                okty = NULL; /* owned by eu, freed with it */
                velo_ast_free(eu);
                eu = NULL;
            } else {
                ret = eu;
            }
        }
    }
    if (param == NULL || pty == NULL || ret == NULL || task == NULL) {
        velo_ast_free(param);
        velo_ast_free(pty);
        velo_ast_free(ret);
        velo_ast_free(task);
        velo_ast_free(body);
        goto oom;
    }
    param->aux = VELO_AST_PARAM_NORMAL;
    param->a = pty;
    task->a = ret;
    task->b = body;
    task->doc = doc_lex;
    task->doc_len = (uint32_t)(sizeof doc - 1);
    task->derived = true;
    task->src_name = shown;
    task->src_name_len = (uint32_t)strlen(shown);
    if (!ast_items_append(&task->items, param)) {
        velo_ast_free(param);
        velo_ast_free(task);
        goto oom;
    }
    if (!program_append(tc, prog, task)) {
        velo_ast_free(task);
        goto oom;
    }
    if (velo_ast_own(prog, task)) {
        task->prog_owned = true;
    }
    return VELO_SUCCESS;
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, ed, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}

/* Build and append the `.all` task of `@flags` enum @p ed:
 *
 *     task <Enum>___I___all<mod>() -> <Enum>:
 *         return ~(<Enum>.<M0> ^ <Enum>.<M0>)
 *
 * The bounded complement of the empty set: every member's bits. Idempotent,
 * like the `.of` task. */
static velo_error_code_t
synthesize_enum_all_task(tc_t *tc, const velo_ast_node_t *ed)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    const char *minted = derived_task_lex(tc, ed, "all");
    if (minted == NULL) {
        goto oom;
    }
    const uint32_t mlen = (uint32_t)strlen(minted);
    if (!tc_items_idx_sync(tc)) {
        goto oom;
    }
    if (item_task_named(tc, minted, mlen)) {
        return VELO_SUCCESS;
    }
    static const char doc[] = "\"\"\"Derived: the `.all` value of a flags "
                              "enum.\"\"\"";
    const char *doc_lex = velo_ast_own_text(prog, doc, sizeof doc - 1);
    const char *shown = tc_dotted_shown(tc, ed, "all", 3);
    if (doc_lex == NULL || shown == NULL) {
        goto oom;
    }
    const velo_ast_node_t *m0 = ed->items.items[0];
    velo_ast_node_t *full = derive_unary(
        ed, VELO_TOK_TILDE,
        derive_bin(ed, VELO_TOK_CARET, eo_member(ed, m0), eo_member(ed, m0)));
    velo_ast_node_t *body = eo_block1(ed, derive_return(ed, full));
    velo_ast_node_t *ret =
        derive_named(VELO_AST_TYPE, ed, ed->text, ed->text_len);
    velo_ast_node_t *task = derive_named(VELO_AST_TASK_DECL, ed, minted, mlen);
    if (body == NULL || ret == NULL || task == NULL) {
        velo_ast_free(body);
        velo_ast_free(ret);
        velo_ast_free(task);
        goto oom;
    }
    task->a = ret;
    task->b = body;
    task->doc = doc_lex;
    task->doc_len = (uint32_t)(sizeof doc - 1);
    task->derived = true;
    task->src_name = shown;
    task->src_name_len = (uint32_t)strlen(shown);
    if (!program_append(tc, prog, task)) {
        velo_ast_free(task);
        goto oom;
    }
    if (velo_ast_own(prog, task)) {
        task->prog_owned = true;
    }
    return VELO_SUCCESS;
oom:
    tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, ed, "out of memory");
    return VELO_ERROR_OUT_OF_MEMORY;
}

/* Syntactic, like the refinement scan: a local shadowing the enum's name still
 * mints a task nobody calls (the call site resolves with full scope). */
static velo_ast_visit_t
mint_enum_of_visit(const velo_ast_node_t *node, void *ctx)
{
    tc_t *tc = ctx;
    if (tc->failed) {
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_CALL && node->a != NULL &&
        node->a->kind == VELO_AST_ATTR) {
        const velo_ast_node_t *ed = enum_of_target(tc, node->a);
        if (ed != NULL && synthesize_enum_of_task(tc, ed) != VELO_SUCCESS) {
            return VELO_AST_VISIT_SKIP;
        }
        /* `.all` is minted for a `@flags` enum only; on a plain one the
         * call site reports it (check_enum_all_call). */
        ed = enum_all_target(tc, node->a);
        if (ed != NULL && enum_is_flags(ed) && ed->items.count > 0 &&
            synthesize_enum_all_task(tc, ed) != VELO_SUCCESS) {
            return VELO_AST_VISIT_SKIP;
        }
    }
    return VELO_AST_VISIT_DESCEND;
}

/* Mint the `.of` / `.all` task of every enum a call under @p node names. Before
 * Pass 1 (mint_ctor_pass), so the signature is collected with every other
 * task's. */
void
mint_enum_of_walk(tc_t *tc, const velo_ast_node_t *node)
{
    (void)velo_ast_visit(node, mint_enum_of_visit, tc);
}

/* `<Enum>.of(n)`: check the argument is an int, then rewrite the callee ATTR
 * into the IDENT of the minted task and check the call as an ordinary one. */
type_t
check_enum_of_call(tc_t *tc, const velo_ast_node_t *node,
                   velo_ast_node_t *callee, const velo_ast_node_t *ed)
{
    if (ed->mod_id != tc->cur_mod &&
        velo_ast_name_is_private(ed->text, ed->text_len) &&
        !velo_ast_private_reaches(tc->program, ed->mod_id, tc->cur_mod)) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                "'%.*s' is private to its module", (int)ed->text_len, ed->text);
        return scalar(TY_ANY);
    }
    if (node->items.count != 1) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s.of' takes exactly one argument, got %zu",
                (int)ed->text_len, ed->text, node->items.count);
        return scalar(TY_ANY);
    }
    type_t at = check_expr(tc, node->items.items[0]);
    if (tc->failed) {
        return scalar(TY_ANY);
    }
    if (at.kind != TY_INT) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node->items.items[0],
                "'%.*s.of' expects int, got %s", (int)ed->text_len, ed->text,
                tn(at));
        return scalar(TY_ANY);
    }
    const char *minted = derived_task_lex(tc, ed, "of");
    if (minted == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    const uint32_t mlen = (uint32_t)strlen(minted);
    const tc_sig_t *sig = sig_lookup_any(tc, minted, mlen);
    if (sig == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s.of' has no constructor task", (int)ed->text_len,
                ed->text);
        return scalar(TY_ANY);
    }
    /* The type the call was written on (`Mode` of `Mode.of`), for the
     * compiler queries: the rewrite below detaches that base. */
    callee->named_decl = ed;
    if (!velo_ast_own((velo_ast_node_t *)tc->program, callee->a)) {
        /* the orphan leaks under OOM; the rewrite still stands */
    }
    callee->a = NULL;
    callee->kind = VELO_AST_IDENT;
    callee->text = minted;
    callee->text_len = mlen;
    callee->aux = -1;
    return check_task_sig_call(tc, node, callee, sig, NULL, 0);
}

/* `<Enum>.all()`: a `@flags` enum's every member, as one value. Rewrites the
 * callee into the IDENT of the minted task, like `.of`. */
type_t
check_enum_all_call(tc_t *tc, const velo_ast_node_t *node,
                    velo_ast_node_t *callee, const velo_ast_node_t *ed)
{
    if (ed->mod_id != tc->cur_mod &&
        velo_ast_name_is_private(ed->text, ed->text_len) &&
        !velo_ast_private_reaches(tc->program, ed->mod_id, tc->cur_mod)) {
        tc_fail(tc, VELO_ERROR_LANG_NAME, node,
                "'%.*s' is private to its module", (int)ed->text_len, ed->text);
        return scalar(TY_ANY);
    }
    if (!enum_is_flags(ed)) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s.all()' needs a @flags enum: '%.*s' is a plain enum, "
                "whose members are alternatives, not bits",
                (int)ed->text_len, ed->text, (int)ed->text_len, ed->text);
        return scalar(TY_ANY);
    }
    if (node->items.count != 0) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "'%.*s.all' takes no arguments, got %zu", (int)ed->text_len,
                ed->text, node->items.count);
        return scalar(TY_ANY);
    }
    const char *minted = derived_task_lex(tc, ed, "all");
    if (minted == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    const uint32_t mlen = (uint32_t)strlen(minted);
    const tc_sig_t *sig = sig_lookup_any(tc, minted, mlen);
    if (sig == NULL) {
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node, "'%.*s.all' has no task",
                (int)ed->text_len, ed->text);
        return scalar(TY_ANY);
    }
    /* The type the call was written on (`Perm` of `Perm.all`), for the
     * compiler queries: the rewrite below detaches that base. */
    callee->named_decl = ed;
    if (!velo_ast_own((velo_ast_node_t *)tc->program, callee->a)) {
        /* the orphan leaks under OOM; the rewrite still stands */
    }
    callee->a = NULL;
    callee->kind = VELO_AST_IDENT;
    callee->text = minted;
    callee->text_len = mlen;
    callee->aux = -1;
    return check_task_sig_call(tc, node, callee, sig, NULL, 0);
}

/* A program-owned lexeme for @p s. */
static const char *
eo_lex(tc_t *tc, const char *s)
{
    return velo_ast_own_text((velo_ast_node_t *)tc->program, s, strlen(s));
}

/* `<name> = <value>` as a statement. */
static velo_ast_node_t *
eo_set(const velo_ast_node_t *at, const char *name, velo_ast_node_t *value)
{
    return derive_assign(at, derive_ident(at, name, (uint32_t)strlen(name)),
                         value);
}

bool
enum_default_text_tail(tc_t *tc, const velo_ast_node_t *ed,
                       velo_ast_node_t *body, const char *v_lex, bool ident)
{
    const char *s_lex = eo_lex(tc, "s");
    const char *sep_lex = eo_lex(tc, "sep");
    const char *rest_lex = eo_lex(tc, "rest");
    const char *int_lex = eo_lex(tc, "int");
    const char *str_lex = eo_lex(tc, "str");
    if (s_lex == NULL || sep_lex == NULL || rest_lex == NULL ||
        int_lex == NULL || str_lex == NULL) {
        return false;
    }
    bool ok = true;
    if (enum_is_flags(ed)) {
        /* Python's Flag text for a union no member names: `Perm.R|W`, its
         * single-bit members in declaration order, once every bit is
         * accounted for. */
        ok = ok &&
             derive_stmt(body,
                         derive_let(ed, s_lex, 1,
                                    derive_named(VELO_AST_TYPE, ed, str_lex, 3),
                                    derive_string(tc, ed, "", 0), true));
        ok = ok &&
             derive_stmt(body,
                         derive_let(ed, sep_lex, 3,
                                    derive_named(VELO_AST_TYPE, ed, str_lex, 3),
                                    derive_string(tc, ed, "", 0), true));
        ok = ok &&
             derive_stmt(
                 body,
                 derive_let(ed, rest_lex, 4,
                            derive_named(VELO_AST_TYPE, ed, int_lex, 3),
                            derive_builtin_call(ed, int_lex, 3,
                                                derive_ident(ed, v_lex, 1)),
                            true));
        for (size_t i = 0; ok && i < ed->items.count; i++) {
            const velo_ast_node_t *mem = ed->items.items[i];
            if (!enum_member_iterated(ed, i, true)) {
                continue;
            }
            velo_ast_node_t *then = derive_node(VELO_AST_BLOCK, ed);
            ok = derive_stmt(
                     then,
                     eo_set(ed, s_lex,
                            derive_bin(ed, VELO_TOK_PLUS,
                                       derive_bin(ed, VELO_TOK_PLUS,
                                                  derive_ident(ed, s_lex, 1),
                                                  derive_ident(ed, sep_lex, 3)),
                                       derive_string(tc, ed, mem->text,
                                                     mem->text_len)))) &&
                 derive_stmt(then, eo_set(ed, sep_lex,
                                          derive_string(tc, ed, "|", 1))) &&
                 derive_stmt(then,
                             eo_set(ed, rest_lex,
                                    derive_bin(ed, VELO_TOK_MINUS,
                                               derive_ident(ed, rest_lex, 4),
                                               derive_int(tc, ed, mem->ival))));
            velo_ast_node_t *cond = derive_bin(
                ed, VELO_TOK_NE,
                derive_bin(ed, VELO_TOK_AMP, derive_ident(ed, rest_lex, 4),
                           derive_int(tc, ed, mem->ival)),
                derive_int(tc, ed, 0));
            if (!ok) {
                velo_ast_free(then);
                velo_ast_free(cond);
                break;
            }
            /* derive_if takes then and cond, freeing both on failure */
            ok = derive_stmt(body, derive_if(ed, cond, then, NULL, false));
        }
        if (ok) {
            /* if rest == 0: if s != "": return "Perm." + s (ident: s) */
            velo_ast_node_t *inner = derive_node(VELO_AST_BLOCK, ed);
            ok = derive_stmt(
                inner,
                derive_return(
                    ed, ident ? derive_ident(ed, s_lex, 1)
                              : derive_bin(ed, VELO_TOK_PLUS,
                                           derive_string3(tc, ed, ed->text,
                                                          ed->text_len, ".", 1,
                                                          "", 0),
                                           derive_ident(ed, s_lex, 1))));
            velo_ast_node_t *outer = derive_node(VELO_AST_BLOCK, ed);
            if (!ok) {
                velo_ast_free(inner);
                velo_ast_free(outer);
                return false;
            }
            ok = derive_stmt(outer,
                             derive_if(ed,
                                       derive_bin(ed, VELO_TOK_NE,
                                                  derive_ident(ed, s_lex, 1),
                                                  derive_string(tc, ed, "", 0)),
                                       inner, NULL, false));
            if (!ok) {
                velo_ast_free(outer);
                return false;
            }
            ok = derive_stmt(body,
                             derive_if(ed,
                                       derive_bin(ed, VELO_TOK_EQ,
                                                  derive_ident(ed, rest_lex, 4),
                                                  derive_int(tc, ed, 0)),
                                       outer, NULL, false));
        }
    }
    /* `return "<Enum>(<n>)"`: a plain enum's safety net (no value of one
     * names no member), a @flags value's real text; `.name` has none. */
    if (ident) {
        return ok && derive_stmt(
                         body, derive_return(ed, derive_string(tc, ed, "", 0)));
    }
    return ok &&
           derive_stmt(
               body,
               derive_return(
                   ed,
                   derive_bin(
                       ed, VELO_TOK_PLUS,
                       derive_bin(ed, VELO_TOK_PLUS,
                                  derive_string3(tc, ed, ed->text, ed->text_len,
                                                 "(", 1, "", 0),
                                  derive_builtin_call(
                                      ed, str_lex, 3,
                                      derive_builtin_call(
                                          ed, int_lex, 3,
                                          derive_ident(ed, v_lex, 1)))),
                       derive_string(tc, ed, ")", 1))));
}

void
enum_mark_rendered(type_t t)
{
    if (t.kind == TY_ENUM) {
        if (t.sdecl != NULL) {
            ((velo_ast_node_t *)t.sdecl)->rendered = true;
        }
        return;
    }
    if (t.elem != NULL) {
        enum_mark_rendered(*t.elem);
    }
    if (t.key != NULL) {
        enum_mark_rendered(*t.key);
    }
    if (t.kind == TY_TUPLE) {
        for (uint32_t i = 0; t.elems != NULL && i < t.nelems; i++) {
            if (t.elems[i] != NULL) {
                enum_mark_rendered(*t.elems[i]);
            }
        }
    }
}

bool
enum_name_value_attr(const velo_ast_node_t *ed, const velo_ast_node_t *attr)
{
    if (!name_eq(attr, "name") && !name_eq(attr, "value")) {
        return false;
    }
    return enum_member_lookup(ed, attr->text, attr->text_len) == NULL &&
           method_lookup(ed, attr->text, attr->text_len) == NULL;
}

/* `c.name` is a call of the minted ident task, `c.value` of `int` (a str
 * enum's: its minted text task, the declared string): the ATTR @p node
 * becomes that CALL over its own base, so neither backend learns either
 * name. */
type_t
check_enum_name_value(tc_t *tc, velo_ast_node_t *node,
                      const velo_ast_node_t *ed)
{
    const bool is_name = name_eq(node, "name");
    uint32_t mask = 0;
    (void)velo_lang_meta_enum_derives(ed, &mask, NULL);
    const bool str_enum = (mask & VELO_LANG_META_DERIVE_STR) != 0;
    const type_t rt = scalar(is_name || str_enum ? TY_STRING : TY_INT);
    if (tc->quiet) {
        return rt;
    }
    const bool builtin = !is_name && !str_enum;
    const char *fn = NULL;
    if (is_name) {
        fn = derived_task_lex(tc, ed, "ident");
    } else if (str_enum) {
        fn = enum_name_task_lex(tc, ed);
    } else {
        fn = eo_lex(tc, "int");
    }
    if (fn == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    const uint32_t fl = (uint32_t)strlen(fn);
    if (!builtin && sig_lookup_any(tc, fn, fl) == NULL) {
        /* Not minted: another type of the enum's module spells the same
         * name (enum_name_shared). */
        tc_fail(tc, VELO_ERROR_LANG_TYPE, node,
                "enum '%.*s' has no .%.*s here: another type of the same "
                "name is in scope; rename one",
                (int)ed->text_len, ed->text, (int)node->text_len, node->text);
        return scalar(TY_ANY);
    }
    velo_ast_node_t *callee = derive_ident(node, fn, fl);
    if (callee == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    if (builtin) {
        velo_ast_pin_builtin_callee(callee);
    }
    velo_ast_node_t *base = node->a;
    node->kind = VELO_AST_CALL;
    node->op = 0;
    node->aux = -1;
    node->a = callee;
    node->text = NULL;
    node->text_len = 0;
    node->items.count = 0;
    if (!ast_items_append(&node->items, base)) {
        velo_ast_free(callee);
        node->a = base; /* freed with the node */
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, node, "out of memory");
        return scalar(TY_ANY);
    }
    /* checked through check_call directly: stamp the type here, as
     * build_dunder_call does */
    type_t ret = check_call(tc, node);
    record_node_type(tc, node, ret);
    return ret;
}
