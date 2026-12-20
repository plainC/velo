/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_css.c
 * @brief The `css` stdlib module (gitea #1691): both backends render the
 *        ABSOLUTE CSS text below (tests/lang_cases/codegen/140_css.velo
 *        spells each case), and every fault that keeps a value inside its
 *        declaration and a selector from injecting lands at css's own site
 *        with its message.
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "velo/lang/stdlib.h"

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* Every value kind and selector form, re-spelled canonically: whitespace
 * dropped around combinators and commas, an attribute value always
 * double-quoted, colours #rrggbb(aa); `sheet`'s text is the render. */
void
test_css_render_sheet(void)
{
    assert_codegen_loaded_pure_out(
        "css_render_sheet",
        "body{font-family:system-ui,\"Noto Sans\",sans-serif;margin:1.5rem;"
        "max-width:72rem}td,th{border-bottom:1px solid var(--rule);padding:"
        ".3rem .5em;vertical-align:top}.lc0>td:first-child{border-left:6px "
        "solid #1f6feb;background:#1f6feb14}nav a~b+i,input[type="
        "\"password\"],a[href=\"x y\"]::after,li:nth-child(2n+1){line-heigh"
        "t:1.25!important;width:100%}*{--rule:#cccccc}@media (prefers-color"
        "-scheme:dark){html{--rule:#3a3f47}a{color:#8ab4f8}}@media (max-wid"
        "th:600px){body{margin:0}}\n"
        "True\n");
}

/* Fixed-point numbers: four decimals, half away from zero, no leading or
 * trailing zero, never -0; the CSS-wide keywords fit every property. */
void
test_css_numbers(void)
{
    assert_codegen_loaded_pure_out("css_numbers",
                                   "p{margin:.3px -.5px 72px 1.2346px}\n"
                                   "p{margin:0px 0px .0001px 1000000px}\n"
                                   "p{opacity:.15}\n"
                                   "p{font-weight:700}\n"
                                   "p{padding:0}\n"
                                   "p{border:none}\n"
                                   "p{display:inherit}\n");
}

/* A fault at css's own site, with its message. A case that faults at
 * construction prints "built" only if it got past it, so the expected
 * output before the fault leaves it out. */
static void
assert_css_fault(const char *name, const char *needle, const char *before,
                 const char *msg)
{
    const char *src = velo_lang_stdlib_source("css", 3);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in(name, src, "<css>", needle, before, true, msg);
}

void
test_css_unknown_property_faults(void)
{
    assert_css_fault("css_unknown_property_faults",
                     "fault(f\"css: unknown property", "p{color:#000000}\n",
                     "css: unknown property 'behavior'");
}

void
test_css_value_grammar_faults(void)
{
    assert_css_fault("css_value_grammar_faults",
                     "fault(f\"css: '{text}' is not a value of '",
                     "p{display:none}\n",
                     "css: 'expression' is not a value of 'display'");
}

void
test_css_selector_injection_faults(void)
{
    assert_css_fault("css_selector_injection_faults", "fault(f\"css: selector",
                     "a.b{}\n", "css: selector 'a{}body' at 1: unexpected '{'");
}

void
test_css_string_quote_faults(void)
{
    assert_css_fault("css_string_quote_faults",
                     "fault(f\"css: a string may not hold '{ch}'",
                     "p{font-family:\"A B\"}\n",
                     "css: a string may not hold '\"' (code 34)");
}

/* A struct literal skips the builder; the render checks it. */
void
test_css_render_checks_keyword(void)
{
    assert_css_fault("css_render_checks_keyword",
                     "fault(f\"css: invalid {what}", "before\n",
                     "css: invalid keyword 'red;}body{x:y'");
}

void
test_css_render_checks_class(void)
{
    assert_css_fault("css_render_checks_class", "fault(f\"css: invalid {what}",
                     "before\n", "css: invalid class 'x{}'");
}

void
test_css_custom_name_faults(void)
{
    assert_css_fault(
        "css_custom_name_faults", "fault(f\"css: invalid custom property",
        "p{--a-1:var(--b)}\n", "css: invalid custom property name '--a)'");
}

void
test_css_media_feature_faults(void)
{
    assert_css_fault(
        "css_media_feature_faults", "fault(f\"css: unknown media feature",
        "@media (hover:hover){}\n", "css: unknown media feature 'scripting'");
}

void
test_css_nan_faults(void)
{
    assert_css_fault("css_nan_faults", "fault(f\"css: the number",
                     "p{opacity:1}\n",
                     "css: the number nan is not finite or too large");
}

/* An identifier ending in `--` would spell `-->` before a `>`. */
void
test_css_selector_cdc_faults(void)
{
    assert_css_fault("css_selector_cdc_faults", "fault(f\"css: invalid {what}",
                     ".a-b>td{}\n", "css: invalid class 'a--'");
}

/* The render re-checks each leaf a struct literal can set. */
void
test_css_render_checks_quoted(void)
{
    assert_css_fault("css_render_checks_quoted",
                     "fault(f\"css: a string may not hold '{ch}'", "before\n",
                     "css: a string may not hold '\"' (code 34)");
}

void
test_css_render_checks_attr(void)
{
    assert_css_fault("css_render_checks_attr",
                     "fault(f\"css: a string may not hold '{ch}'", "before\n",
                     "css: a string may not hold '\"' (code 34)");
}

void
test_css_render_checks_nth(void)
{
    assert_css_fault("css_render_checks_nth",
                     "fault(f\"css: invalid :nth-child", "before\n",
                     "css: invalid :nth-child argument '1){}b{'");
}

void
test_css_render_checks_prop(void)
{
    assert_css_fault("css_render_checks_prop", "fault(f\"css: unknown property",
                     "before\n", "css: unknown property 'color;x'");
}

void
test_css_render_checks_number(void)
{
    assert_css_fault("css_render_checks_number", "fault(f\"css: the number",
                     "before\n",
                     "css: the number nan is not finite or too large");
}

void
test_css_render_checks_var(void)
{
    assert_css_fault("css_render_checks_var",
                     "fault(f\"css: invalid custom property", "before\n",
                     "css: invalid custom property name '--a)'");
}

/* A control byte is named by its code, never written to the message. */
void
test_css_string_control_faults(void)
{
    assert_css_fault(
        "css_string_control_faults", "fault(f\"css: a string may not hold code",
        "p{font-family:\"A B\"}\n", "css: a string may not hold code 27");
}

/* The SVG presentation properties (gitea #1922): paint, widths, dash arrays
 * and the keyword rows; a number or a length for `stroke-width`. */
void
test_css_svg_paint(void)
{
    assert_codegen_loaded_pure_out(
        "css_svg_paint",
        ".bar{fill:#1f6feb;stroke:none;fill-opacity:.5;stroke-opacity:1}"
        "path.line{fill:none;stroke:currentcolor;stroke-width:2;stroke-linecap"
        ":round;stroke-linejoin:bevel;stroke-dasharray:4 2.5}text{text-anchor:"
        "middle;stroke-width:.5px;stroke-dasharray:none}g{stroke-dasharray:3px"
        ",10%,1;fill:var(--ink);stroke:inherit}\n");
}

/* `var(--name, fallback)`: any value, itself a var() too, after a bare
 * comma. */
void
test_css_var_fallback(void)
{
    assert_codegen_loaded_pure_out(
        "css_var_fallback",
        "p{color:var(--a,var(--b,#336699));margin:var(--m,4px);fill:var(--f,"
        "none);stroke-width:var(--w);font-family:var(--ff,serif,\"A B\")}\n");
}

void
test_css_svg_grammar_faults(void)
{
    static const char needle[] = "fault(f\"css: '{text}' is not a value of '";
    assert_css_fault("css_svg_width_keyword_faults", needle,
                     "p{stroke-width:1}\n",
                     "css: 'thick' is not a value of 'stroke-width'");
    assert_css_fault("css_svg_paint_length_faults", needle, "",
                     "css: '3px' is not a value of 'fill'");
    assert_css_fault("css_svg_linecap_faults", needle,
                     "p{stroke-linecap:butt}\n",
                     "css: 'bevel' is not a value of 'stroke-linecap'");
    assert_css_fault("css_svg_dasharray_faults", needle,
                     "p{stroke-dasharray:1 2}\n",
                     "css: '1 #000000' is not a value of 'stroke-dasharray'");
}

/* A fallback is checked where the var() is built, and again at render when
 * a struct literal set it. */
void
test_css_var_fallback_faults(void)
{
    assert_css_fault("css_var_fallback_faults", "fault(f\"css: invalid {what}",
                     "p{margin:var(--a,auto)}\n",
                     "css: invalid keyword 'x;}body{y:z'");
    assert_css_fault("css_var_fallback_render_checks",
                     "fault(f\"css: invalid {what}", "before\n",
                     "css: invalid keyword 'x;}'");
    assert_css_fault("css_var_fallback_mismatch_faults",
                     "fault(f\"css: '{text}' is not a value of '",
                     "p{color:var(--a,#000000)}\n",
                     "css: 'var(--a,4px)' is not a value of 'color'");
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
    RUN_TEST(test_css_render_sheet);
    RUN_TEST(test_css_numbers);
    RUN_TEST(test_css_unknown_property_faults);
    RUN_TEST(test_css_value_grammar_faults);
    RUN_TEST(test_css_selector_injection_faults);
    RUN_TEST(test_css_string_quote_faults);
    RUN_TEST(test_css_render_checks_keyword);
    RUN_TEST(test_css_render_checks_class);
    RUN_TEST(test_css_custom_name_faults);
    RUN_TEST(test_css_media_feature_faults);
    RUN_TEST(test_css_nan_faults);
    RUN_TEST(test_css_selector_cdc_faults);
    RUN_TEST(test_css_render_checks_quoted);
    RUN_TEST(test_css_render_checks_attr);
    RUN_TEST(test_css_render_checks_nth);
    RUN_TEST(test_css_render_checks_prop);
    RUN_TEST(test_css_render_checks_number);
    RUN_TEST(test_css_render_checks_var);
    RUN_TEST(test_css_string_control_faults);
    RUN_TEST(test_css_svg_paint);
    RUN_TEST(test_css_var_fallback);
    RUN_TEST(test_css_svg_grammar_faults);
    RUN_TEST(test_css_var_fallback_faults);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
