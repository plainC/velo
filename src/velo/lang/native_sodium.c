/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file native_sodium.c
 * @brief The VM's `sodium` module rows: each reaches the span form the
 *        emitted C's row reaches (velo/lang/sodiumlang.h), so both backends
 *        run one body.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/lang/array.h"
#include "velo/lang/cgoffload.h"   /* velo_lang_offload_head_t */
#include "velo/lang/dtype.h"       /* VELO_DTYPE_U8 */
#include "velo/lang/faultmsg.h"    /* VELO_LANG_FAULT_OOM */
#include "velo/lang/hashliblang.h" /* VELO_HASHLIBLANG_MAX_DIGEST */
#include "velo/lang/native.h"
#include "velo/lang/native_internal.h"
#include "velo/lang/sodiumlang.h"
#include "velo/lang/string.h"
#include "velo/lang/value.h"
#include "velo/types.h" /* VELO_ERROR_OUT_OF_MEMORY */

/* A key's bytes, or NULL (with @p *len 0) when the array is not one span of
 * bytes (sodiumlang.c's rule for the emitted C's array). */
static unsigned char *
key_span(const velo_lang_value_t *v, size_t *len)
{
    const struct velo_lang_array *a = v->as.array;
    *len = 0;
    if (a == NULL || a->data == NULL || a->dtype != VELO_DTYPE_U8 ||
        a->ndim != 1 || a->strides[0] != 1 || a->count == 0) {
        return NULL;
    }
    *len = a->count;
    return a->data + a->offset;
}

bool
nat_sodium_secret_array(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)n;
    int64_t len = a[0].as.i;
    struct velo_lang_array *arr =
        ctx->arrays != NULL
            ? velo_lang_array_new_sensitive(ctx->arrays, VELO_DTYPE_U8, &len, 1)
            : NULL;
    if (arr == NULL || arr->data == NULL) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    *out = velo_lang_array_value(arr);
    return true;
}

bool
nat_sodium_random_fill(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t len;
    unsigned char *p = key_span(&a[0], &len);
    *out = velo_lang_int(velo_sodiumlang_random_fill_span(p, len));
    return true;
}

bool
nat_sodium_copy_in(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t len;
    unsigned char *p = key_span(&a[0], &len);
    *out = velo_lang_int(
        velo_sodiumlang_copy_in_span(p, len, velo_lang_str_bytes(a[1].as.str),
                                     velo_lang_str_len(a[1].as.str)));
    return true;
}

bool
nat_sodium_copy_out(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t len;
    const unsigned char *p = key_span(&a[0], &len);
    struct velo_lang_string *s =
        nat_str_dup(ctx, p != NULL ? (const char *)p : "", len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_sodium_wipe(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t len;
    unsigned char *p = key_span(&a[0], &len);
    *out = velo_lang_int(velo_sodiumlang_wipe_span(p, len));
    return true;
}

/* A str argument's bytes (NULL, with @p *len 0, for the empty one). */
static const unsigned char *
str_span(const velo_lang_value_t *v, size_t *len)
{
    *len = v->as.str != NULL ? velo_lang_str_len(v->as.str) : 0;
    return *len > 0 ? (const unsigned char *)velo_lang_str_bytes(v->as.str)
                    : NULL;
}

/* Write @p v to a status array's first element (a misused one is left). */
static void
put_status(const velo_lang_value_t *st, int64_t v)
{
    struct velo_lang_array *a = st->as.array;
    if (a != NULL && a->data != NULL && a->dtype == VELO_DTYPE_I64 &&
        a->ndim == 1 && a->count >= 1) {
        memcpy(a->data + (size_t)a->offset * sizeof v, &v, sizeof v);
    }
}

/* Run @p op into a fresh string (sodiumlang.c's mint_op for the VM); a
 * failure answers "" with its status in @p st, when there is one. */
static bool
mint_op(velo_lang_native_ctx_t *ctx, const velo_sodiumlang_op_t *op,
        const velo_lang_value_t *st, velo_lang_value_t *out)
{
    size_t len;
    int64_t rc = velo_sodiumlang_plan(op, &len);
    if (rc != VELO_SODIUMLANG_OK) {
        len = 0;
    }
    char *buf = NULL;
    struct velo_lang_string *s =
        velo_lang_string_alloc(ctx->strings, len, &buf);
    if (s == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        return false;
    }
    if (rc == VELO_SODIUMLANG_OK) {
        rc = velo_sodiumlang_run(op, (unsigned char *)buf);
        if (rc != VELO_SODIUMLANG_OK) {
            s = velo_lang_string_alloc(ctx->strings, 0, &buf);
            if (s == NULL) {
                ctx->error = VELO_ERROR_OUT_OF_MEMORY;
                nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
                return false;
            }
        }
    }
    if (st != NULL) {
        put_status(st, rc);
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* A secret-key op over the key array @p k and the str @p in. */
static velo_sodiumlang_op_t
key_op(velo_sodiumlang_kind_t kind, const velo_lang_value_t *k,
       const velo_lang_value_t *in)
{
    velo_sodiumlang_op_t op = {.kind = kind};
    op.key = key_span(k, &op.key_len);
    if (in != NULL) {
        op.in = str_span(in, &op.in_len);
    }
    return op;
}

bool
nat_sodium_aead_encrypt(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op =
        key_op(VELO_SODIUMLANG_OP_AEAD_ENCRYPT, &a[0], &a[1]);
    op.ad = str_span(&a[2], &op.ad_len);
    return mint_op(ctx, &op, NULL, out);
}

bool
nat_sodium_aead_decrypt(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                        size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op =
        key_op(VELO_SODIUMLANG_OP_AEAD_DECRYPT, &a[0], &a[1]);
    op.ad = str_span(&a[2], &op.ad_len);
    return mint_op(ctx, &op, &a[3], out);
}

bool
nat_sodium_secretbox(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op =
        key_op(VELO_SODIUMLANG_OP_SECRETBOX, &a[0], &a[1]);
    return mint_op(ctx, &op, NULL, out);
}

bool
nat_sodium_secretbox_open(velo_lang_native_ctx_t *ctx,
                          const velo_lang_value_t *a, size_t n,
                          velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op =
        key_op(VELO_SODIUMLANG_OP_SECRETBOX_OPEN, &a[0], &a[1]);
    return mint_op(ctx, &op, &a[2], out);
}

bool
nat_sodium_sign_public(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op =
        key_op(VELO_SODIUMLANG_OP_SIGN_PUBLIC, &a[0], NULL);
    return mint_op(ctx, &op, NULL, out);
}

bool
nat_sodium_sign(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op =
        key_op(a[2].as.i != 0 ? VELO_SODIUMLANG_OP_SIGN_COMBINED
                              : VELO_SODIUMLANG_OP_SIGN,
               &a[0], &a[1]);
    return mint_op(ctx, &op, NULL, out);
}

bool
nat_sodium_verify(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                  size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t pk_len;
    size_t m_len;
    size_t sig_len;
    const unsigned char *pk = str_span(&a[0], &pk_len);
    const unsigned char *m = str_span(&a[1], &m_len);
    const unsigned char *sig = str_span(&a[2], &sig_len);
    *out = velo_lang_int(
        velo_sodiumlang_verify_span(pk, pk_len, m, m_len, sig, sig_len));
    return true;
}

bool
nat_sodium_open_signed(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op = {.kind = VELO_SODIUMLANG_OP_OPEN_SIGNED};
    op.key = str_span(&a[0], &op.key_len);
    op.in = str_span(&a[1], &op.in_len);
    return mint_op(ctx, &op, &a[2], out);
}

bool
nat_sodium_x25519_public(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op =
        key_op(VELO_SODIUMLANG_OP_X25519_PUBLIC, &a[0], NULL);
    return mint_op(ctx, &op, NULL, out);
}

bool
nat_sodium_seed_key(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t len;
    size_t seed_len;
    unsigned char *p = key_span(&a[1], &len);
    const unsigned char *seed = str_span(&a[2], &seed_len);
    *out = velo_lang_int(
        velo_sodiumlang_seed_key_span(a[0].as.i, p, len, seed, seed_len));
    return true;
}

bool
nat_sodium_public_ok(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t len;
    const unsigned char *pk = str_span(&a[0], &len);
    *out = velo_lang_int(velo_sodiumlang_public_ok_span(pk, len));
    return true;
}

bool
nat_sodium_box(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_BOX, &a[0], &a[1]);
    op.peer = str_span(&a[2], &op.peer_len);
    return mint_op(ctx, &op, NULL, out);
}

bool
nat_sodium_box_open(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                    size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op = key_op(VELO_SODIUMLANG_OP_BOX_OPEN, &a[0], &a[1]);
    op.peer = str_span(&a[2], &op.peer_len);
    return mint_op(ctx, &op, &a[3], out);
}

bool
nat_sodium_seal(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op = {.kind = VELO_SODIUMLANG_OP_SEAL};
    op.in = str_span(&a[0], &op.in_len);
    op.key = str_span(&a[1], &op.key_len);
    return mint_op(ctx, &op, NULL, out);
}

bool
nat_sodium_seal_open(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    velo_sodiumlang_op_t op =
        key_op(VELO_SODIUMLANG_OP_SEAL_OPEN, &a[0], &a[1]);
    return mint_op(ctx, &op, &a[2], out);
}

bool
nat_sodium_kx_session(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t rx_len;
    size_t tx_len;
    size_t k_len;
    size_t peer_len;
    unsigned char *rx = key_span(&a[1], &rx_len);
    unsigned char *tx = key_span(&a[2], &tx_len);
    const unsigned char *k = key_span(&a[3], &k_len);
    const unsigned char *peer = str_span(&a[4], &peer_len);
    *out = velo_lang_int(velo_sodiumlang_kx_span(
        a[0].as.i, rx, rx_len, tx, tx_len, k, k_len, peer, peer_len));
    return true;
}

bool
nat_sodium_pwhash_params(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t len;
    const unsigned char *s = str_span(&a[0], &len);
    int64_t p[3];
    int64_t rc = velo_sodiumlang_pwhash_params_span(s, len, p);
    struct velo_lang_array *arr = a[1].as.array;
    if (arr == NULL || arr->data == NULL || arr->dtype != VELO_DTYPE_I64 ||
        arr->ndim != 1 || arr->strides[0] != 1 || arr->count < 3) {
        rc = VELO_SODIUMLANG_MISUSE;
    } else {
        memcpy(arr->data + (size_t)arr->offset * sizeof p[0], p, sizeof p);
    }
    *out = velo_lang_int(rc);
    return true;
}

bool
nat_sodium_kdf(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
               size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t k_len;
    size_t c_len;
    size_t o_len;
    const unsigned char *k = key_span(&a[0], &k_len);
    const unsigned char *c = str_span(&a[2], &c_len);
    unsigned char *o = key_span(&a[3], &o_len);
    *out = velo_lang_int(
        velo_sodiumlang_kdf_span(k, k_len, a[1].as.i, c, c_len, o, o_len));
    return true;
}

/* ---- the Argon2 rows: prepare, run (here or on the pool), finish ---- */

static void *
nat_sodium_pwhash_str_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    size_t len;
    const unsigned char *pw = str_span(&a[0], &len);
    return velo_sodiumlang_pwhash_prepare_span(VELO_SODIUMLANG_PW_HASH, pw, len,
                                               NULL, 0, a[1].as.i, a[2].as.i);
}

static void *
nat_sodium_pwhash_verify_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    size_t extra_len;
    size_t pw_len;
    const unsigned char *h = str_span(&a[0], &extra_len);
    const unsigned char *pw = str_span(&a[1], &pw_len);
    return velo_sodiumlang_pwhash_prepare_span(VELO_SODIUMLANG_PW_VERIFY, pw,
                                               pw_len, h, extra_len, 0, 0);
}

static void *
nat_sodium_pwhash_derive_prepare(const velo_lang_value_t *a, size_t n)
{
    (void)n;
    size_t extra_len;
    size_t pw_len;
    const unsigned char *pw = str_span(&a[0], &pw_len);
    const unsigned char *salt = str_span(&a[1], &extra_len);
    return velo_sodiumlang_pwhash_prepare_span(VELO_SODIUMLANG_PW_DERIVE, pw,
                                               pw_len, salt, extra_len,
                                               a[2].as.i, a[3].as.i);
}

static bool
nat_sodium_pwhash_str_finish(velo_lang_native_ctx_t *ctx, void *octx,
                             velo_lang_value_t *out)
{
    size_t len;
    const char *t = velo_sodiumlang_pwhash_text(octx, &len);
    struct velo_lang_string *s = nat_str_dup(ctx, t, len);
    if (s == NULL) {
        return false;
    }
    *out = velo_lang_string_value(s);
    return true;
}

static bool
nat_sodium_pwhash_verify_finish(velo_lang_native_ctx_t *ctx, void *octx,
                                velo_lang_value_t *out)
{
    (void)ctx;
    *out = velo_lang_int(velo_sodiumlang_pwhash_status(octx));
    return true;
}

static bool
nat_sodium_pwhash_derive_finish(velo_lang_native_ctx_t *ctx, void *octx,
                                velo_lang_value_t *out)
{
    const unsigned char *key = velo_sodiumlang_pwhash_key(octx);
    /* A failure answers a one-byte array, which the module refuses. */
    int64_t len = key != NULL ? 32 : 1;
    struct velo_lang_array *arr =
        ctx->arrays != NULL
            ? velo_lang_array_new_sensitive(ctx->arrays, VELO_DTYPE_U8, &len, 1)
            : NULL;
    if (arr == NULL || arr->data == NULL) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    if (key != NULL) {
        memcpy(arr->data + arr->offset, key, 32);
    }
    *out = velo_lang_array_value(arr);
    return true;
}

/* A call that is not at a park site: the same steps, in place. A NULL
 * context (out of memory) is the OOM fault. */
static bool
nat_sodium_pwhash_in_place(velo_lang_native_ctx_t *ctx, void *octx,
                           bool (*finish)(velo_lang_native_ctx_t *, void *,
                                          velo_lang_value_t *),
                           velo_lang_value_t *out)
{
    if (octx == NULL) {
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        return false;
    }
    if (!((const velo_lang_offload_head_t *)octx)->done) {
        velo_sodiumlang_pwhash_body(NULL, octx);
    }
    bool ok = finish(ctx, octx, out);
    velo_sodiumlang_pwhash_free(octx);
    return ok;
}

bool
nat_sodium_pwhash_str(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                      size_t n, velo_lang_value_t *out)
{
    return nat_sodium_pwhash_in_place(ctx, nat_sodium_pwhash_str_prepare(a, n),
                                      nat_sodium_pwhash_str_finish, out);
}

bool
nat_sodium_pwhash_verify(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    return nat_sodium_pwhash_in_place(ctx,
                                      nat_sodium_pwhash_verify_prepare(a, n),
                                      nat_sodium_pwhash_verify_finish, out);
}

bool
nat_sodium_pwhash_derive(velo_lang_native_ctx_t *ctx,
                         const velo_lang_value_t *a, size_t n,
                         velo_lang_value_t *out)
{
    return nat_sodium_pwhash_in_place(ctx,
                                      nat_sodium_pwhash_derive_prepare(a, n),
                                      nat_sodium_pwhash_derive_finish, out);
}

#define NAT_SODIUM_PWHASH_OFFLOAD(fn)                                          \
    const velo_lang_offload_ops_t g_nat_sodium_##fn##_offload = {              \
        .prepare = nat_sodium_##fn##_prepare,                                  \
        .finish = nat_sodium_##fn##_finish,                                    \
        .body = velo_sodiumlang_pwhash_body,                                   \
        .free = velo_sodiumlang_pwhash_free,                                   \
        .cprepare = "velo_sodiumlang_" #fn "_prepare",                         \
        .cfinish = "velo_sodiumlang_" #fn "_finish",                           \
        .cbody = "velo_sodiumlang_pwhash_body",                                \
        .cfree = "velo_sodiumlang_pwhash_free"};

NAT_SODIUM_PWHASH_OFFLOAD(pwhash_str)
NAT_SODIUM_PWHASH_OFFLOAD(pwhash_verify)
NAT_SODIUM_PWHASH_OFFLOAD(pwhash_derive)

/* Write @p v to element @p i of an I64 status array (a misused one, or one
 * too short, is left). */
static void
put_at(const velo_lang_value_t *st, size_t i, int64_t v)
{
    struct velo_lang_array *a = st->as.array;
    if (a != NULL && a->data != NULL && a->dtype == VELO_DTYPE_I64 &&
        a->ndim == 1 && a->strides[0] == 1 && a->count > i) {
        memcpy(a->data + (a->offset + i) * sizeof v, &v, sizeof v);
    }
}

/* A fresh string of @p len bytes for a row to fill; NULL (the OOM fault
 * set) when it cannot be made. */
static struct velo_lang_string *
string_of_len(velo_lang_native_ctx_t *ctx, size_t len, char **buf)
{
    struct velo_lang_string *s = velo_lang_string_alloc(ctx->strings, len, buf);
    if (s == NULL) {
        ctx->error = VELO_ERROR_OUT_OF_MEMORY;
        nat_fault_text(ctx, VELO_LANG_FAULT_OOM);
    }
    return s;
}

bool
nat_sodium_stream_init_push(velo_lang_native_ctx_t *ctx,
                            const velo_lang_value_t *a, size_t n,
                            velo_lang_value_t *out)
{
    (void)n;
    size_t k_len;
    size_t st_len;
    const unsigned char *k = key_span(&a[0], &k_len);
    unsigned char *st = key_span(&a[1], &st_len);
    unsigned char header[VELO_SODIUMLANG_STREAM_HEADER_BYTES];
    int64_t rc =
        velo_sodiumlang_stream_init_push_span(k, k_len, st, st_len, header);
    if (rc == VELO_SODIUMLANG_OK) {
        velo_lang_array_mark_move_only(a[1].as.array);
    }
    char *buf = NULL;
    size_t len = rc == VELO_SODIUMLANG_OK ? sizeof header : 0;
    struct velo_lang_string *s = string_of_len(ctx, len, &buf);
    if (s == NULL) {
        return false;
    }
    if (len > 0) {
        memcpy(buf, header, len);
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_sodium_stream_init_pull(velo_lang_native_ctx_t *ctx,
                            const velo_lang_value_t *a, size_t n,
                            velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t k_len;
    size_t st_len;
    size_t h_len;
    const unsigned char *k = key_span(&a[0], &k_len);
    unsigned char *st = key_span(&a[1], &st_len);
    const unsigned char *h = str_span(&a[2], &h_len);
    int64_t rc =
        velo_sodiumlang_stream_init_pull_span(k, k_len, st, st_len, h, h_len);
    if (rc == VELO_SODIUMLANG_OK) {
        velo_lang_array_mark_move_only(a[1].as.array);
    }
    *out = velo_lang_int(rc);
    return true;
}

bool
nat_sodium_stream_push(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t st_len;
    size_t m_len;
    size_t ad_len;
    unsigned char *st = key_span(&a[0], &st_len);
    const unsigned char *m = str_span(&a[1], &m_len);
    const unsigned char *ad = str_span(&a[2], &ad_len);
    char *buf = NULL;
    struct velo_lang_string *s =
        string_of_len(ctx, m_len + VELO_SODIUMLANG_STREAM_ABYTES, &buf);
    if (s == NULL) {
        return false;
    }
    int64_t rc = velo_sodiumlang_stream_push_span(
        st, st_len, m, m_len, ad, ad_len, a[3].as.i, (unsigned char *)buf);
    put_at(&a[4], 0, rc);
    if (rc != VELO_SODIUMLANG_OK) {
        s = string_of_len(ctx, 0, &buf);
        if (s == NULL) {
            return false;
        }
    }
    *out = velo_lang_string_value(s);
    return true;
}

bool
nat_sodium_stream_pull(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                       size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t st_len;
    size_t c_len;
    size_t ad_len;
    unsigned char *st = key_span(&a[0], &st_len);
    const unsigned char *c = str_span(&a[1], &c_len);
    const unsigned char *ad = str_span(&a[2], &ad_len);
    size_t len = c_len >= VELO_SODIUMLANG_STREAM_ABYTES
                     ? c_len - VELO_SODIUMLANG_STREAM_ABYTES
                     : 0;
    char *buf = NULL;
    struct velo_lang_string *s = string_of_len(ctx, len, &buf);
    if (s == NULL) {
        return false;
    }
    int64_t final = 0;
    int64_t rc = velo_sodiumlang_stream_pull_span(
        st, st_len, c, c_len, ad, ad_len, (unsigned char *)buf, &final);
    put_at(&a[3], 0, rc);
    put_at(&a[3], 1, final);
    if (rc != VELO_SODIUMLANG_OK) {
        s = string_of_len(ctx, 0, &buf);
        if (s == NULL) {
            return false;
        }
    }
    *out = velo_lang_string_value(s);
    return true;
}

/* ---- generichash keyed by a SecretKey (DEC-SODIUM-17) ---- */

bool
nat_sodium_gh_init(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                   size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t k_len;
    size_t st_len;
    const unsigned char *k = key_span(&a[0], &k_len);
    unsigned char *st = key_span(&a[2], &st_len);
    *out = velo_lang_int(velo_sodiumlang_gh_init_span(k, k_len, a[1].as.i, st,
                                                      st_len, a[3].as.i));
    return true;
}

bool
nat_sodium_gh_update(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)ctx;
    (void)n;
    size_t st_len;
    size_t m_len;
    unsigned char *st = key_span(&a[0], &st_len);
    const unsigned char *m = str_span(&a[1], &m_len);
    *out = velo_lang_int(velo_sodiumlang_gh_update_span(st, st_len, m, m_len));
    return true;
}

bool
nat_sodium_gh_digest(velo_lang_native_ctx_t *ctx, const velo_lang_value_t *a,
                     size_t n, velo_lang_value_t *out)
{
    (void)n;
    size_t st_len;
    unsigned char d[VELO_HASHLIBLANG_MAX_DIGEST];
    const unsigned char *st = key_span(&a[0], &st_len);
    int64_t len = velo_sodiumlang_gh_digest_span(st, st_len, a[1].as.i, d);
    char *buf = NULL;
    size_t got = len > 0 ? (size_t)len : 0;
    struct velo_lang_string *s = string_of_len(ctx, got, &buf);
    if (s == NULL) {
        return false;
    }
    if (got > 0) {
        memcpy(buf, d, got);
    }
    *out = velo_lang_string_value(s);
    return true;
}
