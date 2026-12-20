/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file module.c
 * @brief Module registry + caller-owned spawn (see module.h).
 *
 * A fixed global registry of manifest pointers (the manifests are const data
 * that outlive the registry). Lookup is by name; spawning a module task hands
 * the freshly-minted instance to the CALLER's nursery, so the module never owns
 * the tasks it provides.
 */

#include "velo/module.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "velo/nursery.h"
#include "velo/utils/log.h"

/* Process-global module registry, grown on demand (registration is startup,
 * single-threaded before the engine runs, so no lock). VELO_CONFIG_MAX_MODULES
 * is the initial size, not a cap. */
static const velo_module_manifest_t **g_modules;
static size_t g_module_count;
static size_t g_module_cap;

/* Grow the registry if full. false on OOM. */
static bool
modules_reserve(void)
{
    if (g_module_count < g_module_cap) {
        return true;
    }
    size_t newcap =
        g_module_cap == 0 ? VELO_CONFIG_MAX_MODULES : g_module_cap * 2;
    /* g_modules is a pointer-to-pointer array; cast both directions of the
     * realloc explicitly (clang-tidy flags multilevel void*<->T** conversion)
     * and size by the element type (a manifest pointer) rather than sizeof(*p)
     * on a pointer-to-aggregate. */
    const velo_module_manifest_t **grown =
        (const velo_module_manifest_t **)realloc(
            (void *)g_modules, newcap * sizeof(const velo_module_manifest_t *));
    if (grown == NULL) {
        return false;
    }
    g_modules = grown;
    g_module_cap = newcap;
    return true;
}

/* Runtime >= floor, lexicographic — mirrors velo_task_abi_compatible
 * (src/velo/core/task.c). A 0.0.0 floor accepts any runtime. */
static bool
module_abi_compatible(velo_version_t floor)
{
    const velo_version_t rt = VELO_VERSION_CURRENT;
    if (rt.major != floor.major) {
        return rt.major > floor.major;
    }
    if (rt.minor != floor.minor) {
        return rt.minor > floor.minor;
    }
    return rt.patch >= floor.patch;
}

/* Validate a manifest's shape and ABI floor, independent of registry state. */
static bool
module_manifest_valid(const velo_module_manifest_t *m)
{
    if (m == NULL || m->name == NULL) {
        VELO_WARNING("velo_module_register: NULL manifest or name");
        return false;
    }
    /* Append-only POD ABI gate (mirrors the velo_task_info_t struct_bytes
     * idiom): the manifest must be at least large enough to hold every field
     * the runtime reads — the last of which is task_count. A plugin built
     * against an older header would simply lack trailing fields we read; a
     * newer one carries extra trailing fields we ignore. We never read past
     * m->struct_bytes. Statically-linked manifests built against this header
     * pass trivially. */
    static const size_t kModuleMinBytes =
        offsetof(velo_module_manifest_t, task_count) +
        sizeof(((const velo_module_manifest_t *)0)->task_count);
    if (m->struct_bytes < kModuleMinBytes) {
        VELO_WARNING("velo_module_register: module \"%s\" manifest too small "
                     "(struct_bytes %u, need >= %zu)",
                     m->name, (unsigned)m->struct_bytes, kModuleMinBytes);
        return false;
    }
    if (!module_abi_compatible(m->min_velo)) {
        VELO_WARNING(
            "velo_module_register: module \"%s\" requires a newer Velo "
            "runtime (floor %u.%u.%u)",
            m->name, (unsigned)m->min_velo.major, (unsigned)m->min_velo.minor,
            (unsigned)m->min_velo.patch);
        return false;
    }
    return true;
}

int
velo_module_register(const velo_module_manifest_t *m)
{
    if (!module_manifest_valid(m)) {
        return -1;
    }
    if (velo_module_find(m->name) != NULL) {
        VELO_WARNING("velo_module_register: duplicate module name \"%s\"",
                     m->name);
        return -1;
    }
    if (!modules_reserve()) {
        VELO_WARNING(
            "velo_module_register: out of memory; module \"%s\" rejected",
            m->name);
        return -1;
    }
    g_modules[g_module_count++] = m;
    VELO_DEBUG("module registered: \"%s\" %u.%u.%u (%zu task(s))", m->name,
               (unsigned)m->own.major, (unsigned)m->own.minor,
               (unsigned)m->own.patch, m->task_count);
    return 0;
}

size_t
velo_module_init_all(void)
{
    size_t ran = 0;
    for (size_t i = 0; i < g_module_count; i++) {
        const velo_module_manifest_t *m = g_modules[i];
        if (m->module_init == NULL) {
            continue;
        }
        ran++;
        int rc = m->module_init();
        if (rc != 0) {
            VELO_WARNING("module \"%s\" init returned %d", m->name, rc);
        }
    }
    return ran;
}

void
velo_module_fini_all(void)
{
    /* Reverse registration order (teardown is the mirror of setup). */
    for (size_t i = g_module_count; i-- > 0;) {
        const velo_module_manifest_t *m = g_modules[i];
        if (m->module_fini != NULL) {
            m->module_fini();
        }
    }
}

const velo_module_manifest_t *
velo_module_find(const char *name)
{
    if (name == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < g_module_count; i++) {
        if (strcmp(g_modules[i]->name, name) == 0) {
            return g_modules[i];
        }
    }
    return NULL;
}

size_t
velo_module_count(void)
{
    return g_module_count;
}

void
velo_module_reset(void)
{
    free((void *)g_modules);
    g_modules = NULL;
    g_module_count = 0;
    g_module_cap = 0;
}

/* Locate a task entry within a module manifest by name. */
static const velo_module_task_t *
module_find_task(const velo_module_manifest_t *m, const char *task)
{
    if (m == NULL || task == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < m->task_count; i++) {
        if (m->tasks[i].name != NULL && strcmp(m->tasks[i].name, task) == 0) {
            return &m->tasks[i];
        }
    }
    return NULL;
}

velo_task_header_t *
velo_module_make(const char *module, const char *task, const char *args)
{
    const velo_module_manifest_t *m = velo_module_find(module);
    const velo_module_task_t *t = module_find_task(m, task);
    if (t == NULL || t->make == NULL) {
        VELO_WARNING("velo_module_make: no task \"%s\" in module \"%s\"",
                     task != NULL ? task : "(null)",
                     module != NULL ? module : "(null)");
        return NULL;
    }
    return t->make(args);
}

int
velo_module_spawn(velo_nursery_t *owner, const char *module, const char *task,
                  const char *args)
{
    if (owner == NULL) {
        return -1;
    }
    velo_task_header_t *child = velo_module_make(module, task, args);
    if (child == NULL) {
        return -1;
    }
    /* Hand the instance to the CALLER's nursery: it owns it (cancel/join on the
     * owner reaches it), the module does not. velo__nursery_spawn takes
     * ownership unconditionally — even on rejection (nursery or task registry
     * full) it frees the child — and REPORTS the rejection, so admission is
     * read straight off the call. */
    return velo__nursery_spawn(owner, child) ? 0 : -1;
}

/* Locate a TYPED task entry (argv_tasks) within a module manifest by name. */
static const velo_module_task_argv_t *
module_find_task_argv(const velo_module_manifest_t *m, const char *task)
{
    if (m == NULL || task == NULL) {
        return NULL;
    }
    /* argv_tasks / argv_task_count are APPENDED fields: a manifest built
     * against an older header (a dynamically-loaded plugin) predates them, so
     * reading them would run past m->struct_bytes. Such a manifest simply has
     * no typed tasks. (A statically-linked manifest built against this header
     * always clears the gate.) */
    static const size_t kArgvMinBytes =
        offsetof(velo_module_manifest_t, argv_task_count) +
        sizeof(((const velo_module_manifest_t *)0)->argv_task_count);
    if (m->struct_bytes < kArgvMinBytes) {
        return NULL;
    }
    for (size_t i = 0; i < m->argv_task_count; i++) {
        if (m->argv_tasks[i].name != NULL &&
            strcmp(m->argv_tasks[i].name, task) == 0) {
            return &m->argv_tasks[i];
        }
    }
    return NULL;
}

velo_task_header_t *
velo_module_make_v(const char *module, const char *task,
                   const velo_module_arg_t *argv, size_t argc)
{
    const velo_module_manifest_t *m = velo_module_find(module);
    const velo_module_task_argv_t *t = module_find_task_argv(m, task);
    if (t == NULL || t->make == NULL) {
        VELO_WARNING(
            "velo_module_make_v: no typed task \"%s\" in module \"%s\"",
            task != NULL ? task : "(null)", module != NULL ? module : "(null)");
        return NULL;
    }
    return t->make(argv, argc);
}

int
velo_module_spawn_v(velo_nursery_t *owner, const char *module, const char *task,
                    const velo_module_arg_t *argv, size_t argc)
{
    if (owner == NULL) {
        return -1;
    }
    velo_task_header_t *child = velo_module_make_v(module, task, argv, argc);
    if (child == NULL) {
        return -1;
    }
    /* Same ownership contract as velo_module_spawn: the caller's nursery owns
     * the instance; velo__nursery_spawn takes it unconditionally (freeing it on
     * rejection) and reports whether it was admitted. */
    return velo__nursery_spawn(owner, child) ? 0 : -1;
}

int
velo_module_task_result(const char *module, velo_task_header_t *task,
                        const velo_module_result_t **out)
{
    const velo_module_manifest_t *m = velo_module_find(module);
    if (m == NULL || task == NULL || out == NULL) {
        return -1;
    }
    /* An appended field: an older plugin's manifest ends before it. */
    static const size_t kResultMinBytes =
        offsetof(velo_module_manifest_t, task_result) +
        sizeof(((const velo_module_manifest_t *)0)->task_result);
    if (m->struct_bytes < kResultMinBytes || m->task_result == NULL) {
        return -1;
    }
    const velo_module_result_t *r = m->task_result(task);
    if (r == NULL) {
        return 0;
    }
    *out = r;
    return 1;
}
