/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file escape_builtins.c
 * @brief The scoped-pool escape predicate's builtin whitelist: what each
 *        builtin or method name does to its arguments (escape.c reads it).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/escape_internal.h"
#include "velo/lang/native.h" /* the list operators' reserved callee names */

typedef struct builtin_row {
    const char *name;
    unsigned flags;
} builtin_row_t;

/* The CLOSED whitelist (DEC-SP-9 (a)). A name not listed is a builtin whose
 * effect on its arguments is unknown: it may park, may change a mutable
 * argument and may retain a fresh one. */
static const builtin_row_t g_builtins[] = {
    {"len", BI_READ},
    {"print", BI_READ},
    {"fault", BI_READ},
    {"exit", BI_READ},
    {"str", BI_READ},
    {"repr", BI_READ},
    {"format", BI_READ},
    {"int", BI_READ},
    {"float", BI_READ},
    {"bool", BI_READ},
    {"abs", BI_READ},
    {"min", BI_READ},
    {"max", BI_READ},
    {"sum", BI_READ},
    {"round", BI_READ},
    {"upper", BI_READ},
    {"lower", BI_READ},
    {"strip", BI_READ},
    {"lstrip", BI_READ},
    {"rstrip", BI_READ},
    {"find", BI_READ},
    {"contains", BI_READ},
    {"join", BI_READ},
    {"replace", BI_READ},
    {"startswith", BI_READ},
    {"endswith", BI_READ},
    {"isdigit", BI_READ},
    {"isalpha", BI_READ},
    {"isalnum", BI_READ},
    {"isspace", BI_READ},
    {"id", BI_READ},
    {VELO_LANG_NATIVE_IDENTITY, BI_READ},
    {"hash", BI_READ},
    {"ord", BI_READ},
    {"chr", BI_READ},
    {"char", BI_READ},
    {"chars", BI_READ},
    {"split", BI_READ},
    {"rsplit", BI_READ},
    {"splitlines", BI_READ},
    {"keys", BI_READ},
    {"values", BI_READ},
    {"items", BI_READ},
    {"get", BI_READ},
    {"index", BI_READ},
    {"rindex", BI_READ},
    {"rfind", BI_READ},
    {"count", BI_READ},
    {"removeprefix", BI_READ},
    {"removesuffix", BI_READ},
    {"title", BI_READ},
    {"capitalize", BI_READ},
    {"swapcase", BI_READ},
    {"islower", BI_READ},
    {"isupper", BI_READ},
    {"ljust", BI_READ},
    {"rjust", BI_READ},
    {"center", BI_READ},
    {"zfill", BI_READ},
    {"encode", BI_READ},
    {"bytes", BI_READ}, /* both forms copy the elements into a new value */
    {"decode", BI_READ},
    {"range", BI_READ},
    {"popcount", BI_READ},
    {"clz", BI_READ},
    {"ctz", BI_READ},
    {"ffs", BI_READ},
    {"parity", BI_READ},
    {"bit_reverse", BI_READ},
    {"bswap32", BI_READ},
    {"bswap64", BI_READ},
    {"rotl", BI_READ},
    {"rotr", BI_READ},
    {"recv", BI_READ},
    {"write", BI_READ}, /* the bytes are copied to the File's own buffer */
    /* A socket write hands the bytes to the kernel before it returns (a
     * timed one parks inside the call, never past it); a read answers a
     * fresh value. */
    {"sock_write", BI_READ},
    {"sock_write_bytes", BI_READ},
    {"sock_read", BI_READ},
    {"sock_read_bytes", BI_READ},
    /* Both read their receiver and run no user code: a dict or set copy
     * re-appends each entry with its cached hash (vm_cow.inc's shallow and
     * deep copies, the native dups), a struct copies its slots and runs no
     * invariant. Their results' classes are escape_ecls's. */
    {"copy", BI_READ | BI_NO_USER_CODE},
    {"deepcopy", BI_READ | BI_NO_USER_CODE},
    /* Both copy their str operand to a C buffer before they mint (velo_cg_open
     * / native_io.c's open; velo_lang_socket_connect_begin). The result's
     * IoError may alias the operand; a builtin's result is CLS_MIXED, so
     * that is judged where it lands. */
    {"open", BI_READ},
    {"connect", BI_READ},
    {"send", BI_SEND},
    {"ask", BI_SEND},   /* the request crosses like a send's value */
    {"reply", BI_SEND}, /* and so does the reply */
    {"append", BI_MUTATES},
    {"add", BI_MUTATES},
    {"remove", BI_MUTATES | BI_SHRINKS},
    {"pop", BI_MUTATES | BI_SHRINKS},
    {"popitem", BI_MUTATES | BI_SHRINKS},
    {"insert", BI_MUTATES},
    {VELO_NAT_LIST_CONCAT, BI_READ},
    {VELO_NAT_LIST_REPEAT, BI_READ},
    {VELO_NAT_LIST_REPEAT_LEFT, BI_READ},
    {VELO_NAT_LIST_REPEAT_IN, BI_MUTATES},
    /* A served op posts a COPY of its key and value to the owner and answers
     * a fresh value: nothing the caller holds is kept. */
    {VELO_NAT_SERVED_GET, BI_READ | BI_NO_USER_CODE},
    {VELO_NAT_SERVED_GET_OR, BI_READ | BI_NO_USER_CODE},
    {VELO_NAT_SERVED_HAS, BI_READ | BI_NO_USER_CODE},
    {VELO_NAT_SERVED_LEN, BI_READ | BI_NO_USER_CODE},
    {VELO_NAT_SERVED_SET, BI_READ | BI_NO_USER_CODE},
    {VELO_NAT_SERVED_DEL, BI_READ | BI_NO_USER_CODE},
    {VELO_NAT_SERVED_UPDATE, BI_READ | BI_NO_USER_CODE},
    {"extend", BI_MUTATES},
    {"update", BI_MUTATES},
    {"intersection_update", BI_MUTATES},
    {"difference_update", BI_MUTATES},
    {"symmetric_difference_update", BI_MUTATES},
    {"issubset", BI_READ},
    {"issuperset", BI_READ},
    {"isdisjoint", BI_READ},
    {"setdefault", BI_MUTATES},
    {"clear", BI_MUTATES | BI_SHRINKS},
    {"discard", BI_MUTATES | BI_SHRINKS},
    {"sort", BI_MUTATES},
    {"reverse", BI_MUTATES},
    {"push", BI_MUTATES},
};

unsigned
escape_builtin_flags(const char *t, uint32_t l, bool *known)
{
    for (size_t i = 0; i < sizeof g_builtins / sizeof g_builtins[0]; i++) {
        if (strlen(g_builtins[i].name) == l &&
            memcmp(g_builtins[i].name, t, l) == 0) {
            *known = true;
            return g_builtins[i].flags;
        }
    }
    *known = false;
    return 0;
}
