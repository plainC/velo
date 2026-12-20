/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_xml.c
 * @brief The `xml` stdlib module (gitea #297, docs/xml-design.md): both
 *        backends answer the ABSOLUTE text below
 *        (tests/lang_cases/codegen/146_xml_parse.velo, 147_xml_paths.velo,
 *        148_xml_render.velo, 151_xml_reader.velo and 156_xml_writer.velo
 *        spell each case), and a malformed path or a misused builder,
 *        reader or writer faults at xml's own site.
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* The accepted documents: the declaration and a BOM, attribute value and
 * line-end normalization, references, doctypes skipped unread, namespaces
 * resolved with the prefixes kept, non-ASCII names, text and CDATA runs. */
void
test_xml_parse_tree(void)
{
    assert_codegen_loaded_pure_out(
        "xml_parse_tree",
        "<a></>\n"
        "<a>T'x'</>\n"
        "<a b='1' c='2 3'>T't\\nu\\nv'</>\n"
        "<a>T'<>&\"'AB😀'</>\n"
        "<a></>\n"
        "<a></>\n"
        "<a{urn:d} xmlns{http://www.w3.org/2000/xmlns/}='urn:d' "
        "xmlns:x{http://www.w3.org/2000/xmlns/}='urn:x'><x:b{urn:x} "
        "x:c{urn:x}='1' c='2'><d "
        "xmlns{http://www.w3.org/2000/xmlns/}=''></></></>\n"
        "<a xml:lang{http://www.w3.org/XML/1998/namespace}='fi'></>\n"
        "<é><ö:x{urn:o} xmlns:ö{http://www.w3.org/2000/xmlns/}='urn:o'></></>\n"
        "<a>T'  '<b></>T'\\n'</>\n"
        "<a>C' 'T' x '#'c'T' y'</>\n");
}

/* One refused document per rule, with its offset, line and column. */
void
test_xml_parse_errors(void)
{
    assert_codegen_loaded_pure_out(
        "xml_parse_errors",
        "err 0 1:1 no root element\n"
        "err 0 1:1 content outside the root element\n"
        "err 3 1:4 end tag </b> does not match <a>\n"
        "err 3 1:4 unclosed <a>\n"
        "err 9 1:10 duplicate attribute 'b'\n"
        "err 35 1:36 duplicate attribute 'q:x'\n"
        "err 5 1:6 attribute 'b' value is not quoted\n"
        "err 6 1:7 '<' in attribute 'b' value\n"
        "err 3 1:4 undeclared entity '&bogus;'\n"
        "err 3 1:4 reference to a character XML forbids '&#0;'\n"
        "err 3 1:4 reference to a character XML forbids '&#xD800;'\n"
        "err 3 1:4 unterminated reference\n"
        "err 3 1:4 ']]>' in text\n"
        "err 12 1:13 a DTD internal subset is not processed\n"
        "err 24 1:25 a DTD internal subset is not processed\n"
        "err 4 1:5 a second root element\n"
        "err 4 1:5 content after the root element\n"
        "err 0 1:1 content outside the root element\n"
        "err 1 1:2 undeclared namespace prefix 'p'\n"
        "err 3 1:4 the prefix 'xmlns' cannot be declared\n"
        "err 3 1:4 prefix 'p' undeclared to an empty URI\n"
        "err 3 1:4 the xml prefix and namespace bind only each other\n"
        "err 1 1:2 invalid qualified name 'a:b:c'\n"
        "err 10 1:11 '--' inside a comment\n"
        "err 10 1:11 '--' inside a comment\n"
        "err 3 1:4 an XML declaration only at the start of the document\n"
        "err 0 1:1 XML version '1.1' is not supported\n"
        "err 0 1:1 encoding 'latin-1' is not supported (UTF-8 only)\n"
        "err 1 1:2 an XML declaration only at the start of the document\n"
        "err 3 1:4 a character XML forbids\n"
        "err 3 1:4 a character XML forbids\n"
        "err 0 1:1 content outside the root element\n"
        "err 8 1:9 expected whitespace before an attribute in <a>\n"
        "err 10 3:7 duplicate attribute 'b'\n"
        "err 6 1:7 end tag </a> does not match <b>\n"
        "err 12 1:13 a doctype only once, before the root element\n"
        "err 4 1:5 a doctype only once, before the root element\n"
        "err 3 1:4 markup declaration inside an element\n"
        "err 1 1:2 invalid qualified name 'p:1a'\n"
        "err 1 1:2 invalid qualified name 'p:-a'\n"
        "err 15 1:16 invalid qualified name 'p:.x'\n"
        "err 3 1:4 invalid qualified name 'xmlns:1p'\n"
        "err 3 1:4 invalid qualified name 'xml:.lang'\n"
        "err 1 1:2 invalid qualified name 'p:\xcc\x80"
        "a'\n"
        "err 5 1:6 processing instruction target 'XmL' is reserved\n");
}

/* parse's keywords (comments dropped and the text around one merged,
 * whitespace-only runs dropped, a lower and a negative max_depth), and a
 * binding an inner element rebinds restored once that element closes. */
void
test_xml_parse_options(void)
{
    assert_codegen_loaded_pure_out(
        "xml_parse_options",
        "<a>T'xy'</>\n"
        "<a>T'x'#'c'T'y'</>\n"
        "<a><b></><c>T' x '</></>\n"
        "<a><b></></>\n"
        "err 6 1:7 nested deeper than max_depth (2)\n"
        "err 0 1:1 max_depth must not be negative (-1)\n"
        "<p:a{u} xmlns:p{http://www.w3.org/2000/xmlns/}='u' "
        "xmlns{http://www.w3.org/2000/xmlns/}='d'>"
        "<p:b{v} xmlns:p{http://www.w3.org/2000/xmlns/}='v' "
        "xmlns{http://www.w3.org/2000/xmlns/}=''>"
        "<e></></><p:c{u}></><f{d}></></>\n");
}

/* The hostile documents of docs/xml-design.md section 5, each refused (or,
 * for the crowds of attributes and prefixes, read) in linear time. */
void
test_xml_hostile(void)
{
    assert_codegen_loaded_pure_out(
        "xml_hostile",
        "laughs: err 36 1:37 a DTD internal subset is not processed\n"
        "xxe_file: err 12 1:13 a DTD internal subset is not processed\n"
        "xxe_http: err 53 1:54 undeclared entity '&e;'\n"
        "xxe_param: err 12 1:13 a DTD internal subset is not processed\n"
        "quadratic: err 12 1:13 a DTD internal subset is not processed\n"
        "deep: err 768 1:769 nested deeper than max_depth (256)\n"
        "deep_ok: ok a 0 1\n"
        "deep_257: err 768 1:769 nested deeper than max_depth (256)\n"
        "attrs: ok a 2000 0\n"
        "attrs_dup: err 23783 1:23784 duplicate attribute 'a1999'\n"
        "prefixes: ok r 1000 5000\n"
        "utf8: err 3 1:4 invalid UTF-8\n"
        "nul: err 3 1:4 a character XML forbids\n"
        "utf16: err 0 1:1 UTF-16 is not supported (UTF-8 only)\n");
}

/* The queries: a local name in any namespace, `{uri}name`, `{}name`; the
 * xmlns declarations out of a local-name attribute lookup. */
void
test_xml_queries(void)
{
    assert_codegen_loaded_pure_out("xml_queries",
                                   "title g:title entry entry\n"
                                   "entry entry\n"
                                   "entry\n"
                                   "entry\n"
                                   "title g:title\n"
                                   "g:title\n"
                                   "A & B\n"
                                   "no x title\n"
                                   "1 1 2 fi fi\n"
                                   "None None urn:g urn:atom None\n"
                                   "1 xyzw 1\n"
                                   "23\n");
    /* gitea #1779: the child itself, so a write through a `mut` binding of
     * find / find_all's answer is in the tree. */
    assert_codegen_loaded_pure_out("xml_queries_answer_the_child",
                                   "z\nurn:x 1\nTrue\nTrue\nxyz\n");
}

/* The path accessors (docs/xml-design.md section 3.3): steps by local
 * name, `*`, `{uri}` and `{}`, the 0-based index, attributes, text read
 * through `int(s)` / `float(s)` / the XML Schema booleans, and the path an
 * XmlPathError names. */
void
test_xml_paths(void)
{
    assert_codegen_loaded_pure_out(
        "xml_paths",
        "r\n"
        "a g:a a\n"
        "a a\n"
        "b\n"
        "a\n"
        " 7 \n"
        "x\n"
        "2\n"
        "2\n"
        "3\n"
        "error: no attribute missing at a/c/@missing [a/c/@missing]\n"
        "error: no element d at a/d [a/d]\n"
        "error: no element a at a[3] [a[3]]\n"
        "8\n"
        "expected int, got 'x' at a/b[1]\n"
        "17\n"
        "True\n"
        "False\n"
        "True\n"
        "expected bool, got ' 7 ' at a/b\n"
        "no element x at a/c/x [a/c/x]\n"
        "no element q at q [q]\n"
        "1\n");
}

/* A malformed path FAULTS at xml's own fault site, with the path and why,
 * whatever the document holds. */
static void
assert_path_fault(const char *name, const char *msg)
{
    const char *src = velo_lang_stdlib_source("xml", 3);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<xml>", "fault(f\"xml: malformed path",
                             "before\n", true, msg);
}

void
test_xml_path_malformed_faults(void)
{
    assert_path_fault("xml_path_malformed_attr_step",
                      "xml: malformed path '@a/b' at byte offset 2: an "
                      "attribute step ends the path");
    assert_path_fault("xml_path_malformed_index",
                      "xml: malformed path 'a[x]' at byte offset 2: an index "
                      "is 1 to 18 digits");
    assert_path_fault("xml_path_malformed_get_attr",
                      "xml: malformed path 'a/@n' at byte offset 4: get reads "
                      "elements, not an attribute");
    assert_path_fault("xml_path_malformed_trailing_slash",
                      "xml: malformed path 'a/' at byte offset 1: a path ends "
                      "with '/'");
    assert_path_fault("xml_path_malformed_prefix",
                      "xml: malformed path 'gesmes:subject' at byte offset 6: "
                      "a prefix in a name: write {uri}name or the local name");
    assert_path_fault("xml_path_malformed_star_uri",
                      "xml: malformed path '{urn:h}*' at byte offset 7: '*' "
                      "takes no {uri}");
}

/* render(parse(x)) for every document the X0 cases accept: the normalized
 * text (double quotes, `<a/>` for an empty element, the prolog dropped,
 * references written back only where needed), and the parse of that text
 * equal to the first tree and rendering to the same text; the crowds of
 * attributes and prefixes and the deepest accepted nesting by size. */
void
test_xml_render_roundtrip(void)
{
    assert_codegen_loaded_pure_out(
        "xml_render_roundtrip",
        "<a/>\n"
        "same True True 4\n"
        "<a>x</a>\n"
        "same True True 8\n"
        "<a b=\"1\" c=\"2 3\">t\n"
        "u\n"
        "v</a>\n"
        "same True True 26\n"
        "<a>&lt;&gt;&amp;\"'AB😀</a>\n"
        "same True True 28\n"
        "<a/>\n"
        "same True True 4\n"
        "<a/>\n"
        "same True True 4\n"
        "<a xmlns=\"urn:d\" xmlns:x=\"urn:x\"><x:b x:c=\"1\" c=\"2\"><d "
        "xmlns=\"\"/></x:b></a>\n"
        "same True True 75\n"
        "<a xml:lang=\"fi\"/>\n"
        "same True True 18\n"
        "<é><ö:x xmlns:ö=\"urn:o\"/></é>\n"
        "same True True 33\n"
        "<a>  <b/>\n"
        "</a>\n"
        "same True True 14\n"
        "<a><![CDATA[ ]]> x <!--c--> y</a>\n"
        "same True True 33\n"
        "<a>x<!--c-->y</a>\n"
        "same True True 17\n"
        "<a>  <b/>\n"
        "<c> x </c></a>\n"
        "same True True 24\n"
        "<a><b><c/></b></a>\n"
        "same True True 18\n"
        "<p:a xmlns:p=\"u\" xmlns=\"d\"><p:b xmlns:p=\"v\" "
        "xmlns=\"\"><e/></p:b><p:c/><f/></p:a>\n"
        "same True True 79\n"
        "<feed xmlns=\"urn:atom\" xmlns:g=\"urn:g\" xmlns:p=\"urn:p\" id=\"1\" "
        "g:id=\"2\" xml:lang=\"fi\">\n"
        "  <title>A &amp; B</title>\n"
        "  <g:title>G</g:title>\n"
        "  <entry n=\"1\"><t>x<![CDATA[y]]><!-- c -->z<b>w</b></t></entry>\n"
        "  <entry n=\"2\" xmlns=\"\"/>\n"
        "</feed>\n"
        "same True True 233\n"
        "<a b=\"x&#9;y&#10;z&#13;w&lt;&quot;'>\">p&#13;q\tr ]]&gt; '\"</a>\n"
        "same True True 61\n"
        "<a><?t spaced  data "
        "?><?u?><![CDATA[]]><![CDATA[a]]><![CDATA[b]]></a>\n"
        "same True True 69\n"
        "same True True 23784\n"
        "same True True 65237\n"
        "same True True 1789\n");
}

/* Built trees (tests/lang_cases/codegen/148_xml_render.velo): the
 * declarations render adds only where no declaration in scope binds a
 * prefix to its name's namespace, an xlink attribute in Clark notation,
 * xml:lang with none, parse(render(t)) equal to t apart from the added
 * declarations; the escaping of text, attribute values, CDATA (a `]]>`
 * split, a CR written as text), comments, processing instructions and the
 * characters XML cannot carry and bytes that are not UTF-8 (U+FFFD), and
 * what a parse reads back. */
void
test_xml_render_built(void)
{
    assert_codegen_loaded_pure_out(
        "xml_render_built",
        "<feed xml:lang=\"fi\" "
        "xmlns=\"http://www.w3.org/2005/Atom\"><title>Notes &amp; "
        "&lt;news&gt;</title><link href=\"https://example.org/?a=1&amp;b=2\" "
        "xl:type=\"simple\" "
        "xmlns:xl=\"http://www.w3.org/1999/xlink\"/><content "
        "type=\"xhtml\"><div "
        "xmlns=\"http://www.w3.org/1999/xhtml\"><p>one</p><plain "
        "xmlns=\"\">none</plain></div></content></feed>\n"
        "same True\n"
        "<feed{http://www.w3.org/2005/Atom} "
        "xml:lang{http://www.w3.org/XML/1998/namespace}='fi'><title{http://"
        "www.w3.org/2005/Atom}>T'Notes & "
        "<news>'</><link{http://www.w3.org/2005/Atom} "
        "href{}='https://example.org/?a=1&b=2' "
        "xl:type{http://www.w3.org/1999/xlink}='simple'></><content{http://"
        "www.w3.org/2005/Atom} "
        "type{}='xhtml'><div{http://www.w3.org/1999/xhtml}><p{http://"
        "www.w3.org/1999/xhtml}>T'one'</><plain{}>T'none'</></></></>\n"
        "<r><g:a xmlns:g=\"urn:g\"/><g:b xmlns:g=\"urn:g\"><g:c/></g:b><g:d "
        "xmlns:g=\"urn:h\"/></r>\n"
        "same True\n"
        "<r xmlns:g=\"urn:g\"><g:a/><g:b g:k=\"v\"/><x g:k=\"w\" "
        "xmlns:g=\"urn:h\"/></r>\n"
        "same True\n"
        "<p:r xmlns=\"urn:d\" xmlns:p=\"urn:p\"><p:s q:k=\"1\" r:k2=\"2\" "
        "xmlns:q=\"urn:q\" xmlns:r=\"urn:q\"/><v/><t "
        "xmlns=\"\"><u/></t></p:r>\n"
        "same True\n"
        "<e v=\"&amp; &lt; > &quot; ' &#9;&#10;&#13; end\" w=\"ctl��\">&amp; "
        "&lt; &gt; \" ' \t\n"
        "&#13; ]]&gt; end<![CDATA[a]]]]><![CDATA[>b<&]]>cr&#13;inside<!-- a - "
        "b <&> --><?app x='1' <&>?><?bare?>ctl �� �� � ok</e>\n"
        "<e{} v{}='& < > \" ' \\t\\n\\r end' w{}='ctl��'>T'& < > \" ' "
        "\\t\\n\\r ]]> end'C'a]]'C'>b<&'T'cr\\rinside'#' a - b <&> "
        "'?app:'x='1' <&>'?bare:''T'ctl �� �� � ok'</>\n"
        "<u v=\"x�y\">�é���!</u>\n"
        "<u{} v{}='x�y'>T'�é���!'</>\n"
        "<empty/>\n"
        "<ö:é ö:å=\"1\" xmlns:ö=\"urn:ö\"/>\n");
}

/* render's indent: element content laid out, mixed content and
 * xml:space="preserve" kept with everything below them, whitespace runs
 * replaced; the declaration; an indented render stable under a reparse. */
void
test_xml_render_indent(void)
{
    assert_codegen_loaded_pure_out(
        "xml_render_indent",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root>\n"
        "  <a>\n"
        "    <b>x</b>\n"
        "    <c/>\n"
        "  </a>\n"
        "  <!-- note -->\n"
        "  <p>one <b><i>two</i></b> three</p>\n"
        "  <pre xml:space=\"preserve\"><k><l/></k></pre>\n"
        "  <?go now?>\n"
        "  <t>  </t>\n"
        "  <cd><![CDATA[ ]]><z/></cd>\n"
        "</root>\n"
        "True\n"
        "<root>\n"
        "   <a><b>x</b><c/></a><!-- note --><p>one <b><i>two</i></b> "
        "three</p><pre xml:space=\"preserve\"><k><l/></k></pre><?go now?><t>  "
        "</t><cd><![CDATA[ ]]><z/></cd></root>\n"
        "<one>\n"
        "    <two/>\n"
        "</one>\n");
}

/* What no well-formed document can hold FAULTS at xml's one misuse site,
 * in the builder or (for a node built as a struct) in render. */
static void
assert_misuse_fault(const char *name, const char *msg)
{
    const char *src = velo_lang_stdlib_source("_xmlname", 8);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<_xmlname>", "fault(f\"xml: {why}\")",
                             "before\n", true, msg);
}

void
test_xml_build_faults(void)
{
    assert_misuse_fault("xml_build_comment_dashes", "xml: '--' in a comment");
    assert_misuse_fault("xml_build_comment_trailing_dash",
                        "xml: a comment ends with '-'");
    assert_misuse_fault("xml_build_pi_close",
                        "xml: '?>' in processing instruction data");
    assert_misuse_fault("xml_build_pi_reserved",
                        "xml: processing instruction target 'XmL' is reserved");
    assert_misuse_fault("xml_build_bad_name", "xml: invalid element name '1a'");
    assert_misuse_fault("xml_build_attr_unprefixed_ns",
                        "xml: attribute '{urn:x}href' has a namespace but no "
                        "prefix");
    assert_misuse_fault("xml_build_attr_prefix_no_ns",
                        "xml: attribute 'x:href' has a prefix but no "
                        "namespace: write {uri}x:href");
    assert_misuse_fault("xml_render_attr_duplicate",
                        "xml: duplicate attribute 'q:k'");
    assert_misuse_fault("xml_render_attr_duplicate_crowd",
                        "xml: duplicate attribute 'k7'");
    assert_misuse_fault("xml_build_declare_bad_prefix",
                        "xml: invalid namespace prefix 'p:q'");
    assert_misuse_fault("xml_build_declare_empty_uri",
                        "xml: prefix 'p' undeclared to an empty URI");
    assert_misuse_fault("xml_build_declare_twice",
                        "xml: duplicate attribute 'xmlns:p'");
    assert_misuse_fault("xml_render_negative_indent",
                        "xml: indent must not be negative (-1)");
    assert_misuse_fault("xml_render_struct_pi",
                        "xml: '?>' in processing instruction data");
    assert_misuse_fault("xml_render_struct_attr_name",
                        "xml: invalid attribute name 'b c'");
    assert_misuse_fault("xml_build_attr_xmlns",
                        "xml: attribute 'xmlns:p' is a namespace declaration: "
                        "use declare");
    assert_misuse_fault("xml_render_prefix_conflict",
                        "xml: prefix 'p' bound to two namespaces on <p:a>");
    assert_misuse_fault("xml_render_struct_comment", "xml: '--' in a comment");
    assert_misuse_fault("xml_render_max_depth",
                        "xml: render nested deeper than max_depth (2)");
}

/* The pull reader (tests/lang_cases/codegen/151_xml_reader.velo): every
 * kind of event, an empty element's end and the prolog's and epilog's nodes
 * included, then EndOfInput for good. */
void
test_xml_reader_events(void)
{
    assert_codegen_loaded_pure_out(
        "xml_reader_events",
        "#' head '\n"
        "?style:'a'\n"
        "<feed{urn:a} xmlns{http://www.w3.org/2000/xmlns/}='urn:a' "
        "xmlns:g{http://www.w3.org/2000/xmlns/}='urn:g' g:id{urn:g}='1'>\n"
        "T'x & y'\n"
        "<g:t{urn:g}>\n"
        "T'A'\n"
        "</g:t{urn:g}>\n"
        "C'<raw>'\n"
        "#'c'\n"
        "?p:'d'\n"
        "<e{urn:a}/>\n"
        "</e{urn:a}>\n"
        "T'\\n'\n"
        "</feed{urn:a}>\n"
        "#' tail '\n"
        "EOF\n"
        "EOF\n");
}

/* Every document parse refuses, refused by `reader` and by a `feed_reader`
 * fed 1, 2, 3, 5 and 64 bytes at a time at the same offset, line and
 * column with the same message, and answered again by the failed reader;
 * the documents cut short end the same way too. Last, a document with two
 * problems: the feed readers report the earlier one, parse (which checks
 * characters over the whole text first) the later. */
void
test_xml_reader_errors(void)
{
    assert_codegen_loaded_pure_out(
        "xml_reader_errors",
        "err 0 1:1 no root element (same) True\n"
        "err 0 1:1 content outside the root element (same) True\n"
        "err 3 1:4 end tag </b> does not match <a> (same) True\n"
        "err 3 1:4 unclosed <a> (same) True\n"
        "err 9 1:10 duplicate attribute 'b' (same) True\n"
        "err 35 1:36 duplicate attribute 'q:x' (same) True\n"
        "err 5 1:6 attribute 'b' value is not quoted (same) True\n"
        "err 6 1:7 '<' in attribute 'b' value (same) True\n"
        "err 3 1:4 undeclared entity '&bogus;' (same) True\n"
        "err 3 1:4 reference to a character XML forbids '&#0;' (same) True\n"
        "err 3 1:4 reference to a character XML forbids '&#xD800;' (same) "
        "True\n"
        "err 3 1:4 unterminated reference (same) True\n"
        "err 3 1:4 ']]>' in text (same) True\n"
        "err 12 1:13 a DTD internal subset is not processed (same) True\n"
        "err 24 1:25 a DTD internal subset is not processed (same) True\n"
        "err 4 1:5 a second root element (same) True\n"
        "err 4 1:5 content after the root element (same) True\n"
        "err 0 1:1 content outside the root element (same) True\n"
        "err 1 1:2 undeclared namespace prefix 'p' (same) True\n"
        "err 3 1:4 the prefix 'xmlns' cannot be declared (same) True\n"
        "err 3 1:4 prefix 'p' undeclared to an empty URI (same) True\n"
        "err 3 1:4 the xml prefix and namespace bind only each other (same) "
        "True\n"
        "err 1 1:2 invalid qualified name 'a:b:c' (same) True\n"
        "err 10 1:11 '--' inside a comment (same) True\n"
        "err 10 1:11 '--' inside a comment (same) True\n"
        "err 3 1:4 an XML declaration only at the start of the document (same) "
        "True\n"
        "err 0 1:1 XML version '1.1' is not supported (same) True\n"
        "err 0 1:1 encoding 'latin-1' is not supported (UTF-8 only) (same) "
        "True\n"
        "err 1 1:2 an XML declaration only at the start of the document (same) "
        "True\n"
        "err 3 1:4 a character XML forbids (same) True\n"
        "err 3 1:4 a character XML forbids (same) True\n"
        "err 0 1:1 content outside the root element (same) True\n"
        "err 8 1:9 expected whitespace before an attribute in <a> (same) True\n"
        "err 10 3:7 duplicate attribute 'b' (same) True\n"
        "err 6 1:7 end tag </a> does not match <b> (same) True\n"
        "err 12 1:13 a doctype only once, before the root element (same) True\n"
        "err 4 1:5 a doctype only once, before the root element (same) True\n"
        "err 3 1:4 markup declaration inside an element (same) True\n"
        "err 1 1:2 invalid qualified name 'p:1a' (same) True\n"
        "err 3 1:4 invalid qualified name 'xml:.lang' (same) True\n"
        "err 5 1:6 processing instruction target 'XmL' is reserved (same) "
        "True\n"
        "err 13 5:1 end tag </c> does not match <b> (same) True\n"
        "err 27 4:6 duplicate attribute 'x' (same) True\n"
        "err 3 1:4 invalid UTF-8 (same) True\n"
        "err 5 1:6 invalid UTF-8 (same) True\n"
        "err 3 1:4 a character XML forbids (same) True\n"
        "err 0 1:1 UTF-16 is not supported (UTF-8 only) (same) True\n"
        "err 768 1:769 nested deeper than max_depth (256) (same) True\n"
        "err 4 1:5 unclosed <a> (same) True\n"
        "err 3 1:4 unterminated comment (same) True\n"
        "err 3 1:4 unterminated CDATA section (same) True\n"
        "err 3 1:4 unterminated processing instruction (same) True\n"
        "err 5 1:6 unterminated attribute value (same) True\n"
        "err 19 1:20 malformed XML declaration (same) True\n"
        "err 0 1:1 malformed doctype (same) True\n"
        "ok True\n"
        "ok True\n"
        "  chunk 1: err 3 1:4 end tag </b> does not match <a> (same)\n"
        "  chunk 2: err 3 1:4 end tag </b> does not match <a> (same)\n"
        "  chunk 3: err 3 1:4 end tag </b> does not match <a> (same)\n"
        "  chunk 5: err 3 1:4 end tag </b> does not match <a> (same)\n"
        "  chunk 64: err 3 1:4 end tag </b> does not match <a> (same)\n"
        "err 107 1:108 a character XML forbids (same) False\n");
}

/* Each document fed in every chunk size from 1 byte to its length reads as
 * `reader` reads it whole (differ 0), and how many NeedInput a 1-byte feed
 * answers; max_token and max_depth while feeding, and a 256 KiB value
 * fed 1 KiB at a time (searched once, not once per chunk). */
void
test_xml_reader_chunks(void)
{
    assert_codegen_loaded_pure_out(
        "xml_reader_chunks",
        "<a{}/> </a{}> EOF need 0 | 1-byte need 5 | differ 0\n"
        "<r{}> T[x] </r{}> EOF need 0 | 1-byte need 84 | differ 0\n"
        "<r{urn:r} xmlns{http://www.w3.org/2000/xmlns/}=urn:r "
        "xmlns:p{http://www.w3.org/2000/xmlns/}=urn:p> <p:a{urn:p} "
        "p:k{urn:p}=>1 j{}='>'> T[<é😀&] </p:a{urn:p}> </r{urn:r}> EOF need 0 "
        "| 1-byte need 86 | differ 0\n"
        "<r{}> T[a]]b] C[x]]y] T[c] #[ d - e ] ?pi[da] T[ta?>f] </r{}> EOF "
        "need 0 | 1-byte need 57 | differ 0\n"
        "<r{}> T[\\n x\\n\\n] <b{}/> </b{}> T[\\n] </r{}> #[z] ?t[] EOF need 0 "
        "| 1-byte need 35 | differ 0\n"
        "<ö:r{urn:ö} xmlns:ö{http://www.w3.org/2000/xmlns/}=urn:ö> T[😀ä] "
        "<ö:s{urn:ö} ö:å{urn:ö}=ü/> </ö:s{urn:ö}> </ö:r{urn:ö}> EOF need 0 | "
        "1-byte need 56 | differ 0\n"
        "<r{}> <a{}> <b{}> <c{}/> </c{}> </b{}> </a{}> <a{}/> </a{}> </r{}> "
        "EOF need 0 | 1-byte need 30 | differ 0\n"
        "<r{}> T[x] <b{}> T[y] </b{}> err 13 1:14 end tag </c> does not match "
        "<r> | 1-byte err 13 1:14 end tag </c> does not match <r> | differ "
        "0\n");
    assert_codegen_loaded_pure_out(
        "xml_reader_limits",
        "1 err 3 1:4 token longer than max_token (16)\n"
        "3 ok\n"
        "0 err 0 1:1 token longer than max_token (16)\n"
        "0 err 0 1:1 token longer than max_token (16)\n"
        "0 err 0 1:1 token longer than max_token (16)\n"
        "1 err 3 1:4 token longer than max_token (16)\n"
        "1 err 3 1:4 token longer than max_token (16)\n"
        "0 err 0 1:1 max_token must be positive (0)\n"
        "0 err 0 1:1 max_depth must not be negative (-1)\n"
        "2 err 6 1:7 nested deeper than max_depth (2)\n"
        "0 err 0 1:1 no root element\n"
        "3 ok\n"
        "4 ok\n"
        "a | b | err 6 nested deeper than max_depth (2) | err 6 nested deeper "
        "than max_depth (2) | err 6 nested deeper than max_depth (2) | err 6 "
        "nested deeper than max_depth (2) 0\n");
}

/* feed on a finished reader or on one over a whole text FAULTS at xml's
 * one misuse site. */
void
test_xml_reader_faults(void)
{
    assert_misuse_fault("xml_reader_feed_after_finish",
                        "xml: feed after finish");
    assert_misuse_fault("xml_reader_feed_whole_text",
                        "xml: feed on a reader over a whole text (use "
                        "feed_reader)");
}

/* The streaming writer (tests/lang_cases/codegen/156_xml_writer.velo):
 * every document of the X0-X3 corpus written whole by `node` is render's
 * text and a newline, and replayed through start/declare/attr/text/end it
 * parses back to the same tree; every character class escaped (U+FFFD for
 * what XML cannot carry); the declarations the writer adds; `indent`. */
void
test_xml_writer_documents(void)
{
    assert_codegen_loaded_pure_out("xml_writer_roundtrip",
                                   "node True replay True 5\n"
                                   "node True replay True 9\n"
                                   "node True replay True 27\n"
                                   "node True replay True 29\n"
                                   "node True replay True 5\n"
                                   "node True replay True 76\n"
                                   "node True replay True 19\n"
                                   "node True replay True 34\n"
                                   "node True replay True 15\n"
                                   "node True replay True 34\n"
                                   "node True replay True 19\n"
                                   "node True replay True 80\n"
                                   "node True replay True 234\n"
                                   "node True replay True 62\n"
                                   "node True replay True 70\n"
                                   "node True replay True 23785\n"
                                   "node True replay True 65238\n"
                                   "node True replay True 1790\n"
                                   "node True replay True 470\n");
    assert_codegen_loaded_pure_out(
        "xml_writer_escaping",
        "<r v=\"&lt;&amp;>&quot;' &#9;&#10;&#13;]]> � � � é😀 �!\"><t>&lt;&a"
        "mp;&gt;\"' \\t\n"
        "&#13;]]&gt; � � � é😀 �!</t><![CDATA[a]]]]><![CDATA[>b<&]]><!-- <&>"
        " --><?p <&>?>&lt;script&gt;&amp;amp;&lt;/script&gt;</r>\n"
        "True True\n"
        "True\n");
    assert_codegen_loaded_pure_out(
        "xml_writer_namespaces",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<feed xmlns=\"http://www.w3.org/2005/Atom\" xmlns:xl=\"http://www."
        "w3.org/1999/xlink\" xml:lang=\"fi\"><entry xl:href=\"#a\" xmlns:x="
        "\"urn:x\" x:k=\"1\"><x:inner xmlns:x=\"urn:y\" x:k=\"2\"/><plain x"
        "mlns=\"\" xmlns:y=\"urn:y\" y:k=\"3\"><y:z/></plain></entry><p:a x"
        "mlns:p=\"urn:p\"/></feed>\n");
    assert_codegen_loaded_pure_out(
        "xml_writer_indent",
        "<!-- head --><doc><list><item>one</item><item/><!-- c --></list><p"
        ">mixed <b><i/></b> tail</p><pre xml:space=\"preserve\"><x><y/></x>"
        "</pre><built><a>t</a><b><c/></b></built></doc><?end?>\n"
        "<!-- head -->\n"
        "<doc>\n"
        "  <list>\n"
        "    <item>one</item>\n"
        "    <item/>\n"
        "    <!-- c -->\n"
        "  </list>\n"
        "  <p>mixed <b><i/></b> tail</p>\n"
        "  <pre xml:space=\"preserve\"><x><y/></x></pre>\n"
        "  <built>\n"
        "    <a>t</a>\n"
        "    <b>\n"
        "      <c/>\n"
        "    </b>\n"
        "  </built>\n"
        "</doc>\n"
        "<?end?>\n"
        "<!-- head -->\n"
        "<doc>\n"
        "    <list>\n"
        "        <item>one</item>\n"
        "        <item/>\n"
        "        <!-- c -->\n"
        "    </list>\n"
        "    <p>mixed <b><i/></b> tail</p>\n"
        "    <pre xml:space=\"preserve\"><x><y/></x></pre>\n"
        "    <built>\n"
        "        <a>t</a>\n"
        "        <b>\n"
        "            <c/>\n"
        "        </b>\n"
        "    </built>\n"
        "</doc>\n"
        "<?end?>\n"
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<one>\n"
        "   <two>\n"
        "      <three/>\n"
        "   </two>\n"
        "</one>\n"
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<one>\n"
        "   <two>\n"
        "      <three/>\n"
        "   </two>\n"
        "</one>\n");
}

/* What would make the writer's output not a namespace-well-formed document
 * FAULTS at xml's one misuse site, render's prefix rule included. */
void
test_xml_writer_faults(void)
{
    assert_misuse_fault("xml_writer_end_unopened",
                        "xml: end with no element open");
    assert_misuse_fault("xml_writer_second_root",
                        "xml: a second root element <b>");
    assert_misuse_fault("xml_writer_second_root_node",
                        "xml: a second root element <b>");
    assert_misuse_fault("xml_writer_text_before_root",
                        "xml: text outside the root element");
    assert_misuse_fault("xml_writer_text_after_root",
                        "xml: text outside the root element");
    assert_misuse_fault("xml_writer_attr_after_text",
                        "xml: attribute 'k' after the content of <a>");
    assert_misuse_fault("xml_writer_attr_after_child",
                        "xml: attribute 'k' after the content of <a>");
    assert_misuse_fault("xml_writer_attr_outside",
                        "xml: attribute 'k' outside an element");
    assert_misuse_fault("xml_writer_attr_duplicate",
                        "xml: duplicate attribute 'q:k'");
    assert_misuse_fault("xml_writer_declare_after_attr",
                        "xml: namespace declaration after an attribute");
    assert_misuse_fault("xml_writer_declare_own_prefix",
                        "xml: the default namespace bound twice on <a>");
    assert_misuse_fault("xml_writer_attr_rebinds_prefix",
                        "xml: prefix 'x' bound to two namespaces on <x:b>");
    assert_misuse_fault("xml_render_attr_rebinds_prefix",
                        "xml: prefix 'x' bound to two namespaces on <x:b>");
    assert_misuse_fault("xml_writer_attr_rebinds_used_prefix",
                        "xml: prefix 'p' bound to two namespaces on <c>");
    assert_misuse_fault("xml_writer_attr_moves_used_prefix",
                        "xml: prefix 'p' bound to two namespaces on <c>");
    assert_misuse_fault("xml_render_attr_rebinds_used_prefix",
                        "xml: prefix 'p' bound to two namespaces on <c>");
    assert_misuse_fault("xml_writer_close_open", "xml: close with <a> open");
    assert_misuse_fault("xml_writer_close_no_root",
                        "xml: close with no root element");
    assert_misuse_fault("xml_writer_after_close", "xml: node after close");
    assert_misuse_fault("xml_writer_bad_name",
                        "xml: invalid element name '{urn:x}a b'");
    assert_misuse_fault("xml_writer_prefix_no_ns",
                        "xml: element 'p:a' has a prefix but no "
                        "namespace: write {uri}p:a");
    assert_misuse_fault("xml_writer_max_depth",
                        "xml: nested deeper than max_depth (2)");
    assert_misuse_fault("xml_writer_node_max_depth",
                        "xml: render nested deeper than max_depth (2)");
    assert_misuse_fault("xml_writer_negative_indent",
                        "xml: indent must not be negative (-2)");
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
    RUN_TEST(test_xml_parse_tree);
    RUN_TEST(test_xml_parse_errors);
    RUN_TEST(test_xml_parse_options);
    RUN_TEST(test_xml_hostile);
    RUN_TEST(test_xml_queries);
    RUN_TEST(test_xml_paths);
    RUN_TEST(test_xml_path_malformed_faults);
    RUN_TEST(test_xml_render_roundtrip);
    RUN_TEST(test_xml_render_built);
    RUN_TEST(test_xml_render_indent);
    RUN_TEST(test_xml_build_faults);
    RUN_TEST(test_xml_reader_events);
    RUN_TEST(test_xml_reader_errors);
    RUN_TEST(test_xml_reader_chunks);
    RUN_TEST(test_xml_reader_faults);
    RUN_TEST(test_xml_writer_documents);
    RUN_TEST(test_xml_writer_faults);
#endif
    return UNITY_END();
}
