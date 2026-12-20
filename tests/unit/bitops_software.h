/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bitops_software.h
 * @brief The portable arms of `velo/bitops.h`, reachable under their own names.
 *
 * `bitops_software.c` includes the header with @c VELO_BITOPS_FORCE_SOFTWARE
 * defined, so the `static inline`s in THAT translation unit are the fallback
 * implementations; these wrappers give the test a name for them alongside the
 * intrinsic ones it gets normally. Without this, the fallbacks are dead code on
 * every machine that has a compiler intrinsic — i.e. every machine this project
 * builds on — and "the software path works" would be a claim, not a test.
 */
#ifndef VELO_TESTS_BITOPS_SOFTWARE_H
#define VELO_TESTS_BITOPS_SOFTWARE_H

#include <stdint.h>

unsigned velo_bit_sw_popcount64(uint64_t x);
unsigned velo_bit_sw_clz64(uint64_t x);
unsigned velo_bit_sw_ctz64(uint64_t x);
unsigned velo_bit_sw_ffs64(uint64_t x);
uint32_t velo_bit_sw_bswap32(uint32_t x);
uint64_t velo_bit_sw_bswap64(uint64_t x);
unsigned velo_bit_sw_parity64(uint64_t x);
uint64_t velo_bit_sw_reverse64(uint64_t x);
uint64_t velo_bit_sw_rotl64(uint64_t x, unsigned k);
uint64_t velo_bit_sw_rotr64(uint64_t x, unsigned k);

#endif /* VELO_TESTS_BITOPS_SOFTWARE_H */
