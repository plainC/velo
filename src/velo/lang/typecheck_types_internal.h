/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_types_internal.h
 * @brief Checker seam: the type-algebra helpers shared by the
 * typecheck_types*.c files.
 *
 * The three tensor / channel shape predicates typecheck_types_diag.c's
 * assignability rule reads from typecheck_types.c. Map of the checker seam:
 * typecheck_internal.h.
 */

#ifndef VELO_LANG_TYPECHECK_TYPES_INTERNAL_H
#define VELO_LANG_TYPECHECK_TYPES_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_internal.h"

/* Defined in typecheck_types.c. */
bool chan_request_shape_agrees(const type_t *a, const type_t *b);
const char *dim_var_name(const velo_ast_node_t *dimvars, int64_t d,
                         uint32_t *len);
bool tensor_widens_to(const type_t *from, const type_t *to);

#endif /* VELO_LANG_TYPECHECK_TYPES_INTERNAL_H */
