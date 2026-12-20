/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file hashkey.h
 * @brief THE KEYED-HASH SEAM: the one str / bytes hash and the one int-like
 *        hash every keyed container (the VM's dicts and sets, the emitted C's
 *        keyed helpers, `hash()`, a derived `__hash__`) calls, and the
 *        process's hash level and key (docs/hash-flooding-design.md).
 *
 * Three levels: FAST (FNV-1a over bytes, the splitmix64 finaliser over an
 * int; no key, the same value in every run), PROCESS, the default (one key per
 * process: SipHash-1-3 over a str's bytes, a keyed add-then-multiply step and
 * the finaliser over an int) and CONTAINER (SipHash-1-3 over an int's 8 bytes
 * too, and a placement key per container, velo/lang/cgkeyed.h). The level and
 * key are set before anything hashes, by velo_hash_init: a load-time
 * constructor in hashkey.c runs it in every
 * process that links the seam (an embedding that never calls it too), and the
 * `velo` binary's and an emitted program's main call it again, a no-op. On a
 * compiler with no load-time constructor, an embedding that never calls
 * velo_hash_init hashes at FAST. `velo --hash` / `--hash-seed` and an
 * emitted program's build-time level adjust it after that, still before
 * anything hashes (velo_hash_set_level, velo_hash_set_build_level). A key
 * never changes after the first hash: a container keeps each element's
 * cached hash.
 *
 * The state is a plain global, read without a lock: it is written only by
 * velo_hash_init, velo_hash_setup and the two setters before any scheduler
 * thread starts. velo_hash_keyed_seen, which a scheduler thread may set, is
 * the one atomic here (<stdatomic.h>, as velo/types.h, which every emitted
 * program already includes).
 */
#ifndef VELO_HASHKEY_H
#define VELO_HASHKEY_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/** How hard a keyed container's hash resists chosen colliding keys. */
typedef enum velo_hash_level {
    VELO_HASH_FAST = 0,      /**< unkeyed, deterministic */
    VELO_HASH_PROCESS = 1,   /**< one key per process */
    VELO_HASH_CONTAINER = 2, /**< one key per container */
} velo_hash_level_t;

/** The process's hash level and key (velo_hash_state). */
typedef struct velo_hash_state {
    int32_t level; /**< a velo_hash_level_t */
    bool fixed;    /**< the key came from a seed, not the OS */
    bool ready;    /**< set up: velo_hash_init is then a no-op */
    uint64_t k0;   /**< key words; unused at FAST */
    uint64_t k1;
    uint64_t i0; /**< the int hash's add word: 0 at FAST, else k0 */
    uint64_t i1; /**< its multiply word: 1 at FAST, else k1 | 1; a write of
                    k0/k1 is followed by velo_hash_set_level
                    before the next FAST or PROCESS hash */
} velo_hash_state_t;

/** The process's hash state; FAST, unkeyed until velo_hash_setup. A loaded
 *  plugin reads the host's (its velo_* names stay undefined until load). */
extern velo_hash_state_t velo_hash_state;

/** True once any keyed index (velo/lang/cgkeyed.h: one with a placement key)
 *  may exist in this runtime image; false lets a probe skip the per-index
 *  keyed test. Only false to true, set before the keyed index is published.
 *  Not part of velo_hash_state, so restoring a saved state never clears it.
 *  Each runtime image has its own, as it has its own velo_hash_state (a
 *  plugin reads the host's); a keyed body never crosses between images (a
 *  Set or Dict is not an export type). Read and written relaxed, through
 *  velo_cgkeyed__seen / velo_cgkeyed__mark_seen. */
extern atomic_bool velo_hash_keyed_seen;

/**
 * @brief Set the level and key: from @p seed when @p seeded (the same key in
 *        every run), else from the OS entropy source. Call before anything
 *        hashes.
 */
void velo_hash_setup(velo_hash_level_t level, bool seeded, uint64_t seed);

/**
 * @brief Change the level after velo_hash_init, before anything hashes
 *        (`velo --hash=`, an emitted program's build-time default). The key
 *        stays; one is drawn from the OS when the state has none (FAST with
 *        no seed).
 */
void velo_hash_set_level(velo_hash_level_t level);

/**
 * @brief An emitted program's build-time level (`velo --emit-exe --hash=`):
 *        set (velo_hash_set_level) unless VELO_HASH names a level, which
 *        then stays in force. Call before anything hashes.
 */
void velo_hash_set_build_level(velo_hash_level_t level);

/**
 * @brief Does VELO_HASH name a level? An unset, empty or malformed value names
 *        none; a level it names wins over a build-time or profile level.
 */
bool velo_hash_env_names_level(void);

/**
 * @brief Parse a VELO_HASH_SEED value: a decimal integer in [0, 2^64).
 * @return false (and @p out untouched) for anything else.
 */
bool velo_hash_parse_seed(const char *text, uint64_t *out);

/**
 * @brief Parse a VELO_HASH value: `fast`, `process` or `container`.
 * @return false (and @p out untouched) for anything else.
 */
bool velo_hash_parse_level(const char *text, velo_hash_level_t *out);

/**
 * @brief Set the hash state from the environment at startup, once: the level
 *        is VELO_HASH's (velo_hash_parse_level), else the level of the
 *        profile VELO_PROFILE names (velo/profile.h; PROCESS when both are
 *        unset), and VELO_HASH_SEED fixes the key (else the OS draws it,
 *        without blocking: possibly weak before the kernel pool is first
 *        seeded, early in boot). A malformed value is reported on stderr and
 *        ignored. A no-op once the state is set up.
 */
void velo_hash_init(void);

/**
 * @brief SipHash-1-3 of @p len bytes at @p p under the 128-bit key
 *        (@p k0, @p k1), each word read little-endian, as the reference.
 */
int64_t velo_hash_siphash13(uint64_t k0, uint64_t k1, const void *p,
                            size_t len);

/** SipHash-1-3 of @p v's 8 little-endian bytes under (@p k0, @p k1): the
 *  same value as velo_hash_siphash13 over those bytes, without the loop. */
int64_t velo_hash_siphash13_i64(uint64_t k0, uint64_t k1, int64_t v);

/**
 * @brief A fresh key for one keyed container (its index's PLACEMENT key,
 *        velo/lang/cgkeyed.h): SipHash-1-3 under the process key of a
 *        process-wide counter and @p where, so two containers never share
 *        one and no OS call is made.
 */
void velo_hash_container_key(const void *where, uint64_t *k0, uint64_t *k1);

/** The keyed str / bytes hash: SipHash-1-3 under the process key. */
int64_t velo_hash_keyed_bytes(const void *p, size_t len);

/** The CONTAINER int-like hash: SipHash-1-3 of @p v's 8 little-endian
 *  bytes under the process key. */
int64_t velo_hash_keyed_i64(int64_t v);

/** FNV-1a over @p len bytes at @p p: the FAST str / bytes hash. */
static inline int64_t
velo_hash_fnv1a(const void *p, size_t len)
{
    const unsigned char *b = (const unsigned char *)p;
    uint64_t h = 1469598103934665603ULL; /* FNV-1a 64-bit offset basis */
    for (size_t i = 0; i < len; i++) {
        h ^= b[i];
        h *= 1099511628211ULL; /* FNV prime */
    }
    return (int64_t)h;
}

/** The splitmix64 finaliser over @p v: the FAST int-like hash. */
static inline int64_t
velo_hash_mix64(int64_t v)
{
    uint64_t x = (uint64_t)v + 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return (int64_t)(x ^ (x >> 31));
}

/** THE STR / BYTES HASH: the hash of @p len bytes at @p p. */
static inline int64_t
velo_hash_bytes(const void *p, size_t len)
{
    if (velo_hash_state.level == VELO_HASH_FAST) {
        return velo_hash_fnv1a(p, len);
    }
    return velo_hash_keyed_bytes(p, len);
}

/** The PROCESS int-like hash: a keyed add-then-multiply step under the
 *  process key, then the splitmix64 finaliser. Not `mix(v ^ k)`, which
 *  passes XOR differences through the key unchanged. */
static inline int64_t
velo_hash_keyed_mix64(int64_t v)
{
    uint64_t x = ((uint64_t)v + velo_hash_state.k0) * (velo_hash_state.k1 | 1u);
    return velo_hash_mix64((int64_t)x);
}

/** THE INT-LIKE HASH: an int, bool, enum or char key's slot @p v. FAST and
 *  PROCESS are ONE expression, the add-then-multiply step under the state's
 *  (i0, i1) and the finaliser: (0, 1) at FAST makes the step the identity, so
 *  FAST is velo_hash_mix64(v) and PROCESS is velo_hash_keyed_mix64(v), with
 *  no branch on the level between them. Only CONTAINER, which pays for
 *  SipHash, is told apart (a branch the compiler is told is rare). */
static inline int64_t
velo_hash_i64(int64_t v)
{
#if defined(__GNUC__) || defined(__clang__)
    if (__builtin_expect(velo_hash_state.level == VELO_HASH_CONTAINER, 0)) {
#else
    if (velo_hash_state.level == VELO_HASH_CONTAINER) {
#endif
        return velo_hash_keyed_i64(v);
    }
    return velo_hash_mix64(
        (int64_t)(((uint64_t)v + velo_hash_state.i0) * velo_hash_state.i1));
}

#endif /* VELO_HASHKEY_H */
