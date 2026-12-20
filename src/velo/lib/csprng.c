/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file csprng.c
 * @brief OS cryptographically-secure entropy (see csprng.h).
 */

/* rand_s (the Windows path) requires _CRT_RAND_S defined BEFORE <stdlib.h>. */
#if defined(_WIN32) || defined(_WIN64)
#define _CRT_RAND_S
#endif

#include "velo/csprng.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#if defined(_WIN32) || defined(_WIN64)

/* rand_s wraps the OS CSPRNG (RtlGenRandom) and lives in the CRT, so the
 * Windows path needs no extra link library. Each call yields 32 bits. */
void
velo_os_random_bytes(void *buf, size_t n)
{
    unsigned char *p = (unsigned char *)buf;
    while (n > 0) {
        unsigned int w = 0;
        if (rand_s(&w) != 0) {
            abort(); /* the OS CSPRNG failed — never fabricate entropy */
        }
        size_t take = n < sizeof w ? n : sizeof w;
        for (size_t i = 0; i < take; i++) {
            p[i] = (unsigned char)(w >> (8 * i));
        }
        p += take;
        n -= take;
    }
}

#elif defined(__APPLE__)

/* arc4random_buf draws from the kernel CSPRNG and cannot fail. */
void
velo_os_random_bytes(void *buf, size_t n)
{
    arc4random_buf(buf, n);
}

#else /* POSIX */

#include <errno.h>
#include <stdio.h>
#include <sys/random.h> /* getrandom */

void
velo_os_random_bytes(void *buf, size_t n)
{
    unsigned char *p = (unsigned char *)buf;
    size_t got = 0;

    /* getrandom (Linux 3.17+ / glibc 2.25+): no fd, no /dev mount needed. Loop
     * over a short read (a signal, or a request past 32 MiB) or EINTR. */
    while (got < n) {
        ssize_t r = getrandom(p + got, n - got, 0);
        if (r > 0) {
            got += (size_t)r;
        } else if (r < 0 && errno == EINTR) {
            continue;
        } else {
            break; /* ENOSYS on an old kernel, or a hard error -> fall back */
        }
    }
    if (got == n) {
        return;
    }

    /* Fallback: /dev/urandom (universally POSIX) for the partial/no-getrandom
     * case. Fill only the bytes getrandom did not. */
    FILE *f = fopen("/dev/urandom", "rb");
    if (f != NULL) {
        got += fread(p + got, 1, n - got, f);
        fclose(f);
    }
    if (got != n) {
        abort(); /* the OS CSPRNG failed — never fabricate entropy */
    }
}

#endif

int64_t
velo_os_random_u64(void)
{
    uint64_t v = 0;
    velo_os_random_bytes(&v, sizeof v);
    return (int64_t)v;
}
