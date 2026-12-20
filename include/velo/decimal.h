/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file decimal.h
 * @brief The one grammar for a count read from the environment or the command
 * line.
 *
 * The tool's CLI parser and every runtime reader of a `VELO_*` count
 * (`VELO_CORES`, `VELO_EXTERN_SCHEDULERS`, `VELO_PTRIE_RESERVE_GB`,
 * `VELO_TCP_BACKLOG`, ...) call this, so a spelling is accepted or refused
 * identically in the `velo` tool and in a compiled app.
 */

#ifndef VELO_DECIMAL_H
#define VELO_DECIMAL_H

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Parse @p text as one or more decimal digits and nothing else.
 *
 * No sign, blank, prefix or trailing text is accepted (`strtoul` takes all
 * of them). A value above UINT32_MAX reads as UINT32_MAX, so a caller's own
 * range check sees an out-of-range number rather than a wrapped one.
 *
 * @param text NUL-terminated text; NULL is malformed.
 * @param out  Receives the value on success; untouched on failure.
 * @return true when @p text is well formed.
 */
bool velo_parse_decimal(const char *text, uint32_t *out);

#endif /* VELO_DECIMAL_H */
