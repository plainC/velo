/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The shared cancel plan's shape table (gitea #154 S1,
 * docs/defer-on-cancel-design.md §4-§6): one row per shape the design names,
 * each a case in tests/lang_cases/cancel_plan.velo whose printed plan is
 * asserted EXACTLY — every park point, its explicit triple and its ordered
 * obligation chain.
 *
 * And the CROSS-CHECK that keeps the plan honest about what each backend
 * actually suspends at: for every case, every task's park census is compared
 * against the VM's park opcodes in its compiled chunk and — for a program
 * the C backend lowers — against the resume states the native emitter
 * allocates in its run function. A plan that listed a park neither backend
 * takes, or missed one, would hand S2 a head for a state nobody stores, or no
 * head for a state somebody does. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/ast.h"
#include "velo/lang/bytecode.h"
#include "velo/lang/cancel_plan.h"
#include "velo/lang/codegen.h"
#include "velo/lang/extern_ffi.h"
#include "velo/lang/loader.h"
#include "velo/lang/meta.h"
#include "velo/lang/native.h"
#include "velo/lang/type.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/vm.h"

#include "test_velo_load.h"
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

typedef struct {
    velo_lang_loaded_t loaded;
    velo_lang_typeinfo_t *types;
} checked_t;

static void
load_checked(const char *name, checked_t *c)
{
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("cancel_plan", name, &c->loaded, &diag),
        name);
    c->types = NULL;
    if (velo_lang_typecheck_types(c->loaded.merged, &diag, &c->types) !=
        VELO_SUCCESS) {
        velo_lang_typeinfo_free(c->types);
        velo_lang_loaded_free(&c->loaded);
        char msg[600];
        snprintf(msg, sizeof msg, "%s: %s", name, diag.msg);
        TEST_FAIL_MESSAGE(msg);
    }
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

/* The main-module declaration @p name (a task), or @p owner's method. */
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

/* Read @p f (rewound) into a fresh NUL-terminated heap buffer. */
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

/* ------------------------------------------------- the shape table --- */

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
    velo_lang_cancel_plan_t *plan = NULL;
    velo_error_code_t rc =
        decl == NULL
            ? VELO_ERROR_INVALID_ARGUMENT
            : velo_lang_cancel_plan_create(c.loaded.merged, decl, &plan);
    char *got = NULL;
    if (rc == VELO_SUCCESS) {
        FILE *out = tmpfile();
        if (out != NULL) {
            velo_lang_cancel_plan_print(plan, own, out);
            got = slurp(out);
            fclose(out);
        }
    }
    velo_lang_cancel_plan_destroy(plan);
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

static void
test_cancel_plan_defer_before_park(void)
{
    row("cp_defer_before_park", NULL, "main",
        "cancel-plan: main@3: 1 park\n"
        "park: main@7:5 sleep [1/0/-]: defer@5\n");
}

static void
test_cancel_plan_defer_after_park_not_listed(void)
{
    /* The first sleep precedes the defer: nothing is armed there. */
    row("cp_defer_after_park", NULL, "main",
        "cancel-plan: main@3: 2 parks\n"
        "park: main@5:5 sleep [0/0/-]: end\n"
        "park: main@8:5 sleep [1/0/-]: defer@6\n");
}

static void
test_cancel_plan_nested_blocks_lifo(void)
{
    /* Branch, loop body, task: innermost block first, LIFO. */
    row("cp_nested_blocks", NULL, "main",
        "cancel-plan: main@3: 1 park\n"
        "park: main@14:13 sleep [3/0/-]: defer@12, defer@9, defer@5\n");
}

static void
test_cancel_plan_errdefer_on_chain(void)
{
    /* DEC-DC-3 (b): the errdefer is an obligation, in arming order. */
    row("cp_errdefer", NULL, "work",
        "cancel-plan: work@7: 1 park\n"
        "park: work@15:5 sleep [3/0/-]: defer@13, errdefer@11, defer@9\n");
}

static void
test_cancel_plan_domain_inside_outside(void)
{
    /* §5 rule 2: the block's defer, THEN its join, then the task's defer.
     * The fall-through drain-join heads at the join (the block's defer has
     * run); the sleep after the block sees the task's defer alone. */
    row("cp_domain", NULL, "main",
        "cancel-plan: main@9: 3 parks\n"
        "park: main@17:18 await [2/1/-]: defer@14, join d@13, defer@11\n"
        "park: main@13:5 scope-join [1/1/0]: join d@13, defer@11\n"
        "park: main@19:5 sleep [1/0/-]: defer@11\n");
}

static void
test_cancel_plan_nested_domains(void)
{
    row("cp_nested_domains", NULL, "main",
        "cancel-plan: main@9: 4 parks\n"
        "park: main@20:22 await [3/2/-]: defer@17, join inner@16, defer@14, "
        "join outer@13, defer@11\n"
        "park: main@16:9 scope-join [2/2/1]: join inner@16, defer@14, join "
        "outer@13, defer@11\n"
        "park: main@23:18 await [2/1/-]: defer@14, join outer@13, defer@11\n"
        "park: main@13:5 scope-join [1/1/0]: join outer@13, defer@11\n");
}

static void
test_cancel_plan_escape_join_no_double_run(void)
{
    /* §4.3 / the review's B1: the `return` joins BOTH scopes it leaves, one
     * park each, keyed (node, joining scope). Each heads at ITS scope's join
     * — the block defers already ran on the way out, so neither join's chain
     * names them again. */
    row("cp_escape_join", NULL, "main",
        "cancel-plan: main@10: 4 parks\n"
        "park: main@21:13 escape-join [2/2/1]: join inner@17, defer@15, join "
        "outer@14, defer@12\n"
        "park: main@21:13 escape-join [1/1/0]: join outer@14, defer@12\n"
        "park: main@17:9 scope-join [2/2/1]: join inner@17, defer@15, join "
        "outer@14, defer@12\n"
        "park: main@14:5 scope-join [1/1/0]: join outer@14, defer@12\n");
}

static void
test_cancel_plan_break_leaves_inner_scope_only(void)
{
    row("cp_break_join", NULL, "main",
        "cancel-plan: main@8: 3 parks\n"
        "park: main@18:21 escape-join [0/2/1]: join e@13, join d@10\n"
        "park: main@13:13 scope-join [0/2/1]: join e@13, join d@10\n"
        "park: main@10:5 scope-join [0/1/0]: join d@10\n");
}

static void
test_cancel_plan_loop_defer_per_iteration(void)
{
    /* The pass's defer is on the chain only inside the body; the coop yield
     * comes after the pass's defers ran, and the sleep after the loop is past
     * every pass. */
    row("cp_loop_defer", NULL, "main",
        "cancel-plan: main@4: 3 parks\n"
        "park: main@11:9 sleep [2/0/-]: defer@9, defer@6\n"
        "park: main@8:28 coop-yield [1/0/-]: defer@6\n"
        "park: main@12:5 sleep [1/0/-]: defer@6\n");
}

static void
test_cancel_plan_branch(void)
{
    row("cp_branch", NULL, "main",
        "cancel-plan: main@3: 2 parks\n"
        "park: main@9:9 sleep [1/0/-]: defer@7\n"
        "park: main@11:9 sleep [0/0/-]: end\n");
}

static void
test_cancel_plan_sync_call_joins_callee_first(void)
{
    /* §4.1's third kind: mid parks at its call to inner, and the callee's
     * cancel-join precedes mid's own defer. */
    row("cp_sync_call", NULL, "mid",
        "cancel-plan: mid@11: 1 park\n"
        "park: mid@15:14 call 'inner' [1/0/-]: call-join 'inner'@15, "
        "defer@13\n");
}

static void
test_cancel_plan_method(void)
{
    row("cp_method", "Counter", "tick",
        "cancel-plan: Counter.tick@6: 1 park\n"
        "park: Counter.tick@10:9 sleep [1/0/-]: defer@8\n");
    row("cp_method", NULL, "main",
        "cancel-plan: main@13: 1 park\n"
        "park: main@16:15 call 'tick' [0/0/-]: call-join 'tick'@16\n");
}

static void
test_cancel_plan_generator_never_parks(void)
{
    /* DEC-DC-8: a generator body has no park points and no chain, and a
     * lazy `for` pulling it is no park in its consumer. */
    row("cp_generator", NULL, "count",
        "cancel-plan: count@3: generator, never parks\n");
    row("cp_generator", NULL, "main", "cancel-plan: main@12: 0 parks\n");
}

static void
test_cancel_plan_no_defers(void)
{
    row("cp_no_defers", NULL, "main",
        "cancel-plan: main@8: 2 parks\n"
        "park: main@10:5 sleep [0/0/-]: end\n"
        "park: main@12:5 sleep [0/0/-]: end\n");
    row("cp_no_defers", NULL, "idle", "cancel-plan: idle@4: 0 parks\n");
}

static void
test_cancel_plan_file_io_needs_the_latch(void)
{
    /* With no pipe() latch File I/O waits in place on both backends: only
     * the sleep is a park, and `note` and `main` have none. */
    row("cp_file_io_nolatch", NULL, "scribe",
        "cancel-plan: scribe@8: 1 park\n"
        "park: scribe@17:5 sleep [1/0/-]: defer@10\n");
    row("cp_file_io_nolatch", NULL, "main",
        "cancel-plan: main@20: 1 park\n"
        "park: main@22:9 call 'scribe' [0/0/-]: call-join 'scribe'@22\n");
    row("cp_file_io_nolatch", NULL, "note", "cancel-plan: note@4: 0 parks\n");
}

static void
test_cancel_plan_file_io_under_the_latch(void)
{
    /* Under the pipe latch File I/O parks on both backends. In the defer body
     * the head is the defers armed before it (the `with open` close, then the
     * task's); a call whose callee only writes is a VM resume point with no
     * call-join. */
    row("cp_file_io", NULL, "scribe",
        "cancel-plan: scribe@8: 5 parks\n"
        "park: scribe@11:9 parking-call 'print' [0/0/-] in-defer@10: end\n"
        "park: scribe@14:13 parking-call 'write' [2/0/-] in-defer@13: "
        "defer@12, defer@10\n"
        "park: scribe@15:9 parking-call 'write' [3/0/-]: defer@13, defer@12, "
        "defer@10\n"
        "park: scribe@16:18 call 'note' [3/0/-]: call-join 'note'@16, "
        "defer@13, defer@12, defer@10\n"
        "park: scribe@17:5 sleep [1/0/-]: defer@10\n");
    row("cp_file_io", NULL, "main",
        "cancel-plan: main@20: 1 park\n"
        "park: main@23:9 call 'scribe' [0/0/-]: call-join 'scribe'@23\n");
}

static void
test_cancel_plan_chan_for_at_loop_head(void)
{
    row("cp_chan_for", NULL, "drain",
        "cancel-plan: drain@10: 1 park\n"
        "park: drain@15:5 chan-for [1/0/-]: defer@12\n");
    /* An UNBOUNDED program's send never parks. */
    row("cp_chan_for", NULL, "producer", "cancel-plan: producer@4: 0 parks\n");
}

static void
test_cancel_plan_select_send_tryprop(void)
{
    row("cp_select", NULL, "producer",
        "cancel-plan: producer@8: 2 parks\n"
        "park: producer@10:5 parking-call 'send' [0/0/-]: end\n"
        "park: producer@11:5 parking-call 'send' [0/0/-]: end\n");
    row("cp_select", NULL, "race",
        "cancel-plan: race@20: 5 parks\n"
        "park: race@28:9 select [1/1/-]: defer@23, join d@22\n"
        "park: race@30:25 escape-join [0/1/0]: join d@22\n"
        "park: race@32:25 escape-join [0/1/0]: join d@22\n"
        "park: race@33:9 escape-join [0/1/0]: join d@22\n"
        "park: race@22:5 scope-join [0/1/0]: join d@22\n");
}

static void
test_cancel_plan_socket_write_parks(void)
{
    /* Both writes park, the untimed one (line 10) under its 30 s default
     * (gitea #1972): no write blocks a scheduler thread. */
    row("cp_socket", NULL, "serve",
        "cancel-plan: serve@4: 4 parks\n"
        "park: serve@9:17 parking-call 'accept' [1/0/-]: defer@7\n"
        "park: serve@10:10 parking-call 'sock_write' [1/0/-]: defer@7\n"
        "park: serve@11:10 parking-call 'sock_write' [1/0/-]: defer@7\n"
        "park: serve@12:9 parking-call 'sock_read' [1/0/-]: defer@7\n");
}

static void
test_cancel_plan_tls_begin_ops_no_park(void)
{
    /* connect_tls / accept_tls never wait (velo_nat_park_is_tls_wait): only
     * the handshake and the read are parks. Checker-only: no backend run. */
    row("cp_tls", NULL, "dial",
        "cancel-plan: dial@9: 2 parks\n"
        "park: dial@17:18 parking-call 'handshake_tls' [0/0/-]: end\n"
        "park: dial@18:19 parking-call 'read_tls' [0/0/-]: end\n");
    row("cp_tls", NULL, "answer", "cancel-plan: answer@21: 0 parks\n");
}

static void
test_cancel_plan_tls_begin_wrapper_native_call_park(void)
{
    /* gitea #451: a sync call into a WRAPPER whose only park position is a
     * connect_tls / accept_tls is a NATIVE-only CALL park (natively the
     * wrapper is a state-machine task the caller spawns and awaits; on the
     * VM its frames never suspend) — through a nested wrapper and a method
     * too. The emitter's cancel chain needs the row: without it
     * emit_cancel_chain met an un-noted resume state. */
    row("cp_tls_wrapper", NULL, "dial",
        "cancel-plan: dial@32: 4 parks\n"
        "park: dial@36:17 parking-call 'connect' [1/0/-]: defer@34\n"
        "park: dial@38:14 call 'outer' [1/0/-] native-only: call-join "
        "'outer'@38, defer@34\n"
        "park: dial@40:15 call 'answer' [1/0/-] native-only: call-join "
        "'answer'@40, defer@34\n"
        "park: dial@41:5 sleep [1/0/-]: defer@34\n");
    row("cp_tls_wrapper", NULL, "outer",
        "cancel-plan: outer@19: 1 park\n"
        "park: outer@21:14 call 'begin' [0/0/-] native-only: call-join "
        "'begin'@21\n");
    row("cp_tls_wrapper", NULL, "begin", "cancel-plan: begin@10: 0 parks\n");
    row("cp_tls_wrapper", "Acceptor", "answer",
        "cancel-plan: Acceptor.answer@27: 0 parks\n");
}

static void
test_cancel_plan_coop_chan_for_two_parks(void)
{
    /* The loop-head channel park on the FOR node, the coop yield on its
     * body block: two parks, two keys. */
    row("cp_coop_chan_for", NULL, "main",
        "cancel-plan: main@10: 3 parks\n"
        "park: main@15:14 chan-for [0/1/-]: join d@13\n"
        "park: main@15:26 coop-yield [0/1/-]: join d@13\n"
        "park: main@13:5 scope-join [0/1/0]: join d@13\n");
}

static void
test_cancel_plan_multi_variant_tryprop(void)
{
    /* ONE escape-join park for the `!` (the VM emits it per variant). */
    row("cp_multi_err", NULL, "work",
        "cancel-plan: work@21: 4 parks\n"
        "park: work@24:13 call 'kid' [0/1/-]: call-join 'kid'@24, join d@23\n"
        "park: work@24:20 escape-join [0/1/0]: join d@23\n"
        "park: work@25:9 escape-join [0/1/0]: join d@23\n"
        "park: work@23:5 scope-join [0/1/0]: join d@23\n");
}

/* ------------------------------------------ the data, not the text --- */

static void
test_cancel_plan_structure(void)
{
    /* The chain is DATA a backend walks: heads, prev links, the call-join
     * split, and the (node, joining_scope) lookup. */
    checked_t c;
    load_checked("cp_escape_join", &c);
    const velo_ast_node_t *own = NULL;
    const velo_ast_node_t *decl =
        find_decl(c.loaded.merged, NULL, "main", &own);
    TEST_ASSERT_NOT_NULL(decl);
    velo_lang_cancel_plan_t *plan = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_cancel_plan_create(
                                            c.loaded.merged, decl, &plan));
    /* obligations in arming order: task defer, outer join, outer defer,
     * inner join, inner defer — each prev strictly lower. */
    TEST_ASSERT_EQUAL_size_t(5, plan->n_obs);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CANCEL_OB_DEFER, plan->obs[0].kind);
    TEST_ASSERT_EQUAL_INT(-1, plan->obs[0].prev);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CANCEL_OB_SCOPE_JOIN, plan->obs[1].kind);
    TEST_ASSERT_EQUAL_INT(0, plan->obs[1].prev);
    TEST_ASSERT_EQUAL_UINT32(0, plan->obs[1].scope);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CANCEL_OB_SCOPE_JOIN, plan->obs[3].kind);
    TEST_ASSERT_EQUAL_INT(2, plan->obs[3].prev);
    TEST_ASSERT_EQUAL_UINT32(1, plan->obs[3].scope);
    for (size_t i = 0; i < plan->n_obs; i++) {
        TEST_ASSERT_TRUE(plan->obs[i].prev < (int32_t)i);
    }
    /* The return's two joins are two parks on ONE node. */
    const velo_lang_cancel_park_t *j1 = &plan->parks[0];
    TEST_ASSERT_EQUAL_PTR(j1, velo_lang_cancel_plan_find(plan, j1->node, 1));
    TEST_ASSERT_EQUAL_PTR(&plan->parks[1],
                          velo_lang_cancel_plan_find(plan, j1->node, 0));
    TEST_ASSERT_NULL(velo_lang_cancel_plan_find(plan, j1->node, -1));
    TEST_ASSERT_EQUAL_INT(3, j1->head);
    TEST_ASSERT_EQUAL_INT(-1, j1->call_join);
    velo_lang_cancel_plan_destroy(plan);
    free_checked(&c);

    /* A sync call: the native head is the call-join, the VM head the
     * lexical one under it. */
    load_checked("cp_sync_call", &c);
    decl = find_decl(c.loaded.merged, NULL, "mid", &own);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_cancel_plan_create(
                                            c.loaded.merged, decl, &plan));
    TEST_ASSERT_EQUAL_size_t(1, plan->n_parks);
    const velo_lang_cancel_park_t *pk = &plan->parks[0];
    TEST_ASSERT_TRUE(pk->call_join >= 0);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CANCEL_OB_CALL_JOIN,
                          plan->obs[pk->call_join].kind);
    TEST_ASSERT_EQUAL_INT(pk->head, plan->obs[pk->call_join].prev);
    TEST_ASSERT_EQUAL_INT(VELO_LANG_CANCEL_OB_DEFER, plan->obs[pk->head].kind);
    TEST_ASSERT_EQUAL_UINT(VELO_LANG_CANCEL_ON_NATIVE | VELO_LANG_CANCEL_ON_VM,
                           pk->backends);
    velo_lang_cancel_plan_destroy(plan);
    free_checked(&c);
}

static void
test_cancel_plan_arguments(void)
{
    velo_lang_cancel_plan_t *plan = (velo_lang_cancel_plan_t *)1;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_cancel_plan_create(NULL, NULL, &plan));
    TEST_ASSERT_NULL(plan);
    TEST_ASSERT_NULL(velo_lang_cancel_plan_find(NULL, NULL, -1));
    velo_lang_cancel_plan_destroy(NULL);
    TEST_ASSERT_EQUAL_STRING(
        "scope-join",
        velo_lang_cancel_park_kind_id(VELO_LANG_CANCEL_PARK_SCOPE_JOIN));
    TEST_ASSERT_EQUAL_STRING("call-join", velo_lang_cancel_ob_kind_id(
                                              VELO_LANG_CANCEL_OB_CALL_JOIN));
    TEST_ASSERT_EQUAL_STRING(
        "?", velo_lang_cancel_park_kind_id(VELO_LANG_CANCEL_PARK_KIND_COUNT));
}

/* ------------------------------------------ the backend cross-check --- */

/* The park classes both sides can be counted in. CALLs are not compared on
 * the VM (its CALL opcode is every call, parking or not) — the native census
 * pins the call classification, the VM census everything else. PRINT and
 * FOR_ITER are not compared either: whether one parks depends on a RUNTIME
 * operand (a File target / a File iterable). */
enum {
    CLS_SLEEP,
    CLS_AWAIT,
    CLS_SELECT,
    CLS_JOIN,
    CLS_COOP,
    CLS_CHAN_FOR,
    CLS_PARKING_CALL,
    CLS_FILE,
    CLS_COUNT
};

static const char *const g_cls_names[CLS_COUNT] = {
    "sleep", "await",    "select",       "join",
    "coop",  "chan-for", "parking-call", "file"};

/* The class of a plan park on the VM, or -1 for one not compared. */
static int
plan_vm_class(const velo_lang_cancel_park_t *pk)
{
    switch (pk->kind) {
    case VELO_LANG_CANCEL_PARK_SLEEP:
        return CLS_SLEEP;
    case VELO_LANG_CANCEL_PARK_AWAIT:
        return CLS_AWAIT;
    case VELO_LANG_CANCEL_PARK_SELECT:
        return CLS_SELECT;
    case VELO_LANG_CANCEL_PARK_SCOPE_JOIN:
    case VELO_LANG_CANCEL_PARK_ESCAPE_JOIN:
        return CLS_JOIN;
    case VELO_LANG_CANCEL_PARK_COOP_YIELD:
        return CLS_COOP;
    case VELO_LANG_CANCEL_PARK_CHAN_FOR:
        return CLS_CHAN_FOR;
    case VELO_LANG_CANCEL_PARK_PARKING_CALL:
        /* Under the pipe latch a File read / write is a park on both
         * backends, IO_READ / IO_WRITE on the VM; a print is the PRINT op. */
        if (text_is(pk->node->a, "read") || text_is(pk->node->a, "readline") ||
            text_is(pk->node->a, "lines") || text_is(pk->node->a, "write")) {
            return CLS_FILE;
        }
        return text_is(pk->node->a, "print") ? -1 : CLS_PARKING_CALL;
    default:
        return -1; /* incl. FILE_IO: a FOR / COMPREHENSION over a File */
    }
}

/* How many VM emission sites one plan park has. One, except a `!` escape
 * join: compiler.c's TRYPROP arm emits the propagate edge — and with it the
 * scope's DOMAIN_JOIN — once per ERROR VARIANT, every copy under the one
 * key (cancel_plan.h). (An inlined defer body's file I/O is the other
 * multi-site shape; cross_check_vm treats it as a lower bound.) */
static int
vm_sites(const velo_lang_cancel_park_t *pk)
{
    if (pk->kind != VELO_LANG_CANCEL_PARK_ESCAPE_JOIN ||
        pk->node->kind != VELO_AST_TRYPROP || pk->node->a == NULL ||
        pk->node->a->rtype == NULL || pk->node->a->rtype->sdecl == NULL) {
        return 1;
    }
    const velo_ast_node_t *err = pk->node->a->rtype->sdecl;
    return err->kind == VELO_AST_SUM_DECL ? (int)err->items.count : 1;
}

/* The class of VM instruction @p in, or -1. */
static int
op_vm_class(const velo_lang_program_t *prog, const velo_instr_t *in,
            bool bounded)
{
    switch (in->op) {
    case VELO_OP_SLEEP:
        return CLS_SLEEP;
    case VELO_OP_AWAIT:
        return CLS_AWAIT;
    case VELO_OP_SELECT_WAIT:
        return CLS_SELECT;
    case VELO_OP_DOMAIN_JOIN:
        return CLS_JOIN;
    case VELO_OP_COOP_TICK:
        return CLS_COOP;
    case VELO_OP_CHAN_FOR_NEXT:
        return CLS_CHAN_FOR;
    case VELO_OP_CHAN_SEND:
        /* An unbounded channel never fills. */
        return bounded ? CLS_PARKING_CALL : -1;
    case VELO_OP_CHAN_RECV:
    case VELO_OP_CHAN_RECV_CALL:
    case VELO_OP_CHAN_RECV_TIMED:
    case VELO_OP_CHAN_ASK:
    case VELO_OP_CHAN_ASK_TIMED:
    case VELO_OP_SOCK_ACCEPT:
    case VELO_OP_SOCK_CONNECT:
    case VELO_OP_SOCK_RECV:
    case VELO_OP_SOCK_READ:
    case VELO_OP_SOCK_WRITE:
        return CLS_PARKING_CALL;
    case VELO_OP_TLS_STEP:
        return velo_nat_park_is_tls_wait(
                   (velo_nat_park_t)VELO_TLS_STEP_KIND(in->arg))
                   ? CLS_PARKING_CALL
                   : -1;
    case VELO_OP_EXTERN_CALL: {
        int ext = VELO_EXTERN_INDEX(in->arg);
        return ext >= 0 && (size_t)ext < prog->nexterns &&
                       prog->externs[ext].runtime == VELO_LANG_EXTERN_RT_COMPLEX
                   ? CLS_PARKING_CALL
                   : -1;
    }
    case VELO_OP_IO_READ:
    case VELO_OP_IO_WRITE:
        /* A park only under the pipe latch; otherwise it waits in place. */
        return prog->has_pipe ? CLS_FILE : -1;
    default:
        return -1;
    }
}

/* Does the program mint a bounded channel anywhere (the latch)? */
static bool
mints_bounded(const velo_ast_node_t *n)
{
    if (n == NULL) {
        return false;
    }
    if (n->kind == VELO_AST_CALL && n->resolved_decl == NULL && n->a != NULL &&
        text_is(n->a, "Chan") && n->items.count == 1) {
        return true;
    }
    if (mints_bounded(n->a) || mints_bounded(n->b) || mints_bounded(n->c)) {
        return true;
    }
    for (size_t i = 0; i < n->items.count; i++) {
        if (mints_bounded(n->items.items[i])) {
            return true;
        }
    }
    return false;
}

/* One body's plan census, taken BEFORE either backend runs: the C
 * backend re-runs the checker and FREES the typeinfo it re-stamped every
 * `rtype` with (codegen_emit), so a plan built after velo_lang_codegen_c
 * would read freed types. A backend reader builds the plan inside its own
 * checked window for the same reason. */
#define CP_MAX_BODIES 32

typedef struct {
    const velo_ast_node_t *decl;
    char fn[160];      /* the native run function's stem */
    int native;        /* parks with the NATIVE bit */
    int vm[CLS_COUNT]; /* parks per comparable VM class */
    bool in_defer_io;  /* file I/O in a defer body (inlined per edge) */
} census_t;

static size_t
take_census(const char *name, const velo_ast_node_t *prog, census_t *out)
{
    size_t n = 0;
    for (size_t i = 0; i < prog->items.count; i++) {
        const velo_ast_node_t *d = prog->items.items[i];
        const velo_ast_node_t *decls[16];
        const velo_ast_node_t *owners[16];
        size_t nd = 0;
        if (d->mod_id != 0) {
            continue;
        }
        if (d->kind == VELO_AST_TASK_DECL && d->b != NULL) {
            decls[nd] = d;
            owners[nd++] = NULL;
        } else if (d->kind == VELO_AST_STRUCT_DECL && d->b != NULL) {
            for (size_t j = 0; j < d->b->items.count && nd < 16; j++) {
                if (d->b->items.items[j]->b != NULL) {
                    decls[nd] = d->b->items.items[j];
                    owners[nd++] = d;
                }
            }
        }
        for (size_t k = 0; k < nd; k++) {
            const velo_ast_node_t *decl = decls[k];
            if (decl->is_generator) {
                continue;
            }
            TEST_ASSERT_TRUE_MESSAGE(n < CP_MAX_BODIES, name);
            census_t *c = &out[n++];
            memset(c, 0, sizeof *c);
            c->decl = decl;
            if (owners[k] != NULL) {
                snprintf(c->fn, sizeof c->fn, "%.*s___S___%.*s",
                         (int)owners[k]->text_len, owners[k]->text,
                         (int)decl->text_len, decl->text);
            } else {
                snprintf(c->fn, sizeof c->fn, "%.*s", (int)decl->text_len,
                         decl->text);
            }
            velo_lang_cancel_plan_t *plan = NULL;
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, velo_lang_cancel_plan_create(prog, decl, &plan),
                name);
            for (size_t p = 0; p < plan->n_parks; p++) {
                const velo_lang_cancel_park_t *pk = &plan->parks[p];
                /* The VM's park set is a superset of the native one, but
                 * for ONE kind (gitea #451): a CALL into a callee whose only
                 * park position is an `accept_tls` / `connect_tls` parks
                 * natively (an implicit spawn + await of a state-machine
                 * callee) and never on the VM (frames that never suspend). */
                bool vm_ok = (pk->backends & VELO_LANG_CANCEL_ON_VM) != 0 ||
                             (pk->kind == VELO_LANG_CANCEL_PARK_CALL &&
                              pk->backends == VELO_LANG_CANCEL_ON_NATIVE);
                if ((pk->backends & VELO_LANG_CANCEL_ON_NATIVE) != 0) {
                    c->native++;
                }
                int cls = plan_vm_class(pk);
                if (!vm_ok) {
                    velo_lang_cancel_plan_destroy(plan);
                    TEST_FAIL_MESSAGE(name);
                }
                /* (node, joining_scope) is the lookup key: unique. */
                for (size_t q = 0; q < p; q++) {
                    if (plan->parks[q].node == pk->node &&
                        plan->parks[q].joining_scope == pk->joining_scope) {
                        velo_lang_cancel_plan_destroy(plan);
                        TEST_FAIL_MESSAGE(name);
                    }
                }
                if (pk->in_lambda == NULL && cls >= 0) {
                    c->vm[cls] += vm_sites(pk);
                    c->in_defer_io = c->in_defer_io || pk->in_defer != NULL;
                }
            }
            velo_lang_cancel_plan_destroy(plan);
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(n > 0, name);
    return n;
}

static void
cross_check_vm(const char *name, const velo_ast_node_t *prog_ast,
               const census_t *cen, size_t ncen)
{
    velo_lang_program_t prog = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(prog_ast, &prog, &diag), name);
    bool bounded = mints_bounded(prog_ast);
    size_t compared = 0;
    for (size_t f = 0; f < prog.count; f++) {
        const census_t *c = NULL;
        for (size_t i = 0; i < ncen && c == NULL; i++) {
            if (cen[i].decl == prog.functions[f].decl) {
                c = &cen[i];
            }
        }
        if (c == NULL) {
            continue;
        }
        int got[CLS_COUNT] = {0};
        const velo_chunk_t *ch = &prog.functions[f].chunk;
        for (size_t i = 0; i < ch->count; i++) {
            int k = op_vm_class(&prog, &ch->code[i], bounded);
            if (k >= 0) {
                got[k]++;
            }
        }
        for (int k = 0; k < CLS_COUNT; k++) {
            /* A defer body is INLINED at every exit edge, so the file I/O
             * a defer body holds appears once per copy in the chunk. */
            bool ok = k == CLS_FILE && c->in_defer_io ? got[k] >= c->vm[k]
                                                      : got[k] == c->vm[k];
            if (!ok) {
                char msg[240];
                snprintf(msg, sizeof msg, "%s: %s: VM %s plan %d vm %d", name,
                         c->fn, g_cls_names[k], c->vm[k], got[k]);
                velo_lang_program_free(&prog);
                TEST_FAIL_MESSAGE(msg);
            }
        }
        compared++;
    }
    velo_lang_program_free(&prog);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(ncen, compared, name);
}

/* The resume states native run function @p fn_name allocates for its BODY:
 * distinct `user_state = N;` writes before `velo__terminate:`, minus the
 * implicit owner's end drain (the first write after its `_implicit_end:;`
 * label) — the two reserved states cancel_plan.h's doc names. -1 when the C
 * has no such run function (a task lowered SYNC). */
static int
native_states(const char *c, const char *fn_name)
{
    char sig[256];
    snprintf(sig, sizeof sig,
             "\nvelo_user_%s___I___run(velo_task_header_t *velo__self)\n{",
             fn_name);
    const char *start = strstr(c, sig);
    if (start == NULL) {
        return -1;
    }
    start += strlen(sig);
    const char *end = strstr(start, "\nvelo__terminate:");
    const char *next = strstr(start, "\nstatic velo_task_status_t\n");
    if (end == NULL || (next != NULL && next < end)) {
        end = next != NULL ? next : start + strlen(start);
    }
    const char *implicit = strstr(start, "_implicit_end:;");
    if (implicit != NULL && implicit >= end) {
        implicit = NULL;
    }
    int seen[256] = {0};
    int skip = -1;
    int count = 0;
    for (const char *p = start; p < end;) {
        const char *hit = strstr(p, "user_state = ");
        if (hit == NULL || hit >= end) {
            break;
        }
        int n = atoi(hit + strlen("user_state = "));
        if (implicit != NULL && hit > implicit && skip < 0) {
            skip = n;
        } else if (n >= 0 && n < 256 && !seen[n]) {
            seen[n] = 1;
            count++;
        }
        p = hit + 1;
    }
    if (skip >= 0 && skip < 256 && seen[skip]) {
        count--;
    }
    return count;
}

static void
cross_check_native(const char *name, const velo_ast_node_t *prog_ast,
                   const census_t *cen, size_t ncen)
{
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(prog_ast, out, &diag);
    char *c = rc == VELO_SUCCESS ? slurp(out) : NULL;
    fclose(out);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_NOT_NULL(c);
    for (size_t i = 0; i < ncen; i++) {
        int got = native_states(c, cen[i].fn);
        if (got < 0) {
            got = 0; /* lowered SYNC: no resume state at all */
        }
        if (cen[i].native != got) {
            char msg[240];
            snprintf(msg, sizeof msg, "%s: %s: native plan %d states %d", name,
                     cen[i].fn, cen[i].native, got);
            free(c);
            TEST_FAIL_MESSAGE(msg);
        }
    }
    free(c);
}

/* Cross-check case @p name against the VM and, when @p native, against the
 * C backend (which must then lower it — never a silent skip). */
static void
cross(const char *name, bool native)
{
    checked_t c;
    load_checked(name, &c);
    census_t cen[CP_MAX_BODIES];
    size_t ncen = take_census(name, c.loaded.merged, cen);
    cross_check_vm(name, c.loaded.merged, cen, ncen);
    if (native) {
        cross_check_native(name, c.loaded.merged, cen, ncen);
    }
    free_checked(&c);
}

/* gitea #154 S2 — THE VM's KEYING IS TOTAL: in every chunk the compiler
 * gave a cancel-head table, every park opcode of the BODY (before the
 * landings it compiled after HALT) has a row at the pc its frame saves — the
 * op's own index, or the next one for SLEEP / COOP_TICK / SELECT_WAIT — and
 * the rows ascend, are unique, and land past the body (or say END). A park
 * kind emitted without emit_park leaves a hole here before any cancel ever
 * lands on it; the driver's assert is only the runtime backstop. Returns how
 * many rows it checked, so the caller can insist the table was reached. */
static size_t
check_cancel_heads(const char *name)
{
    checked_t c;
    load_checked(name, &c);
    velo_lang_program_t prog = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(c.loaded.merged, &prog, &diag),
        name);
    bool bounded = mints_bounded(c.loaded.merged);
    size_t rows = 0;
    for (size_t f = 0; f < prog.count; f++) {
        const velo_chunk_t *ch = &prog.functions[f].chunk;
        if (ch->ncancel_heads == 0) {
            continue;
        }
        size_t body_end = ch->count;
        for (size_t r = 0; r < ch->ncancel_heads; r++) {
            uint32_t l = ch->cancel_heads[r].landing_pc;
            if (l != VELO_CANCEL_HEAD_END && l < body_end) {
                body_end = l;
            }
            TEST_ASSERT_TRUE_MESSAGE(r == 0 ||
                                         ch->cancel_heads[r - 1].resume_pc <
                                             ch->cancel_heads[r].resume_pc,
                                     name);
        }
        for (size_t i = 0; i < body_end; i++) {
            const velo_instr_t *in = &ch->code[i];
            if (op_vm_class(&prog, in, bounded) < 0) {
                continue;
            }
            size_t key = i;
            if (in->op == VELO_OP_SLEEP || in->op == VELO_OP_COOP_TICK ||
                in->op == VELO_OP_SELECT_WAIT) {
                key++;
            }
            bool found = false;
            for (size_t r = 0; r < ch->ncancel_heads && !found; r++) {
                found = ch->cancel_heads[r].resume_pc == key;
            }
            TEST_ASSERT_TRUE_MESSAGE(found, name);
            rows++;
        }
    }
    velo_lang_program_free(&prog);
    free_checked(&c);
    return rows;
}

/* The head a chunk keys at the park its body's FIRST `sleep` saves — END for
 * "runs nothing", else the landing's pc (always past the body). */
static uint32_t
first_sleep_head(const char *name, const char *fn)
{
    checked_t c;
    load_checked(name, &c);
    velo_lang_program_t prog = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_compile_program(c.loaded.merged, &prog, &diag),
        name);
    uint32_t head = 0;
    bool seen = false;
    for (size_t f = 0; f < prog.count && !seen; f++) {
        const velo_lang_function_t *fun = &prog.functions[f];
        if (fun->decl == NULL || fun->decl->text_len != strlen(fn) ||
            memcmp(fun->decl->text, fn, strlen(fn)) != 0) {
            continue;
        }
        const velo_chunk_t *ch = &fun->chunk;
        for (size_t i = 0; i < ch->count && !seen; i++) {
            if (ch->code[i].op != VELO_OP_SLEEP) {
                continue;
            }
            for (size_t r = 0; r < ch->ncancel_heads && !seen; r++) {
                if (ch->cancel_heads[r].resume_pc == i + 1) {
                    head = ch->cancel_heads[r].landing_pc;
                    seen = true;
                }
            }
        }
    }
    velo_lang_program_free(&prog);
    free_checked(&c);
    TEST_ASSERT_TRUE_MESSAGE(seen, name);
    return head;
}

static void
test_cancel_heads_key_every_vm_park(void)
{
    static const char *const names[] = {
        "cp_defer_before_park",
        "cp_defer_after_park",
        "cp_nested_blocks",
        "cp_errdefer",
        "cp_domain",
        "cp_nested_domains",
        "cp_escape_join",
        "cp_break_join",
        "cp_loop_defer",
        "cp_branch",
        "cp_sync_call",
        "cp_method",
        "cp_file_io",
        "cp_file_io_nolatch",
        "cp_chan_for",
        "cp_select",
        "cp_socket",
        "cp_coop_chan_for",
        "cp_multi_err",
    };
    size_t total = 0;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        total += check_cancel_heads(names[i]);
    }
    TEST_ASSERT_TRUE(total > 0);
    /* The rule, as the VM keys it: a defer armed before the sleep is run
     * (a real landing), one armed after it is not. A park inside a Domain
     * runs its scope's chain since S3 (test_cancel_landings_vm_owner). */
    TEST_ASSERT_TRUE(first_sleep_head("cp_defer_before_park", "main") !=
                     VELO_CANCEL_HEAD_END);
    TEST_ASSERT_EQUAL_UINT32(VELO_CANCEL_HEAD_END,
                             first_sleep_head("cp_defer_after_park", "main"));
}

/* gitea #154 S3, the VM half of an OWNER's chain: each scope's cancel-join is
 * ONE `CANCEL_JOIN <depth>` landing after the HALT, and every DOMAIN_JOIN in
 * the body — a fall-through join, its block's defers already run — keys a
 * head that IS its own scope's CANCEL_JOIN, never a defer landing (the
 * no-double-run rule, §4.3); an await inside a scope keys a defer landing
 * (that scope's block defer runs first). */
static void
test_cancel_landings_vm_owner(void)
{
    checked_t c;
    load_checked("cp_nested_domains", &c);
    velo_lang_program_t prog = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_compile_program(c.loaded.merged, &prog, &diag));
    const velo_chunk_t *ch = NULL;
    for (size_t f = 0; f < prog.count; f++) {
        const velo_ast_node_t *d = prog.functions[f].decl;
        if (d != NULL && d->text_len == 4 && memcmp(d->text, "main", 4) == 0) {
            ch = &prog.functions[f].chunk;
        }
    }
    TEST_ASSERT_NOT_NULL(ch);
    TEST_ASSERT_TRUE(ch->ncancel_heads > 0);
    size_t body_end = ch->count;
    for (size_t r = 0; r < ch->ncancel_heads; r++) {
        uint32_t l = ch->cancel_heads[r].landing_pc;
        if (l != VELO_CANCEL_HEAD_END && l < body_end) {
            body_end = l;
        }
    }
    int joins[2] = {0, 0};
    for (size_t i = 0; i < ch->count; i++) {
        if (ch->code[i].op == VELO_OP_CANCEL_JOIN) {
            TEST_ASSERT_TRUE(i >= body_end); /* a landing, never body code */
            TEST_ASSERT_TRUE(ch->code[i].arg >= 0 && ch->code[i].arg < 2);
            joins[ch->code[i].arg]++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, joins[0]);
    TEST_ASSERT_EQUAL_INT(1, joins[1]);
    /* The body's two fall-through joins, inner (scope 1) first. */
    int32_t want_scope = 1;
    int seen_awaits = 0;
    for (size_t i = 0; i < body_end; i++) {
        velo_opcode_t op = (velo_opcode_t)ch->code[i].op;
        if (op != VELO_OP_DOMAIN_JOIN && op != VELO_OP_AWAIT) {
            continue;
        }
        uint32_t l = VELO_CANCEL_HEAD_END;
        for (size_t r = 0; r < ch->ncancel_heads; r++) {
            if (ch->cancel_heads[r].resume_pc == i) {
                l = ch->cancel_heads[r].landing_pc;
            }
        }
        TEST_ASSERT_TRUE(l != VELO_CANCEL_HEAD_END && l < ch->count);
        if (op == VELO_OP_DOMAIN_JOIN) {
            TEST_ASSERT_TRUE(want_scope >= 0);
            TEST_ASSERT_EQUAL_INT(VELO_OP_CANCEL_JOIN, ch->code[l].op);
            TEST_ASSERT_EQUAL_INT(want_scope, ch->code[l].arg);
            want_scope--;
        } else {
            TEST_ASSERT_TRUE(ch->code[l].op != VELO_OP_CANCEL_JOIN);
            seen_awaits++;
        }
    }
    TEST_ASSERT_EQUAL_INT(-1, want_scope);
    TEST_ASSERT_EQUAL_INT(2, seen_awaits);
    velo_lang_program_free(&prog);
    free_checked(&c);
}

/* gitea #154 S4, the VM half of a SYNC CALL's chain: the caller frame of a
 * call to a parking callee is suspended past its CALL while the callee frames
 * run, so the compiler keys the CALL at that pc (the one after it) with the
 * caller's LEXICAL head — a defer landing; the callee's own chain runs in its
 * own frame first, so no CALL_JOIN exists on the VM. Every landing chain now
 * ends at the chunk's ONE `CANCEL_END` (compiled after the HALT), never at
 * the HALT, which would resume a caller frame past its call. */
static void
test_cancel_landings_vm_call(void)
{
    checked_t c;
    load_checked("cp_sync_call", &c);
    velo_lang_program_t prog = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, velo_lang_compile_program(c.loaded.merged, &prog, &diag));
    const velo_chunk_t *ch = NULL;
    for (size_t f = 0; f < prog.count; f++) {
        const velo_ast_node_t *d = prog.functions[f].decl;
        if (d != NULL && d->text_len == 3 && memcmp(d->text, "mid", 3) == 0) {
            ch = &prog.functions[f].chunk;
        }
    }
    TEST_ASSERT_NOT_NULL(ch);
    size_t call_at = ch->count;
    size_t halt_at = ch->count;
    int ends = 0;
    size_t end_at = ch->count;
    for (size_t i = 0; i < ch->count; i++) {
        if (ch->code[i].op == VELO_OP_CALL && call_at == ch->count) {
            call_at = i;
        }
        if (ch->code[i].op == VELO_OP_HALT && halt_at == ch->count) {
            halt_at = i;
        }
        if (ch->code[i].op == VELO_OP_CANCEL_END) {
            ends++;
            end_at = i;
        }
    }
    TEST_ASSERT_TRUE(call_at < halt_at);
    TEST_ASSERT_EQUAL_INT(1, ends);
    TEST_ASSERT_TRUE(end_at > halt_at);
    uint32_t l = VELO_CANCEL_HEAD_END;
    for (size_t r = 0; r < ch->ncancel_heads; r++) {
        if (ch->cancel_heads[r].resume_pc == call_at + 1) {
            l = ch->cancel_heads[r].landing_pc;
        }
    }
    TEST_ASSERT_TRUE(l != VELO_CANCEL_HEAD_END && l > halt_at && l < ch->count);
    /* The head is mid's defer (a body, not a join), and the chain's last
     * JUMP lands on the CANCEL_END. */
    TEST_ASSERT_TRUE(ch->code[l].op != VELO_OP_CANCEL_JOIN);
    size_t j = l;
    while (j < ch->count && ch->code[j].op != VELO_OP_JUMP) {
        j++;
    }
    TEST_ASSERT_TRUE(j < ch->count);
    TEST_ASSERT_EQUAL_INT((int)end_at, ch->code[j].arg);
    /* No landing jumps back to the HALT. */
    for (size_t i = halt_at + 1; i < ch->count; i++) {
        if (ch->code[i].op == VELO_OP_JUMP) {
            TEST_ASSERT_TRUE(ch->code[i].arg != (int32_t)halt_at);
        }
    }
    velo_lang_program_free(&prog);
    free_checked(&c);
}

static void
test_cancel_plan_agrees_with_both_backends(void)
{
    cross("cp_defer_before_park", true);
    cross("cp_defer_after_park", true);
    cross("cp_nested_blocks", true);
    cross("cp_errdefer", true);
    cross("cp_domain", true);
    cross("cp_nested_domains", true);
    cross("cp_escape_join", true);
    cross("cp_break_join", true);
    cross("cp_loop_defer", true);
    cross("cp_branch", true);
    cross("cp_sync_call", true);
    cross("cp_method", true);
    cross("cp_generator", true);
    cross("cp_no_defers", true);
    /* Under the latch native declines `note` (a File operation outside a
     * park position), so only the VM keying is crossed. */
    cross("cp_file_io", false);
    cross("cp_file_io_nolatch", true);
    /* `for v in ch` lowers natively since gitea #732 (a loop-head recv park,
     * emit_async_chan_for): the plan's PARK_CHAN_FOR is armed on both. */
    cross("cp_chan_for", true);
    cross("cp_select", true);
    cross("cp_socket", true);
    cross("cp_tls_wrapper", true);
    /* A `coop for` over a channel lowers natively (the loop-head recv park
     * plus the per-pass yield); a `!`-wrapped sync call inside a Domain is
     * VM-only. */
    cross("cp_coop_chan_for", true);
    cross("cp_multi_err", false);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_cancel_plan_defer_before_park);
    RUN_TEST(test_cancel_plan_defer_after_park_not_listed);
    RUN_TEST(test_cancel_plan_nested_blocks_lifo);
    RUN_TEST(test_cancel_plan_errdefer_on_chain);
    RUN_TEST(test_cancel_plan_domain_inside_outside);
    RUN_TEST(test_cancel_plan_nested_domains);
    RUN_TEST(test_cancel_landings_vm_owner);
    RUN_TEST(test_cancel_landings_vm_call);
    RUN_TEST(test_cancel_plan_escape_join_no_double_run);
    RUN_TEST(test_cancel_plan_break_leaves_inner_scope_only);
    RUN_TEST(test_cancel_plan_loop_defer_per_iteration);
    RUN_TEST(test_cancel_plan_branch);
    RUN_TEST(test_cancel_plan_sync_call_joins_callee_first);
    RUN_TEST(test_cancel_plan_method);
    RUN_TEST(test_cancel_plan_generator_never_parks);
    RUN_TEST(test_cancel_plan_no_defers);
    RUN_TEST(test_cancel_plan_file_io_needs_the_latch);
    RUN_TEST(test_cancel_plan_file_io_under_the_latch);
    RUN_TEST(test_cancel_plan_chan_for_at_loop_head);
    RUN_TEST(test_cancel_plan_select_send_tryprop);
    RUN_TEST(test_cancel_plan_socket_write_parks);
    RUN_TEST(test_cancel_plan_tls_begin_ops_no_park);
    RUN_TEST(test_cancel_plan_tls_begin_wrapper_native_call_park);
    RUN_TEST(test_cancel_plan_coop_chan_for_two_parks);
    RUN_TEST(test_cancel_plan_multi_variant_tryprop);
    RUN_TEST(test_cancel_plan_structure);
    RUN_TEST(test_cancel_plan_arguments);
    RUN_TEST(test_cancel_plan_agrees_with_both_backends);
    RUN_TEST(test_cancel_heads_key_every_vm_park);
    return UNITY_END();
}
