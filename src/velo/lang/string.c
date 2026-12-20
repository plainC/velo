/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file string.c
 * @brief domain.velo string objects + per-run pool + escapes (see string.h).
 */

#include "velo/lang/string.h"

#include <assert.h>
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/hashkey.h"    /* velo_hash_fnv1a (the intern seal, unkeyed) */
#include "velo/lang/cgstr.h" /* the span core's numeric parse (int(s)/float(s)) */
#include "velo/lang/float_ops.h"   /* velo_lang_f2i (int(x) of a float) */
#include "velo/lang/formatlang.h"  /* velo_lang_float_shortest_repr */
#include "velo/lang/lexer_rules.h" /* velo_lang_str_hex_escape */
#include "velo/lang/slot.h"        /* velo_lang_slot_is_cell (conv_tag) */
#include "velo/lang/utf8.h"        /* velo_utf8_decode (char literal body) */
#include "velo/memory_budget.h"    /* the compile-time budget's wrappers */
#include "velo/memstats.h"

/* Register @p s into @p pool (taking ownership). Returns @p s, or NULL on OOM
 * (freeing @p s). */
static struct velo_lang_string *
pool_add(velo_lang_string_pool_t *pool, struct velo_lang_string *s)
{
    if (s == NULL) {
        return NULL;
    }
    if (pool->count == pool->cap) {
        size_t newcap = pool->cap == 0 ? 8 : pool->cap * 2;
        struct velo_lang_string **grown =
            (struct velo_lang_string **)velo_memory_budget_realloc(
                (void *)pool->items,
                newcap * sizeof(struct velo_lang_string *));
        if (grown == NULL) {
            /* one allocation: the object and its bytes */
            velo_memory_budget_free(s);
            return NULL;
        }
        pool->items = grown;
        pool->cap = newcap;
    }
    s->owner =
        pool; /* ownership/lifetime domain (deep-copy re-mints strings) */
    pool->items[pool->count++] = s;
    return s;
}

/* Allocate an uninitialised string object of @p len bytes (+1 NUL), handing
 * back its writable bytes in @p *bytes: the one place the shared layout's
 * const bytes are minted. ONE allocation (DEC-533-3 (a)): the bytes are the
 * flexible tail right after the object, so the pool free
 * (velo_lang_string_pool_rewind) and the interned-literal free release a string
 * with a single free() of the object. The tail starts at sizeof(struct
 * velo_lang_string), which is a multiple of the object's alignment, so nothing
 * after the bytes needs padding. @p extra reserves that many bytes after the
 * NUL, invisible to the string (the Debug seal of an interned literal,
 * velo_lang_string_intern; 0 everywhere else). */
static struct velo_lang_string *
string_alloc_extra(size_t len, size_t extra, bool intern, char **bytes)
{
    if (len > SIZE_MAX - sizeof(struct velo_lang_string) - 1 - extra) {
        return NULL;
    }
    size_t size = sizeof(struct velo_lang_string) + len + 1 + extra;
    /* An interned literal is freed by its chunk with plain free, so only a
     * pooled string is charged. */
    struct velo_lang_string *s =
        intern ? malloc(size) : velo_memory_budget_malloc(size);
    if (s == NULL) {
        return NULL;
    }
    char *buf = (char *)(s + 1);
    s->owner = NULL;
    s->body.velo__bytes = buf;
    s->body.velo__len = (int64_t)len;
    buf[len] = '\0';
    *bytes = buf;
    return s;
}

static struct velo_lang_string *
string_alloc(size_t len, char **bytes)
{
    return string_alloc_extra(len, 0, false, bytes);
}

/* The Debug seal of an interned literal: the hash of its
 * bytes, stored after the NUL at intern time and re-checked when the chunk
 * frees the literal -- a published literal is never written, and a path that
 * did write one (through a cast-away const) aborts a Debug run instead of
 * silently changing every later evaluation of that literal. */
#ifndef NDEBUG
enum { STRING_INTERN_SEAL = sizeof(int64_t) };
#else
enum { STRING_INTERN_SEAL = 0 };
#endif

struct velo_lang_string *
velo_lang_string_intern(const char *src, size_t len)
{
    char *bytes = NULL;
    struct velo_lang_string *s =
        string_alloc_extra(len, STRING_INTERN_SEAL, true, &bytes);
    if (s == NULL) {
        return NULL;
    }
    if (len > 0) {
        memcpy(bytes, src, len);
    }
#ifndef NDEBUG
    int64_t seal = velo_hash_fnv1a(bytes, len);
    memcpy(bytes + len + 1, &seal, sizeof(seal));
#endif
    return s; /* owner stays NULL: no pool's, never re-minted by a COW */
}

void
velo_lang_string_intern_free(struct velo_lang_string *s)
{
    if (s == NULL) {
        return;
    }
    assert(s->owner == NULL); /* an interned literal, not a pooled string */
#ifndef NDEBUG
    int64_t seal = 0;
    size_t len = velo_lang_str_len(s);
    memcpy(&seal, velo_lang_str_bytes(s) + len + 1, sizeof(seal));
    assert(velo_lang_str_bytes(s)[len] == '\0' &&
           seal == velo_hash_fnv1a(velo_lang_str_bytes(s), len) &&
           "an interned string literal was written after it was published");
#endif
    free(s);
}

struct velo_lang_string *
velo_lang_string_new(velo_lang_string_pool_t *pool, const char *src, size_t len)
{
    char *bytes = NULL;
    struct velo_lang_string *s = string_alloc(len, &bytes);
    if (s != NULL && len > 0) {
        memcpy(bytes, src, len);
    }
    return pool_add(pool, s);
}

struct velo_lang_string *
velo_lang_string_alloc(velo_lang_string_pool_t *pool, size_t len, char **bytes)
{
    char *buf = NULL;
    /* Not zeroed: every caller fills all @p len bytes before
     * publishing the string (the mint API's contract, string.h). */
    struct velo_lang_string *s = pool_add(pool, string_alloc(len, &buf));
    if (s != NULL) {
        *bytes = buf;
    }
    return s;
}

bool
velo_lang_string_unescape(const char *lexeme, size_t lexeme_len, char **out,
                          size_t *out_len)
{
    /* A raw string r"…" — auto-detected by the `r"` prefix, which is
     * unambiguous (a normal string starts `"`, and an f-string is desugared
     * away before it ever reaches here). Its body is copied VERBATIM: no escape
     * is decoded, so r"\d+" is the four bytes backslash-d-plus. The lexer
     * guarantees the matching `r"` … `"`, so the body is lexeme[2 .. len-1). */
    if (lexeme_len >= 3 && lexeme[0] == 'r' && lexeme[1] == '"') {
        /* >= 3, not >= 2: the shortest raw lexeme is `r""` (len 3, empty body).
         * Guarding on 2 would let a bare `r"` underflow body_len below to
         * SIZE_MAX — the lexer never produces one, but keep the branch
         * unreachable by CONSTRUCTION, not merely by the lexer's behaviour. */
        size_t body_len = lexeme_len - 3; /* drop the `r"` prefix and `"` */
        char *raw = malloc(body_len + 1);
        if (raw == NULL) {
            return false;
        }
        memcpy(raw, lexeme + 2, body_len);
        raw[body_len] = '\0';
        *out = raw;
        *out_len = body_len;
        return true;
    }
    /* Strip the surrounding quotes: three for a triple-quoted `"""…"""`
     * (multi-line), one otherwise. The lexer guarantees a matched pair. */
    size_t q = (lexeme_len >= 6 && lexeme[0] == '"' && lexeme[1] == '"' &&
                lexeme[2] == '"')
                   ? 3
                   : 1;
    const char *p = lexeme + q;
    const char *end = lexeme + lexeme_len - q;
    char *bytes =
        malloc(lexeme_len > 0 ? lexeme_len : 1); /* upper bound + NUL */
    if (bytes == NULL) {
        return false;
    }
    size_t n = 0;
    while (p < end) {
        char c = *p++;
        /* Universal newlines: a raw CRLF / lone CR in the content (a triple-
         * quoted string on a Windows checkout) normalizes to LF, so a string's
         * value — and a docstring's first line — is the same regardless of the
         * checkout's line endings. An explicit `\r` escape (below) is kept. */
        if (c == '\r') {
            if (p < end && *p == '\n') {
                p++;
            }
            bytes[n++] = '\n';
            continue;
        }
        if (c == '\\' && p < end) {
            char e = *p++;
            switch (e) {
            case 'n':
                c = '\n';
                break;
            case 't':
                c = '\t';
                break;
            case 'r':
                c = '\r';
                break;
            case '\\':
                c = '\\';
                break;
            case '"':
                c = '"';
                break;
            case 'x': {
                /* `\xHH`. A malformed one is refused by the
                 * lexer; a lexeme that bypassed it keeps the old reading
                 * (`x`), like every other unknown escape. HH is a CODE POINT:
                 * 0x80-0xff is its two-byte UTF-8 sequence,
                 * so a str stays valid UTF-8 (`bytes` is `b"..\xff"`). */
                int v = velo_lang_str_hex_escape(p, (size_t)(end - p));
                if (v < 0) {
                    c = e;
                    break;
                }
                p += 2;
                char enc[4];
                int w = velo_utf8_encode(v, enc);
                for (int k = 0; k < w; k++) {
                    bytes[n++] = enc[k]; /* w is 1 or 2 for U+0000-U+00FF */
                }
                continue;
            }
            default:
                c = e; /* unknown escape: keep the escaped char literally */
                break;
            }
        }
        bytes[n++] = c;
    }
    bytes[n] = '\0';
    *out = bytes;
    *out_len = n;
    return true;
}

bool
velo_lang_parse_char_literal(const char *lexeme, size_t len, int64_t *out_cp)
{
    /* The lexer guarantees a matched `'…'` pair. Strip the quotes; an empty
     * body
     * ('') is rejected below. Unlike velo_lang_string_unescape this does NOT
     * normalize a raw CR to LF — a char is one code point, so a literal
     * carriage return decodes verbatim to U+000D; both backends share this one
     * decoder, so parity holds regardless. */
    if (len < 2 || lexeme[0] != '\'' || lexeme[len - 1] != '\'') {
        return false;
    }
    const char *p = lexeme + 1;
    const char *end = lexeme + len - 1;
    if (p >= end) {
        return false; /* '' — a char is exactly one code point, not zero */
    }
    int64_t cp;
    if (*p == '\\') {
        p++;
        if (p >= end) {
            return false; /* a lone trailing backslash */
        }
        char e = *p++;
        /* The string escapes, plus `\'` for the char delimiter. The lexer
         * refuses any other escape, so `default:` is defensive only. */
        switch (e) {
        case 'n':
            cp = '\n';
            break;
        case 't':
            cp = '\t';
            break;
        case 'r':
            cp = '\r';
            break;
        case '\\':
            cp = '\\';
            break;
        case '\'':
            cp = '\'';
            break;
        case '"':
            cp = '"';
            break;
        case 'x': {
            /* `\xHH`: the code point U+00HH. A malformed one
             * is refused by the lexer; here it is not a char. */
            int v = velo_lang_str_hex_escape(p, (size_t)(end - p));
            if (v < 0) {
                return false;
            }
            cp = v;
            p += 2;
            break;
        }
        default:
            cp = (unsigned char)e;
            break;
        }
    } else {
        int adv = velo_utf8_decode(p, (size_t)(end - p), 0, &cp);
        if (adv == 0) {
            return false; /* malformed UTF-8 */
        }
        p += adv;
    }
    if (p != end) {
        return false; /* more than one code point */
    }
    *out_cp = cp;
    return true;
}

bool
velo_lang_bytes_unescape(const char *lexeme, size_t lexeme_len, char **out,
                         size_t *out_len, const char **why)
{
    *why = NULL;
    /* The lexer guarantees the `b"` … `"` shape (the shortest lexeme is
     * `b""`, length 3); guard on it by construction anyway, as the raw-string
     * decoder does, so no caller can underflow the body length. */
    if (lexeme_len < 3 || lexeme[0] != 'b' || lexeme[1] != '"' ||
        lexeme[lexeme_len - 1] != '"') {
        *why = "malformed bytes literal";
        return false;
    }
    const char *p = lexeme + 2;
    const char *end = lexeme + lexeme_len - 1;
    char *bytes = malloc(lexeme_len); /* upper bound (every escape shrinks) */
    if (bytes == NULL) {
        return false;
    }
    size_t n = 0;
    while (p < end) {
        unsigned char c = (unsigned char)*p++;
        if (c >= 0x80) {
            free(bytes);
            *why = "a bytes literal is ASCII; spell a non-ASCII byte as \\xHH";
            return false;
        }
        if (c != '\\') {
            bytes[n++] = (char)c;
            continue;
        }
        if (p >= end) {
            /* Unreachable through the lexer (its rule pairs every backslash
             * with the byte after it), kept so the decoder is total. */
            free(bytes);
            *why = "a bytes literal ends in a lone backslash";
            return false;
        }
        char e = *p++;
        switch (e) {
        case 'n':
            bytes[n++] = '\n';
            break;
        case 't':
            bytes[n++] = '\t';
            break;
        case 'r':
            bytes[n++] = '\r';
            break;
        case '0':
            bytes[n++] = '\0';
            break;
        case '\\':
            bytes[n++] = '\\';
            break;
        case '"':
            bytes[n++] = '"';
            break;
        case 'x': {
            int v = velo_lang_str_hex_escape(p, (size_t)(end - p));
            if (v < 0) {
                free(bytes);
                *why = "\\x in a bytes literal needs exactly two hex digits";
                return false;
            }
            bytes[n++] = (char)(unsigned char)v;
            p += 2;
            break;
        }
        default:
            free(bytes);
            *why = "unknown escape in a bytes literal (only \\n \\t \\r \\0 "
                   "\\\\ \\\" \\xHH)";
            return false;
        }
    }
    bytes[n] = '\0';
    *out = bytes;
    *out_len = n;
    return true;
}

bool
velo_lang_doc_description(const char *doc, uint32_t doc_len, char **out,
                          size_t *out_len)
{
    if (doc == NULL) {
        *out = calloc(1, 1); /* no docstring -> "" */
        *out_len = 0;
        return *out != NULL;
    }
    char *full = NULL;
    size_t n = 0;
    if (!velo_lang_string_unescape(doc, doc_len, &full, &n)) {
        return false;
    }
    char *nl = memchr(full, '\n', n); /* description = the first line */
    if (nl != NULL) {
        *nl = '\0';
        n = (size_t)(nl - full);
    }
    *out = full;
    *out_len = n;
    return true;
}

struct velo_lang_string *
velo_lang_string_concat(velo_lang_string_pool_t *pool,
                        const struct velo_lang_string *a,
                        const struct velo_lang_string *b)
{
    size_t alen = velo_lang_str_len(a);
    size_t blen = velo_lang_str_len(b);
    char *bytes = NULL;
    struct velo_lang_string *s = string_alloc(alen + blen, &bytes);
    if (s == NULL) {
        return NULL;
    }
    if (alen > 0) {
        memcpy(bytes, velo_lang_str_bytes(a), alen);
    }
    if (blen > 0) {
        memcpy(bytes + alen, velo_lang_str_bytes(b), blen);
    }
    return pool_add(pool, s);
}

struct velo_lang_string *
velo_lang_string_repeat(velo_lang_string_pool_t *pool,
                        const struct velo_lang_string *a, int64_t n)
{
    size_t alen = velo_lang_str_len(a);
    size_t count = n > 0 ? (size_t)n : 0;
    if (!velo_lang_repeat_fits((int64_t)alen, n)) {
        return NULL;
    }
    char *out = NULL;
    struct velo_lang_string *s =
        velo_lang_string_alloc(pool, alen * count, &out);
    if (s == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < count && alen > 0; i++) {
        memcpy(out + i * alen, velo_lang_str_bytes(a), alen);
    }
    return s;
}

/* The open tails are a prefix of pool->tails, most recently used first:
 * velo_arena_t's rule (arena.c), over strings. */

/* The slot of the open tail starting exactly at @p at, or -1. */
static int
tails_find(const velo_lang_string_pool_t *pool, const char *at)
{
    for (int i = 0;
         i < VELO_CONFIG_APPEND_TAILS && pool->tails[i].limit != NULL; i++) {
        if (pool->tails[i].at == at) {
            return i;
        }
    }
    return -1;
}

/* Move slot @p i to the front, the slots before it one back. */
static void
tails_to_front(velo_lang_string_pool_t *pool, int i)
{
    velo_lang_string_tail_t moved = pool->tails[i];
    for (; i > 0; i--) {
        pool->tails[i] = pool->tails[i - 1];
    }
    pool->tails[0] = moved;
}

/* Close slot @p i, the open slots after it one forward. */
static void
tails_drop(velo_lang_string_pool_t *pool, int i)
{
    for (; i + 1 < VELO_CONFIG_APPEND_TAILS && pool->tails[i + 1].limit != NULL;
         i++) {
        pool->tails[i] = pool->tails[i + 1];
    }
    pool->tails[i].at = NULL;
    pool->tails[i].limit = NULL;
    pool->tails[i].item = 0;
    pool->tails[i].last = 0;
}

/* Open a tail at the front, in the first closed slot's place, else the least
 * recently used one's. */
static void
tails_open(velo_lang_string_pool_t *pool, char *at, char *limit, size_t item)
{
    int i = 0;
    while (i < VELO_CONFIG_APPEND_TAILS - 1 && pool->tails[i].limit != NULL) {
        i++;
    }
    tails_to_front(pool, i);
    pool->tails[0].at = at;
    pool->tails[0].limit = limit;
    pool->tails[0].item = item;
    pool->tails[0].last = item;
}

/* Mint the string @p a + @p b over the open tail in slot 0, which ends @p a.
 * The new object carries no bytes of its own: they are in the tail's
 * buffer. */
static struct velo_lang_string *
string_extend(velo_lang_string_pool_t *pool, const struct velo_lang_string *a,
              const struct velo_lang_string *b)
{
    size_t blen = velo_lang_str_len(b);
    struct velo_lang_string *s = velo_memory_budget_malloc(sizeof *s);
    if (s == NULL) {
        return NULL;
    }
    s->owner = NULL;
    s->body.velo__bytes = velo_lang_str_bytes(a);
    s->body.velo__len = (int64_t)velo_lang_str_len(a) + (int64_t)blen;
    if (pool_add(pool, s) == NULL) {
        return NULL;
    }
    velo_lang_string_tail_t *tail = &pool->tails[0];
    tail->last = pool->count - 1;
    if (blen > 0) {
        memcpy(tail->at, velo_lang_str_bytes(b), blen);
    }
    tail->at += blen;
    *tail->at = '\0';
    return s;
}

struct velo_lang_string *
velo_lang_string_append(velo_lang_string_pool_t *pool,
                        const struct velo_lang_string *a,
                        const struct velo_lang_string *b)
{
    size_t alen = velo_lang_str_len(a);
    size_t blen = velo_lang_str_len(b);
    const char *end = velo_lang_str_bytes(a) + alen;
    int i = tails_find(pool, end);
    if (i >= 0 && (size_t)(pool->tails[i].limit - pool->tails[i].at) >= blen) {
        if (i > 0) {
            tails_to_front(pool, i);
        }
        return string_extend(pool, a, b);
    }
    /* A first append copies exactly, an append that filled its buffer
     * doubles: velo_cgstr_append's policy. The new string owns the buffer. */
    size_t n = alen + blen;
    size_t cap = i >= 0 && n <= SIZE_MAX / 2 ? n * 2 : n;
    if (i >= 0) {
        tails_drop(pool, i); /* spent: its slot goes to the new buffer */
    }
    char *bytes = NULL;
    struct velo_lang_string *s = pool_add(pool, string_alloc(cap, &bytes));
    if (s == NULL) {
        return NULL;
    }
    if (alen > 0) {
        memcpy(bytes, velo_lang_str_bytes(a), alen);
    }
    if (blen > 0) {
        memcpy(bytes + alen, velo_lang_str_bytes(b), blen);
    }
    bytes[n] = '\0';
    s->body.velo__len = (int64_t)n;
    tails_open(pool, bytes + n, bytes + cap, pool->count - 1);
    return s;
}

void
velo_lang_string_tail_close(velo_lang_string_pool_t *pool)
{
    for (int i = 0; i < VELO_CONFIG_APPEND_TAILS; i++) {
        pool->tails[i].at = NULL;
        pool->tails[i].limit = NULL;
        pool->tails[i].item = 0;
        pool->tails[i].last = 0;
    }
}

const char *
velo_lang_string_cstr(velo_lang_string_pool_t *pool,
                      const struct velo_lang_string *s)
{
    const char *bytes = velo_lang_str_bytes(s);
    size_t len = velo_lang_str_len(s);
    if (bytes[len] == '\0') {
        /* C may keep the pointer: close the tail ending it, in @p pool or a
         * pool its tail chain links (a long-lived one) */
        for (velo_lang_string_pool_t *p = pool; p != NULL; p = p->tail_peer) {
            int i = tails_find(p, bytes + len);
            if (i >= 0) {
                tails_drop(p, i);
            }
        }
        return bytes;
    }
    struct velo_lang_string *copy = velo_lang_string_new(pool, bytes, len);
    return copy != NULL ? velo_lang_str_bytes(copy) : NULL;
}

/* Terminated bytes for a `_cstr` parse of @p s: in place when they already are,
 * else a copy in @p *scratch, which the caller frees. NULL on OOM. */
static const char *
terminated_for_parse(const struct velo_lang_string *s, char **scratch)
{
    const char *bytes = velo_lang_str_bytes(s);
    size_t len = velo_lang_str_len(s);
    *scratch = NULL;
    if (bytes[len] == '\0') {
        return bytes;
    }
    *scratch = len < (size_t)INT64_MAX ? malloc(len + 1) : NULL;
    if (*scratch == NULL) {
        return NULL;
    }
    memcpy(*scratch, bytes, len);
    (*scratch)[len] = '\0';
    return *scratch;
}

/* The scalar VALUE tag a conversion should read, from the operand's STATIC
 * @p kind (de-box D; total): int-like (int, enum,
 * char) -> INT, float -> FLOAT, bool -> BOOL, none -> NONE, str/bytes ->
 * STRING. A compound static kind (struct, list, a handle, ...) has no
 * conversion, so only its None -- the NULL object -- reads as NONE; the
 * STRUCT answer stands for "a compound", which every caller's switch
 * refuses. A CELL kind's operand is a view of its cell (DEC-72-S5-1): the
 * cell's tag is the answer -- real data, read only there
 * -- and @p *v becomes the cell's payload, so the caller's arm reads it as
 * that tag says. */
static velo_lang_value_kind_t
conv_tag(velo_lang_type_kind_t kind, velo_lang_value_t *v)
{
    if (velo_lang_slot_is_cell(kind)) {
        const velo_lang_cell_t *vc = velo_lang_view_cell(*v);
        if (vc == NULL) {
            return VELO_LANG_NONE;
        }
        velo_lang_cell_t c = *vc;
        *v = velo_lang_cell_payload(c);
        velo_lang_value_kind_t tag = VELO_LANG_CELL_TAG_READ(c);
        if (tag == VELO_LANG_STRUCT && v->as.strct == NULL) {
            return VELO_LANG_NONE;
        }
        return tag;
    }
    switch (kind) {
    case VELO_LT_INT:
    case VELO_LT_ENUM:
    case VELO_LT_CHAR:
        return VELO_LANG_INT;
    case VELO_LT_FLOAT:
        return VELO_LANG_FLOAT;
    case VELO_LT_BOOL:
        return VELO_LANG_BOOL;
    case VELO_LT_NONE:
        return VELO_LANG_NONE;
    case VELO_LT_STRING:
    case VELO_LT_BYTES:
        return VELO_LANG_STRING;
    default:
        return v->as.obj == NULL ? VELO_LANG_NONE : VELO_LANG_STRUCT;
    }
}

struct velo_lang_string *
velo_lang_string_from_value(velo_lang_string_pool_t *pool, velo_lang_value_t v,
                            velo_lang_type_kind_t kind)
{
    char buf[64];
    switch (conv_tag(kind, &v)) {
    case VELO_LANG_INT:
        return velo_lang_string_new(
            pool, buf,
            (size_t)snprintf(buf, sizeof(buf), "%lld", (long long)v.as.i));
    case VELO_LANG_FLOAT: {
        /* str(x)'s SHORTEST ROUND-TRIP rendering, through the
         * one function velo_lang_render_slot (render.h) and the C backend's
         * velo_cgstr_from_f64 also calls (formatlang.h) —
         * never a second copy of "%g" here. */
        long n = velo_lang_float_shortest_repr(buf, sizeof(buf), v.as.f);
        return velo_lang_string_new(pool, buf, n < 0 ? 0 : (size_t)n);
    }
    case VELO_LANG_BOOL:
        return v.as.b ? velo_lang_string_new(pool, "True", 4)
                      : velo_lang_string_new(pool, "False", 5);
    case VELO_LANG_NONE:
        return velo_lang_string_new(pool, "None", 4);
    case VELO_LANG_STRING:
        return velo_lang_string_new(pool, velo_lang_str_bytes(v.as.str),
                                    velo_lang_str_len(v.as.str));
    default:
        return NULL; /* list/struct/future have no text form (checker rejects)
                      */
    }
}

size_t
velo_lang_size_suffix_shift(const char *s, size_t len, unsigned *shift)
{
    static const struct {
        char unit[3];
        unsigned shift;
    } units[] = {{"KB", 10}, {"MB", 20}, {"GB", 30}, {"TB", 40}, {"B", 0}};
    for (size_t u = 0; u < sizeof units / sizeof units[0]; u++) {
        size_t ulen = strlen(units[u].unit);
        if (len <= ulen || memcmp(s + len - ulen, units[u].unit, ulen) != 0) {
            continue;
        }
        /* The digits before the unit: a plain decimal run only, so a hex
         * literal ending in a B digit (0x1B) is no size. */
        for (size_t k = 0; k < len - ulen; k++) {
            if (s[k] < '0' || s[k] > '9') {
                return 0;
            }
        }
        *shift = units[u].shift;
        return ulen;
    }
    return 0;
}

bool
velo_lang_parse_int_literal(const char *s, size_t len, int64_t *out)
{
    unsigned shift = 0;
    size_t unit = velo_lang_size_suffix_shift(s, len, &shift);
    if (unit > 0) {
        int64_t n = 0;
        if (!velo_lang_parse_int_literal(s, len - unit, &n) ||
            n > (INT64_MAX >> shift)) {
            return false;
        }
        *out = n << shift;
        return true;
    }
    /* Room for the widest legal lexeme: 0b + 64 binary digits (66). A longer
     * one is refused (only a literal padded with leading zeros could still
     * fit). */
    char buf[96];
    if (len == 0 || len >= sizeof(buf)) {
        return false;
    }
    memcpy(buf, s, len);
    buf[len] = '\0';
    int base = 10;
    const char *p = buf;
    if (len >= 2 && buf[0] == '0') {
        char c = buf[1];
        if (c == 'x' || c == 'X') {
            base = 16;
            p = buf + 2;
        } else if (c == 'b' || c == 'B') {
            base = 2;
            p = buf + 2;
        } else if (c == 'o' || c == 'O') {
            base = 8;
            p = buf + 2;
        }
    }
    errno = 0;
    char *end = NULL;
    if (base == 10) {
        /* A decimal literal that does not fit a signed 64-bit int is an error
         * (there is no bignum) — strtoll flags it via ERANGE. */
        long long v = strtoll(p, &end, 10);
        if (errno != 0 || end == p || *end != '\0') {
            return false;
        }
        *out = (int64_t)v;
        return true;
    }
    /* A prefixed literal is a bit pattern: a full-width value (e.g.
     * 0xffffffffffffffff) wraps into int64; only >64 bits (ERANGE) is an error.
     */
    unsigned long long v = strtoull(p, &end, base);
    if (errno != 0 || end == p || *end != '\0') {
        return false;
    }
    *out = (int64_t)v;
    return true;
}

bool
velo_lang_duration_shape_ok(const char *s, size_t len)
{
    size_t i = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        i++;
    }
    if (i == 0) {
        return false;
    }
    size_t ulen = len - i;
    const char *u = s + i;
    return (ulen == 1 && u[0] == 's') ||
           (ulen == 2 && u[1] == 's' &&
            (u[0] == 'm' || u[0] == 'u' || u[0] == 'n'));
}

bool
velo_lang_float_shape_ok(const char *s, size_t len)
{
    size_t i = 0;
    size_t d = 0;
    /* One leading '-' (macro-built text, `Float("-2.5")`): the
     * lexer never produces it, but an integer text may carry one
     * (velo_lang_parse_int_literal), so the two literal kinds agree. */
    if (len > 0 && s[0] == '-') {
        i++;
    }
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        i++;
        d++;
    }
    if (d == 0) {
        return false;
    }
    bool seen = false;
    if (i < len && s[i] == '.') {
        i++;
        d = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            i++;
            d++;
        }
        if (d == 0) {
            return false;
        }
        seen = true;
    }
    if (i < len && (s[i] == 'e' || s[i] == 'E')) {
        i++;
        if (i < len && (s[i] == '+' || s[i] == '-')) {
            i++;
        }
        d = 0;
        while (i < len && s[i] >= '0' && s[i] <= '9') {
            i++;
            d++;
        }
        if (d == 0) {
            return false;
        }
        seen = true;
    }
    return seen && i == len;
}

bool
velo_lang_parse_duration_ms(const char *s, size_t len, int64_t *out)
{
    size_t i = 0;
    while (i < len && s[i] >= '0' && s[i] <= '9') {
        i++;
    }
    int64_t num = 0;
    if (i == 0 || i == len || !velo_lang_parse_int_literal(s, i, &num)) {
        return false;
    }
    const char *unit = s + i;
    size_t ulen = len - i;
    if (ulen == 1 && unit[0] == 's') {
        if (num > INT64_MAX / 1000) {
            return false;
        }
        *out = num * 1000;
    } else if (ulen == 2 && unit[0] == 'm' && unit[1] == 's') {
        *out = num;
    } else if (ulen == 2 && unit[0] == 'u' && unit[1] == 's') {
        /* Rounded UP: a positive duration never becomes 0 ms, which a
         * deadline reads as a fault or a poll. */
        *out = num / 1000 + (num % 1000 != 0 ? 1 : 0);
    } else if (ulen == 2 && unit[0] == 'n' && unit[1] == 's') {
        *out = num / 1000000 + (num % 1000000 != 0 ? 1 : 0);
    } else {
        return false;
    }
    return true;
}

bool
velo_lang_parse_float_literal(const char *s, size_t len, double *out)
{
    if (!velo_lang_float_shape_ok(s, len)) {
        return false;
    }
    /* No length cap: strtod rounds a long mantissa correctly, and so does the
     * C compiler on the emitted lexeme. Short literals use the stack. */
    char stack[128];
    char *buf = stack;
    if (len >= sizeof(stack)) {
        buf = malloc(len + 1);
        if (buf == NULL) {
            return false;
        }
    }
    memcpy(buf, s, len);
    buf[len] = '\0';
    char *end = NULL;
    double v = strtod(buf, &end);
    bool ok = *end == '\0' && end != buf && !isinf(v);
    if (buf != stack) {
        free(buf);
    }
    if (ok) {
        *out = v;
    }
    return ok;
}

velo_lang_conv_t
velo_lang_value_to_int(velo_lang_value_t v, velo_lang_type_kind_t kind,
                       int64_t *out)
{
    switch (conv_tag(kind, &v)) {
    case VELO_LANG_INT:
        *out = v.as.i;
        return VELO_LANG_CONV_OK;
    case VELO_LANG_FLOAT: {
        /* The ONE float -> int rule (velo_lang_f2i, float_ops.h):
         * truncate toward zero when an int64 holds it, else BAD_FLOAT -- the
         * raw cast was C UB for nan/inf/|x| >= 2^63, and the native emitter
         * calls the same helper through velo_cgf2i. */
        int ok = 0;
        int64_t i = velo_lang_f2i(v.as.f, &ok);
        if (!ok) {
            return VELO_LANG_CONV_BAD_FLOAT;
        }
        *out = i;
        return VELO_LANG_CONV_OK;
    }
    case VELO_LANG_BOOL:
        *out = v.as.b ? 1 : 0;
        return VELO_LANG_CONV_OK;
    case VELO_LANG_STRING: {
        /* The span core's parse (cgstr.h), the one native and the checker
         * call. */
        char *scratch = NULL;
        const char *cs = terminated_for_parse(v.as.str, &scratch);
        bool ok =
            cs != NULL && velo_cgstr_cstr_parse_i64(
                              cs, (int64_t)velo_lang_str_len(v.as.str), out);
        free(scratch);
        return ok ? VELO_LANG_CONV_OK : VELO_LANG_CONV_BAD_STRING;
    }
    default:
        return VELO_LANG_CONV_BAD_KIND;
    }
}

velo_lang_conv_t
velo_lang_str_to_int_base(const struct velo_lang_string *s, int64_t base,
                          int64_t *out)
{
    char *scratch = NULL;
    const char *cs = terminated_for_parse(s, &scratch);
    bool ok = cs != NULL && velo_cgstr_cstr_parse_i64_base(
                                cs, (int64_t)velo_lang_str_len(s), base, out);
    free(scratch);
    return ok ? VELO_LANG_CONV_OK : VELO_LANG_CONV_BAD_STRING;
}

velo_lang_conv_t
velo_lang_value_to_float(velo_lang_value_t v, velo_lang_type_kind_t kind,
                         double *out)
{
    switch (conv_tag(kind, &v)) {
    case VELO_LANG_INT:
        *out = (double)v.as.i;
        return VELO_LANG_CONV_OK;
    case VELO_LANG_FLOAT:
        *out = v.as.f;
        return VELO_LANG_CONV_OK;
    case VELO_LANG_BOOL:
        *out = v.as.b ? 1.0 : 0.0;
        return VELO_LANG_CONV_OK;
    case VELO_LANG_STRING: {
        /* The span core's parse (cgstr.h), ERANGE rule included (a subnormal
         * parses). */
        char *scratch = NULL;
        const char *cs = terminated_for_parse(v.as.str, &scratch);
        bool ok =
            cs != NULL && velo_cgstr_cstr_parse_f64(
                              cs, (int64_t)velo_lang_str_len(v.as.str), out);
        free(scratch);
        return ok ? VELO_LANG_CONV_OK : VELO_LANG_CONV_BAD_STRING;
    }
    default:
        return VELO_LANG_CONV_BAD_KIND;
    }
}

void
velo_lang_string_pool_rewind(velo_lang_string_pool_t *pool, size_t mark)
{
    if (pool == NULL) {
        return;
    }
    velo_memstats_pool_sample(VELO_MEMSTATS_STRING, pool->count, pool->cap);
    for (size_t i = mark; i < pool->count; i++) {
        /* Never an interned literal (owner NULL, freed by its chunk). */
        assert(pool->items[i]->owner == pool);
        /* The pool owns what it minted; the bytes are the object's tail
         * (string_alloc, one allocation). */
        velo_memory_budget_free(pool->items[i]);
    }
    if (mark < pool->count) {
        pool->count = mark;
        /* the tails over the buffers it freed */
        for (int i = VELO_CONFIG_APPEND_TAILS - 1; i >= 0; i--) {
            if (pool->tails[i].limit != NULL && pool->tails[i].item >= mark) {
                tails_drop(pool, i);
            }
        }
    }
}

bool
velo_lang_string_pool_place(velo_lang_string_pool_t *pool, size_t at,
                            const struct velo_lang_string *s)
{
    /* only a string whose bytes are its own tail (string_alloc): one that
     * shares another's buffer would lose it to the rewind */
    if (pool == NULL || s == NULL ||
        s->body.velo__bytes != (const char *)(s + 1)) {
        return false;
    }
    for (size_t i = pool->count; i > at; i--) {
        if (pool->items[i - 1] != s) {
            continue;
        }
        size_t j = i - 1;
        struct velo_lang_string *t = pool->items[at];
        pool->items[at] = pool->items[j];
        pool->items[j] = t;
        /* a tail over a moved string, or one whose bytes later strings
         * share, closes: the rewind frees those strings */
        for (int k = VELO_CONFIG_APPEND_TAILS - 1; k >= 0; k--) {
            if (pool->tails[k].limit != NULL &&
                (pool->tails[k].item >= at || pool->tails[k].last >= at)) {
                tails_drop(pool, k);
            }
        }
        return true;
    }
    return false;
}

bool
velo_lang_string_pool_adopt(velo_lang_string_pool_t *into,
                            velo_lang_string_pool_t *from, size_t mark)
{
    if (into == NULL || from == NULL || mark >= from->count) {
        return true;
    }
    size_t n = from->count - mark;
    if (into->cap - into->count < n) {
        size_t newcap = into->cap == 0 ? 8 : into->cap;
        while (newcap - into->count < n) {
            newcap *= 2;
        }
        struct velo_lang_string **grown =
            (struct velo_lang_string **)velo_memory_budget_realloc(
                (void *)into->items,
                newcap * sizeof(struct velo_lang_string *));
        if (grown == NULL) {
            return false;
        }
        into->items = grown;
        into->cap = newcap;
    }
    /* A string an append minted over an open tail shares the bytes of an
     * older one; the order is kept, so the buffer's owner stays below it.
     * @p into's own tail stays open: its owner stays below what joins it.
     * A tail of @p from that no moving string owns or shares stays open
     * (an outer frame's buffer, appended to around an inner call). */
    for (int i = VELO_CONFIG_APPEND_TAILS - 1; i >= 0; i--) {
        if (from->tails[i].limit != NULL &&
            (from->tails[i].item >= mark || from->tails[i].last >= mark)) {
            tails_drop(from, i);
        }
    }
    for (size_t i = mark; i < from->count; i++) {
        from->items[i]->owner = into;
        into->items[into->count++] = from->items[i];
    }
    from->count = mark;
    return true;
}

void
velo_lang_string_pool_free(velo_lang_string_pool_t *pool)
{
    if (pool == NULL) {
        return;
    }
    velo_lang_string_pool_rewind(pool, 0);
    velo_memory_budget_free((void *)pool->items);
    pool->items = NULL;
    pool->count = 0;
    pool->cap = 0;
}
