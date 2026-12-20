/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bitops_msvc.h
 * @brief The MSVC-intrinsic arms of `velo/bitops.h` (see `bitops_msvc.c`).
 *
 * Declared only where that TU is built — MinGW, which supplies `<intrin.h>`
 * without being MSVC. Only the six operations that HAVE an MSVC intrinsic
 * appear: popcount, parity, ffs and reverse take the portable path there by
 * design, so a wrapper for them would compare the software arm with itself.
 */
#ifndef VELO_TESTS_BITOPS_MSVC_H
#define VELO_TESTS_BITOPS_MSVC_H

#include <stdint.h>

unsigned velo_bit_msvc_popcount64(uint64_t x);
unsigned velo_bit_msvc_clz64(uint64_t x);
unsigned velo_bit_msvc_ctz64(uint64_t x);
uint32_t velo_bit_msvc_bswap32(uint32_t x);
uint64_t velo_bit_msvc_bswap64(uint64_t x);
uint64_t velo_bit_msvc_rotl64(uint64_t x, unsigned k);
uint64_t velo_bit_msvc_rotr64(uint64_t x, unsigned k);

#endif /* VELO_TESTS_BITOPS_MSVC_H */
