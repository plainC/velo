/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_method_defaults.c
 * @brief Defaulted method parameters on both backends (gitea #2072,
 *        tests/lang_cases/codegen/179_method_defaults.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation, so both backends going wrong the same way
 * still fails. The refusals are test_lang_typecheck_generics_inference.c's.
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The module method_defaults_cross_module imports, written beside the case
 * (the loader resolves an import from the importer's directory, the cwd
 * here). */
#define MDEF_LIB "velo_mdef_lib.velo"

/* Omitted, positional, keyword and keyword-only arguments; a module constant;
 * a fresh mutable default per call; arguments evaluated as written (`eval`);
 * an enum method; a sibling call; a `mut` parameter kept into. */
void
test_method_defaults_calls(void)
{
    assert_codegen_out("method_defaults_calls",
                       "6 15 12 7\n11 30 3 39 37\n1 1 3\n"
                       "eval 3\neval 1\neval 2\neval 4\n153 142\n10 2\n"
                       "12 3-0 3+0 3-1\n");
}

/* A defaulted method call in each block context. */
void
test_method_defaults_contexts(void)
{
    assert_codegen_out("method_defaults_contexts",
                       "11 12 15 17\n[\"n0\", \"n1\"] [\"z0\", \"z1\"] "
                       "[\"n0\"]\ng 0\ng 1\ng 2\nh 0\nh 5\nelse 10\nif 11\n"
                       "bad 30\nok 11 12\n13 11-n1 [10, 11, 12]\ndom 12\n"
                       "w 21\ndefer 11\n");
}

/* A parking method's defaults, from a task and from a spawned child. */
void
test_method_defaults_parking(void)
{
    assert_codegen_out("method_defaults_parking",
                       "t 1\nt 6\nx 7\ny 9\n1 6 7 9\nn=109 n=9\nt 41\nc 42\n"
                       "child 83\n");
}

/* A generic struct's method: a List[T] default and a lambda default. */
void
test_method_defaults_generic(void)
{
    assert_codegen_out("method_defaults_generic",
                       "1 1 3\n[4, 2, 4, 2] [4, 3] [4, 9, 4, 9, 4, 9]\n"
                       "1 2 [\"q\", \"r\", \"q\", \"r\"]\n8 6\n");
}

/* A default is the method's code: it names its own module's private helper
 * and constant, not the importer's same-named ones (48 and 41, not 1100 and
 * 100). */
void
test_method_defaults_cross_module(void)
{
    FILE *f = fopen(MDEF_LIB, "wb");
    TEST_ASSERT_NOT_NULL(f);
    static const char lib[] =
        "\"\"\"A module whose method defaults name its private names.\"\"\"\n"
        "import time\n"
        "const _K: int = 7\n"
        "task _helper() -> int:\n"
        "    \"\"\"lib-private\"\"\"\n"
        "    return 40\n"
        "struct Acc:\n"
        "    \"\"\"acc\"\"\"\n"
        "    n: int\n"
        "    def add(self, k: int = _K + _helper()) -> int:\n"
        "        \"\"\"sync\"\"\"\n"
        "        return self.n + k\n"
        "    def slow(self, k: int = _helper(), *, tag: str = f\"t{_K}\") "
        "-> str:\n"
        "        \"\"\"parks\"\"\"\n"
        "        time.sleep(0)\n"
        "        return f\"{tag}:{self.n + k}\"\n";
    const size_t n = strlen(lib);
    const size_t wrote = fwrite(lib, 1, n, f);
    fclose(f);
    TEST_ASSERT_EQUAL_size_t(n, wrote);
    /* The harness owns tearDown; TEST_PROTECT catches a failed assert's
     * longjmp so the module file is removed either way. */
    if (TEST_PROTECT()) {
        assert_codegen_loaded_out("method_defaults_cross_module",
                                  "48 3\nt7:41 z:41\nt7:6\n");
    }
    (void)remove(MDEF_LIB);
}

/* Through a protocol (DEC-2072-1 (a)): the slot declares no default, so every
 * argument is passed, by position or by the slot's keyword names, to a
 * parking and a plain dispatch (`eval` shows the written order); an
 * implementation's own default serves a direct call. */
void
test_method_defaults_protocol(void)
{
    assert_codegen_out("method_defaults_protocol",
                       "5 9 12\neval 5\neval 10\nt 11 45\neval 5\neval 10\n"
                       "t 11 45\n3 4\neval 3\n<abab >ababab =ab\n~c\n");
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
    RUN_TEST(test_method_defaults_calls);
    RUN_TEST(test_method_defaults_contexts);
    RUN_TEST(test_method_defaults_parking);
    RUN_TEST(test_method_defaults_generic);
    RUN_TEST(test_method_defaults_cross_module);
    RUN_TEST(test_method_defaults_protocol);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
