/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file hashliblang.h
 * @brief The `hashlib` module's `@native` rows (docs/sodium-design.md
 *        section 6): BLAKE2b, SHA-256 and SHA-512 over the vendored
 *        libsodium. The emitted C calls these, the VM's rows
 *        (native_hashlib.c) the span forms they share.
 *
 * A streaming hash keeps its state in a rank-1 `Array[U8]` minted SENSITIVE
 * (a keyed BLAKE2b state holds its key): exactly
 * velo_hashliblang_state_bytes(alg) bytes, which carry no pointer. A row
 * never runs libsodium on the array's bytes in place: it copies them into
 * a state aligned as libsodium wants (BLAKE2b's is 64-byte aligned), works
 * there, copies the result back and zeroes the copy. An array of any other
 * size, or an unknown algorithm, answers -1 (or "") and is not touched; so
 * does a BLAKE2b state whose buffer index is past its buffer or which is
 * finalised. Past those checks a row trusts a state only this API set up
 * (`hashlib`'s private field holds it), and a digest's @p size must be the
 * one its state was started with.
 */
#ifndef VELO_LANG_HASHLIBLANG_H
#define VELO_LANG_HASHLIBLANG_H

#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: a result's arena */

struct velo_cgarray;
struct velo_cgstr;

/** @brief The algorithms, as `hashlib.velo` passes them. */
enum {
    VELO_HASHLIBLANG_BLAKE2B = 0,
    VELO_HASHLIBLANG_SHA256 = 1,
    VELO_HASHLIBLANG_SHA512 = 2
};

/** @brief The longest digest any algorithm answers (BLAKE2b's, SHA-512's). */
#define VELO_HASHLIBLANG_MAX_DIGEST 64

/** @brief The bytes of @p alg's streaming state, 0 for an unknown one. */
size_t velo_hashliblang_state_bytes(int64_t alg);

/** @brief One-shot digest of @p m into @p out (at least
 *  VELO_HASHLIBLANG_MAX_DIGEST bytes): BLAKE2b of @p size bytes (1..64)
 *  keyed by @p key (0..64 bytes), with @p salt and @p person (0..16 bytes
 *  each, zero-padded to 16 as Python's hashlib does); SHA-256 / SHA-512
 *  with @p size their own and no key, salt or person.
 *  @return the digest's length, or -1 for parameters out of range. */
int64_t velo_hashliblang_hash_span(int64_t alg, const unsigned char *m,
                                   size_t m_len, int64_t size,
                                   const unsigned char *key, size_t key_len,
                                   const unsigned char *salt, size_t salt_len,
                                   const unsigned char *person,
                                   size_t person_len, unsigned char *out);

/** @brief Start a streaming hash in the state @p st (@p st_len bytes), with
 *  velo_hashliblang_hash_span's parameters. 0, or -1 (state untouched). */
int64_t velo_hashliblang_init_span(int64_t alg, unsigned char *st,
                                   size_t st_len, int64_t size,
                                   const unsigned char *key, size_t key_len,
                                   const unsigned char *salt, size_t salt_len,
                                   const unsigned char *person,
                                   size_t person_len);

/** @brief Feed @p m to the streaming hash in @p st. 0, or -1. */
int64_t velo_hashliblang_update_span(int64_t alg, unsigned char *st,
                                     size_t st_len, const unsigned char *m,
                                     size_t m_len);

/** @brief The digest of everything fed so far, @p size bytes, into @p out;
 *  @p st is only read, so feeding may go on after it.
 *  @return the digest's length, or -1. */
int64_t velo_hashliblang_digest_span(int64_t alg, const unsigned char *st,
                                     size_t st_len, int64_t size,
                                     unsigned char *out);

/** @brief `hashlib._state(alg)`: a zeroed SENSITIVE state array for @p alg,
 *  minted in @p velo__arena (the OOM array, with the fault latched, when it
 *  cannot be; the empty one for an unknown @p alg, which every row
 *  refuses). */
struct velo_cgarray *velo_hashliblang_state(velo_arena_t *velo__arena,
                                            int64_t alg);

/** @brief `hashlib._init(alg, st, size, key, salt, person)`:
 *  velo_hashliblang_init_span over the array @p st. */
int64_t velo_hashliblang_init(int64_t alg, struct velo_cgarray *st,
                              int64_t size, struct velo_cgstr *key,
                              struct velo_cgstr *salt,
                              struct velo_cgstr *person);

/** @brief `hashlib._wipe(st)`: zero the state array @p st now
 *         (`Hasher.wipe()`); 0. */
int64_t velo_hashliblang_wipe(struct velo_cgarray *st);

/** @brief `hashlib._update(alg, st, m)`: velo_hashliblang_update_span. */
int64_t velo_hashliblang_update(int64_t alg, struct velo_cgarray *st,
                                struct velo_cgstr *m);

/** @brief `hashlib._digest(alg, st, size)`: the digest so far, minted in
 *  @p velo__arena ("" when the row refuses). */
struct velo_cgstr *velo_hashliblang_digest(velo_arena_t *velo__arena,
                                           int64_t alg, struct velo_cgarray *st,
                                           int64_t size);

/** @brief `hashlib._hash(alg, m, size, key, salt, person)`: the one-shot
 *  digest, minted in @p velo__arena ("" when the row refuses). */
struct velo_cgstr *velo_hashliblang_hash(velo_arena_t *velo__arena, int64_t alg,
                                         struct velo_cgstr *m, int64_t size,
                                         struct velo_cgstr *key,
                                         struct velo_cgstr *salt,
                                         struct velo_cgstr *person);

#endif /* VELO_LANG_HASHLIBLANG_H */
