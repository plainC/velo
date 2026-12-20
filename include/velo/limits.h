/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file limits.h
 * @brief System-wide architectural constraints, capacities, and memory budgets.
 *
 * @details This module defines the absolute upper and lower boundaries of the
 *          project foo architecture. It centralizes compile-time limitations
 *          such as structure byte envelopes, static buffer capacities, and
 *          hardware resource ceilings.
 *
 *          Constants defined within this file are designed to be paired with
 *          compile-time assertions (e.g., VELO_STATIC_ASSERT_GLOBAL) to prevent
 *          feature creep, padding vulnerabilities, or structural bloat from
 *          compromising target footprints.
 *
 * @note    Modifying boundaries in this file can heavily impact memory
 * alignment, flash/RAM footprints, and network packet serialization profiles.
 *          Review cross-platform target constraints before adjusting metrics.
 *
 * @defgroup ArchitecturalLimits System Boundaries & Constraints
 * @{
 */

#ifndef VELO_LIMITS_H
#define VELO_LIMITS_H

/* --- Hardware & Memory Footprint Budgets --- */

/**
 * @brief Maximum permitted byte size for the light (base) task header.
 * @details Tight budget guarding @ref velo_task_header_t against re-bloat. The
 *          base header carries no mailbox; bumping this (or adding a new
 *          capability tier) is fine for a deliberate reason, but an accidental
 *          field addition should fail the static assert and be noticed. Bumped
 *          128 -> 136 for the per-task CPU-time accounting field (@c cpu_ns,
 *          backlog #16); 136 -> 144 for the @c storage pointer (one pointer for
 *          ALL declarative per-task storage, vs. a tier per capability — see
 *          docs/task-storage-spec.md); 144 -> 64 dropping the embedded
 *          ~80-byte exception frame (now reached via @ref velo_task_exception —
 *          a per-thread fallback or the storage block's optional retained
 *          frame). The header is now scheduling fields + the storage pointer.
 *          64 -> 72 for the @c stdio pointer (three stream slots a child
 *          inherits; the header had no spare bytes for an id). It stays past
 *          the first cache line, read only at a print and a spawn.
 */
#define VELO_LIMIT_TASK_HEADER_STRUCT_BYTES 72

/**
 * @brief Maximum permitted byte size for the messaging-tier task header.
 * @details Budget for @ref velo_messaging_task_header_t (base header +
 * mailbox). Kept tight for the same reason as the base budget; tracks the base
 * budget (bumped 160 -> 168 alongside the @c cpu_ns addition; 168 -> 176
 * alongside the @c storage pointer; 176 -> 96 dropping the embedded exception
 * frame from the base). Bumped 96 -> 104 for the NURSERY STACK head
 * (@c nurseries, backlog #60): one task may hold several live nurseries, they
 * share one mailbox, and the drain needs to reach the sibling scopes from the
 * owner pointer it already has. Deliberately paid on this tier rather than as a
 * pointer per @ref VELO_CONFIG_MAX_TASKS registry slot (512 KB of BSS) — a
 * nursery owner is messaging tier by contract, so a light task could never
 * carry one. Still two cache lines. Bumped 104 -> 112 with the base's
 * @c stdio pointer.
 */
#define VELO_LIMIT_MESSAGING_TASK_HEADER_STRUCT_BYTES 112

#endif /* VELO_LIMITS_H */

/** @} */
