/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_lang_codegen_sodium.c
 * @brief The `sodium` stdlib module (docs/sodium-design.md): both backends
 *        answer the ABSOLUTE text below (tests/lang_cases/codegen/
 *        191_sodium_keys.velo spells each case). S2: SecretKey over a
 *        SENSITIVE array, whose bytes stay whole wherever the key lives on
 *        (the arena and the VM zero them only once they are given back:
 *        test_arena_sensitive.c), its wipe fault, and the refusals that
 *        keep its bytes in the module.
 *
 * One of the test_lang_codegen_* binaries: the shared harness is
 * lang_codegen_harness.c.
 */

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/arena.h"
#include "velo/core/thread.h" /* velo_thread_sleep_ns */
#include "velo/lang/array.h"
#include "velo/lang/cgarray.h"
#include "velo/lang/cgoffload.h" /* velo_lang_offload_head_t */
#include "velo/lang/dtype.h"
#include "velo/lang/hashliblang.h"
#include "velo/lang/loader.h"
#include "velo/lang/sodiumlang.h"
#include "velo/lang/stdlib.h"
#include "velo/offload.h" /* velo_offload_helpers_started */

#include "lang_codegen_harness.h"
#include "test_helpers.h" /* setenv, unsetenv */
#include "test_velo_load.h"
#include "unity.h"

/* Are the @p n bytes at @p p all zero? Reads reclaimed arena bytes too. */
static bool
all_zero(unsigned char *p, size_t n)
{
    VELO_ARENA_UNPOISON(p, n);
    for (size_t i = 0; i < n; i++) {
        if (p[i] != 0) {
            return false;
        }
    }
    return true;
}

/* The VM's pool zeroes a sensitive array's block before it frees it. The
 * freed block is looked at through the allocator handing the same block
 * straight back (glibc does, for a block this size); where it does not,
 * under ASan's quarantine, or with MSVC's debug CRT refilling it, there is
 * nothing to look at and the case only checks the marks. Past the block's first
 * 64 bytes: the allocator's own bookkeeping lands there. */
void
test_vm_sensitive_array_wiped_when_freed(void)
{
    velo_lang_array_pool_t pool = {0};
    int64_t n = 8192;
    struct velo_lang_array *k =
        velo_lang_array_new_sensitive(&pool, VELO_DTYPE_U8, &n, 1);
    TEST_ASSERT_NOT_NULL(k);
    TEST_ASSERT_TRUE(k->sensitive);
    memset(k->data, 0xa5, (size_t)n);
    struct velo_lang_array *c = velo_lang_array_copy(&pool, k);
    TEST_ASSERT_NOT_NULL(c);
    TEST_ASSERT_TRUE(c->sensitive);
    TEST_ASSERT_EQUAL_HEX8(0xa5, c->data[100]);
    int64_t plain_n = 16;
    struct velo_lang_array *p =
        velo_lang_array_new(&pool, VELO_DTYPE_U8, &plain_n, 1);
    TEST_ASSERT_FALSE(p->sensitive);
    size_t mark = pool.count; /* keep k, c and p */
    struct velo_lang_array *d =
        velo_lang_array_new_sensitive(&pool, VELO_DTYPE_U8, &n, 1);
    memset(d->data, 0x5a, (size_t)n);
    void *block = d->block;
    velo_lang_array_pool_rewind(&pool, mark);
    TEST_ASSERT_EQUAL_HEX8(0xa5, k->data[100]);
    TEST_ASSERT_EQUAL_HEX8(0xa5, c->data[100]);
#if !VELO_ARENA_ASAN && !defined(_MSC_VER)
    unsigned char *again = malloc((size_t)n + VELO_ARRAY_ALIGN);
    TEST_ASSERT_NOT_NULL(again);
    bool looked = (void *)again == block;
    if (looked) {
        TEST_ASSERT_TRUE(all_zero(again + 64, (size_t)n - 64));
    }
    free(again);
#else
    (void)block;
    /* ASan's quarantine keeps the block; MSVC's debug CRT refills it. */
    bool looked = false;
#endif
    velo_lang_array_pool_free(&pool);
    if (!looked) {
        TEST_IGNORE_MESSAGE("the allocator did not hand the freed block back");
    }
}

/* Natively, the crossing copy of a sensitive array is a sensitive span of
 * the destination arena: its reset zeroes the copy, the source's keeps. */
void
test_native_sensitive_copy_is_a_span(void)
{
    velo_arena_t src;
    velo_arena_t dst;
    velo_arena_init(&src, 256);
    velo_arena_init(&dst, 256);
    int64_t n = 32;
    velo_error_code_t err = VELO_SUCCESS;
    velo_cgarray *k =
        velo_cgarray_new_sensitive(&src, VELO_DTYPE_U8, &n, 1, &err);
    TEST_ASSERT_EQUAL_INT(VELO_SUCCESS, err);
    TEST_ASSERT_EQUAL_INT64(1, k->velo__sensitive);
    memset(k->velo__data, 0x3c, 32);
    velo_cgarray *c = velo_cgarray_copy(&dst, VELO_DTYPE_U8, k);
    TEST_ASSERT_EQUAL_INT64(1, c->velo__sensitive);
    TEST_ASSERT_EQUAL_HEX8(0x3c, c->velo__data[31]);
    velo_cgarray *plain = velo_cgarray_new(&dst, VELO_DTYPE_U8, &n, 1, &err);
    TEST_ASSERT_EQUAL_INT64(0, plain->velo__sensitive);
    memset(plain->velo__data, 0x77, 32);
    /* the descriptors are reclaimed with their bytes: keep the blocks */
    unsigned char *cb = c->velo__data;
    unsigned char *pb = plain->velo__data;
    unsigned char *kb = k->velo__data;
    velo_arena_reset(&dst);
    TEST_ASSERT_TRUE(all_zero(cb, 32));
    VELO_ARENA_UNPOISON(pb, 32); /* reclaimed, not wiped */
    TEST_ASSERT_EQUAL_HEX8(0x77, pb[0]);
    TEST_ASSERT_EQUAL_HEX8(0x3c, kb[0]);
    velo_arena_fini(&dst);
    velo_arena_reset(&src);
    TEST_ASSERT_TRUE(all_zero(kb, 32));
    velo_arena_fini(&src);
}

/* @p hex's bytes into @p out (lowercase, two digits a byte). */
static size_t
unhex(const char *hex, unsigned char *out)
{
    size_t n = strlen(hex) / 2;
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        TEST_ASSERT_EQUAL_INT(1, sscanf(hex + 2 * i, "%2x", &v));
        out[i] = (unsigned char)v;
    }
    return n;
}

/* Run @p op and compare its answer to @p want_hex. */
static void
assert_op_answers(const velo_sodiumlang_op_t *op, const char *want_hex)
{
    unsigned char want[512];
    size_t want_len = unhex(want_hex, want);
    size_t len = 0;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK, velo_sodiumlang_plan(op, &len));
    TEST_ASSERT_EQUAL_size_t(want_len, len);
    unsigned char got[512];
    TEST_ASSERT_TRUE(len <= sizeof got);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK, velo_sodiumlang_run(op, got));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, len);
}

/* The rows' bodies with the nonce the velo surface never takes: the
 * draft-irtf-cfrg-xchacha-03 A.3.1 AEAD vector, a secretbox PyNaCl 1.5.0
 * sealed, RFC 8032 test 1's public key and signature. */
void
test_sodiumlang_known_answers(void)
{
    static const char pt[] =
        "Ladies and Gentlemen of the class of '99: If I could offer you only "
        "one tip for the future, sunscreen would be it.";
    unsigned char key[32];
    unsigned char nonce[24];
    unsigned char ad[12];
    unhex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f",
          key);
    unhex("404142434445464748494a4b4c4d4e4f5051525354555657", nonce);
    unhex("50515253c0c1c2c3c4c5c6c7", ad);
    velo_sodiumlang_op_t op = {VELO_SODIUMLANG_OP_AEAD_ENCRYPT,
                               key,
                               32,
                               (const unsigned char *)pt,
                               strlen(pt),
                               ad,
                               sizeof ad,
                               nonce};
    assert_op_answers(
        &op, "404142434445464748494a4b4c4d4e4f5051525354555657"
             "bd6d179d3e83d43b9576579493c0e939572a1700252bfaccbed2902c21396cbb"
             "731c7f1b0b4aa6440bf3a82f4eda7e39ae64c6708c54c216cb96b72e1213b452"
             "2f8c9ba40db5d945b11b69b982c1bb9e3f3fac2bc369488f76b2383565d3fff9"
             "21f9664c97637da9768812f615c68b13b52ec0875924c1c7987947deafd8780a"
             "cf49");

    for (int i = 0; i < 32; i++) {
        key[i] = (unsigned char)(100 + i);
    }
    for (int i = 0; i < 24; i++) {
        nonce[i] = (unsigned char)i;
    }
    static const char hello[] = "hello secretbox";
    velo_sodiumlang_op_t box = {VELO_SODIUMLANG_OP_SECRETBOX,
                                key,
                                32,
                                (const unsigned char *)hello,
                                strlen(hello),
                                NULL,
                                0,
                                nonce};
    assert_op_answers(
        &box, "000102030405060708090a0b0c0d0e0f1011121314151617"
              "2f7672c8ee9f2499324a8bb4ae784f6ada5b6d709a1c45cfa73f22e1678a39");

    unsigned char seed[32];
    unhex("9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
          seed);
    velo_sodiumlang_op_t pub = {
        VELO_SODIUMLANG_OP_SIGN_PUBLIC, seed, 32, NULL, 0, NULL, 0, NULL};
    assert_op_answers(
        &pub,
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
    velo_sodiumlang_op_t sig = {
        VELO_SODIUMLANG_OP_SIGN, seed, 32, NULL, 0, NULL, 0, NULL};
    assert_op_answers(
        &sig, "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901"
              "555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a1"
              "00b");
}

/* What the module never passes is refused before libsodium sees it: a key
 * of the wrong size (sodium_misuse would abort), an input under its
 * overhead; a failed open leaves no plaintext behind. */
void
test_sodiumlang_refuses_misuse(void)
{
    unsigned char key[33] = {0};
    unsigned char out[64];
    size_t len = 7;
    velo_sodiumlang_op_t op = {
        VELO_SODIUMLANG_OP_AEAD_ENCRYPT, key, 31, NULL, 0, NULL, 0, NULL};
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_MISUSE,
                            velo_sodiumlang_plan(&op, &len));
    TEST_ASSERT_EQUAL_size_t(0, len);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_MISUSE,
                            velo_sodiumlang_run(&op, out));
    op.key_len = 33;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_MISUSE,
                            velo_sodiumlang_plan(&op, &len));
    op.key = NULL;
    op.key_len = 32;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_MISUSE,
                            velo_sodiumlang_plan(&op, &len));
    op.key = key;
    op.kind = VELO_SODIUMLANG_OP_AEAD_DECRYPT;
    op.in = out;
    op.in_len = 39;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_TOO_SHORT,
                            velo_sodiumlang_plan(&op, &len));
    op.kind = VELO_SODIUMLANG_OP_OPEN_SIGNED;
    op.in_len = 64;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            velo_sodiumlang_plan(&op, &len));
    op.in_len = 63;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_TOO_SHORT,
                            velo_sodiumlang_plan(&op, &len));
    /* 48 bytes that do not open: the 8 bytes out holds come back zeroed.
     * secretbox's open refuses before it writes them, so the zeroes are
     * velo_sodiumlang_run's (AEAD's decrypt zeroes them itself). */
    memset(out, 0xee, sizeof out);
    op.in_len = 48;
    unsigned char pt[8];
    const velo_sodiumlang_kind_t opens[] = {VELO_SODIUMLANG_OP_AEAD_DECRYPT,
                                            VELO_SODIUMLANG_OP_SECRETBOX_OPEN};
    for (size_t i = 0; i < 2; i++) {
        op.kind = opens[i];
        memset(pt, 0x77, sizeof pt);
        TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                                velo_sodiumlang_plan(&op, &len));
        TEST_ASSERT_EQUAL_size_t(8, len);
        TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_FORGED,
                                velo_sodiumlang_run(&op, pt));
        TEST_ASSERT_TRUE(all_zero(pt, sizeof pt));
    }
    unsigned char pk[32] = {0};
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        velo_sodiumlang_verify_span(pk, 31, NULL, 0, out, 64));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_BAD_SIGNATURE,
        velo_sodiumlang_verify_span(pk, 32, NULL, 0, out, 63));
    TEST_ASSERT_EQUAL_INT64(1, velo_sodiumlang_compare_span(NULL, 0, NULL, 0));
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_compare_span(key, 1, key, 2));
}

/* Box, seed and kx bodies: RFC 7748 section 6.1's X25519 keys; a box, the
 * seeded keys and the kx session keys PyNaCl 1.5.0 derived from them. */
void
test_sodiumlang_box_known_answers(void)
{
    unsigned char ask[32];
    unsigned char bsk[32];
    unsigned char apk[32];
    unsigned char bpk[32];
    unsigned char nonce[24];
    unhex("77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a",
          ask);
    unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb",
          bsk);
    unhex("8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a",
          apk);
    unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f",
          bpk);
    for (int i = 0; i < 24; i++) {
        nonce[i] = (unsigned char)i;
    }
    velo_sodiumlang_op_t pub = {
        .kind = VELO_SODIUMLANG_OP_X25519_PUBLIC, .key = bsk, .key_len = 32};
    assert_op_answers(
        &pub,
        "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
    static const char hello[] = "hello box";
    velo_sodiumlang_op_t box = {.kind = VELO_SODIUMLANG_OP_BOX,
                                .key = ask,
                                .key_len = 32,
                                .in = (const unsigned char *)hello,
                                .in_len = strlen(hello),
                                .nonce = nonce,
                                .peer = bpk,
                                .peer_len = 32};
    static const char boxed[] =
        "000102030405060708090a0b0c0d0e0f1011121314151617"
        "9fc2186f7e83511c2e02d50b3f4879fe6d2b3cc97456371238";
    assert_op_answers(&box, boxed);
    unsigned char ct[64];
    size_t ct_len = unhex(boxed, ct);
    velo_sodiumlang_op_t open = {.kind = VELO_SODIUMLANG_OP_BOX_OPEN,
                                 .key = bsk,
                                 .key_len = 32,
                                 .in = ct,
                                 .in_len = ct_len,
                                 .peer = apk,
                                 .peer_len = 32};
    assert_op_answers(&open, "68656c6c6f20626f78");

    unsigned char seed[32];
    unsigned char sk[32];
    unsigned char want[32];
    for (int i = 0; i < 32; i++) {
        seed[i] = (unsigned char)i;
    }
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_seed_key_span(
                                   VELO_SODIUMLANG_SEED_BOX, sk, 32, seed, 32));
    unhex("3d94eea49c580aef816935762be049559d6d1440dede12e6a125f1841fff8e6f",
          want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, sk, 32);
    unsigned char csk[32];
    unsigned char ssk[32];
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_seed_key_span(
                                   VELO_SODIUMLANG_SEED_KX, csk, 32, seed, 32));
    unhex("cb2f5160fc1f7e05a55ef49d340b48da2e5a78099d53393351cd579dd42503d6",
          want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, csk, 32);
    for (int i = 0; i < 32; i++) {
        seed[i] = (unsigned char)(32 + i);
    }
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_seed_key_span(
                                   VELO_SODIUMLANG_SEED_KX, ssk, 32, seed, 32));
    unsigned char cpk[32];
    unsigned char spk[32];
    pub.key = csk;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK, velo_sodiumlang_run(&pub, cpk));
    pub.key = ssk;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK, velo_sodiumlang_run(&pub, spk));
    unsigned char rx[32];
    unsigned char tx[32];
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_OK,
        velo_sodiumlang_kx_span(0, rx, 32, tx, 32, csk, 32, spk, 32));
    unhex("59f8af2a2061b2e35fd1cbfb708efd27a85c9924e6b83932e8a67c901a9998cb",
          want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, rx, 32);
    unhex("17821f6861b0f9ac897981c01cca46b711a0afd09010d3694895333903865af2",
          want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, tx, 32);
    unsigned char srx[32];
    unsigned char stx[32];
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_OK,
        velo_sodiumlang_kx_span(1, srx, 32, stx, 32, ssk, 32, cpk, 32));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(tx, srx, 32);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(rx, stx, 32);
}

/* The public keys of small order are refused at import; a sealed box opens
 * only under its key; what the module never passes is refused; a key
 * exchange with a refused key leaves no key behind. */
void
test_sodiumlang_box_refuses_misuse(void)
{
    unsigned char pk[32] = {0};
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_public_ok_span(pk, 32));
    pk[0] = 1;
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_public_ok_span(pk, 32));
    unhex("e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800",
          pk);
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_public_ok_span(pk, 32));
    unsigned char good[32];
    unhex("de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f",
          good);
    TEST_ASSERT_EQUAL_INT64(1, velo_sodiumlang_public_ok_span(good, 32));
    /* A second name of a good key: bit 255 set. */
    good[31] |= 0x80;
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_public_ok_span(good, 32));
    good[31] &= 0x7f;
    /* u = p + 2, the point 2's second name; u = p - 2, canonical (p - 1 is
     * of small order). */
    unsigned char u[32];
    memset(u, 0xff, sizeof u);
    u[0] = 0xef;
    u[31] = 0x7f;
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_public_ok_span(u, 32));
    u[0] = 0xeb;
    TEST_ASSERT_EQUAL_INT64(1, velo_sodiumlang_public_ok_span(u, 32));
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_public_ok_span(good, 31));
    TEST_ASSERT_EQUAL_INT64(0, velo_sodiumlang_public_ok_span(NULL, 32));

    unsigned char bsk[32];
    unhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb",
          bsk);
    static const char msg[] = "sealed";
    velo_sodiumlang_op_t seal = {.kind = VELO_SODIUMLANG_OP_SEAL,
                                 .key = good,
                                 .key_len = 32,
                                 .in = (const unsigned char *)msg,
                                 .in_len = strlen(msg)};
    size_t len = 0;
    unsigned char sb[64];
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            velo_sodiumlang_plan(&seal, &len));
    TEST_ASSERT_EQUAL_size_t(48 + strlen(msg), len);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK, velo_sodiumlang_run(&seal, sb));
    velo_sodiumlang_op_t open = {.kind = VELO_SODIUMLANG_OP_SEAL_OPEN,
                                 .key = bsk,
                                 .key_len = 32,
                                 .in = sb,
                                 .in_len = len};
    unsigned char pt[16];
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK, velo_sodiumlang_run(&open, pt));
    TEST_ASSERT_EQUAL_MEMORY(msg, pt, strlen(msg));
    sb[len - 1] ^= 1;
    memset(pt, 0x77, sizeof pt);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_FORGED,
                            velo_sodiumlang_run(&open, pt));
    TEST_ASSERT_TRUE(all_zero(pt, strlen(msg)));
    open.in_len = 47;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_TOO_SHORT,
                            velo_sodiumlang_plan(&open, &len));

    velo_sodiumlang_op_t box = {.kind = VELO_SODIUMLANG_OP_BOX,
                                .key = bsk,
                                .key_len = 32,
                                .peer = NULL,
                                .peer_len = 32};
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_MISUSE,
                            velo_sodiumlang_plan(&box, &len));
    box.peer = good;
    box.peer_len = 31;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_MISUSE,
                            velo_sodiumlang_plan(&box, &len));
    box.kind = VELO_SODIUMLANG_OP_BOX_OPEN;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_MISUSE,
                            velo_sodiumlang_plan(&box, &len));

    unsigned char seed[32] = {0};
    unsigned char sk[32];
    TEST_ASSERT_EQUAL_INT64(-1,
                            velo_sodiumlang_seed_key_span(7, sk, 32, seed, 32));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_sodiumlang_seed_key_span(VELO_SODIUMLANG_SEED_BOX, sk, 32,
                                          seed, 31));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_sodiumlang_seed_key_span(VELO_SODIUMLANG_SEED_KX, NULL, 0,
                                          seed, 32));

    unsigned char rx[32];
    unsigned char tx[32];
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        velo_sodiumlang_kx_span(0, rx, 32, rx, 32, bsk, 32, good, 32));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        velo_sodiumlang_kx_span(0, rx, 32, tx, 32, bsk, 32, good, 31));
    memset(rx, 0x77, sizeof rx);
    memset(tx, 0x77, sizeof tx);
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_BAD_KEY,
        velo_sodiumlang_kx_span(1, rx, 32, tx, 32, bsk, 32, pk, 32));
    TEST_ASSERT_TRUE(all_zero(rx, sizeof rx));
    TEST_ASSERT_TRUE(all_zero(tx, sizeof tx));
}

/* PyNaCl 1.5.0's argon2id.str(b"correct horse", 2, 8 MiB). */
static const char k_pynacl_hash[] =
    "$argon2id$v=19$m=8192,t=2,p=1$B/vuHdHtNRwwNfWoAwW9Vw$"
    "Yg3FkiD7FU8ZGzgkr829c/9QYdaAgVR0q3YrToJw0FQ";

/* Prepare, run in place and free one Argon2 call; its status. The derived
 * key, when @p key is not NULL, lands there. */
static int64_t
pwhash_run(int64_t kind, const char *pw, const unsigned char *extra,
           size_t extra_len, int64_t ops, int64_t mem, unsigned char *key)
{
    void *c = velo_sodiumlang_pwhash_prepare_span(
        kind, (const unsigned char *)pw, strlen(pw), extra, extra_len, ops,
        mem);
    TEST_ASSERT_NOT_NULL(c);
    if (!((velo_lang_offload_head_t *)c)->done) {
        velo_sodiumlang_pwhash_body(NULL, c);
    }
    int64_t rc = velo_sodiumlang_pwhash_status(c);
    if (key != NULL && velo_sodiumlang_pwhash_key(c) != NULL) {
        memcpy(key, velo_sodiumlang_pwhash_key(c), 32);
    }
    velo_sodiumlang_pwhash_free(c);
    return rc;
}

/* Argon2id keys PyNaCl 1.5.0's argon2id.kdf derives, a PyNaCl stored hash
 * verified, a stored hash made and read back, and kdf subkeys Python's
 * hashlib.blake2b(key=, salt=, person=) derives. */
void
test_sodiumlang_pwhash_known_answers(void)
{
    unsigned char key[32];
    unsigned char want[64];
    unsigned char salt[16] = {0};
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_OK,
        pwhash_run(VELO_SODIUMLANG_PW_DERIVE, "", salt, 16, 1, 8192, key));
    unhex("cfa0d2d242da6703d311d7eefc922e39cc60c9f4ec93a67d20995be541a06be4",
          want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, key, 32);
    for (int i = 0; i < 16; i++) {
        salt[i] = (unsigned char)i;
    }
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            pwhash_run(VELO_SODIUMLANG_PW_DERIVE,
                                       "p\xc3\xa4ssword", salt, 16, 3, 1048576,
                                       key));
    unhex("f822b6ba0406645a1461e283b5c7addd12493c6dd3ee73310e96f16b70e412e3",
          want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, key, 32);

    const unsigned char *py = (const unsigned char *)k_pynacl_hash;
    size_t py_len = strlen(k_pynacl_hash);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            pwhash_run(VELO_SODIUMLANG_PW_VERIFY,
                                       "correct horse", py, py_len, 0, 0,
                                       NULL));
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_PASSWORD,
                            pwhash_run(VELO_SODIUMLANG_PW_VERIFY,
                                       "correct hors", py, py_len, 0, 0, NULL));
    int64_t p[3];
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            velo_sodiumlang_pwhash_params_span(py, py_len, p));
    TEST_ASSERT_EQUAL_INT64(8388608, p[0]);
    TEST_ASSERT_EQUAL_INT64(2, p[1]);
    TEST_ASSERT_EQUAL_INT64(1, p[2]);

    void *c = velo_sodiumlang_pwhash_prepare_span(VELO_SODIUMLANG_PW_HASH,
                                                  (const unsigned char *)"pw",
                                                  2, NULL, 0, 1, 8192);
    TEST_ASSERT_NOT_NULL(c);
    velo_sodiumlang_pwhash_body(NULL, c);
    size_t len = 0;
    char stored[128];
    const char *t = velo_sodiumlang_pwhash_text(c, &len);
    TEST_ASSERT_TRUE(len > 0 && len < sizeof stored);
    memcpy(stored, t, len + 1);
    velo_sodiumlang_pwhash_free(c);
    TEST_ASSERT_EQUAL_STRING_LEN("$argon2id$v=19$m=8,t=1,p=1$", stored, 27);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            pwhash_run(VELO_SODIUMLANG_PW_VERIFY, "pw",
                                       (const unsigned char *)stored, len, 0, 0,
                                       NULL));

    static const unsigned char master[] = "0123456789abcdef0123456789abcdef";
    unsigned char sub[64];
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_OK,
        velo_sodiumlang_kdf_span(
            master, 32, 1, (const unsigned char *)"messages", 8, sub, 32));
    unhex("3be5cb99a475e54eeeac571fb89a25745bb0f6412e5cc3276f3fd94b0933d95f",
          want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, sub, 32);
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_OK,
        velo_sodiumlang_kdf_span(
            master, 32, 0, (const unsigned char *)"__auth__", 8, sub, 16));
    unhex("51e01dbe40a3b13545537cf287cad0cb", want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, sub, 16);
}

/* A stored hash that is not Argon2id v19's, over 127 bytes or holding a
 * NUL is refused by the parse without running Argon2; limits outside
 * libsodium's, a salt of another size and a kdf the module never asks for
 * are answered MISUSE in the prepare, and nothing is written. */
void
test_sodiumlang_pwhash_refuses_misuse(void)
{
    static const char *const bad[] = {
        "",
        "junk",
        "$argon2i$v=19$m=8192,t=3,p=1$DKcGWsYPi5LZvL/vLOiIHA$"
        "RsL9JvIIMDyhZV2vBpt2ZhSnrOyJoj5SrUQVqF+5z8I",
        "$argon2id$v=16$m=8192,t=2,p=1$B/vuHdHtNRwwNfWoAwW9Vw$"
        "Yg3FkiD7FU8ZGzgkr829c/9QYdaAgVR0q3YrToJw0FQ",
        "$argon2id$v=19$m=8192,t=0,p=1$B/vuHdHtNRwwNfWoAwW9Vw$"
        "Yg3FkiD7FU8ZGzgkr829c/9QYdaAgVR0q3YrToJw0FQ",
        "$argon2id$v=19$m=99999999999,t=2,p=1$B/vuHdHtNRwwNfWoAwW9Vw$"
        "Yg3FkiD7FU8ZGzgkr829c/9QYdaAgVR0q3YrToJw0FQ"};
    int64_t p[3];
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        p[0] = p[1] = p[2] = 7;
        TEST_ASSERT_EQUAL_INT64_MESSAGE(
            VELO_SODIUMLANG_BAD_HASH,
            velo_sodiumlang_pwhash_params_span((const unsigned char *)bad[i],
                                               strlen(bad[i]), p),
            bad[i]);
        TEST_ASSERT_EQUAL_INT64(0, p[0] | p[1] | p[2]);
        TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_BAD_HASH,
                                pwhash_run(VELO_SODIUMLANG_PW_VERIFY, "x",
                                           (const unsigned char *)bad[i],
                                           strlen(bad[i]), 0, 0, NULL));
    }
    /* A NUL inside, and one byte past libsodium's longest string. */
    char nul[sizeof k_pynacl_hash];
    memcpy(nul, k_pynacl_hash, sizeof nul);
    nul[40] = '\0';
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_BAD_HASH,
                            velo_sodiumlang_pwhash_params_span(
                                (const unsigned char *)nul, sizeof nul - 1, p));
    char longer[129];
    memset(longer, 'A', sizeof longer);
    memcpy(longer, k_pynacl_hash, sizeof k_pynacl_hash);
    longer[sizeof k_pynacl_hash - 1] = 'A'; /* no NUL: 128 bytes of hash */
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_BAD_HASH,
                            velo_sodiumlang_pwhash_params_span(
                                (const unsigned char *)longer, 128, p));
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_BAD_HASH,
                            velo_sodiumlang_pwhash_params_span(NULL, 0, p));

    unsigned char salt[16] = {0};
    unsigned char key[32];
    memset(key, 0x5a, sizeof key);
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        pwhash_run(VELO_SODIUMLANG_PW_DERIVE, "pw", salt, 15, 1, 8192, key));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        pwhash_run(VELO_SODIUMLANG_PW_DERIVE, "pw", salt, 16, 0, 8192, key));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        pwhash_run(VELO_SODIUMLANG_PW_DERIVE, "pw", salt, 16, 1, 8191, key));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        pwhash_run(VELO_SODIUMLANG_PW_HASH, "pw", NULL, 0, -1, 8192, NULL));
    TEST_ASSERT_EQUAL_HEX8(0x5a, key[0]);
    TEST_ASSERT_EQUAL_HEX8(0x5a, key[31]);

    static const unsigned char master[] = "0123456789abcdef0123456789abcdef";
    const unsigned char *ctx = (const unsigned char *)"messages";
    unsigned char sub[65];
    memset(sub, 0x5a, sizeof sub);
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        velo_sodiumlang_kdf_span(master, 32, 1, ctx, 7, sub, 32));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        velo_sodiumlang_kdf_span(master, 32, -1, ctx, 8, sub, 32));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        velo_sodiumlang_kdf_span(master, 31, 1, ctx, 8, sub, 32));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        velo_sodiumlang_kdf_span(master, 32, 1, ctx, 8, sub, 15));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        velo_sodiumlang_kdf_span(master, 32, 1, ctx, 8, sub, 65));
    for (size_t i = 0; i < sizeof sub; i++) {
        TEST_ASSERT_EQUAL_HEX8(0x5a, sub[i]);
    }
}

/* What an abandoned job's context held when its job freed it. Written on the
 * offload helper and read here: the release store of `freed` publishes `rc`. */
static _Atomic int64_t g_abandoned_rc = 99;
static atomic_bool g_abandoned_freed = false;

static void
record_then_free(void *ctx)
{
    atomic_store_explicit(&g_abandoned_rc, velo_sodiumlang_pwhash_status(ctx),
                          memory_order_relaxed);
    velo_sodiumlang_pwhash_free(ctx);
    atomic_store_explicit(&g_abandoned_freed, true, memory_order_release);
}

/* A call cancelled before its job starts sheds its Argon2: the body sees the
 * job abandoned and returns at once (the free still wipes). The test delay
 * holds the job until the release has abandoned it. */
void
test_sodiumlang_pwhash_abandoned_job_sheds_work(void)
{
    TEST_ASSERT_EQUAL_INT(0, setenv("VELO_OFFLOAD_TEST_DELAY_MS", "300", 1));
    void *c = velo_sodiumlang_pwhash_prepare_span(VELO_SODIUMLANG_PW_HASH,
                                                  (const unsigned char *)"pw",
                                                  2, NULL, 0, 1, 8192);
    TEST_ASSERT_NOT_NULL(c);
    velo_offload_job_t *job =
        velo_offload_submit(velo_sodiumlang_pwhash_body, c, record_then_free);
    TEST_ASSERT_NOT_NULL(job);
    velo_offload_release(job);
    bool freed = false;
    for (int i = 0; i < 1000 && !freed; i++) {
        velo_thread_sleep_ns(10000000u);
        freed = atomic_load_explicit(&g_abandoned_freed, memory_order_acquire);
    }
    (void)unsetenv("VELO_OFFLOAD_TEST_DELAY_MS");
    TEST_ASSERT_TRUE(freed);
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        atomic_load_explicit(&g_abandoned_rc, memory_order_relaxed));
}

/* hashlib's span forms against known answers: FIPS 180-4's "abc" for
 * SHA-256 and SHA-512, RFC 7693 Appendix A's BLAKE2b-512 of "abc", the first
 * keyed entry of BLAKE2's blake2b-kat.txt (key 00..3f, empty input), and a
 * salted, personalised digest Python's hashlib.blake2b answers. */
void
test_hashliblang_known_answers(void)
{
    static const struct {
        int64_t alg;
        int64_t size;
        const char *msg;
        const char *want;
    } plain[] = {
        {VELO_HASHLIBLANG_SHA256, 32, "abc",
         "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
        {VELO_HASHLIBLANG_SHA512, 64, "abc",
         "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
         "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f"},
        {VELO_HASHLIBLANG_BLAKE2B, 64, "abc",
         "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
         "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923"}};
    unsigned char want[64];
    unsigned char got[64];
    for (size_t i = 0; i < sizeof plain / sizeof plain[0]; i++) {
        size_t n = unhex(plain[i].want, want);
        TEST_ASSERT_EQUAL_INT64(
            (int64_t)n, velo_hashliblang_hash_span(
                            plain[i].alg, (const unsigned char *)plain[i].msg,
                            strlen(plain[i].msg), plain[i].size, NULL, 0, NULL,
                            0, NULL, 0, got));
        TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, n);
    }
    unsigned char key[64];
    for (int i = 0; i < 64; i++) {
        key[i] = (unsigned char)i;
    }
    unhex("10ebb67700b1868efb4417987acf4690ae9d972fb7a590c2f02871799aaa4786"
          "b5e996e8f0f4eb981fc214b005f42d2ff4233499391653df7aefcbc13fc51568",
          want);
    TEST_ASSERT_EQUAL_INT64(
        64, velo_hashliblang_hash_span(VELO_HASHLIBLANG_BLAKE2B, NULL, 0, 64,
                                       key, 64, NULL, 0, NULL, 0, got));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, 64);
    unhex("2384c8bdb172cede006930ab820cbe76", want);
    TEST_ASSERT_EQUAL_INT64(
        16, velo_hashliblang_hash_span(
                VELO_HASHLIBLANG_BLAKE2B, (const unsigned char *)"abc", 3, 16,
                (const unsigned char *)"k", 1, (const unsigned char *)"s", 1,
                (const unsigned char *)"p", 1, got));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, 16);
}

/* velo_hashliblang_wipe zeroes a state now (`Hasher.wipe()`). */
void
test_hashliblang_wipe_zeroes(void)
{
    velo_arena_t arena;
    velo_arena_init(&arena, 4096);
    velo_cgarray *st = velo_hashliblang_state(&arena, VELO_HASHLIBLANG_BLAKE2B);
    velo_cgstr key = {"k", 1};
    velo_cgstr none = {"", 0};
    TEST_ASSERT_EQUAL_INT64(0,
                            velo_hashliblang_init(VELO_HASHLIBLANG_BLAKE2B, st,
                                                  64, &key, &none, &none));
    TEST_ASSERT_FALSE(
        all_zero(st->velo__data + st->velo__off, (size_t)st->velo__count));
    TEST_ASSERT_EQUAL_INT64(0, velo_hashliblang_wipe(st));
    /* sodium.velo's _GH_STATE_BYTES */
    TEST_ASSERT_EQUAL_size_t(
        384, velo_hashliblang_state_bytes(VELO_HASHLIBLANG_BLAKE2B));
    TEST_ASSERT_TRUE(
        all_zero(st->velo__data + st->velo__off, (size_t)st->velo__count));
    velo_arena_fini(&arena);
}

/* A hasher's state is minted SENSITIVE (a keyed BLAKE2b state holds its
 * key), zeroed, exactly the algorithm's state size. */
void
test_hashliblang_state_is_sensitive(void)
{
    velo_arena_t arena;
    velo_arena_init(&arena, 4096);
    static const int64_t algs[] = {VELO_HASHLIBLANG_BLAKE2B,
                                   VELO_HASHLIBLANG_SHA256,
                                   VELO_HASHLIBLANG_SHA512};
    for (size_t i = 0; i < sizeof algs / sizeof algs[0]; i++) {
        velo_cgarray *st = velo_hashliblang_state(&arena, algs[i]);
        TEST_ASSERT_NOT_NULL(st);
        TEST_ASSERT_EQUAL_INT64(1, st->velo__sensitive);
        TEST_ASSERT_EQUAL_INT64((int64_t)velo_hashliblang_state_bytes(algs[i]),
                                st->velo__count);
        TEST_ASSERT_TRUE(
            all_zero(st->velo__data + st->velo__off, (size_t)st->velo__count));
    }
    velo_arena_fini(&arena);
}

/* A streaming state is never used in place: one that starts one byte past
 * a 64-byte boundary (BLAKE2b's state is CRYPTO_ALIGN(64)) still hashes
 * right, a digest leaves it able to go on, and a state of the wrong size,
 * an unknown algorithm or a parameter out of range is refused untouched. */
void
test_hashliblang_streams_and_refuses_misuse(void)
{
    size_t b2 = velo_hashliblang_state_bytes(VELO_HASHLIBLANG_BLAKE2B);
    TEST_ASSERT_TRUE(b2 >= 256);
    TEST_ASSERT_EQUAL_size_t(0, velo_hashliblang_state_bytes(7));
    unsigned char *raw = malloc(b2 + 128);
    TEST_ASSERT_NOT_NULL(raw);
    unsigned char *st = raw + (64 - ((uintptr_t)raw % 64)) % 64 + 1;
    unsigned char key[64];
    for (int i = 0; i < 64; i++) {
        key[i] = (unsigned char)i;
    }
    TEST_ASSERT_EQUAL_INT64(
        0, velo_hashliblang_init_span(VELO_HASHLIBLANG_BLAKE2B, st, b2, 64, key,
                                      64, NULL, 0, NULL, 0));
    unsigned char msg[255];
    for (int i = 0; i < 255; i++) {
        msg[i] = (unsigned char)i;
    }
    TEST_ASSERT_EQUAL_INT64(0, velo_hashliblang_update_span(
                                   VELO_HASHLIBLANG_BLAKE2B, st, b2, msg, 100));
    unsigned char got[64];
    unsigned char again[64];
    unsigned char want[64];
    TEST_ASSERT_EQUAL_INT64(64, velo_hashliblang_digest_span(
                                    VELO_HASHLIBLANG_BLAKE2B, st, b2, 64, got));
    TEST_ASSERT_EQUAL_INT64(
        64, velo_hashliblang_hash_span(VELO_HASHLIBLANG_BLAKE2B, msg, 100, 64,
                                       key, 64, NULL, 0, NULL, 0, want));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, 64);
    TEST_ASSERT_EQUAL_INT64(
        0, velo_hashliblang_update_span(VELO_HASHLIBLANG_BLAKE2B, st, b2,
                                        msg + 100, 155));
    TEST_ASSERT_EQUAL_INT64(64, velo_hashliblang_digest_span(
                                    VELO_HASHLIBLANG_BLAKE2B, st, b2, 64, got));
    TEST_ASSERT_EQUAL_INT64(
        64, velo_hashliblang_digest_span(VELO_HASHLIBLANG_BLAKE2B, st, b2, 64,
                                         again));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(got, again, 64);
    unhex("142709d62e28fcccd0af97fad0f8465b971e82201dc51070faa0372aa43e9248"
          "4be1c1e73ba10906d5d1853db6a4106e0a7bf9800d373d6dee2d46d62ef2a461",
          want);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, 64);

    unsigned char *before = malloc(b2);
    TEST_ASSERT_NOT_NULL(before);
    memcpy(before, st, b2);
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_update_span(VELO_HASHLIBLANG_BLAKE2B, st, b2 - 1,
                                         msg, 1));
    TEST_ASSERT_EQUAL_INT64(-1,
                            velo_hashliblang_update_span(7, st, b2, msg, 1));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_init_span(VELO_HASHLIBLANG_BLAKE2B, st, b2, 0,
                                       NULL, 0, NULL, 0, NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_init_span(VELO_HASHLIBLANG_BLAKE2B, st, b2, 65,
                                       NULL, 0, NULL, 0, NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_init_span(VELO_HASHLIBLANG_BLAKE2B, st, b2, 64,
                                       msg, 65, NULL, 0, NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_init_span(VELO_HASHLIBLANG_BLAKE2B, st, b2, 64,
                                       NULL, 0, msg, 17, NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_init_span(VELO_HASHLIBLANG_BLAKE2B, st, b2, 64,
                                       NULL, 0, NULL, 0, msg, 17));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(before, st, b2);
    /* A forged BLAKE2b state (blake2.h's packed blake2b_state: the buffer
     * index at byte 352, the finalisation flag f[0] at 80) is refused, not
     * fed: libsodium would write past its buffer. */
    size_t big = 300;
    memcpy(st + 352, &big, sizeof big);
    TEST_ASSERT_EQUAL_INT64(-1, velo_hashliblang_update_span(
                                    VELO_HASHLIBLANG_BLAKE2B, st, b2, msg, 8));
    TEST_ASSERT_EQUAL_INT64(-1, velo_hashliblang_digest_span(
                                    VELO_HASHLIBLANG_BLAKE2B, st, b2, 64, got));
    memcpy(st, before, b2);
    uint64_t done = 1;
    memcpy(st + 80, &done, sizeof done);
    TEST_ASSERT_EQUAL_INT64(-1, velo_hashliblang_update_span(
                                    VELO_HASHLIBLANG_BLAKE2B, st, b2, msg, 8));
    memcpy(st, before, b2);
    TEST_ASSERT_EQUAL_INT64(0, velo_hashliblang_update_span(
                                   VELO_HASHLIBLANG_BLAKE2B, st, b2, msg, 8));
    size_t s256 = velo_hashliblang_state_bytes(VELO_HASHLIBLANG_SHA256);
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_init_span(VELO_HASHLIBLANG_SHA256, st, s256, 32,
                                       key, 1, NULL, 0, NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_init_span(VELO_HASHLIBLANG_SHA256, st, s256, 64,
                                       NULL, 0, NULL, 0, NULL, 0));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_hash_span(VELO_HASHLIBLANG_SHA512, msg, 1, 32,
                                       NULL, 0, NULL, 0, NULL, 0, got));
    TEST_ASSERT_EQUAL_INT64(
        -1, velo_hashliblang_digest_span(VELO_HASHLIBLANG_BLAKE2B, NULL, 0, 64,
                                         got));
    free(before);
    free(raw);
}

/* secretstream's span forms: a stream PyNaCl 1.5.0 pushed under the key
 * 00..1f ("chunk one", an empty REKEY chunk with ad "ad2", "the end"
 * FINAL) pulls to its plaintexts; a zeroed state (a copy took it over) is
 * refused (MOVED) and so is a pull after FINAL, which wipes libsodium's
 * state; a failed pull leaves the state as it was; a push round trip, and
 * misuse refused. */
void
test_sodiumlang_stream_known_answers(void)
{
    unsigned char key[32];
    for (int i = 0; i < 32; i++) {
        key[i] = (unsigned char)i;
    }
    unsigned char header[24];
    unsigned char c1[26];
    unsigned char c2[17];
    unsigned char c3[24];
    unhex("003c0adce0e2c7f19e0711b464c79f38761b283879dff288", header);
    unhex("5c419acf2425282640ae6f75e06c6c3ede0d87dc9f41b6e74ea7", c1);
    unhex("7127a971ad81559a6f9a829e23bd6dde40", c2);
    unhex("6dced777fe70fc423f982c3c67dc0ef65e075114d8e9b08e", c3);
    unsigned char st[VELO_SODIUMLANG_STREAM_STATE_BYTES];
    unsigned char out[64];
    int64_t final = 9;
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_TOO_SHORT,
                            velo_sodiumlang_stream_init_pull_span(
                                key, 32, st, sizeof st, header, 23));
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            velo_sodiumlang_stream_init_pull_span(
                                key, 32, st, sizeof st, header, 24));
    unsigned char before[sizeof st];
    memcpy(before, st, sizeof st);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_FORGED,
                            velo_sodiumlang_stream_pull_span(st, sizeof st, c2,
                                                             sizeof c2, NULL, 0,
                                                             out, &final));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(before, st, sizeof st);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            velo_sodiumlang_stream_pull_span(st, sizeof st, c1,
                                                             sizeof c1, NULL, 0,
                                                             out, &final));
    TEST_ASSERT_EQUAL_MEMORY("chunk one", out, 9);
    TEST_ASSERT_EQUAL_INT64(0, final);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            velo_sodiumlang_stream_pull_span(
                                st, sizeof st, c2, sizeof c2,
                                (const unsigned char *)"ad2", 3, out, &final));
    /* The source a copy took over is zeroed: not a stream. */
    unsigned char moved[sizeof st];
    memset(moved, 0, sizeof moved);
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MOVED,
        velo_sodiumlang_stream_pull_span(moved, sizeof moved, c3, sizeof c3,
                                         NULL, 0, out, &final));
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            velo_sodiumlang_stream_pull_span(st, sizeof st, c3,
                                                             sizeof c3, NULL, 0,
                                                             out, &final));
    TEST_ASSERT_EQUAL_MEMORY("the end", out, 7);
    TEST_ASSERT_EQUAL_INT64(1, final);
    static const unsigned char zero[52];
    /* libsodium's state, after the 24-byte head, is wiped at FINAL */
    TEST_ASSERT_EQUAL_MEMORY(zero, st + 24, sizeof zero);
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_FINISHED,
                            velo_sodiumlang_stream_pull_span(st, sizeof st, c3,
                                                             sizeof c3, NULL, 0,
                                                             out, &final));
    /* A push state is not a pull state, a short chunk is refused. */
    unsigned char ps[VELO_SODIUMLANG_STREAM_STATE_BYTES];
    unsigned char ph[24];
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_OK,
        velo_sodiumlang_stream_init_push_span(key, 32, ps, sizeof ps, ph));
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_MISUSE,
                            velo_sodiumlang_stream_pull_span(ps, sizeof ps, c1,
                                                             sizeof c1, NULL, 0,
                                                             out, &final));
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_MISUSE,
                            velo_sodiumlang_stream_push_span(
                                ps, sizeof ps, c1, 3, NULL, 0, 7, out));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_MISUSE,
        velo_sodiumlang_stream_init_push_span(key, 31, ps, sizeof ps, ph));
    unsigned char ct[3 + 17];
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            velo_sodiumlang_stream_push_span(
                                ps, sizeof ps, (const unsigned char *)"abc", 3,
                                NULL, 0, VELO_SODIUMLANG_TAG_FINAL, ct));
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_FINISHED,
                            velo_sodiumlang_stream_push_span(
                                ps, sizeof ps, (const unsigned char *)"abc", 3,
                                NULL, 0, VELO_SODIUMLANG_TAG_MESSAGE, ct));
    unsigned char back[VELO_SODIUMLANG_STREAM_STATE_BYTES];
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_OK,
                            velo_sodiumlang_stream_init_pull_span(
                                key, 32, back, sizeof back, ph, sizeof ph));
    TEST_ASSERT_EQUAL_INT64(VELO_SODIUMLANG_TOO_SHORT,
                            velo_sodiumlang_stream_pull_span(back, sizeof back,
                                                             ct, 16, NULL, 0,
                                                             out, &final));
    TEST_ASSERT_EQUAL_INT64(
        VELO_SODIUMLANG_OK,
        velo_sodiumlang_stream_pull_span(back, sizeof back, ct, sizeof ct, NULL,
                                         0, out, &final));
    TEST_ASSERT_EQUAL_MEMORY("abc", out, 3);
    TEST_ASSERT_EQUAL_INT64(1, final);
}

#if VELO_CG_RUNS

void
test_sodium_key_basics(void)
{
    assert_codegen_loaded_pure_out(
        "sodium_key_basics",
        "True 0714212e\n"
        "SecretKey(<secret>) SecretKey(<secret>) SecretKey(<secret>)\n"
        "a SecretKey is 32 bytes, got 5 True\n"
        "a SecretKey is 32 bytes, got 33 3\n"
        "32 True\n"
        "wiped\n");
}

/* A key carried across 200 rewound loop passes, kept in a dict and in
 * structs of a list, spawned into children, made in children and awaited,
 * yielded and sent on a channel: every one still holds its bytes. */
void
test_sodium_key_lifetimes(void)
{
    assert_codegen_loaded_pure_out("sodium_key_lifetimes", "carried 1\n"
                                                           "dict 4\n"
                                                           "holders 10\n"
                                                           "spawned 10\n"
                                                           "awaited 10\n"
                                                           "generated 640\n"
                                                           "sent 5\n"
                                                           "first again 1 1\n");
}

void
test_sodium_key_wiped_faults(void)
{
    const char *src = velo_lang_stdlib_source("sodium", 6);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in("sodium_key_wiped_faults", src, "<sodium>",
                             "fault(f\"sodium: {msg}\")", "before\n", true,
                             "sodium: key was wiped");
}

/* Case @p name is refused by the checker with a message holding @p want. */
static void
assert_sodium_refused(const char *name, const char *want)
{
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS, velo_case_load("codegen", name, &loaded, &diag),
        diag.msg);
    char msg[512];
    TEST_ASSERT_FALSE_MESSAGE(
        codegen_program_checks_clean(loaded.merged, msg, sizeof msg), name);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(msg, want), msg);
    velo_lang_loaded_free(&loaded);
}

/* A key's bytes leave it only through secret_bytes(): no copy, no field,
 * no key built by hand over an unmarked array, no row outside the module. */
void
test_sodium_key_bytes_unreachable(void)
{
    assert_sodium_refused("sodium_key_copy_refused",
                          "SecretKey is @nocopy: its state cannot be shared "
                          "by two values");
    assert_sodium_refused("sodium_key_field_refused",
                          "field '_k' of SecretKey is private to its module");
    assert_sodium_refused("sodium_key_by_hand_refused",
                          "cannot construct SecretKey positionally here");
    assert_sodium_refused("sodium_row_outside_module_refused",
                          "the builtin 'secret_array' is bound only inside "
                          "the standard module 'sodium'");
}

/* AEAD (XChaCha20-Poly1305): a round trip, a fresh nonce each call, every
 * way a ciphertext fails to open, and the draft-irtf-cfrg-xchacha-03 A.3.1
 * vector opened through the velo surface. */
void
test_sodium_aead(void)
{
    assert_codegen_loaded_pure_out(
        "sodium_aead",
        "54 b\"attack at dawn\"\n"
        "fresh nonce True True\n"
        "err 1: the ciphertext did not authenticate\n"
        "err 1: the ciphertext did not authenticate\n"
        "err 1: the ciphertext did not authenticate\n"
        "flip 0 err 1: the ciphertext did not authenticate\n"
        "flip 23 err 1: the ciphertext did not authenticate\n"
        "flip 24 err 1: the ciphertext did not authenticate\n"
        "flip 30 err 1: the ciphertext did not authenticate\n"
        "flip 53 err 1: the ciphertext did not authenticate\n"
        "err 5: the ciphertext is shorter than its overhead\n"
        "err 5: the ciphertext is shorter than its overhead\n"
        "err 1: the ciphertext did not authenticate\n"
        "40 0\n"
        "True\n"
        "b\"Ladies and Gentlemen of the class of '99: If I could offer you "
        "only one tip for the future, sunscreen would be it.\"\n");
}

/* secretbox: a round trip, the failures, a box PyNaCl 1.5.0 sealed under a
 * fixed nonce, and an AEAD ciphertext that is not a secretbox. */
void
test_sodium_secretbox(void)
{
    assert_codegen_loaded_pure_out(
        "sodium_secretbox",
        "42 b\"hi\"\n"
        "fresh nonce True\n"
        "err 5: the secretbox is shorter than its overhead\n"
        "err 1: the secretbox did not authenticate\n"
        "err 1: the secretbox did not authenticate\n"
        "0\n"
        "b\"hello secretbox\"\n"
        "not interchangeable err 1: the secretbox did not authenticate\n");
}

/* Ed25519: RFC 8032 section 7.1 tests 1 and 2 (public keys and
 * signatures), the combined form, every failure, public keys as dict
 * keys. */
void
test_sodium_sign(void)
{
    assert_codegen_loaded_pure_out(
        "sodium_sign",
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a\n"
        "SignPublicKey(d75a...1a) SignSecretKey(<secret>) "
        "SignSecretKey(<secret>)\n"
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8"
        "821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b\n"
        "ok\n"
        "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c\n"
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085a"
        "c1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00\n"
        "True\n"
        "err 2: the signature did not verify\n"
        "err 2: the signature did not verify\n"
        "err 2: the signature did not verify\n"
        "err 2: the signature did not verify\n"
        "err 2: the signature did not verify\n"
        "73 True\n"
        "opened 9: 61206d657373616765\n"
        "err 2: the signature did not verify\n"
        "err 5: the signed message is shorter than its overhead\n"
        "err 2: the signature did not verify\n"
        "opened 0: \n"
        "True False\n"
        "one 2\n"
        "a SignPublicKey is 32 bytes, got 5 True\n"
        "a SignSecretKey seed is 32 bytes, got 5 True\n"
        "64 ok\n");
}

void
test_sodium_secrets(void)
{
    assert_codegen_loaded_pure_out("sodium_secrets",
                                   "32 5\n"
                                   "0 True\n"
                                   "True 64\n"
                                   "True False False True False\n");
}

/* A wiped key FAULTS at encrypt, decrypt, sign and public_key: its zero
 * bytes would still seal, open and sign. */
void
test_sodium_wiped_key_faults_at_use(void)
{
    const char *src = velo_lang_stdlib_source("sodium", 6);
    TEST_ASSERT_NOT_NULL(src);
    assert_fault_position_in("sodium_encrypt_wiped_faults", src, "<sodium>",
                             "fault(f\"sodium: {msg}\")", "before\n", true,
                             "sodium: key was wiped");
    static const char *const cases[] = {"sodium_sign_wiped_faults",
                                        "sodium_decrypt_wiped_faults",
                                        "sodium_public_key_wiped_faults"};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        assert_fault_position_in(cases[i], src, "<sodium>",
                                 "fault(f\"sodium: {msg}\")", "before\n", true,
                                 "sodium: key was wiped");
    }
}

/* The checker stops the misuse the types are for: a key of the wrong kind,
 * the secret half where the public one goes, a dropped verify, a signing
 * key's copy, a public key built around its size check. */
void
test_sodium_misuse_refused(void)
{
    assert_sodium_refused("sodium_sign_with_box_key_refused",
                          "argument 'key' of 'sign' expects SignSecretKey, "
                          "got SecretKey");
    assert_sodium_refused("sodium_verify_with_secret_refused",
                          "argument 'key' of 'verify' expects SignPublicKey, "
                          "got SignSecretKey");
    assert_sodium_refused("sodium_verify_dropped_refused",
                          "this statement throws away its result (None ! "
                          "CryptoError)");
    assert_sodium_refused("sodium_sign_key_copy_refused",
                          "SignSecretKey is @nocopy");
    assert_sodium_refused("sodium_public_key_by_hand_refused",
                          "cannot construct SignPublicKey positionally here");
    assert_sodium_refused("sodium_key_bytes_task_refused",
                          "'_bytes_of' is private to module 'sodium'");
}

/* box: RFC 7748's keys, round trips both ways, every failure, a box PyNaCl
 * 1.5.0 sealed under a fixed nonce, the seeded key PyNaCl's
 * PrivateKey.from_seed derives, public keys as dict keys and the keys of
 * small order refused at import. */
void
test_sodium_box(void)
{
    assert_codegen_loaded_pure_out(
        "sodium_box",
        "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a\n"
        "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f\n"
        "BoxPublicKey(8520...6a) BoxSecretKey(<secret>) "
        "BoxSecretKey(<secret>)\n"
        "46 b\"hi bob\"\n"
        "fresh nonce True\n"
        "b\"hi alice\"\n"
        "err 1: the box did not authenticate\n"
        "err 1: the box did not authenticate\n"
        "sender reopens b\"hi bob\"\n"
        "flip 0 err 1: the box did not authenticate\n"
        "flip 23 err 1: the box did not authenticate\n"
        "flip 24 err 1: the box did not authenticate\n"
        "flip 39 err 1: the box did not authenticate\n"
        "flip 40 err 1: the box did not authenticate\n"
        "flip 45 err 1: the box did not authenticate\n"
        "err 5: the box is shorter than its overhead\n"
        "err 5: the box is shorter than its overhead\n"
        "40 0\n"
        "b\"hello box\"\n"
        "3d94eea49c580aef816935762be049559d6d1440dede12e6a125f1841fff8e6f\n"
        "4701d08488451f545a409fb58ae3e58581ca40ac3f7f114698cd71deac73ca01\n"
        "same seed True\n"
        "imported True False\n"
        "2 bob again\n"
        "err 3: a BoxPublicKey is 32 bytes, got 5\n"
        "err 4: the BoxPublicKey is of small order or not canonical\n"
        "err 4: the BoxPublicKey is of small order or not canonical\n"
        "err 4: the BoxPublicKey is of small order or not canonical\n"
        "imported\n"
        "err 4: the BoxPublicKey is of small order or not canonical\n"
        "a BoxSecretKey seed is 32 bytes, got 5 True\n"
        "round trip True\n");
}

/* The sealed box: a round trip, a fresh ephemeral key each time, every
 * failure, a box that is not a sealed box, a 100,000-byte message. */
void
test_sodium_seal(void)
{
    assert_codegen_loaded_pure_out(
        "sodium_seal",
        "57 b\"anonymous\"\n"
        "fresh ephemeral True\n"
        "err 1: the sealed box did not authenticate\n"
        "flip 0 err 1: the sealed box did not authenticate\n"
        "flip 31 err 1: the sealed box did not authenticate\n"
        "flip 32 err 1: the sealed box did not authenticate\n"
        "flip 47 err 1: the sealed box did not authenticate\n"
        "flip 48 err 1: the sealed box did not authenticate\n"
        "flip 56 err 1: the sealed box did not authenticate\n"
        "err 5: the sealed box is shorter than its overhead\n"
        "48 0\n"
        "not interchangeable err 1: the sealed box did not authenticate\n"
        "True\n");
}

/* kx: the seeded keys and session keys PyNaCl's crypto_kx bindings derive,
 * mirrored between the sides and used as a channel's keys. */
void
test_sodium_kx(void)
{
    assert_codegen_loaded_pure_out(
        "sodium_kx",
        "cb2f5160fc1f7e05a55ef49d340b48da2e5a78099d53393351cd579dd42503d6\n"
        "0e0216223f147143d32615a91189c288c1728cba3cc5f9f621b1026e03d83129\n"
        "KxPublicKey(0e02...29) KxSecretKey(<secret>)\n"
        "59f8af2a2061b2e35fd1cbfb708efd27a85c9924e6b83932e8a67c901a9998cb\n"
        "17821f6861b0f9ac897981c01cca46b711a0afd09010d3694895333903865af2\n"
        "mirrored True True\n"
        "SecretKey(<secret>) SecretKey(<secret>)\n"
        "b\"to the server\"\n"
        "b\"to the client\"\n"
        "another server 1\n"
        "imported True\n"
        "the KxPublicKey is of small order or not canonical True\n"
        "a KxSecretKey is 32 bytes, got 1 True\n"
        "same key True\n"
        "wiped\n");
}

/* A wiped box or kx key FAULTS at box, seal_open, public_key and
 * client_session. */
void
test_sodium_box_wiped_key_faults(void)
{
    const char *src = velo_lang_stdlib_source("sodium", 6);
    TEST_ASSERT_NOT_NULL(src);
    static const char *const cases[] = {
        "sodium_box_wiped_faults", "sodium_seal_open_wiped_faults",
        "sodium_box_public_key_wiped_faults", "sodium_kx_wiped_faults"};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        assert_fault_position_in(cases[i], src, "<sodium>",
                                 "fault(f\"sodium: {msg}\")", "before\n", true,
                                 "sodium: key was wiped");
    }
}

/* The checker stops a key of the wrong kind or half, a positional key
 * swap, a dropped open, a public key built around its check. */
void
test_sodium_box_misuse_refused(void)
{
    assert_sodium_refused("sodium_box_with_sign_key_refused",
                          "argument 'sender' of 'box' expects BoxSecretKey, "
                          "got SignSecretKey");
    assert_sodium_refused("sodium_seal_to_kx_key_refused",
                          "argument 'to' of 'seal' expects BoxPublicKey, got "
                          "KxPublicKey");
    assert_sodium_refused("sodium_box_to_secret_refused",
                          "argument 'to' of 'box' expects BoxPublicKey, got "
                          "BoxSecretKey");
    assert_sodium_refused("sodium_box_positional_refused",
                          "too many positional arguments (expected 1)");
    assert_sodium_refused("sodium_kx_with_box_key_refused",
                          "argument 'key' of 'client_session' expects "
                          "KxSecretKey, got BoxSecretKey");
    assert_sodium_refused("sodium_box_open_dropped_refused",
                          "this statement throws away its result (bytes ! "
                          "CryptoError)");
    assert_sodium_refused("sodium_box_public_key_by_hand_refused",
                          "cannot construct BoxPublicKey positionally here");
}

/* FIRST in this binary: Argon2 runs on the offload pool, each calling task
 * parked, on both backends: the VM's calls start the pool's first helpers,
 * and the emitted C begins one slot per row call (hash, verify, derive). */
void
test_sodium_password_parks(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, velo_offload_helpers_started());
    assert_codegen_loaded_pure_out(
        "sodium_password_parks",
        "$argon2id$v=19$m=65536,t=2,p=1$ $argon2id$v=19$m=65536,t=2,p=1$ "
        "True\n"
        "alpha: ok alpha: err 6 beta: ok\n"
        "True True "
        "03c8742bcfdd6c65e1af69ae137dd0d1ae23575906d6cc5ca16f9b4f38954669\n");
    TEST_ASSERT_TRUE(velo_offload_helpers_started() >= 1);
    velo_lang_loaded_t loaded = {0};
    velo_lang_eval_diag_t diag = {0};
    TEST_ASSERT_EQUAL_INT_MESSAGE(
        VELO_SUCCESS,
        velo_case_load("codegen", "sodium_password_parks", &loaded, &diag),
        diag.msg);
    size_t cap = (size_t)8 << 20;
    char *text = malloc(cap);
    TEST_ASSERT_NOT_NULL(text);
    emit_c_text(loaded.merged, text, cap);
    velo_lang_loaded_free(&loaded);
    TEST_ASSERT_EQUAL_INT(3,
                          count_occurrences(text, "velo_lang_offload_begin("));
    free(text);
}

/* Stored hashes (fresh salts, the strengths, PyNaCl's), hostile stored
 * hashes refused before Argon2 runs, the cost knobs, malformed strings,
 * and keys PyNaCl 1.5.0's argon2id.kdf derives. */
void
test_sodium_password(void)
{
    static const char err7[] =
        " err 7: the stored hash is not an Argon2id hash True\n";
    char want[4096];
    snprintf(
        want, sizeof want,
        "$argon2id$v=19$m=65536,t=2,p=1$ 97\n"
        "ok\n"
        "err 6: the password does not match\n"
        "err 6: the password does not match\n"
        "fresh salt True\n"
        "needs False True True\n"
        "$argon2id$v=19$m=262144,t=3,p=1 False\n"
        "pynacl ok\n"
        "pynacl err 6: the password does not match\n"
        "pynacl needs True\n"
        "err 8: the stored hash asks for 4398046510080 bytes, 4294967295 "
        "passes and 16777215 lanes: over the limit\n"
        "err 8: the stored hash asks for 2147483648 bytes, 2 passes and 1 "
        "lanes: over the limit\n"
        "err 8: the stored hash asks for 8388608 bytes, 9 passes and 1 "
        "lanes: over the limit\n"
        "err 8: the stored hash asks for 8388608 bytes, 2 passes and 2 "
        "lanes: over the limit\n"
        "knob err 8: the stored hash asks for 67108864 bytes, 2 passes and 1 "
        "lanes: over the limit\n"
        "knob err 8: the stored hash asks for 67108864 bytes, 2 passes and 1 "
        "lanes: over the limit\n"
        "knob err 6: the password does not match\n"
        "0%s4%s10%s"
        "97 err 6: the password does not match True\n"
        "97%s95%s96%s93%s96%s31%s94%s97%s152%s"
        "cfa0d2d242da6703d311d7eefc922e39cc60c9f4ec93a67d20995be541a06be4\n"
        "f822b6ba0406645a1461e283b5c7addd12493c6dd3ee73310e96f16b70e412e3 "
        "SecretKey(<secret>)\n"
        "6bffa2d3a4ff15f17f9d1046c9d67dc9766de8f7528cd366991e722345134fba\n"
        "b\"sealed by a password\"\n",
        err7, err7, err7, err7, err7, err7, err7, err7, err7, err7, err7, err7);
    assert_codegen_loaded_pure_out("sodium_password", want);
}

/* kdf: subkeys Python's hashlib.blake2b(key=, salt=, person=) derives, at
 * both ends of the size range and the largest id. */
void
test_sodium_kdf(void)
{
    assert_codegen_loaded_pure_out(
        "sodium_kdf",
        "KdfKey(<secret>)\n"
        "3be5cb99a475e54eeeac571fb89a25745bb0f6412e5cc3276f3fd94b0933d95f "
        "SecretKey(<secret>)\n"
        "19df2278d8291953d3cfb751e47539c3eabd21dbac6b619234f37cb6d497d405"
        "5e2842d3c169c213cefa50050c26e355\n"
        "3be5cb99a475e54eeeac571fb89a25745bb0f6412e5cc3276f3fd94b0933d95f\n"
        "51e01dbe40a3b13545537cf287cad0cb\n"
        "0ee10b7652ca9a22d96fc658fd1d9dd3ed4376b12f2106dbacd5384c566e1d38"
        "a5709f410a04f154b65c43f90ff375d8f4e91f397a79bb9e74df241943d39268\n"
        "b\"under a subkey\"\n"
        "contexts differ True\n"
        "fresh True\n"
        "round trip True\n"
        "err 3: a KdfKey is 32 bytes, got 5\n"
        "wiped\n");
}

/* What the program gets wrong FAULTS, before Argon2 or the kdf runs: a
 * salt, passes or memory out of range, a kdf context, size or id, a wiped
 * master key. */
void
test_sodium_derive_misuse_faults(void)
{
    const char *src = velo_lang_stdlib_source("sodium", 6);
    TEST_ASSERT_NOT_NULL(src);
    static const char *const cases[][2] = {
        {"sodium_derive_short_salt_faults",
         "sodium: a salt is 16 bytes, got 5"},
        {"sodium_derive_ops_faults", "sodium: ops is 1..4294967295, got 0"},
        {"sodium_derive_memory_faults",
         "sodium: memory is 8192..4398046510080 bytes, got 8191"},
        {"sodium_kdf_context_faults",
         "sodium: a kdf context is 8 bytes, got 7"},
        {"sodium_kdf_size_faults",
         "sodium: a derived size is 16..64 bytes, got 65"},
        {"sodium_kdf_id_faults", "sodium: a subkey id is 0 or more, got -1"},
        {"sodium_kdf_wiped_faults", "sodium: key was wiped"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        assert_fault_position_in(cases[i][0], src, "<sodium>",
                                 "fault(f\"sodium: {msg}\")", "before\n", true,
                                 cases[i][1]);
    }
}

/* The checker stops a dropped verify, a derivation without its cost, a
 * subkey from an encryption key and a master key's copy. */
void
test_sodium_password_misuse_refused(void)
{
    assert_sodium_refused("sodium_verify_password_dropped_refused",
                          "this statement throws away its result (None ! "
                          "CryptoError)");
    assert_sodium_refused("sodium_derive_defaults_refused",
                          "missing argument for parameter 'ops'");
    assert_sodium_refused("sodium_derive_key_with_secret_refused",
                          "argument 'key' of 'derive_key' expects KdfKey, got "
                          "SecretKey");
    assert_sodium_refused("sodium_kdf_key_copy_refused", "KdfKey is @nocopy");
}

/* hashlib's BLAKE2b and SHA-2 on both backends: FIPS 180 and BLAKE2 KAT
 * answers, streams of a million bytes, a keyed hasher's fork, and
 * generichash, each digest Python's hashlib answers. */
void
test_sodium_hashlib(void)
{
    assert_codegen_loaded_pure_out(
        "sodium_hashlib",
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\n"
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855\n"
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1\n"
        "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
        "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f\n"
        "8e959b75dae313da8cf4f72814fc143f8f7779c6eb9f7fa17299aeadb6889018"
        "501d289e4900f7e4331b99dec4b5433ac7d329eeb6dd26545e96e55b874be909\n"
        "ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbffa2d1"
        "7d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386edd4009923\n"
        "10ebb67700b1868efb4417987acf4690ae9d972fb7a590c2f02871799aaa4786"
        "b5e996e8f0f4eb981fc214b005f42d2ff4233499391653df7aefcbc13fc51568\n"
        "142709d62e28fcccd0af97fad0f8465b971e82201dc51070faa0372aa43e9248"
        "4be1c1e73ba10906d5d1853db6a4106e0a7bf9800d373d6dee2d46d62ef2a461\n"
        "2384c8bdb172cede006930ab820cbe76\n"
        "1 32 64\n"
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0\n"
        "e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973eb"
        "de0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b\n"
        "True\n"
        "True True True True\n"
        "True Hasher(blake2b, 64) Hasher(sha256) Hasher(sha512)\n"
        "bddd813c634239723171ef3fee98579b94964e3bb1cb3e427262c8c068d52319\n"
        "True True GenericHasher(64)\n"
        "a9993e364706816aba3e25717850c26c9cd0d89d\n");
}

/* A BLAKE2b parameter out of range FAULTS in hashlib, for generichash
 * too; the checker keeps a hasher's state from being shared or read. */
void
test_sodium_hashlib_misuse(void)
{
    const char *src = velo_lang_stdlib_source("hashlib", 7);
    TEST_ASSERT_NOT_NULL(src);
    static const char *const cases[][2] = {
        {"sodium_hashlib_size_faults", "hashlib: digest_size is 1..64, got 65"},
        {"sodium_hashlib_zero_size_faults",
         "hashlib: digest_size is 1..64, got 0"},
        {"sodium_hashlib_key_faults",
         "hashlib: a key is at most 64 bytes, got 65"},
        {"sodium_hashlib_salt_faults",
         "hashlib: a salt is at most 16 bytes, got 17"},
        {"sodium_hashlib_person_faults",
         "hashlib: a person is at most 16 bytes, got 17"},
        {"sodium_hasher_wiped_update_faults", "hashlib: hasher was wiped"},
        {"sodium_hasher_wiped_digest_faults", "hashlib: hasher was wiped"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        assert_fault_position_in(cases[i][0], src, "<hashlib>",
                                 "fault(f\"hashlib: {msg}\")", "before\n", true,
                                 cases[i][1]);
    }
    const char *sodium_src = velo_lang_stdlib_source("sodium", 6);
    TEST_ASSERT_NOT_NULL(sodium_src);
    assert_fault_position_in("sodium_generichash_size_faults", sodium_src,
                             "<sodium>", "fault(f\"sodium: {msg}\")",
                             "before\n", true, "sodium: size is 1..64, got 65");
    assert_fault_position_in("sodium_generichash_wiped_key_faults", sodium_src,
                             "<sodium>", "fault(f\"sodium: {msg}\")",
                             "before\n", true, "sodium: key was wiped");
    assert_fault_position_in("sodium_generic_hasher_wiped_faults", sodium_src,
                             "<sodium>", "fault(f\"sodium: {msg}\")",
                             "before\n", true, "sodium: hasher was wiped");
    assert_sodium_refused("sodium_hasher_copy_refused",
                          "Hasher is @nocopy: its state cannot be shared by "
                          "two values");
    assert_sodium_refused("sodium_hasher_field_refused",
                          "field '_st' of Hasher is private to its module");
}

/* Hasher.wipe(): the hasher says what it is, a second wipe is harmless,
 * and a fork taken before the wipe goes on, on both backends. */
void
test_sodium_hasher_wipe(void)
{
    assert_codegen_loaded_pure_out("sodium_hasher_wipe",
                                   "Hasher(blake2b, 16)\nTrue\n");
}

/* secretstream on both backends: a round trip with ad, rekey and final;
 * truncation, reordering, tampering, a short chunk or header, a wrong key,
 * another stream's chunk and a chunk after the final one refused; a
 * stream PyNaCl pushed, pulled. */
void
test_sodium_stream(void)
{
    static const char forged[] = "err 1: the chunk did not authenticate\n";
    static const char cut[] = "err 9: the stream ended before its final chunk";
    char want[2048];
    snprintf(want, sizeof want,
             "24 22 17 23 21 Encryptor(<secret>)\n"
             "%s Decryptor(<secret>)\n"
             "ok 6669727374\n"
             "%s"
             "ok \n"
             "%s"
             "ok 7365636f6e64\n"
             "ok 6c617374\n"
             "finished\n"
             "err 1: a chunk came after the stream's final chunk\n"
             "ok 6669727374 %s\n"
             "%s"
             "err 5: the chunk is shorter than its overhead\n"
             "ok 6669727374\n"
             "%s"
             "err 5: a secretstream header is 24 bytes, got 23\n"
             "True True\n"
             "%s"
             "ok 6368756e6b206f6e65\n"
             "ok \n"
             "ok 74686520656e64\n"
             "finished\n",
             cut, forged, forged, cut, forged, forged, forged);
    assert_codegen_loaded_pure_out("sodium_stream", want);
}

/* A stream handed on whole (a spawn's result, a parking callee's result, a
 * spawn argument) goes on where it lands, the same on both backends. */
void
test_sodium_stream_handed_on(void)
{
    assert_codegen_loaded_pure_out("sodium_stream_handed_on", "20\n20\n29\n");
}

/* A stream's misuse FAULTS (a push after final, a moved stream, a wiped
 * key) or does not compile (a copy, its state read). */
void
test_sodium_stream_misuse(void)
{
    const char *src = velo_lang_stdlib_source("sodium", 6);
    TEST_ASSERT_NOT_NULL(src);
    static const char handed_on[] =
        "sodium: push: the stream was handed on (a copy took it over: a "
        "deepcopy, a spawn, a channel send or a parallel for); a stream "
        "lives in one place";
    static const char *const cases[][2] = {
        {"sodium_stream_push_after_final_faults",
         "sodium: push: the stream already pushed its final chunk"},
        {"sodium_stream_moved_faults", handed_on},
        {"sodium_stream_stale_copy_faults", handed_on},
        {"sodium_stream_wiped_key_faults", "sodium: key was wiped"},
        {"sodium_stream_decryptor_wiped_key_faults", "sodium: key was wiped"}};
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        assert_fault_position_in(cases[i][0], src, "<sodium>",
                                 "fault(f\"sodium: {msg}\")", "before\n", true,
                                 cases[i][1]);
    }
    /* A channel send and a parallel-for capture move it too. */
    assert_fault_position_in("sodium_stream_channel_moves", src, "<sodium>",
                             "fault(f\"sodium: {msg}\")", "22\nbefore\n", true,
                             handed_on);
    assert_fault_position_in("sodium_stream_pfor_moves", src, "<sodium>",
                             "fault(f\"sodium: {msg}\")", "48\nbefore\n", true,
                             handed_on);
    assert_sodium_refused("sodium_stream_copy_refused",
                          "Encryptor is @nocopy: its state cannot be shared "
                          "by two values");
    assert_sodium_refused("sodium_stream_field_refused",
                          "field '_st' of Encryptor is private to its module");
}

#endif

int
main(void)
{
    UNITY_BEGIN();
#if VELO_CG_RUNS
    RUN_TEST(test_sodium_password_parks);
    RUN_TEST(test_sodium_key_basics);
    RUN_TEST(test_sodium_key_lifetimes);
    RUN_TEST(test_sodium_key_wiped_faults);
    RUN_TEST(test_sodium_key_bytes_unreachable);
    RUN_TEST(test_sodium_aead);
    RUN_TEST(test_sodium_secretbox);
    RUN_TEST(test_sodium_sign);
    RUN_TEST(test_sodium_secrets);
    RUN_TEST(test_sodium_wiped_key_faults_at_use);
    RUN_TEST(test_sodium_misuse_refused);
    RUN_TEST(test_sodium_box);
    RUN_TEST(test_sodium_seal);
    RUN_TEST(test_sodium_kx);
    RUN_TEST(test_sodium_box_wiped_key_faults);
    RUN_TEST(test_sodium_box_misuse_refused);
    RUN_TEST(test_sodium_password);
    RUN_TEST(test_sodium_kdf);
    RUN_TEST(test_sodium_derive_misuse_faults);
    RUN_TEST(test_sodium_password_misuse_refused);
    RUN_TEST(test_sodium_hashlib);
    RUN_TEST(test_sodium_hashlib_misuse);
    RUN_TEST(test_sodium_hasher_wipe);
    RUN_TEST(test_sodium_stream);
    RUN_TEST(test_sodium_stream_handed_on);
    RUN_TEST(test_sodium_stream_misuse);
#endif
    RUN_TEST(test_sodiumlang_known_answers);
    RUN_TEST(test_sodiumlang_refuses_misuse);
    RUN_TEST(test_sodiumlang_box_known_answers);
    RUN_TEST(test_sodiumlang_box_refuses_misuse);
    RUN_TEST(test_sodiumlang_pwhash_known_answers);
    RUN_TEST(test_sodiumlang_pwhash_refuses_misuse);
    RUN_TEST(test_sodiumlang_pwhash_abandoned_job_sheds_work);
    RUN_TEST(test_vm_sensitive_array_wiped_when_freed);
    RUN_TEST(test_native_sensitive_copy_is_a_span);
    RUN_TEST(test_hashliblang_known_answers);
    RUN_TEST(test_hashliblang_state_is_sensitive);
    RUN_TEST(test_hashliblang_wipe_zeroes);
    RUN_TEST(test_hashliblang_streams_and_refuses_misuse);
    RUN_TEST(test_sodiumlang_stream_known_answers);
    return UNITY_END();
}
