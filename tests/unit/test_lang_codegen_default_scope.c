/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_default_scope.c
 * @brief A default is evaluated in its declaration scope, on both backends
 *        (gitea #2084, tests/lang_cases/codegen/180_default_scope.velo).
 *
 * Each row compiles the case to C, runs it and compares it to the VM, and its
 * stdout is an ABSOLUTE expectation: both backends read a caller's local
 * named like a task a default calls, so parity alone was blind to it. One of
 * the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>
#include <string.h>

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The module default_scope_cross_module imports, written beside the case
 * (the loader resolves an import from the importer's directory, the cwd
 * here). */
#define DSCOPE_LIB "velo_dscope_lib.velo"

/* A task's defaults: a call, a constant, a task value, a constructor, a
 * generic's and a generator's, under caller locals, comprehension and lambda
 * variables named like them. */
void
test_default_scope_task(void)
{
    assert_codegen_out("default_scope_task", "1 8 11 3 1 1\n0\n1\n[101, 201]\n"
                                             "1001\n99 50\n3 5\n");
}

/* A method's default, from a task and from a method with a same-named
 * parameter. */
void
test_default_scope_method(void)
{
    assert_codegen_out("default_scope_method", "6 6007 99\n");
}

/* A struct field's defaults at a positional and a keyword constructor. */
void
test_default_scope_field(void)
{
    assert_codegen_out("default_scope_field", "1 1 6 99 40\n1 6\n");
}

/* A parking task's and method's defaults, called and spawned. */
void
test_default_scope_parking(void)
{
    assert_codegen_out("default_scope_parking", "1 1 6 99\n");
}

/* Across modules: a default reading a module alias a local shadows, and a
 * module's defaults naming its private helper and constant. */
void
test_default_scope_cross_module(void)
{
    FILE *f = fopen(DSCOPE_LIB, "wb");
    TEST_ASSERT_NOT_NULL(f);
    static const char lib[] =
        "\"\"\"A module whose defaults name its private names.\"\"\"\n"
        "const LIMIT: int = 4\n"
        "const _K: int = 7\n"
        "task _helper() -> int:\n"
        "    \"\"\"lib-private\"\"\"\n"
        "    return 40\n"
        "task helper() -> int:\n"
        "    \"\"\"public\"\"\"\n"
        "    return 2\n"
        "task lib_task(k: int = _helper() + _K) -> int:\n"
        "    \"\"\"a task default\"\"\"\n"
        "    return k\n"
        "struct Box:\n"
        "    \"\"\"a method default\"\"\"\n"
        "    n: int\n"
        "    def add(self, k: int = _K + _helper()) -> int:\n"
        "        \"\"\"sync\"\"\"\n"
        "        return self.n + k\n"
        "struct Rec:\n"
        "    \"\"\"a field default\"\"\"\n"
        "    a: int\n"
        "    c: int = _helper() + _K\n";
    const size_t n = strlen(lib);
    const size_t wrote = fwrite(lib, 1, n, f);
    fclose(f);
    TEST_ASSERT_EQUAL_size_t(n, wrote);
    /* The harness owns tearDown; TEST_PROTECT catches a failed assert's
     * longjmp so the module file is removed either way. */
    if (TEST_PROTECT()) {
        assert_codegen_loaded_out("default_scope_cross_module",
                                  "42 40\n47 49 47\n");
    }
    (void)remove(DSCOPE_LIB);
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
    RUN_TEST(test_default_scope_task);
    RUN_TEST(test_default_scope_method);
    RUN_TEST(test_default_scope_field);
    RUN_TEST(test_default_scope_parking);
    RUN_TEST(test_default_scope_cross_module);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
