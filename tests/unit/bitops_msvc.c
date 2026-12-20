/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bitops_msvc.c
 * @brief The MSVC-intrinsic arms of `velo/bitops.h`, under their own names.
 *
 * MinGW-w64 ships `<intrin.h>` too, so `VELO_BITOPS_FORCE_MSVC` compiles the
 * arm the maintainer's MSVC build uses — and the wine run then EXECUTES it.
 * Without this TU that arm is verified on exactly one machine in the world,
 * and a polarity slip in `_BitScanReverse64` would surface there rather than
 * here. Built only under MinGW (see tests/unit/CMakeLists.txt); on MSVC itself
 * these intrinsics are already what `velo_bit_*` compiles to.
 */

#define VELO_BITOPS_FORCE_MSVC 1

#include "bitops_msvc.h"

#include <stdint.h>

#include "velo/bitops.h"

/* The mirror of bitops_software.c's guard: if an intrinsic-free or GNU arm
 * reached this TU, every wrapper below would forward to the wrong
 * implementation and the comparison would prove nothing. */
#if !defined(VELO_BITOPS_MSVC)
#error "the MSVC arm did not select: this TU would compare the wrong thing"
#endif

unsigned
velo_bit_msvc_popcount64(uint64_t x)
{
    return velo_bit_popcount64(x);
}

unsigned
velo_bit_msvc_clz64(uint64_t x)
{
    return velo_bit_clz64(x);
}

unsigned
velo_bit_msvc_ctz64(uint64_t x)
{
    return velo_bit_ctz64(x);
}

uint32_t
velo_bit_msvc_bswap32(uint32_t x)
{
    return velo_bit_bswap32(x);
}

uint64_t
velo_bit_msvc_bswap64(uint64_t x)
{
    return velo_bit_bswap64(x);
}

uint64_t
velo_bit_msvc_rotl64(uint64_t x, unsigned k)
{
    return velo_bit_rotl64(x, k);
}

uint64_t
velo_bit_msvc_rotr64(uint64_t x, unsigned k)
{
    return velo_bit_rotr64(x, k);
}
