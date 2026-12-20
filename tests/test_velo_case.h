/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_velo_case.h
 * @brief Load a named domain.velo test case from a grouped `.velo` file.
 *
 * Test source lives in `tests/lang_cases/<group>.velo` (out of the C so the big
 * lang test files stay small and clang-format/-tidy/compile stay fast), or —
 * for a group too big for one file — in the directory
 * `tests/lang_cases/<group>/`, whose `.velo` files together form the group.
 * Each file holds several cases delimited by a `# @case <name>` comment line;
 * the block after that line (up to the next `# @case` or EOF) is one complete
 * case.
 * @ref velo_case reads it into a heap buffer the caller frees. The case
 * directory is passed as @c VELO_LANG_CASE_DIR by CMake.
 */
#ifndef VELO_TEST_VELO_CASE_H
#define VELO_TEST_VELO_CASE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/file.h"  /* velo_file_readdir_rooted: a split group's files */
#include "velo/types.h" /* VELO_SUCCESS */

#ifndef VELO_LANG_CASE_DIR
#define VELO_LANG_CASE_DIR "."
#endif

/* The comment prefix that delimits a case; a case's own name follows it. */
#define VELO_CASE_MARKER "# @case "
#define VELO_CASE_MARKER_LEN 8 /* strlen(VELO_CASE_MARKER) */
#define VELO_CASE_PATH_MAX 1024
#define VELO_CASE_NAME_MAX 256

/* Read a whole file into a malloc'd NUL-terminated buffer, or NULL. */
static char *
velo__read_whole_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        (void)fclose(fp);
        return NULL;
    }
    long size = ftell(fp);
    if (size < 0 || fseek(fp, 0, SEEK_SET) != 0) {
        (void)fclose(fp);
        return NULL;
    }
    /* calloc, not malloc + a `buf[nread] = 0` terminator: the terminator's
     * index derives from ftell/fread and the taint analyzer flags any write
     * it indexes (clang-analyzer-security.ArrayBound); pre-zeroing removes
     * the tainted-index write entirely — a short read is NUL-terminated the
     * same way. */
    char *buf = calloc((size_t)size + 1, 1);
    if (buf == NULL) {
        (void)fclose(fp);
        return NULL;
    }
    (void)fread(buf, 1, (size_t)size, fp);
    int bad = ferror(fp); /* a short read from a truncated/errored file */
    (void)fclose(fp);
    if (bad) {
        free(buf);
        return NULL;
    }
    return buf;
}

/* Scan one group file's text @p file for @p marker (a whole `# @case <name>`
 * line head, @p mlen bytes). Returns how many lines carry it, capped at 2 —
 * the caller only needs "none / exactly one / a duplicate" — and, when there
 * is at least one, points @p *start at the first case's text (the line after
 * its marker). */
static int
velo__case_scan(char *file, const char *marker, int mlen, char **start)
{
    int hits = 0;
    *start = NULL;
    /* Scan line by line for the marker (each iteration starts at a line head).
     *
     * The scan does NOT stop at the first hit: a DUPLICATE case name is
     * refused rather than silently resolved to whichever copy comes first.
     * Reading the first one is how a duplicate becomes invisible — the second
     * case never runs, asserts nothing, and looks exactly like coverage. It
     * happened (2026-08-23): a slice added a second `coop_for_set_native`, got
     * the pre-existing case, and the test failed with the OLD program's answer
     * ("Expected 120507 Was 60"). It failed by luck; a coinciding expectation
     * would have PASSED while testing a program nobody wrote.
     *
     * Returning NULL fires the caller's existing NOT_NULL assertion — every one
     * of the call sites has one, so this needs no new mechanism. (About half
     * use the bare TEST_ASSERT_NOT_NULL and so do NOT name the case in the
     * message; the gate below is where the precise diagnosis lives.) This is
     * the BELT: check_cases_registered.sh rejects duplicates at ctest time with
     * a better message (it names the file), but it does not run when a
     * developer executes one test binary directly, which is exactly when this
     * silent failure costs the most to diagnose. */
    for (char *cur = file; cur != NULL && *cur != '\0';) {
        char *newline = strchr(cur, '\n');
        if (strncmp(cur, marker, (size_t)mlen) == 0 &&
            (cur[mlen] == '\0' || cur[mlen] == '\n' || cur[mlen] == '\r' ||
             cur[mlen] == ' ')) {
            if (hits > 0) {
                return 2; /* a duplicate name: refuse, do not guess */
            }
            hits = 1;
            *start = newline != NULL ? newline + 1 : cur + strlen(cur);
        }
        cur = newline != NULL ? newline + 1 : NULL;
    }
    return hits;
}

/* Copy the case text at @p start — up to the next `# @case ` line head, or
 * the end of ITS file — into a malloc'd NUL-terminated string (NULL on OOM).
 */
static char *
velo__case_copy_block(const char *start)
{
    const char *end = start;
    while (*end != '\0') {
        if (strncmp(end, VELO_CASE_MARKER, VELO_CASE_MARKER_LEN) == 0) {
            break;
        }
        const char *newline = strchr(end, '\n');
        if (newline == NULL) {
            end += strlen(end);
            break;
        }
        end = newline + 1;
    }
    size_t len = (size_t)(end - start);
    char *out = malloc(len + 1);
    if (out != NULL) {
        memcpy(out, start, len);
        out[len] = '\0';
    }
    return out;
}

/* Fold one group file at @p path into a lookup: add its hit count to
 * @p *total and, on its first single hit, take a copy of the case into
 * @p *found. A file that cannot be read adds nothing when it is optional
 * (@p must_exist false: absent is normal for the `<group>.velo` probe) and is
 * a failure when it was LISTED as a member of the group — a lookup never
 * answers from a partial group. Returns false on such a failure or OOM. */
static bool
velo__case_fold_file(const char *path, bool must_exist, const char *marker,
                     int mlen, int *total, char **found)
{
    char *file = velo__read_whole_file(path);
    if (file == NULL) {
        return !must_exist;
    }
    char *start = NULL;
    int hits = velo__case_scan(file, marker, mlen, &start);
    bool ok = true;
    if (hits == 1 && *found == NULL) {
        *found = velo__case_copy_block(start);
        ok = *found != NULL;
    }
    *total += hits;
    free(file);
    return ok;
}

/* Load the case named @p name from the GROUP @p group under
 * @p casedir. A group is the file `<group>.velo`, the directory
 * `<group>/` of `.velo` files (a group too big for one file — `codegen` —
 * split by concern), or both. Every file of the group is searched and the
 * name must occur EXACTLY ONCE across all of them: a duplicate in two files
 * of one directory is refused exactly like a duplicate inside one file (see
 * velo__case_scan). Returns the case's source as a malloc'd, NUL-terminated
 * string (the caller frees), or NULL if the group or the case is not found or
 * the name is duplicated. Cases are separated by lines that begin
 * `# @case <name>` (a domain.velo comment); a case ends at the next such line
 * or at the end of its own file.
 *
 * The directory is listed through velo_file_readdir_rooted (the platform
 * seam, POSIX and Windows): with no --file-root/VELO_FILE_ROOT active it is
 * a plain listing; under one, the absolute case directory is refused, so a
 * DIRECTORY group's lookups fail loudly (NULL) while a file-form group still
 * resolves through plain fopen. Calling the seam latches VELO_FILE_ROOT's
 * once-per-process configuration in every lang test process — harmless, as
 * nothing in-process sets a root. */
static char *
velo__case_in(const char *casedir, const char *group, const char *name)
{
    char marker[VELO_CASE_NAME_MAX];
    int mlen = snprintf(marker, sizeof marker, "%s%s", VELO_CASE_MARKER, name);
    if (mlen < 0 || mlen >= (int)sizeof marker) {
        return NULL; /* a name too long to hold — treat as not found */
    }
    int total = 0;
    char *found = NULL;
    char path[VELO_CASE_PATH_MAX];
    (void)snprintf(path, sizeof path, "%s/%s.velo", casedir, group);
    bool ok = velo__case_fold_file(path, false, marker, mlen, &total, &found);

    char dir[VELO_CASE_PATH_MAX];
    (void)snprintf(dir, sizeof dir, "%s/%s", casedir, group);
    velo_dir_listing_t listing = {0};
    if (ok && velo_file_readdir_rooted(dir, &listing) == VELO_SUCCESS) {
        for (size_t i = 0; ok && i < listing.count; i++) {
            const char *entry = listing.entries[i].name;
            size_t elen = strlen(entry);
            if (listing.entries[i].is_dir || elen <= 5 ||
                strcmp(entry + elen - 5, ".velo") != 0) {
                continue;
            }
            int n = snprintf(path, sizeof path, "%s/%s", dir, entry);
            if (n < 0 || n >= (int)sizeof path) {
                ok = false; /* an unreadable member: never a partial group */
                break;
            }
            ok = velo__case_fold_file(path, true, marker, mlen, &total, &found);
        }
        velo_file_dir_listing_free(&listing);
    }
    if (!ok || total != 1) {
        free(found);
        return NULL;
    }
    return found;
}

/* @ref velo__case_in over the corpus CMake names as VELO_LANG_CASE_DIR
 * (tests/lang_cases): the entry point every lang test calls. */
static char *
velo_case(const char *group, const char *name)
{
    return velo__case_in(VELO_LANG_CASE_DIR, group, name);
}

#endif /* VELO_TEST_VELO_CASE_H */
