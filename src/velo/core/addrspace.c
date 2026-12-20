/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

#include "velo/core/addrspace.h"

#include <stdint.h>

#include "platform.h"

#if defined(VELO_PLATFORM_WINDOWS)

size_t
velo_addrspace_page_size(void)
{
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return (size_t)info.dwPageSize;
}

void *
velo_addrspace_reserve(size_t size, size_t align)
{
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    if (align <= (size_t)info.dwAllocationGranularity) {
        return VirtualAlloc(NULL, size, MEM_RESERVE, PAGE_NOACCESS);
    }
    /* A reservation cannot be trimmed: find an aligned hole by reserving
     * an oversized one, then re-reserve exactly at its aligned address.
     * Another thread can take the hole in between, so try a few times. */
    for (int attempt = 0; attempt < 8; attempt++) {
        void *probe =
            VirtualAlloc(NULL, size + align, MEM_RESERVE, PAGE_NOACCESS);
        if (probe == NULL) {
            return NULL;
        }
        uintptr_t a = ((uintptr_t)probe + align - 1) & ~((uintptr_t)align - 1);
        VirtualFree(probe, 0, MEM_RELEASE);
        void *p = VirtualAlloc((void *)a, size, MEM_RESERVE, PAGE_NOACCESS);
        if (p != NULL) {
            return p;
        }
    }
    return NULL;
}

void
velo_addrspace_release(void *base, size_t size)
{
    (void)size;
    if (base != NULL) {
        VirtualFree(base, 0, MEM_RELEASE);
    }
}

bool
velo_addrspace_commit(void *addr, size_t size)
{
    return VirtualAlloc(addr, size, MEM_COMMIT, PAGE_READWRITE) != NULL;
}

void
velo_addrspace_decommit(void *addr, size_t size)
{
    VirtualFree(addr, size, MEM_DECOMMIT);
}

#else /* POSIX */

#include <sys/mman.h>
#include <unistd.h>

#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif

#define ADDRSPACE_NONE_FLAGS (MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE)

size_t
velo_addrspace_page_size(void)
{
    long page = sysconf(_SC_PAGESIZE);
    return page > 0 ? (size_t)page : (size_t)4096;
}

void *
velo_addrspace_reserve(size_t size, size_t align)
{
    size_t want = size + align;
    void *p = mmap(NULL, want, PROT_NONE, ADDRSPACE_NONE_FLAGS, -1, 0);
    if (p == MAP_FAILED) {
        return NULL;
    }
    uintptr_t lo = (uintptr_t)p;
    uintptr_t a = (lo + align - 1) & ~((uintptr_t)align - 1);
    if (a > lo) {
        munmap(p, a - lo);
    }
    uintptr_t end = lo + want;
    if (end > a + size) {
        munmap((void *)(a + size), end - (a + size));
    }
    return (void *)a;
}

void
velo_addrspace_release(void *base, size_t size)
{
    if (base != NULL) {
        munmap(base, size);
    }
}

bool
velo_addrspace_commit(void *addr, size_t size)
{
    return mprotect(addr, size, PROT_READ | PROT_WRITE) == 0;
}

void
velo_addrspace_decommit(void *addr, size_t size)
{
    /* A fresh PROT_NONE mapping over the range drops its pages in one call. */
    if (mmap(addr, size, PROT_NONE, ADDRSPACE_NONE_FLAGS | MAP_FIXED, -1, 0) ==
        MAP_FAILED) {
        (void)madvise(addr, size, MADV_DONTNEED);
        (void)mprotect(addr, size, PROT_NONE);
    }
}

#endif
