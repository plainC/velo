/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_goto_check_ndebug.c
 * @brief vm_goto_check.c under NDEBUG: a COMPILE-ONLY guard, never linked.
 *
 * VM_NEXT has a second spelling when NDEBUG is defined (a direct threaded
 * jump), which a build without NDEBUG never compiles. Not run through
 * clang-tidy: the analyzer's dead-store findings on the shadow-lane stamps are
 * artefacts of the NDEBUG configuration.
 */

#ifndef NDEBUG
#define NDEBUG 1
#endif
#include "vm_goto_check.c" /* NOLINT(bugprone-suspicious-include) */
