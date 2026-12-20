<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Slices with step — design of record (gitea #65)

**ALL DEC-65-* RULED (user, 2026-09-05): the recommendations below are accepted
as ruled.** Slice 1 of §5 is **SHIPPED** (list/str subscript step, both
backends). **Slice 2 of §5 is SHIPPED** (tensor slice step,
`t.slice[lo, hi, step]`, positive-only, both backends). The census (§2) is the
argument of record.

## 1. The ask

gitea #65, "slices with step": `a[lo:hi:step]`. velo already has slicing; this
adds the third `:step` segment (`a[::2]`, `a[::-1]`, `a[1:9:3]`).

## 2. Census (grounded) — TWO independent slicing mechanisms, both anticipating step

- **List/str subscript `xs[1:3]` / `s[1:3]`** — COPY-based, full Python
  semantics (clamped, never faults). `VELO_AST_SLICE` (`a`=base, `b`=start,
  `c`=stop; the node's `items[]` slot is UNUSED). Parser at parser.c:1285-1372
  ("no step yet" at :1286). Bounds via `velo_lang_slice_bounds` (int_ops.h:110,
  doc: "Python slice-bound normalisation (step 1)"). VM `VELO_OP_SLICE`
  (vm.c:3700 — mints a fresh string/list, shallow-copies). Native
  `velo_cgstr_slice`/`velo_cglist_i64_slice` (cgobj.h). A step here is a
  **strided COPY loop**, a genuinely new mechanism.
- **Tensor `t.slice[lo,hi]()`** — a zero-copy stride VIEW, axis-0 only,
  compile-time-CONSTANT bounds (the result shape `[hi-lo]` is baked into the
  static `Tensor[T,[…]]` type). The METHOD form (a comma bracket), NOT a
  subscript `:` (`t[1:3]` is a type error today). `velo_lang_array_slice`
  (array.c:268) / `velo_cgarray_slice` (cgarray.h:305) set
  `offset += lo*strides[0]`, leaving `strides` untouched. A step here is
  **stride MULTIPLICATION** — `strides[0] *= step` — and `velo_tensor_offset`
  (dtype.h:434) is already sign-agnostic, so it rides the existing view
  machinery near-free. The T4 doc (tensor-design.md:920) already deferred "a
  step in a slice."
- **Zero-step precedent:** `range(a,b,step)` already faults at RUNTIME on a zero
  step even for a literal `0` (vm.c:3285; no static check in typecheck.c).
- The two mechanisms share only design vocabulary (start/stop/step), no code.
  So step is TWO slices, not one.

## 3. The design (ruled)

**Two independent slices, list/str first (the headline `a[::2]`/`a[::-1]`),
tensor step second (near-free).**

- **Subscript step (list/str)** rides the `VELO_AST_SLICE` node's unused
  `items[0]` slot (no struct change): `a`=base, `b`=start, `c`=stop,
  `items[0]`=step (or absent). The step is an ordinary RUNTIME int expression.
  Lowering is a strided copy loop `for k in range(lo,hi,step): out[j++]=src[k]`
  reusing `velo_lang_slice_bounds` (which extends to a step, its own doc's
  "step 2"). **Negative step is in v1** (`a[::-1]` reversal — a backward copy
  loop with normalized bounds).
- **Tensor step** is a third bracket arg `t.slice[lo,hi,step]` (relax
  `check_tensor_view`'s `nb!=2` to admit 3, fold the third arg like `lo`/`hi`):
  `strides[0] *= step`, `shape[0] = ceil((hi-lo)/step)`. The step is a
  compile-time CONSTANT (the static-shape guarantee requires it — a non-const
  step is a clean error). **Negative tensor step is DEFERRED** (v1 positive-only,
  clean error): a negative stride + the reversed-offset formula
  (`offset = base + (hi-1)*stride`) is unexercised representation territory
  best done as its own follow-on.
- **Zero step:** a **literal** zero (`a[::0]`, both forms) is a **compile
  error** — improving on `range()`'s fault-only, per the "static violation →
  compile error where the compiler can see it" principle (#73 constraint 3). A
  **dynamic** zero (a runtime step that evaluates to 0, list/str only since
  tensor step is const) is a **runtime fault** (matching range's message
  family).

## 4. Decisions (DEC-65-*) — RULED

- **DEC-65-1 — Two slices**: slice 1 list/str subscript step; slice 2 tensor
  step. RULED.
- **DEC-65-2 — Negative step**: list/str YES (v1); tensor DEFERRED (v1
  positive-only, clean error on a negative tensor step). RULED.
- **DEC-65-3 — Zero step**: literal = compile error; dynamic = runtime fault.
  RULED.
- **DEC-65-4 — Constness**: tensor step compile-time constant (folded, clean
  error on non-const); list/str step is a runtime expression. RULED.
- **DEC-65-5 — Representation**: subscript step = `VELO_AST_SLICE` `items[0]`
  (no struct change); tensor step = third bracket arg. RULED.

## 5. Slice ladder

1. **List/str subscript step `xs[a:b:c]` / `s[a:b:c]`** — **SHIPPED**. Parser:
   a second `:step` segment inside the SLICE branch, stored into `items[0]`
   (no struct change). Checker: the step types as int; a LITERAL-zero step is
   a compile error, a dynamic (non-literal) one is deferred to a runtime fault.
   Lowering: `velo_lang_slice_bounds` (int_ops.h) extended with a `step`
   parameter matching CPython's `slice.indices()` exactly (including the
   negative-step defaults), plus a new `velo_lang_slice_count` for the strided
   element count (the walk can overshoot the stop bound, so it is not
   `(hi-lo)/step`). VM: `VELO_OP_SLICE` gained a `has_step` presence bit and a
   strided copy loop. Native: the ORIGINAL `velo_cgstr_slice`/
   `velo_cglist_i64_slice` stay behaviourally unchanged (no step, never
   faults); a SEPARATE `_step` twin of each (threading `velo_error_code_t
   *velo__err`) is emitted only when a step is present, so a step-less program
   never has to carry the fault latch. Pins: parity + codegen on `xs[::2]`,
   `xs[::-1]`, `xs[1:9:3]`, `xs[9:0:-2]`, `s[::2]`, `s[::-1]`, `s[1:9:3]`,
   empty results, a step larger than the range, the literal-zero compile
   error, and the dynamic-zero fault (pinned separately for a list and a
   string receiver — `velo_cgstr_slice_step`'s zero-step arm is a distinct
   early return from the list one). README's former "Step (`s[a:b:c]`) is a
   follow-up" line now documents the shipped feature.
2. **Tensor step** `t.slice[lo,hi,step]` — **SHIPPED**. Checker
   (`check_tensor_view`, typecheck.c): `nb != 2` relaxed to admit `nb == 3`;
   the third bracket arg folds through the SAME `fold_generic_value_arg` `lo`/
   `hi` use, and a literal/folded zero or a negative value is a compile error
   (a non-const step is a compile error too, since folding is how the static
   result shape gets its extent). A folded step is also bounded to
   `VELO_ARRAY_MAX_LEN`, the same way `reshape` bounds an extent — an
   UNbounded step made the ceil computation below, and the stride
   multiplication it feeds, signed-overflow UB for a step near INT64_MAX
   (found in review, both fixed: the guard here, and the ceil rewritten to
   never add `step` before dividing). VM (`velo_lang_array_slice`, array.c)
   and native (`velo_cgarray_slice`, cgarray.h) both gained a `step`
   parameter: `strides[0] *= step`, `shape[0] = ceil((hi - lo) / step)`
   (`1 + (hi - lo - 1) / step`, overflow-free since `velo_tensor_slice_ok`
   already guarantees `hi > lo`), `offset += lo * strides[0]` unchanged; the
   shared `velo_tensor_slice_ok`/`_offset` untouched, exactly per plan. The
   opcode (`VELO_OP_TENSOR_SLICE`) reuses the presence-flag shape
   `matmul_accel` already established: `arg` says whether a third value was
   pushed, so a step-less program's bytecode is bit-for-bit what it was before
   this slice. `velo_ast_view_arg` (ast.c) — already the one accessor both
   backends read the bracket through — was made bounds-safe (`NULL` past the
   bracket's actual arity) rather than adding a second name for "the optional
   third arg".

   **Pinned in the tree**: codegen-parity `tensor_slice_step` (native == VM,
   an absolute VM value too, rank 1) and `tensor_slice_step_axis0_only`
   (rank 2 — the property a rank-1 case cannot see: a stepped slice touches
   ONLY `strides[0]`, pinned by reading every column of a row the step
   skipped over; review found this axis unpinned on the native side by
   planting an all-axes stride bug that the rank-1 case did not catch), four
   typecheck cases for the zero/negative/non-const/too-large compile errors,
   and a VM unit-test case for the raw `velo_lang_array_slice` stride math.
   **Probed by hand during development, not checked in**: `tools/parity.sh`
   and `tools/parity-asan.sh` over a standalone program covering a 1-D step,
   a 2-D step, step == the remaining range, step > the remaining range,
   explicit `step=1` vs. the two-arg spelling, and a slice-of-a-slice
   composing two steps — all byte-identical native/VM and ASan-clean, but a
   probe that lives nowhere in the tree is a claim about that run, not a
   pin, so it is named separately here rather than folded into "Pins".
3. (Future, recorded) negative tensor step (reversed offset + negative stride);
   per-axis tensor slicing (separate T4 deferral).

## 6. Naming

No new names — `step` is the third slice segment / third bracket arg, existing
grammar. The subscript `a[b:c:d]` is standard Python; the tensor
`t.slice[lo,hi,step]` extends an existing method's bracket arity. Nothing to
freeze beyond what slicing already established.

---

**Slice 1 and slice 2 are both SHIPPED.** The deferred items (negative tensor
step, per-axis tensor slicing) are recorded, not built.
