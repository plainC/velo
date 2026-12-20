/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file meta_internal.h
 * @brief Meta-layer seam: the pass state and helpers meta.c shares with
 * meta_test_facts.c.
 *
 * meta.c owns the `@` attribute table and the decorator passes;
 * meta_test_facts.c holds the `@test` and `@facts` getters. Public API:
 * velo/lang/meta.h.
 */

#ifndef VELO_LANG_META_INTERNAL_H
#define VELO_LANG_META_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/diag.h"
#include "velo/lang/value.h"
#include "velo/types.h"

/* A task the program deprecated, with its message ("" for a bare
 * `@deprecated`). `msg` is owned (unescaped out of the source lexeme). */
typedef struct {
    const velo_ast_node_t *task;
    char *msg;
} deprecation_t;

typedef struct {
    velo_lang_diag_list_t *diags;
    /* Sticky first error, flushed to the caller's diag — the same contract the
     * type checker's tc_fail has. */
    bool failed;
    velo_error_code_t error;
    uint32_t line;
    uint32_t col;
    char msg[VELO_LANG_EVAL_ERROR_MAX];
    uint16_t mod;      /* the module of the declaration being checked */
    uint16_t fail_mod; /* the first error's */
    deprecation_t *deps;
    size_t ndeps;
} meta_t;

/* Defined in meta.c. */
void meta_fail(meta_t *m, velo_error_code_t code, const velo_ast_node_t *at,
               const char *fmt, ...);
bool meta_check_facts_args(meta_t *m, const velo_ast_node_t *at);

#endif
