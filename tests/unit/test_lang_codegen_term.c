/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_term.c
 * @brief The `term` and `tui` modules (gitea #267) on both backends
 *        (tests/lang_cases/codegen/46_term.velo, 47_tui.velo,
 *        48_tui_widgets.velo).
 *
 * Every case's stdout is an ABSOLUTE expectation. The C layer under it is
 * test_term; restore on a real terminal is the term_restore gate. One of the
 * test_lang_codegen_* binaries: the shared harness is lang_codegen_harness.c.
 */

#include "lang_codegen_harness.h"
#include "unity.h"

#if VELO_CG_RUNS

void
test_term_sgr(void)
{
    assert_codegen_loaded_out("term_sgr_at_every_level",
                              /* none */
                              "x\nx\nx\nx\nx\nx\n"
                              /* 16 colours */
                              "E[0;1;4;31mxE[0m\n"
                              "E[0;96;44mxE[0m\n"
                              "E[0;33;40mxE[0m\n"
                              "E[0;3;32;107mxE[0m\n"
                              "E[0;90mxE[0m\n"
                              "E[0;1;2;3;4;5;7;9mxE[0m\n"
                              /* 256 */
                              "E[0;1;4;31mxE[0m\n"
                              "E[0;96;44mxE[0m\n"
                              "E[0;38;5;208;48;5;17mxE[0m\n"
                              "E[0;3;38;5;40;48;5;231mxE[0m\n"
                              "E[0;38;5;244mxE[0m\n"
                              "E[0;1;2;3;4;5;7;9mxE[0m\n"
                              /* truecolor */
                              "E[0;1;4;31mxE[0m\n"
                              "E[0;96;44mxE[0m\n"
                              "E[0;38;5;208;48;5;17mxE[0m\n"
                              "E[0;3;38;2;10;200;30;48;2;255;255;255mxE[0m\n"
                              "E[0;38;2;128;128;128mxE[0m\n"
                              "E[0;1;2;3;4;5;7;9mxE[0m\n"
                              "\n"
                              "plain\n");
}

void
test_term_downsampling(void)
{
    assert_codegen_loaded_out("term_downsampling",
                              "16 231 21\n244 236\n9 4 8\n15 0 14\n"
                              "0 255 3\n0 255 0\n"
                              "E[0;30m\nE[0;48;5;255m\nE[0;38;2;255;0;0m\n");
}

void
test_term_off_a_terminal(void)
{
    assert_codegen_loaded_out("term_progress_and_status_off_a_terminal",
                              "[..........]\n[#####.....]\n[####]\n[####]\n"
                              "[...]\nexact|\nFalse True\nFalse 0\n");
}

void
test_term_parse_event(void)
{
    assert_codegen_loaded_out("term_parse_every_event_frame",
                              "key q 0\nkey SpecialKey.UP 4\n"
                              "key SpecialKey.ESC 0\nkey F1 0\nkey F24 1\n"
                              "closed 1\nclosed 1\nresize 120 40\n"
                              "paste [a b  c]\npaste []\n"
                              "mouse 1 MouseButton.LEFT 4 6 2\n"
                              "mouse 5 MouseButton.NONE 0 0 0\n"
                              "focus True\nfocus False\nclosed 0\nclosed 1\n"
                              "closed 1\nclosed 1\ntick 3\n");
}

void
test_tui_widths(void)
{
    assert_codegen_loaded_out("tui_display_widths",
                              "10000100000222021220100\n3 4 1 3 0 1\nTrue\n");
}

void
test_tui_buffer(void)
{
    assert_codegen_loaded_out("tui_buffer_wide_clip_and_marks",
                              "6\n5\n2\n6\n"
                              "[ab\xe4\xb8\xad"
                              "cd]\n[    x ]\n"
                              "[e\xcc\x81x    ]\n[cdefgh]\n"
                              "[abL cd]\n[    x ]\n[e\xcc\x81x    ]\n"
                              "[cdefgh]\n3\n"
                              "[a R cd]\n[    x ]\n[e\xcc\x81x    ]\n"
                              "[cdefgh]\nTrue True\nTrue 0\n"
                              "6\n2\n[ab[1mc]\n[\xe4\xb8\xadx   ]\n"
                              "[\xe4\xb8\xad\xe4\xb8\xad  ]\n[ zcd  ]\n"
                              "True\n");
}

void
test_tui_test_screen(void)
{
    assert_codegen_loaded_out(
        "tui_test_screen_frames",
        "E[0mE[2JE[1;1HE[0;1;93;44mtitleE[2;1HE[0maE[2;3HbE[0m\n"
        "E[2;3HE[0m cE[0m\n"
        "[]\n"
        "E[0mE[2JE[1;1HE[0mokE[0m\n"
        "[ok  ]\n"
        "E[0mE[2JE[1;1Habc\n"
        "E[0mE[2JE[1;1H\xe4\xb8\xad"
        "x\n");
}

void
test_tui_diff_round_trip(void)
{
    assert_codegen_loaded_out("tui_diff_applied_is_the_next_frame",
                              "true colour 6\nno colour 6\nTrue True\n");
}

void
test_tui_rect_and_fill(void)
{
    assert_codegen_loaded_out("tui_rect_and_fill",
                              "2 2 3 1 6 4\n0 0\n4 1 2 1\n0 0 True False\n"
                              "[    ]\n[==  ]\n"
                              "-1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0\n"
                              "1/-1/1 1/-1/1 -1/-1/0 -1/-1/0\n");
}

/* Program output to spans (tui.ansi_spans / ansi_style): SGR runs, a colour
 * carried into the next line, other escapes and control characters dropped,
 * a tab to the next stop, an escape cut off by the end dropped. */
void
test_tui_ansi_spans(void)
{
    assert_codegen_loaded_out(
        "tui_ansi_spans",
        "sgr 4 [are! z]\n"
        "-1/-1/0 1/-1/0 1/-1/0 1/-1/1 -1/-1/0 -1/-1/0\n"
        "first 2 [xgr]\n-1/-1/0 2/-1/0 2/-1/0\n"
        "next 2 [on.]\n2/-1/0 2/-1/0 -1/-1/0\n"
        "dropped 1 [abcdefg]\n"
        "-1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0\n"
        "strings 1 [hijkl]\n-1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0\n"
        "tab 2 [ab      c       d]\n"
        "-1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0 -1/-1/0 "
        "-1/-1/0 -1/-1/8 -1/-1/8 -1/-1/8 -1/-1/8 -1/-1/8 -1/-1/8 -1/-1/8 "
        "-1/-1/8\n"
        "cut 1 [ok]\n-1/-1/0 -1/-1/0\n"
        "cut style 2 [st]\n-1/-1/0 1/-1/0\n"
        "empty 0 [ ]\n-1/-1/0\n");
}

void
test_tui_layout(void)
{
    assert_codegen_loaded_out("tui_layout_split",
                              "0,0,5,10 5,0,15,10\n"
                              "0,0,10,10 10,0,5,10 15,0,5,10\n"
                              "0,0,5,10 5,0,10,10 15,0,5,10\n"
                              "0,0,7,10 7,0,7,10 14,0,6,10\n"
                              "0,0,9,10 9,0,4,10 13,0,7,10\n"
                              "0,0,3,10 3,0,4,10\n"
                              "0,0,3,10 3,0,0,10 3,0,17,10\n"
                              "0,0,15,10 15,0,4,10 19,0,1,10\n"
                              "0,0,15,10 15,0,5,10\n"
                              "0,0,20,1 0,1,20,7 0,8,20,2\n"
                              "0,0,4,10 6,0,4,10 12,0,8,10\n"
                              "5,5,6,2 5,7,6,3\n"
                              "0,0,0,1 2,0,0,1 3,0,0,1\n"
                              "0,0,0,0 0,0,0,0\n"
                              "0,0,0,10 0,0,0,10 0,0,0,10 0,0,0,10\n"
                              "[3, 2, 6]\n"
                              "[] [0]\n");
}

void
test_tui_wrap_and_pad(void)
{
    assert_codegen_loaded_out("tui_text_wrap_and_pad",
                              "[the quick]\n"
                              "[brown fox]\n"
                              "[jumps over]\n"
                              "[the lazy]\n"
                              "[dog]\n"
                              "[abcdef]\n"
                              "[ghijkl]\n"
                              "[mnop]\n"
                              "[qr]\n"
                              "[]\n"
                              "[st uv]\n"
                              "[\xe4\xb8\xad\xe6\x96\x87]\n"
                              "[\xe5\xad\x97\xe7\xac\xa6]\n"
                              "[\xe5\xbe\x88\xe5\xae\xbd]\n"
                              "[ab]\n"
                              "0 [\"\"]\n"
                              "[a]\n"
                              "[\xe4\xb8\xad]\n"
                              "[b]\n"
                              "[\xe4\xb8\xad]\n"
                              "[]\n"
                              "[\xe4\xb8\xad]\n"
                              "[ab]\n"
                              "[e\xcc\x81]\n"
                              "[ab   ]\n"
                              "[   ab]\n"
                              "[ ab  ]\n"
                              "[\xe4\xb8\xad ]\n"
                              "[abc]\n");
}

void
test_tui_block(void)
{
    assert_codegen_loaded_out(
        "tui_block_borders_and_titles",
        "[\xe2\x94\x8cTop\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2"
        "\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x90]\n"
        "[\xe2\x94\x82          \xe2\x94\x82]\n"
        "[\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94"
        "\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2"
        "\x94\x98]\n"
        "[\xe2\x95\xad\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80mid\xe2\x94\x80\xe2"
        "\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x95\xae]\n"
        "[\xe2\x94\x82          \xe2\x94\x82]\n"
        "[\xe2\x95\xb0\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94"
        "\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2"
        "\x95\xaf]\n"
        "[\xe2\x95\x94\xe2\x95\x90\xe2\x95\x90\xe2\x95\x90\xe2\x95\x90\xe2\x95"
        "\x90right\xe2\x95\x97]\n"
        "[\xe2\x95\x91          \xe2\x95\x91]\n"
        "[\xe2\x95\x9a\xe2\x95\x90\xe2\x95\x90\xe2\x95\x90\xe2\x95\x90\xe2\x95"
        "\x90\xe2\x95\x90\xe2\x95\x90\xe2\x95\x90\xe2\x95\x90\xe2\x95\x90\xe2"
        "\x95\x9d]\n"
        "[\xe2\x94\x8f\xe2\x94\x81\xe2\x94\x81\xe2\x94\x81\xe2\x94\x81\xe2\x94"
        "\x81"
        "a long]\n"
        "[\xe2\x94\x83           ]\n"
        "[\xe2\x94\x83     ------]\n"
        "3 4 8 3\n"
        "3 3 9 4\n"
        "0 0\n"
        "[\xe2\x94\x8ct\xe2\x94\x80\xe2\x94\x90]\n"
        "[\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80\xe2\x94\x98]\n"
        "2/4/0 3/4/1 2/4/0 2/4/0\n"
        "2/4/0 2/4/0 2/4/0 2/4/0\n");
}

void
test_tui_paragraph(void)
{
    assert_codegen_loaded_out("tui_paragraph_wrap_align_scroll",
                              "[first line]\n"
                              "[second....]\n"
                              "[........ab]\n"
                              "[...mid....]\n"
                              "[three   ]\n"
                              "[four    ]\n"
                              "[five six]\n"
                              "[        ]\n"
                              "4 6 -1\n"
                              "[\xe4\xb8\xad\xe6\x96\x87 ]\n"
                              "[\xe5\xad\x97 x ]\n");
}

void
test_tui_list_view(void)
{
    assert_codegen_loaded_out("tui_list_view_selection_scroll",
                              "[alpha   ]\n"
                              "[beta    ]\n"
                              "[gamma   ]\n"
                              "[  gamma ]\n"
                              "[  delta ]\n"
                              "[> epsilo]\n"
                              "Modifier.REVERSE Modifier.NONE\n"
                              "[*beta   ]\n"
                              "[ gamma  ]\n"
                              "[ delta  ]\n"
                              "3 3 2 0 4\n");
}

void
test_tui_table(void)
{
    assert_codegen_loaded_out("tui_table_columns_header_selection",
                              "[ ID NAME     CPU]\n"
                              "[  2 worker     7]\n"
                              "[  3 io     12345]\n"
                              "[> 4 \xe4\xb8\xad\xe6\x96\x87       0]\n"
                              "Modifier.BOLD 1 Modifier.REVERSE\n"
                              "[1 init     12   ]\n"
                              "[2 worker-lo7    ]\n"
                              "[3 io       12345]\n"
                              "[4 \xe4\xb8\xad\xe6\x96\x87     0    ]\n"
                              "[                ]\n"
                              "1\n");
}

void
test_tui_gauge_tabs_scrollbar(void)
{
    assert_codegen_loaded_out(
        "tui_gauge_tabs_scrollbar",
        "[          ]\n"
        "[   30%    ]\n"
        "[          ]\n"
        "[   done   ]\n"
        "[ one \xe2\x94\x82 two]\n"
        "[ a | b    ]\n"
        "30 0 0 100\n"
        "2 -1 0 -1\n"
        "Modifier.REVERSE Modifier.NONE Modifier.REVERSE\n"
        "[\xe2\x96\x88\xe2\x94\x82\xe2\x96\x88]\n"
        "[\xe2\x96\x88\xe2\x94\x82\xe2\x94\x82]\n"
        "[\xe2\x96\x88\xe2\x94\x82\xe2\x94\x82]\n"
        "[\xe2\x96\x88\xe2\x94\x82\xe2\x94\x82]\n"
        "[\xe2\x96\x88\xe2\x94\x82\xe2\x94\x82]\n"
        "[\xe2\x96\x88#\xe2\x94\x82]\n"
        "[        ]\n"
        "[\xe2\x94\x80\xe2\x94\x80\xe2\x96\x88\xe2\x96\x88\xe2\x96\x88\xe2\x96"
        "\x88\xe2\x94\x80\xe2\x94\x80]\n");
}

void
test_tui_input(void)
{
    assert_codegen_loaded_out("tui_input_edit_and_scroll",
                              "True abc 3\n"
                              "True True 1\n"
                              "True a\xe4\xb8\xad"
                              "bc 4\n"
                              "True abc 1\n"
                              "True ac 1\n"
                              "False False\n"
                              "\xc3\xa9"
                              "ac 2\n"
                              "4 4\n"
                              "\xc3\xa9"
                              "a\n"
                              "[\xc3\xa9"
                              "a    ]\n"
                              "[      ]\n"
                              "Modifier.NONE Modifier.REVERSE\n"
                              "[789\xe4\xb8\xad ]\n"
                              "Modifier.REVERSE Modifier.NONE\n"
                              "[012345]\n"
                              "Modifier.REVERSE\n"
                              "[bcd\xe4\xb8\xad]\n"
                              "Modifier.REVERSE Modifier.NONE\n"
                              "abcd 4\n"
                              "0 0\n");
}

void
test_tui_input_emacs_keys(void)
{
    assert_codegen_loaded_out("tui_input_emacs_keys", "True 0\n"
                                                      "True True 2\n"
                                                      "True 12\n"
                                                      "True 11\n"
                                                      "True 9\n"
                                                      "True 5\n"
                                                      "True 8\n"
                                                      "True echo onetwo 8\n"
                                                      "True echo two 5\n"
                                                      "True [echo ] 5\n"
                                                      "True [echo ] 5\n"
                                                      "True [] 0\n"
                                                      "False False\n");
}

void
test_tui_spans_clear_hit_test(void)
{
    assert_codegen_loaded_out("tui_spans_clear_hit_test",
                              "[one two  ]\n"
                              "[three    ]\n"
                              "[four     ]\n"
                              "[five     ]\n"
                              "1 4 4\n"
                              "Modifier.NONE Modifier.BOLD Modifier.BOLD\n"
                              "[one two t]\n"
                              "5 0\n"
                              "ab/-1|cd/1\n"
                              "efgh/1\n"
                              "ij/-1| /-1|k/-1\n"
                              "[  abc  ]\n"
                              "[       ]\n"
                              "1 -1\n"
                              "[\xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e ]\n"
                              "[######]\n"
                              "[#   ##]\n"
                              "[####  ]\n"
                              "-1 1\n"
                              "0 2 0 1 None None\n");
}

void
test_tui_mixed_widgets(void)
{
    assert_codegen_loaded_out("tui_mixed_widgets", "[label   ]\n"
                                                   "[  50%   ]\n"
                                                   "[    para]\n"
                                                   "True True\n");
}

void
test_tui_terminal_loop(void)
{
    assert_codegen_loaded_out(
        "tui_terminal_loop_and_ticker",
        "E[0mE[2JE[1;1H\xe2\x94\x8cn=0\xe2\x94\x80\xe2\x94\x90"
        "E[2;1H\xe2\x94\x82"
        "E[2;6H\xe2\x94\x82"
        "E[3;"
        "1H\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94"
        "\x98"
        "E[1;4H1E[1;4H2\n"
        "[\xe2\x94\x8cn=2\xe2\x94\x80\xe2\x94\x90]\n"
        "[\xe2\x94\x82    \xe2\x94\x82]\n"
        "[\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94"
        "\x98]\n"
        "[]\n"
        "True False\n"
        "[\xe2\x94\x8cn=\xe2\x94\x90]\n"
        "[\xe2\x94\x94\xe2\x94\x80\xe2\x94\x80\xe2\x94\x98]\n"
        "4 2\n");
}

void
test_tui_diff_style_only(void)
{
    assert_codegen_loaded_out("tui_diff_style_only_and_fill_halves",
                              "E[2;1HE[0;31mxyzE[0m\n"
                              "True\n"
                              "[ x yy ]\n"
                              "[a\xc3\xa9\xc3\xa9"
                              "b  ]\n");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_term_sgr);
    RUN_TEST(test_term_downsampling);
    RUN_TEST(test_term_off_a_terminal);
    RUN_TEST(test_term_parse_event);
    RUN_TEST(test_tui_widths);
    RUN_TEST(test_tui_buffer);
    RUN_TEST(test_tui_test_screen);
    RUN_TEST(test_tui_diff_round_trip);
    RUN_TEST(test_tui_rect_and_fill);
    RUN_TEST(test_tui_ansi_spans);
    RUN_TEST(test_tui_layout);
    RUN_TEST(test_tui_wrap_and_pad);
    RUN_TEST(test_tui_block);
    RUN_TEST(test_tui_paragraph);
    RUN_TEST(test_tui_list_view);
    RUN_TEST(test_tui_table);
    RUN_TEST(test_tui_gauge_tabs_scrollbar);
    RUN_TEST(test_tui_input);
    RUN_TEST(test_tui_input_emacs_keys);
    RUN_TEST(test_tui_spans_clear_hit_test);
    RUN_TEST(test_tui_mixed_widgets);
    RUN_TEST(test_tui_terminal_loop);
    RUN_TEST(test_tui_diff_style_only);
#else
    RUN_TEST(test_codegen_posix_only);
#endif
    return UNITY_END();
}
