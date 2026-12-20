/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file file_nowait.c
 * @brief velo_file_fd_read_nowait (velo/file.h): a read that never waits for
 *        the disk. Its own translation unit because `preadv2` needs
 *        _GNU_SOURCE, which no other part of file.c should see.
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
/* preadv2, RWF_NOWAIT */
// NOLINTNEXTLINE(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp)
#define _GNU_SOURCE
#endif

#include <stddef.h>
#include <stdlib.h>

#include "velo/file.h"

#if defined(__linux__)
#include <errno.h>
#include <sys/uio.h>
#endif

/* One RWF_NOWAIT read at @p off (-1: the descriptor's own offset, moved
 * like read(2)'s): the count, -1, or -2 when it would wait or cannot tell. */
static long
file_read_nowait(int fd, int64_t off, void *buf, size_t n)
{
    /* `VELO_FILE_NOWAIT=0` turns the fast path off: every read under a park
     * then hops to the pool (for a file system whose RWF_NOWAIT misbehaves,
     * and for tests). */
    /* Read at each call, not once: a test turns it on and off at run time,
     * and it costs nothing beside the read it guards. */
    const char *env = getenv("VELO_FILE_NOWAIT");
    if (env != NULL && env[0] == '0' && env[1] == '\0') {
        return -2;
    }
#if defined(__linux__) && defined(RWF_NOWAIT)
    struct iovec iov = {buf, n};
    for (;;) {
        ssize_t got = preadv2(fd, &iov, 1, (off_t)off, RWF_NOWAIT);
        if (got >= 0) {
            return (long)got;
        }
        if (errno != EINTR) {
            /* EAGAIN: not cached; EOPNOTSUPP / ENOSYS: cannot tell. */
            return errno == EAGAIN || errno == EOPNOTSUPP || errno == ENOSYS ||
                           errno == EINVAL
                       ? -2
                       : -1;
        }
    }
#else
    (void)fd;
    (void)off;
    (void)buf;
    (void)n;
    return -2;
#endif
}

long
velo_file_fd_read_nowait(int fd, void *buf, size_t n)
{
    return file_read_nowait(fd, -1, buf, n);
}

long
velo_file_fd_read_at_nowait(int fd, int64_t pos, void *buf, size_t n)
{
    return pos < 0 ? -1 : file_read_nowait(fd, pos, buf, n);
}
