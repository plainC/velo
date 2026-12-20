/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_helpers.h
 * @brief Custom Unity assertion macros for the Velo project testing suite.
 *
 * This module provides domain-specific testing macros that wrap the base Unity
 * framework assertions. These helpers provide descriptive error messages and
 * standardize how core objects are validated across unit and integration tests.
 */

#ifndef TEST_HELPERS_H
#define TEST_HELPERS_H

#ifdef _WIN32
#include <io.h> /* _dup/_dup2/_close: the stdout-capture redirect */

/* Lean, as src/platform.h: the full <windows.h> brings rpcndr.h, which defines
 * `small` (and `hyper`) as macros, and objbase.h's `interface`, into every test
 * TU, where those are ordinary identifiers. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

/* psapi.h itself uses ULONG_PTR/PVOID without including <windows.h>, so it
 * must come after it -- this comment and the blank line above each keep
 * clang-format's alphabetical sort from reordering them (which would
 * otherwise put "p" before "w" and break the cross build: MEASURED,
 * "unknown type name 'ULONG_PTR'" from psapi.h; verified against both
 * guards independently). */
#include <psapi.h> /* GetProcessMemoryInfo: velo_get_peak_rss_kb */
#else
#include <signal.h>       /* SIGPIPE: velo_test_ignore_sigpipe */
#include <sys/resource.h> /* getrusage: velo_get_peak_rss_kb */
#include <time.h>
#include <unistd.h> /* dup/dup2/close, execv: velo_test_reexec */
#if defined(__APPLE__)
#include <mach-o/dyld.h> /* _NSGetExecutablePath: velo_test_reexec */
#include <stdint.h>      /* uint32_t */
#endif
#endif

#include <stdio.h>
#include <stdlib.h>

#include "unity.h"

/*
 * The descriptor calls are spelled differently by the MSVC CRT: they live in
 * <io.h> under _-prefixed names, and <unistd.h> does not exist there at all.
 * A test that reaches for <unistd.h> directly therefore builds on Linux and
 * MinGW but not in Visual Studio (issue #15 — test_lang_vm.c). Keep the
 * spelling HERE, once, rather than per-file: this header is already the
 * test-side platform seam (velo_get_monotonic_time, velo_open_memstream).
 * MSVC does also declare the bare POSIX names, but deprecates them, so the
 * _-prefixed spellings are the ones that stay warning-free.
 */
#ifdef _WIN32
#define VELO_TEST_DUP _dup
#define VELO_TEST_DUP2 _dup2
#define VELO_TEST_CLOSE _close
#define VELO_TEST_FILENO _fileno
#else
#define VELO_TEST_DUP dup
#define VELO_TEST_DUP2 dup2
#define VELO_TEST_CLOSE close
#define VELO_TEST_FILENO fileno
#endif

/**
 * @brief Asserts that a Velo object's internal reference count matches the
 *        expected value.
 *
 * This macro directly inspects the `refcount` field of the provided object.
 * If the value does not match, the test fails, printing the file name, line
 * number, expected value, and actual value via Unity.
 *
 * @param expected_count The expected uint32_t value of the reference counter.
 * @param velo_obj       A pointer to the Velo object instance under test.
 *
 * @note This macro evaluates its arguments multiple times. Avoid passing
 *       expressions with side effects (e.g., `++count` or function calls) as
 *       arguments.
 */
#define ASSERT_REF_COUNT(expected_count, velo_obj)                             \
    TEST_ASSERT_EQUAL_UINT32_MESSAGE((expected_count), (velo_obj)->refcount,   \
                                     "Reference count mismatch on object!")

/**
 * @brief Retrieves the current value of the platform's high-resolution
 * monotonic timer.
 *
 * This function provides a unified cross-platform wrapper for timing and
 * benchmarking. It utilizes Windows QueryPerformanceCounter (QPC) on Windows
 * systems and clock_gettime(CLOCK_MONOTONIC) on POSIX-compliant systems.
 *
 * The returned time represents elapsed seconds from an arbitrary fixed point in
 * the past (usually system boot). Because it is monotonic, it is guaranteed
 * never to decrease or jump due to manual system clock adjustments or NTP time
 * synchronization.
 *
 * @note To measure an elapsed interval, call this function at the start and end
 * of a block of code and compute the difference (end - start).
 *
 * @return double The current monotonic time in seconds, with sub-microsecond
 * precision.
 *
 * @threadsafe Yes. This function can be called concurrently from multiple
 * threads.
 */
static double
velo_get_monotonic_time(void)
{
#ifdef _WIN32
    LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
#endif
}

/**
 * @brief Peak resident-set size of this process so far, in kilobytes.
 *
 * A second portable seam alongside @ref velo_get_monotonic_time, for the same
 * reason (gitea #245): a benchmark that wants to report memory pressure must
 * not reach for a POSIX-only call directly, since that breaks the Windows
 * cross-build (`bench/bench_ptrie.c` included `<sys/resource.h>`
 * unconditionally before this existed). POSIX reads it off @c getrusage (Linux
 * reports kilobytes already; this is not corrected for a BSD/Darwin
 * byte-granularity @c ru_maxrss, which this project does not target). Windows
 * reads @c PROCESS_MEMORY_COUNTERS::PeakWorkingSetSize via
 * @c GetProcessMemoryInfo, which maps to @c K32GetProcessMemoryInfo (an export
 * of @c kernel32.dll itself on Windows 7 and later, the project's floor) — so,
 * unlike a raw @c clock_gettime under this mingw-w64 toolchain (MEASURED:
 * needs @c -lwinpthread, which drags @c libwinpthread-1.dll in at run time),
 * this needs no extra link library and no @c psapi.lib on either toolchain.
 *
 * @return Peak RSS in kilobytes, or -1 if neither mechanism is available (no
 *         platform this project targets takes that arm today).
 */
static long
velo_get_peak_rss_kb(void)
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return -1;
    }
    return (long)(pmc.PeakWorkingSetSize / 1024);
#elif defined(__linux__) || defined(__unix__) || defined(__APPLE__)
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) != 0) {
        return -1;
    }
    return ru.ru_maxrss; /* kilobytes on Linux */
#else
    return -1;
#endif
}

/**
 * @brief Gives this process the same SIGPIPE disposition the runtime's own
 *        entry points have: ignored.
 *
 * `src/velo/main.c` and `tests/system/codegen_driver.c` both ignore SIGPIPE,
 * precisely so a write into a peer that has already closed comes back as an
 * EPIPE VALUE instead of killing the process outright. A test harness that
 * runs the VM IN ITS OWN PROCESS is a third such entry point: without this the
 * two halves of a differential run in different environments, and a case whose
 * peer hangs up mid-session (`tls_http_peer_close_is_400`, gitea #128) takes
 * the whole harness down mid-run — the C backend's program answers, the VM's
 * dies of a signal, and the suite reports a truncated log rather than a result.
 *
 * Call it once from a test's `main`, before `UNITY_BEGIN`. A no-op on Windows,
 * which has no SIGPIPE. Asserts nothing, by the return-value convention this
 * header's block comment below explains — and it reaches for `<signal.h>`
 * only, never `<unistd.h>` (issue #15).
 */
static void
velo_test_ignore_sigpipe(void)
{
#if !defined(_WIN32)
    signal(SIGPIPE, SIG_IGN);
#endif
}

#if !defined(_WIN32)
/**
 * @brief Replace this process with a fresh run of its own executable, with
 *        @p argv0 as its argv[0] and no other argument; the environment is
 *        kept. For a test that needs a process with none of this one's state
 *        (a fork keeps no thread but the caller's).
 *
 * The executable is found as the platform names it: `_NSGetExecutablePath`
 * on macOS, `/proc/self/exe` on Linux, else @p argv0 itself (main's argv[0],
 * searched on PATH when it holds no slash). Returns only when
 * every exec failed. Asserts nothing (this header's rule).
 */
static void
velo_test_reexec(const char *argv0)
{
    char *const args[] = {(char *)argv0, NULL};
#if defined(__APPLE__)
    char path[4096];
    uint32_t size = (uint32_t)sizeof path;
    if (_NSGetExecutablePath(path, &size) == 0) {
        (void)execv(path, args);
    }
#elif defined(__linux__)
    (void)execv("/proc/self/exe", args);
#endif
    (void)execvp(argv0, args);
}
#endif

/**
 * @brief Opens a temporary file or memstream based on platform support.
 *
 * @note On Windows buf and sz are not updated automatically. Use
 *       velo_close_memstream to close the stream before accessing them.
 */
static FILE *
velo_open_memstream(char **buf, size_t *sz)
{
#ifdef _WIN32
    return tmpfile();
#else
    return open_memstream(buf, sz);
#endif
}

#ifdef _WIN32
/* MinGW and MSVC have no POSIX setenv/unsetenv; the CRT's _putenv_s updates
 * the environment block getenv() reads, and "" removes a name. */
static int
setenv(const char *name, const char *value, int overwrite)
{
    (void)overwrite;
    return _putenv_s(name, value);
}

static int
unsetenv(const char *name)
{
    return _putenv_s(name, "");
}
#endif

#ifdef _WIN32
static char *
velo__win_close_memstream(FILE *f, size_t *out_sz)
{
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    char *buf = malloc(size + 1);
    if (buf) {
        fread(buf, 1, size, f);
        buf[size] = '\0'; // Ensure null-termination to match open_memstream
        *out_sz = size;
    }
    fclose(f); // Closes and automatically deletes the temporary file
    return buf;
}
#endif

/**
 * @brief Closes a temporary file or memstream based on platform support.
 */
static void
velo_close_memstream(FILE *mem, char **buf, size_t *sz)
{
#ifdef _WIN32
    *buf = velo__win_close_memstream(mem, sz);
#else
    fclose(mem); // POSIX automatically updates buf and sz right here
#endif
}

/*
 * The capture pair below reports failure through its RETURN VALUE and never
 * asserts. That is deliberate: benches include this header for
 * velo_get_monotonic_time and do NOT link Unity, so a TEST_ASSERT_* inside a
 * static function here emits an UnityFail reference into every including TU
 * and fails the bench link. Unity may appear in this header only inside
 * MACROS (see ASSERT_REF_COUNT), which stay uninstantiated until used.
 */

/**
 * @brief Redirects stdout into a fresh temporary file.
 *
 * For a test that pins what a program PRINTS. Pair every call with
 * velo_capture_stdout_end, passing back both the returned stream and the
 * descriptor stored in @p saved_fd — until then stdout goes to the capture
 * file, so anything printed in between is invisible on the console.
 *
 * @param saved_fd Receives a duplicate of the original stdout descriptor, or
 *                 -1 if the capture could not be set up.
 * @return The capture stream, or NULL on failure (stdout is left untouched).
 */
static FILE *
velo_capture_stdout_begin(int *saved_fd)
{
    fflush(stdout);
    *saved_fd = VELO_TEST_DUP(VELO_TEST_FILENO(stdout));
    if (*saved_fd < 0) {
        return NULL;
    }
    FILE *cap = tmpfile();
    if (cap == NULL) {
        VELO_TEST_CLOSE(*saved_fd);
        *saved_fd = -1;
        return NULL;
    }
    if (VELO_TEST_DUP2(VELO_TEST_FILENO(cap), VELO_TEST_FILENO(stdout)) < 0) {
        fclose(cap);
        VELO_TEST_CLOSE(*saved_fd);
        *saved_fd = -1;
        return NULL;
    }
    return cap;
}

/**
 * @brief Restores stdout and reads back what was captured.
 *
 * Closes @p cap and the saved descriptor either way. @p out is always
 * NUL-terminated, truncated to @p out_sz - 1 bytes.
 *
 * @return 0 on success, -1 if stdout could not be restored or the capture
 *         could not be rewound.
 */
static int
velo_capture_stdout_end(int saved_fd, FILE *cap, char *out, size_t out_sz)
{
    fflush(stdout);
    int rc = VELO_TEST_DUP2(saved_fd, VELO_TEST_FILENO(stdout)) < 0 ? -1 : 0;
    if (VELO_TEST_CLOSE(saved_fd) != 0) {
        rc = -1;
    }
    if (fseek(cap, 0, SEEK_SET) != 0) {
        rc = -1;
    } else {
        size_t n = fread(out, 1, out_sz - 1, cap);
        out[n] = '\0';
    }
    fclose(cap);
    return rc;
}

/**
 * @brief Redirects stderr into a fresh temporary file. The stderr twin of
 * @ref velo_capture_stdout_begin — same shape, same failure-by-return-value
 * convention (see the block comment above it), for a test that pins what a
 * program writes to stderr rather than stdout (e.g. a loud misconfiguration
 * warning that has no other observable — backlog #80 slice 80-1's S2).
 *
 * @param saved_fd Receives a duplicate of the original stderr descriptor, or
 *                 -1 if the capture could not be set up.
 * @return The capture stream, or NULL on failure (stderr is left untouched).
 */
static FILE *
velo_capture_stderr_begin(int *saved_fd)
{
    fflush(stderr);
    *saved_fd = VELO_TEST_DUP(VELO_TEST_FILENO(stderr));
    if (*saved_fd < 0) {
        return NULL;
    }
    FILE *cap = tmpfile();
    if (cap == NULL) {
        VELO_TEST_CLOSE(*saved_fd);
        *saved_fd = -1;
        return NULL;
    }
    if (VELO_TEST_DUP2(VELO_TEST_FILENO(cap), VELO_TEST_FILENO(stderr)) < 0) {
        fclose(cap);
        VELO_TEST_CLOSE(*saved_fd);
        *saved_fd = -1;
        return NULL;
    }
    return cap;
}

/**
 * @brief Restores stderr and reads back what was captured. The stderr twin
 * of @ref velo_capture_stdout_end.
 *
 * @return 0 on success, -1 if stderr could not be restored or the capture
 *         could not be rewound.
 */
static int
velo_capture_stderr_end(int saved_fd, FILE *cap, char *out, size_t out_sz)
{
    fflush(stderr);
    int rc = VELO_TEST_DUP2(saved_fd, VELO_TEST_FILENO(stderr)) < 0 ? -1 : 0;
    if (VELO_TEST_CLOSE(saved_fd) != 0) {
        rc = -1;
    }
    if (fseek(cap, 0, SEEK_SET) != 0) {
        rc = -1;
    } else {
        size_t n = fread(out, 1, out_sz - 1, cap);
        out[n] = '\0';
    }
    fclose(cap);
    return rc;
}

#endif // TEST_HELPERS_H
