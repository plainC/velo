/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file typecheck_mock.h
 * @brief Checker seam (typecheck_mock.c): `testing.Mock[P]`, a recording
 * fake the checker synthesizes per protocol.
 *
 * Private to the checker's TUs, like typecheck_internal.h; never included
 * from a public header.
 */

#ifndef VELO_LANG_TYPECHECK_MOCK_H
#define VELO_LANG_TYPECHECK_MOCK_H

#include "velo/lang/ast.h"
#include "velo/lang/typecheck_internal.h"

/* An annotation `Mock[P]` (testing's marker, P a protocol): mint P's mock
 * and rename the node to it in place, so it resolves as a plain struct. A
 * no-op for any other node. */
void tc_mock_rewrite_type(tc_t *tc, const velo_ast_node_t *type_node);
/* A construction `Mock[P]()`: mint P's mock and retarget the callee at it,
 * so it constructs as a plain struct with every field defaulted. A no-op for
 * any other call. */
void tc_mock_rewrite_call(tc_t *tc, const velo_ast_node_t *call);

#endif /* VELO_LANG_TYPECHECK_MOCK_H */
