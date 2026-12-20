/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file velo_extern_probe.c
 * @brief The `@extern` marshalling test library (see velo_extern_probe.h).
 */

#include "velo_extern_probe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct pr_obj {
    int64_t v;
};

int64_t
pr_echo_i8(int8_t v)
{
    return v;
}

int64_t
pr_echo_u8(uint8_t v)
{
    return v;
}

int64_t
pr_echo_i16(int16_t v)
{
    return v;
}

int64_t
pr_echo_u16(uint16_t v)
{
    return v;
}

int64_t
pr_echo_i32(int32_t v)
{
    return v;
}

int64_t
pr_echo_u32(uint32_t v)
{
    return (int64_t)v;
}

int64_t
pr_echo_i64(int64_t v)
{
    return v;
}

int64_t
pr_echo_u64_hi(uint64_t v)
{
    return (int64_t)(v >> 32);
}

uint64_t
pr_ret_u64max(void)
{
    return UINT64_MAX;
}

uint32_t
pr_ret_u32max(void)
{
    return UINT32_MAX;
}

uint16_t
pr_ret_u16max(void)
{
    return UINT16_MAX;
}

int8_t
pr_ret_i8neg(void)
{
    return -5;
}

int16_t
pr_ret_i16min(void)
{
    return INT16_MIN;
}

int32_t
pr_ret_i32min(void)
{
    return INT32_MIN;
}

int64_t
pr_ret_i64min(void)
{
    return INT64_MIN;
}

uint8_t
pr_ret_u8(int64_t v)
{
    return (uint8_t)v;
}

float
pr_ret_f32(void)
{
    return 0.1f;
}

double
pr_echo_f32(float v)
{
    return (double)v;
}

double
pr_echo_f64(double v)
{
    return v * 2.0;
}

int
pr_bool_1024(void)
{
    return 1024;
}

int
pr_bool_arg(int b)
{
    return b * 10;
}

const char *
pr_str_null(void)
{
    return NULL;
}

const char *
pr_str_static(void)
{
    return "hello";
}

int64_t
pr_strlen(const char *s)
{
    return s != NULL ? (int64_t)strlen(s) : -1;
}

static const char *pr_stashed;

int64_t
pr_stash(const char *s)
{
    pr_stashed = s;
    return 0;
}

int64_t
pr_peek(void)
{
    return pr_strlen(pr_stashed);
}

void
pr_swap_mix(pr_mix *m)
{
    int32_t t = m->a;
    m->a = m->b;
    m->b = t;
    m->c *= 2;
}

int64_t
pr_sum_mix(const pr_mix *m)
{
    return (int64_t)m->a * 100 + m->b + (int64_t)m->c * 10000;
}

pr_big3
pr_make_big3(int64_t x)
{
    pr_big3 r = {x, x + 1, x + 2};
    return r;
}

pr_wh
pr_make_wh(int32_t w, int32_t h)
{
    pr_wh r = {w, h};
    return r;
}

int64_t
pr_wh_area(pr_wh *w)
{
    return (int64_t)w->w * w->h;
}

void
pr_w_poke(pr_w *w)
{
    w->s = -1;
    w->u = 0xFFFFFFFFu;
    w->f = 0.1f;
    w->big = UINT64_MAX;
}

pr_w *
pr_w_static(void)
{
    static pr_w w = {-5, 4000000000u, 2.5f, (uint64_t)1 << 40};
    return &w;
}

pr_mix *
pr_mix_static(void)
{
    static pr_mix m = {3, -4, 0.25};
    return &m;
}

int64_t
pr_w_read(const pr_w *w)
{
    return (int64_t)w->s * 1000 + (int64_t)(w->u & 0xFF) +
           (int64_t)(w->big >> 60);
}

long
pr_echo_long(long v)
{
    return v;
}

unsigned long
pr_echo_ulong(unsigned long v)
{
    return v;
}

long
pr_lw_sum(pr_lw *p)
{
    return p->a + (long)p->b;
}

pr_lw *
pr_lw_static(void)
{
    static pr_lw w = {-9, 4};
    return &w;
}

void
pr_out_long(long *o)
{
    *o = -7;
}

void
pr_out_i32(int32_t *o)
{
    *o = -7;
}

int32_t
pr_out_two(int32_t *o, uint8_t *u)
{
    *o = 70000;
    *u = 255;
    return 3;
}

const char *
pr_out_str(int32_t *o)
{
    *o = 41;
    return "out-str";
}

const char *
pr_out_str_null(int32_t *o)
{
    *o = 7;
    return NULL;
}

char *
pr_out_str_heap(int32_t *o)
{
    *o = 9;
    char *p = malloc(6);
    if (p != NULL) {
        memcpy(p, "heap!", 6);
    }
    return p;
}

int32_t
pr_out_ull(unsigned long long *o, int32_t seed)
{
    /* Above 2^63, so a narrowed or sign-confused slot shows. */
    *o = 0x8000000000000000ULL + (unsigned long long)seed;
    return seed + 1;
}

double
pr_out_f64(double *o)
{
    *o = 0.25;
    return -1.5;
}

double
pr_sum_f32(const float *a, int32_t n)
{
    double s = 0.0;
    for (int32_t i = 0; i < n; i++) {
        s += (double)a[i];
    }
    return s;
}

void
pr_fill_i32(int32_t *a, int32_t n, int32_t v)
{
    for (int32_t i = 0; i < n; i++) {
        a[i] = v + i;
    }
}

double
pr_scale_f64(double *a, int32_t n, double k)
{
    for (int32_t i = 0; i < n; i++) {
        a[i] *= k;
    }
    return n > 0 ? a[0] : 0.0;
}

int64_t
pr_byte_sum(const void *p, int32_t nbytes)
{
    const unsigned char *b = p;
    int64_t s = 0;
    for (int32_t i = 0; i < nbytes; i++) {
        s += b[i];
    }
    return s;
}

int32_t
pr_arr_head(const float *a, int32_t *o)
{
    *o = (int32_t)a[1];
    return (int32_t)a[0];
}

const char *
pr_arr_sign(const float *a)
{
    return a[0] < 0.0f ? "negative" : "non-negative";
}

int
pr_trace(int64_t v)
{
    printf("trace %lld\n", (long long)v);
    fflush(stdout);
    return (int)v;
}

int64_t
pr_pair(int64_t a, int64_t b)
{
    return a * 10 + b;
}

int64_t
pr_triple(int64_t a, int64_t b, int8_t c)
{
    return a * 100 + b * 10 + c;
}

int64_t
pr_six(int64_t a, int64_t b, int64_t c, int64_t d, int64_t e, int64_t f)
{
    return ((((a * 10 + b) * 10 + c) * 10 + d) * 10 + e) * 10 + f;
}

int64_t
pr_strlen_plus(const char *s, int64_t k)
{
    return (int64_t)strlen(s) * 10 + k;
}

double
pr_mixf(double a, float b, int64_t c)
{
    return a * 100 + (double)b * 10 + (double)c;
}

int64_t
pr_bytes_sum_plus(const uint8_t *p, uint64_t n, int64_t k)
{
    int64_t sum = 0;
    for (uint64_t i = 0; i < n; i++) {
        sum += p[i];
    }
    return sum * 10 + k;
}

pr_obj *
pr_obj_new(int64_t v)
{
    static struct pr_obj o;
    o.v = v;
    return &o;
}

pr_obj *
pr_obj_null(void)
{
    return NULL;
}

int64_t
pr_obj_get(pr_obj *o)
{
    return o != NULL ? o->v : -1;
}

int64_t
pr_is_null(pr_obj *o)
{
    return o == NULL;
}

int64_t
pr_bytes_sum(const uint8_t *p, uint64_t n)
{
    int64_t s = 0;
    for (uint64_t i = 0; i < n; i++) {
        s += p[i];
    }
    return s;
}

void
pr_bytes_fill(uint8_t *p, uint64_t n)
{
    for (uint64_t i = 0; i < n; i++) {
        p[i] = (uint8_t)(i + 1);
    }
}
