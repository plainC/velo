/*
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 *
 * The macros libsodium's configure would write, one table per platform
 * (docs/sodium-design.md section 2), after upstream's build.zig and what
 * configure finds on each box. Force-included first into every vendored file
 * (src/CMakeLists.txt) and included by sodiumcore.c and by the sodium_upstream
 * gate's test programs, so the library, velo's calls into it and upstream's
 * tests all see one configuration.
 *
 * Never HAVE_AMD64_ASM or HAVE_AVX_ASM: no assembly is vendored, so the C
 * implementations build on every toolchain; only X25519's sandy2x assembly
 * is given up. HAVE__XGETBV, which the AVX dispatch needs, is set for
 * runtime.c alone by src/CMakeLists.txt (it needs -mxsave). MSVC is configured by libsodium's
 * own private/common.h (`#ifdef _MSC_VER`), as upstream's MSVC projects are.
 * A wrong row shows in sodium_upstream (without HAVE_SYSCONF, sodium_malloc
 * asserts), so a change here runs that gate on every platform.
 */
#ifndef VELO_SODIUM_CONFIG_H
#define VELO_SODIUM_CONFIG_H

/* A static library on every platform: no __declspec(dllimport) in export.h. */
#define SODIUM_STATIC 1

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "velo builds libsodium little-endian only"
#endif
#define NATIVE_LITTLE_ENDIAN 1

#if defined(_MSC_VER) && !defined(__clang__)

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS 1
#endif

#else /* gcc and clang: Linux, macOS, MinGW */

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#define CONFIGURED 1
#define HAVE_STDINT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_C_VARARRAYS 1
#define HAVE_INLINE_ASM 1
#define HAVE_GCC_MEMORY_FENCES 1
#define HAVE_ATOMIC_OPS 1
#define HAVE_RAISE 1
#define HAVE_SYS_PARAM_H 1
#if defined(__SIZEOF_INT128__)
#define HAVE_TI_MODE 1
#endif

#if defined(__x86_64__) || defined(__i386__)
#define HAVE_CPUID 1
#define HAVE_MMINTRIN_H 1
#define HAVE_EMMINTRIN_H 1
#define HAVE_PMMINTRIN_H 1
#define HAVE_TMMINTRIN_H 1
#define HAVE_SMMINTRIN_H 1
#define HAVE_AVXINTRIN_H 1
#define HAVE_AVX2INTRIN_H 1
#define HAVE_AVX512FINTRIN_H 1
#define HAVE_WMMINTRIN_H 1
#define HAVE_RDRAND 1
#elif defined(__aarch64__)
#define HAVE_ARMCRYPTO 1
#endif

#if !defined(_WIN32)
#define TLS _Thread_local
#define HAVE_WEAK_SYMBOLS 1
#define HAVE_CATCHABLE_ABRT 1
#define HAVE_CATCHABLE_SEGV 1
#define HAVE_PTHREAD 1
#define HAVE_PTHREAD_PRIO_INHERIT 1
#define HAVE_SYSCONF 1
#define HAVE_MMAP 1
#define HAVE_MLOCK 1
#define HAVE_MADVISE 1
#define HAVE_MPROTECT 1
#define HAVE_POSIX_MEMALIGN 1
#define HAVE_SYS_MMAN_H 1
#define HAVE_NANOSLEEP 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_GETPID 1
#endif

#if defined(__APPLE__)
#define HAVE_ARC4RANDOM 1
#define HAVE_ARC4RANDOM_BUF 1
#define HAVE_GETENTROPY 1
#define HAVE_MEMSET_S 1
#define HAVE_SYS_RANDOM_H 1
#elif defined(__linux__)
#include <features.h> /* __GLIBC__ for the rows below; after _GNU_SOURCE */
#define HAVE_SYS_RANDOM_H 1
#define HAVE_GETRANDOM 1
#define HAVE_SYS_AUXV_H 1
#define HAVE_GETAUXVAL 1
#if defined(__GLIBC__) &&                                                      \
    (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 25))
#define HAVE_EXPLICIT_BZERO 1
#define HAVE_GETENTROPY 1
#endif
#endif

#endif /* gcc and clang */

#endif /* VELO_SODIUM_CONFIG_H */
