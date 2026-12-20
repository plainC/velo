/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_bytes_async_tls.c
 * @brief The C-backend differential (VM oracle vs compiled C), one concern.
 *
 * Spawn through import aliases, `bytes`, async struct methods, parking,
 * strings, defer on cancel, `select` arms and the TLS cases.
 *
 * One of the test_lang_codegen_* binaries: the cases live in
 * tests/lang_cases/codegen/, the shared harness in lang_codegen_harness.c.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen.h"
#include "velo/lang/lexer.h"
#include "velo/lang/mangle.h" /* VELO_MANGLE_JOINT_MEMBER (phantom-run_fn pin) */
#include "velo/lang/parser.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */
#include "velo/tz.h"        /* velo_tz_source: ICU names differ */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "unity.h"

#if VELO_CG_RUNS

/* gitea #279: an ALIASED import (`import m as l`) resolves a dotted spawn
 * target identically to the plain module name — dotted_base_module (VM's
 * module_fn_lookup) and cg_dotted_base_module (native's find_module_task)
 * both read the alias through velo_ast_import_qualifier, the ONE place an
 * `import X as Y` qualifier is read, so a spawn target is not a second,
 * independently-drifting copy of that resolution. */
void
test_codegen_spawn_dotted_module_alias(void)
{
    static const char *const kMod =
        "\"\"\"cg279b: a module with a spawnable task (gitea #279).\"\"\"\n"
        "\n"
        "task child(n: int) -> int:\n"
        "    \"\"\"Doubles its argument.\"\"\"\n"
        "    return n * 2\n";
    static const char *const kMain =
        "\"\"\"cg279b: spawns via an ALIASED import.\"\"\"\n"
        "\n"
        "import cg279b_mod as l\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"spawn l.child (aliased).\"\"\"\n"
        "    with Domain() as d:\n"
        "        f = spawn l.child(5) inside d\n"
        "        v: int = await f\n"
        "    return v\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg279b", kMod, kMain, &loaded);
    g_cg_expect_set = true;
    g_cg_expect = 10;
    assert_codegen_prog(loaded.merged, "spawn_dotted_module_alias");
    velo_lang_loaded_free(&loaded);
}

/* gitea #279: a SYNC call to an ASYNC-shaped module-dotted task
 * (`v = m.child(x)`, no `spawn`/`await`) is the sync-call-to-async ruling's
 * own dotted case, and it turns out to need NO new emitter/gate work at
 * all: callee_async_target_decl already delegates to callee_task_decl,
 * which resolves a dotted callee the same way an ordinary dotted CALL does
 * (fence-lift measured, see this issue's commit message) — this pin is what
 * proves that inherited support actually holds, on both backends, rather
 * than leaving it as an untested assumption. */
void
test_codegen_sync_call_to_async_dotted_module(void)
{
    static const char *const kMod =
        "\"\"\"cg279c: a module with an ASYNC-shaped task (gitea #279).\"\"\"\n"
        "import time\n"
        "task child(n: int) -> int:\n"
        "    \"\"\"Sleeps, then triples -- async-shaped, so a sync call to "
        "it is sync-call-to-async.\"\"\"\n"
        "    time.sleep(1)\n"
        "    return n * 3\n";
    static const char *const kMain =
        "\"\"\"cg279c: a SYNC call to an ASYNC dotted task.\"\"\"\n"
        "\n"
        "import cg279c_mod\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"call cg279c_mod.child synchronously; it parks "
        "internally.\"\"\"\n"
        "    v: int = cg279c_mod.child(7)\n"
        "    return v\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg279c", kMod, kMain, &loaded);
    g_cg_expect_set = true;
    g_cg_expect = 21;
    assert_codegen_prog(loaded.merged, "sync_call_to_async_dotted_module");
    velo_lang_loaded_free(&loaded);
}

/* gitea #279 control: `from m import f` still spawns the FLAT name it binds
 * — this shape was never rejected by #285 (its callee is a bare IDENT after
 * the import), and this widening's changes to the IDENT branch are
 * structural only (moved under an `else`, no logic changed), but the issue
 * calls it out explicitly, so it gets its own pin rather than resting on
 * "nothing touched it". */
void
test_codegen_spawn_from_import_flat_still_works(void)
{
    static const char *const kMod =
        "\"\"\"cg279d: a module with a spawnable task (gitea #279).\"\"\"\n"
        "\n"
        "task child(n: int) -> int:\n"
        "    \"\"\"Doubles its argument.\"\"\"\n"
        "    return n * 2\n";
    static const char *const kMain =
        "\"\"\"cg279d: spawns a flat name a from-import bound.\"\"\"\n"
        "\n"
        "from cg279d_mod import child\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"spawn the imported flat name.\"\"\"\n"
        "    with Domain() as d:\n"
        "        f = spawn child(7) inside d\n"
        "        v: int = await f\n"
        "    return v\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg279d", kMod, kMain, &loaded);
    g_cg_expect_set = true;
    g_cg_expect = 14;
    assert_codegen_prog(loaded.merged, "spawn_from_import_flat_still_works");
    velo_lang_loaded_free(&loaded);
}

/* gitea #578: the checker-STAMPED struct constructor (flat and dotted, a
 * plain and a monomorphized generic struct) and enum member base (flat and
 * dotted), in a program where main declares its OWN `P` / `Dir` beside the
 * module's same-named ones. Both backends read the stamp; the absolute
 * expectation is the answer Python-style scoping gives: 7 (main's P(3, 4)),
 * 5 and 6 (the module's P, built dotted and inside the module), 89 (main's
 * Pair, the module's Box), 221 (main's Dir.S = 2, the module's Dir.S = 20,
 * the module's own Dir.N = 10). On the VM, dropping any of these stamps
 * fails it: a checked body no longer falls back to the name. */
void
test_codegen_same_named_ctor_and_enum_across_modules(void)
{
    static const char *const kMod =
        "\"\"\"cg578: same-named struct / generic / enum (gitea #578).\"\"\"\n"
        "struct P:\n"
        "    x: int\n"
        "\n"
        "struct Box[T]:\n"
        "    v: T\n"
        "    def get(self) -> T:\n"
        "        \"\"\"v.\"\"\"\n"
        "        return self.v\n"
        "\n"
        "enum Dir:\n"
        "    N = 10\n"
        "    S = 20\n"
        "\n"
        "task make(v: int) -> P:\n"
        "    \"\"\"Builds ms.P.\"\"\"\n"
        "    return P(v)\n"
        "\n"
        "task north() -> Dir:\n"
        "    \"\"\"ms.Dir.N.\"\"\"\n"
        "    return Dir.N\n";
    static const char *const kMain =
        "\"\"\"cg578: main declares its own P / Dir; reads both.\"\"\"\n"
        "import cg578_mod\n"
        "\n"
        "struct P:\n"
        "    a: int\n"
        "    b: int\n"
        "\n"
        "struct Pair[T]:\n"
        "    w: T\n"
        "    k: int\n"
        "    def get(self) -> T:\n"
        "        \"\"\"w.\"\"\"\n"
        "        return self.w\n"
        "\n"
        "enum Dir:\n"
        "    N = 1\n"
        "    S = 2\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Entry.\"\"\"\n"
        "    p: P = P(3, 4)\n"
        "    q: cg578_mod.P = cg578_mod.P(5)\n"
        "    r: cg578_mod.P = cg578_mod.make(6)\n"
        "    b: Pair[int] = Pair(8, 0)\n"
        "    c: cg578_mod.Box[int] = cg578_mod.Box(9)\n"
        "    e: int = b.get() * 10 + c.get()\n"
        "    d: int = int(Dir.S) * 100 + int(cg578_mod.Dir.S) + "
        "int(cg578_mod.north()) // 10\n"
        "    return (p.a + p.b) * 1000000 + q.x * 100000 + r.x * 10000 + e * "
        "1000 + d\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg578", kMod, kMain, &loaded);
    g_cg_expect_set = true;
    g_cg_expect = 7649221;
    assert_codegen_prog(loaded.merged,
                        "same_named_ctor_and_enum_across_modules");
    velo_lang_loaded_free(&loaded);
}

/* gitea #588: a generic STRUCT (with a method) and a generic TASK, each
 * declared under the SAME name in main and in an imported module, each
 * instantiated at `int` in both modules. Both used to mint one specialized
 * name (`Box___G___int`, `pick___G___int`) and the second was refused as
 * "already taken": the clone's name now carries its DECLARING module's
 * qualifier (mono_base_name). Absolute expectation, every term distinct:
 * main's Box(3, 0).get() = 3, the module's Box(4).get() = 4, the module's
 * own Box(5) via make = 5, main's pick(0, 6) = 6 (it returns the SECOND),
 * the module's pick(7, 107) via use = 7 (the FIRST) -> 34567; a call reaching
 * the other module's same-named clone is a wrong answer. Plus the private
 * generic `_twice`'s clone keeps `static` (review: its own text no longer
 * starts with `_`). */
void
test_codegen_same_named_generics_across_modules(void)
{
    static const char *const kMod =
        "\"\"\"cg588: generic Box / pick named as in main (gitea #588).\"\"\"\n"
        "struct Box[T]:\n"
        "    v: T\n"
        "    def get(self) -> T:\n"
        "        \"\"\"v.\"\"\"\n"
        "        return self.v\n"
        "\n"
        "task pick[T](a: T, b: T) -> T:\n"
        "    \"\"\"The FIRST.\"\"\"\n"
        "    return a\n"
        "\n"
        "task _twice[T](x: T) -> T:\n"
        "    \"\"\"A PRIVATE generic: its clone keeps internal linkage.\"\"\"\n"
        "    return x\n"
        "\n"
        "task make(n: int) -> int:\n"
        "    \"\"\"The module's own Box[int].\"\"\"\n"
        "    b: Box[int] = Box(n)\n"
        "    return _twice(b.get())\n"
        "\n"
        "task use(n: int) -> int:\n"
        "    \"\"\"The module's own pick[int].\"\"\"\n"
        "    return pick(n, n + 100)\n";
    static const char *const kMain =
        "\"\"\"cg588: main declares its own Box / pick.\"\"\"\n"
        "import cg588_mod\n"
        "\n"
        "struct Box[T]:\n"
        "    w: T\n"
        "    k: int\n"
        "    def get(self) -> T:\n"
        "        \"\"\"w.\"\"\"\n"
        "        return self.w\n"
        "\n"
        "task pick[T](a: T, b: T) -> T:\n"
        "    \"\"\"The SECOND.\"\"\"\n"
        "    return b\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Entry.\"\"\"\n"
        "    a: Box[int] = Box(3, 0)\n"
        "    c: cg588_mod.Box[int] = cg588_mod.Box(4)\n"
        "    return a.get() * 10000 + c.get() * 1000 + cg588_mod.make(5) * "
        "100 + pick(0, 6) * 10 + cg588_mod.use(7)\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg588", kMod, kMain, &loaded);
    g_cg_expect_set = true;
    g_cg_expect = 34567;
    assert_codegen_prog(loaded.merged, "same_named_generics_across_modules");
    /* The private generic's clone is named `cg588_mod___M____twice___G___int`
     * now; its linkage is still decided by the name the programmer wrote
     * (`_twice`), so it stays `static` (#27). */
    static char text[400000];
    emit_c_text(loaded.merged, text, sizeof text);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(text, "static int64_t velo_user_cg588_mod___M____twice___G___"
                     "int("),
        "a private generic's clone in an imported module lost `static`");
    velo_lang_loaded_free(&loaded);
}

/* gitea #589: a `!` NESTED inside a larger expression lowers natively (it
 * used to decline: native_expr_ok denies a TRYPROP, and only the root
 * positions had arms). stmt_nested_tryprop names the shape -- a return value
 * / LET init / ASSIGN (`=`, `+=`, `-=`) rhs whose other operands are leaves
 * -- and lower_native_stmt hoists the `!` ahead of the statement like a root
 * one. Absolute stdout on both backends, error edges included. */
void
test_codegen_nested_tryprop(void)
{
    g_cg_expect_out = "ntp_sum_all done\n12\nntp_sum_all done\nbad 101\n9\n"
                      "1002\n1001\n13\n9\n2001\nntp_lets bad 120\nm bad "
                      "120\nacc bad 6000\n";
    assert_codegen("nested_tryprop_sync_shapes");
    g_cg_expect_out = "ntq_parky out\n66\nntq_parky out\nbad 120\n-9\n";
    assert_codegen("nested_tryprop_async_task");
    /* gitea #805: a `!` in a print(...) statement argument. */
    g_cg_expect_out = "a 10\n10 a 7 lit\n11\ns5 1.5 a\na 4\nafter\nok 0\n"
                      "err -1\nS 4 4\nsok\nserr -2\np 12\ni 1 12\npok 1\n"
                      "perr -6\n";
    assert_codegen("nested_tryprop_print");
    /* gitea #818: a `!` in an f-string hole, and a `self.field` sibling. */
    g_cg_expect_out = "v=10\na a=5 v=10 z\n11 a\nafter\nok 0\nerr -1\n4 4\n"
                      "2 4 w=4\nsok\nserr -2\np:12\npok 1\nperr -6\n";
    assert_codegen("nested_tryprop_print_fstring_self");
    /* a `self.field` beside a `!` that gets a struct: read first, on both */
    assert_codegen_out("nested_tryprop_print_self_field", "1 11\n");
    assert_codegen_value("nested_tryprop_print_self_field", 11);
    /* a struct in an f-string hole: __str__ runs before the `!`, on both */
    assert_codegen_out("nested_tryprop_print_struct_str", "C(1) 11\n");
}

/* gitea #655: `t += f(x)!` / `t -= f(x)!` lowered nowhere natively while
 * `v = f(x)!; t += v` did: the root `!` of an augmented assignment now
 * rides the #589 nested hoist (`t = t + f(x)!`). Absolute stdout on both
 * backends: a plain statement, a range loop with a float target, a lazy
 * generator pull with the consumer's defer armed, a method and an async
 * task, each with its error edge (the target never written). */
void
test_codegen_aug_assign_tryprop_root(void)
{
    g_cg_expect_out = "plain 990\np 1010\nplain 990\np bad 3\n"
                      "range 30 -1.25\nr 30\nr bad 3\n"
                      "c 0\nc 1\nc 2\naap_lazy defer\nl 30\n"
                      "c 0\nc 1\nc 2\nc 3\naap_lazy defer\nl bad 3\n"
                      "m 24\nm bad 3\na -23\na bad 3\n";
    assert_codegen("aug_assign_tryprop_root");
}

/* gitea #1491: a fallible call propagated with `!` as an operand of a string
 * `+` (a method or a task call; a LET, a plain `=`, a loop, a return; either
 * side of the `+`) lowered nowhere natively. Absolute stdout on both
 * backends, with the error edge (the loop's defer sees the last good value). */
void
test_codegen_nested_tryprop_str_concat(void)
{
    g_cg_expect_out = "nts_loop defer 024\n024\nnts_loop defer 024\nbad 3\n"
                      "p2t1pp2-pt1\nbad 3\n";
    assert_codegen("nested_tryprop_str_concat");
}

/* gitea #639: an f-string with 22+ call holes declined ("too many sequenced
 * call arguments in one statement": the per-statement arg-temp list was a
 * fixed 64-entry array and a concat chain reserves ~3 per hole). The list
 * now grows. Absolute stdout on both backends: the old boundary (21, 22 and
 * 23 call holes), 100 holes, source-order hole calls and an f-string in a
 * parking task. */
void
test_codegen_fstring_many_holes_native(void)
{
    g_cg_expect_out =
        "26 01234567890123456789012345\nc 0\nc 1\nc 2\nc 3\nc 4\n"
        "c 5\nc 6\nc 7\nc 8\nc 9\nc 10\nc 11\nc 12\nc 13\nc 14\n"
        "c 15\nc 16\nc 17\nc 18\nc 19\nc 20\n"
        "32 01234567891011121314151617181920\nc 0\nc 1\nc 2\n"
        "c 3\nc 4\nc 5\nc 6\nc 7\nc 8\nc 9\nc 10\nc 11\nc 12\n"
        "c 13\nc 14\nc 15\nc 16\nc 17\nc 18\nc 19\nc 20\nc 21\n"
        "34 0123456789101112131415161718192021\nc 0\nc 1\nc 2\n"
        "c 3\nc 4\nc 5\nc 6\nc 7\nc 8\nc 9\nc 10\nc 11\nc 12\n"
        "c 13\nc 14\nc 15\nc 16\nc 17\nc 18\nc 19\nc 20\nc 21\n"
        "c 22\n36 012345678910111213141516171819202122\n"
        "199 "
        "0|1|2|3|4|5|6|7|8|9|0|1|2|3|4|5|6|7|8|9|0|1|2|3|4|5|6|7|8|9|0|1|2|3|4|"
        "5|6|7|8|9|0|1|2|3|4|5|6|7|8|9|0|1|2|3|4|5|6|7|8|9|0|1|2|3|4|5|6|7|8|9|"
        "0|1|2|3|4|5|6|7|8|9|0|1|2|3|4|5|6|7|8|9|0|1|2|3|4|5|6|7|8|9\n"
        "27\n";
    assert_codegen("fstring_many_holes_native");
}

/* gitea #671: a call to a None-returning task used as a NULLABLE value
 * (`return noop(n)` in a `-> Circle` task) emitted `return <void call>`,
 * which did not compile. Legal (a struct / sum slot is nullable, the call's
 * type is None), so it lowers as `(call, <the slot's None>)`: absolute
 * stdout on both backends for a struct, sum, fallible-ok and async return, a
 * typed local, an argument and a struct field, each call run exactly once. */
void
test_codegen_none_call_as_nullable_value(void)
{
    assert_codegen_out("none_call_as_nullable_value",
                       "noop 1\nTrue\nnoop 2\nnone sum\nnoop 3\nTrue\n"
                       "noop 4\nTrue\nnoop 5\nnoop 6\nTrue True\n"
                       "noop 7\nTrue\n");
}

/* gitea #673: #671's None-typed call at the STORE sites it did not reach.
 * `c = noop(n)` on an annotated struct / sum local minted an `int64_t`
 * rebinding (binding_ctype typed it from the value), and a container store
 * (`xs.append`, `xs[i] =`, `m[k] =`, a yield) cast the `void` call to
 * int64 -- C that did not compile. Absolute stdout on both backends, each
 * call run once, in a sync body, an async body, a method and a Domain. */
void
test_codegen_none_call_into_store_sites(void)
{
    assert_codegen_out("none_call_into_store_sites",
                       "3\nnoop 1\nTrue\nnoop 70\n5\nnoop 2\n"
                       "none sum\nnoop 3\n"
                       "noop 4\n2 True True\nnoop 5\n2 True 1\nnoop 6\n"
                       "2 True\nnoop 7\nTrue\nnoop 8\nnoop 9\n2\n"
                       "noop 10\nTrue\nnoop 40\nTrue\nFalse\nnoop 30\n"
                       "noop 31\nnoop 32\n1 2 True True\nnoop 60\n"
                       "noop 61\nnoop 50\nnoop 51\nnoop 52\n"
                       "True 2 True True\n0 3 True True\n");
}

/* gitea #662: `\xHH` in a str / char literal (either case, a third digit
 * an ordinary char, in an f-string and a triple-quoted str) -- the spelling
 * velo_lang_render_str_repr writes for a nested control byte and DEL, so
 * the printed list pasted back as a literal compares equal. Absolute stdout
 * on both backends, natively. */
void
test_codegen_str_hex_escape_round_trip(void)
{
    assert_codegen_out("str_hex_escape_round_trip",
                       "9 True A J J 2\n9 127 0 [\"\\x01\", \"z\"]\n"
                       "[\"a\\x00b\\x1b\\x7fAJJ2\", \"q\\x01\", "
                       "\"t\\tn\\n\"]\nTrue\n{A1} tri ple \\x41\n");
}

/* gitea #496: `\xHH` with HH in 80-ff is the code point U+00HH, encoded as
 * its two-byte UTF-8 sequence (a str stays valid UTF-8, a char is U+00HH, a
 * nested repr prints the character itself and reads back equal); `b"\xff"`
 * stays a byte. Absolute stdout on both backends, natively. */
void
test_codegen_str_hex_escape_code_point(void)
{
    assert_codegen_out("str_hex_escape_code_point",
                       "\xc3\xa9 2 True \xc3\xa9"
                       "A\xc3\xbf 2\n"
                       "255 128 233 True True\n[97, 233, 255]\n"
                       "[\"\xc3\xa9\", \"\\x01\xc3\xbf\"] "
                       "[\"\xc3\xa9\", \"\xc3\xbf\"]\n"
                       "True \xc3\xa9\xc3\xa9"
                       "2 t\xc3\xa9\n"
                       "2 255 b\"\\xff\\x80\"\n");
}

/* gitea #681: a nested str repr writes U+0080-U+00A0 (C1 controls, NBSP) as
 * `\xHH` of the code point and leaves U+00A1 up raw; the pasted-back literal
 * compares equal; the top-level print stays the str's own bytes. Absolute
 * stdout on both backends, natively. */
void
test_codegen_str_repr_c1_nbsp_escaped(void)
{
    assert_codegen_out("str_repr_c1_nbsp_escaped",
                       "[\"\\x80\", \"\\x9f\", \"\\xa0\", \"\xc2\xa1\", "
                       "\"\xc3\xa9\", \"\\x01\", \"a\\xa0b\"]\n"
                       "True 2 [\"\\x85\", \"x\"]\n"
                       "\xc2\xa0|\xc2\xa1\n");
}

/* gitea #674's twin probe: a direct call's struct result compared to None
 * (a dict get, a list pop, a struct-returning task, a bound recv) printed in
 * place beside later arguments. Absolute stdout on both backends, natively. */
void
test_codegen_none_compare_direct_call_results(void)
{
    assert_codegen_out("none_compare_direct_call_results",
                       "False True 1\nFalse True 1.5\nFalse True 0\n"
                       "False True True False\n3 z\n");
}

/* gitea #674, #310: a recv buried in an expression hoists to a binding. */
void
test_codegen_recv_in_print_arg_hoists(void)
{
    assert_codegen_out("recv_in_print_arg_hoists", "False 2.5\n");
}

/* gitea #672 (1) and (2): an expected type reaches a conditional's arms
 * (two variants of a sum, a None / None-typed-call arm, a protocol) and an
 * appended lambda (the list's element type). Each arm lowers through
 * lower_native_expr_to at the conditional's ctype (a struct arm wrapped
 * {tag, obj}). Absolute stdout on both backends, natively. */
void
test_codegen_cond_expected_type_and_append_lambda(void)
{
    assert_codegen_out("cond_expected_type_and_append_lambda",
                       "cex_noop 7\n-1 9 -1\nTrue\n25 4 48\n3 27\n"
                       "dog1\n11 8\n"
                       "cex_noop 8\n1 True\n27\n");
}

/* gitea #672: a METHOD call's argument takes the parameter type as its
 * expected type -- an inferred lambda (plain, capturing, a generic struct's
 * instantiated method) and a conditional of two variants against a sum
 * parameter. Absolute stdout on both backends, natively. */
void
test_codegen_method_arg_expected_type(void)
{
    assert_codegen_out("method_arg_expected_type", "105\n35\n12\n9\n8\n");
}

/* gitea #589: #578's shape NATIVELY -- `return mx.f(n) ! + 1`, a nested `!`
 * on a dotted call whose error union is the IMPORTED module's `A | B`, in a
 * module that declares its own `A` / `B`. #578 fixed the VM (the variants
 * ride the checker's stamp) but the program declined natively, so it had
 * only a VM pin (test_imported_error_union_variants_ignore_local_shadows);
 * this is its both-backends twin, same absolute 746: pick(-1) propagates
 * mx.A(7) -> 7, pick(0) mx.B("zero") -> len 4, pick(5) is 5 + 1 = 6. */
void
test_codegen_nested_tryprop_imported_union(void)
{
    static const char *const kMod =
        "\"\"\"cg589: a fallible task over its own A | B.\"\"\"\n"
        "error struct A:\n"
        "    code: int\n"
        "\n"
        "error struct B:\n"
        "    msg: str\n"
        "\n"
        "task f(n: int) -> int ! A | B:\n"
        "    \"\"\"d\"\"\"\n"
        "    if n < 0:\n"
        "        fail A(7)\n"
        "    if n == 0:\n"
        "        fail B(\"zero\")\n"
        "    return n\n";
    static const char *const kMain =
        "\"\"\"cg589: main declares its own A / B.\"\"\"\n"
        "import cg589_mod\n"
        "\n"
        "error struct A:\n"
        "    code: int\n"
        "\n"
        "error struct B:\n"
        "    code: int\n"
        "\n"
        "task g(n: int) -> int ! cg589_mod.A | cg589_mod.B:\n"
        "    \"\"\"d\"\"\"\n"
        "    return cg589_mod.f(n) ! + 1\n"
        "\n"
        "task pick(n: int) -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    match g(n):\n"
        "        case cg589_mod.A(c):\n"
        "            return c\n"
        "        case cg589_mod.B(m):\n"
        "            return len(m)\n"
        "        case v:\n"
        "            return v\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"Entry.\"\"\"\n"
        "    return pick(-1) * 100 + pick(0) * 10 + pick(5)\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg589", kMod, kMain, &loaded);
    g_cg_expect_set = true;
    g_cg_expect = 746;
    assert_codegen_prog(loaded.merged, "nested_tryprop_imported_union");
    velo_lang_loaded_free(&loaded);
}

/* gitea #600: a call of a protocol method whose SLOT returns None declined
 * natively (call_returns_void had no protocol arm, so the call failed
 * native_expr_ok's value-type gate) -- `m.k.bump()` through a struct field
 * among them. It now lowers through the dispatch helper's void form, which
 * existed but was unexercised. Absolute stdout over two implementors, a
 * field / `self.k` / parameter / async receiver; and the None-receiver fault
 * on the void form. */
void
test_codegen_protocol_void_method(void)
{
    g_cg_expect_out = "7\n44003\n6\n-2999\n";
    assert_codegen("protocol_void_method_through_field");
    assert_codegen("protocol_void_method_none_receiver_faults");
}

/* gitea #279: a FALLIBLE module-dotted spawn target (`-> T ! E`) lowers on
 * both backends too — the ERRUNION arm typecheck.c's VELO_AST_SPAWN case
 * takes (docs/lang/error-model.md's boundary slice) resolves its sig
 * through spawn_dotted_task_sig for a dotted callee, exactly as the
 * bare-IDENT arm resolves through sig_lookup, so the future's element type
 * is `int ! DivError` rather than falling through to a plain (non-fallible)
 * resolution that would then read the wrong type at `await`.
 *
 * The match arms bind a LOCAL (`out = ...`) rather than `return` directly —
 * an escape buried inside a Domain's match arm declines natively today
 * (codegen_gate_domain.c's own "an escape buried inside this statement has no
 * walker arm in a Domain body"), a PRE-EXISTING, #279-unrelated limitation
 * this pin sidesteps rather than exercises (confirmed by hand: the identical
 * shape with a BARE, non-dotted spawn target declines it too). */
void
test_codegen_spawn_dotted_module_fallible(void)
{
    static const char *const kMod =
        "\"\"\"cg279e: a FALLIBLE spawnable task (gitea #279).\"\"\"\n"
        "\n"
        "error struct DivError:\n"
        "    \"\"\"d\"\"\"\n"
        "    msg: str\n"
        "\n"
        "task divide(a: int, b: int) -> int ! DivError:\n"
        "    \"\"\"Fails on divide-by-zero.\"\"\"\n"
        "    if b == 0:\n"
        "        fail DivError(\"boom\")\n"
        "    return a // b\n";
    static const char *const kMain =
        "\"\"\"cg279e: spawns a FALLIBLE module-dotted task.\"\"\"\n"
        "\n"
        "import cg279e_mod\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"spawn cg279e_mod.divide, await its T ! E future.\"\"\"\n"
        "    out: int = -1\n"
        "    with Domain() as d:\n"
        "        f = spawn cg279e_mod.divide(10, 2) inside d\n"
        "        r = await f\n"
        "        match r:\n"
        "            case cg279e_mod.DivError(msg):\n"
        "                out = -1\n"
        "            case v:\n"
        "                out = v\n"
        "    return out\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg279e", kMod, kMain, &loaded);
    g_cg_expect_set = true;
    g_cg_expect = 5; /* 10 // 2, the ok path */
    assert_codegen_prog(loaded.merged, "spawn_dotted_module_fallible");
    velo_lang_loaded_free(&loaded);
}

/* gitea #44 slice 4c: the DERIVED PAIR'S COPY CONVERSIONS, on both backends.
 *
 * Checker desugar once more — two minted tasks whose bodies are a
 * field-by-field call and a return — so the expected backend delta is ZERO and
 * these are parity cases. Absolute values throughout, for the reason the rest
 * of this epic has: a defect in a desugaring is a CHECKER defect, which both
 * backends lower faithfully and identically.
 *
 * The COPY cases are the ones that matter most. A conversion that ALIASED
 * would be slice 4a's hole returning: an invariant proved on one name,
 * invalidated through the other. `mut` is a property of a BINDING, not of a
 * value, so no "the result is immutable" rule could close it — copying is
 * forced, and only a value assertion can show it happened. */
void
test_codegen_invariant_conversions(void)
{
    assert_codegen("invariant_conversion_round_trip");
    assert_codegen("invariant_conversion_refuses_and_names_the_type");
    assert_codegen("invariant_conversion_propagates_with_bang");
    assert_codegen("invariant_conversion_copies_in");
    assert_codegen("invariant_conversion_copies_out");
    assert_codegen("invariant_conversion_shares_by_reference_fields");
    assert_codegen("invariant_conversion_evaluates_its_argument_once");
    assert_codegen("invariant_conversion_field_construction_wins");
    assert_codegen("invariant_conversion_field_construction_wins_out");
    /* A BASE SHARED BY TWO DERIVATIONS. Each pair costs THREE constructor-table
     * entries against ONE declaration, so a table sized one-per-declaration
     * overflowed here: an assert abort in Debug, a heap-buffer-overflow WRITE
     * under NDEBUG. */
    assert_codegen("invariant_conversion_two_derivations_of_one_base");
    /* ...and the precedence rule keyed on the ADMITTED ARITY RANGE, which a
     * trailing DEFAULTED field separates from the field count. Keyed on
     * `nf == 1` the conversion hijacked a legal one-argument field
     * construction: silently 3 instead of 107 in one direction, and a
     * compiling program turned into a type error in the other. */
    assert_codegen(
        "invariant_conversion_default_field_keeps_field_construction");
    assert_codegen(
        "invariant_conversion_default_field_keeps_field_construction_out");

    /*   Base -> X -> Base, span 4 plus the base's 1 + 5   -> 10
     *   Base(9, 3) refused: len("X") + 1700               -> 1701
     *   span(1,5) = 4, span(9,…) propagates and adds 1    -> 5
     *   break the BASE after converting; an alias gives 99 -> 1
     *   break the produced Base; an alias gives 99 + 99   -> 100
     *   n copied (1), xs SHARED so len is 2               -> 3
     *   the argument evaluated once, then x.hi            -> 5
     *   a tie goes to FIELD construction, both directions -> 7, 7 */
    TEST_ASSERT_EQUAL_INT64(
        10, refine_case_vm_result("invariant_conversion_round_trip"));
    TEST_ASSERT_EQUAL_INT64(
        1701, refine_case_vm_result(
                  "invariant_conversion_refuses_and_names_the_type"));
    TEST_ASSERT_EQUAL_INT64(
        5, refine_case_vm_result("invariant_conversion_propagates_with_bang"));
    TEST_ASSERT_EQUAL_INT64(
        1, refine_case_vm_result("invariant_conversion_copies_in"));
    TEST_ASSERT_EQUAL_INT64(
        100, refine_case_vm_result("invariant_conversion_copies_out"));
    TEST_ASSERT_EQUAL_INT64(
        3, refine_case_vm_result(
               "invariant_conversion_shares_by_reference_fields"));
    TEST_ASSERT_EQUAL_INT64(
        5, refine_case_vm_result(
               "invariant_conversion_evaluates_its_argument_once"));
    TEST_ASSERT_EQUAL_INT64(
        7,
        refine_case_vm_result("invariant_conversion_field_construction_wins"));
    TEST_ASSERT_EQUAL_INT64(
        7, refine_case_vm_result(
               "invariant_conversion_field_construction_wins_out"));
    /*   X admits (1,5), Y refuses it, Y admits (9,3) and converts back
     *                                              -> 5 + 100 + 12 = 117
     *   a defaulted trailing field keeps field construction, both ways -> 107
     */
    TEST_ASSERT_EQUAL_INT64(
        117, refine_case_vm_result(
                 "invariant_conversion_two_derivations_of_one_base"));
    TEST_ASSERT_EQUAL_INT64(
        107,
        refine_case_vm_result(
            "invariant_conversion_default_field_keeps_field_construction"));
    TEST_ASSERT_EQUAL_INT64(
        107,
        refine_case_vm_result(
            "invariant_conversion_default_field_keeps_field_construction_out"));
}

/* ONE CONSTRUCTOR PER INVARIANT STRUCT, and NONE when every construction is
 * decided at compile time (gitea #44 slice 4b). The C is where both are
 * visible.
 *
 * The SECOND half is where the teeth are, and it is this family's own: a
 * program whose only construction FOLDS calls no constructor, so the mint —
 * and the ambient `RefineError` its return type dragged into Pass 1 — must be
 * pruned again. `invariant_literal_true_stays_raw` compiles and runs above,
 * which proves the fold happened; this proves it left nothing behind. Planted
 * both ways: with the fold disabled the case stops compiling, and with
 * drop_unused_refine_ctors' unlink neutered this assertion fires by name.
 *
 * The FIRST half is a shape pin rather than a defect pin, and the measurement
 * is worth recording because it is not what the refinement twin's comment
 * would lead you to expect. Minting per SITE does not reach the output at all
 * here: both mints land in the table, only the one a call site resolved to is
 * marked used, and drop_unused_refine_ctors unlinks the other — planted, and
 * the C still held exactly one definition. What a per-site mint really costs
 * is caught one layer up, by the ONE-COPY name helper: giving the role a
 * per-site counter makes the mint and the rewrite disagree and trips
 * check_invariant_ctor_call's assert (planted, and it aborts). So this
 * assertion holds the emitted SHAPE — one prototype, one definition — and the
 * assert holds the naming. */
void
test_codegen_invariant_mints_one_constructor(void)
{
    char *src = velo_case("codegen", "invariant_two_construction_sites_run");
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
    static const char sym[] = "velo_user_Range___I___new0(velo_arena_t";
    int n = 0;
    for (const char *p = text; (p = strstr(p, sym)) != NULL; p += 1) {
        n++;
    }
    TEST_ASSERT_EQUAL_INT_MESSAGE(2, n,
                                  "one prototype and one definition of the "
                                  "minted invariant constructor");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);

    src = velo_case("codegen", "invariant_literal_true_stays_raw");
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
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "___I___new"),
                             "a program whose constructions all fold must not "
                             "emit a checked constructor");
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "RefineError"),
                             "...nor the ambient error struct its return type "
                             "would have dragged in");
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* CHECKING ONE AST TWICE MUST EMIT THE SAME C (gitea #44 slice 2).
 *
 * The check's entry points are self-sufficient by contract, so one AST really
 * is checked twice — assert_codegen above does exactly that, running
 * velo_lang_codegen_c and then velo_lang_run_vm on the same `prog`. A
 * refinement pattern's predicate is SPLICED onto its arm's guard by the check,
 * so without the idempotency bit the second check conjoins it again and the
 * arm becomes `p > 0 and (p > 0 and …)`.
 *
 * NOTHING ABOVE CAN SEE THAT. A predicate is a call-free constant expression,
 * so evaluating it twice gives the same answer — every parity case still
 * passes, the program still prints the right number, and the tree quietly
 * grows by one conjunction per check. Only the emitted TEXT differs, which is
 * why this pin diffs the C instead of the output.
 *
 * Teeth: drop `pat->flag` from splice_refine_guard's condition and the second
 * emission gains a `&& ((p > 0))`, failing here and nowhere else. */
void
test_codegen_refine_pattern_check_is_idempotent(void)
{
    char *src = velo_case("codegen", "refine_pat_runs_the_predicate");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    static char first[400000];
    static char second[400000];
    emit_c_text(prog, first, sizeof first);
    emit_c_text(prog, second, sizeof second);
    /* The guard is really in there — a pin that compared two empty buffers
     * would pass while proving nothing. */
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(first, "p > ((int64_t)0)"),
                                 "the spliced predicate should be emitted");
    TEST_ASSERT_EQUAL_STRING(first, second);

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* SPLICING THE MUTATION CHECK TWICE MUST EMIT THE SAME C (gitea #44
 * slice 4b-2).
 *
 * The same AST really is checked twice — assert_codegen runs
 * velo_lang_codegen_c and then velo_lang_run_vm on one `prog` — and
 * monomorphization CLONES bodies on top of that, so a second splice is the
 * ordinary case, not an exotic one.
 *
 * NOTHING ELSE CAN SEE IT, which is why this pin exists at all and diffs the
 * TEXT rather than the answer. A predicate is a call-free constant expression,
 * so testing it twice gives the same result: every parity case still passes,
 * every program still prints the right number, assert_check_is_idempotent
 * still compares equal RETURN CODES — and the body quietly grows by one `if`
 * per check. MEASURED: with the dedupe removed, this is the only test in the
 * suite that fails.
 *
 * The `strstr` is the has-teeth half: a pin comparing two empty buffers would
 * pass while proving nothing, and one comparing two buffers with no check in
 * them would too. */
void
test_codegen_invariant_check_is_idempotent(void)
{
    char *src = velo_case("codegen", "invariant_mutation_keeps_the_invariant");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));

    static char first[400000];
    static char second[400000];
    emit_c_text(prog, first, sizeof first);
    emit_c_text(prog, second, sizeof second);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(first, "VELO_ERROR_REFINE"),
                                 "the spliced check should be emitted");
    TEST_ASSERT_EQUAL_STRING(first, second);

    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* The two backends must agree about a program whose `@if` sits in a body with
 * an UNANNOTATED return and a forward reference — the case where the
 * provisional inference pass is tempted to fold on types it does not have yet.
 * A guessed walk there retypes the task (inference's join only widens), and the
 * VM and the C backend then disagree about the same source. Only a differential
 * case that COMPILES AND RUNS the generated C can catch that. */
void
test_codegen_meta_inference_order(void)
{
    assert_codegen("meta_if_inference_order");
}

/* MONOMORPHIZATION: a generic body is checked once PER INSTANTIATION, so
 * `@typeof(x)` inside it is the type this instantiation binds, and each clone
 * folds its own `@if`. One source task becomes two C functions, each holding
 * only its live arm — and neither arm type-checks for the other's type, so the
 * program compiles at all only because the dead one is never checked.
 *
 * Only a differential case can pin this: it compiles and RUNS the generated C
 * and diffs it against the VM, so both backends must agree about a program
 * neither could express before. */
void
test_codegen_generic_specialisation(void)
{
    assert_codegen("generic_specialisation");
}

/* `@has_field` — the field-directed twin of generic_specialisation: each clone
 * keeps only the arm its own fields select (`x.name` never appears in the
 * field-less clone's C — it would not even check), and the value-position form
 * is a plain bool literal in the emitted C. */
void
test_codegen_has_field_specialisation(void)
{
    assert_codegen("has_field_specialisation");
}

/* `@has_method` capability dispatch and the `@has_field`-guarded
 * `@field_type` pattern (compile-time 'and' short-circuits), per clone: each
 * instantiation's emitted C holds only its live arm. */
void
test_codegen_introspection_specialisation(void)
{
    assert_codegen("introspection_specialisation");
}

/* `@for f in @fields(T):` — compile-time unrolling. `@field(p, f)` reads fold
 * to plain member accesses, so the `@for` leaves ordinary statements the C
 * backend already lowers; VM and native stdout+result must agree. */
void
test_codegen_for_field_reflection(void)
{
    assert_codegen("for_field_reflection");
}

/* THE flagship: a generic `@for` with a nested per-field `@if`. Each
 * instantiation unrolls its own field count and folds its own arms,
 * monomorphized to tag-free native C — the differential run proves both clones
 * match the VM. */
void
test_codegen_for_generic_reflection(void)
{
    assert_codegen("for_generic_reflection");
}

/* `@derive[str]` synthesizes a `__str__` — an ordinary method both backends
 * already lower and dispatch `print`/`str` to. The parity run proves the "no
 * backend change" claim: the generated C's `velo_user_Point___str__` renders
 * exactly what the VM does. */
void
test_codegen_derive_str(void)
{
    assert_codegen("derive_str");
}

/* The synthesized `__str__` monomorphized: two instantiations of a generic
 * derived struct each render through their own clone, identically on both
 * backends. */
void
test_codegen_derive_str_generic(void)
{
    assert_codegen("derive_str_generic");
}

/* `@derive[eq]` + the `__eq__` dunder: `==` / `!=` are rewritten to a real
 * `velo_user_Point___eq__` call (no pointer compare), so the printed bools and
 * the result match the VM — the "no backend change" claim for structural eq. */
void
test_codegen_derive_eq(void)
{
    assert_codegen("derive_eq");
}

/* The hash() builtin over every hashable scalar/str kind + a struct's own
 * __hash__ folding hash(self.f); the shared int_ops.h mix makes every printed
 * hash identical on both backends. */
void
test_codegen_hash_builtin(void)
{
    assert_codegen("hash_builtin");
}

/* @derive[eq, hash]: the synthesized structural __hash__ folds hash(self.f)
 * over the fields; equal structs hash equal on both backends. */
void
test_codegen_derive_hash(void)
{
    assert_codegen("derive_hash");
}

/* Native set[Struct]: value-dedup via the struct's generated __eq__ (literal /
 * in / add / remove / comprehension / render / iter). assert_codegen runs the
 * generated C and diffs vs the VM. */
void
test_codegen_struct_set_native(void)
{
    assert_codegen("struct_set_native");
}

/* gitea #89: Set[Struct] as a STRUCT FIELD (not just a local/param), where
 * the element struct's __eq__/__hash__ come from @derive — check_struct_
 * fields' field-typing now agrees with Pass 2's local/param typing about
 * whether the struct is hashable. */
void
test_codegen_derive_set_struct_field(void)
{
    assert_codegen("derive_set_struct_field_native");
}

/* A struct set crossing the await boundary: deep-copied into the owner's arena
 * via the element struct's copy worker; the value dedup survives. */
/* int64 arithmetic wraps on overflow; VM (int_ops helpers) and native (raw
 * operator under -fwrapv) agree on the wrapped value. */
void
test_codegen_int_overflow_wraps(void)
{
    assert_codegen("int_overflow_wraps");
}

/* gitea #440: duration/float range edges compute the same on both backends. */
void
test_codegen_literal_range_edges(void)
{
    assert_codegen_in_group("parity", "literal_range_edges");
}

void
test_codegen_literal_long_float(void)
{
    assert_codegen_in_group("parity", "literal_long_float");
}

void
test_codegen_struct_set_await(void)
{
    assert_codegen("struct_set_await");
}

/* A struct set crossing the SPAWN-ARG boundary: copied-on-write into the
 * spawned child's arena via the same element copy worker; dedup preserved. */
void
test_codegen_struct_set_spawn_arg(void)
{
    assert_codegen("struct_set_spawn_arg");
}

/* Awaiting into an ASSIGN target (`r = await h`) lowers natively, like the LET
 * form: the gate reads the awaited local's type from the target IDENT. */
void
test_codegen_await_into_assign(void)
{
    assert_codegen("await_into_assign");
}

/* The structural `__eq__` monomorphized across two instantiations. */
void
test_codegen_derive_eq_generic(void)
{
    assert_codegen("derive_eq_generic");
}

/* A generic struct's derived `__hash__` is built per use (gitea #1836). */
void
test_codegen_derive_hash_generic_per_use(void)
{
    assert_codegen("derive_hash_generic_per_use");
}

/* A hand-written `__hash__` on a generic struct is never pruned. */
void
test_codegen_derive_hash_generic_hand_written(void)
{
    assert_codegen("derive_hash_generic_hand_written");
}

/* None-safety: a recursive `@derive[eq]` struct compared through its None
 * terminator must not fault on either backend — the dispatch guards the None
 * receiver, so VM and native C agree. */
void
test_codegen_derive_eq_none(void)
{
    assert_codegen("derive_eq_none");
}

/* gitea #560 S5: the derived dunders are ONE shared routine over the layout
 * (velo/lang/cgstruct.h) on both backends -- every field kind the derives
 * admit, nested derived / hand-written / dunder-less struct fields, both enum
 * forms, -0.0/NaN/inf floats, None fields, a sum field, five generic
 * instantiations and a struct-keyed set + dict, VM against native C. */
void
test_codegen_derive_shared_every_kind(void)
{
    assert_codegen_out(
        "derive_shared_every_kind",
        "Every(1, -0, True, Color.RED, B, s, #Plain, Inner(2), H3, None)\n"
        "True\n"
        "False\n"
        "False\n"
        "False\n"
        "False\n"
        "False\n"
        "False\n"
        "False\n"
        "Every(1, nan, True, Color.RED, B, s, #Plain, Inner(2), H3, None)\n"
        "False\n"
        "Every(1, inf, False, Color.GREEN, A, , #Plain, None, None, Inner(0))\n"
        "True\n"
        "True True False False\n"
        "True False\n");
}

/* The keyed-container + generic half of the same slice, pinned absolutely
 * (the hashes are the values under the harness's fixed VELO_HASH_SEED=0; the
 * recorded FAST value is test_lang_cgstruct's). */
void
test_codegen_derive_shared_keyed_generic(void)
{
    assert_codegen_out(
        "derive_shared_keyed_generic",
        "3652234199310541066 -3436552796890868654 4881679008078512851\n"
        "True True False False\n"
        "3 True False\n"
        "2 20 30\n"
        "Box(7) Box(hi) Box(A) Box(Inner(5)) Box(H6)\n"
        "True True True True True\n"
        "False False False False False\n"
        "6485020247697476903 -2412200230920393217 6069427604891279988 "
        "2424498982201236964\n"
        "True True True True\n");
}

/* A generic's derived __eq__ at a container instantiation is NOT carried by
 * the shared routine: both backends keep the synthesized method (review
 * plant: the routine answered False). */
void
test_codegen_derive_shared_uncarried_container(void)
{
    assert_codegen_out("derive_shared_uncarried_container",
                       "True False\nTrue False\nTrue False\nTrue False\n"
                       "True False\n");
}

/* A float constructor argument hoisted into a sequencing temp keeps its type
 * (it was declared `int64_t` from the annotation node's missing rtype and
 * truncated natively). */
void
test_codegen_struct_ctor_float_arg_sequenced(void)
{
    assert_codegen("struct_ctor_float_arg_sequenced");
}

/* A native (transparent) `@extern` struct works velo-side on both backends: it
 * is an ordinary struct with int-typed fields (the fixed-width C layout only
 * matters at a foreign-call boundary, a later slice), so construct + field
 * read/write + the result match between the VM and native C. */
void
test_codegen_extern_native_struct(void)
{
    assert_codegen("extern_native_struct");
}

/* A heterogeneous tuple may hold a STRUCT position. It could not before: the
 * CT_TUPLE shape was minted only for scalar/enum/str positions, so a tuple with
 * a struct in it stayed boxed and declined the enclosing task, while the VM ran
 * it. A struct position is an arena pointer like the str beside it, so the four
 * SYNC axes (task return, sync param, struct field, method return) needed only
 * the type widening — no emitter arm. */
void
test_codegen_tuple_holds_struct(void)
{
    assert_codegen("tuple_holds_struct");
}

/* Two tuple shapes through ONE generic mint two specializations. They shared a
 * placeholder mangle token before, so one `velo_user_Box` was emitted for two
 * representations and the C did not compile — a bug that predates the
 * struct-position widening and reproduces with scalar positions alone, which
 * is why this case carries both. */
void
test_codegen_tuple_generic_arg_shapes(void)
{
    assert_codegen("tuple_generic_arg_shapes");
}

/* The same axis with STRUCT positions: needs the widening AND the per-shape
 * mangling. Kept apart from the scalar case above so each has its own honest
 * teeth — this one declines at HEAD, that one emits C that will not compile. */
void
test_codegen_tuple_generic_arg_struct_shapes(void)
{
    assert_codegen("tuple_generic_arg_struct_shapes");
}

/* …and `match`'s sequence pattern binds a struct position at its own type. */
void
test_codegen_tuple_struct_match(void)
{
    assert_codegen("tuple_struct_match");
}

/* An opaque `@extern` handle is a struct, so it rides the same widening — and
 * `Tuple[int, Handle]` is the shape a foreign call that yields a status AND a
 * handle needs (sqlite3_open_v2). FFI-gated: the oracle is the VM. */
void
test_codegen_tuple_holds_extern_handle(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen("tuple_holds_extern_handle");
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C runtime");
#endif
}

/* An opaque `@extern` handle as a STRUCT FIELD (gitea #560 S1): the VM's
 * Debug field-store check reads the field as a cell, not a struct (it aborted
 * on the EXTERN tag before). FFI-gated: the oracle is the VM. */
void
test_codegen_struct_holds_extern_handle(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen("struct_holds_extern_handle");
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C runtime");
#endif
}

/* A user task may SHADOW a builtin, and both backends must agree it did. The VM
 * always resolved it that way (`ushadow`); this backend matched on the NAME
 * alone, over a dozen names the language does not reserve.
 *
 * NOT an over-decline, which is how this was first written up. The
 * `_diverged` case below answered 3 natively and 13 on the VM before the fix —
 * one program, two answers, no error from either. The first case's shadows have
 * argument shapes the builtin arms reject, so those merely declined; that
 * difference is why the harmless probes came first and the real class was
 * nearly filed as safe. */
void
test_codegen_user_task_shadows_builtin(void)
{
    assert_codegen("user_task_shadows_builtin");
    assert_codegen("user_task_shadows_builtin_same_arity");
    /* Writes its own fixture into the CWD (build/tests/unit under ctest), the
     * velo_path_case.tmp convention. */
    assert_codegen("user_task_shadows_builtin_diverged");
    (void)remove("velo_shadow_case.tmp");
    assert_codegen("user_task_shadows_fallible_builtin");
}

/* …but a name with a METHOD form is not shadowable: `s.upper()` is rewritten to
 * `upper(s)` and is definitively the string method. It is selected by the
 * recorded CALL KIND, not by name, which is why the shadow rule never sees it —
 * and this case is what would notice if that ever stopped being true. */
void
test_codegen_user_task_does_not_shadow_method(void)
{
    assert_codegen("user_task_does_not_shadow_method");
}

/* gitea #192: the SAME shadowing question as test_codegen_user_task_shadows_
 * builtin above, but for a LOCAL/param/global holding a function VALUE
 * instead of a declared task. `chan_call_named`'s (and, identically,
 * `call_is_unshadowed`'s and `socket_call_named`'s) guard used to recognise
 * only the declared-task shadow; a same-named function value matched by bare
 * name regardless of what it resolved to and over-declined — measured EMIT
 * DECLINED (exit 3) via tools/parity.sh for every one of these before the
 * fix. assert_codegen_value (not plain assert_codegen) on every case: a
 * decline is what this residue produced, but the fix must also be checked
 * against the RIGHT number, not merely "native compiles and agrees with the
 * VM" — the same reasoning assert_codegen_value's own doc comment gives for
 * a shared-wrong-answer class. */
void
test_codegen_local_func_value_shadows_builtin(void)
{
    assert_codegen_value("native_local_func_value_named_send_with_real_chan",
                         13);
    assert_codegen_value("native_local_func_value_named_recv", 9);
    assert_codegen_value("native_local_func_value_named_chan_ctor", 11);
    assert_codegen_value("native_local_func_value_named_close", 13);
    assert_codegen_value("native_local_func_value_named_print", 4);
    assert_codegen_value("native_local_func_value_named_set_priority", 6);
    assert_codegen_value("native_local_func_value_named_open", 8);
    assert_codegen_value("native_local_func_value_named_listen", 5001);
    assert_codegen_value("native_local_func_value_named_accept", 11);
}

/* gitea #726: a user STRUCT named like a builtin special form is a
 * constructor on both backends. Declared (set_priority / print / open) and
 * ALIASED across a module (`from m import Pair as set_priority`); the
 * print / open / close / sock_port pins are over-decline pins (they
 * declined before the fix); set_priority is the DIVERGENCE: re-banding changes
 * no output, so the pin is that the emitted C never names
 * velo_task_set_priority. */
void
test_codegen_struct_ctor_named_like_a_builtin(void)
{
    assert_codegen_out("native_struct_named_set_priority_is_a_ctor", "1\n");
    {
        char *src =
            velo_case("codegen", "native_struct_named_set_priority_is_a_ctor");
        TEST_ASSERT_NOT_NULL(src);
        char *c = emit_program_text(src);
        TEST_ASSERT_NULL(strstr(c, "velo_task_set_priority"));
        free(c);
        free(src);
    }
    /* gitea #731: in a plain-function helper / a generator the name is no
     * longer taken for the builtin (over-decline pins). */
    assert_codegen_value("native_struct_named_set_priority_in_plain_fn", 7);
    assert_codegen_value("native_struct_named_set_priority_in_generator", 6);
    assert_codegen_value("native_user_task_named_set_priority_in_plain_fn", 7);
    assert_codegen_value("native_struct_named_print_is_a_ctor", 4);
    assert_codegen_value("native_struct_named_open_is_a_ctor", 7);
    assert_codegen_value("native_struct_named_close_is_a_ctor", 9);
    assert_codegen_value("native_struct_named_sock_port_is_a_ctor", 6);
    static const char *const kMod = "\"\"\"spm_mod\"\"\"\n"
                                    "\n"
                                    "struct Pair:\n"
                                    "    \"\"\"s\"\"\"\n"
                                    "    a: int\n";
    static const char *const kMain =
        "\"\"\"spm_main\"\"\"\n"
        "\n"
        "from spm_mod import Pair as set_priority\n"
        "\n"
        "task main():\n"
        "    \"\"\"d\"\"\"\n"
        "    set_priority(3)\n"
        "    print(1)\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("spm", kMod, kMain, &loaded);
    g_cg_expect_out = "1\n";
    assert_codegen_prog(loaded.merged, "struct_alias_named_set_priority");
    char *cbuf = malloc(1u << 20);
    TEST_ASSERT_NOT_NULL(cbuf);
    emit_c_text(loaded.merged, cbuf, 1u << 20);
    TEST_ASSERT_NULL(strstr(cbuf, "velo_task_set_priority"));
    free(cbuf);
    velo_lang_loaded_free(&loaded);
}

/* gitea #688: the documented spelling for an `@extern` as a function value:
 * wrap it in a task and take THAT as the value (the bare `@extern` is a
 * checker error). FFI-gated like its neighbour. */
void
test_codegen_extern_wrapper_task_as_value(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen_value("extern_wrapper_task_as_value", 12);
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C runtime");
#endif
}

/* gitea #315: the SAME shadowing question, but for a LOCAL closure shadowing
 * a plain (non-builtin, non-park) `@extern` task — CALLED, not merely
 * passed as a value. See the case's own doc comment in codegen.velo for the
 * measured failure this pins (an undeclared-identifier native compile
 * error, not a decline).
 *
 * FFI-gated like every other `@extern` cross-backend pin here: the VM
 * oracle reaches the C runtime's `abs` through libffi. */
void
test_codegen_extern_shadowed_by_local_closure_call(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen_value("extern_shadowed_by_local_closure_call", 995);
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C runtime");
#endif
}

/* gitea #316: reflection's base task name now resolves through the
 * checker's resolved_decl stamp (the #315 pattern extended to this ATTR
 * shape) instead of codegen's own find_task_by_name re-scan. See the
 * case's own doc comment in codegen.velo. */
void
test_codegen_reflection_uses_resolved_decl_stamp(void)
{
    assert_codegen_value("reflection_uses_resolved_decl_stamp", 60);
}

/* gitea #345: see the case's own doc comment in codegen.velo. Pins the
 * fixed VALUE (not just that it compiles) over both operators, both `==`/
 * `!=` operand orders, and a constant-foldable (not just bare-literal)
 * operand, so a regression that FOLDED one of these comparisons away
 * instead of merely failing to compile would still be caught. */
void
test_codegen_bitcmp_literal_sweep(void)
{
    assert_codegen_value("native_bitcmp_literal_sweep", 9);
}

/* gitea #346: see the case's own doc comment in codegen.velo. Pins the
 * fixed VALUE over all six comparison operators, a structurally-duplicated
 * `(x & y)` pair, bool/enum self-comparison, and a NaN float
 * self-comparison that must NOT be folded. The case imports `math` (for
 * `math.nan`), so it needs the LOADED path — unlike assert_codegen_value,
 * assert_codegen_loaded_pure_value resolves the import through the real
 * loader instead of lexing/parsing the case in isolation (same as every
 * other importing pin here). */
void
test_codegen_selfcmp_sweep(void)
{
    assert_codegen_loaded_pure_value("native_selfcmp_sweep", 10111101001LL);
}

/* gitea #573: see the case's own doc comment in
 * tests/lang_cases/codegen/16_bare_eval_discard.velo. Commuted
 * self-comparisons over ^ & | + * (and a nested one) compile natively and
 * keep their VALUE; the non-commutative `-` control stays a real runtime
 * comparison. */
void
test_codegen_selfcmp_commuted(void)
{
    assert_codegen_value("native_selfcmp_commuted", 111111);
}

/* gitea #368: a struct self-comparison (with and without `__eq__`) compiles
 * natively through velo_cgptrcmp_opaque and keeps its VALUE. */
void
test_codegen_struct_selfcmp(void)
{
    assert_codegen_loaded_pure_value("native_struct_selfcmp", 110101);
}

/* gitea #347: see the case's own doc comment in codegen.velo. Pins the
 * fixed VALUE over the issue's two literal shapes plus a negative-literal,
 * a hex-literal and a variable operand, so a regression that instead
 * FOLDED or mis-wrapped one of these would still be caught. */
void
test_codegen_xor_literal_sweep(void)
{
    assert_codegen_value("native_xor_literal_sweep", 10089120);
}

/* gitea #417: integer literals are 64-bit in emitted C. The issue's literal
 * product (a -Werror=overflow compile failure before the fix), the other
 * foldable 32-bit-overflow shapes (same class), and the non-foldable shapes
 * that compiled and SILENTLY WRAPPED. Absolute values, so a fix that made
 * both backends wrong in the same way would still fail. See the cases' own
 * doc comments in codegen.velo. */
void
test_codegen_int_literal_product(void)
{
    assert_codegen_value("native_int_literal_product", 9999900000LL);
}

void
test_codegen_int_literal_fold_sweep(void)
{
    assert_codegen_value("native_int_literal_fold_sweep", 1108101567006LL);
}

void
test_codegen_int_literal_no_wrap(void)
{
    assert_codegen_value("native_int_literal_no_wrap", 9994195067296LL);
}

void
test_codegen_chan_cap_literal_base(void)
{
    assert_codegen_value("native_chan_cap_literal_base", 42);
}

/* An opaque `@extern` handle agrees between the VM and native C when `name=` is
 * spelled as an EXPLICIT pointer type. The pre-existing handle coverage
 * (test_codegen_extern_runs) wrote its own fixture header with a pointer
 * TYPEDEF, so it could not see that requirement — and it has no VM oracle, so
 * it pinned one backend. This is the first cross-backend handle pin, over the
 * shape a real binding writes.
 *
 * FFI-gated: the ORACLE is the VM, which reaches `lib="c"` through libffi. */
void
test_codegen_extern_handle_pointer(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen("extern_handle_pointer");
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C runtime");
#endif
}

/* Native-path differential cases added alongside the C-backend milestones
 * (logical ops, structs, native return-type inference, checked division, CALL
 * name-category shadowing, and the native power/bitwise/shift ops). */
void
test_codegen_logical_bool_value(void)
{
    assert_codegen("logical_bool_value");
}
void
test_codegen_struct_eq_alias(void)
{
    assert_codegen("struct_eq_alias");
}
void
test_codegen_struct_eq_distinct(void)
{
    assert_codegen("struct_eq_distinct");
}
void
test_codegen_struct_ne_distinct(void)
{
    assert_codegen("struct_ne_distinct");
}
/* gitea #1436: each operand of an `__eq__` dispatch runs once, in order. */
void
test_codegen_struct_eq_dunder_operands_once(void)
{
    assert_codegen("struct_eq_dunder_operands_once");
}
void
test_codegen_native_inferred_bool_return(void)
{
    assert_codegen("native_inferred_bool_return");
}
void
test_codegen_native_short_circuit_div(void)
{
    assert_codegen("native_short_circuit_div");
}
void
test_codegen_native_div_by_zero(void)
{
    assert_codegen("native_div_by_zero");
}
void
test_codegen_native_true_div_float(void)
{
    assert_codegen("native_true_div_float");
}
void
test_codegen_native_int_floordiv(void)
{
    assert_codegen("native_int_floordiv");
}
void
test_codegen_native_mod_floor(void)
{
    assert_codegen("native_mod_floor");
}
void
test_codegen_native_shadowed_builtin(void)
{
    assert_codegen("native_shadowed_builtin");
}
void
test_codegen_native_string_concat_len(void)
{
    assert_codegen("native_string_concat_len");
}
void
test_codegen_native_string_equality(void)
{
    assert_codegen("native_string_equality");
}
void
test_codegen_native_string_escapes(void)
{
    assert_codegen("native_string_escapes");
}
void
test_codegen_native_string_index(void)
{
    assert_codegen("native_string_index");
}
void
test_codegen_native_string_index_oob_faults(void)
{
    assert_codegen("native_string_index_oob_faults");
}
void
test_codegen_native_slicing(void)
{
    /* `s[a:b]` -> velo_cgstr_slice, `xs[a:b]` -> velo_cglist_i64_slice: a fresh
     * arena string / int list over the clamped range (Python semantics, never
     * faults). Shares velo_lang_slice_bounds with the VM; assert_codegen diffs
     * the compiled C against the VM. 11111111111111. */
    assert_codegen("native_slicing");
    assert_case_vm_int("native_slicing", 11111111111111LL);
}
void
test_codegen_native_slicing_step(void)
{
    /* A third `:step` segment (gitea #65 slice 1) -> velo_cgstr_slice_step /
     * velo_cglist_i64_slice_step: xs[::2], the negative-step reversal
     * xs[::-1], explicit bounds with a positive/negative step, the same over
     * a string (including EXPLICIT bounds and a step together), an empty
     * result, and a step larger than the range. Shares the extended
     * velo_lang_slice_bounds/_count with the VM. 111111111. */
    assert_codegen("native_slicing_step");
    assert_case_vm_int("native_slicing_step", 111111111LL);
    /* A DYNAMIC (non-literal) zero step faults natively too on a LIST,
     * matching the VM and range()'s own zero-step check — both sides answer
     * "E". */
    assert_codegen("native_slicing_step_zero_faults");
    /* The STRING twin: velo_cgstr_slice_step's zero-step arm is a SEPARATE
     * early return from the list one, so it needs its own pin. */
    assert_codegen("native_slicing_step_zero_faults_str");
}
void
test_codegen_native_dict_views(void)
{
    /* d.keys()/d.values() build a fresh native list in insertion order and
     * d.get(k, default) reads the value-or-default slot (velo_cgdict_*_get_or)
     * — over str- and int-keyed, int- and str-valued dicts. assert_codegen
     * diffs the compiled C against the VM. 21119011. */
    assert_codegen("native_dict_views");
    assert_case_vm_int("native_dict_views", 21119011);
}
void
test_codegen_native_dict_order_adversarial(void)
{
    /* ITER-1 ratification (gitea #69): dict iteration walks entries[] in
     * INSERTION order on both backends, pinned with keys inserted in an
     * order that is neither ascending nor descending (so a regression to
     * sorted order, or to the hash index's bucket order, diverges) — over a
     * str-keyed and an int-keyed dict, each with an overwrite of an existing
     * key that must not move it, and over both the plain `for k in d` and
     * the multi-target `for k, v in d` forms (BOTH dicts get a symmetric
     * kv checksum). assert_codegen diffs the printed key/value transcript
     * against the VM (catches a native/VM DIVERGENCE); assert_case_vm_int's
     * 564587562 is a POSITION-WEIGHTED checksum computed INSIDE the loop
     * under test (NOT via d.keys()/d.values(), a separate codegen path that
     * a scratch-copy teeth-check proved does not see a for-loop-only order
     * regression — see the case's own comment), so it catches BOTH backends
     * regressing to the SAME wrong order. 564587562. */
    assert_codegen("native_dict_order_adversarial");
    assert_case_vm_int("native_dict_order_adversarial", 564587562);
}
void
test_codegen_native_set_order_adversarial(void)
{
    /* ITER-1 ratification (gitea #70): set iteration walks elems[] in
     * INSERTION order on both backends, over Set[str] and Set[int] each
     * added out of sorted order; removing a MIDDLE element compacts
     * (memmove) rather than tombstoning, so the survivors keep their
     * relative insertion order — the dict/set deletion-semantics census
     * (docs/iterators.md). assert_codegen diffs the printed transcript
     * against the VM (catches a native/VM DIVERGENCE); assert_case_vm_int's
     * 137690797 is a POSITION-WEIGHTED checksum (a set has no `[i]`
     * accessor, unlike dict.keys()) that an order permutation changes
     * (catches BOTH backends regressing to the SAME wrong order). 137690797.
     */
    assert_codegen("native_set_order_adversarial");
    assert_case_vm_int("native_set_order_adversarial", 137690797);
}
void
test_codegen_native_str_foreach_nonascii(void)
{
    /* ITER-1 ratification (gitea #71): `for c in s` yields a 1-BYTE str per
     * step (the ratified contract — "1-char str", where char means one byte,
     * not a decoded codepoint) — pinned over "héllo😀" (10 bytes: 1+2+1+1+1+4),
     * a mid-sequence continuation byte included, byte for byte identical on
     * both backends (the cp1252 lesson: a raw stdout diff, not a rendering
     * check). assert_codegen diffs the printed byte sequence against the VM;
     * assert_case_vm_int's 10 counts STEPS, not Σ len(c) — a length sum is
     * 10 either way (byte-wise or codepoint-wise, UTF-8 re-encoded), so it
     * cannot tell 10 byte-wise steps apart from 6 codepoint-wise ones. A
     * scratch-copy teeth-check (planting codepoint-wise VM iteration) found
     * exactly this hole in an earlier Σ len(c) draft and it is fixed here. */
    assert_codegen("native_str_foreach_nonascii");
    assert_case_vm_int("native_str_foreach_nonascii", 10);
}
void
test_codegen_native_str_method_shadowed(void)
{
    /* A user `task upper` must not hijack `s.upper()`: the method resolves to
     * the native (both backends), the free `upper(5)` to the task. If the VM's
     * name+shadow dispatch and the C backend's aux dispatch disagreed, this
     * would diverge. len("HI") + 5*10 = 2 + 50 = 52. */
    assert_codegen("native_str_method_shadowed");
    assert_case_vm_int("native_str_method_shadowed", 52);
}
void
test_codegen_native_dunder_protocol(void)
{
    /* len()/[]/in on a user struct dispatch to
     * __len__/__getitem__/__contains__, rewritten to struct method calls both
     * backends lower. VM vs generated C, golden 1321. */
    assert_codegen("native_dunder_protocol");
    assert_case_vm_int("native_dunder_protocol", 1321);
}
void
test_codegen_native_list_method_shadowed(void)
{
    /* A user `task append` must not hijack `xs.append(v)`: the method resolves
     * to the builtin append (both backends), the free `append(5)` to the task.
     * len([1,2,3]) + 5*100 = 3 + 500 = 503. */
    assert_codegen("native_list_method_shadowed");
    assert_case_vm_int("native_list_method_shadowed", 503);
}
void
test_codegen_native_container_eq(void)
{
    /* List[int]/[bool] and Set[int] structural `==`/`!=`, VM vs generated C,
     * including an int64 element past 2^53 that must compare exactly on both.
     * 1 + 10 + 100 + 1000 + 10000 = 11111. */
    assert_codegen("native_container_eq");
    assert_case_vm_int("native_container_eq", 11111);
}
void
test_codegen_native_generic_container_eq(void)
{
    /* Container `==` monomorphized inside a generic `cmp[T]` lowers on both
     * backends (List[int] + Set[int]) -> 42. */
    assert_codegen("native_generic_container_eq");
    assert_case_vm_int("native_generic_container_eq", 42);
}
/* Dict `==`/`!=` lowers NATIVELY (velo_cgdict[_ii][_str]_eq): same length +
 * every key present with an equal value. str keys compare by value (the dict's
 * find), str VALUES by velo_cgstr_eq; the parity cases build keys/values by
 * CONCAT so a raw slot (pointer) compare would diverge, and insert in a
 * different order so order-independence is exercised. Covers {str,int} keys ×
 * {int,str} values. The anti-re-admission pin: a dict[str,FLOAT] value must
 * still DECLINE (a slot compare is bit- not double-equality) — the parity suite
 * can't catch an over-admitting gate, and a dict[str,int] control lowers, so
 * float is the sole blocker. */
void
test_codegen_native_dict_eq(void)
{
    assert_codegen("dict_si_int_eq");
    assert_codegen("dict_ii_int_eq");
    assert_codegen("dict_si_str_eq");
    assert_codegen("dict_ii_str_eq");
    /* An enum VALUE is an int64 slot, so dict[*,enum]== routes to the slot
     * helper (byte-identical to the int path); pin the newly-admitted
     * enum-value surface. */
    assert_codegen("dict_si_enum_eq");

    const char *box = "\"\"\"m\"\"\"\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    a: Dict[str, float] = {\"a\": 1.5}\n"
                      "    b: Dict[str, float] = {\"a\": 1.5}\n"
                      "    return int(a == b)\n";
    const char *win = "\"\"\"m\"\"\"\n"
                      "task main() -> int:\n"
                      "    \"\"\"d\"\"\"\n"
                      "    a: Dict[str, int] = {\"a\": 1}\n"
                      "    b: Dict[str, int] = {\"a\": 1}\n"
                      "    return int(a == b)\n";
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
        /* The float row FLIPPED with the boxing-== closure (2026-08-06):
         * dict[str,float] == now lowers through velo_cgdict_f64_eq (a
         * per-value DOUBLE compare — the IEEE semantics the exact-value
         * parity case float_container_eq pins). Both rows lower. */
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, crc,
            rows[i].native ? "a Dict[str,int] == must lower"
                           : "a Dict[str,float] == must lower (f64_eq)");
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}
void
test_codegen_native_in_operator(void)
{
    /* `x in c` / `x not in c` across str/list[int]/list[bool]/set/dict, VM vs
     * generated C — every container the C backend lowers natively (a list of
     * int or bool is the int64-slot scan). 1+10+100+1000+10000+100000+1000000
     * = 1111111. */
    assert_codegen("native_in_operator");
    assert_case_vm_int("native_in_operator", 1111111);
}
void
test_codegen_native_str_method_chain(void)
{
    /* Nested method rewrites + the front-end/backend re-check of the shared
     * AST: "HE__O" has len 5 and its "_" is at index 2 -> 7. */
    assert_codegen("native_str_method_chain");
    assert_case_vm_int("native_str_method_chain", 7);
}
void
test_codegen_native_string_methods(void)
{
    assert_codegen("native_string_methods");
}
void
test_codegen_native_string_ord_chr(void)
{
    assert_codegen("native_string_ord_chr");
}
void
test_codegen_native_string_ord_multichar_faults(void)
{
    assert_codegen("native_string_ord_multichar_faults");
}
void
test_codegen_native_string_chr_oob_faults(void)
{
    assert_codegen("native_string_chr_oob_faults");
}
void
test_codegen_native_chr_char_int_edges(void)
{
    assert_codegen("native_chr_char_int_edges");
}
void
test_codegen_native_chr_int64_max_faults(void)
{
    assert_codegen("native_chr_int64_max_faults");
}
void
test_codegen_native_char_int64_max_faults(void)
{
    assert_codegen("native_char_int64_max_faults");
}
void
test_codegen_native_str_conversions(void)
{
    assert_codegen("native_str_conversions");
}

/* A PARK LOOP NESTED IN A BRANCH (gitea #131). `async_branch_ok` -- the
 * walker's gate for an `if` branch, a `match` arm and a loop body outside a
 * Domain -- had no arm for a plain `while`/`for` whose body parks, where its
 * Domain-body sibling `domain_branch_ok` has carried one since
 * CPLX-LOOP-ROOT; so a park loop lowered at a task's top level and declined
 * the moment it moved into an arm. The four cases below are the admitted
 * shapes; the fifth pins what the widening deliberately does NOT admit. */
void
test_codegen_native_park_loop_in_match_arm(void)
{
    assert_codegen("native_park_loop_in_match_arm");
}

void
test_codegen_native_park_loop_in_if_and_else_arms(void)
{
    /* Both arms of one `if`, and both loop HEADERS native_park_loop_ok
     * admits: a bool-condition `while` and a resumable range `for`, which
     * take different paths through emit_async_loop (a re-evaluated condition
     * vs a persisted loop variable). */
    assert_codegen("native_park_loop_in_if_and_else_arms");
}

void
test_codegen_native_park_loop_nested_two_levels(void)
{
    /* A loop inside an `if` inside a `match` arm: the gate recurses, and the
     * park COUNT has to follow it down the same recursion. An under-count
     * lands a resume on the dispatch's `default:` and FAILS the task -- a
     * wrong answer, not a decline, which is why the depth is pinned apart
     * from the one-level cases. */
    assert_codegen("native_park_loop_nested_two_levels");
}

void
test_codegen_native_accept_loop_in_match_arm(void)
{
    /* The shape the issue was filed for: `listen()` answers `Socket !
     * IoError`, so reading that failure as a VALUE puts the whole accept loop
     * inside a `match` arm. Two clients, so the loop turns twice and the fd
     * park actually resumes. */
    assert_codegen("native_accept_loop_in_match_arm");
}

/* gitea #249 (review): a bare `close(ch)` in an `if` arm outside any
 * Domain -- async_branch_ok, domain_branch_ok's non-Domain twin, had no
 * arm for it either, and misread it through the same node_has_async
 * fallback ("an async construct not at a top-level park position"). The
 * task under test never opens its own Domain; only its caller's Domain
 * awaits it, so this exercises async_branch_ok specifically. */
void
test_codegen_native_async_if_bare_close(void)
{
    assert_codegen("native_async_if_bare_close");
}

void
test_codegen_native_park_loop_in_arm_with_return(void)
{
    /* #131 widened WHERE native_park_loop_ok is consulted; gitea #108 widens
     * WHAT it admits. The new arm still delegates to that one authority
     * rather than re-deciding anything, so a `return` from inside the loop
     * body now lowers at the new (in-arm) position exactly as it does at the
     * top level, and native agrees with the VM's 3. This case used to be
     * `..._declines` — the SAME program, flipped from a pinned decline to a
     * pinned answer the moment #108 landed, which is the point: a widening
     * that only relaxes ONE gate (native_park_loop_ok) should make exactly
     * this program start passing, with nothing else touched. */
    assert_codegen_value("native_park_loop_in_arm_with_return", 3);
}

/* gitea #108: a `return` inside a plain (non-coop) park loop LOWERS. Cases
 * cover the admitted shapes (top level, the SAME shape spawned and crossed
 * back through an `await`, a Domain-owned loop joining a live child, a
 * `for range` loop, a bare `-> None` return, both edges of a fallible
 * task's return-vs-fail) and one pins the negative the widening
 * deliberately leaves alone (a `coop` loop's own, different, goto machine). */
void
test_codegen_native_park_loop_top_level_return(void)
{
    assert_codegen_value("native_park_loop_top_level_return", 30);
}

/* review Should-fix (commit 22550066): the spawned-child / future-crossing
 * variant of the case above -- the sibling only proves the terminate funnel
 * fires when MAIN's own stack unwinds through it; this proves the SAME
 * funnel's result is also what a future actually delivers across a
 * spawn/await boundary. */
void
test_codegen_native_park_loop_top_level_return_spawned(void)
{
    assert_codegen_value("native_park_loop_top_level_return_spawned", 30);
}

void
test_codegen_native_park_loop_domain_return_joins_child(void)
{
    /* assert_codegen_value's own assert_codegen call diffs stdout between
     * the two backends, which is what actually proves the join: a native
     * emitter that exited before joining `worker` would print the result
     * before (or without) "worker 1 done", diverging from the VM's order. */
    assert_codegen_value("native_park_loop_domain_return_joins_child", 100);
}

void
test_codegen_native_park_loop_for_range_return(void)
{
    assert_codegen_value("native_park_loop_for_range_return", 30);
}

void
test_codegen_native_park_loop_bare_return(void)
{
    /* No absolute int to pin (the task returns None) -- the printed
     * "bare return" line, and the ABSENCE of "fell through", is the
     * assertion, carried by assert_codegen's own VM-vs-native stdout diff. */
    assert_codegen("native_park_loop_bare_return");
}

void
test_codegen_native_park_loop_fallible_ok(void)
{
    assert_codegen_value("native_park_loop_fallible_ok", 30);
}

void
test_codegen_native_park_loop_fallible_error(void)
{
    assert_codegen_value("native_park_loop_fallible_error", -1);
}

void
test_codegen_native_coop_while_return(void)
{
    /* gitea #563 S6: a `return` in a `coop` loop is emit_async_branch's
     * RETURN arm, the plain park loop's #108 edge -- it declined until S6.
     * 30 on both backends (absolute). */
    assert_codegen_value("native_coop_while_return", 30);
}

/* DEFER ON CANCEL -- the non-owner chain (gitea #154 S2): the cases below
 * pin their oracle stdout through assert_codegen_out, whose doc comment
 * (lang_codegen_harness.c) is this section's header. */

void
test_codegen_native_fall_off_defers_after_park(void)
{
    assert_codegen_out("native_fall_off_defers_after_park",
                       "kid last armed\nkid first armed\nmain after block\n");
}

void
test_codegen_defer_on_cancel_park_kinds(void)
{
    assert_codegen_out("defer_on_cancel_sleep",
                       "kid defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_recv",
                       "kid recv defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_send_full",
                       "kid send defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_cancel_verb",
                       "kid cancel defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_coop_yield",
                       "kid coop defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_accept",
                       "kid accept defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_sock_recv",
                       "server sock_recv defer ran\nmain after block\n");
}

/* gitea #599: a send-only task lowers SYNC, and the plain C function used to
 * declare the resumable loop's synthetic temps (`<v>___I___k`,
 * `<v>___I___stop`) without reading them — -Werror=unused-variable. One case
 * per loop shape (cases' header in tests/lang_cases/codegen/), absolute
 * stdout each. */
void
test_codegen_sync_send_loop_temps(void)
{
    assert_codegen_out("sync_send_loop_struct_list", "3\n");
    assert_codegen_out("sync_send_loop_range", "6\n");
    assert_codegen_out("sync_send_loop_str_set", "ab7\n");
    assert_codegen_out("sync_send_loop_method", "12\n");
}

/* gitea #444: a resumable `for` over a non-name iterable evaluates it ONCE
 * into a persisted field (for_iter_hoists) instead of declining. Absolute
 * stdout per shape (the cases' own header in tests/lang_cases/codegen/);
 * `_once` is the evaluated-once teeth (the fence-lift re-ran the call per
 * read), `_cancel` the cancel chain run from a park inside such a loop. */
void
test_codegen_park_for_hoist(void)
{
    assert_codegen_out("park_for_hoist_calls", "a\nb\nc\n72\n");
    assert_codegen_out("park_for_hoist_once", "mk ran\n6\n");
    assert_codegen_out("park_for_hoist_comprehensions", "0\n1\n2\n330\n");
    assert_codegen_out("park_for_hoist_views", "a\nb\nA\nB\n7539\n");
    assert_codegen_out("park_for_hoist_control", "a\nc\naa\nab\nba\nbb\n-9\n");
    assert_codegen_out("park_for_hoist_defer", "a\ndefer a\nb\ndefer b\n");
    assert_codegen_out("park_for_hoist_coop", "39\n");
    assert_codegen_out("park_for_hoist_domain", "1212\n");
    assert_codegen_out("park_for_hoist_method", "6\n");
    assert_codegen_out("park_for_hoist_rewind", "30\n");
    assert_codegen_out("park_for_hoist_cancel",
                       "kid at a\nkid pass defer a\nkid at b\n"
                       "kid pass defer b\nkid outer defer\nmain after "
                       "block\n");
    /* The iterable itself faults: both backends report it, the loop never
     * runs (the second latch bail). */
    assert_codegen("park_for_hoist_fault");
    /* A park-free loop a labelled jump leaves (resumable, gitea #394) over
     * an inline comprehension: hoisted too; the lazy-generator twin
     * label_escape_async_gen_for lowers sync (gitea #563 S6). */
    assert_codegen_value("park_for_hoist_label_escape_comprehension", 38);
    /* The comprehension iterable's leaked var keeps its float/str type
     * (visit_stmt_bindings' FOR arm): native 6 vs VM 7.5 without it. */
    assert_codegen_out("park_for_hoist_comprehension_vars",
                       "7.5\na!\nb!\n5.75\n33\n");
}

void
test_codegen_defer_on_cancel_order(void)
{
    /* DEC-DC-3 (b): the errdefer runs on cancellation, after the defer armed
     * after it (LIFO). */
    assert_codegen_out("defer_on_cancel_errdefer",
                       "kid defer ran\nkid errdefer ran\nmain after block\n");
    /* Iterations 0 and 1 ran their pass defer at their own pass end (each
     * reading `i` after its increment); the cancel then runs the CURRENT
     * pass's chain once — the inner block's defer, the pass defer, the top
     * defer — and never the defer armed after the park. */
    assert_codegen_out("defer_on_cancel_loop_lifo",
                       "pass defer 1\npass defer 2\ninner block defer 2\n"
                       "pass defer 2\ntop defer ran\nmain after block\n");
}

/* DEFER ON CANCEL ACROSS SYNC CALLS (gitea #154 S4, §4.1 / §6.3). A task
 * cancelled while parked inside a sync call runs the CALLEE frames' chains
 * first, innermost first, then its own; on the VM through the multi-frame
 * cursor, natively through the caller's CALL_JOIN landing (the callee is a
 * child it implicitly spawned). */
void
test_codegen_defer_on_cancel_sync_calls(void)
{
    assert_codegen_out("defer_on_cancel_sync_callee",
                       "inner defer ran\nmid defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_sync_chain_deep",
                       "c defer ran\nb defer ran\na defer ran\n"
                       "main after block\n");
    assert_codegen_out("defer_on_cancel_sync_callee_no_defer_between",
                       "inner defer ran\ntop defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_sync_callee_owner",
                       "inner block defer ran\nleaf defer ran\n"
                       "inner top defer ran\nmid defer ran\n"
                       "main after block\n");
    /* DEC-DC-4 (a): the callee's faulting defer wins for the whole chain;
     * main's explicit await reports at the await. */
    assert_codegen_out("defer_on_cancel_sync_callee_fault_in_defer",
                       "inner second defer ran\n");
    assert_fault_position_after("defer_on_cancel_sync_callee_fault_in_defer",
                                "r: int = await k", "inner second defer ran\n");
    /* A METHOD callee is a CALL_JOIN too (review: the native state count
     * missed it and the emitter aborted). */
    assert_codegen_out("defer_on_cancel_sync_method_callee",
                       "method defer ran\nmid defer ran\nmain after block\n");
    /* DEC-DC-4 through a defer-less frame: its CALL_JOIN still adopts. */
    assert_codegen_out("defer_on_cancel_sync_callee_no_defer_between_fault",
                       "");
    assert_fault_position("defer_on_cancel_sync_callee_no_defer_between_fault",
                          "with Domain(50) as d:");
}

/* THE #383 CUT WITH DEFERS (gitea #154 S4): the cut callee frames' chains
 * run, then the owner faults at its CALL line ("the Domain's deadline expired")
 * and runs none of its own defers — the stdout below is the WHOLE output, so
 * "main defer must not run" never printing is part of the pin. */
void
test_codegen_defer_on_cancel_sync_call_cut(void)
{
    /* `main` then FAULTS at its call, and its fault runs its own defer
     * (docs/defer-on-cancel-design.md §10). */
    assert_codegen_out("defer_on_cancel_sync_call_cut",
                       "kid defer ran\nmain defer ran\n");
    assert_fault_position_after("defer_on_cancel_sync_call_cut", "r = kid()",
                                "kid defer ran\nmain defer ran\n");
    assert_codegen_out("defer_on_cancel_sync_call_cut_nested",
                       "inner defer ran\nmid defer ran\nmain defer ran\n");
    assert_fault_position_after(
        "defer_on_cancel_sync_call_cut_nested", "r = mid()",
        "inner defer ran\nmid defer ran\nmain defer ran\n");
    assert_codegen_out("defer_on_cancel_sync_call_cut_owner",
                       "kid block defer ran\nleaf defer ran\n"
                       "kid top defer ran\nmain defer ran\n");
    assert_fault_position_after("defer_on_cancel_sync_call_cut_owner",
                                "r = kid()",
                                "kid block defer ran\nleaf defer ran\n"
                                "kid top defer ran\nmain defer ran\n");
    /* A fault in the cut callee's defer is the owner's fault, at the
     * defer's line (no relabel). */
    assert_codegen_out("defer_on_cancel_sync_call_cut_method",
                       "method defer ran\nmain defer ran\n");
    assert_fault_position_after("defer_on_cancel_sync_call_cut_method",
                                "r = s.m()",
                                "method defer ran\nmain defer ran\n");
    assert_codegen_out("defer_on_cancel_sync_call_cut_no_defer_between_fault",
                       "");
    assert_fault_position(
        "defer_on_cancel_sync_call_cut_no_defer_between_fault",
        "print(f\"inner defer {xs[5]}\")");
    assert_codegen_out("defer_on_cancel_sync_call_cut_fault_in_defer",
                       "main defer ran\n");
    assert_fault_position_after("defer_on_cancel_sync_call_cut_fault_in_defer",
                                "print(f\"kid defer {xs[5]}\")",
                                "main defer ran\n");
}

/* DEFER ON CANCEL — OWNERS (gitea #154 S3). The order every case pins, on a
 * single-core run: the owner signals its scopes, runs the innermost scope's
 * armed defers, parks in that scope's cancel-join while the children it just
 * signalled run their own chains, then the next scope out, then its
 * task-level defers — and only then settles (main's line comes last). */
void
test_codegen_defer_on_cancel_owners(void)
{
    assert_codegen_out("defer_on_cancel_owner_await",
                       "kid block defer ran\nleaf defer ran\n"
                       "kid top defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_owner_select",
                       "kid block defer ran\nleaf defer ran\n"
                       "kid top defer ran\nmain after block\n");
    /* Its park's Domain-deadline local sits at function scope and the
     * drain-join's in a block below it: two names (cg_ddl_declare), since one
     * shared name shadows, which MSVC's /W4 (C4456) refuses. */
    {
        char *src = velo_case("codegen", "defer_on_cancel_owner_select");
        TEST_ASSERT_NOT_NULL(src);
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(src, strlen(src), &toks));
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
        static char text[400000];
        emit_c_text(prog, text, sizeof text);
        TEST_ASSERT_NOT_NULL(strstr(text, "uint64_t velo__ddl0 = "));
        TEST_ASSERT_NOT_NULL(strstr(text, "    uint64_t velo__ddl1 = "));
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
        free(src);
    }
    /* Parked in its own fall-through join: the block defer ran there and
     * prints exactly once. */
    assert_codegen_out("defer_on_cancel_owner_in_join",
                       "kid block defer ran\nleaf defer ran\n"
                       "kid top defer ran\nmain after block\n");
    /* After the block closed: the task-level defer alone. */
    assert_codegen_out("defer_on_cancel_owner_after_block",
                       "kid block defer ran\nleaf defer ran\n"
                       "kid top defer ran\nmain after block\n");
    /* Both scopes signalled at once; the outer block's defer only after the
     * inner scope's cancel-join, by which point both grandchildren settled. */
    assert_codegen_out("defer_on_cancel_nested_domains",
                       "inner block defer ran\nleaf 2 defer ran\n"
                       "leaf 1 defer ran\nouter block defer ran\n"
                       "kid top defer ran\nmain after block\n");
    /* Three owners deep: each chain nests inside its parent's cancel-join. */
    assert_codegen_out("defer_on_cancel_owner_tree",
                       "kid block defer ran\nmid block defer ran\n"
                       "leaf defer ran\nmid top defer ran\n"
                       "kid top defer ran\nmain after block\n");
}

/* NO DOUBLE RUN at an escape join (§4.3): each escape inlined the block's
 * defer before parking in its join, the cancel lands there, and the chain
 * starts at the scope's cancel-join — the block defer prints ONCE. */
void
test_codegen_defer_on_cancel_escape_joins(void)
{
    assert_codegen_out("defer_on_cancel_escape_join_return",
                       "block defer ran\nslow defer ran\n"
                       "kid top defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_escape_join_break",
                       "block defer 0\nslow defer ran\npass defer 0\n"
                       "kid top defer ran\nmain after block\n");
    assert_codegen_out("defer_on_cancel_escape_join_fail",
                       "block defer ran\nslow defer ran\n"
                       "kid top errdefer ran\nkid top defer ran\n"
                       "main after block\n");
    assert_codegen_out("defer_on_cancel_escape_join_tryprop",
                       "block defer ran\nslow defer ran\n"
                       "kid top defer ran\nmain after block\n");
}

void
test_codegen_defer_on_cancel_fault_in_defer(void)
{
    /* DEC-DC-4 (a): a fault inside a cancel-time defer wins. Nothing reaches
     * stdout (the second defer is skipped, and main faults before its print),
     * the parent reports what the return edge would — "awaited task failed"
     * at its await / "a spawned task failed" at the Domain — and the child
     * reports a FAILURE: the scheduler's CRITICAL line, once per backend,
     * which a clean (broken-future) cancel never prints. */
    assert_codegen_out("defer_on_cancel_fault_in_defer", "");
    assert_fault_position("defer_on_cancel_fault_in_defer", "r = await a");
    assert_codegen_stderr_count("defer_on_cancel_fault_in_defer", 1);
    assert_codegen_out("defer_on_cancel_fault_in_defer_unawaited", "");
    assert_fault_position("defer_on_cancel_fault_in_defer_unawaited",
                          "with Domain(50) as d:");
    assert_codegen_stderr_count("defer_on_cancel_fault_in_defer_unawaited", 1);
    /* S3, an OWNER's chain: the faulting block defer skips the other block
     * defer and the task-level one, but the scope's cancel-JOIN still runs —
     * the grandchild's chain prints — and the owner's future fails. */
    assert_codegen_out("defer_on_cancel_owner_fault_in_defer",
                       "leaf defer ran\n");
    assert_fault_position_after("defer_on_cancel_owner_fault_in_defer",
                                "r = await k", "leaf defer ran\n");
    assert_codegen_stderr_count("defer_on_cancel_owner_fault_in_defer", 1);
}

/* The native landing's fault edge stamps the defer statement's SITE (and
 * never jumps — it is already in terminate): the child's own fault record
 * names the defer's line, which the parent's report above cannot show. */
void
test_codegen_defer_on_cancel_emission(void)
{
    char *src = velo_case("codegen", "defer_on_cancel_fault_in_defer");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    static char c[262144];
    emit_c_text(prog, c, sizeof c);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    const char *term = strstr(c, "\nvelo__terminate:\n");
    TEST_ASSERT_NOT_NULL(term);
    /* The trigger, the one cancel head (the sleep's state) beside the one
     * fault head (§10: a fault after both defers armed), each landing
     * once. */
    TEST_ASSERT_NOT_NULL(strstr(term, "if (velo__self->sched_state == "
                                      "VELO_TASK_STATUS_TERMINATING) {"));
    TEST_ASSERT_EQUAL_INT(2, count_occurrences(c, "goto velo__kid_cl1;"));
    TEST_ASSERT_EQUAL_INT(1, count_occurrences(c, "velo__kid_cl1:;"));
    TEST_ASSERT_EQUAL_INT(1, count_occurrences(c, "velo__kid_cl0:;"));
    /* The faulting print's stamp (a skip, not a jump), before the chain's
     * end — the site terminate's take then records. */
    const char *stamp = strstr(term, "if (*velo__err != VELO_SUCCESS) { "
                                     "velo_cgsite(");
    const char *end = strstr(term, "velo__kid_cchain_end:;");
    TEST_ASSERT_NOT_NULL(stamp);
    TEST_ASSERT_NOT_NULL(end);
    TEST_ASSERT_TRUE(stamp < end);
    /* The cancel take follows the chain (the fault entry's own take sits
     * ahead of it, §10). */
    TEST_ASSERT_NOT_NULL(strstr(end, "velo__fault_site == 0"));
    /* main has no defer: no chain, no member. */
    TEST_ASSERT_NULL(strstr(c, "velo__main_cchain_end"));
}

/* S3's owner chain, as emitted (gitea #154 S3, §4.4): kid is cancelled in
 * its own fall-through drain-join. Its plan: 0 = the task-level defer, 1 =
 * the scope's cancel-join, 2 = the block defer. The drain-join's head is the
 * JOIN (cl1) — never the block defer, which ran at the fall-through and is
 * on no chain at all, so it has NO landing. The join landing parks through
 * the core seam on its own reserved state, inside the chain, and its give-up
 * edge leaves the chain without running the task-level defer (DEC-DC-5). */
void
test_codegen_defer_on_cancel_owner_emission(void)
{
    char *src = velo_case("codegen", "defer_on_cancel_owner_in_join");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    static char c[262144];
    emit_c_text(prog, c, sizeof c);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    /* kid's own run function (leaf, a non-owner, has a chain too). */
    const char *kidfn =
        strstr(c, "\nvelo_user_kid___I___run(velo_task_header_t *velo__self)");
    TEST_ASSERT_NOT_NULL(kidfn);
    /* The chain's trigger — searched from terminate's label: the same test
     * also guards the entry's jump to that label, above it. */
    const char *kterm = strstr(kidfn, "\nvelo__terminate:\n");
    TEST_ASSERT_NOT_NULL(kterm);
    const char *chain = strstr(kterm, "if (velo__self->sched_state == "
                                      "VELO_TASK_STATUS_TERMINATING) {");
    TEST_ASSERT_NOT_NULL(chain);
    const char *end = strstr(chain, "velo__kid_cchain_end:;");
    TEST_ASSERT_NOT_NULL(end);
    /* Signal first (§5 rule 1): the unwind mark and the sweep precede the
     * head switch. */
    const char *mark = strstr(chain, "VELO_TASK_UNWIND_BEGIN(velo__self);");
    const char *sweep = strstr(chain, "velo_nursery_cancel(");
    const char *sw = strstr(chain, "switch (velo__self->user_state) {");
    TEST_ASSERT_TRUE(mark != NULL && sweep != NULL && sw != NULL);
    TEST_ASSERT_TRUE(mark < sweep && sweep < sw && sw < end);
    /* One cancel case — the drain-join's state — to the join; the block
     * defer has no CANCEL head. Its landing (cl2) is a FAULT head's only
     * (§10: a fault in the block body), entered from the fault switch alone
     * and chaining on to the join. The join (cl1) is a fault head too: a
     * fault in the block defer at the fall-through still owes it. */
    const char *fsw = strstr(kterm, "switch (velo__t->velo__fhead) {");
    TEST_ASSERT_NOT_NULL(fsw);
    TEST_ASSERT_TRUE(fsw < chain);
    TEST_ASSERT_EQUAL_INT(3, count_occurrences(c, "goto velo__kid_cl1;"));
    TEST_ASSERT_EQUAL_INT(1, count_occurrences(c, "velo__kid_cl1:;"));
    TEST_ASSERT_EQUAL_INT(1, count_occurrences(c, "goto velo__kid_cl2;"));
    TEST_ASSERT_TRUE(strstr(fsw, "goto velo__kid_cl2;") < chain);
    /* The join landing: drains slot 0, parks through velo_task_unwind_park
     * on its own state, else gives up to the chain end; then closes the
     * scope and runs the task-level defer (cl0). */
    const char *jl = strstr(chain, "velo__kid_cl1:;");
    const char *park = strstr(jl, "velo_task_unwind_park(velo__self, "
                                  "&velo__t->velo__unwind_deadline, "
                                  "&velo__ust)");
    const char *giveup = strstr(jl, "goto velo__kid_cchain_end;");
    const char *fini = strstr(jl, "velo_nursery_fini(&velo__t->"
                                  "velo__nursery[0]);");
    const char *next = strstr(jl, "goto velo__kid_cl0;");
    TEST_ASSERT_TRUE(park != NULL && giveup != NULL && fini != NULL &&
                     next != NULL);
    TEST_ASSERT_TRUE(park < giveup && giveup < fini && fini < next &&
                     next < end);
    /* Before it parks, the landing takes the fault record a faulted defer
     * landing may have left (the wake resets the thread-local slots); and an
     * UNUSABLE nursery is the give-up edge too — a second jump to the chain
     * end, after the scope's fini. */
    const char *take = strstr(jl, "velo__t->velo__fault_site = "
                                  "velo_cgsite_get();");
    const char *ret = strstr(jl, "return velo__ust;");
    TEST_ASSERT_TRUE(take != NULL && ret != NULL && park < take && take < ret &&
                     ret < giveup);
    const char *unusable = strstr(fini, "goto velo__kid_cchain_end;");
    TEST_ASSERT_TRUE(unusable != NULL && unusable < next);
    /* The cancelled snapshot sits ABOVE the chain (a cancel-join parks). */
    const char *snap = strstr(kidfn, "velo__t->velo__cancelled = "
                                     "(velo__self->sched_state == "
                                     "VELO_TASK_STATUS_TERMINATING);");
    TEST_ASSERT_TRUE(snap != NULL && snap < chain);
}

/* S4's CALL_JOIN, as emitted (gitea #154 S4, §4.1 / §4.4): `mid` is
 * cancelled in its sync call of `inner`. Its plan: 0 = its defer, 1 = the
 * call's CALL_JOIN. The call park's head is the CALL_JOIN (cl1): the landing
 * waits for the CALL's OWN future (gitea #423, #563 S9 — never a drain of
 * the slot, which would let a sibling's chain finish before the caller's
 * own defers) through velo_task_unwind_park on its own reserved state,
 * adopts a fault the callee's chain raised, and — unlike a scope join —
 * does NOT fini the slot (a call inside a Domain shares the scope's slot,
 * whose own join closes it); then the defer (cl0). The callee runs its
 * chain like any cancelled child: the S2-S3 `velo__no_cchain` exclusion is
 * gone. */
void
test_codegen_defer_on_cancel_call_join_emission(void)
{
    char *src = velo_case("codegen", "defer_on_cancel_sync_callee");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    static char c[262144];
    emit_c_text(prog, c, sizeof c);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
    TEST_ASSERT_NULL(strstr(c, "velo__no_cchain"));
    /* The callee has its own chain. */
    TEST_ASSERT_NOT_NULL(strstr(c, "velo__inner_cchain_end:;"));
    const char *midfn =
        strstr(c, "\nvelo_user_mid___I___run(velo_task_header_t *velo__self)");
    TEST_ASSERT_NOT_NULL(midfn);
    const char *mterm = strstr(midfn, "\nvelo__terminate:\n");
    TEST_ASSERT_NOT_NULL(mterm);
    const char *chain = strstr(mterm, "if (velo__self->sched_state == "
                                      "VELO_TASK_STATUS_TERMINATING) {");
    const char *end = strstr(mterm, "velo__mid_cchain_end:;");
    TEST_ASSERT_TRUE(chain != NULL && end != NULL && chain < end);
    /* The sweep signals the implicit slot before the head switch; the one
     * case is the call park, to the CALL_JOIN. */
    const char *sweep = strstr(chain, "velo_nursery_cancel(");
    const char *sw = strstr(chain, "switch (velo__self->user_state) {");
    TEST_ASSERT_TRUE(sweep != NULL && sw != NULL && sweep < sw && sw < end);
    TEST_ASSERT_EQUAL_INT(1, count_occurrences(c, "goto velo__mid_cl1;"));
    const char *jl = strstr(chain, "velo__mid_cl1:;");
    TEST_ASSERT_NOT_NULL(jl);
    const char *wait = strstr(jl, "if (!velo_future_is_ready(");
    const char *park = strstr(jl, "velo_task_unwind_park(velo__self, "
                                  "&velo__t->velo__unwind_deadline, "
                                  "&velo__ust)");
    const char *adopt = strstr(jl, "velo_cgfault_adopt(");
    const char *next = strstr(jl, "goto velo__mid_cl0;");
    TEST_ASSERT_TRUE(wait != NULL && park != NULL && adopt != NULL &&
                     next != NULL);
    TEST_ASSERT_TRUE(wait < park && park < adopt && adopt < next && next < end);
    /* The landing drains NO slot (#423): the siblings are the SCOPE_JOIN's. */
    const char *drain = strstr(jl, "velo_nursery_drain(");
    TEST_ASSERT_TRUE(drain == NULL || drain > next);
    /* No fini of the slot inside the call-join landing. */
    const char *fini = strstr(jl, "velo_nursery_fini(");
    TEST_ASSERT_TRUE(fini == NULL || fini > next);
    /* A cleanly cancelled callee (a broken future) is no fault. */
    const char *broken = strstr(jl, "!= VELO_ERROR_FUTURE_BROKEN");
    TEST_ASSERT_TRUE(broken != NULL && broken < adopt);
}

/* THE PARKING TLS SURFACE (gitea #127 / C16), on both backends: the
 * checked-in fixture pair is g_tls_fixture_words, whose doc comment
 * (lang_codegen_harness.c) is this section's header. */

void
test_codegen_defer_on_cancel_tls(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* THE #154 SHAPE: cancelled inside handshake_tls / read_tls, the client's
     * defers close the session and the context (the leak half is the ASan
     * tier's: this case under build-asan, and codegen_parity_asan). */
    g_cg_expect_out = "client closed the session\nclient closed the "
                      "context\nmain after block\n";
    assert_codegen_tls_args_value("defer_on_cancel_tls_handshake",
                                  g_tls_fixture_words, 2, 7);
    g_cg_expect_out = "client closed the session\nclient closed the "
                      "context\nmain after block\n";
    assert_codegen_tls_args_value("defer_on_cancel_tls_read",
                                  g_tls_fixture_words, 2, 7);
    /* gitea #451: the session begun through WRAPPERS around connect_tls /
     * accept_tls (nested, a method, inside a Domain), each called with a
     * defer armed — before the fix the emitter aborted (the cancel plan
     * listed no park for the native implicit spawn + await). */
    g_cg_expect_out = "client closed the session\nclient closed the "
                      "context\nmain after block\n";
    assert_codegen_tls_args_value("defer_on_cancel_tls_wrapped_begin",
                                  g_tls_fixture_words, 2, 7);
    g_cg_expect_out = "secure closed the session\nsecure left\nclient block "
                      "defer\nclient closed the context\nmain after block\n";
    assert_codegen_tls_args_value("defer_on_cancel_tls_wrapped_handshake",
                                  g_tls_fixture_words, 2, 7);
    g_cg_expect_out = "client closed the session\nclient block defer\nclient "
                      "closed the context\nmain after block\n";
    assert_codegen_tls_args_value("defer_on_cancel_tls_wrapped_begin_in_domain",
                                  g_tls_fixture_words, 2, 7);
    g_cg_expect_out = NULL;
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_rewind_loops(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* timed TLS loops rewind their passes; both sides count 14290 bytes */
    assert_codegen_tls_args_value("tls_rewind_loops", g_tls_fixture_words, 2,
                                  28580);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_parking_round_trip(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* 9 ("echo:ping" read by the client) + 9 (written by the server) = 18. */
    assert_codegen_tls_args_value("tls_parking_round_trip", g_tls_fixture_words,
                                  2, 18);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_fault_frees_session(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* 40 client sessions that saw the server side end + 40 accepts; the
     * leak half is codegen_parity_asan's (gitea #489). */
    assert_codegen_tls_args_value("tls_fault_frees_session",
                                  g_tls_fixture_words, 2, 80);
    /* A Socket moved into a spawn leaves its session with the SPAWNER: the
     * spawner closes it after the join, or returns / faults / is cancelled
     * holding it, or a child handed the TlsConn closes it -- freed exactly
     * once each time (the leak and double-free halves are
     * codegen_parity_asan's). */
    assert_codegen_tls_args_value("tls_fault_split_spawn_spawner_closes",
                                  g_tls_fixture_words, 2, 1);
    assert_codegen_tls_args_value("tls_fault_split_spawn_holder_returns",
                                  g_tls_fixture_words, 2, 1);
    assert_codegen_tls_args_value("tls_fault_split_spawn_holder_faults",
                                  g_tls_fixture_words, 2, 1);
    assert_codegen_tls_args_value("tls_fault_split_spawn_holder_cancelled",
                                  g_tls_fixture_words, 2, 1);
    assert_codegen_tls_args_value("tls_fault_split_spawn_child_closes",
                                  g_tls_fixture_words, 2, 1);
    /* A session out of a parking callee stays alive in its caller. */
    assert_codegen_tls_args_value("tls_fault_result_struct_keeps_session",
                                  g_tls_fixture_words, 2, 7);
    assert_codegen_tls_args_value("tls_fault_result_session_on_another_socket",
                                  g_tls_fixture_words, 2, 7);
    assert_codegen_tls_args_value(
        "tls_fault_result_generic_session_on_another_socket",
        g_tls_fixture_words, 2, 7);
    assert_codegen_tls_args_value("tls_fault_result_bare_conn_keeps_session",
                                  g_tls_fixture_words, 2, 7);
    assert_codegen_tls_args_value("tls_fault_result_kept_session_crosses",
                                  g_tls_fixture_words, 2, 7);
    assert_codegen_tls_args_value("tls_fault_result_two_hops_and_close",
                                  g_tls_fixture_words, 2, 7);
    assert_codegen_tls_args_value("tls_fault_result_nobody_reads",
                                  g_tls_fixture_words, 2, 7);
    /* A spawned child's sessions stay its own. */
    assert_codegen_tls_args_value("tls_spawned_child_session_ends_with_it",
                                  g_tls_fixture_words, 2, 7);
    assert_codegen_tls_args_value(
        "tls_fault_spawned_socket_union_keeps_no_session", g_tls_fixture_words,
        2, 7);
    assert_codegen_gate_declines("tls_socket_ok_with_a_tlsconn_error_declines",
                                 0);
    assert_codegen_gate_declines("tls_socket_ok_tlsconn_error_bound_declines",
                                 0);
    assert_codegen_tls_args_value(
        "tls_socket_ok_with_a_closure_error_stays_native", g_tls_fixture_words,
        2, 7);
    /* No deadline here, so the owner simply waits for the gated child; the
     * give-up edge itself is codegen_parity_asan's deadline invocation. */
    assert_codegen_tls_args_value("tls_giveup_child_closes_late",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_parks_two_pairs(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* Two pairs; each server writes "a:hi" / "b:hi" (4 bytes) and each
     * client reads those 4 back: 4 x 4 => 16. */
    assert_codegen_tls_args_value("tls_parks_two_pairs", g_tls_fixture_words, 2,
                                  16);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_handshake_name_mismatch_is_value(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* 7 (the client rejected the name) + 1 (the server saw its own handshake
     * fail) = 8 -- and NEITHER task faulted, which is the point. */
    assert_codegen_tls_args_value("tls_handshake_name_mismatch_is_value",
                                  g_tls_fixture_words, 2, 8);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_no_session_is_value(void)
{
    /* 1 + 2 + 4: handshake, read and write each reported a TlsError VALUE. */
    assert_codegen_tls_value("tls_no_session_is_value", 7);
}

/* THE PARKING `match` SUBJECT (gitea #156). `match handshake_tls(c):` written
 * directly -- the shape that used to SEGFAULT the C backend, because the gate
 * admitted a parking `@native` call in an expression position and the emitter
 * then read the registry row's NULL `cname`. The three cases below are the
 * admitted shapes (a flat subject, one nested in an `if` arm and a loop, and a
 * real park through a hoisted subject); the fourth is the named DECLINE for
 * every position with no park walker to hoist into.
 *
 * ALL FIVE PARKING ROWS ARE COVERED AS A SUBJECT, which matters because every
 * one of them carries a NULL `cname` and the crash was the row's property, not
 * `handshake_tls`'s: handshake/read/write in `tls_match_subject_no_session`
 * (and again in `..._in_branch`), and accept_tls/connect_tls in
 * `tls_match_subject_round_trip`, which is the only place a session can be
 * BEGUN at all. */
void
test_codegen_tls_match_subject_no_session(void)
{
    /* The SAME 7 `tls_no_session_is_value` answers in the bind-then-match
     * spelling: the hoist is that emitter pointed at the match's own temp, so
     * the two spellings of one program have to agree as well as the two
     * backends do. Absolute, because a shared C core means parity alone cannot
     * catch a wrong answer both backends share. */
    assert_codegen_tls_value("tls_match_subject_no_session", 7);
}

void
test_codegen_tls_match_subject_in_branch(void)
{
    /* The park COUNT is the observable here: a subject park inside an `if` arm
     * and inside a `while` body each needs its own reserved resume state
     * (native_block_park_count's MATCH arm). An under-count lands a resume on
     * the dispatch's `default:` and fails the task. 1 + 2 + 2 = 5. */
    assert_codegen_tls_value("tls_match_subject_in_branch", 5);
}

void
test_codegen_tls_park_in_return(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    /* gitea #1800: a parking `tls` row returned from a fallible task is bound
     * first (the park hoist), `t = op()` then `return t`, the one position a
     * parking row lowers at. FFI-gated for assert_codegen_tls_value's reason
     * -- reaching the module at all needs the `@extern` rows. */
    assert_codegen_tls_value("tls_park_in_return", 5);
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot reach the tls module");
#endif
}

void
test_codegen_tls_renamed_native_park_in_return(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    /* gitea #359: the case above reached through a `@native` declaration
     * whose name is not its row's (`tls`'s `read_tls_bytes`, on `read_tls`):
     * tls_park_kind_of keys on the registry row, so the hoist binds it the
     * same way. */
    assert_codegen_tls_value("tls_renamed_native_park_in_return", 5);
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot reach the tls module");
#endif
}

void
test_codegen_tls_match_subject_round_trip(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* `tls_parking_round_trip`'s 18, from the same program written with direct
     * `match` subjects -- and the only one of the four that makes a hoisted
     * subject actually WAIT (the client sleeps 50 ms with the server parked
     * inside a hoisted read_tls), so the persist / IO_WAIT / re-enter path is
     * exercised rather than only the not-supported answer. */
    assert_codegen_tls_args_value("tls_match_subject_round_trip",
                                  g_tls_fixture_words, 2, 18);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_read_bad_max_faults(void)
{
    /* The ONE fault this surface has, and its POSITION pins the ordering: the
     * check happens before the session is stepped, so a `max` of 0 faults even
     * on a None session (which would otherwise answer with a value). */
    assert_fault_position("tls_read_bad_max_faults", "got = read_tls(tc, 0)");
}

void
test_codegen_native_socket_tls_fault_names_the_call(void)
{
    /* gitea #408: the fault TEXT names the operation the program CALLED, on
     * both backends (assert_fault_position compares the native message with
     * the VM's). Bytes twin and str twin of each surface, so a wrapper
     * shared between two spellings cannot hard-code one name. */
#if !defined(_WIN32)
    assert_fault_position("sock_read_bytes_bad_max_fault_names_the_call",
                          "r = sock_read_bytes(l, 0)");
    assert_fault_position("sock_read_bad_max_fault_names_the_call",
                          "r = sock_read(l, 0)");
    assert_fault_position("sock_read_bytes_bad_timeout_fault_names_the_call",
                          "r = sock_read_bytes(l, 5, timeout=-1ms)");
    assert_fault_position("sock_read_bad_timeout_fault_names_the_call",
                          "r = sock_read(l, 5, timeout=-1ms)");
    assert_fault_position("sock_write_bytes_bad_timeout_fault_names_the_call",
                          "r = sock_write_bytes(l, b\"x\", timeout=-1ms)");
    assert_fault_position("sock_write_bad_timeout_fault_names_the_call",
                          "r = sock_write(l, \"x\", timeout=-1ms)");
    assert_fault_position("accept_bad_timeout_fault_names_the_call",
                          "r = accept(l, timeout=-1ms)");
#endif
    assert_fault_position("tls_read_bytes_bad_max_fault_names_the_call",
                          "got = read_tls_bytes(tc, 0)");
    assert_fault_position("tls_read_bad_timeout_fault_names_the_call",
                          "got = read_tls(tc, 5, timeout=-1ms)");
}

void
test_codegen_native_tls_fault_names_the_operation(void)
{
    /* gitea #432 item 1+3: an aliased or dotted TLS binding names its fault
     * from the call's TYPES (read_tls_bytes vs read_tls), as the VM does, and
     * accepts `timeout=` on every spelling. The `as read_tls_bytes` row is a
     * str read renamed to the bytes twin's name: the spelling would lie. */
    assert_fault_position("tls_alias_read_bytes_bad_max_names_the_operation",
                          "got = rb(tc, 0)");
    assert_fault_position(
        "tls_alias_read_bytes_bad_timeout_names_the_operation",
        "got = rb(tc, 5, timeout=-1ms)");
    assert_fault_position("tls_alias_read_bad_max_names_the_operation",
                          "got = read_tls_bytes(tc, 0)");
    assert_fault_position("tls_alias_read_bad_timeout_names_the_operation",
                          "got = rt(tc, 5, timeout=-1ms)");
    assert_fault_position(
        "tls_alias_write_bytes_bad_timeout_names_the_operation",
        "got = wb(tc, b\"x\", timeout=-1ms)");
    assert_fault_position("tls_alias_write_bad_timeout_names_the_operation",
                          "got = wt(tc, \"x\", timeout=-1ms)");
    assert_fault_position(
        "tls_dotted_read_bytes_bad_timeout_names_the_operation",
        "got = tls.read_tls_bytes(tc, 5, timeout=-1ms)");
    assert_fault_position("tls_dotted_write_bad_timeout_names_the_operation",
                          "got = tls.write_tls(tc, \"x\", timeout=-1ms)");
}

void
test_codegen_native_socket_poll_failure_fault_text(void)
{
    /* gitea #432 item 2: the poll-failure arms carry the VM's text. */
#if !defined(_WIN32)
    assert_fault_position("accept_poll_failure_fault_text", "r = accept(l)");
    assert_fault_position("accept_timeout_poll_failure_fault_text",
                          "r = accept(l, timeout=50ms)");
    assert_fault_position("sock_read_poll_failure_fault_text",
                          "r = sock_read(l, 5)");
    assert_fault_position("sock_write_poll_failure_fault_text",
                          "r = sock_write(l, \"x\", timeout=50ms)");
#endif
}

void
test_codegen_tls_write_direction_park(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #127 review Blocker: forces at least one write_tls (or
     * handshake_tls) park to wait on WRITABILITY, the one park direction none
     * of the four cases above ever reach. 33554432 both ways -- see the case
     * docstring for why an exact total is possible despite real network
     * timing. */
    assert_codegen_tls_args_value("tls_write_direction_park",
                                  g_tls_fixture_words, 2, 33554432);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_http_round_trip(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #128 / C17: the whole point of the slice -- one handler written
     * against http.Request/Response serves either transport. The server
     * side never touches sock_read/sock_write; read_request_tls and
     * write_response_tls (through an explicit spawn+await -- see the case's
     * own docstring for why a BARE call still declines: not gitea #90, which
     * has landed, but because write_response_tls FORWARDS its `r` to
     * serialize_response instead of only reading its fields) do the whole
     * job. */
    assert_codegen_tls_args_value("tls_http_round_trip", g_tls_fixture_words, 2,
                                  11);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

/* gitea #363 (DEC-363-5): the TLS twin carries a binary body both ways --
 * read_request_tls + request_body_bytes up, response_bytes through
 * write_response_tls (serialize_response_bytes + write_tls_bytes) down. */
static void
test_codegen_tls_http_bytes_round_trip(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("tls_http_bytes_round_trip",
                                  g_tls_fixture_words, 2, 11);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

/* gitea #363 (DEC-363-6): httpclient's bytes surface (request_bytes,
 * client_request_bytes, response_body_bytes) against the stdlib server's
 * (response_bytes, response_stream_bytes, request_body_bytes) over plain TCP.
 * Absolute: the case counts its 9 exact checks. */
static void
test_codegen_httpclient_bytes_loopback(void)
{
#if !defined(_WIN32) /* loopback sockets: POSIX-only runtime */
    assert_codegen_tls_value("httpclient_bytes_loopback", 9);
#endif
}

/* gitea #363 (DEC-363-5/6): the same, over TLS -- request_bytes to an
 * https URL against read_request_tls/write_response_tls. Absolute:
 * client_ok*10 + server_ok = 11. */
static void
test_codegen_httpclient_bytes_tls(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("httpclient_bytes_tls", g_tls_fixture_words,
                                  2, 11);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

/* gitea #160 pass 1: the stdlib HTTP(S) CLIENT (`httpclient`). Four cases, each
 * with an ABSOLUTE value (the case counts its own exact checks, so a shared
 * wrong answer fails too) and each compared native vs VM. The first three need
 * no TLS backend (plain TCP, ephemeral ports; the module still reaches `tls`,
 * hence assert_codegen_tls_value's libffi gate); the fourth shakes hands. */
void
test_codegen_httpclient_loopback_plain(void)
{
#if !defined(_WIN32) /* loopback sockets: POSIX-only runtime */
    assert_codegen_tls_value("httpclient_loopback_plain", 16);
#endif
}

void
test_codegen_httpclient_framing_and_timeouts(void)
{
#if !defined(_WIN32) /* loopback sockets: POSIX-only runtime */
    assert_codegen_tls_value("httpclient_framing_and_timeouts", 14);
#endif
}

void
test_codegen_httpclient_errors(void)
{
#if !defined(_WIN32) /* loopback sockets: POSIX-only runtime */
    assert_codegen_tls_value("httpclient_errors", 16);
#endif
}

void
test_codegen_httpclient_tls_round_trip(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* 5 client checks x 10 + 2 requests served end to end. */
    assert_codegen_tls_args_value("httpclient_tls_round_trip",
                                  g_tls_fixture_words, 2, 52);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_httpclient_cancel_closes_tls(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("httpclient_cancel_closes_tls",
                                  g_tls_fixture_words, 2, 7);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

/* gitea #160 pass 2: the keep-alive pool (`client_session`), the TLS handshake
 * deadline, the until-close TLS peer close, the platform trust bundle, large
 * replies, and the propagated-async-root defer edge the pool exposed. Each case
 * returns an ABSOLUTE value its own docstring derives. */
void
test_codegen_httpclient_session_keepalive(void)
{
#if !defined(_WIN32) /* loopback sockets: POSIX-only runtime */
    /* 15 client checks x 2 + 8 connections accepted by the server. */
    assert_codegen_tls_value("httpclient_session_keepalive", 38);
#endif
}

void
test_codegen_httpclient_handshake_deadline(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("httpclient_handshake_deadline",
                                  g_tls_fixture_words, 2, 4);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_httpclient_tls_peer_close(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("httpclient_tls_peer_close",
                                  g_tls_fixture_words, 2, 4);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_httpclient_session_cancel(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* 7 + 5 x 2 requests served + 20 x 1 reused flag; the LEAK half of this
     * pin is tools/parity-asan.sh's: ctest codegen_parity_asan extracts the
     * `httpclient_session_` and `httpclient_handshake_` cases. */
    assert_codegen_tls_args_value("httpclient_session_cancel",
                                  g_tls_fixture_words, 2, 37);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_httpclient_system_roots(void)
{
#if defined(VELO_TLS_FIXTURE_DIR) && !defined(_WIN32)
    /* SSL_CERT_FILE stands in for the platform bundle: the fixture's
     * self-signed certificate becomes a trusted root, in this process (the VM
     * oracle) and in the child the generated program runs in. */
    TEST_ASSERT_EQUAL_INT(
        0,
        setenv("SSL_CERT_FILE", VELO_TLS_FIXTURE_DIR "/localhost.cert.pem", 1));
    assert_codegen_tls_args_value("httpclient_system_roots",
                                  g_tls_fixture_words, 2, 2);
    TEST_ASSERT_EQUAL_INT(0, unsetenv("SSL_CERT_FILE"));
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR (or Windows: POSIX sockets)");
#endif
}

void
test_codegen_httpclient_session_stale_reply(void)
{
#if !defined(_WIN32) /* loopback sockets: POSIX-only runtime */
    assert_codegen_tls_value("httpclient_session_stale_reply", 10);
#endif
}

void
test_codegen_httpclient_system_roots_unreadable(void)
{
#if !defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(
        0, setenv("SSL_CERT_FILE", "/nonexistent/velo-no-such-bundle.pem", 1));
    assert_codegen_tls_value("httpclient_system_roots_unreadable", 1);
    TEST_ASSERT_EQUAL_INT(0, unsetenv("SSL_CERT_FILE"));
#endif
}

void
test_codegen_httpclient_large_bodies(void)
{
#if !defined(_WIN32) /* loopback sockets: POSIX-only runtime */
    assert_codegen_tls_value("httpclient_large_bodies", 4);
#endif
}

void
test_codegen_eu_tryprop_async_root_defers(void)
{
    /* A `x = f(..)!` / `f(..)!` root whose callee parks, in a task with a
     * defer and an errdefer: the error-exit defers belong INSIDE the
     * propagate arm. They used to run on the success edge too (native: the
     * defer body twice, an errdefer on a path that did not fail). */
    g_cg_expect_out = "d\ne\nd\nd\ne\nd\n";
    assert_codegen_value("eu_tryprop_async_root_defers", 20);
}

void
test_codegen_classifier_serve_round_trip(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #109 / classifier epic slice C19: `examples/classifier_serve
     * .velo`'s own route/classify/predict/vectorize shapes, driven through a
     * real TLS+HTTP round trip -- the parity.sh loopback client the task
     * brief asks for, since the real example's own `serve` never returns
     * (an infinite accept loop) and so cannot be run to completion through
     * parity.sh directly. See the case's own docstring for the chosen
     * decision-boundary arithmetic and the absolute score expectations. */
    assert_codegen_tls_args_value("classifier_serve_round_trip",
                                  g_tls_fixture_words, 2, 11);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_http_plaintext_client_gets_value(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #128 / C17: a plaintext peer talking to the TLS server's accept
     * loop must come back as an ordinary HttpError VALUE off
     * read_request_tls (its internal handshake_tls fails on the garbage
     * ClientHello), never a fault and never a hang. */
    assert_codegen_tls_args_value("tls_http_plaintext_client_gets_value",
                                  g_tls_fixture_words, 2, 2);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_http_peer_close_is_400(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #128 / C17 review Should-fix 3: a TLS peer that hangs up half way
     * through a request must come back as read_request's own 400 ("connection
     * closed before a complete request"), not as the 500 every other TLS
     * failure maps to. The 400 arm is reachable only through the shim's
     * velo_tls_last_error_is_peer_close() bit -- a clean close_notify is the
     * empty-chunk arm, and every other hang-up is an ordinary TlsError. */
    assert_codegen_tls_args_value("tls_http_peer_close_is_400",
                                  g_tls_fixture_words, 2, 2);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_http_write_backpressure_loop(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #128 / C17 follow-up SF-A: every other HTTP case here moves a
     * response of a few tens of bytes, so write_response_tls past its first
     * write_tls call -- and the WRITE-DIRECTION park underneath it -- went
     * unexercised through the HTTP twin. 16777358 = a 16 MiB body plus 142
     * bytes of status line and headers (gitea #305 added the fixed-width
     * 37-byte `Date` header -- was 4194408/104 before it), asserted on BOTH
     * sides: the count write_response_tls returned (which the server itself
     * checks against len(serialize_response(r))) and the count the stalled
     * client read back. With SSL_MODE_ENABLE_PARTIAL_WRITE set (gitea #172) the
     * stall produces short write_tls counts, so a neutered remainder loop
     * turns this red. */
    assert_codegen_tls_args_value("tls_http_write_backpressure_loop",
                                  g_tls_fixture_words, 2, 16777358);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_write_response_cumulative_deadline(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #172: write_timeout bounds the whole response even though every
     * write_tls call now moves only one record. */
    assert_codegen_tls_args_value("tls_write_response_cumulative_deadline",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_partial_write_exact_bytes(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #172: SSL_MODE_ENABLE_PARTIAL_WRITE makes write_tls answer short
     * counts; the case checks every byte of a 32 MiB payload arrives and that
     * the server really needed more than one call. */
    assert_codegen_tls_args_value("tls_partial_write_exact_bytes",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_native_tls_read_operands_evaluated_once(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #342: read_tls's session/max operands evaluated from source
     * EXACTLY ONCE, not re-lowered on every re-entry -- an effectful probe
     * counted with an ABSOLUTE expectation (assert_codegen_value), which a
     * plain differential assert_codegen cannot catch (a count the backends
     * happen to share would still agree). */
    assert_codegen_tls_args_value("native_tls_read_operands_evaluated_once",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_native_tls_write_operands_evaluated_once(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #342: the write twin -- write_tls's session/data operands
     * evaluated from source EXACTLY ONCE per call, forced through a real
     * WANT_WRITE re-entry (32 MiB against a silent-for-300ms peer). */
    assert_codegen_tls_args_value("native_tls_write_operands_evaluated_once",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

/* gitea #356 S4 (DEC-B-7): the byte-typed TLS twins, over the SAME fixture
 * and gate as the tls_* pins above -- they skip VISIBLY without a TLS
 * backend or libffi, exactly as those do. */
void
test_codegen_tls_bytes_round_trip(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* read_tls_bytes/write_tls_bytes, every form, a NUL + \xff payload,
     * exact-length accumulate loop with a match-subject timed read: 7 bytes
     * each way = 14. */
    assert_codegen_tls_args_value("tls_bytes_round_trip", g_tls_fixture_words,
                                  2, 14);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}
void
test_codegen_tls_read_bytes_timeout_fires_bounded(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("tls_read_bytes_timeout_fires_bounded",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}
void
test_codegen_tls_write_bytes_timeout_fires_bounded(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value("tls_write_bytes_timeout_fires_bounded",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}
void
test_codegen_native_tls_read_bytes_operands_evaluated_once(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value(
        "native_tls_read_bytes_operands_evaluated_once", g_tls_fixture_words, 2,
        1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}
void
test_codegen_native_tls_write_bytes_operands_evaluated_once(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    assert_codegen_tls_args_value(
        "native_tls_write_bytes_operands_evaluated_once", g_tls_fixture_words,
        2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}
void
test_codegen_native_tls_renamed_native_round_trip(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #359: the read side is a `@native[module="tls",
     * name="read_tls"]` declaration under another name (`tls`'s own
     * `read_tls_bytes`), bound to the identical registry row. At
     * the true "before" baseline (the whole fix reverted) this hits the same
     * `cg_fail` the issue reports. A narrower, half-applied state is also
     * worth knowing (see the .velo case's own doc for the full argument):
     * with only the resolver fixed and the statement CLASSIFIER left reading
     * its old syntactic table, the LET-rhs bind is admitted but the park
     * counter and the emitter's own dispatch disagree, and
     * `emit_native_async_run`'s `state_drift` assertion aborts (SIGABRT)
     * instead of either lowering or declining — which is why both halves of
     * this fix land together. With both applied, this program lowers and
     * answers 1, exactly as native_tls_read_operands_evaluated_once does
     * under the stdlib name — nested-call operands (`_mk_conn_renamed` /
     * `_mk_max_renamed`) included, so a regression back to re-lowering them
     * from source would also be caught here. */
    assert_codegen_tls_args_value("native_tls_renamed_native_round_trip",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_native_tls_renamed_only_eu_typedef_emitted(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    /* gitea #359 review Blocker: node_is_builtin_eu_family's TLS arm
     * (codegen_eq.c) independently read the SAME removed bare-name table
     * tls_park_kind_of's own cheap pre-screen did, and it decides whether
     * the row's `velo_cgeu_*_TlsError` typedef (and the program-wide
     * `velo__err` latch) are emitted at all -- so fixing only tls_park_kind_
     * of let a renamed-only program's gate ADMIT the bind while the
     * generated C referenced a typedef that was never written:
     * `--emit-c` exited 0, then the C failed to compile (`unknown type name
     * 'velo_cgeu_str_TlsError_1'`), reproduced directly before this half of
     * the fix (tls_park_kind_of_resolved) landed. No `read_tls`/etc.
     * spelling appears in this program (it calls `read_tls_bytes`) -- FFI-gated
     * for the same reason tls_park_in_return is (reaching the module at all
     * needs the `@extern` rows), not VELO_TLS_FIXTURE_DIR: a None session
     * needs no certificate, no socket, and no spawn. */
    assert_codegen_tls_value("native_tls_renamed_only_eu_typedef_emitted", 7);
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot reach the tls module");
#endif
}
void
test_codegen_tls_read_timeout_fires_bounded(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #253: a timed read_tls against a silent peer times out bounded
     * (raced against a 50ms marker, never a wall-clock read) and the
     * resulting TlsError is a genuine timeout (last_error_is_timeout()). */
    assert_codegen_tls_args_value("tls_read_timeout_fires_bounded",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_handshake_timeout_fires_bounded(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #481: a timed CLIENT handshake against a peer that accepts TCP
     * and never answers the ClientHello times out bounded (marker race) and
     * the TlsError is a genuine timeout (last_error_is_timeout()). */
    assert_codegen_tls_args_value("tls_handshake_timeout_fires_bounded",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_handshake_timeout_in_stdlib(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #481: the stdlib's TLS handshakes are bounded -- ws_connect_tls
     * (WsError io 1504), httpclient.get (err_timeout) and read_request_tls
     * (408) against peers that never complete a handshake. */
    assert_codegen_tls_args_value("tls_handshake_timeout_in_stdlib",
                                  g_tls_fixture_words, 2, 111);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_serve_source_incremental(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #460 x #257: serve_ready_tls pulls a response_source body one
     * chunk at a time over TLS (each chunk read by the client before the
     * next pull), and a HEAD gets the chunked head with no body. */
    assert_codegen_tls_args_value("tls_serve_source_incremental",
                                  g_tls_fixture_words, 2, 21111);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_http10_streamed_close_delimited(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #485 x #460: an HTTP/1.0 request to a stream and to a source
     * over serve_ready_tls gets a close-delimited body, no chunk frames. */
    assert_codegen_tls_args_value("tls_http10_streamed_close_delimited",
                                  g_tls_fixture_words, 2, 2002);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_serve_source_bytes_large(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #460 x #257: a 256 KiB binary source chunk over serve_ready_tls
     * crosses _write_all_tls's short-count loop (16 TLS records) intact. */
    assert_codegen_tls_args_value("tls_serve_source_bytes_large",
                                  g_tls_fixture_words, 2, 1111);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_write_timeout_fires_bounded(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #330: the write twin -- a timed write_tls against a peer that
     * never reads at all times out bounded, same marker-race proof. */
    assert_codegen_tls_args_value("tls_write_timeout_fires_bounded",
                                  g_tls_fixture_words, 2, 1);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_tls_http_read_timeout_is_408(void)
{
#if defined(VELO_TLS_FIXTURE_DIR)
    /* gitea #253: http.read_request_tls's new read_timeout maps a silent
     * peer to a 408, end to end through the real HTTP parser/writer. */
    assert_codegen_tls_args_value("tls_http_read_timeout_is_408",
                                  g_tls_fixture_words, 2, 2);
#else
    TEST_IGNORE_MESSAGE("no VELO_TLS_FIXTURE_DIR");
#endif
}

void
test_codegen_native_user_task_shadows_tls_read(void)
{
    /* gitea #127 review Should-fix 3: a user task named `read_tls`, with no
     * `from tls import`, must lower and run natively rather than being
     * mistaken for the bespoke `tls` park by a bare-name check. */
    assert_codegen("native_user_task_shadows_tls_read");
}

void
test_codegen_native_tls_shadow_with_genuine_async(void)
{
    /* gitea #127 review Should-fix follow-up: two MORE bare-name readers of
     * node_is_tls_park (node_has_async_impl, task_inst_is_native_impl's
     * top_level_park term) missed the same fix in the first pass. A `read_tls`
     * shadow beside a REAL spawn/await in one Domain body must still lower
     * (the shadow alone, pinned above, never reached this path). */
    assert_codegen("native_tls_shadow_with_genuine_async");
}

void
test_codegen_native_str_of_u8_array(void)
{
    assert_codegen("native_str_of_u8_array");
}

/* gitea #748: sys.has_library, ABSOLUTE on both backends (present alias,
 * missing path, empty spec). */
void
test_codegen_native_sys_has_library(void)
{
    assert_codegen_loaded_pure_out("native_sys_has_library",
                                   "True False False\n");
}

/* gitea #1476: every `sys` row against ABSOLUTE values, on both backends. A
 * shared C core means parity cannot see a binding pointed at the wrong
 * function, so the argument line and the environment are fixed by the test. */
void
test_codegen_native_sys_rows(void)
{
    static char *const words[] = {(char *)"one", (char *)"two"};
#if defined(_WIN32)
    TEST_ASSERT_EQUAL_INT(0, _putenv_s("VELO_SYS_ROWS_SET", "xyz=1"));
#else
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_SYS_ROWS_SET", "xyz=1", 1));
#endif
    assert_codegen_loaded_args_out("native_sys_rows", words, 2,
                                   "2\none\ntwo\nxyz=1\n0\n");
#if defined(_WIN32)
    (void)_putenv_s("VELO_SYS_ROWS_SET", "");
#else
    (void)unsetenv("VELO_SYS_ROWS_SET");
#endif
}

/* gitea #426 DEC-CUDA-5: the cuda helper's cell as a C-string OUT, ABSOLUTE
 * on both backends (a stored pointer, an untouched cell, the bounds). */
void
test_codegen_native_cuda_args_cell_out(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen_out("native_cuda_args_cell_out", "42 abc [] False True\n");
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C runtime");
#endif
}

void
test_codegen_native_str_of_strided_u8_view(void)
{
    /* The VALUE, not only the parity: every string this case checks is spelled
     * out in it, and 0 means every check passed. Under `assert_codegen` alone
     * a neutered contiguity predicate returned the same nonzero on both
     * backends and passed — see assert_codegen_value. */
    assert_codegen_value("native_str_of_strided_u8_view", 0);
}
void
test_codegen_native_num_conversions(void)
{
    assert_codegen("native_num_conversions");
}
void
test_codegen_native_int_bad_string_value(void)
{
    assert_codegen("native_int_bad_string_value");
}
void
test_codegen_native_fstring(void)
{
    assert_codegen("native_fstring");
}
void
test_codegen_native_format_spec(void)
{
    assert_codegen("native_format_spec");
}
void
test_codegen_native_format_spec_radix(void)
{
    assert_codegen("native_format_spec_radix");
}
void
test_codegen_native_format_spec_zeropad_fill(void)
{
    assert_codegen("native_format_spec_zeropad_fill");
}
void
test_codegen_native_fstring_self_doc(void)
{
    assert_codegen("native_fstring_self_doc");
}
void
test_codegen_native_format_bad_radix_type(void)
{
    assert_codegen("native_format_bad_radix_type");
}
void
test_codegen_native_format_fault_msg_spec_char(void)
{
    assert_codegen("native_format_fault_msg_spec_char");
    assert_fault_position("native_format_fault_msg_spec_char",
                          "a: str = format(");
}
void
test_codegen_native_format_fault_msg_type(void)
{
    assert_codegen("native_format_fault_msg_type");
    assert_fault_position("native_format_fault_msg_type", "a: str = format(");
}
void
test_codegen_native_format_fault_msg_width(void)
{
    assert_codegen("native_format_fault_msg_width");
    assert_fault_position("native_format_fault_msg_width", "a: str = format(");
}
void
test_codegen_native_format_fault_msg_int_prec(void)
{
    assert_codegen("native_format_fault_msg_int_prec");
    assert_fault_position("native_format_fault_msg_int_prec",
                          "a: str = format(");
}
void
test_codegen_native_float_str_shortest_values(void)
{
    /* str()/print() of a float renders the SHORTEST round-trip decimal on
     * BOTH backends (gitea #124) — the exact probe table from the design
     * round, each value pinned literally inside the case so a regression to
     * the old fixed-6-significant-digit `%g` cannot pass by both backends
     * merely agreeing with each other. */
    assert_codegen("native_float_str_shortest_values");
    assert_case_vm_int("native_float_str_shortest_values", 1);
}
void
test_codegen_native_float_format_default_matches_str(void)
{
    assert_codegen("native_float_format_default_matches_str");
    assert_case_vm_int("native_float_format_default_matches_str", 1);
}
void
test_codegen_native_float_parse_subnormal(void)
{
    /* float("5e-324") — the smallest subnormal double str() itself renders —
     * both as a COMPILE-TIME literal (typecheck.c) and as a RUNTIME string
     * (cgobj.h / string.c): strtod sets ERANGE for a merely-subnormal
     * nonzero result, which a bare `errno != 0` check misread as a parse
     * failure at both sites before this fix. */
    assert_codegen("native_float_parse_subnormal");
    assert_case_vm_int("native_float_parse_subnormal", 1);
}
void
test_codegen_native_float_str_roundtrip_battery(void)
{
    /* An INDEPENDENT expectation (0 misses), which assert_codegen alone
     * cannot give here: both backends call the SAME shared renderer/parser
     * (formatlang.c's velo_lang_float_shortest_repr, cgobj.h's
     * velo_cg_strtod_ok), so a regression in either would still have the
     * two backends agree with EACH OTHER — just on the wrong answer. */
    assert_codegen_loaded_pure("native_float_str_roundtrip_battery");
    assert_case_vm_int("native_float_str_roundtrip_battery", 0);
}
void
test_codegen_native_float_model_file_roundtrip(void)
{
    /* The DEC-CLS-2 `.vtm` shape itself: weights written as both `.17g` and
     * the plain str() default, read back through open()/lines(), and
     * compared bit-identical. 5 weights * 2 rows = 10. */
    assert_codegen("native_float_model_file_roundtrip");
    assert_case_vm_int("native_float_model_file_roundtrip", 10);
    /* Temp file written into the CWD by the .velo program itself (the
     * language has no file-delete builtin, gitea #149) — removed here,
     * the `velo_model_*.tmp` convention's own pattern. */
    (void)remove("velo_cg_float_model.tmp");
}
void
test_codegen_native_num_parse_from_file_line_alias(void)
{
    /* int(s)/float(s) on a string that ALIASES a File's read buffer (any
     * line from lines()) must parse on the C backend too — found while
     * building the case above: strtod/strtoll on such a pointer walked past
     * the line's own length into whatever the buffer holds next, since
     * velo_cgstr_lit does not copy. i=5, x=0.5 -> 5 + int(0.5*2.0) = 6. */
    assert_codegen("native_num_parse_from_file_line_alias");
    assert_case_vm_int("native_num_parse_from_file_line_alias", 6);
    (void)remove("velo_cg_num_alias.tmp");
}
void
test_codegen_native_num_parse_long_string_no_truncation(void)
{
    /* REVIEW BLOCKER on this same issue: velo_cg_numbuf (cgobj.h) used to
     * copy at most 63 bytes of a string before parsing it and silently
     * DROP the rest, so a numeric string >= 64 bytes whose significant
     * digits come late parsed WRONG on the C backend only — reproduced by
     * the review as float("0"*70 + "1.5") -> VM 1.5, native 0, and
     * int("0"*70 + "42") -> VM 42, native 0. Covers a plain runtime
     * string, the same shape through lines() aliasing, a 200-digit
     * zero-padded int, and a 100-byte float string — the review's own
     * sizes. a=1.5, b=42, c=42, d=1.5 -> 15 + 42 + 42 + 15 = 114. */
    assert_codegen("native_num_parse_long_string_no_truncation");
    assert_case_vm_int("native_num_parse_long_string_no_truncation", 114);
    (void)remove("velo_cg_numbuf_file.tmp");
}
/* libm is the `math` module now, so these three import it — which makes them
 * the first codegen-parity cases to cross a MODULE boundary: the C backend must
 * lower an imported @extern binding (a direct libm call) and an imported velo
 * wrapper over one (math's floor/ceil), and agree with the VM, which reaches
 * the same C through libffi. Two very different routes to one answer. */
void
test_codegen_native_bits_popcount(void)
{
    /* A `@native` stdlib builtin (gitea issue #12). LOADED, not the plain
     * assert_codegen: the case imports, so it needs the module loader — and
     * `bits` is where the declaration that scopes `popcount` lives, since it
     * is deliberately not a global builtin. */
    assert_codegen_loaded("native_bits_popcount");
}

/* rotl's contract, pinned BEFORE the implementation moved from velo to C
 * (gitea issue #12, slice 3) and re-run after. */
void
test_codegen_native_bits_all_ops(void)
{
    /* An ABSOLUTE result alongside the cross-backend diff, because both
     * backends now call the same C and would be wrong together — and it folds
     * in EVERY op, including the four (bswap32/bswap64/bit_reverse/rotr) that
     * a review proved were pinned by nothing while they only appeared in
     * print(). 86 from the five scalar ops, plus 4294967295 + 72057594037927936
     * + INT64_MIN + rotr(255,60). */
    assert_codegen_loaded("native_bits_all_ops");
    assert_case_vm_int("native_bits_all_ops", -9151314438521876411LL);
}

/* `@has_signature(T)` — the guard `@is_function` could not be. */
void
test_codegen_meta_has_signature(void)
{
    assert_codegen("meta_has_signature");
    assert_case_vm_int("meta_has_signature", 0);
}

/* The guarded GENERIC, instantiated with a task value and an int — backlog
 * #77's regression test (see the case's docstring): this shape read freed
 * memory in the checker until the sig table stopped moving (reverting that
 * fix segfaults this binary exactly here). The absolute per-instantiation
 * rows pin fold-per-instantiation — each clone takes its own `@if` arm,
 * which no parity diff can see since both backends fold in the front end. */
void
test_codegen_meta_has_signature_generic(void)
{
    assert_codegen("meta_has_signature_generic");
    assert_case_vm_int("meta_has_signature_generic", 0);
}

/* Async struct methods lower natively (backlog #46): the basic shape, the
 * owner-qualified NAMING collision, and the method->task REACHABILITY chain.
 * Each case's docstring carries what it pins. */
void
test_codegen_async_method(void)
{
    assert_codegen("native_async_method");
    assert_case_vm_int("native_async_method", 0);
}

void
test_codegen_async_method_two_structs(void)
{
    assert_codegen("native_async_method_two_structs");
    assert_case_vm_int("native_async_method_two_structs", 0);
}

void
test_codegen_async_method_calls_task(void)
{
    assert_codegen("native_async_method_calls_task");
    assert_case_vm_int("native_async_method_calls_task", 0);
}

/* The receiver fence's PREMISE, on the VM: a blocked method call mutates the
 * caller's receiver in place (84 = both halves saw the write). The native
 * decline row below is this behavior's twin — the spawn lowering snapshots
 * the receiver, so admitting a self-writing method would silently lose the
 * write against exactly this answer. */
void
test_codegen_async_method_mut_self_vm(void)
{
    assert_case_vm_int("async_method_mut_self_vm", 84);
}

/* Gitea #292: the NATIVE twin of the case just above — struct_param_cross_mode
 * now admits a BORROW when param_is_read_only fails but the body's only
 * further use of self is a direct field write, so this identical program
 * now LOWERS and agrees with the VM (84) instead of declining. */
void
test_codegen_async_method_mut_self(void)
{
    assert_codegen_value("native_async_method_mut_self", 84);
}

/* The removed decline row's own renamed-receiver twin: struct_param_cross_mode
 * keys on the method's first parameter, never the literal `self`. */
void
test_codegen_async_method_mut_self_renamed_receiver(void)
{
    assert_codegen_value("native_async_method_mut_self_renamed_receiver", 84);
}

/* The bare EXPR_STMT root (hoisted_async_call_ok) to a mutating parking
 * method — the receiver-borrow admission is independent of WHICH root
 * position reaches it. */
void
test_codegen_async_method_mut_self_stmt(void)
{
    assert_codegen_value("native_async_method_mut_self_stmt", 6);
}

/* The same borrow inside a `with Domain()` body's LET root. */
void
test_codegen_async_method_mut_self_domain(void)
{
    assert_codegen_value("native_async_method_mut_self_domain", 84);
}

/* The same borrow called repeatedly inside a `for` loop — mutations
 * accumulate across three hidden spawns of the SAME borrowed receiver. */
void
test_codegen_async_method_mut_self_loop(void)
{
    assert_codegen_value("native_async_method_mut_self_loop", 3);
}

/* A mutating parking method with an ORDINARY argument and a return value —
 * the receiver-crossing rule composes with the argument/result crossing
 * rules rather than displacing them. */
void
test_codegen_async_method_mut_self_args_ret(void)
{
    assert_codegen_value("native_async_method_mut_self_args_ret", 30);
}

/* A FALLIBLE parking method with a mutating receiver, called with `!` — the
 * gitea #107 ok-half crossing and the gitea #292 receiver borrow compose. */
void
test_codegen_async_method_mut_self_fallible_bang(void)
{
    assert_codegen_value("native_async_method_mut_self_fallible_bang", 30);
}

/* The issue's own "dispatch to one of several concrete methods, one of
 * which mutates and parks" shape, via protocol dispatch (gitea #133) — the
 * mechanism that actually admits a polymorphic async dispatch natively
 * today (a `match` over a SUM TYPE with a parking arm is a separate,
 * pre-existing, unbuilt limitation — native_async_match_ok's own comment).
 * Calling the dispatched method TWICE proves the borrow reaches through the
 * {tag, obj} velo_cgproto to the SAME underlying struct across both hidden
 * spawns (85 = 42 + 43); a per-call snapshot would answer 84 (41+1 twice,
 * independently) instead. */
void
test_codegen_async_method_mut_self_protocol_dispatch(void)
{
    assert_codegen_value("native_async_method_mut_self_protocol_dispatch", 85);
}

/* Gitea #454: a str minted inside a hidden child and written through a
 * BORROWED receiver must be allocated in the CALLER's arena — before #454 it
 * was a heap-use-after-free (parity alone stayed green; the `borrow_` cases
 * also run under ASan in ctest codegen_parity_asan). One case per caller
 * shape: straight-line, a caller loop, a parking loop in the child, and
 * protocol dispatch. */
void
test_codegen_borrow_recv_str_write(void)
{
    assert_codegen_value("borrow_recv_str_write", 63);
    assert_codegen_value("borrow_recv_str_write_loop", 32);
    assert_codegen_value("borrow_recv_str_write_child_loop", 55);
    assert_codegen_value("borrow_recv_str_write_protocol", 6);
}

/* Gitea #454: the `Client` struct shape — a struct holding a Socket crosses
 * a parking method call (receiver, written through) and a parking task call
 * (argument, read-only) by BORROW; the handle field passed straight to
 * sock_write/sock_read is a read. Also under ASan (codegen_parity_asan). */
void
test_codegen_borrow_handle_struct_client(void)
{
    assert_codegen_value("borrow_handle_struct_client", 42);
}

/* Gitea #454: gitea #292's write-through-a-borrow tier widened from the
 * receiver to every struct parameter, every block context, the aliasing
 * rule (`two(a, a)`), and the List[int]-beside-a-borrow admission. */
void
test_codegen_borrow_struct_arg_rw(void)
{
    assert_codegen_value("borrow_struct_arg_rw", 36);
    assert_codegen_value("borrow_struct_arg_alias", 66);
    assert_codegen_value("borrow_struct_arg_rw_contexts", 6);
    assert_codegen_value("borrow_struct_arg_rw_domain", 2);
    assert_codegen_value("borrow_rw_beside_scalar_list", 66);
}

/* A handle field bound to a local, directly or through an identity call, is
 * a plain alias of the caller's handle under the frame borrow (gitea #967),
 * and a struct list read beside a written borrow borrows too (S2). */
void
test_codegen_borrow_aliases(void)
{
    assert_codegen_value("borrow_handle_field_alias", 42);
    assert_codegen_value("borrow_handle_field_ident", 42);
    assert_codegen_value("borrow_rw_beside_struct_list", 3);
}

/* Gitea #967: a struct a parking callee writes crosses by BORROW in the
 * caller's FRAME (arena, region / Chan / File / Socket pools), whatever the
 * write shape (tests/lang_cases/codegen/50_borrow_frame.velo). Each case
 * also runs under ASan (the `borrow_` corpus of codegen_parity_asan). */
void
test_codegen_borrow_frame(void)
{
    assert_codegen_value("borrow_frame_method", 773);
    assert_codegen_value("borrow_frame_list_growth", 2516);
    assert_codegen_value("borrow_frame_byref_field_replace", 81);
    assert_codegen_value("borrow_frame_nested", 241);
    assert_codegen_value("borrow_frame_field_forward", 323);
    assert_codegen_value("borrow_frame_forward_sync_writer", 185);
    assert_codegen_value("borrow_frame_store_into_borrow", 6650);
    assert_codegen_value("borrow_frame_alias_two_params", 22);
    assert_codegen_value("borrow_frame_local_lambda", 111);
    assert_codegen_value("borrow_s4_read_only_no_copy", 37);
    assert_codegen_value("borrow_s4_read_only_h1_keeps_copy", 8);
    assert_codegen_value("borrow_frame_copied_list_region_dies", 800);
    assert_codegen_value("borrow_direct_beside_list", 31);
    assert_codegen_value("borrow_direct_returns_fresh_list", 25);
    /* Gitea #1387: a result holding a protocol overlaps only what the
     * protocol's satisfiers reach. */
    assert_codegen_value("borrow_protocol_result_receiver", 539);
    assert_codegen_declines("native_sync_call_protocol_result_shared_declines",
                            3);
    assert_codegen_declines("native_sync_call_protocol_field_result_declines",
                            201);
}

/* Gitea #967: what the child mints or adopts while it borrows lands in the
 * caller's pools (a Chan, an awaited result, a received element), and the
 * caller's Domain join keeps a Chan its callee minted; the receiver
 * shapes the fence table below used to decline. */
void
test_codegen_borrow_frame_pools(void)
{
    assert_codegen_value("borrow_frame_chan_field", 7);
    assert_codegen_value("borrow_frame_chan_field_domain", 7);
    assert_codegen_value("borrow_frame_chan_field_spawned_owner", 7);
    assert_codegen_value("borrow_frame_await_store", 5049);
    assert_codegen_value("borrow_frame_recv_store", 33);
    assert_codegen_value("borrow_frame_copied_str_stored", 31);
    assert_codegen_value("borrow_frame_receiver_append", 6);
    assert_codegen_value("borrow_frame_receiver_index_write", 198);
    assert_codegen_value("borrow_frame_receiver_dict_write", 4);
    assert_codegen_value("borrow_frame_receiver_field_method", 18);
}

/* Gitea #967 S2: a List/Set/Dict ARGUMENT written through (or read beside a
 * written borrow) crosses by borrow in the caller's frame. */
void
test_codegen_borrow_container(void)
{
    assert_codegen_value("borrow_container_list_append", 3019);
    assert_codegen_value("borrow_container_dict_set_pop", 392);
    assert_codegen_value("borrow_container_alias_two_params", 22);
    assert_codegen_value("borrow_container_recv_store", 33);
    assert_codegen_value("borrow_frame_writer_keeps_region_slot", 400);
    assert_codegen_value("borrow_frame_sync_called_keeps_region_slot", 1011);
    /* S3: tui.draw in a program with a pipe (term.put parks there). */
    assert_codegen_loaded_pure_value("borrow_tui_draw_pipe", 75);
}

/* Gitea #967: since S2 a List argument beside a written borrow borrows too
 * (read or stored); H2 declines a copied TUPLE that shares a value with the
 * borrow, H1 a written List whose callee returns a list; the generic-twice
 * H1 pins; the give-up case joins normally without a shutdown deadline (its
 * deadline run is codegen_parity_asan's). */
void
test_codegen_borrow_frame_declines(void)
{
    assert_codegen_value("borrow_container_beside_written_struct", 22);
    assert_codegen_value("borrow_container_stored_into_borrow", 11);
    assert_codegen_declines("native_sync_call_copied_tuple_alias_declines", 22);
    /* The flow-precise H1 (gitea #991): a value stored into the borrow and
     * returned still declines; a fresh list of the same type lowers. */
    assert_codegen_declines(
        "native_sync_call_flow_stored_then_returned_declines", 198);
    assert_codegen_value("borrow_flow_returns_fresh_list", 212);
    assert_codegen_declines("native_sync_call_flow_alias_back_declines", 198);
    assert_codegen_declines("native_sync_call_flow_wrapped_store_declines",
                            198);
    assert_codegen_declines("native_sync_call_flow_lambda_result_declines",
                            198);
    assert_codegen_declines("native_sync_call_flow_call_alias_declines", 198);
    assert_codegen_declines("native_sync_call_flow_pattern_shadow_declines",
                            198);
    assert_codegen_declines("native_sync_call_flow_store_in_result_declines",
                            198);
    assert_codegen_declines("native_sync_call_container_result_alias_declines",
                            198);
    assert_codegen_declines("native_sync_call_generic_twice_result_declines",
                            104);
    assert_codegen_declines(
        "native_sync_call_generic_twice_result_swapped_declines", 104);
    assert_codegen_loaded_pure_value("borrow_giveup_frame_str", 1);
    assert_codegen_loaded_pure_value("borrow_giveup_owner_first", 1);
    assert_codegen_loaded_pure_value("borrow_giveup_owner_region_rw", 1);
    assert_codegen_loaded_pure_value("borrow_giveup_owner_region_ro", 1);
    assert_codegen_loaded_pure_value("borrow_giveup_ro_owner_joins", 1);
    assert_codegen_loaded_pure_value("borrow_giveup_rw_under_ro_middle", 1);
}

/* Both backends end at the deadlock settle with the holder still gated, and
 * the settle release frees the parked root's frame (gitea #1025): with no
 * deadline and no suppression, asan_runtime_tier pins the in-process VM half
 * LSan-clean here and codegen_parity_asan the native half. */
void
test_codegen_frame_giveup_settle(void)
{
    assert_codegen_loaded_pure("frame_giveup_never_reopened");
}

/* The fail-closed flow H1 (gitea #991) recognises the deepcopy BUILTIN, not
 * the spelling: a module task named `deepcopy` that returns its argument
 * is no fresh copy, so the callee returning `dc.deepcopy(b.xs)` declines
 * (on the VM it hands back `b.xs` itself). */
void
test_codegen_borrow_flow_module_deepcopy_declines(void)
{
    static const char *const kMod =
        "\"\"\"dc: a task named deepcopy that is not one.\"\"\"\n"
        "\n"
        "task deepcopy(xs: List[int]) -> List[int]:\n"
        "    \"\"\"returns its argument\"\"\"\n"
        "    return xs\n";
    static const char *const kMain = "\"\"\"main\"\"\"\nimport time\n"
                                     "import cg991dc_mod as dc\n"
                                     "\n"
                                     "struct Box:\n"
                                     "    \"\"\"b\"\"\"\n"
                                     "    xs: List[int]\n"
                                     "\n"
                                     "task swap(mut b: Box) -> List[int]:\n"
                                     "    \"\"\"s\"\"\"\n"
                                     "    time.sleep(1ms)\n"
                                     "    b.xs.append(2)\n"
                                     "    return dc.deepcopy(b.xs)\n"
                                     "\n"
                                     "task main() -> int:\n"
                                     "    \"\"\"m\"\"\"\n"
                                     "    mut b: Box = Box([1])\n"
                                     "    mut r: List[int] = swap(b)\n"
                                     "    r[0] = 99\n"
                                     "    return b.xs[0] + r[0]\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("cg991dc", kMod, kMain, &loaded);
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_error_code_t rc = velo_lang_codegen_c(loaded.merged, sink, NULL);
    fclose(sink);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, rc,
                                  "a module `deepcopy` was taken as fresh");
}

/* Gitea #454: a parking method's `List[<struct>]` / `Dict[str|int, <struct>]`
 * argument — its copy helper
 * used to be emitted only for task signatures (uncompilable C). */
void
test_codegen_borrow_method_list_struct_arg(void)
{
    assert_codegen_value("borrow_method_list_struct_arg", 6);
    assert_codegen_value("borrow_method_dict_struct_arg", 121);
}

/* gitea #473: the owning origins a spawn may still move a Socket from, run
 * natively over loopback (also under ASan via codegen_parity_asan). */
void
test_codegen_handle_move_owned_origins(void)
{
    assert_codegen_value("handle_move_owned_origins", 55);
}

/* A mutating receiver that forwards `self` bare into a FURTHER spawn: the
 * spawn snapshots its argument on both backends, so the frame borrow
 * (gitea #967) admits it; 42. */
void
test_codegen_async_method_mut_self_further_spawn_admitted(void)
{
    assert_codegen_value("borrow_async_method_mut_self_further_spawn", 42);
}

/* The receiver fence, ONE ROW PER ESCAPE SPELLING. The first version of this
 * test held a single row (a direct `self.n = ...` write) and stayed green
 * while a review walked FOUR other mutation forms and a renamed receiver
 * straight past the fence — each a measured silent VM/native divergence of
 * exactly the class the fence exists for. Every row here reproduces one of
 * those escapes (or the `+=` root, whose failure mode was uncompilable C
 * from the nested-call gate); a fence change that re-admits any of them
 * fails its row. The VM's shared-receiver behavior these protect is pinned
 * as async_method_mut_self_vm (84). */
/* The await-in-expression widening (the post-#65 friction gate): the binop
 * form, the operand-ORDER pin (await left of a `-`), and the match-scrutinee
 * form. Each case's docstring carries the evaluation-order invariant. */
void
test_codegen_domain_binop_await(void)
{
    assert_codegen("native_domain_binop_await");
    assert_case_vm_int("native_domain_binop_await", 0);
}

/* THE MULTI-AWAIT WIDENING (the persisted-slot machinery): each case's
 * docstring carries which half of the mechanism it pins — slot persistence
 * across the later parks, per-await substitution identity (operand order
 * with non-commutative ops), the union's float member, and the match
 * scrutinee form. All compiled AND run against the VM. */
void
test_codegen_multi_await_expr(void)
{
    assert_codegen("native_multi_await_expr");
    assert_case_vm_int("native_multi_await_expr", 0);
}

void
test_codegen_multi_await_three_mixed(void)
{
    assert_codegen("native_multi_await_three_mixed");
    assert_case_vm_int("native_multi_await_three_mixed", 0);
}

void
test_codegen_multi_await_float(void)
{
    assert_codegen("native_multi_await_float");
    assert_case_vm_int("native_multi_await_float", 0);
}

void
test_codegen_multi_await_match(void)
{
    assert_codegen("native_multi_await_match");
    assert_case_vm_int("native_multi_await_match", 0);
}

/* THE SELECT-ARM UNIFICATION: arm bodies lower through the walker, so a
 * park in an arm is a resume state and a fail/`!` escape emits the Domain
 * join. The escape case's pin is the printed ORDER ("sibling done" before
 * the error code) — the old lowering silently orphaned the sibling, the
 * measured HEAD-era divergence. */
void
test_codegen_select_arm_parks(void)
{
    assert_codegen("native_select_arm_parks");
    assert_case_vm_int("native_select_arm_parks", 0);
}

void
test_codegen_select_arm_tryprop_ok(void)
{
    assert_codegen("native_select_arm_tryprop_ok");
    assert_case_vm_int("native_select_arm_tryprop_ok", 0);
}

void
test_codegen_select_arm_tryprop_escapes(void)
{
    assert_codegen("native_select_arm_tryprop_escapes");
    assert_case_vm_int("native_select_arm_tryprop_escapes", 0);
}

void
test_codegen_select_arm_send(void)
{
    assert_codegen("native_select_arm_send");
    assert_case_vm_int("native_select_arm_send", 7);
}

/* #52's BOUNDED twin, order-observing: the whole point of the send PARK is
 * backpressure, visible only in the F/S interleaving (values and totals
 * are identical without it — measured, and two value probes passed against
 * the parkless lowering). assert_codegen diffs FULL stdout against the VM,
 * so the interleaving is the pin. */
void
test_codegen_recv_forwarder_bounded(void)
{
    assert_codegen("native_recv_forwarder_bounded");
    assert_case_vm_int("native_recv_forwarder_bounded", 0);
}

void
test_codegen_recv_forwarder_bounded_inline(void)
{
    assert_codegen("native_recv_forwarder_bounded_inline");
    assert_case_vm_int("native_recv_forwarder_bounded_inline", 0);
}

void
test_codegen_recv_forwarder_bounded_byref(void)
{
    assert_codegen("native_recv_forwarder_bounded_byref");
    assert_case_vm_int("native_recv_forwarder_bounded_byref", 0);
}

/* THE RETURN-IN-ARM JOINT LIFT: both backends' fences lifted together.
 * Each case's join is pinned by sibling print ORDER. */
void
test_codegen_select_arm_return(void)
{
    assert_codegen("native_select_arm_return");
    assert_case_vm_int("native_select_arm_return", 0);
}

void
test_codegen_select_arm_return_timeout(void)
{
    assert_codegen("native_select_arm_return_timeout");
    assert_case_vm_int("native_select_arm_return_timeout", 0);
}

/* NEGATIVE explicit enum values (the #31 sentinel sweep's pins): the
 * capability the stdlib's signed TaskPriority depends on. */
void
test_codegen_enum_negative_values(void)
{
    assert_codegen("native_enum_negative_values");
    assert_case_vm_int("native_enum_negative_values", 0);
}

void
test_codegen_enum_negative_match(void)
{
    assert_codegen("native_enum_negative_match");
    assert_case_vm_int("native_enum_negative_match", 0);
}

/* THE DEFERRED GATE FROM THE LANGUAGE: ordering-pinned (the case's
 * docstring says why a parity diff alone cannot pin a shared-core
 * native). */
void
test_codegen_deferred_gate_lang(void)
{
    /* The case IMPORTS (`from velo.core import ...`), so it goes through the
     * real loader — and the _pure form, because `velo.core` binds only
     * `@native` rows (no FFI): the gated helper would silently IGNORE
     * this pin on exactly the configurations `@native` exists for (MSVC,
     * EXTERN=OFF). This differential half pins backend AGREEMENT; the
     * ABSOLUTE ordering pin is examples/deferred_gate.velo's ordered
     * regex row — a shared-core native inverts identically on both sides
     * and a diff cannot see it (review-measured with the gate neutered:
     * this case alone stayed green). */
    assert_codegen_loaded_pure("native_deferred_gate_lang");
}

/* THE 8-BAND LADDER (gitea #31): the new bands' ORDER around the old
 * three, pinned by stdout (spawn order deliberately reversed). */
void
test_codegen_priority_eight_bands(void)
{
    assert_codegen("native_priority_eight_bands_order");
    assert_case_vm_int("native_priority_eight_bands_order", 0);
}

/* A CALL runs in its caller's band, not the callee's `@priority` (gitea
 * #999): the hidden child of a parking call neither takes the callee's band
 * nor drops the caller's. Absolute values, since the gate is one C core. */
void
test_codegen_call_runs_in_caller_band(void)
{
    assert_codegen_loaded_pure_value("native_call_ignores_callee_priority", 2);
    assert_codegen_loaded_pure_value("native_call_runs_in_caller_band", 11);
    /* ...and a set_priority in the callee re-bands the caller, either way
     * (gitea #1024). */
    assert_codegen_loaded_pure_value("native_call_set_priority_rebands_caller",
                                     11);
    assert_codegen_loaded_pure_value("native_call_set_priority_lifts_caller",
                                     21);
    /* ...and a callee of a DEFERRED caller that closed the gate starts in the
     * caller's slice, the gate holding it only past its first park or yield
     * (gitea #1035). */
    assert_codegen_loaded_pure_value("native_call_starts_past_closed_gate",
                                     111);
    assert_codegen_loaded_pure_value(
        "native_call_nested_starts_past_closed_gate", 1111);
    assert_codegen_loaded_pure_value("native_call_yield_past_closed_gate", 111);
    assert_codegen_loaded_pure_value(
        "native_call_starts_before_background_sibling", 12);
}

void
test_codegen_domain_await_left(void)
{
    assert_codegen("native_domain_await_left");
    assert_case_vm_int("native_domain_await_left", 0);
}

void
test_codegen_domain_await_scrutinee(void)
{
    assert_codegen("native_domain_await_scrutinee");
    assert_case_vm_int("native_domain_await_scrutinee", 0);
}

/* THE SHAPE THAT STARTED THE ARITY WORK: an `-> i32` with an `Out[i32]`,
 * whose two values share one type. That derived return is a UNIFORM tuple --
 * runtime-identical to a list, so it does NOT lower as the per-shape
 * by-value CT_TUPLE. It DECLINED until gitea #747; the wrapper now returns
 * the slot list the backend gives every uniform tuple, built from the C
 * result AND the out.
 *
 * The invariant behind it is pinned on hand-built descriptors too
 * (test_tc_type_value_count_ignores_representation): representation and
 * arity are independent. Asking the ctype "is this more than one value"
 * answered ONE for these two, and the wrapper silently dropped the C result
 * -- the bug this whole accessor exists to prevent. Here the pairing is
 * pinned on a real program: the wrapper builds a TWO-element list (the
 * values themselves are extern_abi_out_uniform's, run on both backends). */
void
test_codegen_extern_out_uniform_lowers(void)
{
    static const struct {
        const char *why;
        const char *src;
    } rows[] = {
        {"a FLOAT C return beside an Out[f64] — two values, one type",
         "\"\"\"m\"\"\"\n"
         "@extern[header=\"<math.h>\", name=\"modf\", lib=\"m\"]\n"
         "task c_modf(x: f64, ip: Out[f64]) -> f64\n"
         "task main() -> int:\n    \"\"\"d\"\"\"\n"
         "    frac, ipart = c_modf(3.75)\n"
         "    return int(frac * 100.0) + int(ipart)\n"},
        {"an INT C return beside an Out[i32] — the common C signature",
         "\"\"\"m\"\"\"\n"
         "@extern[header=\"h.h\", name=\"probe\", lib=\"x\"]\n"
         "task c_probe(a: i32, p: Out[i32]) -> i32\n"
         "task main() -> int:\n    \"\"\"d\"\"\"\n"
         "    rc, v = c_probe(1)\n"
         "    return int(rc) + int(v)\n"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks),
            rows[i].why);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_parse(&toks, &prog, NULL), rows[i].why);
        /* The CHECKER accepts it — the derived signature is well-formed. */
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_lang_typecheck(prog, NULL), rows[i].why);
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t rc = velo_lang_codegen_c(prog, sink, NULL);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, rows[i].why);
        /* Both values reach the list: the C result AND the out. */
        TEST_ASSERT_EQUAL_INT(0, fseek(sink, 0, SEEK_SET));
        static char text[1 << 16];
        errno = 0;
        size_t got = fread(text, 1, sizeof text - 1, sink);
        TEST_ASSERT_EQUAL_INT(0, ferror(sink));
        text[got] = '\0';
        fclose(sink);
        const char *list = strstr(text, "return velo_cglist_i64_new(");
        TEST_ASSERT_NOT_NULL_MESSAGE(list, rows[i].why);
        const char *end = strstr(list, "}, 2);");
        TEST_ASSERT_NOT_NULL_MESSAGE(end, rows[i].why);
        const char *r = strstr(list, "velo__r");
        const char *o = strstr(list, "velo__o1");
        TEST_ASSERT_TRUE_MESSAGE(r != NULL && r < end, rows[i].why);
        TEST_ASSERT_TRUE_MESSAGE(o != NULL && o < end && r < o, rows[i].why);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* The ORDER FENCE, one row per class the substitution must refuse: the VM
 * evaluates an expression's left part BEFORE the mid-expression park, the
 * native lowering evaluates everything AFTER — so a call (its effects would
 * fire on the wrong side), a by-ref read (a VM child sharing the object can
 * mutate it mid-park), a LET (its C local would die with the transient's
 * scope), and a compound op with a computed rhs all decline. (The old
 * two-await row was RETIRED by the multi-await persisted-slot widening;
 * its replacements are the duplicate-future row — conservatism about the
 * mint lifecycle — and the VELO_CG_MAX_EXPR_AWAITS cap row.) */
void
test_codegen_await_expr_order_declines(void)
{
    static const struct {
        const char *why;
        const char *src;
    } rows[] = {
        {"a CALL before the await — MEASURED with the fence planted off: "
         "the VM prints note,child,21 (note before its mid-expression park), "
         "native prints child,note,21 (the call evaluates after the park)",
         "\"\"\"m\"\"\"\nimport time\n"
         "task slow(x: int) -> int:\n    \"\"\"d\"\"\"\n"
         "    time.sleep(1)\n    print(\"child\")\n    return x * 2\n\n"
         "task note() -> int:\n    \"\"\"d\"\"\"\n"
         "    print(\"note\")\n    return 1\n\n"
         "task main() -> int:\n    \"\"\"e\"\"\"\n"
         "    mut r: int = 0\n"
         "    with Domain() as d:\n"
         "        h = spawn slow(10) inside d\n"
         "        r = note() + await h\n"
         "    return r\n"},
        {"an INDEX read before the await (a sharing VM child can mutate the "
         "list mid-park)",
         "\"\"\"m\"\"\"\nimport time\n"
         "task slow(x: int) -> int:\n    \"\"\"d\"\"\"\n"
         "    time.sleep(1)\n    return x * 2\n\n"
         "task main() -> int:\n    \"\"\"e\"\"\"\n"
         "    xs: List[int] = [5]\n    mut r: int = 0\n"
         "    with Domain() as d:\n"
         "        h = spawn slow(10) inside d\n"
         "        r = xs[0] + await h\n"
         "    return r\n"},
        {"the SAME future awaited twice in one expression (the "
         "one-await-per-mint rule, enforced as conservatism — a review "
         "plant measured the dup shape agreeing today, but the mint "
         "lifecycle may change under it; the multi-await widening admits "
         "two DISTINCT futures, which is what retired the old two-await "
         "row)",
         "\"\"\"m\"\"\"\nimport time\n"
         "task slow(x: int) -> int:\n    \"\"\"d\"\"\"\n"
         "    time.sleep(1)\n    return x * 2\n\n"
         "task main() -> int:\n    \"\"\"e\"\"\"\n"
         "    mut r: int = 0\n"
         "    with Domain() as d:\n"
         "        h = spawn slow(10) inside d\n"
         "        r = await h + await h\n"
         "    return r\n"},
        {"MORE awaits than the persisted-slot ceiling "
         "(VELO_CG_MAX_EXPR_AWAITS = 4; five distinct futures decline with "
         "the named row rather than growing the subst seam unboundedly)",
         "\"\"\"m\"\"\"\n"
         "task one() -> int:\n    \"\"\"d\"\"\"\n"
         "    return 1\n\n"
         "task main() -> int:\n    \"\"\"e\"\"\"\n"
         "    mut r: int = 0\n"
         "    with Domain() as d:\n"
         "        a = spawn one() inside d\n"
         "        b = spawn one() inside d\n"
         "        c = spawn one() inside d\n"
         "        e = spawn one() inside d\n"
         "        f = spawn one() inside d\n"
         "        r = await a + await b + await c + await e + await f\n"
         "    return r\n"},
        {"a SHORT-CIRCUIT operator around the await — MEASURED with the "
         "kind-whitelist fence: the VM never evaluates the awaited side of a "
         "True `flag or ...` (prints after,child), while the lowering always "
         "parks (child,after); only the op allow-list refuses it",
         "\"\"\"m\"\"\"\nimport time\n"
         "task slow(x: int) -> int:\n    \"\"\"d\"\"\"\n"
         "    time.sleep(1)\n    print(\"child\")\n    return x * 2\n\n"
         "task main() -> int:\n    \"\"\"e\"\"\"\n"
         "    flag: bool = True\n    mut b: bool = False\n"
         "    with Domain() as d:\n"
         "        h = spawn slow(10) inside d\n"
         "        b = flag or await h > 0\n"
         "    if b:\n        return 1\n    return 0\n"},
        {"a FALLIBLE operator before the await — MEASURED: `10 // z` with "
         "z == 0 faults BEFORE the park on the VM (child never prints) and "
         "after the child ran natively; the fault is an effect on the wrong "
         "side of the park, refused by the same op allow-list",
         "\"\"\"m\"\"\"\nimport time\n"
         "task slow(x: int) -> int:\n    \"\"\"d\"\"\"\n"
         "    time.sleep(1)\n    print(\"child\")\n    return x * 2\n\n"
         "task main() -> int:\n    \"\"\"e\"\"\"\n"
         "    z: int = 0\n    mut r: int = 0\n"
         "    with Domain() as d:\n"
         "        h = spawn slow(10) inside d\n"
         "        r = 10 // z + await h\n"
         "    return r\n"},
        {"a LET binding around the await (its C local would die with the "
         "transient's scope; the persisted-binding path is the recorded "
         "next widening)",
         "\"\"\"m\"\"\"\nimport time\n"
         "task slow(x: int) -> int:\n    \"\"\"d\"\"\"\n"
         "    time.sleep(1)\n    return x * 2\n\n"
         "task main() -> int:\n    \"\"\"e\"\"\"\n"
         "    mut r: int = 0\n"
         "    with Domain() as d:\n"
         "        h = spawn slow(10) inside d\n"
         "        v: int = r + await h\n"
         "        r = v\n"
         "    return r\n"},
        {"a COMPOUND assign with a computed rhs around the await (only the "
         "plain `=` root is admitted; `t += await h` alone has its own arm)",
         "\"\"\"m\"\"\"\nimport time\n"
         "task slow(x: int) -> int:\n    \"\"\"d\"\"\"\n"
         "    time.sleep(1)\n    return x * 2\n\n"
         "task main() -> int:\n    \"\"\"e\"\"\"\n"
         "    mut r: int = 5\n"
         "    with Domain() as d:\n"
         "        h = spawn slow(10) inside d\n"
         "        r += 1 + await h\n"
         "    return r\n"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks),
            rows[i].why);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_parse(&toks, &prog, NULL), rows[i].why);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_lang_typecheck(prog, NULL), rows[i].why);
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t rc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, rc, rows[i].why);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* `!` escaping a Domain (#42b): the error edge joins-and-interleaves (the
 * printed order is the pin), and the ok path binds and falls through. */
void
test_codegen_tryprop_escape(void)
{
    assert_codegen("native_tryprop_escape_joins_and_interleaves_defers");
    assert_case_vm_int("native_tryprop_escape_joins_and_interleaves_defers", 3);
    assert_codegen("native_tryprop_escape_ok_path");
    assert_case_vm_int("native_tryprop_escape_ok_path", 0);
}

/* gitea #148: a bare expression-statement postfix `!` — `f(...) !` with no
 * binding — lowers natively. Reuses native_tryprop_root_ok (the SAME
 * predicate the LET/ASSIGN/RETURN roots already lower through), so a
 * discarded root admits exactly what a bound one does — ok path (the side
 * effect is observed, the value discarded) and err path (propagates to the
 * caller's own union, matched by main). */
void
test_codegen_bare_tryprop_stmt(void)
{
    assert_codegen("native_bare_tryprop_stmt_ok");
    assert_case_vm_int("native_bare_tryprop_stmt_ok", 42);
    assert_codegen("native_bare_tryprop_stmt_err");
    assert_case_vm_int("native_bare_tryprop_stmt_err", -1);
}

/* Every block context a bare `!` statement can appear in, beside the plain
 * ok/err pair above: a `for` loop body (propagates mid-loop), a `with
 * Domain()` body (the escape-join walker must still run), and an
 * already-async task's own non-parking bare `!` (falls through to the
 * ordinary sync statement bridge inside the state machine). */
void
test_codegen_bare_tryprop_stmt_contexts(void)
{
    assert_codegen("native_bare_tryprop_stmt_loop");
    assert_case_vm_int("native_bare_tryprop_stmt_loop", -1);
    assert_codegen("native_bare_tryprop_stmt_domain");
    assert_case_vm_int("native_bare_tryprop_stmt_domain", 0);
    assert_codegen("native_bare_tryprop_stmt_async_sync_callee");
    assert_case_vm_int("native_bare_tryprop_stmt_async_sync_callee", 0);
}

/* gitea #148's PARKING-callee composition: a bare `!` over an effectively-
 * async callee is the discarded twin of the #107 sync-call-to-async TRYPROP
 * root (`x = f() !`) — the same spawn+park+hidden-union-temp machinery,
 * keyed on the CALLEE's name since there is no binding. Ok and err paths,
 * plus a struct ok half discarded twice in a row (ASan-clean per
 * tools/parity-asan.sh — no leak from the discarded region). */
void
test_codegen_bare_tryprop_stmt_parking_callee(void)
{
    assert_codegen("native_bare_tryprop_stmt_parking_callee_ok");
    assert_case_vm_int("native_bare_tryprop_stmt_parking_callee_ok", 0);
    assert_codegen("native_bare_tryprop_stmt_parking_callee_err");
    assert_case_vm_int("native_bare_tryprop_stmt_parking_callee_err", -1);
    assert_codegen("native_bare_tryprop_stmt_struct_ok_discarded");
    assert_case_vm_int("native_bare_tryprop_stmt_struct_ok_discarded", 7);
}

/* A PARKING callee's bare `!` INSIDE a `with Domain()` body — once a
 * decline pin (the composition of gitea #148's discarded-callee-async arm
 * with the Domain-body escape-join walker was not built), GRADUATED by gitea
 * #474: the walker's TRYPROP arm hoists the parking operand, then composes
 * the ordinary Domain `!` edge. Both halves run: the ok path (0) and the
 * error path leaving the Domain past a still-running child (-1). */
void
test_codegen_bare_tryprop_stmt_parking_in_domain(void)
{
    assert_codegen_value(
        "native_bare_tryprop_stmt_parking_callee_in_domain_lowers", 0);
    assert_codegen_value(
        "native_bare_tryprop_stmt_parking_callee_in_domain_err", -1);
}

/* gitea #130: a BOUND sync-call-to-async TRYPROP root (`r: T = f() !`) in a
 * loop body used to pass async_branch_ok's gate with NO --why-not-native
 * line at all (its generic plain-statement fallback admits the shape) and
 * fail only at emission with a generic, unnamed catch-all
 * ("unsupported async construct in a branch / Domain body") -- invisible to
 * the flag the project exists to make this kind of gap diagnosable with.
 * The gate now declines it explicitly, through the same shared predicate
 * (stmt_is_async_call_root) the task-top statement walk uses. The VM runs
 * it fine; assert_codegen_declines pins exactly that: VM succeeds with the
 * expected value, native declines -- it does NOT by itself prove the
 * decline is NAMED (the old, pre-fix behaviour also made codegen_c fail
 * overall, just via the unnamed emission catch-all, so this assertion
 * alone has no teeth against this specific regression). The
 * --why-not-native trace naming -- the actual bug -- is pinned as a system
 * test (why_not_native_tryprop_loop_root, tests/system/run_tests.py),
 * teeth-checked with tools/teeth_run.sh. */
void
test_codegen_sync_call_async_tryprop_loop_declines(void)
{
    /* GRADUATED by gitea #474: now lowers (6, both backends). */
    assert_codegen_value("native_sync_call_async_tryprop_loop_lowers", 6);
}

/* gitea #130 review: the identical shape nested in a loop INSIDE a `with
 * Domain()` -- domain_branch_ok's own CG_STMT_TRYPROP_ROOT arm had the same
 * gap, and worse: it admitted with no check at all, and the emitter
 * produced C that does not compile (an implicit function declaration)
 * rather than merely failing to lower. Same fix, same predicate, same
 * assert_codegen_declines shape. */
void
test_codegen_sync_call_async_tryprop_domain_loop_declines(void)
{
    /* GRADUATED by gitea #474: now lowers (6, both backends). */
    assert_codegen_value("native_sync_call_async_tryprop_domain_loop_lowers",
                         6);
}

/* gitea #148 REVIEW BLOCKER 1 (MEASURED DIVERGENCE): a discarded sync `!`'s
 * error edge inside a `with Domain()` body must still join every open
 * scope's spawned children (and run their defer/errdefer bodies) before the
 * caller observes the error — emit_async_branch's escape `prop` detection
 * had no arm for the parser's real EXPR_STMT-wrapped spelling of a bare
 * `!`, so this composition fell through to the plain sync TRYPROP preamble
 * (an unconditional `goto velo__terminate`, no join at all) and a spawned,
 * still-sleeping child was silently abandoned. assert_codegen's full-stdout
 * differential IS the pin: before the fix, native's captured output omits
 * the child's "child printed" line entirely (the process exits before the
 * child ever resumes from its sleep), which fails the string comparison
 * against the VM oracle outright. The ok-path twin proves the fix touches
 * only the error edge; the errdefer twin proves the newly-reached
 * emit_async_exit_edge call still interleaves defer bodies per scope
 * exactly as the `fail` escape's own pin
 * (native_fail_escape_runs_errdefers_per_scope) already established. */
void
test_codegen_bare_tryprop_stmt_domain_joins_child(void)
{
    assert_codegen("native_bare_tryprop_stmt_domain_err_joins_child");
    assert_case_vm_int("native_bare_tryprop_stmt_domain_err_joins_child", -1);
    assert_codegen("native_bare_tryprop_stmt_domain_ok_joins_child");
    assert_case_vm_int("native_bare_tryprop_stmt_domain_ok_joins_child", 0);
    assert_codegen("native_bare_tryprop_stmt_domain_err_runs_errdefer");
    assert_case_vm_int("native_bare_tryprop_stmt_domain_err_runs_errdefer", -1);
}

/* gitea #148 REVIEW BLOCKER 2 (audit of #169's original convention): a bare
 * DISCARDED parking call's hidden future/union temp used to key on the
 * bare callee NAME alone, which collides two DIFFERENT declarations that
 * happen to share a spelling (a free task and a struct method) onto the
 * SAME struct field. Fixed by inline_discard_call_key, which folds the
 * call's own source position into the key — applied uniformly to both
 * roles, though (teeth-checked, see the .velo case's own comment) only the
 * UNION role was ever actually exploitable: a `fut`-role temp is always
 * `velo_future_t *` regardless of payload type, so a shared name there was
 * never a shared LAYOUT, only a shared (and always safely sequential)
 * pointer field — first match wins the type ONLY for the union role
 * (find_tryprop_root_union_type), so THAT is where the second occurrence
 * used to read its parked result through the first's layout. Four shapes,
 * matching the review's own pin list plus its #169 audit:
 *   - #169's own no-`!` convention: a bool-returning free task and an
 *     int-returning method sharing a name, each discarded once — MEASURED
 *     SAFE even under the old name-only key (a future field's type never
 *     varies), still re-keyed for uniformity;
 *   - Blocker 2 ITSELF: the identical shape through a bare discarded `!`
 *     instead — this is the one that actually collided a `bool ! E` union
 *     onto an `int ! E` one before the fix;
 *   - the identical callee discarded twice in a row (whether the two
 *     occurrences share one temp or each gets its own, neither may read the
 *     other's stale result);
 *   - one bound (LET, gitea #107's ordinary binding-name key) plus one
 *     discarded (this fix's call-site key) occurrence of the same callee,
 *     proving the two naming conventions never alias each other. */
void
test_codegen_discard_call_name_collision(void)
{
    assert_codegen("native_discard_call_name_collision_bool_int");
    assert_case_vm_int("native_discard_call_name_collision_bool_int", 41);
    assert_codegen("native_discard_tryprop_name_collision_bool_int");
    assert_case_vm_int("native_discard_tryprop_name_collision_bool_int", 41);
    assert_codegen("native_discard_call_same_callee_twice");
    assert_case_vm_int("native_discard_call_same_callee_twice", 3);
    assert_codegen("native_discard_call_bound_and_discarded_mix");
    assert_case_vm_int("native_discard_call_bound_and_discarded_mix", 50);
}

/* gitea #148 REVIEW FIX 2: (line, col) alone, the fix Blocker 2 above landed,
 * still collides — a MACRO expansion is not written by hand.
 * `velo_ast_stamp_position` (typecheck.c, `macro_expand`) stamps a macro's
 * WHOLE cloned template subtree to its ONE invocation position, so two
 * DIFFERENT discard statements spliced from a SINGLE expansion share the
 * IDENTICAL (line, col) — reproducing Blocker 2's leak THROUGH the (line,
 * col) fix. Fixed by folding in a third component, an occurrence ordinal
 * counted over a canonical pre-order walk of the enclosing task's body
 * (inline_discard_call_key's doc has the full argument). assert_codegen_value
 * (not the plain assert_codegen + assert_case_vm_int pair the collision
 * family above uses) is deliberate here: it is the SAME differential PLUS an
 * absolute VM value, matching how the review's own repro was verified
 * (`tools/parity.sh` result '41'), and codegen_parity_asan (this suite's ASan
 * sibling) runs the identical corpus with LeakSanitizer live, which is what
 * actually caught the Blocker-2-through-the-fix leak — an unsanitized run
 * prints the right answer regardless (teeth-checked by reverting the
 * occurrence ordinal in a scratch copy: `tools/parity-asan.sh` reports the
 * SAME `velo_region_create` / `..._mix_run` leak signature the review
 * originally measured for five of the six shapes below — the sixth is
 * measured SAFE even reverted, see its own case comment). Six shapes:
 *   - the review's own repro, two discards (free task / method, `!`-wrapped,
 *     bool vs int ok half) spliced from ONE expansion;
 *   - a THREE-WAY variant adding a non-`!` hoisted discard (gitea #169's
 *     shape) alongside the same collision pair, all sharing one position;
 *   - the SAME macro expanded TWICE in one task, at two DIFFERENT call
 *     sites — proves the occurrence ordinal is scoped PER (line, col) group,
 *     not a single counter for the whole task;
 *   - the SAME macro expanded once each in TWO DIFFERENT tasks — proves the
 *     occurrence walk's root is each task's OWN body, never a sibling
 *     task's;
 *   - the collision pair living inside an `@if` live arm — proves the fix
 *     needs no special case for a statement the FRONT END spliced into the
 *     block before codegen ever walked it;
 *   - the OTHER key-generating shape, a `match g(x):` SUBJECT hoist (gitea
 *     #167, emit_goto_match_subject's call_hoist branch — a different
 *     emitter than the TRYPROP-discard dispatch the other five shapes
 *     exercise) colliding with a same-name method's bare discard, both
 *     spliced from one expansion — MEASURED SAFE even pre-fix (both sides
 *     are FUTURE-role temps, never the UNION role Blocker 2 actually
 *     exploited), pinned for uniformity and to cover call_hoist's own
 *     occurrence-walk call site. */
void
test_codegen_discard_call_macro_expansion_collision(void)
{
    assert_codegen_value("native_discard_call_macro_expansion_collision", 41);
    assert_codegen_value("native_discard_call_macro_expansion_three_way", 41);
    assert_codegen_value("native_discard_call_macro_expansion_twice_in_task",
                         102);
    assert_codegen_value("native_discard_call_macro_expansion_two_tasks", 102);
    assert_codegen_value("native_discard_call_macro_expansion_if_arm", 41);
    assert_codegen_value("native_discard_call_macro_match_hoist_collision", 27);
}

/* The name-collision parity pin: a sync method beside a same-named spawned
 * free task must compile AND agree — see the case's docstring for the
 * driver-arm independence rule it guards. */
void
test_codegen_async_method_task_name_collision(void)
{
    assert_codegen("native_method_task_name_collision");
    assert_case_vm_int("native_method_task_name_collision", 0);
}

/* The SYNC-task spelling — the one that failed twice in review (see the
 * case's docstring); the async sibling cannot fail for the include half.
 * The strstr half pins the RESOLVER (node_spawns_decl: a spawn resolves to
 * a declaration, and a resolver never returns a method — the textual
 * name-match it replaced could), which the parity half alone cannot see:
 * with the root fix planted off, the include-latch BELT keeps the emitted C
 * compiling and parity green while a dead velo_user_A_tick_run rides along —
 * measured, 2 occurrences with the root fix off, 0 with it on. Without this
 * assertion a future reader could delete the root fix as redundant with the
 * belt and the whole suite would stay green. */
void
test_codegen_async_method_task_name_collision_sync(void)
{
    assert_codegen("native_method_task_name_collision_sync");
    assert_case_vm_int("native_method_task_name_collision_sync", 0);

    char *src = velo_case("codegen", "native_method_task_name_collision_sync");
    TEST_ASSERT_NOT_NULL(src);
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    char *buf = NULL;
    size_t len = 0;
    FILE *mem = velo_open_memstream(&buf, &len);
    TEST_ASSERT_NOT_NULL(mem);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lang_codegen_c(prog, mem, NULL));
    velo_close_memstream(mem, &buf, &len);
    TEST_ASSERT_NULL_MESSAGE(
        strstr(buf, "velo_user_A" VELO_MANGLE_JOINT_MEMBER
                    "tick" VELO_MANGLE_JOINT_INTERNAL "run"),
        "a sync method name-colliding with a spawned task grew a phantom "
        "run_fn: the spawn classification name-matched instead of RESOLVING "
        "(node_spawns_decl regressed to text)");
    free(buf);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
    free(src);
}

/* The GRADUATED direct collisions (the leak-list divergence the reserved
 * member joint ___S___ closed): a free task named A_tick beside struct A's
 * method tick, and a free task Color_RED beside enum Color's member RED —
 * each used to be a duplicate C symbol (VM answered, C did not compile). */
void
test_codegen_member_joint_task_collision_legal(void)
{
    assert_codegen("native_member_joint_task_collision");
}

/* Separate function, deliberately: Unity aborts a test on its first failing
 * assert, so two cases in one function leave the second unprovable by a
 * teeth-check (the review had to reorder them in a copy to see the enum
 * half fail at HEAD). */
void
test_codegen_member_joint_enum_collision_legal(void)
{
    assert_codegen("native_member_joint_enum_collision");
}

/* The internal joint ___I___ (gitea #1040): a task beside the names its run
 * function, task type and thunk record were minted as, and a struct beside
 * the name of its copy worker. Each was a duplicate C symbol. */
void
test_codegen_internal_joint_run_collision_legal(void)
{
    assert_codegen_loaded_pure_value("native_internal_joint_run_collision", 15);
}

void
test_codegen_internal_joint_copy_collision_legal(void)
{
    assert_codegen_loaded_pure_value("native_internal_joint_copy_collision", 3);
}

void
test_codegen_internal_joint_generic_copy_collision_legal(void)
{
    assert_codegen_loaded_pure_value(
        "native_internal_joint_generic_copy_collision", 3);
}

/* The type-shape families of the internal joint (gitea #1046): a name minted
 * from a function type, a tuple shape, a generator or a struct set beside a
 * user name that spelled it with the plain suffix. */
void
test_codegen_internal_joint_fn_copy_collision_legal(void)
{
    assert_codegen_loaded_pure_value("native_internal_joint_fn_copy_collision",
                                     3);
}

void
test_codegen_internal_joint_tuple_collision_legal(void)
{
    assert_codegen_loaded_pure_value("native_internal_joint_tuple_collision",
                                     31);
}

void
test_codegen_internal_joint_gen_collision_legal(void)
{
    assert_codegen_loaded_pure_value("native_internal_joint_gen_collision", 10);
}

void
test_codegen_internal_joint_struct_keyed_collision_legal(void)
{
    assert_codegen_loaded_pure_value(
        "native_internal_joint_struct_keyed_collision", 15);
}

/* gitea #1051: two error unions whose ok and error names held `_`s at
 * different splits, beside each other; two multi-error unions whose member
 * names did; two tuple shapes whose position tokens did. */
void
test_codegen_eu_typedef_name_collision_legal(void)
{
    assert_codegen_loaded_pure_value("native_eu_typedef_name_collision", 15);
}

void
test_codegen_eu_minted_sum_name_collision_legal(void)
{
    assert_codegen_loaded_pure_value("native_eu_minted_sum_name_collision", 24);
}

void
test_codegen_tuple_shape_name_collision_legal(void)
{
    assert_codegen_loaded_pure_value("native_tuple_shape_name_collision", 55);
}

/* The receiver fence's remaining row: a by-ref field escaping as the
 * result. A write through `self` in any shape (a direct field, a list
 * append or index write, a dict key, a method on a field) crosses by the
 * frame borrow (gitea #967) and is pinned as the borrow_frame_receiver_*
 * cases instead. */
void
test_codegen_async_method_receiver_declines(void)
{
    static const struct {
        const char *why;
        const char *src;
    } rows[] = {
        {"a by-ref field READ escaping as the result (aliases the snapshot;"
         " NOTE this row is double-covered — the result-type fence also"
         " rejects a List return — so the by-ref-READ term's real pin is the"
         " len() row below, which only the fence declines)",
         "\"\"\"m\"\"\"\nimport time\n"
         "struct C:\n    xs: List[int]\n\n"
         "    def take(self) -> List[int]:\n        \"\"\"d\"\"\"\n"
         "        time.sleep(1)\n        return self.xs\n\n"
         "task main() -> int:\n    \"\"\"e\"\"\"\n"
         "    c: C = C([1, 2])\n    ys: List[int] = c.take()\n"
         "    return len(ys)\n"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t toks;
        velo_ast_node_t *prog = NULL;
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS,
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &toks),
            rows[i].why);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_parse(&toks, &prog, NULL), rows[i].why);
        TEST_ASSERT_EQUAL_INT_MESSAGE(
            VELO_SUCCESS, velo_lang_typecheck(prog, NULL), rows[i].why);
        FILE *sink = tmpfile();
        TEST_ASSERT_NOT_NULL(sink);
        velo_error_code_t rc = velo_lang_codegen_c(prog, sink, NULL);
        fclose(sink);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, rc, rows[i].why);
        velo_ast_free(prog);
        velo_token_list_destroy(&toks);
    }
}

/* Gitea #155 moved `len(self.xs)` OUT of the decline table above and in
 * here: a by-ref field read that does NOT escape used to be the ONE row
 * only the fence's by-ref-read term declined (with the fence neutered
 * this program LOWERS and passes parity, measured — every other guard
 * was blind to it); the by-ref-field rule now admits `len()` of a
 * receiver's own by-ref field unconditionally (ct_len_readable), so the
 * SAME program now compiles and must agree with the VM instead. */
void
test_codegen_async_method_receiver_byref_field_len_admitted(void)
{
    static const char src[] =
        "\"\"\"m\"\"\"\nimport time\n"
        "struct C:\n    xs: List[int]\n\n"
        "    def size(self) -> int:\n        \"\"\"d\"\"\"\n"
        "        time.sleep(1)\n        return len(self.xs)\n\n"
        "task main() -> int:\n    \"\"\"e\"\"\"\n"
        "    c: C = C([1, 2])\n    v: int = c.size()\n"
        "    return v\n";
    velo_token_list_t toks;
    velo_ast_node_t *prog = NULL;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &toks));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_parse(&toks, &prog, NULL));
    velo_scheduler_reset_ids();
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lang_run_vm(prog, "main", &v, NULL, NULL));
    TEST_ASSERT_EQUAL_INT(VELO_LANG_INT, v.tag);
    TEST_ASSERT_EQUAL_INT64(2, v.as.i);
    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_codegen_c(prog, sink, &diag), diag.msg);
    fclose(sink);
    velo_ast_free(prog);
    velo_token_list_destroy(&toks);
}

/* `@for t in @parameter_types(T)` (gitea issue #9 slice 2) — the first `@for`
 * whose loop variable binds a TYPE. */
void
test_codegen_meta_parameter_types(void)
{
    assert_codegen("meta_parameter_types");
    assert_case_vm_int("meta_parameter_types", 0);
}

/* `@is_function` / `@return_type` (gitea issue #9 slice 1). No import, so the
 * plain assert_codegen; the ABSOLUTE is what catches a wrong fold, which is
 * identical on both backends. */
void
test_codegen_meta_function_introspection(void)
{
    assert_codegen("meta_function_introspection");
    assert_case_vm_int("meta_function_introspection", 0);
}

/* The `path` module's filesystem queries (gitea issue #5 slice 3). The case
 * writes its own fixture into the CWD — which for ctest is build/tests/unit,
 * the same place velo_wrc.tmp and friends land. */
void
test_codegen_path_filesystem(void)
{
    assert_codegen_loaded_pure("path_filesystem");
    assert_case_vm_int("path_filesystem", 0);
    (void)remove("velo_path_case.tmp");
}

/* The `path` module's lexical operations (gitea issue #5 slice 2). _pure: the
 * module imports nothing with an @extern, so the VM oracle needs no libffi —
 * and the gated helper's IGNORE would take the absolute with it. */
void
test_codegen_path_lexical(void)
{
    assert_codegen_loaded_pure("path_lexical");
    assert_case_vm_int("path_lexical", 0);
}

/* `/` over a struct dispatches to __truediv__ (gitea issue #5 slice 1). _pure:
 * no @extern anywhere in the case, so the VM oracle needs no libffi — and the
 * gated helper's IGNORE would take the absolute below with it. */
void
test_codegen_dunder_truediv(void)
{
    assert_codegen("dunder_truediv");
    assert_case_vm_int("dunder_truediv", 32);
}

/* bit_length's contract, pinned BEFORE its 64-iteration loop became
 * `64 - clz(x)` (gitea issue #12 follow-up) and re-run after. 4096 is the sum
 * over every single bit and run; `bad` must be 0, so any broken identity shows
 * up in the SAME absolute. */
void
test_codegen_native_bits_bit_length_contract(void)
{
    /* _pure, not the plain loaded form: `bits` declares no `@extern`, so the
     * VM oracle needs no libffi — and the FFI-gated helper IGNOREs under
     * -DVELO_EXTERN=OFF, which aborts the function and takes the absolute
     * below with it. Both halves of the pin would vanish on exactly the
     * configuration this module exists to support. */
    assert_codegen_loaded_pure("native_bits_bit_length_contract");
    assert_case_vm_int("native_bits_bit_length_contract", 0);
}

void
test_codegen_native_bits_rotl_contract(void)
{
    /* BOTH assertions, and the second is the load-bearing one. Cross-backend
     * agreement cannot pin a rotate once both backends call the SAME C
     * function: a wrong answer is wrong identically on each side and the diff
     * stays silent. Measured — with a bad constant in the case this passed
     * while the program printed 1. The absolute below is what makes the
     * identities inside the case mean anything. */
    assert_codegen_loaded("native_bits_rotl_contract");
    assert_case_vm_int("native_bits_rotl_contract", 0);
}

void
test_codegen_native_math_sqrt_round(void)
{
    assert_codegen_loaded_pure("native_math_sqrt_round");
}
void
test_codegen_native_regex_search(void)
{
    /* The `regex` module: `@native` rows over velo/lang/regexlang.h. The C
     * backend emits a direct call; the VM calls the same function through the
     * row (no libffi). The two must agree (1010). */
    assert_codegen_loaded_pure("native_regex_search");
}
void
test_codegen_native_regex_captures(void)
{
    /* Anchored capture extraction: the group is a str-returning row (C copies
     * it into the arena), and groups() builds a list[str] velo-side. The
     * emitted direct call and the VM's row call must agree. Golden 11102632.
     */
    assert_codegen_loaded_pure("native_regex_captures");
}
void
test_codegen_native_regex_search_captures(void)
{
    /* Unanchored (leftmost) capture extraction: velo_regex_search_group scans
     * the start offset for the leftmost match, seeding position/prev-byte so
     * ^/\b keep true meaning. The emitted direct call and the VM's row call
     * must agree. Golden 113020232. */
    assert_codegen_loaded_pure("native_regex_search_captures");
}
void
test_codegen_native_regex_search_span(void)
{
    /* search_span lowers to a direct call per end; the VM's row calls must
     * agree. Golden 1111111111111. */
    assert_codegen_loaded_pure("native_regex_search_span");
}
void
test_codegen_native_regex_quantified_captures(void)
{
    /* gitea #220: a group inside a quantifier (`*`, `+`, `{n,m}`) reports its
     * LAST iteration. Both backends call the same C core, so parity alone
     * could not see a shared wrong answer — the VM run also pins the ABSOLUTE
     * golden (every row Python re's answer). */
    assert_codegen_loaded_pure("native_regex_quantified_captures");
    assert_case_vm_int("native_regex_quantified_captures", 1111111);
}
void
test_codegen_native_datetime(void)
{
    /* The calendar core is PURE velo (civil-from-days), FFI-free — it lowers
     * natively and matches the VM with no libffi, so use the _pure variant that
     * runs on every config (110722088, incl. the ISO string). */
    assert_codegen_loaded_pure("native_datetime_calendar");
    assert_case_vm_int("native_datetime_calendar", 7110722088);
    /* Fixed-offset time zones lower natively too (pure velo). 1111111111. */
    assert_codegen_loaded_pure("native_datetime_tz");
    assert_case_vm_int("native_datetime_tz", 1111111111);
    /* Microsecond resolution (fromtimestamp_us/timestamp_us + .ffffff). */
    assert_codegen_loaded_pure("native_datetime_micros");
    assert_case_vm_int("native_datetime_micros", 1111111111);
    /* Duration arithmetic (add/sub/diff in ms) — pure velo. 11111111. */
    assert_codegen_loaded_pure("native_datetime_duration");
    assert_case_vm_int("native_datetime_duration", 11111111);
    /* `dt + duration` / `dt - duration`: the __add__/__sub__ dunders rewrite to
     * add()/sub() method calls, lowered natively. Pure velo. 111111. */
    assert_codegen_loaded_pure("native_datetime_operators");
    assert_case_vm_int("native_datetime_operators", 111111);
    /* now() binds the real-time clock through an @native row: codegen emits a
     * direct velo_clock_realtime_ns() call, the VM calls the same row, and both
     * must agree on the deterministic property (11). */
    assert_codegen_loaded_pure("native_datetime_now");
    /* monotonic_ns() (gitea #413): an @native row, so no FFI gate. */
    assert_codegen_loaded_pure("native_datetime_monotonic");
    assert_case_vm_int("native_datetime_monotonic", 11);
    /* Named IANA zones via the OS zoneinfo @native rows (velo_tz_offset reads
     * TZif): codegen emits a direct call, the VM calls the same row, and both
     * read the same DB, so value-for-value and matching `date`. 11111111. */
    assert_codegen_loaded_pure("native_datetime_zones");
    assert_case_vm_int("native_datetime_zones", 11111111);
    /* Zone abbreviations (tzname()) via the OS zoneinfo @native rows
     * (velo_tz_abbr): codegen direct call vs the VM's row, both reading the
     * same DB. Value-for-value, matching `date` %Z. 1111111111. */
    assert_codegen_loaded_pure("native_datetime_tznames");
    /* ICU (real Windows) has no "BST"/"IST"/"LMT", so the absolute total is
     * the TZif arm's only. */
    if (strcmp(velo_tz_source(), "icu") != 0) {
        assert_case_vm_int("native_datetime_tznames", 1111111111111);
    }
    /* Far-future (2050) dates via the POSIX-TZ footer (parsed the same in the
     * direct call and the VM's row). Value-for-value. 11111111. */
    assert_codegen_loaded_pure("native_datetime_future_dst");
    /* `dt + duration` on a named-zone value re-resolves DST for the new instant
     * (re-queries velo_tz_offset/velo_tz_abbr): codegen direct call vs the VM's
     * row, same DB. Spring-forward/fall-back/southern + a zone-carrying
     * round trip + a frozen fixed offset. 11111111. */
    assert_codegen_loaded_pure("native_datetime_zone_dst");
    /* to_zone() re-renders an instant in a named zone (the method form of
     * in_zone), carrying the zone so the result DST-tracks: codegen direct call
     * vs the VM's row, same DB. From a naive and a fixed-offset source.
     * 11111111. */
    assert_codegen_loaded_pure("native_datetime_to_zone");
    assert_case_vm_int("native_datetime_to_zone", 11111111);
    /* A DateTime's zone is the Zone sum (Naive | Fixed | Named): a match on
     * it, a hand-built Fixed value and a Named payload re-resolved across DST
     * agree on both backends; a Named zone that does not resolve keeps its
     * offset and abbreviation across `+`. 1111111. */
    assert_codegen_loaded_pure("native_datetime_zone_sum");
    assert_case_vm_int("native_datetime_zone_sum", 1111111);
}
void
test_codegen_native_secrets(void)
{
    /* The `secrets` CSPRNG binds the OS entropy source via an @native row
     * (codegen emits a direct velo_os_random_u64() call, the VM calls the same
     * row). Non-deterministic, so assert_codegen compares a deterministic
     * property: all draws in range + both bounds of randbelow(10) seen -> 1. */
    assert_codegen_loaded_pure("native_secrets_properties");
}
void
test_codegen_native_string_ordering(void)
{
    /* String `< <= > >=` lower to velo_cgstr_cmp(...) <rel> 0, ordered the same
     * as the VM's vm_str_cmp. No module import, FFI-free. */
    assert_codegen("native_string_ordering");
    assert_case_vm_int("native_string_ordering", 1101111);
}
void
test_codegen_native_char_ops(void)
{
    /* The `char` type: char() -> velo_cgchar (validate), str(char) ->
     * velo_cgstr_from_char (UTF-8 encode, matching the VM's nat_str), int(char)
     * and comparison as the int path. Both backends via the shared utf8.h
     * codec. FFI-free. */
    assert_codegen("native_char_ops");
    assert_case_vm_int("native_char_ops", 42123311111LL);
}
void
test_codegen_native_char_literals(void)
{
    /* char literals '…' lower to their code point as an int64 constant with
     * rtype char, so str()/compare behave as char on both backends. Exercises
     * ASCII, multibyte, and escapes; a literal-to-literal compare ('A' < 'Z').
     */
    assert_codegen("native_char_literals");
    assert_case_vm_int("native_char_literals", 650421111LL);
}
void
test_codegen_native_bytes_literal_escapes(void)
{
    /* gitea #356 S1: every b"…" escape incl. \x00 and \xff decodes to the
     * same bytes on both backends; an embedded NUL survives len(). The VM's
     * oracle value is each 0/1 equality as a digit: 11111 + lens. */
    assert_codegen_value("native_bytes_literal_escapes", 11111110103LL);
}
void
test_codegen_native_bytes_ops(void)
{
    /* len / + / == / != over bytes through the str helpers, under the
     * distinct static type (bytes + bytes -> bytes). */
    assert_codegen_value("native_bytes_ops", 6111115LL);
}
void
test_codegen_native_bytes_print_repr(void)
{
    /* DEC-B-4: print(b) and every nested render is the repr b"…" on both
     * backends (one bytesrepr.h codec), incl. the print(file=) sink. */
    assert_codegen("native_bytes_print_repr");
    remove("velo_bytes_print.tmp");
}
void
test_codegen_native_bytes_local_name(void)
{
    /* DEC-B-14: a LOCAL named `bytes` is a usable value on both backends. */
    assert_codegen_value("native_bytes_local_name", 33);
}
void
test_codegen_native_bytes_errunion_dedup(void)
{
    /* The design's flagged point: `bytes ! E` and `str ! E` in one program
     * share ONE errunion C typedef (ctype-keyed name) — compiles and runs. */
    assert_codegen_value("native_bytes_errunion_dedup", 213);
}
void
test_codegen_native_bytes_match_literal(void)
{
    /* DEC-B-13: `case b"…":` on a bytes subject, incl. an embedded NUL. */
    assert_codegen_value("native_bytes_match_literal", 123);
}
void
test_codegen_native_bytes_await_result(void)
{
    /* A `-> bytes` child result awaited + select-captured, and a bytes spawn
     * argument: pins the VM's cow_value_kind / result_borrows_pool arms. */
    assert_codegen("native_bytes_await_result");
    assert_case_vm_int("native_bytes_await_result", 43);
}
void
test_codegen_native_bytes_index(void)
{
    /* gitea #356 S2: b[i] -> int 0..255, negative from the end; VM INDEX
     * arm keyed on the opcode's static kind, native velo_cgstr_byte. */
    assert_codegen_value("native_bytes_index", 55);
}
void
test_codegen_native_bytes_index_oob_faults(void)
{
    /* An out-of-range b[i] faults on both backends (E), after the in-range
     * print; b""[-1] likewise. */
    assert_codegen("native_bytes_index_oob_faults");
    assert_codegen("native_bytes_index_empty_faults");
}
void
test_codegen_native_bytes_slice(void)
{
    /* Slicing incl. step and clamping past the end; a dynamic zero step
     * faults (E). */
    assert_codegen_value("native_bytes_slice", 5);
    assert_codegen("native_bytes_slice_zero_step_faults");
}
void
test_codegen_native_bytes_iter(void)
{
    /* for x in b yields ints through \x00 and \xff: the plain for and
     * comprehensions (readers 2/3), then coop for + lazy generator (4/5). */
    assert_codegen_value("native_bytes_iter", 352);
    assert_codegen_value("native_bytes_iter_coop_and_lazy", 76);
}
void
test_codegen_native_bytes_in(void)
{
    /* DEC-B-10: int in b (byte membership; out-of-range int is False) and
     * bytes in b (subsequence); the VM's OP_IN flag, native has_byte. */
    assert_codegen_value("native_bytes_in", 1);
}
void
test_codegen_native_bytes_ordering(void)
{
    /* DEC-B-11: unsigned byte-lexicographic, shared prefix, embedded NUL. */
    assert_codegen_value("native_bytes_ordering", 1);
}
void
test_codegen_native_bytes_hash(void)
{
    /* hash(b"abc") == hash("abc"): one FNV-1a on both backends. */
    assert_codegen_value("native_bytes_hash", 1);
}
void
test_codegen_native_bytes_set_dict(void)
{
    /* Set[bytes] / Dict[bytes, int] by value, rendered as b"…" (the set/dict
     * render arms thread the recorded member type — measured DIVERGE before).
     */
    assert_codegen_value("native_bytes_set_dict", 11);
}
void
test_codegen_native_bytes_containers(void)
{
    /* List[bytes] / Tuple[bytes, int] ==, render, index; Set == Set. */
    assert_codegen_value("native_bytes_containers", 2);
}
void
test_codegen_native_bytes_chan(void)
{
    /* Crossing E7: Chan[bytes] send/recv copies; chan_elem_boundary_ok +
     * velo_lang_chan_elem_is_byref landed together. */
    assert_codegen_value("native_bytes_chan", 313);
}
void
test_codegen_native_bytes_sync_to_async(void)
{
    /* Crossing E2 + E4: a sync task's bytes arg to / result from an async
     * callee. */
    assert_codegen_value("native_bytes_sync_to_async", 5);
}
void
test_codegen_native_bytes_block_contexts(void)
{
    /* Every block context of the CLAUDE.md checklist, each S2 op inside. */
    assert_codegen_value("native_bytes_block_contexts", 52);
}
void
test_codegen_native_bytes_tuple_shape_dedup(void)
{
    /* Review Should-fix: Tuple[str, int] + Tuple[bytes, int] in one program
     * share ONE C shape name; the tuple and errunion registries dedup on the
     * ctype-keyed name, and rendering stays per recorded type. */
    assert_codegen_value("native_bytes_tuple_shape_dedup", 13);
}

/* The same dedup past every buffered name cap: three 91-byte struct names
 * beside a str / bytes position (gitea #1051 review: the registry fell back
 * to velo_lang_type_eq there and emitted the one typedef twice). */
void
test_codegen_native_tuple_shape_dedup_long_name(void)
{
    assert_codegen_value("native_tuple_shape_dedup_long_name", 18);
}
void
test_codegen_native_bytes_ctor_list(void)
{
    /* gitea #356 S3, DEC-B-12: bytes(List[int]) incl. 0 and 255, an empty
     * list and a computed list, on both backends. */
    assert_codegen_value("native_bytes_ctor_list", 141255011LL);
}
void
test_codegen_native_bytes_ctor_list_oob_faults(void)
{
    /* DEC-B-12: a run-time element outside 0..255 FAULTS on both backends
     * (the E marker), and the VM half is asserted absolutely — a fault
     * swallowed identically on both sides would still pass the diff. */
    assert_codegen("native_bytes_ctor_list_oob_faults");
    assert_case_vm_fails("native_bytes_ctor_list_oob_faults");
    assert_codegen("native_bytes_ctor_list_neg_faults");
    assert_case_vm_fails("native_bytes_ctor_list_neg_faults");
}
void
test_codegen_native_bytes_encode_decode(void)
{
    /* DEC-B-5/6: encode() is the identity, decode() validates; a round trip
     * through 2-, 3- and 4-byte UTF-8 and a NUL, a literal receiver's plain
     * str, and the empty pair. */
    assert_codegen_value("native_bytes_encode_decode", 111112);
}
void
test_codegen_native_parse_embedded_nul(void)
{
    /* #536: an embedded NUL is a ValueError for int()/float(), both
     * backends (absolute value: parity cannot see a shared wrong answer). */
    assert_codegen_value("native_parse_embedded_nul", 11111);
}
/* gitea #592: the harness captured only the first 511 bytes of the VM
 * oracle's stdout, so a case printing more failed with a misleading
 * mismatch. A ~1.1 KB stream, its ABSOLUTE text, both backends. */
void
test_codegen_harness_output_over_512(void)
{
    char want[2048];
    size_t n = 0;
    for (int i = 0; i < 32; i++) {
        int w = snprintf(want + n, sizeof want - n,
                         "line %d abcdefghijklmnopqrstuvwxyz\n", i);
        TEST_ASSERT_TRUE(w > 0 && (size_t)w < sizeof want - n);
        n += (size_t)w;
    }
    TEST_ASSERT_TRUE(n > 1024);
    assert_codegen_out("harness_output_over_512", want);
}
/* gitea #533 S1: the string span core (cgstr.h) on the divergence hunt's edge
 * inputs. Both backends call ONE function per operation now, so these pin the
 * ABSOLUTE text (a shared wrong answer agrees with itself); a plant in the
 * core must fail them. */
void
test_codegen_strings_edges_search(void)
{
    assert_codegen_out("strings_edges_search", "0 2 1 0\n"
                                               "-1 -1 0\n"
                                               "0 5\n"
                                               "2 1\n"
                                               "True True True False True\n"
                                               "True True True False\n"
                                               "True True True False True\n");
}
void
test_codegen_strings_edges_ops(void)
{
    assert_codegen_out("strings_edges_ops",
                       "<a b>\n"
                       "True\n"
                       "<> <>\n"
                       "[a][b][][c][] #5\n"
                       "[][a] #2 [] #1 [abc] #1\n"
                       "[][][] #3 [][a] #2 [x][y][] #3\n"
                       "[a][b][c][d] #4 [a][][b] #3\n"
                       " #0 [] #1 [a] #1\n"
                       "[a\013b\014c] #1\n"
                       "ba  x\n"
                       "ab a--b--c <>\n"
                       "<> <> a, , c\n"
                       "xy -\n"
                       "HELLO, W\303\266RLD 9Z hello, w\303\226rld 9z\n"
                       "True False False True True False\n"
                       "True False False\n"
                       "True False True True True\n"
                       "True False False True\n"
                       "h o l h 6\n");
}
void
test_codegen_strings_edges_parse(void)
{
    assert_codegen_out("strings_edges_parse",
                       "42 42 7 0 E E\n"
                       "9223372036854775807 -9223372036854775808 E\n"
                       "E E E 7\n"
                       "7 1.5 E 70\n"
                       "1.5 1.5 1e+308 E 5e-324 E\n"
                       "inf -inf E 0.5 5 E\n");
}
/* gitea #533 S5, DEC-533-5 (a): the runtime numeric grammar is Python's
 * (ASCII-only, no `_`), in the one shared parse core -- absolute text. */
void
test_codegen_strings_edges_parse_grammar(void)
{
    assert_codegen_out("strings_edges_parse_grammar",
                       "42 -7 5 E E E E E\n"
                       "E E E E E E\n"
                       "1.5 0.5 1000 -0.0025 100\n"
                       "inf -inf inf nan E E\n"
                       "E E E E E E E E\n");
}
/* gitea #533 S5, DEC-533-9 (a): `nan`/`inf`/`-inf` spelled the same on every
 * platform and through every float render (the shared formatlang.c) --
 * absolute text, since both backends call the one function. */
void
test_codegen_strings_edges_nan(void)
{
    assert_codegen_out("strings_edges_nan",
                       "nan nan inf -inf nan nan nan\n"
                       "nan nan nan nan -inf\n"
                       "[   nan] [inf   ] [  nan  ] [nan, nan, inf]\n"
                       "nan nan -inf\n");
}
/* gitea #533 S5, DEC-533-8: the `0` shortcut pads between a number's sign
 * and its digits (Python's `=` alignment) -- absolute text. */
void
test_codegen_strings_edges_zero_pad(void)
{
    assert_codegen_out("strings_edges_zero_pad",
                       "-0042 00042 -0001a -0000101 -0010\n"
                       "-0001.50 -1.500000e+00 -000002 -0000inf\n"
                       "-03 -3 -123 000 [000ab]\n"
                       "-007|  -7|00-7|-7  |-000.5\n");
}
/* gitea #533 S5, DEC-533-7 (c): a runtime empty old string faults in
 * replace() on both backends, at the method's return statement, with the
 * VM's text; the output before the fault is pinned too. */
void
test_codegen_strings_edges_replace_empty_faults(void)
{
    assert_fault_position_after("strings_edges_replace_empty_faults",
                                "return s.replace(self.old", "a-c-\n0\n");
}
/* gitea #533 S3: native Set[str]/Dict[str, V] ride the shared keyed probe
 * under the ONE str-key rule set; absolute text, since parity cannot see a
 * rule both backends share (a key pair differing in its LAST byte, a NUL, the
 * empty key, UTF-8, growth, remove, and a crossing whose copies must probe).
 */
void
test_codegen_strings_edges_keyed(void)
{
    assert_codegen_out("strings_edges_keyed",
                       "6 10 2 3 5\n"
                       "False False False -1\n"
                       "28 7 25\n"
                       "3 False True True False\n"
                       "152 206 False True True False 199\n"
                       "[key2]\n"
                       "107\n");
}
/* gitea #533 S4: a VM string literal is ONE interned string per chunk (owner
 * NULL), pushed by every evaluation. Every value derived from it (upper,
 * replace, concat, slice, hex, a list cell rewritten) must be FRESH and the
 * literal itself unchanged on every pass; a literal key in a Dict/Set, and a
 * literal crossing to a spawned child (SHARED, no re-mint) and back. Absolute
 * text: a path that wrote into the literal shows here as a changed `lit`. */
void
test_codegen_strings_edges_interned(void)
{
    assert_codegen_out("strings_edges_interned",
                       "lit LIT Lit lit! it 6c6974 lit til 3\n"
                       "lit LIT Lit lit! it 6c6974 lit til 3\n"
                       "lit LIT Lit lit! it 6c6974 lit til 3\n"
                       "[\"lit?\", \"lit\", \"lit\"] True  0\n"
                       "2 True\n"
                       "lit:5:1 lit\n");
}
void
test_codegen_native_bytes_decode_errors(void)
{
    /* DEC-B-6: the ValueError's `code` is the byte offset of the first
     * ill-formed sequence for five ill-formed shapes (+ one after a valid
     * 4-byte sequence), through `!` propagation and a direct match. The
     * expected value is 2 + 30 + 100 + 0 + 20000 + 400000 + 10000000 +
     * 100000000, each offset written against the Unicode table, not read
     * off a run. */
    assert_codegen_value("native_bytes_decode_errors", 110420132LL);
}
void
test_codegen_native_bytes_hex(void)
{
    /* DEC-B-8: b.hex() incl. b"", \x00 and \xff; lowercase, no separators. */
    assert_codegen_value("native_bytes_hex", 81111);
}
void
test_codegen_native_bytes_ctor_array(void)
{
    /* DEC-B-9: bytes(Array[U8]) is str(Array[U8])'s twin — whole, slice,
     * strided view, a one-element array, and the decode() round trip. */
    assert_codegen_value("native_bytes_ctor_array", 11111);
}
/* gitea #356 S4 (DEC-B-7): the byte-typed socket twins. Each case's own
 * docstring carries the proof shape; every one is an ABSOLUTE expectation
 * (assert_codegen_value), since a shared wrong answer passes a differential
 * check (the evaluate-once pins' own argument). */
void
test_codegen_native_bytes_sock_round_trip(void)
{
    /* Every form of sock_read_bytes/sock_write_bytes over a NUL + \xff
     * payload, exact-length accumulate loop, match-subject read. */
    assert_codegen_value("native_bytes_sock_round_trip", 9);
}
void
test_codegen_native_sock_read_bytes_timeout_fires_bounded(void)
{
    /* IoError(_, 1504) from the bytes twin, bounded by the marker race. */
    assert_codegen_value("native_sock_read_bytes_timeout_fires_bounded", 1);
}
void
test_codegen_native_sock_write_bytes_timeout_fires_bounded(void)
{
    /* IoError(_, 1505) from an 8 MiB bytes write at a peer that never
     * reads, bounded by the marker race. */
    assert_codegen_value("native_sock_write_bytes_timeout_fires_bounded", 1);
}
void
test_codegen_native_match_subject_sock_read_bytes_timeout(void)
{
    /* `match sock_read_bytes(c, 16, timeout=200):` reaches the timeout arm
     * through the hoisted-subject form. */
    assert_codegen_value("native_match_subject_sock_read_bytes_timeout", 1);
}
void
test_codegen_native_sock_write_bytes_data_evaluated_once(void)
{
    /* gitea #328's evaluate-once, bytes twin: an effectful 8 MiB data
     * operand counted exactly once across every partial-write re-entry. */
    assert_codegen_value("native_sock_write_bytes_data_evaluated_once", 1);
}
void
test_codegen_native_sock_read_bytes_operands_evaluated_once(void)
{
    /* gitea #328's evaluate-once, bytes twin: an effectful `max` counted
     * exactly once through a real not-yet-readable re-entry. */
    assert_codegen_value("native_sock_read_bytes_operands_evaluated_once", 1);
}
void
test_codegen_native_bytes_sock_block_contexts(void)
{
    /* if/else in a for, while, a Domain body, an async METHOD body. */
    assert_codegen_value("native_bytes_sock_block_contexts", 254322);
}
void
test_codegen_native_char_list(void)
{
    /* s.chars() -> a native List[char] (CT_LIST_I64 of int-repd code points)
     * via velo_cg_chars, decoding through the shared utf8.h codec so the
     * emitted C and the VM agree. Exercises index + iterate + str(element). */
    assert_codegen("native_char_list");
    assert_case_vm_int("native_char_list", 1612917610LL);
}
void
test_codegen_chars_literal_stays_infallible(void)
{
    /* The fault this once pinned (bad_utf8_faults) became the ValueError
     * union, VM-pinned; this pins the OTHER half of the decidability split:
     * a LITERAL receiver is compile-validated and stays infallible AND
     * native. */
    assert_codegen("native_chars_literal_stays_infallible");
}
void
test_codegen_native_print_char(void)
{
    /* print(char) renders the UTF-8 encoding on BOTH backends (regression: the
     * VM's renderer (now render.h's walker) had a CHAR case but codegen's
     * emit_render fell through to %lld, printing the decimal code point).
     * assert_codegen diffs the full stdout, so this pins the print(char) parity
     * the ops case missed. */
    assert_codegen("native_print_char");
}
void
test_codegen_native_operator_dunders(void)
{
    /* `+`/`*` on a struct that defines __add__/__mul__ lower natively: the
     * operator rewrites to a struct method call (no backend sees the dunder)
     * and the struct pointer rides the int64 slot. Vec2 * int shows a
     * non-struct RHS. assert_codegen diffs VM vs compiled C. 140060. */
    assert_codegen("native_operator_dunders");
    assert_case_vm_int("native_operator_dunders", 140060);
}
void
test_codegen_native_struct_sort(void)
{
    /* A list[struct] sort lowers natively too: the struct pointer stores in the
     * int64 slot (same append fix as list[str]) and __lt__ lowers as a method
     * call. Compared to the VM, and it pins STABILITY on the C backend (equal-
     * key items keep tag order). 1002. */
    assert_codegen("native_struct_sort");
    assert_case_vm_int("native_struct_sort", 1002);
}
void
test_codegen_native_struct_ordering(void)
{
    /* A struct with __lt__/__le__ orders on both backends: `< <= > >=` lower to
     * struct method calls (>/>= reflected), no list[struct] so it stays native
     * (the sort over a list[struct] is VM-only). 101111. */
    assert_codegen("native_struct_ordering");
    assert_case_vm_int("native_struct_ordering", 101111);
}
void
test_codegen_native_sort(void)
{
    /* The pure-velo generic `sort` module lowers natively for a list[int] AND a
     * list[str] (a str append stores the string pointer in the int64 slot),
     * FFI-free -> the _pure variant on every config. Mirrors the sort_generic
     * parity case now that list[str] append is native. */
    assert_codegen_loaded_pure("native_sort_generic");
    assert_case_vm_int("native_sort_generic", 111891);
}
void
test_codegen_native_json_module(void)
{
    /* The pure-velo `json` stdlib module (gitea #50 D3-S1, DEC-D3-JSON (c),
     * docs/dap-design.md; a recursive DOM since gitea #69 JL-S2, replacing
     * the flat node table) lowers natively: no @extern, no @native, no
     * libffi, runs on every config. Each case compares native against the
     * VM (the differential IS the parity proof the design calls for) and
     * also carries an independent VM expectation, since parity alone only
     * proves the two backends agree — it cannot prove either one is RIGHT.
     * The two FAULT cases below get parity only (no independent VM
     * expectation beyond "it faults"), matching the precedent
     * `native_list_index_oob_faults` sets for a fault pin. */
    assert_codegen_loaded_pure("json_parse_query_roundtrip");
    assert_case_vm_int("json_parse_query_roundtrip", 111141);
    assert_codegen_loaded_pure("json_escapes_round_trip");
    assert_case_vm_int("json_escapes_round_trip", 110072);
    assert_codegen_loaded_pure("json_malformed_inputs");
    assert_case_vm_int("json_malformed_inputs", 28);
    assert_codegen_loaded_pure("json_numbers_and_nesting");
    assert_case_vm_int("json_numbers_and_nesting", 111040);
    assert_codegen_loaded_pure("json_wrong_kind_faults");
    assert_codegen_loaded_pure("json_none_element_faults");
}
void
test_codegen_native_fallible_distinct_ok_halves(void)
{
    /* gitea #69 JL-S2 review finding: admitting CT_SUM/CT_PROTOCOL as an
     * error-union ok half (ctype_of_type's VELO_LT_ERRUNION arm, added for
     * `json`'s `parse -> Json ! JsonError`) widened the axis
     * eu_emits_same_typedef's typedef-dedup walks — and that function's
     * nominal-compare exception (enum/struct only) did not yet know a sum/
     * protocol's `p_<Name>` token is ALSO nominal. Two distinct sums (or
     * protocols) sharing one error struct as their ok/err halves used to
     * collapse onto ONE typedef, so the second signature named a type that
     * was never emitted — `--emit-c` exited 0 over C that does not compile,
     * a DECLINE-at-the-parent-commit turned into a MISLOWERING. Fixed
     * alongside the admission (eu_emits_same_typedef's nominal arm now
     * includes CT_SUM/CT_PROTOCOL); these two cases are the pin. */
    assert_codegen("native_fallible_distinct_sum_ok_halves");
    assert_case_vm_int("native_fallible_distinct_sum_ok_halves", 103);
    assert_codegen("native_fallible_distinct_protocol_ok_halves");
    assert_case_vm_int("native_fallible_distinct_protocol_ok_halves", 12);
}
void
test_codegen_native_const_decl(void)
{
    /* 100 + -7 = 93, int(2.5*2.0) = 5, len("velo") = 4, int(false) = 0. */
    assert_codegen("native_const_decl");
    assert_case_vm_int("native_const_decl", 102);
}
void
test_codegen_native_const_expr(void)
{
    /* A const's value is a constant EXPRESSION, folded into each use as a
     * cloned subtree — the C backend must lower that subtree
     * (`(-9223372036854775807
     * - 1)` for int_min), not spell a symbol. N=14, M=-15, IMIN-IMIN=0 → -1. */
    assert_codegen("native_const_expr");
    assert_case_vm_int("native_const_expr", -1);
    /* And the pure-velo `limits` module across a module boundary: no libffi, so
     * unlike the math cases this runs on every build config. int_min + int_max
     * = -1. */
    assert_codegen_loaded_pure("native_limits_module");
    /* math.inf / math.nan lower to strtod("inf")/strtod("nan") in the generated
     * C, matching the VM's strtod — the differential proof they cross both
     * backends identically. FFI-free (inf/nan use no @extern binding), so it
     * runs on every config. inf>float_max + nan!=nan + int(1/inf) = 2. */
    assert_codegen_loaded_pure("native_math_inf_nan");
    assert_case_vm_int("native_math_inf_nan", 2);
    /* The pure-velo `random` module (SplitMix64) lowers natively: its draws are
     * signed-64-bit wrapping int code (the emitted C is -fwrapv), no libffi.
     * Compared against the VM, so every draw must agree. Runs on every config.
     * The folded int result (next/randint) is 30338; native_random_float pins
     * the float draw, which the int fold cannot see. */
    assert_codegen_loaded_pure("native_random_module");
    assert_case_vm_int("native_random_module", 30338);
    assert_codegen_loaded_pure("native_random_float");
    /* The `bits` module (unsigned shift/compare/rotate) lowers natively too:
     * plain int64 code, no libffi. Compared against the VM so the unsigned
     * semantics agree bit for bit. random imports bits, so native_random_*
     * above also cover the stdlib-imports-stdlib codegen chain. */
    assert_codegen_loaded_pure("native_bits_unsigned_ops");
    assert_case_vm_int("native_bits_unsigned_ops", 121);
}
void
test_codegen_native_scientific_notation(void)
{
    /* Differential (VM vs emitted C) AND an independent value, for the same
     * reason as native_math_c99: both backends read one lexer, so a literal
     * misread the same way on each would agree with itself. 1976 is computed
     * outside velo. */
    assert_codegen("native_scientific_notation");
    assert_case_vm_int("native_scientific_notation", 1976);
}
void
test_codegen_native_math_constants(void)
{
    /* The regression guard for a bug that lived for years: as BUILTINS, pi/e
     * were resolved by the VM compiler and by the checker, and the C backend —
     * asked to resolve nothing — emitted a bare `pi`. It never failed because
     * no codegen case used one; the parity cases that do are VM-only. They are
     * `math` consts now, folded to literals before any backend looks.
     * 1000 + 314 + 271. */
    assert_codegen_loaded_pure("native_math_constants");
    assert_case_vm_int("native_math_constants", 1585);
}
void
test_codegen_native_math_minmax(void)
{
    /* min/max stayed builtins — no import, still the native lowering. */
    assert_codegen("native_math_minmax");
}
void
test_codegen_native_math_abs_pow_ceil(void)
{
    assert_codegen_loaded_pure("native_math_abs_pow_ceil");
}
void
test_codegen_native_math_trig(void)
{
    assert_codegen_loaded_pure("native_math_trig");
}
void
test_codegen_native_math_c99(void)
{
    /* Every C99 binding math.velo declares beyond the original set. TWO checks,
     * because neither alone is enough.
     *
     * The differential one proves the backends agree — the VM reaching libm
     * through the registry row, the C backend through a direct call it emits.
     * That catches a NONEXISTENT name and a wrong arity (the C compiler
     * rejects the call). What it CANNOT catch is a binding pointed at
     * the wrong but existing libm symbol: both backends read the same
     * math.velo, so they are wrong identically and still agree. Re-point exp2
     * at log2 and this passes.
     *
     * So also pin the VALUE against an expectation computed outside velo
     * entirely. 7777 is the sum of fourteen deliberately distinct terms; any
     * single binding reaching the wrong symbol moves it. */
    assert_codegen_loaded_pure("native_math_c99");
    assert_case_vm_int("native_math_c99", 7777);
}
void
test_codegen_native_enum_direction(void)
{
    assert_codegen("native_enum_direction");
}
void
test_codegen_native_enum_ne(void)
{
    assert_codegen("native_enum_ne");
}
void
test_codegen_native_tuple_sum(void)
{
    assert_codegen("native_tuple_sum");
}
void
test_codegen_native_tuple_index(void)
{
    assert_codegen("native_tuple_index");
}
void
test_codegen_native_value_truthiness(void)
{
    assert_codegen("native_value_truthiness");
}
void
test_codegen_native_empty_list_typed(void)
{
    assert_codegen("native_empty_list_typed");
}
void
test_codegen_native_string_truthiness(void)
{
    assert_codegen("native_string_truthiness");
}
void
test_codegen_native_list_mutation(void)
{
    assert_codegen("native_list_mutation");
}
void
test_codegen_native_list_append_grow(void)
{
    assert_codegen("native_list_append_grow");
}
void
test_codegen_native_list_index_write_oob_faults(void)
{
    assert_codegen("native_list_index_write_oob_faults");
}
void
test_codegen_native_struct_field_augment(void)
{
    assert_codegen("native_struct_field_augment");
}
void
test_codegen_native_for_break(void)
{
    assert_codegen("native_for_break");
}
void
test_codegen_native_for_continue(void)
{
    assert_codegen("native_for_continue");
}
void
test_codegen_native_while_break(void)
{
    assert_codegen("native_while_break");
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
    RUN_TEST(test_codegen_invariant_conversions);
    RUN_TEST(test_codegen_invariant_mints_one_constructor);
    RUN_TEST(test_codegen_refine_pattern_check_is_idempotent);
    RUN_TEST(test_codegen_invariant_check_is_idempotent);
    RUN_TEST(test_codegen_spawn_dotted_module_alias);
    RUN_TEST(test_codegen_sync_call_to_async_dotted_module);
    RUN_TEST(test_codegen_spawn_from_import_flat_still_works);
    RUN_TEST(test_codegen_spawn_dotted_module_fallible);
    RUN_TEST(test_codegen_same_named_ctor_and_enum_across_modules);
    RUN_TEST(test_codegen_same_named_generics_across_modules);
    RUN_TEST(test_codegen_nested_tryprop);
    RUN_TEST(test_codegen_aug_assign_tryprop_root);
    RUN_TEST(test_codegen_nested_tryprop_str_concat);
    RUN_TEST(test_codegen_fstring_many_holes_native);
    RUN_TEST(test_codegen_none_call_as_nullable_value);
    RUN_TEST(test_codegen_none_call_into_store_sites);
    RUN_TEST(test_codegen_cond_expected_type_and_append_lambda);
    RUN_TEST(test_codegen_method_arg_expected_type);
    RUN_TEST(test_codegen_none_compare_direct_call_results);
    RUN_TEST(test_codegen_recv_in_print_arg_hoists);
    RUN_TEST(test_codegen_str_hex_escape_round_trip);
    RUN_TEST(test_codegen_str_hex_escape_code_point);
    RUN_TEST(test_codegen_str_repr_c1_nbsp_escaped);
    RUN_TEST(test_codegen_nested_tryprop_imported_union);
    RUN_TEST(test_codegen_protocol_void_method);
    RUN_TEST(test_codegen_meta_inference_order);
    RUN_TEST(test_codegen_generic_specialisation);
    RUN_TEST(test_codegen_has_field_specialisation);
    RUN_TEST(test_codegen_introspection_specialisation);
    RUN_TEST(test_codegen_for_field_reflection);
    RUN_TEST(test_codegen_for_generic_reflection);
    RUN_TEST(test_codegen_derive_str);
    RUN_TEST(test_codegen_derive_str_generic);
    RUN_TEST(test_codegen_derive_eq);
    RUN_TEST(test_codegen_hash_builtin);
    RUN_TEST(test_codegen_derive_hash);
    RUN_TEST(test_codegen_struct_set_native);
    RUN_TEST(test_codegen_derive_set_struct_field);
    RUN_TEST(test_codegen_int_overflow_wraps);
    RUN_TEST(test_codegen_literal_range_edges);
    RUN_TEST(test_codegen_literal_long_float);
    RUN_TEST(test_codegen_struct_set_await);
    RUN_TEST(test_codegen_struct_set_spawn_arg);
    RUN_TEST(test_codegen_await_into_assign);
    RUN_TEST(test_codegen_derive_eq_generic);
    RUN_TEST(test_codegen_derive_hash_generic_per_use);
    RUN_TEST(test_codegen_derive_hash_generic_hand_written);
    RUN_TEST(test_codegen_derive_eq_none);
    RUN_TEST(test_codegen_derive_shared_every_kind);
    RUN_TEST(test_codegen_derive_shared_keyed_generic);
    RUN_TEST(test_codegen_derive_shared_uncarried_container);
    RUN_TEST(test_codegen_struct_ctor_float_arg_sequenced);
    RUN_TEST(test_codegen_extern_native_struct);
    RUN_TEST(test_codegen_extern_handle_pointer);
    RUN_TEST(test_codegen_user_task_shadows_builtin);
    RUN_TEST(test_codegen_user_task_does_not_shadow_method);
    RUN_TEST(test_codegen_local_func_value_shadows_builtin);
    RUN_TEST(test_codegen_struct_ctor_named_like_a_builtin);
    RUN_TEST(test_codegen_extern_wrapper_task_as_value);
    RUN_TEST(test_codegen_extern_shadowed_by_local_closure_call);
    RUN_TEST(test_codegen_reflection_uses_resolved_decl_stamp);
    RUN_TEST(test_codegen_bitcmp_literal_sweep);
    RUN_TEST(test_codegen_selfcmp_sweep);
    RUN_TEST(test_codegen_selfcmp_commuted);
    RUN_TEST(test_codegen_struct_selfcmp);
    RUN_TEST(test_codegen_xor_literal_sweep);
    RUN_TEST(test_codegen_int_literal_product);
    RUN_TEST(test_codegen_int_literal_fold_sweep);
    RUN_TEST(test_codegen_int_literal_no_wrap);
    RUN_TEST(test_codegen_chan_cap_literal_base);
    RUN_TEST(test_codegen_tuple_holds_struct);
    RUN_TEST(test_codegen_tuple_generic_arg_shapes);
    RUN_TEST(test_codegen_tuple_generic_arg_struct_shapes);
    RUN_TEST(test_codegen_tuple_struct_match);
    RUN_TEST(test_codegen_tuple_holds_extern_handle);
    RUN_TEST(test_codegen_struct_holds_extern_handle);
    RUN_TEST(test_codegen_logical_bool_value);
    RUN_TEST(test_codegen_struct_eq_alias);
    RUN_TEST(test_codegen_struct_eq_distinct);
    RUN_TEST(test_codegen_struct_ne_distinct);
    RUN_TEST(test_codegen_struct_eq_dunder_operands_once);
    RUN_TEST(test_codegen_native_inferred_bool_return);
    RUN_TEST(test_codegen_native_short_circuit_div);
    RUN_TEST(test_codegen_native_div_by_zero);
    RUN_TEST(test_codegen_native_true_div_float);
    RUN_TEST(test_codegen_native_int_floordiv);
    RUN_TEST(test_codegen_native_mod_floor);
    RUN_TEST(test_codegen_native_shadowed_builtin);
    RUN_TEST(test_codegen_native_string_concat_len);
    RUN_TEST(test_codegen_native_string_equality);
    RUN_TEST(test_codegen_native_string_escapes);
    RUN_TEST(test_codegen_native_string_index);
    RUN_TEST(test_codegen_native_string_index_oob_faults);
    RUN_TEST(test_codegen_native_slicing);
    RUN_TEST(test_codegen_native_slicing_step);
    RUN_TEST(test_codegen_native_dict_views);
    RUN_TEST(test_codegen_native_dict_order_adversarial);
    RUN_TEST(test_codegen_native_set_order_adversarial);
    RUN_TEST(test_codegen_native_str_foreach_nonascii);
    RUN_TEST(test_codegen_native_str_method_shadowed);
    RUN_TEST(test_codegen_native_dunder_protocol);
    RUN_TEST(test_codegen_native_list_method_shadowed);
    RUN_TEST(test_codegen_native_container_eq);
    RUN_TEST(test_codegen_native_generic_container_eq);
    RUN_TEST(test_codegen_native_dict_eq);
    RUN_TEST(test_codegen_native_in_operator);
    RUN_TEST(test_codegen_native_str_method_chain);
    RUN_TEST(test_codegen_native_string_methods);
    RUN_TEST(test_codegen_native_string_ord_chr);
    RUN_TEST(test_codegen_native_string_ord_multichar_faults);
    RUN_TEST(test_codegen_native_string_chr_oob_faults);
    RUN_TEST(test_codegen_native_chr_char_int_edges);
    RUN_TEST(test_codegen_native_chr_int64_max_faults);
    RUN_TEST(test_codegen_native_char_int64_max_faults);
    RUN_TEST(test_codegen_native_str_conversions);
    RUN_TEST(test_codegen_native_park_loop_in_match_arm);
    RUN_TEST(test_codegen_native_park_loop_in_if_and_else_arms);
    RUN_TEST(test_codegen_native_park_loop_nested_two_levels);
    RUN_TEST(test_codegen_native_accept_loop_in_match_arm);
    RUN_TEST(test_codegen_native_async_if_bare_close);
    RUN_TEST(test_codegen_native_park_loop_in_arm_with_return);
    RUN_TEST(test_codegen_native_park_loop_top_level_return);
    RUN_TEST(test_codegen_native_park_loop_top_level_return_spawned);
    RUN_TEST(test_codegen_native_park_loop_domain_return_joins_child);
    RUN_TEST(test_codegen_native_park_loop_for_range_return);
    RUN_TEST(test_codegen_native_park_loop_bare_return);
    RUN_TEST(test_codegen_native_park_loop_fallible_ok);
    RUN_TEST(test_codegen_native_park_loop_fallible_error);
    RUN_TEST(test_codegen_native_coop_while_return);
    RUN_TEST(test_codegen_native_fall_off_defers_after_park);
    RUN_TEST(test_codegen_defer_on_cancel_park_kinds);
    RUN_TEST(test_codegen_defer_on_cancel_order);
    RUN_TEST(test_codegen_defer_on_cancel_sync_calls);
    RUN_TEST(test_codegen_defer_on_cancel_sync_call_cut);
    RUN_TEST(test_codegen_defer_on_cancel_owners);
    RUN_TEST(test_codegen_defer_on_cancel_escape_joins);
    RUN_TEST(test_codegen_defer_on_cancel_fault_in_defer);
    RUN_TEST(test_codegen_defer_on_cancel_emission);
    RUN_TEST(test_codegen_defer_on_cancel_owner_emission);
    RUN_TEST(test_codegen_defer_on_cancel_call_join_emission);
    RUN_TEST(test_codegen_defer_on_cancel_tls);
    RUN_TEST(test_codegen_tls_parking_round_trip);
    RUN_TEST(test_codegen_tls_rewind_loops);
    RUN_TEST(test_codegen_tls_fault_frees_session);
    RUN_TEST(test_codegen_tls_parks_two_pairs);
    RUN_TEST(test_codegen_tls_match_subject_no_session);
    RUN_TEST(test_codegen_tls_match_subject_in_branch);
    RUN_TEST(test_codegen_tls_park_in_return);
    RUN_TEST(test_codegen_tls_renamed_native_park_in_return);
    RUN_TEST(test_codegen_tls_match_subject_round_trip);
    RUN_TEST(test_codegen_tls_handshake_name_mismatch_is_value);
    RUN_TEST(test_codegen_tls_no_session_is_value);
    RUN_TEST(test_codegen_tls_read_bad_max_faults);
    RUN_TEST(test_codegen_native_socket_tls_fault_names_the_call);
    RUN_TEST(test_codegen_native_tls_fault_names_the_operation);
    RUN_TEST(test_codegen_native_socket_poll_failure_fault_text);
    RUN_TEST(test_codegen_tls_write_direction_park);
    RUN_TEST(test_codegen_tls_http_round_trip);
    RUN_TEST(test_codegen_tls_http_bytes_round_trip);
    RUN_TEST(test_codegen_httpclient_loopback_plain);
    RUN_TEST(test_codegen_httpclient_bytes_loopback);
    RUN_TEST(test_codegen_httpclient_bytes_tls);
    RUN_TEST(test_codegen_httpclient_framing_and_timeouts);
    RUN_TEST(test_codegen_httpclient_errors);
    RUN_TEST(test_codegen_httpclient_tls_round_trip);
    RUN_TEST(test_codegen_httpclient_cancel_closes_tls);
    RUN_TEST(test_codegen_httpclient_session_keepalive);
    RUN_TEST(test_codegen_httpclient_handshake_deadline);
    RUN_TEST(test_codegen_httpclient_tls_peer_close);
    RUN_TEST(test_codegen_httpclient_session_cancel);
    RUN_TEST(test_codegen_httpclient_system_roots);
    RUN_TEST(test_codegen_httpclient_large_bodies);
    RUN_TEST(test_codegen_httpclient_session_stale_reply);
    RUN_TEST(test_codegen_httpclient_system_roots_unreadable);
    RUN_TEST(test_codegen_eu_tryprop_async_root_defers);
    RUN_TEST(test_codegen_classifier_serve_round_trip);
    RUN_TEST(test_codegen_tls_http_plaintext_client_gets_value);
    RUN_TEST(test_codegen_tls_http_peer_close_is_400);
    RUN_TEST(test_codegen_tls_http_write_backpressure_loop);
    RUN_TEST(test_codegen_tls_partial_write_exact_bytes);
    RUN_TEST(test_codegen_tls_write_response_cumulative_deadline);
    RUN_TEST(test_codegen_native_tls_read_operands_evaluated_once);
    RUN_TEST(test_codegen_native_tls_write_operands_evaluated_once);
    RUN_TEST(test_codegen_tls_read_timeout_fires_bounded);
    RUN_TEST(test_codegen_tls_handshake_timeout_fires_bounded);
    RUN_TEST(test_codegen_tls_handshake_timeout_in_stdlib);
    RUN_TEST(test_codegen_tls_serve_source_incremental);
    RUN_TEST(test_codegen_tls_serve_source_bytes_large);
    RUN_TEST(test_codegen_tls_http10_streamed_close_delimited);
    RUN_TEST(test_codegen_tls_write_timeout_fires_bounded);
    RUN_TEST(test_codegen_tls_bytes_round_trip);
    RUN_TEST(test_codegen_tls_read_bytes_timeout_fires_bounded);
    RUN_TEST(test_codegen_tls_write_bytes_timeout_fires_bounded);
    RUN_TEST(test_codegen_native_tls_read_bytes_operands_evaluated_once);
    RUN_TEST(test_codegen_native_tls_write_bytes_operands_evaluated_once);
    RUN_TEST(test_codegen_native_tls_renamed_native_round_trip);
    RUN_TEST(test_codegen_native_tls_renamed_only_eu_typedef_emitted);
    RUN_TEST(test_codegen_tls_http_read_timeout_is_408);
    RUN_TEST(test_codegen_native_user_task_shadows_tls_read);
    RUN_TEST(test_codegen_native_tls_shadow_with_genuine_async);
    RUN_TEST(test_codegen_native_str_of_u8_array);
    RUN_TEST(test_codegen_native_sys_has_library);
    RUN_TEST(test_codegen_native_sys_rows);
    RUN_TEST(test_codegen_native_cuda_args_cell_out);
    RUN_TEST(test_codegen_native_str_of_strided_u8_view);
    RUN_TEST(test_codegen_native_num_conversions);
    RUN_TEST(test_codegen_native_int_bad_string_value);
    RUN_TEST(test_codegen_native_fstring);
    RUN_TEST(test_codegen_native_format_spec);
    RUN_TEST(test_codegen_native_format_spec_radix);
    RUN_TEST(test_codegen_native_format_spec_zeropad_fill);
    RUN_TEST(test_codegen_native_fstring_self_doc);
    RUN_TEST(test_codegen_native_format_bad_radix_type);
    RUN_TEST(test_codegen_native_format_fault_msg_spec_char);
    RUN_TEST(test_codegen_native_format_fault_msg_type);
    RUN_TEST(test_codegen_native_format_fault_msg_width);
    RUN_TEST(test_codegen_native_format_fault_msg_int_prec);
    RUN_TEST(test_codegen_native_float_str_shortest_values);
    RUN_TEST(test_codegen_native_float_format_default_matches_str);
    RUN_TEST(test_codegen_native_float_parse_subnormal);
    RUN_TEST(test_codegen_native_float_str_roundtrip_battery);
    RUN_TEST(test_codegen_native_float_model_file_roundtrip);
    RUN_TEST(test_codegen_native_num_parse_from_file_line_alias);
    RUN_TEST(test_codegen_native_num_parse_long_string_no_truncation);
    RUN_TEST(test_codegen_native_bits_popcount);
    RUN_TEST(test_codegen_native_bits_rotl_contract);
    RUN_TEST(test_codegen_dunder_truediv);
    RUN_TEST(test_codegen_path_lexical);
    RUN_TEST(test_codegen_path_filesystem);
    RUN_TEST(test_codegen_meta_function_introspection);
    RUN_TEST(test_codegen_meta_parameter_types);
    RUN_TEST(test_codegen_meta_has_signature);
    RUN_TEST(test_codegen_meta_has_signature_generic);
    RUN_TEST(test_codegen_async_method);
    RUN_TEST(test_codegen_async_method_two_structs);
    RUN_TEST(test_codegen_async_method_calls_task);
    RUN_TEST(test_codegen_async_method_mut_self_vm);
    RUN_TEST(test_codegen_async_method_mut_self);
    RUN_TEST(test_codegen_async_method_mut_self_renamed_receiver);
    RUN_TEST(test_codegen_async_method_mut_self_stmt);
    RUN_TEST(test_codegen_async_method_mut_self_domain);
    RUN_TEST(test_codegen_async_method_mut_self_loop);
    RUN_TEST(test_codegen_borrow_recv_str_write);
    RUN_TEST(test_codegen_borrow_handle_struct_client);
    RUN_TEST(test_codegen_borrow_struct_arg_rw);
    RUN_TEST(test_codegen_borrow_aliases);
    RUN_TEST(test_codegen_borrow_method_list_struct_arg);
    RUN_TEST(test_codegen_borrow_frame);
    RUN_TEST(test_codegen_borrow_frame_pools);
    RUN_TEST(test_codegen_borrow_container);
    RUN_TEST(test_codegen_borrow_frame_declines);
    RUN_TEST(test_codegen_frame_giveup_settle);
    RUN_TEST(test_codegen_borrow_flow_module_deepcopy_declines);
    RUN_TEST(test_codegen_handle_move_owned_origins);
    RUN_TEST(test_codegen_async_method_mut_self_args_ret);
    RUN_TEST(test_codegen_async_method_mut_self_fallible_bang);
    RUN_TEST(test_codegen_async_method_mut_self_protocol_dispatch);
    RUN_TEST(test_codegen_async_method_mut_self_further_spawn_admitted);
    RUN_TEST(test_codegen_async_method_receiver_declines);
    RUN_TEST(test_codegen_async_method_receiver_byref_field_len_admitted);
    RUN_TEST(test_codegen_domain_binop_await);
    RUN_TEST(test_codegen_multi_await_expr);
    RUN_TEST(test_codegen_multi_await_three_mixed);
    RUN_TEST(test_codegen_multi_await_float);
    RUN_TEST(test_codegen_multi_await_match);
    RUN_TEST(test_codegen_select_arm_parks);
    RUN_TEST(test_codegen_select_arm_tryprop_ok);
    RUN_TEST(test_codegen_select_arm_tryprop_escapes);
    RUN_TEST(test_codegen_select_arm_send);
    RUN_TEST(test_codegen_recv_forwarder_bounded);
    RUN_TEST(test_codegen_recv_forwarder_bounded_inline);
    RUN_TEST(test_codegen_recv_forwarder_bounded_byref);
    RUN_TEST(test_codegen_select_arm_return);
    RUN_TEST(test_codegen_select_arm_return_timeout);
    RUN_TEST(test_codegen_priority_eight_bands);
    RUN_TEST(test_codegen_call_runs_in_caller_band);
    RUN_TEST(test_codegen_enum_negative_values);
    RUN_TEST(test_codegen_enum_negative_match);
    RUN_TEST(test_codegen_deferred_gate_lang);
    RUN_TEST(test_codegen_domain_await_left);
    RUN_TEST(test_codegen_domain_await_scrutinee);
    RUN_TEST(test_codegen_extern_out_uniform_lowers);
    RUN_TEST(test_codegen_await_expr_order_declines);
    RUN_TEST(test_codegen_tryprop_escape);
    RUN_TEST(test_codegen_bare_tryprop_stmt);
    RUN_TEST(test_codegen_bare_tryprop_stmt_contexts);
    RUN_TEST(test_codegen_bare_tryprop_stmt_parking_callee);
    RUN_TEST(test_codegen_bare_tryprop_stmt_parking_in_domain);
    RUN_TEST(test_codegen_sync_call_async_tryprop_loop_declines);
    RUN_TEST(test_codegen_sync_call_async_tryprop_domain_loop_declines);
    RUN_TEST(test_codegen_bare_tryprop_stmt_domain_joins_child);
    RUN_TEST(test_codegen_discard_call_name_collision);
    RUN_TEST(test_codegen_discard_call_macro_expansion_collision);
    RUN_TEST(test_codegen_async_method_task_name_collision);
    RUN_TEST(test_codegen_async_method_task_name_collision_sync);
    RUN_TEST(test_codegen_member_joint_task_collision_legal);
    RUN_TEST(test_codegen_member_joint_enum_collision_legal);
    RUN_TEST(test_codegen_internal_joint_run_collision_legal);
    RUN_TEST(test_codegen_internal_joint_copy_collision_legal);
    RUN_TEST(test_codegen_internal_joint_generic_copy_collision_legal);
    RUN_TEST(test_codegen_internal_joint_fn_copy_collision_legal);
    RUN_TEST(test_codegen_internal_joint_tuple_collision_legal);
    RUN_TEST(test_codegen_internal_joint_gen_collision_legal);
    RUN_TEST(test_codegen_internal_joint_struct_keyed_collision_legal);
    RUN_TEST(test_codegen_eu_typedef_name_collision_legal);
    RUN_TEST(test_codegen_eu_minted_sum_name_collision_legal);
    RUN_TEST(test_codegen_tuple_shape_name_collision_legal);
    RUN_TEST(test_codegen_native_bits_bit_length_contract);
    RUN_TEST(test_codegen_native_bits_all_ops);
    RUN_TEST(test_codegen_native_math_sqrt_round);
    RUN_TEST(test_codegen_native_regex_search);
    RUN_TEST(test_codegen_native_regex_captures);
    RUN_TEST(test_codegen_native_regex_search_captures);
    RUN_TEST(test_codegen_native_regex_search_span);
    RUN_TEST(test_codegen_native_regex_quantified_captures);
    RUN_TEST(test_codegen_native_datetime);
    RUN_TEST(test_codegen_native_secrets);
    RUN_TEST(test_codegen_native_string_ordering);
    RUN_TEST(test_codegen_native_char_ops);
    RUN_TEST(test_codegen_native_char_literals);
    RUN_TEST(test_codegen_native_bytes_literal_escapes);
    RUN_TEST(test_codegen_native_bytes_ops);
    RUN_TEST(test_codegen_native_bytes_print_repr);
    RUN_TEST(test_codegen_native_bytes_local_name);
    RUN_TEST(test_codegen_native_bytes_errunion_dedup);
    RUN_TEST(test_codegen_native_bytes_match_literal);
    RUN_TEST(test_codegen_native_bytes_await_result);
    RUN_TEST(test_codegen_native_bytes_index);
    RUN_TEST(test_codegen_native_bytes_index_oob_faults);
    RUN_TEST(test_codegen_native_bytes_slice);
    RUN_TEST(test_codegen_native_bytes_iter);
    RUN_TEST(test_codegen_native_bytes_in);
    RUN_TEST(test_codegen_native_bytes_ordering);
    RUN_TEST(test_codegen_native_bytes_hash);
    RUN_TEST(test_codegen_native_bytes_set_dict);
    RUN_TEST(test_codegen_native_bytes_containers);
    RUN_TEST(test_codegen_native_bytes_chan);
    RUN_TEST(test_codegen_native_bytes_sync_to_async);
    RUN_TEST(test_codegen_native_bytes_block_contexts);
    RUN_TEST(test_codegen_native_bytes_tuple_shape_dedup);
    RUN_TEST(test_codegen_native_tuple_shape_dedup_long_name);
    RUN_TEST(test_codegen_native_bytes_ctor_list);
    RUN_TEST(test_codegen_native_bytes_ctor_list_oob_faults);
    RUN_TEST(test_codegen_native_bytes_encode_decode);
    RUN_TEST(test_codegen_native_parse_embedded_nul);
    RUN_TEST(test_codegen_strings_edges_search);
    RUN_TEST(test_codegen_harness_output_over_512);
    RUN_TEST(test_codegen_strings_edges_ops);
    RUN_TEST(test_codegen_strings_edges_parse);
    RUN_TEST(test_codegen_strings_edges_parse_grammar);
    RUN_TEST(test_codegen_strings_edges_nan);
    RUN_TEST(test_codegen_strings_edges_zero_pad);
    RUN_TEST(test_codegen_strings_edges_replace_empty_faults);
    RUN_TEST(test_codegen_strings_edges_keyed);
    RUN_TEST(test_codegen_strings_edges_interned);
    RUN_TEST(test_codegen_native_bytes_decode_errors);
    RUN_TEST(test_codegen_native_bytes_hex);
    RUN_TEST(test_codegen_native_bytes_ctor_array);
    RUN_TEST(test_codegen_native_bytes_sock_round_trip);
    RUN_TEST(test_codegen_native_sock_read_bytes_timeout_fires_bounded);
    RUN_TEST(test_codegen_native_sock_write_bytes_timeout_fires_bounded);
    RUN_TEST(test_codegen_native_match_subject_sock_read_bytes_timeout);
    RUN_TEST(test_codegen_native_sock_write_bytes_data_evaluated_once);
    RUN_TEST(test_codegen_native_sock_read_bytes_operands_evaluated_once);
    RUN_TEST(test_codegen_native_bytes_sock_block_contexts);
    RUN_TEST(test_codegen_native_char_list);
    RUN_TEST(test_codegen_chars_literal_stays_infallible);
    RUN_TEST(test_codegen_native_print_char);
    RUN_TEST(test_codegen_native_operator_dunders);
    RUN_TEST(test_codegen_native_struct_sort);
    RUN_TEST(test_codegen_native_struct_ordering);
    RUN_TEST(test_codegen_native_sort);
    RUN_TEST(test_codegen_native_json_module);
    RUN_TEST(test_codegen_native_fallible_distinct_ok_halves);
    RUN_TEST(test_codegen_native_const_decl);
    RUN_TEST(test_codegen_native_const_expr);
    RUN_TEST(test_codegen_native_scientific_notation);
    RUN_TEST(test_codegen_native_math_constants);
    RUN_TEST(test_codegen_native_math_minmax);
    RUN_TEST(test_codegen_native_math_abs_pow_ceil);
    RUN_TEST(test_codegen_native_math_trig);
    RUN_TEST(test_codegen_native_math_c99);
    RUN_TEST(test_codegen_native_enum_direction);
    RUN_TEST(test_codegen_native_enum_ne);
    RUN_TEST(test_codegen_native_tuple_sum);
    RUN_TEST(test_codegen_native_tuple_index);
    RUN_TEST(test_codegen_native_value_truthiness);
    RUN_TEST(test_codegen_native_empty_list_typed);
    RUN_TEST(test_codegen_native_string_truthiness);
    RUN_TEST(test_codegen_native_list_mutation);
    RUN_TEST(test_codegen_native_list_append_grow);
    RUN_TEST(test_codegen_native_list_index_write_oob_faults);
    RUN_TEST(test_codegen_native_struct_field_augment);
    RUN_TEST(test_codegen_native_for_break);
    RUN_TEST(test_codegen_native_for_continue);
    RUN_TEST(test_codegen_native_while_break);
    RUN_TEST(test_codegen_park_for_hoist);
    RUN_TEST(test_codegen_sync_send_loop_temps);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
