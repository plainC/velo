/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file set_bulk.c
 * @brief The Set algebra name table (velo/lang/set_bulk.h).
 */

#include "velo/lang/set_bulk.h"

#include <stddef.h>
#include <string.h>

#include "velo/lang/cgkeyed_bulk.h"

static const struct {
    const char *name;
    velo_lang_set_bulk_form_t form;
    int op;
    bool method;
} g_set_bulk[] = {
    {"union", VELO_LANG_SET_BULK_NEW, VELO_CGKEYED_BULK_UNION, true},
    {"intersection", VELO_LANG_SET_BULK_NEW, VELO_CGKEYED_BULK_INTERSECT, true},
    {"difference", VELO_LANG_SET_BULK_NEW, VELO_CGKEYED_BULK_DIFF, true},
    {"symmetric_difference", VELO_LANG_SET_BULK_NEW, VELO_CGKEYED_BULK_SYMDIFF,
     true},
    {"update", VELO_LANG_SET_BULK_UPDATE, VELO_CGKEYED_BULK_UNION, true},
    {"intersection_update", VELO_LANG_SET_BULK_UPDATE,
     VELO_CGKEYED_BULK_INTERSECT, false},
    {"difference_update", VELO_LANG_SET_BULK_UPDATE, VELO_CGKEYED_BULK_DIFF,
     false},
    {"symmetric_difference_update", VELO_LANG_SET_BULK_UPDATE,
     VELO_CGKEYED_BULK_SYMDIFF, false},
    {"issubset", VELO_LANG_SET_BULK_TEST, VELO_CGKEYED_BULK_SUBSET, true},
    {"issuperset", VELO_LANG_SET_BULK_TEST, VELO_CGKEYED_BULK_SUPERSET, true},
    {"isdisjoint", VELO_LANG_SET_BULK_TEST, VELO_CGKEYED_BULK_DISJOINT, true},
};

static size_t
set_bulk_find(const char *name, uint32_t len)
{
    for (size_t i = 0; i < sizeof g_set_bulk / sizeof g_set_bulk[0]; i++) {
        if (strlen(g_set_bulk[i].name) == len &&
            memcmp(g_set_bulk[i].name, name, len) == 0) {
            return i;
        }
    }
    return SIZE_MAX;
}

velo_lang_set_bulk_form_t
velo_lang_set_bulk_of(const char *name, uint32_t len, int *op)
{
    size_t i = name != NULL ? set_bulk_find(name, len) : SIZE_MAX;
    if (i == SIZE_MAX) {
        return VELO_LANG_SET_BULK_NONE;
    }
    if (op != NULL) {
        *op = g_set_bulk[i].op;
    }
    return g_set_bulk[i].form;
}

bool
velo_lang_set_bulk_is_method(const char *name, uint32_t len)
{
    size_t i = name != NULL ? set_bulk_find(name, len) : SIZE_MAX;
    return i != SIZE_MAX && g_set_bulk[i].method;
}

bool
velo_lang_set_bulk_dict_ok(const char *name, uint32_t len)
{
    int op = 0;
    velo_lang_set_bulk_form_t form = velo_lang_set_bulk_of(name, len, &op);
    return op == VELO_CGKEYED_BULK_UNION && (form == VELO_LANG_SET_BULK_NEW ||
                                             form == VELO_LANG_SET_BULK_UPDATE);
}

const char *
velo_lang_set_bulk_name_of(velo_token_kind_t binop, bool in_place)
{
    switch (binop) {
    case VELO_TOK_PIPE:
        return in_place ? "update" : "union";
    case VELO_TOK_AMP:
        return in_place ? "intersection_update" : "intersection";
    case VELO_TOK_MINUS:
        return in_place ? "difference_update" : "difference";
    case VELO_TOK_CARET:
        return in_place ? "symmetric_difference_update"
                        : "symmetric_difference";
    default:
        return NULL;
    }
}
