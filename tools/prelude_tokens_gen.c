/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file prelude_tokens_gen.c
 * @brief Writes src/velo/lang/prelude_tokens.gen.c to stdout: the embedded
 * prelude lexed by the real lexer, each token and comment as offsets into the
 * source, and its top-level ranges (prelude_select.h). Run by
 * tools/check_prelude_tokens_fresh.sh (ctest
 * prelude_tokens_generated_fresh), which diffs it against the checked-in file.
 */

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/lexer.h"
#include "velo/lang/prelude_select.h" /* velo_lang_prelude_split */
#include "velo/lang/prelude_tokens.h"
#include "velo/lang/stdlib.h"
#include "velo/lang/token.h"

int
main(void)
{
    const char *src = velo_lang_stdlib_source("prelude", strlen("prelude"));
    if (src == NULL) {
        fputs("prelude_tokens_gen: no embedded prelude\n", stderr);
        return 1;
    }
    size_t len = strlen(src);
    velo_token_list_t t;
    if (velo_lexer_run(src, len, &t) != VELO_SUCCESS) {
        fprintf(stderr, "prelude_tokens_gen: the prelude does not lex: %s\n",
                t.error_msg);
        velo_token_list_destroy(&t);
        return 1;
    }
    printf("/**\n"
           " * GENERATED FILE -- DO NOT EDIT BY HAND.\n"
           " * SPDX-License-Identifier: GPL-2.0-or-later WITH "
           "AdditionRef-Velo-Tool\n"
           " *\n"
           " * The embedded src/velo/lang/stdlib/prelude.velo, lexed by\n"
           " * tools/prelude_tokens_gen.c (see prelude_tokens.h). Regenerate:\n"
           " * tools/check_prelude_tokens_fresh.sh --fix <generator>.\n"
           " */\n\n"
           "#include \"velo/lang/prelude_tokens.h\"\n\n");
    printf("const uint64_t velo_lang_prelude_tokens_source_hash =\n"
           "    UINT64_C(0x%016" PRIx64 ");\n",
           velo_lang_prelude_tokens_hash(src, len));
    printf("const size_t velo_lang_prelude_tokens_source_len = %zuu;\n", len);
    printf("const size_t velo_lang_prelude_tok_count = %zuu;\n", t.count);
    printf("const size_t velo_lang_prelude_comment_count = %zuu;\n\n",
           t.comment_count);
    printf("const velo_lang_prelude_tok_row_t velo_lang_prelude_toks[] = {\n");
    for (size_t i = 0; i < t.count; i++) {
        const velo_token_t *k = &t.tokens[i];
        if (k->lexeme == NULL) {
            printf("    {VELO_TOK_%s, VELO_LANG_PRELUDE_NO_LEXEME, %" PRIu32
                   "u, %" PRIu32 "u, %" PRIu32 "u},\n",
                   velo_token_kind_name(k->kind), k->length, k->line, k->col);
        } else {
            printf("    {VELO_TOK_%s, %zuu, %" PRIu32 "u, %" PRIu32
                   "u, %" PRIu32 "u},\n",
                   velo_token_kind_name(k->kind),
                   (size_t)(k->lexeme - t.source), k->length, k->line, k->col);
        }
    }
    printf("};\n\n");
    printf("const velo_lang_prelude_comment_row_t velo_lang_prelude_comments[] "
           "= {\n");
    for (size_t i = 0; i < t.comment_count; i++) {
        const velo_comment_t *c = &t.comments[i];
        printf("    {%zuu, %" PRIu32 "u, %" PRIu32 "u, %s},\n",
               (size_t)(c->text - t.source), c->len, c->line,
               c->trailing ? "true" : "false");
    }
    if (t.comment_count == 0) {
        printf("    {0u, 0u, 1u, false},\n");
    }
    printf("};\n\n");
    const velo_prelude_tokens_t pre = {.toks = t.tokens, .count = t.count};
    size_t nranges = velo_lang_prelude_split(&pre, NULL);
    velo_prelude_range_t *ranges = calloc(nranges + 1, sizeof *ranges);
    if (ranges == NULL) {
        fputs("prelude_tokens_gen: out of memory\n", stderr);
        velo_token_list_destroy(&t);
        return 1;
    }
    (void)velo_lang_prelude_split(&pre, ranges);
    printf("const size_t velo_lang_prelude_range_count = %zuu;\n\n", nranges);
    printf("const velo_lang_prelude_range_row_t velo_lang_prelude_ranges[] = "
           "{\n");
    for (size_t i = 0; i < nranges; i++) {
        printf("    {%zuu, %zuu, %" PRIu32 "u},\n", ranges[i].lo, ranges[i].hi,
               ranges[i].last_line);
    }
    if (nranges == 0) {
        printf("    {0u, 0u, 0u},\n");
    }
    printf("};\n");
    free(ranges);
    velo_token_list_destroy(&t);
    return 0;
}
