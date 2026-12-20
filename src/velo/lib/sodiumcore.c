/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sodiumcore.c
 * @brief The vendored libsodium, made ready once (see sodiumcore.h).
 */
#include "velo/sodiumcore.h"

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/core/thread.h"
#include "velo/csprng.h"

/* The configuration first: SODIUM_STATIC and the platform's macro table. */
#include "velo/lib/sodium/velo_sodium_config.h"
/* Then the prefix header: it renames every libsodium symbol velo_sodium_*. */
#include "velo/lib/sodium/velo_sodium_prefix.h"
/* The separators keep clang-format from sorting libsodium's headers first. */
#include "velo/lib/sodium/include/sodium/core.h"
#include "velo/lib/sodium/include/sodium/randombytes.h"

static const char *
velo_randombytes_name(void)
{
    return "velo_os";
}

static uint32_t
velo_randombytes_random(void)
{
    uint32_t v = 0;
    velo_os_random_bytes(&v, sizeof v);
    return v;
}

static void
velo_randombytes_buf(void *const buf, const size_t size)
{
    velo_os_random_bytes(buf, size);
}

/* stir, uniform and close are optional: libsodium's own uniform rejection
 * sampling runs over `random`, and the OS source has nothing to stir or
 * close. */
static randombytes_implementation g_velo_randombytes = {
    .implementation_name = velo_randombytes_name,
    .random = velo_randombytes_random,
    .stir = NULL,
    .uniform = NULL,
    .buf = velo_randombytes_buf,
    .close = NULL,
};

enum {
    SODIUM_CORE_NONE = 0,
    SODIUM_CORE_RUNNING = 1,
    SODIUM_CORE_READY = 2,
    SODIUM_CORE_FAILED = 3,
};

static atomic_int g_sodium_core_state;

int
velo_sodium_core_init(void)
{
    int state =
        atomic_load_explicit(&g_sodium_core_state, memory_order_acquire);
    if (state == SODIUM_CORE_NONE) {
        int expected = SODIUM_CORE_NONE;
        if (atomic_compare_exchange_strong_explicit(
                &g_sodium_core_state, &expected, SODIUM_CORE_RUNNING,
                memory_order_acq_rel, memory_order_acquire)) {
            /* Before sodium_init, whose randombytes_stir would otherwise
             * pick libsodium's own source. */
            (void)randombytes_set_implementation(&g_velo_randombytes);
            state = sodium_init() < 0 ? SODIUM_CORE_FAILED : SODIUM_CORE_READY;
            atomic_store_explicit(&g_sodium_core_state, state,
                                  memory_order_release);
            return state == SODIUM_CORE_READY ? 0 : -1;
        }
    }
    for (unsigned tries = 0;; tries++) {
        state =
            atomic_load_explicit(&g_sodium_core_state, memory_order_acquire);
        if (state != SODIUM_CORE_RUNNING) {
            break;
        }
        velo_thread_backoff(tries);
    }
    return state == SODIUM_CORE_READY ? 0 : -1;
}
