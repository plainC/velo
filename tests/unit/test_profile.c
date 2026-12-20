/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_profile.c
 * @brief The run profile (velo/profile.h): the words parse and name each
 *        other, each profile names its hash level, and the precedence of
 *        docs/profile-design.md section 5: VELO_HASH over a profile's level,
 *        VELO_PROFILE over a baked profile, a malformed or empty variable
 *        ignored.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h> /* getenv, setenv */
#include <string.h> /* memcpy, strlen */

#include "velo/hashkey.h"
#include "velo/profile.h"

#include "test_helpers.h"
#include "unity.h"

/* A variable's value at startup, restored after each test. */
typedef struct {
    const char *name;
    char value[64];
    bool set;
} saved_env_t;

static saved_env_t g_saved[] = {{"VELO_HASH", "", false},
                                {"VELO_PROFILE", "", false}};

#define SAVED_COUNT (sizeof g_saved / sizeof g_saved[0])

/* Set @p name to @p value, or unset it when @p value is NULL. */
static void
put_env(const char *name, const char *value)
{
    if (value == NULL) {
        (void)unsetenv(name);
    } else {
        (void)setenv(name, value, 1);
    }
}

void
setUp(void)
{
    for (size_t i = 0; i < SAVED_COUNT; i++) {
        const char *had = getenv(g_saved[i].name);
        g_saved[i].set = had != NULL && strlen(had) < sizeof g_saved[i].value;
        if (g_saved[i].set) {
            memcpy(g_saved[i].value, had, strlen(had) + 1);
        }
        put_env(g_saved[i].name, NULL);
    }
    velo_hash_setup(VELO_HASH_PROCESS, true, 0);
    velo_profile_set(VELO_PROFILE_DEFAULT);
}

void
tearDown(void)
{
    for (size_t i = 0; i < SAVED_COUNT; i++) {
        put_env(g_saved[i].name, g_saved[i].set ? g_saved[i].value : NULL);
    }
    velo_profile_set(VELO_PROFILE_DEFAULT);
}

/* The three words parse to their profiles and back; anything else is
 * refused and leaves the output alone. */
void
test_words_parse_and_name(void)
{
    static const struct {
        const char *word;
        velo_profile_t profile;
    } rows[] = {{"hardened", VELO_PROFILE_HARDENED},
                {"default", VELO_PROFILE_DEFAULT},
                {"trusted", VELO_PROFILE_TRUSTED}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_profile_t got = VELO_PROFILE_DEFAULT;
        TEST_ASSERT_TRUE(velo_profile_parse(rows[i].word, &got));
        TEST_ASSERT_EQUAL_INT(rows[i].profile, got);
        TEST_ASSERT_EQUAL_STRING(rows[i].word,
                                 velo_profile_name(rows[i].profile));
    }
    static const char *const bad[] = {"", "Hardened", "hardened ", "strict",
                                      "fast"};
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        velo_profile_t got = VELO_PROFILE_TRUSTED;
        TEST_ASSERT_FALSE(velo_profile_parse(bad[i], &got));
        TEST_ASSERT_EQUAL_INT(VELO_PROFILE_TRUSTED, got);
    }
    velo_profile_t got = VELO_PROFILE_TRUSTED;
    TEST_ASSERT_FALSE(velo_profile_parse(NULL, &got));
}

/* hardened hashes per container, default per process, trusted unkeyed. */
void
test_each_profile_names_its_hash_level(void)
{
    TEST_ASSERT_EQUAL_INT(VELO_HASH_CONTAINER,
                          velo_profile_hash_level(VELO_PROFILE_HARDENED));
    TEST_ASSERT_EQUAL_INT(VELO_HASH_PROCESS,
                          velo_profile_hash_level(VELO_PROFILE_DEFAULT));
    TEST_ASSERT_EQUAL_INT(VELO_HASH_FAST,
                          velo_profile_hash_level(VELO_PROFILE_TRUSTED));
}

/* velo_profile_set moves the profile and its hash level, unless VELO_HASH
 * names a level; an unset, empty or malformed VELO_HASH names none. */
void
test_set_yields_the_hash_level_to_velo_hash(void)
{
    static const struct {
        const char *velo_hash; /* NULL: unset */
        int32_t want;
    } rows[] = {{NULL, VELO_HASH_CONTAINER},
                {"", VELO_HASH_CONTAINER},
                {"bogus", VELO_HASH_CONTAINER},
                {"fast", VELO_HASH_PROCESS}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        put_env("VELO_HASH", rows[i].velo_hash);
        velo_hash_setup(VELO_HASH_PROCESS, true, 0);
        velo_profile_set(VELO_PROFILE_HARDENED);
        TEST_ASSERT_EQUAL_INT(VELO_PROFILE_HARDENED, velo_profile_current());
        TEST_ASSERT_EQUAL_INT32(rows[i].want, velo_hash_state.level);
    }
}

/* A baked profile applies unless VELO_PROFILE names one: unset, empty and
 * malformed values leave the build's profile. */
void
test_build_profile_yields_to_velo_profile(void)
{
    static const struct {
        const char *velo_profile; /* NULL: unset */
        velo_profile_t want;
    } rows[] = {{NULL, VELO_PROFILE_TRUSTED},
                {"", VELO_PROFILE_TRUSTED},
                {"bogus", VELO_PROFILE_TRUSTED},
                {"hardened", VELO_PROFILE_DEFAULT}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        put_env("VELO_PROFILE", rows[i].velo_profile);
        velo_profile_set(VELO_PROFILE_DEFAULT);
        velo_profile_set_build(VELO_PROFILE_TRUSTED);
        TEST_ASSERT_EQUAL_INT(rows[i].want, velo_profile_current());
    }
}

/* The startup read: VELO_PROFILE's profile, `default` when unset, empty or
 * malformed. */
void
test_read_env_reads_velo_profile(void)
{
    static const struct {
        const char *velo_profile; /* NULL: unset */
        velo_profile_t want;
    } rows[] = {{NULL, VELO_PROFILE_DEFAULT},
                {"", VELO_PROFILE_DEFAULT},
                {"bogus", VELO_PROFILE_DEFAULT},
                {"hardened", VELO_PROFILE_HARDENED},
                {"trusted", VELO_PROFILE_TRUSTED}};
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        put_env("VELO_PROFILE", rows[i].velo_profile);
        velo_profile_set(VELO_PROFILE_HARDENED);
        velo_profile_read_env();
        TEST_ASSERT_EQUAL_INT(rows[i].want, velo_profile_current());
    }
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_words_parse_and_name);
    RUN_TEST(test_each_profile_names_its_hash_level);
    RUN_TEST(test_set_yields_the_hash_level_to_velo_hash);
    RUN_TEST(test_build_profile_yields_to_velo_profile);
    RUN_TEST(test_read_env_reads_velo_profile);
    return UNITY_END();
}
