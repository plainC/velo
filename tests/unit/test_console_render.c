/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_console_render.c
 * @brief Windows: what a real console shows of velo's output, which no pipe or
 *        file can. This binary, run again with --hold, keeps a hidden console
 *        of its own; the test attaches to it, sets its mode, runs each `velo`
 *        program on it and reads the screen back cell by cell.
 *
 * Two console modes: the default, where a bare LF also returns the carriage,
 * and VT processing with DISABLE_NEWLINE_AUTO_RETURN, where it does not.
 * print and fault lines end in CRLF; `write` is bytes; the tool's and the
 * runtime's other messages write through velo/text_out.h, which ends their
 * lines the same way (docs/task-stdio-design.md, *Windows*). The VELO_MEMSTATS
 * report stands for those, in
 * test_console_render_lf_residue, which compiles this file with
 * CONSOLE_RENDER_LF_RESIDUE.
 *
 * Wine's console reads back, so the default mode runs there; it returns the
 * carriage after a bare LF in any mode, so the VT cases skip there, by a
 * control the test writes itself before any program runs.
 */

#include "unity.h"

#if defined(_WIN32)

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif
#ifndef DISABLE_NEWLINE_AUTO_RETURN
#define DISABLE_NEWLINE_AUTO_RETURN 0x0008
#endif

#define VT_MODE                                                                \
    (ENABLE_PROCESSED_OUTPUT | ENABLE_WRAP_AT_EOL_OUTPUT |                     \
     ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN)

#define SCREEN_ROWS 60
#define SCREEN_COLS 120

/* What the screen held: one row of text per line, trailing blanks cut. */
typedef struct {
    char rows[SCREEN_ROWS][SCREEN_COLS + 1];
    int count;
} screen_t;

typedef enum {
    RENDERED,
    MODE_UNSUPPORTED, /* SetConsoleMode refused the mode: an old console. */
    NO_RAW_LF         /* The control's bare LF returned the carriage. */
} render_t;

static char g_self[MAX_PATH];

void
setUp(void)
{
}

void
tearDown(void)
{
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
    TEST_ASSERT_TRUE_MESSAGE(*p == '\0', "VELO_EXE fits MAX_PATH");
    out[n] = '\0';
}

static void
write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL_size_t(strlen(text), fwrite(text, 1, strlen(text), f));
    TEST_ASSERT_EQUAL_INT(0, fclose(f));
}

static const char PRINTS[] =
    "\"\"\"What a console shows.\"\"\"\n\n"
    "task main() -> int:\n"
    "    \"\"\"print, then bytes with and without CR.\"\"\"\n"
    "    print(\"p1\")\n"
    "    print(\"p2\")\n"
    "    write(stdout(), \"wcr\\r\\n\")\n"
    "    write(stdout(), \"wlf\\n\")\n"
    "    print(\"p3\")\n"
    "    return 0\n";

static const char FAULTS[] = "\"\"\"A fault line.\"\"\"\n\n"
                             "task main() -> int:\n"
                             "    \"\"\"Indexes past the end.\"\"\"\n"
                             "    xs: List[int] = []\n"
                             "    print(xs[3])\n"
                             "    return 0\n";

static bool
read_screen(HANDLE out, screen_t *s)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(out, &info)) {
        return false;
    }
    int width = info.dwSize.X < SCREEN_COLS ? info.dwSize.X : SCREEN_COLS;
    s->count = info.dwCursorPosition.Y + 1;
    if (s->count > SCREEN_ROWS) {
        s->count = SCREEN_ROWS;
    }
    for (int y = 0; y < s->count; y++) {
        wchar_t cells[SCREEN_COLS];
        DWORD got = 0;
        COORD at = {0, (SHORT)y};
        if (!ReadConsoleOutputCharacterW(out, cells, (DWORD)width, at, &got)) {
            return false;
        }
        int n = (int)got;
        while (n > 0 && cells[n - 1] == L' ') {
            n--;
        }
        for (int x = 0; x < n; x++) {
            s->rows[y][x] = cells[x] < 128 ? (char)cells[x] : '?';
        }
        s->rows[y][n] = '\0';
    }
    return true;
}

static int
row_of(const screen_t *s, const char *text)
{
    for (int y = 0; y < s->count; y++) {
        if (strstr(s->rows[y], text) != NULL) {
            return y;
        }
    }
    return -1;
}

static void
dump(const screen_t *s)
{
    for (int y = 0; y < s->count; y++) {
        char line[SCREEN_COLS + 32];
        (void)snprintf(line, sizeof(line), "row %2d: |%s|", y, s->rows[y]);
        TEST_MESSAGE(line);
    }
}

/* Runs @p cmd on the attached console, @p out and @p in its streams; false
 * when it did not end within 20 s. */
static bool
run_on_console(char *cmd, HANDLE job, HANDLE out, HANDLE in)
{
    STARTUPINFOA si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = in;
    si.hStdOutput = out;
    si.hStdError = out;
    PROCESS_INFORMATION pi;
    if (!CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL,
                        NULL, &si, &pi)) {
        return false;
    }
    (void)AssignProcessToJobObject(job, pi.hProcess);
    (void)ResumeThread(pi.hThread);
    bool ended = WaitForSingleObject(pi.hProcess, 20000) == WAIT_OBJECT_0;
    if (!ended) {
        TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return ended;
}

/* The console's carriage after a bare LF, written by the test itself: on a
 * console that honours the mode, "x" stays at column 3. */
static bool
console_keeps_the_column(HANDLE out, screen_t *s)
{
    DWORD put = 0;
    if (!WriteFile(out, "ctl\n", 4, &put, NULL) ||
        !WriteFile(out, "x\r\n", 3, &put, NULL) || !read_screen(out, s)) {
        return false;
    }
    int y = row_of(s, "ctl");
    return y >= 0 && y + 1 < s->count && strcmp(s->rows[y + 1], "   x") == 0;
}

/* Runs the programs on a console of their own in @p mode (0 for its default),
 * with VELO_MEMSTATS's report when @p memstats, and reads the screen. */
static render_t
render(DWORD mode, bool memstats, screen_t *s)
{
    write_text("console_prints.velo", PRINTS);
    write_text("console_faults.velo", FAULTS);
    char exe[MAX_PATH];
    velo_exe(exe, sizeof(exe));

    /* Everything started here dies with the job. */
    HANDLE job = CreateJobObjectA(NULL, NULL);
    TEST_ASSERT_NOT_NULL(job);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit;
    memset(&limit, 0, sizeof(limit));
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    TEST_ASSERT_TRUE(SetInformationJobObject(
        job, JobObjectExtendedLimitInformation, &limit, sizeof(limit)));

    char hold[MAX_PATH + 16];
    (void)snprintf(hold, sizeof(hold), "\"%s\" --hold", g_self);
    STARTUPINFOA si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION holder;
    TEST_ASSERT_TRUE(CreateProcessA(NULL, hold, NULL, NULL, FALSE,
                                    CREATE_NEW_CONSOLE | CREATE_SUSPENDED, NULL,
                                    NULL, &si, &holder));
    (void)AssignProcessToJobObject(job, holder.hProcess);
    (void)ResumeThread(holder.hThread);

    bool console_out =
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
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), NULL, TRUE};
    HANDLE out = attached ? CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE,
                                        FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        &inherit, OPEN_EXISTING, 0, NULL)
                          : INVALID_HANDLE_VALUE;
    HANDLE in = attached ? CreateFileA("CONIN$", GENERIC_READ | GENERIC_WRITE,
                                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                                       &inherit, OPEN_EXISTING, 0, NULL)
                         : INVALID_HANDLE_VALUE;
    bool ok = out != INVALID_HANDLE_VALUE && in != INVALID_HANDLE_VALUE;
    render_t result = RENDERED;
    if (ok && mode != 0 && !SetConsoleMode(out, mode)) {
        result = MODE_UNSUPPORTED;
    }
    if (ok && result == RENDERED && (mode & DISABLE_NEWLINE_AUTO_RETURN) &&
        !console_keeps_the_column(out, s)) {
        result = NO_RAW_LF;
    }
    bool ran = true;
    if (ok && result == RENDERED) {
        (void)SetEnvironmentVariableA("VELO_MEMSTATS", memstats ? "1" : NULL);
        const char *progs[2] = {"console_prints.velo", "console_faults.velo"};
        for (int i = 0; i < 2 && ran; i++) {
            char cmd[2 * MAX_PATH];
            (void)snprintf(cmd, sizeof(cmd), "\"%s\" --quiet %s", exe,
                           progs[i]);
            /* A program may leave the mode changed: each starts in it. */
            if (mode != 0) {
                (void)SetConsoleMode(out, mode);
            }
            ran = run_on_console(cmd, job, out, in);
        }
        (void)SetEnvironmentVariableA("VELO_MEMSTATS", NULL);
        ok = read_screen(out, s);
    }
    if (out != INVALID_HANDLE_VALUE) {
        CloseHandle(out);
    }
    if (in != INVALID_HANDLE_VALUE) {
        CloseHandle(in);
    }
    (void)FreeConsole();
    CloseHandle(job); /* ends the holder */
    WaitForSingleObject(holder.hProcess, 5000);
    CloseHandle(holder.hThread);
    CloseHandle(holder.hProcess);
    if (AttachConsole(ATTACH_PARENT_PROCESS) && console_out) {
        (void)freopen("CONOUT$", "w", stdout);
    }
    (void)remove("console_prints.velo");
    (void)remove("console_faults.velo");
    TEST_ASSERT_TRUE_MESSAGE(attached, "could not attach to the console");
    TEST_ASSERT_TRUE_MESSAGE(ok, "could not read the console back");
    if (result == RENDERED) {
        dump(s);
    }
    TEST_ASSERT_TRUE_MESSAGE(ran, "a program did not end within 20 s");
    return result;
}

static void
skip_unless_rendered(render_t r)
{
    if (r == MODE_UNSUPPORTED) {
        TEST_IGNORE_MESSAGE("this console refused VT processing and "
                            "DISABLE_NEWLINE_AUTO_RETURN (before Windows 10 "
                            "1607)");
    }
    if (r == NO_RAW_LF) {
        TEST_IGNORE_MESSAGE("this console returns the carriage after a bare "
                            "LF in spite of DISABLE_NEWLINE_AUTO_RETURN "
                            "(wine's does)");
    }
}

/* @p text starts a row at column 0, right below the row @p above (-1: any). */
static int
assert_line(const screen_t *s, const char *text, int above)
{
    int y = row_of(s, text);
    char what[96];
    (void)snprintf(what, sizeof(what), "'%s' is on screen", text);
    TEST_ASSERT_TRUE_MESSAGE(y >= 0, what);
    (void)snprintf(what, sizeof(what), "'%s' starts at column 0", text);
    TEST_ASSERT_TRUE_MESSAGE(strncmp(s->rows[y], text, strlen(text)) == 0,
                             what);
    if (above >= 0) {
        (void)snprintf(what, sizeof(what), "'%s' is on the next row", text);
        TEST_ASSERT_EQUAL_INT_MESSAGE(above + 1, y, what);
    }
    return y;
}

/* Every row holding a memstats line starts with it. */
static void
assert_memstats_at_column_0(const screen_t *s)
{
    int seen = 0;
    for (int y = 0; y < s->count; y++) {
        if (strstr(s->rows[y], "velo-memstats") == NULL) {
            continue;
        }
        seen++;
        char what[SCREEN_COLS + 64];
        (void)snprintf(what, sizeof(what),
                       "an LF-only line does not start at column 0: |%s|",
                       s->rows[y]);
        TEST_ASSERT_TRUE_MESSAGE(strncmp(s->rows[y], "velo-memstats", 13) == 0,
                                 what);
    }
    TEST_ASSERT_TRUE_MESSAGE(seen > 1, "the VELO_MEMSTATS report is shown");
}

#if !defined(CONSOLE_RENDER_LF_RESIDUE)

/* The default console: every line, CRLF or LF, starts at column 0. */
static void
test_the_default_console_shows_each_line_at_column_0(void)
{
    static screen_t s;
    (void)render(0, false, &s);
    int y = assert_line(&s, "p1", -1);
    y = assert_line(&s, "p2", y);
    y = assert_line(&s, "wcr", y);
    y = assert_line(&s, "wlf", y);
    y = assert_line(&s, "p3", y);
    (void)assert_line(&s, "velo: ", -1);
    TEST_ASSERT_TRUE(row_of(&s, "runtime error") >= 0);
}

/* With VT on and no auto return a bare LF keeps the column. print and a fault
 * line say CRLF and stay at column 0. A `write` of LF alone is bytes, so the
 * next line starts where it stopped. */
static void
test_a_vt_console_shows_print_and_faults_at_column_0(void)
{
    static screen_t s;
    skip_unless_rendered(render(VT_MODE, false, &s));
    int y = assert_line(&s, "p1", -1);
    y = assert_line(&s, "p2", y);
    y = assert_line(&s, "wcr", y);
    int wlf = assert_line(&s, "wlf", y);
    int p3 = row_of(&s, "p3");
    TEST_ASSERT_EQUAL_INT_MESSAGE(wlf + 1, p3, "'p3' is on the next row");
    TEST_ASSERT_EQUAL_STRING_MESSAGE("   p3", s.rows[p3],
                                     "after write's bare LF, p3 keeps the "
                                     "column: bytes are bytes");
    (void)assert_line(&s, "velo: ", -1);
}

/* What still ends in LF alone, on the default console: column 0. */
static void
test_the_default_console_shows_the_lf_messages_at_column_0(void)
{
    static screen_t s;
    (void)render(0, true, &s);
    assert_memstats_at_column_0(&s);
}

#else

/* The runtime's report on a VT console with no auto return: its lines end as
 * print's do, so each starts at column 0. A staircase names the line. */
static void
test_a_vt_console_shows_the_lf_messages_at_column_0(void)
{
    static screen_t s;
    skip_unless_rendered(render(VT_MODE, true, &s));
    assert_memstats_at_column_0(&s);
}

#endif

int
main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--hold") == 0) {
        Sleep(60000); /* the console's owner, until the job ends it */
        return 0;
    }
    DWORD n = GetModuleFileNameA(NULL, g_self, sizeof(g_self));
    if (n == 0 || n >= sizeof(g_self)) {
        return 1;
    }
    UNITY_BEGIN();
#if !defined(CONSOLE_RENDER_LF_RESIDUE)
    RUN_TEST(test_the_default_console_shows_each_line_at_column_0);
    RUN_TEST(test_a_vt_console_shows_print_and_faults_at_column_0);
    RUN_TEST(test_the_default_console_shows_the_lf_messages_at_column_0);
#else
    RUN_TEST(test_a_vt_console_shows_the_lf_messages_at_column_0);
#endif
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
    TEST_IGNORE_MESSAGE("a Windows console");
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_windows_only);
    return UNITY_END();
}

#endif
