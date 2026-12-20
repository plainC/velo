/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/* The program link_driver links against the archive (CMakeLists.txt). */
#include <stdio.h>
#include <string.h>

/* The argument link_driver passes (CMakeLists.txt's LINK_ARG). */
#define LINK_ARG "an argument/with spaces"

int velo_space_probe(void);

int
main(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], LINK_ARG) != 0) {
        printf("argument split: argc %d\n", argc);
        return 1;
    }
    printf("probe %d\n", velo_space_probe());
    return velo_space_probe() == 42 ? 0 : 1;
}
