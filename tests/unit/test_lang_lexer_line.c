/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_lexer_line.c
 * @brief The lexer one line at a time (lexer_line.h): its own cases, and its
 *        agreement with velo_lexer_run over the corpus, every kind seen.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <dirent.h>
#endif

#include "velo/lang/lexer.h"
#include "velo/lang/lexer_line.h"
#include "velo/lang/token.h"

#include "unity.h"

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* One token of a line: its name, [start, end), the state after it. */
typedef struct {
    const char *name;
    int64_t start;
    int64_t end;
    int64_t state;
} line_tok_t;

/* The tokens of @p line from @p state (SPACE included), at most @p cap;
 * returns the count and leaves the line's carried-out state in @p *out. */
static size_t
scan_line(const char *line, int64_t state, line_tok_t *toks, size_t cap,
          int64_t *out)
{
    size_t n = 0;
    int64_t pos = 0;
    int64_t st = state;
    for (;;) {
        int64_t end = -1;
        int64_t after = -1;
        int64_t code = velo_lexer_line_token(line, (int64_t)strlen(line), pos,
                                             st, &end, &after);
        if (code == VELO_LEXER_LINE_END) {
            break;
        }
        const char *name = velo_lexer_line_kind_name(code);
        TEST_ASSERT_TRUE_MESSAGE(end > pos, "a token must advance");
        TEST_ASSERT_TRUE(n < cap);
        toks[n++] = (line_tok_t){name, pos, end, after};
        pos = end;
        st = after;
    }
    *out = st;
    return n;
}

/* Asserts the names of @p line's tokens (SPACE included), "|"-joined. */
static void
assert_names(const char *line, int64_t state, const char *want,
             int64_t want_state)
{
    line_tok_t toks[64];
    int64_t out = -1;
    size_t n = scan_line(line, state, toks, 64, &out);
    char got[1024] = "";
    size_t used = 0;
    for (size_t i = 0; i < n && used < sizeof got; i++) {
        int w = snprintf(got + used, sizeof got - used, "%s%s",
                         i > 0 ? "|" : "", toks[i].name);
        used += w > 0 ? (size_t)w : 0;
    }
    TEST_ASSERT_EQUAL_STRING_MESSAGE(want, got, line);
    TEST_ASSERT_EQUAL_INT64_MESSAGE(want_state, out, line);
}

static void
test_line_tokens_name_the_lexer_kinds(void)
{
    assert_names("task f(x: int) -> int:", VELO_LEXER_LINE_CODE,
                 "KW_TASK|SPACE|IDENT|LPAREN|IDENT|COLON|SPACE|IDENT|RPAREN|"
                 "SPACE|ARROW|SPACE|IDENT|COLON",
                 VELO_LEXER_LINE_CODE);
    assert_names("    @extern[name=\"f\"]  # why", VELO_LEXER_LINE_CODE,
                 "SPACE|AT|IDENT|LBRACKET|IDENT|ASSIGN|STRING|RBRACKET|SPACE|"
                 "COMMENT",
                 VELO_LEXER_LINE_CODE);
    assert_names("x = 1.5e3 + 0x1f + 50ms", VELO_LEXER_LINE_CODE,
                 "IDENT|SPACE|ASSIGN|SPACE|FLOAT|SPACE|PLUS|SPACE|INT|SPACE|"
                 "PLUS|SPACE|DURATION",
                 VELO_LEXER_LINE_CODE);
    assert_names("\t\r", VELO_LEXER_LINE_CODE, "SPACE", VELO_LEXER_LINE_CODE);
    /* A CRLF line: the carriage return is a blank, never the comment's. */
    assert_names("x = 1  # c\r", VELO_LEXER_LINE_CODE,
                 "IDENT|SPACE|ASSIGN|SPACE|INT|SPACE|COMMENT|SPACE",
                 VELO_LEXER_LINE_CODE);
    assert_names("doc\r", VELO_LEXER_LINE_STRING, "STRING",
                 VELO_LEXER_LINE_STRING);
    /* A tab is a blank in the indentation only, as velo_lexer_run says. */
    assert_names("\tx\ty", VELO_LEXER_LINE_CODE, "SPACE|IDENT|ERROR|IDENT",
                 VELO_LEXER_LINE_CODE);
}

/* A triple-quoted string open at a line's end carries into the next line, and
 * closes where the lexer's own rule says. */
static void
test_open_triple_string_carries(void)
{
    assert_names("    \"\"\"A doc", VELO_LEXER_LINE_CODE, "SPACE|STRING",
                 VELO_LEXER_LINE_STRING);
    assert_names("still \"inside\" it", VELO_LEXER_LINE_STRING, "STRING",
                 VELO_LEXER_LINE_STRING);
    assert_names("end.\"\"\" + x", VELO_LEXER_LINE_STRING,
                 "STRING|SPACE|PLUS|SPACE|IDENT", VELO_LEXER_LINE_CODE);
    assert_names("\"\"\"\"", VELO_LEXER_LINE_STRING, "STRING|ERROR",
                 VELO_LEXER_LINE_CODE);
    assert_names("\"\"\"one line\"\"\"", VELO_LEXER_LINE_CODE, "STRING",
                 VELO_LEXER_LINE_CODE);
    assert_names("\"\"\"\"\"\" x", VELO_LEXER_LINE_CODE, "STRING|SPACE|IDENT",
                 VELO_LEXER_LINE_CODE);
}

/* What velo_lexer_run refuses is ERROR, and the line goes on after it. */
static void
test_refusals_are_error_and_the_line_goes_on(void)
{
    assert_names("x = \"open", VELO_LEXER_LINE_CODE,
                 "IDENT|SPACE|ASSIGN|SPACE|ERROR|IDENT", VELO_LEXER_LINE_CODE);
    assert_names("\"a\\q\" ok", VELO_LEXER_LINE_CODE, "ERROR|SPACE|IDENT",
                 VELO_LEXER_LINE_CODE);
    assert_names("velo__x a___b", VELO_LEXER_LINE_CODE, "ERROR|SPACE|ERROR",
                 VELO_LEXER_LINE_CODE);
    assert_names("true False", VELO_LEXER_LINE_CODE,
                 "KW_TRUE_OLD|SPACE|KW_FALSE", VELO_LEXER_LINE_CODE);
    /* An unknown escape in a triple-quoted string's piece of a line. */
    assert_names("\"\"\"a\\q", VELO_LEXER_LINE_CODE, "ERROR",
                 VELO_LEXER_LINE_STRING);
    assert_names("a\\q\"\"\" x", VELO_LEXER_LINE_STRING, "ERROR|SPACE|IDENT",
                 VELO_LEXER_LINE_CODE);
    /* A "..." split across a raw newline is two lines with one unclosed
     * quote each; the lexer refuses it the same way. */
    assert_names("s = \"ab", VELO_LEXER_LINE_CODE,
                 "IDENT|SPACE|ASSIGN|SPACE|ERROR|IDENT", VELO_LEXER_LINE_CODE);
    assert_names("cd\"", VELO_LEXER_LINE_CODE, "IDENT|ERROR",
                 VELO_LEXER_LINE_CODE);
    /* A character no rule matches is one ERROR, its bytes whole. */
    line_tok_t toks[8] = {0};
    int64_t out = -1;
    size_t n = scan_line("\xc3\xa9$", VELO_LEXER_LINE_CODE, toks, 8, &out);
    TEST_ASSERT_EQUAL_size_t(2, n);
    TEST_ASSERT_EQUAL_STRING("ERROR", toks[0].name);
    TEST_ASSERT_EQUAL_INT64(2, toks[0].end);
    TEST_ASSERT_EQUAL_STRING("ERROR", toks[1].name);
}

static void
test_ends_and_bad_arguments(void)
{
    int64_t end = 7;
    int64_t st = 7;
    TEST_ASSERT_EQUAL_INT64(
        VELO_LEXER_LINE_END,
        velo_lexer_line_token(NULL, 0, 0, VELO_LEXER_LINE_CODE, &end, &st));
    TEST_ASSERT_EQUAL_INT64(
        VELO_LEXER_LINE_END,
        velo_lexer_line_token("ab", 2, 2, VELO_LEXER_LINE_CODE, &end, &st));
    TEST_ASSERT_EQUAL_INT64(2, end);
    TEST_ASSERT_EQUAL_INT64(
        VELO_LEXER_LINE_END,
        velo_lexer_line_token("ab", 2, -1, VELO_LEXER_LINE_CODE, &end, &st));
    TEST_ASSERT_EQUAL_INT64(
        VELO_LEXER_LINE_END,
        velo_lexer_line_token("", 0, 0, VELO_LEXER_LINE_STRING, &end, &st));
    TEST_ASSERT_EQUAL_INT64(VELO_LEXER_LINE_STRING, st);
    TEST_ASSERT_EQUAL_INT64(
        VELO_TOK_IDENT,
        velo_lexer_line_token("ab", 2, 1, VELO_LEXER_LINE_CODE, NULL, NULL));
    TEST_ASSERT_EQUAL_STRING("",
                             velo_lexer_line_kind_name(VELO_LEXER_LINE_END));
    TEST_ASSERT_EQUAL_STRING(
        "", velo_lexer_line_kind_name(VELO_LEXER_LINE_COMMENT + 1));
    TEST_ASSERT_EQUAL_STRING("EOF", velo_lexer_line_kind_name(VELO_TOK_EOF));
}

#if !defined(_WIN32)

/* One expected or seen token: 1-based line and column, byte length, name. */
typedef struct {
    uint32_t line;
    uint32_t col;
    uint32_t len;
    const char *name;
} pos_tok_t;

typedef struct {
    pos_tok_t *v;
    size_t n;
    size_t cap;
} pos_list_t;

static void
pos_push(pos_list_t *l, uint32_t line, uint32_t col, uint32_t len,
         const char *name)
{
    if (l->n == l->cap) {
        size_t cap = l->cap == 0 ? 256 : l->cap * 2;
        pos_tok_t *grown = (pos_tok_t *)realloc(l->v, cap * sizeof *grown);
        TEST_ASSERT_NOT_NULL(grown);
        l->v = grown;
        l->cap = cap;
    }
    l->v[l->n++] = (pos_tok_t){line, col, len, name};
}

static int
pos_cmp(const void *a, const void *b)
{
    const pos_tok_t *x = (const pos_tok_t *)a;
    const pos_tok_t *y = (const pos_tok_t *)b;
    if (x->line != y->line) {
        return x->line < y->line ? -1 : 1;
    }
    return x->col < y->col ? -1 : x->col > y->col ? 1 : 0;
}

/* The kinds the corpus showed, by velo_token_kind_t. */
static bool g_seen[VELO_TOK_KIND_COUNT];
static size_t g_files;

static void
mark_seen(const char *name)
{
    for (int k = 0; k < VELO_TOK_KIND_COUNT; k++) {
        if (strcmp(name, velo_token_kind_name((velo_token_kind_t)k)) == 0) {
            g_seen[k] = true;
        }
    }
}

/* What velo_lexer_run says of @p src, as line-mode tokens: each token (a
 * multi-line one cut at its newlines), each comment. */
static void
whole_file_tokens(const velo_token_list_t *list, pos_list_t *out)
{
    for (size_t i = 0; i < list->count; i++) {
        const velo_token_t *t = &list->tokens[i];
        if (t->kind == VELO_TOK_EOF || t->kind == VELO_TOK_NEWLINE ||
            t->kind == VELO_TOK_INDENT || t->kind == VELO_TOK_DEDENT) {
            continue;
        }
        const char *name = velo_token_kind_name(t->kind);
        uint32_t line = t->line;
        uint32_t col = t->col;
        uint32_t seg = 0;
        for (uint32_t k = 0; k <= t->length; k++) {
            if (k == t->length || t->lexeme[k] == '\n') {
                if (k > seg) {
                    pos_push(out, line, col, k - seg, name);
                }
                line++;
                col = 1;
                seg = k + 1;
            }
        }
    }
    for (size_t i = 0; i < list->comment_count; i++) {
        const velo_comment_t *c = &list->comments[i];
        const char *ls = c->text;
        while (ls > list->source && ls[-1] != '\n') {
            ls--;
        }
        pos_push(out, c->line, (uint32_t)(c->text - ls) + 1, c->len, "COMMENT");
    }
    if (out->n > 1) {
        qsort(out->v, out->n, sizeof *out->v, pos_cmp);
    }
}

/* The same source line by line through velo_lexer_line_token. */
static void
line_mode_tokens(const char *src, size_t len, pos_list_t *out)
{
    int64_t state = VELO_LEXER_LINE_CODE;
    uint32_t line = 1;
    size_t at = 0;
    while (at <= len) {
        size_t eol = at;
        while (eol < len && src[eol] != '\n') {
            eol++;
        }
        size_t n = eol - at;
        char *text = (char *)malloc(n + 1);
        TEST_ASSERT_NOT_NULL(text);
        memcpy(text, src + at, n);
        text[n] = '\0';
        int64_t pos = 0;
        for (;;) {
            int64_t end = 0;
            int64_t after = 0;
            int64_t code = velo_lexer_line_token(text, (int64_t)n, pos, state,
                                                 &end, &after);
            if (code == VELO_LEXER_LINE_END) {
                break;
            }
            const char *name = velo_lexer_line_kind_name(code);
            if (strcmp(name, "SPACE") != 0) {
                pos_push(out, line, (uint32_t)pos + 1, (uint32_t)(end - pos),
                         name);
                mark_seen(name);
            }
            pos = end;
            state = after;
        }
        free(text);
        if (eol >= len) {
            break;
        }
        at = eol + 1;
        line++;
    }
}

/* @p src (named @p path) lexed whole and line by line: the same tokens at the
 * same places. A source the lexer refuses is skipped (a lang case may be a
 * lexing error), as is a CRLF one (a line here has no carriage return). */
static void
agree_on_source(const char *path, const char *src, size_t len)
{
    velo_token_list_t list;
    if (velo_lexer_run(src, len, &list) != VELO_SUCCESS ||
        memchr(src, '\r', len) != NULL) {
        velo_token_list_destroy(&list);
        return;
    }
    pos_list_t whole = {0};
    pos_list_t lines = {0};
    whole_file_tokens(&list, &whole);
    line_mode_tokens(src, len, &lines);
    char where[512];
    for (size_t i = 0; i < whole.n && i < lines.n; i++) {
        const pos_tok_t *w = &whole.v[i];
        const pos_tok_t *l = &lines.v[i];
        snprintf(where, sizeof where, "%s:%u:%u: lexer %s/%u, line mode %s/%u",
                 path, w->line, w->col, w->name, w->len, l->name, l->len);
        TEST_ASSERT_TRUE_MESSAGE(w->line == l->line && w->col == l->col &&
                                     w->len == l->len &&
                                     strcmp(w->name, l->name) == 0,
                                 where);
    }
    snprintf(where, sizeof where, "%s: lexer %zu tokens, line mode %zu", path,
             whole.n, lines.n);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(whole.n, lines.n, where);
    g_files++;
    free(whole.v);
    free(lines.v);
    velo_token_list_destroy(&list);
}

static void
agree_on_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(f, path);
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0) {
        fclose(f);
        return;
    }
    size_t cap = (size_t)size;
    /* Zeroed, so the bytes read are NUL-terminated whatever fread says. */
    char *src = (char *)calloc(cap + 1, 1);
    TEST_ASSERT_NOT_NULL(src);
    size_t len = fread(src, 1, cap, f);
    fclose(f);
    agree_on_source(path, src, len);
    free(src);
}

/* Every `.velo` in @p dir; with @p recurse, its subdirectories' too (the
 * stdlib: a package is a subdirectory). */
static void
agree_on_dir(const char *dir, bool recurse)
{
    DIR *d = opendir(dir);
    TEST_ASSERT_NOT_NULL_MESSAGE(d, dir);
    for (struct dirent *e = readdir(d); e != NULL; e = readdir(d)) {
        if (e->d_name[0] == '.') {
            continue;
        }
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        size_t n = strlen(e->d_name);
        if (n <= 5 || strcmp(e->d_name + n - 5, ".velo") != 0) {
            DIR *sub = recurse ? opendir(path) : NULL;
            if (sub != NULL) {
                closedir(sub);
                agree_on_dir(path, true);
            }
            continue;
        }
        agree_on_file(path);
    }
    closedir(d);
}

/* Every corpus file, whole and line by line, the same tokens; and every
 * token kind the language has turns up (a new kind needs a corpus line). */
static void
test_line_mode_agrees_with_the_lexer_on_the_corpus(void)
{
    static const char *const dirs[] = {
        VELO_LANG_CASE_DIR,
        VELO_LANG_CASE_DIR "/codegen",
        VELO_LANG_CASE_DIR "/../../examples",
        VELO_LANG_CASE_DIR "/../../apps-velo",
        VELO_LANG_CASE_DIR "/../../src/velo/lang/stdlib",
        VELO_LANG_CASE_DIR "/../../modules/shell",
    };
    for (size_t i = 0; i < sizeof dirs / sizeof dirs[0]; i++) {
        agree_on_dir(dirs[i], strstr(dirs[i], "/stdlib") != NULL);
    }
    /* The tombstoned keywords lex but never parse, so no corpus file can
     * spell them (naming freeze R1). */
    static const char tombstones[] = "true false try except finally raise\n";
    agree_on_source("tombstones", tombstones, sizeof tombstones - 1);
    TEST_ASSERT_TRUE_MESSAGE(g_files > 100, "the corpus walk found no files");
    char missing[1024] = "";
    for (int k = 0; k < VELO_TOK_KIND_COUNT; k++) {
        if (k == VELO_TOK_EOF || k == VELO_TOK_NEWLINE ||
            k == VELO_TOK_INDENT || k == VELO_TOK_DEDENT ||
            k == VELO_TOK_ERROR || g_seen[k]) {
            continue;
        }
        size_t used = strlen(missing);
        snprintf(missing + used, sizeof missing - used, " %s",
                 velo_token_kind_name((velo_token_kind_t)k));
    }
    TEST_ASSERT_EQUAL_STRING_MESSAGE("", missing,
                                     "kinds no corpus file spells");
}

#endif /* !_WIN32 */

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_line_tokens_name_the_lexer_kinds);
    RUN_TEST(test_open_triple_string_carries);
    RUN_TEST(test_refusals_are_error_and_the_line_goes_on);
    RUN_TEST(test_ends_and_bad_arguments);
#if !defined(_WIN32)
    RUN_TEST(test_line_mode_agrees_with_the_lexer_on_the_corpus);
#endif
    return UNITY_END();
}
