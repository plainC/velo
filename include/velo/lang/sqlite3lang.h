/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sqlite3lang.h
 * @brief The `sqlite3` stdlib module's C glue: the calls `@extern` cannot
 *        bind directly.
 *
 * `sqlite3_bind_text` takes a destructor, a FUNCTION pointer, which no
 * `@extern` boundary type carries. This glue passes `SQLITE_TRANSIENT`, so
 * SQLite copies the text before the call returns and a velo `str` needs no
 * lifetime beyond the call. Both backends call it: the VM through `@extern`
 * with no `lib=` (the symbol lives in the velo executable), emitted C as a
 * direct call into `libvelo_lang_rt.a`.
 *
 * velo never links SQLite. The glue finds `sqlite3_bind_text` at run time:
 * in the running image first (a program linked with `-lsqlite3`), then in the
 * `sqlite3` alias's libraries (@ref velo_dynlib_lib_candidates), the ones the
 * VM's `@extern[lib="sqlite3"]` calls opened. So it finds only an exported
 * symbol or a library the alias names: on Windows, where an executable's
 * imports are not visible that way, and for a SQLite linked statically
 * without `-rdynamic`, it answers @ref VELO_SQLITE3_UNAVAILABLE.
 */
#ifndef VELO_LANG_SQLITE3LANG_H
#define VELO_LANG_SQLITE3LANG_H

#include <stdint.h>

/** @brief The result code when SQLite cannot be found (`SQLITE_ERROR`). */
#define VELO_SQLITE3_UNAVAILABLE 1

/**
 * @brief `sqlite3_bind_text(stmt, index, text, -1, SQLITE_TRANSIENT)`.
 *
 * @param stmt  A `sqlite3_stmt *`, passed as an opaque pointer.
 * @param index The parameter's 1-based index.
 * @param text  NUL-terminated UTF-8; SQLite copies it, up to the first NUL.
 * @return SQLite's result code (0 = `SQLITE_OK`), or
 *         @ref VELO_SQLITE3_UNAVAILABLE when no SQLite library is found.
 */
int32_t velo_sqlite3_bind_text(void *stmt, int32_t index, const char *text);

#endif /* VELO_LANG_SQLITE3LANG_H */
