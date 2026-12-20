/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file csvscan.h
 * @brief The `csv` stdlib module's record scanner in C: the loops of
 * `CsvReader._scan` and `CsvReader._find_end` (src/velo/lang/stdlib/csv.velo,
 * the reference engine), step for step, over the reader's buffer. The velo
 * side keeps the reader's state, its BOM and `sep=` handling and every error
 * message; these functions answer offsets, counters and an error kind. The
 * VM's registry rows call the `_bytes` forms, the emitted C the `velo_cgstr`
 * forms, so both backends run one C core.
 *
 * OFFSETS are byte offsets into the buffer. @p n is where a scan stops (the
 * buffer's length, or the first byte that cannot be decoded); no scan reads
 * at or past it. A line start @p ls may lie before the buffer (negative).
 * BITS: each of the delimiter, quote, escape and comment bytes plus one (0
 * for none) in 9 bits from bit 0, 9, 18 and 27; then double_quote (bit 36),
 * skip_initial_space (37), strict (38), the input ended (39) and
 * undecodable input follows @p n (40).
 */
#ifndef VELO_LANG_CSVSCAN_H
#define VELO_LANG_CSVSCAN_H

#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: the answer's arena */

struct velo_cgstr;

/** @brief Answer word 0: a record (or a blank line) ends in the buffer. */
#define VELO_CSVSCAN_RECORD 0
/** @brief The buffer ends inside the record; only comment lines were
 *  consumed (words 1-3 say how far). */
#define VELO_CSVSCAN_MORE 1
/** @brief The input ended at the record's start: no more rows. */
#define VELO_CSVSCAN_DONE 2
/** @brief The record breaks a rule: words 4-6 hold the kind, line, col. */
#define VELO_CSVSCAN_FAIL 3

/** @brief A FAIL's kind (word 4): the record passes max_record bytes. */
#define VELO_CSVSCAN_E_RECORD_LONG 0
/** @brief A FAIL's kind: the record passes max_fields fields. */
#define VELO_CSVSCAN_E_FIELDS 1
/** @brief A FAIL's kind: the input ends inside a quoted field. */
#define VELO_CSVSCAN_E_UNTERMINATED 2
/** @brief A FAIL's kind: the input ends right after an escape. */
#define VELO_CSVSCAN_E_ESCAPE_END 3
/** @brief A FAIL's kind: text follows a closing quote (strict). */
#define VELO_CSVSCAN_E_AFTER_QUOTE 4

/** @brief The bit of BITS saying the input ended. */
#define VELO_CSVSCAN_BIT_EOF ((int64_t)1 << 39)
/** @brief The bit of BITS saying undecodable input follows @p n. */
#define VELO_CSVSCAN_BIT_CUT ((int64_t)1 << 40)

/** @brief A record answer's fixed words before the fields. */
#define VELO_CSVSCAN_HEAD_WORDS 8

/** @brief Where @ref velo_csvscan_record writes: @p words (each a signed
 *  64-bit value) and @p tail (the bytes of fields that are no one span of
 *  the buffer). Each length counts what the scan NEEDED; it wrote only what
 *  its capacity held, so a length past its capacity asks for a rerun with
 *  more room. */
typedef struct velo_csvscan_out {
    int64_t *words;
    size_t words_cap;
    size_t words_len;
    char *tail;
    size_t tail_cap;
    size_t tail_len;
} velo_csvscan_out_t;

/** @brief One record from @p pos, as `CsvReader._scan` reads it, into
 *  @p out. Words: 0 the status; 1-3 the cursor, line and line start after
 *  the comment lines skipped; a RECORD then has 4-6 the cursor, line and
 *  line start after it and 7 its field count, then per field its start, end
 *  and where (0 a span of @p buf, 1 of @p out's tail); a FAIL has 4-6 the
 *  kind, line and byte column. A record of more than @p max_record bytes,
 *  or of more than @p max_fields fields, FAILs. Allocates nothing. */
void velo_csvscan_record(const char *buf, size_t n, int64_t pos, int64_t line,
                         int64_t ls, int64_t bits, int64_t max_record,
                         int64_t max_fields, velo_csvscan_out_t *out);

/** @brief `CsvReader._find_end`'s scan from @p at in state @p state for the
 *  end of the record starting at @p first: `(at << 4) | (state << 1) |
 *  found`, at being where it stopped. The record bound is the caller's. */
int64_t velo_csvscan_find_end_bytes(const char *buf, size_t n, int64_t first,
                                    int64_t at, int64_t state, int64_t bits);

/** @brief @ref velo_csvscan_record's answer as one heap block: the words
 *  little-endian, 8 bytes each, then the tail, zero-padded to a multiple of
 *  8 bytes; its length in @p out_len.
 *  NULL when memory runs out; the caller frees it. @p n is clamped to
 *  @p len. */
char *velo_csvscan_record_bytes(const char *buf, size_t len, int64_t n,
                                int64_t pos, int64_t line, int64_t ls,
                                int64_t bits, int64_t max_record,
                                int64_t max_fields, size_t *out_len);

/** @brief `csv._scan_record`: @ref velo_csvscan_record_bytes, minted in
 *  @p velo__arena (the out-of-memory string when memory runs out). */
struct velo_cgstr *
velo_csvscan_scan_record(velo_arena_t *velo__arena, struct velo_cgstr *buf,
                         int64_t n, int64_t pos, int64_t line, int64_t ls,
                         int64_t bits, int64_t max_record, int64_t max_fields);

/** @brief `csv._find_end_at`: see @ref velo_csvscan_find_end_bytes; @p n is
 *  clamped to the buffer's length. */
int64_t velo_csvscan_find_end(struct velo_cgstr *buf, int64_t n, int64_t first,
                              int64_t at, int64_t state, int64_t bits);

#endif /* VELO_LANG_CSVSCAN_H */
