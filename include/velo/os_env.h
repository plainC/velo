/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file os_env.h
 * @brief Process arguments and environment for the `sys` stdlib module.
 *
 * The host side of `sys.velo`: three primitives the module binds through a
 * builtin-registry `@native` rows (`velo/lang/syslang.h` adapts the str spans),
 * plus one setter the driver calls at startup.
 *
 * The program's arguments are NOT the interpreter's argv: `velo prog.velo a b`
 * and the compiled `./prog a b` must both see `["a", "b"]`, so the caller
 * passes only the program's own args (the driver drops the interpreter+script
 * on the VM path and argv[0] on the native path). Until a driver calls
 * `velo_os_set_args`, the argument list reads empty — a program that never runs
 * through such a driver (a bench harness, an unrelated test) sees zero args
 * rather than garbage.
 *
 * The module's `str` results are copied into velo's pool, so
 * `velo_os_getenv`/`velo_os_argv` NEVER return NULL: an unset variable or an
 * out-of-range index is the empty string, matching the module's documented ""
 * contract.
 *
 * `velo_os_args_line` is the same recording read a SECOND way — as one line
 * rather than a list — because that is the shape an entry task's `args`
 * parameter takes (EMB5). It is derived from the very same @c argv
 * the list is, so the two can never disagree about what the program was run
 * with.
 */
#ifndef VELO_OS_ENV_H
#define VELO_OS_ENV_H

#include <stdint.h>

/**
 * @brief Record the program's own arguments for `velo_os_argc`/`velo_os_argv`.
 *
 * Borrows @p argv (not copied); it must outlive every `args()` call, which the
 * process's real argv always does. Call once, before the program runs.
 *
 * Also computes @ref velo_os_args_line's joined form here and now, rather than
 * on first read: this is the one call that is already required to happen before
 * any task runs, so building the line here keeps every later read a pure load —
 * no lazy write to race a second scheduler, and no failure path at the point of
 * use. A failed allocation degrades the line to "" and leaves the LIST intact,
 * so the loss is confined to the one derived form.
 *
 * @param argc number of program arguments (0 is valid).
 * @param argv the arguments; may be NULL when @p argc is 0.
 */
void velo_os_set_args(int argc, char **argv);

/** @brief The number of program arguments recorded by `velo_os_set_args`. */
int64_t velo_os_argc(void);

/**
 * @brief The @p i-th program argument, or "" if @p i is out of range.
 *
 * Never NULL — a velo `str` has no null; out-of-range is "".
 */
const char *velo_os_argv(int64_t i);

/**
 * @brief The program's arguments JOINED into one line, for `main(args: str)`.
 *
 * The entry task's optional parameter is "the caller's argument line", and for
 * a program run from a shell the caller is the command line: `velo prog.velo a
 * b` and the compiled `./prog a b` both give @c "a b" — the same arguments
 * @ref velo_os_argv reports, rendered as one string.
 *
 * THE JOIN RULE, exactly: the recorded arguments in order, **one U+0020 space
 * between adjacent words**, nothing before the first and nothing after the
 * last; @c "" when there are none. An argument that is itself empty
 * contributes an empty word, so `prog "" x` is @c " x".
 *
 * IT IS A JOIN, NOT THE ORIGINAL SHELL LINE, and the difference is not
 * recoverable. The shell already split, unquoted and expanded the line before
 * `exec`, so the process never saw it: `prog a  b` (unquoted, two spaces) and
 * `prog "a b"` arrive as DIFFERENT argv — two words against one — and both
 * join back to the same @c "a b". The information that separated them is gone
 * before this function can look. (Quoting does not always erase a run:
 * @c "prog 'a  b'" is one word containing two spaces and joins to @c "a  b".
 * The rule is simply that the join reports WORDS, and whatever the shell did
 * to produce them is not recoverable from here.) **Do not expect
 * round-tripping** — a program that must see the untouched text of its
 * arguments has to be given it by a caller that still has it, which is exactly
 * what a MODULE command does (see `velo_module_make`'s @c args, which is the
 * shell's line verbatim rather than a join).
 *
 * Never NULL, and never fails: computed by @ref velo_os_set_args from the argv
 * it is handed, and "" until a driver calls it (matching the empty argument
 * list @ref velo_os_argc reports in the same situation). The returned bytes are
 * owned here and stay valid until the next @ref velo_os_set_args.
 */
const char *velo_os_args_line(void);

/**
 * @brief The value of environment variable @p name, or "" if unset.
 *
 * A thin wrapper over libc `getenv` that maps its NULL (unset) to "" for a velo
 * `str`. @p name must be NUL-terminated (`velo/lang/syslang.h` copies a `str`
 * span to one).
 */
const char *velo_os_getenv(const char *name);

/**
 * @brief Can library @p spec be opened in this process right now (1) or not
 *        (0)? The `sys.has_library` probe.
 *
 * @p spec is read the way an `@extern`'s `lib=` is: one of the logical aliases
 * (`"m"`, `"sqlite3"`, `"cuda"`, ... -- each tried against its platform
 * candidates) or a path. A successful open is closed again, so the answer
 * costs one dlopen/dlclose pair (the library's constructors do run). This is
 * what lets a program that binds an OPTIONAL library -- libcuda on a box with
 * no NVIDIA driver, under wine, on MSVC -- skip cleanly instead of failing at
 * its first `@extern` call, which is an uncatchable runtime error. NULL or ""
 * answers 0.
 */
int velo_os_has_library(const char *spec);

/**
 * @brief How many descriptors this process may hold open: the soft
 *        `RLIMIT_NOFILE` on POSIX, INT64_MAX when unlimited and on Windows
 *        (no per-process cap on sockets or CRT descriptors); -1 if it cannot
 *        be read.
 *        The `os.fd_limit` probe, and the base of `http.serve`'s default
 *        `max_open`.
 */
int64_t velo_os_fd_limit(void);

#endif /* VELO_OS_ENV_H */
