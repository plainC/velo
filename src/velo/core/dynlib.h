/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file dynlib.h
 * @brief Private, platform-abstracted dynamic-library loading (dlopen /
 *        LoadLibrary).
 *
 * This is an internal core primitive with two consumers: the module loader
 * (module_loader.c), which opens plugin @b paths, and the language's @c
 * \@extern FFI (extern_ffi.c), which also resolves the @b logical aliases of
 * @ref velo_dynlib_lib_candidates. It is included as @c "velo/core/dynlib.h" —
 * the same private include-path convention as @c sync.h / @c thread.h — so the
 * heavy OS headers (@c <dlfcn.h> / @c <windows.h>) stay out of any public
 * header.
 *
 * The handle is an opaque pointer that wraps the raw OS handle by a cast (no
 * allocation); a NULL handle signals failure. @ref velo_dynlib_error returns a
 * human-readable string for the most recent failure on the calling thread.
 */
#ifndef VELO_CORE_DYNLIB_H
#define VELO_CORE_DYNLIB_H

/** @brief Opaque dynamic-library handle (the raw OS handle cast to a pointer).
 */
typedef struct velo_dynlib *velo_dynlib_t;

/**
 * @brief Open a shared object / DLL.
 *
 * On macOS a `.so` name that does not open is tried as `.dylib`, and a bare
 * leafname dyld does not find is opened from the first of Homebrew's libdirs
 * (/opt/homebrew/lib, then /usr/local/lib) that has the file; after a failure
 * @ref velo_dynlib_error is that copy's error, or dyld's when none has it.
 * @param path Filesystem path to the library.
 * @return A handle, or NULL on failure (see @ref velo_dynlib_error).
 */
velo_dynlib_t velo_dynlib_open(const char *path);

/**
 * @brief Platform filenames for a LOGICAL system-library alias.
 *
 * A system library has no portable filename, so this maps a bare alias — the
 * name a linker flag uses (@c -lm) — onto the spellings a platform actually
 * ships. The aliases are exactly @c "m" (the math library), @c "c" (the C
 * runtime), @c "sqlite3" (SQLite, which the `sqlite3` standard module
 * binds), @c "girepository-1.0" (libgirepository, the
 * GObject-introspection binder's bootstrap; versioned
 * because the alias name IS the -l flag and girepository-2.0 is a
 * different API), @c "glib-2.0" (GLib itself — GI 7a's mainloop and
 * every generated GI module reach it directly) and @c "pq" (libpq, the
 * `pq` standard module). Anything else is a PATH.
 *
 * The list is ordered and NULL-terminated: open each in turn and take the
 * first that succeeds. More than one entry exists because a single platform
 * has several spellings — on glibc @c libm.so is a linker script @c dlopen
 * rejects and only @c libm.so.6 opens, while the unversioned name is what
 * other libcs accept.
 *
 * This maps names only; it opens nothing and decides nothing about a caller
 * whose string is not an alias. Deciding that a non-alias is a path (and
 * reporting a failure across candidates) is the caller's policy — see
 * extern_ffi.c, which resolves a velo @c \@extern[lib="..."] binding through
 * here. The plugin loader does not: it is paths-only.
 *
 * @param spec Candidate alias name.
 * @return A NULL-terminated array of filenames, or NULL if @p spec is not an
 *         alias. Statically allocated — valid for the process lifetime.
 */
const char *const *velo_dynlib_lib_candidates(const char *spec);

/**
 * @brief Candidate INCLUDE directories for a known lib alias whose
 * header is off the default search path, or NULL when the alias's
 * headers need no include flag (m/c/sqlite3 — or the name is no
 * alias).
 *
 * The include sibling of the candidate table above, for the same
 * reason: there is no one portable dirname to write ("pq"'s
 * libpq-fe.h is under /usr/include/postgresql on Debian and
 * /usr/local/include on the BSDs). The CALLER probes which candidate
 * actually exists on the box (`velo --include-flags` stats them) —
 * this table only knows the spellings, exactly as the dlopen table
 * only knows filenames. Keep it in step with the dlopen table: a library
 * missing here is a missing -I.
 */
const char *const *velo_dynlib_include_candidates(const char *spec);

/**
 * @brief Candidate LINK directories for a known lib alias whose library is
 * off the LINKER's default search path, or NULL (every other alias).
 *
 * The `-L` sibling of the include table above: the CUDA
 * toolkit's `libnvrtc.so` sits in `/usr/local/cuda/lib64`, which the loader
 * finds (ld.so.conf.d) but `ld` does not, so `-lnvrtc` alone fails to link;
 * on macOS Homebrew's GLib and GI sit in `/opt/homebrew/lib`, which Apple's
 * `ld` does not search. The CALLER probes `<dir>/lib<alias>.so` and `.dylib`
 * (`velo --link-libs`), so a wrong-for-this-box entry costs a stat, never a
 * flag. POSIX only.
 */
const char *const *velo_dynlib_libdir_candidates(const char *spec);

/**
 * @brief The MSVC import-library basename for a library a link line names
 * (`-l<name>` in the GNU dialect), or NULL when MSVC links it implicitly.
 *
 * The import-lib column of the alias table: an MSVC link names `<base>.lib`,
 * and the base is neither the alias nor the DLL's stem in general (`pq` is
 * vcpkg's `libpq.lib`, `cuda` is the toolkit's `cuda.lib` for `nvcuda.dll`).
 * `m` and `c` are the Universal CRT, which every MSVC program links. A name
 * with no row of its own is its own base (`sqlite3`, `ws2_32`). Names only,
 * like the tables above; `velo --link-libs` on an MSVC-built velo is the
 * reader.
 */
const char *velo_dynlib_import_lib(const char *name);

/**
 * @brief One COMPANION include directory a library needs ALONGSIDE the
 * one that holds the declaration's own header.
 *
 * One @c -isystem per alias is not always enough: GLib's @c <glib.h> lives
 * under a fixed prefix while the generated @c glibconfig.h it includes
 * lives in an ARCH-specific libdir (@c /usr/lib/<triplet>/glib-2.0/
 * include on Debian multiarch, @c /usr/lib64/... on Fedora). Neither
 * dir can stand in for the other, so the alias needs both flags.
 *
 * A group is a @ref marker header plus its own ordered candidate list,
 * probed exactly like the primary table: the caller stats
 * <dir>/<marker> and prints the first dir that HAS it, so a
 * wrong-arch candidate costs a stat rather than a confidently wrong
 * @c -isystem. That is what lets the list carry every distro spelling.
 */
typedef struct {
    /** Header that must exist in a candidate for it to be printed. */
    const char *marker;
    /** NULL-terminated candidate directories, best spelling first. */
    const char *const *dirs;
} velo_dynlib_include_companion_t;

/**
 * @brief Companion include groups for an alias, or NULL when it needs
 * only the one directory @ref velo_dynlib_include_candidates names.
 *
 * @param spec Candidate alias name.
 * @return A @c marker==NULL-terminated array, or NULL. Statically
 *         allocated — valid for the process lifetime. GIR5.
 */
const velo_dynlib_include_companion_t *
velo_dynlib_include_companions(const char *spec);

/**
 * @brief The library @p name if this process has ALREADY loaded it, else
 *        NULL; never loads one, and a miss leaves no error pending.
 *
 * The handle holds a reference of its own: close it like any other.
 *
 * @param name A library filename; NULL opens nothing (unlike
 *             @ref velo_dynlib_open, where it is the host image).
 */
velo_dynlib_t velo_dynlib_open_loaded(const char *name);

/**
 * @brief The first of @p candidates this process has already loaded, else
 *        NULL (see @ref velo_dynlib_open_loaded).
 *
 * The pass a caller of @ref velo_dynlib_lib_candidates makes BEFORE it loads
 * anything: a program that linked one copy of a library must get that copy,
 * not a second one a candidate earlier in the list happens to find (two
 * SQLites in one process, each handed the other's objects).
 *
 * @param candidates A NULL-terminated list, or NULL.
 */
velo_dynlib_t velo_dynlib_open_first_loaded(const char *const *candidates);

/**
 * @brief Resolve a symbol in an opened library.
 * @param lib  Handle from @ref velo_dynlib_open.
 * @param name Symbol name.
 * @return The symbol address, or NULL if absent.
 */
void *velo_dynlib_symbol(velo_dynlib_t lib, const char *name);

/**
 * @brief Close a handle. NULL-safe.
 */
void velo_dynlib_close(velo_dynlib_t lib);

/**
 * @brief Human-readable string for the most recent failure on this thread.
 * @return The message, or NULL if none. Valid only until the next dynlib call
 *         on the same thread.
 */
const char *velo_dynlib_error(void);

#endif /* VELO_CORE_DYNLIB_H */
