/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file file_park_plan.c
 * @brief The FILE PARK SITES of a program (file_park_plan.h).
 *
 * One walk over every task body. A task holds sites only when making it
 * park changes no caller: it already suspends (the wait walker in native
 * mode, with no site counted), or nothing calls it synchronously (it is only
 * spawned, or is `main`). Within such a body, the statements a task's state
 * machine can stop at are the body's own and those of nested
 * `if`/`while`/`for` blocks, bare blocks (the `with <file>`, loop-`else`
 * and unpacking desugars) and `match` arms; the site rule itself is
 * file_park_site_of.
 * A second pass takes the tasks that reach a row with park-site ops through
 * a chain of calls (`regex.search` -> `_run` -> the row), which no eligible
 * task's park would reach otherwise: a fixpoint of offload_callee_ok down
 * the chain, then of "parks on something" back up it (wrappers_settle).
 */

#include "velo/lang/file_park_plan.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/meta.h"   /* velo_lang_meta_native_index */
#include "velo/lang/native.h" /* velo_nat_park_has_site */
#include "velo/lang/prune.h"
#include "velo/lang/token.h"
#include "velo/lang/type.h"
#include "velo/lang/waits.h"
#include "velo/types.h"

typedef struct {
    size_t nsites;
    velo_lang_waits_t *waits; /* counts no site: the program as unlatched */
    const velo_ast_node_t **callees; /* every CALL's callee IDENT */
    size_t ncallees;
    size_t callees_cap;
    const velo_ast_node_t **spawned; /* every SPAWN's call */
    size_t nspawned;
    size_t spawned_cap;
    const velo_ast_node_t **sync_used; /* tasks reached outside a spawn */
    size_t nsync;
    size_t sync_cap;
    /* Calls an eligible task makes in a statement a park can stop at: where
     * a task over an offload row may be called (offload_callee_ok). */
    const velo_ast_node_t **call_sites;
    size_t ncall_sites;
    size_t call_sites_cap;
    bool record; /* fpp_stmt records call_sites of a task in wrappers */
    /* Tasks not eligible that reach a row with park-site ops, directly or
     * through other such tasks: each may yet park (wrappers_settle). */
    const velo_ast_node_t **wrappers;
    size_t nwrappers;
    size_t wrappers_cap;
    bool probe; /* fpp_stmt counts offload sites in nprobe, stamps none */
    size_t nprobe;
    bool oom;
} fpp_t;

static bool
ptrs_push(const velo_ast_node_t ***v, size_t *n, size_t *cap,
          const velo_ast_node_t *p)
{
    if (*n == *cap) {
        size_t nc = *cap > 0 ? *cap * 2 : 16;
        const velo_ast_node_t **g =
            (const velo_ast_node_t **)realloc((void *)*v, nc * sizeof(*g));
        if (g == NULL) {
            return false;
        }
        *v = g;
        *cap = nc;
    }
    (*v)[(*n)++] = p;
    return true;
}

static bool
ptrs_has(const velo_ast_node_t *const *v, size_t n, const velo_ast_node_t *p)
{
    for (size_t i = 0; i < n; i++) {
        if (v[i] == p) {
            return true;
        }
    }
    return false;
}

static bool
name_is(const velo_ast_node_t *n, const char *s)
{
    size_t len = strlen(s);
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, s, len) == 0;
}

/* An unshadowed builtin call named @p name (the wait walker's test). */
static bool
builtin_call(const velo_ast_node_t *n, const char *name)
{
    return n != NULL && n->kind == VELO_AST_CALL && n->resolved_decl == NULL &&
           n->a != NULL && n->a->kind == VELO_AST_IDENT &&
           n->a->rtype == NULL && name_is(n->a, name);
}

static bool
kind_is(const velo_ast_node_t *n, velo_lang_type_kind_t k)
{
    return n != NULL && n->rtype != NULL && n->rtype->kind == k;
}

static bool
plain_name(const velo_ast_node_t *n)
{
    return n != NULL && n->kind == VELO_AST_IDENT && n->text != NULL;
}

/* ---------------------------------------------------------- the latch --- */

static velo_ast_visit_t
latch_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    if (n->kind == VELO_AST_SPAWN || n->kind == VELO_AST_WITH ||
        ((n->kind == VELO_AST_FOR || n->kind == VELO_AST_WHILE) &&
         n->is_parallel) ||
        builtin_call(n, "pipe")) {
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* The file latch: a reachable declaration names `spawn`, `pipe()`, a
 * `with Domain()` or a `parallel` loop. */
static bool
program_file_parks(const velo_ast_node_t *program)
{
    if (program == NULL || !velo_ast_visit(program, latch_visit, NULL)) {
        return false;
    }
    size_t n = program->items.count;
    bool *reached = malloc((n > 0 ? n : 1) * sizeof *reached);
    bool all = reached == NULL ||
               velo_lang_prune_reachable(program, reached) != VELO_SUCCESS;
    bool latched = false;
    for (size_t i = 0; i < n && !latched; i++) {
        if (all || reached[i]) {
            latched =
                velo_ast_visit(program->items.items[i], latch_visit, NULL);
        }
    }
    free(reached);
    return latched;
}

/* ------------------------------------------------- who calls a task --- */

static velo_ast_visit_t
refs_visit(const velo_ast_node_t *n, void *ctx)
{
    fpp_t *p = ctx;
    if (n->kind == VELO_AST_SPAWN && n->a != NULL &&
        !ptrs_push(&p->spawned, &p->nspawned, &p->spawned_cap, n->a)) {
        p->oom = true;
    }
    if (n->kind == VELO_AST_CALL && n->a != NULL &&
        !ptrs_push(&p->callees, &p->ncallees, &p->callees_cap, n->a)) {
        p->oom = true;
    }
    return p->oom ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* A task named anywhere but as the callee of a spawned call: a synchronous
 * call, or a function value that may be called so. */
static velo_ast_visit_t
sync_use_visit(const velo_ast_node_t *n, void *ctx)
{
    fpp_t *p = ctx;
    const velo_ast_node_t *d = n->resolved_decl;
    if (d == NULL || d->kind != VELO_AST_TASK_DECL) {
        return VELO_AST_VISIT_DESCEND;
    }
    bool use = false;
    if (n->kind == VELO_AST_CALL) {
        use = !ptrs_has(p->spawned, p->nspawned, n);
    } else if (n->kind == VELO_AST_IDENT) {
        use = !ptrs_has(p->callees, p->ncallees, n);
    }
    if (use && !ptrs_has(p->sync_used, p->nsync, d) &&
        !ptrs_push(&p->sync_used, &p->nsync, &p->sync_cap, d)) {
        p->oom = true;
        return VELO_AST_VISIT_STOP;
    }
    return VELO_AST_VISIT_DESCEND;
}

/* ------------------------------------------------------- the sites --- */

/* Nothing under @p n can park, wait for another task, or do File I/O of
 * its own: a site's statement runs whole before its park, so its
 * arguments must not. */
typedef struct {
    fpp_t *p;
    const velo_ast_node_t *root;
    bool bad;
} quiet_q_t;

static velo_ast_visit_t
quiet_visit(const velo_ast_node_t *n, void *ctx)
{
    quiet_q_t *q = ctx;
    if (n->kind == VELO_AST_AWAIT || n->kind == VELO_AST_SPAWN ||
        n->kind == VELO_AST_LAMBDA) {
        q->bad = true;
    } else if (n != q->root && n->kind == VELO_AST_CALL && !n->file_park_site) {
        /* A read stamped a site in this statement (fpp_nested_reads) parks
         * before the statement's own site, on both backends. */
        static const char *const io[] = {"read",  "readline", "lines", "write",
                                         "print", "open",     "close", "input"};
        for (size_t i = 0; i < sizeof io / sizeof io[0]; i++) {
            if (builtin_call(n, io[i])) {
                q->bad = true;
            }
        }
        if (!q->bad &&
            (velo_lang_waits_call(q->p->waits, n, VELO_LANG_WAIT_MODE_NATIVE) !=
                 VELO_LANG_WAIT_NONE ||
             velo_lang_waits_call(q->p->waits, n, VELO_LANG_WAIT_MODE_VM) !=
                 VELO_LANG_WAIT_NONE)) {
            q->bad = true;
        }
    }
    return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

static bool
quiet(fpp_t *p, const velo_ast_node_t *root)
{
    quiet_q_t q = {p, root, false};
    (void)velo_ast_visit(root, quiet_visit, &q);
    return !q.bad;
}

/* A read a site can fill before: `read(f)`, `read(f, n)`, `readline(f)`,
 * `lines(f)`, with `f` a name and `n` a name or a literal (the fill names
 * them again). */
static bool
site_read(const velo_ast_node_t *c)
{
    if (c == NULL || c->kind != VELO_AST_CALL) {
        return false;
    }
    bool one = builtin_call(c, "read") || builtin_call(c, "readline") ||
               builtin_call(c, "lines");
    if (!one || c->items.count < 1 || c->items.count > 2 ||
        !plain_name(c->items.items[0]) ||
        !kind_is(c->items.items[0], VELO_LT_FILE)) {
        return false;
    }
    if (c->items.count == 2) {
        const velo_ast_node_t *n = c->items.items[1];
        return builtin_call(c, "read") &&
               (n->kind == VELO_AST_INT || plain_name(n));
    }
    return true;
}

/* Is @p d a `@native` task over a row with park-site ops
 * (velo_nat_park_has_site: OFFLOAD, REGEX)? */
static bool
offload_row_decl(const velo_ast_node_t *d)
{
    if (d == NULL || d->kind != VELO_AST_TASK_DECL || d->b != NULL) {
        return false;
    }
    int row = velo_lang_meta_native_index(d);
    return row >= 0 && velo_nat_park_has_site(velo_lang_native_at(row)->park);
}

typedef struct {
    const fpp_t *p;
    bool found;
} reach_q_t;

/* A call of an offload row, or of a task already in p->wrappers. */
static velo_ast_visit_t
reach_visit(const velo_ast_node_t *n, void *ctx)
{
    reach_q_t *q = ctx;
    if (n->kind == VELO_AST_CALL &&
        (offload_row_decl(n->resolved_decl) ||
         ptrs_has(q->p->wrappers, q->p->nwrappers, n->resolved_decl))) {
        q->found = true;
    }
    return q->found ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* A call of an offload row, its arguments positional and running whole
 * before its park (the prepare takes them in order). */
static bool
site_offload(fpp_t *p, const velo_ast_node_t *c)
{
    if (c == NULL || c->kind != VELO_AST_CALL ||
        !offload_row_decl(c->resolved_decl) ||
        c->items.count != c->resolved_decl->items.count) {
        return false;
    }
    for (size_t i = 0; i < c->items.count; i++) {
        if (c->items.items[i]->kind == VELO_AST_KWARG) {
            return false;
        }
    }
    return quiet(p, c);
}

/* `open(p[, mode[, perm=]])` with its mode and perm literals the checker
 * read (so the prepare never refuses one), and `p` quiet: the one operand
 * the prepare evaluates with effects of its own. */
static bool
site_open(fpp_t *p, const velo_ast_node_t *c)
{
    if (!builtin_call(c, "open") || c->items.count < 1 || c->items.count > 3 ||
        (c->items.count >= 2 && c->items.items[1]->kind != VELO_AST_STRING) ||
        (c->items.count == 3 && c->items.items[2]->kind != VELO_AST_INT)) {
        return false;
    }
    return c->items.items[0]->kind != VELO_AST_KWARG && quiet(p, c);
}

/* The call a `let`/assignment right side @p rhs parks at: a read, an offload
 * row's call, or an `open()` with or without a postfix `!`. */
static const velo_ast_node_t *
site_rhs(fpp_t *p, const velo_ast_node_t *rhs)
{
    if (site_read(rhs) || site_offload(p, rhs) || site_open(p, rhs)) {
        return rhs;
    }
    return rhs != NULL && rhs->kind == VELO_AST_TRYPROP && site_open(p, rhs->a)
               ? rhs->a
               : NULL;
}

/* `print(..., file=f)` with `f` a File name and no `flush=` (a flush
 * writes in place after the line, before the site's drain). */
static bool
site_print(fpp_t *p, const velo_ast_node_t *c)
{
    if (!builtin_call(c, "print")) {
        return false;
    }
    bool file = false;
    for (size_t i = 0; i < c->items.count; i++) {
        const velo_ast_node_t *kw = c->items.items[i];
        if (kw->kind != VELO_AST_KWARG) {
            continue;
        }
        if (name_is(kw, "flush")) {
            return false;
        }
        if (name_is(kw, "file")) {
            file = plain_name(kw->a) && kind_is(kw->a, VELO_LT_FILE);
            if (!file) {
                return false;
            }
        }
    }
    return file && quiet(p, c);
}

/* `write(f, s)` or `print(..., file=f)` with `f` a File name. */
static bool
site_write(fpp_t *p, const velo_ast_node_t *c)
{
    return (builtin_call(c, "write") && c->items.count == 2 &&
            plain_name(c->items.items[0]) &&
            kind_is(c->items.items[0], VELO_LT_FILE) && quiet(p, c)) ||
           site_print(p, c);
}

/**
 * THE SITE RULE (DEC-FILE-43 (a)): the node a statement @p st of an
 * eligible task parks at, or NULL. A ruling that widens the sites changes
 * this function only.
 */
static const velo_ast_node_t *
file_park_site_of(fpp_t *p, const velo_ast_node_t *st)
{
    switch (st->kind) {
    case VELO_AST_EXPR_STMT:
        if (site_read(st->a) || site_offload(p, st->a)) {
            return st->a;
        }
        return st->a != NULL && st->a->kind == VELO_AST_CALL &&
                       site_write(p, st->a)
                   ? st->a
                   : NULL;
    case VELO_AST_LET:
        return site_rhs(p, st->b);
    case VELO_AST_ASSIGN:
        return st->op == VELO_TOK_ASSIGN && plain_name(st->a)
                   ? site_rhs(p, st->b)
                   : NULL;
    case VELO_AST_FOR:
        /* The loop head reads the File by name each pass. */
        return !st->flag && !st->is_parallel && st->items.count == 0 &&
                       plain_name(st->b) && kind_is(st->b, VELO_LT_FILE) &&
                       !velo_ast_subtree_writes_name(st->c, st->b->text,
                                                     st->b->text_len)
                   ? st
                   : NULL;
    default:
        return NULL;
    }
}

/* The call a statement @p st of an eligible task makes where the task can
 * park on it: `f(...)`, `x = f(...)` or `match f(...)`, each with or
 * without a postfix `!`, its arguments quiet; or NULL. */
static const velo_ast_node_t *
call_site_of(fpp_t *p, const velo_ast_node_t *st)
{
    const velo_ast_node_t *e =
        st->kind == VELO_AST_EXPR_STMT || st->kind == VELO_AST_MATCH ? st->a
        : st->kind == VELO_AST_LET                                   ? st->b
        : st->kind == VELO_AST_ASSIGN && st->op == VELO_TOK_ASSIGN &&
                plain_name(st->a)
            ? st->b
            : NULL;
    if (e != NULL && e->kind == VELO_AST_TRYPROP) {
        e = e->a;
    }
    return e != NULL && e->kind == VELO_AST_CALL &&
                   ptrs_has(p->wrappers, p->nwrappers, e->resolved_decl) &&
                   quiet(p, e)
               ? e
               : NULL;
}

static void fpp_block(fpp_t *p, const velo_ast_node_t *block);

/* A leaf the native park hoist never moves: a literal, a name, an enum or
 * module member (its ph_trivial, less the shapes that take their type from
 * the position). */
static bool
nested_plain(const velo_ast_node_t *n)
{
    switch (n->kind) {
    case VELO_AST_IDENT:
    case VELO_AST_INT:
    case VELO_AST_FLOAT:
    case VELO_AST_STRING:
    case VELO_AST_CHAR:
    case VELO_AST_BYTES:
    case VELO_AST_DURATION:
    case VELO_AST_BOOL:
    case VELO_AST_NONE:
        return true;
    case VELO_AST_ATTR:
        return n->aux == VELO_AST_ATTR_ENUM_MEMBER ||
               n->aux == VELO_AST_ATTR_MODULE_MEMBER;
    default:
        return false;
    }
}

#define NESTED_PATH_MAX 32

/**
 * THE NESTED READ SHAPE: the read under @p n when @p n holds exactly one
 * File read (site_read) and every other operand on its way is a plain leaf
 * (nested_plain), each step an operand the native park hoist orders and
 * binds without a refusal (codegen_park_hoist.c: ph_operands and
 * ph_call_operands; nothing to its left needs a temp of its own): a call by
 * name or method, a member, a subscript, a unary or binary operator (not
 * `and`/`or`) or a chain's first two operands. NULL otherwise, so a
 * statement the hoist might refuse keeps its read in place on both
 * backends. A strict subset of what the hoist orders: a widening there
 * may widen this, never the other way.
 */
static const velo_ast_node_t *
nested_read_shape(const velo_ast_node_t *n, unsigned depth)
{
    if (n == NULL || depth > NESTED_PATH_MAX) {
        return NULL;
    }
    if (site_read(n)) {
        return n;
    }
    const velo_ast_node_t *ops[3] = {NULL, NULL, NULL};
    const velo_ast_list_t *rest = NULL;
    switch (n->kind) {
    case VELO_AST_CALL:
        if (n->a == NULL || velo_ast_call_is_field_value(n) ||
            (n->a->kind != VELO_AST_IDENT && n->a->kind != VELO_AST_ATTR)) {
            return NULL;
        }
        if (n->a->kind == VELO_AST_ATTR &&
            n->a->aux != VELO_AST_ATTR_MODULE_MEMBER) {
            ops[0] = n->a->a; /* the receiver */
        }
        rest = &n->items;
        break;
    case VELO_AST_ATTR:
        ops[0] = nested_plain(n) ? NULL : n->a;
        break;
    case VELO_AST_INDEX:
        if (n->items.count > 0) {
            return NULL;
        }
        ops[0] = n->a;
        ops[1] = n->b;
        break;
    case VELO_AST_UNARY:
        ops[0] = n->a;
        break;
    case VELO_AST_BINARY:
        if (n->op == VELO_TOK_KW_AND || n->op == VELO_TOK_KW_OR) {
            return NULL;
        }
        ops[0] = n->a;
        ops[1] = n->b;
        break;
    case VELO_AST_CHAIN:
        /* The operands past the second run only if the first test holds:
         * plain, or the hoist refuses (ph_cond_part_parks). */
        if (n->aux < 2 || n->items.count < (size_t)n->aux + 1) {
            return NULL;
        }
        for (size_t i = 2; i <= (size_t)n->aux; i++) {
            if (!nested_plain(n->items.items[i])) {
                return NULL;
            }
        }
        ops[0] = n->items.items[0];
        ops[1] = n->items.items[1];
        break;
    default:
        return NULL;
    }
    const velo_ast_node_t *found = NULL;
    size_t nrest = rest != NULL ? rest->count : 0;
    for (size_t i = 0; i < 3 + nrest; i++) {
        const velo_ast_node_t *o = i < 3 ? ops[i] : rest->items[i - 3];
        if (o != NULL && o->kind == VELO_AST_KWARG) {
            o = o->a;
        }
        if (o == NULL || nested_plain(o)) {
            continue;
        }
        if (found != NULL) {
            return NULL; /* a second operand with work of its own */
        }
        found = nested_read_shape(o, depth + 1);
        if (found == NULL) {
            return NULL;
        }
    }
    return found;
}

/* THE NESTED READ RULE: in a statement @p st of an eligible task, a File
 * read inside its head expression, in THE NESTED READ SHAPE, parks too:
 * natively the park hoist binds it to a temp before the statement (inside
 * the loop for a `while` condition), which is then a LET site. A read that
 * IS the head of a `let`, an assignment or a bare call is
 * file_park_site_of's; one that is the head of a `return`, `if`/`elif` or
 * `match` stays there (the hoist keeps a root call) and runs in place.
 * Stamped first, so the statement's own site may hold it (quiet). */
static void
fpp_nested_reads(fpp_t *p, const velo_ast_node_t *st)
{
    bool loop = (st->kind == VELO_AST_WHILE || st->kind == VELO_AST_FOR) &&
                !st->flag && !st->is_parallel;
    const velo_ast_node_t *head =
        st->kind == VELO_AST_EXPR_STMT || st->kind == VELO_AST_RETURN ||
                st->kind == VELO_AST_IF || st->kind == VELO_AST_MATCH ||
                (st->kind == VELO_AST_WHILE && loop)
            ? st->a
        : st->kind == VELO_AST_LET || (st->kind == VELO_AST_FOR && loop) ? st->b
        : st->kind == VELO_AST_ASSIGN && st->op == VELO_TOK_ASSIGN &&
                plain_name(st->a)
            ? st->b
            : NULL;
    if (head == NULL || p->probe) {
        return;
    }
    if (head->kind == VELO_AST_TRYPROP) {
        head = head->a;
    }
    if (!loop && site_read(head)) {
        return;
    }
    const velo_ast_node_t *rd = nested_read_shape(head, 0);
    if (rd != NULL && !rd->file_park_site) {
        ((velo_ast_node_t *)rd)->file_park_site = true;
        p->nsites++;
    }
}

static void
fpp_stmt(fpp_t *p, const velo_ast_node_t *st)
{
    fpp_nested_reads(p, st);
    const velo_ast_node_t *site = file_park_site_of(p, st);
    if (p->probe) {
        if (site != NULL && site->kind == VELO_AST_CALL &&
            offload_row_decl(site->resolved_decl)) {
            p->nprobe++;
        }
    } else if (site != NULL && !site->file_park_site) {
        ((velo_ast_node_t *)site)->file_park_site = true;
        p->nsites++;
    }
    const velo_ast_node_t *call = p->record ? call_site_of(p, st) : NULL;
    if (call != NULL &&
        !ptrs_push(&p->call_sites, &p->ncall_sites, &p->call_sites_cap, call)) {
        p->oom = true;
    }
    switch (st->kind) {
    case VELO_AST_IF:
        fpp_block(p, st->b);
        if (st->c != NULL && st->c->kind == VELO_AST_IF) {
            fpp_stmt(p, st->c);
        } else {
            fpp_block(p, st->c);
        }
        break;
    case VELO_AST_WHILE:
        if (!st->flag && !st->is_parallel) {
            fpp_block(p, st->b);
        }
        break;
    case VELO_AST_FOR:
        if (!st->flag && !st->is_parallel) {
            fpp_block(p, st->c);
        }
        break;
    case VELO_AST_BLOCK: /* `with <file>`, loop `else`, unpacking */
        fpp_block(p, st);
        break;
    case VELO_AST_MATCH:
        for (size_t i = 0; i < st->items.count; i++) {
            fpp_block(p, st->items.items[i]->c);
        }
        break;
    default:
        break;
    }
}

static void
fpp_block(fpp_t *p, const velo_ast_node_t *block)
{
    if (block == NULL || block->kind != VELO_AST_BLOCK) {
        return;
    }
    for (size_t i = 0; i < block->items.count && !p->oom; i++) {
        fpp_stmt(p, block->items.items[i]);
    }
}

static void
fpp_free(fpp_t *p)
{
    velo_lang_waits_destroy(p->waits);
    free((void *)p->callees);
    free((void *)p->spawned);
    free((void *)p->sync_used);
    free((void *)p->call_sites);
    free((void *)p->wrappers);
}

/* ------------------------------------------- a task over an offload row --- */

typedef struct {
    const fpp_t *p;
    const velo_ast_node_t *decl;
    bool bad;
} callee_q_t;

static velo_ast_visit_t
callee_visit(const velo_ast_node_t *n, void *ctx)
{
    callee_q_t *q = ctx;
    if (n->resolved_decl != q->decl) {
        return VELO_AST_VISIT_DESCEND;
    }
    const fpp_t *p = q->p;
    if (n->kind == VELO_AST_CALL) {
        q->bad = !ptrs_has(p->spawned, p->nspawned, n) &&
                 !ptrs_has(p->call_sites, p->ncall_sites, n);
    } else if (n->kind == VELO_AST_IDENT || n->kind == VELO_AST_ATTR) {
        q->bad = !ptrs_has(p->callees, p->ncallees, n);
    }
    return q->bad ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/* May the wrapper @p d park? Only where every caller can take the park:
 * each call of @p d is spawned or one of the call_sites recorded so far (an
 * eligible task's, or a taken wrapper's), and nothing else names @p d (a
 * function value could be called anywhere). */
static bool
offload_callee_ok(const fpp_t *p, const velo_ast_node_t *program,
                  const velo_ast_node_t *d)
{
    callee_q_t q = {p, d, false};
    (void)velo_ast_visit(program, callee_visit, &q);
    return !q.bad;
}

/* The wrappers: every task neither eligible nor a generator whose body
 * calls a row with park-site ops, or a wrapper, to a fixpoint. */
static void
wrappers_collect(fpp_t *p, const velo_ast_node_t *program, const bool *eligible)
{
    for (bool grew = true; grew && !p->oom;) {
        grew = false;
        for (size_t i = 0; i < program->items.count && !p->oom; i++) {
            const velo_ast_node_t *d = program->items.items[i];
            if (eligible[i] || d->kind != VELO_AST_TASK_DECL || d->b == NULL ||
                d->is_generator || ptrs_has(p->wrappers, p->nwrappers, d)) {
                continue;
            }
            reach_q_t q = {p, false};
            (void)velo_ast_visit(d->b, reach_visit, &q);
            if (q.found) {
                grew = true;
                if (!ptrs_push(&p->wrappers, &p->nwrappers, &p->wrappers_cap,
                               d)) {
                    p->oom = true;
                }
            }
        }
    }
}

typedef struct {
    const fpp_t *p;
    const bool *parks; /* parallel to p->wrappers */
    bool found;
} parks_q_t;

/* A call_site of a wrapper that parks. */
static velo_ast_visit_t
parks_visit(const velo_ast_node_t *n, void *ctx)
{
    parks_q_t *q = ctx;
    const fpp_t *p = q->p;
    if (n->kind == VELO_AST_CALL &&
        ptrs_has(p->call_sites, p->ncall_sites, n)) {
        for (size_t w = 0; w < p->nwrappers; w++) {
            if (p->wrappers[w] == n->resolved_decl && q->parks[w]) {
                q->found = true;
            }
        }
    }
    return q->found ? VELO_AST_VISIT_STOP : VELO_AST_VISIT_DESCEND;
}

/**
 * THE WRAPPER RULE (docs/regex-budget-design.md §3): which wrappers park,
 * and their sites.
 * Down the chain, a wrapper is TAKEN when offload_callee_ok holds for it,
 * reading the call_sites of the eligible tasks and of the wrappers already
 * taken; up the chain, a taken wrapper PARKS when its body holds a site of
 * a row with park-site ops, or a call_site of a wrapper that parks. A
 * wrapper that parks suspends, so its own File operations are sites too;
 * one that is not taken keeps every call in it synchronous, for every
 * caller. A wrapper taken but parking on nothing is left as it is: a
 * wrapper's call_site of a parking wrapper makes it park itself.
 */
static void
wrappers_settle(fpp_t *p, const velo_ast_node_t *program)
{
    size_t nw = p->nwrappers;
    bool *taken = calloc(nw > 0 ? nw : 1, sizeof *taken);
    bool *parks = calloc(nw > 0 ? nw : 1, sizeof *parks);
    p->oom = p->oom || taken == NULL || parks == NULL;
    p->record = true;
    for (bool grew = true; grew && !p->oom;) {
        grew = false;
        for (size_t w = 0; w < nw && !p->oom; w++) {
            if (taken[w] || !offload_callee_ok(p, program, p->wrappers[w])) {
                continue;
            }
            taken[w] = grew = true;
            p->probe = true; /* its call_sites; its row sites into nprobe */
            p->nprobe = 0;
            fpp_block(p, p->wrappers[w]->b);
            p->probe = false;
            parks[w] = p->nprobe > 0;
        }
    }
    p->record = false;
    for (bool grew = true; grew && !p->oom;) {
        grew = false;
        for (size_t w = 0; w < nw; w++) {
            parks_q_t q = {p, parks, false};
            if (taken[w] && !parks[w]) {
                (void)velo_ast_visit(p->wrappers[w]->b, parks_visit, &q);
            }
            if (q.found) {
                parks[w] = grew = true;
            }
        }
    }
    for (size_t w = 0; w < nw && !p->oom; w++) {
        if (parks[w]) {
            fpp_block(p, p->wrappers[w]->b);
        }
    }
    free(taken);
    free(parks);
}

static velo_ast_visit_t
clear_visit(const velo_ast_node_t *n, void *ctx)
{
    (void)ctx;
    ((velo_ast_node_t *)n)->file_park_site = false;
    return VELO_AST_VISIT_DESCEND;
}

static velo_ast_visit_t
count_visit(const velo_ast_node_t *n, void *ctx)
{
    if (n->file_park_site) {
        (*(size_t *)ctx)++;
    }
    return VELO_AST_VISIT_DESCEND;
}

velo_error_code_t
velo_lang_file_park_sites_stamp(const velo_ast_node_t *program,
                                size_t *out_count)
{
    *out_count = 0;
    if (program == NULL) {
        return VELO_SUCCESS;
    }
    if (program->ival != 0) {
        /* The park hoist rewrote the tree after the first stamp, and a node
         * it moved keeps its flag: the sites stay the ones the unhoisted
         * tree (the VM's) has. A re-stamp would make every read the hoist
         * bound to a temp a LET site, and one the plan left in place a park. */
        (void)velo_ast_visit(program, count_visit, out_count);
        return VELO_SUCCESS;
    }
    (void)velo_ast_visit(program, clear_visit, NULL);
    if (!program_file_parks(program) ||
        velo_lang_program_pipe_latched(program)) {
        return VELO_SUCCESS;
    }
    fpp_t p = {0};
    p.waits = velo_lang_waits_create_without_sites(program);
    p.oom = p.waits == NULL;
    if (!p.oom) {
        (void)velo_ast_visit(program, refs_visit, &p);
    }
    if (!p.oom) {
        (void)velo_ast_visit(program, sync_use_visit, &p);
    }
    size_t n_items = program->items.count;
    bool *eligible = calloc(n_items > 0 ? n_items : 1, sizeof *eligible);
    p.oom = p.oom || eligible == NULL;
    for (size_t i = 0; i < n_items && !p.oom; i++) {
        const velo_ast_node_t *d = program->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->b != NULL && !d->is_generator) {
            eligible[i] =
                !ptrs_has(p.sync_used, p.nsync, d) ||
                velo_lang_waits_body(p.waits, d, VELO_LANG_WAIT_MODE_NATIVE);
        }
    }
    if (eligible != NULL) {
        wrappers_collect(&p, program, eligible);
        /* The eligible tasks' sites, and (only when a wrapper needs them) the
         * calls they could park on. */
        p.record = p.nwrappers > 0;
        for (size_t i = 0; i < n_items && !p.oom; i++) {
            if (eligible[i]) {
                fpp_block(&p, program->items.items[i]->b);
            }
        }
        wrappers_settle(&p, program);
    }
    free(eligible);
    bool oom = p.oom;
    size_t n = p.nsites;
    fpp_free(&p);
    if (oom) {
        (void)velo_ast_visit(program, clear_visit, NULL);
        return VELO_ERROR_OUT_OF_MEMORY;
    }
    *out_count = n;
    return VELO_SUCCESS;
}

bool
velo_lang_file_park_site(const velo_ast_node_t *node)
{
    return node != NULL && node->file_park_site;
}
