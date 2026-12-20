/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_chan_domain.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * Channel lifetimes, capacity and sync sends, grandchild by-ref results, and
 * the Domain statement forms (return, break, continue, cancel, escape,
 * deadline), the timed recv `recv(ch, timeout=d)` (gitea #24, PT-S1,
 * 166_timed_recv.velo) and the timed `ask` (PT-S2, 175_timed_ask.velo).
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/, the shared harness in lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen.h"
#include "velo/lang/faultmsg.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* release-0.1.0's two channel free-point defects, one slice (see
 * docs/channel-lifetime.md gap 0). A channel minted before a Domain block's
 * end stays live past the drain-join (chan_pool_frees_at_join keeps the pool
 * to the terminate free), so every row lowers. The MINT-after-join leak
 * is closed by the owner's guarded terminate free — pinned by the emission
 * grep below. The child uses the canonical recv-LOOP (a bare non-loop recv
 * declines for an unrelated pre-existing reason — the recorded probe trap;
 * it bit this test's first control row before the child was made
 * canonical). */
static void
test_codegen_chan_use_after_join(void)
{
    static const char *child = "task child(ch: Chan[int], k: int) -> int:\n"
                               "    \"\"\"c\"\"\"\n"
                               "    total: int = 0\n"
                               "    i: int = 0\n"
                               "    while i < k:\n"
                               "        total += recv(ch)\n"
                               "        i += 1\n"
                               "    return total\n"
                               "task producer(ch: Chan[int], v: int) -> None:\n"
                               "    \"\"\"p\"\"\"\n"
                               "    send(ch, v)\n";
    static const char *body_ok = /* the canonical shape: mint before the
                                    block, every mention inside it */
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    ch: Chan[int] = Chan()\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        c = spawn child(ch, 1) inside d\n"
        "        spawn producer(ch, 5) inside d\n"
        "        r = await c\n"
        "    return r\n";
    static const char *body_post_send = /* the segfault repro: + one send
                                           AFTER the block */
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    ch: Chan[int] = Chan()\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        c = spawn child(ch, 1) inside d\n"
        "        spawn producer(ch, 5) inside d\n"
        "        r = await c\n"
        "    send(ch, 9)\n"
        "    return r\n";
    static const char *body_loop_hole = /* mint OUTSIDE a loop whose body joins
                                           a Domain: iteration 2 reads the cell
                                           iteration 1's drain-join freed. LIVE
                                           since Domain-in-a-loop landed — and
                                           it must use the COMPOUND `+=` await:
                                           with `r = r + await c` the row
                                           declines on the non-root await
                                           instead, so it pinned nothing and
                                           still declined with the channel rule
                                           neutered (review). Neutered + `+=`,
                                           ASan reports the real thing:
                                           velo_chan_is_full reading a cell
                                           chan_free_one released. */
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    ch: Chan[int] = Chan()\n"
        "    mut r: int = 0\n"
        "    mut i: int = 0\n"
        "    while i < 2:\n"
        "        with Domain() as d:\n"
        "            c = spawn child(ch, 1) inside d\n"
        "            spawn producer(ch, i) inside d\n"
        "            r += await c\n"
        "        i = i + 1\n"
        "    return r\n";
    static const char *body_loop_remint = /* mint INSIDE the joining loop: each
                                             iteration re-mints, so nothing
                                             outlives its join — this LOWERS
                                             now (it declined only because a
                                             Domain in a loop did). */
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut r: int = 0\n"
        "    mut i: int = 0\n"
        "    while i < 2:\n"
        "        ch: Chan[int] = Chan()\n"
        "        with Domain() as d:\n"
        "            c = spawn child(ch, 1) inside d\n"
        "            spawn producer(ch, i) inside d\n"
        "            r += await c\n"
        "        i = i + 1\n"
        "    return r\n";
    static const char *body_post_mint = /* a post-block (re-)mint
                                           un-retires: a fresh cell in the
                                           reset pool, reclaimed by the
                                           guarded terminate free */
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    ch: Chan[int] = Chan()\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        c = spawn child(ch, 1) inside d\n"
        "        spawn producer(ch, 5) inside d\n"
        "        r = await c\n"
        "    ch2: Chan[int] = Chan()\n"
        "    send(ch2, 7)\n"
        "    return r\n";
    struct {
        const char *body;
        bool native;
        const char *msg;
    } rows[] = {
        {body_ok, true, "chan use confined to its block must still lower"},
        {body_post_send, true,
         "a post-join use of a joined-block channel must LOWER"},
        {/* FENCE-ish: this also declines at HEAD (Domain-in-a-while is a
            LIVE now that Domain-in-a-loop lands: this declines BECAUSE of
            the chan loop rule, and with that rule neutered the same program
            ASan-reports a heap-use-after-free — velo_chan_is_full reading a
            cell chan_free_one already released. Real teeth at last. */
         body_loop_hole, true,
         "an outside-minted chan in a joining loop must LOWER"},
        {/* The per-iteration RE-MINT is the safe twin: each iteration mints
            its own cell, so nothing outlives its drain-join. It declined
            only while a `with Domain()` in a loop was not native; that
            landed, so this now LOWERS — and the loop-hole row above still
            declines, which is the pair that shows the rule discriminates
            rather than refusing everything. */
         body_loop_remint, true,
         "a per-iteration re-mint in a joining loop must LOWER"},
        {body_post_mint, true, "a post-block mint (+ its own use) must lower"},
        {/* review Blocker: an ALIAS carries the cell past the retire */
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    ch: Chan[int] = Chan()\n"
         "    alias: Chan[int] = ch\n"
         "    mut r: int = 0\n"
         "    with Domain() as d:\n"
         "        c = spawn child(ch, 1) inside d\n"
         "        spawn producer(ch, 5) inside d\n"
         "        r = await c\n"
         "    send(alias, 9)\n"
         "    return r\n",
         true, "a post-join use through an ALIAS must LOWER"},
        {/* review Blocker: a STRUCT field carries the cell past the retire
          */
         "struct Box:\n"
         "    ch: Chan[int]\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    ch: Chan[int] = Chan()\n"
         "    b: Box = Box(ch)\n"
         "    mut r: int = 0\n"
         "    with Domain() as d:\n"
         "        c = spawn child(ch, 1) inside d\n"
         "        spawn producer(ch, 5) inside d\n"
         "        r = await c\n"
         "    send(b.ch, 9)\n"
         "    return r\n",
         true, "a post-join use through a STRUCT CARRIER must LOWER"},
        {/* The carrier rule's OTHER side (GIR1's widening,
            ctype_can_carry_chan): a binding whose own static type is a
            value SCALAR cannot hold a channel pointer — no boxing — so an
            initialiser that merely MENTIONS the chan does not make it a
            carrier. `sid: int = tag(ch, 4)` is GI 7a's registration shape
            (`sid: int = _timeout_add(5, (ch, 7))`) with no GLib in it; the
            blanket mention-walk retired `sid` and refused every later use.
            TEETH (measured): with the scalar arm of ctype_can_carry_chan
            neutered to `return true`, this program declines with
            `main@N: task does not lower` and nothing else — the traceless
            refusal the gate's comment records. It is the discriminating
            twin of the STRUCT-carrier row above: same shape, reference
            type still retired, value type not. */
         "task tag(ch: Chan[int], v: int) -> int:\n"
         "    \"\"\"t\"\"\"\n"
         "    return v + 1\n"
         "task main() -> int:\n"
         "    \"\"\"d\"\"\"\n"
         "    ch: Chan[int] = Chan()\n"
         "    sid: int = tag(ch, 4)\n"
         "    mut r: int = 0\n"
         "    with Domain() as d:\n"
         "        c = spawn child(ch, 1) inside d\n"
         "        spawn producer(ch, 5) inside d\n"
         "        r = await c\n"
         "    return r + sid\n",
         true,
         "a post-join use of a SCALAR bound from a chan expression "
         "must LOWER"},
    };
    for (size_t r = 0; r < sizeof rows / sizeof rows[0]; r++) {
        char src[2048];
        int n = snprintf(src, sizeof src, "\"\"\"m\"\"\"\n%s%s", child,
                         rows[r].body);
        TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof src);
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
        if (rows[r].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc, rows[r].msg);
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, crc, rows[r].msg);
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }

    /* The leak half's emission pin: the owner's SECOND chan-pool free at
     * terminate, guarded on no outstanding children (the abort-mid-block
     * path keeps the deliberate leak-over-UAF posture). */
    char full[2048];
    int n = snprintf(full, sizeof full, "\"\"\"m\"\"\"\n%s%s", child,
                     body_post_mint);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof full);
    char *text = emit_program_text(full);
    /* The guard moved from a direct `outstanding == 0` read to
     * velo__joined, a SNAPSHOT of that same test taken before
     * velo_nursery_fini zeroes the counter. Same invariant, and now shared
     * with the future/region/arena releases — the deadline's give-up edge
     * must skip all of them. */
    const char *guard = strstr(text, "if (velo__joined) {");
    TEST_ASSERT_NOT_NULL_MESSAGE(guard,
                                 "the owner's terminate chan free must be "
                                 "GUARDED on joined children");
    const char *snap = strstr(text, "bool velo__joined = ");
    TEST_ASSERT_TRUE_MESSAGE(snap != NULL && snap < guard,
                             "velo__joined must be captured before it is used");
    /* ORDER pin (review: a guard emitted AFTER velo_nursery_fini is inert —
     * fini zeroes the counter — and the presence-only grep passed with the
     * dead guard): within the OWNER's terminate block (the one holding the
     * guard — a child task's terminate comes first in the file), the fini
     * must come after the guard, with no fini between the label and it. */
    const char *term = NULL;
    for (const char *t = strstr(text, "velo__terminate:");
         t != NULL && t < guard; t = strstr(t + 1, "velo__terminate:")) {
        term = t;
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(term, "no terminate label precedes the guard");
    const char *fini = strstr(term, "velo_nursery_fini(");
    TEST_ASSERT_NOT_NULL(fini);
    TEST_ASSERT_TRUE_MESSAGE(
        fini > guard,
        "the guarded chan free must precede the owner terminate's "
        "velo_nursery_fini (a post-fini guard is dead)");
    free(text);
}

/* close(ch)'s EMISSION pins. Semantics are pinned at the VM (the absolute
 * fault codes, test_vm_chan_close_faults) and behaviorally by the wired
 * example chan_close.velo (both backends drain post-close to 3); this grep
 * pins the CLOSE-FREE-PROGRAM invariant — a program with no close keeps the
 * bare send (byte-identical emission) — and that a close-containing one
 * switches every chan op to the close-aware forms. */
/* The recycle's compiled-and-run proof (review: the emission greps passed
 * while the output failed to compile and while it UAF'd). */
static void
test_codegen_chan_close_recycled(void)
{
    assert_codegen("native_chan_close_recycled");
}

/* Chan(cap) backpressure's emission pins: a BOUNDED program's sends park
 * (the send-side wake future) and its mint carries the cap; a bounded-FREE
 * program keeps the exact previous emission (no full-check, no send future
 * — the byte-identical invariant's grep half). Behavior parity is the wired
 * example chan_bounded.velo (42 through a one-slot channel, both backends).
 */
static void
test_codegen_chan_cap_emission(void)
{
    char *text =
        emit_program_text("\"\"\"m\"\"\"\n"
                          "task producer(ch: Chan[int]) -> None:\n"
                          "    \"\"\"p\"\"\"\n"
                          "    send(ch, 40)\n"
                          "    send(ch, 2)\n"
                          "task consumer(ch: Chan[int], k: int) -> int:\n"
                          "    \"\"\"c\"\"\"\n"
                          "    total: int = 0\n"
                          "    i: int = 0\n"
                          "    while i < k:\n"
                          "        total += recv(ch)\n"
                          "        i += 1\n"
                          "    return total\n"
                          "task main() -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    ch: Chan[int] = Chan(1)\n"
                          "    mut r: int = 0\n"
                          "    with Domain() as g:\n"
                          "        c = spawn consumer(ch, 2) inside g\n"
                          "        spawn producer(ch) inside g\n"
                          "        r = await c\n"
                          "    return r\n");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "velo_cgchan_new_cap(velo__chans, ((int64_t)1))"),
        "a bounded mint must carry its cap");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "velo_chan_send_future("),
        "a bounded program's sends must park on the send-side wake future");
    /* gitea #447 S3: the full check is a locked RESERVATION, consumed by the
     * reserved push (an unlocked is_full-then-push overfilled across cores). */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "velo_chan_send_reserve("),
        "a bounded program's sends must reserve their slot before enqueueing");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "velo_cgchan_send_latched_reserved("),
        "a bounded program's sends must push through the reserved twin (this "
        "program is fallible, so the latched one)");
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "velo_chan_is_full("),
        "a bounded program's sends must not peek fullness off the lock");
    free(text);

    /* Bounded-FREE: the byte-identical invariant. */
    text = emit_program_text("\"\"\"m\"\"\"\n"
                             "task producer(ch: Chan[int]) -> None:\n"
                             "    \"\"\"p\"\"\"\n"
                             "    send(ch, 40)\n"
                             "task consumer(ch: Chan[int], k: int) -> int:\n"
                             "    \"\"\"c\"\"\"\n"
                             "    total: int = 0\n"
                             "    i: int = 0\n"
                             "    while i < k:\n"
                             "        total += recv(ch)\n"
                             "        i += 1\n"
                             "    return total\n"
                             "task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    ch: Chan[int] = Chan()\n"
                             "    mut r: int = 0\n"
                             "    with Domain() as g:\n"
                             "        c = spawn consumer(ch, 1) inside g\n"
                             "        spawn producer(ch) inside g\n"
                             "        r = await c\n"
                             "    return r\n");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_chan_send_future("),
                             "no send park in a bounded-free program");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_chan_is_full("),
                             "no fullness check in a bounded-free program");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "velo_cgchan_new_cap("),
                             "no cap mint in a bounded-free program");
    free(text);
}

/* Backlog #48: the mint-only program must COMPILE AND RUN (it emitted
 * velo_chan_new with no pool in scope — an emission grep cannot catch an
 * uncompilable output, the recorded rule). */
static void
test_codegen_chan_mint_only(void)
{
    assert_codegen("native_chan_mint_only");
}

/* The slice-0a pin: dunders take the full pool-threaded signature. Files +
 * channels latched, an operator dunder, @derive[eq] over a dunder field,
 * and the per-struct set helpers all in one program — compiled AND run (the
 * failure mode is uncompilable C, invisible to an emission grep). */
static void
test_codegen_dunder_pool_threading(void)
{
    assert_codegen("native_dunder_pool_threading");
}

/* Backlog #51's lowering: a send-only task is a plain callable function, so
 * an ordinary `push(ch, v)` call lowers. Compiled AND run — the failure
 * mode HEAD had was a whole-program decline, but the failure mode a WRONG
 * widening has is a call to an undefined symbol, which only a compile
 * catches. */
static void
test_codegen_chan_sync_send_helper(void)
{
    assert_codegen("native_chan_sync_send_helper");
}

/* LEN-CHAN: `len(<Chan>)` lowers to the core count accessor. assert_codegen
 * is the NATIVENESS pin as well as the agreement one — the C backend errors
 * out on a program it declines, so a reverted gate arm fails this case at
 * codegen rather than passing on a boxed fallback. The absolute expectation
 * below it is what agreement alone cannot give: both backends read the same
 * velo_chan_len, so a wrong answer there would agree with itself. */
static void
test_codegen_len_chan(void)
{
    assert_codegen("native_len_chan");
    /* n0=2 buffered, cmp=1 (the sign-compare witness took the branch),
     * the parked pump drained the feeder's 7, plus the two recv'd
     * (1+2): 2*1000 + 1*100 + 7 + 3 = 2110. */
    assert_case_vm_int("native_len_chan", 2110);
}

/* CPLX-LOOP-ROOT's EVERYWHERE-TIER pin (review SF2): the four container
 * positions that graduated out of test_codegen_sync_call_to_async_declines
 * — a call root in a top-level if, a while body, a Domain-body if and a
 * Domain-body while — pinned with a sleep-based callee so the case runs on
 * every ladder, every tier and the MinGW build (the system-tier
 * extern_complex_callee_* fixtures need libffi + POSIX + the extern tier,
 * so without this row the unit suite had ZERO coverage of a container-
 * position call root). assert_codegen is the nativeness pin as well as the
 * agreement one; the absolute below is what agreement cannot give. */
static void
test_codegen_call_root_containers(void)
{
    /* TWO cases, not one, and the split is a RULE: mixing a top-level
     * container call root with a Domain in the same task DECLINES (the
     * WITH owns the nursery lifecycle) — pinned by the container-mix
     * row in test_codegen_sync_call_to_async_declines, which is that
     * fence's ONLY pin (the graduated "root beside a Domain" row
     * fences the DIRECT root, a different term). The one-case version
     * of this pin was itself the DIVERGENCE that found the missing
     * fence: native 0 vs VM 2121, the day the container exemption
     * landed without the !task_has_domain term. */
    assert_codegen("native_call_root_containers");
    /* if: +1; while: 2x10 — 21. */
    assert_case_vm_int("native_call_root_containers", 21);
    assert_codegen("native_call_root_domain_containers");
    /* Domain if: +100; Domain while: 2x1000 — 2100. */
    assert_case_vm_int("native_call_root_domain_containers", 2100);
}

/* THE recv-FIRST `while` IN A DOMAIN BODY — once a DECLINE fence, now a
 * lowering pin (gitea #453).
 *
 * History, kept because the fence was earned: admitting a standalone recv in
 * domain_branch_ok (slice 2) silently let native_park_loop_ok accept a
 * recv-first loop while the EMITTER still dispatched on syntax to
 * emit_async_recv_loop, whose tail is lowered by the SYNC lower_native_stmt.
 * Row 1 (a SECOND recv in the tail) SEGFAULTED `velo --emit-c`; row 2 (an
 * own-level tail `break`) emitted a bare `break;` at function scope. Both were
 * fenced to a decline.
 *
 * #453 made one predicate, while_lowers_as_recv_loop, the dispatch for gate
 * and emitter alike: the recv-loop emitter takes only the loops whose tail it
 * can lower, and these two are ordinary park loops (emit_async_loop) —
 * compiled, run and diffed against the VM here, with absolute values. */
static void
test_codegen_recv_first_while_in_domain(void)
{
    assert_codegen_value("native_recv_first_domain_second_recv", 42);
    assert_codegen_value("native_recv_first_domain_tail_break", 42);
}

/* Slice 4: a `with Domain()` inside a loop. Compiled AND run, because both
 * defects found on the way were UNCOMPILABLE C from a top-level-only scan
 * (task_has_domain -> no velo__nursery member; task_has_select_timeout ->
 * no velo__deadline), which an emission grep would have sailed past. */
static void
test_codegen_domain_in_loop(void)
{
    assert_codegen("native_domain_in_loop");
}

static void
test_codegen_domain_in_loop_select_timeout(void)
{
    assert_codegen("native_domain_in_loop_select_timeout");
}

/* THE ESCAPE-JOIN, native half. A `return` out of a `with Domain()` body
 * was DECLINED until now, because leaving the block skips its drain-join
 * and orphans the children. It lowers: the walker emits the block's
 * drain-join ahead of the return, so the escape joins on the way out.
 *
 * Compiled AND RUN — an emission grep would not see the thing that matters.
 * The join PARKS (the child sleeps), so the case also pins that the escape
 * carries its pending result across a suspension and that the resume lands
 * back at the join rather than re-running the body. The value 14 is what
 * distinguishes those failures from each other; the VM side of the parity
 * diff is what proves the two backends agree on it.
 *
 * NOT the fault-join: that one cancels first, because a fault abandons the
 * work. An escape is an ordinary exit and waits. */
static void
test_codegen_domain_return_escape(void)
{
    assert_codegen("native_domain_return_escape");
}

/* The escape edge's ORDER. The VM compiles the return EXPRESSION, then
 * emits the block's defers -> DOMAIN_JOIN -> the outer defers; native
 * emitted the join first, so a side-effecting return expression was
 * observed AFTER the child instead of before it (review Blocker: VM
 * `escape-expr/child/5` against native `child/escape-expr/5`). No defers
 * here — this is purely the position of the expression relative to the
 * join, which the plain escape case above cannot see because it returns an
 * already-computed local. */
static void
test_codegen_domain_return_escape_expr_order(void)
{
    assert_codegen("native_domain_return_escape_expr_order");
}

/* Backlog #40's rule carried onto the escape edge: the return VALUE is
 * captured BEFORE any defer body runs. A Domain-body `defer: x = 99`
 * mutating the returned local gave native 99 against the VM's 1 until the
 * value was hoisted ahead of the defers and the join — #40's exact
 * regression, re-opened on a new edge. #40's own fix does not reach here:
 * its velo__dret temp is block-scoped, and this join PARKS, so the hoist
 * has to target the persisted result slot instead. */
static void
test_codegen_domain_return_escape_defer_value(void)
{
    assert_codegen("native_domain_return_escape_defer_value");
}

/* The gate arm lives in domain_branch_ok, which is ALSO the branch gate for
 * a park-bearing `if` — so this diff newly admits a return in a PARK-FREE
 * branch of one, where the join lands on a branch that has no park of its
 * own. */
static void
test_codegen_domain_return_escape_in_branch(void)
{
    assert_codegen("native_domain_return_escape_in_branch");
}

/* A VALUE-LESS return out of a Domain. The escape arm emits this edge in
 * full instead of delegating to the sync lowerer, so the no-value shape is
 * a path of its own (no result store, just defers -> join -> jump) and is
 * not covered by any of the cases above. It also re-checks the thing the
 * whole slice is for: the join still WAITS, so the sleeper's "child"
 * prints. */
static void
test_codegen_domain_return_escape_valueless(void)
{
    assert_codegen("native_domain_return_escape_valueless");
}

/* break OUT of a Domain nested in a loop — the second escape edge. It joins
 * on the way out like a `return` does, and the join WAITS, so the sleeper
 * prints. Without it the break jumps straight to the loop's done label with
 * the nursery still open, and terminate's join cancels the sleeper instead.
 *
 * Threading is the substance here: emit_async_domain_block used to pass
 * lctx = NULL into the body, so a break there hit the "no enclosing
 * resumable loop" loud-fail and the loop gate had to decline the whole
 * shape. */
static void
test_codegen_domain_break_escape(void)
{
    assert_codegen("native_domain_break_escape");
}

/* continue OUT of a Domain. Not a duplicate of the break case: it jumps to
 * lctx->cont, so the `_cont` label has to be emitted at all (block_has_own_
 * continue must descend through the WITH), and unlike a break it RE-ENTERS
 * the block — the next iteration re-runs velo_nursery_init after this
 * escape's join already fini'd the nursery and freed the pools. The VM half
 * shipped both edges; this is the native twin of
 * domain_continue_then_second_domain. Two iterations, so the sleeper's line
 * prints twice. */
static void
test_codegen_domain_continue_escape(void)
{
    assert_codegen("native_domain_continue_escape");
}

/* THE DEFER/JOIN SEAM on the escape edges — the native twin of the VM's
 * test_vm_domain_escape_defer_order, and until now the epic's only unpinned
 * agreement between the backends. The block's own defers run, THEN the
 * join, THEN the outer scopes'.
 *
 * It guards the class that produced this epic's only Blocker: the return
 * edge once evaluated its VALUE after the join (native `child/escape-expr`,
 * VM `escape-expr/child`), and nothing in the suite could see it.
 * Order-of-effects between the two backends is invisible to every value
 * assertion, so it takes a stdout diff. The child's sleep is what places
 * "child" BETWEEN the two defers, which is what localises the join rather
 * than merely proving both defers ran.
 *
 * Two cases because the two edges split their defers in separate code: the
 * return edge's outer range runs down to 0, the break edge's down to the
 * loop-entry mark. */
static void
test_codegen_domain_escape_defer_order(void)
{
    assert_codegen("native_domain_escape_defer_order");
}

static void
test_codegen_domain_break_defer_order(void)
{
    assert_codegen("native_domain_break_defer_order");
}

/* `d.cancel()` natively. A parity case cannot prove cancellation WORKS — drop
 * the verb and both backends change alike — so the behaviour is pinned by
 * the VM pair (domain_cancel_stops_children against its control). What this
 * pins is that native cancels at the same point and still JOINS afterwards:
 * the sleeper never prints on either side, and the block still yields 7. */
static void
test_codegen_domain_cancel(void)
{
    assert_codegen("native_domain_cancel");
}

/* Awaiting a CANCELLED child — and unlike the case above, this one IS a
 * legitimate parity case. The note there (a parity case cannot prove
 * cancellation works, because dropping the verb changes both backends
 * alike) does not apply: here the backends genuinely DISAGREED. The VM
 * broke the child's future and raised; native fulfilled velo__result at its
 * calloc'd zero and returned 0, a silent wrong answer where the child's
 * real result is
 * 1. assert_codegen sees exactly that divergence. */
static void
test_codegen_domain_cancel_await_raises(void)
{
    assert_codegen("native_domain_cancel_await_raises");
}

/* gitea #309: `match await f:` (domain_await_expr_ok) declined an escape
 * buried in ANY arm outright, unlike an if-branch return, which the
 * escape-join epic already admitted for a park-free branch. The match now
 * routes through emit_async_match once the subject await resolves, so its
 * arm bodies get the same domain_branch_ok admission and join emission as
 * every other Domain-valid arm/branch body. The literal-pattern and
 * wildcard-pattern arms are pinned separately since the gate/emitter code
 * does not key on pattern kind, only on "is this a domain_branch_ok-vetted
 * arm body" — a regression in one pattern class need not affect the
 * other. */
static void
test_codegen_match_await_return_literal_arm(void)
{
    assert_codegen("native_match_await_return_literal_arm");
}

static void
test_codegen_match_await_return_wildcard_arm(void)
{
    assert_codegen("native_match_await_return_wildcard_arm");
}

/* The `fail` and postfix `!` twins of the return case above (gitea #309) —
 * the ERROR edge's own join (interleaved with the ERROR-exit defers) must
 * fire before the escape leaves the arm's enclosing Domain, exactly as it
 * does for a `fail`/`!` written directly in the Domain body. */
static void
test_codegen_match_await_fail_arm(void)
{
    assert_codegen("native_match_await_fail_arm");
}

static void
test_codegen_match_await_tryprop_arm(void)
{
    assert_codegen("native_match_await_tryprop_arm");
}

/* `break`/`continue` from a match arm inside a park loop in a Domain body
 * (gitea #309) — until now block_has_unthreadable_loop_ctrl boxed any such
 * loop to the VM (emit_async_match walked arms with a NULL loop context),
 * so these two programs declined natively outright rather than mis-lowering;
 * the pin is the loop now admitting AND running at all, with the SUM
 * confirming the right iterations ran. */
static void
test_codegen_match_loop_break_arm(void)
{
    assert_codegen("native_match_loop_break_arm");
}

static void
test_codegen_match_loop_continue_arm(void)
{
    assert_codegen("native_match_loop_continue_arm");
}

/* A `match await f:` nested inside a park-free `if` inside a Domain body
 * (gitea #309), returning from an arm two levels down from the Domain body
 * itself — pins that the admission recurses (domain_branch_ok on the if's
 * body reaches the nested match exactly as it would one level up) rather
 * than being special-cased for the Domain-body top level alone. */
static void
test_codegen_match_nested_in_if_domain_return(void)
{
    assert_codegen("native_match_nested_in_if_domain_return");
}

/* GRANDCHILDREN (#60 slice 3): a spawned task opening its own Domain. The
 * pin is mostly that the generated C COMPILES AND RUNS at all — CHILD and
 * OWNER were an XOR in the struct and terminate emitters (the gate
 * guaranteed no task could be both), so the moment the fence came down the
 * emitted C referenced a velo__future member the owner struct did not have.
 * Measured: three compile errors, of which that one was the unpredicted
 * find. 7 (the grandchild) + 1.
 */
static void
test_codegen_grandchild_domain(void)
{
    assert_codegen("native_grandchild_domain");
}

/* Cancellation reaching generation THREE, from outside: main cancels its
 * Domain and the owner-child must cancel and join its OWN grandchild.
 * `leaf-finished` printing on neither side is the assertion.
 *
 * What this does NOT pin — measured, so it is not left as an implication —
 * is the ORDER of the owner and child halves of the child's terminate.
 * Swapping them (in a copy) leaves all three grandchild cases green,
 * because the parent is blocked on its join and only learns of the
 * completion when the run_fn RETURNS, so it cannot observe the future being
 * settled early. The order is still required, for the reason stated at the
 * child-settle block in codegen_async.c: a grandchild holds a bare future
 * out of this task's pool and str/region borrows into its arena. Making it
 * observable needs the give-up/deadline edge, where the child stops waiting
 * with grandchildren still live. */
static void
test_codegen_grandchild_cancel(void)
{
    assert_codegen("native_grandchild_cancel");
}

/* An owner-child with a BY-REF PARAM. The struct field, the child's adopt
 * and its terminate destroy are ONE SET on the CHILD axis; slice 3 moved
 * the field and left the other two on `!is_owner`, leaking the region plus
 * its copied body.
 *
 * READ THE LIMIT: this pins that the shape lowers and computes 7. It does
 * NOT pin the leak — the parity harness compiles the generated C with a
 * fixed gcc line and no sanitizer, so an emitted-C leak or use-after-free
 * is structurally invisible to it. The leak was proved by a hand ASan run,
 * and that harness gap is filed in the backlog as its own item, because it
 * is what let three memory defects through a green ladder. */
static void
test_codegen_grandchild_byref_param(void)
{
    assert_codegen("native_grandchild_byref_param");
}

/* An owner-child RETURNING the awaited by-ref value unchanged — one token
 * from the case above and a different path: with no expression built around
 * it the value ESCAPES, so it stays in the adoption POOL rather than a
 * per-binding slot, and terminate used to free that pool BEFORE the settle
 * that copies out of it. Same limit as above: the answer is pinned here,
 * the use-after-free was proved under ASan by hand. */
static void
test_codegen_grandchild_byref_escaping(void)
{
    assert_codegen("native_grandchild_byref_escaping");
}

/* NEITHER an owner nor a child: a Domain-less `main` that recvs a by-ref
 * channel element. The regression control for the axis split — the adoption
 * pool's MEMBER moved onto the child axis while its FREE stayed on
 * `!is_owner`, so this previously-working program emitted a free of a
 * member it no longer declared. Unlike its two siblings this one has real
 * teeth in CI: it is a COMPILE failure, which the parity harness does
 * catch. len("hello") = 5. */
static void
test_codegen_neither_owner_nor_child_byref_recv(void)
{
    assert_codegen("native_neither_owner_nor_child_byref_recv");
}

/* An owner-child that ALSO receives a by-ref channel element — the pin for
 * the velo__regions DE-DUPLICATION. Both halves of the struct emitter want
 * that pool (the owner arm for adopted await/select results, the child arm
 * for adopted recv elements), so a task that is both must end up with
 * exactly one member and one set of frees. 4 + len("hello world") = 15. */
static void
test_codegen_grandchild_byref_recv(void)
{
    assert_codegen("native_grandchild_byref_recv");
}

/* An owner-child whose own RESULT is by-reference: it adopts its
 * grandchild's str region on await and then hands its own str out through
 * the future its parent awaits — two region crossings in one task, a
 * combination only an owner-child can have. len("abc!") = 4. */
static void
test_codegen_grandchild_byref_result(void)
{
    assert_codegen("native_grandchild_byref_result");
}

/* The same cancellation from INSIDE: `d.cancel()` on an owner-child, so the
 * DOMAIN_CANCEL path runs off-main, and the block's own join then waits for
 * the cancelled grandchild. */
static void
test_codegen_grandchild_self_cancel(void)
{
    assert_codegen("native_grandchild_self_cancel");
}

/* NESTED `with Domain()` — #60 slice 4c. Three cases because the failure
 * modes are independent: the SLOTS (each scope needs its own nursery), and
 * the two ESCAPE edges (each must join every scope it leaves, innermost
 * first).
 *
 * Each was measured failing with the gate lifted and the emitter still
 * single-level: the nesting case diverged (native 2 vs the VM's 112, the
 * outer scope's child stranded by a re-initialised nursery), and BOTH
 * escape cases tripped emit_native_async_run's `state + 1 ==
 * native_async_state_count` assertion, because the count family already
 * charged for the joins the emitter was not emitting. */
static void
test_codegen_nested_domains(void)
{
    assert_codegen("native_nested_domains");
}

static void
test_codegen_nested_domain_return_escape(void)
{
    assert_codegen("native_nested_domain_return_escape");
}

static void
test_codegen_nested_domain_break_escape(void)
{
    assert_codegen("native_nested_domain_break_escape");
}

/* A FAULT must not let a park WAIT (backlog #66). FIVE of the eight park
 * emitters were missing or mis-placing the same already-faulted bail, so a
 * case per FAILURE MODE: a shared fix with one case would pin one emitter
 * and leave the rest free to regress. The recv park gets two — its loop
 * back edge is an edge the others cannot reach, and the guard was
 * unreachable there rather than absent. */
static void
test_codegen_fault_skips_domain_join(void)
{
    assert_codegen("native_fault_skips_domain_join");
}

static void
test_codegen_fault_skips_await_park(void)
{
    assert_codegen("native_fault_skips_await_park");
}

static void
test_codegen_fault_skips_select_park(void)
{
    assert_codegen("native_fault_skips_select_park");
}

static void
test_codegen_fault_skips_recv_park(void)
{
    assert_codegen("native_fault_skips_recv_park");
}

/* The recv loop's BACK EDGE — uncovered by the four above, all of which
 * fault BEFORE their park and so never cross one. The guard was emitted
 * before a label that is also the back-edge target, i.e. present and
 * unreachable. */
static void
test_codegen_fault_skips_recv_loop_backedge(void)
{
    assert_codegen("native_fault_skips_recv_loop_backedge");
}

/* The same edge in a child with nobody left to send: native returned
 * SUCCESS with the wrong value where the VM failed — the only shape in #66
 * whose exit codes disagree. */
static void
test_codegen_fault_skips_recv_loop_in_child(void)
{
    assert_codegen("native_fault_skips_recv_loop_in_child");
}

/* The two PRE-EXISTING guards that had no test — old debt, made visible in
 * one grep by folding every already-latched bail onto
 * emit_fault_bail_if_latched. Neutering that helper left 605 of 611 green
 * without these. */
static void
test_codegen_fault_skips_sleep_park(void)
{
    assert_codegen("native_fault_skips_sleep_park");
}

static void
test_codegen_fault_skips_send_park(void)
{
    assert_codegen("native_fault_skips_send_park");
}

/* SCOPE DEADLINES, promoted from the VM corpus (#59). Each of the four
 * waits on a child — the block's drain-join, an await, a select, a recv and
 * a SEND on a full channel, five in all — must now be bounded by the
 * enclosing `with Domain(<deadline>)`, and the CONTROL rows pin that an
 * unbounded block is untouched.
 *
 * These are the "native means the same thing" half. The VM PAIR they were
 * promoted from stays, because a parity case cannot see a bound that never
 * fires: delete the deadline and both backends change alike. */
static void
test_codegen_domain_deadline_cancels(void)
{
    assert_codegen("native_domain_deadline_cancels");
}

static void
test_codegen_domain_deadline_control(void)
{
    assert_codegen("native_domain_deadline_control");
}

static void
test_codegen_domain_deadline_not_reached(void)
{
    assert_codegen("native_domain_deadline_not_reached");
}

static void
test_codegen_domain_deadline_bounds_await(void)
{
    assert_codegen("native_domain_deadline_bounds_await");
}

static void
test_codegen_domain_deadline_bounds_select(void)
{
    assert_codegen("native_domain_deadline_bounds_select");
}

static void
test_codegen_domain_deadline_bounds_recv(void)
{
    assert_codegen("native_domain_deadline_bounds_recv");
}

/* The #59 x 4c interaction: which scope's deadline bounds a wait when
 * several are open. TIGHTEST-ENCLOSING, so an unbounded inner block is
 * still bounded by its outer one — the shape whose innermost reading a VM
 * review measured as a 3.010s run against a 200ms bound. */
static void
test_codegen_domain_deadline_outer_bounds_inner(void)
{
    assert_codegen("native_domain_deadline_outer_bounds_inner");
}

static void
test_codegen_domain_deadline_inner_is_tighter(void)
{
    assert_codegen("native_domain_deadline_inner_is_tighter");
}

/* DEC-TIMEOUT-6 (a): `timeout 0:` polls on both backends (the VM read 0 as no
 * timeout while native polled); a negative duration faults at the select on
 * both (native polled on it). */
void
test_codegen_select_timeout_zero(void)
{
    assert_codegen_value("select_timeout_zero_polls", 111);
    assert_fault_position("select_timeout_negative_faults", "select:");
}

/* The select COMPOSITION (both directions), a recv in a NON-OWNER child,
 * and what a zero deadline means (a fault now, DEC-TIMEOUT-7). All four were
 * review findings on the first cut of #59: the composition shipped unpinned,
 * and the other two were Blockers — emitted C that did not compile, and a
 * silent inversion of what a zero deadline means. */
static void
test_codegen_domain_deadline_scope_beats_select_timeout(void)
{
    assert_codegen("native_domain_deadline_scope_beats_select_timeout");
}

static void
test_codegen_domain_deadline_select_timeout_is_tighter(void)
{
    assert_codegen("native_domain_deadline_select_timeout_is_tighter");
}

static void
test_codegen_domain_deadline_recv_in_non_owner_child(void)
{
    assert_codegen("native_domain_deadline_recv_in_non_owner_child");
}

static void
test_codegen_domain_deadline_zero_and_none(void)
{
    assert_codegen_out("native_domain_deadline_none_is_unbounded",
                       "SLOW-RAN\n");
    assert_fault_position("native_domain_deadline_zero_faults",
                          "with Domain(z) as d:");
    assert_codegen_value("native_domain_deadline_sub_ms_rounds_up", 7);
}

/* The FIFTH wait — a send on a full channel — with a VM twin, because if
 * BOTH backends stopped bounding it a parity case alone would pass. */
static void
test_codegen_domain_deadline_bounds_send(void)
{
    assert_codegen("native_domain_deadline_bounds_send");
}

/* A bounded Domain must MAKE a program fallible (its deadline range check
 * raises), and the out-of-range arm itself. Both are review findings: the
 * first was a Blocker introduced by the fix for the second. */
static void
test_codegen_domain_deadline_no_other_fallible_op(void)
{
    assert_codegen("native_domain_deadline_no_other_fallible_op");
}

static void
test_codegen_domain_deadline_out_of_range_raises(void)
{
    assert_codegen("native_domain_deadline_out_of_range_raises");
}

/* recv(ch, timeout=d) -> `T ! TimeoutError` (gitea #24, PT-S1): every row an
 * ABSOLUTE expectation on both backends, so a timed recv that never times out,
 * or always does, fails. */
static void
test_codegen_timed_recv_basic(void)
{
    assert_codegen_out("timed_recv_basic",
                       "poll empty 0\npoll got 3\ntimed out after 20\n"
                       "got 7\npoint 1 2\nno point 5\n");
}

/* A while loop, if/else in a for, a struct method, a sum, an optional and a
 * tuple element, a `!` that propagates the TimeoutError, a Domain body. */
static void
test_codegen_timed_recv_contexts(void)
{
    assert_codegen_out("timed_recv_contexts",
                       "total 3\nelse none 1\nif got 40\nnone after 1\n"
                       "hello\nci 3\nopt none\nstrict 105\n"
                       "strict timeout 2\ndom got 9\ntup 1 a\n");
}

/* A cancel reaches a parked timed recv; a recv loop whose recv times out;
 * a timed recv in a select arm. */
static void
test_codegen_timed_recv_cancel_loop_select(void)
{
    assert_codegen_out("timed_recv_cancel_loop_select",
                       "cancelled\nloop 3003\nsel got 77\nh 5\n");
}

/* A closed, drained channel faults a timed recv as it faults a bare one; a
 * negative timeout faults before anything is taken; a nearer Domain deadline
 * fails the wait; a faulting timeout operand faults at once. */
static void
test_codegen_timed_recv_faults(void)
{
    assert_fault_position_msg_after(
        "timed_recv_closed", "match recv(ch, timeout=11ms)", "v 1\n",
        velo_lang_fault_text(VELO_LANG_FAULT_CHAN_RECV_CLOSED));
    assert_fault_position_msg_after("timed_recv_bad_timeout",
                                    "r = recv(ch, timeout=n)", "before\n",
                                    VELO_LANG_FAULT_RECV_TIMEOUT_TEXT);
    assert_codegen("timed_recv_domain_deadline");
    assert_fault_position_msg_after("timed_recv_timeout_operand_faults",
                                    "r = recv(ch, timeout=xs[5] + 10000)",
                                    "before\n", "index out of range");
}

/* recv(ch, timeout=None) waits with no deadline (PT-S1b): the literal, an
 * `int | None` holding None or a duration; a Domain deadline still fails it; a
 * negative timeout in an `int | None` faults. */
static void
test_codegen_timed_recv_none(void)
{
    assert_codegen_out("timed_recv_none", "literal None got 7\ngot 7\n"
                                          "timed out 5\ngot 8\n");
    assert_codegen("timed_recv_none_domain_deadline");
    assert_fault_position_msg_after("timed_recv_bad_optional_timeout",
                                    "r = recv(ch, timeout=n)", "before\n",
                                    VELO_LANG_FAULT_RECV_TIMEOUT_TEXT);
}

/* ask(ch, v, timeout=d) -> `Resp ! TimeoutError` (gitea #24, PT-S2): answered
 * in time, timed out with the late reply dropped and the next call answered,
 * a poll, None and an `int | None`; every row an absolute expectation. */
static void
test_codegen_timed_ask_basic(void)
{
    assert_codegen_out("timed_ask_basic",
                       "got 50\ntimed out 20\ngot after late 30\n"
                       "none got 40\nsome timed out 1\n");
    assert_codegen_out("timed_ask_full",
                       "full timed out 30\npoll timed out 0\nfiller got r1\n");
    assert_codegen_out("timed_ask_abandoned_ref", "timed out 10\ngot fast 1\n");
}

/* A loop, an if, a struct method, a `!` on the ask and on a method, a
 * discarded result and a Domain body, with by-reference request and reply. */
static void
test_codegen_timed_ask_contexts(void)
{
    assert_codegen_out("timed_ask_contexts", "loop 1 1\nloop 2 2\nmethod m 3\n"
                                             "strict 3\ndom z\n");
}

/* A negative timeout faults before anything is posted; a closed channel
 * faults as for a bare ask; a nearer Domain deadline fails the wait, a farther
 * one leaves both waits to the ask's own deadline; the request is evaluated
 * (and faults) before the timeout. */
static void
test_codegen_timed_ask_faults(void)
{
    assert_fault_position_msg_after("timed_ask_bad_timeout",
                                    "r = ask(inbox, 1, timeout=n)", "before\n",
                                    VELO_LANG_FAULT_ASK_TIMEOUT_TEXT);
    assert_fault_position_msg_after(
        "timed_ask_closed", "r = ask(inbox, 1, timeout=10ms)", "before\n",
        velo_lang_fault_text(VELO_LANG_FAULT_ASK_CLOSED));
    assert_codegen("timed_ask_domain_deadline");
    assert_codegen_out("timed_ask_bounded_domain",
                       "reply wait t 30\nfull t 30\nfiller t 300\n");
    assert_fault_position_msg_after(
        "timed_ask_operand_order", "r = ask(inbox, xs[3], timeout=tmo(5))",
        "val 1\ntmo 0\nt 0\n", "index out of range");
}
#endif /* VELO_CG_RUNS */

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
    RUN_TEST(test_codegen_chan_use_after_join);
    RUN_TEST(test_codegen_chan_close_recycled);
    RUN_TEST(test_codegen_chan_mint_only);
    RUN_TEST(test_codegen_dunder_pool_threading);
    RUN_TEST(test_codegen_domain_in_loop);
    RUN_TEST(test_codegen_domain_in_loop_select_timeout);
    RUN_TEST(test_codegen_domain_return_escape);
    RUN_TEST(test_codegen_domain_return_escape_expr_order);
    RUN_TEST(test_codegen_domain_return_escape_defer_value);
    RUN_TEST(test_codegen_domain_return_escape_in_branch);
    RUN_TEST(test_codegen_domain_return_escape_valueless);
    RUN_TEST(test_codegen_domain_break_escape);
    RUN_TEST(test_codegen_domain_continue_escape);
    RUN_TEST(test_codegen_domain_escape_defer_order);
    RUN_TEST(test_codegen_domain_break_defer_order);
    RUN_TEST(test_codegen_domain_cancel);
    RUN_TEST(test_codegen_domain_cancel_await_raises);
    RUN_TEST(test_codegen_match_await_return_literal_arm);
    RUN_TEST(test_codegen_match_await_return_wildcard_arm);
    RUN_TEST(test_codegen_match_await_fail_arm);
    RUN_TEST(test_codegen_match_await_tryprop_arm);
    RUN_TEST(test_codegen_match_loop_break_arm);
    RUN_TEST(test_codegen_match_loop_continue_arm);
    RUN_TEST(test_codegen_match_nested_in_if_domain_return);
    RUN_TEST(test_codegen_grandchild_domain);
    RUN_TEST(test_codegen_grandchild_cancel);
    RUN_TEST(test_codegen_grandchild_self_cancel);
    RUN_TEST(test_codegen_nested_domains);
    RUN_TEST(test_codegen_nested_domain_return_escape);
    RUN_TEST(test_codegen_nested_domain_break_escape);
    RUN_TEST(test_codegen_fault_skips_domain_join);
    RUN_TEST(test_codegen_fault_skips_await_park);
    RUN_TEST(test_codegen_fault_skips_select_park);
    RUN_TEST(test_codegen_fault_skips_recv_park);
    RUN_TEST(test_codegen_fault_skips_recv_loop_backedge);
    RUN_TEST(test_codegen_fault_skips_recv_loop_in_child);
    RUN_TEST(test_codegen_fault_skips_sleep_park);
    RUN_TEST(test_codegen_fault_skips_send_park);
    RUN_TEST(test_codegen_domain_deadline_cancels);
    RUN_TEST(test_codegen_domain_deadline_control);
    RUN_TEST(test_codegen_domain_deadline_not_reached);
    RUN_TEST(test_codegen_domain_deadline_bounds_await);
    RUN_TEST(test_codegen_domain_deadline_bounds_select);
    RUN_TEST(test_codegen_domain_deadline_bounds_recv);
    RUN_TEST(test_codegen_domain_deadline_outer_bounds_inner);
    RUN_TEST(test_codegen_domain_deadline_inner_is_tighter);
    RUN_TEST(test_codegen_domain_deadline_scope_beats_select_timeout);
    RUN_TEST(test_codegen_select_timeout_zero);
    RUN_TEST(test_codegen_domain_deadline_select_timeout_is_tighter);
    RUN_TEST(test_codegen_domain_deadline_recv_in_non_owner_child);
    RUN_TEST(test_codegen_domain_deadline_zero_and_none);
    RUN_TEST(test_codegen_domain_deadline_bounds_send);
    RUN_TEST(test_codegen_domain_deadline_no_other_fallible_op);
    RUN_TEST(test_codegen_domain_deadline_out_of_range_raises);
    RUN_TEST(test_codegen_grandchild_byref_recv);
    RUN_TEST(test_codegen_grandchild_byref_result);
    RUN_TEST(test_codegen_grandchild_byref_param);
    RUN_TEST(test_codegen_grandchild_byref_escaping);
    RUN_TEST(test_codegen_neither_owner_nor_child_byref_recv);
    RUN_TEST(test_codegen_recv_first_while_in_domain);
    RUN_TEST(test_codegen_chan_sync_send_helper);
    RUN_TEST(test_codegen_len_chan);
    RUN_TEST(test_codegen_call_root_containers);
    RUN_TEST(test_codegen_chan_cap_emission);
    RUN_TEST(test_codegen_timed_recv_basic);
    RUN_TEST(test_codegen_timed_recv_contexts);
    RUN_TEST(test_codegen_timed_recv_cancel_loop_select);
    RUN_TEST(test_codegen_timed_recv_faults);
    RUN_TEST(test_codegen_timed_recv_none);
    RUN_TEST(test_codegen_timed_ask_basic);
    RUN_TEST(test_codegen_timed_ask_contexts);
    RUN_TEST(test_codegen_timed_ask_faults);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
