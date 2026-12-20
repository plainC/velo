/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_markdown.c
 * @brief The `markdown` stdlib module (docs/lang/markdown.md): both backends
 *        answer the ABSOLUTE text below (tests/lang_cases/codegen/
 *        197_markdown.velo spells each case).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every block kind: ATX headings, paragraphs, thematic breaks, tight and
 * loose lists of both kinds, nesting, block quotes with lazy lines, fenced
 * and indented code, tabs. */
void
test_markdown_blocks(void)
{
    assert_codegen_loaded_pure_out("markdown_blocks",
                                   "<h1>One</h1>\n"
                                   "<h2>Two</h2>\n"
                                   "<h6>Six</h6>\n"
                                   "<p>####### seven\n"
                                   "#nope</p>\n"
                                   "<h1>x</h1>\n"
                                   "--\n"
                                   "<p>Para one\n"
                                   "still one</p>\n"
                                   "<p>Para two</p>\n"
                                   "<h1>heading interrupts</h1>\n"
                                   "<hr>\n"
                                   "<hr>\n"
                                   "<hr>\n"
                                   "--\n"
                                   "<ul>\n"
                                   "<li><p>a</p></li>\n"
                                   "<li><p>b</p></li>\n"
                                   "<li><p>loose</p></li>\n"
                                   "</ul>\n"
                                   "<ol>\n"
                                   "<li>x</li>\n"
                                   "<li>y</li>\n"
                                   "</ol>\n"
                                   "<ol start=\"3\">\n"
                                   "<li>three</li>\n"
                                   "<li>four</li>\n"
                                   "</ol>\n"
                                   "<ul>\n"
                                   "<li><p>a</p>\n"
                                   "<p>second para</p></li>\n"
                                   "<li><p>b</p></li>\n"
                                   "</ul>\n"
                                   "--\n"
                                   "<ul>\n"
                                   "<li>a\n"
                                   "<ul>\n"
                                   "<li>b\n"
                                   "<ul>\n"
                                   "<li>c</li>\n"
                                   "</ul></li>\n"
                                   "</ul></li>\n"
                                   "<li>d</li>\n"
                                   "</ul>\n"
                                   "<ol start=\"10\">\n"
                                   "<li>ten</li>\n"
                                   "<li>eleven</li>\n"
                                   "</ol>\n"
                                   "<ul>\n"
                                   "<li>foo</li>\n"
                                   "<li>bar</li>\n"
                                   "</ul>\n"
                                   "--\n"
                                   "<ul>\n"
                                   "<li>a</li>\n"
                                   "</ul>\n"
                                   "<ul>\n"
                                   "<li>other list</li>\n"
                                   "</ul>\n"
                                   "<p>Para</p>\n"
                                   "<ul>\n"
                                   "<li>interrupts</li>\n"
                                   "</ul>\n"
                                   "<p>Text\n"
                                   "2. does not</p>\n"
                                   "--\n"
                                   "<blockquote>\n"
                                   "<p>a\n"
                                   "b</p>\n"
                                   "</blockquote>\n"
                                   "<blockquote>\n"
                                   "<h1>h</h1>\n"
                                   "<ul>\n"
                                   "<li>l</li>\n"
                                   "</ul>\n"
                                   "<p>p</p>\n"
                                   "</blockquote>\n"
                                   "<blockquote>\n"
                                   "<blockquote>\n"
                                   "<p>nested\n"
                                   "back</p>\n"
                                   "</blockquote>\n"
                                   "</blockquote>\n"
                                   "<blockquote>\n"
                                   "<p>q\n"
                                   "lazy</p>\n"
                                   "</blockquote>\n"
                                   "<ul>\n"
                                   "<li>not lazy</li>\n"
                                   "</ul>\n"
                                   "--\n"
                                   "<pre><code>a\n"
                                   "\n"
                                   "  b\n"
                                   "</code></pre>\n"
                                   "<pre><code class=\"language-python\">y\n"
                                   "</code></pre>\n"
                                   "<pre><code>indented\n"
                                   "ok\n"
                                   "</code></pre>\n"
                                   "<pre><code>```\n"
                                   "</code></pre>\n"
                                   "<pre><code>unclosed\n"
                                   "</code></pre>\n"
                                   "--\n"
                                   "<pre><code>code\n"
                                   "  more\n"
                                   "\n"
                                   "after blank\n"
                                   "</code></pre>\n"
                                   "<p>para\n"
                                   "continued</p>\n"
                                   "--\n"
                                   "<ul>\n"
                                   "<li>one\n"
                                   "two</li>\n"
                                   "</ul>\n"
                                   "<blockquote>\n"
                                   "<p>q\n"
                                   "code</p>\n"
                                   "</blockquote>\n"
                                   "--\n"
                                   "<ol>\n"
                                   "<li><p>one</p>\n"
                                   "<p>para</p>\n"
                                   "<ul>\n"
                                   "<li>sub</li>\n"
                                   "</ul></li>\n"
                                   "<li><p>two</p></li>\n"
                                   "</ol>\n"
                                   "--\n"
                                   "--\n");
}

/* Emphasis by CommonMark's delimiter rules, code spans, inline links and
 * images, escapes, character references and line breaks. */
void
test_markdown_inlines(void)
{
    assert_codegen_loaded_pure_out(
        "markdown_inlines",
        "<p><em>a</em> <em>b</em> <strong>c</strong> <strong>d</strong> "
        "<em><strong>e</strong></em> <em>a <strong>b</strong> c</em> <strong>a "
        "<em>b</em> c</strong> a<em>b</em>c a_b_c *a</p>\n"
        "--\n"
        "<p><em>foo_bar</em> <strong>foo*bar</strong> <em>(<em>foo</em>)</em> "
        "a * b * c 5<em>6</em>78 <strong>foo \"<em>bar</em>\" "
        "foo</strong></p>\n"
        "--\n"
        "<p><em><strong>strong emph</strong></em>\n"
        "<em><strong>strong</strong> in emph</em>\n"
        "<em>in emph <strong>strong</strong></em>\n"
        "<strong>a<em>b</em>c</strong>\n"
        "*a**b</p>\n"
        "--\n"
        "<p><code>a</code> <code>b`c</code> <code>d</code> <code>e</code> "
        "`unclosed</p>\n"
        "--\n"
        "<p><a href=\"b\">a</a> <a href=\"b%20c\">a</a> <a href=\"b\" "
        "title=\"t\">a</a> <a href=\"b\" title=\"t\">a</a> <a href=\"b\" "
        "title=\"t\">a</a> <a href=\"b\">a</a> <a href=\"b(c)d\">a</a> <a "
        "href=\"x\"></a> [a] [a](</p>\n"
        "--\n"
        "<p><img src=\"s\" alt=\"i\"> <img src=\"s\" alt=\"i x\" title=\"t\"> "
        "<a href=\"u\"><em>e</em> <code>c</code></a> [a <a href=\"c\">b</a> "
        "d](e) <a href=\"e\">a <img src=\"c\" alt=\"b\"> d</a></p>\n"
        "--\n"
        "<p>*not* _ # [ \\ \\a &amp; &lt; A A \360\237\230\200 &amp;bogus; "
        "&amp;copy \357\277\275</p>\n"
        "--\n"
        "<p>a<br>\n"
        "b<br>\n"
        "c\n"
        "d\n"
        "e</p>\n"
        "--\n");
}

/* Raw HTML is text, a link or image of an unsafe scheme renders as its
 * text in every spelling, attributes are escaped, a NUL becomes U+FFFD and CR
 * line endings read as LF. */
void
test_markdown_safety(void)
{
    assert_codegen_loaded_pure_out(
        "markdown_safety",
        "<p>&lt;div&gt;\n"
        "<em>hi</em>\n"
        "&lt;/div&gt;</p>\n"
        "<p>&lt;script&gt;alert(1)&lt;/script&gt; &lt;!-- c --&gt;</p>\n"
        "--\n"
        "<p>js JS sp d v</p>\n"
        "--\n"
        "<p><a href=\"https://a.org/x?q=1&amp;r=2#f\">ok</a> <a "
        "href=\"mailto:a@b.c\">m</a> <a href=\"../p/\">rel</a> <a "
        "href=\"#top\">frag</a> <a href=\"?x=1\">q</a></p>\n"
        "--\n"
        "<p>x y <a href=\"a%20b\" title=\"x&quot; "
        "onmouseover=&quot;y\">t</a></p>\n"
        "--\n"
        "<p>tab esc</p>\n"
        "--\n"
        "<p>a\357\277\275b\n"
        "c\n"
        "d</p>\n"
        "--\n");
}

/* A list item of any number ends a quote's lazy paragraph, a lazy line
 * indented 4 columns keeps a paragraph open, a link after an image holding
 * a link is still a link, an escaped backtick leaves the rest of its run to
 * open a code span, and a list marker that starts no block continues a
 * paragraph. */
void
test_markdown_lazy(void)
{
    assert_codegen_loaded_pure_out(
        "markdown_lazy",
        "<blockquote>\n"
        "<p>a</p>\n"
        "</blockquote>\n"
        "<ol start=\"2\">\n"
        "<li>e</li>\n"
        "</ol>\n"
        "--\n"
        "<blockquote>\n"
        "<ul>\n"
        "<li>a</li>\n"
        "</ul>\n"
        "</blockquote>\n"
        "<ol start=\"10\">\n"
        "<li>b</li>\n"
        "</ol>\n"
        "--\n"
        "<blockquote>\n"
        "<blockquote>\n"
        "<p>a</p>\n"
        "</blockquote>\n"
        "<ul>\n"
        "<li></li>\n"
        "</ul>\n"
        "</blockquote>\n"
        "--\n"
        "<blockquote>\n"
        "<p>a\n"
        "b\n"
        "c</p>\n"
        "</blockquote>\n"
        "--\n"
        "<ul>\n"
        "<li>a\n"
        "b\n"
        "c</li>\n"
        "</ul>\n"
        "--\n"
        "<p><img src=\"c\" alt=\"x a\"><a href=\"z\">y</a></p>\n"
        "--\n"
        "<p>`<code>foo</code></p>\n"
        "--\n"
        "<p><code>a\\</code>b<code> \\\\</code>x`</p>\n"
        "--\n"
        "<blockquote>\n"
        "<p>a\n"
        "2)\n"
        "c</p>\n"
        "</blockquote>\n"
        "--\n");
}

/* The typed document, `plain_text`, front matter read with toml (absent,
 * unclosed, invalid at the document's line). */
void
test_markdown_doc(void)
{
    assert_codegen_loaded_pure_out(
        "markdown_doc",
        "title [Hello]\n"
        "h1 @5 [A b c]\n"
        "  text [A ]\n"
        "  emph\n"
        "    text [b]\n"
        "  text [ ]\n"
        "  code [c]\n"
        "para @7\n"
        "  text [para ]\n"
        "  link [u] [t]\n"
        "    text [l]\n"
        "  text [ ]\n"
        "  image [s] [] alt [i j]\n"
        "  softbreak\n"
        "  text [line]\n"
        "  hardbreak\n"
        "  text [next]\n"
        "quote @11\n"
        "  bullets @11 tight=False\n"
        "    item @11\n"
        "      para @11\n"
        "        text [x]\n"
        "      para @13\n"
        "        text [y]\n"
        "ordered @15 start=3 tight=True\n"
        "  item @15\n"
        "    para @15\n"
        "      text [a]\n"
        "  item @16\n"
        "    para @16\n"
        "      text [b]\n"
        "code @18 info [velo] 2 bytes\n"
        "break @22\n"
        "no title (0 keys)\n"
        "para @1\n"
        "  text [+++]\n"
        "  softbreak\n"
        "  text [title = \"x\"]\n"
        "  softbreak\n"
        "  text [+++]\n"
        "post.md:1:1: front matter opened by '+++' is not closed\n"
        "post.md:3:1: front matter: title: duplicate key\n"
        "no title (0 keys)\n"
        "para @1\n"
        "  text [no front matter]\n");
}

/* Nesting past `max_depth` fails at its line; the pathological shapes of
 * the inline phase (brackets, emphasis, unclosed links and titles, backticks)
 * render at 3000 repetitions, and cmark's quadratic shapes and escaped
 * backtick runs at 50000, where a quadratic version runs past the test's
 * clock. */
void
test_markdown_bounds(void)
{
    assert_codegen_loaded_pure_out(
        "markdown_bounds", "ok 873\n"
                           "h.md:2:1: nesting deeper than 32 levels\n"
                           "h.md:2:1: nesting deeper than 4 levels\n"
                           "h.md:33:1: nesting deeper than 32 levels\n"
                           "h.md:1:1: inline nesting deeper than 32 levels\n"
                           "h.md:1:1: inline nesting deeper than 32 levels\n"
                           "ok 6009\n"
                           "ok 21007\n"
                           "ok 9007\n"
                           "ok 15008\n"
                           "ok 21008\n"
                           "ok 3012\n"
                           "ok 22508\n"
                           "ok 18008\n"
                           "ok 33011\n"
                           "ok 6036\n"
                           "ok 200007\n"
                           "ok 150011\n"
                           "ok 200008\n"
                           "ok 250008\n"
                           "ok 450008\n"
                           "ok 100009\n"
                           "ok 455603\n");
}
#endif /* VELO_CG_RUNS */

int
main(void)
{
    if (!cg_shard_from_env()) {
        return 2;
    }
    velo_test_ignore_sigpipe();
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_markdown_blocks);
    RUN_TEST(test_markdown_inlines);
    RUN_TEST(test_markdown_safety);
    RUN_TEST(test_markdown_lazy);
    RUN_TEST(test_markdown_doc);
    RUN_TEST(test_markdown_bounds);
#endif
    return UNITY_END();
}
