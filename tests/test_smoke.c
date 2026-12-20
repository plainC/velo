/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_smoke.c
 * @brief The smoke tier of a Unity binary: with VELO_TEST_SMOKE set, a
 * binary runs only the cases tools/smoke_cases.tsv lists for it.
 *
 * VELO_TEST_SMOKE unset, empty or `0`: every case runs. `1`: the list is
 * the source tree's tools/smoke_cases.tsv (VELO_SMOKE_LIST); any other value
 * is the list's path. A row is `<source> <case> <reason...>`, blank- or
 * tab-separated, `#` a comment; <source> is the file name of the binary's
 * main source without `.c` (Unity's TestFile), so every variant built from
 * one source shares its rows. A binary with no row runs nothing and says
 * so; an unreadable list fails the run.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "unity_config.h"

#ifndef VELO_SMOKE_LIST
#define VELO_SMOKE_LIST "tools/smoke_cases.tsv"
#endif

enum { SMOKE_MAX_NAME = 160, SMOKE_MAX_LINE = 1024 };

static int g_smoke_state; /* 0 unread, 1 every case, 2 the listed ones */
static char (*g_smoke_cases)[SMOKE_MAX_NAME];
static size_t g_smoke_count;
static const char *g_smoke_path;

/* The binary's key: Unity's TestFile without its directories and `.c`. */
static void
smoke_key(char *out, size_t cap)
{
    const char *file = Unity.TestFile != NULL ? Unity.TestFile : "";
    const char *base = file;
    for (const char *p = file; *p != '\0'; p++) {
        if (*p == '/' || *p == '\\') {
            base = p + 1;
        }
    }
    size_t n = strlen(base);
    if (n > 2 && strcmp(base + n - 2, ".c") == 0) {
        n -= 2;
    }
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(out, base, n);
    out[n] = '\0';
}

/* The next blank- or tab-separated field at *cur, NUL-terminated in place;
 * NULL at the end of the line. */
static char *
smoke_field(char **cur)
{
    char *p = *cur;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (*p == '\0' || *p == '\r' || *p == '\n') {
        return NULL;
    }
    char *start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        p++;
    }
    if (*p != '\0') {
        *p++ = '\0';
    }
    *cur = p;
    return start;
}

static void
smoke_list_unreadable(void)
{
    TEST_FAIL_MESSAGE("VELO_TEST_SMOKE names a list that cannot be read");
}

/* Reads the rows of `key` into g_smoke_cases; false when the list cannot be
 * read. */
static bool
smoke_load(const char *key)
{
    FILE *f = fopen(g_smoke_path, "r");
    if (f == NULL) {
        return false;
    }
    char line[SMOKE_MAX_LINE];
    size_t cap = 0;
    while (fgets(line, sizeof line, f) != NULL) {
        char *cur = line;
        char *bin = smoke_field(&cur);
        if (bin == NULL || bin[0] == '#' || strcmp(bin, key) != 0) {
            continue;
        }
        char *name = smoke_field(&cur);
        if (name == NULL || strlen(name) >= SMOKE_MAX_NAME) {
            continue;
        }
        if (g_smoke_count == cap) {
            size_t ncap = cap == 0 ? 16 : cap * 2;
            void *grown = realloc(g_smoke_cases, ncap * sizeof *g_smoke_cases);
            if (grown == NULL) {
                break;
            }
            g_smoke_cases = grown;
            cap = ncap;
        }
        memcpy(g_smoke_cases[g_smoke_count++], name, strlen(name) + 1);
    }
    (void)fclose(f);
    return true;
}

static bool
smoke_listed(const char *name)
{
    for (size_t i = 0; i < g_smoke_count; i++) {
        if (strcmp(g_smoke_cases[i], name) == 0) {
            return true;
        }
    }
    return false;
}

void
velo_test_run(void (*func)(void), const char *name, int line)
{
    if (g_smoke_state == 0) {
        const char *v = getenv("VELO_TEST_SMOKE");
        g_smoke_state = 1;
        if (v != NULL && v[0] != '\0' && strcmp(v, "0") != 0) {
            char key[SMOKE_MAX_NAME];
            smoke_key(key, sizeof key);
            g_smoke_path = strcmp(v, "1") == 0 ? VELO_SMOKE_LIST : v;
            g_smoke_state = 2;
            if (!smoke_load(key)) {
                printf("smoke: %s: cannot read %s\n", key, g_smoke_path);
                UnityDefaultTestRun(smoke_list_unreadable,
                                    "smoke_list_unreadable", line);
                g_smoke_count = 0;
            } else if (g_smoke_count == 0) {
                printf("smoke: %s: no case listed in %s: runs nothing\n", key,
                       g_smoke_path);
            } else {
                printf(
                    "smoke: %s: %zu listed case(s) (before sharding) from %s\n",
                    key, g_smoke_count, g_smoke_path);
            }
        }
    }
    if (g_smoke_state == 2 && !smoke_listed(name)) {
        return;
    }
    UnityDefaultTestRun(func, name, line);
}
