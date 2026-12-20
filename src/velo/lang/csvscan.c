/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/lang/csvscan.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/cgobj.h" /* velo_cgstr, velo_cgstr_dup, velo_cgalloc_die */
#include "velo/lang/cgrt.h"  /* velo_cgerr_latch_kind */
#include "velo/lang/faultmsg.h" /* VELO_LANG_FAULT_OOM */
#include "velo/types.h"         /* VELO_ERROR_OUT_OF_MEMORY */

/* `_find_end`'s states, as csv.velo numbers them. */
enum {
    S_START = 0,
    S_UNQ = 1,
    S_QUOTED = 2,
    S_QSEEN = 3,
    S_QESC = 4,
    S_UESC = 5,
    S_COMMENT = 6
};

/* A dialect's bytes (-1 for none) and switches, from its bits. */
typedef struct dialect {
    int delim;
    int quote;
    int esc;
    int comment;
    bool dq;
    bool skip_space;
    bool strict;
} dialect_t;

static dialect_t
dialect_of(int64_t bits)
{
    uint64_t u = (uint64_t)bits;
    dialect_t d;
    d.delim = (int)(u & 511u) - 1;
    d.quote = (int)((u >> 9) & 511u) - 1;
    d.esc = (int)((u >> 18) & 511u) - 1;
    d.comment = (int)((u >> 27) & 511u) - 1;
    d.dq = ((u >> 36) & 1u) != 0;
    d.skip_space = ((u >> 37) & 1u) != 0;
    d.strict = ((u >> 38) & 1u) != 0;
    return d;
}

/* One field as it is built: a span of the buffer while every piece added
 * continues the last, else bytes of the tail. */
typedef struct field {
    int64_t s;
    int64_t e;
    bool in_tail;
    bool empty;
} field_t;

typedef struct scan {
    const unsigned char *b;
    int64_t n;
    velo_csvscan_out_t *out;
} scan_t;

static void
word_at(velo_csvscan_out_t *out, size_t i, int64_t v)
{
    if (i < out->words_cap) {
        out->words[i] = v;
    }
    if (i + 1 > out->words_len) {
        out->words_len = i + 1;
    }
}

static void
tail_put(velo_csvscan_out_t *out, const unsigned char *p, int64_t len)
{
    size_t m = (size_t)len;
    if (out->tail_len < out->tail_cap) {
        size_t room = out->tail_cap - out->tail_len;
        memcpy(out->tail + out->tail_len, p, m < room ? m : room);
    }
    out->tail_len += m;
}

/* Adds buffer bytes [a, z) to the field (`piece += buf[a:z]`). */
static void
field_add(const scan_t *sc, field_t *f, int64_t a, int64_t z)
{
    if (z <= a) {
        return;
    }
    if (f->empty) {
        f->s = a;
        f->e = z;
        f->empty = false;
        return;
    }
    if (!f->in_tail && f->e == a) {
        f->e = z;
        return;
    }
    if (!f->in_tail) {
        int64_t t0 = (int64_t)sc->out->tail_len;
        tail_put(sc->out, sc->b + f->s, f->e - f->s);
        f->s = t0;
        f->in_tail = true;
    }
    tail_put(sc->out, sc->b + a, z - a);
    f->e = (int64_t)sc->out->tail_len;
}

static bool
is_line_end_at(const scan_t *sc, int64_t k)
{
    return sc->b[k] == 10 ||
           (sc->b[k] == 13 && !(k + 1 < sc->n && sc->b[k + 1] == 10));
}

/* The answer's head: status, then the cursor, line and line start. */
static void
head(velo_csvscan_out_t *out, int64_t status, int64_t pos, int64_t line,
     int64_t ls)
{
    word_at(out, 0, status);
    word_at(out, 1, pos);
    word_at(out, 2, line);
    word_at(out, 3, ls);
}

/* A FAIL: the cursor where the record starts (@p cur, @p cur_line,
 * @p cur_ls), then the rule's @p kind and where it broke. */
static void
fail(velo_csvscan_out_t *out, int64_t cur, int64_t cur_line, int64_t cur_ls,
     int64_t kind, int64_t err_line, int64_t err_col)
{
    out->words_len = 0;
    out->tail_len = 0;
    head(out, VELO_CSVSCAN_FAIL, cur, cur_line, cur_ls);
    word_at(out, 4, kind);
    word_at(out, 5, err_line);
    word_at(out, 6, err_col);
    word_at(out, 7, 0);
}

static void
more(velo_csvscan_out_t *out, int64_t status, int64_t pos, int64_t line,
     int64_t ls)
{
    out->words_len = 0;
    out->tail_len = 0;
    head(out, status, pos, line, ls);
}

void
velo_csvscan_record(const char *buf, size_t n, int64_t pos, int64_t line,
                    int64_t ls, int64_t bits, int64_t max_record,
                    int64_t max_fields, velo_csvscan_out_t *out)
{
    out->words_len = 0;
    out->tail_len = 0;
    const dialect_t d = dialect_of(bits);
    const bool eof = (bits & VELO_CSVSCAN_BIT_EOF) != 0;
    const bool cut = (bits & VELO_CSVSCAN_BIT_CUT) != 0;
    const bool ending = eof || cut;
    scan_t sc = {(const unsigned char *)buf, (int64_t)n, out};
    const unsigned char *b = sc.b;
    const int64_t nn = sc.n;
    int64_t i = pos < 0 ? 0 : (pos > nn ? nn : pos);

    /* Comment lines before the record are consumed even when it is cut. */
    while (d.comment >= 0 && i < nn && b[i] == d.comment) {
        int64_t k = i;
        while (k < nn && b[k] != 10 && b[k] != 13) {
            k++;
        }
        if (k - i > max_record) {
            fail(out, i, line, ls, VELO_CSVSCAN_E_RECORD_LONG, line,
                 i - ls + 1);
            return;
        }
        if (k >= nn) {
            if (!eof) {
                more(out, VELO_CSVSCAN_MORE, i, line, ls);
                return;
            }
        } else {
            if (b[k] == 13) {
                if (k + 1 >= nn && !ending) {
                    more(out, VELO_CSVSCAN_MORE, i, line, ls);
                    return;
                }
                if (k + 1 < nn && b[k + 1] == 10) {
                    k++;
                }
            }
            k++;
            line++;
        }
        i = k;
        ls = i;
    }
    const int64_t start = i;
    const int64_t line0 = line;
    const int64_t ls0 = ls;
    if (start >= nn) {
        more(out, eof ? VELO_CSVSCAN_DONE : VELO_CSVSCAN_MORE, i, line, ls);
        return;
    }
    if (b[i] == 10 || b[i] == 13) {
        if (b[i] == 13) {
            if (i + 1 >= nn && !ending) {
                more(out, VELO_CSVSCAN_MORE, start, line0, ls0);
                return;
            }
            if (i + 1 < nn && b[i + 1] == 10) {
                i++;
            }
        }
        head(out, VELO_CSVSCAN_RECORD, start, line0, ls0);
        word_at(out, 4, i + 1);
        word_at(out, 5, line + 1);
        word_at(out, 6, i + 1);
        word_at(out, 7, 0);
        return;
    }
    int64_t nf = 0;
    for (;;) {
        if (nf >= max_fields) {
            fail(out, start, line0, ls0, VELO_CSVSCAN_E_FIELDS, line,
                 i - ls + 1);
            return;
        }
        int64_t f0 = i;
        if (d.skip_space) {
            while (f0 < nn && b[f0] == 32) {
                f0++;
            }
        }
        field_t f = {0, 0, false, true};
        int64_t j = f0;
        bool unquoted = true;
        if (f0 < nn && b[f0] == d.quote) {
            unquoted = false;
            const int64_t q_line = line;
            const int64_t q_col = f0 - ls + 1;
            j = f0 + 1;
            bool closed = false;
            while (!closed) {
                int64_t k = j;
                while (k < nn && b[k] != d.quote && b[k] != d.esc) {
                    if (is_line_end_at(&sc, k)) {
                        line++;
                        ls = k + 1;
                    }
                    k++;
                }
                if (k >= nn) {
                    if (!eof) {
                        more(out, VELO_CSVSCAN_MORE, start, line0, ls0);
                        return;
                    }
                    fail(out, start, line0, ls0, VELO_CSVSCAN_E_UNTERMINATED,
                         q_line, q_col);
                    return;
                }
                field_add(&sc, &f, j, k);
                if (b[k] == d.esc) {
                    if (k + 1 >= nn) {
                        if (!eof) {
                            more(out, VELO_CSVSCAN_MORE, start, line0, ls0);
                            return;
                        }
                        fail(out, start, line0, ls0, VELO_CSVSCAN_E_ESCAPE_END,
                             line, k - ls + 1);
                        return;
                    }
                    if (is_line_end_at(&sc, k + 1)) {
                        line++;
                        ls = k + 2;
                    }
                    field_add(&sc, &f, k + 1, k + 2);
                    j = k + 2;
                } else if (k + 1 < nn && b[k + 1] == d.quote && d.dq) {
                    field_add(&sc, &f, k, k + 1);
                    j = k + 2;
                } else if (k + 1 >= nn && !eof) {
                    more(out, VELO_CSVSCAN_MORE, start, line0, ls0);
                    return;
                } else {
                    closed = true;
                    j = k + 1;
                }
            }
            if (j < nn && b[j] != d.delim && b[j] != 10 && b[j] != 13) {
                if (d.strict) {
                    fail(out, start, line0, ls0, VELO_CSVSCAN_E_AFTER_QUOTE,
                         line, j - ls + 1);
                    return;
                }
                unquoted = true;
            }
        }
        if (unquoted) {
            int64_t k = j;
            int64_t from = j;
            while (k < nn && b[k] != d.delim && b[k] != 10 && b[k] != 13) {
                if (b[k] == d.esc) {
                    if (k + 1 >= nn) {
                        if (!eof) {
                            more(out, VELO_CSVSCAN_MORE, start, line0, ls0);
                            return;
                        }
                        fail(out, start, line0, ls0, VELO_CSVSCAN_E_ESCAPE_END,
                             line, k - ls + 1);
                        return;
                    }
                    if (is_line_end_at(&sc, k + 1)) {
                        line++;
                        ls = k + 2;
                    }
                    field_add(&sc, &f, from, k);
                    field_add(&sc, &f, k + 1, k + 2);
                    k += 2;
                    from = k;
                } else {
                    k++;
                }
            }
            if (k >= nn && !eof) {
                more(out, VELO_CSVSCAN_MORE, start, line0, ls0);
                return;
            }
            field_add(&sc, &f, from, k);
            j = k;
        }
        if (j - start > max_record) {
            fail(out, start, line0, ls0, VELO_CSVSCAN_E_RECORD_LONG, line0,
                 start - ls0 + 1);
            return;
        }
        size_t w = VELO_CSVSCAN_HEAD_WORDS + 3 * (size_t)nf;
        word_at(out, w, f.empty ? 0 : f.s);
        word_at(out, w + 1, f.empty ? 0 : f.e);
        word_at(out, w + 2, f.in_tail ? 1 : 0);
        nf++;
        i = j;
        if (i < nn && b[i] == d.delim) {
            i++;
            if (i >= nn) {
                if (!eof) {
                    more(out, VELO_CSVSCAN_MORE, start, line0, ls0);
                    return;
                }
                w = VELO_CSVSCAN_HEAD_WORDS + 3 * (size_t)nf;
                word_at(out, w, 0);
                word_at(out, w + 1, 0);
                word_at(out, w + 2, 0);
                nf++;
                break;
            }
        } else {
            if (i < nn && b[i] == 13) {
                if (i + 1 >= nn && !ending) {
                    more(out, VELO_CSVSCAN_MORE, start, line0, ls0);
                    return;
                }
                if (i + 1 < nn && b[i + 1] == 10) {
                    i++;
                }
            }
            if (i < nn) {
                i++;
                line++;
                ls = i;
            }
            break;
        }
    }
    head(out, VELO_CSVSCAN_RECORD, start, line0, ls0);
    word_at(out, 4, i);
    word_at(out, 5, line);
    word_at(out, 6, ls);
    word_at(out, 7, nf);
}

int64_t
velo_csvscan_find_end_bytes(const char *buf, size_t n, int64_t first,
                            int64_t at, int64_t state, int64_t bits)
{
    const dialect_t d = dialect_of(bits);
    const unsigned char *b = (const unsigned char *)buf;
    const int64_t nn = (int64_t)n;
    const bool eof = (bits & VELO_CSVSCAN_BIT_EOF) != 0;
    const bool cut = (bits & VELO_CSVSCAN_BIT_CUT) != 0;
    /* The reader's resume point never passes @p n (it is where the last
     * scan of this record stopped); the clamp only keeps a bad caller in
     * the buffer. */
    int64_t i = at < 0 ? 0 : (at > nn ? nn : at);
    int64_t st = state >= S_START && state <= S_COMMENT ? state : S_START;
    bool found = false;
    while (i < nn) {
        const int c = b[i];
        if (st == S_QUOTED) {
            if (c == d.quote) {
                st = S_QSEEN;
            } else if (c == d.esc) {
                st = S_QESC;
            }
            i++;
            continue;
        }
        if (st == S_QESC) {
            st = S_QUOTED;
            i++;
            continue;
        }
        if (st == S_UESC) {
            st = S_UNQ;
            i++;
            continue;
        }
        if (st == S_QSEEN) {
            if (c == d.quote && d.dq) {
                st = S_QUOTED;
                i++;
                continue;
            }
            st = S_UNQ;
        }
        if (st == S_COMMENT) {
            if (c != 10 && c != 13) {
                i++;
                continue;
            }
        } else if (st == S_START) {
            if (i == first && c == d.comment) {
                st = S_COMMENT;
                i++;
                continue;
            }
            if (c == 32 && d.skip_space) {
                i++;
                continue;
            }
            if (c == d.quote) {
                st = S_QUOTED;
                i++;
                continue;
            }
        }
        if (c == 10) {
            found = true;
            break;
        }
        if (c == 13) {
            if (i + 1 < nn || eof || cut) {
                found = true;
            }
            break;
        }
        if (st != S_COMMENT) {
            if (c == d.delim) {
                st = S_START;
            } else if (c == d.esc) {
                st = S_UESC;
            } else {
                st = S_UNQ;
            }
        }
        i++;
    }
    if (!found && i >= nn && eof) {
        found = true;
    }
    return (int64_t)(((uint64_t)i << 4) | ((uint64_t)st << 1) |
                     (found ? 1u : 0u));
}

/* The words a first try holds without the heap, and the tail bytes. */
enum { WORDS_FIRST = 512, TAIL_FIRST = 4096 };

static void
put_le(unsigned char *p, int64_t v)
{
    uint64_t u = (uint64_t)v;
    for (int k = 0; k < 8; k++) {
        p[k] = (unsigned char)(u & 0xffu);
        u >>= 8;
    }
}

char *
velo_csvscan_record_bytes(const char *buf, size_t len, int64_t n, int64_t pos,
                          int64_t line, int64_t ls, int64_t bits,
                          int64_t max_record, int64_t max_fields,
                          size_t *out_len)
{
    size_t nn = n < 0 ? 0 : ((uint64_t)n > len ? len : (size_t)n);
    int64_t words[WORDS_FIRST];
    char tail[TAIL_FIRST];
    velo_csvscan_out_t out = {words, WORDS_FIRST, 0, tail, TAIL_FIRST, 0};
    velo_csvscan_record(buf, nn, pos, line, ls, bits, max_record, max_fields,
                        &out);
    /* The lengths are what the answer needs; a scan writes its status
     * word at least. */
    if (out.words_len == 0 || out.tail_len > SIZE_MAX / 2 ||
        out.words_len > (SIZE_MAX / 2) / 8) {
        return NULL;
    }
    int64_t *hw = NULL;
    char *ht = NULL;
    if (out.words_len > out.words_cap || out.tail_len > out.tail_cap) {
        size_t wl = out.words_len;
        size_t tl = out.tail_len;
        hw = malloc(wl * sizeof *hw);
        ht = malloc(tl > 0 ? tl : 1);
        if (hw == NULL || ht == NULL) {
            free(hw);
            free(ht);
            return NULL;
        }
        out = (velo_csvscan_out_t){hw, wl, 0, ht, tl, 0};
        velo_csvscan_record(buf, nn, pos, line, ls, bits, max_record,
                            max_fields, &out);
    }
    /* The tail is padded to whole words, so the answer reads as an
     * Array[I64] whole. The rerun answers the same lengths. */
    if (out.words_len == 0) {
        free(hw);
        free(ht);
        return NULL;
    }
    size_t total = out.words_len * 8 + (out.tail_len + 7) / 8 * 8;
    unsigned char *ans = calloc(total, 1);
    if (ans != NULL) {
        for (size_t k = 0; k < out.words_len; k++) {
            put_le(ans + 8 * k, out.words[k]);
        }
        if (out.tail_len > 0) {
            memcpy(ans + 8 * out.words_len, out.tail, out.tail_len);
        }
        *out_len = total;
    }
    free(hw);
    free(ht);
    return (char *)ans;
}

static const char *
str_bytes(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? s->velo__bytes : "";
}

static size_t
str_len(const struct velo_cgstr *s)
{
    return s != NULL && s->velo__bytes != NULL ? (size_t)s->velo__len : 0;
}

struct velo_cgstr *
velo_csvscan_scan_record(velo_arena_t *velo__arena, struct velo_cgstr *buf,
                         int64_t n, int64_t pos, int64_t line, int64_t ls,
                         int64_t bits, int64_t max_record, int64_t max_fields)
{
    size_t len = 0;
    char *ans =
        velo_csvscan_record_bytes(str_bytes(buf), str_len(buf), n, pos, line,
                                  ls, bits, max_record, max_fields, &len);
    if (ans == NULL) {
        if (!velo_cgerr_latch_kind(VELO_ERROR_OUT_OF_MEMORY,
                                   VELO_LANG_FAULT_OOM)) {
            velo_cgalloc_die();
        }
        return &velo_cg_oom_str;
    }
    velo_cgstr span = {ans, (int64_t)len};
    struct velo_cgstr *out = velo_cgstr_dup(velo__arena, &span);
    free(ans);
    return out;
}

int64_t
velo_csvscan_find_end(struct velo_cgstr *buf, int64_t n, int64_t first,
                      int64_t at, int64_t state, int64_t bits)
{
    size_t len = str_len(buf);
    size_t nn = n < 0 ? 0 : ((uint64_t)n > len ? len : (size_t)n);
    return velo_csvscan_find_end_bytes(str_bytes(buf), nn, first, at, state,
                                       bits);
}
