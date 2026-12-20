/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file bytesconv.c
 * @brief The bytes <-> Array core (velo/lang/bytesconv.h), linked into every
 *        app through velo_lang_rt.
 */

#include "velo/lang/bytesconv.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>  /* snprintf */
#include <string.h> /* memcpy */

#include "velo/lang/dtype.h"
#include "velo/lang/tensorkern.h"

bool
velo_bytesconv_encode(unsigned char *dst, const velo_tensor_ref_t *t, bool swap)
{
    size_t esz = velo_dtype_size(t->dtype);
    int64_t n = velo_tensor_elems(t->shape, t->ndim);
    if (dst == NULL || t->data == NULL || esz == 0 || n < 0) {
        return false;
    }
    bool contig = velo_tensor_ref_contiguous(t);
    if (contig) {
        memcpy(dst, t->data + (size_t)t->off * esz, (size_t)n * esz);
    } else {
        for (int64_t k = 0; k < n; k++) {
            memcpy(dst + (size_t)k * esz,
                   t->data + (size_t)velo_tensor_lin(t, k, false) * esz, esz);
        }
    }
    if (swap) {
        velo_bytesconv_swap(dst, (size_t)n, esz);
    }
    return true;
}

bool
velo_bytesconv_decode_n(const velo_tensor_ref_t *t, const unsigned char *src,
                        int64_t n, bool swap)
{
    size_t esz = velo_dtype_size(t->dtype);
    int64_t count = velo_tensor_elems(t->shape, t->ndim);
    if (src == NULL || t->data == NULL || esz == 0 || count < 0 || n < 0 ||
        n > count) {
        return false;
    }
    if (velo_tensor_ref_contiguous(t)) {
        unsigned char *dst = t->data + (size_t)t->off * esz;
        memcpy(dst, src, (size_t)n * esz);
        if (swap) {
            velo_bytesconv_swap(dst, (size_t)n, esz);
        }
        return true;
    }
    for (int64_t k = 0; k < n; k++) {
        unsigned char *e = t->data + (size_t)velo_tensor_lin(t, k, false) * esz;
        memcpy(e, src + (size_t)k * esz, esz);
        if (swap) {
            velo_bytesconv_swap(e, 1, esz);
        }
    }
    return true;
}

bool
velo_bytesconv_decode(const velo_tensor_ref_t *t, const unsigned char *src,
                      bool swap)
{
    return velo_bytesconv_decode_n(t, src, velo_tensor_elems(t->shape, t->ndim),
                                   swap);
}

int64_t
velo_bytesconv_count(velo_dtype_t d, int64_t len)
{
    size_t esz = velo_dtype_size(d);
    if (esz == 0 || len < 0 || (uint64_t)len % esz != 0) {
        return -1;
    }
    int64_t n = len / (int64_t)esz;
    return velo_array_bytes(d, n) != 0 ? n : -1;
}

void
velo_bytesconv_count_fault(char *buf, size_t cap, velo_dtype_t d, int64_t len)
{
    const char *name = velo_dtype_name(d) != NULL ? velo_dtype_name(d) : "?";
    size_t esz = velo_dtype_size(d);
    if (esz != 0 && len >= 0 && (uint64_t)len % esz != 0) {
        snprintf(buf, cap,
                 "from_le_bytes(): %lld bytes is not a whole number of "
                 "%zu-byte %s elements",
                 (long long)len, esz, name);
    } else {
        snprintf(buf, cap,
                 "from_le_bytes(): %lld bytes make %lld elements, more than an "
                 "Array holds (at most %lld)",
                 (long long)len, (long long)(esz != 0 ? len / (int64_t)esz : 0),
                 (long long)VELO_ARRAY_MAX_LEN);
    }
}
