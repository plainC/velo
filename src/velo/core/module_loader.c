/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file module_loader.c
 * @brief Dynamic module loading: dlopen a plugin, resolve its fixed
 *        velo_module_entry, and register the manifest (see module.h).
 *
 * Kept separate from module.c (the OS-header-free registry) because the loader
 * needs directory scanning and the dynlib shim, and because the dlopen'd
 * library HANDLES are loader-owned state distinct from the registry's manifest
 * pointers (which point into the loaded images). Scope is process lifetime: a
 * loaded plugin is never unloaded at runtime; velo_module_unload_all closes all
 * handles once at shutdown, after the fini hooks have run.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/core/dynlib.h"
#include "velo/module.h"
#include "velo/utils/log.h"

#include "platform.h"

#if defined(VELO_PLATFORM_WINDOWS)
#define VELO_PLUGIN_SUFFIX ".dll"
#define VELO_PATH_SEP "\\"
#else
#include <dirent.h>
#define VELO_PLUGIN_SUFFIX ".so"
#define VELO_PATH_SEP "/"
#endif

/** The fixed dlsym target a shared-built module exports (see VELO_MODULE). */
typedef const velo_module_manifest_t *(*velo_module_entry_fn)(void);

/* Handles for dlopen'd plugins, retained for the process lifetime. Sized like
 * the registry (a handle is stored only after its manifest registers, so this
 * can never overflow before velo_module_register caps the registry). */
typedef struct {
    velo_dynlib_t lib;
} plugin_handle_t;

/* Grown on demand alongside the module registry (load is startup,
 * single-threaded), so it never overflows once velo_module_register accepts a
 * plugin. VELO_CONFIG_MAX_MODULES is the initial size, not a cap. */
static plugin_handle_t *g_plugin_handles;
static size_t g_plugin_handle_count;
static size_t g_plugin_handle_cap;

/* Grow the handle table if full. false on OOM. */
static bool
plugin_handles_reserve(void)
{
    if (g_plugin_handle_count < g_plugin_handle_cap) {
        return true;
    }
    size_t newcap = g_plugin_handle_cap == 0 ? VELO_CONFIG_MAX_MODULES
                                             : g_plugin_handle_cap * 2;
    plugin_handle_t *grown = realloc(g_plugin_handles, newcap * sizeof(*grown));
    if (grown == NULL) {
        return false;
    }
    g_plugin_handles = grown;
    g_plugin_handle_cap = newcap;
    return true;
}

/* Max plugin filename length collected during a directory scan. */
#define VELO_PLUGIN_NAME_MAX 256

/* Resolve velo_module_entry in @p lib and call it; returns the manifest, or
 * NULL (logging the reason against @p path) if the symbol is absent or the
 * entry yields no usable manifest. */
static const velo_module_manifest_t *
plugin_manifest(velo_dynlib_t lib, const char *path)
{
    void *sym = velo_dynlib_symbol(lib, "velo_module_entry");
    if (sym == NULL) {
        VELO_WARNING("plugin %s has no velo_module_entry; skipped", path);
        return NULL;
    }
    /* Launder the symbol address into a function pointer (POSIX idiom) rather
     * than casting object<->function pointers directly. */
    velo_module_entry_fn entry;
    memcpy((void *)&entry, (const void *)&sym, sizeof(entry));

    const velo_module_manifest_t *m = entry();
    if (m == NULL || m->name == NULL) {
        VELO_WARNING("plugin %s: velo_module_entry returned no manifest", path);
        return NULL;
    }
    return m;
}

int
velo_module_load_file(const char *path)
{
    if (path == NULL) {
        return -1;
    }
    velo_dynlib_t lib = velo_dynlib_open(path);
    if (lib == NULL) {
        const char *err = velo_dynlib_error();
        VELO_WARNING("plugin load failed: %s (%s)", path,
                     err != NULL ? err : "unknown error");
        return -1;
    }

    const velo_module_manifest_t *m = plugin_manifest(lib, path);
    /* velo_module_register enforces name-uniqueness and the ABI gates, logging
     * the specific reason; a NULL manifest never registers. Reserve the handle
     * slot too (it grows in lockstep with the registry). Either way a rejected
     * plugin is closed. */
    if (m == NULL || !plugin_handles_reserve() ||
        velo_module_register(m) != 0) {
        velo_dynlib_close(lib);
        return -1;
    }
    g_plugin_handles[g_plugin_handle_count].lib = lib;
    g_plugin_handle_count++;
    VELO_DEBUG("plugin loaded: %s -> module \"%s\"", path, m->name);
    return 0;
}

/* True if @p name ends with @p suffix. */
static bool
name_has_suffix(const char *name, const char *suffix)
{
    size_t nlen = strlen(name);
    size_t slen = strlen(suffix);
    return nlen >= slen && strcmp(name + nlen - slen, suffix) == 0;
}

/* qsort comparator over VELO_PLUGIN_NAME_MAX-wide filename slots. */
static int
name_cmp(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

/* Append @p src to the growable name list (*names, *count of *cap slots),
 * doubling on demand. false on OOM. */
static bool
names_push(char (**names)[VELO_PLUGIN_NAME_MAX], size_t *count, size_t *cap,
           const char *src)
{
    if (*count == *cap) {
        size_t newcap = (*cap == 0) ? VELO_CONFIG_MAX_MODULES : *cap * 2;
        char (*grown)[VELO_PLUGIN_NAME_MAX] =
            realloc(*names, newcap * sizeof(*grown));
        if (grown == NULL) {
            return false;
        }
        *names = grown;
        *cap = newcap;
    }
    strncpy((*names)[*count], src, VELO_PLUGIN_NAME_MAX - 1);
    (*names)[*count][VELO_PLUGIN_NAME_MAX - 1] = '\0';
    (*count)++;
    return true;
}

/* Collect plugin filenames (matching VELO_PLUGIN_SUFFIX) from @p dir into a
 * freshly-allocated, growable list returned through @p names_out (caller
 * frees). Returns the count, or -1 if the directory cannot be opened. */
static int
collect_plugin_names(const char *dir, char (**names_out)[VELO_PLUGIN_NAME_MAX])
{
    char (*names)[VELO_PLUGIN_NAME_MAX] = NULL;
    size_t count = 0;
    size_t cap = 0;
    /* Establish the out-param up front so every early return leaves the caller
     * a NULL to free, not an indeterminate pointer. */
    *names_out = NULL;
#if defined(VELO_PLATFORM_WINDOWS)
    char pattern[VELO_PLUGIN_NAME_MAX];
    snprintf(pattern, sizeof(pattern), "%s%s*", dir, VELO_PATH_SEP);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        VELO_WARNING("plugin dir scan failed: %s", dir);
        return -1;
    }
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 &&
            name_has_suffix(fd.cFileName, VELO_PLUGIN_SUFFIX)) {
            if (!names_push(&names, &count, &cap, fd.cFileName)) {
                VELO_WARNING("plugin dir scan: out of memory, truncating at "
                             "%zu entries",
                             count);
                break;
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (d == NULL) {
        VELO_WARNING("plugin dir scan failed: %s", dir);
        return -1;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        /* Skip subdirectories (parity with the Windows branch); DT_UNKNOWN
         * filesystems fall through and a non-loadable entry just fails dlopen.
         */
        if (e->d_type != DT_DIR &&
            name_has_suffix(e->d_name, VELO_PLUGIN_SUFFIX)) {
            if (!names_push(&names, &count, &cap, e->d_name)) {
                VELO_WARNING("plugin dir scan: out of memory, truncating at "
                             "%zu entries",
                             count);
                break;
            }
        }
    }
    closedir(d);
#endif
    *names_out = names;
    return (int)count;
}

int
velo_module_load_dir(const char *dir)
{
    if (dir == NULL) {
        return -1;
    }
    char (*names)[VELO_PLUGIN_NAME_MAX] = NULL;
    int found = collect_plugin_names(dir, &names);
    if (found < 0) {
        free(names);
        return -1;
    }
    /* Sort for a deterministic load order (readdir order is unspecified), which
     * fixes registration order and hence module init/fini order. Guard the
     * empty case: a dir with no plugins leaves names NULL, and qsort's pointer
     * parameter is nonnull even for a zero count. */
    if (found > 0) {
        qsort(names, (size_t)found, VELO_PLUGIN_NAME_MAX, name_cmp);
    }

    int loaded = 0;
    for (int i = 0; i < found; i++) {
        char path[VELO_PLUGIN_NAME_MAX * 2];
        snprintf(path, sizeof(path), "%s%s%s", dir, VELO_PATH_SEP, names[i]);
        if (velo_module_load_file(path) == 0) {
            loaded++;
        }
    }
    free(names);
    return loaded;
}

void
velo_module_unload_all(void)
{
    /* Reverse load order (teardown mirrors setup). The registry is not touched;
     * after this returns its manifest pointers dangle into unmapped images, so
     * nothing may consult it again. */
    for (size_t i = g_plugin_handle_count; i-- > 0;) {
        velo_dynlib_close(g_plugin_handles[i].lib);
        g_plugin_handles[i].lib = NULL;
    }
    free(g_plugin_handles);
    g_plugin_handles = NULL;
    g_plugin_handle_count = 0;
    g_plugin_handle_cap = 0;
}
