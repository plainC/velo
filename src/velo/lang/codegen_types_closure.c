/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file codegen_types_closure.c
 * @brief C backend, native types: function values, lambdas and closures.
 *
 * Function-type signatures and slots, task-as-value checks, and the lambda /
 * closure registry (registration walks, finalizer).
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h> /* realloc/free (the growable closure registry) */
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/ast_bind.h"
#include "velo/lang/capture_plan.h"
#include "velo/lang/codegen_classify_internal.h"
#include "velo/lang/codegen_feature_internal.h"
#include "velo/lang/codegen_internal.h" /* cg_t + the cx builders */
#include "velo/lang/codegen_types_internal.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"

/* The ctype of one signature POSITION (a parameter or the return) lowers:
 * native, and a VALUE -- not a task's "returns nothing" (CT_VOID: a
 * function value yielding None has no C value to return through the pair),
 * not a fallible result (CT_ERRUNION: the function-type grammar cannot
 * spell `! E`, and a fallible task read as a value would make every call
 * through it skip the latch -- codegen_eq.c's eu arms rest on this), and
 * not the untyped CT_OTHER. */
static bool
fn_pos_native(const struct velo_lang_type *t)
{
    cg_ctype_t ct = ctype_of_type(t);
    return ct_is_native(ct) && ct != CT_VOID && ct != CT_ERRUNION &&
           ct != CT_OTHER && !type_mentions_any(t);
}

/* The mangle of function type @p t (`Func`, the count, each parameter, the
 * return through mangle_ctype_walk, joined by VELO_MANGLE_JOINT_GENERIC), into
 * @p buf. False when it does not fit @p cap (such a type is not native). */
static bool
fn_sig_mangle(cg_t *cg, const struct velo_lang_type *t, char *buf, size_t cap)
{
    if (cap == 0) {
        return false;
    }
    buf[0] = '\0';
    cg_mangle_sink_t s = {.buf = buf, .cap = cap};
    mangle_ctype_walk(&s, cg, t);
    return !s.cut;
}

int
fn_sig_index(const cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL || t->kind != VELO_LT_FUNC || t->elem == NULL) {
        return -1;
    }
    char m[VELO_CG_FNSIG_MANGLE_MAX];
    /* The mangler takes a mutable cg for its struct-instance lookups but
     * writes nothing into it; the registry is read-only here. */
    if (!fn_sig_mangle((cg_t *)cg, t, m, sizeof m)) {
        return -1;
    }
    for (int i = 0; i < cg->nfnsigs; i++) {
        if (strcmp(cg->fnsigs[i].mangle, m) == 0) {
            return i;
        }
    }
    return -1;
}

/* Every position of function type @p t (return and parameters) lowers
 * natively, recursively; the registry is not asked. */
static bool
fn_positions_native(const cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL || t->kind != VELO_LT_FUNC || t->elem == NULL) {
        return false; /* an opaque `Func`, or no recorded type at all */
    }
    if (!fn_pos_native(tsubst_resolve(t->elem))) {
        return false;
    }
    for (uint32_t i = 0; i < t->nelems; i++) {
        const struct velo_lang_type *p =
            t->elems != NULL ? tsubst_resolve(t->elems[i]) : NULL;
        if (!fn_pos_native(p)) {
            return false;
        }
        /* A function-typed position must itself be a registered native
         * signature (its typedef precedes this one's: fn_sig_register
         * recurses into positions first). */
        if (ctype_of_type(p) == CT_FUNC && !fn_positions_native(cg, p)) {
            return false;
        }
    }
    const struct velo_lang_type *r = tsubst_resolve(t->elem);
    if (ctype_of_type(r) == CT_FUNC && !fn_positions_native(cg, r)) {
        return false;
    }
    return true;
}

bool
fn_type_native(const cg_t *cg, const struct velo_lang_type *t)
{
    return fn_positions_native(cg, t) && fn_sig_index(cg, t) >= 0;
}

/* Is @p t a function type that lowers in every position yet whose signature
 * mangle is past VELO_CG_FNSIG_MANGLE_MAX (so fn_sig_index can never find
 * it)? A None / fallible / non-native position is its own reason, not this. */
bool
fn_sig_past_cap(const cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL || t->kind != VELO_LT_FUNC || t->elem == NULL ||
        !fn_positions_native(cg, t)) {
        return false;
    }
    char m[VELO_CG_FNSIG_MANGLE_MAX];
    return !fn_sig_mangle((cg_t *)cg, t, m, sizeof m);
}

const char *
fn_type_decline(const cg_t *cg, const struct velo_lang_type *t,
                const char *wider)
{
    if (fn_type_native(cg, t)) {
        return NULL;
    }
    _Static_assert(VELO_CG_FNSIG_MANGLE_MAX == 512,
                   "the decline text below names the cap");
    if (fn_sig_past_cap(cg, t)) {
        return "a function type's mangled signature is past the "
               "512-byte name cap (VELO_CG_FNSIG_MANGLE_MAX)";
    }
    return wider;
}

const char *
task_value_decline_reason(const cg_t *cg, const velo_ast_node_t *use,
                          const velo_ast_node_t *t)
{
    if (decl_is_extern(t)) {
        /* An `@extern` has no emitted `velo_user_<t>` for a thunk to forward
         * to (the call site routes to the C symbol / a velo_extwrap_
         * wrapper), so the thunk was uncompilable C. The checker now refuses
         * this read; kept as a by-name backstop. */
        return "an '@extern' function is read as a function value";
    }
    for (size_t i = 0; i < t->items.count; i++) {
        const velo_ast_node_t *p = t->items.items[i];
        if (p->aux != VELO_AST_PARAM_NORMAL || p->op == VELO_TOK_STAR) {
            return "a task with a default / keyword-only / *args / **kwargs "
                   "parameter is read as a function value (a value carries "
                   "no parameter names or defaults)";
        }
    }
    if (t->is_generator) {
        /* A fallback since the checker refuses a generator read
         * as a value, so a checked program never reaches this decline.
         * The thunk would call the generator's eager driver while the VM
         * fails the call ("a generator yield escaped its driver"): a
         * DIVERGENCE, not a decline, if admitted. */
        return "a generator task is read as a function value";
    }
    if (!task_emits_plain_fn(cg, t) && fnval_unit_is_separate(cg)) {
        return "a parking task is read as a function value in a library or "
               "module unit (a spawn entry is numbered per unit, so its "
               "record cannot cross into another)";
    }
    if (!task_emits_plain_fn(cg, t) &&
        !(t->b != NULL && task_is_async_eff(cg, t->mod_id, t))) {
        /* A parking task is a value through its spawn entry (its thunk is
         * never called: fnval_spawn_id); any other task without a plain
         * symbol has neither. */
        return "a task that lowers only as a state-machine run_fn is read as "
               "a function value, and its call does not wait (no spawn "
               "entry reaches it)";
    }
    return fn_type_decline(
        cg, use != NULL ? use->rtype : NULL,
        "a task used as a function value has a signature the native "
        "function-value ABI does not lower (a fallible or None "
        "return, or a parameter type that is not native)");
}

/* True when task @p t can be a native function VALUE read as @p use (its
 * IDENT / ATTR node): every parameter is a plain positional one and the
 * read's function type passes fn_type_native. The thunk / value sites assume
 * exactly this. */
static bool
task_value_native(const cg_t *cg, const velo_ast_node_t *use,
                  const velo_ast_node_t *t)
{
    return task_value_decline_reason(cg, use, t) == NULL;
}

const struct velo_lang_type *
param_type(const velo_ast_node_t *p)
{
    if (p == NULL) {
        return NULL;
    }
    if (p->rtype != NULL) {
        return p->rtype;
    }
    return p->a != NULL ? p->a->rtype : NULL;
}

bool
fn_value_fits_slot(const cg_t *cg, const struct velo_lang_type *slot,
                   const velo_ast_node_t *value)
{
    if (value == NULL || ctype_of(value) != CT_FUNC) {
        return true;
    }
    if (slot == NULL) {
        /* No recorded slot type: a FRESH binding (`g = k.f`, an unannotated
         * `name = expr` the checker types from its value), whose slot IS
         * the value's own signature. A store into an EXISTING local or a
         * field carries the target's stamp (probed: `mut g: (int) -> float
         * = ...; g = inc` declines through this rule). */
        return true;
    }
    int si = fn_sig_index(cg, slot);
    return si >= 0 && si == fn_sig_index(cg, value->rtype);
}

const char *
fn_value_slot_decline(const cg_t *cg, const struct velo_lang_type *slot,
                      const velo_ast_node_t *value, const char *wider)
{
    if (fn_value_fits_slot(cg, slot, value)) {
        return NULL;
    }
    _Static_assert(VELO_CG_FNSIG_MANGLE_MAX == 512,
                   "the decline text below names the cap");
    if (fn_sig_past_cap(cg, slot) || fn_sig_past_cap(cg, value->rtype)) {
        return "a function type's mangled signature is past the "
               "512-byte name cap (VELO_CG_FNSIG_MANGLE_MAX)";
    }
    return wider;
}

bool
call_value_args_match(const cg_t *cg, const velo_ast_node_t *n)
{
    const struct velo_lang_type *ft =
        n->a != NULL ? tsubst_resolve(n->a->rtype) : NULL;
    if (ft == NULL || ft->kind != VELO_LT_FUNC || ft->elems == NULL ||
        ft->nelems != n->items.count) {
        return ft != NULL && ft->kind == VELO_LT_FUNC && ft->nelems == 0 &&
               n->items.count == 0;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        const velo_ast_node_t *a = n->items.items[i];
        const struct velo_lang_type *pt = tsubst_resolve(ft->elems[i]);
        if (a->kind == VELO_AST_KWARG) {
            return false;
        }
        cg_ctype_t act = ctype_of(a);
        cg_ctype_t pct = ctype_of_type(pt);
        if ((act == CT_STRUCT || a->kind == VELO_AST_NONE) &&
            ct_is_cgproto(pct)) {
            /* a struct or the None literal into a sum / protocol parameter:
             * the emitter wraps it (lower_native_expr_to_t), as a task
             * call's argument is */
            continue;
        }
        if (act == CT_INT && pct == CT_FLOAT) {
            /* an int into a float parameter: C converts it at the typed
             * call, the VM's int -> float widening */
            continue;
        }
        if (act != pct) {
            return false; /* a widening: not position-equal */
        }
        if (act == CT_STRUCT &&
            (pt == NULL || expr_struct(a) != tsubst_resolve(pt)->sdecl)) {
            return false;
        }
        if (act == CT_FUNC &&
            fn_sig_index(cg, a->rtype) != fn_sig_index(cg, pt)) {
            return false;
        }
    }
    return true;
}

/* The capture index of @p cs argument name @p a names, or -1. */
static int
lambda_arg_capture(const velo_lang_capture_set_t *cs, const velo_ast_node_t *a)
{
    for (uint32_t c = 0; c < cs->count; c++) {
        if (cs->caps[c].name_len == a->text_len &&
            memcmp(cs->caps[c].name, a->text, a->text_len) == 0) {
            return (int)c;
        }
    }
    return -1;
}

/* @ref lambda_forward_call (codegen_types_internal.h). */
const velo_ast_node_t *
lambda_forward_call(const cg_t *cg, int li, const velo_ast_node_t **callee)
{
    const velo_ast_node_t *lam = cg->lambdas[li];
    const velo_ast_node_t *encl = cg->lambda_tasks[li];
    const velo_ast_node_t *body = lam->a;
    if (encl == NULL || body == NULL || body->kind != VELO_AST_CALL ||
        body->items.count > VELO_AST_BIND_MAX) {
        return NULL;
    }
    const velo_ast_node_t *c = callee_task_decl(cg, encl->mod_id, body);
    if (c == NULL || c->kind != VELO_AST_TASK_DECL || c->b == NULL ||
        c->is_generator || decl_is_extern(c) ||
        c->items.count != body->items.count) {
        return NULL;
    }
    /* The arm hands back the task's result unconverted: a lambda whose own
     * return converts it (an int into a float, a struct into a sum) is not
     * a forwarder. */
    const struct velo_lang_type *lft = tsubst_resolve(lam->rtype);
    if (lft == NULL || !velo_lang_type_eq(tsubst_resolve(lft->elem),
                                          tsubst_resolve(task_ret_type(c)))) {
        return NULL;
    }
    for (size_t i = 0; i < c->items.count; i++) {
        const velo_ast_node_t *p = c->items.items[i];
        if (p->aux != VELO_AST_PARAM_NORMAL || p->op == VELO_TOK_STAR) {
            return NULL;
        }
    }
    const velo_lang_capture_set_t *cs = cg_lambda_caps(cg, lam);
    if (cs == NULL) {
        return NULL;
    }
    unsigned uses[VELO_AST_BIND_MAX] = {0};
    if (lam->items.count > VELO_AST_BIND_MAX) {
        return NULL;
    }
    for (size_t i = 0; i < body->items.count; i++) {
        const velo_ast_node_t *a = body->items.items[i];
        if (a->kind != VELO_AST_IDENT) {
            return NULL; /* a KWARG, or an expression the arm cannot spell */
        }
        int k = lambda_arg_param(lam, a);
        if (k >= 0 && k < VELO_AST_BIND_MAX) {
            uses[k]++;
        } else if (lambda_arg_capture(cs, a) < 0) {
            return NULL;
        }
    }
    for (size_t k = 0; k < lam->items.count; k++) {
        if (uses[k] != 1) {
            return NULL;
        }
    }
    if (callee != NULL) {
        *callee = c;
    }
    return body;
}

/* @ref lambda_arg_param (codegen_types_internal.h). */
int
lambda_arg_param(const velo_ast_node_t *lam, const velo_ast_node_t *a)
{
    for (size_t k = 0; k < lam->items.count; k++) {
        const velo_ast_node_t *p = lam->items.items[k];
        if (p->text_len == a->text_len &&
            memcmp(p->text, a->text, a->text_len) == 0) {
            return (int)k;
        }
    }
    return -1;
}

/* A target's effects within the slot's: positions are the registry entry's
 * question, this one is the effect set's (DEC-FX-3). */
static bool
fn_effects_fit(const struct velo_lang_type *slot,
               const struct velo_lang_type *value)
{
    slot = tsubst_resolve(slot);
    value = tsubst_resolve(value);
    return slot != NULL && value != NULL &&
           (value->effects & ~slot->effects) == 0;
}

/* @ref fnval_unit_is_separate (codegen_types_internal.h). */
bool
fnval_unit_is_separate(const cg_t *cg)
{
    return cg->lib_mode || cg->module_mode;
}

/* @ref fnval_spawn_id (codegen_types_internal.h). */
int
fnval_spawn_id(const cg_t *cg, int li, int vi)
{
    if (li >= 0) {
        const velo_ast_node_t *c = NULL;
        return lambda_forward_call(cg, li, &c) != NULL &&
                       task_is_async_eff(cg, c->mod_id, c)
                   ? li + 1
                   : 0;
    }
    if (vi < 0 || vi >= cg->nvalue_tasks) {
        return 0;
    }
    const velo_ast_node_t *t = cg->value_tasks[vi];
    return t->b != NULL && task_is_async_eff(cg, t->mod_id, t)
               ? cg->nlambdas + vi + 1
               : 0;
}

/* @ref fnval_call_arms (codegen_types_internal.h). */
size_t
fnval_call_arms(const cg_t *cg, const velo_ast_node_t *call,
                cg_fnval_arm_t *out, size_t cap, bool candidates)
{
    if (call == NULL || call->kind != VELO_AST_CALL || call->a == NULL ||
        ctype_of(call->a) != CT_FUNC) {
        return 0;
    }
    const struct velo_lang_type *ft = call->a->rtype;
    int si = fn_sig_index(cg, ft);
    if (si < 0) {
        return 0;
    }
    size_t n = 0;
    for (int li = 0; li < cg->nlambdas; li++) {
        const velo_ast_node_t *lam = cg->lambdas[li];
        const velo_ast_node_t *c = NULL;
        if (fn_sig_index(cg, lam->rtype) != si ||
            !fn_effects_fit(ft, lam->rtype)) {
            continue;
        }
        const velo_ast_node_t *fwd = lambda_forward_call(cg, li, &c);
        if (fwd == NULL ||
            (!candidates && !task_is_async_eff(cg, c->mod_id, c))) {
            continue;
        }
        if (n < cap) {
            out[n] = (cg_fnval_arm_t){c, fwd, li, li + 1};
        }
        n++;
    }
    for (int vi = 0; vi < cg->nvalue_tasks; vi++) {
        const velo_ast_node_t *t = cg->value_tasks[vi];
        if (t->b == NULL || fn_sig_index(cg, cg->value_task_types[vi]) != si ||
            !fn_effects_fit(ft, cg->value_task_types[vi]) ||
            (!candidates && !task_is_async_eff(cg, t->mod_id, t))) {
            continue;
        }
        if (n < cap) {
            out[n] = (cg_fnval_arm_t){t, call, -1, cg->nlambdas + vi + 1};
        }
        n++;
    }
    return n;
}

/* @ref node_is_fnval_async_call (codegen_types_internal.h). */
bool
node_is_fnval_async_call(const cg_t *cg, const velo_ast_node_t *n)
{
    return fnval_call_arms(cg, n, NULL, 0, /*candidates=*/false) > 0;
}

/* The index of lambda @p lam in the program-order registry (names its emitted
 * velo_cglambda_<i>), or -1 if not registered. */
int
lambda_index(const cg_t *cg, const velo_ast_node_t *lam)
{
    for (int i = 0; i < cg->nlambdas; i++) {
        if (cg->lambdas[i] == lam) {
            return i;
        }
    }
    return -1;
}

/* Append to a growable closure-registry array (no program
 * cap). @p arr / @p cap / @p n describe the array; @p par, when non-NULL, is
 * a parallel array sharing @p cap and is grown with it. A failed grow
 * cg_fails (the compile stops) and appends nothing. */
static void
closure_registry_push(cg_t *cg, const velo_ast_node_t ***arr, const void ***par,
                      int *n, int *cap, const velo_ast_node_t *v,
                      const void *pv)
{
    /* Only this function moves *n and *cap: 0 <= *n <= *cap always (a
     * partial grow -- arr grown, par not -- leaves *cap unchanged, so both
     * arrays still hold at least *cap slots). */
    assert(*n >= 0 && *n <= *cap);
    if (*n == *cap) {
        int nc = *cap == 0 ? 16 : *cap * 2;
        const velo_ast_node_t **g =
            (const velo_ast_node_t **)realloc((void *)*arr, nc * sizeof *g);
        if (g == NULL) {
            cg_fail(cg, v, VELO_ERROR_OUT_OF_MEMORY,
                    "out of memory registering a function value");
            return;
        }
        *arr = g;
        if (par != NULL) {
            const void **pg =
                (const void **)realloc((void *)*par, nc * sizeof *pg);
            if (pg == NULL) {
                cg_fail(cg, v, VELO_ERROR_OUT_OF_MEMORY,
                        "out of memory registering a function value");
                return;
            }
            *par = pg;
        }
        *cap = nc;
    }
    (*arr)[*n] = v;
    if (par != NULL) {
        (*par)[*n] = pv;
    }
    (*n)++;
}

/* Intern function type @p t (and, FIRST, every function type among its
 * positions and -- for any type -- its element / key / position types, so
 * `Box[(int) -> int]`'s argument and a nested `(() -> int) -> int` register
 * in dependency order: the typedef block emits in registry order). A type
 * that is not native is never registered (a generic template's free type
 * variable, a fallible return, an over-long mangle): fn_type_native then
 * declines it and emit_native_type cannot be asked to spell it. */
static void
fn_sig_register(cg_t *cg, const struct velo_lang_type *t)
{
    t = tsubst_resolve(t);
    if (t == NULL || cg->failed) {
        return;
    }
    for (uint32_t i = 0; t->elems != NULL && i < t->nelems; i++) {
        fn_sig_register(cg, t->elems[i]);
    }
    fn_sig_register(cg, t->elem);
    fn_sig_register(cg, t->key);
    if (t->kind != VELO_LT_FUNC || t->elem == NULL) {
        return;
    }
    if (!fn_pos_native(tsubst_resolve(t->elem))) {
        return;
    }
    for (uint32_t i = 0; i < t->nelems; i++) {
        const struct velo_lang_type *p =
            t->elems != NULL ? tsubst_resolve(t->elems[i]) : NULL;
        if (!fn_pos_native(p) ||
            (ctype_of_type(p) == CT_FUNC && fn_sig_index(cg, p) < 0)) {
            return;
        }
    }
    const struct velo_lang_type *r = tsubst_resolve(t->elem);
    if (ctype_of_type(r) == CT_FUNC && fn_sig_index(cg, r) < 0) {
        return;
    }
    char m[VELO_CG_FNSIG_MANGLE_MAX];
    if (!fn_sig_mangle(cg, t, m, sizeof m)) {
        return;
    }
    for (int i = 0; i < cg->nfnsigs; i++) {
        if (strcmp(cg->fnsigs[i].mangle, m) == 0) {
            return; /* already registered */
        }
    }
    /* Only this function and the two resets move nfnsigs / fnsigs_cap:
     * 0 <= nfnsigs <= fnsigs_cap always (the analyzer reads the index
     * below from this fact, as closure_registry_push's). */
    assert(cg->nfnsigs >= 0 && cg->nfnsigs <= cg->fnsigs_cap);
    if (cg->nfnsigs == cg->fnsigs_cap) {
        int nc = cg->fnsigs_cap == 0 ? 8 : cg->fnsigs_cap * 2;
        struct cg_fnsig *g =
            (struct cg_fnsig *)realloc(cg->fnsigs, (size_t)nc * sizeof *g);
        if (g == NULL) {
            cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY,
                    "out of memory registering a function type");
            return;
        }
        cg->fnsigs = g;
        cg->fnsigs_cap = nc;
    }
    char *copy = (char *)malloc(strlen(m) + 1);
    if (copy == NULL) {
        cg_fail(cg, NULL, VELO_ERROR_OUT_OF_MEMORY,
                "out of memory registering a function type");
        return;
    }
    memcpy(copy, m, strlen(m) + 1);
    cg->fnsigs[cg->nfnsigs].type = t;
    cg->fnsigs[cg->nfnsigs].mangle = copy;
    cg->nfnsigs++;
}

/* Register every recorded function type under @p node and
 * nothing else -- the types-only walk a struct method body gets. */
static velo_ast_visit_t
fn_sig_register_visit(const velo_ast_node_t *node, void *ctx)
{
    fn_sig_register((cg_t *)ctx, node->rtype);
    return VELO_AST_VISIT_DESCEND;
}

static void
fn_sig_register_walk(cg_t *cg, const velo_ast_node_t *node)
{
    (void)velo_ast_visit(node, fn_sig_register_visit, cg);
}

/* Walk a task's subtree collecting function values: each lambda (with the
 * enclosing task, for capture types) and each task-name used as a value (not as
 * the direct callee of a call), which needs a velo_cgthunk_<name>. */
typedef struct {
    cg_t *cg;
    uint16_t mod;
    const velo_ast_node_t *task;
    bool methods; /* an enum / protocol method, a generic template or a field
                   default: no lambdas */
} closures_walk_t;

static void
register_closures_node(velo_ast_walk_t *w, const velo_ast_node_t *node,
                       uintptr_t tag, void *ctx)
{
    (void)tag;
    cg_t *cg = ((closures_walk_t *)ctx)->cg;
    uint16_t mod = ((closures_walk_t *)ctx)->mod;
    const velo_ast_node_t *task = ((closures_walk_t *)ctx)->task;
    /* Every recorded type a body reaches feeds the signature registry:
     * a function-typed local, argument, field read, return
     * or capture is spelled from its typedef, which must exist before the
     * first task body. Container / struct arguments are walked inside. */
    fn_sig_register(cg, node->rtype);
    /* A reflection `<taskname>.__flags__` names a task for its compile-time
     * metadata, not as a first-class value — don't register the base as a
     * task-as-value (that would pull in the closure machinery). */
    if (node->kind == VELO_AST_ATTR &&
        (node->aux == VELO_AST_REFLECT_FLAGS ||
         node->aux == VELO_AST_REFLECT_NAME ||
         node->aux == VELO_AST_REFLECT_DESCRIPTION)) {
        return;
    }
    /* A module-function value `m.f` -> the module task needs a velo_cgthunk_,
     * exactly like a bare task-as-value IDENT. Registered by DECL (module id
     * and all), so its thunk qualifies. The base `m` is a module, not a task,
     * so there is nothing more to walk here. */
    if (node->kind == VELO_AST_ATTR) {
        const velo_ast_node_t *mvt = module_value_task_decl(cg, mod, node);
        if (mvt != NULL) {
            for (int i = 0; i < cg->nvalue_tasks; i++) {
                if (cg->value_tasks[i] == mvt) {
                    return; /* already registered */
                }
            }
            closure_registry_push(
                cg, &cg->value_tasks, (const void ***)&cg->value_task_types,
                &cg->nvalue_tasks, &cg->value_tasks_cap, mvt, node->rtype);
            return;
        }
    }
    if (node->kind == VELO_AST_LAMBDA && ((closures_walk_t *)ctx)->methods) {
        fn_sig_register_walk(cg, node);
        return;
    }
    if (node->kind == VELO_AST_LAMBDA) {
        closure_registry_push(cg, &cg->lambdas,
                              (const void ***)&cg->lambda_tasks, &cg->nlambdas,
                              &cg->lambdas_cap, node, task);
        velo_ast_walk_push(w, node->a, 0); /* the body expression */
        return;
    }
    if (node->kind == VELO_AST_IDENT) {
        /* ident_value_task_decl, not a raw find_task_by_name —
         * see its own doc. A local closure shadowing a same-named task must
         * NOT get a thunk minted for the task here, or the gate (which
         * agrees via the same resolver) and the emitter (same) disagree
         * with what this walk registered. */
        const velo_ast_node_t *t = ident_value_task_decl(cg, mod, node);
        if (t != NULL) {
            for (int i = 0; i < cg->nvalue_tasks; i++) {
                if (cg->value_tasks[i] == t) {
                    return; /* already registered */
                }
            }
            closure_registry_push(
                cg, &cg->value_tasks, (const void ***)&cg->value_task_types,
                &cg->nvalue_tasks, &cg->value_tasks_cap, t, node->rtype);
        }
        return;
    }
    if (node->kind == VELO_AST_ASSIGN) {
        /* A bare name (or tuple of names) on the left is a binding, never a
         * task value: the checker stamps no type on an inferred declaration's
         * target, so resolving it would find a same-named task by name. */
        const velo_ast_node_t *t = node->a;
        bool all_names = t != NULL && t->kind == VELO_AST_TUPLE;
        for (size_t i = 0; all_names && i < t->items.count; i++) {
            all_names = t->items.items[i]->kind == VELO_AST_IDENT;
        }
        if (t != NULL && t->kind != VELO_AST_IDENT && !all_names) {
            velo_ast_walk_push(w, t, 0);
        } else if (t != NULL) {
            fn_sig_register(cg, t->rtype);
            for (size_t i = 0; all_names && i < t->items.count; i++) {
                fn_sig_register(cg, t->items.items[i]->rtype);
            }
        }
        velo_ast_walk_push(w, node->b, 0);
        return;
    }
    if (node->kind == VELO_AST_CALL) {
        /* A direct `task(args)` callee is a call, not a value; a method
         * receiver or a func-value being called is still walked. This must
         * cover a DOTTED task callee `m.f(x)` too — its callee is a
         * MODULE_MEMBER ATTR, so without callee_task_decl it would be walked
         * and (mis)registered as a module-function VALUE, minting a spurious
         * thunk for a called task.
         *
         * a callee IDENT the checker resolved to ANY dispatch
         * name is likewise never a value here, not only a user-task call —
         * `node->aux != -1` (a builtin, a struct ctor, a tensor kernel) or
         * `node->flag` (the str-method-rewritten `s.m()` -> `m(s)` form)
         * both name a callee that was never type-checked AS an expression
         * (ast.h's own doc: for an IDENT callee, aux is always a call kind
         * or -1, never anything else). Regression found by this issue's
         * own fix to callee_task_decl: `test_codegen_user_task_does_not_
         * shadow_method` calls `m.upper()`, rewritten to `upper(m)` with
         * flag set and aux == the str-method's OWN builtin kind (never
         * USER_TASK) — its callee IDENT "upper" ALSO happens to spell a
         * genuinely declared task, so walking into it (as the old,
         * narrower "is this a user-task call" test let happen once
         * callee_task_decl stopped finding a decl by bare name alone)
         * asked ident_value_task_decl "is this a bare task value" with
         * nothing to say it is not — minting a thunk with the WRONG
         * signature for a name that was never evaluated as a value at
         * this position. A LOCAL function value's read (aux stays -1,
         * flag false — check_func_value_call never touches either) is NOT
         * a dispatch name and is still walked, harmlessly:
         * ident_value_task_decl reads its own resolved_decl stamp (NULL
         * for a local), never re-deriving by name. */
        const velo_ast_node_t *callee = node->a;
        bool callee_is_dispatch_name = callee != NULL &&
                                       callee->kind == VELO_AST_IDENT &&
                                       (node->aux != -1 || node->flag);
        bool direct_task_call =
            callee_is_dispatch_name ||
            (callee != NULL && callee_task_decl(cg, mod, node) != NULL);
        if (!direct_task_call) {
            velo_ast_walk_push(w, callee, 0);
        }
        for (size_t i = 0; i < node->items.count; i++) {
            velo_ast_walk_push(w, node->items.items[i], 0);
        }
        return;
    }
    velo_ast_walk_push_children(w, node, 0);
}

static void
register_closures_walk(cg_t *cg, uint16_t mod, const velo_ast_node_t *node,
                       const velo_ast_node_t *task, bool methods)
{
    closures_walk_t c = {cg, mod, task, methods};
    (void)velo_ast_walk(node, 0, register_closures_node, &c);
}

/* Populate the closure registry from every task body. Resets the counts
 * (keeping the storage) before walking; cg_closure_registry_fini frees it. */
void
register_closures(cg_t *cg)
{
    cg->nlambdas = 0;
    cg->nvalue_tasks = 0;
    for (int i = 0; i < cg->nfnsigs; i++) {
        free(cg->fnsigs[i].mangle);
    }
    cg->nfnsigs = 0;
    for (size_t i = 0; i < cg->prog->items.count; i++) {
        const velo_ast_node_t *d = cg->prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL) {
            /* The signature's own positions first: a function-typed
             * parameter / return is spelled in the task's prototype. */
            for (size_t p = 0; p < d->items.count; p++) {
                fn_sig_register(cg, param_type(d->items.items[p]));
            }
            fn_sig_register(cg, task_ret_type(d));
            /* A parameter DEFAULT is an expression too: it is
             * evaluated at each call site that omits the argument, so a
             * task named only there (`g: (int) -> int = inc`) still needs
             * its velo_cgthunk_ minted. Walked in the declaring task's
             * module, which is where the checker resolved it. */
            for (size_t p = 0; p < d->items.count; p++) {
                const velo_ast_node_t *prm = d->items.items[p];
                if (prm != NULL && prm->kind == VELO_AST_PARAM) {
                    register_closures_walk(cg, d->mod_id, prm->b, d, false);
                }
            }
            register_closures_walk(cg, d->mod_id, d->b, d, false);
        } else if (d->kind == VELO_AST_STRUCT_DECL) {
            /* A function-typed FIELD (`f: (int) -> int`) is spelled in the
             * struct definition; a method body is a task body. */
            for (size_t f = 0; f < d->items.count; f++) {
                fn_sig_register(cg, field_type(d, NULL, d->items.items[f]));
            }
            /* A field DEFAULT is evaluated at each construction that omits
             * the field, so a task named only there needs its velo_cgthunk_
             * too (the parameter-default arm above). Walked as a method
             * body: a lambda there is not registered. */
            for (size_t f = 0; f < d->items.count; f++) {
                const velo_ast_node_t *fld = d->items.items[f];
                if (fld != NULL && fld->b != NULL) {
                    register_closures_walk(cg, d->mod_id, fld->b, NULL, true);
                }
            }
            /* A METHOD body registers its task-as-value idents (a thunk is
             * one helper per task, independent of the receiver) and the
             * types it reaches. A non-generic struct's methods lower once,
             * so each registers its lambdas under the method (the plans'
             * decl); an instantiation of a generic struct is such a struct
             * too. The generic TEMPLATE registers none: its methods lower
             * per instantiation under tsubst_bind, which a helper emitted
             * once, unbound, would not be (the LAMBDA arm declines by
             * name). */
            if (d->c == NULL && d->b != NULL) {
                for (size_t m = 0; m < d->b->items.count; m++) {
                    const velo_ast_node_t *md = d->b->items.items[m];
                    register_closures_walk(cg, d->mod_id, md, md,
                                           md->kind != VELO_AST_TASK_DECL);
                }
            } else {
                register_closures_walk(cg, d->mod_id, d->b, NULL, true);
            }
        } else if (d->kind == VELO_AST_PROTOCOL_DECL ||
                   d->kind == VELO_AST_ENUM_DECL) {
            /* A protocol's method SIGNATURES (bodyless TASK_DECLs: the
             * dispatch stubs spell them) and an enum's methods, signatures
             * and bodies alike, walked as a struct method's. A protocol
             * method taking a function value must register here too, or the
             * emitter fails. */
            register_closures_walk(cg, d->mod_id, d->b, NULL, true);
        }
    }
}

/* Free the closure registry's storage (register_closures only resets the
 * counts). Called once at the compile's teardown. */
void
cg_closure_registry_fini(cg_t *cg)
{
    free((void *)cg->lambdas);
    free((void *)cg->lambda_tasks);
    free((void *)cg->value_tasks);
    free((void *)cg->value_task_types);
    for (int i = 0; i < cg->nfnsigs; i++) {
        free(cg->fnsigs[i].mangle);
    }
    free(cg->fnsigs);
    cg->fnsigs = NULL;
    cg->nfnsigs = 0;
    cg->fnsigs_cap = 0;
    cg->lambdas = NULL;
    cg->lambda_tasks = NULL;
    cg->value_tasks = NULL;
    cg->value_task_types = NULL;
    cg->nlambdas = 0;
    cg->nvalue_tasks = 0;
    cg->lambdas_cap = 0;
    cg->value_tasks_cap = 0;
}
