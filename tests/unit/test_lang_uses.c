/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_uses.c
 * @brief The capability classes (velo/lang/native.h VELO_NAT_USES_*): the
 * `native_uses_classified` gate, which refuses a registry row or a by-name
 * builtin with no class, and the class names the `uses` fact prints. What a
 * task reaches is pinned by the `--facts` goldens (tests/query_cases).
 * Also each row's `touches` column (VELO_NAT_TOUCHES_*): the
 * `native_touches_filled` gate, which refuses a row left at zero, and a row
 * of each class.
 */

#include <string.h>

#include "velo/lang/builtin_names.h"
#include "velo/lang/native.h"
#include "velo/lang/uses.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* The gate: every way out of the language names its class. */
static void
test_native_uses_classified(void)
{
    const char *bad = velo_lang_builtin_first_unclassified();
    TEST_ASSERT_NULL_MESSAGE(bad, bad != NULL ? bad : "");
}

/* A class is a set: NONE never rides with another class. */
static void
test_none_is_alone(void)
{
    for (int i = 0; velo_lang_native_at(i) != NULL; i++) {
        unsigned u = velo_lang_native_at(i)->uses;
        if ((u & VELO_NAT_USES_NONE) != 0) {
            TEST_ASSERT_EQUAL_UINT_MESSAGE(VELO_NAT_USES_NONE, u,
                                           velo_lang_native_at(i)->name);
        }
    }
}

/* A few rows whose class a reader would check first. */
static void
test_known_rows(void)
{
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_USES_FS, velo_lang_builtin_uses("open", 4));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_USES_NONE,
                           velo_lang_builtin_uses("len", 3));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_USES_NONE,
                           velo_lang_builtin_uses("print", 5));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_USES_NET,
                           velo_lang_builtin_uses("connect", 7));
    TEST_ASSERT_EQUAL_UINT(0, velo_lang_builtin_uses("no_such_builtin", 15));
    int row = velo_lang_native_find_in_module("secrets", "os_random", 9);
    TEST_ASSERT_TRUE(row >= 0);
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_USES_ENTROPY,
                           velo_lang_native_at(row)->uses);
    row = velo_lang_native_find_in_module("datetime", "monotonic_ns", 12);
    TEST_ASSERT_TRUE(row >= 0);
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_USES_CLOCK, velo_lang_native_at(row)->uses);
}

/* The gate: every row says what a concurrent copy of its call could see. */
static void
test_native_touches_filled(void)
{
    for (int i = 0; velo_lang_native_at(i) != NULL; i++) {
        TEST_ASSERT_NOT_EQUAL_MESSAGE(0, velo_lang_native_at(i)->touches,
                                      velo_lang_native_at(i)->name);
    }
}

/* NONE says the row computes from its arguments: it rides with nothing. */
static void
test_touches_none_is_alone(void)
{
    for (int i = 0; velo_lang_native_at(i) != NULL; i++) {
        unsigned t = velo_lang_native_at(i)->touches;
        if ((t & VELO_NAT_TOUCHES_NONE) != 0) {
            TEST_ASSERT_EQUAL_UINT_MESSAGE(VELO_NAT_TOUCHES_NONE, t,
                                           velo_lang_native_at(i)->name);
        }
    }
}

static unsigned
touches_of(const char *module, const char *name)
{
    int row = module != NULL
                  ? velo_lang_native_find_in_module(module, name, strlen(name))
                  : velo_lang_native_find(name, strlen(name));
    TEST_ASSERT_TRUE_MESSAGE(row >= 0, name);
    return velo_lang_native_at(row)->touches;
}

/* A row of each class, from each kind of row set: the literal rows and the
 * macro-generated ones (math, regex, fs, os, sim, subprocess). */
static void
test_known_touches(void)
{
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_NONE, touches_of(NULL, "len"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_NONE, touches_of("math", "sin"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_NONE,
                           touches_of("bits", "popcount"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_NONE,
                           touches_of("regex", "group_count"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_NONE,
                           touches_of("velo.core", "version"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_IO, touches_of(NULL, "stdout"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_IO, touches_of(NULL, "open"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_IO, touches_of("fs", "stat"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_IO, touches_of("os", "getcwd"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_IO,
                           touches_of("subprocess", "start"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_IO,
                           touches_of("logging", "set_level"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_IO | VELO_NAT_TOUCHES_CLOCK,
                           touches_of("logging", "record"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_TLS,
                           touches_of("tls", "accept_tls"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_CLOCK,
                           touches_of("datetime", "monotonic_ns"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_STATE,
                           touches_of("debug", "num_schedulers"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_STATE,
                           touches_of("velo.core", "deferred_enabled"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_STATE,
                           touches_of("sim", "world_new"));
    TEST_ASSERT_EQUAL_UINT(VELO_NAT_TOUCHES_IO,
                           touches_of("sim", "world_discard"));
}

static void
test_class_names_round_trip(void)
{
    static const char *const names[] = {"fs",      "net", "proc",  "clock",
                                        "entropy", "env", "extern"};
    unsigned all = 0;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        unsigned bit = velo_lang_uses_class_of(names[i], strlen(names[i]));
        TEST_ASSERT_NOT_EQUAL(0, bit);
        TEST_ASSERT_EQUAL_STRING(names[i], velo_lang_uses_class_name(bit));
        all |= bit;
    }
    TEST_ASSERT_EQUAL_UINT(0, velo_lang_uses_class_of("none", 4));
    char buf[96];
    velo_lang_uses_names(0, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("none", buf);
    velo_lang_uses_names(VELO_NAT_USES_NET | VELO_NAT_USES_FS, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("fs, net", buf);
    velo_lang_uses_names(all, buf, sizeof buf);
    TEST_ASSERT_EQUAL_STRING("fs, net, proc, clock, entropy, env, extern", buf);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_native_uses_classified);
    RUN_TEST(test_none_is_alone);
    RUN_TEST(test_known_rows);
    RUN_TEST(test_class_names_round_trip);
    RUN_TEST(test_native_touches_filled);
    RUN_TEST(test_touches_none_is_alone);
    RUN_TEST(test_known_touches);
    return UNITY_END();
}
