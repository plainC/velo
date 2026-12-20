/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_scalar.spec
 * @brief VM opcode family "scalar": Typed scalar operators: int, str, ref-identity and float arithmetic/comparison, plus the int/bool widenings. There is no generic tag-dispatched binary op.
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* Typed scalar binary ops — the ONLY binary-operator opcodes. The compiler
 * lowers each operator to the typed form for its operands' static types:
 * ADD_INT/… (both int; raw int64 slots, no tag), ADD_FLOAT/… (float or
 * mixed; raw double), CONCAT_STR / EQ_STR / NE_STR (string), EQ_REF /
 * NE_REF (reference identity). There is no generic tag-dispatched binary op
 * (the former VELO_OP_ADD..GE were removed once the checker guaranteed a
 * typed lowering): a binary operator whose operands lack a recorded static
 * type is a compile error (compile_binary), and the checker rejects any
 * operator its operands do not support, so the VM never inspects a runtime
 * tag to apply an operator. */
/* int a+b -> int. */
VELO_OP(ADD_INT, 2, 1, NONE, "int a+b -> int.")

/* int a-b -> int. */
VELO_OP(SUB_INT, 2, 1, NONE, "int a-b -> int.")

/* int a*b -> int. */
VELO_OP(MUL_INT, 2, 1, NONE, "int a*b -> int.")

/* int a//b -> int (floor; faults on /0). */
VELO_OP(FLOORDIV_INT, 2, 1, NONE, "int a//b -> int (floor; faults on /0).")

/* int a%b -> int (floor modulo; faults on /0). */
VELO_OP(MOD_INT, 2, 1, NONE, "int a%b -> int (floor modulo; faults on /0).")

/* int a**b -> int (faults on negative exponent). */
VELO_OP(POW_INT, 2, 1, NONE, "int a**b -> int (faults on negative exponent).")

/* int a&b -> int. */
VELO_OP(BITAND_INT, 2, 1, NONE, "int a&b -> int.")

/* int a|b -> int. */
VELO_OP(BITOR_INT, 2, 1, NONE, "int a|b -> int.")

/* int a^b -> int. */
VELO_OP(BITXOR_INT, 2, 1, NONE, "int a^b -> int.")

/* int a<<b -> int (faults if b outside [0,63]). */
VELO_OP(SHL_INT, 2, 1, NONE, "int a<<b -> int (faults if b outside [0,63]).")

/* int a>>b -> int (faults if b outside [0,63]). */
VELO_OP(SHR_INT, 2, 1, NONE, "int a>>b -> int (faults if b outside [0,63]).")

/* int a==b -> bool. */
VELO_OP(EQ_INT, 2, 1, NONE, "int a==b -> bool.")

/* int a!=b -> bool. */
VELO_OP(NE_INT, 2, 1, NONE, "int a!=b -> bool.")

/* int a<b  -> bool. */
VELO_OP(LT_INT, 2, 1, NONE, "int a<b -> bool.")

/* int a<=b -> bool. */
VELO_OP(LE_INT, 2, 1, NONE, "int a<=b -> bool.")

/* int a>b  -> bool. */
VELO_OP(GT_INT, 2, 1, NONE, "int a>b -> bool.")

/* int a>=b -> bool. */
VELO_OP(GE_INT, 2, 1, NONE, "int a>=b -> bool.")

/* int -a -> int. */
VELO_OP(NEG_INT, 1, 1, NONE, "int -a -> int.")

/* int ~a -> int. */
VELO_OP(BITNOT_INT, 1, 1, NONE, "int ~a -> int.")

/* str a==b -> bool (byte compare, tag-free). */
VELO_OP(EQ_STR, 2, 1, NONE, "str a==b -> bool (byte compare, tag-free).")

/* str a!=b -> bool (byte compare, tag-free). */
VELO_OP(NE_STR, 2, 1, NONE, "str a!=b -> bool (byte compare, tag-free).")

/* str a<b  -> bool (byte-lexicographic, tag-free). */
VELO_OP(LT_STR, 2, 1, NONE, "str a<b -> bool (byte-lexicographic, tag-free).")

/* str a<=b -> bool (byte-lexicographic, tag-free). */
VELO_OP(LE_STR, 2, 1, NONE, "str a<=b -> bool (byte-lexicographic, tag-free).")

/* str a>b  -> bool (byte-lexicographic, tag-free). */
VELO_OP(GT_STR, 2, 1, NONE, "str a>b -> bool (byte-lexicographic, tag-free).")

/* str a>=b -> bool (byte-lexicographic, tag-free). */
VELO_OP(GE_STR, 2, 1, NONE, "str a>=b -> bool (byte-lexicographic, tag-free).")

/* str a+b -> str (pool concat, tag-free). */
VELO_OP(CONCAT_STR, 2, 1, NONE, "str a+b -> str (pool concat, tag-free).")
/* `s = s + piece`: the value CONCAT_STR gives, on a buffer consecutive appends
 * share (velo_lang_string_append). arg 0: in the pass's pool; arg
 * VELO_LL_ARG(1, dslot1): an append onto a stored place, in the long-lived
 * pool of the store's region (LL_COPY's dslot1). */
VELO_OP(APPEND_STR, 2, 1, PACKED, "str a+b -> str (pool append, sharing a's buffer when a ends at the open tail); arg=VELO_LL_ARG(1, dest): in the store's long-lived pool.")

/* `s * n`: pop the int count, then the str; a count <= 0 gives the empty str.
 * arg=1 is `n * s`: the str is on top, the count below it. */
VELO_OP(REPEAT_STR, 2, 1, FLAG, "str a, int n -> str (a repeated n times, into the pool); arg=1: the operands were written `n * s` (str on top, count below).")

/* A flattened str `+` chain: arg=N (>= 2); pop N strs, push their ONE
 * concatenation. A left-associative chain of N operands compiled as N-1
 * CONCAT_STRs would mint a pooled intermediate per prefix (quadratic bytes). */
VELO_OP(CONCAT_STR_N, VAR, 1, COUNT, "arg=N; pop N strs -> push their one concatenation (a flattened str `+` chain).")

/* De-boxed reference equality: emitted when BOTH operands are statically a
 * reference type (struct / protocol / sum / None). Structs compare by
 * IDENTITY and None is the NULL object pointer (Phase 3), so the object
 * pointers compare directly (`node == None` -> is-NULL, `a == b` ->
 * same-instance) without the generic EQ's runtime-tag dispatch — the
 * struct-identity / None-is-NULL semantics of the former generic EQ. */
/* ref a==b -> bool (pointer compare, tag-free). */
VELO_OP(EQ_REF, 2, 1, NONE, "ref a==b -> bool (pointer compare, tag-free).")

/* ref a!=b -> bool (pointer compare, tag-free). */
VELO_OP(NE_REF, 2, 1, NONE, "ref a!=b -> bool (pointer compare, tag-free).")

/* De-boxed typed FLOAT ops: emitted when BOTH operands are statically
 * `float`. Sound because a statically-float value is always FLOAT-tagged at
 * runtime (scalar + container-element int->float widening; proven by a
 * corpus-wide assert), so the handler reads raw .as.f without the tag. A
 * mixed int/float pair widens its int side (I2F) and then uses these float
 * ops too. Float has no `%` or bitwise forms. */
/* float a+b -> float. */
VELO_OP(ADD_FLOAT, 2, 1, NONE, "float a+b -> float.")

/* float a-b -> float. */
VELO_OP(SUB_FLOAT, 2, 1, NONE, "float a-b -> float.")

/* float a*b -> float. */
VELO_OP(MUL_FLOAT, 2, 1, NONE, "float a*b -> float.")

/* float a/b -> float (faults on /0). */
VELO_OP(DIV_FLOAT, 2, 1, NONE, "float a/b -> float (faults on /0).")

/* float a//b -> float (floor; faults on /0). */
VELO_OP(FLOORDIV_FLOAT, 2, 1, NONE, "float a//b -> float (floor; faults on /0).")

/* float a%b -> float (sign of b; faults on %0). */
VELO_OP(MOD_FLOAT, 2, 1, NONE, "float a%b -> float (sign of b; faults on %0).")

/* round(x, nd): float x, int nd -> float. */
VELO_OP(ROUND_ND, 2, 1, NONE, "round(x, nd): float x to nd digits -> float.")

/* float a**b -> float. */
VELO_OP(POW_FLOAT, 2, 1, NONE, "float a**b -> float.")

/* float a==b -> bool. */
VELO_OP(EQ_FLOAT, 2, 1, NONE, "float a==b -> bool.")

/* float a!=b -> bool. */
VELO_OP(NE_FLOAT, 2, 1, NONE, "float a!=b -> bool.")

/* float a<b  -> bool. */
VELO_OP(LT_FLOAT, 2, 1, NONE, "float a<b -> bool.")

/* float a<=b -> bool. */
VELO_OP(LE_FLOAT, 2, 1, NONE, "float a<=b -> bool.")

/* float a>b  -> bool. */
VELO_OP(GT_FLOAT, 2, 1, NONE, "float a>b -> bool.")

/* float a>=b -> bool. */
VELO_OP(GE_FLOAT, 2, 1, NONE, "float a>=b -> bool.")

/* float -a -> float. */
VELO_OP(NEG_FLOAT, 1, 1, NONE, "float -a -> float.")

/* convert the int on top of the stack to a float (eager
 * int->float widening at a float-typed binding site). (1 -> 1)
 */
VELO_OP(I2F, 1, 1, NONE, "convert the int on top of the stack to a float (eager int->float widening at a float-typed ...")

/* convert the bool on top of the stack to its int value
 * (0/1), so a statically-bool arithmetic operand runs the
 * typed int path (no runtime bool normalization). (1 -> 1) */
VELO_OP(B2I, 1, 1, NONE, "convert the bool on top of the stack to its int value (0/1), so a statically-bool arithmetic ...")
