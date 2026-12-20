/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sqlite3lang.c
 * @brief The `sqlite3` module's C glue (see sqlite3lang.h).
 */

#include "velo/lang/sqlite3lang.h"

#include <stdatomic.h>
#include <stddef.h>
#include <string.h>

#include "velo/core/dynlib.h"

/* sqlite3.h's own types, restated so velo builds without SQLite's header. */
typedef void (*sqlite3lang_destructor_t)(void *);
typedef int (*sqlite3lang_bind_text_t)(void *, int, const char *, int,
                                       sqlite3lang_destructor_t);
_Static_assert(sizeof(sqlite3lang_bind_text_t) == sizeof(void *),
               "the resolved symbol is copied from a void *");

/* The resolved `sqlite3_bind_text`, as the object pointer dlsym gave; NULL
 * until the first call finds it. Racing resolvers store the same value. */
static _Atomic(void *) g_bind_text;

/* `sqlite3_bind_text` from the running image, else from the first `sqlite3`
 * alias candidate that opens. An opened library stays open: the symbol is
 * cached for the process. NULL when no SQLite is found. */
static void *
sqlite3lang_find(const char *name)
{
    void *sym = NULL;
    velo_dynlib_t self = velo_dynlib_open(NULL);
    if (self != NULL) {
        sym = velo_dynlib_symbol(self, name);
        velo_dynlib_close(self);
    }
    const char *const *candidates = velo_dynlib_lib_candidates("sqlite3");
    if (sym == NULL) {
        /* The copy the program already loaded (the one its statements came
         * from), before any other that a candidate would load. */
        velo_dynlib_t lib = velo_dynlib_open_first_loaded(candidates);
        sym = velo_dynlib_symbol(lib, name);
        if (sym == NULL) {
            velo_dynlib_close(lib);
        }
    }
    for (size_t i = 0; sym == NULL && candidates != NULL && candidates[i];
         i++) {
        velo_dynlib_t lib = velo_dynlib_open(candidates[i]);
        if (lib != NULL) {
            sym = velo_dynlib_symbol(lib, name);
            if (sym == NULL) {
                velo_dynlib_close(lib);
            }
        }
    }
    return sym;
}

int32_t
velo_sqlite3_bind_text(void *stmt, int32_t index, const char *text)
{
    void *sym = atomic_load_explicit(&g_bind_text, memory_order_acquire);
    if (sym == NULL) {
        sym = sqlite3lang_find("sqlite3_bind_text");
        if (sym == NULL) {
            return VELO_SQLITE3_UNAVAILABLE;
        }
        atomic_store_explicit(&g_bind_text, sym, memory_order_release);
    }
    /* dlsym's object pointer is really a function pointer: copy the bits,
     * the direct cast is not ISO C. */
    sqlite3lang_bind_text_t fn;
    memcpy((void *)&fn, (const void *)&sym, sizeof(fn));
    /* SQLITE_TRANSIENT, spelled as sqlite3.h spells it: SQLite copies. */
    return (int32_t)fn(stmt, (int)index, text, -1,
                       (sqlite3lang_destructor_t)-1);
}
