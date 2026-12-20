/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_entry_extern_eval.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * Entry points and argument lines, the debug module, the decline report,
 * @extern emission, evaluation order, fields, implicit dunders and the first
 * struct/method cases. (The end-to-end @extern runs and VM coroutine fixtures
 * are in test_lang_codegen_extern_runs.c.)
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/, the shared harness in lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/stdlib.h" /* velo_lang_stdlib_source (the math fault pin) */
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_load.h" /* velo_case_load: a case that imports */
#include "unity.h"

#if VELO_CG_RUNS

/* A bare `list` (an untyped List[any]) is rejected by every backend: the
 * container-element restriction is now part of the shared type checker, so the
 * language is statically typed for the interpreters too, not just the C
 * backend.
 */
void
test_codegen_rejects_bare_list(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task f(xs: list) -> int:\n"
                      "    \"\"\"len of an untyped list\"\"\"\n"
                      "    return len(xs)\n"
                      "task main() -> int:\n"
                      "    \"\"\"call it\"\"\"\n"
                      "    return f([1, 2, 3])\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    /* C backend (recording check) rejects the untyped container. */
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, crc);

    /* The interpreters' (non-recording) check now rejects it too. */
    TEST_ASSERT_NOT_EQUAL(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* `Out[T]` runs on BOTH backends and they agree — the VM through a libffi
 * scratch slot whose address is the argument, native C through a
 * wrapper-local temp passed as `&temp`.
 *
 * This case REPLACED a "neither backend lowers it" pin, and that is the shape
 * worth keeping in mind: while the feature was front-end only, the refusal was
 * pinned for both backends in ONE test, so finishing one half could not
 * satisfy it. Landing the halves together is what turned that test into this
 * one.
 *
 * FFI-gated: the ORACLE is the VM, which reaches lib="c"/"m" through libffi. */
void
test_codegen_extern_out_params(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen("extern_out_params");
    /* Two outs in one call, a void C return whose single out comes back BARE,
     * and `main` declared BEFORE the externs — the ordering that actually
     * reaches the call-site NULL guards. */
    assert_codegen("extern_out_multi_and_bare");
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C runtime");
#endif
}

/* gitea #177 (conditional EXPRESSION `X if C else Y`): the classifier-app
 * dream listing's exact line, then a sweep of one shape per arm kind (int,
 * float via widening, str, bool, struct, enum, list), the return-value
 * form, a conditional SPAWN argument, a for-loop body, and right-
 * associative nesting -- one differential run folds every shape into a
 * single case. assert_codegen_value additionally fixes the chain's actual
 * ANSWER (assert_codegen alone cannot catch a wrong value the two backends
 * SHARE, since a shared C core reads one predicate on both sides). The
 * last case pins the await-in-an-arm DECLINE (see native_expr_ok's
 * VELO_AST_COND doc in codegen_gate.c): no special async arm was added
 * there, so this is the falls-out-of-the-existing-walk claim, pinned. */
void
test_codegen_cond_expr(void)
{
    assert_codegen("cond_expr_dream_listing_line");
    assert_codegen("cond_expr_scalar_and_container_arms");
    assert_codegen_value("cond_expr_absolute_value", 2);
    assert_codegen_value("cond_expr_int_arm_widens_native", 11);
    /* The review's Should-fix: an expected type reaches both arms (a lambda
     * in an arm infers), pinned absolute — see check_expr_expected's COND
     * arm in typecheck.c. */
    assert_codegen_value("cond_expr_lambda_arms_infer_from_context", 4);
    assert_codegen_value("cond_expr_await_arm", 42);
}

/* A local name RE-BOUND at a different type is a VALID program — the checker
 * types it and the VM runs it — but the C backend declares one variable per
 * local NAME, typed from that name's FIRST binding. So `for n in ps` over a
 * list of structs followed by `mut n: int = 5` used to emit `n = 5` against a
 * `struct P *n`: C that DOES NOT COMPILE, accepted by the gate, caught only by
 * the C compiler. That is a native-lowering HOLE, not a decline, and it bit
 * this feature's own examples four times.
 *
 * The gate must DECLINE it (falling to the VM), and must decline ONLY it: the
 * same name re-bound at the SAME type is representable and stays native. */
void
test_codegen_declines_local_rebound_at_other_type(void)
{
    const char *collide = "\"\"\"m\"\"\"\n"
                          "struct P:\n"
                          "    v: int\n"
                          "task main() -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    mut ps: List[P] = []\n"
                          "    ps.append(P(7))\n"
                          "    mut s: int = 0\n"
                          "    for n in ps:\n"
                          "        s = s + n.v\n"
                          "    mut n: int = 5\n"
                          "    return s + n\n";
    /* Same name, SAME type — representable, and must stay native. */
    const char *same = "\"\"\"m\"\"\"\n"
                       "task main() -> int:\n"
                       "    \"\"\"d\"\"\"\n"
                       "    for i in [1, 2, 3]:\n"
                       "        print(i)\n"
                       "    mut i: int = 9\n"
                       "    return i\n";

    /* The SHAPES the first attempt let through. Each is the same collision
     * reached by a different statement kind, and each emitted uncompilable C
     * until the gate walked the binding structure the emitter actually uses.
     * `P -> Q` is the one a ctype-only comparison cannot see at all: every
     * struct is CT_STRUCT. */
    const char *head = "\"\"\"m\"\"\"\n"
                       "struct P:\n"
                       "    v: int\n"
                       "struct Q:\n"
                       "    w: int\n"
                       "task main() -> int:\n"
                       "    \"\"\"d\"\"\"\n"
                       "    mut ps: List[P] = []\n"
                       "    ps.append(P(7))\n"
                       "    for n in ps:\n"
                       "        print(n.v)\n";
    /* Since #31's NAME ALLOCATION these shapes LOWER (a second C variable
     * per incompatible binding) — every statement kind the binding visitor
     * walks. Since gitea #287 a MATCH-ARM CAPTURE allocates through the same
     * engine (lower_match_capture_target), so a capture mixed with a
     * statement binding of the name lowers too, like any other pair of
     * bindings. The allocator's one remaining residue is a rebinding THROUGH
     * a comprehension. */
    const char *tails[] = {
        "    mut n: Q = Q(3)\n    return n.w\n", /* struct -> struct */
        "    if 2 > 1:\n        mut n: int = 5\n    return 0\n", /* elif chain
                                                                  */
        "    n = 5\n    return n\n", /* plain assign */
        "    match 1:\n        case n:\n            print(n)\n"
        "    return 0\n", /* gitea #287: a match capture MIXED with the loop
                           * binding now allocates its own C variable rather
                           * than declining */
        "    for n in [1, 2]:\n        print(n)\n    return 0\n", /* 2nd loop */
        "    mut n: List[str] = [str(x) for x in [1, 2]]\n"
        "    return 0\n", /* rebound THROUGH a comprehension (a str element:
                           * the parallel rewrite keeps the comprehension) */
        "    mut k: int = 0\n"
        "    while k < 2:\n"
        "        mut n: int = 5\n"
        "        k += 1\n"
        "    return 0\n", /* cross-type rebind inside a loop body with NO
                           * top-of-body use: the checker's back-edge
                           * re-check accepts it, and allocation lowers it
                           * (a top-of-body use is checker-REJECTED — see
                           * test_tc_branch_rebind_poison) */
    };
    const bool tail_native[] = {true, true, true, true, true, false, true};
    for (size_t t = 0; t < sizeof tails / sizeof tails[0]; t++) {
        char src[1024];
        (void)snprintf(src, sizeof src, "%s%s", head, tails[t]);
        velo_token_list_t tk;
        velo_ast_node_t *pr = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(src, strlen(src), &tk));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&tk, &pr, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(pr, NULL));
        FILE *sk = tmpfile();
        TEST_ASSERT_NOT_NULL(sk);
        velo_error_code_t rc = velo_lang_codegen_c(pr, sk, NULL);
        fclose(sk);
        if (tail_native[t]) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, rc,
                "a re-bound local now ALLOCATES a second C variable — this "
                "statement kind must lower natively");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, rc,
                "the allocator's residue (capture mix / comprehension "
                "rebind) must decline, not emit C that will not compile");
        }
        velo_ast_free(pr);
        velo_token_list_destroy(&tk);
    }

    /* A compound assign READS the local, so it mutates rather than binds — it
     * must not be mistaken for a second binding at the right-hand type. */
    const char *compound = "\"\"\"m\"\"\"\n"
                           "task main() -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    total: float = 0\n"
                           "    for v in [1, 2, 3]:\n"
                           "        total += v\n"
                           "    return 0\n";

    const char *srcs[3] = {collide, same, compound};
    bool want_native[3] = {true, true, true}; /* collide ALLOCATES since #31 */
    for (int k = 0; k < 3; k++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(srcs[k], strlen(srcs[k]), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        /* Both are valid programs: the checker accepts either. */
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));

        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (want_native[k]) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, crc,
                "a name re-bound at the SAME type is representable");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "an allocator-residue rebinding must decline, not emit C "
                "that will not compile");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* The rebinding gate's harder reaches: a PARAM is a name's first binding (so
 * the probe must be seeded from it, or `task f(n: P)` then `mut n: int = 5`
 * emits `n = 5` against a `struct velo_user_P *` — the original hole through
 * the parameter door); a sum/protocol local is declared as the ONE tagged
 * `velo_cgproto` spelling, which absorbs a struct reassignment but NOT a
 * scalar re-let, and only in that direction; a match-pattern capture coexists
 * with other captures but with no other binding kind; and a binding inside a
 * MATCH ARM BODY is a binding like any other. Each row is a valid program (the
 * checker accepts it) whose gate verdict is pinned. */
void
test_codegen_rebinding_params_tagged_and_captures(void)
{
    /* Blocker: the param-typed declaration, re-bound at int in the body. */
    const char *param_rebind = "\"\"\"m\"\"\"\n"
                               "struct P:\n"
                               "    v: int\n"
                               "task f(n: P) -> int:\n"
                               "    \"\"\"d\"\"\"\n"
                               "    mut n: int = 5\n"
                               "    return n\n"
                               "task main() -> int:\n"
                               "    \"\"\"d\"\"\"\n"
                               "    return f(P(1))\n";
    /* A sum local re-LET at a scalar: the tagged declaration cannot hold a
     * bare int. (A plain `s = 5` is an assignment the CHECKER rejects; the
     * re-let is the accepted form, so the gate is the only guard.) */
    const char *sum_scalar = "\"\"\"m\"\"\"\n"
                             "struct A:\n"
                             "    v: int\n"
                             "struct B:\n"
                             "    w: int\n"
                             "type S = A | B\n"
                             "task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    mut s: S = A(3)\n"
                             "    mut s: int = 5\n"
                             "    return s\n";
    /* The same collision through a PROTOCOL local — emit_native_type spells
     * CT_PROTOCOL and CT_SUM identically, so the rule must cover both. */
    const char *proto_scalar = "\"\"\"m\"\"\"\n"
                               "protocol Sh:\n"
                               "    def area(self) -> int\n"
                               "struct Sq:\n"
                               "    side: int\n"
                               "    def area(self) -> int:\n"
                               "        \"\"\"d\"\"\"\n"
                               "        return self.side * self.side\n"
                               "task main() -> int:\n"
                               "    \"\"\"d\"\"\"\n"
                               "    mut s: Sh = Sq(5)\n"
                               "    mut s: int = 7\n"
                               "    return s\n";
    /* A protocol local REASSIGNED across concrete types converts at the
     * assignment — representable, and it must stay native. */
    const char *proto_struct = "\"\"\"m\"\"\"\n"
                               "protocol Sh:\n"
                               "    def area(self) -> int\n"
                               "struct Sq:\n"
                               "    side: int\n"
                               "    def area(self) -> int:\n"
                               "        \"\"\"d\"\"\"\n"
                               "        return self.side * self.side\n"
                               "struct Re:\n"
                               "    w: int\n"
                               "    h: int\n"
                               "    def area(self) -> int:\n"
                               "        \"\"\"d\"\"\"\n"
                               "        return self.w * self.h\n"
                               "task main() -> int:\n"
                               "    \"\"\"d\"\"\"\n"
                               "    mut s: Sh = Sq(5)\n"
                               "    total: int = s.area()\n"
                               "    s = Re(4, 3)\n"
                               "    return total + s.area()\n";
    /* The absorption is ONE-WAY: a declaration typed from a concrete struct
     * cannot store a tagged value bound later. */
    const char *struct_then_sum = "\"\"\"m\"\"\"\n"
                                  "struct A:\n"
                                  "    v: int\n"
                                  "struct B:\n"
                                  "    w: int\n"
                                  "type S = A | B\n"
                                  "task pick() -> S:\n"
                                  "    \"\"\"d\"\"\"\n"
                                  "    return B(2)\n"
                                  "task main() -> int:\n"
                                  "    \"\"\"d\"\"\"\n"
                                  "    c = A(3)\n"
                                  "    first: int = c.v\n"
                                  "    mut c: S = pick()\n"
                                  "    return first\n";
    /* The plainest generic reassignment: the annotation's type node and the
     * call's return type node are different POINTERS for the same type, so an
     * identity that compares them over-declines this. It must stay native. */
    const char *generic_reassign = "\"\"\"m\"\"\"\n"
                                   "struct Box[T]:\n"
                                   "    value: T\n"
                                   "task mk(v: int) -> Box[int]:\n"
                                   "    \"\"\"d\"\"\"\n"
                                   "    return Box(v)\n"
                                   "task main() -> int:\n"
                                   "    \"\"\"d\"\"\"\n"
                                   "    mut b: Box[int] = Box(1)\n"
                                   "    b = mk(7)\n"
                                   "    return b.value\n";
    /* One name captured in TWO arms is how match is written; the capture rule
     * must not newly decline it. */
    const char *capture_two_arms = "\"\"\"m\"\"\"\n"
                                   "struct A:\n"
                                   "    v: int\n"
                                   "struct B:\n"
                                   "    w: int\n"
                                   "    h: int\n"
                                   "type S = A | B\n"
                                   "task pick(s: S) -> int:\n"
                                   "    \"\"\"d\"\"\"\n"
                                   "    match s:\n"
                                   "        case A(v):\n"
                                   "            return v\n"
                                   "        case B(v, h):\n"
                                   "            return v + h\n"
                                   "    return 0\n"
                                   "task main() -> int:\n"
                                   "    \"\"\"d\"\"\"\n"
                                   "    return pick(A(3)) + pick(B(4, 5))\n";
    /* A binding inside a match ARM BODY collides like any other — the binding
     * traversal recurses into arm bodies, which the first attempt's walk did
     * not. */
    const char *arm_body = "\"\"\"m\"\"\"\n"
                           "struct P:\n"
                           "    v: int\n"
                           "task main() -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    mut ps: List[P] = []\n"
                           "    ps.append(P(7))\n"
                           "    for n in ps:\n"
                           "        print(n.v)\n"
                           "    match 1:\n"
                           "        case 1:\n"
                           "            mut n: int = 5\n"
                           "            print(n)\n"
                           "        case _:\n"
                           "            pass\n"
                           "    return 0\n";

    const char *srcs[] = {param_rebind,     sum_scalar,      proto_scalar,
                          proto_struct,     struct_then_sum, generic_reassign,
                          capture_two_arms, arm_body};
    /* Since #31's name allocation an incompatible rebinding
     * (param/sum/proto/arm-body) mints a second C variable instead of
     * declining; the absorb rows were native already. struct_then_sum now
     * LOWERS too: the rebinding allocates (as above), AND a boundary-copyable
     * SUM return is now native — the return emitter widens the concrete struct
     * into the {tag, obj} velo_cgproto, and an awaited sum result is
     * deep-copied (the sum-boundary increments). `pick() -> S` (S = A | B,
     * plain structs) is boundary-copyable. */
    const bool want_native[] = {true, true, true, true, true, true, true, true};
    for (size_t k = 0; k < sizeof srcs / sizeof srcs[0]; k++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(srcs[k], strlen(srcs[k]), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        /* Every row is a valid program — only the gate's verdict differs. */
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));

        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (want_native[k]) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, crc,
                "a representable rebinding/reassignment must stay native");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "an unrepresentable rebinding must decline, not emit C that "
                "will not compile");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }

    /* The premise the gate's generic rule rests on: the CHECKER forbids one
     * name holding two instantiations of one generic struct, so an equal
     * sdecl implies an equal C name and the instantiation is NOT part of the
     * identity. If this ever starts type-checking, the gate needs the
     * instantiation back. */
    const char *two_inst = "\"\"\"m\"\"\"\n"
                           "struct Box[T]:\n"
                           "    value: T\n"
                           "task main() -> int:\n"
                           "    \"\"\"d\"\"\"\n"
                           "    mut b: Box[int] = Box(1)\n"
                           "    b = Box(\"x\")\n"
                           "    return b.value\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(two_inst, strlen(two_inst), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_NOT_EQUAL_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck(prog, NULL),
        "one name at two instantiations must stay a CHECKER error");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The rebinding gate reaches into DOMAIN blocks. collect_locals had no WITH
 * case, so a name bound ONLY inside `with Domain()` never entered the gate's
 * name loop: `x: int = await f1` then `x: List[int] = await f2` was accepted,
 * and the emitter declared x int64_t from the first binding — uncompilable C
 * when x was used after the block, and (worse) a silently-wrong pointer-width
 * `velo_future_get` that skipped the list deep-copy when it was not. A select
 * `case n =` capture is the adjacent door. Both then declined; since gitea
 * #800 (#782's frame members plus every park bind spelled by its own
 * binding) the int-then-list re-let and the list-then-int select capture
 * LOWER -- their absolute pins are retype_async_domain_relet_list and
 * retype_async_select_capture_list (33_retype_frame.velo). A spawn FUTURE
 * re-let still declines (its member is always a velo_future_t *). */
void
test_codegen_rebinding_in_domain_blocks(void)
{
    static const char *const head = "\"\"\"m\"\"\"\n"
                                    "task wi() -> int:\n"
                                    "    \"\"\"d\"\"\"\n"
                                    "    return 7\n"
                                    "task wl() -> List[int]:\n"
                                    "    \"\"\"d\"\"\"\n"
                                    "    xs: List[int] = [1, 2]\n"
                                    "    return xs\n"
                                    "task main() -> int:\n"
                                    "    \"\"\"d\"\"\"\n"
                                    "    with Domain() as dom:\n";
    static const struct {
        const char *tail;
        bool native;
    } rows[] = {
        /* Domain-only int-then-list re-let: the once-proven miscompile,
         * native since gitea #800 (each await writes its own member). */
        {"        f1 = spawn wi() inside dom\n"
         "        f2 = spawn wl() inside dom\n"
         "        x: int = await f1\n"
         "        x: List[int] = await f2\n"
         "    return len(x)\n",
         true},
        /* A spawn future re-let at int. */
        {"        a = spawn wi() inside dom\n"
         "        f = spawn wi() inside dom\n"
         "        a: int = await f\n"
         "    return a\n",
         false},
        /* A select capture + an int LET of one name: both are int64 — stays
         * native. */
        {"        f1 = spawn wi() inside dom\n"
         "        f2 = spawn wi() inside dom\n"
         "        n: int = await f1\n"
         "        select:\n"
         "            case n = await f2:\n"
         "                pass\n"
         "    return n\n",
         true},
        /* A select capture + a LIST binding of one name: two members
         * since gitea #800 -- native. */
        {"        f1 = spawn wl() inside dom\n"
         "        f2 = spawn wi() inside dom\n"
         "        n: List[int] = await f1\n"
         "        select:\n"
         "            case n = await f2:\n"
         "                pass\n"
         "    return 0\n",
         true},
    };
    for (size_t k = 0; k < sizeof rows / sizeof rows[0]; k++) {
        char src[1024];
        (void)snprintf(src, sizeof src, "%s%s", head, rows[k].tail);
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(src, strlen(src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        /* Every row is a valid program the VM runs; only the gate differs. */
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));

        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        if (rows[k].native) {
            TEST_ASSERT_EQUAL_INT_MESSAGE(
                VELO_SUCCESS, crc,
                "a frame name re-bound at another type is representable");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "a spawn-future name re-bound at another type must decline");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A select arm-body-only local persists — compiled, RUN, and diffed against
 * the VM (the case text explains the hole). */
void
test_codegen_select_arm_body_local(void)
{
    assert_codegen("select_arm_body_local");
}

/* `@sizeof` folds in the front end, so the two backends carry the SAME number
 * — that is what this compiles and runs. The generated C also carries the
 * model's RECEIPT: one `_Static_assert` per struct a `@sizeof` answered for,
 * so a target whose layout differs fails to compile instead of running with a
 * wrong constant baked in. (The assertions are checked by the fact that this
 * program compiles at all; their text is pinned below.) */
void
test_codegen_sizeof(void)
{
    assert_codegen("native_sizeof");
}

/* The receipt itself: emitted for the struct that was asked about, after its
 * definition, and NOT for a struct nobody took the size of. */
void
test_codegen_sizeof_static_assert(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "struct Point:\n"
                      "    \"\"\"asked about\"\"\"\n"
                      "    x: int\n"
                      "    y: int\n"
                      "\n"
                      "struct Other:\n"
                      "    \"\"\"never asked about\"\"\"\n"
                      "    w: int\n"
                      "\n"
                      "enum Kind:\n"
                      "    \"\"\"asked about: an enum's width is the one guess "
                      "in the scalar table\"\"\"\n"
                      "    ONE\n"
                      "\n"
                      "task main() -> int:\n"
                      "    \"\"\"Entry.\"\"\"\n"
                      "    o: Other = Other(1)\n"
                      "    return @sizeof(Point) + @sizeof(Kind) + o.w\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag));
    velo_close_memstream(mem, &buf, &len);

    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "_Static_assert(sizeof(struct velo_user_Point) == 16"),
        buf);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "\"@sizeof(Point) disagrees with this target\""), buf);
    /* An ENUM is receipted too, and for the sharper reason: C leaves an
     * enumerated type's width implementation-defined, so a BARE @sizeof of one
     * would otherwise fold to a number nothing checks. Under -fshort-enums this
     * assertion is what fires. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "_Static_assert(sizeof(enum velo_user_Kind) == 4"), buf);
    /* Only what was asked about — a receipt for every struct would be noise,
     * and would fail a program that never depended on the model at all. */
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo_user_Other) =="), buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* `@abi[prefix="myns"]` moves the WHOLE user namespace, and the default moves
 * nothing.
 *
 * ONE PROGRAM, EMITTED TWICE — with the attribute and without — because the
 * two halves are the same claim from opposite sides, and a test of only the
 * first would pass against an emitter that had simply started spelling `myns_`
 * everywhere. The absence assertions are the load-bearing ones: `velo_user_`
 * must not survive anywhere except the entry pair, which is what catches a
 * mint site that kept its literal. That was not hypothetical — the per-struct
 * set/dict helpers recovered the bare user name by skipping a HARDCODED ten
 * bytes (`sn + 10`, the width of `"velo_user_"`), so a four-byte prefix would
 * have read from the middle of the struct's own name.
 *
 * THE ENTRY PAIR IS EXEMPT ON PURPOSE, and asserted so, not merely tolerated:
 * `velo_user_main___I___task_t` / `velo_user_main___I___run` have internal
 * linkage and a fixed ABI — tests/system/codegen_driver.c constructs them by
 * name — so they are the unit's entry contract rather than its linkage surface,
 * fixed by the driver and not moved by a prefix. */
void
test_codegen_abi_prefix_renames_the_user_namespace(void)
{
    /* A struct (so the type name, the constructor and the set helpers are all
     * in play), a struct METHOD (the member joint), a non-entry TASK (the one
     * symbol with external linkage), and `main`. */
    const char *body = "\"\"\"m\"\"\"\n"
                       "@derive[eq, hash]\n"
                       "struct Point:\n"
                       "    \"\"\"A point.\"\"\"\n"
                       "    x: int\n"
                       "    def bump(self) -> int:\n"
                       "        \"\"\"d\"\"\"\n"
                       "        return self.x + 1\n"
                       "task helper(n: int) -> int:\n"
                       "    \"\"\"d\"\"\"\n"
                       "    p = Point(n)\n"
                       "    return p.bump()\n"
                       /* AN ASYNC TASK, and an async `main` that awaits it.
                        * The async family mints its own name stem
                        * (cg_async_name_stem) rather than routing through the
                        * sync one, so it is a SECOND place the prefix has to
                        * reach — and a third where the entry-pair exemption
                        * has to hold, because `main`'s `_task_t`/`_run` are
                        * DERIVED there where the sync emitter spells them
                        * literally. Without this the whole of
                        * codegen_async.c's change was unpinned: reverting the
                        * file to HEAD left the suite green (measured), while
                        * an async `main` under `@abi` emitted
                        * `myns_main_task_t` against a driver still calling
                        * `velo_user_main___I___run` — `--emit-c` exit 0, C that
                        * does not compile. */
                       "task worker(n: int) -> int:\n"
                       "    \"\"\"Async: spawned and awaited.\"\"\"\n"
                       "    return n * 2\n"
                       "task main() -> int:\n"
                       "    \"\"\"d\"\"\"\n"
                       "    mut s: Set[Point] = {Point(1)}\n"
                       "    s.add(Point(2))\n"
                       "    mut w: int = 0\n"
                       "    with Domain() as d:\n"
                       "        a = spawn worker(3) inside d\n"
                       "        w = await a\n"
                       "    return helper(1) + len(s) + w\n";
    /* A DELIBERATELY SHORT prefix. `n_` is two bytes where the default is ten,
     * which is the only way to catch the class of defect the per-struct helper
     * infix used to have: those four sites recovered the bare user name by
     * skipping a hardcoded TEN bytes off the mangled name. A prefix of exactly
     * the default's width would have passed a broken build; a shorter one
     * walks off the end of the name and every helper collapses onto one
     * `velo_cgset__<op>` — the same C symbol for every struct in the program.
     * Measured, by planting the old `+ 10` back: `velo_cgset_Point_add` became
     * `velo_cgset__add`. */
    char prefixed[2048];
    (void)snprintf(prefixed, sizeof prefixed, "@abi[prefix=\"n\"]\n%s", body);

    static const struct {
        const char *src;
        bool attributed;
    } runs[] = {{NULL, true}, {NULL, false}};
    for (size_t i = 0; i < sizeof(runs) / sizeof(runs[0]); i++) {
        const char *src = runs[i].attributed ? prefixed : body;
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(src, strlen(src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        char *buf = NULL;
        size_t len = 0;
        FILE *mem = velo_open_memstream(&buf, &len);
        TEST_ASSERT_NOT_NULL(mem);
        velo_lang_eval_diag_t diag;
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag), diag.msg);
        velo_close_memstream(mem, &buf, &len);

        if (runs[i].attributed) {
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "n_helper"), buf);
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "struct n_Point"), buf);
            /* The MEMBER joint rides the same prefix — a method is
             * `<prefix><Owner>___S___<name>`, minted through the very function
             * the task name goes through. */
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "n_Point___S___bump"),
                                         buf);
            /* THE HELPER INFIX, the assertion the short prefix exists for: the
             * per-struct set helpers name the struct by SKIPPING the prefix off
             * its mangled name, and the skip used to be the constant 10. */
            TEST_ASSERT_NOT_NULL_MESSAGE(
                strstr(buf, "velo_cgset_Point___I___add"), buf);
            TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo_cgset__"), buf);
            TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo_user_helper"), buf);
            TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo_user_Point"), buf);
            /* The exemption, stated as an assertion. */
            TEST_ASSERT_NOT_NULL_MESSAGE(
                strstr(buf, "velo_user_main___I___task_t"), buf);
            TEST_ASSERT_NOT_NULL_MESSAGE(
                strstr(buf, "velo_user_main___I___run"), buf);
            TEST_ASSERT_NULL_MESSAGE(strstr(buf, "n_main___I___run"), buf);
            TEST_ASSERT_NULL_MESSAGE(strstr(buf, "n_main___I___task_t"), buf);
            /* THE ASYNC FAMILY moves with the rest — a non-entry async task's
             * derived `___I___run` / `___I___task_t` carry the prefix… */
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "n_worker___I___run"),
                                         buf);
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "n_worker___I___task_t"),
                                         buf);
            TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo_user_worker"), buf);
        } else {
            /* DEFAULT UNCHANGED: every name the attributed run moved is back
             * where it was, the helper infix included. */
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "velo_user_helper"), buf);
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "struct velo_user_Point"),
                                         buf);
            TEST_ASSERT_NOT_NULL_MESSAGE(
                strstr(buf, "velo_user_Point___S___bump"), buf);
            TEST_ASSERT_NOT_NULL_MESSAGE(
                strstr(buf, "velo_cgset_Point___I___add"), buf);
            TEST_ASSERT_NOT_NULL_MESSAGE(
                strstr(buf, "velo_user_worker___I___run"), buf);
        }
        free(buf);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* The native_has_* feature latches scope to EMITTED bodies (the spawn-graph
 * axis, queue item l), and this case pins BOTH directions at once. `ghost`
 * is async-lowering (spawn + await) and never spawned by main, so the
 * emitter skips it entirely — the only fallible construct in the program
 * is ghost's spawn, so MAIN_FALLIBLE must be 0, the fault-latch runtime
 * include must be gone, and no velo__err threads anywhere (before the
 * program_any_fn domain filter, all three leaked in — measured). `helper`
 * is the hard direction: child-shaped but SYNC, so its plain fn is emitted
 * whatever the graph says — its print() MUST still latch the string
 * machinery, or the emitted body calls velo_cgstr_lit with the prelude off
 * (uncompilable C behind a green --emit-c; a review measured exactly that
 * exit 4 when the first cut of the filter keyed on the async-lowering
 * class alone). */
void
test_codegen_latches_scope_to_emitted_bodies(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task helper(n: int) -> int:\n"
                      "    \"\"\"Sync: emitted whatever the graph says.\"\"\"\n"
                      "    print(\"hello\")\n"
                      "    return n\n"
                      "task ghost(n: int) -> int:\n"
                      "    \"\"\"Unreachable async: spawns helper, so it "
                      "lowers as a state machine.\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as d:\n"
                      "        a = spawn helper(n) inside d\n"
                      "        r = await a\n"
                      "    return r\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    return 7\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag));
    velo_close_memstream(mem, &buf, &len);

    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "#define VELO_CG_MAIN_FALLIBLE 0"),
                                 buf);
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo/lang/cgrt.h"), buf);
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo__err"), buf);
    /* The reachability skip itself (pre-existing): the skipped body emits
     * nothing at all. */
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo_user_ghost"), buf);
    /* The POSITIVE direction: helper's emitted body references the string
     * machinery, so the latch it needs must survive the domain filter. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "velo_cgstr_lit"), buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* `@align[N]` in the emitted C, all four parts of it.
 *
 * The one that matters most is the BOUNDARY COPY. A struct crossing a task
 * boundary is deep-copied into the destination arena, and a copy that used the
 * plain bump would hand a spawned child an under-aligned instance — the
 * alignment would hold for values built locally and silently not for values
 * that crossed, which is the hardest shape of this bug to ever notice. */
/* A spawn site's `priority <expr>` overrides the callee's `@priority`, and the
 * effect is an ORDER — which this harness can see, because it diffs the two
 * backends' STDOUT as well as their result. */
void
test_codegen_spawn_priority_override(void)
{
    /* The case IMPORTS (`from velo.core import TaskPriority`), so it goes
     * through the real loader — the direct parse harness resolves no module. */
    assert_codegen_loaded("native_spawn_priority_override");
    /* …and the other direction, through a variable rather than a member: a
     * HIGH-declared task demoted to LOW at one site. */
    assert_codegen_loaded("native_spawn_priority_downward");
}

/* A Dict[str, Struct] crossing a task boundary copies through
 * `velo_cgdict_copy_entry`, which carries the source's CACHED key hash into the
 * copy (gitea #556) -- the emitted per-struct container copy must not fall
 * back to `velo_cgdict_set` over a fresh `velo_cgstr_dup`, which re-hashes
 * every key. Since gitea #832 the per-struct copy is the copy generator's
 * shape: the flat `velo_cgdict_si_dup` (which copies every entry through
 * velo_cgdict_copy_entry, cgobj.h), then each value through the struct's
 * __rec. The runtime half (the copy's hash column IS the source's) is
 * pinned in test_lang_keyed_counts_native.c; this pins that the emitter
 * reaches it. */
void
test_codegen_str_dict_of_structs_crossing_carries_hashes(void)
{
    const char *src =
        "\"\"\"m\"\"\"\n"
        "struct Point:\n"
        "    \"\"\"p\"\"\"\n"
        "    x: int\n"
        "    y: int\n"
        "\n"
        "task total(d: Dict[str, Point]) -> int:\n"
        "    \"\"\"Sum x over the crossed dict.\"\"\"\n"
        "    mut t: int = 0\n"
        "    for k in d:\n"
        "        t += d[k].x\n"
        "    return t\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Entry.\"\"\"\n"
        "    m: Dict[str, Point] = {\"a\": Point(1, 2), \"b\": Point(3, 4)}\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn total(m) inside d\n"
        "        r = await h\n"
        "    return r\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag));
    velo_close_memstream(mem, &buf, &len);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "velo_cgseen_put(velo__a, velo__seen, velo__s, "
                    "velo_cgdict_si_dup(velo__a, velo__s))"),
        buf);
    TEST_ASSERT_NULL_MESSAGE(
        strstr(buf, "velo_cgdict_set(velo__arena, velo__r, velo_cgstr_dup("),
        buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

void
test_codegen_align_struct(void)
{
    const char *src =
        "\"\"\"m\"\"\"\n"
        "@align[64]\n"
        "struct Row:\n"
        "    \"\"\"cache-line aligned\"\"\"\n"
        "    a: int\n"
        "    b: int\n"
        "\n"
        "struct Plain:\n"
        "    \"\"\"no @align: the plain bump\"\"\"\n"
        "    w: int\n"
        "\n"
        "task widen(r: Row) -> Row:\n"
        "    \"\"\"forces the boundary deep-copy to be emitted\"\"\"\n"
        "    return Row(r.a * 2, r.b * 2)\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Entry.\"\"\"\n"
        "    p: Plain = Plain(1)\n"
        "    mut total: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn widen(Row(3, 4)) inside d\n"
        "        q: Row = await h\n"
        "        total = q.a + q.b\n"
        "    return total + p.w\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag));
    velo_close_memstream(mem, &buf, &len);

    /* 1. The record carries `_Alignas` on its FIRST member — C11 has no way to
     *    write one on a struct type, and member zero is at offset 0 either way,
     *    so the request cannot move a field. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "struct velo_user_Row {\n    _Alignas(64) int64_t a;"),
        buf);
    /* 2. The receipt: the C compiler grants the alignment, not us. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "_Static_assert(_Alignof(struct velo_user_Row) == 64"),
        buf);
    /* …and it names the NUMBER, which is what a reader who hits it compares
     * against their target. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "\"@align[64] on Row was not granted by this target\""),
        buf);
    /* 3. EVERY site that mints an instance uses the aligned bump — the
     *    constructor AND the boundary deep-copy. The spelling is the CHECKED
     *    wrapper (gitea #45 item 6), not the raw arena call: same aligned
     *    bump underneath, plus the OOM latch that keeps a failed growth from
     *    being a write through NULL. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "velo_new_Row(velo_arena_t *velo__arena"), buf);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "velo_cguser_Row___I___copy"),
                                 buf);
    const char *scan = buf;
    int aligned_row_allocs = 0;
    while ((scan = strstr(scan, "velo_cgalloc_aligned(velo__arena, sizeof "
                                "*velo__o, 64)")) != NULL) {
        aligned_row_allocs++;
        scan += 1;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(2, aligned_row_allocs, buf);
    /* 4. A struct with no `@align` is untouched: the plain bump, no _Alignas,
     *    no receipt. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "struct velo_user_Plain {\n    int64_t w;"), buf);
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "_Alignof(struct velo_user_Plain)"),
                             buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* SPAWNING AN IMPORT ALIAS emits the child's machinery (`from m import
 * square as sq` + `spawn sq(6)`). At HEAD before the decl-based spawn
 * classification this emitted UNCOMPILABLE C: the textual spawn matcher
 * compared the task's real name ("square") against the callee text ("sq"),
 * so task_is_child_shape / task_reachable said "never spawned" and skipped
 * the task struct + run_fn — while the EMITTER's spawn_target_decl (which
 * honours the alias through velo_ast_reachable_as) emitted the spawn that
 * named them. The gate/emitter-disagreement class, shipped and unpinned
 * until this slice's review constructed it; resolution on both sides is the
 * fix, and the strstr presence assertion is the pin (teeth: the textual
 * plant that fails the collision case fails this one too). */
void
test_codegen_spawn_import_alias(void)
{
    static const char *const lib_src =
        "\"\"\"Alias-spawn fixture.\"\"\"\n"
        "task square(x: int) -> int:\n"
        "    \"\"\"x squared — SYNC on purpose: a sync spawned task gets its "
        "run_fn ONLY through spawn classification (backlog #53), so this pin "
        "cannot be masked by the async-eff call arm the way an async fixture "
        "would be.\"\"\"\n"
        "    return x * x\n";
    static const char *const main_src =
        "\"\"\"Spawn an imported task through its ALIAS.\"\"\"\n"
        "from velo_aliasmod_lib import square as sq\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"36.\"\"\"\n"
        "    mut r: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn sq(6) inside d\n"
        "        r = await h\n"
        "    return r\n";

    FILE *lib = fopen("velo_aliasmod_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_aliasmod", &loaded, &diag);
    (void)remove("velo_aliasmod_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);

    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t cdiag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, mem, &cdiag));
    velo_close_memstream(mem, &buf, &len);
    /* The SIGNATURE spelling, not the bare symbol: the defect emitted the
     * spawn site's REFERENCE to the run_fn (a bare function-pointer name)
     * while skipping its declaration and definition, so a bare-name search
     * finds the broken output too (measured: the first form of this
     * assertion passed under the textual plant). Only the declaration and
     * definition carry the parameter list; the emitter wraps the return
     * type onto its own line, so the name+params is the stable fragment. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "velo_user_velo_aliasmod_lib___M___square___I___run("
                    "velo_task_header_t *"),
        "the spawned alias's child run_fn was not emitted: the spawn "
        "classification did not RESOLVE the alias (task_is_child_shape / "
        "task_reachable missed it) while the spawn site still names it — "
        "uncompilable C, the exact HEAD defect this pin holds shut");
    /* The #53b substitution's callee must carry the MODULE MANGLE: the
     * spawned-but-sync run_fn CALLS the plain fn, and a hand-spelled
     * `velo_user_square` for this imported decl is an implicit declaration —
     * uncompilable C the review constructed against the first version of
     * the substitution (this fixture is cross-module and spawned-but-sync,
     * the precise shape). Matched by the CALL's argument spelling
     * (`(velo__err, ...` — the declaration spells `(velo_error_code_t`),
     * never across the formatter's 80-column wrap, which splits the
     * `velo__result =` prefix onto its own line for a name this long (the
     * recorded #46 assertion lesson, re-measured here). */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "velo_user_velo_aliasmod_lib___M___square(velo__err"),
        "the spawned-but-sync run_fn's call to its plain fn lost the "
        "module mangle (#53b + #26): an imported task's callee must be "
        "velo_user_<module>___M___<name>");
    free(buf);
    velo_lang_loaded_free(&loaded);
}

/* A `@sizeof` receipt for a struct declared in ANOTHER module. This is the one
 * path with its own ownership story — the pin is recorded on the LOADER's
 * merged program node, which is freed SHALLOWLY (velo_lang_loaded_free), so the
 * pool is reaped by the hand-free in velo_ast_free_expansions rather than by
 * velo_ast_free's walk. The single-file harness structurally cannot reach it.
 * The assert must also name the struct by its MANGLED cross-module symbol,
 * since that is what the emitted C declares. */
void
test_codegen_sizeof_cross_module(void)
{
    static const char *const lib_src =
        "\"\"\"Cross-module @sizeof fixture.\"\"\"\n"
        "struct Point:\n"
        "    \"\"\"Two ints: 16.\"\"\"\n"
        "    x: int\n"
        "    y: int\n"
        "\n"
        "task origin() -> Point:\n"
        "    \"\"\"A point at 0,0.\"\"\"\n"
        "    return Point(0, 0)\n";
    static const char *const main_src =
        "\"\"\"@sizeof over an imported struct.\"\"\"\n"
        "from velo_szmod_lib import Point, origin\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"The imported record's size.\"\"\"\n"
        "    p: Point = origin()\n"
        "    return @sizeof(Point) + p.x\n";

    FILE *lib = fopen("velo_szmod_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_szmod", &loaded, &diag);
    (void)remove("velo_szmod_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);

    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t cdiag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, mem, &cdiag));
    velo_close_memstream(mem, &buf, &len);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "_Static_assert(sizeof(struct "
                    "velo_user_velo_szmod_lib___M___Point) == 16"),
        buf);
    free(buf);
    velo_lang_loaded_free(&loaded);
}

/* `{}` under a Set[T] annotation builds an EMPTY SET in both backends (the
 * case text explains the checker's node rewrite). */
void
test_codegen_empty_set_literal(void)
{
    assert_codegen("empty_set_literal");
}

/* Set[str] lowers natively — the full op surface (case set_str_ops) and
 * byte-identical rendering across a call boundary (case set_str_render). */
void
test_codegen_set_str_ops(void)
{
    assert_codegen("set_str_ops");
}

void
test_codegen_set_str_render(void)
{
    assert_codegen("set_str_render");
}

/* A Set of an integer-valued element beyond int — bool, char, enum — lowers to
 * the int64-slot set (deduped by value: bool 0/1, char code point, enum its
 * integer value), and RENDERS per the element's own type: a bool as true/false,
 * a char quoted, an enum as that integer value (matching the VM). Each compiled
 * + run vs the VM. */
void
test_codegen_set_scalar_element_kinds(void)
{
    assert_codegen("set_bool_ops");
    assert_codegen("set_char_ops");
    assert_codegen("set_enum_ops");
}

/* `set(xs)` of a list lowers natively for int/str/bool/char/enum/struct
 * elements (gitea #446); the output is pinned ABSOLUTE (insertion order, first
 * occurrence wins) so a shared wrong order cannot pass as agreement. */
void
test_codegen_set_from_list_native(void)
{
    assert_codegen_out("set_from_list_native", "{3, 1, 2}\n"
                                               "3\n"
                                               "{3, 1, 2, 9}\n"
                                               "[3, 1, 3, 2, 1, 7]\n"
                                               "4\n"
                                               "{5, 4}\n"
                                               "set()\n"
                                               "0\n"
                                               "{\"b\", \"a\", \"c\"}\n"
                                               "{True, False}\n"
                                               "{\"x\", \"y\"}\n"
                                               "{Color.GREEN, Color.RED}\n"
                                               "{(1,2), (3,4)}\n"
                                               "2\n"
                                               "True\n"
                                               "{\"p\", \"q\", \"r\"}\n"
                                               "[\"p\", \"q\", \"p\"]\n"
                                               "9\n");
}

/* A faulting argument of `set(xs)` faults at the call on both backends. */
void
test_codegen_set_from_list_fault_arg(void)
{
    assert_fault_position_after("set_from_list_fault_arg",
                                "s: Set[int] = set(d[\"zz\"])", "1\n");
    assert_fault_position("set_from_list_fault_arg_struct",
                          "s: Set[P] = set(d[\"zz\"])");
    assert_fault_position("set_from_list_fault_arg_str",
                          "s: Set[str] = set(d[\"zz\"])");
}

/* One generic at BOTH set instantiations mangles two distinct structs
 * (Set___G___s / Set___G___i) — the sharpest mangle_token case. */
void
test_codegen_set_generic_both_instantiations(void)
{
    assert_codegen("set_generic_both_instantiations");
}

/* A Set[bool] now LOWERS (an integer-valued element rides the int64-slot set).
 * What still BOXES, pinned so a loosening stays deliberate: a Set[float] and a
 * Set of a by-pointer user type — both rejected by the CHECKER (a bit compare
 * mishandles +-0/NaN; a slot compare is identity, not value), so nothing
 * type-checks then codegen-declines. */
void
test_codegen_set_bool_now_lowers(void)
{
    /* A Set of any INTEGER-VALUED element (bool, enum, char, alongside int) now
     * lowers to the int64-slot velo_cgset, deduplicated by the raw int64
     * compare — which IS value equality for these (a bool 0/1, an enum its
     * ordinal, a char its code point). Set[float] and Set of a by-pointer user
     * type are rejected by the CHECKER (a bit compare mishandles +-0/NaN; a
     * slot compare is identity, not value), so nothing type-checks then
     * codegen-declines. */
    const char *src = "\"\"\"m\"\"\"\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut s: Set[bool] = {True}\n"
                      "    s.add(False)\n"
                      "    return len(s)\n";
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
        VELO_SUCCESS, crc, "a Set[bool] now lowers to the int64-slot set");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}
/* Str-keyed/valued/elemented comprehensions lower natively: a str-element set
 * dedups by VALUE (velo_cgset_str_add), a str-key dict inserts into a
 * velo_cgdict (CT_DICT_SI, value-compared keys), a str-value dict stores the
 * pointer in the value slot. comp_target_ctype picks the specialised container
 * by the element/ key type; the value-dedup / value-key cases have real teeth
 * (a pointer-slot lowering would keep distinct-but-equal strings). Each
 * run+diffs vs the VM. */
void
test_codegen_str_comprehensions(void)
{
    assert_codegen("comp_set_str");
    assert_codegen("comp_set_str_filter");
    assert_codegen("comp_set_str_over_list");
    assert_codegen("comp_dict_str_key");
    assert_codegen("comp_dict_str_val");
    assert_codegen("comp_dict_str_both");
}
/* A comprehension's ITERABLE may be any native for-loop iterable — a Set, a
 * Dict (its keys), or a str (its chars) — not just a range or List: the comp
 * emitter reuses lower_native_loop_open (the for-loop's iteration) and
 * binding_ctype types the leaked loop var over each. Covers a list comp over a
 * set / string / dict-keys, a set comp over a set, a str-key dict comp over a
 * string, and (with #5) a str-element comp over a set. Each run+diffs vs the
 * VM. */
void
test_codegen_comprehension_iterables(void)
{
    assert_codegen("comp_list_over_set");
    assert_codegen("comp_list_over_str");
    assert_codegen("comp_list_over_dict_keys");
    assert_codegen("comp_set_over_set");
    assert_codegen("comp_dict_over_str");
    assert_codegen("comp_str_elem_over_set");
}

/* gitea #217: an inline comprehension used DIRECTLY as a `for`'s iterable
 * (`for x in [f(y) for y in ys]:`), and an unannotated `return [comp]`, both
 * used to decline natively with the generic "this statement does not lower
 * natively" fallback — a comprehension has no single-expression native
 * form, so lower_native_expr had no arm for it, and neither the `for`
 * iterable's nor the RETURN's own gate arm considered a comprehension a
 * legal shape in those positions. Fixed by hoisting the comprehension into
 * a hidden statement-scoped temp (hoist_comprehension_stmt, codegen.c)
 * immediately before the enclosing statement, exactly like a bound
 * `zs = [...]; for x in zs:` already lowered — the SAME
 * lower_native_comprehension the LET/ASSIGN arms use, just aimed at a
 * compiler-minted name instead of a source one. Each assert_codegen_value
 * pins an ABSOLUTE result (CLAUDE.md: a parity-only pin cannot tell a fix
 * from a shared-wrong-answer), across every context named in the issue:
 * a plain sync `for`, one with the comprehension's own filter, nested in an
 * `if` and in a `while` (a fresh temp per entry/iteration, block-scoped —
 * not a function-hoisted local), inside a `with Domain():` body (a THIRD,
 * separate admission gate), after a park point in an async task (the
 * park-free `for` still reaches the ordinary sync lowerer), a comprehension
 * that builds a DICT (iterated by key), a MULTI-TARGET `for k, v in {...}:`
 * over one (review nit: the total-multi-target guard and
 * lower_for_dict_value_bind are otherwise untouched by the hoist, which only
 * ever builds the iterable itself — added so that claim has a pin, not just
 * a hand-verified aside), a SET, and three return-position
 * shapes: a bare unannotated return, one after a park point in the
 * in_native_main_task branch, and one written directly inside a
 * `with Domain():` body — a THIRD, independent RETURN emitter
 * (emit_async_branch's own Domain-escape arm) that bypasses
 * lower_native_stmt entirely and so needed its own explicit hoist call. */
void
test_codegen_inline_comprehension_positions(void)
{
    assert_codegen_value("native_for_inline_comprehension_iterable", 12);
    assert_codegen_value("native_for_inline_comprehension_iterable_filtered",
                         18);
    assert_codegen_value("native_for_inline_comprehension_iterable_if", 6);
    assert_codegen_value("native_for_inline_comprehension_iterable_while", 24);
    assert_codegen_value("native_for_inline_comprehension_iterable_domain", 18);
    assert_codegen_value("native_for_inline_comprehension_iterable_async", 24);
    assert_codegen_value("native_for_inline_comprehension_iterable_dict", 6);
    assert_codegen_value(
        "native_for_inline_comprehension_iterable_dict_multitarget", 74);
    assert_codegen_value("native_for_inline_comprehension_iterable_set", 1);
    assert_codegen_value("native_return_inline_comprehension_unannotated", 12);
    assert_codegen_value("native_return_inline_comprehension_annotated_async",
                         18);
    assert_codegen_value("native_return_inline_comprehension_leaving_domain",
                         12);
}

/* An `@extern` header written `header="<math.h>"` is ANGLE-included, so the
 * system header wins over a same-named file beside the generated C — a quoted
 * include could never say that (measured: a poison ./math.h with `#error` in
 * the compile dir breaks the quoted spelling and not the angled one). Any
 * other spelling keeps the verbatim quoted include it always had. */
void
test_codegen_extern_angle_include(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@extern[header=\"<math.h>\", name=\"fabs\", lib=\"m\"]\n"
                      "task fabs(x: float) -> float\n"
                      "@extern[header=\"fix.h\", name=\"c_id\", lib=\"x\"]\n"
                      "task c_id(x: int) -> int\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    f: float = fabs(-6.5)\n"
                      "    return c_id(int(f))\n";
    char *text = emit_program_text(src);

    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "#include <math.h>"),
                                 "an angle-bracketed header must be "
                                 "angle-included");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "\"<math.h>\""),
                             "the quoted spelling must not survive");
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "#include \"fix.h\""),
                                 "a plain header keeps its quoted include");
    free(text);
}

/* A `select` case future may now be any SCALAR / enum / str (the capture is
 * typed by the future element, read with a size-generic velo_future_get — see
 * test_codegen_select_scalar_str_case). A List/Set/Dict/struct future still
 * DECLINES: its capture would need the container/struct C type + the by-ref
 * plumbing an await result has. Pins that boundary — a `case n = await
 * <List[int] future>` is a valid program (the VM runs it) but must box, never
 * mis-lower (the capture as an int64 would emit uncompilable C / skip the
 * deep-copy). */
void
test_codegen_select_capture_needs_int_future(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task wl() -> List[int]:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    xs: List[int] = [1, 2]\n"
                      "    return xs\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut r: int = 0\n"
                      "    with Domain() as dom:\n"
                      "        f = spawn wl() inside dom\n"
                      "        select:\n"
                      "            case n = await f:\n"
                      "                r = len(n)\n"
                      "    return r\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    /* A valid program: the checker types it and the VM runs it (prints 2). */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, crc,
                                  "a select capture from a by-reference "
                                  "(List/struct) future must decline");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}
/* A `select` case whose future result is a non-int SCALAR (float/bool), an
 * enum, or a str now lowers: the capture is typed by the future's element
 * (native_ local_type's select_capture_ctype) and read with the size-generic
 * velo_future_ get; a str is deep-copied by the child's fulfill
 * (velo_cgstr_dup) into the owner arena exactly as an await result is. Covers
 * float/bool/enum/str single cases and a two-case select whose futures have
 * DIFFERENT result types (each capture typed independently). Each run+diffs the
 * generated C against the VM. */
void
test_codegen_select_scalar_str_case(void)
{
    assert_codegen("select_float_case");
    assert_codegen("select_bool_case");
    assert_codegen("select_enum_case");
    assert_codegen("select_str_case");
    /* A non-int select capture nested in a LOOP body inside the Domain: the
     * capture-typing walk (visit_block_bindings, every block kind) must reach
     * it, or the float would fall to the CT_INT fallback and read the double
     * bits as an int (native 0 vs VM 50). */
    assert_codegen("select_float_case_in_loop");

    /* A select over two futures of DIFFERENT result types (int + str) — each
     * capture typed independently — LOWERS. Checked compile-only (not
     * run+diffed like the cases above): which case fires is a runtime RACE the
     * two backends can resolve differently, so a value parity would be flaky;
     * the typing (the thing this slice changes) is what matters and is
     * deterministic here. */
    const char *multi = "\"\"\"m\"\"\"\nimport time\n"
                        "task ci(n: int) -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    time.sleep(2)\n"
                        "    return n\n"
                        "task cs(n: int) -> str:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    time.sleep(1)\n"
                        "    return \"ab\" + \"c\"\n"
                        "task main() -> int:\n"
                        "    \"\"\"d\"\"\"\n"
                        "    mut total: int = 0\n"
                        "    with Domain() as d:\n"
                        "        hi = spawn ci(100) inside d\n"
                        "        hs = spawn cs(1) inside d\n"
                        "        select:\n"
                        "            case a = await hi:\n"
                        "                total = a\n"
                        "            case s = await hs:\n"
                        "                total = len(s) * 11\n"
                        "    return total\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(multi, strlen(multi), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
    fclose(sink);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, crc,
        "a select over int + str futures (independent "
        "capture types) must lower");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* A List[str] `==`/`!=` (velo_cglist_str_eq, element-wise by string VALUE,
 * order-dependent) and `x in List[str]` (velo_cgset_str_contains, a value scan)
 * lower NATIVELY. Both were VM-only until the C backend compared string
 * elements by value — a raw int64-slot compare (velo_cglist_i64_eq /
 * velo_cgset_contains) would compare the str POINTERS, so two lists of
 * equal-but-distinct strings would wrongly differ. The parity cases build the
 * compared strings by CONCAT so they are DISTINCT allocations, giving the
 * value-vs-pointer distinction real teeth (a raw-slot lowering diverges from
 * the VM and fails these). This is what a float / struct / nested-container
 * element still declines to (int / bool / enum / float / str list
 * elements lower — float by VALUE via velo_cglist_f64_eq and
 * velo_cgset_f64_contains since the tier-2 slice). */
void
test_codegen_list_str_eq_membership(void)
{
    assert_codegen("list_str_eq");
    assert_codegen("list_str_in");

    /* The anti-re-admission guard (was test_codegen_declines_str_list_
     * membership): a List whose element is NEITHER int/bool NOR str — a
     * List[float] here — is a VALID program (checker types it, VM runs it by
     * value) and now lowers BOTH `==` and `in` BY VALUE: the == half rode the
     * float-container-== helpers, and the `in` half rides
     * velo_cgset_f64_contains (the tier-2 slice — a raw int-slot scan would
     * silently diverge from the VM on -0.0, which native_tier2_comparisons
     * pins at parity). The old decline this fence pinned is closed; both rows
     * assert the LOWERING now so a regression to the raw scan cannot slip
     * back in as a decline. */
    const char *box = "\"\"\"m\"\"\"\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    a: List[float] = [1.5, 2.5]\n"
                      "    b: List[float] = [1.5, 2.5]\n"
                      "    return int(a == b) + int(2.5 in a)\n";
    const char *win = "\"\"\"m\"\"\"\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    a: List[int] = [1, 2]\n"
                      "    b: List[int] = [1, 2]\n"
                      "    return int(a == b) + int(2 in a)\n";
    struct {
        const char *src;
        const char *msg;
    } rows[] = {{box, "a List[float] ==/in lowers BY VALUE now"},
                {win, "a List[int] ==/in must lower"}};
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
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, crc, rows[i].msg);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* Container `==` and list `in` decided by STATIC kinds, never a value tag
 * (gitea #72 S3b, docs/vm-debox-design.md §R1 row 2): the VM walks the
 * operands' equality descriptor (nested lists, dict values, heterogeneous
 * tuple positions incl. a NaN float and a bool, a generic clone's resolved
 * `[T]` levels) and compares a list element against the KEY's static kind
 * (an int key widening against a float list, a bool key, an exact int past
 * 2**53, a str by bytes). Each row adds a distinct bit, so a wrong kind at
 * any one site changes the answer on the VM side of the parity run. */
void
test_codegen_eq_in_by_static_kind(void)
{
    assert_codegen("eq_by_static_kind");
    assert_codegen("in_by_static_key_kind");
}

/* A dict/set key leaves the keyed body tagged by the container's STATIC key
 * kind (gitea #647): bool keys iterated into typed lists, a bool local, `==`
 * and `in`, plus enum and char keys. The VM's Debug store check aborted on
 * the INT-tagged bool key before the fix; the absolute value pins both
 * backends. */
void
test_codegen_keyed_bool_keys_static_kind(void)
{
    assert_codegen_value("keyed_bool_keys_static_kind", 251);
}

/* A compiled program's `main` is the runnable entry, so the C backend requires
 * it to return a scalar (int/float/bool) or None — a non-scalar return has no
 * compiled meaning (the runtime discards it). The interpreters still accept it
 * (a REPL/eval `main` may yield any value), so codegen DECLINES cleanly rather
 * than silently boxing the entry. */
void
test_codegen_rejects_nonscalar_main(void)
{
    /* The codegen entry point (velo_lang_codegen_c re-checks) rejects a
     * non-escapable `main` — here a struct-returning main. Both backends agree
     * at compile time: the CHECKER (main_return_cannot_escape) owns this rule
     * now, so the codegen path surfaces the same LANG_TYPE error the typecheck
     * path does (test_tc_main_return_type), not a separate codegen decline. */
    const char *src = "\"\"\"m\"\"\"\n"
                      "struct Node:\n"
                      "    val: int\n"
                      "task main() -> Node:\n"
                      "    \"\"\"a struct-returning main cannot escape the "
                      "top-level task\"\"\"\n"
                      "    return None\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, &diag);
    fclose(sink);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, crc);
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "escape"));

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* A program with no `main` task has no runnable entry for the C backend: it
 * declines rather than emitting an entry-less unit. */
void
test_codegen_rejects_no_main(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task helper(x: int) -> int:\n"
                      "    \"\"\"no main to compile\"\"\"\n"
                      "    return x + 1\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t crc = velo_lang_codegen_c(prog, sink, &diag);
    fclose(sink);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_UNSUPPORTED, crc);
    TEST_ASSERT_NOT_NULL(strstr(diag.msg, "main"));

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The entry `main` may return an ENUM: its integer value escapes to the host
 * (a scalar-like value borrowing no pool), so the whole program lowers natively
 * and the driver's 'I' kind prints that integer — matching the VM. (Previously
 * an enum main boxed the whole program because the gate tested ct_is_scalar,
 * which excludes CT_ENUM, even though the VM accepts it.) */
void
test_codegen_enum_main(void)
{
    assert_codegen("enum_main");
}

void
test_codegen_arithmetic(void)
{
    assert_codegen("arithmetic");
}

/* THE NUMERIC EDGE ROWS (gitea #548 S1; tests/lang_cases/codegen/
 * 22_numeric_edges.velo): every one ABSOLUTE, because each rule is one
 * int_ops.h helper both backends read and parity is blind to a shared wrong
 * answer. #580: range() counts on a wide span (the signed formula wrapped
 * natively, 0 iterations where the VM ran 3). #584: abs(INT64_MIN) wraps to
 * INT64_MIN (DEC-548-1). #585: the INT64_MAX-step slice walk (the answer was
 * right; the UB is pinned by codegen_parity_ubsan over the same cases). */
void
test_codegen_numeric_range_edges(void)
{
    assert_codegen_value("numeric_range_wide_span", 3);
    assert_codegen_value("numeric_range_step_min", 1);
    assert_codegen_value("numeric_range_near_max", 22);
    assert_codegen_value("numeric_range_fast_wide_span", 4);
    assert_codegen_value("numeric_range_comp_wide_span", 4);
    assert_codegen_value("numeric_range_value_wide_span", 4);
    /* gitea #587: the resumable / coop walker and the generator step
     * walker step the persisted loop var; their back-edge now leaves before
     * an advance that would wrap. */
    assert_codegen_value("numeric_range_wide_span_coop_for", 2);
    assert_codegen_value("numeric_range_wide_span_park_for", 2);
    assert_codegen_value("numeric_range_wide_span_generator", 2);
    /* A range VALUE with a runtime step is a native decline (a positive
     * literal step is what native_range_ok admits); the VM's count is the
     * row, and the decline is pinned so a widening has to come back here. */
    assert_codegen_declines("vm_only_range_len_step_min", 1);
}

void
test_codegen_numeric_abs_and_slice_edges(void)
{
    assert_codegen_value("numeric_abs_int_min", INT64_MIN);
    assert_codegen_value("numeric_slice_step_max", 2111);
}

/* gitea #625 (tests/lang_cases/codegen/23_depth_and_scope.velo): a call
 * nested in a call's argument takes one level of each checker scratch pool,
 * which was a fixed 64 -- `f(f(...f(1)...))` 65 deep was a false "out of
 * memory" on both backends. The pools now grow; the parser's nesting limit
 * is what bounds the depth. The generic row takes a binding table a level. */
void
test_codegen_nested_call_depth(void)
{
    assert_codegen_value("depth_nested_call_64", 65);
    assert_codegen_value("depth_nested_call_65", 66);
    assert_codegen_value("depth_nested_call_200", 201);
    assert_codegen_value("depth_nested_generic_call_200", 2);
    /* Frames deeper than the VM's initial operand stack, entered by a call,
     * a method, a function value and a generator resume: each reserves its
     * walked depth at entry (vm_frame_need). */
    assert_codegen_value("depth_frame_reserved", 407);
}

/* gitea #827 (23_depth_and_scope.velo): a chain past CG_CHAIN_FLAT_MIN lowers
 * flat, a temp a spine node. Each row puts one in another context: a
 * comparison operand, a wrapping constant prefix, a C type change midway,
 * operands with effects (order), a short-circuit, a checked spine, a parking
 * task, a lambda, a generator and an `in` (its container first). */
void
test_codegen_flat_chains(void)
{
    assert_codegen_value("depth_flat_int_chain", 299);
    assert_codegen_value("depth_flat_chain_compared", 1);
    assert_codegen_value("depth_flat_wrap_prefix", INT64_MIN + 70);
    assert_codegen("depth_flat_int_then_float");
    assert_codegen_value("depth_flat_str_order", 131);
    assert_codegen_value("depth_flat_and_short_circuits", 0);
    assert_codegen_value("depth_flat_floordiv_spine", 35);
    assert_codegen_value("depth_flat_in_parking_task", 142);
    assert_codegen_value("depth_flat_in_lambda", 140);
    assert_codegen_value("depth_flat_in_generator", 210);
    assert_codegen_value("depth_flat_in_order", 2);
}

/* gitea #769 (tests/lang_cases/codegen/29_retype_restore.velo): an inferred
 * local retyped away and BACK to its first kind on one path. The VM minted a
 * second row of the restored kind and every later read resolved to it, so a
 * path that skipped the restore read a row nobody wrote there: Debug aborted
 * in the kinds lane, Release returned a zero-based wrong answer (the #769
 * repro: 6, not 14). ABSOLUTE rows, one per exit edge out of the arm. */
void
test_codegen_retype_restore(void)
{
    assert_codegen_value("retype_restore_continue_for", 14);
    assert_codegen_value("retype_restore_if_join", 1205);
    assert_codegen_value("retype_restore_plain_if", 4);
    assert_codegen_value("retype_restore_loop_head", 2512);
    assert_codegen_value("retype_restore_break", 403);
    assert_codegen_value("retype_restore_while_continue", 1106);
    assert_codegen_value("retype_restore_labelled", 2121000);
}

/* gitea #775 (same file): a LAZY generator's step frame kept one C variable
 * and one state-struct member per local name, so a name retyped across a
 * yield put a str into an int64_t slot and the C did not compile; #775
 * declined it, and since gitea #782 the step struct keeps one member per
 * (name, identity) and the rows lower natively with the VM's values (100 +
 * 3 + 2; the delegated 100 + 3 + 7; two `for i` loops over an int range and
 * a List[str]). The eager collection (`*args`-bound) allocates per (name,
 * kind) in the sync emitter. */
void
test_codegen_retype_gen(void)
{
    assert_codegen_value("retype_gen_lazy", 105);
    assert_codegen_value("retype_gen_delegated", 110);
    assert_codegen_value("retype_gen_loopvar", 3 + 3);
    assert_codegen_value("retype_gen_eager", 10 + 10 + 2 + 20 + 20 + 2);
}

/* gitea #774 (tests/lang_cases/codegen/30_retype_sum.velo): a sum-typed local
 * rebound at another type. An inferred local takes the value's own type, an
 * annotated one keeps its declaration; the checker stamps that binding type
 * on the target and both backends bind by it. Before: the VM widened the
 * value into the sum's row and a read of its own kind saw a stale row (4 for
 * 5, 1 for 2, 200 for 230), native kept a Circle in the sum's velo_cgproto
 * (`->r` on it: C that did not compile); a `!` ok half bound at its own
 * type beside an annotated sum's variable. ABSOLUTE rows. A generator's step
 * struct and an async body's frame kept one variable per name, so their rows
 * declined natively until gitea #782 gave each frame a member per (name,
 * identity): they lower now (an int-then-float generator local was a silent
 * 3030 for 3035 natively before #775 declined it); the None row declines on
 * its None-typed print, and its VM run is the pin for the None read (the
 * kinds lane aborted reading the struct / sum row at None). */
void
test_codegen_retype_sum(void)
{
    assert_codegen_value("retype_sum_scalar", 5);
    assert_codegen_value("retype_sum_struct_restore", 2);
    assert_codegen_value("retype_sum_struct_fresh", 302);
    assert_codegen_value("retype_sum_annotated_widens", 110203);
    assert_codegen_value("retype_sum_if_arms", 102103);
    assert_codegen_value("retype_sum_if_scalar", 56);
    assert_codegen_value("retype_sum_loop", 23012);
    assert_codegen_value("retype_sum_while_exits", 20);
    assert_codegen_value("retype_sum_match_arm", 96);
    assert_codegen_value("retype_sum_lambda_capture", 69);
    assert_codegen_value("retype_sum_let_rebind", 99023);
    assert_codegen_value("retype_sum_str_float", 125);
    assert_codegen_value("retype_sum_defer", 6);
    assert_codegen_value("retype_sum_tryprop_annotated", 101004);
    assert_codegen_value("retype_sum_tryprop_inferred", 98006);
    assert_codegen_value("retype_sum_for_var", 102);
    assert_codegen_value("retype_gen_int_float", 3035);
    assert_codegen_declines("retype_sum_none_slot", 4);
    assert_codegen_value("retype_sum_generator", 1005099007);
    assert_codegen_value("retype_sum_async_domain", 507);
}

/* gitea #782 (tests/lang_cases/codegen/33_retype_frame.velo): a local retyped
 * in a FRAME -- a lazy generator's step struct, an async task's struct --
 * lowers natively, the frame keeping one member per (name, identity) and
 * every write and read resolving by its own identity. Across a yield in both
 * arms of an if and in a while loop; across a plain async child's parks, a
 * Domain body's awaits, a resumable loop's await, a select arm, and into two
 * lambdas capturing the str and then the int the one name holds; two arms
 * of a generator's error-union match capturing one name at two types (the
 * retired eu_match_capture_ctypes_consistent belt's shape);
 * a lambda parameter shadowing a retyped generator local at a third type (a
 * lambda body is its own function, no frame read); and the two inline
 * decline rows that graduated (test_lang_codegen_domain_arrays.c): a name
 * bound at two types in the arms of an eff-async body's if, and a
 * generator's error-union match capturing one name at an int and a str.
 * ABSOLUTE
 * rows. THE PARK BINDS (gitea #800, declined until then): an await /
 * sync-call-to-async / recv / socket BIND, a `+= await`, a select capture
 * and a resumable loop's variable whose target is at an identity other than
 * the name's base -- every park emitter spells its target by its own
 * binding (park_dest / async_loop_var over cg_frame_bind_spelling); each
 * row planted out alone (its arm back to the bare name) is a SILENT wrong
 * value or a C compile error. Plus by-reference park results into retyped
 * members: a Rec and a Tag awaited in turn through the name's one region
 * slot, and a by-ref select capture and recv bind; and two `!` roots over
 * sync calls to parking tasks binding one name at two union types (two ok
 * types, then one ok type and two error types) -- each parks into the
 * hidden union temp of its own type (tryprop_root_union_temp). The second
 * of those is regression coverage, not a pin (both unions' layouts agree);
 * test_codegen_tryprop_root_temp_per_union_type pins its declarations. */
void
test_codegen_retype_frame(void)
{
    assert_codegen_value("retype_gen_if_arms", 3001732);
    assert_codegen_value("retype_gen_while_str_int", 1000205);
    assert_codegen_value("retype_async_sleep", (2 * 100 + 21) * 10 + 3);
    assert_codegen_value("retype_async_await", 51004);
    assert_codegen_value("retype_async_loop", 4683);
    assert_codegen_value("retype_async_select", 4221);
    assert_codegen_value("retype_async_lambda", 550);
    assert_codegen_value("retype_gen_eu_match_captures", 40310);
    assert_codegen_value("retype_gen_lambda_param", 207);
    assert_codegen_value("retype_async_synccall_if_arms", 13101);
    assert_codegen_value("retype_gen_eu_two_errors", 70220);
    assert_codegen_value("retype_async_park_bind_residue", 35);
    assert_codegen_value("retype_async_residue_select", 24);
    assert_codegen_value("retype_async_residue_sync_call", 415);
    assert_codegen_value("retype_async_residue_recv", 509);
    assert_codegen_value("retype_async_residue_compound_await", 215);
    assert_codegen_value("retype_async_residue_loop_var", 313);
    assert_codegen_value("retype_async_socket_bind", 431);
    assert_codegen_value("retype_async_byref_slot", 7579);
    assert_codegen_value("retype_async_byref_select_recv", 9432);
    assert_codegen_value("retype_async_domain_relet_list", 2);
    assert_codegen_value("retype_async_select_capture_list", 27);
    assert_codegen_value("retype_async_tryprop_roots", 53);
    assert_codegen_value("tryprop_roots_two_error_types", 536);
    assert_codegen_value("retype_async_chan_for_var", 7456);
    assert_codegen_value("retype_async_chan_for_byref", 923);
    assert_codegen_value("retype_async_recv_loop_let", 7456);
    assert_codegen_value("retype_async_coop_for_var", 4012);
    assert_codegen_value("retype_none_sync", 6);
    assert_codegen_value("retype_none_loop", 18);
    assert_codegen_value("retype_none_async", 5);
    assert_codegen_value("retype_none_gen", 317);
    assert_codegen_value("retype_none_fresh_call", 1);
}

/* gitea #810 (33_retype_frame.velo): `mut x = 1; x += 0.5` rebinds an
 * INFERRED local at the float sum like `x = x + 0.5`, in straight line, a
 * loop, across an await and across a generator's yields, on both backends.
 * ABSOLUTE rows (a wrong shared answer would still agree). */
void
test_codegen_aug_rebind(void)
{
    assert_codegen_value("aug_rebind_straight", 125077);
    assert_codegen_value("aug_rebind_loop", 35185);
    assert_codegen_value("aug_rebind_async_await", 75375);
    assert_codegen_value("aug_rebind_generator", 1015125175225LL);
}

/* gitea #803 (33_retype_frame.velo): a name bound on EVERY break arm of a
 * `while True:` is definitely assigned past the loop (the loop leaves only
 * through a break), in the checker, the VM's kind walk and the emitted C.
 * ABSOLUTE: 205 + 101 + 300. */
void
test_codegen_while_true_break_arms_bind(void)
{
    assert_codegen_value("while_true_break_arms_bind", 606);
}

/* gitea #753 (tests/lang_cases/codegen/32_elem_site_kind.velo): a sum element
 * read out of a list or dict -- `d.get(k, default)` hit and miss, `d[k]`,
 * `xs[i]`, `for v in xs`, `for k, v in d` -- lands at the reading site's
 * static kind (the VM's vm_push_elem). The `d.get` arm was covered by no test
 * before: a plant narrowing its site to int left the suite green. ABSOLUTE
 * (2 + 106 + 103 + 5 + 109 + 105). */
void
test_codegen_elem_site_kind(void)
{
    assert_codegen_value("elem_site_kind_sum_reads", 430);
}

/* gitea #626 (23_depth_and_scope.velo): a comprehension's loop variable is
 * scoped to the comprehension on both backends -- it used to write the
 * enclosing task's local of the same spelling (`i = 1000; [i * 2 for i in
 * [1, 2]]` left i == 2, and a str loop var retyped an int `i`). The parser
 * renames the binder (`i___C___<n>`); every row ABSOLUTE, since both
 * backends leaked identically and parity alone saw nothing. The f-string-hole
 * rows (the sub-parse sharing the rename counter puts a comprehension in
 * another one's element, built ahead of it) and the 34 comprehension right-hand
 * sides (the checker's held target pointer outliving a symbol-table realloc)
 * lower through the comprehension hoist. */
void
test_codegen_comprehension_scope(void)
{
    assert_codegen_value("comp_scope_list_keeps_local", 1006);
    assert_codegen_value("comp_scope_set_dict_keep_local", 703);
    assert_codegen_value("comp_scope_other_type_keeps_local", 1002);
    assert_codegen_value("comp_scope_nested_same_name", 5040);
    assert_codegen_value("comp_scope_lambda_param_shadows", 4050);
    assert_codegen_value("comp_scope_in_lambda", 409);
    assert_codegen_out("lambda_comprehensions",
                       "12 20 [2, 3, 4, 5] 3 {1: 2, 2: 4, 3: 6, 4: 8} 6 4\n"
                       "14 10 12\n[0, 3, 6, 9]\n4\n4\n");
    assert_codegen("lambda_comprehension_fault");
    assert_codegen_out("comp_element_tryprop",
                       "total 12\ntotal bad -2\nfilt 8\nfilt bad -3\n"
                       "uniq 2\nuniq bad -1\nret [8, 10]\nret bad -5\n"
                       "multi 40\nmulti bad -2\ncleanup\ncleaned 6\n"
                       "cleanup\ncleaned bad -2\nparks 6\nparks bad -2\n");
    assert_codegen_declines("comp_element_tryprop_for_iter_declines", 6);
    assert_codegen_value("comp_scope_in_fstring_hole", 103);
    assert_codegen_value("comp_scope_fstring_hole_shares_counter", 102);
    assert_codegen_value("comp_scope_many_comprehensions_assign", 85);
    assert_codegen_value("comp_scope_assign_rhs_crosses_table_growth", 5);
}

/* #548 S4 (gitea #583 + the §3.4 rows): int min/max compare as integers
 * (velo_lang_imin/imax; the double compare made the digest 0), the one shift
 * rule (velo_lang_ishl/ishr: wrap left, arithmetic right, a count outside
 * [0, 64) faults), the DEC-548-1 wrap rows and the DEC-548-3 widening
 * int/float compare. Every row ABSOLUTE: each is a rule both backends read
 * from one helper, where parity is blind to a shared wrong answer. */
void
test_codegen_numeric_minmax_shift_wrap(void)
{
    assert_codegen_value("numeric_minmax_int_past_2p53", 1111);
    assert_codegen_value("numeric_shift_edges", 1111111);
    assert_codegen_value("numeric_wrap_rows", 111111);
    assert_codegen_value("numeric_int_float_compare_widens", 111);
    assert_fault_position_msg("shift_range_fault_shl_negative",
                              "r: int = id(1) << id(-1)",
                              "shift amount out of range [0, 63]");
    assert_fault_position_msg("shift_range_fault_shr_64",
                              "r: int = id(-1) >> id(64)",
                              "shift amount out of range [0, 63]");
}

/* gitea #772: a RUNTIME int `+ - *` / unary `-` / compound `+=` `-=` wraps
 * through velo_lang_iadd / isub / imul / ineg, never the raw signed C
 * operator: gcc folded `x - x` away and rejected the constant overflow left
 * behind (-Werror=overflow, numeric_wrap_runtime_fold did not compile), and
 * without -fwrapv each row is signed-overflow UB. ABSOLUTE answers (the VM's
 * wrap). The suite compiles WITHOUT -fwrapv (gitea #789), but an optimiser
 * may still give a raw `x += 1` the right answer, so the value rows alone
 * cannot see a compound store or the range loop var regress to the raw
 * operator: the TEXT rows pin that each store kind spells the helper. */
static void
assert_case_emits(const char *name, const char *const *needles, size_t n)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    static char text[1 << 20];
    emit_c_text(prog, text, sizeof text);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    for (size_t i = 0; i < n; i++) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, needles[i]), needles[i]);
    }
}

void
test_codegen_numeric_wrap_runtime(void)
{
    /* An int operand of a double-parameter helper, and an int stored into a
     * float slot, are cast explicitly: what MSVC's /W4 needs (C4244). */
    assert_codegen_value("numeric_mixed_float_slots", 91);
    static const char *const widened[] = {
        "velo_cgfloordiv_f((double)(a), (double)(2.0), velo__err)",
        "velo_cgmod_f((double)(2.5), (double)(b), velo__err)",
        "velo_cgdiv_f(x, (double)(b), velo__err)",
        "velo_cgdiv_f(velo__cold, (double)(b), velo__err)",
        "double velo__av = (double)(b);",
        "double velo__dv = (double)(b);",
        "double velo__rv = (double)(b);",
    };
    assert_case_emits("numeric_mixed_float_slots", widened,
                      sizeof widened / sizeof widened[0]);
    /* Every other int the checker widened to float (widen_float) is cast
     * by lower_native_expr, and an int key of a float-list scan by its
     * membership arm: MSVC's /W4 (C4244) again. */
    assert_codegen_value("numeric_widened_int_sites", 26);
    static const char *const widened_sites[] = {
        "return (double)(a);",
        ".velo__ok = (double)(n) };",
        "return (velo_cgopt_f64){true, (double)(n)};",
        "velo_user_twice(velo__arena, velo__err, (double)(k))",
        "velo_cg_f64_to_slot((double)((t ? ((int64_t)1) : ((int64_t)2))))",
        "velo_cg_f64_to_slot(3.0)}, 2), (double)(k))",
    };
    assert_case_emits("numeric_widened_int_sites", widened_sites,
                      sizeof widened_sites / sizeof widened_sites[0]);
    /* `0.0 - x` for an x of +0.0 is +0.0: GCC folds `0.0 - (double)n` to a
     * negation (-0.0) unless the operand goes through velo_lang_fopaque. */
    assert_codegen_value("numeric_float_sub_zero", 10);
    assert_codegen_value("numeric_wrap_runtime_fold", 111111);
    assert_codegen_value("numeric_wrap_compound", 1111111);
    assert_codegen_value("numeric_wrap_range_neg_step", 1113);
    assert_codegen_value("numeric_wrap_compound_async", 11);
    static const char *const runtime[] = {
        "velo_lang_imul(h, h)",
        "velo_lang_ineg(m)",
    };
    assert_case_emits("numeric_wrap_runtime_fold", runtime,
                      sizeof runtime / sizeof runtime[0]);
    static const char *const compound[] = {
        "c = velo_lang_iadd(c, ",
        "c = velo_lang_isub(c, ",
        /* gitea #787: every field / element arm combines the read-first
         * temp velo__cold (compound_old_decl), never a re-read slot. */
        "velo__lv->v = velo_lang_iadd(velo__cold, ",
        "velo__lv->v = velo_lang_isub(velo__cold, ",
        "else velo__al->velo__items[velo__ai] = "
        "velo_lang_isub(velo__cold, velo__av)",
        /* An RHS with a call stores through the set (gitea #1022: the
         * call may del, so the found position can be stale). */
        "velo__nv = velo_lang_iadd(velo__cold, velo__dv)",
        "velo_cgdict_set(velo__arena, velo__dd, velo__dk, velo__nv)",
        /* A call-free RHS cannot del: it stores to the found position. */
        "velo__dd->velo__values[velo__di] = "
        "velo_lang_iadd(velo__cold, velo__dv)",
        "velo_lang_iadd(velo__rd, velo__rv)",
    };
    assert_case_emits("numeric_wrap_compound", compound,
                      sizeof compound / sizeof compound[0]);
    static const char *const range[] = {
        "i = velo_lang_iadd(i___I___start, "
        "velo_lang_imul(i___I___k, i___I___step))",
    };
    assert_case_emits("numeric_wrap_range_neg_step", range,
                      sizeof range / sizeof range[0]);
    static const char *const async[] = {
        "total = velo_lang_iadd(total, velo__caw)",
        "total = velo_lang_iadd(total, velo__rv)",
    };
    assert_case_emits("numeric_wrap_compound_async", async,
                      sizeof async / sizeof async[0]);
}

/* gitea #787: a compound store whose RHS writes its OWN slot reads the slot
 * BEFORE the RHS (Python's order, and the VM's GET_FIELD / INDEX / PEEK
 * before the RHS): each RHS stores 100 and returns 1 into a slot holding 5,
 * so the answer is 6 (4 for `-=`), where the old native field / List /
 * Dict arms printed 101. ABSOLUTE rows, one per store kind (31_compound_
 * read_first.velo spells each encoding): a plain, an indexed and a chained
 * field receiver, a method's `self`, a List element (int / float, a
 * negative index under a growing RHS, a shrinking RHS faulting the STORE's
 * range check), a nested element, a Dict value (str / int key, float value,
 * a rehashing RHS, a struct key), an Array element and a parking task
 * body. */
void
test_codegen_compound_read_first(void)
{
    assert_codegen_value("compound_rf_field_plain", 4646);
    assert_codegen_value("compound_rf_field_indexed", 46);
    assert_codegen_value("compound_rf_field_chain", 10006);
    assert_codegen_value("compound_rf_method_self", 6);
    assert_codegen_value("compound_rf_list", 4646);
    assert_codegen_value("compound_rf_list_negative_grow", 3570);
    assert_fault_position_msg("compound_rf_list_shrink_faults",
                              "[1] += shrink(xs)", "list index out of range");
    assert_codegen_value("compound_rf_nested_list", 6);
    assert_codegen_value("compound_rf_dict_scalar", 646);
    assert_codegen_value("compound_rf_dict_rehash", 769303);
    assert_codegen_value("compound_rf_dict_struct_key", 6);
    assert_codegen_value("compound_rf_array", 46);
    assert_codegen_value("compound_rf_async_body", 6);
}

/* gitea #586: a Domain's JOIN names the first child that failed -- its task
 * name, the line it was spawned at and its own fault text -- on both
 * backends, instead of a bare `a spawned task failed`. ABSOLUTE rows
 * (37_join_names_child.velo): the whole message and the join's own position
 * (the `with` line) are compared on the VM and the compiled binary. First
 * means first to ARRIVE (a later, slower fault is not named); a bound handle
 * nobody awaits is named too; a middle task whose own join raised is named
 * with that report quoted; and a name long enough to push the report past the
 * fault-message bound is cut with the ellipsis mark at 159 bytes. */
void
test_codegen_join_names_child(void)
{
    assert_fault_position_msg("join_names_child", "with Domain() as g:",
                              "a spawned task failed: divider (spawned at "
                              "line 14): division by zero");
    assert_fault_position_msg("join_names_first_fault", "with Domain() as g:",
                              "a spawned task failed: quick_one (spawned at "
                              "line 21): index out of range");
    assert_fault_position_msg("join_names_child_bound_handle",
                              "with Domain() as g:",
                              "a spawned task failed: divider (spawned at "
                              "line 14): division by zero");
    assert_fault_position_msg(
        "join_names_nested_child", "with Domain() as g:",
        "a spawned task failed: middle (spawned at line 23): a spawned task "
        "failed: divider (spawned at line 15): division by zero");
    assert_fault_position_msg("join_names_generic_child", "with Domain() as g:",
                              "a spawned task failed: boxed (spawned at "
                              "line 14): division by zero");
    assert_fault_position_msg(
        "join_names_child_long_name", "with Domain() as g:",
        "a spawned task failed: "
        "a_task_with_a_deliberately_long_name_that_pushes_the_note_past_the_"
        "bound_of_a_carried_fault_text_so_the_cut_applies_to_it (spawned "
        "at\xe2\x80\xa6");
}

/* gitea #821: the hidden spawn of a SYNC call to an async callee records the
 * call's line (15 in 37_join_names_child.velo's `join_sync_call_spawn_line`),
 * not 0, as the VM's position table does. Emission pin: the child's fault
 * surfaces at the await, so no run quotes the line. */
void
test_codegen_join_sync_call_spawn_line(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "join_sync_call_spawn_line", &loaded, &diag),
        diag.msg);
    FILE *out = tmpfile();
    TEST_ASSERT_NOT_NULL(out);
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_codegen_c(loaded.merged, out, &diag), diag.msg);
    long size = ftell(out);
    TEST_ASSERT_TRUE(size > 0);
    char *buf = malloc((size_t)size + 1);
    TEST_ASSERT_NOT_NULL(buf);
    TEST_ASSERT_EQUAL_INT(0, fseek(out, 0, SEEK_SET));
    size_t got = fread(buf, 1, (size_t)size, out);
    buf[got] = '\0';
    fclose(out);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "velo__spawn_line = 16;"), buf);
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "velo__spawn_line = 0;"), buf);
    free(buf);
    velo_lang_loaded_free(&loaded);
}

/* gitea #565: `*=` `/=` `//=` `%=` `**=` beside `+=` / `-=`, one ABSOLUTE row
 * per target kind (36_augmented_ops.velo spells each encoding): an int / float
 * / inferred-and-rebound local, a field, a List / Dict / Array element, the
 * wrap of `*=` and `**=`, the read-first order of #787, a struct dunder; then
 * one fault row per operator and target kind, pinned by message + position on
 * BOTH backends (the plain operator's own text and the statement's own
 * position); and a compound over a park, which native declines. */
void
test_codegen_augmented_ops(void)
{
    assert_codegen_value("aug_ops_int_local", 81030642);
    assert_codegen_value("aug_ops_float_local", 609);
    assert_codegen_value("aug_ops_inferred_rebinds", 42105);
    assert_codegen_value("aug_ops_field", 212532);
    assert_codegen_value("aug_ops_list_dict", 249000934);
    assert_codegen_value("aug_ops_array", 90142);
    assert_codegen_value("numeric_aug_ops_wrap", 111);
    assert_codegen_value("aug_ops_read_first", 2151515);
    assert_codegen_value("aug_ops_dunder", 210320212);
    assert_fault_position_msg("aug_ops_fault_floordiv_local", "a //= zero()",
                              "division by zero");
    assert_fault_position_msg("aug_ops_fault_mod_local", "a %= zero()",
                              "modulo by zero");
    assert_fault_position_msg("aug_ops_fault_div_local", "a /= zero()",
                              "division by zero");
    assert_fault_position_msg("aug_ops_fault_floordiv_float_local",
                              "a //= zero()", "division by zero");
    assert_fault_position_msg(
        "aug_ops_fault_pow_local", "a **= zero() - 1",
        "negative exponent needs a float base (e.g. 2.0 ** -1)");
    assert_fault_position_msg("aug_ops_fault_field", ".v %= zero()",
                              "modulo by zero");
    assert_fault_position_msg("aug_ops_fault_list", "[1] //= zero()",
                              "division by zero");
    assert_fault_position_msg("aug_ops_fault_dict", "[\"a\"] //= zero()",
                              "division by zero");
    assert_fault_position_msg("aug_ops_fault_array", "[0] %= zero()",
                              "modulo by zero");
    assert_fault_position_msg("aug_ops_fault_dunder_free", "x /= zero()",
                              "division by zero");
    assert_codegen_declines("aug_ops_park_declines", 42);
}

/* gitea #623: a bool compared with an int, every operator and both operand
 * orders, constant and runtime on each side. Before the fix the generated C
 * did not compile (gcc -Werror=bool-compare / -Wtype-limits on
 * `b < ((int64_t)7)` over a C bool). ABSOLUTE: each true comparison adds its
 * own power of two (see the case's own comment). */
void
test_codegen_numeric_bool_int_compare(void)
{
    assert_codegen_value("numeric_bool_int_compare", 32423);
}

/* THE FLOAT -> INT ROWS (gitea #582 = #548 S3, DEC-548-2; float_ops.h's
 * velo_lang_f2i / _fround, both backends through it). The in-range values
 * are ABSOLUTE (truncation, -0.0, half-to-even, 2^63 - 1024 and -2^63 at the
 * bounds, -9.2e18 inside); every edge that no int64 holds (nan, +-inf, 1e19,
 * -9.3e18, 2^63 = float(INT64_MAX)) is the ONE fault row (a CONSTANT 1e19
 * is a compile error since gitea #614: test_lang_typecheck's f2i rows),
 * pinned by message + position on both backends -- before the slice both
 * printed INT64_MIN from a C-undefined cast, invisible to parity and to
 * every absolute row that happened to expect it. */
void
test_codegen_numeric_float_to_int_in_range(void)
{
    assert_codegen_value("numeric_f2i_in_range", 41820);
    assert_codegen_value("numeric_f2i_below_2p63", 9223372036854774784LL);
    assert_codegen_value("numeric_f2i_int_min", INT64_MIN);
    assert_codegen_value("numeric_f2i_ok_boundary", -9200000000000000000LL);
    assert_codegen_value("numeric_round_int_identity", INT64_MAX);
    assert_codegen_value("numeric_float_ops_div_pow", 11111);
}

#define FLOAT_TO_INT_FAULT_MSG                                                 \
    "float does not fit an int (nan, inf or out of range)"

void
test_codegen_numeric_float_to_int_faults(void)
{
    assert_fault_position_msg("float_to_int_fault_int_nan",
                              "r: int = int(id(float(\"nan\")))",
                              FLOAT_TO_INT_FAULT_MSG);
    assert_fault_position_msg("float_to_int_fault_int_inf",
                              "r: int = int(id(float(\"inf\")))",
                              FLOAT_TO_INT_FAULT_MSG);
    assert_fault_position_msg("float_to_int_fault_int_neg_inf",
                              "r: int = int(id(float(\"-inf\")))",
                              FLOAT_TO_INT_FAULT_MSG);
    assert_fault_position_msg("float_to_int_fault_int_1e19",
                              "r: int = int(id(1e19))", FLOAT_TO_INT_FAULT_MSG);
    assert_fault_position_msg("float_to_int_fault_int_neg_9p3e18",
                              "r: int = int(id(-9.3e18))",
                              FLOAT_TO_INT_FAULT_MSG);
    assert_fault_position_msg("float_to_int_fault_int_2p63",
                              "r: int = int(id(float(9223372036854775807)))",
                              FLOAT_TO_INT_FAULT_MSG);
    assert_fault_position_msg("float_to_int_fault_round_nan",
                              "r: int = round(id(float(\"nan\")))",
                              FLOAT_TO_INT_FAULT_MSG);
    assert_fault_position_msg("float_to_int_fault_round_1e19",
                              "r: int = round(id(1e19))",
                              FLOAT_TO_INT_FAULT_MSG);
}

/* `math.floor(nan)` / `math.ceil(inf)` fault through the stdlib's own
 * `int(_floor(x))` / `int(_ceil(x))`, so THE POSITION RULE blames the
 * STDLIB's statement: path `<math>` (the embedded module's synthetic path,
 * loader.c), line and column of @p needle in the embedded source, the same
 * on both backends. assert_fault_position cannot pin that (it locates the
 * needle in the CASE), so this is its stdlib twin. */
static void
assert_stdlib_math_fault(const char *name, const char *needle)
{
    const char *math_src = velo_lang_stdlib_source("math", 4);
    TEST_ASSERT_NOT_NULL_MESSAGE(math_src, "no embedded math module");
    assert_fault_position_in(name, math_src, "<math>", needle, "", true,
                             FLOAT_TO_INT_FAULT_MSG);
}

void
test_codegen_numeric_math_floor_ceil_faults(void)
{
    assert_stdlib_math_fault("float_to_int_fault_math_floor_nan",
                             "return int(_floor(x))");
    assert_stdlib_math_fault("float_to_int_fault_math_ceil_inf",
                             "return int(_ceil(x))");
}

/* Every `math` row (registry rows over libm, no libffi on either backend).
 * ABSOLUTE: the VM and the emitted C call the same libm function, so a row
 * bound to the wrong function would agree with itself under parity. */
void
test_codegen_stdlib_math_rows(void)
{
    assert_codegen_loaded_pure_value("stdlib_math_rows", 68719476735LL);
}
/* gitea #1509: a multi-parameter float `@native` row with non-integral
 * computed arguments. Its sequencing temps take the row's parameter type, and
 * an untyped one was int64_t (2.5 ** 2.0 answered 4 natively, 6.25 on the VM).
 * ABSOLUTE, like stdlib_math_rows: parity alone passed every integral input. */
void
test_codegen_stdlib_math_float_args_hoisted(void)
{
    assert_codegen_loaded_pure_value("stdlib_math_float_args_hoisted", 255);
}
void
test_codegen_floor_and_mod(void)
{
    assert_codegen("floor_and_mod");
}
void
test_codegen_true_division(void)
{
    assert_codegen("true_division");
}
void
test_codegen_power(void)
{
    assert_codegen("power");
}
void
test_codegen_bitwise(void)
{
    assert_codegen("bitwise");
}
void
test_codegen_comparison(void)
{
    assert_codegen("comparison");
}
void
test_codegen_int_exact_compare(void)
{
    /* Two int64 above 2^53 collapse to a single double; the native backend
     * compares them exactly (return 2), so the VM oracle must too. */
    assert_codegen("int_exact_compare");
}

void
test_codegen_widen(void)
{
    /* Eager int->float widening: a float slot fed an int must hold a float, so
     * the VM oracle returns a float kind matching the native backend
     * (which converts int->double for free). Without widening the oracle would
     * return an int and diverge. */
    assert_codegen("widen_let_return");
    assert_codegen("widen_param_arg");
    assert_codegen("widen_inferred_return");
    assert_codegen("widen_struct_field");
}

void
test_codegen_equality(void)
{
    assert_codegen("equality");
}
void
test_codegen_unary(void)
{
    assert_codegen("unary");
}
void
test_codegen_negate_bool(void)
{
    assert_codegen("negate_bool");
}
void
test_codegen_while_sum(void)
{
    assert_codegen("while_sum");
}
void
test_codegen_if_elif_else(void)
{
    assert_codegen("if_elif_else");
}
void
test_codegen_division_by_zero(void)
{
    assert_codegen("division_by_zero");
}
void
test_codegen_while_body_error_terminates(void)
{
    assert_codegen("while_body_error_terminates");
}
void
test_codegen_call_simple(void)
{
    assert_codegen("call_simple");
}
void
test_codegen_recursion(void)
{
    assert_codegen("recursion");
}
/* Call-argument evaluation ORDER: a general call's arguments (and a method's
 * receiver) must evaluate left-to-right to match the VM. Native once spliced
 * each argument as a nested C call expression and inherited C's unspecified
 * order (right-to-left on GCC), so a side-effecting-argument call diverged
 * silently. Each pin prints the order-revealing list, which the differential
 * harness compares across the two backends. */
void
test_codegen_native_call_arg_order(void)
{
    assert_codegen("native_call_arg_order");
}
void
test_codegen_native_str_struct_once(void)
{
    assert_codegen("native_str_struct_once");
}
void
test_codegen_native_ctor_arg_order(void)
{
    assert_codegen("native_ctor_arg_order");
}
void
test_codegen_native_method_arg_order(void)
{
    assert_codegen("native_method_arg_order");
}
void
test_codegen_native_vararg_arg_order(void)
{
    assert_codegen("native_vararg_arg_order");
}
void
test_codegen_native_kwarg_arg_order(void)
{
    assert_codegen("native_kwarg_arg_order");
}
/* gitea #280/#281: the general call-argument sequencer above (arg order,
 * ctor order, method receiver, varargs, kwargs) covers a CALL's own
 * argument list. Two more silent VM/native divergence classes shared the
 * same root cause but not that call site: a struct ctor's DEFAULT field
 * initialisers (#280, spliced as nested C initializer arguments with no
 * ordering guarantee) and a BINARY operator's two operands (#281, whose
 * f-string desugaring is a concatenation chain of exactly this shape) — plus
 * every other construct whose sibling sub-expressions C leaves unordered:
 * a list/tuple/set/dict literal's elements, an index's base/subscript(s).
 * `cg_seq_group` (beside cg_arg_temp_new/emit above) is the ONE sequencer
 * shared by all of them. Each pin below prints the order-revealing sequence;
 * the differential harness compares it across both backends. */
void
test_codegen_native_eval_order_ctor_default_all(void)
{
    assert_codegen("native_eval_order_ctor_default_all");
}
void
test_codegen_native_eval_order_ctor_default_mixed(void)
{
    assert_codegen("native_eval_order_ctor_default_mixed");
}
void
test_codegen_native_eval_order_fstring_holes(void)
{
    assert_codegen("native_eval_order_fstring_holes");
}
void
test_codegen_native_eval_order_binary_arith(void)
{
    assert_codegen("native_eval_order_binary_arith");
}
void
test_codegen_native_eval_order_binary_cmp(void)
{
    assert_codegen("native_eval_order_binary_cmp");
}
void
test_codegen_native_eval_order_unary_in_binop(void)
{
    assert_codegen("native_eval_order_unary_in_binop");
}
void
test_codegen_native_eval_order_binary_pow_float(void)
{
    assert_codegen("native_eval_order_binary_pow_float");
}
void
test_codegen_native_eval_order_in_operator(void)
{
    assert_codegen("native_eval_order_in_operator");
}
void
test_codegen_native_eval_order_list_literal(void)
{
    assert_codegen("native_eval_order_list_literal");
}
void
test_codegen_native_eval_order_tuple_literal(void)
{
    assert_codegen("native_eval_order_tuple_literal");
}
void
test_codegen_native_eval_order_set_literal(void)
{
    assert_codegen("native_eval_order_set_literal");
}
void
test_codegen_native_eval_order_dict_literal(void)
{
    assert_codegen("native_eval_order_dict_literal");
}
void
test_codegen_native_eval_order_set_struct_literal(void)
{
    assert_codegen("native_eval_order_set_struct_literal");
}
void
test_codegen_native_eval_order_dict_struct_literal(void)
{
    assert_codegen("native_eval_order_dict_struct_literal");
}

/* gitea #391: a user __hash__/__eq__ in a Set/Dict follows ONE capacity-
 * independent count rule on BOTH backends — `__hash__` exactly once per
 * add/lookup/remove, `__eq__` only on an equal CACHED hash, in insertion
 * order, as `stored.__eq__(query)`, and no dunder on a resize, a remove's
 * rebuild or a crossing copy. Each dunder PRINTS its call (`H<x>`,
 * `E<self>.<other>`), so the differential half here (assert_codegen_value
 * compares stdout too) ties the C backend's trace to the VM's; the VM's own
 * trace is pinned ABSOLUTELY, line for line, by test_lang_vm.c's
 * test_vm_dunder_* (a dunder cannot count into shared state on the VM — its
 * sub-VM privatises a mutation through `self`). */
void
test_codegen_dunder_set_literal(void)
{
    assert_codegen_value("dunder_set_literal", 2LL);
}
void
test_codegen_dunder_set_add(void)
{
    assert_codegen_value("dunder_set_add", 0LL);
}
void
test_codegen_dunder_set_in(void)
{
    assert_codegen_value("dunder_set_in", 1LL);
}
void
test_codegen_dunder_set_remove(void)
{
    assert_codegen_value("dunder_set_remove", 1LL);
}
/* A missing element's remove() faults on BOTH backends (the C helper used to
 * return false into a discarded result and carry on), after the one hash and
 * the one equal-hash eq the rule allows. */
void
test_codegen_dunder_set_remove_missing(void)
{
    assert_codegen("dunder_set_remove_missing");
}
/* gitea #703: a protocol-typed `other` in a hand-written `__eq__` keyed by a
 * Set / Dict and compared directly -- absolute stdout on BOTH backends. */
void
test_codegen_dunder_eq_protocol_other_keyed(void)
{
    assert_codegen_out("dunder_eq_protocol_other_keyed",
                       "2\nTrue\nFalse\n2\n30\nTrue\nFalse\n");
}
/* gitea #723: the derived field-eq trampoline of an @derive[eq] wrapper (==)
 * over a field whose `__eq__` takes a protocol `other` -- absolute stdout, both
 * backends. */
void
test_codegen_derive_eq_field_protocol_other(void)
{
    assert_codegen_out("derive_eq_field_protocol_other",
                       "True\nFalse\nFalse\nTrue\n");
}
void
test_codegen_dunder_set_comprehension(void)
{
    assert_codegen_value("dunder_set_comprehension", 2LL);
}
void
test_codegen_dunder_set_growth(void)
{
    assert_codegen_value("dunder_set_growth", 101LL);
}
void
test_codegen_dunder_set_collisions(void)
{
    assert_codegen_value("dunder_set_collisions", 1LL);
}
void
test_codegen_dunder_dict_set_get(void)
{
    assert_codegen_value("dunder_dict_set_get", 72LL);
}
void
test_codegen_dunder_dict_in_update(void)
{
    assert_codegen_value("dunder_dict_in_update", 0LL);
}
void
test_codegen_dunder_dict_comprehension_iter(void)
{
    assert_codegen_value("dunder_dict_comprehension_iter", 14LL);
}
void
test_codegen_dunder_set_spawn_await(void)
{
    assert_codegen_value("dunder_set_spawn_await", 12LL);
}
void
test_codegen_dunder_set_send_recv(void)
{
    assert_codegen_value("dunder_set_send_recv", 12LL);
}
/* Equal-hash entries compare in insertion order ACROSS a resize (ten
 * colliding entries cross the VM's 8 -> 16 index growth), after a remove's
 * rebuild, and in a dict — a reversed rehash keeps every count and changes
 * only this order. */
void
test_codegen_dunder_collide_across_resize(void)
{
    assert_codegen_value("dunder_collide_across_resize", 19LL);
}
/* `d[k] += f()` on a missing hashed key faults at the read, BEFORE f() runs
 * (the VM's INDEX faults before the operand is compiled in). */
void
test_codegen_dunder_dict_update_missing(void)
{
    assert_codegen("dunder_dict_update_missing");
}
void
test_codegen_dunder_compare_and_render(void)
{
    assert_codegen_loaded_pure_value("dunder_compare_and_render", 6LL);
}
/* gitea #412 S1: a keyed container's growth storage belongs to the OBJECT
 * (DEC-412-4 (b)) -- a set grown in a generator and read after it; ASan
 * (asan_runtime_tier) is the teeth, the value pins that both backends agree.
 * (Its twin, a dunder growing a set field of `self`, is now a compile error
 * -- dunders are read-only, gitea #402 -- and moved to typecheck.velo as
 * dunder_ro_keyed_grows_self_field.) */
void
test_codegen_keyed_gen_grows_yielded_set(void)
{
    assert_codegen_value("keyed_gen_grows_yielded_set", 50LL);
}
/* gitea #412 S2: native int-keyed sets and dicts on the shared keyed probe,
 * through growth, removes, == and a crossing (spawn arg + struct field). */
void
test_codegen_keyed_int_set_dict_native(void)
{
    assert_codegen_value("keyed_int_set_dict_native", 10842128LL);
}
/* gitea #412 S2b: dict VALUES as 8-byte slots on the VM -- every value-slot
 * kind native lowers, through every store and load path, float bits exact. */
void
test_codegen_dict_value_slots(void)
{
    assert_codegen_value("dict_value_slots", 1067417983LL);
}
/* gitea #560 S3: a VM struct body is native's typed slots -- every field
 * kind through ctor, load and replacing store, float bits exact (-0.0, inf,
 * NaN, an int widened into a float field), None in struct/sum/protocol
 * fields, a generic at three instantiations, a replacing cell store, and
 * spawn + channel + dict-value crossings. */
void
test_codegen_struct_slots(void)
{
    assert_codegen_value("struct_slots", 6562325LL);
}
/* gitea #560 S6: spawn argument + result, channel and dict-value crossings
 * of an all-scalar struct (one memcpy: float bits incl. -0.0 and NaN, bool,
 * char, enum, an @align body, a generic at a scalar instantiation) and of
 * mixed ones (the field walk: a sum cell and a str minted in the child and
 * returned -- under build-asan, a memcpy of them is a use-after-free). */
void
test_codegen_struct_memcpy_crossings(void)
{
    assert_codegen_value("struct_memcpy_crossings", 999030157116336LL);
}
/* An async task's `for k, v` VALUE target is a frame field at the value's
 * type (found pinning S2b: it was the key's -- a float truncated, a sum's C
 * did not compile). */
void
test_codegen_for_kv_value_async_frame(void)
{
    assert_codegen_value("for_kv_value_async_frame", 7301LL);
}
/* gitea #412 S3b: a heterogeneous tuple's positions are stored by a
 * per-position kind descriptor (MAKE_TUPLE) -- every position kind native
 * lowers, read back, compared, destructured and carried across a spawn. */
void
test_codegen_tuple_position_slots(void)
{
    assert_codegen_value("tuple_position_slots", 1124LL);
}
/* gitea #412 S3c-2: every List body is native's 8-byte slots on the VM too
 * -- every element kind stored, read, sliced, compared (-0.0, inf, NaN),
 * searched (an int past 2^53 exactly, as native), popped, joined, collected
 * from a generator and carried across a spawn. */
void
test_codegen_list_slots(void)
{
    assert_codegen_value("list_slots", 1016LL);
}
void
test_codegen_native_eval_order_index_nested(void)
{
    assert_codegen("native_eval_order_index_nested");
}
void
test_codegen_native_eval_order_tensor_scalar_broadcast(void)
{
    assert_codegen("native_eval_order_tensor_scalar_broadcast");
}
/* The pre-existing c2864ca6-mechanism bug fixed alongside #280/#281: an
 * unbraced `else` (an `elif`, at the AST level) followed by a statement
 * whose own arg-sequencing temp declaration used to splice in unwrapped —
 * `else int64_t velo__aseqN = 0; if (...) {...}` is a syntax error. This is
 * a COMPILE-TIME pin (it must lower and compile), not merely a differential
 * one. */
void
test_codegen_native_eval_order_else_stmt_temp_brace(void)
{
    assert_codegen("native_eval_order_else_stmt_temp_brace");
}
/* `and`/`or` are deliberately EXCLUDED from the sequencer: short-circuiting
 * is the whole point of the C `&&`/`||` they lower to, and eagerly hoisting
 * the right operand into a temp would evaluate it even when the left
 * operand alone decides the result. */
void
test_codegen_native_eval_order_and_or_short_circuit(void)
{
    assert_codegen("native_eval_order_and_or_short_circuit");
}
/* gitea #282: VELO_AST_SLICE was the one construct #280/#281's sequencer
 * missed -- its base/start/stop/step are read back as separate C
 * function-call arguments exactly like an INDEX's base/subscripts, so the
 * same cg_seq_group fix applies, in compiler.c's SLICE order (base, start,
 * stop, step). */
void
test_codegen_native_eval_order_slice_list(void)
{
    assert_codegen("native_eval_order_slice_list");
}
void
test_codegen_native_eval_order_slice_string(void)
{
    assert_codegen("native_eval_order_slice_string");
}
void
test_codegen_native_eval_order_slice_omitted_start(void)
{
    assert_codegen("native_eval_order_slice_omitted_start");
}
void
test_codegen_native_eval_order_slice_omitted_stop(void)
{
    assert_codegen("native_eval_order_slice_omitted_stop");
}
void
test_codegen_native_eval_order_slice_omitted_start_stop(void)
{
    assert_codegen("native_eval_order_slice_omitted_start_stop");
}
void
test_codegen_native_eval_order_slice_effectful_base(void)
{
    assert_codegen("native_eval_order_slice_effectful_base");
}
/* gitea #283: the BUILTIN-CALL / builtin-method arms (str methods, dict.get,
 * append/set ops, range, min/max, open/write, chan send, socket connect/
 * send, and the tensor builtins) each lower 2+ operands with independent
 * lower_native_expr calls fed straight into a runtime helper call, so C's
 * unspecified argument order let native diverge from the VM's fixed source
 * order -- the same class #280/#281/#282 fixed for ctor defaults, binary
 * ops, literals, INDEX and SLICE, just never swept over the builtins.
 * Fixed with the SAME cg_seq_group/cg_seq_finish sequencer (folded through
 * the new cg_seq_plain helper). Each case's own doc comment states the
 * VM's reference order it pins. */
void
test_codegen_native_eval_order_builtin_split(void)
{
    assert_codegen("native_eval_order_builtin_split");
}
void
test_codegen_native_eval_order_builtin_replace(void)
{
    assert_codegen("native_eval_order_builtin_replace");
}
void
test_codegen_native_dict_get_int_default_float_missing(void)
{
    /* gitea #72 S4b: the kind walker's DICT_GET rule found the VM handing
     * back an int default's bits as a float; the checker widens it now. */
    assert_codegen("native_dict_get_int_default_float_missing");
}

void
test_codegen_native_eval_order_builtin_dict_get(void)
{
    assert_codegen("native_eval_order_builtin_dict_get");
}
void
test_codegen_native_eval_order_builtin_append(void)
{
    assert_codegen("native_eval_order_builtin_append");
}
void
test_codegen_native_eval_order_builtin_set_add(void)
{
    assert_codegen("native_eval_order_builtin_set_add");
}
void
test_codegen_native_eval_order_builtin_set_remove(void)
{
    assert_codegen("native_eval_order_builtin_set_remove");
}
void
test_codegen_native_eval_order_builtin_range(void)
{
    assert_codegen("native_eval_order_builtin_range");
}
void
test_codegen_native_eval_order_builtin_min_max(void)
{
    assert_codegen("native_eval_order_builtin_min_max");
}
void
test_codegen_native_eval_order_builtin_open(void)
{
    assert_codegen("native_eval_order_builtin_open");
}
void
test_codegen_native_eval_order_builtin_write(void)
{
    assert_codegen("native_eval_order_builtin_write");
}
void
test_codegen_native_eval_order_builtin_chan_send(void)
{
    assert_codegen("native_eval_order_builtin_chan_send");
}
void
test_codegen_native_eval_order_builtin_socket(void)
{
    assert_codegen("native_eval_order_builtin_socket");
}
void
test_codegen_native_eval_order_builtin_tensor_array_new(void)
{
    assert_codegen("native_eval_order_builtin_tensor_array_new");
}
void
test_codegen_native_eval_order_builtin_tensor_matmul(void)
{
    assert_codegen("native_eval_order_builtin_tensor_matmul");
}
void
test_codegen_native_eval_order_builtin_tensor_axis_reduce(void)
{
    assert_codegen("native_eval_order_builtin_tensor_axis_reduce");
}
void
test_codegen_native_eval_order_builtin_tensor_reshape(void)
{
    assert_codegen("native_eval_order_builtin_tensor_reshape");
}
/* gitea #283 (velo-reviewer's own independent audit of the rest of the
 * emitter): three more unsequenced 2-operand sites, none of them a
 * CALL_BUILTIN_* arm this commit's own sweep looked at -- format() lives in
 * the SAME function as the str-helper family a few hundred lines up and was
 * simply missed; the dict-comprehension insert and the plain `d[k] = v`
 * assignment are each the direct per-construct sibling of a site #280/#281
 * already sequenced (the dict LITERAL's k/v pair, and this same assignment
 * arm's own `+=`/`-=` sibling), just reached through a different emitter
 * function. Fixed with the same cg_seq_group/cg_seq_plain mechanism. */
void
test_codegen_native_eval_order_builtin_format(void)
{
    assert_codegen("native_eval_order_builtin_format");
}
void
test_codegen_native_eval_order_dict_comp_insert(void)
{
    assert_codegen("native_eval_order_dict_comp_insert");
}
void
test_codegen_native_eval_order_dict_index_assign(void)
{
    assert_codegen("native_eval_order_dict_index_assign");
}
/* gitea #572: a head / guard / value / bound the async (or lazy-generator)
 * walker lowers straight into the state machine sequences its operands like
 * a sync statement (cg_fn_seq_open). ABSOLUTE printed order, so a shared
 * wrong order on both backends fails too. */
void
test_codegen_native_eval_order_async_if_head(void)
{
    assert_codegen_out("native_eval_order_async_if_head", "h:1\nh:2\n");
}
void
test_codegen_native_eval_order_async_elif_head(void)
{
    assert_codegen_out("native_eval_order_async_elif_head",
                       "h:1\nh:2\nh:3\nh:4\nh:1\nh:2\nh:3\nh:4\n");
}
void
test_codegen_native_eval_order_async_while_head(void)
{
    assert_codegen_out("native_eval_order_async_while_head",
                       "h:0\nh:2\nh:1\nh:2\nh:2\nh:2\n");
}
void
test_codegen_native_eval_order_async_match_head(void)
{
    assert_codegen_out("native_eval_order_async_match_head",
                       "h:1\nh:2\nh:3\nh:4\n");
}
void
test_codegen_native_eval_order_async_domain_return(void)
{
    assert_codegen_out("native_eval_order_async_domain_return", "h:5\nh:2\n");
}
void
test_codegen_native_eval_order_async_range_bounds(void)
{
    assert_codegen_out("native_eval_order_async_range_bounds",
                       "h:1\nh:2\nh:3\nh:4\n");
}
void
test_codegen_native_eval_order_gen_step_head(void)
{
    assert_codegen_out("native_eval_order_gen_step_head",
                       "h:1\nh:2\nh:3\nh:4\nh:1\nh:2\nh:3\nh:4\n");
}
void
test_codegen_native_eval_order_lambda_body(void)
{
    assert_codegen_out("native_eval_order_lambda_body", "h:1\nh:2\n");
}
/* gitea #66, DEC-66-1/2/4: constant-index positional projection on a struct
 * — named tuples DECLINED, this is the one gap closed instead. `p[i]` is a
 * checker rewrite into the ATTR field access both backends already lower, so
 * these are ordinary parity pins over ATTR, not a new construct. */
void
test_codegen_native_struct_index_projection(void)
{
    assert_codegen("native_struct_index_projection");
}
void
test_codegen_native_struct_index_unpack(void)
{
    assert_codegen("native_struct_index_unpack");
}
void
test_codegen_native_struct_index_for_unpack(void)
{
    assert_codegen("native_struct_index_for_unpack");
}
void
test_codegen_native_struct_index_generic(void)
{
    assert_codegen("native_struct_index_generic");
}
void
test_codegen_native_struct_index_defaulted(void)
{
    assert_codegen("native_struct_index_defaulted");
}
void
test_codegen_native_struct_index_getitem_precedence(void)
{
    /* assert_codegen alone proves only that the two backends AGREE, and they
     * agree BY CONSTRUCTION whenever a defect sits in the shared checker
     * rewrite both read — exactly the shape a DEC-66-2 precedence regression
     * takes (the projection winning over `__getitem__` on both sides at
     * once, since both re-check the same rewritten AST). assert_case_vm_int
     * is the INDEPENDENT, absolute check: 99 + 99 = 198 is a fact about what
     * `__getitem__` returns, not about the two backends matching each
     * other — a rewrite that silently dropped the dunder dispatch would read
     * the fields (10 + 20 = 30) and this assertion would catch it even
     * though assert_codegen stayed green. */
    assert_codegen("native_struct_index_getitem_precedence");
    assert_case_vm_int("native_struct_index_getitem_precedence", 198);
}
/* Review finding: the for-loop struct-unpack mint builds one target assign
 * per position through a FIXED 16-entry `pos_text[]` table — TC_MAX_TUPLE_
 * ARITY, the same cap a tuple's own arity carries at its construction sites,
 * but nothing capped a STRUCT's declared field count the same way until this
 * fence grew its own explicit check. This pins the boundary that must still
 * work (exactly 16 fields, sum 0+1+...+15 = 120); the >16 rejection is
 * struct_index_for_unpack_over_arity_cap_rejected in test_lang_typecheck.c. */
void
test_codegen_struct_index_ok_16(void)
{
    assert_codegen("struct_index_ok_16");
}
void
test_codegen_for_range_sum(void)
{
    assert_codegen("for_range_sum");
}
void
test_codegen_for_range_start_stop_step(void)
{
    assert_codegen("for_range_start_stop_step");
}
void
test_codegen_for_range_negative_step(void)
{
    assert_codegen("for_range_negative_step");
}
void
test_codegen_range_zero_step_faults(void)
{
    assert_codegen("range_zero_step_faults");
}
void
test_codegen_range_descending_empty(void)
{
    assert_codegen("range_descending_empty");
}
void
test_codegen_range_computed_step(void)
{
    assert_codegen("range_computed_step");
}
void
test_codegen_range_negative_step_nonmultiple(void)
{
    assert_codegen("range_negative_step_nonmultiple");
}
void
test_codegen_range_start_equals_stop(void)
{
    assert_codegen("range_start_equals_stop");
}
void
test_codegen_for_nested(void)
{
    assert_codegen("for_nested");
}
void
test_codegen_for_calls_task(void)
{
    assert_codegen("for_calls_task");
}
void
test_codegen_recursion_error_terminates(void)
{
    assert_codegen("recursion_error_terminates");
}
void
test_codegen_branch_local_visible_after(void)
{
    assert_codegen("branch_local_visible_after");
}
void
test_codegen_for_temp_name_collision(void)
{
    /* Pins the CHECK against the EMITTERS. `k__stop` is a legal name (only
     * `___` is reserved), so the loop temp must not be spelled the same way —
     * and the check that guarantees it must hunt what the emitters actually
     * mint. It did not, once: 3003 on the VM, 12 natively, silently. */
    assert_codegen("for_temp_name_collision");
    assert_case_vm_int("for_temp_name_collision", 3003);
}
void
test_codegen_generic_struct_suffix_no_forge(void)
{
    /* The struct half of the mint. codegen spells this suffix itself (a
     * method-less generic never reaches the checker's clone), and it kept `__`
     * through two attempts at reserving `___` because it is written
     * `fputs("__")` rather than `"%s__"`. 1000 + 1. */
    assert_codegen("generic_struct_suffix_no_forge");
    assert_case_vm_int("generic_struct_suffix_no_forge", 1001);
    /* An UNINSTANTIATED method-less generic struct emits no monomorphization,
     * so it is dead and the program lowers around it (was: boxed the whole
     * program). Compiled + run vs the VM proves it emits nothing broken. */
    assert_codegen("unused_generic_struct");
    assert_case_vm_int("unused_generic_struct", 7);
}
/* The METHODS-bearing sibling (typecheck.c's dead-generic-struct drop): a
 * generic struct that DEFINES METHODS and is never instantiated is dropped,
 * not refused, like the method-less case above. */
void
test_codegen_unused_generic_struct_with_methods(void)
{
    assert_codegen_loaded_pure("unused_generic_struct_with_methods");
    assert_case_vm_int("unused_generic_struct_with_methods", 7);
}
void
test_codegen_or_returns_operand(void)
{
    assert_codegen("or_returns_operand");
}
void
test_codegen_and_returns_operand(void)
{
    assert_codegen("and_returns_operand");
}
void
test_codegen_and_short_circuits_error(void)
{
    assert_codegen("and_short_circuits_error");
}
void
test_codegen_or_short_circuits_error(void)
{
    assert_codegen("or_short_circuits_error");
}
void
test_codegen_chain_value(void)
{
    assert_codegen("chain_value");
}
void
test_codegen_chain_short_circuit(void)
{
    assert_codegen("chain_short_circuit");
}
void
test_codegen_nested_and_or(void)
{
    assert_codegen("nested_and_or");
}
void
test_codegen_while_and_condition(void)
{
    assert_codegen("while_and_condition");
}
void
test_codegen_chain_four_operands(void)
{
    assert_codegen("chain_four_operands");
}
void
test_codegen_sc_reorder_with_call(void)
{
    assert_codegen("sc_reorder_with_call");
}
void
test_codegen_compound_assign_short_circuit(void)
{
    assert_codegen("compound_assign_short_circuit");
}
void
test_codegen_not_of_and(void)
{
    assert_codegen("not_of_and");
}
void
test_codegen_and_in_chain_operand(void)
{
    assert_codegen("and_in_chain_operand");
}
void
test_codegen_chain_mixed_float(void)
{
    assert_codegen("chain_mixed_float");
}
void
test_codegen_chain_gt_descending(void)
{
    assert_codegen("chain_gt_descending");
}
void
test_codegen_chain_in_tuple_middle(void)
{
    assert_codegen_value("chain_in_tuple_middle", 10101);
}
void
test_codegen_chain_false_middle(void)
{
    assert_codegen("chain_false_middle");
}

void
test_codegen_list_sum_len_index(void)
{
    assert_codegen("list_sum_len_index");
}
void
test_codegen_list_index_negative(void)
{
    assert_codegen("list_index_negative");
}
void
test_codegen_list_index_out_of_range(void)
{
    assert_codegen("list_index_out_of_range");
}
void
test_codegen_list_element_expressions(void)
{
    assert_codegen("list_element_expressions");
}
void
test_codegen_nested_list_index(void)
{
    assert_codegen("nested_list_index");
}
void
test_codegen_for_over_list_squares(void)
{
    assert_codegen("for_over_list_squares");
}
void
test_codegen_len_shadowed_by_user_task(void)
{
    assert_codegen("len_shadowed_by_user_task");
}
void
test_codegen_string_ops(void)
{
    assert_codegen("string_ops");
}
void
test_codegen_string_equality(void)
{
    assert_codegen("string_equality");
}
void
test_codegen_string_escapes(void)
{
    assert_codegen("string_escapes");
}
void
test_codegen_native_list_str(void)
{
    /* list[str] lowers natively: append + `xs[i] = s` store the string pointer
     * in the int64 slot (emit_slot_store's pointer path), index reads it back,
     * and len/< work over the elements. The append AND subscript-write gates
     * now match their emitter (ct_slot_storable), not just int/float. 1386. */
    assert_codegen("native_list_str");
    assert_case_vm_int("native_list_str", 1386);
    /* list[enum] — the last newly-admitted slot-storable element kind. */
    assert_codegen("native_list_enum");
    assert_case_vm_int("native_list_enum", 22);
    /* A list COMPREHENSION producing pointer elements (str, struct): the comp's
     * leaked loop var is now typed as the iterable's element, so a str/struct
     * element no longer lands in an int64 local. */
    assert_codegen("native_list_comp_str");
    assert_case_vm_int("native_list_comp_str", 324);
    assert_codegen("native_list_comp_struct");
    assert_case_vm_int("native_list_comp_struct", 323);
    /* An ASSIGN-position comprehension (`x = [...]`, no annotation) now lowers
     * natively too — built into the target local, comp var hoisted + typed like
     * the LET case (previously declined for any element type). Covers list, set
     * and dict comprehensions in ASSIGN position. */
    assert_codegen("native_list_comp_assign");
    assert_case_vm_int("native_list_comp_assign", 3462);
}
void
test_codegen_rstring(void)
{
    /* Raw strings: the emitted C literal keeps the backslashes verbatim (the
     * decoder's raw path runs at codegen too), so the byte count matches the
     * VM. The differential (assert_codegen) proves the two backends agree;
     * assert_case_vm_int pins the value independently. */
    assert_codegen("native_rstring");
    assert_case_vm_int("native_rstring", 426);
}
void
test_codegen_string_index_char(void)
{
    assert_codegen("string_index_char");
}
void
test_codegen_string_concat_negative_index(void)
{
    assert_codegen("string_concat_negative_index");
}
void
test_codegen_dict_build_index_len(void)
{
    assert_codegen("dict_build_index_len");
}
void
test_codegen_dict_ii_literal_dup_key(void)
{
    assert_codegen("dict_ii_literal_dup_key");
}
void
test_codegen_dict_string_keys(void)
{
    assert_codegen("dict_string_keys");
}
void
test_codegen_dict_key_not_found(void)
{
    assert_codegen("dict_key_not_found");
}
void
test_codegen_set_dedup_len(void)
{
    assert_codegen("set_dedup_len");
}
void
test_codegen_set_iter_sum(void)
{
    assert_codegen("set_iter_sum");
}
void
test_codegen_dict_ii_iter(void)
{
    assert_codegen("dict_ii_iter");
}
void
test_codegen_string_iter_chars(void)
{
    assert_codegen("string_iter_chars");
}
void
test_codegen_string_iter_to_int(void)
{
    assert_codegen("string_iter_to_int");
}
void
test_codegen_dict_of_lists(void)
{
    assert_codegen("dict_of_lists");
}
void
test_codegen_dict_si_of_lists_literal(void)
{
    assert_codegen("dict_si_of_lists_literal");
}
void
test_codegen_dict_of_strings_literal(void)
{
    assert_codegen("dict_of_strings_literal");
}
void
test_codegen_struct_build_and_read(void)
{
    assert_codegen("struct_build_and_read");
}
void
test_codegen_struct_field_write(void)
{
    assert_codegen("struct_field_write");
}
void
test_codegen_struct_nested(void)
{
    assert_codegen("struct_nested");
}
void
test_codegen_struct_in_list(void)
{
    assert_codegen("struct_in_list");
}
void
test_codegen_struct_in_list_nested_field(void)
{
    assert_codegen("struct_in_list_nested_field");
}
void
test_codegen_struct_passed_to_task(void)
{
    assert_codegen("struct_passed_to_task");
}
void
test_codegen_method_read(void)
{
    assert_codegen("method_read");
}
void
test_codegen_method_mutate_and_chain(void)
{
    assert_codegen("method_mutate_and_chain");
}
void
test_codegen_method_on_index_receiver(void)
{
    assert_codegen("method_on_index_receiver");
}
void
test_codegen_method_on_field_receiver(void)
{
    assert_codegen("method_on_field_receiver");
}
void
test_codegen_method_on_constructed_receiver(void)
{
    assert_codegen("method_on_constructed_receiver");
}
void
test_codegen_method_on_call_result(void)
{
    assert_codegen("method_on_call_result");
}
void
test_codegen_field_on_call_result(void)
{
    assert_codegen("field_on_call_result");
}
void
test_codegen_field_on_method_result(void)
{
    assert_codegen("field_on_method_result");
}
void
test_codegen_field_on_constructor(void)
{
    assert_codegen("field_on_constructor");
}
void
test_codegen_field_on_call_nested(void)
{
    assert_codegen("field_on_call_nested");
}
void
test_codegen_field_on_call_mixed_types(void)
{
    assert_codegen("field_on_call_mixed_types");
}
void
test_codegen_field_on_generic_call_result(void)
{
    assert_codegen("field_on_generic_call_result");
}
void
test_codegen_field_on_none_call_faults(void)
{
    assert_codegen("field_on_none_call_faults");
}
void
test_codegen_sleep_then_return(void)
{
    assert_codegen("sleep_then_return");
}
void
test_codegen_two_sleeps_accumulate(void)
{
    assert_codegen("two_sleeps_accumulate");
}
/* Nine top-level sleeps -> ten async states: exceeded the old 8-state macro
 * step (and, before that, was boxed outright). The directly emitted resume
 * dispatch has no step at all; this pins that a tall dispatch lowers native +
 * parity. */
void
test_codegen_many_async_states(void)
{
    assert_codegen("many_async_states");
}
/* A body-less decl (imported math.sqrt, a `@native` row) merged alongside a
 * >8-state task: any program scan that walks task bodies must skip it
 * (b == NULL), not segfault on it — pinned when the high-state include scan
 * did exactly that; kept because the shape (body-less binding + tall
 * dispatch in one program) stays worth covering. Loaded (the import needs the
 * real loader); math needs no libffi, so it is not FFI-gated. */
void
test_codegen_extern_and_many_states(void)
{
    assert_codegen_loaded_pure("extern_and_many_states");
}
void
test_codegen_sleep_preserves_locals(void)
{
    assert_codegen("sleep_preserves_locals");
}
void
test_codegen_sleep_zero_duration(void)
{
    assert_codegen("sleep_zero_duration");
}
void
test_codegen_native_for_loopvar_after_loop(void)
{
    assert_codegen("native_for_loopvar_after_loop");
}
void
test_codegen_native_float_arith(void)
{
    assert_codegen("native_float_arith");
}
void
test_codegen_native_bool_compare(void)
{
    assert_codegen("native_bool_compare");
}
void
test_codegen_native_mixed_int_float(void)
{
    assert_codegen("native_mixed_int_float");
}
void
test_codegen_native_float_helper(void)
{
    assert_codegen("native_float_helper");
}

/* Source `#` comments fold into the generated C as `/` * … *`/` comments. */
void
test_codegen_folds_comments(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "# a leading note\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    x: int = 1  # a trailing note\n"
                      "    return x\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag));
    velo_close_memstream(mem, &buf, &len);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "/* a leading note */"), buf);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "/* a trailing note */"), buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* A struct's docstring becomes the C comment above the struct it describes —
 * the generated C is what a reader of the C sees, so what the author wrote
 * about the type has to survive into it. A multi-line `"""…"""` is REFLOWED to
 * the C block-comment shape (dedented, one ` * ` per line) rather than pasted
 * in, so the result reads as though it had been written there by hand. */
void
test_codegen_struct_docstring_becomes_a_comment(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "struct Point:\n"
                      "    \"\"\"A point in the plane.\n"
                      "\n"
                      "    Cartesian, and immutable by convention.\n"
                      "    \"\"\"\n"
                      "    x: int\n"
                      "    y: int\n"
                      "\n"
                      "struct Bare:\n" /* no docstring: none is required */
                      "    w: int\n"
                      "\n"
                      "task main() -> int:\n"
                      "    \"\"\"Entry.\"\"\"\n"
                      "    p: Point = Point(3, 4)\n"
                      "    b: Bare = Bare(5)\n"
                      "    return p.x + p.y + b.w\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag));
    velo_close_memstream(mem, &buf, &len);

    /* Reflowed, and sitting immediately above the struct it documents. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "/* A point in the plane.\n"
                                             " *\n"
                                             " * Cartesian, and immutable by "
                                             "convention.\n"
                                             " */\n"
                                             "struct velo_user_Point {"),
                                 buf);
    /* The undocumented struct gets no comment — a docstring is fully optional.
     */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "\nstruct velo_user_Bare {"), buf);
    /* A single-line docstring stays a single-line comment. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "/* Entry. */"), buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* Every documentable declaration's docstring reaches the generated C, not just
 * a task's and a struct's. Where the declaration HAS a C counterpart (an enum
 * is a C enum) the comment sits above it; where it has none — a `protocol`
 * (whose C surface is a group of dispatch helpers), a `type` sum and a `const`
 * (which lower to no C at all) — the comment is headed by a line naming the
 * declaration, so it cannot read as documenting whatever follows it. */
void
test_codegen_decl_docstrings_become_comments(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "enum Color:\n"
                      "    \"\"\"Color of a shape.\n"
                      "\n"
                      "    Three primaries, auto-numbered from 0.\n"
                      "    \"\"\"\n"
                      "    RED\n"
                      "    GREEN\n"
                      "\n"
                      "enum Bare:\n" /* no docstring: none is required */
                      "    ONE\n"
                      "\n"
                      "protocol Shape:\n"
                      "    \"\"\"Anything with an area.\"\"\"\n"
                      "    def area(self) -> int\n"
                      "\n"
                      "struct Square:\n"
                      "    side: int\n"
                      "    def area(self) -> int:\n"
                      "        \"\"\"Area of the square.\"\"\"\n"
                      "        return self.side * self.side\n"
                      "\n"
                      "struct Dot:\n"
                      "    def area(self) -> int:\n"
                      "        \"\"\"A dot has no area.\"\"\"\n"
                      "        return 0\n"
                      "\n"
                      "type Any2D = Square | Dot\n"
                      "    \"\"\"Anything the renderer can draw.\"\"\"\n"
                      "\n"
                      "const scale: int = 2\n"
                      "    \"\"\"How much bigger everything is drawn.\"\"\"\n"
                      "\n"
                      "task describe(s: Shape) -> int:\n"
                      "    \"\"\"Its area, through the protocol.\"\"\"\n"
                      "    return s.area()\n"
                      "\n"
                      "task main() -> int:\n"
                      "    \"\"\"Entry.\"\"\"\n"
                      "    c: Color = Color.RED\n"
                      "    b: Bare = Bare.ONE\n"
                      "    a: Any2D = Square(3)\n"
                      "    return describe(Square(3)) * scale + int(c) + "
                      "int(b) + int(a == a)\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t diag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, mem, &diag));
    velo_close_memstream(mem, &buf, &len);

    /* An enum has a C enum to sit above — reflowed, and immediately above it.
     */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf,
                                        "/* Color of a shape.\n"
                                        " *\n"
                                        " * Three primaries, auto-numbered "
                                        "from 0.\n"
                                        " */\n"
                                        "enum velo_user_Color {"),
                                 buf);
    /* The undocumented enum gets no comment — a docstring is fully optional. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "\nenum velo_user_Bare {"), buf);
    /* The three with no C declaration of their own are LABELLED, and the label
     * names the declaration the docstring belongs to. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "/* protocol Shape (the dispatch helpers below are its C "
                    "surface)\n"
                    " *\n"
                    " * Anything with an area.\n"
                    " */\n"),
        buf);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "/* type Any2D (a compile-time type: no C declaration)\n"
                    " *\n"
                    " * Anything the renderer can draw.\n"
                    " */\n"),
        buf);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(buf, "/* const scale (a compile-time value, folded into each "
                    "use)\n"
                    " *\n"
                    " * How much bigger everything is drawn.\n"
                    " */\n"),
        buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* gitea #595: an empty literal arm joins to the other arm's element type
 * (absolute text: both backends render through the joined type). */
void
test_codegen_cond_expr_empty_arm_joins(void)
{
    assert_codegen_out("cond_expr_empty_arm_joins", "[1]\n"
                                                    "[2]\n"
                                                    "[] 0\n"
                                                    "[[1], [2]]\n"
                                                    "[[], [3]]\n");
}

/* gitea #601 / #684: an empty container inside a join takes the JOIN's type and
 * lowers natively; each result is mutated after the join. Absolute text. */
void
test_codegen_empty_container_join_native(void)
{
    assert_codegen_out("empty_container_join_native",
                       "{\"z\": 5}\n"
                       "{\"q\": 1, \"y\": 2}\n"
                       "{1: [\"w\"], 2: [\"v\"]}\n"
                       "{1: [\"z\", \"w\"]}\n"
                       "[{\"m\": 1.5}, {\"k\": 2.5}, {\"n\": 0.25}]\n"
                       "[{1: [\"a\"]}, {2: [\"b\"]}]\n"
                       "[[3], [4]]\n"
                       "[[2], [3]]\n");
}

/* gitea #687: a nested element store `l[0]["m"] = v` lowers natively and
 * mutates the inner container in place (read back through the outer container
 * and through a pre-store alias); the faults carry the VM's text. */
void
test_codegen_nested_elem_assign_native(void)
{
    assert_codegen_out("nested_elem_assign_native",
                       "1.5 1.5 0.25\n"
                       "2.5 2.5 1.5\n"
                       "7 7 7\n"
                       "[[1, -3], [9, 14]] [9, 14]\n"
                       "6 6 6\n"
                       "7 7 1\n"
                       "60 60 [[[101, 2, 3], [4, 5, 60]]]\n"
                       "7 7 1\n");
    assert_fault_position_after("nested_elem_assign_fault_list",
                                "[\"m\"] = f(2)", "f 1\nf 2\n");
    assert_fault_position_msg("nested_elem_assign_fault_deep", "[1] = 7",
                              "index out of range");
    assert_fault_position_after("nested_elem_read_fault_deep", "print(l[5][0])",
                                "2\n");
    assert_fault_position_msg("nested_elem_assign_fault_key", "[\"zz\"] += 2.0",
                              "key not found");
    assert_fault_position_msg("nested_elem_assign_fault_inner_index", "[5] = 2",
                              "list index out of range");
    /* #687 follow-up: the struct-keyed dict getters behind a faulted read. */
    assert_fault_position_after("nested_keyed_read_fault",
                                "print(xs[5][P687k(1, 2)])", "3\n");
    assert_fault_position_after("nested_keyed_get_fault",
                                "print(xs[5].get(P687g(1, 2), 9))", "3\n");
    assert_fault_position_after("nested_keyed_store_fault",
                                "[P687s(1, 2)] += 1\n    print(\"unreached",
                                "4\n");
}

void
test_codegen_scalar_cond_under_float_join_native(void)
{
    assert_codegen_out("scalar_cond_under_float_join_native",
                       "[1, 2.5] {\"a\": 1, \"b\": 2.5} 1\n");
}

void
test_codegen_empty_container_tuple_join_native(void)
{
    assert_codegen_out(
        "empty_container_tuple_join_native",
        "[[\"a\", \"b\"], 2] [[\"c\"], 1] [[1, [\"r\"]], [2, [\"q\"]]]\n");
}

void
test_codegen_tuple_list_position_local_native(void)
{
    assert_codegen_out("tuple_list_position_local_native",
                       "[[\"a\", \"b\"], 5] [\"a\", \"b\"] 5 2\n"
                       "[\"a\", \"b\", \"c\"] 5 3\n"
                       "five [\"a\", \"b\", \"c\"]\n"
                       "[[[1, 1], \"p\"], [[1], \"q\"]]\n");
}

void
test_codegen_tuple_list_position_param_return_native(void)
{
    assert_codegen_out("tuple_list_position_param_return_native",
                       "[[\"0\", \"1\", \"2\", \"g\"], 3] 7\n");
}

void
test_codegen_tuple_list_position_in_containers_native(void)
{
    assert_codegen_out("tuple_list_position_in_containers_native",
                       "[[[\"a\"], 1], [[\"z\"], 2]] 2\n"
                       "{\"x\": [[1, 2, 3], \"y\"]} {3: [{1, 2, 7}, 0.5]} "
                       "[{\"k\": 1, \"j\": 2}, [True]]\n");
}

void
test_codegen_tuple_list_position_struct_field_native(void)
{
    assert_codegen_out("tuple_list_position_struct_field_native",
                       "3 [[1, 2, 99], \"h\"]\n");
}

void
test_codegen_tuple_list_position_spawn_await_native(void)
{
    assert_codegen_out("tuple_list_position_spawn_await_native",
                       "[[7, 8], 8] [7] 2\n");
}

void
test_codegen_tuple_list_position_chan_native(void)
{
    assert_codegen_out("tuple_list_position_chan_native", "[[4, 5], \"s\"]\n");
}

void
test_codegen_tuple_list_position_capture_one_copy_native(void)
{
    assert_codegen_out("tuple_list_position_capture_one_copy_native",
                       "0 [1]\n");
}

void
test_codegen_tuple_list_position_eq_native(void)
{
    assert_codegen_out("tuple_list_position_eq_native", "True True False\n"
                                                        "True\n"
                                                        "True False\n"
                                                        "True False\n"
                                                        "True False\n");
}

void
test_codegen_tuple_container_position_shapes_native(void)
{
    assert_codegen_out("tuple_container_position_shapes_native",
                       "[[1], 1] [[\"1\"], 1] [[True, False], Color.GREEN] "
                       "[[Color.RED], [1.5, -0]]\n"
                       "[[\"boxed\"], 3]\n"
                       "[[\"k\"], 3]\n"
                       "[[0, 0], 0]\n"
                       "[[1, 1], 1]\n"
                       "[[2, 2], 2]\n"
                       "[[[4], 4], \"n\"] [4]\n"
                       "[{\"a\": [1, 5], \"b\": []}, 2]\n");
}

void
test_codegen_tuple_nested_container_position_crossing_native(void)
{
    assert_codegen_out(
        "tuple_nested_container_position_crossing_native",
        "3 1 [[[5, 6, 9, 8], [3], [5, 6, 9, 8]], 44] [[5, 6], [3], [5, 6]] "
        "[5, 6] 4 3\n"
        "[5, 6, 9, 8, 1] 5 5\n");
}

/* gitea #791: a lambda capturing a bare nested container crosses a spawn. */
void
test_codegen_capture_nested_container_crossing_native(void)
{
    assert_codegen_out("capture_nested_container_crossing_native",
                       "306407\n2 2\n");
}

void
test_codegen_tuple_nested_container_position_chan_deep_native(void)
{
    assert_codegen_out(
        "tuple_nested_container_position_chan_deep_native",
        "[{\"k\": [\"a\", \"b\"], \"j\": []}, 4]\n"
        "[{1: {\"x\": [\"p\", \"added\"]}, 2: {\"y\": [\"q\", \"r\"]}}, "
        "\"s!\"] {1: {\"x\": [\"p\"]}, 2: {\"y\": [\"q\", \"r\"]}}\n"
        "11 2 2\n");
}

void
test_codegen_tuple_nested_container_position_eq_native(void)
{
    assert_codegen_out("tuple_nested_container_position_eq_native",
                       "True False True\n"
                       "True False\n"
                       "True False\n"
                       "True True\n"
                       "True True False\n");
}

void
test_codegen_tuple_str_valued_dict_position_native(void)
{
    assert_codegen_out("tuple_str_valued_dict_position_native",
                       "[{\"a\": \"x\"}, 1] [{\"k\": {\"a\": \"b\"}}, 2]\n");
}

void
test_codegen_tuple_str_valued_dict_position_crossing_declines(void)
{
    assert_codegen_declines("tuple_str_valued_dict_position_crossing_declines",
                            21);
}

/* gitea #790 slice 1: a tuple container position whose ELEMENTS are structs /
 * tuples lowers IN-TASK; its crossing, its deep copy and a generic-struct
 * element decline (the VM answers). ABSOLUTE rows. */
void
test_codegen_tuple_struct_tuple_elem_container_position_native(void)
{
    assert_codegen_out("tuple_struct_tuple_elem_container_position_native",
                       "4\n2\n1\n1.5\n7\nw\n[2, \"b\"]\n"
                       "[[[1, \"a\"], [2, \"b\"]], 9]\n[\"p\", True]\n"
                       "[{1: [2, \"c\"]}, \"x\"]\n[[#P, #P], 1]\n4\n2\n");
}

void
test_codegen_tuple_struct_elem_position_shared_not_copied(void)
{
    assert_codegen_out("tuple_struct_elem_position_shared_not_copied",
                       "9\n2\n");
}

void
test_codegen_tuple_struct_elem_position_crossing_declines(void)
{
    assert_codegen_declines("tuple_struct_elem_position_crossing_declines", 6);
    assert_codegen_declines("tuple_tuple_elem_position_crossing_declines", 6);
    assert_codegen_declines("tuple_struct_elem_position_deepcopy_declines", 19);
    assert_codegen_declines("tuple_generic_struct_elem_position_declines", 3);
}

void
test_codegen_tuple_aliased_list_positions_crossing_native(void)
{
    assert_codegen_out("tuple_aliased_list_positions_crossing_native",
                       "2 333 133 1 2 2\n");
}

void
test_codegen_tuple_struct_and_list_positions_crossing_declines(void)
{
    assert_codegen_declines("tuple_struct_and_list_positions_crossing_declines",
                            2);
}

void
test_codegen_tuple_list_position_async_loop_native(void)
{
    assert_codegen_out(
        "tuple_list_position_async_loop_native",
        "[[0, 10, 20, 30], \"3\"] [[[0], \"0\"], [[0, 10], \"1\"], [[0, 10, "
        "20], \"2\"], [[0, 10, 20, 30], \"3\"]]\n"
        "4\n"
        "[[2, 2], 2]\n");
}

void
test_codegen_tuple_list_position_oob_index_faults(void)
{
    assert_codegen_out("tuple_list_position_oob_index_faults", "before\n");
}

void
test_codegen_tuple_set_position_missing_key_faults(void)
{
    assert_codegen_out("tuple_set_position_missing_key_faults", "before\n");
}

void
test_codegen_tuple_nested_list_position_oob_faults(void)
{
    assert_codegen_out("tuple_nested_list_position_oob_faults", "before\n");
}

void
test_codegen_set_join_with_bare_set_native(void)
{
    assert_codegen_out("set_join_with_bare_set_native",
                       "1 1 2 1\n"
                       "{7} {8} {1, 9} {\"s\"}\n"
                       "{4}\n");
}

/* gitea #596: `@derive[str]` on a char (and Array[U8]) field renders, both
 * backends -- absolute text. */
void
test_codegen_derive_str_char_field(void)
{
    assert_codegen_out("derive_str_char_field",
                       "Glyph(\303\251, 3, hi)\n"
                       "[Glyph(\303\251, 3, hi)] \303\251\n");
}

/* gitea #597: a `-> char` task returning a non-ASCII char local, both
 * backends -- absolute text. */
void
test_codegen_char_return_local(void)
{
    assert_codegen_out("char_return_local", "\303\251 233 <\303\251>\n");
}

/* gitea #598: str(None) / f"{None}" / str(<None-typed call>) lower and
 * render "None", both backends -- absolute text. */
void
test_codegen_str_none(void)
{
    assert_codegen_out("str_none", "None\n"
                                   "None|None\n"
                                   "side\n"
                                   "side\n"
                                   "None 4 <None>\n");
}

/* gitea #594 (DEC-547-2): a 65-deep nested literal renders in full, both
 * backends -- the VM used to stop at depth 64 with `...`. Absolute text. */
void
test_codegen_render_depth_65(void)
{
    /* 65 opening brackets, the two elements, 65 closing brackets. */
    assert_codegen_out(
        "render_depth_65",
        "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["
        "1, 2"
        "]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]"
        "\n1\n");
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
    RUN_TEST(test_codegen_rejects_bare_list);
    RUN_TEST(test_codegen_extern_out_params);
    RUN_TEST(test_codegen_list_str_eq_membership);
    RUN_TEST(test_codegen_eq_in_by_static_kind);
    RUN_TEST(test_codegen_keyed_bool_keys_static_kind);
    RUN_TEST(test_codegen_cond_expr);
    RUN_TEST(test_codegen_declines_local_rebound_at_other_type);
    RUN_TEST(test_codegen_rebinding_params_tagged_and_captures);
    RUN_TEST(test_codegen_rebinding_in_domain_blocks);
    RUN_TEST(test_codegen_select_arm_body_local);
    RUN_TEST(test_codegen_sizeof);
    RUN_TEST(test_codegen_sizeof_static_assert);
    RUN_TEST(test_codegen_abi_prefix_renames_the_user_namespace);
    RUN_TEST(test_codegen_latches_scope_to_emitted_bodies);
    RUN_TEST(test_codegen_sizeof_cross_module);
    RUN_TEST(test_codegen_spawn_import_alias);
    RUN_TEST(test_codegen_spawn_priority_override);
    RUN_TEST(test_codegen_align_struct);
    RUN_TEST(test_codegen_str_dict_of_structs_crossing_carries_hashes);
    RUN_TEST(test_codegen_empty_set_literal);
    RUN_TEST(test_codegen_extern_angle_include);
    RUN_TEST(test_codegen_set_str_ops);
    RUN_TEST(test_codegen_set_str_render);
    RUN_TEST(test_codegen_set_from_list_native);
    RUN_TEST(test_codegen_set_from_list_fault_arg);
    RUN_TEST(test_codegen_set_scalar_element_kinds);
    RUN_TEST(test_codegen_set_generic_both_instantiations);
    RUN_TEST(test_codegen_set_bool_now_lowers);
    RUN_TEST(test_codegen_str_comprehensions);
    RUN_TEST(test_codegen_comprehension_iterables);
    RUN_TEST(test_codegen_inline_comprehension_positions);
    RUN_TEST(test_codegen_select_capture_needs_int_future);
    RUN_TEST(test_codegen_select_scalar_str_case);
    RUN_TEST(test_codegen_rejects_nonscalar_main);
    RUN_TEST(test_codegen_enum_main);
    RUN_TEST(test_codegen_rejects_no_main);
    RUN_TEST(test_codegen_arithmetic);
    RUN_TEST(test_codegen_numeric_range_edges);
    RUN_TEST(test_codegen_numeric_abs_and_slice_edges);
    RUN_TEST(test_codegen_nested_call_depth);
    RUN_TEST(test_codegen_flat_chains);
    RUN_TEST(test_codegen_retype_restore);
    RUN_TEST(test_codegen_retype_gen);
    RUN_TEST(test_codegen_retype_sum);
    RUN_TEST(test_codegen_retype_frame);
    RUN_TEST(test_codegen_aug_rebind);
    RUN_TEST(test_codegen_while_true_break_arms_bind);
    RUN_TEST(test_codegen_elem_site_kind);
    RUN_TEST(test_codegen_comprehension_scope);
    RUN_TEST(test_codegen_numeric_minmax_shift_wrap);
    RUN_TEST(test_codegen_numeric_wrap_runtime);
    RUN_TEST(test_codegen_compound_read_first);
    RUN_TEST(test_codegen_augmented_ops);
    RUN_TEST(test_codegen_join_names_child);
    RUN_TEST(test_codegen_join_sync_call_spawn_line);
    RUN_TEST(test_codegen_numeric_bool_int_compare);
    RUN_TEST(test_codegen_numeric_float_to_int_in_range);
    RUN_TEST(test_codegen_numeric_float_to_int_faults);
    RUN_TEST(test_codegen_numeric_math_floor_ceil_faults);
    RUN_TEST(test_codegen_stdlib_math_rows);
    RUN_TEST(test_codegen_stdlib_math_float_args_hoisted);
    RUN_TEST(test_codegen_floor_and_mod);
    RUN_TEST(test_codegen_true_division);
    RUN_TEST(test_codegen_power);
    RUN_TEST(test_codegen_bitwise);
    RUN_TEST(test_codegen_comparison);
    RUN_TEST(test_codegen_int_exact_compare);
    RUN_TEST(test_codegen_widen);
    RUN_TEST(test_codegen_equality);
    RUN_TEST(test_codegen_unary);
    RUN_TEST(test_codegen_negate_bool);
    RUN_TEST(test_codegen_while_sum);
    RUN_TEST(test_codegen_if_elif_else);
    RUN_TEST(test_codegen_division_by_zero);
    RUN_TEST(test_codegen_while_body_error_terminates);
    RUN_TEST(test_codegen_call_simple);
    RUN_TEST(test_codegen_recursion);
    RUN_TEST(test_codegen_native_call_arg_order);
    RUN_TEST(test_codegen_native_ctor_arg_order);
    RUN_TEST(test_codegen_native_str_struct_once);
    RUN_TEST(test_codegen_native_method_arg_order);
    RUN_TEST(test_codegen_native_vararg_arg_order);
    RUN_TEST(test_codegen_native_kwarg_arg_order);
    RUN_TEST(test_codegen_native_eval_order_ctor_default_all);
    RUN_TEST(test_codegen_native_eval_order_ctor_default_mixed);
    RUN_TEST(test_codegen_native_eval_order_fstring_holes);
    RUN_TEST(test_codegen_native_eval_order_binary_arith);
    RUN_TEST(test_codegen_native_eval_order_binary_cmp);
    RUN_TEST(test_codegen_native_eval_order_unary_in_binop);
    RUN_TEST(test_codegen_native_eval_order_binary_pow_float);
    RUN_TEST(test_codegen_native_eval_order_in_operator);
    RUN_TEST(test_codegen_native_eval_order_list_literal);
    RUN_TEST(test_codegen_native_eval_order_tuple_literal);
    RUN_TEST(test_codegen_native_eval_order_set_literal);
    RUN_TEST(test_codegen_native_eval_order_dict_literal);
    RUN_TEST(test_codegen_native_eval_order_set_struct_literal);
    RUN_TEST(test_codegen_native_eval_order_dict_struct_literal);
    RUN_TEST(test_codegen_native_eval_order_index_nested);
    RUN_TEST(test_codegen_native_eval_order_tensor_scalar_broadcast);
    RUN_TEST(test_codegen_native_eval_order_else_stmt_temp_brace);
    RUN_TEST(test_codegen_native_eval_order_and_or_short_circuit);
    RUN_TEST(test_codegen_native_eval_order_slice_list);
    RUN_TEST(test_codegen_native_eval_order_slice_string);
    RUN_TEST(test_codegen_native_eval_order_slice_omitted_start);
    RUN_TEST(test_codegen_native_eval_order_slice_omitted_stop);
    RUN_TEST(test_codegen_native_eval_order_slice_omitted_start_stop);
    RUN_TEST(test_codegen_native_eval_order_slice_effectful_base);
    RUN_TEST(test_codegen_native_eval_order_builtin_split);
    RUN_TEST(test_codegen_native_eval_order_builtin_replace);
    RUN_TEST(test_codegen_native_eval_order_builtin_dict_get);
    RUN_TEST(test_codegen_native_dict_get_int_default_float_missing);
    RUN_TEST(test_codegen_native_eval_order_builtin_append);
    RUN_TEST(test_codegen_native_eval_order_builtin_set_add);
    RUN_TEST(test_codegen_native_eval_order_builtin_set_remove);
    RUN_TEST(test_codegen_native_eval_order_builtin_range);
    RUN_TEST(test_codegen_native_eval_order_builtin_min_max);
    RUN_TEST(test_codegen_native_eval_order_builtin_open);
    RUN_TEST(test_codegen_native_eval_order_builtin_write);
    RUN_TEST(test_codegen_native_eval_order_builtin_chan_send);
    RUN_TEST(test_codegen_native_eval_order_builtin_socket);
    RUN_TEST(test_codegen_native_eval_order_builtin_tensor_array_new);
    RUN_TEST(test_codegen_native_eval_order_builtin_tensor_matmul);
    RUN_TEST(test_codegen_native_eval_order_builtin_tensor_axis_reduce);
    RUN_TEST(test_codegen_native_eval_order_builtin_tensor_reshape);
    RUN_TEST(test_codegen_native_eval_order_builtin_format);
    RUN_TEST(test_codegen_native_eval_order_dict_comp_insert);
    RUN_TEST(test_codegen_native_eval_order_dict_index_assign);
    RUN_TEST(test_codegen_native_eval_order_async_if_head);
    RUN_TEST(test_codegen_native_eval_order_async_elif_head);
    RUN_TEST(test_codegen_native_eval_order_async_while_head);
    RUN_TEST(test_codegen_native_eval_order_async_match_head);
    RUN_TEST(test_codegen_native_eval_order_async_domain_return);
    RUN_TEST(test_codegen_native_eval_order_async_range_bounds);
    RUN_TEST(test_codegen_native_eval_order_gen_step_head);
    RUN_TEST(test_codegen_native_eval_order_lambda_body);
    RUN_TEST(test_codegen_native_struct_index_projection);
    RUN_TEST(test_codegen_native_struct_index_unpack);
    RUN_TEST(test_codegen_native_struct_index_for_unpack);
    RUN_TEST(test_codegen_native_struct_index_generic);
    RUN_TEST(test_codegen_native_struct_index_defaulted);
    RUN_TEST(test_codegen_native_struct_index_getitem_precedence);
    RUN_TEST(test_codegen_struct_index_ok_16);
    RUN_TEST(test_codegen_for_range_sum);
    RUN_TEST(test_codegen_for_range_start_stop_step);
    RUN_TEST(test_codegen_for_range_negative_step);
    RUN_TEST(test_codegen_range_zero_step_faults);
    RUN_TEST(test_codegen_range_descending_empty);
    RUN_TEST(test_codegen_range_computed_step);
    RUN_TEST(test_codegen_range_negative_step_nonmultiple);
    RUN_TEST(test_codegen_range_start_equals_stop);
    RUN_TEST(test_codegen_for_nested);
    RUN_TEST(test_codegen_for_calls_task);
    RUN_TEST(test_codegen_recursion_error_terminates);
    RUN_TEST(test_codegen_branch_local_visible_after);
    RUN_TEST(test_codegen_for_temp_name_collision);
    RUN_TEST(test_codegen_generic_struct_suffix_no_forge);
    RUN_TEST(test_codegen_unused_generic_struct_with_methods);
    RUN_TEST(test_codegen_or_returns_operand);
    RUN_TEST(test_codegen_and_returns_operand);
    RUN_TEST(test_codegen_and_short_circuits_error);
    RUN_TEST(test_codegen_or_short_circuits_error);
    RUN_TEST(test_codegen_chain_value);
    RUN_TEST(test_codegen_chain_short_circuit);
    RUN_TEST(test_codegen_nested_and_or);
    RUN_TEST(test_codegen_while_and_condition);
    RUN_TEST(test_codegen_chain_four_operands);
    RUN_TEST(test_codegen_sc_reorder_with_call);
    RUN_TEST(test_codegen_compound_assign_short_circuit);
    RUN_TEST(test_codegen_not_of_and);
    RUN_TEST(test_codegen_and_in_chain_operand);
    RUN_TEST(test_codegen_chain_mixed_float);
    RUN_TEST(test_codegen_chain_gt_descending);
    RUN_TEST(test_codegen_chain_in_tuple_middle);
    RUN_TEST(test_codegen_chain_false_middle);
    RUN_TEST(test_codegen_list_sum_len_index);
    RUN_TEST(test_codegen_list_index_negative);
    RUN_TEST(test_codegen_list_index_out_of_range);
    RUN_TEST(test_codegen_list_element_expressions);
    RUN_TEST(test_codegen_nested_list_index);
    RUN_TEST(test_codegen_for_over_list_squares);
    RUN_TEST(test_codegen_len_shadowed_by_user_task);
    RUN_TEST(test_codegen_string_ops);
    RUN_TEST(test_codegen_string_equality);
    RUN_TEST(test_codegen_string_escapes);
    RUN_TEST(test_codegen_native_list_str);
    RUN_TEST(test_codegen_rstring);
    RUN_TEST(test_codegen_string_index_char);
    RUN_TEST(test_codegen_string_concat_negative_index);
    RUN_TEST(test_codegen_dict_build_index_len);
    RUN_TEST(test_codegen_dict_ii_literal_dup_key);
    RUN_TEST(test_codegen_dict_string_keys);
    RUN_TEST(test_codegen_dict_key_not_found);
    RUN_TEST(test_codegen_set_dedup_len);
    RUN_TEST(test_codegen_set_iter_sum);
    RUN_TEST(test_codegen_dict_ii_iter);
    RUN_TEST(test_codegen_string_iter_chars);
    RUN_TEST(test_codegen_string_iter_to_int);
    RUN_TEST(test_codegen_dict_of_lists);
    RUN_TEST(test_codegen_dict_si_of_lists_literal);
    RUN_TEST(test_codegen_dict_of_strings_literal);
    RUN_TEST(test_codegen_struct_build_and_read);
    RUN_TEST(test_codegen_struct_field_write);
    RUN_TEST(test_codegen_struct_nested);
    RUN_TEST(test_codegen_struct_in_list);
    RUN_TEST(test_codegen_struct_in_list_nested_field);
    RUN_TEST(test_codegen_struct_passed_to_task);
    RUN_TEST(test_codegen_method_read);
    RUN_TEST(test_codegen_method_mutate_and_chain);
    RUN_TEST(test_codegen_method_on_index_receiver);
    RUN_TEST(test_codegen_method_on_field_receiver);
    RUN_TEST(test_codegen_method_on_constructed_receiver);
    RUN_TEST(test_codegen_method_on_call_result);
    RUN_TEST(test_codegen_field_on_call_result);
    RUN_TEST(test_codegen_field_on_method_result);
    RUN_TEST(test_codegen_field_on_constructor);
    RUN_TEST(test_codegen_field_on_call_nested);
    RUN_TEST(test_codegen_field_on_call_mixed_types);
    RUN_TEST(test_codegen_field_on_generic_call_result);
    RUN_TEST(test_codegen_field_on_none_call_faults);
    RUN_TEST(test_codegen_sleep_then_return);
    RUN_TEST(test_codegen_two_sleeps_accumulate);
    RUN_TEST(test_codegen_many_async_states);
    RUN_TEST(test_codegen_extern_and_many_states);
    RUN_TEST(test_codegen_sleep_preserves_locals);
    RUN_TEST(test_codegen_sleep_zero_duration);
    RUN_TEST(test_codegen_native_for_loopvar_after_loop);
    RUN_TEST(test_codegen_native_float_arith);
    RUN_TEST(test_codegen_native_bool_compare);
    RUN_TEST(test_codegen_native_mixed_int_float);
    RUN_TEST(test_codegen_native_float_helper);
    RUN_TEST(test_codegen_folds_comments);
    RUN_TEST(test_codegen_struct_docstring_becomes_a_comment);
    RUN_TEST(test_codegen_decl_docstrings_become_comments);
    RUN_TEST(test_codegen_dunder_set_literal);
    RUN_TEST(test_codegen_dunder_set_add);
    RUN_TEST(test_codegen_dunder_set_in);
    RUN_TEST(test_codegen_dunder_set_remove);
    RUN_TEST(test_codegen_dunder_set_remove_missing);
    RUN_TEST(test_codegen_dunder_eq_protocol_other_keyed);
    RUN_TEST(test_codegen_derive_eq_field_protocol_other);
    RUN_TEST(test_codegen_dunder_set_comprehension);
    RUN_TEST(test_codegen_dunder_set_growth);
    RUN_TEST(test_codegen_dunder_set_collisions);
    RUN_TEST(test_codegen_dunder_dict_set_get);
    RUN_TEST(test_codegen_dunder_dict_in_update);
    RUN_TEST(test_codegen_dunder_dict_comprehension_iter);
    RUN_TEST(test_codegen_dunder_set_spawn_await);
    RUN_TEST(test_codegen_dunder_set_send_recv);
    RUN_TEST(test_codegen_dunder_collide_across_resize);
    RUN_TEST(test_codegen_dunder_dict_update_missing);
    RUN_TEST(test_codegen_dunder_compare_and_render);
    RUN_TEST(test_codegen_keyed_gen_grows_yielded_set);
    RUN_TEST(test_codegen_keyed_int_set_dict_native);
    RUN_TEST(test_codegen_dict_value_slots);
    RUN_TEST(test_codegen_struct_slots);
    RUN_TEST(test_codegen_struct_memcpy_crossings);
    RUN_TEST(test_codegen_for_kv_value_async_frame);
    RUN_TEST(test_codegen_tuple_position_slots);
    RUN_TEST(test_codegen_list_slots);
    RUN_TEST(test_codegen_cond_expr_empty_arm_joins);
    RUN_TEST(test_codegen_empty_container_join_native);
    RUN_TEST(test_codegen_nested_elem_assign_native);
    RUN_TEST(test_codegen_scalar_cond_under_float_join_native);
    RUN_TEST(test_codegen_empty_container_tuple_join_native);
    RUN_TEST(test_codegen_tuple_list_position_local_native);
    RUN_TEST(test_codegen_tuple_list_position_param_return_native);
    RUN_TEST(test_codegen_tuple_list_position_in_containers_native);
    RUN_TEST(test_codegen_tuple_list_position_struct_field_native);
    RUN_TEST(test_codegen_tuple_list_position_spawn_await_native);
    RUN_TEST(test_codegen_tuple_list_position_chan_native);
    RUN_TEST(test_codegen_tuple_list_position_capture_one_copy_native);
    RUN_TEST(test_codegen_tuple_list_position_eq_native);
    RUN_TEST(test_codegen_tuple_container_position_shapes_native);
    RUN_TEST(test_codegen_tuple_nested_container_position_crossing_native);
    RUN_TEST(test_codegen_capture_nested_container_crossing_native);
    RUN_TEST(test_codegen_tuple_nested_container_position_chan_deep_native);
    RUN_TEST(test_codegen_tuple_nested_container_position_eq_native);
    RUN_TEST(test_codegen_tuple_str_valued_dict_position_native);
    RUN_TEST(test_codegen_tuple_str_valued_dict_position_crossing_declines);
    RUN_TEST(test_codegen_tuple_struct_tuple_elem_container_position_native);
    RUN_TEST(test_codegen_tuple_struct_elem_position_shared_not_copied);
    RUN_TEST(test_codegen_tuple_struct_elem_position_crossing_declines);
    RUN_TEST(test_codegen_tuple_aliased_list_positions_crossing_native);
    RUN_TEST(test_codegen_tuple_struct_and_list_positions_crossing_declines);
    RUN_TEST(test_codegen_tuple_list_position_async_loop_native);
    RUN_TEST(test_codegen_tuple_list_position_oob_index_faults);
    RUN_TEST(test_codegen_tuple_set_position_missing_key_faults);
    RUN_TEST(test_codegen_tuple_nested_list_position_oob_faults);
    RUN_TEST(test_codegen_set_join_with_bare_set_native);
    RUN_TEST(test_codegen_derive_str_char_field);
    RUN_TEST(test_codegen_char_return_local);
    RUN_TEST(test_codegen_str_none);
    RUN_TEST(test_codegen_render_depth_65);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
