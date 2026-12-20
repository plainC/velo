/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file bytecode_dump.h
 * @brief `--dump-bytecode`: a deterministic text
 *        listing of a compiled program's chunks, over the opcode info table
 *        generated from vm_ops.spec (velo_op_name / velo_op_info).
 *
 * What it is for: the exit-plan consumer slices (S1 onward) must prove the
 * VM's emission is BYTE-IDENTICAL over the corpus, the way `--emit-c` text
 * proves it for the C backend — VM output identity cannot see a reordered
 * but equivalent emission. Per chunk it prints its name and declaration
 * line; its frame (arity, locals, scope-mark slots); the struct-decl,
 * method-call and CANCEL-HEAD tables; the constant pool and the interned
 * string literals (by value); then every instruction — its index, opcode
 * name and operand (when the opcode has one) — with each source-position
 * row printed where it starts. No pointers, no timings: two runs over one
 * program print the same bytes. NOT printed (extend when a slice needs
 * them): the program's extern / coroutine tables, and a chunk's
 * print_types, native_arg_kinds, tuple_kinds, fuse recipes, param types,
 * the eu_* error-decl indices and the locals' names.
 *
 * Format (one chunk):
 *
 *     chunk <name>@<line>: <n> instrs, <k> consts, <s> strs
 *       frame: arity <a>, <l> locals, <m> scope slots
 *       sdecl <i>: <Name>@<line>
 *       mcall <i>: <name>/<argc>
 *       cancel-head <i>: resume <pc> landing <pc>|end
 *       const <i>: int <v> | float <v> | bool <v> | none | str "<bytes>" |
 * <kind> str <i>: "<bytes>"
 *       @<line>:<col>[ <path>]          (the path where it changes)
 *       <pc> <OPNAME>[ <arg>]
 *
 * A method's name is `<Owner>.<name>`; bytes outside printable ASCII, `"`
 * and `\` print as `\xNN`.
 */
#ifndef VELO_LANG_BYTECODE_DUMP_H
#define VELO_LANG_BYTECODE_DUMP_H

#include <stddef.h>
#include <stdio.h>

#include "velo/lang/vm.h"

/** Print every chunk of @p prog to @p out (see the file doc). Returns the
 * number of chunks printed (0 for a NULL argument). */
size_t velo_lang_bytecode_dump(const velo_lang_program_t *prog, FILE *out);

#endif /* VELO_LANG_BYTECODE_DUMP_H */
