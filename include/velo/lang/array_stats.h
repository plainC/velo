/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file array_stats.h
 * @brief A tensor described by value: the record a debugger reads, and its
 *        neutral answer. Runtime side, so debuglang.c can latch one without
 *        reaching the VM's array object.
 */
#ifndef VELO_LANG_ARRAY_STATS_H
#define VELO_LANG_ARRAY_STATS_H

#include <stdint.h>

#include "velo/lang/dtype.h" /* uses: velo_dtype_t, VELO_TENSOR_MAX_RANK */

/**
 * @brief What ONE strided pass over an array found, plus what the array IS.
 *
 * THE DESCRIPTION RIDES WITH THE NUMBERS, deliberately. The debugger's rule
 * (velo/lang/vmdebug.h) is that no accessor hands back a pointer into the
 * paused task, so everything a caller may learn about a local's storage has to
 * cross in a value — and two accessors, one for the shape and one for the
 * statistics, would be two lookups of one slot that could answer about
 * different objects if anything moved between them. One struct, one walk, one
 * consistent answer.
 *
 * @c min, @c max and @c mean are `double` FOR EVERY DTYPE, so one set of
 * columns serves both classes and no caller has to switch on the class to read
 * them. EXACT for I32, I16, I8, U8 and U16, whose whole ranges fit in a
 * binary64 mantissa; an I64 magnitude above 2^53 ROUNDS, and that is the price
 * of the one column set rather than an oversight. A mean is a float in any
 * case.
 */
typedef struct velo_lang_array_stats {
    int64_t count; /**< elements THIS view spans — the array's own @c count. */
    /** NaN elements. ZERO FOR EVERY INTEGER-CLASS DTYPE, and that is a
     * statement about the FORMAT rather than about the data: an integer
     * encoding has no non-finite value to hold. Keyed on
     * @ref velo_dtype_class at the walk's one class switch, the same site
     * velo_lang_array_get selects its accessor from (array.h property (2)) and
     * the same axis D1's numerical guard keys on. */
    int64_t nan_count;
    /** The smallest NON-NaN element, or NaN when every element is one.
     *
     * NaNs ARE EXCLUDED FROM min/max/mean AND COUNTED SEPARATELY, which is
     * numpy's `nanmin` posture and the only one that answers the question
     * `inspect` exists for: "is my tensor full of garbage" is answered by a
     * range, and a range that is NaN the moment ONE element is tells you
     * nothing about the other million. The count is not lost — it is the
     * column beside them.
     *
     * AN INFINITY IS NOT EXCLUDED. It is an ordering extreme, so it IS the min
     * or the max, and a mean over one is honestly +/-Inf (or NaN, if both
     * signs occur). DEC-D2-STATS (a) names five columns and an `inf_count` is
     * not among them; a reader sees `inf` in the range instead.
     *
     * ALL-NaN ANSWERS NaN rather than 0 or an infinity: there is no element to
     * report, and the format's own "no value" is the honest spelling of that.
     * A renderer prints it as `nan`, which reads correctly beside a
     * @c nan_count equal to @c count. */
    double min;
    double max;
    /** The arithmetic mean of the non-NaN elements, or NaN when there are
     * none. ACCUMULATED IN ROW-MAJOR LOGICAL ORDER into ONE binary64 and
     * divided once — the same order and the same single-accumulator rule
     * `velo_tensor_sum_f` fixes as part of its contract, so a base array and a
     * view of it agree bit for bit whenever their orders visit the same
     * elements. Two views that visit one element set in DIFFERENT orders may
     * still differ in the last bits: float addition is not associative, and
     * that is a property of the numbers, not a defect here. */
    double mean;
    int64_t shape[VELO_TENSOR_MAX_RANK]; /**< @c ndim extents, concrete. */
    velo_dtype_t dtype;
    uint8_t ndim; /**< 1..VELO_TENSOR_MAX_RANK. */
} velo_lang_array_stats_t;

/**
 * @brief The description of no array at all: a zero count with NaN statistics
 *        and a dtype that is not a real format.
 *
 * VELO_DTYPE_LIMIT describes ITSELF, needing no flag beside it: velo_dtype_name
 * answers NULL for it and velo_dtype_class answers NONE, which is exactly
 * "there is no array here". A plausible dtype (F32, say) would make an empty
 * latch read as a float array of zero elements.
 */
void velo_lang_array_stats_neutral(velo_lang_array_stats_t *out);

#endif /* VELO_LANG_ARRAY_STATS_H */
