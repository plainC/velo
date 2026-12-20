/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_term.c
 * @brief The terminal layer (velo/term.h): the decoder's rows for every key
 *        class, the wire text, the colour policy and the exit-restore table on
 *        every platform; raw mode, the screen modes, their restore and the
 *        input pump on a pseudo-terminal (POSIX) or a console (Windows).
 */

#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
/* posix_openpt, grantpt, unlockpt, ptsname */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _XOPEN_SOURCE 700
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/exit_restore.h"
#include "velo/term.h"
#include "velo/utils/log.h"

#include "unity.h"

#if defined(_WIN32)
// clang-format off
/* winsock2.h brings windows.h; windows.h first would bring winsock.h. */
#include <winsock2.h> /* SO_RCVTIMEO on the pump's socket */
#include <windows.h>
// clang-format on

#include "velo/ipc.h"
#include "velo/subprocess.h"
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include "velo/ipc.h"
#include "velo/subprocess.h"
#endif

/* PENDIN, where the headers show it (glibc hides it under _XOPEN_SOURCE). */
#if !defined(_WIN32) && defined(PENDIN)
#define TERM_KERNEL_LFLAGS ((tcflag_t)PENDIN)
#elif !defined(_WIN32)
#define TERM_KERNEL_LFLAGS ((tcflag_t)0)
#endif

void
setUp(void)
{
}

void
tearDown(void)
{
}

/* ---- the decoder ------------------------------------------------------- */

/* Fields in the order a row reads, not the tightest packing. */
// NOLINTNEXTLINE(clang-analyzer-optin.performance.Padding)
typedef struct {
    const char *bytes;
    size_t len; /* 0: strlen(bytes) */
    bool final;
    size_t used;
    velo_term_ev_kind_t kind;
    int64_t code;
    int mods;
} decode_row_t;

#define K VELO_TERM_EV_KEY
#define N VELO_TERM_EV_NONE
#define KB VELO_TERM_KEY_BASE
#define M_CTRL VELO_TERM_MOD_CTRL
#define M_ALT VELO_TERM_MOD_ALT
#define M_SHIFT VELO_TERM_MOD_SHIFT

static const decode_row_t g_rows[] = {
    /* printable ASCII and UTF-8 */
    {"a", 0, false, 1, K, 'a', 0},
    {"Z", 0, false, 1, K, 'Z', 0},
    {" ", 0, false, 1, K, ' ', 0},
    {"\xc3\xa9", 0, false, 2, K, 0xe9, 0},
    {"\xe2\x82\xac", 0, false, 3, K, 0x20ac, 0},
    {"\xf0\x9f\x98\x80", 0, false, 4, K, 0x1f600, 0},
    {"\xe2\x82", 0, false, 0, N, 0, 0},     /* cut: wait */
    {"\xe2\x82", 0, true, 2, N, 0, 0},      /* cut and final: dropped */
    {"\xff", 0, false, 1, N, 0, 0},         /* invalid lead byte */
    {"\xed\xa0\x80", 0, false, 1, N, 0, 0}, /* a surrogate */
    /* C0 controls */
    {"\r", 0, false, 1, K, VELO_TERM_KEY_ENTER, 0},
    {"\n", 0, false, 1, K, VELO_TERM_KEY_ENTER, 0},
    {"\t", 0, false, 1, K, VELO_TERM_KEY_TAB, 0},
    {"\x7f", 0, false, 1, K, VELO_TERM_KEY_BACKSPACE, 0},
    {"\x08", 0, false, 1, K, VELO_TERM_KEY_BACKSPACE, 0},
    {"\x03", 0, false, 1, K, 'c', M_CTRL},
    {"\x01", 0, false, 1, K, 'a', M_CTRL},
    {"\x1a", 0, false, 1, K, 'z', M_CTRL},
    {"\x00", 1, false, 1, K, ' ', M_CTRL},
    {"\x1c", 0, false, 1, K, '\\', M_CTRL},
    {"\x1f", 0, false, 1, K, '_', M_CTRL},
    /* ESC alone, and Alt */
    {"\x1b", 0, false, 0, N, 0, 0},
    {"\x1b", 0, true, 1, K, VELO_TERM_KEY_ESC, 0},
    {"\x1b\x1b", 0, false, 1, K, VELO_TERM_KEY_ESC, 0},
    {"\x1bx", 0, false, 2, K, 'x', M_ALT},
    {"\x1b\x7f", 0, false, 2, K, VELO_TERM_KEY_BACKSPACE, M_ALT},
    {"\x1b\x01", 0, false, 2, K, 'a', M_CTRL | M_ALT},
    {"\x1b\xc3\xa9", 0, false, 3, K, 0xe9, M_ALT},
    /* CSI cursor keys, with xterm modifiers */
    {"\x1b[A", 0, false, 3, K, VELO_TERM_KEY_UP, 0},
    {"\x1b[B", 0, false, 3, K, VELO_TERM_KEY_DOWN, 0},
    {"\x1b[C", 0, false, 3, K, VELO_TERM_KEY_RIGHT, 0},
    {"\x1b[D", 0, false, 3, K, VELO_TERM_KEY_LEFT, 0},
    {"\x1b[H", 0, false, 3, K, VELO_TERM_KEY_HOME, 0},
    {"\x1b[F", 0, false, 3, K, VELO_TERM_KEY_END, 0},
    {"\x1b[1;2A", 0, false, 6, K, VELO_TERM_KEY_UP, M_SHIFT},
    {"\x1b[1;3D", 0, false, 6, K, VELO_TERM_KEY_LEFT, M_ALT},
    {"\x1b[1;5C", 0, false, 6, K, VELO_TERM_KEY_RIGHT, M_CTRL},
    {"\x1b[1;8B", 0, false, 6, K, VELO_TERM_KEY_DOWN, M_SHIFT | M_ALT | M_CTRL},
    {"\x1b[Z", 0, false, 3, K, VELO_TERM_KEY_TAB, M_SHIFT},
    {"\x1b[", 0, false, 0, N, 0, 0},
    {"\x1b[1;5", 0, false, 0, N, 0, 0},
    {"\x1b[1;5", 0, true, 5, N, 0, 0},
    /* SS3 */
    {"\x1bOA", 0, false, 3, K, VELO_TERM_KEY_UP, 0},
    {"\x1bOH", 0, false, 3, K, VELO_TERM_KEY_HOME, 0},
    {"\x1bOP", 0, false, 3, K, VELO_TERM_KEY_F1, 0},
    {"\x1bOS", 0, false, 3, K, VELO_TERM_KEY_F1 + 3, 0},
    {"\x1bOM", 0, false, 3, K, VELO_TERM_KEY_ENTER, 0},
    {"\x1bO", 0, false, 0, N, 0, 0},
    {"\x1bO", 0, true, 2, K, 'O', M_ALT},
    {"\x1bOz", 0, false, 3, N, 0, 0},
    /* the ~ keys and function keys */
    {"\x1b[1~", 0, false, 4, K, VELO_TERM_KEY_HOME, 0},
    {"\x1b[2~", 0, false, 4, K, VELO_TERM_KEY_INSERT, 0},
    {"\x1b[3~", 0, false, 4, K, VELO_TERM_KEY_DELETE, 0},
    {"\x1b[3;5~", 0, false, 6, K, VELO_TERM_KEY_DELETE, M_CTRL},
    {"\x1b[4~", 0, false, 4, K, VELO_TERM_KEY_END, 0},
    {"\x1b[5~", 0, false, 4, K, VELO_TERM_KEY_PAGE_UP, 0},
    {"\x1b[6~", 0, false, 4, K, VELO_TERM_KEY_PAGE_DOWN, 0},
    {"\x1b[7~", 0, false, 4, K, VELO_TERM_KEY_HOME, 0},
    {"\x1b[8~", 0, false, 4, K, VELO_TERM_KEY_END, 0},
    {"\x1b[11~", 0, false, 5, K, VELO_TERM_KEY_F1, 0},
    {"\x1b[15~", 0, false, 5, K, VELO_TERM_KEY_F1 + 4, 0},
    {"\x1b[17~", 0, false, 5, K, VELO_TERM_KEY_F1 + 5, 0},
    {"\x1b[21~", 0, false, 5, K, VELO_TERM_KEY_F1 + 9, 0},
    {"\x1b[23~", 0, false, 5, K, VELO_TERM_KEY_F1 + 10, 0},
    {"\x1b[24;2~", 0, false, 7, K, VELO_TERM_KEY_F1 + 11, M_SHIFT},
    {"\x1b[34~", 0, false, 5, K, VELO_TERM_KEY_F1 + 19, 0},
    {"\x1b[1;2P", 0, false, 6, K, VELO_TERM_KEY_F1, M_SHIFT},
    {"\x1b[99~", 0, false, 5, N, 0, 0},
    /* unknown sequences are consumed whole, never keys */
    {"\x1b[?1;2c", 0, false, 7, N, 0, 0},
    {"\x1b[5n", 0, false, 4, N, 0, 0},
    {"\x1b[201~", 0, false, 6, N, 0, 0},
};

static void
test_decoder_rows(void)
{
    for (size_t i = 0; i < sizeof(g_rows) / sizeof(g_rows[0]); i++) {
        const decode_row_t *r = &g_rows[i];
        size_t len = r->len != 0 ? r->len : strlen(r->bytes);
        velo_term_decoder_t dec = {false};
        velo_term_event_t ev;
        memset(&ev, 0xab, sizeof(ev));
        size_t used = velo_term_decode(&dec, (const uint8_t *)r->bytes, len,
                                       r->final, &ev);
        char msg[64];
        (void)snprintf(msg, sizeof(msg), "row %zu", i);
        TEST_ASSERT_EQUAL_size_t_MESSAGE(r->used, used, msg);
        if (used == 0) {
            continue;
        }
        TEST_ASSERT_EQUAL_INT_MESSAGE(r->kind, ev.kind, msg);
        if (r->kind == K) {
            TEST_ASSERT_EQUAL_INT64_MESSAGE(r->code, ev.code, msg);
            TEST_ASSERT_EQUAL_INT_MESSAGE(r->mods, ev.mods, msg);
        }
    }
}

static void
test_decoder_focus_and_mouse(void)
{
    velo_term_decoder_t dec = {false};
    velo_term_event_t ev;
    TEST_ASSERT_EQUAL_size_t(
        3, velo_term_decode(&dec, (const uint8_t *)"\x1b[I", 3, false, &ev));
    TEST_ASSERT_EQUAL_INT(VELO_TERM_EV_FOCUS, ev.kind);
    TEST_ASSERT_EQUAL_INT64(1, ev.code);
    TEST_ASSERT_EQUAL_size_t(
        3, velo_term_decode(&dec, (const uint8_t *)"\x1b[O", 3, false, &ev));
    TEST_ASSERT_EQUAL_INT64(0, ev.code);

    static const struct {
        const char *s;
        int kind, button, mods;
        int64_t col, row;
    } m[] = {
        {"\x1b[<0;5;7M", VELO_TERM_MOUSE_PRESS, 0, 0, 4, 6},
        {"\x1b[<2;1;1m", VELO_TERM_MOUSE_RELEASE, 2, 0, 0, 0},
        {"\x1b[<32;10;3M", VELO_TERM_MOUSE_DRAG, 0, 0, 9, 2},
        {"\x1b[<35;10;3M", VELO_TERM_MOUSE_MOVE, -1, 0, 9, 2},
        {"\x1b[<64;2;2M", VELO_TERM_MOUSE_SCROLL_UP, -1, 0, 1, 1},
        {"\x1b[<65;2;2M", VELO_TERM_MOUSE_SCROLL_DOWN, -1, 0, 1, 1},
        {"\x1b[<20;3;4M", VELO_TERM_MOUSE_PRESS, 0,
         VELO_TERM_MOD_SHIFT | VELO_TERM_MOD_CTRL, 2, 3},
    };
    for (size_t i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
        size_t len = strlen(m[i].s);
        TEST_ASSERT_EQUAL_size_t(
            len,
            velo_term_decode(&dec, (const uint8_t *)m[i].s, len, false, &ev));
        TEST_ASSERT_EQUAL_INT(VELO_TERM_EV_MOUSE, ev.kind);
        TEST_ASSERT_EQUAL_INT(m[i].kind, ev.mouse_kind);
        TEST_ASSERT_EQUAL_INT(m[i].button, ev.button);
        TEST_ASSERT_EQUAL_INT(m[i].mods, ev.mods);
        TEST_ASSERT_EQUAL_INT64(m[i].col, ev.col);
        TEST_ASSERT_EQUAL_INT64(m[i].row, ev.row);
    }
    /* A report with a zero coordinate is malformed: dropped. */
    TEST_ASSERT_EQUAL_size_t(
        9,
        velo_term_decode(&dec, (const uint8_t *)"\x1b[<0;0;7M", 9, false, &ev));
    TEST_ASSERT_EQUAL_INT(VELO_TERM_EV_NONE, ev.kind);
}

/* Decodes all of @p s, possibly in runs, and returns the paste text and the
 * key events after it as one string. */
static void
decode_all(velo_term_decoder_t *dec, const char *s, size_t len, char *out,
           size_t cap)
{
    size_t off = 0;
    out[0] = '\0';
    while (off < len) {
        velo_term_event_t ev;
        size_t n = velo_term_decode(dec, (const uint8_t *)s + off, len - off,
                                    true, &ev);
        TEST_ASSERT_NOT_EQUAL(0, n);
        char frame[VELO_TERM_FRAME_MAX];
        size_t f = velo_term_event_format(&ev, frame, sizeof(frame));
        size_t have = strlen(out);
        if (f > 0 && have + f + 2 <= cap) {
            memcpy(out + have, frame, f);
            out[have + f] = '|';
            out[have + f + 1] = '\0';
        }
        off += n;
    }
}

static void
test_decoder_bracketed_paste(void)
{
    velo_term_decoder_t dec = {false};
    char out[256];
    const char *s = "\x1b[200~hi \x1b[A there\x1b[201~x";
    decode_all(&dec, s, strlen(s), out, sizeof(out));
    /* An escape inside a paste is text; the key after it is a key. */
    TEST_ASSERT_EQUAL_STRING("p hi \x1b[A there|k 120 0|", out);
    TEST_ASSERT_FALSE(dec.in_paste);

    /* A marker cut by the end of the input waits for its rest. */
    velo_term_decoder_t d2 = {true};
    velo_term_event_t ev;
    TEST_ASSERT_EQUAL_size_t(
        3, velo_term_decode(&d2, (const uint8_t *)"abc\x1b[20", 7, false, &ev));
    TEST_ASSERT_EQUAL_INT(VELO_TERM_EV_PASTE, ev.kind);
    TEST_ASSERT_EQUAL_size_t(3, ev.text_len);
    TEST_ASSERT_EQUAL_size_t(
        0, velo_term_decode(&d2, (const uint8_t *)"\x1b[20", 4, false, &ev));
    TEST_ASSERT_EQUAL_size_t(
        6, velo_term_decode(&d2, (const uint8_t *)"\x1b[201~", 6, false, &ev));
    TEST_ASSERT_FALSE(d2.in_paste);

    /* A paste longer than a frame comes in runs a frame holds. */
    enum { RUN = VELO_TERM_FRAME_MAX * 2 };
    static char big[RUN + 16];
    static const char start[] = "\x1b[200~";
    static const char stop[] = "\x1b[201~";
    memcpy(big, start, sizeof(start));
    memset(big + 6, 'z', RUN);
    memcpy(big + 6 + RUN, stop, sizeof(stop));
    size_t len = 12 + RUN;
    velo_term_decoder_t d3 = {false};
    size_t off = 0;
    size_t text = 0;
    int runs = 0;
    while (off < len) {
        size_t n = velo_term_decode(&d3, (const uint8_t *)big + off, len - off,
                                    true, &ev);
        TEST_ASSERT_NOT_EQUAL(0, n);
        if (ev.kind == VELO_TERM_EV_PASTE) {
            char frame[VELO_TERM_FRAME_MAX];
            TEST_ASSERT_NOT_EQUAL(
                0, velo_term_event_format(&ev, frame, sizeof(frame)));
            text += ev.text_len;
            runs++;
        }
        off += n;
    }
    TEST_ASSERT_EQUAL_size_t(RUN, text);
    TEST_ASSERT_EQUAL_INT(3, runs);
}

static void
test_event_format(void)
{
    velo_term_event_t ev;
    char out[64];
    memset(&ev, 0, sizeof(ev));
    ev.kind = VELO_TERM_EV_KEY;
    ev.code = VELO_TERM_KEY_F1;
    ev.mods = 5;
    velo_term_event_format(&ev, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("k 1114144 5", out);
    ev.kind = VELO_TERM_EV_RESIZE;
    ev.col = 80;
    ev.row = 24;
    velo_term_event_format(&ev, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("r 80 24", out);
    ev.kind = VELO_TERM_EV_MOUSE;
    ev.mouse_kind = VELO_TERM_MOUSE_DRAG;
    ev.button = 1;
    ev.col = 3;
    ev.row = 4;
    ev.mods = 2;
    velo_term_event_format(&ev, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("m 3 1 3 4 2", out);
    ev.kind = VELO_TERM_EV_FOCUS;
    ev.code = 0;
    velo_term_event_format(&ev, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("f 0", out);
    ev.kind = VELO_TERM_EV_NONE;
    TEST_ASSERT_EQUAL_size_t(0, velo_term_event_format(&ev, out, sizeof(out)));
    ev.kind = VELO_TERM_EV_PASTE;
    ev.text = (const uint8_t *)"0123456789";
    ev.text_len = 10;
    TEST_ASSERT_EQUAL_size_t(0, velo_term_event_format(&ev, out, 12));
    TEST_ASSERT_EQUAL_size_t(12, velo_term_event_format(&ev, out, 13));
    TEST_ASSERT_EQUAL_STRING("p 0123456789", out);
}

/* ---- the colour policy ------------------------------------------------- */

static void
test_color_policy(void)
{
    /* NO_COLOR wins over everything; empty is unset. */
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_NONE,
        velo_term_color_policy(1, "1", "3", "xterm-256color", "truecolor", 1));
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_ANSI256,
        velo_term_color_policy(1, "", NULL, "xterm-256color", NULL, 0));
    /* FORCE_COLOR sets a level off a terminal and above TERM. */
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_TRUECOLOR,
        velo_term_color_policy(0, NULL, "3", NULL, NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_BASIC,
        velo_term_color_policy(0, NULL, "1", "dumb", NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_BASIC,
        velo_term_color_policy(0, NULL, "true", NULL, NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_NONE,
        velo_term_color_policy(1, NULL, "0", "xterm", NULL, 0));
    /* No terminal, TERM=dumb: none. */
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_NONE,
        velo_term_color_policy(0, NULL, NULL, "xterm-256color", NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_NONE,
        velo_term_color_policy(1, NULL, NULL, "dumb", "truecolor", 0));
    /* COLORTERM, then 256color, then plain BASIC. */
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_TRUECOLOR,
        velo_term_color_policy(1, NULL, NULL, "xterm", "24bit", 0));
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_ANSI256,
        velo_term_color_policy(1, NULL, NULL, "screen-256color", NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_BASIC,
        velo_term_color_policy(1, NULL, NULL, "vt100", NULL, 0));
    /* No TERM: a Windows console with VT is truecolor, else none. */
    TEST_ASSERT_EQUAL_INT64(
        VELO_TERM_COLOR_TRUECOLOR,
        velo_term_color_policy(1, NULL, NULL, NULL, NULL, 1));
    TEST_ASSERT_EQUAL_INT64(VELO_TERM_COLOR_NONE,
                            velo_term_color_policy(1, NULL, NULL, "", NULL, 0));
}

/* ---- display width ----------------------------------------------------- */

static void
test_display_width_classes(void)
{
    static const struct {
        int64_t cp;
        int64_t w;
    } rows[] = {
        {'a', 1},     {0x00, 0},    {0x1b, 0},     {0x7f, 0},    {0x9f, 0},
        {0xa0, 1},    {0xad, 1},    {0x0301, 0},   {0x0488, 0},  {0x1160, 0},
        {0x11ff, 0},  {0xd7b0, 0},  {0x200b, 0},   {0x200d, 0},  {0xfe0f, 0},
        {0xe0100, 0}, {0x1100, 2},  {0x3042, 2},   {0x4e2d, 2},  {0xac00, 2},
        {0xff01, 2},  {0x1f600, 2}, {0x1f981, 2},  {0x20000, 2}, {0x00e9, 1},
        {0x0416, 1},  {0x1f1fa, 1}, {0x10ffff, 1}, {-1, 0},      {0x110000, 0},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        char msg[32];
        (void)snprintf(msg, sizeof(msg), "U+%04llX", (long long)rows[i].cp);
        TEST_ASSERT_EQUAL_INT64_MESSAGE(rows[i].w, velo_term_width(rows[i].cp),
                                        msg);
    }
    TEST_ASSERT_EQUAL_INT64(6, velo_term_text_width("a\xe4\xb8\xad"
                                                    "\xf0\x9f\x98\x80"
                                                    "e\xcc\x81"));
    TEST_ASSERT_EQUAL_INT64(1, velo_term_text_width("x\xff"));
    TEST_ASSERT_EQUAL_INT64(0, velo_term_text_width(""));
    TEST_ASSERT_EQUAL_STRING("16.0.0", velo_term_unicode_version());
}

/* ---- the exit-restore table -------------------------------------------- */

static int g_order[8];
static int g_calls;

static void
restore_a(void)
{
    g_order[g_calls++] = 1;
}

static void
restore_b(void)
{
    g_order[g_calls++] = 2;
}

static void
test_exit_restore_runs_each_once_last_first(void)
{
    TEST_ASSERT_TRUE(velo_exit_restore_add(restore_a));
    TEST_ASSERT_TRUE(velo_exit_restore_add(restore_b));
    TEST_ASSERT_TRUE(velo_exit_restore_add(restore_a));
    g_calls = 0;
    velo_exit_restore_run();
    TEST_ASSERT_EQUAL_INT(2, g_calls);
    TEST_ASSERT_EQUAL_INT(2, g_order[0]);
    TEST_ASSERT_EQUAL_INT(1, g_order[1]);
}

/* ---- a real terminal --------------------------------------------------- */

#if !defined(_WIN32)

/* A pseudo-terminal standing in for stdin and stdout; the real ones are kept
 * to put back, so Unity still reports. */
typedef struct {
    int master;
    int slave;
    int saved_in;
    int saved_out;
} pty_t;

static bool
pty_open(pty_t *p)
{
    p->master = posix_openpt(O_RDWR | O_NOCTTY);
    if (p->master < 0 || grantpt(p->master) != 0 || unlockpt(p->master) != 0) {
        return false;
    }
    const char *name = ptsname(p->master);
    p->slave = name != NULL ? open(name, O_RDWR | O_NOCTTY) : -1;
    if (p->slave < 0) {
        return false;
    }
    (void)fflush(stdout);
    p->saved_in = dup(0);
    p->saved_out = dup(1);
    if (p->saved_in < 0 || p->saved_out < 0) {
        return false;
    }
    (void)dup2(p->slave, 0);
    (void)dup2(p->slave, 1);
    return true;
}

static void
pty_close(pty_t *p)
{
    (void)fflush(stdout);
    (void)dup2(p->saved_in, 0);
    (void)dup2(p->saved_out, 1);
    close(p->saved_in);
    close(p->saved_out);
    close(p->slave);
    close(p->master);
}

/* What the terminal was sent, read off the master within @p ms. */
static size_t
pty_read(pty_t *p, char *buf, size_t cap, int ms)
{
    size_t got = 0;
    struct pollfd pf = {p->master, POLLIN, 0};
    while (got + 1 < cap && poll(&pf, 1, ms) > 0) {
        ssize_t n = read(p->master, buf + got, cap - 1 - got);
        if (n <= 0) {
            break;
        }
        got += (size_t)n;
        ms = 50;
    }
    buf[got] = '\0';
    return got;
}

static void
test_raw_and_screen_modes_on_a_pty(void)
{
    pty_t p;
    if (!pty_open(&p)) {
        TEST_IGNORE_MESSAGE("no pseudo-terminal");
    }
    struct termios before;
    TEST_ASSERT_EQUAL_INT(0, tcgetattr(p.slave, &before));
    TEST_ASSERT_TRUE(before.c_lflag & ICANON);
    int is_tty_in = velo_term_isatty(0);
    int is_tty_out = velo_term_isatty(1);
    int64_t set = velo_term_mode(VELO_TERM_RAW | VELO_TERM_ALT_SCREEN |
                                 VELO_TERM_HIDE_CURSOR | VELO_TERM_PASTE);
    struct termios raw;
    (void)tcgetattr(p.slave, &raw);
    char sent[256];
    pty_read(&p, sent, sizeof(sent), 500);
    int64_t modes = velo_term_modes();
    velo_term_restore();
    struct termios after;
    (void)tcgetattr(p.slave, &after);
    char left[256];
    pty_read(&p, left, sizeof(left), 500);
    int64_t modes_after = velo_term_modes();
    pty_close(&p);

    TEST_ASSERT_EQUAL_INT(1, is_tty_in);
    TEST_ASSERT_EQUAL_INT(1, is_tty_out);
    TEST_ASSERT_EQUAL_INT64(VELO_TERM_RAW | VELO_TERM_ALT_SCREEN |
                                VELO_TERM_HIDE_CURSOR | VELO_TERM_PASTE,
                            set);
    TEST_ASSERT_EQUAL_INT64(set, modes);
    TEST_ASSERT_FALSE(raw.c_lflag & (ICANON | ECHO | ISIG));
    /* No XON/XOFF: Ctrl-S and Ctrl-Q reach the program (the editor's save). */
    TEST_ASSERT_FALSE(raw.c_iflag & IXON);
    TEST_ASSERT_TRUE(raw.c_oflag & OPOST);
    TEST_ASSERT_EQUAL_STRING("\x1b[?1049h\x1b[?25l\x1b[?2004h", sent);
    TEST_ASSERT_EQUAL_STRING("\x1b[?2004l\x1b[?25h\x1b[?1049l", left);
    TEST_ASSERT_EQUAL_INT64(0, modes_after);
    /* PENDIN is the kernel's own note (input left to reprint), which macOS
     * raises on the way back to canonical mode: not a mode anyone set. */
    TEST_ASSERT_EQUAL_UINT(before.c_lflag & ~TERM_KERNEL_LFLAGS,
                           after.c_lflag & ~TERM_KERNEL_LFLAGS);
    TEST_ASSERT_EQUAL_UINT(before.c_iflag, after.c_iflag);
}

static void
test_a_mode_change_moves_only_the_difference(void)
{
    pty_t p;
    if (!pty_open(&p)) {
        TEST_IGNORE_MESSAGE("no pseudo-terminal");
    }
    char a[128];
    char b[128];
    char c[128];
    (void)velo_term_mode(VELO_TERM_ALT_SCREEN);
    pty_read(&p, a, sizeof(a), 500);
    (void)velo_term_mode(VELO_TERM_ALT_SCREEN | VELO_TERM_MOUSE);
    pty_read(&p, b, sizeof(b), 500);
    (void)velo_term_mode(VELO_TERM_MOUSE);
    pty_read(&p, c, sizeof(c), 500);
    velo_term_restore();
    char d[128];
    pty_read(&p, d, sizeof(d), 500);
    pty_close(&p);
    TEST_ASSERT_EQUAL_STRING("\x1b[?1049h", a);
    TEST_ASSERT_EQUAL_STRING("\x1b[?1000h\x1b[?1002h\x1b[?1006h", b);
    TEST_ASSERT_EQUAL_STRING("\x1b[?1049l", c);
    TEST_ASSERT_EQUAL_STRING("\x1b[?1006l\x1b[?1002l\x1b[?1000l", d);
}

static void
test_screen_modes_need_a_terminal_on_stdout(void)
{
    int devnull = open("/dev/null", O_WRONLY);
    (void)fflush(stdout);
    int saved = dup(1);
    TEST_ASSERT_TRUE(devnull >= 0 && saved >= 0);
    (void)dup2(devnull, 1);
    int64_t r = velo_term_mode(VELO_TERM_ALT_SCREEN);
    int tty = velo_term_isatty(1);
    (void)dup2(saved, 1);
    close(saved);
    close(devnull);
    TEST_ASSERT_EQUAL_INT64(-1, r);
    TEST_ASSERT_EQUAL_INT(0, tty);
    TEST_ASSERT_EQUAL_INT64(0, velo_term_modes());
}

/* The runtime's diagnostics on the terminal wait out the alternate screen: a
 * line would scroll it under a full-screen program. They come out after its
 * leave sequence, on a leave and on the restore; to a stream that is not the
 * terminal they are written at once. */
static void
test_diagnostics_wait_out_the_alternate_screen(void)
{
    pty_t p;
    if (!pty_open(&p)) {
        TEST_IGNORE_MESSAGE("no pseudo-terminal");
    }
    FILE *saved_log = g_velo_log_stream;
    velo_log_level_t saved_level = g_velo_log_level;
    g_velo_log_level = VELO_LOG_LEVEL_WARNING;
    g_velo_log_stream = stdout;
    char on[256];
    char left[1024];
    char on2[256];
    char restored[1024];
    char direct[1024];
    (void)velo_term_mode(VELO_TERM_ALT_SCREEN);
    VELO_WARNING("held while on the screen");
    pty_read(&p, on, sizeof(on), 300);
    (void)velo_term_mode(0);
    pty_read(&p, left, sizeof(left), 500);
    (void)velo_term_mode(VELO_TERM_ALT_SCREEN);
    VELO_WARNING("held until the restore");
    pty_read(&p, on2, sizeof(on2), 300);
    velo_term_restore();
    pty_read(&p, restored, sizeof(restored), 500);
    FILE *file = tmpfile();
    g_velo_log_stream = file;
    (void)velo_term_mode(VELO_TERM_ALT_SCREEN);
    VELO_WARNING("to a file");
    long at = file != NULL ? ftell(file) : -1;
    velo_term_restore();
    pty_read(&p, direct, sizeof(direct), 300);
    g_velo_log_stream = saved_log;
    g_velo_log_level = saved_level;
    if (file != NULL) {
        (void)fclose(file);
    }
    pty_close(&p);
    TEST_ASSERT_EQUAL_STRING("\x1b[?1049h", on);
    TEST_ASSERT_EQUAL_INT(0, strncmp(left, "\x1b[?1049l", 8));
    TEST_ASSERT_NOT_NULL(strstr(left + 8, "[WARN] "));
    TEST_ASSERT_NOT_NULL(strstr(left + 8, "held while on the screen"));
    TEST_ASSERT_EQUAL_STRING("\x1b[?1049h", on2);
    TEST_ASSERT_EQUAL_INT(0, strncmp(restored, "\x1b[?1049l", 8));
    TEST_ASSERT_NOT_NULL(strstr(restored + 8, "held until the restore"));
    TEST_ASSERT_TRUE(at > 0);
    TEST_ASSERT_EQUAL_STRING("\x1b[?1049h\x1b[?1049l", direct);
}

/* The next frame on @p sock within @p ms, NUL-terminated; "" for none. */
static void
recv_frame(int sock, char *buf, size_t cap, int ms)
{
    struct pollfd pf = {sock, POLLIN, 0};
    uint32_t len = 0;
    buf[0] = '\0';
    if (poll(&pf, 1, ms) <= 0 ||
        velo_ipc_recv_frame(sock, buf, (uint32_t)cap - 1, &len) != 1) {
        return;
    }
    buf[len] = '\0';
}

static void
test_the_pump_sends_keys_and_resizes(void)
{
    pty_t p;
    if (!pty_open(&p)) {
        TEST_IGNORE_MESSAGE("no pseudo-terminal");
    }
    struct winsize ws = {30, 100, 0, 0};
    (void)ioctl(p.master, TIOCSWINSZ, &ws);
    int64_t id = velo_term_input_open();
    int64_t second = velo_term_input_open();
    int sock = id >= 0 ? velo_subprocess_take(id, velo_term_input_slot()) : -1;
    velo_subprocess_free(id);
    char f1[64];
    char f2[64];
    char f3[64];
    char f4[64];
    char f5[64];
    (void)velo_term_mode(VELO_TERM_RAW);
    (void)write(p.master, "q\x1b[A\x1b", 5);
    recv_frame(sock, f1, sizeof(f1), 2000);
    recv_frame(sock, f2, sizeof(f2), 2000);
    recv_frame(sock, f3, sizeof(f3), 2000); /* the lone ESC, after its wait */
    struct winsize ws2 = {40, 120, 0, 0};
    (void)ioctl(p.master, TIOCSWINSZ, &ws2);
    (void)raise(SIGWINCH);
    recv_frame(sock, f4, sizeof(f4), 2000);
    velo_term_input_close();
    recv_frame(sock, f5, sizeof(f5), 2000);
    char eof = 0;
    ssize_t end = read(sock, &eof, 1);
    velo_term_restore();
    velo_ipc_close(sock);
    pty_close(&p);
    TEST_ASSERT_TRUE(id >= 0);
    TEST_ASSERT_EQUAL_INT64(-1, second);
    TEST_ASSERT_EQUAL_STRING("k 113 0", f1);
    TEST_ASSERT_EQUAL_STRING("k 1114113 0", f2);
    TEST_ASSERT_EQUAL_STRING("k 1114126 0", f3);
    TEST_ASSERT_EQUAL_STRING("r 120 40", f4);
    TEST_ASSERT_EQUAL_STRING("", f5);
    TEST_ASSERT_EQUAL_INT(0, (int)end);
}

/* The cursor moves at the VT escapes on a terminal unless TERM is dumb, and
 * never off one. */
static void
test_vt_needs_a_terminal_not_dumb(void)
{
    pty_t p;
    if (!pty_open(&p)) {
        TEST_IGNORE_MESSAGE("no pseudo-terminal");
    }
    const char *was = getenv("TERM");
    char saved[64] = "";
    if (was != NULL) {
        (void)snprintf(saved, sizeof(saved), "%s", was);
    }
    (void)setenv("TERM", "xterm", 1);
    int vt = velo_term_vt(1);
    (void)setenv("TERM", "dumb", 1);
    int dumb = velo_term_vt(1);
    (void)unsetenv("TERM");
    int unset = velo_term_vt(1);
    pty_close(&p);
    int pipe_fds[2];
    int off_tty = -1;
    int out = dup(1);
    if (out >= 0 && pipe(pipe_fds) == 0) {
        (void)fflush(stdout);
        (void)dup2(pipe_fds[1], 1);
        (void)setenv("TERM", "xterm", 1);
        off_tty = velo_term_vt(1);
        (void)dup2(out, 1);
        close(pipe_fds[0]);
        close(pipe_fds[1]);
    }
    if (out >= 0) {
        close(out);
    }
    if (was != NULL) {
        (void)setenv("TERM", saved, 1);
    } else {
        (void)unsetenv("TERM");
    }
    TEST_ASSERT_EQUAL_INT(1, vt);
    TEST_ASSERT_EQUAL_INT(0, dumb);
    TEST_ASSERT_EQUAL_INT(1, unset);
    TEST_ASSERT_EQUAL_INT(0, off_tty);
}

/* A one-line pump ends after its Enter, unasked, and leaves what was typed
 * after it on the terminal for the next reader: the shell's prompt, then the
 * program a line runs. */
static void
test_a_one_line_pump_leaves_the_rest(void)
{
    pty_t p;
    if (!pty_open(&p)) {
        TEST_IGNORE_MESSAGE("no pseudo-terminal");
    }
    (void)velo_term_mode(VELO_TERM_RAW);
    (void)write(p.master, "ab\rcd", 5);
    int64_t id = velo_term_input_open_line(1);
    int sock = id >= 0 ? velo_subprocess_take(id, velo_term_input_slot()) : -1;
    velo_subprocess_free(id);
    char f1[64];
    char f2[64];
    char f3[64];
    char f4[64];
    recv_frame(sock, f1, sizeof(f1), 2000);
    recv_frame(sock, f2, sizeof(f2), 2000);
    recv_frame(sock, f3, sizeof(f3), 2000);
    recv_frame(sock, f4, sizeof(f4), 2000);
    struct pollfd pf = {sock, POLLIN, 0};
    char eof = 0;
    ssize_t end = poll(&pf, 1, 2000) > 0 ? read(sock, &eof, 1) : -1;
    char rest[8] = {0};
    pf = (struct pollfd){p.slave, POLLIN, 0};
    ssize_t left = poll(&pf, 1, 2000) > 0 ? read(p.slave, rest, 7) : -1;
    velo_term_restore();
    velo_ipc_close(sock);
    pty_close(&p);
    TEST_ASSERT_TRUE(id >= 0);
    TEST_ASSERT_EQUAL_STRING("k 97 0", f1);
    TEST_ASSERT_EQUAL_STRING("k 98 0", f2);
    TEST_ASSERT_EQUAL_STRING("k 1114124 0", f3);
    TEST_ASSERT_EQUAL_STRING("", f4);
    TEST_ASSERT_EQUAL_INT(0, (int)end);
    TEST_ASSERT_EQUAL_INT(2, (int)left);
    TEST_ASSERT_EQUAL_STRING("cd", rest);
}

#else /* _WIN32 */

/* A console of our own: a copy of this binary run with --hold owns it, hidden,
 * and this process attaches (test_console_render's way, which wine runs). */
static char g_self[MAX_PATH];
static HANDLE g_job;
static PROCESS_INFORMATION g_holder;

static bool
console_attach(void)
{
    g_job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit;
    memset(&limit, 0, sizeof(limit));
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    (void)SetInformationJobObject(g_job, JobObjectExtendedLimitInformation,
                                  &limit, sizeof(limit));
    char hold[MAX_PATH + 16];
    (void)snprintf(hold, sizeof(hold), "\"%s\" --hold", g_self);
    STARTUPINFOA si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    if (!CreateProcessA(NULL, hold, NULL, NULL, FALSE,
                        CREATE_NEW_CONSOLE | CREATE_SUSPENDED, NULL, NULL, &si,
                        &g_holder)) {
        return false;
    }
    (void)AssignProcessToJobObject(g_job, g_holder.hProcess);
    (void)ResumeThread(g_holder.hThread);
    (void)fflush(stdout);
    (void)FreeConsole();
    for (int i = 0; i < 100; i++) {
        if (AttachConsole(g_holder.dwProcessId)) {
            return true;
        }
        Sleep(20);
    }
    return false;
}

static void
console_detach(void)
{
    (void)FreeConsole();
    CloseHandle(g_job); /* ends the holder */
    WaitForSingleObject(g_holder.hProcess, 5000);
    CloseHandle(g_holder.hThread);
    CloseHandle(g_holder.hProcess);
}

static HANDLE
console_open(const char *name)
{
    return CreateFileA(name, GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       0, NULL);
}

static INPUT_RECORD
key_record(WORD vk, WCHAR c, DWORD state)
{
    INPUT_RECORD r;
    memset(&r, 0, sizeof(r));
    r.EventType = KEY_EVENT;
    r.Event.KeyEvent.bKeyDown = TRUE;
    r.Event.KeyEvent.wRepeatCount = 1;
    r.Event.KeyEvent.wVirtualKeyCode = vk;
    r.Event.KeyEvent.uChar.UnicodeChar = c;
    r.Event.KeyEvent.dwControlKeyState = state;
    return r;
}

/* The next frame within 3 s; "" for none or the end. */
static void
recv_frame(int sock, char *buf, size_t cap)
{
    uint32_t len = 0;
    buf[0] = '\0';
    if (velo_ipc_recv_frame(sock, buf, (uint32_t)cap - 1, &len) == 1) {
        buf[len] = '\0';
    }
}

static void
test_raw_mode_and_the_pump_on_a_console(void)
{
    if (!console_attach()) {
        console_detach();
        TEST_IGNORE_MESSAGE("no console to attach to");
    }
    HANDLE in = console_open("CONIN$");
    DWORD before = 0;
    if (in == INVALID_HANDLE_VALUE || !GetConsoleMode(in, &before)) {
        console_detach();
        TEST_IGNORE_MESSAGE("no console input to set a mode on");
    }
    int64_t set = velo_term_mode(VELO_TERM_RAW);
    DWORD raw = 0;
    (void)GetConsoleMode(in, &raw);

    int64_t id = velo_term_input_open();
    int sock = id >= 0 ? velo_subprocess_take(id, velo_term_input_slot()) : -1;
    velo_subprocess_free(id);
    DWORD ms = 3000;
    (void)setsockopt((SOCKET)sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms,
                     sizeof(ms));
    INPUT_RECORD recs[4];
    recs[0] = key_record('Q', L'q', 0);
    recs[1] = key_record(VK_UP, 0, 0);
    recs[2] = key_record(VK_F5, 0, LEFT_CTRL_PRESSED);
    memset(&recs[3], 0, sizeof(recs[3]));
    recs[3].EventType = WINDOW_BUFFER_SIZE_EVENT;
    recs[3].Event.WindowBufferSizeEvent.dwSize.X = 77;
    recs[3].Event.WindowBufferSizeEvent.dwSize.Y = 22;
    DWORD wrote = 0;
    (void)WriteConsoleInputW(in, recs, 4, &wrote);
    char f1[64];
    char f2[64];
    char f3[64];
    char f4[64];
    char f5[64];
    recv_frame(sock, f1, sizeof(f1));
    recv_frame(sock, f2, sizeof(f2));
    recv_frame(sock, f3, sizeof(f3));
    recv_frame(sock, f4, sizeof(f4));
    velo_term_input_close();
    recv_frame(sock, f5, sizeof(f5));
    velo_ipc_close(sock);

    velo_term_restore();
    DWORD after = 0;
    (void)GetConsoleMode(in, &after);
    CloseHandle(in);
    console_detach();

    TEST_ASSERT_EQUAL_INT64(VELO_TERM_RAW, set);
    TEST_ASSERT_EQUAL_UINT32(0, raw & (ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT |
                                       ENABLE_PROCESSED_INPUT));
    TEST_ASSERT_TRUE(raw & ENABLE_WINDOW_INPUT);
    TEST_ASSERT_EQUAL_UINT32(before, after);
    TEST_ASSERT_TRUE(id >= 0);
    TEST_ASSERT_EQUAL_UINT32(4, wrote);
    TEST_ASSERT_EQUAL_STRING("k 113 0", f1);
    TEST_ASSERT_EQUAL_STRING("k 1114113 0", f2);
    TEST_ASSERT_EQUAL_STRING("k 1114148 4", f3);
    TEST_ASSERT_EQUAL_CHAR('r', f4[0]);
    TEST_ASSERT_EQUAL_STRING("", f5);
}

#endif

int
main(int argc, char **argv)
{
#if defined(_WIN32)
    if (argc > 1 && strcmp(argv[1], "--hold") == 0) {
        Sleep(60000); /* the console's owner, until the job ends it */
        return 0;
    }
    DWORD self = GetModuleFileNameA(NULL, g_self, sizeof(g_self));
    if (self == 0 || self >= sizeof(g_self)) {
        return 1;
    }
#else
    (void)argc;
    (void)argv;
#endif
    UNITY_BEGIN();
    RUN_TEST(test_decoder_rows);
    RUN_TEST(test_decoder_focus_and_mouse);
    RUN_TEST(test_decoder_bracketed_paste);
    RUN_TEST(test_event_format);
    RUN_TEST(test_color_policy);
    RUN_TEST(test_display_width_classes);
    RUN_TEST(test_exit_restore_runs_each_once_last_first);
#if !defined(_WIN32)
    RUN_TEST(test_raw_and_screen_modes_on_a_pty);
    RUN_TEST(test_a_mode_change_moves_only_the_difference);
    RUN_TEST(test_screen_modes_need_a_terminal_on_stdout);
    RUN_TEST(test_diagnostics_wait_out_the_alternate_screen);
    RUN_TEST(test_the_pump_sends_keys_and_resizes);
    RUN_TEST(test_a_one_line_pump_leaves_the_rest);
    RUN_TEST(test_vt_needs_a_terminal_not_dumb);
#else
    RUN_TEST(test_raw_mode_and_the_pump_on_a_console);
#endif
    return UNITY_END();
}
