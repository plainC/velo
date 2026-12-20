/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file term_decode.c
 * @brief Terminal input bytes to events, and events to wire frames
 *        (velo/term.h). Pure: no descriptor, no state beyond the decoder's.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "velo/term.h"

#define ESC 0x1b

/* A CSI longer than this is no key: it is dropped whole. */
#define CSI_MAX 32
#define CSI_PARAMS 4

static const uint8_t g_paste_end[] = {ESC, '[', '2', '0', '1', '~'};
#define PASTE_END_LEN sizeof(g_paste_end)

/* Room for a paste run in one frame: "p " and the NUL. */
#define PASTE_RUN_MAX (VELO_TERM_FRAME_MAX - 3)

static void
ev_key(velo_term_event_t *ev, int64_t code, int mods)
{
    memset(ev, 0, sizeof(*ev));
    ev->kind = VELO_TERM_EV_KEY;
    ev->code = code;
    ev->mods = mods;
}

static void
ev_drop(velo_term_event_t *ev)
{
    memset(ev, 0, sizeof(*ev));
    ev->kind = VELO_TERM_EV_NONE;
}

/* xterm's modifier parameter is 1 + the bits; 0 or 1 is none. */
static int
mods_of_param(int64_t p)
{
    if (p <= 1) {
        return 0;
    }
    return (int)((p - 1) & (VELO_TERM_MOD_SHIFT | VELO_TERM_MOD_ALT |
                            VELO_TERM_MOD_CTRL));
}

/* A C0 control or DEL as a key. */
static void
decode_control(uint8_t b, velo_term_event_t *ev)
{
    switch (b) {
    case 0x7f:
    case 0x08:
        ev_key(ev, VELO_TERM_KEY_BACKSPACE, 0);
        return;
    case 0x09:
        ev_key(ev, VELO_TERM_KEY_TAB, 0);
        return;
    case 0x0a:
    case 0x0d:
        ev_key(ev, VELO_TERM_KEY_ENTER, 0);
        return;
    case 0x00:
        ev_key(ev, ' ', VELO_TERM_MOD_CTRL);
        return;
    default:
        break;
    }
    if (b <= 0x1a) {
        ev_key(ev, 'a' + (b - 1), VELO_TERM_MOD_CTRL);
        return;
    }
    /* 0x1c..0x1f: Ctrl with \ ] ^ _ (0x1b is ESC, decoded by the caller). */
    ev_key(ev, '\\' + (b - 0x1c), VELO_TERM_MOD_CTRL);
}

/* One UTF-8 scalar; 0 when cut short, -1 when invalid. */
static int
decode_utf8(const uint8_t *buf, size_t len, int64_t *cp)
{
    uint8_t b = buf[0];
    size_t need;
    int64_t v;
    if (b < 0x80) {
        *cp = b;
        return 1;
    }
    if (b >= 0xc2 && b <= 0xdf) {
        need = 2;
        v = b & 0x1f;
    } else if (b >= 0xe0 && b <= 0xef) {
        need = 3;
        v = b & 0x0f;
    } else if (b >= 0xf0 && b <= 0xf4) {
        need = 4;
        v = b & 0x07;
    } else {
        return -1;
    }
    for (size_t i = 1; i < need; i++) {
        if (i >= len) {
            return 0;
        }
        if ((buf[i] & 0xc0) != 0x80) {
            return -1;
        }
        v = (v << 6) | (buf[i] & 0x3f);
    }
    if ((need == 3 && v < 0x800) || (need == 4 && v < 0x10000) ||
        v > 0x10ffff || (v >= 0xd800 && v <= 0xdfff)) {
        return -1;
    }
    *cp = v;
    return (int)need;
}

/* The `~` keys: CSI <n> [; mods] ~. */
static int64_t
tilde_key(int64_t n)
{
    switch (n) {
    case 1:
    case 7:
        return VELO_TERM_KEY_HOME;
    case 2:
        return VELO_TERM_KEY_INSERT;
    case 3:
        return VELO_TERM_KEY_DELETE;
    case 4:
    case 8:
        return VELO_TERM_KEY_END;
    case 5:
        return VELO_TERM_KEY_PAGE_UP;
    case 6:
        return VELO_TERM_KEY_PAGE_DOWN;
    default:
        break;
    }
    /* F1..F20 skip 16, 22, 27 and 30, as the VT220 numbered them. */
    static const int8_t fkeys[] = {11, 12, 13, 14, 15, 17, 18, 19, 20, 21,
                                   23, 24, 25, 26, 28, 29, 31, 32, 33, 34};
    for (size_t i = 0; i < sizeof(fkeys); i++) {
        if (fkeys[i] == n) {
            return VELO_TERM_KEY_F1 + (int64_t)i;
        }
    }
    return 0;
}

/* The final-letter keys shared by CSI and SS3. */
static int64_t
letter_key(uint8_t f)
{
    switch (f) {
    case 'A':
        return VELO_TERM_KEY_UP;
    case 'B':
        return VELO_TERM_KEY_DOWN;
    case 'C':
        return VELO_TERM_KEY_RIGHT;
    case 'D':
        return VELO_TERM_KEY_LEFT;
    case 'H':
        return VELO_TERM_KEY_HOME;
    case 'F':
        return VELO_TERM_KEY_END;
    case 'P':
    case 'Q':
    case 'R':
    case 'S':
        return VELO_TERM_KEY_F1 + (f - 'P');
    default:
        return 0;
    }
}

/* An SGR (1006) mouse report: CSI < b ; x ; y M|m. */
static void
decode_sgr_mouse(const int64_t *p, size_t np, uint8_t final,
                 velo_term_event_t *ev)
{
    if (np != 3 || p[1] < 1 || p[2] < 1) {
        ev_drop(ev);
        return;
    }
    int64_t b = p[0];
    memset(ev, 0, sizeof(*ev));
    ev->kind = VELO_TERM_EV_MOUSE;
    ev->col = p[1] - 1;
    ev->row = p[2] - 1;
    ev->mods = ((b & 4) ? VELO_TERM_MOD_SHIFT : 0) |
               ((b & 8) ? VELO_TERM_MOD_ALT : 0) |
               ((b & 16) ? VELO_TERM_MOD_CTRL : 0);
    int low = (int)(b & 3);
    if (b & 64) {
        ev->button = -1;
        ev->mouse_kind = VELO_TERM_MOUSE_SCROLL_UP + low;
        return;
    }
    ev->button = low == 3 ? -1 : low;
    if (b & 32) {
        ev->mouse_kind = low == 3 ? VELO_TERM_MOUSE_MOVE : VELO_TERM_MOUSE_DRAG;
        return;
    }
    ev->mouse_kind =
        final == 'm' ? VELO_TERM_MOUSE_RELEASE : VELO_TERM_MOUSE_PRESS;
}

/* CSI at buf[0..1] = ESC '['. */
static size_t
decode_csi(velo_term_decoder_t *dec, const uint8_t *buf, size_t len, bool final,
           velo_term_event_t *ev)
{
    size_t i = 2;
    bool lt = false;
    if (i < len && buf[i] == '<') {
        lt = true;
        i++;
    }
    int64_t p[CSI_PARAMS] = {0};
    size_t np = 0;
    bool have = false;
    bool bad = false;
    for (;; i++) {
        if (i >= len) {
            if (!final && len < CSI_MAX) {
                return 0;
            }
            ev_drop(ev);
            return len;
        }
        uint8_t b = buf[i];
        if (b >= '0' && b <= '9') {
            if (np < CSI_PARAMS && p[np] < 100000) {
                p[np] = p[np] * 10 + (b - '0');
            }
            have = true;
        } else if (b == ';') {
            if (np < CSI_PARAMS) {
                np++;
            }
            have = false;
        } else if (b >= 0x20 && b <= 0x3f) {
            bad = true; /* an intermediate or private marker: not a key */
        } else if (b >= 0x40 && b <= 0x7e) {
            break;
        } else {
            /* Not a CSI byte: drop what came before it. */
            ev_drop(ev);
            return i;
        }
        if (i + 1 >= CSI_MAX) {
            ev_drop(ev);
            return i + 1;
        }
    }
    uint8_t f = buf[i];
    size_t used = i + 1;
    size_t count = (have || np > 0) ? np + 1 : 0;
    if (count > CSI_PARAMS) {
        count = CSI_PARAMS;
    }
    if (bad) {
        ev_drop(ev);
        return used;
    }
    if (lt) {
        if (f == 'M' || f == 'm') {
            decode_sgr_mouse(p, count, f, ev);
        } else {
            ev_drop(ev);
        }
        return used;
    }
    int mods = count >= 2 ? mods_of_param(p[1]) : 0;
    if (f == '~') {
        if (count >= 1 && p[0] == 200) {
            dec->in_paste = true;
            ev_drop(ev);
            return used;
        }
        int64_t key = count >= 1 ? tilde_key(p[0]) : 0;
        if (key == 0) {
            ev_drop(ev);
        } else {
            ev_key(ev, key, mods);
        }
        return used;
    }
    if (f == 'Z') {
        ev_key(ev, VELO_TERM_KEY_TAB, VELO_TERM_MOD_SHIFT | mods);
        return used;
    }
    if ((f == 'I' || f == 'O') && count == 0) {
        memset(ev, 0, sizeof(*ev));
        ev->kind = VELO_TERM_EV_FOCUS;
        ev->code = f == 'I' ? 1 : 0;
        return used;
    }
    int64_t key = letter_key(f);
    if (key == 0) {
        ev_drop(ev);
    } else {
        ev_key(ev, key, mods);
    }
    return used;
}

/* Inside a bracketed paste: text up to the end marker, in runs a frame holds.
 * A marker cut by the end of @p buf ends the run before it, to wait for the
 * rest, unless nothing more comes. */
static size_t
decode_paste(velo_term_decoder_t *dec, const uint8_t *buf, size_t len,
             bool final, velo_term_event_t *ev)
{
    if (len >= PASTE_END_LEN && memcmp(buf, g_paste_end, PASTE_END_LEN) == 0) {
        dec->in_paste = false;
        ev_drop(ev);
        return PASTE_END_LEN;
    }
    size_t limit = len < PASTE_RUN_MAX ? len : PASTE_RUN_MAX;
    size_t run = 0;
    for (; run < limit; run++) {
        if (buf[run] != ESC) {
            continue;
        }
        size_t have = len - run;
        size_t cmp = have < PASTE_END_LEN ? have : PASTE_END_LEN;
        if (memcmp(buf + run, g_paste_end, cmp) == 0 &&
            (cmp == PASTE_END_LEN || !final)) {
            break;
        }
    }
    if (run == 0) {
        return 0;
    }
    memset(ev, 0, sizeof(*ev));
    ev->kind = VELO_TERM_EV_PASTE;
    ev->text = buf;
    ev->text_len = run;
    return run;
}

size_t
velo_term_decode(velo_term_decoder_t *dec, const uint8_t *buf, size_t len,
                 bool final, velo_term_event_t *ev)
{
    if (len == 0) {
        return 0;
    }
    if (dec->in_paste) {
        return decode_paste(dec, buf, len, final, ev);
    }
    uint8_t b = buf[0];
    if (b == ESC) {
        if (len == 1) {
            if (!final) {
                return 0;
            }
            ev_key(ev, VELO_TERM_KEY_ESC, 0);
            return 1;
        }
        if (buf[1] == '[') {
            return decode_csi(dec, buf, len, final, ev);
        }
        if (buf[1] == 'O') {
            if (len == 2) {
                if (!final) {
                    return 0;
                }
                ev_key(ev, 'O', VELO_TERM_MOD_ALT);
                return 2;
            }
            int64_t key =
                buf[2] == 'M' ? VELO_TERM_KEY_ENTER : letter_key(buf[2]);
            if (key == 0) {
                ev_drop(ev);
            } else {
                ev_key(ev, key, 0);
            }
            return 3;
        }
        if (buf[1] == ESC) {
            ev_key(ev, VELO_TERM_KEY_ESC, 0);
            return 1;
        }
        /* ESC then a key: that key with Alt. */
        size_t n = velo_term_decode(dec, buf + 1, len - 1, final, ev);
        if (n == 0) {
            return 0;
        }
        if (ev->kind == VELO_TERM_EV_KEY) {
            ev->mods |= VELO_TERM_MOD_ALT;
        }
        return n + 1;
    }
    if (b < 0x20 || b == 0x7f) {
        decode_control(b, ev);
        return 1;
    }
    int64_t cp = 0;
    int n = decode_utf8(buf, len, &cp);
    if (n == 0) {
        if (!final) {
            return 0;
        }
        ev_drop(ev);
        return len;
    }
    if (n < 0) {
        ev_drop(ev);
        return 1;
    }
    ev_key(ev, cp, 0);
    return (size_t)n;
}

size_t
velo_term_event_format(const velo_term_event_t *ev, char *out, size_t cap)
{
    int n = 0;
    switch (ev->kind) {
    case VELO_TERM_EV_KEY:
        n = snprintf(out, cap, "k %lld %d", (long long)ev->code, ev->mods);
        break;
    case VELO_TERM_EV_MOUSE:
        n = snprintf(out, cap, "m %d %d %lld %lld %d", ev->mouse_kind,
                     ev->button, (long long)ev->col, (long long)ev->row,
                     ev->mods);
        break;
    case VELO_TERM_EV_FOCUS:
        n = snprintf(out, cap, "f %d", ev->code != 0 ? 1 : 0);
        break;
    case VELO_TERM_EV_RESIZE:
        n = snprintf(out, cap, "r %lld %lld", (long long)ev->col,
                     (long long)ev->row);
        break;
    case VELO_TERM_EV_PASTE:
        if (ev->text_len + 3 > cap) {
            return 0;
        }
        out[0] = 'p';
        out[1] = ' ';
        memcpy(out + 2, ev->text, ev->text_len);
        out[2 + ev->text_len] = '\0';
        return 2 + ev->text_len;
    case VELO_TERM_EV_NONE:
    default:
        return 0;
    }
    if (n < 0 || (size_t)n >= cap) {
        return 0;
    }
    return (size_t)n;
}
