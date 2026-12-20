/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file bytesconv.h
 * @brief Little-endian bytes <-> an `Array`/`Tensor`'s elements: the one core
 *        `to_le_bytes()`, `from_le_bytes()` and `fs.read_into()` reach on both
 *        backends.
 *
 * An Array stores each element in its storage format's own bits (dtype.h): an
 * F32 is its IEEE binary32, an F16/BF16 its 16-bit pattern, an I32 its
 * two's-complement word. So the little-endian image of an Array IS its
 * storage, byte for byte, on a little-endian host: a conversion is one
 * `memcpy` and never widens, rounds or canonicalizes an element. A NaN keeps
 * its payload and a subnormal its bits. A big-endian host reverses each
 * element's bytes as well.
 *
 * Both backends call these functions (the VM's natives in native_bytesconv.c,
 * the emitted C through cgarray.h), so parity cannot see a defect here: the
 * tests pin absolute bit patterns instead. The @p swap argument is the
 * host's answer (@ref velo_bytesconv_swap_needed) everywhere but in
 * `test_bytesconv`, which passes `true` to run the big-endian arm on a
 * little-endian machine.
 */
#ifndef VELO_LANG_BYTESCONV_H
#define VELO_LANG_BYTESCONV_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h> /* memcpy */

#include "velo/lang/dtype.h"      /* velo_dtype_size, velo_tensor_elems */
#include "velo/lang/tensorkern.h" /* velo_tensor_ref_t */

/** @brief Does this host store a multi-byte element most-significant byte
 *  first, so that its little-endian image needs each element reversed? */
static inline bool
velo_bytesconv_swap_needed(void)
{
    const uint16_t probe = 1;
    unsigned char first;
    memcpy(&first, &probe, 1);
    return first == 0;
}

/** @brief Reverse the bytes of each of the @p n @p esz-byte elements at
 *  @p p. */
static inline void
velo_bytesconv_swap(unsigned char *p, size_t n, size_t esz)
{
    if (esz < 2) {
        return;
    }
    for (size_t k = 0; k < n; k++) {
        unsigned char *e = p + k * esz;
        for (size_t i = 0, j = esz - 1; i < j; i++, j--) {
            unsigned char t = e[i];
            e[i] = e[j];
            e[j] = t;
        }
    }
}

/** @brief The bytes of @p t's little-endian image: its element count times
 *  its element size; 0 for an empty or an illegal block (callers test
 *  legality through velo_tensor_elems). */
static inline size_t
velo_bytesconv_size(const velo_tensor_ref_t *t)
{
    int64_t n = velo_tensor_elems(t->shape, t->ndim);
    return n > 0 ? (size_t)n * velo_dtype_size(t->dtype) : 0;
}

/**
 * @brief Write @p t's elements, in row-major logical order, as little-endian
 *        bytes to @p dst (@ref velo_bytesconv_size bytes). A strided view is
 *        read through its strides.
 * @return false (writing nothing) when @p t is not a legal block.
 */
bool velo_bytesconv_encode(unsigned char *dst, const velo_tensor_ref_t *t,
                           bool swap);

/**
 * @brief Store the little-endian bytes at @p src into the first @p n
 *        elements of @p t, in row-major logical order (@p n times the
 *        element size bytes); the elements past them keep their values. A
 *        strided view is written through its strides.
 * @return false (storing nothing) when @p t is not a legal block or @p n is
 *         out of its range.
 */
bool velo_bytesconv_decode_n(const velo_tensor_ref_t *t,
                             const unsigned char *src, int64_t n, bool swap);

/** @brief @ref velo_bytesconv_decode_n over every element of @p t
 *  (@ref velo_bytesconv_size bytes at @p src). */
bool velo_bytesconv_decode(const velo_tensor_ref_t *t, const unsigned char *src,
                           bool swap);

/** @brief The element count `Array[fmt].from_le_bytes(b)` makes of @p len
 *  bytes of format @p d: @p len over the element size (0 for no bytes: an
 *  empty Array), or -1 when @p len is not a whole number of elements or is
 *  past an Array's length cap (the fault @ref velo_bytesconv_count_fault
 *  words). */
int64_t velo_bytesconv_count(velo_dtype_t d, int64_t len);

/** @brief The fault message of a @p len that @ref velo_bytesconv_count
 *  refuses for format @p d, into @p buf (@p cap bytes): both backends print
 *  this one wording. */
void velo_bytesconv_count_fault(char *buf, size_t cap, velo_dtype_t d,
                                int64_t len);

#endif /* VELO_LANG_BYTESCONV_H */
