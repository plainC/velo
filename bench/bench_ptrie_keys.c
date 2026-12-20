/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include "bench_ptrie_keys.h"

#include <stdbool.h>
#include <string.h>

#include "velo/lang/int_ops.h" /* velo_lang_hash_bytes / _hash_i64 */

uint64_t
bench_ptrie_str_hash(void *ctx, uint64_t key)
{
    (void)ctx;
    const char *s = (const char *)(uintptr_t)key;
    return (uint64_t)velo_lang_hash_bytes(s, strlen(s));
}

uint64_t
bench_ptrie_dict_hash(void *ctx, uint64_t key)
{
    return (uint64_t)velo_lang_hash_i64(
        (int64_t)(bench_ptrie_str_hash(NULL, key) ^ (uint64_t)(uintptr_t)ctx));
}

static bool
str_key_eq(void *ctx, uint64_t a, uint64_t b)
{
    (void)ctx;
    return a == b ||
           strcmp((const char *)(uintptr_t)a, (const char *)(uintptr_t)b) == 0;
}

const velo_ptrie_key_ops_t bench_ptrie_str_ops = {bench_ptrie_str_hash,
                                                  str_key_eq, NULL, NULL};
const velo_ptrie_key_ops_t bench_ptrie_dict_ops = {bench_ptrie_dict_hash,
                                                   str_key_eq, NULL, NULL};
