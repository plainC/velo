/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file sodiumlang_derive.c
 * @brief The `sodium` module's password hashing (Argon2id) and `kdf` rows
 *        (velo/lang/sodiumlang.h; docs/sodium-design.md 5.6, 5.7, 7).
 *
 * The three Argon2 rows are OFFLOAD rows (DEC-SODIUM-9 (a)): at a park site
 * the prepare copies the password into a context, the body runs Argon2 on a
 * helper touching only that context, the finish answers on the task's
 * thread, and the free wipes every secret the context held. Elsewhere the
 * same four steps run in place.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/lang/cgarray.h"   /* velo_cgarray_new_sensitive */
#include "velo/lang/cgobj.h"     /* velo_cgstr, velo_cgstr_dup */
#include "velo/lang/cgoffload.h" /* velo_lang_offload_head_t */
#include "velo/lang/dtype.h"     /* VELO_DTYPE_U8 */
#include "velo/lang/sodiumlang.h"
#include "velo/offload.h" /* velo_offload_job_t */
#include "velo/secure_zero.h"
#include "velo/sodiumcore.h"
#include "velo/types.h" /* velo_error_code_t */

/* libsodium's configuration, then its prefix header (every symbol
 * velo_sodium_*), as sodiumcore.c includes them. */
#include "velo/lib/sodium/velo_sodium_config.h"
#include "velo/lib/sodium/velo_sodium_prefix.h"
/* The separators keep clang-format from sorting libsodium's headers first. */
#include "velo/lib/sodium/crypto_pwhash/argon2/argon2-encoding.h"
#include "velo/lib/sodium/crypto_pwhash/argon2/argon2.h"
#include "velo/lib/sodium/include/sodium/crypto_kdf.h"
#include "velo/lib/sodium/include/sodium/crypto_pwhash.h"

enum {
    KEY_BYTES = 32,
    SALT_BYTES = 16,
    /* The longest stored hash read, NUL included: libsodium's own. */
    STR_BYTES = 128
};

_Static_assert(SALT_BYTES == crypto_pwhash_argon2id_SALTBYTES &&
                   STR_BYTES == crypto_pwhash_argon2id_STRBYTES &&
                   KEY_BYTES == crypto_kdf_KEYBYTES,
               "Argon2id's and kdf's sizes");

/* One Argon2 call in flight. Every secret it holds (the password, the
 * derived key) is wiped by velo_sodiumlang_pwhash_free. */
typedef struct {
    velo_lang_offload_head_t head; /* MUST be first (cgoffload.h) */
    velo_sodiumlang_pw_t kind;
    char *pw;
    size_t pw_len;
    uint64_t ops;
    size_t mem;
    /* A hash call's answer; a verify call's stored hash, NUL-terminated. */
    char str[STR_BYTES];
    unsigned char salt[SALT_BYTES];
    unsigned char key[KEY_BYTES];
    int64_t rc; /* a velo_sodiumlang_status_t */
} pw_ctx_t;

VELO_LANG_OFFLOAD_CTX_CHECK(pw_ctx_t);

/* A str's bytes and length (NULL / 0 for the empty or a missing one). */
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

/* Copy a stored hash of @p n bytes into @p buf as a C string: false for
 * one too long, or holding a NUL (which libsodium would read short). */
static bool
stored_hash_copy(char buf[STR_BYTES], const unsigned char *s, size_t n)
{
    if (s == NULL || n == 0 || n >= STR_BYTES || memchr(s, 0, n) != NULL) {
        return false;
    }
    memcpy(buf, s, n);
    buf[n] = '\0';
    return true;
}

/* Decode the C string @p str as an Argon2id hash, with libsodium's own
 * decoder, into its memory (bytes), ops and lanes. Allocates nothing for
 * Argon2: the salt and hash land in buffers of the string's own size. */
static int64_t
decode_params(const char *str, int64_t out[3])
{
    unsigned char fodder[STR_BYTES];
    size_t n = strlen(str);
    argon2_context ctx;
    memset(&ctx, 0, sizeof ctx);
    ctx.out = ctx.pwd = ctx.salt = fodder;
    ctx.outlen = ctx.pwdlen = ctx.saltlen = (uint32_t)n;
    if (argon2_decode_string(&ctx, str, Argon2_id) != ARGON2_OK) {
        return VELO_SODIUMLANG_BAD_HASH;
    }
    out[0] = (int64_t)ctx.m_cost * 1024;
    out[1] = (int64_t)ctx.t_cost;
    out[2] = (int64_t)ctx.lanes;
    return VELO_SODIUMLANG_OK;
}

int64_t
velo_sodiumlang_pwhash_params_span(const unsigned char *s, size_t n,
                                   int64_t out[3])
{
    char buf[STR_BYTES];
    out[0] = out[1] = out[2] = 0;
    if (!stored_hash_copy(buf, s, n)) {
        return VELO_SODIUMLANG_BAD_HASH;
    }
    return decode_params(buf, out);
}

int64_t
velo_sodiumlang_pwhash_params(struct velo_cgstr *h, struct velo_cgarray *p)
{
    size_t n;
    const unsigned char *s = str_span(h, &n);
    int64_t out[3];
    int64_t rc = velo_sodiumlang_pwhash_params_span(s, n, out);
    if (p == NULL || p->velo__data == NULL || p->velo__ndim != 1 ||
        p->velo__strides[0] != 1 || p->velo__count < 3) {
        return VELO_SODIUMLANG_MISUSE;
    }
    memcpy(p->velo__data + (size_t)p->velo__off * sizeof out[0], out,
           sizeof out);
    return rc;
}

/* The call answered in its prepare: no body runs. */
static void *
answered(pw_ctx_t *c, int64_t rc)
{
    c->rc = rc;
    c->head.done = true;
    return c;
}

void *
velo_sodiumlang_pwhash_prepare_span(int64_t kind, const unsigned char *pw,
                                    size_t pw_len, const unsigned char *extra,
                                    size_t extra_len, int64_t ops, int64_t mem)
{
    pw_ctx_t *c = calloc(1, sizeof *c);
    if (c == NULL) {
        return NULL;
    }
    c->pw = malloc(pw_len > 0 ? pw_len : 1);
    if (c->pw == NULL) {
        free(c);
        return NULL;
    }
    if (pw_len > 0) {
        memcpy(c->pw, pw, pw_len);
    }
    c->pw_len = pw_len;
    c->kind = VELO_SODIUMLANG_PW_HASH;
    if (kind != VELO_SODIUMLANG_PW_HASH && kind != VELO_SODIUMLANG_PW_VERIFY &&
        kind != VELO_SODIUMLANG_PW_DERIVE) {
        return answered(c, VELO_SODIUMLANG_MISUSE);
    }
    c->kind = (velo_sodiumlang_pw_t)kind;
    if (velo_sodium_core_init() != 0) {
        return answered(c, VELO_SODIUMLANG_MISUSE);
    }
    if (c->kind == VELO_SODIUMLANG_PW_VERIFY) {
        int64_t params[3];
        if (!stored_hash_copy(c->str, extra, extra_len) ||
            decode_params(c->str, params) != VELO_SODIUMLANG_OK) {
            return answered(c, VELO_SODIUMLANG_BAD_HASH);
        }
        return c;
    }
    if (ops < (int64_t)crypto_pwhash_argon2id_OPSLIMIT_MIN ||
        (uint64_t)ops > crypto_pwhash_argon2id_OPSLIMIT_MAX ||
        mem < (int64_t)crypto_pwhash_argon2id_MEMLIMIT_MIN ||
        (uint64_t)mem > (uint64_t)crypto_pwhash_argon2id_MEMLIMIT_MAX) {
        return answered(c, VELO_SODIUMLANG_MISUSE);
    }
    c->ops = (uint64_t)ops;
    c->mem = (size_t)mem;
    if (c->kind == VELO_SODIUMLANG_PW_DERIVE) {
        if (extra == NULL || extra_len != SALT_BYTES) {
            return answered(c, VELO_SODIUMLANG_MISUSE);
        }
        memcpy(c->salt, extra, SALT_BYTES);
    }
    return c;
}

void
velo_sodiumlang_pwhash_body(velo_offload_job_t *job, void *ctx)
{
    pw_ctx_t *c = ctx;
    if (job != NULL && velo_offload_abandoned(job)) {
        /* Nobody reads the answer and Argon2 has no effect that must land:
         * a cancelled call sheds its work (the free still wipes). */
        c->rc = VELO_SODIUMLANG_MISUSE;
        return;
    }
    switch (c->kind) {
    case VELO_SODIUMLANG_PW_HASH:
        c->rc = crypto_pwhash_argon2id_str(c->str, c->pw, c->pw_len, c->ops,
                                           c->mem) == 0
                    ? VELO_SODIUMLANG_OK
                    : VELO_SODIUMLANG_MISUSE;
        break;
    case VELO_SODIUMLANG_PW_VERIFY: {
        /* The prepare decoded the string: any other refusal is MISUSE. */
        int r = argon2id_verify(c->str, c->pw, c->pw_len);
        c->rc = r == ARGON2_OK                ? VELO_SODIUMLANG_OK
                : r == ARGON2_VERIFY_MISMATCH ? VELO_SODIUMLANG_PASSWORD
                : r == ARGON2_DECODING_FAIL   ? VELO_SODIUMLANG_BAD_HASH
                                              : VELO_SODIUMLANG_MISUSE;
        break;
    }
    case VELO_SODIUMLANG_PW_DERIVE:
        c->rc = crypto_pwhash(c->key, KEY_BYTES, c->pw, c->pw_len, c->salt,
                              c->ops, c->mem, crypto_pwhash_ALG_ARGON2ID13) == 0
                    ? VELO_SODIUMLANG_OK
                    : VELO_SODIUMLANG_MISUSE;
        break;
    }
}

void
velo_sodiumlang_pwhash_free(void *ctx)
{
    pw_ctx_t *c = ctx;
    if (c == NULL) {
        return;
    }
    if (c->pw != NULL) {
        velo_secure_zero(c->pw, c->pw_len);
        free(c->pw);
    }
    velo_secure_zero(c->key, sizeof c->key);
    velo_secure_zero(c, sizeof *c);
    free(c);
}

int64_t
velo_sodiumlang_pwhash_status(const void *ctx)
{
    const pw_ctx_t *c = ctx;
    return c != NULL ? c->rc : VELO_SODIUMLANG_MISUSE;
}

const char *
velo_sodiumlang_pwhash_text(const void *ctx, size_t *len)
{
    const pw_ctx_t *c = ctx;
    bool ok = c != NULL && c->kind == VELO_SODIUMLANG_PW_HASH &&
              c->rc == VELO_SODIUMLANG_OK;
    *len = ok ? strlen(c->str) : 0;
    return ok ? c->str : "";
}

const unsigned char *
velo_sodiumlang_pwhash_key(const void *ctx)
{
    const pw_ctx_t *c = ctx;
    return c != NULL && c->kind == VELO_SODIUMLANG_PW_DERIVE &&
                   c->rc == VELO_SODIUMLANG_OK
               ? c->key
               : NULL;
}

/* Run a context in place: what a call that is not at a park site does. */
static void
run_in_place(void *ctx)
{
    if (ctx != NULL && !((velo_lang_offload_head_t *)ctx)->done) {
        velo_sodiumlang_pwhash_body(NULL, ctx);
    }
}

/* ---------------------------------------------- the emitted C's rows --- */

void *
velo_sodiumlang_pwhash_str_prepare(struct velo_cgstr *pw, int64_t ops,
                                   int64_t mem, velo_error_code_t *velo__err)
{
    size_t n;
    const unsigned char *p = str_span(pw, &n);
    void *c = velo_sodiumlang_pwhash_prepare_span(VELO_SODIUMLANG_PW_HASH, p, n,
                                                  NULL, 0, ops, mem);
    if (c == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
    }
    return c;
}

struct velo_cgstr *
velo_sodiumlang_pwhash_str_finish(velo_arena_t *velo__arena, void *ctx)
{
    size_t len;
    const char *t = velo_sodiumlang_pwhash_text(ctx, &len);
    velo_cgstr view = {t, (int64_t)len};
    return velo_cgstr_dup(velo__arena, &view);
}

struct velo_cgstr *
velo_sodiumlang_pwhash_str(velo_arena_t *velo__arena, struct velo_cgstr *pw,
                           int64_t ops, int64_t mem)
{
    velo_error_code_t err = VELO_SUCCESS;
    void *c = velo_sodiumlang_pwhash_str_prepare(pw, ops, mem, &err);
    run_in_place(c);
    struct velo_cgstr *s = velo_sodiumlang_pwhash_str_finish(velo__arena, c);
    velo_sodiumlang_pwhash_free(c);
    return s;
}

void *
velo_sodiumlang_pwhash_verify_prepare(struct velo_cgstr *h,
                                      struct velo_cgstr *pw,
                                      velo_error_code_t *velo__err)
{
    size_t hn;
    size_t n;
    const unsigned char *hs = str_span(h, &hn);
    const unsigned char *p = str_span(pw, &n);
    void *c = velo_sodiumlang_pwhash_prepare_span(VELO_SODIUMLANG_PW_VERIFY, p,
                                                  n, hs, hn, 0, 0);
    if (c == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
    }
    return c;
}

int64_t
velo_sodiumlang_pwhash_verify_finish(velo_arena_t *velo__arena, void *ctx)
{
    (void)velo__arena;
    return velo_sodiumlang_pwhash_status(ctx);
}

int64_t
velo_sodiumlang_pwhash_verify(struct velo_cgstr *h, struct velo_cgstr *pw)
{
    velo_error_code_t err = VELO_SUCCESS;
    void *c = velo_sodiumlang_pwhash_verify_prepare(h, pw, &err);
    run_in_place(c);
    int64_t rc = velo_sodiumlang_pwhash_status(c);
    velo_sodiumlang_pwhash_free(c);
    return rc;
}

void *
velo_sodiumlang_pwhash_derive_prepare(struct velo_cgstr *pw,
                                      struct velo_cgstr *salt, int64_t ops,
                                      int64_t mem, velo_error_code_t *velo__err)
{
    size_t sn;
    size_t n;
    const unsigned char *s = str_span(salt, &sn);
    const unsigned char *p = str_span(pw, &n);
    void *c = velo_sodiumlang_pwhash_prepare_span(VELO_SODIUMLANG_PW_DERIVE, p,
                                                  n, s, sn, ops, mem);
    if (c == NULL) {
        *velo__err = VELO_ERROR_OUT_OF_MEMORY;
    }
    return c;
}

struct velo_cgarray *
velo_sodiumlang_pwhash_derive_finish(velo_arena_t *velo__arena, void *ctx)
{
    const unsigned char *key = velo_sodiumlang_pwhash_key(ctx);
    /* A failure answers a one-byte array, which the module refuses. */
    int64_t n = key != NULL ? KEY_BYTES : 1;
    velo_error_code_t err = VELO_SUCCESS;
    struct velo_cgarray *k =
        velo_cgarray_new_sensitive(velo__arena, VELO_DTYPE_U8, &n, 1, &err);
    if (key != NULL && k != NULL && k->velo__data != NULL &&
        k->velo__count == KEY_BYTES) {
        memcpy(k->velo__data + k->velo__off, key, KEY_BYTES);
    }
    return k;
}

struct velo_cgarray *
velo_sodiumlang_pwhash_derive(velo_arena_t *velo__arena, struct velo_cgstr *pw,
                              struct velo_cgstr *salt, int64_t ops, int64_t mem)
{
    velo_error_code_t err = VELO_SUCCESS;
    void *c = velo_sodiumlang_pwhash_derive_prepare(pw, salt, ops, mem, &err);
    run_in_place(c);
    struct velo_cgarray *k =
        velo_sodiumlang_pwhash_derive_finish(velo__arena, c);
    velo_sodiumlang_pwhash_free(c);
    return k;
}

/* ---------------------------------------------------------------- kdf --- */

int64_t
velo_sodiumlang_kdf_span(const unsigned char *k, size_t k_len, int64_t id,
                         const unsigned char *ctx, size_t ctx_len,
                         unsigned char *out, size_t out_len)
{
    char context[crypto_kdf_CONTEXTBYTES];
    if (k == NULL || k_len != KEY_BYTES || id < 0 || ctx == NULL ||
        ctx_len != sizeof context || out == NULL ||
        out_len < crypto_kdf_BYTES_MIN || out_len > crypto_kdf_BYTES_MAX ||
        velo_sodium_core_init() != 0) {
        return VELO_SODIUMLANG_MISUSE;
    }
    memcpy(context, ctx, sizeof context);
    return crypto_kdf_derive_from_key(out, out_len, (uint64_t)id, context, k) ==
                   0
               ? VELO_SODIUMLANG_OK
               : VELO_SODIUMLANG_MISUSE;
}

/* An array's one span of bytes, or NULL (sodiumlang.c's key rule). */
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

int64_t
velo_sodiumlang_kdf(struct velo_cgarray *k, int64_t id, struct velo_cgstr *ctx,
                    struct velo_cgarray *out)
{
    size_t k_len;
    size_t ctx_len;
    size_t out_len;
    const unsigned char *kp = array_span(k, &k_len);
    const unsigned char *cp = str_span(ctx, &ctx_len);
    unsigned char *op = array_span(out, &out_len);
    return velo_sodiumlang_kdf_span(kp, k_len, id, cp, ctx_len, op, out_len);
}
