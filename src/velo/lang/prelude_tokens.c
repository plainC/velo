/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file prelude_tokens.c
 * @brief velo_lang_prelude_tokens_fill: the prelude's pre-lexed tokens.
 */

#include "velo/lang/prelude_tokens.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/token.h"
#include "velo/text_out.h" /* velo_text_puts */

static atomic_size_t g_fills;

size_t
velo_lang_prelude_tokens_fill_count(void)
{
    return atomic_load_explicit(&g_fills, memory_order_relaxed);
}

uint64_t
velo_lang_prelude_tokens_hash(const char *src, size_t len)
{
    /* Eight bytes a step (little-endian words, a zero-padded tail), each
     * folded by a multiply and an xor-shift: every byte moves the result. */
    uint64_t h = UINT64_C(0xcbf29ce484222325) ^ (uint64_t)len;
    for (size_t i = 0; i < len; i += 8) {
        const unsigned char *p = (const unsigned char *)src + i;
        uint64_t w = 0;
        if (len - i >= 8) {
            w = (uint64_t)p[0] | (uint64_t)p[1] << 8 | (uint64_t)p[2] << 16 |
                (uint64_t)p[3] << 24 | (uint64_t)p[4] << 32 |
                (uint64_t)p[5] << 40 | (uint64_t)p[6] << 48 |
                (uint64_t)p[7] << 56;
        } else {
            for (size_t b = 0; b < len - i; b++) {
                w |= (uint64_t)p[b] << (8 * b);
            }
        }
        h = (h ^ w) * UINT64_C(0x9e3779b97f4a7c15);
        h ^= h >> 29;
    }
    return h;
}

bool
velo_lang_prelude_tokens_fresh(const char *src, size_t len)
{
    return src != NULL && len == velo_lang_prelude_tokens_source_len &&
           velo_lang_prelude_tokens_hash(src, len) ==
               velo_lang_prelude_tokens_source_hash;
}

bool
velo_lang_prelude_tokens_fill(const char *src, size_t len,
                              velo_token_list_t *out)
{
    memset(out, 0, sizeof *out);
    if (!velo_lang_prelude_tokens_fresh(src, len)) {
#ifndef NDEBUG
        velo_text_puts(
            "velo: the prelude's token table is stale, lexing the prelude "
            "(tools/check_prelude_tokens_fresh.sh --fix)\n",
            stderr);
#endif
        return false;
    }
    size_t ntok = velo_lang_prelude_tok_count;
    size_t ncom = velo_lang_prelude_comment_count;
    out->source = malloc(len + 1);
    out->tokens = malloc(ntok * sizeof *out->tokens);
    out->comments = ncom > 0 ? malloc(ncom * sizeof *out->comments) : NULL;
    if (out->source == NULL || out->tokens == NULL ||
        (ncom > 0 && out->comments == NULL)) {
        velo_token_list_destroy(out);
        return false;
    }
    memcpy(out->source, src, len);
    out->source[len] = '\0';
    out->source_len = len;
    for (size_t i = 0; i < ntok; i++) {
        const velo_lang_prelude_tok_row_t *r = &velo_lang_prelude_toks[i];
        out->tokens[i] = (velo_token_t){
            .kind = r->kind,
            .lexeme = r->offset == VELO_LANG_PRELUDE_NO_LEXEME
                          ? NULL
                          : out->source + r->offset,
            .length = r->length,
            .line = r->line,
            .col = r->col,
        };
    }
    out->count = out->cap = ntok;
    for (size_t i = 0; i < ncom; i++) {
        const velo_lang_prelude_comment_row_t *r =
            &velo_lang_prelude_comments[i];
        out->comments[i] = (velo_comment_t){
            .text = out->source + r->offset,
            .len = r->len,
            .line = r->line,
            .trailing = r->trailing,
        };
    }
    out->comment_count = out->comment_cap = ncom;
    out->error = VELO_SUCCESS;
    atomic_fetch_add_explicit(&g_fills, 1, memory_order_relaxed);
    return true;
}
