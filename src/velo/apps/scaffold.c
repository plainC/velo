/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file scaffold.c
 * @brief `velo --new`: write a template's files and the agent guide.
 *
 * The file table is the generated velo_scaffold_files.inc (one row per file
 * under templates/new/<template>/, `_common` for the files every template
 * gets, plus CLAUDE.md and AGENTS.md from docs/velo-for-agents.md).
 */

#include "velo/apps/scaffold.h"

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

#if defined(_WIN32)
#include <direct.h>
#include <windows.h>
#else
#include <dirent.h>
#endif

#include "velo/text_out.h"

#define VELO_SCAFFOLD_DEFINE_SOURCES
#define VELO_SCAFFOLD_FILE(tmpl, path, data) /* arrays first */
#include "velo_scaffold_files.inc"
#undef VELO_SCAFFOLD_FILE

typedef struct {
    const char *tmpl;
    const char *path;
    const unsigned char *data;
    size_t len; /* without the generated NUL */
} scaffold_file_t;

static const scaffold_file_t k_files[] = {
#define VELO_SCAFFOLD_FILE(tmpl, path, data)                                   \
    {tmpl, path, data, sizeof(data) - 1},
#undef VELO_SCAFFOLD_DEFINE_SOURCES
#include "velo_scaffold_files.inc"
#undef VELO_SCAFFOLD_FILE
};

#define SCAFFOLD_FILE_COUNT (sizeof(k_files) / sizeof(k_files[0]))
#define SCAFFOLD_COMMON "_common"

static bool
scaffold_is_template(const char *name)
{
    if (strcmp(name, SCAFFOLD_COMMON) == 0) {
        return false;
    }
    for (size_t i = 0; i < SCAFFOLD_FILE_COUNT; i++) {
        if (strcmp(k_files[i].tmpl, name) == 0) {
            return true;
        }
    }
    return false;
}

void
velo_apps_scaffold_list(FILE *out)
{
    const char *last = "";
    for (size_t i = 0; i < SCAFFOLD_FILE_COUNT; i++) {
        const char *t = k_files[i].tmpl;
        if (strcmp(t, SCAFFOLD_COMMON) != 0 && strcmp(t, last) != 0) {
            (void)velo_text_printf(out, "%s\n", t);
            last = t;
        }
    }
}

static int
scaffold_mkdir(const char *path)
{
#if defined(_WIN32)
    return _mkdir(path);
#else
    return mkdir(path, 0777);
#endif
}

/* The directory and its parents; the caller judges the result by looking at
 * the directory, because a prefix such as a Windows drive ("C:") or a share
 * is not creatable and need not be. */
static int
scaffold_mkdirs(const char *dir)
{
    size_t n = strlen(dir);
    char *buf = malloc(n + 1);
    if (buf == NULL) {
        return -1;
    }
    memcpy(buf, dir, n + 1);
    for (size_t i = 1; i <= n; i++) {
        if (buf[i] == '/' || buf[i] == '\\' || buf[i] == '\0') {
            char saved = buf[i];
            buf[i] = '\0';
            (void)scaffold_mkdir(buf);
            buf[i] = saved;
        }
    }
    free(buf);
    return 0;
}

static bool
scaffold_is_dir(const char *path)
{
    struct stat st;
#if defined(_WIN32)
    return stat(path, &st) == 0 && (st.st_mode & _S_IFMT) == _S_IFDIR;
#else
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static bool
scaffold_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

/* True when the directory holds any entry other than "." and "..". */
static bool
scaffold_dir_nonempty(const char *dir)
{
#if defined(_WIN32)
    size_t n = strlen(dir);
    char *pat = malloc(n + 3);
    if (pat == NULL) {
        return true;
    }
    memcpy(pat, dir, n);
    memcpy(pat + n, "\\*", 3);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    free(pat);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    bool found = false;
    do {
        if (strcmp(fd.cFileName, ".") != 0 && strcmp(fd.cFileName, "..") != 0) {
            found = true;
        }
    } while (!found && FindNextFileA(h, &fd));
    FindClose(h);
    return found;
#else
    DIR *d = opendir(dir);
    if (d == NULL) {
        return true;
    }
    bool found = false;
    for (struct dirent *e = readdir(d); e != NULL && !found; e = readdir(d)) {
        found = strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0;
    }
    (void)closedir(d);
    return found;
#endif
}

/* The application's name: the last path component, sanitized. */
static void
scaffold_app_name(const char *dir, char *out, size_t cap)
{
    size_t end = strlen(dir);
    while (end > 1 && (dir[end - 1] == '/' || dir[end - 1] == '\\')) {
        end--;
    }
    size_t start = end;
    while (start > 0 && dir[start - 1] != '/' && dir[start - 1] != '\\') {
        start--;
    }
    size_t n = 0;
    for (size_t i = start; i < end && n + 1 < cap; i++) {
        unsigned char c = (unsigned char)dir[i];
        char keep = '_';
        if (isalnum(c) || c == '_' || c == '-') {
            keep = (char)c;
        }
        out[n++] = keep;
    }
    out[n] = '\0';
    if (n == 0 || strcmp(out, "_") == 0) {
        (void)snprintf(out, cap, "app");
    }
}

/* Write one file, replacing every @NAME@ with the application's name. */
static bool
scaffold_write(const char *dir, const scaffold_file_t *f, const char *name,
               FILE *err)
{
    size_t dl = strlen(dir);
    size_t pl = strlen(f->path);
    char *path = malloc(dl + pl + 2);
    if (path == NULL) {
        (void)velo_text_printf(err, "velo: out of memory\n");
        return false;
    }
    (void)snprintf(path, dl + pl + 2, "%s/%s", dir, f->path);
    FILE *fp = fopen(path, "wb");
    if (fp == NULL) {
        (void)velo_text_printf(err, "velo: cannot write %s: %s\n", path,
                               strerror(errno));
        free(path);
        return false;
    }
    static const char key[] = "@NAME@";
    const size_t kl = sizeof(key) - 1;
    bool ok = true;
    size_t i = 0;
    while (i < f->len && ok) {
        if (i + kl <= f->len && memcmp(f->data + i, key, kl) == 0) {
            ok = fputs(name, fp) >= 0; /* text-eol: data */
            i += kl;
        } else {
            ok = fputc(f->data[i], fp) != EOF; /* text-eol: data */
            i++;
        }
    }
    if (fclose(fp) != 0) {
        ok = false;
    }
    if (!ok) {
        (void)velo_text_printf(err, "velo: cannot write %s: %s\n", path,
                               strerror(errno));
    }
    free(path);
    return ok;
}

int
velo_apps_scaffold_new(const char *dir, const char *tmpl, bool force, FILE *err)
{
    if (tmpl == NULL) {
        tmpl = VELO_APPS_SCAFFOLD_DEFAULT_TEMPLATE;
    }
    if (!scaffold_is_template(tmpl)) {
        (void)velo_text_printf(
            err, "velo: unknown template '%s' (see --list-templates)\n", tmpl);
        return 2;
    }
    if (dir[0] == '\0') {
        (void)velo_text_printf(err, "velo: --new needs a directory\n");
        return 2;
    }
    if (scaffold_exists(dir) && !scaffold_is_dir(dir)) {
        (void)velo_text_printf(err, "velo: %s exists and is not a directory\n",
                               dir);
        return 2;
    }
    if (scaffold_is_dir(dir)) {
        if (!force && scaffold_dir_nonempty(dir)) {
            (void)velo_text_printf(
                err, "velo: %s is not empty (--force writes into it)\n", dir);
            return 2;
        }
    } else if (scaffold_mkdirs(dir) != 0 || !scaffold_is_dir(dir)) {
        (void)velo_text_printf(err, "velo: cannot create %s: %s\n", dir,
                               strerror(errno));
        return 1;
    }
    char name[128];
    scaffold_app_name(dir, name, sizeof(name));
    for (size_t i = 0; i < SCAFFOLD_FILE_COUNT; i++) {
        const scaffold_file_t *f = &k_files[i];
        if ((strcmp(f->tmpl, tmpl) == 0 ||
             strcmp(f->tmpl, SCAFFOLD_COMMON) == 0) &&
            !scaffold_write(dir, f, name, err)) {
            return 1;
        }
    }
    return 0;
}
