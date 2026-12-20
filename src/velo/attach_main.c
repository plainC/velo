/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file attach_main.c
 * @brief `veloattach`, the small client of the velo daemon
 *        (docs/daemon-design.md, "The small client").
 *
 * `veloattach [velo options] prog.velo [args]` runs what `velo --attach`
 * with the same arguments runs, without starting the compiler: it links the
 * daemon's client and wire code only. Its HELLO names the build of the `velo`
 * binary beside it, so the daemon (and its program cache) treats it as that
 * binary's own client; the two are one build's, built together. Linux and
 * macOS only: no Windows build has it (`velo --attach` runs in-process
 * there).
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "velo/apps/daemon.h"
#include "velo/apps/daemon_internal.h"

/* VELO_ATTACH_CAGED's true spellings, as velo's own CLI reads them. */
static bool
env_true(const char *name)
{
    static const char *const yes[] = {"1", "true", "yes", "on"};
    const char *v = getenv(name);
    for (size_t i = 0; v != NULL && i < sizeof yes / sizeof yes[0]; i++) {
        if (strcasecmp(v, yes[i]) == 0) {
            return true;
        }
    }
    return false;
}

static bool
is_program(const char *arg)
{
    size_t n = strlen(arg);
    return n > 5 && strcmp(arg + n - 5, ".velo") == 0;
}

/* `--attach-caged` among velo's own options, before the program, in each
 * spelling velo's parser takes as the flag (`--attach-caged=<any>` too). */
static bool
asks_cage(int argc, char **argv)
{
    for (int i = 1; i < argc && !is_program(argv[i]); i++) {
        if (strcmp(argv[i], "--") == 0) {
            break;
        }
        if (strncmp(argv[i], "--attach-caged", 14) == 0 &&
            (argv[i][14] == '\0' || argv[i][14] == '=')) {
            return true;
        }
    }
    return env_true("VELO_ATTACH_CAGED");
}

int
main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: veloattach [velo options] prog.velo [args]\n"
                        "Runs what 'velo --attach' with the same arguments "
                        "runs, in this user's velo daemon.\n");
        return 1;
    }
    /* The velo binary beside this one: its build is the one this client
     * speaks for. */
    char velo[4096];
    char *slash = NULL;
    if (velo_daemon_exe_path(velo, sizeof velo - sizeof "velo")) {
        slash = strrchr(velo, '/');
    }
    if (slash == NULL) {
        fprintf(stderr, "veloattach: cannot find its own executable\n");
        return VELO_DAEMON_EXIT_UNREACHABLE;
    }
    memcpy(slash + 1, "velo", sizeof "velo");
    if (!velo_apps_daemon_client_identity(velo)) {
        fprintf(stderr,
                "veloattach: no velo binary at %s, beside this "
                "client\n",
                velo);
        return VELO_DAEMON_EXIT_UNREACHABLE;
    }
    /* The run's argv[0] is the path of the velo it speaks for. */
    argv[0] = velo;
    return velo_apps_daemon_attach(argc, argv, asks_cage(argc, argv));
}
