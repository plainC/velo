/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_typecheck_flow_merges.c
 * @brief Unit tests for the domain.velo static type checker (typecheck.h):
 * definite assignment, branch and loop merges, rebinding and poison.
 *
 * One of the test_lang_typecheck_* binaries: the cases live in
 * tests/lang_cases/typecheck/flow_merges.velo, the shared helpers in
 * lang_typecheck_harness.c.
 */

#include <stdlib.h>
#include <string.h>

#include "velo/lang/diag.h"
#include "velo/lang/lexer.h"
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"

#include "lang_typecheck_harness.h"
#include "test_velo_case.h" /* velo_case: a tests/lang_cases case */
#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* Misfit-#6 commit B: the fallible-chars decidability + join typing. */
static void
test_tc_chars_join(void)
{
    /* An invalid-UTF-8 LITERAL receiver is a compile error (the literal-
     * decidability rule). INLINE source, not a .velo fixture: the raw lone
     * lead byte (0xC8) needed to trip it would break the velofmt
     * lexer-parity sweep of the fixture corpus. */
    static const char *bad_src = "\"\"\"m\"\"\"\n"
                                 "task main() -> int:\n"
                                 "    \"\"\"d\"\"\"\n"
                                 "    cs = \"a\xC8\".chars()\n"
                                 "    return len(cs)\n";
    velo_token_list_t btoks;
    velo_ast_node_t *bprog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(bad_src, strlen(bad_src), &btoks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&btoks, &bprog, NULL));
    velo_lang_typeinfo_t *btypes = NULL;
    velo_lang_eval_diag_t bdiag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          velo_lang_typecheck_types(bprog, &bdiag, &btypes));
    TEST_ASSERT_NOT_NULL(strstr(bdiag.msg, "can never decode"));
    velo_lang_typeinfo_free(btypes);
    velo_ast_free(bprog);
    velo_token_list_destroy(&btoks);
    /* join joins List[str] only; the message names the char bridge. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "join_wrong_elem", "joins a List[str]"));
}

void
test_tc_control_flow_ok(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "control_flow_ok"));
}

void
test_tc_error_element_type_flows_to_use(void)
{
    /* Indexing a List[str] yields str, so str + int is a type error (str is
     * genuinely non-numeric — unlike bool, which is int). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_element_type_flows_to_use_1"));
    /* The loop var of a List[str] is str, so `t += v` is int += str. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "error_element_type_flows_to_use_2"));
}

/* Mutually-exclusive paths that leave one name at DIFFERENT types poison it:
 * a use errors (this used to record the last-checked arm's type and CRASH the
 * VM dereferencing the other arm's value through it — found by a probe); a
 * fresh binding un-poisons; branch-LOCAL divergence stays legal, as does a
 * same-type merge. The comparator is the monomorphization identity, so a
 * generic-instantiation divergence (Box[int] vs Box[str]) poisons too. */
static void
test_tc_branch_rebind_poison(void)
{
    /* Use after divergent if/else rebinding: error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    c: bool = True\n"
                             "    if c:\n"
                             "        mut x: int = 1\n"
                             "    else:\n"
                             "        mut x: str = \"a\"\n"
                             "    print(x)\n"
                             "    return 0\n"));
    /* Branch-LOCAL use of divergent bindings: fine. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc("task main() -> int:\n"
                                           "    \"\"\"d\"\"\"\n"
                                           "    c: bool = True\n"
                                           "    if c:\n"
                                           "        mut x: int = 1\n"
                                           "        print(x)\n"
                                           "    else:\n"
                                           "        mut x: str = \"a\"\n"
                                           "        print(x)\n"
                                           "    return 0\n"));
    /* Same type on both paths: fine. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc("task main() -> int:\n"
                                           "    \"\"\"d\"\"\"\n"
                                           "    c: bool = True\n"
                                           "    if c:\n"
                                           "        mut x: int = 1\n"
                                           "    else:\n"
                                           "        mut x: int = 2\n"
                                           "    print(x)\n"
                                           "    return 0\n"));
    /* A fresh binding after the divergence un-poisons. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc("task main() -> int:\n"
                                           "    \"\"\"d\"\"\"\n"
                                           "    c: bool = True\n"
                                           "    if c:\n"
                                           "        mut x: int = 1\n"
                                           "    else:\n"
                                           "        mut x: str = \"a\"\n"
                                           "    mut x: int = 9\n"
                                           "    print(x)\n"
                                           "    return 0\n"));
    /* A while body that retypes an entry local, used after: error (the body
     * may run zero times). Re-bound after the loop: fine. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    mut s: int = 1\n"
                             "    mut k: int = 0\n"
                             "    while k < 2:\n"
                             "        mut s: str = \"in\"\n"
                             "        k += 1\n"
                             "    print(s)\n"
                             "    return 0\n"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc("task main() -> int:\n"
                                           "    \"\"\"d\"\"\"\n"
                                           "    mut k: int = 0\n"
                                           "    while k < 2:\n"
                                           "        s: str = \"in\"\n"
                                           "        print(s)\n"
                                           "        k += 1\n"
                                           "    mut s: int = 9\n"
                                           "    print(s)\n"
                                           "    return 0\n"));
    /* A for loop var shadowing an entry local of another type, used after:
     * error (zero iterations leave the entry value). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc("task main() -> int:\n"
                                                   "    \"\"\"d\"\"\"\n"
                                                   "    mut i: str = \"x\"\n"
                                                   "    for i in range(3):\n"
                                                   "        pass\n"
                                                   "    print(i)\n"
                                                   "    return 0\n"));
    /* A binding introduced in only ONE arm SURVIVES INTO SCOPE symmetrically
     * (flat scope hoists it; the untaken path leaves it zero-init in the
     * VM) — a then-only binding must not vanish while an else-only one
     * persists — but gitea #272 (definite assignment) makes a READ of it
     * past the branch a compile error: it is bound on only SOME of the
     * paths that reach the read (`else: pass` never binds `y`), which is
     * exactly the reported repro's shape. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc("task main() -> int:\n"
                                                   "    \"\"\"d\"\"\"\n"
                                                   "    c: bool = True\n"
                                                   "    if c:\n"
                                                   "        mut y: int = 1\n"
                                                   "    else:\n"
                                                   "        pass\n"
                                                   "    print(y)\n"
                                                   "    return 0\n"));
    /* Same for a non-last match arm's binding (gitea #272). */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    n: int = 1\n"
                             "    match n:\n"
                             "        case 1:\n"
                             "            mut z: int = 7\n"
                             "        case _:\n"
                             "            pass\n"
                             "    print(z)\n"
                             "    return 0\n"));
    /* Generic-instantiation divergence (Box[int] vs Box[str]): poisons too —
     * the merge compares by the monomorphization identity, where the shared
     * type_same is argument-blind and would let this crash a field read. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("struct Box[T]:\n"
                             "    value: T\n"
                             "\n"
                             "task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    c: bool = True\n"
                             "    if c:\n"
                             "        mut b: Box[int] = Box(1)\n"
                             "    else:\n"
                             "        mut b: Box[str] = Box(\"a\")\n"
                             "    print(b.value)\n"
                             "    return 0\n"));
    /* The back-edge RE-CHECK must not double-emit in-body lint notes (pass 2
     * suppresses notes; errors still fire): a diverged-but-accepted loop
     * containing a dead-expression statement gets exactly ONE note. */
    {
        const char *src = "\"\"\"m\"\"\"\n"
                          "task main() -> int:\n"
                          "    \"\"\"d\"\"\"\n"
                          "    n = 0\n"
                          "    mut c: int = 3\n"
                          "    while c > 0:\n"
                          "        n = \"text\"\n"
                          "        5 + 3\n"
                          "        c = c - 1\n"
                          "    return 0\n";
        velo_token_list_t tk;
        velo_ast_node_t *pr = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(src, strlen(src), &tk));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&tk, &pr, NULL));
        velo_lang_diag_list_t diags = {0};
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck_diags(
                                                pr, NULL, &diags, NULL, NULL));
        int notes = 0;
        for (size_t d = 0; d < diags.count; d++) {
            if (diags.items[d].severity == VELO_LANG_SEVERITY_NOTE) {
                notes++;
            }
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            1, notes,
            "the back-edge re-check must not double-emit in-body notes");
        velo_lang_diag_list_destroy(&diags);
        velo_ast_free(pr);
        velo_token_list_destroy(&tk);
    }
    /* LOOP BACK-EDGE: a top-of-body use of a name rebound mid-body at
     * another type reads the PREVIOUS iteration's binding — the loop
     * re-check poisons it. Without a top-of-body use the shape is fine. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    mut n: int = 0\n"
                             "    mut k: int = 0\n"
                             "    while k < 3:\n"
                             "        print(n)\n"
                             "        mut n: str = \"later\"\n"
                             "        k += 1\n"
                             "    return 0\n"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc("task main() -> int:\n"
                                           "    \"\"\"d\"\"\"\n"
                                           "    n: int = 7\n"
                                           "    print(n)\n"
                                           "    mut k: int = 0\n"
                                           "    while k < 2:\n"
                                           "        mut n: str = \"in\"\n"
                                           "        print(n)\n"
                                           "        k += 1\n"
                                           "    return 0\n"));
    /* The for-loop HEADER re-initializes its var every iteration, so a
     * top-of-body use of the loop var never carries back-edge poison. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc("task main() -> int:\n"
                                           "    \"\"\"d\"\"\"\n"
                                           "    mut acc: int = 0\n"
                                           "    for i in range(3):\n"
                                           "        acc += i\n"
                                           "    return acc\n"));
    /* Match arms that diverge, used after: error. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    n: int = 1\n"
                             "    match n:\n"
                             "        case 1:\n"
                             "            mut y: int = 1\n"
                             "        case _:\n"
                             "            mut y: str = \"a\"\n"
                             "    print(y)\n"
                             "    return 0\n"));
}

/* gitea #272: DEFINITE ASSIGNMENT. A name bound on only SOME of the
 * mutually-exclusive paths reaching a read is a compile error — the reported
 * repro's own hole (an `if` with no `else`, read after it) SIGSEGV'd the VM
 * (a zero-initialized local read as a real string) and compiled to unsound C
 * (`--emit-c` exited 0 on an uninitialized C local). Each case below is a
 * registered `@case` (tests/lang_cases/typecheck.velo) so `cases_registered`
 * sees it named by a test, per the file's convention for a shape substantial
 * enough to want its own program. */
static void
test_tc_definite_assignment(void)
{
    /* The reported repro's exact shape (f-strings, an argv-length guard). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_definite_assign_repro_fstring_no_else",
                          "'n' may be used before it is assigned"));
    /* The same hole, plainest shape: `if` with no `else`. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_definite_assign_if_no_else",
                          "'n' may be used before it is assigned"));
    /* ACCEPTED: every arm of the if/else assigns it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "definite_assign_if_both_arms_ok"));
    /* ACCEPTED: the arm that skips the binding also RETURNS, so it can never
     * reach the read (stmt_diverts). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "definite_assign_if_early_return_ok"));
    /* A `for` body may run zero times, so a loop-body-only binding is never
     * definite past the loop — regardless of the iterable. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_definite_assign_for_loop_body_only",
                          "'n' may be used before it is assigned"));
    /* A name bound in only one arm of a NON-total match is not definite —
     * the sibling arm, and the unmatched fall-through, both skip it. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_definite_assign_match_arm_only",
                          "'n' may be used before it is assigned"));
    /* ACCEPTED: a TOTAL match (closed by a wildcard/capture arm) whose every
     * arm assigns it — match_is_total's whole reason to exist; without it
     * this exact shape was a false positive found while implementing #272. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "definite_assign_match_total_ok"));
    /* The same rule for `select`: bound in only one of two arms. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_definite_assign_select_arm_only",
                          "'y' may be used before it is assigned"));
    /* ACCEPTED (review Should-fix): `continue`/`break` divert too, not just
     * return/fail -- teeth for stmt_diverts's BREAK/CONTINUE arms, which no
     * other pin here exercised. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "definite_assign_if_continue_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "definite_assign_if_break_ok"));
    /* gitea #803: `while True:` leaves only through a break, so the join
     * past it is the break edges alone. The control rows pin that a break
     * arm that binds nothing, and an ordinary `while cond:`, still refuse. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "definite_assign_while_true_break_arms_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_definite_assign_while_true_one_break_arm",
                          "'xs' may be used before it is assigned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_definite_assign_while_cond_break_arm",
                          "'xs' may be used before it is assigned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "error_definite_assign_while_true_valueless_redeclare",
            "declared without a value"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_while_true_tail_binding_stays_fixed",
                          "cannot assign str to 'y' of type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_definite_assign_while_true_tail_binding_read",
                          "'y' may be used before it is assigned"));
    /* A refined capture joined with plainly bound arms widens to the base
     * at the merge (the join decides it, not the arm reset). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "definite_assign_refine_narrowing_widens_at_the_join",
                          "argument 'p' of 'want' expects Pos, got int"));
    /* unrefine_arm_bindings' own pin: the refined arm is the only one that
     * reaches the join, so only the arm reset stops `p` leaving it proven;
     * with the reset neutered this program is accepted and runs. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck",
            "definite_assign_refine_narrowing_dies_with_its_only_live_arm",
            "argument 'p' of 'want' expects Pos, got int"));
    /* Review Blocker 1: a local bound to a function value and CALLED
     * resolves via sym_find directly, bypassing the ordinary IDENT read
     * arm -- sym_read_blocked must be asked there too. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "error_definite_assign_callable_local",
                          "'h' may be used before it is assigned"));
    /* Review Blocker 2: a plain reassignment to an already-poisoned name
     * must not clear `poisoned` -- only a fresh (re-inferring) binding may.
     * The rejection surfaces at the REASSIGNMENT itself here (`b = Box(5)`
     * validates against `cur->ty`, still Box[str] from the poisoning merge,
     * and the new value is Box[int]) rather than at a later read -- either
     * position is a correct rejection of the same unsound program; this is
     * simply the one `check_assign_target`'s own `assignable` check reaches
     * first. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "error_definite_assign_reassign_keeps_poison",
            "cannot assign Box[int] to 'b': it has no single type here"));
}

/* A for-loop's variable is IMMUTABLE: it is re-bound to the next element every
 * iteration, so reassigning it inside the body is rejected (a plain OR
 * augmented assignment, a re-`let`, and the same in a `coop for`). Reading it
 * INSIDE the body stays fine; reading it AFTER the loop is a gitea #272
 * definite-assignment error (the loop may run zero times, leaving it
 * unbound) — see test_tc_definite_assignment. (A future `for mut i in …`
 * would opt into mutability; not supported yet.) */
static void
test_tc_loop_var_immutable(void)
{
    /* plain reassignment inside the body */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc("task main() -> int:\n"
                                                   "    \"\"\"d\"\"\"\n"
                                                   "    mut s: int = 0\n"
                                                   "    for i in range(0, 5):\n"
                                                   "        i = i + 1\n"
                                                   "        s += i\n"
                                                   "    return s\n"));
    /* augmented assignment to the loop var */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc("task main() -> int:\n"
                                                   "    \"\"\"d\"\"\"\n"
                                                   "    mut s: int = 0\n"
                                                   "    for i in range(0, 5):\n"
                                                   "        i += 2\n"
                                                   "        s += i\n"
                                                   "    return s\n"));
    /* same rule for a coop for */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc("task main() -> int:\n"
                             "    \"\"\"d\"\"\"\n"
                             "    mut s: int = 0\n"
                             "    coop for i in range(0, 5):\n"
                             "        i = 0\n"
                             "        s += i\n"
                             "    return s\n"));
    /* reading the loop var INSIDE the body is fine */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc("task main() -> int:\n"
                                           "    \"\"\"d\"\"\"\n"
                                           "    mut s: int = 0\n"
                                           "    for i in range(0, 5):\n"
                                           "        s += i\n"
                                           "    return s\n"));
    /* gitea #272: reading it AFTER the loop is now a definite-assignment
     * error -- the loop may run zero times, leaving `i` never bound. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, tc("task main() -> int:\n"
                                                   "    \"\"\"d\"\"\"\n"
                                                   "    mut s: int = 0\n"
                                                   "    for i in range(0, 5):\n"
                                                   "        s += i\n"
                                                   "    return s + i\n"));
}

/* Disagreeing method returns are a CLEAN error at the METHOD (the task
 * message's method twin) — never a silently boxed value, and no longer the
 * call-site "expression has no static type" indirection. */
static void
test_method_return_unjoinable_is_an_error(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "method_ret_unjoinable",
            "cannot infer a single static return type for method"));
}

/* THE DEFINITE-RETURN RULE (typecheck.c check_definite_return): a task or
 * method whose return type is not None must return — or `fail` — on every
 * path.
 *
 * IT CLOSES A SILENT BACKEND DIVERGENCE, this project's costliest defect
 * class. Measured at HEAD before the rule: a `-> int` task whose `match` had
 * no fall-through return answered -1 natively and 0 on the VM
 * (tools/parity.sh: `DIVERGE native='-1' vm='0'`), and its `-> str` twin
 * SEGFAULTED on both backends (rc=139). Both twins are cases here, so a fix
 * that only covers scalars cannot pass — the pointer symptom is a different
 * shape of the same hole. The rule is in the SHARED checker, so the two
 * backends reject identically and the divergence becomes unwritable.
 *
 * The message is asserted, not just the code: five other rules in this file
 * also reject a bad return, and a case that only checks "something failed"
 * would keep passing if one of them started swallowing this. */
void
test_typecheck_definite_return(void)
{
    /* The original repro, both twins. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_match_falls_off_int",
                          "task 'pick' can reach the end of its body without "
                          "returning a value"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_match_falls_off_str",
                          "its declared return type is str"));
    /* The rest of the rejected shapes. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "definite_return_bare_body",
                                            "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "definite_return_if_without_else",
                                            "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "definite_return_elif_without_else",
                                            "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "definite_return_scalar_match_without_catch_all",
                          "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg("typecheck",
                                            "definite_return_guarded_catch_all",
                                            "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_fallible_task",
                          "its declared return type is int ! Bad"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_method",
                          "method 'get' can reach the end of its body"));
    /* AN INFERRED non-None return is the same bug, and the DISCRIMINATION
     * matters: the return type here is perfectly inferrable (one `return 5`),
     * so the un-inferrable-return diagnostic would be a wrong answer to a
     * right rejection. */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_types_msg_without(
                              "typecheck", "definite_return_inferred_non_none",
                              "its inferred return type is int",
                              "cannot infer a single static return type"));
    /* A GENERIC INSTANTIATION is checked through its monomorphized CLONE, and
     * the message must carry the SOURCE name: `pick[int]`, never the mangled
     * `pick___G___int`. Asserted as a full name because that is the whole
     * point of the row — a substring like "pick" passes under either spelling.
     * No other case here reaches a clone: a generic body is checked only per
     * instantiation. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_generic_clone",
                          "task 'pick[int]' can reach the end of its body"));
    /* A COMPLETE SUM DISPATCH IS REJECTED, and this row is the one to read
     * before "improving" the rule. `type Shape = Circle | Rect` looks closed,
     * and a first cut of this slice admitted a full two-variant dispatch for
     * that reason — but a struct/sum/protocol slot is a NULLABLE POINTER
     * (`assignable` says so in as many words), so `None` type-checks into a
     * `Shape` and matches no variant arm. MEASURED with that arm in place: the
     * `-> str` twin of this program still segfaulted on BOTH backends
     * (rc=139), i.e. the arm reopened the exact divergence the rule closes.
     * The partial and guarded twins sit beside it so the rejection cannot be
     * mistaken for a rule about arity or about guards. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_complete_sum_dispatch",
                          "task 'area' can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_partial_sum_dispatch",
                          "task 'area' can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_guarded_sum_arm",
                          "task 'area' can reach the end of its body"));
    /* THE PREMISE the rejection rests on, asserted rather than remembered:
     * `None` is assignable to a sum slot. A checker that stopped allowing it
     * would make the rejection above the wrong answer, and this row is what
     * would say so. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "definite_return_sum_slot_takes_none"));

    /* ACCEPTED: every terminating shape the rule admits. Each of these is a
     * shape the corpus writes; an over-rejection here is as much a bug as an
     * under-rejection, and cheaper to miss. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "definite_return_if_else_chain_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "definite_return_nested_if_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "definite_return_match_wildcard_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "definite_return_match_capture_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "definite_return_domain_block_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "definite_return_none_task_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "definite_return_generator_ok"));
    /* `fault(msg)` never returns: no placeholder `return` after it. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "definite_return_fault_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "definite_return_fault_tail_call_ok"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "definite_assign_fault_arm_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_definite_assign_fault_local_shadows",
                          "'x' may be used before it is assigned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "error_definite_assign_fault_user_task_shadows",
                          "'x' may be used before it is assigned"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_fault_local_shadows",
                          "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "definite_return_fault_in_if_without_else",
                          "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "definite_return_fault_user_task_shadows",
                          "can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "definite_return_method_ok"));
    /* A self tail call's bad argument reads as the call's, never by the
     * rewrite's temp. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "tail_call_argument_mismatch",
                          "argument 'acc' of 'f' expects int, got str"));
    /* The slice rewrite leaves a refused shape for the checker to report as
     * written, and names a worker's argument by its task. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "slice_rec_shared_list_refused",
                          "expects shared List[int], got List[int]"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without("typecheck", "slice_rec_extra_argument",
                                  "too many positional arguments", "___I___"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "slice_rec_argument_mismatch",
                          "argument 'n' of 'f' expects int, got str"));
    /* A tail loop's local copy of a str parameter reads as the parameter. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without("typecheck", "tail_call_str_param_mismatch",
                                  "cannot assign int to 'acc' of type str",
                                  "___I___"));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "acc_rec_match_capture_ok"));
    /* The accumulator rewrite leaves a mistyped base or a bad self call for
     * the checker to report as written. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "acc_rec_base_mismatch",
                          "returning int from a task declared to return str"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without("typecheck", "acc_rec_extra_argument",
                                  "too many positional arguments (expected 1)",
                                  "___I___"));
    /* `while True:` ends every path unless a break leaves it, an unlabeled
     * one directly or a labeled one from an inner loop. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "definite_return_while_true_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_while_true_break",
                          "task 'first' can reach the end of its body"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "definite_return_while_true_labeled_break",
                          "task 'first' can reach the end of its body"));

    /* THE RULE MUST NOT MUTATE THE AST. It is a read-only walk, and the two
     * rows keep it one: the same tree is routinely checked twice (a driver
     * check, then the backend's own recording check over what the driver
     * rewrote), and monomorphization makes a second check of a body ordinary.
     * One accepting and one rejecting case, because a walk that started
     * writing would show up in only one of them. */
    assert_check_is_idempotent("typecheck",
                               "definite_return_match_wildcard_ok");
    assert_check_is_idempotent("typecheck",
                               "definite_return_complete_sum_dispatch");

    /* ENUM-MATCH TOTALITY (L4): a complete non-@flags enum dispatch is TOTAL
     * — None is refused at an enum slot (kind_assignable), so there is no
     * null-shaped hole a covered dispatch could fall through, unlike the
     * struct/sum/protocol case just above (which this slice leaves
     * UNCHANGED — see definite_return_complete_sum_dispatch, still
     * rejected). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "definite_return_enum_complete_dispatch"));
    /* An or-pattern arm's alternatives each count toward coverage — the union
     * across arms, not merely across top-level arms. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "definite_return_enum_or_pattern_dispatch"));
    /* Missing a member is still the ordinary "reach the end" rejection — the
     * enum exception is about NULLABILITY, not about exhaustiveness. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "definite_return_enum_incomplete_dispatch",
                          "task 'name' can reach the end of its body"));
    /* A guarded member arm does not cover — the guard can be false at
     * runtime, so an otherwise-complete dispatch with one guarded arm is
     * still incomplete. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_enum_guarded_member",
                          "task 'name' can reach the end of its body"));
    /* THE ONE EXCLUSION: an `@flags` enum's all-members match still needs
     * `case _:` — a combination value matches no single member. */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "definite_return_enum_flags_dispatch",
                          "task 'describe' can reach the end of its body"));
    /* Read-only walk, same two-row idempotency check as the rest of the
     * rule: one accepting new case, one rejecting new case. */
    assert_check_is_idempotent("typecheck",
                               "definite_return_enum_complete_dispatch");
    assert_check_is_idempotent("typecheck",
                               "definite_return_enum_flags_dispatch");
}

void
test_tc_duplicate_parameter_names_are_rejected(void)
{
    /* gitea #698: a repeated parameter / type-parameter name aborted the Debug
     * VM's kind walk and failed to compile natively. */
    static const struct {
        const char *name;
        const char *msg;
    } rejected[] = {
        {"dup_param_task_rejected",
         "duplicate parameter 'x' (positions 1 and 2)"},
        {"dup_param_lambda_rejected",
         "duplicate lambda parameter 'x' (positions 1 and 2)"},
        {"dup_param_vararg_rejected",
         "duplicate parameter 'x' (positions 1 and 2)"},
        {"dup_param_kwargs_rejected",
         "duplicate parameter 'x' (positions 1 and 2)"},
        {"dup_param_self_rejected",
         "duplicate parameter 'self' (positions 1 and 2)"},
        {"dup_param_protocol_slot_rejected",
         "duplicate parameter 'x' (positions 2 and 3)"},
        {"dup_param_macro_rejected",
         "duplicate parameter 'x' (positions 1 and 2)"},
        {"dup_type_param_task_rejected",
         "duplicate type parameter 'T' (positions 1 and 2)"},
        {"dup_type_param_struct_rejected",
         "duplicate type parameter 'T' (positions 1 and 2)"},
    };
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[i].name, rejected[i].msg));
    }
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          tc_case("typecheck", "distinct_params_ok"));
}

void
test_tc_join_merges_binding_flags(void)
{
    /* gitea #761 (#743 S5, DEC-743-3): `annotated` joins by OR (a name
     * declared with a type on any path stays fixed) and `mutable` by AND (a
     * name immutable on any path is immutable), so the verdict does not
     * depend on which arm is written second. Planted back to `current`
     * (typecheck_flow.h), the *_first / *_second pair splits. */
    static const char *const annotated[] = {
        "flow_annotated_join_annotated_first_rejected",
        "flow_annotated_join_annotated_second_rejected",
        "flow_annotated_join_in_loop_rejected",
        "flow_annotated_join_in_match_rejected",
    };
    for (size_t i = 0; i < sizeof annotated / sizeof annotated[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", annotated[i],
                              "cannot assign str to 'x' of type int"));
    }
    static const char *const mutable_rows[] = {
        "flow_mutable_join_immutable_first_rejected",
        "flow_mutable_join_immutable_second_rejected",
        "flow_mutable_join_in_loop_rejected",
        "flow_mutable_join_in_match_rejected",
    };
    for (size_t i = 0; i < sizeof mutable_rows / sizeof mutable_rows[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", mutable_rows[i],
                              "cannot mutate 'xs': it is immutable"));
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck", "flow_annotated_join_one_armed_type_mismatch_rejected",
            "cannot assign int to 'x': it has no single type here"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck",
            "flow_annotated_join_declared_float_stays_float_first_rejected",
            "cannot assign float to 'n' of type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck",
            "flow_annotated_join_declared_float_stays_float_second_rejected",
            "cannot assign float to 'n' of type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "flow_annotated_join_neither_retype_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS, tc_case("typecheck", "flow_mutable_join_both_mut_ok"));
}

/* gitea #792 / #803: pins for the TC_FLOW_FACTS cells that had no teeth. Each
 * row was planted red (the cell's token changed in typecheck_flow.h) before
 * it was kept; the planted token is named per row. */
void
test_tc_flow_cells_have_teeth(void)
{
    /* declared_unset, join `either` (planted `current`: the first row words
     * differently from the second). Wording only, so assert BOTH ways. */
    static const char *const unset_join[] = {
        "flow_cell_declared_unset_join_then_arm_declares",
        "flow_cell_declared_unset_join_else_arm_declares",
    };
    for (size_t i = 0; i < sizeof unset_join / sizeof unset_join[0]; i++) {
        TEST_ASSERT_EQUAL_INT(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg_without(
                "typecheck", unset_join[i],
                "it is declared without a value and not assigned on every "
                "path",
                "assigned on only some of the paths"));
    }
    /* declared_unset, defer_exit `restore` (planted `keep`). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg_without(
            "typecheck", "flow_cell_declared_unset_defer_exit_restores",
            "it is assigned on only some of the paths that reach this point",
            "declared without a value"));
    /* has_conc, join `conc` (planted `current`: the then-Chan row is
     * ACCEPTED, the else-Chan row reads the strict text). */
    static const char *const conc_join[] = {
        "flow_cell_has_conc_join_chan_then",
        "flow_cell_has_conc_join_chan_else",
    };
    for (size_t i = 0; i < sizeof conc_join / sizeof conc_join[0]; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                              tc_case_types_msg("typecheck", conc_join[i],
                                                "an instance of it holds"));
    }
    /* annotated, rebind `define_sets` (planted `keep`: the first row is
     * accepted, the second is refused). */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck", "flow_cell_annotated_rebind_declares",
                          "cannot assign float to 'x' of type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck", "flow_cell_annotated_rebind_infers"));
}

/* gitea #803: `annotated` weakens at a loop head. A back edge that declares a
 * type after the body retyped the name makes iteration 2 begin with a fixed
 * name, so the body is re-checked (planted `weakens` = `no` in
 * typecheck_flow.h: the first row is accepted). */
void
test_tc_annotated_loop_back_edge(void)
{
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg(
            "typecheck",
            "flow_annotated_back_edge_declares_after_retype_rejected",
            "cannot assign float to 'x' of type int"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case("typecheck",
                "flow_annotated_back_edge_redeclare_same_type_ok"));
}

void
test_tc_join_carries_one_sided_facts(void)
{
    /* gitea #743 S1: a name only the OTHER path bound is carried into the
     * join with its poison and its move (TC_FLOW_FACTS' one_sided `keep`);
     * planted as `define`, both uses read only "may be used before it is
     * assigned". */
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "join_carries_poison_of_one_arm_binding_rejected",
                          "'y' has no single type here"));
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "join_carries_move_of_one_arm_binding_rejected",
                          "'g' was moved into a spawned task at line"));
}

/* gitea #725: a `break`/`continue` arm's symbol state reaches its target
 * loop's merge (continue: the loop head; break: the code after the loop; a
 * named one: THE NAMED loop's), instead of being dropped at the arm's join.
 * PLANT: drop flow_loop_edge_record's call in the BREAK/CONTINUE arm and every
 * rejected row but the maybe-unassigned one is accepted (that one reads
 * "unbound name"); drop the defer-pin clear in flow_loop_edge_record and
 * loop_break_defer_pin_cleared_ok is refused. */
void
test_tc_loop_jump_edges_reach_their_loop_merge(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rejected[] = {
        {"loop_continue_moved_handle_use_at_top_rejected",
         "'c' was moved into a spawned task at line 16"},
        {"loop_break_moved_handle_use_after_rejected",
         "'c' was moved into a spawned task at line 15"},
        {"loop_named_continue_outer_moved_handle_rejected",
         "'c' was moved into a spawned task at line 17"},
        {"loop_named_break_outer_moved_handle_rejected",
         "'c' was moved into a spawned task at line 16"},
        {"loop_continue_only_assignment_read_after_rejected",
         "'n' may be used before it is assigned"},
        {"loop_continue_retype_use_at_top_rejected",
         "'x' has no single type here"},
        /* the FOR arm's own edges, and the WHILE condition (review) */
        {"loop_for_continue_moved_handle_use_at_top_rejected",
         "'c' was moved into a spawned task at line 14"},
        {"loop_for_break_moved_handle_use_after_rejected",
         "'c' was moved into a spawned task at line 13"},
        {"loop_for_pair_continue_retype_rejected",
         "'x' has no single type here"},
        {"loop_while_cond_continue_retype_rejected",
         "'x' has no single type here"},
        /* the #707 held type: the conc_dead belt refuses it too */
        {"loop_continue_held_type_after_loop_refused",
         "an instance of it holds"},
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r].name, rejected[r].want),
            rejected[r].name);
    }
    static const char *const accepted[] = {
        "loop_continue_no_move_use_at_top_ok",
        "loop_return_arm_move_use_at_top_ok",
        "loop_break_moved_handle_no_use_after_ok",
        "loop_named_break_outer_inner_post_ok",
        "loop_continue_same_type_rebind_ok",
        "loop_break_defer_pin_cleared_ok",
    };
    for (size_t i = 0; i < sizeof accepted / sizeof accepted[0]; i++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", accepted[i]), accepted[i]);
    }
}

void
test_tc_loop_fixpoint_reaches_the_head(void)
{
    /* gitea #757 (#743 S2, DEC-743-1): a loop is checked to a FIXPOINT. One
     * re-check missed a refinement lost two (or more) hops round the back
     * edge: `p = q; q = -5` drops p's Pos only on the second trip. PLANT:
     * cap the driver at 2 passes (flow_loop_fixpoint) -> every row below
     * but the post-loop one is accepted. */
    static const char *const rejected[] = {
        "refine_loop_while_two_hop_rejected",
        "refine_loop_while_three_hop_rejected",
        "refine_loop_for_two_hop_rejected",
        "refine_loop_for_three_hop_rejected",
        "refine_loop_labelled_continue_two_hop_rejected",
        /* the post-loop state is the LAST pass's exit met with its head
         * (rejected before S2 too; a prototype that kept pass 1's exit
         * accepted it) */
        "refine_loop_two_hop_post_loop_rejected",
    };
    for (size_t r = 0; r < sizeof rejected / sizeof rejected[0]; r++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_LANG_TYPE,
            tc_case_types_msg("typecheck", rejected[r],
                              "argument 'p' of 'want' expects Pos, got int"),
            rejected[r]);
    }
    /* Only a fact that really drops is lost: the same chain used as plain
     * ints settles (four passes) and is accepted. */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "refine_loop_three_hop_unrefined_use_ok"));

    /* Past the cap (8 passes) the names the loop writes lose their
     * refinements (flow_widen), so a twelve-hop chain settles at once: refused
     * with the straight-line verdict and a note at the loop (the FULL text:
     * a diagnostic is cut at VELO_LANG_EVAL_ERROR_MAX). PLANT: raise
     * TC_LOOP_PASS_CAP to 13 -> the same error, no note. */
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          tc_case_diags("typecheck",
                                        "refine_loop_widened_past_cap_rejected",
                                        &diags, NULL));
    bool note = false;
    bool verdict = false;
    for (size_t i = 0; i < diags.count; i++) {
        const velo_lang_diag_t *d = &diags.items[i];
        if (d->severity == VELO_LANG_SEVERITY_NOTE &&
            strcmp(d->msg, "loop did not settle in 8 checking passes; "
                           "refinements dropped for 'a0', 'a1', 'a2', "
                           "'a3', 'a4', 'a5', 'a6', 'a7', 'a8', 'a9' and "
                           "4 more") == 0) {
            note = true;
        }
        if (d->severity == VELO_LANG_SEVERITY_ERROR &&
            strstr(d->msg, "argument 'p' of 'want' expects Pos, got int") !=
                NULL) {
            verdict = true;
        }
    }
    velo_lang_diag_list_destroy(&diags);
    TEST_ASSERT_TRUE_MESSAGE(note, "the widening note at the loop");
    TEST_ASSERT_TRUE_MESSAGE(verdict, "the straight-line verdict");
    /* Widening drops refinements, never a type: the chain used as plain ints
     * is accepted past the cap (a widened `poisoned` refused the counter
     * `i` with a false "no single type"). */
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "refine_loop_widened_unrefined_use_ok"));
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        tc_case_types("typecheck", "refine_loop_for_widened_unrefined_use_ok"));

    /* Nested loops multiply passes; a nest's re-check budget (64) refuses
     * it cleanly rather than running 6^3 body checks. PLANT: raise
     * TC_LOOP_PASS_BUDGET to 1000 -> accepted. */
    velo_lang_eval_diag_t bd = {0};
    char *src = velo_case("typecheck", "refine_loop_nest_pass_budget_refused");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE,
                          velo_lang_typecheck_types(prog, &bd, &types));
    TEST_ASSERT_EQUAL_STRING("the loop nest around this loop needs more than "
                             "64 checking passes; simplify it or move a loop "
                             "into a task",
                             bd.msg);
    velo_lang_typeinfo_free(types);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

void
test_tc_lambda_param_shadow_keeps_outer_type(void)
{
    /* gitea #696: a lambda parameter naming an outer local is a NEW entry in
     * the lambda's own scope; the outer local's type is untouched. */
    static const char *const accepted[] = {
        "lambda_param_shadow_keeps_outer_type_ok",
        "lambda_param_nested_shadow_keeps_outer_type_ok",
        "lambda_sibling_captures_outer_type_ok",
    };
    for (size_t i = 0; i < sizeof accepted / sizeof accepted[0]; i++) {
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, tc_case("typecheck", accepted[i]));
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case("typecheck", "lambda_param_shadow_outer_not_str_rejected"));
}

/* gitea #776: a plain `v = expr` of an INFERRED local re-infers one fresh
 * type, so it clears a join's poison exactly as a `let` does; a read BEFORE
 * it still sees it. */
static void
test_tc_plain_rebind_clears_poison(void)
{
    static const char *const accepted[] = {
        "plain_rebind_clears_loop_poison_ok",
        "plain_rebind_clears_branch_poison_ok",
    };
    for (size_t a = 0; a < sizeof accepted / sizeof accepted[0]; a++) {
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, tc_case_types("typecheck", accepted[a]), accepted[a]);
    }
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        tc_case_types_msg("typecheck",
                          "plain_rebind_after_poison_read_before_rejected",
                          "'v' has no single type here"));
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_tc_chars_join);
    RUN_TEST(test_tc_control_flow_ok);
    RUN_TEST(test_tc_error_element_type_flows_to_use);
    RUN_TEST(test_tc_branch_rebind_poison);
    RUN_TEST(test_tc_definite_assignment);
    RUN_TEST(test_tc_duplicate_parameter_names_are_rejected);
    RUN_TEST(test_tc_join_carries_one_sided_facts);
    RUN_TEST(test_tc_join_merges_binding_flags);
    RUN_TEST(test_tc_flow_cells_have_teeth);
    RUN_TEST(test_tc_annotated_loop_back_edge);
    RUN_TEST(test_tc_loop_jump_edges_reach_their_loop_merge);
    RUN_TEST(test_tc_loop_fixpoint_reaches_the_head);
    RUN_TEST(test_tc_lambda_param_shadow_keeps_outer_type);
    RUN_TEST(test_tc_loop_var_immutable);
    RUN_TEST(test_method_return_unjoinable_is_an_error);
    RUN_TEST(test_typecheck_definite_return);
    RUN_TEST(test_tc_plain_rebind_clears_poison);
    return UNITY_END();
}
