/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_cflags.h
 * @brief THE test-side reader for tools/codegen_parity.cflags.
 *
 * Any harness that compiles `velo --emit-c` output gets its flags from here,
 * so a unit test can be neither laxer nor stricter than tools/parity.sh,
 * tests/system/run_tests.py or `velo --emit-c --check`. That is the whole
 * reason the header exists: the flags file's own header explains why two
 * copies of it must not exist, and until H1 the unit harness WAS the second
 * copy — a hand-rolled `-std=c11 -pedantic-errors` spelled inline at a dozen
 * `snprintf` sites, with no `-Wall`, no `-Wextra` and no `-Werror`.
 *
 * WHAT THAT COST, three times over: a pin written for a
 * `-Werror=unused-variable` Blocker PASSED, because the harness was
 * structurally blind to the class it was pinning; the fault-code agreement
 * work needed a bespoke driver; and `--emit-c` exits 0 on C that does not
 * compile, so only the strict path ever saw a whole defect class. A test that
 * cannot fail is not coverage, and a harness that cannot see a warning class
 * cannot pin it.
 *
 * DELIBERATELY RUNTIME, not a CMake-baked string. A configure-time
 * `file(STRINGS)` would put the flags in a compile definition, and then
 * DELETING the flags file leaves a green build compiling with yesterday's
 * copy — the stale-generation trap, in the one file whose job is to make
 * staleness impossible. Reading it when the harness runs means a missing or
 * gutted file is a LOUD failure at the moment it matters.
 *
 * FAILURE IS BY RETURN VALUE, never by assertion: benches include the test
 * headers without linking Unity (the rule test_helpers.h carries), so nothing
 * here may call TEST_ASSERT_*. The caller reports.
 *
 * The parse is the file's own documented format — one flag per line, `#`
 * comments, blanks ignored — and it WORD-SPLITS each line, exactly as the
 * file's five other readers do (parity.sh's and parity-asan.sh's `tr` +
 * unquoted expansion, perf_smoke_run.sh's the same, run_tests.py's `.split()`,
 * emit_c_check's `strtok`). A reader that treated a
 * two-flag line as one argument would report a compiler usage error as "the
 * emitted C does not compile".
 */

#ifndef TEST_CFLAGS_H
#define TEST_CFLAGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/** Longest flag string this reader will assemble. The file holds ~250 bytes
 *  today; the margin is for demotions yet to be measured, and overflowing it
 *  is a loud failure rather than a silent truncation to a laxer set. */
#define VELO_TEST_CFLAGS_MAX 1024

/**
 * @brief Read @p path and return its flags joined by single spaces.
 *
 * @param path   the flags file (tools/codegen_parity.cflags, or its cl twin
 *               tools/codegen_parity_msvc.cflags on an MSVC build).
 * @param out    receives the joined flag string; untouched on failure.
 * @param cap    bytes available at @p out.
 * @param err    receives a human-readable reason on failure.
 * @param errcap bytes available at @p err.
 * @return true on success; false with @p err set otherwise.
 *
 * SUCCESS ALSO MEANS "STILL STRICT". A file that parses but has lost
 * `-Werror`, `-pedantic-errors`, `-Wall` or `-Wextra` would leave every caller
 * compiling generated C laxly while reading as green, so all four are checked
 * here rather than trusted — the same posture as `velo --emit-c --check`,
 * which fails outright rather than degrading to a weaker check.
 *
 * `static inline`, not plain `static`: the one includer puts this header
 * OUTSIDE its `#if !defined(_WIN32)` block, so on Windows the function would
 * be defined and never called — a -Wunused-function on both cc and
 * x86_64-w64-mingw32-gcc, harmless today only because the test targets carry
 * no -Wall. `inline` costs nothing and closes the class.
 */
static inline bool
velo_test_read_cflags(const char *path, char *out, size_t cap, char *err,
                      size_t errcap)
{
    FILE *f = fopen(path, "r");
    if (f == NULL) {
        snprintf(err, errcap,
                 "cannot open the shared compile flags %s -- the unit "
                 "harness must not fall back to a laxer set",
                 path);
        return false;
    }
    size_t off = 0;
    char line[256];
    while (fgets(line, sizeof line, f) != NULL) {
        /* A line longer than the buffer arrives in CHUNKS, and only the first
         * carries the `#` — so a long comment's tail would be re-scanned as
         * flags. Structural rather than trusted: the longest line in the file
         * is ~78 bytes today, and a reader that silently mis-parses a file it
         * exists to police is the failure mode this whole header is about. */
        if (strchr(line, '\n') == NULL && !feof(f)) {
            fclose(f);
            snprintf(err, errcap,
                     "%s has a line longer than %d bytes -- raise the buffer "
                     "rather than letting it split mid-flag",
                     path, (int)sizeof line - 1);
            return false;
        }
        char *hash = strchr(line, '#');
        if (hash != NULL) {
            *hash = '\0';
        }
        for (char *p = strtok(line, " \t\r\n"); p != NULL;
             p = strtok(NULL, " \t\r\n")) {
            size_t l = strlen(p);
            if (off + l + 2 > cap) {
                fclose(f);
                snprintf(err, errcap,
                         "%s does not fit in %d bytes -- raise "
                         "VELO_TEST_CFLAGS_MAX rather than dropping a flag",
                         path, (int)cap);
                return false;
            }
            if (off > 0) {
                out[off++] = ' ';
            }
            memcpy(out + off, p, l);
            off += l;
        }
    }
    fclose(f);
    out[off] = '\0';
    if (off == 0) {
        snprintf(err, errcap, "%s is empty", path);
        return false;
    }
    /* THE FOUR the whole point rests on. Named individually so the message
     * says WHICH one went missing, and checked with a trailing delimiter so
     * `-Werror` is not satisfied by `-Wno-error=return-type` and `-Wall` is
     * not satisfied by `-Walloca`.
     *
     * `-Wall` and `-Wextra` are here because `-Werror` alone is NOT the
     * guard. MEASURED: with `-Werror` and `-pedantic-errors` present and only
     * `-Wall` deleted from the file, EMB5's unused-variable reproducer
     * compiles CLEAN (exit 0, no diagnostic) — the class that gave this
     * header its reason for existing is carried by `-Wall`, not by `-Werror`,
     * so a file gutted that way would pass a two-name check while re-opening
     * exactly the hole H1 closes. */
    /* An MSVC build reads the cl twin, tools/codegen_parity_msvc.cflags,
     * whose strictness is /W4 under /WX (DEC-MSVC-2) and whose dialect is
     * /std:c11. */
#if defined(_MSC_VER)
    static const char *const required[] = {"/WX ", "/W4 ", "/std:c11 "};
#else
    static const char *const required[] = {"-Werror ", "-pedantic-errors ",
                                           "-Wall ", "-Wextra "};
#endif
    /* Appending one space gives every flag in the string a trailing delimiter
     * to match against, including the last — the joined form separates but
     * does not terminate. */
    char probe[VELO_TEST_CFLAGS_MAX + 2];
    int n = snprintf(probe, sizeof probe, "%s ", out);
    if (n <= 0 || (size_t)n >= sizeof probe) {
        snprintf(err, errcap, "%s: flag string too long to validate", path);
        return false;
    }
    for (size_t i = 0; i < sizeof required / sizeof required[0]; i++) {
        if (strstr(probe, required[i]) == NULL) {
            snprintf(err, errcap,
                     "%s no longer carries %.*s -- the unit harness would "
                     "compile generated C more laxly than the parity gates",
                     path, (int)strlen(required[i]) - 1, required[i]);
            return false;
        }
    }
    return true;
}

#endif /* TEST_CFLAGS_H */
