/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/lang/section_gc.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- the scanner -------------------------------------------------------- */

typedef enum {
    GC_TK_END,
    GC_TK_IDENT,
    GC_TK_PUNCT,
    GC_TK_DIRECTIVE /* a `#` first on its line */
} gc_tk_kind_t;

typedef struct {
    gc_tk_kind_t kind;
    size_t start;
    size_t len;
} gc_tk_t;

typedef struct {
    const char *s;
    size_t pos;
    size_t end;
    bool bol; /* nothing but blanks since the last newline */
} gc_lx_t;

static bool
gc_id_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool
gc_id_char(char c)
{
    return gc_id_start(c) || (c >= '0' && c <= '9');
}

static bool
gc_digit(char c)
{
    return c >= '0' && c <= '9';
}

/* Skip a quoted literal opened at lx->pos (a string or a char): to the
 * unescaped closing @p q, or the end of the line (an unterminated one). */
static void
gc_skip_quoted(gc_lx_t *lx, char q)
{
    lx->pos++;
    while (lx->pos < lx->end) {
        char c = lx->s[lx->pos];
        if (c == '\\' && lx->pos + 1 < lx->end) {
            lx->pos += 2;
            continue;
        }
        if (c == '\n') {
            return;
        }
        lx->pos++;
        if (c == q) {
            return;
        }
    }
}

/* The next token: identifiers and single punctuators. Comments, string and
 * char literals and pp-numbers are skipped whole, so an identifier inside one
 * is never reported. */
static gc_tk_t
gc_lex(gc_lx_t *lx)
{
    const char *s = lx->s;
    while (lx->pos < lx->end) {
        char c = s[lx->pos];
        if (c == '\n') {
            lx->bol = true;
            lx->pos++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v') {
            lx->pos++;
            continue;
        }
        if (c == '\\' && lx->pos + 1 < lx->end && s[lx->pos + 1] == '\n') {
            lx->pos += 2; /* a line splice */
            continue;
        }
        if (c == '/' && lx->pos + 1 < lx->end && s[lx->pos + 1] == '/') {
            while (lx->pos < lx->end && s[lx->pos] != '\n') {
                lx->pos++;
            }
            continue;
        }
        if (c == '/' && lx->pos + 1 < lx->end && s[lx->pos + 1] == '*') {
            lx->pos += 2;
            while (lx->pos < lx->end &&
                   !(s[lx->pos] == '*' && lx->pos + 1 < lx->end &&
                     s[lx->pos + 1] == '/')) {
                lx->pos++;
            }
            lx->pos = lx->pos < lx->end ? lx->pos + 2 : lx->end;
            continue;
        }
        bool bol = lx->bol;
        lx->bol = false;
        if (c == '"' || c == '\'') {
            gc_skip_quoted(lx, c);
            continue;
        }
        size_t start = lx->pos;
        if (gc_digit(c) ||
            (c == '.' && lx->pos + 1 < lx->end && gc_digit(s[lx->pos + 1]))) {
            /* A pp-number (`0x1fULL`, `1e-9`): its letters are no name. */
            lx->pos++;
            while (lx->pos < lx->end) {
                char d = s[lx->pos];
                char p = s[lx->pos - 1];
                if (gc_id_char(d) || d == '.' ||
                    ((d == '+' || d == '-') &&
                     (p == 'e' || p == 'E' || p == 'p' || p == 'P'))) {
                    lx->pos++;
                    continue;
                }
                break;
            }
            continue;
        }
        if (gc_id_start(c)) {
            while (lx->pos < lx->end && gc_id_char(s[lx->pos])) {
                lx->pos++;
            }
            return (gc_tk_t){GC_TK_IDENT, start, lx->pos - start};
        }
        lx->pos++;
        if (c == '#' && bol) {
            return (gc_tk_t){GC_TK_DIRECTIVE, start, 1};
        }
        return (gc_tk_t){GC_TK_PUNCT, start, 1};
    }
    return (gc_tk_t){GC_TK_END, lx->end, 0};
}

static gc_lx_t
gc_lx_at(const char *s, size_t start, size_t end)
{
    return (gc_lx_t){s, start, end, start == 0 || s[start - 1] == '\n'};
}

/* The end of the directive whose `#` is at @p pos: past its newline, line
 * splices followed. */
static size_t
gc_directive_end(const char *s, size_t pos, size_t end)
{
    while (pos < end) {
        if (s[pos] == '\\' && pos + 1 < end && s[pos + 1] == '\n') {
            pos += 2;
            continue;
        }
        if (s[pos] == '\n') {
            return pos + 1;
        }
        pos++;
    }
    return end;
}

/* ---- pieces and keys ---------------------------------------------------- */

/* A piece of the text, in order; together they tile it. key < 0: a root
 * (always written, always scanned). */
typedef struct {
    size_t start;
    size_t end;
    size_t key_start;
    size_t key_len;
    int key;
    int next_same_key;
} gc_piece_t;

typedef struct {
    size_t start;
    size_t len;
    int first_piece;
    bool live;
} gc_key_t;

typedef struct {
    const char *text;
    gc_piece_t *pieces;
    size_t npieces;
    size_t cap_pieces;
    gc_key_t *keys;
    size_t nkeys;
    int *table; /* open addressing over keys, -1 empty */
    size_t table_cap;
    int *stack;
    size_t nstack;
} gc_t;

static bool
gc_push_piece(gc_t *g, size_t start, size_t end, size_t ks, size_t kl,
              bool keyed)
{
    if (start == end) {
        return true;
    }
    if (g->npieces == g->cap_pieces) {
        size_t cap = g->cap_pieces == 0 ? 64 : g->cap_pieces * 2;
        gc_piece_t *p = realloc(g->pieces, cap * sizeof *p);
        if (p == NULL) {
            return false;
        }
        g->pieces = p;
        g->cap_pieces = cap;
    }
    g->pieces[g->npieces++] =
        (gc_piece_t){start, end, ks, kl, keyed ? 0 : -1, -1};
    return true;
}

/* Split span [a, b) into its top-level items. Returns false on OOM. A span
 * that does not read as balanced items is pushed as ONE root piece. */
static bool
gc_split_span(gc_t *g, size_t a, size_t b)
{
    const char *s = g->text;
    size_t first = g->npieces;
    gc_lx_t lx = gc_lx_at(s, a, b);
    size_t item_start = a;
    size_t ntok = 0;
    long depth = 0;
    long paren = 0;
    bool key_done = false;
    bool have_key = false;
    bool saw_static = false;
    bool saw_eq = false;      /* a top-level `=` before the key: a variable */
    bool in_key_args = false; /* inside the key's own parentheses */
    bool after_args = false;  /* the next token follows the key's `)` */
    bool fn_shape = false;    /* that token is `{` or `;`: a function */
    gc_tk_t last_id = {GC_TK_END, 0, 0};
    gc_tk_t key = {GC_TK_END, 0, 0};
    bool bad = false;
    for (gc_tk_t t = gc_lex(&lx); t.kind != GC_TK_END && !bad;
         t = gc_lex(&lx)) {
        if (t.kind == GC_TK_DIRECTIVE) {
            size_t eol = gc_directive_end(s, t.start, b);
            if (depth == 0 && paren == 0 && ntok == 0) {
                if (!gc_push_piece(g, item_start, eol, 0, 0, false)) {
                    return false;
                }
                item_start = eol;
            }
            lx.pos = eol;
            lx.bol = true;
            continue;
        }
        ntok++;
        bool close = false;
        if (after_args) {
            fn_shape = t.kind == GC_TK_PUNCT &&
                       (s[t.start] == '{' || s[t.start] == ';');
            after_args = false;
        }
        if (t.kind == GC_TK_IDENT) {
            if (depth == 0 && paren == 0 && !key_done) {
                if (t.len == 6 && memcmp(s + t.start, "static", 6) == 0) {
                    saw_static = true;
                }
                last_id = t;
            }
        } else {
            switch (s[t.start]) {
            case '(':
                if (depth == 0 && paren == 0 && !key_done) {
                    key_done = true;
                    have_key = last_id.kind == GC_TK_IDENT && !saw_eq;
                    key = last_id;
                    in_key_args = have_key;
                }
                paren++;
                break;
            case ')':
                bad = --paren < 0;
                if (!bad && paren == 0 && in_key_args) {
                    in_key_args = false;
                    after_args = true;
                }
                break;
            case '=':
                saw_eq = saw_eq || (depth == 0 && paren == 0 && !key_done);
                break;
            case '{':
                depth++;
                break;
            case '}':
                bad = --depth < 0;
                close = !bad && depth == 0 && paren == 0;
                break;
            case ';':
                close = depth == 0 && paren == 0;
                break;
            default:
                break;
            }
        }
        if (close) {
            size_t end = t.start + 1;
            while (end < b && (s[end] == ' ' || s[end] == '\t')) {
                end++;
            }
            if (end < b && s[end] == '\n') {
                end++;
            }
            if (!gc_push_piece(g, item_start, end, key.start, key.len,
                               have_key && saw_static && fn_shape)) {
                return false;
            }
            item_start = end;
            lx.pos = end;
            lx.bol = s[end - 1] == '\n';
            ntok = 0;
            key_done = have_key = saw_static = saw_eq = false;
            in_key_args = after_args = fn_shape = false;
            last_id = key = (gc_tk_t){GC_TK_END, 0, 0};
        }
    }
    if (bad || depth != 0 || paren != 0) {
        g->npieces = first;
        return gc_push_piece(g, a, b, 0, 0, false);
    }
    return gc_push_piece(g, item_start, b, 0, 0, false);
}

static uint64_t
gc_hash(const char *s, size_t len)
{
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ (unsigned char)s[i]) * 1099511628211ULL;
    }
    return h;
}

/* The slot of name [start, start+len) in the key table: its key's, or the
 * empty slot where it would go. */
static size_t
gc_slot(const gc_t *g, size_t start, size_t len)
{
    size_t mask = g->table_cap - 1;
    size_t i = (size_t)gc_hash(g->text + start, len) & mask;
    while (g->table[i] >= 0) {
        const gc_key_t *k = &g->keys[g->table[i]];
        if (k->len == len &&
            memcmp(g->text + k->start, g->text + start, len) == 0) {
            return i;
        }
        i = (i + 1) & mask;
    }
    return i;
}

/* Give each droppable piece its key, one key per distinct name. */
static bool
gc_index_keys(gc_t *g)
{
    size_t nkeyed = 0;
    for (size_t i = 0; i < g->npieces; i++) {
        nkeyed += g->pieces[i].key >= 0;
    }
    g->table_cap = 16;
    while (g->table_cap < 2 * nkeyed + 1) {
        g->table_cap *= 2;
    }
    g->table = malloc(g->table_cap * sizeof *g->table);
    g->keys = calloc(nkeyed + 1, sizeof *g->keys);
    g->stack = calloc(nkeyed + 1, sizeof *g->stack);
    if (g->table == NULL || g->keys == NULL || g->stack == NULL) {
        return false;
    }
    for (size_t i = 0; i < g->table_cap; i++) {
        g->table[i] = -1;
    }
    for (size_t i = 0; i < g->npieces; i++) {
        gc_piece_t *p = &g->pieces[i];
        if (p->key < 0) {
            continue;
        }
        size_t slot = gc_slot(g, p->key_start, p->key_len);
        if (g->table[slot] < 0) {
            g->keys[g->nkeys] = (gc_key_t){p->key_start, p->key_len, -1, false};
            g->table[slot] = (int)g->nkeys++;
        }
        gc_key_t *k = &g->keys[g->table[slot]];
        p->key = g->table[slot];
        p->next_same_key = k->first_piece;
        k->first_piece = (int)i;
    }
    return true;
}

/* Mark live every key an identifier of [start, end) names. */
static void
gc_scan(gc_t *g, size_t start, size_t end)
{
    gc_lx_t lx = gc_lx_at(g->text, start, end);
    for (gc_tk_t t = gc_lex(&lx); t.kind != GC_TK_END; t = gc_lex(&lx)) {
        if (t.kind != GC_TK_IDENT) {
            continue;
        }
        int k = g->table[gc_slot(g, t.start, t.len)];
        if (k >= 0 && !g->keys[k].live) {
            g->keys[k].live = true;
            g->stack[g->nstack++] = k;
        }
    }
}

static void
gc_free(gc_t *g)
{
    free(g->pieces);
    free(g->keys);
    free(g->table);
    free(g->stack);
}

/* @ref velo_lang_section_gc (section_gc.h). */
bool
velo_lang_section_gc(FILE *out, const char *text, size_t len,
                     const velo_lang_gc_span_t *spans, size_t n)
{
    gc_t g = {.text = text};
    size_t at = 0;
    bool ok = true;
    for (size_t i = 0; i < n && ok; i++) {
        if (spans[i].start < at || spans[i].end < spans[i].start ||
            spans[i].end > len) {
            continue; /* not sorted / out of range: left a root */
        }
        ok = gc_push_piece(&g, at, spans[i].start, 0, 0, false) &&
             gc_split_span(&g, spans[i].start, spans[i].end);
        at = spans[i].end;
    }
    ok = ok && gc_push_piece(&g, at, len, 0, 0, false) && gc_index_keys(&g);
    if (!ok) {
        gc_free(&g);
        return false;
    }
    for (size_t i = 0; i < g.npieces; i++) {
        if (g.pieces[i].key < 0) {
            gc_scan(&g, g.pieces[i].start, g.pieces[i].end);
        }
    }
    while (g.nstack > 0) {
        const gc_key_t *k = &g.keys[g.stack[--g.nstack]];
        for (int p = k->first_piece; p >= 0; p = g.pieces[p].next_same_key) {
            gc_scan(&g, g.pieces[p].start, g.pieces[p].end);
        }
    }
    for (size_t i = 0; i < g.npieces; i++) {
        const gc_piece_t *p = &g.pieces[i];
        if (p->key < 0 || g.keys[p->key].live) {
            fwrite(text + p->start, 1, p->end - p->start, out);
        }
    }
    gc_free(&g);
    return true;
}
