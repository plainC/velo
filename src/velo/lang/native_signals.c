/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_signals.c
 * @brief The VM's `signals` module rows: a signal to a channel, through the C
 *        functions the emitted C calls (velo/stop_signal.h).
 */

#include <stdbool.h>
#include <stddef.h>

#include "velo/lang/native_internal.h"
#include "velo/lang/value.h"
#include "velo/stop_signal.h"

bool
nat_signals_listen(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    *out = velo_lang_bool(velo_stop_signal_listen(a[0].as.chan, a[1].as.i));
    return true;
}

bool
nat_signals_unlisten(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    velo_stop_signal_unlisten(a[0].as.chan, a[1].as.i);
    *out = velo_lang_none();
    return true;
}
