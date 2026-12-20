/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file zliblang.h
 * @brief The `zlib` module's `@native` rows (docs/zlib-design.md section 3):
 *        the emitted C calls these, the VM's rows (native_zlib.c) the
 *        `_bytes` forms they share, both over velo/formats/zlib.h.
 *
 * A stream's state is the `Array[U8]` its struct owns; a row reads it as
 * one span (a rank-1 array of unit stride: anything else reads as no state,
 * which the module faults on). A row that cannot run records its status in
 * the state, which `_info` reads; the module turns it into a `ZlibError` or a
 * fault.
 */
#ifndef VELO_LANG_ZLIBLANG_H
#define VELO_LANG_ZLIBLANG_H

#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: a result's arena */

struct velo_cgarray;
struct velo_cgstr;

/** @brief `zlib._state_bytes(kind, window_bits, mem_level)`: the bytes a
 *  state needs, 0 for a parameter out of range. */
int64_t velo_zliblang_state_bytes(int64_t kind, int64_t window_bits,
                                  int64_t mem_level);

/** @brief `zlib._setup_deflate(st, level, format, window_bits, mem_level)`:
 *  0 or a negative status. */
int64_t velo_zliblang_setup_deflate(struct velo_cgarray *st, int64_t level,
                                    int64_t format, int64_t window_bits,
                                    int64_t mem_level);

/** @brief `zlib._setup_inflate(st, format, window_bits, max_output,
 *  max_ratio, multi_member)`: 0 or a negative status. */
int64_t velo_zliblang_setup_inflate(struct velo_cgarray *st, int64_t format,
                                    int64_t window_bits, int64_t max_output,
                                    int64_t max_ratio, int64_t multi_member);

/** @brief `zlib._deflate(st, chunk, mode)`: the compressed bytes, minted in
 *  @p velo__arena. */
struct velo_cgstr *velo_zliblang_deflate(velo_arena_t *velo__arena,
                                         struct velo_cgarray *st,
                                         struct velo_cgstr *chunk,
                                         int64_t mode);

/** @brief `zlib._inflate(st, input, pos, at_end, limit)`: the output of
 *  @p input from @p pos, at most @p limit bytes (0: all it can make), minted
 *  in @p velo__arena. */
struct velo_cgstr *velo_zliblang_inflate(velo_arena_t *velo__arena,
                                         struct velo_cgarray *st,
                                         struct velo_cgstr *input, int64_t pos,
                                         int64_t at_end, int64_t limit);

/** @brief `zlib._info(st, which)`: velo_zlib_info. */
int64_t velo_zliblang_info(struct velo_cgarray *st, int64_t which);

/** @brief `zlib._message(st)`: the last status's message. */
struct velo_cgstr *velo_zliblang_message(velo_arena_t *velo__arena,
                                         struct velo_cgarray *st);

/** @brief `zlib._crc32(data, start)`. */
int64_t velo_zliblang_crc32(struct velo_cgstr *data, int64_t start);

/** @brief `zlib._adler32(data, start)`. */
int64_t velo_zliblang_adler32(struct velo_cgstr *data, int64_t start);

/** @brief `gzip._raw_text(data)`: @p data's bytes as a `str`, unchecked (a
 *  raw str, as `sock_read` answers), minted in @p velo__arena. */
struct velo_cgstr *velo_zliblang_raw_text(velo_arena_t *velo__arena,
                                          struct velo_cgstr *data);

/** @brief The deflate step over spans: the output malloc'd into @p *out_len
 *  bytes (NULL when empty; the caller frees it). */
unsigned char *velo_zliblang_deflate_bytes(void *st, size_t cap, const char *in,
                                           size_t in_len, int64_t mode,
                                           size_t *out_len);

/** @brief The inflate step over spans: @p in from @p pos (clamped), at most
 *  @p limit bytes malloc'd into @p *out_len bytes (NULL when empty). */
unsigned char *velo_zliblang_inflate_bytes(void *st, size_t cap, const char *in,
                                           size_t in_len, int64_t pos,
                                           int64_t at_end, int64_t limit,
                                           size_t *out_len);

#endif /* VELO_LANG_ZLIBLANG_H */
