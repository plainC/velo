/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: GPL-2.0-or-later WITH AdditionRef-Velo-Tool
 */

/**
 * @file vm_ops_tensor.spec
 * @brief VM opcode family "tensor": Array/Tensor storage, views and compute kernels (gitea #49).
 *
 * An X-macro table (see vm_ops.spec for the row format and the fixed family
 * order that fixes the opcode NUMBERS). Contains nothing but VELO_OP(...) rows
 * and the comments that document them.
 */

/* `Array[F32](n)` / `Array[F32, 8]()` /
 * `Tensor[F32, [2, 3]]()` — pop RANK extents (ints,
 * axis 0 deepest), push a zero-filled storage block in
 * the dtype held in the low byte of arg, with the rank
 * in the next (gitea #49 T3, shaped in T4). The shape
 * rides the STACK for every spelling, and the static
 * ones simply push constants: a second opcode would have
 * bought a few instructions and a second place for the
 * shape rule to live. A shape outside
 * 1..VELO_ARRAY_MAX_LEN (per axis and in total) is a
 * positioned runtime fault — the checker already refuses
 * every STATIC one outside it, so this arm is the
 * dynamic rank-1 length's.            (rank -> 1) */
VELO_OP(ARRAY_NEW, VAR, 1, PACKED, "`Array[F32](n)` / `Array[F32, 8]()` / `Tensor[F32, [2, 3]]()` -- pop RANK extents (ints, axis 0 ...")

/* `t[i, j]` — pop `arg` indices (axis 0 deepest)
 * and the array below them, push the WIDENED element
 * (gitea #49 T4). Rank 1 uses the ordinary INDEX op;
 * this exists because that one is shared with lists,
 * dicts and strings and takes exactly one index.
 * (arg + 1 -> 1) */
VELO_OP(TENSOR_INDEX, VAR, 1, COUNT, "`t[i, j]` -- pop `arg` indices (axis 0 deepest) and the array below them, push the WIDENED ...")

/* `t[i, j] = v` — pop the VALUE, then n indices
 * (axis 0 deepest), then the array; store NARROWED.
 * arg = VELO_STORE_ARG(n, the value's static kind)
 * (gitea #72 S3a).                  (n + 2 -> 0) */
VELO_OP(TENSOR_INDEX_SET, VAR, 0, PACKED, "`t[i, j] = v` -- arg=VELO_STORE_ARG(n, value kind); pop the VALUE, then n indices (axis 0 deepest), then ...")

/* `t[i, j] [+-]= v` — push the element named
 * by the array and `arg` indices ALREADY on the stack,
 * leaving them there for the store that follows.
 * (arg + 1 -> arg + 2)
 *
 * THE RANK-N ANALOGUE OF `DUP2`, and it exists for
 * exactly DUP2's reason: a read-modify-write must
 * evaluate its target's subexpressions ONCE. Re-pushing
 * them instead is a silent VM/native divergence, since
 * the C backend spills the whole multi-index into one
 * temp array — MEASURED in review as `t[bump(1), 0] +=
 * 3` printing "bump" twice on the VM and once
 * natively. DUP2 cannot serve here because it copies
 * exactly two slots and a rank-n target is
 * `arg + 1`. */
VELO_OP(TENSOR_INDEX_PEEK, 0, 1, COUNT, "`t[i, j] [+-]= v` -- push the element named by the array and `arg` indices ALREADY on the stack, ...")

/* `t[i]` at a RUN-TIME index — pop `arg` indices
 * (axis 0 deepest) and the array below them, push a
 * ZERO-COPY view of rank `ndim - arg` over the axes the
 * indices did not name (gitea #119). `arg` is always
 * FEWER than the receiver's rank — an equal count is an
 * ELEMENT read and compiles to INDEX / TENSOR_INDEX
 * instead, which is the distinction
 * `velo_ast_tensor_index_is_view` makes once for both
 * backends. An out-of-range index on any named axis is
 * the SAME positioned fault the element read raises,
 * because `velo_lang_array_row` bounds-checks through
 * `velo_tensor_offset`.          (arg + 1 -> 1) */
VELO_OP(TENSOR_ROW, VAR, 1, COUNT, "`t[i]` at a RUN-TIME index -- pop `arg` indices (axis 0 deepest) and the array below them, push ...")

/* `t.reshape[…]()` — pop `arg` extents (axis 0
 * deepest) and the array below them, push a ZERO-COPY
 * view. Faults if the receiver is not contiguous.
 * (arg + 1 -> 1) */
VELO_OP(TENSOR_RESHAPE, VAR, 1, COUNT, "`t.reshape[...]()` -- pop `arg` extents (axis 0 deepest) and the array below them, push a ...")

/* `t.transpose()` — pop the array, push a
 * ZERO-COPY view with every axis reversed. (1 -> 1) */
VELO_OP(TENSOR_TRANSPOSE, 1, 1, NONE, "`t.transpose()` -- pop the array, push a ZERO-COPY view with every axis reversed.")

/* `t.slice[lo, hi]()` / `t.slice[lo, hi,
 * step]()` — pop, when `arg` is 1, a `step` too
 * (popped FIRST, since it compiles last); then pop
 * `hi`, `lo` and the array, push a ZERO-COPY
 * rank-preserving view of the half-open range on
 * axis 0 (positive `step` only, gitea #65 S2;
 * `arg` 0 means "no step arg", equivalent to
 * step 1 — the pre-S2 shape, unchanged).
 * (3 or 4 -> 1) */
VELO_OP(TENSOR_SLICE, VAR, 1, FLAG, "`t.slice[lo, hi]()` / `t.slice[lo, hi, step]()` -- pop, when `arg` is 1, a `step` too (popped ...")

/* THE COMPUTE KERNELS (gitea #49 T5). Each pops its operands and pushes a
 * NEW array minted in the run's pool — the only opcodes here that allocate
 * one. The arithmetic itself is never spelled in vm.c: every one of them
 * calls the shared core in `velo/lang/tensorkern.h`, which is the same C
 * the emitted program runs, so the two backends cannot compute two
 * different answers. */
/* `a + b` / `a - b` / `a * b` / `a / b`,
 * elementwise — pop `b` then `a`, push a new tensor
 * of their common type. `arg` is the @ref
 * velo_tensor_op_t.                       (2 -> 1) */
VELO_OP(TENSOR_BINOP, 2, 1, FLAG, "`a + b` / `a - b` / `a * b` / `a / b`, elementwise -- pop `b` then `a`, push a new tensor of ...")

/* the same four operators with ONE operand
 * a BROADCAST SCALAR (gitea #116) — pop the right
 * operand then the left, IN SOURCE ORDER whichever
 * one is the tensor, and push a new tensor of the
 * tensor operand's type. `arg` packs both facts the
 * arm needs: `(op << 1) | scalar_is_right`, since two
 * of the four operators do not commute and the emitted
 * code must not have to re-derive which side the
 * program wrote. The scalar arrives already widened to
 * the chain's class (the compiler emits an `I2F` after
 * an int scalar in a float chain), so this arm reads
 * one field and never the value tag.   (2 -> 1) */
VELO_OP(TENSOR_BINOP_SCALAR, 2, 1, PACKED, "the same four operators with ONE operand a BROADCAST SCALAR (gitea #116) -- pop the right ...")

/* `a.matmul(b)` — pop `b` then `a`, push a new
 * rank-2 tensor. `arg` is 1 for the `matmul_accel`
 * spelling (T6-3), which lets the delegation seam
 * answer and so may reassociate the reduction, and 0
 * for `matmul`, which is the exact T5 kernel. ONE
 * opcode with a flag, the way BINOP carries its
 * operator, rather than a second opcode whose VM arm
 * would be a copy of this one. (2 -> 1) */
VELO_OP(TENSOR_MATMUL, 2, 1, FLAG, "`a.matmul(b)` -- pop `b` then `a`, push a new rank-2 tensor.")

/* `t.relu()` — pop the array, push a new one of
 * the same type.                         (1 -> 1) */
VELO_OP(TENSOR_RELU, 1, 1, NONE, "`t.relu()` -- pop the array, push a new one of the same type.")

/* `t.sum()` — pop the array, push a float (a
 * float-format receiver) or an int.      (1 -> 1) */
VELO_OP(TENSOR_SUM, 1, 1, NONE, "`t.sum()` -- pop the array, push a float (a float-format receiver) or an int.")

/* `t.mean()` (gitea #118, classifier C5) — pop
 * the array, push a float: sum()/count, ONE
 * division, the SAME accumulator `TENSOR_SUM`
 * reads. FLOAT-CLASS ONLY (the checker's own
 * refusal).                              (1 -> 1) */
VELO_OP(TENSOR_MEAN, 1, 1, NONE, "`t.mean()` (gitea #118, classifier C5) -- pop the array, push a float: sum()/count, ONE ...")

/* `t.sum(axis=k)` / `t.mean(axis=k)`
 * (gitea #118, classifier C5) — pop the axis (an
 * int), then the array, push a new RANK-1 tensor of
 * the receiver's own format. `arg` is 1 for the
 * `mean` spelling (divide the reduced axis's
 * accumulator by its extent once, before the
 * single narrowing store) and 0 for `sum`, the
 * SAME one-opcode-plus-flag economy
 * `VELO_OP_TENSOR_MATMUL`'s own doc names.
 * (2 -> 1) */
VELO_OP(TENSOR_REDUCE_AXIS, 2, 1, FLAG, "`t.sum(axis=k)` / `t.mean(axis=k)` (gitea #118, classifier C5) -- pop the axis (an int), then ...")

/* `t.exp()` / `t.log()` / `t.sigmoid()` /
 * `t.tanh()` / `t.erf()` / `t.gelu()` — pop the
 * array, push a new one of the same (FLOAT-CLASS
 * ONLY) type. `arg` is a `velo_tensor_unary_op_t`
 * selecting which, the same ONE-opcode-plus-flag
 * economy VELO_OP_TENSOR_MATMUL's own doc names —
 * an opcode per kernel would be copies of an
 * identical VM arm.                      (1 -> 1) */
/* `t.abs()` / `abs(t)` -- RELU's twin: pop the array, push a new one of
 * the same type (a float or an integer storage format).  (1 -> 1) */
VELO_OP(TENSOR_ABS, 1, 1, NONE, "`t.abs()` -- pop the array, push a new one of the same type.")

VELO_OP(TENSOR_UNARYFN, 1, 1, FLAG, "`t.exp()` / `t.log()` / `t.sigmoid()` / `t.tanh()` / `t.erf()` / `t.gelu()` -- pop the array, ...")

/* `t.softmax(axis=k, causal=c)` — pop the causal
 * flag (a bool) and the axis (an int), the axis
 * first when `arg` is 1 (the program wrote causal=
 * first), then the array; push a new one of the
 * same type. The compiler pushes an absent
 * operand's default (axis 0, causal False).
 *                                        (3 -> 1) */
VELO_OP(TENSOR_SOFTMAX, 3, 1, FLAG, "`t.softmax(axis=k, causal=c)` -- pop the causal flag and the axis (the axis first when arg is ...")

/* `t.layer_norm(g, b, eps=e)` — pop eps (a float),
 * the shift, the scale, then the array; push a new
 * one of the same type. The compiler pushes an
 * absent eps's default.                  (4 -> 1) */
VELO_OP(TENSOR_LAYER_NORM, 4, 1, NONE, "`t.layer_norm(g, b, eps=e)` -- pop eps, the shift, the scale, then the array, push a new ...")

/* `t.rms_norm(g, eps=e)` — pop eps (a float), the
 * scale, then the array; push a new one of the same
 * type.                                  (3 -> 1) */
VELO_OP(TENSOR_RMS_NORM, 3, 1, NONE, "`t.rms_norm(g, eps=e)` -- pop eps, the scale, then the array, push a new one of the same ...")

/* `t.take(ids)` — pop the ids (a List[int]), then
 * the array; push a new array of the receiver's
 * format with len(ids) along axis 0.     (2 -> 1) */
VELO_OP(TENSOR_TAKE, 2, 1, NONE, "`t.take(ids)` -- pop the ids (a List[int]), then the array, push the gathered elements or ...")

/* `t.max()` / `t.argmax()` (`arg` 1) — pop the
 * array, push its largest element (the receiver's
 * class) or that element's position (an int).
 *                                        (1 -> 1) */
VELO_OP(TENSOR_MAX, 1, 1, FLAG, "`t.max()` / `t.argmax()` (arg 1) -- pop the array, push its largest element or that ...")

/* `t.top_k(k)` — pop k (an int), then the array;
 * push a List[int] of k positions.       (2 -> 1) */
VELO_OP(TENSOR_TOP_K, 2, 1, NONE, "`t.top_k(k)` -- pop k, then the array, push a List[int] of the k largest elements' positions ...")

/* `t.normalize(eps=e)` — pop eps (a float), then
 * the array; push a new one of the same type. The
 * compiler pushes an absent eps's default.
 *                                        (2 -> 1) */
VELO_OP(TENSOR_NORMALIZE, 2, 1, NONE, "`t.normalize(eps=e)` -- pop eps, then the array, push a new one of the same type.")

/* THE FUSED-CHAIN PAIR (gitea #50 tensor-fp fix) — the VM's twin of the C
 * backend's automatic elementwise fusion (gitea #49 N3). `compile_expr`
 * on a chain like `a * b + c` still emits nested TENSOR_BINOPs (each one
 * an independent, materialised, narrowed-to-storage-format array); these
 * two opcodes appear ONLY around a `<name> = <chain>` binding
 * (compiler.c's `compile_fused_bind`) where the chain has depth >= 2, and
 * they choose the SAME runtime arm the emitted C's guarded `if` does — see
 * fuse.h for why leaving the VM on the always-materialise path is a
 * silent divergence from native's single-rounding answer. */
/* arg=nleaves; PEEKS (does not pop) the top
 * `nleaves` stack slots — the chain's distinct
 * leaves, pushed by the compiler in
 * `velo_ast_fuse_collect_leaves` order — and pushes
 * ONE bool: the numerical guard is disarmed AND every
 * leaf agrees in shape with the first and is
 * contiguous (mirrors `velo_cgtensor_flat` /
 * `_fuse_ok` exactly, so the two backends can never
 * choose different arms for the same runtime state).
 * Any BROADCAST SCALAR operands sit BELOW these
 * slots (gitea #116) and are deliberately out of
 * the peek: contiguity and shape agreement are
 * questions about a block.        (nleaves ->
 * nleaves+1) */
VELO_OP(TENSOR_FUSE_TEST, 0, 1, COUNT, "arg=nleaves; PEEKS (does not pop) the top `nleaves` stack slots -- the chain's distinct leaves, ...")

/* arg=index into the chunk's `fuse_recipes`
 * pool (bytecode.h). Pops `recipe->nleaves` arrays
 * (the same leaves FUSE_TEST peeked, in the same
 * order) and then `recipe->nscalars` broadcast scalars
 * below them (gitea #116), and pushes ONE new array:
 * `recipe`'s postfix program evaluated per element in
 * a single double/int64 accumulator, narrowed to the
 * storage format exactly once — @ref
 * velo_lang_array_fused_eval (array.c). Emitted only
 * right after a TRUE FUSE_TEST; the FALSE arm
 * re-compiles the chain ordinarily instead
 * (compile_fused_bind), which is why this opcode has
 * no unfused fallback of its own. (nleaves -> 1) */
VELO_OP(TENSOR_FUSED_BINOP, VAR, 1, INDEX, "arg=index into the chunk's `fuse_recipes` pool (bytecode.h).")
