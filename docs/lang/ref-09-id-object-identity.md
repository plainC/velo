<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
### `id()` — object identity

`id(x)` is **which struct object** `x` is, as an int — stable for the object's
lifetime, so the same node reached by two different paths yields the same value:

```python
a: Node = Node(1, None)
alias: Node = a
b: Node = Node(1, None)

id(a) == id(alias)    # True  — the same object
id(a) == id(b)        # False — distinct objects, equal contents
```

It is deliberately **not** `==`. A struct that derives `__eq__` compares
*structurally*, which would conflate two distinct-but-equal nodes; identity
answers a different question, and a graph walk needs that one. `id(None)` is 0,
which no live object can be.

Treat the value as an opaque token — comparable and hashable (so `Set[int]` and
`Dict[int, …]` work), but not an address to do arithmetic on, and meaningless
once the object it named is gone.

### Dunders are read-only

Every dunder the language runs IMPLICITLY — `__str__`, `__eq__`, `__hash__`,
`__lt__`/`__le__`, the arithmetic dunders, `__neg__`, `__len__`, `__iter__`,
`__getitem__` and `__contains__` — is **read-only through its parameters**:
`self` and its operand (`other`, `item`, `index`) (gitea #402). The checker
rejects, on both backends:

- `mut self`, or `mut` on an operand passed by reference (a struct or a
  container): `dunder '__hash__' is read-only: 'self' may not be 'mut'`
  (a `mut` scalar parameter is a local copy and stays legal);
- any mutation through `self`, at any depth of field or element access: a
  field assignment (`self.n = 1`, `self.log.n = 1`), an augmented assignment
  (`self.n += 1`), an element assignment (`self.xs[i] = v`, `self.d[k] = v`,
  an `Array` element, a field's `__setitem__`), the container mutators
  `append` / `pop` / `add` / `remove` on a self field, and passing `self` or
  a container or struct field of it to a task's or method's `mut` parameter;
- a call on `self`, the operand, or a field of either, to a method that
  mutates ITS receiver — directly, through `mut self`, or further down a
  call chain (a protocol-typed field counts every struct that satisfies the
  protocol). The message names the method called: `dunder '__str__' is
  read-only: it calls 'Log.bump', which mutates its receiver (an augmented
  assignment)`.

A dunder may freely build and mutate its OWN locals (a list it appends to and
returns, a scratch dict), and read its parameters through any non-mutating
method; `@derive`d dunders are read-only by construction. `__setitem__` and
`__next__` are the two exceptions: the write half of `obj[i] = v`, and the
step of a parking iterator, which advances `self` (each takes a `mut`
receiver).

Why: an implicit dunder can run where the program cannot see it — inside a
hash probe, a render, a comparison — and the VM runs `__str__`/`__eq__`/
`__hash__` in a nested sub-VM that does not write back, while native code
writes in place, so a mutating dunder behaved differently on the two backends.
A memo cache belongs outside the dunder (a dedicated `@cached` mechanism is
planned, gitea #420). Writing through an ALIAS is refused too (gitea #1169):
a `mut` local bound to an operand, a field of one, or a `for`/`match` element
of one (`cannot mutate 'xs': it shares 'self', a parameter of read-only dunder
'__str__'`); a `.copy()` is the dunder's own.

**`__str__`, `__eq__` and `__hash__` cannot suspend** (gitea #472): no
`time.sleep`, `await`, `spawn`, `with Domain`, `select`, `d.cancel()`, `recv`/`ask`,
channel `for`, coop loop or parking socket/TLS call in the body, nor in
anything it calls — `'__str__' cannot suspend (sleep via 'P.slow') — it runs
where nothing can resume it`. A render (`print`, `str()`, an f-string) or a
set/dict probe runs them where nothing could resume a park: the VM faulted
at run time and the C backend emitted C that did not compile. The rule is
on the METHOD, whatever reaches it, so three shapes that ran on the VM only
(the C backend declined or miscompiled them) are rejected too: `==` over a
parking `__eq__`, an explicit parking `p.__str__()`, and a coop loop inside
`__str__`. They may still BLOCK (file I/O; a `sock_write` parks, so it is
refused like any wait). The
other dunders run as an ordinary call of their caller and may park.

### The `__iter__` dunder — `for x in obj`

`@derive[iter]` is one way to get an `__iter__`; writing one is the other. A
struct that declares `def __iter__(self) -> List[…]` is **iterable**, and
`for x in obj` (and a comprehension, `[f(x) for x in obj]`) binds `x` to each
element of the list it returns:

```python
struct Grid:
    cells: List[int]

    def __iter__(self) -> List[int]:
        """Iterating a Grid walks its cells."""
        return self.cells
```

The dispatch is a **front-end rewrite** — `for x in obj` becomes
`for x in obj.__iter__()` during the type check — so neither backend learns what
`__iter__` is: both iterate a plain list, and a derived traversal compiles just
as natively as a hand-written loop.

### The `__next__` dunder — a parking iterator

A struct that declares `def __next__(mut self) -> T` is iterable too, one
element per call, and its `__next__` may **park** (`time.sleep`, `recv`,
`await`): it is how a ticker or a feed is written (gitea #24, R205):

```python
struct Feed:
    ch: Chan[int]

    def __next__(mut self) -> int | None:
        """The next value, or None at the sentinel."""
        v = recv(self.ch)
        if v < 0:
            return None
        return v

for v in Feed(ch):
    total += v
else:
    print("the feed ended")
```

The return type says when it ends: `-> T` never ends (the loop leaves only by
`break`, `return`, a fault or a cancel, and an `else:` on it is a compile
error), `-> T | None` ends when it returns None, and only then does the
`else:` run. An element type that itself admits None (`T | None` with `T` an
optional) is refused: wrap the element in a struct. `__next__` takes exactly
`mut self`, its return annotation is required, and a struct may not have both
`__iter__` and `__next__`.

The checker rewrites the loop into a `while True:` over `obj.__next__()`
before either backend sees it, so `break`, `continue`, `return` and a loop
label mean what they mean in any `for`, the loop variable stays immutable,
and the loop is legal wherever a `for` is. The iterable is advanced IN PLACE:
a name, a field (`h.c`) or an element is evaluated once and the struct it
holds is stepped (its root must be `mut`), so a second loop over it continues
where a `break` left the first; the body may not rebind a name it loops
over. Any other iterable (a call) is evaluated once into a hidden local.
`__next__` cannot fail (`-> T ! E` is refused): handle the error inside.
Since the call may park, a comprehension cannot iterate such a struct, and a
generator or defer body cannot loop over one whose `__next__` parks.

### The `__eq__` dunder — structural `==`

A `==` / `!=` on a **sum** (both operands the sum, or the sum and one of its
variants) follows its variants (gitea #1663): when **every** variant declares
`__eq__` (hand-written or `@derive[eq]`) it is structural — the same variant
compares by its `__eq__`, two different variants are unequal, and None equals
only None; when **no** variant declares one it is reference identity, as for a
struct without `__eq__`; a sum whose variants **mix** the two is a compile
error at the `==`. `x in xs` over a `List` of a structural sum compares the
same way, and a `@derive[eq]` struct compares a sum field with the sum's `==`.

Struct `==` / `!=` is **pointer identity** by default. A struct that declares
`def __eq__(self, other: Self) -> bool` — whether hand-written or via
`@derive[eq]` — overrides that: `==` / `!=` on two of its values **dispatch** to
`__eq__` and compare structurally. (This is the twin of `__str__`, which
`print` / `str` already dispatch to.)

`==` / `!=` require both operands to have a **compatible type**: numbers with
numbers, strings with strings, references (struct / sum / protocol / `None`)
with references. Two operands that are *both* structs, *both* sums, or *both*
enums must be the **same** such type — comparing two **different** struct, sum,
or enum types is a **compile error**. (Cross-enum `==` used to compare by the
members' ordinal, so `Color.RED == Size.BIG` was silently `True`; cross-struct /
cross-sum were always identity-`False`.) An **enum compares only to the same
enum** — `Color.RED == 0` is a compile error, because the ordinal is an
implementation detail; write **`int(Color.RED) == 0`** to compare it to a number.
A cross-*kind* reference pair still compares — `struct == None`, a struct against
its member sum.

The dispatch is **None-safe**. Struct references are nullable, so `__eq__` is
called only when *both* operands are non-None; `None == None` is true and a
None/non-None pair is false — a recursive struct (a linked list, a tree)
compares through its `None` terminator without faulting. A struct field's own
`==` dispatches the same way, so structural equality is recursive: a `Line` of
two `Point`s compares its `Point`s by value. Each operand is evaluated once,
left to right, as in Python.

### The container dunders — `len` / `[]` / `in` on a user struct

A struct becomes a **first-class container** by defining the read-protocol
dunders, and the universal-surface operations dispatch to them:

| Universal op | Dunder | Signature |
|---|---|---|
| `len(x)` | `__len__` | `def __len__(self) -> int` |
| `obj[i]` | `__getitem__` | `def __getitem__(self, index) -> …` |
| `x in obj` / `x not in obj` | `__contains__` | `def __contains__(self, item) -> bool` |

```python
struct Grid:
    cells: List[int]
    def __len__(self) -> int:      return len(self.cells)
    def __getitem__(self, i: int) -> int:   return self.cells[i]
    def __contains__(self, v: int) -> bool: return v in self.cells

# len(g), g[1], and `30 in g` now work.
```

Each is sugar that **rewrites to an ordinary method call** — `len(x)` →
`x.__len__()`, `obj[i]` → `obj.__getitem__(i)`, `x in obj` →
`obj.__contains__(x)` — the same mechanism `__str__`/`__eq__` use, so both
backends lower it as a plain method call (no dunder reaches a backend). The
signatures are enforced (`__len__` returns int, `__contains__` returns bool).
Iteration (`for x in obj` via `__iter__`) is not wired yet.

### The ordering dunders — `__lt__` / `__le__`

A struct becomes **ordered** by defining `__lt__` (and optionally `__le__`),
after which the comparison operators dispatch to it:

| Op | Dunder | Note |
|---|---|---|
| `a < b` | `__lt__` | `def __lt__(self, other: Self) -> bool` |
| `a > b` | `__lt__` | **reflected** — `b.__lt__(a)` |
| `a <= b` | `__le__` | `def __le__(self, other: Self) -> bool` |
| `a >= b` | `__le__` | reflected — `b.__le__(a)` |

So a struct that defines only `__lt__` gets `<` and `>`; `<=`/`>=` need their
own `__le__` (velo does not auto-derive one, matching Python's data model).
Like the other dunders it rewrites to a method call — `a < b` → `a.__lt__(b)` —
so no backend sees it, and the signature is enforced (`self` + one `other`,
returning bool). A `None` receiver faults, exactly as `None < x` does in Python.

This is what makes a struct **sortable**: a generic merge sort compares its
elements with `<` only, so a `list` of structs sorts (stably) once the struct
has `__lt__`.

```python
struct Item:
    key: int
    def __lt__(self, other: Item) -> bool:  return self.key < other.key
# Item(1) < Item(2), Item(2) > Item(1), and a same-module generic sort all work.
```

One current limit: the **standard-library** `sort` module cannot yet be
instantiated with *your own* struct type — a library generic monomorphized over
a caller's local type is a separate, unsolved cross-module case — so a struct
sort must use a generic defined in the same module as the struct for now.

### The arithmetic dunders — `__add__` `__sub__` `__mul__` `__truediv__` `__floordiv__` `__pow__` `__mod__`

A struct overloads `+`, `-`, `*`, `/`, `//`, `**` and `%` by defining the
matching dunder, after which the operator dispatches to it:

| Op | Dunder | Signature |
|---|---|---|
| `a + b` | `__add__` | `def __add__(self, other) -> …` |
| `a - b` | `__sub__` | `def __sub__(self, other) -> …` |
| `a * b` | `__mul__` | `def __mul__(self, other) -> …` |
| `a / b` | `__truediv__` | `def __truediv__(self, other) -> …` |
| `a // b` | `__floordiv__` | `def __floordiv__(self, other) -> …` |
| `a ** b` | `__pow__` | `def __pow__(self, other) -> …` |
| `a % b` | `__mod__` | `def __mod__(self, other) -> …` |

Unlike the numeric operators, the **dunder's own signature fixes the operand and
result types** — the right-hand operand and the result need not be the struct
itself, so scaling a vector by a plain `int` is expressible:

```python
struct Vec2:
    x: int
    y: int
    def __add__(self, other: Vec2) -> Vec2:  return Vec2(self.x + other.x, self.y + other.y)
    def __mul__(self, k: int) -> Vec2:       return Vec2(self.x * k, self.y * k)
# Vec2(1, 2) + Vec2(3, 4), and Vec2(1, 2) * 10, now work.
```

Like the other dunders it rewrites to a method call — `a + b` → `a.__add__(b)` —
so no backend sees it. One intentional limit: dispatch fires only for a **left**
struct operand (there is no reflected `__radd__`, so `1 + vec` is a type
error). The overloadable set is `+` `-` `*` `/` `//` `**` `%`
(`//`/`**` joined via DG2, `%` via DG4; on ints `//` keeps its runtime
fault on a zero divisor — the dunder form carries no fault edge, its
method body decides). The bitwise operators
remain numeric-only (they share `%`'s dispatch case, op-guarded). Lookup is per-operator: a struct with `__add__` but
no `__floordiv__` still rejects `//`.

**Augmented assignment dispatches too** (the X2 dunder-census DG1 slice):
`a += b` on a struct that defines `__add__` desugars to exactly the
`a = a.__add__(b)` dispatch above, `a -= b` to `__sub__`, and `*=` `/=` `//=`
`%=` `**=` to `__mul__` `__truediv__` `__floordiv__` `__mod__` `__pow__`
(gitea #565) — the sugar and
the desugared spelling are one form by the time any backend sees the tree.
One fence, deliberate: only a **plain-name target** desugars; a field or
element target (`o.f += b`, `xs[i] += b`) keeps the numeric-only rule for
now (the error's hint names the one dunder the operator would use). This is
what makes shapes like the datetime module's `dt += 90 * 1s` legal.

`__truediv__` carries Python's name rather than a shorter `__div__` because
velo's `/` **is** true division (`7 / 2` is `3.5`, never `3`), and because the
operator was wanted for path joining, where `pathlib` spells it the same way:

```python
p = make("folder") / "file.txt"    # the `path` module's Path
```

Note the operand types are the dunder's business, so `Path / str` is
expressible without the right-hand side being a `Path`. Numeric division is
untouched by the overload — it still yields a `float` for every numeric pair,
even in a program where some struct defines `__truediv__`.

### `@extern` — foreign C functions and coroutines

`@extern` is the one decorator that **reaches the backend**: it binds a velo
declaration to C. Everything else in this section is compile-time only;
`@extern` is how velo *calls into* and *spawns* native code. It comes in two
forms, told apart by whether `coroutine=True` is set. Both are **fully static**
— every value that crosses the boundary has a concrete velo type — and both run
on **either backend** (the bytecode VM calls/spawns via the runtime; the C
generator emits a direct call/spawn), so an `@extern` program behaves the same
whichever backend runs it.

A body-less task (`@extern` or `@native`) is only ever **called**: reading its
name as a function value (`f = make_meta`, an argument, a field, a return) is a
compile error, because there is no velo body for a value to close over. Wrap it
in a task (`task mk(w: int, h: int) -> Meta: return make_meta(w, h)`) and take
that as the value.

**A blocking foreign function** — `@extern[header=…, name=…, lib=…]` on a
body-less `task` binds a C symbol; a call is an ordinary (blocking) C call:

```python
@extern[header="image.h", name="ImageMeta"]
struct Meta                                  # an opaque handle to a C type

@extern[header="image.h", name="make_meta", lib="libimage.so"]
task make_meta(w: int, h: int) -> Meta       # a foreign function

@extern[header="image.h", name="area", lib="libimage.so"]
task area(m: Meta) -> int
```

`lib=` is the library the VM `dlopen`s to find `name=`, and it is **optional**.
Omit it and the symbol is one already in the running process — the executable and
what it links — resolved on the VM by `dlopen(NULL)` and by the C backend as a
plain direct call (which has no library concept anyway). This is how a standard
module binds velo's *own* C: `@extern[header="velo/tls.h",
name="velo_tls_available"]` with no `lib=` reaches the runtime's TLS shim (the
`tls` module), the way a plugin resolves `velo_*` from the host. When present, `lib=` is either a
**path** (as above), or one of the **logical aliases** — which name a system
library the way a linker flag does (`-lm`) rather than by a filename that differs
per OS and per libc:

```python
@extern[header="<math.h>", name="sin", lib="m"]
task sin(x: float) -> float
```

`header=` is written into the generated C verbatim as an `#include`. Spell it
`"<math.h>"` — angle brackets inside the string — for a **system** header, and
the generated C angle-includes it, so a same-named file sitting beside the
generated source can never shadow it; a plain `header="image.h"` stays a quoted
include for a header shipped next to your C.

Every key's content is C text the generated C carries outside a string
literal, so each holds only what it names: a function's `name=`, `free=` and
`array_len=` are C identifiers, a struct's `name=` and `emit_cast=` a C type
spelling of identifiers, spaces and `*` (`"FILE *"`), and `header=` one path
with no quote, backslash or control character. Anything else is a compile
error. `@extern` is still a **trusted** surface: by design `header=` makes the C
compiler read the file it names when the program is built natively (any file,
system or not), and the function it binds runs native code on both backends.
Compile a program with `@extern` only when you trust its author, as you would
a C source file.

There are exactly five aliases — `"m"` (the platform's math library),
`"c"` (its C runtime), `"sqlite3"` (SQLite, which the `sqlite3` standard
module binds), `"girepository-1.0"` (libgirepository, the
GObject-introspection binder's bootstrap, gitea #35 — versioned because
the alias name is also the `-l` flag `--link-libs` prints, and
girepository-2.0 is a different API) and `"pq"` (PostgreSQL's libpq,
which the `pq` standard module binds — gitea #41); **any other value is
a path**, so a near-miss like `lib="math"` is not
a broken alias but a request to open a file called `math`. Prefer an alias for
a system library, because there is no portable filename to write: on glibc
`libm.so` is a *linker script* that `dlopen` rejects outright and only the
versioned `libm.so.6` opens; elsewhere the unversioned name is the one that
works; on Windows both the math and the C symbols live in `ucrtbase.dll`. The
alias tries each platform candidate in turn, so `lib="m"` binds `sin`
everywhere velo runs. A candidate the process has already loaded wins over
loading any of them, so a program linked against one copy of a library is
handed that copy.

An alias makes the **library** portable, not every symbol in it — `lib="c"`
finds the C runtime on each platform, but a given name need not be exported
from all of them (the Windows UCRT, for instance, does not export the `printf`
family under those names). A symbol that is genuinely per-platform is still
yours to `@if` over.

(All of this is the VM's concern only — the C backend just `#include`s
`header=` and emits a direct call, leaving the symbol to your linker. Ask the
program which flags that linker needs:

```sh
velo --link-libs prog.velo        # one -l per library ALIAS the program uses
```

Aliases only, and that is the rule rather than a limit: an alias exists
*because* it names a system library the way a linker flag does. A `lib=` path
is a `dlopen` target with no `-l` form, so it stays yours to pass. `"c"` is
omitted — every C program links its runtime already.)

The boundary types are `int` / `float`, the fixed-width names `i8`..`i64` /
`u8`..`u64` / `f32` / `f64`, and `c_long` / `c_ulong` (C's `long` / `unsigned
long`: 8 bytes on LP64, 4 on Windows LLP64 — the target ABI's width, so
`struct timespec`'s `tv_nsec` is declared once for every host; gitea #649;
`size_t` is `u64` on every shipped target; C emitted for one host bakes
that host's `long` width into its layout asserts, so it is refused, by name,
when compiled for another) (velo values stay `int`/`float` — the width lives
only at the boundary: an argument the width does not hold WRAPS to it on
both backends, as a C cast does, and a literal constant one,
`echo_i8(300)`, is a compile-time warning naming the wrapped value),
`bool` (the INT-WIDTH C boolean — gboolean, Win32 BOOL, the classic int
predicate: an argument passes 0/1, a return
normalizes `value != 0`, so glibc's `isalpha(65)` returning 1024 reads as
`True` in every position on both backends; a rare true `_Bool` API is
declared `u8` instead — an int-width read takes 4 bytes where such a
callee wrote 1), `str` (a `const char *` — a parameter borrows the
string's bytes, a return copies the C string into a velo string),
`List[str]` as a PARAMETER only (T-CAP b: it crosses as a
NULL-terminated `char *[]` the marshaller owns, elements' bytes
borrowed — a returned array has no owner-side answer, so returns keep
the plain rule; a `runtime=` dispatch refuses it, the borrow must not
outlive an abandoning caller), `List[u8]` as a PARAMETER only, PAIRED
with `array_len="<name>"` (T-CAP c: a COUNTED C array —
`f(const T *data, gsize length)` — crosses as a freshly-built
`uint8_t[]` the marshaller owns and fills by VALUE (never borrowed),
with the length AUTO-SUPPLIED from the list's own count; the
declaration OMITS the length parameter entirely, and exactly one such
parameter is admitted per declaration — `array_len=` names the C
function's coupled length parameter for documentation; a `runtime=`
dispatch refuses it too, conservatively, alongside every other `List`
kind), `Array[U8]` as a PARAMETER only, PAIRED with `array_len="<name>"`
the same way (gitea #126: a WRITABLE counted byte buffer — the callee may
read it AND write it, which is the one thing `List[u8]` above cannot
offer. It crosses as the array's OWN storage BY ADDRESS, never a copy, so
a C function like `SSL_read(buf, cap)` fills the velo buffer you passed;
the length is auto-supplied from the array's element count and the
declaration omits it, and pass a SLICE — `buf[0:k]` — to offer the callee
less than the whole block. The COUNTED form is `U8` only, since a count
would have to choose between elements and bytes. A NON-CONTIGUOUS view — a
strided rank-1 slice such as `b.slice[0, 8, 2]()` — is a **runtime fault**
on both backends, with the same code and the same position: what crosses is
a bare pointer and a length, i.e. a promise that those bytes are consecutive
at that address, and a strided view cannot keep it. `str()` of the same view
does the opposite and copies through the strides, because a read has a
correct value where a borrowed pointer does not),
an **uncounted `Array[T]`** as a PARAMETER only, for any numeric dtype
(`F64`, `F32`, `F16`, `BF16`, `I64`..`I8`, `U8`; gitea #426): with no
`array_len=` it crosses as the array's own storage BY ADDRESS and nothing
else — one C argument, a `const float *` / `void *` / `double *` — and the
program passes whatever count the C function wants itself
(`cuMemcpyHtoD_v2(dst, a, 4 * n)`, where the length is in bytes). It is
BORROWED for the call, never copied: the callee reads the block and its
writes land in it, and passing more than the block holds is the overrun
any C pointer argument allows. A slice passes its own base (`a[2:6]`
starts at element 2); a strided view faults exactly as above; a
`runtime=` dispatch refuses it (the job could outlive the buffer); and a
rank > 1 `Tensor`, a fixed-length `Array[T, N]` *declaration* (declare
`Array[T]`; a fixed-length argument passes there) and an `Array` return
are refused by name,
an opaque
**handle** (a body-less `@extern struct`, a bare `void *` velo never
dereferences), a native **transparent struct** (a bodied `@extern struct` of
FIXED-WIDTH fields, `i8`..`u64` / `c_long` / `c_ulong` / `f32` / `f64` — a plain `int`/`float` field
is refused, as for a view, because it names no C member width and the two
backends would marshal different bytes — passed BY POINTER as a parameter, and RETURNED BY
VALUE: the callee returns a C struct that velo rebuilds into a velo struct),
or `None` (a `void` return).

**A transparent struct's layout is checked natively.** Its fields must be the C
struct's leading members, in declaration order, each at its exact width: the VM
packs by the natural-alignment offsets the declaration models (and libffi
classifies a by-value return from those fields alone), while the C generator
assigns by member name. So the generated C carries, per field, a
`_Static_assert` on the member's `offsetof`, its `sizeof` and its
float-vs-integer class, and a layout the VM would mis-read is a named compile
error (`@extern struct MixRev, field b: the C member is not at the modelled
offset 0 -- declare the leading C members, in order`) on every build that
compiles the native C — per platform, so an `i64` over Windows' 4-byte `long`
fails there. A shorter **prefix is legal by POINTER only** (the VM's buffer
carries slack for the members it does not model); a struct **returned BY VALUE
must declare every member** (its `sizeof` is asserted too), because a prefix
there is an ABI mismatch — the VM crashes in the callee. A VM-only run
(nothing compiles the C) checks none of this: there it stays the contract
above, not a check. A transparent struct from another module crosses an `@extern`
signature only under a flat name (`from m import S`, or `S as T`); the dotted
`m.S` spelling is refused there (an opaque handle may still be dotted).

**A handle's `name=` must spell a C OBJECT-POINTER type.** velo passes a handle
as an opaque pointer and never dereferences it — a `void *` through libffi on
the VM, the `name=` type verbatim in the generated C — so `name=` has to *be* a
pointer: either a header's pointer typedef, or an explicit one. Real C libraries
expose a struct tag and no typedef, so the explicit spelling is the usual one:

```python
@extern[header="<sqlite3.h>", name="sqlite3 *"]      # explicit — the common case
struct Db

@extern[header="image.h", name="ImageMeta"]          # a pointer TYPEDEF in image.h
struct Meta
```

A `const`-qualified pointer (`name="const char *"`) is a handle like any other.
A FUNCTION pointer is not: ISO C does not convert one to `void *`, so velo
refuses it even though the VM would carry it.

**A handle VIEW** — a BODIED `@extern` struct whose `name=` ends in `*` — is a
handle whose fields are **read-only windows** onto the C pointee. The same
starred spelling that makes a body-less struct an opaque handle makes a bodied
one a view; everywhere else it behaves exactly as a handle does (not
constructible, `None`-able, a bare pointer at the call boundary — never packed
like a transparent struct). Each field name equals its C member name (the
transparent-struct contract), and fields are **fixed-width types or `str`** — a
plain `int`/`float` is refused, because it does not name the C member's width
and the two backends would read different bytes. A `str` field reads as a COPY
of the C string, taken at the read (NULL reads as `""`) — so the value survives
the C side later freeing or overwriting the pointee (a GError message after
`g_error_free`, `getpwuid`'s static buffer). A read through a `None` handle is
a runtime fault on both backends. Writes are refused — the C side owns the
struct. The C generator emits real member access, checked by the C compiler;
the VM reads through a modelled natural-alignment offset layout — **codegen
parity over a view is its layout check** (`examples/extern_view.velo` walks
`struct lconv *`'s pointer run and `char` tail through both;
`tests/system/scripts/gi_error_view.velo` walks a real `GError`'s 32-bit
`u32`/`i32` pair ahead of its `str`). The declared
fields **must be the C struct's leading members, in declaration order**, at
their exact widths — a shorter prefix is fine, and the emitted C checks the rest
with `_Static_assert`s (gitea #648: each field's `offsetof`, member size and
member class — float / integer, or a char / void pointer for a `str`), so a
wrong prefix is a named C compile error on every build that compiles the
native C. A VM-only run keeps the contract unchecked (the VM's modelled
offsets walk the declaration, the C compiler reads the real members). `name="T **"` is refused (the pointee of a pointer-to-pointer is
not the struct the fields describe).

```python
@extern[header="<glib.h>", name="GError *"]
struct GError:
    domain: u32
    code: i32
    message: str          # reads copy the C string; NULL -> ""
```

velo cannot check any of this itself — only a C compiler knows what a header's
typedef means — so the C backend emits a compile-time guard per handle, named
after the velo declaration (`velo_cghandle_ptr_Db`). A `name=` that is a
by-value struct, an incomplete type, or an integer fails there, naming the
handle, instead of failing deeper inside a marshalling wrapper or — for a
pointer-sized integer — compiling clean and disagreeing with the VM about what
crossed the boundary. The struct and incomplete-type cases are hard errors
everywhere; the integer case is the `-Wint-conversion` class, which is fatal on
gcc 14+ / clang 15+ and under `-Werror`, and a loud warning on older
toolchains.

**An OUT parameter** — `Out[T]` marks a parameter the C callee **writes
through** rather than reads, which is how most C libraries hand back more than
one value (`sqlite3_open`'s `sqlite3 **ppDb`). The declaration stays a faithful
transcription of the C prototype; the velo-facing shape is **derived** from it:
the out slot takes no argument at the call site, and its type joins the C
result in the return.

```python
@extern[header="<sqlite3.h>", name="sqlite3 *"]
struct Db

@extern[header="<sqlite3.h>", name="sqlite3_open", lib="sqlite3"]
task _open(path: str, db: Out[Db]) -> i32   # two parameters…

rc, db = _open("app.db")                     # …one argument, two results
```

A `None` C return contributes nothing (there is no value to bind), so a void
callee with a single out returns that out **bare** rather than a 1-tuple —
which is what keeps a real `Tuple[T]` distinct. Writing an argument in the out
slot is an arity error against the *derived* signature; naming it as a keyword
says so explicitly. `Out[T]` is meaningless anywhere else and is refused.

`Out[T]` runs on **both backends**, as everything in this section does. The C
generator emits a marshalling wrapper that owns a local per out, passes
`&local` at the C position and returns the results together; the VM passes the
address of a libffi scratch slot. An out may be a handle or a fixed-width
scalar — a scalar out is written by the callee at the header's own width and
widens to velo's `int`/`float` on the way back, exactly as any other boundary
scalar does. `Out[str]`, `Out[<a native struct>]` and `Out[None]` are refused:
the callee writes T into a slot velo sizes for it, so T must be something of
known, fixed size.

A result whose values all share one type (`-> i32` with an `Out[i32]` — a
common C signature, and most of CUDA's) is a *uniform* tuple, which is
runtime-identical to a list; it runs on both backends (gitea #747: the
native wrapper returns the list every other uniform tuple is). One shape
**declines on the C backend** and runs on the VM only: a C return that is
itself a `str` or a by-value `@extern` struct cannot yet share the result
with an out. That is a decline, named by `--why-not-native`, not a silent
difference.

**Runtime declarations** — by default a foreign call is **inline and assumed
cheap**: it runs on the calling scheduler's thread, and a call that blocks —
disk I/O, a long computation — stalls every velo task on that scheduler (the
cooperative watchdog reports it; the `sqlite3` module documents exactly this
about `sqlite3_step`). Two optional declarations exist for calls that are not
cheap, and one for calls that are *provably* cheap:

```python
@extern[header="<sqlite3.h>", name="sqlite3_step", lib="sqlite3",
        runtime="complex"]
task _step(stmt: Stmt) -> i32          # long-running: dispatched, caller parks

@extern[header="ui.h", name="run_mainloop", lib="libui.so",
        runtime="noreturn"]
task run_mainloop() -> None            # never returns: keeps a dedicated scheduler

@extern[header="<math.h>", name="sin", lib="m", ticks=40]
task sin(x: float) -> float            # a declared ~constant cost bound
```

- `runtime="complex"` marks a **long-running** call: on the VM it is
  dispatched to a DEDICATED scheduler and the calling task parks until the
  result arrives — velo yields around the call by construction. The
  dedicated schedulers must exist: boot them with `--extern-schedulers N`
  (a compiled binary reads `VELO_EXTERN_SCHEDULERS`), and a dispatch with
  none free is a **runtime error naming that flag** — never a silent
  inline fallback. Since S7b the C backend **lowers a complex call as a
  binding** (`v = call(...)`) — the emitted wrapper dispatches to the
  same tier and the task parks on the job's future; every other
  position (a bare statement, a nested expression) still declines,
  named by `--why-not-native`, as do a `-> None` or `str`/`Out[T]`
  return. A native-struct **argument** lowers (Slice A) but is
  **input-only on BOTH backends**: unlike a noreturn dispatch (whose job
  simply never unmarshals), a complex caller DOES resume, so admitting
  the argument needed an explicit ruling (DEC-CX-3) — the VM's post-await
  unmarshal now SKIPS writing a struct argument's C-mutated fields back
  into the caller's velo struct on this path (the SYNC, non-dispatched
  `@extern` call keeps writing back, unchanged), matching native, whose
  tier-thread job frees its own packed copy immediately after
  fulfilling and never touches the caller's struct in the first place.
  A future writeback needs the job-lifecycle redesign parked as Slice C.
  A native-struct **result** also lowers (Slice B), admitted up to the
  future's inline `VELO_CONFIG_PAYLOAD_MAX` (128) byte payload cell — a
  bigger one still declines, by name (DEC-CX-5). The admission is measured
  on the DECLARED fields, which for a by-value result must be every C
  member (the transparent-struct layout paragraph above: its `sizeof` is
  asserted natively), and the emitted C also carries a `_Static_assert`
  that the real type fits the cell, so an oversize real struct is a named
  compile error rather than a silent truncation. No writeback question
  rides along here: the raw struct bytes are copied into the future's
  cell synchronously, before native's job frees anything, so the
  existing fulfil-then-free order already covers any result that fits.
  A bounded `with Domain(<ms>)` bounds the park on both backends: on
  expiry the wait is ABANDONED and the block faults (the job itself
  cannot be cancelled). Measured cost hint: `tools/extern_ticks.sh` (see
  `ticks=` below) tells you when a call belongs here instead.
- `runtime="noreturn"` marks a **mainloop runner**: dispatched to a dedicated
  scheduler it keeps forever. The velo-side call completes immediately and
  yields `None` — so the declaration **must** return `None`, and cannot carry
  an `Out[T]` (a value from a function that never returns is unreachable by
  construction; both are compile errors). The program still EXITS normally
  when it finishes: the runner's thread is abandoned to the operating
  system at teardown (joining a call that never returns would hang
  forever). A noreturn call runs on **both backends** — the C generator
  emits a dispatch wrapper over the same core primitive — for scalar and
  handle arguments — and, since S7b-3, `str` arguments (BOTH backends
  deep-copy them: a dispatched job must never borrow the caller's
  memory, which may unwind while the tier thread reads it) and, since
  the S7b-3 residue, a native (`@extern`-mirror) struct argument too:
  the wrapper packs it field-by-field into the dispatch job's own
  block. Unlike the SYNC `@extern` path (which writes a struct
  argument's post-call mutations back into the velo object), a
  fire-and-forget dispatch **discards** them — there is no caller left
  to hand a mutation to, so treat a noreturn struct argument as
  input-only. Its layout follows the same modelled-offset contract as
  every transparent `@extern` struct (see the layout paragraph above): the
  declared fields must be the real C struct's leading members in order,
  which the native C asserts.
- `ticks=<int>` declares a **cost bound** for a ~constant-time extern — NOT
  for O(n)-or-worse functions. Informational in v1: recorded on the
  declaration, surfaced by reflection, assertable later. It must be positive,
  and it **cannot combine** with `runtime=` — a declared constant cost
  contradicts "long-running". Measure instead of guessing:
  `tools/extern_ticks.sh <module.velo> '<call expr>'` times the call
  through the VM (median of repeated runs minus an empty-loop baseline;
  one tick ≈ one nanosecond on the measuring box) and prints a suggested
  value — or tells you the call is long-running and belongs under
  `runtime="complex"` instead.
- `free="<symbol>"` declares a **transfer-full** `str` C return — a
  different axis from dispatch class/cost, OWNERSHIP: the result is the
  caller's to release, and both wrappers call the named releaser right
  after their copy, NULL-guarded identically. The releaser must be
  callable as `void f(void *)` and **declared by the `header=`** you
  named — the emitted C calls it directly (an undeclared one is a hard
  compile error there, never a silent difference), while the VM resolves
  it through the default namespace first so an interposed allocator's
  releaser pairs with its allocations, falling back to the `lib=`
  handle for a lib-private one (`PQfreemem`). Without `free=` a `str`
  return is borrowed and never freed; declaring it on anything but a
  `str` C return is a compile error (a scalar needs no free; a handle's
  lifetime belongs to the refcount arc).
- `array_len="<name>"` (T-CAP c) declares the counted `List[u8]` or
  `Array[U8]` (gitea #126) PARAMETER's coupling: it names the C function's length parameter,
  purely for documentation — nothing downstream re-parses the C
  signature to check it, the marshaller/emitter always insert the
  auto-computed length immediately after the array pointer, which the
  generator only ever emits when GI records the two adjacent. Exactly
  one such parameter is admitted per declaration (`array_len=` is one
  string; a second counted-array parameter would silently overwrite
  it) — one of EITHER shape, never one of each — and it must not be
  empty.
- `borrows=True` declares that the C function keeps **no pointer into any
  argument** once it returns, so a string made in a loop pass and handed to it
  is still reclaimed at the end of the pass (`velo --why-not-rewind`). It is
  an unchecked promise: if the C side does keep the pointer, the bytes are
  freed under it, a use-after-free on both backends. A struct and a coroutine
  reject it; it does not let an outer list or struct reach C inside a
  reclaimed pass.
- The `runtime=`/`ticks=`/`array_len=` group describe a *function
  call's* dispatch class, cost, or argument shape, so a struct and a
  coroutine (`coroutine=True` — spawned, never dispatched as a call)
  reject them all, and `free=` too.
- `contained=True` declares that the C function's effects stay inside the
  process (it computes, or touches only memory it is handed), so a call to
  it runs in a `sim` World; a call to any other function `@extern` there
  faults its caller, `@extern: '<symbol>' is refused in a World`, after its
  arguments are evaluated (docs/testing-dream.md 5.7, DEC-TEST-36). An
  unchecked promise, like `borrows=`. A struct and a coroutine reject it.

**A coroutine** — `@extern[module=…, name=…, coroutine=True]` on a body-less
`task` binds a **native module task** (a C task registered under a module,
`velo/module.h`) instead of a C symbol. You don't *call* it, you **`spawn`** it:
it is a fire-and-serve service that talks to velo over a **channel** and is
joined (and cancelled) by the `Domain` it is spawned into.

```python
@extern[module="imaging", name="encoder", coroutine=True]
task encoder(out: Chan[int], quality: int) -> None   # spawn-only; returns None

task main() -> int:
    """Kick off the C encoder and read its result over a channel."""
    ch: Chan[int] = Chan()
    with Domain() as dom:
        c = spawn collector(ch) inside dom     # a velo task that recv-blocks
        spawn encoder(ch, 90) inside dom       # the C coroutine — a statement
        n: int = await c                        # await the velo collector
    return n                                     # leaving `dom` joins the encoder
```

- Keys: `module=` names the registered module, `name=` its task entry — a
  coroutine takes **no** `header=` / `lib=` (it is not a dlsym'd symbol), and
  `module=` requires `coroutine=True`.
- Return type is **`None`**, and the spawn is **fire-and-serve**: `spawn
  encoder(…)` is a *statement*. Its result cannot be bound, `await`ed, or passed
  (`c = spawn encoder(…)` / `await spawn encoder(…)` are type errors) — a
  coroutine communicates over its channel and is joined when its `Domain`
  closes, not by awaiting a value.
- Parameters are the **spawn arguments**: a `Chan[T]` to talk over, plus any
  `int` / `float` / `bool` / `str` config. The channel is the *same* runtime
  primitive velo's own `send`/`recv` use, so the C task and velo code send and
  receive over one shared channel.
- The C side exports the task through `VELO_MODULE`'s typed factory table
  (`velo_module_task_argv_t`); it receives the spawn arguments as a
  `velo_module_arg_t` vector (the channel as `VELO_MODULE_ARG_CHAN`, a scalar by
  value, a `str` as a borrowed `const char *`).

(`coroutine`/`module` take ordinary velo literals and string keys like the
rest of the `@extern` surface — velo booleans are `True`/`False`, CapWords
like `None`; see docs/lang/naming.md R1.)

### Building an executable (`--emit-exe`)

`velo --emit-exe prog.velo [-o <path>]` builds a program into a native
executable in one step: its C (what `--emit-c` emits), the program entry
every codegen-parity harness links (`tests/system/codegen_driver.c`,
embedded in `velo`), the runtime libraries of the build tree `velo` was
built in, and the program's own `--include-flags` / `--link-libs` rows,
compiled and linked by the host C compiler (`$VELO_CC`, else `$CC`, else
`cc`; on an MSVC-built velo, `cl` from a Developer prompt, found as `--check`
finds it). `$CFLAGS` and `$LDFLAGS` are added, split on whitespace. The
output defaults to the program's stem in the current directory (`prog`, or
`prog.exe` on Windows); `-o`/`--output` is never read from the environment.

The executable behaves as `velo --quiet prog.velo` does: the program's own
arguments arrive as `sys.args()`/`main(args)`, its stdout and stderr are the
program's, and its exit status is main's result (int, enum and char masked
to 0-255, bool 0/1, anything else 0; 1 on a fault or a returned error).
`--emit-exe --print-result` also prints main's result as the last stdout
line, as `velo --print-result` does. The system group `emit_exe` pins both
pairs against the VM.

**Floating point.** Emitted C rounds every product before adding it, as
the VM does: `a * b + c` is never fused into one fused multiply-add, whose
single rounding would differ from the VM in the last place where terms
cancel. The emitted unit includes `velo/lang/fp_contract.h` first (clang's
and MSVC's contraction pragma), and velo's CMake build and its `cmake/`
helpers pass `-ffp-contract=off` to gcc and clang, since gcc in GNU mode
fuses on an FMA host and ignores the pragma (`-std=c11`, which `--emit-exe`
uses, never fuses). Contraction you ask for yourself, `-ffp-contract=fast`,
`-ffast-math` or `-Ofast` in `$CFLAGS` or a project's flags, is outside the
guarantee: the program may then disagree with the VM. So is a hand build of
`--emit-c` output with gcc in its default GNU mode: pass `-std=c11` (as the
recipes here do) or `-ffp-contract=off`.

**Limit:** the include directory and runtime archives are the build tree's
paths, baked into `velo` at build time. An installed `velo` whose build
tree is gone cannot build executables yet and says so. A MinGW-built
`velo` has no `--emit-exe`; compile `--emit-c` output with the driver there.

#### From CMake: `velo_add_executable`

A project builds and packages the same executable with CMake. Include
`cmake/VeloApp.cmake` from a velo checkout and name the program:

```cmake
include(${VELO_ROOT}/cmake/VeloApp.cmake)
velo_add_executable(hello hello.velo)            # [LIBS sqlite3 ...]

set(CPACK_PACKAGE_CONTACT "you <you@example.org>")
include(CPack)                                   # cpack -G TGZ / DEB / RPM ...
```

The target is an ordinary executable: the program's `--emit-c` output and
the same program entry `--emit-exe` uses, compiled by the project's own
compiler (so cross-compiling and MSVC work as for any target) and linked to
the velo runtime. `LIBS` takes the libraries `velo --link-libs hello.velo`
names, as library names (`LIBS sqlite3`); the Windows stack row is the
helper's own. The program re-emits when a `.velo` below its directory
(where every module it imports resolves) is edited, added or removed. The
function adds
`install(TARGETS hello)` to `bin/`; the package metadata (`CPACK_*`) and
`include(CPack)` are the project's. Out of tree it takes velo's build tree
through the `VELO_EXECUTABLE`, `VELO_INCLUDE_DIR` and
`VELO_RUNTIME_LIBRARIES` cache variables, as `velo_add_library` does
(below), and it reads the program entry from the checkout it sits in. The
snippet above is the template; the `velo_cmake_app` gate builds, runs and
packages the sample project `tests/cmake_app/`.

### `@export` — velo code callable FROM C (`--emit-lib`)

`@extern` is one direction of the C bridge: velo calling C. `@export` +
`velo --emit-lib` is the other — a velo task compiled into an ordinary C
function a host program calls, packaged as a normal static library.

`--emit-c` emits a *program*: native C with a `main` supplied by a driver.
`--emit-lib` emits the same C **minus the driver**, plus a generated header
declaring one C function per `@export` task and the `init`/`fini` pair that
brings the library up. `@export` is a **declaration, not a default**: only the
tasks you mark get a C entry point.

#### A worked example, start to finish

`mathkit.velo` — note there is **no `main`**: `--emit-lib` compiles a library,
which has no entry point.

```python
"""A tiny velo library, callable from C."""

@export
task add(a: int, b: int) -> int:
    """Return the sum of a and b."""
    return a + b

@export
task pick(i: int) -> int:
    """Return the i'th of three constants; faults when i is out of range."""
    xs: List[int] = [10, 20, 30]
    v = xs[i]
    return v
```

Emit the unit and its header. The C goes to **stdout** (like `--emit-c`); the
header is written as `<stem>.h` **beside the source**, so this one command
produces both `mathkit.c` and `mathkit.h`. `--emit-lib-header <path>` puts the
header somewhere else — a build directory, say — and the emitted unit then
`#include`s it by whatever name you gave it.

The header is written to a temporary file beside its destination and renamed
into place only after a successful flush and close, so a write error (disk full)
reports an error and installs nothing. The emitter buffers the header in an
anonymous temporary file (`tmpfile()` on POSIX, which glibc creates in `/tmp`
regardless of `TMPDIR`; the user's temporary directory on Windows), so
`--emit-lib` needs a writable `/tmp` (`%TEMP%` on Windows).

```sh
velo --emit-lib mathkit.velo > mathkit.c
```

`mathkit.h` is the ABI — each declaration carries the task's own docstring:

```c
/* Generated from mathkit.velo by the C backend (velo --emit-lib). Do not edit. */
#ifndef VELO_EXPORT_MATHKIT_H
#define VELO_EXPORT_MATHKIT_H

#include <stdbool.h>
#include <stdint.h>

#include "velo/lang/cgexport.h"
...
bool mathkit_init(void);
void mathkit_fini(void);

/* Return the sum of a and b. */
int64_t mathkit_add(int64_t a, int64_t b, velo_export_err_t *velo__eout);

/* Return the i'th of three constants; faults when i is out of range. */
int64_t mathkit_pick(int64_t i, velo_export_err_t *velo__eout);

#endif /* VELO_EXPORT_MATHKIT_H */
```

The C host — include the header, call `init`, call the functions, call `fini`:

```c
#include <stdio.h>
#include "mathkit.h"

int
main(void)
{
    velo_export_err_t err;
    if (!mathkit_init()) {
        return 1;
    }
    printf("add(2, 3)  = %lld\n", (long long)mathkit_add(2, 3, &err));
    printf("pick(1)    = %lld\n", (long long)mathkit_pick(1, &err));

    long long bad = (long long)mathkit_pick(9, &err);
    printf("pick(9)    = %lld  (code %d at %s:%u:%u)\n", bad, (int)err.code,
           err.path, err.line, err.col);

    mathkit_fini();
    return 0;
}
```

Build and run. `-I .` is not optional: the emitted unit `#include`s its own
generated header, which is what makes a declaration that disagrees with its
definition a **compile error** instead of a miscall at run time.

```sh
cc -std=c11 -I <velo>/include -I . -c mathkit.c -o mathkit.o
cc -std=c11 -I <velo>/include -I . host.c mathkit.o -o host \
   <velo>/build/src/libvelo_lang_rt.a <velo>/build/src/libvelo_core.a -lm -lpthread
./host
```

```
add(2, 3)  = 5
pick(1)    = 20
pick(9)    = 0  (code 1304 at mathkit.velo:39:5)
```

Note the link line names `libvelo_lang_rt.a` and `libvelo_core.a` because that is
what *this* library needs. Emitted C in general also reaches `libvelo_lib.a`
(regex, `os_env`, `tz`) — the next section's `velo_add_library()` names all
three so a host never has to work it out.

#### Building it with CMake: `velo_add_library()`

The three commands above, as one function. `cmake/VeloLibrary.cmake` ships it;
it emits at **build** time, compiles the generated unit into a static library,
and hands the consumer the generated header's directory and the velo runtime as
usage requirements — so a host writes two lines and one `#include`.

```cmake
include(${VELO_ROOT}/cmake/VeloLibrary.cmake)

velo_add_library(greeter greeter.velo)

add_executable(host host.c)
target_link_libraries(host PRIVATE greeter)
```

```c
#include "greeter.h"        /* generated; nothing else to configure */
```

Full signature:

```cmake
velo_add_library(<target> <source.velo> [HEADER <path>] [LINK_LIBS <lib>...])
```

`HEADER` moves the generated header (the emitted unit `#include`s its
**basename**, so that is also what the host writes). `LINK_LIBS` names the
system libraries an `@extern` binding needs — `velo --link-libs <source>`
prints exactly what to put there.

What it produces is an **ordinary static-library target**, so anything the
function does not spell is still expressible on it directly — a third-party
header's directory, for instance:

```cmake
velo_add_library(db src/db.velo LINK_LIBS sqlite3)
target_include_directories(db PRIVATE /opt/sqlite/include)
```

**Two dependency edges, both declared.** Editing the `.velo` re-emits, and so
does a **newer `velo` binary**: a backend fix that nothing re-runs leaves a
library still carrying the bug while every build reports "up to date". Both are
pinned by `tools/cmake_lib_gate.sh` (ctest: `velo_cmake_library`), which builds
and *runs* a standalone sample project — `tests/cmake_lib/`, the worked example
this section is taken from — and requires the host's output to change when the
source does. It also pins that a `.velo` which does not compile fails the
**host's** build with velo's own diagnostic rather than shipping an empty
library.

A project that builds velo itself needs nothing but the `include()`: the `velo`
and `velo_lang_rt` targets are already in scope. A project **outside** the repo
consumes a velo **build tree**, which v1 spells as three cache variables —
there is no installed `find_package(velo)` yet, and inventing one would decide
what velo installs before anything asked:

```sh
cmake -S tests/cmake_lib -B build-sample \
      -DVELO_ROOT=<velo> \
      -DVELO_EXECUTABLE=<velo>/build/src/velo \
      -DVELO_INCLUDE_DIR=<velo>/include \
      -DVELO_RUNTIME_LIBRARIES="<velo>/build/src/libvelo_lang_rt.a;<velo>/build/src/libvelo_lib.a;<velo>/build/src/libvelo_core.a;m;pthread;dl"
cmake --build build-sample
./build-sample/host
```

```
greet(5)      = 42
scale(9)      = 4.5
pick(1)       = 20
is_numeric(7) = 1
greet_name    = hello, ada
pick(9)       = 0 (code 1304 at line 73)
```

**It cross-compiles.** The emit step runs no shell, so the same two lines work
under the MinGW toolchain file with `VELO_EXECUTABLE` pointing at a **native**
velo (the compiler has to run on the build host) and `VELO_RUNTIME_LIBRARIES`
at the cross-built archives. Verified: `host.exe` under wine prints the block
above byte for byte.

One source per target. `--emit-lib` compiles one module — the file's stem is
the C symbol prefix and the header's identity — so several `.velo` files means
several calls, and each is an ordinary target to link.

