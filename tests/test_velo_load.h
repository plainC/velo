/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_velo_load.h
 * @brief Load a domain.velo test case through the REAL multi-file loader.
 *
 * The lang harnesses lex + parse a case's source directly, which can never
 * exercise an `from math import sqrt`: the import graph belongs to the loader,
 * and @ref velo_lang_load_file takes a PATH, not a buffer. So write the case's
 * source to a temp `.velo` file and load THAT — the same entry point
 * `velo prog.velo` runs, rather than a test-only in-memory variant that
 * production never takes (which would prove nothing about the shipping path).
 *
 * The embedded standard library (velo/lang/stdlib.h) resolves BEFORE the
 * filesystem, so `from math import sqrt` needs no sibling file and the temp
 * file can live anywhere — the cwd is enough. A case importing a NON-stdlib
 * module would need its sibling written beside it; none does today.
 *
 * A loaded file's token list owns its own copy of the source, so the temp file
 * is removed as soon as the load returns — nothing downstream reads it again.
 */
#ifndef VELO_TEST_VELO_LOAD_H
#define VELO_TEST_VELO_LOAD_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/loader.h"
#include "velo/lang/value.h" /* velo_lang_eval_diag_t */
#include "velo/types.h"      /* velo_error_code_t */

#include "test_velo_case.h" /* velo_case */
#include "unity.h"

/* Room for "velo_case_" + a <group>_<case> tag + ".velo". */
#define VELO_CASE_TMP_MAX 320

/**
 * Write @p src to `velo_case_<tag>.velo` in the cwd and load it — and every
 * module it imports — through @ref velo_lang_load_file.
 *
 * @p tag must make the FILENAME unique across every concurrently-running test
 * process, not merely within this one: `ctest -j` runs the lang binaries side
 * by side and CMakeMacros.cmake sets no WORKING_DIRECTORY, so they all share
 * one cwd. A "<group>_<case>" tag holds only because no two binaries load the
 * same group+case — true today (typecheck/parity/codegen each own their group),
 * but a convention, not a mechanism. Load the same case from two binaries and
 * they race for the file rather than failing cleanly; give one of them its own
 * tag (or add the pid) if that day comes.
 *
 * A failure to write the temp file is test-infrastructure breakage, not a
 * language outcome, so it fails the test here rather than returning a code the
 * caller would read as a compile error. Release @p out with
 * @ref velo_lang_loaded_free — AFTER any velo_lang_program_t built from it.
 */
static velo_error_code_t
velo_case_load_src(const char *src, const char *tag, velo_lang_loaded_t *out,
                   velo_lang_eval_diag_t *diag)
{
    char path[VELO_CASE_TMP_MAX];
    int n = snprintf(path, sizeof path, "velo_case_%s.velo", tag);
    TEST_ASSERT_TRUE_MESSAGE(n > 0 && n < (int)sizeof path,
                             "case tag too long");

    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL_MESSAGE(fp, path);
    size_t len = strlen(src);
    size_t nw = fwrite(src, 1, len, fp);
    int closed = fclose(fp);
    if (nw != len || closed != 0) {
        (void)remove(path);
        TEST_FAIL_MESSAGE("could not write the case's temp .velo file");
    }

    velo_error_code_t e = velo_lang_load_file(path, out, diag);
    (void)remove(path); /* the loaded token lists own the source copy */
    return e;
}

/**
 * @ref velo_case_load_src for a case named @p name in the group @p group
 * (`lang_cases/<group>.velo` or the directory `lang_cases/<group>/`, see
 * @ref velo_case).
 */
static velo_error_code_t
velo_case_load(const char *group, const char *name, velo_lang_loaded_t *out,
               velo_lang_eval_diag_t *diag)
{
    /* Build the tag BEFORE reading the case: a Unity assertion longjmps to the
     * runner, so anything already on the heap would leak. This orders the one
     * avoidable leak away; the asserts inside velo_case_load_src still jump
     * past this free, but those fire only when the temp file itself cannot be
     * written — infrastructure breakage on an already-failing test, and the
     * same shape every velo_case caller already has. */
    char tag[VELO_CASE_NAME_MAX];
    int n = snprintf(tag, sizeof tag, "%s_%s", group, name);
    TEST_ASSERT_TRUE_MESSAGE(n > 0 && n < (int)sizeof tag, name);
    char *src = velo_case(group, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, name);
    velo_error_code_t e = velo_case_load_src(src, tag, out, diag);
    free(src);
    return e;
}

#endif /* VELO_TEST_VELO_LOAD_H */
