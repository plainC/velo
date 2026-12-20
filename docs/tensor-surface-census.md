<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Tensor surface census: Velo's Array / Tensor against everyday numpy and PyTorch (gitea #1888)

## Current state (2026-12-04): census done on master 484acea76, epic #1888 filed, DEC-TC-1..15 ruled (a)

A measured map of the `Array` / `Tensor` surface against the numpy and
PyTorch operations everyday code uses, and a tiered slice plan. Nothing
is built by this doc; every name in it is a WORKING name until main
assigns its naming row (`docs/lang/naming.md`; borrowed numpy / torch
spellings are the default, DEC-956-11 (a)).

**Counts.** The reference set has 201 operations (section 1); 168 are
EVERYDAY (rank A 101, rank B 67; rank C 33 is listed but not counted).
Of the 168: **35 HAS, 16 IN PROGRESS** (BIBLE3's K1: softmax,
layer_norm, rms_norm, the tanh GELU, take / embedding, top_k, argmax,
max, normalize, rank-1 broadcast, matvec, Linear, G25's fill and slice
assignment), **7 PARTIAL, 106 MISSING, 4 BY DESIGN**
(implicit dtype promotion, `zero_grad`, `requires_grad`, pickle).
Of rank A alone (101): 30 HAS, 13 IN PROGRESS, 6 PARTIAL, 48 MISSING,
4 BY DESIGN. The 113 everyday gaps (MISSING + PARTIAL) are 70 S,
38 M, 5 L; 30 are Sonnet-easy and 50 wait on a DEC.

**What Velo has.** Storage formats (9), constructors (zeros), element
and partial (view) indexing, five views (`reshape[...]`, `transpose()`,
`slice[...]`, `t[i]`, `t[lo:hi]`), `+ - * /` with scalar and size-1-axis
broadcasting and automatic fusion, `sum` / `mean` (`axis=` on rank 2),
`relu exp log sigmoid tanh erf gelu`, `matmul` / `matmul_accel` (rank
2), `copy()`, bytes I/O, `safetensors`, `@grad` over a subset, the
numerical guard. Rank-1 `for x in a` works (ref-05 still says it does
not: section 8).

**The largest holes**, by how much everyday code they block: no
comparisons or masks at all (a design: DEC-TC-2); no shape query
(`t.shape`); no creation besides zeros; no unary minus, `abs`, `sqrt`,
`**`; reductions only along rank 2 with no `keepdims` and no
`max`/`min` beyond K1; no batched (rank-3) matmul; no `[:, j]` slicing;
no concatenate / stack; no cast between formats; no print; no random
tensors.

**Plan (section 6).** Issues: T1 #1889-#1896, T2 #1907-#1920 (T2-10
is BIBLE3's G25, not filed), T3 #1897-#1906 (T3-10/11/13 deferred by
their rulings). T1: 8 Sonnet-easy batches (unary rows I/II/III,
binary rows, reductions and K1 siblings, conveniences, autograd rows).
T2: 15 Opus slices (N-d axis reductions, batched matmul, parametrised
elementwise, multi-axis slicing, views, iteration, sort, scan, gather,
fill / slice assignment, autograd for views and K1, `ml` losses,
attention, safetensors dtypes, optimizers). T3: 13 designs behind
DEC-TC-1..15, all ruled (a) (section 7).

**Rulings in force this doc builds on**: DEC-956-5 (a) kernels are tensor
METHODS in runtime C, both backends; DEC-956-8 / -11 (a) borrowed names,
the `ml` package; R37 (a tensor transcendental takes `math`'s spelling);
DEC-T6-2 (b) a differently-rounding kernel has its own name; DEC-GT-1..13
(device tensors: every kernel added here must also have a GT4-style
device twin later, one C-subset source per family under
`src/velo/lang/gpukern/`); the standing rule of no boxing and no
implicit promotion.

**Reading order.** This section, 6 (the plan), 7 (the rulings), then 4
(semantic differences); 5 (the per-op table) is the reference a slice
reads for its rows.

## 1. Method

**The reference set.** Built from the numpy and PyTorch public API
reference, family by family (creation, elementwise math, comparisons,
reductions, shape, indexing, linear algebra, sort / search, random,
dtype, NN functional, losses, training, autograd, I/O, FFT, Python
interop), then RANKED by the author's reading of five public reference
programs that stand for "everyday" code:

1. the NumPy quickstart and "absolute basics" pages;
2. the PyTorch "Learn the Basics" tutorial and the MNIST example (an MLP
   and a small CNN with a training loop);
3. nanoGPT's `model.py` / `train.py` (GPT-2: attention, causal mask,
   layer norm, GELU, cross-entropy, AdamW, sampling);
4. a BERT encoder (HF `modeling_bert`: embeddings, attention, layer
   norm, pooler);
5. the Bible prototype `match.py` (gitea #956's port target).

**Rank.** A: used in most of the five (the core every tutorial
shows). B: used in at least one of them, or in a common neighbour
(Llama's SiLU / RMSNorm). C: in the API reference, common elsewhere,
absent from the five. EVERYDAY = A + B. The ranking is a judgment, not
a scraped frequency count; where it was close the op went to the
higher rank. No web content was fetched; nothing from this repo left
the box.

**Status.** Every refusal quoted in section 5 and a sample of the HAS
rows were PROBED on master 484acea76 (Debug build), one program per
op, run caged on the VM and through `--emit-c --why-not-native`; every
accepted probe was native (no decline). The other HAS rows are read
from the checker, `tensorkern.h`, the stdlib and ref-05 (and the review
probed a further sample). The 118 probes (`probes.txt`, `probes2.txt`,
`p_copyview.velo`), their generator and the raw results are saved under
`$VELO_SCRATCH/notes/tcensus/` (not in the tree). HAS: the operation works on both backends today, possibly under
another spelling. IN PROGRESS: in BIBLE3's K1 (docs/bible-app-design.md
section 2, G1-G7 and G25; main assigned it the tanh GELU with G1 and
`rms_norm` with G2, 2026-12-04). PARTIAL: works for a subset (rank 2 only, constant
arguments only, a List only). MISSING: refused. BY DESIGN: refused on
purpose, with a recorded reason.

**Size.** S: a row in an existing family (an opcode, a VJP, a static
method), a day or less. M: a new walker or kernel inside an existing
design. L: a new family or a design round.

**Sonnet-easy.** yes = S, no DEC, both backends from an existing
family, pinned by a codegen-parity case plus a Python golden (the
`tools/tensor_nn_goldens.py` pattern K1 set up). Everything else is
Opus.

## 2. The family table

Everyday rows only (rank A + B). "Where a new op joins" names the
machinery a slice extends.

| Family | Everyday rows | HAS | IN PROGRESS | PARTIAL | MISSING | BY DESIGN | Where a new op joins |
|---|---|---|---|---|---|---|---|
| Creation | 11 | 3 | 1 | 0 | 7 | 0 | new: static creation methods (DEC-TC-3) |
| Elementwise math (unary) | 16 | 4 | 0 | 0 | 12 | 0 | the unary opcode table (`velo_tensor_unary_op_t`) and its fusion step |
| Binary arithmetic and broadcasting | 12 | 5 | 1 | 1 | 5 | 0 | the binop table (`velo_tensor_op_t`) and the fusion recipe |
| Comparisons, masks, logic | 9 | 0 | 0 | 0 | 9 | 0 | new family: masks (DEC-TC-2) |
| Reductions | 15 | 3 | 2 | 2 | 8 | 0 | the full-reduce walkers and `velo_tensor_reduce_axis` (rank 2 today) |
| Shape and views | 18 | 3 | 0 | 0 | 15 | 0 | the view descriptor (shape, strides, offset) |
| Indexing, gather, scatter | 11 | 4 | 3 | 1 | 3 | 0 | the view walker; K1 `take` starts the gather family |
| Linear algebra | 8 | 1 | 2 | 0 | 5 | 0 | `velo_tensor_matmul` (+ `_accel` delegation) |
| Sort, search, set | 5 | 0 | 1 | 0 | 4 | 0 | new family: sort/scan (K1 `top_k` is its first member) |
| Random | 8 | 1 | 0 | 1 | 6 | 0 | new: tensor draws over `random.Random` (DEC-TC-9) |
| Dtype and casting | 5 | 1 | 0 | 0 | 3 | 1 | new: a cast kernel (DEC-TC-7) |
| NN functional: activations, norms, conv, attention, embedding | 20 | 3 | 6 | 0 | 11 | 0 | unary rows; K1 row walkers (softmax, layer_norm); conv is a new family |
| Losses | 4 | 0 | 0 | 0 | 4 | 0 | stdlib velo over kernels (the `ml` package, DEC-956-11) |
| Training loop and optimizers | 7 | 2 | 0 | 1 | 3 | 1 | stdlib velo; #1101 |
| Autograd | 7 | 1 | 0 | 0 | 5 | 1 | `autograd.velo`'s op table (one VJP per op) |
| I/O | 6 | 2 | 0 | 1 | 2 | 1 | stdlib velo over `to_le_bytes` / `fs.read_into` |
| FFT | 0 | 0 | 0 | 0 | 0 | 0 | not planned |
| Python interop: print, iteration, builtins | 6 | 2 | 0 | 0 | 4 | 0 | the checker's builtin arms |
| **Total** | **168** | **35** | **16** | **7** | **106** | **4** | |


## 3. Velo today, in one list

The surface the checker accepts (`typecheck_call_tensor.c`, the method
arms in `typecheck_call_method.c`, the kernels in
`include/velo/lang/tensorkern.h`, the stdlib modules), as probed:

- **Types.** `Array[T, N]`, `Array[T]`, `Tensor[T, [dims]]` with
  constant, symbolic or `_` (run-time) extents, rank 1-8; `device=host`
  (the only device). Formats `F64 F32 F16 BF16 I64 I32 I16 I8 U8 U16`; a read
  widens to `float` / `int`, a write narrows (round to nearest even;
  integers wrap).
- **Construction.** `T()` / `T(n, ...)` zero-filled; `Array[F32]
  .from_le_bytes(b)`; `t.copy()` (deep, compact); `safetensors.load`.
- **Indexing and views.** `t[i, j]` read and write, negative from the
  end; `t[i]` (a view of the remaining axes), `t[lo:hi]` (axis 0);
  `reshape[...]()` (constant or run-time extents), `transpose()` (all
  axes reversed), `slice[lo, hi[, step]]()` (constants, positive step).
- **Arithmetic.** `+ - * /` on two tensors of one type or a tensor and a
  scalar; size-1 axes stretch at equal rank; `/` float formats only, a
  zero divisor faults; automatic fusion of a chain into one loop (both
  backends, one shared predicate), disarmed while the numerical guard is
  armed.
- **Kernels (methods).** `sum()`, `mean()` (float), `sum(axis=)` /
  `mean(axis=)` on rank 2, `relu()`, `exp() log() sigmoid() tanh() erf()
  gelu()` (float), `matmul(b)` (rank 2, `k` ascending into one binary64,
  one rounding), `matmul_accel(b)` (CBLAS when compiled in).
- **Iteration and bytes.** `for x in a` at rank 1; `len(t)` (axis 0);
  `to_le_bytes()`, `fs.read_into(f, pos, a)`.
- **Macros (stdlib velo).** `@grad` (`autograd`): a straight-line body over
  `+ - * /`, broadcasts, a rank-1 element read, `relu sum matmul
  matmul_accel exp log sigmoid tanh transpose`; `@grad[constants=[...]]`.
  `@elementwise` (a user-written fused kernel), `@tensor_opt` (CSE).
- **Modules.** `safetensors` (F32 F16 BF16 F64 I64), `model` (a
  classifier's save / load), `datasets` (delimited text, a vocabulary),
  `random` (a scalar SplitMix64 `Random`, `choices`).
- **Numerical guard.** `set_trap_numeric_enabled(True)` (`from velo.core import ...`): the first
  NaN / Inf stored into a float element faults at that statement.

## 4. Semantic differences against numpy and PyTorch

These hold for every op the plan adds unless its DEC says otherwise. A
slice that adds an op states, in its ref-05 paragraph, which of these
apply to it.

- **No implicit dtype promotion.** numpy and torch promote (`f32 + f64`
  is `f64`, `i32 / i32` is `f64` in numpy and `f32` in torch, `int_tensor * 0.5` is a float
  tensor). Velo refuses each at compile time: two tensors must have the
  same format, `/` and `mean` and every transcendental need a float
  format, a float scalar on an integer tensor is an error. Per op this
  means: a new unary float row (`sqrt`, `sin`, ...) refuses an integer
  format rather than computing in float64; `abs`, `sign`, `maximum`,
  `minimum`, `//`, `%`, `**` by an int keep the receiver's format (the
  `relu` precedent); a reduction's result follows `sum` (an int format
  sums to `int`, a float one to `float`); `argmax` / `argmin` will answer
  `int`. A cast (DEC-TC-7) is the only way across formats.
- **Results are velo scalars (`float` or `int`), not 0-d arrays.** `t.sum()` is a
  velo `float` (or `int`), never a tensor; numpy answers a NumPy scalar of
  the array's dtype (an `f16` sum is an `f16`), torch a 0-d tensor.
  Velo's `F16` sum is therefore MORE precise than numpy's.
- **Accumulation order is pinned.** `sum` and `matmul` accumulate in
  row-major / `k` order into one binary64 and round once; numpy (pairwise
  summation) and BLAS (blocked) differ in the low bits. Python goldens
  for a new reduction compute in float64 in the same order
  (`tools/tensor_nn_goldens.py` does), never through `numpy.sum`.
- **Division by zero faults.** numpy returns `inf` / `nan` with a
  warning, torch silently. Velo's tensor `/` faults (the scalar rule);
  `//` and `%` will too. `log(0)` is `-inf`, `log(-1)` is `nan`, as in
  both references.
- **Broadcasting is narrower.** Scalars and size-1 axes at equal rank
  only; K1 adds rank-1 onto rank-2. numpy's general rule (prepend size-1
  axes, then stretch) is DEC-TC-5.
- **Slices fault instead of clamping, and alias.** `t[lo:hi]` out of
  range faults (numpy and torch clamp); a slice is a view (as in numpy
  and torch, unlike a velo List slice, which copies).
- **NaN.** Reductions propagate NaN (numpy and torch agree); `max` /
  `argmax` with a NaN: numpy and torch both answer the NaN / its index,
  and K1 should say so in ref-05 (`top_k` ties go to the lower index,
  per bible-app-design section 5). `maximum` / `minimum` propagate NaN
  (numpy `fmax` / `fmin`, which skip it, are not planned).
- **Integer overflow wraps**, as in numpy and torch for fixed-width
  integers; there is no overflow error.
- **`round` is half to even**, as in numpy, torch and velo's own
  `round`.
- **Rounding of a narrowing store is the store's**, never an
  intermediate's: a fused chain rounds once (numpy and torch round each
  intermediate to the dtype). A Python golden for a fused F16 chain
  computes in float64 and rounds at the end.
- **No `@` operator.** `@` is velo's compile-time sigil; `matmul` is a
  method (DEC-TC-11).

## 5. The per-op table

Rank A and B are the everyday set. The DEC column names the section 7
ruling a row follows; the Slice column names section 6's slice.

### Creation

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| np.zeros, np.empty | torch.zeros, torch.empty | A | HAS | `Tensor[F32, [2, 3]]()`, `Array[F32](n)`, `Tensor[F32](r, c)`: always zero-filled (an `empty` is a zeros) | - | - | - | - |
| np.ones | torch.ones | A | MISSING | loop today | S | DEC-TC-3 | after DEC | T3-2 |
| np.full | torch.full | A | IN PROGRESS | BIBLE3 K1 (G25: `fill=`) | - | - | - | K1 |
| np.zeros_like/ones_like/full_like | torch.*_like | A | MISSING | `T()` of the same type works for a static shape | S | DEC-TC-3 | after DEC | T3-2 |
| np.arange | torch.arange | A | MISSING | loop today | S | DEC-TC-3 | after DEC | T3-2 |
| np.linspace | torch.linspace | B | MISSING | loop today | S | DEC-TC-3 | after DEC | T3-2 |
| np.eye, np.identity | torch.eye | B | MISSING | loop today | S | DEC-TC-3 | after DEC | T3-2 |
| np.array(list) | torch.tensor(list) | A | MISSING | `Array[F32]([1.0])` is refused (an extent must be an int); loop today | S | DEC-TC-3 | after DEC | T3-2 |
| np.frombuffer | torch.frombuffer | B | HAS | `Array[F32].from_le_bytes(b)`, every format | - | - | - | - |
| np.tril, np.triu | torch.tril, torch.triu | B | MISSING | nanoGPT's causal mask; K1's `softmax(causal)` covers the attention use | S | - | no | T2-10 |
| a.copy() | t.clone(), t.contiguous() | A | HAS | `t.copy()`: deep copy, a view comes back compact (probed; not yet in ref-05) | - | - | - | - |
| np.meshgrid | torch.meshgrid | C | MISSING | - | S | DEC-TC-3 | no | - |
| np.diag | torch.diag | C | MISSING | - | S | - | no | - |

### Elementwise math (unary)

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| np.exp | torch.exp | A | HAS | `t.exp()`, float formats, fused | - | - | - | - |
| np.log | torch.log | A | HAS | `t.log()`, float formats, fused | - | - | - | - |
| np.tanh | torch.tanh | A | HAS | `t.tanh()`, fused | - | - | - | - |
| scipy.special.erf | torch.erf | B | HAS | `t.erf()`, fused | - | - | - | - |
| np.sqrt | torch.sqrt | A | MISSING | row in the unary table (R37: `math.sqrt`'s spelling) | S | - | yes | T1-1 |
| np.log2, np.log10 | torch.log2, torch.log10 | B | MISSING | unary rows | S | - | yes | T1-1 |
| np.log1p, np.expm1 | torch.log1p, torch.expm1 | B | MISSING | unary rows | S | - | yes | T1-1 |
| np.exp2 | torch.exp2 | C | MISSING | unary row | S | - | yes | T1-1 |
| np.sin, np.cos | torch.sin, torch.cos | B | MISSING | unary rows (positional encodings) | S | - | yes | T1-1 |
| np.tan | torch.tan | C | MISSING | unary row | S | - | yes | T1-2 |
| np.arcsin/arccos/arctan | torch.asin/acos/atan | C | MISSING | unary rows, spelled as `math.asin` (R37) | S | - | yes | T1-2 |
| np.sinh, np.cosh | torch.sinh, torch.cosh | C | MISSING | unary rows | S | - | yes | T1-2 |
| np.floor, np.ceil | torch.floor, torch.ceil | B | MISSING | unary rows, result keeps the float format | S | - | yes | T1-2 |
| np.trunc | torch.trunc | C | MISSING | unary row | S | - | yes | T1-2 |
| (none) | torch.rsqrt | B | MISSING | unary row | S | - | yes | T1-3 |
| np.square | torch.square | B | MISSING | unary row; `t * t` today | S | - | yes | T1-3 |
| np.sign | torch.sign | B | MISSING | unary row; sign(nan) is nan as numpy (torch gives 0): kept so the numerical guard sees it | S | - | yes | T1-3 |
| np.round | torch.round | B | MISSING | unary row, half to even (numpy, torch and velo's `round` agree) | S | - | yes | T1-3 |
| np.abs | torch.abs | A | MISSING | `abs(t)` and `t.abs()` both refused; needs an int arm like `relu` | S | - | yes | T1-7 |
| unary - | torch.neg | A | MISSING | "unary '-' requires a number"; `t * -1.0` today | S | - | no | T2-3 |
| np.clip | torch.clamp | A | MISSING | two scalar parameters: the first parametrised elementwise kernel | S | - | no | T2-3 |
| np.reciprocal | torch.reciprocal | C | HAS | `1.0 / t` (a zero element faults) | - | - | - | - |
| np.nan_to_num | torch.nan_to_num | C | MISSING | - | S | - | no | - |

### Binary arithmetic and broadcasting

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| + - * | + - * | A | HAS | same type both sides, int and float formats, fused | - | - | - | - |
| / (true divide) | / | A | HAS | float formats only; a zero divisor FAULTS (numpy: inf + warning) | - | - | - | - |
| scalar broadcast | scalar broadcast | A | HAS | either side; the scalar keeps binary64; no float scalar on an int tensor | - | - | - | - |
| size-1 axis broadcast | size-1 axis broadcast | A | HAS | same rank only (#174) | - | - | - | - |
| rank-1 onto rank-2 (`x @ w + b`) | same | A | IN PROGRESS | K1 (G6) | - | - | - | K1 |
| general broadcast (rank promotion) | same | A | PARTIAL | beyond K1's rank-1 onto rank-2 a rank mismatch is a compile error | M | DEC-TC-5 | no | T3-4 |
| np.power, `**` | torch.pow, `**` | A | MISSING | "only + - * / are defined for tensors" | S | - | yes | T1-4 |
| np.maximum, np.minimum | torch.maximum, torch.minimum | A | MISSING | binary rows; NaN propagates in both references | S | - | yes | T1-4 |
| `//` floor_divide | `//` | B | MISSING | velo's scalar rule: floors, a zero divisor faults | S | - | yes | T1-4 |
| `%` mod | `%` remainder | B | MISSING | velo's scalar rule: sign of the divisor (Python), zero faults | S | - | yes | T1-4 |
| `+= -= *= /=` | in-place ops | A | MISSING | "augmented assignment requires numbers" | S | DEC-TC-6 | no | T3-5 |
| np.arctan2, np.hypot | torch.atan2, torch.hypot | C | MISSING | binary rows | S | - | yes | - |
| numexpr / fused expression | torch.compile fusion | B | HAS | automatic elementwise fusion, both backends (ref-05) | - | - | - | - |

### Comparisons, masks, logic

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| `< <= > >=` | same | A | MISSING | refused today; G25's scalar comparison (`drama >= 0.05`) is BIBLE3's K1, the mask type is DEC-TC-2 | M | DEC-TC-2 | no | T3-1 |
| `== !=` elementwise | same | A | MISSING | "'==' is not defined for Tensor" | M | DEC-TC-2 | no | T3-1 |
| np.where(c, a, b) | torch.where | A | MISSING | after masks | S | DEC-TC-2 | no | T3-1 |
| np.logical_and/or/not | torch.logical_* | B | MISSING | after masks | S | DEC-TC-2 | no | T3-1 |
| np.isnan/isinf/isfinite | torch.isnan/... | B | MISSING | after masks; the numerical guard traps at the store today | S | DEC-TC-2 | no | T3-1 |
| np.any, np.all | torch.any, torch.all | A | MISSING | after masks | S | DEC-TC-2 | no | T3-1 |
| np.allclose, np.isclose | torch.allclose | B | MISSING | allclose is a full reduce to `bool`, no mask needed (rtol 1e-5, atol 1e-8) | S | - | yes | T1-5 |
| np.array_equal | torch.equal | B | MISSING | a `bool`; settles NaN / -0.0 (ref-05's open question) | S | DEC-TC-2 | no | T3-1 |
| masked fill (`a[m] = v`) | t.masked_fill | B | MISSING | after masks; K1 `softmax(causal)` covers attention | S | DEC-TC-2 | no | T3-1 |
| np.count_nonzero | torch.count_nonzero | C | MISSING | after masks | S | DEC-TC-2 | no | T3-1 |

### Reductions

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| a.sum() | t.sum() | A | HAS | row-major order into one binary64; int formats sum to `int` | - | - | - | - |
| a.sum(axis=) rank 2 | t.sum(dim=) rank 2 | A | HAS | `axis=` keyword, rank 2 only | - | - | - | - |
| a.sum(axis=) any rank, negative axis | same | A | PARTIAL | "'axis=' is rank-2 only" | M | - | no | T2-1 |
| keepdims=True | keepdim=True | B | MISSING | "sum() takes no arguments, or exactly one 'axis=' keyword" | M | - | no | T2-1 |
| a.mean() | t.mean() | A | HAS | float formats only (numpy: an int array means to float64) | - | - | - | - |
| a.mean(axis=) | t.mean(dim=) | A | PARTIAL | rank 2 only | M | - | no | T2-1 |
| a.max() | t.max() | A | IN PROGRESS | K1 (G5) | - | - | - | K1 |
| a.min() | t.min() | A | MISSING | K1's `max` mirrored | S | - | yes | T1-5 |
| a.argmax() | t.argmax() | A | IN PROGRESS | K1 (G5) | - | - | - | K1 |
| a.argmin() | t.argmin() | B | MISSING | K1's `argmax` mirrored | S | - | yes | T1-5 |
| a.prod() | t.prod() | B | MISSING | the `sum` walker with `*` | S | - | yes | T1-5 |
| a.var(), a.std() | t.var(), t.std() | B | MISSING | numpy ddof=0, torch unbiased by default | S | DEC-TC-10 | no | T2-1 |
| np.cumsum | torch.cumsum | B | MISSING | a scan walker | M | - | no | T2-8 |
| np.cumprod | torch.cumprod | C | MISSING | the scan walker | S | - | no | T2-8 |
| scipy logsumexp | torch.logsumexp | B | MISSING | K1 `softmax`'s row walker | S | - | yes | T1-6 |
| np.linalg.norm (vector, Frobenius) | torch.norm, linalg.norm | A | MISSING | after K1 `normalize` | S | - | yes | T1-5 |
| np.median, np.quantile | torch.median, quantile | C | MISSING | after the sort family | M | - | no | T2-7 |
| np.nansum, np.nanmean | torch.nansum | C | MISSING | - | S | - | no | - |

### Shape and views

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| a.reshape(...) | t.reshape, t.view | A | HAS | `t.reshape[2, 3]()`, constant or run-time extents; a transposed source faults | - | - | - | - |
| reshape(-1) | view(-1) | A | MISSING | "extent must be between 1 and 268435456, got -1" | S | - | yes | T1-7 |
| a.T, a.transpose() | t.T, t.mT | A | HAS | `t.transpose()` reverses every axis (numpy's rule) | - | - | - | - |
| np.swapaxes, a.transpose(axes) | t.transpose(d0, d1), t.permute | A | MISSING | "transpose() takes no bracket" | M | DEC-TC-1 | no | T2-5 |
| a.flatten(), a.ravel() | t.flatten() | A | MISSING | `reshape[n]()` today | S | - | yes | T1-7 |
| np.expand_dims, a[None] | t.unsqueeze | A | MISSING | a view | S | DEC-TC-1 | no | T2-5 |
| a.squeeze() | t.squeeze() | A | MISSING | a view; a `_` extent of 1 is a run-time fact | S | DEC-TC-1 | no | T2-5 |
| np.broadcast_to | t.expand | B | MISSING | a stride-0 view (the stretch already builds one) | S | - | no | T2-5 |
| np.concatenate | torch.cat | A | MISSING | a free function or a method: TC-1/TC-3 | M | DEC-TC-1 | no | T3-9 |
| np.stack | torch.stack | A | MISSING | - | M | DEC-TC-1 | no | T3-9 |
| np.split, np.array_split | torch.split, torch.chunk | B | MISSING | a List of views | M | DEC-TC-1 | no | T3-9 |
| np.tile, np.repeat | t.repeat, repeat_interleave | B | MISSING | - | M | DEC-TC-1 | no | T3-9 |
| np.pad | F.pad | B | MISSING | - | M | DEC-TC-1 | no | T3-9 |
| np.flip, a[::-1] | torch.flip | B | MISSING | negative strides; `slice[..., -1]` is "not yet supported" | M | - | no | T2-4 |
| np.roll | torch.roll | C | MISSING | - | M | - | no | - |
| a.shape | t.shape, t.size() | A | MISSING | "field access requires a struct"; `len(t)` and `len(t[0])` today | S | DEC-TC-4 | no | T3-3 |
| a.ndim | t.dim(), t.ndim | A | MISSING | a compile-time fact | S | DEC-TC-4 | no | T3-3 |
| a.size | t.numel() | B | MISSING | - | S | DEC-TC-4 | no | T3-3 |
| len(a) | len(t) | A | HAS | axis 0's extent | - | - | - | - |

### Indexing, gather, scatter

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| a[i, j] | t[i, j] | A | HAS | negative from the end; a constant index past a static extent is a compile error, else a positioned fault | - | - | - | - |
| a[i] (partial index) | t[i] | A | HAS | a view of the remaining axes | - | - | - | - |
| a[lo:hi] | t[lo:hi] | A | HAS | axis 0, a view; out of range FAULTS (numpy clamps) | - | - | - | - |
| a[lo:hi:step] | t[lo:hi:step] | A | PARTIAL | `t.slice[lo, hi, step]()` with constants only; no run-time step, no negative step | M | - | no | T2-4 |
| a[:, j], a[i, lo:hi], `...` | same | A | MISSING | "expected an expression but got COMMA": the parser takes no `:` inside a multi-index | M | - | no | T2-4 |
| a[i, j] = v | t[i, j] = v | A | HAS | also `t[i][j] = v` through a row view | - | - | - | - |
| a[lo:hi] = x | t[lo:hi] = x | A | IN PROGRESS | BIBLE3 K1 (G25); "slice assignment requires a List" today | - | - | - | K1 |
| a.fill(v), a[:] = v | t.fill_ | B | IN PROGRESS | BIBLE3 K1 (G25) | - | - | - | K1 |
| np.take, a[idx] | index_select, embedding | A | IN PROGRESS | K1 `take` (G4) | - | - | - | K1 |
| a[mask] | t[mask] | B | MISSING | a run-time result length; after masks | M | DEC-TC-2 | no | T3-1 |
| np.take_along_axis | torch.gather | B | MISSING | - | M | - | no | T2-9 |
| np.add.at | scatter_add, index_add | C | MISSING | also the backward of `take` | M | - | no | T2-9 |

### Linear algebra

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| a @ b, np.matmul rank 2 | torch.matmul, mm | A | HAS | `a.matmul(b)` (pinned order, one rounding) and `a.matmul_accel(b)`; there is no `@` operator | - | - | - | - |
| matrix @ vector | torch.mv, F.linear | A | IN PROGRESS | K1 (G7) | - | - | - | K1 |
| x @ W.T + b (Linear) | nn.Linear | A | IN PROGRESS | K1 G6 bias; K2 G9 TransB for a transposed weight | - | - | - | K1 |
| np.dot (rank 1) | torch.dot | A | MISSING | "matmul() is rank-2 only"; `(a * b).sum()` today | S | - | yes | T1-6 |
| batched matmul (rank 3+) | torch.bmm, matmul | A | MISSING | "matmul() is rank-2 only" | M | - | no | T2-2 |
| np.outer | torch.outer | B | MISSING | `[n, 1] * [1, m]` broadcasts today | S | - | yes | T1-6 |
| the `@` operator | `@` | A | MISSING | `@` is velo's compile-time sigil: a parse error | S | DEC-TC-11 | no | T3-13 |
| np.einsum | torch.einsum | B | MISSING | - | L | DEC-TC-11 | no | T3-13 |
| np.trace | torch.trace | C | MISSING | - | S | - | yes | - |
| np.linalg.inv/solve/det | torch.linalg.* | C | MISSING | - | L | DEC-TC-12 | no | T3-10 |
| svd/eigh/qr/cholesky | torch.linalg.* | C | MISSING | - | L | DEC-TC-12 | no | T3-10 |

### Sort, search, set

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| np.sort | torch.sort | A | MISSING | `sort.sorted` takes a List | M | - | no | T2-7 |
| np.argsort | torch.argsort | A | MISSING | - | M | - | no | T2-7 |
| (argpartition) | torch.topk | A | IN PROGRESS | K1 `top_k` (G5) | - | - | - | K1 |
| np.unique | torch.unique | B | MISSING | a run-time length | M | - | no | T2-7 |
| np.nonzero, np.argwhere | torch.nonzero | B | MISSING | after masks | M | DEC-TC-2 | no | T3-1 |
| np.searchsorted | torch.searchsorted | C | MISSING | the sort family | S | - | no | T2-7 |
| np.bincount, np.histogram | torch.bincount, histc | C | MISSING | - | M | - | no | - |

### Random

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| np.random.default_rng(seed) | torch.manual_seed | A | HAS | `random.seeded(seed)`: a scalar SplitMix64, identical on both backends | - | - | - | - |
| rng.random(shape) | torch.rand | A | MISSING | a loop over `r.random()` today | M | DEC-TC-9 | no | T3-8 |
| rng.normal(shape) | torch.randn | A | MISSING | no scalar normal either | M | DEC-TC-9 | no | T3-8 |
| rng.integers(shape) | torch.randint | B | MISSING | `r.randint` per element today | M | DEC-TC-9 | no | T3-8 |
| rng.permutation, shuffle | torch.randperm | B | MISSING | `datasets.train_test_split` shuffles rows inside (seeded Fisher-Yates); no public shuffle or permutation | S | DEC-TC-9 | no | T3-8 |
| rng.choice(p=) | torch.multinomial | A | PARTIAL | `random.choices` over a List with weights (nanoGPT's sampling step works on a List) | S | DEC-TC-9 | no | T3-8 |
| (init) | nn.init.normal_/kaiming/xavier | B | MISSING | `model.init_model` hand-rolls uniform | M | DEC-TC-9 | no | T3-8 |
| (none) | F.dropout, nn.Dropout | A | MISSING | needs a random mask | M | DEC-TC-9 | no | T3-8 |

### Dtype and casting

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| a.astype(np.float64) | t.to(dtype), t.float(), t.half() | A | MISSING | "no method 'astype'"; a per-element loop today | M | DEC-TC-7 | no | T3-6 |
| a.dtype | t.dtype | B | MISSING | a compile-time fact | S | DEC-TC-4 | no | T3-3 |
| float64/32/16, bfloat16, int64..uint8 | same | A | HAS | storage formats F64 F32 F16 BF16 I64 I32 I16 I8 U8 U16; reads widen to `float`/`int` | - | - | - | - |
| bool arrays | torch.bool | B | MISSING | no BOOL format (G27 asks one of safetensors too) | M | DEC-TC-2 | no | T3-1 |
| implicit dtype promotion | same | A | BY DESIGN | refused: F32 + F64 is a compile error, no float scalar on an int tensor (section 4) | - | - | - | - |
| np.finfo, np.iinfo | torch.finfo | C | MISSING | - | S | DEC-TC-4 | no | - |
| complex dtypes | torch.complex64 | C | MISSING | not planned | L | - | no | - |

### NN functional: activations, norms, conv, attention, embedding

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| np.maximum(x, 0) | F.relu | A | HAS | `t.relu()`, int and float formats, fused | - | - | - | - |
| (scipy expit) | torch.sigmoid | A | HAS | `t.sigmoid()`, the stable form, fused | - | - | - | - |
| (none) | F.gelu (exact) | A | HAS | `t.gelu()`, torch's `approximate='none'` | - | - | - | - |
| (none) | F.gelu(approximate='tanh') | A | IN PROGRESS | BIBLE3 K1 (with G1): a kwarg on `gelu` | - | - | - | K1 |
| (none) | F.silu | B | MISSING | unary row (Llama's MLP) | S | - | yes | T1-3 |
| (none) | F.softplus | C | MISSING | unary row | S | - | yes | T1-3 |
| (none) | F.leaky_relu | B | MISSING | a parametrised unary (slope) | S | - | no | T2-3 |
| (none) | F.elu | C | MISSING | a parametrised unary | S | - | no | T2-3 |
| (scipy softmax) | F.softmax | A | IN PROGRESS | K1 `softmax(axis=1[, causal])` (G1) | - | - | - | K1 |
| (none) | F.log_softmax | A | MISSING | K1 `softmax`'s row walker | S | - | yes | T1-6 |
| (none) | F.layer_norm | A | IN PROGRESS | K1 `layer_norm(g, b, eps=)` (G2) | - | - | - | K1 |
| (none) | F.rms_norm | B | IN PROGRESS | BIBLE3 K1 (G2) | - | - | - | K1 |
| (none) | F.batch_norm | B | MISSING | running statistics; training state | M | - | no | T2-12 |
| (none) | F.normalize | B | IN PROGRESS | K1 `normalize` (G5) | - | - | - | K1 |
| (none) | F.embedding | A | IN PROGRESS | K1 `take` (G4) | - | - | - | K1 |
| (none) | F.one_hot | B | MISSING | ids into an F32 [n, k] | S | - | no | T2-9 |
| (none) | F.cosine_similarity | B | MISSING | after K1 `normalize` | S | - | yes | T1-6 |
| (none) | F.conv2d, nn.Conv2d | A | MISSING | - | L | DEC-TC-13 | no | T3-11 |
| (none) | F.conv1d | B | MISSING | GPT-2's "Conv1D" is a Linear, not this | L | DEC-TC-13 | no | T3-11 |
| (none) | F.max_pool2d | A | MISSING | - | L | DEC-TC-13 | no | T3-11 |
| (none) | F.avg_pool2d, adaptive_avg_pool2d | B | MISSING | - | M | DEC-TC-13 | no | T3-11 |
| (none) | F.scaled_dot_product_attention | B | MISSING | composes from batched matmul + K1 causal softmax | M | - | no | T2-13 |
| (none) | F.interpolate | C | MISSING | - | M | DEC-TC-13 | no | - |

### Losses

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| (none) | F.mse_loss | A | MISSING | `((p - y) * (p - y)).mean()` works and fuses today | S | - | no | T2-12 |
| (none) | F.cross_entropy | A | MISSING | log_softmax + take | M | - | no | T2-12 |
| (none) | F.nll_loss | B | MISSING | after K1 `take` | S | - | no | T2-12 |
| (none) | F.binary_cross_entropy(_with_logits) | A | MISSING | `sigmoid`/`log` compose today | S | - | no | T2-12 |
| (none) | F.l1_loss, smooth_l1 | C | MISSING | after `abs` | S | - | no | T2-12 |
| (none) | F.kl_div | C | MISSING | - | S | - | no | - |

### Training loop and optimizers

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| (none) | SGD step | A | HAS | `w = w - lr * g`, one fused loop | - | - | - | - |
| (none) | optim.Adam, AdamW | A | MISSING | needs `sqrt`; #1101 (training) | M | - | no | T2-15 |
| (none) | zero_grad | A | BY DESIGN | `@grad` writes a fresh gradient out-parameter each call | - | - | - | - |
| (none) | clip_grad_norm_ | B | MISSING | after `norm` | S | - | no | T2-15 |
| (none) | lr_scheduler | B | MISSING | scalar velo; #1101 | S | - | no | T2-15 |
| (none) | DataLoader, batching | A | PARTIAL | `t[lo:hi]` mini-batch views, `datasets` (`train_test_split` shuffles once); no per-epoch batch shuffle (RND) | S | DEC-TC-9 | no | T3-8 |
| np.savez weights | state_dict save/load | A | HAS | `safetensors.save/load`, `model.save` | - | - | - | - |

### Autograd

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| (none) | loss.backward() | A | HAS | `@grad` synthesizes `loss_grad(...)` over `+ - * /`, broadcasts, `relu sum matmul matmul_accel exp log sigmoid tanh transpose` | - | - | - | - |
| (none) | requires_grad, detach, no_grad | A | BY DESIGN | `@grad[constants=[...]]` names the constants | - | - | - | - |
| (none) | grad through mean, sum(axis=) | A | MISSING | not in autograd.velo's op set | S | - | yes | T1-8 |
| (none) | grad through erf, gelu | B | MISSING | not in the op set | S | - | yes | T1-8 |
| (none) | grad through reshape/slice/rows | A | MISSING | not in the op set | M | - | no | T2-11 |
| (none) | grad through softmax/layer_norm/take | A | MISSING | after K1 | M | - | no | T2-11 |
| (none) | control flow in the differentiated body | B | MISSING | `@grad` refuses a loop or a branch in the body | L | - | no | - |
| (none) | higher-order grads, custom Function | C | MISSING | recorded residue (tensor-macro-design section 8) | L | - | no | - |
| (none) | torch.compile (CSE) | C | HAS | `@tensor_opt` (CSE only) | - | - | - | - |

### I/O

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| safetensors.numpy | safetensors.torch | A | HAS | `safetensors.load/save`: F32 F16 BF16 F64 I64 | - | - | - | - |
| safetensors U8/BOOL/I32 | same | B | MISSING | G27 | S | - | no | T2-14 |
| np.save, np.load (.npy) | (none) | B | MISSING | - | M | DEC-TC-14 | no | T3-12 |
| np.savez (.npz) | (none) | C | MISSING | a zip reader | M | DEC-TC-14 | no | T3-12 |
| (pickle) | torch.save/load | A | BY DESIGN | a pickle runs code: never (TC-14 records it) | - | - | - | - |
| a.tofile, np.fromfile | (none) | B | HAS | `to_le_bytes`, `from_le_bytes`, `fs.read_into` | - | - | - | - |
| np.loadtxt, np.savetxt | (none) | B | PARTIAL | `datasets.read_delimited` gives strings | S | - | no | - |
| np.memmap | safetensors mmap | C | MISSING | - | M | - | no | - |

### FFT

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| np.fft.* | torch.fft.* | C | MISSING | not planned | L | - | no | - |

### Python interop: print, iteration, builtins

| numpy | PyTorch | Rank | Status | Velo today / note | Size | DEC | Sonnet | Slice |
|---|---|---|---|---|---|---|---|---|
| print(a), str(a) | print(t) | A | MISSING | "cannot print a Tensor directly" | S | DEC-TC-8 | no | T3-7 |
| for x in a (rank 1) | same | A | HAS | probed on both backends (ref-05 still says "not yet") | - | - | - | - |
| for row in a (rank 2) | same | B | MISSING | "iterating a rank>1 ... would yield row views, which is not built yet" | S | - | no | T2-6 |
| a.tolist() | t.tolist() | A | MISSING | into `List[float]` / `List[int]` | S | - | yes | T1-7 |
| a.item(), float(a[0]) | t.item() | B | HAS | `t[0]`; every reduction already answers a scalar | - | - | - | - |
| sum(a), min(a), max(a), sorted(a), enumerate, zip, `in` | same | B | MISSING | each refuses an Array (a List is required) | S | DEC-TC-15 | no | T2-6 |

## 6. The slice plan

Each slice: both backends, a codegen-parity case under
`tests/lang_cases/codegen/` plus a Python golden (float64, the same
order), `--why-not-native` clean, the ref-05 paragraph, NEWS, names
from main's registry before landing. A new elementwise row also joins
the fusion recipe (one shared predicate) and the GPU design's GT4 list.
"After K1" means BIBLE3's K1 has landed the member the slice mirrors.

### T1: Sonnet-easy batches (S, no DEC, an existing family)

| Slice | Issue | Ops | Size | Model | Depends on |
|---|---|---|---|---|---|
| T1-1 libm unary rows I | #1889 | `sqrt log2 log10 log1p expm1 exp2 sin cos` | S | Sonnet | - |
| T1-2 libm unary rows II | #1890 | `tan asin acos atan sinh cosh floor ceil trunc` | S | Sonnet | T1-1's pattern |
| T1-3 unary rows III | #1891 | `rsqrt square sign round silu softplus` (the tanh GELU is BIBLE3's) | S | Sonnet | T1-1 |
| T1-4 binary rows | #1892 | `**` (tensor and scalar exponent), `maximum minimum`, `//` `%` | S | Sonnet | - |
| T1-5 reductions | #1893 | `min argmin prod norm allclose` | S | Sonnet | K1 `max` / `argmax` / `normalize` |
| T1-6 K1 siblings | #1894 | `log_softmax logsumexp cosine_similarity dot outer` (`rms_norm` is BIBLE3's G2) | S | Sonnet | K1 `softmax` / `layer_norm` / `normalize` / matvec |
| T1-7 conveniences + ref-05 refresh | #1895 | `abs` (int and float arms), `reshape[-1]`, `flatten() tolist()`; ref-05 documents `copy()` and rank-1 `for` | S | Sonnet | - |
| T1-8 autograd rows | #1896 | VJPs for `mean`, `sum(axis=)`, `erf`, `gelu`, then each T1-1 / T1-3 row (finite-difference and torch goldens) | S | Sonnet | T1-1, T1-3 for their rows |

### T2: Opus slices (new walkers inside the existing design)

| Slice | Issue | Ops | Size | Model | Depends on |
|---|---|---|---|---|---|
| T2-1 N-d axis reductions | #1907 | `axis=` at any rank and negative, `keepdims=`, for every reduction; `var std` | M | Opus | DEC-TC-10 for `var`/`std` |
| T2-2 batched matmul | #1908 | rank-3+ `matmul` with batch broadcast, rank-1 operands (numpy's rules) | M | Opus | K1 matvec |
| T2-3 parametrised elementwise | #1909 | unary `-` (sign of zero and NaN exact), `clip(lo, hi)`, `leaky_relu(slope)`, `elu` | S-M | Opus | - |
| T2-4 multi-axis slicing | #1910 | `t[:, j]`, `t[i, lo:hi]`, `...`, run-time and negative steps, `flip` | M | Opus | - |
| T2-5 more views | #1911 | `expand_dims`/`unsqueeze`, `squeeze`, `broadcast_to`, axis permutation, `swapaxes` | M | Opus | DEC-TC-1 |
| T2-6 iteration and builtins | #1912 | `for row in t` (rank 2+), `sum(a) min(a) max(a) sorted(a) enumerate zip in` on rank 1 | S-M | Opus | DEC-TC-15 for the builtins |
| T2-7 sort family | #1913 | `sort argsort unique searchsorted median quantile` (stable, NaN last) | M | Opus | K1 `top_k` |
| T2-8 scan family | #1914 | `cumsum cumprod` (+ `diff`) | M | Opus | - |
| T2-9 gather family | #1915 | `gather`, `scatter_add` / `index_add`, `one_hot` | M | Opus | K1 `take` |
| T2-10 fill and slice assignment | not filed (BIBLE3) | `tril triu`; `t[lo:hi] = x`, `t.fill(v)` and `fill=` are G25, BIBLE3-owned (K1) | S | Opus | BIBLE3's G25 |
| T2-11 autograd, structural | #1916 | VJPs through `reshape slice t[i] t[lo:hi]`, `softmax layer_norm take`, axis reductions | M | Opus | K1, T2-1 |
| T2-12 `ml` losses | #1917 | `mse_loss l1_loss nll_loss cross_entropy binary_cross_entropy(_with_logits)`, `batch_norm` | M | Opus | T1-6, K1 `take`; names DEC-956-11 |
| T2-13 attention | #1918 | `scaled_dot_product_attention` (causal) | M | Opus | T2-2, K1 causal softmax |
| T2-14 safetensors dtypes | #1919 | U8, I32, I16, I8 (BOOL after DEC-TC-2) | S | Opus | - |
| T2-15 optimizers | #1920 | `Adam AdamW`, `clip_grad_norm`, lr schedules | M | Opus | T1-1 (`sqrt`), T1-5 (`norm`); joint with #1101 |

### T3: designs behind a DEC (all ruled (a), 2026-12-04)

| Slice | Issue | Scope | Size | DEC |
|---|---|---|---|---|
| T3-1 masks and comparisons | #1897 | a mask type, `< <= > >= == !=`, `where`, logical ops, `any all`, `isnan isinf isfinite`, `array_equal`, `t[mask]`, masked fill, `nonzero`, `count_nonzero` | L | DEC-TC-2 |
| T3-2 creation | #1898 | `ones full *_like arange linspace eye`, from a List | M (then Sonnet rows) | DEC-TC-3 |
| T3-3 shape and dtype queries | #1899 | `shape ndim numel dtype`, `finfo` | S | DEC-TC-4 |
| T3-4 general broadcasting | #1900 | numpy's rank-promotion rule for every elementwise op | M | DEC-TC-5 |
| T3-5 augmented assignment | #1901 | `+= -= *= /=` on tensors | S-M | DEC-TC-6 |
| T3-6 casts | #1902 | between every pair of formats | M | DEC-TC-7 |
| T3-7 print / str | #1903 | a tensor's text form | S-M | DEC-TC-8 |
| T3-8 random tensors | #1904 | `rand randn randint permutation`, `dropout`, init helpers, batch shuffle | M | DEC-TC-9 |
| T3-9 join and split | #1905 | `concatenate stack split chunk tile repeat pad` | M | DEC-TC-1, DEC-TC-3 |
| T3-10 linear algebra | deferred | `inv solve det cholesky qr svd eigh` | L | DEC-TC-12 |
| T3-11 conv and pool | deferred | `conv1d conv2d max_pool2d avg_pool2d` | L | DEC-TC-13 |
| T3-12 `.npy` I/O | #1906 | `.npy` load / save, `.npz` later | M | DEC-TC-14 |
| T3-13 `@` and `einsum` | deferred | the operator question and an `einsum` | L | DEC-TC-11 |

Not planned (recorded so nobody re-asks): FFT, complex formats,
higher-order gradients and custom autograd Functions, control flow in a
`@grad` body (its own design, tensor-macro-design section 8), memory
mapping, `np.loadtxt` / `np.savetxt` beyond `datasets.read_delimited`, `nan_to_num`, `meshgrid`, `bincount` / `histogram`. Each can be
filed when a program asks for it.

**Order.** T1-1, T1-4 and T1-7 can start now, in parallel with K1 (they
touch the unary and binop tables, not K1's new kernels; one lane at a
time on `tensorkern.h` to keep the rebase cheap). T1-5 / T1-6 / T1-8
follow K1. T3-1 (masks) and T3-2 (creation) are the two ruled designs
with the most rank-A rows behind them; T3-3 (`shape`) is the cheapest
rank-A win.

## 7. Decisions (DEC-TC-*), ruled (a)

**All fifteen RULED (a) by the user on 2026-12-04** (the ruling's text is on
#1888). T3-10, T3-11 and T3-13 are therefore deferred, not filed: their
(a) options defer them until a program needs them (DEC-TC-11, -12, -13).

- **DEC-TC-1, vocabulary when numpy and torch disagree.** (a) The
  spelling already in velo's family wins; otherwise numpy's for array
  operations (`expand_dims`, `swapaxes`, `concatenate`, `transpose`
  with an axes bracket, `clip`, `astype`) and torch's for NN functional
  (`softmax`, `layer_norm`, `one_hot`, `silu`, the losses), which is the
  split K1 already made (`take`, numpy; `normalize`, torch; `top_k`, TF / JAX's, torch says `topk`);
  (b) torch everywhere (`unsqueeze`, `cat`, `permute`, `clamp`), the
  vocabulary model code is written in; (c) both spellings as aliases
  (two names for one operation, which the naming census avoids everywhere else).
- **DEC-TC-2, masks and comparisons.** (a) A tenth storage format
  `BOOL` (one byte, reads as `bool`, writes `True`/`False`), and
  `< <= > >= == !=` on tensors are elementwise and answer
  `Tensor[BOOL, same shape]` (numpy and torch); `if a == b:` is then a
  type error (a mask is not a `bool`), so the Python-list reading never
  silently applies; `array_equal(b)` answers a `bool` with NaN unequal
  and `-0.0 == 0.0`; safetensors BOOL follows. (b) Masks are `U8`
  0 / 1 tensors (no new format; `m[i]` reads an `int`, unlike both
  references). (c) Comparisons answer the operand's own format, 0.0 /
  1.0 (cheap, but `where` then takes any tensor as a condition).
- **DEC-TC-3, where creation lives.** (a) Static methods on the type
  bracket, the `from_le_bytes` precedent: `Tensor[F32, [2, 3]].ones()`,
  `.full(v)`, `Array[F32].arange(n)`, `.linspace(a, b, n)`,
  `Tensor[F32, [n, n]].eye()`, `Array[F32].from_list(xs)`, `t.zeros_like()`
  etc. as methods of a value; free functions that join or split tensors
  (`concatenate`, `stack`) are static methods the same way; (b) a
  constructor keyword, `Array[F32](n, fill=1.0)` (G25's spelling), for
  `full` / `ones`, plus (a) for the rest; (c) a stdlib module of free
  functions (`ml.ones(...)`), which naming.md's "no `tensor` module"
  paragraph argues against (`@native` cannot carry a generic shape).
- **DEC-TC-4, shape and dtype queries.** (a) Methods, `t.shape()` (a
  `List[int]`), `t.ndim()`, `t.numel()`, `t.dtype()` (a `str` such as
  `"F32"`): velo has no attributes on a builtin type, and a method
  reserves nothing; (b) attribute spelling (`t.shape`, numpy and torch),
  a new language feature (read-only properties on builtin types);
  (c) free functions `shape(t)`. Note torch's `t.size()` is the shape and
  numpy's `a.size` the element count: (a) avoids `size` for that reason.
  The debugger's `array_ndim` / `array_dim(axis)` / `array_dtype` rows
  (naming.md) are the precedent: `ndim` is the rank, `dim` one axis's
  extent.
- **DEC-TC-5, general broadcasting.** (a) Adopt numpy's rule for every
  elementwise op (align from the right, prepend size-1 axes, stretch
  size 1), the result type computed at compile time from the two static
  ranks; a run-time extent mismatch stays a positioned fault; this lifts
  DEC-T-BCAST's "nothing else broadcasts"; (b) keep K1's rank-1 onto
  rank-2 as the only promotion (explicit `expand_dims` otherwise);
  (c) promotion only for a rank-1 operand onto any rank.
- **DEC-TC-6, `+=` and friends on a tensor.** (a) IN PLACE: `a += b`
  writes into `a`'s block, visible through every view of it (numpy and
  torch), requires `a` to be `mut` and the result type to equal `a`'s
  (no broadcast growth); (b) sugar for `a = a + b` (a fresh block,
  views of the old one keep the old values: differs from both
  references); (c) refuse, with the rewrite in the message.
- **DEC-TC-7, casting.** (a) `t.astype[F64]()`: the format rides the
  compile-time bracket as `reshape`'s extents do; float to int truncates
  toward zero as numpy's `astype` does, and an out-of-range value or NaN
  then wraps (velo's choice, the integer-narrowing rule of ref-05: numpy
  leaves that case platform-dependent; T3-6 pins it, or asks again if
  NaN should fault), int to float rounds to nearest even; (b) `t.to[F64]()` (torch's word, but
  `to` is the GPU design's working name for a device move, DEC-GT);
  (c) one method per format (`t.float()`, `t.half()`), torch's.
- **Coined or altered spellings** the naming rows must settle even
  under these rulings: `from_list` (numpy and torch spell it
  `array(list)` / `tensor(list)`), `zeros_like()` as a METHOD (both
  references make it a free function) and `clip_grad_norm` (torch's has
  a trailing `_` for in place).
- **DEC-TC-8, printing a tensor.** (a) numpy's `str()` layout
  (`[[0. 1.]\n [2. 3.]]`, nested brackets, rows on lines, an elided
  middle past 1000 elements), each element in velo's own float text, and
  `repr` = `Tensor[F32, [2, 2]]([[...]])`; (b) torch's
  (`tensor([[0., 1.], ...])`); (c) keep printing refused, add
  `tolist()` only.
- **DEC-TC-9, random tensors.** (a) Methods on `random.Random` that fill
  or return a tensor, bit-identical on both backends because the C
  kernel replays the same SplitMix64 as `random.velo`
  (`r.uniform[F32, [2, 3]]()`, `r.normal[...]()` with a pinned
  Box-Muller, `r.integers[...](lo, hi)`, `r.permutation(n)`), dropout as
  `t.dropout(r, p)`; (b) static creation methods taking a generator,
  `Tensor[F32, [2, 3]].randn(r)` (DEC-TC-3's place); (c) a process-wide
  seed as torch has (a hidden global the language avoids elsewhere).
- **DEC-TC-10, `var` / `std` default.** (a) numpy's population default
  (`ddof=0`) with a `ddof=` keyword; (b) torch's unbiased default
  (`correction=1`); (c) both keywords. A silent factor of n / (n - 1)
  is the trap either way.
- **DEC-TC-11, `@` and `einsum`.** (a) No `@` operator: `@` stays the
  compile-time sigil and `matmul` the method; `einsum` is deferred until a
  program needs a contraction that `matmul` plus views cannot express;
  (b) admit `@` in binary-operator position (a parser rule that must not
  shadow `@name(args)` expression invocations); (c) `einsum` with a
  compile-time subscript string, checked like a shape.
- **DEC-TC-12, linear algebra beyond matmul.** (a) Out of scope until a
  program needs it (none of the five reference programs does); then
  `_accel` names over LAPACK only, since a decomposition's exactness
  cannot be pinned the way `matmul`'s order is; (b) portable
  implementations with a pinned order for `solve`/`inv`/`det`/`cholesky`;
  (c) bind LAPACK as the only implementation (the travel box and Windows
  have none).
- **DEC-TC-13, convolution and pooling.** (a) Defer to #1101 (training);
  when built: NCHW (torch's layout), direct loops with a pinned
  accumulation order plus an `_accel` im2col + BLAS twin; (b) NHWC;
  (c) build now for the MNIST CNN example.
- **DEC-TC-14, `.npy` I/O and pickle.** (a) A `npy` module (load / save
  `.npy` of the nine formats, C order; Fortran order and object arrays
  refused by name; `.npz` later), and `torch.save` / pickle files never
  (a pickle runs code); (b) fold `.npy` into `safetensors`' module as a
  second format; (c) no `.npy`: safetensors only.
- **DEC-TC-15, Python builtins over a rank-1 Array.** (a) `sum min max
  sorted enumerate zip in` accept a rank-1 Array where they accept a
  List (`for x in a` already does), each lowering to the kernel where
  one exists; (b) keep them refused and point at the method
  (`a.sum()`); (c) accept only the ones with a kernel (`sum min max`).

## 8. Findings outside the plan

- **ref-05 is stale on two points.** It says `for x in a` is "not yet"
  (it works on both backends at rank 1; rank 2 refuses with its own
  message) and never documents `t.copy()` (a deep, compact copy; probed:
  `a.transpose().copy().reshape[6]()` works on both backends). T1-7 fixes
  the page.
- **G25 (`fill=`, slice assignment, a scalar comparison to a mask) is
  BIBLE3's** (main, 2026-12-04): its fill and slice-assignment rows count
  as IN PROGRESS; the mask TYPE behind a comparison is still DEC-TC-2
  (T3-1), which BIBLE3's comparison must not pre-empt.
