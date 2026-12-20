/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file stdlib.c
 * @brief Lookup over the embedded standard-library modules (see stdlib.h).
 *
 * The table rows come from velo_stdlib_modules.inc, generated at build time
 * from the .velo modules in src/velo/lang/stdlib/ — the sources stay real velo
 * files rather than escaped C literals. Only the DATA is generated; the lookup
 * is here.
 */
#include "velo/lang/stdlib.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

typedef struct {
    const char *name;
    const char *src;
} stdlib_module_t;

/* Each module's source is a byte ARRAY, not a string literal — ISO C99 only
 * guarantees 4095 characters in a string literal (after concatenation), which a
 * standard-library module outgrows, while an object is guaranteed 65535. So the
 * .inc is read TWICE, the usual X-macro two-pass: once at file scope to define
 * the arrays (an initializer cannot define them), once inside g_modules to name
 * them. The arrays are `unsigned char` (velo source is UTF-8; a 0xe2 does not
 * fit a signed char), so the row casts back to the `const char *` the lookup
 * hands out. See cmake/embed_velo.cmake. */
#define VELO_STDLIB_DEFINE_SOURCES
#define VELO_STDLIB_MODULE(name, src) /* pass 1 emits only the arrays */
#include "velo_stdlib_modules.inc"
#undef VELO_STDLIB_MODULE
#undef VELO_STDLIB_DEFINE_SOURCES

/* The trailing sentinel keeps the array non-empty: were every module deleted,
 * the generated .inc would expand to nothing and `{}` is an ISO C constraint
 * violation — an inscrutable error a long way from its cause. The lookup skips
 * it via its NULL name. */
static const stdlib_module_t g_modules[] = {
#define VELO_STDLIB_MODULE(name, src) {name, (const char *)(src)},
#include "velo_stdlib_modules.inc"
#undef VELO_STDLIB_MODULE
    {NULL, NULL},
};

#define VELO_STDLIB_COUNT (sizeof(g_modules) / sizeof(g_modules[0]))

const char *
velo_lang_stdlib_name(size_t i)
{
    return i < VELO_STDLIB_COUNT ? g_modules[i].name : NULL;
}

const char *
velo_lang_stdlib_source(const char *name, size_t len)
{
    if (name == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < VELO_STDLIB_COUNT; i++) {
        if (g_modules[i].name != NULL && strlen(g_modules[i].name) == len &&
            memcmp(g_modules[i].name, name, len) == 0) {
            return g_modules[i].src;
        }
    }
    return NULL;
}

bool
velo_lang_stdlib_is_package(const char *name, size_t len)
{
    if (name == NULL || len == 0) {
        return false;
    }
    for (size_t i = 0; i < VELO_STDLIB_COUNT; i++) {
        const char *m = g_modules[i].name;
        if (m != NULL && strlen(m) > len && memcmp(m, name, len) == 0 &&
            m[len] == '.') {
            return true;
        }
    }
    return false;
}
