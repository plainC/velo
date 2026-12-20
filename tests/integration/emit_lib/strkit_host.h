/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file strkit_host.h
 * @brief The one C symbol strkit.velo reaches through `@extern`: a hook whose
 *        only job is to record that the BODY ran. strkit is the infallible
 *        unit — its bodies carry no entry guard of their own — so this is the
 *        observer for the wrapper's "run the body only if every in-copy
 *        succeeded" rule (cgexport.h rule 3; test_lang_emit_lib.c).
 */
#ifndef STRKIT_HOST_H
#define STRKIT_HOST_H

#include <stdint.h>

/** Called by strkit's `mark(s)` before it returns s. */
int64_t strkit_host_mark(int64_t n);

#endif /* STRKIT_HOST_H */
