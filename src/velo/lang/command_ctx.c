/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/command_ctx.h"

#include <stdint.h>

#include "velo/macros.h" /* VELO_THREAD_LOCAL */

/* THE SLOT LIVES IN A COMPILED UNIT for exactly the reason print_stream.c
 * spells out: the INSTALLER (the apps layer's command thunk) and the READER
 * (the `debug` module's native, reached from a generated module's own
 * translation unit) are always different TUs, so a `static VELO_THREAD_LOCAL`
 * in a header would give each of them its own copy and the installed value
 * would never be read. An extern thread-local VARIABLE with an inline accessor
 * is rejected for the second reason recorded there too: a velo module may be a
 * dlopen'd plugin resolving `velo_*` from the host, and a cross-DSO TLS
 * reference is far more fragile than a cross-DSO call. */
static VELO_THREAD_LOCAL uint32_t tl_velo_lang_command_num_schedulers;

uint32_t
velo_lang_command_num_schedulers(void)
{
    return tl_velo_lang_command_num_schedulers;
}

uint32_t
velo_lang_set_command_num_schedulers(uint32_t count)
{
    uint32_t prev = tl_velo_lang_command_num_schedulers;
    tl_velo_lang_command_num_schedulers = count;
    return prev;
}
