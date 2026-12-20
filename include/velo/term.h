/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file term.h
 * @brief The terminal layer under the `term` and `tui` stdlib modules
 *        (docs/tui-design.md).
 *
 * Every question here is about the RUNNING TASK's stdio slot
 * (velo/task_stdio.h): a task whose stdout is a pipe is not on a terminal even
 * when fd 1 is one. A mode set here is undone at exit, by `atexit` and by
 * velo/exit_restore.h, whatever ends the process.
 *
 * The `int64_t`/`int`/`const char *` signatures are the `@extern` boundary's
 * `int`/`bool`/`str` (term.velo binds them by host symbol).
 */
#ifndef VELO_TERM_H
#define VELO_TERM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** Colour levels, lowest first. */
enum {
    VELO_TERM_COLOR_NONE = 0,     /**< no SGR colour at all */
    VELO_TERM_COLOR_BASIC = 1,    /**< the 16 ANSI colours */
    VELO_TERM_COLOR_ANSI256 = 2,  /**< xterm's 256-colour palette */
    VELO_TERM_COLOR_TRUECOLOR = 3 /**< 24-bit RGB */
};

/** Mode bits for @ref velo_term_mode. */
enum {
    VELO_TERM_RAW = 1,         /**< no echo, no line editing, no ISIG */
    VELO_TERM_ALT_SCREEN = 2,  /**< the alternate screen */
    VELO_TERM_HIDE_CURSOR = 4, /**< the cursor hidden */
    VELO_TERM_MOUSE = 8,       /**< button and drag reports, SGR (1006) */
    VELO_TERM_PASTE = 16,      /**< bracketed paste (2004) */
    VELO_TERM_FOCUS = 32,      /**< focus in/out reports (1004) */
    VELO_TERM_MODES_ALL = 63
};

/** Key codes above the Unicode range; below it a code is a code point. F1 is
 *  VELO_TERM_KEY_F1, Fn is VELO_TERM_KEY_F1 + n - 1, up to F24. */
enum {
    VELO_TERM_KEY_BASE = 0x110000,
    VELO_TERM_KEY_UP = 0x110001,
    VELO_TERM_KEY_DOWN = 0x110002,
    VELO_TERM_KEY_LEFT = 0x110003,
    VELO_TERM_KEY_RIGHT = 0x110004,
    VELO_TERM_KEY_HOME = 0x110005,
    VELO_TERM_KEY_END = 0x110006,
    VELO_TERM_KEY_PAGE_UP = 0x110007,
    VELO_TERM_KEY_PAGE_DOWN = 0x110008,
    VELO_TERM_KEY_INSERT = 0x110009,
    VELO_TERM_KEY_DELETE = 0x11000a,
    VELO_TERM_KEY_BACKSPACE = 0x11000b,
    VELO_TERM_KEY_ENTER = 0x11000c,
    VELO_TERM_KEY_TAB = 0x11000d,
    VELO_TERM_KEY_ESC = 0x11000e,
    VELO_TERM_KEY_F1 = 0x110020
};

/** Modifier bits of a key or mouse event (xterm's parameter minus one). */
enum { VELO_TERM_MOD_SHIFT = 1, VELO_TERM_MOD_ALT = 2, VELO_TERM_MOD_CTRL = 4 };

/** What a decoded event is. */
typedef enum {
    VELO_TERM_EV_NONE = 0, /**< bytes consumed and dropped */
    VELO_TERM_EV_KEY,
    VELO_TERM_EV_PASTE, /**< a run of pasted text (one of several) */
    VELO_TERM_EV_MOUSE,
    VELO_TERM_EV_FOCUS,
    VELO_TERM_EV_RESIZE
} velo_term_ev_kind_t;

/** A mouse event's kind. */
enum {
    VELO_TERM_MOUSE_PRESS = 1,
    VELO_TERM_MOUSE_RELEASE,
    VELO_TERM_MOUSE_DRAG,
    VELO_TERM_MOUSE_MOVE,
    VELO_TERM_MOUSE_SCROLL_UP,
    VELO_TERM_MOUSE_SCROLL_DOWN,
    VELO_TERM_MOUSE_SCROLL_LEFT,
    VELO_TERM_MOUSE_SCROLL_RIGHT
};

/** One event. @c text points into the decoder's input. */
typedef struct {
    velo_term_ev_kind_t kind;
    int64_t code;     /**< KEY: code point or VELO_TERM_KEY_*; FOCUS: 1 in */
    int mods;         /**< KEY, MOUSE: VELO_TERM_MOD_* bits */
    int mouse_kind;   /**< MOUSE: VELO_TERM_MOUSE_* */
    int button;       /**< MOUSE: 0 left, 1 middle, 2 right, -1 none */
    int64_t col, row; /**< MOUSE: 0-based cell; RESIZE: cols, rows */
    const uint8_t *text;
    size_t text_len; /**< PASTE */
} velo_term_event_t;

/** The decoder's state across calls: whether a bracketed paste is open. */
typedef struct {
    bool in_paste;
} velo_term_decoder_t;

/** The longest frame @ref velo_term_event_format writes, NUL included. */
#define VELO_TERM_FRAME_MAX 4096

/** @brief Is @p slot (0 stdin, 1 stdout, 2 stderr) of the running task a
 *         terminal? */
int velo_term_isatty(int64_t slot);

/**
 * @brief The colour level of @p slot, by @ref velo_term_color_policy over the
 *        process's environment. On Windows asking turns VT processing on for
 *        a console, which @ref velo_term_restore turns back off.
 */
int64_t velo_term_color_level(int64_t slot);

/**
 * @brief Does the terminal behind @p slot take VT cursor movement? A POSIX
 *        terminal whose TERM is not "dumb"; a Windows console that takes VT
 *        processing, which asking turns on (and @ref velo_term_restore off).
 */
int velo_term_vt(int64_t slot);

/**
 * @brief The colour policy, pure: NO_COLOR non-empty is NONE; else
 *        FORCE_COLOR non-empty is its level ("0" NONE, "1".."3" that level,
 *        anything else BASIC); else no terminal, or TERM "dumb", is NONE;
 *        else COLORTERM "truecolor"/"24bit" is TRUECOLOR; else a TERM with
 *        "256color" is ANSI256; else an empty TERM is NONE, except on a
 *        Windows console with VT processing (@p console_vt), which is
 *        TRUECOLOR; else BASIC. A NULL string is an unset variable.
 */
int64_t velo_term_color_policy(int tty, const char *no_color,
                               const char *force_color, const char *term,
                               const char *colorterm, int console_vt);

/** @brief Columns of the terminal behind @p slot; else $COLUMNS; else 0. */
int64_t velo_term_cols(int64_t slot);

/** @brief Rows of the terminal behind @p slot; else $LINES; else 0. */
int64_t velo_term_rows(int64_t slot);

/** @brief Flushes the `FILE *` behind the running task's stdout slot, so bytes
 *         written through it reach the terminal now. */
void velo_term_flush(void);

/**
 * @brief Makes @p flags the set of modes in force: enters those not yet set,
 *        leaves those set and not named. All or nothing.
 *
 * RAW needs an input terminal (stdin, or the controlling terminal); the
 * others need the running task's stdout to be one. The sequences go to that
 * stdout once its `FILE *` is flushed.
 *
 * @return The modes now in force, or -1 when a mode named could not be
 *         entered (nothing changed then).
 */
int64_t velo_term_mode(int64_t flags);

/** @brief The modes in force. */
int64_t velo_term_modes(void);

/**
 * @brief Leaves every mode in force: writes the leave sequences and puts the
 *        saved terminal (and Windows console) modes back.
 *
 * Async-signal-safe and idempotent, so it is what `atexit` and
 * velo/exit_restore.h call, and what a host calls after a job that ran in its
 * own process.
 */
void velo_term_restore(void);

/**
 * @brief Starts the input pump (docs/tui-design.md, *Events*).
 *
 * The pump reads the input terminal, decodes, and sends one frame per event
 * (@ref velo_term_event_format) on a socket. The program's end of it waits in
 * slot @ref velo_term_input_slot of a new subprocess id, which the
 * `subprocess_socket` builtin takes as a Socket; free the id after.
 *
 * @return The id, or -1: no input terminal, a pump already running, or no
 *         resources.
 */
int64_t velo_term_input_open(void);

/**
 * @brief @ref velo_term_input_open, for one line when @p one_line is non-zero:
 *        the pump then takes a byte (or a console record) at a time and ends
 *        once it has sent an Enter key, so what was typed after the Enter
 *        stays on the terminal for its next reader.
 */
int64_t velo_term_input_open_line(int64_t one_line);

/** @brief The slot of @ref velo_term_input_open's id that holds the socket. */
int64_t velo_term_input_slot(void);

/** @brief Asks the pump to end; it closes its end of the socket, which the
 *         program then reads as "" (EOF). With none running, the next
 *         @ref velo_term_input_open ends at once, so a stop that comes before
 *         its reader has started is not lost. Any thread. */
void velo_term_input_close(void);

/**
 * @brief How many cells code point @p cp takes: 0 (a combining mark, a format
 *        character, a control), 1, or 2 (East Asian Wide or Fullwidth, which
 *        holds the emoji). Outside the code space, 0. docs/tui-design.md,
 *        *Unicode width*.
 */
int64_t velo_term_width(int64_t cp);

/** @brief The cells UTF-8 text @p s takes on one line: the sum of its code
 *         points' widths; an invalid byte takes none. */
int64_t velo_term_text_width(const char *s);

/** @brief The Unicode version the width table was generated from. */
const char *velo_term_unicode_version(void);

/**
 * @brief Decodes the first event in @p buf.
 *
 * @param final  True when no more bytes follow soon: a lone ESC is then the
 *               Esc key and a cut sequence is dropped, where otherwise both
 *               wait for more.
 * @param ev     Filled when the result is non-zero; kind NONE means bytes
 *               consumed and dropped (a sequence not understood).
 * @return Bytes consumed, or 0 when @p buf holds no whole event yet.
 */
size_t velo_term_decode(velo_term_decoder_t *dec, const uint8_t *buf,
                        size_t len, bool final, velo_term_event_t *ev);

/**
 * @brief The wire text of @p ev: `k <code> <mods>`, `p <text>`,
 *        `m <kind> <button> <col> <row> <mods>`, `f <1|0>`,
 *        `r <cols> <rows>`.
 * @return The length written (NUL not counted), 0 for kind NONE or a paste
 *         that does not fit @p cap.
 */
size_t velo_term_event_format(const velo_term_event_t *ev, char *out,
                              size_t cap);

#endif /* VELO_TERM_H */
