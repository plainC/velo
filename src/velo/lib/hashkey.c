/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file hashkey.c
 * @brief The process's hash level and key (velo/hashkey.h): the seed parse,
 *        the key from a seed or the OS entropy source, the startup read of
 *        VELO_HASH_SEED (run by a load-time constructor) and the keyed
 *        SipHash-1-3.
 */

#include "velo/hashkey.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "velo/csprng.h"   /* velo_os_random_u64 */
#include "velo/profile.h"  /* VELO_PROFILE: the level VELO_HASH does not name */
#include "velo/text_out.h" /* velo_text_printf */

#if !defined(_WIN32) && !defined(__APPLE__)
#include <errno.h>
#include <sys/random.h> /* getrandom, GRND_NONBLOCK */
#include <sys/types.h>  /* ssize_t */
#endif

velo_hash_state_t velo_hash_state = {VELO_HASH_FAST, false, false, 0, 0, 0, 1};

atomic_bool velo_hash_keyed_seen = false;

/* The int hash's (add, multiply) words follow the level and key: the identity
 * step (0, 1) at FAST, the key's otherwise (velo_hash_i64). Call after every
 * write of the level or the key. */
static void
refresh_int_key(void)
{
    if (velo_hash_state.level == VELO_HASH_FAST) {
        velo_hash_state.i0 = 0;
        velo_hash_state.i1 = 1;
    } else {
        velo_hash_state.i0 = velo_hash_state.k0;
        velo_hash_state.i1 = velo_hash_state.k1 | 1u;
    }
}

/* ---- SipHash-1-3 (Aumasson and Bernstein), one compression round per
 * 8-byte word and three finalisation rounds. */

#define SIP_ROTL(x, b) (uint64_t)(((x) << (b)) | ((x) >> (64 - (b))))

#define SIP_ROUND(v0, v1, v2, v3)                                              \
    do {                                                                       \
        (v0) += (v1);                                                          \
        (v1) = SIP_ROTL(v1, 13);                                               \
        (v1) ^= (v0);                                                          \
        (v0) = SIP_ROTL(v0, 32);                                               \
        (v2) += (v3);                                                          \
        (v3) = SIP_ROTL(v3, 16);                                               \
        (v3) ^= (v2);                                                          \
        (v0) += (v3);                                                          \
        (v3) = SIP_ROTL(v3, 21);                                               \
        (v3) ^= (v0);                                                          \
        (v2) += (v1);                                                          \
        (v1) = SIP_ROTL(v1, 17);                                               \
        (v1) ^= (v2);                                                          \
        (v2) = SIP_ROTL(v2, 32);                                               \
    } while (0)

/* SipHash's state after the key: the four words of "somepseudorandomly
 * generatedbytes" XORed with the key. */
typedef struct {
    uint64_t v0, v1, v2, v3;
} sip_t;

static sip_t
sip_start(uint64_t k0, uint64_t k1)
{
    sip_t s = {k0 ^ 0x736f6d6570736575ULL, k1 ^ 0x646f72616e646f6dULL,
               k0 ^ 0x6c7967656e657261ULL, k1 ^ 0x7465646279746573ULL};
    return s;
}

static void
sip_word(sip_t *s, uint64_t m)
{
    s->v3 ^= m;
    SIP_ROUND(s->v0, s->v1, s->v2, s->v3);
    s->v0 ^= m;
}

static int64_t
sip_finish(sip_t *s)
{
    s->v2 ^= 0xff;
    SIP_ROUND(s->v0, s->v1, s->v2, s->v3);
    SIP_ROUND(s->v0, s->v1, s->v2, s->v3);
    SIP_ROUND(s->v0, s->v1, s->v2, s->v3);
    return (int64_t)(s->v0 ^ s->v1 ^ s->v2 ^ s->v3);
}

/* @ref velo_hash_siphash13 (velo/hashkey.h). The message is read byte by
 * byte, so the value is the same on every host's byte order. */
int64_t
velo_hash_siphash13(uint64_t k0, uint64_t k1, const void *p, size_t len)
{
    const unsigned char *b = (const unsigned char *)p;
    sip_t s = sip_start(k0, k1);
    size_t i = 0;
    for (; len - i >= 8; i += 8) {
        uint64_t m = 0;
        for (size_t j = 0; j < 8; j++) {
            m |= (uint64_t)b[i + j] << (8 * j);
        }
        sip_word(&s, m);
    }
    uint64_t last = (uint64_t)len << 56;
    for (size_t j = 0; i + j < len; j++) {
        last |= (uint64_t)b[i + j] << (8 * j);
    }
    sip_word(&s, last);
    return sip_finish(&s);
}

/* @ref velo_hash_keyed_bytes (velo/hashkey.h). */
int64_t
velo_hash_keyed_bytes(const void *p, size_t len)
{
    return velo_hash_siphash13(velo_hash_state.k0, velo_hash_state.k1, p, len);
}

/* @ref velo_hash_siphash13_i64 (velo/hashkey.h). */
int64_t
velo_hash_siphash13_i64(uint64_t k0, uint64_t k1, int64_t v)
{
    sip_t s = sip_start(k0, k1);
    sip_word(&s, (uint64_t)v);
    sip_word(&s, (uint64_t)8 << 56);
    return sip_finish(&s);
}

/* @ref velo_hash_keyed_i64 (velo/hashkey.h). */
int64_t
velo_hash_keyed_i64(int64_t v)
{
    return velo_hash_siphash13_i64(velo_hash_state.k0, velo_hash_state.k1, v);
}

/* The container-key counter: atomic, as containers are made on every
 * scheduler thread. */
static _Atomic uint64_t g_container_keys;

/* @ref velo_hash_container_key (velo/hashkey.h). The counter makes each key
 * distinct; the process key makes it unpredictable. */
void
velo_hash_container_key(const void *where, uint64_t *k0, uint64_t *k1)
{
    uint64_t n =
        atomic_fetch_add_explicit(&g_container_keys, 1, memory_order_relaxed);
    uint64_t k = velo_hash_state.k0 ^ (uint64_t)(uintptr_t)where;
    *k0 = (uint64_t)velo_hash_siphash13_i64(k, velo_hash_state.k1,
                                            (int64_t)(2 * n));
    *k1 = (uint64_t)velo_hash_siphash13_i64(k, velo_hash_state.k1,
                                            (int64_t)(2 * n + 1));
}

/* @ref velo_hash_parse_seed (velo/hashkey.h). */
bool
velo_hash_parse_seed(const char *text, uint64_t *out)
{
    if (text == NULL || *text == '\0') {
        return false;
    }
    uint64_t v = 0;
    for (const char *c = text; *c != '\0'; c++) {
        if (*c < '0' || *c > '9') {
            return false;
        }
        uint64_t d = (uint64_t)(*c - '0');
        if (v > (UINT64_MAX - d) / 10) {
            return false; /* past 2^64 - 1 */
        }
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

/* The process key from the OS. Linux and FreeBSD ask getrandom not to block
 * (it would before the kernel pool is first seeded, early in boot) and read
 * /dev/urandom, which never blocks, when it would (a key drawn then, before
 * the pool is seeded, may be weak: the trade CPython makes too); only when both
 * fail does the blocking velo_os_random_u64 (which aborts rather than fabricate
 * a key) decide. macOS's arc4random and Windows' rand_s never block. */
static void
draw_key(uint64_t *k0, uint64_t *k1)
{
    uint64_t k[2] = {0, 0};
#if !defined(_WIN32) && !defined(__APPLE__)
    unsigned char *p = (unsigned char *)k;
    const size_t want = sizeof k;
    size_t got = 0;
    while (got < want) {
        ssize_t r = getrandom(p + got, want - got, GRND_NONBLOCK);
        if (r > 0) {
            got += (size_t)r;
        } else if (r < 0 && errno == EINTR) {
            continue;
        } else {
            break; /* EAGAIN (not seeded yet), ENOSYS: /dev/urandom */
        }
    }
    if (got < want) {
        FILE *f = fopen("/dev/urandom", "rbe"); /* e: close-on-exec */
        if (f != NULL) {
            got += fread(p + got, 1, want - got, f);
            fclose(f);
        }
    }
    if (got == want) {
        *k0 = k[0];
        *k1 = k[1];
        return;
    }
#endif
    k[0] = (uint64_t)velo_os_random_u64();
    k[1] = (uint64_t)velo_os_random_u64();
    *k0 = k[0];
    *k1 = k[1];
}

/* @ref velo_hash_setup (velo/hashkey.h). A seed is spread into both key
 * words by the splitmix64 finaliser, so seeds 0, 1, 2 give unrelated keys. */
void
velo_hash_setup(velo_hash_level_t level, bool seeded, uint64_t seed)
{
    velo_hash_state.level = (int32_t)level;
    velo_hash_state.fixed = seeded;
    if (seeded) {
        velo_hash_state.k0 = (uint64_t)velo_hash_mix64((int64_t)seed);
        velo_hash_state.k1 =
            (uint64_t)velo_hash_mix64((int64_t)velo_hash_state.k0);
    } else if (level != VELO_HASH_FAST) {
        draw_key(&velo_hash_state.k0, &velo_hash_state.k1);
    } else {
        velo_hash_state.k0 = 0;
        velo_hash_state.k1 = 0;
    }
    refresh_int_key();
    velo_hash_state.ready = true;
}

/* @ref velo_hash_set_level (velo/hashkey.h). A state set up at FAST with
 * no seed holds no key (velo_hash_setup draws none there); one that had a
 * key keeps it through FAST and back. */
void
velo_hash_set_level(velo_hash_level_t level)
{
    if (level != VELO_HASH_FAST && !velo_hash_state.fixed &&
        (velo_hash_state.k0 | velo_hash_state.k1) == 0) {
        draw_key(&velo_hash_state.k0, &velo_hash_state.k1);
    }
    velo_hash_state.level = (int32_t)level;
    refresh_int_key();
    velo_hash_state.ready = true;
}

/* @ref velo_hash_set_build_level (velo/hashkey.h). A malformed VELO_HASH was
 * reported and ignored by velo_hash_init, so the build's level applies. */
void
velo_hash_set_build_level(velo_hash_level_t level)
{
    if (velo_hash_env_names_level()) {
        return;
    }
    velo_hash_set_level(level);
}

/* @ref velo_hash_env_names_level (velo/hashkey.h). */
bool
velo_hash_env_names_level(void)
{
    const char *word = getenv("VELO_HASH");
    velo_hash_level_t named = VELO_HASH_PROCESS;
    return word != NULL && *word != '\0' && velo_hash_parse_level(word, &named);
}

/* @ref velo_hash_parse_level (velo/hashkey.h). */
bool
velo_hash_parse_level(const char *text, velo_hash_level_t *out)
{
    static const struct {
        const char *word;
        velo_hash_level_t level;
    } words[] = {{"fast", VELO_HASH_FAST},
                 {"process", VELO_HASH_PROCESS},
                 {"container", VELO_HASH_CONTAINER}};
    for (size_t i = 0; text != NULL && i < sizeof words / sizeof words[0];
         i++) {
        if (strcmp(text, words[i].word) == 0) {
            *out = words[i].level;
            return true;
        }
    }
    return false;
}

/* @ref velo_hash_init (velo/hashkey.h). */
void
velo_hash_init(void)
{
    if (velo_hash_state.ready) {
        return;
    }
    const char *text = getenv("VELO_HASH_SEED");
    uint64_t seed = 0;
    bool seeded = false;
    if (text != NULL && *text != '\0') { /* empty is unset */
        seeded = velo_hash_parse_seed(text, &seed);
        if (!seeded) {
            (void)velo_text_printf(stderr,
                                   "VELO_HASH_SEED must be a decimal integer "
                                   "in [0, 2^64), not '%s'; ignored\n",
                                   text);
        }
    }
    /* The run profile names the level VELO_HASH does not (velo/profile.h). */
    velo_profile_read_env();
    velo_hash_level_t level = velo_profile_hash_level(velo_profile_current());
    const char *word = getenv("VELO_HASH");
    if (word != NULL && *word != '\0' && !velo_hash_parse_level(word, &level)) {
        (void)velo_text_printf(stderr,
                               "VELO_HASH must be fast, process or container, "
                               "not '%s'; ignored\n",
                               word);
    }
    velo_hash_setup(level, seeded, seed);
}

/* Run velo_hash_init when the image loads, before main or a host's first call
 * into an embedded library, so a process that never calls it still hashes
 * under one key, set up before any thread can race it. */
#if defined(_MSC_VER) && !defined(__clang__)
static void __cdecl
hash_startup(void)
{
    velo_hash_init();
}
#pragma section(".CRT$XCU", read)
__declspec(allocate(".CRT$XCU")) void(__cdecl *velo_hash_startup_entry)(void) =
    hash_startup;
#if defined(_M_IX86)
#pragma comment(linker, "/include:_velo_hash_startup_entry")
#else
#pragma comment(linker, "/include:velo_hash_startup_entry")
#endif
#elif defined(__GNUC__) || defined(__clang__)
__attribute__((constructor)) static void
hash_startup(void)
{
    velo_hash_init();
}
#endif /* no constructor: FAST until a main calls velo_hash_init */
