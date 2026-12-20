/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sodiumlang.h
 * @brief The `sodium` module's `@native` rows (docs/sodium-design.md
 *        section 7): the emitted C calls these, the VM's rows
 *        (native_sodium.c) the span forms they share.
 *
 * A key's bytes are a rank-1 `Array[U8]` minted SENSITIVE
 * (velo_sodiumlang_secret_array; the VM's velo_lang_array_new_sensitive):
 * the arena or the VM's pool zeroes them when it gives them back
 * (DEC-SODIUM-5). A row reads or writes the key as one span; an array that
 * is not one (never one the module made) answers -1 and is not touched.
 * The cryptography runs through one op runner (velo_sodiumlang_plan and
 * velo_sodiumlang_run) both backends call. The `secrets` module's
 * token_bytes and compare_digest rows live here too: the compare is
 * libsodium's constant-time one.
 */
#ifndef VELO_LANG_SODIUMLANG_H
#define VELO_LANG_SODIUMLANG_H

#include <stddef.h>
#include <stdint.h>

#include "velo/arena.h" /* velo_arena_t: a result's arena */
#include "velo/types.h" /* velo_error_code_t: a prepare's OOM */

struct velo_cgarray;
struct velo_cgstr;
struct velo_offload_job;

/** @brief `sodium._secret_array(n)`: @p n zero bytes, SENSITIVE, minted in
 *  @p velo__arena (the OOM array, with the fault latched, when it cannot
 *  be). */
struct velo_cgarray *velo_sodiumlang_secret_array(velo_arena_t *velo__arena,
                                                  int64_t n);

/** @brief `sodium._random_fill(k)`: fill the key with bytes from the OS
 *  (velo_os_random_bytes). 0, or -1 for a misused array. */
int64_t velo_sodiumlang_random_fill(struct velo_cgarray *k);

/** @brief `sodium._copy_in(k, b)`: copy @p b into the key. 0, or -1 when
 *  the array is misused or @p b is not exactly its size. */
int64_t velo_sodiumlang_copy_in(struct velo_cgarray *k, struct velo_cgstr *b);

/** @brief `sodium._copy_out(k)`: the key's bytes as an ordinary `bytes`,
 *  minted in @p velo__arena ("" for a misused array). */
struct velo_cgstr *velo_sodiumlang_copy_out(velo_arena_t *velo__arena,
                                            struct velo_cgarray *k);

/** @brief `sodium._wipe(k)`: zero the key with velo_secure_zero. 0, or -1
 *  for a misused array. */
int64_t velo_sodiumlang_wipe(struct velo_cgarray *k);

/** @brief `sodium._aead_encrypt(k, m, ad)`: XChaCha20-Poly1305-IETF under a
 *  fresh random nonce: nonce(24) || ciphertext || tag(16), minted in
 *  @p velo__arena ("" for a misused key). */
struct velo_cgstr *velo_sodiumlang_aead_encrypt(velo_arena_t *velo__arena,
                                                struct velo_cgarray *k,
                                                struct velo_cgstr *m,
                                                struct velo_cgstr *ad);

/** @brief `sodium._aead_decrypt(k, c, ad, st)`: the plaintext of
 *  _aead_encrypt's output; "" and a nonzero status in @p st[0] when the
 *  ciphertext does not open (VELO_SODIUMLANG_*). */
struct velo_cgstr *velo_sodiumlang_aead_decrypt(velo_arena_t *velo__arena,
                                                struct velo_cgarray *k,
                                                struct velo_cgstr *c,
                                                struct velo_cgstr *ad,
                                                struct velo_cgarray *st);

/** @brief `sodium._secretbox(k, m)`: NaCl's secretbox (XSalsa20-Poly1305)
 *  under a fresh random nonce: nonce(24) || MAC(16) || ciphertext. */
struct velo_cgstr *velo_sodiumlang_secretbox(velo_arena_t *velo__arena,
                                             struct velo_cgarray *k,
                                             struct velo_cgstr *m);

/** @brief `sodium._secretbox_open(k, c, st)`: the plaintext of _secretbox's
 *  output; "" and a nonzero status in @p st[0] when it does not open. */
struct velo_cgstr *velo_sodiumlang_secretbox_open(velo_arena_t *velo__arena,
                                                  struct velo_cgarray *k,
                                                  struct velo_cgstr *c,
                                                  struct velo_cgarray *st);

/** @brief `sodium._sign_public(k)`: the Ed25519 public key (32 bytes) of the
 *  32-byte seed @p k. */
struct velo_cgstr *velo_sodiumlang_sign_public(velo_arena_t *velo__arena,
                                               struct velo_cgarray *k);

/** @brief `sodium._sign(k, m, combined)`: the Ed25519 signature of @p m by
 *  the seed @p k: 64 bytes, or signature || message when @p combined. */
struct velo_cgstr *velo_sodiumlang_sign(velo_arena_t *velo__arena,
                                        struct velo_cgarray *k,
                                        struct velo_cgstr *m, int64_t combined);

/** @brief `sodium._verify(pk, m, sig)`: 0 when @p sig is @p pk's signature
 *  of @p m, VELO_SODIUMLANG_BAD_SIGNATURE when it is not,
 *  VELO_SODIUMLANG_MISUSE for a public key that is not 32 bytes. */
int64_t velo_sodiumlang_verify(struct velo_cgstr *pk, struct velo_cgstr *m,
                               struct velo_cgstr *sig);

/** @brief `sodium._open_signed(pk, sm, st)`: the message of a combined
 *  signed message whose signature @p pk made; "" and a nonzero status in
 *  @p st[0] otherwise. */
struct velo_cgstr *velo_sodiumlang_open_signed(velo_arena_t *velo__arena,
                                               struct velo_cgstr *pk,
                                               struct velo_cgstr *sm,
                                               struct velo_cgarray *st);

/** @brief `sodium._x25519_public(k)`: the X25519 public key (32 bytes) of
 *  the secret scalar @p k (a box or kx key). */
struct velo_cgstr *velo_sodiumlang_x25519_public(velo_arena_t *velo__arena,
                                                 struct velo_cgarray *k);

/** @brief `sodium._seed_key(kind, k, seed)`: write into @p k the secret key
 *  libsodium derives from the 32-byte @p seed for @p kind
 *  (VELO_SODIUMLANG_SEED_*). 0, or -1 for a misused array or seed. */
int64_t velo_sodiumlang_seed_key(int64_t kind, struct velo_cgarray *k,
                                 struct velo_cgstr *seed);

/** @brief `sodium._public_ok(pk)`: 1 when @p pk is a 32-byte X25519 public
 *  key a box or a key exchange can use, 0 for one not canonically encoded
 *  (bit 255 set, or u >= 2^255 - 19: a second name of a point) or of small
 *  order (its shared secret would not depend on the other side's key). */
int64_t velo_sodiumlang_public_ok(struct velo_cgstr *pk);

/** @brief `sodium._box(k, m, pk)`: NaCl's box (X25519, XSalsa20-Poly1305)
 *  from the secret key @p k to the public key @p pk, under a fresh random
 *  nonce: nonce(24) || MAC(16) || ciphertext. */
struct velo_cgstr *velo_sodiumlang_box(velo_arena_t *velo__arena,
                                       struct velo_cgarray *k,
                                       struct velo_cgstr *m,
                                       struct velo_cgstr *pk);

/** @brief `sodium._box_open(k, c, pk, st)`: the plaintext of a box @p pk
 *  sent to the secret key @p k; "" and a nonzero status in @p st[0] when it
 *  does not open. */
struct velo_cgstr *velo_sodiumlang_box_open(velo_arena_t *velo__arena,
                                            struct velo_cgarray *k,
                                            struct velo_cgstr *c,
                                            struct velo_cgstr *pk,
                                            struct velo_cgarray *st);

/** @brief `sodium._seal(m, pk)`: NaCl's sealed box to @p pk from a fresh
 *  ephemeral key: its public key(32) || MAC(16) || ciphertext. */
struct velo_cgstr *velo_sodiumlang_seal(velo_arena_t *velo__arena,
                                        struct velo_cgstr *m,
                                        struct velo_cgstr *pk);

/** @brief `sodium._seal_open(k, c, st)`: the plaintext of a sealed box to
 *  the secret key @p k; "" and a nonzero status in @p st[0] when it does
 *  not open. */
struct velo_cgstr *velo_sodiumlang_seal_open(velo_arena_t *velo__arena,
                                             struct velo_cgarray *k,
                                             struct velo_cgstr *c,
                                             struct velo_cgarray *st);

/** @brief `sodium._kx_session(server, rx, tx, k, peer)`: libsodium's kx
 *  session keys of the secret key @p k with the other side's public key
 *  @p peer, as the server when @p server is nonzero, else as the client,
 *  written into the 32-byte keys @p rx and @p tx. VELO_SODIUMLANG_OK,
 *  VELO_SODIUMLANG_BAD_KEY (both keys then zeroed), or
 *  VELO_SODIUMLANG_MISUSE (nothing written). */
int64_t velo_sodiumlang_kx_session(int64_t server, struct velo_cgarray *rx,
                                   struct velo_cgarray *tx,
                                   struct velo_cgarray *k,
                                   struct velo_cgstr *peer);

/** @brief `secrets._token_bytes(n)`: @p n bytes from the OS
 *  (velo_os_random_bytes); "" for n <= 0. */
struct velo_cgstr *velo_sodiumlang_token_bytes(velo_arena_t *velo__arena,
                                               int64_t n);

/** @brief `secrets._compare_digest(a, b)`: 1 when @p a and @p b are equal,
 *  in time that depends only on their lengths (sodium_memcmp); 0 when they
 *  differ, unequal lengths included. */
int64_t velo_sodiumlang_compare_digest(struct velo_cgstr *a,
                                       struct velo_cgstr *b);

/** @brief An operation's answer: the failures are `CryptoError.code`'s
 *  values (sodium.velo's `err_*`). */
typedef enum {
    VELO_SODIUMLANG_OK = 0,
    VELO_SODIUMLANG_FORGED = 1,        /**< authentication failed */
    VELO_SODIUMLANG_BAD_SIGNATURE = 2, /**< a signature did not verify */
    VELO_SODIUMLANG_BAD_KEY = 4,       /**< a public key of small order */
    VELO_SODIUMLANG_TOO_SHORT = 5,     /**< shorter than its overhead */
    VELO_SODIUMLANG_PASSWORD = 6,      /**< a password did not match */
    VELO_SODIUMLANG_BAD_HASH = 7,      /**< a stored hash is not Argon2id's */
    VELO_SODIUMLANG_MISUSE = -1,  /**< an argument the module never passes */
    VELO_SODIUMLANG_MOVED = -2,   /**< a zeroed secretstream state: a copy
                                       of the stream took it over */
    VELO_SODIUMLANG_FINISHED = -3 /**< a secretstream after its FINAL chunk */
} velo_sodiumlang_status_t;

/** @brief What velo_sodiumlang_plan and velo_sodiumlang_run do. */
typedef enum {
    VELO_SODIUMLANG_OP_AEAD_ENCRYPT,
    VELO_SODIUMLANG_OP_AEAD_DECRYPT,
    VELO_SODIUMLANG_OP_SECRETBOX,
    VELO_SODIUMLANG_OP_SECRETBOX_OPEN,
    VELO_SODIUMLANG_OP_SIGN_PUBLIC,
    VELO_SODIUMLANG_OP_SIGN,
    VELO_SODIUMLANG_OP_SIGN_COMBINED,
    VELO_SODIUMLANG_OP_OPEN_SIGNED,
    VELO_SODIUMLANG_OP_X25519_PUBLIC,
    VELO_SODIUMLANG_OP_BOX,
    VELO_SODIUMLANG_OP_BOX_OPEN,
    VELO_SODIUMLANG_OP_SEAL,
    VELO_SODIUMLANG_OP_SEAL_OPEN
} velo_sodiumlang_kind_t;

/** @brief Which derivation velo_sodiumlang_seed_key runs. */
typedef enum {
    VELO_SODIUMLANG_SEED_BOX = 0, /**< crypto_box_seed_keypair's */
    VELO_SODIUMLANG_SEED_KX = 1   /**< crypto_kx_seed_keypair's */
} velo_sodiumlang_seed_t;

/** @brief One operation over spans: what both backends' rows and the C
 *  known-answer tests run. */
typedef struct {
    velo_sodiumlang_kind_t kind;
    /** The secret key or seed, or the public key (open_signed, seal). */
    const unsigned char *key;
    size_t key_len;
    const unsigned char *in; /**< the message, ciphertext or signed message */
    size_t in_len;
    const unsigned char *ad; /**< AEAD's associated data (NULL: none) */
    size_t ad_len;
    /** The 24-byte nonce; NULL draws a fresh one (every row does: only the
     *  known-answer tests pass one). */
    const unsigned char *nonce;
    const unsigned char *peer; /**< box's other side: a public key */
    size_t peer_len;
} velo_sodiumlang_op_t;

/**
 * @brief The size of @p op's answer, before it runs.
 *
 * @return VELO_SODIUMLANG_OK with @p *out_len set, VELO_SODIUMLANG_TOO_SHORT
 *         for an input under its overhead, or VELO_SODIUMLANG_MISUSE (a key
 *         of the wrong size; libsodium not ready).
 */
int64_t velo_sodiumlang_plan(const velo_sodiumlang_op_t *op, size_t *out_len);

/**
 * @brief Run @p op into @p out, which holds velo_sodiumlang_plan's size.
 *
 * @return VELO_SODIUMLANG_OK, or a failure (FORGED, MISUSE), after which
 *         @p out is zeroed.
 */
int64_t velo_sodiumlang_run(const velo_sodiumlang_op_t *op, unsigned char *out);

/** @brief The verify body velo_sodiumlang_verify and the VM's row share. */
int64_t velo_sodiumlang_verify_span(const unsigned char *pk, size_t pk_len,
                                    const unsigned char *m, size_t m_len,
                                    const unsigned char *sig, size_t sig_len);

/** @brief The compare body velo_sodiumlang_compare_digest and the VM's row
 *  share. */
int64_t velo_sodiumlang_compare_span(const unsigned char *a, size_t a_len,
                                     const unsigned char *b, size_t b_len);

/** @brief The shared bodies: @p span / @p len is a key's bytes (NULL / 0
 *  for a misused array). */
int64_t velo_sodiumlang_random_fill_span(unsigned char *span, size_t len);
/** @copydoc velo_sodiumlang_random_fill_span */
int64_t velo_sodiumlang_copy_in_span(unsigned char *span, size_t len,
                                     const char *b, size_t b_len);
/** @copydoc velo_sodiumlang_random_fill_span */
int64_t velo_sodiumlang_wipe_span(unsigned char *span, size_t len);

/** @brief The bodies velo_sodiumlang_seed_key, _public_ok and _kx_session
 *  share with the VM's rows (a NULL span is a misused array). */
int64_t velo_sodiumlang_seed_key_span(int64_t kind, unsigned char *span,
                                      size_t len, const unsigned char *seed,
                                      size_t seed_len);
/** @copydoc velo_sodiumlang_seed_key_span */
int64_t velo_sodiumlang_public_ok_span(const unsigned char *pk, size_t len);
/** @copydoc velo_sodiumlang_seed_key_span */
int64_t velo_sodiumlang_kx_span(int64_t server, unsigned char *rx,
                                size_t rx_len, unsigned char *tx, size_t tx_len,
                                const unsigned char *k, size_t k_len,
                                const unsigned char *peer, size_t peer_len);

/* ---- password hashing (Argon2id) and kdf: sodiumlang_derive.c ---- */

/** @brief Which Argon2 call velo_sodiumlang_pwhash_prepare_span makes. */
typedef enum {
    VELO_SODIUMLANG_PW_HASH = 0,   /**< `_pwhash_str`: a stored hash */
    VELO_SODIUMLANG_PW_VERIFY = 1, /**< `_pwhash_verify` */
    VELO_SODIUMLANG_PW_DERIVE = 2  /**< `_pwhash_derive`: a 32-byte key */
} velo_sodiumlang_pw_t;

/** @brief `sodium._pwhash_params(h, p)`: decode the stored hash @p h with
 *  libsodium's own Argon2id decoder (running nothing) into @p p: memory in
 *  bytes, ops, lanes. VELO_SODIUMLANG_OK, VELO_SODIUMLANG_BAD_HASH (a
 *  string over 127 bytes, holding a NUL, or not Argon2id v19; @p p then
 *  zeroed), or VELO_SODIUMLANG_MISUSE (@p p not three int64s). */
int64_t velo_sodiumlang_pwhash_params(struct velo_cgstr *h,
                                      struct velo_cgarray *p);
/** @brief The body velo_sodiumlang_pwhash_params and the VM's row share. */
int64_t velo_sodiumlang_pwhash_params_span(const unsigned char *s, size_t n,
                                           int64_t out[3]);

/**
 * @brief An Argon2 call's context (velo/lang/cgoffload.h's head first): the
 * one prepare both backends' rows reach.
 *
 * Copies the password @p pw and, by @p kind (velo_sodiumlang_pw_t), the
 * stored hash or the 16-byte salt @p extra. A call it can answer already
 * (a malformed hash, limits outside libsodium's, libsodium not ready) is
 * marked done with its status. NULL only out of memory.
 */
void *velo_sodiumlang_pwhash_prepare_span(int64_t kind, const unsigned char *pw,
                                          size_t pw_len,
                                          const unsigned char *extra,
                                          size_t extra_len, int64_t ops,
                                          int64_t mem);
/** @brief Run the call's Argon2, touching only the context (the offload
 *  body, on a helper; in place with a NULL @p job). */
void velo_sodiumlang_pwhash_body(struct velo_offload_job *job, void *ctx);
/** @brief Free a context, wiping the password and key copies it held. */
void velo_sodiumlang_pwhash_free(void *ctx);
/** @brief The call's status (velo_sodiumlang_status_t; MISUSE for NULL). */
int64_t velo_sodiumlang_pwhash_status(const void *ctx);
/** @brief A hash call's stored hash, or "" when it failed. */
const char *velo_sodiumlang_pwhash_text(const void *ctx, size_t *len);
/** @brief A derive call's 32-byte key, or NULL when it failed. */
const unsigned char *velo_sodiumlang_pwhash_key(const void *ctx);

/** @brief `sodium._pwhash_str(pw, ops, mem)`: Argon2id's stored hash of
 *  @p pw under a fresh salt, or "" when it could not run. In place; the
 *  _prepare / _finish pair is its park-site form (an OFFLOAD row). */
struct velo_cgstr *velo_sodiumlang_pwhash_str(velo_arena_t *velo__arena,
                                              struct velo_cgstr *pw,
                                              int64_t ops, int64_t mem);
/** @copydoc velo_sodiumlang_pwhash_str */
void *velo_sodiumlang_pwhash_str_prepare(struct velo_cgstr *pw, int64_t ops,
                                         int64_t mem,
                                         velo_error_code_t *velo__err);
/** @copydoc velo_sodiumlang_pwhash_str */
struct velo_cgstr *velo_sodiumlang_pwhash_str_finish(velo_arena_t *velo__arena,
                                                     void *ctx);

/** @brief `sodium._pwhash_verify(h, pw)`: VELO_SODIUMLANG_OK when @p pw is
 *  the password of the stored hash @p h, VELO_SODIUMLANG_PASSWORD when not,
 *  VELO_SODIUMLANG_BAD_HASH, or VELO_SODIUMLANG_MISUSE (out of memory).
 *  Runs Argon2 at the cost @p h names: the module checks it first. */
int64_t velo_sodiumlang_pwhash_verify(struct velo_cgstr *h,
                                      struct velo_cgstr *pw);
/** @copydoc velo_sodiumlang_pwhash_verify */
void *velo_sodiumlang_pwhash_verify_prepare(struct velo_cgstr *h,
                                            struct velo_cgstr *pw,
                                            velo_error_code_t *velo__err);
/** @copydoc velo_sodiumlang_pwhash_verify */
int64_t velo_sodiumlang_pwhash_verify_finish(velo_arena_t *velo__arena,
                                             void *ctx);

/** @brief `sodium._pwhash_derive(pw, salt, ops, mem)`: Argon2id's 32-byte
 *  key of @p pw and the 16-byte @p salt, in a SENSITIVE array; a one-byte
 *  array when it could not run. */
struct velo_cgarray *velo_sodiumlang_pwhash_derive(velo_arena_t *velo__arena,
                                                   struct velo_cgstr *pw,
                                                   struct velo_cgstr *salt,
                                                   int64_t ops, int64_t mem);
/** @copydoc velo_sodiumlang_pwhash_derive */
void *velo_sodiumlang_pwhash_derive_prepare(struct velo_cgstr *pw,
                                            struct velo_cgstr *salt,
                                            int64_t ops, int64_t mem,
                                            velo_error_code_t *velo__err);
/** @copydoc velo_sodiumlang_pwhash_derive */
struct velo_cgarray *
velo_sodiumlang_pwhash_derive_finish(velo_arena_t *velo__arena, void *ctx);

/** @brief `sodium._kdf(k, id, ctx, out)`: libsodium's subkey @p id of the
 *  master key @p k under the 8-byte context @p ctx, filling @p out (16..64
 *  bytes). VELO_SODIUMLANG_OK, or VELO_SODIUMLANG_MISUSE (nothing
 *  written). */
int64_t velo_sodiumlang_kdf(struct velo_cgarray *k, int64_t id,
                            struct velo_cgstr *ctx, struct velo_cgarray *out);
/** @brief The body velo_sodiumlang_kdf and the VM's row share. */
int64_t velo_sodiumlang_kdf_span(const unsigned char *k, size_t k_len,
                                 int64_t id, const unsigned char *ctx,
                                 size_t ctx_len, unsigned char *out,
                                 size_t out_len);

/** @brief A secretstream's array (sodium.velo's `_STREAM_STATE_BYTES`), its
 *  header and each chunk's overhead. */
enum {
    VELO_SODIUMLANG_STREAM_STATE_BYTES = 88,
    VELO_SODIUMLANG_STREAM_HEADER_BYTES = 24,
    VELO_SODIUMLANG_STREAM_ABYTES = 17
};

/** @brief Which end of a secretstream an array was set up as. */
enum { VELO_SODIUMLANG_STREAM_PUSH = 1, VELO_SODIUMLANG_STREAM_PULL = 2 };

/** @brief A pushed chunk's tag, as sodium.velo passes it. */
enum {
    VELO_SODIUMLANG_TAG_MESSAGE = 0,
    VELO_SODIUMLANG_TAG_REKEY = 1,
    VELO_SODIUMLANG_TAG_FINAL = 2
};

/** @brief Set up the stream array @p st (VELO_SODIUMLANG_STREAM_STATE_BYTES)
 *  to encrypt under the 32-byte key @p k, writing the stream's 24-byte
 *  header into @p header. VELO_SODIUMLANG_OK or _MISUSE. */
int64_t velo_sodiumlang_stream_init_push_span(const unsigned char *k,
                                              size_t k_len, unsigned char *st,
                                              size_t st_len,
                                              unsigned char *header);

/** @brief Set up @p st to decrypt the stream whose header is @p header.
 *  VELO_SODIUMLANG_OK, _TOO_SHORT (a header not 24 bytes) or _MISUSE. */
int64_t velo_sodiumlang_stream_init_pull_span(const unsigned char *k,
                                              size_t k_len, unsigned char *st,
                                              size_t st_len,
                                              const unsigned char *header,
                                              size_t header_len);

/** @brief Encrypt the chunk @p m (with @p ad, tagged @p tag,
 *  VELO_SODIUMLANG_TAG_*) into @p out (@p m_len + 17 bytes).
 *  VELO_SODIUMLANG_OK, _MOVED, _FINISHED (after a FINAL chunk) or
 *  _MISUSE; the state moves on only on success. */
int64_t velo_sodiumlang_stream_push_span(unsigned char *st, size_t st_len,
                                         const unsigned char *m, size_t m_len,
                                         const unsigned char *ad, size_t ad_len,
                                         int64_t tag, unsigned char *out);

/** @brief Decrypt the chunk @p c into @p out (@p c_len - 17 bytes), setting
 *  @p *final when it was the stream's FINAL chunk. VELO_SODIUMLANG_OK,
 *  _TOO_SHORT, _FORGED (wrong key, ad, order, or tampered: the state does
 *  not move), _MOVED, _FINISHED or _MISUSE. */
int64_t velo_sodiumlang_stream_pull_span(unsigned char *st, size_t st_len,
                                         const unsigned char *c, size_t c_len,
                                         const unsigned char *ad, size_t ad_len,
                                         unsigned char *out, int64_t *final);

/** @brief `sodium._stream_init_push(k, st)`: the stream's 24-byte header,
 *  minted in @p velo__arena ("" for a misused key or array). */
struct velo_cgstr *velo_sodiumlang_stream_init_push(velo_arena_t *velo__arena,
                                                    struct velo_cgarray *k,
                                                    struct velo_cgarray *st);

/** @brief `sodium._stream_init_pull(k, st, header)`:
 *  velo_sodiumlang_stream_init_pull_span over the arrays. */
int64_t velo_sodiumlang_stream_init_pull(struct velo_cgarray *k,
                                         struct velo_cgarray *st,
                                         struct velo_cgstr *header);

/** @brief `sodium._stream_push(st, m, ad, tag, rc)`: the encrypted chunk;
 *  "" with the status in @p rc[0] when the row refuses. */
struct velo_cgstr *
velo_sodiumlang_stream_push(velo_arena_t *velo__arena, struct velo_cgarray *st,
                            struct velo_cgstr *m, struct velo_cgstr *ad,
                            int64_t tag, struct velo_cgarray *rc);

/** @brief `sodium._stream_pull(st, c, ad, rc)`: the chunk's plaintext, its
 *  status in @p rc[0] and 1 in @p rc[1] for the FINAL chunk ("" on a
 *  failure). */
struct velo_cgstr *velo_sodiumlang_stream_pull(velo_arena_t *velo__arena,
                                               struct velo_cgarray *st,
                                               struct velo_cgstr *c,
                                               struct velo_cgstr *ad,
                                               struct velo_cgarray *rc);

/** @brief Start the BLAKE2b state @p st (hashlib's state size) for a
 *         @p size-byte digest (1..64), keyed by the key @p k when @p keyed
 *         (sodiumlang_hash.c, DEC-SODIUM-17); VELO_SODIUMLANG_OK or _MISUSE. */
int64_t velo_sodiumlang_gh_init_span(const unsigned char *k, size_t k_len,
                                     int64_t keyed, unsigned char *st,
                                     size_t st_len, int64_t size);

/** @brief Feed @p m into the started state @p st; _OK or _MISUSE. */
int64_t velo_sodiumlang_gh_update_span(unsigned char *st, size_t st_len,
                                       const unsigned char *m, size_t m_len);

/** @brief The @p size-byte digest of @p st into @p out; its length, or -1. */
int64_t velo_sodiumlang_gh_digest_span(const unsigned char *st, size_t st_len,
                                       int64_t size, unsigned char *out);

/** @brief `sodium._gh_init(k, keyed, st, size)`. */
int64_t velo_sodiumlang_gh_init(struct velo_cgarray *k, int64_t keyed,
                                struct velo_cgarray *st, int64_t size);

/** @brief `sodium._gh_update(st, m)`. */
int64_t velo_sodiumlang_gh_update(struct velo_cgarray *st,
                                  struct velo_cgstr *m);

/** @brief `sodium._gh_digest(st, size)`: empty on a refused state. */
struct velo_cgstr *velo_sodiumlang_gh_digest(velo_arena_t *velo__arena,
                                             struct velo_cgarray *st,
                                             int64_t size);

#endif /* VELO_LANG_SODIUMLANG_H */
