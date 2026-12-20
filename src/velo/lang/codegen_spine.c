/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/* The native backend's spine loops: a recursive walk over a flat operator
 * chain answered without a C-stack frame a term (see cg_spine_eval in
 * codegen_internal.h). */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "velo/lang/ast.h"
#include "velo/lang/codegen_internal.h"
#include "velo/text_out.h"

bool
cg_spine_eval(cg_spine_memo_t *memo, const velo_ast_node_t *top, cg_spine_fn fn,
              void *ctx)
{
    const velo_ast_node_t **spine = NULL;
    size_t ns = 0;
    if (!velo_ast_spine_collect(top, &spine, &ns)) {
        velo_text_puts("velo: out of memory walking an operator chain\n",
                       stderr);
        abort();
    }
    cg_spine_memo_t saved = *memo;
    bool value = false;
    for (size_t i = ns; i-- > 0;) {
        memo->node = i + 1 < ns ? spine[i + 1] : NULL;
        memo->key = ctx;
        memo->value = value;
        value = fn(spine[i], ctx);
    }
    *memo = saved;
    free((void *)spine);
    return value;
}
