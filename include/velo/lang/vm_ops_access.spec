/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_access.spec
 * @brief VM opcode family "access": Copy-on-write privatisation, indexing, indexed store and slicing.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg = local slot (low 24) packed with the local's
 * static kind (high 8) via VELO_CONTAINER_ARG. If that
 * local is a FOREIGN compound (owned by another task's
 * pool, shared across a spawn boundary), deep-copy it
 * into this task's pools and rebind the local —
 * copy-on-write before a mutation. The static kind
 * drives the compound-vs-scalar and pool test tag-free
 * (de-box Phase 5).                                   (0
 * -> 0) */
VELO_OP(COW_LOCAL, 0, 0, PACKED, "arg = local slot (low 16) packed with a print_types offset (high 16), VELO_COW_LOCAL_SLOT/_OFFSET; via VELO_CONTAINER_ARG.")

/* arg = the stored value's static kind. If TOS is a
 * foreign compound, deep-copy it into this task's pools
 * (in place) — privatise a value before storing it into
 * an owned aggregate. Static-kind-driven (de-box Phase
 * 5; a scalar kind is a no-op).                  (1 ->
 * 1) */
VELO_OP(COW_VALUE, 1, 1, INDEX, "arg = print_types offset of the stored value's type (VELO_COW_VALUE offset).")

/* push base[idx] (pops idx then base). arg = the base's
 * static type kind, so the VM dispatches by type not the
 * tag (de-box D; VELO_LT_ANY -> tag).       (2 -> 1) */
VELO_OP(INDEX, 2, 1, KIND, "push base[idx] (pops idx then base). arg = the base's static type kind, so the VM dispatches by ...")

/* xs[i]=v; pop v, idx, list; store in place. arg =
 * VELO_STORE_ARG(the base's static kind (de-box D), the
 * value's static kind for an Array base, else 0)
 * (gitea #72 S3a).                            (3 -> 0) */
VELO_OP(SET_INDEX, 3, 0, PACKED, "xs[i]=v; pop v, idx, list; store in place. arg = VELO_STORE_ARG(base kind, value kind if an Array base).")

/* push base[start:stop:step] for a string or list: a NEW string/list over
 * a strided walk of the normalised [lo, hi) range (Python semantics; a
 * dynamic zero step faults, matching range()). Pops step (if present),
 * then stop (if present), then start (if present), then base. arg via
 * VELO_SLICE_ARG packs the base's static kind with the three
 * has_start/has_stop/has_step presence bits. (1..4 -> 1) */
VELO_OP(SLICE, VAR, 1, PACKED, "push base[start:stop:step] for a string or list: a NEW string/list over a strided walk of the ...")
