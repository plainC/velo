/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_match.spec
 * @brief VM opcode family "match": Pattern-match tests, membership and structural equality.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* arg=sdecls index; pop a value -> push true if it is
 * a struct tagged with that decl (match patterns). (1
 * -> 1) */
VELO_OP(MATCH_TYPE, 1, 1, PACKED, "arg=sdecls index; pop a value -> push true if it is a struct tagged with that decl (match ...")

/* arg=N; pop a list -> push true if it has exactly N
 * elements (sequence pattern; the checker guarantees a
 * list/tuple subject, so no kind read). (1 -> 1) */
VELO_OP(MATCH_SEQ, 1, 1, COUNT, "arg=N; pop a list -> push true if it has exactly N elements (sequence pattern; the checker ...")

/* pop key + dict -> push true if the dict contains
 * key (mapping pattern; the checker guarantees a dict
 * subject, so no kind read). (2 -> 1) */
VELO_OP(MATCH_HASKEY, 2, 1, NONE, "pop key + dict -> push true if the dict contains key (mapping pattern; the checker guarantees a ...")

/* pop key + container -> push whether key is a member: a
 * substring (str), a subsequence (bytes), an element
 * (list/set), or a key (dict). arg = VELO_IN_ARG(flag,
 * the key's kind, the container's STATIC kind) (gitea
 * #412 S1, #72 S3b): the container kind selects the test,
 * the key kind drives the list compare (no value tag is
 * read; the compiler refuses an unrecorded container
 * kind); the checker has verified the operand type.
 * flag = VELO_OP_IN_BYTE selects `int in bytes` BYTE
 * membership (gitea #356 S2) — a str and a bytes container
 * share one runtime object, so the compiler bakes that
 * static decision; 0 everywhere else. `x not in c` is
 * `not (x in c)`. (2 -> 1) */
VELO_OP(IN, 2, 1, PACKED, "pop key + container -> push whether key is a member: a substring (str), a subsequence (bytes), ...")

/* pop b + a -> push their STRUCTURAL equality as a bool
 * (list/tuple element-wise, set by membership, dict by
 * key->value; scalars by value). arg = VELO_EQ_VALUE_ARG(
 * eq_descs offset, negate): bit 0 negates it (`!=`); the
 * offset names the operands' EQUALITY descriptor, which
 * drives the walk instead of the value tags (gitea #72
 * S3b). Emitted for a container `==`/`!=`;
 * the checker verified both operands are the same
 * comparable container type. (2 -> 1) */
VELO_OP(EQ_VALUE, 2, 1, PACKED, "pop b + a -> push their STRUCTURAL equality as a bool (list/tuple element-wise, set by ...")

/* pop two `T | None` cells b + a -> push their equality
 * (docs/optional-design.md DEC-OPT-8): both absent, or both
 * present with equal payloads. arg = VELO_EQ_OPT_ARG(payload
 * kind, negate): bit 0 negates it (`!=`); the payload kind
 * reads the two payloads. A bare operand (a T, None) is
 * WIDENed to the cell first. (2 cells -> 1) */
VELO_OP(EQ_OPT, 2, 1, PACKED, "pop two optional cells b + a -> push whether both are None or both hold equal payloads ...")

/* pop a by-value `T | None` cell -> push its str() text
 * (DEC-OPT-8): `None`, or the payload's text by the baked
 * payload kind (arg), so a char payload renders as its
 * character, not its code point. (1 cell -> 1) */
VELO_OP(STR_OPT, 1, 1, KIND, "arg=payload kind; pop a by-value optional cell -> push `None` or the payload's str() text.")

/* pop b + a, each the ONE pointer slot of a `T | None` over a
 * pointer payload (str, bytes, a container; 0 = None) or of its
 * payload -> push their equality (DEC-OPT-8): both None, or both
 * present and equal. arg = VELO_EQ_OPT_ARG(payload kind, negate);
 * a str / bytes payload compares bytes (velo_cgstr_opt_eq), a
 * container one meets only None (the checker), so its pointers
 * answer. (2 -> 1) */
VELO_OP(EQ_OPT_PTR, 2, 1, PACKED, "pop b + a, two pointer-payload optionals (0 = None) -> push whether both are None or both hold equal payloads ...")

/* pop two sum cells b + a -> push their STRUCTURAL equality
 * (velo_ast_sum_eq_form): both None, or both the
 * same variant and `a.__eq__(b)` (a sub-VM, or the derived
 * routine); two variants are unequal. A variant operand is
 * WIDENed to the cell first. arg = 1 negates it (`!=`); a
 * faulting `__eq__` faults here. (2 cells -> 1) */
VELO_OP(EQ_SUM, 2, 1, FLAG, "pop two sum cells b + a -> push whether both are None or the same variant with a.__eq__(b) ...")
