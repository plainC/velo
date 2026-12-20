/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file host.c
 * @brief A C program that links a velo library built by velo_add_library().
 *
 * The C half of the EMB2 worked example. Everything it knows about velo is in
 * the one `#include` below: the header is GENERATED from greeter.velo, and the
 * only reason this file can find it is that the `greeter` target published its
 * directory as a usage requirement (cmake/VeloLibrary.cmake). The host's
 * CMakeLists names no path, no emitter and no runtime library.
 *
 * tools/cmake_lib_gate.sh diffs this program's stdout exactly, and rebuilds it
 * after rewriting greeter.velo's STEP constant, so the numbers below are the
 * observable that proves the generated code was re-emitted rather than reused.
 *
 * `greet_name` is the ownership idiom (velo/lang/cgexport.h, gitea #350): a
 * string crosses as `velo_export_str_t`, and a function that takes or returns
 * one takes the HOST's result arena as its first parameter. The host's bytes
 * are borrowed for the call only; the result is a NUL-terminated copy in that
 * arena, valid until the host resets or frees it.
 *
 * greeter.velo's `have_hosts` export is deliberately NOT called here:
 * its answer depends on the machine (there is no /etc/hosts on Windows), and
 * this output is diffed byte for byte against the same program cross-built for
 * another platform. It does not need calling to do its job — the library is one
 * translation unit, so linking anything from it pulls its `velo_pathlang_*`
 * references in, which is the whole reason it exists.
 */

#include <stdio.h>

#include "greeter.h"

int
main(void)
{
    velo_export_err_t err;
    velo_export_arena_t *arena;
    velo_export_str_t hello;
    long long bad;

    if (!greeter_init()) {
        fprintf(stderr, "host: greeter_init failed\n");
        return 1;
    }
    arena = velo_export_arena_create();
    if (arena == NULL) {
        fprintf(stderr, "host: no result arena\n");
        return 1;
    }

    printf("greet(5)      = %lld\n", (long long)greeter_greet(5, &err));
    printf("scale(9)      = %.1f\n", greeter_scale(9.0, &err));
    printf("pick(1)       = %lld\n", (long long)greeter_pick(1, &err));
    printf("is_numeric(7) = %d\n", (int)greeter_is_numeric(7, &err));

    /* The string idiom: borrow our bytes for the call, read the copy out of
     * OUR arena (NUL-terminated, so %s is fine), free everything at the end. */
    hello = greeter_greet_name(arena, velo_export_str_from_cstr("ada"), &err);
    if (err.code != VELO_SUCCESS) { /* a by-ref call can always fault (OOM) */
        fprintf(stderr, "host: greet_name faulted (code %d)\n", (int)err.code);
        return 1;
    }
    printf("greet_name    = %s\n", hello.bytes);

    /* The fault contract: an out-of-range index does not take the host down.
     * The return value is the type's zero and carries no meaning; the error
     * out-parameter says what happened and where. */
    bad = (long long)greeter_pick(9, &err);
    printf("pick(9)       = %lld (code %d at line %u)\n", bad, (int)err.code,
           err.line);

    velo_export_arena_destroy(arena); /* every string result, one release */
    greeter_fini();
    return 0;
}
