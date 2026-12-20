/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file bench_ptrie_keys.h
 * @brief The str key ops the ptrie benches build keyed tries with: a key word
 *        is a pointer to a NUL-terminated str (bench_ptrie's `keyed` and
 *        `dict` modes, bench_ptrie_shapes' hashed column).
 */

#ifndef VELO_BENCH_PTRIE_KEYS_H
#define VELO_BENCH_PTRIE_KEYS_H

#include <stdint.h>

#include "velo/collections/ptrie.h"

/** A fixed stand-in for a shared Dict's per-collection seed. */
#define BENCH_PTRIE_DICT_SEED UINT64_C(0x2545f4914f6cdd1d)

/** The unseeded str hash of the str at key word @p key (@p ctx unused). */
uint64_t bench_ptrie_str_hash(void *ctx, uint64_t key);

/** A shared Dict's str path: the str hash mixed with the seed @p ctx by the
 *  int hash's mixer (shared_coll.c's shared_str_hash). */
uint64_t bench_ptrie_dict_hash(void *ctx, uint64_t key);

/** Keyed-trie ops on str key words, unseeded (no key references: the strings
 *  outlive the trie). */
extern const velo_ptrie_key_ops_t bench_ptrie_str_ops;

/** The same on the shared Dict path; the trie's ctx is the seed. */
extern const velo_ptrie_key_ops_t bench_ptrie_dict_ops;

#endif /* VELO_BENCH_PTRIE_KEYS_H */
