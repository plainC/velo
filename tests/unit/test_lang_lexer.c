/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_lexer.c
 * @brief Unit tests for the domain.velo lexer (lexer.h).
 */

#include <stdio.h>
#include <string.h>

#include "velo/core/thread.h"
#include "velo/lang/lexer.h"
#include "velo/lang/mangle.h"
#include "velo/lang/mangle_reserved.h"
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

/* Lex @p src and assert the exact kind sequence (INDENT/DEDENT/NEWLINE/EOF
 * included). Frees the list. */
static void
assert_kinds(const char *src, const velo_token_kind_t *exp, size_t n)
{
    velo_token_list_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &list));
    if (list.count != n) {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "token count: got %zu want %zu (first got %s)", list.count, n,
                 velo_token_kind_name(list.tokens[0].kind));
        velo_token_list_destroy(&list);
        TEST_FAIL_MESSAGE(msg);
    }
    for (size_t i = 0; i < n; i++) {
        if (list.tokens[i].kind != exp[i]) {
            char msg[160];
            snprintf(msg, sizeof(msg), "token %zu: got %s want %s", i,
                     velo_token_kind_name(list.tokens[i].kind),
                     velo_token_kind_name(exp[i]));
            velo_token_list_destroy(&list);
            TEST_FAIL_MESSAGE(msg);
        }
    }
    velo_token_list_destroy(&list);
}

/* True if token @p t's lexeme equals C-string @p s. */
static bool
lexeme_is(const velo_token_t *t, const char *s)
{
    return t->length == strlen(s) && memcmp(t->lexeme, s, t->length) == 0;
}

/* ========================================================================== */
/* Basic tokens                                                               */
/* ========================================================================== */

void
test_single_line_no_newline(void)
{
    const velo_token_kind_t exp[] = {VELO_TOK_KW_TASK, VELO_TOK_IDENT,
                                     VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("task main", exp, 4);
}

void
test_literals(void)
{
    const velo_token_kind_t exp[] = {
        VELO_TOK_INT,     VELO_TOK_FLOAT,   VELO_TOK_DURATION, VELO_TOK_STRING,
        VELO_TOK_FSTRING, VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("42 3.14 50ms \"hi\" f\"x\"", exp, 7);
}

/* Lex @p src and assert it is REJECTED as a syntax error. */
static void
assert_lex_error(const char *src)
{
    velo_token_list_t list;
    velo_error_code_t rc = velo_lexer_run(src, strlen(src), &list);
    if (rc == VELO_SUCCESS) {
        velo_token_list_destroy(&list);
        TEST_FAIL_MESSAGE(src);
    }
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_SYNTAX, rc);
    velo_token_list_destroy(&list);
}

/* The family joints (mangle.h) need TWO properties, and they are not the same
 * one. Both are asserted, because getting the second wrong shipped a live
 * collision that `--emit-c` reported as SUCCESS.
 *
 * 1. EACH JOINT HOLDS THE RESERVED RUN — so no source identifier can forge one,
 *    through the reservation that already exists rather than a second rule. The
 *    obvious spelling `___GENERIC_` fails here: `GENERIC_bar` is a legal name,
 *    so module `foo` + task `GENERIC_bar` forges what generic `foo` at `bar`
 *    mints, and closing THAT needs a banned word — backlog #30's root cause.
 *
 * 2. THE SET IS PREFIX-FREE — so a SEQUENCE of joints cannot re-parse. This is
 *    what pairwise-distinctness misses, and distinctness is what the first
 *    version of this test asserted: the COLLIDING configuration passed it. A
 *    joint's right operand is not always a source identifier — a mono clone's
 *    name is minted and holds a joint by design — so with MODULE as a bare
 *    `___`, `foo ___ GENERIC___GENERIC___int` (module foo's generic GENERIC at
 *    int) and `foo ___GENERIC___ GENERIC___int` (main's generic foo at
 *    GENERIC__[int]) are the SAME STRING. Every identifier legal, none holding
 *    the run. The reservation protects a joint in ISOLATION; only
 *    prefix-freeness protects a sequence of them. */
void
test_every_family_joint_holds_the_reserved_run(void)
{
    const char *const joints[] = {
        VELO_MANGLE_JOINT_MODULE,        VELO_MANGLE_JOINT_GENERIC,
        VELO_MANGLE_JOINT_INTERNAL,      VELO_MANGLE_JOINT_REBIND,
        VELO_MANGLE_JOINT_MEMBER,        VELO_MANGLE_JOINT_EXPANSION,
        VELO_MANGLE_JOINT_COMPREHENSION, VELO_MANGLE_JOINT_PACKAGE,
    };
    const size_t njoints = sizeof(joints) / sizeof(joints[0]);
    const size_t seplen = VELO_MANGLE_SEP_LEN;
    for (size_t i = 0; i < njoints; i++) {
        const size_t li = strlen(joints[i]);
        /* DELIMITED BY THE RUN ON BOTH SIDES. Holding it *somewhere* is not
         * enough, and both near-misses were tried and broke:
         *   `___GENERIC_` — `GENERIC_bar` is a legal name, so it is absorbed on
         *                   the RIGHT: module foo + task GENERIC_bar.
         *   `_GENERIC___` — `max_GENERIC` is a legal module, so it is absorbed
         *                   on the LEFT: that module + the MODULE joint.
         * An operand is a source identifier and may hold anything but the run,
         * so only a run on each side is out of its reach. */
        TEST_ASSERT_TRUE_MESSAGE(
            li >= seplen && memcmp(joints[i], VELO_MANGLE_SEP, seplen) == 0,
            "a family joint that does not START with the reserved run is "
            "absorbed by its left operand");
        TEST_ASSERT_TRUE_MESSAGE(
            memcmp(joints[i] + li - seplen, VELO_MANGLE_SEP, seplen) == 0,
            "a family joint that does not END with the reserved run is "
            "absorbed by its right operand");
        /* And therefore no source may spell one: the reservation covers every
         * family at once, which is the point of deriving them. */
        assert_lex_error(joints[i]);
    }
    /* PREFIX-FREE, every ordered pair. A bare `___` MODULE is delimited by the
     * run trivially (it IS the run) and passes both checks above and every
     * distinctness check — this is the only one it fails, and it shipped a
     * live collision. */
    for (size_t i = 0; i < njoints; i++) {
        for (size_t j = 0; j < njoints; j++) {
            const size_t li = strlen(joints[i]);
            if (i == j || li > strlen(joints[j])) {
                continue;
            }
            TEST_ASSERT_FALSE_MESSAGE(
                memcmp(joints[i], joints[j], li) == 0,
                "one family joint is a PREFIX of another: a sequence of joints "
                "re-parses, and two different names mint one C symbol");
        }
    }
}

void
test_reserved_underscore_run_rejected(void)
{
    /* `___` is how the compiler spells the names it generates, across families
     * that have nothing else to do with each other: a monomorphized generic
     * (max___GENERIC___int), a range loop's bound temps (k___INTERNAL___stop),
     * a module's namespace (math___floor). Reserving the RUN — which every
     * family's joint is built from — is what stops a program from writing one
     * and colliding. */
    assert_lex_error("pick___int"); /* a generic clone's shape */
    assert_lex_error("max___int");  /* another */
    assert_lex_error("___stop");    /* the temps of `for _ in …` */
    assert_lex_error("velo___t");   /* room for future generated names */
    assert_lex_error("x = a___b");  /* the general shape, mid-expression */
    assert_lex_error("____x");      /* four is three plus one */
    /* The one that made THREE necessary rather than two: with a `__` joint, a
     * loop over `_` mints `_` + `__` + `stop`, and `___stop` is writable —
     * its `__` sits inside a leading run, not between two names. A `___` joint
     * has no such hole, because no half can absorb it. Here that forged shape
     * is just another name holding `___`. */
    assert_lex_error("_____int");

    /* And TWO underscores are still yours, anywhere. This is the half that
     * makes the rule looser than reserving `__` would have been: dunders need
     * no exception, and an ordinary `a__b` is an ordinary name. */
    const velo_token_kind_t ok[] = {
        VELO_TOK_IDENT, VELO_TOK_IDENT,   VELO_TOK_IDENT,
        VELO_TOK_IDENT, VELO_TOK_IDENT,   VELO_TOK_IDENT,
        VELO_TOK_IDENT, VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("__str__ __eq__ __name__ _private trailing__ a__b k__stop", ok,
                 9);
}

void
test_runtime_prefix_rejected(void)
{
    /* A velo local is emitted into C verbatim, and the generated program is
     * full of `velo__` names it does not own. Writing one was not a velo error
     * at all: `velo__t: int = 5` type-checked, the VM printed 5, and only the C
     * backend fell over ("conflicting types for 'velo__t'") — a program that
     * works on one backend and cannot compile on the other, which is the
     * divergence class the `pi` bug belonged to. */
    assert_lex_error("velo__t");      /* the task pointer */
    assert_lex_error("velo__result"); /* its struct's members */
    assert_lex_error("velo__header");
    assert_lex_error(
        "velo__task_info"); /* defined by VELO_TASK_INFO in task.h */
    assert_lex_error("velo__anything"); /* the whole prefix, not a list */

    /* Only the doubled prefix is the runtime's — an ordinary name that merely
     * starts with `velo` is yours. */
    const velo_token_kind_t ok[] = {VELO_TOK_IDENT, VELO_TOK_IDENT,
                                    VELO_TOK_IDENT, VELO_TOK_NEWLINE,
                                    VELO_TOK_EOF};
    assert_kinds("velo velo_count velocity", ok, 5);
}

void
test_scientific_notation_literals(void)
{
    /* An exponent makes a literal a FLOAT even with no point, as in Python. */
    const velo_token_kind_t exp[] = {
        VELO_TOK_FLOAT, VELO_TOK_FLOAT,   VELO_TOK_FLOAT, VELO_TOK_FLOAT,
        VELO_TOK_FLOAT, VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("1e10 1E3 1e+3 1e-10 1.5e-3", exp, 7);

    /* The NEGATIVE exponent is the one that has to be got right: its `-` must
     * be pulled INTO the literal, not left to lex as the subtraction operator.
     * Assert the whole lexeme, because a split would still produce a FLOAT
     * first token and pass a kinds-only check. */
    velo_token_list_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run("1e-10", 5, &list));
    TEST_ASSERT_EQUAL_INT(VELO_TOK_FLOAT, list.tokens[0].kind);
    TEST_ASSERT_TRUE(lexeme_is(&list.tokens[0], "1e-10"));
    TEST_ASSERT_EQUAL_INT(VELO_TOK_NEWLINE, list.tokens[1].kind);
    velo_token_list_destroy(&list);

    /* And subtraction still subtracts: `1e1-10` is 1e1 MINUS 10, not a literal
     * that swallowed the operator. Longest-match takes `1e1` and stops. */
    const velo_token_kind_t sub[] = {VELO_TOK_FLOAT, VELO_TOK_MINUS,
                                     VELO_TOK_INT, VELO_TOK_NEWLINE,
                                     VELO_TOK_EOF};
    assert_kinds("1e1-10", sub, 5);

    /* `e` is also the CONSTANT, so the digits after it are not optional: with
     * none, this must lex exactly as it always did — INT then IDENT. */
    const velo_token_kind_t bare[] = {VELO_TOK_INT, VELO_TOK_IDENT,
                                      VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("1e", bare, 4);
    /* ...and a bare `e` in arithmetic is untouched. */
    const velo_token_kind_t konst[] = {VELO_TOK_FLOAT, VELO_TOK_STAR,
                                       VELO_TOK_IDENT, VELO_TOK_NEWLINE,
                                       VELO_TOK_EOF};
    assert_kinds("2.0 * e", konst, 5);
}

void
test_base_prefixed_int_literals(void)
{
    /* Hex/binary/octal all lex as INT (longest-match over the decimal rule). */
    const velo_token_kind_t exp[] = {VELO_TOK_INT,     VELO_TOK_INT,
                                     VELO_TOK_INT,     VELO_TOK_INT,
                                     VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("0xFF 0b1010 0o17 42", exp, 6);
    /* The lexeme keeps the prefix (parsed later). */
    velo_token_list_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run("0xDeadBeef", 10, &list));
    TEST_ASSERT_EQUAL_INT(VELO_TOK_INT, list.tokens[0].kind);
    TEST_ASSERT_TRUE(lexeme_is(&list.tokens[0], "0xDeadBeef"));
    velo_token_list_destroy(&list);

    /* A hex literal's `e` is a DIGIT, not an exponent — the float rules must
     * not reach into one. `0x1e` is 30, and would be a very quiet bug: it
     * still lexes as a single numeric token either way. */
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run("0x1e 0x1e5", 10, &list));
    TEST_ASSERT_EQUAL_INT(VELO_TOK_INT, list.tokens[0].kind);
    TEST_ASSERT_TRUE(lexeme_is(&list.tokens[0], "0x1e"));
    TEST_ASSERT_EQUAL_INT(VELO_TOK_INT, list.tokens[1].kind);
    TEST_ASSERT_TRUE(lexeme_is(&list.tokens[1], "0x1e5"));
    velo_token_list_destroy(&list);
}

void
test_operators(void)
{
    const velo_token_kind_t exp[] = {
        VELO_TOK_IDENT, VELO_TOK_EQ,      VELO_TOK_IDENT,
        VELO_TOK_ARROW, VELO_TOK_IDENT,   VELO_TOK_PLUSEQ,
        VELO_TOK_INT,   VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("a == b -> c += 1", exp, 9);
}

/* gitea #565: the five arithmetic augmented-assignment operators lex as ONE
 * token each (longest match over `*` `**` `/` `//` `%`), and their plain
 * neighbours still lex as before. */
void
test_augmented_assign_operators(void)
{
    const velo_token_kind_t exp[] = {
        VELO_TOK_IDENT,      VELO_TOK_STAREQ,     VELO_TOK_IDENT,
        VELO_TOK_SLASHEQ,    VELO_TOK_IDENT,      VELO_TOK_SLASHSLASHEQ,
        VELO_TOK_IDENT,      VELO_TOK_PERCENTEQ,  VELO_TOK_IDENT,
        VELO_TOK_STARSTAREQ, VELO_TOK_IDENT,      VELO_TOK_STARSTAR,
        VELO_TOK_IDENT,      VELO_TOK_SLASHSLASH, VELO_TOK_IDENT,
        VELO_TOK_NEWLINE,    VELO_TOK_EOF};
    assert_kinds("a *= b /= c //= d %= e **= f ** g // h", exp, 17);
}

/* gitea #1087: the five bitwise augmented-assignment operators lex as ONE
 * token each (longest match over `|` `&` `^` `<<` `>>` `<=` `>=`), and
 * their plain neighbours still lex as before. */
void
test_bitwise_augmented_assign_operators(void)
{
    const velo_token_kind_t exp[] = {
        VELO_TOK_IDENT, VELO_TOK_PIPEEQ,  VELO_TOK_IDENT, VELO_TOK_AMPEQ,
        VELO_TOK_IDENT, VELO_TOK_CARETEQ, VELO_TOK_IDENT, VELO_TOK_SHLEQ,
        VELO_TOK_IDENT, VELO_TOK_SHREQ,   VELO_TOK_IDENT, VELO_TOK_PIPE,
        VELO_TOK_IDENT, VELO_TOK_SHL,     VELO_TOK_IDENT, VELO_TOK_SHR,
        VELO_TOK_IDENT, VELO_TOK_LE,      VELO_TOK_IDENT, VELO_TOK_GE,
        VELO_TOK_IDENT, VELO_TOK_AMP,     VELO_TOK_IDENT, VELO_TOK_CARET,
        VELO_TOK_IDENT, VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("a |= b &= c ^= d <<= e >>= f | g << h >> i <= j >= k & l ^ m",
                 exp, 27);
}

void
test_power_shift_bitwise_operators(void)
{
    /* Longest-match: `**` is STARSTAR (not STAR STAR), `//` SLASHSLASH,
     * `<<`/`>>` SHL/SHR (not two LT/GT). */
    const velo_token_kind_t exp[] = {
        VELO_TOK_INT, VELO_TOK_STARSTAR, VELO_TOK_INT, VELO_TOK_SLASHSLASH,
        VELO_TOK_INT, VELO_TOK_SHL,      VELO_TOK_INT, VELO_TOK_SHR,
        VELO_TOK_INT, VELO_TOK_AMP,      VELO_TOK_INT, VELO_TOK_PIPE,
        VELO_TOK_INT, VELO_TOK_CARET,    VELO_TOK_INT, VELO_TOK_TILDE,
        VELO_TOK_INT, VELO_TOK_NEWLINE,  VELO_TOK_EOF};
    assert_kinds("2 ** 3 // 4 << 5 >> 6 & 7 | 8 ^ 9 ~ 1\n", exp, 19);
}

void
test_lexeme_text(void)
{
    velo_token_list_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run("total 42", 8, &list));
    TEST_ASSERT_EQUAL_INT(VELO_TOK_IDENT, list.tokens[0].kind);
    TEST_ASSERT_TRUE(lexeme_is(&list.tokens[0], "total"));
    TEST_ASSERT_EQUAL_UINT(1, list.tokens[0].line);
    TEST_ASSERT_EQUAL_UINT(1, list.tokens[0].col);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_INT, list.tokens[1].kind);
    TEST_ASSERT_TRUE(lexeme_is(&list.tokens[1], "42"));
    TEST_ASSERT_EQUAL_UINT(7, list.tokens[1].col);
    velo_token_list_destroy(&list);
}

void
test_keyword_vs_identifier(void)
{
    /* "inside" is a keyword; "insider" merely starts with it. */
    const velo_token_kind_t exp[] = {VELO_TOK_KW_INSIDE, VELO_TOK_IDENT,
                                     VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("inside insider", exp, 4);
}

void
test_duration_needs_no_space(void)
{
    const velo_token_kind_t with_space[] = {VELO_TOK_INT, VELO_TOK_IDENT,
                                            VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("40 ms", with_space, 4);

    const velo_token_kind_t glued[] = {VELO_TOK_DURATION, VELO_TOK_NEWLINE,
                                       VELO_TOK_EOF};
    assert_kinds("40ms", glued, 3);
}

/* gitea #22: a size literal is one token, and the forms around it keep
 * theirs: `0B1` stays binary, `0x1B` stays hex, a lowercase `kb` is a name. */
void
test_size_literal_tokens(void)
{
    const velo_token_kind_t sizes[] = {
        VELO_TOK_SIZE, VELO_TOK_SIZE, VELO_TOK_SIZE,    VELO_TOK_SIZE,
        VELO_TOK_SIZE, VELO_TOK_SIZE, VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("0B 1B 300KB 4MB 2GB 1TB", sizes, 8);

    const velo_token_kind_t around[] = {
        VELO_TOK_INT,  VELO_TOK_INT,   VELO_TOK_INT,     VELO_TOK_IDENT,
        VELO_TOK_SIZE, VELO_TOK_IDENT, VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("0B1 0x1B 10 kb 1KB KB", around, 8);
}

/* ========================================================================== */
/* Indentation                                                                */
/* ========================================================================== */

void
test_indent_dedent_single_level(void)
{
    const velo_token_kind_t exp[] = {
        VELO_TOK_KW_TASK, VELO_TOK_IDENT,   VELO_TOK_LPAREN, VELO_TOK_RPAREN,
        VELO_TOK_COLON,   VELO_TOK_NEWLINE, VELO_TOK_INDENT, VELO_TOK_KW_RETURN,
        VELO_TOK_INT,     VELO_TOK_NEWLINE, VELO_TOK_DEDENT, VELO_TOK_EOF};
    assert_kinds("task main():\n    return 0\n", exp, 12);
}

void
test_string_with_escaped_quote(void)
{
    /* `"a\"b"` is one STRING token: the escaped quote does not end it. */
    const velo_token_kind_t exp[] = {VELO_TOK_IDENT, VELO_TOK_ASSIGN,
                                     VELO_TOK_STRING, VELO_TOK_NEWLINE,
                                     VELO_TOK_EOF};
    assert_kinds("s = \"a\\\"b\"\n", exp, 5);
}

void
test_str_supported_escapes_lex(void)
{
    /* Every escape the str decoder knows still lexes (gitea #484): \n \t \r
     * \\ \" and the f-string brace escapes \{ \}, in a plain, a triple-quoted
     * and an f-string literal; raw strings and bytes literals are untouched
     * (r"\d" is verbatim, b"\x00" is the bytes escape set). */
    const char *ok[] = {
        "s = \"a\\nb\\tc\\rd\\\\e\\\"f\\{g\\}\"\n",
        "s = \"\"\"a\\n\\\\ x\"\"\"\n",
        "s = f\"a\\n{x}\\{\\}\"\n",
        "s = r\"\\d\\q\\x00\"\n",
        "s = b\"\\x00\\n\"\n",
        "s = \"\\\\x00\"\n",
        "c = '\\n'\nd = '\\\\'\ne = '\\''\nf = '\\\"'\n",
        "s = \"it\\'s\"\n",
        "s = f\"{'\\''}x\"\n",
        /* gitea #662: \xHH, exactly two hex digits, either case --
         * in a str, a triple-quoted str, an f-string and a char; a third
         * hex digit is an ordinary character after it. */
        "s = \"\\x00\\x1b\\x7f\\x7F\\x4a\\x4A2\"\n",
        "s = \"\"\"a\\x09\nb\"\"\"\n",
        "s = f\"\\x41{x}\\x7d\"\n",
        "c = '\\x00'\nd = '\\x7f'\ne = '\\x1B'\n",
        /* gitea #496: \x80-\xff is the code point U+0080-U+00FF. */
        "s = \"\\x80\\xe9\\xff\\xFF\\xFf\"\n",
        "s = \"\"\"a\\x80\nb\\xe9\"\"\"\n",
        "s = f\"\\xe9{x}\\xFF\"\n",
        "c = '\\x80'\nd = '\\xe9'\ne = '\\xff'\nf = '\\xFF'\n",
    };
    for (size_t i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        velo_token_list_t list;
        TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                              velo_lexer_run(ok[i], strlen(ok[i]), &list));
        velo_token_list_destroy(&list);
    }
}

static void
assert_unknown_escape(const char *src, uint32_t line, uint32_t col,
                      const char *frag)
{
    velo_token_list_t list;
    velo_error_code_t rc = velo_lexer_run(src, strlen(src), &list);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_SYNTAX, rc);
    TEST_ASSERT_EQUAL_UINT(line, list.error_line);
    TEST_ASSERT_EQUAL_UINT(col, list.error_col);
    TEST_ASSERT_NOT_NULL(strstr(list.error_msg, frag));
    TEST_ASSERT_NOT_NULL(strstr(list.error_msg, "raw string"));
    TEST_ASSERT_NOT_NULL(strstr(list.error_msg, "bytes literal"));
    velo_token_list_destroy(&list);
}

/* gitea #682: a backslash before a line break gets its own hint (no
 * "write '\\\\<newline>'" advice, no raw-string pointer). */
static void
assert_escape_line_break(const char *src, uint32_t line, uint32_t col,
                         const char *named)
{
    velo_token_list_t list;
    velo_error_code_t rc = velo_lexer_run(src, strlen(src), &list);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_SYNTAX, rc);
    TEST_ASSERT_EQUAL_UINT(line, list.error_line);
    TEST_ASSERT_EQUAL_UINT(col, list.error_col);
    TEST_ASSERT_NOT_NULL(strstr(list.error_msg, "unknown escape '\\"));
    TEST_ASSERT_NOT_NULL(strstr(list.error_msg, named));
    TEST_ASSERT_NOT_NULL(strstr(list.error_msg, "does not continue"));
    TEST_ASSERT_NOT_NULL(strstr(list.error_msg, "triple-quoted"));
    /* The tail survives the VELO_LEXER_ERROR_MAX cap. */
    TEST_ASSERT_NOT_NULL(strstr(list.error_msg, "join with +"));
    TEST_ASSERT_NULL(strstr(list.error_msg, "for a backslash"));
    velo_token_list_destroy(&list);
}

static void
assert_unknown_escape_char(const char *src, uint32_t line, uint32_t col,
                           const char *frag)
{
    velo_token_list_t list;
    velo_error_code_t rc = velo_lexer_run(src, strlen(src), &list);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_SYNTAX, rc);
    TEST_ASSERT_EQUAL_UINT(line, list.error_line);
    TEST_ASSERT_EQUAL_UINT(col, list.error_col);
    TEST_ASSERT_NOT_NULL(strstr(list.error_msg, frag));
    velo_token_list_destroy(&list);
}

void
test_error_unknown_str_escape(void)
{
    /* Backslash columns are 1-based. */
    assert_unknown_escape("s = \"a\\y00\"\n", 1, 7,
                          "unknown escape '\\y' in a str");
    assert_unknown_escape("s = \"\\d+\"\n", 1, 6, "unknown escape '\\d'");
    assert_unknown_escape("\n\ns = \"ab\\q\"\n", 3, 8, "unknown escape '\\q'");
    /* A char literal too (gitea #495): '\0' was the char '0'. */
    assert_unknown_escape_char("c = '\\0'\n", 1, 6,
                               "unknown escape '\\0' in a char");
    assert_unknown_escape_char("c = '\\{'\n", 1, 6,
                               "unknown escape '\\{' in a char");
    /* An f-string is refused too, named as one. */
    assert_unknown_escape("s = f\"{x}\\z\"\n", 1, 10,
                          "unknown escape '\\z' in an f-string");
    /* Inside a triple-quoted string the line/col follow the newlines. */
    assert_unknown_escape("s = \"\"\"a\nbc\\e\"\"\"\n", 2, 3,
                          "unknown escape '\\e'");
    /* The character after the backslash is named, never a raw byte: a line
     * break, and a non-ASCII character shown whole. */
    assert_escape_line_break("s = \"\"\"a\\\nb\"\"\"\n", 1, 9, "<newline>");
    assert_escape_line_break("s = \"\"\"a\\\r\nb\"\"\"\n", 1, 9,
                             "<carriage return>");
    assert_escape_line_break("s = \"a\\\nb\"\n", 1, 7, "<newline>");
    assert_escape_line_break("s = f\"{x}\\\r\nb\"\n", 1, 10,
                             "<carriage return>' in an f-string");
    assert_unknown_escape("s = \"a\\\xc3\xa9\"\n", 1, 7,
                          "unknown escape '\\\xc3\xa9' in a str");
    assert_unknown_escape_char("c = '\\\xc3\xa9'\n", 1, 6,
                               "unknown escape '\\\xc3\xa9' in a char");
    /* The first bad escape wins, after a good one. */
    assert_unknown_escape("s = \"\\n\\k\\j\"\n", 1, 8, "unknown escape '\\k'");
}

static void
assert_bad_hex_escape(const char *src, uint32_t col, const char *frag)
{
    velo_token_list_t list;
    velo_error_code_t rc = velo_lexer_run(src, strlen(src), &list);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_SYNTAX, rc, src);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(1, list.error_line, src);
    TEST_ASSERT_EQUAL_UINT_MESSAGE(col, list.error_col, src);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(list.error_msg, frag), list.error_msg);
    velo_token_list_destroy(&list);
}

void
test_error_bad_hex_escape(void)
{
    /* gitea #662: `\x` takes exactly two hex digits and an ASCII value, in
     * a str, an f-string and a char literal alike; the error is at the
     * backslash and says which rule. */
    const char *digits = "takes exactly two hex digits";
    assert_bad_hex_escape("s = \"\\x\"\n", 6, digits);
    assert_bad_hex_escape("s = \"\\x4\"\n", 6, digits);
    assert_bad_hex_escape("s = \"ab\\xZZ\"\n", 8, digits);
    assert_bad_hex_escape("s = \"\\x4g\"\n", 6, digits);
    assert_bad_hex_escape("s = f\"{x}\\xq1\"\n", 10, digits);
    assert_bad_hex_escape("c = '\\x'\n", 6, digits);
    assert_bad_hex_escape("c = '\\x4'\n", 6, digits);
    assert_bad_hex_escape("c = '\\xZZ'\n", 6, digits);
    /* The malformed forms stay refused after a high escape (gitea #496). */
    assert_bad_hex_escape("s = \"\\xe9\\x\"\n", 10, digits);
    assert_bad_hex_escape("c = '\\xf'\n", 6, digits);
}

void
test_raw_string(void)
{
    /* `r"\d\w"` is ONE RSTRING token — the `r` is not a separate IDENT (longest
     * match), the backslashes are kept verbatim, and the lexeme includes the
     * `r"` prefix so the decoder can auto-detect it. */
    velo_token_list_t list;
    const char *src = "p = r\"\\d\\w\"\n";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &list));
    size_t si = 0;
    while (list.tokens[si].kind != VELO_TOK_RSTRING &&
           list.tokens[si].kind != VELO_TOK_EOF) {
        si++;
    }
    TEST_ASSERT_EQUAL_INT(VELO_TOK_RSTRING, list.tokens[si].kind);
    TEST_ASSERT_TRUE(lexeme_is(&list.tokens[si], "r\"\\d\\w\""));
    velo_token_list_destroy(&list);

    /* `r"a\"b"` is one RSTRING: the escape-aware rule means `\"` does not end
     * the raw string, exactly as for a normal string. */
    const velo_token_kind_t exp[] = {VELO_TOK_IDENT, VELO_TOK_ASSIGN,
                                     VELO_TOK_RSTRING, VELO_TOK_NEWLINE,
                                     VELO_TOK_EOF};
    assert_kinds("s = r\"a\\\"b\"\n", exp, 5);
}

/* gitea #356 S1: `b"…"` is ONE BYTES token (longest match beats the IDENT
 * rule, so the `b` is not a separate identifier), the lexeme keeps the `b"`
 * prefix for the decoder, and the escape-aware body means `\"` does not end
 * it. A bare `b` stays an IDENT, and `b "x"` (a space) is IDENT STRING. The
 * body RULES (ASCII-only, the escape set, \xHH) are the parser's — see
 * test_lang_parser.c's test_bytes_literal_body. */
void
test_bytes_literal(void)
{
    velo_token_list_t list;
    const char *src = "p = b\"a\\x00\\\"b\"\n";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &list));
    size_t si = 0;
    while (list.tokens[si].kind != VELO_TOK_BYTES &&
           list.tokens[si].kind != VELO_TOK_EOF) {
        si++;
    }
    TEST_ASSERT_EQUAL_INT(VELO_TOK_BYTES, list.tokens[si].kind);
    TEST_ASSERT_TRUE(lexeme_is(&list.tokens[si], "b\"a\\x00\\\"b\""));
    velo_token_list_destroy(&list);

    const velo_token_kind_t exp[] = {VELO_TOK_IDENT, VELO_TOK_ASSIGN,
                                     VELO_TOK_BYTES, VELO_TOK_NEWLINE,
                                     VELO_TOK_EOF};
    assert_kinds("s = b\"\"\n", exp, 5);
    const velo_token_kind_t exp2[] = {VELO_TOK_IDENT, VELO_TOK_ASSIGN,
                                      VELO_TOK_IDENT, VELO_TOK_NEWLINE,
                                      VELO_TOK_EOF};
    assert_kinds("s = b\n", exp2, 5);
    const velo_token_kind_t exp3[] = {VELO_TOK_IDENT,   VELO_TOK_ASSIGN,
                                      VELO_TOK_IDENT,   VELO_TOK_STRING,
                                      VELO_TOK_NEWLINE, VELO_TOK_EOF};
    assert_kinds("s = b \"x\"\n", exp3, 6);
    /* An unterminated b" is a lexer error like an unterminated string. */
    assert_lex_error("s = b\"abc\n");
}

void
test_raw_newline_in_a_single_quoted_literal_is_an_error(void)
{
    /* Every single-quoted form ends on its line; the error sits at the
     * opening quote and names both ways out. */
    static const struct {
        const char *src;
        uint32_t col;
    } rows[] = {
        {"s = \"ab\ncd\"\n", 5},  {"s = 'a\nb'\n", 5},
        {"s = f\"ab\ncd\"\n", 5}, {"s = r\"ab\ncd\"\n", 5},
        {"s = b\"ab\ncd\"\n", 5}, {"f(\"ab\ncd\")\n", 3},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        velo_token_list_t list;
        velo_error_code_t rc =
            velo_lexer_run(rows[i].src, strlen(rows[i].src), &list);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_SYNTAX, rc, rows[i].src);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(1, list.error_line, rows[i].src);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(rows[i].col, list.error_col,
                                         rows[i].src);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(list.error_msg, "\\n"),
                                     rows[i].src);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(list.error_msg, "triple-quoted"),
                                     rows[i].src);
        velo_token_list_destroy(&list);
    }
    /* A triple-quoted opener with no closer says so, at the opener. */
    static const struct {
        const char *src;
        uint32_t col;
    } open3[] = {{"s = \"\"\"abc\n", 5}, {"s = r\"\"\"a\n", 5}};
    for (size_t i = 0; i < sizeof open3 / sizeof open3[0]; i++) {
        velo_token_list_t list;
        velo_error_code_t rc =
            velo_lexer_run(open3[i].src, strlen(open3[i].src), &list);
        TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_ERROR_LANG_SYNTAX, rc, open3[i].src);
        TEST_ASSERT_EQUAL_UINT32_MESSAGE(open3[i].col, list.error_col,
                                         open3[i].src);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(list.error_msg, "never closed"),
                                     open3[i].src);
        velo_token_list_destroy(&list);
    }
    /* Still fine: a triple-quoted string spans lines, an escaped \n is one
     * line, and a quote inside a comment is no literal. */
    const velo_token_kind_t ok[] = {VELO_TOK_IDENT, VELO_TOK_ASSIGN,
                                    VELO_TOK_STRING, VELO_TOK_NEWLINE,
                                    VELO_TOK_EOF};
    assert_kinds("s = \"\"\"ab\ncd\"\"\"\n", ok, 5);
    assert_kinds("s = \"ab\\ncd\"\n", ok, 5);
    assert_kinds("s = \"ab\" # it's \"\n", ok, 5);
}

void
test_triple_quoted_string(void)
{
    /* A multi-line `"""…"""` is one STRING token, and the code after it keeps
     * the right line number (the internal newlines are counted). */
    velo_token_list_t list;
    const char *src = "task f():\n    \"\"\"line1\n    line2\"\"\"\n"
                      "    return 0\n";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &list));
    size_t si = 0;
    while (list.tokens[si].kind != VELO_TOK_STRING) {
        si++;
    }
    TEST_ASSERT_TRUE(
        lexeme_is(&list.tokens[si], "\"\"\"line1\n    line2\"\"\""));
    TEST_ASSERT_EQUAL_UINT(2, list.tokens[si].line);
    size_t ri = 0;
    while (list.tokens[ri].kind != VELO_TOK_KW_RETURN) {
        ri++;
    }
    TEST_ASSERT_EQUAL_UINT(4,
                           list.tokens[ri].line); /* string spanned 2 lines */
    velo_token_list_destroy(&list);
}

void
test_crlf_line_endings(void)
{
    /* A CRLF source (e.g. a Windows checkout, read in binary) lexes the same as
     * LF: a blank line, a comment line, and content lines all end at '\n' with
     * the '\r' skipped as whitespace. */
    const velo_token_kind_t exp[] = {
        VELO_TOK_KW_TASK, VELO_TOK_IDENT,   VELO_TOK_LPAREN, VELO_TOK_RPAREN,
        VELO_TOK_COLON,   VELO_TOK_NEWLINE, VELO_TOK_INDENT, VELO_TOK_KW_RETURN,
        VELO_TOK_INT,     VELO_TOK_NEWLINE, VELO_TOK_DEDENT, VELO_TOK_EOF};
    assert_kinds("# c\r\n\r\ntask main():\r\n    return 0\r\n", exp, 12);
}

/* The same source with every '\n' written as "\r\n": every token and comment
 * lands on the same line AND column (a fault or debugger position at the end
 * of a line must not shift by one on a Windows checkout). */
void
test_crlf_positions_match_lf(void)
{
    static const char lf[] =
        "\"\"\"Module.\"\"\"\n"
        "# own-line comment\n"
        "\n"
        "task build(n: int, acc: List[int]) -> List[int]:\n"
        "    \"\"\"Two\n"
        "    lines.\"\"\"\n"
        "    xs = [1,\n"
        "          2]  # trailing\n"
        "    if n == 0:   \n"
        "        return acc\n"
        "    s = f\"{n} done\"\n"
        "    return build(n - 1, acc)\n";
    char crlf[sizeof lf * 2];
    size_t j = 0;
    for (size_t i = 0; lf[i] != '\0'; i++) {
        if (lf[i] == '\n') {
            crlf[j++] = '\r';
        }
        crlf[j++] = lf[i];
    }
    crlf[j] = '\0';

    velo_token_list_t a;
    velo_token_list_t b;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(lf, strlen(lf), &a));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(crlf, j, &b));
    TEST_ASSERT_EQUAL_size_t(a.count, b.count);
    for (size_t i = 0; i < a.count; i++) {
        TEST_ASSERT_EQUAL_INT(a.tokens[i].kind, b.tokens[i].kind);
        TEST_ASSERT_EQUAL_UINT32(a.tokens[i].line, b.tokens[i].line);
        TEST_ASSERT_EQUAL_UINT32(a.tokens[i].col, b.tokens[i].col);
        if (b.tokens[i].kind == VELO_TOK_NEWLINE) {
            TEST_ASSERT_TRUE(*b.tokens[i].lexeme == '\r');
        }
    }
    TEST_ASSERT_EQUAL_size_t(a.comment_count, b.comment_count);
    for (size_t i = 0; i < a.comment_count; i++) {
        TEST_ASSERT_EQUAL_UINT32(a.comments[i].line, b.comments[i].line);
        TEST_ASSERT_EQUAL_UINT32(a.comments[i].len, b.comments[i].len);
        TEST_ASSERT_EQUAL(a.comments[i].trailing, b.comments[i].trailing);
    }
    velo_token_list_destroy(&a);
    velo_token_list_destroy(&b);
}

void
test_nested_indent_then_double_dedent(void)
{
    const velo_token_kind_t exp[] = {
        VELO_TOK_KW_TASK, VELO_TOK_IDENT,   VELO_TOK_LPAREN,    VELO_TOK_RPAREN,
        VELO_TOK_COLON,   VELO_TOK_NEWLINE, VELO_TOK_INDENT,    VELO_TOK_KW_FOR,
        VELO_TOK_IDENT,   VELO_TOK_KW_IN,   VELO_TOK_IDENT,     VELO_TOK_COLON,
        VELO_TOK_NEWLINE, VELO_TOK_INDENT,  VELO_TOK_KW_RETURN, VELO_TOK_IDENT,
        VELO_TOK_NEWLINE, VELO_TOK_DEDENT,  VELO_TOK_DEDENT,    VELO_TOK_EOF};
    assert_kinds("task f():\n    for x in y:\n        return x\n", exp, 20);
}

void
test_blank_and_comment_lines_skipped(void)
{
    /* A leading comment, a blank line inside the body, and an inline comment
     * must not perturb the token stream. */
    const velo_token_kind_t exp[] = {
        VELO_TOK_KW_TASK, VELO_TOK_IDENT,   VELO_TOK_LPAREN, VELO_TOK_RPAREN,
        VELO_TOK_COLON,   VELO_TOK_NEWLINE, VELO_TOK_INDENT, VELO_TOK_KW_RETURN,
        VELO_TOK_INT,     VELO_TOK_NEWLINE, VELO_TOK_DEDENT, VELO_TOK_EOF};
    assert_kinds("# header\ntask main():\n\n    return 0  # done\n", exp, 12);
}

/* ========================================================================== */
/* Errors                                                                     */
/* ========================================================================== */

void
test_error_bad_indent_width(void)
{
    velo_token_list_t list;
    velo_error_code_t rc =
        velo_lexer_run("task f():\n   return 0\n", 22, &list); /* 3 spaces */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_INDENT, rc);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_INDENT, list.error);
    TEST_ASSERT_EQUAL_UINT(2, list.error_line);
    /* The stream still ends with an ERROR token then EOF. */
    TEST_ASSERT_EQUAL_INT(VELO_TOK_EOF, list.tokens[list.count - 1].kind);
    TEST_ASSERT_EQUAL_INT(VELO_TOK_ERROR, list.tokens[list.count - 2].kind);
    velo_token_list_destroy(&list);
}

void
test_error_tab_in_indent(void)
{
    velo_token_list_t list;
    velo_error_code_t rc =
        velo_lexer_run("task f():\n\treturn 0\n", 20, &list); /* tab indent */
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_INDENT, rc);
    TEST_ASSERT_EQUAL_UINT(2, list.error_line);
    velo_token_list_destroy(&list);
}

void
test_error_unindent_mismatch(void)
{
    /* Body indents to 8, then dedents to 4 — a level that was never opened. */
    const char *src = "task f():\n        a\n    b\n";
    velo_token_list_t list;
    velo_error_code_t rc = velo_lexer_run(src, strlen(src), &list);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_INDENT, rc);
    TEST_ASSERT_EQUAL_UINT(3, list.error_line);
    velo_token_list_destroy(&list);
}

void
test_error_unexpected_char(void)
{
    velo_token_list_t list;
    velo_error_code_t rc = velo_lexer_run("a $ b", 5, &list);
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_LANG_SYNTAX, rc);
    TEST_ASSERT_EQUAL_UINT(1, list.error_line);
    TEST_ASSERT_EQUAL_UINT(3, list.error_col); /* the '$' */
    velo_token_list_destroy(&list);
}

void
test_null_args_rejected(void)
{
    velo_token_list_t list;
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lexer_run(NULL, 0, &list));
    TEST_ASSERT_EQUAL_INT(VELO_ERROR_INVALID_ARGUMENT,
                          velo_lexer_run("x", 1, NULL));
}

void
test_destroy_null_is_safe(void)
{
    velo_token_list_destroy(NULL);
}

/* ========================================================================== */
/* Realistic snippet                                                          */
/* ========================================================================== */

void
test_compute_average_snippet(void)
{
    /* The Phase-1 target program lexes without error and ends clean. */
    const char *src = "task compute_average(data: List[float]) -> float:\n"
                      "    total: float = 0.0\n"
                      "    for val: float in data:\n"
                      "        total += val\n"
                      "    return total / len(data)\n";
    velo_token_list_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &list));
    TEST_ASSERT_EQUAL_INT(VELO_TOK_EOF, list.tokens[list.count - 1].kind);
    /* Balanced indentation: every INDENT has a matching DEDENT. */
    int indent = 0;
    for (size_t i = 0; i < list.count; i++) {
        if (list.tokens[i].kind == VELO_TOK_INDENT) {
            indent++;
        } else if (list.tokens[i].kind == VELO_TOK_DEDENT) {
            indent--;
        }
    }
    TEST_ASSERT_EQUAL_INT(0, indent);
    velo_token_list_destroy(&list);
}

/* `#` comments are set aside in the side-list with their line + own-line/inline
 * classification (they emit no tokens). */
void
test_comments_captured(void)
{
    const char *src =
        "# lead one\n# lead two\ntask main():  # trailing\n    return 0\n";
    velo_token_list_t list;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &list));
    TEST_ASSERT_EQUAL_UINT(3, list.comment_count);
    TEST_ASSERT_EQUAL_UINT(1, list.comments[0].line);
    TEST_ASSERT_FALSE(list.comments[0].trailing);
    TEST_ASSERT_EQUAL_UINT(strlen("# lead one"), list.comments[0].len);
    TEST_ASSERT_EQUAL_MEMORY("# lead one", list.comments[0].text,
                             list.comments[0].len);
    TEST_ASSERT_EQUAL_UINT(2, list.comments[1].line);
    TEST_ASSERT_FALSE(list.comments[1].trailing);
    TEST_ASSERT_EQUAL_UINT(3, list.comments[2].line);
    TEST_ASSERT_TRUE(list.comments[2].trailing);
    TEST_ASSERT_EQUAL_MEMORY("# trailing", list.comments[2].text,
                             list.comments[2].len);
    velo_token_list_destroy(&list);
}

/* Capturing comments must not perturb the token stream: the same program with
 * and without comments lexes to an identical kind sequence. */
void
test_comments_do_not_change_tokens(void)
{
    const char *with =
        "# c1\ntask main():  # c2\n    x = 1  # c3\n    return x\n";
    const char *without = "task main():\n    x = 1\n    return x\n";
    velo_token_list_t a;
    velo_token_list_t b;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(with, strlen(with), &a));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(without, strlen(without), &b));
    TEST_ASSERT_EQUAL_UINT(b.count, a.count);
    for (size_t i = 0; i < a.count; i++) {
        TEST_ASSERT_EQUAL_INT(b.tokens[i].kind, a.tokens[i].kind);
    }
    TEST_ASSERT_EQUAL_UINT(0, b.comment_count);
    TEST_ASSERT_EQUAL_UINT(3, a.comment_count);
    velo_token_list_destroy(&a);
    velo_token_list_destroy(&b);
}

/* Edge positions: a comment at EOF with no trailing newline, and a comment-only
 * line on a dedent boundary, must both lex cleanly and leave layout unchanged.
 */
void
test_comment_edge_positions(void)
{
    const char *eof = "task main():\n    return 0\n# trailing eof";
    velo_token_list_t a;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(eof, strlen(eof), &a));
    TEST_ASSERT_EQUAL_UINT(1, a.comment_count);
    TEST_ASSERT_FALSE(a.comments[0].trailing);
    TEST_ASSERT_EQUAL_UINT(strlen("# trailing eof"), a.comments[0].len);
    TEST_ASSERT_EQUAL_MEMORY("# trailing eof", a.comments[0].text,
                             a.comments[0].len);
    velo_token_list_destroy(&a);

    const char *with = "task main():\n    if 1:\n        return 1\n"
                       "    # after the block\n    return 0\n";
    const char *without =
        "task main():\n    if 1:\n        return 1\n    return 0\n";
    velo_token_list_t b;
    velo_token_list_t c;
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, velo_lexer_run(with, strlen(with), &b));
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(without, strlen(without), &c));
    TEST_ASSERT_EQUAL_UINT(c.count, b.count);
    for (size_t i = 0; i < b.count; i++) {
        TEST_ASSERT_EQUAL_INT(c.tokens[i].kind, b.tokens[i].kind);
    }
    velo_token_list_destroy(&b);
    velo_token_list_destroy(&c);
}

/* Implicit line joining (velofmt gap G2): inside an unclosed ( [ { a line
 * break is not a statement boundary — no NEWLINE token — and a continuation
 * line's leading whitespace is insignificant (no indent rules, no
 * INDENT/DEDENT). */
static void
test_implicit_joining_suppresses_newline(void)
{
    /* xs = [1,\n    2]\n — one logical line: no NEWLINE inside the bracket,
     * no INDENT for the continuation's 4-space lead. */
    const velo_token_kind_t exp[] = {
        VELO_TOK_IDENT,    VELO_TOK_ASSIGN,  VELO_TOK_LBRACKET,
        VELO_TOK_INT,      VELO_TOK_COMMA,   VELO_TOK_INT,
        VELO_TOK_RBRACKET, VELO_TOK_NEWLINE, VELO_TOK_EOF,
    };
    assert_kinds("xs = [1,\n    2]\n", exp, sizeof(exp) / sizeof(exp[0]));
}

static void
test_implicit_joining_nested_and_freeform(void)
{
    /* Nested brackets close one at a time; the continuation indent is
     * free-form (7 spaces — not a multiple of 4 — and even a TAB), and a
     * blank line inside the brackets produces nothing. */
    const velo_token_kind_t exp[] = {
        VELO_TOK_IDENT, VELO_TOK_LPAREN, VELO_TOK_LBRACKET, VELO_TOK_INT,
        VELO_TOK_COMMA, VELO_TOK_INT,    VELO_TOK_RBRACKET, VELO_TOK_COMMA,
        VELO_TOK_INT,   VELO_TOK_RPAREN, VELO_TOK_NEWLINE,  VELO_TOK_EOF,
    };
    assert_kinds("f([1,\n\n       2],\n\t3)\n", exp,
                 sizeof(exp) / sizeof(exp[0]));
}

static void
test_implicit_joining_comment_inside_brackets(void)
{
    /* A `#` comment on a continuation line is captured out of band as ever;
     * the statement still joins. */
    const velo_token_kind_t exp[] = {
        VELO_TOK_IDENT,  VELO_TOK_ASSIGN,  VELO_TOK_LBRACE,
        VELO_TOK_STRING, VELO_TOK_COMMA,   VELO_TOK_STRING,
        VELO_TOK_RBRACE, VELO_TOK_NEWLINE, VELO_TOK_EOF,
    };
    velo_token_list_t list;
    const char *src = "k = {\"a\",\n     # midway\n     \"b\"}\n";
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS,
                          velo_lexer_run(src, strlen(src), &list));
    TEST_ASSERT_EQUAL_UINT(1, list.comment_count);
    velo_token_list_destroy(&list);
    assert_kinds(src, exp, sizeof(exp) / sizeof(exp[0]));
}

static void
test_stray_closer_keeps_indent_rules(void)
{
    /* The depth floor: a stray `)` cannot push depth negative and swallow
     * the following NEWLINE (the parser rejects the stray token itself). */
    const velo_token_kind_t exp[] = {
        VELO_TOK_RPAREN,  VELO_TOK_NEWLINE, VELO_TOK_INT,
        VELO_TOK_NEWLINE, VELO_TOK_EOF,
    };
    assert_kinds(")\n1\n", exp, sizeof(exp) / sizeof(exp[0]));
}

/* The error-model surface (design doc docs/lang/error-model.md): the four
 * keywords lex as keywords, and a bare `!` lexes as BANG without stealing
 * the front of `!=` (NE's rule is listed first; longest match). */
static void
test_error_model_tokens(void)
{
    const velo_token_kind_t exp[] = {
        VELO_TOK_KW_ERROR,    VELO_TOK_KW_FAIL, VELO_TOK_KW_DEFER,
        VELO_TOK_KW_ERRDEFER, VELO_TOK_BANG,    VELO_TOK_IDENT,
        VELO_TOK_NE,          VELO_TOK_INT,     VELO_TOK_IDENT,
        VELO_TOK_BANG,        VELO_TOK_NEWLINE, VELO_TOK_EOF,
    };
    assert_kinds("error fail defer errdefer !e != 1 x!\n", exp,
                 sizeof(exp) / sizeof(exp[0]));
}

/* `del` is a keyword (gitea #1022); `delete` and `dels` stay identifiers. */
static void
test_del_keyword(void)
{
    const velo_token_kind_t exp[] = {
        VELO_TOK_KW_DEL, VELO_TOK_IDENT,    VELO_TOK_LBRACKET,
        VELO_TOK_IDENT,  VELO_TOK_RBRACKET, VELO_TOK_IDENT,
        VELO_TOK_IDENT,  VELO_TOK_NEWLINE,  VELO_TOK_EOF,
    };
    assert_kinds("del d[k] delete dels\n", exp, sizeof(exp) / sizeof(exp[0]));
}

/* Every token kind has a real name — the switch in token.c is easy to leave
 * behind when a keyword is added (KW_LAMBDA and KW_MATCH shipped as the "?"
 * fallback and surfaced only when velofmt's parity dump compared names). */
static void
test_every_kind_has_a_name(void)
{
    for (int k = 0; k < VELO_TOK_KIND_COUNT; k++) {
        const char *name = velo_token_kind_name((velo_token_kind_t)k);
        TEST_ASSERT_NOT_NULL(name);
        if (strcmp(name, "?") == 0) {
            char msg[64];
            snprintf(msg, sizeof msg, "token kind %d has no name row", k);
            TEST_FAIL_MESSAGE(msg);
        }
    }
}

/* gitea #540: the compiled scanner is shared process-wide; N threads lexing
 * the same source at once (the first lex of the process, so they race to
 * publish it; only observable under TSan) must all produce the identical token
 * stream. */
#define LEX_THREADS 8
#define LEX_ROUNDS 200

static const char g_mt_src[] = "def f(a: int) -> int:\n"
                               "    x = a + 1  # c\n"
                               "    return x * 2.5\n";

typedef struct {
    int bad;
} lex_mt_t;

static void *
lex_mt_worker(void *arg)
{
    lex_mt_t *w = (lex_mt_t *)arg;
    velo_token_list_t ref;
    if (velo_lexer_run(g_mt_src, strlen(g_mt_src), &ref) != VELO_SUCCESS) {
        w->bad = 1;
        return NULL;
    }
    for (int r = 0; r < LEX_ROUNDS; r++) {
        velo_token_list_t cur;
        if (velo_lexer_run(g_mt_src, strlen(g_mt_src), &cur) != VELO_SUCCESS) {
            w->bad = 1;
            break;
        }
        if (cur.count != ref.count) {
            w->bad = 1;
        } else {
            for (size_t i = 0; i < cur.count; i++) {
                if (cur.tokens[i].kind != ref.tokens[i].kind ||
                    cur.tokens[i].length != ref.tokens[i].length ||
                    cur.tokens[i].line != ref.tokens[i].line ||
                    cur.tokens[i].col != ref.tokens[i].col) {
                    w->bad = 1;
                }
            }
        }
        velo_token_list_destroy(&cur);
    }
    velo_token_list_destroy(&ref);
    return NULL;
}

void
test_concurrent_lexing_identical_streams(void)
{
    velo_thread_t th[LEX_THREADS];
    lex_mt_t w[LEX_THREADS] = {{0}};
    for (int i = 0; i < LEX_THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0,
                              velo_thread_spawn(&th[i], lex_mt_worker, &w[i]));
    }
    for (int i = 0; i < LEX_THREADS; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&th[i]));
        TEST_ASSERT_EQUAL_INT(0, w[i].bad);
    }
}

int
main(void)
{
    UNITY_BEGIN();
    /* Must be the process's FIRST lex so the threads race the scanner
     * publication; the ordering bug it guards is observable only under a
     * SanitizeThread build (TSan-only pin). */
    RUN_TEST(test_concurrent_lexing_identical_streams);

    RUN_TEST(test_single_line_no_newline);
    RUN_TEST(test_literals);
    RUN_TEST(test_reserved_underscore_run_rejected);
    RUN_TEST(test_every_family_joint_holds_the_reserved_run);
    RUN_TEST(test_runtime_prefix_rejected);
    RUN_TEST(test_scientific_notation_literals);
    RUN_TEST(test_base_prefixed_int_literals);
    RUN_TEST(test_operators);
    RUN_TEST(test_augmented_assign_operators);
    RUN_TEST(test_bitwise_augmented_assign_operators);
    RUN_TEST(test_power_shift_bitwise_operators);
    RUN_TEST(test_lexeme_text);
    RUN_TEST(test_keyword_vs_identifier);
    RUN_TEST(test_duration_needs_no_space);
    RUN_TEST(test_size_literal_tokens);

    RUN_TEST(test_indent_dedent_single_level);
    RUN_TEST(test_string_with_escaped_quote);
    RUN_TEST(test_raw_string);
    RUN_TEST(test_str_supported_escapes_lex);
    RUN_TEST(test_error_unknown_str_escape);
    RUN_TEST(test_error_bad_hex_escape);
    RUN_TEST(test_bytes_literal);
    RUN_TEST(test_raw_newline_in_a_single_quoted_literal_is_an_error);
    RUN_TEST(test_triple_quoted_string);
    RUN_TEST(test_crlf_line_endings);
    RUN_TEST(test_crlf_positions_match_lf);
    RUN_TEST(test_nested_indent_then_double_dedent);
    RUN_TEST(test_blank_and_comment_lines_skipped);

    RUN_TEST(test_error_bad_indent_width);
    RUN_TEST(test_error_tab_in_indent);
    RUN_TEST(test_error_unindent_mismatch);
    RUN_TEST(test_error_unexpected_char);
    RUN_TEST(test_null_args_rejected);
    RUN_TEST(test_destroy_null_is_safe);

    RUN_TEST(test_compute_average_snippet);
    RUN_TEST(test_comments_captured);
    RUN_TEST(test_comments_do_not_change_tokens);
    RUN_TEST(test_comment_edge_positions);

    RUN_TEST(test_implicit_joining_suppresses_newline);
    RUN_TEST(test_implicit_joining_nested_and_freeform);
    RUN_TEST(test_implicit_joining_comment_inside_brackets);
    RUN_TEST(test_stray_closer_keeps_indent_rules);

    RUN_TEST(test_error_model_tokens);
    RUN_TEST(test_del_keyword);
    RUN_TEST(test_every_kind_has_a_name);

    return UNITY_END();
}
