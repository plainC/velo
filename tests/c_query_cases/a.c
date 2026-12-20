/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <stddef.h>

#include "lib.h"

/* Spelled in a comment: shared_step is no site here.
   Nor is a continuation line with no star: shared_step. */
static const char *const g_text = "shared_step in a string is no site";

/** The first file's own helper. */
static int
helper(int value)
{
    return shared_step(value) + 1;
}

int
pair_bump(pair_t *p, int by)
{
    p->low += by;
    p->high += by;
    return helper(p->low);
}

static int
twice(int value)
{
    pair_t p = PAIR_INIT;
    BUMP(&p);
    BUMP(&p);
    return value + p.low + (pair_empty(&p) ? 1 : 0) + (g_text != 0);
}

static int
local_only(int value)
{
    return value;
}

/* A line starting with `*` is code. */
void
store(step_fn *slot, char c)
{
    *slot = shared_step;
    *slot = c == '"' ? local_only : *slot;
}

/* The column of a row after a string is the row's. */
static const struct {
    const char *name;
    step_fn run;
} g_named[] = {{"a name", shared_step}};

size_t
named_count(void)
{
    return sizeof(g_named) / sizeof(g_named[0]);
}

static const step_fn g_table[] = {
    twice,
    shared_step,
};

#include "table.inc"

#if defined(C_QUERY_NEVER)
static int
never_compiled(int value)
{
    return shared_step(value);
}
#endif
