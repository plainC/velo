/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

/*
 * An LD_PRELOAD shim that fails a pipe the way a device would, for the
 * `subprocess` rows. It wraps every process parity.sh starts, so each trigger
 * is narrow enough to touch only the module's own stream I/O:
 *   VELO_STREAM_FAULT=read:  a pipe read of exactly the module's chunk size
 *                            fails with EIO, except the first in this process;
 *   VELO_STREAM_FAULT=write: a pipe write of bytes that start with
 *                            "VELO-FAULT" fails with EIO.
 */

#define _GNU_SOURCE

#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define FAULT_READ_CHUNK 65536u
#define FAULT_MAGIC "VELO-FAULT"

static atomic_int g_reads;

static bool
is_pipe(int fd)
{
    struct stat st;
    return fstat(fd, &st) == 0 && S_ISFIFO(st.st_mode);
}

static bool
fault_mode(const char *mode)
{
    const char *want = getenv("VELO_STREAM_FAULT");
    return want != NULL && strcmp(want, mode) == 0;
}

ssize_t
read(int fd, void *buf, size_t count)
{
    if (count == FAULT_READ_CHUNK && fault_mode("read") && is_pipe(fd) &&
        atomic_fetch_add(&g_reads, 1) > 0) {
        errno = EIO;
        return -1;
    }
    return syscall(SYS_read, fd, buf, count);
}

ssize_t
write(int fd, const void *buf, size_t count)
{
    size_t magic = sizeof(FAULT_MAGIC) - 1;
    if (count >= magic && memcmp(buf, FAULT_MAGIC, magic) == 0 &&
        fault_mode("write") && is_pipe(fd)) {
        errno = EIO;
        return -1;
    }
    return syscall(SYS_write, fd, buf, count);
}
