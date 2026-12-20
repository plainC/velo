/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file bytecode_ops.c
 * @brief The opcode info table, generated from vm_ops.spec.
 *
 * One row per opcode, in enum order, so `velo_op_info_table[op]` is the row
 * for opcode `op`. The same spec expansion generates the enum itself in
 * bytecode.h, so the two cannot disagree.
 */

#include <stddef.h>
#include <stdint.h>

#include "velo/lang/bytecode.h"

/* The spec spells a variable stack count `VAR`. */
#define VAR VELO_OP_VARIABLE

static const velo_op_info_t velo_op_info_table[] = {
#define VELO_OP(name, pops, pushes, argk, doc)                                 \
    [VELO_OP_##name] = {#name, (pops), (pushes), VELO_OPARG_##argk, (doc)},
#include "velo/lang/vm_ops.spec"
#undef VELO_OP
};

#undef VAR

_Static_assert(sizeof velo_op_info_table / sizeof velo_op_info_table[0] ==
                   VELO_OP_COUNT,
               "an opcode is missing from (or duplicated in) vm_ops.spec");

const velo_op_info_t *
velo_op_info(unsigned op)
{
    if (op >= VELO_OP_COUNT) {
        return NULL;
    }
    return &velo_op_info_table[op];
}

const char *
velo_op_name(unsigned op)
{
    const velo_op_info_t *info = velo_op_info(op);
    return info != NULL ? info->name : "?";
}
