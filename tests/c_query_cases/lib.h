/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/** The fixture for tools/c_query.py. */
#ifndef C_QUERY_LIB_H
#define C_QUERY_LIB_H

#include <stdbool.h>
#include <stdio.h>

/** A pair of counters. */
typedef struct pair {
    int low;
    int high;
} pair_t;

/* Which end a walk starts from. */
typedef enum {
    END_LOW,
    END_HIGH,
} end_t;

typedef int (*step_fn)(int value);

#define PAIR_INIT {.low = 0, .high = 0}
#define BUMP(p) pair_bump((p), 1)

/** Adds @p by to both counters. Returns the new low. */
int pair_bump(pair_t *p, int by);

/** Runs the table. */
int table_run(int value);

/** The shared helper. */
int shared_step(int value);

int big_dispatch(int code);

/** An uppercase return type. */
FILE *pair_stream(void);

/** Nothing calls this one. */
static inline int
pair_unused(int value)
{
    return value;
}

/* A forward typedef; defined in table_entry below. */
typedef struct table_entry table_entry_t;

struct table_entry {
    int key;
};

/** Is @p p empty? A header's function. */
static inline bool
pair_empty(const pair_t *p)
{
    return p->low == 0 && p->high == 0;
}

#endif /* C_QUERY_LIB_H */
