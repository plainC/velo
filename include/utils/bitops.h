/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file bitops.h
 * @brief 32-bit bit-field manipulation helpers.
 *
 * Provides macro and safe inline-function variants for reading, writing, and
 * clearing contiguous bit-fields within a @c uint32_t word.
 *
 * ### Terminology
 * - **start** — zero-based index of the least-significant bit of the field.
 * - **n**     — number of consecutive bits in the field.
 *
 * ### Unsafe macros vs safe inline functions
 * The `VELO_BIT_MASK32` / `VELO_GET_MASK32` / `VELO_RESET_MASK32` /
 * `VELO_SET_MASK32` macros are fast but require the caller to guarantee that @p
 * n is in [1, 31] and
 * @p start+n ≤ 32. The `safe_*` inline variants handle the edge cases
 * @p n = 0 and @p n ≥ 32 without undefined behaviour.
 */
#ifndef UTILS_BITOPS_H
#define UTILS_BITOPS_H

#include <stdint.h>

/* ========================================================================== */
/* UNSAFE MACROS (no bounds checking — caller must ensure validity)          */
/* ========================================================================== */

/**
 * @brief Builds a contiguous bitmask of @p n bits starting at @p start.
 *
 * @param start Zero-based index of the LSB of the field. Must satisfy
 *              @p start + @p n ≤ 32.
 * @param n     Number of bits. Must be in [1, 31].
 */
#define VELO_BIT_MASK32(start, n) (((1UL << (n)) - 1) << (start))

/**
 * @brief Extracts the @p n-bit field starting at @p start from @p state.
 *
 * The returned value is right-aligned (i.e. the LSB of the field occupies
 * bit 0 of the result).
 *
 * @param state Word to extract from.
 * @param start Zero-based index of the field's LSB.
 * @param n     Number of bits in the field.
 */
#define VELO_GET_MASK32(state, start, n)                                       \
    (((state) & VELO_BIT_MASK32(start, n)) >> (start))

/**
 * @brief Clears the @p n-bit field starting at @p start in @p state.
 *
 * All other bits are preserved. Does not write back; the result must be
 * assigned by the caller.
 *
 * @param state Word to operate on.
 * @param start Zero-based index of the field's LSB.
 * @param n     Number of bits to clear.
 */
#define VELO_RESET_MASK32(state, start, n)                                     \
    ((state) & ~VELO_BIT_MASK32(start, n))

/**
 * @brief Writes @p val into the @p n-bit field starting at @p start of
 *        @p state.
 *
 * Bits of @p val that exceed the field width are silently masked off. Does not
 * write back; the result must be assigned by the caller.
 *
 * @param state Word to operate on.
 * @param start Zero-based index of the field's LSB.
 * @param n     Number of bits in the field.
 * @param val   Value to write (right-aligned; only the low @p n bits are used).
 */
#define VELO_SET_MASK32(state, start, n, val)                                  \
    (VELO_RESET_MASK32(state, start, n) |                                      \
     (((uint32_t)(val) << (start)) & VELO_BIT_MASK32(start, n)))

/* ========================================================================== */
/* SAFE INLINE FUNCTIONS (handle n=0 and n>=32 without UB)                  */
/* ========================================================================== */

/**
 * @brief Builds a contiguous bitmask of @p n bits starting at @p start.
 *
 * Safe variant: returns 0 when @p n is 0 and 0xFFFFFFFF when @p n ≥ 32.
 *
 * @param start Zero-based index of the field's LSB.
 * @param n     Number of bits.
 * @return Bitmask with exactly @p n bits set, shifted to @p start.
 */
static inline uint32_t
velo_safe_bit_mask32(uint32_t start, uint32_t n)
{
    if (n == 0)
        return 0;
    if (n >= 32)
        return 0xFFFFFFFFUL;
    return (((uint32_t)1 << n) - 1) << start;
}

/**
 * @brief Extracts the @p n-bit field starting at @p start from @p state.
 *
 * Returns 0 if @p n is 0 or @p start ≥ 32.
 *
 * @param state Word to extract from.
 * @param start Zero-based index of the field's LSB.
 * @param n     Number of bits in the field.
 * @return Right-aligned field value.
 */
static inline uint32_t
velo_safe_get_mask32(uint32_t state, uint32_t start, uint32_t n)
{
    if (n == 0 || start >= 32)
        return 0;
    return (state & velo_safe_bit_mask32(start, n)) >> start;
}

/**
 * @brief Clears the @p n-bit field starting at @p start in @p state.
 *
 * @param state Word to operate on.
 * @param start Zero-based index of the field's LSB.
 * @param n     Number of bits to clear.
 * @return Updated word with the specified field zeroed.
 */
static inline uint32_t
velo_safe_reset_mask32(uint32_t state, uint32_t start, uint32_t n)
{
    return state & ~velo_safe_bit_mask32(start, n);
}

/**
 * @brief Writes @p val into the @p n-bit field starting at @p start of
 *        @p state.
 *
 * Bits of @p val exceeding the field width are masked off.
 *
 * @param state Word to operate on.
 * @param start Zero-based index of the field's LSB.
 * @param n     Number of bits in the field.
 * @param val   Right-aligned value to write.
 * @return Updated word with the specified field set to @p val.
 */
static inline uint32_t
velo_safe_set_mask32(uint32_t state, uint32_t start, uint32_t n, uint32_t val)
{
    uint32_t mask = velo_safe_bit_mask32(start, n);
    return (state & ~mask) | ((val << start) & mask);
}

#endif /* UTILS_BITOPS_H */
