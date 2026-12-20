/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file fp_contract.h
 * @brief No floating-point contraction for the rest of the translation unit:
 * every `a * b + c` rounds the product before adding it, as the VM does.
 *
 * A compiler that fuses `a * b + c` into one fused multiply-add skips the
 * product's rounding, so a cancelling sum differs in the last place from the
 * VM's two-step result (clang's default does where the target has an FMA
 * instruction). Every emitted program includes this header first, and so do
 * the runtime kernels both backends share (tensorkern.h, tensorkern_nn.h,
 * array.c).
 *
 * The pragma holds to the end of the including translation unit. gcc ignores
 * it and warns on it, so it is not given to gcc: gcc never contracts under
 * `-std=c11`, and velo's CMake builds and helpers pass `-ffp-contract=off`.
 * A user who asks for contraction (`-ffp-contract=fast`, `-ffast-math`) is
 * outside the guarantee (docs/lang/ref-09-id-object-identity.md, "Floating
 * point").
 */
#ifndef VELO_LANG_FP_CONTRACT_H
#define VELO_LANG_FP_CONTRACT_H

#if defined(__clang__) || (!defined(__GNUC__) && !defined(_MSC_VER))
#pragma STDC FP_CONTRACT OFF
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

#endif /* VELO_LANG_FP_CONTRACT_H */
