/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_native_privacy.c
 * @brief Only a standard module may declare `@native` (gitea #2136).
 *
 * A registry row is the standard library's private C: its module's velo code
 * checks what the row is handed. These load real files through the loader
 * (the one that tells a standard module, path `<name>`, from a user file) and
 * hold the refusal to both backends: the VM's run and the C generator.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h> /* _mkdir, _rmdir */
#else
#include <sys/stat.h> /* mkdir */
#include <unistd.h>   /* rmdir */
#endif

#include "velo/lang/codegen.h"
#include "velo/lang/diag.h"
#include "velo/lang/loader.h"
#include "velo/lang/typecheck.h"
#include "velo/lang/value.h"
#include "velo/lang/vm.h"
#include "velo/scheduler.h" /* velo_scheduler_reset_ids */

#include "unity.h"

/* Unique to this binary: ctest runs the lang binaries in one cwd. */
#define MAIN "velo_natp_main.velo"
#define UTIL "velo_natp_util.velo"
/* Named for standard modules, to prove a name is not a standard module; in a
 * directory of this binary's own, as the census form must be in the cwd. */
#define DIR "velo_natp_dir"
#define SIM DIR "/sim.velo"
#define DIR_MAIN DIR "/main.velo"
#if !defined(_WIN32)
#define STD_FORM "stdlib:os.velo"
#endif

#define REFUSED "only a standard module may declare '@native'"

void
setUp(void)
{
    velo_scheduler_reset_ids(); /* the loader spins an engine per file read */
#if defined(_WIN32)
    (void)_mkdir(DIR);
#else
    (void)mkdir(DIR, 0700);
#endif
}

void
tearDown(void)
{
    remove(MAIN);
    remove(UTIL);
    remove(SIM);
    remove(DIR_MAIN);
#if defined(_WIN32)
    (void)_rmdir(DIR);
#else
    (void)rmdir(DIR);
#endif
#if defined(STD_FORM)
    remove(STD_FORM);
#endif
}

static void
write_file(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(strlen(data), fwrite(data, 1, strlen(data), f));
    fclose(f);
}

/* Load @p entry and hold its check, its VM run and its C generation to the
 * refusal, naming @p row; the check's diagnostic is in @p path. */
static void
assert_refused(const char *entry, const char *row, const char *path)
{
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(entry, &loaded, &diag), diag.msg);

    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_lang_eval_diag_t cd = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_typecheck_diags(loaded.merged, &cd, &diags, NULL, NULL));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(cd.msg, REFUSED), cd.msg);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(cd.msg, row), cd.msg);
    bool in_path = false;
    for (size_t i = 0; i < diags.count; i++) {
        const char *p = diags.items[i].path;
        /* NULL is "the file being compiled", the entry. */
        if (p != NULL ? strcmp(p, path) == 0 : strcmp(entry, path) == 0) {
            in_path = true;
        }
    }
    TEST_ASSERT_TRUE_MESSAGE(in_path, path);
    velo_lang_diag_list_destroy(&diags);

    velo_lang_cell_t v = velo_lang_cell_none();
    velo_lang_eval_diag_t vd = {0};
    TEST_ASSERT_EQUAL_INT(
        VELO_ERROR_LANG_TYPE,
        velo_lang_run_vm(loaded.merged, "main", &v, NULL, &vd));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(vd.msg, REFUSED), vd.msg);

    FILE *sink = tmpfile();
    TEST_ASSERT_NOT_NULL(sink);
    velo_lang_eval_diag_t gd = {0};
    velo_error_code_t rc = velo_lang_codegen_c(loaded.merged, sink, &gd);
    fclose(sink);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_TYPE, rc);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(gd.msg, REFUSED), gd.msg);
    velo_lang_loaded_free(&loaded);
}

/* The issue's program: a user main binding `sim` and `os` handle rows. */
void
test_user_main_binding_os_and_sim_rows_is_refused(void)
{
    write_file(MAIN, "\"\"\"m\"\"\"\n"
                     "@native[module=\"sim\", name=\"world_discard\"]\n"
                     "task wdis(id: int) -> None\n"
                     "@native[module=\"os\", name=\"session_close\"]\n"
                     "task sclose(id: int) -> None\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    wdis(123456789)\n    sclose(0)\n    return 0\n");
    assert_refused(MAIN, "sim.world_discard", MAIN);
}

/* An imported user module is no more trusted than the main one. */
void
test_user_import_binding_a_row_is_refused(void)
{
    write_file(UTIL, "\"\"\"Helpers.\"\"\"\n"
                     "@native[module=\"os\", name=\"env_set\"]\n"
                     "task eset(id: int, name: str, value: str) -> int\n");
    write_file(MAIN, "\"\"\"m\"\"\"\n"
                     "from velo_natp_util import eset\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    return eset(0, \"A\", \"B\")\n");
    assert_refused(MAIN, "os.env_set", UTIL);
}

/* A user file named like a standard module is a user module: as the entry
 * (its path ends in ".velo"), and beside a program that imports `sim` (the
 * standard module is consulted first, so the file is never read). */
void
test_user_file_named_like_a_stdlib_module_is_refused(void)
{
    write_file(SIM, "\"\"\"Not the standard sim.\"\"\"\n"
                    "@native[module=\"sim\", name=\"world_new\"]\n"
                    "task world_new() -> int\n"
                    "task main() -> int:\n    \"\"\"d\"\"\"\n"
                    "    return world_new()\n");
    assert_refused(SIM, "sim.world_new", SIM);

    write_file(DIR_MAIN, "\"\"\"m\"\"\"\n"
                         "import sim\n"
                         "task main() -> int:\n    \"\"\"d\"\"\"\n"
                         "    w = sim.new_world()\n    return 0\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(DIR_MAIN, &loaded, &diag), diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

#if defined(STD_FORM)
/* The census form `stdlib:<m>.velo` loads the embedded module only when no
 * file of that name exists; a real file of that name is a user module. */
void
test_real_file_spelled_as_the_stdlib_form_is_refused(void)
{
    write_file(STD_FORM, "\"\"\"Not the standard os.\"\"\"\n"
                         "@native[module=\"os\", name=\"session_close\"]\n"
                         "task sclose(id: int) -> None\n"
                         "task main() -> int:\n    \"\"\"d\"\"\"\n"
                         "    sclose(0)\n    return 0\n");
    assert_refused(STD_FORM, "os.session_close", STD_FORM);
}
#endif

/* Standard modules still bind: their own rows (`bits`), another module's
 * (`sys` binds `os.env_get`), and as a census's `stdlib:<m>.velo` entry. */
void
test_standard_modules_still_bind(void)
{
    write_file(MAIN, "\"\"\"m\"\"\"\n"
                     "import bits\n"
                     "import sys\n"
                     "task main() -> int:\n    \"\"\"d\"\"\"\n"
                     "    if sys.getenv(\"VELO_NATP_UNSET_VAR\") != \"\":\n"
                     "        return 1\n"
                     "    return bits.popcount(255)\n");
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file(MAIN, &loaded, &diag), diag.msg);
    velo_lang_cell_t v = velo_lang_cell_none();
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_run_vm(loaded.merged, "main", &v, NULL, &diag),
        diag.msg);
    TEST_ASSERT_EQUAL_INT64(8, v.as.i);
    velo_lang_loaded_free(&loaded);

    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_load_file("stdlib:os.velo", &loaded, &diag),
        diag.msg);
    velo_lang_typeinfo_t *types = NULL;
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_lang_typecheck_types(loaded.merged, &diag, &types),
        diag.msg);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
}

/* A standard module's synthetic path always holds its embedded source: a
 * caller-supplied source under that path is refused by the loader. */
void
test_supplied_source_under_a_stdlib_path_is_refused(void)
{
    const char *src = "\"\"\"m\"\"\"\n"
                      "@native[module=\"sim\", name=\"world_discard\"]\n"
                      "task wdis(id: int) -> None\n"
                      "task main() -> int:\n    \"\"\"d\"\"\"\n"
                      "    wdis(1)\n    return 0\n";
    velo_lang_loaded_t loaded;
    velo_lang_diag_list_t diags;
    velo_lang_diag_list_init(&diags);
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lang_load_source_diags("<sim>", src, strlen(src),
                                                      &loaded, &diags, &diag));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, "supplied source"), diag.msg);
    velo_lang_diag_list_destroy(&diags);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_user_main_binding_os_and_sim_rows_is_refused);
    RUN_TEST(test_user_import_binding_a_row_is_refused);
    RUN_TEST(test_user_file_named_like_a_stdlib_module_is_refused);
#if defined(STD_FORM)
    RUN_TEST(test_real_file_spelled_as_the_stdlib_form_is_refused);
#endif
    RUN_TEST(test_standard_modules_still_bind);
    RUN_TEST(test_supplied_source_under_a_stdlib_path_is_refused);
    return UNITY_END();
}
