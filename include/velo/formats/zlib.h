/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file zlib.h
 * @brief DEFLATE streams (zlib, gzip, raw) whose whole state lives in one
 *        caller-owned buffer (docs/zlib-design.md sections 3-4).
 *
 * The codec is the vendored zlib (src/velo/lib/zlib/, symbols `velo_z_*`).
 * A stream's state is a buffer of @ref velo_zlib_state_bytes zeroed bytes the
 * caller owns (a velo `Array[U8]`): a header, then zlib's own allocations,
 * bumped through it. Nothing is ever freed: the state goes when its buffer
 * goes. zlib keeps pointers into the buffer, so a started state must not
 * move: every call compares the address the stream started at with the one
 * it is handed, and a moved (copied) state answers
 * @ref VELO_ZLIB_MISUSE_MOVED instead of running.
 *
 * A setup records the parameters only; the stream starts at its first step,
 * so a state copied before that (a factory's answer) is still sound.
 *
 * Status codes: 0 is success; a positive one is the input's fault (the velo
 * `zlib.err_*` constants, in a velo `ZlibError`), FINAL: every later step
 * answers it again; a negative one is a program mistake (velo faults).
 */
#ifndef VELO_FORMATS_ZLIB_H
#define VELO_FORMATS_ZLIB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** The most bytes one inflate step answers (`zlib.slice_bytes`). */
#define VELO_ZLIB_SLICE_BYTES 65536

/** Output past this total is what @c max_ratio is first checked after. */
#define VELO_ZLIB_RATIO_FLOOR 1048576

/** The framing (`zlib.Format`); AUTO decodes zlib or gzip by the header. */
enum {
    VELO_ZLIB_FORMAT_ZLIB = 0,
    VELO_ZLIB_FORMAT_GZIP = 1,
    VELO_ZLIB_FORMAT_RAW = 2,
    VELO_ZLIB_FORMAT_AUTO = 3
};

/** The two kinds of state. */
enum { VELO_ZLIB_DEFLATE = 0, VELO_ZLIB_INFLATE = 1 };

/** Status codes; the positive ones are `zlib.err_*`. */
enum {
    VELO_ZLIB_OK = 0,
    VELO_ZLIB_ERR_DATA = 1,      /**< a corrupt stream */
    VELO_ZLIB_ERR_TRUNCATED = 2, /**< the input ended inside a stream */
    VELO_ZLIB_ERR_CHECKSUM = 3,  /**< Adler-32 / CRC-32 / length mismatch */
    VELO_ZLIB_ERR_HEADER = 4,    /**< not a zlib or gzip header */
    VELO_ZLIB_ERR_TOO_LARGE = 5, /**< output past max_output */
    VELO_ZLIB_ERR_RATIO = 6,     /**< output past max_ratio times the input */
    VELO_ZLIB_ERR_TRAILING = 7,  /**< non-zero bytes after the last member */
    VELO_ZLIB_MISUSE_MOVED = -1, /**< a started state was copied or moved */
    VELO_ZLIB_MISUSE_STATE = -2, /**< not a set-up state of this kind */
    VELO_ZLIB_MISUSE_FINISHED = -3, /**< a step after the deflate's finish */
    VELO_ZLIB_MISUSE_ARG = -4,      /**< a parameter out of range */
    VELO_ZLIB_NOMEM = -5            /**< the state or an output ran out */
};

/** What @ref velo_zlib_info reads. */
enum {
    VELO_ZLIB_INFO_STATUS = 0,    /**< the last step's status code */
    VELO_ZLIB_INFO_CONSUMED = 1,  /**< input bytes the last step took */
    VELO_ZLIB_INFO_TOTAL_IN = 2,  /**< input bytes taken in all */
    VELO_ZLIB_INFO_TOTAL_OUT = 3, /**< output bytes made in all */
    VELO_ZLIB_INFO_DONE = 4,      /**< 1 once the (last) stream ended */
    VELO_ZLIB_INFO_OFFSET = 5,    /**< input taken before the final error */
    /** 1 when the last inflate step stopped at its limit: more output may
     *  wait without more input */
    VELO_ZLIB_INFO_FULL = 6
};

/**
 * @brief The bytes a state of @p kind needs (zeroed by its owner), or 0 when
 *        @p window_bits (9..15) or, for a deflater, @p mem_level (1..9) is
 *        out of range.
 */
size_t velo_zlib_state_bytes(int64_t kind, int64_t window_bits,
                             int64_t mem_level);

/**
 * @brief Sets up a deflater in @p st (@p cap bytes, zeroed): @p level -1..9,
 *        @p format ZLIB, GZIP or RAW (a gzip header carries mtime 0 and OS
 *        255, so the bytes do not depend on the platform).
 * @return 0, or a negative status.
 */
int velo_zlib_setup_deflate(void *st, size_t cap, int64_t level, int64_t format,
                            int64_t window_bits, int64_t mem_level);

/**
 * @brief Sets up an inflater in @p st: @p max_output (0: none) bounds the
 *        total output, @p max_ratio (0: off) the output over the input once
 *        the output passes @ref VELO_ZLIB_RATIO_FLOOR; @p multi_member reads
 *        concatenated gzip members (zeros after the last are skipped, any
 *        other byte is @ref VELO_ZLIB_ERR_TRAILING).
 * @return 0, or a negative status.
 */
int velo_zlib_setup_inflate(void *st, size_t cap, int64_t format,
                            int64_t window_bits, int64_t max_output,
                            int64_t max_ratio, bool multi_member);

/**
 * @brief Compresses @p in into a malloc'd @p *out (@p *out_len bytes; the
 *        caller frees it, NULL when empty): @p mode 0 keeps what it can,
 *        1 flushes (everything fed so far decodes), 2 finishes the stream
 *        (later steps answer @ref VELO_ZLIB_MISUSE_FINISHED).
 * @return the status, also kept for @ref velo_zlib_info.
 */
int velo_zlib_deflate(void *st, size_t cap, const unsigned char *in,
                      size_t in_len, int64_t mode, unsigned char **out,
                      size_t *out_len);

/**
 * @brief Decompresses from @p in into a malloc'd @p *out (@p *out_len bytes;
 *        the caller frees it, NULL when empty), at most @p limit bytes (0:
 *        until the input is used up or the stream ends);
 *        @ref VELO_ZLIB_INFO_CONSUMED is the input taken. @p at_end says no
 *        input follows @p in: a stream that has not ended once @p in is used
 *        up is then @ref VELO_ZLIB_ERR_TRUNCATED. On an error nothing is
 *        answered.
 * @return the status, also kept for @ref velo_zlib_info.
 */
int velo_zlib_inflate(void *st, size_t cap, const unsigned char *in,
                      size_t in_len, bool at_end, size_t limit,
                      unsigned char **out, size_t *out_len);

/** @brief One of the VELO_ZLIB_INFO_* values of the state in @p st; a state
 *  that is not one (or moved) reads its misuse status for every @p which. */
int64_t velo_zlib_info(const void *st, size_t cap, int64_t which);

/** @brief The message of the state's last non-zero status (a NUL-terminated
 *  string in the state, or a static one). */
const char *velo_zlib_message(const void *st, size_t cap);

/** @brief CRC-32 of @p data continuing from @p start (0 to begin). */
uint32_t velo_zlib_crc32(uint32_t start, const unsigned char *data, size_t len);

/** @brief Adler-32 of @p data continuing from @p start (1 to begin). */
uint32_t velo_zlib_adler32(uint32_t start, const unsigned char *data,
                           size_t len);

#endif /* VELO_FORMATS_ZLIB_H */
