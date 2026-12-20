/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_goto_check.c
 * @brief vm.c compiled with the computed-goto dispatcher.
 *
 * A COMPILE-ONLY drift guard, never linked: the default dispatcher is the
 * switch (VELO_VM_DISPATCH, src/CMakeLists.txt), whose `default:` arm turns
 * an opcode without an instruction body into a run-time "bad opcode". The goto
 * dispatcher's label table has one row per vm_ops.spec opcode, so the same
 * omission is an undefined label there -- a compile error. Compiling this TU in
 * every GCC/clang build (the object library velo_vm_goto_check) makes that
 * error the build's, and puts the goto arm under the build's warning flags,
 * whichever dispatcher the build itself runs. (Not under clang-tidy's
 * analyzer, which skips functions defined in an included file: tidy the goto
 * arm by hand, `clang-tidy -p build --extra-arg=-UVELO_VM_COMPUTED_GOTO
 * --extra-arg=-DVELO_VM_COMPUTED_GOTO=1 src/velo/lang/vm.c`.)
 */

#define VELO_VM_COMPUTED_GOTO 1
/* The point of this file is to compile vm.c a second way. */
#include "vm.c" /* NOLINT(bugprone-suspicious-include) */
