/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_shell_console.c
 * @brief Windows: `velo --shell` on a real console, a whole session replayed
 *        row by row; the twin of tools/shell_session.py, which does the same
 *        on a POSIX pseudo-terminal.
 *
 * This binary, run again with --hold, keeps a hidden console of its own (test
 * console_render's way). The test attaches to it, starts `velo --shell` on it,
 * types each line as key records (WriteConsoleInputW, Enter as VK_RETURN) and
 * reads the screen back until the next prompt. Each row is a test of its own,
 * so a failure names the line.
 *
 * Ctrl-C is GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0): the event alone, at the
 * prompt and during a program that ends at it. This process and the holder
 * swallow the event themselves, and the shell starts with it ignored. A typed
 * Ctrl-C is checked by hand, not here: the console host does not turn an
 * injected key record into the event, and the event alone does not end a
 * program reading a key (`cmd /c pause`), which a typed Ctrl-C does. By hand,
 * at `velo --shell`: half a line then Ctrl-C gives a fresh prompt and drops the
 * half line; Ctrl-C during `cmd /c pause` gives the prompt at once with $? 0
 * (cmd's pause treats Ctrl-C as its key; plain cmd.exe agrees).
 *
 * The line editor's rows (the arrows, Home and End, the emacs keys, the
 * history) type their keys as records too: the editor reads them through
 * term's input pump.
 *
 * Wine runs the rows its console can: it reads key records and the screen
 * back, but writes VT escapes as text, so the shell runs there without its
 * line editor and those rows skip; and it does not deliver
 * GenerateConsoleCtrlEvent to a console's processes, so those rows are
 * skipped there with that reason, and its `cmd /c pause` does not end at one
 * key. Real Windows (the MSVC ctest) runs every row. `ping` is a row of the
 * shell's own table, so the program is `ping.exe`.
 */

#include "unity.h"

#if defined(_WIN32)

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#define SCREEN_COLS 120
#define SCREEN_LINES 3000
#define ROW_MAX 64
/* How long a row waits for its prompt, and how long a waiting program must
 * still be waiting. */
#define ROW_MS 20000
#define WAIT_MS 1000

static char g_self[MAX_PATH];
static bool g_wine;
static bool g_started;
static HANDLE g_out = INVALID_HANDLE_VALUE;
static HANDLE g_in = INVALID_HANDLE_VALUE;
static HANDLE g_job;
static HANDLE g_holder;
static HANDLE g_shell;
static bool g_console_out;
/* The screen row of the prompt the next line is typed at. */
static int g_base;

void
setUp(void)
{
}

void
tearDown(void)
{
}

static BOOL WINAPI
swallow_ctrl(DWORD event)
{
    return event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT;
}

/* A MinGW cross build's VELO_EXE is a POSIX path, which wine maps to Z:. */
static void
velo_exe(char *out, size_t cap)
{
    const char *p = VELO_EXE;
    size_t n = 0;
    if (p[0] == '/') {
        out[n++] = 'Z';
        out[n++] = ':';
    }
    for (; *p != '\0' && n + 1 < cap; p++) {
        out[n++] = *p == '/' ? '\\' : *p;
    }
    out[n] = '\0';
}

/* Row @p y of the screen, trailing blanks cut, non-ASCII as '?'. */
static bool
screen_row(int y, char *buf, size_t cap)
{
    wchar_t cells[SCREEN_COLS];
    DWORD got = 0;
    COORD at = {0, (SHORT)y};
    if (!ReadConsoleOutputCharacterW(g_out, cells, SCREEN_COLS, at, &got)) {
        return false;
    }
    int n = (int)got;
    while (n > 0 && cells[n - 1] == L' ') {
        n--;
    }
    if ((size_t)n >= cap) {
        n = (int)cap - 1;
    }
    for (int x = 0; x < n; x++) {
        buf[x] = cells[x] < 128 ? (char)cells[x] : '?';
    }
    buf[n] = '\0';
    return true;
}

static COORD
cursor(void)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    COORD none = {0, 0};
    return GetConsoleScreenBufferInfo(g_out, &info) ? info.dwCursorPosition
                                                    : none;
}

/* True when the cursor sits after a fresh prompt below @p from. */
static bool
prompt_below(int from)
{
    COORD c = cursor();
    char row[SCREEN_COLS + 1];
    return c.Y > from && c.X == 6 && screen_row(c.Y, row, sizeof(row)) &&
           strcmp(row, "velo>") == 0;
}

/* What the rows below g_base hold up to the next prompt, joined by '\n' with
 * the blank rows left out; false when no prompt came within @p ms. Moves
 * g_base to the new prompt. */
static bool
wait_prompt(DWORD ms, char *text, size_t cap)
{
    DWORD start = GetTickCount();
    while (!prompt_below(g_base)) {
        if (GetTickCount() - start > ms) {
            return false;
        }
        Sleep(20);
    }
    int end = cursor().Y;
    size_t len = 0;
    text[0] = '\0';
    for (int y = g_base + 1; y < end; y++) {
        char row[SCREEN_COLS + 1];
        if (!screen_row(y, row, sizeof(row)) || row[0] == '\0') {
            continue;
        }
        int n = snprintf(text + len, cap - len, "%s%s", len ? "\n" : "", row);
        if (n < 0 || (size_t)n >= cap - len) {
            break;
        }
        len += (size_t)n;
    }
    g_base = end;
    return true;
}

static KEY_EVENT_RECORD
key_event(WORD vk, wchar_t ch, DWORD ctrl, bool down)
{
    KEY_EVENT_RECORD k;
    memset(&k, 0, sizeof(k));
    k.bKeyDown = down;
    k.wRepeatCount = 1;
    k.wVirtualKeyCode = vk;
    k.wVirtualScanCode = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    k.uChar.UnicodeChar = ch;
    k.dwControlKeyState = ctrl;
    return k;
}

static void
press(WORD vk, wchar_t ch, DWORD ctrl)
{
    INPUT_RECORD r[2];
    memset(r, 0, sizeof(r));
    r[0].EventType = KEY_EVENT;
    r[0].Event.KeyEvent = key_event(vk, ch, ctrl, true);
    r[1].EventType = KEY_EVENT;
    r[1].Event.KeyEvent = key_event(vk, ch, ctrl, false);
    DWORD wrote = 0;
    (void)WriteConsoleInputW(g_in, r, 2, &wrote);
}

/* Types @p text, then Enter when @p enter. */
static void
type(const char *text, bool enter)
{
    for (const char *p = text; *p != '\0'; p++) {
        SHORT vk = VkKeyScanW((wchar_t)(unsigned char)*p);
        DWORD shift = (vk >> 8) & 1 ? SHIFT_PRESSED : 0;
        press((WORD)(vk == -1 ? 0 : vk & 0xff), (wchar_t)(unsigned char)*p,
              shift);
    }
    if (enter) {
        press(VK_RETURN, L'\r', 0);
    }
}

/* Types @p text, with keys spelt in braces: {L} {R} Left, Right, {H} {E}
 * Home, End, {U} Up, {B} Backspace, {D} Delete, {^x} Ctrl and letter x. Then
 * Enter. */
static void
type_keys(const char *text)
{
    for (const char *p = text; *p != '\0'; p++) {
        if (*p != '{') {
            char one[2] = {*p, '\0'};
            type(one, false);
            continue;
        }
        const char *end = strchr(p, '}');
        if (end == NULL) {
            break;
        }
        if (p[1] == '^') {
            wchar_t c = (wchar_t)(p[2] - 'a' + 1);
            press((WORD)(p[2] - 'a' + 'A'), c, LEFT_CTRL_PRESSED);
        } else {
            static const struct {
                char name;
                WORD vk;
            } keys[] = {{'L', VK_LEFT},  {'R', VK_RIGHT}, {'H', VK_HOME},
                        {'E', VK_END},   {'U', VK_UP},    {'B', VK_BACK},
                        {'D', VK_DELETE}};
            for (size_t k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
                if (keys[k].name == p[1]) {
                    press(keys[k].vk, keys[k].vk == VK_BACK ? L'\b' : 0, 0);
                }
            }
        }
        p = end;
    }
    press(VK_RETURN, L'\r', 0);
}

static void
ctrl_c_event(void)
{
    (void)GenerateConsoleCtrlEvent(CTRL_C_EVENT, 0);
}

/* The session: a console of its own, and `velo --shell` on it. */
static bool
session_start(void)
{
    g_job = CreateJobObjectA(NULL, NULL);
    if (g_job == NULL) {
        return false;
    }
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
    PROCESS_INFORMATION holder;
    if (!CreateProcessA(NULL, hold, NULL, NULL, FALSE,
                        CREATE_NEW_CONSOLE | CREATE_SUSPENDED, NULL, NULL, &si,
                        &holder)) {
        return false;
    }
    (void)AssignProcessToJobObject(g_job, holder.hProcess);
    (void)ResumeThread(holder.hThread);
    CloseHandle(holder.hThread);
    g_holder = holder.hProcess;

    g_console_out =
        GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_CHAR;
    (void)fflush(stdout);
    (void)FreeConsole();
    bool attached = false;
    for (int i = 0; i < 100 && !attached; i++) {
        attached = AttachConsole(holder.dwProcessId) != 0;
        if (!attached) {
            Sleep(20);
        }
    }
    if (!attached) {
        return false;
    }
    (void)SetConsoleCtrlHandler(swallow_ctrl, TRUE);
    /* The shell inherits an ignored Ctrl-C, as it does under ssh or from a
     * new process group, whichever way this test was started: an interactive
     * session takes it back. */
    (void)SetConsoleCtrlHandler(NULL, TRUE);
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
    g_out = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                        OPEN_EXISTING, 0, NULL);
    g_in = CreateFileA("CONIN$", GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                       OPEN_EXISTING, 0, NULL);
    if (g_out == INVALID_HANDLE_VALUE || g_in == INVALID_HANDLE_VALUE) {
        return false;
    }
    COORD size = {SCREEN_COLS, SCREEN_LINES};
    (void)SetConsoleScreenBufferSize(g_out, size);
    (void)SetConsoleMode(g_in, ENABLE_PROCESSED_INPUT | ENABLE_LINE_INPUT |
                                   ENABLE_ECHO_INPUT);

    char exe[MAX_PATH];
    velo_exe(exe, sizeof(exe));
    char cmd[MAX_PATH + 32];
    (void)snprintf(cmd, sizeof(cmd), "\"%s\" --shell", exe);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = g_in;
    si.hStdOutput = g_out;
    si.hStdError = g_out;
    (void)SetEnvironmentVariableA("VELO_LOG_LEVEL", NULL);
    /* The history goes beside the test, never into the user's own. */
    (void)remove("shell_history.txt");
    (void)SetEnvironmentVariableA("VELO_HISTFILE", "shell_history.txt");
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL,
                        NULL, &si, &pi)) {
        return false;
    }
    (void)AssignProcessToJobObject(g_job, pi.hProcess);
    (void)ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    g_shell = pi.hProcess;
    g_base = -1;
    return true;
}

static void
session_end(void)
{
    if (g_out != INVALID_HANDLE_VALUE) {
        CloseHandle(g_out);
    }
    if (g_in != INVALID_HANDLE_VALUE) {
        CloseHandle(g_in);
    }
    (void)FreeConsole();
    if (g_job != NULL) {
        CloseHandle(g_job); /* ends the holder and anything left */
    }
    if (g_holder != NULL) {
        WaitForSingleObject(g_holder, 5000);
        CloseHandle(g_holder);
    }
    if (g_shell != NULL) {
        CloseHandle(g_shell);
    }
    if (AttachConsole(ATTACH_PARENT_PROCESS) && g_console_out) {
        (void)freopen("CONOUT$", "w", stdout);
    }
    (void)remove("t.txt");
    (void)remove("h.txt");
    (void)remove("shell_history.txt");
}

static bool
shell_alive(void)
{
    return g_shell != NULL && WaitForSingleObject(g_shell, 0) == WAIT_TIMEOUT;
}

typedef enum {
    ROW_BANNER,
    ROW_LINE,       /* typed; the output must be `want` */
    ROW_HAS,        /* typed; a line of the output must contain `want` */
    ROW_WAITS,      /* typed; still waiting after WAIT_MS; then `reply` */
    ROW_KEY_WAITS,  /* the same, with one key for the reply */
    ROW_IDLE_EVENT, /* the Ctrl-C event at the prompt: alive */
    ROW_STOP,       /* typed; waiting after WAIT_MS; Ctrl-C ends it */
    ROW_QUIET,      /* a wait at the prompt, then no overrun on screen */
    ROW_CRLF_FILE,  /* typed; `want` names a file whose every line is CRLF */
    ROW_EXIT,       /* typed; the process status is `want` */
    ROW_EDIT        /* typed with keys (type_keys); the output is `want` */
} row_kind_t;

typedef struct {
    const char *label;
    row_kind_t kind;
    const char *typed;
    const char *want;
    const char *reply;
    /* Why wine cannot run the row; NULL when it can. */
    const char *not_on_wine;
} row_t;

#define NO_CTRL_C_EVENT                                                        \
    "wine does not deliver GenerateConsoleCtrlEvent to a console's processes"
#define NO_PAUSE "wine's cmd /c pause does not end at the one key Windows' does"
#define NO_VT                                                                  \
    "wine's console writes VT escapes as text, so the shell reads its lines "  \
    "there without the line editor"

static const row_t g_rows[] = {
    {"banner", ROW_BANNER, NULL, NULL, NULL, NULL},
    {"assign and test", ROW_LINE, "x=1; [ $x -eq 1 ] && echo yes", "yes", NULL,
     NULL},
    {"variable", ROW_LINE, "echo $x", "1", NULL, NULL},
    {"function", ROW_LINE, "f() { echo \"hi $1\"; }; f there", "hi there", NULL,
     NULL},
    {"case", ROW_LINE, "case abc in a*) echo match;; *) echo no;; esac",
     "match", NULL, NULL},
    {"printf", ROW_LINE, "printf '%s-%s\\n' a b", "a-b", NULL, NULL},
    {"redirect", ROW_LINE, "echo hello > t.txt; cat t.txt", "hello", NULL,
     NULL},
    {"append and stdin", ROW_LINE, "echo more >> t.txt; wc -l < t.txt", "2",
     NULL, NULL},
    {"device pipe", ROW_LINE, "head -c 16 /dev/urandom | wc -c", "16", NULL,
     NULL},
    {"program status", ROW_LINE, "cmd /c \"exit 3\"", "", NULL, NULL},
    {"program status $?", ROW_LINE, "echo $?", "3", NULL, NULL},
    {"missing command", ROW_HAS, "nosuchthing", "nosuchthing", NULL, NULL},
    {"missing command $?", ROW_LINE, "echo $?", "127", NULL, NULL},
    {"program env", ROW_LINE, "X=hi cmd /c echo %X%", "hi", NULL, NULL},
    {"job and wait", ROW_LINE, "true & wait $!; echo $?", "0", NULL, NULL},
    {"program reads a key", ROW_KEY_WAITS, "cmd /c pause", NULL, "k", NO_PAUSE},
    {"program reads a key $?", ROW_LINE, "echo $?", "0", NULL, NO_PAUSE},
    {"module reads the console", ROW_WAITS, "head -n 1",
     "typed line\ntyped line", "typed line", NULL},
    {"module reads the console $?", ROW_LINE, "echo $?", "0", NULL, NULL},
    {"read reads the console", ROW_WAITS, "read v; echo \"got $v\"",
     "word\ngot word", "word", NULL},
    {"Ctrl-C event at the prompt", ROW_IDLE_EVENT, NULL, NULL, NULL,
     NO_CTRL_C_EVENT},
    {"after the Ctrl-C event", ROW_LINE, "echo alive", "alive", NULL,
     NO_CTRL_C_EVENT},
    {"Ctrl-C during ping", ROW_STOP, "ping.exe -n 30 127.0.0.1", NULL, NULL,
     NO_CTRL_C_EVENT},
    {"Ctrl-C during ping $?", ROW_LINE, "echo $?", "130", NULL,
     NO_CTRL_C_EVENT},
    {"Ctrl-C during cat /dev/zero", ROW_STOP, "cat /dev/zero > NUL", NULL, NULL,
     NO_CTRL_C_EVENT},
    {"Ctrl-C during cat /dev/zero $?", ROW_LINE, "echo $?", "130", NULL,
     NO_CTRL_C_EVENT},
    {"no overran slice", ROW_QUIET, "true", NULL, NULL, NULL},
    {"local refused", ROW_HAS, "local x=1", "syntax error", NULL, NULL},
    {"[[ refused", ROW_HAS, "[[ 1 ]]", "syntax error", NULL, NULL},
    {"session alive", ROW_LINE, "echo still", "still", NULL, NULL},
    {"help", ROW_HAS, "help", "exit", NULL, NULL},
    {"help is CRLF", ROW_CRLF_FILE, "help > h.txt", "h.txt", NULL, NULL},
    {"Left arrow and insert", ROW_EDIT, "echo XYZ{L}{L}Q", "XQYZ", NULL, NO_VT},
    {"Home, Delete and End", ROW_EDIT, "xx echo abc{H}{D}{D}{D}{E}d", "abcd",
     NULL, NO_VT},
    {"Backspace and Ctrl-W", ROW_EDIT, "echo foo bar{^w}bazz{B}", "foo baz",
     NULL, NO_VT},
    {"Ctrl-U and Ctrl-K", ROW_EDIT, "junk{^u}echo kept cut{L}{L}{L}{^k}",
     "kept", NULL, NO_VT},
    {"a line to recall", ROW_LINE, "echo hist1", "hist1", NULL, NULL},
    {"Up recalls it", ROW_EDIT, "{U}", "hist1", NULL, NO_VT},
    {"Ctrl-R finds it", ROW_EDIT, "{^r}ist1", "hist1", NULL, NO_VT},
    {"exit 4", ROW_EXIT, "exit 4", "4", NULL, NULL},
};

/* Each row's verdict, NULL for a pass: the rows run while this process is
 * on the session's console, and Unity reports them once it is back on its
 * own. */
static char g_why[sizeof(g_rows) / sizeof(g_rows[0])][1024];
static bool g_failed[sizeof(g_rows) / sizeof(g_rows[0])];
static bool g_skipped[sizeof(g_rows) / sizeof(g_rows[0])];
static size_t g_row;
static char g_text[SCREEN_COLS * ROW_MAX];

/* Records @p why, with what the screen showed, as the row's failure. */
static bool
fail_row(size_t i, const char *why, const char *got)
{
    (void)snprintf(g_why[i], sizeof(g_why[i]), "%s; screen: |%s|", why,
                   got != NULL ? got : "");
    g_failed[i] = true;
    return false;
}

static bool
type_and_wait(size_t i, const char *typed)
{
    type(typed, true);
    if (!wait_prompt(ROW_MS, g_text, sizeof(g_text))) {
        return fail_row(
            i, shell_alive() ? "no prompt came back" : "the shell ended", NULL);
    }
    return true;
}

/* A line that must still be waiting WAIT_MS after it was typed, then takes
 * the reply. */
static bool
row_waits(size_t i, const row_t *r)
{
    type(r->typed, true);
    Sleep(WAIT_MS);
    if (prompt_below(g_base)) {
        (void)wait_prompt(ROW_MS, g_text, sizeof(g_text));
        return fail_row(i, "the prompt came back before any input was typed",
                        g_text);
    }
    type(r->reply, r->kind != ROW_KEY_WAITS);
    if (!wait_prompt(ROW_MS, g_text, sizeof(g_text))) {
        return fail_row(i, "no prompt after the input", NULL);
    }
    if (r->want != NULL && strcmp(g_text, r->want) != 0) {
        return fail_row(i, r->want, g_text);
    }
    return true;
}

static bool
help_file_is_crlf(size_t i, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return fail_row(i, "the redirect made no file", NULL);
    }
    int prev = 0;
    int c;
    int lines = 0;
    bool bare = false;
    while ((c = fgetc(f)) != EOF) {
        if (c == '\n') {
            lines++;
            bare = bare || prev != '\r';
        }
        prev = c;
    }
    (void)fclose(f);
    if (lines <= 3) {
        return fail_row(i, "help wrote no table", NULL);
    }
    return bare ? fail_row(i, "a line of help ends in a bare LF", NULL) : true;
}

static bool
row_run(size_t i)
{
    const row_t *r = &g_rows[i];
    if (r->kind != ROW_BANNER && !shell_alive()) {
        return fail_row(i, "the shell is gone", NULL);
    }
    switch (r->kind) {
    case ROW_BANNER: {
        DWORD start = GetTickCount();
        while (!prompt_below(-1) && GetTickCount() - start < ROW_MS) {
            Sleep(20);
        }
        if (!wait_prompt(0, g_text, sizeof(g_text))) {
            return fail_row(i, "no banner and prompt", NULL);
        }
        return strstr(g_text, "Velo interactive shell") != NULL
                   ? true
                   : fail_row(i, "no banner", g_text);
    }
    case ROW_LINE:
        if (!type_and_wait(i, r->typed)) {
            return false;
        }
        return strcmp(g_text, r->want) == 0 ? true
                                            : fail_row(i, r->want, g_text);
    case ROW_HAS:
        if (!type_and_wait(i, r->typed)) {
            return false;
        }
        return strstr(g_text, r->want) != NULL ? true
                                               : fail_row(i, r->want, g_text);
    case ROW_WAITS:
    case ROW_KEY_WAITS:
        return row_waits(i, r);
    case ROW_IDLE_EVENT:
        ctrl_c_event();
        Sleep(500);
        if (!shell_alive()) {
            return fail_row(i, "the shell ended at a Ctrl-C at the prompt",
                            NULL);
        }
        /* The event draws a prompt of its own: the next row starts below. */
        (void)wait_prompt(2000, g_text, sizeof(g_text));
        return true;
    case ROW_STOP:
        type(r->typed, true);
        Sleep(WAIT_MS);
        if (prompt_below(g_base)) {
            (void)wait_prompt(ROW_MS, g_text, sizeof(g_text));
            return fail_row(i, "the line ended before the Ctrl-C", g_text);
        }
        ctrl_c_event();
        if (!wait_prompt(5000, g_text, sizeof(g_text))) {
            return fail_row(i, "no prompt within 5 s of the Ctrl-C", NULL);
        }
        return true;
    case ROW_QUIET: {
        Sleep(1500);
        if (!type_and_wait(i, r->typed)) {
            return false;
        }
        int end = cursor().Y;
        for (int y = 0; y <= end; y++) {
            char row[SCREEN_COLS + 1];
            if (screen_row(y, row, sizeof(row)) &&
                strstr(row, "overran slice") != NULL) {
                return fail_row(i, "the session printed 'overran slice'", row);
            }
        }
        return true;
    }
    case ROW_CRLF_FILE:
        return type_and_wait(i, r->typed) && help_file_is_crlf(i, r->want);
    case ROW_EDIT:
        type_keys(r->typed);
        if (!wait_prompt(ROW_MS, g_text, sizeof(g_text))) {
            return fail_row(i, "no prompt came back", NULL);
        }
        return strcmp(g_text, r->want) == 0 ? true
                                            : fail_row(i, r->want, g_text);
    case ROW_EXIT: {
        type(r->typed, true);
        if (WaitForSingleObject(g_shell, ROW_MS) != WAIT_OBJECT_0) {
            return fail_row(i, "the shell did not end at exit", NULL);
        }
        DWORD code = 0;
        (void)GetExitCodeProcess(g_shell, &code);
        if (code != (DWORD)atoi(r->want)) {
            char why[64];
            (void)snprintf(why, sizeof(why), "process status %lu, wanted %s",
                           (unsigned long)code, r->want);
            return fail_row(i, why, NULL);
        }
        return true;
    }
    }
    return true;
}

static void
report_row(void)
{
    if (g_skipped[g_row]) {
        TEST_IGNORE_MESSAGE(g_rows[g_row].not_on_wine);
    }
    if (!g_started) {
        TEST_FAIL_MESSAGE("no console session could be started");
    }
    if (g_failed[g_row]) {
        TEST_FAIL_MESSAGE(g_why[g_row]);
    }
}

int
main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--hold") == 0) {
        /* The console's owner, until the job ends it; a Ctrl-C is the
         * session's, not the holder's. */
        (void)SetConsoleCtrlHandler(NULL, TRUE);
        Sleep(600000);
        return 0;
    }
    DWORD n = GetModuleFileNameA(NULL, g_self, sizeof(g_self));
    if (n == 0 || n >= sizeof(g_self)) {
        return 1;
    }
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    /* VELO_SHELL_CONSOLE_ALL_ROWS=1 runs wine's skipped rows too, to see what
     * its console does with them. */
    g_wine = ntdll != NULL &&
             GetProcAddress(ntdll, "wine_get_version") != NULL &&
             getenv("VELO_SHELL_CONSOLE_ALL_ROWS") == NULL;
    size_t rows = sizeof(g_rows) / sizeof(g_rows[0]);
    g_started = session_start();
    for (size_t i = 0; i < rows && g_started; i++) {
        g_skipped[i] = g_wine && g_rows[i].not_on_wine != NULL;
        if (!g_skipped[i]) {
            (void)row_run(i);
        }
    }
    session_end();
    UNITY_BEGIN();
    for (g_row = 0; g_row < rows; g_row++) {
        velo_test_run(report_row, g_rows[g_row].label, __LINE__);
    }
    return UNITY_END();
}

#else

void
setUp(void)
{
}

void
tearDown(void)
{
}

static void
test_windows_only(void)
{
    TEST_IGNORE_MESSAGE("a Windows console; POSIX runs tools/shell_session.py "
                        "(ctest shell_session)");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_windows_only);
    return UNITY_END();
}

#endif
