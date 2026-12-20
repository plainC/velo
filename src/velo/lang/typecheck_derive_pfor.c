/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_derive_pfor.c
 * @brief Checker: the parallel-for desugar.
 *
 * Capture analysis for a `parallel for` body, the synthesized child task and
 * the rewrite of the loop into spawns and a join.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/config.h"      /* VELO_CONFIG_MAX_TASKS */
#include "velo/lang/mangle.h" /* the joint a mono clone's name is built on */
#include "velo/lang/typecheck_decl.h"
#include "velo/lang/typecheck_derive.h"
#include "velo/lang/typecheck_derive_internal.h"
#include "velo/lang/typecheck_internal.h"
#include "velo/lang/typecheck_shared.h" /* tc_type_reaches_shared */

/* Does @p node's subtree contain an IDENT reading (or naming) @p name? */
typedef struct {
    const char *name;
    uint32_t len;
} name_q_t;

static velo_ast_visit_t
uses_ident_visit(const velo_ast_node_t *node, void *ctx)
{
    const name_q_t *q = ctx;
    return node->kind == VELO_AST_IDENT && node->text_len == q->len &&
                   node->text != NULL &&
                   memcmp(node->text, q->name, q->len) == 0
               ? VELO_AST_VISIT_STOP
               : VELO_AST_VISIT_DESCEND;
}

static bool
subtree_uses_ident(const velo_ast_node_t *node, const char *name, uint32_t len)
{
    name_q_t q = {name, len};
    return velo_ast_visit(node, uses_ident_visit, &q);
}

/* Does @p node's subtree DEFINE a local named @p name -- a `let`, a `for`
 * loop variable (the primary target in `text`, OR any of its EXTRA
 * destructuring targets in `items` -- the dict-pair form's single value
 * target, or every position of a `for a, b, c in ...` unpack; parser.c's
 * parse_for adopts one VELO_AST_IDENT per extra target there), or a `match`
 * arm's CAPTURE pattern? Each is a genuine body-local binding exactly like a
 * `let`, so a nested one of these shadowing an outer name of the same
 * spelling must not read as a CAPTURE of the outer binding
 * (`collect_pfor_captures` asks only `subtree_
 * uses_ident && !subtree_defines_local` about a name, and a `for j in
 * range(3): if j == 1: break` nested in a parallel-for body has `j` used
 * (the condition) with no LET anywhere -- so `j`, though entirely local to
 * the inner loop, would be captured as if it came from an enclosing scope.
 * That is harmless on its own (the captured value merely rides along unread by
 * the synthesized child), but the definite-assignment check on the
 * SYNTHESIZED capture-argument ident (which reads the *leaked*, `maybe_
 * unassigned` outer-scope copy `j` left behind after its own loop -- see
 * sym_merge) turns that over-capture into a real false-positive
 * compile error: `parallel_for_nested_break_ok`). PATTERN capture is
 * likewise a body-local: a `match` arm's `case v:` binds `v` for that arm
 * only, and `match` is not in parallel_body_forbidden's list, so the same
 * shape reaches here for it too.
 *
 * An unannotated first assignment (`h = <expr>`) declares its name the same
 * way. A FOR node's `items` are walked HERE, by name, rather than left to the
 * generic items-recursion below: that fallback recurses INTO each item
 * looking for a further LET/FOR/PATTERN inside it, which a bare target
 * IDENT never has, so without this explicit arm every extra target past
 * `text` (the dict-pair value, or target 2+ of a 3-or-more-way unpack)
 * would silently go unrecognized — the same class of gap this whole
 * function exists to close, just one destructuring position over (review
 * nit: the first version of this only checked `items[0]`, missing a
 * `for a, b, c in ...` unpack's `c`). */
static velo_ast_visit_t
defines_local_visit(const velo_ast_node_t *node, void *ctx)
{
    const name_q_t *q = ctx;
    const char *name = q->name;
    uint32_t len = q->len;
    if (node->kind == VELO_AST_LET && node->text_len == len &&
        node->text != NULL && memcmp(node->text, name, len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    /* `h = <expr>` on a name no earlier statement bound declares it; the
     * mutation rule has refused the write to an OUTER name before this runs. */
    if (node->kind == VELO_AST_ASSIGN && node->a != NULL &&
        node->a->kind == VELO_AST_IDENT && node->a->text_len == len &&
        memcmp(node->a->text, name, len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    if (node->kind == VELO_AST_FOR) {
        if (node->text_len == len && node->text != NULL &&
            memcmp(node->text, name, len) == 0) {
            return VELO_AST_VISIT_STOP;
        }
        for (size_t ti = 0; ti < node->items.count; ti++) {
            const velo_ast_node_t *target = node->items.items[ti];
            if (target != NULL && target->text_len == len &&
                target->text != NULL && memcmp(target->text, name, len) == 0) {
                return VELO_AST_VISIT_STOP;
            }
        }
    }
    if (node->kind == VELO_AST_PATTERN && node->aux == VELO_AST_PAT_CAPTURE &&
        node->text_len == len && node->text != NULL &&
        memcmp(node->text, name, len) == 0) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

static bool
subtree_defines_local(const velo_ast_node_t *node, const char *name,
                      uint32_t len)
{
    name_q_t q = {name, len};
    return velo_ast_visit(node, defines_local_visit, &q);
}

/* Does a parallel-for child's synthesized param
 * support SHARING a captured value of type @p ty? A scalar (int/float/bool) or
 * str is passed BY VALUE (an ordinary spawn arg — scalars copy trivially, str
 * shares as the immutable value it already is); a rank-1 `Array[T]` is passed
 * SHARED, uncopied, via the same `pfor_spawn`/`ARG_COPY_NONE` path `out`
 * already uses (docs/parallel-for.md §10.3) — safe because the body only ever
 * READS a captured name (the mutation rule rejects a write, so many readers +
 * zero writers + the Domain drain barrier is race-free). The exceptions are
 * the handles, each shared by reference as an ordinary spawn argument shares
 * it: a `shared` Dict/Set takes writes through it (every operation is atomic
 * and a block is a transaction) and a `Chan` takes sends and receives (a
 * child that receives is pinned to the spawner's core, every receiver of a
 * channel sharing one home: typecheck_place.c); neither needs a `mut` root
 * (rebinding the name is still refused). A struct (`self` included) crosses
 * as an ordinary spawn argument, copied in; the mutation rule refuses a write
 * through it, so the copy is unobservable except by identity: two captured
 * names bound to one struct compare unequal under the default identity `==`,
 * as two spawn arguments do. A plain list, dict, set or tuple, and a PURE
 * function value, cross the same way. A Tensor (ndim > 1) and every other
 * kind (sum, a function value that parks or mutates, char, …) is NOT YET
 * supported: the checker refuses the loop rather than synthesize a child
 * with an unlowerable param. */
static bool
pfor_capture_kind_ok(const type_t *ty)
{
    switch (ty->kind) {
    case TY_INT:
    case TY_FLOAT:
    case TY_BOOL:
    case TY_STRING:
        return true;
    case TY_ARRAY:
        return ty->ndim == 1; /* Array[T]; Tensor (ndim > 1) is refused */
    case TY_SHARED_DICT:
    case TY_SHARED_SET:
    case TY_SHARED_LIST:
    case TY_CHAN:   /* a handle: shared by reference */
    case TY_STRUCT: /* copied in, as a spawn argument */
    case TY_LIST:   /* a plain container: copied in, as a spawn argument */
    case TY_DICT:
    case TY_SET:
    case TY_TUPLE:
        return true;
    case TY_FUNC: /* a pure function value copies by its capture layout */
        return ty->sig != NULL && ty->sig->effects == 0;
    default:
        return false;
    }
}

/* Gather the `parallel for` body @p loop's
 * CAPTURES — the free variables it reads that resolve to a binding declared
 * OUTSIDE the loop — into @p out, classified by pfor_capture_kind_ok. The
 * first capture of an unsupported kind is named in `out->bad_name`, and more
 * captures than PFOR_MAX_CAPTURES fits set `out->overflow`; the caller
 * refuses either as a type error rather than desugar into a child with an
 * unlowerable param.
 *
 * The enclosing scope is exactly `tc->syms` right now — check_stmt has popped
 * the loop var and every body-local, leaving the outer bindings (plus the
 * just-bound result). A name is captured iff the body USES it and does NOT
 * shadow it with its own `let` (which handles a body-local that happens to
 * share an outer name). Each match is copied OUT of the table by value
 * immediately — `tc->syms` reallocs on a later sym_define, so a raw sym_t*
 * would not safely outlive this scan. */
void
collect_pfor_captures(const tc_t *tc, const velo_ast_node_t *loop,
                      pfor_captures_t *out)
{
    out->count = 0;
    out->overflow = false;
    out->bad_name = NULL;
    out->bad_len = 0;
    for (int i = 0; i < tc->nsyms; i++) {
        const sym_t *s = &tc->syms[i];
        if (s->name == NULL) {
            continue;
        }
        /* The loop variable and the result binding are re-added to the flat
         * table by the FOR check (the table has no block scopes), so skip both
         * — the body legitimately reads `i`, which becomes the child's param,
         * and never reads the result it is building. A body-local `let` is
         * skipped by the shadowing test below. */
        if ((s->len == loop->text_len &&
             memcmp(s->name, loop->text, s->len) == 0) ||
            (s->len == loop->result_name_len &&
             memcmp(s->name, loop->result_name, s->len) == 0)) {
            continue;
        }
        if (!subtree_uses_ident(loop->c, s->name, s->len) ||
            subtree_defines_local(loop->c, s->name, s->len)) {
            continue;
        }
        if (!pfor_capture_kind_ok(&s->flow.ty)) {
            if (out->bad_name == NULL) {
                out->bad_name = s->name;
                out->bad_len = s->len;
                out->bad_ty = s->flow.ty;
            }
            continue;
        }
        if (out->count >= PFOR_MAX_CAPTURES) {
            out->overflow = true;
            continue;
        }
        out->items[out->count].name = s->name;
        out->items[out->count].len = s->len;
        out->items[out->count].ty = s->flow.ty;
        out->count++;
    }
}

/* Is @p rt a `Tensor[<fmt>, [<dims...>]]` annotation
 * shell (module-qualifier-free, exactly a format + a shape list)? Structural
 * only — every extent's CONSTANT-ness was already proven by
 * `ty_from_annotation` when `parallel_bind_result` resolved it (a Tensor's
 * shape is never dynamic outside a generic's symbolic axis, and a parallel-for
 * child is never generic), so this need not re-fold anything. Rank is left to
 * the caller: the desugar lowers rank 2 (a scalar-tail row) only, and
 * parallel_bind_result refuses a higher rank before the desugar runs. */
static bool
pfor_tensor_shape_shell(const velo_ast_node_t *rt, const velo_ast_node_t **fmt,
                        const velo_ast_node_t **shape)
{
    if (rt->text_len != 6 || memcmp(rt->text, "Tensor", 6) != 0 ||
        rt->items.count != 2) {
        return false;
    }
    *fmt = rt->items.items[0];
    *shape = rt->items.items[1];
    return (*fmt)->text != NULL && (*shape)->kind == VELO_AST_LIST;
}

/* The two counts a rank-2 `parallel for` must agree on: `range(n)`'s one
 * positional argument (@p n) and the result annotation's leading extent
 * (@p d0). False when @p loop is not a `range(<one argument>)` over a
 * `Tensor[<fmt>, [D0, D1]]` result, or either side does not fold to a
 * constant. Read by parallel_bind_result (the checker refuses a
 * disagreement) and parallel_desugarable. */
bool
pfor_nd_counts(tc_t *tc, const velo_ast_node_t *loop, int64_t *n, int64_t *d0)
{
    const velo_ast_node_t *rt = loop->result_type;
    const velo_ast_node_t *fmt = NULL;
    const velo_ast_node_t *shape = NULL;
    const velo_ast_node_t *it = loop->b;
    const velo_ast_node_t *bad = NULL;
    if (rt == NULL || rt->kind != VELO_AST_TYPE || rt->a != NULL ||
        !pfor_tensor_shape_shell(rt, &fmt, &shape) || shape->items.count != 2 ||
        it == NULL || it->kind != VELO_AST_CALL || it->a == NULL ||
        it->a->kind != VELO_AST_IDENT || it->a->text_len != 5 ||
        memcmp(it->a->text, "range", 5) != 0 || it->items.count != 1 ||
        it->items.items[0]->kind == VELO_AST_KWARG) {
        return false;
    }
    return try_fold_int(tc, it->items.items[0], n, &bad) == CF_OK &&
           try_fold_int(tc, shape->items.items[0], d0, &bad) == CF_OK;
}

/* is @p node the MINIMAL `parallel for` shape the front-end desugar
 * lowers this slice? An annotated result over a single-argument `range(n)`, a
 * single loop variable, and a tail-expression body (validated already by
 * check_stmt), where the result is EITHER:
 *
 * - a 1-D dynamic `Array[T]` (the original minimal shape, unchanged) — the
 *   tail fills one SCALAR slot `out[i]`; or
 * - (N-D slice) a rank-2 `Tensor[T, [D0, D1]]` whose leading extent D0 folds
 *   to the SAME constant as the loop's `range(n)` argument — the tail fills
 *   one ROW `out[i, :]` (docs/parallel-for.md §10). The checker
 *   refuses a D0/n disagreement when both fold (parallel_bind_result); a
 *   non-constant `n` or D0 leaves the loop undesugared here — the generic
 *   "not yet supported" decline both backends raise.
 *
 * The single-arg range makes the loop variable the 0-based slot/row index, so
 * the store needs no offset either way. Every other accepted `parallel for`
 * (an inferred result, a fixed 1-D array, a non-range or
 * multi-arg iterable, a destructuring target) returns false and stays
 * DECLINED by both backends — a later slice widens this without touching the
 * checker rules. */
bool
parallel_desugarable(tc_t *tc, const velo_ast_node_t *node)
{
    if (!node->is_parallel || node->result_name == NULL ||
        node->items.count != 0) {
        return false;
    }
    const velo_ast_node_t *rt = node->result_type;
    if (rt == NULL || rt->kind != VELO_AST_TYPE || rt->a != NULL) {
        return false;
    }
    const velo_ast_node_t *shape = NULL;
    /* A bare `Array[<fmt>]` annotation: one bracket argument (the storage
     * format), no fixed length — the dynamic form the `Array[fmt](n)`
     * constructor fills. */
    bool is_array_1d = rt->text_len == 5 && memcmp(rt->text, "Array", 5) == 0 &&
                       rt->items.count == 1 && rt->items.items[0]->text != NULL;
    if (!is_array_1d) {
        const velo_ast_node_t *fmt = NULL;
        if (!pfor_tensor_shape_shell(rt, &fmt, &shape) ||
            shape->items.count != 2) {
            /* Rank 2 only (the checker refused a higher rank); a
             * non-Array/Tensor annotation stays declined. */
            return false;
        }
    }
    /* `range(<one positional argument>)`. */
    const velo_ast_node_t *it = node->b;
    if (it == NULL || it->kind != VELO_AST_CALL || it->a == NULL ||
        it->a->kind != VELO_AST_IDENT || it->a->text_len != 5 ||
        memcmp(it->a->text, "range", 5) != 0 || it->items.count != 1 ||
        it->items.items[0]->kind == VELO_AST_KWARG) {
        return false;
    }
    if (shape != NULL) {
        /* N-D: the loop must run exactly once per ROW, so `range`'s argument
         * and the result's leading extent must fold to the SAME constant. */
        int64_t n_val = 0;
        int64_t d0_val = 0;
        if (!pfor_nd_counts(tc, node, &n_val, &d0_val) || n_val != d0_val) {
            return false;
        }
    }
    const velo_ast_node_t *body = node->c;
    if (body == NULL || body->items.count == 0) {
        return false;
    }
    return body->items.items[body->items.count - 1]->kind == VELO_AST_EXPR_STMT;
}

/* Insert @p node at index @p at in @p list (0 <= at <= count), shifting the
 * tail right. Returns false on OOM (and frees @p node, matching derive_stmt).
 */
static bool
items_insert_at(velo_ast_list_t *list, size_t at, velo_ast_node_t *node)
{
    if (!ast_items_append(list, node)) { /* grow + append at the end */
        velo_ast_free(node);
        return false;
    }
    for (size_t i = list->count - 1; i > at; i--) {
        list->items[i] = list->items[i - 1];
    }
    list->items[at] = node;
    return true;
}

/* Build a parameter TYPE ANNOTATION node for a
 * captured value of type @p ty, so the synthesized child's signature can be
 * built the ordinary way (build_task_sig -> ty_from_annotation) with no
 * bespoke sig-injection path. Mirrors the surface spelling ty_from_annotation
 * resolves FROM — the scalar names (typecheck.c's own "int"/"float"/"bool"/
 * "str" table) and the parser's own `Array[fmt]` shape (parser.c parse_type)
 * — the reverse direction of that same convention; a shared Dict/Set or a
 * Chan is spelled by type_to_annotation (the `shared` flag, a module-qualified
 * enum or element).
 * Only reached for a kind pfor_capture_kind_ok already accepted (a Tensor or
 * anything else declines before this is called); NULL on OOM. */
velo_ast_node_t *
pfor_capture_type_node(const tc_t *tc, const velo_ast_node_t *loop,
                       const type_t *ty)
{
    switch (ty->kind) {
    case TY_SHARED_DICT:
    case TY_SHARED_SET:
    case TY_SHARED_LIST:
    case TY_CHAN:
    case TY_STRUCT:
    case TY_LIST:
    case TY_DICT:
    case TY_SET:
    case TY_TUPLE:
    case TY_FUNC:
        return type_to_annotation(tc, *ty, loop->line, loop->col);
    case TY_INT:
        return derive_named(VELO_AST_TYPE, loop, "int", 3);
    case TY_FLOAT:
        return derive_named(VELO_AST_TYPE, loop, "float", 5);
    case TY_BOOL:
        return derive_named(VELO_AST_TYPE, loop, "bool", 4);
    case TY_STRING:
        return derive_named(VELO_AST_TYPE, loop, "str", 3);
    case TY_ARRAY: {
        const char *dn = velo_dtype_name(ty->dtype);
        if (dn == NULL) {
            return NULL;
        }
        velo_ast_node_t *elem =
            derive_named(VELO_AST_TYPE, loop, dn, (uint32_t)strlen(dn));
        velo_ast_node_t *arr = derive_named(VELO_AST_TYPE, loop, "Array", 5);
        if (elem == NULL || arr == NULL ||
            !ast_items_append(&arr->items, elem)) {
            velo_ast_free(elem);
            velo_ast_free(arr);
            return NULL;
        }
        return arr;
    }
    default:
        return NULL; /* unreachable: pfor_capture_kind_ok already filtered */
    }
}

/* An UNANNOTATED `parallel for`: give @p loop the annotation its result
 * binding was inferred at (`Array[I64]` for an int tail, `Array[F64]` for a
 * float one), so the desugar reads one shape whether the program spelled the
 * result or not. True when @p loop now carries it; the caller strips it again
 * (pfor_drop_inferred_result) when the loop is not desugared after all. */
bool
pfor_infer_result_type(tc_t *tc, velo_ast_node_t *loop)
{
    if (loop->result_type != NULL || loop->result_name == NULL) {
        return false;
    }
    const sym_t *s = sym_find(tc, loop->result_name, loop->result_name_len);
    if (s == NULL || s->flow.ty.kind != TY_ARRAY || s->flow.ty.ndim != 1) {
        return false;
    }
    velo_ast_node_t *ann = pfor_capture_type_node(tc, loop, &s->flow.ty);
    if (ann == NULL) {
        return false;
    }
    loop->result_type = ann;
    return true;
}

/* Undo pfor_infer_result_type on a loop that stays undesugared. */
void
pfor_drop_inferred_result(velo_ast_node_t *loop)
{
    velo_ast_free(loop->result_type);
    loop->result_type = NULL;
}

/* Finish a synthesized parallel-for task named @p name around @p body
 * (owned: freed on failure):
 *
 *     task <name>(mut <out>: <out_type>, <p2>: int, <cap0>: <ty0>, …) -> None
 *
 * appended to the PROGRAM, owned in its expansion pool and signed. The
 * desugar SPAWNS every task finished here, so each param carries the
 * `pfor_spawn` marker. false on OOM (tc_fail'd) or when the signature fails
 * (diag already set). */
static bool
pfor_finish_task(tc_t *tc, const velo_ast_node_t *loop, const char *name,
                 uint32_t nlen, velo_ast_node_t *body, const char *outnm,
                 uint32_t olen, const velo_ast_node_t *out_type, const char *p2,
                 uint32_t p2_len, const pfor_captures_t *caps)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    static const char doc[] = "\"\"\"Synthesized by the parallel-for desugar "
                              "(gitea #79).\"\"\"";
    const char *doc_lex = velo_ast_own_text(prog, doc, sizeof(doc) - 1);
    if (doc_lex == NULL) {
        velo_ast_free(body);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    velo_ast_node_t *rettype = derive_named(VELO_AST_TYPE, loop, "None", 4);
    velo_ast_node_t *out_param =
        derive_named(VELO_AST_PARAM, loop, outnm, olen);
    velo_ast_node_t *i_param = derive_named(VELO_AST_PARAM, loop, p2, p2_len);
    velo_ast_node_t *i_type = derive_named(VELO_AST_TYPE, loop, "int", 3);
    velo_ast_node_t *out_ann = velo_ast_clone(out_type);
    velo_ast_node_t *task = derive_named(VELO_AST_TASK_DECL, loop, name, nlen);
    if (rettype == NULL || out_param == NULL || i_param == NULL ||
        i_type == NULL || out_ann == NULL || task == NULL) {
        velo_ast_free(body);
        velo_ast_free(rettype);
        velo_ast_free(out_param);
        velo_ast_free(i_param);
        velo_ast_free(i_type);
        velo_ast_free(out_ann);
        velo_ast_free(task);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    out_param->aux = VELO_AST_PARAM_NORMAL;
    out_param->flag = true; /* `mut`: the child writes its disjoint slot */
    out_param->a = out_ann;
    /* The PARAM end of the shared-buffer marker: the C backend's
     * param_arg_copy_kind reads it to keep this Array SHARED now that an
     * ordinary Array argument is snapshotted. Set on every param of the task
     * the desugar SPAWNS, matching the "applies uniformly to every arg of a
     * pfor_spawn spawn, not just out" rule this desugar already states. */
    out_param->pfor_spawn = true;
    i_param->aux = VELO_AST_PARAM_NORMAL;
    i_param->a = i_type;
    i_param->pfor_spawn = true;
    task->a = rettype;
    task->b = body;
    task->doc = doc_lex;
    task->doc_len = (uint32_t)(sizeof(doc) - 1);
    task->derived = true;
    /* The task's body is the enclosing declaration's code, so it resolves
     * names in that declaration's module, not the main file's (`loop` is a
     * statement, and only declarations carry a stamped `mod_id`). */
    task->mod_id = tc->cur_mod;
    if (!ast_items_append(&task->items, out_param)) {
        velo_ast_free(out_param);
        velo_ast_free(i_param); /* not yet in task->items — free it too */
        velo_ast_free(task);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    if (!ast_items_append(&task->items, i_param)) {
        velo_ast_free(i_param);
        velo_ast_free(task);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    /* One extra param per captured free variable,
     * in `collect_pfor_captures`'s (deterministic, table-index) order — the
     * desugar's spawn-arg loop below walks @p caps the same way, so param
     * position and arg position always line up. */
    for (int ci = 0; ci < caps->count; ci++) {
        const pfor_capture_t *cap = &caps->items[ci];
        velo_ast_node_t *cap_type = pfor_capture_type_node(tc, loop, &cap->ty);
        velo_ast_node_t *cap_param =
            derive_named(VELO_AST_PARAM, loop, cap->name, cap->len);
        if (cap_type == NULL || cap_param == NULL) {
            velo_ast_free(cap_type);
            velo_ast_free(cap_param);
            velo_ast_free(task);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return false;
        }
        cap_param->aux = VELO_AST_PARAM_NORMAL;
        cap_param->a = cap_type; /* never `mut` (see the doc above) */
        cap_param->pfor_spawn = true;
        if (!ast_items_append(&task->items, cap_param)) {
            velo_ast_free(cap_param);
            velo_ast_free(task);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return false;
        }
    }
    if (!program_append(tc, prog, task)) {
        velo_ast_free(task);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    /* Own the task in the expansion pool (the merged program is freed shallowly
     * — see synthesize_enum_name_task) and sign it so the spawn resolves it. An
     * own() failure under OOM is deliberately NON-fatal, exactly as the enum
     * precedent's long comment argues: the task is already linked in `items`
     * (freeing it here would dangle the program), the deep-free path still
     * reclaims it, and the shallow-path leak-under-OOM is the acceptable arm.
     */
    if (velo_ast_own(prog, task)) {
        task->prog_owned = true;
    }
    if (build_task_sig(tc, task) < 0) {
        return false; /* diag already set */
    }
    return true;
}

/* Mint `<prefix>___I___<seq>` for the loop being desugared: program-owned,
 * lexer-unforgeable. NULL on OOM. */
static const char *
pfor_mint(tc_t *tc, const char *prefix, uint32_t *len)
{
    char buf[48];
    int n = snprintf(buf, sizeof buf, "%s" VELO_MANGLE_JOINT_INTERNAL "%u",
                     prefix, tc->pfor_seq);
    if (n <= 0 || (size_t)n >= sizeof buf) {
        return NULL;
    }
    *len = (uint32_t)n;
    return velo_ast_own_text((velo_ast_node_t *)tc->program, buf, (size_t)n);
}

/* Build ONE ITERATION's statements for a parallel-for desugar, the body of
 * the per-iteration child (synthesize_pfor_child) or of the chunk driver's
 * loop (synthesize_pfor_driver):
 *
 *     <cloned body statements>
 *     <out>[<i>] = <cloned tail expression>                 # 1-D
 *
 * or, when @p row_len is non-NULL (the result a rank-2
 * `Tensor[T, [D0, D1]]`):
 *
 *     <cloned body statements>
 *     <row> = <cloned tail expression>          # the whole ROW, once
 *     for <j> in range(<D1>):
 *         <out>[<i>, <j>] = <row>[<j>]          # disjoint per-element
 *
 * writing `out`'s row `i` element by element rather than as one block: it
 * reuses the ORDINARY multi-index store `t[i, j] = v` both backends already
 * lower for user code, so no new store primitive is needed and the write
 * stays exactly as disjoint as the 1-D case's (child `i` never touches any
 * `(i', j)` with `i' != i`).
 *
 * `<i>` is the loop variable's name, bound by the enclosing task's param or
 * loop, so the cloned body binds unchanged;
 * `<out>` (and, in the N-D case, `<row>`/`<j>`) carry a lexer-unforgeable
 * joint so none can clash with a body name, and each `<capN>` reuses ITS
 * captured name verbatim (also unforgeable against a clash, since
 * `collect_pfor_captures` only ever names an outer binding) so the cloned
 * body's free-variable reads resolve unchanged too — no rewriting inside the
 * body is needed, only the extra params. A capture param is never `mut`: a
 * write to a plain capture is refused in the ORIGINAL loop (checked before
 * this runs), and a shared handle takes writes through it without `mut`.
 * Returns the block (owned by the caller) or NULL on OOM (tc_fail'd). */
static velo_ast_node_t *
pfor_iter_body(tc_t *tc, const velo_ast_node_t *loop,
               const velo_ast_node_t *row_len, const char *outnm, int olen)
{
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    /* body = clone(loop body); its tail EXPR_STMT becomes the store. */
    velo_ast_node_t *body = velo_ast_clone(loop->c);
    if (body == NULL || body->items.count == 0) {
        velo_ast_free(body);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return NULL;
    }
    velo_ast_node_t *tail = body->items.items[body->items.count - 1];
    velo_ast_node_t *slot_expr = tail->a; /* the tail expression, lifted out */
    tail->a = NULL;
    velo_ast_free(tail); /* the emptied EXPR_STMT shell */
    /* NULL the now-dangling slot immediately: every OOM cleanup below frees
     * @c body on failure, and velo_ast_free's item walk must not revisit the
     * pointer just freed above. */
    body->items.items[body->items.count - 1] = NULL;
    if (row_len == NULL) {
        /* 1-D: `<out>[<i>] = <slot_expr>` replaces the tail slot. */
        velo_ast_node_t *store = derive_assign(
            loop,
            derive_index(loop, derive_ident(loop, outnm, (uint32_t)olen),
                         derive_ident(loop, loop->text, loop->text_len)),
            slot_expr);
        if (store == NULL) {
            velo_ast_free(body);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return NULL;
        }
        body->items.items[body->items.count - 1] = store;
    } else {
        /* N-D: `<row> = <slot_expr>` replaces the tail slot, followed by an
         * appended `for <j> in range(<D1>): <out>[<i>, <j>] = <row>[<j>]`. */
        char rbuf[48];
        int rlen =
            snprintf(rbuf, sizeof rbuf, "row" VELO_MANGLE_JOINT_INTERNAL "%u",
                     tc->pfor_seq);
        char jbuf[48];
        int jlen = snprintf(jbuf, sizeof jbuf,
                            "j" VELO_MANGLE_JOINT_INTERNAL "%u", tc->pfor_seq);
        const char *rownm = velo_ast_own_text(prog, rbuf, (size_t)rlen);
        const char *jnm = velo_ast_own_text(prog, jbuf, (size_t)jlen);
        if (rownm == NULL || jnm == NULL) {
            velo_ast_free(slot_expr);
            velo_ast_free(body);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return NULL;
        }
        /* The row's type is the tail expression's own CHECKED type (still
         * live in tc->parallel_tail_type — parallel_bind_result read it
         * right before this splice ran, and nothing has checked another
         * expression since): a dynamic `Array[dtype]` annotation, which the
         * fixed-length row value widens into (DEC-49-WIDEN). */
        velo_ast_node_t *row_type =
            pfor_capture_type_node(tc, loop, &tc->parallel_tail_type);
        velo_ast_node_t *row_let =
            derive_let(loop, rownm, (uint32_t)rlen, row_type, slot_expr, false);
        if (row_let == NULL) {
            velo_ast_free(body);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return NULL;
        }
        velo_ast_node_t *out_idx =
            derive_index2(loop, derive_ident(loop, outnm, (uint32_t)olen),
                          derive_ident(loop, loop->text, loop->text_len),
                          derive_ident(loop, jnm, (uint32_t)jlen));
        velo_ast_node_t *row_idx =
            derive_index(loop, derive_ident(loop, rownm, (uint32_t)rlen),
                         derive_ident(loop, jnm, (uint32_t)jlen));
        velo_ast_node_t *inner_store = derive_assign(loop, out_idx, row_idx);
        velo_ast_node_t *inner_block = derive_node(VELO_AST_BLOCK, loop);
        if (inner_store == NULL || inner_block == NULL ||
            !ast_items_append(&inner_block->items, inner_store)) {
            velo_ast_free(inner_store);
            velo_ast_free(inner_block);
            velo_ast_free(row_let);
            velo_ast_free(body);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return NULL;
        }
        velo_ast_node_t *range_call =
            derive_builtin_call(loop, "range", 5, velo_ast_clone(row_len));
        velo_ast_node_t *inner_for =
            range_call != NULL ? derive_node(VELO_AST_FOR, loop) : NULL;
        if (range_call == NULL || inner_for == NULL) {
            velo_ast_free(range_call);
            velo_ast_free(inner_for);
            velo_ast_free(inner_block);
            velo_ast_free(row_let);
            velo_ast_free(body);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return NULL;
        }
        inner_for->text = jnm;
        inner_for->text_len = (uint32_t)jlen;
        inner_for->b = range_call;
        inner_for->c = inner_block;
        body->items.items[body->items.count - 1] = row_let;
        if (!ast_items_append(&body->items, inner_for)) {
            velo_ast_free(inner_for);
            velo_ast_free(body);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return NULL;
        }
    }
    return body;
}

/* The per-iteration CHILD a loop that is not chunked spawns, one per index:
 * pfor_iter_body as the body of
 *
 *     task __pfor___I___<n>(mut <out>: <out_type>, <i>: int,
 *                           <cap0>: <ty0>, …) -> None
 *
 * where `<i>` reuses the loop variable's name. Returns the minted task name
 * (program-owned) or NULL (tc_fail'd). */
static const char *
synthesize_pfor_child(tc_t *tc, const velo_ast_node_t *loop,
                      const velo_ast_node_t *out_type,
                      const pfor_captures_t *caps,
                      const velo_ast_node_t *row_len)
{
    uint32_t nlen = 0;
    uint32_t olen = 0;
    const char *name = pfor_mint(tc, "__pfor", &nlen);
    const char *outnm = pfor_mint(tc, "out", &olen);
    if (name == NULL || outnm == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return NULL;
    }
    velo_ast_node_t *body = pfor_iter_body(tc, loop, row_len, outnm, (int)olen);
    if (body == NULL) {
        return NULL;
    }
    if (!pfor_finish_task(tc, loop, name, nlen, body, outnm, olen, out_type,
                          loop->text, loop->text_len, caps)) {
        return NULL;
    }
    return name;
}

/* The most children one CHUNKED `parallel for` spawns: its iterations are
 * split into at most this many contiguous chunks, one child each, so a large
 * range cannot exhaust the task registry (docs/parallel-for.md §13). A range
 * of at most this many iterations still gets one child per iteration. */
#define PFOR_MAX_CHILDREN 256

/* May the loop's iterations share a child, run in index order? Only when no
 * capture can carry a way for one iteration to WAIT on another (a `Chan`, a
 * `shared` collection, a TLS connection, directly or in a struct): such a
 * body keeps one child per iteration, as two iterations of one chunk could
 * otherwise deadlock where concurrent children do not. */
static bool
pfor_chunkable(tc_t *tc, const pfor_captures_t *caps)
{
    for (int ci = 0; ci < caps->count; ci++) {
        type_t ty = caps->items[ci].ty;
        bool open = false;
        switch (ty.kind) {
        case TY_INT:
        case TY_FLOAT:
        case TY_BOOL:
        case TY_STRING:
        case TY_ARRAY:
            break;
        case TY_STRUCT:
        case TY_LIST:
        case TY_DICT:
        case TY_SET:
        case TY_TUPLE:
        case TY_FUNC:
            if (tc_type_reaches_chan(tc, ty, &open) ||
                tc_type_reaches_shared(tc, ty) ||
                tc_type_reaches_tls_conn(tc, ty, &open) || open) {
                return false;
            }
            break;
        default:
            return false;
        }
    }
    return true;
}

/* The most children a loop that keeps one child per iteration
 * (!pfor_chunkable) can have running: the task registry's ids less id 0 and
 * the spawning task. A larger count is refused before anything is spawned,
 * at compile time when it folds and else by the desugar's up-front check
 * (pfor_count_check), the same on both backends (docs/parallel-for.md
 * §14.2). */
#define PFOR_MAX_PER_ITERATION ((int64_t)VELO_CONFIG_MAX_TASKS - 2)

/* The text both refusals share, short enough for a fault line. */
#define PFOR_PER_ITERATION_FIX                                                 \
    "a Chan, shared or TLS capture needs a task per iteration, at most %lld; " \
    "split the range"

/* `if <count> > PFOR_MAX_PER_ITERATION: fault("<why>")`, the up-front check
 * of a loop that keeps one child per iteration. NULL on OOM. */
static velo_ast_node_t *
pfor_count_check(tc_t *tc, const velo_ast_node_t *loop, const char *cnt,
                 uint32_t cnt_len)
{
    char msg[160];
    int mlen =
        snprintf(msg, sizeof msg, "parallel for: " PFOR_PER_ITERATION_FIX,
                 (long long)PFOR_MAX_PER_ITERATION);
    if (mlen < 0 || (size_t)mlen >= sizeof msg) {
        return NULL;
    }
    velo_ast_node_t *cond =
        derive_bin(loop, VELO_TOK_GT, derive_ident(loop, cnt, cnt_len),
                   derive_int(tc, loop, PFOR_MAX_PER_ITERATION));
    velo_ast_node_t *call = derive_builtin_call(
        loop, "fault", 5, derive_string(tc, loop, msg, (size_t)mlen));
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, loop);
    if (cond == NULL || call == NULL || body == NULL) {
        velo_ast_free(call);
        velo_ast_free(body);
        velo_ast_free(cond);
        return NULL;
    }
    if (!derive_stmt(body, derive_expr_stmt(loop, call))) {
        velo_ast_free(body);
        velo_ast_free(cond);
        return NULL;
    }
    return derive_if(loop, cond, body, NULL, false);
}

/* `(<count> + PFOR_MAX_CHILDREN - 1) // PFOR_MAX_CHILDREN`: the chunk
 * length, so `ceil(count / grain)` is at most PFOR_MAX_CHILDREN. Read only
 * after `Array[T](<count>)` (which faults unless count >= 1) or of
 * `len(<out>)`, so it is never 0 and a `range(…, <grain>)` step is legal.
 * NULL on OOM. */
static velo_ast_node_t *
pfor_grain_expr(tc_t *tc, const velo_ast_node_t *loop, const char *cnt,
                uint32_t cnt_len)
{
    return derive_bin(loop, VELO_TOK_SLASHSLASH,
                      derive_bin(loop, VELO_TOK_PLUS,
                                 derive_ident(loop, cnt, cnt_len),
                                 derive_int(tc, loop, PFOR_MAX_CHILDREN - 1)),
                      derive_int(tc, loop, PFOR_MAX_CHILDREN));
}

/* `range(<a>, <b>[, <c>])` over idents (@p c_lex NULL: the two-argument
 * form), the builtin pinned. NULL on OOM. */
static velo_ast_node_t *
pfor_range3(const velo_ast_node_t *loop, velo_ast_node_t *a, const char *b_lex,
            uint32_t b_len, const char *c_lex, uint32_t c_len)
{
    velo_ast_node_t *call = derive_builtin_call(loop, "range", 5, a);
    velo_ast_node_t *b = derive_ident(loop, b_lex, b_len);
    if (call == NULL || b == NULL || !ast_items_append(&call->items, b)) {
        velo_ast_free(b);
        velo_ast_free(call);
        return NULL;
    }
    if (c_lex != NULL) {
        velo_ast_node_t *c = derive_ident(loop, c_lex, c_len);
        if (c == NULL || !ast_items_append(&call->items, c)) {
            velo_ast_free(c);
            velo_ast_free(call);
            return NULL;
        }
    }
    return call;
}

/* The parent's chunk loop iterable: `range(0, <count>, <grain>)`. */
static velo_ast_node_t *
pfor_chunk_range(tc_t *tc, const velo_ast_node_t *loop, const char *cnt,
                 uint32_t cnt_len, const char *grain, uint32_t grain_len)
{
    return pfor_range3(loop, derive_int(tc, loop, 0), cnt, cnt_len, grain,
                       grain_len);
}

/* Build the CHUNK DRIVER a chunked `parallel for` spawns, one per chunk:
 *
 *     task __pfor___I___<n>(mut <out>: <out_type>, <lo>: int,
 *                           <cap0>: <ty0>, …) -> None:
 *         <count>: int = len(<out>)
 *         mut <hi>: int = <lo> + <grain of <count>>
 *         if <hi> > <count>:
 *             <hi> = <count>
 *         coop for <i> in range(<lo>, <hi>):
 *             <iteration>
 *
 * with the iteration (pfor_iter_body, @p row_len as there) inline in the
 * loop rather than a call, so an iteration that parks writes the driver's
 * own spawned `<out>` (a sync call that parks may not write an Array it was
 * passed, on the C backend). The body can reach no enclosing loop or task
 * (`break`, `continue` and `return` are refused in it), and its locals are
 * bound afresh each iteration. `len(<out>)` is the iteration count for
 * both shapes (a Tensor's length is its leading extent), recomputing the
 * parent's grain from the one count. Returns the minted name or NULL
 * (tc_fail'd). */
static const char *
synthesize_pfor_driver(tc_t *tc, const velo_ast_node_t *loop,
                       const velo_ast_node_t *out_type,
                       const pfor_captures_t *caps,
                       const velo_ast_node_t *row_len)
{
    uint32_t nlen = 0;
    uint32_t olen = 0;
    uint32_t lolen = 0;
    uint32_t clen = 0;
    uint32_t hlen = 0;
    const char *name = pfor_mint(tc, "__pfor", &nlen);
    const char *outnm = pfor_mint(tc, "out", &olen);
    const char *lo = pfor_mint(tc, "lo", &lolen);
    const char *cnt = pfor_mint(tc, "count", &clen);
    const char *hi = pfor_mint(tc, "hi", &hlen);
    if (name == NULL || outnm == NULL || lo == NULL || cnt == NULL ||
        hi == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return NULL;
    }
    velo_ast_node_t *iteration =
        pfor_iter_body(tc, loop, row_len, outnm, (int)olen);
    if (iteration == NULL) {
        return NULL;
    }
    velo_ast_node_t *range =
        pfor_range3(loop, derive_ident(loop, lo, lolen), hi, hlen, NULL, 0);
    velo_ast_node_t *iter =
        range != NULL ? derive_node(VELO_AST_FOR, loop) : NULL;
    if (iter == NULL) {
        velo_ast_free(range);
        velo_ast_free(iteration);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return NULL;
    }
    iter->text = loop->text;
    iter->text_len = loop->text_len;
    iter->b = range;
    iter->c = iteration;
    /* A `coop for`: a chunk of heavy iterations yields its core on time
     * (velo/lang/coop_tick.h) rather than holding it for the whole chunk. */
    iter->flag = true;

    velo_ast_node_t *clamp = derive_node(VELO_AST_BLOCK, loop);
    bool ok =
        derive_stmt(clamp, derive_assign(loop, derive_ident(loop, hi, hlen),
                                         derive_ident(loop, cnt, clen)));
    if (!ok) {
        velo_ast_free(clamp);
        clamp = NULL;
    }
    velo_ast_node_t *body = derive_node(VELO_AST_BLOCK, loop);
    ok = derive_stmt(
        body,
        derive_let(loop, cnt, clen, derive_named(VELO_AST_TYPE, loop, "int", 3),
                   derive_builtin_call(loop, "len", 3,
                                       derive_ident(loop, outnm, olen)),
                   false));
    ok = ok &&
         derive_stmt(
             body, derive_let(loop, hi, hlen,
                              derive_named(VELO_AST_TYPE, loop, "int", 3),
                              derive_bin(loop, VELO_TOK_PLUS,
                                         derive_ident(loop, lo, lolen),
                                         pfor_grain_expr(tc, loop, cnt, clen)),
                              true));
    if (ok) {
        ok = derive_stmt(body,
                         derive_if(loop,
                                   derive_bin(loop, VELO_TOK_GT,
                                              derive_ident(loop, hi, hlen),
                                              derive_ident(loop, cnt, clen)),
                                   clamp, NULL, false));
        clamp = NULL;
    }
    if (ok) {
        ok = derive_stmt(body, iter);
        iter = NULL;
    }
    if (!ok) {
        velo_ast_free(clamp);
        velo_ast_free(iter);
        velo_ast_free(body);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return NULL;
    }
    if (!pfor_finish_task(tc, loop, name, nlen, body, outnm, olen, out_type, lo,
                          lolen, caps)) {
        return NULL;
    }
    return name;
}

/* rewrite the validated minimal `parallel for` at @p block[@p idx]
 * (docs/parallel-for.md §10.2, §13). A CHUNKED loop (pfor_chunkable)
 * becomes
 *
 *     <count>: int = n
 *     out = Array[T](<count>)              # pre-allocate the result buffer
 *     <grain>: int = (<count> + PFOR_MAX_CHILDREN - 1) // PFOR_MAX_CHILDREN
 *     with Domain() as <p>:                # implicit nursery = the join
 *         for <lo> in range(0, <count>, <grain>):
 *             spawn __pfor___I___k(out, <lo>, <caps...>) inside <p>
 *
 * spawning the chunk driver (synthesize_pfor_driver), which runs one
 * iteration (pfor_iter_body) per index of its chunk in a loop; any other
 * loop spawns the per-iteration child (synthesize_pfor_child), one per index:
 *
 *     <count>: int = n
 *     if <count> > PFOR_MAX_PER_ITERATION:  # pfor_count_check
 *         fault("...")
 *     out = Array[T](<count>)
 *     with Domain() as <p>:
 *         for <i> in range(<count>):
 *             spawn __pfor___I___k(out, <i>, <caps...>) inside <p>
 *
 * Both tasks take one extra param per entry of @p caps — the body's
 * free-variable reads, shared/by-value the same way `out` already is. Both
 * backends then lower the standard Domain/spawn/nursery constructs with
 * no bespoke emitter — the shared array args are the only new backend piece
 * (their array_fence exception + the ARG_COPY_NONE share, which apply
 * uniformly to every arg of a `pfor_spawn` spawn, not just `out`). Returns
 * false on OOM or a per-iteration count past the bound that folds
 * (tc_fail'd); the caller stops. */
bool
desugar_parallel_for(tc_t *tc, velo_ast_node_t *block, size_t idx,
                     const pfor_captures_t *caps)
{
    velo_ast_node_t *loop = block->items.items[idx];
    velo_ast_node_t *prog = (velo_ast_node_t *)tc->program;
    const velo_ast_node_t *rt =
        loop->result_type; /* `Array[fmt]` or `Tensor[fmt, [D0, D1]]` */
    /* `parallel_desugarable` already proved this is
     * exactly one of the two shapes it lowers, so the tag is a plain name
     * test — no re-validation needed. */
    bool is_tensor_nd = rt->text_len == 6 && memcmp(rt->text, "Tensor", 6) == 0;
    const velo_ast_node_t *fmt = rt->items.items[0];
    const velo_ast_node_t *shape_list =
        is_tensor_nd ? rt->items.items[1] : NULL;
    const velo_ast_node_t *row_len =
        is_tensor_nd ? shape_list->items.items[1] : NULL; /* D1 */
    const velo_ast_node_t *len = loop->b->items.items[0]; /* range's argument */

    /* Chunked: the spawned task is the driver, one per CHUNK, looping `lo`
     * over its own chunk; else the child, one per iteration. */
    bool chunked = pfor_chunkable(tc, caps);
    if (!chunked) {
        int64_t n = 0;
        const velo_ast_node_t *bad = NULL;
        if (try_fold_int(tc, len, &n, &bad) == CF_OK &&
            n > PFOR_MAX_PER_ITERATION) {
            tc_fail(
                tc, VELO_ERROR_LANG_TYPE, loop,
                "parallel for over %lld iterations: " PFOR_PER_ITERATION_FIX,
                (long long)n, (long long)PFOR_MAX_PER_ITERATION);
            return false;
        }
    }
    const char *spawned = NULL;
    if (chunked) {
        spawned = synthesize_pfor_driver(tc, loop, rt, caps, row_len);
    } else {
        spawned = synthesize_pfor_child(tc, loop, rt, caps, row_len);
    }
    if (spawned == NULL) {
        return false;
    }
    uint32_t cnt_len = 0;
    uint32_t grain_len = 0;
    uint32_t lo_len = 0;
    const char *grain = NULL;
    const char *lo = NULL;
    const char *cnt = pfor_mint(tc, "count", &cnt_len);
    if (cnt == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    if (chunked) {
        grain = pfor_mint(tc, "grain", &grain_len);
        lo = pfor_mint(tc, "lo", &lo_len);
        if (grain == NULL || lo == NULL) {
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return false;
        }
    }
    tc->pfor_seq++;

    char pbuf[48];
    int plen = snprintf(pbuf, sizeof pbuf, "p" VELO_MANGLE_JOINT_INTERNAL "%u",
                        tc->pfor_seq - 1);
    const char *dom = velo_ast_own_text(prog, pbuf, (size_t)plen);
    if (dom == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }

    /* The pre-allocation call: `Array[fmt](clone(n))` (1-D, dynamic length) or
     * `Tensor[fmt, clone([D0, D1])]()` (N-D, the whole shape is compile-time —
     * `parallel_desugarable` already proved `n == D0`). Either is a CALL the
     * checker recognises as VELO_AST_CALL_BUILTIN_ARRAY_NEW (callee is the
     * `Array[fmt]`/`Tensor[fmt, […]]` INDEX shell); its aux/rtype are set on
     * the re-check, exactly as the parser's own spelling would be. */
    velo_ast_node_t *arr_new;
    /* the constructor's `Array` / `Tensor` ident is pinned to the
     * builtin (velo_ast_pin_builtin_callee), so a user LOCAL of that name
     * cannot capture the synthesised call (the checker's constructor arms
     * skip the shadowing lookup for a pinned ident). */
    velo_ast_node_t *ctor_id = derive_ident(
        loop, is_tensor_nd ? "Tensor" : "Array", is_tensor_nd ? 6 : 5);
    velo_ast_pin_builtin_callee(ctor_id);
    if (is_tensor_nd) {
        velo_ast_node_t *tensor_callee = derive_index(
            loop, ctor_id, derive_ident(loop, fmt->text, fmt->text_len));
        velo_ast_node_t *shape_clone = velo_ast_clone(shape_list);
        arr_new = tensor_callee != NULL && shape_clone != NULL
                      ? derive_node(VELO_AST_CALL, loop)
                      : NULL;
        if (arr_new == NULL ||
            !ast_items_append(&tensor_callee->items, shape_clone)) {
            velo_ast_free(tensor_callee);
            velo_ast_free(shape_clone);
            velo_ast_free(arr_new);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return false;
        }
        arr_new->a = tensor_callee;
        /* arr_new->items stays empty: every extent already lives in the
         * bracket, so the Tensor constructor (unlike Array's dynamic form)
         * takes no runtime argument. */
    } else {
        velo_ast_node_t *arr_callee = derive_index(
            loop, ctor_id, derive_ident(loop, fmt->text, fmt->text_len));
        /* The count is evaluated ONCE, into <count>. */
        velo_ast_node_t *len_clone = derive_ident(loop, cnt, cnt_len);
        arr_new = arr_callee != NULL ? derive_node(VELO_AST_CALL, loop) : NULL;
        if (arr_new == NULL || len_clone == NULL) {
            velo_ast_free(arr_callee);
            velo_ast_free(arr_new);
            velo_ast_free(len_clone);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return false;
        }
        arr_new->a = arr_callee;
        if (!ast_items_append(&arr_new->items, len_clone)) {
            velo_ast_free(len_clone);
            velo_ast_free(arr_new);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return false;
        }
    }
    velo_ast_node_t *alloc =
        derive_let(loop, loop->result_name, loop->result_name_len,
                   velo_ast_clone(rt), arr_new, /*is_mut=*/false);
    if (alloc == NULL) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }

    /* spawn __pfor_k(out, <i>, <cap0>, <cap1>, …) inside <p> — one ident arg
     * per captured free variable, in the SAME order synthesize_pfor_child just
     * appended the matching params, so position lines up. */
    velo_ast_node_t *scall = derive_call1(
        loop, spawned, (uint32_t)strlen(spawned),
        derive_ident(loop, loop->result_name, loop->result_name_len), false);
    velo_ast_node_t *spawn =
        scall != NULL ? derive_node(VELO_AST_SPAWN, loop) : NULL;
    velo_ast_node_t *i_arg =
        spawn == NULL ? NULL
        : chunked     ? derive_ident(loop, lo, lo_len)
                      : derive_ident(loop, loop->text, loop->text_len);
    if (spawn == NULL || i_arg == NULL ||
        !ast_items_append(&scall->items, i_arg)) {
        velo_ast_free(i_arg);
        velo_ast_free(scall);
        velo_ast_free(spawn);
        velo_ast_free(alloc);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    for (int ci = 0; ci < caps->count; ci++) {
        velo_ast_node_t *cap_arg =
            derive_ident(loop, caps->items[ci].name, caps->items[ci].len);
        if (cap_arg == NULL || !ast_items_append(&scall->items, cap_arg)) {
            velo_ast_free(cap_arg);
            velo_ast_free(scall);
            velo_ast_free(spawn);
            velo_ast_free(alloc);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return false;
        }
    }
    spawn->a = scall;
    spawn->text = dom;
    spawn->text_len = (uint32_t)plen;
    spawn->pfor_spawn = true; /* lifts the array_fence for the shared buffer */

    velo_ast_node_t *for_body = derive_node(VELO_AST_BLOCK, loop);
    velo_ast_node_t *spawn_stmt =
        for_body != NULL ? derive_expr_stmt(loop, spawn) : NULL;
    velo_ast_node_t *range_clone =
        chunked ? pfor_chunk_range(tc, loop, cnt, cnt_len, grain, grain_len)
                : derive_builtin_call(loop, "range", 5,
                                      derive_ident(loop, cnt, cnt_len));
    velo_ast_node_t *inner_for =
        range_clone != NULL ? derive_node(VELO_AST_FOR, loop) : NULL;
    velo_ast_node_t *with_body = derive_node(VELO_AST_BLOCK, loop);
    velo_ast_node_t *with = derive_node(VELO_AST_WITH, loop);
    if (for_body == NULL || spawn_stmt == NULL || range_clone == NULL ||
        inner_for == NULL || with_body == NULL || with == NULL) {
        velo_ast_free(spawn_stmt != NULL ? spawn_stmt : spawn);
        velo_ast_free(for_body);
        velo_ast_free(range_clone);
        velo_ast_free(inner_for);
        velo_ast_free(with_body);
        velo_ast_free(with);
        velo_ast_free(alloc);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    if (!ast_items_append(&for_body->items, spawn_stmt)) {
        velo_ast_free(spawn_stmt);
        velo_ast_free(for_body);
        velo_ast_free(range_clone);
        velo_ast_free(inner_for);
        velo_ast_free(with_body);
        velo_ast_free(with);
        velo_ast_free(alloc);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    /* the loop variable (borrows loop's lexeme), or the chunk start */
    inner_for->text = chunked ? lo : loop->text;
    inner_for->text_len = chunked ? lo_len : loop->text_len;
    inner_for->b = range_clone;
    inner_for->c = for_body;
    if (!ast_items_append(&with_body->items, inner_for)) {
        velo_ast_free(inner_for);
        velo_ast_free(with_body);
        velo_ast_free(with);
        velo_ast_free(alloc);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    with->text = dom;
    with->text_len = (uint32_t)plen;
    with->b = with_body;

    /* Splice: the loop's slot becomes the alloc, the Domain block follows it.
     * The original FOR is retired (tc_retire_node, freed with the checker):
     * its body and iterable were CLONED above. */
    /* `<count>: int = n`, the alloc, then (chunked) `<grain>`
     * (pfor_grain_expr), then the Domain block. */
    velo_ast_node_t *cnt_let = derive_let(
        loop, cnt, cnt_len, derive_named(VELO_AST_TYPE, loop, "int", 3),
        velo_ast_clone(len), false);
    velo_ast_node_t *grain_let =
        chunked ? derive_let(loop, grain, grain_len,
                             derive_named(VELO_AST_TYPE, loop, "int", 3),
                             pfor_grain_expr(tc, loop, cnt, cnt_len), false)
                : NULL;
    velo_ast_node_t *count_check =
        chunked ? NULL : pfor_count_check(tc, loop, cnt, cnt_len);
    if (cnt_let == NULL || (chunked && grain_let == NULL) ||
        (!chunked && count_check == NULL)) {
        velo_ast_free(cnt_let);
        velo_ast_free(grain_let);
        velo_ast_free(count_check);
        velo_ast_free(with);
        velo_ast_free(alloc);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    if (!items_insert_at(&block->items, idx + 1, with)) {
        velo_ast_free(cnt_let);
        velo_ast_free(grain_let);
        velo_ast_free(count_check);
        velo_ast_free(alloc);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    block->items.items[idx] = alloc;
    tc_retire_node(tc, loop);
    if (grain_let != NULL &&
        !items_insert_at(&block->items, idx + 1, grain_let)) {
        velo_ast_free(cnt_let);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    /* before the alloc: nothing is spawned or allocated past the bound */
    if (count_check != NULL &&
        !items_insert_at(&block->items, idx, count_check)) {
        velo_ast_free(cnt_let);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    if (!items_insert_at(&block->items, idx, cnt_let)) {
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return false;
    }
    return true;
}

acomp_outcome_t
pfor_container_desugar(tc_t *tc, velo_ast_node_t *block, size_t idx)
{
    velo_ast_node_t *loop = block->items.items[idx];
    velo_ast_node_t *it = loop->b;
    if (!loop->is_parallel || loop->items.count != 0 || it == NULL ||
        loop->c == NULL || acomp_is_range(tc, it)) {
        return ACOMP_KEPT;
    }
    unsigned seq = tc->acomp_seq++;
    if (it->kind != VELO_AST_IDENT ||
        sym_find(tc, it->text, it->text_len) == NULL) {
        /* `parallel for x in <expr>`: <expr> is evaluated once, before the
         * first iteration; bind it so the index form can read it. */
        uint32_t len = 0;
        const char *name = acomp_mint(tc, "pfit", seq, &len);
        velo_ast_node_t *ident =
            name != NULL ? derive_ident(loop, name, len) : NULL;
        velo_ast_node_t *bind =
            ident != NULL ? derive_named(VELO_AST_LET, loop, name, len) : NULL;
        if (bind == NULL || !items_insert_at(&block->items, idx, bind)) {
            velo_ast_free(ident);
            tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
            return ACOMP_FAILED;
        }
        bind->b = it;
        loop->b = ident;
        return ACOMP_SPLICED;
    }
    const sym_t *s = sym_find(tc, it->text, it->text_len);
    if (!(s->flow.ty.kind == TY_LIST ||
          (s->flow.ty.kind == TY_ARRAY && s->flow.ty.ndim == 1))) {
        return ACOMP_KEPT;
    }
    /* `for <k> in range(len(<xs>)): <x> = <xs>[<k>]; <body>`: the index
     * form the desugar lowers, <xs> a capture (shared by pointer when the
     * crossing table says so: velo_lang_cross_pfor_shares). */
    uint32_t klen = 0;
    const char *k = acomp_mint(tc, "pfk", seq, &klen);
    velo_ast_node_t *range =
        k != NULL ? derive_builtin_call(
                        loop, "range", 5,
                        derive_builtin_call(
                            loop, "len", 3,
                            derive_ident(loop, it->text, it->text_len)))
                  : NULL;
    velo_ast_node_t *at_k =
        derive_index(loop, derive_ident(loop, it->text, it->text_len),
                     derive_ident(loop, k, klen));
    velo_ast_node_t *elem =
        at_k != NULL
            ? derive_named(VELO_AST_LET, loop, loop->text, loop->text_len)
            : NULL;
    if (elem != NULL) {
        elem->b = at_k;
    } else {
        velo_ast_free(at_k);
    }
    if (range == NULL || elem == NULL ||
        !items_insert_at(&loop->c->items, 0, elem)) {
        velo_ast_free(range);
        if (range != NULL && elem != NULL) {
            elem = NULL; /* items_insert_at freed it */
        }
        velo_ast_free(elem);
        tc_fail(tc, VELO_ERROR_OUT_OF_MEMORY, loop, "out of memory");
        return ACOMP_FAILED;
    }
    velo_ast_free(it);
    loop->b = range;
    loop->text = k;
    loop->text_len = klen;
    return ACOMP_SPLICED;
}
