<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
## Parallel loops: `parallel for` — the no-copy tensor/array builder

`parallel for` builds an `Array`/`Tensor` by computing every slot
**concurrently** — spawned children, one per iteration or one per chunk of
iterations — then joining, with **no argument copy**: the children share the
result buffer and every captured input by reference, and each writes only its
own disjoint slot.

```velo
out: Array[I64] = parallel for i in range(10):
    i * i
```

The **binding's tail expression is the slot's value** — `out[i]` for
iteration `i` — not a `yield` and not a direct write to `out`:

- **`out: T = parallel for <var> in <iterable>:`** is the whole surface; a
  bare `parallel for` with no result binding is rejected, since a body that
  may not mutate outer state and does not produce a value would do nothing
  observable.
- The body may hold ordinary statements before the tail — locals, `if`/`elif`/
  `else`, nested plain `for`/`while` loops — as long as every control path
  ends in the value for this iteration's slot (the same definite-return
  analysis a task's return path already uses). A `return`, `break` or
  `continue` that would leave the body is refused: the iterations run
  concurrently, so there is nothing for it to leave to.
- The **iterable must be sized** (`range(n)`, or anything with a known `len`):
  the result is pre-allocated once, up front, so the iteration count must be
  known before the first child runs. A lazy/generator source is rejected.

### The model: shared reads, disjoint writes, one join

Conceptually, `parallel for` desugars to the ordinary structured-concurrency
primitives this document already covers — `Array[T](n)` pre-allocated, a
`with Domain()` that spawns the children, and the block's implicit drain as
the join barrier:

```velo
out = Array[T](n)
with Domain() as _p:
    for i in range(n):
        spawn __pfor_k(out, i, <captured inputs>) inside _p
    # implicit drain here — `out` is complete only after it
```

**Chunks.** A range of more than 256 iterations runs as at most 256
children, each running the body for a contiguous block of indices in order,
so `range(1000000)` spawns 256 children, not a million. The result is the
same either way. A chunk holds its scheduler
until its last iteration, so a heavy body can keep other tasks on that core
waiting for a whole chunk (and trip the slice watchdog's warning). A body
that captures a `Chan`, a `shared` collection or a TLS connection (directly
or in a struct) keeps one child per iteration, since one iteration may wait
on another through it; such a loop is limited by the task registry (65,536
tasks).

Nothing is copied: `out` and every captured array/tensor cross to each child
by pointer, the same shared reference an ordinary `@extern` handle already
uses — not the per-child region copy an ordinary `spawn` argument gets. That
is safe *because* every child writes only its own slot: no two children ever
address the same element, so the writes are race-free by construction, and
the join is the one happens-before edge that makes `out` safe to read
afterward.

### The mutation rule: you can only mutate what you create inside the loop

Because captured arrays and handles are genuinely **shared**, writing to
anything the body did not create inside its own iteration would be a real
data race — so the compiler rejects it, with a diagnostic that says exactly
that. `total = total + v`, `total += v`, a captured struct's field write, a
captured array's index write from inside the body: all rejected. A `mut`
local declared *inside* the loop body is fine to mutate freely — it belongs
to that iteration alone. (A future **atomic-reduction** form for `total += v`
is planned but not yet implemented — see `docs/parallel-for.md` §8b.)

### The body may not spawn or await

A `parallel for` body may not `spawn`, open a `with Domain()`, `await`,
`select`, `time.sleep`, or run a `coop` loop; it may `send` / `recv` on a channel
(under `--cores N` a child that receives runs on the spawner's core).

### Free-variable capture

A body may read (never write) a binding from an enclosing scope:

```velo
mut input: Array[I64] = Array[I64](10)
for k in range(10):
    input[k] = k + 1
scale: int = 3
out: Array[I64] = parallel for i in range(10):
    input[i] * scale
```

A captured **scalar** (`scale`) crosses to each child by value, exactly like
any other spawn argument. A captured **array/tensor** (`input`) crosses
**shared and uncopied** — many children read it, none may write it, so
sharing it costs nothing and races nothing. A captured `List` of `int`,
`float` or `bool` is shared the same way; a `List` of anything else is
copied into each child.
A captured `Chan` or `shared Dict` / `Set` handle crosses shared too; the body
may send on it, receive from it, or write through it. A captured struct (or
`self`) is copied in: capture an array itself to share it uncopied.

### Over a container

`parallel for x in xs` over a `List` or a rank-1 `Array` runs one iteration
per element, `x` bound to `xs[k]`: it is `parallel for k in range(len(xs))`
with `x = xs[k]` first in the body, and `xs` a captured value (an iterable
that is not a local is evaluated once, before the first iteration).

```velo
xs = [1, 2, 3]
d: Array[I64] = parallel for x in xs:
    x * 10
```

### N-D: a row-yielding body builds a higher-rank result

When the tail expression yields a whole row (a rank-1 sub-tensor) instead of
a scalar, the result gains an axis: `out: Tensor[T, [n, m]] = parallel for i
in range(n): <row>` fills row `i` of an `[n, m]` tensor per iteration, one
element store at a time (`out[i, j] = row[j]`) — still exactly as disjoint as
the scalar case, since child `i` never touches row `i' != i`. v1 lowers
exactly rank 2 (a rank-1 tail); `range(n)`'s count must fold to the same
constant as the result's declared leading extent.

Both backends — the bytecode VM and the native C generator — lower every
form above to the same result, byte-for-byte; see
`examples/parallel_for_min.velo` (the scalar/minimal form),
`examples/parallel_for_capture.velo` (free-variable capture), and
`examples/parallel_for_nd.velo` (the N-D/row form). The full design record,
including what is deliberately deferred past v1 (atomic reductions,
automatic chunking), is `docs/parallel-for.md`.

### Scaling across cores: `--cores N`

By default the whole program — children included — runs on one scheduler,
so a `parallel for` is concurrent but not parallel. `velo --cores N prog.velo`
boots `N` schedulers and **places** each `parallel for` child on one of them
at spawn (round-robin from the spawner's core, so the distribution is fixed
by the spawn order), where it runs its whole life; the join is the same
Domain drain, its completions counted by an atomic per-nursery credit that
cannot be lost whatever core a child ends on. The shape is exactly what makes
this safe without a lock: the body is synchronous, the inputs are shared
read-only, every child writes its own disjoint slot, and the parent reads
`out` only after the join. `tools/cores_sweep.sh` measures it (~7x at 8 cores
on a 32-thread desktop for a CPU-bound body); `tests/system/scripts/cores_
pfor.velo` pins the checksum identical at 1, 2, 4 and 8 cores, on both backends.

**Parking children are placed too** (gitea #447 S2): a user's own `spawn
f(args) inside d` of a task whose parameters are words, immutable strings,
moved `Socket`/`File` handles or copied compounds (lists, dicts, structs, sum
and protocol values — every field and element checked in turn), whose result
is the same kind of value, and whose reachable body (the callee and every
user task or method it can call, a protocol dispatch fanning out to every
implementation) touches no `Chan`, is placed round-robin like a `parallel
for` child, parks (IO, `time.sleep`, `await`) on its own core's registries, and
is reached there by a Domain deadline or a `d.cancel()` — the stdlib HTTP
server's per-connection handlers (`spawn _handle_conn(c, h, …)`: a moved
socket, a copied handler value, two ints) are exactly this shape, so
`serve`/`serve_ready` scale with `--cores N` without a line changing in the
handler (`apps-velo/httpbench.velo --self` is `tools/cores_sweep.sh`'s web
row). `serve_tls`/`serve_ready_tls` spread the same way (gitea #460,
DEC-460-1 (b)): the `tls.TlsContext` is MOVED into the server loop, which
frees it only after its `with Domain` block has joined every handler, and
each `_handle_conn_tls(c, ctx, h, …)` only BORROWS it. The rule is general:
a `TlsContext` argument crosses when the child's parameter only reads it
(`accept_tls`/`connect_tls`'s first argument, a borrowing parameter, a
`== None` test) and the spawner keeps it un-freed, un-moved, un-aliased and
un-captured (no lambda) inside the `with Domain` block the spawn is
`inside` and in any loop around it -- a local bound only from
`server_context`/`client_context`/`system_roots_context`, a parameter the
spawner owns, or a parameter every spawn of the spawner keeps alive in
turn; anything else stays `arg-extern-handle`. A hand-written TLS accept
loop of that shape is placed as well. Passing a context to a task that FREES it
(`close_context`, directly or onward) MOVES it: a later use of that
variable is a compile error.

**Several accept loops** (gitea #913): one loop accepts about 155k connections
a second however many cores it has. `serve`/`serve_ready`'s `accept_loops: int =
1` runs that many, spread over the cores as far as round-robin placement allows,
each on its own `listen_shared`
listener, so a server taking a new connection per request can pass that:

```velo
serve(8080, h, accept_loops=8)   # under --cores 16
```

The spread is best effort. Fewer loops than cores, `N - 1` at most, puts one
loop on each core on a fresh program; earlier placed spawns widen the stride,
and `accept_loops=N` leaves one core empty and another with two. At `--cores 2`
a group gains nothing.

Every loop is a whole accept loop: `stop` reaches each within its 200 ms poll,
each closes its listener, drains and joins, and the result is their total.
`ready` is sent once all are bound, and a bind that fails stops the ones already
running and fails the call. Connections are accepted per listener, not in
arrival order, and those queued on a listener die with it at close, as on the
one listener. It stays 1 by default because of that and because only Linux has
the group; `max_conns > 0` always runs one loop (no loop could see the exact
last connection), and so does a platform without port sharing, Windows included,
as does a count below 2 or a failed `listen_shared` probe.
`serve_tls` is one loop. A keep-alive client gains little: it is accepted once.

**Channels cross cores** (gitea #447 S3): a `Chan[T]` is a spinlocked ring
(`include/velo/chan.h`), so a child may take a channel as an argument and
`send` on it, `len` it or `close` it from whatever core it was placed on —
the Domain fan-out (`spawn work(seed, out) inside d`, each child sending its
result, the owner receiving) and httpbench's one-shot clients spread, and
`send` of a `str`/struct/list element carries its copy across cores through
the same envelope the single-core send used. One rule stays, by DEC-447-5:
every **receiver** of a channel shares one home, so a spawn whose callee's
reachable body **receives** (`recv(ch)`, `for x in ch`, directly, through a
protocol dispatch or an implicit `__str__`) is pinned to its spawner's core
(`body-chan-recv`) — and since a task that spawns a receiver is pinned by the
same walk, every receiver in a program runs where `main` does. A bounded
channel's backpressure works across cores: a sender parked on a full
`Chan(cap=N)` on core 3 is woken by the owner's `recv` on core 0 (the
send-side wait is kept per core), the cap holds under senders on several
cores (a bounded send reserves its slot under the ring's lock before it
pushes), and a Domain deadline or `d.cancel()` reaches a sender parked that
way like any other park. What stays on the
spawner's core: a spawn whose arguments carry a function value or an
`@extern` handle (shared by pointer), one whose callee's body receives from a
channel, a coroutine `@extern`, a method spawn (`--why-pinned` says which
rule pins each site). A faulting
child still cancels its siblings and faults the join; with placed siblings
"the first fault wins" is decided by **arrival order** across cores, so a
program with two faulting parallel children gets one of them, not a fixed
one (DEC-447-6; a single faulting child is deterministic). A deadlocked
program — tasks parked forever on a receive, a join or an `await` — ends,
never hangs (an `ask` whose call is still QUEUED there is failed first,
gitea #479, and the program runs on), and is REPORTED like a fault
on every core count and both backends (gitea #482): `velo: runtime error:
deadlock: every task is waiting and nothing can wake one`, exit 1. On any
core count the run first cancels `main` and drains its task tree, so every
parked task's `defer` runs (on its own core) and what it owns is released
(gitea #488); only a cleanup that itself deadlocks leaves tasks to the
runtime's teardown, and across cores the log stream then names each core's
abandoned count.
`print` from placed children stays intact line by line (below). A native
binary (`velo --emit-c`) scales the same way: it reads `VELO_CORES=N` at
startup (it has no options of its own) and places the same children on the
same rule (gitea #447 S1n/S2/S3) — `VELO_CORES=8 ./prog`.
`tests/system/scripts/cores_chan.velo` pins the channel across cores on both
backends: a 500-sender fan-out checksum, struct-with-str elements, eight
feeders on a `Chan(cap=4)`, a close from another core, a contained fault, a
deadline and a `d.cancel()` over senders parked on a full channel, a receiver
and a sender woken by a remote close — the same eight lines at 1, 2, 4 and
8 cores (and under ThreadSanitizer, `tsan_cores`); `cores_chan_race.velo`
pins a `Chan(cap=2)` under eight placed feeders for 200 rounds with zero
overshoots of the cap. A request channel (`Chan[Req, Resp]`) follows the
same rule: `ask` is a send (a child that only asks may be placed, and its
ask reserves its slot on a bounded channel), `recv`/`reply` on it make the
child a receiver (pinned) — `cores_chan_ask.velo` pins sixteen placed askers
against one resource.

## Parallel comprehensions: no keyword

A list comprehension the compiler can prove race-free runs its elements on
several cores by itself, with no `parallel` in the source:

```velo
import math

task square_wave(t: float, harmonics: int) -> float:
    """The first `harmonics` odd sine terms of a square wave at time t."""
    s = 0.0
    k = 1
    while k <= 2 * harmonics:
        s += math.sin(2.0 * math.pi * float(k) * t) / float(k)
        k += 2
    return 4.0 / math.pi * s

task main():
    """."""
    N = 1000000
    r: Array[F64] = [square_wave(float(i) / float(N), 1000) for i in range(N)]
    print(r[N // 8])
```

`velo --cores 8 wave.velo` (or `VELO_CORES=8`, natively too) fills `r` on
eight cores; the result is the same value, bit for bit, as at one core. A
program runs on one core unless it asks for more, and then nothing changes.

### Which comprehensions

A comprehension runs in parallel when all of these hold:

- it is a list comprehension with one `for` and no `if` filter;
- it iterates something sized: `range(...)`, or a `List` or `Array`;
- its element is a scalar (`int`, `float`, `bool`, a fixed-width dtype);
- its element **touches nothing**: no I/O (`print`), no channel, no `shared`
  collection, no clock, no `@extern`, no write to anything outside the
  element, and every task or method it calls has the same property
  (`velo --facts <module>.<task>` shows a task's `touches:` row);
- it has no postfix `!` and is not already inside a parallel element;
- the values it reads from around it are `int`, `float`, `bool`, an `Array`,
  or a `List` of `int`, `float` or `bool` (shared, never copied);
- its result is an `Array` binding (`r: Array[F64] = [...]`, or a static
  length: `Array[F64, n]`, `Tensor[F64, [n]]`), or a `List` of
  `int`, `float` or `bool` that a binding, an assignment or a `return` takes
  whole (`ys = [f(x) for x in xs]`, `return [...]`) and whose element calls
  a task or a method not named like a builtin: `[x * 2 for x in xs]` is too
  little work to pay.

Anything else runs sequentially, as it always did.

### Ask the compiler

`velo --why-parallel prog.velo` prints one line per comprehension:

```
comprehension: main@20: eligible: touches nothing; calls square_wave (touches nothing); runs in parallel when the run has more than one core and the work is over 100 us
comprehension: report@31: sequential: loud touches io (print at 12:5)
```

`--json` gives the same rows as objects.

### When it pays

The decision is taken at run time: with one core nothing changes; with more,
the first stride of elements is timed and the rest fans out only when it
extrapolates to over 100 us of work. A cheap element (`i * 2`) over a short
range stays inline. The caller runs chunks itself and never parks, so a
parallel comprehension is legal anywhere an expression is.

### Faults

If elements fault, the one at the lowest index is raised, with the position
and text the sequential comprehension would print. Elements after it may
have run; nothing can observe them (they touch nothing). One difference: an
element after the faulting one that never ends hangs the run.

## Refinement types: `type Pos = int where self > 0`

A **refinement** is a nominal newtype over a base type, carrying a predicate.

```velo
type Pos = int where self > 0
```

It is **erased at runtime**: a `Pos` has an `int`'s representation and an
`int`'s type *kind*, so neither backend has any notion of it — the generated C
for a program declaring one is the C it would emit without it. Everything that
makes it a distinct type lives in the checker.

**Widening is one-directional.** A refined value *is* a value of its base, so it
flows **out** freely — pass it where an `int` is wanted, do arithmetic with it,
print it. What is refused is the way **in**: a plain `int` does not satisfy a
`Pos` slot, at an assignment, an argument, a struct field or a return. If it
did, the predicate would be a suggestion rather than a guarantee.

```velo
task takes_int(n: int) -> int:
    """d"""
    return n

task use(p: Pos) -> int:
    """d"""
    a: int = p + p        # fine — arithmetic erases: `Pos + Pos` is an `int`
    print(p)              # fine — prints as the base
    return takes_int(p)   # fine — widens

task nope() -> int:
    """d"""
    p: Pos = 5            # ERROR: cannot assign int to 'p' of type Pos
    return 0
```

That asymmetry is also what makes the boundaries sound with no extra machinery:
a refined value crossing `@extern`, `spawn`/`await` or a dict key goes out as
its base, and cannot come back in unchecked, because the inbound direction is
refused everywhere by the same rule.

**Refinements are nominal.** Two refinements over the same base are different
types — a `Neg` does not satisfy a `Pos` slot.

**A generic instantiated at a refinement keeps it** (gitea #737): `T` binds to
`Pos`, not to `int`, so `first[T](xs: List[T])` called with a `List[Pos]` takes
the argument (the clone's parameter is `List[Pos]`) and `ident(p)` of a `Pos`
returns a `Pos`. A generic STRUCT does the same (gitea #750): `Box[Pos]` and
`Box[int]` are two specializations, and `Box[Pos].get()` returns a `Pos`.

**Containers are invariant**, as they are for every other type: `List[Pos]` does
not pass where `List[int]` is wanted, and a plain `int` cannot be appended to a
`List[Pos]`.

**The predicate is a restricted, pure expression over `self`**, using the same
grammar a `const` initialiser accepts — literals, other consts, operators,
comparisons and conversions — and it must be a `bool`. It **may not call user
code**: if a predicate could, a pattern could have side effects, fail, or park.
The conversions are admitted because they are native and pure — with one
exception that the rule below closes, since `str()` of a *struct* dispatches
that struct's `__str__`, which is user code. `self` is typed as the **base**,
since the value under test is a candidate and is not yet known to satisfy
anything.

**A by-reference base's predicate may only test the reference**, and this is
the rule that makes the whole feature's promise true. A refinement rides a
*value*: the bound name is fresh and immutable, so nothing can invalidate what
was proved about it. That argument holds exactly as far as values do — and a
struct, a list, a dict and a set are all **references**. If a predicate could
read `self.x`, the refined binding and the source would be one object, still
reachable through a type that carries no predicate:

```velo
type Good = P where self.x > 0        # ERROR
type Good = P where str(self) == "x"  # ERROR — `str` dispatches `__str__`,
                                      #         which reads fields
type NonNull = P where self != None   # fine — this tests the reference
```

So `self` may appear only as an operand of `==`/`!=` against `None`. The rule
is stated that way round on purpose: a list of forbidden *reads* would have to
name every route through the reference, and `str(self)` — which dispatches a
`__str__` that reads fields, with no `self.x` written anywhere — is proof that
such a list gets got past.

Refine the **field** instead — `x: Pos` — which is checked at every assignment
rather than once, so it stays true for the value's whole life; or declare the
condition **on the struct**, as a trailing `where` clause in its body (see
[Struct invariants](#struct-invariants-where-in-a-struct-body)), which is
checked at the struct's own check points and can relate two fields to each
other. A `NonNull` is
sound because a reference is carried by value like any other, and slice 1's
inbound rule refuses `None` into a `NonNull` slot from either direction.

**A container base is bound by the same rule**, and for the same reason — a
`List`, `Dict` or `Set` is a reference too. `7 in self` and `self != [7]` say
plenty about one without naming a field, so they are refused; `type Ids =
List[int] where True` never mentions `self`, claims nothing, and stays an
ordinary nominal newtype. A **tuple** of values may be compared (`self !=
(0, 0)`) because a tuple is immutable and its positions are values — but a
tuple *holding* a list is a reference again, and the rule recurses to say so.
(The `self != None` sliver is a struct's alone in practice: a container is
never `None`, so comparing one to `None` fails its own type check anyway.)

```velo
type Bad1 = int where self > helper()   # ERROR: must be a compile-time
                                        #        constant expression
type Bad2 = int where self + 1          # ERROR: must be a bool
```

**Refining a refinement is rejected.** `type Even = Pos where …` is an error;
refine the base type instead. Whether it should widen through both levels is an
open question, and there is no precedent in the language to inherit — so it is
refused rather than answered by omission.

**`where` is not a reserved word.** It is recognised only in this one position,
so it remains usable as a variable, parameter or field name everywhere else.

### Narrowing: `case Pos as p:`

A refinement pattern is how a refined value is **made**. In a `match` arm,
`<Type> as <name>` matches when the subject satisfies the refinement's
predicate, and binds it under `name` **at the refinement type**:

```velo
type Pos = int where self > 0

task want(p: Pos) -> int:
    """d"""
    return p * 10

task main() -> int:
    """d"""
    n: int = 5
    match n:
        case Pos as p:
            return want(p)     # `p` is a Pos — the way in
        case _:
            return 0
```

**It binds a new name, and that is the soundness argument.** The refinement
rides a *value*, not a flow fact about `n` — `n` itself stays an `int`, and
because `p` is a fresh immutable binding nothing can later invalidate what was
proved about it. No control-flow analysis is involved, which is why this is
sound with no dataflow machinery behind it.

Mechanically it is a **capture plus a guard**: the checker clones the
refinement's predicate, substitutes the bound name for `self`, and conjoins it
onto the arm's guard. Neither backend learns what a refinement is, so slice
1's erasure stays intact.

**The predicate runs before your guard.** `and` short-circuits, so a guard that
treats the name as the refinement is safe:

```velo
    case Pos as p if big(p):    # `big` takes a Pos; it runs only once p > 0
```

**The narrowing dies with the arm.** `p` is still in scope after the `match`,
as any capture is, but it is a plain `int` there — the predicate held inside the
arm and nowhere else, and an arm that is never even reached still binds the
name. So use the refined value inside the arm:

```velo
    match n:
        case Pos as p:
            return want(p)     # fine
    return want(p)             # ERROR (below): a single-arm match with no
                                # wildcard/`case _:` is not TOTAL, so `p`
                                # is not definitely assigned here at all
```

(In this exact shape the arm also `return`s, so no live path reaches the
second `want(p)` with `p` bound at any type — the checker reports it as an
unbound name rather than the wrong-type message an *accepted*, non-diverging
arm would get instead; see "Local bindings must be definitely assigned"
above for both.)

**The bound name must not be one the predicate reads.** The predicate is
substituted, so `case NotRed as Color:` where the predicate mentions
`Color.RED` would capture it and silently test something else; that is a
compile error, not a surprise.

**It nests wherever a pattern does** — a struct's fields, a sequence's
elements, a mapping's values:

```velo
    case P(Pos as a, b):        # matches only when the first field is positive
```

**The type named must be a refinement**, and the subject must widen to its
base, **or a struct variant of a sum subject** (below). `case SomeStruct as s:`
over a plain struct subject is an error: a struct has no predicate, and there
is no variant to test. A subject that is *itself* refined is fine and may be
re-tested — a `Neg` widens to `int`, which is what `Pos` tests.

### Narrowing a sum: `case Element as el:`

On a sum subject, the variant test is the test. `case V as v:`, where `V` is a
struct variant of the subject's sum type, matches when the value is a `V` and
binds **the same object** under `v` at the type `V`. It is the object in the
tree, not a copy, so `id(v)` is the subject's identity and a change made to it
later is a change to the tree:

```velo
type Xml = Element | Text | Comment | Pi

task names(root: Element) -> List[str]:
    """d"""
    mut out: List[str] = []
    for c in root.children:
        match c:
            case Element as el:     # `el` is an Element: the child itself
                out.append(el.name)
            case Text as t:
                out.append(f"text {t.v}")
            case _:
                pass
    return out
```

Destructuring (`case Element(n, u, a, k):`) still reads the fields; rebuilding
the struct from them (`Element(n, u, a, k)`) makes a copy, so use the variant
pattern when the object itself is wanted.

The rules are the refinement pattern's where they can be:

- **It nests wherever a pattern does**: `case Box(t, Element as el):`,
  `case (Element as el, n):`, a field of a matched variant.
- **A guard may read it**: `case Element as el if el.name == "a":`.
- **None matches no variant.** A sum slot is nullable, and a None subject
  falls past every `case V as v:` arm.
- **The binding is immutable**, like every match capture and like a `for`
  loop variable: it cannot be declared `mut`, and a field write through it
  (`el.name = "x"`) is refused. To change the object, write through a stored
  reference (put it in a `mut` list or field, or return it from a task and
  bind that `mut`); it is the same object, so the change is in the tree.
- **After the `match` it follows the capture rule**: it is readable there only
  where every path that reaches the read bound it (every other arm leaves),
  and then at the variant's type.
- **The subject must be a sum and `V` one of its variants, or a protocol and
  `V` a struct that satisfies it.** A plain struct subject is an error (there
  is nothing to test), and so is a struct that is not a variant or satisfier
  (the arm could never match). A dotted name (`xml.Element as
  el`) names a variant of an imported sum.
- **It is not an or-pattern alternative**, like the refinement form. Over a
  fallible result (`T ! E`) it names an error struct of `E` and binds the
  error object, covering that error like `case ParseError(pos, msg):` does.
- **In a generic body** it is accepted in every instantiation: where the
  subject cannot hold the variant (a sum without it, another struct) the arm
  is dead, as `case V(…):` is.

### Constructing: `Pos.of(v)`

The pattern narrows a value that is being **matched**. `<Type>.of(v)` is the
constructor for one that is not — and the only form whose failure can be
**propagated** rather than branched on. It returns an ordinary error union,
`Pos ! RefineError`:

```velo
type Pos = int where self > 0

task cost(p: Pos) -> int:
    """d"""
    return p * 10

task main() -> int:
    """d"""
    match Pos.of(5):              # handle it where it happens
        case RefineError(name, code):
            return 0
        case p:
            return cost(p)        # `p` is a Pos
```

```velo
task priced(n: int) -> int ! RefineError:
    """d"""
    p: Pos = Pos.of(n) !          # or PROPAGATE, and read straight down
    return cost(p)
```

**`RefineError` is the third ambient builtin error struct** (after `IoError`
and `ValueError`; `EOFError`, from `input()`, is the fourth), with two fields: `name: str` — the refinement that refused
the value — and `code: int` (1700). There is **one** of it for every
refinement rather than one error type per refinement: the name is what
discriminates, and a type per refinement would multiply the surface for no
gain. Like the others, the name is reserved — but only once something
actually **constructs**: a program that declares refinements and never calls
`.of` may still use the name itself. The offending **value** is not carried:
rendering it would need `str()` of the base, which does not exist for every
base (a `List[int]` has no string form), and a payload that is present for
some refinements and empty for others is worse than none — the caller passed
the value in and still has it.

**`.of` is the only member a refinement type has**, and a refinement type is
neither a value nor callable: `Pos.of` unapplied is an error, so is
`Pos.anything`, and so is `Pos(5)` — each says what the constructor is. A
refinement also **cannot share its name** with anything else declared (a
struct, a task, an enum, a sum, a protocol, a const): one name would
otherwise mean two things in one program.

**The candidate is an ordinary argument**, so it widens the way any argument
does: `Frac.of(3)` on a `float` refinement converts the `3` and tests `3.0`.
This is where the constructor and the *pattern* differ on purpose —
`case Frac as f:` on an `int` subject is refused, because a pattern tests
rather than converts, while a call has always converted.

**A `None` candidate is answered, not fatal.** `NonNull.of(None)` gives you a
`RefineError`, because a struct-based predicate can only test the reference
(see the rule above) and testing a `None` reference is an ordinary
comparison.
This is not a totality guarantee for predicates in general: a predicate is an
arithmetic expression like any other, and `where self > 1 / 0` still faults
when it is evaluated.

**Mechanically it is a synthesized task.** The checker mints one constructor
per refinement that some `.of` names, whose body is the narrowing form above —
so the predicate is tested by the one mechanism that already exists, and
neither backend learns that `.of` is a thing. A program that merely *declares*
a refinement still emits the C it would emit without it; the constructor
appears only when something calls it.

**Not yet implemented:** generic refinements (`type NonEmpty[T] = List[T]
where …`) need grammar that does not exist — `type` takes no parameters
today.

### Struct invariants: `where` in a struct body

A **struct invariant** is a condition declared *with* a struct and checked at
the struct's own check points. It is the sound answer to what the rule above
refuses: a refinement rides a *value*, so it cannot ride a struct — but a
condition that belongs to the type is re-asked every time a value of that type
is made.

```velo
struct Range:
    lo: int
    hi: int
    where self.lo <= self.hi
```

The clause's position is **strict**: after every field, before any method. A
struct carries **at most one** — conditions compose with `and`, so one clause
means one predicate in one place. `where` remains a **soft keyword** here too,
told from a field by the token after it, so `where: int` still declares a
field named `where` in the same struct that carries a clause.

There is a second spelling, which **derives** a struct from an existing one:

```velo
struct Point:
    x: int
    y: int

struct Quadrant1 = Point where self.x >= 0 and self.y >= 0
    """Point's fields, plus a condition on them."""
```

`Quadrant1` gets a copy of `Point`'s **fields** and nothing else. Velo has no
inheritance: `Point`'s methods do not transfer (`q.twice()` is "Quadrant1 has
no method 'twice'"), and the two types are nominally distinct — a `Quadrant1`
does not satisfy a slot naming `Point`. The base must be a plain struct
declared **in the same module**, and it may not itself carry an invariant
(deriving from a derived type is refused for the same reason refining a
refinement is: whether the condition should compose through both levels is an
open question with no precedent in the language to inherit).

**The predicate may read this struct's own, value-typed fields — and only
those.** Per-field conditions and relations between fields are equally welcome
(`self.x > 0 and self.lo <= self.hi`). Refused, each with its own diagnostic:

```velo
where 7 in self.xs        # ERROR — `xs` is carried by REFERENCE
where self.inner.v > 0    # ERROR — a read THROUGH a field, not one of its own
where self.xs[0] > 0      # ERROR — an element is reached through a reference
where str(self) == "S(1)" # ERROR — `self` is not read through a field at all
where helper(self.a)      # ERROR — must be a compile-time constant expression
```

The reference rule is the same one refinements answer to, one level in: the
invariant is re-established by looking at what the fields **hold**, which is a
decidable question exactly when the field's value is its own. An aliased list
could be changed with the struct never touched, and no check point on the
struct could see it — constrain the element type instead. `str(self)` is
refused by the shape of the rule rather than by knowing what `str` does: it is
a **whitelist**, so the next dunder-dispatching form is refused without anyone
remembering to add it.

**The check point is CONSTRUCTION.** Making a `Range` is `Range ! RefineError`
— the same ambient error the refinement constructor raises, carrying the
struct's name and code 1700 — so the failure is a value you handle in a match
arm or propagate with `!`, and the ok half is the plain struct everywhere
afterwards:

```velo
task width(r: Range) -> int:
    """d"""
    return r.hi - r.lo

task spans(lo: int, hi: int) -> int ! RefineError:
    """d"""
    r: Range = Range(lo, hi) !     # propagate
    return width(r)
```

**A construction whose arguments are all compile-time constants is decided at
compile time.** `Range(3, 9)` is proved TRUE and stays an ordinary, infallible
expression — no `!`, no match, no constructor emitted at all — while
`Range(9, 3)` is a **compile error** rather than a fault on the first run.
(The fold covers int and bool comparisons; a float or string comparison simply
declines to the checked construction, which costs a `!` and nothing else.)

**Mutation is a check point too, and a breaking write FAULTS.** Assigning to a
field of a struct that carries an invariant re-tests the predicate right after
the write — `r.lo = …`, `r.lo += …`, a method writing `self`, a `mut`
parameter in a callee, a nested `o.r.lo = …`, an element `xs[0].lo = …`:

```velo
task widen(mut r: Range, hi: int) -> int:
    """d"""
    r.hi = hi          # keeps `lo <= hi` -> proceeds
    return r.hi

task wreck(mut r: Range) -> int:
    """d"""
    r.lo = 99          # breaks it -> the task FAULTS here
    return r.lo        # never reached
```

**Construction hands back a value; a breaking write faults**, and the split is
deliberate. Constructing can fail on data the program did not choose — a
parsed pair, two numbers a user typed — so there is something for a caller to
*do*, and the failure is a value (`Range ! RefineError`). A write that breaks
the invariant is the program contradicting itself; there is nothing sensible
for a caller to do about it, so it is a **fault**, like an out-of-range index.
(The same line `argparse` draws between a bad argument and a bad argument
*spec*.) A fault is not catchable: the task ends with `RefineError`'s code
1700, and both backends report the identical message naming the type
(`'Range' broke its invariant`, gitea #361) — the native side bakes the
invariant's type name into the emitted literal at compile time, since it is
known statically there. **Both name the breaking write's position** (see
[Runtime faults](ref-02-diagnostics-error-warning-note.md#runtime-faults-pathlinecol-runtime-error)): the fault
builtin's spliced call is stamped from the assignment, so the report points at
the statement that broke the invariant rather than at the `where` clause.

**The check fires AFTER the write**, so a broken value really is in the struct
at the moment the fault is taken. That is not observable from inside the
program — a fault skips the `defer` edges too — but it is the semantics, and
it is what makes the rule decidable: "would this write break it?" is not a
question an arbitrary `+=` can be asked, while "does it hold now?" always is.

**Only the innermost owner is checked.** `o.r.lo = 1` re-tests `Inner`'s
predicate, not `Outer`'s, and nothing is missing: a predicate may not read a
by-*reference* field (the rule above), and a struct field is one — so
`Outer`'s predicate could not mention anything reachable through `r` in the
first place.

**A destructuring or chained store is one write.** `r.lo, r.hi = 1, 2`
(and `r.hi = r.lo = 0`, nested target lists, a starred field, a method's
`self.lo, self.hi = lo, hi`) re-tests each owner's invariant **once, after
the statement's last store**, so moving a `Range` from `(10, 20)` to `(1, 2)`
this way never sees `(10, 2)`; a result that breaks it faults at the
statement, like a single store (a fault part-way through, such as an
element index out of range after the field store, leaves the owner as
stored so far, as any fault does). A statement is refused when its other
stores may change which value a stored field belongs to before that
re-test (`r.lo, r = 0, q`, `xs[i].lo, i = 2, 1`, `xs[0].lo, xs[0] = ...`),
or when it runs code after a field store, so user code would see the
invariant broken (a `__setitem__` element target or a `__getitem__` read
for a nested target list: `r.lo, bx[0] = 1, 2`; `bx[0], r.lo = 2, 1` is
fine); store the field in a statement of its own.

Separate field writes are **order-dependent**: each statement is re-tested.
Writing `lo` first passes through `(1, 20)`, which holds; writing `hi` first
passes through `(10, 2)`, which does not — and faults. Both measured. So a
per-statement update is fine when every intermediate state holds, and the
programmer has to reason about the order to know that it does. Building a new
value — `r = Range(1, 2) !` — or one destructuring store has no intermediate
state and needs no such reasoning.

**One shape is refused**: a target whose base contains a **call**
(`pick(xs).lo = 1`). The check re-reads the base to reach the object that was
written, and calling again could hand back a different one — so the check would
silently test something the program never wrote. Bind it to a name first.

Methods are otherwise ordinary; one that only *reads* `self` is fine.

**A generic struct may not carry an invariant yet**, in either spelling. And,
like a refinement, an invariant-carrying struct **cannot share its name** with
anything else declared.

**`age: Pos` and a struct `where` are different things, deliberately.** A
field typed as a refinement carries the condition *with the value*: it is
checked at every assignment into that field, and `w.age` reads back **as a
`Pos`**, so a plain `int` cannot get in (`WithField(5)` is "field 'age' of
'WithField' expects Pos, got int" — you construct the `Pos` first). A struct
`where` is checked at the **struct's** check points, and `r.age` reads back as
an ordinary `int`. Use the field type when the constraint is about one value
wherever it goes; use the struct clause when it is a relation between fields,
or when you want the plain field type back out.

**A derived pair converts both ways, explicitly.** `struct X = Base where …`
gives the two types the same fields, so there is a copy in each direction —
and each is spelled as a construction:

```velo
b: Base = Base(1, 5)
match X(b):              # Base -> X: copies the fields, CHECKS the invariant
    case RefineError(name, code):
        return -1
    case x:
        back: Base = Base(x)   # X -> Base: copies the fields, cannot fail
        return x.hi + back.lo
```

Going **in** is `X ! RefineError` — the base value was never checked, so it
may not satisfy the predicate. Going **out** is infallible and types as a
plain `Base`: dropping a constraint cannot fail.

**Neither direction is implicit.** `x = b` and `b = x` stay type errors. Velo
aliases everywhere, so a conversion that fired on assignment would be the
language's one silent copy — and "I mutated it and the other one did not
change" the surprise that follows. The conversion is written where it happens.

**Conversions COPY, never alias**, which is forced rather than chosen: `mut`
is a property of a *binding*, not of a value, so no "the result is immutable"
rule could be sound — the very next binding could be `mut`, and an aliased `X`
would then be invalidated through its base exactly as a refinement over a
struct was.

The copy is **shallow**, and that is sound because of the predicate rule
above: an invariant may read only the struct's own *value-typed* fields, so
nothing it observes can be reached through a shared referent. A **by-reference**
field IS shared — the copy and the original hold the same list:

```velo
mut b: Base = Base(1, [10])    # Base { n: int, xs: List[int] }
#  ...after `X(b)` succeeds as `x`:
b.n = 99                       # x.n is still 1  — value field, copied
b.xs.append(20)                # len(x.xs) is 2  — SHARED referent
```

**Field construction wins a tie.** If the one-argument call is already a legal
field construction — the struct has exactly one field and the argument fits it
— it keeps that meaning, and the conversion is simply unspellable that way.
The shape is reachable in both directions (`struct Base: v: Base` gives its
derivation a single `Base` field; `struct Base: v: X` does the same for
`Base(x)`), and the rule is stated this way round because the alternative
would change what an already-compiling program means.

Only the **derived** form has conversions: the direct trailing-`where` form
has no twin to convert to or from, and says so.

**Mechanically it is a synthesized task and a spliced statement**, so neither
backend learns that invariants exist. The checker mints one checked
constructor per invariant struct that some construction names — body: a `let`,
an `if` and a `fail`, shapes both backends already lower — and rewrites the
construction into a call of it; a program whose constructions all fold emits no
constructor at all. After each checked write it splices
`if not (<predicate>): <hidden fault>("<Name>")`, position-stamped from the
assignment. The one thing the backends did have to learn is the FAULT itself:
a hidden builtin whose name cannot be lexed from source, which the VM reports
through its ordinary task-fault channel and the C backend lowers to the same
latch every other faulting site uses. The two conversions are two more minted
tasks — a task rather than an inline field expansion so the argument is
evaluated once (`X(mk())` calls `mk` once, not once per field) — and the
checking direction simply calls the checked constructor, so there is exactly
one copy of the predicate in the program.

**Where paths meet** (a loop's back edge, an `if` / `match` join) a local
holds only the refinement EVERY path proves. A top-level one that only some
paths prove falls back to its base (`int`). A refinement INSIDE a container
element, dict value, tuple position or function type has no such join, so a
name whose paths disagree on it has "no single type here" and must be rebound
before use. That is deliberately conservative for the immutable shapes (a tuple
position, a function's return), where a join would exist.

