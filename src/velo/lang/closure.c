/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file closure.c
 * @brief domain.velo function value record (closure.h).
 */

#include "velo/lang/closure.h"

#include <assert.h>
#include <stddef.h>
#include <stdlib.h>

#include "velo/lang/struct.h" /* the struct arena + the capture layout */

_Static_assert(offsetof(struct velo_lang_closure, slots) == 24,
               "a function value's record is three header words, then the "
               "captures -- the layout native's velo_cgclosure_<m> spells");

struct velo_lang_closure *
velo_lang_closure_new(struct velo_lang_struct_pool *pool,
                      const struct velo_lang_struct_layout *layout,
                      int64_t fn_index)
{
    assert(layout != NULL && "a capture-less value is a static record");
    struct velo_lang_closure *c = velo_lang_struct_pool_mint(
        pool, sizeof(struct velo_lang_closure), layout->size, layout->align);
    if (c == NULL) {
        return NULL;
    }
    c->owner = pool; /* ownership/lifetime domain, as a struct's */
    c->layout = layout;
    c->fn.index = fn_index;
    return c;
}

struct velo_lang_closure *
velo_lang_closure_static_new(int64_t fn_index)
{
    struct velo_lang_closure *c = calloc(1, sizeof(*c));
    if (c != NULL) {
        c->fn.index = fn_index; /* owner and layout stay NULL */
    }
    return c;
}

void
velo_lang_closure_static_free(struct velo_lang_closure *c)
{
    free(c);
}
