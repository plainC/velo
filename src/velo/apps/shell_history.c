/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file shell_history.c
 * @brief The REPL's history: the lines a session at a terminal kept, in memory
 *        and in a file (docs/shell.md, *History*).
 *
 * The file is $XDG_STATE_HOME/velo/shell_history, else
 * ~/.local/state/velo/shell_history, and %LOCALAPPDATA%\velo\shell_history on
 * Windows; each kept line is appended as it is kept, so a session that ends
 * any way keeps what it had. At most VELO_APPS_SHELL_HISTORY_MAX lines are
 * read back, and a file grown past twice that is cut to that at the open.
 * Only the REPL's task calls these.
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/apps/shell_host.h"

#if defined(_WIN32)
#include <direct.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define HISTORY_PATH_MAX 1024

static char *g_lines[VELO_APPS_SHELL_HISTORY_MAX];
static size_t g_count;
static char g_path[HISTORY_PATH_MAX];
static bool g_opened;

static int
history_mkdir(const char *dir)
{
#if defined(_WIN32)
    return _mkdir(dir);
#else
    return mkdir(dir, 0700);
#endif
}

/* Makes each directory above @p path's last separator that is missing. A
 * failure shows later, as a file that does not open. */
static void
history_make_dirs(char *path)
{
    for (char *p = path + 1; *p != '\0'; p++) {
        if (*p != '/' && *p != '\\') {
            continue;
        }
        char sep = *p;
        *p = '\0';
        (void)history_mkdir(path);
        *p = sep;
    }
}

/* The file's path into g_path; false when no directory can be named. */
static bool
history_resolve(void)
{
    const char *over = getenv("VELO_HISTFILE");
    int n = -1;
    if (over != NULL) {
        if (over[0] == '\0') {
            return false; /* set and empty: no file */
        }
        n = snprintf(g_path, sizeof(g_path), "%s", over);
    } else {
#if defined(_WIN32)
        const char *base = getenv("LOCALAPPDATA");
        if (base != NULL && base[0] != '\0') {
            n = snprintf(g_path, sizeof(g_path), "%s\\velo\\shell_history",
                         base);
        }
#else
        const char *state = getenv("XDG_STATE_HOME");
        const char *home = getenv("HOME");
        if (state != NULL && state[0] == '/') {
            n = snprintf(g_path, sizeof(g_path), "%s/velo/shell_history",
                         state);
        } else if (home != NULL && home[0] == '/') {
            n = snprintf(g_path, sizeof(g_path),
                         "%s/.local/state/velo/shell_history", home);
        }
#endif
    }
    return n > 0 && (size_t)n < sizeof(g_path);
}

/* @p path opened to write, appending or from empty; the owner's alone on
 * POSIX (0600), as a shell's history is. */
static FILE *
history_create(const char *path, bool append)
{
#if defined(_WIN32)
    return fopen(path, append ? "ab" : "wb");
#else
    int flags = O_WRONLY | O_CREAT | O_CLOEXEC | (append ? O_APPEND : O_TRUNC);
    int fd = open(path, flags, 0600);
    if (fd < 0) {
        return NULL;
    }
    FILE *f = fdopen(fd, append ? "ab" : "wb");
    if (f == NULL) {
        (void)close(fd);
    }
    return f;
#endif
}

static void
history_push(const char *line)
{
    size_t n = strlen(line);
    char *copy = malloc(n + 1);
    if (copy == NULL) {
        return;
    }
    memcpy(copy, line, n + 1);
    if (g_count == VELO_APPS_SHELL_HISTORY_MAX) {
        free(g_lines[0]);
        for (size_t i = 1; i < g_count; i++) {
            g_lines[i - 1] = g_lines[i];
        }
        g_count--;
    }
    g_lines[g_count++] = copy;
}

/* Writes the lines in memory over the file, through a temporary beside it. */
static void
history_rewrite(void)
{
    char tmp[HISTORY_PATH_MAX + 8];
    int n = snprintf(tmp, sizeof(tmp), "%s.new", g_path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) {
        return;
    }
    FILE *f = history_create(tmp, false);
    if (f == NULL) {
        return;
    }
    bool ok = true;
    for (size_t i = 0; i < g_count && ok; i++) {
        /* The file's lines end in LF on every platform: data. */
        ok = fputs(g_lines[i], f) >= 0 && /* text-eol: data */
             fputc('\n', f) != EOF;       /* text-eol: data */
    }
    ok = fclose(f) == 0 && ok;
#if defined(_WIN32)
    bool moved = ok && MoveFileExA(tmp, g_path, MOVEFILE_REPLACE_EXISTING);
#else
    bool moved = ok && rename(tmp, g_path) == 0;
#endif
    if (!moved) {
        (void)remove(tmp);
    }
}

int64_t
velo_apps_shell_history_open(void)
{
    if (g_opened) {
        return (int64_t)g_count;
    }
    g_opened = true;
    if (!history_resolve()) {
        g_path[0] = '\0';
        return 0;
    }
    history_make_dirs(g_path);
    FILE *f = fopen(g_path, "rb");
    if (f == NULL) {
        return 0;
    }
    /* A line longer than the shell takes is none this shell wrote: skipped. */
    char line[VELO_APPS_SHELL_LINE_MAX];
    size_t len = 0;
    bool over = false;
    size_t taken = 0;
    for (;;) {
        int c = fgetc(f);
        if (c == EOF || c == '\n') {
            while (len > 0 && line[len - 1] == '\r') {
                len--;
            }
            if (!over && len > 0) {
                line[len] = '\0';
                history_push(line);
                taken++;
            }
            len = 0;
            over = false;
            if (c == EOF) {
                break;
            }
        } else if (len + 1 < sizeof(line)) {
            line[len++] = (char)c;
        } else {
            over = true;
        }
    }
    (void)fclose(f);
    if (taken > (size_t)2 * VELO_APPS_SHELL_HISTORY_MAX) {
        history_rewrite();
    }
    return (int64_t)g_count;
}

int64_t
velo_apps_shell_history_add(const char *line)
{
    if (line == NULL || line[0] == '\0' || line[0] == ' ' || line[0] == '\t' ||
        strpbrk(line, "\r\n") != NULL) {
        return 0;
    }
    if (g_count > 0 && strcmp(g_lines[g_count - 1], line) == 0) {
        return 0;
    }
    history_push(line);
    if (g_path[0] != '\0') {
        FILE *f = history_create(g_path, true);
        if (f != NULL) {
            (void)fputs(line, f); /* text-eol: data */
            (void)fputc('\n', f); /* text-eol: data */
            (void)fclose(f);
        }
    }
    return 1;
}

int64_t
velo_apps_shell_history_count(void)
{
    return (int64_t)g_count;
}

const char *
velo_apps_shell_history_get(int64_t i)
{
    return i >= 0 && (size_t)i < g_count ? g_lines[i] : "";
}
