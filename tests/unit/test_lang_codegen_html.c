/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_html.c
 * @brief The `html` stdlib module (gitea #56): both backends answer the
 *        ABSOLUTE text below (tests/lang_cases/codegen/89_html.velo,
 *        90_html_tags.velo, 111_html_parse.velo and 163_html_foreign.velo
 *        spell each case), and every fault lands at html's own site with
 *        its message.
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdio.h>
#include <string.h>

#include "velo/lang/loader.h"
#include "velo/lang/stdlib.h"
#include "velo/lang/typecheck.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "test_velo_case.h"
#include "test_velo_load.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Text is escaped `& < >`, an attribute value `& < > " '`, raw is verbatim;
 * a chain is a receiver, a child is added inline or by name. */
void
test_html_render_escapes(void)
{
    assert_codegen_loaded_pure_out(
        "html_render_escapes",
        "<div class=\"box &quot;a&quot; &amp; &#39;b&#39;\" data-id=\"7\">"
        "<h1>Tervetuloa</h1><p>&lt;script&gt;alert('x') &amp; \"y\""
        "&lt;/script&gt;</p><svg/>tail &gt; end<h2>plain</h2></div>\n"
        "a &amp; b\n"
        "<x-y:z aria-label=\"\"></x-y:z>\n"
        "<ul><li>1</li><li>2</li></ul>\n");
}

/* The one fault site for a bad name, with the name and its kind. A case that
 * faults at construction prints "built" only if it got past it, so the
 * expected output before the fault leaves it out. */
static void
assert_html_fault(const char *name, const char *needle, const char *before,
                  const char *msg)
{
    const char *src = velo_lang_stdlib_source("html", 4);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<html>", needle, before, true, msg);
}

void
test_html_bad_attr_name_faults(void)
{
    assert_html_fault("html_bad_attr_name_faults",
                      "fault(f\"html: invalid attribute", "<p id=\"ok\"></p>\n",
                      "html: invalid attribute name 'on click'");
}

void
test_html_bad_tag_faults(void)
{
    assert_html_fault("html_bad_tag_faults", "fault(f\"html: invalid {what}",
                      "<b>ok</b>\n", "html: invalid tag name '1p'");
}

void
test_html_render_checks_names(void)
{
    assert_html_fault("html_render_checks_names",
                      "fault(f\"html: invalid {what}", "before\n",
                      "html: invalid tag name 'a b'");
}

void
test_html_render_checks_attr_names(void)
{
    assert_html_fault("html_render_checks_attr_names",
                      "fault(f\"html: invalid attribute", "before\n",
                      "html: invalid attribute name 'a b'");
}

void
test_html_render_none_faults(void)
{
    assert_html_fault("html_render_none_faults", "fault(\"html: render met",
                      "True\n",
                      "html: render met a bare None; an empty node is "
                      "text(\"\")");
}

/* CR and NUL are escaped in text and attribute values. */
void
test_html_render_cr_nul(void)
{
    assert_codegen_loaded_pure_out(
        "html_render_cr_nul",
        "<p title=\"a&#13;b\xEF\xBF\xBD\">x&#13;\n\xEF\xBF\xBDy</p>\n");
}

/* An svg below a select faults; the same svg and select alone render. */
void
test_html_select_foreign_faults(void)
{
    assert_html_fault("html_select_foreign_faults",
                      "fault(f\"html: <{tag}> inside <select>",
                      "<svg></svg>\n<select><option>o</option></select>\n",
                      "html: <svg> inside <select>: a browser drops it on "
                      "the older select parsing rules");
}

/* The tag constructors, cls/id, void elements (no end tag), flags, raw_attr
 * (only `"` escaped, no URL check), script/style text verbatim, extend, the
 * table tags, and an Attr built raw rendering a scheme attr() refuses. */
void
test_html_tags_render(void)
{
    assert_codegen_loaded_pure_out(
        "html_tags_render",
        "<div class=\"box\" id=\"main\"><h1>Hi &lt;you&gt;</h1><br>"
        "<img src=\"data:image/png;base64,AA\" alt=\"x\">"
        "<input type=\"checkbox\" checked disabled>"
        "<a href=\"/x?a=1&amp;b=2\">link</a>"
        "<a href=\"javascript:go(&quot;1&quot;) & <x>\">js</a>"
        "<script>if (a < b && c > d) { s = '</scr' + 'ipt>'; }</script>"
        "<style>p > a { color: red; }</style><script>var s = 1;</script>"
        "<ul><li>1</li>t<!-- c --></ul>"
        "<main><select><option>o</option></select></main><BR>"
        "<form action=\"/post\"><button formaction=\"https://e.example/\">"
        "go</button></form></div>\n"
        "<table><thead><tr><th>k</th></tr></thead><tbody><tr><td>v</td>"
        "</tr></tbody></table>\n"
        "<a href=\"vbscript:x\"></a>\n");
}

void
test_html_document(void)
{
    assert_codegen_loaded_pure_out(
        "html_document",
        "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width, "
        "initial-scale=1\"><title>A &amp; "
        "B</title></head><body><p>body</p></body></html>\n"
        "<!DOCTYPE html><html lang=\"fi-FI\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width, "
        "initial-scale=1\"><title>T</title></head><body>plain</body></html>\n"
        "<!DOCTYPE html><html lang=\"e&quot;n&lt;\"><head>"
        "<meta charset=\"utf-8\"><meta name=\"viewport\" "
        "content=\"width=device-width, initial-scale=1\"><title>Q</title>"
        "</head><body>x</body></html>\n");
}

void
test_html_url_javascript_faults(void)
{
    assert_html_fault("html_url_javascript_faults", "fault(f\"html: unsafe URL",
                      "<a href=\"https://example.com/\"></a>\n",
                      "html: unsafe URL scheme 'javascript:' in href");
}

void
test_html_url_data_faults(void)
{
    assert_html_fault("html_url_data_faults", "fault(f\"html: unsafe URL",
                      "<img src=\"data:image/gif;base64,R0\">\n",
                      "html: unsafe URL scheme 'data:' in src");
}

void
test_html_url_checked_at_render(void)
{
    assert_html_fault("html_url_checked_at_render", "fault(f\"html: unsafe URL",
                      "before\n",
                      "html: unsafe URL scheme 'vbscript:' in FormAction");
}

void
test_html_void_text_faults(void)
{
    assert_html_fault("html_void_text_faults", "fault(f\"html: <{tag}> is a",
                      "<hr>\n",
                      "html: <br> is a void element: it takes no children");
}

void
test_html_void_checked_at_render(void)
{
    assert_html_fault("html_void_checked_at_render",
                      "fault(f\"html: <{tag}> is a", "before\n",
                      "html: <IMG> is a void element: it takes no children");
}

void
test_html_script_end_tag_faults(void)
{
    assert_html_fault("html_script_end_tag_faults",
                      "fault(f\"html: <{tag}> text holds",
                      "<script>a = '<' + '/script>';</script>\n",
                      "html: <script> text holds '</script'");
}

void
test_html_script_comment_open_faults(void)
{
    assert_html_fault("html_script_comment_open_faults",
                      "fault(f\"html: <{tag}> text holds",
                      "<style>p{} /* <!-- */</style>\n"
                      "<script>a = 1 < 2;</script>\n",
                      "html: <script> text holds '<!--'");
}

void
test_html_style_checked_at_render(void)
{
    assert_html_fault("html_style_checked_at_render",
                      "fault(f\"html: <{tag}> text holds", "before\n",
                      "html: <style> text holds '</style'");
}

void
test_html_script_element_child_faults(void)
{
    assert_html_fault("html_script_element_child_faults",
                      "fault(f\"html: <{tag}> holds text", "before\n",
                      "html: <script> holds text only, not an element");
}

void
test_html_url_xlink_faults(void)
{
    assert_html_fault("html_url_xlink_faults", "fault(f\"html: unsafe URL",
                      "before\n",
                      "html: unsafe URL scheme 'javascript:' in xlink:href");
}

void
test_html_extend_void_faults(void)
{
    assert_html_fault("html_extend_void_faults", "fault(f\"html: <{tag}> is a",
                      "before\n",
                      "html: <br> is a void element: it takes no children");
}

void
test_html_script_element_checked_at_render(void)
{
    assert_html_fault("html_script_element_checked_at_render",
                      "fault(f\"html: <{tag}> holds text", "before\n",
                      "html: <script> holds text only, not an element");
}

/* An attribute the browser runs as code (on*, srcdoc, style; any case)
 * FAULTS in attr(), flag() and at render; raw_attr is the opt-in. */
#define HTML_CODE_ATTR_NEEDLE "fault(f\"html: attribute '{name}' holds"

void
test_html_code_attr_on_faults(void)
{
    assert_html_fault("html_code_attr_on_faults", HTML_CODE_ATTR_NEEDLE,
                      "<div data-onclick=\"a\" data-style=\"b\"></div>\n",
                      "html: attribute 'onclick' holds code: set it with "
                      "raw_attr");
}

void
test_html_code_attr_mixed_case_faults(void)
{
    assert_html_fault("html_code_attr_mixed_case_faults", HTML_CODE_ATTR_NEEDLE,
                      "before\n",
                      "html: attribute 'OnClick' holds code: set it with "
                      "raw_attr");
}

void
test_html_code_attr_srcdoc_faults(void)
{
    assert_html_fault("html_code_attr_srcdoc_faults", HTML_CODE_ATTR_NEEDLE,
                      "before\n",
                      "html: attribute 'SRCDOC' holds code: set it with "
                      "raw_attr");
}

void
test_html_code_attr_style_faults(void)
{
    assert_html_fault("html_code_attr_style_faults", HTML_CODE_ATTR_NEEDLE,
                      "before\n",
                      "html: attribute 'style' holds code: set it with "
                      "raw_attr");
}

void
test_html_code_attr_flag_faults(void)
{
    assert_html_fault("html_code_attr_flag_faults", HTML_CODE_ATTR_NEEDLE,
                      "before\n",
                      "html: attribute 'onload' holds code: set it with "
                      "raw_attr");
}

void
test_html_code_attr_checked_at_render(void)
{
    assert_html_fault("html_code_attr_checked_at_render", HTML_CODE_ATTR_NEEDLE,
                      "<p style=\"a\"></p>\n",
                      "html: attribute 'Style' holds code: set it with "
                      "raw_attr");
}

void
test_html_raw_attr_code(void)
{
    assert_codegen_loaded_pure_out(
        "html_raw_attr_code",
        "<div onclick=\"go(&quot;a&quot;) && b < c\" ONMOUSEOVER=\"x()\" "
        "Style=\"color: red\"><iframe srcdoc=\"<p>hi</p>\"></iframe>"
        "</div>\n");
}

void
test_html_response_html(void)
{
    assert_codegen_loaded_pure_out(
        "html_response_html",
        "200 OK\n"
        "content-type: text/html; charset=utf-8\n"
        "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width, "
        "initial-scale=1\"><title>T</title></head><body><p>a&lt;b</p></body></"
        "html>\n");
}

/* html.parse (111_html_parse.velo): implied end tags and the implied tbody,
 * references (U+FFFD for a zero, surrogate or out-of-range code point; the
 * windows-1252 remap; a table name without `;` as a browser reads it in text
 * and in an attribute), dropped comments and html/head/body tags, lowercased
 * names, the first of a repeated attribute, newline normalization. */
void
test_html_parse_tree(void)
{
    assert_codegen_loaded_pure_out(
        "html_parse_tree",
        "1:<div class=\"a &amp; b\" id=\"x\" "
        "hidden><p>one</p><p>two</p></div>\n"
        "2:<ul><li>a</li><li>b &lt; c AB\xc2\xa9\xc2\xa0; &amp;bogus &amp;# "
        "&amp;</li></ul> t\n"
        "2:\xc2\xa9 2 \xc2\xa9x \xe2\x82\xac\xc5\xb8 <a title=\"&amp;copy=1 "
        "&amp;copyx \xc2\xa9\">a</a>\n"
        "1:<table><tbody><tr><td>1</td><td>2</td></tr><tr><th>3</th></tr></"
        "tbody></table>\n"
        "2:<dl><dt>k</dt><dd>v</dd><dt>k2</dt></dl><select><option>a</"
        "option><option>b</option></select>\n"
        "2:<p>para</p><div>block</div>\n"
        "4:<title>a &amp; &lt;b&gt;</title><textarea>q &lt;</textarea><br><img "
        "src=\"a.png\">\n"
        "1:<p data-user_id=\"3\" x.y=\"1\" id=\"a\">ab</p>\n"
        "1:a &lt; b &lt;3 \xef\xbf\xbd \xef\xbf\xbd \xef\xbf\xbd\n"
        "2:<div>x</div><input disabled value=\"q&#39;\">\n"
        "2:<title>T</title><p>x</p>\n"
        "4:<ul><li><p>a</p></li><li>b</li></ul><h1>a</h1><h2>b</"
        "h2><table><tbody><tr><td>1</td></tr></tbody></table>\n"
        "1:<table><tbody><tr><td>a</td></tr></tbody><tbody><tr><td>b</td></"
        "tr></tbody></table>\n"
        "4:<pre>x</pre><keygen><basefont><select><option>a</option><hr></"
        "select>\n"
        "2:<ul><li><p>a</p></li><li>b</li></ul><dl><dd><p>c</p></dd></dl>\n"
        "3:<template><p>x</p></template>y<pre>\n"
        "x</pre>\n"
        "1:<div><option>a<hr>b</option></div>\n"
        "2:<pre>keep\n"
        "lf\n"
        "cr</pre><textarea>t</textarea>\n"
        "0:\n");
}

/* Every HtmlError with its byte offset: malformed markup, max_depth, the
 * refused elements, the input's code without allow_code, a named reference
 * outside the table, a comment a browser ends early, a tree a browser would
 * restructure (misnesting, tables, a select's children, an end tag reaching
 * a left-out end tag), an end tag holding more than its name, a NUL. */
void
test_html_parse_errors(void)
{
    assert_codegen_loaded_pure_out(
        "html_parse_errors",
        "err 9: </div> while <b> is open\n"
        "err 5: unclosed <div>\n"
        "err 0: stray end tag </p>\n"
        "err 2: malformed end tag\n"
        "err 0: unterminated comment\n"
        "err 0: unterminated markup declaration\n"
        "err 9: unterminated attribute value\n"
        "err 2: unterminated <p> tag\n"
        "err 3: invalid attribute name 'a\"b'\n"
        "err 3: unexpected '=' in <p> tag\n"
        "err 0: <svg> is not parsed\n"
        "err 0: <noscript> is not parsed\n"
        "err 0: <script> is code: parse with allow_code=True\n"
        "err 0: <link> is code: parse with allow_code=True\n"
        "err 3: attribute 'onclick' of <p> is code: parse with "
        "allow_code=True\n"
        "err 3: attribute 'style' of <p> is code: parse with allow_code=True\n"
        "err 3: attribute 'href' of <a> is code: parse with allow_code=True\n"
        "<a href=\"https://example.com/?a=1&amp;b=2\">ok</a>\n"
        "<div><div><div>deep enough</div></div></div>\n"
        "err 15: nested deeper than max_depth (3)\n"
        "err 7: unclosed <title>\n"
        "err 3: unknown character reference '&euro;'\n"
        "err 0: abrupt comment end\n"
        "err 0: abrupt comment end\n"
        "err 7: comment ended by '--!>'\n"
        "<p>a</p><li>b</li>\n"
        "err 10: <div> would close an element outside <span>\n"
        "err 11: <li> would close an element outside <span>\n"
        "err 11: <a> inside <a>\n"
        "err 7: text directly in <table>\n"
        "err 7: <div> directly in <table>\n"
        "err 0: <td> outside its table\n"
        "err 4: </p> end tag holds more than its name\n"
        "err 4: </p> end tag holds more than its name\n"
        "err 8: <title> inside <select>\n"
        "err 8: <b> inside <select>\n"
        "err 10: </span> while <p> is open\n"
        "err 7: </b> while <p> is open\n"
        "err 9: </em> while <li> is open\n"
        "err 7: text directly in <table>\n"
        "err 11: text directly in <tr>\n"
        "err 12: <rp> inside <rt>\n"
        "err 7: <nobr> inside <nobr>\n"
        "err 0: <image> is not parsed\n"
        "err 10: a declarative shadow root is not parsed\n"
        "err 1: NUL byte\n"
        "err 10: </ruby> while <p> is open\n"
        "err 14: </optgroup> while <p> is open\n");
}

/* allow_code: code renders as it came, an attribute's value as written (its
 * references NOT decoded, since raw_attr escapes only `"`). */
void
test_html_parse_allow_code(void)
{
    assert_codegen_loaded_pure_out(
        "html_parse_allow_code",
        "<script>if (a < b && c) { x = \"</scr\" + \"ipt>\"; }</script>\n"
        "<p onclick=\"go(&quot;a&quot;) && b\" style=\"x:1\">t</p>\n"
        "<button onclick=\"a&amp;lt;b\">b</button>\n"
        "<a href=\"javascript:x()\">j</a><iframe src=\"/f\">raw <b></iframe>\n"
        "<link rel=\"stylesheet\" href=\"/a.css\"><meta name=\"d\" "
        "content=\"x\">\n"
        "<meta content=\"0;url=/x\" http-equiv=\"refresh\">\n"
        "err 8: <script> text holds '</script'\n"
        "err 8: <script> text holds '<!--'\n");
}

void
test_html_attr_names_widened(void)
{
    assert_codegen_loaded_pure_out(
        "html_attr_names_widened",
        "<div data-user_id=\"7\" v.x=\"1\" _a=\"2\" :b></div>\n"
        "<x-y></x-y>\n");
}

#define HTML_LOADS_CODE_NEEDLE "fault(f\"html: attribute '{name}' of <{tag}>"

void
test_html_loads_code_faults(void)
{
    assert_html_fault("html_loads_code_faults", HTML_LOADS_CODE_NEEDLE,
                      "<img src=\"/a.png\">\n",
                      "html: attribute 'src' of <script> loads code: set it "
                      "with raw_attr");
}

void
test_html_loads_code_checked_at_render(void)
{
    assert_html_fault("html_loads_code_checked_at_render",
                      HTML_LOADS_CODE_NEEDLE, "<a href=\"/x\"></a>\n",
                      "html: attribute 'SRC' of <SCRIPT> loads code: set it "
                      "with raw_attr");
}

void
test_html_loads_code_raw_attr(void)
{
    assert_codegen_loaded_pure_out(
        "html_loads_code_raw_attr",
        "<head><link rel=\"stylesheet\" href=\"/a.css\"><meta "
        "name=\"viewport\" content=\"w=1\"><script src=\"/app.js\"></script>"
        "<base href=\"/root/\"><animate attributeName=\"href\"></animate>"
        "</head>\n");
}

void
test_html_meta_link_accepted(void)
{
    assert_codegen_loaded_pure_out(
        "html_meta_link_accepted",
        "<head><meta name=\"viewport\" content=\"w=1\"><link "
        "rel=\"stylesheet\" href=\"/a.css\"><meta http-equiv=\"refresh\" "
        "content=\"0; url=/n\"><meta content=\"5\" http-equiv></head>\n");
}

#define HTML_META_NEEDLE "fault(\"html: <meta> content beside"
#define HTML_META_MSG                                                          \
    "html: <meta> content beside http-equiv can redirect: set it with "        \
    "raw_attr"

void
test_html_meta_refresh_faults(void)
{
    assert_html_fault("html_meta_refresh_faults", HTML_META_NEEDLE,
                      "<meta content=\"x\">\n", HTML_META_MSG);
}

void
test_html_meta_refresh_order_faults(void)
{
    assert_html_fault("html_meta_refresh_order_faults", HTML_META_NEEDLE,
                      "<meta charset=\"utf-8\">\n", HTML_META_MSG);
}

void
test_html_meta_refresh_checked_at_render(void)
{
    assert_html_fault("html_meta_refresh_checked_at_render", HTML_META_NEEDLE,
                      "<meta name=\"d\">\n", HTML_META_MSG);
}

/* `@template` (htmltemplate, T1): each hole context it admits, both
 * backends, ABSOLUTE output (114_html_template.velo). */
void
test_html_template_contexts(void)
{
    assert_codegen_loaded_pure_out("html_template_text",
                                   "<p>Hi &lt;b&gt;&amp;&lt;/b&gt;!</p>\n");
    assert_codegen_loaded_pure_out("html_template_node",
                                   "<p><i>ok</i> and <b>bold</b></p>\n");
    assert_codegen_loaded_pure_out(
        "html_template_attr_whole",
        "<p id=\"a&quot;b&amp;c&#39;d\" title=\"a&quot;b&amp;c&#39;d\" "
        "lang=\"a&quot;b&amp;c&#39;d\">z</p>\n");
    assert_codegen_loaded_pure_out(
        "html_template_attr_partial",
        "<p class=\"card warn-x &lt;lg&gt;\">z</p>\n");
    assert_codegen_loaded_pure_out(
        "html_template_rcdata",
        "<title>&lt;/title&gt;&lt;script&gt; - site</title>\n"
        "<textarea>&lt;/title&gt;&lt;script&gt;</textarea>\n");
    assert_codegen_loaded_pure_out(
        "html_template_literal_code",
        "<div onclick=\"go()\"><a href=\"javascript:void(0)\">&lt;x&gt;</a>"
        "<script>if (a < b) { run(); }</script></div>\n");
    assert_codegen_loaded_pure_out(
        "html_template_layout",
        "<section class=\"card\"><h2>T &amp; U</h2><p>body {not a hole}</p>"
        "<input type=\"checkbox\" checked><br><ul><li>one</li><li>two</li>"
        "</ul></section>\n");
    assert_codegen_loaded_pure_out(
        "html_template_attr_spellings",
        "<div title=\"a&amp;b\"><meta name=\"d\" content=\"a&amp;b\">"
        "<span><a href=\"a&amp;b\">x</a></span></div>\n");
    assert_codegen_loaded_pure_out("html_template_raw_value_decoded",
                                   "<meta name=\"d\" content=\"a&amp;v\">\n");
    assert_codegen_loaded_pure_out(
        "html_template_pre_keeps_space",
        "<div><pre>a\nb</pre><textarea>a\n  b</textarea></div>\n");
    assert_codegen_loaded_pure_out(
        "html_template_field_hole",
        "<article class=\"x in\"><h2>a&lt;b</h2><p>3</p></article>\n");
}

/* A struct method, a sum variant, an enum method and a struct held in a
 * field, each reaching a templated task (114_html_template.velo). */
void
test_html_template_decl_shapes(void)
{
    assert_codegen_loaded_pure_out("html_template_struct_method",
                                   "<p>Hi, a&lt;b!</p>\n");
    assert_codegen_loaded_pure_out("html_template_struct_method_shared_name",
                                   "<p>Hi, a&lt;b!</p>\n");
    assert_codegen_loaded_pure_out("html_template_sum_variant_method",
                                   "<p>Hi, a&lt;b!</p>\n");
    assert_codegen_loaded_pure_out("html_template_enum_method",
                                   "<p>m, a&lt;b!</p>\n");
    assert_codegen_loaded_pure_out("html_template_field_type_method",
                                   "<p>a&lt;b, x!</p>\n");
    assert_codegen_loaded_pure_out("html_template_field_struct_method",
                                   "<p>a, y!</p>\n");
    assert_codegen_loaded_pure_out("html_template_field_enum_method",
                                   "<p>m, y!</p>\n");
    assert_codegen_loaded_pure_out("html_template_struct_key_dunders",
                                   "1\n<p>x</p>\n");
    assert_codegen_loaded_pure_out(
        "html_template_derive_json_beside",
        "{\"p\":{\"x\":1},\"name\":\"q\"}\n<p>x</p>\n");
    assert_codegen_loaded_pure_out("html_template_field_named_like_task",
                                   "1\n<p>x</p>\n");
    assert_codegen_loaded_pure_out("html_template_enum_method_calls_task",
                                   "m1\n<p>x</p>\n");
    assert_codegen_loaded_pure_out("html_template_field_named_like_method",
                                   "1\n<p>x</p>\n");
    assert_codegen_loaded_pure_out("html_template_local_named_like_task",
                                   "1\n<p>x</p>\n");
}

/* A struct method reaching a templated task, both written in an imported
 * user module: the taint is by module, not only the importer's. */
void
test_html_template_struct_method_in_a_module(void)
{
    static const char *const lib_src =
        "\"\"\"A pages module.\"\"\"\n"
        "import html\n"
        "from htmltemplate import template\n"
        "\n"
        "task greeting(title: str, who: str) -> html.Element:\n"
        "    \"\"\"A template.\"\"\"\n"
        "    return @template(\"<p>{}, {}!</p>\", title, who)\n"
        "\n"
        "struct Page:\n"
        "    \"\"\"A handler.\"\"\"\n"
        "    title: str\n"
        "\n"
        "    def render(self, who: str) -> str:\n"
        "        \"\"\"Renders.\"\"\"\n"
        "        return html.render(greeting(self.title, who))\n";
    static const char *const main_src =
        "\"\"\"Main.\"\"\"\n"
        "from velo_c1531_pages import Page\n"
        "\n"
        "task main() -> int:\n"
        "    \"\"\"d\"\"\"\n"
        "    print(Page(\"Hi\").render(\"x\"))\n"
        "    return 0\n";

    FILE *lib = fopen("velo_c1531_pages.velo", "wb");
    TEST_ASSERT_NOT_NULL(lib);
    size_t ln = strlen(lib_src);
    TEST_ASSERT_EQUAL_size_t(ln, fwrite(lib_src, 1, ln, lib));
    TEST_ASSERT_EQUAL_INT(0, fclose(lib));

    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_c1531_module", &loaded, &diag);
    (void)remove("velo_c1531_pages.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged,
                        "html_template_struct_method_in_a_module");
    velo_lang_loaded_free(&loaded);
}

/* The same through a chain of imports: `main` imports only the module that
 * returns a `Page`, whose `render` reaches the template. */
void
test_html_template_struct_method_three_modules(void)
{
    static const char *const a_src =
        "\"\"\"Pages.\"\"\"\n"
        "import html\n"
        "from htmltemplate import template\n"
        "\n"
        "task greeting(t: str) -> html.Element:\n"
        "    \"\"\"A template.\"\"\"\n"
        "    return @template(\"<p>{}</p>\", t)\n"
        "\n"
        "struct Page:\n"
        "    \"\"\"A page.\"\"\"\n"
        "    title: str\n"
        "\n"
        "    def render(self) -> str:\n"
        "        \"\"\"Renders.\"\"\"\n"
        "        return html.render(greeting(self.title))\n";
    static const char *const b_src = "\"\"\"Source.\"\"\"\n"
                                     "from velo_c1531_a import Page\n"
                                     "\n"
                                     "task get() -> Page:\n"
                                     "    \"\"\"A page.\"\"\"\n"
                                     "    return Page(\"hi\")\n";
    static const char *const main_src = "\"\"\"Main.\"\"\"\n"
                                        "from velo_c1531_b import get\n"
                                        "\n"
                                        "struct View:\n"
                                        "    \"\"\"A view.\"\"\"\n"
                                        "    n: int\n"
                                        "\n"
                                        "    def show(self) -> str:\n"
                                        "        \"\"\"Shows the page.\"\"\"\n"
                                        "        return get().render()\n"
                                        "\n"
                                        "task main() -> int:\n"
                                        "    \"\"\"d\"\"\"\n"
                                        "    print(View(1).show())\n"
                                        "    return 0\n";

    const char *const files[2][2] = {
        {"velo_c1531_a.velo", a_src},
        {"velo_c1531_b.velo", b_src},
    };
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(files[i][0], "wb");
        TEST_ASSERT_NOT_NULL(f);
        size_t n = strlen(files[i][1]);
        TEST_ASSERT_EQUAL_size_t(n, fwrite(files[i][1], 1, n, f));
        TEST_ASSERT_EQUAL_INT(0, fclose(f));
    }
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    velo_error_code_t e =
        velo_case_load_src(main_src, "codegen_c1531_three", &loaded, &diag);
    (void)remove("velo_c1531_a.velo");
    (void)remove("velo_c1531_b.velo");
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, e, diag.msg);
    assert_codegen_prog(loaded.merged,
                        "html_template_struct_method_three_modules");
    velo_lang_loaded_free(&loaded);
}

/* A template whose one-statement expansion hoists thousands of sequenced
 * call arguments still lowers natively (116_html_template_big.velo). */
void
test_html_template_big(void)
{
    assert_codegen_loaded_pure_out("html_template_big",
                                   "16024\n"
                                   "<ul><h1>a&lt;b</h1><b>x</b><b>\n"
                                   "><b>x</b><b>x</b></ul>\n");
}

/* A URL hole goes through `attr`: an unsafe scheme faults at html's own
 * site, as the builder does (DEC-HTML-6). */
void
test_html_template_url_hole_faults(void)
{
    assert_html_fault("html_template_url_hole_faults",
                      "fault(f\"html: unsafe URL", "",
                      "html: unsafe URL scheme 'javascript:' in href");
}

/* A style or script text where a browser reads it as markup (inside svg or
 * math, nested, through a namespace switch) is escaped: written verbatim it
 * would run `<img onerror>` (gitea #1921). */
void
test_html_foreign_raw_text_escaped(void)
{
    static const char *const leaves[] = {"style", "script", "STYLE"};
    static const char *const wraps[][2] = {
        {"<svg>", "</svg>"},
        {"<math>", "</math>"},
        {"<SVG><g>", "</g></SVG>"},
        {"<svg><foreignObject><svg>", "</svg></foreignObject></svg>"},
        {"<math><svg>", "</svg></math>"},
        {"<math><mi><mglyph>", "</mglyph></mi></math>"},
        {"<math><annotation-xml>", "</annotation-xml></math>"},
        {"<math><annotation-xml><svg>", "</svg></annotation-xml></math>"},
        {"<math><svg><foreignObject>", "</foreignObject></svg></math>"},
        {"<svg><math><mi>", "</mi></math></svg>"},
    };
    char want[8192] = "";
    size_t at = 0;
    for (size_t l = 0; l < sizeof leaves / sizeof leaves[0]; l++) {
        for (size_t w = 0; w < sizeof wraps / sizeof wraps[0]; w++) {
            int n = snprintf(want + at, sizeof want - at,
                             "%s<%s>&lt;img src=x onerror=alert(1)&gt;&amp;"
                             "</%s>%s\n",
                             wraps[w][0], leaves[l], leaves[l], wraps[w][1]);
            TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof want - at);
            at += (size_t)n;
        }
    }
    assert_codegen_loaded_pure_out("html_foreign_raw_text_escaped", want);
}

/* Below an element whose content a browser reads as text, and for a style
 * holding `<` below a select, the text is escaped; a style without `<` and a
 * script below a select stay verbatim. */
void
test_html_swallowed_raw_text_escaped(void)
{
    static const char *const tags[] = {"textarea", "title",     "xmp",
                                       "iframe",   "noscript",  "noembed",
                                       "noframes", "plaintext", "select"};
    char want[4096] = "";
    size_t at = 0;
    for (size_t t = 0; t < sizeof tags / sizeof tags[0]; t++) {
        int n = snprintf(want + at, sizeof want - at,
                         "<%s><style>&lt;/textarea&gt;&lt;img src=x "
                         "onerror=alert(1)&gt;</style></%s>\n",
                         tags[t], tags[t]);
        TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof want - at);
        at += (size_t)n;
    }
    int n = snprintf(want + at, sizeof want - at, "%s",
                     "<svg><foreignObject><textarea><script>&lt;/textarea&gt;"
                     "&lt;img src=x onerror=alert(1)&gt;</script></textarea>"
                     "</foreignObject></svg>\n"
                     "<select><option><style>a > b & c {}</style></option>"
                     "</select>\n"
                     "<select><optgroup><option><style>a&lt;b</style></option>"
                     "</optgroup></select>\n"
                     "<select><script>if (a < b) {}</script></select>\n");
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof want - at);
    assert_codegen_loaded_pure_out("html_swallowed_raw_text_escaped", want);
}

/* The HTML and MathML text integration points switch back to HTML: a style
 * there is raw text, verbatim. An annotation-xml is one only with an HTML
 * encoding, the first of a repeated attribute deciding. */
void
test_html_foreign_integration_verbatim(void)
{
    assert_codegen_loaded_pure_out(
        "html_foreign_integration_verbatim",
        "<svg><foreignObject><style>a > b { color: red }</style>"
        "</foreignObject></svg>\n"
        "<svg><foreignobject><style>a > b { color: red }</style>"
        "</foreignobject></svg>\n"
        "<svg><desc><style>a > b { color: red }</style></desc></svg>\n"
        "<svg><title><style>a > b { color: red }</style></title></svg>\n"
        "<math><mi><style>a > b { color: red }</style></mi></math>\n"
        "<math><mo><style>a > b { color: red }</style></mo></math>\n"
        "<math><mn><style>a > b { color: red }</style></mn></math>\n"
        "<math><ms><style>a > b { color: red }</style></ms></math>\n"
        "<math><mtext><style>a > b { color: red }</style></mtext></math>\n"
        "<math><annotation-xml encoding=\"text/html\"><style>a > b { color: "
        "red }</style></annotation-xml></math>\n"
        "<math><annotation-xml encoding=\"APPLICATION/XHTML+XML\"><style>a > "
        "b { color: red }</style></annotation-xml></math>\n"
        "<math><annotation-xml encoding=\"text/plain\"><style>a &gt; b { "
        "color: red }</style></annotation-xml></math>\n"
        "<math><annotation-xml encoding=\"text/plain\" "
        "encoding=\"text/html\"><style>a &gt; b { color: red }</style>"
        "</annotation-xml></math>\n"
        "<svg><foreignObject><div><style>a > b { color: red }</style></div>"
        "</foreignObject></svg>\n"
        "<math><annotation-xml><svg><foreignObject><style>a > b { color: red "
        "}</style></foreignObject></svg></annotation-xml></math>\n");
}

/* A void element in foreign content gets an end tag, and a font without
 * color, face or size stays foreign. */
void
test_html_foreign_void_end_tag(void)
{
    assert_codegen_loaded_pure_out(
        "html_foreign_void_end_tag",
        "<svg><input></input><font class=\"c\"></font>"
        "<style>&lt;b&gt;</style></svg>\n");
}

/* An element a browser breaks out of foreign content at FAULTS at render:
 * the browser would not build the tree render was given. */
void
test_html_foreign_breakout_faults(void)
{
    assert_html_fault(
        "html_foreign_breakout_faults", "fault(f\"html: <{tag}> inside svg",
        "before\n",
        "html: <DIV> inside svg or math: a browser ends the foreign content "
        "there");
}

void
test_html_foreign_font_faults(void)
{
    assert_html_fault(
        "html_foreign_font_faults", "fault(f\"html: <{tag}> inside svg",
        "before\n",
        "html: <font> inside svg or math: a browser ends the foreign content "
        "there");
}

void
test_html_foreign_annotation_breakout_faults(void)
{
    assert_html_fault(
        "html_foreign_annotation_breakout_faults",
        "fault(f\"html: <{tag}> inside svg", "before\n",
        "html: <img> inside svg or math: a browser ends the foreign content "
        "there");
}

void
test_html_foreign_font_face_faults(void)
{
    assert_html_fault(
        "html_foreign_font_face_faults", "fault(f\"html: <{tag}> inside svg",
        "before\n",
        "html: <font> inside svg or math: a browser ends the foreign content "
        "there");
}

void
test_html_foreign_font_size_faults(void)
{
    assert_html_fault(
        "html_foreign_font_size_faults", "fault(f\"html: <{tag}> inside svg",
        "before\n",
        "html: <font> inside svg or math: a browser ends the foreign content "
        "there");
}

/* A frameset a browser ignores leaves its children live in its parent, and
 * an element named like the raw-text element it sits in ends that text
 * early: either would make markup render did not model live, so both FAULT
 * (each case is a shape that ran script in Chromium without the fault). */
void
test_html_frameset_faults(void)
{
    assert_html_fault("html_frameset_faults",
                      "fault(\"html: <frameset> is not rendered", "before\n",
                      "html: <frameset> is not rendered: a browser drops it "
                      "after any content and keeps its children");
}

void
test_html_mglyph_frameset_faults(void)
{
    assert_html_fault("html_mglyph_frameset_faults",
                      "fault(\"html: <frameset> is not rendered", "before\n",
                      "html: <frameset> is not rendered: a browser drops it "
                      "after any content and keeps its children");
}

void
test_html_title_early_end_faults(void)
{
    assert_html_fault("html_title_early_end_faults",
                      "fault(f\"html: <{tag}> inside <{rt}>", "before\n",
                      "html: <title> inside <title>: its end tag ends the "
                      "<title> text early");
}

void
test_html_mglyph_title_early_end_faults(void)
{
    assert_html_fault("html_mglyph_title_early_end_faults",
                      "fault(f\"html: <{tag}> inside <{rt}>", "before\n",
                      "html: <title> inside <title>: its end tag ends the "
                      "<title> text early");
}

void
test_html_textarea_early_end_faults(void)
{
    assert_html_fault("html_textarea_early_end_faults",
                      "fault(f\"html: <{tag}> inside <{rt}>", "before\n",
                      "html: <TEXTAREA> inside <textarea>: its end tag ends "
                      "the <textarea> text early");
}

void
test_html_noscript_early_end_faults(void)
{
    assert_html_fault("html_noscript_early_end_faults",
                      "fault(f\"html: <{tag}> inside <{rt}>", "before\n",
                      "html: <noscript> inside <noscript>: its end tag ends "
                      "the <noscript> text early");
}

void
test_html_outer_raw_early_end_faults(void)
{
    assert_html_fault("html_outer_raw_early_end_faults",
                      "fault(f\"html: <{tag}> inside <{rt}>", "before\n",
                      "html: <title> inside <title>: its end tag ends the "
                      "<title> text early");
}

/* At an integration point the content is HTML again, so no breakout. */
void
test_html_foreign_integration_breakout_ok(void)
{
    assert_codegen_loaded_pure_out(
        "html_foreign_integration_breakout_ok",
        "<svg><foreignObject><p>t</p></foreignObject></svg>\n"
        "<math><mi><b>u</b></mi></math>\n");
}

/* A {node} hole takes the escaping with it: render decides. */
void
test_html_template_node_foreign_style(void)
{
    assert_codegen_loaded_pure_out(
        "html_template_node_foreign_style",
        "<div><svg><style>&lt;img src=x onerror=alert(1)&gt;</style></svg>"
        "</div>\n");
}

/* The check refuses @p name (115_html_template_refused.velo) with a message
 * holding @p want. */
static void
assert_template_refused(const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    velo_error_code_t rc = velo_case_load("codegen", name, &loaded, NULL);
    TEST_ASSERT_EQUAL_INT_MESSAGE(VELO_SUCCESS, rc, name);
    velo_lang_eval_diag_t diag = {0};
    velo_lang_typeinfo_t *types = NULL;
    rc = velo_lang_typecheck_types(loaded.merged, &diag, &types);
    velo_lang_typeinfo_free(types);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(VELO_SUCCESS, rc, name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(diag.msg, want), diag.msg);
}

/* Every context `@template` cannot make safe is a compile error, and so is
 * a malformed template (docs/html-design.md section 2.3). */
void
test_html_template_refusals(void)
{
    static const struct {
        const char *name;
        const char *want;
    } rows[] = {
        {"html_template_node_in_attr_refused",
         "a {node} hole goes only in element content, not in the value of "
         "<p title>"},
        {"html_template_node_in_rcdata_refused",
         "a {node} hole goes only in element content, not in <title>"},
        {"html_template_script_refused",
         "a hole in <script> is reserved for the js / css libraries"},
        {"html_template_style_refused",
         "a hole in <style> is reserved for the js / css libraries"},
        {"html_template_event_attr_refused",
         "a hole cannot go in the value of <p onclick>"},
        {"html_template_style_attr_refused",
         "a hole cannot go in the value of <p style>"},
        {"html_template_srcdoc_refused",
         "a hole cannot go in the value of <iframe srcdoc>"},
        {"html_template_loads_code_refused",
         "a hole cannot go in the value of <script src>"},
        {"html_template_meta_refresh_refused",
         "a hole cannot go in the value of <meta content>"},
        {"html_template_tag_name_refused", "a hole cannot be a tag name"},
        {"html_template_attr_name_refused",
         "a hole cannot be an attribute name"},
        {"html_template_comment_refused",
         "a hole cannot go in a comment or a doctype"},
        {"html_template_unquoted_partial_refused",
         "must be the whole value or sit in a quoted one"},
        {"html_template_hole_count_refused", "2 holes but 1 values"},
        {"html_template_two_roots_refused",
         "a template has exactly one root element, not 2"},
        {"html_template_bad_hole_refused", "a hole is `{}` or `{node}`"},
        {"html_template_malformed_refused",
         "</p> while <b> is open (line 1 of the template)"},
        {"html_template_not_literal_refused",
         "the first argument must be a string literal"},
        {"html_template_needs_import_html", "unbound name 'html'"},
        {"html_template_dropped_hole_refused",
         "a hole in markup the parser drops"},
        {"html_template_hole_outside_root_refused",
         "a hole outside the root element"},
        {"html_template_text_outside_root_refused",
         "text or markup outside the root element"},
        {"html_template_control_byte_refused", "the text holds a control byte"},
        {"html_template_lone_brace_refused", "a lone `}`"},
        {"html_template_doctype_refused",
         "a hole cannot go in a comment or a doctype"},
        {"html_template_end_tag_refused", "a hole cannot be a tag name"},
        {"html_template_iframe_body_refused",
         "a hole cannot go in an <iframe> body"},
        {"html_template_char_ref_sentinel_refused",
         "a character reference decodes to a control byte"},
        {"html_template_shadowed_html_refused",
         "shadowed by a local of the same name where it is called"},
        {"html_template_alias_capture_refused",
         "but 'html' names a different module where it is called"},
        {"html_template_local_html_in_hole_refused",
         "shadowed by a local of the same name where it is called"},
        {"html_template_dropped_hole_smuggled_refused",
         "a character reference decodes to a control byte"},
        {"html_template_raw_value_cut_refused",
         "a hole in the value of <meta content> must be the whole value"},
        {"html_template_script_attr_refused",
         "a hole cannot go in the value of <script type>: it decides how "
         "code runs"},
        {"html_template_http_equiv_refused",
         "a hole cannot go in the value of <meta http-equiv>"},
        {"html_template_svg_refused", "<svg> is not parsed"},
        {"html_template_math_refused", "<math> is not parsed"},
        {"html_template_left_out_key_dunders_named",
         "(left out: Card.__eq__, Card.__hash__): a struct set element "
         "('Card') needs both __eq__ and __hash__"},
    };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        assert_template_refused(rows[i].name, rows[i].want);
    }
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
    RUN_TEST(test_html_render_escapes);
    RUN_TEST(test_html_bad_attr_name_faults);
    RUN_TEST(test_html_bad_tag_faults);
    RUN_TEST(test_html_render_checks_names);
    RUN_TEST(test_html_render_checks_attr_names);
    RUN_TEST(test_html_render_none_faults);
    RUN_TEST(test_html_render_cr_nul);
    RUN_TEST(test_html_select_foreign_faults);
    RUN_TEST(test_html_tags_render);
    RUN_TEST(test_html_document);
    RUN_TEST(test_html_url_javascript_faults);
    RUN_TEST(test_html_url_data_faults);
    RUN_TEST(test_html_url_checked_at_render);
    RUN_TEST(test_html_void_text_faults);
    RUN_TEST(test_html_void_checked_at_render);
    RUN_TEST(test_html_script_end_tag_faults);
    RUN_TEST(test_html_script_comment_open_faults);
    RUN_TEST(test_html_style_checked_at_render);
    RUN_TEST(test_html_script_element_child_faults);
    RUN_TEST(test_html_url_xlink_faults);
    RUN_TEST(test_html_extend_void_faults);
    RUN_TEST(test_html_script_element_checked_at_render);
    RUN_TEST(test_html_code_attr_on_faults);
    RUN_TEST(test_html_code_attr_mixed_case_faults);
    RUN_TEST(test_html_code_attr_srcdoc_faults);
    RUN_TEST(test_html_code_attr_style_faults);
    RUN_TEST(test_html_code_attr_flag_faults);
    RUN_TEST(test_html_code_attr_checked_at_render);
    RUN_TEST(test_html_raw_attr_code);
    RUN_TEST(test_html_response_html);
    RUN_TEST(test_html_parse_tree);
    RUN_TEST(test_html_parse_errors);
    RUN_TEST(test_html_parse_allow_code);
    RUN_TEST(test_html_attr_names_widened);
    RUN_TEST(test_html_loads_code_faults);
    RUN_TEST(test_html_loads_code_checked_at_render);
    RUN_TEST(test_html_loads_code_raw_attr);
    RUN_TEST(test_html_meta_link_accepted);
    RUN_TEST(test_html_meta_refresh_faults);
    RUN_TEST(test_html_meta_refresh_order_faults);
    RUN_TEST(test_html_meta_refresh_checked_at_render);
    RUN_TEST(test_html_template_contexts);
    RUN_TEST(test_html_template_decl_shapes);
    RUN_TEST(test_html_template_struct_method_in_a_module);
    RUN_TEST(test_html_template_struct_method_three_modules);
    RUN_TEST(test_html_template_big);
    RUN_TEST(test_html_template_refusals);
    RUN_TEST(test_html_template_url_hole_faults);
    RUN_TEST(test_html_foreign_raw_text_escaped);
    RUN_TEST(test_html_swallowed_raw_text_escaped);
    RUN_TEST(test_html_foreign_integration_verbatim);
    RUN_TEST(test_html_foreign_void_end_tag);
    RUN_TEST(test_html_foreign_breakout_faults);
    RUN_TEST(test_html_foreign_font_faults);
    RUN_TEST(test_html_foreign_annotation_breakout_faults);
    RUN_TEST(test_html_foreign_font_face_faults);
    RUN_TEST(test_html_foreign_font_size_faults);
    RUN_TEST(test_html_frameset_faults);
    RUN_TEST(test_html_mglyph_frameset_faults);
    RUN_TEST(test_html_title_early_end_faults);
    RUN_TEST(test_html_mglyph_title_early_end_faults);
    RUN_TEST(test_html_textarea_early_end_faults);
    RUN_TEST(test_html_noscript_early_end_faults);
    RUN_TEST(test_html_outer_raw_early_end_faults);
    RUN_TEST(test_html_foreign_integration_breakout_ok);
    RUN_TEST(test_html_template_node_foreign_style);
#endif
    return UNITY_END();
}
