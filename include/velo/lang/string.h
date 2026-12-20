/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file string.h
 * @brief domain.velo string objects + the per-run object pool.
 *
 * Internal to the lang layer, used by the bytecode VM. A
 * string is an immutable heap object (bytes + length, NUL-terminated for
 * convenience) owned by a pool; string *values* (@ref VELO_LANG_STRING) only
 * borrow the pointer, so the pool is freed once at the end of a run without
 * per-value reference counting. Strings are immutable, so aliasing within a run
 * is harmless. A string literal is the exception: it is INTERNED once per
 * chunk (velo_lang_string_intern, owner NULL, program lifetime).
 * Each string is ONE allocation, the bytes a tail after the object, except one
 * minted by an append, whose bytes sit in the buffer of an older string of the
 * same pool (velo_lang_string_append); a rewind frees a suffix of the pool and
 * the buffer's owner has the lower index, so the buffer outlives it.
 * Completes the opaque @c struct velo_lang_string forward-declared in value.h.
 */
#ifndef VELO_LANG_STRING_H
#define VELO_LANG_STRING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h> /* int64_t */

#include "velo/config.h"     /* VELO_CONFIG_APPEND_TAILS */
#include "velo/lang/cgstr.h" /* velo_cgstr (the body), velo_cgstr_span_cmp */
#include "velo/lang/type.h"  /* velo_lang_type_kind_t (conversion dispatch) */
#include "velo/lang/value.h" /* velo_lang_value_t (velo_lang_string_from_value) */
#include "velo/macros.h"     /* VELO_CONTAINER_OF, VELO_STATIC_ASSERT_GLOBAL */

/** An immutable string: its owner word, then the ONE string layout both
 *  backends share (DEC-533-1 (a)): @c body is native's
 *  velo_cgstr {bytes, len}, NUL-terminated at its length on the VM. A VALUE
 *  (velo_lang_value_t.as.str) points at the outer object, so @c owner keeps
 *  working; a SLOT (slot.c, the keyed key column in dict.h) holds @c &body, a
 *  velo_cgstr * exactly as a native slot does (velo_lang_string_body /
 *  velo_lang_string_of_body). Read the bytes and length through
 *  velo_lang_str_bytes / velo_lang_str_len; write fresh bytes only through
 *  the writable pointer velo_lang_string_alloc hands back, before the string
 *  is published. */
struct velo_lang_string {
    const void *owner; /**< Minting pool; a deep-copy across a task boundary
                          re-mints strings into the destination pool. MUST be
                          first: the shared velo_lang_obj_header prefix
                          (object.h). */
    velo_cgstr body;   /**< {velo__bytes, velo__len}: the shared layout. */
};

VELO_STATIC_ASSERT_GLOBAL(offsetof(struct velo_lang_string, owner) == 0,
                          owner_is_the_velo_lang_obj_header_prefix);

/** @p s's bytes (read-only). Exactly velo_lang_str_len of them are the string:
 *  the byte after them is readable but may be another string's (an append
 *  shares its buffer, velo_lang_string_append). A C reader that needs a
 *  terminator asks velo_lang_string_cstr. */
static inline const char *
velo_lang_str_bytes(const struct velo_lang_string *s)
{
    return s->body.velo__bytes;
}

/** @p s's length in bytes. */
static inline size_t
velo_lang_str_len(const struct velo_lang_string *s)
{
    return (size_t)s->body.velo__len;
}

/** The slot form of @p s: its embedded velo_cgstr, the pointer a VM slot
 *  holds (and a native slot holds) -- NULL for NULL, so an unwritten slot
 *  and a None stay 0. The store half; velo_lang_string_of_body inverts it. */
static inline velo_cgstr *
velo_lang_string_body(struct velo_lang_string *s)
{
    return s == NULL ? NULL : &s->body;
}

/** The outer string whose body @p b is (the load half of a slot); NULL for
 *  NULL. Only ever applied to a pointer velo_lang_string_body produced. @p b
 *  is non-const like the object it leads back to: a slot is an integer, so
 *  its caller converts it to the pointer it was stored as. */
static inline struct velo_lang_string *
velo_lang_string_of_body(velo_cgstr *b)
{
    return b == NULL ? NULL
                     : VELO_CONTAINER_OF(b, struct velo_lang_string, body);
}

/** Byte-lexicographic comparison: -1, 0, 1. A shared prefix with the
 * shorter string first sorts the shorter one lower ("ab" < "abc"). The VM's
 * `<` opcode (vm.c) and the min/max native (native.c, DG3) both call this;
 * it IS the span core's ordering (cgstr.h), which the native backend's
 * velo_cgstr_cmp (cgobj.h) also calls, so the two cannot drift. */
static inline int
velo_lang_str_cmp(const struct velo_lang_string *a,
                  const struct velo_lang_string *b)
{
    return velo_cgstr_span_cmp(a->body.velo__bytes, a->body.velo__len,
                               b->body.velo__bytes, b->body.velo__len);
}

/** One open append tail of a string pool (velo_lang_string_append). */
typedef struct velo_lang_string_tail {
    char *at;    /**< The next free byte of its buffer. */
    char *limit; /**< Where the tail stops; NULL in a closed slot. */
    size_t item; /**< The index of the string that owns the buffer. */
    /** The index of the newest string minted over the buffer (its owner's
     *  until an append extends it): velo_lang_string_pool_adopt keeps a
     *  tail open only while every string sharing its bytes stays. */
    size_t last;
} velo_lang_string_tail_t;

/** Owns every string created during one run. */
typedef struct velo_lang_string_pool {
    struct velo_lang_string **items;
    size_t count;
    size_t cap;
    /** The open tails, most recently used first; the open ones are a
     *  prefix, a NULL limit ends it: the same rule as velo_arena_t's tails
     *  (types.h). */
    velo_lang_string_tail_t tails[VELO_CONFIG_APPEND_TAILS];
    /** The next pool velo_lang_string_cstr also closes a tail in: a task's
     *  long-lived pools, whose strings it hands to C through this one. */
    struct velo_lang_string_pool *tail_peer;
} velo_lang_string_pool_t;

/**
 * @brief Allocate a string of @p len bytes copied from @p src, owned by @p
 *        pool. @p src may be NULL when @p len is 0. Returns NULL on allocation
 *        failure.
 */
struct velo_lang_string *velo_lang_string_new(velo_lang_string_pool_t *pool,
                                              const char *src, size_t len);

/**
 * @brief Allocate a string of @p len UNINITIALISED bytes (+ NUL), owned by
 *        @p pool, and hand back its WRITABLE bytes in @p *bytes: the mint API.
 * A caller fills ALL @p len bytes itself (a strided
 *        slice copy, a hex render, a case map) BEFORE the string is published
 *        as a value; once published a string is never written, so the shared
 *        layout's @c const bytes are never cast away ad hoc. Returns NULL on
 *        allocation failure (@p *bytes untouched).
 */
struct velo_lang_string *velo_lang_string_alloc(velo_lang_string_pool_t *pool,
                                                size_t len, char **bytes);

/**
 * @brief Mint an INTERNED string (DEC-533-4 (a)): @p len
 *        bytes copied from @p src (NULL when @p len is 0), owned by no pool
 *        (@c owner == NULL) -- a chunk's string literal, minted once at
 *        compile time and pushed by every evaluation of it. An owner of NULL
 *        reads as SHARED immutable: a copy-on-write never re-mints it, a pool
 *        rewind never frees it, and every core running the program reads it.
 *        It must outlive every value holding it, which the program does (a
 *        run's pools are freed before its program). Free with
 *        velo_lang_string_intern_free. NULL on allocation failure.
 */
struct velo_lang_string *velo_lang_string_intern(const char *src, size_t len);

/** @brief Free an interned string (NULL-safe). Debug builds assert that its
 *         bytes were never written after velo_lang_string_intern. */
void velo_lang_string_intern_free(struct velo_lang_string *s);

/**
 * @brief Unescape a `"…"` source lexeme (quotes included) into a freshly
 *        malloc'd, NUL-terminated buffer, applying backslash escapes (`\n` `\t`
 *        `\r` `\"` `\\`, `\xHH` per velo_lang_str_hex_escape; any other `\c`
 *        yields c -- the lexer refuses those). The caller frees @p *out.
 *        Returns false on allocation failure.
 */
bool velo_lang_string_unescape(const char *lexeme, size_t lexeme_len,
                               char **out, size_t *out_len);

/**
 * @brief A task docstring's description: the first line of the unescaped
 *        docstring @p doc (its `"…"` / `"""…"""` lexeme), or "" if @p doc is
 *        NULL. Freshly malloc'd + NUL-terminated (caller frees @p *out). This
 * is exactly what the compiler stores as `velo_task_info_t.description`, so
 *        both backends' reflection agrees. False on allocation failure.
 */
bool velo_lang_doc_description(const char *doc, uint32_t doc_len, char **out,
                               size_t *out_len);

/** @brief Concatenate @p a and @p b into a new pooled string, or NULL on OOM.
 */
struct velo_lang_string *
velo_lang_string_concat(velo_lang_string_pool_t *pool,
                        const struct velo_lang_string *a,
                        const struct velo_lang_string *b);

/**
 * @brief @p a repeated @p n times into a new pooled string, or NULL when the
 *        result does not fit or on OOM. A count of 0 or below gives "".
 */
struct velo_lang_string *
velo_lang_string_repeat(velo_lang_string_pool_t *pool,
                        const struct velo_lang_string *a, int64_t n);

/**
 * @brief The append of `s = s + piece`: the value velo_lang_string_concat
 *        gives, on a buffer consecutive appends share, so a run of them copies
 *        linearly. The rule and why it is sound are velo_cgstr_append's
 *        (cgobj.h): @p a keeps its bytes whoever holds it, because only the
 *        one string ending at one of the pool's open tails can extend that
 *        buffer, and it writes past its own end. NULL on allocation failure.
 */
struct velo_lang_string *
velo_lang_string_append(velo_lang_string_pool_t *pool,
                        const struct velo_lang_string *a,
                        const struct velo_lang_string *b);

/**
 * @brief Close @p pool's open tails: no byte past their starts is written
 *        again.
 *        Called before a child can reach the pool's strings.
 */
void velo_lang_string_tail_close(velo_lang_string_pool_t *pool);

/**
 * @brief @p s's bytes terminated for a C reader: in place when they already
 *        are, else a copy minted in @p pool. C may keep the pointer, so in
 *        place closes a tail ending @p s, in @p pool or a pool its tail chain
 *        links (velo_lang_string_pool_t.tail_peer). NULL on allocation
 *        failure.
 */
const char *velo_lang_string_cstr(velo_lang_string_pool_t *pool,
                                  const struct velo_lang_string *s);

/**
 * @brief The `str()` conversion: render @p v (int/float/bool/None/string) as a
 *        pooled string. @p kind is @p v's STATIC type kind, so it dispatches by
 *        type not the runtime tag (de-box D); only a CELL kind (any, var,
 *        error union) reads the tag. Returns NULL on allocation
 * failure or for a value kind with no text form (list/struct/future — the
 * checker rejects those).
 */
struct velo_lang_string *
velo_lang_string_from_value(velo_lang_string_pool_t *pool, velo_lang_value_t v,
                            velo_lang_type_kind_t kind);

/** Result of a numeric conversion (@ref velo_lang_value_to_int / _to_float). */
typedef enum velo_lang_conv {
    VELO_LANG_CONV_OK,         /**< Converted; @c *out is set. */
    VELO_LANG_CONV_BAD_KIND,   /**< The value kind has no numeric conversion. */
    VELO_LANG_CONV_BAD_STRING, /**< A string argument did not parse. */
    VELO_LANG_CONV_BAD_FLOAT   /**< A float that no int64 holds (NaN, +-inf,
                                    |x| >= 2^63): velo_lang_f2i said no
                                    the caller faults with
                                    VELO_LANG_FAULT_FLOAT_TO_INT. */
} velo_lang_conv_t;

/**
 * @brief The size unit ending the integer literal @p s (@p len bytes):
 *        `B`, `KB`, `MB`, `GB` or `TB` after a plain decimal digit run.
 *        A size takes no sign (`-4KB` is no size literal).
 *        Returns the unit's length, with the unit's bit shift (0, 10, 20,
 *        30 or 40) in @p shift; 0, with @p shift untouched, when @p s is no
 *        size literal.
 */
size_t velo_lang_size_suffix_shift(const char *s, size_t len, unsigned *shift);

/**
 * @brief Parse an integer *literal* @p s (@p len bytes, no sign) into @p out,
 *        honouring a `0x`/`0b`/`0o` base prefix (else base 10), or a size
 *        unit (`300KB` is 300 * 1024; velo_lang_size_suffix_shift). A prefixed
 *        (bit-pattern) value wraps into int64; a decimal (or a size) that
 *        exceeds int64 is an error. Returns false on
 *        empty/malformed/over-long/overflowing input.
 */
bool velo_lang_parse_int_literal(const char *s, size_t len, int64_t *out);

/**
 * @brief Parse a duration literal `[0-9]+(ms|us|ns|s)` (@p len bytes) into
 *        whole milliseconds (a `us`/`ns` value rounds UP, so a positive
 * duration is never 0). Returns false when the lexeme is malformed, the digit
 * run does not fit int64, or the value scaled to milliseconds (`s` is `* 1000`)
 * overflows int64. The ONE decoder: the checker, the VM compiler and the C
 * generator all call it, so they cannot disagree on a boundary.
 */
bool velo_lang_parse_duration_ms(const char *s, size_t len, int64_t *out);

/**
 * @brief Is @p s the SHAPE of a lexer-produced duration, `[0-9]+(ms|us|ns|s)`?
 *        Lets the checker tell a malformed (macro-built) lexeme from a range
 *        error.
 */
bool velo_lang_duration_shape_ok(const char *s, size_t len);

/**
 * @brief Is @p s the SHAPE of a lexer-produced float: digits, then a `.` and
 *        digits and/or an exponent `[eE][+-]?[0-9]+` (at least one of the
 *        two)? One leading `-` is accepted (macro-built text, as for an int
 *        literal). No `+`, space, `nan`, `inf` or hex float.
 */
bool velo_lang_float_shape_ok(const char *s, size_t len);

/**
 * @brief Parse a float literal (plain strtod syntax, one optional leading
 *        `-`) into @p out.
 *        Returns false when not velo_lang_float_shape_ok (any length is
 * accepted) or when the value overflows to infinity (`1e400`). Underflow
 * (`1e-400`) is accepted: it rounds to 0 or a denormal, identically in every
 *        backend's strtod/C-compiler.
 */
bool velo_lang_parse_float_literal(const char *s, size_t len, double *out);

/**
 * @brief Decode a char *literal* @p lexeme (@p len bytes, the surrounding `'…'`
 *        included) into its single Unicode code point @p out_cp. Honours the
 *        same escapes as @ref velo_lang_string_unescape plus `\'`. Returns
 * false when the body is empty, is not exactly one code point, or is malformed
 *        UTF-8 — the parser reports it, so every VELO_AST_CHAR node is valid
 * and the backends re-decode without re-validating.
 */
bool velo_lang_parse_char_literal(const char *lexeme, size_t len,
                                  int64_t *out_cp);

/**
 * @brief Decode a `b"…"` bytes *literal* @p lexeme (@p lexeme_len bytes, the
 *        `b"` prefix and closing `"` included) into a freshly malloc'd,
 *        NUL-terminated buffer @p *out of @p *out_len bytes (an embedded
 *        `\x00` survives: read the LENGTH). The ONE decoder for both backends
 *        and the parser (docs/bytes-design.md §6 / DEC-B-2):
 *          - the body is ASCII-only — a source byte >= 0x80 is an error (a
 *            non-ASCII byte is spelled `\xHH`, so the literal's value never
 *            depends on the source file's encoding);
 *          - escapes: `\n \t \r \0 \\ \" \xHH` (exactly two hex digits,
 *            either case); ANY other `\c` is an error — stricter than a str's
 *            "keep the char", since a byte string has no "probably meant the
 *            letter" reading;
 *          - a raw CR/CRLF in the body is NOT normalised (a str's universal-
 *            newline rule is a text rule).
 *        Returns false on a malformed body with @p *why set to a static
 *        message naming the rule (the parser reports it, so every
 *        VELO_AST_BYTES node is well-formed and the backends re-decode without
 *        re-validating), or on allocation failure with @p *why NULL. The
 *        caller frees @p *out on success.
 */
bool velo_lang_bytes_unescape(const char *lexeme, size_t lexeme_len, char **out,
                              size_t *out_len, const char **why);

/** `int(s, base)` for the str @p s: the span core's base parse (cgstr.h).
 *  VELO_LANG_CONV_BAD_STRING on a string or base that does not parse. */
velo_lang_conv_t velo_lang_str_to_int_base(const struct velo_lang_string *s,
                                           int64_t base, int64_t *out);

/**
 * @brief The `int()` conversion: int/float(truncate)/bool, or a parsed string.
 * @p kind is @p v's static type kind (de-box D); only a CELL kind (any, var,
 * error union) reads the runtime tag.
 */
velo_lang_conv_t velo_lang_value_to_int(velo_lang_value_t v,
                                        velo_lang_type_kind_t kind,
                                        int64_t *out);

/**
 * @brief The `float()` conversion: int/float/bool, or a parsed string. @p kind
 * is @p v's static type kind (de-box D); only a CELL kind (any, var, error
 * union) reads the tag.
 */
velo_lang_conv_t velo_lang_value_to_float(velo_lang_value_t v,
                                          velo_lang_type_kind_t kind,
                                          double *out);

/** @brief Free every string in @p pool and the pool's own array; resets it.
 *         NULL-safe. */
void velo_lang_string_pool_free(velo_lang_string_pool_t *pool);

/**
 * @brief Free every string minted at or after @p mark (pool
 *        positions `[mark, count)`) and set `count = mark`; @c cap and
 *        the pool's own array are KEPT. NULL-safe; a no-op when
 *        `mark >= count`.
 *
 * The scoped-pool rewind (velo/lang/scope_mark.h states the
 * mark/rewind contract once for all seven value pools). @p mark is a
 * `count` read earlier from the same pool; everything below it survives
 * byte-identical. The caller proves nothing minted past the mark is still
 * reachable — the rewind itself checks nothing.
 */
void velo_lang_string_pool_rewind(velo_lang_string_pool_t *pool, size_t mark);

/**
 * @brief Move @p s, a string @p pool minted at position @p at or after it, to
 *        position @p at (the string there takes its place), so a rewind to
 *        `at + 1` keeps it and frees the rest. A loop's CARRIED string
 *        survives the pass's rewind so, uncopied. Every open append tail
 *        over a string at or past @p at closes. False (nothing moved) when
 *        @p s is not among positions `[at, count)` or shares another
 *        string's bytes (an append's). NULL-safe.
 */
bool velo_lang_string_pool_place(velo_lang_string_pool_t *pool, size_t at,
                                 const struct velo_lang_string *s);

/**
 * @brief Move every string of @p from at or after position @p mark to the
 *        end of @p into, in order, owned by @p into from then on; @p from
 *        keeps `[0, mark)`. A rewind of @p into to a mark read before frees
 *        them, one read after keeps them: they count as minted now. An
 *        open tail of @p from is closed when a string that moves owns or
 *        shares its buffer; one entirely below @p mark stays open, as do
 *        @p into's. False on OOM (nothing moved). NULL-safe.
 *
 * The VM's per-call long-lived strings (escape.h VELO_LANG_LL_CALL) are
 * adopted this way into the task's string pool when the call returns.
 */
bool velo_lang_string_pool_adopt(velo_lang_string_pool_t *into,
                                 velo_lang_string_pool_t *from, size_t mark);

#endif /* VELO_LANG_STRING_H */
