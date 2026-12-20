/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file builtin_names.c
 * @brief velo_lang_is_builtin_name: the single builtin-name table.
 */

#include "velo/lang/builtin_names.h"

#include <string.h>

#include "velo/lang/native.h"

/* Builtins resolved by NAME in the checker / a desugar with no registry row,
 * each with its capability class (VELO_NAT_USES_*: a handle operation, `read`
 * or `write`, carries both handle classes and the `uses` fact narrows it by
 * the argument's type). A name with a bare registry row has no entry here:
 * the row carries its class (the gate refuses a shadowed entry). */
typedef struct {
    const char *name;
    unsigned uses;
} builtin_row_t;

static const builtin_row_t g_checker_builtins[] = {
    {"Array", VELO_NAT_USES_NONE},
    {"Chan", VELO_NAT_USES_NONE},
    {"Tensor", VELO_NAT_USES_NONE},
    {"accept", VELO_NAT_USES_NET},
    {"all", VELO_NAT_USES_NONE},
    {"any", VELO_NAT_USES_NONE},
    {"ask", VELO_NAT_USES_NONE},
    {"bin", VELO_NAT_USES_NONE},
    {"bytes", VELO_NAT_USES_NONE},
    {"chars", VELO_NAT_USES_NONE},
    {"connect", VELO_NAT_USES_NET},
    {"copy", VELO_NAT_USES_NONE},
    {"decode", VELO_NAT_USES_NONE},
    {"deepcopy", VELO_NAT_USES_NONE},
    {"divmod", VELO_NAT_USES_NONE},
    {"encode", VELO_NAT_USES_NONE},
    {"get", VELO_NAT_USES_NONE},
    {"hex", VELO_NAT_USES_NONE},
    {"input", VELO_NAT_USES_NONE},
    {"items", VELO_NAT_USES_NONE},
    {"keys", VELO_NAT_USES_NONE},
    {"lines", VELO_NAT_USES_FS | VELO_NAT_USES_NET},
    {VELO_NAT_LIST_CONCAT, VELO_NAT_USES_NONE},
    {VELO_NAT_LIST_REPEAT, VELO_NAT_USES_NONE},
    {VELO_NAT_LIST_REPEAT_LEFT, VELO_NAT_USES_NONE},
    {VELO_NAT_SERVED_GET, VELO_NAT_USES_NONE},
    {VELO_NAT_SERVED_GET_OR, VELO_NAT_USES_NONE},
    {VELO_NAT_SERVED_HAS, VELO_NAT_USES_NONE},
    {VELO_NAT_SERVED_LEN, VELO_NAT_USES_NONE},
    {VELO_NAT_SERVED_SET, VELO_NAT_USES_NONE},
    {VELO_NAT_SERVED_DEL, VELO_NAT_USES_NONE},
    {VELO_NAT_SERVED_UPDATE, VELO_NAT_USES_NONE},
    {"next", VELO_NAT_USES_NONE},
    {"oct", VELO_NAT_USES_NONE},
    {"partition", VELO_NAT_USES_NONE},
    {"pop", VELO_NAT_USES_NONE},
    {"popitem", VELO_NAT_USES_NONE},
    {"print", VELO_NAT_USES_NONE},
    {"range", VELO_NAT_USES_NONE},
    {"read", VELO_NAT_USES_FS | VELO_NAT_USES_NET},
    {"readline", VELO_NAT_USES_FS | VELO_NAT_USES_NET},
    {"recv", VELO_NAT_USES_NONE},
    {"reply", VELO_NAT_USES_NONE},
    {"rpartition", VELO_NAT_USES_NONE},
    {"rsplit", VELO_NAT_USES_NONE},
    {"served", VELO_NAT_USES_NONE},
    {"send", VELO_NAT_USES_NONE},
    {"set", VELO_NAT_USES_NONE},
    {"setdefault", VELO_NAT_USES_NONE},
    {"set_priority", VELO_NAT_USES_NONE},
    {"shared", VELO_NAT_USES_NONE},
    {"sock_read", VELO_NAT_USES_NET},
    {"sock_read_bytes", VELO_NAT_USES_NET},
    {"sock_recv", VELO_NAT_USES_NET},
    {"sorted", VELO_NAT_USES_NONE},
    {"split", VELO_NAT_USES_NONE},
    {"splitlines", VELO_NAT_USES_NONE},
    {"values", VELO_NAT_USES_NONE},
    {"write", VELO_NAT_USES_FS | VELO_NAT_USES_NET},
    {"zip", VELO_NAT_USES_NONE},
};

#define VELO_CHECKER_BUILTIN_COUNT                                             \
    (sizeof g_checker_builtins / sizeof *g_checker_builtins)

static const builtin_row_t *
checker_builtin(const char *name, size_t len)
{
    for (size_t i = 0; i < VELO_CHECKER_BUILTIN_COUNT; i++) {
        if (strlen(g_checker_builtins[i].name) == len &&
            memcmp(g_checker_builtins[i].name, name, len) == 0) {
            return &g_checker_builtins[i];
        }
    }
    return NULL;
}

bool
velo_lang_is_builtin_name(const char *name, size_t len)
{
    if (name == NULL || len == 0) {
        return false;
    }
    if (velo_lang_native_find(name, len) >= 0) {
        return true;
    }
    return checker_builtin(name, len) != NULL;
}

unsigned
velo_lang_builtin_uses(const char *name, size_t len)
{
    if (name == NULL || len == 0) {
        return 0;
    }
    int row = velo_lang_native_find(name, len);
    if (row >= 0) {
        return velo_lang_native_at(row)->uses;
    }
    const builtin_row_t *b = checker_builtin(name, len);
    return b != NULL ? b->uses : 0;
}

const char *
velo_lang_builtin_first_unclassified(void)
{
    for (int i = 0; velo_lang_native_at(i) != NULL; i++) {
        if (velo_lang_native_at(i)->uses == 0) {
            return velo_lang_native_at(i)->name;
        }
    }
    for (size_t i = 0; i < VELO_CHECKER_BUILTIN_COUNT; i++) {
        const char *n = g_checker_builtins[i].name;
        /* An entry a bare row shadows would carry a class nothing reads. */
        if (g_checker_builtins[i].uses == 0 ||
            velo_lang_native_find(n, strlen(n)) >= 0) {
            return n;
        }
    }
    return NULL;
}
