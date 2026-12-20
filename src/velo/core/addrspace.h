/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file addrspace.h
 * @brief Private, platform-abstracted virtual memory: reserve address space,
 *        commit and decommit pages in it (mmap / VirtualAlloc).
 *
 * Included as @c "velo/core/addrspace.h" (the convention of @c sync.h and
 * @c dynlib.h), so @c <sys/mman.h> / @c <windows.h> stay out of every
 * consumer. A RESERVATION is address space only: no access and no memory
 * until a range in it is committed. Decommitting a range gives its memory
 * back to the operating system and makes it inaccessible again; a later
 * commit of it reads zeros. Every address and length passed to commit and
 * decommit is a multiple of @ref velo_addrspace_page_size.
 */
#ifndef VELO_CORE_ADDRSPACE_H
#define VELO_CORE_ADDRSPACE_H

#include <stdbool.h>
#include <stddef.h>

/** @brief The granularity of commit and decommit (the OS page size). */
size_t velo_addrspace_page_size(void);

/**
 * @brief Reserves @p size bytes of address space starting at a multiple of
 *        @p align, none of it accessible.
 * @param size  Bytes, a multiple of the page size.
 * @param align A power of two, at least the page size.
 * @return The reservation's base, or NULL when the address space is refused.
 */
void *velo_addrspace_reserve(size_t size, size_t align);

/**
 * @brief Gives back a whole reservation from @ref velo_addrspace_reserve.
 * @param base The reservation's base; NULL is a no-op.
 * @param size The size it was reserved with.
 */
void velo_addrspace_release(void *base, size_t size);

/**
 * @brief Makes @p size bytes at @p addr, inside a reservation, readable and
 *        writable.
 * @return false when the system refuses the memory (the range stays as it
 *         was).
 */
bool velo_addrspace_commit(void *addr, size_t size);

/**
 * @brief Returns the memory of @p size committed bytes at @p addr to the
 *        system; the range stays reserved and becomes inaccessible.
 */
void velo_addrspace_decommit(void *addr, size_t size);

#endif /* VELO_CORE_ADDRSPACE_H */
