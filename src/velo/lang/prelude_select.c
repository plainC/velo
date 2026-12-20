/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file prelude_select.c
 * @brief velo_lang_prelude_choose: the prelude declarations a program's
 *        tokens can reach.
 */

#include "velo/lang/prelude_select.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/prelude.h" /* VELO_PRELUDE_HELPERS */
#include "velo/lang/token.h"

/* Spellings that take the whole prelude: code made at check time from
 * something the scan cannot read (`@derive`, `@macro`, `testing.Mock[P]`),
 * and a module that names the prelude itself. */
static const char *const k_whole[] = {"derive", "macro", "Mock",
                                      VELO_PRELUDE_MODULE};

/* One helper row: its declaration's name and its trigger spellings. */
typedef struct {
    const char *real;
    const char *triggers;
} ps_helper_t;

#define PS_HELPER_ROW(name, triggers) {"_" #name, triggers},
static const ps_helper_t k_helpers[] = {VELO_PRELUDE_HELPERS(PS_HELPER_ROW)};
#undef PS_HELPER_ROW

#define PS_BUCKETS 256u  /* a power of two */
#define PS_MAX_DEPTH 64u /* bracket depth tracked; deeper is conservative */
#define PS_WHOLE (-1)    /* a word's decl: take the whole prelude */

/* A spelling that selects declaration @c decl (an index into ps_t.decls), or
 * the whole prelude (PS_WHOLE). Chained per hash bucket. */
typedef struct {
    const char *text;
    uint32_t len;
    int decl;
    int next;
} ps_word_t;

/* A top-level range of the prelude: a named declaration, or (name NULL)
 * anything else, which is always kept. */
typedef struct {
    const char *name;
    uint32_t name_len;
    bool is_struct;
    bool pulled; /* a selected struct whose naming tasks were selected */
} ps_decl_t;

typedef struct {
    const velo_prelude_tokens_t *pre;
    velo_prelude_range_t *ranges; /* the choice's, one per decls[] entry */
    ps_decl_t *decls;
    size_t ndecls;
    ps_word_t *words;
    size_t nwords;
    size_t words_cap;
    int head[PS_BUCKETS];
    size_t *work; /* selected declarations not yet scanned */
    size_t nwork;
    bool whole;
} ps_t;

/* The scan's bracket state, so `in` tells a `for`'s from the operator, a
 * second `for` in one bracket is seen, and so is a slice that is an
 * assignment target. */
typedef struct {
    uint32_t depth;
    uint32_t fors[PS_MAX_DEPTH]; /* `for`s at this depth awaiting their `in` */
    uint32_t comp[PS_MAX_DEPTH]; /* `for`s seen in the bracket at this depth */
    bool square[PS_MAX_DEPTH];   /* the bracket open at this depth is `[` */
    bool colon[PS_MAX_DEPTH];    /* ... and holds a `:` of its own */
    bool sliced; /* a slice's `]` (and only `)`s since) was the last token */
} ps_scan_t;

/* Token @p i of @p t. */
static velo_token_t
ps_at(const velo_prelude_tokens_t *t, size_t i)
{
    if (t->toks != NULL) {
        return t->toks[i];
    }
    if (t->rows == NULL) {
        return (velo_token_t){.kind = VELO_TOK_EOF};
    }
    const velo_lang_prelude_tok_row_t *r = &t->rows[i];
    return (velo_token_t){
        .kind = r->kind,
        .lexeme = r->offset == VELO_LANG_PRELUDE_NO_LEXEME
                      ? NULL
                      : t->source + r->offset,
        .length = r->length,
        .line = r->line,
        .col = r->col,
    };
}

static uint32_t
ps_hash(const char *s, uint32_t len)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < len; i++) {
        h = (h ^ (unsigned char)s[i]) * 16777619u;
    }
    return h & (PS_BUCKETS - 1);
}

static bool
ps_word_add(ps_t *ps, const char *text, uint32_t len, int decl)
{
    if (ps->nwords == ps->words_cap) {
        size_t cap = ps->words_cap == 0 ? 128 : ps->words_cap * 2;
        ps_word_t *w = realloc(ps->words, cap * sizeof *w);
        if (w == NULL) {
            return false;
        }
        ps->words = w;
        ps->words_cap = cap;
    }
    uint32_t b = ps_hash(text, len);
    ps->words[ps->nwords] = (ps_word_t){
        .text = text, .len = len, .decl = decl, .next = ps->head[b]};
    ps->head[b] = (int)ps->nwords++;
    return true;
}

static void
ps_select(ps_t *ps, size_t d)
{
    if (!ps->ranges[d].keep) {
        ps->ranges[d].keep = true;
        ps->work[ps->nwork++] = d; /* each declaration enters once */
    }
}

/* Source spells @p text: select what it can reach. */
static void
ps_hit(ps_t *ps, const char *text, uint32_t len)
{
    for (int w = ps->head[ps_hash(text, len)]; w >= 0; w = ps->words[w].next) {
        const ps_word_t *pw = &ps->words[w];
        if (pw->len != len || memcmp(pw->text, text, len) != 0) {
            continue;
        }
        if (pw->decl == PS_WHOLE) {
            ps->whole = true;
        } else {
            ps_select(ps, (size_t)pw->decl);
        }
    }
}

static void
ps_hit_str(ps_t *ps, const char *text)
{
    ps_hit(ps, text, (uint32_t)strlen(text));
}

static bool
ps_ident_char(char c)
{
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9');
}

/* An f-string's expressions are lexed only by the parser, so its text is read
 * as spellings: every identifier-like run (`in` read as the operator, two
 * `for`s as a comprehension's) and every `<` / `>`. */
static void
ps_scan_fstring(ps_t *ps, const char *s, uint32_t len)
{
    uint32_t i = 0;
    uint32_t fors = 0;
    while (i < len) {
        if (ps_ident_char(s[i])) {
            uint32_t j = i;
            while (j < len && ps_ident_char(s[j])) {
                j++;
            }
            ps_hit(ps, s + i, j - i);
            if (j - i == 3 && memcmp(s + i, "for", 3) == 0 && ++fors == 2) {
                ps_hit_str(ps, "for+for");
            }
            i = j;
            continue;
        }
        if (s[i] == '<') {
            ps_hit_str(ps, "<");
            ps_hit_str(ps, "<=");
        } else if (s[i] == '>') {
            ps_hit_str(ps, ">");
            ps_hit_str(ps, ">=");
        }
        i++;
    }
}

static bool
ps_is_assign(velo_token_kind_t k)
{
    return k == VELO_TOK_ASSIGN ||
           (k >= VELO_TOK_PLUSEQ && k <= VELO_TOK_SHREQ);
}

static void
ps_open(ps_scan_t *sc, velo_token_kind_t k)
{
    sc->depth++;
    if (sc->depth < PS_MAX_DEPTH) {
        sc->fors[sc->depth] = 0;
        sc->comp[sc->depth] = 0;
        sc->square[sc->depth] = k == VELO_TOK_LBRACKET;
        sc->colon[sc->depth] = false;
    }
}

/* Close a bracket; true when it was a `[` holding a `:` of its own. */
static bool
ps_close(ps_scan_t *sc, velo_token_kind_t k)
{
    bool slice = k == VELO_TOK_RBRACKET && sc->depth > 0 &&
                 sc->depth < PS_MAX_DEPTH && sc->square[sc->depth] &&
                 sc->colon[sc->depth];
    if (sc->depth > 0) {
        sc->depth--;
    }
    return slice;
}

/* A `for` at depth @p d: a second one in the same bracket is a
 * comprehension's (beyond the tracked depth, assume so). */
static void
ps_for(ps_t *ps, ps_scan_t *sc, uint32_t d)
{
    if (d >= PS_MAX_DEPTH) {
        ps_hit_str(ps, "for+for");
        return;
    }
    sc->fors[d]++;
    if (d > 0 && sc->comp[d]++ > 0) {
        ps_hit_str(ps, "for+for");
    }
}

/* One token's spellings. */
static void
ps_token(ps_t *ps, ps_scan_t *sc, const velo_token_t *t)
{
    velo_token_kind_t k = t->kind;
    if (sc->sliced && k != VELO_TOK_RPAREN) {
        if (ps_is_assign(k)) {
            ps_hit_str(ps, "[:]=");
        }
        sc->sliced = false;
    }
    uint32_t d = sc->depth < PS_MAX_DEPTH ? sc->depth : PS_MAX_DEPTH;
    switch (k) {
    case VELO_TOK_IDENT:
        if (t->lexeme != NULL) {
            ps_hit(ps, t->lexeme, t->length);
        }
        break;
    case VELO_TOK_FSTRING:
        if (t->lexeme != NULL) {
            ps_scan_fstring(ps, t->lexeme, t->length);
        }
        break;
    case VELO_TOK_KW_FOR:
        ps_for(ps, sc, d);
        break;
    case VELO_TOK_KW_IN:
        if (d < PS_MAX_DEPTH && sc->fors[d] > 0) {
            sc->fors[d]--; /* the `for`'s own */
        } else {
            ps_hit_str(ps, "in");
        }
        break;
    case VELO_TOK_KW_DEL:
        ps_hit_str(ps, "del");
        break;
    case VELO_TOK_LT:
        ps_hit_str(ps, "<");
        break;
    case VELO_TOK_LE:
        ps_hit_str(ps, "<=");
        break;
    case VELO_TOK_GT:
        ps_hit_str(ps, ">");
        break;
    case VELO_TOK_GE:
        ps_hit_str(ps, ">=");
        break;
    case VELO_TOK_COLON:
        if (d < PS_MAX_DEPTH) {
            sc->colon[d] = true;
        }
        break;
    case VELO_TOK_LPAREN:
    case VELO_TOK_LBRACKET:
    case VELO_TOK_LBRACE:
        ps_open(sc, k);
        break;
    case VELO_TOK_RPAREN:
    case VELO_TOK_RBRACKET:
    case VELO_TOK_RBRACE:
        sc->sliced = ps_close(sc, k) || (sc->sliced && k == VELO_TOK_RPAREN);
        break;
    case VELO_TOK_NEWLINE:
        if (sc->depth == 0) {
            sc->fors[0] = 0;
        }
        break;
    default:
        break;
    }
}

/* Read the spellings of tokens [@p lo, @p hi) of @p t. */
static void
ps_scan(ps_t *ps, const velo_prelude_tokens_t *t, size_t lo, size_t hi)
{
    ps_scan_t sc = {0};
    for (size_t i = lo; i < hi && !ps->whole; i++) {
        velo_token_t tok = ps_at(t, i);
        ps_token(ps, &sc, &tok);
    }
}

static bool
ps_layout(velo_token_kind_t k)
{
    return k == VELO_TOK_NEWLINE || k == VELO_TOK_INDENT ||
           k == VELO_TOK_DEDENT || k == VELO_TOK_EOF;
}

size_t
velo_lang_prelude_split(const velo_prelude_tokens_t *pre,
                        velo_prelude_range_t *out)
{
    size_t n = pre->count;
    if (n > 0 && ps_at(pre, n - 1).kind == VELO_TOK_EOF) {
        n--;
    }
    size_t count = 0;
    int depth = 0;
    bool line_start = true;
    bool decorators_only = false;
    for (size_t i = 0; i < n; i++) {
        velo_token_t tok = ps_at(pre, i);
        velo_token_kind_t k = tok.kind;
        if (k == VELO_TOK_INDENT || k == VELO_TOK_DEDENT ||
            k == VELO_TOK_NEWLINE) {
            depth += k == VELO_TOK_INDENT ? 1 : k == VELO_TOK_DEDENT ? -1 : 0;
            line_start = line_start || k == VELO_TOK_NEWLINE;
            continue;
        }
        if (line_start && depth == 0 && !decorators_only) {
            if (out != NULL && count > 0) {
                out[count - 1].hi = i;
            }
            if (out != NULL) {
                out[count] = (velo_prelude_range_t){.lo = i};
            }
            count++;
        }
        if (line_start && depth == 0) {
            decorators_only = k == VELO_TOK_AT;
        }
        if (out != NULL && count > 0) {
            out[count - 1].last_line = tok.line;
        }
        line_start = false;
    }
    if (out != NULL && count > 0) {
        out[count - 1].hi = n;
    }
    return count;
}

/* Name range @p d by its first declaration keyword and the name after it. */
static void
ps_name(ps_t *ps, size_t d)
{
    const velo_prelude_range_t *r = &ps->ranges[d];
    for (size_t i = r->lo; i + 1 < r->hi; i++) {
        velo_token_kind_t k = ps_at(ps->pre, i).kind;
        if (k == VELO_TOK_KW_TASK || k == VELO_TOK_KW_STRUCT ||
            k == VELO_TOK_KW_ENUM || k == VELO_TOK_KW_TYPE ||
            k == VELO_TOK_KW_CONST || k == VELO_TOK_KW_PROTOCOL) {
            velo_token_t name = ps_at(ps->pre, i + 1);
            if (name.kind == VELO_TOK_IDENT) {
                ps->decls[d].name = name.lexeme;
                ps->decls[d].name_len = name.length;
                ps->decls[d].is_struct = k == VELO_TOK_KW_STRUCT;
            }
            return;
        }
    }
}

/* Split the prelude into its top-level ranges (the table's own when it has
 * them) and name each. */
static bool
ps_index(ps_t *ps)
{
    const velo_prelude_tokens_t *pre = ps->pre;
    size_t count =
        pre->ranges != NULL ? pre->nranges : velo_lang_prelude_split(pre, NULL);
    ps->ranges = calloc(count + 1, sizeof *ps->ranges);
    ps->decls = calloc(count + 1, sizeof *ps->decls);
    ps->work = calloc(count + 1, sizeof *ps->work);
    if (ps->ranges == NULL || ps->decls == NULL || ps->work == NULL) {
        return false;
    }
    if (pre->ranges != NULL) {
        for (size_t d = 0; d < count; d++) {
            ps->ranges[d] = (velo_prelude_range_t){
                .lo = pre->ranges[d].lo,
                .hi = pre->ranges[d].hi,
                .last_line = pre->ranges[d].last_line,
            };
        }
        ps->ndecls = count;
    } else {
        ps->ndecls = velo_lang_prelude_split(pre, ps->ranges);
    }
    for (size_t d = 0; d < ps->ndecls; d++) {
        ps_name(ps, d);
    }
    return true;
}

static int
ps_find(const ps_t *ps, const char *name, uint32_t len)
{
    for (size_t d = 0; d < ps->ndecls; d++) {
        if (ps->decls[d].name != NULL && ps->decls[d].name_len == len &&
            memcmp(ps->decls[d].name, name, len) == 0) {
            return (int)d;
        }
    }
    return -1;
}

/* The words: every declaration's name, every helper's triggers, k_whole. */
static velo_error_code_t
ps_words(ps_t *ps, const char **missing)
{
    for (size_t b = 0; b < PS_BUCKETS; b++) {
        ps->head[b] = -1;
    }
    for (size_t d = 0; d < ps->ndecls; d++) {
        if (ps->decls[d].name != NULL &&
            !ps_word_add(ps, ps->decls[d].name, ps->decls[d].name_len,
                         (int)d)) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    for (size_t h = 0; h < sizeof k_helpers / sizeof k_helpers[0]; h++) {
        int d =
            ps_find(ps, k_helpers[h].real, (uint32_t)strlen(k_helpers[h].real));
        if (d < 0) {
            *missing = k_helpers[h].real;
            return VELO_ERROR_LANG_NAME;
        }
        for (const char *s = k_helpers[h].triggers; *s != '\0';) {
            const char *e = strchr(s, ' ');
            size_t len = e != NULL ? (size_t)(e - s) : strlen(s);
            if (len > 0 && !ps_word_add(ps, s, (uint32_t)len, d)) {
                return VELO_ERROR_OUT_OF_MEMORY;
            }
            s += len + (e != NULL ? 1 : 0);
        }
    }
    for (size_t w = 0; w < sizeof k_whole / sizeof k_whole[0]; w++) {
        if (!ps_word_add(ps, k_whole[w], (uint32_t)strlen(k_whole[w]),
                         PS_WHOLE)) {
            return VELO_ERROR_OUT_OF_MEMORY;
        }
    }
    return VELO_SUCCESS;
}

/* Does range @p d of the prelude spell @p name as an identifier? */
static bool
ps_names(const ps_t *ps, size_t d, const char *name, uint32_t len)
{
    for (size_t i = ps->ranges[d].lo; i < ps->ranges[d].hi; i++) {
        velo_token_t t = ps_at(ps->pre, i);
        if (t.kind == VELO_TOK_IDENT && t.lexeme != NULL && t.length == len &&
            memcmp(t.lexeme, name, len) == 0) {
            return true;
        }
    }
    return false;
}

/* Scan what is selected until nothing new is: each declaration's own tokens,
 * then, for a selected struct, every task naming it (ListIter is reached
 * through iter, whose signature names it). */
static void
ps_close_over(ps_t *ps)
{
    bool grew = true;
    while (grew && !ps->whole) {
        while (ps->nwork > 0 && !ps->whole) {
            const velo_prelude_range_t *r = &ps->ranges[ps->work[--ps->nwork]];
            ps_scan(ps, ps->pre, r->lo, r->hi);
        }
        grew = false;
        for (size_t s = 0; s < ps->ndecls && !ps->whole; s++) {
            ps_decl_t *st = &ps->decls[s];
            if (!ps->ranges[s].keep || !st->is_struct || st->pulled) {
                continue;
            }
            st->pulled = true;
            for (size_t t = 0; t < ps->ndecls; t++) {
                if (!ps->ranges[t].keep && ps->decls[t].name != NULL &&
                    ps_names(ps, t, st->name, st->name_len)) {
                    ps_select(ps, t);
                    grew = true;
                }
            }
        }
    }
}

/* The outcome of a finished scan; marks every unnamed range kept. */
static velo_prelude_needs_t
ps_needs(ps_t *ps)
{
    if (ps->whole) {
        return VELO_PRELUDE_NEEDS_ALL;
    }
    size_t named = 0;
    size_t chosen = 0;
    for (size_t d = 0; d < ps->ndecls; d++) {
        bool is_named = ps->decls[d].name != NULL;
        named += is_named;
        chosen += is_named && ps->ranges[d].keep;
        ps->ranges[d].keep = ps->ranges[d].keep || !is_named;
    }
    return chosen == 0      ? VELO_PRELUDE_NEEDS_NONE
           : chosen < named ? VELO_PRELUDE_NEEDS_SOME
                            : VELO_PRELUDE_NEEDS_ALL;
}

velo_error_code_t
velo_lang_prelude_choose(const velo_prelude_tokens_t *pre,
                         const velo_token_list_t *const *mods, size_t nmods,
                         velo_prelude_choice_t *out, const char **missing)
{
    ps_t ps = {.pre = pre};
    memset(out, 0, sizeof *out);
    velo_error_code_t rc =
        ps_index(&ps) ? ps_words(&ps, missing) : VELO_ERROR_OUT_OF_MEMORY;
    for (size_t m = 0; rc == VELO_SUCCESS && m < nmods && !ps.whole; m++) {
        const velo_prelude_tokens_t mt = {.toks = mods[m]->tokens,
                                          .count = mods[m]->count};
        ps_scan(&ps, &mt, 0, mt.count);
    }
    if (rc == VELO_SUCCESS) {
        ps_close_over(&ps);
        out->needs = ps_needs(&ps);
        out->ranges = ps.ranges;
        out->nranges = ps.ndecls;
        ps.ranges = NULL;
    }
    free(ps.ranges);
    free(ps.decls);
    free(ps.work);
    free(ps.words);
    return rc;
}

/* The range a comment on @p line belongs to: the one whose code spans the
 * line, else the next one below it (a lead comment), else the last. */
static const velo_prelude_range_t *
ps_comment_owner(const velo_prelude_choice_t *c, uint32_t line)
{
    for (size_t d = 0; d < c->nranges; d++) {
        if (line <= c->ranges[d].last_line) {
            return &c->ranges[d];
        }
    }
    return &c->ranges[c->nranges - 1];
}

void
velo_lang_prelude_choice_apply(const velo_prelude_choice_t *choice,
                               velo_token_list_t *list)
{
    if (choice->needs != VELO_PRELUDE_NEEDS_SOME || choice->nranges == 0) {
        return;
    }
    size_t out = 0;
    for (size_t d = 0; d < choice->nranges; d++) {
        const velo_prelude_range_t *r = &choice->ranges[d];
        if (r->keep && r->hi <= list->count) {
            memmove(&list->tokens[out], &list->tokens[r->lo],
                    (r->hi - r->lo) * sizeof *list->tokens);
            out += r->hi - r->lo;
        }
    }
    if (list->count > 0 && list->tokens[list->count - 1].kind == VELO_TOK_EOF) {
        list->tokens[out++] = list->tokens[list->count - 1];
    }
    list->count = out;
    size_t kept = 0;
    for (size_t c = 0; c < list->comment_count; c++) {
        if (ps_comment_owner(choice, list->comments[c].line)->keep) {
            list->comments[kept++] = list->comments[c];
        }
    }
    list->comment_count = kept;
}

void
velo_lang_prelude_choice_destroy(velo_prelude_choice_t *choice)
{
    if (choice != NULL) {
        free(choice->ranges);
        choice->ranges = NULL;
        choice->nranges = 0;
    }
}
