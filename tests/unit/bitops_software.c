/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bitops_software.c
 * @brief Compiles `velo/bitops.h` with its intrinsics switched off, exporting
 *        the portable arms under `velo_bit_sw_*` names (see the header).
 */

/* BEFORE the include, and the only reason this file exists as its own
 * translation unit: the macro selects the fallback arms for every function in
 * it, while the test's own TU gets the intrinsic ones. */
#define VELO_BITOPS_FORCE_SOFTWARE 1

#include "bitops_software.h"

#include <stdint.h>

#include "velo/bitops.h"

/* THE DIFFERENTIAL GOES VACUOUS IF THIS TU EVER SEES AN INTRINSIC ARM. The
 * FORCE macro above only bites while `velo/bitops.h` has not already been
 * pulled in by something else — an include guard would swallow the re-include
 * and every wrapper below would forward to the INTRINSIC implementation, so
 * the test would compare the intrinsics against themselves and pass forever.
 * Nothing else enforces the include order; this does. */
#if defined(VELO_BITOPS_GNU) || defined(VELO_BITOPS_MSVC)
#error "an intrinsic arm reached this TU: the differential would be vacuous"
#endif

unsigned
velo_bit_sw_popcount64(uint64_t x)
{
    return velo_bit_popcount64(x);
}

unsigned
velo_bit_sw_clz64(uint64_t x)
{
    return velo_bit_clz64(x);
}

unsigned
velo_bit_sw_ctz64(uint64_t x)
{
    return velo_bit_ctz64(x);
}

unsigned
velo_bit_sw_ffs64(uint64_t x)
{
    return velo_bit_ffs64(x);
}

uint32_t
velo_bit_sw_bswap32(uint32_t x)
{
    return velo_bit_bswap32(x);
}

uint64_t
velo_bit_sw_bswap64(uint64_t x)
{
    return velo_bit_bswap64(x);
}

unsigned
velo_bit_sw_parity64(uint64_t x)
{
    return velo_bit_parity64(x);
}

uint64_t
velo_bit_sw_reverse64(uint64_t x)
{
    return velo_bit_reverse64(x);
}

uint64_t
velo_bit_sw_rotl64(uint64_t x, unsigned k)
{
    return velo_bit_rotl64(x, k);
}

uint64_t
velo_bit_sw_rotr64(uint64_t x, unsigned k)
{
    return velo_bit_rotr64(x, k);
}
