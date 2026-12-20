/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file bitlang.h
 * @brief The `bits` stdlib module's natives at velo's own boundary types.
 *
 * `velo/bitops.h` is written for C: `uint64_t` in, `unsigned` out, a shift
 * distance as `unsigned`. velo has exactly ONE integer — a signed 64-bit
 * two's-complement `int` — and both backends must hand these functions the
 * same thing: the VM through a registry row's `fn`, the C backend through a
 * direct call this header declares. So the boundary is spelled ONCE, here,
 * `int64_t` in and `int64_t` out.
 *
 * WHY NOT LET THE CONVERSIONS HAPPEN IMPLICITLY. They would agree — an
 * `int64_t` -> `uint64_t` conversion is modular (C11 6.3.1.3), so the bit
 * pattern survives — but a SHIFT DISTANCE is different: `rotl(x, -1)` reaches
 * `unsigned k` by a conversion whose result is 4294967295, and only the
 * subsequent `k & 63` makes that mean the same as velo's `-1 & 63`. Two
 * backends agreeing because two different conversion rules happen to preserve
 * the low six bits is the kind of agreement that stops holding when someone
 * changes a parameter type. Masking here, in `int64_t`, makes it explicit and
 * removes the question.
 *
 * Every function is total: velo has no undefined behaviour to expose, and
 * `velo/bitops.h` already answers for zero (`clz(0) == ctz(0) == 64`).
 */
#ifndef VELO_LANG_BITLANG_H
#define VELO_LANG_BITLANG_H

#include <stdint.h>

#include "velo/bitops.h"

/** @brief Set bits in the unsigned 64-bit pattern of @p x (0..64). */
static inline int64_t
velo_bitlang_popcount(int64_t x)
{
    return (int64_t)velo_bit_popcount64((uint64_t)x);
}

/** @brief Leading zero bits, 64 for zero. */
static inline int64_t
velo_bitlang_clz(int64_t x)
{
    return (int64_t)velo_bit_clz64((uint64_t)x);
}

/** @brief Trailing zero bits, 64 for zero. */
static inline int64_t
velo_bitlang_ctz(int64_t x)
{
    return (int64_t)velo_bit_ctz64((uint64_t)x);
}

/** @brief 1-based index of the lowest set bit, 0 for zero. */
static inline int64_t
velo_bitlang_ffs(int64_t x)
{
    return (int64_t)velo_bit_ffs64((uint64_t)x);
}

/** @brief 1 if @p x has an odd number of set bits, else 0. */
static inline int64_t
velo_bitlang_parity(int64_t x)
{
    return (int64_t)velo_bit_parity64((uint64_t)x);
}

/** @brief All 64 bits in reverse order. */
static inline int64_t
velo_bitlang_reverse(int64_t x)
{
    return (int64_t)velo_bit_reverse64((uint64_t)x);
}

/** @brief The LOW 32 BITS of @p x byte-swapped, zero-extended back to 64.
 *
 * The high half is discarded rather than preserved — this is the 32-bit
 * network/host swap, and returning it zero-extended keeps the result a
 * non-negative `int` for every input, which is what a caller converting a
 * `u32` off the wire wants. */
static inline int64_t
velo_bitlang_bswap32(int64_t x)
{
    return (int64_t)(uint64_t)velo_bit_bswap32((uint32_t)x);
}

/** @brief All 8 bytes of @p x in reverse order. */
static inline int64_t
velo_bitlang_bswap64(int64_t x)
{
    return (int64_t)velo_bit_bswap64((uint64_t)x);
}

/** @brief @p x rotated left by @p k bits, @p k taken modulo 64.
 *
 * The mask here is NARROWING HYGIENE, not the thing that makes the swap
 * correct — and saying so matters, because a review measured the difference:
 * removing it passes every test, since `velo_bit_rotl64` masks again itself
 * and `(unsigned)k` preserves the low six bits of any `int64_t`. It earns its
 * place by making the modulo explicit at the boundary where the type changes,
 * and by holding if `bitops.h` ever stops masking. What makes the swap
 * correct is measurement: identical to the velo implementation on all 77
 * (x, k) combinations, including -1, -65, 128 and INT64_MIN. */
static inline int64_t
velo_bitlang_rotl(int64_t x, int64_t k)
{
    return (int64_t)velo_bit_rotl64((uint64_t)x, (unsigned)(k & 63));
}

/** @brief @p x rotated right by @p k bits, @p k taken modulo 64. */
static inline int64_t
velo_bitlang_rotr(int64_t x, int64_t k)
{
    return (int64_t)velo_bit_rotr64((uint64_t)x, (unsigned)(k & 63));
}

#endif /* VELO_LANG_BITLANG_H */
