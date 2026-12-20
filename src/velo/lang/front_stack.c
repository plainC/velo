/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/lang/front_stack.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/core/thread.h"
#include "velo/lang/print_stream.h"
#include "velo/macros.h" /* VELO_THREAD_LOCAL */

static VELO_THREAD_LOCAL bool tl_on_front_stack;

typedef struct {
    void (*fn)(void *);
    void *arg;
    FILE *print_stream;
} front_stack_hop_t;

static void *
front_stack_main(void *arg)
{
    front_stack_hop_t *hop = arg;
    tl_on_front_stack = true;
    (void)velo_lang_set_print_stream(hop->print_stream);
    hop->fn(hop->arg);
    (void)velo_lang_set_print_stream(NULL);
    return NULL;
}

void
velo_lang_front_stack_call(void (*fn)(void *), void *arg)
{
    if (tl_on_front_stack) {
        fn(arg);
        return;
    }
    front_stack_hop_t hop = {fn, arg, velo_lang_print_stream()};
    velo_thread_t thread;
    if (velo_thread_spawn_sized(&thread, front_stack_main, &hop,
                                VELO_LANG_FRONT_STACK_BYTES) != 0) {
        fn(arg);
        return;
    }
    /* `hop` is on this frame: returning with the thread alive is a UAF. */
    if (velo_thread_join(&thread) != 0) {
        abort();
    }
}
