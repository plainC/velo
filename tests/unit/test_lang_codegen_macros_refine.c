/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_macros_refine.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * The macro system (template, procedural, item and type macros), tuples,
 * refinement types and invariants, fault positions and the numerical guard.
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
#include "velo/lang/trap.h" /* the numerical guard's process-global restore */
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

/* A PRIVATE (`_name`) task gets `static` C linkage — but only when REFERENCED
 * (#27). A referenced private task is used within the TU (`static` + used); a
 * DEAD private task stays external, so the pair never trips a host's
 * -Wunused-function. `main` is never static. */
void
test_codegen_private_task_linkage(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task _live(n: int) -> int:\n"
                      "    \"\"\"used by main\"\"\"\n"
                      "    return n * 2\n"
                      "task _dead(n: int) -> int:\n"
                      "    \"\"\"referenced by nothing\"\"\"\n"
                      "    return n + 99\n"
                      "task main() -> int:\n"
                      "    \"\"\"calls _live only\"\"\"\n"
                      "    return _live(5)\n";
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

    /* The referenced private task is `static`; the dead one is emitted but
     * stays external (so it is never a static-and-unused function). */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "static int64_t velo_user__live"),
                                 buf);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "velo_user__dead"), buf);
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, "static int64_t velo_user__dead"),
                             buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* The same reflow applies to a TASK's docstring, which is where it was actually
 * broken: a multi-line one used to be pasted into the generated C raw, keeping
 * the .velo source's indentation (meaningless there) and leaving a dangling
 * comment terminator on a line of its own. */
void
test_codegen_multiline_task_docstring_reflows(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task main() -> int:\n"
                      "    \"\"\"Compute the answer.\n"
                      "\n"
                      "    Takes no arguments; the answer is already known.\n"
                      "    \"\"\"\n"
                      "    return 42\n";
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
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf,
                                        "/* Compute the answer.\n"
                                        " *\n"
                                        " * Takes no arguments; the answer "
                                        "is already known.\n"
                                        " */\n"),
                                 buf);
    /* The source indentation is gone — no line of the comment is indented. */
    TEST_ASSERT_NULL_MESSAGE(strstr(buf, " *     Takes no arguments"), buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* Source text is arbitrary: a docstring may contain either C comment delimiter,
 * and neither may escape into the generated C. A comment TERMINATOR would close
 * the comment early (broken C); a comment OPENER would nest inside it (legal C,
 * but a -Wcomment warning). Both are split apart on the way out. */
void
test_codegen_docstring_comment_delimiters_are_split(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "task main() -> int:\n"
                      "    \"\"\"Has a /* open and a */ close.\"\"\"\n"
                      "    return 1\n";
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
        strstr(buf, "/* Has a / * open and a * / close. */"), buf);
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* `pass` lowers to C's empty statement — the compiled program must agree with
 * the VM (0+1+3+4 = 8), and the emitted C must not collapse the branch to `{}`.
 */
void
test_codegen_pass_statement(void)
{
    assert_codegen("pass_statement");
}

/* `pass` inside a Domain block: the gate and the EMITTER must agree about it.
 * They did not — the gate accepted it and the emitter then read an
 * uninitialised binding and SEGFAULTED. Both backends must lower it to nothing.
 */
void
test_codegen_pass_in_domain(void)
{
    assert_codegen("pass_in_domain");
}

/* Control flow inside a `with Domain()` block: the flat spawn/await/select
 * restriction is lifted, so an `await` (or a `spawn`) can sit in an
 * if/elif/else branch. The Domain body now goes through the universal async
 * walker; each await is a resume state threaded through the manual-goto if.
 * assert_codegen compiles+runs and diffs vs the VM (both children spawned, one
 * branch awaited, the rest joined at the drain-join). */
void
test_codegen_await_in_domain_control_flow(void)
{
    assert_codegen("await_in_if_domain");
    assert_codegen("await_in_elif_domain");
    assert_codegen("spawn_await_in_if_domain");
}
/* A non-int SCALAR await result — a float, a bool, or an enum — crosses the
 * task boundary by VALUE. Unlike a struct/container result (deep-copied out of
 * the freed child arena), a scalar/enum needs NO per-type emitter work: the
 * child's velo__result and the owner's awaited local are both typed by the
 * (checker- equal) return/annotation type, and fulfill/get is a size-generic
 * memcpy — so widening domain_await_ok from CT_INT to ct_is_scalar||CT_ENUM was
 * the whole fix. The float case folds the result arithmetically so a mistyped
 * (int64) read would diverge from the VM; each case run+diffs the generated C
 * against it. */
void
test_codegen_await_scalar_result(void)
{
    assert_codegen("await_float_result");
    assert_codegen("await_bool_result");
    assert_codegen("await_enum_result");

    /* The by-value await memcpy round-trips BYTES with no conversion, so the
     * child's return C-type must EQUAL the owner annotation. velo permits an
     * implicit int->float widen at the binding — awaiting an INT child into a
     * `float` local must DECLINE (box), never reinterpret the int64 bits as a
     * double (sizeof matches, so only this gate guard catches it). The
     * int-local control lowers, so the float annotation is the sole blocker. */
    const char *box = "\"\"\"m\"\"\"\nimport time\n"
                      "task calc(n: int) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return 5\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut total: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn calc(3) inside d\n"
                      "        r: float = await h\n"
                      "        total += int(r)\n"
                      "    return total\n";
    const char *win = "\"\"\"m\"\"\"\nimport time\n"
                      "task calc(n: int) -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    time.sleep(1)\n"
                      "    return 5\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    mut total: int = 0\n"
                      "    with Domain() as d:\n"
                      "        h = spawn calc(3) inside d\n"
                      "        r: int = await h\n"
                      "        total += r\n"
                      "    return total\n";
    struct {
        const char *src;
        bool native;
    } rows[] = {{box, false}, {win, true}};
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
                "an int child awaited into an int must lower");
        } else {
            TEST_ASSERT_NOT_EQUAL_MESSAGE(
                VELO_SUCCESS, crc,
                "an int child awaited into a float local must box (no byte "
                "reinterpretation)");
        }
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}
/* A STRING await result crosses by REFERENCE (its velo_cgstr bytes live in the
 * child arena, freed right after the join), so — unlike a by-value scalar — it
 * is deep-copied (velo_cgstr_dup) into the owner's result arena before the
 * child arena is freed, exactly like a struct/container result. The child MINTS
 * the string (concat) so its bytes are child-arena-allocated, and the owner
 * reads them after the join; the parity compares the string by VALUE (reads the
 * bytes). NOTE (slice-2 escape-copy lesson): this parity is necessary-not-
 * sufficient — a freed arena can still hold the old bytes, so the definitive
 * no-alias check is the ASAN build; verified ASan-clean out of band. */
void
test_codegen_await_str_result(void)
{
    assert_codegen("await_str_result");
}

/* ITER-CHAN (gitea #79, DEC-ITER-5): `for msg in ch` lowers natively since
 * gitea #732 -- a loop-head recv park whose closed-and-drained edge ends the
 * loop (emit_async_chan_for), and so does the `coop` shape since gitea #1800
 * (the same loop plus the per-pass yield). Both are ACCEPTANCE pins; what the
 * emitted C does is pinned by the chan_for_* / coop_chan_for_flow parity
 * cases. */
void
test_codegen_lowers_chan_for_loop(void)
{
    const char *srcs[] = {
        /* Plain `for msg in ch` -- lowers (acceptance). */
        "\"\"\"m\"\"\"\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    ch: Chan[int] = Chan()\n"
        "    send(ch, 1)\n"
        "    close(ch)\n"
        "    mut total: int = 0\n"
        "    for msg in ch:\n"
        "        total = total + msg\n"
        "    return total\n",
        /* `coop for msg in ch` -- lowers (gitea #1800). */
        "\"\"\"m\"\"\"\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    ch: Chan[int] = Chan()\n"
        "    send(ch, 1)\n"
        "    close(ch)\n"
        "    mut total: int = 0\n"
        "    coop for msg in ch:\n"
        "        total = total + msg\n"
        "    return total\n",
    };
    for (size_t k = 0; k < sizeof srcs / sizeof srcs[0]; k++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(srcs[k], strlen(srcs[k]), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_typecheck(prog, NULL));
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, crc,
            k == 0 ? "a plain `for` over a channel must lower natively "
                     "(gitea #732)"
                   : "a `coop for` over a channel must lower natively "
                     "(gitea #1800)");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* A FALLIBLE generator LOWERS natively (FALLIBLE-GEN slice 2b).
 *
 * THIS CASE FLIPS FROM A DECLINE PIN TO AN ACCEPTANCE PIN rather than being
 * deleted — the same move slice 1 made with the parser's "a generator cannot
 * be fallible" case. It stays named for cases_registered, and it remains the
 * one place recording that the wholesale decline went away ON PURPOSE, in the
 * commit that gave the step protocol its third outcome.
 *
 * What it pins is NARROW and deliberately so: that the C BACKEND ACCEPTS the
 * shape at all. It is blind to what the emitted C does — the eager binding
 * here does not even build a step machine. The behaviour, the LAZINESS and
 * the mid-stream failure routing are pinned where they can be: the
 * codegen-parity cases, which compile and RUN the generated C and diff its
 * whole interleaved stdout against the VM's.
 */
void
test_codegen_lowers_fallible_generator(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "error struct Bad:\n"
                      "    why: str\n"
                      "task g(n: int) -> yields int ! Bad:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    for i in range(n):\n"
                      "        if i == 2:\n"
                      "            fail Bad(\"at two\")\n"
                      "        yield i\n"
                      "task consume() -> int ! Bad:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    xs: List[int] = g(5)!\n"
                      "    return len(xs)\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    match consume():\n"
                      "        case Bad(why):\n"
                      "            return 7\n"
                      "        case t:\n"
                      "            return t\n";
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
        "a fallible generator must lower natively — the step protocol carries "
        "a failure outcome since FALLIBLE-GEN slice 2b");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* `set_priority()` lowers to velo_task_set_priority(velo__self, …), so a task
 * whose BODY is emitted into a plain C function — one with no `velo__self` —
 * must DECLINE rather than emit it.
 *
 * This pins a gate whose absence `--emit-c` cannot report: with the condition
 * removed, emission SUCCEEDS (exit 0) and the generated C then fails to compile
 * with "'velo__self' undeclared", which is exactly the class CLAUDE.md says an
 * emission check cannot see. Every task in examples/priority.velo is async, so
 * the parity suites stay green with the gate gone — nothing else covers it. */
/* A user task may SHADOW a builtin, and both backends must agree about which
 * one runs. `print` and `set_priority` are both resolved by name in codegen,
 * and both ignored a shadow — the VM called the user's task while the emitted C
 * called the runtime. The result value was identical either way, which is why
 * nothing caught it; this case makes the user's tasks RETURN values the program
 * sums, so the two answers differ. */
void
test_codegen_builtin_shadowed_by_user_task(void)
{
    assert_codegen("native_builtin_shadowed_by_user_task");
}

void
test_codegen_declines_set_priority_without_a_header(void)
{
    const char *srcs[] = {
        /* A plain sync HELPER task: its body is a plain C function. */
        "\"\"\"m\"\"\"\n"
        "from velo.core import TaskPriority\n"
        "task helper() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    set_priority(TaskPriority.LOW)\n"
        "    return 1\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return helper()\n",
        /* SPAWNED but sync: it gets a trivial run_fn, but its BODY is still
         * emitted into the plain function the run_fn calls. */
        "\"\"\"m\"\"\"\n"
        "from velo.core import TaskPriority\n"
        "task child() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    set_priority(TaskPriority.LOW)\n"
        "    return 1\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut t: int = 0\n"
        "    with Domain() as d:\n"
        "        h = spawn child() inside d\n"
        "        t = await h\n"
        "    return t\n",
    };
    for (size_t k = 0; k < sizeof srcs / sizeof srcs[0]; k++) {
        velo_lang_loaded_t loaded = {0};
        velo_lang_eval_diag_t diag = {0};
        char tag[32];
        snprintf(tag, sizeof tag, "codegen_spdecl%zu", k);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_case_load_src(srcs[k], tag, &loaded, &diag),
            diag.msg);
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t crc = velo_lang_codegen_c(loaded.merged, sink, NULL);
        fclose(sink);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(
            VELO_SUCCESS, crc,
            "set_priority in a task whose body lowers to a plain C function "
            "must DECLINE — emitting it would reference an undeclared "
            "velo__self");
        velo_lang_loaded_free(&loaded);
    }
}

/* (test_codegen_declines_return_in_select_arm RETIRED by the JOINT LIFT:
 * the VM compiler's "return inside a select arm is not supported yet"
 * fence and the native gate's were lifted TOGETHER — as they refused
 * together — so a statement-level `return` in an arm now lowers on both
 * backends, pinned by native_select_arm_return / _return_timeout (the
 * escape's JOIN pinned by sibling print order). A return BURIED in a
 * park-free statement inside an arm still declines — but identically to
 * the same shape directly in a Domain body (control-probed), so that is
 * the recorded general buried-escape residue, not an arm fence.) */

/* The meta layer's EXPANSION reaches the C backend as ordinary code — because
 * by the time either backend runs, there is nothing left of it: the checker
 * folds `@if` and splices the live arm into the block, and rewrites
 * `@typename(x)` into the string literal it evaluates to.
 *
 * This pins BOTH halves of that claim, which a unit test that only type-checks
 * could not: the case COMPILES AND RUNS the generated C and diffs it against
 * the VM, so the two backends must agree — and the dead arm holds `acc += "not
 * an int"`, a type error that would sink the program if the arm were ever
 * checked. */
void
test_codegen_meta_expansion(void)
{
    assert_codegen("meta_expansion");
}

/* CONSTANT INT FOLDING agrees with the NATIVE backend, not just the VM.
 *
 * test_lang_meta.c pins the same case against the bytecode VM, and that is
 * one backend of two: a folder that matched the VM and diverged from the
 * emitted C would pass there and be invisible. The case is built to catch
 * exactly that -- every `@compile_assert` is paired with the same expression
 * evaluated at run time, so its return value is 0 only when the compile-time
 * fold and the running code agree about `//`'s flooring and `%`'s sign. This
 * compiles and RUNS the generated C and diffs it against the VM, so the pair
 * covers folder-vs-VM and folder-vs-native and VM-vs-native. */
void
test_codegen_compile_assert_const_arith(void)
{
    assert_codegen_in_group("meta", "compile_assert_const_arith");
}

/* Macro system S1 (docs/macros-design.md DEC-MACRO-4): the curated `ast`
 * stdlib module's Expr/Stmt sum types are ordinary, fully-static,
 * no-boxing velo -- constructing a Binary/Unary/Call/Ident/Opaque value and
 * `match`ing it (per DEC-MACRO-4's own worked example), and walking the
 * `List[Expr]`/`List[Stmt]` "list of children" shape (gitea #69 JL-S4 --
 * an ordinary for-in-able generic list, not the Nil/Cons chain earlier
 * revisions used), all lowers natively and agrees with the VM
 * byte-for-byte. This is S1's own standalone
 * pin -- nothing here is wired to `@quote`/`@splice`/`@macro` yet (S2/S3);
 * it only proves the value TYPE is real.
 *
 * Loaded through the REAL loader (assert_codegen_loaded_pure), not parsed
 * bare (assert_codegen_in_group): a bare `velo_parse` never resolves
 * `from ast import ...` -- it leaves an unresolved IMPORT node and a bare
 * checker call then fails with "unknown type 'Expr'". `ast` is pure velo
 * (no @extern/@native), so the VM oracle needs no libffi and this is never
 * FFI-gated, unlike @ref assert_codegen_loaded. */
void
test_codegen_ast_module_sum_types(void)
{
    assert_codegen_loaded_pure("macro_ast_module_sum_types");
}

/* gitea #918. Expansion is front-end, so both backends agree on a wrong count:
 * only the absolute output pins it. */
void
test_codegen_macro_arg_with_effect_runs_once(void)
{
    assert_codegen_out("macro_arg_with_effect_runs_once",
                       "pick\n2\n2\ntick\n7\n7\ntick\n7\n7\nint\ntick\n7\n"
                       "tick\n7\n7\ntick\n7\n8\n9\ntick\n7\n7\ntick\n8\n8\n"
                       "2 1\n");
}

/* Macro system S2 (docs/macros-design.md DEC-MACRO-2/3/9): the template tier
 * itself, over a real computation — a statement macro (`swap`, the "action"
 * position) and an expression macro (`double_it`, "replaced by its value").
 * assert_codegen compiles the expansion's OUTPUT to native C, runs it, and
 * diffs against the VM: DEC-MACRO-9's "no backend ever sees a macro/quote
 * node" is only as strong as what IS left behind agreeing on both, which is
 * exactly what this pins. Bare parse (assert_codegen, not
 * assert_codegen_loaded_pure): no `from ast import ...` here — the template
 * tier's holes are filled structurally from the invocation's own AST, never
 * through the `ast` module's marshaller (that machinery is S3's, for the
 * procedural tier's compile-time evaluator). */
void
test_codegen_macro_template_fold_away(void)
{
    assert_codegen("macro_template_fold_away");
}

/* Macro system S2 hygiene (DEC-MACRO-5): the template's own local (renamed
 * `___X___<n>`) and the caller's unrelated same-named local must read back
 * as two distinct bindings on BOTH backends — see the case's own doc comment
 * in codegen.velo, and test_lang_typecheck.c's error_macro_would_be_capture
 * for the companion negative pin (a FREE reference colliding with a
 * call-site local, the other hazard DEC-5 names). */
void
test_codegen_macro_template_hygiene_coexist(void)
{
    assert_codegen("macro_template_hygiene_coexist");
}

/* gitea #404: a refinement-pattern binding in a @quote template is renamed
 * like a capture; the caller's same-named local survives. */
void
test_codegen_macro_template_hygiene_refine_binding(void)
{
    assert_codegen("macro_template_hygiene_refine_binding");
}

/* THE ABSOLUTE half of the hygiene pin above (review finding: a
 * codegen-parity case is a pure DIFFERENTIAL — macro expansion runs once, in
 * the shared front end, before either backend, so a WRONG expansion is wrong
 * identically on both sides and `assert_codegen` cannot see it; a neutered
 * rename was measured to compile and run clean, silently printing the
 * caller's sentinel clobbered — "a parity case proves the backends AGREE,
 * only an absolute expectation proves the feature DOES anything",
 * feedback_backend_divergence.md). This inspects the emitted C directly:
 * the template's OWN local reads back MANGLED (`tmp___X___`, proving the
 * rename actually ran) while the CALLER's unrelated `tmp` reads back PLAIN
 * (proving it was never touched) — the two are asserted together so a
 * regression that renamed EVERY `tmp` (defeating the point of hygiene as
 * surely as renaming none) fails this exactly as a skipped rename would. */
void
test_codegen_macro_template_hygiene_renames_only_the_template_local(void)
{
    char *src = velo_case("codegen", "macro_template_hygiene_coexist");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    static char text[400000];
    emit_c_text(prog, text, sizeof text);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "___X___"),
        "the template's own local must read back hygienically renamed");
    /* The caller's `mut tmp: int = 999` must still read back as a PLAIN
     * `tmp`, not a mangled one — an ordinary C initializer, byte for byte. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "tmp = ((int64_t)999)"),
        "the caller's own local must read back UNRENAMED — the whole claim "
        "hygiene makes");

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* Macro system S3 (docs/macros-design.md DEC-MACRO-3/7/8/9): the procedural
 * tier's own fold-away pin, over a macro that INSPECTS its argument and
 * BRANCHES on its structure (`match e: case Int(text): ... case _: ...`) --
 * exactly the class of macro a template (S2) cannot write, since a template
 * only ever substitutes into ONE fixed shape. Loaded through the real loader
 * (assert_codegen_loaded_pure), since the case needs `from ast import *`. */
void
test_codegen_macro_procedural_branch_fold_away(void)
{
    assert_codegen_loaded_pure("macro_procedural_branch_fold_away");
}

/* Macro system S3: a procedural STATEMENT macro whose result is a `Block`
 * wrapping several statements, reified to one nested VELO_AST_BLOCK
 * statement -- both backends must run it identically. */
void
test_codegen_macro_procedural_stmt_block(void)
{
    assert_codegen_loaded_pure("macro_procedural_stmt_block");
}

/* gitea #574: a macro-produced `With` derives the same task flags as a
 * hand-written `with Domain()` (see the case's own doc). Value-asserted so
 * a regression that dropped the flags on BOTH backends still fails. */
void
test_codegen_macro_with_task_flags(void)
{
    assert_codegen_loaded_pure_value("macro_with_task_flags", 330);
}

/* gitea #751: `Float("-2.5")` is accepted like `Int("-3")`; absolute output
 * on both backends, incl. a negative zero keeping its sign natively. */
void
test_codegen_macro_float_literal_negative(void)
{
    assert_codegen_loaded_out("macro_float_literal_negative",
                              "-2.5\n3.5\n6.25\n-0\n2.5\n0\n");
}

/* gitea #445: the #442 builtin pin survives a macro's reflect/reify round
 * trip (`Ident.builtin`), and a macro can read the field. */
void
test_codegen_macro_ident_builtin_pin_survives(void)
{
    assert_codegen_loaded_out("macro_ident_builtin_pin_survives", "42!\n");
    assert_case_vm_int("macro_ident_builtin_pin_survives", 8);
}

void
test_codegen_macro_ident_builtin_field_read(void)
{
    assert_codegen_loaded_pure("macro_ident_builtin_field_read");
    assert_case_vm_int("macro_ident_builtin_field_read", 10);
}

/* gitea #730: a quoted `defer:` spliced outside a defer body runs on both
 * backends (the refused shape is pinned in test_lang_typecheck). */
void
test_codegen_macro_quoted_defer_outside_defer(void)
{
    assert_codegen_out("macro_quoted_defer_outside_defer", "1\n2\n");
}

/* gitea #730 review: a procedurally reified `with` (its synthesized
 * close-defer) inside a defer body is legal on both backends. */
void
test_codegen_macro_reified_with_in_defer_body(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "macro_reified_with_in_defer_body", &loaded,
                       &diag),
        diag.msg);
    g_cg_expect_out = "1\n2\n";
    assert_codegen_prog(loaded.merged, "macro_reified_with_in_defer_body");
    velo_lang_loaded_free(&loaded);
    (void)remove("velo_mrw.txt");
}

/* gitea #730/#740: a quoted defer in a nested block of a defer body arms and
 * runs at that block's exit. */
void
test_codegen_macro_quoted_nested_defer_in_defer_body(void)
{
    assert_codegen_out("macro_quoted_nested_defer_in_defer_body",
                       "1\n4\n2\n3\n");
}

/* gitea #574's two other shapes: a `parallel for` task reports 3 and a task
 * whose only Domain is in a dead `@if` arm reports 0 (see the case). */
void
test_codegen_task_flags_final_tree(void)
{
    assert_codegen_value("task_flags_final_tree", 30);
}

/* Macro system S3 hygiene (DEC-MACRO-5), reused from the template tier for a
 * binder the macro's OWN CODE constructed (`ast.Let(...)`) rather than one
 * cloned from a `@quote`. */
void
test_codegen_macro_procedural_hygiene_coexist(void)
{
    assert_codegen_loaded_pure("macro_procedural_hygiene_coexist");
}

/* THE ABSOLUTE half of the S3 hygiene pin (the same review-driven pattern as
 * test_codegen_macro_template_hygiene_renames_only_the_template_local): a
 * codegen-parity case is a pure DIFFERENTIAL -- macro evaluation and
 * splicing happen once, in the shared front end, before either backend, so a
 * WRONG rename is wrong identically on both sides and assert_codegen cannot
 * see it. Loaded through the real loader (needs `from ast import *`), then
 * emitted directly and inspected for the mangled name AND the caller's
 * untouched plain one. */
void
test_codegen_macro_procedural_hygiene_renames_only_the_macro_local(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "macro_procedural_hygiene_coexist", &loaded,
                       &diag),
        diag.msg);

    static char text[400000];
    emit_c_text(loaded.merged, text, sizeof text);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "___X___"),
        "the macro's own constructed local must read back hygienically "
        "renamed");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "tmp = ((int64_t)1)"),
        "the caller's own local must read back UNRENAMED — the whole claim "
        "hygiene makes");

    velo_lang_loaded_free(&loaded);
}

/* Macro codegen MC-S1 (docs/macro-codegen-design.md DEC-MC-4, F2's
 * corrected verdict): a `Let` a procedural macro builds is readable by the
 * macro's OWN later statements in the same reified `Block` — run once,
 * read twice, VM==native. */
void
test_codegen_macro_procedural_bind_once_read_twice(void)
{
    assert_codegen_loaded_pure("macro_procedural_bind_once_read_twice");
}

/* Macro codegen MC-S1 (DEC-MC-2): the curated `Fail` statement lets a
 * procedural macro raise the CALLER's own declared error type — reified to
 * the ordinary VELO_AST_FAIL, checked and lowered by the existing arms
 * with no new backend or checker code. VM==native. */
void
test_codegen_macro_procedural_fail_caller_error(void)
{
    assert_codegen_loaded_pure("macro_procedural_fail_caller_error");
}

/* Macro codegen MC-S1 (DEC-MC-3): the curated `Propagate` expression lets a
 * procedural macro consume a fallible conversion, placed at a `Let` root so
 * it lowers natively (native_tryprop_root_ok). VM==native via
 * assert_codegen_loaded_pure, which already hard-fails the whole test if
 * the C backend DECLINES native lowering for either the good- or bad-
 * literal task (codegen_compile_run_driver's "every curated case must be
 * supported"); the explicit second emit below restates that the
 * root-position rule is a PINNED property, not an incidental side effect
 * of the differential passing. */
void
test_codegen_macro_procedural_propagate_at_let_root(void)
{
    assert_codegen_loaded_pure("macro_procedural_propagate_at_let_root");

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "macro_procedural_propagate_at_let_root",
                       &loaded, &diag),
        diag.msg);
    static char text[400000];
    emit_c_text(loaded.merged, text, sizeof text); /* fails loud on decline */
    velo_lang_loaded_free(&loaded);
}

/* Macro codegen MC-S1 (DEC-MC-4's second missing pin, found by the hygiene
 * sweep): TWO invocations of the SAME binder-introducing macro in ONE
 * scope must mint two DIFFERENT `qa___X___<n>` names — `macro_expand_seq`
 * is program-wide and monotonic, but nothing pinned that before this case.
 * The differential (VM==native) proves both invocations read back their
 * own distinct value; this is the ABSOLUTE half it cannot give — a
 * clobbered second name could still happen to compile and run "correctly"
 * on ONE backend while silently redeclaring a C variable, so grep the
 * emitted C directly for two distinct numeric suffixes. */
void
test_codegen_macro_procedural_two_invocations_one_scope(void)
{
    assert_codegen_loaded_pure("macro_procedural_two_invocations_one_scope");

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "macro_procedural_two_invocations_one_scope",
                       &loaded, &diag),
        diag.msg);
    static char text[400000];
    emit_c_text(loaded.merged, text, sizeof text);

    const char *joint = "qa___X___";
    int suffixes[8];
    int n_suffixes = 0;
    const char *p = text;
    while ((p = strstr(p, joint)) != NULL) {
        int val = atoi(p + strlen(joint));
        bool seen = false;
        for (int i = 0; i < n_suffixes; i++) {
            if (suffixes[i] == val) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            TEST_ASSERT_TRUE_MESSAGE(n_suffixes < 8,
                                     "more distinct suffixes than expected");
            suffixes[n_suffixes++] = val;
        }
        p += strlen(joint);
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        2, n_suffixes,
        "two invocations of the same macro must mint two DIFFERENT "
        "hygienic suffixes, not clobber one name");
    velo_lang_loaded_free(&loaded);
}

/* Macro system S3's reachability closure (review-caught): a struct method
 * calling an ordinary top-level task, exercised through a `@macro` that has
 * nothing to do with either — see the case's own doc comment in
 * codegen.velo for the concrete false rejection this fixes ("unknown
 * function helper" for a program with nothing wrong in it). */
void
test_codegen_macro_reachable_struct_method_calls_task(void)
{
    assert_codegen_loaded_pure("macro_reachable_struct_method_calls_task");
}

/* Macro system S3's reify depth guard (independently review-caught): a tree
 * well within VELO_ASTVALUE_REIFY_MAX_DEPTH must still reify, splice, and
 * run VM==native — the POSITIVE half of error_macro_reify_too_deep
 * (typecheck.velo), which pins the guard actually refusing an over-deep
 * one. */
void
test_codegen_macro_reify_bounded_deep_tree(void)
{
    assert_codegen_loaded_pure("macro_reify_bounded_deep_tree");
}

/* gitea #273 Blocker 2 (ASan-confirmed heap-use-after-free): assert_codegen
 * runs the VM oracle THEN codegen on the same parsed tree — a SECOND,
 * separate typecheck_impl call over the already-expanded AST — and the
 * macro's `n == 1` no-effect lint fires a NOTE on both checks, since a note
 * is not sticky the way an error is. Before the fix the first check's
 * expansion frame lived on a stack-local pool freed at that ONE
 * typecheck_impl call's end; the second check's note read the freed frame.
 * See the case's own doc comment in codegen.velo for the full repro and the
 * fix. This case's only job is to run clean under ASan — its VM/native
 * ANSWER is an ordinary differential, unaffected by the fix either way. */
void
test_codegen_macro_expansion_recheck_no_effect_lint(void)
{
    assert_codegen("macro_expansion_recheck_no_effect_lint");
}

/* Tensor macro TM-S2 (docs/tensor-macro-design.md DEC-TM-5): a multi-axis
 * subscript `t[i, j]` used to reflect as `Opaque` (astvalue.c's INDEX arm
 * sent any `items.count > 0` there); it now reflects as a curated
 * `MultiIndex(base, indices)`. `axis_count` walks the reflected `indices`
 * with a plain `for` and returns the count as a fresh `Int` — 2 for a
 * rank-2 read. If the INDEX arm still declined to `Opaque`, the macro's
 * `match` would fall to `case _` and return -1 instead: this pin fails
 * loudly, not silently, on a regression to the old behaviour. VM==native,
 * plus the absolute VM value. */
void
test_codegen_macro_multiindex_reflects_and_walks(void)
{
    assert_codegen_loaded_pure("macro_multiindex_reflects_and_walks");
    assert_case_vm_int("macro_multiindex_reflects_and_walks", 2);
}

/* Tensor macro TM-S2 (DEC-TM-5): the BUILD direction. `read2` constructs
 * `MultiIndex(a, [i, j])` directly and splices it; `reify_expr`'s
 * MultiIndex arm turns it into an ordinary rank-N INDEX node lowered by the
 * EXISTING native/VM subscript arms — no checker or backend change. `t`
 * holds `i*10+j` at `(i, j)`; `@read2(t, 1, 2)` must read 12. VM==native,
 * plus the absolute VM value; also run through `tools/parity-asan.sh`. */
void
test_codegen_macro_multiindex_builds_and_splices(void)
{
    assert_codegen_loaded_pure("macro_multiindex_builds_and_splices");
    assert_case_vm_int("macro_multiindex_builds_and_splices", 12);
}

/* Tensor macro TM-S2 (DEC-TM-5): the ROUND TRIP. `roundtrip` matches its
 * argument as `MultiIndex(base, indices)` and immediately reconstructs
 * `MultiIndex(base, indices)` from the fields it just read — reflect_expr
 * and reify_expr on the same shape, back to back. `t[1, 2]` read directly
 * must equal the same read through the round trip: 12 * 1000 + 1 = 12001
 * (0 - 1 on any divergence). VM==native, plus the absolute VM value. */
void
test_codegen_macro_multiindex_round_trip(void)
{
    assert_codegen_loaded_pure("macro_multiindex_round_trip");
    assert_case_vm_int("macro_multiindex_round_trip", 12001);
}

/* Macro system S4 (docs/macros-design.md DEC-MACRO-6), TEMPLATE tier: a bare
 * `@add_greet` decorator above a struct injects a fixed, non-parametric
 * method via `@quote: def ...` (parse_meta_quote_block's decl shape) —
 * checked and lowered exactly like a hand-written method, VM==native. */
void
test_codegen_macro_item_template_method(void)
{
    assert_codegen_loaded_pure("macro_item_template_method");
}

/* Macro system S4, PROCEDURAL tier — the `@derive` generalization's
 * flagship shape: a macro receives the decorated struct reflected as a
 * `StructDecl` and constructs one method per field, entirely in ordinary
 * velo run on the S3 sub-VM. */
void
test_codegen_macro_item_procedural_getters(void)
{
    assert_codegen_loaded_pure("macro_item_procedural_getters");
}

/* Task item macros (gitea #50 TM-S3, docs/tensor-macro-design.md DEC-TM-7):
 * a PROCEDURAL item macro decorating a TASK reflects it as a `TaskDecl`
 * (the new reflect direction) and returns `List[TaskDecl]`, appended as a
 * fresh top-level sibling — never replacing the decorated task. The
 * absolute value (not just VM==native) pins that `foo`'s own result AND
 * the injected `foo_double`'s both land in the right place: 4*10 + 8. */
void
test_codegen_macro_item_task_inject_double(void)
{
    assert_codegen_loaded_pure("macro_item_task_inject_double");
    assert_case_vm_int("macro_item_task_inject_double", 48);
}

/* gitea #635: the bridge's curated layouts come from the `ast` module's own
 * names -- a user `type Type` / `enum Pattern` / `enum UnOp` (names `ast`
 * fields use) leave an item macro and an expression macro unchanged. */
void
test_codegen_macro_bridge_user_shadows_ast_names(void)
{
    assert_codegen_loaded_pure("macro_bridge_user_shadows_ast_names");
    assert_case_vm_int("macro_bridge_user_shadows_ast_names", 107);
}

/* `Param.mutable` (gitea #50 TM-S3's one additive field on the curated
 * `Param`): a task item macro must read a `mut` parameter's flag correctly
 * — `combine`'s single `mut` parameter must make the injected sibling
 * return exactly 1, not 0 (stuck False) or 2 (miscounted). */
void
test_codegen_macro_item_task_mutable_param(void)
{
    assert_codegen_loaded_pure("macro_item_task_mutable_param");
    assert_case_vm_int("macro_item_task_mutable_param", 1);
}

/* `Param.mutable`'s REIFY half (review-caught Should-fix): the reflect-side
 * pin above never feeds a reflected `mut` Param back into a NEW TaskDecl's
 * own params, so it cannot see `reify_param_list_into` silently dropping
 * the flag. `mirror` reuses the decorated task's own `mut` parameter
 * UNCHANGED in its injected sibling, so a dropped flag is a COMPILE ERROR
 * in the sibling's own body (mutating an "immutable" parameter), not a
 * merely wrong number. */
void
test_codegen_macro_item_task_mutable_param_reify(void)
{
    assert_codegen_loaded_pure("macro_item_task_mutable_param_reify");
    assert_case_vm_int("macro_item_task_mutable_param_reify", 34);
}

/* `Param.keyword_only`/`has_default`/`is_vararg` + `TaskDecl.doc` (gitea
 * #50 TM-S7, docs/tensor-macro-design.md DEC-TM-9 -- the field-closure step
 * that lets `@autograd` reach exact parity with the C `@grad` builtin's own
 * refusal surface). Five REFLECT pins, each isolating one field: a
 * keyword-only parameter, a defaulted one, a `*args` one (`is_vararg` is an
 * EXTENSION past the two fields DEC-TM-9 itself named — closing the third
 * shape `@grad`'s own combined check also covers), a task's own docstring
 * read back verbatim (quotes included), and a docless task's `doc`
 * defaulting to empty. */
void
test_codegen_macro_item_task_keyword_only_reflect(void)
{
    assert_codegen_loaded_pure("macro_item_task_keyword_only_reflect");
    assert_case_vm_int("macro_item_task_keyword_only_reflect", 1);
}

void
test_codegen_macro_item_task_has_default_reflect(void)
{
    assert_codegen_loaded_pure("macro_item_task_has_default_reflect");
    assert_case_vm_int("macro_item_task_has_default_reflect", 1);
}

void
test_codegen_macro_item_task_is_vararg_reflect(void)
{
    assert_codegen_loaded_pure("macro_item_task_is_vararg_reflect");
    assert_case_vm_int("macro_item_task_is_vararg_reflect", 1);
}

void
test_codegen_macro_item_taskdecl_doc_reflect(void)
{
    assert_codegen_loaded_pure("macro_item_taskdecl_doc_reflect");
    assert_case_vm_int("macro_item_taskdecl_doc_reflect", 1);
}

void
test_codegen_macro_item_taskdecl_doc_reflect_empty(void)
{
    assert_codegen_loaded_pure("macro_item_taskdecl_doc_reflect_empty");
    assert_case_vm_int("macro_item_taskdecl_doc_reflect_empty", 1);
}

/* `TaskDecl.is_async` (gitea #50 TM-S7, DEC-TM-9 review follow-up): closes
 * the genuine permissiveness gap a review found -- an async task with no
 * parking construct silently reified into `@grad`'s VJP walk (see
 * grad_async_task, test_meta_grad_refusals). */
void
test_codegen_macro_item_taskdecl_is_async_reflect(void)
{
    assert_codegen_loaded_pure("macro_item_taskdecl_is_async_reflect");
    assert_case_vm_int("macro_item_taskdecl_is_async_reflect", 10);
}

/* REVIEW-CAUGHT BLOCKER (gitea #50 TM-S3): a task decorated by an item
 * macro and reachable from a DIFFERENT macro's own body used to fail its
 * unrelated caller's private sub-program build ("unknown attribute") —
 * macro_build_subprogram's macro_strip_unresolvable_decl_metas call
 * covered only STRUCT_DECL/ENUM_DECL clones before a task could legally
 * carry such a decorator at all. Fixed by adding TASK_DECL to that same
 * clone-time strip. */
void
test_codegen_macro_item_task_reachable_from_another_macro(void)
{
    assert_codegen_loaded_pure("macro_item_task_reachable_from_another_macro");
    assert_case_vm_int("macro_item_task_reachable_from_another_macro", 1);
}

/* Tensor macro TM-S4 (docs/tensor-macro-design.md DEC-TM-6): the REFLECT
 * direction of `Type.extents: List[Expr]`. `describe_tensor` reflects a
 * `Tensor[F32, [2, 3]]` parameter, reads the dtype's name length out of
 * `args` and folds `extents` (matched as curated `Int`s) into a single
 * digit-weighted integer — a lossy encoding (extents empty, or the shape
 * folded into `args` instead) would either not compile or read 0.
 * F32 (len 3) * 1000 + weighted([2, 3])=23 -> 3023. */
void
test_codegen_macro_type_tensor_reflects_dtype_and_extents(void)
{
    assert_codegen_loaded_pure("macro_type_tensor_reflects_dtype_and_extents");
    assert_case_vm_int("macro_type_tensor_reflects_dtype_and_extents", 3023);
}

/* Tensor macro TM-S4 (DEC-TM-6): BUILD/REIFY and the ROUND TRIP — reflect a
 * `Tensor[F32, [2, 3]]` parameter's `Type`, then reconstruct one from the
 * very `name`/`args`/`extents` fields just read (the `MultiIndex`
 * round-trip case's shape) and give an injected sibling a parameter of
 * that type. `reify_type`'s `extents` arm must re-wrap them in a fresh
 * `[...]` list for the checker to accept the SAME real `Tensor[F32, [2,
 * 3]]` value at the call site — a shape mismatch would be a compile error,
 * not a wrong number. Original returns 7, round-tripped sibling returns
 * 42: 7*10+42=112 pins both landed. */
void
test_codegen_macro_type_tensor_builds_and_round_trips(void)
{
    assert_codegen_loaded_pure("macro_type_tensor_builds_and_round_trips");
    assert_case_vm_int("macro_type_tensor_builds_and_round_trips", 112);
}

/* Tensor macro TM-S4 (DEC-TM-6), ADDITIVITY: the pre-existing two-argument
 * `Type(name, args)` constructor — every item-macro case already in this
 * tree uses exactly this shape — must still compile and reify correctly
 * now that `Type` carries a third, defaulted `extents` field. */
void
test_codegen_macro_type_plain_additive(void)
{
    assert_codegen_loaded_pure("macro_type_plain_additive");
    assert_case_vm_int("macro_type_plain_additive", 5);
}

/* Tensor macro TM-S4 (DEC-TM-6): a rank-1 `Tensor[F32, [4]]` and a
 * differently-shaped, differently-typed `Tensor[I32, [2, 2]]` must reflect
 * DISTINCTLY — not a hardcoded or collapsed shape (extent order itself is
 * pinned separately by test_codegen_macro_type_tensor_reflects_dtype_and_
 * extents's `[2, 3]`, since this case's own `[2, 2]` is order-symmetric).
 * 310004 and 320022, combined as rank1*1000000 + rank2 = 310004320022. */
void
test_codegen_macro_type_tensor_distinct_shapes(void)
{
    assert_codegen_loaded_pure("macro_type_tensor_distinct_shapes");
    assert_case_vm_int("macro_type_tensor_distinct_shapes", 310004320022LL);
}

/* Macro hardening MHF-S4 (DEC-MHF-4): a procedural item macro's bracket
 * arguments bind trailing `Expr` parameters — the analogous widening for
 * the item tier to what MHF-S2 did for expression/statement macros'
 * `StructDecl` parameter, mirrored the other direction (here the FIRST
 * parameter is the reflected struct and the REST are ordinary call
 * arguments, reflected into the same pools). */
void
test_codegen_macro_item_bracket_arg(void)
{
    assert_codegen_loaded_pure("macro_item_bracket_arg");
}

/* Macro hardening MHF-S4's open question, ANSWERED: a generic struct
 * decorated with a bracket-arg procedural item macro needs no special-case
 * guard — probed, then pinned here, mirroring MHF-S2's own generic-struct
 * finding for the expression-macro tier at the one new axis MHF-S4 adds. */
void
test_codegen_macro_item_bracket_arg_generic(void)
{
    assert_codegen_loaded_pure("macro_item_bracket_arg_generic");
}

/* gitea #145 (docs/macros-design.md DEC-MACRO-11): a bracket parameter's
 * DEFAULT, omitted and supplied, through the one binding rule. The default
 * is SURFACE SYNTAX (reflected, never evaluated), which is what makes a
 * bare `@describe` and `@describe["<"]` the same expansion rather than two
 * code paths.
 *
 * EACH OF THE FOUR #145 CASES CARRIES AN ABSOLUTE assert_case_vm_int, and
 * that is not belt-and-braces — it is the ONLY thing that pins them.
 * `velo_ast_bind_call` is ONE function BOTH backends consume, so a bug in
 * the binding rule produces the SAME wrong answer on each: MEASURED by
 * review, a keyword loop that ignores the parameter NAME makes
 * macro_item_bracket_mixed_kw print `}b{` and a truncated variadic makes
 * macro_item_bracket_keyword_vararg print `c+a`, and BOTH pass a full
 * assert_codegen suite (1127/0) and `tools/parity.sh`. Each case's main
 * therefore returns a per-arm BIT of a golden checksum; only the
 * syntax-default neuter is visible differentially (it is a compile
 * refusal). This is the "a suite that cannot fail" shape, caught before it
 * shipped. */
void
test_codegen_macro_item_bracket_default(void)
{
    assert_codegen_loaded_pure("macro_item_bracket_default");
    assert_case_vm_int("macro_item_bracket_default", 3);
}

/* gitea #145 (DEC-MACRO-11): a keyword-bound bracket argument and a
 * trailing `*rest: Expr` variadic collecting 0, 1 and 3 elements — the
 * shapes a "bind keywords positionally" or a "take the first element"
 * binder would each get wrong. */
void
test_codegen_macro_item_bracket_keyword_vararg(void)
{
    assert_codegen_loaded_pure("macro_item_bracket_keyword_vararg");
    assert_case_vm_int("macro_item_bracket_keyword_vararg", 15);
}

/* gitea #145 (DEC-MACRO-11): positional-then-keyword, and two keywords
 * given in the WRONG order relative to the parameter list — which must
 * still land on the parameters they NAME. */
void
test_codegen_macro_item_bracket_mixed_kw(void)
{
    assert_codegen_loaded_pure("macro_item_bracket_mixed_kw");
    assert_case_vm_int("macro_item_bracket_mixed_kw", 3);
}

/* gitea #145 (DEC-MACRO-11): the same binding rule at the expression
 * (procedural) and TEMPLATE tiers — the template tier gained defaults and
 * keyword binding for free once macro_hole_fill read the bound result
 * instead of the call's own argument list. */
void
test_codegen_macro_arg_default_keyword_vararg(void)
{
    assert_codegen_loaded_pure("macro_arg_default_keyword_vararg");
    assert_case_vm_int("macro_arg_default_keyword_vararg", 63);
}

/* Macro system S4 composes with `@derive` on the same struct — the ordering
 * fix (synthesize_item_macros runs BEFORE synthesize_derived_methods,
 * stripping the item-macro's own decorator first) that makes this not fail
 * with "unknown attribute". */
void
test_codegen_macro_item_compose_with_derive(void)
{
    assert_codegen_loaded_pure("macro_item_compose_with_derive");
}

/* Macro system S4 hygiene: an item macro's injected code is re-homed onto
 * the DECORATED STRUCT's module (not the macro's own defining module, unlike
 * an expression/statement macro's splice) — the common case of a macro,
 * helper and struct sharing one file must resolve cleanly. */
void
test_codegen_macro_item_hygiene_private_helper(void)
{
    assert_codegen_loaded_pure("macro_item_hygiene_private_helper");
}

/* Macro hardening MHF-S1 (docs/macro-hardening-design.md DEC-MHF-5): a
 * fallible `-> Expr ! MacroError` signature must not, by itself, change how
 * a SUCCESSFUL expansion behaves -- `safe_div` never reaches its `fail` arm
 * here, and must still fold away and run VM==native. */
void
test_codegen_macro_fallible_ok(void)
{
    assert_codegen_loaded_pure("macro_fallible_ok");
}

/* Macro hardening MHF-S2 (docs/macro-hardening-design.md DEC-MHF-1/2): a
 * PROCEDURAL macro's `StructDecl`-typed parameter, resolved and reflected
 * by the OUTER checker at the invocation before the sub-VM runs, must fold
 * away and run VM==native -- the query_as-unblocking capability. */
void
test_codegen_macro_struct_fields(void)
{
    assert_codegen_loaded_pure("macro_struct_fields");
}

/* MHF-S2's generics behavior (established, not guessed, by a throwaway
 * build -- see the case's own doc): a bare-name reference to a GENERIC
 * struct's original declaration is admitted, mirroring S4's item-macro
 * path, which reflects a generic struct's fields with no special-case
 * refusal today. */
void
test_codegen_macro_struct_fields_generic(void)
{
    assert_codegen_loaded_pure("macro_struct_fields_generic");
}

/* The `query_as` prerequisite: a field annotated `str | None` reflects as
 * `Type(name="str", args=[], nullable=True)` through the SAME
 * `ast.reflect_type` an MHF-S2 macro already walks, so a procedural macro can
 * distinguish a NULL-able field from a plain one. assert_case_vm_int pins the
 * ABSOLUTE reflected text (review Should-fix #5): the VM==native differential
 * alone cannot tell a correct reflection from one that reads the wrong slot or
 * hardcodes a held-type name that happens to match, since both backends would
 * then agree on the same wrong text. */
void
test_codegen_macro_struct_fields_nullable_arg(void)
{
    assert_codegen_loaded_pure("macro_struct_fields_nullable_arg");
    assert_case_vm_int("macro_struct_fields_nullable_arg", 1);
}

/* The `query_as` shape IN MINIATURE (typecheck.c's dead-generic-struct
 * drop): a macro references a generic struct with methods only as `ast` DATA,
 * so the macro sub-program clones it with no instantiation anywhere.
 *
 * Two independent checks: assert_codegen_loaded_pure gives the ordinary
 * VM==native differential (it must fold away and run at all); the emitted-C
 * grep is the ABSENCE half of the drop's soundness claim ("dead => not
 * emitted"), which a differential alone cannot see. `___G___` is codegen's
 * generic-instantiation mangle infix (emit_mangle_ctype / mangle_ctype_walk),
 * so `Holder___G___` is common to any concrete instantiation and cannot
 * appear in the program's prose. */
void
test_codegen_macro_dead_generic_never_instantiated(void)
{
    assert_codegen_loaded_pure("macro_dead_generic_never_instantiated");
    assert_case_vm_int("macro_dead_generic_never_instantiated", 0);

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "macro_dead_generic_never_instantiated",
                       &loaded, &diag),
        diag.msg);
    static char text[600000];
    emit_c_text(loaded.merged, text, sizeof text);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_NULL_MESSAGE(
        strstr(text, "Holder___G___"),
        "a dead, never-instantiated generic leaked a monomorphization into "
        "the emitted C — the drop must be silent, not merely non-fatal");
}

/* Macro codegen MC-S2 (gitea #39 dogfood closer, docs/macro-codegen-
 * design.md): `@query_as` expands successfully over a well-formed SELECT
 * and its GENERATED `Stmt` body embeds the validated `pq.exec_params`
 * call -- inspected as TEXT (no compile+link against libpq needed, unlike
 * assert_codegen_loaded_pure/assert_codegen_loaded, neither of which this
 * case can use: `pq` is an `@extern` module, so the VM oracle needs libffi
 * AND the generated C needs `-lpq`, which this harness's own
 * codegen_compile_run_driver doc says is not wired yet -- "the first one
 * that does will fail here with a missing symbol ... Add the same seam
 * then"; MC-S2 did not add it, see the slice's own report for why).
 * `tools/parity.sh`/`tools/parity-asan.sh` on `examples/query_as_demo.velo`
 * (and, for the FULL body, `query_as_full_body` below) are the full
 * compiled-and-RUN proof.
 *
 * This case doubles as the regression pin for a separate, more severe
 * finding from the same dogfood: emitting this exact program used to
 * SEGFAULT the front end while compiling `query_as`'s own compile-time
 * body (which calls into `sqlparse`'s `_Lexer`/`_Parser` struct methods) —
 * see compiler.c's, codegen.c's and codegen_gate.c's own comments on the
 * `aux`-field collision this pins (an ATTR-callee CALL node's `aux` is
 * overloaded between an ordinary struct method's receiver index and a
 * tensor builtin call kind). */
void
test_codegen_query_as_expands(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "query_as_expands", &loaded, &diag),
        diag.msg);

    /* MC-S2 finding (reported, not silently worked around -- see the
     * slice's own report): `velo_lang_codegen_c` is "self-sufficient by
     * contract" and type-checks its input itself (main_lang.c's own comment on
     * `lang_front_end`), so `emit_c_text` below normally needs no separate
     * check first. But a stdlib witness struct (one generic-typed field, so
     * a caller whose row struct has no such field still gives that generic
     * a concrete instantiation) exposed a genuine front-end idempotency gap:
     * checked ONCE, purely inside codegen_c's own internal check, this
     * exact program's native-lowering gate wrongly declines the whole
     * program ("the C backend cannot natively compile this program"); run
     * through the REAL entry point instead (`velo_lang_typecheck_types`,
     * as `main_lang.c`'s `lang_front_end` always does BEFORE calling
     * `velo_lang_codegen_c`, discarding the recorded types the same way),
     * it passes -- confirmed with a standalone repro outside this harness.
     * So the CLI (`velo --emit-c`, and every ctest gate that shells out to
     * the real binary) never sees this; only a harness that calls
     * `velo_lang_codegen_c` DIRECTLY on a freshly loaded, never-checked
     * tree can. Priming the tree here matches what the shipping CLI
     * actually does, rather than papering over a real front-end
     * discrepancy that is not this slice's to fix (a checker-idempotency
     * bug, out of MC-S2's scope). */
    velo_lang_typeinfo_t *prime_types = NULL;
    velo_lang_eval_diag_t prime_diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_lang_typecheck_types(loaded.merged, &prime_diag, &prime_types),
        prime_diag.msg);
    velo_lang_typeinfo_free(prime_types);

    static char text[600000];
    emit_c_text(loaded.merged, text, sizeof text);

    /* review Should-fix #4: `strstr(text, "PQexecParams")` alone is
     * satisfied by a bare `import pq` (the @extern wrapper is emitted
     * unconditionally, prototype + definition, regardless of whether
     * anything calls it) -- vacuous with respect to what this case claims.
     * Two independent, non-vacuous checks instead: the SQL literal itself
     * must reach the output (absent unless query_as's generated body
     * actually embeds `sql`), and PQexecParams' wrapper's own
     * NAME-MANGLED CALL SITE (velo_user_pq___M___exec_params, the mangled
     * cross-module reference `hae`'s generated body makes) must appear --
     * distinct from the wrapper's own prototype+definition, which exist
     * whether or not anything calls it. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "SELECT id, nimi FROM kayttajat WHERE id = $1"),
        "query_as's generated body must embed the validated SQL literal");

    /* baseline MEASURED (a program that `import pq` and never calls
     * exec_params): exactly 2 occurrences (the wrapper's own prototype +
     * definition, emitted unconditionally by the merge). A THIRD is the
     * real call site query_as's generated body must have spliced in --
     * unaffected by the rest of the generated body (the status/ntuples
     * checks and column reads) also calling other `pq` wrappers. */
    int occurrences = 0;
    const char *p = text;
    while ((p = strstr(p, "velo_user_pq___M___exec_params")) != NULL) {
        occurrences++;
        p += 1;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        3, occurrences,
        "expected exactly 3 occurrences of the mangled exec_params symbol "
        "(prototype + definition + query_as's own generated call site)");

    velo_lang_loaded_free(&loaded);
}

/* Macro codegen MC-S2 (docs/macro-codegen-design.md §4/§7): `@query_as`'s
 * FULL generated body -- text-inspected the same way test_codegen_
 * query_as_expands is (see that test's own comment for why: `pq` is
 * `@extern`, and this harness cannot link `-lpq`). Checks that every
 * generated call site this slice added actually reached the output:
 * result_status/ntuples (the status/row-count checks), clear (the
 * status-fail path, the ntuples-fail path, and the success path -- three
 * call sites), get_value (three columns: id, nimi, email) and is_null
 * (the one `str | None` column, email). The REAL compiled-and-RUN
 * proof, including the one property text inspection cannot see (that
 * `pq.clear` truly runs, leaking nothing under ASan on every path), is
 * `tools/parity.sh`/`tools/parity-asan.sh` run by hand against this exact
 * case (see the slice's own report). */
void
test_codegen_query_as_full_body(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "query_as_full_body", &loaded, &diag),
        diag.msg);

    /* See test_codegen_query_as_expands's own comment: priming with a
     * separate velo_lang_typecheck_types call first matches what the
     * shipping CLI always does before calling velo_lang_codegen_c. Kept
     * so the two tests do not silently diverge. */
    velo_lang_typeinfo_t *prime_types = NULL;
    velo_lang_eval_diag_t prime_diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_lang_typecheck_types(loaded.merged, &prime_diag, &prime_types),
        prime_diag.msg);
    velo_lang_typeinfo_free(prime_types);

    static char text[600000];
    emit_c_text(loaded.merged, text, sizeof text);

    /* Two independent substrings, not one: this SQL literal is long enough
     * that clang-format's readability pass (emit_c_text's own doc) splits
     * it into adjacent C string literals across a line break, at a point
     * this test does not control -- a single strstr spanning the split
     * would be a formatter-version-fragile assertion. */
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "SELECT id, nimi, email, score, age, weight"),
        "query_as's generated body must embed the validated SQL literal "
        "(head)");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "kayttajat WHERE id = $1"),
        "query_as's generated body must embed the validated SQL literal "
        "(tail)");

    /* Six columns (id: int, nimi: str, email: str | None, score:
     * float, age: int | None, weight: float | None) -- every row of
     * the v1 type table in one struct (Should-fix #2, independent
     * review): six get_value calls, one is_null call per `| None` column
     * (three of them), and pq.clear now sits at exactly THREE call sites
     * (the status-check fail, the ntuples-check fail, and the ONE
     * unconditional clear between the raw-read pass and the conversion
     * pass) -- the REVIEW BLOCKER fix moved the clear that used to sit on
     * the SUCCESS path (after the conversions) to BEFORE them instead, so
     * a `Propagate` conversion's early return never has a live result to
     * leak; see queryas.velo's own comment on `query_as`. */
    struct {
        const char *symbol;
        int want; /* prototype + definition + this many real call sites */
    } checks[] = {
        {"velo_user_pq___M___exec_params", 2 + 1},
        {"velo_user_pq___M___result_status", 2 + 1},
        {"velo_user_pq___M___ntuples", 2 + 1},
        {"velo_user_pq___M___clear", 2 + 3},
        {"velo_user_pq___M___get_value", 2 + 6},
        {"velo_user_pq___M___is_null", 2 + 3},
    };
    for (size_t k = 0; k < sizeof checks / sizeof checks[0]; k++) {
        int occurrences = 0;
        const char *p = text;
        while ((p = strstr(p, checks[k].symbol)) != NULL) {
            occurrences++;
            p += 1;
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(checks[k].want, occurrences,
                                      checks[k].symbol);
    }

    /* The REVIEW BLOCKER's own property, checked POSITIONALLY -- a total
     * clear-call COUNT alone (above) cannot tell "clear before convert"
     * apart from "clear after convert" with the same three call sites, so
     * a regression that moved the success-path clear back onto the
     * `Propagate` exits (the original leak) would pass the count check
     * unchanged. Anchored on the LAST `pq.get_value` CALL SITE (never a
     * `qa_r<n>` NAME: every local is declared -- `= NULL` -- at the TOP of
     * the function regardless of where it is ASSIGNED, so a name-based
     * anchor lands on the declaration, before even the status/ntuples
     * checks, and silently proved nothing -- caught by planting the
     * original leak in a scratch copy and watching this check pass
     * anyway). `get_value` is called exactly once per column, in column
     * order, so its LAST call site is textually after every raw read; a
     * real `pq.clear` call, then `velo_cgint_eu` (the `int(...)!`
     * conversion helper) must both follow it -- proving every raw read
     * happens BEFORE the one unconditional clear, which happens BEFORE
     * any fallible conversion. */
    const char *last_get_value = NULL;
    {
        /* "= velo_user_pq___M___get_value(" -- an ASSIGNMENT, matching
         * only a real call site (`qa_r<n>___X___<m> = ...`), never the
         * wrapper's own prototype or definition (`velo_cgstr
         * *velo_user_pq___M___get_value(...)`, no `=` immediately
         * before the name) -- which, unqualified, is what made the
         * first version of this anchor land on the DEFINITION (emitted
         * AFTER `hae_kayttaja`'s own body) instead of the last real
         * call, silently proving nothing. */
        const char *p = text;
        while ((p = strstr(p, "= velo_user_pq___M___get_value(")) != NULL) {
            last_get_value = p;
            p += 1;
        }
    }
    TEST_ASSERT_NOT_NULL_MESSAGE(last_get_value,
                                 "at least one pq.get_value call site");
    const char *clear_pos = strstr(last_get_value, "velo_user_pq___M___clear(");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        clear_pos, "pq.clear must appear after every raw column read");
    const char *conv_pos = strstr(clear_pos, "velo_cgint_eu");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        conv_pos, "the int(...)! conversion must appear after pq.clear, "
                  "never before it");

    velo_lang_loaded_free(&loaded);
}

/* MHF-S2's residual SCOPE risk (DEC-MHF-2's own risk note): a dotted
 * `mod.Name` argument names a struct declared in ANOTHER module --
 * resolved via module_member_struct under the INVOCATION's own module,
 * never the macro's. Needs a real (non-stdlib) sibling file, so this is
 * hand-rolled rather than a single-file `.velo` @case (velo_case_load only
 * ever writes ONE temp file — see test_velo_load.h's own doc). */
void
test_codegen_macro_struct_fields_dotted(void)
{
    static const char *const lib_src =
        "\"\"\"MHF-S2 cross-module fixture: the struct lives here.\"\"\"\n"
        "struct Product:\n"
        "    \"\"\"A product row.\"\"\"\n"
        "    sku: str\n"
        "    price: int\n";
    static const char *const main_src =
        "\"\"\"MHF-S2 cross-module fixture: the macro is invoked here, with "
        "a dotted argument naming a struct declared in the sibling module "
        "above.\"\"\"\n"
        "from ast import *\n"
        "import velo_mhfs2_dotted_lib\n"
        "\n"
        "@macro\n"
        "task field_names(row: StructDecl) -> Expr:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut names: List[str] = []\n"
        "    for f in row.fields:\n"
        "        names.append(f.name + \":\" + f.type_ann.name)\n"
        "    mut lst: List[Expr] = []\n"
        "    mut i = 0\n"
        "    while i < len(names):\n"
        "        lst.append(Str(\"\\\"\" + names[i] + \"\\\"\"))\n"
        "        i = i + 1\n"
        "    return ListLit(lst)\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"sku:str, price:int.\"\"\"\n"
        "    fields = @field_names(velo_mhfs2_dotted_lib.Product)\n"
        "    for f in fields:\n"
        "        print(f)\n"
        "    return 0\n";

    FILE *lib = fopen("velo_mhfs2_dotted_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_mhfs2dotted", &loaded, &diag);
    (void)remove("velo_mhfs2_dotted_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "macro_struct_fields_dotted");
    velo_lang_loaded_free(&loaded);
}

/* The full three-module shape DEC-MHF-2's own risk note names explicitly:
 * the macro DEFINED in one module, INVOKED in a second, naming a struct
 * declared in a THIRD -- resolution must use the INVOCATION's own module
 * scope (tc->cur_mod at the call site), never the macro's defining module.
 * A wrong scope here would resolve by the macro's own imports (which do
 * not import the struct's module at all) and fail to find it, or -- worse
 * — silently succeed by resolving a same-named struct the macro's own
 * module happens to see. */
void
test_codegen_macro_struct_fields_dotted_scope(void)
{
    static const char *const macrolib_src =
        "\"\"\"Module A: defines the macro only -- imports nothing.\"\"\"\n"
        "from ast import *\n"
        "\n"
        "@macro\n"
        "task field_names(row: StructDecl) -> Expr:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut names: List[str] = []\n"
        "    for f in row.fields:\n"
        "        names.append(f.name + \":\" + f.type_ann.name)\n"
        "    mut lst: List[Expr] = []\n"
        "    mut i = 0\n"
        "    while i < len(names):\n"
        "        lst.append(Str(\"\\\"\" + names[i] + \"\\\"\"))\n"
        "        i = i + 1\n"
        "    return ListLit(lst)\n";
    static const char *const modelslib_src =
        "\"\"\"Module C: defines the struct only -- imports nothing.\"\"\"\n"
        "struct Product:\n"
        "    \"\"\"A product row.\"\"\"\n"
        "    sku: str\n"
        "    price: int\n";
    static const char *const main_src =
        "\"\"\"Module B (main): imports the macro from A and the struct's "
        "module from C, invoking A's macro with C's struct -- the "
        "DEC-MHF-2 flagged scope risk.\"\"\"\n"
        "from velo_mhfs2_scope_macrolib import field_names\n"
        "import velo_mhfs2_scope_models\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"sku:str, price:int.\"\"\"\n"
        "    fields = @field_names(velo_mhfs2_scope_models.Product)\n"
        "    for f in fields:\n"
        "        print(f)\n"
        "    return 0\n";

    FILE *ml = fopen("velo_mhfs2_scope_macrolib.velo", "wb");
    TEST_ASSERT_NOT_NULL(ml);
    size_t mln = strlen(macrolib_src);
    TEST_ASSERT_EQUAL_size_t(mln, fwrite(macrolib_src, 1, mln, ml));
    TEST_ASSERT_EQUAL_INT(0, fclose(ml));

    FILE *mo = fopen("velo_mhfs2_scope_models.velo", "wb");
    TEST_ASSERT_NOT_NULL(mo);
    size_t moln = strlen(modelslib_src);
    TEST_ASSERT_EQUAL_size_t(moln, fwrite(modelslib_src, 1, moln, mo));
    TEST_ASSERT_EQUAL_INT(0, fclose(mo));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_mhfs2scope", &loaded, &diag);
    (void)remove("velo_mhfs2_scope_macrolib.velo");
    (void)remove("velo_mhfs2_scope_models.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "macro_struct_fields_dotted_scope");
    velo_lang_loaded_free(&loaded);
}

/* Macro system S4, review-caught Blocker: synthesize_item_macros never set
 * `tc->cur_mod`, so find_visible_macro (which resolves BY tc->cur_mod)
 * checked every struct's decorator against whatever module the band
 * inherited (module 0, main's) instead of the DECORATED STRUCT's own — a
 * false NEGATIVE here (a module using its OWN item macro, once IT is
 * imported by another, stopped resolving), and — more seriously, reproduced
 * separately — a scope LEAK the other direction (a decorator resolving
 * against an import list its own author never had). This is the false-
 * negative half: `lib` defines BOTH `add_greet` and `@add_greet struct
 * Point` in its OWN file; `main` imports only `Point`, never `add_greet`.
 * Before the fix, `@add_greet` on `Point` was rejected as "unknown
 * attribute" the moment this program was compiled from `main`'s side,
 * because DEC-MACRO-8's own rule ("its VISIBILITY at an invocation is the
 * ordinary import scope") was being checked against the WRONG scope. */
void
test_codegen_macro_item_cross_module_own_scope(void)
{
    static const char *const lib_src =
        "\"\"\"Cross-module item-macro fixture: add_greet and the struct it "
        "decorates live in the SAME module.\"\"\"\n"
        "from ast import *\n"
        "\n"
        "@macro\n"
        "task add_greet(sd: StructDecl) -> List[TaskDecl]:\n"
        "    \"\"\"lib's own item macro.\"\"\"\n"
        "    return @quote:\n"
        "        def greet(self) -> str:\n"
        "            return \"hi\"\n"
        "\n"
        "@add_greet\n"
        "struct Point:\n"
        "    \"\"\"Decorated in the SAME module as add_greet.\"\"\"\n"
        "    x: int\n";
    static const char *const main_src =
        "\"\"\"main imports ONLY Point -- never add_greet -- yet the "
        "decorator above must still resolve: it belongs to lib's OWN "
        "import scope, not main's.\"\"\"\n"
        "from velo_xmodmac_lib import Point\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"The injected method must still be reachable.\"\"\"\n"
        "    p: Point = Point(1)\n"
        "    print(p.greet())\n"
        "    return 0\n";

    /* The sibling module the import resolves to, beside the main in the cwd.
     * Its name is unique to this binary, so `ctest -j` shares no collision. */
    FILE *lib = fopen("velo_xmodmac_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_xmodmac", &loaded, &diag);
    (void)remove("velo_xmodmac_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "macro_item_cross_module_own_scope");
    velo_lang_loaded_free(&loaded);
}

/* gitea #151: "importing a task from a module fails unless the caller ALSO
 * imports every error struct in that module's other tasks' error unions."
 *
 * A fallible signature's `A | B` error half desugars to a SYNTHESIZED sum
 * (typecheck.c's errunion_sum_decl) that both backends' existing sum
 * machinery serves. That sum's own `mod_id` used to be inherited from the
 * annotation node it was minted from (derive_node's general rule) — but a
 * task's return-annotation subtree is never re-stamped by the loader's
 * merge (unlike a struct's fields, a protocol's signatures, an enum's
 * methods or a hand-written sum's own variants, each stamped explicitly at
 * its own site in loader.c), so it stayed whatever the parser defaulted it
 * to: module 0, main. A LATER re-check of the same PROGRAM (VM, then
 * codegen; the sum is reused by its minted name) then validated the sum's
 * variants — "sum variant '%.*s' is not a declared struct" — against
 * MAIN's import scope instead of the module that actually wrote `! A | B`,
 * so an unrelated caller had to import every error struct BY NAME even
 * though it never named the fallible task at all.
 *
 * PIN 1 (this case): the caller imports ONLY the fallible, MULTI-error task
 * itself and calls it — never its own error structs. A single-error `! E`
 * never synthesizes a sum (ty_from_annotation only calls errunion_sum_decl
 * for 2+ error types), so this needs `A | B` to exercise the bug at all. */
void
test_codegen_cross_module_fallible_task_without_its_error_structs(void)
{
    static const char *const lib_src =
        "\"\"\"gitea #151 pin 1 fixture: one multi-error fallible task, its "
        "two error structs, nothing else.\"\"\"\n"
        "\n"
        "error struct FrobErrorA:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n"
        "\n"
        "error struct FrobErrorB:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n"
        "\n"
        "task frob(x: int) -> int ! FrobErrorA | FrobErrorB:\n"
        "    \"\"\"d\"\"\"\n"
        "    if x < 0:\n"
        "        fail FrobErrorA(\"negative\")\n"
        "    if x > 1000:\n"
        "        fail FrobErrorB(\"too big\")\n"
        "    return x + 1\n";
    static const char *const main_src =
        "\"\"\"Importer names ONLY the fallible task frob -- never "
        "FrobErrorA/FrobErrorB -- and calls it (gitea #151 pin 1).\"\"\"\n"
        "from velo_c151a_lib import frob\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    _ = frob(5)\n"
        "    return 0\n";

    FILE *lib = fopen("velo_c151a_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_c151a", &loaded, &diag);
    (void)remove("velo_c151a_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged,
                        "cross_module_fallible_task_without_its_error_"
                        "structs");
    velo_lang_loaded_free(&loaded);
}

/* gitea #151, PIN 2 — the exact shape reported: the caller imports a
 * NON-fallible task, while an UNRELATED, uncalled task in the SAME module
 * has a multi-error union the caller never imports. Merging the whole
 * module (loader.c: "merge_program keeps every module's declarations, not
 * the modules") builds `risky`'s signature — and mints its buggy sum —
 * regardless of whether `main` ever reaches it. */
void
test_codegen_cross_module_unrelated_error_union_not_imported(void)
{
    static const char *const lib_src =
        "\"\"\"gitea #151 pin 2 fixture: a non-fallible task, plus an "
        "UNRELATED multi-error fallible task the importer never calls or "
        "imports.\"\"\"\n"
        "\n"
        "error struct RiskyErrorA:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n"
        "\n"
        "error struct RiskyErrorB:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n"
        "\n"
        "task harmless() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return 7\n"
        "\n"
        "task risky(x: int) -> int ! RiskyErrorA | RiskyErrorB:\n"
        "    \"\"\"d\"\"\"\n"
        "    if x < 0:\n"
        "        fail RiskyErrorA(\"negative\")\n"
        "    if x > 1000:\n"
        "        fail RiskyErrorB(\"too big\")\n"
        "    return x + 1\n";
    static const char *const main_src =
        "\"\"\"Importer names ONLY the non-fallible task harmless -- never "
        "risky, never RiskyErrorA/RiskyErrorB (gitea #151 pin 2).\"\"\"\n"
        "from velo_c151b_lib import harmless\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return harmless()\n";

    FILE *lib = fopen("velo_c151b_lib.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_c151b", &loaded, &diag);
    (void)remove("velo_c151b_lib.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged,
                        "cross_module_unrelated_error_union_not_imported");
    velo_lang_loaded_free(&loaded);
}

/* gitea #153: "an alias-imported error struct in a multi-error union is
 * rejected" — `errunion_sum_decl` mints a synthesized error-union sum's
 * variant idents from the struct DECL's own real name + mod_id (settled at
 * mint time, through ty_from_annotation's ordinary scope resolution, which
 * already understands an alias/dotted import). The later sum-variant
 * validation pass used to re-resolve that name BY SCOPE instead
 * (struct_lookup -> velo_ast_reachable_as), which deliberately answers 'no'
 * for a name reached only through an import ALIAS — correct for a
 * hand-written sum, wrong here because the identity was already proven.
 * Fixed by resolving a SYNTHESIZED error-union variant by (name, mod_id)
 * identity instead (module_member_struct) — the SAME match-dispatch bug
 * also showed up in the checker's match-exhaustiveness pass and in the C
 * backend's native_eu_pattern_ok gate, both fixed alongside this one.
 *
 * PIN 1 (this case) is the issue's own repro, almost verbatim: a
 * multi-error union whose variants are named ENTIRELY through import
 * aliases. Both match arms run (the failing and the success call), so the
 * alias names are exercised as both the FAIL payload's type and the match
 * dispatch's pattern type, on both backends. */
void
test_codegen_errunion_alias_variant(void)
{
    static const char *const lib_src =
        "\"\"\"gitea #153 fixture: two error structs for alias/dotted "
        "sum tests.\"\"\"\n"
        "\n"
        "error struct EA:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n"
        "\n"
        "error struct EB:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n";
    static const char *const main_src =
        "\"\"\"gitea #153 pin 1: both variants of a multi-error union named "
        "ENTIRELY through import aliases (the issue's exact repro).\"\"\"\n"
        "from velo_c153a_errs import EA as Alpha, EB as Beta\n"
        "\n"
        "task frob(x: int) -> int ! Alpha | Beta:\n"
        "    \"\"\"d\"\"\"\n"
        "    if x < 0:\n"
        "        fail Alpha(\"negative\")\n"
        "    if x > 1000:\n"
        "        fail Beta(\"too big\")\n"
        "    return x + 1\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    match frob(-1):\n"
        "        case Alpha(msg):\n"
        "            print(\"a\", msg)\n"
        "        case Beta(msg):\n"
        "            print(\"b\", msg)\n"
        "        case v:\n"
        "            print(\"v\", v)\n"
        "    match frob(5):\n"
        "        case Alpha(msg):\n"
        "            print(\"a\", msg)\n"
        "        case Beta(msg):\n"
        "            print(\"b\", msg)\n"
        "        case v:\n"
        "            print(\"v\", v)\n"
        "    return 0\n";

    FILE *lib = fopen("velo_c153a_errs.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_c153a", &loaded, &diag);
    (void)remove("velo_c153a_errs.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "errunion_alias_variant");
    velo_lang_loaded_free(&loaded);
}

/* gitea #153, PIN 2 — the DOTTED form named in the issue: an unaliased
 * `import errs` with the variants spelled `errs.EA` / `errs.EB`. A dotted
 * import is never flat-visible (velo_ast_visible_from's own 'dotted import
 * contributes nothing to flat visibility' rule), so struct_lookup's scope
 * re-resolution fails for this shape exactly as it does for an alias —
 * same root cause, same fix. */
void
test_codegen_errunion_dotted_variant(void)
{
    static const char *const lib_src =
        "\"\"\"gitea #153 fixture: two error structs for alias/dotted "
        "sum tests.\"\"\"\n"
        "\n"
        "error struct EA:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n"
        "\n"
        "error struct EB:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n";
    static const char *const main_src =
        "\"\"\"gitea #153 pin 2: both variants named through a dotted, "
        "UNALIASED module import ('errs.EA' / 'errs.EB').\"\"\"\n"
        "import velo_c153b_errs\n"
        "\n"
        "task frob(x: int) -> int ! velo_c153b_errs.EA | velo_c153b_errs.EB:\n"
        "    \"\"\"d\"\"\"\n"
        "    if x < 0:\n"
        "        fail velo_c153b_errs.EA(\"negative\")\n"
        "    if x > 1000:\n"
        "        fail velo_c153b_errs.EB(\"too big\")\n"
        "    return x + 1\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    match frob(-1):\n"
        "        case velo_c153b_errs.EA(msg):\n"
        "            print(\"a\", msg)\n"
        "        case velo_c153b_errs.EB(msg):\n"
        "            print(\"b\", msg)\n"
        "        case v:\n"
        "            print(\"v\", v)\n"
        "    match frob(5):\n"
        "        case velo_c153b_errs.EA(msg):\n"
        "            print(\"a\", msg)\n"
        "        case velo_c153b_errs.EB(msg):\n"
        "            print(\"b\", msg)\n"
        "        case v:\n"
        "            print(\"v\", v)\n"
        "    return 0\n";

    FILE *lib = fopen("velo_c153b_errs.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_c153b", &loaded, &diag);
    (void)remove("velo_c153b_errs.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "errunion_dotted_variant");
    velo_lang_loaded_free(&loaded);
}

/* gitea #153, PIN 3 — a MIXED union: one variant named through an alias, the
 * other named directly (its real name, imported unaliased). Guards against a
 * fix that special-cases "every variant is an alias" instead of validating
 * each variant independently by its own settled identity. */
void
test_codegen_errunion_mixed_alias_variant(void)
{
    static const char *const lib_src =
        "\"\"\"gitea #153 fixture: two error structs for alias/dotted "
        "sum tests.\"\"\"\n"
        "\n"
        "error struct EA:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n"
        "\n"
        "error struct EB:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n";
    static const char *const main_src =
        "\"\"\"gitea #153 pin 3: a MIXED union -- one variant aliased, the "
        "other named directly.\"\"\"\n"
        "from velo_c153c_errs import EA as Alpha, EB\n"
        "\n"
        "task frob(x: int) -> int ! Alpha | EB:\n"
        "    \"\"\"d\"\"\"\n"
        "    if x < 0:\n"
        "        fail Alpha(\"negative\")\n"
        "    if x > 1000:\n"
        "        fail EB(\"too big\")\n"
        "    return x + 1\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    match frob(-1):\n"
        "        case Alpha(msg):\n"
        "            print(\"a\", msg)\n"
        "        case EB(msg):\n"
        "            print(\"b\", msg)\n"
        "        case v:\n"
        "            print(\"v\", v)\n"
        "    match frob(5):\n"
        "        case Alpha(msg):\n"
        "            print(\"a\", msg)\n"
        "        case EB(msg):\n"
        "            print(\"b\", msg)\n"
        "        case v:\n"
        "            print(\"v\", v)\n"
        "    return 0\n";

    FILE *lib = fopen("velo_c153c_errs.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_c153c", &loaded, &diag);
    (void)remove("velo_c153c_errs.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged, "errunion_mixed_alias_variant");
    velo_lang_loaded_free(&loaded);
}

/* gitea #153, PIN 4 (the negative control) — a HAND-WRITTEN sum over an
 * alias-imported struct must keep being rejected exactly as before: the fix
 * only bypasses scope resolution for a SYNTHESIZED error-union sum
 * (sum->op == VELO_TOK_KW_ERROR); a hand-written `type X = A | B` has no
 * settled mint-time identity to fall back on and must still ask the scope
 * question struct_lookup asks. */
void
test_codegen_hand_written_sum_alias_variant_still_rejected(void)
{
    static const char *const lib_src =
        "\"\"\"gitea #153 fixture: two error structs for alias/dotted "
        "sum tests.\"\"\"\n"
        "\n"
        "error struct EA:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n"
        "\n"
        "error struct EB:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n";
    static const char *const main_src =
        "\"\"\"gitea #153 pin 4 (negative): a HAND-WRITTEN sum over an "
        "alias-imported struct must still be rejected.\"\"\"\n"
        "from velo_c153d_errs import EA as Alpha, EB\n"
        "\n"
        "type Thing = Alpha | EB\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    return 0\n";

    FILE *lib = fopen("velo_c153d_errs.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_c153d", &loaded, &diag);
    (void)remove("velo_c153d_errs.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);

    velo_lang_eval_diag_t tdiag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &tdiag, &types);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_TYPE, rc, tdiag.msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(tdiag.msg, "is an import alias"),
                                 tdiag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* gitea #95/backlog #57(b): "defer-body lowering recursion is unguarded on
 * the checker-less path." The checker already bans a break/continue that
 * would LEAVE a defer body's own governing scope (backlog #56,
 * typecheck.c's `defer_loop_depth`), because emitting such an edge would
 * re-enter the defer-body lowering already on the stack, without bound.
 * Codegen's own mirror of that recursion
 * (lower_eu_defer_bodies_down_to <-> lower_native_stmt_body <->
 * lower_native_stmt) had no equivalent backstop for a compile that skips
 * the checker — closed by defer_body_break_escapes (codegen_stmt.c), which
 * needed a C-LOOP-DEPTH notion codegen did not have (sync_loop_ctx's own
 * `depth` + cg_t's `eu_defer_entry_loop_depth`). A bare "am I emitting a
 * defer" flag was tried and rejected first: it also rejects a break
 * targeting a loop the defer body OPENS ITSELF, which lowers as an
 * ordinary C break and must stay admitted.
 *
 * THIS PIN covers that admitted side (the escaping side has no public
 * entry point to reach on the checker-less path — codegen_emit always
 * type-checks first — so it was instead verified by hand: neutering
 * typecheck.c's `defer_loop_depth` checks in a scratch copy and running
 * `--emit-c` on the #56 repro now declines cleanly with
 * defer_body_break_escapes's own message. A plain `break` directly inside a
 * `defer:` already hit a LATER, unrelated ceiling (`in_eu_defer_body >= 8`,
 * bd66a1a8) before this fix existed, so for that one shape the gain is a
 * specific message and an immediate decline rather than 8 pointless
 * re-emissions first — but `errdefer: break` reaches a shape the ceiling
 * never covers at all: re-lowering an errdefer's body only happens on the
 * ERROR exit, so a `fail` in the same loop re-lowers the break WITHOUT ever
 * recursing into lower_eu_defer_bodies_down_to a second time, and nothing
 * trips the ceiling. Without this fix, `--emit-c` on that shape (checker
 * neutered) exits 0 and emits a `break;` ahead of the fail's own result
 * assignment as unreachable dead code — the native program silently
 * returns its OK value where the VM correctly refuses the program, a
 * silent backend MISLOWERING, not merely a bad message. With the fix, both
 * shapes decline identically.) `break_in_defer_own_loop_ok` /
 * `named_break_in_defer_own_loop_ok`
 * (tests/lang_cases/typecheck.velo) are PROMOTED here from VM-only to a
 * real codegen-parity case now that backlog #57(a) (codegen's defer-body
 * local collection) has separately landed (e5e4d86) — until now nothing
 * ran the C backend's defer_body_break_escapes arm with a loop inside a
 * defer body AT ALL. */
void
test_codegen_defer_own_loop_break_ok(void)
{
    assert_codegen_in_group("typecheck", "break_in_defer_own_loop_ok");
}

void
test_codegen_defer_own_loop_named_break_ok(void)
{
    assert_codegen_in_group("typecheck", "named_break_in_defer_own_loop_ok");
}

/* Backlog: "An out-of-range index into a List[Tuple[...]] SEGFAULTS natively
 * where the VM faults cleanly" (found reviewing LG-S2). lower_slot_read_open's
 * CT_TUPLE arm derefs a container slot unconditionally as the tuple's
 * minted-pointer type; a fallible get() (a list/dict index, or pop()) latches
 * *velo__err and returns 0 on failure, and dereferencing that 0 segfaults
 * before assert_codegen's driver ever gets a result line — this differential
 * is what a segfault fails as, since the native side produces no comparable
 * output at all. velo_cg_slot_guard (cgobj.h) fixes it: an ordinary
 * function call, so it composes in any expression position (unlike this
 * fix's first version, an arg-sequencing temp whose declaration only
 * lower_native_stmt emits — see the fourth pin below, which exists because
 * review caught exactly that hole). Each of the three pins below exercises
 * one of the sites that shared the unconditional-deref shape. */
void
test_codegen_native_tuple_list_oob_index_faults(void)
{
    assert_codegen("native_tuple_list_oob_index_faults");
}
void
test_codegen_native_tuple_dict_missing_key_faults(void)
{
    assert_codegen("native_tuple_dict_missing_key_faults");
}
void
test_codegen_native_tuple_list_pop_empty_faults(void)
{
    assert_codegen("native_tuple_list_pop_empty_faults");
}
/* The regression this fix's first version shipped, caught by review: a
 * CT_TUPLE list-index read in a non-statement expression position (here, an
 * async `while` loop's own CONDITION, inside a `with Domain()` body with a
 * spawn/await — the shape that forces async/goto lowering) referenced an
 * undeclared arg-sequencing temp under the temp-based guard, because that
 * temp's declaration is emitted only by lower_native_stmt and a loop
 * condition lowers outside it. The read here never faults (always in
 * range), so this pins that the construct still LOWERS AND RUNS to an
 * absolute answer — not merely that it avoids a compile error. */
void
test_codegen_native_tuple_list_index_in_async_while_cond(void)
{
    assert_codegen("native_tuple_list_index_in_async_while_cond");
}

/* gitea #44: a refinement DECLARATION does not stop a program lowering.
 *
 * Erasure is the whole design — a refined type keeps its base's kind, so no
 * emitter has an arm for it — but program_is_native's decl loop closes with a
 * catch-all decline, so the kind still has to be skipped BY NAME. Neutering
 * that arm makes this case fail with "declaration kind not lowered natively",
 * which is what it exists to catch. */
void
test_codegen_refine_erases(void)
{
    assert_codegen("refine_erases_native");
    /* #737: a generic at a refined type keeps the refinement (clone's
     * List[T] param and the T result). PLANT: drop the t.refine arm of
     * type_to_annotation -> the VM faults "expects List[int], got List[Pos]".
     */
    assert_codegen_out("refine_generic_instantiation", "3\n3\n7\n");
    /* PLANT: garg_same back to inst_type_same -> the second instantiation
     * is refused (one clone, spelled by the first call site). */
    assert_codegen_out("refine_generic_mixed_instantiation", "13\n");
    /* #750: Box[Pos] and Box[int] are two clones, get() returns a Pos.
     * PLANT: the whole fix reverted -> "cannot assign int to 'q' of type
     * Pos"; struct_clone_for or record_struct_inst's dedup back to
     * inst_type_same -> "no specialization of generic struct 'Box'"; drop
     * the refine compare in desc_type_same -> the pair is refused as two
     * instantiations a descriptor cannot tell apart. */
    assert_codegen_out("refine_generic_struct_both_orders", "6\n6\n");
    /* PLANT: drop `r.refine = t.refine` in normalize_inst_type -> "no
     * specialization of generic struct 'Wrap'". */
    assert_codegen_out("refine_over_generic_struct_in_generic_struct", "4\n");
    /* A generic task over Box[T] at Box[Pos] returns a Pos. Before #750 the
     * VM faulted "returning int from a task declared to return Pos". */
    assert_codegen_out("refine_generic_task_over_generic_struct", "2\n");
    /* gitea #749: `case Good as g:` over a refined STRUCT lowers natively
     * (hit / None miss / guarded hit). PLANT: drop the refinement-capture
     * admission in the match gate (codegen_gate_stmt.c) -> assert_codegen
     * sees a decline; blank the capture arm of lower_struct_match_arm -> the
     * struct arm test runs on a capture and the rows diverge. */
    assert_codegen_out("refine_struct_case_arm", "30\n-1\n7\n");
}

/* gitea #757 (#743 S2, design risk 3): a loop that needs THREE checking
 * passes, with a struct-invariant write and a macro statement in its body.
 * Passes 2 and 3 meet the already-spliced body (the invariant splice and
 * the macro expansion guards are double-run safe; the check itself is
 * idempotent, so this pins a crash / compile break, not a count), and both
 * backends agree on the absolute answer. */
void
test_codegen_loop_fixpoint_splice_once(void)
{
    assert_codegen_out("loop_fixpoint_three_passes_splice_once",
                       "2 1 2 -5 -5\n");
}

/* gitea #44 slice 2: `case <Type> as <name>:` — RUN on both backends.
 *
 * These are parity cases and not checker ones because the whole slice is about
 * a predicate DECIDING an arm: a check-only case would see the binding type
 * and never see the test.
 *
 * PARITY IS NOT ENOUGH HERE, and that is measured rather than assumed. Every
 * defect this slice's desugaring can have is a defect of the CHECKER, which
 * both backends then lower faithfully and identically — so parity calls it a
 * pass. Proven by neutering the nested walk in a scratch copy: the arm bound
 * -3 at `Pos` and handed it to a task taking one, the answer changed from 50
 * to 23, and all five parity cases still PASSED.
 *
 * So each case is also pinned to an ABSOLUTE value, which is the assertion
 * that actually has teeth. Parity keeps its own job: catching a desugaring
 * that reaches only one backend. */
void
test_codegen_refine_pattern(void)
{
    /* The backends agree... */
    assert_codegen("refine_pat_runs_the_predicate");
    assert_codegen("refine_pat_predicate_precedes_the_guard");
    assert_codegen("refine_pat_nested_in_a_struct");
    assert_codegen("refine_pat_nested_in_a_sequence_with_a_park");
    assert_codegen("refine_pat_str_base");

    /* ...and they agree on the RIGHT answer. Each value is what the arms admit
     * once the predicate decides them:
     *   [5, -3, 0, 7]     -> 50 - 1 - 1 + 70          (0 is not > 0)
     *   [500, 5, -7]      -> 1000 + 100 + 10          (guard order)
     *   P(5,1), P(-3,2)   -> (50 + 1) - 1             (the nested predicate)
     *   7, then [3, -5]   -> 7 + 3 - 5                (nested, across a park)
     *   "hi", "", "yo"    -> 3 + 100 + 3              (a str base) */
    TEST_ASSERT_EQUAL_INT64(
        118, refine_case_vm_result("refine_pat_runs_the_predicate"));
    TEST_ASSERT_EQUAL_INT64(
        1110, refine_case_vm_result("refine_pat_predicate_precedes_the_guard"));
    TEST_ASSERT_EQUAL_INT64(
        50, refine_case_vm_result("refine_pat_nested_in_a_struct"));
    TEST_ASSERT_EQUAL_INT64(
        5,
        refine_case_vm_result("refine_pat_nested_in_a_sequence_with_a_park"));
    TEST_ASSERT_EQUAL_INT64(106, refine_case_vm_result("refine_pat_str_base"));
    /* Last-wins, so both predicates test the SECOND field: 7 - 1 + 7. The
     * middle P(5, -7) is the row that shows which binding was tested. */
    TEST_ASSERT_EQUAL_INT64(
        13, refine_case_vm_result("refine_pat_duplicate_name_is_last_wins"));

    /* Two REVIEW-2 shapes whose whole point is the ANSWER, not acceptance.
     *
     *   - a predicate that reads an ENUM, with a bound name that collides with
     *     nothing: Color.RED must NOT take the arm and Color.BLUE must, so
     *     2 - 1. Compiling proves only that hygiene did not over-reject; this
     *     proves the predicate that ran was the one written. (Over an ENUM
     *     base since slice 4a: the struct base this used to carry is exactly
     *     the unsound shape that slice rejects.)
     *   - an OUTER refined parameter shadowed by an arm that comes LAST:
     *     2 + want(5), i.e. 2 + 10. */
    TEST_ASSERT_EQUAL_INT64(
        1, refine_case_vm_result_in("typecheck",
                                    "refine_pat_predicate_may_read_an_enum"));
    TEST_ASSERT_EQUAL_INT64(
        12, refine_case_vm_result_in("typecheck",
                                     "refine_pat_outer_refined_name_survives"));
}

/* gitea #44 slice 3: `<Refine>.of(v)` — the CONSTRUCTOR, RUN on both backends.
 *
 * The form for a value that is not being matched, and the only one whose
 * failure can be PROPAGATED (`Pos.of(n) !`). It is a call of a task the
 * checker synthesizes, whose body is slice 2's narrowing form — so nothing in
 * either backend knows `.of` exists, and these are parity cases for the same
 * reason the pattern's are: the slice is about a predicate DECIDING an arm.
 *
 * And, as there, every case also carries an ABSOLUTE value. A defect in this
 * desugaring is a CHECKER defect, which both backends lower faithfully and
 * identically — a differential assertion cannot see one. */
void
test_codegen_refine_of(void)
{
    /* The backends agree... */
    assert_codegen("refine_of_runs_the_predicate");
    assert_codegen("refine_of_propagates_with_bang");
    assert_codegen("refine_of_error_carries_the_name_and_code");
    assert_codegen("refine_of_str_base");
    assert_codegen("refine_of_two_call_sites");

    /* ...and they agree on the RIGHT answer:
     *   [5,-3,0,7]        -> 50 - 1 - 1 + 70      (the predicate decides)
     *   use(4), use(-4)   -> 40 + 1               (`!` propagates)
     *   Pos.of(-1),Neg.of(1) -> (3 + 1700) + 3    (name + code, then name)
     *   "hi","","abc"     -> 2 + 100 + 3          (a str base)
     *   first/second/first-> 3 + 8 + 0            (two sites, one ctor) */
    TEST_ASSERT_EQUAL_INT64(
        118, refine_case_vm_result("refine_of_runs_the_predicate"));
    TEST_ASSERT_EQUAL_INT64(
        41, refine_case_vm_result("refine_of_propagates_with_bang"));
    TEST_ASSERT_EQUAL_INT64(
        1706,
        refine_case_vm_result("refine_of_error_carries_the_name_and_code"));
    TEST_ASSERT_EQUAL_INT64(105, refine_case_vm_result("refine_of_str_base"));
    TEST_ASSERT_EQUAL_INT64(11,
                            refine_case_vm_result("refine_of_two_call_sites"));

    /* REVIEW: A DEAD CONSTRUCTOR MUST BE REMOVED AGAIN, and the assertion with
     * teeth is that these two LOWER — assert_codegen emits, compiles and runs
     * the C, so a decline fails here. Neither program calls a refinement
     * constructor at all: the first shadows the type with a local that has an
     * `of` method of its own, the second hides the call in an `@if` arm the
     * checker drops. The scope-blind pre-scan mints for both, and a mint left
     * in place declines (its body is a `match` on a float), turning a native
     * program into a non-native one — the over-decline class
     * `examples_lower_natively` exists to catch and could not have caught
     * here, since neither shape lives in examples/. */
    assert_codegen("refine_of_dead_mint_is_dropped");
    assert_codegen("refine_of_dead_meta_arm_is_dropped");
    TEST_ASSERT_EQUAL_INT64(
        3, refine_case_vm_result("refine_of_dead_mint_is_dropped"));
    TEST_ASSERT_EQUAL_INT64(
        3, refine_case_vm_result("refine_of_dead_meta_arm_is_dropped"));

    /* REVIEW: the candidate WIDENS (`Frac.of(3)` tests 3.0 and yields a Frac),
     * and the VALUE is the assertion: an unmarked widen is how slice 2's
     * narrowing made the VM keep an INT tag while the C backend declared a
     * double. 3.0 * 2.0 -> 6. A float-base `match` does not lower natively, so
     * this one is VM-only by necessity — hence a value, not a parity case. */
    TEST_ASSERT_EQUAL_INT64(
        6, refine_case_vm_result_in("typecheck",
                                    "refine_of_widens_the_candidate"));

    /* SLICE 4a: both halves of the sound sliver, by VALUE — the docs promise a
     * None candidate is ANSWERED rather than fatal (100, the error arm), and
     * that a refined binding survives the source being rebound to None (3,
     * because a reference is carried by value like any other). Acceptance
     * cannot show either. VM-only: a struct-scrutinee match declines. */
    TEST_ASSERT_EQUAL_INT64(
        103, refine_case_vm_result_in("typecheck", "refine_none_is_answered"));
}

/* ONE CONSTRUCTOR PER REFINEMENT, however many sites call it — and the C is
 * where that is visible. The mint is keyed on the refinement DECLARATION, so
 * two `.of` sites must produce one definition; a per-site mint would emit two
 * functions of the same name (invalid C the parity cases would catch) or, on a
 * name that varied per site, silently double the code.
 *
 * Also the ERASURE side of the same coin: `Pos` itself appears in the output
 * only inside the minted symbol, because a refinement is erased to its base —
 * the property slice 1 established and this slice must not quietly end. */
void
test_codegen_refine_of_mints_one_constructor(void)
{
    char *src = velo_case("codegen", "refine_of_two_call_sites");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    static char text[400000];
    emit_c_text(prog, text, sizeof text);
    /* The prototype and the definition — two occurrences of the symbol
     * followed by its parameter list, and no more. */
    static const char sym[] = "velo_user_Pos___I___of0(velo_arena_t";
    int n = 0;
    for (const char *p = text; (p = strstr(p, sym)) != NULL; p += 1) {
        n++;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(2, n,
                                  "one prototype and one definition of the "
                                  "minted `.of` constructor");

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);

    /* REVIEW-2: AND THE AMBIENT ERROR STRUCT GOES WITH THE CONSTRUCTOR.
     * Resolving a minted `-> Frac ! RefineError` synthesizes `RefineError` in
     * Pass 1, and dropping the constructor afterwards did not take it back —
     * a program that constructs nothing still emitted the struct, its
     * constructor and its copy helper (3831 bytes of C against 2892 with the
     * removal, measured by planting it back). The name is the assertion: the
     * emitted C for a program with no live `.of` must not mention it. */
    src = velo_case("codegen", "refine_of_dead_mint_is_dropped");
    TEST_ASSERT_NOT_NULL(src);
    prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    emit_c_text(prog, text, sizeof text);
    /* The emission really happened — a pin over an empty buffer would pass
     * while proving nothing. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "velo_user_main"),
                                 "the program should have been emitted");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "RefineError"),
                             "a program with no live `.of` must not emit the "
                             "ambient error struct");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* gitea #44 slice 4b: a STRUCT INVARIANT, RUN on both backends.
 *
 * The whole slice is checker desugar into shapes both backends already lower
 * (a `let`, an `if`, a `fail`, a `return`) — the hand-written equivalent was
 * put through tools/parity.sh and tools/parity-asan.sh before a line of it was
 * written — so the expected backend delta is ZERO and these are parity cases
 * for the same reason the refinement constructor's are.
 *
 * Every case ALSO carries an absolute value. A defect in this desugaring is a
 * CHECKER defect, which both backends lower faithfully and identically; a
 * differential assertion cannot see one. Measured three times in this epic.
 */
void
test_codegen_struct_invariant(void)
{
    /* The backends agree... */
    assert_codegen("invariant_construction_runs_the_predicate");
    assert_codegen("invariant_error_carries_the_name_and_code");
    assert_codegen("invariant_propagates_with_bang");
    assert_codegen("invariant_literal_true_stays_raw");
    assert_codegen("invariant_derived_form_runs");
    assert_codegen("invariant_two_construction_sites_run");
    assert_codegen("invariant_field_default_is_checked");

    /* ...and they agree on the RIGHT answer:
     *   span(3,9)+span(9,3)+span(4,4) -> 6 - 1 + 0   (the predicate decides)
     *   Range(9,3)                    -> 5 + 1700    (the name and the code)
     *   use(2,6), use(8,6)            -> 4 + 1       (`!` propagates)
     *   Range(3,9) + Range(-2,-1)     -> 9 - 1       (both folded, both raw)
     *   place(2,3)/(-1,3)/(3,-1)      -> 5 - 1 - 1   (the derived form)
     *   first(1)+second(2)+first(9)   -> 5 + 7 + 0   (two sites, one ctor)
     *   make(1) + make(9)             -> 3 - 1       (a defaulted field) */
    TEST_ASSERT_EQUAL_INT64(
        5, refine_case_vm_result("invariant_construction_runs_the_predicate"));
    TEST_ASSERT_EQUAL_INT64(
        1705,
        refine_case_vm_result("invariant_error_carries_the_name_and_code"));
    TEST_ASSERT_EQUAL_INT64(
        5, refine_case_vm_result("invariant_propagates_with_bang"));
    TEST_ASSERT_EQUAL_INT64(
        8, refine_case_vm_result("invariant_literal_true_stays_raw"));
    TEST_ASSERT_EQUAL_INT64(
        3, refine_case_vm_result("invariant_derived_form_runs"));
    TEST_ASSERT_EQUAL_INT64(
        12, refine_case_vm_result("invariant_two_construction_sites_run"));
    TEST_ASSERT_EQUAL_INT64(
        2, refine_case_vm_result("invariant_field_default_is_checked"));
}

/* gitea #44 slice 4b-2: MUTATION CHECK POINTS, on both backends.
 *
 * The backend delta for this slice is three enumerated places — the registry
 * row (with its VM `fn`), the native gate's admission, and the code
 * generator's bespoke emission arm — so these are parity cases for the same
 * reason every other invariant case is, plus one thing they could not do
 * before: a FAULTING program is an ordinary assert_codegen case here, because
 * the oracle's marker for a faulting run is `E` and the compiled program
 * prints the same. "Both backends fault, after printing the same thing" is
 * therefore one assertion, and it covers the output-before-fault ordering for
 * free.
 *
 * The absolute half — that the code is VELO_ERROR_REFINE and the message names
 * the type — is in test_lang_vm.c, where a code can be asserted rather than
 * collapsed to `E`. */
void
test_codegen_struct_invariant_mutation(void)
{
    /* A write that KEEPS the invariant proceeds, in every census shape that
     * lowers: a plain `=`, a `+=`, a method writing `self`, a nested owner,
     * and a `with Domain()` block (whose statement allow-list the spliced
     * check has to satisfy on both backends — a drift there is the segfault
     * class, not a wrong answer). */
    assert_codegen("invariant_mutation_keeps_the_invariant");
    assert_codegen("invariant_augmented_mutation_keeps_the_invariant");
    assert_codegen("invariant_method_mutation_keeps_the_invariant");
    assert_codegen("invariant_nested_mutation_keeps_the_invariant");
    assert_codegen("invariant_mutation_in_a_domain_block");
    /*   widen to 20 then 30            -> 50
     *   hi 5 -> 9 -> 13, each returned -> 22
     *   self.hi = 20                   -> 20
     *   o.r.hi = 20                    -> 20
     *   r.hi = 20 inside a Domain      -> 20 */
    TEST_ASSERT_EQUAL_INT64(
        50, refine_case_vm_result("invariant_mutation_keeps_the_invariant"));
    TEST_ASSERT_EQUAL_INT64(
        22, refine_case_vm_result(
                "invariant_augmented_mutation_keeps_the_invariant"));
    TEST_ASSERT_EQUAL_INT64(
        20,
        refine_case_vm_result("invariant_method_mutation_keeps_the_invariant"));
    TEST_ASSERT_EQUAL_INT64(
        20,
        refine_case_vm_result("invariant_nested_mutation_keeps_the_invariant"));
    TEST_ASSERT_EQUAL_INT64(
        20, refine_case_vm_result("invariant_mutation_in_a_domain_block"));

    /* ...and a write that BREAKS it faults, on both backends, after the same
     * output. Each case prints a marker before the breaking write and one
     * after it; the second must appear on NEITHER side, which is what makes
     * these ordering pins as well as fault pins. */
    assert_codegen("invariant_break_by_assignment_faults");
    assert_codegen("invariant_break_by_augmented_faults");
    assert_codegen("invariant_break_through_a_mut_param_faults");
    assert_codegen("invariant_break_in_a_method_faults");
    assert_codegen("invariant_break_nested_owner_faults");

    /* THE ORDERING ITSELF. (1, 5) satisfies `lo <= hi` and (1, 0) does not, so
     * a check evaluated BEFORE the write would test the old pair, pass, and
     * print "after". Its absence is the after-the-write semantics, not merely
     * the rule. */
    assert_codegen("invariant_check_reads_the_value_after_the_write");

    /* RECONSTRUCTION needs no order reasoning: two separate field writes
     * re-test the invariant between them, so a (10,20) -> (1,2) move goes
     * through a new value (or one destructuring store). 1 + 2 -> 3. */
    assert_codegen("invariant_reconstruction_is_the_relational_idiom");
    TEST_ASSERT_EQUAL_INT64(
        3, refine_case_vm_result(
               "invariant_reconstruction_is_the_relational_idiom"));
}

/* gitea #357: a call that FAULTS returns its fault-edge value into the
 * caller's statement, which keeps evaluating until its own latch check — so
 * whatever consumes the result in that statement (`f(a, b).sum()`, `len(g())`,
 * `h().xs`) reads the value. The VM never reaches the consumer; natively it
 * used to be a NULL (or a zero struct with NULL container fields), and the
 * consuming helper segfaulted. One case per representation family the fault
 * value now covers (emit_native_zero's `velo_cg_oom_*` singletons, the tuple's
 * positions, a None struct's container fields), each pinned for the POSITION
 * too: the callee's latch is first-wins, so both backends must still blame the
 * callee's line. */
void
test_codegen_faulted_call_result_consumed(void)
{
    assert_fault_position("faulted_result_tensor_sum",
                          "x: Tensor[F32] = a + b");
    assert_fault_position("faulted_result_tensor_ops",
                          "x: Tensor[F32] = a - b");
    assert_fault_position("faulted_result_tensor_index",
                          "x: Tensor[F32] = a * b");
    assert_fault_position("faulted_result_array", "k: int = 10 // n");
    assert_fault_position("faulted_result_list", "k: int = 10 // n");
    assert_fault_position("faulted_result_str", "k: int = 10 // n");
    assert_fault_position("faulted_result_dict", "k: int = 10 // n");
    assert_fault_position("faulted_result_set", "k: int = 10 // n");
    assert_fault_position("faulted_result_struct_fields", "k: int = 10 // n");
    assert_fault_position("faulted_result_tuple", "k: int = 10 // n");
    /* The other two fault-edge PRODUCERS: a protocol dispatch thunk (a
     * faulted protocol result, and a None widened into one — no faulted call
     * at all), and an eagerly collected generator's own bail. */
    assert_fault_position("faulted_result_protocol_method", "k: int = 10 // d");
    assert_codegen("faulted_result_protocol_none");
    assert_codegen("faulted_result_generator");
    /* The re-usable (None LOCAL) receiver's `?:` field-read fallback — the
     * call-result cases above all take velo_cgnullchk instead. */
    assert_codegen("faulted_result_none_local_fields");
    /* A SEND is a side effect another task observes: with the fault-edge
     * value total, a faulted send would no longer crash but PUBLISH it —
     * the receiver printing what the VM never reaches. Scalar, by-reference
     * (str, List) and a faulted CHANNEL expression. */
    assert_codegen("faulted_result_chan_send_str");
    assert_codegen("faulted_result_chan_send_list");
    assert_codegen("faulted_result_chan_send_int");
    assert_fault_position("faulted_result_chan_target", "k: int = 10 // d");
    assert_fault_position("faulted_result_chan_target_byref",
                          "k: int = 10 // d");
}

/* WHERE a runtime fault happened, asserted on BOTH backends against ONE
 * expectation computed from the case source (gitea #49 T2b).
 *
 * THE EXPECTATION IS COMPUTED, never written down: a magic line and column stop
 * meaning anything the first time somebody reflows a case, and the test then
 * keeps passing while pinning nothing (the rule this project recorded when the
 * meta layer's caret pin was written). @p needle must be the text the position
 * points AT and must occur exactly once in the case.
 *
 * The case is loaded through the REAL loader, not parsed, so `mod_paths` exists
 * and both backends have a file to name — which is the third field of the pin,
 * and the one that distinguishes a right line in the wrong file.
 *
 * A DIVERGENCE HERE IS INVISIBLE TO EVERY OTHER TEST: assert_codegen compares
 * the two backends' stdout, and a fault prints nothing to stdout on either
 * side. Two backends that agree the program faulted while disagreeing about
 * where would be a silent wrong answer.
 *
 * NOTE WHICH CASE PINS WHAT before simplifying any of them away: a case that
 * latches exactly ONE site passes whether the native slot is first-wins or
 * last-wins. The FIRST-WINS term is pinned only by the cross-module case below
 * (measured: last-wins reports the caller's line in the caller's file), and the
 * per-entry RESET only by the async-child case.
 */
void
test_codegen_fault_positions_agree(void)
{
    /* One case per fault CLASS the two backends raise differently inside:
     * the index and key faults latch inside cgobj.h natively and inside the
     * INDEX opcode on the VM, the division inside cgrt.h vs FLOORDIV_INT, the
     * invariant through the #44 fault builtin on both, and the closed-channel
     * send through the one path that carries a specific error CODE. */
    assert_fault_position("fault_position_list_index", "pos_index_read: int");
    assert_fault_position("fault_position_dict_key", "pos_key_read: int");
    assert_fault_position("fault_position_div_zero", "pos_div_result: int");
    /* THE NEEDLE IS `.lo = 99`, NOT `r.lo = 99`, and the dot is the finding:
     * an ASSIGN node borrows its target expression's position, and an ATTR is
     * stamped at the dot. So the caret lands one column right of the statement
     * — pre-existing, shared by every compile-time diagnostic about an
     * assignment, and not something a fault-position slice should change
     * unilaterally. Written as the needle rather than as a fudged column so
     * that a later fix to the ATTR position fails this and gets read. */
    assert_fault_position("fault_position_invariant", ".lo = 99");
    assert_fault_position("fault_position_chan_closed", "send(ch, 7)");
    /* gitea #361: one case per fault KIND the message fix newly touches,
     * following the same class-per-case rule as the five above. */
    assert_fault_position("fault_position_chan_close_twice",
                          "close(ch)  # pos_second_close");
    assert_fault_position("fault_position_mod_zero", "pos_mod_result: int");
    assert_fault_position("fault_position_shift_range",
                          "pos_shift_result: int");
    assert_fault_position("fault_position_none_field_get", "pos_none_get: int");
    assert_fault_position("fault_position_none_field_set", ".v = 5");
    /* gitea #173 (DEC-TM-16): a run-time extent disagreement under `@grad`.
     * The two needles now diverge, and THAT divergence is the point gitea
     * #358 exists to deliver. The first fault is in a statement the `@grad`
     * macro MINTED from nothing (the gradient out-parameter's copy-out) —
     * no original source position ever existed for it, so it still reports
     * the decorated task's own `task loss(` line, the invocation anchor
     * every macro-synthesized node without a real origin keeps (astvalue.c's
     * `reflect_pos`/`reify_apply_pos`: an empty `pos` falls back to `at`,
     * unchanged from before #358). The second fault is in the author's OWN
     * forward-pass statement, spliced into the sibling VERBATIM (reflected,
     * not minted) — gitea #358 carries ITS real position through reify, so
     * it now reports its own `h = x.matmul(w)` line inside `loss`'s body,
     * not the declaration. Before #358 both needles were the declaration
     * line (this comment, and the test, said so) — the second one updated
     * is this slice's own pin that the carry actually took effect, per the
     * old comment's own prediction ("the day a macro expansion carries its
     * spliced statements' positions, [this case] fails and gets read rather
     * than silently improving"). */
    assert_fault_position(
        "grad_dynamic_out_param_mismatch",
        "task loss(w: Tensor[F32], x: Tensor[F32]) -> float:");
    assert_fault_position("grad_dynamic_forward_mismatch", "h = x.matmul(w)");
    /* gitea #358: the echo-macro repro itself (a zero-transform item
     * macro's sibling reports its OWN statement's line, not the decorator's
     * -- the bug this issue fixes), and a NESTED variant where the macro
     * also wraps that statement in a freshly minted `if True:` container
     * one level deeper (the wrapper gets the invocation's position, same
     * as grad_dynamic_out_param_mismatch's minted copy-out above; the
     * wrapped statement, reflected verbatim, keeps its own). */
    assert_fault_position("macro_358_echo_tensor_mismatch", "c = a + b");
    assert_fault_position("macro_358_wrap_stmt_keeps_inner_line",
                          "k: int = 10 // n");
    /* THE ASYNC FAMILY, which reaches its fault edge through a different
     * emitter on each backend — the VM's AWAIT opcode, and natively
     * emit_fault_bail_goto reading the statement cursor rather than a
     * statement's own fault edge. It is also the only case here that pins the
     * native site slot's per-entry RESET: every other case is a single task,
     * where a slot that is never reset still holds the right answer. */
    assert_fault_position("fault_position_async_child", "pos_awaited: int");
    /* An Array element read/write latches inside cgarray.h's accessor
     * natively and inside the INDEX opcode on the VM — a third latch SITE for
     * the same statement-granularity rule, which is exactly the class this
     * test exists to keep honest. The DYNAMIC length is deliberate: a fixed
     * one is a compile error (array_static_index_ok), so only the dynamic
     * form reaches the runtime half at all. */
    /* THE NEEDLE IS `[i] = 1.0`, NOT `a[i] = 1.0`, and it is the same finding
     * the invariant case above records one line up: an ASSIGN borrows its
     * TARGET EXPRESSION's position, and an INDEX node's position is its
     * bracket. Both backends agree on it, which is what this test asserts. */
    assert_fault_position("fault_position_array_index", "[i] = 1.0");
    /* RESHAPING A NON-CONTIGUOUS VIEW (gitea #49 T4) — the only runtime
     * condition a reshape has, and a FOURTH latch site for the same rule: a
     * dedicated `velo_lang_array_reshape` NULL on the VM and cgarray.h's own
     * `velo_cgfault` natively. Every extent here is static, so nothing about
     * the SHAPE reaches the runtime; it is contiguity, which the type cannot
     * carry, that does. */
    assert_fault_position("fault_position_tensor_reshape",
                          "q = p.reshape[6]()");
    /* The one shape disagreement no compiler can see: two DYNAMIC `Array[T]`
     * operands whose lengths differ. Not a trap — an ordinary runtime fault —
     * but the same statement granularity, raised from the kernel's own
     * refusal on both sides (gitea #49 T5). */
    assert_fault_position("tensor_dynamic_length_disagreement_faults",
                          "c = a + b");
    /* A ZERO DIVISOR IS A FAULT (gitea #116, DEC-T-DIV-1) — velo's scalar `/`
     * faults, so an element does too, with the scalar operator's own code and
     * wording. THREE cases because there are three kernels it could have gone
     * missing from: the tensor-tensor loop, the broadcast loop, and the FUSED
     * loop (whose flag is the one piece of new emission this rule needed —
     * without it a fused chain would silently answer an infinity where the
     * unfused one faults, with the arm chosen at run time by the numerical
     * guard and by contiguity). */
    assert_fault_position("tensor_division_by_zero_faults", "c = a / b");
    assert_fault_position("tensor_scalar_division_by_zero_faults", "c = a / z");
    assert_fault_position("tensor_fusion_division_by_zero_faults",
                          "d = a / b + c");
    /* THE SAME SEAM AT RANK 2 (gitea #112). A dynamically shaped tensor moves
     * four agreements the checker used to prove statically onto the run time,
     * and each one is a POSITIONED fault on both backends rather than a wrong
     * answer: an index past a run-time extent, an elementwise shape
     * disagreement, matmul's inner dimension, and reshape's element count
     * (which until #112 could not be reached at all — a run-time target extent
     * is what made it reachable, and the VM now names it apart from the
     * contiguity refusal that used to be the only meaning of that NULL). */
    assert_fault_position("tensor_dynamic_index_out_of_range_faults",
                          "q = t[5, 0]");
    assert_fault_position("tensor_dynamic_shape_disagreement_faults",
                          "c = a + b");
    /* THE RUN-TIME HALF OF DEC-T-BCAST (gitea #174). Singleton-axis
     * broadcasting widened what AGREES; it did not move the seam. An axis
     * that is neither equal nor 1 has no broadcast shape, and where both
     * operands are `Tensor[F32]` the compiler cannot see it — so the
     * refusal is the same positioned fault, raised by both backends from
     * the one `velo_tensor_bcast_shape` they allocate the result with. The
     * case pairs an unequal axis WITH a stretching one, so a rule that
     * stretched first and stopped asking would pass it. */
    assert_fault_position("tensor_bcast_dynamic_mismatch_faults", "c = a + b");
    assert_fault_position("tensor_dynamic_matmul_inner_mismatch_faults",
                          "c = a.matmul(b)");
    assert_fault_position("tensor_dynamic_reshape_count_mismatch_faults",
                          "t = a.reshape[r, c]()");
    /* DEC-TM-15 (gitea #120, classifier C10): `@elementwise` has no
     * cross-operand agreement check of its own -- each operand's OWN
     * `reshape[n]()` (macro-authored, so it is stamped to the INVOCATION's
     * own position, macros-design.md §1.5) is where a disagreeing operand
     * faults, exactly the SAME site `tensor_dynamic_reshape_count_mismatch_
     * faults` just pinned for a hand-written reshape. */
    assert_fault_position("elementwise_dynamic_count_mismatch_faults",
                          "@elementwise(n, a, [a, b], [x, y], x + y)");
    /* THE SAME SEAM FOR A RUN-TIME VIEW (gitea #119). A row index past axis 0
     * is the ELEMENT accessor's own fault — both halves bounds-check through
     * `velo_tensor_offset` — and a bad row range is `velo_tensor_slice_ok`'s,
     * the predicate the bracketed `slice[lo, hi]()` folds against at compile
     * time. Positions, not merely faults: a view minted before its bounds
     * were checked would still fault, one statement later. */
    assert_fault_position("tensor_row_view_out_of_range_faults", "r = t[k]");
    assert_fault_position("tensor_row_range_bad_range_faults", "b = t[lo:hi]");
    /* gitea #118, classifier C5: a RUN-TIME `axis=` outside 0..rank-1 is the
     * reachable fault a literal one cannot be (that is a compile error,
     * `tensor_axis_literal_out_of_range` in typecheck.velo) — the same
     * "position, not merely faulting" posture as the two view faults just
     * above. */
    assert_fault_position("tensor_axis_reduce_bad_axis_faults",
                          "r = t.sum(axis=ax)");
    /* THE FUSION-TRAP INTERACTION (gitea #50 N3) — a SIXTH latch site, and the
     * one that is a semantics requirement rather than a plumbing one.
     * `(a * b).relu()` has a non-finite INTERMEDIATE and a finite result, so
     * the VM's unfused store traps and a naive fused loop would not. The
     * emitter answers by running the unfused arm whenever the guard is armed,
     * which is why this case's position and code land exactly where the
     * ordinary kernel path's do.
     *
     * IT MUST RUN BEFORE THE ARMING CASES BELOW. The case arms the guard
     * ITSELF, halfway through, and asserts that the chain BEFORE that point
     * does not fault — so a run that inherits an already-armed process-global
     * flag faults three lines early (MEASURED: line 25 for line 28). Order is
     * load-bearing here, not incidental. */
    assert_fault_position("tensor_fusion_trap_intermediate",
                          "e = (a * b).relu()");
    velo_lang_set_trap_numeric_enabled(false);
    /* THE NUMERICAL GUARD (gitea #50 D1) — a FIFTH latch site for the same
     * statement-granularity rule, and the one the whole D-track exists for: a
     * NaN that reaches a tensor is where the bug became VISIBLE, so the fault
     * has to name the store that produced it. Natively it latches inside
     * cgarray.h's float accessor, on the VM inside velo_lang_array_set's
     * float arm; four cases because the classification has four inputs a
     * wrong test could separate — NaN, +Inf, -Inf, and a store reached
     * through a VIEW rather than through its base. */
    assert_fault_position("trap_numeric_nan_store_faults", "[i] = q");
    assert_fault_position("trap_numeric_inf_store_faults", "[i] = q");
    assert_fault_position("trap_numeric_neg_inf_store_faults", "[i] = q");
    assert_fault_position("trap_numeric_view_store_faults", "[i, j] = q");
    /* gitea #126: a STRIDED Array[U8] refused at the `@extern` boundary. The
     * needle is the whole STATEMENT, not the call expression inside it, and
     * that is measured rather than chosen: both backends stamp the statement's
     * own column (15:5 here), the VM from the CALL instruction's bytecode
     * position and the native side from `velo_cgsite`. Pointing the needle at
     * `_write(` asks for column 15 and fails on BOTH — which is the test doing
     * its job, not a reason to fudge it. This case is the pin on the refusal
     * existing at all: the boundary used to DEGRADE to an empty buffer and
     * fault nowhere. */
#if defined(VELO_LANG_HAVE_FFI) /* the VM side calls C */
    assert_fault_position("extern_u8_buf_strided_faults",
                          "rc: int = _write(None, b.slice[0, 8, 2]())");
    /* gitea #426: the uncounted Array[T] twin. */
    assert_fault_position("extern_array_ptr_strided_faults",
                          "_memset(b.slice[0, 8, 2](), 0, 16)");
#endif
    /* Each arming case above faults before it can disarm itself, so the
     * process-global guard is ARMED here; anything appended below this line
     * would inherit it. Disarm at the site (tearDown also catches it, but
     * only at the function boundary). */
    velo_lang_set_trap_numeric_enabled(false);
}

/* gitea #360/#234 (the USER RULING that supersedes #234's own text): a fault
 * raised inside a GENERATOR BODY is blamed at the faulting statement inside
 * the generator, on BOTH backends — the ORDINARY synchronous-call rule
 * (docs/lang/README.md's "Runtime faults" section: a fault inside a called
 * task is blamed inside the callee, as fault_position_list_index and its
 * siblings above pin for a plain statement), not the AWAITED-child rule
 * test_codegen_fault_positions_agree's own async-child case pins just above
 * this one — that case is the OPPOSITE: it blames the PARENT's `await` line
 * for a child's fault, because that is the statement the parent stopped on.
 * A generator pull is never awaited, so nothing here should land on the
 * consumer's line the way that case's does. Before this ruling the VM named
 * the CONSUMER's line anyway (the `for`/eager binding that pulled the
 * generator) for every one of the forms below, and native's lazy `_step`
 * machine had the identical bug for the same reason: a generator pull is
 * its own vm_state_t on the VM side (gen_pull, vm.c) and its own state
 * machine or recursive function natively (emit_gen_branch,
 * codegen_async_gen.c), so neither backend's per-statement site tracking —
 * built for a single flat call stack — ever threaded the position across that
 * boundary. One case per form the ruling named. */
void
test_codegen_gen_fault_positions_agree(void)
{
    /* The plain, non-delegating case: LAZY for-in vs EAGER collect are two
     * separate native code paths (the eager one inlines the generator's
     * first yield with no `_step` call at all — see the depth-cap tests'
     * own comment for why that pair is always pinned twice), so each gets
     * its own case rather than assuming a fix to one covers the other. */
    assert_fault_position("fault_position_gen_lazy_yield", "yield xs[99]");
    assert_fault_position("fault_position_gen_eager_yield", "yield xs[99]");
    /* A fault reached only after a successful resume — pins the per-pull
     * reset implicit in "preserve the inner sub-VM's position", not merely
     * the first pull's. */
    assert_fault_position("fault_position_gen_resume_faults", "yield xs[99]");
    /* `yield from` delegation: the delegate itself faults (not the depth
     * cap — see test_codegen_gen_eager_delegate_depth_boundary_faults for
     * that one, which this same ruling also fixed). First-wins must let the
     * DELEGATE's own site win over the delegating statement's. */
    assert_fault_position("fault_position_gen_yield_from_faults",
                          "yield xs[99]");
    /* A genuine nested chain — pos_ga lazily for-in's over pos_gb and
     * re-yields, which is NOT a `yield from` delegation (no depth-cap
     * machinery involved at all) — through TWO levels of lazy pulling: the
     * innermost faulting statement must still win. */
    assert_fault_position("fault_position_gen_nested_chain_faults",
                          "yield xs[99]");
    /* gitea #360/#234 review round 1 Blocker: a fault in a yield-bearing
     * control-flow construct's own HEAD — embedded inline into the C
     * `if`/loop condition that branches on it, so it has no nested
     * statement of its own to blame — must be blamed at the construct
     * itself, not at the consumer. See the case file's own comment (above
     * fault_position_gen_if_head_faults) for why a for-INDEXED iterable has
     * no separate pin. */
    assert_fault_position("fault_position_gen_if_head_faults",
                          "if xs[99] > 0:");
    /* An `elif` is a nested IF recursed into directly, never through the
     * per-statement loop that ordinarily points the fault-site cursor at a
     * statement — it needs its OWN re-derived site or a fault here would be
     * blamed at the outer `if`'s line instead of its own. */
    assert_fault_position("fault_position_gen_elif_head_faults",
                          "elif xs[99] > 0:");
    assert_fault_position("fault_position_gen_while_head_faults",
                          "while xs[99] > 0:");
    assert_fault_position("fault_position_gen_for_range_head_faults",
                          "for i in range(xs[99]):");
    assert_fault_position("fault_position_gen_match_head_faults",
                          "match xs[99]:");
}

/* gitea #183: a SYNC-CALL-TO-ASYNC callee's fault is blamed at the callee's
 * own faulting statement with the callee's own message, on both backends —
 * the ordinary synchronous-call rule, NOT the explicit-await rule
 * test_codegen_fault_positions_agree's async-child case pins. The VM runs
 * such a callee in a frame of the caller's own VM; natively it is a spawned
 * child, and the caller's await edge ADOPTS the site and message the child's
 * failed future carries. assert_fault_position checks the message half too
 * (#361), and that half matters here: before the fix native named the CALL
 * line with the explicit-await wording. One case per ROOT EMITTER that
 * lowers the shape, then the callee-side forms the adopted site must survive
 * — every one of them diverged before the fix (measured with
 * tools/parity.sh's fault-line compare). */
void
test_codegen_sync_call_async_fault_positions_agree(void)
{
    /* The root emitters: task-top binding, Domain-body binding, a hoisted
     * match subject, a discarded statement (in a loop branch), and the
     * TRYPROP-bound / discarded-TRYPROP roots of a fallible callee. */
    assert_fault_position("sync_call_async_fault_binding",
                          "sca_k: int = 10 // d");
    assert_fault_position("sync_call_async_fault_domain_body",
                          "scg_k: int = 10 // d");
    assert_fault_position("sync_call_async_fault_match_subject",
                          "sce_k: int = 10 // d");
    assert_fault_position("sync_call_async_fault_discarded_in_branch",
                          "scf_k: int = 10 // d");
    /* A `-> None` callee's discarded call, at the task top and in a
     * Domain-body branch. MEASURED: it lowers through the SAME typed-temp
     * park as the case above, not emit_async_await_park_discard —
     * ctype_of never yields CT_VOID for a call, so emit_async_discard_call's
     * `-> None` arm is not reached by a velo callee (see that emitter's
     * doc for why its origin is unobservable). */
    assert_fault_position("sync_call_async_fault_discarded_none",
                          "scl_k: int = 10 // d");
    assert_fault_position("sync_call_async_fault_discarded_none_domain",
                          "scm_k: int = 10 // d");
    /* The TRYPROP chain also pins the RE-CARRY: sch_mid is itself
     * sync-called, so the site crosses two await edges — the middle task's
     * terminate copies the adopted site into its own failed future. */
    assert_fault_position("sync_call_async_fault_tryprop_chain",
                          "sch_k: int = 10 // d");
    assert_fault_position("sync_call_async_fault_tryprop_discarded",
                          "sci_k: int = 10 // d");
    /* The callee-side forms: a Domain-owning callee, a fault inside a
     * nested SYNC call of the callee (innermost wins), a fault in a branch
     * of a loop, and an async METHOD. */
    assert_fault_position("sync_call_async_fault_domain_callee",
                          "scb_k: int = 10 // d");
    assert_fault_position("sync_call_async_fault_nested_sync_call",
                          "scc_k: int = 10 // d");
    assert_fault_position("sync_call_async_fault_in_callee_loop",
                          "t += 10 // d  # scd_fault");
    assert_fault_position("sync_call_async_fault_method",
                          "sck_k: int = self.v // d");
    /* The two rulings COMPOSED: the callee's own fault is an EXPLICIT await
     * of a spawned child (blamed at that await, "awaited task failed"), and
     * that is the site and wording the outer sync call adopts — so the
     * explicit-await arm must keep reporting its own line, not adopt. */
    assert_fault_position("sync_call_async_fault_callee_awaits_child",
                          "scj_v: int = await h");
    /* gitea #384: a FORMATTED message (a reshape's counts) carried across
     * the adopt is the CALLEE's text even when a sibling's callee formats
     * its own fault on this thread before the caller resumes — directly,
     * and re-carried through a middle task's own terminate take. Both
     * reported the sibling's counts natively before the fix (measured with
     * tools/parity.sh's fault-line compare); the message half of this pin
     * is the part that diverged, the position never did. */
    assert_fault_position(
        "sync_call_async_fault_formatted_message_survives_sibling",
        "fma_t = a.reshape[r, 4]()");
    assert_fault_position("sync_call_async_fault_formatted_message_recarried",
                          "fmb_t = a.reshape[r, 4]()");
}

/* gitea #407 (RULED 2026-10-12, R1): a SIBLING's fault does not cut a sync
 * call in flight. Natively the call is an implicit spawn + await, and the
 * first-fault cancel used to cancel it with the block's other children, so
 * the caller blamed its CALL line ("awaited task failed") where the VM — the
 * callee is frames of the caller — reported the callee's own fault. Now the
 * implicit child is spared (velo__nursery_spawn_sync_call), and the
 * sibling's fault surfaces at the next await of it or at the block join.
 * Every needle below is a site the VM already reported. The first six are
 * the issue's shape and the sweep's (other, mid) helper-await family,
 * without and with defers; all but the defers (0, 0) base diverged natively
 * before the fix (measured with tools/parity.sh), as did the await and join
 * cases. The last two pin that R1 did not over-reach: a Domain deadline and
 * a cancel of the task itself still cut the call (an over-reaching spare
 * lets the 3s callee finish and print, which the VM never does). */
void
test_codegen_sibling_fault_spares_sync_call(void)
{
    assert_fault_position("sibling_fault_spares_sync_call",
                          "sfa_t = a.reshape[r, 4]()");
    assert_fault_position("sibling_fault_spares_sync_call_mid_awaits",
                          "sfb_t = a.reshape[r, 4]()");
    assert_fault_position("sibling_fault_spares_sync_call_both_await",
                          "sfe_t = a.reshape[r, 4]()");
    /* A fault runs the armed defers (§10): the callee's, then its
     * caller's. */
    assert_fault_position_after("sibling_fault_spares_sync_call_defers",
                                "sfg_t = a.reshape[r, 4]()",
                                "sfg inner defer\nsfg mid defer\n");
    assert_fault_position_after(
        "sibling_fault_spares_sync_call_defers_mid_awaits",
        "sfh_t = a.reshape[r, 4]()", "sfh inner defer\nsfh mid defer\n");
    assert_fault_position_after(
        "sibling_fault_spares_sync_call_defers_both_await",
        "sfi_t = a.reshape[r, 4]()", "sfi inner defer\nsfi mid defer\n");
    /* The call succeeds: the sibling's fault surfaces at its await, then at
     * the block join when nothing awaits it. */
    assert_fault_position_after("sibling_fault_surfaces_at_await",
                                "sfj_v: int = await h", "2\n");
    assert_fault_position_after("sibling_fault_surfaces_at_join",
                                "with Domain() as dm", "2\nsfk body done\n");
    /* What must NOT move (#383): the deadline cuts the call at its line... */
    assert_fault_position("sibling_fault_deadline_still_cuts_sync_call",
                          "sfd_r: int = sfd_kid(3)");
    /* ...and the task's own cancel cuts it with no fault at all. */
    assert_codegen("sibling_fault_own_cancel_still_cuts_sync_call");
}

/* gitea #387: a fault inside a `return` / `fail` EXPRESSION is blamed at that
 * statement, on both backends — the VM's answer, which is the spec. Natively
 * those statements are exempt from the statement fault EDGE, so nothing used
 * to record their site and the CALLER's own edge latched the call line: for
 * a plain sync callee directly, and for a sync-called PARKING callee through
 * #183's adopt (its failed future carried the message but no site). Every
 * case marked "diverged" below reported the call line natively before the
 * fix (measured with tools/parity.sh's fault-line compare); the others are
 * the rulings and the first-wins edge, pinned so the fix cannot move them. */
void
test_codegen_return_expr_fault_positions_agree(void)
{
    /* Diverged: the issue's shape, then the plain sync callee the README
     * documented as residue, then each fault kind / return arm. */
    assert_fault_position("return_expr_fault_parking_callee",
                          "return 10 // rxa_d");
    assert_fault_position("return_expr_fault_plain_sync_callee",
                          "return 10 // rxb_d");
    assert_fault_position("return_expr_fault_index", "return rxc_xs[9] + 1");
    assert_fault_position("return_expr_fault_tryprop_operand",
                          "return rxd_g(rxd_xs[9])!");
    assert_fault_position("return_expr_fault_method", "return 10 // self.d");
    assert_fault_position_after("return_expr_fault_with_defer",
                                "return 10 // rxg_d", "deferred\n");
    assert_fault_position("return_expr_fault_fallible_callee",
                          "return 10 // rxi_d");
    assert_fault_position("return_expr_fault_in_fail_value",
                          "fail RxjBad(10 // rxj_d)");
    assert_fault_position("return_expr_fault_sum_widening",
                          "return RxkA(rxk_xs[9])");
    assert_fault_position("return_expr_fault_str_result",
                          "return s + str(10 // rxl_d)");
    assert_fault_position("return_expr_fault_after_generator",
                          "return t + rxm_xs[9]");
    assert_fault_position("return_expr_fault_parking_fallible_callee",
                          "return 10 // rxn_d");
    assert_fault_position("return_expr_fault_parking_fail_value",
                          "fail RxoBad(10 // rxo_d)");
    assert_fault_position_after("return_expr_fault_parking_with_defer",
                                "return 10 // rxp_d", "deferred\n");
    /* A fallible GENERATOR's `fail` value, on the lazy step path and the
     * eager collect path (both reach lower_fail_value_open) — the README's
     * "blamed inside the generator" rule, for a `fail` value. Then `main`'s
     * own return, which natively printed no position at all. */
    assert_fault_position("return_expr_fault_generator_fail_step",
                          "fail RxtBad(10 // rxt_d)");
    assert_fault_position("return_expr_fault_generator_fail_eager",
                          "fail RxuBad(10 // rxu_d)");
    assert_fault_position("return_expr_fault_main_return", "return xs[9]");
    /* Agreed before the fix, and must keep agreeing: a call inside the
     * return expression that faults keeps ITS OWN site (first-wins), and a
     * return or fail leaving a Domain is positioned by the block's exit join.
     */
    assert_fault_position("return_expr_fault_nested_call_invariant",
                          ".lo = 99");
    assert_fault_position("return_expr_fault_leaving_a_domain",
                          "return v + rxq_xs[9]");
    assert_fault_position("return_expr_fault_fail_leaving_a_domain",
                          "fail RxwBad(v // rxw_d)");
    /* The rulings the fix must NOT reach: an explicit await is blamed at the
     * await (no adopt), and a deadline-cancelled callee carries no detail
     * (#383), so the call line is blamed. */
    assert_fault_position("return_expr_fault_explicit_await_unchanged",
                          "rxr_x: int = await h");
    assert_fault_position("return_expr_fault_under_deadline_unchanged",
                          "rxs_r: int = rxs_kid(0)");
}

/* gitea #406: a None-valued call returned from a `-> None` task. The
 * emitter used to write the void expression as the return's value; the C
 * did not compile (parity.sh exit 4). Every RETURN arm that can see it. */
void
test_codegen_none_return_of_none_call(void)
{
    assert_codegen("none_return_of_none_call");
    assert_codegen("none_return_of_none_call_method");
    assert_codegen("none_return_of_none_call_defer");
    assert_codegen("none_return_of_none_call_async");
    assert_codegen("none_return_of_none_call_domain_escape");
    assert_codegen("none_return_literal_none");
    assert_fault_position("none_return_of_none_call_fault",
                          "return nf_g(nf_xs[9])");
}

/* gitea #383 (RULED: native is the spec): a Domain DEADLINE bounds a
 * SYNC-CALLED PARKING callee. Natively the call is spawn + await under the
 * block's nursery, so the deadline cancels that child and the caller faults
 * at the CALL line with "the Domain's deadline expired"; the VM ran the callee
 * as frames of the caller, ignored the deadline, and reported the callee's own
 * fault (or none). Every needle is the CALL statement — the caller's site,
 * not the callee's — and assert_fault_position checks the message too. */
void
test_codegen_domain_deadline_sync_call(void)
{
    /* The issue's shape, then the callee that never faults at all. */
    assert_fault_position("domain_deadline_sync_call_callee_faults",
                          "dla_r: int = dla_kid(3)");
    assert_fault_position("domain_deadline_sync_call_no_fault",
                          "dlb_r: int = dlb_kid(3)");
    /* Two sync calls deep: the OUTERMOST cut call is blamed. */
    assert_fault_position("domain_deadline_sync_call_nested_calls",
                          "dlc_r: int = dlc_f(3)");
    /* Parks the VM already bounded, whose OWN expiry used to raise inside
     * the callee: a Domain-owning callee's await, and a recv that fails in
     * place. */
    assert_fault_position("domain_deadline_sync_call_callee_domain",
                          "dld_r: int = dld_kid(3)");
    assert_fault_position("domain_deadline_sync_call_callee_recv",
                          "dle_r: int = dle_kid(c)");
    assert_fault_position("domain_deadline_sync_call_method",
                          "dlf_r: int = b.get()");
    assert_fault_position("domain_deadline_sync_call_with_sibling",
                          "dlg_r: int = dlg_kid(3)");
    assert_fault_position("domain_deadline_sync_call_after_expiry",
                          "dlh_r: int = dlh_kid(3)");
    /* The timing pin (see the case's docstring for the margins). */
    assert_codegen_loaded_pure_value(
        "domain_deadline_sync_call_is_bounded_in_time", 7);
    /* What must NOT move: an in-time call, a pure call, the owner's own
     * unbounded sleep. */
    assert_codegen("domain_deadline_sync_call_in_time_unchanged");
#if !defined(_WIN32)
    /* LAST, and POSIX-only (sockets): the fd-wait park. Last because without
     * the bound it HANGS rather than fails, so every assert above reports
     * first. */
    assert_fault_position("domain_deadline_sync_call_callee_accept",
                          "dli_r: int = dli_kid()");
#endif
}

/* The numerical guard's NON-FAULTING half (gitea #50 D1).
 *
 * Both backends read ONE flag and classify from ONE bit test, so a parity diff
 * cannot catch a shared wrong answer here — the shared-C-core posture the bits
 * module records. Every case therefore carries an ABSOLUTE expectation as well
 * as the diff, and the cases are ordered so the DEFAULT-is-off one runs before
 * anything arms the process-global flag (tearDown restores it between test
 * functions, not between asserts).
 *
 * The cases import the pure-velo `velo` module, so the VM oracle needs no
 * libffi and this runs on every configuration. */
void
test_codegen_trap_numeric(void)
{
    assert_codegen_loaded_pure("trap_numeric_off_stores_non_finite");
    assert_case_vm_int("trap_numeric_off_stores_non_finite", 15);
    assert_codegen_loaded_pure("trap_numeric_toggle_round_trip");
    assert_case_vm_int("trap_numeric_toggle_round_trip", 31);
    assert_codegen_loaded_pure("trap_numeric_int_array_unaffected");
    assert_case_vm_int("trap_numeric_int_array_unaffected", 1101);
}

/* THE COMPUTE KERNELS AND ELEMENTWISE FUSION (gitea #49 T5 / #50 N3).
 *
 * ABSOLUTE VALUES EVERYWHERE, and the reason is the shared-C-core caveat the
 * bits module recorded: both backends call ONE implementation
 * (`velo/lang/tensorkern.h`), so a parity diff runs it twice and compares it
 * with itself. What the diff DOES prove is that the two backends REACH the
 * core the same way — the VM through four opcodes, the emitter through
 * cgarray.h — and that is a real property; the ANSWERS are pinned by the hand
 * computations in the case comments here and, independently of this file
 * altogether, by tests/unit/test_tensorkern.c and by the user-written triple
 * loop in examples/tensor_kernels.velo that recomputes the same product. */
/* SINGLETON-AXIS BROADCASTING for `+ - * /` (gitea #174, DEC-T-BCAST). An
 * operand axis whose extent is exactly 1 stretches to the other operand's
 * extent on that axis — natively a STRIDE-0 view over gitea #119's view
 * machinery, so nothing is copied — and the result takes the per-axis
 * stretch.
 *
 * EVERY PIN HERE IS ABSOLUTE AS WELL AS DIFFERENTIAL, and that is the rule
 * this whole feature had to be written under: both backends run ONE kernel
 * (`velo_tensor_binop`), so a codegen-parity case is blind by construction
 * to a wrong answer they share — tensorkern.h's own header states it, and
 * `assert_codegen_value`'s doc records the measurement that made it a rule.
 * The exact cases carry hand-computed integers; the two cross-oracles carry
 * a SECOND velo implementation (a materialized stretch, and a materialized
 * bias under `@grad`) that shares no line with the kernel.
 *
 * The run-time refusal — an axis that is neither equal nor 1, where the
 * compiler cannot see it — is a POSITIONED fault on both backends and is
 * pinned in test_codegen_fault_position, not here. */
void
test_codegen_tensor_broadcast(void)
{
    assert_codegen("tensor_bcast_ops_exact");
    assert_case_vm_int("tensor_bcast_ops_exact", 1);
    assert_codegen("tensor_bcast_outer_and_rank1_exact");
    assert_case_vm_int("tensor_bcast_outer_and_rank1_exact", 1);
    assert_codegen("tensor_bcast_dynamic_cross_oracle");
    assert_case_vm_int("tensor_bcast_dynamic_cross_oracle", 1);
    assert_codegen("tensor_bcast_dtypes_exact");
    assert_case_vm_int("tensor_bcast_dtypes_exact", 1);
    assert_codegen("tensor_bcast_view_operand_exact");
    assert_case_vm_int("tensor_bcast_view_operand_exact", 1);
    /* `@grad`'s half of the ruling: the adjoint of a stretched operand is
     * the SUM over the axes it stretched on. The two `_dream_fd` cases are
     * docs/classifier-app-design.md section 1.4's own `logistic_loss` and
     * `mlp_loss` WITH the dream's `b: Tensor[F32]` bias — the statement
     * D-CT8 could not compile — checked by central difference against the
     * undecorated forward task at a run-time batch shape. */
    assert_codegen_loaded_pure("grad_bcast_exact");
    assert_case_vm_int("grad_bcast_exact", 1);
    assert_codegen_loaded_pure("grad_bcast_cross_oracle");
    assert_case_vm_int("grad_bcast_cross_oracle", 1);
    assert_codegen_loaded_pure("grad_bcast_logreg_dream_fd");
    assert_case_vm_int("grad_bcast_logreg_dream_fd", 1);
    assert_codegen_loaded_pure("grad_bcast_mlp_dream_fd");
    assert_case_vm_int("grad_bcast_mlp_dream_fd", 1);
}

void
test_codegen_tensor_kernels(void)
{
    assert_codegen("tensor_elementwise_ops");
    assert_case_vm_int("tensor_elementwise_ops", 7992);
    assert_codegen("tensor_kernels_matmul_sum_relu");
    assert_case_vm_int("tensor_kernels_matmul_sum_relu", 842);
    /* THE FOUR TRANSCENDENTAL KERNELS (gitea #117, classifier slice C4):
     * exact mirrors of relu()/sum()'s own pins just above, over every float
     * storage format, fusion, dynamic shapes, row views and the
     * scalar/tensor agreement. Every expected value is 0 (a bit-encoded
     * failure count; see each case's own comment for what each bit names). */
    assert_codegen("tensor_unaryfn_f32_hand_computed");
    assert_case_vm_int("tensor_unaryfn_f32_hand_computed", 0);
    assert_codegen("tensor_unaryfn_f64_hand_computed");
    assert_case_vm_int("tensor_unaryfn_f64_hand_computed", 0);
    assert_codegen("tensor_unaryfn_f16_hand_computed");
    assert_case_vm_int("tensor_unaryfn_f16_hand_computed", 0);
    assert_codegen("tensor_unaryfn_bf16_hand_computed");
    assert_case_vm_int("tensor_unaryfn_bf16_hand_computed", 0);
    /* Imports `velo.set_trap_numeric_enabled` (@native, no @extern) — the
     * REAL loader is needed to resolve it, and it needs no libffi (pure). */
    assert_codegen_loaded_pure("tensor_sigmoid_tanh_extremes");
    assert_case_vm_int("tensor_sigmoid_tanh_extremes", 0);
    assert_codegen("tensor_unaryfn_fusion_f16_bit_exact");
    assert_case_vm_int("tensor_unaryfn_fusion_f16_bit_exact", 0);
    assert_codegen("tensor_unaryfn_fusion_log_f16_bit_exact");
    assert_case_vm_int("tensor_unaryfn_fusion_log_f16_bit_exact", 0);
    assert_codegen("tensor_unaryfn_dynamic_shape");
    assert_case_vm_int("tensor_unaryfn_dynamic_shape", 0);
    assert_codegen("tensor_unaryfn_row_view_receiver");
    assert_case_vm_int("tensor_unaryfn_row_view_receiver", 0);
    /* Imports `math.exp/log/tanh` (`@native` rows over libm): no libffi
     * needed, so not FFI-gated. */
    assert_codegen_loaded_pure("tensor_unaryfn_matches_scalar_math");
    assert_case_vm_int("tensor_unaryfn_matches_scalar_math", 0);
    /* `matmul_accel` (T6-3) — the one thing a parity case CAN pin about the
     * delegated spelling, and the two things it cannot. It can pin that the
     * name lowers natively and runs on the VM (the gate/emitter pair is the
     * half that drifts), and that with no delegate installed it equals
     * `matmul` — the case computes both products and returns their difference
     * times 1000 plus an absolute hand value, so neither a divergence nor a
     * pair of identically-wrong kernels passes. It cannot see the low-bit
     * difference a real delegate makes; that is a tolerance question and
     * lives in test_tensoraccel_cblas.c. */
    assert_codegen("tensor_matmul_accel_agrees");
    assert_case_vm_int("tensor_matmul_accel_agrees", 212);
    /* A FUSED CHAIN AND ITS STEPWISE TWIN, in one program: the case computes
     * `(a * b + c).relu()` both ways and returns both sums, so the value
     * assertion alone would catch a fused loop that computed something else.
     * What it CANNOT see is whether fusion happened at all — that is the
     * emitted-C pin below. */
    assert_codegen("tensor_fusion_chain");
    assert_case_vm_int("tensor_fusion_chain", 995);
    /* THE FUSION-TRAP PAIR'S DISARMED HALF: a chain whose INTERMEDIATE is
     * -Inf and whose result is finite. Disarmed, the intermediate is not
     * observable, so the fused emitter and the unfused VM must agree — and
     * they answer 6. The armed half is a FAULT and lives with the fault
     * positions (assert_fault_position) and the error-code agreement. */
    /* THE INTEGER-CLASS ARM of the fused loop. Every other fusion case is a
     * float format, so without this the `_i64` half of `fuse_scalar_expr`
     * ships unrun — an arm nothing executes is not coverage, however
     * obviously right it reads. */
    assert_codegen("tensor_fusion_integer_class");
    assert_case_vm_int("tensor_fusion_integer_class", 540);
    /* EVERY BLOCK CONTEXT a fused statement can appear in — a while body, an
     * if arm, a for body, a `with Domain()` body, a spawned child and a sync
     * helper. The checklist a new construct owes, and the one whose omission
     * is a segfault rather than a refusal. */
    assert_codegen("tensor_fusion_every_block_context");
    assert_case_vm_int("tensor_fusion_every_block_context", 63);
    /* THE TARGET IS ALSO A LEAF, so the fused statement must bind it only
     * after every leaf is lowered — the ordering the LET arm's own comment
     * learned once already. */
    assert_codegen("tensor_fusion_self_referential");
    assert_case_vm_int("tensor_fusion_self_referential", 801);
    assert_codegen("tensor_fusion_intermediate_disarmed");
    assert_case_vm_int("tensor_fusion_intermediate_disarmed", 6);
    /* THE VM/NATIVE ROUNDING DIVERGENCE (gitea #50 tensor-fp fix): the VM's
     * ordinary compile of a fused-eligible chain used to MATERIALISE each
     * intermediate array (narrowing to the storage format at every op)
     * where native's automatic fusion narrows exactly once, in one double
     * accumulator. `tensor_fusion_chain` above cannot see this class — its
     * hand-picked integers round exactly either way — so these three cases
     * use exhaustively-searched values that disagree in the last bit. See
     * fuse.h and docs/tensor-design.md for the full argument. */
    assert_codegen("tensor_fusion_rounding_exact");
    assert_case_vm_int("tensor_fusion_rounding_exact", 0);
    assert_codegen("tensor_fusion_rounding_f16");
    assert_case_vm_int("tensor_fusion_rounding_f16", 0);
    assert_codegen("tensor_fusion_rounding_f64_unaffected");
    assert_case_vm_int("tensor_fusion_rounding_f64_unaffected", 0);
    /* A STACK-DEPTH REGRESSION PIN (review-caught): fuse_max_depth's fixed
     * left-then-right bound, not the textbook Sethi-Ullman optimal-order
     * count that under-allocates for a right-nested chain. */
    assert_codegen("tensor_fusion_deep_right_chain");
    /* ELEMENTWISE `/` AND TENSOR-SCALAR BROADCAST (gitea #116, classifier
     * C3). Every value case below carries its own ORACLE — either a hand loop
     * of ordinary scalar arithmetic stored through a tensor of the same
     * dtype, or a constant computed outside the program — because both
     * backends run one C core and a parity comparison alone would diff two
     * identical wrong answers clean (tensorkern.h's shared-kernel caveat). */
    assert_codegen("tensor_division_elementwise");
    assert_case_vm_int("tensor_division_elementwise", 0);
    /* F16/BF16 are where a SECOND rounding point is observable at all; F32
     * and F64 hide most of them, so the narrow formats are not a nicety. */
    assert_codegen("tensor_division_narrow_dtypes");
    assert_case_vm_int("tensor_division_narrow_dtypes", 0);
    /* EVERY OPERATOR IN BOTH OPERAND ORDERS. `-` and `/` do not commute, so
     * the side the program wrote has to survive the checker, an opcode
     * operand on the VM and a literal argument natively — three places it
     * could be dropped, each of which would answer `s - t` for `t - s`. */
    assert_codegen("tensor_scalar_broadcast_orders");
    assert_case_vm_int("tensor_scalar_broadcast_orders", 0);
    /* THE ROUNDING RULE FOR THE SCALAR ITSELF, and the only case that can see
     * it: pre-narrowing `0.1` to F16 before multiplying is a second rounding
     * point with a different answer, and its expected constant is external. */
    assert_codegen("tensor_scalar_is_not_prenarrowed");
    assert_case_vm_int("tensor_scalar_is_not_prenarrowed", 0);
    /* The integer-class broadcast kernels (`velo_tensor_binop_si` and the
     * emitter's `_si` spelling), including the I8 wrap — an arm no float case
     * reaches. */
    assert_codegen("tensor_scalar_broadcast_integer");
    assert_case_vm_int("tensor_scalar_broadcast_integer", 0);
    /* The LEGAL half of the class rule: an int scalar into a float tensor
     * converts exactly (the VM's trailing I2F, native's `(double)` cast). */
    assert_codegen("tensor_scalar_int_into_a_float_tensor");
    assert_case_vm_int("tensor_scalar_int_into_a_float_tensor", 0);
    /* A `bool` SCALAR IS AN INT (gitea #135) -- both dtype classes, both
     * operand orders, an absolute value check because the two backends share
     * one kernel here and a diff-only pin cannot see a shared wrong answer. */
    assert_codegen_value("tensor_scalar_bool_broadcast", 0);
    /* An overflowing quotient is still IEEE — the zero-divisor rule is the
     * one thing division adds — and both backends must SPELL the infinity the
     * same way. */
    assert_codegen("tensor_division_overflows_to_inf");
    /* `/` over a dynamically shaped operand (gitea #112): the run-time half
     * of the per-axis agreement rule, which division rides with nothing
     * added. */
    assert_codegen("tensor_division_dynamic_shape");
    assert_case_vm_int("tensor_division_dynamic_shape", 0);
    /* THE SGD STEP AND A DIVIDING CHAIN, both pinned the way the tensor-fp
     * fix's own cases are: an exhaustively-searched F16 triple where fusing
     * (one rounding) and materialising (two) disagree in the last bit, with
     * the single-rounded answer as an EXTERNAL constant. A backend that
     * stopped fusing these — or fused them without holding the scalar at full
     * precision — answers the other constant and the case says which. */
    assert_codegen("tensor_fusion_scalar_chain_rounds_once");
    assert_case_vm_int("tensor_fusion_scalar_chain_rounds_once", 0);
    assert_codegen("tensor_fusion_division_rounds_once");
    assert_case_vm_int("tensor_fusion_division_rounds_once", 0);
    /* Scalars on both sides of several operators, two literals among them —
     * the recipe's scalar vector is NOT deduped, so `(t * 2.0 + 1.0) / s`
     * pushes three operands and each step must index the right one. */
    assert_codegen("tensor_fusion_scalar_mixed_chain");
    assert_case_vm_int("tensor_fusion_scalar_mixed_chain", 0);
    /* The integer arm of the fused loop's SCALAR step, which no float case
     * reaches — the same "an arm nothing executes is not coverage" rule the
     * integer fusion case above records. */
    assert_codegen("tensor_fusion_scalar_integer_class");
    assert_case_vm_int("tensor_fusion_scalar_integer_class", 0);
    /* DYNAMICALLY SHAPED TENSORS (gitea #112) — a rank-2 shape whose extents
     * arrive at the constructor and ride the descriptor. Each case asserts an
     * ABSOLUTE expectation (its `bad` bits) as well as VM == native, because
     * two backends reading the same wrong shape out of the same descriptor
     * would agree: the crossing case's reduce, the fusion case's in-program
     * unfused reference and the agreement case's hand-computed products are
     * the external oracles. */
    assert_codegen("tensor_dynamic_shape_build_and_read");
    assert_codegen("tensor_dynamic_static_agreement");
    assert_codegen("tensor_dynamic_crosses_boundary");
    assert_codegen("tensor_dynamic_fused_matches_unfused");
    assert_codegen("tensor_dynamic_reshape_and_transpose");
    assert_codegen("tensor_dynamic_half_formats");
    /* RUN-TIME ROW VIEWS AND MINI-BATCHES (gitea #119, classifier C6) — `t[i]`
     * at an index the compiler cannot fold, and `t[lo:hi]` at bounds it cannot
     * fold. Both are VIEWS, so the cases that matter most are the two ALIASING
     * ones: a read-only case stays green whether the subscript aliases or
     * copies, which is exactly what the teeth-check neuters. The rest are the
     * axes a view's staticness used to be assumed on — rank 3 (the general
     * k-of-n rule rather than a row special case), a TRANSPOSED base (strides
     * inherited, not rebuilt), a dynamic shape, F16/BF16, fusion, the region
     * crossing, and the two positioned faults. Each carries an ABSOLUTE
     * expectation as well as VM == native, since two backends reading the same
     * wrong offset out of the same descriptor would agree. */
    assert_codegen("tensor_row_view_reads_and_len");
    assert_case_vm_int("tensor_row_view_reads_and_len", 1134320);
    assert_codegen("tensor_row_view_aliases_base");
    assert_case_vm_int("tensor_row_view_aliases_base", 582);
    assert_codegen("tensor_row_view_dynamic_shape");
    assert_case_vm_int("tensor_row_view_dynamic_shape", 0);
    assert_codegen("tensor_row_view_rank3");
    assert_case_vm_int("tensor_row_view_rank3", 341351);
    assert_codegen("tensor_row_view_of_transpose");
    assert_case_vm_int("tensor_row_view_of_transpose", 2123);
    assert_codegen("tensor_row_view_kernels_and_fusion");
    assert_case_vm_int("tensor_row_view_kernels_and_fusion", 0);
    assert_codegen("tensor_row_view_half_formats");
    assert_case_vm_int("tensor_row_view_half_formats", 0);
    assert_codegen("tensor_row_view_index_evaluated_once");
    assert_codegen("tensor_row_view_crosses_spawn");
    assert_case_vm_int("tensor_row_view_crosses_spawn", 0);
    assert_codegen("tensor_row_range_batches");
    assert_case_vm_int("tensor_row_range_batches", 0);
    assert_codegen("tensor_row_range_aliases_and_composes");
    assert_case_vm_int("tensor_row_range_aliases_and_composes", 20923);
    assert_codegen("tensor_row_range_of_transpose");
    assert_case_vm_int("tensor_row_range_of_transpose", 11246);
    assert_codegen("tensor_row_range_dynamic_and_crosses");
    assert_case_vm_int("tensor_row_range_dynamic_and_crosses", 0);
    assert_case_vm_int("tensor_fusion_deep_right_chain", 0);
    /* `mean()` AND THE AXIS REDUCTIONS (gitea #118, classifier slice C5).
     * Every expectation is either 0 (a bit-encoded failure count; see each
     * case's own comment for what each bit names) or an absolute hand
     * computation — the #12 shared-core caveat this whole function's own
     * header comment states. */
    assert_codegen("tensor_mean_full_reduce");
    assert_case_vm_int("tensor_mean_full_reduce", 0);
    assert_codegen("tensor_axis_reduce_hand_computed");
    assert_case_vm_int("tensor_axis_reduce_hand_computed", 0);
    assert_codegen("tensor_axis_reduce_f16_order");
    assert_case_vm_int("tensor_axis_reduce_f16_order", 0);
    assert_codegen("tensor_axis_reduce_of_transpose");
    assert_case_vm_int("tensor_axis_reduce_of_transpose", 0);
    assert_codegen("tensor_axis_reduce_dynamic_shape");
    assert_case_vm_int("tensor_axis_reduce_dynamic_shape", 0);
    assert_codegen("tensor_axis_reduce_not_fused");
    assert_case_vm_int("tensor_axis_reduce_not_fused", 0);
}

/* `@grad` (gitea #49 T7-1, widened T7-2) — the autograd transform. Every
 * case returns an ENCODED int (0 on every individual check, else the sum of
 * the failed checks' bits; the case's own docstring is normative), which is
 * what makes this ordinary `assert_case_vm_int` pin ALSO an
 * independent-oracle pin: a wrong VJP would still make BOTH backends agree
 * (parity's evidence-rule blind spot, restated in the case comments), but it
 * would make the PROGRAM's own finite-difference/hand-computed check fail,
 * which flips the expected `1` to something else on both sides.
 * `assert_codegen` still pins ordinary backend agreement (native == VM) on
 * top of that. */
void
test_codegen_grad_autograd(void)
{
    assert_codegen_loaded_pure("grad_elementwise_exact");
    assert_case_vm_int("grad_elementwise_exact", 1);
    assert_codegen_loaded_pure("grad_elementwise_fd");
    assert_case_vm_int("grad_elementwise_fd", 1);

    /* T7-2: the value-oracle case exercising ALIAS and tensor-ADD (a T7-1
     * reviewer nit — grad_elementwise_exact/fd never reach either on their
     * own), plus an exact + FD case for each of the three new kernels, plus
     * the realistic composite ("Pins" bullet: matmul -> relu -> sum). */
    assert_codegen_loaded_pure("grad_alias_tensoradd_exact");
    assert_case_vm_int("grad_alias_tensoradd_exact", 1);
    assert_codegen_loaded_pure("grad_relu_exact");
    assert_case_vm_int("grad_relu_exact", 1);
    assert_codegen_loaded_pure("grad_relu_fd");
    assert_case_vm_int("grad_relu_fd", 1);
    assert_codegen_loaded_pure("grad_sum_exact");
    assert_case_vm_int("grad_sum_exact", 1);
    assert_codegen_loaded_pure("grad_sum_fd");
    assert_case_vm_int("grad_sum_fd", 1);
    assert_codegen_loaded_pure("grad_matmul_exact");
    assert_case_vm_int("grad_matmul_exact", 1);
    assert_codegen_loaded_pure("grad_matmul_nonsquare_exact");
    assert_case_vm_int("grad_matmul_nonsquare_exact", 1);
    assert_codegen_loaded_pure("grad_matmul_fd");
    assert_case_vm_int("grad_matmul_fd", 1);
    assert_codegen_loaded_pure("grad_matmul_relu_sum_fd");
    assert_case_vm_int("grad_matmul_relu_sum_fd", 1);

    /* T7-3, DEC-T7-4: the accel adjoint spelling — same FD oracle, over a
     * forward that calls 'matmul_accel' instead of 'matmul'. */
    assert_codegen_loaded_pure("grad_matmul_accel_ok");
    assert_case_vm_int("grad_matmul_accel_ok", 1);

    /* T7-4 (the fence-hardening census, a reviewer nit from T7-2): `p.matmul
     * (p)` — the same tracked name as both matmul operands, FD-verified
     * correct during T7-2's own development but never given a pinned case
     * until now. */
    assert_codegen_loaded_pure("grad_matmul_self_exact");
    assert_case_vm_int("grad_matmul_self_exact", 1);
    assert_codegen_loaded_pure("grad_matmul_self_fd");
    assert_case_vm_int("grad_matmul_self_fd", 1);

    /* gitea #113 (classifier C7): the VJPs are LOOPS now, not an unroll, so
     * the extent ceiling those three unrolled sites imposed ("every extent
     * in [1, 32], at most 256 elements in total") is gone. These five pin
     * that the ceiling is gone AND that the loop form computes the same
     * gradient: two hand-EXACT cases just past the two old caps (33 elements
     * rank 1; 400 elements rank 2, non-collapsible indices), and three
     * finite-difference cases at the sizes a real model needs — a rank-1
     * chain at 1000, the logistic-regression shape at [64, 32], and
     * `classifier_train.velo`'s own [1000, 64] against a 32-document batch,
     * which is 250x the old total. Every case already in this function
     * passes UNCHANGED across the slice, which is the bit-exactness
     * evidence: the loop nests visit the elements in exactly the flat order
     * the unroll did (`_ag_wrap_loops`' own doc has the argument). */
    assert_codegen_loaded_pure("grad_loop_extent_past_old_cap_exact");
    assert_case_vm_int("grad_loop_extent_past_old_cap_exact", 1);
    assert_codegen_loaded_pure("grad_loop_rank2_past_old_cap_exact");
    assert_case_vm_int("grad_loop_rank2_past_old_cap_exact", 1);
    assert_codegen_loaded_pure("grad_loop_rank1_len1000_fd");
    assert_case_vm_int("grad_loop_rank1_len1000_fd", 1);
    assert_codegen_loaded_pure("grad_loop_logreg_64x32_fd");
    assert_case_vm_int("grad_loop_logreg_64x32_fd", 1);
    assert_codegen_loaded_pure("grad_loop_logreg_1000x64_fd");
    assert_case_vm_int("grad_loop_logreg_1000x64_fd", 1);

    /* gitea #114 (classifier C8, DEC-TM-14): EVERY Tensor parameter is
     * differentiated unless `@grad[constants=[...]]` names it, so the
     * sibling takes one `<name>_grad` out-parameter per tracked param in
     * PARAMETER order. Six cases: both operands of a matmul at once (the
     * second one's adjoint was always computed and always discarded);
     * the dream's own `loss(x, w, b)` at [64, 32] and at the classifier's
     * [1000, 64], where the bias gradient is the one that did not exist
     * before this slice; the four-parameter MLP, whose four gradients are
     * four DIFFERENT numbers so an out-parameter order swap is a failure
     * rather than a coincidence; a tracked parameter the body never reads
     * (its gradient is a written ZERO, not an untouched out-parameter);
     * and the two spellings side by side, where the marking removes an
     * out-parameter and changes nothing else. The nine pre-existing
     * multi-Tensor-parameter cases above now spell `constants`, which
     * is what they always silently got — their numbers are unchanged.
     * (Spelled `@grad_const[[...]]`, a second macro, until gitea #145 gave
     * a macro optional arguments; DEC-MACRO-11. No number moved.) */
    assert_codegen_loaded_pure("grad_multi_matmul_both_fd");
    assert_case_vm_int("grad_multi_matmul_both_fd", 1);
    assert_codegen_loaded_pure("grad_multi_logreg_64x32_fd");
    assert_case_vm_int("grad_multi_logreg_64x32_fd", 1);
    assert_codegen_loaded_pure("grad_multi_logreg_1000x64_fd");
    assert_case_vm_int("grad_multi_logreg_1000x64_fd", 1);
    assert_codegen_loaded_pure("grad_multi_mlp_fd");
    assert_case_vm_int("grad_multi_mlp_fd", 1);
    assert_codegen_loaded_pure("grad_multi_unread_param_zero");
    assert_case_vm_int("grad_multi_unread_param_zero", 1);
    assert_codegen_loaded_pure("grad_const_vs_default_exact");
    assert_case_vm_int("grad_const_vs_default_exact", 1);

    /* gitea #115 (classifier C9): the op-set widening -- tensor/tensor `/`,
     * a tensor<->scalar broadcast (`+ - * /`, both operand orders), the
     * four transcendental kernels `exp()`/`log()`/`sigmoid()`/`tanh()`, and
     * `transpose()`. Each hand-exact case below chooses power-of-two-only
     * operands so the check is bit-exact rather than a tolerance (the
     * project's own `grad_relu_exact`/`grad_matmul_nonsquare_exact`
     * discipline); the four transcendentals are irrational at a non-zero
     * input, so their oracle is the central-difference convention
     * (`grad_elementwise_fd`'s own evidence-rule paragraph) instead. */
    assert_codegen_loaded_pure("grad_div_exact");
    assert_case_vm_int("grad_div_exact", 1);
    assert_codegen_loaded_pure("grad_broadcast_add_sub_exact");
    assert_case_vm_int("grad_broadcast_add_sub_exact", 1);
    assert_codegen_loaded_pure("grad_broadcast_mul_div_exact");
    assert_case_vm_int("grad_broadcast_mul_div_exact", 1);
    assert_codegen_loaded_pure("grad_broadcast_param_exact");
    assert_case_vm_int("grad_broadcast_param_exact", 1);
    /* Review finding: the accepted twin of `grad_body_scalar_derived`
     * (meta.velo) — a broadcast scalar bound from a literal or aliasing a
     * parameter carries no hidden gradient and is accepted, not refused. */
    assert_codegen_loaded_pure("grad_broadcast_literal_local_exact");
    assert_case_vm_int("grad_broadcast_literal_local_exact", 1);
    assert_codegen_loaded_pure("grad_div_scalar_chain_exact");
    assert_case_vm_int("grad_div_scalar_chain_exact", 1);
    assert_codegen_loaded_pure("grad_transpose_exact");
    assert_case_vm_int("grad_transpose_exact", 1);
    assert_codegen_loaded_pure("grad_exp_fd");
    assert_case_vm_int("grad_exp_fd", 1);
    assert_codegen_loaded_pure("grad_log_fd");
    assert_case_vm_int("grad_log_fd", 1);
    assert_codegen_loaded_pure("grad_sigmoid_fd");
    assert_case_vm_int("grad_sigmoid_fd", 1);
    assert_codegen_loaded_pure("grad_tanh_fd");
    assert_case_vm_int("grad_tanh_fd", 1);

    /* The op set composed into the actual losses it exists for: the
     * dream's own sigmoid/log-loss logistic regression at its own [64, 32]
     * shape and at `classifier_train.velo`'s [1000, 64], and an MLP with a
     * TANH hidden layer (the relu one is `grad_multi_mlp_fd` above). */
    assert_codegen_loaded_pure("grad_logreg_sigmoid_logloss_64x32_fd");
    assert_case_vm_int("grad_logreg_sigmoid_logloss_64x32_fd", 1);
    assert_codegen_loaded_pure("grad_logreg_sigmoid_logloss_1000x64_fd");
    assert_case_vm_int("grad_logreg_sigmoid_logloss_1000x64_fd", 1);
    assert_codegen_loaded_pure("grad_mlp_tanh_hidden_fd");
    assert_case_vm_int("grad_mlp_tanh_hidden_fd", 1);

    /* gitea #173 (DEC-TM-16): RUN-TIME EXTENTS. A Tensor parameter's rank is
     * still static; each extent is now either a compile-time literal (the
     * pre-#173 path, unchanged and byte-identical — MEASURED: the emitted
     * `loss_grad` for a literal-shaped `@grad` program diffs clean across
     * the slice) or a run-time value read off the ARGUMENT, `len(v)` at axis
     * 0 and `len(v[0])` at axis 1.
     *
     * THE ORACLE IS THE LITERAL TWIN. A synthesized gradient has no
     * independent reference, so the five `_cross_oracle` cases below run the
     * SAME data through a literal-shaped `@grad` and a run-time-shaped one
     * and require BIT-FOR-BIT equality — the TM-S6 pattern, re-pointed from
     * "macro vs. the C builtin it replaced" to "run-time extents vs. the
     * literal path that already worked". Between them they cover the whole
     * op set: elementwise `+ - * /` and both broadcast orders; the kernel
     * chain matmul/relu/exp/log/sigmoid/tanh/transpose/sum at a NON-square
     * shape; rank 1 (its own arm everywhere in the macro); one parameter
     * whose extents are MIXED (`[_, 3]`); and `constants=[...]` carrying
     * the dynamic shapes, which is the classifier's own arrangement.
     *
     * Two cases are NOT cross-oracles on purpose, because a cross-oracle is
     * blind to a wrong answer the two expansions share:
     * `grad_dynamic_linear_bias_exact` is hand-computed in F32-exact powers
     * of two, and `grad_dynamic_logreg_fd`/`_mlp_fd` are central-difference
     * against the undecorated forward task at the classifier's own loss
     * shapes, with `n`/`d` taken from `len()` and never written as literals.
     *
     * The two `_mismatch` cases are the fault half of DEC-T-DYN's rule —
     * an extent agreement that only the run time can check is a POSITIONED
     * FAULT, pinned on both backends by assert_fault_position (below, in
     * test_codegen_fault_position), not here.
     *
     * `autograd_literal_binds_len_ok` is the accepted twin of meta.velo's
     * `autograd_dynamic_binds_len`: `len` joins `range` as a free name the
     * sibling calls, so it is refused where a dynamic extent reaches the
     * expansion and left alone where none does. */
    assert_codegen_loaded_pure("grad_dynamic_elementwise_cross_oracle");
    assert_case_vm_int("grad_dynamic_elementwise_cross_oracle", 1);
    assert_codegen_loaded_pure("grad_dynamic_kernels_cross_oracle");
    assert_case_vm_int("grad_dynamic_kernels_cross_oracle", 1);
    assert_codegen_loaded_pure("grad_dynamic_rank1_cross_oracle");
    assert_case_vm_int("grad_dynamic_rank1_cross_oracle", 1);
    assert_codegen_loaded_pure("grad_dynamic_mixed_extents_cross_oracle");
    assert_case_vm_int("grad_dynamic_mixed_extents_cross_oracle", 1);
    assert_codegen_loaded_pure("grad_dynamic_constants_cross_oracle");
    assert_case_vm_int("grad_dynamic_constants_cross_oracle", 1);
    assert_codegen_loaded_pure("grad_dynamic_linear_bias_exact");
    assert_case_vm_int("grad_dynamic_linear_bias_exact", 1);
    assert_codegen_loaded_pure("grad_dynamic_logreg_fd");
    assert_case_vm_int("grad_dynamic_logreg_fd", 1);
    assert_codegen_loaded_pure("grad_dynamic_mlp_fd");
    assert_case_vm_int("grad_dynamic_mlp_fd", 1);
    assert_codegen_loaded_pure("autograd_literal_binds_len_ok");
    assert_case_vm_int("autograd_literal_binds_len_ok", 1);
}

/* `@autograd` (gitea #50 TM-S5 + TM-S6, docs/tensor-macro-design.md
 * DEC-TM-8/10) -- `@grad` re-expressed as a velo stdlib MACRO over the
 * curated `ast` module: TM-S5 shipped the elementwise op set (alias, +, -, *,
 * /, index, literal); TM-S6 adds the three named kernels `relu()`/`sum()`/
 * `matmul()`/`matmul_accel()`, so the FULL `@grad` op set is now covered.
 * THE THREE ORACLES (DEC-TM-10): (1) `assert_codegen` below is VM==native
 * on every case; (2) `autograd_fd` is the existing central-difference
 * oracle re-pointed at the macro's sibling; (3) `autograd_cross_
 * elementwise_exact`/`autograd_cross_ops_exact` (elementwise) and
 * `autograd_cross_relu_exact`/`_sum_exact`/`_matmul_exact` (TM-S6's
 * kernels) are the oracle NO BUILTIN EVER HAD — the IDENTICAL body
 * decorated once `@grad` (the C builtin) and once `@autograd` (the
 * macro), both siblings called on the SAME inputs, gradients compared for
 * EXACT equality. A wrong VJP in the macro would still satisfy VM==native
 * (parity's own blind spot) but would fail the cross-check, the hand-exact
 * numbers, or both. */
void
test_codegen_autograd_macro(void)
{
    assert_codegen_loaded_pure("autograd_cross_elementwise_exact");
    assert_case_vm_int("autograd_cross_elementwise_exact", 1);
    assert_codegen_loaded_pure("autograd_fd");
    assert_case_vm_int("autograd_fd", 1);
    assert_codegen_loaded_pure("autograd_cross_ops_exact");
    assert_case_vm_int("autograd_cross_ops_exact", 1);
    assert_codegen_loaded_pure("autograd_const_tensor_exact");
    assert_case_vm_int("autograd_const_tensor_exact", 1);
    assert_codegen_loaded_pure("autograd_unreached_instr_no_adjoint");
    assert_case_vm_int("autograd_unreached_instr_no_adjoint", 1);
    assert_codegen_loaded_pure("autograd_alias_tensoradd_exact");
    assert_case_vm_int("autograd_alias_tensoradd_exact", 1);

    /* TM-S6: the per-KERNEL cross-oracle for relu()/sum()/matmul() — the
     * elementwise cases above never reach any of the three; each case's
     * own docstring has the derivation. */
    assert_codegen_loaded_pure("autograd_cross_relu_exact");
    assert_case_vm_int("autograd_cross_relu_exact", 1);
    assert_codegen_loaded_pure("autograd_cross_sum_exact");
    assert_case_vm_int("autograd_cross_sum_exact", 1);
    assert_codegen_loaded_pure("autograd_cross_matmul_exact");
    assert_case_vm_int("autograd_cross_matmul_exact", 1);
}

/* FUSION ACTUALLY HAPPENED — an emitted-C pin, because no value assertion can
 * see it (gitea #50 N3).
 *
 * The fused and unfused forms are value-identical by construction, which is
 * the whole point of the transform and also why `tensor_fusion_chain`'s
 * numbers stay green with the pass removed. The evidence has to be structural.
 *
 * THE NEEDLE IS `velo_lang_trap_numeric_enabled`, and it is the fusion GUARD
 * rather than an incidental string: nothing else in an emitted translation
 * unit ever names it — the numerical guard's ordinary reads all happen inside
 * `velo_cgarray_set_f64`, in the fixed header, never in generated code — so
 * its presence means this statement was emitted as a guarded fused loop and
 * its absence means it was not. The second assertion is the payoff itself:
 * inside the fused arm there is no `velo_cgtensor_` call at all, because the
 * two intermediates never become blocks. */
void
test_codegen_tensor_fusion_is_emitted(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "tensor_fusion_chain", &loaded, &diag),
        diag.msg);

    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t cdiag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, mem, &cdiag));
    velo_close_memstream(mem, &buf, &len);

    const char *guard = strstr(buf, "!velo_lang_trap_numeric_enabled()");
    TEST_ASSERT_NOT_NULL_MESSAGE(
        guard,
        "no fusion guard in the emitted C: the elementwise chain was lowered "
        "as three kernel calls with two intermediate blocks, which is "
        "value-identical and therefore invisible to every other assertion "
        "here");
    /* The fused arm runs from the guard to its closing `}` before the `else`;
     * an ALLOCATING kernel call inside it would mean an intermediate block
     * after all.
     *
     * `velo_cgtensor_relu` and not the `velo_cgtensor_` PREFIX, which is the
     * needle this started as: the fusion CONDITION itself names
     * `velo_cgtensor_flat` and `velo_cgtensor_fuse_ok` (the contiguity and
     * shape predicates), both of which sit between the guard and the opening
     * brace — so the prefix matched the condition and the assertion failed
     * against correct output. */
    {
        const char *els = strstr(guard, "} else {");
        const char *kern = strstr(guard, "velo_cgtensor_relu");
        TEST_ASSERT_NOT_NULL_MESSAGE(els, "the fused arm has no unfused twin");
        TEST_ASSERT_TRUE_MESSAGE(
            kern == NULL || kern > els,
            "the FUSED arm still calls a kernel helper, so an intermediate "
            "tensor is still allocated — the one thing fusing this chain was "
            "for");
    }
    /* …and the unfused twin IS there, which is what makes an armed numerical
     * guard behave exactly like the VM rather than merely similarly. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(buf, "velo_cgtensor_relu"),
                                 "the guarded fallback arm is missing");
    free(buf);
    velo_lang_loaded_free(&loaded);
}

/* --LINK-LIBS' OWN PREDICATE (the --link-libs REFINEMENT, DEC-T6-5(a)): the
 * one bit codegen sets at its kernel-funnel emission sites, surfaced through
 * velo_lang_codegen_used_tensor_kernel(). Unconditional on CBLAS being built
 * at all — the bit tracks what got EMITTED, not what a delegate could later
 * do with it — so this runs identically on the default OFF build.
 *
 * THE BIT IS NARROWER THAN "any named kernel" (review caught this before it
 * shipped): only `velo_cgtensor_binop` and `velo_cgtensor_matmul` ever call a
 * `velo_tensor_accel_*` entry point (tensorkern.h) — `velo_cgtensor_relu` and
 * `_sum_f`/`_sum_i` call neither, so a relu-only/sum-only program never
 * reaches the delegate and must NOT set the bit. Three programs pin the
 * three distinct answers:
 *
 * - `for_range_sum`: tensor-free (plain int arithmetic, no Array/Tensor at
 *   all) -> false. Printing the runtime row for it is DEC-T6-4-2's own
 *   measured defect (a program that never reaches the delegate told to link
 *   it anyway).
 * - `array_widen_to_dynamic`: calls ONLY `.sum()` (via its `fsum` helper),
 *   no matmul and no elementwise Array/Tensor binop anywhere -> false. THIS
 *   is the discriminating case the matmul-bearing one below cannot be: a
 *   version of this bit that (wrongly) set on every named kernel would pass
 *   `for_range_sum` and `tensor_kernels_matmul_sum_relu` identically to a
 *   correct one, and only a matmul-free relu/sum program tells them apart.
 * - `tensor_kernels_matmul_sum_relu`: calls `.matmul()` (plus `.relu()` and
 *   `.sum()`) -> true, because it contains a matmul call, not merely because
 *   it names a kernel. */
void
test_codegen_used_tensor_kernel_flag(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "for_range_sum", &loaded, &diag), diag.msg);
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, sink, NULL));
    fclose(sink);
    TEST_ASSERT_FALSE_MESSAGE(
        velo_lang_codegen_used_tensor_kernel(),
        "a tensor-free program set the tensor-kernel bit -- --link-libs "
        "would wrongly print the runtime CBLAS row for it");
    velo_lang_loaded_free(&loaded);

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "array_widen_to_dynamic", &loaded, &diag),
        diag.msg);
    sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, sink, NULL));
    fclose(sink);
    TEST_ASSERT_FALSE_MESSAGE(
        velo_lang_codegen_used_tensor_kernel(),
        "a sum-only program (no matmul, no array binop) set the "
        "tensor-kernel bit -- velo_tensor_sum_f/_sum_i call no "
        "velo_tensor_accel_* entry point at all, so --link-libs would "
        "wrongly print a runtime row this program's link never needs");
    velo_lang_loaded_free(&loaded);

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "tensor_kernels_matmul_sum_relu", &loaded,
                       &diag),
        diag.msg);
    sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, sink, NULL));
    fclose(sink);
    TEST_ASSERT_TRUE_MESSAGE(
        velo_lang_codegen_used_tensor_kernel(),
        "a program calling matmul (alongside relu/sum) left the "
        "tensor-kernel bit unset -- --link-libs would wrongly omit the "
        "runtime CBLAS row for it");
    velo_lang_loaded_free(&loaded);
}

/* Tensor macro epic TM-S1 (gitea #50, docs/tensor-macro-design.md):
 * `@elementwise`, the macro system's first tree-REWRITING macro. DEC-TM-10
 * (1) VM==native parity on the representative kernels (sigmoid -- outside
 * the closed auto-fusion set -- and the SGD step, the corpus's own missing
 * op), (2) exact equality against the builtin chain, and the two hygiene
 * value pins (a placeholder equal to an input name; two invocations in one
 * scope) and the guard case (DEC-TM-4) -- every one of these ALSO needs the
 * independent VM value oracle (`assert_case_vm_int`), since `assert_codegen`
 * alone only proves the two backends agree with EACH OTHER, not that either
 * computed the right number (a wrong flat-view index shared by both backends
 * would still parity-match). */
void
test_codegen_elementwise(void)
{
    /* `elementwise` is a pure-velo stdlib module (no @extern), and `math`
     * is `@native` registry rows, so every case here goes through
     * assert_codegen_loaded_pure (the real loader, no libffi gate). Plain
     * assert_codegen (no loader) cannot be used for ANY of these: it parses
     * the case's OWN source in isolation with no module merging, so `from
     * elementwise import elementwise` never resolves and `@elementwise` reads
     * as an unknown attribute. If an FFI-gated case is ever added here, it
     * goes LAST: assert_codegen_loaded's no-libffi TEST_IGNORE ends the whole
     * test (a longjmp), skipping every assertion after it. */
    assert_codegen_loaded_pure("elementwise_sgd_step_parity");
    assert_case_vm_int("elementwise_sgd_step_parity", 1);
    assert_codegen_loaded_pure("elementwise_exact_vs_builtin");
    assert_case_vm_int("elementwise_exact_vs_builtin", 1);
    assert_codegen_loaded_pure("elementwise_structural_fusion");
    assert_case_vm_int("elementwise_structural_fusion", 1);
    assert_codegen_loaded_pure("elementwise_hygiene_placeholder_eq_input_name");
    assert_case_vm_int("elementwise_hygiene_placeholder_eq_input_name", 1);
    assert_codegen_loaded_pure("elementwise_hygiene_two_invocations");
    assert_case_vm_int("elementwise_hygiene_two_invocations", 1);
    /* DEC-TM-15 (gitea #120, classifier C10): `n` need not be a literal.
     * These three are pure (no `math` import). */
    assert_codegen_loaded_pure("elementwise_dynamic_count_rank1_array");
    assert_case_vm_int("elementwise_dynamic_count_rank1_array", 1);
    assert_codegen_loaded_pure("elementwise_dynamic_count_rank2_tensor");
    assert_case_vm_int("elementwise_dynamic_count_rank2_tensor", 1);
    assert_codegen_loaded_pure("elementwise_dynamic_count_row_view");
    assert_case_vm_int("elementwise_dynamic_count_row_view", 1);
    /* Independent-review Should-fix (DEC-TM-15 addendum): `n` is bound ONCE
     * to a hidden local, so a side-effecting `n` runs exactly once, not
     * once per reshape/range site. */
    assert_codegen_loaded_pure("elementwise_count_evaluated_once");
    assert_case_vm_int("elementwise_count_evaluated_once", 1);
    assert_codegen_loaded_pure("elementwise_sigmoid_parity");
    assert_case_vm_int("elementwise_sigmoid_parity", 1);
    assert_codegen_loaded_pure("elementwise_guard_stores_final_only");
    assert_case_vm_int("elementwise_guard_stores_final_only", 1);
    assert_codegen_loaded_pure(
        "elementwise_dynamic_count_transcendental_broadcast");
    assert_case_vm_int("elementwise_dynamic_count_transcendental_broadcast", 1);
}

/* TM-S1 DEC-TM-10(3), the T5 STRUCTURAL pin ("a value assertion cannot see
 * fusion", N3): `elementwise_structural_fusion`'s body (`x * 2.0 + 1.0`) is
 * value-identical whether it was lowered as one hand-rolled loop or as an
 * unfused chain of `velo_cgtensor_binop` calls, so ONLY an emitted-C
 * assertion can tell the two apart. `@elementwise` must NEVER call into the
 * automatic-fusion kernel funnel (`velo_cgtensor_binop`/`_relu`/`_sum`/
 * `_matmul` -- the same funnel `test_codegen_used_tensor_kernel_flag` above
 * probes from the other side), regardless of whether the body could have
 * used a builtin op instead: it always emits a hand-rolled loop over
 * `velo_cgarray_get_f64`/`_set_f64`. The needle is deliberately the whole
 * `velo_cgtensor_` PREFIX (not one specific kernel name), so this fails if
 * ANY future kernel ever gets called from inside an `@elementwise`
 * expansion. */
void
test_codegen_elementwise_structural_fusion(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "elementwise_structural_fusion", &loaded,
                       &diag),
        diag.msg);

    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t cdiag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, mem, &cdiag));
    velo_close_memstream(mem, &buf, &len);

    TEST_ASSERT_NULL_MESSAGE(
        strstr(buf, "velo_cgtensor_"),
        "an @elementwise expansion called into the automatic-fusion "
        "kernel funnel -- it must always be a hand-rolled loop over "
        "velo_cgarray_get_f64/_set_f64, never velo_cgtensor_binop/_relu/"
        "_sum/_matmul, regardless of whether the body could have used a "
        "builtin op instead");

    /* Exactly ONE loop was emitted for the one @elementwise invocation in
     * this case -- the fusion property itself, not merely the ABSENCE of
     * the kernel funnel (a gate that only checked absence would also pass
     * a decline that emitted no loop at all). */
    size_t loops = 0;
    const char *p = buf;
    while ((p = strstr(p, "for (int64_t ew_k")) != NULL) {
        loops++;
        p += 1;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        1, (int)loops,
        "expected exactly one fused element loop for the one @elementwise "
        "invocation in this case");
    free(buf);
    velo_lang_loaded_free(&loaded);
}

/* TM-S1 DEC-TM-3's hygiene pin, absolute half: two `@elementwise`
 * invocations in one scope get DISTINCT hygienic binders -- the emitted C
 * must contain two DIFFERENT `ew_fo___X___<n>` suffixes (DEC-MACRO-5's
 * program-wide expansion counter), never the same one twice (which would
 * mean the second invocation's flat view silently aliased or redeclared the
 * first's). The case's own VALUES (test_codegen_elementwise above) pin that
 * each invocation computes correctly; this pins that the MECHANISM
 * producing that correctness is actually hygienic renaming, not some
 * value-preserving accident. */
void
test_codegen_elementwise_hygiene_two_invocations(void)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "elementwise_hygiene_two_invocations",
                       &loaded, &diag),
        diag.msg);

    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    velo_lang_eval_diag_t cdiag;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_codegen_c(loaded.merged, mem, &cdiag));
    velo_close_memstream(mem, &buf, &len);

    /* `ew_fo___X___<n>` occurs several times per invocation (its
     * declaration AND every later reference share one suffix), so finding
     * the DISTINCT set of suffix numbers -- not merely two adjacent
     * occurrences -- is what actually proves two invocations, not one
     * invocation's binder referenced twice. */
    int distinct[8];
    size_t ndistinct = 0;
    const char *p = buf;
    while ((p = strstr(p, "ew_fo___X___")) != NULL) {
        int n = -1;
        TEST_ASSERT_EQUAL_INT(1, sscanf(p, "ew_fo___X___%d", &n));
        bool seen = false;
        for (size_t i = 0; i < ndistinct; i++) {
            if (distinct[i] == n) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            TEST_ASSERT_TRUE(ndistinct < sizeof distinct / sizeof distinct[0]);
            distinct[ndistinct++] = n;
        }
        p += 1;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        2, (int)ndistinct,
        "expected exactly two DISTINCT hygienic suffixes -- one per "
        "@elementwise invocation -- never the same suffix reused across "
        "both");
    free(buf);
    velo_lang_loaded_free(&loaded);
}

/* THE TWO BACKENDS AGREE ON THE ERROR CODE, not merely on faulting (gitea #50
 * D1).
 *
 * Natively a fault carries a code and a position and no message, so the CODE
 * is half the report — and every other harness here flattens it: the parity
 * driver prints `E`, POSITION_DRIVER prints only the site, and the system
 * suite compares stdout, on which a faulting program prints nothing at all. A
 * native backend that latched VELO_ERROR_LANG_RUNTIME while the VM reported
 * VELO_ERROR_TRAP_NUMERIC would pass every one of them, which is exactly the
 * silent-divergence class this project pays most for.
 *
 * VELO_ERROR_TRAP_NUMERIC is spelled here as the enumerator, so a renumbering
 * of the enum moves both sides of the assertion together. */
void
test_codegen_trap_numeric_code_agrees(void)
{
    /* TWO CASES, TWO EMITTER PATHS TO THE SAME CODE. The first is the plain
     * element store; the second is a FUSED elementwise chain whose armed arm
     * runs the unfused kernels (gitea #50 N3) — a different emitter, the same
     * report, and the assertion that keeps them from drifting. */
    static const char *const kNames[] = {"trap_numeric_nan_store_faults",
                                         "tensor_fusion_trap_intermediate"};
    for (size_t i = 0; i < sizeof kNames / sizeof kNames[0]; i++) {
        const char *kName = kNames[i];
        velo_lang_loaded_t loaded = {0};
        velo_lang_eval_diag_t diag = {0};
        char out[64];
        char expected[64];
        velo_lang_cell_t v = velo_lang_cell_none();
        velo_lang_set_trap_numeric_enabled(false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_case_load("codegen", kName, &loaded, &diag),
            diag.msg);

        velo_scheduler_reset_ids();
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_ERROR_TRAP_NUMERIC,
            velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag), diag.msg);

        codegen_compile_run_driver(loaded.merged, STATUS_DRIVER, out,
                                   sizeof out);
        snprintf(expected, sizeof expected, "S %d\n",
                 (int)VELO_ERROR_TRAP_NUMERIC);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(expected, out, kName);

        velo_lang_loaded_free(&loaded);
    }
    velo_lang_set_trap_numeric_enabled(false);
}

/* gitea #549 (= #544 F1): a fault raised in a statement HEAD is blamed at the
 * head's own statement on BOTH backends, whatever the nested statements do
 * (assign, return) and whichever walker lowers the statement. Cases:
 * tests/lang_cases/codegen/21_fault_positions.velo. */
void
test_codegen_fault_position_statement_heads(void)
{
    assert_fault_position("fault_position_match_head_assign", "match 10 // n:");
    assert_fault_position("fault_position_match_head_return", "match 10 // n:");
    assert_fault_position("fault_position_match_head_caller", "match 10 // n:");
    assert_fault_position("fault_position_if_head_return",
                          "if xs[n + 9] == 0:");
    assert_fault_position("fault_position_elif_head_return",
                          "elif xs[n + 9] == 0:");
    assert_fault_position("fault_position_while_head_return",
                          "while xs[n + 9] == 0:");
    assert_fault_position("fault_position_for_head_return",
                          "for i in range(10 // n):");
    assert_fault_position("fault_position_async_if_head_assign",
                          "if xs[n + 9] == 0:");
    assert_fault_position("fault_position_async_elif_head",
                          "elif xs[n + 9] == 0:");
    assert_fault_position("fault_position_async_while_head",
                          "while xs[n + 9] == 0:");
    assert_fault_position("fault_position_async_match_head", "match 10 // n:");
    /* Wrapping arithmetic in a head is NOT a fault: no stamp needed. */
    assert_codegen_out("fault_position_arith_head_wraps", "1\nadd\nneg\nsub\n");
    /* A fault in a lambda body names the CALL statement (#550 = #544 F2). */
    assert_fault_position("fault_position_lambda_direct", "v: int = fn(1)");
    assert_fault_position("fault_position_lambda_higher_order",
                          "r: int = f(x)");
    assert_fault_position("fault_position_lambda_calls_helper",
                          "return x // n");
    /* Two lambda levels: lowers natively since #558 (#567 S1). */
    assert_fault_position("fault_position_lambda_nested", "r: int = f(x)");
    /* The fused recv loop blames the recv statement (#551 = #544 F3). */
    assert_fault_position("fault_position_recv_loop_bound",
                          "v: int = recv(ch)");
    /* gitea #663: main returned its error half, then a defer FAULTED --
     * the fault is the report (and its position the defer statement's),
     * never the error line; sync and async main. */
    assert_fault_position_msg("fault_position_main_error_then_defer_fault",
                              "print(xs[0])", "index out of range");
    assert_fault_position_msg(
        "fault_position_async_main_error_then_defer_fault", "print(xs[1])",
        "index out of range");
    /* ...and an error line whose render ran out of memory still reports
     * the error half, in the VM's `#Name` fallback form. */
    assert_main_error_render_oom("main_error_render_oom", "velo: error: #E1\n");
    assert_fault_position("fault_position_recv_loop_bare", "r += recv(ch)");
    assert_fault_position("fault_position_recv_loop_nested", "r = recv(ch)");
    /* A method call on a None struct receiver blames the call (#552 = F4). */
    assert_fault_position("fault_position_method_on_none_value",
                          "r: int = p.go()");
    assert_fault_position("fault_position_method_on_none_field", "q = p.go()");
    /* The needle starts at the `.`: the VM blames a bare call statement at
     * its call node, which native matches. */
    assert_fault_position("fault_position_method_on_none_void", ".bump()");
    assert_fault_position("fault_position_method_on_none_async",
                          "r: int = p.nap()");
    /* A generator METHOD on a None receiver (gitea #559, #568 S5): the lazy
     * pull faults at its `for` like the eager call at its binding -- one
     * wording (VELO_LANG_FAULT_METHOD_ON_NONE_FMT) on both backends; a
     * delegated one faults at the `yield from`, after the outer's first
     * element. */
    assert_fault_position_msg("fault_position_gen_method_on_none_lazy",
                              "for v in b.ticks(3)",
                              "cannot call method 'ticks' on a None value");
    assert_fault_position_msg("fault_position_gen_method_on_none_eager",
                              "xs: List[int] = b.ticks(3)",
                              "cannot call method 'ticks' on a None value");
    assert_fault_position_after("fault_position_gen_method_on_none_delegated",
                                "yield from b.ticks(3)", "c 100\n");
    /* A runtime zero range() step carries the VM's wording (#554 = F6); the
     * dynamic Array length mint likewise (#367's residue). A
     * comprehension over a runtime-step range declines natively (no divergence
     * to pin). */
    assert_fault_position("fault_position_range_step_zero_for",
                          "for i in range(0, 5, n)");
    assert_fault_position("fault_position_tensor_total_too_big",
                          "t = Tensor[F32](n, n)");
    assert_fault_position("fault_position_array_len_negative",
                          "a: Array[F32] = Array[F32](n)");
    /* A sleep duration outside 0..2^32-1 faults at the sleep on both
     * backends (#553 = #544 F5); an in-range one still sleeps. _2p32 is
     * FIRST: it fails fast on a regression, while _neg/_max show one only as
     * a hang (the harness has no child timeout). */
    assert_fault_position("fault_position_sleep_range_2p32",
                          "time.sleep(n + 4294967296)");
    assert_fault_position("fault_position_sleep_range_neg",
                          "time.sleep(n - 1)");
    assert_fault_position("fault_position_sleep_range_max",
                          "time.sleep(n + 9223372036854775807)");
    assert_codegen("sleep_in_range_still_sleeps");
    /* sock_read's bad-max fault names the builtin CALLED on both backends,
     * the bytes form included (#367's residue; #544 S1). */
    assert_fault_position("fault_position_sock_read_bad_max",
                          "r = sock_read(s, 0)");
    assert_fault_position("fault_position_sock_read_bytes_bad_max",
                          "r = sock_read_bytes(s, 0)");
    /* A fault inside a dunder sub-VM names the dunder's own statement on
     * both backends: `__eq__` behind `==` (#366), `__hash__` behind a
     * struct-set literal (#463). Both fixed by #416. */
    assert_fault_position("fault_position_dunder_eq", "q: int = 10 // self.x");
    assert_fault_position("fault_position_hash_set_literal",
                          "return 10 // (self.x - 2)");
    /* gitea #701: a faulted container read feeding the next helper in the
     * same expression (a NULL slot) faults at the statement on both backends
     * instead of dereferencing NULL; one row per helper family (some rows --
     * dict_get, iter, the struct fields -- are coverage the getters' own
     * NULL guards already satisfied). */
    assert_fault_position("fault_position_faulted_read_len",
                          "print(len(d[\"zz\"]))");
    assert_fault_position("fault_position_faulted_read_in",
                          "print(1 in d[\"zz\"])");
    assert_fault_position("fault_position_faulted_read_iter",
                          "for x in d[\"zz\"]:");
    assert_fault_position("fault_position_faulted_read_append", ".append(1)");
    assert_fault_position("fault_position_faulted_read_pop",
                          "r = d[\"zz\"].pop()");
    assert_fault_position("fault_position_faulted_read_slice",
                          "print(len(d[\"zz\"][1:]))");
    assert_fault_position("fault_position_faulted_read_str_upper",
                          "print(ds[\"zz\"].upper())");
    assert_fault_position("fault_position_faulted_read_str_len",
                          "print(len(ds[\"zz\"]))");
    assert_fault_position("fault_position_faulted_read_set_len",
                          "print(len(ss[\"zz\"]))");
    assert_fault_position("fault_position_faulted_read_set_add", ".add(1)");
    assert_fault_position("fault_position_faulted_read_dict_len",
                          "print(len(dd[\"zz\"]))");
    assert_fault_position("fault_position_faulted_read_dict_get",
                          "print(dd[\"zz\"][\"k\"])");
    assert_fault_position("fault_position_faulted_read_struct_field",
                          "print(len(ps[\"zz\"].xs))");
    assert_fault_position("fault_position_faulted_read_struct_str_field",
                          "print(len(ps[\"zz\"].name))");
    assert_fault_position("fault_position_faulted_read_join",
                          "print(\" \".join(dl[\"zz\"]))");
    assert_fault_position("fault_position_faulted_read_list_of_list",
                          "print(len(xs[5]))");
    /* gitea #702: a spawn ARGUMENT is evaluated in the parent, before the
     * child starts, so its fault is blamed at the SPAWN statement on both
     * backends -- not at the later `await` (or the Domain's join), which is
     * where native's first park-bail used to stamp it. A bound spawn, a bare
     * spawn, a spawn in a loop and a spawn in a parking (async) owner. */
    assert_fault_position("fault_position_spawn_arg_len",
                          "g = spawn f(len(d[\"zz\"])) inside dom");
    assert_fault_position("fault_position_spawn_arg_bare",
                          "spawn f(len(d[\"zz\"])) inside dom");
    assert_fault_position(
        "fault_position_spawn_arg_loop",
        "g = spawn f(len(d[\"a\"]) - 2 + d[\"zz\"][i]) inside dom");
    assert_fault_position("fault_position_spawn_arg_async_task",
                          "g = spawn f(d[\"zz\"][k]) inside dom");
}

/* gitea #712 (#546 G3, DEC-546-4 (a)): a faulting PARK OPERAND names its
 * own statement, read from the fault plan on both backends: a Domain
 * deadline the `with` (native used to blame the first body statement), a
 * select timeout the `timeout` arm (the VM used to blame the `select`,
 * native the arm's body). A literal operand, a nested deadline, and a CALL
 * operand faulting in its argument for each. */
void
test_codegen_fault_position_park_operand(void)
{
    assert_fault_position_after("fault_position_domain_deadline",
                                "with Domain(100 // z) as d:", "before\n");
    assert_fault_position("fault_position_domain_deadline_nested",
                          "with Domain(100 // z) as e:");
    assert_fault_position("fault_position_domain_deadline_call",
                          "with Domain(len(d[\"zz\"]) - 9) as dom:");
    assert_fault_position("fault_position_select_timeout", "timeout 100 // z:");
    assert_fault_position("fault_position_select_timeout_call",
                          "timeout 1000 + len(d[\"zz\"]):");
}

/* Gitea #544 S5 (DEC-544-5): an EXPLICIT await (or a select arm) of a
 * faulted child prints the CHILD's own fault line first -- its position, its
 * message -- then reports its own `awaited task failed` at the await, on both
 * backends. Absolute expectations: the child lines through
 * assert_child_fault_lines, the await's own line through
 * assert_fault_position. A chain prints one line per observed fault,
 * innermost first; a cancelled child's broken future carries no fault and
 * prints none; a message longer than the carry is cut by the one rule
 * (faultmsg.h's velo_lang_fault_text_cut) on both. */
void
test_codegen_child_fault_line_before_await(void)
{
    assert_child_fault_lines("child_fault_line_await", "4:5: division by zero");
    assert_fault_position("child_fault_line_await", "v: int = await h");
    assert_child_fault_lines("child_fault_line_chain",
                             "5:5: index out of range\n"
                             "11:9: awaited task failed");
    assert_fault_position("child_fault_line_chain", "v: int = await h");
    assert_child_fault_lines("child_fault_line_select", "5:5: key not found");
    assert_fault_position("child_fault_line_select", "select:");
    assert_child_fault_lines("child_fault_line_cancelled_none", "");
    assert_fault_position("child_fault_line_cancelled_none",
                          "v: int = await h");
    /* 100 bytes kept (the 104-byte carry less the 3-byte mark and its NUL),
     * then the mark: "cannot call method 'go_" is 23 of them. */
    char long_want[160];
    int lw = snprintf(long_want, sizeof long_want,
                      "13:5: cannot call method 'go_%.77s\xe2\x80\xa6",
                      "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
                      "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx");
    TEST_ASSERT_TRUE(lw > 0 && (size_t)lw < sizeof long_want);
    assert_child_fault_lines("child_fault_line_long_message", long_want);
}

/* Gitea #575: native latched these socket faults with NO text (`runtime
 * error` and nothing after it) where the VM named the rule. Both now read
 * the faultmsg.h row; each pin is an ABSOLUTE message plus the position. */
void
test_codegen_textless_latch_texts(void)
{
    /* Gitea #652: print(file=) on a read-mode File -- the VM's own wording
     * on both backends, at the print, sync and on the parking path. */
    assert_fault_position_msg("fault_text_print_file_not_writable",
                              "print(\"x\", file=f)",
                              "print(file=): the File is not open for writing");
    assert_fault_position_msg("fault_text_print_file_not_writable_parks",
                              "print(\"y\", file=f)",
                              "print(file=): the File is not open for writing");
    assert_fault_position_msg("fault_text_print_file_not_writable_before_str",
                              "print(Bad(0), file=f)",
                              "print(file=): the File is not open for writing");
    /* Gitea #930: write() on a read-mode File, the same rule on both
     * backends, sync and on the parking path. */
    assert_fault_position_msg("fault_text_write_file_not_writable",
                              "write(f, \"x\")",
                              "write(): the File is not open for writing");
    assert_fault_position_msg("fault_text_write_file_not_writable_parks",
                              "write(f, \"y\")",
                              "write(): the File is not open for writing");
    assert_fault_position_msg("fault_text_sock_port_closed",
                              "p: int = sock_port(s)",
                              "sock_port() requires an open Socket");
    assert_fault_position_msg("fault_text_sock_shutdown_closed",
                              "r: int = sock_shutdown_write(s)",
                              "sock_shutdown_write() requires an open Socket");
    assert_fault_position_msg("fault_text_sock_write_closed",
                              "n: int = sock_write(s, \"hi\") !",
                              "sock_write() requires an open Socket");
    assert_fault_position_msg("fault_text_sock_write_bytes_closed",
                              "n: int = sock_write_bytes(s, b\"hi\") !",
                              "sock_write_bytes() requires an open Socket");
    assert_fault_position_msg("fault_text_listen_path_too_long",
                              "s: Socket = listen(", "listen() path too long");
    assert_fault_position_msg("fault_text_connect_path_too_long",
                              "s: Socket = connect(",
                              "connect() path too long");
    assert_fault_position_msg("fault_text_connect_host_too_long",
                              "s: Socket = connect(",
                              "connect() host too long");
    assert_fault_position_msg("fault_text_sock_send_too_long",
                              "sock_send(s, m)",
                              "sock_send() message exceeds 8192 bytes");
    /* A runtime="complex" @extern with no dedicated scheduler booted: native
     * used to fprintf its own differently-worded line beside a textless
     * fault; both now latch the one row, remedy included. */
#if defined(VELO_LANG_HAVE_FFI) /* the VM side calls C */
    assert_fault_position_msg(
        "fault_text_extern_no_scheduler", "v: float = slow_sin(0.0)",
        "@extern: no dedicated scheduler is free for runtime=\"complex\" "
        "'sin' (--extern-schedulers / VELO_EXTERN_SCHEDULERS)");
    /* The same fault inside an ASYNC callee called sync: natively the callee
     * is its own task and its message rides its failed future to the caller,
     * carried at a child's bound; the VM cuts a plain call of a callee native
     * runs as a task at that bound too, so both print the one cut line. */
    assert_fault_position_msg(
        "fault_text_extern_no_scheduler_sync_callee",
        "v: float = slow_sin(0.0)",
        "@extern: no dedicated scheduler is free for runtime=\"complex\" "
        "'sin' (--extern-schedulers / VELO_EXTE\xE2\x80\xA6");
#endif
}

/* Gitea #577: a SEND blocked on a full channel when the Domain's deadline
 * expires -- a plain send, and the post half of an ask() -- names the send,
 * on both backends (it said "waiting to receive"). */
void
test_codegen_deadline_send_wording(void)
{
    assert_fault_position_msg(
        "fault_text_deadline_send", "send(ch, 2)",
        "the Domain's deadline expired while waiting to send");
    assert_fault_position_msg(
        "fault_text_deadline_ask_post", "r: int = ask(inbox, 2)",
        "the Domain's deadline expired while waiting to send");
}

/* A fault inside an IMPORTED module names THAT module's file, on both backends
 * (gitea #49 T2b).
 *
 * The case the whole path argument exists for. A merged program has one AST and
 * several sources, so a line and column alone are not a location — the lesson
 * b2289def learned for compile-time diagnostics, which a runtime fault inherits
 * whole. The two modules are DELIBERATELY DIFFERENT LENGTHS so a wrong file
 * cannot coincide with a plausible line: the fault is on line 5 of the module,
 * which is inside the main file too, and only the path tells them apart.
 *
 * The two backends reach the path completely differently — the VM borrows the
 * loader's string through its chunk's position table, the C backend bakes a
 * copy into the emitted unit's fault-site table — so agreeing is a property to
 * be tested, not one that follows from the code. */
void
test_codegen_fault_position_names_the_imported_file(void)
{
    static const char *const kMod = "\"\"\"A module whose task faults.\"\"\"\n"
                                    "\n"
                                    "task cgfp_boom(xs: List[int], i: int) "
                                    "-> int:\n"
                                    "    \"\"\"Read past the end.\"\"\"\n"
                                    "    cgfp_read: int = xs[i]\n"
                                    "    return cgfp_read\n";
    static const char *const kMain =
        "\"\"\"Calls into the faulting module.\"\"\"\n"
        "\n"
        "import cgfp_mod\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"The fault is in the import, not here.\"\"\"\n"
        "    xs: List[int] = [1, 2, 3]\n"
        "    v: int = cgfp_mod.cgfp_boom(xs, 9)\n"
        "    return v\n";
    /* Computed from the module source, for the reason assert_fault_position
     * gives: line 5, column 5 — the `cgfp_read` binding. */
    uint32_t want_line = 1;
    uint32_t want_col = 1;
    const char *at = strstr(kMod, "cgfp_read: int");
    TEST_ASSERT_NOT_NULL(at);
    for (const char *q = kMod; q < at; q++) {
        if (*q == '\n') {
            want_line++;
            want_col = 1;
        } else {
            want_col++;
        }
    }

    FILE *mf = fopen("cgfp_mod.velo", "w");
    TEST_ASSERT_NOT_NULL(mf);
    fwrite(kMod, 1, strlen(kMod), mf);
    fclose(mf);
    FILE *pf = fopen("cgfp_main.velo", "w");
    TEST_ASSERT_NOT_NULL(pf);
    fwrite(kMain, 1, strlen(kMain), pf);
    fclose(pf);
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t lrc =
        velo_lang_load_file("cgfp_main.velo", &loaded, &diag);
    remove("cgfp_mod.velo");
    remove("cgfp_main.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, lrc, diag.msg);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck(loaded.merged, NULL));

    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_error_code_t rc =
        velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, "the case must fault");
    TEST_ASSERT_EQUAL_UINT32(want_line, diag.line);
    TEST_ASSERT_EQUAL_UINT32(want_col, diag.col);
    TEST_ASSERT_NOT_NULL_MESSAGE(diag.path, "the VM named no file");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "cgfp_mod.velo", diag.path,
        "the VM blamed the entry file for an imported module's fault");

    char out[640];
    codegen_compile_run_driver(loaded.merged, POSITION_DRIVER, out, sizeof out);
    char expected[300];
    snprintf(expected, sizeof expected, "P %u %u cgfp_mod.velo\nM %s\n",
             want_line, want_col, diag.msg);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        expected, out,
        "the C backend blamed the wrong file (or the wrong line) for an "
        "imported module's fault");
    velo_lang_loaded_free(&loaded);
}

/* gitea #273 Blocker 1: a MACRO's expansion crosses files differently than an
 * ordinary cross-module CALL does. test_codegen_fault_position_names_the_
 * imported_file (just above) pins that an ordinary call into another
 * module's task blames THAT module's own file/line — correct, because the
 * fault genuinely happens in code living there. A macro's `@quote` template
 * is instead SPLICED into the caller's own tree, so every node it produces
 * is stamped to the INVOCATION's position (velo_ast_stamp_position, restored
 * by the #273 review fix) — a runtime fault inside the expansion must name
 * the CALL SITE, in the caller's own file, not a line in the macro library
 * the caller may never have opened (and which the caller's own file may not
 * even be as long as: cgmf_mod.velo's fault line, 6, does not exist as a
 * meaningful statement in cgmf_main.velo, so a wrong answer here could not
 * be mistaken for a right one by coincidence).
 *
 * Both backends, the same way test_codegen_fault_position_names_the_
 * imported_file checks them: the VM borrows the loader's path string through
 * its chunk's position table (diag.path/line/col), the C backend bakes a
 * copy into the emitted unit's own fault-site table (the POSITION_DRIVER). */
void
test_codegen_macro_fault_position_names_the_call_site(void)
{
    static const char *const kMod =
        "\"\"\"A module whose @macro's expansion faults.\"\"\"\n"
        "\n"
        "@macro\n"
        "task cgmf_boom(xs: List[int]) -> int:\n"
        "    \"\"\"Read past the end, from inside the template.\"\"\"\n"
        "    return @quote:\n"
        "        cgmf_read: int = xs[99]\n"
        "        return cgmf_read\n";
    static const char *const kMain =
        "\"\"\"Calls into the faulting macro.\"\"\"\n"
        "\n"
        "from cgmf_mod import cgmf_boom\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"The fault is in the expansion, but must be blamed "
        "HERE.\"\"\"\n"
        "    xs: List[int] = [1, 2, 3]\n"
        "    @cgmf_boom(xs)\n"
        "    return 0\n";
    /* The `@cgmf_boom(xs)` STATEMENT's own position — every node the
     * expansion produces is stamped to exactly this (a blanket stamp, not
     * per-node: see macro_expand's own comment), so there is only one
     * position to compute here, unlike assert_fault_position's per-needle
     * one. */
    uint32_t want_line = 1;
    uint32_t want_col = 1;
    const char *at = strstr(kMain, "@cgmf_boom(xs)");
    TEST_ASSERT_NOT_NULL(at);
    for (const char *q = kMain; q < at; q++) {
        if (*q == '\n') {
            want_line++;
            want_col = 1;
        } else {
            want_col++;
        }
    }

    FILE *mf = fopen("cgmf_mod.velo", "w");
    TEST_ASSERT_NOT_NULL(mf);
    fwrite(kMod, 1, strlen(kMod), mf);
    fclose(mf);
    FILE *pf = fopen("cgmf_main.velo", "w");
    TEST_ASSERT_NOT_NULL(pf);
    fwrite(kMain, 1, strlen(kMain), pf);
    fclose(pf);
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t lrc =
        velo_lang_load_file("cgmf_main.velo", &loaded, &diag);
    remove("cgmf_mod.velo");
    remove("cgmf_main.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, lrc, diag.msg);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_typecheck(loaded.merged, NULL));

    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    velo_error_code_t rc =
        velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag);
    TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, "the case must fault");
    TEST_ASSERT_EQUAL_UINT32(want_line, diag.line);
    TEST_ASSERT_EQUAL_UINT32(want_col, diag.col);
    TEST_ASSERT_NOT_NULL_MESSAGE(diag.path, "the VM named no file");
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        "cgmf_main.velo", diag.path,
        "the VM blamed the macro's OWN file, not the call site");

    char out[640];
    codegen_compile_run_driver(loaded.merged, POSITION_DRIVER, out, sizeof out);
    char expected[300];
    snprintf(expected, sizeof expected, "P %u %u cgmf_main.velo\nM %s\n",
             want_line, want_col, diag.msg);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(
        expected, out,
        "the C backend blamed the macro's OWN file (or the wrong line), not "
        "the call site");
    velo_lang_loaded_free(&loaded);
}

/* gitea #279: `spawn m.f(...) inside d` on a MODULE-DOTTED task target now
 * lowers on both backends (the VM through module_fn_lookup, native through
 * spawn_target_decl delegating to callee_task_decl — the same resolver a
 * plain dotted CALL already used), instead of the checker rejecting every
 * dotted spawn target outright (gitea #285).
 *
 * The IMPORTING module here also declares its OWN top-level task named
 * `child` — the exact collision the issue calls out ("a local task named
 * `child` in the importing module must not be confused with `lib.child`").
 * Both module_fn_lookup (VM) and find_module_task/callee_task_decl (native)
 * filter by the resolved module id, never by bare name, so
 * `spawn cg279a_mod.child(21) inside d` must reach the IMPORTED child
 * (21*2 = 42) and never the local one (21+1000 = 1021) on EITHER backend —
 * an absolute check, not just a differential, because a bug that made both
 * backends agreeingly resolve the WRONG same-named task would still pass a
 * differential-only comparison. */
void
test_codegen_spawn_dotted_module_disambiguates_same_named_task(void)
{
    static const char *const kMod =
        "\"\"\"cg279a: a module with a spawnable task (gitea #279).\"\"\"\n"
        "\n"
        "task child(n: int) -> int:\n"
        "    \"\"\"Doubles its argument -- the LIB's own child.\"\"\"\n"
        "    return n * 2\n";
    static const char *const kMain =
        "\"\"\"cg279a: spawns a module-dotted task while a LOCAL task shares "
        "its name.\"\"\"\n"
        "\n"
        "import cg279a_mod\n"
        "\n"
        "task child(n: int) -> int:\n"
        "    \"\"\"A LOCAL task sharing the lib's name -- module-dotted spawn "
        "resolution must filter by MODULE, not by bare name.\"\"\"\n"
        "    return n + 1000\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"spawn cg279a_mod.child, not the local same-named "
        "task.\"\"\"\n"
        "    with Domain() as d:\n"
        "        f = spawn cg279a_mod.child(21) inside d\n"
        "        v: int = await f\n"
        "    return v\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg279a", kMod, kMain, &loaded);
    g_cg_expect_set = true;
    g_cg_expect = 42; /* cg279a_mod.child(21), NOT the local child's 1021 */
    assert_codegen_prog(loaded.merged,
                        "spawn_dotted_module_disambiguates_same_named_task");
    velo_lang_loaded_free(&loaded);
}

/* gitea #785 (tests/lang_cases/codegen/31_none_errunion.velo): a `None ! E`
 * result lowers natively -- the by-value error-union record with a unit ok
 * member. Before, every one of these declined ("the return type is not a
 * native ctype"). One row per shape, each on ABSOLUTE stdout: a bare `!`
 * through a `None ! E` and an `int ! E` caller, a method, defer/errdefer, a
 * spawned task's await, every block context (if/elif/else, while, for,
 * match arm, a Domain body, a `with` file), a fallible generator, a
 * sync-call-to-async caller, a fallible main (both exits: the ok one is a
 * None main's 'N' render), and a bare `return` in each
 * function shape (sync, async run_fn, a Domain escape, a defer hoist). The
 * three shapes still declining by name -- a BOUND ok value, a capture arm
 * binding it, `return` of a None-typed call -- pin the VM's value. */
void
test_codegen_eu_none(void)
{
    assert_codegen_out("eu_none_bare_bang",
                       "f ok 20\nf ok 10\ng after\ng fine\nf ok 20\nh 40\n"
                       "f ok 5\ng err -5\nf ok 5\nh 10\ng err -1\nh err -1\n");
    assert_codegen_out("eu_none_method", "ok 2\nfull 3 at 3\n");
    assert_codegen_out("eu_none_errdefer",
                       "step 0\ndefer 0\nstep 1\ndefer 1\nran 2\nstep 0\n"
                       "defer 0\nstep 1\ndefer 1\nstep 2\ndefer 2\n"
                       "errdefer 3\ndefer 3\nrun errdefer\nerr 3\n");
    assert_codegen_out("eu_none_spawn_await",
                       "work 4\na ok\nb err 7\nwork 8\nc ok\n");
    assert_codegen_out("eu_none_blocks",
                       "in_if 5\nif5: ok\nif63: err 13\nif113: err 13\n"
                       "in_loops 3\nloops3: ok\nloops5: err 13\n"
                       "match1: err 13\nin_match 2\nmatch2: ok\n"
                       "in_domain 4\ndom4: ok\ndom13: err 13\n");
    assert_codegen_out("eu_none_gen_async",
                       "gen 3 4\ngen err 3\nslow 2\ncaller 2\ncaller ok\n"
                       "caller err 3\n");
    assert_codegen_out("eu_none_await_bang_with",
                       "fanout joined 2\nfanout done 2\nfanout ok\nwrote 2\n"
                       "file ok\nfanout errdefer 3\nfanout err 3\n"
                       "file err 3\n");
    (void)remove("velo_cg_eu_none_with.tmp");
    assert_codegen_out("eu_none_main", "f 1\n");
    assert_codegen_out("eu_none_main_ok", "f 1\nf 2\nreached\n");
    assert_codegen_out("eu_none_bare_returns",
                       "parks 2\nparks ok\nescapes 2\nescapes ok\n"
                       "deferred defer 2\ndeferred ok\nparks err 3\n"
                       "escapes err 3\ndeferred defer 3\ndeferred err 3\n"
                       "parks 4\nspawned ok\n");
    assert_codegen_out("eu_none_borrowed_handle_field", "peek 4\n");
    /* The None ok half bound by `!` or by a capture, and `return h()` of a
     * None call: the park hoist erases the None local (or runs the call
     * first), so each lowers natively. */
    assert_codegen_value("eu_none_bound_ok_half", 79);
    assert_codegen_value("eu_none_capture_ok_half", 5);
    assert_codegen_value("eu_none_return_none_call", 6);
}

/* DEFER ON FAULT (docs/defer-on-cancel-design.md §10, DEC-99-1/2): a
 * built-in fault runs every armed defer and errdefer of every frame, in the
 * cancel order, before the task fails; a fault inside one of them while a
 * fault unwinds is dropped and the original stays the report. Each row pins
 * both backends' stdout to the absolute text and the fault to its ORIGINAL
 * statement — before this neither backend printed a defer on a fault, so
 * agreement alone would prove nothing. */
void
test_codegen_defer_on_fault(void)
{
    assert_codegen_out("defer_body_nested_cancel_landing",
                       "cancel defer\nmain done\n");
    assert_fault_position_after("defer_body_nested_gen_close", "q = 10 // k",
                                "1\ngen close defer\n");
    assert_fault_position_after("defer_body_with_closes_on_fault",
                                "q = 10 // k", "True\n");
    assert_fault_position_after("defer_on_fault_task_body", "print(xs[5])",
                                "defer last armed\nerrdefer\n"
                                "defer first armed\n");
    assert_fault_position_after(
        "defer_on_fault_nested_blocks", "print(xs[9])",
        "done if block\nwhile pass 1\nwhile pass 2\nwhile pass 3\n"
        "for pass 0\nwhile pass 1\ninnermost if\nwhile pass 1\n"
        "for pass 1\ntop\n");
    assert_fault_position_after("defer_on_fault_callee_then_caller",
                                "return xs[9]",
                                "callee errdefer\ncallee defer\n"
                                "caller defer\n");
    assert_fault_position_after("defer_on_fault_struct_method",
                                "return self.items[i]",
                                "method errdefer\nmethod defer\nmain defer\n");
    assert_fault_position_after("defer_on_fault_match_arm", "print(xs[n])",
                                "arm defer\nmain defer\n");
    assert_fault_position_after("defer_on_fault_secondary", "print(xs[3])",
                                "last armed runs first\nbefore the secondary\n"
                                "first armed still runs\n");
    assert_fault_position_after("defer_on_fault_secondary_deep",
                                "return xs[20]", "d4\nd3\nd2\nd1\nd0\n");
    assert_fault_position_after("defer_on_fault_secondary_deep_callee",
                                "return xs[20]", "d4\nd3\nd2\nd1\nd0\n");
    assert_fault_position_after("defer_on_fault_secondary_deep_callee_defer",
                                "return xs[20]",
                                "d4\ncd\nd3\ncd\nd2\ncd\nd1\ncd\nd0\ncd\n");
    assert_fault_position_after("defer_on_fault_return_value",
                                "return xs[4] + 1", "g defer\ng errdefer\n");
    assert_fault_position_after("defer_on_fault_in_exit_defer", "print(xs[8])",
                                "block body\ninner faulting defer\n"
                                "inner first armed still runs\n"
                                "outer defer\n");
    assert_fault_position_after("defer_on_fault_with_file", "print(xs[6])",
                                "inner defer\nmain defer\n");
    (void)remove("defer_on_fault_tmp.txt");
    assert_fault_position_after("defer_on_fault_async_task", "print(xs[3])",
                                "block defer\nerrdefer\nfirst armed\n");
    assert_fault_position_after("defer_on_fault_async_secondary",
                                "print(xs[3])",
                                "last armed\nmiddle\nfirst armed\n");
    /* An owner faulting in its Domain: the block's defers, the scope's
     * cancel-join (the child's own chain runs there), then the outer ones. */
    assert_fault_position_after("defer_on_fault_domain_owner", "print(xs[5])",
                                "block defer\nkid defer\nouter defer\n");
    assert_fault_position_after("defer_on_fault_nested_domains", "print(xs[5])",
                                "inner block defer\ninner kid defer\n"
                                "outer block defer\ntask defer\n");
    assert_codegen_out("defer_on_fault_domain_child",
                       "kid errdefer\nkid defer\nmain defer\n");
    assert_fault_position_after("defer_on_fault_select_arm", "print(xs[v])",
                                "arm defer\nmain defer\n");
    assert_fault_position_after("defer_on_fault_loop_break_floor",
                                "print(xs[(i - 1) * 4])",
                                "pass defer 1\n1\npass first armed 1\n"
                                "pass defer 2\npass first armed 2\n"
                                "outer defer\n");
    assert_fault_position_after("defer_on_fault_function_value", "return xs[i]",
                                "pick defer\nmain defer\n");
    /* A NESTED run's fault runs its own frames' chain before the outer
     * frame's (gitea #1060): a pulled, an eagerly collected and a delegated
     * generator, and a dunder the runtime calls. */
    assert_fault_position_after("defer_on_fault_generator_body", "yield xs[5]",
                                "1\ngen defer\nconsumer defer\n");
    assert_fault_position_after("defer_on_fault_generator_eager", "yield xs[5]",
                                "gen errdefer\ngen defer\nconsumer defer\n");
    assert_fault_position_after("defer_on_fault_generator_nested",
                                "yield xs[5]",
                                "10\nouter pass 1\ninner defer\nouter defer\n"
                                "consumer defer\n");
    assert_codegen_out("defer_on_fault_generator_heads",
                       "0\nw pass 1\n1\nw pass 2\nw defer\n"
                       "0\nif pass 0\n1\nif pass 1\nif pass 2\nif defer\n"
                       "0\nm errdefer\nr defer\nend\n");
    assert_fault_position_after("defer_on_fault_dunder_hash",
                                "return xs[self.k]",
                                "hash defer 0\nhash errdefer\nhash defer 5\n"
                                "main defer\n");
    assert_fault_position_after("defer_on_fault_dunder_eq",
                                "return xs[self.k + other.k] == 0",
                                "eq defer\nmain defer\n");
    assert_fault_position_after("defer_on_fault_dunder_str",
                                "return f\"<{xs[self.k]}>\"",
                                "str defer\n<1>\nstr defer\nmain defer\n");
    assert_fault_position_after("defer_on_fault_dunder_lt",
                                "return xs[self.k] < other.k",
                                "lt defer\nTrue\nlt defer\nmain defer\n");
    /* A SPAWNED generator's fault runs its own chain (gitea #1061). */
    assert_codegen_out("defer_on_fault_spawned_generator",
                       "gen errdefer\ngen defer\nTrue True\n");
    assert_fault_position_after("defer_on_fault_while_head", "while xs[i] > 0:",
                                "pass 1\npass 2\nouter defer\n");
    assert_fault_position_after("defer_on_fault_fail_payload",
                                "fail Bad(xs[9])",
                                "check defer\ncheck errdefer\n");
    assert_fault_position_after("defer_on_fault_sync_call_parking_callee",
                                "return xs[3]", "slow defer\nmain defer\n");
    assert_fault_position_after("defer_on_fault_continue_edge", "print(xs[i])",
                                "pass 0\npass 1\npass 2\nouter\n");
    assert_fault_position_after("defer_on_fault_lambda", "print(f(1))",
                                "main defer\n");
    /* A fault inside an EXIT EDGE's obligation runs what that edge still
     * owes (the exit plan's fault_next), each once: the rest of the edge,
     * a Domain's join before anything outside it, then the floor. */
    assert_fault_position_after("defer_on_fault_domain_fallthrough_defer",
                                "print(xs[4])",
                                "body\nblock defer\nkid defer\nouter\n");
    assert_fault_position_after("defer_on_fault_domain_break_defer",
                                "print(xs[4])",
                                "block defer\nkid defer\nouter\n");
    assert_fault_position_after("defer_on_fault_domain_continue_defer",
                                "print(xs[4])",
                                "block defer\nkid defer\npass 1\nouter\n");
    assert_fault_position_after("defer_on_fault_domain_return_defer",
                                "print(xs[4])",
                                "block defer\nkid defer\nouter\n");
    assert_codegen_out("defer_on_fault_domain_return_join_fails",
                       "block defer\nouter\n");
    assert_codegen_out("defer_on_fault_domain_break_join_fails",
                       "block defer\npass defer\nouter\n");
    assert_fault_position_after("defer_on_fault_sync_return_edge",
                                "print(xs[7])",
                                "f block faulting\nf block first\n"
                                "f errdefer\nf outer\nmain defer\n");
    assert_fault_position_after("defer_on_fault_async_return_edge",
                                "print(xs[7])",
                                "block faulting\nblock first\nouter\n");
}

/* gitea #1510: a procedural macro's own code resolves each name in its own
 * module's scope, whatever the caller imports or declares
 * (113_macro_module_scope.velo). */
void
test_codegen_macro_module_scope(void)
{
    assert_codegen_out("macro_scope_qualified_call", "3\n");
    assert_codegen_out("macro_scope_from_import_keeps_ast_attr", "<B>X</B>\n");
    assert_codegen_out("macro_scope_caller_declares_ast_name", "2 6 7\n");
    assert_codegen_out("macro_scope_caller_imports_html", "2 6 <p>x</p>\n");
    assert_codegen_out("macro_scope_enum_named_like_ast", "11\n");
    assert_codegen_out("macro_scope_qualified_task_by_value", "a%20b\n");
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
    RUN_TEST(test_codegen_pass_statement);
    RUN_TEST(test_codegen_pass_in_domain);
    RUN_TEST(test_codegen_await_in_domain_control_flow);
    RUN_TEST(test_codegen_await_scalar_result);
    RUN_TEST(test_codegen_await_str_result);
    RUN_TEST(test_codegen_builtin_shadowed_by_user_task);
    RUN_TEST(test_codegen_declines_set_priority_without_a_header);
    RUN_TEST(test_codegen_lowers_chan_for_loop);
    RUN_TEST(test_codegen_lowers_fallible_generator);
    RUN_TEST(test_codegen_meta_expansion);
    RUN_TEST(test_codegen_compile_assert_const_arith);
    RUN_TEST(test_codegen_ast_module_sum_types);
    RUN_TEST(test_codegen_macro_arg_with_effect_runs_once);
    RUN_TEST(test_codegen_macro_template_fold_away);
    RUN_TEST(test_codegen_macro_template_hygiene_coexist);
    RUN_TEST(test_codegen_loop_fixpoint_splice_once);
    RUN_TEST(test_codegen_macro_template_hygiene_refine_binding);
    RUN_TEST(
        test_codegen_macro_template_hygiene_renames_only_the_template_local);
    RUN_TEST(test_codegen_macro_procedural_branch_fold_away);
    RUN_TEST(test_codegen_macro_procedural_stmt_block);
    RUN_TEST(test_codegen_macro_with_task_flags);
    RUN_TEST(test_codegen_macro_float_literal_negative);
    RUN_TEST(test_codegen_macro_ident_builtin_pin_survives);
    RUN_TEST(test_codegen_macro_ident_builtin_field_read);
    RUN_TEST(test_codegen_macro_quoted_defer_outside_defer);
    RUN_TEST(test_codegen_macro_reified_with_in_defer_body);
    RUN_TEST(test_codegen_macro_quoted_nested_defer_in_defer_body);
    RUN_TEST(test_codegen_task_flags_final_tree);
    RUN_TEST(test_codegen_macro_procedural_hygiene_coexist);
    RUN_TEST(
        test_codegen_macro_procedural_hygiene_renames_only_the_macro_local);
    RUN_TEST(test_codegen_macro_procedural_bind_once_read_twice);
    RUN_TEST(test_codegen_macro_procedural_fail_caller_error);
    RUN_TEST(test_codegen_macro_procedural_propagate_at_let_root);
    RUN_TEST(test_codegen_macro_procedural_two_invocations_one_scope);
    RUN_TEST(test_codegen_macro_reachable_struct_method_calls_task);
    RUN_TEST(test_codegen_macro_reify_bounded_deep_tree);
    RUN_TEST(test_codegen_macro_expansion_recheck_no_effect_lint);
    RUN_TEST(test_codegen_macro_multiindex_reflects_and_walks);
    RUN_TEST(test_codegen_macro_multiindex_builds_and_splices);
    RUN_TEST(test_codegen_macro_multiindex_round_trip);
    RUN_TEST(test_codegen_macro_item_template_method);
    RUN_TEST(test_codegen_macro_item_procedural_getters);
    RUN_TEST(test_codegen_macro_item_task_inject_double);
    RUN_TEST(test_codegen_macro_bridge_user_shadows_ast_names);
    RUN_TEST(test_codegen_macro_item_task_mutable_param);
    RUN_TEST(test_codegen_macro_item_task_mutable_param_reify);
    RUN_TEST(test_codegen_macro_item_task_keyword_only_reflect);
    RUN_TEST(test_codegen_macro_item_task_has_default_reflect);
    RUN_TEST(test_codegen_macro_item_task_is_vararg_reflect);
    RUN_TEST(test_codegen_macro_item_taskdecl_doc_reflect);
    RUN_TEST(test_codegen_macro_item_taskdecl_doc_reflect_empty);
    RUN_TEST(test_codegen_macro_item_taskdecl_is_async_reflect);
    RUN_TEST(test_codegen_macro_item_task_reachable_from_another_macro);
    RUN_TEST(test_codegen_macro_type_tensor_reflects_dtype_and_extents);
    RUN_TEST(test_codegen_macro_type_tensor_builds_and_round_trips);
    RUN_TEST(test_codegen_macro_type_plain_additive);
    RUN_TEST(test_codegen_macro_type_tensor_distinct_shapes);
    RUN_TEST(test_codegen_macro_item_bracket_arg);
    RUN_TEST(test_codegen_macro_item_bracket_arg_generic);
    RUN_TEST(test_codegen_macro_item_bracket_default);
    RUN_TEST(test_codegen_macro_item_bracket_keyword_vararg);
    RUN_TEST(test_codegen_macro_item_bracket_mixed_kw);
    RUN_TEST(test_codegen_macro_arg_default_keyword_vararg);
    RUN_TEST(test_codegen_macro_item_compose_with_derive);
    RUN_TEST(test_codegen_macro_item_hygiene_private_helper);
    RUN_TEST(test_codegen_macro_fallible_ok);
    RUN_TEST(test_codegen_macro_struct_fields);
    RUN_TEST(test_codegen_macro_struct_fields_generic);
    RUN_TEST(test_codegen_macro_struct_fields_nullable_arg);
    RUN_TEST(test_codegen_macro_dead_generic_never_instantiated);
    RUN_TEST(test_codegen_query_as_expands);
    RUN_TEST(test_codegen_query_as_full_body);
    RUN_TEST(test_codegen_macro_struct_fields_dotted);
    RUN_TEST(test_codegen_macro_struct_fields_dotted_scope);
    RUN_TEST(test_codegen_macro_item_cross_module_own_scope);
    RUN_TEST(test_codegen_cross_module_fallible_task_without_its_error_structs);
    RUN_TEST(test_codegen_cross_module_unrelated_error_union_not_imported);
    RUN_TEST(test_codegen_errunion_alias_variant);
    RUN_TEST(test_codegen_errunion_dotted_variant);
    RUN_TEST(test_codegen_errunion_mixed_alias_variant);
    RUN_TEST(test_codegen_hand_written_sum_alias_variant_still_rejected);
    RUN_TEST(test_codegen_defer_own_loop_break_ok);
    RUN_TEST(test_codegen_defer_own_loop_named_break_ok);
    RUN_TEST(test_codegen_native_tuple_list_oob_index_faults);
    RUN_TEST(test_codegen_native_tuple_dict_missing_key_faults);
    RUN_TEST(test_codegen_native_tuple_list_pop_empty_faults);
    RUN_TEST(test_codegen_native_tuple_list_index_in_async_while_cond);
    RUN_TEST(test_codegen_refine_erases);
    RUN_TEST(test_codegen_refine_pattern);
    RUN_TEST(test_codegen_refine_of);
    RUN_TEST(test_codegen_refine_of_mints_one_constructor);
    RUN_TEST(test_codegen_struct_invariant);
    RUN_TEST(test_codegen_struct_invariant_mutation);
    RUN_TEST(test_codegen_fault_positions_agree);
    RUN_TEST(test_codegen_child_fault_line_before_await);
    RUN_TEST(test_codegen_fault_position_park_operand);
    RUN_TEST(test_codegen_textless_latch_texts);
    RUN_TEST(test_codegen_deadline_send_wording);
    RUN_TEST(test_codegen_fault_position_statement_heads);
    RUN_TEST(test_codegen_gen_fault_positions_agree);
    RUN_TEST(test_codegen_sync_call_async_fault_positions_agree);
    RUN_TEST(test_codegen_domain_deadline_sync_call);
    RUN_TEST(test_codegen_sibling_fault_spares_sync_call);
    RUN_TEST(test_codegen_return_expr_fault_positions_agree);
    RUN_TEST(test_codegen_none_return_of_none_call);
    RUN_TEST(test_codegen_faulted_call_result_consumed);
    RUN_TEST(test_codegen_tensor_kernels);
    RUN_TEST(test_codegen_tensor_broadcast);
    RUN_TEST(test_codegen_grad_autograd);
    RUN_TEST(test_codegen_autograd_macro);
    RUN_TEST(test_codegen_tensor_fusion_is_emitted);
    RUN_TEST(test_codegen_used_tensor_kernel_flag);
    RUN_TEST(test_codegen_elementwise);
    RUN_TEST(test_codegen_elementwise_structural_fusion);
    RUN_TEST(test_codegen_elementwise_hygiene_two_invocations);
    RUN_TEST(test_codegen_trap_numeric);
    RUN_TEST(test_codegen_trap_numeric_code_agrees);
    RUN_TEST(test_codegen_fault_position_names_the_imported_file);
    RUN_TEST(test_codegen_macro_fault_position_names_the_call_site);
    RUN_TEST(test_codegen_spawn_dotted_module_disambiguates_same_named_task);
    RUN_TEST(test_codegen_private_task_linkage);
    RUN_TEST(test_codegen_multiline_task_docstring_reflows);
    RUN_TEST(test_codegen_docstring_comment_delimiters_are_split);
    RUN_TEST(test_codegen_eu_none);
    RUN_TEST(test_codegen_defer_on_fault);
    RUN_TEST(test_codegen_macro_module_scope);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
