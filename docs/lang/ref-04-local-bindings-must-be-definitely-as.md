<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
## Local bindings must be definitely assigned

A local's scope is **flat and function-wide** (naming.md's "one variable per
name" model): a name bound anywhere inside a task or method — inside an
`if`, a loop body, a `match`/`select` arm — is visible for the rest of the
function, not just inside the block that bound it. But a name FIRST bound
on only *some* of the paths that can reach a later read of it is a compile
error, on both backends alike:

```velo
task main(args: List[str]) -> int:
    """m"""
    flag_lines: bool = len(args) > 5
    if flag_lines:
        n = f"{1} "
    print(f"{n}x")             # ERROR: 'n' may be used before it is
                                # assigned: it is assigned on only some of
                                # the paths that reach this point
```

Before this rule existed, a read like this type-checked on both backends —
and then disagreed at runtime: the VM's locals are zero-initialized (a
literal *garbage* value once the slot has been reused, not `None`), so a
read like the one above could **segfault**; the C backend emits a plain,
uninitialized C local for the same binding, which is undefined behavior that
happened to "work" until it didn't. Both are now a single, positioned
compile error instead — `'<name>' may be used before it is assigned: it is
assigned on only some of the paths that reach this point (assign it on
every path before this use)`.

**The rule, precisely: a name is definitely assigned at a point in the code
iff every path reaching that point assigns it before the read.** A branch
that unconditionally `return`s, `fail`s, `break`s or `continue`s contributes
no path at all past itself, so it need not assign anything the surviving
branch does:

```velo
    if flag_lines:
        n = f"{1} "
    else:
        return 1
    print(f"{n}x")              # fine: the only path reaching this line
                                 # is the one that assigned `n`
```

and a name assigned on **every** arm of a branch is definite regardless of
how many arms there are:

```velo
    if flag_lines:
        n = f"{1} "
    else:
        n = f"{2} "
    print(f"{n}x")               # fine: both arms assign it
```

**A declaration without a value is not an assignment** (gitea #658): `mut
f: (int) -> int` (or a struct, a `List`, an `int`) leaves `f` unassigned, so
a read — including `n += 1`, which reads `n` — before an assignment on every
path is the same compile error ("declared without a value and not assigned
on every path"). It used to read the VM's zero slot (a function value or a
struct read that way SEGFAULTED) and an uninitialized C local natively. Native
lowers the declaration itself (gitea #669): the hoisted C local is the zero
value and the definite-assignment proof is what keeps a read off it.

**Every branching construct is covered** — `if`/`elif`/`else`, `while`,
`for`, `match` arms, `select` arms, and a `with Domain()`/`with <file>` body
(which always runs unconditionally, so a name it assigns is as definite as
one assigned in straight-line code):

- **A loop body may run zero times**, so a name first bound *inside* a `for`
  or `while` body is never definite once the loop ends — even over an
  iterable the checker could plausibly know is never empty (`range(3)`, a
  non-empty literal list): the checker does not reason about an iterable's
  length, only about whether the loop's body is guaranteed to run, and a
  loop's body never is. This includes `while True:` — a loop whose condition
  is a literal `True`, which genuinely always runs at least once. The
  checker does not special-case it (matching check_definite_return's own
  stated stance on the same construct), so the common `while True: n =
  read(); if n > 0: break` read-loop idiom, followed by a read of `n`, is
  presently rejected too; a known limitation, not a soundness stance.
- **`match` has no exhaustiveness requirement** (a guard can be false, a
  pattern can fail to match — see "Narrowing" below), so a name bound in
  only *some* arms is not definite, and neither is a name bound in *every*
  arm unless the match itself is **total**: closed by an unguarded
  wildcard/capture arm (`case _:` / `case v:` with no guard), a
  non-`@flags` enum subject whose arms cover every member, or a sum subject
  with an unconditional arm per variant and an unguarded `case None:`. A
  total match's "no arm matched" fall-through is unreachable, so it is not
  counted as a path that skips the binding; a non-total one's is.
- **`select` never has a reachable "no arm fired" fall-through at all** — it
  either runs one of its arms or parks forever waiting for one to become
  ready — so a name assigned in every one of its arms is definite once it
  completes, with no totality condition to satisfy (there is no
  `case _:`-style catch-all for `select`).

**The exact wording (and error code) can differ by shape.** A name bound
only on paths that all themselves diverge — every arm that binds it
`return`s or `fail`s, so literally no live path ever reaches the read with
it bound at any type — is reported as a plain **unbound name** instead,
since none of the paths reaching the read ever assign it at all (not merely
"on only some" of them). A name bound on at least one live, non-diverging
path gets the "may be used before it is assigned" message shown above. Both
are compile errors either way (unless a module-level name of the same
spelling exists, which the read then resolves to); only the diagnostic
differs. A `break` or
`continue` is a live path to its loop: what it leaves a local with (bound,
retyped, a handle moved into a `spawn`) reaches the code after the loop
(`break`) or the loop's next iteration (`continue`) — of the loop it names,
for `break outer` — so a name bound only before a `continue` and read after
the loop is "may be used before it is assigned" too (gitea #725).

## Generator tasks: `-> yields T`

A task can produce a `List[T]` by **yielding** its elements:

```python
task evens(n: int) -> yields int:
    """The even numbers below n."""
    for i in range(n):
        if i % 2 == 0:
            yield i

for e in evens(10): ...        # consume with for-in
xs: List[int] = evens(10)      # or bind the whole list
```

`yield e` appends an element; `yield from g(...)` delegates every element
of another generator; a bare `return` ends early with the yields so far. A
**valued** return is a parse error (a generator's value IS its yields), as
is a `yield` outside a generator or a body-less (`@extern`) generator, and a
`yield` (or `yield from`) inside a `defer:` / `errdefer:` body (gitea #568
S8): a defer runs at an exit edge, after the body has ended, so there is no
body left to suspend.

A generator may be **fallible**: `-> yields T ! E`. The error belongs to the
**iteration**, not to an element — the stream terminates and the consumer
receives the error once, so the call's type is `List[T] ! E`, a pull site
spells it `for x in gen(...)!`, and handling is the ordinary `match` one level
up (no new construct). A fallible generator **pulls lazily for a direct
`for`-in, on BOTH backends**: the body interleaves with the consumer's exactly
as a non-fallible one does, and the failure arrives mid-stream at the pull that
raised it — so every element produced *before* it has already been delivered,
where an eager collect would have delivered none. That holds for every shape a
plain generator is lazy in: a direct call, a **keyword** one, an **omitted
default**, a **method** on a concrete struct receiver, a **module-dotted**
callee, and `yield from` **delegation** (an inner failure propagates out
through the outer generator, running its error-exit `defer`s on the way).
Binding the whole call (`xs: List[T] = gen(...)!`) **collects eagerly**, as it
does for a plain generator — and that is a visible difference, not a gap: an
eager failed iteration delivers *nothing*, while the lazy pull of the same
generator delivers everything produced before the failure. Natively the step
function carries a third outcome (`VELO_GEN_FAILED`) and an error
out-parameter, and the pull site routes it to the consumer's propagate path;
a `break` leaves that path untaken, so breaking before a failure is not one.
A generic generator may be fallible, like a generic task (see "Generic
fallible tasks" in error-model.md).

Semantics are **lazy for a direct `for`-in**: `for x in gen(...)` pulls one
element per iteration — the body runs interleaved with the consumer, a
`break` stops production, and an infinite generator (`while True: yield i`)
is usable under a breaking loop. `yield from` streams too, recursion
included — with a bound, **shared by both backends** (`VELO_GEN_MAX_PULL_
DEPTH`, `include/velo/lang/gen_depth.h`, gitea #103): each live delegation
level costs one real call frame on either backend (the VM's `gen_pull ->
vm_run_until_suspend -> ... -> gen_pull`; native's `velo_gen_<g>___I___step -> ...
-> velo_gen_<inner>___I___step`), so a chain deeper than 200 levels FAULTS
(`generator delegation nested too deep (max 200)`) rather than overflowing
either call stack. Both backends refuse at the identical depth; they do not
crash at the same PLACE absent the cap — native's step frame is far smaller
than the VM's `vm_run_until_suspend`, so an unbounded chain went three
orders of magnitude deeper natively (SIGSEGV around 70,000–80,000 levels,
measured) before this cap existed. The callee may be written flat
(`for x in gen(...)`), **module-dotted** (`for x in m.gen(...)`, alias
included) or as a **method** whose receiver's static type is a concrete
struct (`for x in obj.gen(...)`), and its arguments bind exactly as an
ordinary call's do — positionally, **by keyword** (`gen(hi=4, lo=1)`), or
from an **omitted parameter's default**. A protocol receiver dispatches at
runtime (its implementors may mix generator and plain methods behind one
`List[T]` signature), so it collects. A `*args`/`**kwargs` callee also
collects, as a rule of its own: the step-state struct holds one member
per declared parameter, and a variadic parameter has no fixed member to
fill. Every OTHER use — a `List[T]` binding, `len(gen(...))`, a nested
expression, a `spawn`ed generator (its task result is the whole list) —
**collects eagerly** into the ordinary `List[T]`; a generic generator is
lazy per monomorphized instantiation. The front end checks
each `yield` against the declared `T` (an int yield into `yields float`
widens). A generator body **cannot
suspend**: `time.sleep`, `spawn`/`await`, `select`, `with Domain()`, a `coop`
loop, and the blocking calls (`recv`, `accept`, `sock_recv`) are compile
errors inside one (a file `with` is synchronous and stays legal) — an
instance is driven by its consumer, so nothing could ever resume a parked
one. The rule holds **directly or through any call** (gitea #411): it is
the same transitive walk as the "A defer body cannot wait" rule below, over
the same list of waits, and a call that reaches one is reported on the call
with its chain — `a generator body cannot suspend (sleep via 'helper') — it
is driven by its consumer`. A `sock_write` parks (timed or not), so a
generator cannot hold one; file I/O still blocks without suspending, so it
stays legal. Two consequences are deliberately
conservative: once the program mints a bounded `Chan(N)` anywhere, every
`send` in a generator body is rejected (a channel's capacity is not part of
its type); and a call through a FUNCTION VALUE is rejected when any task
taken as a value or any lambda in the program can wait, whichever one is
actually passed. A generator's arguments are **shared with the caller**, exactly as an
ordinary call's are: mutating through a list/dict/set/struct parameter (or
anything reached through one) applies to the caller's value, identically on
both backends — and under lazy pulling those mutations land iteration by
iteration, interleaved with the consumer. The other way is closed (with the
residue listed under "Immutability follows the value"): what a
generator's own immutable local holds reaches the consumer **frozen** (see
"Immutability follows the value"), so the consumer cannot change a value
the suspended generator still relies on. A generator is native exactly
when `List[T]` is; a lazily-pulled body threads its yields through
`if`/`elif`/`else`, `while`, `for` over a range **or over a
list/string/set**, `match` (yields in the arms), `defer`, and `yield from`
delegation, with `break`/`continue` at any nesting of `if`s inside such a
loop. Anything richer declines to the VM, which is lazy identically — the
one control-flow gap left is a `break`/`continue` buried in a `match` arm,
which boxes the whole enclosing loop.

**Abandoning a generator runs its armed defers** (gitea #568 S4,
DEC-568-1 (b); BREAKING — before it, an abandoned instance ran none). A
consumer that leaves a lazy pull early — `break`, a named `break` /
`continue` past the loop, `return`, `fail`, a `!` that propagates —
ABANDONS the instance suspended at its last `yield`, and the instance then
runs, exactly once and identically on both backends, what a bare `return`
written at that `yield` would: first every enclosing `yield from`
delegation's inner instance, innermost first (each closed the same way),
then the `defer:` **and `errdefer:`** bodies armed there, LIFO
(abandonment is a did-not-complete exit, like cancellation). It runs at
the consumer's exit edge, innermost lazy level first, where the edge
frees the instance: a `return` / `fail` / `!` closes it before the
consumer's defers and before a `return`'s value is evaluated; a `break` /
`continue` first runs the defers armed inside the loop it leaves (its
body's), then closes the instance, then the outer scopes' defers. So a
file a generator opens is closed when its consumer stops early, not at
task end:

```python
task lines_of(path: str) -> yields str ! IoError:
    """Each line of the file; closed however the consumer stops."""
    with open(path) ! as f:
        for line in lines(f):
            yield line

for l in lines_of("log.txt")!:
    if l == "END":
        break                  # the generator's file closes here
```

What does NOT close: an instance that already finished (it ran its
defers at exhaustion or at its own `fail`), one the consumer is still
pulling (a `continue` of its own loop), and one abandoned by a FAULT — in
the consumer body, or a cancelled / torn-down task: no user code runs on
those paths (a fault skips the `defer` edges everywhere). A fault inside a
close-time defer wins: the rest of that close and the consumer's own
defers are skipped, and the fault is reported at the defer's line.
`--trace-gen` shows the defers' output between the consumer's last line
and the instance's `free` event.

## When memory is reclaimed

Every value a task creates - a string, a list, a struct, the result a `spawn`
hands back - lives until the **task ends**, with one exception: the compiler
reclaims what a **loop iteration** or a **generator instance** created, at the
end of that iteration or instance, when it can prove nothing created inside
survives it. This is what keeps `while` loops that build strings, or `spawn` and
`await` once per pass, at a flat memory footprint instead of one that grows with
the iteration count (a 2-million-pass string loop peaked at 1.3 GB on the VM and
455 MB natively; it now peaks at about 10 MB and 2 MB). Both the
bytecode VM and the C backend give the same verdict for a loop (under an
attached debugger the VM keeps every value).

**Nothing about the program changes.** A reclaimed value is, by the proof, one
nothing can read again, so a rewind is never observable: same output, same
faults, same order. You do not write anything for it and cannot ask for it.

What counts as an *iteration* or an *instance*:

- a `while` loop, a plain `for` (over a range, a list, a string, a channel...), and
  the per-pass body of each - reclaimed at the end of every pass, and on
  `break`/`continue` (including a labelled one that leaves several loops);
- a `for` over a generator (`-> yields T`) that pulls it lazily: the whole
  generator *instance* is one scope, reclaimed when the loop ends, exhausts the
  generator or `break`s. (Per-element reclaim of a generator's values would be
  unsound - a stateful generator carries earlier values into later ones - so
  there is none.)
- an exit by `return`, `fail`, a `!` propagation or a cancellation never
  rewinds. A `return` or `fail` statement releases the generator instances it
  leaves; a `!` or a cancellation leaves them to the task's end. The values
  themselves go when an enclosing reclaimed scope ends, or at task end.

A loop is **not** reclaimed when a value created in it can outlive the pass.
The common reasons: it `return`s or `fail`s such a value, or uses `!` anywhere
in the loop; assigns one to a name declared outside the loop, or
`append`s/inserts it into an outer list, dict or set (storing a plain
`int`/`float`/`bool` into an existing list element or struct field is fine; any
store into a plain dict or set, and any growth, is not; a `shared Dict` / `Set`
copies every key and value, so storing into one is fine); `await`s a future
created before the loop or in an earlier pass; passes a string, list, dict, set
or struct to a `spawn`, or sends one on a channel by reference; calls a
function value, or hands a value made in it to an `@extern`
without `borrows=True`; makes a closure, channel or other handle; contains a
`yield`; or is a `parallel for`. A method called on a value from before the
loop, a call through a protocol and a recursive call are followed into, and
refused only where they store the pass's value into something that outlives
it.

One assignment to an outer name is allowed: a `str` or `bytes` variable
declared outside the loop (a pending buffer, the last line seen) that the pass
writes and a later pass, or the code after the loop, reads. Its value is
**carried**: when the pass made its value, it is copied out before the pass is
reclaimed and back in after, so the one string the next pass needs survives
and the rest of the pass's garbage does not. The cost is at most one copy of
that string per pass. A generator's
loops carry nothing, and neither does a parameter.

A **call** is reclaimed the same way: when a task returns, what that call
created is given back, if nothing it created outlives the call. Its
parameters are the caller's, so storing a value made in the call into one (an
`append` to a list it was handed, a field of `self`) keeps the call's memory;
its result may be a number or a `bool`, or a `str` or `bytes`, which is copied
out (the same one copy a carried binding costs). A task that returns any other
kind, or is fallible, a generator or generic, is not reclaimed per call, and
neither is one that makes nothing (only numbers, and calls of tasks that
return a number and give back what they make): it has nothing to give back.
This is what bounds a loop that cannot be reclaimed itself (it stores into a
plain dict) but calls helpers that make garbage; `examples/calc_flat.velo`
parses and evaluates an expression per call in flat memory. The C backend
reclaims a call of a task that does not park; the VM also reclaims one that
does, after it wakes. A `fail`, a `!` or a fault leaves the call's memory to
the task's end. The compiler answers for every task, loop and generator `for`:

```sh
velo --why-not-rewind prog.velo
# call: label@3: eligible (result copied)
# call: score@6: eligible (mints nothing)
# scope: main@7 while iteration: escape: outer-mutation at main@9: a store into, or growth of, a list or struct not private to the scope
# scope: main@12 while iteration: eligible
# carry: main@12 while: buf
```

Each `call:` and `scope:` line is one scope's verdict; a refusal names the
first reason, a stable rule id, and the line. A `carry:` line after an
eligible scope names a binding it carries. Declining is always safe: it costs only the memory you
had before.

**Still held until the task ends**, even in an eligible loop: values a
declined enclosing scope holds; handles (files, sockets, channels,
closures); a generator's `-> yields` list when it is collected eagerly; the
garbage a sync callee made in a loop before an early `return` (until the
caller's enclosing reclaimed scope ends); and a fallible
lazy pull (`for v in gen()!`), whose instance is never an instance scope. A loop that
*appends* each pass's result to a list keeps the whole list live, so the pass's
other temporaries stay too - reclaiming those needs a finer analysis than this one
(gitea #339).

