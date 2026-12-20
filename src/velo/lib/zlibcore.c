/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file zlibcore.c
 * @brief velo/formats/zlib.h over the vendored zlib: the state-in-a-buffer
 *        allocator, the deflate and inflate steps, the error mapping.
 */
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/zlib.h"

/* The prefix header first: it renames every zlib symbol velo_z_*. */
#include "velo/lib/zlib/velo_zprefix.h"
/* The separator keeps clang-format from sorting zlib.h above the prefix. */
#include "velo/lib/zlib/zlib.h"

/* "velozlb" + the kind: what a set-up state's first word holds. */
#define ZMAGIC_BASE 0x76656c6f7a6c6200ull

/* The header at the front of a state; zlib's allocations follow it. */
typedef struct zstate {
    uint64_t magic;
    /* Where the stream started (NULL before): a started state answered at
     * another address was copied, and zlib's pointers name the original. */
    const void *self;
    size_t cap;  /* the buffer's bytes */
    size_t used; /* the bump allocator's end, from the buffer's start */
    int32_t level;
    int32_t format;
    int32_t window_bits;
    int32_t mem_level;
    bool multi;      /* inflate: concatenated gzip members */
    bool gzip;       /* inflate: the stream is gzip (AUTO decides it) */
    bool member_end; /* inflate: between two gzip members */
    bool done;       /* the (last) stream ended */
    bool finished;   /* deflate: finished, no step may follow */
    bool full;       /* inflate: the last step stopped at its limit */
    int32_t status;  /* the last step's status */
    int32_t err;     /* the final error, 0 while none */
    int64_t max_output;
    int64_t max_ratio;
    int64_t total_in;
    int64_t total_out;
    int64_t consumed;
    int64_t err_offset;
    char msg[128];
    z_stream zs;
    gz_header gzh; /* deflate keeps a pointer to it */
} zstate;

/* The header's bytes, rounded so zlib's first allocation is aligned. */
#define ZHEAD_BYTES ((sizeof(zstate) + 63u) & ~(size_t)63u)

/* Slack over zlib's own sizes (its internal structs, the 16-byte rounding of
 * each allocation): measured at 5968 B for deflate and 7184 B for inflate on
 * x86-64, zlib 1.4; a state that still runs short answers VELO_ZLIB_NOMEM. */
#define ZSLACK 16384u

static voidpf
zbump(voidpf opaque, uInt items, uInt size)
{
    zstate *z = (zstate *)opaque;
    size_t n = (size_t)items;
    size_t sz = (size_t)size;
    if (n != 0 && sz > SIZE_MAX / n) {
        return Z_NULL;
    }
    size_t need = n * sz;
    size_t off = (z->used + 15u) & ~(size_t)15u;
    if (off > z->cap || need > z->cap - off) {
        return Z_NULL;
    }
    z->used = off + need;
    return (unsigned char *)z + off;
}

static void
zfree_none(voidpf opaque, voidpf p)
{
    (void)opaque;
    (void)p;
}

size_t
velo_zlib_state_bytes(int64_t kind, int64_t window_bits, int64_t mem_level)
{
    if (window_bits < 9 || window_bits > 15) {
        return 0;
    }
    if (kind == VELO_ZLIB_INFLATE) {
        return ZHEAD_BYTES + ((size_t)1 << window_bits) + ZSLACK;
    }
    if (kind != VELO_ZLIB_DEFLATE || mem_level < 1 || mem_level > 9) {
        return 0;
    }
    /* deflate.c: window + prev (4 << wb), head (2 << (ml + 7)) and the
     * symbol buffer (4 or, with LIT_MEM, 5 << (ml + 6)). */
    return ZHEAD_BYTES + ((size_t)1 << (window_bits + 2)) +
           ((size_t)1 << (mem_level + 9)) + ((size_t)1 << (mem_level + 6)) +
           ZSLACK;
}

/* The state in @p st when it is a set-up state of @p kind at its own
 * address, else NULL with the misuse status in @p *rc. */
static zstate *
zstate_of(const void *st, size_t cap, int kind, int *rc)
{
    const zstate *z = (const zstate *)st;
    if (st == NULL || cap < ZHEAD_BYTES ||
        z->magic != (ZMAGIC_BASE | (uint64_t)kind) || z->cap != cap) {
        *rc = VELO_ZLIB_MISUSE_STATE;
        return NULL;
    }
    if (z->self != NULL && z->self != st) {
        *rc = VELO_ZLIB_MISUSE_MOVED;
        return NULL;
    }
    *rc = VELO_ZLIB_OK;
    return (zstate *)st;
}

/* Common setup: the header of a zeroed buffer of @p cap bytes. */
static zstate *
zsetup(void *st, size_t cap, int kind)
{
    if (st == NULL || cap < ZHEAD_BYTES) {
        return NULL;
    }
    zstate *z = (zstate *)st;
    memset(z, 0, sizeof(*z));
    z->magic = ZMAGIC_BASE | (uint64_t)kind;
    z->cap = cap;
    z->used = ZHEAD_BYTES;
    return z;
}

int
velo_zlib_setup_deflate(void *st, size_t cap, int64_t level, int64_t format,
                        int64_t window_bits, int64_t mem_level)
{
    size_t need =
        velo_zlib_state_bytes(VELO_ZLIB_DEFLATE, window_bits, mem_level);
    if (need == 0 || level < -1 || level > 9 ||
        (format != VELO_ZLIB_FORMAT_ZLIB && format != VELO_ZLIB_FORMAT_GZIP &&
         format != VELO_ZLIB_FORMAT_RAW)) {
        return VELO_ZLIB_MISUSE_ARG;
    }
    if (cap < need) {
        return VELO_ZLIB_MISUSE_STATE;
    }
    zstate *z = zsetup(st, cap, VELO_ZLIB_DEFLATE);
    z->level = (int32_t)level;
    z->format = (int32_t)format;
    z->window_bits = (int32_t)window_bits;
    z->mem_level = (int32_t)mem_level;
    return VELO_ZLIB_OK;
}

int
velo_zlib_setup_inflate(void *st, size_t cap, int64_t format,
                        int64_t window_bits, int64_t max_output,
                        int64_t max_ratio, bool multi_member)
{
    size_t need = velo_zlib_state_bytes(VELO_ZLIB_INFLATE, window_bits, 8);
    if (need == 0 || format < VELO_ZLIB_FORMAT_ZLIB ||
        format > VELO_ZLIB_FORMAT_AUTO || max_output < 0 || max_ratio < 0) {
        return VELO_ZLIB_MISUSE_ARG;
    }
    if (cap < need) {
        return VELO_ZLIB_MISUSE_STATE;
    }
    zstate *z = zsetup(st, cap, VELO_ZLIB_INFLATE);
    z->format = (int32_t)format;
    z->window_bits = (int32_t)window_bits;
    z->max_output = max_output;
    z->max_ratio = max_ratio;
    z->multi = multi_member;
    z->gzip = format == VELO_ZLIB_FORMAT_GZIP;
    return VELO_ZLIB_OK;
}

/* zlib's windowBits argument for a format. */
static int
zwbits(int format, int window_bits)
{
    switch (format) {
    case VELO_ZLIB_FORMAT_GZIP:
        return window_bits + 16;
    case VELO_ZLIB_FORMAT_RAW:
        return -window_bits;
    case VELO_ZLIB_FORMAT_AUTO:
        return window_bits + 32;
    default:
        return window_bits;
    }
}

/* Records a final error at the current input offset. */
static int
zfail(zstate *z, int code, const char *msg)
{
    z->err = code;
    z->status = code;
    z->err_offset = z->total_in;
    snprintf(z->msg, sizeof(z->msg), "%s", msg);
    return code;
}

/* A zlib data error as a status: its message names what failed. */
static int
zdata_error(zstate *z)
{
    const char *m = z->zs.msg != NULL ? z->zs.msg : "invalid data";
    int code = VELO_ZLIB_ERR_DATA;
    if (strstr(m, "header") != NULL ||
        strstr(m, "unknown compression") != NULL ||
        strstr(m, "window size") != NULL) {
        code = VELO_ZLIB_ERR_HEADER;
    } else if (strstr(m, "data check") != NULL ||
               strstr(m, "length check") != NULL) {
        code = VELO_ZLIB_ERR_CHECKSUM;
    }
    return zfail(z, code, m);
}

static int
zstart_deflate(zstate *z, const void *st)
{
    z->zs.zalloc = zbump;
    z->zs.zfree = zfree_none;
    z->zs.opaque = z;
    int r = deflateInit2(&z->zs, z->level, Z_DEFLATED,
                         zwbits(z->format, z->window_bits), z->mem_level,
                         Z_DEFAULT_STRATEGY);
    if (r == Z_OK && z->format == VELO_ZLIB_FORMAT_GZIP) {
        /* mtime 0, OS 255 ("unknown"): the same bytes on every platform. */
        z->gzh.os = 255;
        r = deflateSetHeader(&z->zs, &z->gzh);
    }
    if (r != Z_OK) {
        return zfail(z, VELO_ZLIB_NOMEM, "the deflate state is too small");
    }
    z->self = st;
    return VELO_ZLIB_OK;
}

/* After a step, the state keeps no pointer to the step's input or output:
 * those are the caller's and gone once it returns (a rewound pass), and
 * every step sets both afresh before zlib reads them. */
static void
zdetach(void *st, size_t cap, int kind)
{
    int rc;
    zstate *z = zstate_of(st, cap, kind, &rc);
    if (z != NULL) {
        z->zs.next_in = Z_NULL;
        z->zs.avail_in = 0;
        z->zs.next_out = Z_NULL;
        z->zs.avail_out = 0;
    }
}

/* velo_zlib_deflate's step, before zdetach. */
static int
zdeflate_step(void *st, size_t cap, const unsigned char *in, size_t in_len,
              int64_t mode, unsigned char **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    int rc;
    zstate *z = zstate_of(st, cap, VELO_ZLIB_DEFLATE, &rc);
    if (z == NULL) {
        return rc;
    }
    z->consumed = 0;
    if (z->err != 0) {
        return z->status = z->err;
    }
    if (z->finished) {
        return z->status = VELO_ZLIB_MISUSE_FINISHED;
    }
    if (mode < 0 || mode > 2) {
        return z->status = VELO_ZLIB_MISUSE_ARG;
    }
    if (z->self == NULL) {
        rc = zstart_deflate(z, st);
        if (rc != VELO_ZLIB_OK) {
            return rc;
        }
    }
    int flush = mode == 2 ? Z_FINISH : mode == 1 ? Z_SYNC_FLUSH : Z_NO_FLUSH;
    uLong bound = deflateBound(
        &z->zs,
        (uLong)(in_len > (size_t)ULONG_MAX / 2 ? ULONG_MAX / 2 : in_len));
    size_t bcap = (size_t)bound + 64u;
    unsigned char *buf = (unsigned char *)malloc(bcap);
    if (buf == NULL) {
        return zfail(z, VELO_ZLIB_NOMEM, "out of memory");
    }
    size_t made = 0;
    size_t pos = 0;
    for (;;) {
        if (made == bcap) {
            unsigned char *nb = bcap <= SIZE_MAX / 2
                                    ? (unsigned char *)realloc(buf, bcap * 2)
                                    : NULL;
            if (nb == NULL) {
                free(buf);
                return zfail(z, VELO_ZLIB_NOMEM, "out of memory");
            }
            buf = nb;
            bcap *= 2;
        }
        size_t in_left = in_len - pos;
        size_t out_left = bcap - made;
        uInt ain = in_left > UINT_MAX ? UINT_MAX : (uInt)in_left;
        uInt aout = out_left > UINT_MAX ? UINT_MAX : (uInt)out_left;
        z->zs.next_in = (z_const Bytef *)(in != NULL ? in + pos : NULL);
        z->zs.avail_in = ain;
        z->zs.next_out = buf + made;
        z->zs.avail_out = aout;
        /* Z_NO_FLUSH until the last piece of a long input is in. */
        int f = (size_t)ain == in_left ? flush : Z_NO_FLUSH;
        int r = deflate(&z->zs, f);
        pos += (size_t)(ain - z->zs.avail_in);
        made += (size_t)(aout - z->zs.avail_out);
        if (r == Z_STREAM_ERROR) {
            free(buf);
            return zfail(z, VELO_ZLIB_MISUSE_STATE, "a corrupt deflate state");
        }
        if (r == Z_STREAM_END) {
            z->finished = true;
            break;
        }
        if (pos == in_len && z->zs.avail_out != 0 && f != Z_FINISH) {
            break; /* all taken, all flushed that this mode flushes */
        }
    }
    z->consumed = (int64_t)pos;
    z->total_in += (int64_t)pos;
    z->total_out += (int64_t)made;
    if (made == 0) {
        free(buf);
        buf = NULL;
    }
    *out = buf;
    *out_len = made;
    return z->status = VELO_ZLIB_OK;
}

int
velo_zlib_deflate(void *st, size_t cap, const unsigned char *in, size_t in_len,
                  int64_t mode, unsigned char **out, size_t *out_len)
{
    int rc = zdeflate_step(st, cap, in, in_len, mode, out, out_len);
    zdetach(st, cap, VELO_ZLIB_DEFLATE);
    return rc;
}

static int
zstart_inflate(zstate *z, const void *st)
{
    z->zs.zalloc = zbump;
    z->zs.zfree = zfree_none;
    z->zs.opaque = z;
    if (inflateInit2(&z->zs, zwbits(z->format, z->window_bits)) != Z_OK) {
        return zfail(z, VELO_ZLIB_NOMEM, "the inflate state is too small");
    }
    z->self = st;
    return VELO_ZLIB_OK;
}

/* Between gzip members at @p *pos of @p in: skips zero padding and starts
 * the next member at its magic. -1: a member started; 0: more input is needed
 * (or, @p at_end, the stream is done); a positive status: trailing data. */
static int
znext_member(zstate *z, const unsigned char *in, size_t in_len, size_t *pos,
             bool at_end)
{
    if (in == NULL) {
        in_len = 0; /* an empty `bytes` arrives as NULL */
    }
    while (*pos < in_len && in[*pos] == 0) {
        (*pos)++;
        z->total_in++;
    }
    if (in == NULL || *pos >= in_len) {
        if (at_end) {
            z->done = true;
            z->member_end = false;
        }
        return 0;
    }
    if (in[*pos] != 0x1f || (*pos + 1 < in_len && in[*pos + 1] != 0x8b) ||
        (*pos + 1 == in_len && at_end)) {
        return zfail(z, VELO_ZLIB_ERR_TRAILING,
                     "trailing data after the last gzip member");
    }
    if (*pos + 1 == in_len) {
        return 0; /* the magic's second byte is still to come */
    }
    if (inflateReset(&z->zs) != Z_OK) {
        return zfail(z, VELO_ZLIB_MISUSE_STATE, "a corrupt inflate state");
    }
    z->member_end = false;
    return -1;
}

/* Runs the inflater over @p in from @p *pos into @p out (@p ocap bytes) until
 * the output is full, the input is used up or the stream ends; @p *made the
 * bytes written. 0, or a final error. */
static int
zinflate_run(zstate *z, const unsigned char *in, size_t in_len, bool at_end,
             unsigned char *out, size_t ocap, size_t *pos, size_t *made)
{
    while (*made < ocap) {
        if (z->member_end) {
            int m = znext_member(z, in, in_len, pos, at_end);
            if (m > 0) {
                return m;
            }
            if (m == 0) {
                break;
            }
        }
        size_t in_left = in_len - *pos;
        size_t out_left = ocap - *made;
        uInt ain = in_left > UINT_MAX ? UINT_MAX : (uInt)in_left;
        uInt aout = out_left > UINT_MAX ? UINT_MAX : (uInt)out_left;
        z->zs.next_in = (z_const Bytef *)(in != NULL ? in + *pos : NULL);
        z->zs.avail_in = ain;
        z->zs.next_out = out + *made;
        z->zs.avail_out = aout;
        int r = inflate(&z->zs, Z_NO_FLUSH);
        size_t took = (size_t)(ain - z->zs.avail_in);
        size_t gave = (size_t)(aout - z->zs.avail_out);
        *pos += took;
        *made += gave;
        z->total_in += (int64_t)took;
        z->total_out += (int64_t)gave;
        if (r == Z_STREAM_END) {
            if (z->multi && z->gzip) {
                z->member_end = true;
                continue;
            }
            z->done = true;
            break;
        }
        if (r == Z_NEED_DICT) {
            return zfail(z, VELO_ZLIB_ERR_DATA,
                         "a preset dictionary is not supported");
        }
        if (r == Z_DATA_ERROR) {
            return zdata_error(z);
        }
        if (r == Z_MEM_ERROR || r == Z_STREAM_ERROR) {
            return zfail(z, VELO_ZLIB_NOMEM, "the inflate state is too small");
        }
        if (took == 0 && gave == 0) {
            break; /* Z_BUF_ERROR: it needs input, or room */
        }
    }
    return VELO_ZLIB_OK;
}

/* The first output buffer of an inflate step that may grow to @p want. */
#define ZOUT_FIRST ((size_t)VELO_ZLIB_SLICE_BYTES)

/* velo_zlib_inflate's step, before zdetach. */
static int
zinflate_step(void *st, size_t cap, const unsigned char *in, size_t in_len,
              bool at_end, size_t limit, unsigned char **out, size_t *out_len)
{
    *out = NULL;
    *out_len = 0;
    int rc;
    zstate *z = zstate_of(st, cap, VELO_ZLIB_INFLATE, &rc);
    if (z == NULL) {
        return rc;
    }
    z->consumed = 0;
    z->full = false;
    if (z->err != 0) {
        return z->status = z->err;
    }
    if (z->done) {
        return z->status = VELO_ZLIB_OK; /* what follows is unused input */
    }
    if (z->self == NULL) {
        rc = zstart_inflate(z, st);
        if (rc != VELO_ZLIB_OK) {
            return rc;
        }
    }
    if (z->format == VELO_ZLIB_FORMAT_AUTO && z->total_in == 0 && in_len > 0) {
        z->gzip = in[0] == 0x1f; /* no zlib header starts 1f */
    }
    /* At most one byte past what max_output allows: making it is the
     * error. */
    size_t want = limit > 0 ? limit : SIZE_MAX;
    if (z->max_output > 0) {
        int64_t left = z->max_output - z->total_out;
        if (left < 0) {
            left = 0;
        }
        if ((uint64_t)left < (uint64_t)want) {
            want = (size_t)left + 1u;
        }
    }
    unsigned char *buf = NULL;
    size_t bcap = 0;
    size_t pos = 0;
    size_t made = 0;
    rc = VELO_ZLIB_OK;
    for (;;) {
        size_t ncap = bcap == 0 ? (want < ZOUT_FIRST ? want : ZOUT_FIRST)
                      : bcap > want / 2 ? want
                                        : bcap * 2;
        unsigned char *nb = (unsigned char *)realloc(buf, ncap);
        if (nb == NULL) {
            free(buf);
            z->consumed = (int64_t)pos;
            return zfail(z, VELO_ZLIB_NOMEM, "out of memory");
        }
        buf = nb;
        bcap = ncap;
        rc = zinflate_run(z, in, in_len, at_end, buf, bcap, &pos, &made);
        if (rc != VELO_ZLIB_OK || made < bcap || bcap == want) {
            break;
        }
    }
    z->consumed = (int64_t)pos;
    if (rc == VELO_ZLIB_OK && z->max_output > 0 &&
        z->total_out > z->max_output) {
        rc = zfail(z, VELO_ZLIB_ERR_TOO_LARGE,
                   "the output is larger than max_output");
    }
    if (rc == VELO_ZLIB_OK && z->max_ratio > 0 &&
        z->total_out > VELO_ZLIB_RATIO_FLOOR &&
        z->total_in <= INT64_MAX / z->max_ratio &&
        z->total_out > z->total_in * z->max_ratio) {
        rc = zfail(z, VELO_ZLIB_ERR_RATIO,
                   "the output is more than max_ratio times the input");
    }
    if (rc == VELO_ZLIB_OK && at_end && pos == in_len && made < bcap &&
        !z->done) {
        if (z->member_end) {
            z->done = true; /* the last member ended with the input */
            z->member_end = false;
        } else {
            rc = zfail(z, VELO_ZLIB_ERR_TRUNCATED,
                       "the input ended inside the stream");
        }
    }
    z->full = rc == VELO_ZLIB_OK && !z->done && made == want;
    if (rc != VELO_ZLIB_OK || made == 0) {
        free(buf);
        return rc != VELO_ZLIB_OK ? rc : (z->status = VELO_ZLIB_OK);
    }
    *out = buf;
    *out_len = made;
    return z->status = VELO_ZLIB_OK;
}

int
velo_zlib_inflate(void *st, size_t cap, const unsigned char *in, size_t in_len,
                  bool at_end, size_t limit, unsigned char **out,
                  size_t *out_len)
{
    int rc = zinflate_step(st, cap, in, in_len, at_end, limit, out, out_len);
    zdetach(st, cap, VELO_ZLIB_INFLATE);
    return rc;
}

int64_t
velo_zlib_info(const void *st, size_t cap, int64_t which)
{
    const zstate *z = (const zstate *)st;
    int rc = VELO_ZLIB_MISUSE_STATE;
    if (z == NULL || cap < ZHEAD_BYTES ||
        (z->magic != (ZMAGIC_BASE | VELO_ZLIB_DEFLATE) &&
         z->magic != (ZMAGIC_BASE | VELO_ZLIB_INFLATE)) ||
        z->cap != cap) {
        return which == VELO_ZLIB_INFO_STATUS ? rc : 0;
    }
    if (z->self != NULL && z->self != st) {
        return which == VELO_ZLIB_INFO_STATUS ? VELO_ZLIB_MISUSE_MOVED : 0;
    }
    switch (which) {
    case VELO_ZLIB_INFO_STATUS:
        return z->status;
    case VELO_ZLIB_INFO_CONSUMED:
        return z->consumed;
    case VELO_ZLIB_INFO_TOTAL_IN:
        return z->total_in;
    case VELO_ZLIB_INFO_TOTAL_OUT:
        return z->total_out;
    case VELO_ZLIB_INFO_DONE:
        return z->done || z->finished ? 1 : 0;
    case VELO_ZLIB_INFO_OFFSET:
        return z->err_offset;
    case VELO_ZLIB_INFO_FULL:
        return z->full ? 1 : 0;
    default:
        return 0;
    }
}

const char *
velo_zlib_message(const void *st, size_t cap)
{
    int64_t s = velo_zlib_info(st, cap, VELO_ZLIB_INFO_STATUS);
    switch (s) {
    case VELO_ZLIB_OK:
        return "";
    case VELO_ZLIB_MISUSE_MOVED:
        return "a zlib stream cannot be copied or sent to another task; "
               "create it in the task that uses it";
    case VELO_ZLIB_MISUSE_STATE:
        return "not a zlib stream state";
    case VELO_ZLIB_MISUSE_FINISHED:
        return "the deflater is finished";
    case VELO_ZLIB_MISUSE_ARG:
        return "a zlib parameter is out of range";
    default:
        return ((const zstate *)st)->msg;
    }
}

uint32_t
velo_zlib_crc32(uint32_t start, const unsigned char *data, size_t len)
{
    return (uint32_t)crc32_z((uLong)start, data, (z_size_t)len);
}

uint32_t
velo_zlib_adler32(uint32_t start, const unsigned char *data, size_t len)
{
    return (uint32_t)adler32_z((uLong)start, data, (z_size_t)len);
}
