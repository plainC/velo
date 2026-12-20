<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
### Symbolic dimensions

A value parameter may be used as a **dimension** in a `Tensor` / `Array` shape
in the signature of the task that declares it (gitea #49 T4b). That is what
makes shape agreement a compile-time question:

```python
task matmul[M: int, K: int, N: int](a: Tensor[F32, [M, K]],
                                    b: Tensor[F32, [K, N]]) -> Tensor[F32, [M, N]]:
    """..."""
    ...

task main() -> int:
    """..."""
    a = Tensor[F32, [3, 2]]()
    b = Tensor[F32, [2, 4]]()
    c = matmul(a, b)           # M=3, K=2, N=4 — inferred; c is a [3, 4]
    d = matmul[3, 2, 4](a, b)  # the same instantiation, spelled out
    return int(c[2, 3] + d[2, 3])
```

- **Agreement is UNIFICATION, not a solver.** One variable used twice must take
  one extent. `K` names the inner dimension of both arguments, so a disagreement
  is a compile error naming the variable, both extents and both arguments:
  *"dimension 'K' of 'matmul' is 2 in argument 'a' (Tensor[F32, [M, K]]) but 3
  in argument 'b' (Tensor[F32, [K, N]]) — one dimension variable names one
  extent"*. There is no arithmetic on dimensions: `Tensor[F32, [M + 1]]` is not
  a shape this language can spell, and proving `M + 1 == N` is not something it
  tries to do.
- **Inference makes the bracket OPTIONAL, never PARTIAL.** Where every value
  parameter is named by some argument's shape, the call spells none of them.
  Where one is not — it is used only in the body, or only in a scalar parameter
  — the whole list is still required, and the message names the parameter that
  could not be inferred. There is no half-spelled bracket: that is T1's rule
  and it is unchanged.
- **A bracket and the shapes must AGREE.** Both may be given; if they disagree,
  neither wins silently and the error names both values.
- **`matmul(a, b)` and `matmul[3, 2, 4](a, b)` are ONE clone.** Clone identity
  keys on the folded value however it was arrived at, so the two spellings are
  one specialization and one emitted function.
- **Rank 1 too.** `Array[F32, N]` is the rank-1 spelling of the same type, so a
  dimension variable works there identically — `task pair[N: int](a: Array[I32,
  N], b: Array[I32, N])` requires two arguments of equal length.
- **The return shape resolves per instantiation.** `-> Tensor[F32, [M, N]]`
  called at `[3, 2] x [2, 4]` is a `Tensor[F32, [3, 4]]` in the caller, and
  flows into whatever the caller does with it — including another shaped call,
  which infers its own dimensions from it.
- **Everything stays STATIC.** An argument's extents are compile-time facts;
  there are no dynamic shapes, and a **dynamic** `Array[F32]` argument cannot
  bind a dimension (it gets its own message rather than a suggestion to spell
  the bracket, because a fixed parameter does not accept a dynamic argument
  under any spelling).
- **In the SIGNATURE only.** A dimension variable is a name in a shape of the
  declaring task's parameter and return types. Elsewhere the same name is what
  T1 already said it was — an ordinary `const` int per clone — so in the body
  `x: Array[F32, N]` is simply `Array[F32, 3]` in the clone at 3. A name in a
  shape that is not a value parameter of the enclosing task is refused with a
  message saying which kind of thing it is: a TYPE parameter, an unbound name,
  or a non-constant expression. Structs take no value parameters at all
  (DEC-49-T1-SPLIT), so a field's shape is always constants.

See `examples/matmul.velo`.

**Pattern matching** (`match`/`case`) tests a subject against patterns in order;
the first matching arm runs, and an unmatched subject falls through (Python-style,
no exhaustiveness requirement):

```python
match shape:
    case Circle(r):            # struct destructure: type check + bind fields
        return r * r
    case Rect(w, h):
        return w * h
    case 0 | 1 | 2:            # or-pattern
        return -1
    case n if n > 100:         # capture + guard
        return n
    case _:                    # wildcard
        return 0
```

The patterns are: **literal** (`case 1:`, `case "hi":`, `case None:`, an enum
value `case Color.RED:`, a negative number — matched by `==`), **capture** (a bare
name binds the subject; a name that is a type, or a member of the enum being
matched, is refused, since it would match anything: write `case A():`,
`case Color.RED:` or `case Pos as p:`), **wildcard** (`case _:`; an unguarded
capture, `_`, irrefutable tuple pattern or or-pattern with an irrefutable
alternative must be the last arm, or, over a
fallible subject, be followed only by error arms), **struct destructuring**
(`case Point(x, y):` — checks the subject's runtime struct type via its type tag,
then binds each field positionally; sub-patterns nest, so
`case Line(Point(x1, _), _):` works; against a value whose static type is
one concrete struct, a pattern naming a different struct can never match
and is a compile error outside generic code; so is one naming a struct that
is not a variant of a sum subject, or does not satisfy a protocol subject), **sequence patterns**
(`case [a, b]:` — a list/tuple of exactly that length, elements matched
positionally; `case []:` is the empty list; `case (a, b):` is the same pattern in tuple
spelling, `(p,)` a one-element pattern, and `(p)` plain grouping -- so
`case (5 | 6):` is an or-pattern, not the literal `11`), **mapping patterns**
(`case {"port": p}:` — a dict *containing* those keys, values matched;
`case {}:` matches any dict), **or-patterns** (`p | p | p`: each alternative
is a literal, a struct pattern, or, over a tuple subject, a tuple pattern of
literals, captures, struct patterns and `_` wildcards, nested tuples
included -- `case (1, "a") | (2, "b") | (3, "a"):`, `case (1, _) | (_, "b"):`,
`case Circle(_) | Square(_):`, `case Rect(0, _) | Rect(_, 0):`; alternatives
may bind names, the SAME set in every alternative, each at the SAME static
type (`case (x, 0) | (0, x):`, `case Circle(n) | Square(n):`; no join to a
wider type), and the arm, its guard and any lambda in them see the binding
from whichever alternative matched -- a name missing from one alternative or
bound at two types is an error that names it, as is a refinement pattern in
an alternative, a bare name as a whole alternative (it matches anything) or
any other shape (a mapping, say); a literal at a tuple position must be of
that position's type; a struct alternative follows the struct-pattern rule
on its own, so against a concrete struct subject one naming another struct
is an error, and in a generic clone it is dropped from the or. An or-arm
naming every variant of a sum is not total on its own: a `None` sum matches
none of them, as with separate variant arms, so it is total only beside an
unguarded `case None:`), and an optional **guard**
(`case p if cond:`, matched only when the guard is `True`). Bindings are available
in the guard and body (and, like a `for`-loop variable, persist after the match).
An arm binds its names only once its whole pattern matched: a pattern that
fails part-way (`case Rect(n, 0):` over `Rect(3, 5)`) binds nothing, so `n`
keeps the value it had. The guard runs after the binds, so a False guard
leaves them bound.
`_` is always the wildcard — it never binds, so it cannot be captured or referenced.
It is a statement, checked before both backends and pinned at parity. See
`examples/pattern_matching.velo`.

**Sum types (`type X = A | B`)** are the static way to give a value that is *one
of several struct types* a type — the nominal tagged union that replaces a
dynamically-typed `any`. A `type Shape = Circle | Rect` declares that a `Shape`
is a `Circle` or a `Rect`; a variant struct is assignable to the sum, and a
`match` over a sum-typed subject dispatches on the concrete variant and
destructures its fields:

```python
type Shape = Circle | Rect

task area(shape: Shape) -> int:
    match shape:
        case Circle(r): return r * r
        case Rect(w, h): return w * h
        case _: return 0          # None also fits a sum slot
```

Each variant must name a declared struct, bare or module-qualified
(`type Shape = Tri | shapes.Circle`, matched with `case shapes.Circle(r):`),
and a sum needs at least two variants.
A sum takes one decorator, `@derive[json]` (a tagged JSON form, see
"`@derive[json]`"); a refinement type takes none.
A sum value *is* its underlying struct at runtime (dispatched on the struct's
type tag), so the VM needs no special handling and the C backend
lowers it to a `{tag, obj}` tagged pointer. `match` arms are not yet restricted
to declared variants (a non-variant arm is dead), and there is no exhaustiveness
check — a sum `match` falls through like any other, **a complete one included**:
a sum slot is a nullable pointer, so a `None` subject matches no variant arm.
That is why the `area` above carries a `case _:` — see "Every path must return".
See `examples/pattern_matching.velo`.

A **container annotated with a sum** (or protocol) element type takes a
heterogeneous literal of its variants — the annotation drives the element type
past the variants' lack of a common type, which container-element invariance
otherwise reports as "no common type":

```python
shapes: List[Shape] = [Circle(1), Rect(2, 3)]   # also Dict[str, Shape], tuples
```

The bytecode VM runs these; the **C backend does not yet lower a container of a
sum/protocol** (a `{tag, obj}` element does not fit its 64-bit list slot), so
such a program is VM-only for now.

**Comprehensions** build a collection from an iterable in one expression, with an
optional filter: `[e for x in it]` (list), `{e for x in it}` (set), and
`{k: v for x in it}` (dict), each with an optional trailing `if cond`. The
iterable is any of the iterables above (list, tuple, range, string, set, or
dict); the loop variable is bound per element (like
a `for` loop) and typed from the element type — so `[p.x for p in points]` (a
`List[Point]`) resolves the field, and the result type flows from the element
expression (`[x * x for x in range(5)]` is a `List[int]`). The filter is a
`bool`. A set comprehension dedupes and a dict comprehension
keys by the `k` expression (both `int`/`str`/`bool`). Single `for` clause + single
`if` today (nested `for` clauses are a follow-up). See
`examples/comprehensions.velo`.

**A comprehension's loop variable is its own** (Python 3's rule, gitea
#626): it is visible in the element, the dict value and the filter, and
nowhere else -- not in the iterable (`[i for i in range(i)]` reads the
enclosing `i` in `range(i)`) and not after the comprehension. A task
local of the same spelling is neither read nor written by it: after `i =
1000; xs = [i * 2 for i in [1, 2]]`, `i` is still `1000` (and still an
`int`, whatever the loop variable's type). A nested comprehension's loop
variable shadows an outer one of the same name in its own element and
filter, and a lambda parameter shadows it in the lambda's body. (Until
0.1.2 the loop variable was written into the enclosing task's local on
both backends.)

**Structs** are named records of typed fields. Construct positionally
(`Point(3, 4)`, one argument per field, each checked against its field type)
or by field name after any positional ones (`Point(y=4, x=3)`: an unknown
or repeated field, a missing one without a default and a positional after a
keyword are refused; an omitted defaulted field takes its default, and one
skipped before a later keyword must have a literal or an enum-member default; arguments run
as written, so a pair written out of field order where the order can be
seen, an effect beside anything but a literal or a name, is refused, while
field reads such as `Rect(h=self.w, w=self.h)` are fine; bind such values
to names first; a keyword constructor is always a field construction,
never a derived-pair conversion), read (`p.x`) and mutate (`p.x = v`,
`p.x += v`) fields — mutable within a task,
Python-like reference semantics for an in-task alias. A field type may be another
struct (nested), including the **same struct** — self-referential and mutually
recursive struct types resolve (the checker collects all struct decls first), so
linked lists and trees work. A struct reference is **nullable**: `None` fits any
struct slot (field/param/return/local), which is what terminates a recursion
(`next: Node` = `None`); `n == None` (or `n is None`; `is not None` for `!=`,
sugar for the equality: `is` takes only `None` on its right) is the guard, and reading a field of a
`None` is a runtime error (Python-like). `P | None` (PEP 604, the one spelling of an optional
type: `Optional[P]` and `None | P` are refused) is the SAME type as `P`, so it
may be written in any annotation to say "this may be absent" (not yet as a
`@typeof(x) == ...` operand). A **scalar optional** (`int`, `float`,
`bool`, `char` or an enum payload: `n: int | None = None`) and a **pointer
optional** (`str`, `bytes`, `List`, `Dict`, `Set` or a uniform tuple
payload: `s: str | None = None`, whose None is the null pointer, so it costs
nothing) is a local, a parameter (`= None` defaults included), a return or a
struct field (a by-value one is a word pair in the struct, a pointer one the
pointer; a struct holding one crosses a spawn, an await and a channel like
its payload). It crosses a task boundary as its payload does: a spawn
argument or result, an `await`, a `select` capture, a task that parks with
one in its signature. A generic `T | None` takes its payload per
instantiation (`T | None` at a struct `P` is `P`; a T no optional takes,
such as a `Chan`, is refused where it is bound), a generic struct may be
instantiated at an optional (`b: Box[int | None] = Box(None)`), and
`int | None ! E` (any optional ok half) is a fallible optional. `T` and `None` flow
into it; it flows out to a `T` only where the checker has PROVED it present:
after `if n is not None:` (or the `else` of `if n is None:`), past an arm
that leaves (`if n is None: return 0`), on the right of
`n is not None and ...` / `n is None or ...`, in the matching arm of
`a if n is not None else b`, in a `while n is not None:` body, and after a
store of a `T`. A local or a parameter is proved, and so is a field
`p.a` when `p` is an immutable local bound to a fresh value
(`p = P(1, None)`; nothing in the task can store to its fields, so only
rebinding `p`, or a generator's `yield`, ends the proof). A field of a
parameter (`self` included) or of a `mut` name is not narrowed, since a
store may reach it between the test and the read: bind it first
(`v = p.a`, then test `v`). A struct pattern only captures an
optional field (`case P(v):`). There a read IS a `T` (`n + 1`, `len(s)`, `xs.append(1)`);
anywhere else `n + 1`, `n < 3`, `len(s)`, `s + "!"`, `xs[0]`, `for x in xs`,
`y: int = n` and `if n:` are compile errors that say so, so there is no
run-time unwrap fault. `==` / `!=` compare two optionals or an optional and
a `T` (both absent, or both present and equal; a container payload compares
only with `None` for now); `print`, `str(n)` and an f-string hole write the
payload or `None`; `@derive[str]` renders an optional field of a scalar or
`str` payload the same way, and `@derive[eq]` compares one as `==` does. A conditional may have a None
arm (`x: int | None = n if ok else None`). An empty literal takes its
element type through the optional (`xs: List[int] | None = []`). A List
element, a Dict value and a tuple position may be an optional
(`xs: List[int | None] = [1, None]`, `Dict[str, int | None]`,
`Tuple[str, int | None]`): an element read is the optional, tested like
any other, and `d.get(k)` without a default is `V | None` (one None when V
already takes None, so `k in d` tells a stored None from a missing key).
A channel carries one too (`c: Chan[int | None]`, `Chan[str | None, int |
None]`): `send(c, None)` is a value like any other (Python's sentinel
idiom), `recv(c)`, `for v in c` and an `ask` deliver the optional, and
close / drain behave as for any element.
A `match` takes one as its subject: `case None:` matches the absent value,
`case n:` after an unguarded `case None:` binds the payload (`n` is a
`T`), and every other arm (`case 0:`, `case "hi":`, `case [a, b]:`,
`case Pos as p:`, a guard) matches only a present value, tested against
its payload; `_`, or a capture before `case None:`, takes the whole
optional. A local subject is proved present in each arm that matches only
a present value. `case None:` beside every member of an enum payload makes
the match total (no `case _:` needed); without it, None falls through.
`None` may be one alternative of an or-pattern of literals (`case None | 0:`
takes None, so a later capture binds the payload). A literal or `None` may
test an optional struct field, tuple position or the ok value of
`T | None ! E` after every error's arm (`case P(None):`, `case (1, None):`);
it reads as a capture plus that `==` guard. Not in an error arm or an
or-pattern alternative.
A `str | None`, `bytes | None`, `int | None`, `bool | None`, `char | None`
or `enum | None` is a Set element and a Dict key: None is a key of its own
(`{None, "a"}`, `d[None] = 1`, `None in s`), equal only to None; a
`float | None` keys nothing, as a float does. Natively a Set or Dict keyed
by an int / bool / char / enum optional does not yet cross a task boundary
and its `popitem()` declines: the program declines to the VM. Not yet:
`==` / `in` over a container of non-scalar optionals,
`sum` / `join` over a container of optionals, `==` of a tuple with an
optional position, a by-value optional inside a container held in a tuple
position, a literal joining a T and a None where no annotation drives it
(a comprehension's element takes the annotation's, like a list literal's;
the C backend declines a bare `None` element and a dict comprehension's
driven value for now),
`case int(n):`, a struct or sequence pattern on an optional field or
position (capture it: `case P(v):`), a function value or lambda capture of one,
a heterogeneous tuple or a Chan / File / function payload; a `defer` body
tests an optional itself (it runs at scope exit)
(docs/optional-design.md). Field access is resolved to an index by
the checker (which annotates the AST), so it requires a statically-known struct
type; struct types are nominal and invariant. A field is also reachable **by
position**: for a CONSTANT integer index (negative counts from the end, as a
tuple's does), `p[i]` is exactly the field read `p.f(i)` — the checker
rewrites the index expression into the ordinary field-access node both
backends already lower, so no gate or emitter learns anything new (gitea #66:
named tuples are declined as a separate feature — a struct already IS one,
missing only this). A struct that defines `__getitem__` keeps dispatching
`p[i]` there instead (a user method wins over the sugar); otherwise a
*variable* index is a compile error naming the fix — field access is resolved
to an index by the checker (above), so it needs a compile-time-constant
position; a uniform tuple falls back to its one element type when its index is
variable, but a struct has no such uniform fallback to fall back to. The
projection is READ only — `p[0] = v` is still a compile error; write through
the name, `p.x = v`. A struct is a per-run pooled heap
value; it may **cross a `spawn` boundary** (copy-on-write, below)
but not be a top-level result. Not yet
checked/supported: the `for v: T` element annotation, user-defined generics
(`task f[T]` / `struct Box[T]`), and a `shared` keyword for concurrent mutable
structs.

**Copy-on-write across a task boundary.** A struct/list/dict/set argument may be
passed to a spawned task. It is **shared read-only** — safe
because the parent parks and joins the child before freeing its pool — and
**copied lazily**: only when the child *mutates* it (`append`/`add`/`x[i]=v`/
`obj.f=v`) is its object graph deep-copied into the child's own pool (cycle- and
shared-substructure-safe) and the mutation redirected to that private copy. So a
child's mutation never escapes back to the parent (share-nothing, Erlang-style
message copy), and a child that only reads pays no copy. This is the general
principle — copy when a borrowed value would be *modified* or would *outlive its
owner* — applied to **both** directions: an argument (shared read-only, copied
on the child's first mutation) and a **result** — a spawned task may `return` a
struct/list/dict/set, which is deep-copied out of the child's about-to-be-freed
pool into the awaiting parent's pool (copy *on escape*: the value would outlive
its owner). The one thing still rejected is a compound *top-level* result (a
`main` returning one to the C host, which has no pool). It is a VM feature.
Note the copy is per-binding: inside
a child, two locals aliasing one *foreign* compound fork into independent copies
on first mutation (unlike the within-task Python-alias semantics above) — sound,
since a foreign value is shared read-only until copied.

**Strings** (`str`) are immutable text values: literals `"…"` with backslash
escapes (`\n` `\t` `\r` `\"` `\\` `\'`, `\xHH` — exactly two hex digits, either case, the CODE POINT U+0000-U+00FF as in Python: `\x41` is `A`, `\xe9` is `é` (its two-byte UTF-8 sequence, so a str stays valid UTF-8; a raw byte is a `bytes` literal's `\xff`), gitea #662, #496 — and `\{` `\}` in an f-string; any other escape is a compile error, gitea #484), `+`
concatenation, `==`/`!=` comparison, **ordering** `< <= > >=`
(byte-lexicographic — a shared prefix sorts the shorter string first, and bytes
are unsigned so `"Apple" < "apple"`), `len()`, **indexing** `s[i]` (yielding
a 1-character string; a negative `i` counts from the end), and **iteration**
(`for c in s` yields each character). `s * n` repeats a str, `n` an int: a
count of 0 or below gives `""`, and a result that does not fit is the
out-of-memory fault. `-` is not defined for strings and bytes do not repeat.
`s += t` on a str name is `s = s + t` (a field or element target keeps the numeric rule), and a
loop of either costs linear time and memory: appends share a buffer, and no
older value sees it. A string is a per-run pooled value (immutable, so
aliasing is harmless), and — like a list — cannot be a top-level result. The
Python string methods are **methods** — `s.upper()`, `s.lower()`, `s.strip()`,
`s.find(sub)` (byte index or `-1`), `s.replace(old, new)`, `s.startswith(p)`,
`s.endswith(p)` (`p` a `str`, or ANY tuple of `str` such as `("a", "b")`, a name or
a call: it is evaluated once and the answer is whether any member matches),
`s.partition(sep)` and `s.rpartition(sep)` (a `Tuple[str, str, str]`: the text
before the first / last `sep`, `sep`, the text after; `(s, "", "")` /
`("", "", s)` when it is absent; an empty `sep` is a compile error for a literal
and a fault otherwise; both and the tuple form of the affixes call private
prelude helpers), `sep.join(xs: List[str])` (linear; `"".join`
concatenates; a `List[char]` bridges with `[str(c) for c in cs]` — bind the
comprehension to a local first, an inline one as a call argument still
declines natively), `s.split(sep) -> List[str]` and
`s.splitlines() -> List[str]` (gitea #55 S2/DEC-HTTP-8) — resolved on the
receiver's static type and lowered to the same
native the free `upper(s)` used to be (no dynamic dispatch). `split`/
`splitlines` follow Python semantics: consecutive/leading/trailing
separators in `split` yield empty elements (`",a,".split(",")` is
`["", "a", ""]`, `"".split(",")` is `[""]`); `splitlines` splits on `\n`,
`\r\n` and a lone `\r` with **no trailing empty element** after a final
newline. `split`'s `sep` must be non-empty: a **literal** `""` is a
compile error, a **dynamic** (non-literal) one that turns out empty at
runtime **FAULTS** — a bad-argument-value mistake decided the way
`sock_read`'s bad `max` is, never a checked `!` union (see the raw-stream
socket section and `docs/lang/naming.md` R32). `replace`'s `old` follows
the same rule (gitea #533, DEC-533-7): `s.replace("", x)` is a compile
error, and a dynamic `old` that turns out empty faults `replace(): the old
string must not be empty` (before 0.1.2 it returned `s` unchanged; Python
inserts `x` between every character, which would split a UTF-8
character). Python's zero-argument
whitespace-splitting `split()` form is **out of scope** — `split` here
always takes an explicit separator.

More str methods (gitea #1271), all byte-offset and **ASCII-only** like
`upper()`/`lower()` (a byte >= 0x80 is never cased and is in no class):
`s.lstrip([chars])`, `s.rstrip([chars])` and `s.strip([chars])` (no `chars`
is the whitespace set; `chars` is a SET of characters, read as UTF-8, so a
multi-byte character is removed whole); `s.rfind(sub)` (the last byte index
or `-1`; the empty `sub` is `len(s)`); `s.count(sub)` (non-overlapping; the
empty `sub` counts `len(s) + 1`); `s.index(sub)` and `s.rindex(sub)`, which
are `find`/`rfind` that **fault** with `substring not found` on a miss (Python's
ValueError); `s.removeprefix(p)` and `s.removesuffix(p)`;
`s.title()` (the first letter of each run of ASCII letters upper, the rest
lower: `"they're"` is `"They'Re"`, as in Python), `s.capitalize()` (the
first byte upper, the rest lower) and `s.swapcase()`; and `s.islower()` /
`s.isupper()` (at least one cased byte, none of the other case). Offsets and counts are bytes, so `"é".count("")` is 3 (Python: 2) and
`"Ünï".swapcase()` is `"ÜNï"`. A user task
or local named `count`, `index` or `title` is still an ordinary name.

Batch B (gitea #1271): `s.find(sub, start)` (a negative `start` counts from
the end, the answer is an index into `s`, `-1` when `start` is past the end);
`s.replace(old, new, count)` (a negative `count` replaces all, `0` none; an
empty `old` still faults); `s.ljust(width[, fill])`, `s.rjust(...)` and
`s.center(...)` pad to `width` **characters** (UTF-8 code points, as Python)
with the one-character `fill`, a `str` or a `char` (default a space; a `str` of
any other length faults with `the fill character must be exactly one
character`; `center` puts the odd pad
on the left when the width is odd, as CPython does); `s.zfill(width)` (zeros
after a leading `+`/`-`); `s.split(sep, maxsplit)` and `s.rsplit(sep[,
maxsplit])` (at most `maxsplit` separators are taken, from the right for
`rsplit`; negative takes all; the empty separator is refused or faults as for
`split`); and `n * s`, the same as `s * n`, the operands evaluated left to
right. `len(s)`, `ord`,
and `chr` stay **free functions** (see the API-shape decision, backlog #29);
substring containment is the **`sub in s`** operator (the old `contains(s, sub)`
is removed). Strings are UTF-8 bytes, and **`s[a:b]` slicing** (byte-offset,
Python-clamping) is supported — see the f-string section above.

**The byte/codepoint two-level rule.** A `str` is **UTF-8 bytes** and every
`str` operation is byte-level: `len` counts bytes, `s[i]` yields a 1-byte
string, `for c in s` iterates bytes, `find` returns a byte index, slicing
takes byte offsets (and can split a multi-byte character — by design; an
ASCII scanner like veloscan is exactly a byte tool). The **codepoint level**
is the `char` type, reached explicitly: `s.chars()` decodes the whole string
to `List[char]` (the ONE decoder both backends share), `str(c)` encodes one
`char` back to its UTF-8 bytes, `int(c)` is the code point, `char(n)` builds
a `char` from a code point (fallible — validates the scalar range). At the
byte level, **`ord(s)`/`chr(n)` are the BYTE pair** — `ord` reads a 1-byte
string as its byte value 0..255 and `chr` builds a 1-byte string from one —
which is exactly what binary/wire data wants under str-as-bytes; a `chr`
byte ≥ 0x80 is NOT valid UTF-8 on its own, and `chars()` on such a string
reports it (that is the two levels being honest, not a bug). Case mapping
(`upper`/`lower`) and the classification methods are **ASCII-only, by
explicit tables** — locale-independent and deterministic on both backends.
Case mapping passes bytes ≥ 0x80 through unchanged; classification answers
`False` for them. Codepoint-aware text operations beyond
this (case mapping past ASCII, normalization) belong to a future `utf8`
module (backlog #43, tag `utf8-module`).

**Chars** (`char`) are Unicode **scalar values** (code points), a distinct
static type, int-represented at runtime. Literals are single-quoted —
`'A'`, `'é'`, `'😀'`, `'\n'`, `'\''` — exactly one code point (a parse
error otherwise; escapes are the string set plus `\'`, so `'\x1b'` is ESC and `'\xff'` is `'ÿ'` (U+00FF, `int` 255; `\xHH` is the code point U+00HH); any other is a compile error, gitea #495). Build one from a
code point with `char(n)` (fallible: `0..0x10FFFF`, surrogates excluded);
convert with `int(c)` (the code point, infallible) and `str(c)` (the UTF-8
encoding, 1-4 bytes); decode a string with `s.chars() -> List[char]`
(a string-LITERAL receiver is validated at compile time and stays plain
`List[char]`; a RUNTIME receiver returns `List[char] ! ValueError` — match
it or propagate with `!`; the union's native lowering is backlog #44).
Chars compare only with chars (`==`/`!=` and
ordering by code point; `char == int` is a type error) and have **no
arithmetic**. The four classification methods `c.isdigit()`/`isalpha()`/
`isalnum()`/`isspace()` are ASCII-guarded (a non-ASCII code point answers
false) and share one implementation with the str methods of the same name.
A `char` may be a `Set` element, a dict key, a `match` literal pattern, a
`hash()` operand, and `main`'s return type (printed as its UTF-8 encoding; the
exit status is its code point masked to 8 bits).

**Bytes** (`bytes`, gitea #356) is an immutable byte buffer — a distinct
static type from `str`, sharing `str`'s representation and lifetime rules
(a per-run pooled value on the VM, arena-allocated natively; like `str`, it
cannot be a top-level result) but never implicitly converted to or from it:
`+`, `==`, assignment, a container element, a dict key, a `match` literal
pattern — every crossing between `str` and `bytes` is a compile-time type
error, and so is every `str` method called on a `bytes` receiver (`bytes has
no method upper() — decode() first`). The literal is `b"…"`, an ASCII-only
body (a source byte ≥ 0x80 inside the quotes is a parse error — spell it as
`\xHH`) with escapes `\n \t \r \0 \\ \" \xHH` (exactly two hex digits; here `\xHH` is a BYTE, so `b"\xff"` is the one byte 255 -- in a `str` or `char` literal `\xHH` is the code point U+00HH instead, `"\xff"` being `"ÿ"`, two UTF-8 bytes); any
other backslash escape is a parse error — `str` is now equally strict
(gitea #484), and a byte string has a wider set; because a byte string has no "probably meant the letter" reading for an
escape it doesn't recognise. There is no triple-quoted or raw (`rb"…"`) form.

```python
b = b"hi\x00\xff"
print(len(b))                      # 4
print(b)                           # b"hi\x00\xff"  -- print/nested render show the repr
print(b + b"!")                    # b"hi\x00\xff!"
print(b == b"hi\x00\xff")          # True
print(b < b"hj")                   # True -- unsigned byte-lexicographic, like str
print(b[0])                        # 104  -- indexing yields an int 0..255, never a 1-byte bytes
print(b[-1])                       # 255
print(b[1:3])                      # b"i\x00"  -- slicing yields bytes
total = 0
for x in b:                        # iteration yields int, one byte at a time
    total = total + x
print(total)                       # 464
print(104 in b"hi")                # True -- int in bytes: byte membership
print(b"hi" in b"ohio")            # True -- bytes in bytes: subsequence
print(hash(b"abc") == hash("abc")) # True -- same bytes, same hash as the equivalent str
```

Out of range indexing/slicing faults exactly like `str`'s own (`index out of
range`, a dynamic zero step `s[a:b:0]` raises); `-`/`*` are not defined, `bytes`
is not truthy-testable (`if b:` needs an explicit predicate — the hint is
`len(b) > 0`, the same one every CONTAINER gets, not `str`'s own `x != ""`).
`bytes` may be a `Set`/`Dict`/`List`/`Tuple` element and a dict key (by
value, like `str`), and
an f-string hole `{b}` is a compile error (f-strings interpolate through
`str()`, which `bytes` refuses — use `print(b)` to see one).

**Construction and conversion.** `s.encode() -> bytes` and `b.decode() -> str
! ValueError` are the bridges between the two types; there is no encoding
argument on either (velo strings ARE UTF-8 bytes already). `encode()` is the
identity — the same underlying bytes, never fails. `decode()` validates
UTF-8: a **literal** `bytes` receiver is checked at compile time (valid UTF-8
→ a plain, infallible `str`; invalid → a compile error naming the literal),
and a **runtime** receiver returns the union, matched against `ValueError`
whose `code` is the byte offset of the first malformed sequence:

```python
e = "hé".encode()
print(len(e))              # 3

match e.decode():
    case ValueError(text, code):
        print(text)
    case text:
        print(text)         # hé  -- a valid round trip

bad = bytes([255])            # a RUNTIME bytes value -- a literal b"\xff".decode()
match bad.decode():           # would instead be a COMPILE error (checked at compile time)
    case ValueError(text, code):
        print(text)          # invalid UTF-8
        print(code)           # 0  -- the offset of the bad byte
    case text:
        print(text)
```

`bytes(xs: List[int]) -> bytes` copies a list of byte values, each checked
0..255 at run time (`bytes([256])` **faults** `bytes() needs byte values
0..255`; a literal list element outside that range, like `bytes([-1])`, is a
**compile** error instead, the same literal-decidability discipline
`int("42")` and `chars()` follow). `bytes(a: Array[U8]) -> bytes` is the
exact twin of the existing `str(Array[U8])` — a byte copy, bound to rank 1 and
`U8`, that also copies through a slice or a strided view:

```python
print(bytes([104, 105]) == b"hi")      # True

mut a = Array[U8, 2]()
a[0] = 104
a[1] = 105
print(bytes(a))                          # b"hi"
```

`b.hex() -> str` renders lowercase hex with no separators (`""` for the empty
bytes), never fails; `fromhex` is not in part 1.

**`match` literal patterns.** `case b"…":` works exactly like a `str`
literal pattern (the two share `str`'s pattern machinery at run time), so a
protocol frame can be matched directly:

```python
match b"GET ":
    case b"GET ":
        print("get")
    case _:
        print("other")
```

**Byte-typed socket/TLS I/O** — `sock_read_bytes`, `sock_write_bytes`,
`read_tls_bytes`, `write_tls_bytes` — are the `bytes`-returning/-accepting
twins of `sock_read`/`sock_write`/`read_tls`/`write_tls`, each taking the
same optional `timeout=<duration>` keyword; see the raw-stream socket and
TLS sections below for the full semantics (a partial read is normal, `b""`
is a clean peer close, a closed own socket faults) — only the byte-typed
result differs.

**Not yet provided** (gitea #123, part 2): binary file I/O, endian
pack/unpack, `fromhex`, a mutable byte buffer (`Array[U8]` is the mutable
byte block for now; `bytes(a)`/`Array[U8](b)`-style round trips are the
bridge). Framed `sock_send`/`sock_recv` `bytes` twins (velo-to-velo framing)
are likewise out of part 1 — nothing in the language needs them yet.

**Conversions** `str(x)` / `int(x)` / `float(x)` convert between the scalar
kinds: `str` renders any of int/float/bool/None/str as text; `int`/`float`
accept a number, a bool, or a string they parse (a non-numeric string is a
runtime error). A future has no scalar conversion (a compile-time error).

`str(xs)` of a **List, Set or Dict** (or a `List | None` and the like) is the
text `print(xs)` writes for it, from the one render walker on both backends:
`[1, 2]`, `["a", "b"]` (strs quoted), `{"k": 1}`, `{1, 2}`, `None` for an absent
optional, a struct through its `__str__` or the opaque `#Name`. So an f-string
hole of one and an `@derive[str]` field of one work. A container holding a
fallible `T ! E` value, an `@extern` handle or an `Array` has no text (`str()`
is stricter than `print` about an `Array`, refusing it at any depth). A
top-level tuple is not covered yet.

`str(x)` of a **sum** value (`type Item = Num | Name`) is likewise the text
`print(x)` writes: the held variant's `__str__` (hand-written or
`@derive[str]`), else its opaque `#Name`, and `None` for a None sum; so an
f-string hole of one and an `@derive[str]` field of one work too (gitea #1663).

`str` takes ONE non-scalar besides a struct: a rank-1 **`Array[U8]`**, and
there it is not a rendering but a **byte copy** (gitea #126). velo's `str` is
already a length-counted, binary-tolerant byte buffer (the byte/codepoint rule
below), so `str(bytes)` hands back exactly those bytes — embedded NULs
included, no separators, no per-element formatting — which is what turns a
buffer a C function filled (an `@extern` `Array[U8]` parameter, an
`SSL_read`) into an ordinary velo string. Bound to `U8` and rank 1 on purpose:
`str(Array[F32])` would have to MEAN a rendering, and the one thing it must
not do is quietly reinterpret four float bytes as four characters. Slice to
bound what is copied — `str(buf[0:n])` is the first `n` bytes, which is how a
read that delivered `n` of a larger buffer is spelled. A STRIDED view is copied
THROUGH its strides (`str(b.slice[0, 8, 2]())` is every second byte, in order),
not refused: a read has a correct value, and answering `""` was a silent wrong
answer. Only the `@extern` boundary refuses one, and it must — there a bare
pointer and a length are a promise about memory a strided view cannot keep.
THE REVERSE
DIRECTION IS NOT HERE: `Array[U8](s)` is a constructor whose argument is not
an extent, needs its own lowering on both backends, and is gitea #128's — for
now, write the bytes into a `mut Array[U8]` with `ord()`, which is an ordinary
O(n) loop rather than a workaround (`examples/tls_echo.velo`'s `fill`).

**Native builtins.** `len`, the conversions, and the numeric builtins are rows
in a C function registry (`native.h`/`native.c`), not bespoke opcodes: the
compiler resolves a call to a table index and emits a single `CALL_NATIVE`, and
the VM invokes that C function through the table while the checker reads the
row's argument/return descriptor (so they agree by construction). Adding a
builtin is one table row + a small C wrapper — no lexer/parser/opcode/checker
change.

**libm is not in that table** — it is the [`math`](ref-11-where-it-s-going-the-vision-condense.md#the-standard-library)
standard-library module, velo source bound to libm by module-scoped `@native`
rows. What stayed is
what a C signature cannot express: `abs`/`min`/`max` are variadic and/or
int-or-float and preserve the argument's numeric kind, and `round` returns an
`int` rounding half-to-even (C's `rint`, not a libm rename). Because `min`/`max`
preserve the argument kind, their arguments must be the **same** numeric type —
`min(1, 2)` is `int`, `min(1.0, 2.0)` is `float`, but a **mixed** `min(1, 2.5)`
is a **compile error** (its result would be an int at runtime yet a float by
type; write `min(float(a), b)` to opt into a float compare). The constants went
to the module too, as `const` declarations spelled `pi`/`e`, once a module could
hold a value at all. So `sqrt(2.0)` and `pi` both need `from math import …` (or
the dotted `math.sqrt`/`math.pi`).

A bare one is an error either way, but how helpful it is depends on whether the
program imports `math` at all. Already importing it, the error names the fix
(`'pi' is not imported …`). Importing nothing from it — which is exactly the
case for code written against the old builtins — the module is never loaded, so
there is nothing to notice the near-miss and it reads `unbound name 'pi'`. Same
as a bare `sqrt` has always read.

This is a retired **fork**, worth knowing if you read older code: `sqrt` and
friends were once *both* a native row and a math binding, so which one a bare
`sqrt()` meant depended on whether anything upstream had imported `math`. Both
compute the same double, so nothing ever failed — the reason to remove it rather
than let it sit. One consequence: a native row's argument rule is looser than
the language's own, accepting a `bool` as `0`/`1`, so `sqrt(True)` used to
type-check and no longer does (`abs(True)` still does). `sqrt(2)` is unaffected
— an `int` widens to `float` at any call.

**Input (`open` / `read` / `stdin`).** File and standard-input reading is
cooperative. `open(path)` returns **`File ! IoError`** (a missing path is an
expected error — propagate with `!` in a fallible task or `match` it, see
§Errors); `read(f)` reads the whole remaining
content as a `str`, `read(f, n)` at most `n` bytes (a chunk, `""` only at EOF;
a short read is normal, `n <= 0` is a fault; memory stays one chunk however
large the stream), `readline(f)` one line WITH its trailing `\n` as Python does (`"\n"` for a
blank line, `""` only at EOF; on Windows a CRLF end reads as `"\n"`),
and `lines(f)` the whole file split into a `List[str]`; `close(f)` releases the
fd. `stdin()` is a `File` over the task's standard input. On the bytecode VM a read that
would block **parks the task on the fd** (`VELO_TASK_IO_WAIT`) so other tasks run
— reusing the `velo_file_reader_t` primitive (`velo/file.h`); a regular file
never blocks (it reads in one pass), so the cooperative shape matters for
`stdin` / pipes. Files work on Windows too, as
byte streams: `write` puts its bytes as they are, to a file, a pipe or the
process's stdout and stderr, which are in binary mode there. Text is
`print`'s: on Windows it writes each `\n` as `\r\n` itself, wherever the line
goes, as Python's text mode does, and a line reader (`readline`,
`for line in f`, `lines`) drops the `\r` of a CRLF end (`readline` keeps the
`\n`). A Windows file or
stdin read cannot park, so it blocks the thread: for a regular file that is
invisible, and on `stdin` it means the read waits for the writer to CLOSE
rather than waking per line. A `pipe()` there is a socket, and parks. See
`examples/read_input.velo`.

**Moving in a File (`fs.seek` / `fs.tell`).** The `fs` module (`import fs`)
holds the file operations beyond the stream builtins, as free functions over
a `File` (docs/file-api-design.md). `fs.seek(f, pos) -> None ! IoError` moves
`f` to `pos` bytes from the start (an absolute position: relative is
`fs.seek(f, fs.tell(f) + n)`, from the end `fs.seek(f, size - n)`); the next
read or write happens there, and past the end is allowed. `fs.tell(f) -> int`
is the offset of the next read or write. A File with no position (a pipe, a
terminal) answers `IoError` code 1410 from `seek`, and its `tell` counts the
bytes read or written so far through that File (a `stdout()` File does not
count what `print` wrote to the same stream). A negative `pos`, a seek on an `"a"` File (its
writes always land at the end) and either call on a closed File fault; the
fault names its line in the `fs` module (`<fs>:L:C`), not the caller's.

```python
f = open("app.log") !
fs.seek(f, max(0, path.size(path.make("app.log"))! - 65536)) !
for line in f:                     # the last 64 KiB
    print(line)
```

**Why an open failed (`fs.error_kind`).** An `IoError`'s `code` says why:
1403 not found, 1404 permission, 1405 exists (`"x"`), 1406 not a directory
(a path component), 1407 is a directory, 1408 not empty, 1409 no space,
1410 not seekable, 1402 the `--file-root` sandbox, and 1400 every other open
failure. `fs.error_kind(e) -> fs.ErrorKind` names it (`NOT_FOUND PERMISSION
EXISTS NOT_DIR IS_DIR NOT_EMPTY NO_SPACE NOT_SEEKABLE SANDBOX OTHER`), so a
program never spells a number:

```python
match open(p):
    case IoError(q, code):
        if fs.error_kind(IoError(q, code)) == fs.ErrorKind.NOT_FOUND:
            print("no such file", q)
    case f:
        ...
```

Compare against a kind, never a number. Windows reports a path through a
file (`a.txt/x`) as `NOT_FOUND`, the C runtime's answer.

**Reading and writing one File (`"r+" "w+" "x+" "a+"`).** A `+` mode opens
for both: `"r+"` an existing file, unchanged; `"w+"` creates or truncates;
`"x+"` creates a new one (`perm=` as for `"x"`); `"a+"` creates or opens,
reads from anywhere (the offset starts at 0 and `fs.seek` moves it) and
appends every write. Reads and writes share one offset: a write lands where
the reads stopped (what the reader had buffered ahead is given back first),
and a read after a write sees it. `fs.read_at(f, pos, n) -> str ! IoError`
reads up to `n` bytes at `pos` (`""` at or past the end, at most 1 MiB a
call) and `fs.write_at(f, pos, data) -> None ! IoError` writes all of
`data` at `pos`; neither moves the File's offset. `n <= 0`, a negative
`pos`, `read_at` on a write-only File, `write_at` on a read-only one or on an
`"a"`/`"a+"` File (whose writes always land at the end), and either on a
closed File fault; a pipe answers `IoError` 1410. Windows has no
positional read or write, so these save the offset, move it and put it back.

```python
db = open("index.db", "r+") !
hdr: str = fs.read_at(db, 0, 64) !
fs.write_at(db, 4096, page) !
```

**What a path names (`fs.stat`, `fs.stat_file`).** `fs.stat(p, follow=True)
-> fs.Stat ! IoError` answers in one call what `p` names: `kind` (an
`fs.FileType`: `FILE DIR SYMLINK OTHER`), `size` in bytes, `modified_ns`
(nanoseconds since the Unix epoch) and `perm` (the permission bits, `0o644`).
`follow=False` reports a symbolic link itself instead of what it points at;
only then is `kind` `SYMLINK`. A missing path is `IoError` 1403, a component
that is a file 1406, and under `--file-root` a path outside the root 1402
(`SANDBOX`), where the `path` module's predicates answer "absent".
`fs.stat_file(f)` asks the same of an open File (`fstat`): a pipe or a
terminal is `OTHER`, and a closed File faults. Windows reports `perm` as
`0o444` or `0o666` (plus `0o111` for a directory) and a directory's `size`
as 0, and treats every reparse point as a link; under a root it refuses to
follow one.

```python
st = fs.stat("app.log") !
if st.kind == fs.FileType.FILE and st.size > 1 << 20:
    print("rotate: last written", st.modified_ns // 1000000000)
```

**What a directory holds (`fs.list_dir`).** `fs.list_dir(p) ->
List[fs.Entry] ! IoError` answers every name in the directory `p` except `.`
and `..`, sorted by name bytes, so the order is the same on every filesystem,
platform and backend. There is no cap. An `Entry` is `name` and `kind`, the
entry's own `fs.FileType`: a link is `SYMLINK`, whatever it points at. A
missing directory is 1403, a file 1406, and under `--file-root` a directory
outside the root 1402.

```python
es = fs.list_dir("logs") !
for e in es:
    if e.kind == fs.FileType.FILE:
        print(e.name)
```

**Making, moving and removing (`fs.make_dir` and the rest).** Each answers
`None ! IoError`:

- `fs.make_dir(p, parents=False, perm=0o755)`: an existing `p` is 1405
  (EXISTS), a missing parent 1403; `parents=True` makes every missing
  ancestor and succeeds when `p` is already a directory. `perm` is less the
  umask, and outside `0o0..0o777` it faults.
- `fs.remove_dir(p)`: only an empty directory (1408 NOT_EMPTY otherwise, 1406
  for a file or a link).
- `fs.remove_file(p)`: a file, or a link itself, never its target (1407 for a
  directory).
- `fs.rename(src, dst)`: replaces an existing `dst`; across file systems it is
  1400 and moves nothing (it never copies).
- `fs.copy_file(src, dst)`: `src`'s bytes and permission bits into `dst`,
  created or replaced; a directory `src` is 1407, a device or a FIFO 1400, as
  is a copy onto itself.

The IoError of `rename` and `copy_file` names the path that failed. Under
`--file-root`, either path outside the root is 1402, and a link at the end of
a path is acted on, not followed (except by `copy_file`, which opens both
ends as `open` does, following a link that stays inside the root). On Windows
a file another handle holds open, or a read-only one, cannot be removed
(1404), and `rename` cannot replace a directory (1404). A cancelled call may
still have done its work (a cancelled `copy_file` runs to its end).

```python
fs.make_dir("out/logs", parents=True) !
fs.copy_file("app.log", "out/logs/app.log") !
fs.remove_file("app.log") !
```

**A whole file in one call (`fs.read_file`, `fs.write_file`,
`fs.append_file`).** `fs.read_file(p) -> str ! IoError` answers every byte
of the file `p` (no cap: it must fit in memory); a missing file is 1403, a
directory 1407. `fs.write_file(p, data, perm=0o644, atomic=True) -> None !
IoError` makes `data` the whole of `p`: by default it writes a temporary
`.<name>.<random>.tmp` beside `p`, syncs it and renames it over `p`, so a
reader sees the old content or the new, never part, and a write that fails
leaves `p` as it was and no temporary (a process killed mid-write may leave
one). It is atomic, not durable: the directory is not synced, so after a
power loss the rename may not have happened. The rename replaces a link at `p`
rather than writing through it, and a device or a FIFO is refused (1400);
`atomic=False` truncates `p` and writes in place, which is what those (and a
hard-linked file) need. A new file gets `perm` (less the umask), a replaced
one keeps its own. `fs.append_file(p, data) -> None ! IoError` writes at the
end, making `p` (`0o644`) when it is absent. A directory is 1407 for each, a
`perm` outside `0o0..0o777` faults, and under `--file-root` a path outside
the root is 1402. On Windows only `perm`'s owner-write bit counts (without
it the file is read-only) and a read-only file cannot be replaced (1404). A
cancelled `write_file` or `append_file` may still have written; an atomic
one leaves the old content or the new.

```python
cfg = fs.read_file("app.conf") !
fs.write_file("app.conf", cfg + "verbose = 1\n") !
fs.append_file("app.log", "started\n") !
```

**A whole tree (`fs.walk`, `fs.glob`, `fs.remove_tree`).** `fs.walk(p) ->
List[fs.Entry] ! IoError` answers every entry beneath the directory `p` in one
list, pre-order (a directory before what it holds) and sorted by name bytes
within each directory, each `name` relative to `p` and joined by `/` on every
platform; a link is `SYMLINK` and is never entered, and a directory beneath
`p` that cannot be read fails the whole walk. `fs.glob(pattern) -> List[str] !
IoError` answers the matching paths, sorted: in each `/`-separated name `*`
matches any run of bytes, `?` one byte, `[abc]`, `[a-z]` and `[!abc]` one
byte of a set, none of them a leading `.` (write `.*`), and `**` as a whole
name zero or more directories that are not hidden. The leading names with no
wildcard are where the search starts (`src/**/*.c` reads only `src`), a
pattern ending in `/` matches directories, no match is an empty list, and
there are no braces, no `~` and no escape (`[*]` is a literal `*`).
`path.fullmatch(pattern, name) -> bool` is the same matcher alone, without
the disk: it answers whether the whole of `name` matches, component by
component (`path.fullmatch("src/**/*.c", "src/a/b.c")`), so a program
filters a `list_dir` or a `walk` it already holds. A trailing `**` takes
zero names too, so `src/**` matches `src`, which `glob` never lists; on
Windows a `\` in a pattern is a separator, as in a name.
`fs.remove_tree(p) -> None ! IoError` removes the directory `p` and
everything beneath it and never follows a link: one inside the tree is
removed as itself, its target untouched (POSIX enters each directory with
`openat` `O_NOFOLLOW` under its parent, so one swapped for a link mid-call is
not followed either; Windows walks by path, and a junction swapped in for a
directory in the instant between its check and its listing is followed). `p` a file or a link is 1406, a missing `p` 1403, and
`.`, `..` or a file system's root 1400; the first failure stops it, and what
was removed stays removed. Windows removes a junction without entering it and
clears a read-only file's attribute first. Under `--file-root` a path outside
the root is 1402 for each. Each is one call on a helper under the file latch,
and a cancelled `walk` or `remove_tree` stops at its next step.

```python
fs.remove_tree("build/out") !
for e in fs.walk("src") !:
    print(e.name)                  # "lang", "lang/parser.c", ...
for p in fs.glob("tests/**/*.velo") !:
    print(p)
```

**Locking a file (`fs.lock`, `fs.try_lock`, `fs.unlock`).** `fs.lock(f,
shared=False) -> None ! IoError` takes an ADVISORY lock on the whole file
`f` names, exclusive unless `shared=True`, and waits for it;
`fs.try_lock(f, shared=False) -> bool ! IoError` answers `False` at once
when another holder has a conflicting one; `fs.unlock(f)` drops it, and so
does `close(f)`. The lock belongs to the open File, not to the program: two
Files on one path exclude each other. It binds only programs that lock too
(POSIX `flock`; on Windows a lock on one byte far past any data, so it
blocks no read or write). A lock already held converts between shared and
exclusive, but not atomically: a `try_lock` that answers `False` there
leaves the File holding none. Only a File from `open()` locks (IoError
1400 otherwise). `lock` waits by a try, then a sleep of 1 ms
doubling to 50 ms, so the task parks (a cancel or a deadline ends it at
once), no helper thread is held, and waiters are not served in order.

```python
f = open(".board.lock", "w") !
fs.lock(f) !
...
fs.unlock(f) !
```

**Mapping a file (`fs.map_file`, `fs.unmap`).** `fs.map_file(f,
writable=False) -> None ! IoError` maps the whole file `f` names, at its
size now, shared with every program that maps it. While it is mapped,
`fs.read_at` and `fs.write_at` wholly inside the mapped length copy
through the mapping on the task's own thread (a page fault blocks the
thread; the call never parks) and every other call takes the descriptor
path, so no answer changes: mapping is an accelerator. `writable=True`
needs a read-write File (`"r+"`, `"w+"`) and makes `write_at` store into
the mapping; `fs.sync(f)` then writes it back. Mapping again drops the old
mapping and picks up a new size; an empty file maps nothing; `fs.unmap(f)`,
`close(f)` and the File's release drop it. A file another program
truncates under the mapping answers IoError 1400 (kind OTHER) where a call
touches the lost part past the last page the file keeps, instead of a
crash (inside that page the lost bytes read as zeros, where an unmapped
`read_at` would answer short; a page is 4 KiB on x86-64 Linux and 16 KiB
on Apple silicon). Only a File from `open()` maps.

```python
f = open("table.bin") !
fs.map_file(f) !
rec = fs.read_at(f, 4096 * i, 64) !
```

**Temporary files (`fs.temp_dir`, `fs.make_temp_dir`,
`fs.make_temp_file`).** `fs.temp_dir() -> str` is the directory temporary
files go in, read from the current session's environment: `$TMPDIR`, else
`/tmp` (POSIX); `%TMP%`, `%TEMP%`, `%USERPROFILE%`, else the Windows directory
(Windows), with no trailing separator. `fs.make_temp_dir(prefix="velo") ->
str ! IoError` makes a new directory under it (permission 0o700) and
answers its path, `<temp_dir>/<prefix>-<12 random hex digits>`;
`fs.make_temp_file(prefix="velo")` creates an empty file there (0o600),
never following a link, for the caller to open. Neither ever answers an
entry that existed: a taken name is retried with the next random one.
Removing it is the caller's (`fs.remove_tree`, `fs.remove_file`). Under
`--file-root` an absolute temp dir answers IoError 1402 (SANDBOX): point
`TMPDIR` at a directory beneath the root, by a relative path. A prefix
holding a separator or a NUL faults. A cancelled call may still have made
its entry.

```python
work = fs.make_temp_dir("build") !
defer fs.remove_tree(work) !
```

**Permissions, links, free space and canonical paths (`fs.chmod`,
`fs.readlink`, `fs.disk_free`, `fs.resolve`).** `fs.chmod(p, perm) -> None
! IoError` sets the permission bits of what `p` names (a final link
followed; Windows keeps only the owner-write bit, as the read-only
attribute, and changes a link itself); a `perm` outside 0o0..0o7777 faults.
`fs.readlink(p) -> str ! IoError` answers the target a symbolic link holds,
as written, never followed; anything else answers IoError 1400 (on Windows a
junction too). `fs.disk_free(p) -> int ! IoError` is the bytes free to the
program on the file system holding `p`. `fs.resolve(p) -> path.Path !
IoError` is the canonical absolute path: every link and `..` resolved, so
`p` must exist (`path.absolute` is the lexical twin). Under `--file-root`
each refuses a path leading out of the root with 1402, a link included, and
`resolve` answers the path beneath the root led by `/`, as `os.getcwd()`
reads there, never where the root lies (it names a place: drop the leading
`/` for a path to open there). Each parks at a site.

```python
fs.chmod("run.sh", 0o755) !
real = fs.resolve("build/../out/latest") !
```

**A failed write, and checking it (`fs.sync`, `fs.close_checked`).** A
write to a File from `open` that fails (a full disk, a quota) does not fault
at the `write` or the `print(..., file=f)`: the error LATCHES on the File,
the writes after it are dropped, and `write` still answers its length. The
latch is reported once. `fs.sync(f) -> None ! IoError` answers it (1409 for
a full disk), else makes the bytes written so far durable (`fsync`; Windows
`_commit`; a read-only File, a pipe or a terminal has nothing to sync);
`fs.close_checked(f) -> None ! IoError` answers it, else what closing the file itself reports,
and closes `f` either way (a closed File answers nothing). A latch nothing
answered FAULTS `write error` at `close(f)` or at the `with` exit, so a
script still dies loudly on a full disk. Where no fault can be raised it is
logged on stderr instead (`velo: warning: write error: ...`): when the close
runs while an earlier fault unwinds (that fault stays the report), in a task
being cancelled, and for a File the program never closed. Only Files from
`open` latch: a `pipe()` end and the `stdout()`/`stderr()` Files keep their
rules (a gone reader ends the writer, `prog | head`). `fs.sync` of a closed
File faults. Both park on a helper under the file latch, as the other `fs`
calls do.

```python
out = open("report.txt", "w") !
for row in rows:
    write(out, row)
fs.close_checked(out) !            # a full disk is an IoError here
```

**A regular file's end of input is not sticky.** A read that answered `""`
reads the file again the next time, so bytes another writer appended since
are seen by `readline`, `read(f, n)`, `read(f)` and `for line in f`: a program
follows a growing log by reading on. A pipe, a terminal or a socket keeps its
end (whether `stdin()` is a regular file depends on how the program was
started: redirected from a file, it is one).

**`input(prompt="")`** reads one line of the task's standard input as
`str ! EOFError`: the prompt (one positional `str`) goes to stdout and is
flushed, the line comes back without its newline (a final line with no newline
still counts), and the end of the stream is the ambient `EOFError { text,
code }` as a value (code 1800); `readline(f)` marks the end with `""` and a
blank line with `"\n"`. Match the union or propagate it with `!`: like any
`T ! E`, it has no text, so `print(input())` is a compile error, as `str()` of
the union is. It parks the
task on the fd like `readline` (on Windows it blocks the thread, as stated
above) and reads the task's stdin slot (`set_stdin`, a pipe). It is a call of
a task the checker mints; natively the call is bound whole (`s = input()`, a
`match input():`). A program that declares its own `input` task keeps it.

**Sockets (`connect` / `listen` / `sock_send`).** AF_UNIX stream sockets over the
runtime's IPC transport, exchanging length-prefixed **message frames** (so a
`sock_send` is received by exactly one `sock_recv` — no partial-read handling).
`listen(path)` / `connect(path)` mint an AF_UNIX `Socket` bound to a filesystem
path, or — overloaded — `listen(port)` / `connect(host, port)` a **TCP** socket
(AF_INET; the port is an `int`, the host a string IP or name). Both return
**`Socket ! IoError`** (see §Errors — an absent or refusing peer, a port in
use: expected errors, not bugs; the IoError's `path` field carries the
address you tried — the AF_UNIX path, the TCP host, or the rendered port for
`listen(port)`), so a server matches the union and parks inside the ok arm.
`accept(s)` yields a connected peer as `Socket ! IoError` (optionally with a deadline — see "A
deadline on `accept`" below); `sock_send(s, msg)` / `sock_recv(s) -> str`
exchange messages (`sock_recv` returns `""` when the peer closes); `close(s)`.
`sock_send` parks on writability like `sock_write`: without `timeout=` it
gives up after 30 s, `timeout=None` waits with no deadline, `timeout=0`
polls, and every failure,
the deadline included, **faults** (gitea #1972).
The blocking operations (`accept`, `sock_recv`, `sock_send`) **park the task on the fd**
(`VELO_TASK_IO_WAIT`), so a server and its clients run concurrently on one engine
(spawn each in a `Domain`). TCP works on Windows too (gitea #129: Winsock,
parking through `WSAPoll`); AF_UNIX `listen(path)` / `connect(path)` are
POSIX-only and answer an `IoError` there. A first non-loopback `listen(port)`
on Windows may raise a Defender firewall prompt (a headless session silently
blocks off-box peers; loopback is unaffected). AF_UNIX paths are
capped (~108 bytes), so keep them short. TCP is **dual-stack IPv6**: a
`listen(port)` binds one IPv6 socket that accepts **both** IPv6 and (IPv4-mapped)
IPv4 clients on **all interfaces** — reachable off-box — and falls back to an
IPv4-only listener where IPv6 is disabled; `connect(host, port)` resolves a
hostname (A + AAAA) with a **blocking** DNS lookup and tries each result (numeric
IPs like `127.0.0.1` or `::1` resolve instantly). See `examples/echo_server.velo`
and `examples/tcp_echo.velo`.

**Raw-stream sockets (`sock_read` / `sock_write`, gitea #55 slice S1).** Beside
the framed pair above, `sock_read(s, max) -> str ! IoError` and
`sock_write(s, data) -> int ! IoError` speak **plain, unframed bytes** — no
length prefix, no `VELO_IPC_FRAME_MAX` ceiling. This is what a peer that was
never taught Velo's framing needs (an HTTP client, `curl`, Nginx): the first
four bytes of an HTTP request line, `"GET "`, are exactly what `sock_recv`'s
framed reader would misread as a ~1.9 GB length. `sock_read(s, max)` **parks
on the fd** exactly like `sock_recv` (both backends: the VM opcode, and the
C backend's poll-then-park state machine) and fills up to `max` bytes with
whatever is *currently available* — a partial read is normal, not an error,
so a message longer than one read must be accumulated in a loop; an empty
string means the peer closed **cleanly** (success, not `IoError`). `max` is
the caller's own bound, unrelated to the framed ceiling. `sock_write(s,
data) -> int ! IoError` **parks** on writability, so it never blocks a
scheduler thread, and returns the byte count written — always ALL of `data`
on success, never a partial count. It waits at most 30 s for the peer to
take the bytes unless `timeout=` says otherwise — see "A deadline on
`sock_write`" below. Unlike `sock_recv` /
`sock_send` (whose failures always **fault**, never
an `IoError` value — see §Errors; `accept` returns one, for a deadline
expiring and for running out of descriptors — see "A deadline on `accept`"
below), a genuine read/write failure here — a closed or reset
peer — is the **EXPECTED** half of the union, matched like `connect`/
`listen`'s: `match sock_read(c, 4096): case IoError(path, code): ... case
body: ...`. The `IoError`'s `path` field is always the empty string (there
is no "address attempted" for an already-open socket, unlike `connect`/
`listen`). A **closed** `Socket` (your own `close(s)`, not the peer's) still
**FAULTS** on `sock_read`/`sock_write` — the same "bad argument" posture
`sock_send`'s own fd check uses, so a program cannot catch that as an
`IoError`. See `examples/raw_socket.velo`.

**Ephemeral ports (`listen(0)` + `sock_port`, gitea #240, naming.md R56).**
`listen(0)` binds a port the OS picks (on both backends; `connect` still
requires 1..65535, since there is nothing to connect TO at 0), and
`sock_port(s: Socket) -> int` reads back the local TCP port of any bound or
connected socket -- the way the listener tells a peer which port it got
(`send(ready, sock_port(srv))`, the shape `http.serve_ready` now uses, so
`serve_ready(0, h, ready)` works and the ready channel always carries the
BOUND port). Infallible: a closed `Socket` **FAULTS**, like `sock_write`'s
closed-socket posture; an AF_UNIX socket answers `0`. This is the
structural end of fixed-port collisions between two test suites on one box
(`docs/loopback-tests.md`).

**The peer's address (`sock_peer`, gitea #2215, naming-rulings-2.md R255).**
`sock_peer(s: Socket) -> str` is the numeric IP address of a connected
socket's peer: `"203.0.113.7"`, or `"2001:db8::1"` in the RFC 5952 form
(lower-case, the longest zero run as `::`), without a port. An IPv4 client
of a dual-stack listener (`::`) arrives IPv4-mapped and reads as IPv4, so
one client has one spelling. A socket with no IP peer (AF_UNIX, a listener,
a peer already reset away) answers `""`. Infallible: a closed `Socket`
**FAULTS**, as for `sock_port`. Both backends and every platform write the
same text (the runtime formats it; no `inet_ntop`). The `http` servers hand
it to the handler as `Request.client`; `http.truncate_ip` cuts it to its
/24 or /48 for a log.

**A shared listener (`listen_shared`, gitea #913, naming.md R96).**
`listen_shared(port: int) -> Socket ! IoError` is `listen(port)` as one member
of a Linux `SO_REUSEPORT` group: a second bind of the same port joins rather
than fails, and the kernel spreads new connections over the members, so each
can have its own accept loop. Its backlog is 4096; `listen(port)`'s is
`SOMAXCONN` (the kernel clamps both to `net.core.somaxconn` on Linux). Port
0 is ephemeral. On any other platform it always returns the `IoError`. A
group has no owner: any process of the same user can join a live one, so check
the port with a plain `listen` first, as `http.serve` does.

**Binding one address (`listen(host, port)`, gitea #1354, naming.md R124).**
`listen(host: str, port: int)` and `listen_shared(host: str, port: int)` bind
only the local address `host` names, a numeric IPv4/IPv6 address:
`listen("127.0.0.1", 8080)` is reachable from this machine only. `""` binds
every interface, exactly as `listen(port)`. A name (looking one up would block
the scheduler) or an address that is not this machine's is the `IoError`, its
`path` the host; a host over 255 bytes faults. The `http`
servers (`serve`, `serve_ready`, `serve_tls`, `serve_ready_tls`) take the
same choice as `host: str = ""`.

**Half-closing a connection (`sock_shutdown_write`, gitea #255, naming.md
R57).** `sock_shutdown_write(s: Socket) -> int` shuts down the WRITE side of
a connected TCP socket only — a FIN is sent, and further `sock_write`s to
`s` would fail, but reads off `s` keep working until the peer closes too.
It exists for the error-then-close shape a server takes when it rejects a
request (a 400/431/414/413/505, gitea #308): plainly `close`ing a socket
while the peer's own bytes
are still unread in the kernel's receive buffer makes Linux answer with a
TCP RST instead of a clean FIN, and the RST can beat the client to reading
the very error response the server just wrote. The fix is
`sock_shutdown_write(s)`, then an ordinary bounded `sock_read` loop
draining whatever the peer sends until EOF/a byte cap/a timeout, then
`close(s)` — see `http.velo`'s `_handle_conn`'s own inline drain loop
(its `had_error` branch) for the pattern.
Infallible like `sock_port`: a closed `Socket` **FAULTS** (the same
closed-socket posture every `sock_*` call takes), but the underlying
`shutdown()` syscall itself failing on an open socket is **not** a fault —
this call's whole reason to exist is a peer that may already have
misbehaved, so an `ENOTCONN` there is the ordinary shape that takes, not a
bug; it returns `0` on success, `-1` otherwise, and the caller drains and
closes either way.

**One rule for every socket and TLS `timeout=` (DEC-TIMEOUT-1 (a), gitea
#2004, naming-rulings.md R203).** `sock_read` / `sock_read_bytes`,
`sock_write` / `sock_write_bytes`, `sock_send`, `accept`, `connect`,
`read_tls` / `read_tls_bytes`, `write_tls` / `write_tls_bytes` and
`handshake_tls` read their `timeout=` the same way, on both backends
(velo/lang/io_timeout.h is the one copy): a duration (0 to 2^32-1 ms), an
`int | None`, or `None`. `timeout=0` POLLS: the call does what it can now
(a read returns what is there, an accept takes a waiting peer, a connect
that completes on its first step connects) and otherwise returns its timeout
error at once, never parking. `timeout=None`, or an `int | None` holding
None, waits with no deadline. No keyword is the family's default: none for a
read, accept, connect or handshake, 30 s for a write. A negative value
faults.

**A deadline on `sock_read` (`timeout=`, gitea #193, naming.md R52).**
`sock_read(s, max, timeout=<duration>) -> str ! IoError` bounds how long the
call will park waiting for the fd to become readable — `timeout` is a
**duration** (`sock_read(c, 4096, timeout=5s)`, or an int of
milliseconds) — closing the slow-client gap a raw accumulation loop
otherwise has: a peer that opens the connection and never sends a byte
would park the reading task forever without it. Both backends implement it
as a genuine deadline park on the fd (`velo_io_wait_timeout` at the runtime
layer), not a wrapper around a shorter read: the operation still returns
data the instant the peer sends any, and only times out if NOTHING arrives
before the deadline. On expiry the call returns the **same** `IoError`
shape a peer/fd failure does, but with a **distinct** code
(`VELO_ERROR_SOCKET_READ_TIMEOUT`, `types.h`) so a caller can tell "the
deadline passed" apart from "the peer/fd genuinely failed" — a slow client
is an ordinary event a server handles, never a fault, so this is the
EXPECTED half of the union exactly like an ordinary read failure is. The
keyword is **optional**: `sock_read(s, max)` with no `timeout=` parks
unbounded, exactly as before this slice. A non-duration `timeout=` (a
`str`, say) is a checker error, the same posture `time.sleep`/`with
Domain(...)`/`select ... timeout` take for their own duration arguments.
`http.read_request`'s own `read_timeout` parameter (and `_handle_conn`'s,
which `http.serve`/`serve_ready` thread through) build directly on this —
see this file's HTTP-module section and `docs/http-server-design.md`'s
S1b-AS-LANDED note.

**A deadline on `sock_write` (`timeout=`, gitea #306, naming.md R58; the
default, gitea #1972, R203).**
`sock_write(s, data, timeout=<duration>) -> int ! IoError` bounds how long
the call will park waiting for room in the kernel's send buffer — the
write twin of the `sock_read` deadline just above. Every `sock_write` parks
on the fd (`velo_io_wait_timeout` at the runtime layer, the SAME primitive
`sock_read`'s deadline uses, with `VELO_IO_WRITE` in place of
`VELO_IO_READ`), so a peer that stops reading its receive window holds the
writing TASK, never the scheduler thread it runs on. Because `sock_write`'s
contract guarantees ALL of `data` goes out on success, the call sends it in
as many chunks as it takes across however many parks that requires, all
bounded by ONE deadline for the whole call (not reset per chunk). With no
`timeout=` the deadline is 30 s (`VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS`,
the value of `http.default_write_timeout_ms`); `timeout=None` parks with no
deadline at all, and `timeout=0` POLLS: the write sends what fits now and
never waits, its deadline the call's own start (DEC-TIMEOUT-1 (a), one rule
for every socket and TLS `timeout=`, velo/lang/io_timeout.h); a negative
timeout faults. A write that times out (a poll most often) may already have
sent a PREFIX of `data`: the `IoError` does not say how much, so the stream
is out of step and the connection should be closed, not the write retried
(the same holds for `write_tls`'s timeout `TlsError`). On expiry it returns the same
`IoError` shape a peer/fd failure does, with the distinct code
`VELO_ERROR_SOCKET_WRITE_TIMEOUT` (`types.h`) — the write twin of
`VELO_ERROR_SOCKET_READ_TIMEOUT`, an EXPECTED value never a fault, for the
identical reason. A peer that closed or reset the stream is
`VELO_ERROR_SOCKET_WRITE` (1503) and any other write failure
`VELO_ERROR_SOCKET_WRITE_FD` (1507); a write on a `Socket` the program
itself closed FAULTS (`sock_write() requires an open Socket`). Since a write
parks, it is a wait to every rule about waits: a generator body, a
`__str__` / `__eq__` / `__hash__` body and a `defer` body cannot hold one
(`a generator body cannot suspend (sock_write)`), and a task that writes
carries the `parks` function effect. A
non-duration `timeout=` is a checker error, sharing typecheck.c's arm with
`sock_read`'s own identical check. `http.write_response`'s own
`write_timeout` parameter (and `_write_response_conn`'s/`write_chunk`'s/
`write_chunk_end`'s/`write_response_chunked`'s/`_handle_conn`'s, which
`http.serve`/`serve_ready` thread through) build directly on this — see
this file's HTTP-module section.

**Deadlines on `read_tls`/`write_tls` (`timeout=`, gitea #253/#330, same
naming.md R52 keyword).** `read_tls(c, max, timeout=<duration>) -> str !
TlsError` / `write_tls(c, data, timeout=<duration>) -> int ! TlsError` are the
TLS twins of `sock_read`'s/`sock_write`'s own deadlines above, and the ONE
thing that differs is WHY they needed their own mechanism rather than reusing
`sock_read`'s: a TLS step waits on a DIRECTION the record layer decides at
each re-entry (`WANT_READ`/`WANT_WRITE` — a read may have to wait on
writability mid-renegotiation, and vice versa), never a fixed fd direction
the way `sock_read`'s wait is, so the deadline has to bound the WHOLE call
regardless of which direction any given re-entry's step actually names. Both
backends therefore carry one absolute deadline PER CALL FAMILY (the VM's
`io_tls_deadline_ns`, one field shared by both directions since a task parks
in only one opcode at a time; the C backend's `velo__tlsr_deadline`/
`velo__tlsw_deadline`, kept separate per family the way `velo__read_deadline`/
`velo__write_deadline` are) — armed once on the call's first entry, re-checked
by wall clock on every re-entry, exactly the `sock_read`/`sock_write` idiom.
A write has a deadline even without the keyword, as `sock_write` does: an
untimed `write_tls` / `write_tls_bytes` gives up after 30 s with a `TlsError`
(`last_error_is_timeout()` True), `timeout=None` waits with no deadline and
`timeout=0` polls
(gitea #1972). A read or a handshake has no deadline by default, and its
`timeout=0` polls too (gitea #2004).
`read_tls`/`write_tls` are ORDINARY DECLARED `@native` tasks (unlike
`sock_read`/`sock_write`/`accept`, which are ambient compiler builtins with no
declaration at all), so `timeout=` could not be recognised through the usual
argument-binding path either: `timeout` is a hard-reserved token and so
cannot be a real parameter name, which is exactly the obstacle that makes
`sock_read`'s own bespoke arm necessary — typecheck.c and compiler.c each
carry one additional bespoke arm, keyed on resolving the callee to the
GENUINE native registry row (not merely a 3-argument call of the right name,
which a user's own differently-shaped shadow could produce) rather than on a
real parameter. On expiry each returns the SAME `TlsError{msg, detail}` shape
a genuine failure does, with `detail` fixed to `"operation timed out"`
(`velo_tlslang_op_name`/`_timeout_detail`, `velo/lang/tlslang.h`) rather than
the backend's own last message — nothing failed inside OpenSSL when a
deadline merely passes, so `velo_tls_error_string()` would read a stale or
empty message. `tls.last_error_is_timeout()` (`velo/tls.h`) is the
STRUCTURED bit a caller reads to tell a timeout apart from every other
`TlsError`, mirroring `last_error_is_peer_close()`'s own posture ("a message
is not an interface") rather than string-matching `detail` — set by
`velo_tls_mark_timeout()`, which ONLY the two backends' own timeout-decision
code calls (nothing inside the shim can observe a deadline passing), and
cleared automatically at the top of every `read`/`write`/`handshake` step so
a stale `true` can never outlive the call it describes. `http.read_request_tls`
gained the identical `read_timeout` parameter `http.read_request` already had
(default `default_read_timeout_ms`, mapping a timeout to a `408` exactly like
the plaintext path); `http.write_response_tls` gained `write_timeout`
(default `default_write_timeout_ms`), applied to EVERY `write_tls` call in
its own remainder loop rather than as one cumulative bound across the whole
call the way `write_response`'s `sock_write(..., timeout=)` is — the two
coincide for the realistic failure (a client that never reads stalls on the
very FIRST `write_tls` call), and a cumulative bound across a slowly-draining
peer is unbuilt follow-up, not a gap in this fix. See
`docs/http-server-design.md` for the server-driver-level picture.

**A deadline on `handshake_tls` (gitea #481).** `handshake_tls(c,
timeout=<duration>) -> bool ! TlsError` takes the same keyword through the
same bespoke arm (the checker's `check_tls_timed_call`, keyed on the resolved
declaration's park kind, so an alias or `tls.handshake_tls` takes it too and a
user task named `handshake_tls` does not), with the same one-deadline-per-call
posture, the same fixed `detail` and the same `last_error_is_timeout()` bit
on expiry. It bounds a peer that accepts the TCP connection and never answers
the ClientHello (or, server side, never sends one). The stdlib uses it:
`websocket.ws_connect_tls`'s `io_timeout` now covers the TLS handshake
(`WsError(_, 0, 1504)` on expiry), `httpclient`'s handshake deadline is this
keyword rather than a child raced against a `select` timeout, and
`http.read_request_tls`/`write_response_tls` bound the handshake they drive
by `read_timeout`/`write_timeout` (a silent client is a `408`).

**`connect` parks, and takes a deadline (gitea #922).**
`connect(host, port)` and `connect(path)` park the task, never the scheduler:
the socket connects non-blocking and the task waits for it to become writable,
so a slow peer stalls one task and a server can accept the very connection its
own client is dialling on the same scheduler. `connect(host, port, timeout=<duration>)`
bounds the whole call, name lookup and every address tried included; expiry
returns `IoError{path: <the address>, code: VELO_ERROR_SOCKET_CONNECT_TIMEOUT}`
(1508), the EXPECTED half like a refused dial (1500). Without `timeout=` the
deadline is 30 s (docs/dos-census.md row S6); `timeout=None` waits with no
deadline (the operating system's own for a silent TCP peer, but unbounded
behind a hung resolver or for an AF_UNIX listener whose queue stays full), and
`timeout=0` polls. A bad `timeout=` faults, like every other socket
deadline. Name resolution runs `getaddrinfo` on a small pool of helper threads,
since it has no non-blocking form and is the one resolver that honours the
system's whole configuration; a numeric address never reaches one. Lookups
past the pool's 8 helpers queue, at most 256 of them: with the queue full a
connect fails at once with `VELO_ERROR_SOCKET_RESOLVER_BUSY` (1510) rather
than waiting behind it (row S7), local overload a caller backs off from,
not a refused dial (1500). An ordinary burst can reach it too: more than
about 264 dials at once to names a slow resolver has not cached. A cancelled
task abandons the connect and whatever a helper later returns, and a hung
resolver holds up neither a task with a deadline nor process exit. Being a park,
`connect` is refused in a `defer` body and a generator like the other parks. A helper
that dials can return the Socket or a struct holding it: a parking callee is its
own task natively, and the handle moves to the caller with the result. A shell
command's synchronous
handler has no engine to park on, so `ping` uses `debug.connect_blocking`.
`VELO_TCP_BACKLOG` shortens the accept queue of a TCP `listen`, for a test that
must overflow it (a whole number; a malformed value is ignored).

**A deadline on `accept` (`timeout=`, gitea #307, naming.md R60).**
`accept(s, timeout=<duration>) -> Socket ! IoError` bounds how long the call
will park waiting for a peer to connect — the accept twin of the `sock_read`/
`sock_write` deadlines above, on the SAME `parse_call_arg`/checker mechanism
(R52/R58, extended a third time rather than duplicated). The plain,
1-argument `accept(s)` returns the same `Socket ! IoError` and waits with no
deadline (the same as `timeout=None`); only running out of descriptors or
buffers (1509) can fail it, while any other `accept(2)` failure still
**faults** (gitea #2028; it was infallible before). Match it or add `!`. On expiry
the call returns `IoError{path: "", code: VELO_ERROR_SOCKET_ACCEPT_TIMEOUT}`
— the EXPECTED half, never a fault, since nobody connecting before the
deadline is an ordinary event, not a bug. A peer that is waiting but cannot be
taken because the process or the system is out of descriptors or buffers is
`IoError{path: "", code: VELO_ERROR_SOCKET_ACCEPT}` (1509), also the
expected half: the peer stays queued, so a server backs off before it
accepts again (`http.serve` waits 100 ms, doubling to 1 s while
the failures repeat; docs/dos-census.md row S1). A peer that went away
before it was taken (it aborted, or the network failed it) is not reported:
the call waits on for the next one under the same deadline. Its purpose is HTTP's graceful stop
(`http.serve`/`serve_ready`'s `stop`/`drain_timeout`, this file's HTTP
section): an accept loop that only ever called the untimed form could not
notice a stop request while idle (nobody connecting) without blocking
forever, so `_serve_loop` calls `accept(listener, timeout=<a short, fixed
poll interval>)` and re-checks its stop channel on every expiry. A caller
with no interest in graceful stop never needs the timed form at all — it
exists for exactly this one consumer, the same way the write deadline exists
for `http.write_response`'s bound.

**Waiting on a socket in a `select` (`case readable(s):`, gitea #461,
naming.md R85).** A `select` arm `case readable(<name>):` fires when a read
of the named `Socket` or `TlsConn` would not block: data has arrived, the
peer hung up (the read then returns `""`/EOF), the socket is in error, or
the handle is already closed. For a `TlsConn` it also fires when bytes are
already decrypted inside the session, which the socket alone cannot show.
The arm binds nothing; its body does the read with any reader (`sock_read`,
`sock_read_bytes`, `read_tls`, `ws_recv`, ...). Arms poll in source order,
a readable arm among the futures, and the first ready one wins. The
`timeout` arm works as before. That lets ONE task wait on its client AND on
a child at once, the shape a server pushing to a connection needs (the
WebSockets paragraph below has the recipe):

```python
select:
    case readable(c):
        r = sock_read(c, 4096)      # data, or "" at EOF
    case line = await nxt:          # e.g. a child parked on recv(progress)
        w = sock_write(c, line)
    timeout 30s:
        pass
```

Rules (both backends): at most ONE readable arm per select, and its handle is
a plain variable NAME. A `case v = await <e>` arm names a future the same
way (gitea #710): bind `f = spawn w() inside d` first, then `case v = await f:`;
an inline `spawn`, a call, an index or an `await` there is a compile error, because the
select re-polls its arms on every wake and an operand expression would run
again each time. A select with no future arm (only `readable`, maybe
`timeout`) needs no Domain and stands in any task. A
bounded `with
Domain(<dur>)` cancels its children at the deadline, but the select keeps
waiting on the socket (an owner's own socket wait is never bounded by its
block, `sock_read`'s rule). A task parked on the arm is cancelled like any
other park. "Readable" is a hint: a TLS record can arrive in pieces, so a
`read_tls` in the body may still park briefly for the rest of the record.
Decisions DEC-461-1..6: docs/websocket-design.md §6.3.

**Byte-typed raw-stream and TLS I/O (`sock_read_bytes` / `sock_write_bytes` /
`read_tls_bytes` / `write_tls_bytes`, gitea #356 S4, naming.md R64).** A read
cannot be overloaded on its result type, so these are the `bytes`-typed
TWINS of `sock_read`/`sock_write`/`read_tls`/`write_tls` above, under new
names rather than an overload — a new name whatever else was decided, and
the write follows for symmetry. Semantics are byte-for-byte identical to the
`str` form: `sock_read_bytes(s, max[, timeout=<duration>]) -> bytes !
IoError` parks on the fd and fills up to `max` bytes with whatever is
currently available (a partial read is normal, an empty `b""` is a clean
peer close); `sock_write_bytes(s, data: bytes[, timeout=<duration>]) -> int
! IoError` is synchronous in its 2-argument form and parks with a deadline
in its 3-argument form, always writing ALL of `data` on success;
`read_tls_bytes`/`write_tls_bytes` are two more `@native` rows in
`stdlib/tls.velo`, sharing the SAME TLS park machinery and the SAME
`timeout=` mechanism as `read_tls`/`write_tls`, differing only in the
declared result/parameter type. A non-positive `max` or non-duration
`timeout=` still **faults**, naming whichever function was actually
called (`sock_read_bytes() max must be positive`); a closed own socket
still faults; a genuine peer/fd failure is still the `IoError`/`TlsError`
EXPECTED half, matched the same way. `str` and `bytes` never convert
implicitly, so passing a `str` to `sock_write_bytes`/`write_tls_bytes` (or a
`bytes` to the plain `str` forms) is a compile-time type error naming the
type the call was spelled as requiring. There are no byte-typed
`sock_send`/`sock_recv` (velo-to-velo framing) twins in part 1.

