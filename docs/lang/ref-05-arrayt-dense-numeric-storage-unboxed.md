<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
## `Array[T]` — dense numeric storage, unboxed

An **Array** is a one-dimensional block of raw numeric storage: no per-element
tag, no per-element pointer, and a 64-byte-aligned base. `Array[F32, 1024]` is
4096 bytes. A `List[float]` of the same 1024 values is four times that, plus a
tag test on every read.

```velo
mut a = Array[F32, 8]()     # a FIXED length, zero-filled
mut b = Array[I16](n)       # a DYNAMIC length, zero-filled
a[0] = 1.5
b[0] = b[0] + 1
total = a[0] + a[-1]        # a negative index counts from the end, as a list's does
n_elems = len(a)
```

**The element parameter is a STORAGE FORMAT, not a type.** The formats are
`F64 F32 F16 BF16` and `I64 I32 I16 I8 U8 U16`. Nothing computes in them: reading an
element **widens** it to velo's ordinary `float` (for every float format) or
`int` (for every integer one), and writing **narrows** it back. So `a[i]` has
type `float` for an `Array[F32]` and type `int` for an `Array[I16]`, and every
operator, builtin and annotation you already know applies unchanged.

- **Float narrowing rounds to nearest, ties to even.** `a[0] = 1.1` on an
  `Array[F16]` stores 1126/1024 and reads back exactly that; on an
  `Array[BF16]` it stores 141/128. The two differ because the formats do.
- **Integer narrowing WRAPS**, two's-complement, silently and totally — the
  same rule velo's own `int` arithmetic follows, so the language does not
  answer "what does overflow do?" two ways. `40000` into an `Array[I16]` is
  `-25536`. The unsigned formats `U8` and `U16` read back zero-extended:
  `40000` into an `Array[U16]` is `40000`, `70000` is `4464`, `-1` is
  `65535` (16-bit images and depth maps are `U16`).
- **Widening is exact**, always. Reading an element and writing it straight
  back changes nothing.

**A run-time length of 0 is an EMPTY Array**, a value like any other (numpy's
posture): `len` is 0, every index faults as any out-of-range index does,
`sum()` is 0, `mean()` is `nan` (there is no element to average; an axis
mean over an empty axis is `nan` per result too), an elementwise op answers
another empty tensor, a `matmul` with an empty inner extent answers zeros, and
`to_le_bytes()` is `b""`. A dynamic Tensor extent of 0 is the same, per axis.
A STATIC extent of 0 (`Array[F32, 0]`, or a literal `reshape[0, 2]`) stays a
compile error: every element use of that type would be a fault the compiler
can name. A negative length faults. An EMPTY SLICE (`t.slice[k, k]()`) is not
admitted yet and still faults; numpy's empty slice is a follow-up.

**The format names are contextual.** `F32`, `BF16` and the rest are recognised
only inside the `Array[...]` bracket — the way `where` is. They reserve nothing:
a struct, enum, field, method or local of your own called `F32` keeps compiling,
and can sit in the same program as a real `Array[F32]`.

### Two spellings, one type

`Array[T, N]` fixes the length in the **type**; `Array[T]` takes it at the
call. They are **distinct types** — `Array[F32, 8]`, `Array[F32, 9]` and
`Array[F32]` are three types, and `Array[F32, 8]` never becomes `Array[F32, 9]`.

**A fixed length widens into the dynamic spelling, one way only.** An
`Array[F32, 8]` genuinely *is* a rank-1 block of run-time length, so it passes
wherever `Array[F32]` is declared — as an argument, as an assignment, as a
return:

```velo
task total(a: Array[F32]) -> float:
    """Works for any length."""
    mut s: float = 0.0
    mut i: int = 0
    while i < len(a):
        s = s + a[i]
        i = i + 1
    return s

mut a = Array[F32, 8]()
print(total(a))            # fine: the length is forgotten, nothing is copied
d: Array[F32] = a          # also fine, and also free

b: Array[F32, 8] = d       # error: cannot assign Array[F32] to 'b' of type
                           #        Array[F32, 8]
```

The reverse is refused because it would need a check the language does not
have: there is no way to test a block's length at run time and *earn* the fixed
type. The **storage format never widens either** — `Array[F32, 8]` does not
pass where `Array[F64]` is declared, because that conversion would have to copy
the whole block, and a silent copy is the cost this type exists to make
visible. The rank never widens: a `Tensor[F32, [2, 3]]` is not an `Array[F32]`.

So a helper that works for any length takes `Array[F32]`, and every caller —
fixed or dynamic — can use it. What you give up at that helper is the compile-
time bounds check below; inside it, `a[10]` is a runtime fault rather than an
error at your desk.

What the fixed spelling buys is **bounds checking at compile time**:

```velo
mut a = Array[F32, 4]()
a[7] = 1.0        # error: index 7 is out of range for Array[F32, 4]
```

Where the compiler cannot see it — a dynamic length, or an index that is not a
constant — the violation is a **runtime fault** carrying its `path:line:col`,
identically on both backends. That split is the language's standing rule: a
violation is a compile error where the compiler can see it and a fault where it
cannot.

`N` folds through the same constant evaluator everything else does, so
`Array[F32, 4 + 4]` and `Array[F32, 8]` are the same type. It must land between
1 and 268435456.

### Filling an Array from a comprehension

A list comprehension that is the value of a binding annotated `Array[T]`
fills the array directly, element by element in index order; no `List` is
built and nothing is copied:

```velo
r: Array[F64] = [math.sin(float(i) / 100.0) for i in range(n)]
```

The array is allocated before the first element, so the iterable must be
sized (`range(...)`, a `List` or a rank-1 `Array`), the comprehension has one
loop variable and no `if` filter, and a generator is refused (it would be
collected before the first element). Each element is stored as `r[i] = e`
stores it. Only the value of an annotated binding builds an Array: bind it
first, then return or pass it. (docs/auto-parallel-design.md section 6.)

A static length works the same way, spelled `Array[T, n]` or as the rank-1
`Tensor[T, [n]]` (one type): the comprehension must make exactly `n`
elements. When the count is known at compile time (`range` over int
literals; a `const` name is checked at run time) a different one is a
compile error; otherwise it is checked before the first
element, a fault at the binding:

```velo
w: Tensor[F64, [4]] = [float(i) * 0.25 for i in range(4)]
```

A Tensor of rank 2 or more, or one with a `device=`, is refused.

### `device=host` — where the bytes live

The bracket takes one keyword argument, and it names the memory the block sits
in:

```velo
a: Tensor[F32, [2, 3], device=host] = Tensor[F32, [2, 3], device=host]()
b: Tensor[F32, [2, 3]] = a       # the SAME type: an omitted device is `host`
```

**`host` is the only device today.** Naming any other one is a compile error
that says so:

```velo
t: Tensor[F32, [2, 3], device=cuda]
# error: 'cuda' is not an available device: `host` is the only one today,
#        and device backends are future work
```

That refusal is the point of the tag existing this early: the type system has
the slot, so adding a device later is a phase rather than a redesign, and in
the meantime a program that asks for a GPU is told the truth instead of quietly
running on the CPU. The keyword comes **last**, after the storage format and
the shape, and `device` is the only keyword the bracket takes. Like the storage
formats, the device names are **contextual** — recognised only inside an
`Array[…]` / `Tensor[…]` bracket, reserving nothing, so your own `host` keeps
compiling.

When a device does land, moving a block between two of them will be an explicit
method returning a new tensor, never an assignment — for the same reason a
storage format never widens: the copy is the cost this type exists to make
visible.

### Crossing a task boundary

An Array may be a **local**, a **task parameter**, a **task return**, a
**struct field**, a **spawn argument**, a **spawned task's result**, the **ok
half of a fallible `-> Array[F32] ! E`**, a **list element** and a **dict
value**. A synchronous call crosses no boundary, so a block is passed by
reference and never copied. Every position that DOES cross **deep-copies** the
block -- descriptor and elements alike -- into the receiving task's own memory,
which is the same call-by-value rule a `List` or a struct argument already
follows. A container crossing copies **every element**, not the list of
pointers:

```velo
struct Model:
    """weights and a bias"""
    w: Array[F32, 4]
    bias: float


task score(m: Model) -> float:
    """the child gets its OWN copy of m.w"""
    return m.w[0] + m.bias


task main() -> int:
    """a struct with an Array field crosses a spawn"""
    mut w = Array[F32, 4]()
    w[0] = 2.0
    m = Model(w, 0.5)
    with Domain() as d:
        f = spawn score(m) inside d
        r: float = await f
        print(r)                    # 2.5
    return 0
```

```velo
task load(n: int) -> Array[F32, 2] ! DataError:
    """a fallible loader returning one feature row"""
    if n < 0:
        fail DataError("no rows")
    mut a = Array[F32, 2]()
    a[0] = 1.0
    return a


task widths(rows: List[Array[F32, 2]]) -> int:
    """every ELEMENT of the list arrives deep-copied"""
    return len(rows) + int(rows[0][0])


task main() -> int:
    """the `!` ok half and a list's ELEMENTS both cross by deep copy"""
    mut rows: List[Array[F32, 2]] = []
    with Domain() as d:
        f = spawn load(1) inside d
        r = await f
        match r:
            case DataError(msg):
                print(msg)
            case a:
                rows.append(a)      # the ok half, in this task's own memory
        g = spawn widths(rows) inside d
        n: int = await g
        print(n)                    # 2
    return 0
```

The ok half must be the Array **itself** -- a `-> List[Array[F32]] ! E` still
declines, because a bare `List` ok half does not cross a spawn either (that is
a separate, pre-existing limit, not an Array one).

A mutation on either side after the crossing is private to that side. A
**view** (a `transpose()`/`reshape()`/`slice()` result) is **materialized** by
the copy into a fresh compact block of the view's own shape -- a view borrows a
block owned by the sender, so there is nothing else it could soundly mean. The
copy costs what it says it costs: one allocation and one pass over the
elements.

One consequence is visible, and it is the only one: **a crossed view is a
base**, so it can be `reshape`d where the original could not.

```velo
mut t = Tensor[F32, [2, 3]]()
v = t.transpose()          # a [3, 2] VIEW, strided
v.reshape[6]()             # error: reshape needs a contiguous source
                           #        (a transposed view is not one)
```

Cross that same `v` into a task and the parameter it arrives as reshapes
fine -- it is a fresh compact block, not a view of somebody else's. Both
backends agree; the value you read through it is identical either way.

### Bytes: `to_le_bytes`, `from_le_bytes`, `fs.read_into`

An Array's bytes are its elements, each in its storage format's own bits,
little-endian. Converting them is one call, whatever the length:

```velo
b: bytes = a.to_le_bytes()             # any format, any rank, row-major
c = Array[F32].from_le_bytes(b)        # a new Array[F32] of len(b) // 4
n = fs.read_into(f, pos, mut_array) !  # a file straight into an Array
write(f, b)                            # write() takes bytes too
```

- **Nothing is widened or rounded.** An F16 element's image is its 16-bit
  pattern, an F32 NaN keeps its payload, and a subnormal keeps its bits. The
  rounding happens where it always did: at `a[i] = x`.
- **A bit-exact load is not a guarded store.** With the numerical guard on,
  `from_le_bytes` and `fs.read_into` still store a NaN or an infinity the
  bytes hold: they copy bits, they do not compute.
- **A view reads and writes through its strides**: a transposed Tensor's
  image is its own logical (row-major) order.
- **`Array[F32].from_le_bytes(b)` is Array's one static method.** The bracket
  names only the format. Bytes that are not a whole number of elements are
  a fault naming the count; no bytes make an empty Array.
- **`fs.read_into(f, pos, a) -> int ! IoError`** stores whole elements and
  answers the bytes it stored. That is fewer than the Array holds when the
  file ends first, and the elements it does not reach keep their values. It
  is 0 at or past the end of the file. The File's offset does not move.
  `a` must be a `mut` binding. The read BLOCKS its scheduler thread for its
  duration (it is not a file park site), so several tensors read at once from
  spawned tasks under `--cores N` run side by side.

### What v1 does not do yet

An Array is still refused in a few positions, with a diagnostic naming each,
and they fall into two groups for two different reasons.

**A set element and a dict KEY** are refused because a set dedups and a dict
key looks up **by value**, through `__eq__` and `__hash__` from one source, and
an Array has neither. Comparing float elements would have to settle what `-0.0`
and `NaN` mean, and hashing a block you can then write into would let a stored
key change out from under its bucket. Nothing about copying is in the way here;
a decision about array equality is.

**The rest** are refused because the value would have to travel inside
something ELSE's copy, and each of those copies is written for a 64-bit slot or
a single pointer it can memcpy:

- a **tuple position**;
- a **channel element** -- though a `Chan[List[Array[F32]]]` is fine, because
  the list has a per-element copy;
- and the places one can hide: a `*args`/`**kwargs` element, and a generic
  struct's type argument (`Box[Array[F32]]`). The base of a **refinement type**
  is refused for its own third reason -- a by-reference base's predicate may
  only test `self` against None, and an Array is never None.

The runtime refuses a copy it cannot make itself as well, so a shape the list
above misses fails cleanly rather than silently.

**`for x in a`** works at rank 1 on both backends, reading each element as its
scalar type (`float` for a float format, `int` for an integer one); at rank 2
and above it is refused (row iteration is not built yet: index the rows).
Also not yet: **`print(a)`** (print
its elements; the message carries the rewrite).

**`t.copy()`** is a deep copy into a fresh, compact, contiguous block of the
same shape and format: the one way to turn a view that is not a run of elements
(a `transpose()`) into one a `reshape` or `flatten()` can take
(`a.transpose().copy().reshape[6]()`). **`t.tolist()`** copies a rank-1 tensor
into a `List[float]` (a float format) or a `List[int]` (an integer format), the
list a `for x in t` over it would build; for a higher rank write
`t.flatten().tolist()`.

## `Tensor[T, [dims]]` — the same storage, shaped

A **Tensor** is an `Array` with more than one axis. The shape lives in the
**type**, as a bracketed list of constant extents:

```velo
mut t = Tensor[F32, [2, 3]]()   # six F32s, zero-filled, in a 2x3 shape
t[1, 2] = 1.5                   # one index per axis
x = t[-1, -1]                   # a negative index counts from the end of ITS axis
rows = len(t)                   # 2 — len is AXIS 0, not the element total
```

Everything the Array section says about storage still holds unchanged: the
element parameter is a **storage format**, a read widens to `float` or `int`
and a write narrows back, the block is 64-byte aligned, and the same positions
cross and the same ones are refused -- `Tensor` is not a second decision
anywhere.

**`Array` IS the rank-1 spelling.** `Array[F32, 8]` and `Tensor[F32, [8]]` are
not two types that convert — they are **one type**, with one descriptor and one
runtime object. A value of either passes wherever the other is declared, one
set of kernels will serve both, and a diagnostic prints the shorter spelling at
rank 1 (`Array[F32, 8]`) and the longer one above it. `Array[F32]`, the dynamic
length, is the rank-1 member whose single extent is known only at the
constructor — and the one the fixed rank-1 spellings widen into, in the one
direction described above. A dynamically-shaped tensor ABOVE rank 1 exists too
(see *Run-time extents* below) and inherited that same per-axis rule verbatim.

The rank is part of the type, so an index list LONGER than the rank is a
**compile error**. A SHORTER one is a **view** — `t[0]` on a
`Tensor[F32, [2, 3]]` is row 0 as an `Array[F32, 3]` (see *Run-time views*
below).

**A constant extent is folded through the same evaluator an Array's length
uses**, so `Tensor[F32, [2 + 1, 2 * 2]]` and `Tensor[F32, [3, 4]]` are one
type. Rank runs from 1 to **8**.

An extent may also be **symbolic** — a const-generic value parameter, where
`matmul(A: Tensor[F32, [M, K]], B: Tensor[F32, [K, N]])` checks the shared `K`
without either being a constant — or, since gitea #112, known only at **run
time**.

### Run-time extents: `_`, and a bare `Tensor[T]`

```velo
mut x = Tensor[F32](rows, cols)        # rank 2, both extents run-time
mut y = Tensor[F32, [_, 3]](rows)      # any rows, exactly 3 columns
task f(t: Tensor[F32]) -> float:       # `Tensor[F32]` IS `Tensor[F32, [_, _]]`
    return t.sum()
```

`_` in a shape list marks one axis as a **run-time extent**; the constructor
supplies one value per `_` axis, in axis order — the rule `Array[F32](n)` has
always had. A bare `Tensor[F32]` is the rank-2 all-dynamic shorthand, because
`Array[F32]` already owns rank 1; rank 3 and up spell their axes out
(`Tensor[F32, [_, _, _]]`). Diagnostics always print the `_` form, so the rank
the shorthand chose is never hidden.

**The RANK is always static.** It is part of the type at every spelling, which
is what lets `t[i]` on a rank-2 tensor BE a row view — the answer's rank is a
compile-time fact, and on a rankless tensor it could not be decided at all.

**Where an agreement is checked follows what is known**: two constant extents
disagree at COMPILE time, and a pair with a `_` on either side faults at RUN
time, positioned at the statement, identically on both backends. That covers
an index past a run-time extent, an elementwise shape disagreement, `matmul`'s
inner dimension, and `reshape`'s element count. An elementwise result keeps
whichever extents were constant, so mixing a fixed and a dynamic operand loses
nothing.

Still refused, by name: the bracketed `slice` on a run-time length (the
run-time spelling is `t[lo:hi]`, below). `@grad` and `@elementwise` used to
want literal extents too; both now take run-time ones (gitea #173 / #120).

### Views: `reshape`, `transpose`, `slice`, `flatten`

Four methods return a **view** — a different shape, stride vector and offset
over the **same block**:

```velo
mut t = Tensor[I32, [2, 3]]()
mut flat = t.reshape[6]()     # the same six elements, row-major, as an Array[I32, 6]
p = t.transpose()             # every axis reversed: a Tensor[I32, [3, 2]]
s = t.slice[1, 2]()           # rows 1..2 (half-open) — rank preserved, a [1, 3]
u = t.slice[0, 2, 2]()        # every 2nd row (an optional third arg, a STEP)
```

**A view aliases its base, and that is the design.** Nothing is copied, and a
write through any name for an element is visible through every other:

```velo
flat[5] = 99
print(t[1, 2])                # 99
```

The extents ride the **compile-time bracket** — the same one `Array[F32, 8]`
and `f[8](x)` use — so a view's shape is static and the compiler checks it:

- `reshape` must **preserve the element count**, and a mismatch is a compile
  error (`t.reshape[4, 2]()` on a 2x3 names both counts);
- `slice[lo, hi]` must be a **non-empty range inside axis 0**, checked the same
  way; an optional third arg, `slice[lo, hi, step]`, is a **positive,
  compile-time-constant stride** — `strides[0] *= step` and
  `shape[0] = ceil((hi - lo) / step)`, still zero-copy. A negative step is not
  yet supported (a clean compile error); a step of zero is a compile error
  either way;
- `transpose()` takes no bracket: it reverses every axis, at any rank;
- one extent of a `reshape` may be **`-1`** (`t.reshape[3, -1]()`), which takes
  what the others leave of the element count, as numpy and torch do. It needs a
  statically known count and every other extent constant, and the others must
  divide the count (each is a compile error otherwise); at most one `-1`;
- **`t.flatten()`** is `t.reshape[-1]()`: a rank-1 view of every element in
  row-major order, with the same static-count requirement and the same
  contiguity fault (copy a transposed view first).

One thing the type cannot say, so it is a **runtime fault** instead: a
`reshape` reinterprets a *run* of elements, and a transposed view is not one.
`t.transpose().reshape[6]()` faults, with its `path:line:col`, identically on
both backends. Slicing and reshaping stay contiguous, so this is reachable only
through a transpose.

Views compose: a slice of a slice adds offsets, a slice of a transposed view
stays transposed. And because a rank-1 view is an ordinary `Array`, flattening
a row is how you hand it to a helper written over `Array[T, N]`.

**No refinement can ever attach to this storage.** A refinement type
(`type X = Tensor[...] where ...`) is refused, which is what keeps the
aliasing safe: an invariant proved about one name would be silently broken by
a write through another. A tensor may be a struct field (both backends accept
one).

### Run-time views: `t[i]` and `t[lo:hi]`

The three views above take their arguments in the compile-time bracket. Two
more spellings take them at **run time** — a row, and a range of rows:

```velo
mut x = Tensor[F32](rows, cols)
r = x[i]                      # row i, as an Array[F32] — a rank-1 VIEW
d = len(x[0])                 # ...so len() of a row reads AXIS 1
b = x[lo:hi]                  # rows lo..hi-1 — a rank-2 view, a mini-batch
o = b.matmul(w)               # every kernel works on a view unchanged
```

**Fewer indices than the rank is a view of the axes that remain.** `k` indices
on a rank-`n` tensor yield a view of rank `n - k`, so on a rank-3 tensor `t[i]`
is a plane and `t[i, j]` is a row. The index rule is the ELEMENT access's, and
literally the same code: a negative index counts from the end of its own axis,
and one out of range is the same positioned fault — so `t[i][j]` is in range
exactly when `t[i, j]` is.

**`t[lo:hi]` is `slice[lo, hi]()`'s run-time twin**: rank-preserving, axis 0
becomes a run-time extent, every other axis is inherited. Both bounds are
required and there is no step (`t.slice[lo, hi, step]()` is the strided view);
a range outside axis 0 **faults** rather than clamping, unlike a list's or a
string's slice — which also **copy**, where these two alias.

These are views like the other three: they alias, they compose, a write through
one lands in the base (`x[i][j] = v`), and a region crossing materializes them.
A row of a row-major tensor is contiguous, so fusion and the accelerated
`matmul` take it unchanged; a row of a transposed view is strided and simply
takes the portable path.

A partial index is a **read** only: `t[i] = row` is a compile error, because a
whole-row store would be a second rule. Write through the row instead.

### Arithmetic: elementwise operators and three kernels

`+`, `-`, `*` and `/` work on two tensors of the **same type**, producing a
**new** tensor:

```velo
mut a = Tensor[F32, [2, 3]]()
mut b = Tensor[F32, [2, 3]]()
c = a + b          # a new Tensor[F32, [2, 3]]; nothing is written in place
d = a * b - c
q = a / b
```

"Same type" is the whole agreement rule for two tensors, and it is the rule you
already know: same storage format, same rank, same shape. Any disagreement is a
**compile error** naming the two types and the axis they differ on. There is no
dtype promotion — an `F32` and an `F64` do not mix. The one thing the compiler
cannot decide is two **dynamic** `Array[T]` lengths, which are one type but may
be different numbers; that is a runtime fault carrying its `path:line:col`, the
language's standing split.

**A tensor and a number DO mix, in either order** — that is broadcasting a
scalar, and it is the only broadcasting the language has:

```velo
w = w - lr * g          # the SGD step: `lr` is an ordinary float
p = 1.0 - t             # the scalar may be on either side
half = t / 2.0          # ... and `-` and `/` notice which side it was on
```

The result is the **tensor's** type, dynamic extents and all; a scalar has no
shape to disagree about. Two rules go with it:

- **The scalar keeps its full precision.** `t * 0.1` on an `F16` tensor
  multiplies each element by the binary64 `0.1` and rounds the *product* once,
  at the store. It is never narrowed to the storage format first, which would
  be a second rounding point and a different answer.
- **The classes must match.** An `int` scalar against a float tensor converts
  exactly (`t * 2` is `t * 2.0`), but a `float` scalar against an
  *integer*-format tensor is a compile error — storing it would need a silent
  truncation the language does not do anywhere else. A `bool` scalar counts
  as an int here too (`t + True` is `t + 1`), the same Python bool-is-int rule
  every other numeric context in the language already follows.

**A SINGLETON AXIS BROADCASTS** (gitea #174). For `+ - * /` on two tensors of
the same rank, an operand axis whose extent is exactly **1** — a literal `1`
or a run-time extent that turns out to be 1 — stretches to the other
operand's extent on that axis:

```velo
mut a = Tensor[F32, [2, 3]]()
mut row = Tensor[F32, [1, 3]]()    # one value per COLUMN
mut col = Tensor[F32, [2, 1]]()    # one value per ROW
s = a + row                        # [2, 3] — `row` repeats down the rows
p = a * col                        # [2, 3] — `col` repeats across the columns
b = a + Tensor[F32, [1, 1]]()      # [2, 3] — a one-element bias
o = row + row.transpose()          # BOTH axes stretch: [1, 3] + [3, 1] = [3, 3]
```

Both axes may stretch, which is not a second rule but the first applied
twice: `[1, k] + [k, 1]` is `[k, k]`, the outer-product shape. Rank 1
stretches the same way (`[1] * [n]` is `[n]`). The result takes the per-axis
stretch, so `row + a` and `a + row` have the same type.

**A RANK-1 TENSOR BROADCASTS ONTO A RANK-2 ONE** along the last axis, which
is numpy's rule for that pair: the shapes line up at their last axes, the
rank-1 `[k]` acts as `[1, k]`, and then the per-axis rule above applies. So
`[n, k] + [k]` is `[n, k]` (a bias after a matmul: `x.matmul(w) + b`), in
either order and for all four operators, and `[n, 1] + [k]` is `[n, k]`.
Other rank pairs (a rank-3 against a rank-1, ...) are still a compile error
naming both ranks; numpy's general rule for every pair is planned. A
mismatch the compiler can see (both extents literal, neither 1, unequal) is a
compile error naming the axis of the result; one it cannot (a `_` extent on
either side) is a positioned fault at the operation, on both backends.
Nothing is copied: natively the stretched operand is a stride-0 view over the
same block. A `@grad` body does not differentiate the rank-1-onto-rank-2 pair
yet and refuses it by name.

**Both storage classes.** A float format computes in `float` and an integer one
in `int` — the same widening a read already does — so integer arithmetic wraps
two's-complement exactly as velo's own `int` does.

**`/` is float-formats only, and a zero divisor FAULTS.** Two rules, each
inherited rather than invented:

- `/` is **true division**, whose result is always a `float`, and tensor
  arithmetic does not promote a storage format — so `I32 / I32` is a compile
  error telling you to use a float dtype rather than quietly meaning floor
  division.
- An element divided by **zero** raises the same *"division by zero"* fault
  velo's scalar `/` already raises, positioned at the statement, on both
  backends. It is not an `inf`. Everything else about division is IEEE: an
  overflowing quotient is an infinity like any other, and the numerical guard
  (below) is what decides whether a non-finite *result* is allowed to be
  stored.

**`**`, `//`, `%` and `maximum` / `minimum`** (gitea #1892) are elementwise on
two tensors or a tensor and a number, with `+`'s own operand rules (one storage
format, the broadcast shapes above, an `int` scalar into a float tensor, a
`float` scalar into an integer tensor refused):

```velo
p = a ** b              # libm's pow per element: FLOAT dtypes only, the tensor is the base
q = a // b              # floor(a / b) per element (float and integer storage)
r = a % b               # the divisor's sign, as the scalar `%` (float and integer)
m = a.maximum(b)        # the larger of each pair; also minimum(); b may be a number
```

- `//` and `%` are velo's **scalar** rules, not numpy's or torch's: a float `a // b`
  is `floor(a / b)` (`1.0 // 0.1` is `10.0`, where Python and torch answer `9.0`),
  and an integer one floors and wraps like the scalar (`INT64_MIN // -1`). A zero
  divisor raises the scalar operator's own fault — *"division by zero"* for `//`,
  *"modulo by zero"* for `%` — at the statement, on both backends.
- `**` has no integer form (an integer power is the scalar helper's checked
  business) and no tensor-exponent-over-number form: `2.0 ** t` is a compile
  error. `0.0 ** -1.0` is `inf` and `(-8.0) ** 0.5` is `nan`, IEEE's answers;
  the numerical guard judges the store.
- `maximum` and `minimum` **propagate a NaN** from either operand (the numpy
  and torch behaviour), and of two zeros the larger is `+0.0` and the smaller
  `-0.0`.
- None of the five joins automatic fusion: a chain containing one runs as the
  separate kernels, the same values on both backends.

Twenty-seven **kernels** are methods on a tensor:

```velo
s = t.sum()             # every element, as `float` (or `int`) — a full reduce
m = t.mean()            # sum()/count, as `float` — FLOAT dtypes only
r = t.relu()            # a new tensor, each element clamped at zero
a = t.abs()             # absolute value, any dtype (also `abs(t)`)
p = a.matmul(b)         # rank-2 matrix product; the inner dimensions must agree
e = t.exp()             # elementwise exp — FLOAT dtypes only
l = t.log()             # elementwise natural log — FLOAT dtypes only
g = t.sigmoid()         # elementwise 1 / (1 + exp(-x)) — FLOAT dtypes only
h = t.tanh()            # elementwise tanh — FLOAT dtypes only
f = t.erf()             # elementwise error function — FLOAT dtypes only
u = t.gelu()            # elementwise exact GELU — FLOAT dtypes only
p = s.softmax(axis=1)   # each row normalised to sum to 1 — FLOAT dtypes only
n = s.layer_norm(g, b)  # each row standardised, scaled, shifted — FLOAT only
q = s.rms_norm(g)       # each row divided by its root mean square — FLOAT only
e = w.take(ids)         # the rows (or elements) at a List[int] of ids
x = t.max()             # the largest element, as `float` (or `int`)
i = t.argmax()          # its row-major position, an `int`
k = v.top_k(5)          # the 5 largest elements' positions, a List[int]
u = v.normalize()       # each row divided by its L2 norm — FLOAT only
r = t.sqrt()            # elementwise sqrt, nan below 0 — FLOAT dtypes only
l2 = t.log2()           # likewise log10(), log1p(), expm1(), exp2(), sin(), cos(),
                        # tan(), asin(), acos(), atan(), sinh(), cosh(),
                        # floor(), ceil(), trunc(), rsqrt(), square(), sign(),
                        # round(), silu(), softplus()
```

The names of the neural-network kernels (`erf`, `gelu`, `softmax`,
`layer_norm`, `rms_norm`, `take`, `max`, `argmax`, `top_k`, `normalize`) are
the numpy/torch spellings, kept by ruling (DEC-956-11), not working names;
so are `maximum` and `minimum`.

(There is a twenty-seventh spelling, `matmul_accel` — the same product with the
accumulation order unpinned, described below.)

**`sum` and `mean` also take an `axis=` keyword**, on a RANK-2 tensor only,
reducing one axis into a NEW rank-1 tensor of the receiver's own dtype and
the OTHER axis's extent:

```velo
c = t.sum(axis=0)        # one result per COLUMN — reduces the rows
r = t.sum(axis=1)        # one result per ROW — reduces the columns
mc = t.mean(axis=0)      # the same shape, sum()/count per column
```

`axis=` is a KEYWORD like `print(..., file=f)`'s — `t.sum(0)` (a positional)
is refused, not silently misread. A literal axis outside `0..1` is a compile
error; a run-time one that turns out to be out of range is a fault, and the
result's own length is then a run-time fact too, exactly like a dynamically
shaped tensor's extent already is. `mean(axis=)` is FLOAT dtypes only, the
same refusal bare `mean()` has; `sum(axis=)` keeps `sum()`'s own int/float
duality. Rank-1 refuses `axis=` by name — that shape is already the full
reduce, spelled with no argument.

`matmul` takes a 2-D receiver and checks the shared inner dimension at compile
time, the same agreement `examples/matmul.velo` writes with a symbolic `K`. Its
operand is a matrix (`[M, K] @ [K, N]` is `[M, N]`) or a VECTOR: `[M, K] @ [K]`
is the rank-1 `[M]`, numpy's and torch's matrix-vector product
(`embs.matmul(q)` scores every row at once), computed by the same loop and
the same order, and `matmul_accel` takes the same shapes. A `@grad` body does
not differentiate the vector form yet and refuses it by name. They are methods
rather than free functions for the same reason the views are: a method is
namespaced by its receiver, so your own `sum` keeps working.

**The accumulation order is part of the contract**, because floating-point
addition is not associative and the low bits of an `F16` result depend on it:

- `sum()` adds in **row-major element order, position 0 first**, into one
  binary64 starting at `+0.0`, and narrows nothing — the result is velo's
  ordinary `float`.
- `matmul` accumulates `k = 0, 1, … K-1` in one binary64 and **narrows once**,
  at the store. So an `F16` product rounds once rather than K times.

**Kernel results go through the numerical guard**, so an armed program faults on
the first non-finite element a kernel produces, at that statement.

#### `abs` — the absolute value, float and integer

`t.abs()` and `abs(t)` are one kernel, with `relu`'s two arms. A float element
goes through `fabs`: a NaN stays a NaN, an infinity loses its sign, `-0.0`
becomes `+0.0`. An integer element takes the scalar `abs`'s own rule, which
wraps: `abs(-128)` of an `I8` is `-128` (128 narrows at the store), and the most
negative `I64` is its own absolute value. A float `abs` joins fusion (below)
like `relu`; an integer `abs` of a format narrower than `I64` does not, so it
always reads the stored (wrapped) element.

#### `exp` / `log` / `sigmoid` / `tanh` / `erf` / `gelu` / `sqrt` / ... — the elementwise transcendentals

These are **FLOAT dtypes only** — the same rule `/` has, and for the same
reason: a tensor arithmetic rule never promotes a storage format, and there is
no meaningful integer `exp`/`log`/`sigmoid`/`tanh`. `exp`/`log`/`tanh`/`erf`
call the **same libm functions** the scalar `math.exp`/`math.log`/`math.tanh`/
`math.erf` are bound to, so a scalar computed from a value and the same value
read out of a one-element tensor agree exactly, not merely closely.

`log(0.0)` is `-inf` and `log(negative)` is `nan` — no fault, exactly as
`math.log` already documents for the scalar case (unlike `/`'s zero-divisor
fault). The numerical guard still applies to the STORE, so an armed program
still catches either as a positioned defect if that is what you want.

`sigmoid` uses the numerically stable `exp(-|x|)`-symmetric form internally —
`1 / (1 + exp(-x))` for `x >= 0`, `exp(x) / (1 + exp(x))` for `x < 0` — so it
never evaluates `exp` on a positive argument, preserving precision for large
negative `x` that a naive `1 / (1 + exp(-x))` would lose (both forms reach the
same correct answer in the limit; the stable form gets there with less
rounding). `tanh` needs no such care; libm's own `tanh` is already stable.

`gelu` is the EXACT GELU, `x * 0.5 * (1 + erf(x / sqrt(2)))` in torch's
operation order (torch's `gelu()` with its default `approximate='none'`), so
`gelu(-inf)` is `nan` exactly as torch's is. GPT-2's tanh approximation is
the same method with a keyword, `t.gelu(approximate="tanh")`:
`0.5 * x * (1 + tanh(sqrt(2/pi) * (x + 0.044715 * x**3)))`, again in torch's
order. The keyword takes the string literal `"none"` (the default) or
`"tanh"`; the form is decided at compile time.

`sqrt`, `log2`, `log10`, `log1p`, `expm1`, `exp2`, `sin` and `cos` call the
same libm functions `math.sqrt`, `math.log2`, ... are bound to, so they too
agree with the scalar exactly. Their domain answers are IEEE's, with no fault
of their own: `sqrt(-1)`, `log2(-1)`, `log1p(-2)` and `sin(inf)` are `nan`,
`log2(0)` and `log1p(-1)` are `-inf`, `exp2(inf)` is `inf`; the numerical guard
judges the stored element as it does for `log`. `log1p` and `expm1` keep the
digits of a tiny argument that `log(1 + x)` and `exp(x) - 1` lose.

`tan`, `asin`, `acos`, `atan`, `sinh`, `cosh`, `floor`, `ceil` and `trunc` are
libm's functions of those names too (the C ones, so unlike scalar
`math.floor` / `math.ceil`, which answer an `int`, the tensor `floor()`,
`ceil()` and `trunc()` keep the float format: `floor(-2.5)` is `-3.0`).
`asin` and `acos` of an argument outside `[-1, 1]` and `tan(inf)` are `nan`,
`sinh` overflows to a signed infinity and `cosh` to `inf`, and `floor`, `ceil` and `trunc` leave a
`nan`, an infinity and a zero (sign included) as they are.

`rsqrt` is `1 / sqrt(x)` (a zero gives an infinity of its sign, a negative element `nan`),
`square` is `x * x`, `sign` is `-1`, `0` or `1` (a `nan` stays `nan`; a zero of
either sign is `0`), and `round` rounds **half to even** (`round(2.5)` is `2.0`,
`round(3.5)` is `4.0`), as numpy, torch and the scalar `round` do. `silu` is
`x / (1 + exp(-x))` (Llama's MLP gate) and `softplus` is `log1p(exp(x))`, which
returns `x` itself above 20 as torch's does. All six are float storage only.

Like `relu`, all of them join **automatic fusion** (below) as the tail of a
chain: `(x.matmul(w) + b).sigmoid()` is one loop, not three.

#### `softmax` — each lane normalised to sum to 1

```velo
p = v.softmax()                         # a rank-1 tensor: the whole vector
r = s.softmax(axis=1)                   # rank 2: along each row
c = s.softmax(axis=0)                   # rank 2: down each column
a = scores.softmax(axis=1, causal=True) # row i keeps columns j <= i + (C - R)
```

A new tensor of the receiver's shape and dtype, FLOAT dtypes only. The
arguments are keywords (`axis=` as in `sum` and `mean`; a rank-2 tensor must
name it, a rank-1 one has only axis 0). Each lane is computed as
`exp(x - max) / sum`: the maximum first, then the exponentials summed in
increasing position in one binary64, then each element divided by that sum
and rounded once at the store, so a large input does not overflow. A lane
holding `+inf`, a `nan`, or only `-inf` answers `nan` in every element, as
torch's softmax does; a single `-inf` element answers `0`.

`causal=` (a bool, rank 2 along `axis=1`) is the attention mask: row `i` of
an `[R, C]` score matrix keeps columns `j <= i + (C - R)`, and a masked
element is `0`. A square matrix keeps its lower triangle; a `[1, C]` row (one
new token against C cached keys) keeps every column. It needs `R <= C` (a
compile error for a static shape, a fault for a run-time one), and a
run-time `axis=` out of range faults too. `softmax` is not part of automatic
fusion: it reads a whole lane before it writes one element.

#### `layer_norm` / `rms_norm` — each row normalised, then scaled

```velo
y = x.layer_norm(g, b)              # torch's eps, 1e-5
y = x.layer_norm(g, b, eps=1e-12)   # BERT's
z = x.rms_norm(g)                   # eps: the format's machine epsilon
z = x.rms_norm(g, eps=1e-6)         # Llama's
```

Over the LAST axis of a rank-1 or rank-2 float tensor (each row of a
matrix), a new tensor of the receiver's type. `g` (the scale) and `b` (the
shift) are rank-1 tensors of the receiver's storage format and the last
axis's length: a compile error when both lengths are static, a fault when
one is not. `layer_norm` is torch's: `(x - mean) / sqrt(var + eps) * g + b`
with the biased variance (divided by the length); `rms_norm` is
`x / sqrt(mean(x * x) + eps) * g`. Each sum is one binary64 in increasing
position (the mean first, then the squared deviations from it), and each
element is rounded once at the store. `eps=` is a float keyword; left out,
it is torch's default (`1e-5` for `layer_norm`, the storage format's
machine epsilon for `rms_norm`). `layer_norm` of a row holding an `inf` or a
`nan`, and `rms_norm` of a row holding a `nan`, answer `nan` throughout; an
`inf` in an `rms_norm` row gives `nan` at that element and `0` elsewhere, as
torch's does. An empty row writes nothing. Neither is fused.

#### `take` — rows by id: the embedding lookup

```velo
x = word.take(ids) + position[0:len(ids)]   # ids: List[int], from a tokenizer
e = v.take([4, 1, -1])                       # a rank-1 tensor: its elements
```

A new tensor of the receiver's storage format (every format: a gather
copies each element byte for byte, so a `nan` with its payload, a `-0.0` or
an integer comes out as it went in). A rank-2 receiver gives the ROWS at the ids, `[len(ids),
d]`; a rank-1 one its elements, `[len(ids)]`; axis 0 of the result is a
run-time extent, so annotate it `Tensor[F32, [_, d]]`. An id counts from the
end when negative, as an element read does, and one outside `[-n, n)` faults
with the element read's "index out of range". `take` is numpy's name for the
axis-0 gather (torch says `index_select` / `embedding`); unlike numpy's
`take`, it never flattens.

#### `max` / `argmax` / `top_k` / `normalize` — ranking and the unit vector

`t.max()` is the largest element of a tensor of any rank and format, as
`float` for a float format and `int` for an integer one (exact at every
int64); `t.argmax()` is its row-major position, an `int` (`m.argmax()` of
an `[r, c]` matrix is `i * c + j`). Both use one order: a NaN ranks above
every number (so `max()` of a tensor holding a NaN is NaN and `argmax()`
the first NaN's position, as numpy and torch answer), and between equal
values the LOWER position wins. A tensor with no element faults:
"max() or argmax() of an empty tensor".

`v.top_k(k)` ranks a rank-1 tensor by the same order and answers the
positions of its `k` largest elements, largest first, as a `List[int]`:
ties go to the lower position, so the answer is one list (torch leaves the
order of ties unspecified). `k` may be 0 or the length; outside that it
faults. A mask (`top_k(k, mask=)`) waits for the boolean storage format.

`t.normalize()` divides each lane along the last axis of a rank-1 or
rank-2 float tensor by `max(sqrt(sum(x * x)), eps)`, torch's
`F.normalize` with p = 2: an all-zero row stays zero. `eps=` is a float
keyword, `1e-12` when left out.

#### `matmul_accel` — the same product, computed a different way

`a.matmul(b)` always gives you the answer above: `k = 0, 1, … K-1` in one
binary64, narrowed once. That is a promise, and it holds on every machine and
in every build — installing a numerical library on your box does not change
what your program prints.

Sometimes you would rather have the library. `a.matmul_accel(b)` is the same
operation asking for it:

```velo
m = a.matmul_accel(b)   # the same shape rules, the same errors, a different
                        # summation order — and possibly different low bits
```

Everything a type can see is identical: the same rank-2 requirement, the same
inner-dimension check, the same symbolic dimensions, the same result shape,
the same fault when the guard is armed. **The one thing that differs is the
accumulation order**, and only because a library matmul blocks and vectorises
the reduction — which is where the speed comes from. So:

- With no accelerated library compiled into your velo, `matmul_accel` **is**
  `matmul`, bit for bit. It simply offers the work to a delegate that isn't
  there.
- With one, the two may **disagree in the low bits**. Both answers are correct
  matrix products; neither is "the rounding error". If your values are exact
  in the storage format — small integers, say — they cannot disagree at all.
- The difference is bounded by the ordinary backward error of a length-`K` sum:
  velo's own gate holds it to `4 * K * eps` of the accumulated term magnitude,
  and measured against OpenBLAS it stays about eight times inside that.

**Write `matmul` unless you have a reason.** `matmul_accel` is for the case
where you know the reduction order is not part of what you are computing —
and it says so at the call site, where the next reader of your program can
see it, rather than in a build flag they will never think to check.

### Elementwise fusion — automatic, and there is nothing to write

A chain of elementwise operations compiles to **one loop**, so the
intermediates are never allocated and never written:

```velo
out = (a * b + c).relu()      # ONE pass over the elements, natively
```

`a * b` and `+ c` would each be a tensor; fused, neither exists. Measured at
`-O2` over a 1024x1024 `F32` chain run 30 times: **0.06 s and 137 MB peak, against
0.33 s and 383 MB** for the same chain written one statement at a time — 5.5x
faster and 2.8x less memory.

There is **no syntax for it**, by design. The compiler owns the transform; you
write the expression you mean. What decides whether a statement fuses:

- it is a **binding** whose value is a chain of `+ - * /` and `relu()`/`exp()`/
  `log()`/`sigmoid()`/`tanh()`/`erf()`/`gelu()`/`abs()`/`sqrt()`/`log2()`/`log10()`/
  `log1p()`/`expm1()`/`exp2()`/`sin()`/`cos()`/`tan()`/`asin()`/`acos()`/
  `atan()`/`sinh()`/`cosh()`/`floor()`/`ceil()`/`trunc()`/`rsqrt()`/`square()`/`sign()`/
  `round()`/`silu()`/`softplus()` over **named** tensors and
  **broadcast scalars** (`out = (a * b + c).relu()`, `w = w - lr * g`,
  `p = (x.matmul(w) + b).sigmoid()`), with at least one intermediate — a lone
  `a + b` is already
  one loop. A scalar operand must be a name or a literal too; a compound scalar
  expression (`t * (lr * 2.0)`) simply does not fuse;
- the operands are **contiguous** at run time (a transposed view is not);
- and the **numerical guard is disarmed**.

Anything else runs the ordinary one-kernel-per-operation form, which computes
the same values. That last condition is the interesting one, and it is a
semantics requirement rather than a caution: an armed guard is the only thing
that can OBSERVE an intermediate, so while it is armed the chain is not fused
and a program whose intermediate overflows — even one whose final value is
finite — faults exactly where it would have without the optimization.

**A zero divisor inside a fused chain still faults.** Division is the one
elementwise operator that can fail, and unlike the guard's intermediates it can
be checked inside the loop without changing what a program observes: there is
one error and one message, so interleaving only changes *which element* is
refused, and the fault is positioned at the statement either way.

**Both backends make the same choice.** The decision is one shared predicate;
natively it becomes a loop of emitted C, and on the VM a compiled recipe walked
once per element — different machinery, the same formula in the same order,
narrowed to the storage format exactly once. A chain one backend fused and the
other did not would be a silent rounding divergence, which is why the choice is
shared rather than merely similar.

### Numerical guards: trapping NaN and Inf at the store

A NaN that reaches a tensor is almost never where the bug is — it is where the
bug *became visible*, several operations later. `velo.core.set_trap_numeric_enabled`
arms a runtime mode that turns the first such value into a
[runtime fault](ref-02-diagnostics-error-warning-note.md#runtime-faults-pathlinecol-runtime-error) at the store that
produced it:

```velo
from velo.core import set_trap_numeric_enabled

task main() -> int:
    """..."""
    mut t = Tensor[F32, [3, 4]]()
    bad: float = float("nan")
    set_trap_numeric_enabled(True)
    t[0, 0] = bad          # velo: app.velo:8:6: runtime error: NaN stored into an Array element
    return 0
```

- **Disarmed by default, and process-wide.** `trap_numeric_enabled()` reads it
  back.
- **It applies to subsequent stores only.** Nothing is rescanned, so a value
  written while disarmed survives arming; **reads are never guarded**, because
  only a store can be positioned at the operation that produced the value.
- **Float formats only.** No integer format can hold a non-finite value, so an
  `Array[I32]` is untouched — not by an exclusion, but because the element
  accessor is chosen from the dtype's *class*, and an integer store never
  reaches the guarded one.
- **It tests the value being stored, before narrowing.** A finite value that
  *overflows* its format to Inf (`1e30` into an `F16`), or a nonzero that
  *underflows* to zero, is a question about the format's range rather than a
  broken value; both are recorded as follow-up work in
  `docs/ai-language-design.md` and are not this guard's business.
- **A fault ends the task**, as every fault does; there is nothing to catch.
  Both backends report the same position and the same error code
  (`VELO_ERROR_TRAP_NUMERIC`) — natively that code, with the position, is the
  whole report.

Disarmed, the cost is one relaxed flag read and one predictable branch on the
float element-store path: measured at `-O2` over 5.0 x 10^8 stores, **0.107 ns
per store** (~26 % of a loop that does nothing *but* store — the honest worst
case). In real kernels the cost AMORTIZES: a matmul performs one guarded store
per K inner-loop multiply-adds, so the per-store cost divides by K — measured
at 120x120x12, a guarded and a guard-free build are indistinguishable. Reads
and integer stores are untouched.

