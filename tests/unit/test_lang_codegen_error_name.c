/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_error_name.c
 * @brief `error` as a method and task name on both backends (gitea #1452
 *        L0, tests/lang_cases/codegen/99_error_name.velo), and names the
 *        emitted C must escape (112_c_name_escapes.velo), and size
 *        literals and a Domain memory budget (117_size_literals.velo,
 *        118_domain_memory.velo, gitea #22), and a `None ! E` task falling
 *        off its end (119_none_fall_off.velo, gitea #1560), fallible
 *        protocol slots and stored results (120_fallible_slots.velo,
 *        121_stored_results.velo), `testing.Recorder` and `Mock[P]`
 *        (122_testing_recorder.velo, 123_testing_mock.velo; #13 S2), and
 *        a Domain deadline overrun as a value (125_domain_deadline.velo;
 *        #13 S4), a generic fallible task (127_generic_fallible.velo,
 *        gitea #1284), one name bound at two instances of a generic
 *        struct (128_retype_generic_instance.velo, gitea #1628), and a
 *        Dict or Set ok half (129_fallible_containers.velo, gitea #1629),
 *        and a T ok half into a `T | None` local or return, or an int
 *        one into a float slot (177_optional_ok_half.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/lexer.h"     /* velo_lexer_run */
#include "velo/lang/loader.h"    /* velo_lang_loaded_t */
#include "velo/lang/parser.h"    /* velo_parse */
#include "velo/lang/typecheck.h" /* velo_lang_typecheck_types */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h" /* velo_case */
#include "unity.h"

#if VELO_CG_RUNS

/* The module error_task_dotted imports, written beside the case (the loader
 * resolves an import from the importer's directory, the cwd here). */
#define ERRNAME_LIB "velo_errname_lib.velo"

/* A method named error, called dotted from if/elif/else, while, for, a match
 * arm, a defer body, a method body and protocol dispatch, beside an `error
 * struct` that still parses. */
void
test_error_method_sync(void)
{
    assert_codegen_out("error_method_sync",
                       "app:a\napp:b|app:b\napp:p\napp:mid\napp:w0\napp:w1\n"
                       "app:f0\napp:f1\napp:bad -3\n5\napp:deferred\n");
}

/* The parking contexts: after a park, a spawned task's body, a Domain body
 * and a select arm. */
void
test_error_method_parking(void)
{
    assert_codegen_out("error_method_parking",
                       "svc:parked\nsvc:in domain\nsvc:child 1\n"
                       "svc:select svc:child 2\n");
}

/* A module task named error, called as `<module>.error(...)`. */
void
test_error_task_dotted(void)
{
    FILE *f = fopen(ERRNAME_LIB, "wb");
    TEST_ASSERT_NOT_NULL(f);
    static const char lib[] = "\"\"\"A module with a task named error.\"\"\"\n"
                              "task error(msg: str) -> int:\n"
                              "    \"\"\"d\"\"\"\n"
                              "    print(f\"ERROR:{msg}\")\n"
                              "    return 40\n"
                              "task info(msg: str) -> None:\n"
                              "    \"\"\"d\"\"\"\n"
                              "    print(f\"INFO:{msg}\")\n";
    const size_t n = strlen(lib);
    const size_t wrote = fwrite(lib, 1, n, f);
    fclose(f);
    TEST_ASSERT_EQUAL_size_t(n, wrote);
    /* The harness owns tearDown; TEST_PROTECT catches a failed assert's
     * longjmp so the module file is removed either way. */
    if (TEST_PROTECT()) {
        assert_codegen_loaded_out("error_task_dotted",
                                  "ERROR:disk\n40\nINFO:ok\n");
    }
    (void)remove(ERRNAME_LIB);
}

/* Names that are object-like macros of the C library (112_c_name_escapes.velo):
 * the emitter escapes them as it does a C keyword. errno broke every libc;
 * stdin/stdout/stderr broke MSVC's CRT, which spells them as calls. */
void
test_c_library_macro_names(void)
{
    assert_codegen_out("c_library_macro_names", "8 out 2.5 True\nout:8\n");
}

/* The libc functions the emitter calls bare (112_c_name_escapes.velo,
 * gitea #1988): a local named after one is escaped, so a spawn and abs of a
 * float still reach the real calloc / free / fabs. 12 + 1+2+3+4+5 = 27. */
void
test_c_library_function_names(void)
{
    assert_codegen_out("c_library_function_names", "27 5 24 2.5\n");
}

/* Size literals (117_size_literals.velo, gitea #22): ints of bytes, powers
 * of 1024, the same on both backends. */
void
test_size_literals(void)
{
    assert_codegen_out("size_literals",
                       "0 1 307200 4194304 2147483648 1099511627776\n"
                       "12288 1024 65537\n"
                       "27 1 9006099743113216\n"
                       "match\n");
    assert_codegen_out("size_literal_macro_reify", "3073\n");
    assert_codegen_out("size_literal_chan_capacity", "filled\n523776\n");
}

/* A Domain memory budget (118_domain_memory.velo, gitea #22): both backends
 * trip, each at its own point, so every row holds a 10x margin each side and
 * builds only what both count. The fault's code (VELO_ERROR_MEMORY_BUDGET, 5)
 * and wording are the same on both. */
void
test_domain_memory(void)
{
    assert_codegen_out("domain_memory_fit_and_fault",
                       "4000 ok 8000\n"
                       "4000000 fault build 5 the Domain's memory budget "
                       "(4 MB) is spent\n"
                       "8000\n");
    assert_codegen_out("domain_memory_plain_reraise", "small 1000\n");
    assert_codegen_out("domain_memory_owner_nested", "");
    assert_codegen_out("domain_memory_peak_live_reuse",
                       "peak 2000000\nlive 2000000\npass 0 100\n");
    assert_codegen_out("domain_memory_infallible", "in\n");
}

/* A Domain deadline overrun read as a value (125_domain_deadline.velo, gitea
 * #13 S4): the cancelled child's future fails with VELO_ERROR_DEADLINE (6),
 * no blamed line, its task name and spawn line; in a for, if, while, method,
 * select arm and an inner block an outer deadline cuts, before the child's
 * first dispatch and in two arms of one select. A plain `cancel`
 * still breaks the future (the view raises), the child's defer runs first,
 * a plain await prints the child's line, then raises with its code, and a
 * sync call the deadline cuts faults its caller at the call with that code
 * (a callee's own broken-code fault keeps its code and raises). */
void
test_domain_deadline(void)
{
    assert_codegen_out("domain_deadline_value",
                       "a ok 42\n"
                       "b slow | the Domain's deadline expired | 6 0 35\n"
                       "c slow_str 6 36\ne slow_pt 6 37\nafter\n");
    assert_codegen_out("domain_deadline_contexts",
                       "loop 72\nmethod 1006\nselect slow 6\n"
                       "quick 4 slow 6\n");
    assert_codegen_out("domain_deadline_cancel_breaks", "");
    assert_codegen_out("domain_deadline_defer_runs",
                       "cleanup 9\ndeadline slow 6\n");
    assert_codegen_out("domain_deadline_plain_await",
                       "waiter 6 awaited task failed\n");
    assert_codegen_out("domain_deadline_edges", "early 6\narms 6 6\n");
    assert_codegen_out("domain_deadline_child_line", "");
    assert_codegen_stderr_needle_count(
        "domain_deadline_child_line",
        "velo: runtime error: the Domain's deadline expired\n", 1);
    assert_codegen_out("domain_deadline_cut_call",
                       "caller 6 12 the Domain's deadline expired\n");
    assert_codegen_out("domain_deadline_cut_imported_sleep",
                       "caller 6 11 the Domain's deadline expired\n");
    /* A callee's OWN broken-code fault is no cut: it still raises. */
    assert_codegen_out("domain_deadline_cut_call_own_broken", "");
}

/* A `None ! E` task or method that reaches its end returns the ok half:
 * after an if, from a parking loop, a method, and after a propagation; on
 * that exit its defer runs and its errdefer does not. */
void
test_none_errunion_falls_off(void)
{
    assert_codegen_out("none_errunion_falls_off",
                       "plain0 ok\nplain5 err plain\nbox err method\n"
                       "chain ok\nchainbad err plain\nparks2 ok\n"
                       "parks9 err parks\n");
    assert_codegen_out("none_errunion_falls_off_defers",
                       "body 0\ndefer 0\nok 0\n"
                       "body 1\nerrdefer 1\ndefer 1\nouter errdefer 1\nA 1\n"
                       "body 2\nerrdefer 2\ndefer 2\nouter errdefer 2\n"
                       "B two\n");
}

/* A fallible protocol slot (gitea #1533): `!` and `match` through it in
 * loops, an if, a method through a field, defer/errdefer, a match arm, a
 * Domain body, a select arm, a spawned child; and a satisfier that parks. */
void
test_fallible_slots(void)
{
    assert_codegen_out("fallible_slot_contexts",
                       "total 409\ntotal down no X\ndefer A\n"
                       "guarded fake=107\nerrdefer X\ndefer X\n"
                       "guarded down no X\npong gone 9 down neg\n109 -1\n"
                       "get 112\nok 112\nok 113\nselect h 114\n"
                       "bound down no X\n");
    assert_codegen_out("fallible_slot_parking",
                       "price 8\ndown slow X\ndown fast X\ntotal 17\n"
                       "total down slow X\n");
}

/* `T ! E` as a value type (DEC-TEST-30): a List element, a field, a Dict
 * value and a parameter hold a stored result, its ok half or an error. */
void
test_stored_results(void)
{
    assert_codegen_out("stored_results_list",
                       "v 101\ndown timeout\nv 3\ndown neg\n4\n"
                       "pick down timeout\n0 101\n");
    assert_codegen_out("stored_results_fields",
                       "v 101\ndown timeout\nv 3\ndown neg\n3\n"
                       "pick down x\nlast down late\ngone 4 ok 2\n");
    assert_codegen_out("stored_results_shapes",
                       "gone 4\nok 2\ndown d\nb down bee\nbox 5\n"
                       "child 103\n");
    /* an optional ok half, empty literals, a comprehension, dict defaults,
     * and an int widened into a float union by append and insert */
    assert_codegen_out("stored_results_optional_ok", "3 None 5 None 4 None\n");
    assert_codegen_out("stored_results_empty_literals",
                       "3\nd q\nother\nlit s\n");
    assert_codegen_out("stored_results_empty_stores", "1 1\n");
    assert_codegen_out("stored_results_comprehension", "ok 0\nok 1\nok 2\n");
    assert_codegen_out("stored_results_setdefault", "down bee ok 5\n");
    assert_codegen_out("stored_results_pop_default", "ok 1\ndown pd\n");
    assert_codegen_out("stored_results_float_append", "3\n2.5\n");
    assert_codegen_out("stored_results_float_insert", "1 1\n");
    /* a float optional ok half and a None-typed call into `None ! E` */
    assert_codegen_out("stored_results_float_opt_append", "ok 3\nok 2\n");
    assert_codegen_out("stored_results_float_opt_insert", "1\n");
    assert_codegen_out("stored_results_none_call_local", "side\nok\n");
    assert_codegen_out("stored_results_none_call_setitem",
                       "side\nok\nside\nok\nside\nok\n");
    assert_codegen_out("stored_results_none_call_field", "side\nok\n");
    /* a literal stored through a nested field (its value-first temporary
     * is typed `List[int ! Down]`), and None as a `None ! E` element */
    assert_codegen_out("stored_results_nested_field", "2 2\n");
    assert_codegen_out("stored_results_none_elements",
                       "2\n2\n2\nok\nbad x\n3\n");
}

/* One name bound at two instances of a methodless generic struct (gitea
 * #1628, 128_retype_generic_instance.velo): `Box[str]` and `Box[int]` are two
 * C structs, so each binding gets its own C variable. */
void
test_retype_generic_instance(void)
{
    assert_codegen_out("retype_generic_instance_sync",
                       "9\n1029\n9\n10\nhi 8 in 10\n");
    assert_codegen_out("retype_generic_instance_frames", "43\n3\n2\n");
    assert_codegen_out("retype_generic_instance_select", "743\n");
}

/* `testing.Recorder[A, R]` behind a protocol (DEC-TEST-6): the calls in
 * order, a tuple per call of several arguments, the script one answer per
 * call. */
void
test_testing_recorder(void)
{
    assert_codegen_out("testing_recorder_mailer",
                       "2\nTrue\n3 bob\n7 [\"a\", \"b\"]\n");
}

/* `testing.Mock[P]` (DEC-TEST-31, -32): typed calls (a bare type, a tuple,
 * a count), a fallible and a `None ! E` slot scripted with their errors, a
 * None slot with no script, the call order; held in a field and passed as a
 * `mut` protocol parameter. */
void
test_testing_mock(void)
{
    assert_codegen_out("testing_mock_quotes",
                       "200 101\n502 timeout\nTrue\nTrue\n"
                       "[\"note\", \"price\", \"note\", \"price\"]\n0\n"
                       "200 7\n");
    assert_codegen_out("testing_mock_store",
                       "size 2\nbad full\n"
                       "[[\"k0\", 0], [\"k1\", 1], [\"k0\", 0]]\n"
                       "1 [\"put 0\", \"put 1\"]\n"
                       "[\"put\", \"log\", \"put\", \"log\", \"size\", "
                       "\"put\"]\n");
    /* a cloned generic prints as written: direct, in a List, through str(),
     * nested, as a derived field */
    assert_codegen_out("shown_name_generic_clone",
                       "#Box[int]\n[#Box[int]]\n#Box[int]\n"
                       "#Box[Dict[str, int]]\n#Box[Box[int]]\n"
                       "D(#Box[int])\n3\n");
}

/* `Mock[P]` across modules (DEC-TEST-31): P and a helper that mocks it in
 * one module, the use annotated `testing.Mock[sm.Up]` in main; a slot's
 * immutable nested List and struct-with-a-List parameters recorded as deep
 * copies (the caller's later mutations are not seen); a print shows the
 * mock as written. */
void
test_testing_mock_modules(void)
{
    static const char *const kMod =
        "\"\"\"The production side: a protocol and a helper that mocks "
        "it.\"\"\"\n"
        "\n"
        "from testing import Mock\n"
        "\n"
        "error struct Down:\n"
        "    why: str\n"
        "\n"
        "struct Pt:\n"
        "    \"\"\"A point.\"\"\"\n"
        "    x: int\n"
        "    tags: List[int] = []\n"
        "\n"
        "protocol Up:\n"
        "    \"\"\"A dependency.\"\"\"\n"
        "    def price(mut self, s: str) -> int ! Down\n"
        "    def send(mut self, xs: List[List[int]], p: Pt) -> None\n"
        "\n"
        "task make() -> Mock[Up]:\n"
        "    \"\"\"A scripted mock.\"\"\"\n"
        "    mut m = Mock[Up]()\n"
        "    m.returns.price = [7, Down(\"gone\")]\n"
        "    return m\n";
    static const char *const kMain =
        "\"\"\"main\"\"\"\n"
        "import mk155_mod as sm\n"
        "import testing\n"
        "\n"
        "\n"
        "task total(mut u: sm.Up, mut xs: List[List[int]]) -> int ! sm.Down:\n"
        "    \"\"\"Sends then prices; the later mutations are not seen.\"\"\"\n"
        "    mut p = sm.Pt(3, [4])\n"
        "    u.send(xs, p)\n"
        "    xs[0].append(9)\n"
        "    xs.append([5])\n"
        "    p.tags.append(6)\n"
        "    return u.price(\"a\")!\n"
        "\n"
        "\n"
        "task main() -> None:\n"
        "    \"\"\"d\"\"\"\n"
        "    mut m: testing.Mock[sm.Up] = sm.make()\n"
        "    mut xs = [[1, 2]]\n"
        "    match total(m, xs):\n"
        "        case sm.Down(why):\n"
        "            print(\"down\", why)\n"
        "        case n:\n"
        "            print(\"ok\", n)\n"
        "    match total(m, xs):\n"
        "        case sm.Down(why):\n"
        "            print(\"down\", why)\n"
        "        case n:\n"
        "            print(\"ok\", n)\n"
        "    print(m.calls.send[0][0], m.calls.send[1][0], "
        "m.calls.send[0][1].tags)\n"
        "    print(m.order)\n"
        "    print(m)\n"
        "    print(m.calls)\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("mk155", kMod, kMain, &loaded);
    g_cg_expect_out = "ok 7\ndown gone\n[[1, 2]] [[1, 2, 9], [5]] [4]\n"
                      "[\"send\", \"price\", \"send\", \"price\"]\n"
                      "#Mock[mk155_mod.Up]\n#Mock[mk155_mod.Up].calls\n";
    assert_codegen_prog(loaded.merged, "testing_mock_modules");
    velo_lang_loaded_free(&loaded);
}

/* A private protocol of another module stays private through `Mock[...]`,
 * as a plain annotation of it is. */
void
test_testing_mock_private_protocol_rejected(void)
{
    static const char *const kMod = "\"\"\"svc\"\"\"\n"
                                    "protocol _Up:\n"
                                    "    \"\"\"Private.\"\"\"\n"
                                    "    def now(mut self) -> int\n";
    static const char *const kMain = "\"\"\"main\"\"\"\n"
                                     "import mk156_mod as svc\n"
                                     "import testing\n"
                                     "\n"
                                     "task main() -> None:\n"
                                     "    \"\"\"d\"\"\"\n"
                                     "    m = testing.Mock[svc._Up]()\n"
                                     "    print(m)\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("mk156", kMod, kMain, &loaded);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_NAME, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "'_Up' is private to module 'svc'"), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A generic task declared fallible: each instantiation carries the union
 * with its ok half substituted, through `!`, `match`, a `fail` in the
 * generic body, a method, a generic struct's method, a spawn, a select
 * capture, a fallible generator, a const-generic task and an optional ok
 * half (gitea #1284). */
void
test_generic_fallible(void)
{
    assert_codegen_out(
        "generic_fallible_calls",
        "Pt(1, 2)\n[1, 2]\nBad 4\n5\nbare\nWorse empty\nchain done\n2\n"
        "chain done\nBad 1\nchain done\nWorse empty\nok s\n"
        "bad -1\nsum 6\np\nnone\np\nbox 10\nbox 20\n"
        "box bad 2\n");
    assert_codegen_out("generic_fallible_spawn",
                       "k 1 2\nm [1, 2]\nq bad 0\nf 5\ng worse long\n"
                       "s selected\n");
    assert_codegen_out("generic_fallible_generator", "a\nb\nwalk bad -1\n");
    assert_codegen_out("generic_fallible_const_optional",
                       "ababab\nbad -1\nnone\nx\nbad 3\n");
}

/* A fallible result whose ok half is a Dict or a Set (str, int and struct
 * keys): matched, propagated with `!`, stored, held in a field, awaited from
 * a spawned child and bound by a generic, in every block context
 * (gitea #1629). */
void
test_fallible_dict_set(void)
{
    assert_codegen_out("fallible_dict_set_sync",
                       "3 2\n9\nTrue 2\nTrue\nTrue\n7\nprop 8\nbad -1\n"
                       "bad -1\nbad -1\nbad -1\nbad -1\nbad -1\n"
                       "prop bad -1\nworse zero\n");
    assert_codegen_out("fallible_dict_set_contexts",
                       "ok 1\nbad -1\nbad -5\nTrue\nok 7\npeek 4\n2\nfin\n"
                       "dom 3\nbad -4\n");
    assert_codegen_out("fallible_dict_set_spawn",
                       "k 8\nq bad -2\np 5\ns 2\nw 3\nn [2, 2]\ng 1\n"
                       "g bad 0\n");
    assert_codegen_out("fallible_dict_set_spawn_keys",
                       "4\nTrue 2\nTrue\nv\nbad -1\nTrue True 2\n9\nbad -3\n");
}

/* A `T ! E` ok half bound with `!` to a `T | None` local, declared or
 * assigned, each scalar kind, an int into `float | None`, after a park
 * (177_optional_ok_half.velo). */
void
test_optional_ok_half(void)
{
    assert_codegen_out("optional_ok_half",
                       "3\nNone\nbad 1\n0.5\n4\n2 2 onon False o Mode.ON\n");
}

/* A `T ! E` ok half through `!` into a float or `T | None` slot, returned
 * (sync and parking) and bound (177_optional_ok_half.velo, gitea #2109): a
 * returned optional (a T or a None ok half; a None one into a str or struct
 * `| None` too) was stored bare (no compile anywhere), and each int
 * widening to float is cast, which only MSVC's C4244 would otherwise see. */
void
test_optional_ok_return(void)
{
    assert_codegen_out("optional_ok_return",
                       "1.5\n2\nNone\nbad 2\nTrue True\n0.5\n0.5\n5\nbad 1\n");
    char *t = scope_case_text("optional_ok_return");
    TEST_ASSERT_EQUAL_INT_MESSAGE(5, count_occurrences(t, "(double)(velo__eu"),
                                  "every widened ok half is cast");
    free(t);
}

/* A timed recv's or ask's `T ! TimeoutError` destination is written whole
 * before its ok half on the path that took a value: a lone member store
 * leaves it "potentially uninitialized" to MSVC (C4701), fatal under the
 * parity flags. gcc and clang see no fault in either spelling, so the
 * emitted text is the pin. */
static void
assert_timed_wait_union_written_whole(const char *name)
{
    char *src = velo_case("codegen", name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    static char text[1 << 21];
    emit_c_text(prog, text, sizeof text);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "){ .velo__is_err = 0 };"), name);
    TEST_ASSERT_NULL_MESSAGE(strstr(text, ".velo__is_err = 0;"), name);
}

void
test_timed_wait_union_written_whole(void)
{
    assert_timed_wait_union_written_whole("timed_recv_basic");
    assert_timed_wait_union_written_whole("timed_ask_basic");
}

/* The union is written past the take's fault edges: a refused reply to a
 * timed ask leaves the binding at its last value, which the defer reads
 * (131_protocol_refusal.velo). */
void
test_timed_ask_refused_keeps_binding(void)
{
    assert_fault_position_msg_after(
        "prefuse_chan_reply_timed_defer_reads_binding",
        "h = ask(inbox, j, timeout=5s)", "got 5\ngot 15\nlast 15\n",
        "cannot cross the channel reply: protocol Has holds a File at "
        "Holder.f (open set)");
}

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_error_method_sync);
    RUN_TEST(test_error_method_parking);
    RUN_TEST(test_error_task_dotted);
    RUN_TEST(test_c_library_macro_names);
    RUN_TEST(test_c_library_function_names);
    RUN_TEST(test_size_literals);
    RUN_TEST(test_domain_memory);
    RUN_TEST(test_domain_deadline);
    RUN_TEST(test_none_errunion_falls_off);
    RUN_TEST(test_fallible_slots);
    RUN_TEST(test_stored_results);
    RUN_TEST(test_retype_generic_instance);
    RUN_TEST(test_testing_recorder);
    RUN_TEST(test_testing_mock);
    RUN_TEST(test_testing_mock_modules);
    RUN_TEST(test_testing_mock_private_protocol_rejected);
    RUN_TEST(test_generic_fallible);
    RUN_TEST(test_fallible_dict_set);
    RUN_TEST(test_optional_ok_half);
    RUN_TEST(test_optional_ok_return);
    RUN_TEST(test_timed_wait_union_written_whole);
    RUN_TEST(test_timed_ask_refused_keeps_binding);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
