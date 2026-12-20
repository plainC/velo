/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file cuda_args.c
 * @brief The `cuda` module's argument-cell block (see cuda_args.h).
 */

#include "velo/cuda_args.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* One 8-byte cell: wide enough for every kernel scalar and a pointer, and
 * aligned for each, so `params[i]` may be read as any of them. */
typedef union {
    uint64_t u64;
    int32_t i32;
    float f32;
    double f64;
    const char *cstr;
    void *ptr;
} velo_cuda_cell_t;

/* A run of cells is also a C array of pointers (velo_cuda_args_ptr). */
_Static_assert(sizeof(velo_cuda_cell_t) == sizeof(void *),
               "a cell is one pointer wide");

struct velo_cuda_args {
    int64_t count;
    velo_cuda_cell_t *cells;
    void **params;
};

velo_cuda_args_t *
velo_cuda_args_create(int64_t count)
{
    if (count < 1 || count > VELO_CUDA_ARGS_MAX) {
        return NULL;
    }
    velo_cuda_args_t *a = calloc(1, sizeof *a);
    if (a == NULL) {
        return NULL;
    }
    a->cells = calloc((size_t)count, sizeof *a->cells);
    a->params = (void **)calloc((size_t)count, sizeof *a->params);
    if (a->cells == NULL || a->params == NULL) {
        free(a->cells);
        free((void *)a->params);
        free(a);
        return NULL;
    }
    a->count = count;
    for (int64_t i = 0; i < count; i++) {
        a->params[i] = &a->cells[i];
    }
    return a;
}

void
velo_cuda_args_destroy(velo_cuda_args_t *args)
{
    if (args == NULL) {
        return;
    }
    free(args->cells);
    free((void *)args->params);
    free(args);
}

/* The one bounds rule every accessor reads. */
static velo_cuda_cell_t *
cell_at(const velo_cuda_args_t *args, int64_t i)
{
    if (args == NULL || i < 0 || i >= args->count) {
        return NULL;
    }
    return &args->cells[i];
}

int
velo_cuda_args_set_u64(velo_cuda_args_t *args, int64_t i, uint64_t v)
{
    velo_cuda_cell_t *c = cell_at(args, i);
    if (c == NULL) {
        return 0;
    }
    c->u64 = v;
    return 1;
}

int
velo_cuda_args_set_i32(velo_cuda_args_t *args, int64_t i, int32_t v)
{
    velo_cuda_cell_t *c = cell_at(args, i);
    if (c == NULL) {
        return 0;
    }
    c->u64 = 0;
    c->i32 = v;
    return 1;
}

int
velo_cuda_args_set_f32(velo_cuda_args_t *args, int64_t i, float v)
{
    velo_cuda_cell_t *c = cell_at(args, i);
    if (c == NULL) {
        return 0;
    }
    c->u64 = 0;
    c->f32 = v;
    return 1;
}

int
velo_cuda_args_set_f64(velo_cuda_args_t *args, int64_t i, double v)
{
    velo_cuda_cell_t *c = cell_at(args, i);
    if (c == NULL) {
        return 0;
    }
    c->f64 = v;
    return 1;
}

int
velo_cuda_args_set_ptr(velo_cuda_args_t *args, int64_t i, void *p)
{
    velo_cuda_cell_t *c = cell_at(args, i);
    if (c == NULL) {
        return 0;
    }
    c->u64 = 0;
    c->ptr = p;
    return 1;
}

void *
velo_cuda_args_ptr(const velo_cuda_args_t *args, int64_t i)
{
    const velo_cuda_cell_t *c = cell_at(args, i);
    return c != NULL ? c->ptr : NULL;
}

void **
velo_cuda_args_params(velo_cuda_args_t *args)
{
    return args != NULL ? args->params : NULL;
}

void *
velo_cuda_args_cell(velo_cuda_args_t *args, int64_t i)
{
    return cell_at(args, i);
}

const char *
velo_cuda_args_cstr(const velo_cuda_args_t *args, int64_t i)
{
    const velo_cuda_cell_t *c = cell_at(args, i);
    return c != NULL && c->cstr != NULL ? c->cstr : "";
}
