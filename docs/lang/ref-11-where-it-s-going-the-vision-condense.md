<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
## Where it's going (the vision, condensed)

- **Surface:** Python indentation; `task` / `async task`, typed params, `struct`,
  `protocol` (structural, not classes), `Chan[T]`, `spawn … inside Domain()`,
  `with Domain() as …`, `select`/`case`/`timeout`, `time.sleep(50ms)`, f-strings.
- **Semantics:** strict data isolation, immutable-by-default with compile-time
  copy-on-write, static typing, **tasks replace state-holding objects**,
  thread-per-core. Compile-time task sizing (light vs heavy) solves the
  async-"coloring" problem — the compiler reads the AST to size each task.
- **Backend(s):** lower to flat C and/or a bytecode VM. *Velo's tasks are
  stackless coroutines = state machines*, so the metascript insight applies
  directly: state enum → coroutine resume points, event union → mailbox message,
  transitions → `run_fn` dispatch.
- **Meta-language:** a longer-term idea — grammar/token sets mutated on the fly
  via explicit `import .velo.lang.v.0.0.1`, with reduced (non-Turing-complete)
  language packages. **Deferred**; we build the fixed base grammar first (the
  design note itself says "start small with fixed meta languages written in C").

## The runtime already provides the lowering targets

This is why the language is a *surface* over Velo, not a new runtime:

| Language construct | Lowers onto |
|---|---|
| `task` / `async task` | a Velo task (`run_fn` coroutine) |
| `with Domain()` / `spawn … inside` | a **nursery** (structured concurrency) — see concurrent children below |
| `time.sleep(50ms)` | `velo_task_sleep_ms` (timer subsystem) |
| dataflow / `await` | **futures** (`velo_future_t`) |
| `Chan[T]` | the task pipeline / mailbox |
| the lexer | the **regex scanner** (`velo_regex_scanner_t`) |

A `Domain` has **no fixed limit** on concurrent children. The nursery tracks
its outstanding children in an array sized initially at
`VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP` (64) and doubled as needed, so that
constant
is a sizing hint — tune it so a typical Domain never reallocs — and not a
ceiling. A `spawn` fails only if that allocation fails, which FAULTS at the
`spawn` on both backends with the same message (gitea #361). That one is an
out-of-memory error — not a value a task can handle: the task dies with the
fault record.

It was a hard cap until 2026-08: spawning past it corrupted the heap, because
the core rejected the child cleanly but had no way to say so and both backends
carried on awaiting a result that could never arrive.

## Decided scope — Phase 1 (front-end only)

A vertical slice through the **front end** for a small fixed subset, no backend
yet. This nails the AST shape before committing to a lowering. Decisions taken
2026-06-30:

- **Front-end only:** lexer → recursive-descent parser → AST → AST dump.
- **AST designed toward lowering onto live Velo tasks** (the chosen first
  backend, built in a later phase).
- **Lexer reuses the regex scanner** (`velo_regex_scanner_compile` /
  `velo_regex_scan`), with indentation (INDENT/DEDENT/NEWLINE) layered on as a
  driver post-pass — matching `../items/velo.md`'s "regex engine is implemented /
  scanner manages the regex set."

### Phase 1 subset

Enough to parse a small but real program:

```
task compute_average(data: List[float]) -> float:
    "The arithmetic mean of a list of numbers."
    total: float = 0.0
    for val: float in data:
        total += val
    return total / len(data)
```

— `task` defs with typed params and a return type; typed `let` / assignment;
`return`; `for … in`; integer/float/string/duration literals; identifiers;
arithmetic and comparison expressions with precedence; calls; `struct` defs.

**A `for` loop's variable is immutable.** It is re-bound to the next element
every iteration, so reassigning it inside the body — `for i in range(n): i = …`,
or shadowing it with a `let` / nested loop / capture of the same name — is a
compile-time error. Read it freely (in the body or after the loop). A future
`for mut i in …` would opt into a mutable loop variable; not supported yet.

**Modules are docstringed too.** A file (module) must open with its own
string-literal docstring (before the first `task`/`struct`), parsed the same
Doxygen way into a module-level `velo_task_info_t`. A task **inherits** the
module's provenance tags — `@author` / `@license` / `@homepage` / `@deprecated`
— when it doesn't state its own (`@tag` / `@io` stay task-specific). A file
without a module docstring is a compile-time error.

**Imports (`from … import …`).** A program can pull declarations from other
files, Python-style:

```python
"""My app."""
from geometry import area_of_square, perimeter_of_square   # names, or `*`

task main() -> int:
    """..."""
    return area_of_square(5) + perimeter_of_square(5)
```

The module name is the **filename** (`geometry` → `geometry.velo`), resolved
against the ENTRY file's directory (the program's root; see **Packages** below
for subdirectories). The standard library is looked up first, so its names are
reserved. The loader (`include/velo/lang/loader.h`)
reads + parses every file on the import graph **once** (deduped by path; import
cycles terminate), enforces each file's module docstring, checks that every
named import exists in its module, and **merges** all modules' declarations into
one program — so a cross-module call resolves in a single function table and an
imported task still inherits *its own* module's provenance. A name defined by
two modules is an error. A program that imports another file lives in its own
subdirectory with the module(s) it pulls in — see `examples/imports/`
(`imports.velo` + `geometry.velo`) — so `examples/` itself stays single-file
standalones.

**The import list is a scope.** `from geometry import area_of_square` makes
exactly that name reachable — not the rest of `geometry`. A name the module
declares but you did not import is out of scope, and naming it is an error that
says so:

```
error: 'perimeter_of_square' is not imported (it is declared in another
module; name it in that module's `from … import`)
```

`from X import *` imports every name of `X`. Imports are **not transitive**: if
you import `A` and `A` imports `B`, you see `A`'s names, not `B`'s.

**A signature's own names resolve in the module that WROTE it, not the
importer's.** A fallible task's error half (`-> T ! A | B`) names its error
struct(s) the same way a struct field or a sum's variants do — by identifier,
resolved where the signature was declared — so `from m import f` need only
import `f` itself; `f`'s error struct(s), like any other type its signature
mentions, are that module's business, not the importer's (gitea #151).
Importing `f` alone and calling it never requires importing `A`/`B` by name,
and merely importing an unrelated name from `m` never requires importing the
error structs of some *other*, uncalled fallible task in the same module
either — merging pulls in every declaration (see below), but each one's own
names still resolve in its own module's scope.

**An import is a SCOPE, not a dependency statement, and the emitted C says so
too** (gitea #166, DEC-LOAD-1). Merging keeps every imported module's
declarations, which is what makes the scope rules above computable — but the C
backend is handed only the declarations your program can actually **reach**,
and `velo --link-libs` / `velo --include-flags` answer from that same set. So
importing a module for one task does not compile the rest of it, and does not
put its libraries on your link line: `examples/http_hello.velo`, which imports
`http` (itself `from tls import …`) but is plaintext end to end, emits zero
`tls` references and needs no `-lssl -lcrypto`, while `examples/tls_echo.velo`
still gets both. Reachability follows calls, `spawn` targets, types (an error
struct on a `! E` union included), `match`/`defer` bodies, protocol
implementations, sum variants, `@derive`d methods, generic instantiations,
`const`s and dotted members alike. What it does *not* narrow is the CHECK: an
unreached declaration with a type error is still an error, exactly as before.
Your own file is never pruned — only imported modules are. See
`docs/loader-pruning-design.md`.

Per-module name mangling means two modules may declare the same name without
colliding — each gets its own C symbol (`velo_user_math___M___floor`), and the
rule is simply that **no module may see two declarations of one name**: a name
you both declare and import, or import from two modules, is an error that names
both sides. A module's own declarations always resolve to its own — importing a
module for one function no longer collides with a task of yours that happens to
share a name with one of its helpers.

**Dotted access (`import X` → `X.name`).** Instead of pulling names into your
flat scope, bind the module as a **qualifier**:

```python
"""My app."""
import math

task main() -> int:
    """..."""
    return int(math.sqrt(16.0)) + int(math.pi)   # reached as math.NAME
```

`import math` binds *no* flat name — `math`'s declarations are reached only as
`math.member`, never as a bare `sqrt`. So a program can `import math` and still
declare its own `sqrt`, `floor`, or `e` without a clash: a module's names never
crowd yours. This is what lets `math.e` be lowercase — exactly as Python writes
it: a bare `e` would collide with ordinary velo (a match capture `case e:`), but `math.e`
reached through the dot never does. A local variable of the module's name shadows
the qualifier in its own scope; a top-level declaration sharing the module's name
is an error (rename the declaration). `from X import …` and `import X` may both
appear in one file.

Dotted access reaches **every** kind of declaration a module exports: its
**functions and consts** (`math.sqrt(x)`, `math.pi`), its **structs** (a
constructor `shapes.Point(3, 4)` and a type annotation `p: shapes.Point`), its
**enums** (a type `d: shapes.Dir` and a member `shapes.Dir.NORTH` — a double
dot), and its **protocols and sum types** (`d: shapes.Drawable`, `s:
shapes.Shape`). A dotted enum member and a dotted struct pattern both work in a
`match` (`case shapes.Dir.NORTH:` and `case shapes.Square(x):`), and a module
function is a first-class **value**, not only a callee — `apply(math.sqrt, x)`
passes it. Every dotted form resolves off the *declaration*, so the emitted C
symbol carries the module (`velo_user_math___M___sqrt`) and lowers exactly as a
bare name would.

**Aliasing.** `import X as Y` binds the module under a different local
qualifier (`import geometry as geo`, then `geo.Point(3, 4)`); `from X import y
as z` renames an imported name into your flat scope (`from geometry import
Point as GPoint`), which lets a module's `Point` coexist with your own. An
alias is only a *local spelling* — the generated C symbol keeps the real name,
so `import geometry as geo` and `from geometry import scale` produce the same
symbol. Two imports may not bind one local name to two different modules, and an
alias may not shadow another declaration.

**Packages (a directory is a package).** A subdirectory of the program's root
is a PACKAGE: `gpu/cuda.velo` is the module `gpu.cuda`, and packages nest
(`a/b/c.velo` is `a.b.c`). There is no marker file. The forms bind as in
Python:

| Form | Binds | Reached as |
|---|---|---|
| `import gpu.cuda` | the whole path | `gpu.cuda.launch()`, `gpu.cuda.CudaError` |
| `import gpu.cuda as cuda` | `cuda` | `cuda.launch()` |
| `from gpu import cuda` | `cuda` (a module of the package) | `cuda.launch()` |
| `from gpu.cuda import launch` | `launch` | `launch()` |

A dotted path works wherever a module qualifier does: a type
(`ctx: gpu.cuda.Context`), a constructor, an enum member
(`shapes.geo.Color.RED`), a `match` pattern (`case shapes.geo.Circle(r):`).
Every module path is ABSOLUTE, from the root: inside `gpu/kernels.velo` a
sibling is `import gpu.util` or `from gpu import util`; a bare `util` names
the root's `util.velo`. Errors: `import gpu` (a package declares nothing; the
message lists its modules), `from gpu import launch` (no such module),
`gpu.velo` beside `gpu/`, a user `gpu/mine.velo` under the standard `gpu`
package (its name is reserved), and a local `gpu` beside a use of
`gpu.cuda.x` (write `import gpu.cuda as cuda`). C names join a path with
`___P___`; an `--emit-lib` header spells it `<stem>_gpu_cuda_Device`. The
queries take the path too (`velo --outline gpu.cuda`). Design and rulings:
docs/packages-design.md.

**A renamed module.** The standard `cuda` module is now `gpu.cuda` (write
`from gpu import cuda`). Until 0.2.0, `import cuda` and `from cuda import …`
still resolve to it and warn at each import, so a `--warnings-as-errors`
build fails until it migrates.

**Private declarations (`_name`).** A top-level declaration (task, struct,
const, enum, protocol, or sum type) whose name starts with an underscore is
module-private: its own module reaches it as always, but no other can —
`from X import _helper` is an error, `X._helper` is an error, and `from X import
*` never brings it in. It is how a module keeps a genuine internal helper (see
`math`'s `_floor`/`_ceil`, wrapped by the public `floor`/`ceil`). A private task
also gets internal linkage (`static`) in the generated C.

**Private fields (`_field`).** A struct field whose name starts with an
underscore is private to the module declaring the struct, under the same
rule. Another module cannot read it (`b._x`), write it (`b._x = 1`), call
it (`b._f(1)`) or bind it in a struct pattern (`case Box(a, x, _)`; a `_` in
its place is fine), nor name it through `@field` (so an
`@for f in @fields(T)` walk over a foreign struct with a private field is
refused). It cannot name it in a keyword constructor
(`Box(a=1, _x=2)`) or build the struct positionally (`Box(1)`), because a
positional constructor writes every field in order. It can still call the
struct's methods, build it by keyword without naming a private field (the
field takes its default), and use what `@derive` gives it (`str`, `==`,
`json.encode`/`decode`). A generic reading a field through its type
parameter is judged in the generic's own module, at the instantiation. The
standard library's modules reach one another's private fields (sim builds
an `os.Session`; DEC-PRIV-2 (a), ruled 2026-12-11), and only fields:
a top-level `_name` stays private to its own module. A user module never
reaches a standard module's private field, whatever it is named: a module
is the standard library's only when it was loaded from the embedded source
under its `<name>` path, which no `.velo` file has.
Privacy is about naming the field, not hiding its value: `==` and a
derived `str` still compare and show it. It is how a module keeps an
invariant no caller can break: `path.Path`'s
`_raw` is always normalized, because only `path.make` builds one.

**Package-internal modules (`_mod`).** A module whose own name starts with an
underscore (`vpk/_impl.velo`, the module `vpk._impl`) belongs to its package:
any module under `vpk` (`vpk.a`, `vpk.sub.c`) imports it in any form, and its
non-`_` names are ordinary names to them, but an import from outside the
package (`import vpk._impl`, `from vpk import _impl`, `from vpk._impl import
f`) is a load error naming the package. A package directory whose name
starts with an underscore is internal the same way (`vpk/_impl/x.velo`, the
module `vpk._impl.x`, is imported under `vpk` only). A package exposes such
a module's work through its public modules' own tasks (there is no
re-export). A top-level
`_mod` belongs to the top level, so every module of the program may import
it; the `velo --test` runner reaches an internal module as it reaches a
`_name`.

### Numbers: the `int` and `float` rules

`int` is a signed 64-bit integer and `float` an IEEE-754 double. Each rule
below is one shared helper that both backends call (`include/velo/lang/int_ops.h`,
`float_ops.h`), so the VM and native code give the same answer. Each rule is
also pinned by a test with a fixed expected value, not only by a check that
the two backends agree (gitea #548).

- **Integer arithmetic wraps.** `+`, `-`, `*`, unary `-`, `**` and `<<`
  wrap two's-complement on overflow, silently: `9223372036854775807 + 1` is
  `-9223372036854775808`, `2 ** 64` is `0`, `3 ** 41` is
  `-420491770248316829`, and `abs(-9223372036854775807 - 1)` is the same
  INT64_MIN (it has no positive twin). Python has unbounded ints and
  never wraps; Velo's `int` is a fixed int64 (DEC-548-1). The generated C
  needs no `-fwrapv` (gitea #789: runtime `+ - *` and negation go through
  defined wrap helpers) and the VM computes in unsigned arithmetic, so the
  wrap is defined behaviour on both sides, not undefined C.
- **Augmented assignment: twelve operators.** `+=`, `-=`, `*=`, `/=`, `//=`,
  `%=` and `**=` (gitea #565), and the bitwise `|=`, `&=`, `^=`, `<<=` and
  `>>=` (gitea #1087). `t op= e` applies the plain binary operator
  `op` to the target and `e` and stores the result back, so every number
  rule of the plain operator holds unchanged: `/=` yields a float, `//=`
  and `%=` round toward negative infinity and fault on a zero divisor
  (*"division by zero"*, *"modulo by zero"*), the bitwise five
  take ints only, `**=` faults on a negative int exponent, `*=` and `<<=`
  wrap like `*` and `<<`, `>>=` shifts arithmetically, and a shift count
  outside [0, 63] faults (*"shift amount out of range [0, 63]"*). On a
  `@flags` enum local, `f |= E.B` (and `&=`, `^=`) is `f = f | E.B`. The two
  rules below (the read order and the declared target's type) are the same
  for all twelve.
- **Compound assignment reads the target first.** `t += e` and `t -= e`
  read the target's CURRENT value, then evaluate `e`, then store the sum
  back into the target, as in Python. This matters when `e` changes the
  target itself: with `xs = [5]` and a task `f(xs)` that stores 100 into
  `xs[0]` and returns 1, `xs[0] += f(xs)` leaves `6` (the old 5 plus 1),
  never 101. It holds for every target: a local, a struct field (also
  `xs[i].f` and `a.b.f`), a `List`, `Dict` or `Array` element. The target's
  receiver and index are evaluated once, before `e`, and the store goes to
  that same place: `o.inner.v += f(o)` writes the `inner` that `o` held
  before `f` replaced it. A list index is resolved again against the list
  that `e` left: `xs[-1] += grow(xs)` writes the new last element, and if
  `e` shrank the list the store faults with *"list index out of range"*.
  Before gitea #787 native code read field, list and dict targets AFTER
  `e`.
- **Compound assignment on a declared target keeps its type.** The sum
  `t + e` must fit an annotated local, a struct field or a `List` / `Dict` /
  `Array` element: a float sum into an `int` or `bool` target, or the `int`
  sum into a `bool` target, is a compile error with the message the plain
  store `t = t + e` gets (*"cannot assign float to 'x' of type int"*, gitea
  #788). An inferred local is different, as it is for the plain form: `mut x
  = 1; x += 0.5` makes `x` a float `1.5`, exactly as `x = x + 0.5` does
  (gitea #810, #774); `mut b = True; b += 1` makes `b` the int `2`.
- **Shifts.** A shift count must be in `[0, 63]`. Any other count, constant
  or computed, is a runtime FAULT, *"shift amount out of range [0, 63]"*,
  where Python accepts any non-negative count. `<<` drops the bits shifted
  out (`1 << 63` is INT64_MIN). `>>` is an arithmetic, floored shift, as in
  Python: `-8 >> 1` is `-4`, `-7 >> 1` is `-4`, `-1 >> 63` is `-1`.
- **Unary `+`.** `+x` is the identity on an int or float; `+True` is the int
  `1`, as `-True` is `-1`. A non-number operand is a type error; there is no
  `__pos__`.
- **Division.** `/` always returns a `float` (`7 / 2` is `3.5`). `//` and
  `%` on ints round toward negative infinity, as in Python: `-7 // 2` is
  `-4`, `-7 % 2` is `1`, and `%` takes the sign of the divisor. `//` on
  floats is `floor(a / b)`. `%` on a float (or a float and an int) is
  Python's float modulo, the result taking the divisor's sign (`-7.5 % 2`
  is `0.5`). A zero divisor is a runtime FAULT for `/`, `//` and `%`
  on ints and floats alike: *"division by zero"*, or *"modulo by zero"* for
  `%`. A float division by `0.0` does not return an infinity. A constant
  zero divisor (`1 // 0`) faults the same way at run time.
- **`round(x, nd)`** rounds a float to `nd` decimal digits and is a float,
  half to even on the exact binary value as Python does (`round(2.675, 2)`
  is `2.67`, `round(2.5, 0)` is `2.0`); a negative `nd` rounds to tens,
  hundreds ... (on the exact value, as Python does). `x` must be a float (the one-argument
  `round(x)` of an int is the int); a non-finite `x` is returned as is.
- **`divmod(a, b)`** is the tuple `(a // b, a % b)`: Python's floor rule, so
  `divmod(-7, 2)` is `(-4, 1)` and `divmod(-7.5, 2)` is `(-4.0, 0.5)` (printed `[-4, 0.5]`); a zero
  divisor faults ("division by zero", at the prelude's line). Each operand is
  an ordinary call argument, evaluated once, in order, whatever its shape; an
  int beside a float makes both floats. It is a call of the prelude's
  `_divmod`.
- **`**`.** `int ** int` with a negative exponent is a runtime FAULT
  (*"negative exponent needs a float base (e.g. 2.0 ** -1)"*). A float power
  follows C's `pow`: `0.0 ** -1.0` is `inf` and `(-8.0) ** 0.5` is `nan`.
- **Float to int.** `int(x)` truncates toward zero. `round(x)` rounds half
  to even (`round(2.5)` is `2`). Either one FAULTS, *"float does not fit an
  int (nan, inf or out of range)"*, when no int64 holds the result: `nan`,
  `inf`, `-inf`, or |x| >= 2^63 (`int(float(9223372036854775807))` faults,
  because that float is exactly 2^63). `math.floor` and `math.ceil` go
  through `int()` and fault the same way (DEC-548-2). `round` of an int
  returns the int unchanged. A CONSTANT argument (a float literal, or `-`
  one) is decided at compile time: `int(1e19)` or `round(-1e19)` is a
  compile error with the same wording, wherever it is written (gitea #614).
- **`min` / `max`.** All arguments must have the same type (a mixed
  `min(1, 2.5)` is a compile error). An all-int call compares the ints
  exactly: `max(2**53, 2**53 + 1)` is `2**53 + 1` (gitea #583; before 0.1.2
  both backends compared through double and returned `2**53`). A tie
  returns the earlier argument. One `List[T]` argument takes its least
  (greatest) element instead, the first of equal ones: T must order (a
  number, str, char, bytes, a tuple of those, a struct with
  `__lt__(self, o: <itself>) -> bool`, or a list of those). `key=f` compares
  `f(x)` instead, calling `f` once per element, and `default=d` is the
  result for an empty list, which otherwise faults (*"min() iterable argument
  is empty"*). As in every velo call, the keyword arguments are evaluated in
  the parameter order (`key=` before `default=`), not in the order written as
  Python does. These run the prelude's private helpers (see
  [the prelude](#the-standard-library)).
- **`sum(it)` / `sum(it, start)` / `sum(it, start=s)`.** Adds the elements
  of a `List[int]`, `List[float]`, `Set[int]` or `range` to `start` (`0`, or
  `0.0` for a float list, when absent), left to right. The result is a
  `float` when the elements or the start are, else an `int`: an int start
  widens into a float list, and a float start over int elements converts each
  element (`sum([1, 2], 0.5)` is `3.5`, as in Python). An int sum wraps as
  `+` does. A float sum is **compensated** (Neumaier's improved Kahan summation,
  the algorithm CPython 3.12+ runs for float elements; 3.14 also applies it to int elements over a float start): `sum([1e16, 1.0, -1e16])` is `1.0`, where
  the plain loop `acc = acc + x` answers `0.0`, so it does not equal the loop
  in general. A non-finite error term is dropped, so an overflowing or
  infinite run keeps the plain sum's `inf` / `nan`. Both backends run one
  shared fold, so the answer agrees to the bit. It is not exact (`math.fsum`
  is; velo has none) and, unlike Python, an int start over a float list is
  widened first, so the first element's rounding error is kept too, and an
  empty float list answers a `float` (Python answers the int start). A `str`
  element is refused (use `"".join(xs)`), and so is any element but int or
  float, a `bool` among them (a `bool` is not an int here). `start` is the
  second argument, or the keyword `start=` (Python 3.8+); it must be an int or
  a float. Another iterable goes through a comprehension, `sum([v * v for v in
  xs])`; bound to a name first, it also lowers natively. A `range`'s int sum
  is computed in closed form, the wrapping loop's own answer (a range of more
  than 2^63 - 1 elements, which no loop could finish, sums its first 2^63 - 1,
  as `len` counts them); with a float start it folds element by element. A
  local or task named `sum` keeps its own meaning.
- **Comparing an int with a float converts the int to a float.** `==`,
  `<`, the other comparisons and `in` over a `List[float]` all work this
  way, so an int above 2^53 is rounded first: `9007199254740993 ==
  9007199254740992.0` is `True`, where Python compares exactly and answers
  `False`. This is a known difference from Python, kept for 0.1.2
  (DEC-548-3). If you need an exact comparison, compare two ints.

### `const` — a module's named constant

```python
const LIMIT: int = 100
const RATIO: float = 2.5
const LABEL: str = "velo"
const FLOOR: int = -7
```

A **module-level** named value. Only module-level: an ordinary binding is
already immutable unless you write `mut`, so a local `const` would say nothing
new. What it adds is the ability for a module to **export** a value —
`from limits import LIMIT` — which nothing else could do, and which is why
`math`'s `pi` had to be a compiler builtin.

A const cannot share its name with a task or a struct of its module, or of a
module it imports by name (`from m import f`): the name would mean the const
at a read and the other at a call. An enum of its name is allowed; the const
is what a bare read means.

The type is **required**: a const is part of a module's surface, and its type
should be readable without evaluating its initializer. The value is a **constant
expression** — scalar literals, references to other consts, the unary/binary
operators over them, and a **type-conversion builtin** (`float`/`int`/`str`/
`bool`) applied to constants:

```python
const N: int = 2 + 3 * 4
const int_min: int = -9223372036854775807 - 1   # no decimal literal spells it
const inf: float = float("inf")                 # nor is there a literal for this — see math.inf/nan
```

**Aggregate consts.** A list / set / dict / tuple **literal whose elements
are themselves constant expressions** is constant too — the natural home for
a module's tables:

```python
const KEYWORDS: Set[str] = {
    "task", "async", "struct",
    "const",
}
const OPS: Dict[str, str] = {"->": "ARROW", "<=": "LE"}
```

Each **use** folds to the literal, so it constructs a fresh value exactly as
writing the literal there would — bind it to a local outside a hot loop
rather than referencing it per iteration. Because a use is a fresh value,
**mutating through the const's name is a type error** (`KEYWORDS.add(x)`,
`XS[0] = 9`, and the module-qualified `mod.KEYWORDS.add(x)` alike — the
write could only touch a throwaway copy); copy it into a `mut` local to get
a mutable value. Passing a const to a `mut` parameter is the one inert-write
avenue left open: it behaves exactly like passing the literal itself (the
callee mutates its own fresh copy), which is pre-existing literal semantics,
not a const rule.

"Constant" is enforced: an ordinary call, a comprehension, or any other node
whose value is not known at compile time is a type error (`require_const_expr`).
What the front end does with the value is **fold** it — a reference is replaced
by a CLONE of the value's subtree, which the ordinary emitters then lower. There
is no separate constant-folding evaluator: `int_min` reaches the backend as the
expression `-9223372036854775807 - 1`, not as a pre-computed number. That is
also what lets it exist at all — its magnitude, `9223372036854775808`, is one
past `INT64_MAX` and has no valid integer literal, but the expression that
computes `INT64_MIN` does, with no intermediate overflow.

Because a reference *is* that subtree by the time anything downstream looks, a
const appears in no generated symbol: the C backend emits `(100 + (-7))`, not a
lookup. A pure literal or arithmetic const also costs nothing at runtime; a
conversion-based one (`float("inf")`) folds to its conversion — the value no
literal can spell is worth a `strtod` — and, being a runtime conversion, it can
*fault* per use where a literal cannot (`float("abc")` type-checks, then raises
at every use site; there is no compile-time evaluator to catch it earlier).
Either way both backends cannot disagree about what a const means — there is one
implementation, in the checker.

A const obeys the ordinary import scope: one you did not import is not in reach,
and saying so is an error that names the fix rather than reading as a typo.

A const holds **no function**: a task name (or a list of them) is not a
compile-time constant, so `const f: (int) -> int = double` is refused; bind
the task to a local instead. A const's name is a user name like any other, so
a const named like a builtin shadows it: `const len: int = 3` makes `len(s)`
the error *'len' is not a function*, exactly as a local `len = 3` would (a
local of the name, nearer, shadows the const in turn).

One place a const may **not** go is a `match` pattern. A bare name there
captures rather than compares, so `case LIMIT:` would bind a fresh local and
match anything — it reads as a comparison and is not one. That is rejected;
compare in a guard instead: `case v if v == LIMIT:`.

### The standard library

Some module names resolve to no file at all. A **standard-library** module's
source is embedded in the binary, so it imports the same way from any
directory, with no install step and no search path:

```python
from math import sin, atan2

task main() -> int:
    """..."""
    return int(atan2(1.0, 1.0) * 100.0)
```

**The prelude.** One standard module needs no import: **`prelude`**
(`src/velo/lang/stdlib/prelude.velo`) holds the builtins written in velo, and
every module sees its public names as if it began with
`from prelude import ...`:

- `enumerate(xs, start=0)` pairs each element of a `List[T]` with its index;
- `reversed(xs)` gives a `List[T]`'s elements last first;
- `iter(xs)`, an iterator over a `List[T]`: the generic struct
  `ListIter[T]`, which `next(it)` advances (below);
- the `error struct TaskFault` that `await h ! TaskFault` yields (beside
  `Domain(isolate=True)` above).

`enumerate` and `reversed` are generators: lazy under a direct `for`, a
`List` when bound. Some builtins are prelude code too, run through a private
prelude helper (so they are not `prelude.` names): `any(xs)` / `all(xs)` over
a `List[bool]` (whether some element is `True`, whether none is `False`;
`False` / `True` for the empty list), `zip(a, b)` and `zip(a, b, c)`, which
pair (triple) up the elements of two or three lists, up to the shortest one,
as a generator of tuples, and `min` / `max` over one list (with `key=` and
`default=`, see `min` / `max` above):

```python
for i, name in enumerate(names, start=1):
    print(i, name)
for name, score in zip(names, scores):
    print(name, score)
best: str = max(names, key=lambda n: len(n), default="")
```

`next(it)` is a builtin over the `ListIter` of `iter(xs)`: it returns the
next element as `T ! StopIteration`, and past the last one the ambient error
struct `StopIteration { text, code }` (text `""`, code 0), which an
exhausted iterator keeps returning; an element appended to the list before
the end is seen, as in Python. `next` advances the iterator, so Python's
`it = iter(xs)` is written **`mut it = iter(xs)`**. Handle the error as any
other: `match` it, or pass it on with `!` in a task declared
`-> T ! StopIteration`. There is no two-argument `next(it, default)` yet, and
`iter()` of a str, a dict or a set is refused (loop over it with `for`); a
generator call passed to `iter` is its `List`, collected first:

```python
mut it = iter(words)
while True:
    match next(it):
        case StopIteration(_, _):
            break
        case w:
            print(w)
```

There is no `map` or `filter`: a comprehension says both, and binds a list
(`squares: List[int] = [x * x for x in xs]`,
`evens: List[int] = [x for x in xs if x % 2 == 0]`, and
`any(flags)` over `flags: List[bool] = [x > 9 for x in xs]`). Its targets
may be a tuple (`[f"{k}={v}" for k, v in d.items()]`). A list or set
comprehension may take several `for` clauses, each with its own `if`
(`[v for row in grid for v in row if v > 0]`): they nest left to right as
Python's do, and every element is computed in that order; a dict
comprehension takes one. A filter, or an iterable after the first, may not
read a name a later `for` binds (Python reads the later binding). The
annotated element type reaches every `for` of a comprehension
(`o: List[int | None] = [x for x in xs for y in ys]`; the C backend
declines that one for now). A generator
expression is accepted as the sole argument of a builtin consumer that takes
every element (`sum(x * x for x in xs)`, `min`, `max`, `set`,
`", ".join(...)`), where it is that list comprehension; `any`/`all`/`next` of
one, which Python stops early, is refused (pass a list or write a loop), and
so is one whose name resolves to anything but the builtin (a user task,
local or import of the name, or a struct's `join`), which may stop early too.
A comprehension over a generator (a call of a `yields` task or method, also
inside `enumerate`/`zip`, or a struct whose `__iter__` yields:
`[x * 2 for x in gen(3)]`) collects the generator's List first. One whose
element or filter calls a task (a stdlib module's too), a method, a function
value or a builtin with effects (`print`, `write`, a mutator such as
`append`), or whose generator takes a `mut` argument, is refused, since
Python would run those between the generator's steps: write a `for` loop,
which pulls lazily, or bind the List first. Not caught: a dunder an operator
or `str()` runs, and a faulting element, which faults after every step
rather than at its own.

A module's OWN binding of the name wins, silently, as a Python program's does
over a builtin: a declaration, a named or `*` import, an `as` alias, or a dotted
import's qualifier. The prelude's version stays reachable as
`prelude.enumerate` after `import prelude`. A program compiles only the
prelude declarations it can reach: those it names, those an operator or
builtin it spells is rewritten onto (below), and what those name; a program
that reaches none compiles without the prelude, and one with a `@derive`, a
`@macro` or a `Mock[P]` (code made while checking) takes all of it. The
prelude is plain generic velo, so both backends lower it and a program's C
carries only what it calls; it never declares a name the checker treats as a
builtin (`len`, `min`, `zip`, ...). A fault inside a prelude body names the
statement that calls it, in the nearest frame that is not the prelude's
(corollary 8 of the position rule). Some
operators are prelude code too: `a < b` on two lists is `_list_cmp(a, b) < 0`,
a call of the prelude's private `_list_cmp`, which the checker reaches from any
module under a spelling no program can write, so a module's own `_list_cmp`
neither shadows nor collides with it; `any`, `all`, `zip` and `min` / `max`
over a list are rewritten onto private helpers the same way.

The **`velo`** module is the runtime's own vocabulary as velo types — names the
engine already has and a program needs to say. Today that is `TaskPriority`
(the eight signed-ladder bands, `CRITICAL` .. `DEFERRED`), the scheduler
bands [`@priority`](ref-07-the-meta-layer-compile-time.md#priority-which-scheduler-band-a-task-runs-in)
declares, plus the DEFERRED gate pair `set_deferred_enabled(on)` /
`deferred_enabled()` (the conditions gate over the lowest band, flipped
from the program — see `examples/deferred_gate.velo`) and the numerical-guard
pair `set_trap_numeric_enabled(on)` / `trap_numeric_enabled()`
([above](ref-05-arrayt-dense-numeric-storage-unboxed.md#numerical-guards-trapping-nan-and-inf-at-the-store)), and
`version()` — the runtime's own version string, `"MAJOR.MINOR.PATCH"`, which
lives in a C macro and is therefore the one fact about the runtime a velo
program cannot work out for itself. It is bare and has no setter (a build's
version is a constant), and it is what the shell's `version` command — now
written in velo — prints. `TaskPriority`'s
members carry the engine's own band values, and a test pins them against both
the C enum and `@priority`'s accepted names so the three spellings cannot drift.
What belongs there is a name the *engine* owns; anything a program could define
for itself belongs in the program.

**`logging`** is Python's logging (gitea #1452, `docs/logging-design.md`) on
the runtime's C log module, the same lines on both backends:

```python
import logging

task main() -> None:
    """..."""
    logging.basic_config(level=logging.INFO,
                         format="%(levelname)s %(name)s: %(message)s")
    log = logging.get_logger("app")
    n = 3
    log.info(f"loaded {n} rows")       # INFO app: loaded 3 rows
    if log.is_enabled_for(logging.DEBUG):
        log.debug(f"rows {[n, n * n]}")
    logging.warning("disk almost full")
```

The levels are Python's `int` constants (`DEBUG` 10 .. `CRITICAL` 50; any
int is a level, printed `Level 15`); `debug info warning error critical` and
`log(level, msg)` log on the root logger or a `Logger` from `get_logger(name)`.
Until `basic_config` runs, records use Python's defaults: WARNING and above,
on stderr, as `%(levelname)s:%(name)s:%(message)s`. `basic_config` takes
keyword arguments only: `level`, `format` (the `%(key)s` holes `asctime
levelname levelno name message`, with an optional `-` and width, and `%%`),
`datefmt` (a `strftime` pattern for `asctime`, C89's conversions and `%%`;
the pattern alone, with no milliseconds, as Python's), `filename` (append, or
truncate with `filemode="w"`) and `force`; the first call configures and a
later one does nothing unless `force=True`. An unknown key, a bad format,
datefmt or filemode, or a file that cannot be opened faults in `basic_config`
(at `<logging>`, with the reason). `log.set_level(level)` gives a `Logger` a
level of its own, keyed by its exact name with no hierarchy (`app.db` does
not inherit from `app`): its records clear that level, else the root's.
`log.level()` is that own level, `NOTSET` when it has none; the root is the
logger named `"root"` (`get_logger()` or `get_logger("")`), whose level
`basic_config` sets. On Windows `%Z` is the zone's full name in the ANSI code
page. The message is an f-string built before the call, as Python builds one;
guard a costly one with `is_enabled_for`. Python's `%`-arguments are refused (they would box), and so
is `exception()` (an error is a value: log what the `match` arm bound).

A record is one line written in one stdio call and flushed, so records from
many tasks on many cores never tear; it never parks, and it goes to the
process's stderr or the file, not to a task's `stderr()` slot. The channel is
the program's own: the runtime's `--log-level`, `--log-file` and `VELO_LOG_*`
leave it alone, and each `velo` run starts from the defaults.

**`subprocess`** runs external commands (POSIX and Windows, both backends):

```python
import subprocess

task main() -> int ! IoError:
    """..."""
    c = subprocess.run(["sort"], "pear\napple\n") !
    print(subprocess.ok(c), c.stdout, c.stderr)
    match c.status:
        case subprocess.Exited(code):
            print("exit code", code)
        case subprocess.Signaled(signal):
            print("killed by signal", signal)
    match subprocess.call(["sleep", "5"], run_timeout=1s) !:
        case subprocess.TimedOut():
            print("stopped after a second")
        case other:
            print("ended on its own")
    return 0
```

| Task | What it does |
|---|---|
| `run(args, input="", run_timeout=None, max_output=64 MiB) -> Completed ! IoError` | Runs to the end, feeds `input`, captures `stdout` and `stderr`; `status` is how it ended. All three streams are served at once, so a command that fills a pipe cannot deadlock. A stream past `max_output` bytes (0 is no cap) is closed, the command sees a broken pipe, and `run` fails with IoError 1413 (`fs.ErrorKind.TOO_LARGE`) once it has ended. |
| `ok(c) -> bool` | True when a `Completed` command exited with code 0. |
| `call(args, run_timeout=None) -> Exit ! IoError` | Runs on this process's own streams; how it ended. |
| `start(args) -> Process ! IoError` | Starts and returns; `p.stdin`, `p.stdout` and `p.stderr` are `Socket`s for `sock_read` and `sock_write`. |
| `wait(p) -> Exit ! IoError` | Parks until the command ends; how it ended. Call it once: it consumes the reply. |
| `run_timeout=` | On `run` and `call`, in milliseconds (a duration literal reads best), or None, the default, for none; 0 or a negative one faults: a command still running then is stopped as a dropped Process is (SIGTERM, then SIGKILL after a grace; its job on Windows), its end is awaited, and its status is `TimedOut()`, with what `run` captured until then. |

To read `p.stdout` and `p.stderr` at once, lend each to a task inside a
`with Domain() as d` block (`spawn drain(p.stdout) inside d`), then `wait(p)`
after it: ref-16's "A Socket FIELD is LENT" has the rules.

`args[0]` is searched on `PATH`, and there is no shell: on POSIX every argument
reaches the program as it is. On Windows a command is one string, quoted by the
MSVCRT rules, which a program with its own parser (`cmd.exe`) reads its own way;
`CreateProcess` searches the program's directory and the current one too and
adds only `.exe`; a `.bat` or `.cmd`, trailing dots and spaces ignored, is refused, because `cmd.exe` would run its
arguments as commands. `Completed.status`, and what `call` and `wait`
answer, is an `Exit`, a sum of `Exited(code)`, `Signaled(signal)` (POSIX: the
signal that ended the command) and `TimedOut()` (`run_timeout` ran out). On
Windows a console program ended by Ctrl-C
(STATUS_CONTROL_C_EXIT) is 130 (`Exited(130)`), and any other code, an NTSTATUS
included, is the code itself. Nothing blocks a scheduler: every wait is a
`Socket` park, so a task waits like any other and a `Chan` result is an ordinary
child that `send`s the status. `p.stdin` is non-blocking, so a write that may
fill the pipe needs `sock_write`'s `timeout=`, which parks.

An `IoError` carries `VELO_ERROR_SUBPROCESS_NOT_FOUND` (1901), `_START` (1900,
the module's other start failures, an empty list and a NUL in an argument
among them), `_LOST` (1902, the launcher went away, so the outcome is unknown),
`_NO_LAUNCHER` (1903, a host embedding velo started none: see below),
`_NO_STREAM` (1904, the task's stream has no descriptor a command could inherit,
such as a host's memory stream) or
`VELO_ERROR_FILE_DENIED`, when the program may not be executed or the caller runs
under `--file-root` or `VELO_FILE_ROOT`: a sandboxed program may start nothing,
since a child would walk out of it. `start` cannot see a
missing program; `wait` reports it.

`run` never returns a capture that lost bytes. A stream read that fails, or a
write to the command's stdin that fails while the command still reads it, is an
`IoError` with the socket's code (1502 read, 1505 the stdin write's one-day
limit, 1507 write) once the command has ended; the failed stream is closed, so
a command still writing to it sees that. A command that closes its stdin early
is not a failure: `run` gives its status as usual.

**A `Process` owns its command.** When the task holding it ends, is cancelled,
or the program exits, however it exits, the command is stopped: SIGTERM, then
SIGKILL two seconds later (on Windows at once, status 1). A stop reaches what the
command started, such as the `sleep` of `sh -c 'sleep 300 & wait'`. On Linux that
is the tree the stop finds, followed through `/proc`, so a process that had left
it, by a double fork or because its parent exited, stays; on other POSIX systems
only the command itself stops; on Windows a job object takes everything. What a
command leaves running when it exits on its own is not stopped. A `run` under a
Domain deadline stops its command the same way.
On Windows that guarantee is checked before the command runs: a child that
cannot be put in a job object, or whose stop cannot be armed, is never
started, and the failure is `_START` (1900), from `wait`, `call` or `run`.

On POSIX a program that binds `subprocess` gets a small launcher process, forked
before the schedulers start, and a program that does not starts nothing
(`velo/launcher.h`). So a command's environment is the one the program
started with; its working directory is the caller's at the start. A C host, or a
module running in one, gets no launcher it did not ask for: a late fork would copy
everything the host has grown. It calls `velo_launcher_request()` and
`velo_launcher_boot()` before it has threads, or a start fails with `_NO_LAUNCHER`.

**A command inherits the task's streams.** `call` gives the command the task's
current stdin, stdout and stderr: the process's by default, or a file or pipe set
with `set_stdout` and its kin, `2>&1` included. Bytes go straight to the file or
pipe, so a full pipe stops the command and not a scheduler, and a command writing
to a pipe whose reader left dies of SIGPIPE, as in a shell.

**`term`** is the terminal (gitea #267, `docs/tui-design.md`), for a CLI that
wants colour or a progress line and for a full-screen program:

```python
import term

task main() -> int:
    """..."""
    ok = term.style(term.green(), mods=term.Modifier.BOLD)
    print(term.paint("ready", ok))        # plain text off a terminal
    for i in range(101):
        term.status(term.progress_bar(i, 100, 30))
    term.status_done()
    return 0
```

Every question is asked of the running task's stdio slot, so a `print`
redirected to a file or a pipe is not on a terminal. `is_tty(slot)` (a
`term.Slot`: `STDIN`, `STDOUT`, `STDERR`);
`color_level()` is a `term.ColorLevel`, `NONE`, `BASIC` (16), `INDEXED` (256)
or `TRUECOLOR` (`NO_COLOR` set is none, `FORCE_COLOR` sets a level even off a
terminal, `TERM=dumb` is none); `size()`. A colour is the sum `term.Color`
(`Default()`, `Indexed(n)`, `Rgb(r, g, b)`; the sixteen named ones are tasks,
`term.red()`, and `indexed(n)`, `rgb(r, g, b)` clamp) and `Style` holds a foreground, a background and a `term.Modifier`, a `@flags`
enum (`Modifier.BOLD | Modifier.UNDERLINE`); `paint` downsamples to what
stdout shows, `paint_at` to a level given. `put(s)` writes and flushes;
`status(line)` redraws the current line on a terminal and prints nothing
elsewhere.

`enter(modes)` takes a `term.Mode`, a `@flags` enum (`RAW`, `ALT_SCREEN`,
`HIDE_CURSOR`, `MOUSE`, `PASTE`, `FOCUS`, and `FULL_SCREEN` for the first
three), and returns False, changing nothing, when a mode cannot be entered;
`leave()` undoes them. A mode is undone however the process ends: a
return, a fault, a stop, a second signal, the stop deadline's hard exit. In raw
mode Ctrl-C, Ctrl-Z and Ctrl-\ are keys, not signals.

Keys arrive on a channel: `spawn term.events(ch) inside g` sends `Key(code,
mods)`, `Resize`, `Paste`, `Mouse`, `Focus` and, at the end, `Closed`, all of
the sum `term.Event`; `term.stop_events()` ends it. A key's code is the sum
`term.KeyCode`: `Char(c)` (a `char`), `Special(key)` (a `term.SpecialKey`,
`UP` ... `ESC`) or `FKey(n)`, matched as `case term.Key(term.Char('q'), mods):`,
and its `mods` a `term.KeyModifier` (`SHIFT`, `ALT`, `CTRL`); a mouse report's
kind is a `term.MouseKind`, its button a `term.MouseButton` (`NONE` for a move
or a scroll) and `Closed`'s reason a `term.CloseReason`. An enum goes into an f-string as
`int(v)`. A thread of the runtime reads the terminal, so the reader parks
and no scheduler blocks. The module binds `velo/term.h` by `@extern`, so it needs libffi on the VM. `examples/term_progress.velo` is the simple
case.

**`tui`** is the full-screen part over `term` (`docs/tui-design.md`),
immediate mode: each frame the program draws its whole UI into a `Buffer`, and
`tui.draw_screen` writes only the cells that changed since the last frame.

```python
import term
import tui

task show(mut scr: tui.Screen, n: int) -> None:
    """One frame."""
    mut f = scr.frame()                          # a blank Buffer the screen's size
    w = f.put_str(0, 0, f"count {n}", term.style(term.green()))
    f.fill(tui.Rect(0, 1, 10, 1), "-", tui.plain())
    tui.draw_screen(scr, f)                      # the diff, written
```

`terminal_screen()` writes to stdout at its colour level; `test_screen(w, h,
level)` keeps the bytes (`take()`) and the last frame (`lines()`) in memory,
for goldens. `Buffer.put_str` clips to the row, puts a wide character in
two cells and a combining mark in the cell before (`put` writes one symbol,
`cell(x, y)` reads one back); `width_of(cp)` and
`text_width(s)` are the display widths (Unicode 16.0.0). `diff(prev, next,
level)` and `redraw(next, level)` are the renderer, and `apply(buffer, bytes)`
reads its bytes back onto a buffer.

On top of the buffer, `tui` has layout, widgets and the pieces of an app loop.
`split(area, direction, constraints, spacing)` cuts a `Rect` into one `Rect`
per constraint (`Length(n)`, `Percentage(p)`, `Ratio(num, den)`, `Min(n)`,
`Max(n)`, `Fill(weight)`, the `Constraint` sum) along
`tui.Direction.HORIZONTAL` or `VERTICAL`; `layout(...)` adds margins. A widget is any struct with
`def render(self, area: tui.Rect, mut buf: tui.Buffer) -> None` (the
`tui.Widget` protocol), so a mixed list is a `List[tui.Widget]` or the
program's own sum dispatched by `match`. The first set: `block` (borders, a
title), `paragraph` (alignment, wrapping, scrolling), `list_view` and `table`
(a selection kept in view), `gauge`, `tabs`, `scrollbar`, and `input`, one
line of editable text whose `handle(key)` edits it. Each is built by a task of
the same name whose parameters after the first have defaults, so
`tui.block("Tasks", kind=tui.BorderKind.ROUNDED)` names only what differs; a
block's sides are a `tui.Border` (`@flags`: `TOP | BOTTOM`, `ALL`) and text is
placed by a `tui.Align`.

```python
import term
import tui

task draw(selected: int, mut buf: tui.Buffer) -> None:
    """A titled list over a status line."""
    rows = tui.split(buf.area(), tui.Direction.VERTICAL, [tui.Fill(1), tui.Length(1)])
    b = tui.block("Files")
    b.render(rows[0], buf)
    tui.list_view(["a.txt", "b.txt"], selected).render(b.inner(rows[0]), buf)
    tui.paragraph("q quits", align=tui.Align.RIGHT).render(rows[1], buf)
```

The loop itself is the program's: `tui.open_terminal()` enters raw mode, the
alternate screen and the hidden cursor and returns a `Terminal` (`frame()`,
`handle(ev)` for a resize); `tui.draw(t, f)` writes a frame and
`tui.close_terminal(t)` leaves the modes; `tui.ticker(ch, ms)` sends
`term.Tick` onto the channel `term.events` fills; `tui.test_terminal(w, h)` is
the same over a test screen. A program's own background results ride its own
sum (`type AppEvent = TermEvent | Done`, `TermEvent` holding a `term.Event`),
and a forwarder task moves the terminal's events onto that channel.
`examples/tui_top.velo` is a small `top` over the program's own schedulers and
tasks, written that way.

**`sys.has_library(spec)`** asks whether a library can be opened right now —
`spec` is what an `@extern`'s `lib=` takes (an alias such as `"m"`, `"sqlite3"`
or `"cuda"`, or a path). A program that binds an OPTIONAL library calls it
first, because a library that does not open is a runtime error at the first
call into it, and that error cannot be caught. `cuda.is_available()` starts
with exactly this probe, which is how `examples/cuda_hello.velo` exits 77 on a
box with no NVIDIA driver (gitea #748).

The **`gpu.cuda`** module (`from gpu import cuda`; the old name `cuda` warns
until 0.2.0) runs CUDA C kernels on an NVIDIA GPU (gitea #426,
`docs/cuda-design.md`): the LOW-LEVEL, explicit binding of the CUDA driver API
and NVRTC, the `sqlite3` model — `lib="cuda"` / `lib="nvrtc"`, which velo never
links (`velo --link-libs` prints `-lcuda -L<toolkit lib64> -lnvrtc`). It adds no
language surface and no device-tagged Tensor, and nothing moves to the GPU
implicitly. A kernel is CUDA C SOURCE in the program, compiled at run time:

```python
from gpu import cuda
from gpu.cuda import CudaError

task run(a: Array[F32], b: Array[F32]) -> int ! CudaError:
    """..."""
    dev = cuda.open_device(0) !
    defer:
        cuda.close_device(dev)
    k = cuda.compile(dev, SOURCE, "add") !    # NVRTC; a bad source fails
    defer:                                    # with NVRTC's log in .message
        cuda.unload(k)
    da = cuda.upload(a) !                     # host Array[F32] -> device
    defer:
        cuda.free_buffer(da)
    ...
    mut args = cuda.args()
    args.buffer(da)                           # .buffer / .i32 / .f32, in order
    cuda.launch(k, grid, block, args) !       # both answer None ! CudaError
    cuda.download(dc, c) !                    # waits for the launch
    ...
```

`cuda.is_available()` answers False — and a program should skip — with no driver,
no GPU, no toolkit, or under wine. Device memory is outside every velo bound:
free what you allocate, on the error paths too (`defer`). The `void **`
argument array `cuLaunchKernel` takes is built by a small C helper in velo's
runtime (`velo/cuda_args.h`), not by a boundary type. A failure is
`CudaError(code, source, message)`: `source` is `CudaSource.DRIVER` when
`code` is a CUresult and `CudaSource.NVRTC` when it is an nvrtcResult (a
kernel that does not compile).

`cuda.compile` builds MACHINE CODE (a cubin) for the device's real
architecture `sm_XY` (`Device.arch` is its virtual-architecture spelling,
`compute_XY`), not PTX, so the driver loads the kernel without a JIT. A CUDA
toolkit NEWER than the driver therefore works within one CUDA major version
(toolkit 13.5 with a 13.3 driver), where the newer toolkit's PTX would fail to
load with `CUDA_ERROR_UNSUPPORTED_PTX_VERSION` (222). The toolkit must know the
GPU: for a device newer than the toolkit's NVRTC, `compile` fails with
`NVRTC_ERROR_INVALID_OPTION`; install a toolkit that supports the device.

The standard library is written **in velo** (`src/velo/lang/stdlib/*.velo`) and
reaches C through [`@extern`](ref-09-id-object-identity.md#extern--foreign-c-functions-and-coroutines) or
through `@native` rows of velo's own builtin registry — it is the language's
bridge to the platform, not a privileged compiler builtin. `math` binds C's
`math.h` with `@native` rows: the VM calls the libm function through the row
(no libffi, so it runs on a build without it), while the C backend emits a
direct `sin(...)` and `velo --link-libs` names `-lm`. Neither boxes, and an
unused binding emits no code at all.

**Only a standard module may declare `@native`.** A registry row is the
standard library's private C: the module's velo code is what checks the
handle, the session or the bound the row is handed, so a declaration in a user
module (the entry or any file it imports, whatever the file is named) is a
compile error on both backends, `'@native' task 'f' binds the standard
library's builtin 'sim.world_discard': only a standard module may declare
'@native'`. Call the module instead (`import sim`). A standard module may bind
another's row (`http` and `sys` bind `os` rows). No row is declarable by a
user; `@extern` is the user's bridge to C.

A standard module goes through the ordinary import path — the same parser, the
same docstring rule, the same "does this module declare that name?" check. Since
it has no file, the loader names it by a synthetic `<math>` path
(`<math>:5:12: error: …`). Note this holds for diagnostics raised *while
loading*; a later type error is still attributed to the entry file, as it is for
any imported module today.

`pi` and `e` are part of the module — `math.pi`, or `from math import pi` — but
they are the one thing in it that is NOT bridged, and cannot be: C spells them
`M_PI`/`M_E`, which are **macros** with no symbol for `@extern` to bind (and are
not even ISO C — a strict `-std=c11` build does not define them). So `math`
writes them out as [`const`](#const--a-modules-named-constant) declarations, in
the same digits C uses, parsing to the same double bit for bit.

They were compiler builtins until `const` existed, because a module could export
a `task`/`struct`/`protocol`/`enum`/`type` and nothing else — there was nowhere
to put a value. That is what `const` was for.

**They are lowercase, exactly as Python writes `math.pi` / `math.e`.** Dotted
access is what makes that safe: `math.e` is namespaced, so it collides with
nothing and need not shout. Reached flat, `from math import e` still binds a bare
`e` into your scope — the most common identifier there is (a `case e:` capture is
ordinary velo) — but a local shadows it cleanly, and the dotted `math.e` is the
idiomatic spelling.

Not every binding is a rename. C's `floor` answers a `double` where velo's
answers an `int`, so `math` binds the C function under a module-private,
underscore-prefixed name and exports a velo task that converts:

```python
@native[module="math", name="floor"]
task _floor(x: float) -> float

task floor(x: float) -> int:
    """The greatest integer not above x: floor(-2.5) is -3."""
    return int(_floor(x))
```

This is what makes the standard library velo *code* over the bridge rather than
a table of renames.

`_floor` is **module-private** (the leading underscore): `from math import
floor` brings `floor` and nothing else, `from math import *` never brings
`_floor` in, and `from math import _floor` is an *error*. It exists only to be
wrapped. The underscore is a fence, not merely a signal.

Per-module mangling (backlog §26) is what makes this safe: a program that
`import math`s can still define its own `task hypot`, because `math`'s names are
mangled by module and reached only through the dot — they never occupy your flat
scope. Only a `from math import …` pulls a name flat, and then only the ones you
name (and never a `_private` one).

**Standard module names are reserved.** The standard library is consulted before
the filesystem, so a `math.velo` sitting beside your program does **not** shadow
`math`. This is the opposite of Python's rule, and deliberately: it trades the
ability to replace a standard module for the guarantee that `from math import
sin` means the same thing in every program.

Not every standard module reaches C. `random` is a seedable, reproducible
generator (SplitMix64) written **entirely in velo**, over the language's own
64-bit two's-complement arithmetic — which wraps on overflow, so `+`/`*`/`^`/
`<<` carry the exact bit patterns the algorithm needs (the generated C
wraps through defined helpers). It crosses no bridge, so it needs no libffi and behaves
identically on `-DVELO_EXTERN=OFF`. Reproducibility is not a nicety here: it is
what lets the parity suite pin the *value* a seed produces, so the VM and the C
backend are proven to replay the same sequence.

```python
from random import seeded

task main() -> int:
    """..."""
    mut r = seeded(42)
    return r.randint(1, 6)   # a uniform die roll; r.next() / r.random() too
```

The generator's state is a `struct Random` and the draws are methods that mutate
it (`def next(mut self)`, `self.state = …`, so the generator is a `mut`
binding) — the object model, not a hidden global, so two generators never
share a sequence. It is **not** a cryptographic generator — a CSPRNG needs
OS entropy and is a separate, `@extern` module.

**A weighted draw: `choices(r, xs, weights=ws, k=1)`** (`from random import
choices`) returns a `List` of `k` elements of `xs` drawn WITH replacement,
element `i` with probability `ws[i] / sum(ws)`: Python's `random.choices`,
taking the generator as its first argument, with `weights` required (not
optional as in Python). `weights` is a `List[int]` or a `List[float]` as long
as `xs` (any other element type is refused at compile
time, naming the rule); each draw takes one `r.random()` and bisects the
cumulative weights, so a seed replays the same picks on both backends. A
length mismatch, an empty `xs` or a weight sum that is not positive and
finite faults with the message `random.choices: <why>`; `k <= 0` draws
nothing. One element
is `choices(r, xs, weights=ws)[0]`. It is a generic task rather than a
method only because a method cannot have type parameters yet; a later
`r.choices(xs, weights=ws)` would be the same task under the method
spelling, so code written against this one keeps working.

The one place signed and unsigned 64-bit integers differ is the right shift
(velo's `>>` sign-extends where the algorithm wants a zero-fill) and ordering (a
high-bit-set value reads as negative). Both live in a sibling module, **`bits`**:
`ushr` (logical shift), `ult`/`ule`/`ugt`/`uge` (unsigned compare), and `rotl`
(rotate) — pure velo, built on the fact that under two's complement everything
*but* those two operations already carries the unsigned bit pattern. `random`
`from bits import ushr`s them, which is the first case of one standard module
reaching for another, and it lowers natively across the boundary like any other
import. What `bits` deliberately omits — a full 64×64→128 `mulhi` and unsigned
division — velo cannot express without a wider integer; those wait for a
compiler intrinsic and the algorithm that needs them (xoshiro and PCG-32 do
not).

```python
from bits import ushr, rotl

task main() -> int:
    """..."""
    return ushr(-1, 60)   # 0xF — a logical shift; `-1 >> 60` would stay -1
```

Two more pure-velo modules work over `bytes`: **`hashlib`** (`sha1(data) ->
bytes`, the 20-byte digest, and `sha1_hex(data) -> str`, Python's
`hexdigest()`) and **`base64`** (`b64encode(data: bytes) -> str` and
`b64decode(text: str) -> bytes ! Base64Error`, RFC 4648's standard alphabet
with `=` padding). They exist because the WebSocket handshake needs both
(gitea #206) and OpenSSL is an *optional* dependency of velo, so neither may
come from it; written in velo, they run on every configuration and the FIPS
180 / RFC 4648 vectors are parity-pinned on both backends. `b64decode` is
STRICT: a length that is not a multiple of 4, a character outside the
alphabet (whitespace and line breaks included) or a misplaced `=` fails
`Base64Error(msg, pos)`: `msg` names the rule broken, `pos` the byte offset
of the offending character (or of the incomplete final group). SHA-1 is
broken for collision resistance — it is here because a protocol names it, not
as a general integrity or password hash. For those, `hashlib` also has
BLAKE2b (`blake2b(data, *, digest_size=64, key=, salt=, person=)`),
`sha256` and `sha512`, their `_hex` twins and a streaming `Hasher`: these
are not pure velo but rows over the vendored libsodium, present in every
configuration too ([sodium.md](sodium.md#hashing)).

```python
from hashlib import sha1, sha1_hex
from base64 import b64encode, b64decode, Base64Error

task main() -> int:
    """..."""
    print(sha1_hex(b"abc"))            # a9993e364706816aba3e25717850c26c9cd0d89d
    key: str = b64encode(sha1(b"x"))   # 28 characters, '=' padded
    match b64decode(key):
        case Base64Error(msg, pos):
            return -1                  # not valid base64: msg at pos
        case raw:
            return len(raw)            # 20
```

The **`html`** module builds a page as a value and renders it, so a newcomer's
first web service writes no template string and markup that came from a user
can never reach the page unescaped. `element(tag)` makes an `Element`, and so
do the common tags by name (`div()`, `p()`, `a()`, `h1()`..`h6()`, `table()`,
`tr()`, `td()`, `ul()`, `li()`, `form()`, `input()`, `img()`, ...; `main_()`
and `select_()`, since `main` is the entry task and `select` a keyword). Its
methods `attr(name, value)`, `cls(v)`, `id(v)`, `flag(name)` (a boolean
attribute: `<input disabled>`), `raw_attr(name, value)`, `text(s)`,
`add(child)` and `extend(children)` change it and return it, so they chain. A
child is any `Html` (`type Html = Element | Text | Raw`): an element, `text(s)`
or `raw(s)`. `render(n) -> str` writes it minified, as pieces joined once
(memory linear in the page); `document(title, body, *, lang) -> str` writes a
whole page (doctype, `<html lang>`, `<meta charset="utf-8">`, the viewport
meta, the title, `body` in `<body>`):

- a text child escapes `& < >`, and an attribute value (always double-quoted)
  `& < > " '`;
- a tag or attribute name is validated, never escaped: a tag name must be
  `[A-Za-z][A-Za-z0-9-:]*` and an attribute name
  `[A-Za-z_:][A-Za-z0-9_.:-]*` (`data-user_id` is one), and anything else
  FAULTS ("html: invalid attribute name 'on click'"), at `element()` /
  `attr()` and again at `render` for an `Element` built directly;
- `href`, `src`, `action`, `formaction` and `xlink:href` FAULT on a
  `javascript:`, `vbscript:` or `data:` (but `data:image/`) URL, read as a
  browser reads it (any case, with whitespace and control bytes dropped);
  `raw_attr` is the opt-in, escaping only `"`;
- an attribute whose value the browser runs as code or markup, an `on*` event
  handler, `srcdoc` or `style` (in any case), FAULTS in `attr()` and `flag()`,
  and at `render` for an `Attr` built directly ("html: attribute 'onclick'
  holds code: set it with raw_attr"): escaping cannot make user data safe
  there. `raw_attr(name, value)` is the one opt-in, for a value the
  programmer wrote;
- an attribute that LOADS code or rebases the page's URLs FAULTS in `attr()`
  and at `render`, whatever its scheme, since an `https:` script runs as
  well as any: `script` `src`/`href`/`xlink:href`, `embed`/`iframe`/`frame`
  `src`, `base` `href`, `object` `data`/`codebase`, and the SVG animation
  attributes (`values to from by href attributeName` of `animate`, `set`,
  `animateMotion`); so does a `meta` `content` beside an `http-equiv` on
  the same element, in either order (a refresh redirects). `raw_attr`
  again: `html.meta().attr("http-equiv", "refresh").raw_attr("content",
  "0; url=/next")`. A stylesheet `link` `href` and a viewport `meta`
  `content` are ordinary attributes (the link's `href` gets the URL-scheme
  check);
- a void element (`br`, `img`, `input`, `meta`, ...) has no end tag, and a
  child added to one FAULTS;
- `script` and `style` text is code, written verbatim, and FAULTS if it holds
  `</script` (`</style`), the sequence that ends it, or, in a script, `<!--`,
  which a browser reads as a comment that keeps the element open;
- `raw(s)` is written verbatim: the one way markup gets in, and the one call
  a review searches for.

```python
import html

task page(comment: str) -> str:
    """..."""
    mut body = html.div().cls("box")
    body.add(html.h1().text("Tervetuloa"))
    body.add(html.p().text(comment))                 # escaped, always
    body.add(html.a().attr("href", "/about").text("About"))
    return html.document("Welcome", body, lang="fi")
```

`html.parse(text, *, max_depth=256, allow_code=False) -> List[Html] !
HtmlError` reads markup back into the same tree: a fragment's top-level
nodes, character references decoded (every numeric one; the named `amp lt gt
quot apos nbsp copy reg hellip mdash ndash laquo raquo`), comments, doctypes
and the `html`/`head`/`body` tags dropped, names lowercased, newlines
normalized. It is a strict subset of HTML5: where a browser builds the tree
the markup spells, `parse` builds the same one (the end tags `p li dt dd tr
td th option` and table sections may leave out, and the `tbody` a `tr` in a
`table` implies, included); where a browser would restructure the markup,
it refuses. Anything else is an `HtmlError { msg, pos }` (`pos` the byte
offset), never a fault: a stray or mismatched end tag, an unclosed element,
a start tag that would close an element further out (`<p><span>a<div>`), a
table part outside its table or anything a browser moves out of one,
`<a>` in `<a>`, anything but `option optgroup hr` in a `select`, a
formatting end tag reaching a left-out `p` (`<b><p>x</b>`), a `&name;`
outside the table, a NUL byte, a comment a browser ends
early (`<!-->`, `--!>`), nesting past `max_depth`, `svg`/`math`, frames and
the raw-text elements it does not read (`xmp noembed noframes noscript
plaintext`), and the input's CODE: `script style iframe object embed base
meta link`, an `on*`/`style`/`srcdoc` attribute, an attribute that loads
code, an unsafe URL. `allow_code=True` keeps that code, attributes as
`raw_attr` with their values as written, and it renders as it came. **A
parsed tree is not sanitized**: `allow_code=False` refuses the code it
knows, and is no allow-list. `parse` then `render` is equivalent markup, not
byte-identical (docs/html-design.md section 4).

```python
import html

task top_h1(page: str) -> str ! html.HtmlError:
    """The text of the first top-level `h1`, or ""."""
    nodes: List[html.Html] = html.parse(page)!
    for n in nodes:
        match n:
            case html.Element(tag, attrs, kids):
                if tag == "h1" and len(kids) > 0:
                    match kids[0]:
                        case html.Text(v):
                            return v
                        case _:
                            pass
            case _:
                pass
    return ""
```

`@template` (module `htmltemplate`) writes a page as markup and still
checks it at compile time: the literal is parsed by the same `html.parse`,
each `{}` hole takes a `str` escaped for where it sits and each `{node}`
hole an `Html` child, and the result is the builder chain you would write
by hand, one `Element`. A hole where escaping cannot make data safe is a
compile error: in a `script` or `style` body, an `on*`, `style` or
`srcdoc` value, an attribute that loads code (`script src`, `base href`,
...), a tag or attribute name, a comment, or part of an unquoted value.
`{{` and `}}` are literal braces; the caller imports `html` too.

```velo
import html
from htmltemplate import template

task card(title: str, body: str) -> html.Element:
    """One card; `title` and `body` are escaped."""
    return @template("""
      <section class="card {}">
        <h2>{}</h2>
      </section>""", "news", title)
```

`http.response_html(status, body)` serves such a page (`text/html;
charset=utf-8`); `examples/html_page.velo` is a first web service: one page
rendered from typed structs, a JSON route over the same structs, a log line
per request.

The **`xml`** module reads an XML 1.0 document (with Namespaces 1.0, in
UTF-8) into a tree and queries it (gitea #297; docs/xml-design.md). The
tree is the static sum `xml.Xml = Element | Text | Comment | Pi`: an
`Element` holds its `name` as written (`gesmes:Envelope`), the namespace
URI `ns` it resolves to ("" for none), its `attrs` (`Attr(name, ns,
value)`, in document order, the `xmlns` declarations included) and its
`children`; a `Text(v, cdata)` is character data (`cdata` when it came
from a CDATA section); `Comment(v)` and `Pi(target, data)` are kept as
nodes. `xml.parse(text, *, max_depth=256, comments=True,
ignore_space=False) -> Element ! XmlError` returns the root element:
references decoded, line ends normalized to LF, attribute whitespace
normalized, every run of character data kept, whitespace included
(`ignore_space=True` drops whitespace-only runs; `comments=False` drops
comments). What lies outside the root is dropped.

`XmlError(msg, pos, line, col)` is the refusal: `pos` a 0-based byte
offset, `line` and `col` 1-based (`col` in bytes). It answers a document
that is not well-formed or not namespace well-formed, an undeclared
prefix, a duplicate attribute (by expanded name too), an entity other than
the five predefined ones, a character reference to a character XML
forbids, invalid UTF-8, a control character, an encoding other than UTF-8
(a UTF-8 BOM is skipped), nesting deeper than `max_depth`, and a token (a
name, a value, a stretch of text between markup) over 16 MiB. **There is
no DTD processing**: a doctype with only a name and an external id is
skipped unread, and one with an internal subset is refused, so no entity
is ever fetched (XXE) or expanded (billion laughs).

The queries are methods of `Element`: `elements()`, `find(name) ->
Element | None`, `find_all(name)`, `attribute(name) -> str | None` and
`text_content()` (all the text below, CDATA included). A query NAME is a
local name, matched in any namespace; `{uri}name` matches only in
namespace `uri`, and `{}name` only in no namespace (ElementTree's Clark
notation). A local-name `attribute` skips the namespace declarations:
`xmlns:p` is read as `{http://www.w3.org/2000/xmlns/}p`.

```python
import xml

task rates(text: str) -> List[str] ! xml.XmlError:
    """The currencies of an ECB daily feed."""
    root: xml.Element = xml.parse(text)!
    mut out: List[str] = []
    match root.find("Cube"):
        case None:
            return out
        case cube:
            for day in cube.find_all("Cube"):
                for c in day.find_all("Cube"):
                    match c.attribute("currency"):
                        case None:
                            pass
                        case cur:
                            out.append(cur)
    return out
```

The path accessors read a typed value or fail naming where, as `json`'s
do: `xml.get(e, path) -> Element`, `xml.get_all(e, path) ->
List[Element]`, `xml.get_str`, `xml.get_int`, `xml.get_float` and
`xml.get_bool`, each `! XmlPathError(msg, path)`. A path is child steps
separated by `/`: a local name (any namespace), `{uri}name`, `{}name` or
`*`, each taking its first match or, with a **0-based** `[i]` (json's
meaning, not XPath's 1-based), its i-th; a last step `@name` reads an
attribute, any other path the element's `text_content`, and `""` is the
element itself. `get_all` answers every match of its last step.
`get_int` and `get_float` read the text as `int(s)` and `float(s)` do,
`get_bool` as XML Schema does (`true`/`1`, `false`/`0`); errors read "no
element Cube at Cube/Cube[2]", "no attribute rate at Cube/@rate",
"expected float, got 'n/a' at Cube/Cube/Cube[4]/@rate". A malformed path
(an empty step, an unclosed `[`, a prefixed name such as `g:name` or a
`{uri}*`, which no step could match, an attribute step that is not
last) FAULTS: it is a programmer error, not the document's.

```python
import xml

task rates(root: xml.Element) -> Dict[str, float] ! xml.XmlPathError:
    """The newest day's rates of an ECB feed, by currency."""
    mut out: Dict[str, float] = {}
    for c in xml.get_all(root, "Cube/Cube[0]/Cube")!:
        cur: str = xml.get_str(c, "@currency")!
        rate: float = xml.get_float(c, "@rate")!
        out[cur] = rate
    return out
```

The writer is a fluent builder (`html`'s shape) and `render`.
`xml.element(name, *, ns="")`, `xml.text(s)`, `xml.cdata(s)`,
`xml.comment(s)` and `xml.pi(target, data)` make nodes; an `Element`'s
`attr(name, value)`, `declare(prefix, uri)`, `text(s)`, `add(node)` and
`extend(nodes)` change it and return it, so they chain. A namespaced
attribute takes its namespace in Clark notation before its prefixed name,
`attr("{http://www.w3.org/1999/xlink}xl:href", "#a")` (a method takes no
`ns=` keyword); `xml:lang` needs none. `xml.render(e, *, indent=0,
declaration=False, max_depth=256) -> str` writes the document: text
escapes `& < >` and a CR, an attribute value `& < "` and tab, LF, CR (as
character references), so every text and attribute value reads back as
it was; a CDATA text is a CDATA section (a `]]>` in it splits the
section); a character XML cannot carry, or a byte that is not valid UTF-8,
is written as U+FFFD (a CR in a comment or processing instruction reads
back as LF: neither can escape one). Render declares a prefix (or the
default namespace) on an element only when no declaration in scope binds
it to that element's or attribute's namespace, so `declare` is needed only
to put a declaration where the document should have it. `indent=n` lays
out element content on lines `n` spaces deeper and leaves mixed content and
`xml:space="preserve"` (with all below them) as they are. Whatever no
well-formed document can hold FAULTS, in the builder or, for a node built
as a struct literal, in `render`: an invalid name, `--` in a comment or a
trailing `-`, `?>` in a processing instruction or a target `xml`, a
duplicate attribute, an unprefixed attribute with a namespace, a prefix
bound to two namespaces on one element. `render(xml.parse(x))` gives `x`
normalized, and parsing a render gives the tree back.
`examples/xml_feed.velo` writes an Atom feed.

```python
import xml

const ATOM: str = "http://www.w3.org/2005/Atom"

task feed(titles: List[str]) -> str:
    """An Atom feed with one entry per title."""
    mut f: xml.Element = xml.element("feed", ns=ATOM).attr("xml:lang", "en")
    for t in titles:
        f.add(xml.element("entry", ns=ATOM)
              .add(xml.element("title", ns=ATOM).text(t)))
    return xml.render(f, indent=2)
```

The pull reader gives the same tokenizer's events one at a time (`parse`
is this reader read to the end into a tree). `xml.reader(text, *,
max_depth=256)` reads a whole text; `xml.feed_reader(*, max_depth=256,
max_token=16777216)` reads chunks as they come. `r.next() -> xml.Event !
XmlError` answers `StartElement(name, ns, attrs, empty)` (an
`EndElement(name, ns)` follows every start, an empty element's too),
`Text`, `Comment` and `Pi` (the tree's own structs), `EndOfInput` once the
document has ended, and, from a `feed_reader` only, `NeedInput` when what
was fed ends inside a token: `r.feed(chunk)` the next chunk (a chunk may
end anywhere, inside a UTF-8 character too) or `r.finish()` after the last
one, and call `next` again. Comments and processing instructions outside
the root element are events too; whitespace there is not. The reader
refuses exactly the documents `parse` refuses, at the same offset, line
and column when a document has one problem (with several, a
`feed_reader`, which checks UTF-8 and characters chunk by chunk, may
report an earlier one); an `XmlError` is final (`next` answers it again). `max_token`
bounds what one token may buffer, a whole start tag counting as one, so a
huge value is an `XmlError`, not an unbounded buffer. `feed` FAULTS on a
reader over a whole text and after `finish`.

```python
import xml

task count_items(f: File) -> int ! xml.XmlError:
    """The <item> elements of the document `f` holds, read 64 KiB at a
    time."""
    mut r: xml.XmlReader = xml.feed_reader()
    mut n: int = 0
    while True:
        match r.next()!:
            case xml.NeedInput():
                chunk: str = read(f, 65536)
                if len(chunk) == 0:
                    r.finish()
                else:
                    r.feed(chunk)
            case xml.StartElement(name, _, _, _):
                if name == "item":
                    n += 1
            case xml.EndOfInput():
                return n
            case _:
                pass
```

The streaming writer writes a document to a `File` as it is described,
for one too large to build as a tree. `xml.writer(f, *, indent=0,
declaration=False, max_depth=256) -> XmlWriter` (the File stays the
caller's to close); `w.start(name)` opens an element inside the open one
(a namespaced name in Clark notation, `{uri}name` or `{uri}p:name`),
`w.declare(prefix, uri)` and `w.attr(name, value)` add to its start tag
until its content begins, `w.text(s)` writes text, `w.node(n)` a built
node (a tree as `render` writes it; a comment or processing instruction
may stand before or after the root), `w.end()` closes the innermost open
element (`<a/>` when it is empty), and `w.close() -> None ! IoError` ends
the document with a newline and answers a write that failed (`fs.sync`).
It escapes, checks and declares namespaces as `render` does, through the
same code, and writes each call's piece at once, keeping one entry per
distinct name and namespace, so a loop writing millions of elements runs
in a few MB.
`indent` puts an element's children on their own lines until its first
text, after which its content is written as it comes. Whatever would make
the output not a namespace-well-formed document FAULTS: an `end` with
nothing open, a second root, text outside the root, an attribute or
declaration after the element's content (or a declaration after an
attribute), a duplicate attribute, a prefix rebound on the element whose
name or attribute uses it, `close` with an element open or no root, and any call after
`close`.

```python
import xml

task write_items(f: File, items: List[str]) -> None ! IoError:
    """`items` as an indented <items> document in `f`."""
    mut w: xml.XmlWriter = xml.writer(f, indent=2, declaration=True)
    w.start("items")
    for i, v in enumerate(items):
        w.start("item")
        w.attr("n", str(i))
        w.text(v)
        w.end()
    w.end()
    w.close()!
```
