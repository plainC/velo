/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file module.h
 * @brief Modules: reusable, separately-authored namespaces of task factories.
 *
 * A **module** is a code/namespace provider — it exports a manifest naming its
 * version and a table of **task factories**. It does NOT own the tasks it
 * mints: an instance created through @ref velo_module_spawn is parented to the
 * **caller's** nursery, so ordinary structured-concurrency cancellation governs
 * it (killing the caller cancels exactly the caller's subtree). A shared
 * service module (e.g. file storage) can therefore serve unrelated callers A
 * and B without their tasks sharing a lifetime.
 *
 * In this milestone modules are **statically linked**: compiled into the binary
 * and registered at startup from a build-time table (see the @c VELO_MODULES
 * CMake option). Dynamic loading (dlopen/LoadLibrary) is a future milestone
 * behind this same manifest ABI, so the manifest already carries version fields
 * for ABI negotiation.
 *
 * Optional one-shot @c module_init / @c module_fini hooks set up and tear down
 * module-global state (not tasks); they run once at startup and shutdown.
 *
 * A module source declares its manifest with @ref VELO_MODULE and provides a
 * factory per task:
 * @code
 *   static velo_task_header_t *make_echo(const char *args) { ... }
 *   static const velo_module_task_t mymod_tasks[] = {
 *       {"echo", make_echo},
 *   };
 *   VELO_MODULE(mymod, 0, 1, 0, "mymod", "Example module",
 *               .tasks = mymod_tasks, .task_count = 1);
 * @endcode
 */
#ifndef VELO_MODULE_H
#define VELO_MODULE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/macros.h"  /* VELO_EXPAND_ */
#include "velo/nursery.h" /* velo_nursery_t */
#include "velo/types.h"   /* velo_task_header_t */
#include "velo/version.h" /* velo_version_t, VELO_VERSION_CURRENT */

/**
 * @brief A task factory: allocates and initialises a concrete task instance and
 *        returns its header (refcount 1, ready to queue).
 *
 * Stackless coroutines carry their state in a concrete struct, so a module
 * exports factories — not bare run_fns. @p args is the (optional)
 * caller-supplied argument string. Returns NULL on allocation failure.
 *
 * @p args IS BORROWED FOR THE CALL, and NULL means "none". The same contract
 * @ref VELO_MODULE_ARG_STR states for the typed table, written here too
 * because this is the path the shell actually uses and the borrow is SHORT:
 * a caller may hand over a pointer into its own stack buffer, gone before the
 * minted task ever runs. **A factory that must outlive the call copies**; one
 * that stores the pointer has written a use-after-free that prints the right
 * answer whenever the stack happens not to have been reused. The C backend's
 * generated factory copies into the task's own allocation (EMB5).
 */
typedef velo_task_header_t *(*velo_module_task_fn_t)(const char *args);

/**
 * @brief One named, spawnable task entry in a module manifest.
 *
 * No version field: a task's version is its own self-description
 * (@c VELO_TASK_INFO inside the @c run_fn), retrievable via
 * @ref velo_task_request_info — duplicating it here would only invite drift.
 */
typedef struct {
    const char *name;           /**< Lookup key for @ref velo_module_spawn. */
    velo_module_task_fn_t make; /**< Factory for an instance. */
} velo_module_task_t;

/**
 * @brief The kind of a typed spawn argument (@ref velo_module_arg_t).
 *
 * A coroutine / typed module task is spawned with TYPED arguments (a channel to
 * talk over, plus scalars / a config string) rather than a single string. Each
 * argument is a raw 64-bit @c slot decoded by its kind — the same raw-slot
 * model the runtime already uses (a channel by pointer, a scalar in an int64
 * slot).
 */
typedef enum velo_module_arg_kind {
    VELO_MODULE_ARG_INT = 0, /**< @c slot is an @c int64_t. */
    VELO_MODULE_ARG_FLOAT,   /**< @c slot is a @c double, by its bit pattern. */
    VELO_MODULE_ARG_BOOL,    /**< @c slot is 0 / 1. */
    VELO_MODULE_ARG_STR,  /**< @c slot is a @c const @c char* (NUL-terminated),
                             BORROWED for the make() call. */
    VELO_MODULE_ARG_CHAN, /**< @c slot is a @c struct @c velo_chan* (see
                             velo/chan.h) — the shared value channel the task
                             and its caller talk over. Borrowed (pool-owned). */
} velo_module_arg_kind_t;

/**
 * @brief One typed spawn argument: a raw 64-bit slot tagged by its kind.
 *
 * Decode by @c kind: INT/BOOL read @c slot directly, FLOAT bit-reinterprets it,
 * STR/CHAN cast it back to the pointer (`(const char *)(intptr_t)slot` /
 * `(struct velo_chan *)(intptr_t)slot`). Pointer arguments are BORROWED across
 * the make() call — the factory copies anything it must outlive the call.
 */
typedef struct velo_module_arg {
    velo_module_arg_kind_t kind;
    int64_t slot; /**< Raw value, or a pointer's bits (STR / CHAN). */
} velo_module_arg_t;

/**
 * @brief A typed task factory: builds an instance from TYPED arguments.
 *
 * The coroutine / channel-based counterpart to @ref velo_module_task_fn_t.
 * @p argv (length @p argc) is borrowed for the call. Returns NULL on failure.
 */
typedef velo_task_header_t *(*velo_module_task_argv_fn_t)(
    const velo_module_arg_t *argv, size_t argc);

/** One named, spawnable TYPED task entry (see @ref velo_module_task_argv_fn_t).
 */
typedef struct {
    const char *name;                /**< Lookup key for velo_module_spawn_v. */
    velo_module_task_argv_fn_t make; /**< Typed factory for an instance. */
} velo_module_task_argv_t;

/** Capacity of @ref velo_module_result_t::text, NUL included. */
#define VELO_MODULE_RESULT_TEXT_MAX 256

/**
 * @brief How a module task ended (see @ref
 * velo_module_manifest_t::task_result).
 *
 * A manifest is shared, constant data and a result belongs to one instance, so
 * this record lives in the task and the manifest carries the reader.
 *
 * A velo task's @c status is its `main`'s `int` return, or 1 when it faulted,
 * returned the error half of a `T ! E`, or was cancelled; 0 otherwise.
 *
 * Append-only: @c struct_bytes says how much of it this task's module knew, so
 * a host copies at most that (@ref velo_module_result_copy).
 */
typedef struct velo_module_result {
    uint32_t struct_bytes; /**< @c sizeof at build; set by the task. */
    int32_t status;        /**< 0 = success. */
    int32_t fault; /**< The runtime fault's @c velo_error_code_t, or 0. */
    /** One line saying what went wrong, or "" for nothing to say. Cut to fit,
     * never overrun. */
    char text[VELO_MODULE_RESULT_TEXT_MAX];
} velo_module_result_t;

/**
 * @brief The slot a task embeds: its result plus the flag that publishes it.
 *
 * Zero-initialised means "not finished". The task fills @c result, then calls
 * @ref velo_module_result_publish as its last store to itself. A task that was
 * minted and never run stays unpublished.
 */
typedef struct velo_module_result_cell {
    atomic_bool done;
    velo_module_result_t result;
} velo_module_result_cell_t;

/** Publish @p cell: a reader on any thread may now see the result. */
static inline void
velo_module_result_publish(velo_module_result_cell_t *cell)
{
    atomic_store_explicit(&cell->done, true, memory_order_release);
}

/** The published result of @p cell, or NULL until there is one. */
static inline const velo_module_result_t *
velo_module_result_read(velo_module_result_cell_t *cell)
{
    return atomic_load_explicit(&cell->done, memory_order_acquire)
               ? &cell->result
               : NULL;
}

/**
 * Copy @p from into @p to, reading only what @p from's module wrote. Fields
 * newer than that module stay zero.
 */
static inline void
velo_module_result_copy(velo_module_result_t *to,
                        const velo_module_result_t *from)
{
    size_t n =
        from->struct_bytes < sizeof *to ? from->struct_bytes : sizeof *to;
    memset(to, 0, sizeof *to);
    memcpy(to, from, n);
    to->struct_bytes = (uint32_t)sizeof *to;
}

/**
 * @struct velo_module_manifest_t
 * @brief A module's self-description: identity, version, and task factories.
 *
 * Append-only POD (like @ref velo_task_info_t): @c struct_bytes is captured at
 * build time, and new fields must be APPENDED (never reordered) so it stays a
 * valid forward-compatibility marker for a future dynamic loader.
 */
typedef struct {
    uint16_t struct_bytes;     /**< @c sizeof at build (auto via macro). */
    velo_version_t velo;       /**< Velo version built against (auto). */
    velo_version_t own;        /**< This module's own version. */
    velo_version_t min_velo;   /**< Minimum runtime version; 0.0.0 = any. */
    const char *name;          /**< Unique module name. */
    const char *description;   /**< One-line description. */
    int (*module_init)(void);  /**< One-shot global setup; 0 = ok. Nullable. */
    void (*module_fini)(void); /**< One-shot global teardown. Nullable. */
    const velo_module_task_t *tasks; /**< Task-factory table (count below). */
    size_t task_count;               /**< Number of entries in @c tasks. */
    /** TYPED task-factory table (spawned via @ref velo_module_spawn_v) — a
     * coroutine / channel-based task; NULL / 0 for a module with none. Appended
     * (struct_bytes gates it), so an older module leaves it zero-initialised.
     */
    const velo_module_task_argv_t *argv_tasks;
    size_t argv_task_count;
    /** How a finished instance of one of this module's tasks ended: NULL until
     * it has finished, then a record inside the task, valid until its last
     * release. NULL here means this module has no result channel; so does a
     * manifest built before this field, whose struct_bytes stops short of it.
     * Read it through @ref velo_module_task_result. */
    const velo_module_result_t *(*task_result)(velo_task_header_t *task);
} velo_module_manifest_t;

/**
 * @brief Export attribute for a loadable plugin's entry point.
 *
 * ELF default visibility already exports it; the attribute future-proofs the
 * entry against a global @c -fvisibility=hidden and is what Windows DLLs
 * require.
 */
#if defined(_WIN32) || defined(_WIN64)
#define VELO_MODULE_EXPORT __declspec(dllexport)
#else
#define VELO_MODULE_EXPORT __attribute__((visibility("default")))
#endif

/**
 * @brief Export attribute for a symbol of a TOOL target that a plugin resolves
 *        from the host executable.
 *
 * velo_lang, velo_apps, velo_modules and the executable build with
 * hidden visibility, so a dlopened library can bind to none of their names; the
 * runtime targets keep default visibility, their velo_ names are the plugin
 * ABI (docs/dev/architecture-layers.md#what-the-executable-exports). Empty on
 * Windows: exports go through the linker there, and Windows loads no plugin.
 */
#if defined(_WIN32) || defined(_WIN64)
#define VELO_HOST_EXPORT
#else
#define VELO_HOST_EXPORT __attribute__((visibility("default")))
#endif

/**
 * @brief Emit the loadable-plugin entry point, but only in a shared build.
 *
 * When @c VELO_MODULE_SHARED is defined (set by the MODULE CMake target), the
 * module also exports a fixed-name function @c velo_module_entry that the
 * dynamic loader resolves via dlsym/GetProcAddress — decoupling the loader from
 * the per-module @c <sym>. A loadable shared object therefore carries EXACTLY
 * ONE @ref VELO_MODULE (two would doubly define @c velo_module_entry → a
 * duplicate-symbol link error). In a static build it emits only a redundant
 * @c extern declaration, which the call-site @c ; terminates — so the static
 * path's emitted tokens are unchanged.
 */
#ifdef VELO_MODULE_SHARED
#define VELO_MODULE_ENTRY_(sym)                                                \
    VELO_MODULE_EXPORT const velo_module_manifest_t *velo_module_entry(void);  \
    VELO_MODULE_EXPORT const velo_module_manifest_t *velo_module_entry(void)   \
    {                                                                          \
        return &velo_module_##sym;                                             \
    }                                                                          \
    extern const velo_module_manifest_t velo_module_##sym
#else
#define VELO_MODULE_ENTRY_(sym)                                                \
    extern const velo_module_manifest_t velo_module_##sym
#endif

/**
 * @brief Declare a module's manifest as @c velo_module_<sym>.
 *
 * Mirrors @ref VELO_TASK_INFO: fills @c struct_bytes and the built-against @c
 * velo automatically; the caller supplies its own major.minor.patch, name, and
 * description, with further fields (@c .tasks / @c .task_count / @c .min_velo /
 * @c .module_init / @c .module_fini) as trailing designated initialisers. The
 * symbol has external linkage so a static registration table can reference it;
 * the preceding @c extern declaration keeps it prototyped under
 * @c -Werror=missing-variable-declarations. In a shared build it additionally
 * emits the @c velo_module_entry export (see @ref VELO_MODULE_ENTRY_).
 *
 * @param sym  C identifier suffix for the manifest symbol (must be unique).
 * @param maj  Module major version.
 * @param min  Module minor version.
 * @param pat  Module patch version.
 * @param nm   Unique module name (string literal or static @c const char*).
 * @param desc One-line description.
 * @param ...  Optional designated initialisers for further fields.
 *
 * Forwarded through @ref VELO_EXPAND_ with an appended empty trailing argument,
 * so the inner `...` always gets at least one argument even when the caller
 * supplies no optional field. Omitting it would be a GNU extension (ISO C11
 * 6.10.3p4) that `-Wpedantic` reports — and this macro is compiled by
 * third-party plugin authors, whose compiler we do not choose. Mirrors
 * @ref VELO_TASK_INFO.
 */
#define VELO_MODULE(...) VELO_EXPAND_(VELO_MODULE_(__VA_ARGS__, ))
#define VELO_MODULE_(sym, maj, min, pat, nm, desc, ...)                        \
    extern const velo_module_manifest_t velo_module_##sym;                     \
    const velo_module_manifest_t velo_module_##sym = {                         \
        .struct_bytes = (uint16_t)sizeof(velo_module_manifest_t),              \
        .velo = VELO_VERSION_CURRENT,                                          \
        .own = {(uint16_t)(maj), (uint16_t)(min), (uint16_t)(pat)},            \
        .name = (nm),                                                          \
        .description = (desc),                                                 \
        __VA_ARGS__};                                                          \
    VELO_MODULE_ENTRY_(sym)

/**
 * @brief Register a module manifest in the global registry.
 *
 * Validates @p m (non-NULL, plausible @c struct_bytes, ABI floor satisfied via
 * the runtime version, and a name not already registered) and stores the
 * pointer (the manifest must outlive the registry — statically-linked manifests
 * are @c const data, so this always holds). Does NOT run @c module_init; call
 * @ref velo_module_init_all once all modules are registered.
 *
 * @param m Manifest to register. No-op-fail if NULL.
 * @return 0 on success; negative on rejection (full / duplicate / bad
 *         struct_bytes / incompatible version).
 */
int velo_module_register(const velo_module_manifest_t *m);

/**
 * @brief Register every statically-linked module selected at build time.
 *
 * Defined by the CMake-generated registration unit (from the @c VELO_MODULES
 * option): it calls @ref velo_module_register for each compiled-in module. The
 * body is empty when no modules are selected. Call once at startup, before
 * @ref velo_module_init_all.
 */
void velo_modules_register_static(void);

/**
 * @brief Run every registered module's @c module_init hook once, in
 *        registration order. A hook returning non-zero is logged; registration
 *        of that module's tasks still stands (P1 has no rollback). Idempotent
 *        per process is the caller's responsibility (call once at startup).
 * @return The number of @c module_init hooks that ran, failing ones
 *         included.
 */
size_t velo_module_init_all(void);

/**
 * @brief Run every registered module's @c module_fini hook once, in REVERSE
 *        registration order. Call once at shutdown.
 */
void velo_module_fini_all(void);

/**
 * @brief Find a registered module by name.
 * @param name Module name. NULL returns NULL.
 * @return The manifest, or NULL if no module of that name is registered.
 */
const velo_module_manifest_t *velo_module_find(const char *name);

/** @brief Number of currently registered modules. */
size_t velo_module_count(void);

/**
 * @brief Clear the module registry (does NOT run @c module_fini).
 *
 * Intended for test isolation between cases (mirrors
 * @c velo_scheduler_reset_ids). Not for production teardown — use
 * @ref velo_module_fini_all there.
 */
void velo_module_reset(void);

/**
 * @brief Mint a task instance from a module's factory; the caller owns it.
 *
 * Looks up @p task in module @p module and calls its factory with @p args. The
 * returned header has refcount 1 and is ready to queue — the caller decides its
 * lifetime (queue it directly, or pass it to a nursery). Returns NULL if the
 * module or task is unknown, or the factory failed.
 *
 * @p args may be NULL ("no arguments") and is BORROWED FOR THIS CALL ONLY:
 * once this returns, the caller may free or reuse the buffer immediately,
 * whether or not the task has run. The factory owns copying anything it needs
 * later — see @ref velo_module_task_fn_t, which states the obligation on the
 * side that has to meet it.
 */
velo_task_header_t *velo_module_make(const char *module, const char *task,
                                     const char *args);

/**
 * @brief Mint a module task and spawn it under @p owner — the owner owns it.
 *
 * Convenience over @ref velo_module_make + @ref velo__nursery_spawn: the
 * instance becomes a child of @p owner, so the owner's @ref velo_nursery_cancel
 * (e.g. when the owning task is killed) cancels it — the module never owns it.
 * Must be called from within a task's @c run_fn (it queues on the current
 * scheduler). The registry lookup is the authorisation (no spawn-manifest
 * check; capability gating is a future milestone).
 *
 * @param owner  The caller's nursery. No-op if NULL.
 * @param module Module name.
 * @param task   Task entry name within the module.
 * @param args   Optional argument string passed to the factory.
 * @return 0 if the instance was minted and admitted to @p owner; negative if
 *         the module/task is unknown, the factory failed, or the nursery/task
 *         registry was full (in which case nothing remains spawned — the minted
 *         instance is dropped and freed).
 */
int velo_module_spawn(velo_nursery_t *owner, const char *module,
                      const char *task, const char *args);

/**
 * @brief Mint a TYPED task instance from a module's @c argv_tasks table.
 *
 * The typed counterpart to @ref velo_module_make: looks up @p task among module
 * @p module's @ref velo_module_task_argv_t entries and calls its factory with
 * the borrowed @p argv (length @p argc). Returns NULL if the module or typed
 * task is unknown, or the factory failed. The caller owns the returned header
 * (refcount 1, ready to queue).
 */
velo_task_header_t *velo_module_make_v(const char *module, const char *task,
                                       const velo_module_arg_t *argv,
                                       size_t argc);

/**
 * @brief Mint a typed module task and spawn it under @p owner (the owner owns
 *        it) — the typed counterpart to @ref velo_module_spawn.
 *
 * The typed arguments carry a @ref VELO_MODULE_ARG_CHAN channel (and any
 * scalars / config string) into a coroutine / channel-based C task, which then
 * talks to the caller over that shared @c velo_chan. Must be called from within
 * a task's @c run_fn (it queues on the current scheduler).
 *
 * @param owner  The caller's nursery. No-op if NULL.
 * @param module Module name.
 * @param task   Typed task entry name within the module.
 * @param argv   The @p argc typed arguments, borrowed for the make() call.
 * @param argc   Argument count.
 * @return 0 if the instance was minted and admitted to @p owner; negative if
 *         the module/typed-task is unknown, the factory failed, or the
 *         nursery/task registry was full (nothing remains spawned).
 */
int velo_module_spawn_v(velo_nursery_t *owner, const char *module,
                        const char *task, const velo_module_arg_t *argv,
                        size_t argc);

/**
 * @brief Read how an instance of a task from @p module ended.
 *
 * The record is safe to read from any thread while the caller holds a reference
 * to @p task. The registry lookup is not synchronised, so nothing may be
 * registering at the same time. @p *out points into the task, valid only until
 * its last release.
 *
 * 0 means no result YET, and one may never come: a task torn down at shutdown
 * without running, one that failed before its epilogue, or a @p task that is
 * not this module's entry all read 0. A poller needs its own way out.
 *
 * @param module Module the task was minted from.
 * @param task   The instance.
 * @param out    Receives the record when this returns 1. Not touched otherwise.
 * @return 1 finished, @p *out set; 0 still running; negative if the module is
 *         unknown or has no result channel.
 */
int velo_module_task_result(const char *module, velo_task_header_t *task,
                            const velo_module_result_t **out);

/* ========================================================================== */
/* Dynamic loading (milestone 2)                                              */
/* ========================================================================== */

/**
 * @brief Load one plugin shared object and register its module.
 *
 * Opens @p path, resolves the fixed entry point @c velo_module_entry (a plugin
 * built with @c VELO_MODULE_SHARED exports exactly one), calls it to obtain the
 * manifest, and registers it via @ref velo_module_register (which runs the
 * @c struct_bytes and @c min_velo ABI gates). The plugin's @c velo_* symbols
 * resolve against the host executable, which must export them (link with
 * @c ENABLE_EXPORTS). A file that cannot be opened, lacks the entry point, or
 * whose manifest is rejected (including a duplicate name) is logged and skipped
 * — never fatal. On success the library handle is retained for the process
 * lifetime (no runtime unload; see @ref velo_module_unload_all).
 *
 * @param path Filesystem path to the plugin (.so / .dll).
 * @return 0 on success; negative on any failure.
 */
int velo_module_load_file(const char *path);

/**
 * @brief Scan a directory for plugins and load each one.
 *
 * Loads every regular file in @p dir whose name ends in the platform shared
 * object suffix (@c .so on POSIX, @c .dll on Windows), in sorted
 * (deterministic) order, via @ref velo_module_load_file. Bad files are logged
 * and skipped.
 *
 * @param dir Directory to scan. No-op-fail if NULL.
 * @return Number of plugins successfully loaded, or negative if @p dir could
 *         not be opened.
 */
int velo_module_load_dir(const char *dir);

/**
 * @brief Close every dynamically-loaded plugin handle (in reverse load order).
 *
 * Process-shutdown teardown: call AFTER @ref velo_module_fini_all (the fini
 * hooks live in the plugin images and must run while still mapped) and BEFORE
 * tearing down logging. Does NOT touch the module registry — after this
 * returns, no registered manifest pointer may be dereferenced (they point into
 * the now unmapped images). Statically-linked modules are unaffected.
 */
void velo_module_unload_all(void);

#endif /* VELO_MODULE_H */
