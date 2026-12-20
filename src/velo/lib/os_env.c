/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file os_env.c
 * @brief Process arguments and environment for the `sys` module (see os_env.h).
 */

#include "velo/os_env.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <sys/resource.h> /* getrlimit */
#endif

#include "velo/core/dynlib.h" /* has_library: the alias table + dlopen */
#include "velo/session.h"     /* velo_session_env_init */

/* Set once at startup by the driver, read while the program runs — no
 * synchronization needed (the write happens-before any task starts). The
 * default (0 / NULL) is a valid empty argument list, so a program run without a
 * driver that calls velo_os_set_args just sees no args. */
static int g_argc = 0;
static char **g_argv = NULL;

/* The joined form of the same arguments (velo_os_args_line). Owned here and
 * rebuilt by every velo_os_set_args, so it cannot survive the argv it was
 * derived from. NULL means "no line built" and reads as "" — the same degraded
 * answer an allocation failure gives, which is why the reader tests for NULL
 * rather than trusting the build to have succeeded.
 *
 * NOT RELEASED AT SHUTDOWN, deliberately: this module has no fini, the block is
 * process-lifetime and reachable from this pointer for as long as it exists, so
 * LSan reports nothing and there is no window in which it dangles. Adding a
 * teardown hook for one small allocation would buy a lifetime to get wrong. The
 * only growth path is repeated velo_os_set_args, and that FREES first. */
static char *g_args_line = NULL;

/* Build the joined line for @p argc / @p argv, or NULL on OOM / no args.
 *
 * Two passes over the same arguments — size, then fill — and the sizes are the
 * SAME expression on both, which is the point: a fill that could write one byte
 * more than the count reserved is the merge_program count/fill trap, so the
 * separator and the NUL are each accounted for exactly once here. */
static char *
build_args_line(int argc, char **argv)
{
    if (argc <= 0 || argv == NULL) {
        return NULL;
    }
    size_t need = 1; /* the NUL */
    for (int i = 0; i < argc; i++) {
        const char *a = argv[i] != NULL ? argv[i] : "";
        need += strlen(a);
        if (i + 1 < argc) {
            need += 1; /* the single separating space */
        }
    }
    char *line = malloc(need);
    if (line == NULL) {
        return NULL;
    }
    size_t at = 0;
    for (int i = 0; i < argc; i++) {
        const char *a = argv[i] != NULL ? argv[i] : "";
        size_t n = strlen(a);
        memcpy(line + at, a, n);
        at += n;
        if (i + 1 < argc) {
            line[at++] = ' ';
        }
    }
    line[at] = '\0';
    return line;
}

void
velo_os_set_args(int argc, char **argv)
{
    g_argc = argc > 0 ? argc : 0;
    g_argv = argv;
    /* Freed before the rebuild, so a second call cannot leak the first line —
     * the test suites DO call this repeatedly, and a "set once at startup"
     * comment is a description of the driver, not a guarantee this function
     * may lean on. */
    free(g_args_line);
    g_args_line = build_args_line(g_argc, g_argv);
    /* Where a run starts, before its threads: the environment table is
     * copied from libc's here, which velo never writes after it. */
    velo_session_env_init();
}

int64_t
velo_os_argc(void)
{
    return (int64_t)g_argc;
}

const char *
velo_os_argv(int64_t i)
{
    if (i < 0 || i >= (int64_t)g_argc || g_argv == NULL) {
        /* out of range -> "" — no null crosses the @extern str boundary */
        return "";
    }
    return g_argv[i];
}

const char *
velo_os_args_line(void)
{
    /* NULL -> "" for the same reason velo_os_argv's out-of-range is "": this
     * value becomes a velo `str`, and no null crosses that boundary. */
    return g_args_line != NULL ? g_args_line : "";
}

const char *
velo_os_getenv(const char *name)
{
    const char *v = getenv(name);
    return v != NULL ? v : ""; /* unset -> "" (the documented contract) */
}

int
velo_os_has_library(const char *spec)
{
    if (spec == NULL || spec[0] == '\0') {
        return 0;
    }
    /* The SAME resolution the VM's extern_open_lib performs (an alias tries
     * each platform candidate; anything else is a path), so a True here means
     * the VM's first `@extern` call into @p spec will open it. */
    const char *const *cands = velo_dynlib_lib_candidates(spec);
    const char *one[2] = {spec, NULL};
    const char *const *try_list = cands != NULL ? cands : one;
    velo_dynlib_t loaded = velo_dynlib_open_first_loaded(cands);
    if (loaded != NULL) {
        velo_dynlib_close(loaded);
        return 1;
    }
    for (size_t i = 0; try_list[i] != NULL; i++) {
        velo_dynlib_t lib = velo_dynlib_open(try_list[i]);
        if (lib != NULL) {
            velo_dynlib_close(lib);
            return 1;
        }
    }
    return 0;
}

int64_t
velo_os_fd_limit(void)
{
#if defined(_WIN32)
    /* Sockets are SOCKET handles and files CRT `_open` descriptors: neither
     * has a per-process cap to read (`_getmaxstdio` bounds FILE* streams). */
    return INT64_MAX;
#else
    struct rlimit lim;
    if (getrlimit(RLIMIT_NOFILE, &lim) != 0) {
        return -1;
    }
    if (lim.rlim_cur == RLIM_INFINITY || lim.rlim_cur > (rlim_t)INT64_MAX) {
        return INT64_MAX;
    }
    return (int64_t)lim.rlim_cur;
#endif
}
