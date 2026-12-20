/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_reserved_names.c
 * @brief A user name spelled like a C name the emitted unit already uses is
 *        escaped (gitea #2145,
 * tests/lang_cases/codegen/187_reserved_names.velo).
 *
 * A local named `VELO_SUCCESS` shadowed the runtime's constant in the emitted
 * function, so every error guard was false and the native body skipped its
 * work while the VM ran it; other runtime, C and C library names failed to
 * compile. One case per family runs natively and on the VM with an absolute
 * expectation, and test_reserved_covers_every_header_macro holds
 * is_c_reserved to every macro the runtime's headers define on this host.
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/codegen_internal.h" /* is_c_reserved */
#include "velo/lang/mangle_reserved.h"
#include "velo/lang/native.h" /* velo_lang_native_at */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

/* The escape is one more `_` (with trailing underscores ignored by the
 * check, names differing only in them stay apart), or the joint after C's own
 * `_X` spelling. */
void
test_reserved_escape_is_one_to_one(void)
{
    TEST_ASSERT_TRUE(is_c_reserved("free", 4));
    TEST_ASSERT_TRUE(is_c_reserved("free_", 5));
    TEST_ASSERT_TRUE(is_c_reserved("VELO_SUCCESS__", 14));
    TEST_ASSERT_FALSE(is_c_reserved("total", 5));
    TEST_ASSERT_FALSE(is_c_reserved("_private", 8));
    /* Ordinary names an `@export` mirror carries keep their spelling. */
    static const char *const plain[] = {"ENABLED", "ERROR", "BUF_MAX",
                                        "SIGNAL",  "PRICE", "clCount"};
    for (size_t i = 0; i < sizeof plain / sizeof plain[0]; i++) {
        TEST_ASSERT_FALSE_MESSAGE(
            is_c_reserved(plain[i], (uint32_t)strlen(plain[i])), plain[i]);
    }
    TEST_ASSERT_EQUAL_STRING("", c_reserved_escape("total", 5));
    TEST_ASSERT_EQUAL_STRING("_", c_reserved_escape("free_", 5));
    /* A prefix family takes the joint: `_WCHAR_T_DEFINED_` is a macro. */
    TEST_ASSERT_EQUAL_STRING("___", c_reserved_escape("_WCHAR_T_DEFINED", 16));
    /* The compiler's own names are never escaped. */
    TEST_ASSERT_FALSE(is_c_reserved("velo__for0_iter", 15));
    TEST_ASSERT_FALSE(is_c_reserved("unpack___I___0", 14));
    /* The table is searched by bsearch: an entry out of order would miss. */
    TEST_ASSERT_TRUE(cg_reserved_table_sorted());
}

/* Every registry row the C backend lowers to a direct call names its C
 * function: one outside the runtime's names is called bare inside the
 * user's body (the `math` rows call libm), so a local may not take it. */
void
test_reserved_covers_every_native_cname(void)
{
    for (int i = 0; velo_lang_native_at(i) != NULL; i++) {
        const char *c = velo_lang_native_at(i)->cname;
        if (c == NULL) {
            continue;
        }
        size_t n = strcspn(c, "(");
        if (!is_c_reserved(c, (uint32_t)n)) {
            char msg[160];
            snprintf(msg, sizeof msg, "row C name `%s` is not is_c_reserved",
                     c);
            TEST_FAIL_MESSAGE(msg);
        }
    }
}

#if VELO_CG_RUNS

/* The runtime's success code as a local, beside checked reads. */
void
test_reserved_runtime_constant(void)
{
    assert_codegen_out("reserved_runtime_constant", "done 1\n30\n");
}

/* A runtime function, type, macro and thread-local as names. */
void
test_reserved_runtime_names(void)
{
    assert_codegen_out("reserved_runtime_names", "6 [2, 4] 4 6\n");
}

/* C type names and C11/C23 keywords as names. */
void
test_reserved_c_types_and_keywords(void)
{
    assert_codegen_out("reserved_c_types_and_keywords", "30 21 3\n");
}

/* C library macros and bare-called functions, and the escape one-to-one. */
void
test_reserved_libc_names(void)
{
    assert_codegen_out("reserved_libc_names", "21 10 20 30 m\n");
}

/* libm functions a `math` row calls, an `@extern`'s C symbol and GNU C's
 * macros as names. */
void
test_reserved_unit_c_functions(void)
{
#if defined(VELO_LANG_HAVE_FFI)
    assert_codegen_out("reserved_unit_c_functions", "7 65 12 13\n");
#else
    TEST_IGNORE_MESSAGE("no libffi: the VM oracle cannot call the C function");
#endif
}

/* An `@extern` symbol holding a digit is one symbol: a local of that name
 * is escaped. Read off the emitted C (no sqlite3 to compile against). */
void
test_reserved_extern_symbol_with_digit(void)
{
    char *src = velo_case("codegen", "reserved_extern_symbol_with_digit");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load_src(src, "reserved_extern_symbol_with_digit", &loaded,
                           &diag),
        diag.msg);
    free(src);
    enum { CAP = 1 << 20 };
    char *c = malloc(CAP);
    TEST_ASSERT_NOT_NULL(c);
    emit_c_text(loaded.merged, c, CAP);
    TEST_ASSERT_NOT_NULL(strstr(c, "sqlite3_open_ = "));
    TEST_ASSERT_NOT_NULL(strstr(c, "sqlite3_open("));
    free(c);
    velo_lang_loaded_free(&loaded);
}

/* A struct field keeps its spelling beside an `@extern` symbol of that name:
 * only the unit-independent escape reaches a field. */
void
test_reserved_field_keeps_spelling(void)
{
    char *src = velo_case("codegen", "reserved_field_keeps_spelling");
    TEST_ASSERT_NOT_NULL(src);
    velo_lang_loaded_t loaded;
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load_src(src, "reserved_field_keeps_spelling", &loaded,
                           &diag),
        diag.msg);
    free(src);
    enum { CAP = 1 << 20 };
    char *c = malloc(CAP);
    TEST_ASSERT_NOT_NULL(c);
    emit_c_text(loaded.merged, c, CAP);
    TEST_ASSERT_NOT_NULL(strstr(c, "int64_t llabs;"));
    TEST_ASSERT_NULL(strstr(c, "llabs_"));
    free(c);
    velo_lang_loaded_free(&loaded);
#if defined(VELO_LANG_HAVE_FFI) /* the VM side calls C */
    assert_codegen_out("reserved_field_keeps_spelling", "3\n");
#endif
}

/* A local spelled like a declaration's C name under the unit's `@abi`
 * prefix. */
void
test_reserved_abi_prefix(void)
{
    assert_codegen_out("reserved_abi_prefix", "2 5\n");
}

#if !defined(_WIN32)
enum { MACROS_CAP = 1 << 20 };

/* Every macro the runtime's headers (each file under include/ licensed as
 * runtime) define with this host's compiler under -std=@p std is a name
 * is_c_reserved escapes (or one no source can spell), and its escape is not a
 * macro too. A host whose C library defines a macro the table misses fails
 * here. */
static void
check_header_macros(const char *std)
{
    char cmd[2048];
    int n = snprintf(
        cmd, sizeof cmd,
        "cd \"%s\" && for h in $(grep -rl --include='*.h' "
        "'AdditionRef-Velo-Runtime' velo | sort); do "
        "printf '#include \"%%s\"\\n' \"$h\" | "
        "\"%s\" -std=%s -I . -E -dM -x c - 2>/dev/null; done | sort -u",
        VELO_CG_INCLUDE, VELO_CC, std);
    CG_CMD_FITS(n, cmd);
    FILE *p = cg_popen(cmd);
    TEST_ASSERT_NOT_NULL(p);
    char *names = malloc(MACROS_CAP);
    TEST_ASSERT_NOT_NULL(names);
    size_t used = 0;
    size_t count = 0;
    char line[4096];
    while (fgets(line, sizeof line, p) != NULL) {
        if (strncmp(line, "#define ", 8) != 0) {
            continue;
        }
        const char *s = line + 8;
        size_t len = strcspn(s, " (\n");
        TEST_ASSERT_TRUE(used + len + 2 < MACROS_CAP);
        memcpy(names + used, s, len);
        names[used + len] = '\0';
        /* A name no source identifier can spell needs no escape. */
        bool spellable = !velo_mangle_has_runtime_prefix(s, (uint32_t)len) &&
                         !velo_mangle_contains_sep(s, (uint32_t)len);
        if (spellable && !is_c_reserved(s, (uint32_t)len)) {
            char msg[256];
            snprintf(msg, sizeof msg,
                     "-std=%s: macro `%s` is not is_c_reserved", std,
                     names + used);
            TEST_FAIL_MESSAGE(msg);
        }
        used += len + 1;
        count++;
    }
    (void)cg_pclose(p);
    /* The runtime's own headers alone define hundreds. A header this host
     * cannot preprocess (OpenCL's without its SDK) is left out. */
    TEST_ASSERT_GREATER_THAN(500, count);
    for (size_t i = 0; i < used; i += strlen(names + i) + 1) {
        const char *a = names + i;
        size_t alen = strlen(a);
        const char *esc = c_reserved_escape(a, (uint32_t)alen);
        size_t elen = strlen(esc);
        if (elen == 0) {
            continue;
        }
        for (size_t j = 0; j < used; j += strlen(names + j) + 1) {
            const char *b = names + j;
            if (strlen(b) == alen + elen && memcmp(a, b, alen) == 0 &&
                memcmp(b + alen, esc, elen) == 0) {
                char msg[256];
                snprintf(msg, sizeof msg,
                         "macro `%s` is the escape of macro `%s`", b, a);
                TEST_FAIL_MESSAGE(msg);
            }
        }
    }
    free(names);
}

/* ISO C, as the parity flags compile, and GNU C, as an app built through
 * cmake/VeloApp.cmake compiles. */
void
test_reserved_covers_every_header_macro(void)
{
    check_header_macros("c11");
    check_header_macros("gnu11");
}
#endif /* !_WIN32 */

#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
    RUN_TEST(test_reserved_escape_is_one_to_one);
    RUN_TEST(test_reserved_covers_every_native_cname);
#if VELO_CG_RUNS
    RUN_TEST(test_reserved_runtime_constant);
    RUN_TEST(test_reserved_runtime_names);
    RUN_TEST(test_reserved_c_types_and_keywords);
    RUN_TEST(test_reserved_libc_names);
    RUN_TEST(test_reserved_unit_c_functions);
    RUN_TEST(test_reserved_abi_prefix);
    RUN_TEST(test_reserved_extern_symbol_with_digit);
    RUN_TEST(test_reserved_field_keeps_spelling);
#if !defined(_WIN32)
    RUN_TEST(test_reserved_covers_every_header_macro);
#endif
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
