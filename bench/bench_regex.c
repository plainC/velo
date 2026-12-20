/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_regex.c
 * @brief Microbenchmark for the Pike-VM regex engine's buffer matcher.
 *
 * Written for gitea #220 (per-thread capture slots) to price the change on
 * the shapes it can touch: CAPTURE-FREE runs (no capture array requested, or
 * a program whose only group is the implicit whole-match group 0 — these must
 * not regress), the multi-rule scanner (never captures), and runs WITH
 * captures, non-quantified and quantified. Each row reports ns per subject
 * byte over a long subject, best of several repetitions.
 *
 * Usage: bench_regex [subject bytes] [repetitions]
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/formats/regex.h"

#include "test_helpers.h" /* velo_get_monotonic_time */

/** Builds a subject of @p n bytes by repeating @p unit (NUL-terminated). */
static char *
make_subject(const char *unit, size_t n)
{
    char *s = malloc(n + 1);
    if (s == NULL) {
        return NULL;
    }
    size_t ul = strlen(unit);
    for (size_t i = 0; i < n; i++) {
        s[i] = unit[i % ul];
    }
    s[n] = '\0';
    return s;
}

/** Best-of-@p reps ns/byte for velo_regex_exec of @p prog over @p text. */
static double
time_exec(const velo_regex_t *prog, const char *text, size_t len, int reps,
          size_t *out_length)
{
    double best = 1e30;
    velo_regex_match_t m = {0};
    for (int r = 0; r < reps; r++) {
        double t0 = velo_get_monotonic_time();
        if (velo_regex_exec(prog, text, len, &m) != VELO_SUCCESS) {
            fprintf(stderr, "exec failed\n");
            exit(1);
        }
        double dt = velo_get_monotonic_time() - t0;
        if (dt < best) {
            best = dt;
        }
    }
    *out_length = m.matched ? m.length : 0;
    return best * 1e9 / (double)len;
}

/** Best-of-@p reps ns/byte for velo_regex_scan at offset 0. */
static double
time_scan(const velo_regex_scanner_t *sc, const char *text, size_t len,
          int reps, size_t *out_length)
{
    double best = 1e30;
    velo_regex_token_t tok = {0};
    for (int r = 0; r < reps; r++) {
        double t0 = velo_get_monotonic_time();
        if (velo_regex_scan(sc, text, len, 0, &tok) != VELO_SUCCESS) {
            fprintf(stderr, "scan failed\n");
            exit(1);
        }
        double dt = velo_get_monotonic_time() - t0;
        if (dt < best) {
            best = dt;
        }
    }
    *out_length = tok.matched ? tok.length : 0;
    return best * 1e9 / (double)len;
}

typedef struct {
    const char *name;    /**< Row label. */
    const char *pattern; /**< Pattern compiled for velo_regex_exec. */
    const char *unit;    /**< Subject unit, repeated to the subject length. */
} bench_row_t;

int
main(int argc, char **argv)
{
    size_t n = argc > 1 ? (size_t)strtoull(argv[1], NULL, 10) : 1000000;
    int reps = argc > 2 ? (int)strtol(argv[2], NULL, 10) : 5;

    /* Every subject is matched to its full length (or nearly), so the rows
     * measure the steady-state per-byte cost of the VM, not an early exit. */
    static const bench_row_t rows[] = {
        {"literal-run, group 0 only", "[a-z]+", "abcdefghij"},
        {"alternation*, group 0 only", "(?:ab|cd|ef)*", "abcdef"},
        {"class+digits, group 0 only", "(?:[a-z]+\\d)*", "abc1de2"},
        {"non-quantified groups", "([a-z]+)(\\d*)", "abcdefghij"},
        {"quantified group (ab)+", "(ab)+", "ab"},
        {"quantified group (\\d+)(,\\d+)*", "(\\d+)(,\\d+)*", "1,22,333,"},
        {"nested quantified ((a|b)c)*", "((a|b)c)*", "acbc"},
    };

    printf("bench_regex: %zu-byte subjects, best of %d\n", n, reps);
    printf("%-36s %12s %10s\n", "row", "ns/byte", "matched");
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        velo_regex_t *prog = NULL;
        if (velo_regex_compile(rows[i].pattern, strlen(rows[i].pattern), 0,
                               &prog) != VELO_SUCCESS) {
            fprintf(stderr, "compile failed: %s\n", rows[i].pattern);
            return 1;
        }
        char *text = make_subject(rows[i].unit, n);
        if (text == NULL) {
            return 1;
        }
        size_t matched = 0;
        double ns = time_exec(prog, text, n, reps, &matched);
        printf("%-36s %12.2f %10zu\n", rows[i].name, ns, matched);
        free(text);
        velo_regex_destroy(prog);
    }

    /* The scanner: a lexer-shaped rule set; never requests captures. */
    static const velo_regex_rule_t rules[] = {
        {1, "[a-z_][a-z0-9_]*", 16},
        {2, "\\d+", 3},
        {3, "(?:ab|cd)+", 10},
    };
    velo_regex_scanner_t *sc = NULL;
    if (velo_regex_scanner_compile(rules, 3, &sc) != VELO_SUCCESS) {
        fprintf(stderr, "scanner compile failed\n");
        return 1;
    }
    char *text = make_subject("abcd", n);
    if (text == NULL) {
        return 1;
    }
    size_t matched = 0;
    double ns = time_scan(sc, text, n, reps, &matched);
    printf("%-36s %12.2f %10zu\n", "scanner (3 rules)", ns, matched);
    free(text);
    velo_regex_scanner_destroy(sc);
    return 0;
}
