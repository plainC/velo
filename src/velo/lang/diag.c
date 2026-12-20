/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

#include "velo/lang/diag.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/lang/fault_print.h" /* velo_lang_report_line */
#include "velo/types.h"

/* First allocation of the diagnostic list. A clean program raises none, so the
 * list stays unallocated; the first warning/note pays for a handful. */
#define VELO_DIAG_INITIAL_CAP 8

void
velo_lang_diag_list_init(velo_lang_diag_list_t *list)
{
    if (list == NULL) {
        return;
    }
    *list = (velo_lang_diag_list_t){0};
}

void
velo_lang_diag_list_destroy(velo_lang_diag_list_t *list)
{
    if (list == NULL) {
        return;
    }
    for (size_t i = 0; i < list->count; i++) {
        free(list->items[i].path); /* owned copy; see velo_lang_diag_t */
    }
    free(list->items);
    *list = (velo_lang_diag_list_t){0};
}

static bool
diag_addv(velo_lang_diag_list_t *list, const char *path,
          velo_lang_severity_t sev, velo_error_code_t code, uint32_t line,
          uint32_t col, const char *fmt, va_list ap)
{
    /* A producer handed no list drops its warnings/notes: the pass runs the
     * same, it just reports nothing. */
    if (list == NULL) {
        return true;
    }
    if (list->count == list->cap) {
        size_t cap = list->cap == 0 ? VELO_DIAG_INITIAL_CAP : list->cap * 2;
        velo_lang_diag_t *grown =
            realloc(list->items, cap * sizeof(*list->items));
        if (grown == NULL) {
            return false;
        }
        list->items = grown;
        list->cap = cap;
    }
    /* Copy the path: the loader frees its file table before a failed load
     * returns, so a borrowed one would dangle by report time. */
    char *owned = NULL;
    if (path != NULL) {
        size_t plen = strlen(path);
        owned = malloc(plen + 1);
        if (owned == NULL) {
            return false;
        }
        memcpy(owned, path, plen + 1);
    }
    velo_lang_diag_t *d = &list->items[list->count];
    d->severity = sev;
    d->error = code;
    d->path = owned;
    d->line = line;
    d->col = col;
    velo_lang_diag_vformat(d->msg, sizeof(d->msg), fmt, ap);
    list->count++;
    return true;
}

void
velo_lang_diag_vformat(char *buf, size_t cap, const char *fmt, va_list ap)
{
    // NOLINTNEXTLINE(clang-analyzer-valist.Uninitialized)
    int n = vsnprintf(buf, cap, fmt, ap);
    if (n < 0 || (size_t)n < cap || cap < 4) {
        return;
    }
    size_t cut = cap - 4; /* room for "..." and the NUL */
    while (cut > 0 && buf[cut] != ' ') {
        cut--;
    }
    if (cut == 0) {
        cut = cap - 4; /* one word longer than the buffer */
    }
    memcpy(buf + cut, "...", 4);
}

bool
velo_lang_diag_add(velo_lang_diag_list_t *list, velo_lang_severity_t sev,
                   velo_error_code_t code, uint32_t line, uint32_t col,
                   const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    bool ok = diag_addv(list, NULL, sev, code, line, col, fmt, ap);
    va_end(ap);
    return ok;
}

bool
velo_lang_diag_add_in(velo_lang_diag_list_t *list, const char *path,
                      velo_lang_severity_t sev, velo_error_code_t code,
                      uint32_t line, uint32_t col, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    bool ok = diag_addv(list, path, sev, code, line, col, fmt, ap);
    va_end(ap);
    return ok;
}

const char *
velo_lang_severity_name(velo_lang_severity_t sev)
{
    switch (sev) {
    case VELO_LANG_SEVERITY_ERROR:
        return "error";
    case VELO_LANG_SEVERITY_WARNING:
        return "warning";
    case VELO_LANG_SEVERITY_NOTE:
        return "note";
    }
    return "error";
}

velo_lang_severity_t
velo_lang_diag_severity(const velo_lang_diag_t *diag,
                        const velo_lang_diag_policy_t *policy)
{
    if (policy == NULL) {
        return diag->severity;
    }
    if (diag->severity == VELO_LANG_SEVERITY_WARNING &&
        policy->warnings_as_errors) {
        return VELO_LANG_SEVERITY_ERROR;
    }
    if (diag->severity == VELO_LANG_SEVERITY_NOTE && policy->notes_as_errors) {
        return VELO_LANG_SEVERITY_ERROR;
    }
    return diag->severity;
}

void
velo_lang_diag_print(FILE *out, const char *path, velo_lang_severity_t sev,
                     uint32_t line, uint32_t col, const char *msg)
{
    velo_lang_report_line(out, path, velo_lang_severity_name(sev), line, col,
                          msg);
}

size_t
velo_lang_diag_report(const velo_lang_diag_list_t *list,
                      const velo_lang_diag_policy_t *policy, const char *path,
                      FILE *out)
{
    if (list == NULL) {
        return 0;
    }
    size_t promoted = 0;
    for (size_t i = 0; i < list->count; i++) {
        const velo_lang_diag_t *d = &list->items[i];
        velo_lang_severity_t sev = velo_lang_diag_severity(d, policy);
        if (sev == VELO_LANG_SEVERITY_ERROR) {
            promoted++;
        }
        if (out != NULL) {
            /* A diagnostic raised in ANOTHER file names it; the rest are in the
             * file being compiled, which the caller names. */
            velo_lang_diag_print(out, d->path != NULL ? d->path : path, sev,
                                 d->line, d->col, d->msg);
        }
    }
    return promoted;
}

bool
velo_lang_diag_has_error(const velo_lang_diag_list_t *list)
{
    if (list == NULL) {
        return false;
    }
    for (size_t i = 0; i < list->count; i++) {
        if (list->items[i].severity == VELO_LANG_SEVERITY_ERROR) {
            return true;
        }
    }
    return false;
}

velo_error_code_t
velo_lang_diag_promoted_error(const velo_lang_diag_list_t *list,
                              const velo_lang_diag_policy_t *policy)
{
    if (list == NULL) {
        return VELO_SUCCESS;
    }
    for (size_t i = 0; i < list->count; i++) {
        const velo_lang_diag_t *d = &list->items[i];
        if (velo_lang_diag_severity(d, policy) == VELO_LANG_SEVERITY_ERROR) {
            return d->error;
        }
    }
    return VELO_SUCCESS;
}
