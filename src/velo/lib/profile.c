/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file profile.c
 * @brief The run profile (velo/profile.h): the profile words, the profile in
 *        force and its coupling to the hash level.
 */

#include "velo/profile.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/hashkey.h"  /* velo_hash_set_level, velo_hash_env_names_level */
#include "velo/text_out.h" /* velo_text_printf */

static velo_profile_t g_profile = VELO_PROFILE_DEFAULT;

static const struct {
    const char *word;
    velo_profile_t profile;
    velo_hash_level_t hash_level;
} k_profiles[] = {
    {"default", VELO_PROFILE_DEFAULT, VELO_HASH_PROCESS},
    {"hardened", VELO_PROFILE_HARDENED, VELO_HASH_CONTAINER},
    {"trusted", VELO_PROFILE_TRUSTED, VELO_HASH_FAST},
};

#define PROFILE_COUNT (sizeof k_profiles / sizeof k_profiles[0])

/* The row of @p profile; an out-of-range value reads as `default`. */
static size_t
profile_row(velo_profile_t profile)
{
    for (size_t i = 0; i < PROFILE_COUNT; i++) {
        if (k_profiles[i].profile == profile) {
            return i;
        }
    }
    return 0;
}

/* @ref velo_profile_parse (velo/profile.h). */
bool
velo_profile_parse(const char *text, velo_profile_t *out)
{
    for (size_t i = 0; text != NULL && i < PROFILE_COUNT; i++) {
        if (strcmp(text, k_profiles[i].word) == 0) {
            *out = k_profiles[i].profile;
            return true;
        }
    }
    return false;
}

/* @ref velo_profile_name (velo/profile.h). */
const char *
velo_profile_name(velo_profile_t profile)
{
    return k_profiles[profile_row(profile)].word;
}

/* @ref velo_profile_hash_level (velo/profile.h). */
velo_hash_level_t
velo_profile_hash_level(velo_profile_t profile)
{
    return k_profiles[profile_row(profile)].hash_level;
}

/* @ref velo_profile_current (velo/profile.h). */
velo_profile_t
velo_profile_current(void)
{
    return g_profile;
}

/* @ref velo_profile_set (velo/profile.h). */
void
velo_profile_set(velo_profile_t profile)
{
    g_profile = k_profiles[profile_row(profile)].profile;
    if (!velo_hash_env_names_level()) {
        velo_hash_set_level(velo_profile_hash_level(g_profile));
    }
}

/* @ref velo_profile_set_build (velo/profile.h). A malformed VELO_PROFILE,
 * reported by velo_profile_read_env, leaves the build's profile. */
void
velo_profile_set_build(velo_profile_t profile)
{
    const char *word = getenv("VELO_PROFILE");
    velo_profile_t named = VELO_PROFILE_DEFAULT;
    if (word != NULL && *word != '\0' && velo_profile_parse(word, &named)) {
        return;
    }
    velo_profile_set(profile);
}

/* @ref velo_profile_read_env (velo/profile.h). */
void
velo_profile_read_env(void)
{
    velo_profile_t profile = VELO_PROFILE_DEFAULT;
    const char *word = getenv("VELO_PROFILE");
    if (word != NULL && *word != '\0' && !velo_profile_parse(word, &profile)) {
        (void)velo_text_printf(stderr,
                               "VELO_PROFILE must be hardened, default or "
                               "trusted, not '%s'; ignored\n",
                               word);
    }
    g_profile = profile;
}
