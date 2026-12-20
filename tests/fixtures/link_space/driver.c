/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* Links main.c against VELO_CG_LIBS in the shape of one arm of
 * tests/unit/lang_codegen_harness.c's cg_compile_cmd (cl and its /link list
 * on Windows, the quoted compiler with the list pasted bare elsewhere; cmd.exe
 * gets the whole line in one more pair of quotes, as cg_cage gives it), then
 * runs the result. Exit 0 when it linked, and the program saw LINK_ARG whole
 * and printed `probe 42`. */
#include <stdio.h>
#include <stdlib.h>

int
main(void)
{
    char cmd[4096];
#if defined(_WIN32)
    int n = snprintf(cmd, sizeof cmd,
                     "\"\"%s\" /nologo \"%s\" /Fe:\"%s.exe\" /Fo:\"%s.obj\" "
                     "/link %s 2>&1\"",
                     VELO_CC, LINK_MAIN_C, LINK_OUT, LINK_OUT, VELO_CG_LIBS);
#else
    int n = snprintf(cmd, sizeof cmd, "\"%s\" \"%s\" %s -o \"%s\" 2>&1",
                     VELO_CC, LINK_MAIN_C, VELO_CG_LIBS, LINK_OUT);
#endif
    if (n <= 0 || (size_t)n >= sizeof cmd) {
        fprintf(stderr, "link_driver: the command does not fit\n");
        return 2;
    }
    printf("link_driver: %s\n", cmd);
    fflush(stdout);
    if (system(cmd) != 0) {
        fprintf(stderr, "link_driver: the link failed\n");
        return 1;
    }
    /* The run line quotes each argument as codegen_compile_run_driver
     * does: the fixture directory the cases pass may hold a space. */
#if defined(_WIN32)
    n = snprintf(cmd, sizeof cmd, "\"\"%s\" \"%s\"\"", LINK_OUT, LINK_ARG);
#else
    n = snprintf(cmd, sizeof cmd, "\"%s\" \"%s\"", LINK_OUT, LINK_ARG);
#endif
    if (n <= 0 || (size_t)n >= sizeof cmd) {
        return 2;
    }
    return system(cmd) == 0 ? 0 : 1;
}
