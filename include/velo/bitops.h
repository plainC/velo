/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file bitops.h
 * @brief Word-level bit operations: a compiler intrinsic where one exists, a
 *        portable fallback where it does not.
 *
 * ONE COPY OF EACH OPERATION, for a reason this project pays for repeatedly:
 * `ptrie.c` grew its own `__builtin_popcountll`/`__builtin_clzll` pair with a
 * software fallback, and the `bits` stdlib module is about to need the same
 * nine operations on BOTH backends. Three implementations of popcount that
 * must agree is the drift trap; one header both the VM and the generated C
 * include is the structural answer (gitea issue #12).
 *
 * WHY A C HEADER AND NOT AN `@if @GCC` IN THE LANGUAGE. A language-level
 * compiler predicate answers "what compiled the velo binary?" — but the C
 * backend's output is compiled LATER, by the user's compiler, which need not
 * be the same one. Build velo with gcc, emit C, hand it to MSVC, and a
 * language-level choice would already have baked in `__builtin_popcountll`.
 * The `#if` has to sit where it is evaluated at the right moment: here.
 *
 * ALL FUNCTIONS ARE TOTAL — every input has a defined answer, including zero.
 * That is deliberate: `__builtin_clzll(0)` and `__builtin_ctzll(0)` are
 * UNDEFINED, and a wrapper whose contract is "must not be zero" pushes that
 * hazard onto every caller. Here `clz(0) == ctz(0) == 64` and `ffs(0) == 0`.
 *
 * Everything is `static inline` over fixed-width types, so this header adds no
 * link-time dependency and belongs to no layer.
 *
 * @note Define @c VELO_BITOPS_FORCE_SOFTWARE before including to compile the
 *       portable arms even where an intrinsic exists. That is not a tuning
 *       knob — it is how `test_bitops` exercises the fallbacks, which on this
 *       machine would otherwise never execute a single line.
 */
#ifndef VELO_BITOPS_H
#define VELO_BITOPS_H

#include <stdint.h>

/* The intrinsic families, chosen per compiler.
 *
 * POPCNT IS THE ONE OPTIONAL INSTRUCTION HERE, and every compiler makes you
 * ask for it differently — see velo_bit_popcount64, which dispatches rather
 * than assuming. The bit-scan and byte-swap intrinsics carry no such caveat
 * and are used directly.
 *
 * `_BitScanReverse64`/`_BitScanForward64` exist only on 64-bit MSVC targets,
 * hence the architecture test rather than a bare `_MSC_VER`.
 *
 * clang-cl defines BOTH `_MSC_VER` and `__clang__`; it takes the GNU arm,
 * which is why that test comes first — the builtins are real there and carry
 * no POPCNT caveat. */
#if defined(VELO_BITOPS_FORCE_SOFTWARE)
/* every arm below falls through to the portable implementation */
#elif defined(VELO_BITOPS_FORCE_MSVC)
/* Test hook, not a tuning knob (like FORCE_SOFTWARE above): MinGW-w64 also
 * ships <intrin.h>, so forcing this arm lets the MSVC path be COMPILED AND RUN
 * under wine from a Linux box. Without it, the only machine that ever executes
 * these three intrinsics is the maintainer's, and a polarity slip in
 * _BitScanReverse64 would be found there rather than here. */
#if !defined(_WIN64) && !defined(_M_X64) && !defined(_M_ARM64) &&              \
    !defined(__x86_64__) && !defined(__aarch64__)
#error "VELO_BITOPS_FORCE_MSVC needs a 64-bit target (_BitScan*64)"
#endif
#define VELO_BITOPS_MSVC 1
#include <intrin.h>
#elif defined(__GNUC__) || defined(__clang__)
#define VELO_BITOPS_GNU 1
#elif defined(_MSC_VER) && (defined(_M_X64) || defined(_M_ARM64))
#define VELO_BITOPS_MSVC 1
#include <intrin.h>
#endif

/* THE ISA TEST IS A SEPARATE, ORTHOGONAL CHAIN — note the `#if`, not an
 * `#elif`. Hanging it off the compiler chain above is not a stylistic slip:
 * it silently costs 64-bit MSVC every intrinsic in this header, because
 * `_M_X64` makes the x86 arm fire and the `_MSC_VER` arm is then never
 * evaluated. The fallbacks are CORRECT, so a suite stays green while the
 * maintainer's compiler quietly loses all of them. That shipped in a working
 * tree here and a review caught it; the #error below is so it cannot recur.
 *
 * x86 is the only ISA where POPCNT is optional and so needs a decision at all:
 * AArch64's CNT is baseline, so there the plain builtin already IS the
 * instruction. `__builtin_cpu_supports` and `target("popcnt")` are x86-only. */
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64)
#define VELO_BITOPS_X86 1
#endif

#if defined(_MSC_VER) && !defined(__clang__) &&                                \
    (defined(_M_X64) || defined(_M_ARM64)) && !defined(VELO_BITOPS_MSVC) &&    \
    !defined(VELO_BITOPS_FORCE_SOFTWARE)
#error "64-bit MSVC must select the MSVC arm — the selection chain is broken"
#endif

/* THE FEATURE PROBE, spelled per compiler, used only by popcount.
 *
 * FAIL-SAFE BY CONSTRUCTION on the GNU side, which is the durable answer to
 * "can this run before the constructor that fills the table?": both gcc and
 * clang emit a plain LOAD from `__cpu_model` (no lazy-init call), so an
 * unfilled table reads zero, which means "not supported", which means SWAR —
 * a correct answer, merely slower. Ordering can cost performance here, never
 * correctness.
 *
 * clang-cl takes this path too and must NOT use `__builtin_cpu_supports`: its
 * object then carries an unresolved `__cpu_model` with no autolink directive
 * for compiler-rt, so the link fails unless clang-cl itself drives it. It has
 * `<intrin.h>`, so it uses the CPUID spelling below like real MSVC. */
#if defined(VELO_BITOPS_X86) && !defined(VELO_BITOPS_ASSUME_POPCNT) &&         \
    !defined(__POPCNT__) && !defined(VELO_BITOPS_FORCE_SOFTWARE)
#if defined(VELO_BITOPS_GNU) && !defined(_MSC_VER)
#define VELO_BITOPS_PROBE_GNU 1
#else
#define VELO_BITOPS_PROBE_CPUID 1
#if !defined(VELO_BITOPS_MSVC)
#include <intrin.h> /* clang-cl: __cpuid without the MSVC intrinsic arm */
#endif
#endif
#endif

/**
 * @brief The number of set bits in @p x.
 */
/* SWAR: pairwise sums folded up to bytes, then one multiply sums the bytes
 * into the top one (Warren, HAKMEM 169 lineage). Its own function because the
 * dispatch below needs it as the not-supported arm, not merely as the
 * no-intrinsic arm. Note gcc RECOGNISES this idiom: compiled with -mpopcnt it
 * becomes `popcntq` all by itself. */
static inline unsigned
velo_bit_popcount64_sw(uint64_t x)
{
    x = x - ((x >> 1) & 0x5555555555555555ull);
    x = (x & 0x3333333333333333ull) + ((x >> 2) & 0x3333333333333333ull);
    x = (x + (x >> 4)) & 0x0f0f0f0f0f0f0f0full;
    return (unsigned)((x * 0x0101010101010101ull) >> 56);
}

#if defined(VELO_BITOPS_X86) && defined(VELO_BITOPS_GNU)
/* Forced to the real instruction regardless of the TU's -march, so the
 * dispatch has something faster than SWAR to reach. Plain `static`, not
 * `static inline`: a function whose target features the caller lacks cannot be
 * inlined into it, which is precisely why a bare __builtin_popcountll does not
 * do this by itself. Internal linkage either way, so no ABI is exposed. */
__attribute__((target("popcnt"))) static unsigned
velo_bit_popcount64_hw(uint64_t x)
{
    return (unsigned)__builtin_popcountll(x);
}
#endif

#if defined(VELO_BITOPS_PROBE_CPUID)
/* CPUID leaf 1, ECX bit 23 = POPCNT.
 *
 * WHY THIS ARM GETS A PARAGRAPH AND THE GNU ONE DOES NOT: the failure
 * directions are not symmetric. A bad read on the GNU side is a false
 * NEGATIVE — SWAR, correct but slower. A spuriously-nonzero read here calls
 * `__popcnt64` on a CPU without POPCNT, which is SIGILL. So this value must be
 * right, not merely eventually right.
 *
 * It is: every thread stores an identical value derived from a pure function
 * of the CPU, and an aligned 32-bit load/store on x86 is never torn, so the
 * race between them cannot produce a value neither wrote. 0 is the
 * "unknown" sentinel precisely so the zero-initialised state is the safe one
 * and no all-ones pattern is ever live in the variable.
 *
 * NOT `_Atomic`, deliberately: this header's whole purpose (see the top) is to
 * be compiled LATER by the user's compiler with unknown flags, and `_Atomic`
 * would hard-require /std:c11 + /experimental:c11atomics from THAT compiler —
 * a far larger compatibility regression than the race it removes. `call_once`
 * costs the same and adds a call. Note the cache is per TRANSLATION UNIT (a
 * static local in a header), so it saves one CPUID per TU, not per process. */
static inline int
velo_bit__has_popcnt(void)
{
    static int cached; /* 0 = unknown, 1 = no, 2 = yes */
    if (cached == 0) {
        int regs[4];
        __cpuid(regs, 1);
        cached = (regs[2] & (1 << 23)) != 0 ? 2 : 1;
    }
    return cached == 2;
}
#elif defined(VELO_BITOPS_PROBE_GNU)
static inline int
velo_bit__has_popcnt(void)
{
    return __builtin_cpu_supports("popcnt");
}
#endif

/**
 * @brief The number of set bits in @p x.
 */
static inline unsigned
velo_bit_popcount64(uint64_t x)
{
#if defined(VELO_BITOPS_GNU) && defined(VELO_BITOPS_X86) &&                    \
    (defined(__POPCNT__) || defined(VELO_BITOPS_ASSUME_POPCNT))
    /* The build promised the instruction (-mpopcnt, or -DVELO_ARCH_POPCNT
     * without it). Go through the target-attributed helper rather than the
     * bare builtin: with the DEFINE but no -mpopcnt the builtin would still
     * lower to `call __popcountdi2`. MEASURED 0.44 ns/op inlined. */
    return velo_bit_popcount64_hw(x);
#elif defined(VELO_BITOPS_GNU) && !defined(VELO_BITOPS_X86)
    /* Not x86: the ISA has it unconditionally (AArch64's CNT). */
    return (unsigned)__builtin_popcountll(x);
#elif defined(VELO_BITOPS_MSVC) && defined(VELO_BITOPS_X86) &&                 \
    defined(VELO_BITOPS_ASSUME_POPCNT)
    /* Same promise, MSVC spelling — it performs no check of its own. */
    return (unsigned)__popcnt64(x);
#elif defined(VELO_BITOPS_PROBE_GNU)
    /* THE DEFAULT LINUX BUILD LANDS HERE, and the naive spelling is a trap: a
     * bare __builtin_popcountll without -mpopcnt does NOT emit the
     * instruction, it emits `call __popcountdi2@PLT` — MEASURED 2.10 ns/op,
     * SLOWER than the SWAR fallback's 1.41. The probe is a load and a
     * predictable branch, giving 1.21. Build -DVELO_ARCH_POPCNT=ON to drop
     * the branch entirely. */
    return velo_bit__has_popcnt() ? velo_bit_popcount64_hw(x)
                                  : velo_bit_popcount64_sw(x);
#elif defined(VELO_BITOPS_MSVC) && defined(VELO_BITOPS_PROBE_CPUID)
    return velo_bit__has_popcnt() ? (unsigned)__popcnt64(x)
                                  : velo_bit_popcount64_sw(x);
#else
    /* No intrinsic family, or clang-cl without the MSVC arm: SWAR. */
    return velo_bit_popcount64_sw(x);
#endif
}

/**
 * @brief The number of leading zero bits in @p x, counting from bit 63.
 *        **64 for zero** (the intrinsics leave that case undefined).
 */
static inline unsigned
velo_bit_clz64(uint64_t x)
{
    if (x == 0) {
        return 64;
    }
#if defined(VELO_BITOPS_GNU)
    return (unsigned)__builtin_clzll(x);
#elif defined(VELO_BITOPS_MSVC)
    unsigned long idx = 0;
    _BitScanReverse64(&idx, x); /* x != 0 checked above */
    return 63u - (unsigned)idx;
#else
    /* Binary search: shift the value up while the top half is empty. */
    unsigned n = 0;
    if ((x & 0xffffffff00000000ull) == 0) {
        n += 32;
        x <<= 32;
    }
    if ((x & 0xffff000000000000ull) == 0) {
        n += 16;
        x <<= 16;
    }
    if ((x & 0xff00000000000000ull) == 0) {
        n += 8;
        x <<= 8;
    }
    if ((x & 0xf000000000000000ull) == 0) {
        n += 4;
        x <<= 4;
    }
    if ((x & 0xc000000000000000ull) == 0) {
        n += 2;
        x <<= 2;
    }
    if ((x & 0x8000000000000000ull) == 0) {
        n += 1;
    }
    return n;
#endif
}

/**
 * @brief The number of trailing zero bits in @p x, counting from bit 0.
 *        **64 for zero** (the intrinsics leave that case undefined).
 */
static inline unsigned
velo_bit_ctz64(uint64_t x)
{
    if (x == 0) {
        return 64;
    }
#if defined(VELO_BITOPS_GNU)
    return (unsigned)__builtin_ctzll(x);
#elif defined(VELO_BITOPS_MSVC)
    unsigned long idx = 0;
    _BitScanForward64(&idx, x); /* x != 0 checked above */
    return (unsigned)idx;
#else
    /* Isolate the lowest set bit, then count the ones below it: x & -x leaves
     * a single bit, and subtracting 1 fills exactly the trailing zeros. */
    return velo_bit_popcount64_sw((x & (~x + 1ull)) - 1ull);
#endif
}

/**
 * @brief The 1-based index of the lowest set bit, or **0** if @p x is zero
 *        (the `ffs(3)` convention, matching `__builtin_ffsll`).
 */
static inline unsigned
velo_bit_ffs64(uint64_t x)
{
    return x == 0 ? 0u : velo_bit_ctz64(x) + 1u;
}

/**
 * @brief @p x with its 4 bytes in reverse order (host <-> network order).
 */
static inline uint32_t
velo_bit_bswap32(uint32_t x)
{
#if defined(VELO_BITOPS_GNU)
    return __builtin_bswap32(x);
#elif defined(VELO_BITOPS_MSVC)
    return _byteswap_ulong(x);
#else
    return ((x & 0x000000ffu) << 24) | ((x & 0x0000ff00u) << 8) |
           ((x & 0x00ff0000u) >> 8) | ((x & 0xff000000u) >> 24);
#endif
}

/**
 * @brief @p x with its 8 bytes in reverse order (host <-> network order).
 */
static inline uint64_t
velo_bit_bswap64(uint64_t x)
{
#if defined(VELO_BITOPS_GNU)
    return __builtin_bswap64(x);
#elif defined(VELO_BITOPS_MSVC)
    return _byteswap_uint64(x);
#else
    return ((x & 0x00000000000000ffull) << 56) |
           ((x & 0x000000000000ff00ull) << 40) |
           ((x & 0x0000000000ff0000ull) << 24) |
           ((x & 0x00000000ff000000ull) << 8) |
           ((x & 0x000000ff00000000ull) >> 8) |
           ((x & 0x0000ff0000000000ull) >> 24) |
           ((x & 0x00ff000000000000ull) >> 40) |
           ((x & 0xff00000000000000ull) >> 56);
#endif
}

/**
 * @brief 1 if @p x has an odd number of set bits, 0 if even.
 */
static inline unsigned
velo_bit_parity64(uint64_t x)
{
#if defined(VELO_BITOPS_GNU)
    return (unsigned)__builtin_parityll(x);
#else
    /* Fold the word onto itself; the answer lands in bit 0. */
    x ^= x >> 32;
    x ^= x >> 16;
    x ^= x >> 8;
    x ^= x >> 4;
    x ^= x >> 2;
    x ^= x >> 1;
    return (unsigned)(x & 1ull);
#endif
}

/**
 * @brief @p x with the order of all 64 bits reversed (bit 0 <-> bit 63).
 *
 * No portable intrinsic exists (ARM's RBIT is not reachable from standard
 * MSVC/GCC builtins), so this is the swap cascade everywhere: swap adjacent
 * bits, then pairs, nibbles, bytes, and finally the byte order itself.
 */
static inline uint64_t
velo_bit_reverse64(uint64_t x)
{
    x = ((x >> 1) & 0x5555555555555555ull) | ((x & 0x5555555555555555ull) << 1);
    x = ((x >> 2) & 0x3333333333333333ull) | ((x & 0x3333333333333333ull) << 2);
    x = ((x >> 4) & 0x0f0f0f0f0f0f0f0full) | ((x & 0x0f0f0f0f0f0f0f0full) << 4);
    return velo_bit_bswap64(x);
}

/**
 * @brief @p x rotated left by @p k bits; @p k is taken modulo 64.
 *
 * The `k == 0` guard is load-bearing rather than an optimisation: the rotate
 * identity would otherwise shift by 64, which is UNDEFINED in C.
 */
static inline uint64_t
velo_bit_rotl64(uint64_t x, unsigned k)
{
    k &= 63u;
#if defined(VELO_BITOPS_MSVC)
    return _rotl64(x, (int)k);
#else
    return k == 0 ? x : (x << k) | (x >> (64u - k));
#endif
}

/**
 * @brief @p x rotated right by @p k bits; @p k is taken modulo 64. See
 *        @ref velo_bit_rotl64 for why zero is special-cased.
 */
static inline uint64_t
velo_bit_rotr64(uint64_t x, unsigned k)
{
    k &= 63u;
#if defined(VELO_BITOPS_MSVC)
    return _rotr64(x, (int)k);
#else
    return k == 0 ? x : (x >> k) | (x << (64u - k));
#endif
}

#endif /* VELO_BITOPS_H */
