/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file stdlib.h
 * @brief The domain.velo standard library — modules embedded in the binary.
 *
 * A standard-library module is not special: it is ORDINARY velo source (the
 * .velo modules in src/velo/lang/stdlib/), embedded at build time by
 * cmake/embed_velo.cmake and handed to the same lexer → parser → checker
 * pipeline every module on disk goes through. What it typically contains is
 * @c \@extern bindings, so the standard library is where velo reaches the
 * platform's C.
 *
 * Embedding rather than installing is what lets `from math import sin` work
 * from any directory with no install step, no search path, and no dependence
 * on files sitting beside the binary.
 *
 * The loader consults this before resolving an import against the filesystem,
 * so these module names are RESERVED: a local math.velo does not shadow the
 * standard `math`. That is the opposite of Python's rule, and deliberately —
 * it trades the ability to replace a standard module for the guarantee that
 * `from math import sin` means the same thing in every program.
 */
#ifndef VELO_LANG_STDLIB_H
#define VELO_LANG_STDLIB_H

#include <stdbool.h>
#include <stddef.h>

/**
 * @brief The embedded source of standard-library module @p name.
 * @param name Module name (not NUL-terminated; @p len bounds it).
 * @param len  Length of @p name.
 * @return The module's velo source, or NULL if @p name is not a standard
 *         module. Statically allocated — valid for the process lifetime.
 */
const char *velo_lang_stdlib_source(const char *name, size_t len);

/**
 * @brief The @p i-th standard-library module's name.
 * @return The name, or NULL past the last module. Statically allocated.
 */
const char *velo_lang_stdlib_name(size_t i);

/**
 * @brief Is @p name (@p len bytes) a standard-library PACKAGE: the leading
 *        segments of some module's path (`gpu` of `gpu.cuda`)? A standard
 *        package reserves its name the way a standard module does
 *        (docs/packages-design.md DEC-PKG-4).
 */
bool velo_lang_stdlib_is_package(const char *name, size_t len);

#endif /* VELO_LANG_STDLIB_H */
