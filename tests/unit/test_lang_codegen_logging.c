/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_logging.c
 * @brief The `logging` stdlib module on both backends (gitea #1452 L2..L4,
 *        tests/lang_cases/codegen/99_logging.velo).
 *
 * Both backends run ONE C renderer and writer, so parity alone is blind to a
 * wrong line: every row here is an ABSOLUTE expectation, of the stdout a case
 * prints after reading its log file back, or of the stderr it writes. One of
 * the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "velo/lang/loader.h"    /* velo_lang_loaded_t */
#include "velo/lang/stdlib.h"    /* velo_lang_stdlib_source */
#include "velo/lang/typecheck.h" /* velo_lang_typecheck_types */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The relative log files the cases write (the harness owns tearDown). */
static void
remove_case_logs(void)
{
    (void)remove("velo_logging_case.log");
    (void)remove("velo_logging_tasks.log");
    (void)remove("velo_logging_mode.log");
    (void)remove("velo_logging_levels.log");
    (void)remove("velo_logging_name.log");
    (void)remove("velo_logging_cap.log");
}

/* Every level on the root and a named logger, `log(level, msg)`, a level with
 * no name, the guard, a second call ignored, then `force` with append. */
void
test_logging_to_file(void)
{
    assert_codegen_loaded_pure_out(
        "logging_to_file",
        "True\nFalse\nroot\n"
        "DEBUG   |10|app|d\n"
        "INFO    |20|app|i\n"
        "WARNING |30|app|w\n"
        "ERROR   |40|app|e\n"
        "CRITICAL|50|app|c\n"
        "Level 15|15|app|custom\n"
        "DEBUG   |10|root|root d\n"
        "INFO    |20|root|root i\n"
        "WARNING |30|root|root w\n"
        "ERROR   |40|root|root e\n"
        "CRITICAL|50|root|root c\n"
        "Level 55|55|root|root custom\n"
        "INFO    |20|app|loop 0 of 2\n"
        "INFO    |20|app|loop 1 of 2\n"
        "INFO    |20|root|still on: a second call does nothing\n"
        "app> after force\n");
}

/* A logger's own level, by exact name with no hierarchy; NOTSET gives it
 * back to the root's; the root is the logger named "root"; a datefmt with
 * no conversion makes `%(asctime)s` fixed text. */
void
test_logging_logger_levels(void)
{
    assert_codegen_loaded_pure_out(
        "logging_logger_levels",
        "0\n10\n10\n0\n30\nroot\nTrue\nFalse\nFalse\n0\n"
        "True\n"
        "[%] DEBUG app.db db d\n"
        "[%] WARNING app app w\n"
        "[%] ERROR app app e\n"
        "[%] WARNING app.db db w\n"
        "[%] INFO root root i\n");
}

/* A bare `__name__` is "__main__" in the entry module in every block
 * context (a lambda, a loop, a match arm, a spawned task, a method, an
 * f-string, a const), and a local of that name shadows it. */
void
test_logging_main_name(void)
{
    assert_codegen_loaded_pure_out(
        "logging_main_name",
        "__main__|__main__+++|__main__|__main__|__main__|__main__!|__main__\n"
        "a local\n"
        "__main__|named by __name__\n");
}

/* An imported module's `__name__` is its own name, wherever it is read; the
 * entry module's stays "__main__". */
void
test_logging_module_name(void)
{
    static const char *const kMod =
        "\"\"\"mod\"\"\"\n"
        "import logging\n"
        "const WHO: str = __name__\n"
        "struct Box:\n    \"\"\"b\"\"\"\n    v: int\n"
        "    def where(self) -> str:\n        \"\"\"w\"\"\"\n"
        "        return __name__\n"
        "task named() -> str:\n    \"\"\"n\"\"\"\n"
        "    return logging.get_logger(__name__).name\n"
        "task contexts() -> str:\n    \"\"\"c\"\"\"\n"
        "    f = lambda: __name__\n"
        "    mut r = \"\"\n"
        "    for i in range(1):\n"
        "        if i == 0:\n            r = f()\n"
        "    return r + \"|\" + Box(1).where() + \"|\" + WHO\n";
    static const char *const kMain = "\"\"\"main\"\"\"\n"
                                     "import lgname_mod\n"
                                     "task main() -> None:\n"
                                     "    \"\"\"m\"\"\"\n"
                                     "    print(__name__)\n"
                                     "    print(lgname_mod.named())\n"
                                     "    print(lgname_mod.contexts())\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("lgname", kMod, kMain, &loaded);
    g_cg_expect_out =
        "__main__\nlgname_mod\nlgname_mod|lgname_mod|lgname_mod\n";
    assert_codegen_prog(loaded.merged, "logging_module_name");
    velo_lang_loaded_free(&loaded);
}

/* A macro's template reading `__name__` would fold to its CALLER's module:
 * refused when the two differ (DEC-MACRO-5, never a silent mis-resolution),
 * and `@capture(__name__)` asks for the caller's on purpose. Expanded in its
 * own module, it is that module's name. */
static const char *const kMacroMod =
    "\"\"\"mod\"\"\"\n"
    "@macro\ntask here() -> str:\n    \"\"\"h\"\"\"\n"
    "    return @quote(__name__)\n"
    "@macro\ntask caller() -> str:\n    \"\"\"c\"\"\"\n"
    "    return @quote(@capture(__name__))\n"
    "task within() -> str:\n    \"\"\"w\"\"\"\n"
    "    return @here()\n";

void
test_logging_macro_module_name(void)
{
    static const char *const kMain = "\"\"\"main\"\"\"\n"
                                     "from lgmac_mod import caller\n"
                                     "import lgmac_mod\n"
                                     "task main() -> None:\n"
                                     "    \"\"\"m\"\"\"\n"
                                     "    print(@caller())\n"
                                     "    print(lgmac_mod.within())\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("lgmac", kMacroMod, kMain, &loaded);
    g_cg_expect_out = "__main__\nlgmac_mod\n";
    assert_codegen_prog(loaded.merged, "logging_macro_module_name");
    velo_lang_loaded_free(&loaded);
}

void
test_logging_macro_foreign_module_name_refused(void)
{
    static const char *const kMain = "\"\"\"main\"\"\"\n"
                                     "from lgmac_mod import here\n"
                                     "task main() -> None:\n"
                                     "    \"\"\"m\"\"\"\n"
                                     "    print(@here())\n";
    velo_lang_loaded_t loaded = {0};
    codegen_load_two_files("lgmac", kMacroMod, kMain, &loaded);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    velo_error_code_t rc =
        velo_lang_typecheck_types(loaded.merged, &diag, &types);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(
        strstr(diag.msg, "macro 'here' reads '__name__', which here would be "
                         "the calling module's name"),
        diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* Records from spawned tasks after a park, each line whole. */
void
test_logging_from_tasks(void)
{
    assert_codegen_loaded_pure_out(
        "logging_from_tasks",
        "6\nw1 task 1 done\nw2 task 2 done\nw3 task 3 done\n");
}

/* The default destination: Python's defaults before any configuration (a
 * named logger too), then a stderr format; stdout untouched. */
void
test_logging_stderr_default(void)
{
    assert_codegen_stderr_is(
        "logging_stderr_default",
        "WARNING:root:w\nERROR:app.db:e\nINFO now shown\n");
}

/* A bad configuration faults in basic_config, with the reason. */
static void
assert_logging_fault(const char *name, const char *before, const char *msg)
{
    const char *src = velo_lang_stdlib_source("logging", 7);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<logging>",
                             "fault(f\"logging:", before, true, msg);
}

void
test_logging_bad_config_faults(void)
{
    assert_logging_fault(
        "logging_bad_format_faults", "before\n",
        "logging: unknown format key 'lineno' in '%(lineno)d %(message)s'");
    assert_logging_fault("logging_bad_filemode_faults", "",
                         "logging: filemode must be 'a' or 'w', not 'x'");
    assert_logging_fault("logging_unopenable_file_faults", "",
                         "logging: cannot open log file "
                         "'velo_no_such_dir/x.log': No such file or "
                         "directory");
    assert_logging_fault(
        "logging_bad_datefmt_faults", "",
        "logging: unknown datefmt directive '%f' in '%H:%M:%S.%f'");
    assert_logging_fault("logging_negative_cap_faults", "",
                         "logging: max_message_bytes must be 0 or more, not "
                         "-1");
}

/* docs/dos-census.md row L8 (gitea #2021): a message past the bound (16 KiB
 * by default) is cut at a character boundary, saying how much went; 0 is no
 * bound. */
void
test_logging_message_cap(void)
{
    assert_codegen_loaded_pure_out("logging_message_cap",
                                   "16405 mmm... (3616 bytes cut)|\n"
                                   "abcdefghij... (4 bytes cut)|\n"
                                   "abcdefghi... (3 bytes cut)|\n"
                                   "20001 mmmmmmmmmmmmmmmmmmmmmmm|\n"
                                   "\n");
}

/* Row L8: the 16 KiB bound holds before any basic_config, the path most
 * programs take (and the VM's reset between runs restores it). */
void
test_logging_default_cap_unconfigured(void)
{
    static char want[16384 + 64];
    static const char head[] = "WARNING:root:";
    size_t n = sizeof head - 1;
    memcpy(want, head, sizeof head); /* its NUL is overwritten next */
    memset(want + n, 'm', 16384);
    static const char tail[] = "... (616 bytes cut)\n";
    memcpy(want + n + 16384, tail, sizeof tail);
    assert_codegen_stderr_is("logging_default_cap_unconfigured", want);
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
    RUN_TEST(test_logging_to_file);
    RUN_TEST(test_logging_logger_levels);
    RUN_TEST(test_logging_main_name);
    RUN_TEST(test_logging_module_name);
    RUN_TEST(test_logging_macro_module_name);
    RUN_TEST(test_logging_macro_foreign_module_name_refused);
    RUN_TEST(test_logging_from_tasks);
    RUN_TEST(test_logging_stderr_default);
    RUN_TEST(test_logging_bad_config_faults);
    RUN_TEST(test_logging_message_cap);
    RUN_TEST(test_logging_default_cap_unconfigured);
    remove_case_logs();
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
