/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_chart.c
 * @brief The `chart` stdlib module (gitea #1652): both backends render the
 *        golden SVG below for each chart kind and for degenerate data
 *        (tests/lang_cases/codegen/132_chart.velo spells each case).
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "test_helpers.h"
#include "unity.h"

#if VELO_CG_RUNS

/* A whole line chart, stylesheet included: the svg root with its viewBox,
 * every text escaped, a gap breaking the p50 line and its isolated last
 * point drawn as a dot, nice ticks 0..6, the axis labels and the legend. */
void
test_chart_line_svg(void)
{
    assert_codegen_loaded_pure_out(
        "chart_line_svg",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 240 150\" width=\"240\" height=\"150\" role=\"img\" ari"
        "a-label=\"CPU &lt;%&gt; &amp; &quot;io&quot;\"><title>CPU &lt;%&gt"
        "; &amp; \"io\"</title><style>.velo-chart text{fill:var(--chart-fg,"
        "currentColor);font:11px sans-serif}.velo-chart .title{font-size:13"
        "px;font-weight:bold}.velo-chart .axis{stroke:var(--chart-axis,curr"
        "entColor);stroke-opacity:.6}.velo-chart .grid{stroke:var(--chart-g"
        "rid,currentColor);stroke-opacity:.15}.velo-chart .s1{fill:var(--ch"
        "art-1,#4e79a7);stroke:var(--chart-1,#4e79a7)}.velo-chart .s2{fill:"
        "var(--chart-2,#f28e2b);stroke:var(--chart-2,#f28e2b)}.velo-chart ."
        "line{fill:none;stroke-width:2;stroke-linejoin:round;stroke-linecap"
        ":round}.velo-chart .spark{stroke-width:1.5}.velo-chart .bar,.velo-"
        "chart .dot{stroke:none}</style><text class=\"title\" x=\"120\" y="
        "\"20\" text-anchor=\"middle\">CPU &lt;%&gt; &amp; \"io\"</text><li"
        "ne class=\"grid\" x1=\"38.5\" y1=\"92\" x2=\"228\" y2=\"92\"></lin"
        "e><text x=\"32.5\" y=\"96\" text-anchor=\"end\">0</text><line clas"
        "s=\"grid\" x1=\"38.5\" y1=\"71.33\" x2=\"228\" y2=\"71.33\"></line"
        "><text x=\"32.5\" y=\"75.33\" text-anchor=\"end\">2</text><line cl"
        "ass=\"grid\" x1=\"38.5\" y1=\"50.67\" x2=\"228\" y2=\"50.67\"></li"
        "ne><text x=\"32.5\" y=\"54.67\" text-anchor=\"end\">4</text><line "
        "class=\"grid\" x1=\"38.5\" y1=\"30\" x2=\"228\" y2=\"30\"></line><"
        "text x=\"32.5\" y=\"34\" text-anchor=\"end\">6</text><line class="
        "\"axis\" x1=\"38.5\" y1=\"30\" x2=\"38.5\" y2=\"92\"></line><line "
        "class=\"axis\" x1=\"38.5\" y1=\"92\" x2=\"228\" y2=\"92\"></line><"
        "text x=\"38.5\" y=\"107\" text-anchor=\"middle\">Mon</text><text x"
        "=\"101.67\" y=\"107\" text-anchor=\"middle\">Tue</text><text x=\"1"
        "64.83\" y=\"107\" text-anchor=\"middle\">Wed</text><text x=\"228\""
        " y=\"107\" text-anchor=\"middle\">&lt;Thu&gt;</text><text class=\""
        "label\" x=\"133.25\" y=\"123\" text-anchor=\"middle\">day</text><t"
        "ext class=\"label\" x=\"12\" y=\"61\" text-anchor=\"middle\" trans"
        "form=\"rotate(-90 12 61)\">load</text><rect class=\"s1\" x=\"10\" "
        "y=\"132\" width=\"10\" height=\"10\"></rect><text x=\"24\" y=\"141"
        "\">p50 &amp; co</text><rect class=\"s2\" x=\"92\" y=\"132\" width="
        "\"10\" height=\"10\"></rect><text x=\"106\" y=\"141\">p90</text><p"
        "ath class=\"line s1\" d=\"M38.5,81.67 L101.67,66.17 M228,58.42\"><"
        "/path><circle class=\"dot s1\" cx=\"228\" cy=\"58.42\" r=\"3\"></c"
        "ircle><path class=\"line s2\" d=\"M38.5,71.33 L101.67,50.67 L164.8"
        "3,55.83 L228,40.33\"></path></svg>\n");
}

/* Grouped bars: side by side per label, a negative bar below the zero
 * line, the short series' missing value left out. */
void
test_chart_bar_grouped(void)
{
    assert_codegen_loaded_pure_out(
        "chart_bar_grouped",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 200 120\" width=\"200\" height=\"120\" role=\"img\"><li"
        "ne class=\"grid\" x1=\"27\" y1=\"78\" x2=\"188\" y2=\"78\"></line>"
        "<text x=\"21\" y=\"82\" text-anchor=\"end\">-2</text><line class="
        "\"grid\" x1=\"27\" y1=\"55.33\" x2=\"188\" y2=\"55.33\"></line><te"
        "xt x=\"21\" y=\"59.33\" text-anchor=\"end\">0</text><line class=\""
        "grid\" x1=\"27\" y1=\"32.67\" x2=\"188\" y2=\"32.67\"></line><text"
        " x=\"21\" y=\"36.67\" text-anchor=\"end\">2</text><line class=\"gr"
        "id\" x1=\"27\" y1=\"10\" x2=\"188\" y2=\"10\"></line><text x=\"21"
        "\" y=\"14\" text-anchor=\"end\">4</text><line class=\"axis\" x1=\""
        "27\" y1=\"10\" x2=\"27\" y2=\"78\"></line><line class=\"axis\" x1="
        "\"27\" y1=\"55.33\" x2=\"188\" y2=\"55.33\"></line><text x=\"53.83"
        "\" y=\"93\" text-anchor=\"middle\">q1</text><text x=\"107.5\" y=\""
        "93\" text-anchor=\"middle\">q2</text><text x=\"161.17\" y=\"93\" t"
        "ext-anchor=\"middle\">q3</text><rect class=\"s1\" x=\"10\" y=\"102"
        "\" width=\"10\" height=\"10\"></rect><text x=\"24\" y=\"111\">in</"
        "text><rect class=\"s2\" x=\"53\" y=\"102\" width=\"10\" height=\"1"
        "0\"></rect><text x=\"67\" y=\"111\">out</text><rect class=\"bar s1"
        "\" x=\"32.37\" y=\"21.33\" width=\"21.47\" height=\"34\"></rect><r"
        "ect class=\"bar s2\" x=\"53.83\" y=\"55.33\" width=\"21.47\" heigh"
        "t=\"11.33\"></rect><rect class=\"bar s1\" x=\"86.03\" y=\"38.33\" "
        "width=\"21.47\" height=\"17\"></rect><rect class=\"bar s2\" x=\"10"
        "7.5\" y=\"32.67\" width=\"21.47\" height=\"22.67\"></rect><rect cl"
        "ass=\"bar s1\" x=\"139.7\" y=\"32.67\" width=\"21.47\" height=\"22"
        ".67\"></rect></svg>\n");
}

/* Stacked bars: positives up from zero and negatives down, in series
 * order; unnamed series show no legend. */
void
test_chart_bar_stacked(void)
{
    assert_codegen_loaded_pure_out(
        "chart_bar_stacked",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 160 100\" width=\"160\" height=\"100\" role=\"img\" ari"
        "a-label=\"Stacked\"><title>Stacked</title><text class=\"title\" x="
        "\"80\" y=\"20\" text-anchor=\"middle\">Stacked</text><line class="
        "\"grid\" x1=\"27\" y1=\"74\" x2=\"148\" y2=\"74\"></line><text x="
        "\"21\" y=\"78\" text-anchor=\"end\">-5</text><line class=\"grid\" "
        "x1=\"27\" y1=\"59.33\" x2=\"148\" y2=\"59.33\"></line><text x=\"21"
        "\" y=\"63.33\" text-anchor=\"end\">0</text><line class=\"grid\" x1"
        "=\"27\" y1=\"44.67\" x2=\"148\" y2=\"44.67\"></line><text x=\"21\""
        " y=\"48.67\" text-anchor=\"end\">5</text><line class=\"grid\" x1="
        "\"27\" y1=\"30\" x2=\"148\" y2=\"30\"></line><text x=\"21\" y=\"34"
        "\" text-anchor=\"end\">10</text><line class=\"axis\" x1=\"27\" y1="
        "\"30\" x2=\"27\" y2=\"74\"></line><line class=\"axis\" x1=\"27\" y"
        "1=\"59.33\" x2=\"148\" y2=\"59.33\"></line><text x=\"57.25\" y=\"8"
        "9\" text-anchor=\"middle\">a</text><text x=\"117.75\" y=\"89\" tex"
        "t-anchor=\"middle\">b</text><rect class=\"bar s1\" x=\"33.05\" y="
        "\"53.47\" width=\"48.4\" height=\"5.87\"></rect><rect class=\"bar "
        "s2\" x=\"33.05\" y=\"44.67\" width=\"48.4\" height=\"8.8\"></rect>"
        "<rect class=\"bar s3\" x=\"33.05\" y=\"41.73\" width=\"48.4\" heig"
        "ht=\"2.93\"></rect><rect class=\"bar s1\" x=\"93.55\" y=\"56.4\" w"
        "idth=\"48.4\" height=\"2.93\"></rect><rect class=\"bar s2\" x=\"93"
        ".55\" y=\"59.33\" width=\"48.4\" height=\"5.87\"></rect><rect clas"
        "s=\"bar s3\" x=\"93.55\" y=\"65.2\" width=\"48.4\" height=\"2.93\""
        "></rect></svg>\n");
}

/* Sparklines: the last-value dot, a gap with no dot, one value (a dot),
 * all-equal values (a flat middle line), and no values (an empty svg). */
void
test_chart_sparkline(void)
{
    assert_codegen_loaded_pure_out(
        "chart_sparkline",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 100 20\" width=\"100\" height=\"20\" role=\"img\"><path"
        " class=\"line spark s1\" d=\"M2.5,17.5 L26.25,10 L50,13.75 L73.75,"
        "2.5 L97.5,6.25\"></path><circle class=\"dot s1\" cx=\"97.5\" cy=\""
        "6.25\" r=\"2\"></circle></svg>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 60 16\" width=\"60\" height=\"16\" role=\"img\" aria-la"
        "bel=\"a&lt;b\"><title>a&lt;b</title><path class=\"line spark s1\" "
        "d=\"M2.5,2.5 L16.25,9.83 M43.75,13.5 L57.5,6.17\"></path></svg>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 100 20\" width=\"100\" height=\"20\" role=\"img\"><path"
        " class=\"line spark s1\" d=\"M50,10\"></path><circle class=\"dot s"
        "1\" cx=\"50\" cy=\"10\" r=\"1.5\"></circle></svg>\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 100 20\" width=\"100\" height=\"20\" role=\"img\"><path"
        " class=\"line spark s1\" d=\"M2.5,10 L50,10 L97.5,10\"></path><cir"
        "cle class=\"dot s1\" cx=\"97.5\" cy=\"10\" r=\"2\"></circle></svg>"
        "\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 100 20\" width=\"100\" height=\"20\" role=\"img\"></svg"
        ">\n");
}

/* Empty and degenerate data (subnormal values and a flat sparkline past
 * 2^53 included): every chart renders and no NaN or infinity reaches the
 * SVG (each `non-finite: False`). */
void
test_chart_degenerate(void)
{
    assert_codegen_loaded_pure_out(
        "chart_degenerate",
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 120 80\" width=\"120\" height=\"80\" role=\"img\"><line"
        " class=\"grid\" x1=\"33.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line>"
        "<text x=\"27.5\" y=\"58\" text-anchor=\"end\">0.0</text><line clas"
        "s=\"grid\" x1=\"33.5\" y1=\"32\" x2=\"108\" y2=\"32\"></line><text"
        " x=\"27.5\" y=\"36\" text-anchor=\"end\">0.5</text><line class=\"g"
        "rid\" x1=\"33.5\" y1=\"10\" x2=\"108\" y2=\"10\"></line><text x=\""
        "27.5\" y=\"14\" text-anchor=\"end\">1.0</text><line class=\"axis\""
        " x1=\"33.5\" y1=\"10\" x2=\"33.5\" y2=\"54\"></line><line class=\""
        "axis\" x1=\"33.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line></svg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 120 80\" width=\"120\" height=\"80\" role=\"img\"><line"
        " class=\"grid\" x1=\"33.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line>"
        "<text x=\"27.5\" y=\"58\" text-anchor=\"end\">4.5</text><line clas"
        "s=\"grid\" x1=\"33.5\" y1=\"32\" x2=\"108\" y2=\"32\"></line><text"
        " x=\"27.5\" y=\"36\" text-anchor=\"end\">5.0</text><line class=\"g"
        "rid\" x1=\"33.5\" y1=\"10\" x2=\"108\" y2=\"10\"></line><text x=\""
        "27.5\" y=\"14\" text-anchor=\"end\">5.5</text><line class=\"axis\""
        " x1=\"33.5\" y1=\"10\" x2=\"33.5\" y2=\"54\"></line><line class=\""
        "axis\" x1=\"33.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line><text x="
        "\"70.75\" y=\"69\" text-anchor=\"middle\">x</text><path class=\"li"
        "ne s1\" d=\"M70.75,32\"></path><circle class=\"dot s1\" cx=\"70.75"
        "\" cy=\"32\" r=\"3\"></circle></svg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 120 80\" width=\"120\" height=\"80\" role=\"img\"><line"
        " class=\"grid\" x1=\"40\" y1=\"54\" x2=\"108\" y2=\"54\"></line><t"
        "ext x=\"34\" y=\"58\" text-anchor=\"end\">900</text><line class=\""
        "grid\" x1=\"40\" y1=\"32\" x2=\"108\" y2=\"32\"></line><text x=\"3"
        "4\" y=\"36\" text-anchor=\"end\">1000</text><line class=\"grid\" x"
        "1=\"40\" y1=\"10\" x2=\"108\" y2=\"10\"></line><text x=\"34\" y=\""
        "14\" text-anchor=\"end\">1100</text><line class=\"axis\" x1=\"40\""
        " y1=\"10\" x2=\"40\" y2=\"54\"></line><line class=\"axis\" x1=\"40"
        "\" y1=\"54\" x2=\"108\" y2=\"54\"></line><text x=\"40\" y=\"69\" t"
        "ext-anchor=\"middle\">a</text><text x=\"108\" y=\"69\" text-anchor"
        "=\"middle\">b</text><path class=\"line s1\" d=\"M40,32 L108,32\"><"
        "/path></svg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 120 80\" width=\"120\" height=\"80\" role=\"img\"><line"
        " class=\"grid\" x1=\"33.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line>"
        "<text x=\"27.5\" y=\"58\" text-anchor=\"end\">-20</text><line clas"
        "s=\"grid\" x1=\"33.5\" y1=\"32\" x2=\"108\" y2=\"32\"></line><text"
        " x=\"27.5\" y=\"36\" text-anchor=\"end\">-10</text><line class=\"g"
        "rid\" x1=\"33.5\" y1=\"10\" x2=\"108\" y2=\"10\"></line><text x=\""
        "27.5\" y=\"14\" text-anchor=\"end\">0</text><line class=\"axis\" x"
        "1=\"33.5\" y1=\"10\" x2=\"33.5\" y2=\"54\"></line><line class=\"ax"
        "is\" x1=\"33.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line><text x=\"5"
        "2.13\" y=\"69\" text-anchor=\"middle\">a</text><text x=\"89.38\" y"
        "=\"69\" text-anchor=\"middle\">b</text><rect class=\"bar s1\" x=\""
        "37.23\" y=\"10\" width=\"29.8\" height=\"6.6\"></rect><rect class="
        "\"bar s1\" x=\"74.47\" y=\"10\" width=\"29.8\" height=\"26.4\"></r"
        "ect></svg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 120 80\" width=\"120\" height=\"80\" role=\"img\"><line"
        " class=\"grid\" x1=\"33.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line>"
        "<text x=\"27.5\" y=\"58\" text-anchor=\"end\">0.0</text><line clas"
        "s=\"grid\" x1=\"33.5\" y1=\"32\" x2=\"108\" y2=\"32\"></line><text"
        " x=\"27.5\" y=\"36\" text-anchor=\"end\">0.5</text><line class=\"g"
        "rid\" x1=\"33.5\" y1=\"10\" x2=\"108\" y2=\"10\"></line><text x=\""
        "27.5\" y=\"14\" text-anchor=\"end\">1.0</text><line class=\"axis\""
        " x1=\"33.5\" y1=\"10\" x2=\"33.5\" y2=\"54\"></line><line class=\""
        "axis\" x1=\"33.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line><text x="
        "\"70.75\" y=\"69\" text-anchor=\"middle\">a</text></svg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 1 1\" width=\"1\" height=\"1\" role=\"img\"><line class"
        "=\"grid\" x1=\"33.5\" y1=\"20\" x2=\"43.5\" y2=\"20\"></line><text"
        " x=\"27.5\" y=\"24\" text-anchor=\"end\">0.8</text><line class=\"g"
        "rid\" x1=\"33.5\" y1=\"15\" x2=\"43.5\" y2=\"15\"></line><text x="
        "\"27.5\" y=\"19\" text-anchor=\"end\">1.0</text><line class=\"grid"
        "\" x1=\"33.5\" y1=\"10\" x2=\"43.5\" y2=\"10\"></line><text x=\"27"
        ".5\" y=\"14\" text-anchor=\"end\">1.2</text><line class=\"axis\" x"
        "1=\"33.5\" y1=\"10\" x2=\"33.5\" y2=\"20\"></line><line class=\"ax"
        "is\" x1=\"33.5\" y1=\"20\" x2=\"43.5\" y2=\"20\"></line><text x=\""
        "38.5\" y=\"35\" text-anchor=\"middle\">a</text><path class=\"line "
        "s1\" d=\"M38.5,15\"></path><circle class=\"dot s1\" cx=\"38.5\" cy"
        "=\"15\" r=\"3\"></circle></svg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 120 80\" width=\"120\" height=\"80\" role=\"img\"><line"
        " class=\"grid\" x1=\"46.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line>"
        "<text x=\"40.5\" y=\"58\" text-anchor=\"end\">0.000</text><line cl"
        "ass=\"grid\" x1=\"46.5\" y1=\"32\" x2=\"108\" y2=\"32\"></line><te"
        "xt x=\"40.5\" y=\"36\" text-anchor=\"end\">0.002</text><line class"
        "=\"grid\" x1=\"46.5\" y1=\"10\" x2=\"108\" y2=\"10\"></line><text "
        "x=\"40.5\" y=\"14\" text-anchor=\"end\">0.004</text><line class=\""
        "axis\" x1=\"46.5\" y1=\"10\" x2=\"46.5\" y2=\"54\"></line><line cl"
        "ass=\"axis\" x1=\"46.5\" y1=\"54\" x2=\"108\" y2=\"54\"></line><pa"
        "th class=\"line s1\" d=\"M46.5,43 L77.25,15.5 L108,32\"></path></s"
        "vg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 120 80\" width=\"120\" height=\"80\" role=\"img\"><line"
        " class=\"grid\" x1=\"66\" y1=\"54\" x2=\"108\" y2=\"54\"></line><t"
        "ext x=\"60\" y=\"58\" text-anchor=\"end\">0</text><line class=\"gr"
        "id\" x1=\"66\" y1=\"32\" x2=\"108\" y2=\"32\"></line><text x=\"60"
        "\" y=\"36\" text-anchor=\"end\">5000000</text><line class=\"grid\""
        " x1=\"66\" y1=\"10\" x2=\"108\" y2=\"10\"></line><text x=\"60\" y="
        "\"14\" text-anchor=\"end\">10000000</text><line class=\"axis\" x1="
        "\"66\" y1=\"10\" x2=\"66\" y2=\"54\"></line><line class=\"axis\" x"
        "1=\"66\" y1=\"54\" x2=\"108\" y2=\"54\"></line><rect class=\"bar s"
        "1\" x=\"68.1\" y=\"45.2\" width=\"16.8\" height=\"8.8\"></rect><re"
        "ct class=\"bar s1\" x=\"89.1\" y=\"21\" width=\"16.8\" height=\"33"
        "\"></rect></svg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 120 80\" width=\"120\" height=\"80\" role=\"img\"><line"
        " class=\"grid\" x1=\"27\" y1=\"54\" x2=\"108\" y2=\"54\"></line><t"
        "ext x=\"21\" y=\"58\" text-anchor=\"end\">-1</text><line class=\"g"
        "rid\" x1=\"27\" y1=\"32\" x2=\"108\" y2=\"32\"></line><text x=\"21"
        "\" y=\"36\" text-anchor=\"end\">0</text><line class=\"grid\" x1=\""
        "27\" y1=\"10\" x2=\"108\" y2=\"10\"></line><text x=\"21\" y=\"14\""
        " text-anchor=\"end\">1</text><line class=\"axis\" x1=\"27\" y1=\"1"
        "0\" x2=\"27\" y2=\"54\"></line><line class=\"axis\" x1=\"27\" y1="
        "\"32\" x2=\"108\" y2=\"32\"></line><path class=\"line s1\" d=\"M27"
        ",32 L108,32\"></path></svg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 100 20\" width=\"100\" height=\"20\" role=\"img\"><path"
        " class=\"line spark s1\" d=\"M2.5,10 L97.5,10\"></path><circle cla"
        "ss=\"dot s1\" cx=\"97.5\" cy=\"10\" r=\"2\"></circle></svg>\n"
        "non-finite: False\n"
        "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"velo-chart\" vie"
        "wBox=\"0 0 160 80\" width=\"160\" height=\"80\" role=\"img\"><line"
        " class=\"grid\" x1=\"33.5\" y1=\"54\" x2=\"148\" y2=\"54\"></line>"
        "<text x=\"27.5\" y=\"58\" text-anchor=\"end\">1.0</text><line clas"
        "s=\"grid\" x1=\"33.5\" y1=\"32\" x2=\"148\" y2=\"32\"></line><text"
        " x=\"27.5\" y=\"36\" text-anchor=\"end\">1.5</text><line class=\"g"
        "rid\" x1=\"33.5\" y1=\"10\" x2=\"148\" y2=\"10\"></line><text x=\""
        "27.5\" y=\"14\" text-anchor=\"end\">2.0</text><line class=\"axis\""
        " x1=\"33.5\" y1=\"10\" x2=\"33.5\" y2=\"54\"></line><line class=\""
        "axis\" x1=\"33.5\" y1=\"54\" x2=\"148\" y2=\"54\"></line><text x="
        "\"33.5\" y=\"69\" text-anchor=\"middle\">day0</text><text x=\"95.9"
        "5\" y=\"69\" text-anchor=\"middle\">day6</text><path class=\"line "
        "s1\" d=\"M33.5,54 L43.91,10\"></path></svg>\n"
        "non-finite: False\n");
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
    RUN_TEST(test_chart_line_svg);
    RUN_TEST(test_chart_bar_grouped);
    RUN_TEST(test_chart_bar_stacked);
    RUN_TEST(test_chart_sparkline);
    RUN_TEST(test_chart_degenerate);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
