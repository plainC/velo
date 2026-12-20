/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_toy_compiler.c
 * @brief Integration test: a toy compiler's semantic-analysis pass expressed as
 *        a dataflow of futures over a fixed AST — a small step toward the
 *        domain language (docs/domain.velo).
 *
 * Simulates the moment a parser has just finished parsing a block and hands off
 * to semantic analysis. A fixed AST is built, EVERY node carries a future that
 * will resolve to that node's inferred type, and one analysis task is spawned
 * per node (~a dozen) under a nursery — the Domain() scope. Each task awaits
 * its dependency nodes' type futures, reduces them to its own node's type, and
 * fulfills its future. The AST is thereby wired into a dependency DAG that the
 * scheduler resolves bottom-up: leaves (literals) fulfill immediately, waking
 * their parents, on up to the block.
 *
 * It composes three shipped primitives the way the future domain language would
 * lower an `async`/`await` semantic pass:
 *   - the **nursery** (structured spawn/join, the `with Domain() as sema:`
 * scope)
 *   - **futures** (the async value-return carrying each node's analysed type)
 *   - the **per-scheduler scratch arena** (`velo_arena_mark`/`_rewind`): each
 *     analyzer folds its operands through a run_fn-local scratch vector — the
 *     canonical "collect operands → reduce → release" working-memory shape a
 *     real semantic pass uses (see docs/arena.md)
 *
 * Single-scheduler by construction: futures P1 are single-home (producer and
 * awaiters on one scheduler), and a one-core engine keeps every analysis task
 * and every future on the same scheduler.
 *
 * Modeled on test_nursery_system.c (owner/child + .spawns manifest + join) and
 * test_future_system.c (the await/resume coroutine shape).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/core/sync.h"
#include "velo/engine.h"
#include "velo/future.h"
#include "velo/nursery.h"
#include "velo/scheduler.h"
#include "velo/task.h"
#include "velo/task_pipeline.h"

#include "unity.h"

/* ========================================================================== */
/* The toy language: a tiny type lattice + AST */
/* ========================================================================== */

typedef enum { TY_UNKNOWN = 0, TY_INT, TY_BOOL, TY_UNIT, TY_ERROR } sema_type_t;

typedef enum {
    N_INT,   /* integer literal              -> Int          */
    N_BOOL,  /* boolean literal              -> Bool         */
    N_VAR,   /* variable reference           -> binding type */
    N_BINOP, /* a op b ('+','*' -> Int; '>' -> Bool)         */
    N_LET,   /* let name = value             -> value type   */
    N_USE,   /* use <expr> (a statement)     -> Unit         */
    N_BLOCK  /* { stmt; stmt; ... }          -> Unit         */
} ast_kind_t;

#define MAX_DEPS 8
#define MAX_NODES 32
#define MAX_SYMS 16

typedef struct ast_node {
    ast_kind_t kind;
    int op;           /* N_BINOP operator: '+', '*', '>'            */
    const char *name; /* N_VAR / N_LET binding name                 */
    struct ast_node *deps[MAX_DEPS]; /* nodes this one's type needs */
    int ndeps;
    velo_future_t *type; /* resolves to a sema_type_t (or fails)    */
} ast_node_t;

/* A built program: the AST arena plus a name->let-node symbol table, all owned
 * by the test harness for the duration of the run. */
typedef struct {
    ast_node_t *nodes[MAX_NODES];
    int nnode;
    struct {
        const char *name;
        ast_node_t *node;
    } syms[MAX_SYMS];
    int nsym;
    ast_node_t *block; /* the root node */
} program_t;

/* Reduce a node's type from its already-resolved dependency types. @p saw_error
 * is set if any dependency failed or resolved to TY_ERROR (errors propagate).
 */
static sema_type_t
reduce_type(const ast_node_t *n, const sema_type_t *dep, bool saw_error)
{
    if (saw_error)
        return TY_ERROR;

    switch (n->kind) {
    case N_INT:
        return TY_INT;
    case N_BOOL:
        return TY_BOOL;
    case N_VAR: /* a reference has its binding's type ... */
    case N_LET: /* ... and a binding's type is its value's type */
        return dep[0];
    case N_USE:
        return TY_UNIT;
    case N_BINOP:
        if (n->op == '+' || n->op == '*')
            return (dep[0] == TY_INT && dep[1] == TY_INT) ? TY_INT : TY_ERROR;
        if (n->op == '>')
            return (dep[0] == TY_INT && dep[1] == TY_INT) ? TY_BOOL : TY_ERROR;
        return TY_ERROR;
    case N_BLOCK:
        return TY_UNIT; /* a stmt error already set saw_error above */
    }
    return TY_ERROR;
}

/* ========================================================================== */
/* AST builders (run on the test thread before the engine starts) */
/* ========================================================================== */

static ast_node_t *
node_new(program_t *p, ast_kind_t kind)
{
    TEST_ASSERT_TRUE(p->nnode < MAX_NODES);
    ast_node_t *n = calloc(1, sizeof(*n));
    TEST_ASSERT_NOT_NULL(n);
    n->kind = kind;
    n->type = velo_future_create(); /* every node gets a future */
    TEST_ASSERT_NOT_NULL(n->type);
    p->nodes[p->nnode++] = n;
    return n;
}

static ast_node_t *
mk_int(program_t *p)
{
    return node_new(p, N_INT);
}

static ast_node_t *
mk_binop(program_t *p, int op, ast_node_t *a, ast_node_t *b)
{
    ast_node_t *n = node_new(p, N_BINOP);
    n->op = op;
    n->deps[0] = a;
    n->deps[1] = b;
    n->ndeps = 2;
    return n;
}

static ast_node_t *
mk_let(program_t *p, const char *name, ast_node_t *value)
{
    ast_node_t *n = node_new(p, N_LET);
    n->name = name;
    n->deps[0] = value;
    n->ndeps = 1;
    TEST_ASSERT_TRUE(p->nsym < MAX_SYMS);
    p->syms[p->nsym].name = name;
    p->syms[p->nsym].node = n;
    p->nsym++;
    return n;
}

/* A variable reference resolves to its binding's let-node (ndeps == 1). If the
 * name is unbound it gets ndeps == 0, which the analyzer reports as a failed
 * future (velo_promise_fail) rather than a TY_ERROR value. */
static ast_node_t *
mk_var(program_t *p, const char *name)
{
    ast_node_t *n = node_new(p, N_VAR);
    n->name = name;
    for (int i = 0; i < p->nsym; i++) {
        if (strcmp(p->syms[i].name, name) == 0) {
            n->deps[0] = p->syms[i].node;
            n->ndeps = 1;
            break;
        }
    }
    return n;
}

static ast_node_t *
mk_use(program_t *p, ast_node_t *expr)
{
    ast_node_t *n = node_new(p, N_USE);
    n->deps[0] = expr;
    n->ndeps = 1;
    return n;
}

/* The block depends on each of its statements (so it errors iff any does). */
static ast_node_t *
mk_block(program_t *p, ast_node_t **stmts, int n)
{
    ast_node_t *b = node_new(p, N_BLOCK);
    TEST_ASSERT_TRUE(n <= MAX_DEPS);
    for (int i = 0; i < n; i++)
        b->deps[i] = stmts[i];
    b->ndeps = n;
    p->block = b;
    return b;
}

static void
program_destroy(program_t *p)
{
    for (int i = 0; i < p->nnode; i++) {
        velo_future_release(p->nodes[i]->type);
        free(p->nodes[i]);
    }
    free(p);
}

/* ========================================================================== */
/* Analyzer task: one per AST node (light tier — children only send) */
/* ========================================================================== */

VELO_TASK_STATES_3(AZ_START, AZ_AWAIT, AZ_REPORT);

typedef struct {
    velo_task_header_t header;
    ast_node_t *node;
    int parent_id;              /* nursery owner id */
    int dep_idx;                /* next dependency to await */
    bool saw_error;             /* a dependency failed or was TY_ERROR */
    sema_type_t deps[MAX_DEPS]; /* collected dependency types */
    sema_type_t result; /* this node's resolved type, awaiting delivery */
} analyze_task_t;

/* Record the dependency we just resumed from (deps[dep_idx-1]). A failed future
 * (e.g. an unbound variable) propagates as an error, as does a TY_ERROR value.
 */
static void
analyze_record_dep(analyze_task_t *a)
{
    velo_future_t *prev = a->node->deps[a->dep_idx - 1]->type;
    if (velo_future_failed(prev)) {
        a->saw_error = true;
        return;
    }
    sema_type_t t = TY_UNKNOWN;
    velo_future_get(prev, &t, sizeof(t));
    a->deps[a->dep_idx - 1] = t;
    if (t == TY_ERROR)
        a->saw_error = true;
}

static velo_task_status_t
analyze_run(velo_task_header_t *self)
{
    analyze_task_t *a = VELO_CONTAINER_OF(self, analyze_task_t, header);

    VELO_TASK_INFO_ANON();
    /* READY (the fresh start and every future-await wake) and YIELD (the
     * mailbox-full retry on the report path) both re-enter the user_state
     * dispatch below. */
    VELO_TASK_ENTRY_2(self, READY, YIELD);

READY:
YIELD:
    VELO_TASK_READY_ENTER_3(self, AZ_START, AZ_AWAIT, AZ_REPORT);

AZ_AWAIT_label:
    analyze_record_dep(a);
    /* fall through into the pump loop */

AZ_START_label:
    /* Await each dependency future in turn; park between them. */
    while (a->dep_idx < a->node->ndeps) {
        velo_future_t *dep = a->node->deps[a->dep_idx]->type;
        a->dep_idx++;
        self->user_state = AZ_AWAIT;
        return velo_future_await(self, dep);
    }

    /* All dependencies read — resolve this node's future exactly once. An
     * unbound variable (N_VAR with no binding) fails its future; every other
     * node fulfills a type, which may be TY_ERROR (a value-level type
     * mismatch). */
    if (a->node->kind == N_VAR && a->node->ndeps == 0) {
        velo_promise_fail(a->node->type, VELO_ERROR_TASK_NOT_FOUND);
        a->result = TY_ERROR;
    } else {
        /* Terminal fold — a single run_fn entry, the awaits are done, so this
         * is the place for run_fn-local scratch. Gather the operands the await
         * loop accumulated into a->deps (which had to be persistent — it spans
         * the yields, and arena memory must not straddle a yield) into an
         * exactly-ndeps-sized scratch vector from this scheduler's arena, then
         * fold over it. mark/rewind brackets the scratch: no malloc, and it
         * steps on no sibling analyzer sharing the slice's arena. NULL-safe if
         * this ever runs off a scheduler thread (then operands stays a->deps).
         */
        velo_arena_t *arena = velo_scheduler_arena();
        velo_arena_mark_t mark = velo_arena_mark(arena);
        const sema_type_t *operands = a->deps;
        if (arena != NULL && a->node->ndeps > 0) {
            sema_type_t *scratch = velo_arena_alloc(
                arena, (size_t)a->node->ndeps * sizeof(sema_type_t));
            if (scratch != NULL) {
                for (int i = 0; i < a->node->ndeps; i++)
                    scratch[i] = a->deps[i];
                operands = scratch;
            }
        }
        a->result = reduce_type(a->node, operands, a->saw_error);
        velo_arena_rewind(arena, mark); /* release the scratch */
        velo_promise_fulfill(a->node->type, &a->result, sizeof(a->result));
    }
    self->user_state = AZ_REPORT;
    /* fall through */

AZ_REPORT_label:
    /* Report completion to the nursery; on a momentarily-full mailbox, yield
     * and retry (re-entering at AZ_REPORT via the YIELD dispatch above). */
    if (!velo_subtask_complete(self, a->parent_id, &a->result,
                               sizeof(a->result)))
        VELO_TASK_YIELD(self);
    VELO_TASK_SUCCEED(self);

terminate:
    /* Cancelled mid-analysis: break our promise so any dependent parked on it
     * resumes (with VELO_ERROR_FUTURE_BROKEN) instead of hanging. The runtime
     * has already cancelled our own pending await via the termination-cleanup
     * invariant. */
    velo_promise_break(a->node->type);
    {
        sema_type_t cancelled = TY_ERROR;
        velo_subtask_complete(self, a->parent_id, &cancelled,
                              sizeof(cancelled));
    }
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Compiler task: the Domain() scope — spawn one analyzer per node, then join */
/* ========================================================================== */

VELO_TASK_STATES_2(CC_SPAWN, CC_JOIN);

typedef struct {
    velo_messaging_task_header_t header; /* messaging tier — owns a mailbox */
    velo_nursery_t nursery;
    program_t *prog;
    analyze_task_t *tasks[MAX_NODES]; /* one analyzer per node */
    int *collected; /* completion tally, published to the harness */
} compiler_t;

static void
collect_cb(void *ctx, bool ok, const void *payload, size_t size)
{
    (void)ok;
    (void)payload;
    (void)size;
    int *collected = (int *)ctx;
    (*collected)++;
}

static velo_task_status_t
compiler_run(velo_task_header_t *self)
{
    compiler_t *c = VELO_CONTAINER_OF(self, compiler_t, header.base);

    static const velo_task_spawn_t spawns[] = {
        {"analyze", analyze_run, {0, 1, 0}},
    };
    VELO_TASK_INFO(0, 1, 0, "toy-compiler", "Toy semantic-analysis driver",
                   .flags =
                       VELO_TASK_FLAG_SPAWNS_TASKS | VELO_TASK_FLAG_MESSAGING,
                   .spawns = spawns, .spawn_count = 1);
    VELO_TASK_ENTRY_1(self, READY);

READY:
    VELO_TASK_READY_ENTER_2(self, CC_SPAWN, CC_JOIN);

CC_SPAWN_label:
    /* Bind the nursery on the scheduler actually running us, then spawn one
     * analyzer per AST node into the Domain() scope. The analyzers' futures
     * were all created at parse time, so spawn order does not matter — an
     * awaiter simply parks until its dependency is fulfilled. */
    velo_nursery_init(&c->nursery, self);
    for (int i = 0; i < c->prog->nnode; i++) {
        c->tasks[i]->node = c->prog->nodes[i];
        c->tasks[i]->parent_id = velo_nursery_owner_id(&c->nursery);
        TEST_ASSERT_TRUE_MESSAGE(
            VELO_NURSERY_SPAWN(&c->nursery, &c->tasks[i]->header),
            "spawn rejected — the child cap or task registry is exhausted");
    }
    self->user_state = CC_JOIN;
    /* fall through */

CC_JOIN_label:
    VELO_NURSERY_JOIN(&c->nursery, self, collect_cb, c->collected);
    velo_nursery_fini(&c->nursery);
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}

/* ========================================================================== */
/* Harness */
/* ========================================================================== */

/* Run the compiler over @p prog on a single-scheduler engine to completion.
 * @p collected receives the number of analyzer completions the join saw. */
static void
run_compiler(program_t *prog, int *collected)
{
    velo_scheduler_t *sched = velo_scheduler_create();
    TEST_ASSERT_NOT_NULL(sched);
    velo_mutex_t *mutex = velo_mutex_create();
    velo_cond_t *cond = velo_cond_create();
    velo_scheduler_set_sync(sched, mutex, cond);
    velo_worker_attach(sched);
    velo_engine_t *engine = velo_engine_create(sched, 1, 0);
    TEST_ASSERT_NOT_NULL(engine);

    compiler_t *cc = calloc(1, sizeof(*cc));
    TEST_ASSERT_NOT_NULL(cc);
    velo_messaging_task_header_init(&cc->header, 0, compiler_run);
    cc->prog = prog;
    cc->collected = collected;
    for (int i = 0; i < prog->nnode; i++) {
        cc->tasks[i] = calloc(1, sizeof(analyze_task_t));
        TEST_ASSERT_NOT_NULL(cc->tasks[i]);
        velo_task_header_init(&cc->tasks[i]->header, 0, analyze_run);
    }

    cc->header.base.sched_state = VELO_TASK_STATUS_READY;
    velo_scheduler_queue_task(sched, &cc->header.base);

    velo_engine_run(engine);

    TEST_ASSERT_EQUAL_INT(VELO_TASK_STATUS_SUCCESS,
                          cc->header.base.sched_state);

    velo_engine_destroy(engine);
    velo_scheduler_destroy(sched);
    velo_mutex_destroy(mutex);
    velo_cond_destroy(cond);
    free(cc); /* the analyzer children self-freed on SUCCEED */
}

/* Read a resolved node's inferred type out of its future. */
static sema_type_t
type_of(const ast_node_t *n)
{
    sema_type_t t = TY_UNKNOWN;
    velo_future_get(n->type, &t, sizeof(t));
    return t;
}

void
setUp(void)
{
    velo_scheduler_reset_ids();
}

void
tearDown(void)
{
}

/* ========================================================================== */
/* Tests */
/* ========================================================================== */

/* Build:
 *   let x    = 1 + 2
 *   let y    = x * 3
 *   let flag = y > 10
 *   use flag
 * Returns the let/block nodes of interest through out-params. */
static program_t *
build_well_typed(ast_node_t **let_x, ast_node_t **let_y, ast_node_t **let_flag)
{
    program_t *p = calloc(1, sizeof(*p));
    TEST_ASSERT_NOT_NULL(p);

    ast_node_t *lx = mk_let(p, "x", mk_binop(p, '+', mk_int(p), mk_int(p)));
    ast_node_t *ly =
        mk_let(p, "y", mk_binop(p, '*', mk_var(p, "x"), mk_int(p)));
    ast_node_t *lf =
        mk_let(p, "flag", mk_binop(p, '>', mk_var(p, "y"), mk_int(p)));
    ast_node_t *use = mk_use(p, mk_var(p, "flag"));

    ast_node_t *stmts[] = {lx, ly, lf, use};
    mk_block(p, stmts, 4);

    *let_x = lx;
    *let_y = ly;
    *let_flag = lf;
    return p;
}

/* The whole block type-checks: types flow bottom-up through the node futures.
 */
void
test_well_typed_block_infers_all_types(void)
{
    ast_node_t *lx;
    ast_node_t *ly;
    ast_node_t *lf;
    program_t *p = build_well_typed(&lx, &ly, &lf);
    int total = p->nnode; /* every node spawns one analyzer */

    int collected = 0;
    run_compiler(p, &collected);

    TEST_ASSERT_EQUAL_INT(total, collected); /* ~a dozen tasks all completed */
    TEST_ASSERT_EQUAL_INT(TY_INT, type_of(lx));
    TEST_ASSERT_EQUAL_INT(TY_INT, type_of(ly));
    TEST_ASSERT_EQUAL_INT(TY_BOOL, type_of(lf));
    TEST_ASSERT_EQUAL_INT(TY_UNIT, type_of(p->block));

    /* No node ended up ill-typed. */
    for (int i = 0; i < p->nnode; i++)
        TEST_ASSERT_NOT_EQUAL(TY_ERROR, type_of(p->nodes[i]));

    program_destroy(p);
}

/* A type mismatch deep in the tree propagates up through the futures to the
 * block: `let bad = flag + 1` is Bool '+' Int. */
void
test_type_mismatch_propagates_to_block(void)
{
    program_t *p = calloc(1, sizeof(*p));
    TEST_ASSERT_NOT_NULL(p);

    ast_node_t *lf = mk_let(p, "flag", mk_binop(p, '>', mk_int(p), mk_int(p)));
    /* Bool + Int -> TY_ERROR, propagated by `bad` and then by the block. */
    ast_node_t *bad =
        mk_let(p, "bad", mk_binop(p, '+', mk_var(p, "flag"), mk_int(p)));
    ast_node_t *stmts[] = {lf, bad};
    mk_block(p, stmts, 2);

    int collected = 0;
    run_compiler(p, &collected);

    TEST_ASSERT_EQUAL_INT(p->nnode, collected);
    TEST_ASSERT_EQUAL_INT(TY_BOOL, type_of(lf)); /* flag still fine */
    TEST_ASSERT_EQUAL_INT(TY_ERROR, type_of(bad));
    TEST_ASSERT_EQUAL_INT(TY_ERROR, type_of(p->block));

    program_destroy(p);
}

/* An unbound variable fails its future (velo_promise_fail); a dependent
 * awaiting it observes velo_future_failed and propagates the error. Exercises
 * the future *failure* path, distinct from the TY_ERROR *value* path above. */
void
test_unbound_variable_fails_future(void)
{
    program_t *p = calloc(1, sizeof(*p));
    TEST_ASSERT_NOT_NULL(p);

    ast_node_t *missing = mk_var(p, "nope"); /* no binding -> ndeps == 0 */
    ast_node_t *lz = mk_let(p, "z", missing);
    ast_node_t *stmts[] = {lz};
    mk_block(p, stmts, 1);

    int collected = 0;
    run_compiler(p, &collected);

    TEST_ASSERT_EQUAL_INT(p->nnode, collected);
    TEST_ASSERT_TRUE(velo_future_failed(missing->type));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_TASK_NOT_FOUND,
                          velo_future_error(missing->type));
    TEST_ASSERT_EQUAL_INT(TY_ERROR, type_of(lz)); /* propagated */
    TEST_ASSERT_EQUAL_INT(TY_ERROR, type_of(p->block));

    program_destroy(p);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_well_typed_block_infers_all_types);
    RUN_TEST(test_type_mismatch_propagates_to_block);
    RUN_TEST(test_unbound_variable_fails_future);
    return UNITY_END();
}
