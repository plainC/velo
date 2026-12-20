/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_domain_arrays.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * Bounded Domains, cross-region arrays and array iteration, discarded
 * receives, raw sockets, default spawn arguments and entry arguments.
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/, the shared harness in lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/cgobj.h" /* the 256-byte cp-table pin */
#include "velo/lang/codegen.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

#if VELO_CG_RUNS

/* A BOUNDED Domain (`with Domain(50ms)`) LOWERS since backlog #59 — and it
 * must lower with its waits actually BOUNDED, which is the half a run
 * cannot easily see. This case used to assert the opposite (the decline
 * that stood while this backend could only park flat); it now pins the
 * emission on both sides of the flag.
 *
 * Row 0 (bounded) must emit `velo_cgdomain_deadline` AND a
 * `velo_task_receive_timeout` — the earlier defect, measured before the
 * decline ever landed, was that native accepted such a program and emitted
 * no receive_timeout at all, i.e. a Domain that silently never times out.
 *
 * Row 1 (unbounded) must emit NEITHER, which pins the flag-gating: the
 * deadline machinery is conditioned on the program actually using a bounded
 * Domain, so that every other program emits exactly the C it did before
 * #59. Without this row an unconditional emission would pass row 0 and
 * nobody would notice. */
static void
test_codegen_bounded_domain_emits_a_bounded_wait(void)
{
    static const char *const srcs[] = {
        /* bounded: must lower, WITH its waits bounded */
        "\"\"\"m\"\"\"\n"
        "task w() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return 1\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    with Domain(50ms) as d:\n"
        "        spawn w() inside d\n"
        "    return 0\n",
        /* unbounded: must lower and emit NO deadline machinery */
        "\"\"\"m\"\"\"\n"
        "task w() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return 1\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    with Domain() as d:\n"
        "        spawn w() inside d\n"
        "    return 0\n",
    };
    for (size_t k = 0; k < sizeof srcs / sizeof srcs[0]; k++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(srcs[k], strlen(srcs[k]), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        char *text = NULL;
        size_t len = 0;
        FILE *sink = velo_open_memstream(&text, &len);
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        velo_close_memstream(sink, &text, &len);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc,
                                      "a Domain must lower natively, bounded "
                                      "or not");
        TEST_ASSERT_NOT_NULL(text);
        bool has_budget = strstr(text, "velo_cgdomain_deadline") != NULL;
        bool has_timed_park = strstr(text, "velo_task_receive_timeout") != NULL;
        if (k == 0) {
            TEST_ASSERT_TRUE_MESSAGE(
                has_budget, "a BOUNDED Domain emitted no deadline budget — its "
                            "waits are not bounded by the scope at all");
            TEST_ASSERT_TRUE_MESSAGE(has_timed_park,
                                     "a BOUNDED Domain emitted no "
                                     "receive_timeout: it parks flat, "
                                     "so the Domain silently never times out");
        } else {
            TEST_ASSERT_FALSE_MESSAGE(
                has_budget,
                "an UNBOUNDED program emitted the deadline machinery — the "
                "#59 flag-gating is not gating");
            TEST_ASSERT_FALSE_MESSAGE(
                has_timed_park, "an UNBOUNDED program emitted a timed park");
        }
        free(text);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* The NEGATIVE half, which the case above cannot see: a loop opened INSIDE
 * the block does not leave it, so its break emits no join.
 *
 * TWO fixture choices, both measured, both load-bearing. The inner loop
 * PARKS, because a park-free one is emitted whole by the sync lowerer and
 * its break never reaches the async walker — such a case cannot exercise
 * the emitter's
 * `!lctx->in_domain` test at all, and neutering that test leaves it passing
 * (it only trips the exact-count assert, which is a different guard). And
 * the spawn sits AFTER the loop, because a spurious join closes the nursery
 * before the spawn reaches it; with the spawn first the child is already
 * joined, and a dead nursery drains as 0 with an idempotent fini, so the
 * mistake is absorbed in silence — the trap the VM twin of this case fell
 * into. */
static void
test_codegen_domain_inner_loop_break_stays(void)
{
    assert_codegen("native_domain_inner_loop_break_stays");
}

/* THE FAULT-JOIN (release-0.1.0's future-pool leak). An owner whose awaited
 * child FAILS used to bail with `goto velo__terminate`, jumping past the
 * drain-join — its only future-pool free point — so the pool leaked and
 * outstanding children were abandoned rather than joined.
 *
 * This is an EMISSION test, which the project normally distrusts, so the
 * reason is worth stating: the defect is a LEAK, and neither harness can
 * see one. A faulting program is not a codegen-parity target (run_tests.py
 * skips a case whose interpreter side errors), and nothing in the suite
 * runs emitted C under LeakSanitizer. The leak itself was measured by hand
 * — at the parent commit, ASan reports 224 B / 2 allocations on the await
 * edge and 384 B / 3 on the select edge; both are clean with this change.
 *
 * What IS pinned mechanically here is the structure the fix depends on, and
 * the two things most likely to rot: that BOTH fault edges retarget
 * (missing the select one merely relocates the leak), and that the block
 * still cancels, drains and frees in that order. */
static void
test_codegen_terminate_join_structure(void)
{
    char *text =
        emit_program_text("\"\"\"m\"\"\"\nimport time\n"
                          "task boom(n: int) -> int:\n    \"\"\"d\"\"\"\n"
                          "    return 10 // n\n\n"
                          "task sleeper(ms: int) -> int:\n    \"\"\"d\"\"\"\n"
                          "    time.sleep(ms)\n    return 1\n\n"
                          "task main() -> int:\n    \"\"\"d\"\"\"\n"
                          "    mut r: int = 0\n"
                          "    with Domain() as g:\n"
                          "        s = spawn sleeper(50) inside g\n"
                          "        c = spawn boom(0) inside g\n"
                          "        r = await c\n"
                          "    return r\n");
    TEST_ASSERT_NOT_NULL(text);

    /* The join lives at the TERMINATE label, so every path into cleanup
     * gets it — the six fault bails, a plain fall-through, and the entry
     * dispatch's TERMINATING case. That last one is the behaviour this
     * replaced: an external cancel was never routed to the old `_faultjoin`
     * label (correctly — it is not a fault), so a signalled owner ran
     * velo_nursery_fini, which does not cancel, and abandoned live
     * children. */
    /* Scope every search to main's own body: `boom` and `sleeper` are
     * emitted first and have terminate labels of their own, so a file-wide
     * strstr finds the WRONG task's (it did, and the ordering assertion
     * below failed on it).
     */
    const char *body = strstr(
        text, "velo_user_main___I___run(velo_task_header_t *velo__self)");
    TEST_ASSERT_NOT_NULL_MESSAGE(body, "no main task emitted");
    const char *term = strstr(body, "\nvelo__terminate:");
    TEST_ASSERT_NOT_NULL_MESSAGE(term, "the owner has no terminate label");
    /* The TERMINATING jump is issued AFTER the locals restore, not from
     * inside the entry switch — so a suspending cleanup resumes with
     * initialised locals like any other park. Pinned by position: the jump
     * must come after at least one `<local> = velo__t-><local>;` restore
     * line. */
    const char *tjump = strstr(body, "if (velo__self->sched_state == "
                                     "VELO_TASK_STATUS_TERMINATING) {");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        tjump, "an external cancel does not reach the terminate label");
    const char *restore = strstr(body, "int64_t r = velo__t->r;");
    TEST_ASSERT_NOT_NULL_MESSAGE(restore, "locals are not restored at all");
    TEST_ASSERT_TRUE_MESSAGE(
        restore < tjump,
        "the TERMINATING jump skips the locals restore — cleanup would "
        "resume "
        "on indeterminate locals and persist garbage into the task struct");

    /* Order: unwind-begin, cancel, drain, free. UNWIND_BEGIN must come
     * first — it takes the reference that keeps the task alive across the
     * drain's park (a park on a bare BLOCK_RECEIVE registers with nobody).
     * Freeing before the drain is the use-after-free the 0.2.0 deferral
     * hit; draining without cancelling hangs on a sibling that is not going
     * to finish on its own. */
    const char *begin = strstr(term, "VELO_TASK_UNWIND_BEGIN(");
    const char *cancel = begin ? strstr(begin, "velo_nursery_cancel(") : NULL;
    const char *drain = cancel ? strstr(cancel, "velo_nursery_drain(") : NULL;
    const char *freed =
        drain ? strstr(drain, "velo_lang_future_pool_free(") : NULL;
    TEST_ASSERT_NOT_NULL_MESSAGE(begin, "terminate does not mark unwinding");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        cancel, "terminate does not cancel after unwind-begin");
    TEST_ASSERT_NOT_NULL_MESSAGE(drain,
                                 "terminate does not drain after cancel");
    TEST_ASSERT_NOT_NULL_MESSAGE(freed, "terminate does not free after drain");

    /* THE DELIBERATE LEAK. If the cleanup budget expires the wait is
     * abandoned with children STILL LIVE, and they still borrow the owner's
     * memory: a pool future is handed over as a bare pointer, a `str` spawn
     * arg points into the owner's arena, region bodies likewise. Releasing
     * any of them would trade a hang for heap corruption — a strictly worse
     * deal than the leak this is supposed to be.
     *
     * So every release is conditioned on velo__joined, and it must be a
     * SNAPSHOT taken before velo_nursery_fini zeroes `outstanding` — the
     * region and arena frees run after fini, so a re-read would read true
     * for the wrong reason. That ordering is the assertion below. */
    /* The snapshot is a SWEEP since #60 slice 4c — a task may reach cleanup
     * with several scopes open, and "joined" has to mean every one of them
     * drained — so this matches the declaration and, separately, that the
     * `outstanding` read really happens before the fini. Matching only the
     * declaration would pass on a `velo__joined = true` that never looked
     * at anything. */
    const char *snap = strstr(drain, "bool velo__joined = true;");
    const char *reads = snap ? strstr(snap, ".outstanding != 0") : NULL;
    const char *fini = strstr(drain, "velo_nursery_fini(");
    TEST_ASSERT_NOT_NULL_MESSAGE(snap, "terminate never captures whether it "
                                       "actually joined");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        reads, "velo__joined is declared but never reads any scope's "
               "outstanding count — the guards it feeds are inert");
    TEST_ASSERT_NOT_NULL(fini);
    TEST_ASSERT_TRUE_MESSAGE(
        reads < fini,
        "the outstanding sweep runs after velo_nursery_fini zeroed the "
        "counters, so velo__joined always reads true");
    TEST_ASSERT_TRUE_MESSAGE(
        snap < fini, "velo__joined is captured after velo_nursery_fini zeroed "
                     "outstanding, "
                     "so it always reads True — the guards it feeds are inert");
    TEST_ASSERT_TRUE_MESSAGE(
        snap < freed,
        "the future pool is freed before the join is even determined");

    /* Every release the give-up edge must skip, pinned INDIVIDUALLY. A
     * count of `if (velo__joined) {` proves only that some guards exist —
     * an added unguarded release leaves the count unchanged — and that is
     * exactly how the arena guard shipped untested: its spelling differs,
     * so it matched nothing here while all 579 cases stayed green with it
     * deleted. */
    /* Ordering, not adjacency: matching `if (velo__joined) {\n    <call>`
     * would depend on clang-format having reflowed the emitted text (the
     * emitter indents by 8), so the pin would break the moment the harness
     * ran unformatted. Each release must simply follow a guard and precede
     * the next one. */
    const char *g_fut = strstr(drain, "if (velo__joined) {");
    TEST_ASSERT_NOT_NULL_MESSAGE(g_fut, "no give-up guard emitted at all");
    TEST_ASSERT_TRUE_MESSAGE(
        g_fut < freed,
        "the future pool is freed before any guard — the give-up edge "
        "would "
        "free futures live children still hold as bare pointers");
    const char *rgn = strstr(drain, "velo_lang_region_pool_free(");
    if (rgn != NULL) {
        const char *g_rgn = strstr(freed, "if (velo__joined) {");
        TEST_ASSERT_TRUE_MESSAGE(
            g_rgn != NULL && g_rgn < rgn,
            "the region pool is freed unguarded on the give-up edge");
    }
    /* Disowning is part of giving up: velo_nursery_fini unregisters the
     * owner and the registry recycles ids, so an abandoned child must lose
     * its back-link first or its completion lands on a stranger. */
    const char *abandon = strstr(drain, "velo_nursery_abandon(");
    const char *fini2 = strstr(drain, "velo_nursery_fini(");
    TEST_ASSERT_TRUE_MESSAGE(abandon != NULL && fini2 != NULL &&
                                 abandon < fini2,
                             "the give-up edge does not disown its "
                             "children before unregistering "
                             "the owner, so their completions can land on "
                             "a recycled registry slot");

    /* The join parks through the CORE seam, never VELO_TASK_BLOCK_RECEIVE
     * directly: velo_task_unwind_park owns the shutdown-deadline policy, so
     * the emitted owner stays ignorant of it (with no deadline configured
     * the seam is the same unbounded park and arms no timer). */
    const char *park = strstr(drain, "velo_task_unwind_park(");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        park, "the terminate-phase join bypasses the core park seam, so a "
              "shutdown deadline could never bound it");
    TEST_ASSERT_NULL_MESSAGE(strstr(park, "VELO_TASK_BLOCK_RECEIVE("),
                             "the join still parks directly — an unbounded "
                             "wait no deadline reaches");

    /* The join persists locals like every other park — sound only because
     * of the jump ordering asserted above. `r` is this fixture's only user
     * local.
     */
    const char *persisted = strstr(park, "velo__t->r = r;");
    const char *suspend = strstr(park, "return velo__ust;");
    TEST_ASSERT_NOT_NULL_MESSAGE(suspend, "the join never returns the park's "
                                          "status, so it does not suspend");
    TEST_ASSERT_TRUE_MESSAGE(
        persisted != NULL && persisted < suspend,
        "the terminate-phase join does not persist locals before "
        "suspending — "
        "the resume would restore stale values over its own progress");

    /* And the BLOCK-scoped drain-join is still emitted at the end of the
     * Domain body, before terminate. It is not an exit-edge join and must
     * not move here: code after the block may not run until the children
     * finish.
     *
     * Match the JOIN form `if (velo_nursery_drain(`, not a bare
     * `velo_nursery_drain(`: the latter first matches the entry-top drain
     * SWEEP, which is unconditional and always precedes terminate, so the
     * ordering assertion below held no matter what. With the bare spelling
     * the whole block drain-park could be deleted from
     * emit_async_domain_block and all 578 cases still passed. */
    const char *block_drain = strstr(body, "if (velo_nursery_drain(");
    TEST_ASSERT_NOT_NULL_MESSAGE(block_drain, "no drain emitted at all");
    TEST_ASSERT_TRUE_MESSAGE(block_drain < term,
                             "the block's own drain-join moved into "
                             "terminate — the Domain block no "
                             "longer joins before the code that follows it");
    free(text);
}

/* THE FENCE IS GONE, and its absence is the design rather than an omission.
 *
 * The old join sat BETWEEN the body's end and the terminate label, so a
 * body falling off its end walked into it and cancelled + drained a second
 * time — hence an unconditional `goto velo__terminate` fencing it off.
 * Moving the join INTO terminate deletes the problem instead of guarding
 * it: the success path is now *supposed* to flow through, and does so
 * harmlessly because the block's own drain-join already ran
 * velo_nursery_fini, which zeroes child_count and outstanding — the cancel
 * loop iterates zero times and the drain returns 0 without parking.
 *
 * That also retires a shape this suite could not pin. The old fence needed
 * a lowerable owner whose body does NOT end in a return, and no gate could
 * produce one (a `-> None` owner declines, a Domain-bearing child is
 * refused by native_spawn_ok, and `main` must return a scalar), so it
 * guarded an unreachable case. Nothing now depends on what the author
 * happened to write.
 */

/* The SELECT fault edge is the second of six, and under the old per-edge
 * design missing one merely moved the leak. It now routes to terminate like
 * every other, so what is worth pinning is that the select-shaped owner
 * gets the same terminate-phase join — not the jump target, which is
 * `velo__terminate` everywhere and would discriminate nothing. */
static void
test_codegen_terminate_join_select_edge(void)
{
    char *text = emit_program_text(
        "\"\"\"m\"\"\"\nimport time\n"
        "task boom(n: int) -> int:\n    \"\"\"d\"\"\"\n"
        "    return 10 // n\n\n"
        "task sleeper(ms: int) -> int:\n    \"\"\"d\"\"\"\n"
        "    time.sleep(ms)\n    return 1\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    mut r: int = 0\n"
        "    with Domain() as g:\n"
        "        s = spawn sleeper(50) inside g\n"
        "        c = spawn boom(0) inside g\n"
        "        select:\n"
        "            case v = await c:\n                r = v\n"
        "            case w = await s:\n                r = w\n"
        "    return r\n");
    TEST_ASSERT_NOT_NULL(text);
    /* Scope to main's body — the child tasks emitted first have their own
     * terminate labels. */
    const char *body = strstr(
        text, "velo_user_main___I___run(velo_task_header_t *velo__self)");
    TEST_ASSERT_NOT_NULL(body);
    const char *term = strstr(body, "\nvelo__terminate:");
    TEST_ASSERT_NOT_NULL(term);
    const char *begin = strstr(term, "VELO_TASK_UNWIND_BEGIN(");
    const char *cancel = begin ? strstr(begin, "velo_nursery_cancel(") : NULL;
    const char *drain = cancel ? strstr(cancel, "velo_nursery_drain(") : NULL;
    TEST_ASSERT_NOT_NULL_MESSAGE(
        drain, "a select-shaped owner has no terminate-phase join");
    /* Edge-specific, and the only assertion here that the plain-await
     * fixture cannot also make: the select fault edge used to need its OWN
     * jump target, and missing it merely relocated the leak. The per-edge
     * label is gone file-wide, so there is no target left to miss. */
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "_faultjoin"),
        "a per-edge fault-join label is back — the join is no longer the "
        "single thing every exit edge reaches");
    free(text);
}

/* THE BEHAVIOUR the terminate-phase join exists for, observed rather than
 * inferred: an externally-cancelled owner CANCELS AND JOINS its children
 * instead of abandoning them.
 *
 * Before the join moved into terminate, the entry dispatch's TERMINATING
 * case reached no join at all — it ran velo_nursery_fini (which unregisters
 * the owner and frees the child-id array, and does NOT cancel) and
 * returned, so the children ran to completion reporting to an owner that no
 * longer existed. This fixture at that emitter takes ~2 s (the children's
 * full sleep) and prints CHILD twice; with the join it takes ~0.05 s and
 * prints neither.
 *
 * `CHILD` is the discriminator, and WHERE it sits is load-bearing: a
 * cancelled child does run its body up to the park, then resumes at its
 * terminate label — so the marker must follow the `sleep`, never precede
 * it. Moving it above would make it fire on both emitters and silently
 * destroy the test.
 *
 * The positive controls matter as much as the discriminator. CHILD-absence
 * is also what "nothing ran at all" looks like — an owner never queued, a
 * fault at entry, two silently failed spawns — so OWNER and KID pin that
 * the program got as far as having children to abandon. NOSIG separately
 * catches a signal that never landed, which would otherwise be blamed on
 * the owner.
 *
 * Known limit, since the name says JOINS: CHILD-absence proves
 * CANCELLATION. A regression that cancelled but skipped the drain would
 * still print no CHILD and would only surface as a use-after-free under a
 * sanitizer this harness does not run. The generated code does park in the
 * drain, so the resume path is exercised — but it is not what the assertion
 * proves.
 *
 * See SIGNAL_DRIVER for why the killer, not `main`, is the seed task. */
static void
test_codegen_signalled_owner_joins_children(void)
{
    /* The child sleeps ~40x the signal delay (VELO_CG_SIGNAL_MS): the
     * signal must land with both children outstanding, and the margin is
     * what keeps this a cancellation test rather than a race. `main` sleeps
     * longer still, so it is parked mid-block when the signal arrives — the
     * exact path the old code mishandled. */
    static const char *const SRC =
        "\"\"\"m\"\"\"\nimport time\n"
        "task kid(ms: int) -> int:\n    \"\"\"d\"\"\"\n"
        "    print(\"KID\")\n"
        "    time.sleep(ms)\n"
        "    print(\"CHILD\")\n"
        "    return 1\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    print(\"OWNER\")\n"
        "    with Domain() as g:\n"
        "        a = spawn kid(2000) inside g\n"
        "        b = spawn kid(2000) inside g\n"
        "        time.sleep(3000)\n"
        "    return 0\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(SRC, strlen(SRC), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    char out[512] = {0};
    codegen_compile_run_driver(prog, SIGNAL_DRIVER, out, sizeof out);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* Positive controls first: without them every assertion below is
     * satisfied by a program that did nothing. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "OWNER"),
                                 "the owner never ran — the killer did not "
                                 "queue it, or it faulted at entry");
    const char *kid = strstr(out, "KID");
    TEST_ASSERT_NOT_NULL_MESSAGE(kid, "no child ever started — the spawns "
                                      "failed, so there was nothing to cancel");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(kid + 1, "KID"),
        "only one child started — the test needs both outstanding at the "
        "signal");
    TEST_ASSERT_NULL_MESSAGE(strstr(out, "NOSIG"),
                             "the cancel signal never landed, so this run "
                             "proves nothing about cleanup");
    /* A genuinely HUNG cleanup does not land here — it wedges popen and is
     * killed by the ctest timeout. This catches a crash or an abort. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(out, "DONE"), "the signalled owner crashed instead of finishing "
                             "its cleanup");

    TEST_ASSERT_NULL_MESSAGE(
        strstr(out, "CHILD"),
        "a cancelled owner ABANDONED its children: they ran to completion "
        "instead of being cancelled by its terminate phase");
}

/* DEC-DC-9 (a), gitea #154 S4: a TERMINATE of the top-level task runs its
 * cancel chain — S2/S3 implemented it for every task kind but nothing in the
 * suite ever TERMINATEd a parked `main`. SIGNAL_DRIVER does, 50 ms in, while
 * `main` sleeps in its block with `kid` outstanding: the block defer, the
 * cancel-join (kid's chain), the task-level defer, in that order. The VM
 * twin is test_lang_debug's kill of the same case. */
static void
test_codegen_signalled_main_runs_its_chain(void)
{
    char *src = velo_case("codegen", "defer_on_cancel_top_level_terminate");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    char out[512] = {0};
    codegen_compile_run_driver(prog, SIGNAL_DRIVER, out, sizeof out);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    TEST_ASSERT_EQUAL_STRING("OWNER\nKID\nmain block defer ran\n"
                             "kid defer ran\nmain top defer ran\nDONE\n",
                             out);
}

/* The same cancellation, but with the owner parked inside a NESTED Domain —
 * the terminate sweep across SEVERAL OPEN SCOPES (#60 slice 4c).
 *
 * Its own fixture because the depth-1 test above cannot reach the code it
 * pins, and neither can any of the three nested-Domain parity cases: those
 * all leave their scopes by an ordinary edge (a fall-through or an escape),
 * which joins every scope on the way out, so NOTHING in the suite arrived
 * at velo__terminate with an inner scope still open. Measured: reducing the
 * terminate sweep to slot 0 (cancel and drain only the outermost, still
 * fini all) left every one of those cases green and was caught by nothing.
 *
 * The signal reaches this owner through velo__nursery[0].owner_id even
 * though it is parked in scope 1: every slot shares ONE acquired
 * registration index (slice 4a plus the #62 refcount), so the driver needs
 * no notion of depth.
 *
 * "CHILD" is the assertion, exactly as above — with the sweep narrowed, the
 * INNER scope's child is never signalled and runs its full sleep to
 * completion, printing it. */
static void
test_codegen_signalled_owner_joins_nested_children(void)
{
    static const char *const SRC =
        "\"\"\"m\"\"\"\nimport time\n"
        "task kid(ms: int) -> int:\n    \"\"\"d\"\"\"\n"
        "    print(\"KID\")\n"
        "    time.sleep(ms)\n"
        "    print(\"CHILD\")\n"
        "    return 1\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    print(\"OWNER\")\n"
        "    with Domain() as g:\n"
        "        a = spawn kid(2000) inside g\n"
        "        with Domain() as h:\n"
        "            b = spawn kid(2000) inside h\n"
        "            time.sleep(3000)\n"
        "    return 0\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(SRC, strlen(SRC), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    char out[512] = {0};
    codegen_compile_run_driver(prog, SIGNAL_DRIVER, out, sizeof out);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    /* Positive controls, same order and for the same reason as the depth-1
     * case: without them every assertion below passes on a program that did
     * nothing. Both children must be outstanding — one per SCOPE here,
     * which is what makes the sweep's breadth observable. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "OWNER"), "the owner never ran");
    const char *kid = strstr(out, "KID");
    TEST_ASSERT_NOT_NULL_MESSAGE(kid, "no child ever started");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(kid + 1, "KID"),
        "only one child started — the test needs one outstanding in EACH "
        "scope at the signal");
    TEST_ASSERT_NULL_MESSAGE(strstr(out, "NOSIG"),
                             "the cancel signal never landed, so this run "
                             "proves nothing about cleanup");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(out, "DONE"),
                                 "the signalled owner crashed instead of "
                                 "finishing its cleanup");

    TEST_ASSERT_NULL_MESSAGE(
        strstr(out, "CHILD"),
        "a cancelled owner abandoned the children of an INNER scope: its "
        "terminate swept only the outermost nursery");
}

/* The owner's ARENA is the give-up edge's strongest case, and it needs its
 * own fixture: the int-only owner above allocates no arena, so an unguarded
 * velo_arena_fini there is unreachable — which is exactly why deleting that
 * guard once left all cases green.
 *
 * A `str` spawn arg is handed to the child as a pointer INTO this arena
 * rather than copied, on the stated ground that "the parent outlives the
 * joined child". On the give-up edge it does not, so the arena must be
 * leaked with the pools. */
static void
test_codegen_terminate_join_guards_the_arena(void)
{
    char *text =
        emit_program_text("\"\"\"m\"\"\"\nimport time\n"
                          "task kid(s: str) -> int:\n    \"\"\"d\"\"\"\n"
                          "    time.sleep(1)\n"
                          "    return len(s)\n\n"
                          "task main() -> int:\n    \"\"\"d\"\"\"\n"
                          "    mut n: int = 0\n"
                          "    msg: str = \"hello\"\n"
                          "    with Domain() as g:\n"
                          "        h = spawn kid(msg) inside g\n"
                          "        n = await h\n"
                          "    return n\n");
    TEST_ASSERT_NOT_NULL(text);
    const char *body = strstr(
        text, "velo_user_main___I___run(velo_task_header_t *velo__self)");
    TEST_ASSERT_NOT_NULL(body);
    const char *arena = strstr(body, "velo_arena_fini(&velo__t->velo__arena);");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        arena, "this fixture no longer emits an owner arena, so it cannot pin "
               "the guard — give it a by-ref spawn arg again");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(body, "if (velo__t->velo__started && velo__joined) {"),
        "the owner's ARENA is freed unguarded — a `str` spawn arg points "
        "into "
        "it precisely because the parent outlives the joined child, which "
        "on "
        "the give-up edge it does not");
    free(text);
}

/* Whether the statement at @p at is the first one of an
 * `if (velo__joined) {` block (the guard line directly above it, modulo
 * indentation). */
static bool
joined_guarded(const char *start, const char *at)
{
    while (at > start && at[-1] == ' ') {
        at--;
    }
    static const char guard[] = "if (velo__joined) {\n";
    const size_t glen = sizeof guard - 1;
    return (size_t)(at - start) > glen && strncmp(at - glen, guard, glen) == 0;
}

/* An owner's socket pool -- its Sockets, the TLS sessions riding them and
 * the ones it keeps for Sockets moved into a spawn (socket.h `tls_kept`) --
 * is reachable by a child handed a TlsConn, and its file pool by a hidden
 * sync-call child borrowing a File; on the give-up edge that child still
 * runs. Both frees are guarded by the velo__joined snapshot, so that edge
 * leaks them, unlinking only the kept sessions (their list head dies with
 * the task struct). This pins the emission; codegen_parity_asan's
 * `tls_giveup_*` deadline run pins the behaviour. */
static void
test_codegen_terminate_join_keeps_socket_pool(void)
{
    char *text =
        emit_program_text("\"\"\"m\"\"\"\n"
                          "task kid(s: Socket) -> int:\n    \"\"\"d\"\"\"\n"
                          "    close(s)\n"
                          "    return 1\n\n"
                          "task main() -> int ! IoError:\n    \"\"\"d\"\"\"\n"
                          "    mut n: int = 0\n"
                          "    f: File = open(\"keeps_pool.tmp\") !\n"
                          "    close(f)\n"
                          "    l: Socket = listen(0) !\n"
                          "    with Domain() as g:\n"
                          "        h = spawn kid(l) inside g\n"
                          "        n = await h\n"
                          "    return n\n");
    TEST_ASSERT_NOT_NULL(text);
    const char *body = strstr(
        text, "velo_user_main___I___run(velo_task_header_t *velo__self)");
    TEST_ASSERT_NOT_NULL(body);
    const char *term = strstr(body, "\nvelo__terminate:");
    TEST_ASSERT_NOT_NULL(term);
    const char *pfree =
        strstr(term, "velo_lang_socket_pool_free(&velo__t->velo__sockets);");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        pfree, "this fixture no longer frees an owner socket pool, so it "
               "cannot pin the guard");
    TEST_ASSERT_TRUE_MESSAGE(
        joined_guarded(term, pfree),
        "the owner frees its socket pool -- closing Sockets and freeing TLS "
        "sessions a live child may still use -- on the give-up edge");
    /* The give-up arm unlinks the kept sessions from the list head that
     * dies with the task struct. */
    static const char els[] = "} else {\n";
    static const char abandon_call[] =
        "velo_lang_socket_pool_abandon_kept(&velo__t->velo__sockets);";
    const char *els_at = strstr(pfree, els);
    const char *call = els_at != NULL ? els_at + strlen(els) +
                                            strspn(els_at + strlen(els), " ")
                                      : NULL;
    TEST_ASSERT_TRUE_MESSAGE(
        call != NULL && strncmp(call, abandon_call, strlen(abandon_call)) == 0,
        "the give-up arm leaves the kept TLS sessions linked on a list head "
        "inside the freed task struct");
    const char *ffree =
        strstr(term, "velo_lang_file_pool_free(&velo__t->velo__files);");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        ffree, "this fixture no longer frees an owner file pool, so it "
               "cannot pin the guard");
    TEST_ASSERT_TRUE_MESSAGE(joined_guarded(term, ffree),
                             "the owner closes its Files under a hidden "
                             "child that may still use one on the give-up "
                             "edge");
    free(text);
}

/* Backlog #55: a recv-LOOP inside a Domain body — an owner draining a
 * channel its children feed. The by-ref twin pins the per-iteration region
 * adopt: the per-binding slot frees the previous iteration's region at each
 * re-adopt, which is what keeps a draining owner's memory flat. */
static void
test_codegen_domain_recv_loop(void)
{
    assert_codegen("native_domain_recv_loop");
}

static void
test_codegen_domain_recv_loop_byref(void)
{
    assert_codegen("native_domain_recv_loop_byref");
}

/* The POOL-FALLBACK path: a sum element consumed by `match` is a binding
 * the region-slot escape gate declines, so each iteration's region is
 * tracked in the task pool and freed at terminate instead of being released
 * at the next adopt. Nothing else in the suite covers that branch. */
static void
test_codegen_domain_recv_loop_pool(void)
{
    assert_codegen("native_domain_recv_loop_pool");
}

/* Slice 3: a park-bearing `match` inside a `with Domain()`.
 * domain_branch_ok had no MATCH arm, so all three of these declined.
 * Compiled AND run: the asymmetric-park case is the state-ceiling pin (a
 * count/emission disagreement aborts on the drift assert in Debug). */
static void
test_codegen_domain_match_await(void)
{
    assert_codegen("native_domain_match_await");
}

static void
test_codegen_domain_match_recv(void)
{
    assert_codegen("native_domain_match_recv");
}

static void
test_codegen_domain_match_asymmetric_parks(void)
{
    assert_codegen("native_domain_match_asymmetric_parks");
}

/* A STANDALONE recv (slice 2): one park, no surrounding loop. Only the
 * recv-LOOP shape lowered before, so a single `v = recv(ch)` declined in an
 * owner, in a child and at a task's top level alike. This is the top-level
 * shape, the one that needs no Domain and so can run in-process; the owner
 * and child shapes await, so they are wired examples (chan_owner_recv,
 * chan_recv_byref). */
static void
test_codegen_chan_recv_standalone(void)
{
    assert_codegen("native_chan_recv_standalone");
}

/* The widening's REACH. The async statement gates refuse a nested send
 * (they all use the strict node_has_async), so the sync path is the sole
 * lowering for sends inside if/while/match/for, from a method, and through
 * *args — none of which the flat call above touches. */
static void
test_codegen_chan_sync_send_nested(void)
{
    assert_codegen("native_chan_sync_send_nested");
}

/* The close/send FLAG SEPARATION (review Blocker): a `close` in a method of
 * a BOUNDED program lowers, because close never parks. Merging the two
 * terms onto one latch-driven flag declined it — a regression the
 * byte-identical examples check could not see (no example pairs a bounded
 * channel with a close in a method). */
static void
test_codegen_chan_close_in_method_bounded(void)
{
    assert_codegen("native_chan_close_in_method_bounded");
}

/* gitea #249: a bare `close(ch)` statement DIRECTLY in a Domain body — the
 * shape #241's `serve_ready` case could only work around with `len()`
 * because `domain_branch_ok` had no arm for it. The owner awaits its
 * producer, closes its own endpoint, then awaits a SIBLING consumer that
 * observes the closed channel by draining exactly what was queued before
 * the close. See stmt_is_chan_close's doc comment (codegen.c) for why the
 * generic native_stmt_ok fallback alone was not enough: it admits a bare
 * close (an ordinary native_expr_ok call) but the node_has_async_or_call
 * check right after it misread the close as an unhandled park. */
static void
test_codegen_domain_bare_close(void)
{
    assert_codegen("native_domain_bare_close");
}

/* The BURIED twin: the same bare `close(ch)` one level deeper, inside an
 * `if` inside the Domain body. domain_branch_ok's `if` arm
 * (native_domain_if_ok) recurses into domain_branch_ok for the branch body,
 * so the fix above covers this shape with no separate arm — this case is
 * the proof of that, not a second mechanism. */
static void
test_codegen_domain_bare_close_in_if(void)
{
    assert_codegen("native_domain_bare_close_in_if");
}

/* gitea #299 item 1: a bare `close(ch)` directly in a recv-LOOP's own TAIL
 * (while_is_recv_loop, codegen_gate_park.c) — a shape the #249 fix above did
 * not reach, because the loop's tail is its own narrow per-statement walk, not
 * domain_branch_ok/async_branch_ok. See the case's own comment
 * (tests/lang_cases/codegen/) for the full mechanism. 10 + 20 = 30. */
static void
test_codegen_recv_loop_tail_bare_close(void)
{
    assert_codegen_value("native_recv_loop_tail_bare_close", 30);
}

/* gitea #453: a recv-FIRST `while` whose tail parks lowers as an ordinary
 * park loop (while_lowers_as_recv_loop, codegen_gate_park.c) — one case per
 * block context; the `match`/`for` one was uncompilable C before (a parking
 * call buried in the recv-loop tail's `if`). Absolute values: see each case. */
static void
test_codegen_recv_first_park_loop(void)
{
    assert_codegen_value("native_recv_first_park_loop", 58);
    assert_codegen_value("native_recv_first_park_loop_if_arm", 7);
    assert_codegen_value("native_recv_first_park_loop_match_for", 13);
    assert_codegen_value("native_recv_first_park_loop_domain", 46);
    assert_codegen_value("native_recv_first_park_loop_method", 112);
    assert_codegen_value("native_recv_first_park_loop_select_arm", 15);
    assert_codegen_value("native_recv_first_return_tail", 6);
    assert_codegen_value("native_recv_first_labelled_escape", 12);
}

/* gitea #238: a Socket crosses a fallible (and a plain) result out of a
 * PARKING callee — a sync call and a spawn's await, the IoError arm, a
 * borrowed argument returned, a result awaited twice, one never read. The
 * MOVE (velo_lang_socket_fulfill_moved / _adopt_moved) is shared by both
 * backends; the server's byte count proves each crossed socket still works,
 * and the ASan gate (codegen_parity_asan) sees a leak or a double close.
 * Absolute values: see each case. */
static void
test_codegen_socket_result_crossing(void)
{
    assert_codegen_value("native_socket_result_sync_call", 111);
    assert_codegen_value("native_socket_result_spawn_await", 2111);
}

/* gitea #464: a sync call to a parking task as a whole `if`/`elif`
 * condition or `return` value — hoisted at the statement's park point. One
 * case per block context; absolute values (see each case). */
static void
test_codegen_hoisted_call_if_return(void)
{
    assert_codegen_value("native_hoisted_call_if_elif_return", 111);
    assert_codegen_value("native_hoisted_call_loop_match_str", 20);
    assert_codegen_value("native_hoisted_call_domain", 22);
    assert_codegen_value("native_hoisted_call_method_fallible", 8);
}

/* gitea #466: an ASYNC fallible main lowers; its OK half is the result
 * (7). The error half's exact stderr line is pinned cross-backend by
 * run_tests.py's entry_err_cases (entry_fallible_async_ioerror.velo). */
static void
test_codegen_async_fallible_main(void)
{
    assert_codegen_value("native_async_fallible_main_ok", 7);
}

/* gitea #467: a plain `serve_ready(...)` call (inside a Domain body, beside
 * its client) lowers — its `Handler` argument is admitted because `serve`
 * only forwards it, through the ASYNC `_serve_loop`, into a per-connection
 * spawn that deep-copies it on both backends. The handler reads its own
 * copy (a `self` method may not mutate it since gitea #802 M3): n=1 on each
 * of two connections, main's `h.seen` stays empty (22). IMPORTS
 * `http`: the loader shape. */
static void
test_codegen_http_serve_plain_call_handler_copy(void)
{
    assert_codegen_loaded_pure("native_http_serve_plain_call_handler_copy");
    assert_case_vm_int("native_http_serve_plain_call_handler_copy", 22);
}

/* gitea #466 x #467: the documented plain-`serve` main
 * (docs/http-server-design.md section 11) EMITS natively. Emit-only — it
 * serves until killed, so it is never run. */
static void
test_codegen_http_serve_plain_main_emits(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "native_http_serve_plain_main_emits", &loaded,
                       &diag),
        diag.msg);
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t cdiag = {0};
    velo_error_code_t rc = velo_lang_codegen_c(loaded.merged, sink, &cdiag);
    fclose(sink);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, cdiag.msg);
    velo_lang_loaded_free(&loaded);
}

/* gitea #474: a whole-statement `!` over a PARKING operand — return / if /
 * bind / bare, over a parking velo task or a fallible park builtin, in every
 * block context (Domain bodies with their error edge included). Absolute
 * values: see each case. */
static void
test_codegen_tryprop_park(void)
{
    assert_codegen_value("native_tryprop_park_return_if_bind", 84);
    assert_codegen_value("native_tryprop_park_socket_ops", 11);
    assert_codegen_value("native_tryprop_park_contexts", 247);
    assert_codegen_value("native_tryprop_return_in_domain", 7);
    /* Every park here genuinely WAITS (review Blocker): the io manifest
     * must declare a `!`-wrapped socket park. 1 + 10 + 100. */
    assert_codegen_value("native_tryprop_park_socket_waits", 111);
}

/* gitea #299 item 2: a bare, DISCARDED `recv(ch)` statement — #249's own
 * note named this a decline with no walker arm anywhere. Six cases below
 * cover every context stmt_is_recv_discard/recv_discard_ok now reach: a
 * spawned child's own top level, a Domain body directly, a by-reference
 * element buried in an `if`, a `match` arm, a `coop while` loop body with
 * no Domain at all, and a recv on an already-closed, drained channel. Each
 * case's own comment (tests/lang_cases/codegen/) explains its
 * exactly-once proof. */
static void
test_codegen_recv_discard_top_level(void)
{
    assert_codegen_value("native_recv_discard_top_level", 99);
}

static void
test_codegen_recv_discard_domain_body(void)
{
    assert_codegen_value("native_recv_discard_domain_body", 99);
}

static void
test_codegen_recv_discard_byref_in_if(void)
{
    assert_codegen_value("native_recv_discard_byref_in_if", 6);
}

static void
test_codegen_recv_discard_in_match(void)
{
    assert_codegen_value("native_recv_discard_in_match", 99);
}

static void
test_codegen_recv_discard_coop_loop(void)
{
    assert_codegen_value("native_recv_discard_coop_loop", 3);
}

/* Both backends must FAULT identically (the same "E" driver marker) rather
 * than agree on a value, so this is a plain assert_codegen, not _value. */
static void
test_codegen_recv_discard_closed_channel(void)
{
    assert_codegen("native_recv_discard_closed_channel");
}

/* The cgrt.h include gate named neither channel latch, so a MINIMAL bounded
 * program emitted velo_cgchan_new_cap undeclared — uncompilable C at HEAD.
 * Compiled and run, the only check that sees it: the examples-native metric
 * asserts emission succeeds, never that the output compiles. */
static void
test_codegen_chan_bounded_minimal(void)
{
    assert_codegen("native_chan_bounded_minimal");
}

/* The DOTTED cross-module form of the send-only widening (`m.push(ch, v)`):
 * the call resolves through callee_task_decl, and a send-only callee in
 * another module must lower as a plain function there too. No lang_cases
 * fixture can import a user module, so this writes the module beside the
 * main file, exactly as test_codegen_sync_call_dotted_module does. */
static void
test_codegen_chan_sync_send_dotted_module(void)
{
    static const char *mod_src = "\"\"\"x\"\"\"\n"
                                 "task push(ch: Chan[int], v: int) -> int:\n"
                                 "    \"\"\"s\"\"\"\n"
                                 "    send(ch, v)\n"
                                 "    return v * 7\n";
    static const char *main_src = "\"\"\"m\"\"\"\n"
                                  "import cssd_modx\n\n"
                                  "task main() -> int:\n"
                                  "    \"\"\"e\"\"\"\n"
                                  "    ch: Chan[int] = Chan()\n"
                                  "    r: int = cssd_modx.push(ch, 6)\n"
                                  "    return r\n";
    FILE *mf = fopen("cssd_modx.velo", "w");
    TEST_ASSERT_NOT_NULL(mf);
    fwrite(mod_src, 1, strlen(mod_src), mf);
    fclose(mf);
    FILE *pf = fopen("cssd_main.velo", "w");
    TEST_ASSERT_NOT_NULL(pf);
    fwrite(main_src, 1, strlen(main_src), pf);
    fclose(pf);
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t lrc =
        velo_lang_load_file("cssd_main.velo", &loaded, NULL);
    remove("cssd_modx.velo");
    remove("cssd_main.velo");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lrc);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck(loaded.merged, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t rc = velo_lang_codegen_c(loaded.merged, sink, NULL);
    fclose(sink);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, rc, "a dotted cross-module send-only call must lower");
    velo_lang_loaded_free(&loaded);
}

/* The BOUNDARY of the nested-send widening (slice 1). emit_async_branch got
 * a live send arm, so a send now lowers as a statement of an if/else arm, a
 * match arm, a loop body or a Domain body. Two neighbouring blocks were NOT
 * widened, and each has its own emitter that would have to grow a send park
 * first — so each must still DECLINE cleanly. Each row type-checks, which
 * is what makes it a genuine CODEGEN decline rather than a parse/type
 * error; all three were also observed running on the VM by hand (42 / 7 /
 * "pick" then 6), which this test does not re-check.
 *
 * Row 1 — recv-then-RESEND in a recv-loop body (backlog #52). That body is
 * gated by while_is_recv_loop and lowered by emit_async_recv_loop, not by
 * the branch walker; the recv park is currently that loop's only resume
 * state.
 *
 * Row 2 — a send inside a `select` arm. Select arms are park-free BY
 * CONTRACT (native_arm_body_ok), and lower_native_select emits them inline;
 * an unbounded send would be harmless there, but admitting the shape
 * without splitting the bounded case would put a park in a block whose
 * contract says it has none.
 *
 * Row 3 — a BY-REF send whose channel is an EXPRESSION, in a bounded
 * program. Under the chan-cap latch a send is a park whose channel
 * expression is emitted four times, so it must be a bare NAME.
 * chan_byref_send_ok lacked that clause (native_expr_ok's scalar-send arm
 * has always had it) and the nested-send widening made it reachable: a
 * side-effecting `pick(b)` ran three extra times — a DIVERGENCE, not a
 * decline (VM `pick / 6`, native `pick / pick / pick / 6`). Review Blocker;
 * this row is its pin. */
/* The FORWARDER shape (#52): a recv AND a send in one resumable loop body.
 * The unbounded form lowers since that slice; the bounded form still
 * declines and is the last row of the declines test below, so the two sit
 * next to each other. */
/* A FALLIBLE Domain owner's `return` escape (#65): its result slot is an
 * error union, so the ok value must be WRAPPED into it. Fenced to a decline
 * until the wrap landed, because the bare assignment did not compile. */
static void
test_codegen_fallible_domain_owner_returns(void)
{
    assert_codegen("native_fallible_domain_owner_returns");

    /* AND the wrap must be the OK arm — a check compiling cannot do.
     * Running the program cannot see a wrong wrap: emitting `.velo__is_err
     * = 1` for the same union type and the same value still produces `1` on
     * both backends, because no native route can INSPECT the union (`r: int
     * ! Bad = await c` is a parse error and `match await c` declines in a
     * Domain body), so the error branch the child then settles through is
     * unobservable. Measured — that mutation passed the parity case above.
     */
    char *src = velo_case("codegen", "native_fallible_domain_owner_returns");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    static char c[65536];
    emit_c_text(prog, c, sizeof c);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(c, ".velo__is_err = 0"),
        "the Domain-escape return wrapped its value into the error union's "
        "ERROR arm (or did not wrap it at all)");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* CALL CHAINS (#47): a sync call to an async task from a task that is
 * itself a spawned child. Three cases because the widening has three axes a
 * single one would not sweep — depth, and a by-ref result crossing at every
 * hop. */
/* The three shapes #47's widening newly admits that the chain cases do NOT
 * cover — all three were review findings, two of them Blockers: an
 * explicitly spawned owner-child, a `-> None` one (whose implicit-end label
 * nothing targeted, so the C did not compile), and a CANCELLED one (which
 * fulfilled a zero instead of breaking its promise — pre-existing, and the
 * widening would have spread it to every chain). */
static void
test_codegen_spawned_child_call_root(void)
{
    assert_codegen("native_spawned_child_call_root");
}

static void
test_codegen_call_root_void_owner_child(void)
{
    assert_codegen("native_call_root_void_owner_child");
}

static void
test_codegen_cancelled_owner_child_breaks(void)
{
    assert_codegen("native_cancelled_owner_child_breaks");
}

static void
test_codegen_fail_escape_joins_and_interleaves_defers(void)
{
    assert_codegen("native_fail_escape_joins_and_interleaves_defers");
}

static void
test_codegen_fail_escape_stays_cancellable(void)
{
    assert_codegen("native_fail_escape_stays_cancellable");
}

static void
test_codegen_runtime_fault_in_domain_does_not_join(void)
{
    assert_codegen("native_runtime_fault_in_domain_does_not_join");
}

static void
test_codegen_fail_escape_runs_errdefers_per_scope(void)
{
    assert_codegen("native_fail_escape_runs_errdefers_per_scope");
}

/* FOUR CASES THAT WERE IN THE CORPUS AND RAN NOWHERE — found by
 * tools/check_cases_registered.sh, which exists because of exactly this.
 * All four pass; they were written and simply never wired, so the coverage
 * they describe has been notional for as long as they have existed. */
static void
test_codegen_bound_byref_spawn_unawaited(void)
{
    assert_codegen("bound_byref_spawn_unawaited");
}

static void
test_codegen_range_value_across_async_park(void)
{
    assert_codegen("range_value_across_async_park");
}

static void
test_codegen_range_value_across_coop_park(void)
{
    assert_codegen("range_value_across_coop_park");
}

static void
test_codegen_spawn_await_byref_in_for_domain(void)
{
    assert_codegen("spawn_await_byref_in_for_domain");
}

static void
test_codegen_task_both_spawned_and_called(void)
{
    assert_codegen("native_task_both_spawned_and_called");
}

static void
test_codegen_sync_task_spawned_only_by_unreachable(void)
{
    assert_codegen("native_sync_task_spawned_only_by_unreachable");
}

static void
test_codegen_allocating_task_both_spawned_and_called(void)
{
    assert_codegen("native_allocating_task_both_spawned_and_called");
}

static void
test_codegen_loop_cond_not_read_when_latched(void)
{
    assert_codegen("native_loop_cond_not_read_when_latched");
}

static void
test_codegen_recv_loop_cond_not_read_when_latched(void)
{
    assert_codegen("native_recv_loop_cond_not_read_when_latched");
}

static void
test_codegen_range_stop_not_read_when_latched(void)
{
    assert_codegen("native_range_stop_not_read_when_latched");
}

static void
test_codegen_coop_range_bound_not_read_when_latched(void)
{
    assert_codegen("native_coop_range_bound_not_read_when_latched");
}

static void
test_codegen_if_cond_not_read_when_latched(void)
{
    assert_codegen("native_if_cond_not_read_when_latched");
}

static void
test_codegen_match_scrutinee_not_read_when_latched(void)
{
    assert_codegen("native_match_scrutinee_not_read_when_latched");
}

static void
test_codegen_recv_back_edge_not_read_when_latched(void)
{
    assert_codegen("native_recv_back_edge_not_read_when_latched");
}

static void
test_codegen_spawn_args_not_read_when_latched(void)
{
    assert_codegen("native_spawn_args_not_read_when_latched");
}

/* gitea #251: an omitted trailing default at a spawn / sync-call-to-async
 * site. See the case's own comment (tests/lang_cases/codegen/) for the
 * mechanism. */
static void
test_codegen_spawn_default_scalar(void)
{
    assert_codegen("native_spawn_default_scalar");
}

static void
test_codegen_synccall_default_scalar(void)
{
    assert_codegen("native_synccall_default_scalar");
}

static void
test_codegen_spawn_kwarg_skips_default(void)
{
    assert_codegen("native_spawn_kwarg_skips_default");
}

static void
test_codegen_spawn_default_str(void)
{
    assert_codegen("native_spawn_default_str");
}

static void
test_codegen_spawn_default_struct(void)
{
    assert_codegen("native_spawn_default_struct");
}

/* gitea #251 review, Blocker B1: a Chan() default with no OTHER channel
 * syntax anywhere in the program -- see the case's own comment for the
 * decl_has_channels latch gap this pins. */
static void
test_codegen_spawn_default_chan_only_use(void)
{
    assert_codegen("native_spawn_default_chan_only_use");
}

/* gitea #278: the same body-only-scan class decl_has_channels was fixed for
 * (#251 review), found in program_uses_struct_set_of / _dict_of by the #278
 * audit -- a Set[<struct>]/Dict[<struct>, V] literal whose only appearance
 * anywhere is a parameter's or a struct field's own default. See each
 * case's own comment. */
static void
test_codegen_struct_set_of_default_param_only_use(void)
{
    assert_codegen("native_struct_set_of_default_param_only_use");
}

static void
test_codegen_struct_set_of_default_field_only_use(void)
{
    assert_codegen("native_struct_set_of_default_field_only_use");
}

static void
test_codegen_struct_dict_of_default_param_only_use(void)
{
    assert_codegen("native_struct_dict_of_default_param_only_use");
}

static void
test_codegen_struct_dict_of_default_field_only_use(void)
{
    assert_codegen("native_struct_dict_of_default_field_only_use");
}

/* gitea #251: a default that names a MODULE-PRIVATE symbol across an import.
 * Cross-module by construction (only a real second module exercises
 * find_task_by_name's mod-scoped lookup and spawn_target_decl's mod_id),
 * so it cannot be a `@case` — the same shape as
 * test_codegen_gen_lazy_module_dotted above, but through `from ... import`
 * rather than a dotted callee: a module-DOTTED spawn TARGET (`spawn
 * m.child() inside d`) is its own separate, pre-existing native-lowering
 * limitation (spawn_target_decl only resolves a bare IDENT callee) that
 * this issue does not touch. The MAIN module declares its own `base_scale`
 * returning a POISON value: if the default were ever lowered in the
 * CALLER's module (the bug bound_arg_mod exists to prevent), the spawn
 * would silently bind the caller's symbol instead and this test would read
 * 100 rather than 5. */
static void
test_codegen_spawn_default_cross_module(void)
{
    static const char *const lib_src =
        "\"\"\"Cross-module spawn-default fixture.\"\"\"\n"
        "task base_scale() -> int:\n"
        "    \"\"\"THIS module's default -- the callee's own.\"\"\"\n"
        "    return 5\n"
        "\n"
        "task child(x: int = base_scale()) -> int:\n"
        "    \"\"\"the default names a symbol private to THIS module.\"\"\"\n"
        "    return x\n";
    static const char *const main_src =
        "\"\"\"Spawn an imported callee, its default omitted. A bare (not "
        "dotted) callee: a module-dotted spawn TARGET is its own separate, "
        "pre-existing native-lowering limitation, unrelated to #251.\"\"\"\n"
        "from velo_spawndef_lib import child\n"
        "\n"
        "task base_scale() -> int:\n"
        "    \"\"\"The POISON twin -- resolving the default here is the "
        "bug.\"\"\"\n"
        "    return 100\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn child() inside d\n"
        "        r = await h\n"
        "    return r\n";

    /* The sibling module the import resolves to, beside main in the cwd. Its
     * name is unique to this binary, so `ctest -j` shares no collision. */
    FILE *lib = fopen("velo_spawndef_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_spawndef", &loaded, &diag);
    (void)remove("velo_spawndef_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "spawn_default_cross_module");
    velo_lang_loaded_free(&loaded);
}

/* gitea #251: a spawn target this fix still declines, NAMED. Widening the
 * arity fence from a bare count-equality to a real bind means a `*args`/
 * `**kwargs` callee can no longer slip through a coincidental count match —
 * it is refused explicitly instead, which --why-not-native can print (the
 * old shape returned a bare `false` with no decline line at all). */
static void
test_codegen_spawn_vararg_target_declines(void)
{
    static const char *const src =
        "\"\"\"m\"\"\"\n"
        "task variadic(*args: int) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return len(args)\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    with Domain() as d:\n"
        "        h = spawn variadic(1, 2, 3) inside d\n"
        "        r: int = await h\n"
        "    return r\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, &diag);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, crc);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "natively compile"),
                                 diag.msg);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* gitea #277 (fixing #251's decline, review Blocker B2): a spawn / sync-
 * call-to-async argument whose own expression contains a nested call with
 * two-or-more effectful arguments (`add(noisy(1), noisy(2))`) now ADMITS
 * and sequences that nested call left-to-right, matching the VM, instead
 * of declining outright -- lower_native_async_spawn_call opens its own
 * arg-sequencing declaration window (cg->arg_seq_active +
 * cg_arg_temp_flush) for exactly the duration it lowers its own arguments,
 * so the ordinary call/ctor sequencer (cg_seq_group, gated on that same
 * flag) now fires for a nested call inside a spawn argument the same way
 * it already does inside an ordinary statement. These four cases are
 * #251's own four decline pins, flipped to admit-and-agree; more shapes
 * (mixed explicit+default, kwargs out of order, a nested struct ctor, a
 * method-call argument) live as `native_eval_order_spawn_arg_*` /
 * `native_eval_order_synccall_arg_*` cases below. */
static void
test_codegen_native_eval_order_spawn_arg_explicit(void)
{
    assert_codegen("native_eval_order_spawn_arg_explicit");
}

static void
test_codegen_native_eval_order_spawn_arg_default(void)
{
    assert_codegen("native_eval_order_spawn_arg_default");
}

static void
test_codegen_native_eval_order_synccall_arg_explicit(void)
{
    assert_codegen("native_eval_order_synccall_arg_explicit");
}

static void
test_codegen_native_eval_order_synccall_arg_default(void)
{
    assert_codegen("native_eval_order_synccall_arg_default");
}

static void
test_codegen_native_eval_order_spawn_arg_mixed_explicit_default(void)
{
    assert_codegen("native_eval_order_spawn_arg_mixed_explicit_default");
}

static void
test_codegen_native_eval_order_spawn_arg_kwargs_out_of_order(void)
{
    assert_codegen("native_eval_order_spawn_arg_kwargs_out_of_order");
}

static void
test_codegen_native_eval_order_spawn_arg_nested_ctor(void)
{
    assert_codegen("native_eval_order_spawn_arg_nested_ctor");
}

static void
test_codegen_native_eval_order_spawn_arg_method_call(void)
{
    assert_codegen("native_eval_order_spawn_arg_method_call");
}

static void
test_codegen_native_eval_order_synccall_arg_protocol_dispatch(void)
{
    assert_codegen("native_eval_order_synccall_arg_protocol_dispatch");
}

static void
test_codegen_domain_deadline_not_read_when_latched(void)
{
    assert_codegen("native_domain_deadline_not_read_when_latched");
}

static void
test_codegen_gen_while_cond_not_read_when_latched(void)
{
    assert_codegen("native_gen_while_cond_not_read_when_latched");
}

static void
test_codegen_gen_if_cond_not_read_when_latched(void)
{
    assert_codegen("native_gen_if_cond_not_read_when_latched");
}

static void
test_codegen_gen_range_start_not_read_when_latched(void)
{
    assert_codegen("native_gen_range_start_not_read_when_latched");
}

static void
test_codegen_gen_yield_value_not_read_when_latched(void)
{
    assert_codegen("native_gen_yield_value_not_read_when_latched");
}

static void
test_codegen_gen_nested_ctor_not_read_when_latched(void)
{
    assert_codegen("native_gen_nested_ctor_not_read_when_latched");
}

static void
test_codegen_call_chain(void)
{
    assert_codegen("native_call_chain");
}

static void
test_codegen_call_chain_deep(void)
{
    assert_codegen("native_call_chain_deep");
}

static void
test_codegen_call_chain_byref(void)
{
    assert_codegen("native_call_chain_byref");
}

/* gitea #260: task_is_async_eff used to spend a fixed call-graph DEPTH
 * BUDGET (VELO_CG_ASYNC_CALL_DEPTH = 8), and an entry-level check on a
 * callee (a fresh budget) could disagree with the SAME callee reached one
 * hop into the enclosing task's own classification (a budget one unit
 * stingier, since reaching it already cost a hop) — the gate admitted a
 * statement as an async user call while the enclosing task classified
 * itself SYNC, and the sync emitter wrote a plain call to a symbol that
 * exists only as `_run` (`implicit declaration of function
 * 'velo_user_f1260'`), with `velo --emit-c` exiting 0. Reproduced at HEAD:
 * a 9-hop direct chain (main -> f1 -> ... -> f8 -> g, "n=8" in the issue's
 * own naming) broke; tools/parity.sh reported exit 4 (GENERATED C DID NOT
 * COMPILE). The fix replaces the whole depth-budget family with an O(1)
 * whole-program reachability closure (cg_async_eff_build), so both chains —
 * squarely at and one past the old n=8 boundary — lower natively now
 * instead of silently declining.
 *
 * n=12/n=20 (gitea #274) ARE PINNED, below: the classifier itself was always
 * correct at any depth (confirmed by hand at the time: `tools/parity.sh` on
 * a standalone n=12 probe eventually reported PARITY ok), but doing so
 * uncovered a SEPARATE, PRE-EXISTING exponential blowup in
 * `task_is_native`'s own uncached call-graph recursion (unrelated to
 * task_is_async_eff — every level's gate re-derived its whole downstream
 * chain's nativeness from scratch, with no memoization) — MEASURED
 * wall-clock for `--emit-c` alone at the time: n=8 1.8s, n=9 6.8s, n=10/11
 * each exceeded a 20s cap without finishing. That defect is now fixed
 * (`task_inst_is_native`'s memo, `cg->spawn_graph->native_verdict`): the
 * SAME two chains now build in well under a second each, and n=50 (a chain
 * over 6x either pinned length) is sub-40ms — see that function's own doc
 * comment for the fix and the soundness argument, and the commit message for
 * the full before/after table. n=8/n=9 stay pinned here unchanged (their
 * combined `tools/parity.sh` wall-clock is now under a second total, down
 * from the 3.7s + 13.8s this comment used to cite). */
static void
test_codegen_async_call_chain_n8(void)
{
    assert_codegen("native_async_call_chain_n8");
    assert_case_vm_int("native_async_call_chain_n8", 16);
}

static void
test_codegen_async_call_chain_n9(void)
{
    assert_codegen("native_async_call_chain_n9");
    assert_case_vm_int("native_async_call_chain_n9", 17);
}

/* gitea #274's own pins: n=12 and n=20 are exactly the depths the issue asks
 * for — past the n=8/n=9 pair above (which #260 already pinned) and past the
 * n=10/n=11 pair that used to exceed a 20s cap without finishing at all.
 * Without task_inst_is_native's memo these would not merely be slow, they
 * would not complete inside any test-suite-sized timeout: the blowup is
 * ~4x PER ADDED HOP (466030 gate calls at n=8 vs 1864131 at n=9, MEASURED
 * pre-fix), so n=20 is roughly 4^11 times the n=9 cost. With the memo both
 * build in well under a second. */
static void
test_codegen_async_call_chain_n12(void)
{
    assert_codegen("native_async_call_chain_n12");
    assert_case_vm_int("native_async_call_chain_n12", 20);
}

static void
test_codegen_async_call_chain_n20(void)
{
    assert_codegen("native_async_call_chain_n20");
    assert_case_vm_int("native_async_call_chain_n20", 28);
}

/* gitea #274's WIDE/FAN pin: many independent top-level tasks
 * (caller1..caller30) all sync-call the SAME shared 9-hop async helper
 * chain. Without the memo, program_is_native's own top-level loop re-derives
 * the shared chain's whole nativeness once per caller — not merely slow
 * along one axis (chain depth) but along BOTH axes at once (depth x fan-out)
 * — exactly the shape the issue asks a memo to collapse: MEASURED, this
 * program gates in 259 task_inst_is_native calls total (n=8/n=9's own
 * single-chain counts were 466030/1864131), i.e. adding 30 independent
 * callers of an already-shared chain costs the memo roughly one cache read
 * per caller, not another multiplicative factor. */
static void
test_codegen_async_call_fan_wide(void)
{
    assert_codegen("native_async_call_fan_wide");
    assert_case_vm_int("native_async_call_fan_wide", 975);
}

/* gitea #260's SECOND asymmetry: node_is_proto_async_dispatch threaded
 * `depth - 1` through a PROTOCOL DISPATCH call (one unit stingier than a
 * fresh entry check, same defect as the direct-call arm above), so an
 * implementation whose OWN park was k=7 (or 8) plain-call hops behind the
 * dispatch site classified the ENCLOSING task SYNC while the dispatch was
 * still admitted as an async user call. S260Step.step's body is 7 hops from
 * the park through pk1_260..pk7_260; the reachability closure has no such
 * band to fall outside of. TEETH-CHECKED (a scratch copy with codegen.c/
 * codegen_internal.h reverted to HEAD reproduces `implicit declaration of
 * function 'velo_user_dispatch260'`, tools/parity.sh exit 4) — dispatched
 * through a WRAPPING task (dispatch260) that constructs its own S260Step
 * rather than receiving the protocol value as a parameter; see the corpus
 * case's own docstring for why neither a bare direct-from-main dispatch nor
 * a protocol-typed wrapper parameter reproduces this specific defect. */
static void
test_codegen_proto_dispatch_impl_chain_k7(void)
{
    assert_codegen("native_proto_dispatch_impl_chain_k7");
    assert_case_vm_int("native_proto_dispatch_impl_chain_k7", 10);
}

/* gitea #260 item 4: a genuine STATIC cycle in the call graph (f260cyc calls
 * g260cyc, which calls back into f260cyc) through a call that eventually
 * parks. The task_is_async_eff CLASSIFIER must TERMINATE on it —
 * cg_async_eff_build's closure visits each declaration once, so there is
 * nothing here for it to loop on, and both tasks correctly classify
 * effectively async. The program used to decline through task_is_native's
 * separate cycle guard; since gitea #207 S2 that guard admits the cycle, so
 * the case is an absolute-value pin (8) — the #260 teeth (neither hang nor
 * crash) are unchanged; see the corpus case's own docstring. */
static void
test_codegen_async_mutual_recursion_cycle(void)
{
    assert_codegen_value("native_async_mutual_recursion_cycle", 8);
}

static void
test_codegen_recv_forwarder(void)
{
    assert_codegen("native_recv_forwarder");
}

/* The same shape SPAWNED — a different call site into while_is_recv_loop
 * (the async-block gate rather than the Domain-body one), and the form
 * #52's entry describes. */
static void
test_codegen_recv_forwarder_spawned(void)
{
    assert_codegen("native_recv_forwarder_spawned");
}

/* A BY-REF element through the same tail: the region+envelope build inside
 * a resumable loop, first reachable with this widening. */
static void
test_codegen_recv_forwarder_byref(void)
{
    assert_codegen("native_recv_forwarder_byref");
}

/* FORMERLY THE DECLINE FENCE that bounded that widening: a send inside a
 * METHOD of a BOUNDED program. Its premise — a method body is always
 * sync-emitted, so a bounded send would lower to the never-blocking raw
 * send (VM 0, native 1 at the time) — ended with #46 (an async method's
 * bounded send parks like any other); the decline it still pinned came
 * only from the `return b.push(ch)` position, which gitea #464 hoists.
 * GRADUATED to a drained parity case where the backpressure is observable:
 * push's second send parks until the reader takes the first.
 *
 * (Its OTHER former row — a plain task both SPAWNED and CALLED — graduated
 * long ago, backlog #53: native_task_both_spawned_and_called.) */
static void
test_codegen_method_bounded_send_parks(void)
{
    assert_codegen_value("native_method_return_hoist_bounded_send", 114);
}

static void
test_codegen_chan_close_emission(void)
{
    /* Close-containing: the close lowers, sends are checked, and the recv
     * park gains the closed-and-drained fault before parking. */
    char *text = emit_program_text("\"\"\"m\"\"\"\n"
                                   "task main() -> int:\n"
                                   "    \"\"\"d\"\"\"\n"
                                   "    ch: Chan[int] = Chan()\n"
                                   "    send(ch, 1)\n"
                                   "    send(ch, 2)\n"
                                   "    close(ch)\n"
                                   "    total: int = 0\n"
                                   "    i: int = 0\n"
                                   "    while i < 2:\n"
                                   "        total += recv(ch)\n"
                                   "        i += 1\n"
                                   "    return total\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "velo_cgchan_close("),
                                 "close(ch) must lower to velo_cgchan_close");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "velo_cgchan_send_checked("),
        "a close-containing program's sends must be close-aware");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "velo_chan_send_raw("),
        "no bare SCALAR send may survive in a close-containing program "
        "(a by-ref send keeps send_raw inside its own is_closed guard)");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "velo_chan_is_closed("),
        "the recv park must check closed-and-drained before parking");
    free(text);

    /* Close-FREE: the exact previous emission — bare sends, no close-aware
     * form anywhere (the byte-identical invariant's grep half). */
    text = emit_program_text("\"\"\"m\"\"\"\n"
                             "task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    ch: Chan[int] = Chan()\n"
                             "    send(ch, 1)\n"
                             "    total: int = 0\n"
                             "    i: int = 0\n"
                             "    while i < 1:\n"
                             "        total += recv(ch)\n"
                             "        i += 1\n"
                             "    return total\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "velo_chan_send_raw("),
                                 "a close-free program keeps the bare send");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_cgchan_send_checked("),
                             "no close-aware send in a close-free program");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "velo_chan_is_closed("),
        "no closed check in a close-free program's recv park");
    free(text);

    /* File/Socket close is untouched by the chan forms (the shared-name
     * trap: close is ALSO the native-table File/Socket close). */
    text = emit_program_text("\"\"\"m\"\"\"\n"
                             "task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    f = stdin()\n"
                             "    close(f)\n"
                             "    return 0\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "velo_cg_close_file("),
        "close(File) must keep its native-table lowering");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_cgchan_close("),
                             "close(File) must not route to the chan close");
    free(text);

    /* The RECYCLE-at-close census: a close that is the LAST mention of a
     * never-spawned channel recycles the cell on the spot; a close with a
     * later mention (the send-after-close fault program) must NOT — the
     * freed cell would be read. (The census's loop shape — a per-iteration
     * mint — is unreachable natively until backlog #50 lands; these two pin
     * the reachable straight-line halves.) */
    text = emit_program_text("\"\"\"m\"\"\"\n"
                             "task main() -> int:\n"
                             "    \"\"\"close is the last mention\"\"\"\n"
                             "    ch: Chan[int] = Chan()\n"
                             "    send(ch, 1)\n"
                             "    close(ch)\n"
                             "    return 0\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "velo_cgchan_close_recycle("),
                                 "a last-mention close must recycle its cell");
    free(text);
    text = emit_program_text(
        "\"\"\"m\"\"\"\n"
        "task main() -> int:\n"
        "    \"\"\"a send FOLLOWS the close (the fault path)\"\"\"\n"
        "    ch: Chan[int] = Chan()\n"
        "    close(ch)\n"
        "    send(ch, 1)\n"
        "    return 0\n");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "velo_cgchan_close_recycle("),
        "a close with a LATER mention must not recycle (freed-cell read)");
    free(text);

    /* Review Blockers: the ALIAS carrier and the NON-OWNER (param) close
     * escaped the first census — the position whitelist and the same-list
     * mint (ownership) rules must refuse both. */
    text = emit_program_text(
        "\"\"\"m\"\"\"\n"
        "task main() -> int:\n"
        "    \"\"\"the alias carries the cell past the recycle\"\"\"\n"
        "    ch: Chan[int] = Chan()\n"
        "    ch2: Chan[int] = ch\n"
        "    close(ch)\n"
        "    send(ch2, 1)\n"
        "    return 0\n");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_cgchan_close_recycle("),
                             "an ALIASED channel's close must not recycle "
                             "(UAF through the copy)");
    free(text);
    text = emit_program_text(
        "\"\"\"m\"\"\"\n"
        "task worker(c: Chan[int]) -> int:\n"
        "    \"\"\"closes a PARAM channel (not the owner)\"\"\"\n"
        "    close(c)\n"
        "    return 1\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    ch: Chan[int] = Chan()\n"
        "    mut r: int = 0\n"
        "    with Domain() as g:\n"
        "        f = spawn worker(ch) inside g\n"
        "        r = await f\n"
        "    return r\n");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "velo_cgchan_close_recycle("),
        "a NON-OWNER close (a param channel) must not recycle — the cell "
        "lives in the parent's pool and velo__chans is not even in scope");
    free(text);

    /* The SHADOW axis (review Blocker): a USER task named close taking a
     * Chan must not route to the builtin — the checker's aux resolved the
     * shadow, and node_is_chan_close honours it. The program DECLINES
     * natively today (as at HEAD — the VM runs it to 9); if some future
     * slice makes it lower, the grep half below keeps the miscompile out.
     */
    {
        static const char *shadow_src =
            "\"\"\"m\"\"\"\n"
            "task close(ch: Chan[int]) -> None:\n"
            "    \"\"\"a user close that does not close\"\"\"\n"
            "    pass\n"
            "task main() -> int:\n"
            "    \"\"\"4 + 5 = 9\"\"\"\n"
            "    ch: Chan[int] = Chan()\n"
            "    send(ch, 4)\n"
            "    close(ch)\n"
            "    send(ch, 5)\n"
            "    total: int = 0\n"
            "    i: int = 0\n"
            "    while i < 2:\n"
            "        total += recv(ch)\n"
            "        i += 1\n"
            "    return total\n";
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(shadow_src, strlen(shadow_src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        if (crc == VELO_SUCCESS) {
            /* If it ever lowers, the user call must survive as a call. */
            long sz = ftell(sink);
            TEST_ASSERT_TRUE(sz > 0); /* also keeps the malloc below nonzero
                                       * (the analyzer flags a 0-byte alloc) */
            (void)fseek(sink, 0, SEEK_SET);
            char *sh = malloc((size_t)sz + 1);
            TEST_ASSERT_NOT_NULL(sh);
            TEST_ASSERT_EQUAL_size_t((size_t)sz,
                                     fread(sh, 1, (size_t)sz, sink));
            sh[sz] = '\0';
            TEST_ASSERT_NULL_MESSAGE(
                strstr(sh, "velo_cgchan_close("),
                "a shadowing user close must never route to the builtin");
            free(sh);
        }
        fclose(sink);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

static void
test_codegen_tier2_comparisons(void)
{
    assert_codegen("native_tier2_comparisons");
}

/* The DOTTED cross-module sync-call-to-async shape (`modx.slow(3)`): the
 * name-based call recognizer once missed it, so the callee's struct/run
 * were never emitted and the C failed to compile (review Blocker). No
 * lang_cases fixture can import a user module (the loader helper writes one
 * temp file), so this writes the module beside the main temp file itself
 * and asserts the loaded program EMITS — the parity harness cannot run
 * imports, but the emit + the in-file compile of every other pin cover the
 * lowering. */
static void
test_codegen_sync_call_dotted_module(void)
{
    static const char *mod_src = "\"\"\"x\"\"\"\nimport time\n"
                                 "task slow(n: int) -> int:\n"
                                 "    \"\"\"s\"\"\"\n"
                                 "    time.sleep(1)\n"
                                 "    return n * 7\n";
    static const char *main_src = "\"\"\"m\"\"\"\n"
                                  "import scda_modx\n\n"
                                  "task main() -> int:\n"
                                  "    \"\"\"e\"\"\"\n"
                                  "    r: int = scda_modx.slow(3)\n"
                                  "    return r\n";
    FILE *mf = fopen("scda_modx.velo", "w");
    TEST_ASSERT_NOT_NULL(mf);
    fwrite(mod_src, 1, strlen(mod_src), mf);
    fclose(mf);
    FILE *pf = fopen("scda_main.velo", "w");
    TEST_ASSERT_NOT_NULL(pf);
    fwrite(main_src, 1, strlen(main_src), pf);
    fclose(pf);
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t lrc =
        velo_lang_load_file("scda_main.velo", &loaded, NULL);
    remove("scda_modx.velo");
    remove("scda_main.velo");
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, lrc);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck(loaded.merged, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t rc = velo_lang_codegen_c(loaded.merged, sink, NULL);
    fclose(sink);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, rc,
        "the dotted cross-module sync-call-to-async shape must lower");
    velo_lang_loaded_free(&loaded);
}

/* (A `-> None` implicit owner WAS unreachable when this was written — a
 * spawned caller was the chain shape, which declined. Backlog #47's
 * widening expired that, and the shape it let in emitted an implicit-end
 * label nothing targeted: uncompilable C. It is now reachable, fixed by a
 * fall-through goto, and pinned by native_call_root_void_owner_child. Kept
 * as written plus this note, because "unreachable this slice" is a claim
 * with an expiry date and nothing re-checks it when the slice that expires
 * it lands.) */
/* The sync-call-to-async DECLINE fences: each shape must refuse the direct
 * velo_lang_codegen_c path cleanly (the VM runs them all — the
 * honest-decline posture; widenings are follow-ups). Order: a mutable
 * (list) arg — spawn's deep copy would diverge from the VM's
 * shared-reference call; a nested-expression call (the RETURN-root row
 * graduated with gitea #464 — see where it stood). (The call CHAIN row moved
 * out — see the note where it stood.) */
static void
test_codegen_sync_call_to_async_declines(void)
{
    static const char *srcs[] = {
        /* The List[int]-ARGUMENT row that used to live HERE now LOWERS for
         * a READ-ONLY callee (gitea #329, the crossing table's first
         * widening past #314 S2): `f(xs: List[int])` only reads `xs` via
         * `len`, and the sync-call-to-async argument fence no longer
         * categorically declines a List/Set/Dict argument -- it admits via
         * COPY (the ordinary container deep-copy, byref_copy_kind), gated
         * on REQ_READ_ONLY, the SAME proof a struct/sum-protocol
         * argument already stands on (param_is_read_only). (An
         * UNCONDITIONAL BORROW was the first draft and was REJECTED by a
         * measured ASan finding -- codegen_cross.c's cross_sync_async_arg,
         * CG_CROSS_CONTAINER cell, carries the full argument.) It moved to
         * the positive pins (tests/lang_cases/codegen/):
         * `native_http_chunked_writer_trio` (restored, the original #196
         * trio this fence had demoted to VM-only), `native_sync_call_
         * container_arg_read_admitted` and `native_sync_call_container_arg_
         * forward_spawn_admitted` (read-only and forward-into-a-further-
         * spawn both clear REQ_READ_ONLY). A MUTATING callee
         * (`borrow_container_arg_write`, the #329 census pin) borrows in the
         * caller's frame since gitea #967 S2; a struct-keyed Dict argument
         * still refuses through this fence -- no dedicated
         * row here, since it is the identical funnel the pre-#329 List/Set/
         * Dict row used to exercise.
         *
         * The RETURN-ROOT row (`return slow(7)`) that stood here GRADUATED
         * with gitea #464: a whole `return` value (and a whole `if`
         * condition) is now a hoisted root position (hoisted_async_call_ok),
         * pinned by the native_hoisted_call_* parity cases. The
         * nested-expression row that followed it graduated with gitea #310
         * (42_park_hoist.velo). */
        /* The call CHAIN row lived HERE and now LOWERS (backlog #47): its
         * fence's premise — "the callee would be a spawned task that itself
         * spawns, the nested-nursery rule" — expired when #60 slice 3 made
         * owner-ness and child-ness independent axes. It moved to three
         * parity cases (native_call_chain / _deep / _byref), which is where
         * a shape that graduates from declining to lowering belongs: the
         * suite that compiles and RUNS it. What still declines here is an
         * EXPLICIT spawn at a child's top level, a different shape. */
        /* FOUR CONTAINER rows lived here and now LOWER (CPLX-LOOP-ROOT):
         * a call root nested in a top-level if, a while body, a
         * Domain-body if and a Domain-body while. Their fence's premise —
         * "the emitters route a nested call through the SYNC path" —
         * expired when every dispatch/count/gate site moved to the one
         * keying predicate node_has_async_or_call. They moved to the
         * system fixtures that compile and RUN them
         * (extern_complex_callee_loop / _branch / _loop_domain and pq's
         * own drain-loop rt leg), which is where a graduating shape
         * belongs. What still declines below is the ARG fence (by-ref
         * list) and the root-beside-a-Domain mix.
         *
         * The OMITTED-DEFAULT-ARG row that used to live here (`slow(n: int,
         * k: int = 5)` called as `slow(3)` — "VM 15 native 0 before the
         * arity fence") also GRADUATED, by gitea #251's fix: the arity fence
         * is now velo_ast_bind_call itself, which fills the omitted trailing
         * default exactly as an ordinary call's binding does. It moved to
         * the positive pin native_synccall_default_scalar
         * (tests/lang_cases/codegen/) — a graduating shape belongs in
         * the suite that compiles and RUNS it, same as the container rows
         * above. What still declines is a callee that takes *args or **kwargs
         * (test_codegen_spawn_vararg_target_declines mirrors the analogous
         * spawn-target row). */
        /* The REBINDING row (a name bound at TWO ctypes in an eff-async
         * body, `x = 1` / `x = "s"` in the arms of an if) lived here and now
         * LOWERS (gitea #782: the async frame keeps a member per (name,
         * identity)); it moved to the parity case
         * retype_async_synccall_if_arms (tests/lang_cases/codegen/
         * 33_retype_frame.velo). */
        NULL, /* ends the table: an empty initializer is not ISO C11 */
    };
    for (size_t i = 0; srcs[i] != NULL; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(srcs[i], strlen(srcs[i]), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t rc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(
            VELO_SUCCESS, rc, "a fenced sync-call-to-async shape must decline");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

static void
test_codegen_tuple_container_field(void)
{
    assert_codegen("native_tuple_container_field");
}

/* The 256-byte exhaustive pin on the native case/space tables: explicit
 * expectations, so it has teeth a locale-dependent differential cannot (the
 * <ctype.h> versions agree byte-for-byte under the "C" locale, so a parity
 * run alone cannot catch a regression to them). */
static void
test_codegen_cp_tables_exhaustive(void)
{
    for (int b = 0; b < 256; b++) {
        unsigned char c = (unsigned char)b;
        char up = (char)c;
        if (c >= 'a' && c <= 'z') {
            up = (char)(c - 32);
        }
        char lo = (char)c;
        if (c >= 'A' && c <= 'Z') {
            lo = (char)(c + 32);
        }
        bool sp = c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
                  c == '\v' || c == '\f';
        TEST_ASSERT_EQUAL_INT8(up, velo_cg_cp_to_upper(c));
        TEST_ASSERT_EQUAL_INT8(lo, velo_cg_cp_to_lower(c));
        TEST_ASSERT_EQUAL_INT(sp, velo_cg_cp_space(c));
    }
}

static void
test_codegen_tuple_unpack_shapes(void)
{
    assert_codegen("native_tuple_unpack_shapes");
}

/* The old slice fence, FLIPPED by the tuple-fields slice: a tuple STRUCT
 * FIELD now lowers (the typedef collection walks field annotations and the
 * shapes are emitted before the struct defs). This asserts the direct
 * velo_lang_codegen_c path succeeds — the parity case native_tuple_field
 * compiles AND runs the C (and chan_byref_tuple has long pinned the channel
 * element the old comment wrongly called checker-rejected). */

static void
test_codegen_tuple_field_compiles(void)
{
    static const char *field_src = "\"\"\"m\"\"\"\n"
                                   "struct H:\n    t: Tuple[int, str]\n"
                                   "task main() -> int:\n"
                                   "    \"\"\"d\"\"\"\n"
                                   "    h = H((1, \"a\"))\n"
                                   "    return h.t[0]\n";
    velo_token_list_t ftoks;
    velo_ast_node_t *fprog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(field_src, strlen(field_src), &ftoks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&ftoks, &fprog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(fprog, NULL));
    FILE *fsink = tmpfile();
    TEST_ASSERT_NOT_NULL(fsink);
    velo_error_code_t fcrc = velo_lang_codegen_c(fprog, fsink, NULL);
    fclose(fsink);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, fcrc,
        "a tuple struct field lowers natively since the field-aware "
        "collection walk");
    velo_ast_free(fprog);
    velo_token_list_destroy(&ftoks);
}

/* FORMERLY THE METHODS-TERM DECLINE FENCE (backlog #46): an async construct
 * in a struct METHOD — coop while/for, sleep, a recv loop, a socket park, a
 * Domain — called as `return P(..).m()`, had to decline because method
 * bodies went through the sync emitter only (two shapes SEGFAULTED the
 * compiler, two dropped cooperation silently). #46 itself ended that premise
 * (an async method lowers through the async emitters), and since then every
 * row was held only by the RETURN position of the call — which gitea #464
 * hoists. GRADUATED: the five that terminate are compiled, run and diffed
 * against the VM here, with absolute values; the socket-park row accepts on
 * a path nobody connects to, so it would hang both backends and is not run. */
static void
test_codegen_method_return_hoist(void)
{
    assert_codegen_value("native_method_return_hoist_coop_while", 3);
    assert_codegen_value("native_method_return_hoist_coop_for", 3);
    assert_codegen_value("native_method_return_hoist_sleep", 7);
    assert_codegen_value("native_method_return_hoist_recv_loop", 9);
    assert_codegen_value("native_method_return_hoist_domain", 7);
}

/* The async blanket's consolidated regression pin: one async program
 * with ALL FOUR once-blanket terms (sum + protocol + lambda +
 * task-value) — each was closed by its own census arc; this holds the
 * set so the blanket cannot silently return. */
static void
test_codegen_async_blanket_all_clear(void)
{
    assert_codegen("async_blanket_all_clear");
}
/* The last boxing-== items (the 0.1.0 checklist): float containers
 * compare per-element DOUBLES (IEEE — the VM is the spec; a slot/bit
 * compare diverges on -0.0 and NaN, which the exact values pin), and
 * same-sum == is reference identity (the __eq__ dunder never fires
 * through a sum — the direct-struct leg in the same case proves the
 * dunder IS live, isolating the sum semantics). */
static void
test_codegen_boxing_eq_closed(void)
{
    assert_codegen("float_container_eq");
    assert_codegen("sum_ident_eq");
}
/* The regression pin for the two threading Blockers of the fallible-
 * sockets review: a socket op in a struct METHOD (program_has_sockets
 * must walk method bodies — the eu wrapper was emitted with no pool
 * behind it) beside a called function VALUE (the CT_FUNC call arm must
 * pass velo__sockets — the closure typedef declares it). Park-free and
 * port-free, so it cannot collide or flake; a future refactor of the
 * threading set breaks this case's C compile. */
static void
test_codegen_sock_method_and_closure_threading(void)
{
    assert_codegen("sock_method_and_closure_threading");
}
/* Raw-stream socket I/O (gitea #55 slice S1): sock_read/sock_write beside
 * the framed sock_recv/sock_send above. The GET-prefix round trip is G1's
 * own teeth: the first four bytes of an HTTP request line ("GET ") are
 * exactly what a length-prefixed framed reader would misread as a huge
 * length, so a regression that routed sock_read back through the framed
 * path fails this case loudly rather than merely reading slowly. */
static void
test_codegen_raw_socket_get_prefix_round_trip(void)
{
    assert_codegen("raw_socket_get_prefix_round_trip");
}
/* A raw read's `max` bounds ONE call, never a whole message: the server
 * must loop and accumulate, pinning that sock_read returns only what is
 * currently available (never blocks for more than `max`, never waits for
 * a full message). */
static void
test_codegen_raw_socket_partial_read_loop(void)
{
    assert_codegen("raw_socket_partial_read_loop");
}
/* A clean peer close: sock_read returns an EMPTY str as SUCCESS, not an
 * IoError -- the EOF convention. */
static void
test_codegen_raw_socket_clean_eof(void)
{
    assert_codegen("raw_socket_clean_eof");
}
/* A genuine peer failure (the peer closed, then a write to the dead
 * connection fails) comes back as the EXPECTED half of `int ! IoError` --
 * a checked VALUE, unlike sock_send/sock_recv/accept's fault-only
 * contract (docs/lang/error-model.md). */
static void
test_codegen_raw_socket_write_after_peer_close_ioerror(void)
{
    assert_codegen("raw_socket_write_after_peer_close_ioerror");
}
/* A closed Socket (our OWN close(), not the peer's) still FAULTS on a raw
 * write, matching sock_send's own fd-validity posture -- never an IoError
 * value. A backend that wrapped it as a value would diverge from the
 * fault outcome here. */
static void
test_codegen_raw_socket_closed_arg_faults_native(void)
{
    assert_codegen("raw_socket_closed_arg_faults_native");
}
/* The eu-match gate decline from the async-eu review: a literal FIELD
 * sub-pattern is admitted by the any-gate but tested by NEITHER eu arm
 * emitter (the arm would match every instance of the variant — VM 2 /
 * native 1, measured). It must DECLINE; the VM stays the correct oracle.
 * (Its twin, two GENERATOR-body arms capturing ONE name at DIFFERENT
 * ctypes, lowers since gitea #782 -- see the row comment below.) */
static void
test_codegen_eu_match_gate_declines(void)
{
    static const char *srcs[] = {
        /* literal field sub-pattern */
        "\"\"\"m\"\"\"\n"
        "error struct E:\n    n: int\n    m: int\n"
        "task g() -> int ! E:\n    \"\"\"d\"\"\"\n    fail E(1, 5)\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    match g():\n"
        "        case E(0, m):\n            return 1\n"
        "        case E(n, m):\n            return 2\n"
        "        case v:\n            return v\n",
        /* The COLLIDING-CAPTURE row (two arms of a GENERATOR-body match
         * capturing one name at different ctypes) lived here and now
         * LOWERS (gitea #782: the step struct keeps a member per (name,
         * identity)); it moved to the parity case retype_gen_eu_two_errors
         * (tests/lang_cases/codegen/33_retype_frame.velo), the suite that
         * compiles and RUNS a graduating shape. */
    };
    for (size_t i = 0; i < sizeof srcs / sizeof srcs[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(srcs[i], strlen(srcs[i]), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(
            VELO_SUCCESS, crc, "a literal eu field sub-pattern must decline");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}
/* The other half of the expected/bug split natively: a bad MODE faults on
 * BOTH backends (each prints the fault outcome "E", so a native backend
 * that wrapped it as an IoError value would diff against the VM). The
 * absolute fault rc is pinned by test_vm_open_bad_mode_faults. */
static void
test_codegen_open_bad_mode_faults(void)
{
    assert_codegen("open_bad_mode_faults_native");
}
static void
test_codegen_eu_single_error(void)
{
    assert_codegen("eu_single_error");
}
/* `return <a fallible call>` with NO `!`: the union goes back to the caller
 * AS IS. Parity FIRST — this is the shape the C backend used to wrap into
 * its own ok member and emit C that would not compile, while the checker
 * accepted it and the VM ran it — then the absolute value, because two
 * backends can agree and both be wrong (assert_codegen's oracle is the VM).
 */
static void
test_codegen_eu_bare_return(void)
{
    assert_codegen("eu_bare_return");
    assert_case_vm_int("eu_bare_return", 46);
}
/* The same passthrough at the other return positions the census found
 * legal: an `if` arm, a `match` arm, and an INFERRED local holding the
 * union. */
static void
test_codegen_eu_bare_return_arms(void)
{
    assert_codegen("eu_bare_return_arms");
    assert_case_vm_int("eu_bare_return_arms", 322);
}
/* WHICH defers the two spellings run — a bare return takes the ok exit
 * (plain defer only) even when the union carries an error, `!` takes the
 * error exit (errdefer too). The literal stream is pinned absolutely by
 * test_vm_eu_bare_return_defers_stream; this pins that native agrees. */
static void
test_codegen_eu_bare_return_defers(void)
{
    assert_codegen("eu_bare_return_defers");
    assert_case_vm_int("eu_bare_return_defers", 18);
}
/* The passthrough at the TWO ASYNC return sites — the state-machine
 * run_fn's result store and the Domain-ESCAPE return — which the three sync
 * cases above cannot reach. Both are live: they are reached through a
 * SPAWNED fallible task, and each emits the same incompatible-types C
 * without the arm. */
static void
test_codegen_eu_bare_return_async(void)
{
    assert_codegen("eu_bare_return_async");
    assert_case_vm_int("eu_bare_return_async", 10);
}
static void
test_codegen_eu_falloff_defer(void)
{
    assert_codegen("eu_falloff_defer");
}

static void
test_codegen_native_match_tuple_pattern(void)
{
    assert_codegen("native_match_tuple_pattern");
}

/* A nested-tuple scrutinee (literal and variable, three levels deep, enum /
 * float / bool positions, a whole-inner-tuple capture) lowers natively, the
 * result pinned ABSOLUTE (gitea #527). */
static void
test_codegen_native_match_nested_tuple_pattern(void)
{
    assert_codegen_value("native_match_nested_tuple_pattern", 4211);
}

/* A nested tuple as a VALUE (gitea #527): return, index, print, list / dict /
 * struct-field slots, unpack and a spawn round trip, output pinned absolute. */
static void
test_codegen_native_nested_tuple_value_axes(void)
{
    assert_codegen_out("native_nested_tuple_value_axes",
                       "[[5, \"q\"], 6]\n[5, \"q\"]\nq\n"
                       "[[[5, \"q\"], 6], [[1, \"q\"], 2]]\n"
                       "{\"k\": [[2, \"q\"], 3]}\n[[3, \"q\"], 4]\n12\n"
                       "[[6, \"q\"], 12]\n");
}

/* The shapes the nested-tuple widening must keep DECLINING (gitea #527 review):
 * a struct on each level of a nested tuple crossing a spawn (one deep copy
 * keeps the alias in the VM). */
static void
test_codegen_native_nested_tuple_declines(void)
{
    assert_codegen_declines("native_nested_tuple_alias_declines", 991);
    assert_codegen_declines("native_nested_tuple_alias_chan_declines", 7);
    assert_codegen_declines("native_nested_tuple_alias_await_declines", 42);
}

/* A tuple sub-pattern under a List subject, sync and parking, lowers (gitea
 * #1278): the list arms test the inner positions. */
static void
test_codegen_native_list_tuple_subpattern(void)
{
    assert_codegen_value("native_list_tuple_subpattern", 52);
    assert_codegen_value("native_list_tuple_subpattern_async", 13);
}

/* gitea #711 (F4): a parking call as the Domain deadline is bound ahead of
 * the Domain (the park hoist) and lowers natively. */
static void
test_codegen_domain_deadline_parking_call(void)
{
    assert_codegen_value("domain_deadline_parking_call", 4);
}

/* gitea #795: a `match` on a sync call to an async callee lowers natively
 * inside a Domain body, and after the `with`, at the top level of the
 * Domain-bearing task, where the call rides the task's implicit nursery. */
static void
test_codegen_domain_match_sync_async_call(void)
{
    assert_codegen_value("domain_match_sync_async_call_in_body", 11089);
    assert_codegen_value("domain_match_sync_async_call_outside", 11089);
}

/* gitea #715 (#546 G6, F7): an UNANNOTATED await bind lowers natively, typed
 * by the checker's recorded await type (domain_await_ok declined every one of
 * these as "native type is unknown"). ABSOLUTE stdout, so a shared wrong
 * answer on both backends still fails: one row per result kind the boundary
 * admits (each heap kind is deep-copied out of the child's arena), plus the
 * loop / async-task / unannotated-LET (incl. a fallible and a tuple result,
 * each re-awaited) / inline-spawn contexts. */
static void
test_codegen_await_unannotated_bind(void)
{
    assert_codegen_out("await_unannotated_str", "ab3\n");
    assert_codegen_out("await_unannotated_int", "43\n");
    assert_codegen_out("await_unannotated_float", "6.75\n");
    assert_codegen_out("await_unannotated_struct", "p4\n4\n");
    assert_codegen_out("await_unannotated_sum", "20\n");
    assert_codegen_out("await_unannotated_protocol", "20\n");
    assert_codegen_out("await_unannotated_list", "x2\n3\n");
    assert_codegen_out("await_unannotated_tuple", "t9\n9\n");
    assert_codegen_out("await_unannotated_func", "30\n");
    assert_codegen_out("await_unannotated_loop", "k0\nk1\nk2\nk3\n8\n");
    assert_codegen_out("await_unannotated_async_task", "41\n");
    assert_codegen_out("await_unannotated_let_mut", "q22\n5\n");
    assert_codegen_out("await_unannotated_let_widen", "6\n");
    assert_codegen_out("await_unannotated_inline", "z123\n4\n");
    assert_codegen_out("await_unannotated_let_errunion", "e5\nbad -3\n-1\n");
    assert_codegen_out("await_unannotated_let_tuple", "t6\nt11\n17\n");
}

/* A tuple-valued struct field in a struct pattern, including one inside a
 * nested struct sub-pattern, and a re-match after the field is reassigned
 * (gitea #527). */
static void
test_codegen_native_match_struct_tuple_field_pattern(void)
{
    assert_codegen_value("native_match_struct_tuple_field_pattern", 1446);
}

/* An or-pattern of TUPLE alternatives (literals, `_`, nested literal tuples)
 * lowers natively in a task and a method body, nested in an arm, with a
 * guard; the output is pinned ABSOLUTE (gitea #528). */
static void
test_codegen_native_match_or_tuple_pattern(void)
{
    assert_codegen_out("native_match_or_tuple_pattern", "1\n1\n1\n2\n2\n0\n2\n"
                                                        "1\n1\n2\n2\n0\n"
                                                        "1\n1\n5\n5\n0\n"
                                                        "11\n12\n13\n6\n5\n");
}

/* The parking-arm, generator and Domain-body contexts of the same or-pattern
 * (gitea #528), each checked both ways with the VM result pinned absolute;
 * the goto-shaped matches take a tuple subject (gitea #1015). */
static void
test_codegen_native_match_or_tuple_contexts(void)
{
    assert_codegen_value("native_match_or_tuple_async", 101102);
    assert_codegen_value("native_match_or_tuple_generator", 26);
    assert_codegen_value("native_match_or_tuple_domain_body", 8);
}

static void
test_codegen_native_match_tuple_irrefutable(void)
{
    assert_codegen("native_match_tuple_irrefutable");
}

static void
test_codegen_native_match_tuple_irrefutable_flow(void)
{
    assert_codegen("native_match_tuple_irrefutable_flow");
}

/* gitea #1995: a match over a tuple of enum members and bools whose arms
 * cover every combination is total (its dead edge lowered on both sides). */
static void
test_codegen_native_match_tuple_enum_bool_total(void)
{
    assert_codegen("native_match_tuple_enum_bool_total");
}

static void
test_codegen_lambda_param_shadow_outer_intact(void)
{
    assert_codegen("lambda_param_shadow_outer_intact");
}

static void
test_codegen_lambda_capture_concrete_protocol_ok(void)
{
    assert_codegen("lambda_capture_concrete_protocol_ok");
}

static void
test_codegen_eu_method(void)
{
    assert_codegen("eu_method");
}
static void
test_codegen_eu_latch(void)
{
    assert_codegen("eu_latch");
}
static void
test_codegen_eu_infer_bind(void)
{
    assert_codegen("eu_infer_bind");
}
static void
test_codegen_fault_then_code(void)
{
    assert_codegen("fault_then_code");
}

/* Past @p p's trailing `;` / `}` and any fault bail that follows a defer
 * body at an edge (`if (*velo__err != VELO_SUCCESS) { ... }`): the next
 * statement the edge itself emits. */
static const char *
skip_fault_bails(const char *p)
{
    static const char bail[] = "if (*velo__err != VELO_SUCCESS) {";
    for (;;) {
        const char *q = p + strspn(p, " \n;}");
        if (strncmp(q, bail, sizeof bail - 1) != 0) {
            return p;
        }
        int depth = 0;
        for (q += sizeof bail - 2; *q != '\0'; q++) {
            if (*q == '{') {
                depth++;
            } else if (*q == '}' && --depth == 0) {
                q++;
                break;
            }
        }
        p = q;
    }
}

/* Review Blocker 2 (removal): the with-file close must be EMITTED BEFORE
 * each early exit — a missed close is not output-observable (writes are
 * unbuffered), so parity alone proved nothing; the TEXT is the pin. Every
 * velo_cg_close_file in the emitted C must precede the next
 * break/continue/return, never trail one as dead code. */
static void
test_codegen_with_close_before_exit(void)
{
    char *src = velo_case("codegen", "with_close_on_break");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    static char c[65536];
    emit_c_text(prog, c, sizeof c);
    /* Each exit statement inside a with-file must have a close BETWEEN the
     * write and itself: scan forward from each "file_close" and require the
     * NEXT statement-ish token to be the exit, for all three edges. */
    int before_continue = 0;
    int before_break = 0;
    int before_return = 0;
    for (const char *p = strstr(c, "velo_cg_close_file"); p != NULL;
         p = strstr(p + 1, "velo_cg_close_file")) {
        const char *nl = strstr(p, ";");
        if (nl == NULL) {
            break;
        }
        /* the close's statement, its closing brace(s), then the exit */
        nl = skip_fault_bails(nl + 1);
        const char *cont = strstr(nl, "continue;");
        const char *brk = strstr(nl, "break;");
        const char *ret = strstr(nl, "return");
        const char *close2 = strstr(nl, "velo_cg_close_file");
        if (cont != NULL && (close2 == NULL || cont < close2) &&
            (brk == NULL || cont < brk) && (ret == NULL || cont < ret)) {
            before_continue++;
        } else if (brk != NULL && (close2 == NULL || brk < close2) &&
                   (ret == NULL || brk < ret)) {
            before_break++;
        } else if (ret != NULL && (close2 == NULL || ret < close2)) {
            before_return++;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(before_continue >= 1,
                             "no close emitted before a continue");
    TEST_ASSERT_TRUE_MESSAGE(before_break >= 1,
                             "no close emitted before a break");
    TEST_ASSERT_TRUE_MESSAGE(before_return >= 1,
                             "no close emitted before a return");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* Review Blocker B1's program, now on the OTHER side of the line. It used
 * to pin the DECLINE of a break belonging to a yield-bearing loop (the goto
 * machine had no C loop to break, and emitted-then-uncompilable C was the
 * failure shape); LAZY-GEN-RESIDUE (b) threads that loop's done/cont labels
 * into the step walker, so this exact source now lowers.
 *
 * Kept as a COMPILE-AND-RUN pin rather than deleted, because the property
 * B1 cared about is unchanged and is what a widening most easily breaks:
 * whatever the gate admits must produce C that compiles and answers what
 * the VM answers. The break sits BEFORE the yield here (an early exit at
 * the top of the body), the mirror of gen_lazy_loop_ctrl's after-the-yield
 * one. The match-arm twin that declined after that widening lowers too
 * since gitea #563 S6 (test_codegen_gen_lazy_break_in_match_lowers). */
static void
test_codegen_gen_loop_ctrl_lowers(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task g() -> yields int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut i: int = 0\n"
                      "    while i < 10:\n"
                      "        if i == 3:\n"
                      "            break\n"
                      "        yield i\n"
                      "        i += 1\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut t: int = 0\n"
                      "    for v in g():\n"
                      "        t += v\n"
                      "    return t\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    assert_codegen_prog(prog, "gen_loop_ctrl_lowers");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* Pool aliasing (slice 3): a generator instance shares the consumer's
 * pools, so arguments mutate in place on BOTH backends — the shapes the
 * slice-2 borrow rules rejected (and the pre-rework VM silently forked). */
static void
test_codegen_gen_shared_arg_mutation(void)
{
    assert_codegen("gen_shared_arg_mutation");
}
static void
test_codegen_gen_shared_method_mutation(void)
{
    assert_codegen("gen_shared_method_mutation");
}
/* The yield boundary itself: a yielded LOCAL aliases on both backends
 * (eager and lazy forms) — the shape the pre-aliasing VM deep-copy
 * silently snapshotted, a HEAD divergence the borrow rules never saw. */
static void
test_codegen_gen_yield_aliases_local(void)
{
    assert_codegen("gen_yield_aliases_local");
}
static void
test_codegen_gen_yield_aliases_local_lazy(void)
{
    assert_codegen("gen_yield_aliases_local_lazy");
}

/* gitea #661: a sum cell and a protocol cell live across a yield (the poison
 * is {first variant's tag, obj = 0xA5...}); absolute output on both backends.
 */
static void
test_codegen_gen_sum_protocol_cells_live_across_yield(void)
{
    assert_codegen_out("gen_sum_protocol_cells_live_across_yield",
                       "0\n1\n2\n115\n");
}

/* A REBINDING to None. binding_ctype typed an ASSIGN from its RHS, and a
 * None node's own ctype is CT_INT, so the allocator minted an int64_t slot
 * that the emitter then assigned a velo_cgproto (or a struct pointer) into.
 * Latent for a struct since long before this change; masked for a sum only
 * because such a program had to decline elsewhere too, until the widened
 * `cgproto == None` gate removed the mask. Covers both targets. */
static void
test_codegen_sum_none_rebind(void)
{
    assert_codegen("sum_none_rebind");
}

/* The cgproto slots a None reaches that the parity corpus otherwise misses:
 * a struct-literal FIELD of protocol type (which emitted
 * velo_new_Holder(arena, NULL)) and a CALL ARGUMENT into a cgproto param.
 *
 * The argument case takes a SUM param deliberately. The gate arm keys on
 * CT_SUM, which a PROTOCOL param never reaches — so a protocol-only version
 * of this case pinned nothing: it lowered before the widening too, and
 * reverting the widening left the whole suite green. */
static void
test_codegen_none_into_cgproto_slots(void)
{
    assert_codegen("none_into_cgproto_slots");
}

/* The PROTOCOL arm of a by-reference None channel element. The test this
 * replaced asserted both arms deliberately, "so the protocol path cannot
 * regress behind the sum one"; that invariant is kept here rather than lost
 * with it. */
static void
test_codegen_chan_byref_none_protocol(void)
{
    assert_codegen("chan_byref_none_protocol");
}

/* The OTHER way a None reaches a sum/protocol slot, and the one that used
 * to SEGFAULT (pre-existing, and reachable at HEAD without any of this): a
 * None STRUCT widened into the sum keeps its variant's real tag with a NULL
 * obj, so a match arm testing only the tag entered that variant's case and
 * dereferenced NULL binding its captures. The dispatch helper had the
 * mirror image — a real `case` calling the method with a NULL self. Both
 * now test the obj, which is the check that covers the widened form AND the
 * None literal. */
static void
test_codegen_sum_none_struct_widened(void)
{
    assert_codegen("sum_none_struct_widened");
}

static void
test_codegen_protocol_none_struct_widened_call_faults(void)
{
    assert_codegen("protocol_none_struct_widened_call_faults");
}

/* A None crossing a by-reference SUM channel. velo_cgproto_copy carries it
 * unchanged (obj == NULL copies to itself). This shape briefly DECLINED,
 * when a None in a sum slot still emitted a bare NULL and the send was the
 * only one of the three sites fixable without giving None a representation.
 */
static void
test_codegen_chan_byref_none_sum(void)
{
    assert_codegen("chan_byref_none_sum");
}

/* A plain (non-coop) for/while in a Domain that spawns + awaits a child
 * EACH iteration — the loops-in-Domain flagship. The loop is a resumable
 * manual-goto machine (emit_async_loop's plain path); the per-iteration
 * await park nests inside it. native_park_loop_ok admits exactly what
 * domain_branch_ok admits in the body. Matches the VM's await_in_for_domain
 * shape, now lowered natively. The for_list/for_string cases extend the
 * range flagship to a fan-out over a COLLECTION (a bare-name list /
 * string), driven by the same synthetic persisted index the coop path uses
 * (native_park_loop_ok now admits for_indexed_resumable_ok). */
static void
test_codegen_loop_in_domain(void)
{
    assert_codegen("spawn_await_in_for_domain");
    assert_codegen("spawn_await_in_while_domain");
    assert_codegen("spawn_await_in_for_list_domain");
    assert_codegen("spawn_await_in_for_string_domain");
}

/* The INLINE await-of-a-spawn `x = await (spawn work(n) inside d)` — the
 * spawn nests in the await with no source future name; codegen mints the
 * future into a synthetic persisted temp (inline_spawn_future_name), spawns
 * into it, then parks on it. Flat in a Domain body and inside a Domain
 * `for` (the VM's await_in_for_domain shape, now native). */
static void
test_codegen_inline_await_spawn(void)
{
    assert_codegen("inline_await_spawn_domain");
    assert_codegen("inline_await_spawn_in_for_domain");
}

/* A COMPOUND-assign await `target += await X` / `-=`: the await result
 * lands in a transient block-local, then the op applies to the scalar
 * target — one park, no persisted result temp. Covers int two-statement + a
 * `-=`, and the inline spawn form with a float accumulator. */
static void
test_codegen_compound_await(void)
{
    assert_codegen("compound_await_domain");
    assert_codegen("compound_await_inline_float");
    assert_codegen("compound_await_fault");
}

/* A plain (non-coop) for/while whose body PARKS on a sleep each iteration,
 * at the TOP LEVEL (outside any Domain) — the resumable plain-loop path
 * (emit_async_loop coop=false) admitted by
 * native_park_loop_ok(in_domain=false) against the async_branch_ok body
 * gate (sleep, not spawn/await). Covers a range for, a native-cond while,
 * and a sleep nested in an if in the loop. */
static void
test_codegen_park_in_plain_loop(void)
{
    assert_codegen("sleep_in_plain_for");
    assert_codegen("sleep_in_plain_while");
    assert_codegen("sleep_in_if_in_plain_for");
}

/* A `sleep` PARK inside a `with Domain()` body — domain_branch_ok now
 * admits a bare sleep (await/spawn already parked there; a timer park is
 * the same kind). Covers a sleep between spawn+await, a Domain that only
 * sleeps (empty-nursery drain-join still balances), and a sleep in a plain
 * for in a Domain (the loop-in-Domain body can now sleep). */
static void
test_codegen_sleep_in_domain(void)
{
    assert_codegen("sleep_in_domain");
    assert_codegen("sleep_only_in_domain");
    assert_codegen("sleep_in_for_in_domain");
}

/* A `match` over an int subject whose arm BODY parks (sleep) — the async
 * emitter lowers it as a goto machine (emit_async_match), each arm-body
 * park a resume state. Covers a plain arm park, a capture+guard across a
 * park (the capture persists), two arms with different park counts (the
 * sum-of-arms state reservation), an or-pattern arm, a match nested in an
 * if, an enum subject (member-literal + or patterns, typed `enum <Name>`
 * temp), and a str subject (value-compared via velo_cgstr_eq, `velo_cgstr
 * *` temp).
 */
static void
test_codegen_match_park(void)
{
    assert_codegen("match_park_arm");
    assert_codegen("match_park_capture_guard");
    assert_codegen("match_park_two_arms");
    assert_codegen("match_park_or_wildcard");
    assert_codegen("match_park_in_if");
    assert_codegen("match_park_enum");
    assert_codegen("match_park_enum_or");
    assert_codegen("match_park_str");
    assert_codegen("match_park_str_or");
    assert_codegen("match_park_seq_str");
    assert_codegen("match_park_dict_ii");
}

/* A `match` pattern CAPTURE now binds at its real type (not the old int64
 * default): the checker stamps the matched-against type on the PAT_CAPTURE
 * node and native_local_type reads it via the shared visit_block_bindings
 * walk, so a whole-subject str/enum capture, a sum struct-FIELD capture of
 * any type, and a List/Dict element/value capture (the slot read cast back
 * to the typed value) all lower. This also FIXES a latent miscompile: a
 * List[str]-element capture was declared int64 yet read as a pointer
 * (uncompilable C). Covers sync and async (the capture persists across a
 * park). Each run+diffs the generated C vs the VM. */
void
test_codegen_match_capture(void)
{
    assert_codegen("match_capture_str");
    assert_codegen("match_capture_enum");
    assert_codegen("match_capture_str_guard");
    assert_codegen("match_capture_sum_fields");
    assert_codegen("match_capture_list_str");
    assert_codegen("match_capture_list_float");
    assert_codegen("match_capture_dict_str");
    assert_codegen("match_capture_async_str");
    assert_codegen("match_capture_async_list_str");
}

/* gitea #839: a literal arm that a monomorphized clone's instantiation makes
 * impossible (`case 1:` over T = List[int] / Dict / tuple) folds to a
 * never-matching arm on both backends. */
void
test_codegen_generic_literal_arm_dead_in_clone(void)
{
    assert_codegen("generic_literal_arm_dead_in_clone");
    assert_case_vm_int("generic_literal_arm_dead_in_clone", 147);
}

/* gitea #845: the dead literal arm in the ASYNC and GENERATOR match gates (a
 * parking dead arm; a generator clone), and a literal SUB-pattern over a
 * container element (list / tuple position). Absolute output: both backends
 * folding the arm identically-wrong would still agree. */
void
test_codegen_generic_literal_arm_dead_async_gen(void)
{
    assert_codegen_out("generic_literal_arm_dead_parks_async",
                       "2020\n1020\n2010\n");
    assert_codegen_out("generic_literal_arm_dead_generator",
                       "20\n20\n10\n11\n20\n");
    assert_codegen_out("generic_literal_subpattern_dead_container",
                       "202010\n301020\n2010\n");
}

/* gitea #864: a dead literal inside a dict value pattern and inside a struct
 * field pattern (a generic instantiated at a container type) folds natively,
 * sync and parking. Absolute output: both backends folding identically-wrong
 * would still agree. */
void
test_codegen_generic_literal_dead_dict_struct(void)
{
    assert_codegen_out("generic_literal_dict_value_dead", "2010\n2010\n");
    assert_codegen_out("generic_literal_struct_field_dead", "2010\n");
}

/* gitea #1005: a generic method's error-union return substitutes its ok half
 * (`W[T] ! E` at T=int is `W[int] ! E`), so a field of the `!`-unwrapped
 * value type-checks and lowers. Absolute output, both backends. */
void
test_codegen_generic_method_errunion_ok_half(void)
{
    assert_codegen_out("generic_method_errunion_ok_half",
                       "ok 9\nerr 7\nnested 4\n");
}

/* gitea #106: a bare/field `match` capture reused at two DIFFERENT real
 * types in a PLAIN-NATIVE (sync) task. A match arm's capture assignment
 * (lower_int_match_arm and its siblings) used to write a bare identifier,
 * never through the (name, identity) allocator collect_locals gives an
 * ordinary LET/ASSIGN/FOR rebind — so two same-named captures at different
 * types shared ONE C declaration and would have mis-lowered into
 * non-compiling C (`int64_t v = <velo_cgstr *>`); local_sync_alloc_unsupported
 * declined by name instead, and the VM ran every one of these. Gitea #287
 * routes every capture's store site through the SAME (name, identity)
 * allocator (lower_match_capture_target), so these three now allocate a
 * second C variable — like any other rebind — and lower natively; only the
 * allocator's comprehension residue still declines (see
 * test_codegen_declines_local_rebound_at_other_type). A SAME-typed reuse
 * (the sibling case just above) was never affected either way. */
static void
test_codegen_match_capture_shadow_collision(void)
{
    assert_codegen_value("match_capture_same_type_reuse", 52);
    assert_codegen_value("match_capture_shadow_type_collision", 7);
    assert_codegen_value("match_capture_field_type_collision", 11);
    assert_codegen_value("match_capture_nested_type_collision", 8);
    /* gitea #86: arms of ONE match, sync / async / sum subject. */
    assert_codegen_value("match_capture_one_match_eu_diff", 2073);
    assert_codegen_value("match_capture_one_match_eu_diff_async", 2073);
    assert_codegen_value("match_capture_one_match_sum_diff", 1443);
    assert_codegen_value("match_capture_reordered_struct_arms", 6051);
    assert_codegen_value("match_capture_sum_then_struct_same_name", 309);
    assert_codegen_value("match_capture_sum_then_struct_async_eu", 3450);
}

/* A park-bearing `match` over a List[int] or Dict[str,int] subject — the
 * async emitter delegates to emit_async_{list,dict}_arm_test, mirroring the
 * sync lower_{list,dict}_match_arm but in goto form (the length / key-find
 * cond + element / value binds run before the arm body, whose parks become
 * resume states). Covers a list sequence bind + park, a list literal-head +
 * guard that reads the captures (a separate skip after the binds), a
 * wildcard list arm that parks, a dict mapping bind + park, TWO dict
 * mapping arms (the arm-unique find- temp names must not collide in the
 * flat async body), and a dict literal-value element. Each run+diffs the
 * generated C against the VM. */
static void
test_codegen_async_match_collection(void)
{
    assert_codegen("async_match_list_park");
    assert_codegen("async_match_list_guard");
    assert_codegen("async_match_list_wildcard_park");
    assert_codegen("async_match_dict_park");
    assert_codegen("async_match_dict_two_arms");
    assert_codegen("async_match_dict_literal");
}

static void
test_codegen_sleep_in_coop_body(void)
{
    assert_codegen("sleep_in_coop_for_body");
    assert_codegen("sleep_in_coop_while_body");
    assert_codegen("two_sleeps_in_coop_body");
    assert_codegen("sleep_in_if_in_coop_for");
    assert_codegen("coop_body_park_budget_yield");
    assert_codegen("coop_body_mixed_parks");
}

/* A `coop for` over a range lowers natively too — the persisted loop var is
 * the resume index (setup binds it to start, the back-edge does v += step
 * and re-checks v < stop). assert_codegen compiles and RUNS the generated C
 * and diffs it against the VM, covering range(a, b), a positive-literal
 * step, and a 1-arg range with a variable bound. */
static void
test_codegen_coop_for_native(void)
{
    assert_codegen("coop_for_native");
    assert_codegen("coop_for_range_step");
}

/* A resumable range `for` (coop or plain park-bearing) with a COMPUTED stop
 * bound: the bound is evaluated ONCE into a persisted STOP temp at setup,
 * so the guard re-reads the temp, not the live expression — matching the
 * VM's once-materialised range. The mutating-body case is the eval-once
 * proof (a re-read of len(items) would grow the count and diverge). */
static void
test_codegen_coop_for_computed_stop(void)
{
    assert_codegen("coop_for_computed_stop");
    assert_codegen("coop_for_len_stop");
    assert_codegen("coop_for_computed_stop_mutating_body");
    assert_codegen("sleep_in_plain_for_computed_stop");
}

/* break/continue in a resumable loop body lower to a goto to the loop's
 * labels (break -> done, continue -> a _cont label before the advance so
 * the index steps + the budget charges), threaded through nested ifs via
 * the loop context. Covers coop-for break/continue, coop-while break, a
 * break two ifs deep, an inner break targeting the innermost loop, and
 * back-to-back loops (no label leak). */
static void
test_codegen_loop_break_continue(void)
{
    assert_codegen("coop_for_break");
    assert_codegen("coop_for_continue");
    assert_codegen("coop_while_break");
    assert_codegen("break_nested_ifs");
    assert_codegen("nested_loop_break");
    assert_codegen("two_break_loops");
}

/* The async-feature blanket is ASYNC-SCOPED: a boxable feature confined to
 * a SYNC function no longer boxes an otherwise-async program (the mixed
 * cases). STRUCTS go further — a struct in an async task BODY now lowers
 * (the state-machine emitter threads it through a park), and a struct
 * (scalar / string / container / nested-struct fields) now CROSSES a task
 * boundary (see test_codegen_async_struct_boundary, _struct_graph). What
 * still boxes is a struct with a HANDLE field (File / Socket): a flat copy
 * would alias the fd and double-close it; since gitea #741 that shape (as a
 * spawn argument) is the CHECKER's E1 member refusal, not a native decline. */
static void
test_codegen_async_blanket_scope(void)
{
    assert_codegen("mixed_sync_struct_async");
    assert_codegen("mixed_sync_dict_async");
    assert_codegen("struct_across_coop_park");
    assert_codegen("struct_mut_across_park");
    assert_codegen("struct_in_async_match_arm");

    /* A struct with a HANDLE field (a File) crossing a task BOUNDARY (a
     * spawn arg) is refused by the CHECKER (gitea #741, the E1 member
     * column): a flat copy would alias the fd and double-close it. The LET
     * await form and the stdin() handle keep the fixture MINIMAL -- one
     * construct, one blocker. Teeth: with `fh: int` (and an unused File
     * local) this exact shape type-checks and LOWERS. */
    const char *src = "\"\"\"m\"\"\"\n"
                      "struct Bag:\n"
                      "    fh: File\n"
                      "    n: int\n"
                      "task work(b: Bag) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return b.n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    g: File = stdin()\n"
                      "    with Domain() as d:\n"
                      "        f = spawn work(Bag(g, 3)) inside d\n"
                      "        r: int = await f\n"
                      "    return r\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    /* gitea #741: a File held by a copied spawn argument is now the
     * CHECKER's refusal (the E1 member column), no longer a native decline. */
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE, velo_lang_typecheck(prog, &diag),
        "a struct holding a File crossing a spawn (arg) is a checker error");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "cannot take Bag as an argument: it holds a File"),
        diag.msg);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* A SUM type (`type X = A | B`) no longer boxes an otherwise-async program:
 * sum was dropped from the async blanket. A sum in a SYNC helper alongside
 * an async main lowers (mixed_sync_sum_async); a sum VALUE (a by-value
 * {tag, obj} tagged pointer whose obj lives in the arena) threads through a
 * park by-value, held across a top-level sleep or a Domain and matched
 * after. What still BOXES: a sum CROSSING a task boundary (a spawn arg /
 * await result) — no sum deep-copy / cross-boundary machinery yet; and a
 * sum match whose ARM parks (native_async_ match_ok admits no sum subject)
 * — both future work. The decline pin uses the LET await form so the sum
 * spawn arg is the sole blocker (an int-arg control lowers). */
static void
test_codegen_sum_in_async(void)
{
    assert_codegen("mixed_sync_sum_async");
    assert_codegen("sum_held_across_park");
    assert_codegen("sum_held_across_domain");
    /* A struct holding a SUM field lowers (the ctor / field-assign coerce
     * the struct arg into the {tag,obj} velo_cgproto slot — a pre-existing
     * miscompile the async blanket used to hide). Sync construct, sync
     * assign, and held across an async park. */
    assert_codegen("struct_sum_field");
    assert_codegen("struct_sum_field_assign");
    assert_codegen("struct_sum_field_async");
    /* A boundary-copyable sum SPAWN ARG (deep-copied at the child's
     * privatise) and a sum AWAIT RESULT (deep-copied at the fulfill into
     * the owner's result arena) — both compiled + run vs the VM, so the
     * deep-copy (recursing into a variant's struct field) is verified end
     * to end, not just admitted. */
    assert_codegen("sum_spawn_arg_deep_copy");
    assert_codegen("sum_await_result_deep_copy");
    /* A sum captured by a SELECT case — same deep-copied {tag,obj} as an
     * await result, read back into the CT_SUM capture. Compiled + run vs
     * the VM. */
    assert_codegen("sum_select_deep_copy");
    /* A SYNC helper returning a sum: the return-emitter widening (struct ->
     * {tag,obj}) pinned at RUNTIME — compiled, run, and the result match-
     * dispatched vs the VM. */
    assert_codegen("sum_return_sync");
    /* A `None` IN A SUM SLOT reaches a COMPLETE dispatch's catch-all, on
     * the C backend too. This is the premise the definite-return rule's
     * refusal to treat a complete sum dispatch as total rests on
     * (typecheck.c match_terminates) — and the segfault that refusal
     * prevents was measured on BOTH backends, so the premise is pinned on
     * both. The VM twin is test_lang_vm's case of the same name. */
    assert_codegen("none_reaches_a_sum_match_catch_all");

    /* A sum spawn ARG and a sum await RESULT both now LOWER (deep-copied).
     * A sum with a NON-copyable variant still declines (box_nc). The int
     * control lowers, so the sum is the sole variable. */
    const char *spawn_arg = "\"\"\"m\"\"\"\nimport time\n"
                            "struct A:\n"
                            "    x: int\n"
                            "struct B:\n"
                            "    y: int\n"
                            "type T = A | B\n"
                            "task use(t: T) -> int:\n"
                            "    \"\"\"d\"\"\"\n"
                            "    time.sleep(1)\n"
                            "    return 0\n"
                            "task main() -> int:\n"
                            "    \"\"\"d\"\"\"\n"
                            "    mut r: int = 0\n"
                            "    with Domain() as d:\n"
                            "        h = spawn use(A(9)) inside d\n"
                            "        v: int = await h\n"
                            "        r = v\n"
                            "    return r\n";
    const char *await_res = "\"\"\"m\"\"\"\nimport time\n"
                            "struct A:\n"
                            "    x: int\n"
                            "struct B:\n"
                            "    y: int\n"
                            "type T = A | B\n"
                            "task make() -> T:\n"
                            "    \"\"\"d\"\"\"\n"
                            "    time.sleep(1)\n"
                            "    return A(9)\n"
                            "task main() -> int:\n"
                            "    \"\"\"d\"\"\"\n"
                            "    mut r: int = 0\n"
                            "    with Domain() as d:\n"
                            "        h = spawn make() inside d\n"
                            "        v: T = await h\n"
                            "        match v:\n"
                            "            case A(x):\n"
                            "                r = x\n"
                            "            case B(y):\n"
                            "                r = y\n"
                            "    return r\n";
    /* A sum with a NON-copyable variant (a variant field the deep-copy
     * can't clone -- here a Tuple[List[P], int], a tuple position holding a
     * List of structs, which no struct copy admits) declines even
     * as a spawn arg: sum_decl_boundary_copyable_rec rejects it, so
     * native_spawn_ok boxes. */
    const char *box_nc = "\"\"\"m\"\"\"\nimport time\n"
                         "struct P:\n"
                         "    v: int\n"
                         "struct Nested:\n"
                         "    xss: Tuple[List[P], int]\n"
                         "struct Plain:\n"
                         "    v: int\n"
                         "type NC = Nested | Plain\n"
                         "task use(a: NC) -> int:\n"
                         "    \"\"\"d\"\"\"\n"
                         "    time.sleep(1)\n"
                         "    return 0\n"
                         "task main() -> int:\n"
                         "    \"\"\"d\"\"\"\n"
                         "    mut r: int = 0\n"
                         "    with Domain() as d:\n"
                         "        h = spawn use(Plain(1)) inside d\n"
                         "        v: int = await h\n"
                         "        r = v\n"
                         "    return r\n";
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "task use(n: int) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn use(9) inside d\n"
                      "        v: int = await h\n"
                      "        r = v\n"
                      "    return r\n";
    struct {
        const char *src;
        bool native;
    } rows[] = {
        {spawn_arg, true}, {await_res, true}, {box_nc, false}, {win, true}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[i].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, crc,
                "an int control, and a boundary-copyable sum spawn arg / "
                "await "
                "result, must lower");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "a sum with a NON-copyable variant crossing a boundary "
                "must "
                "still box");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A PROTOCOL no longer boxes an otherwise-async program (dropped from the
 * async blanket, like sum): a {tag, obj} velo_cgproto value threads through
 * a park by-value. Covers a protocol in a SYNC helper alongside async main,
 * a protocol value held across a park, and a struct-with-a-protocol-field
 * held across a park. A protocol also CROSSES every task boundary now
 * (mirroring the sum arc): a boundary-copyable protocol spawn ARG
 * (deep-copied at the child's privatise), await RESULT and select CAPTURE
 * (deep-copied at the fulfill into the owner's result arena) all LOWER —
 * each admitting only a protocol whose every satisfying struct is
 * boundary-copyable (velo_cgproto_copy dispatches on the tag to the obj
 * struct's copy). A SYNC helper returning a protocol lowers too (the
 * return-emitter widening, pinned at runtime). What still BOXES: a protocol
 * whose satisfying struct is NON-copyable (box_nc). */
static void
test_codegen_protocol_in_async(void)
{
    assert_codegen("mixed_sync_protocol_async");
    assert_codegen("protocol_held_across_park");
    assert_codegen("protocol_field_across_park");
    /* A boundary-copyable protocol SPAWN ARG (deep-copied at the child's
     * privatise), an await RESULT and a SELECT capture (deep-copied at the
     * fulfill into the owner's result arena) — each compiled + run vs the
     * VM, so the deep-copy (velo_cgproto_copy tag-dispatch to the
     * implementor's copy) is verified end to end, not just admitted. */
    assert_codegen("protocol_spawn_arg_deep_copy");
    assert_codegen("protocol_await_result_deep_copy");
    assert_codegen("protocol_select_deep_copy");
    /* A SYNC helper returning a protocol: the return-emitter widening
     * (struct
     * -> {tag,obj}) pinned at RUNTIME — compiled, run, and the result
     * method- dispatched vs the VM. */
    assert_codegen("protocol_return_sync");

    /* A protocol crossing a boundary whose satisfying struct is
     * NON-copyable (Nested has a Tuple[List[P], int] field -- a tuple
     * position holding a List of structs) still boxes: velo_cgproto_copy could
     * not deep-copy that obj into the destination arena, so native_spawn_ok's
     * protocol arm declines (protocol_decl_boundary_copyable_rec is false — the
     * OPEN implementor set means EVERY satisfying struct must be copyable). The
     * spawn passes Plain, but the gate is on the PROTOCOL, so the mere
     * existence of a non-copyable satisfying struct declines. */
    const char *box_nc = "\"\"\"m\"\"\"\nimport time\n"
                         "protocol Shape:\n"
                         "    def area(self) -> int\n"
                         "struct P:\n"
                         "    v: int\n"
                         "struct Nested:\n"
                         "    xss: Tuple[List[P], int]\n"
                         "    def area(self) -> int:\n"
                         "        \"\"\"d\"\"\"\n"
                         "        return 0\n"
                         "struct Plain:\n"
                         "    v: int\n"
                         "    def area(self) -> int:\n"
                         "        \"\"\"d\"\"\"\n"
                         "        return self.v\n"
                         "task use(s: Shape) -> int:\n"
                         "    \"\"\"d\"\"\"\n"
                         "    time.sleep(1)\n"
                         "    return s.area()\n"
                         "task main() -> int:\n"
                         "    \"\"\"d\"\"\"\n"
                         "    mut r: int = 0\n"
                         "    with Domain() as d:\n"
                         "        h = spawn use(Plain(5)) inside d\n"
                         "        v: int = await h\n"
                         "        r = v\n"
                         "    return r\n";
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "task use(n: int) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn use(9) inside d\n"
                      "        v: int = await h\n"
                      "        r = v\n"
                      "    return r\n";
    struct {
        const char *src;
        bool native;
    } rows[] = {{box_nc, false}, {win, true}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[i].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc,
                                          "an int spawn arg must lower");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, crc,
                                          "a protocol with a NON-copyable "
                                          "satisfying struct crossing a "
                                          "boundary must still box");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A LAMBDA (closure) no longer boxes an otherwise-async program: the
 * velo_cgclosure {fn, env} fat pointer persists in the task struct by-value
 * and threads through a park (its fn is a static pointer, its env lives in
 * the per-task arena), like a struct/sum/protocol. In an async BODY it
 * lowers (held across a park, capturing, called through a sync helper).
 * CROSSING a boundary COPIES since gitea #567 S4 (the FUNC crossing row:
 * the record is re-minted into the crossing region by its lambda's copy, so
 * nothing dangles when the source arena dies) on a spawn argument and an
 * await result; a `select` capture keeps the struct asymmetry (no native
 * capture form) and still declines by name. The absolute rows live in
 * 11_function_values.velo (test_codegen_function_values_crossing); this
 * test keeps the three shapes as the gate's admit / admit / decline pins. */
static void
test_codegen_lambda_in_async(void)
{
    assert_codegen("mixed_sync_lambda_async");
    assert_codegen("lambda_held_across_park");
    assert_codegen("lambda_capture_across_park");

    /* A closure passed as a SPAWN ARG lowers (gitea #567 S4): the E1 FUNC
     * cell COPIES the record into the child's region. */
    const char *box_arg = "\"\"\"m\"\"\"\nimport time\n"
                          "task worker(f: (int) -> int) -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    time.sleep(1)\n"
                          "    return f(10)\n"
                          "task main() -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    double: (int) -> int = lambda x: x * 2\n"
                          "    mut r: int = 0\n"
                          "    with Domain() as d:\n"
                          "        h = spawn worker(double) inside d\n"
                          "        v: int = await h\n"
                          "        r = v\n"
                          "    return r\n";
    /* A closure as an AWAIT RESULT lowers (gitea #567 S4): the child copies
     * the record into its region before its arena dies (E5). */
    const char *box_res = "\"\"\"m\"\"\"\nimport time\n"
                          "task makeadder() -> (int) -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    time.sleep(1)\n"
                          "    return lambda x: x + 1\n"
                          "task main() -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    mut r: int = 0\n"
                          "    with Domain() as d:\n"
                          "        h = spawn makeadder() inside d\n"
                          "        f: (int) -> int = await h\n"
                          "        r = f(41)\n"
                          "    return r\n";
    /* A closure as a SELECT case capture still declines: E6 keeps the
     * struct asymmetry (no native capture form), named by the select
     * funnel (cross_select_capture, codegen_cross.c). */
    const char *box_sel = "\"\"\"m\"\"\"\nimport time\n"
                          "task makef() -> (int) -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    time.sleep(1)\n"
                          "    return lambda x: x + 2\n"
                          "task main() -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    mut r: int = 0\n"
                          "    with Domain() as d:\n"
                          "        h = spawn makef() inside d\n"
                          "        select:\n"
                          "            case f = await h:\n"
                          "                r = f(40)\n"
                          "    return r\n";
    /* Control: an int spawn arg in the same shape must still lower. */
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "task worker(n: int) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn worker(9) inside d\n"
                      "        v: int = await h\n"
                      "        r = v\n"
                      "    return r\n";
    struct {
        const char *src;
        bool native;
    } rows[] = {
        {box_arg, true}, {box_res, true}, {box_sel, false}, {win, true}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[i].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc,
                                          "a closure crossing a spawn arg / "
                                          "await result, and an int spawn "
                                          "arg, must lower (gitea #567 S4)");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "a closure as a select capture must still decline (E6, the "
                "struct asymmetry)");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A VALUE-TASK (a bare task name / module-function `m.f` used as a value)
 * no longer boxes an otherwise-async program: it is the same velo_cgclosure
 * fat pointer as a lambda, with env == NULL (a velo_cgthunk_ wrapper over
 * the underlying task) — no captured state at all, so it threads through a
 * park by value like a lambda. This closes the (B) blanket-subset family:
 * the async blanket is now just async_has_any_param (the TY_ANY residue).
 * In a body it lowers (held across a park, called via a sync higher-order
 * helper); CROSSING a boundary lowers since gitea #567 S4 (the FUNC crossing
 * row: a task-as-value is a capture-less STATIC record, shared by the copy
 * dispatcher as itself, exactly as for a capture-less lambda). */
static void
test_codegen_valuetask_in_async(void)
{
    assert_codegen("mixed_sync_valuetask_async");
    assert_codegen("valuetask_held_across_park");

    /* A value-task passed as a SPAWN ARG lowers (gitea #567 S4): the static
     * thunk record crosses as itself (triple(10) = 30 on both). */
    const char *box_arg = "\"\"\"m\"\"\"\nimport time\n"
                          "task triple(x: int) -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    return x * 3\n"
                          "task worker(f: (int) -> int) -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    time.sleep(1)\n"
                          "    return f(10)\n"
                          "task main() -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    mut r: int = 0\n"
                          "    with Domain() as d:\n"
                          "        h = spawn worker(triple) inside d\n"
                          "        r = await h\n"
                          "    return r\n";
    /* A value-task as an AWAIT RESULT lowers (gitea #567 S4), the same
     * static record through the E5 copy. */
    const char *box_res = "\"\"\"m\"\"\"\nimport time\n"
                          "task triple(x: int) -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    return x * 3\n"
                          "task picker() -> (int) -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    time.sleep(1)\n"
                          "    return triple\n"
                          "task main() -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    mut r: int = 0\n"
                          "    with Domain() as d:\n"
                          "        h = spawn picker() inside d\n"
                          "        f: (int) -> int = await h\n"
                          "        r = f(14)\n"
                          "    return r\n";
    /* Control: an int spawn arg in the same shape must still lower. */
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "task worker(n: int) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn worker(9) inside d\n"
                      "        v: int = await h\n"
                      "        r = v\n"
                      "    return r\n";
    struct {
        const char *src;
        bool native;
    } rows[] = {{box_arg, true}, {box_res, true}, {win, true}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[i].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc,
                                          "a value-task crossing a spawn arg "
                                          "/ await result, and an int spawn "
                                          "arg, must lower (gitea #567 S4)");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "a row this test marks non-native must decline");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* SETS and DICTS in an async task BODY lower (arena pointers persisted like
 * a struct; threaded through a park). A scalar-valued set/dict also CROSSES
 * a boundary (bare spawn arg / await result — see the bare-container
 * boundary test), and since gitea #832 so does a dict whose VALUE is a
 * List (the minted copy generator). */
static void
test_codegen_async_set_dict(void)
{
    assert_codegen("dict_across_coop_park");
    assert_codegen("dict_ii_across_park");
    assert_codegen("dict_mut_across_park");
    assert_codegen("set_across_park");
    assert_codegen("set_iter_then_park");

    /* A dict with a BY-REFERENCE value (List) crossing a task BOUNDARY (a
     * spawn arg) LOWERS since gitea #832: the minted copy generator re-mints
     * each List value (codegen_copy.c; parity + aliasing pinned by
     * copygen_nested_crossings). It declined before; LET await form so the
     * dict ARG is the only boundary in play. */
    const char *src = "\"\"\"m\"\"\"\n"
                      "task work(m: Dict[str, List[int]]) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return 0\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    with Domain() as d:\n"
                      "        f = spawn work({\"a\": [1, 2]}) inside d\n"
                      "        r: int = await f\n"
                      "    return r\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, crc,
        "a Dict[str, List[int]] spawn arg lowers (gitea #832 minted copy)");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* Native float MATH (** -> C pow, // -> C floor) used in an ASYNC task body
 * lowers — math is a plain double scalar that threads through a park like
 * any scalar, so it was dropped from the async blanket. No boundary concern
 * (a float is a scalar, freely a spawn arg / await result). */
static void
test_codegen_async_math(void)
{
    assert_codegen("math_pow_in_async");
    assert_codegen("math_floordiv_in_async");
}

/* FILES in an async task BODY lower — the velo__files pool is now threaded
 * through the async task struct (like the socket pool), so a file op
 * reaches it across a park. (Codegen-only assertions here, not run, so no
 * file fixture is needed; native==VM is exercised by
 * examples/async_file.velo.) A File handle crossing a task BOUNDARY (a
 * spawn arg) now LOWERS too (gitea #110): it is MOVED into the child, not
 * shared, so native_spawn_ok admits it and emit_native_spawn_arg transfers
 * the handle's own pool-array slot rather than aliasing it under two
 * independent teardowns — see native_file_move_spawn_writer
 * (tests/lang_cases/codegen/) for the real run-and-diff pin; this unit
 * only needed updating from "must still box" to "now lowers" once the old
 * blanket exclusion was gone. */
static void
test_codegen_async_files(void)
{
    /* A file op in an async task body must LOWER (was an
     * undefined-velo__files miscompile before the pool was threaded). */
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut fh: File = stdin()\n"
                      "    match open(\"data.txt\"):\n"
                      "        case IoError(p, e):\n"
                      "            return 0 - e\n"
                      "        case f:\n"
                      "            fh = f\n"
                      "    time.sleep(1)\n"
                      "    mut c: int = 0\n"
                      "    for line in lines(fh):\n"
                      "        c += 1\n"
                      "    return c\n";
    /* A File handle as a spawn arg (crossing a boundary) now LOWERS (gitea
     * #110: MOVED into the child, not shared) -- this row used to pin the
     * opposite ("must DECLINE"); native_file_move_spawn_writer
     * (tests/lang_cases/codegen/) is the real run-and-diff pin for the
     * feature itself, this row just keeps this unit's OWN fixture (a
     * matched-open File as a spawn arg, no Domain-in-match-arm complication)
     * in step with the gate. The handle comes from stdin() (infallible) to
     * keep the fixture minimal. */
    const char *moved = "\"\"\"m\"\"\"\n"
                        "task count(f: File) -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    mut c: int = 0\n"
                        "    for line in lines(f):\n"
                        "        c += 1\n"
                        "    return c\n"
                        "task main() -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    g: File = stdin()\n"
                        "    with Domain() as d:\n"
                        "        h = spawn count(g) inside d\n"
                        "        r: int = await h\n"
                        "    return r\n";
    struct {
        const char *src;
        bool native;
    } rows[] = {{win, true}, {moved, true}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[i].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, crc,
                "a file op in an async task body must lower natively");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "a File handle crossing a task boundary must still box");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A range VALUE held across a park in an async task body must LOWER —
 * CT_RANGE is a by-value {start,stop,step} triple (a scalar-like
 * task-struct field), so it threads through a yield with no arena or pool.
 * A range crossing a task BOUNDARY (a spawn arg) must still DECLINE: it
 * cannot be lent to a joined child. LET await so the range arg is the sole
 * blocker (an int-arg spawn would lower). */
static void
test_codegen_async_range_value(void)
{
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    r: range = range(5, 50, 5)\n"
                      "    time.sleep(1)\n"
                      "    return r[3] + r[-1] + len(r)\n";
    const char *box = "\"\"\"m\"\"\"\n"
                      "task worker(r: range) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return r[2] + len(r)\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    with Domain() as d:\n"
                      "        h = spawn worker(range(0, 10, 2)) inside d\n"
                      "        v: int = await h\n"
                      "    return v\n";
    struct {
        const char *src;
        bool native;
    } rows[] = {{win, true}, {box, false}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[i].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, crc,
                "a range value held across a park must lower natively");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "a range crossing a task boundary must still box");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A scalar-field STRUCT crosses a task boundary — as an await result (deep-
 * copied into the owner's arena, run+diffed by the struct_await_result
 * parity case), as a spawn argument (privatised into the child's arena,
 * struct_spawn_arg), and with a STRING field deep-copied both ways
 * (struct_str_await_result / struct_str_spawn_arg — a string is
 * by-reference but acyclic, so velo_cgstr_dup copies it faithfully). This
 * unit covers the DECLINE side those parity cases cannot: a struct with a
 * List[struct] field (a container of structs — slice 4b), a HANDLE field (a
 * File), or a range field must still box at the boundary — a flat copy
 * would alias / double-close / escape the scalar scope. The int-arg control
 * lowers, so the struct arg is the sole blocker (teeth).
 * (Scalar/string/List/set/dict and nested-struct fields lower now — see
 * test_codegen_async_struct_container_field / _graph.)
 */
static void
test_codegen_async_struct_boundary(void)
{
    assert_codegen("struct_await_result");
    assert_codegen("struct_spawn_arg");
    /* A by-ref (list) arg is SNAPSHOTTED at the spawn call: the owner
     * appends AFTER the spawn, but the child sees the spawn-time copy (len
     * 3), not 4 — the observable that pins snapshot-at-spawn
     * (call-by-value) on BOTH backends. assert_codegen diffs native vs the
     * VM oracle; the explicit VM pin guards the oracle itself against
     * silently reverting to sharing. */
    assert_codegen("spawn_arg_snapshot_mutate");
    assert_case_vm_int("spawn_arg_snapshot_mutate", 3);
    assert_codegen("struct_str_await_result");
    assert_codegen("struct_str_spawn_arg");
    /* A monomorphized generic struct now crosses a task boundary as a
     * DIRECT, FLAT value (its fields all scalar / enum / string). A SINGLE
     * instantiation lowers as the unmangled velo_user_<S>, so its
     * velo_cguser_<S>___I___copy and every call site are consistently
     * unmangled: spawn arg, await result, a by-reference (str) field. Each
     * compiled + run vs the VM. */
    assert_codegen("generic_struct_spawn_arg");
    assert_case_vm_int("generic_struct_spawn_arg", 9);
    assert_codegen("generic_struct_await_result");
    assert_case_vm_int("generic_struct_await_result", 21);
    assert_codegen("generic_struct_str_field_cross");
    assert_case_vm_int("generic_struct_str_field_cross", 5);
    /* A MULTIPLY-instantiated FLAT generic crosses too — Box used at >= 2
     * distinct types lowers one name-mangled struct + copy fn per
     * instantiation (velo_cguser_Box___G___int___I___copy), and every boundary
     * CALL site names the one matching its C type: the privatise via
     * prm->rtype, the fulfill via task_ret_type (struct_result_inst), a
     * two-param Pair carrying both args in the suffix. Compiled + run vs
     * the VM at each. */
    assert_codegen("multi_generic_struct_spawn_arg");
    assert_case_vm_int("multi_generic_struct_spawn_arg", 11);
    assert_codegen("multi_generic_struct_await_result");
    assert_case_vm_int("multi_generic_struct_await_result", 23);
    assert_codegen("multi_generic_struct_two_params");
    assert_case_vm_int("multi_generic_struct_two_params", 17);
    /* A multi flat generic COEXISTING with a crossing sum:
     * velo_cgproto_copy (the sum's boundary deep-copy) tag-dispatches over
     * the program's boundary-copyable structs, and must SKIP the generic —
     * a generic is never a sum-variant / protocol obj, and emitting a case
     * for it would spell the unmangled velo_cguser_Box___I___copy that a multi
     * generic does not have (only
     * ___G___<t> variants). Compiled + run vs the VM. */
    assert_codegen("multi_generic_with_crossing_sum");
    assert_case_vm_int("multi_generic_with_crossing_sum", 21);
    /* A NON-FLAT generic crosses too — a generic with a STRUCT field
     * (Box[Point]) is a GRAPH node under that instantiation, judged PER
     * INST (g_tsubst), so it lowers a per-inst graph copy; a generic as a
     * plain struct's FIELD; and a SELF-REFERENTIAL generic (Node[T].next:
     * Node[T]) whose __rec threads the shared map. Each compiled + run vs
     * the VM — the graph-copy machinery (struct_is_graph_node /
     * struct_is_ref_target / the rec-proto + header gates) is now
     * instantiation-aware, so a generic's per-inst graph-ness is honoured.
     */
    assert_codegen("generic_struct_struct_field_cross");
    assert_case_vm_int("generic_struct_struct_field_cross", 7);
    assert_codegen("generic_struct_as_field_cross");
    assert_case_vm_int("generic_struct_as_field_cross", 11);
    assert_codegen("generic_struct_self_referential_cross");
    assert_case_vm_int("generic_struct_self_referential_cross", 32);
    /* A generic whose field is ANOTHER generic (a "diamond": Pair[T] with
     * two Leaf[T] fields sharing one Leaf). The gate resolves the compound
     * field type Leaf[T] to its concrete instantiation Leaf[int] under the
     * enclosing substitution, and the graph copy threads the shared map so
     * the shared Leaf is copied once. Single-inst Leaf (unmangled name) and
     * multi-inst Leaf (mangled velo_cguser_Leaf___G___int___I___copy___I___rec)
     * both compiled + run vs VM. */
    assert_codegen("generic_diamond_shared");
    assert_case_vm_int("generic_diamond_shared", 42);
    assert_codegen("generic_diamond_multi");
    assert_case_vm_int("generic_diamond_multi", 44);
    /* A generic struct with a CONTAINER field (`xs: list[T]`) crosses: the
     * gate resolves list[T] to list[int] / list[Point] under the
     * instantiation, and struct_fields_native binds g_tsubst so the struct
     * lowers in-body too. A container of a STRUCT element is emitted
     * because struct_needs_container_copy is inst-aware (it sees
     * list[Point] under Bag[Point]). Scalar element, struct element, and
     * multi-instantiated Bag — compiled + run vs the VM. */
    assert_codegen("generic_container_field_scalar");
    assert_case_vm_int("generic_container_field_scalar", 30);
    assert_codegen("generic_container_field_struct");
    assert_case_vm_int("generic_container_field_struct", 12);
    assert_codegen("generic_container_field_multi");
    assert_case_vm_int("generic_container_field_multi", 10);
    /* The same widening enables a DICT-valued generic container (Bag[Point]
     * with a dict[str, Point] field), copied via the inst-aware
     * velo_cguser_copydict_si_Point helper. */
    assert_codegen("generic_container_field_dict");
    assert_case_vm_int("generic_container_field_dict", 7);

    /* A struct with a Tuple[List[P], int] field as a spawn arg must DECLINE
     * -- a tuple position holding a List of structs is not yet copyable as
     * a field (List[List[int]] and List[List[<struct>]] copy through the
     * copy generator);
     * a nested-struct / List[struct] / dict[*,struct] field lowers
     * (struct_graph). */
    const char *box =
        "\"\"\"m\"\"\"\nimport time\n"
        "struct P:\n"
        "    v: int\n"
        "struct Bag:\n"
        "    grid: Tuple[List[P], int]\n"
        "    n: int\n"
        "task use(t: Bag) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    time.sleep(1)\n"
        "    return t.n\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn use(Bag(([P(1), P(2)], 1), 7)) inside d\n"
        "        v: int = await h\n"
        "        r = v\n"
        "    return r\n";
    /* A struct with a range field must DECLINE. This is the teeth row for
     * the SCALAR-only field test: a range is by-value and lowers everywhere
     * else (incl. held across a park), and a range-field struct is a native
     * BODY struct — so the ONLY reason it boxes at the boundary is the
     * field gate `ct_is_scalar || CT_ENUM`. Under the laxer `ct_is_native
     * && !ct_is_ptr` this lowered end-to-end. */
    const char *box_range = "\"\"\"m\"\"\"\nimport time\n"
                            "struct Rec:\n"
                            "    r: range\n"
                            "    n: int\n"
                            "task use(x: Rec) -> int:\n"
                            "    \"\"\"d\"\"\"\n"
                            "    time.sleep(1)\n"
                            "    return x.n\n"
                            "task main() -> int:\n"
                            "    \"\"\"d\"\"\"\n"
                            "    mut r: int = 0\n"
                            "    with Domain() as d:\n"
                            "        h = spawn use(Rec(range(0, 5), 7)) inside "
                            "d\n"
                            "        v: int = await h\n"
                            "        r = v\n"
                            "    return r\n";
    /* (A struct with a File field crossing a spawn is the CHECKER's refusal
     * since gitea #741: see test_codegen_async_blanket_scope.) */
    /* Control: an int arg of the same spawn+await shape LOWERS, proving the
     * struct arg is the sole blocker in each box row above. */
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "task use(n: int) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn use(7) inside d\n"
                      "        v: int = await h\n"
                      "        r = v\n"
                      "    return r\n";
    struct {
        const char *src;
        bool native;
    } rows[] = {{box, false}, {box_range, false}, {win, true}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[i].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, crc,
                "an int spawn-arg of the same shape must lower natively");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "a struct with a by-reference field must still box at the "
                "boundary");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* gitea #69 JL-S1: a List[<sum>] / List[<protocol>] field reachable from a
 * member of that same sum/protocol used to SIGSEGV the compiler at emit
 * time (sum_decl_boundary_copyable / protocol_decl_boundary_copyable
 * re-entered the PUBLIC, guardless struct entry through the
 * CT_SUM/CT_PROTOCOL list-element arm of container_crosses_boundary_ok_rec,
 * resetting to a fresh path at depth 0 on every re-entry). The `_rec` twins
 * now thread the SAME path/depth stack across that edge, so the walk
 * terminates and these NO-BOUNDARY- CROSSING shapes lower natively —
 * compiled + run vs the VM (assert_codegen is itself the crash pin: it
 * fails loudly, not silently, if codegen ever regresses back to the
 * guardless entry). */
static void
test_codegen_recursive_sum_list_lowers(void)
{
    assert_codegen("recursive_sum_list_field");
    assert_case_vm_int("recursive_sum_list_field", 3);
    assert_codegen("recursive_sum_wrapper_field");
    assert_case_vm_int("recursive_sum_wrapper_field", 3);
    assert_codegen("recursive_protocol_list_field");
    assert_case_vm_int("recursive_protocol_list_field", 3);
    /* A CYCLIC value (c.args.append(c)) built and walked with a visited
     * guard IN VELO, no spawn — the p2 shape from
     * docs/json-lowering-design.md. Proves the single-task recursive/cyclic
     * case already works today: the VM shares the object, and native never
     * copies it because nothing crosses a boundary, independent of the
     * JL-S1 analysis-walk fix. */
    assert_codegen("recursive_sum_cycle_guarded_walk");
    assert_case_vm_int("recursive_sum_cycle_guarded_walk", 2);
}

/* gitea #69 JL-S3: crossing a spawn/await/Chan boundary WITH a
 * recursive-sum value now ADMITS and matches the VM — the emitter threads
 * the SAME src->copy map struct graph-nodes already use across the cgproto
 * edge (velo_cgproto_copy__rec / velo_cglist_proto_dup__rec), so a cyclic
 * or shared value copies correctly (terminates, preserves sharing) instead
 * of declining. JL-S1's named decline ("cannot yet share/terminate on
 * (gitea #69)") is retired for every one of these shapes; the cases pin the
 * SAME re-entry sites JL-S1's decline test exercised — sum_decl_boundary_
 * copyable_rec's own self-check, struct_decl_boundary_copyable_rec's
 * (path_contains, no longer branching on a cgproto edge), and protocol_
 * decl_boundary_copyable_rec's own self-check — now all answering
 * copyable, plus the runtime map that makes that answer sound. */
static void
test_codegen_admits_recursive_sum_crossing(void)
{
    /* Sum-typed spawn ARGUMENT: sum_decl_boundary_copyable_rec's own
     * self-check. */
    assert_codegen("recursive_sum_crosses_spawn_arg");
    assert_case_vm_int("recursive_sum_crosses_spawn_arg", 100);
    /* Chan[List[Expr]] element — the list-of-cgproto crossing form. */
    assert_codegen("recursive_sum_crosses_chan_elem");
    assert_case_vm_int("recursive_sum_crosses_chan_elem", 3);
    /* Boundary value typed as the VARIANT struct directly (round 1's
     * shape): struct_decl_boundary_copyable_rec's self-check, one hop
     * later than the sum's own. */
    assert_codegen("recursive_sum_struct_arg_crosses");
    assert_case_vm_int("recursive_sum_struct_arg_crosses", 1);
    /* p4c: the SAME object twice in a List[<sum>] — the pre-JL-S3
     * divergence (native lost the sharing the VM keeps). Now True==True
     * (encoded here as 1) on both backends. */
    assert_codegen("recursive_sum_sharing_crosses");
    assert_case_vm_int("recursive_sum_sharing_crosses", 1);
    /* The THREE-hop loop closing through an ORDINARY struct field (round
     * 2's shape): path_cgproto_edge's whole-span scan is retired — every
     * edge kind is now map-threaded uniformly, so the "already on path"
     * cycle guard needs no special case for a cgproto hop anywhere in the
     * span. */
    assert_codegen("struct_cycle_via_plain_field_crosses");
    assert_case_vm_int("struct_cycle_via_plain_field_crosses", 1005);
    /* A genuinely CYCLIC self-satisfying protocol (round 3's shape): the
     * SIGSEGV-at-runtime shape pre-JL-S1, declined at JL-S1, now admitted
     * and terminating via the map. */
    assert_codegen("proto_selfsat_cycle_crosses");
    assert_case_vm_int("proto_selfsat_cycle_crosses", 1);
    /* Protocol re-entry via a DIFFERENT satisfier (round 4's shape):
     * protocol_decl_boundary_copyable_rec's own self-check, the one arm
     * none of the others exercise. */
    assert_codegen("proto_reentry_via_other_satisfier_crosses");
    assert_case_vm_int("proto_reentry_via_other_satisfier_crosses", 1);
    /* p2 verbatim: the cycle is built in a spawned CHILD and crosses back
     * on AWAIT — the direction JL-S1 could not admit at all (no map to
     * share the copy through). The guarded walk proves the copy is a cycle
     * of the same shape (2 reachable nodes, matching the single-task form
     * recursive_sum_cycle_guarded_walk pins). */
    assert_codegen("recursive_sum_cycle_crosses_spawn_and_back");
    assert_case_vm_int("recursive_sum_cycle_crosses_spawn_and_back", 2);
    /* A BARE cgproto field (JEntry-shaped, DEC-JL-4) crossing an AWAIT —
     * the child's arena dies once it fulfills, so an un-threaded field copy
     * would hand the owner a dangling `.value`; a plain diff cannot see
     * that class here (only tools/parity-asan.sh's heap-use-after-free
     * does), so the diff-visible pin for the arm itself is the next case,
     * struct_reached_via_struct_and_sum_edge_crosses. */
    assert_codegen("bare_cgproto_field_crosses_await");
    assert_case_vm_int("bare_cgproto_field_crosses_await", 42);
    /* A struct reached BOTH through an ordinary struct edge and a sum edge
     * — the map key is the obj pointer, so it copies exactly once
     * regardless of which edge finds it first. */
    assert_codegen("struct_reached_via_struct_and_sum_edge_crosses");
    assert_case_vm_int("struct_reached_via_struct_and_sum_edge_crosses", 1);
    /* REVIEW FINDING (JL-S3, gitea #69): a BARE List[<sum>] / Chan[List[
     * <sum>]] crossing with NO enclosing struct field anywhere in the
     * program — struct_is_ref_target's field-based disjunct never fires, so
     * a flat variant reached only this way still lost identity across the
     * boundary until struct_is_cgproto_variant made every sum variant /
     * protocol satisfier a graph node regardless of whether a struct field
     * ever names its sum. The SAME variant appears twice; 1 means sharing
     * survived. */
    assert_codegen("recursive_sum_bare_list_sharing_crosses");
    assert_case_vm_int("recursive_sum_bare_list_sharing_crosses", 1);
    assert_codegen("recursive_sum_chan_sharing_crosses");
    assert_case_vm_int("recursive_sum_chan_sharing_crosses", 1);
}

/* gitea #69 JL-S3: two NEGATIVE controls that must stay OUT OF SCOPE even
 * after the map-threaded copy admits every shape above — never silently
 * flip a should-still-decline case just because a gate widened nearby. */
static void
test_codegen_recursive_sum_crossing_negative_controls(void)
{
    /* Two DISTINCT sums forming a DAG (Top wraps a List[Leafy]; Leafy and
     * Top share no variant) — never a cycle, so this has always crossed and
     * must go on doing so: proves the ancestor-membership guard declines
     * only a genuine re-entry, not an unrelated nesting of two different
     * sums. Unaffected by JL-S3 (it never touched the decline path either
     * before or after), kept here beside the still-declining control below
     * for the same reason both are read together. */
    const char *dag_two_sums = "\"\"\"m\"\"\"\n"
                               "type Leafy = LNum | LStr\n"
                               "struct LNum:\n"
                               "    v: int\n"
                               "struct LStr:\n"
                               "    s: str\n"
                               "type Top = TWrap | TPlain\n"
                               "struct TWrap:\n"
                               "    kids: List[Leafy]\n"
                               "struct TPlain:\n"
                               "    n: int\n"
                               "task child(t: Top) -> int:\n"
                               "    \"\"\"d\"\"\"\n"
                               "    match t:\n"
                               "        case TWrap(kids):\n"
                               "            return len(kids)\n"
                               "        case TPlain(n):\n"
                               "            return n\n"
                               "    return -1\n"
                               "task main() -> int:\n"
                               "    \"\"\"d\"\"\"\n"
                               "    ks: List[Leafy] = [LNum(1), LStr(\"x\")]\n"
                               "    t: Top = TWrap(ks)\n"
                               "    with Domain() as g:\n"
                               "        f = spawn child(t) inside g\n"
                               "        r: int = await f\n"
                               "    return r\n";
    {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(dag_two_sums, strlen(dag_two_sums), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, crc,
            "two distinct sums forming a DAG (no cycle) must still cross a "
            "spawn boundary — the ancestor-membership guard must not "
            "over-decline an unrelated nesting of two different sums");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }

    /* A protocol whose ONLY satisfier holds a FUNCTION VALUE. Until gitea
     * #567 S4 this was the negative control: a closure field was excluded
     * from every struct copy, so DEC-JL-4's cgproto-edge widening had to
     * leave it declined. S4's FUNC crossing row admits it ON PURPOSE (the
     * field copies through velo_cgclosure_copy_<m>___I___rec, threading the
     * satisfier's seen-map; fn_sig_crosses_boundary_ok admits the capture-
     * less lambda), so the row flips to ADMITTED -- the cycle-guard
     * question this control asked is answered by the two DAG / cycle rows
     * above, not by this one. (It was a `Chan[int]` field until gitea #207
     * S2 made a Chan field SHARED by pointer on the edges into a child —
     * native_protocol_with_chan_field_spawn_arg pins that.) */
    const char *proto_noncopyable_satisfier =
        "\"\"\"m\"\"\"\n"
        "protocol P:\n"
        "    def tag(self) -> int\n"
        "struct H:\n"
        "    f: (int) -> int\n"
        "    def tag(self) -> int:\n"
        "        \"\"\"d\"\"\"\n"
        "        return 0\n"
        "task use_p(p: P) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return 7\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    h = H(lambda x: x + 1)\n"
        "    p: P = h\n"
        "    with Domain() as g:\n"
        "        f = spawn use_p(p) inside g\n"
        "        r: int = await f\n"
        "    return r\n";
    {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(proto_noncopyable_satisfier,
                           strlen(proto_noncopyable_satisfier), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, crc,
            "a protocol whose only satisfier holds a function value crosses "
            "since gitea #567 S4 (the FUNC row copies the field; before S4 "
            "this was DEC-JL-4's negative control)");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A struct with a boundary-copyable CONTAINER field (Set[int]/Set[str], or
 * a Dict of scalar VALUES with int/str keys) crosses a boundary — the
 * container is deep-copied element-wise inside velo_cguser_<T>___I___copy via a
 * velo_cg*_dup helper (str keys/elements duped). Parity cases run+diff
 * native==VM. The DECLINE side this unit adds: a dict whose VALUE is
 * by-reference (a List) must still box — CT_DICT_SI constrains only the
 * KEY, so the value guard is load-bearing (a flat value-slot copy would
 * alias). The scalar-value control lowers, so the by-reference value is the
 * sole blocker (teeth). NOTE: a str-key/element aliasing regression is a
 * use-after-free the plain diff cannot observe (per the slice-2 lesson);
 * the definitive check is the ASan build. */
static void
test_codegen_async_struct_container_field(void)
{
    assert_codegen("struct_container_field_await");
    assert_codegen("struct_set_str_field_await");
    assert_codegen("struct_dict_ii_spawn_arg");
    assert_codegen("struct_list_field_await");

    /* A struct with a List of a BY-REFERENCE element reaching a struct
     * (Tuple[List[P], int], a List of structs in a tuple) must DECLINE --
     * CT_LIST_I64 spans any element type, so
     * the element guard is load-bearing; a scalar-element List (List[int])
     * of the same shape lowers, so the by-reference element is the sole
     * blocker. */
    const char *box_list =
        "\"\"\"m\"\"\"\nimport time\n"
        "struct P:\n"
        "    v: int\n"
        "struct Grid:\n"
        "    g: Tuple[List[P], int]\n"
        "    n: int\n"
        "task use(x: Grid) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    time.sleep(1)\n"
        "    return x.n\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn use(Grid(([P(1)], 1), 5)) inside d\n"
        "        v: int = await h\n"
        "        r = v\n"
        "    return r\n";
    const char *win_list = "\"\"\"m\"\"\"\nimport time\n"
                           "struct Nums:\n"
                           "    g: List[int]\n"
                           "    n: int\n"
                           "task use(x: Nums) -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    time.sleep(1)\n"
                           "    return x.n\n"
                           "task main() -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    mut r: int = 0\n"
                           "    with Domain() as d:\n"
                           "        h = spawn use(Nums([1, 2], 5)) inside d\n"
                           "        v: int = await h\n"
                           "        r = v\n"
                           "    return r\n";

    /* A struct whose dict field has a BY-REFERENCE value reaching a struct
     * List through a tuple (Tuple[List[P], int]) must DECLINE.
     */
    const char *box =
        "\"\"\"m\"\"\"\nimport time\n"
        "struct P:\n"
        "    v: int\n"
        "struct Bad:\n"
        "    m: Dict[str, Tuple[List[P], int]]\n"
        "    n: int\n"
        "task use(b: Bad) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    time.sleep(1)\n"
        "    return b.n\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn use(Bad({\"a\": ([P(1), P(2)], 1)}, 5)) inside d\n"
        "        v: int = await h\n"
        "        r = v\n"
        "    return r\n";
    /* Control: the SAME shape with a scalar dict value lowers, so the
     * by-reference value above is the sole blocker. */
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "struct OK:\n"
                      "    m: Dict[str, int]\n"
                      "    n: int\n"
                      "task use(b: OK) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return b.n\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn use(OK({\"a\": 3}, 5)) inside d\n"
                      "        v: int = await h\n"
                      "        r = v\n"
                      "    return r\n";
    struct {
        const char *src;
        bool native;
    } rows[] = {{box, false}, {win, true}, {box_list, false}, {win_list, true}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[i].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, crc,
                "a struct with a scalar-value dict field must lower");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, crc,
                                          "a struct whose dict field has a "
                                          "by-reference value must box");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A BARE List/Set/Dict (not wrapped in a struct) crosses a task boundary —
 * as a spawn argument (privatised into the child's arena via velo_cg*_dup)
 * and as an await result (deep-copied into the owner's arena before the
 * child's is freed). Parity cases run+diff native==VM (a dict lookup / set
 * membership / List[str] element read after the child arena is freed
 * byte-reads the DUPED keys/elements). A bare dict whose VALUE is
 * by-reference (a List) lowers too since gitea #832 (the minted copy
 * generator), beside a bare set control. (A bare List[struct] / dict[*,struct]
 * now LOWERS — see test_codegen_async_struct_graph and the bare_*_struct_*
 * parity cases — because the element STRUCT is deep-copied through its
 * generated __rec.) */
static void
test_codegen_async_bare_container_boundary(void)
{
    assert_codegen("bare_dict_await_result");
    assert_codegen("bare_set_spawn_arg");
    assert_codegen("bare_setstr_await_result");
    assert_codegen("bare_dict_ii_spawn_arg");
    assert_codegen("bare_list_str_await_result");
    assert_codegen("bare_list_str_spawn_arg");
    /* A bare List of ENUM values lowers (an enum element copies by value
     * through velo_cglist_i64_dup, NOT a struct __rec). Regression guard:
     * container_elem_ struct_of must return NULL for an enum element
     * (nominal_decl also resolves an enum), else the emitter calls a
     * never-defined <pfx>Enum__rec and the generated C fails to compile — a
     * shape the gate admits but the emitter mishandles (the
     * gate/emitter-lockstep hazard). */
    assert_codegen("bare_list_enum_arg");

    /* A bare dict with a BY-REFERENCE value (List) as a spawn arg: it
     * declined until gitea #832, whose minted copy generator now re-mints
     * each List value, so it LOWERS like the Set control below.
     */
    const char *box = "\"\"\"m\"\"\"\nimport time\n"
                      "task use(m: Dict[str, List[int]]) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return 0\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn use({\"a\": [1, 2]}) inside d\n"
                      "        v: int = await h\n"
                      "        r = v\n"
                      "    return r\n";
    /* Control: a bare Set[int] arg of the same shape lowers by the flat
     * dup, the dict above by the minted copy. */
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "task use(s: Set[int]) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return len(s)\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        s: Set[int] = {1, 2}\n"
                      "        h = spawn use(s) inside d\n"
                      "        v: int = await h\n"
                      "        r = v\n"
                      "    return r\n";
    const struct {
        const char *src;
    } rows[] = {{box}, {win}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc,
                                      "a bare container spawn arg must lower");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A struct GRAPH (a struct with a struct field, or a List[struct] field —
 * nested, self-referential, mutual, cyclic, shared, or a tree) crosses a
 * task boundary via the cycle/sharing-safe map-threaded copy. The parity
 * cases run+diff native==VM and pin two properties: cyclic_struct_arg /
 * list_struct_cycle_arg pin TERMINATION (dropping the shared map — a fresh
 * one per node — makes the cyclic case stack-overflow), and
 * shared_struct_arg / list_struct_shared_arg pin NON-DUPLICATION (a copy
 * that duplicated a shared node would make left != right / items[0] !=
 * items[1] and diverge). NOTE what they do NOT pin: the deep-copy's
 * INDEPENDENCE (a copy vs a mere alias of the source) is not observable
 * here — the parity harness's owner outlives the read-only child and never
 * resets its arena mid-flight, so an aliasing copy behaves identically
 * today. That independence is correct BY CONSTRUCTION (each element/field
 * is copied through __rec) and matters once native admits
 * mutation-through-a-struct-arg or a detached spawn; the definitive check
 * is ASan on a lifetime-crossing scenario. This unit adds the boundary: a
 * BARE dict[str,struct] arg (a bare container of structs, unwired) must
 * still box, while a List[struct] and a dict[*,struct] FIELD lower now.
 */
static void
test_codegen_async_struct_graph(void)
{
    assert_codegen("cyclic_struct_arg");
    assert_codegen("shared_struct_arg");
    assert_codegen("nested_struct_await_result");
    assert_codegen("mutual_struct_arg");
    assert_codegen("list_struct_field_arg");
    assert_codegen("list_struct_cycle_arg");
    assert_codegen("list_struct_shared_arg");
    assert_codegen("dict_struct_field_arg");
    assert_codegen("dict_ii_struct_field_arg");
    assert_codegen("dict_struct_shared_arg");
    /* An empty {}/[] as a struct-ctor arg now takes the field's type and
     * lowers (check_struct_ctor uses check_expr_expected) — which also
     * makes a cyclic dict CONSTRUCTIBLE natively (Node(1, {}) bootstrap),
     * so its boundary copy terminates. */
    assert_codegen("empty_dict_ctor");
    assert_codegen("cyclic_dict_arg");

    /* A BARE container of structs (not a struct field) — a List[struct] /
     * dict[str,struct] / dict[int,struct] passed as a spawn ARG or returned
     * as an await RESULT — now CROSSES a boundary: each element/value is
     * deep- copied through the generated element-struct __rec worker,
     * seeding a fresh src->copy map at the bare boundary so sharing/cycles
     * among the elements survive and terminate. The element struct is
     * treated as a graph node (struct_is_sig_container_elem) so it gets a
     * map-threaded __rec even when it is otherwise scalar. */
    assert_codegen("bare_list_struct_arg");
    assert_codegen("bare_list_struct_res");
    assert_codegen("bare_dict_si_struct_arg");
    assert_codegen("bare_dict_ii_struct_arg");
    assert_codegen("bare_dict_struct_res");
    assert_codegen("bare_list_struct_shared");
}

/* A `coop for` over a bare-name LIST lowers natively: the loop var holds
 * the element, a SYNTHETIC persisted index (<var>___I___k, minted
 * identically by collect_locals and emit_async_loop) drives iteration and
 * survives the yield. Covers the three element decodes (int slot / float
 * bit-reinterpret / by-ptr cast), a budget yield/resume mid-list, and a
 * mid-body sleep park — each pinned by running the generated C against the
 * VM. */
static void
test_codegen_coop_for_list(void)
{
    assert_codegen("coop_for_list_native");
    assert_codegen("coop_for_list_over_budget");
    assert_codegen("coop_for_list_float");
    assert_codegen("coop_for_list_str");
    assert_codegen("sleep_in_coop_for_list_body");
    /* A string is the other INDEXED iterable: each char a fresh 1-char
     * string (velo_cgstr_char) driven by the same synthetic index. */
    assert_codegen("coop_for_string_native");
    assert_codegen("sleep_in_coop_for_string_body");
    /* A set shares the velo_list_i64 storage, so it iterates through the
     * same indexed machinery — int / str / struct elements, plus a mid-body
     * park. */
    assert_codegen("coop_for_set_native");
    assert_codegen("coop_for_set_str");
    assert_codegen("coop_for_set_struct");
    assert_codegen("coop_for_set_order");
    assert_codegen("sleep_in_coop_for_set_body");
}

/* The `coop` codegen lockstep. A `coop while` and a range `coop for` lower
 * to a native self-looping cooperative-yield state; the shapes the emitter
 * can't lower must DECLINE (box -> VM), never emit a miscompiling /
 * non-cooperating native loop. Break/continue in the body (threaded to the
 * loop's labels), coop-for over a list (persisted element cursor), a
 * computed range bound (once-evaluated persisted temp), and — since gitea
 * #309 — a break/continue buried in a match arm (emit_async_match now
 * threads the loop's context into each arm exactly as emit_async_if
 * already did for an if branch) now all LOWER; the remaining decline
 * pinned here is a body that reassigns a bare-name range bound. Pinning
 * both the native-admit and the decline sides keeps native_coop_while_ok /
 * native_coop_for_ok in lockstep with the emitter arms (policy #11). */
static void
test_codegen_declines_coop_loops(void)
{
    struct {
        const char *src;
        bool native;
    } rows[] = {
        {/* a range coop for -> lowers natively (loop var is the resume
          * index)
          */
         "\"\"\"m\"\"\"\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    mut total: int = 0\n"
         "    coop for i in range(0, 3000):\n"
         "        total += i\n"
         "    return total\n",
         true},
        {/* coop for over a bare-name LIST -> lowers natively (the loop var
            holds the element; a synthetic persisted index drives iteration)
          */
         "\"\"\"m\"\"\"\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    mut xs: List[int] = [3, 1, 4]\n"
         "    mut s: int = 0\n"
         "    coop for x in xs:\n"
         "        s += x\n"
         "    return s\n",
         true},
        {/* coop for over a list whose body REASSIGNS the iterable name ->
            declines: the emitter re-reads `xs` each iteration, the VM
            materialises it once, so a native lowering would diverge */
         "\"\"\"m\"\"\"\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    mut xs: List[int] = [3, 1, 4]\n"
         "    mut s: int = 0\n"
         "    coop for x in xs:\n"
         "        s += x\n"
         "        xs = [9]\n"
         "    return s\n",
         false},
        {/* coop for with a COMPUTED range bound -> lowers natively: the
            bound is evaluated ONCE into a persisted STOP temp (not re-read
            inline), matching the VM's once-materialised range */
         "\"\"\"m\"\"\"\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    mut n: int = 1500\n"
         "    mut s: int = 0\n"
         "    coop for i in range(0, n * 2):\n"
         "        s += i\n"
         "    return s\n",
         true},
        {/* coop for whose body MUTATES the (name) stop bound -> declines:
            the emitter re-reads `n` each iteration, but the VM materialises
            the range once, so a native lowering would diverge. (The loop
            var itself cannot be mutated — that is a checker error, not a
            decline.) */
         "\"\"\"m\"\"\"\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    mut n: int = 3000\n"
         "    mut s: int = 0\n"
         "    coop for i in range(0, n):\n"
         "        s += i\n"
         "        n = 3\n"
         "    return s\n",
         false},
        {/* coop while whose body has its own break -> lowers natively: the
            break becomes a `goto` to the loop's done label (threaded
            through the if via the loop context) */
         "\"\"\"m\"\"\"\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    mut k: int = 0\n"
         "    coop while k < 3000:\n"
         "        k += 1\n"
         "        if k > 10:\n"
         "            break\n"
         "    return k\n",
         true},
        {/* a break buried in a MATCH arm -> lowers natively since gitea
            #309 (emit_async_match threads the loop's context into each
            arm, and block_has_unthreadable_loop_ctrl's own MATCH case
            agrees: 0+1+2+3+4 before `case 5` breaks) */
         "\"\"\"m\"\"\"\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    mut s: int = 0\n"
         "    coop for i in range(0, 10):\n"
         "        match i:\n"
         "            case 5:\n"
         "                break\n"
         "            case _:\n"
         "                s += i\n"
         "    return s\n",
         true},
        {/* a plain coop while -> lowers natively */
         "\"\"\"m\"\"\"\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    mut k: int = 0\n"
         "    coop while k < 3000:\n"
         "        k += 1\n"
         "    return k\n",
         true},
        {/* the same for, WITHOUT coop -> stays native */
         "\"\"\"m\"\"\"\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    mut total: int = 0\n"
         "    for i in range(0, 3000):\n"
         "        total += i\n"
         "    return total\n",
         true},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(
            VELO_SUCCESS,
            velo_lexer_run(rows[r].src, strlen(rows[r].src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[r].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, crc,
                "a plain (non-coop) loop must still lower natively");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "a coop loop must DECLINE codegen (box -> VM) until the "
                "native emitter lands");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A sequence pattern's LITERAL element must match the list ELEMENT type to
 * lower: the checker admits a numeric cross-kind (int literal vs float
 * element, coerced) but the native compare reads the slot by the literal's
 * storage, so a mismatch would diverge from the VM. native_list_pattern_ok
 * declines it (box
 * -> VM authoritative). Pins that these box rather than lower-and-diverge.
 */
static void
test_codegen_declines_cross_kind_seq_literal(void)
{
    const char *rows[] = {
        /* an int literal against a float element -> box (VM coerces 1
         * -> 1.0)
         */
        "\"\"\"m\"\"\"\n"
        "task f(xs: List[float]) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    match xs:\n"
        "        case [1, y]:\n"
        "            return 1\n"
        "        case _:\n"
        "            return 0\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return f([1.0, 2.5])\n",
        /* a float literal against an int element -> box */
        "\"\"\"m\"\"\"\n"
        "task f(xs: List[int]) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    match xs:\n"
        "        case [1.5, y]:\n"
        "            return 1\n"
        "        case _:\n"
        "            return 0\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return f([1, 2])\n",
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(rows[r], strlen(rows[r]), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(
            VELO_SUCCESS, crc,
            "a cross-kind sequence-element literal must DECLINE codegen "
            "(box "
            "-> "
            "VM), never lower to a wrong slot compare");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A dict mapping pattern's VALUE literal is emitted as a raw int `slot ==
 * <lit>` — correct only for an int value slot. A dict ctype is keyed on the
 * KEY, so a Dict[str,float] / Dict[int,float] reaches the dict-match path;
 * a
 * `{k: 1}` on one must DECLINE (the value slot is float bits) rather than
 * lower to a wrong int compare. Pins that these box (the VM coerces). */
static void
test_codegen_declines_dict_value_cross_kind(void)
{
    const char *rows[] = {
        /* int value literal against a float value slot (str-keyed dict) */
        "\"\"\"m\"\"\"\n"
        "task f(d: Dict[str, float]) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    match d:\n"
        "        case {\"k\": 1}:\n"
        "            return 1\n"
        "        case _:\n"
        "            return 0\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return f({\"k\": 1.0})\n",
        /* the same for an int-keyed float-valued dict (CT_DICT_II) */
        "\"\"\"m\"\"\"\n"
        "task f(d: Dict[int, float]) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    match d:\n"
        "        case {5: 1}:\n"
        "            return 1\n"
        "        case _:\n"
        "            return 0\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return f({5: 1.0})\n",
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(rows[r], strlen(rows[r]), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(
            VELO_SUCCESS, crc,
            "a non-int dict value literal must DECLINE codegen (box -> "
            "VM), "
            "never lower to a wrong int slot compare");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* THE SPAWN-GRAPH DEPTH PIN. spawns_reach bounded its recursion at depth 64
 * — a cycle guard doing double duty as a silent reachability CEILING: every
 * task past the bound classified unreachable, its run_fn never emitted,
 * while the spawn site one generation up still named it. Uncompilable C
 * behind a green --emit-c (which exits 0 on C that does not compile — the
 * class apps_velo_codegen_parity exists for), measured on this 70-deep
 * chain at the rewrite's HEAD: parity exit 4, zero c70 references in the
 * text. The spawn graph's worklist closure has no depth, so the deepest
 * task's run_fn must be DEFINED — asserted as the signature fragment on one
 * line (the #46 lesson: a bare-symbol strstr also matches the broken
 * output's dangling reference; the DEFINITION spelling cannot). */
void
test_codegen_spawn_chain_deeper_than_64(void)
{
    enum { DEPTH = 70 };
    size_t cap = (size_t)64 * 1024;
    char *src = malloc(cap);
    TEST_ASSERT_NOT_NULL(src);
    size_t off =
        (size_t)snprintf(src, cap,
                         "\"\"\"Deep spawn chain.\"\"\"\n\ntask c%d() -> int:\n"
                         "    \"\"\"Deepest.\"\"\"\n    return 1\n\n",
                         DEPTH);
    TEST_ASSERT_TRUE(off < cap);
    for (int i = DEPTH - 1; i >= 1; i--) {
        off += (size_t)snprintf(
            src + off, cap - off,
            "task c%d() -> int:\n    \"\"\"Gen %d.\"\"\"\n"
            "    mut s: int = 0\n    with Domain() as d:\n"
            "        h = spawn c%d() inside d\n        s = await h\n"
            "    return s + 1\n\n",
            i, i, i + 1);
        TEST_ASSERT_TRUE(off < cap);
    }
    off += (size_t)snprintf(
        src + off, cap - off,
        "task main() -> int:\n    \"\"\"Entry.\"\"\"\n    mut s: int = 0\n"
        "    with Domain() as d:\n        h = spawn c1() inside d\n"
        "        s = await h\n    print(s)\n    return 0\n");
    TEST_ASSERT_TRUE(off < cap);

    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(src, off, &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    size_t ccap = (size_t)1024 * 1024;
    char *ctext = malloc(ccap);
    TEST_ASSERT_NOT_NULL(ctext);
    emit_c_text(prog, ctext, ccap);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(ctext,
               "velo_user_c70___I___run(velo_task_header_t *velo__self)"),
        "the deepest task of a 70-deep spawn chain has no run_fn "
        "DEFINITION "
        "— the old depth-64 reachability ceiling is back, and the spawn "
        "site one generation up names a function the program never defines "
        "(uncompilable C behind a green --emit-c)");

    free(ctext);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* THE #53b LOWERED-ONCE PIN. A spawned-but-sync task gets BOTH symbols
 * (plain fn + trivial run_fn); before #53b the run_fn lowered the body a
 * SECOND time, so the spawned and called forms of one task could silently
 * drift (and a spawned-only task's plain fn was dead code with external
 * linkage). The run_fn must CALL the plain fn instead: the body's
 * distinctive literal appears exactly ONCE in the emitted C, and the call
 * spelling is present. */
void
test_codegen_spawned_sync_body_lowered_once(void)
{
    static const char src[] =
        "\"\"\"Spawned-but-sync: body must lower once.\"\"\"\n"
        "\n"
        "task helper(x: int) -> int:\n"
        "    \"\"\"Distinctive body.\"\"\"\n"
        "    return x * 76543\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Entry.\"\"\"\n"
        "    mut s: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn helper(10) inside d\n"
        "        s = await h\n"
        "    print(s)\n"
        "    return 0\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    size_t ccap = (size_t)256 * 1024;
    char *ctext = malloc(ccap);
    TEST_ASSERT_NOT_NULL(ctext);
    emit_c_text(prog, ctext, ccap);
    int hits = 0;
    for (const char *p = ctext; (p = strstr(p, "76543")) != NULL; p++) {
        hits++;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, hits,
        "a spawned-but-sync task's body must be lowered exactly once (in "
        "the plain fn) — a second copy means the run_fn is inlining the "
        "body again and the two lowerings can drift (#53b)");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(ctext, "velo__t->velo__result = velo_user_helper("),
        "the spawned-but-sync run_fn must CALL the plain fn and store its "
        "result (#53b)");
    free(ctext);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* End of the harness-only body (VELO_CG_RUNS). It closes HERE, immediately
 * before main(), and not earlier — every test above needs assert_codegen /
 * assert_case_vm_int, which compile and RUN generated C through mkstemps +
 * popen + a host compiler.
 *
 * It used to close ~2100 lines earlier, in the middle of the file. Nothing
 * complained on Linux, so every test appended after that point — the whole
 * backlog-#31 rebind group onward — silently landed OUTSIDE the guard and
 * broke the MinGW link with 28 undefined references. Closing it here makes
 * the natural habit (append at the end) the correct one.
 *
 * (The spawn-graph depth pin below sits INSIDE the guard for that reason.)
 *
 * On Windows this binary registers no tests at all: main()'s whole RUN_TEST
 * body is itself guarded, so it is UNITY_BEGIN/END around nothing. That is
 * the standing decision for this suite, not an oversight — stated in this
 * file's own header docblock above ("On Windows the body is compiled out")
 * and in tests/unit/CMakeLists.txt, at the `if(NOT WIN32 AND TARGET
 * test_lang_codegen)` block. */

/* METHOD RETURN INFERENCE lowers natively (the fixpoint epic): codegen's
 * task_ret_type reads the checker-recorded rtype off the method node when
 * there is no annotation — methods lower through the task machinery, so
 * the inferred int AND float returns must produce compilable, VM-agreeing
 * C, not a decline. */
static void
test_codegen_method_ret_inferred_native(void)
{
    assert_codegen("method_ret_inferred_native");
}

/* DG1 lowers natively: the desugared `a = a.__add__(b)` is an ordinary
 * method call + assign, so BOTH backends run the same rewritten tree —
 * compiled and diffed against the VM. */
static void
test_codegen_aug_assign_dunder_native(void)
{
    assert_codegen("aug_assign_dunder_native");
}

/* DG2 lowers natively: `v // 2` / `v ** 2` on a struct are ordinary
 * method calls by the time a backend sees the tree. */
static void
test_codegen_floordiv_pow_dunder_native(void)
{
    assert_codegen("floordiv_pow_dunder_native");
}

/* CONCRETE-STRUCT MATCH SUBJECTS lower (X1 census XG1): the degenerate
 * one-variant form of the sum machinery — no tag test, and the NULL
 * guard is the load-bearing half (a None-holding subject matches no
 * struct arm where an unguarded bind would deref NULL). Async match
 * subjects are unchanged (a parking arm still boxes). */
static void
test_codegen_struct_match_native(void)
{
    assert_codegen("struct_match_native");
}

static void
test_codegen_struct_match_none_subject(void)
{
    assert_codegen("struct_match_none_subject");
}

static void
test_codegen_struct_match_literal_str_capture(void)
{
    assert_codegen("struct_match_literal_str_capture");
}

/* THE XG1 SHAPE (a struct pattern naming a DIFFERENT struct than the
 * subject's — with no tag to discriminate it, native would match any
 * non-NULL subject: native 1 vs VM 2, review-measured).
 *
 * (a) In concrete code it never reaches the gate (gitea #604): the checker
 * both backends share rejects the never-matching arm.
 * (b) In a GENERIC clone it is legal — `match v:` over a `T` is checked
 * once per instantiation, and an arm dead for `pick[A]` is live for
 * `pick[B]` — so the checker accepts it. Since gitea #692 the checker also
 * FOLDS the dead arm out of each clone, so this shape lowers (the generic
 * half below asserts success); the gate's sdecl-identity row is still
 * reachable -- and pinned -- by a clone in which EVERY arm is dead
 * (match_generic_all_dead_declines) and by a nested dead pattern; the VM stays
 * the oracle. */
static void
test_codegen_struct_match_gate_declines(void)
{
    static const char *concrete = "\"\"\"m\"\"\"\n"
                                  "struct Dog:\n    name: str\n"
                                  "struct Cat:\n    name: str\n"
                                  "task main() -> int:\n    \"\"\"d\"\"\"\n"
                                  "    d: Dog = Dog(\"rex\")\n"
                                  "    match d:\n"
                                  "        case Cat(n):\n            return 1\n"
                                  "        case Dog(n):\n            return 2\n"
                                  "        case _:\n            return 3\n";
    static const char *generic =
        "\"\"\"m\"\"\"\n"
        "struct Dog:\n    name: str\n"
        "struct Cat:\n    age: int\n"
        "task pick[T](v: T) -> int:\n    \"\"\"d\"\"\"\n"
        "    match v:\n"
        "        case Cat(a):\n            return a\n"
        "        case Dog(n):\n            return len(n)\n"
        "    return 0\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    return pick(Dog(\"rex\")) + pick(Cat(4))\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(concrete, strlen(concrete), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_ERROR_LANG_TYPE, velo_lang_typecheck(prog, NULL),
        "a sibling-struct pattern arm must be a checker error");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);

    prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(generic, strlen(generic), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck(prog, NULL),
        "a generic clone's other-struct arm is live for another clone");
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    /* gitea #692: the clone's dead arm is folded away by the checker, so the
     * backend now LOWERS it (it declined before). The backend's re-check meets
     * each clone as an ordinary program item with only the decl's mono_clone
     * flag left -- a type error there (the exemption lost) would be a failure
     * code, not success. */
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, crc,
        "a generic clone's sibling-struct arm is folded and the clone lowers");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    /* (c) and it RUNS on the VM after a prior check, as the `velo` driver
     * does (check, then velo_lang_run_vm re-checks): the re-check meets each
     * clone as an ordinary program item (cur_mono unset; only the decl's
     * mono_clone survives), which is where an exemption keyed on cur_mono
     * failed. 1 + 2 + 3 + 4. */
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "struct_pattern_other_struct_in_generic_runs",
                       &loaded, &diag),
        diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_typeinfo_free(types);
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag),
        diag.msg);
    TEST_ASSERT_EQUAL_INT64(10, v.as.i);
    velo_lang_loaded_free(&loaded);
}

/* gitea #604's other half: the LEGAL struct-pattern shapes still lower
 * natively and agree with the VM -- the subject's own struct and a sum
 * subject's variants; absolute stdout, not parity alone. */
static void
test_codegen_struct_pattern_legal_shapes(void)
{
    assert_codegen_out("struct_pattern_legal_shapes", "7\n304\n2\n40\n");
}

/* Gitea #609: `case Box(v):` on a `Box[int]` failed "unknown type 'T'" --
 * the checker read the GENERIC declaration's field types. Both backends,
 * absolute stdout; the shapes native once declined are parity cases. */
static void
test_codegen_struct_pattern_generic_struct(void)
{
    assert_codegen_out("struct_pattern_generic_struct",
                       "42\na 3\n21 7\n3 s\n4 2.5\n");
    /* The two shapes native used to decline (a literal on a generic `T` field,
     * a nested struct pattern over a generic field) lower since gitea #694. */
    assert_codegen("struct_pattern_generic_struct_nested");
    assert_case_vm_int("struct_pattern_generic_struct_nested", 52);
}

/* Gitea #610 (1): a `match` on a PROTOCOL-typed subject lowers natively (the
 * sum's tag+obj arm over the same velo_cgproto cell). Both backends, absolute
 * stdout: guard fall-through, enum-literal field, a None protocol value, a
 * call-result subject, a protocol-typed field in a method. */
static void
test_codegen_match_protocol_subject_native(void)
{
    assert_codegen_out("match_protocol_subject_native",
                       "700\n5\n99\n-1\n40\n99\nnone\nsq2\ntag 1\n"
                       "tagB>1 2\n2 105 0\n");
}

/* Gitea #693: a bare capture arm (`case x:`) on a protocol- or sum-typed
 * subject lowers natively, binding the whole cell. Both backends, absolute
 * stdout: last arm after struct arms, a guard, a None value, a sum subject, a
 * protocol method call, the capture passed to a task, and aliasing. */
static void
test_codegen_match_cell_capture_native(void)
{
    assert_codegen_out("match_cell_capture_native",
                       "700 6 6 18\n1 0\n9 1002 1004\nnone captured\n"
                       "50 100\n50 8\n8\n");
}

/* Gitea #610 (2): a NESTED struct sub-pattern (`case W(A(z), k):`) lowers
 * natively on a concrete-struct subject, two levels deep, over a generic
 * struct field and under a protocol subject; a None nested field matches no
 * nested pattern on either backend. */
static void
test_codegen_match_nested_struct_pattern_native(void)
{
    assert_codegen_out("match_nested_struct_pattern_native",
                       "1001\n6\n6\n3\n56\n8\n1008\n9\n2 6\n0 3\n");
    /* (3), gitea #692: the dead arms of a generic clone are folded away by
     * the checker, so the clone lowers -- a generic task and a generic
     * struct's method; the all-dead clone is left whole and still declines. */
    assert_codegen_out("match_generic_dead_arm_native", "1007\n23\n");
    assert_codegen_declines("match_generic_all_dead_declines", 11);
    /* Review pin: a live generic-pattern arm in a generic struct's method
     * clone is never folded (the live value 7 / "s", not the default). */
    assert_codegen_out("match_generic_struct_method_live_arm_native", "7 s\n");
}

/* Gitea #691 (#72 S4, DEC-72-S4-5): the native twin of the VM's UNREACHABLE
 * opcode. A TOTAL `match` (velo_ast_match_is_total: a catch-all arm or an
 * exhaustive enum) emits `velo_cgmatch_unreachable();` on its dead
 * fall-through edge in EVERY lowering -- sync, task goto machine, generator
 * step -- and a non-total match emits none (its fall-through is real). A
 * well-typed program never reaches the edge, so the pin is on the emitted C;
 * the corpus parity run proves the behaviour of every existing total match is
 * unchanged. */
static void
assert_unreachable_edges(const char *what, const char *src, int want)
{
    char *text = emit_program_text(src);
    TEST_ASSERT_NOT_NULL_MESSAGE(text, what);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        want, count_occurrences(text, "velo_cgmatch_unreachable();"), what);
    free(text);
}

static void
assert_unreachable_edges_case(const char *name, int want)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    assert_unreachable_edges(name, src, want);
    free(src);
}

static void
test_codegen_total_match_unreachable_edge(void)
{
    /* sync, struct subject, catch-all */
    assert_unreachable_edges(
        "struct subject",
        "\"\"\"m\"\"\"\nstruct A:\n    x: int\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    a: A = A(3)\n"
        "    mut r: int = 0\n    match a:\n        case A(7):\n"
        "            r = 1\n        case _:\n            r = 2\n    return r\n",
        1);
    /* sync, exhaustive enum with no wildcard (the flag-only totality) */
    assert_unreachable_edges(
        "enum exhaustive",
        "\"\"\"m\"\"\"\nenum C:\n    RED\n    GREEN\n\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n    c: C = C.GREEN\n"
        "    mut r: int = 0\n    match c:\n        case C.RED:\n"
        "            r = 1\n        case C.GREEN:\n            r = 2\n"
        "    return r\n",
        1);
    /* sync, int subject, NOT total: no edge */
    assert_unreachable_edges(
        "int not total",
        "\"\"\"m\"\"\"\ntask main() -> int:\n    \"\"\"d\"\"\"\n"
        "    mut r: int = 0\n    match r:\n        case 1:\n"
        "            r = 5\n        case 2:\n            r = 6\n    return r\n",
        0);
    /* protocol/sum subject (three total matches in the case) */
    assert_unreachable_edges_case("match_protocol_subject_native", 3);
    /* task goto machine: int and enum subjects with a parking arm */
    assert_unreachable_edges_case("match_park_arm", 1);
    assert_unreachable_edges_case("match_park_enum", 1);
    /* generator step (and its eager twin) over an int / error-union subject */
    assert_unreachable_edges_case("gen_lazy_match_arms", 2);
    assert_unreachable_edges_case("gen_lazy_match_eu", 2);
}

/* Gitea #694: a nested struct sub-pattern over a GENERIC struct's field
 * (`Gx(A(z))` over `Gx[A]`) lowers natively, the field's type read from the
 * checker's stamp on the sub-pattern, never by the annotation's type-variable
 * NAME. Absolute stdout on both backends; the two-parameter structs bound to
 * different structs (each arm reads the right field, either instantiation
 * order) and `gen694`, whose clone binds `S` while the pattern's struct names
 * its own `S`, are the negative controls for the by-name fallback. */
static void
test_codegen_match_generic_field_nested_native(void)
{
    assert_codegen_out("match_generic_field_nested_native",
                       "700\n50\n3\n-1\n10203\n10203\n-1\n15\n15\n");
}

/* DG3a lowers natively: the all-str fold picks velo_cgmin_str/
 * velo_cgmax_str (velo_cgstr_cmp — the ordering `<` already lowers
 * through), compiled and diffed against the VM. */
static void
test_codegen_minmax_str_native(void)
{
    assert_codegen("minmax_str_native");
    /* The ABSOLUTE half: parity alone proves agreement; only the expected
     * value proves the fold ORDERS (the recorded parity-blindness
     * lesson). */
    assert_case_vm_int("minmax_str_native", 42);
}

/* NESTED COMPREHENSION elements lower (X1 census XG2): the inner comp
 * builds a block-scoped velo__icomp<N> per outer iteration and appends
 * its pointer — the value a nested list literal appends (those already
 * lowered). Shadowed vars are correct BY block scoping; triple nesting
 * re-enters the same arm. Absolute expectations beside parity (the
 * recorded lesson). DN2 removed the inner's int-element fence — see
 * test_codegen_nested_comp_str_iterable_native, which is the decline
 * pin that moved to accepting. */
static void
test_codegen_nested_comprehension_native(void)
{
    assert_codegen("nested_comp_native");
    assert_case_vm_int("nested_comp_native", 626);
}

static void
test_codegen_nested_comprehension_triple(void)
{
    assert_codegen("nested_comp_triple_native");
    assert_case_vm_int("nested_comp_triple_native", 221);
}

/* COOP-DICT: `coop for` over dict KEYS lowers and agrees, for BOTH key
 * ctypes (CT_DICT_SI and CT_DICT_II reach the same arm from different
 * types), and so does the LAZY generator's indexed for-in over a dict — the
 * same one-line widening of coop_for_iter_ctype_ok admits both, so both are
 * pinned. All THREE dict ctypes ride the coop case (a review found
 * CT_DICT_STRUCT unpinned when only str and int keys were covered). The
 * absolute expectations matter more than the parity here: two loops that
 * visited nothing would agree perfectly. */
static void
test_codegen_coop_for_dict_keys_native(void)
{
    assert_codegen("coop_for_dict_keys_native");
    assert_case_vm_int("coop_for_dict_keys_native", 50711);
}

static void
test_codegen_lazy_gen_dict_keys_native(void)
{
    assert_codegen("lazy_gen_dict_keys_native");
    assert_case_vm_int("lazy_gen_dict_keys_native", 5);
}

/* DN3: the two new dunders LOWER and agree. Both print their observable
 * results as well as returning a computed int — for __neg__ because a sign
 * error on one component can cancel in a sum, and for __setitem__ because
 * the point is that the WRITE lands, which only a read-back shows. */
static void
test_codegen_neg_dunder_native(void)
{
    assert_codegen("neg_dunder_native");
    assert_case_vm_int("neg_dunder_native", -34);
}

static void
test_codegen_setitem_dunder_native(void)
{
    assert_codegen("setitem_dunder_native");
    assert_case_vm_int("setitem_dunder_native", 149);
}

/* min/max over CHARS lower and AGREE (DN2). The absolute half matters more
 * than usual here: parity alone would have passed the pre-DN2 VM against
 * itself, but the VM was returning the wrong winner — only an expected
 * VALUE catches that. */
static void
test_codegen_minmax_char_native(void)
{
    assert_codegen("minmax_char_native");
    assert_case_vm_int("minmax_char_native", 42);
}

/* THE PROMISE THIS TEST MADE, KEPT (DN2). It used to assert that a
 * str-iterable inner comprehension DECLINES, and its own comment said "then
 * this moves to accepting" when the var-type widening landed. It needed no
 * emitter work at all: the fence was stale FROM BIRTH (b235c9b added it in
 * the same commit as the hoisted-local change that obsoleted it). So the
 * test MOVED rather than being deleted — the only form that proves the
 * decline is gone instead of merely untested.
 *
 * Not a bare "it compiles": the case PRINTS the inner elements, because a
 * length count cannot see a representation bug in the element type — the
 * whole risk the old fence existed for. */
static void
test_codegen_nested_comp_str_iterable_native(void)
{
    assert_codegen("nested_comp_str_iter_native");
    assert_case_vm_int("nested_comp_str_iter_native", 4);
}

/* THE SHARED-SLOT PIN (XG2 review, four Blockers, one root), under the
 * scope rule (gitea #626): a comp var no longer shares a slot with a
 * same-named binding -- the inner bound reads the task's n every time
 * (333), n and p keep 3 and 5. 333532 = lens*1000 + p*100 + n*10 +
 * len(q). Kept a parity row: block-scoping attempts diverged here. */
static void
test_codegen_nested_comp_shared_slot(void)
{
    assert_codegen("nested_comp_shared_slot");
    assert_case_vm_int("nested_comp_shared_slot", 333532); /* raw VM int */
}

static void
test_codegen_nested_comp_set_inner(void)
{
    assert_codegen("nested_comp_set_inner");
    assert_case_vm_int("nested_comp_set_inner", 22);
}

/* A DICT inner is a velo_cgdict[_ii]*, which the list-element temp
 * cannot hold — DECLINES with its own named rule (review-measured
 * uncompilable C without the kind check). */
static void
test_codegen_nested_comp_dict_inner_declines(void)
{
    static const char *src =
        "\"\"\"m\"\"\"\n"
        "task main() -> int:\n    \"\"\"d\"\"\"\n"
        "    m: List[Dict[int, int]] = "
        "[{y: y * 2 for y in range(3)} for x in range(2)]\n"
        "    return len(m)\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, crc,
                                  "a dict inner comp must decline");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* DG4 lowers natively: `a % b` on a struct is an ordinary method call
 * by the time a backend sees the tree. 17 % 5 = 2. */
static void
test_codegen_mod_dunder_native(void)
{
    assert_codegen("mod_dunder_native");
    assert_case_vm_int("mod_dunder_native", 2);
}

/* CONST GENERICS (gitea #49 T1). Every one of these pins an ABSOLUTE value
 * as well as backend agreement: a clone-identity bug collapses two
 * instantiations onto one body, and both backends would then agree on the
 * same wrong answer. */
static void
test_codegen_constgen_two_values(void)
{
    assert_codegen("constgen_two_values");
    assert_case_vm_int("constgen_two_values", 32);
}

static void
test_codegen_constgen_mixed_type_and_value(void)
{
    assert_codegen("constgen_mixed_type_and_value");
    assert_case_vm_int("constgen_mixed_type_and_value", 32);
}

static void
test_codegen_constgen_bounded_unroll(void)
{
    assert_codegen("constgen_bounded_unroll");
    assert_case_vm_int("constgen_bounded_unroll", 78);
}

static void
test_codegen_constgen_negative_and_zero(void)
{
    assert_codegen("constgen_negative_and_zero");
    assert_case_vm_int("constgen_negative_and_zero", 30);
}

/* ARRAY[T] — the de-box pilot (gitea #49 T3). Every case pins an ABSOLUTE
 * value beside backend agreement, because agreement alone cannot see a
 * fault in the SHARED source both backends read: the conversions live in
 * one `dtype.h`, so a narrowing that rounds the wrong way rounds it wrong
 * on both sides and the parity diff stays green. */
static void
test_codegen_array_f32_fill_sum(void)
{
    assert_codegen("array_f32_fill_sum");
    assert_case_vm_int("array_f32_fill_sum", 28);
}

static void
test_codegen_array_int_wrap(void)
{
    assert_codegen("array_int_wrap");
    /* I16: 40000 -> -25536 and -40000 -> 25536 (they cancel); U8: 300 -> 44
     * and -1 -> 255; I8: 200 -> -56. 0 + 299 - 56. */
    assert_case_vm_int("array_int_wrap", 243);
}

static void
test_codegen_array_f16_bf16_round_trip(void)
{
    assert_codegen("array_f16_bf16_round_trip");
    /* 1.1 -> 1126/1024 in F16, 141/128 in BF16. The two DIFFER, which is
     * what proves the storage format is doing the rounding rather than the
     * value riding through as a double. */
    assert_case_vm_int("array_f16_bf16_round_trip", 1126141);
}

/* THE T3 CROSSING SLICE (gitea #111): an `Array`/`Tensor` at a STRUCT FIELD, a
 * SPAWN ARGUMENT, a SPAWNED RESULT and a `select` capture. Every case pins an
 * ABSOLUTE value, and each absolute value is chosen so that a SHARED pointer
 * (the defect the v1 fence existed to prevent) would answer differently:
 * mutate on the receiving side and read the sender's own copy back, or mutate
 * an awaited result after the child's arena is gone. Parity alone cannot see
 * it — a shared pointer agrees with itself right up until the arena is
 * reused, which is why the ASan sweep (tools/parity-asan.sh) is part of this
 * slice's evidence rather than an extra. */
static void
test_codegen_array_cross_struct_field(void)
{
    assert_codegen("array_cross_struct_field");
    /* The child sees 90 and adds n=7 -> 97; the PARENT's own array is
     * untouched (3 and 4), which is the whole assertion. A shared block would
     * answer 9034. */
    assert_case_vm_int("array_cross_struct_field", 9734);
}

static void
test_codegen_array_cross_spawn_arg(void)
{
    assert_codegen("array_cross_spawn_arg");
    /* 60 in the child, still 2 in the parent. */
    assert_case_vm_int("array_cross_spawn_arg", 602);
}

static void
test_codegen_array_cross_spawn_result(void)
{
    assert_codegen("array_cross_spawn_result");
    /* The owner WRITES b[3] after the join — legal only because the awaited
     * block is its own. 5 and 9. */
    assert_case_vm_int("array_cross_spawn_result", 59);
}

static void
test_codegen_tensor_cross_all_positions(void)
{
    assert_codegen("tensor_cross_all_positions");
    /* 4 read through the argument, 4 still in the parent's struct field, 6
     * built in the child and read back through its result. */
    assert_case_vm_int("tensor_cross_all_positions", 446);
}

static void
test_codegen_array_cross_half_formats(void)
{
    assert_codegen("array_cross_half_formats");
    /* 1.1 -> 1126/1024 in F16 and 141/128 in BF16 — the SAME two numbers
     * array_f16_bf16_round_trip pins in-task. Reading them after a crossing
     * is what proves each field's block was copied at its own element WIDTH
     * (2 bytes each here, but different values), not memcpy'd at some shared
     * size. */
    assert_case_vm_int("array_cross_half_formats", 1126141);
}

static void
test_codegen_array_cross_model_shaped(void)
{
    assert_codegen("array_cross_model_shaped");
    /* THE FLAGSHIP SHAPE (docs/classifier-app-design.md §1.2 / §3 G1):
     * `load_model(...) -> Model ! LoadError` where Model carries an
     * Array[F32] beside a float and a List[str]. weights[0]=3, weights[3]=2,
     * bias*2=1, len(vocab)=2. */
    assert_case_vm_int("array_cross_model_shaped", 3212);
}

static void
test_codegen_tensor_cross_view_materialized(void)
{
    assert_codegen("tensor_cross_view_materialized");
    /* A TRANSPOSED view crosses: v[2,1] is t[1,2] = 7 and v[0,1] is t[1,0] =
     * 4. The receiving side indexes a COMPACT [3,2] block, so this also pins
     * that the materialization preserves the view's own shape rather than the
     * base's. */
    assert_case_vm_int("tensor_cross_view_materialized", 74);
}

static void
test_codegen_array_cross_select_capture(void)
{
    assert_codegen("array_cross_select_capture");
    /* The fast arm wins: 2 * 10. The LOSING arm still minted a region nobody
     * adopts — reclaimed by velo_region_destroy_if_unadopted, which only the
     * ASan sweep can see. */
    assert_case_vm_int("array_cross_select_capture", 20);
}

/* THE TRANSITIVELY-ADMITTED ROUTES (review finding). Lifting the struct-FIELD
 * fence admits an `Array`/`Tensor` wherever a STRUCT may go, which is a wider
 * change than the four positions this slice names — and those routes use
 * DIFFERENT copy machinery from the eight cases above. Pinned rather than
 * assumed. */
static void
test_codegen_array_in_struct_over_chan(void)
{
    assert_codegen("array_in_struct_over_chan");
    /* A heap envelope over standalone holder pools, not the result future's
     * region — the one transport nothing else here exercises, and the reason
     * chan_holder_t's seventh value pool is load-bearing rather than
     * reserved. */
    assert_case_vm_int("array_in_struct_over_chan", 37);
}

static void
test_codegen_array_in_struct_container_routes(void)
{
    assert_codegen("array_in_struct_container_routes");
    /* A List[W] goes through the generated <pfx><S>__rec worker and a
     * Dict[str, W] through its own; 5 + 2 = 7, then 5. */
    assert_case_vm_int("array_in_struct_container_routes", 75);
}

static void
test_codegen_tensor_crossed_view_reshapes(void)
{
    assert_codegen("tensor_crossed_view_reshapes");
    /* THE ONE OBSERVABLE CONSEQUENCE of materializing a view at a crossing:
     * the transposed view cannot be reshaped where it is built, but the copy
     * that crossed is contiguous and can. docs/lang/README.md promises this,
     * so it is pinned. */
    assert_case_vm_int("tensor_crossed_view_reshapes", 7);
}

/* THE C1b CROSSING POSITIONS (gitea #111): a fallible child's BARE Array ok
 * half, and a CONTAINER ELEMENT. Same evidence discipline as the C1a block
 * above — each expectation is chosen so a SHARED block answers differently,
 * and the ASan sweep (tools/parity-asan.sh, plus examples/
 * array_cross_container.velo inside the gated corpus) covers the two shapes
 * no expectation can reach: a never-awaited ok half and a losing select arm.
 */
static void
test_codegen_array_cross_eu_ok_half(void)
{
    assert_codegen("array_cross_eu_ok_half");
    /* The ok arm ran (1), the child's block reads 5 and 2, and the owner's
     * own write after the Domain reads back 9 — which it could not if the ok
     * half were the dead child's pointer. */
    assert_case_vm_int("array_cross_eu_ok_half", 1529);
}

static void
test_codegen_array_cross_eu_err_half(void)
{
    assert_codegen("array_cross_eu_err_half");
    /* The error arm, so the ok-half copy sits on the side of the `is_err`
     * guard that is NOT taken: 7 * 10. */
    assert_case_vm_int("array_cross_eu_err_half", 70);
}

static void
test_codegen_array_cross_eu_sync_call(void)
{
    assert_codegen("array_cross_eu_sync_call");
    /* The sync-call-to-async admission, both halves: 6 * 10 + 3. */
    assert_case_vm_int("array_cross_eu_sync_call", 63);
}

static void
test_codegen_array_cross_eu_bang_unwrap(void)
{
    assert_codegen("array_cross_eu_bang_unwrap");
    /* `!` at task top: 4 * 10 + 8 = 48 on the ok path, then * 10 + 3. */
    assert_case_vm_int("array_cross_eu_bang_unwrap", 483);
}

static void
test_codegen_list_of_array_cross_both_ways(void)
{
    assert_codegen("list_of_array_cross_both_ways");
    /* THE PER-ELEMENT PROOF. The child writes 90 and 80 into the list it
     * RECEIVED; the parent still reads its own 3 and 4. A raw slot dup
     * (velo_cglist_i64_dup) shares every block and answers 909080. */
    assert_case_vm_int("list_of_array_cross_both_ways", 908034);
}

static void
test_codegen_dict_of_tensor_cross(void)
{
    assert_codegen("dict_of_tensor_cross");
    /* The dict VALUE axis: 90 in the child's copy, still 3 in the sender's,
     * and one key survives the crossing. */
    assert_case_vm_int("dict_of_tensor_cross", 9031);
}

static void
test_codegen_list_of_array_struct_field(void)
{
    assert_codegen("list_of_array_struct_field");
    /* A container-of-blocks STRUCT FIELD, through the generated copy: 90 + 6
     * in the child, still 5 in the sender's own. */
    assert_case_vm_int("list_of_array_struct_field", 965);
}

static void
test_codegen_list_of_array_half_format(void)
{
    assert_codegen("list_of_array_half_format");
    /* An F16 ELEMENT: 4 and 3 in the child's copy, still 2 in the sender's.
     * The element is 2 bytes wide, which is what makes the slot contract's
     * "the slot holds the DESCRIPTOR" reading load-bearing rather than
     * cosmetic. */
    assert_case_vm_int("list_of_array_half_format", 432);
}

static void
test_codegen_array_dynamic_len(void)
{
    assert_codegen("array_dynamic_len");
    assert_case_vm_int("array_dynamic_len", 516);
}

static void
test_codegen_array_augmented(void)
{
    assert_codegen("array_augmented");
    assert_case_vm_int("array_augmented", 24);
}

/* gitea #72 S3a: the tensor arms read an int operand as `.as.i` by its static
 * kind, so a bool operand is B2I-converted at compile time (base VM read
 * `True` as 0 and faulted on `axis=True`); the Array store reads the value by
 * the kind VELO_STORE_ARG carries (a widened int, an augmented store). */
static void
test_codegen_array_bool_operands_widened_store(void)
{
    assert_codegen("array_bool_operands_widened_store");
    assert_case_vm_int("array_bool_operands_widened_store", 15175119);
}

static void
test_codegen_array_odd_len_f16(void)
{
    assert_codegen("array_odd_len_f16");
    assert_case_vm_int("array_odd_len_f16", 217);
}

static void
test_codegen_array_dtype_names_contextual(void)
{
    assert_codegen("array_dtype_names_contextual");
    assert_case_vm_int("array_dtype_names_contextual", 13);
}

static void
test_codegen_array_folded_length(void)
{
    assert_codegen("array_folded_length");
    assert_case_vm_int("array_folded_length", 85);
}

/* THE DEVICE TAG LOWERS TO NOTHING (gitea #49 T6-1, naming.md R14).
 *
 * `device=host` is a TYPE-level tag with no runtime value: neither backend
 * learns the field, because neither can be handed a non-host tensor —
 * `host` is the only value the bracket accepts and every other device is a
 * compile error. This runs the tagged spelling through real kernel work (an
 * elementwise binop, a matmul, a reduce, a view-free index in both
 * directions, and a tagged PARAMETER called with an untagged argument) and
 * diffs native against the VM. The emitted C for the tagged and untagged
 * spellings of the same program was MEASURED byte-identical modulo the file
 * stem, which is the "no backend change" claim in its strongest form; this
 * case is what keeps it true. */
static void
test_codegen_device_host_tag_lowers_unchanged(void)
{
    assert_codegen("device_host_tag_lowers_unchanged");
    assert_case_vm_int("device_host_tag_lowers_unchanged", 34);
}

/* `Tensor[T, [dims]]` AND ZERO-COPY VIEWS (gitea #49 phase T4).
 *
 * Every expectation is ABSOLUTE, for T3's reason and one more of T4's own:
 * a view is an arithmetic claim about strides and offsets, and a view that
 * COPIED would agree with these on shape, length and element count. Only
 * the aliasing cases can tell the two apart, so they carry the design. */
static void
test_codegen_tensor_construct_index(void)
{
    assert_codegen("tensor_construct_index");
    assert_case_vm_int("tensor_construct_index", 12233);
}

static void
test_codegen_tensor_view_aliasing(void)
{
    assert_codegen("tensor_view_aliasing");
    assert_case_vm_int("tensor_view_aliasing", 7891);
}

static void
test_codegen_tensor_view_reads(void)
{
    assert_codegen("tensor_view_reads");
    assert_case_vm_int("tensor_view_reads", 428);
}

static void
test_codegen_tensor_slice_of_slice_and_negative(void)
{
    assert_codegen("tensor_slice_of_slice_and_negative");
    assert_case_vm_int("tensor_slice_of_slice_and_negative", 472);
}

static void
test_codegen_tensor_slice_step(void)
{
    assert_codegen("tensor_slice_step");
    assert_case_vm_int("tensor_slice_step", 85173);
}

static void
test_codegen_tensor_slice_step_axis0_only(void)
{
    assert_codegen("tensor_slice_step_axis0_only");
    assert_case_vm_int("tensor_slice_step_axis0_only", 223212);
}

static void
test_codegen_tensor_array_is_rank_one(void)
{
    assert_codegen("tensor_array_is_rank_one");
    assert_case_vm_int("tensor_array_is_rank_one", 2121);
}

/* DEC-49-WIDEN, cross-backend. 30 (the fixed block as an argument), 39 and
 * 39 (through the dynamic local and back out through the dynamic return
 * slot, both AFTER the write through the widened alias), 14 (a rank-1
 * Tensor spelling, which is the same type and widens for the same reason)
 * and 8 (a T5 kernel over a dynamic receiver). THE THIRD FIELD IS THE
 * ALIASING HALF, and only the third: a widening that COPIED would still put
 * 10 in the copy and print 39 for the second, but `r` re-reads the ORIGINAL
 * through the return slot and would drop back to 30. */
static void
test_codegen_array_widen_to_dynamic(void)
{
    assert_codegen("array_widen_to_dynamic");
    assert_case_vm_int("array_widen_to_dynamic", 303939148);
}

static void
test_codegen_tensor_f16_narrowing_2d(void)
{
    assert_codegen("tensor_f16_narrowing_2d");
    /* 1126/1024 (F16) and 141/128 (BF16), and the third field is the same
     * F16 value written through a rank-1 VIEW — the narrowing is a property
     * of the storage format, not of which alias the write went through. */
    assert_case_vm_int("tensor_f16_narrowing_2d", 1126142126);
}

static void
test_codegen_tensor_odd_shapes(void)
{
    assert_codegen("tensor_odd_shapes");
    assert_case_vm_int("tensor_odd_shapes", 8093);
}

static void
test_codegen_tensor_rank_three_and_augmented(void)
{
    assert_codegen("tensor_rank_three_and_augmented");
    assert_case_vm_int("tensor_rank_three_and_augmented", 1120);
}

/* THE READ-MODIFY-WRITE'S EVALUATION COUNT, which the rank-3 case above
 * cannot see because its indices are literals. Each index component PRINTS,
 * so the two backends' OUTPUT diverges the moment either evaluates one
 * twice — and that is what assert_codegen diffs. The VM's first arm
 * re-pushed the whole multi-index instead of peeking through it (the C
 * backend spills it into one temp array), which printed "bump 1" twice
 * against native's once. */
static void
test_codegen_tensor_augmented_index_evaluated_once(void)
{
    assert_codegen("tensor_augmented_index_evaluated_once");
    assert_case_vm_int("tensor_augmented_index_evaluated_once", 798);
}

/* THE VIEW NAMES RESERVE NOTHING IN GLOBAL SCOPE — a task and a local named
 * after the three views, beside real views. The claim docs/lang/naming.md
 * makes for them, as a program; typecheck.velo's `tensor_view_names_free`
 * carries the `x.slice[0](3)` half that cannot lower natively. */
/* SYMBOLIC DIMENSIONS (gitea #49 T4b / #50 N1) — the runnable half.
 *
 * ABSOLUTE VALUES, not "it compiled". An inference that bound the wrong
 * extent produces a program that compiles, runs, and answers wrongly — the
 * class this project pays most for — so every case here computes a number
 * that changes if any dimension is bound wrong, including the transposition
 * M <-> N, which preserves the element count and would survive a size-only
 * check. */
static void
test_codegen_symdim_matmul_inferred(void)
{
    assert_codegen("symdim_matmul_inferred");
    assert_case_vm_int("symdim_matmul_inferred", 25354);
}

static void
test_codegen_symdim_return_shape_flows(void)
{
    assert_codegen("symdim_return_shape_flows");
    assert_case_vm_int("symdim_return_shape_flows", 4236);
}

static void
test_codegen_symdim_array_rank_one_infers(void)
{
    assert_codegen("symdim_array_rank_one_infers");
    assert_case_vm_int("symdim_array_rank_one_infers", 835);
}

/* ONE CLONE FOR BOTH SPELLINGS, and the emitted-C DEFINITION COUNT is the
 * only thing that can say so: `dims(t)` and `dims[3, 2](t)` return the same
 * number whether they reach one clone or two, so the runnable value alone
 * would pass on a duplicate. The T1 case
 * `constgen_folded_value_is_one_clone` pins the same property across three
 * spellings of one VALUE; this pins it across the INFERRED and the EXPLICIT
 * route to that value, which is the compatibility promise T4b makes. */
static void
test_codegen_symdim_explicit_and_inferred_are_one_clone(void)
{
    assert_codegen("symdim_explicit_and_inferred_are_one_clone");
    assert_case_vm_int("symdim_explicit_and_inferred_are_one_clone", 99);

    char *src =
        velo_case("codegen", "symdim_explicit_and_inferred_are_one_clone");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    static char buf[512 * 1024];
    emit_c_text(prog, buf, sizeof buf);
    /* ONE clone means exactly two occurrences of the signature token: one
     * prototype (`;`-terminated) and one definition (body-opening) — never
     * two of either. The pattern deliberately omits the `int64_t ` return
     * type prefix (gitea #233): the prototype keeps it on the same line as
     * the name, the definition puts it on its own line (this file's
     * standing convention for every function definition), so a search
     * anchored on the name+params alone counts both shapes without
     * encoding which one is which. */
    int ndef = 0;
    for (const char *p = buf;
         (p = strstr(p, "velo_user_dims___G___n3___G___n2("
                        "velo_arena_t *velo__arena,")) != NULL;
         p++) {
        ndef++;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(2, ndef,
                                  "dims(t) and dims[3, 2](t) must be ONE "
                                  "clone — one prototype and one "
                                  "definition, not two of each");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

static void
test_codegen_tensor_view_names_are_not_global(void)
{
    assert_codegen("tensor_view_names_are_not_global");
    assert_case_vm_int("tensor_view_names_are_not_global", 31);
}

/* ITER-ARRAY (gitea #78/#80, DEC-ITER-3) — `for x in <rank-1
 * Array/Tensor>`. See the cases' own doc comments in codegen.velo for the
 * pin methodology (an absolute value, not just a native==VM diff — a
 * matched regression on both backends would pass a diff-only check). */
static void
test_codegen_array_iter_rank1_sum_f32(void)
{
    /* FRACTIONAL elements (review finding): int(9.0) == 9 only under the
     * real float widening — a float-vs-int class mixup answers int(7.0)
     * from truncating every element first (0+1+2+4). */
    assert_codegen("array_iter_rank1_sum_f32");
    assert_case_vm_int("array_iter_rank1_sum_f32", 9);
}

static void
test_codegen_array_iter_rank1_sum_i32(void)
{
    assert_codegen("array_iter_rank1_sum_i32");
    assert_case_vm_int("array_iter_rank1_sum_i32", 100);
}

static void
test_codegen_array_iter_strided_view_odometer(void)
{
    /* THE ODOMETER PIN: 2468 is the position-weighted checksum of the
     * LOGICAL order [0, 2, 4, 6, 8]; a flat-storage-order scan of the same
     * view would read [0, 1, 2, 3, 4] and check in at 1234 instead. */
    assert_codegen("array_iter_strided_view_odometer");
    assert_case_vm_int("array_iter_strided_view_odometer", 2468);
}

static void
test_codegen_array_iter_coop(void)
{
    assert_codegen("array_iter_coop");
    assert_case_vm_int("array_iter_coop", 15);
}

static void
test_codegen_array_iter_gen_lazy(void)
{
    assert_codegen("array_iter_gen_lazy");
    assert_case_vm_int("array_iter_gen_lazy", 12);
}

static void
test_codegen_array_iter_comprehension(void)
{
    /* native_comprehension_ok's own inline copy of the ctype set (review
     * finding): a THIRD independent copy ITER-ARRAY's first pass missed
     * folding into coop_for_iter_ctype_ok, which over-declined this exact
     * shape while the equivalent `for` statement lowered. */
    assert_codegen("array_iter_comprehension");
    assert_case_vm_int("array_iter_comprehension", 18);
}

static void
test_codegen_tensor_dtype_names_contextual(void)
{
    assert_codegen("tensor_dtype_names_contextual");
    assert_case_vm_int("tensor_dtype_names_contextual", 906);
}

static void
test_codegen_tensor_folded_extents(void)
{
    assert_codegen("tensor_folded_extents");
    assert_case_vm_int("tensor_folded_extents", 35);
}

/* Counts occurrences of @p sig (a `name(params)` token, no return type) in
 * @p buf that are DEFINITIONS rather than forward declarations — decided by
 * what follows the token once whitespace is skipped: a `{` is a definition
 * (this file's printer always opens a function body on the next line, but
 * the check does not depend on exactly how much whitespace or how many
 * newlines separate them), anything else (a `;` for an ordinary forward
 * declaration) is not counted. Whitespace-tolerant on purpose (gitea #233):
 * a prototype and a definition share this exact substring, so counting the
 * bare substring the way the old (clang-format-shaped) tests did cannot
 * tell the two apart without also depending on a particular formatting. */
static int
count_c_definitions(const char *buf, const char *sig)
{
    int n = 0;
    const char *p = buf;
    size_t siglen = strlen(sig);
    while ((p = strstr(p, sig)) != NULL) {
        const char *q = p + siglen;
        while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') {
            q++;
        }
        if (*q == '{') {
            n++;
        }
        p += 1;
    }
    return n;
}

/* CANONICALIZATION, pinned where it is actually visible: `box[8]`,
 * `box[4 + 4]` and `box[SIZE]` must emit ONE definition, not three.
 *
 * The value (24) alone cannot see this — three identical clones would sum
 * to 24 just as happily — so the pin is the emitted C: exactly one
 * definition of `velo_user_box___G___n8` and no clone under any other
 * value's name. That the three spellings AGREE is the fold; that they share
 * a body is the clone cache keying on the folded value. */
static void
test_codegen_constgen_folded_value_is_one_clone(void)
{
    assert_codegen("constgen_folded_value_is_one_clone");
    assert_case_vm_int("constgen_folded_value_is_one_clone", 24);

    char *src = velo_case("codegen", "constgen_folded_value_is_one_clone");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    static char buf[512 * 1024];
    emit_c_text(prog, buf, sizeof buf);
    /* The DEFINITION, not the prototype: see count_c_definitions. */
    int ndef = count_c_definitions(buf, "velo_user_box___G___n8(void)");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, ndef,
                                  "box[8] / box[4 + 4] / box[SIZE] must be ONE "
                                  "clone, emitted once");
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo_user_box___G___n4"), buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* gitea #233 review round 2 Should-fix pin (1): a program with 12 DISTINCT
 * dummy `@extern` angle headers, a 13th `@extern` row genuinely naming
 * `<stdlib.h>`, and an async body that separately wants `<stdlib.h>` for
 * its own reason — the reviewer's repro shape, scaled past the OLD (silent-
 * drop) cap of 8. Both `#include <stdlib.h>` requests must resolve to the
 * SAME registry entry: exactly one line in the emitted C, and the program
 * must still COMPILE and RUN correctly (assert_codegen: parity against the
 * VM). See count_c_definitions' sibling reasoning — this counts a whole
 * LINE, not a definition head, so it is anchored on both the leading and
 * trailing newline: a naive substring count would also match this very
 * comment once it is reflowed into the emitted C (measured — the first
 * draft of this case's own docstring did exactly that). */
static void
test_codegen_sys_headers_many_extern_dedup(void)
{
    assert_codegen("sys_headers_many_extern_dedup");
    assert_case_vm_int("sys_headers_many_extern_dedup", 42);

    char *src = velo_case("codegen", "sys_headers_many_extern_dedup");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    static char buf[512 * 1024];
    emit_c_text(prog, buf, sizeof buf);
    int n = 0;
    const char *needle = "\n#include <stdlib.h>\n";
    for (const char *p = buf; (p = strstr(p, needle)) != NULL; p += 1) {
        n++;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, n,
        "12 dummy @extern headers + a 13th naming <stdlib.h> + an async "
        "body's own <stdlib.h> request must share ONE registry entry, not "
        "duplicate the line");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* gitea #305 follow-up: the sibling of the dedup pin just above for a
 * QUOTED header and the `@native`-row cheader loop instead of
 * `emit_extern_includes` — `datetime`'s `realtime_ns` row names
 * `cheader="velo/timer.h"` and a `sleep` separately makes
 * `native_has_async` want the identical header from its own fixed push.
 * Before this pin's own fix (rewiring that loop through the shared
 * cg_sys_header_seen registry instead of a local array), this emitted the
 * line TWICE. Same counting technique as sys_headers_many_extern_dedup's
 * own (anchored on both newlines, so this comment's own reflowed text
 * cannot match it). */
static void
test_codegen_sys_headers_native_async_dedup(void)
{
    /* Imports `datetime` (a real stdlib module), so this needs the REAL
     * loader, not the direct-parse harness sys_headers_many_extern_dedup's
     * own text-count half uses — the direct parser resolves no import at
     * all ("unknown function 'now'"). assert_codegen_loaded_pure covers
     * native==VM parity; the manual velo_case_load below re-emits through
     * the SAME loader to inspect the text, mirroring test_codegen_macro_
     * procedural_hygiene_renames_only_the_macro_local's own pattern. */
    assert_codegen_loaded_pure("sys_headers_native_async_dedup");
    assert_case_vm_int("sys_headers_native_async_dedup", 11);

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "sys_headers_native_async_dedup", &loaded,
                       &diag),
        diag.msg);

    static char buf2[512 * 1024];
    emit_c_text(loaded.merged, buf2, sizeof buf2);
    int n2 = 0;
    const char *needle2 = "\n#include \"velo/timer.h\"\n";
    for (const char *p = buf2; (p = strstr(p, needle2)) != NULL; p += 1) {
        n2++;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, n2,
        "the @native row's own cheader loop and native_has_async's fixed "
        "push must share ONE registry entry for \"velo/timer.h\", not "
        "duplicate the line");
    velo_lang_loaded_free(&loaded);
}

/* gitea #233 review round 2 Should-fix pin (2): 65 DISTINCT `@extern` angle
 * headers — one past VELO_CG_MAX_SYS_HEADERS (64) — must DECLINE native
 * codegen with the loud, positioned diagnostic, never a silent duplicate
 * and never a crash. The VM still runs the program and answers 1 (it never
 * reads `header=` at all), so assert_codegen_declines is exactly the right
 * shape: it demands the VM succeed and codegen FAIL, and this asserts the
 * diagnostic's exact text on top of that. */
static void
test_codegen_sys_headers_overflow_declines(void)
{
    assert_codegen_declines("sys_headers_overflow_declines", 1);

    char *src = velo_case("codegen", "sys_headers_overflow_declines");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    velo_lang_eval_diag_t diag = {0};
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t rc = velo_lang_codegen_c(prog, sink, &diag);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, rc, "sys_headers_overflow");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "too many distinct system headers (max 64)", diag.msg, diag.msg);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* A const-generic task IMPORTED from another module, instantiated at two
 * values by its importer. The clone is minted in the MERGED program, and
 * its mangled name carries the value where a module-qualified name carries
 * the module — two different joint families meeting on one symbol, which is
 * exactly the collision mangle.h exists to prevent. 6 * 4 + 6 * 2 = 36. */
static void
test_codegen_constgen_cross_module(void)
{
    static const char lib_src[] =
        "\"\"\"A const-generic task another module instantiates.\"\"\"\n"
        "\n"
        "task scale[N: int](x: int) -> int:\n"
        "    \"\"\"Multiplies by N.\"\"\"\n"
        "    return x * N\n";
    static const char main_src[] =
        "\"\"\"Instantiate an imported const-generic task.\"\"\"\n"
        "from velo_cgenmod_lib import scale\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"6*4 + 6*2 = 36.\"\"\"\n"
        "    return scale[4](6) + scale[2](6)\n";

    /* The sibling module the import resolves to, beside the main in the
     * cwd. Its name is unique to this binary, so `ctest -j` shares no
     * collision. */
    FILE *lib = fopen("velo_cgenmod_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_cgenmod", &loaded, &diag);
    (void)remove("velo_cgenmod_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "constgen_cross_module");
    velo_lang_loaded_free(&loaded);
}

/* EMB5's `main(args: str)` in PROGRAM mode, differentially: the VM and the
 * compiled binary must produce the same argument line from the same words.
 *
 * BOTH ARMS FROM ONE SOURCE. The empty arm is not a formality — it is the
 * arm every other program in the corpus runs under, so a prologue that
 * dereferenced an unset recording would take the whole suite down rather
 * than this case alone; running it here says so deliberately. The non-empty
 * arm is the one that can catch a JOIN disagreement, and it can only catch
 * it because the two sides build their recordings differently: the harness
 * records the words directly for the VM, while the binary's driver records
 * what the shell gave it, minus argv[0]. Dropping the wrong element, or
 * joining with the wrong separator, diverges here. (Measured before the
 * driver was fixed: native printed `[]` against the VM's `[one two]` — the
 * pre-existing `sys.args` divergence this case would also have caught.) */
void
test_codegen_entry_argument_line(void)
{
    /* No arguments: the empty line, on both sides. */
    assert_codegen("entry_args_line");
    /* Two words: the join rule, on both sides. */
    static char *const words[] = {(char *)"one", (char *)"two"};
    assert_codegen_args("entry_args_line", words, 2);
    /* THE ASYNC ENTRY, which is a DIFFERENT emitter — the parameter is a
     * task-struct member restored at every resume, not a local, so it has
     * its own fill in codegen_async.c's start-once block. Missing that fill
     * did not fail to compile; it left the member NULL and the program
     * segfaulted (parity rc=139), so the sync rows above could not have
     * caught it. Both arms again: empty, then the join. */
    assert_codegen("entry_args_line_async");
    assert_codegen_args("entry_args_line_async", words, 2);
    /* THE MODULE CASE, COMPILED AND RUN AS AN ORDINARY PROGRAM. Its own
     * docstring claims this, and until this row existed the claim was
     * false: the case's only reader emitted it into a tmpfile and strstr'd
     * the text, and `cases_registered` is satisfied by NAMING alone, so
     * nothing could see the difference. Running it here is also the
     * property the module mode rests on — the module surface is APPENDED to
     * `--emit-c`'s unit, so the same source must lower, compile and answer
     * identically with no factory in the picture. */
    assert_codegen("emit_module_passes_the_argument_line");
    assert_codegen_args("emit_module_passes_the_argument_line", words, 2);
    /* AN ENTRY THAT IGNORES THE LINE. assert_codegen COMPILES the generated
     * C, which is the whole point here: this case's failure mode is not a
     * wrong answer but a unit that does not build, and `--emit-c` exits 0
     * on that. It is the only corpus program with an unused `args` — every
     * other one prints it — so without this row the guard is unpinnable. */
    assert_codegen("entry_args_line_unused");
    assert_codegen_args("entry_args_line_unused", words, 2);
}

/* `main(args: List[str])` (gitea #125): argv as a LIST, one element per
 * argument -- a SEPARATE emitter path on both backends from EMB5's `str`
 * form above (vm.c's entry_takes_args_list, codegen.c's entry_args_is_list
 * arm), built from the SAME recorded argv. Both arms: empty (the shape every
 * argless case in the corpus already exercises for `str`, run here for
 * `List[str]` too), then the count+join the actual words exercise. */
void
test_codegen_entry_argument_list(void)
{
    assert_codegen("entry_args_list");
    static char *const words[] = {(char *)"one", (char *)"two"};
    assert_codegen_args("entry_args_list", words, 2);
    /* THE MODULE CASE'S BODY, COMPILED AND RUN AS AN ORDINARY PROGRAM —
     * mirrors test_codegen_entry_argument_line's own emit_module_passes_
     * the_argument_line row: the module surface is APPENDED to --emit-c's
     * unit, so this proves the SAME source
     * test_emit_module_tokenizes_the_argument_line reads as text also
     * lowers, compiles and answers correctly with no factory in the
     * picture (over PROGRAM mode's own OS-argv fill, not the module-mode
     * tokenizer — the module test is the only one that can see which of
     * the two this case's OWN emitted unit used). */
    assert_codegen("emit_module_tokenizes_the_argument_line");
    assert_codegen_args("emit_module_tokenizes_the_argument_line", words, 2);
}

/* `main(argv: List[str])` when a SYNC CALL makes `main` itself ASYNC (gitea
 * #182): codegen_async.c's start-once block used to have no fill for this
 * shape at all — program_is_native's own gate declined it outright ("only
 * for a plain sync entry"), and lifting the fence with no fill would have
 * fallen through to the `str` arm and written a `velo_cgstr *` into a
 * `velo_list_i64 *` member (GENERATED C DID NOT COMPILE, measured). These
 * rows prove the async entry now builds the SAME list the sync entry does,
 * across every way gitea #178 can make `main` async: a callee that opens
 * its own Domain, one that merely parks, a direct spawn/await in `main`'s
 * own body (with a read on both sides of the resulting park, proving the
 * persisted member survives the resume), an argv element crossing into a
 * spawned child, and `sys.args()` used beside the List[str] parameter in
 * the same async main. Each: the empty arm (no extra words) plus the
 * count+join the actual words exercise — entry_args_list's own two arms
 * above, repeated for every async reachability path into the shared
 * emit_entry_argv_list_fill helper. */
void
test_codegen_entry_argument_list_async(void)
{
    static char *const words[] = {(char *)"one", (char *)"two"};
    assert_codegen("entry_args_list_async");
    assert_codegen_args("entry_args_list_async", words, 2);
    assert_codegen("entry_args_list_async_plain_callee");
    assert_codegen_args("entry_args_list_async_plain_callee", words, 2);
    assert_codegen("entry_args_list_async_persists_across_park");
    assert_codegen_args("entry_args_list_async_persists_across_park", words, 2);
    assert_codegen("entry_args_list_async_spawn_arg");
    assert_codegen_args("entry_args_list_async_spawn_arg", words, 2);
}

/* The `sys.args()`-alongside-`argv` row of the family above, split out
 * because it `from sys import args` — an IMPORTING case needs the real
 * loader (`sys` is `@native` rows, so the VM oracle needs no libffi), which is
 * what assert_codegen_loaded_args adds on top of assert_codegen_args. */
void
test_codegen_entry_argument_list_async_sys_args(void)
{
    static char *const words[] = {(char *)"one", (char *)"two"};
    assert_codegen_loaded_pure("entry_args_list_async_sys_args_agree");
    assert_codegen_loaded_args("entry_args_list_async_sys_args_agree", words,
                               2);
}

/* An ASYNC FALLIBLE `main(argv: List[str]) -> int ! E` (gitea #182 x #125)
 * — once a decline pin ("an async fallible main does not lower natively
 * yet"), GRADUATED by gitea #466: emit_native_async_run now carries the
 * driver's error-half render, so the program is compiled, run with an
 * argument line on both backends and diffed (42, its fixed constant). */
void
test_codegen_entry_argument_list_async_fallible(void)
{
    static char *const words[] = {(char *)"one", (char *)"two"};
    assert_codegen_args("entry_args_list_async_fallible_lowers", words, 2);
}

/* A FALLIBLE entry (`-> int ! E`, gitea #125) that returns its OK half, and
 * the SAME shape combined with `List[str]` argv -- the classifier dream's
 * own `main` signature (docs/classifier-app-design.md). assert_codegen
 * proves both backends AGREE on the ok-path value; the error-half render
 * (its stderr TEXT) is not observable through this harness at all (it
 * reads stdout only) and is pinned as a system test instead — see
 * tests/system/entry_fallible_error_str.velo and its opaque/fault-distinct
 * siblings. */
void
test_codegen_entry_fallible(void)
{
    assert_codegen("entry_fallible_ok");
    assert_codegen("entry_fallible_argv");
    static char *const words[] = {(char *)"one", (char *)"two"};
    assert_codegen_args("entry_fallible_argv", words, 2);
}

/* THE DEBUGGER CORE'S TASK CURSOR (D0 slice 1), on both backends.
 *
 * Thirteen `@native` rows over one C core, so the two backends cannot
 * disagree about the ANSWER — they call the same function. What this row
 * pins is the BINDING: thirteen rows is thirteen chances to marshal an
 * argument wrongly, truncate a 64-bit return on one side, or wire a name to
 * its neighbour's accessor. The case's own docstring records the split, and
 * where the live state half is pinned
 * (tests/integration/test_shell_ps_velo.c). */
void
test_codegen_debug_task_cursor(void)
{
    /* LOADED, not parsed: the case IMPORTS, so it needs the real module
     * loader to merge the `debug` module's `@native` declarations in. The
     * _pure form because `debug.velo` binds only `@native` rows (no
     * `@extern`), so the VM oracle needs no libffi to run it and the parity
     * holds on every build configuration. */
    assert_codegen_loaded_pure(
        "debug_cursor_answers_identically_on_both_backends");
}

/* THE DEBUG REPL'S ROWS (D2 slice 1), on both backends.
 *
 * The same posture as the cursor above and the same limit — one C core, so
 * a shared wrong answer is not visible here — but a wider binding:
 * twenty-nine rows, three return types (int, bool and the module's first
 * float), and the module's first `str` ARGUMENT, whose two backends hold
 * two different string representations and therefore need two C symbols.
 * That last one is the whole reason this row exists rather than a paragraph
 * added to the cursor case. */
void
test_codegen_debug_repl_rows(void)
{
    assert_codegen_loaded_pure(
        "debug_repl_rows_answer_identically_on_both_backends");
}

/* `debug.uptime_ns()` (gitea #252): a natively compiled program's entry never
 * calls `velo_init`, so its epoch used to stay 0 forever — a silent VM/native
 * divergence invisible to a print-only differential, since neither backend
 * here calls velo_init either (see the case's own docstring). The absolute
 * expectation (1, "both properties held") is what gives this teeth. */
void
test_codegen_debug_uptime_ns_monotonic(void)
{
    assert_codegen_loaded_pure_value("debug_uptime_ns_monotonic_native_and_vm",
                                     1);
}

/* gitea #326: the machine-readable decline report's JSON SHAPE, pinned
 * independently of the human-readable stderr trace `--why-not-native`'s own
 * system-test rows exercise. The case is a print in a `defer` body under the
 * pipe latch (no park position natively, ruled to stay declined), which
 * cascades through two gates, `main`'s statement rule and its task rule.
 *
 * `velo_lang_codegen_decline_report_set_stream` is the TESTING seam
 * (codegen.h): a caller-owned `tmpfile()`, never a path, so this needs no
 * temp-file lifetime management beyond what `tmpfile()` already gives —
 * ownership of `report` never leaves this function, which is exactly the
 * contract `_set_stream`'s doc comment promises (`_close`/a second
 * `_set_stream` never `fclose`s a stream handed in this way). */
void
test_codegen_decline_report_json_shape(void)
{
    char *src = velo_case("codegen", "stdio_print_in_defer_declines");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    FILE *report = tmpfile();
    TEST_ASSERT_NOT_NULL(report);
    velo_lang_codegen_decline_report_set_stream(report, "unit_test.velo");

    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, crc);

    /* Detach before reading — flushes `report` but does not close it. */
    velo_lang_codegen_decline_report_set_stream(NULL, NULL);
    TEST_ASSERT_TRUE(fseek(report, 0, SEEK_SET) == 0);
    char buf[8192] = {0};
    size_t n = fread(buf, 1, sizeof buf - 1, report);
    buf[n] = '\0';
    fclose(report);

    int lines = 0;
    for (const char *nl = buf; (nl = strchr(nl, '\n')) != NULL; nl++) {
        lines++;
    }
    TEST_ASSERT_TRUE_MESSAGE(lines >= 2, buf);
    /* "file" is @p source_path ECHOED, never re-derived — every record here
     * carries the same one this test passed to `_set_stream`. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "\"file\":\"unit_test.velo\""),
                                 buf);
    /* Every decline in this case's cascade is named after `main` (there is
     * no other declaration in scope) — the same declaration `decl` names in
     * the stderr trace. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "\"decl\":\"main\""), buf);

    /* Every record's "rule" is "<enclosing C function>:<slug>" — non-empty
     * on both sides of the ':', and the slug half has no space and no
     * upper-case ASCII letter (the two things cg_rule_slug exists to
     * remove). Walks every occurrence, not just the first, since a slug bug
     * could easily miss one particular reason's text and pass a
     * first-match-only check. */
    const char *p = buf;
    int rule_records = 0;
    while ((p = strstr(p, "\"rule\":\"")) != NULL) {
        p += 8;
        const char *end = strchr(p, '"');
        TEST_ASSERT_NOT_NULL_MESSAGE(end, buf);
        const char *colon = memchr(p, ':', (size_t)(end - p));
        TEST_ASSERT_NOT_NULL_MESSAGE(colon, buf);
        TEST_ASSERT_TRUE_MESSAGE(colon > p, buf); /* func half non-empty */
        TEST_ASSERT_TRUE_MESSAGE(end > colon + 1,
                                 buf); /* slug half non-empty */
        for (const char *c = colon + 1; c < end; c++) {
            TEST_ASSERT_FALSE_MESSAGE(*c == ' ', buf);
            TEST_ASSERT_FALSE_MESSAGE(*c >= 'A' && *c <= 'Z', buf);
        }
        rule_records++;
        p = end;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(lines, rule_records, buf);

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

#endif /* VELO_CG_RUNS — closed HERE, immediately before main: every test    \
        * function above either needs the harness helpers or sits among        \
        * functions that do (a handful of pure decline checks would compile on \
        * Windows; their RUN_TEST rows are inside main's guard anyway). The    \
        * guard closing EARLIER is exactly how the cross build rotted          \
        * (W-XBUILD): slices kept appending functions after the old #endif at  \
        * what was the end of the guarded region, each compiling fine on POSIX \
        * while referencing helpers that do not exist on Windows — undefined \
        * assert_codegen refs at link, unnoticed for 31 commits / two days     \
        * because nothing built the cross target (the win_build gate now       \
        * does). */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    /* THE VM ORACLE RUNS IN THIS PROCESS, so this process must have the SAME
     * SIGPIPE disposition the compiled side's driver does. The whole argument
     * -- and the case that measured it -- lives on velo_test_ignore_sigpipe
     * itself. */
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_codegen_entry_argument_line);
    RUN_TEST(test_codegen_entry_argument_list);
    RUN_TEST(test_codegen_entry_argument_list_async);
    RUN_TEST(test_codegen_entry_argument_list_async_sys_args);
    RUN_TEST(test_codegen_entry_argument_list_async_fallible);
    RUN_TEST(test_codegen_entry_fallible);
    RUN_TEST(test_codegen_debug_task_cursor);
    RUN_TEST(test_codegen_debug_repl_rows);
    RUN_TEST(test_codegen_debug_uptime_ns_monotonic);
    RUN_TEST(test_codegen_decline_report_json_shape);
    RUN_TEST(test_codegen_coop_for_native);
    RUN_TEST(test_codegen_coop_for_computed_stop);
    RUN_TEST(test_codegen_loop_break_continue);
    RUN_TEST(test_codegen_async_blanket_scope);
    RUN_TEST(test_codegen_sum_in_async);
    RUN_TEST(test_codegen_protocol_in_async);
    RUN_TEST(test_codegen_lambda_in_async);
    RUN_TEST(test_codegen_valuetask_in_async);
    RUN_TEST(test_codegen_async_set_dict);
    RUN_TEST(test_codegen_async_math);
    RUN_TEST(test_codegen_async_files);
    RUN_TEST(test_codegen_async_range_value);
    RUN_TEST(test_codegen_async_struct_boundary);
    RUN_TEST(test_codegen_recursive_sum_list_lowers);
    RUN_TEST(test_codegen_admits_recursive_sum_crossing);
    RUN_TEST(test_codegen_recursive_sum_crossing_negative_controls);
    RUN_TEST(test_codegen_async_struct_container_field);
    RUN_TEST(test_codegen_async_bare_container_boundary);
    RUN_TEST(test_codegen_async_struct_graph);
    RUN_TEST(test_codegen_coop_for_list);
    RUN_TEST(test_codegen_chan_byref_none_sum);
    RUN_TEST(test_codegen_sum_none_struct_widened);
    RUN_TEST(test_codegen_protocol_none_struct_widened_call_faults);
    RUN_TEST(test_codegen_open_bad_mode_faults);
    RUN_TEST(test_codegen_eu_match_gate_declines);
    RUN_TEST(test_codegen_sock_method_and_closure_threading);
    RUN_TEST(test_codegen_raw_socket_get_prefix_round_trip);
    RUN_TEST(test_codegen_raw_socket_partial_read_loop);
    RUN_TEST(test_codegen_raw_socket_clean_eof);
    RUN_TEST(test_codegen_raw_socket_write_after_peer_close_ioerror);
    RUN_TEST(test_codegen_raw_socket_closed_arg_faults_native);
    RUN_TEST(test_codegen_cp_tables_exhaustive);
    RUN_TEST(test_codegen_sync_call_to_async_declines);
    RUN_TEST(test_codegen_tier2_comparisons);
    RUN_TEST(test_codegen_chan_close_emission);
    RUN_TEST(test_codegen_bounded_domain_emits_a_bounded_wait);
    RUN_TEST(test_codegen_domain_inner_loop_break_stays);
    RUN_TEST(test_codegen_terminate_join_structure);
    RUN_TEST(test_codegen_terminate_join_select_edge);
    RUN_TEST(test_codegen_terminate_join_guards_the_arena);
    RUN_TEST(test_codegen_terminate_join_keeps_socket_pool);
    RUN_TEST(test_codegen_signalled_owner_joins_children);
    RUN_TEST(test_codegen_signalled_owner_joins_nested_children);
    RUN_TEST(test_codegen_signalled_main_runs_its_chain);
    RUN_TEST(test_codegen_domain_recv_loop);
    RUN_TEST(test_codegen_domain_recv_loop_byref);
    RUN_TEST(test_codegen_domain_recv_loop_pool);
    RUN_TEST(test_codegen_domain_match_await);
    RUN_TEST(test_codegen_domain_match_recv);
    RUN_TEST(test_codegen_domain_match_asymmetric_parks);
    RUN_TEST(test_codegen_chan_recv_standalone);
    RUN_TEST(test_codegen_chan_sync_send_nested);
    RUN_TEST(test_codegen_chan_close_in_method_bounded);
    RUN_TEST(test_codegen_domain_bare_close);
    RUN_TEST(test_codegen_domain_bare_close_in_if);
    RUN_TEST(test_codegen_recv_loop_tail_bare_close);
    RUN_TEST(test_codegen_recv_first_park_loop);
    RUN_TEST(test_codegen_socket_result_crossing);
    RUN_TEST(test_codegen_hoisted_call_if_return);
    RUN_TEST(test_codegen_async_fallible_main);
    RUN_TEST(test_codegen_http_serve_plain_call_handler_copy);
    RUN_TEST(test_codegen_http_serve_plain_main_emits);
    RUN_TEST(test_codegen_tryprop_park);
    RUN_TEST(test_codegen_recv_discard_top_level);
    RUN_TEST(test_codegen_recv_discard_domain_body);
    RUN_TEST(test_codegen_recv_discard_byref_in_if);
    RUN_TEST(test_codegen_recv_discard_in_match);
    RUN_TEST(test_codegen_recv_discard_coop_loop);
    RUN_TEST(test_codegen_recv_discard_closed_channel);
    RUN_TEST(test_codegen_chan_bounded_minimal);
    RUN_TEST(test_codegen_chan_sync_send_dotted_module);
    RUN_TEST(test_codegen_method_bounded_send_parks);
    RUN_TEST(test_codegen_fallible_domain_owner_returns);
    RUN_TEST(test_codegen_spawned_child_call_root);
    RUN_TEST(test_codegen_call_root_void_owner_child);
    RUN_TEST(test_codegen_cancelled_owner_child_breaks);
    RUN_TEST(test_codegen_fail_escape_joins_and_interleaves_defers);
    RUN_TEST(test_codegen_fail_escape_stays_cancellable);
    RUN_TEST(test_codegen_runtime_fault_in_domain_does_not_join);
    RUN_TEST(test_codegen_fail_escape_runs_errdefers_per_scope);
    RUN_TEST(test_codegen_bound_byref_spawn_unawaited);
    RUN_TEST(test_codegen_range_value_across_async_park);
    RUN_TEST(test_codegen_range_value_across_coop_park);
    RUN_TEST(test_codegen_spawn_await_byref_in_for_domain);
    RUN_TEST(test_codegen_task_both_spawned_and_called);
    RUN_TEST(test_codegen_sync_task_spawned_only_by_unreachable);
    RUN_TEST(test_codegen_allocating_task_both_spawned_and_called);
    RUN_TEST(test_codegen_loop_cond_not_read_when_latched);
    RUN_TEST(test_codegen_recv_loop_cond_not_read_when_latched);
    RUN_TEST(test_codegen_range_stop_not_read_when_latched);
    RUN_TEST(test_codegen_coop_range_bound_not_read_when_latched);
    RUN_TEST(test_codegen_if_cond_not_read_when_latched);
    RUN_TEST(test_codegen_match_scrutinee_not_read_when_latched);
    RUN_TEST(test_codegen_recv_back_edge_not_read_when_latched);
    RUN_TEST(test_codegen_spawn_args_not_read_when_latched);
    RUN_TEST(test_codegen_spawn_default_scalar);
    RUN_TEST(test_codegen_synccall_default_scalar);
    RUN_TEST(test_codegen_spawn_kwarg_skips_default);
    RUN_TEST(test_codegen_spawn_default_str);
    RUN_TEST(test_codegen_spawn_default_struct);
    RUN_TEST(test_codegen_spawn_default_chan_only_use);
    RUN_TEST(test_codegen_struct_set_of_default_param_only_use);
    RUN_TEST(test_codegen_struct_set_of_default_field_only_use);
    RUN_TEST(test_codegen_struct_dict_of_default_param_only_use);
    RUN_TEST(test_codegen_struct_dict_of_default_field_only_use);
    RUN_TEST(test_codegen_spawn_default_cross_module);
    RUN_TEST(test_codegen_spawn_vararg_target_declines);
    RUN_TEST(test_codegen_native_eval_order_spawn_arg_explicit);
    RUN_TEST(test_codegen_native_eval_order_spawn_arg_default);
    RUN_TEST(test_codegen_native_eval_order_synccall_arg_explicit);
    RUN_TEST(test_codegen_native_eval_order_synccall_arg_default);
    RUN_TEST(test_codegen_native_eval_order_spawn_arg_mixed_explicit_default);
    RUN_TEST(test_codegen_native_eval_order_spawn_arg_kwargs_out_of_order);
    RUN_TEST(test_codegen_native_eval_order_spawn_arg_nested_ctor);
    RUN_TEST(test_codegen_native_eval_order_spawn_arg_method_call);
    RUN_TEST(test_codegen_native_eval_order_synccall_arg_protocol_dispatch);
    RUN_TEST(test_codegen_domain_deadline_not_read_when_latched);
    RUN_TEST(test_codegen_gen_while_cond_not_read_when_latched);
    RUN_TEST(test_codegen_gen_if_cond_not_read_when_latched);
    RUN_TEST(test_codegen_gen_range_start_not_read_when_latched);
    RUN_TEST(test_codegen_gen_yield_value_not_read_when_latched);
    RUN_TEST(test_codegen_gen_nested_ctor_not_read_when_latched);
    RUN_TEST(test_codegen_call_chain);
    RUN_TEST(test_codegen_call_chain_deep);
    RUN_TEST(test_codegen_call_chain_byref);
    RUN_TEST(test_codegen_async_call_chain_n8);
    RUN_TEST(test_codegen_async_call_chain_n9);
    RUN_TEST(test_codegen_async_call_chain_n12);
    RUN_TEST(test_codegen_async_call_chain_n20);
    RUN_TEST(test_codegen_async_call_fan_wide);
    RUN_TEST(test_codegen_proto_dispatch_impl_chain_k7);
    RUN_TEST(test_codegen_async_mutual_recursion_cycle);
    RUN_TEST(test_codegen_recv_forwarder);
    RUN_TEST(test_codegen_recv_forwarder_spawned);
    RUN_TEST(test_codegen_recv_forwarder_byref);
    RUN_TEST(test_codegen_sync_call_dotted_module);
    RUN_TEST(test_codegen_tuple_container_field);
    RUN_TEST(test_codegen_tuple_unpack_shapes);
    RUN_TEST(test_codegen_method_return_hoist);
    RUN_TEST(test_codegen_tuple_field_compiles);
    RUN_TEST(test_codegen_async_blanket_all_clear);
    RUN_TEST(test_codegen_boxing_eq_closed);
    RUN_TEST(test_codegen_eu_single_error);
    RUN_TEST(test_codegen_eu_bare_return);
    RUN_TEST(test_codegen_eu_bare_return_arms);
    RUN_TEST(test_codegen_eu_bare_return_defers);
    RUN_TEST(test_codegen_eu_bare_return_async);
    RUN_TEST(test_codegen_eu_falloff_defer);
    RUN_TEST(test_codegen_native_match_tuple_pattern);
    RUN_TEST(test_codegen_native_match_nested_tuple_pattern);
    RUN_TEST(test_codegen_native_nested_tuple_value_axes);
    RUN_TEST(test_codegen_native_nested_tuple_declines);
    RUN_TEST(test_codegen_native_list_tuple_subpattern);
    RUN_TEST(test_codegen_domain_deadline_parking_call);
    RUN_TEST(test_codegen_domain_match_sync_async_call);
    RUN_TEST(test_codegen_await_unannotated_bind);
    RUN_TEST(test_codegen_native_match_struct_tuple_field_pattern);
    RUN_TEST(test_codegen_native_match_or_tuple_pattern);
    RUN_TEST(test_codegen_native_match_or_tuple_contexts);
    RUN_TEST(test_codegen_native_match_tuple_irrefutable);
    RUN_TEST(test_codegen_native_match_tuple_irrefutable_flow);
    RUN_TEST(test_codegen_native_match_tuple_enum_bool_total);
    RUN_TEST(test_codegen_lambda_param_shadow_outer_intact);
    RUN_TEST(test_codegen_lambda_capture_concrete_protocol_ok);
    RUN_TEST(test_codegen_eu_method);
    RUN_TEST(test_codegen_eu_latch);
    RUN_TEST(test_codegen_eu_infer_bind);
    RUN_TEST(test_codegen_fault_then_code);
    RUN_TEST(test_codegen_with_close_before_exit);
    RUN_TEST(test_codegen_gen_loop_ctrl_lowers);
    RUN_TEST(test_codegen_gen_shared_arg_mutation);
    RUN_TEST(test_codegen_gen_shared_method_mutation);
    RUN_TEST(test_codegen_gen_yield_aliases_local);
    RUN_TEST(test_codegen_gen_yield_aliases_local_lazy);
    RUN_TEST(test_codegen_gen_sum_protocol_cells_live_across_yield);
    RUN_TEST(test_codegen_sum_none_rebind);
    RUN_TEST(test_codegen_none_into_cgproto_slots);
    RUN_TEST(test_codegen_chan_byref_none_protocol);
    RUN_TEST(test_codegen_loop_in_domain);
    RUN_TEST(test_codegen_inline_await_spawn);
    RUN_TEST(test_codegen_compound_await);
    RUN_TEST(test_codegen_park_in_plain_loop);
    RUN_TEST(test_codegen_sleep_in_domain);
    RUN_TEST(test_codegen_match_park);
    RUN_TEST(test_codegen_match_capture);
    RUN_TEST(test_codegen_generic_literal_arm_dead_in_clone);
    RUN_TEST(test_codegen_generic_literal_arm_dead_async_gen);
    RUN_TEST(test_codegen_generic_literal_dead_dict_struct);
    RUN_TEST(test_codegen_generic_method_errunion_ok_half);
    RUN_TEST(test_codegen_match_capture_shadow_collision);
    RUN_TEST(test_codegen_async_match_collection);
    RUN_TEST(test_codegen_sleep_in_coop_body);
    RUN_TEST(test_codegen_declines_coop_loops);
    RUN_TEST(test_codegen_declines_cross_kind_seq_literal);
    RUN_TEST(test_codegen_declines_dict_value_cross_kind);
    RUN_TEST(test_codegen_spawn_chain_deeper_than_64);
    RUN_TEST(test_codegen_spawned_sync_body_lowered_once);
    RUN_TEST(test_codegen_method_ret_inferred_native);
    RUN_TEST(test_codegen_aug_assign_dunder_native);
    RUN_TEST(test_codegen_floordiv_pow_dunder_native);
    RUN_TEST(test_codegen_struct_match_native);
    RUN_TEST(test_codegen_struct_match_none_subject);
    RUN_TEST(test_codegen_struct_match_literal_str_capture);
    RUN_TEST(test_codegen_struct_match_gate_declines);
    RUN_TEST(test_codegen_struct_pattern_legal_shapes);
    RUN_TEST(test_codegen_struct_pattern_generic_struct);
    RUN_TEST(test_codegen_match_protocol_subject_native);
    RUN_TEST(test_codegen_match_cell_capture_native);
    RUN_TEST(test_codegen_match_nested_struct_pattern_native);
    RUN_TEST(test_codegen_total_match_unreachable_edge);
    RUN_TEST(test_codegen_match_generic_field_nested_native);
    RUN_TEST(test_codegen_minmax_str_native);
    RUN_TEST(test_codegen_nested_comprehension_native);
    RUN_TEST(test_codegen_nested_comprehension_triple);
    RUN_TEST(test_codegen_coop_for_dict_keys_native);
    RUN_TEST(test_codegen_lazy_gen_dict_keys_native);
    RUN_TEST(test_codegen_neg_dunder_native);
    RUN_TEST(test_codegen_setitem_dunder_native);
    RUN_TEST(test_codegen_minmax_char_native);
    RUN_TEST(test_codegen_nested_comp_str_iterable_native);
    RUN_TEST(test_codegen_nested_comp_shared_slot);
    RUN_TEST(test_codegen_nested_comp_set_inner);
    RUN_TEST(test_codegen_nested_comp_dict_inner_declines);
    RUN_TEST(test_codegen_mod_dunder_native);
    RUN_TEST(test_codegen_constgen_two_values);
    RUN_TEST(test_codegen_constgen_mixed_type_and_value);
    RUN_TEST(test_codegen_constgen_bounded_unroll);
    RUN_TEST(test_codegen_constgen_negative_and_zero);
    RUN_TEST(test_codegen_constgen_folded_value_is_one_clone);
    RUN_TEST(test_codegen_sys_headers_many_extern_dedup);
    RUN_TEST(test_codegen_sys_headers_native_async_dedup);
    RUN_TEST(test_codegen_sys_headers_overflow_declines);
    RUN_TEST(test_codegen_array_f32_fill_sum);
    RUN_TEST(test_codegen_array_int_wrap);
    RUN_TEST(test_codegen_array_f16_bf16_round_trip);
    RUN_TEST(test_codegen_array_cross_struct_field);
    RUN_TEST(test_codegen_array_cross_spawn_arg);
    RUN_TEST(test_codegen_array_cross_spawn_result);
    RUN_TEST(test_codegen_tensor_cross_all_positions);
    RUN_TEST(test_codegen_array_cross_half_formats);
    RUN_TEST(test_codegen_array_cross_model_shaped);
    RUN_TEST(test_codegen_tensor_cross_view_materialized);
    RUN_TEST(test_codegen_array_cross_select_capture);
    RUN_TEST(test_codegen_array_in_struct_over_chan);
    RUN_TEST(test_codegen_array_in_struct_container_routes);
    RUN_TEST(test_codegen_tensor_crossed_view_reshapes);
    RUN_TEST(test_codegen_array_cross_eu_ok_half);
    RUN_TEST(test_codegen_array_cross_eu_err_half);
    RUN_TEST(test_codegen_array_cross_eu_sync_call);
    RUN_TEST(test_codegen_array_cross_eu_bang_unwrap);
    RUN_TEST(test_codegen_list_of_array_cross_both_ways);
    RUN_TEST(test_codegen_dict_of_tensor_cross);
    RUN_TEST(test_codegen_list_of_array_struct_field);
    RUN_TEST(test_codegen_list_of_array_half_format);
    RUN_TEST(test_codegen_array_dynamic_len);
    RUN_TEST(test_codegen_array_augmented);
    RUN_TEST(test_codegen_array_bool_operands_widened_store);
    RUN_TEST(test_codegen_array_odd_len_f16);
    RUN_TEST(test_codegen_array_dtype_names_contextual);
    RUN_TEST(test_codegen_array_folded_length);
    RUN_TEST(test_codegen_device_host_tag_lowers_unchanged);
    RUN_TEST(test_codegen_tensor_construct_index);
    RUN_TEST(test_codegen_tensor_view_aliasing);
    RUN_TEST(test_codegen_tensor_view_reads);
    RUN_TEST(test_codegen_tensor_slice_of_slice_and_negative);
    RUN_TEST(test_codegen_tensor_slice_step);
    RUN_TEST(test_codegen_tensor_slice_step_axis0_only);
    RUN_TEST(test_codegen_tensor_array_is_rank_one);
    RUN_TEST(test_codegen_array_widen_to_dynamic);
    RUN_TEST(test_codegen_tensor_f16_narrowing_2d);
    RUN_TEST(test_codegen_tensor_odd_shapes);
    RUN_TEST(test_codegen_tensor_rank_three_and_augmented);
    RUN_TEST(test_codegen_tensor_augmented_index_evaluated_once);
    RUN_TEST(test_codegen_tensor_view_names_are_not_global);
    RUN_TEST(test_codegen_array_iter_rank1_sum_f32);
    RUN_TEST(test_codegen_array_iter_rank1_sum_i32);
    RUN_TEST(test_codegen_array_iter_strided_view_odometer);
    RUN_TEST(test_codegen_array_iter_coop);
    RUN_TEST(test_codegen_array_iter_gen_lazy);
    RUN_TEST(test_codegen_array_iter_comprehension);
    RUN_TEST(test_codegen_symdim_matmul_inferred);
    RUN_TEST(test_codegen_symdim_return_shape_flows);
    RUN_TEST(test_codegen_symdim_array_rank_one_infers);
    RUN_TEST(test_codegen_symdim_explicit_and_inferred_are_one_clone);
    RUN_TEST(test_codegen_tensor_dtype_names_contextual);
    RUN_TEST(test_codegen_tensor_folded_extents);
    RUN_TEST(test_codegen_constgen_cross_module);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
