/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file term.c
 * @brief The terminal layer: termios or the Windows console, the modes and
 *        their restore, the input pump (velo/term.h, docs/tui-design.md).
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* pipe2 */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include "velo/term.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>
#endif

#include "velo/core/thread.h"
#include "velo/exit_restore.h"
#include "velo/ipc.h"
#include "velo/launcher.h" /* VELO_LAUNCHER_SLOT_REPLY */
#include "velo/subprocess.h"
#include "velo/utils/log.h"

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#endif

/* How long a cut escape sequence waits for its rest before it is final. */
#define TERM_ESC_WAIT_MS 50

/* How often the Windows pump looks for the program's close of its end. */
#define TERM_PEER_CHECK_MS 250

/* The pump's read buffer: a paste larger than this arrives in runs. */
#define TERM_PUMP_BUF 8192

/* The sequences each mode writes on entering and leaving. */
typedef struct {
    int bit;
    const char *enter;
    const char *leave;
} term_seq_t;

static const term_seq_t g_seqs[] = {
    {VELO_TERM_ALT_SCREEN, "\x1b[?1049h", "\x1b[?1049l"},
    {VELO_TERM_HIDE_CURSOR, "\x1b[?25l", "\x1b[?25h"},
    {VELO_TERM_MOUSE, "\x1b[?1000h\x1b[?1002h\x1b[?1006h",
     "\x1b[?1006l\x1b[?1002l\x1b[?1000l"},
    {VELO_TERM_PASTE, "\x1b[?2004h", "\x1b[?2004l"},
    {VELO_TERM_FOCUS, "\x1b[?1004h", "\x1b[?1004l"},
};
#define TERM_SEQS (sizeof(g_seqs) / sizeof(g_seqs[0]))

/* velo_term_mode against itself; the restore reads without it. */
static atomic_flag g_lock = ATOMIC_FLAG_INIT;
static atomic_int g_modes;
static atomic_int g_out_fd = -1; /* where the leave sequences go */
static atomic_bool g_registered;

static void
term_lock(void)
{
    while (atomic_flag_test_and_set_explicit(&g_lock, memory_order_acquire)) {
        velo_thread_yield();
    }
}

static void
term_unlock(void)
{
    atomic_flag_clear_explicit(&g_lock, memory_order_release);
}

/* The running task's descriptor for @p slot, flushing its FILE first. */
static int
term_slot_fd(int64_t slot)
{
    if (slot < 0 || slot > 2) {
        return -1;
    }
    int fd = (int)slot;
    if (velo_subprocess_slot_fd((int)slot, &fd) != 0) {
        return -1;
    }
#if defined(_WIN32)
    if (velo_ipc_fd_is_pipe(fd)) {
        return -1; /* a socket, which no CRT call takes */
    }
#endif
    return fd;
}

/* exit() runs this before stdio flushes: what the program left in stdout's
 * buffer goes out on the screen it was written for, then the modes go. */
static void
term_at_exit(void)
{
    (void)fflush(stdout);
    velo_term_restore();
}

static void
term_register(void)
{
    if (!atomic_exchange(&g_registered, true)) {
        (void)atexit(term_at_exit);
        (void)velo_exit_restore_add(velo_term_restore);
    }
}

/* ------------------------------------------------------------------------ */
#if defined(_WIN32)

static HANDLE g_con_in = INVALID_HANDLE_VALUE;
static HANDLE g_con_out = INVALID_HANDLE_VALUE;
static DWORD g_saved_in;
static DWORD g_saved_out;
static atomic_bool g_saved_in_ok;
static atomic_bool g_saved_out_ok;
static HANDLE g_conin = INVALID_HANDLE_VALUE; /* opened once; under g_lock */
/* The console takes VT input: it sends Alt+x as ESC then x itself. */
static atomic_bool g_vt_input;

static HANDLE
term_console_of(int fd)
{
    if (fd < 0) {
        return INVALID_HANDLE_VALUE;
    }
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    DWORD mode;
    if (h == INVALID_HANDLE_VALUE || !GetConsoleMode(h, &mode)) {
        return INVALID_HANDLE_VALUE;
    }
    return h;
}

static bool
term_fd_is_tty(int fd)
{
    return term_console_of(fd) != INVALID_HANDLE_VALUE;
}

/* Wine's console takes the VT mode and then writes the escapes as text: it
 * counts as a console that refuses it. */
static bool
term_console_fakes_vt(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    return ntdll != NULL && GetProcAddress(ntdll, "wine_get_version") != NULL;
}

/* VT processing on @p out, saving its mode the first time. */
static bool
term_vt_on(HANDLE out)
{
    DWORD mode;
    if (!GetConsoleMode(out, &mode) || term_console_fakes_vt()) {
        return false;
    }
    if (!atomic_load(&g_saved_out_ok)) {
        g_con_out = out;
        g_saved_out = mode;
        atomic_store(&g_saved_out_ok, true);
        term_register();
    }
    if (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) {
        return true;
    }
    return SetConsoleMode(out, mode | ENABLE_PROCESSED_OUTPUT |
                                   ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
}

static bool
term_size_of(int fd, int64_t *cols, int64_t *rows)
{
    HANDLE h = term_console_of(fd);
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (h == INVALID_HANDLE_VALUE || !GetConsoleScreenBufferInfo(h, &info)) {
        return false;
    }
    *cols = info.srWindow.Right - info.srWindow.Left + 1;
    *rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    return true;
}

/* stdin when it is a console, else CONIN$, opened once. Under g_lock. */
static HANDLE
term_input_console(void)
{
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    if (h != NULL && h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
        return h;
    }
    if (g_conin == INVALID_HANDLE_VALUE) {
        h = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                        0, NULL);
        if (h != INVALID_HANDLE_VALUE && !GetConsoleMode(h, &mode)) {
            CloseHandle(h);
            h = INVALID_HANDLE_VALUE;
        }
        g_conin = h;
    }
    return g_conin;
}

static bool
term_raw_set(bool on)
{
    if (!on) {
        if (atomic_exchange(&g_saved_in_ok, false)) {
            SetConsoleMode(g_con_in, g_saved_in);
        }
        return true;
    }
    HANDLE in = term_input_console();
    DWORD mode;
    if (in == INVALID_HANDLE_VALUE || !GetConsoleMode(in, &mode)) {
        return false;
    }
    /* Never half-written while a restore may read it. */
    atomic_store(&g_saved_in_ok, false);
    g_con_in = in;
    g_saved_in = mode;
    atomic_store(&g_saved_in_ok, true);
    DWORD raw = (mode & ~(DWORD)(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT |
                                 ENABLE_PROCESSED_INPUT)) |
                ENABLE_WINDOW_INPUT;
    if (SetConsoleMode(in, raw | ENABLE_VIRTUAL_TERMINAL_INPUT)) {
        atomic_store(&g_vt_input, true);
        return true;
    }
    atomic_store(&g_vt_input, false);
    return SetConsoleMode(in, raw) != 0;
}

static void
term_write_all(int fd, const char *s, size_t len)
{
    HANDLE h = term_console_of(fd);
    if (h == INVALID_HANDLE_VALUE) {
        h = (HANDLE)_get_osfhandle(fd);
    }
    while (len > 0 && h != INVALID_HANDLE_VALUE) {
        DWORD n = 0;
        if (!WriteFile(h, s, (DWORD)len, &n, NULL) || n == 0) {
            return;
        }
        s += n;
        len -= n;
    }
}

static void
term_platform_restore(void)
{
    if (atomic_load(&g_saved_in_ok)) {
        SetConsoleMode(g_con_in, g_saved_in);
    }
    if (atomic_load(&g_saved_out_ok)) {
        SetConsoleMode(g_con_out, g_saved_out);
    }
}

/* ------------------------------------------------------------------------ */
#else /* POSIX */

static int g_in_fd = -1; /* the input terminal; under g_lock */
static struct termios g_saved;
static atomic_bool g_saved_ok;
static atomic_int g_raw_fd = -1; /* where g_saved goes back */

static bool
term_fd_is_tty(int fd)
{
    return fd >= 0 && isatty(fd);
}

static bool
term_size_of(int fd, int64_t *cols, int64_t *rows)
{
    struct winsize ws;
    if (fd < 0 || ioctl(fd, TIOCGWINSZ, &ws) != 0 || ws.ws_col == 0) {
        return false;
    }
    *cols = ws.ws_col;
    *rows = ws.ws_row;
    return true;
}

/* stdin when it is a terminal, else the controlling terminal, kept open. */
static int
term_input_fd(void)
{
    if (g_in_fd >= 0) {
        return g_in_fd;
    }
    if (isatty(0)) {
        g_in_fd = 0;
        return g_in_fd;
    }
    int fd = open("/dev/tty", O_RDWR | O_NOCTTY);
    if (fd >= 0) {
        (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
        g_in_fd = fd;
    }
    return g_in_fd;
}

static bool
term_raw_set(bool on)
{
    if (!on) {
        int fd = atomic_load(&g_raw_fd);
        if (fd >= 0 && atomic_exchange(&g_saved_ok, false)) {
            (void)tcsetattr(fd, TCSANOW, &g_saved);
        }
        return true;
    }
    int fd = term_input_fd();
    struct termios t;
    if (fd < 0 || tcgetattr(fd, &t) != 0) {
        return false;
    }
    /* Saved at each entry: what the terminal was when raw began. Never
     * half-written while a restore may read it. */
    atomic_store(&g_saved_ok, false);
    g_saved = t;
    atomic_store(&g_raw_fd, fd);
    atomic_store(&g_saved_ok, true);
    /* cfmakeraw without OPOST: a program that prints while raw keeps its
     * lines. */
    t.c_iflag &= ~(tcflag_t)(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    t.c_lflag &= ~(tcflag_t)(ECHO | ICANON | IEXTEN | ISIG);
    t.c_cflag |= CS8;
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    return tcsetattr(fd, TCSANOW, &t) == 0;
}

static void
term_write_all(int fd, const char *s, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, s, len);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return;
        }
        s += n;
        len -= (size_t)n;
    }
}

static void
term_platform_restore(void)
{
    int fd = atomic_load(&g_raw_fd);
    if (fd >= 0 && atomic_load(&g_saved_ok)) {
        (void)tcsetattr(fd, TCSANOW, &g_saved);
    }
}

#endif

/* ------------------------------------------------------------------------ */

static void
term_puts(int fd, const char *s)
{
    term_write_all(fd, s, strlen(s));
}

/* Do the runtime's diagnostics (velo/utils/log.h) go to the terminal @p out?
 * Then a line of theirs would scroll the alternate screen. */
static bool
term_log_shares(int out)
{
    FILE *log = g_velo_log_stream;
    if (log == NULL) {
        return false;
    }
#if defined(_WIN32)
    int fd = _fileno(log);
    /* A process has one console: any two of its handles share it. */
    return term_fd_is_tty(fd) && term_fd_is_tty(out);
#else
    int fd = fileno(log);
    struct stat a;
    struct stat b;
    return term_fd_is_tty(fd) && fstat(fd, &a) == 0 && fstat(out, &b) == 0 &&
           a.st_rdev == b.st_rdev;
#endif
}

int
velo_term_isatty(int64_t slot)
{
    return term_fd_is_tty(term_slot_fd(slot)) ? 1 : 0;
}

static bool
term_str_has(const char *s, const char *needle)
{
    return s != NULL && strstr(s, needle) != NULL;
}

static bool
term_set(const char *s)
{
    return s != NULL && s[0] != '\0';
}

int64_t
velo_term_color_policy(int tty, const char *no_color, const char *force_color,
                       const char *term, const char *colorterm, int console_vt)
{
    if (term_set(no_color)) {
        return VELO_TERM_COLOR_NONE;
    }
    if (term_set(force_color)) {
        if (strcmp(force_color, "0") == 0 ||
            strcmp(force_color, "false") == 0) {
            return VELO_TERM_COLOR_NONE;
        }
        if (force_color[1] == '\0' && force_color[0] >= '1' &&
            force_color[0] <= '3') {
            return force_color[0] - '0';
        }
        return VELO_TERM_COLOR_BASIC;
    }
    if (!tty || (term != NULL && strcmp(term, "dumb") == 0)) {
        return VELO_TERM_COLOR_NONE;
    }
    if (colorterm != NULL && (strcmp(colorterm, "truecolor") == 0 ||
                              strcmp(colorterm, "24bit") == 0)) {
        return VELO_TERM_COLOR_TRUECOLOR;
    }
    if (term_str_has(term, "256color")) {
        return VELO_TERM_COLOR_ANSI256;
    }
    if (!term_set(term)) {
        return console_vt ? VELO_TERM_COLOR_TRUECOLOR : VELO_TERM_COLOR_NONE;
    }
    return VELO_TERM_COLOR_BASIC;
}

int64_t
velo_term_color_level(int64_t slot)
{
    int fd = term_slot_fd(slot);
    int tty = term_fd_is_tty(fd) ? 1 : 0;
    int vt = 0;
#if defined(_WIN32)
    if (tty && !term_set(getenv("NO_COLOR"))) {
        term_lock();
        vt = term_vt_on(term_console_of(fd)) ? 1 : 0;
        term_unlock();
        if (!vt) {
            tty = 0; /* a console with no VT shows escapes as text */
        }
    }
#endif
    return velo_term_color_policy(tty, getenv("NO_COLOR"),
                                  getenv("FORCE_COLOR"), getenv("TERM"),
                                  getenv("COLORTERM"), vt);
}

int
velo_term_vt(int64_t slot)
{
    int fd = term_slot_fd(slot);
    if (!term_fd_is_tty(fd)) {
        return 0;
    }
#if defined(_WIN32)
    term_lock();
    bool vt = term_vt_on(term_console_of(fd));
    term_unlock();
    return vt ? 1 : 0;
#else
    const char *t = getenv("TERM");
    return t != NULL && strcmp(t, "dumb") == 0 ? 0 : 1;
#endif
}

static int64_t
term_env_int(const char *name)
{
    const char *v = getenv(name);
    if (v == NULL) {
        return 0;
    }
    char *end = NULL;
    long n = strtol(v, &end, 10);
    return (end != v && *end == '\0' && n > 0 && n < 100000) ? n : 0;
}

int64_t
velo_term_cols(int64_t slot)
{
    int64_t cols = 0;
    int64_t rows = 0;
    if (term_size_of(term_slot_fd(slot), &cols, &rows)) {
        return cols;
    }
    return term_env_int("COLUMNS");
}

int64_t
velo_term_rows(int64_t slot)
{
    int64_t cols = 0;
    int64_t rows = 0;
    if (term_size_of(term_slot_fd(slot), &cols, &rows)) {
        return rows;
    }
    return term_env_int("LINES");
}

void
velo_term_flush(void)
{
    (void)term_slot_fd(1);
}

int64_t
velo_term_modes(void)
{
    return atomic_load(&g_modes);
}

int64_t
velo_term_mode(int64_t flags)
{
    int want = (int)(flags & VELO_TERM_MODES_ALL);
    int out = term_slot_fd(1); /* flushes: not under the spinlock */
    term_lock();
    int have = atomic_load(&g_modes);
    int screen = want & ~VELO_TERM_RAW;
    if (screen != 0 && !term_fd_is_tty(out)) {
        term_unlock();
        return -1;
    }
#if defined(_WIN32)
    if (screen != 0 && !term_vt_on(term_console_of(out))) {
        term_unlock();
        return -1;
    }
#endif
    term_register();
    if ((want & VELO_TERM_RAW) && !(have & VELO_TERM_RAW)) {
        if (!term_raw_set(true)) {
            term_unlock();
            return -1;
        }
    }
    if (screen != 0) {
        atomic_store(&g_out_fd, out);
    }
    int fd = atomic_load(&g_out_fd);
    /* The diagnostics are held from before the alternate screen is entered
     * until after it is left (velo_term_restore too). */
    if (!(have & VELO_TERM_ALT_SCREEN) && (want & VELO_TERM_ALT_SCREEN) &&
        term_log_shares(fd)) {
        (void)velo_log_hold_begin(VELO_LOG_HOLD_MAX);
    }
    /* Leave in reverse order, then enter in order. */
    for (size_t i = TERM_SEQS; i > 0; i--) {
        const term_seq_t *q = &g_seqs[i - 1];
        if ((have & q->bit) && !(want & q->bit) && fd >= 0) {
            term_puts(fd, q->leave);
        }
    }
    for (size_t i = 0; i < TERM_SEQS; i++) {
        const term_seq_t *q = &g_seqs[i];
        if (!(have & q->bit) && (want & q->bit)) {
            term_puts(fd, q->enter);
        }
    }
    if ((have & VELO_TERM_RAW) && !(want & VELO_TERM_RAW)) {
        (void)term_raw_set(false);
    }
    atomic_store(&g_modes, want);
    if ((have & VELO_TERM_ALT_SCREEN) && !(want & VELO_TERM_ALT_SCREEN)) {
        velo_log_hold_end();
    }
    term_unlock();
    return want;
}

void
velo_term_restore(void)
{
    int have = atomic_exchange(&g_modes, 0);
    int fd = atomic_load(&g_out_fd);
    if (fd >= 0) {
        for (size_t i = TERM_SEQS; i > 0; i--) {
            if (have & g_seqs[i - 1].bit) {
                term_puts(fd, g_seqs[i - 1].leave);
            }
        }
    }
    term_platform_restore();
    velo_log_hold_end_bounded();
}

/* ------------------------------------------------------------------------ */
/* The input pump. */

static atomic_bool g_pump_running;
/* A stop asked for: the running pump ends at it, or, with none running, the
 * next to start ends at once. A pump that ends on its own clears it. */
static atomic_bool g_stop_asked;

typedef struct {
    int sock; /* the pump's end */
    velo_term_decoder_t dec;
    uint8_t buf[TERM_PUMP_BUF];
    size_t len;
    bool one_line; /* velo_term_input_open_line's: stop after an Enter */
    bool entered;  /* one_line, and the Enter is sent */
} term_pump_t;

static bool
pump_send(term_pump_t *p, const velo_term_event_t *ev)
{
    char frame[VELO_TERM_FRAME_MAX];
    size_t n = velo_term_event_format(ev, frame, sizeof(frame));
    if (n == 0) {
        return true;
    }
    if (p->one_line && ev->kind == VELO_TERM_EV_KEY &&
        ev->code == VELO_TERM_KEY_ENTER) {
        p->entered = true;
    }
    return velo_ipc_send_frame(p->sock, frame, (uint32_t)n) == 0;
}

static bool
pump_send_size(term_pump_t *p, int64_t cols, int64_t rows)
{
    velo_term_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = VELO_TERM_EV_RESIZE;
    ev.col = cols;
    ev.row = rows;
    return pump_send(p, &ev);
}

/* Decodes and sends what the buffer holds; false when the peer is gone. */
static bool
pump_drain(term_pump_t *p, bool final)
{
    size_t off = 0;
    while (off < p->len && !p->entered) {
        velo_term_event_t ev;
        size_t n =
            velo_term_decode(&p->dec, p->buf + off, p->len - off, final, &ev);
        if (n == 0) {
            break;
        }
        if (!pump_send(p, &ev)) {
            return false;
        }
        off += n;
    }
    memmove(p->buf, p->buf + off, p->len - off);
    p->len -= off;
    return true;
}

/* A pump's end: free for the next before the reader can see EOF, so a reader
 * that opens again at once is not refused. A pump that ended on its own drops
 * a stop that raced it, which was for this one. */
static void
pump_end(term_pump_t *p, bool asked)
{
    if (!asked) {
        atomic_store(&g_stop_asked, false);
    }
    int sock = p->sock;
    free(p);
    atomic_store(&g_pump_running, false);
    velo_ipc_close(sock);
}

#if defined(_WIN32)

static HANDLE g_pump_stop; /* manual-reset; signalled by input_close */
static HANDLE g_pump_in;

static void
pump_utf8(term_pump_t *p, uint32_t cp)
{
    uint8_t *o = p->buf + p->len;
    size_t room = sizeof(p->buf) - p->len;
    if (room < 4) {
        return;
    }
    if (cp < 0x80) {
        o[0] = (uint8_t)cp;
        p->len += 1;
    } else if (cp < 0x800) {
        o[0] = (uint8_t)(0xc0 | (cp >> 6));
        o[1] = (uint8_t)(0x80 | (cp & 0x3f));
        p->len += 2;
    } else if (cp < 0x10000) {
        o[0] = (uint8_t)(0xe0 | (cp >> 12));
        o[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3f));
        o[2] = (uint8_t)(0x80 | (cp & 0x3f));
        p->len += 3;
    } else {
        o[0] = (uint8_t)(0xf0 | (cp >> 18));
        o[1] = (uint8_t)(0x80 | ((cp >> 12) & 0x3f));
        o[2] = (uint8_t)(0x80 | ((cp >> 6) & 0x3f));
        o[3] = (uint8_t)(0x80 | (cp & 0x3f));
        p->len += 4;
    }
}

static int
pump_vk_mods(DWORD state)
{
    int m = 0;
    if (state & SHIFT_PRESSED) {
        m |= VELO_TERM_MOD_SHIFT;
    }
    if (state & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) {
        m |= VELO_TERM_MOD_ALT;
    }
    if (state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) {
        m |= VELO_TERM_MOD_CTRL;
    }
    return m;
}

/* A key with no character: its virtual key, or 0. */
static int64_t
pump_vk_key(WORD vk)
{
    switch (vk) {
    case VK_UP:
        return VELO_TERM_KEY_UP;
    case VK_DOWN:
        return VELO_TERM_KEY_DOWN;
    case VK_LEFT:
        return VELO_TERM_KEY_LEFT;
    case VK_RIGHT:
        return VELO_TERM_KEY_RIGHT;
    case VK_HOME:
        return VELO_TERM_KEY_HOME;
    case VK_END:
        return VELO_TERM_KEY_END;
    case VK_PRIOR:
        return VELO_TERM_KEY_PAGE_UP;
    case VK_NEXT:
        return VELO_TERM_KEY_PAGE_DOWN;
    case VK_INSERT:
        return VELO_TERM_KEY_INSERT;
    case VK_DELETE:
        return VELO_TERM_KEY_DELETE;
    default:
        break;
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return VELO_TERM_KEY_F1 + (vk - VK_F1);
    }
    return 0;
}

/* One console record into the buffer or straight onto the wire. */
static bool
pump_record(term_pump_t *p, const INPUT_RECORD *r, WCHAR *high)
{
    if (r->EventType == WINDOW_BUFFER_SIZE_EVENT) {
        /* What the buffer holds came first; a record is a whole key, so a
         * lone ESC in it is the Esc key. */
        if (!pump_drain(p, true)) {
            return false;
        }
        int64_t cols = 0;
        int64_t rows = 0;
        if (term_size_of(1, &cols, &rows)) {
            return pump_send_size(p, cols, rows);
        }
        return pump_send_size(p, r->Event.WindowBufferSizeEvent.dwSize.X,
                              r->Event.WindowBufferSizeEvent.dwSize.Y);
    }
    if (r->EventType != KEY_EVENT || !r->Event.KeyEvent.bKeyDown) {
        return true;
    }
    const KEY_EVENT_RECORD *k = &r->Event.KeyEvent;
    WCHAR c = k->uChar.UnicodeChar;
    WORD reps = k->wRepeatCount == 0 ? 1 : k->wRepeatCount;
    for (WORD i = 0; i < reps; i++) {
        if (c == 0) {
            int64_t key = pump_vk_key(k->wVirtualKeyCode);
            if (key != 0 && !pump_drain(p, true)) {
                return false;
            }
            if (key != 0) {
                velo_term_event_t ev;
                memset(&ev, 0, sizeof(ev));
                ev.kind = VELO_TERM_EV_KEY;
                ev.code = key;
                ev.mods = pump_vk_mods(k->dwControlKeyState);
                if (!pump_send(p, &ev)) {
                    return false;
                }
            }
            continue;
        }
        if (c >= 0xd800 && c <= 0xdbff) {
            *high = c;
            continue;
        }
        uint32_t cp = c;
        if (c >= 0xdc00 && c <= 0xdfff) {
            if (*high == 0) {
                continue;
            }
            cp = 0x10000u + (((uint32_t)*high - 0xd800u) << 10) +
                 ((uint32_t)c - 0xdc00u);
            *high = 0;
        }
        bool alt =
            (k->dwControlKeyState & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) !=
                0 &&
            (k->dwControlKeyState & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) ==
                0;
        if (alt && !atomic_load(&g_vt_input) && cp != 0x1b &&
            p->len < sizeof(p->buf)) {
            p->buf[p->len++] = 0x1b;
        }
        pump_utf8(p, cp);
    }
    return true;
}

static void *
pump_main(void *arg)
{
    term_pump_t *p = arg;
    HANDLE waits[2] = {g_pump_in, g_pump_stop};
    WCHAR high = 0;
    bool alive = true;
    bool asked = false;
    while (alive) {
        /* No wait takes the socket, so the program's close is looked for
         * every TERM_PEER_CHECK_MS. */
        DWORD timeout = p->len > 0 ? TERM_ESC_WAIT_MS : TERM_PEER_CHECK_MS;
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, timeout);
        if (atomic_exchange(&g_stop_asked, false)) {
            asked = true;
            break;
        }
        if (w == WAIT_TIMEOUT) {
            if (velo_ipc_poll_in(p->sock, 0) != 0) {
                break; /* the program closed its end */
            }
            alive = pump_drain(p, true);
            continue;
        }
        if (w == WAIT_OBJECT_0 + 1) {
            ResetEvent(g_pump_stop);
            continue;
        }
        if (w != WAIT_OBJECT_0) {
            break;
        }
        INPUT_RECORD recs[64];
        DWORD n = 0;
        if (!ReadConsoleInputW(g_pump_in, recs, p->one_line ? 1 : 64, &n)) {
            break;
        }
        for (DWORD i = 0; i < n && alive; i++) {
            alive = pump_record(p, &recs[i], &high);
        }
        if (alive) {
            alive = pump_drain(p, false);
        }
        if (p->entered) {
            break;
        }
    }
    pump_end(p, asked);
    return NULL;
}

static bool
pump_platform_start(term_pump_t *p)
{
    g_pump_in = term_input_console();
    if (g_pump_in == INVALID_HANDLE_VALUE) {
        return false;
    }
    if (g_pump_stop == NULL) {
        g_pump_stop = CreateEventW(NULL, TRUE, FALSE, NULL);
        if (g_pump_stop == NULL) {
            return false;
        }
    }
    (void)p;
    return true;
}

void
velo_term_input_close(void)
{
    atomic_store(&g_stop_asked, true);
    if (g_pump_stop != NULL) {
        SetEvent(g_pump_stop);
    }
}

#else /* POSIX pump */

/* The self-pipe: SIGWINCH writes 'w', input_close writes 'q'. Never closed. */
static atomic_int g_wake_rd = -1;
static atomic_int g_wake_wr = -1;
static int g_pump_tty = -1;

static void
pump_on_winch(int signo)
{
    (void)signo;
    int saved = errno;
    int fd = atomic_load(&g_wake_wr);
    if (fd >= 0) {
        ssize_t n = write(fd, "w", 1); /* a full pipe already says so */
        (void)n;
    }
    errno = saved;
}

static bool
pump_wake_open(void)
{
    if (atomic_load(&g_wake_rd) >= 0) {
        return true;
    }
    int fds[2];
#if defined(__linux__)
    if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) {
        return false;
    }
#else
    if (pipe(fds) != 0) {
        return false;
    }
    for (int i = 0; i < 2; i++) {
        (void)fcntl(fds[i], F_SETFD, FD_CLOEXEC);
        (void)fcntl(fds[i], F_SETFL, O_NONBLOCK);
    }
#endif
    atomic_store(&g_wake_rd, fds[0]);
    atomic_store(&g_wake_wr, fds[1]);
    struct sigaction was;
    if (sigaction(SIGWINCH, NULL, &was) == 0 && was.sa_handler == SIG_DFL) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = pump_on_winch;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = SA_RESTART;
        (void)sigaction(SIGWINCH, &sa, NULL);
    }
    return true;
}

/* Reads the self-pipe dry; true when a resize was among it. A 'q' only wakes:
 * the stop itself is g_stop_asked. */
static bool
pump_wake_drain(void)
{
    char b[64];
    bool resized = false;
    for (;;) {
        ssize_t n = read(atomic_load(&g_wake_rd), b, sizeof(b));
        if (n <= 0) {
            break;
        }
        for (ssize_t i = 0; i < n; i++) {
            resized = resized || b[i] == 'w';
        }
    }
    return resized;
}

static void *
pump_main(void *arg)
{
    term_pump_t *p = arg;
    /* Every signal goes to another thread; a write to a closed peer is then
     * EPIPE here. */
    sigset_t all;
    sigfillset(&all);
    (void)pthread_sigmask(SIG_BLOCK, &all, NULL);
    bool alive = true;
    bool asked = false;
    while (alive) {
        if (atomic_exchange(&g_stop_asked, false)) {
            asked = true;
            break;
        }
        struct pollfd fds[3] = {{g_pump_tty, POLLIN, 0},
                                {p->sock, POLLIN, 0},
                                {atomic_load(&g_wake_rd), POLLIN, 0}};
        int timeout = p->len > 0 ? TERM_ESC_WAIT_MS : -1;
        int r = poll(fds, 3, timeout);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (r == 0) {
            alive = pump_drain(p, true);
            continue;
        }
        if (fds[1].revents != 0) {
            break; /* the program closed its end */
        }
        if (fds[2].revents != 0) {
            bool resized = pump_wake_drain();
            if (atomic_exchange(&g_stop_asked, false)) {
                asked = true;
                break;
            }
            int64_t cols = 0;
            int64_t rows = 0;
            if (resized && term_size_of(g_pump_tty, &cols, &rows)) {
                alive = pump_send_size(p, cols, rows);
            }
        }
        if (alive && fds[0].revents != 0) {
            /* One line takes a byte at a time: what follows its Enter is
             * the next reader's. */
            size_t want = p->one_line ? 1 : sizeof(p->buf) - p->len;
            ssize_t n = read(g_pump_tty, p->buf + p->len, want);
            if (n < 0 && (errno == EINTR || errno == EAGAIN)) {
                continue;
            }
            if (n <= 0) {
                (void)pump_drain(p, true);
                break; /* the terminal is gone */
            }
            p->len += (size_t)n;
            alive = pump_drain(p, false);
            if (alive && p->len == sizeof(p->buf)) {
                alive = pump_drain(p, true);
            }
            if (p->entered) {
                break;
            }
        }
    }
    pump_end(p, asked);
    return NULL;
}

static bool
pump_platform_start(term_pump_t *p)
{
    (void)p;
    term_lock();
    g_pump_tty = term_input_fd();
    term_unlock();
    return g_pump_tty >= 0 && pump_wake_open();
}

void
velo_term_input_close(void)
{
    atomic_store(&g_stop_asked, true);
    int fd = atomic_load(&g_wake_wr);
    if (fd >= 0) {
        ssize_t n = write(fd, "q", 1);
        (void)n;
    }
}

#endif

int64_t
velo_term_input_slot(void)
{
    return VELO_LAUNCHER_SLOT_REPLY;
}

int64_t
velo_term_input_open(void)
{
    return velo_term_input_open_line(0);
}

int64_t
velo_term_input_open_line(int64_t one_line)
{
    if (atomic_exchange(&g_pump_running, true)) {
        return -1;
    }
    term_pump_t *p = calloc(1, sizeof(*p));
    if (p != NULL) {
        p->one_line = one_line != 0;
    }
    int ends[2] = {-1, -1};
    int64_t id = -1;
    bool stopped = atomic_exchange(&g_stop_asked, false);
    if (p == NULL || (!stopped && !pump_platform_start(p)) ||
        velo_ipc_pair(ends) != 0) {
        goto fail;
    }
    id = velo_subprocess_new();
    if (id < 0 ||
        velo_subprocess_adopt(id, VELO_LAUNCHER_SLOT_REPLY, ends[0]) != 0) {
        goto fail;
    }
    ends[0] = -1; /* the id owns it */
    p->sock = ends[1];
    if (stopped) {
        /* Stopped before it began: the reader reads the end at once. */
        pump_end(p, true);
        return id;
    }
    velo_thread_t thread;
#if !defined(_WIN32)
    /* The pump starts with every signal blocked, as it runs. */
    sigset_t all;
    sigset_t was;
    sigfillset(&all);
    (void)pthread_sigmask(SIG_BLOCK, &all, &was);
#endif
    int rc = velo_thread_spawn(&thread, pump_main, p);
#if !defined(_WIN32)
    (void)pthread_sigmask(SIG_SETMASK, &was, NULL);
#endif
    if (rc != 0) {
        goto fail;
    }
    (void)velo_thread_detach(&thread);
    return id;
fail:
    velo_subprocess_free(id);
    velo_ipc_close(ends[0]);
    velo_ipc_close(ends[1]);
    free(p);
    atomic_store(&g_pump_running, false);
    return -1;
}
