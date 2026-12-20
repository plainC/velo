/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The shared exit plan (gitea #563 S0, docs/convergence-root-cause-design.md
 * §5): its shape table — one row per shape, each a case in
 * tests/lang_cases/exit_plan.velo whose printed plan is asserted EXACTLY —
 * and the CROSS-CHECK that is S0's teeth: for every escape, the obligation
 * list the plan computes must EQUAL the list each backend actually emits
 * today, captured through the Debug-only recorder (exit_plan.h). Both
 * backends run their own floors (the VM's n_defers / domains[], the C
 * emitters' n_eu_defers / domain_marks[]); the plan runs neither. So a plan
 * that disagreed with a backend on an order, a floor, an errdefer filter or
 * a scope count fails here before any consumer (S1-S4) reads it.
 *
 * The cross-check runs over the shape table AND, on POSIX, the corpus: every
 * case of every lang_cases group (codegen/ and each top-level file), every
 * examples/<name>.velo and every apps-velo/<name>.velo, with a floor on how
 * many escapes the native half compared so it cannot go silently dead. The VM
 * side compares every obligation kind; the native side the defers, errdefers
 * and joins (native rewinds and generator frees are S4's to put on the plan). A
 * Release build compiles the backends' notes out, so the cross-check is ignored
 * there.
 *
 * SHARDED: with VELO_EP_SHARD=K/N in the environment the corpus half checks
 * only the programs whose name hashes to shard K (FNV-1a, so adding a program
 * moves no other), its floors divided by N and the sparse ones (the lang-case
 * fan-outs, the examples + apps generator half) asserted unsharded only; N
 * ctest cases (tests/unit/CMakeLists.txt) check the whole corpus once between
 * them, and the shape table runs in shard 1 alone. Unset, it checks
 * everything. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen.h"
#include "velo/lang/exit_plan.h"
#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"

#include "extern_plan_xcheck.h"
#include "gen_plan_xcheck.h"
#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

#if !defined(_WIN32)
#include <dirent.h>
#endif

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ---------------------------------------------------- loading helpers --- */

typedef struct {
    velo_lang_loaded_t loaded;
    velo_lang_typeinfo_t *types;
} checked_t;

/* Load @p src under @p tag and run the recording check. False (everything
 * released) when it does not load or check — a corpus program meant to be
 * rejected, which has no escapes to compare. */
static bool
try_checked_src(const char *src, const char *tag, checked_t *c)
{
    velo_lang_eval_diag_t diag = {0};
    if (velo_case_load_src(src, tag, &c->loaded, &diag) != VELO_SUCCESS) {
        return false;
    }
    c->types = NULL;
    if (velo_lang_typecheck_types(c->loaded.merged, &diag, &c->types) !=
        VELO_SUCCESS) {
        velo_lang_typeinfo_free(c->types);
        velo_lang_loaded_free(&c->loaded);
        return false;
    }
    return true;
}

static void
load_checked(const char *name, checked_t *c)
{
    char *src = velo_case("exit_plan", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    char tag[VELO_CASE_NAME_MAX];
    snprintf(tag, sizeof tag, "exit_plan_%s", name);
    bool ok = try_checked_src(src, tag, c);
    free(src);
    TEST_ASSERT_TRUE_MESSAGE(ok, name);
}

static void
free_checked(checked_t *c)
{
    velo_lang_typeinfo_free(c->types);
    velo_lang_loaded_free(&c->loaded);
}

static bool
text_is(const velo_ast_node_t *n, const char *s)
{
    size_t len = strlen(s);
    return n != NULL && n->text != NULL && n->text_len == len &&
           memcmp(n->text, s, len) == 0;
}

/* The main-module task @p name, or @p owner's method. */
static const velo_ast_node_t *
find_decl(const velo_ast_node_t *prog, const char *owner, const char *name,
          const velo_ast_node_t **owner_out)
{
    *owner_out = NULL;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->mod_id != 0) {
            continue;
        }
        if (owner == NULL && d->kind == VELO_AST_TASK_DECL &&
            text_is(d, name)) {
            return d;
        }
        if (owner != NULL && d->kind == VELO_AST_STRUCT_DECL &&
            text_is(d, owner) && d->b != NULL) {
            for (size_t j = 0; j < d->b->items.count; j++) {
                if (text_is(d->b->items.items[j], name)) {
                    *owner_out = d;
                    return d->b->items.items[j];
                }
            }
        }
    }
    return NULL;
}

static char *
slurp(FILE *f)
{
    if (fseek(f, 0, SEEK_END) != 0) {
        return NULL;
    }
    long len = ftell(f);
    if (len < 0 || fseek(f, 0, SEEK_SET) != 0) {
        return NULL;
    }
    char *buf = (char *)malloc((size_t)len + 1);
    if (buf == NULL) {
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)len, f);
    buf[got] = '\0';
    return buf;
}

/* ---------------------------------------------------- the shape table --- */

/* Case @p name's printed plan for @p decl_name (a method when @p owner is
 * non-NULL) must be exactly @p expect. */
static void
row(const char *name, const char *owner, const char *decl_name,
    const char *expect)
{
    checked_t c;
    load_checked(name, &c);
    const velo_ast_node_t *own = NULL;
    const velo_ast_node_t *decl =
        find_decl(c.loaded.merged, owner, decl_name, &own);
    velo_lang_exit_plan_t *plan = NULL;
    velo_error_code_t rc =
        decl == NULL ? VELO_ERROR_INVALID_ARGUMENT
                     : velo_lang_exit_plan_create(c.loaded.merged, decl, &plan);
    char *got = NULL;
    if (rc == VELO_SUCCESS) {
        FILE *out = tmpfile();
        if (out != NULL) {
            velo_lang_exit_plan_print(plan, own, out);
            got = slurp(out);
            fclose(out);
        }
    }
    velo_lang_exit_plan_destroy(plan);
    free_checked(&c);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(got, name);
    if (strcmp(expect, got) != 0) {
        char msg[200];
        snprintf(msg, sizeof msg, "%s / %s", name, decl_name);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(expect, got, msg);
    }
    free(got);
}

/* ------------------------------------------------------- the recorder --- */

typedef struct {
    velo_lang_exit_ob_kind_t kind;
    const velo_ast_node_t *node;
    uint32_t scope;
} ev_t;

typedef struct {
    unsigned backend;
    const velo_ast_node_t *key;
    ev_t *ev;
    size_t n;
    size_t cap;
} run_t;

typedef struct {
    run_t *runs;
    size_t n;
    size_t cap;
} rec_t;

static rec_t g_rec;

static run_t *
rec_open(unsigned backend, const velo_ast_node_t *key)
{
    if (g_rec.n == g_rec.cap) {
        size_t nc = g_rec.cap == 0 ? 256 : g_rec.cap * 2;
        run_t *nr = (run_t *)realloc(g_rec.runs, nc * sizeof *nr);
        TEST_ASSERT_NOT_NULL(nr);
        g_rec.runs = nr;
        g_rec.cap = nc;
    }
    run_t *r = &g_rec.runs[g_rec.n++];
    *r = (run_t){.backend = backend, .key = key};
    return r;
}

static void
rec_begin(void *ctx, unsigned backend, const velo_ast_node_t *key)
{
    (void)ctx;
    (void)rec_open(backend, key);
}

static void
rec_note(void *ctx, unsigned backend, const velo_ast_node_t *key,
         velo_lang_exit_ob_kind_t kind, const velo_ast_node_t *node,
         uint32_t scope)
{
    (void)ctx;
    run_t *r = NULL;
    for (size_t i = g_rec.n; i > 0 && r == NULL; i--) {
        if (g_rec.runs[i - 1].backend == backend &&
            g_rec.runs[i - 1].key == key) {
            r = &g_rec.runs[i - 1];
        }
    }
    if (r == NULL) {
        r = rec_open(backend, key);
    }
    if (r->n == r->cap) {
        size_t nc = r->cap == 0 ? 8 : r->cap * 2;
        ev_t *ne = (ev_t *)realloc(r->ev, nc * sizeof *ne);
        TEST_ASSERT_NOT_NULL(ne);
        r->ev = ne;
        r->cap = nc;
    }
    r->ev[r->n++] = (ev_t){.kind = kind, .node = node, .scope = scope};
}

static void
rec_clear(void)
{
    for (size_t i = 0; i < g_rec.n; i++) {
        free(g_rec.runs[i].ev);
    }
    g_rec.n = 0;
}

/* ------------------------------------------------ the cross-check --- */

#define EP_MAX_PLANS 4096

typedef struct {
    size_t programs;   /* programs compared */
    size_t native;     /* ... of which the C backend lowered */
    size_t exits;      /* escapes compared on the VM */
    size_t native_cmp; /* escapes compared natively */
    size_t obs;        /* obligations compared on the VM */
} stats_t;

static stats_t g_stats;

static bool
is_template(const velo_ast_node_t *d)
{
    return d->c != NULL && d->c->items.count > 0;
}

/* Every body either backend compiles: tasks and struct/enum methods of every
 * module (the stdlib's escapes are recorded too), generic templates skipped
 * (their checked clones are items of their own). */
static size_t
build_plans(const char *what, const velo_ast_node_t *prog,
            velo_lang_exit_plan_t **plans)
{
    size_t n = 0;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        if (d->kind == VELO_AST_TASK_DECL && d->b != NULL && !is_template(d)) {
            TEST_ASSERT_TRUE_MESSAGE(n < EP_MAX_PLANS, what);
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, velo_lang_exit_plan_create(prog, d, &plans[n]),
                what);
            n++;
        } else if ((d->kind == VELO_AST_STRUCT_DECL ||
                    d->kind == VELO_AST_ENUM_DECL) &&
                   d->b != NULL && !is_template(d)) {
            for (size_t j = 0; j < d->b->items.count; j++) {
                const velo_ast_node_t *m = d->b->items.items[j];
                if (m->kind != VELO_AST_TASK_DECL || m->b == NULL) {
                    continue;
                }
                TEST_ASSERT_TRUE_MESSAGE(n < EP_MAX_PLANS, what);
                TEST_ASSERT_EQUAL_INT_MESSAGE(
                    VELO_SUCCESS,
                    velo_lang_exit_plan_create(prog, m, &plans[n]), what);
                n++;
            }
        }
    }
    return n;
}

static bool
is_edge_key(const velo_ast_node_t *k)
{
    switch (k->kind) {
    case VELO_AST_RETURN:
    case VELO_AST_FAIL:
    case VELO_AST_TRYPROP:
    case VELO_AST_BREAK:
    case VELO_AST_CONTINUE:
    case VELO_AST_WITH:
        return true;
    default:
        return false;
    }
}

static bool
ob_matches(const velo_lang_exit_ob_t *ob, const ev_t *ev)
{
    if (ob->kind != ev->kind) {
        return false;
    }
    return ob->kind == VELO_LANG_EXIT_OB_JOIN ? ob->scope == ev->scope
                                              : ob->node == ev->node;
}

/* Both backends note every obligation kind (gitea #563 S4 added the native
 * GEN_FREE / REWIND notes: a GEN_FREE from the lowering's own lazy frames,
 * a REWIND per level the edge ends a pass of). */
static bool
backend_sees(unsigned backend, velo_lang_exit_ob_kind_t kind)
{
    (void)backend;
    return kind < VELO_LANG_EXIT_OB_KIND_COUNT;
}

static void
fmt_obs(char *buf, size_t cap, const velo_lang_exit_plan_t *p,
        const velo_lang_exit_t *x, unsigned backend, bool joins)
{
    size_t at = 0;
    buf[0] = '\0';
    for (uint32_t k = 0; k < x->count && at < cap; k++) {
        const velo_lang_exit_ob_t *ob = &p->obs[x->first + k];
        if (!backend_sees(backend, ob->kind) ||
            (x->kind == VELO_LANG_EXIT_FALL_THROUGH &&
             (ob->kind == VELO_LANG_EXIT_OB_JOIN) != joins)) {
            continue;
        }
        at += (size_t)snprintf(buf + at, cap - at, "%s@%u ",
                               velo_lang_exit_ob_kind_id(ob->kind),
                               ob->node != NULL ? ob->node->line : 0u);
    }
}

static void
fmt_run(char *buf, size_t cap, const run_t *r)
{
    size_t at = 0;
    buf[0] = '\0';
    for (size_t k = 0; k < r->n && at < cap; k++) {
        at += (size_t)snprintf(buf + at, cap - at, "%s@%u ",
                               velo_lang_exit_ob_kind_id(r->ev[k].kind),
                               r->ev[k].node != NULL ? r->ev[k].node->line
                                                     : r->ev[k].scope);
    }
}

/* Does run @p r equal exit @p x's obligations as @p backend emits them? For
 * a fall-through, @p joins picks its join half (keyed on the WITH) or its
 * defer half (keyed on the body). */
static bool
run_equals(const velo_lang_exit_plan_t *p, const velo_lang_exit_t *x,
           const run_t *r, bool joins)
{
    size_t at = 0;
    for (uint32_t k = 0; k < x->count; k++) {
        const velo_lang_exit_ob_t *ob = &p->obs[x->first + k];
        if (!backend_sees(r->backend, ob->kind) ||
            (x->kind == VELO_LANG_EXIT_FALL_THROUGH &&
             (ob->kind == VELO_LANG_EXIT_OB_JOIN) != joins)) {
            continue;
        }
        if (at >= r->n || !ob_matches(ob, &r->ev[at])) {
            return false;
        }
        at++;
    }
    return at == r->n;
}

/* Compare exit @p x against every recorded emission of @p backend keyed
 * @p key. Returns how many emissions there were. */
static size_t
compare_key(const char *what, const velo_lang_exit_plan_t *p,
            const velo_lang_exit_t *x, unsigned backend,
            const velo_ast_node_t *key, bool joins)
{
    size_t seen = 0;
    for (size_t i = 0; i < g_rec.n; i++) {
        const run_t *r = &g_rec.runs[i];
        if (r->backend != backend || r->key != key) {
            continue;
        }
        seen++;
        if (!run_equals(p, x, r, joins)) {
            char want[400];
            char got[400];
            char msg[1100];
            fmt_obs(want, sizeof want, p, x, backend, joins);
            fmt_run(got, sizeof got, r);
            snprintf(
                msg, sizeof msg,
                "%s: %.*s@%u: %s@%u:%u: %s emits [%s] plan [%s]", what,
                (int)p->decl->text_len, p->decl->text, p->decl->line,
                velo_lang_exit_kind_id(x->kind), x->node->line, x->node->col,
                backend == VELO_LANG_EXIT_REC_VM ? "VM" : "native", got, want);
            TEST_FAIL_MESSAGE(msg);
        }
    }
    return seen;
}

/* How many obligations of @p x @p backend emits (a fall-through's half). */
static uint32_t
expected_count(const velo_lang_exit_plan_t *p, const velo_lang_exit_t *x,
               unsigned backend, bool joins)
{
    uint32_t n = 0;
    for (uint32_t k = 0; k < x->count; k++) {
        const velo_lang_exit_ob_t *ob = &p->obs[x->first + k];
        if (backend_sees(backend, ob->kind) &&
            (x->kind != VELO_LANG_EXIT_FALL_THROUGH ||
             (ob->kind == VELO_LANG_EXIT_OB_JOIN) == joins)) {
            n++;
        }
    }
    return n;
}

/* One backend's half of the comparison for exit @p x. An exit the backend
 * never emitted at all is legal only when the plan owes nothing there (a
 * body-less edge needs no emission: a block without defers has no
 * fall-through defer run); otherwise it is a dropped edge. */
static void
compare_exit(const char *what, const velo_lang_exit_plan_t *p,
             const velo_lang_exit_t *x, unsigned backend)
{
    bool ft = x->kind == VELO_LANG_EXIT_FALL_THROUGH;
    for (int half = 0; half < (ft ? 2 : 1); half++) {
        bool joins = half == 1;
        const velo_ast_node_t *key = ft && !joins ? x->node->b : x->node;
        size_t seen = compare_key(what, p, x, backend, key, joins);
        if (seen == 0 && expected_count(p, x, backend, joins) > 0) {
            char msg[400];
            snprintf(msg, sizeof msg,
                     "%s: %.*s@%u: %s@%u:%u: %s never emits this edge", what,
                     (int)p->decl->text_len, p->decl->text, p->decl->line,
                     velo_lang_exit_kind_id(x->kind), x->node->line,
                     x->node->col,
                     backend == VELO_LANG_EXIT_REC_VM ? "VM" : "native");
            TEST_FAIL_MESSAGE(msg);
        }
    }
}

static bool
planned(velo_lang_exit_plan_t *const *plans, size_t nplans,
        const velo_ast_node_t *key)
{
    for (size_t i = 0; i < nplans; i++) {
        if (velo_lang_exit_plan_find(plans[i], key) != NULL) {
            return true;
        }
    }
    return false;
}

/* Which decl's plan holds @p decl's emitted chunk: every native edge keys a
 * node of a body both sides compiled, so a native-only miss is a body the C
 * backend never emitted (an unreachable task is pruned, gitea #166). */
static bool
native_emitted_any(const velo_lang_exit_plan_t *p)
{
    for (size_t i = 0; i < p->n_exits; i++) {
        const velo_lang_exit_t *x = &p->exits[i];
        const velo_ast_node_t *key =
            x->kind == VELO_LANG_EXIT_FALL_THROUGH ? x->node->b : x->node;
        for (size_t r = 0; r < g_rec.n; r++) {
            if (g_rec.runs[r].backend == VELO_LANG_EXIT_REC_NATIVE &&
                (g_rec.runs[r].key == key || g_rec.runs[r].key == x->node)) {
                return true;
            }
        }
    }
    return false;
}

/* Cross-check checked program @p prog: build every body's plan, compile it
 * with the VM and the C backend under the recorder, compare. When
 * @p need_native, the C backend must lower it (never a silent skip). */
static void
cross_program(const char *what, const velo_ast_node_t *prog, bool need_native)
{
    static velo_lang_exit_plan_t *plans[EP_MAX_PLANS];
    /* Plans first: the C backend re-checks and frees the typeinfo it
     * re-stamped every rtype with, so nothing may read a type after it. */
    size_t nplans = build_plans(what, prog, plans);
    /* The generator plan's cross-check rides the same two compiles (gitea
     * #568 S1, gen_plan_xcheck.h). */
    gen_xcheck_begin(what, prog);
    /* So does the recorded @extern plan's (gitea #569 S2,
     * extern_plan_xcheck.h). */
    extern_xcheck_begin(what, prog);
    const velo_lang_exit_rec_sink_t sink = {
        .begin = rec_begin, .note = rec_note, .ctx = NULL};
    rec_clear();
    velo_lang_exit_rec_install(&sink);
    velo_lang_program_t vm = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t vrc = velo_lang_compile_program(prog, &vm, &diag);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lang_eval_diag_t cdiag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(prog, out, &cdiag);
    fclose(out);
    velo_lang_exit_rec_install(NULL);
    gen_xcheck_end(what, vrc == VELO_SUCCESS, crc == VELO_SUCCESS);
    extern_xcheck_end(what, vrc == VELO_SUCCESS, crc == VELO_SUCCESS);
    if (vrc == VELO_SUCCESS) {
        velo_lang_program_free(&vm);
    }
    if (need_native) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, vrc, what);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc, what);
    }
    if (vrc != VELO_SUCCESS) {
        /* A corpus program the VM declines (`parallel for`): nothing was
         * emitted to compare. */
        rec_clear();
        for (size_t i = 0; i < nplans; i++) {
            velo_lang_exit_plan_destroy(plans[i]);
        }
        return;
    }
    bool native = crc == VELO_SUCCESS;
    g_stats.programs++;
    g_stats.native += native ? 1 : 0;
    for (size_t i = 0; i < nplans; i++) {
        const velo_lang_exit_plan_t *p = plans[i];
        bool nat_here = native && native_emitted_any(p);
        if (need_native && p->decl->mod_id == 0 && !nat_here) {
            /* A shape-table case the C backend lowers: every main-module
             * body owing native-visible obligations must show up. */
            for (size_t e = 0; e < p->n_exits; e++) {
                const velo_lang_exit_t *x = &p->exits[e];
                if (!x->dead && (expected_count(p, x, VELO_LANG_EXIT_REC_NATIVE,
                                                false) > 0 ||
                                 expected_count(p, x, VELO_LANG_EXIT_REC_NATIVE,
                                                true) > 0)) {
                    char msg[300];
                    snprintf(msg, sizeof msg,
                             "%s: %.*s: the C backend emitted none of its "
                             "edges",
                             what, (int)p->decl->text_len, p->decl->text);
                    TEST_FAIL_MESSAGE(msg);
                }
            }
        }
        for (size_t e = 0; e < p->n_exits; e++) {
            const velo_lang_exit_t *x = &p->exits[e];
            /* A DEAD fall-through is emitted by the VM (compile_block emits
             * a block's defers even after a terminal statement) and skipped
             * natively (lower_block_stmts_scoped's terminal guard): compared
             * on the VM only. */
            compare_exit(what, p, x, VELO_LANG_EXIT_REC_VM);
            g_stats.exits++;
            g_stats.obs += x->count;
            if (nat_here && !x->dead) {
                compare_exit(what, p, x, VELO_LANG_EXIT_REC_NATIVE);
                g_stats.native_cmp++;
            }
        }
    }
    /* No backend emits an edge the plan does not know. */
    for (size_t r = 0; r < g_rec.n; r++) {
        const run_t *run = &g_rec.runs[r];
        if (run->backend == VELO_LANG_EXIT_REC_NATIVE && !native) {
            continue;
        }
        if (is_edge_key(run->key) && !planned(plans, nplans, run->key)) {
            char msg[300];
            snprintf(msg, sizeof msg, "%s: %s emits an unplanned edge at %u:%u",
                     what,
                     run->backend == VELO_LANG_EXIT_REC_VM ? "VM" : "native",
                     run->key->line, run->key->col);
            TEST_FAIL_MESSAGE(msg);
        }
    }
    rec_clear();
    for (size_t i = 0; i < nplans; i++) {
        velo_lang_exit_plan_destroy(plans[i]);
    }
}

/* The recorder is compiled into the backends in Debug builds only. */
static bool
recorder_live(void)
{
#ifdef NDEBUG
    return false;
#else
    return true;
#endif
}

static void
cross_case(const char *name, bool need_native)
{
    if (!recorder_live()) {
        TEST_IGNORE_MESSAGE("the S0 recorder is Debug-only");
    }
    checked_t c;
    load_checked(name, &c);
    cross_program(name, c.loaded.merged, need_native);
    free_checked(&c);
}

/* ------------------------------------------------------- the rows --- */

static void
test_exit_plan_return_two_scopes(void)
{
    /* Inner block defer, inner join, outer block defer, outer join, task
     * defer; the errdefer is not on a non-error edge. Both fall-throughs
     * are dead (the inner body returns). */
    row("ep_return_scopes", NULL, "main",
        "exit-plan: main@8: 4 exits\n"
        "exit: main@20:13 return: defer@17, join inner@16, defer@14, join "
        "outer@13, defer@9\n"
        "exit: main@16:9 fall-through dead: defer@17, join inner@16\n"
        "exit: main@13:5 fall-through dead: defer@14, join outer@13\n"
        "exit: main@21:5 return: defer@9\n");
    cross_case("ep_return_scopes", true);
}

static void
test_exit_plan_frame_edges_rewind_nothing(void)
{
    /* the loop rewinds (MM v3 §2.4): `continue` owes its rewind, the
     * frame-ending edges owe none (velo_lang_exit_rewinds_loops) */
    row("ep_frame_edges_rewind_nothing", NULL, "work",
        "exit-plan: work@12: 5 exits\n"
        "exit: work@16:13 return: none\n"
        "exit: work@18:13 fail error: none\n"
        "exit: work@19:20 propagate error: none\n"
        "exit: work@21:13 continue: rewind@13\n"
        "exit: work@22:5 return: none\n");
    cross_case("ep_frame_edges_rewind_nothing", true);
}

static void
test_exit_plan_fail_runs_errdefers(void)
{
    row("ep_fail_errdefer", NULL, "work",
        "exit-plan: work@6: 2 exits\n"
        "exit: work@14:9 fail error: errdefer@12, join d@11, errdefer@9, "
        "defer@7\n"
        "exit: work@11:5 fall-through dead: join d@11\n");
    cross_case("ep_fail_errdefer", true);
}

static void
test_exit_plan_propagate_leaves_every_scope(void)
{
    row("ep_propagate", NULL, "work",
        "exit-plan: work@12: 4 exits\n"
        "exit: work@21:30 propagate error: defer@19, join inner@18, "
        "errdefer@16, join outer@15, errdefer@13\n"
        "exit: work@18:9 fall-through: defer@19, join inner@18\n"
        "exit: work@15:5 fall-through: join outer@15\n"
        "exit: work@23:5 return: none\n");
    cross_case("ep_propagate", true);
}

static void
test_exit_plan_labelled_break(void)
{
    /* Down to the TARGET's entry: the inner pass's defer, the join of the
     * Domain opened between the loops, the outer pass's defer; then the
     * crossed level's rewind and the target's. */
    row("ep_break_labelled", NULL, "main",
        "exit-plan: main@9: 3 exits\n"
        "exit: main@22:21 break 'outer': defer@18, join d@16, defer@14, "
        "rewind@17, rewind@13\n"
        "exit: main@23:17 continue: defer@18, rewind@17\n"
        "exit: main@16:9 fall-through: join d@16\n");
    cross_case("ep_break_labelled", true);
}

/* One loop-table row (gitea #563 S4): the loop at @p line, its verdicts. */
typedef struct {
    uint32_t line;
    bool lazy;
    bool rewinds;
    bool instance;
} loop_row_t;

/* One break/continue's TARGET (gitea #563 S4): the exit at @p line:@p col
 * jumps to the loop at @p target_line. */
typedef struct {
    uint32_t line;
    uint32_t col;
    uint32_t target_line;
} target_row_t;

/* Case @p name's plan for @p decl_name has exactly the loop table @p loops
 * (in entry order) and every break/continue targets as @p targets says. */
static void
loop_rows(const char *name, const char *decl_name, const loop_row_t *loops,
          size_t nloops, const target_row_t *targets, size_t ntargets)
{
    checked_t c;
    load_checked(name, &c);
    const velo_ast_node_t *own = NULL;
    const velo_ast_node_t *decl =
        find_decl(c.loaded.merged, NULL, decl_name, &own);
    TEST_ASSERT_NOT_NULL_MESSAGE(decl, name);
    velo_lang_exit_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_exit_plan_create(c.loaded.merged, decl, &plan),
        name);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(nloops, plan->n_loops, name);
    for (size_t i = 0; i < nloops; i++) {
        const velo_lang_exit_loop_t *l = &plan->loops[i];
        char msg[120];
        snprintf(msg, sizeof msg, "%s: loop@%u", name, loops[i].line);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(loops[i].line, l->node->line, msg);
        TEST_ASSERT_EQUAL_MESSAGE(loops[i].lazy, l->lazy, msg);
        TEST_ASSERT_EQUAL_MESSAGE(loops[i].rewinds, l->rewinds, msg);
        TEST_ASSERT_EQUAL_MESSAGE(loops[i].instance, l->instance, msg);
        TEST_ASSERT_EQUAL_PTR_MESSAGE(
            l, velo_lang_exit_plan_loop(plan, l->node), msg);
    }
    size_t seen = 0;
    for (size_t e = 0; e < plan->n_exits; e++) {
        const velo_lang_exit_t *x = &plan->exits[e];
        if (x->kind != VELO_LANG_EXIT_BREAK &&
            x->kind != VELO_LANG_EXIT_CONTINUE) {
            TEST_ASSERT_NULL_MESSAGE(x->target, name);
            continue;
        }
        for (size_t t = 0; t < ntargets; t++) {
            if (targets[t].line == x->node->line &&
                targets[t].col == x->node->col) {
                char msg[120];
                snprintf(msg, sizeof msg, "%s: target of %u:%u", name,
                         x->node->line, x->node->col);
                TEST_ASSERT_NOT_NULL_MESSAGE(x->target, msg);
                TEST_ASSERT_EQUAL_UINT32_MESSAGE(targets[t].target_line,
                                                 x->target->line, msg);
                seen++;
            }
        }
    }
    TEST_ASSERT_EQUAL_size_t_MESSAGE(ntargets, seen, name);
    velo_lang_exit_plan_destroy(plan);
    free_checked(&c);
}

static void
test_exit_plan_loop_table_and_targets(void)
{
    /* A labelled break resolves past the inner loop to `outer`; the
     * unlabelled continue to the innermost. Both levels are iteration
     * scopes (the rewinds the labelled-break row lists). */
    const loop_row_t lb[] = {{13, false, true, false},
                             {17, false, true, false}};
    const target_row_t lbt[] = {{22, 21, 13}, {23, 17, 17}};
    loop_rows("ep_break_labelled", "main", lb, 2, lbt, 2);
    /* Two lazy pulls, each an eligible INSTANCE scope (never an iteration
     * scope); the unlabelled break targets the inner, `break outer` the
     * outer. */
    const loop_row_t lz[] = {{9, true, false, true}, {10, true, false, true}};
    const target_row_t lzt[] = {{12, 17, 10}, {14, 17, 9}};
    loop_rows("ep_lazy_break", "main", lz, 2, lzt, 2);
}

static void
test_exit_plan_lazy_return_frees_instances(void)
{
    /* Retention class (b): both lazy levels freed, innermost first, BEFORE
     * the chain. */
    row("ep_lazy_return", NULL, "find",
        "exit-plan: find@8: 2 exits\n"
        "exit: find@16:17 return: gen-free@12, gen-free@11, defer@13, "
        "defer@9\n"
        "exit: find@17:5 return: defer@9\n");
    cross_case("ep_lazy_return", true);
}

static void
test_exit_plan_lazy_break(void)
{
    /* The crossed lazy level: its free and its INSTANCE rewind; the lazy
     * target: its free (its instance rewind is the loop end's). */
    row("ep_lazy_break", NULL, "main",
        "exit-plan: main@8: 2 exits\n"
        "exit: main@12:17 break: gen-free@10\n"
        "exit: main@14:17 break 'outer': gen-free@10, rewind@10, "
        "gen-free@9\n");
    cross_case("ep_lazy_break", true);
}

static void
test_exit_plan_eager_varargs(void)
{
    /* A `*args` / `**kwargs` generator call is collected EAGERLY by both
     * backends: no GEN_FREE on any edge out of it (velo_lang_for_lazy_pull_
     * lowered; the S1 review's Blocker — the wide rule planned one, and the
     * VM, now reading the plan, refused the program). */
    row("ep_eager_varargs", NULL, "first",
        "exit-plan: first@16: 2 exits\n"
        "exit: first@22:13 return: defer@18\n"
        "exit: first@23:5 return: defer@18\n");
    row("ep_eager_varargs", NULL, "main",
        "exit-plan: main@32: 3 exits\n"
        "exit: main@38:13 continue: none\n"
        "exit: main@40:13 break: none\n"
        "exit: main@44:13 break: none\n");
    cross_case("ep_eager_varargs", true);
}

static void
test_exit_plan_fall_through(void)
{
    row("ep_fall_through", NULL, "main",
        "exit-plan: main@15: 1 exit\n"
        "exit: main@16:5 fall-through: defer@17, join m@16\n");
    row("ep_fall_through", NULL, "dead",
        "exit-plan: dead@8: 2 exits\n"
        "exit: dead@13:9 return: defer@10, join d@9\n"
        "exit: dead@9:5 fall-through dead: defer@10, join d@9\n");
    cross_case("ep_fall_through", true);
}

static void
test_exit_plan_defer_body_edge(void)
{
    /* The break of a loop INSIDE a defer body: only that loop's own
     * obligations — the task's defer being run is not re-entered. */
    row("ep_defer_body_break", NULL, "main",
        "exit-plan: main@4: 1 exit\n"
        "exit: main@8:17 break in-defer@5: rewind@6\n");
    cross_case("ep_defer_body_break", true);
}

static void
test_exit_plan_match_arm_fail(void)
{
    /* Natively lowered since gitea #563 S6 (#319: the park-free `match`
     * holding the escape is walked, its arm emits the join): both
     * backends are cross-checked. */
    row("ep_match_arm_fail", NULL, "scan",
        "exit-plan: scan@11: 3 exits\n"
        "exit: scan@21:21 fail error: defer@16, join d@14, errdefer@12\n"
        "exit: scan@14:5 fall-through: join d@14\n"
        "exit: scan@24:5 return: none\n");
    cross_case("ep_match_arm_fail", true);
}

static void
test_exit_plan_generator_exits(void)
{
    row("ep_generator_exits", NULL, "gen",
        "exit-plan: gen@4: 2 exits\n"
        "exit: gen@11:13 break: defer@8\n"
        "exit: gen@13:5 return: defer@5\n");
    cross_case("ep_generator_exits", true);
}

static void
test_exit_plan_method(void)
{
    row("ep_method", "Acc", "add",
        "exit-plan: Acc.add@6: 1 exit\n"
        "exit: Acc.add@10:9 return: defer@7\n");
    cross_case("ep_method", true);
}

/* #545's divergence-hunt probes (§6): each a shape row and a cross-check
 * here, and a tools/parity.sh run by hand (the S0 report lists the
 * outcomes). */
static void
test_exit_plan_probe_fault_in_defer(void)
{
    row("ep_fault_in_defer", NULL, "main",
        "exit-plan: main@9: 2 exits\n"
        "exit: main@19:17 break: defer@15, rewind@14\n"
        "exit: main@11:5 fall-through: defer@12, join d@11\n");
    cross_case("ep_fault_in_defer", true);
}

static void
test_exit_plan_probe_cancel_errdefer(void)
{
    row("ep_cancel_errdefer", NULL, "main",
        "exit-plan: main@12: 1 exit\n"
        "exit: main@13:5 fall-through: defer@14, join d@13\n");
    cross_case("ep_cancel_errdefer", true);
}

static void
test_exit_plan_probe_nested_generators(void)
{
    row("ep_nested_generators", NULL, "main",
        "exit-plan: main@18: 1 exit\n"
        "exit: main@21:13 break: gen-close@19, gen-free@19\n");
    cross_case("ep_nested_generators", true);
}

static void
test_exit_plan_probe_continue_through_defer(void)
{
    row("ep_continue_through_defer", NULL, "main",
        "exit-plan: main@4: 2 exits\n"
        "exit: main@14:17 continue: defer@10, rewind@9\n"
        "exit: main@16:17 continue 'outer': defer@10, defer@6, rewind@9, "
        "rewind@5\n");
    cross_case("ep_continue_through_defer", true);
}

static void
test_exit_plan_probe_return_value_order(void)
{
    row("ep_return_value_order", NULL, "f",
        "exit-plan: f@3: 1 exit\n"
        "exit: f@8:5 return: defer@5\n");
    cross_case("ep_return_value_order", true);
}

static void
test_exit_plan_method_generator_pull(void)
{
    /* A pull through a generator METHOD is lazy (escape.c's one rule):
     * both instances freed on the return and the labelled break. The
     * crossed inner level is an INSTANCE scope (its method runs on an outer
     * receiver that only reads it), so the break ends its pass too. */
    row("ep_method_gen_pull", NULL, "find",
        "exit-plan: find@11: 3 exits\n"
        "exit: find@15:17 break 'outer': gen-free@13, rewind@13, "
        "gen-free@12\n"
        "exit: find@17:17 return: gen-free@13, gen-free@12\n"
        "exit: find@18:5 return: none\n");
    cross_case("ep_method_gen_pull", true);
}

static void
test_exit_plan_gen_match_arm_return(void)
{
    /* gitea #563 S4 review: the step walker's match arm passes no loop
     * context, yet the delegation loop around it is still open — the
     * native recorder must note its GEN_FREE (the cross-check fails if the
     * arm hides the enclosing loop). */
    row("ep_gen_match_return", NULL, "outer",
        "exit-plan: outer@9: 1 exit\n"
        "exit: outer@14:17 return: gen-free@10\n");
    cross_case("ep_gen_match_return", true);
}

static void
test_exit_plan_propagate_frees_lazy_instances(void)
{
    /* gitea #571: a `!` leaves the frame like a `return` — both lazy levels
     * freed, innermost first, before the chain; the fallible pull's own `!`
     * frees the OUTER level only (its own instance ended with the failure,
     * and the walk reaches its iterable before entering the loop). */
    row("ep_propagate_lazy", NULL, "work",
        "exit-plan: work@23: 3 exits\n"
        "exit: work@29:34 propagate error: gen-free@28, gen-free@27, "
        "defer@24\n"
        "exit: work@31:29 propagate error: gen-free@27, defer@24\n"
        "exit: work@33:5 return: defer@24\n");
    cross_case("ep_propagate_lazy", true);
}

static void
test_exit_plan_ids_and_args(void)
{
    TEST_ASSERT_EQUAL_STRING(
        "fall-through", velo_lang_exit_kind_id(VELO_LANG_EXIT_FALL_THROUGH));
    TEST_ASSERT_EQUAL_STRING("propagate",
                             velo_lang_exit_kind_id(VELO_LANG_EXIT_PROPAGATE));
    TEST_ASSERT_EQUAL_STRING("?",
                             velo_lang_exit_kind_id(VELO_LANG_EXIT_KIND_COUNT));
    TEST_ASSERT_EQUAL_STRING(
        "gen-free", velo_lang_exit_ob_kind_id(VELO_LANG_EXIT_OB_GEN_FREE));
    TEST_ASSERT_EQUAL_STRING(
        "?", velo_lang_exit_ob_kind_id(VELO_LANG_EXIT_OB_KIND_COUNT));
    velo_lang_exit_plan_t *plan = (velo_lang_exit_plan_t *)1;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_exit_plan_create(NULL, NULL, &plan));
    TEST_ASSERT_NULL(plan);
    velo_lang_exit_plan_destroy(NULL);
    TEST_ASSERT_NULL(velo_lang_exit_plan_find(NULL, NULL));
}

/* -------------------------------------------------------- the corpus --- */

/* VELO_EP_SHARD's K (0-based) and N. */
static unsigned g_shard_k = 0;
static unsigned g_shard_n = 1;

/* Parses VELO_EP_SHARD; false (after a message) when it is set but is not
 * DIGITS '/' DIGITS with 1 <= K <= N: a malformed value is fatal, never read
 * as "everything" (a shard that checked the whole corpus would pass while
 * costing what the split saves). */
static bool
shard_from_env(void)
{
    const char *v = getenv("VELO_EP_SHARD");
    if (v == NULL || *v == '\0') {
        return true;
    }
    char *end = NULL;
    unsigned long k = 0;
    unsigned long n = 0;
    bool ok = v[0] >= '0' && v[0] <= '9';
    if (ok) {
        k = strtoul(v, &end, 10);
        ok = *end == '/' && end[1] >= '0' && end[1] <= '9';
    }
    if (ok) {
        n = strtoul(end + 1, &end, 10);
        ok = *end == '\0' && n != 0 && k != 0 && k <= n && n <= 64;
    }
    if (!ok) {
        fprintf(stderr,
                "test_lang_exit_plan: VELO_EP_SHARD=%s is not K/N with "
                "1 <= K <= N <= 64\n",
                v);
        return false;
    }
    g_shard_k = (unsigned)(k - 1);
    g_shard_n = (unsigned)n;
    return true;
}

#if !defined(_WIN32)
/* Is the corpus program named @p a + @p b this shard's? A hash of its
 * name (FNV-1a), so adding a program moves no other program's shard. */
static bool
corpus_mine(const char *a, const char *b)
{
    uint32_t h = 2166136261u;
    for (const char *p = a; *p != '\0'; p++) {
        h = (h ^ (unsigned char)*p) * 16777619u;
    }
    h = (h ^ (unsigned char)'/') * 16777619u;
    for (const char *p = b; *p != '\0'; p++) {
        h = (h ^ (unsigned char)*p) * 16777619u;
    }
    return h % g_shard_n == g_shard_k;
}

/* A corpus floor for this shard: @p whole over N, rounded down. */
static size_t
shard_floor(size_t whole)
{
    return whole / g_shard_n;
}

/* Cross-check checked program file @p path (examples, apps-velo). */
static void
cross_file(const char *path)
{
    const char *base = strrchr(path, '/');
    if (!corpus_mine("file", base != NULL ? base + 1 : path)) {
        return;
    }
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    if (velo_lang_load_file(path, &loaded, &diag) != VELO_SUCCESS) {
        return;
    }
    velo_lang_typeinfo_t *types = NULL;
    if (velo_lang_typecheck_types(loaded.merged, &diag, &types) ==
        VELO_SUCCESS) {
        cross_program(path, loaded.merged, false);
    }
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

static int
name_cmp(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Every `<dir>/<name><ext>` path, sorted (a stable failure order). */
static size_t
list_dir(const char *dir, const char *ext, char ***out)
{
    DIR *d = opendir(dir);
    TEST_ASSERT_NOT_NULL_MESSAGE(d, dir);
    size_t n = 0;
    size_t cap = 0;
    char **names = NULL;
    size_t elen = strlen(ext);
    for (struct dirent *e = readdir(d); e != NULL; e = readdir(d)) {
        size_t len = strlen(e->d_name);
        if (len <= elen || strcmp(e->d_name + len - elen, ext) != 0) {
            continue;
        }
        if (n == cap) {
            cap = cap == 0 ? 64 : cap * 2;
            char **nn = (char **)realloc((void *)names, cap * sizeof *nn);
            TEST_ASSERT_NOT_NULL(nn);
            names = nn;
        }
        size_t plen = strlen(dir) + 1 + len + 1;
        names[n] = (char *)malloc(plen);
        TEST_ASSERT_NOT_NULL(names[n]);
        snprintf(names[n], plen, "%s/%s", dir, e->d_name);
        n++;
    }
    closedir(d);
    if (n > 0) {
        qsort((void *)names, n, sizeof *names, name_cmp);
    }
    *out = names;
    return n;
}

static void
free_list(char **names, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        free(names[i]);
    }
    free((void *)names);
}

/* The generator plan's half (gitea #568 S1): report what it compared
 * since @p b and refuse a half that went silently dead (every count at
 * least @p floor; a close landing read when @p closes). */
static void
gen_floors(const char *what, const gen_xcheck_stats_t *b, size_t floor,
           bool closes)
{
    const gen_xcheck_stats_t *a = gen_xcheck_stats();
    char msg[400];
    snprintf(msg, sizeof msg,
             "%s: gen plan: %zu generators, %zu resume points VM / %zu "
             "native; live: %zu plan locals vs %zu bytecode-live, %zu hidden "
             "slots, %zu persisted natively (%zu exact), %zu head re-reads; "
             "sites %zu VM / %zu native; %zu close landings",
             what, a->plans - b->plans, a->vm_points - b->vm_points,
             a->native_points - b->native_points,
             a->plan_locals - b->plan_locals,
             a->witness_locals - b->witness_locals,
             a->witness_hidden - b->witness_hidden,
             a->native_persisted - b->native_persisted,
             a->native_exact - b->native_exact,
             a->native_rereads - b->native_rereads, a->vm_sites - b->vm_sites,
             a->native_sites - b->native_sites,
             a->close_landings - b->close_landings);
    TEST_MESSAGE(msg);
    TEST_ASSERT_TRUE(a->plans - b->plans >= floor);
    TEST_ASSERT_TRUE(a->vm_points - b->vm_points >= floor);
    TEST_ASSERT_TRUE(a->native_points - b->native_points >= floor);
    TEST_ASSERT_TRUE(a->witness_locals - b->witness_locals >= floor);
    TEST_ASSERT_TRUE(a->vm_sites - b->vm_sites >= floor);
    TEST_ASSERT_TRUE(a->native_sites - b->native_sites >= floor);
    /* Native's per-point persisted sets (gitea #568 S2) must have been
     * compared. */
    TEST_ASSERT_TRUE(a->native_exact - b->native_exact >= floor);
    /* The native head re-read check must have something to check. */
    TEST_ASSERT_TRUE(a->native_rereads - b->native_rereads >= 1);
    /* The VM close landings' liveness edge (gitea #568 S4) must have been
     * read: the armed-defer rule's bytecode witness. */
    TEST_ASSERT_TRUE(!closes || a->close_landings - b->close_landings >= 1);
}

/* The recorded @extern plan's half (gitea #569 S2): report what it compared
 * since @p b and refuse a half that went silently dead. */
static void
extern_floors(const char *what, const extern_xcheck_stats_t *b, size_t floor,
              size_t fanouts)
{
    const extern_xcheck_stats_t *a = extern_xcheck_stats();
    char msg[300];
    snprintf(msg, sizeof msg,
             "%s: extern plan: %zu declarations, %zu VM descriptors / %zu "
             "native calls, %zu C arguments, %zu native fan-outs",
             what, a->decls - b->decls, a->vm_lowerings - b->vm_lowerings,
             a->native_lowerings - b->native_lowerings, a->slots - b->slots,
             a->native_fanouts - b->native_fanouts);
    TEST_MESSAGE(msg);
    TEST_ASSERT_TRUE(a->vm_lowerings - b->vm_lowerings >= floor);
    TEST_ASSERT_TRUE(a->native_lowerings - b->native_lowerings >= floor);
    TEST_ASSERT_TRUE(a->native_fanouts - b->native_fanouts >= fanouts);
}

/* Cross-check every case of the file @p path, cases of @p group. */
static void
cross_case_file(const char *group, const char *path)
{
    char *text = velo__read_whole_file(path);
    TEST_ASSERT_NOT_NULL_MESSAGE(text, path);
    /* Each `# @case <name>` line starts a case of the group. */
    for (char *p = strstr(text, VELO_CASE_MARKER); p != NULL;
         p = strstr(p + 1, VELO_CASE_MARKER)) {
        if (p != text && p[-1] != '\n') {
            continue;
        }
        char name[VELO_CASE_NAME_MAX];
        size_t k = 0;
        const char *q = p + VELO_CASE_MARKER_LEN;
        while (q[k] != '\0' && q[k] != '\n' && q[k] != ' ' &&
               k + 1 < sizeof name) {
            name[k] = q[k];
            k++;
        }
        name[k] = '\0';
        /* The block itself, from the line after its marker (the file is
         * already read; no second lookup by name). */
        const char *body = strchr(q, '\n');
        if (body == NULL || !corpus_mine(group, name)) {
            continue;
        }
        char *src = velo__case_copy_block(body + 1);
        if (src == NULL) {
            continue;
        }
        /* Our OWN temp-file tag: the other lang binaries load the same
         * cases concurrently under theirs (test_velo_load.h). */
        char tag[2 * VELO_CASE_NAME_MAX];
        snprintf(tag, sizeof tag, "exit_plan_x_%s_%s", group, name);
        checked_t c;
        bool ok = try_checked_src(src, tag, &c);
        free(src);
        if (ok) {
            cross_program(name, c.loaded.merged, false);
            free_checked(&c);
        }
    }
    free(text);
}

/* The group a top-level `lang_cases/<group>.velo` path names. */
static void
group_of(const char *path, char *out, size_t cap)
{
    const char *base = strrchr(path, '/');
    base = base != NULL ? base + 1 : path;
    size_t len = strlen(base) - strlen(".velo");
    snprintf(out, cap, "%.*s", (int)len, base);
}

static void
test_exit_plan_corpus_lang_cases(void)
{
    if (!recorder_live()) {
        TEST_IGNORE_MESSAGE("the S0 recorder is Debug-only");
    }
    size_t before = g_stats.programs;
    size_t nat_before = g_stats.native_cmp;
    const gen_xcheck_stats_t gen_before = *gen_xcheck_stats();
    const extern_xcheck_stats_t ext_before = *extern_xcheck_stats();
    char **files = NULL;
    size_t nfiles = list_dir(VELO_LANG_CASE_DIR "/codegen", ".velo", &files);
    for (size_t f = 0; f < nfiles; f++) {
        cross_case_file("codegen", files[f]);
    }
    free_list(files, nfiles);
    /* Every top-level group too (vm, eval, parity, cancel_plan, ...): a
     * group of cases meant to be rejected simply checks nothing. */
    nfiles = list_dir(VELO_LANG_CASE_DIR, ".velo", &files);
    for (size_t f = 0; f < nfiles; f++) {
        char group[VELO_CASE_NAME_MAX];
        group_of(files[f], group, sizeof group);
        cross_case_file(group, files[f]);
    }
    free_list(files, nfiles);
    char msg[200];
    snprintf(msg, sizeof msg,
             "lang cases: %zu programs, %zu exits VM, %zu native",
             g_stats.programs - before, g_stats.exits,
             g_stats.native_cmp - nat_before);
    TEST_MESSAGE(msg);
    TEST_ASSERT_TRUE(g_stats.programs - before > shard_floor(3000));
    /* The native half must not go silently dead (a recorder that dropped
     * every native note would compare nothing and pass). */
    TEST_ASSERT_TRUE(g_stats.native_cmp - nat_before > shard_floor(20000));
    gen_floors("lang cases", &gen_before, shard_floor(150), true);
    /* The fan-out tooth runs unsharded only: the corpus holds a handful and
     * a shard may hold none. */
    extern_floors("lang cases", &ext_before, shard_floor(100),
                  g_shard_n > 1 ? 0 : 1);
}

static void
test_exit_plan_corpus_examples_and_apps(void)
{
    if (!recorder_live()) {
        TEST_IGNORE_MESSAGE("the S0 recorder is Debug-only");
    }
    static const char *const dirs[] = {VELO_LANG_CASE_DIR "/../../examples",
                                       VELO_LANG_CASE_DIR "/../../apps-velo"};
    size_t before = g_stats.programs;
    size_t nat_before = g_stats.native_cmp;
    const gen_xcheck_stats_t gen_before = *gen_xcheck_stats();
    const extern_xcheck_stats_t ext_before = *extern_xcheck_stats();
    for (size_t d = 0; d < sizeof dirs / sizeof dirs[0]; d++) {
        char **files = NULL;
        size_t n = list_dir(dirs[d], ".velo", &files);
        for (size_t i = 0; i < n; i++) {
            cross_file(files[i]);
        }
        free_list(files, n);
    }
    char msg[200];
    snprintf(msg, sizeof msg,
             "examples + apps: %zu programs; totals %zu exits VM (%zu "
             "obligations), %zu native",
             g_stats.programs - before, g_stats.exits, g_stats.obs,
             g_stats.native_cmp);
    TEST_MESSAGE(msg);
    TEST_ASSERT_TRUE(g_stats.programs - before > shard_floor(100));
    TEST_ASSERT_TRUE(g_stats.native_cmp - nat_before > shard_floor(2000));
    /* A shard holds a handful of these programs' generators, maybe none:
     * sharded, the lang cases' gen floors prove the recorder alive. */
    if (g_shard_n == 1) {
        gen_floors("examples + apps", &gen_before, 4, false);
    }
    extern_floors("examples + apps", &ext_before, shard_floor(10), 0);
}
#endif

int
main(void)
{
    if (!shard_from_env()) {
        return 2;
    }
    UNITY_BEGIN();
    /* The shape table runs in shard 1 alone: the shards run concurrently and
     * its cases load under fixed temp-file tags. */
    if (g_shard_k == 0) {
        RUN_TEST(test_exit_plan_return_two_scopes);
        RUN_TEST(test_exit_plan_fail_runs_errdefers);
        RUN_TEST(test_exit_plan_propagate_leaves_every_scope);
        RUN_TEST(test_exit_plan_labelled_break);
        RUN_TEST(test_exit_plan_loop_table_and_targets);
        RUN_TEST(test_exit_plan_lazy_return_frees_instances);
        RUN_TEST(test_exit_plan_lazy_break);
        RUN_TEST(test_exit_plan_eager_varargs);
        RUN_TEST(test_exit_plan_fall_through);
        RUN_TEST(test_exit_plan_defer_body_edge);
        RUN_TEST(test_exit_plan_match_arm_fail);
        RUN_TEST(test_exit_plan_generator_exits);
        RUN_TEST(test_exit_plan_method);
        RUN_TEST(test_exit_plan_probe_fault_in_defer);
        RUN_TEST(test_exit_plan_probe_cancel_errdefer);
        RUN_TEST(test_exit_plan_probe_nested_generators);
        RUN_TEST(test_exit_plan_probe_continue_through_defer);
        RUN_TEST(test_exit_plan_probe_return_value_order);
        RUN_TEST(test_exit_plan_method_generator_pull);
        RUN_TEST(test_exit_plan_gen_match_arm_return);
        RUN_TEST(test_exit_plan_propagate_frees_lazy_instances);
        RUN_TEST(test_exit_plan_frame_edges_rewind_nothing);
        RUN_TEST(test_exit_plan_ids_and_args);
    }
#if !defined(_WIN32)
    RUN_TEST(test_exit_plan_corpus_lang_cases);
    RUN_TEST(test_exit_plan_corpus_examples_and_apps);
#endif
    rec_clear();
    free(g_rec.runs);
    gen_xcheck_fini();
    extern_xcheck_fini();
    return UNITY_END();
}
