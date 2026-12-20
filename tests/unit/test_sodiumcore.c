/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/**
 * @file test_sodiumcore.c
 * @brief The vendored libsodium as velo builds it (docs/sodium-design.md
 *        sections 2 and 9, slice S1).
 *
 * velo_sodium_core_init readies it once, from racing threads too, with its
 * randombytes drawing from velo_os_random_bytes (DEC-SODIUM-11); known
 * answers from the RFCs and FIPS through the prefixed entry points, one per
 * dispatched family the v1 surface rests on (SHA-2, BLAKE2b, X25519,
 * Ed25519), and round trips where no fixed vector is at hand (AEAD, Argon2id,
 * X-Wing). Upstream's own tests against this configuration are the nightly
 * gate sodium_upstream.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "velo/core/thread.h"
#include "velo/sodiumcore.h"

/* The configuration, then the prefix header, then libsodium's headers (the
 * comments keep clang-format from sorting them together). */
#include "velo/lib/sodium/velo_sodium_config.h"
/* The prefix renames every libsodium symbol velo_sodium_*. */
#include "velo/lib/sodium/velo_sodium_prefix.h"
/* libsodium's own headers, renamed. */
#include "velo/lib/sodium/include/sodium/crypto_aead_xchacha20poly1305.h"
#include "velo/lib/sodium/include/sodium/crypto_generichash_blake2b.h"
#include "velo/lib/sodium/include/sodium/crypto_hash_sha256.h"
#include "velo/lib/sodium/include/sodium/crypto_hash_sha512.h"
#include "velo/lib/sodium/include/sodium/crypto_kem_xwing.h"
#include "velo/lib/sodium/include/sodium/crypto_pwhash_argon2id.h"
#include "velo/lib/sodium/include/sodium/crypto_scalarmult_curve25519.h"
#include "velo/lib/sodium/include/sodium/crypto_sign_ed25519.h"
#include "velo/lib/sodium/include/sodium/randombytes.h"
#include "velo/lib/sodium/include/sodium/runtime.h"
#include "velo/lib/sodium/include/sodium/utils.h"

#include "unity.h"

static bool g_race_done;

void
setUp(void)
{
    /* The race test runs first, with no earlier call in the process. */
    if (g_race_done) {
        TEST_ASSERT_EQUAL_INT(0, velo_sodium_core_init());
    }
}

void
tearDown(void)
{
}

/* Compares @p n bytes with a lowercase hex string. */
static void
assert_hex(const char *want, const unsigned char *got, size_t n)
{
    char hex[2 * 64 + 1];
    TEST_ASSERT_TRUE(n <= 64);
    sodium_bin2hex(hex, sizeof hex, got, n);
    TEST_ASSERT_EQUAL_STRING(want, hex);
}

static void
from_hex(unsigned char *out, size_t n, const char *hex)
{
    size_t got = 0;
    TEST_ASSERT_EQUAL_INT(
        0, sodium_hex2bin(out, n, hex, strlen(hex), NULL, &got, NULL));
    TEST_ASSERT_EQUAL_size_t(n, got);
}

static void *
init_thread(void *arg)
{
    int *rc = (int *)arg;
    *rc = velo_sodium_core_init();
    return NULL;
}

/* The process's FIRST calls race: one thread runs the work, the others wait
 * for it, and all answer ready (under TSan the state's ordering is checked).
 * Must stay the first RUN_TEST. */
void
test_first_init_races_across_threads(void)
{
    TEST_ASSERT_FALSE(g_race_done);
    g_race_done = true;
    enum { N = 4 };
    velo_thread_t t[N];
    int rc[N];
    for (int i = 0; i < N; i++) {
        rc[i] = -2;
        TEST_ASSERT_EQUAL_INT(0, velo_thread_spawn(&t[i], init_thread, &rc[i]));
    }
    for (int i = 0; i < N; i++) {
        TEST_ASSERT_EQUAL_INT(0, velo_thread_join(&t[i]));
        TEST_ASSERT_EQUAL_INT(0, rc[i]);
    }
    TEST_ASSERT_EQUAL_INT(0, velo_sodium_core_init());
}

/* The AVX2 variants are reachable where the CPU has AVX2: the probe reads
 * XCR0 (gcc and clang need HAVE__XGETBV on runtime.c, src/CMakeLists.txt). */
void
test_cpu_dispatch_sees_avx2(void)
{
#if (defined(__x86_64__) || defined(__i386__)) && !defined(_MSC_VER)
    if (__builtin_cpu_supports("avx2")) {
        TEST_ASSERT_EQUAL_INT(1, sodium_runtime_has_avx2());
    } else {
        TEST_IGNORE_MESSAGE("this CPU has no AVX2");
    }
#else
    TEST_IGNORE_MESSAGE("x86 gcc/clang only");
#endif
}

/* DEC-SODIUM-11: one randomness source, the OS's through csprng.c. */
void
test_randombytes_is_the_os_source(void)
{
    TEST_ASSERT_EQUAL_STRING("velo_os", randombytes_implementation_name());
    unsigned char a[32];
    unsigned char b[32];
    randombytes_buf(a, sizeof a);
    randombytes_buf(b, sizeof b);
    TEST_ASSERT_TRUE(memcmp(a, b, sizeof a) != 0);
    TEST_ASSERT_TRUE(randombytes_uniform(10) < 10);
}

/* FIPS 180-2 appendix B.1 / C.1: "abc". */
void
test_sha2_known_answers(void)
{
    unsigned char h256[crypto_hash_sha256_BYTES];
    unsigned char h512[crypto_hash_sha512_BYTES];
    TEST_ASSERT_EQUAL_INT(
        0, crypto_hash_sha256(h256, (const unsigned char *)"abc", 3));
    assert_hex(
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        h256, sizeof h256);
    TEST_ASSERT_EQUAL_INT(
        0, crypto_hash_sha512(h512, (const unsigned char *)"abc", 3));
    assert_hex("ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55"
               "d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94f"
               "a54ca49f",
               h512, sizeof h512);
}

/* RFC 7693 appendix A: BLAKE2b-512("abc"). */
void
test_blake2b_known_answer(void)
{
    unsigned char h[64];
    TEST_ASSERT_EQUAL_INT(
        0, crypto_generichash_blake2b(h, sizeof h, (const unsigned char *)"abc",
                                      3, NULL, 0));
    assert_hex("ba80a53f981c4d0d6a2797b69f12f6e94c212f14685ac4b74b12bb6fdbff"
               "a2d17d87c5392aab792dc252d5de4533cc9518d38aa8dbf1925ab92386ed"
               "d4009923",
               h, sizeof h);
}

/* RFC 7748 section 6.1: Alice's public key and the shared secret. */
void
test_x25519_known_answer(void)
{
    unsigned char a_sk[32];
    unsigned char b_pk[32];
    unsigned char out[32];
    from_hex(
        a_sk, sizeof a_sk,
        "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a");
    from_hex(
        b_pk, sizeof b_pk,
        "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f");
    TEST_ASSERT_EQUAL_INT(0, crypto_scalarmult_curve25519_base(out, a_sk));
    assert_hex(
        "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a", out,
        sizeof out);
    TEST_ASSERT_EQUAL_INT(0, crypto_scalarmult_curve25519(out, a_sk, b_pk));
    assert_hex(
        "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742", out,
        sizeof out);
}

/* RFC 8032 section 7.1, TEST 1: the empty message. */
void
test_ed25519_known_answer(void)
{
    unsigned char seed[32];
    unsigned char pk[crypto_sign_ed25519_PUBLICKEYBYTES];
    unsigned char sk[crypto_sign_ed25519_SECRETKEYBYTES];
    unsigned char sig[crypto_sign_ed25519_BYTES];
    unsigned long long siglen = 0;
    from_hex(
        seed, sizeof seed,
        "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60");
    TEST_ASSERT_EQUAL_INT(0, crypto_sign_ed25519_seed_keypair(pk, sk, seed));
    assert_hex(
        "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a", pk,
        sizeof pk);
    TEST_ASSERT_EQUAL_INT(
        0, crypto_sign_ed25519_detached(sig, &siglen, NULL, 0, sk));
    TEST_ASSERT_EQUAL_UINT64(sizeof sig, siglen);
    assert_hex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e0652249"
               "01555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe2465514143"
               "8e7a100b",
               sig, sizeof sig);
    TEST_ASSERT_EQUAL_INT(
        0, crypto_sign_ed25519_verify_detached(sig, NULL, 0, pk));
    sig[0] ^= 1;
    TEST_ASSERT_EQUAL_INT(
        -1, crypto_sign_ed25519_verify_detached(sig, NULL, 0, pk));
}

/* XChaCha20-Poly1305: a round trip, and a flipped bit refused. */
void
test_aead_round_trip_and_forgery(void)
{
    unsigned char k[crypto_aead_xchacha20poly1305_ietf_KEYBYTES];
    unsigned char n[crypto_aead_xchacha20poly1305_ietf_NPUBBYTES];
    const unsigned char m[] = "attack at dawn";
    unsigned char c[sizeof m + crypto_aead_xchacha20poly1305_ietf_ABYTES];
    unsigned char back[sizeof m];
    unsigned long long clen = 0;
    unsigned long long mlen = 0;
    crypto_aead_xchacha20poly1305_ietf_keygen(k);
    randombytes_buf(n, sizeof n);
    TEST_ASSERT_EQUAL_INT(0, crypto_aead_xchacha20poly1305_ietf_encrypt(
                                 c, &clen, m, sizeof m, NULL, 0, NULL, n, k));
    TEST_ASSERT_EQUAL_UINT64(sizeof c, clen);
    TEST_ASSERT_EQUAL_INT(0, crypto_aead_xchacha20poly1305_ietf_decrypt(
                                 back, &mlen, NULL, c, clen, NULL, 0, n, k));
    TEST_ASSERT_EQUAL_UINT64(sizeof m, mlen);
    TEST_ASSERT_EQUAL_MEMORY(m, back, sizeof m);
    c[3] ^= 0x10;
    TEST_ASSERT_EQUAL_INT(-1, crypto_aead_xchacha20poly1305_ietf_decrypt(
                                  back, &mlen, NULL, c, clen, NULL, 0, n, k));
}

/* Argon2id at libsodium's minimum cost: a stored string verifies its own
 * password and refuses another. */
void
test_argon2id_string_round_trip(void)
{
    char str[crypto_pwhash_argon2id_STRBYTES];
    TEST_ASSERT_EQUAL_INT(
        0, crypto_pwhash_argon2id_str(str, "correct horse", 13,
                                      crypto_pwhash_argon2id_OPSLIMIT_MIN,
                                      crypto_pwhash_argon2id_MEMLIMIT_MIN));
    TEST_ASSERT_EQUAL_INT(0, strncmp(str, "$argon2id$v=19$", 15));
    TEST_ASSERT_EQUAL_INT(
        0, crypto_pwhash_argon2id_str_verify(str, "correct horse", 13));
    TEST_ASSERT_EQUAL_INT(
        -1, crypto_pwhash_argon2id_str_verify(str, "battery staple", 14));
}

/* X-Wing (ML-KEM-768 + X25519): both sides derive one shared secret, and
 * the sizes are the ones section 5.10 states. */
void
test_xwing_round_trip(void)
{
    unsigned char pk[crypto_kem_xwing_PUBLICKEYBYTES];
    unsigned char sk[crypto_kem_xwing_SECRETKEYBYTES];
    unsigned char ct[crypto_kem_xwing_CIPHERTEXTBYTES];
    unsigned char ss1[crypto_kem_xwing_SHAREDSECRETBYTES];
    unsigned char ss2[crypto_kem_xwing_SHAREDSECRETBYTES];
    TEST_ASSERT_EQUAL_size_t(1216, sizeof pk);
    TEST_ASSERT_EQUAL_size_t(32, sizeof sk);
    TEST_ASSERT_EQUAL_size_t(1120, sizeof ct);
    TEST_ASSERT_EQUAL_INT(0, crypto_kem_xwing_keypair(pk, sk));
    TEST_ASSERT_EQUAL_INT(0, crypto_kem_xwing_enc(ct, ss1, pk));
    TEST_ASSERT_EQUAL_INT(0, crypto_kem_xwing_dec(ss2, ct, sk));
    TEST_ASSERT_EQUAL_MEMORY(ss1, ss2, sizeof ss1);
}

int
main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_first_init_races_across_threads);
    RUN_TEST(test_cpu_dispatch_sees_avx2);
    RUN_TEST(test_randombytes_is_the_os_source);
    RUN_TEST(test_sha2_known_answers);
    RUN_TEST(test_blake2b_known_answer);
    RUN_TEST(test_x25519_known_answer);
    RUN_TEST(test_ed25519_known_answer);
    RUN_TEST(test_aead_round_trip_and_forgery);
    RUN_TEST(test_argon2id_string_round_trip);
    RUN_TEST(test_xwing_round_trip);
    return UNITY_END();
}
