/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_convergence.c
 * @brief The VM and the native backend accepting and running the same
 *        programs (tests/lang_cases/codegen/49_convergence.velo).
 *
 * Each case compiles and runs the generated C, diffs it against the VM and
 * holds stdout to an ABSOLUTE expectation, so both backends going wrong the
 * same way still fails. One of the test_lang_codegen_* binaries: the shared
 * harness is lang_codegen_harness.c.
 */

#include <stdio.h>
#include <string.h>

#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_generic_tuple_one_instantiation(void)
{
    assert_codegen_out("conv_generic_tuple_one_instantiation", "4\n3\n4\nq\n");
}

void
test_generator_loop_sites(void)
{
    assert_codegen_out("conv_gen_32_loop_sites_lowers", "1024\n");
    assert_codegen_gate_declines("conv_gen_33_loop_sites_declines", 1089);
    assert_codegen_gate_declines("conv_gen_33_delegation_sites_declines", 33);
    assert_codegen_out("conv_gen_32_delegation_sites_lowers", "32\n");
    assert_codegen_out("conv_gen_64_lazy_generators_lower", "2016\n");
    assert_codegen_gate_declines("conv_gen_65_lazy_generators_decline", 2080);
}

void
test_dead_method_calls_unreached_parking_task(void)
{
    assert_codegen_out("conv_dead_method_calls_unreached_parking_task", "41\n");
}

void
test_match_walked_over_a_sum(void)
{
    assert_codegen_out("conv_match_sum_break_in_park_loop", "10\n");
    assert_codegen_out("conv_match_recv_sum_in_domain_loop", "10\n");
    assert_codegen_out("conv_match_sum_parking_arms", "bye\n1058\n");
    assert_codegen_out("conv_match_protocol_parking_arms", "9\n");
    assert_codegen_out("conv_gen_match_sum", "6\n");
    assert_codegen_out("conv_gen_yield_then_return_in_if", "33\n");
    assert_codegen_out("conv_gen_yield_then_return_in_match", "33\n");
}

void
test_parking_call_results_cross(void)
{
    assert_codegen_out("conv_sync_call_list_result", "3\n");
    assert_codegen_out("conv_sync_call_container_results", "3 cde 1\n3 2\n2\n");
    assert_codegen_out("conv_sync_call_tuple_sum_results",
                       "ab! 2\ntick 1\nstop done\n");
    assert_codegen_out("conv_sync_call_fallible_list_results",
                       "22\nbad 2\nbad 3\n");
    assert_codegen_out("conv_spawn_fallible_list_result", "3 z\nbad 3\n");
    assert_codegen_out("conv_spawn_fallible_generator", "4 3\nbad nine\n");
}

/* gitea #886/#889/#897/#981/#990: a value whose type has a hole reaching a
 * slot whose type is known takes the slot's type (the Debug stamp audit
 * aborted every one). */
void
test_hole_into_known_slot(void)
{
    assert_codegen_out("conv_hole_into_known_slot",
                       "0 2 1\n0 2\n0\n0 7\n1 0\n");
    assert_codegen_out("conv_hole_into_generic_slot", "0 3\n1 2\n4\n7\n");
    assert_codegen_out("conv_slot_drives_sum_values", "4\n12\n12\n2\n");
}

/* gitea #896: the crossing walk answers a struct once per walk, so one met
 * again on a longer path is not re-walked into its depth bound. */
void
test_deepcopy_graph_met_twice_deep(void)
{
    assert_codegen_out("conv_deepcopy_graph_met_twice_deep", "4\n");
}

/* gitea #985: a generic struct at None declines cleanly natively. */
void
test_generic_struct_at_none_declines(void)
{
    assert_codegen_gate_declines("conv_generic_struct_at_none_declines", 5);
}

/* `@typeof` spelling a generic struct instance resolves like a written
 * annotation, so the clone rewrite renames it. */
void
test_typeof_generic_instance(void)
{
    assert_codegen_out("conv_typeof_generic_instance", "7 7\n");
}

/* gitea #898: `self` in a generic struct's method is the struct at its
 * instantiation, so returning it is returning `W[T]`. */
void
test_generic_method_returns_self(void)
{
    assert_codegen_out("conv_generic_method_returns_self",
                       "1 W[int]\na 2 b p\n");
}

void
test_chars_union_form(void)
{
    assert_codegen_out("conv_chars_union_form", "5\nbad 3 0\n");
    assert_codegen_out("conv_chars_union_match", "2\n");
}

void
test_spawn_socket_from_task_result(void)
{
    assert_codegen_out("conv_spawn_socket_from_task_result", "1\n");
}

/* The module half of the dotted pins: one handle-free task, one that takes
 * a Socket and may hand it back. */
static const char *const kSockMod =
    "\"\"\"cv944: Socket-returning tasks.\"\"\"\n"
    "\n"
    "task mk(port: int, tag: str) -> Socket ! IoError:\n"
    "    \"\"\"handle-free parameters: the Socket is minted here\"\"\"\n"
    "    l = listen(port)!\n"
    "    return l\n"
    "\n"
    "task ident(s: Socket) -> Socket:\n"
    "    \"\"\"may return its argument\"\"\"\n"
    "    return s\n";

void
test_spawn_socket_from_module_task(void)
{
    /* gitea #944: `m.f()` owns its handle under the same rule as `f()`. */
    static const char *const kMain = "\"\"\"main\"\"\"\n"
                                     "import cv944ok_mod as sm\n"
                                     "\n"
                                     "task use(s: Socket) -> int:\n"
                                     "    \"\"\"closes it\"\"\"\n"
                                     "    close(s)\n"
                                     "    return 1\n"
                                     "\n"
                                     "task run() -> int ! IoError:\n"
                                     "    \"\"\"bind then spawn\"\"\"\n"
                                     "    s = sm.mk(0, \"x\")!\n"
                                     "    mut r = 0\n"
                                     "    with Domain() as d:\n"
                                     "        f = spawn use(s) inside d\n"
                                     "        r = await f\n"
                                     "    return r\n"
                                     "\n"
                                     "task main() -> int:\n"
                                     "    \"\"\"x\"\"\"\n"
                                     "    match run():\n"
                                     "        case IoError(p, c):\n"
                                     "            print(\"io\", c)\n"
                                     "        case n:\n"
                                     "            print(n)\n"
                                     "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cv944ok", kSockMod, kMain, &loaded);
    g_cg_expect_out = "1\n";
    assert_codegen_prog(loaded.merged, "spawn_socket_from_module_task");
    velo_lang_loaded_free(&loaded);
}

/* A sum variant may be module-qualified (`type Shape = Tri | sh.Circle`),
 * also through an `import ... as` alias, and matched with the dotted pattern:
 * both backends answer the same absolute text. */
static const char *const kShapesMod = "\"\"\"cv1695: two shapes.\"\"\"\n"
                                      "\n"
                                      "struct Circle:\n"
                                      "    \"\"\"c\"\"\"\n"
                                      "    r: int\n"
                                      "\n"
                                      "struct Square:\n"
                                      "    \"\"\"s\"\"\"\n"
                                      "    side: int\n";

void
test_sum_dotted_variant(void)
{
    static const char *const kMain =
        "\"\"\"main\"\"\"\n"
        "import cv1695_mod as sh\n"
        "\n"
        "struct Tri:\n"
        "    \"\"\"t\"\"\"\n"
        "    h: int\n"
        "\n"
        "type Shape = Tri | sh.Circle | sh.Square\n"
        "\n"
        "task area(s: Shape) -> int:\n"
        "    \"\"\"a\"\"\"\n"
        "    match s:\n"
        "        case Tri(h):\n"
        "            return h\n"
        "        case sh.Circle(r):\n"
        "            return r * 3\n"
        "        case sh.Square(side):\n"
        "            return side * side\n"
        "    return 0\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"m\"\"\"\n"
        "    items: List[Shape] = [Tri(2), sh.Circle(5), sh.Square(4)]\n"
        "    mut tot = 0\n"
        "    for s in items:\n"
        "        tot += area(s)\n"
        "        print(area(s))\n"
        "    print(tot)\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cv1695", kShapesMod, kMain, &loaded);
    g_cg_expect_out = "2\n15\n16\n33\n";
    assert_codegen_prog(loaded.merged, "sum_dotted_variant");
    velo_lang_loaded_free(&loaded);
}

/* A dotted variant names a struct of THAT module: a missing struct and an
 * unimported module are each one clean error. */
static void
assert_sum_variant_refused(const char *tag, const char *sum_line,
                           velo_error_code_t want, const char *want_msg)
{
    char main_src[512];
    snprintf(main_src, sizeof main_src,
             "\"\"\"main\"\"\"\n"
             "import %s_mod as sh\n"
             "\n"
             "%s\n"
             "\n"
             "task main() -> int:\n"
             "    \"\"\"x\"\"\"\n"
             "    return 0\n",
             tag, sum_line);
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files(tag, kShapesMod, main_src, &loaded);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT_MESSAGE(want, rc, diag.msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want_msg), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

void
test_sum_dotted_variant_refused(void)
{
    assert_sum_variant_refused("cv1695a", "type S = sh.Nope | sh.Circle",
                               VELO_ERROR_LANG_TYPE,
                               "sum variant 'Nope' is not a declared struct");
    assert_sum_variant_refused("cv1695b", "type S = sh.Circle | nomod.Square",
                               VELO_ERROR_LANG_NAME, "unknown module 'nomod'");
    /* One struct, listed twice: dotted both times, or flat and dotted. */
    assert_sum_variant_refused(
        "cv1749a", "type S = sh.Circle | sh.Square | sh.Circle",
        VELO_ERROR_LANG_TYPE,
        "sum type 'S' lists struct 'Circle' twice; name each variant once");
    assert_sum_variant_refused(
        "cv1749b",
        "from cv1749b_mod import Circle\n\ntype S = Circle | sh.Circle",
        VELO_ERROR_LANG_TYPE,
        "sum type 'S' lists struct 'Circle' twice; name each variant once");
}

void
test_spawn_socket_from_module_ident_rejected(void)
{
    static const char *const kMain =
        "\"\"\"main\"\"\"\n"
        "import cv944no_mod as sm\n"
        "\n"
        "task use(s: Socket) -> int:\n"
        "    \"\"\"closes it\"\"\"\n"
        "    close(s)\n"
        "    return 1\n"
        "\n"
        "task relay(l: Socket) -> int:\n"
        "    \"\"\"a dotted call that may return its argument\"\"\"\n"
        "    s = sm.ident(l)\n"
        "    mut r = 0\n"
        "    with Domain() as d:\n"
        "        f = spawn use(s) inside d\n"
        "        r = await f\n"
        "    return r\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"x\"\"\"\n"
        "    return 0\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cv944no", kSockMod, kMain, &loaded);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "may share its Socket with another name"), diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A `parallel for` inside an IMPORTED module names that module's own enum,
 * struct and task, none of which the importer imports: the derived child
 * resolves in the module the loop is written in, on both backends. */
void
test_pfor_in_imported_module_names_its_own_declarations(void)
{
    static const char *const kMod =
        "\"\"\"mod\"\"\"\n"
        "enum Kind:\n    A\n    B\n"
        "struct Pt:\n    \"\"\"pt\"\"\"\n    x: int\n"
        "task pick(k: Kind, p: Pt) -> int:\n    \"\"\"k\"\"\"\n"
        "    if k == Kind.B:\n        return p.x * 2\n    return 0\n"
        "task fill(n: int) -> int:\n    \"\"\"pfor\"\"\"\n"
        "    xs: Array[I64] = parallel for i in range(n):\n"
        "        pick(Kind.B, Pt(i)) + 1\n"
        "    return int(xs[n - 1]) + int(xs[1])\n";
    static const char *const kMain = "\"\"\"main\"\"\"\n"
                                     "import cv1072_mod\n"
                                     "task main() -> None:\n"
                                     "    \"\"\"m\"\"\"\n"
                                     "    print(cv1072_mod.fill(4))\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cv1072", kMod, kMain, &loaded);
    g_cg_expect_out = "10\n";
    assert_codegen_prog(loaded.merged, "pfor_imported_module_names");
    velo_lang_loaded_free(&loaded);
}

/* The same loop's warning is raised once, in the module's own file. */
void
test_pfor_in_imported_module_warns_once_in_its_file(void)
{
    static const char *const kMod =
        "\"\"\"mod\"\"\"\n"
        "task fill(n: int) -> int:\n    \"\"\"pfor\"\"\"\n"
        "    d: shared Dict[int, int] = shared Dict[int, int]({0: 0})\n"
        "    xs: Array[I64] = parallel for i in range(n):\n"
        "        d[0] = d[0] + 1\n"
        "        i * 2\n"
        "    return int(xs[n - 1]) + d[0]\n";
    static const char *const kMain = "\"\"\"main\"\"\"\n"
                                     "import cv1072w_mod\n"
                                     "task main() -> None:\n"
                                     "    \"\"\"m\"\"\"\n"
                                     "    print(cv1072w_mod.fill(4))\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cv1072w", kMod, kMain, &loaded);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT(
        VELO_SUCCESS,
        velo_lang_typecheck_diags(loaded.merged, &diag, &diags, NULL, &types));
    TEST_ASSERT_EQUAL_size_t(1, diags.count);
    TEST_ASSERT_EQUAL_UINT32(6, diags.items[0].line);
    TEST_ASSERT_NOT_NULL(diags.items[0].path);
    TEST_ASSERT_NOT_NULL(strstr(diags.items[0].path, "cv1072w_mod.velo"));
    velo_lang_diag_list_destroy(&diags);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

void
test_sum_to_protocol(void)
{
    assert_codegen_out("conv_sum_to_protocol",
                       "gauge 3\ngauge 3\nlabel hi\nlabel hi\n2 label hi\n"
                       "gauge 3\n");
}

void
test_handle_results_move(void)
{
    assert_codegen_out("handle_move_file_result",
                       "sel hello\nhello world\nhello\n");
    assert_codegen_out("handle_move_select_socket_capture", "True\n");
    assert_codegen_out("handle_move_borrowed_file_arg", "one two\n");
    assert_codegen_gate_declines("conv_file_ok_tls_err_sync_declines", 3);
}

#endif

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_generic_tuple_one_instantiation);
    RUN_TEST(test_generator_loop_sites);
    RUN_TEST(test_dead_method_calls_unreached_parking_task);
    RUN_TEST(test_match_walked_over_a_sum);
    RUN_TEST(test_parking_call_results_cross);
    RUN_TEST(test_chars_union_form);
    RUN_TEST(test_hole_into_known_slot);
    RUN_TEST(test_generic_method_returns_self);
    RUN_TEST(test_typeof_generic_instance);
    RUN_TEST(test_generic_struct_at_none_declines);
    RUN_TEST(test_deepcopy_graph_met_twice_deep);
    RUN_TEST(test_spawn_socket_from_task_result);
    RUN_TEST(test_spawn_socket_from_module_task);
    RUN_TEST(test_spawn_socket_from_module_ident_rejected);
    RUN_TEST(test_sum_dotted_variant);
    RUN_TEST(test_sum_dotted_variant_refused);
    RUN_TEST(test_pfor_in_imported_module_names_its_own_declarations);
    RUN_TEST(test_pfor_in_imported_module_warns_once_in_its_file);
    RUN_TEST(test_sum_to_protocol);
    RUN_TEST(test_handle_results_move);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    (void)remove("velo_conv468.tmp");
    (void)remove("velo_conv468b.tmp");
    return UNITY_END();
}
