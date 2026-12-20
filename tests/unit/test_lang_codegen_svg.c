/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_svg.c
 * @brief The `svg` stdlib module (gitea #1923, #1924, #1925: svg S1, S2,
 * S3): both backends render the ABSOLUTE SVG text below
 * (tests/lang_cases/codegen/163_svg.velo, 164_svg_defs.velo and
 * 165_svg_html.velo spell each case), and every fault of the builder and of the
 * render's re-checks lands at svg's own site with its message.
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every S1 shape with its geometry in the spec order; a group
 * nests, an empty one is `<g/>`. */
void
test_svg_shapes(void)
{
    assert_codegen_loaded_pure_out(
        "svg_shapes",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 5"
        "0\" width=\"100\" height=\"50\" role=\"img\"><rect x=\"1\" y="
        "\"2\" width=\"30\" height=\"40\"/><rect x=\"1\" y=\"2\" width"
        "=\"30\" height=\"40\" rx=\"3\" ry=\"4.5\"/><circle cx=\"5\" c"
        "y=\"6\" r=\"7\"/><ellipse cx=\"5\" cy=\"6\" rx=\"7\" ry=\"8\""
        "/><line x1=\"0\" y1=\"0\" x2=\"100\" y2=\"50\"/><polyline poi"
        "nts=\"0,0 10,5.5 20,0\"/><polygon points=\"0,0 10,10 0,10\"/>"
        "<g><g><circle cx=\"1\" cy=\"1\" r=\"0\"/></g><text x=\"1\" y="
        "\"2\">hi</text></g><g/></svg>\n");
}

/* The presentation attributes in one fixed order whatever the
 * call order (section 4.2): two nodes built in opposite orders render the
 * same bytes. */
void
test_svg_attrs_order(void)
{
    assert_codegen_loaded_pure_out(
        "svg_attrs_order",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10"
        "\" width=\"10\" height=\"10\" role=\"img\"><rect id=\"r1\" cl"
        "ass=\"b a\" x=\"0\" y=\"0\" width=\"1\" height=\"1\" fill=\"#"
        "ff8000\" fill-opacity=\"0.75\" stroke=\"#000000\" stroke-widt"
        "h=\"1.5\" stroke-opacity=\"0.25\" stroke-linecap=\"square\" s"
        "troke-linejoin=\"bevel\" stroke-dasharray=\"2 1\" opacity=\"0"
        ".5\" transform=\"translate(1 2)\"/></svg>\n"
        "True\n");
}

/* A colour as #rrggbb with its alpha in the matching opacity,
 * multiplied into an explicit one; `none`; `currentColor`. */
void
test_svg_paint(void)
{
    assert_codegen_loaded_pure_out(
        "svg_paint",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10"
        "\" width=\"10\" height=\"10\" role=\"img\"><circle cx=\"1\" c"
        "y=\"1\" r=\"1\" fill=\"#123456\"/><circle cx=\"1\" cy=\"1\" r"
        "=\"1\" fill=\"#ff0000\" fill-opacity=\"0.2\" stroke=\"none\"/"
        "><circle cx=\"1\" cy=\"1\" r=\"1\" fill=\"#0000ff\" fill-opac"
        "ity=\"0.2\" stroke=\"currentColor\" stroke-opacity=\"0\"/><ci"
        "rcle cx=\"1\" cy=\"1\" r=\"1\" stroke=\"#00ff00\" stroke-opac"
        "ity=\"0.53\"/></svg>\n");
}

/* Every transform function, in the order appended; rotate's
 * centre only when it is not the origin. */
void
test_svg_transforms(void)
{
    assert_codegen_loaded_pure_out(
        "svg_transforms",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10"
        "\" width=\"10\" height=\"10\" role=\"img\"><g transform=\"tra"
        "nslate(10 20) translate(3 0) scale(2) scale(2 0.5)\"/><g tran"
        "sform=\"rotate(45) rotate(-90 12 160) rotate(30 0 5)\"/><g tr"
        "ansform=\"skewX(10) skewY(-10) matrix(1 0 0 1 0.5 -0.5)\"/></"
        "svg>\n");
}

/* DEC-SVG-3: fixed decimals, half away from zero by the module
 * (0.125 is 0.13 where the C library's %.2f says 0.12), no exponent, never
 * -0, up to just below 1e12; precision 0 and 6. */
void
test_svg_numbers(void)
{
    assert_codegen_loaded_pure_out(
        "svg_numbers",
        "points=\"0.13,0 -0.13,0 0.5,0 2,0 0,0 0,0 0.01,0 0.33,0 0.3,0"
        " 0,0 100,0 -100,0\"\n"
        "points=\"999999999999.99,0 -999999999999.99,0 123456789.13,0\""
        "\n"
        "points=\"1,0 -1,0 1,0 3,0 0,0\"\n"
        "points=\"0.000001,0 0.333333,0 12345678.123456,0 0.1,0\"\n");
}

/* Text and attribute values escaped by xml, a control character as
 * U+FFFD (DEC-XML-9), nested tspans, anchor and baseline, a node title. */
void
test_svg_text(void)
{
    assert_codegen_loaded_pure_out(
        "svg_text",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10"
        "\" width=\"10\" height=\"10\" role=\"img\" aria-label=\"a &lt"
        ";b> &amp; &quot;c&quot; 'd'\xef"
        "\xbf"
        "\xbd"
        "\"><title>a &lt;b&gt; &amp; \"c\" 'd'\xef"
        "\xbf"
        "\xbd"
        "</title><text class=\"t\" x=\"1\" y=\"2\" text-anchor=\"middl"
        "e\" dominant-baseline=\"central\">x &lt; y &amp; z &gt; w \"q"
        "\"\xef"
        "\xbf"
        "\xbd"
        "<tspan dy=\"1.5\">sub<tspan dx=\"-2\">&lt;deeper&gt;</tspan><"
        "/tspan></text><text x=\"0\" y=\"0\" text-anchor=\"end\"><tspa"
        "n dx=\"1\" dy=\"1\"/></text><rect x=\"0\" y=\"0\" width=\"1\""
        " height=\"1\"><title>tip &amp; &lt;tool&gt;</title></rect></s"
        "vg>\n");
}

/* The root: id, class, viewBox, size, role and aria-label;
 * title, desc and the stylesheet first; decorative writes aria-hidden;
 * indent and the declaration. */
void
test_svg_document(void)
{
    assert_codegen_loaded_pure_out(
        "svg_document",
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" id=\"chart1\" class"
        "=\"velo-chart wide\" viewBox=\"-10 0 340 170\" width=\"320\" "
        "height=\"160.5\" role=\"img\" aria-label=\"Load\">\n"
        "  <title>Load</title>\n"
        "  <desc>CPU per hour</desc>\n"
        "  <style>.bar&gt;rect{color:var(--chart-1)}</style>\n"
        "  <rect x=\"1\" y=\"1\" width=\"2\" height=\"2\"/>\n"
        "</svg>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 16 16"
        "\" width=\"16\" height=\"16\" aria-hidden=\"true\"><title>a t"
        "ooltip only</title><circle cx=\"8\" cy=\"8\" r=\"8\"/></svg>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 0 0\""
        " width=\"0\" height=\"0\" role=\"img\"/>\n");
}

/* What render writes parses back with xml.parse into the same
 * names, attributes and text, and renders back to the same bytes. */
void
test_svg_round_trip(void)
{
    assert_codegen_loaded_pure_out(
        "svg_round_trip",
        "svg http://www.w3.org/2000/svg\n"
        "T & <t>\n"
        "svg [xmlns=http://www.w3.org/2000/svg viewBox=0 0 20 10 width"
        "=20 height=10 role=img aria-label=T & <t>] T & <t>a < b& c\n"
        "title [] T & <t>\n"
        "g [] a < b& c\n"
        "rect [class=a x=0.5 y=1 width=2 height=3 fill=#010203] \n"
        "text [x=1 y=9] a < b& c\n"
        "tspan [dx=1] & c\n"
        "True\n");
}

/* S2: every path verb, absolute and relative, in chart's canonical
 * text; an empty path draws nothing. */
void
test_svg_path_data(void)
{
    assert_codegen_loaded_pure_out(
        "svg_path_data",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 2"
        "0\" width=\"100\" height=\"20\" role=\"img\"><path class=\"li"
        "ne\" d=\"M2.5,17.5 L97.5,2.5 l-1,0.13 C1,2 3,4 5,6 c0.5,0.5 1"
        ",1 1.5,-1.5 Q1,1 2,0 q1,-1 2,0 A5,5 0 0,1 5,5 a3,2 30 1,0 -4,"
        "0 Z m10,0 l0,10 Z\"/><path d=\"\"/></svg>\n");
}

/* Linear and radial gradients in one <defs>, a stop's alpha as
 * stop-opacity, a Ref paint as url(#id), user-space units written. */
void
test_svg_gradients(void)
{
    assert_codegen_loaded_pure_out(
        "svg_gradients",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 100 5"
        "0\" width=\"100\" height=\"50\" role=\"img\" aria-label=\"G\""
        ">\n"
        "  <title>G</title>\n"
        "  <defs>\n"
        "    <linearGradient id=\"fade\" x1=\"0\" y1=\"0\" x2=\"1\" y2"
        "=\"0\">\n"
        "      <stop offset=\"0\" stop-color=\"#4e79a7\"/>\n"
        "      <stop offset=\"1\" stop-color=\"#4e79a7\" stop-opacity="
        "\"0\"/>\n"
        "    </linearGradient>\n"
        "    <radialGradient id=\"glow\" cx=\"50\" cy=\"25\" r=\"20\" "
        "fx=\"45\" fy=\"20\" gradientUnits=\"userSpaceOnUse\">\n"
        "      <stop offset=\"0.25\" stop-color=\"#ffffff\"/>\n"
        "      <stop offset=\"1\" stop-color=\"#000000\" stop-opacity="
        "\"0.5\"/>\n"
        "    </radialGradient>\n"
        "  </defs>\n"
        "  <rect x=\"0\" y=\"0\" width=\"100\" height=\"50\" fill=\"ur"
        "l(#fade)\"/>\n"
        "  <circle id=\"dot\" cx=\"50\" cy=\"25\" r=\"20\" fill=\"url("
        "#glow)\" stroke=\"url(#fade)\"/>\n"
        "</svg>\n");
}

/* A clip path of shapes and text, a node clipped by it, use of a
 * node and of a clip path's child. */
void
test_svg_clip_use(void)
{
    assert_codegen_loaded_pure_out(
        "svg_clip_use",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 40 40"
        "\" width=\"40\" height=\"40\" role=\"img\"><defs><clipPath id"
        "=\"window\"><rect id=\"pane\" x=\"0\" y=\"0\" width=\"20\" he"
        "ight=\"20\"/><text x=\"1\" y=\"30\">clip</text></clipPath></d"
        "efs><g><circle id=\"ball\" cx=\"10\" cy=\"10\" r=\"15\" clip-"
        "path=\"url(#window)\"/></g><use href=\"#ball\" x=\"20\"/><use"
        " href=\"#ball\" y=\"-2.5\"/><use href=\"#pane\"/></svg>\n");
}

/* id_prefix before every id and every reference written. */
void
test_svg_id_prefix(void)
{
    assert_codegen_loaded_pure_out(
        "svg_id_prefix",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" id=\"chart2-root\" "
        "viewBox=\"0 0 10 10\" width=\"10\" height=\"10\" role=\"img\""
        "><defs><linearGradient id=\"chart2-g\" x1=\"0\" y1=\"0\" x2=\""
        "0\" y2=\"1\"><stop offset=\"0\" stop-color=\"#000000\"/><stop"
        " offset=\"1\" stop-color=\"#ffffff\"/></linearGradient><radia"
        "lGradient id=\"chart2-h\" cx=\"5\" cy=\"5\" r=\"5\" fx=\"5\" "
        "fy=\"5\"/><clipPath id=\"chart2-c\"><circle cx=\"5\" cy=\"5\""
        " r=\"5\"/></clipPath></defs><rect id=\"chart2-box\" x=\"0\" y"
        "=\"0\" width=\"10\" height=\"10\" fill=\"url(#chart2-g)\" str"
        "oke=\"url(#chart2-h)\" clip-path=\"url(#chart2-c)\"/><use hre"
        "f=\"#chart2-box\"/></svg>\n");
}

/* Defs, a path and a use parse back with xml.parse and render
 * back to the same bytes. */
void
test_svg_round_trip_defs(void)
{
    assert_codegen_loaded_pure_out(
        "svg_round_trip_defs",
        "svg [xmlns=http://www.w3.org/2000/svg viewBox=0 0 10 10 width"
        "=10 height=10 role=img]\n"
        "defs []\n"
        "linearGradient [id=g x1=0 y1=0 x2=1 y2=1]\n"
        "stop [offset=0.5 stop-color=#112233]\n"
        "path [id=arc d=M0,0 A1,1 0 1,1 2,2 fill=url(#g)]\n"
        "use [href=#arc x=1 y=1]\n"
        "True\n");
}

/* One document on both routes: render (xml) and html.render of to_html,
 * the inline route into a page (gitea #1925, svg S3). */
void
test_svg_to_html(void)
{
    assert_codegen_loaded_pure_out(
        "svg_to_html",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" id=\"c1\" class=\"ve"
        "lo-chart\" viewBox=\"0 0 100 50\" width=\"100\" height=\"50\" "
        "role=\"img\" aria-label=\"CPU &lt;%> &amp; &quot;io&quot;\"><t"
        "itle>CPU &lt;%&gt; &amp; \"io\"</title><desc>d&lt;&amp;&gt;</d"
        "esc><style>.bar&gt;rect{color:var(--chart-1)}</style><defs><li"
        "nearGradient id=\"fade\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"0\"><"
        "stop offset=\"0\" stop-color=\"#4e79a7\"/></linearGradient></d"
        "efs><rect id=\"box\" x=\"0\" y=\"0\" width=\"100\" height=\"50"
        "\" fill=\"url(#fade)\"/><text x=\"1\" y=\"30\">a &lt; b &amp; "
        "c</text><use href=\"#box\" x=\"5\"/></svg>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" id=\"c1\" class=\"ve"
        "lo-chart\" viewBox=\"0 0 100 50\" width=\"100\" height=\"50\" "
        "role=\"img\" aria-label=\"CPU &lt;%&gt; &amp; &quot;io&quot;\""
        "><title>CPU &lt;%&gt; &amp; \"io\"</title><desc>d&lt;&amp;&gt;"
        "</desc><style>.bar&gt;rect{color:var(--chart-1)}</style><defs>"
        "<linearGradient id=\"fade\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"0"
        "\"><stop offset=\"0\" stop-color=\"#4e79a7\"></stop></linearGr"
        "adient></defs><rect id=\"box\" x=\"0\" y=\"0\" width=\"100\" h"
        "eight=\"50\" fill=\"url(#fade)\"></rect><text x=\"1\" y=\"30\""
        ">a &lt; b &amp; c</text><use href=\"#box\" x=\"5\"></use></svg"
        ">\n");
}

/* to_html is an element a page adds; two documents keep their ids apart
 * with id_prefix. */
void
test_svg_to_html_page(void)
{
    assert_codegen_loaded_pure_out(
        "svg_to_html_page",
        "<body><svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 "
        "10 10\" width=\"10\" height=\"10\" role=\"img\" aria-label=\"a"
        "\"><title>a</title><g><circle id=\"one-dot\" cx=\"5\" cy=\"5\""
        " r=\"4\"></circle></g><use href=\"#one-dot\"></use></svg><svg "
        "xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 10 10\" wid"
        "th=\"10\" height=\"10\" aria-hidden=\"true\"><rect id=\"two-do"
        "t\" x=\"0\" y=\"0\" width=\"1\" height=\"1\"></rect></svg></bo"
        "dy>\n");
}

/* chars(s) is a run of text after a tspan, escaped on both routes
 * (DEC-SVG-10). */
void
test_svg_chars(void)
{
    assert_codegen_loaded_pure_out(
        "svg_chars",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 20 10"
        "\" width=\"20\" height=\"10\" role=\"img\"><text x=\"1\" y=\"8"
        "\">a<tspan>b</tspan> &lt;c&gt;</text></svg>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 20 10"
        "\" width=\"20\" height=\"10\" role=\"img\"><text x=\"1\" y=\"8"
        "\">a<tspan>b</tspan> &lt;c&gt;</text></svg>\n");
}

/* A fault at svg's own site, with its message. A case prints "built" (or
 * "before") once it is past what the builder accepts, so the expected output
 * before the fault is that line. */
static void
assert_svg_fault(const char *name, const char *needle, const char *before,
                 const char *msg)
{
    const char *src = velo_lang_stdlib_source("svg", 3);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<svg>", needle, before, true, msg);
}

void
test_svg_nan_faults(void)
{
    assert_svg_fault("svg_nan_faults", "fault(f\"svg: {what} {x} is not finite",
                     "built\n", "svg: the number nan is not finite");
}

void
test_svg_huge_faults(void)
{
    assert_svg_fault("svg_huge_faults", "fault(f\"svg: the number {x} is 1e12",
                     "True\nbuilt\n",
                     "svg: the number -1e+21 is 1e12 or more in magnitude");
}

void
test_svg_inf_faults(void)
{
    assert_svg_fault("svg_inf_faults", "fault(f\"svg: {what} {x} is not finite",
                     "built\n", "svg: stroke-width inf is not finite");
}

void
test_svg_negative_faults(void)
{
    assert_svg_fault("svg_negative_faults",
                     "fault(f\"svg: {what} {x} is negative", "built\n",
                     "svg: width -1 is negative");
}

void
test_svg_opacity_faults(void)
{
    assert_svg_fault("svg_opacity_faults",
                     "fault(f\"svg: {what} {a} is outside 0..1", "built\n",
                     "svg: stroke-opacity 1.5 is outside 0..1");
}

void
test_svg_class_faults(void)
{
    assert_svg_fault("svg_class_faults", "fault(f\"svg: invalid class",
                     "built\n", "svg: invalid class 'a b'");
}

void
test_svg_id_faults(void)
{
    assert_svg_fault("svg_id_faults", "fault(f\"svg: invalid id '", "built\n",
                     "svg: invalid id 'x\" onload=\"alert(1)'");
}

void
test_svg_child_faults(void)
{
    assert_svg_fault("svg_child_faults",
                     "fault(f\"svg: <{tag}> cannot sit in <{parent}>",
                     "built\n", "svg: <tspan> cannot sit in <g>");
}

void
test_svg_leaf_child_faults(void)
{
    assert_svg_fault("svg_leaf_child_faults",
                     "fault(f\"svg: <{tag}> cannot sit in <{parent}>",
                     "built\n", "svg: <circle> cannot sit in <rect>");
}

void
test_svg_run_faults(void)
{
    assert_svg_fault(
        "svg_run_faults", "fault(f\"svg: a text run cannot sit", "built\n",
        "svg: a text run cannot sit in <g>, only in <text> or <tspan>");
}

void
test_svg_run_attr_faults(void)
{
    assert_svg_fault("svg_run_attr_faults", "fault(\"svg: a text run carries",
                     "built\n",
                     "svg: a text run carries no attributes or children");
}

void
test_svg_precision_faults(void)
{
    assert_svg_fault("svg_precision_faults", "fault(f\"svg: precision",
                     "built\n", "svg: precision 7 is outside 0..6");
}

void
test_svg_render_checks_class(void)
{
    assert_svg_fault("svg_render_checks_class", "fault(f\"svg: invalid class",
                     "before\n", "svg: invalid class 'a\"b'");
}

void
test_svg_render_checks_id(void)
{
    assert_svg_fault("svg_render_checks_id", "fault(f\"svg: invalid id '",
                     "before\n", "svg: invalid id 'a b'");
}

void
test_svg_render_checks_child(void)
{
    assert_svg_fault("svg_render_checks_child",
                     "fault(f\"svg: <{tag}> cannot sit in <{parent}>",
                     "before\n", "svg: <tspan> cannot sit in <svg>");
}

void
test_svg_render_checks_opacity(void)
{
    assert_svg_fault("svg_render_checks_opacity",
                     "fault(f\"svg: {what} {a} is outside 0..1", "before\n",
                     "svg: fill-opacity -0.5 is outside 0..1");
}

void
test_svg_render_checks_length(void)
{
    assert_svg_fault("svg_render_checks_length",
                     "fault(f\"svg: {what} {x} is negative", "before\n",
                     "svg: r -2 is negative");
}

void
test_svg_render_checks_precision(void)
{
    assert_svg_fault("svg_render_checks_precision", "fault(f\"svg: precision",
                     "before\n", "svg: precision -1 is outside 0..6");
}

void
test_svg_render_checks_dash(void)
{
    assert_svg_fault("svg_render_checks_dash",
                     "fault(f\"svg: {what} {x} is negative", "before\n",
                     "svg: stroke-dasharray -1 is negative");
}

void
test_svg_render_checks_nested_child(void)
{
    assert_svg_fault("svg_render_checks_nested_child",
                     "fault(f\"svg: <{tag}> cannot sit in <{parent}>",
                     "before\n", "svg: <tspan> cannot sit in <g>");
}

void
test_svg_render_checks_rx(void)
{
    assert_svg_fault("svg_render_checks_rx",
                     "fault(f\"svg: {what} {x} is negative", "before\n",
                     "svg: rx -3 is negative");
}

void
test_svg_render_checks_stroke_width(void)
{
    assert_svg_fault("svg_render_checks_stroke_width",
                     "fault(f\"svg: {what} {x} is negative", "before\n",
                     "svg: stroke-width -2 is negative");
}

void
test_svg_render_checks_opacity_field(void)
{
    assert_svg_fault("svg_render_checks_opacity_field",
                     "fault(f\"svg: {what} {a} is outside 0..1", "before\n",
                     "svg: opacity 2 is outside 0..1");
}

void
test_svg_render_checks_view_box(void)
{
    assert_svg_fault("svg_render_checks_view_box",
                     "fault(f\"svg: {what} {x} is negative", "before\n",
                     "svg: viewBox height -1 is negative");
}

void
test_svg_document_size_faults(void)
{
    assert_svg_fault("svg_document_size_faults",
                     "fault(f\"svg: {what} {x} is negative", "built\n",
                     "svg: height -5 is negative");
}

void
test_svg_dash_faults(void)
{
    assert_svg_fault("svg_dash_faults", "fault(f\"svg: {what} {x} is negative",
                     "built\n", "svg: stroke-dasharray -0.5 is negative");
}

void
test_svg_run_child_faults(void)
{
    assert_svg_fault("svg_run_child_faults",
                     "fault(\"svg: a text run holds no children", "built\n",
                     "svg: a text run holds no children");
}

void
test_svg_duplicate_id_faults(void)
{
    assert_svg_fault("svg_duplicate_id_faults", "fault(f\"svg: duplicate id",
                     "True\nbuilt\n", "svg: duplicate id 'x'");
}

void
test_svg_dangling_ref_faults(void)
{
    assert_svg_fault("svg_dangling_ref_faults",
                     "fault(f\"svg: no {what} has id", "built\n",
                     "svg: no gradient has id 'box'");
}

void
test_svg_dangling_clip_faults(void)
{
    assert_svg_fault("svg_dangling_clip_faults",
                     "fault(f\"svg: no {what} has id", "built\n",
                     "svg: no clip path has id 'g'");
}

void
test_svg_dangling_use_faults(void)
{
    assert_svg_fault("svg_dangling_use_faults",
                     "fault(f\"svg: no {what} has id", "built\n",
                     "svg: no drawn element has id 'ghost'");
}

void
test_svg_path_start_faults(void)
{
    assert_svg_fault("svg_path_start_faults",
                     "fault(\"svg: path data must start with a move", "built\n",
                     "svg: path data must start with a move");
}

void
test_svg_render_checks_path_start(void)
{
    assert_svg_fault("svg_render_checks_path_start",
                     "fault(f\"svg: path data starts with", "before\n",
                     "svg: path data starts with 'L', not a move");
}

void
test_svg_arc_radius_faults(void)
{
    assert_svg_fault("svg_arc_radius_faults",
                     "fault(f\"svg: {what} {x} is negative", "built\n",
                     "svg: ry -1 is negative");
}

void
test_svg_clip_group_faults(void)
{
    assert_svg_fault("svg_clip_group_faults",
                     "fault(f\"svg: <{tag}> cannot sit in <clipPath>",
                     "before\n", "svg: <g> cannot sit in <clipPath>");
}

void
test_svg_stop_offset_faults(void)
{
    assert_svg_fault("svg_stop_offset_faults",
                     "fault(f\"svg: {what} {a} is outside 0..1", "before\n",
                     "svg: offset 1.5 is outside 0..1");
}

void
test_svg_id_prefix_faults(void)
{
    assert_svg_fault("svg_id_prefix_faults", "fault(f\"svg: invalid id prefix",
                     "before\n", "svg: invalid id prefix '9x'");
}

void
test_svg_ref_id_faults(void)
{
    assert_svg_fault("svg_ref_id_faults", "fault(f\"svg: invalid id '",
                     "built\n", "svg: invalid id 'x) url(javascript:alert(1)'");
}

void
test_svg_render_checks_arc(void)
{
    assert_svg_fault("svg_render_checks_arc",
                     "fault(f\"svg: {what} {x} is negative", "before\n",
                     "svg: rx -2 is negative");
}

void
test_svg_render_checks_radial(void)
{
    assert_svg_fault("svg_render_checks_radial",
                     "fault(f\"svg: {what} {x} is negative", "before\n",
                     "svg: r -1 is negative");
}

void
test_svg_use_kind_faults(void)
{
    assert_svg_fault("svg_use_kind_faults", "fault(f\"svg: no {what} has id",
                     "before\n", "svg: no drawn element has id 'g'");
}

void
test_svg_clip_use_kind_faults(void)
{
    assert_svg_fault("svg_clip_use_kind_faults",
                     "fault(f\"svg: no {what} has id", "before\n",
                     "svg: no shape or text has id 'grp'");
}

void
test_svg_use_cycle_faults(void)
{
    assert_svg_fault("svg_use_cycle_faults", "fault(f\"svg: <use> of",
                     "before\n", "svg: <use> of 'grp' is inside it");
}

void
test_svg_use_sibling_cycle_faults(void)
{
    assert_svg_fault("svg_use_sibling_cycle_faults", "fault(\"svg: <use> cycle",
                     "before\n", "svg: <use> cycle g1 -> g2 -> g1");
}

void
test_svg_use_chain_renders(void)
{
    assert_codegen_loaded_pure_out("svg_use_chain_renders", "3\n");
}

void
test_svg_render_checks_ref(void)
{
    assert_svg_fault("svg_render_checks_ref", "fault(f\"svg: invalid id '",
                     "before\n",
                     "svg: invalid id 'x) url(javascript:alert(1)'");
}

void
test_svg_render_checks_clip(void)
{
    assert_svg_fault("svg_render_checks_clip", "fault(f\"svg: invalid id '",
                     "before\n", "svg: invalid id 'a\" onload=\"x'");
}

void
test_svg_render_checks_use(void)
{
    assert_svg_fault("svg_render_checks_use", "fault(f\"svg: invalid id '",
                     "before\n", "svg: invalid id 'a b'");
}

void
test_svg_def_duplicate_faults(void)
{
    assert_svg_fault("svg_def_duplicate_faults", "fault(f\"svg: duplicate id",
                     "before\n", "svg: duplicate id 'x'");
}

void
test_svg_render_checks_gradient_id(void)
{
    assert_svg_fault("svg_render_checks_gradient_id",
                     "fault(f\"svg: invalid id '", "before\n",
                     "svg: invalid id 'g\"/><script>'");
}

void
test_svg_path_ctor_faults(void)
{
    assert_svg_fault("svg_path_ctor_faults", "fault(\"svg: path(d)", "built\n",
                     "svg: path(d): path data does not start with a move");
}

void
test_svg_clip_use_of_use_faults(void)
{
    assert_svg_fault("svg_clip_use_of_use_faults",
                     "fault(f\"svg: no {what} has id", "before\n",
                     "svg: no shape or text has id 'u'");
}

void
test_svg_use_root_faults(void)
{
    assert_svg_fault("svg_use_root_faults", "fault(f\"svg: no {what} has id",
                     "before\n", "svg: no drawn element has id 'doc'");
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
    RUN_TEST(test_svg_shapes);
    RUN_TEST(test_svg_attrs_order);
    RUN_TEST(test_svg_paint);
    RUN_TEST(test_svg_transforms);
    RUN_TEST(test_svg_numbers);
    RUN_TEST(test_svg_text);
    RUN_TEST(test_svg_document);
    RUN_TEST(test_svg_round_trip);
    RUN_TEST(test_svg_path_data);
    RUN_TEST(test_svg_gradients);
    RUN_TEST(test_svg_clip_use);
    RUN_TEST(test_svg_id_prefix);
    RUN_TEST(test_svg_round_trip_defs);
    RUN_TEST(test_svg_to_html);
    RUN_TEST(test_svg_to_html_page);
    RUN_TEST(test_svg_chars);
    RUN_TEST(test_svg_nan_faults);
    RUN_TEST(test_svg_huge_faults);
    RUN_TEST(test_svg_inf_faults);
    RUN_TEST(test_svg_negative_faults);
    RUN_TEST(test_svg_opacity_faults);
    RUN_TEST(test_svg_class_faults);
    RUN_TEST(test_svg_id_faults);
    RUN_TEST(test_svg_child_faults);
    RUN_TEST(test_svg_leaf_child_faults);
    RUN_TEST(test_svg_run_faults);
    RUN_TEST(test_svg_run_attr_faults);
    RUN_TEST(test_svg_precision_faults);
    RUN_TEST(test_svg_render_checks_class);
    RUN_TEST(test_svg_render_checks_id);
    RUN_TEST(test_svg_render_checks_child);
    RUN_TEST(test_svg_render_checks_opacity);
    RUN_TEST(test_svg_render_checks_length);
    RUN_TEST(test_svg_render_checks_precision);
    RUN_TEST(test_svg_render_checks_dash);
    RUN_TEST(test_svg_render_checks_nested_child);
    RUN_TEST(test_svg_render_checks_rx);
    RUN_TEST(test_svg_render_checks_stroke_width);
    RUN_TEST(test_svg_render_checks_opacity_field);
    RUN_TEST(test_svg_render_checks_view_box);
    RUN_TEST(test_svg_document_size_faults);
    RUN_TEST(test_svg_dash_faults);
    RUN_TEST(test_svg_run_child_faults);
    RUN_TEST(test_svg_duplicate_id_faults);
    RUN_TEST(test_svg_dangling_ref_faults);
    RUN_TEST(test_svg_dangling_clip_faults);
    RUN_TEST(test_svg_dangling_use_faults);
    RUN_TEST(test_svg_path_start_faults);
    RUN_TEST(test_svg_render_checks_path_start);
    RUN_TEST(test_svg_arc_radius_faults);
    RUN_TEST(test_svg_clip_group_faults);
    RUN_TEST(test_svg_stop_offset_faults);
    RUN_TEST(test_svg_id_prefix_faults);
    RUN_TEST(test_svg_ref_id_faults);
    RUN_TEST(test_svg_render_checks_arc);
    RUN_TEST(test_svg_render_checks_radial);
    RUN_TEST(test_svg_use_kind_faults);
    RUN_TEST(test_svg_clip_use_kind_faults);
    RUN_TEST(test_svg_use_cycle_faults);
    RUN_TEST(test_svg_use_sibling_cycle_faults);
    RUN_TEST(test_svg_use_chain_renders);
    RUN_TEST(test_svg_render_checks_ref);
    RUN_TEST(test_svg_render_checks_clip);
    RUN_TEST(test_svg_render_checks_use);
    RUN_TEST(test_svg_def_duplicate_faults);
    RUN_TEST(test_svg_render_checks_gradient_id);
    RUN_TEST(test_svg_path_ctor_faults);
    RUN_TEST(test_svg_clip_use_of_use_faults);
    RUN_TEST(test_svg_use_root_faults);

#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
