<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
**`d.cancel()` cooperatively terminates the block's OUTSTANDING children** — the
ones running at that point; a `spawn` after it starts normally. It is the only
cancellation verb in the language, and it bounds the WORK, not the scope: the
children are signalled, and the block's own join still waits for each to settle,
exactly as it does without the verb. So `d.cancel()` shortens how long the
children run; it never lets the block outlive them. It composes with the escape
edges — `d.cancel()` then `break` cancels and then joins on the way out — and it
is a statement, not a method call on a value: `d` is a compile-time name, not a
value. Outside any Domain `d.cancel()` is an ordinary method call, so an
unbound `d` there is a compile error. (Naming a DIFFERENT domain is
rejected by the VM compiler but not on the `--emit-c` path, which runs only the
type check — a pre-existing gap shared with `spawn … inside e`.)

⚠️ **Awaiting a cancelled child raises.** A cancelled child never reaches its
normal completion, so it breaks its result future and `await` on it fails with
`VELO_ERROR_FUTURE_BROKEN` rather than yielding a value. Await first, then
cancel — or do not await what you cancelled.

**`with Domain(50ms) as d:` bounds how long the block WAITS FOR ITS CHILDREN.**
The duration is optional (`Domain()` is unbounded, as every Domain was before
it) and is an int of milliseconds — a duration literal reads best, but any int
expression works. On expiry the block cancels its outstanding children and then
joins them, so it is `d.cancel()` fired by a clock: it bounds the WORK, and the
block still never outlives its children. The deadline is absolute from the
moment the block OPENS, so the children's own runtime counts against it.

"Waits for its children" is exact, and it covers five places: the block's
**join**, an **`await`**, a **`select`** (with or without its own `timeout`
arm), a **`recv`**, and a **`send`** on a full channel. On expiry each cancels
the outstanding children; how it then settles differs by necessity:

- an `await` and a `select` RAISE, because the cancelled child breaks its result
  future on the way out and the retry sees it;
- a `send` on a full channel FAILS with "the Domain's deadline expired while
  waiting to send" (so does the post half of an `ask()`, gitea #577), for the
  same reason a `recv` does: cancelling the block's children does not DRAIN a
  channel, so waiting again would simply hang out the bound;
- a `recv` FAILS with "the Domain's deadline expired while waiting to receive",
  because cancelling does not make a channel produce a value — a recv whose
  sender is gone would otherwise re-park and the bounded block would hang
  regardless.

What is NOT bounded is the owner's own parks: a `time.sleep` you wrote inside the
block runs its full duration, because that is the owner choosing to wait, not
the block waiting on a child. Bound those with `select`'s `timeout` arm, which
composes — inside a bounded block the two deadlines coexist and whichever comes
first wins.

**A SYNC CALL to a task that parks IS bounded** (gitea #383, ruled
2026-10-09). A plain `r: int = fetch(x)` inside the block, where `fetch`
parks anywhere (a `time.sleep`, an `await`, a `recv`, an fd wait — directly or
through calls of its own), is an implicit child of the block: it runs as
`spawn` plus an immediate `await`, so the deadline cancels it like any other
child (a sibling's FAULT does not — see below), and the call then FAULTS the
block with the Domain's own deadline outcome, `the Domain's deadline
expired` (the text an `await h ! TaskFault` of a deadline-cancelled child
reads), blamed at the CALL line (DEC-2048-1). That holds whether or
not the callee would have faulted itself: a cancelled child is not a fault
(DEC-FP-9), but the caller's implicit await of it is. Nothing after the call
runs and the callee's own fault (if any) is never reached, but the cut
callee's armed `defer`s (and those of the callees below it, innermost first)
DO run, before the caller faults at its call line — unless one of them
faults, in which case that fault, at the defer's line, is the one reported. Through a chain of sync
calls the OUTERMOST cut call is the one blamed, since cancelling its child
takes the whole subtree. What is unchanged: a call the deadline does not catch
in flight (it finishes in time, or never parks) behaves exactly as without a
deadline, and the owner's own parks stay unbounded as above. Both backends
agree — the VM, which runs such a callee as frames of the caller's own task,
used to treat the callee's parks as the owner's and ignored the deadline.

**A SIBLING's fault does NOT cut a sync call in flight** (gitea #407, ruled
2026-10-12). The implicit child above is cut by the block's deadline and by a
cancel of the calling task itself, but not by the cancel a faulting sibling
triggers in the block's other children: the call runs on, and the sibling's
fault surfaces at the caller's next `await` of that sibling or at the block's
join (the propagation point is the drain). So a callee that faults reports its
OWN fault, at its own line, whichever of the two faults happened to be seen
first; one that returns lets the caller carry on until it awaits the failed
sibling. Both backends agree: on the VM the callee is frames of the caller and
never was a child. The cost is promptness — a long sync call is not interrupted
by a sibling's fault.

```velo
with Domain(50ms) as d:
    a = spawn slow() inside d      # cancelled at 50ms if still running
    c = spawn quick() inside d
    r = await c
```

A deadline the children beat costs nothing — nothing is cancelled and the block
behaves exactly as an unbounded one. `Domain()` and `Domain(None)` are
unbounded; `Domain(0ms)` FAULTS like a negative deadline (it would expire at
once; a sub-millisecond literal rounds UP to 1 ms, never to 0), so code whose
computed duration may be 0 branches to the literal `Domain()` or
`Domain(None)` for "no bound" (DEC-TIMEOUT-7 (a)). (A `select`'s
`timeout 0:` arm POLLS instead, trying every case once and then running its
body, DEC-TIMEOUT-6 (a).)

**Both backends.** A bounded Domain lowers natively as well as running on the
VM. It was VM-only until the C backend learned to park every wait on a child
with the remaining budget — while it could only park flat, it DECLINED such a
program rather than emit a Domain that silently never timed out.

The bound covers the BLOCK, not each wait: it is taken when the block opens, so
a wait later in the body gets what is LEFT rather than a fresh full duration.
And nesting uses the TIGHTEST ENCLOSING deadline — an unbounded inner block
inside `with Domain(200ms)` is still bounded by the outer one, because a
deadline has to mean what it says whatever the block contains.

Every wait on a child is covered: the block's join, an `await`, a `select`, a
`recv`, and a `send` on a full channel. The first three CANCEL the block's
children on expiry and then keep waiting for them to settle — cancelling breaks
their futures, so an `await` raises by itself. A `recv` or a `send`, though,
FAILS on expiry: cancelling children does not make a channel produce a value or
drain one, so waiting again would simply hang out the bound.

**`with Domain(memory=4MB) as d:` gives the block a MEMORY BUDGET** (gitea #22).
`memory=` takes a size literal (`300KB`, `4MB`, `2GB`: ints of bytes in powers
of 1024) of at least `1MB`, or `0` for unbounded, and combines with a deadline
and `isolate=` (`Domain(50ms, memory=4MB, isolate=True)`). The budget covers
the owner's body while the block is open and every task spawned into it; a
nested block's budget counts as well, so the tightest bound wins. A task that
spends it faults with the budget's own code (`the Domain's memory budget (4 MB)
is spent`), which `isolate=True` contains like any child fault; a plain Domain
re-raises it at the join. The budget does not reclaim anything.

It counts ARENA GROWTH ONLY, at zero cost on the hot path: a chunk made,
refitted, moved or freed. Nothing is added to a store or an allocation, and
scheduler structures, channels, shared collections, `@extern` C memory and task
structs are not counted. **The two backends measure different things, so they
trip at different points** (a user-ruled exception to "both backends agree",
limited to WHERE the limit trips): native counts every arena, so every value it
builds; the VM counts only what it keeps in arena chunks (dicts, sets, list
cells, structs), never its strings, lists, tuples, tensors or generator
records. A string-heavy program is bounded natively and may never trip on the
VM. Budget with a 10x margin, never to the byte.

**`with Domain(session=s) as d:` runs the block under a SESSION** (gitea
#1537, `os.Session`, docs/os-api-design.md 7.1): the owner's body and every
task spawned into the block, and their own children, resolve relative paths
against `s`'s working directory, and an `os.chdir` there moves `s`'s. The
value is any `os.Session` expression, evaluated once before the block opens,
as a deadline is; it combines with a deadline, `isolate=` and `memory=`. Every
edge that leaves the block (its end, `return`, `fail`, `break`, a fault, a
cancel) puts the binding back. A Domain given a closed session faults at its
open (`Domain(session=) names a closed session`) and never runs its body.
Each `os.current_session()` is a value of its own, so
`with Domain(session=os.current_session())` holds one until it is closed:

```python
import fs
import os

task main() -> None ! IoError:
    s: os.Session = os.new_session("build")!
    with Domain(session=s) as d:
        fs.write_file("log.txt", "in build/")!
    os.close_session(s)
    return None
```

`debug.tasks_memory_bytes(i)` reads a task's count in a `ps` report row (the
`MEM(KB)` column of `ps` and `top`): the bytes its own chunk events hold on its
current budget, 0 for a task under none. It is approximate like the budget:
an owner that frees a chunk a child made lowers its own count (the budget
itself is credited right). See
`docs/domain-memory-budget-design.md`.

An owner may also `recv` in a **loop**, draining a channel its children feed
for as long as it likes before the drain-join.

Two things can grow in that shape, and they have different fixes. The channel's
**queue** grows when an eager producer outruns a cooperative consumer — bound it
with `Chan(N)`. The receiver's own **memory** depends on the bound value: when
the compiler can see that a by-reference element does not outlive its iteration,
each `recv` releases the previous element's storage and the loop runs flat
however many messages it takes. When it cannot — a value aliased to a name
outside the loop, a tuple read by index, a sum consumed by `match` — the storage
is instead held until the task ends, so the receiver grows with the message
count *even on a bounded channel* (measured: ~1.8 MB at 200 messages against
~13.7 MB at 20 000). If a long-running drain loop needs to stay flat, keep the
received value's use inside the iteration.

Two placements still take a send only on the VM: the body of a `recv` loop (the
receive-then-forward shape) and a `select` arm.

`recv` is a **park** wherever it stands — a single `v = recv(ch)` needs no
surrounding loop, and a Domain **owner** may receive directly from the children
it spawned instead of delegating to a consumer task
(`examples/chan_owner_recv.velo`). A by-reference element adopts the sender's
region at the bind whether it arrives through one recv or a loop
(`examples/chan_recv_byref.velo`).

Because an unbounded `send` never parks, a task that only *sends* is an
**ordinary function**: call it, do not `spawn` it. So the producer side of a
channel program factors into plain helpers while the consumer — which parks
on `recv` — stays a spawned child (`examples/chan_sync_helper.velo`). The
exemption is exactly as wide as the "never parks" claim: in a program that
mints a BOUNDED channel anywhere, a send is a park point, so a send-bearing
task is a child again like any other. Pick one role per task, too — a task
that is both `spawn`ed and called is a C-backend decline for now.

`recv` parks the task when the channel is empty and is woken by the next
`send`. Unlike a struct/list/dict/set, a channel
**may cross a `spawn` boundary** — that is its purpose: a spawned child borrows
the same cell to talk to its parent or a sibling (both hold a borrowed pointer to
the parent-pool-owned cell, like a future; the nursery joins every child before
the pool is freed). It is a **VM-only** feature: `recv` can suspend
mid-expression, like `time.sleep`/`spawn` in a called task. Several receivers may park on one channel (they share a wake
future; a send wakes them and one takes the value); a channel is not a top-level
result. `close()`/`for v in ch` iteration are a planned follow-up
(`examples/channels.velo`).

**Reflection.** A task's compiled info is readable through its **code name**
(the task, not a value) via Python-style dunders: `sorter.__name__` and
`sorter.__doc__` (the docstring's first line) are `str`, `sorter.__flags__` is
`int`. These fold to constants at compile time (no runtime task object), and a
local variable of the same name shadows the task. An unknown reflection
attribute is a compile-time error (`examples/reflection.velo`).

A bare **`__name__`** is the name of the module it is written in, Python's:
the dotted import path (`gpu.cuda`, however an importer spells or aliases
it) in an imported module and `"__main__"` in the entry module (the file
`velo` runs or emits; in a unit built with `--emit-lib` or `--emit-module` it
is the unit's own name, the file stem, so two libraries differ). It folds to
a `str` constant at compile time, in any expression, a `const` included; a
local named `__name__` shadows it. Its use is `logging.get_logger(__name__)`.
A macro's template that reads it and is expanded in another module is refused
(it would name the caller's module); `@capture(__name__)` names the caller's on
purpose.

**Strings** come in two forms: a single-line `"…"` (`\n` `\t` `\r` `\"` `\\`
escapes; a raw newline is an error) and a **triple-quoted `"""…"""`** that spans
lines and may contain lone `"`/`""` (same escapes; used mainly for multi-line
docstrings). There is no `f"""…"""` (f-strings are single-line).

A **raw string `r"…"`** takes its body verbatim — no escape is decoded, so
`r"\d\w"` is the four bytes `\d\w` and `len(r"\n")` is 2, not 1. It is Python's
raw string, meant for backslash-heavy text (regular expressions above all — a
pattern in a normal string is a doubled-backslash war). The `r"` prefix is
enough for the decoder to pick the raw path (no per-node flag), and the lexer is
still escape-*aware* so `\"` does not end the string (`r"a\"b"` is four bytes);
the one thing it cannot spell is a trailing lone backslash, exactly as in
Python. Raw strings are single-line only for now (`r"""…"""` is a follow-up), and
a docstring is always a plain `"""…"""` — `r"…"` in a docstring slot is an error.

Type annotations are now **statically checked** (`src/velo/lang/typecheck.c`, a
shared pass run before both backends, so a type error is reported identically by
each). Types are `int` / `float` / `bool` / `None` / `list` (with a tracked
element type) / `future`; the rules are minimal — exact match with `int`
assignable to `float` (numeric widening), `bool`/`None` distinct, and call
arguments and annotated return types are checked. Conditions and
`and`/`or`/`not` operands are **bool-only** (see "No truthiness" below). An
**annotated** local (`x: int`) is fixed to its type; an
**inferred** local (a bare `x = e`) takes its type from the assignment and is
re-inferred on reassignment (so re-typing a variable, e.g. through true division,
is fine). A **task parameter must be annotated** (an unannotated parameter is a
compile-time `VELO_ERROR_LANG_TYPE`); an **unannotated return type is inferred**
from the task's `return`s and propagated into its signature, so a call resolves
to a concrete type. A task that returns no value has type `None`; this may be
written explicitly as `-> None` or left to inference. **Struct methods infer
the same way** (a fixpoint resolves forward references, cross-method chains
and recursion regardless of declaration order), with two exceptions that keep
requiring the annotation: the dunders (`__str__` & co. — their contracts
validate the annotation itself) and the methods of a **generic** struct
(checked per instantiation, after the inference pass). No value is dynamically
typed.

**Rebinding a sum-typed local** follows the same two rules, and the
difference is what a store DOES (gitea #774). An annotated local is
WIDENED into: `mut s: Shape = Circle(1)` then `s = Square(2)` stores the
Square as a `Shape`, and `s = 5` is a type error (`cannot assign int to 's'
of type Shape`). An inferred local is REBOUND at the value's own type:
`mut v = 4`, `v = mk_shape()`, `v = 5` makes `v` an `int` again (5), and
`w = mk_shape()` then `w = Circle(2)` makes `w` a `Circle` whose `w.r` reads
2 -- never a `Shape` still holding it. A `None` assigned to a local whose
type can hold it leaves the storage where it is; the name's type is then
`None`. Paths that rebind differently meet with "no single type here", as
any other retype does. The checker records each assignment's resulting type
on its target and both backends bind by that record, so they cannot read
the rule two ways. Natively a retyped local is one C variable per (name,
type) in a plain task, and one member per (name, type) of the frame that
carries it across a suspension -- a lazy generator's step struct, an async
task's struct -- so a retype across a `yield`, an `await`, a `select` arm or
a `with Domain()` body lowers too (gitea #782) -- including a park that
binds the name itself at its new type: an `await` / `recv` / socket /
sync-call-to-async bind (`v = await h`, `v = slow(5)`), a `v += await h`, a
`select` capture, a resumable loop's variable (gitea #800).

### Every path must return

A task or method whose return type is **not `None`** (nor `None ! E`, whose
end is an implicit `return None`, the ok half) must `return` (or `fail`) on
**every** path. A body that can reach its end without producing a value is a
compile error, and it comes from the shared checker, so both backends reject it
identically:

```python
task pick(n: int) -> int:      # error: task 'pick' can reach the end of its
    match n:                   # body without returning a value; its declared
        case 1:                # return type is int, so every path must end in
            return 10          # a 'return' (or 'fail')
        case 2:
            return 20
```

This is not a lint. Before the rule that program answered **-1** natively and
**0** on the VM (`tools/parity.sh`: `DIVERGE`), and its `-> str` twin
**segfaulted on both backends** — a silent disagreement between the two, which
is the one defect class this project treats as unshippable. And since a
refinement signature (`-> Pos`) is writable, a fall-off could mint a value that
violates its own refinement with no diagnostic at all.

A statement **terminates** — ends every path through it — when it is:

- a `return`, or a `fail` (a `fail` satisfies the rule exactly as a `return`
  does);
- an `if`/`elif`/`else` chain **with an `else`** whose every branch terminates.
  A chain ending in `elif` leaves a path that runs no arm at all;
- a `match` whose every arm terminates **and** in which some arm is an
  **unguarded** `_` or bare capture — that catch-all is what makes an ordinary
  `match` total, since there is no exhaustiveness check and an unmatched
  subject simply falls through — **or**, over a non-`@flags` **enum**
  subject, whose arms' plain member patterns cover every member instead, or
  over a **sum** subject, with an unconditional arm per variant **and** an
  unguarded `case None:`, or over a **tuple**, whose unguarded arms together
  cover every combination of its positions (see below);
- a `with Domain(…)` block whose body terminates. The body runs
  unconditionally, and a `return` inside it joins the block's children on the
  way out;
- a `while True:` loop that no `break` leaves (an unlabeled one directly in
  it, or `break <its label>` from any depth): it can only end through a
  `return` or `fail`. This is also the loop a self tail call becomes ("Self
  tail calls run as a loop").

**A complete sum dispatch is not total either** — which surprises people, and
surprised a first cut of this rule. `type Shape = Circle | Rect` looks closed,
but a struct / sum / protocol slot is a **nullable pointer**: `None`
type-checks into a `Shape`, matches neither `case Circle(…)` nor
`case Rect(…)`, and falls straight through. Measured with the sum arm in place,
a `-> str` task shaped exactly that way still segfaulted on both backends. So a
value-returning sum dispatch needs either a `case _:` or an unguarded
`case None:` beside its variant arms: with one arm per variant whose pattern
takes every instance (`case Circle(r):` with only captures and `_` fields,
`case Circle as c:`, or an or of such patterns), none guarded, plus the
`None` arm, every value has an arm, and the match is total:

```python
task area(s: Shape) -> int:
    match s:                # total: every variant and None have an arm
        case Circle(r):
            return r * r
        case Rect(w, h):
            return w * h
        case None:
            return 0
```

A guarded arm, a literal field (`case Rect(w, 0):`) or a guarded
`case None if …:` does not count, and over a `Shape | None` subject the same
rule holds.

**A complete ENUM dispatch IS total, and this is the one exception** — an enum
slot is not a nullable pointer (`None` does not type-check into an enum), so
there is no null subject a complete member dispatch could fail to match. A
`match` over an enum subject whose arms' plain member patterns cover every
member — the union across arms, an or-pattern's alternatives included — needs
no `case _:`:

```python
enum Color:
    RED
    GREEN
    BLUE

task name(c: Color) -> str:
    match c:                # no `case _:` needed: every member has an arm
        case Color.RED:
            return "red"
        case Color.GREEN:
            return "green"
        case Color.BLUE:
            return "blue"
```

`@flags` enums are carved back out: a combination value (`RED | GREEN`)
matches no single member, so an all-members match over a `@flags` enum still
falls through and still needs the `case _:`. A guarded arm
(`case Color.RED if cond:`) never counts toward coverage either — a guard can
be false at runtime, the same reason an unguarded wildcard/capture is what
makes an ordinary `match` total.

**A TUPLE dispatch is total when its arms cover every combination**, with no
one arm taking everything. Each position is split the way the rules above
split a lone subject: a sum into its variants **and** `None`, a struct into
itself and `None`, a non-`@flags` enum into its members, a `bool` into `True`
and `False`, a nested tuple into its positions; any other type only by `_` or
a capture. A position pattern counts under the same conditions (only captures
and `_` fields, `case V as v:`, an or of such), and an arm with a guard or a
refinement capture counts for nothing:

```python
task f(p: Shape, q: bool) -> int:
    match (p, q):           # total: (Circle, *), (Rect, True/False), (None, *)
        case (Circle(r), _):
            return r
        case (Rect(w, h), True):
            return w
        case (Rect(w, h), False):
            return h
        case (None, _):
            return 0
```

Exempt are a `None` return — declared or inferred, since there is no value to
produce — and a **generator** (`-> yields T`, whose `return`s are bare and
whose fall-off *is* normal exhaustion). An **unannotated** task whose return
type is inferred as non-`None` is not exempt: a `return 5` on one path makes it
`-> int`, and the other path is precisely the bug.

The analysis is deliberately conservative — a shape it does not model is
rejected, which is a diagnosable compile error rather than a silent
disagreement. A **loop is never a terminator**, `while True:` with no `break`
included, and neither is a `select`; put a `return` after it. And the guarantee
is over every task that reaches a backend, not every task written: a **generic**
task is checked per instantiation, so one that is never called at a concrete
type is never checked at all (it is rejected for being uninstantiated instead).

The **built-in type names are reserved** (`int` / `float` / `bool` / `str` /
`None` / `range` / `list` / `List` / `dict` / `Dict` / `set` / `Set` / `tuple` /
`Tuple` / `Chan` / `File` / `Socket` / `Func`, and the future-reserved `any`): a
`struct`, `enum`, `protocol`, `sum`, or type parameter cannot be named like one,
so a bare `x: List` is never ambiguous between the built-in and a declaration.

### The language is statically typed — no `any`, no boxing

Every value has a concrete static type. There is **no gradually-typed `any`
escape hatch** and **no boxed runtime value**: the C backend (`velo --emit-c`)
lowers a program to native C over real machine types (`int64_t`, `double`, a
`struct` pointer, `velo_cgstr`), never a tagged union, and the VM and the C
backend run the *same* checker so both backends accept and reject identically. When
a construct cannot be typed statically, the fix is to **make it static**, never
to reach for a boxed / untyped fallback:

- A value that is one of several struct types → a **sum type** `type X = A | B`
  (a nominal tagged union, dispatched by `match`), not an untyped `any`. A
  **container of a sum or protocol** — `List[Shape]`, a `Dict` VALUE, a tuple
  position, or a struct FIELD — also lowers natively: each element rides the
  container's 64-bit slot as an arena-minted, immutable `{tag, obj}` cell (no
  boxing), and crosses a task boundary by a per-element deep copy. See
  `examples/list_of_sums.velo` and `examples/protocol_list.velo`.
- A container → a **typed element** (`List[int]`, `Dict[str, int]`); a bare
  `list`/`dict`/`set`/`tuple` is a type error.
- A channel → a **concrete element type** (`Chan[int]`, `Chan[str]`,
  `Chan[Point]`); an unannotated `Chan()` is a type error. A scalar payload
  rides as a raw 64-bit slot and a by-reference one as a deep copy in a
  transferable region — never a boxed value.
- Rendering a struct → the **`__str__` interface** (a struct without one prints
  as the opaque `#<Name>`), not a runtime type tag walked by a generic renderer.
  `print(…)` — to stdout or a `file=` — renders each value directly by its
  static type, so no argument is boxed.

> **Future direction (not yet implemented).** An explicit `any` may return, but
> only as an *opt-in* escape hatch in the spirit of C's `void *`: the programmer
> keeps the real type information somewhere else and casts explicitly. It would
> never be implicit dynamic typing, and would never reintroduce a boxed value.

**List element types** are tracked: `List[int]` makes indexing and the `for`
loop variable typed, and a literal infers its element type (folding `int`/`float`
by widening — `[1, 2.0]` is a `List[float]`). Because lists are mutable, element
types are **invariant** (a `List[int]` is *not* a `List[float]`); a bare `list`
(no element type) is a compile-time `VELO_ERROR_LANG_TYPE` — every container
annotation must name its element type. A conflict is likewise a
`VELO_ERROR_LANG_TYPE`. The widening applies only to the elements themselves:
nested containers join only when their element types are equal, so
`[[1], [2.0]]` and `[None] if c else [1]` are conflicts, while an empty
literal takes the other side's element type (`[] if c else [1]` is a
`List[int]`) (gitea #595).

**Immutable by default (`mut`).** A binding and a parameter are **immutable**
unless declared `mut`, and the four in-place mutations — `xs.append(v)`,
`s.add(x)`, `xs[i] = v`, `obj.f = v` — are a compile error through an immutable
root (`cannot mutate 'x': it is immutable`). Rebinding (`x = e2`) is always
allowed — immutability is about mutating the *value* in place, not the variable.
So a task that mutates a compound declares it `mut`:

```python
task grow(mut xs: List[int]):     # a mutating parameter
    """..."""
    xs.append(99)

task main() -> int:
    """..."""
    ys: List[int] = [1, 2, 3]     # immutable
    # ys.append(4)                # COMPILE ERROR
    mut zs: List[int] = [1, 2]    # mutable
    zs.append(3)
    return len(zs)
```

A method's `self` follows the same rule (gitea #802 M3): `def m(self)` binds an
immutable `self`, and a method that mutates its receiver declares it
`def m(mut self)`. Mutating the receiver means a field store through `self`
(`self.n += 1`), a container mutator on a field of it (`self.xs.append(v)`),
or a call of another `mut self` method through it; any of these in a plain
`self` method is a compile error whose message names the fix, the
`def bump(mut self)` declaration. Calling a
`mut self` method is a mutation of the receiver, so the receiver's root must be
`mut` like any other mutated value:

```python
struct Counter:
    """..."""
    n: int

    def bump(mut self):           # mutates its receiver
        """..."""
        self.n += 1

    def get(self) -> int:         # read-only: any receiver
        """..."""
        return self.n

task main() -> int:
    """..."""
    c = Counter(0)
    # c.bump()                    # COMPILE ERROR: 'c' is immutable
    mut d = Counter(0)
    d.bump()
    return c.get() + d.get()
```

Two exceptions: an enum's `self` is never `mut` (an enum value has no fields),
and a dunder keeps an implicitly mutable `self` — `__setitem__` exists to
mutate its receiver (so its explicit call `g.__setitem__(i, v)` needs a `mut`
receiver, as `g[i] = v` does), and every other dunder is read-only by its own rule
("Dunders are read-only"). This composes with copy-on-write: a `mut` foreign
argument copies on its first mutation. It is checked statically (the checker);
values remain plain objects at runtime. A `for`-loop variable is always
immutable (there is no `mut for`), so a `mut self` call on it is refused —
index the `mut` container instead (`cs[i].bump()`).

**Immutability follows the value (gitea #802 M4,
docs/mutability-design.md).** A value an immutable binding OWNS is
**frozen**: an immutable parameter, a plain `self`, an immutable local bound
to a fresh value, everything reached from one of those through fields
and elements (`ys[0]`, `t[0]`, `d["k"]`, `d.get(k, v)`, a `for` variable over
it, a `match` capture of it, a conditional either arm of which is), and
every element of a call of a generator that yields what it owns (below). A frozen
value may not be mutated through ANY name, so each way an alias could reach
it is closed, every message naming the origin and offering `mut` there first
and a copy second:

- a `mut` alias may hold it, but mutating through the alias is refused (`mut
  a = ys` then `a.append(3)`: *cannot mutate 'a': it shares immutable 'ys'
  (line 4); declare `mut ys`, or bind a `.copy()`*) — rebinding a `mut` name
  to a fresh value lifts it again, and `.deepcopy()` is offered when the
  mutation reaches a nested value;
- it may not be passed to a `mut` parameter of a task, a method or a protocol
  slot (*cannot pass 'ws' to `mut` parameter 'xs' of 'grow': 'ws' is
  immutable ...*); a `spawn` argument is not refused, the child gets its own
  copy;
- a function type carries its `mut` positions: `(mut List[int]) -> None` is
  the type of `grow` above, a call through such a value is checked the same
  way, and a function with a `mut` parameter does not fit a `(List[int]) ->
  None` slot (a read-only one fits a `(mut ...)` slot). A lambda typed by
  `(mut T) -> R` has a `mut` parameter. A protocol slot's `mut` parameters,
  like its `mut self`, must match the method's exactly;
- it may not be stored into an object the CALLER owns — a field or element
  of a `mut` parameter or of `mut self` (`self.items.append(x)` with an
  immutable parameter `x`): declare the parameter `mut x` (its callers then
  hand over a value they may mutate) or store a `.copy()`.

The rule is OWNER-rooted: an immutable view into a `mut` container is not
frozen, so `for row in grid: mut r = row; r.append(5)` and the swap idiom
(`tmp: Item = items[0]` inside a task whose `items` is `mut`) stay legal —
the program mutates only what it owns.

A fresh value can still HOLD a frozen one: `[ys]`, `Box(ys)`, a shallow
`yss.copy()`, or a `mut` local a frozen value was stored into
(`zs.append(ys)`, `zs[i] = ys`, `b.f = ys`, `d[k] = ys`). Its own object is
free (`zs.append(3)`), but a mutation below it is refused (`zs.append(ys);
zs[0].append(5)`: *cannot mutate a member of 'zs': it holds immutable 'ys'
(line 4); declare `mut ys`, or hold a `.deepcopy()` of it*), as is passing
it to a `mut` parameter whose type has such members or storing it into the
caller's object; an element taken out of it (`zs.pop()`, `zs[0]`, a `for`
variable) is frozen. Because the store marks only the local it goes
through, a frozen value may not be stored into an object another binding
shares (`mut ws = zs` then `ws.append(ys)`, a `mut` local bound to `b.xs`,
one a lambda captures, or one stored into another container): store a
`.copy()` (or `.deepcopy()`), or declare the original `mut`. A CALL may form
such a share too: a callee can store one `mut` argument (or a closure over
one) into another, so passing two whose types can hold one another
(`put(grid, row)`, a `mut self` receiver and its argument, `g.add(row)`)
marks the held one shared, and so does any `mut` argument of a call
through a function value with a `mut` position (its lambda may store it
into a capture) or of a call that hands such a function value over (or one
taking a closure, or a protocol whose slots could): `put(grid, row);
row.append(ys)` is refused, `put(grid, row.copy())` is not. A `mut self`
method called on such a local is not judged by what its body does below
`self`.

**What a generator owns reaches its consumer frozen** (gitea #1338, user
ruling 2026-11-20). A consumer runs while its generator is suspended, still
holding what it yielded. When a `yield` may hand out an object one of the
generator's IMMUTABLE locals owns (`p = P(1); yield p`, a member of it, a
tuple holding it, or what an inner generator of that kind yielded), every
element of a call of that generator is frozen, however it is consumed: `for
q in gen(): mut m = q; m.a = 1` is refused (*cannot mutate 'm': it shares a
value 'gen' yields (line 6); mutate it in 'gen' before the yield, or bind a
`.copy()`*), as is passing `q` to a `mut` parameter, in a comprehension
too. It is a property of the generator, not of whether the call pulls
lazily, so the collected `mut xs = gen()` holds frozen members:
`xs.append(p)` is fine, `xs[0].a = 1` is refused although the generator has
finished. Mutate a `.copy()` of the element (a `.deepcopy()` when what you
change is nested inside it), or make the change in the generator before the
`yield`. A generator that owns nothing it yields is unaffected: a fresh
temporary (`yield P(i)`), a `mut` local, or a parameter's elements, which
are frozen exactly as the argument is (`enumerate(ys)` over a `mut ys`
hands out elements the loop may mutate). A conditional, a branch join, a
literal or a container that may hold either a parameter's object or an
owned one counts as owned. Not yet covered: a GENERIC generator (or a
generic struct's generator method), checked per instantiation after its
callers, hands out its elements frozen only as its arguments are,
including what it re-yields from another generator's call (gitea #1371),
and a parameter's default value is treated as the caller's (gitea #1372). A task
that returns a generator
call's collected list (`return gen()`) hands out an ordinary fresh list:
the generator has finished by then.

One instantiation of a generic over a function type serves read-only and
mutating functions alike, so the first call must pass the mutating one
(`apply(show, ys)` then `apply(grow, ys)` is refused; the other order is
accepted).

**Optional parameters + keyword arguments.** A parameter can carry a **default
value** (`greeting: str = "Hello"`); omit that argument at the call site and the
default is used. Optional parameters must follow the required ones. Arguments may
also be passed **by name** in any order (`greet(name="Velo", punct="?")`), after
any positional ones. The checker resolves each call — positional args fill from
the left, keyword args bind by name, remaining parameters take their defaults —
and rejects a missing required argument, an unknown or duplicated keyword, or a
positional after a keyword. **Arguments evaluate left to right as written**,
keywords included, as in Python: `f(b=g(), a=h())` runs `g()` before `h()`
whatever the parameter order, in every call form (a task, `@native` or
`@extern` call, `spawn`, a generator, `**kwargs` extras, a self tail call;
`print`'s keywords too). A `spawn` copies a by-reference argument (a list,
struct, tuple, ...) **where it is evaluated**, so a later argument's effect
on the same object does not reach the child: `spawn child(xs, push(xs, 1))`
hands it the list as it was before the push, and `spawn child(b=push(xs, 1),
a=xs)` the list after it. A sync call to an async task, like any call, sees
each argument as it is once every argument has run (gitea #1369). An
omitted parameter's default is evaluated **after every written argument**, in
parameter order (Python evaluates a default once,
where the task is defined; velo has no such moment). Defaults are evaluated
**fresh at the call site on every call**, so a mutable default (`= []`) is
never shared between calls (no
Python "mutable default argument" trap). A default is evaluated in the scope
where its task, method or struct is **declared**: it names that module's tasks,
constants, structs and imports, never a local of the caller, so a caller's
`helper = lambda: 99` does not answer for a default's `helper()` (gitea #2084),
and it cannot reference another parameter. Both backends bind
identically (the shared `velo_ast_bind_call`). This applies to **task** calls,
**`spawn`**ed calls and **struct and enum method** calls
(`def scaled(self, k: int = 2, *, add: int = 0)`; `p.scaled()`,
`p.scaled(add=1)`), generic and parking methods included (gitea #2072).
`self` and a dunder (`__eq__`, `__add__`, ...: the language calls it with its
fixed parameters) take no default, and a method takes no `*args` /
`**kwargs`. A **protocol** method signature declares no default: a call
through a protocol passes every argument, by position or by the names the
signature gives them, while an implementation's own defaults serve a direct
call on that struct (DEC-2072-1). See `examples/default_args.velo`. The declared type is
the default's expected type, exactly as it is a call argument's, so a lambda
default infers its parameters from it (`g: (int) -> int = lambda x: x * 10`,
gitea #666).

**A default value cannot propagate an error with `!`** (gitea #291) — a default
runs with no call site in scope yet, so there is no caller for a postfix `!` to
propagate an error TO. This is rejected identically for a **parameter** default
and a **struct field** default, whether or not the enclosing task/method is
itself fallible, and whether the `!` is a bare root of the default or buried
inside a nested call argument or an f-string hole — one dedicated diagnostic
(`'!' inside a default value: ...`) covers every shape. Make the parameter
required (drop the default) and let the caller decide, or call the fallible
operation elsewhere and handle it with `match`.

**Keyword-only parameters.** A bare `*` in the parameter list marks a boundary:
every parameter **after** it is *keyword-only* — it must be passed by name, never
positionally.

```python
task make_box(w: int, h: int, *, filled: bool = False, label: str) -> Box:
    """..."""
    ...
make_box(4, 3, label="crate")            # w, h positional; label/filled by name
make_box(4, 3, filled=True, label="x")   # keyword-only args in any order
# make_box(4, 3, True, "x")  ← error: too many positional arguments
```

Keyword-only params make an argument's meaning explicit at the call site (no
mystery booleans), and — being name-bound — a *required* keyword-only param may
follow an *optional* one, unlike positional params. They combine with defaults
as expected. Same shared binding, so both backends agree.

**Positional-only parameters.** A bare `/` in the parameter list ends the
*positional-only* parameters: every parameter **before** it is passed by
position, never by name (`task f(a: int, b: int, /, c: int = 0)`; `f(a=1, ...)`
is an error naming the parameter). Parameters after the `/` take a position or
a keyword as usual, and the `/` comes once, before any bare `*`. The shared
binder enforces it, so both backends agree. A keyword named like a
positional-only parameter goes into `**kwargs`, if the task has one. A macro
that reflects the task through the `ast` module sees it as
`Param.positional_only`, and a reified `positional_only` prefix keeps the `/`.

**Spreading a tuple at a call (`f(*t)`).** `*t` as a call argument passes the
positions of a tuple as positional arguments: `add3(*t)` with
`t = (1, 2, 3)`, `add3(7, *(8, 9))`. The tuple's length is its type, so the
call is checked like one written out; `t` must be a name, field,
constant-index read or tuple literal (bind anything else first), and the
spread comes before any keyword argument. A list cannot be spread: its length
is not static. **`**d` at a call site is DROPPED by design** (a dict's keys are
not static; pass the values by keyword), and the parser says so.

**Variadic parameters (`*args` / `**kwargs`).** A trailing `*args` parameter
collects any *extra positional* arguments into a **list**; a trailing `**kwargs`
collects any *extra keyword* arguments into a **dict** (with string keys). They
come after the ordinary parameters, in the order `*args` then `**kwargs`, and
each **must** annotate its element / value type — `*nums: int` is a `List[int]`,
`**opts: int` a `Dict[str, int]`. An unannotated `*args` / `**kwargs` (no
element / value type) is a **compile-time error**: an untyped variadic would be
an implicit `any`, which the static language does not allow (the same rule as an
unannotated ordinary parameter). The same binder fills
them: surplus positionals with no `*args`, or an unknown keyword with no
`**kwargs`, are still errors. Inside the body they are ordinary list / dict
values (`for n in nums`, `opts[name]`). See `examples/varargs.velo`.

> **Containers require a typed element.** A bare `list` / `dict` / `set` /
> `tuple` (an untyped `List[any]`) is a `VELO_ERROR_LANG_TYPE` on **both
> backends** — the VM and the C backend (`velo --emit-c`) alike. Annotate the element type (`List[int]`, `Dict[str, int]`, `Set[int]`,
> `Tuple[int, str]` — a tuple takes one type per position) so every value has
> a static type. The language is statically
> typed: there is no gradually-typed container escape hatch.

**Lists** (`list` / `List[T]`) are growable sequences. Read and write elements
by index (`xs[i]`, `xs[i] = v`, `xs[i] += v`; a negative index counts from the
end, `xs[-1]`; a store runs in Python's order: `xs[f()] = g()` runs `g()`
before `f()`, every plain `=` its value first and then its target's parts
left to right, and an augmented `xs[f()] += g()` reads its target first,
[execution order](execution-order.md) G15), iterate with `for v in xs`, measure with `len(xs)`, and grow
with `xs.append(v)`, `xs.insert(i, v)` or `xs.extend(ys)` (writes require a
`mut` binding, above). `insert` follows Python: a negative `i` counts from the
end, then `i` clamps into `[0, len(xs)]`, so it never faults (`xs.insert(99,
v)` appends, `xs.insert(-99, v)` prepends). `extend` appends the elements `ys`
holds when it is called, so `xs.extend(xs)` doubles `xs` (as Python's does),
and a `for` over `xs` that extends it visits the new elements, as it does an
`append`'s (the loop reads the length at each step). `ys` is a `List` of `xs`'s
own element type; another iterable goes through a comprehension,
`xs.extend([v for v in s])` (bound to a name first, `ys = [v for v in s]`, it
also lowers natively). `xs.pop()` removes and answers the last element and
`xs.pop(i)` the one at `i` (a negative `i` counts from the end, the later
elements move down); an empty list, or an `i` outside `[-len(xs), len(xs))`,
faults. `xs.reverse()` reverses in place and `xs.clear()` empties it. `xs.sort()`
orders in place by `<`, STABLY, and `xs.sort(reverse=True)` descending (equal
elements keep their order; `reverse` is keyword-only, as in Python); it takes a
`List` of any element that orders by `<` (a number, `str`, `char`, `bytes`, a
tuple of those, a struct with `__lt__(self, o: <itself>) -> bool`, or a list of
those); any other element type is a compile error naming it. The scalar elements
sort natively and the rest through the prelude's private `_sort_lt`.
`xs.sort(key=f)` orders by `f(x)`, called once per element (a key that does
not order is a compile error), STABLY, and takes `reverse=` too; it calls the
prelude's private `_sort_key`. `sorted(xs)` (and `sorted(xs, key=f,
reverse=True)`, the same rules) answers a NEW sorted list and leaves `xs` alone,
so an immutable `xs` sorts too; it calls the prelude's private `_sorted`,
`_sorted_lt` or `_sorted_key`. A module's own `sorted` (the `sort` module's,
imported) shadows it. `xs.index(x)` answers the first
position of `x`, `xs.count(x)` how often it occurs and `xs.remove(x)` removes the first
(the later elements move down); `index` and `remove` fault when `x` is not
there. They compare `int`, `float` (by IEEE value: `-0.0` matches `0.0`, a NaN
matches nothing), `str` (by bytes), `char`, `bool` and enum elements, and an
`int` key widens in a `List[float]`; any other element type is a compile error
naming it. All the
mutating ones need a `mut` binding. `xs + ys` is a fresh list of both
(the operands must share an element type; a by-reference element is shared, not
copied), `xs * n` and `n * xs` a fresh list repeated `n` times (empty for `n` of
0 or below), and `xs += ys` and `xs *= n` update `xs` in place (`+=` is
`extend`); an unannotated `[]` has no element type to add, so bind it first. A by-reference element is shared, not
copied. A list is a shared reference — a mutation is
visible through every alias (Python-like) — so element types are **invariant**
(a `List[int]` is not a `List[float]`; write float literals for a float list),
though a single store/append may widen an `int` into a `float` slot. Like a
struct, a list may now **cross a `spawn` boundary** (copy-on-write, see below)
but cannot be a top-level result. Element (and dict key/value) types are **fully
nested**: `List[List[int]]` keeps the inner list type, `List[Point]` keeps the
struct (so `for p in xs: p.x` and `xs[0].field` resolve), and `Dict[str,
List[int]]` is a list-valued map. Literal inference folds the element types
(`[[1], [2]]` infers `List[List[int]]`), and nesting stays invariant
(`List[List[int]]` is not a `List[List[float]]`).

**Tuples** (`Tuple[T1, ..., Tn]`) are **fixed-arity, immutable product
types**, written `(a, b, c)`: one static type per position, heterogeneity
welcome (`t: Tuple[int, str] = (1, "a")`), and the **arity is part of the
type** — `Tuple[int]` is the 1-tuple of int, distinct from `Tuple[int, int]`.
A **constant** index (`t[0]`, `t[-1]`) is bounds-checked at compile time and
yields that position's static type. On a **uniform** tuple (every position the
same type) a *variable* index and `for v in t` also work, exactly as before;
on a heterogeneous one both are compile errors (there is no single element
type — index the positions, or destructure with a `match` sequence pattern
`case [a, b]:`, whose sub-patterns get the per-position types and whose length
must equal the arity). `==` compares same-typed tuples per position, and `<` `<=` `>` `>=` order two
tuples of the same arity (up to 4 positions) lexicographically, as in Python
(`(1, "b") < (1, "c")`); each position is a number, `str`, `char`, `bytes` or
a tuple of those. The positions compare with `==` and `<`, so a `nan` position
makes the tuples unordered, where Python's identity shortcut would not. The comparison reads each position up to twice, so an
operand must be a name, a field, a constant-index read or a tuple literal of
those (`(p.x, p.y) < (q.x, q.y)`); bind anything else to a name first.
Two lists of one element type order lexicographically too (`[1, 2] < [1, 3]`,
a proper prefix first: `[1] < [1, 0]`), with no arity or operand limit: the
element is a number, `str`, `char`, `bytes`, a tuple of those, a struct with
`__lt__(self, o: <itself>) -> bool`, or (recursively) a list of those, and the
elements compare with `<` alone, so two elements neither below the other (a
`nan`) count as equal, unlike a tuple position. Each operand is evaluated once, left first; the comparison is a call
of a prelude helper the checker inserts ([the standard library](ref-11-where-it-s-going-the-vision-condense.md#the-standard-library)). **Destructure** with
`a, b = t` (or `(a, b) = t`, `[a, b] = t` — per-position static types; the
right side, a bare `a, b = b, a` included, is evaluated and unpacked once
before any store, then the targets are stored left to right, so `xs[0],
xs[1] = xs[1], xs[0]` swaps and `ys[1], b = ys` binds `b` to the old
`ys[1]`; a target is a name, an element `xs[i]`, a field `p.f` or a
nested target list, `(a, b), c = t`; one target of a bare target list
may be starred, `a, *rest = xs` / `first, *mid, last = xs`, over a List
only: it takes a new List of what the other targets leave, and a List
shorter than those targets faults ("not enough values to unpack"); a tuple
or str right side, a second star, `[a, *r] = xs` and a starred loop or
comprehension target are refused; a tuple
longer than the targets is refused, and a List, range, bytes, str (counted
by byte) or Array/Tensor (its first axis) longer than them faults
("too many values to unpack (expected N)") before any store unless a
starred target takes the rest; a Dict or Set right side is refused (name
what to unpack, `a, b = d.keys()` / `d.items()`; Python would unpack a
Dict's keys); a struct with `__getitem__` is unpacked through it only when
it also has `__len__` (refused otherwise; a struct without `__getitem__`
projects its fields), which is read once and must equal the target count
("too many values to unpack" / "not enough values to unpack (expected N)"
before any store); a
trailing comma, `x = 1,`, `a, = t` or `for (a, b,) in xs`, is not accepted) and the
chained `a = b = v` (one value, stored left to right, each target under its own
type rule; the targets alias that one value as in Python, a list mutated
through one is seen through all of them; `mut` or an annotation declares a
binding on its own line) and `for a, b in xs` (a target may be a nested list
of names, `for i, (a, b) in enumerate(ps)`, immutable in the body and,
like a plain loop variable, not readable after the loop or in its `else:`;
one parenthesized list, `for (k, v) in d`, is the comma form, and a
parenthesized single name, `for (a) in xs`, is grouping) over a
tuple-element sequence (homogeneous and heterogeneous tuple elements both
lower natively, though a nested `match` pattern on one still runs on the VM);
`x, y = f()` unpacks a
tuple-returning call. There is
no `append` or `t[i] = v` (a tuple is immutable), so tuples need no `mut` and
cross a `spawn` boundary freely. `(e)` is just a parenthesised expression,
`(e,)` is a one-tuple, and `()` is a compile error — there is no zero-tuple
(and arity is capped at 16 elements). There are no *named* tuples (gitea #66):
a struct already is one — it constructs positionally, reads by name, and (via
constant-index projection, see the Structs paragraph below) destructures by
position too.
At runtime the VM represents a tuple as a (tagged) list; the C backend lowers
**uniform** tuples natively through the list machinery, and a
**heterogeneous** tuple as a per-shape by-value C struct (`velo_cgtup_*`) —
literal, constant index, `len`, `==`, `match` destructure, sync
params/returns, a protocol-method return, and the FUTURE boundaries — a tuple
spawn argument (snapshot-copied; the child reads its copy), an awaited
result, and a select capture (str positions re-minted into the crossing
region), and a CHANNEL element (per-position admission; the send's region
carries the re-minted str positions through a by-value slot, the receiver
adopts and derefs at the shape's own type), a STRUCT FIELD (by value; the
per-shape typedef precedes the struct defs), a GENERIC's type argument
(`Box[Tuple[int, str]]` — the field projects the concrete arg), and `print`
(list-style `[p0, p1]`, each position by its own type), and a CONTAINER
element (`List[Tuple[int, str]]`, a dict VALUE — the slot holds an
arena-minted pointer to the immutable shape), and a GENERATOR element
(`-> yields Tuple[...]` — the lazy step machinery hands the shape out by
value) — all lower. `str(t)` and an f-string hole take a tuple and give the text `print`
writes (list-style `[p0, p1]`), on both backends. A tuple whose every
position is an `int` / `str` / `bytes` / `bool` / `enum` / `char` or such a
tuple is a set element and a dict key, compared position by position
(`Set[Tuple[int, str]]`, `Dict[Tuple[Tuple[int, str], bool], V]`); a tuple
holding a float, a struct, an optional or a container is not
(docs/composite-keys-design.md). Natively such a set or dict does not yet
cross a task boundary (a spawn argument, a result, a channel element,
`.deepcopy()`): the program declines to the VM.

**Which POSITION types lower** is a second axis, and the two interact. A
scalar, an enum and a `str` position lower everywhere in the list above. A
**same-typed tuple** position (`((5, 9), "s")`, or the `(i, (a, b))` that
`enumerate` and `zip` yield over a list of pairs) lowers as the list it is at
run time, as does a `List` or `Dict` of such tuples (`("pts", [(1, 2)])`). A
**struct** position (a pointer, the same size class as a `str`; an opaque
`@extern` handle rides here too, being a struct, though a *foreign* pointer
rather than an arena-minted one) lowers on the **sync** axes: a task
return, a sync parameter, a struct field, a struct method's return, a `match`
destructure, and as a **generic's type argument** (`Box[Tuple[int, P]]`).

Three things a struct position does **not** do. A **crossing** — a spawn
argument, an awaited result, a channel element, a select capture — declines,
because the
per-shape boundary copy would copy the position shallowly where it needs a deep
one. A **slot or render** — a `List`/`Dict` element, a generator yield, `print`
— declines because the shape has no name there (`print` has no boundary
involved; it is the render namer alone that refuses). And **`==`** is not a
codegen decline at all: the *checker* refuses `==` on a tuple with a struct
position, on both backends, because a struct compares through its own `__eq__`
and that is not yet threaded through a tuple.

Still boxed (declines to the VM): `==` on a tuple-element container, a lambda /
task-value return, a top-level capture arm (`case n:`) on a tuple subject,
and the boundary crossing of a struct-with-tuple-field or a tuple-element
container. See `examples/tuples.velo`.

**Ranges** (`range` / `range(stop)` / `range(start, stop)` /
`range(start, stop, step)`) are **lazy, immutable** integer sequences. A range
stores only its `{start, stop, step}` and generates each value on demand — it is
**not** a list, so `for i in range(9000000000000000000)` starts instantly and
allocates nothing per element (no materialisation). Iterate it (`for i in r`),
index it (`r[i]`, `r[-1]`) and `len(r)` it in O(1); it has no `append` / `r[i]=v`
(a compile error — a range is immutable), so like a tuple it needs no `mut`.
`step` must be non-zero, and every argument is an integer. Being a per-run pool
object it cannot be sent on a channel (only scalars cross a task boundary).
Bounds are `int64`, so the largest range is `range(9223372036854775807)`; a
range whose element **count** would exceed `int64` (only reachable with a
negative `start`, e.g. `range(-9e18, 9e18)`) still iterates lazily but reports a
`len` clamped to `9223372036854775807`. See `examples/range.velo`.

**User-defined generics** parameterise a struct or task by a type: a generic
`struct Box[T]` / `struct Pair[K, V]` and a generic `task first[T](xs: List[T])
-> T`. They are **type-erased** — a `Box[int]` and a `Box[str]` are the same
struct at runtime, and a generic task compiles once, so generics are entirely a
*checker* feature with **no runtime cost** (the two backends are unchanged):

```python
struct Box[T]:
    value: T

task first[T](xs: List[T]) -> T:
    """..."""
    return xs[0]

task main() -> int:
    """..."""
    b: Box[int] = Box(5)          # T inferred = int; b.value reads as int
    n: int = first([10, 20, 30])  # T inferred = int; returns int
    return b.value + n
```

The type argument is **inferred** at the use site — construction `Box(5)` solves
`T = int`, and a call `first([1, 2, 3])` unifies the argument type against the
parameter type (`List[T]` vs `List[int]`) to solve `T`, then substitutes it into
the return type. A generic-struct parameter threads through too
(`task unwrap[T](b: Box[T]) -> T`). Field access and returns are then **precise**
(`Box[int].value` is `int`, not `any` — assigning it to a `str` is a type error),
and type arguments nest (`Box[List[int]]`). Generic structs may also carry
methods that use `T` (`def get(self) -> T:`). Inside a generic body the type
parameter is an **opaque wildcard** — permissive for assignment and arithmetic,
but not a container (indexing or iterating a bare `T` is rejected); precision
comes at the instantiation boundaries. Structs support up to two type parameters;
a non-generic type takes no arguments; a parameter name can't shadow a built-in
type. Unification also reads a **function signature** (gitea #619): `task
apply[T](f: (T) -> T, x: T) -> T` binds `T` from an `(int) -> int` argument,
and a lambda argument is typed after the other arguments have bound its
parameters (`map1(lambda x: str(x), 7)` binds `T = int` from `7`, then `U =
str` from the lambda's body); a lambda whose parameters no other argument
fixes is an error (pass a typed function value). Deferred lambdas — direct, or
inside a list, dict, set or tuple literal argument (`apply_all([lambda v: v +
1], 3)`) — are checked in **readiness order**, so one lambda's return can bind
the parameter another waits for (`comp(lambda n: n * 2, lambda s: len(s))`
with `g: (T) -> int, f: (str) -> T`), for a task call and a construction alike
(gitea #667, #825). **No construction is left with an unbound parameter**
(gitea #831): a type parameter no argument fixes binds from the **expected
type** — an annotation, a declared return, a parameter type (`o: Only[int] =
Only([])`, `return Only([])` in a `-> Only[int]` task) — and otherwise the
construction is refused with an annotation hint (`o = Only([])` alone: "cannot
infer type parameter 'T' of 'Only'"), exactly as `xs = []` is. An empty
literal typed before a later argument bound its parameter (`Box([], 3)`,
`f([], 3)`) is re-typed against the final binding. A generic struct may be
instantiated at several function types (`Box[(int) -> int]` beside
`Box[(str) -> str]`). See `examples/generics.velo`.

**Const generics** (gitea #49 T1) let a **task** take a compile-time `int`
*value* beside its type parameters. The annotation is the discriminator: a bare
name is a type parameter, `N: int` is a value parameter, and the two mix freely
in one bracket.

```python
task rep[T, N: int](x: T) -> List[T]:
    """..."""
    mut out: List[T] = []
    mut i: int = 0
    while i < N:            # N is a `const` int inside the clone
        out.append(x)
        i = i + 1
    return out

task main() -> int:
    """..."""
    a: List[int] = rep[int, 3](7)    # the WHOLE list, in declaration order
    b: List[str] = rep[str, 2]("a")
    return len(a) + len(b)
```

The rules, and they are deliberately strict — a strict rule can be loosened
later, a loose one cannot be tightened:

- **`int` only.** `bool`, enums and defaults are follow-ons, left out so the
  folding contract has one type to be right about.
- **Explicit, and WHOLE — or inferred from the argument SHAPES.** A task that
  declares a value parameter is called with a bracket giving **every** generic
  parameter in declaration order — a type at each type-parameter position, a
  constant int expression at each value one. A values-only list (`rep[3](7)`)
  is refused. A task with only TYPE parameters takes **no** bracket: those stay
  inferred, which remains their only mechanism. The bracket becomes **optional**
  when every value parameter appears as a dimension in some argument's shape —
  see *Symbolic dimensions* below.
- **Each value argument folds** through the one constant evaluator — a
  literal, a `const`, `@sizeof`, or arithmetic over them. A non-constant is a
  compile error naming the parameter.
- **Clone identity keys on the FOLDED value**, so `f[8]`, `f[4 + 4]` and
  `f[SIZE]` (with `const SIZE: int = 8`) are ONE specialization, and `f[3]` and
  `f[4]` are two. Negative and zero are ordinary values; nothing about a
  dimension count is assumed here.
- **Inside a clone the parameter is a `const` int**: usable in expressions and
  foldable per instantiation, so an `@if N <= 0:` selects a different body for
  each value the way `@typeof` already does. The name is **reserved** inside the
  task — it may be read, never re-bound (no parameter, local, loop variable,
  match capture or field access may spell it), because the clone gets the folded
  literal spliced over every use of it.
- **A ceiling.** `f[N: int]` calling `f[N - 1]` is a legitimate compile-time
  unroll and is exactly how a typo becomes an unbounded clone explosion, so it
  is bounded by the same distinct-instantiation cap a type generic has (64) and
  reports as itself: *"const-generic recursion in 'f' never stops: over 64
  instantiations — 'f[N]' calling 'f[N - 1]' needs a base case (an '@if' on
  the value)"*.
- **An explicit argument is CONCRETE.** A generic may not pass its own type
  parameter on (`inner[T, 2](x)` inside `outer[T]`).
- **Two positions are excluded in T1**, each with its own diagnostic. The
  instantiation must name the task **directly**, so a dotted `m.rep[int, 5](1)`
  is refused — `from m import rep` first. And a **parameter default may not
  read** a value parameter (`task rep[N: int](x: int = N)`): a default is
  evaluated at the caller's site, which the clone's substitution does not
  reach.
- **Tasks only.** `struct Buf[N: int]` is refused with a diagnostic naming the
  decision (DEC-49-T1-SPLIT): a struct's type arguments ride the recorded type
  descriptor, which has no slot for a value. See `docs/tensor-design.md`.

Monomorphization is a front-end pass, so both backends see ordinary cloned
declarations; the clone's name carries the value
(`velo_user_rep___G___int___G___n3`). See `examples/const_generics.velo`.

