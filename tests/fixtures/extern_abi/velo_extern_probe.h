/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file velo_extern_probe.h
 * @brief The `@extern` marshalling TEST LIBRARY (gitea #569 S0).
 *
 * A real shared library the extern_abi_* codegen-parity cases bind by
 * soname (`lib="libvelo_extern_probe.so"`), so the `@extern` path is
 * exercised against a callee whose answers the cases KNOW -- libc and libm
 * cannot return a u64 max, write a struct back, or hand out a NULL handle on
 * request. Every function is a deterministic probe of ONE boundary property
 * (docs/extern-marshalling-design.md §2): scalar widths both ways, the
 * int-width bool, NULL str / handles, Out slots, counted byte buffers and
 * struct field widths with writeback. The shapes the two backends DISAGREE
 * on today (D1..D5, gitea #627..#631) have their callees here too, so the
 * slices that fix them have something to call.
 *
 * Not part of velo: built only by tests/fixtures/extern_abi/CMakeLists.txt,
 * never installed. Builds on Windows (MinGW/MSVC) with explicit exports.
 */
#ifndef VELO_EXTERN_PROBE_H
#define VELO_EXTERN_PROBE_H

#include <stdint.h>

#if defined(_WIN32)
#if defined(VELO_EXTERN_PROBE_BUILD)
#define PR_API __declspec(dllexport)
#else
#define PR_API __declspec(dllimport)
#endif
#else
#define PR_API
#endif

/** Two i32 and a double: the `runtime="complex"` struct argument. */
typedef struct {
    int32_t a;
    int32_t b;
    double c;
} pr_mix;

/** 24 bytes: returned through an sret pointer on SysV (D2's shape). */
typedef struct {
    int64_t x;
    int64_t y;
    int64_t z;
} pr_big3;

/** Two i32: the by-value struct return that fits in a register. */
typedef struct {
    int32_t w;
    int32_t h;
} pr_wh;

/** Mixed widths with padding: field narrowing in, widening back. */
typedef struct {
    int8_t s;
    uint32_t u;
    float f;
    uint64_t big;
} pr_w;

/** A C `long` member beside an int32_t: 8 + 4 on LP64, 4 + 4 on Windows. */
typedef struct {
    long a;
    int32_t b;
} pr_lw;

/** An opaque handle: never defined in the header. */
typedef struct pr_obj pr_obj;

/* --- integer widths, velo -> C (the callee widens back to int64_t) --- */
PR_API int64_t pr_echo_i8(int8_t v);
PR_API int64_t pr_echo_u8(uint8_t v);
PR_API int64_t pr_echo_i16(int16_t v);
PR_API int64_t pr_echo_u16(uint16_t v);
PR_API int64_t pr_echo_i32(int32_t v);
PR_API int64_t pr_echo_u32(uint32_t v);
PR_API int64_t pr_echo_i64(int64_t v);
/** The HIGH half of a u64 argument, so an all-ones u64 is observable. */
PR_API int64_t pr_echo_u64_hi(uint64_t v);

/* --- integer widths, C -> velo --- */
PR_API uint64_t pr_ret_u64max(void);
PR_API uint32_t pr_ret_u32max(void);
PR_API uint16_t pr_ret_u16max(void);
PR_API int8_t pr_ret_i8neg(void);
PR_API int16_t pr_ret_i16min(void);
PR_API int32_t pr_ret_i32min(void);
PR_API int64_t pr_ret_i64min(void);
/** Truncates @p v to a byte. */
PR_API uint8_t pr_ret_u8(int64_t v);

/* --- floats --- */
PR_API float pr_ret_f32(void);
PR_API double pr_echo_f32(float v);
PR_API double pr_echo_f64(double v);

/* --- the int-width bool --- */
/** A C boolean that is neither 0 nor 1. */
PR_API int pr_bool_1024(void);
PR_API int pr_bool_arg(int b);

/* --- str --- */
PR_API const char *pr_str_null(void);
PR_API const char *pr_str_static(void);
/** -1 for NULL, else strlen. */
PR_API int64_t pr_strlen(const char *s);
/** Keep @p s (C retains the pointer past the call); 0. */
PR_API int64_t pr_stash(const char *s);
/** strlen of the string pr_stash last kept, -1 for none. */
PR_API int64_t pr_peek(void);

/* --- structs --- */
PR_API void pr_swap_mix(pr_mix *m);
PR_API int64_t pr_sum_mix(const pr_mix *m);
PR_API pr_big3 pr_make_big3(int64_t x);
PR_API pr_wh pr_make_wh(int32_t w, int32_t h);
PR_API int64_t pr_wh_area(pr_wh *w);
/** Writes every field of @p w at its extreme. */
PR_API void pr_w_poke(pr_w *w);
/* A pointer to a static pr_w / pr_mix: the `@extern` VIEW widths (every
 * row class -- i8, u32, f32, u64 / i32, f64 -- read through the pointee,
 * gitea #657 item 4). */
PR_API pr_w *pr_w_static(void);
PR_API pr_mix *pr_mix_static(void);
PR_API int64_t pr_w_read(const pr_w *w);

/* --- Out slots --- */
PR_API void pr_out_i32(int32_t *o);

/* --- C `long` / `unsigned long` (gitea #649): the target ABI's width --- */
PR_API long pr_echo_long(long v);
PR_API unsigned long pr_echo_ulong(unsigned long v);
PR_API long pr_lw_sum(pr_lw *p);
PR_API pr_lw *pr_lw_static(void);
PR_API void pr_out_long(long *o);
/** Uniform-out shape (declined natively per call site by gitea #632, lowered
 * since gitea #747: extern_abi_out_uniform). */
PR_API int32_t pr_out_two(int32_t *o, uint8_t *u);
/** Uniform-out shapes that LOWER natively since gitea #747: a 64-bit out
 * spelled `unsigned long long *` (CUDA's CUdeviceptr; the row's uint64_t is
 * `unsigned long` on LP64, so the pointer types differ while the width does
 * not), and a float-valued uniform result. */
PR_API int32_t pr_out_ull(unsigned long long *o, int32_t seed);
PR_API double pr_out_f64(double *o);

/** A str return beside an Out slot: "out-str" and the out 41; NULL and 7. */
PR_API const char *pr_out_str(int32_t *o);
PR_API const char *pr_out_str_null(int32_t *o);
/** A malloc'd str beside an Out slot, released through free=. */
PR_API char *pr_out_str_heap(int32_t *o);

/* --- uncounted Array[T] by address (gitea #426 DEC-CUDA-4 (a)) --- */
/** Read-only: the sum of @p n floats. */
PR_API double pr_sum_f32(const float *a, int32_t n);
/** Written through: a[i] = v + i for i < n. */
PR_API void pr_fill_i32(int32_t *a, int32_t n, int32_t v);
/** Read AND written: a[i] *= k; returns the new a[0]. */
PR_API double pr_scale_f64(double *a, int32_t n, double k);
/** A byte view of any block: the sum of @p nbytes bytes at @p p. */
PR_API int64_t pr_byte_sum(const void *p, int32_t nbytes);
/** An Array[T] BESIDE an arena-taking result (gitea #426 review B1: the
 * wrapper then takes the fault latch AND the arena): a uniform-out result
 * (the first two floats truncated, and their count) and a str result. */
PR_API int32_t pr_arr_head(const float *a, int32_t *o);
PR_API const char *pr_arr_sign(const float *a);

/* --- argument order (D1, S4's extern_abi_arg_order_* cases) --- */
PR_API int pr_trace(int64_t v);
PR_API int64_t pr_pair(int64_t a, int64_t b);
/** a * 100 + b * 10 + c. */
PR_API int64_t pr_triple(int64_t a, int64_t b, int8_t c);
/** The six digits a..f as one decimal number. */
PR_API int64_t pr_six(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e,
                      int64_t f);
/** strlen(s) * 10 + k (a str argument rides the marshalling wrapper). */
PR_API int64_t pr_strlen_plus(const char *s, int64_t k);
/** a * 100 + b * 10 + c (float arguments beside a sequenced one). */
PR_API double pr_mixf(double a, float b, int64_t c);
/** sum(p[0..n)) * 10 + k (a counted buffer beside a sequenced one). */
PR_API int64_t pr_bytes_sum_plus(const uint8_t *p, uint64_t n, int64_t k);

/* --- handles --- */
PR_API pr_obj *pr_obj_new(int64_t v);
PR_API pr_obj *pr_obj_null(void);
/** -1 for NULL. */
PR_API int64_t pr_obj_get(pr_obj *o);
PR_API int64_t pr_is_null(pr_obj *o);

/* --- counted byte buffers --- */
PR_API int64_t pr_bytes_sum(const uint8_t *p, uint64_t n);
/** Writes 1, 2, ... n. */
PR_API void pr_bytes_fill(uint8_t *p, uint64_t n);

#endif /* VELO_EXTERN_PROBE_H */
