/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file hashliblang.c
 * @brief The `hashlib` module's BLAKE2b, SHA-256 and SHA-512 rows for the
 *        emitted C, and the span forms the VM's rows share
 *        (velo/lang/hashliblang.h).
 */
#include "velo/lang/hashliblang.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/cgarray.h" /* velo_cgarray, velo_cgarray_new_sensitive */
#include "velo/lang/cgobj.h"   /* velo_cgstr, velo_cgstr_dup */
#include "velo/lang/dtype.h"   /* VELO_DTYPE_U8 */
#include "velo/secure_zero.h"
#include "velo/sodiumcore.h"
#include "velo/types.h" /* velo_error_code_t */

/* libsodium's configuration, then its prefix header (every symbol
 * velo_sodium_*), as sodiumcore.c includes them. */
#include "velo/lib/sodium/velo_sodium_config.h"
#include "velo/lib/sodium/velo_sodium_prefix.h"
/* The separators keep clang-format from sorting libsodium's headers first. */
#include "velo/lib/sodium/include/sodium/crypto_generichash_blake2b.h"
#include "velo/lib/sodium/include/sodium/crypto_hash_sha256.h"
#include "velo/lib/sodium/include/sodium/crypto_hash_sha512.h"

enum {
    B2_KEY_MAX = 64,
    B2_PAD = 16, /* BLAKE2b's salt and personalisation */
    SHA256_BYTES = 32,
    SHA512_BYTES = 64
};

_Static_assert(VELO_HASHLIBLANG_MAX_DIGEST ==
                       crypto_generichash_blake2b_BYTES_MAX &&
                   B2_KEY_MAX == crypto_generichash_blake2b_KEYBYTES_MAX &&
                   B2_PAD == crypto_generichash_blake2b_SALTBYTES &&
                   B2_PAD == crypto_generichash_blake2b_PERSONALBYTES,
               "BLAKE2b's sizes");
_Static_assert(SHA256_BYTES == crypto_hash_sha256_BYTES &&
                   SHA512_BYTES == crypto_hash_sha512_BYTES &&
                   SHA512_BYTES <= VELO_HASHLIBLANG_MAX_DIGEST,
               "SHA-2's sizes");

/* Where blake2.h's packed blake2b_state (h[8], t[2], f[2], buf[256],
 * buflen, last_node) keeps the finalisation flag f[0] and the buffer index,
 * which libsodium trusts: an index past the buffer is a write past it. A
 * legitimate state reads a small index here, so a wrong offset fails every
 * known answer. */
enum { B2_F0_AT = 80, B2_BUF_BYTES = 256, B2_BUFLEN_AT = 352 };
_Static_assert(B2_BUFLEN_AT + sizeof(size_t) + 1 <=
                   sizeof(crypto_generichash_blake2b_state),
               "blake2b_state fits libsodium's public state");

/* Every algorithm's state, aligned as the most demanding (BLAKE2b's
 * CRYPTO_ALIGN(64)) wants: a row works on one of these, never on the
 * array's bytes in place. */
typedef union {
    crypto_generichash_blake2b_state b2;
    crypto_hash_sha256_state s256;
    crypto_hash_sha512_state s512;
} hash_state_t;

size_t
velo_hashliblang_state_bytes(int64_t alg)
{
    switch (alg) {
    case VELO_HASHLIBLANG_BLAKE2B:
        return sizeof(crypto_generichash_blake2b_state);
    case VELO_HASHLIBLANG_SHA256:
        return sizeof(crypto_hash_sha256_state);
    case VELO_HASHLIBLANG_SHA512:
        return sizeof(crypto_hash_sha512_state);
    default:
        return 0;
    }
}

/* An absent span reads as the empty one: libsodium is never handed NULL with
 * a length. */
static const unsigned char *
span_or_empty(const unsigned char *p)
{
    static const unsigned char empty[1] = {0};
    return p != NULL ? p : empty;
}

/* Are @p alg and its parameters in range? SHA-2 takes its own size and no
 * key, salt or person. */
static bool
params_ok(int64_t alg, int64_t size, size_t key_len, size_t salt_len,
          size_t person_len)
{
    switch (alg) {
    case VELO_HASHLIBLANG_BLAKE2B:
        return size >= 1 && size <= VELO_HASHLIBLANG_MAX_DIGEST &&
               key_len <= B2_KEY_MAX && salt_len <= B2_PAD &&
               person_len <= B2_PAD;
    case VELO_HASHLIBLANG_SHA256:
    case VELO_HASHLIBLANG_SHA512:
        return size == (alg == VELO_HASHLIBLANG_SHA256 ? SHA256_BYTES
                                                       : SHA512_BYTES) &&
               key_len == 0 && salt_len == 0 && person_len == 0;
    default:
        return false;
    }
}

/* Start @p s (BLAKE2b's salt and person zero-padded to 16 bytes). */
static int
start(int64_t alg, hash_state_t *s, int64_t size, const unsigned char *key,
      size_t key_len, const unsigned char *salt, size_t salt_len,
      const unsigned char *person, size_t person_len)
{
    if (alg != VELO_HASHLIBLANG_BLAKE2B) {
        return alg == VELO_HASHLIBLANG_SHA256
                   ? crypto_hash_sha256_init(&s->s256)
                   : crypto_hash_sha512_init(&s->s512);
    }
    unsigned char salt16[B2_PAD] = {0};
    unsigned char person16[B2_PAD] = {0};
    if (salt_len > 0) {
        memcpy(salt16, salt, salt_len);
    }
    if (person_len > 0) {
        memcpy(person16, person, person_len);
    }
    return crypto_generichash_blake2b_init_salt_personal(
        &s->b2, key_len > 0 ? key : NULL, key_len, (size_t)size, salt16,
        person16);
}

static int
feed(int64_t alg, hash_state_t *s, const unsigned char *m, size_t m_len)
{
    const unsigned char *p = span_or_empty(m);
    switch (alg) {
    case VELO_HASHLIBLANG_BLAKE2B:
        return crypto_generichash_blake2b_update(&s->b2, p, m_len);
    case VELO_HASHLIBLANG_SHA256:
        return crypto_hash_sha256_update(&s->s256, p, m_len);
    default:
        return crypto_hash_sha512_update(&s->s512, p, m_len);
    }
}

/* Finish @p s into @p out (@p size bytes); @p s is spent. */
static int
finish(int64_t alg, hash_state_t *s, int64_t size, unsigned char *out)
{
    switch (alg) {
    case VELO_HASHLIBLANG_BLAKE2B:
        return crypto_generichash_blake2b_final(&s->b2, out, (size_t)size);
    case VELO_HASHLIBLANG_SHA256:
        return crypto_hash_sha256_final(&s->s256, out);
    default:
        return crypto_hash_sha512_final(&s->s512, out);
    }
}

/* Could libsodium go on from the state in @p s? A BLAKE2b one keeps its
 * buffer index inside the buffer and is not finalised. */
static bool
state_sane(int64_t alg, const hash_state_t *s)
{
    if (alg != VELO_HASHLIBLANG_BLAKE2B) {
        return true; /* SHA-2 masks its buffer index from its count */
    }
    const unsigned char *b = (const unsigned char *)&s->b2;
    uint64_t f0;
    size_t buflen;
    memcpy(&f0, b + B2_F0_AT, sizeof f0);
    memcpy(&buflen, b + B2_BUFLEN_AT, sizeof buflen);
    return buflen <= B2_BUF_BYTES && f0 == 0;
}

/* Is @p st a whole state for @p alg? */
static bool
state_ok(int64_t alg, const unsigned char *st, size_t st_len)
{
    size_t want = velo_hashliblang_state_bytes(alg);
    return st != NULL && want > 0 && st_len == want &&
           velo_sodium_core_init() == 0;
}

int64_t
velo_hashliblang_hash_span(int64_t alg, const unsigned char *m, size_t m_len,
                           int64_t size, const unsigned char *key,
                           size_t key_len, const unsigned char *salt,
                           size_t salt_len, const unsigned char *person,
                           size_t person_len, unsigned char *out)
{
    if (!params_ok(alg, size, key_len, salt_len, person_len) ||
        velo_sodium_core_init() != 0) {
        return -1;
    }
    hash_state_t s;
    int rc =
        start(alg, &s, size, key, key_len, salt, salt_len, person, person_len);
    if (rc == 0) {
        rc = feed(alg, &s, m, m_len);
    }
    if (rc == 0) {
        rc = finish(alg, &s, size, out);
    }
    velo_secure_zero(&s, sizeof s);
    return rc == 0 ? size : -1;
}

int64_t
velo_hashliblang_init_span(int64_t alg, unsigned char *st, size_t st_len,
                           int64_t size, const unsigned char *key,
                           size_t key_len, const unsigned char *salt,
                           size_t salt_len, const unsigned char *person,
                           size_t person_len)
{
    if (!state_ok(alg, st, st_len) ||
        !params_ok(alg, size, key_len, salt_len, person_len)) {
        return -1;
    }
    hash_state_t s;
    int rc =
        start(alg, &s, size, key, key_len, salt, salt_len, person, person_len);
    if (rc == 0) {
        memcpy(st, &s, st_len);
    }
    velo_secure_zero(&s, sizeof s);
    return rc == 0 ? 0 : -1;
}

int64_t
velo_hashliblang_update_span(int64_t alg, unsigned char *st, size_t st_len,
                             const unsigned char *m, size_t m_len)
{
    if (!state_ok(alg, st, st_len)) {
        return -1;
    }
    hash_state_t s;
    memcpy(&s, st, st_len);
    int rc = state_sane(alg, &s) ? feed(alg, &s, m, m_len) : -1;
    if (rc == 0) {
        memcpy(st, &s, st_len);
    }
    velo_secure_zero(&s, sizeof s);
    return rc == 0 ? 0 : -1;
}

int64_t
velo_hashliblang_digest_span(int64_t alg, const unsigned char *st,
                             size_t st_len, int64_t size, unsigned char *out)
{
    if (!state_ok(alg, st, st_len) || !params_ok(alg, size, 0, 0, 0)) {
        return -1;
    }
    hash_state_t s;
    memcpy(&s, st, st_len);
    int rc = state_sane(alg, &s) ? finish(alg, &s, size, out) : -1;
    velo_secure_zero(&s, sizeof s);
    return rc == 0 ? size : -1;
}

/* An array's bytes, or NULL (with @p *len 0) when it is not one span. */
static unsigned char *
array_span(struct velo_cgarray *a, size_t *len)
{
    *len = 0;
    if (a == NULL || a->velo__data == NULL || a->velo__ndim != 1 ||
        a->velo__strides[0] != 1 || a->velo__count <= 0) {
        return NULL;
    }
    *len = (size_t)a->velo__count;
    return a->velo__data + a->velo__off;
}

/* A str's bytes and length (NULL, 0 for the empty one). */
static const unsigned char *
str_span(const struct velo_cgstr *s, size_t *len)
{
    if (s == NULL || s->velo__bytes == NULL || s->velo__len <= 0) {
        *len = 0;
        return NULL;
    }
    *len = (size_t)s->velo__len;
    return (const unsigned char *)s->velo__bytes;
}

/* @p len digest bytes (0 when @p len is -1) as a str in @p arena. */
static struct velo_cgstr *
mint_digest(velo_arena_t *arena, const unsigned char *out, int64_t len)
{
    velo_cgstr view = {(const char *)out, len > 0 ? len : 0};
    return velo_cgstr_dup(arena, &view);
}

struct velo_cgarray *
velo_hashliblang_state(velo_arena_t *velo__arena, int64_t alg)
{
    int64_t n = (int64_t)velo_hashliblang_state_bytes(alg);
    velo_error_code_t err = VELO_SUCCESS;
    return velo_cgarray_new_sensitive(velo__arena, VELO_DTYPE_U8, &n, 1, &err);
}

int64_t
velo_hashliblang_init(int64_t alg, struct velo_cgarray *st, int64_t size,
                      struct velo_cgstr *key, struct velo_cgstr *salt,
                      struct velo_cgstr *person)
{
    size_t st_len;
    size_t key_len;
    size_t salt_len;
    size_t person_len;
    unsigned char *s = array_span(st, &st_len);
    const unsigned char *k = str_span(key, &key_len);
    const unsigned char *sa = str_span(salt, &salt_len);
    const unsigned char *p = str_span(person, &person_len);
    return velo_hashliblang_init_span(alg, s, st_len, size, k, key_len, sa,
                                      salt_len, p, person_len);
}

int64_t
velo_hashliblang_wipe(struct velo_cgarray *st)
{
    size_t st_len;
    unsigned char *s = array_span(st, &st_len);
    if (s != NULL) {
        velo_secure_zero(s, st_len);
    }
    return 0;
}

int64_t
velo_hashliblang_update(int64_t alg, struct velo_cgarray *st,
                        struct velo_cgstr *m)
{
    size_t st_len;
    size_t m_len;
    unsigned char *s = array_span(st, &st_len);
    const unsigned char *p = str_span(m, &m_len);
    return velo_hashliblang_update_span(alg, s, st_len, p, m_len);
}

struct velo_cgstr *
velo_hashliblang_digest(velo_arena_t *velo__arena, int64_t alg,
                        struct velo_cgarray *st, int64_t size)
{
    size_t st_len;
    unsigned char out[VELO_HASHLIBLANG_MAX_DIGEST];
    const unsigned char *s = array_span(st, &st_len);
    int64_t len = velo_hashliblang_digest_span(alg, s, st_len, size, out);
    return mint_digest(velo__arena, out, len);
}

struct velo_cgstr *
velo_hashliblang_hash(velo_arena_t *velo__arena, int64_t alg,
                      struct velo_cgstr *m, int64_t size,
                      struct velo_cgstr *key, struct velo_cgstr *salt,
                      struct velo_cgstr *person)
{
    size_t m_len;
    size_t key_len;
    size_t salt_len;
    size_t person_len;
    unsigned char out[VELO_HASHLIBLANG_MAX_DIGEST];
    const unsigned char *mp = str_span(m, &m_len);
    const unsigned char *k = str_span(key, &key_len);
    const unsigned char *sa = str_span(salt, &salt_len);
    const unsigned char *p = str_span(person, &person_len);
    int64_t len = velo_hashliblang_hash_span(alg, mp, m_len, size, k, key_len,
                                             sa, salt_len, p, person_len, out);
    return mint_digest(velo__arena, out, len);
}
