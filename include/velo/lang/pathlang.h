/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file pathlang.h
 * @brief The platform seam the `path` stdlib module needs, and nothing else.
 *
 * ONE PREDICATE, deliberately. Everything a path library does lexically —
 * joining, splitting, `.`/`..` normalization, stem and suffix — is written in
 * velo over `str`, where it is readable and testable without a fixture. The
 * only thing velo cannot know for itself is WHICH PLATFORM'S RULES to apply,
 * so that is the only thing that comes from C.
 *
 * AND IT MUST COME FROM C RATHER THAN FROM A velo-LEVEL `@if`, for the reason
 * `velo/bitops.h` records at length: the C backend's output is compiled LATER,
 * by the user's compiler, possibly for a different target than the one that
 * built velo. A compile-time answer decided in the front end would bake the
 * BUILDING machine's platform into a program meant to run elsewhere. Here the
 * `#if` is evaluated when the emitted C is compiled, which is when the target
 * is finally known.
 *
 * Note this is a TARGET question, not a runtime one: a program compiled for
 * Windows uses Windows path rules, and there is no case where a single binary
 * must serve both. That is why it is a `#if` and not a runtime probe.
 */
#ifndef VELO_LANG_PATHLANG_H
#define VELO_LANG_PATHLANG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: dir_name's arena argument */
#include "velo/file.h"

/**
 * @brief True when paths follow Windows rules: `\` as the separator (with `/`
 *        also accepted), drive letters, and case-insensitive comparison.
 */
static inline bool
velo_pathlang_is_windows(void)
{
#if defined(_WIN32)
    return true;
#else
    return false;
#endif
}

/* ---- the filesystem queries --------------------
 *
 * DECLARED HERE, DEFINED IN pathlang.c, unlike the predicate above. Each makes
 * a syscall and needs a path-sized buffer, so inlining buys nothing measurable
 * and would put a 4 KB frame at every call site — an expression like
 * `exists(p) and is_file(p)` stacks several at -O0. That is policy 14's line:
 * a header `static inline` is for something ultra-short and hot.
 *
 * TWO REPRESENTATIONS, ONE CORE. A `str` differs by backend: the VM holds a
 * `struct velo_lang_string *`, the emitted C passes a `velo_cgstr *` (measured
 * — a `@native` call lowers to `f(velo_cgstr_lit(arena, "abc", 3))`). One
 * symbol cannot take both, so the registry row's `cname` names the cgstr form
 * below, the VM's `fn` unwraps its own and calls velo_pathlang_stat directly,
 * and both end in the same C. `velo_cgstr` is only ever a POINTER here, so a
 * forward declaration suffices — including cgobj.h would drag the whole
 * arena-backed codegen runtime into native.c, which is VM-side and calls none
 * of it. */
struct velo_cgstr;

/** @brief Fill @p out for the path in @p len bytes at @p bytes. Neither string
 *  form is NUL-terminated and `stat` needs one, so this copies into a bounded
 *  buffer; a path too long to fit reports "does not exist", the same answer the
 *  filesystem gives an over-long name. An embedded NUL truncates, exactly as at
 *  any other C filesystem boundary. */
void velo_pathlang_stat(const char *bytes, size_t len, velo_file_info_t *out);

/** @brief Does the path exist? (The `velo_cgstr` form the C backend calls.) */
bool velo_pathlang_exists(struct velo_cgstr *p);

/** @brief Is it a regular file? False for a directory and for a missing path.
 */
bool velo_pathlang_is_file(struct velo_cgstr *p);

/** @brief Is it a directory? */
bool velo_pathlang_is_dir(struct velo_cgstr *p);

/** @brief A regular file's size in bytes, or the NEGATED IoError code that
 *  says why there is none: VELO_ERROR_FILE_NOT_FOUND (also a path the
 *  --file-root sandbox refuses, which @ref velo_file_stat_rooted answers as
 *  absent), VELO_ERROR_FILE_IS_DIR for a directory, VELO_ERROR_FILE_OPEN for
 *  anything else that is not a regular file. One `stat`. */
int64_t velo_pathlang_size(struct velo_cgstr *p);

/** @brief The bytes+len core of @ref velo_pathlang_size, the one the VM's
 *  row calls; the same return contract. */
int64_t velo_pathlang_size_bytes(const char *bytes, size_t len);

/** @brief Is the path itself a symbolic link? Never follows it, so a link to
 *  a regular file is a link here and a file to `is_file`. */
bool velo_pathlang_is_symlink(struct velo_cgstr *p);

/** @brief The bytes-and-length core of @ref velo_pathlang_is_symlink, the one
 *  both backends reach (the VM's row unwraps its own string to call it). */
bool velo_pathlang_is_symlink_bytes(const char *bytes, size_t len);

/* ---- directory listing -------------------------
 *
 * A LATCH AND THREE COLUMNS, the `debug` module's `tasks_*`/`array_*` cursor
 * idiom (docs/lang/naming.md), not a `List[str]` return: a `@native` row
 * cannot hand back an array of anything, so `dir_request(path)` walks the
 * directory ONCE via @ref velo_file_readdir_rooted and latches what it found;
 * `dir_name`/`dir_is_dir` then read the latch by index. UNLIKE `tasks_*`,
 * this walk is dynamically sized inside @ref velo_file_readdir_rooted (a
 * directory has no scheduler-report-style fixed ceiling) but the LATCH
 * itself is a FIXED per-thread buffer, same as `tasks_*`'s: the dynamic
 * listing is copied in and immediately freed inside `dir_request` itself, so
 * nothing heap-allocated is ever held ACROSS calls — the reason `tasks_*`'s
 * own header gives for a fixed array over a lazily-allocated one (no
 * portable thread-local destructor; an allocation surviving to thread exit
 * is a real leak, not a stale one) applies here even though the source walk
 * is not itself capacity-bounded. A directory with more entries than the
 * latch holds is TRUNCATED, never overflowed — `dir_truncated()` reports how
 * many more, the same "a count, never a silent drop" contract `tasks_*`
 * documents for its own truncation. */

/** @brief Request `path`'s listing into this thread's latch (freeing
 *  whatever it held before). Returns the number of entries latched (0 for an
 *  empty directory — a normal answer), or the NEGATED code of the failure:
 *  VELO_ERROR_FILE_NOT_FOUND (an over-long path too, as for the stat
 *  family), VELO_ERROR_FILE_NOT_DIR, VELO_ERROR_FILE_DENIED (refused by the
 *  --file-root sandbox: an absolute path, or one that resolves outside an
 *  active root), or any other code velo_file_readdir_rooted answers
 *  (PERMISSION, READ, SIMULATED, and VELO_ERROR_OUT_OF_MEMORY, the one below
 *  the IoError range, which the language wrapper faults on). A negative
 *  return EMPTIES THE LATCH, exactly as `tasks_request`'s does, so a stale
 *  successful listing is never read as the current one. (The `velo_cgstr`
 *  form the C backend calls; the VM's bytes+len sibling is
 *  `velo_pathlang_dir_scan`.) */
int64_t velo_pathlang_dir_request(struct velo_cgstr *p);

/** @brief The bytes+len core `velo_pathlang_dir_request` wraps around a
 *  `velo_cgstr`, and the one the VM's native wrapper calls directly (it
 *  already has raw bytes+len, with no `velo_cgstr` to build). See
 *  @ref velo_pathlang_dir_request for the return contract. */
int64_t velo_pathlang_dir_scan(const char *bytes, size_t len);

/** @brief Entries the last `dir_request()` could NOT fit in the latch, over
 *  what it returned. 0 unless a request was truncated. */
int64_t velo_pathlang_dir_truncated(void);

/** @brief Row `i`'s bare entry name (never a full path), or "" out of range
 *  or with nothing latched. The C backend's cname — mints a fresh
 *  `velo_cgstr` in @p velo__arena, mirroring `debug.frame_name`'s two-symbol
 *  str-return shape; the VM's sibling is @ref velo_pathlang_dir_name_bytes.
 */
struct velo_cgstr *velo_pathlang_dir_name(velo_arena_t *velo__arena,
                                          int64_t index);

/** @brief The VM's arm of @ref velo_pathlang_dir_name: the borrowed name
 *  bytes and their length, which the caller copies into its own string
 *  pool. NULL (and @p len 0) where the row answers "". @p len must not be
 *  NULL. */
const char *velo_pathlang_dir_name_bytes(int64_t index, size_t *len);

/** @brief Row `i`'s type marker: was the ENTRY ITSELF (never a symlink
 *  target — see @ref velo_file_readdir_rooted's doc comment) a directory?
 *  False out of range or with nothing latched. */
bool velo_pathlang_dir_is_dir(int64_t index);

/* ---- the session cwd ---------------------------
 *
 * The working directory `cd`, `pwd` and a bare `ls` agree on IS the current
 * session's (velo/session.h): `cd` moves the session the running task is
 * under, so a relative open, a directory listing and a child started under
 * that session all resolve against it; the process cwd is never changed.
 * A shell's tasks all run under one session, so its `cd` moves every stage,
 * job, redirect and program of it alike.
 *
 * `cd` keeps two rules of its own over `os.chdir`: under --file-root a `..`
 * above the root stops at the root (DEC-80-6: a root has no parent) rather
 * than refusing, and every refusal but an absolute argument under a root
 * and a non-directory reads as "does not resolve", so an escape attempt is
 * not told apart from a typo. */

/** @brief The session cwd as the file functions take it: always ".", which
 *  they resolve against the current session. What a bare `ls` passes to
 *  `dir_request` (the C backend's cname; mints a velo_cgstr in
 *  @p velo__arena, `dir_name`'s two-symbol shape). */
struct velo_cgstr *velo_pathlang_cwd_get(velo_arena_t *velo__arena);

/** @brief The VM's borrowed-bytes sibling of @ref velo_pathlang_cwd_get: a
 *  static ".". */
const char *velo_pathlang_cwd_get_bytes(size_t *len);

/** @brief `cd`'s whole implementation: moves the current session's cwd to
 *  @p p, resolved against it (see the section note for the root's rules).
 *  An empty @p p puts the session back on the process cwd, or the root
 *  under one (a bare `cd`).
 *
 *  @return 0 (moved); -1 (an absolute @p p refused, root active only);
 *          -2 (@p p does not resolve to a directory the session may enter,
 *          which is also what an escape attempt reads as); -3 (it exists
 *          but is not a directory); -4 (the OS refused to search it, no
 *          root active). (The C backend's cname;
 *          @ref velo_pathlang_cwd_set_bytes is the VM's sibling and the core
 *          both share.) */
int64_t velo_pathlang_cwd_set(struct velo_cgstr *p);

/** @brief The bytes+len core @ref velo_pathlang_cwd_set wraps around a
 *  velo_cgstr, and the one the VM's native wrapper calls directly. See
 *  @ref velo_pathlang_cwd_set for the return contract. */
int64_t velo_pathlang_cwd_set_bytes(const char *bytes, size_t len);

/** @brief `pwd`'s whole implementation: the session cwd, PRESENTED —
 *  chroot-style ("/" for the root, "/sub" for a subdirectory) when
 *  --file-root is active, or the absolute path otherwise, as
 *  @ref velo_session_getcwd spells it. (The C backend's cname;
 *  @ref velo_pathlang_cwd_display_bytes is the VM's sibling.) */
struct velo_cgstr *velo_pathlang_cwd_display(velo_arena_t *velo__arena);

/** @brief The VM's borrowed-bytes sibling of @ref velo_pathlang_cwd_display.
 *  The pointer is into a per-thread buffer, valid until this thread's next
 *  call: copy the bytes out at once, never hold it across a yield. */
const char *velo_pathlang_cwd_display_bytes(size_t *len);

/* ---- home() and absolute()'s working directory ---- */

/** @brief home()'s text into @p buf (@p cap bytes): `HOME`, else the
 *  account's entry (POSIX); `USERPROFILE`, else `HOMEDRIVE` and `HOMEPATH`
 *  (Windows), read from the current session's environment. Its length, 0
 *  (and "") when none is known or it does not fit. */
size_t velo_pathlang_home_text(char *buf, size_t cap);

/** @brief `path._home()`: velo_pathlang_home_text's answer. */
struct velo_cgstr *velo_pathlang_home(velo_arena_t *velo__arena);

/** @brief `path._session_cwd()`: the current session's working directory
 *  as velo_session_getcwd spells it (os.getcwd's text), "" out of memory. */
struct velo_cgstr *velo_pathlang_session_cwd(velo_arena_t *velo__arena);

#endif /* VELO_LANG_PATHLANG_H */
