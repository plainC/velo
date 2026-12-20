/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file child.c
 * @brief velo_test_child: the command the `subprocess` lang cases run
 *        (tests/lang_cases/codegen/44_subprocess.velo), the same program on
 *        POSIX and on Windows, so no case depends on `sh`.
 *
 * Its arguments are a list of steps, run in order:
 *
 *   out TEXT        TEXT and a newline to stdout
 *   err TEXT        TEXT and a newline to stderr
 *   cat             stdin to stdout, until end of file
 *   lines N A B     N times: A and a newline to stdout, B and one to stderr
 *   zeros N         N zero bytes to stdout
 *   getline TEXT    one line of stdin, written to stdout after TEXT
 *   skiplines N     N lines of stdin read and dropped
 *   closein         stdin closed
 *   sleep MS        MS milliseconds
 *   exit N          exits with status N
 *   sleeper         starts itself (argv[0], a path: no PATH search) as
 *                   `sleep 300000`, prints that pid, waits
 *   gone PID        exits 0 once PID has ended, 1 after ten seconds
 *   kill9           POSIX: dies of SIGKILL
 *   noterm          POSIX: ignores SIGTERM from here on (only SIGKILL ends
 *                   it); nothing on Windows
 *   cwd             the last segment of its working directory (UTF-8)
 *   mkdir NAME      makes directory NAME (UTF-8, wide on Windows: velo's own
 *                   file calls there are ANSI until file-api F7)
 *   rmdir NAME      removes it
 *   getenv NAME     NAME's value (UTF-8), or <unset>
 *   envlen NAME     the length of NAME's value, or -1 when unset
 *   envcount        how many environment entries it has (Windows: less the
 *                   hidden `=X:` ones)
 *
 * Every write is flushed at once: a case that hands two streams one file reads
 * them in the order they were written. A write that fails exits 3.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
// clang-format off
/* shellapi.h needs windows.h first; sorting would put it above. */
#include <windows.h>
#include <shellapi.h> /* CommandLineToArgvW */
// clang-format on
#else
#include <errno.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
extern char **environ;
#endif

static void
put(FILE *f, const char *text, size_t n)
{
    if (n > 0 && fwrite(text, 1, n, f) != n) {
        exit(3);
    }
    if (fflush(f) != 0) {
        exit(3);
    }
}

static void
put_line(FILE *f, const char *text)
{
    size_t n = strlen(text);
    if (fwrite(text, 1, n, f) != n || fputc('\n', f) == EOF) {
        exit(3);
    }
    if (fflush(f) != 0) {
        exit(3);
    }
}

static void
nap_ms(long ms)
{
#if defined(_WIN32)
    Sleep((DWORD)ms);
#else
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
#endif
}

static void
copy_stdin(void)
{
    char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, stdin)) > 0) {
        put(stdout, buf, n);
    }
}

static void
write_zeros(long n)
{
    static const char zero[65536];
    while (n > 0) {
        size_t step = n < (long)sizeof zero ? (size_t)n : sizeof zero;
        put(stdout, zero, step);
        n -= (long)step;
    }
}

/* One line of stdin, its newline kept; false at end of file. */
static int
read_line(char *buf, size_t cap)
{
    if (fgets(buf, (int)cap, stdin) == NULL) {
        return 0;
    }
    return 1;
}

static void
close_stdin(void)
{
#if defined(_WIN32)
    (void)_close(0);
#else
    (void)close(0);
#endif
}

/* The last segment of the working directory, as UTF-8. */
static void
put_cwd(void)
{
    char text[4096];
#if defined(_WIN32)
    wchar_t wide[2048];
    DWORD n = GetCurrentDirectoryW(2048, wide);
    if (n == 0 || n >= 2048 ||
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, text, sizeof text, NULL,
                            NULL) == 0) {
        exit(4);
    }
#else
    if (getcwd(text, sizeof text) == NULL) {
        exit(4);
    }
#endif
    const char *last = text;
    for (const char *c = text; *c != '\0'; c++) {
        if ((*c == '/' || *c == '\\') && c[1] != '\0') {
            last = c + 1;
        }
    }
    put_line(stdout, last);
}

/* mkdir or rmdir of a UTF-8 name; exits 4 when it fails. */
static void
make_or_remove_dir(const char *name, int make)
{
#if defined(_WIN32)
    wchar_t wide[1024];
    if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 1024) == 0) {
        exit(4);
    }
    BOOL ok = make ? CreateDirectoryW(wide, NULL) : RemoveDirectoryW(wide);
    if (!ok) {
        exit(4);
    }
#else
    if ((make ? mkdir(name, 0755) : rmdir(name)) != 0) {
        exit(4);
    }
#endif
}

/* NAME's value as UTF-8, malloc'd; NULL when unset. */
static char *
env_value(const char *name)
{
#if defined(_WIN32)
    wchar_t wname[256];
    if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wname, 256) == 0) {
        exit(4);
    }
    DWORD need = GetEnvironmentVariableW(wname, NULL, 0);
    if (need == 0) {
        return NULL;
    }
    wchar_t *w = malloc(need * sizeof(wchar_t));
    if (w == NULL || GetEnvironmentVariableW(wname, w, need) >= need) {
        exit(4);
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *out = n > 0 ? malloc((size_t)n) : NULL;
    if (out == NULL) {
        exit(4);
    }
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, n, NULL, NULL);
    free(w);
    return out;
#else
    const char *v = getenv(name);
    char *out = v != NULL ? malloc(strlen(v) + 1) : NULL;
    if (out != NULL) {
        memcpy(out, v, strlen(v) + 1);
    }
    return out;
#endif
}

static long
env_count(void)
{
    long n = 0;
#if defined(_WIN32)
    wchar_t *block = GetEnvironmentStringsW();
    for (const wchar_t *w = block; w != NULL && *w != L'\0';
         w += wcslen(w) + 1) {
        n += w[0] != L'=';
    }
    if (block != NULL) {
        FreeEnvironmentStringsW(block);
    }
#else
    for (char **e = environ; *e != NULL; e++) {
        n++;
    }
#endif
    return n;
}

/* Starts `<self> sleep 300000`, prints its pid, waits for it. */
static int
run_sleeper(const char *self)
{
#if defined(_WIN32)
    char line[MAX_PATH + 32];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    (void)snprintf(line, sizeof line, "\"%s\" sleep 300000", self);
    if (!CreateProcessA(NULL, line, NULL, NULL, FALSE, 0, NULL, NULL, &si,
                        &pi)) {
        return 2;
    }
    char pid[32];
    (void)snprintf(pid, sizeof pid, "%lu", (unsigned long)pi.dwProcessId);
    put_line(stdout, pid);
    (void)WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
#else
    char sleep_op[] = "sleep";
    char sleep_ms[] = "300000";
    char *const args[] = {(char *)self, sleep_op, sleep_ms, NULL};
    pid_t pid;
    if (posix_spawn(&pid, self, NULL, NULL, args, environ) != 0) {
        return 2;
    }
    char text[32];
    (void)snprintf(text, sizeof text, "%ld", (long)pid);
    put_line(stdout, text);
    int status;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return 0;
#endif
}

/* 0 once `pid` has ended, 1 when it is still there after ten seconds. */
static int
wait_gone(long pid)
{
#if defined(_WIN32)
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
    if (h == NULL) {
        /* No such process; any other refusal proves nothing. */
        return GetLastError() == ERROR_INVALID_PARAMETER ? 0 : 1;
    }
    DWORD w = WaitForSingleObject(h, 10000);
    CloseHandle(h);
    return w == WAIT_OBJECT_0 ? 0 : 1;
#else
    for (int i = 0; i < 200; i++) {
        if (kill((pid_t)pid, 0) != 0 && errno == ESRCH) {
            return 0;
        }
        nap_ms(50);
    }
    return 1;
#endif
}

#if defined(_WIN32)
/* The arguments as UTF-8: main's are in the ANSI code page, which loses what
 * it cannot spell. Never freed: they live as long as the process. */
static char **
utf8_argv(int *argc)
{
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), argc);
    char **out = wide != NULL ? calloc((size_t)*argc + 1, sizeof(*out)) : NULL;
    if (out == NULL) {
        exit(4);
    }
    for (int i = 0; i < *argc; i++) {
        int n =
            WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, NULL, 0, NULL, NULL);
        out[i] = n > 0 ? malloc((size_t)n) : NULL;
        if (out[i] == NULL) {
            exit(4);
        }
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, out[i], n, NULL, NULL);
    }
    return out;
}
#endif

int
main(int argc, char **argv)
{
#if defined(_WIN32)
    (void)_setmode(0, _O_BINARY);
    (void)_setmode(1, _O_BINARY);
    (void)_setmode(2, _O_BINARY);
    argv = utf8_argv(&argc);
#endif
    for (int i = 1; i < argc; i++) {
        const char *op = argv[i];
        const char *a = i + 1 < argc ? argv[i + 1] : "";
        if (strcmp(op, "out") == 0) {
            put_line(stdout, a);
            i++;
        } else if (strcmp(op, "err") == 0) {
            put_line(stderr, a);
            i++;
        } else if (strcmp(op, "cat") == 0) {
            copy_stdin();
        } else if (strcmp(op, "lines") == 0 && i + 3 < argc) {
            long n = strtol(argv[i + 1], NULL, 10);
            for (long k = 0; k < n; k++) {
                put_line(stdout, argv[i + 2]);
                put_line(stderr, argv[i + 3]);
            }
            i += 3;
        } else if (strcmp(op, "zeros") == 0) {
            write_zeros(strtol(a, NULL, 10));
            i++;
        } else if (strcmp(op, "getline") == 0) {
            char buf[4096];
            if (read_line(buf, sizeof buf)) {
                /* One flush: two would let a reader see the prefix alone. */
                if (fwrite(a, 1, strlen(a), stdout) != strlen(a)) {
                    exit(3);
                }
                put(stdout, buf, strlen(buf));
            }
            i++;
        } else if (strcmp(op, "skiplines") == 0) {
            char buf[4096];
            long n = strtol(a, NULL, 10);
            for (long k = 0; k < n && read_line(buf, sizeof buf); k++) {
            }
            i++;
        } else if (strcmp(op, "closein") == 0) {
            close_stdin();
        } else if (strcmp(op, "sleep") == 0) {
            nap_ms(strtol(a, NULL, 10));
            i++;
        } else if (strcmp(op, "exit") == 0) {
            return (int)strtol(a, NULL, 10);
        } else if (strcmp(op, "sleeper") == 0) {
            return run_sleeper(argv[0]);
        } else if (strcmp(op, "cwd") == 0) {
            put_cwd();
        } else if (strcmp(op, "mkdir") == 0 || strcmp(op, "rmdir") == 0) {
            make_or_remove_dir(a, op[0] == 'm');
            i++;
        } else if (strcmp(op, "getenv") == 0 || strcmp(op, "envlen") == 0) {
            char *v = env_value(a);
            char text[32];
            if (op[0] == 'e') {
                (void)snprintf(text, sizeof text, "%ld",
                               v != NULL ? (long)strlen(v) : -1L);
            }
            put_line(stdout, op[0] == 'e' ? text : v != NULL ? v : "<unset>");
            free(v);
            i++;
        } else if (strcmp(op, "envcount") == 0) {
            char text[32];
            (void)snprintf(text, sizeof text, "%ld", env_count());
            put_line(stdout, text);
        } else if (strcmp(op, "gone") == 0) {
            return wait_gone(strtol(a, NULL, 10));
#if !defined(_WIN32)
        } else if (strcmp(op, "kill9") == 0) {
            (void)raise(SIGKILL);
#endif
        } else if (strcmp(op, "noterm") == 0) {
#if !defined(_WIN32)
            (void)signal(SIGTERM, SIG_IGN);
#endif
        } else {
            (void)fprintf(stderr, "velo_test_child: unknown step %s\n", op);
            return 2;
        }
    }
    return 0;
}
