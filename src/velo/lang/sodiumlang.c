/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sodiumlang.c
 * @brief The `sodium` module's rows for the emitted C, and the span forms the
 *        VM's rows share (velo/lang/sodiumlang.h).
 */
#include "velo/lang/sodiumlang.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/csprng.h"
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
#include "velo/lib/sodium/include/sodium/crypto_aead_xchacha20poly1305.h"
#include "velo/lib/sodium/include/sodium/crypto_box.h"
#include "velo/lib/sodium/include/sodium/crypto_kx.h"
#include "velo/lib/sodium/include/sodium/crypto_scalarmult.h"
#include "velo/lib/sodium/include/sodium/crypto_secretbox.h"
#include "velo/lib/sodium/include/sodium/crypto_sign.h"
#include "velo/lib/sodium/include/sodium/utils.h"

/* A key's bytes, or NULL (with @p *len 0) when the array is not one span of
 * bytes. */
static unsigned char *
key_span(struct velo_cgarray *k, size_t *len)
{
    *len = 0;
    if (k == NULL || k->velo__data == NULL || k->velo__ndim != 1 ||
        k->velo__strides[0] != 1 || k->velo__count <= 0) {
        return NULL;
    }
    *len = (size_t)k->velo__count;
    return k->velo__data + k->velo__off;
}

int64_t
velo_sodiumlang_random_fill_span(unsigned char *span, size_t len)
{
    if (span == NULL) {
        return -1;
    }
    velo_os_random_bytes(span, len);
    return 0;
}

int64_t
velo_sodiumlang_copy_in_span(unsigned char *span, size_t len, const char *b,
                             size_t b_len)
{
    if (span == NULL || b_len != len) {
        return -1;
    }
    memcpy(span, b, len);
    return 0;
}

int64_t
velo_sodiumlang_wipe_span(unsigned char *span, size_t len)
{
    if (span == NULL) {
        return -1;
    }
    velo_secure_zero(span, len);
    return 0;
}

struct velo_cgarray *
velo_sodiumlang_secret_array(velo_arena_t *velo__arena, int64_t n)
{
    /* An OOM latches the fault itself (velo_cgalloc_sensitive); a length
     * out of range, which the module never asks for, answers the empty
     * OOM array, which every key row then refuses. */
    velo_error_code_t err = VELO_SUCCESS;
    return velo_cgarray_new_sensitive(velo__arena, VELO_DTYPE_U8, &n, 1, &err);
}

int64_t
velo_sodiumlang_random_fill(struct velo_cgarray *k)
{
    size_t len;
    unsigned char *p = key_span(k, &len);
    return velo_sodiumlang_random_fill_span(p, len);
}

int64_t
velo_sodiumlang_copy_in(struct velo_cgarray *k, struct velo_cgstr *b)
{
    size_t len;
    unsigned char *p = key_span(k, &len);
    if (b == NULL || b->velo__bytes == NULL) {
        return velo_sodiumlang_copy_in_span(p, len, "", 0);
    }
    return velo_sodiumlang_copy_in_span(p, len, b->velo__bytes,
                                        (size_t)b->velo__len);
}

struct velo_cgstr *
velo_sodiumlang_copy_out(velo_arena_t *velo__arena, struct velo_cgarray *k)
{
    size_t len;
    unsigned char *p = key_span(k, &len);
    velo_cgstr view = {p != NULL ? (const char *)p : "",
                       p != NULL ? (int64_t)len : 0};
    return velo_cgstr_dup(velo__arena, &view);
}

int64_t
velo_sodiumlang_wipe(struct velo_cgarray *k)
{
    size_t len;
    unsigned char *p = key_span(k, &len);
    return velo_sodiumlang_wipe_span(p, len);
}

enum {
    NONCE_BYTES = 24, /* XChaCha20's and XSalsa20's */
    KEY_BYTES = 32,
    TAG_BYTES = 16,
    SIG_BYTES = 64,
    SIGN_PK_BYTES = 32,
    SIGN_SK_BYTES = 64, /* libsodium's seed || public key form */
    SEAL_BYTES = 48     /* a sealed box's ephemeral public key and MAC */
};

_Static_assert(NONCE_BYTES == crypto_aead_xchacha20poly1305_ietf_NPUBBYTES &&
                   NONCE_BYTES == crypto_secretbox_NONCEBYTES,
               "both nonces are 24 bytes");
_Static_assert(KEY_BYTES == crypto_aead_xchacha20poly1305_ietf_KEYBYTES &&
                   KEY_BYTES == crypto_secretbox_KEYBYTES &&
                   KEY_BYTES == crypto_sign_SEEDBYTES,
               "every secret key is 32 bytes");
_Static_assert(TAG_BYTES == crypto_aead_xchacha20poly1305_ietf_ABYTES &&
                   TAG_BYTES == crypto_secretbox_MACBYTES,
               "both tags are 16 bytes");
_Static_assert(SIG_BYTES == crypto_sign_BYTES &&
                   SIGN_PK_BYTES == crypto_sign_PUBLICKEYBYTES &&
                   SIGN_SK_BYTES == crypto_sign_SECRETKEYBYTES,
               "Ed25519's sizes");
_Static_assert(NONCE_BYTES == crypto_box_NONCEBYTES &&
                   TAG_BYTES == crypto_box_MACBYTES &&
                   KEY_BYTES == crypto_box_SECRETKEYBYTES &&
                   KEY_BYTES == crypto_box_PUBLICKEYBYTES &&
                   KEY_BYTES == crypto_box_SEEDBYTES &&
                   SEAL_BYTES == crypto_box_SEALBYTES &&
                   KEY_BYTES == crypto_scalarmult_BYTES &&
                   KEY_BYTES == crypto_scalarmult_SCALARBYTES,
               "box's sizes");
_Static_assert(KEY_BYTES == crypto_kx_SECRETKEYBYTES &&
                   KEY_BYTES == crypto_kx_PUBLICKEYBYTES &&
                   KEY_BYTES == crypto_kx_SEEDBYTES &&
                   KEY_BYTES == crypto_kx_SESSIONKEYBYTES,
               "kx's sizes");

/* An absent span reads as the empty one: libsodium is never handed NULL with
 * a length. */
static const unsigned char *
span_or_empty(const unsigned char *p)
{
    static const unsigned char empty[1] = {0};
    return p != NULL ? p : empty;
}

int64_t
velo_sodiumlang_plan(const velo_sodiumlang_op_t *op, size_t *out_len)
{
    *out_len = 0;
    size_t want_key =
        op->kind == VELO_SODIUMLANG_OP_OPEN_SIGNED ? SIGN_PK_BYTES : KEY_BYTES;
    if (op->key == NULL || op->key_len != want_key ||
        velo_sodium_core_init() != 0) {
        return VELO_SODIUMLANG_MISUSE;
    }
    bool boxed = op->kind == VELO_SODIUMLANG_OP_BOX ||
                 op->kind == VELO_SODIUMLANG_OP_BOX_OPEN;
    if (boxed && (op->peer == NULL || op->peer_len != KEY_BYTES)) {
        return VELO_SODIUMLANG_MISUSE;
    }
    size_t n = op->in_len;
    switch (op->kind) {
    case VELO_SODIUMLANG_OP_AEAD_ENCRYPT:
    case VELO_SODIUMLANG_OP_SECRETBOX:
    case VELO_SODIUMLANG_OP_BOX:
        if (n > SIZE_MAX - NONCE_BYTES - TAG_BYTES) {
            return VELO_SODIUMLANG_MISUSE;
        }
        *out_len = NONCE_BYTES + n + TAG_BYTES;
        return VELO_SODIUMLANG_OK;
    case VELO_SODIUMLANG_OP_AEAD_DECRYPT:
    case VELO_SODIUMLANG_OP_SECRETBOX_OPEN:
    case VELO_SODIUMLANG_OP_BOX_OPEN:
        if (n < NONCE_BYTES + TAG_BYTES) {
            return VELO_SODIUMLANG_TOO_SHORT;
        }
        *out_len = n - NONCE_BYTES - TAG_BYTES;
        return VELO_SODIUMLANG_OK;
    case VELO_SODIUMLANG_OP_SEAL:
        if (n > SIZE_MAX - SEAL_BYTES) {
            return VELO_SODIUMLANG_MISUSE;
        }
        *out_len = SEAL_BYTES + n;
        return VELO_SODIUMLANG_OK;
    case VELO_SODIUMLANG_OP_SEAL_OPEN:
        if (n < SEAL_BYTES) {
            return VELO_SODIUMLANG_TOO_SHORT;
        }
        *out_len = n - SEAL_BYTES;
        return VELO_SODIUMLANG_OK;
    case VELO_SODIUMLANG_OP_X25519_PUBLIC:
        *out_len = KEY_BYTES;
        return VELO_SODIUMLANG_OK;
    case VELO_SODIUMLANG_OP_SIGN_PUBLIC:
        *out_len = SIGN_PK_BYTES;
        return VELO_SODIUMLANG_OK;
    case VELO_SODIUMLANG_OP_SIGN:
        *out_len = SIG_BYTES;
        return VELO_SODIUMLANG_OK;
    case VELO_SODIUMLANG_OP_SIGN_COMBINED:
        if (n > SIZE_MAX - SIG_BYTES) {
            return VELO_SODIUMLANG_MISUSE;
        }
        *out_len = SIG_BYTES + n;
        return VELO_SODIUMLANG_OK;
    case VELO_SODIUMLANG_OP_OPEN_SIGNED:
        if (n < SIG_BYTES) {
            return VELO_SODIUMLANG_TOO_SHORT;
        }
        *out_len = n - SIG_BYTES;
        return VELO_SODIUMLANG_OK;
    }
    return VELO_SODIUMLANG_MISUSE;
}

/* The secret-key encryptions: @p out is nonce || the sealed message. */
static int
seal_into(const velo_sodiumlang_op_t *op, unsigned char *out)
{
    if (op->nonce != NULL) {
        memcpy(out, op->nonce, NONCE_BYTES);
    } else {
        velo_os_random_bytes(out, NONCE_BYTES);
    }
    const unsigned char *m = span_or_empty(op->in);
    if (op->kind == VELO_SODIUMLANG_OP_AEAD_ENCRYPT) {
        return crypto_aead_xchacha20poly1305_ietf_encrypt(
            out + NONCE_BYTES, NULL, m, op->in_len, span_or_empty(op->ad),
            op->ad_len, NULL, out, op->key);
    }
    if (op->kind == VELO_SODIUMLANG_OP_BOX) {
        return crypto_box_easy(out + NONCE_BYTES, m, op->in_len, out, op->peer,
                               op->key);
    }
    return crypto_secretbox_easy(out + NONCE_BYTES, m, op->in_len, out,
                                 op->key);
}

/* Their inverses: @p op->in is nonce || the sealed message. */
static int
open_into(const velo_sodiumlang_op_t *op, unsigned char *out)
{
    const unsigned char *c = op->in;
    if (op->kind == VELO_SODIUMLANG_OP_AEAD_DECRYPT) {
        return crypto_aead_xchacha20poly1305_ietf_decrypt(
            out, NULL, NULL, c + NONCE_BYTES, op->in_len - NONCE_BYTES,
            span_or_empty(op->ad), op->ad_len, c, op->key);
    }
    if (op->kind == VELO_SODIUMLANG_OP_BOX_OPEN) {
        return crypto_box_open_easy(out, c + NONCE_BYTES,
                                    op->in_len - NONCE_BYTES, c, op->peer,
                                    op->key);
    }
    return crypto_secretbox_open_easy(out, c + NONCE_BYTES,
                                      op->in_len - NONCE_BYTES, c, op->key);
}

/* A sealed box's open: libsodium wants the recipient's public key too,
 * which is the secret key's. */
static int
seal_open_into(const velo_sodiumlang_op_t *op, unsigned char *out)
{
    unsigned char pk[KEY_BYTES];
    if (crypto_scalarmult_base(pk, op->key) != 0) {
        return -1;
    }
    return crypto_box_seal_open(out, op->in, op->in_len, pk, op->key);
}

/* Ed25519 from the 32-byte seed: libsodium's 64-byte secret key lives on the
 * stack only for the call, and is wiped before it returns. */
static int
sign_into(const velo_sodiumlang_op_t *op, unsigned char *out)
{
    unsigned char pk[SIGN_PK_BYTES];
    unsigned char sk[SIGN_SK_BYTES];
    int rc = crypto_sign_seed_keypair(pk, sk, op->key);
    const unsigned char *m = span_or_empty(op->in);
    if (rc == 0) {
        switch (op->kind) {
        case VELO_SODIUMLANG_OP_SIGN_PUBLIC:
            memcpy(out, pk, SIGN_PK_BYTES);
            break;
        case VELO_SODIUMLANG_OP_SIGN:
            rc = crypto_sign_detached(out, NULL, m, op->in_len, sk);
            break;
        default:
            rc = crypto_sign(out, NULL, m, op->in_len, sk);
            break;
        }
    }
    velo_secure_zero(sk, sizeof sk);
    return rc;
}

int64_t
velo_sodiumlang_run(const velo_sodiumlang_op_t *op, unsigned char *out)
{
    size_t len;
    int64_t st = velo_sodiumlang_plan(op, &len);
    if (st != VELO_SODIUMLANG_OK) {
        return st;
    }
    int rc;
    switch (op->kind) {
    case VELO_SODIUMLANG_OP_AEAD_ENCRYPT:
    case VELO_SODIUMLANG_OP_SECRETBOX:
    case VELO_SODIUMLANG_OP_BOX:
        rc = seal_into(op, out);
        st = rc == 0 ? VELO_SODIUMLANG_OK : VELO_SODIUMLANG_MISUSE;
        break;
    case VELO_SODIUMLANG_OP_AEAD_DECRYPT:
    case VELO_SODIUMLANG_OP_SECRETBOX_OPEN:
    case VELO_SODIUMLANG_OP_BOX_OPEN:
        rc = open_into(op, out);
        st = rc == 0 ? VELO_SODIUMLANG_OK : VELO_SODIUMLANG_FORGED;
        break;
    case VELO_SODIUMLANG_OP_SEAL:
        rc = crypto_box_seal(out, span_or_empty(op->in), op->in_len, op->key);
        st = rc == 0 ? VELO_SODIUMLANG_OK : VELO_SODIUMLANG_MISUSE;
        break;
    case VELO_SODIUMLANG_OP_SEAL_OPEN:
        rc = seal_open_into(op, out);
        st = rc == 0 ? VELO_SODIUMLANG_OK : VELO_SODIUMLANG_FORGED;
        break;
    case VELO_SODIUMLANG_OP_X25519_PUBLIC:
        rc = crypto_scalarmult_base(out, op->key);
        st = rc == 0 ? VELO_SODIUMLANG_OK : VELO_SODIUMLANG_MISUSE;
        break;
    case VELO_SODIUMLANG_OP_OPEN_SIGNED:
        rc = crypto_sign_open(out, NULL, op->in, op->in_len, op->key);
        st = rc == 0 ? VELO_SODIUMLANG_OK : VELO_SODIUMLANG_BAD_SIGNATURE;
        break;
    default:
        rc = sign_into(op, out);
        st = rc == 0 ? VELO_SODIUMLANG_OK : VELO_SODIUMLANG_MISUSE;
        break;
    }
    if (st != VELO_SODIUMLANG_OK && len > 0) {
        velo_secure_zero(out, len);
    }
    return st;
}

int64_t
velo_sodiumlang_verify_span(const unsigned char *pk, size_t pk_len,
                            const unsigned char *m, size_t m_len,
                            const unsigned char *sig, size_t sig_len)
{
    if (pk == NULL || pk_len != SIGN_PK_BYTES || velo_sodium_core_init() != 0) {
        return VELO_SODIUMLANG_MISUSE;
    }
    if (sig == NULL || sig_len != SIG_BYTES) {
        return VELO_SODIUMLANG_BAD_SIGNATURE;
    }
    return crypto_sign_verify_detached(sig, span_or_empty(m), m_len, pk) == 0
               ? VELO_SODIUMLANG_OK
               : VELO_SODIUMLANG_BAD_SIGNATURE;
}

int64_t
velo_sodiumlang_compare_span(const unsigned char *a, size_t a_len,
                             const unsigned char *b, size_t b_len)
{
    if (a_len != b_len) {
        return 0;
    }
    if (a_len == 0) {
        return 1;
    }
    return sodium_memcmp(a, b, a_len) == 0 ? 1 : 0;
}

int64_t
velo_sodiumlang_seed_key_span(int64_t kind, unsigned char *span, size_t len,
                              const unsigned char *seed, size_t seed_len)
{
    if (span == NULL || len != KEY_BYTES || seed == NULL ||
        seed_len != KEY_BYTES || velo_sodium_core_init() != 0) {
        return -1;
    }
    unsigned char pk[KEY_BYTES];
    unsigned char sk[KEY_BYTES];
    int rc;
    switch (kind) {
    case VELO_SODIUMLANG_SEED_BOX:
        rc = crypto_box_seed_keypair(pk, sk, seed);
        break;
    case VELO_SODIUMLANG_SEED_KX:
        rc = crypto_kx_seed_keypair(pk, sk, seed);
        break;
    default:
        return -1;
    }
    if (rc == 0) {
        memcpy(span, sk, KEY_BYTES);
    }
    velo_secure_zero(sk, sizeof sk);
    return rc == 0 ? 0 : -1;
}

int64_t
velo_sodiumlang_public_ok_span(const unsigned char *pk, size_t len)
{
    if (pk == NULL || len != KEY_BYTES || velo_sodium_core_init() != 0) {
        return 0;
    }
    /* Only the canonical encoding (bit 255 clear, u < 2^255 - 19): X25519
     * reads the others as the same point, so one key would have a second
     * name that compares unequal and that a sealed box or a kx hashes. */
    bool top = pk[31] == 0x7f && pk[0] >= 0xed;
    for (size_t i = 1; top && i < KEY_BYTES - 1; i++) {
        top = pk[i] == 0xff;
    }
    if ((pk[31] & 0x80) != 0 || top) {
        return 0;
    }
    /* X25519 refuses a point of small order outright, and answers -1 when
     * the product is zero, which for a clamped scalar (a multiple of the
     * cofactor) does not depend on the scalar: any fixed one finds the keys
     * every real one would refuse. */
    unsigned char probe[KEY_BYTES];
    unsigned char q[KEY_BYTES];
    memset(probe, 0x5a, sizeof probe);
    return crypto_scalarmult(q, probe, pk) == 0 ? 1 : 0;
}

int64_t
velo_sodiumlang_kx_span(int64_t server, unsigned char *rx, size_t rx_len,
                        unsigned char *tx, size_t tx_len,
                        const unsigned char *k, size_t k_len,
                        const unsigned char *peer, size_t peer_len)
{
    if (rx == NULL || tx == NULL || rx == tx || k == NULL || peer == NULL ||
        rx_len != KEY_BYTES || tx_len != KEY_BYTES || k_len != KEY_BYTES ||
        peer_len != KEY_BYTES || velo_sodium_core_init() != 0) {
        return VELO_SODIUMLANG_MISUSE;
    }
    unsigned char pk[KEY_BYTES];
    if (crypto_scalarmult_base(pk, k) != 0) {
        return VELO_SODIUMLANG_MISUSE;
    }
    int rc = server != 0 ? crypto_kx_server_session_keys(rx, tx, pk, k, peer)
                         : crypto_kx_client_session_keys(rx, tx, pk, k, peer);
    if (rc != 0) {
        velo_secure_zero(rx, KEY_BYTES);
        velo_secure_zero(tx, KEY_BYTES);
        return VELO_SODIUMLANG_BAD_KEY;
    }
    return VELO_SODIUMLANG_OK;
}

/* The emitted C's side: a str's bytes and length. */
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

/* Write @p v to a status array's first element (a misused one is left). */
static void
put_status(struct velo_cgarray *st, int64_t v)
{
    if (st != NULL && st->velo__data != NULL && st->velo__ndim == 1 &&
        st->velo__count >= 1) {
        memcpy(st->velo__data + (size_t)st->velo__off * sizeof v, &v, sizeof v);
    }
}

/* Run @p op into a str minted in @p arena; a failure answers "" with its
 * status in @p st (a misuse with no status array answers "" alone). */
static struct velo_cgstr *
mint_op(velo_arena_t *arena, const velo_sodiumlang_op_t *op,
        struct velo_cgarray *st)
{
    size_t len;
    int64_t rc = velo_sodiumlang_plan(op, &len);
    if (rc != VELO_SODIUMLANG_OK) {
        put_status(st, rc);
        return velo_cgstr_lit(arena, "", 0);
    }
    unsigned char *buf = velo_cgalloc(arena, len + 1);
    velo_cgstr *s = buf != NULL ? velo_cgalloc(arena, sizeof *s) : NULL;
    if (s == NULL) {
        return &velo_cg_oom_str; /* velo_cgalloc latched the fault */
    }
    rc = velo_sodiumlang_run(op, buf);
    put_status(st, rc);
    buf[len] = '\0';
    s->velo__bytes = (const char *)buf;
    s->velo__len = rc == VELO_SODIUMLANG_OK ? (int64_t)len : 0;
    return s;
}

/* A secret-key op over key @p k and input @p in. */
static velo_sodiumlang_op_t
key_op(velo_sodiumlang_kind_t kind, struct velo_cgarray *k,
       struct velo_cgstr *in)
{
    velo_sodiumlang_op_t op = {.kind = kind};
    op.key = key_span(k, &op.key_len);
    op.in = str_span(in, &op.in_len);
    return op;
}

struct velo_cgstr *
velo_sodiumlang_aead_encrypt(velo_arena_t *velo__arena, struct velo_cgarray *k,
                             struct velo_cgstr *m, struct velo_cgstr *ad)
{
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_AEAD_ENCRYPT, k, m);
    op.ad = str_span(ad, &op.ad_len);
    return mint_op(velo__arena, &op, NULL);
}

struct velo_cgstr *
velo_sodiumlang_aead_decrypt(velo_arena_t *velo__arena, struct velo_cgarray *k,
                             struct velo_cgstr *c, struct velo_cgstr *ad,
                             struct velo_cgarray *st)
{
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_AEAD_DECRYPT, k, c);
    op.ad = str_span(ad, &op.ad_len);
    return mint_op(velo__arena, &op, st);
}

struct velo_cgstr *
velo_sodiumlang_secretbox(velo_arena_t *velo__arena, struct velo_cgarray *k,
                          struct velo_cgstr *m)
{
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_SECRETBOX, k, m);
    return mint_op(velo__arena, &op, NULL);
}

struct velo_cgstr *
velo_sodiumlang_secretbox_open(velo_arena_t *velo__arena,
                               struct velo_cgarray *k, struct velo_cgstr *c,
                               struct velo_cgarray *st)
{
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_SECRETBOX_OPEN, k, c);
    return mint_op(velo__arena, &op, st);
}

struct velo_cgstr *
velo_sodiumlang_sign_public(velo_arena_t *velo__arena, struct velo_cgarray *k)
{
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_SIGN_PUBLIC, k, NULL);
    return mint_op(velo__arena, &op, NULL);
}

struct velo_cgstr *
velo_sodiumlang_sign(velo_arena_t *velo__arena, struct velo_cgarray *k,
                     struct velo_cgstr *m, int64_t combined)
{
    velo_sodiumlang_op_t op =
        key_op(combined != 0 ? VELO_SODIUMLANG_OP_SIGN_COMBINED
                             : VELO_SODIUMLANG_OP_SIGN,
               k, m);
    return mint_op(velo__arena, &op, NULL);
}

int64_t
velo_sodiumlang_verify(struct velo_cgstr *pk, struct velo_cgstr *m,
                       struct velo_cgstr *sig)
{
    size_t pk_len;
    size_t m_len;
    size_t sig_len;
    const unsigned char *p = str_span(pk, &pk_len);
    const unsigned char *mp = str_span(m, &m_len);
    const unsigned char *s = str_span(sig, &sig_len);
    return velo_sodiumlang_verify_span(p, pk_len, mp, m_len, s, sig_len);
}

struct velo_cgstr *
velo_sodiumlang_open_signed(velo_arena_t *velo__arena, struct velo_cgstr *pk,
                            struct velo_cgstr *sm, struct velo_cgarray *st)
{
    velo_sodiumlang_op_t op = {.kind = VELO_SODIUMLANG_OP_OPEN_SIGNED};
    op.key = str_span(pk, &op.key_len);
    op.in = str_span(sm, &op.in_len);
    return mint_op(velo__arena, &op, st);
}

struct velo_cgstr *
velo_sodiumlang_x25519_public(velo_arena_t *velo__arena, struct velo_cgarray *k)
{
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_X25519_PUBLIC, k, NULL);
    return mint_op(velo__arena, &op, NULL);
}

int64_t
velo_sodiumlang_seed_key(int64_t kind, struct velo_cgarray *k,
                         struct velo_cgstr *seed)
{
    size_t len;
    size_t seed_len;
    unsigned char *p = key_span(k, &len);
    const unsigned char *s = str_span(seed, &seed_len);
    return velo_sodiumlang_seed_key_span(kind, p, len, s, seed_len);
}

int64_t
velo_sodiumlang_public_ok(struct velo_cgstr *pk)
{
    size_t len;
    const unsigned char *p = str_span(pk, &len);
    return velo_sodiumlang_public_ok_span(p, len);
}

struct velo_cgstr *
velo_sodiumlang_box(velo_arena_t *velo__arena, struct velo_cgarray *k,
                    struct velo_cgstr *m, struct velo_cgstr *pk)
{
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_BOX, k, m);
    op.peer = str_span(pk, &op.peer_len);
    return mint_op(velo__arena, &op, NULL);
}

struct velo_cgstr *
velo_sodiumlang_box_open(velo_arena_t *velo__arena, struct velo_cgarray *k,
                         struct velo_cgstr *c, struct velo_cgstr *pk,
                         struct velo_cgarray *st)
{
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_BOX_OPEN, k, c);
    op.peer = str_span(pk, &op.peer_len);
    return mint_op(velo__arena, &op, st);
}

struct velo_cgstr *
velo_sodiumlang_seal(velo_arena_t *velo__arena, struct velo_cgstr *m,
                     struct velo_cgstr *pk)
{
    velo_sodiumlang_op_t op = {.kind = VELO_SODIUMLANG_OP_SEAL};
    op.key = str_span(pk, &op.key_len);
    op.in = str_span(m, &op.in_len);
    return mint_op(velo__arena, &op, NULL);
}

struct velo_cgstr *
velo_sodiumlang_seal_open(velo_arena_t *velo__arena, struct velo_cgarray *k,
                          struct velo_cgstr *c, struct velo_cgarray *st)
{
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_SEAL_OPEN, k, c);
    return mint_op(velo__arena, &op, st);
}

int64_t
velo_sodiumlang_kx_session(int64_t server, struct velo_cgarray *rx,
                           struct velo_cgarray *tx, struct velo_cgarray *k,
                           struct velo_cgstr *peer)
{
    size_t rx_len;
    size_t tx_len;
    size_t k_len;
    size_t peer_len;
    unsigned char *r = key_span(rx, &rx_len);
    unsigned char *t = key_span(tx, &tx_len);
    const unsigned char *kp = key_span(k, &k_len);
    const unsigned char *p = str_span(peer, &peer_len);
    return velo_sodiumlang_kx_span(server, r, rx_len, t, tx_len, kp, k_len, p,
                                   peer_len);
}

struct velo_cgstr *
velo_sodiumlang_token_bytes(velo_arena_t *velo__arena, int64_t n)
{
    if (n <= 0) {
        return velo_cgstr_lit(velo__arena, "", 0);
    }
    unsigned char *buf = velo_cgalloc(velo__arena, (size_t)n + 1);
    velo_cgstr *s = buf != NULL ? velo_cgalloc(velo__arena, sizeof *s) : NULL;
    if (s == NULL) {
        return &velo_cg_oom_str; /* velo_cgalloc latched the fault */
    }
    velo_os_random_bytes(buf, (size_t)n);
    buf[n] = '\0';
    s->velo__bytes = (const char *)buf;
    s->velo__len = n;
    return s;
}

int64_t
velo_sodiumlang_compare_digest(struct velo_cgstr *a, struct velo_cgstr *b)
{
    size_t a_len;
    size_t b_len;
    const unsigned char *ap = str_span(a, &a_len);
    const unsigned char *bp = str_span(b, &b_len);
    return velo_sodiumlang_compare_span(ap, a_len, bp, b_len);
}
