<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
**`__str__` — the stringification interface.** A struct may define
`def __str__(self) -> str` to control how it renders. `print` and `str()` use it,
recursively: a `List`/`Dict`/`Set` of structs applies each element's `__str__`. A
struct *without* one renders as the opaque `#<Name>` (e.g. `#Point`) — the default
is deliberately unhelpful, to push you toward defining `__str__` rather than
relying on a field dump. Rendering is type-directed (no runtime type tag walked by
a generic renderer), so both backends produce byte-identical output. `str()`
of a `None`-valued struct reference is `"None"`. See `examples/print.velo`.

**Docstrings are triple-quoted.** `"""…"""`, always — a module's, a task's, a
method's, a struct's, an enum's, a protocol's, a `type`'s, a `const`'s. A plain
`"…"` in a docstring position is a **syntax error**:

```
velo: app.velo:4:5: error: a docstring must be a triple-quoted """...""" string,
which may span lines; a plain "..." string is not one
```

One form, everywhere. A docstring is prose about a declaration, it grows, and
`"""…"""` is the form that lets it grow — onto more lines, with `@`-directives on
lines of their own — without the author having to go back and rewrite it into
`\n` escapes.

An f-string is not a docstring either: a docstring is never evaluated, so there is
nothing for it to interpolate.

**An expression statement that has no effect is a note.** If evaluating it can
neither *do* anything nor *fault*, its value is computed and thrown away — and
since `pass` is how a block is left deliberately empty, there is no reason to
write one. The shapes it catches, each with its own message:

```python
task main() -> int:
    """The first line.
    ...and the second belongs INSIDE the docstring, like this.
    """
    "not like this"   # note: this string statement does nothing — fold it into the docstring
    x == 1            # note: the result of this comparison is discarded — did you mean '='?
    42                # note: this expression statement has no effect
    return 1
```

The bare **string** case is the common one: prose that drifted out of a docstring,
because adjacent bare strings do *not* concatenate — a `"""…"""` docstring holds
its own continuation lines. The **`==`/`=` typo** is the valuable one, and it is
caught on every assignable form — `x == 1`, `p.x == 1`, `xs[i] == 1` — because
that note only claims the comparison's *result* is discarded, which is true even
where the operands could raise.

The lint is deliberately **conservative**, because its claim has to be true: an
expression that can *raise* is not a no-op — it aborts the program — so these are
left alone, even though as statements they are equally pointless:

- `xs[i]` — an index out of range;
- `p.x` — a field read through a `None` reference;
- `x / y`, `x // y`, `x % y` — a zero divisor;
- `x ** y` — a negative exponent on an `int` base;
- `x << y`, `x >> y` — a shift amount outside `[0, 63]`.

A **call** is never flagged either: it can do anything. (That is also what keeps a
hole-*ful* f-string live — its holes go through `str()`.)

**`pass`** is how a block is left deliberately empty. There is no empty block in
the language (an unindented body is a parse error), so without `pass` the only way
to write one would be a dead statement — which is exactly what the note above
flags. With it, the two are unambiguous: `pass` says "nothing here, on purpose",
and a bare string says "you forgot something".

```python
for i in range(5):
    if skip(i):
        pass          # deliberately empty
    else:
        handle(i)
```

It lowers to nothing on the VM, and to C's empty statement (`;`) in the generated
code — so an otherwise-empty branch does not collapse into a `{}` that reads as an
oversight.

Every task's first statement should be a docstring. The parser lifts it out of the
body —
so it never executes — and the compiler makes it the task's **description**. Each
task definition therefore gets its own read-only `velo_task_info_t` (built by the
compiler, one per *code instance*, not per run) — the same self-description a
hand-written C task
declares with `VELO_TASK_INFO`, so velo tasks and C tasks are on par at the info
seam. Read it with `velo_lang_program_task_info(program, index)`. A task or
method **without** a docstring is a **note** (see
[Diagnostics](ref-02-diagnostics-error-warning-note.md#diagnostics-error-warning-note)) — it compiles and runs, with an
empty description, unless you ask for `--notes-as-errors`. The **module**
docstring stays mandatory (a hard error): it is what a task's provenance tags
fall back to.

A **task's** (and the module's) docstring is parsed **Doxygen-style**: the
**first line** is the `description`; subsequent lines may carry optional
`@`-directives (unknown ones are ignored):

```
task fetch(url: str) -> str:
    """Fetch a URL and return the body.
    @author Alice
    @license MIT
    @tag net
    @io socket readwrite"""
    ...
```

- `@author` / `@license` / `@homepage` / `@deprecated <msg>` → the matching
  `velo_task_info_t` string field.
- `@tag <label>` (repeatable) → the classification `tags[]` array.
- `@io <channel> <read|write|readwrite>` (repeatable) → the `io[]` manifest.

**Flags are derived, not declared.** The parser sets the task's `flags` bitset
from *what the body uses* — `with Domain()` / `spawn` mark it
`SPAWNS_TASKS | MESSAGING`. Nothing to annotate: "what is used is flagged."

**A struct may document itself too**, and there a docstring is **fully optional**
— not even a note. A struct is a named record of typed fields, and the fields
usually say what there is to say; a docstring is for what they don't. It is
**inert**: unlike a task's, it is not parsed Doxygen-style, builds no
`velo_task_info_t`, and is not readable as `__doc__` — it documents the type, and
that is all.

```python
struct Point:
    """A point in the plane.

    Cartesian and integral: `x` grows right, `y` grows up.
    """
    x: int
    y: int

struct Offset:      # no docstring — a struct needs none
    w: int
```

**A struct may have no fields at all.** Two shapes are legal and mean different
things: a **methods-only** struct is a stateless value (a strategy, a protocol
implementation with nothing to remember), and a **doc-only** struct is a **unit
type** — most usefully the payload-free variant of a sum type. What is *not*
legal is a struct with an empty body: the parser demands an indented block, so a
field-less struct is always something you meant.

```python
struct NotFound:
    """A unit type: the payload-free variant of a sum type."""

struct Found:
    idx: int

type Result = Found | NotFound      # `case NotFound():` matches it
```

A field-less struct is still a *value with identity*: two constructions are two
distinct things, so `NotFound() == NotFound()` is `False` — struct `==` compares
references, not contents. (The C backend gives such a struct a placeholder member
to keep that true: a zero-sized C struct would let the arena hand back the same
address twice, and the two values would silently become one.)

**Every declaration can document itself**, not just tasks and structs, and for a
*type* declaration the docstring is always **optional** (never even a note). How
it is written follows the declaration's shape:

- a declaration with an indented **body** — `struct`, `enum`, `protocol` — opens
  that body with the string, exactly as a task does;
- a **one-line** declaration — a `type` sum, a `const` — has no body to open, so
  its docstring is an indented block **below** it. The indentation is what keeps
  the docstring syntactically *inside* the declaration; a string at column 1
  would be a free-floating statement that could as easily belong to whatever
  comes next. The block holds the docstring and nothing else.

```python
enum Color:
    """Color of a shape.

    Three primaries, auto-numbered from 0.
    """
    RED
    GREEN
    BLUE

protocol Shape:
    """Anything with an area."""
    def area(self) -> int

type Any2D = Square | Circle
    """Anything the renderer can draw."""

const scale: int = 2
    """How much bigger everything is drawn."""
```

Like a struct's, these are **inert**: they document the declaration and nothing
more — not parsed Doxygen-style, no `velo_task_info_t`, not readable as
`__doc__`. Only a **task's** (and the module's) docstring carries `@`-directives
into the runtime record.

**A docstring flows into the generated C**, above the thing it describes — the C
is what a reader of the C sees, so what you wrote about a task or a struct has to
survive into it. A multi-line `"""…"""` is *reflowed* to the C block-comment
shape (dedented, one ` * ` per line) rather than pasted in, so the result reads
as though it had been written there by hand:

```c
/* A point in the plane.
 *
 * Cartesian and integral: `x` grows right, `y` grows up.
 */
struct velo_user_Point {
  int64_t x;
  int64_t y;
};
```

Some declarations have **no C counterpart** to sit above: a `protocol` becomes a
group of dispatch helpers, and a `type` sum and a `const` lower to no C at all
(a sum value is a `{tag, obj}` pair; every use of a const was folded into its
literal). Their docstrings still reach the C, headed by a line naming the
declaration — so the comment documents what it says it documents, rather than
appearing to describe whatever follows:

```c
/* type Any2D (a compile-time type: no C declaration)
 *
 * Anything the renderer can draw.
 */
```

**Errors as values (`error struct`, `T ! E`, `fail`, `!`, `defer`).** The
error model (design: `docs/lang/error-model.md`; the exception surface it
replaced is fully removed). An **`error struct`** is an ordinary struct
carrying the error marker — the only type admissible in the error half of a
fallible signature. A task declares fallibility in its RETURN type:

```python
error struct NotFound:
    path: str

task lookup(n: int) -> int ! NotFound:
    if n < 0:
        fail NotFound("item")     # return the ERROR half
    return n * 2                  # return the OK half

task use(n: int) -> int ! NotFound | TooBig:
    v: int = lookup(n) !          # `!` PROPAGATES: the caller's error set
    return v                      #   must cover the callee's

match use(7):                     # handling: the EXISTING match grammar
    case NotFound(path): ...      # one destructuring arm PER error variant
    case TooBig(limit): ...       #   (total: every variant must be handled,
    case v: ...                   #   by an UNGUARDED arm) — the trailing
                                  #   capture binds the ok value
```

`error` is a keyword only where it can mark a struct: after `.`, `task` and
`def` it is a NAME, so `logging.error(...)`, `log.error(...)`, `task
error(...)` and a method `def error(self, ...)` read as in Python. A bare
`error(...)` call and `from m import error` are refused, each with a hint
naming the dotted call (gitea #1452). So a module's own `task error` is
reached only by its importers (`mod.error(...)`); inside the module, call a
helper both share.

A task with no ok VALUE declares **`-> None ! E`** and ends with `return`,
`return None`, or by reaching the end of its body (the ok half); a caller
propagates it with a bare `f() !` statement and handles it with `case _:` for
the ok arm. Both backends lower it (gitea #785). The C backend declines -- the
program runs on the VM -- the three shapes that would hold the None ok value as
a local: binding it (`x = f() !`), capturing it (`case v:`), and `return h()`
of a None-typed call from such a task.

**A fallible result is never dropped unseen** (gitea #1453). A `T ! E`
result used as a bare statement is a compile error, whatever `T` is, in
every block context, and so is a container holding one
(`[f(x) for x in xs]`): its failure would vanish. Handle it one of three
ways:

```python
conf("bad")              # error: this statement throws away its result
                         #   (None ! ConfErr) and any failure in it; use `!`
                         #   to propagate it, `match` to handle it, or
                         #   `_ = ...` to discard it
conf("bad") !            # propagate (the enclosing task is fallible)
match conf("bad"):       # handle
    case ConfErr(msg): ...
    case _: pass
_ = conf("bad")          # discard on purpose: the value AND any failure
```

**A stored result.** `T ! E` is also a value type: a List element, a Dict
value, a struct field, a parameter and a local may hold one
(`xs: List[int ! Down] = [101, Down("timeout")]`). Such a slot takes the
union, its ok value or one of its errors (an error outside the set is
refused), and reading it gives the union back, matched or propagated with
`!` like a call's result. A `return` still takes only the ok value: a task
fails with `fail`. The ok half may not hold one of the errors (`Named !
Down` where `Down` satisfies `Named` is refused: the two halves would be
ambiguous). Not yet: a fallible function type (`(int) -> int ! E` is a parse
error), `==` and `print` of a container of results, a generic's type
argument, a tuple position, a variadic element, and (natively) a spawn or
channel crossing of one.

**`_` is the discard.** `_ = e` evaluates `e` and keeps nothing: `_` binds
no name, takes any type, may repeat, and is the same `_` a destructuring
target (`a, _, c = t`) and a `match` wildcard spell. Reading `_` is a
compile error, as are `_: T = e`, `mut _ = e` and `_ += e` (there is no
value to annotate, mutate or update), and a `parallel for` body ending in
`_ = e` fills no slot. Both backends lower `_ = e` as the bare statement
`e`. A `spawn` of a fallible task whose handle is never read (a bare
statement, or a name nothing reads) is a compile error: bind it and `await`
or `select` it, or write `_ = spawn f() inside d` to discard the value and
the failure (gitea #1456).

`defer:` runs a block at every exit of its **enclosing block** (misfit
#2's lift: fall-through, a `return`/`fail`/`!` leaving through it, a
`break`/`continue` crossing it) — at a task body's top level that is
every task exit, exactly as before. Arming is lexical (Zig, not Go): a
defer in a loop body arms per iteration and runs at that iteration's
exit. **`errdefer:`** only on the error exits (and on cancellation, below). Several run LIFO; inner
blocks' defers run before outer ones'. A defer at a defer body's own
top level is a compile error (the checker's rule, hand-written or
macro-spliced alike); one in a nested block of the body (`if` / `while` /
`match`) is legal and arms and runs at that block's exit. An `errdefer` inside
a defer body is a compile error too (the body has no error exit, so it could
never run). A `yield` inside a defer body is a parse error (above) — these
are the placement bans left. The `with` re-desugar made the
close itself a block defer (armed first, LIFO-run last, so the handle
outlives user cleanup — even cleanup that writes through it); the
generator walker is a defer scope with armed defers running at
exhaustion, and an ABANDONED generator runs the defers and errdefers
armed where it is suspended when its consumer leaves the pull ("Abandoning
a generator runs its armed defers", in the generator section). There is
no hidden control flow anywhere: every
propagation point is spelled `!`, every error type is in the signature, and
an error can never flow into an ok-typed slot (a `return` in a `-> T` task
accepts only `T`; errors enter via `fail`, which checks the error set).

**A defer body cannot wait** (gitea #154, DEC-DC-1): it must not suspend
the task, directly or through any call. A wait is `time.sleep`, `await`,
`select`, `spawn`, `with Domain()`, `d.cancel()`, a `coop` loop, `for v in ch`
over a channel, `recv`, a `send` in a program that mints a bounded
`Chan(N)` anywhere (capacity is not part of `Chan[T]`), `accept` /
`sock_recv` / `sock_read` / `sock_write` (and their `_bytes` twins), a TLS
parking call (`accept_tls`, `connect_tls`, `handshake_tls`, `read_tls`,
`write_tls`), a `runtime="complex"` or coroutine `@extern` — or a call to a
task, a method (an operator dunder such as `==`'s `__eq__` included), a
protocol method (any struct that satisfies the protocol), a struct
constructor (its field defaults), or a function value (any task the
program uses as a value, any lambda) that can reach one. The error names
the wait and the call chain: `a defer body cannot wait (recv via 'flush'
-> 'drain'); defers must not suspend`. **File I/O stays legal** (`write`,
`read`, `print(..., file=f)`, `close`), as do the synchronous socket call
`listen` and a TLS `close_conn`: they block, they
do not suspend. Both backends reject the same programs (one checker); the
rule is what lets a cancelled task run its defers straight-line.

**A cancelled task runs its cleanup** (gitea #154; both backends, every
kind of wait). A task cancelled by a Domain deadline, by `d.cancel()`, or
terminated from outside (a `kill`, a supervisor, a shell job cancel — the
top-level `main` included) runs, wherever it is parked (a `time.sleep`, `recv`,
`send`, `accept`, a TLS call, an `await`/`select`, a Domain's join, a
`coop` yield, or inside a synchronously called task), exactly the `defer`s
**armed at that point**, then settles. The order:

1. every open Domain's outstanding children are signalled at once,
   innermost Domain first — the Domains a synchronously called callee
   has open count as inner to its caller's (gitea #616);
2. per Domain scope, innermost first: its armed defers (LIFO), THEN its
   join, which waits for its children to settle — so an outer defer never
   runs under a live child that could reach what it releases;
3. the task-level defers, after the last join;
4. the task settles (its future breaks, so an `await` of it still raises),
   and its memory is freed last: a defer armed in a loop iteration reads
   that iteration's values intact.

Through a chain of synchronous calls the innermost callee's chain runs
first, then each caller's. A `defer` armed AFTER the park never runs, and
an earlier loop pass's defer already ran at its own pass end. **`errdefer`
runs on cancellation too** (a cancel is a did-not-complete exit; not on
the ok exit). **A fault inside a cancel-time defer wins:** the remaining
defers are skipped (the joins still run) and the task FAILS instead of
breaking — its `await` raises `awaited task failed` and an un-awaited
child makes the owner's Domain raise `a spawned task failed`, so an
un-awaited child can fault its owner's Domain, but only through a bug in
its own cleanup. If the engine's shutdown budget (opt-in, default unbounded) runs out while a cancel-join waits, no further defer
runs: the remaining scopes are abandoned and their memory is leaked.
An abandoned generator instance still runs no defers (see above).

**A signal stops the program the same way** (both backends). `velo prog.velo`
and a native program's `main` take SIGINT, SIGTERM and SIGHUP; on Windows,
Ctrl-C, Ctrl-Break and the console's close, in the same order. The first one
cancels every task, on every core: wherever each is parked, its cleanup runs as
above. The program then exits with 128 plus the signal: 130, 143 or 129, and
the same numbers per event on Windows. It prints no result and no fault.

- **A second signal** ends the process at once, with the first one's status and
  no output. Two that arrive separately count as two, whoever sent them: a tool
  that signals both a process and its group can skip the defers.
- **The deadline.** A stop bounds the cleanups' waits by `--shutdown-deadline-ms`,
  and takes 5 seconds in all when that is unset (`VELO_SHUTDOWN_DEADLINE_MS` for
  a native program). The engine's drain adds 1 second to a value given. 500 ms
  after the drain's bound the process exits, with the same status, whatever is
  still running. What was printed gets out, unless stdout itself is what blocks.
- **What a cancel cannot reach** ends only at that exit, its defers not run: a
  loop that never parks, a blocking `@extern` call, a print waiting in place on a
  full pipe. An interrupted `@extern` call that fails with `EINTR` returns to the
  program instead, and the next park stops it.
- **A running subprocess** is stopped with the task that owns it, and the program
  exits once every command and what it started is gone, at most 2 seconds later
  (SIGTERM, then SIGKILL). A terminal's Ctrl-C reaches the command directly as
  well. A process that a command left behind when it exited on its own is not
  followed, as under a shell.
- **A signal ignored at the start stays ignored**, as under `nohup`. A background
  job of a non-interactive shell starts with SIGINT ignored.
- **Before the run starts and after it ends** a signal has its default action:
  no task exists to clean up during compilation.
- `--debug` and `--dap` keep the default action, since their session owns the end
  of the run. An `--emit-lib` library installs nothing: its host owns its signals.
  A host stops a run with `velo_stop_signal_install` (`velo/stop_signal.h`), and
  can take a signal instead of stopping, as a shell's Ctrl-C does.

**A program can take Ctrl-C or SIGTERM instead** (gitea #936, #1537; both
backends, and Windows' console Ctrl-C and Ctrl-Break). `signals.channel(sig)`
returns a `Chan[int]` that receives `int(sig)` for each `sig`, which then
stops nothing; the program waits for it like any channel value and decides
what it means. `sig` is a `signals.Signal`: `INT` (2) or `TERM` (15), the
Linux numbers on every platform. `signals.interrupts()` is
`channel(Signal.INT)`:

```python
import signals

task main() -> int:
    """Drains and ends by choice on SIGTERM."""
    terms: Chan[int] = signals.channel(signals.Signal.TERM)
    s: int = recv(terms)
    print(f"asked to stop ({s}), draining")
    return 0
```

- **Each channel taking a signal hears every one** while it holds no value. One
  channel may take several signals (`signals.catch(ch, sig)` for each).
- **When every channel taking it still holds the last one**, the program is not
  listening: the next Ctrl-C ends it at once with status 130, so a stuck
  program can always be killed; the next SIGTERM is the ordinary graceful stop
  (defers run, status 143), since TERM asks for grace. No timer bounds a taken
  SIGTERM: whoever sent it (systemd, Kubernetes, Docker) holds the bound and
  follows with SIGKILL. A program that wants its own bound wraps its drain in
  `with Domain(25s)`.
- **SIGHUP**, and the console's close on Windows, still stop the program.
- **The channel goes with the task that minted it**: once no such channel is
  left (or `signals.release(ch, sig)` withdrew it, or it was closed), the signal
  is a stop again.
- `signals.catch(ch, sig)` does the same for a channel the program made, and
  returns False where the run has no signal handling to override (an
  embedding host, `--emit-lib`, `--debug`). `catch_interrupts(ch)` and
  `release_interrupts(ch)` are its `Signal.INT` forms.

While such a channel exists the program waits for a signal rather than ending
as a deadlock, and nothing polls while it waits. That holds whatever it is
parked on: a program stuck elsewhere is not reported deadlocked either, and
waits until a signal stops it. Design and pins:
`docs/async-terminate.md` section 11.

**A faulting task runs its cleanup** (gitea #99; both backends). A built-in
fault (an index out of range, a missing key, `1 // 0`, a field of `None`, a
failed child's `await`, …) runs, before the task fails, every `defer` and
`errdefer` **armed where it faulted**, in the cancel order above: the open
Domains are signalled, then per scope innermost first its defers and its
join, then the task-level defers — through a chain of synchronous calls the
faulting callee's first, then each caller's. **`errdefer` runs on a fault
too** (a fault is an error exit). **The original fault is the report:** a
fault inside a defer while a fault unwinds is dropped (it is logged at debug
level) and the remaining defers still run. A fault inside a defer that runs
on an ORDINARY exit (a fall-through, `return`, `break`, `fail`) ends that
defer's body; the exit's other defers and joins still run, each once (a
Domain block's join before any defer outside the block), then what is armed
outside the block. A generator body's own
defers are not run by a fault inside it (they run when its consumer closes
it); the consumer's are. A defer may therefore not read a handle moved into a
spawned task between the move and the statement that rebinds it wherever a
statement there may fault, the rebinding one included: a checker error.
Statements that cannot fault do not count: `pass`, `break` and `continue`
(when their edge runs no defer body and closes no generator), an `if` /
`elif` / `while` on a name or a scalar comparison, a `return` of such a
scalar (its edge likewise), a binding or `=` / `+=` / `-=` / `*=` of plain
scalar arithmetic, and rebinding a handle from another handle's name. A
call, an allocation (`stdin()`, `open()`) or an operator that can fault
(`//`, indexing) does count.

**Handing a callee's union on: `return f(x)` vs `return f(x) !`.** In a
`-> T ! E` task both are legal, and they are **not** the same. `!` is a
PROPAGATION: it takes the task's **error exit**, so its `errdefer`s run.
A bare `return f(x)` is an **ordinary return that happens to carry a
union** — the value is `T ! E`, which is exactly the declared return type,
so it is returned like any other value: the block's plain `defer`s run and
its **`errdefer`s do not**, even when the union carries an error. The
caller cannot tell the two apart from the value alone; the difference is
which of the returning task's cleanup blocks ran:

```python
task bare(n: int) -> int ! Oops:
    defer: print("defer")          # runs
    errdefer: print("errdefer")    # does NOT — this is the ok exit
    return inner(n)                # the union goes out AS IS

task prop(n: int) -> int ! Oops:
    defer: print("defer")          # runs, second (LIFO)
    errdefer: print("errdefer")    # runs, first — the error exit
    return inner(n) !
```

(The `prop` comments describe the ERROR path; when `inner` succeeds, `!`
takes the ok exit and only the plain `defer` runs — same as `bare`.)

Use `!` when the task is *failing* and its error-path cleanup should run;
use the bare form to relay a result the task has no stake in. The bare form
is only accepted when the returned union is the task's **exactly** — no
implicit widening of the error set (`int ! A` into `int ! A | B`) and no
conversion of the ok half; both are type errors, and `!` is the spelling
that widens. The union may also be held in an inferred local first
(`v = inner(n)` then `return v`); it may not be *annotated*, since a local
type annotation may not spell `!`.

**Faults are live** (the flip, slice 3): a built-in fault kills the task —
there is no handler and no `finally`; the task's armed `defer`s and
`errdefer`s run on the way out ("A faulting task runs its cleanup", below,
gitea #99) — and a child's crash propagates through `await`/`select` to its
parent. What must
survive a bug is CONTAINED (`Domain(isolate=True)`, below) and observed as a
value (`await h ! TaskFault`); restarting it is the `supervise` stdlib
(`docs/lang/supervise.md`). What can fail
EXPECTEDLY returns `T ! E`.

**Fallible builtins (`open`).** The split applies to the builtins too:
`open(path, mode)` returns **`File ! IoError`** — a missing or forbidden
path is the textbook EXPECTED error, so it is an error VALUE, not a fault.
**`IoError`** is an ambient builtin error struct (you never declare it; the
name is reserved) with two fields: `path: str` (the failing path) and
`code: int` (the runtime's error code). Handle it like any error union —
`!` in a fallible task, `match` at the seam:

```python
task load(p: str) -> str ! IoError:
    f: File = open(p) !           # propagate the IoError
    return read(f)

match open("cfg.txt"):            # or handle it where it happens
    case IoError(path, code): ...
    case f: ...
```

**`--file-root`** (backlog #80) sandboxes what a running program's `open`/
`with <file>` can reach to one directory: a relative path resolves against
it (never the process cwd), and an absolute path is one more expected
`IoError` — `code` 1402 (`fs.ErrorKind.SANDBOX`), distinct from an
ordinary open failure —
rather than a fault. See `docs/file-root.md`.

The socket builtins follow the same template: `connect(...)` and
`listen(...)` return **`Socket ! IoError`** — an absent peer or a port in
use is a condition of the outside world (`code` 1500 = connect, 1501 =
listen; the `path` field is the address you tried, the rendered port for
`listen(port)`).

The conversions complete the set: `int(s)` / `float(s)` on a **runtime**
string return **`int ! ValueError`** / **`float ! ValueError`** — a
string that does not parse (or overflows int64) is the textbook expected
error. **`ValueError`** is the second ambient builtin error struct
(`text: str` — the input; `code: int` — 1600/1601, 1603 from `Enum.of(n)`; like `IoError`, the
name is reserved once anything in the program touches the fallible
surface — a program that never does may still use the name). The third is
**`RefineError`** (`name: str`, `code: int` — 1700), the error half of a
refinement's `.of` constructor; see [Refinement
types](ref-06-parallel-loops-parallel-for-the-no-c.md#refinement-types-type-pos--int-where-self--0). Every other overload (`int(2.9)`, `int(c)`, `int(e)`,
`float(n)`) stays a plain scalar — `!` on one is a type error — but
`int(x)` and `round(x)` of a float that no int64 holds (`nan`, `inf`,
`-inf`, |x| >= 2^63) are a runtime FAULT, "float does not fit an int (nan,
inf or out of range)", on both backends (DEC-548-2; `math.floor`/`math.ceil`
reach it through `int()`; a constant float argument such as `int(1e19)` is a
compile error instead, gitea #614); `round` of an int is the identity. A string **literal** argument is decided at
COMPILE time: `int("42")` and `float("inf")` are plain scalars (proven —
they still work in `const` initializers), and a literal that can never
parse is a compile error, not a deferred runtime value.

**`int(s, base)`** parses a `str` in base 2 to 36, or base 0 (the prefix
decides: `0x`, `0o`, `0b`, else decimal with no leading zero but `0`
itself); base 16, 8 and 2 accept their own prefix, as in Python
(`int("0xff", 16)` is 255, `int("0b101", 0)` is 5). It is always the
fallible `int ! ValueError` (a bad digit, a bad base, an int64 overflow), takes
the same whitespace and sign as `int(s)`, and, like `int(s)`, accepts no `_`
separator (Python's `int("1_000")` is 1000; here it is a `ValueError`).

**`hex(n)`, `oct(n)`, `bin(n)`** render an int as Python's prefixed text
(`hex(255)` is `'0xff'`, `hex(-1)` is `'-0x1'`, `oct(15)` is `'0o17'`,
`bin(5)` is `'0b101'`). They take an int only (a bytes keeps the method
`b.hex()`, which is the bytes' hex digits with no prefix) and are the
format specs `#x`, `#o` and `#b` spelled as a call: the `#` flag
(`f"{n:#x}"`, `f"{n:#010b}"`, zero padding after the prefix) is accepted
for the `x`, `X`, `o` and `b` types and refused for any other.

**The grammar** (one shared parse core for the VM, native code and the
checker's literal verdict) is Python's, ASCII-only and without `_`
separators: ASCII whitespace (space, `\t`, `\n`, `\r`, `\v`, `\f`) is
stripped on BOTH sides; `int` takes an optional sign and decimal digits
(no `0x`/`0b`/`0o` prefix); `float` takes an optional sign and decimal
digits with an optional `.` and exponent (`.5`, `5.`, `1e3`, `-2.5e-3`),
or `inf` / `infinity` / `nan` in any case. A hex float (`0x1p3`),
`nan(...)`, a non-ASCII digit or space, and anything else after the number
are a `ValueError`. So `int(" 42\n") == 42`, and a line field needs no
`strip()` first.

A bad MODE string computed at run time (a literal one is a compile
error), a `perm=` outside `0o0..0o777`, an out-of-range TCP
port, and pool exhaustion are still FAULTS — those are programmer errors,
not conditions of the outside world.

In an `async` body this composes with parks: a match over the union may
PARK inside an arm (the ok capture persists across the park like any
async local), so a server-style body can match the open and then `time.sleep`
or park on an fd (`accept`/`sock_recv`) inside the ok arm directly
(`examples/async_file.velo`). A parking match inside `with Domain()`
lowers too, with its arms domain-valid — so an arm may `spawn`, `await`
or `recv` against the block's nursery.

**The SUBJECT itself may be a park (gitea #156).** `match read_tls(c, n):`
— matching directly on a parking operation, rather than binding it first
and matching the name on the next line — lowers on the C backend as well
as on the VM: the subject is hoisted into the match's own temp by the
SAME emitter a `x = read_tls(c, n)` binding goes through, so the two
spellings of one program are one lowering and cannot diverge. It works
wherever a parking match works — at a task's top level, inside a `with
Domain()` body, and nested in an `if` arm, a `match` arm or a loop body.

**A SYNC CALL to a parking velo TASK may be the subject too (gitea
#167).** `match read_request_tls(c):` — where `read_request_tls` is an
ordinary velo `task` whose body parks — lowers the same way, and for the
same structural reason: such a callee has no plain C symbol either (it
lowers only as a state-machine `run_fn`), so the subject is filled by
the SAME two halves the binding `r = read_request_tls(c)` goes through,
the spawn and the immediate await. Every result shape the binding admits
works here — a scalar, a `str`, an error union, a native struct holding
`str`/`List` fields — and so does every position: a task's top level, a
`with Domain()` body, a loop, and another `match`'s arm. What the
binding declines, the subject declines in the identical words: a
mutable-by-reference argument the callee uses beyond field reads is
still refused (the VM shares the reference; a spawn deep-copies).

**A DOTTED callee — a struct METHOD — is admitted here too (gitea
#171).** `match p.serve(path):`, where `serve` is a method whose body
parks, lowers exactly as a flat task callee does: the hoist keys its
synthetic future temp on the callee's own name, which a dotted call has
just as an `IDENT` one does (the `ATTR` node's method name). This
WAITED, and the reason was measured rather than structural: the
BINDING form's own lowering of a FALLIBLE method (`t = p.serve(path)` /
`match t:` over `-> int ! E`) used to emit uncompilable C — an implicit
`velo_cgproto_copy` declaration and a `velo_cgproto` assigned from an
`int`, because the pass that decides whether the generated C needs
`velo_cgproto_copy`'s definition at all asked every top-level TASK
whether its own boundary crossing needed it, but never asked a
struct/enum METHOD the identical question. Once that root cause was
fixed, admitting the dotted callee here inherits the fix rather than
working around it. The receiver crosses exactly as any struct spawn
argument does: it must be read-only inside the method (the VM shares
the receiver in place; a spawn snapshots it), so a method that writes
through `self` still declines by name, in the identical words a direct
`p.bump()` binding already used. A protocol-typed receiver dispatches
through this same hoist (gitea #133) whenever the resolved
implementation parks.

**A DISCARDED sync call to a parking velo TASK may be a bare STATEMENT
too (gitea #169).** `_ = write_response_tls(c, route(m, req))`, with the
whole result thrown away — no binding, no `match` — lowers the same way,
for the same structural reason: an anonymous temp
is declared with no initialiser and filled by the SAME
spawn-then-await the binding and the subject go through
(`hoisted_async_call_ok` is one predicate for all three positions now).
The DIFFERENCE from the other two is what this position alone may
admit: a `-> None` callee. Binding or matching a `None` result has
nothing to bind it to, so those two positions still decline it by name
— but a bare discarded statement has no destination either way, so a
void result costs nothing extra to admit (the future carries no
payload at all, and the discard reads exactly what GIR1's bare
`-> None` `@extern` statement already does — nothing). The VM's own
rule for the DISCARDED value is unconditional: an `EXPR_STMT` compiles
its expression and pops it, whichever half of a fallible result
happens to come back, with no inspection at all — so an explicitly
discarded (`_ =`) `T ! E` result's ok half AND error half both simply
vanish, identically on both backends. Every other admission and refusal is
inherited verbatim from the binding/subject: a mutable-by-reference
argument the callee uses beyond field reads still declines, and a
DOTTED callee — a struct METHOD, or a protocol dispatch — is admitted
here too (gitea #171), on the same terms the `match` subject is above.

**And an `if` condition or a `return` value (gitea #464).** `if
ready(c):` (an `elif` too) and `return fetch(c)`, where the WHOLE
condition or value is a sync call to a parking task, lower the same
way: the call is spawned and awaited into an anonymous temp at the
statement's own park point — an `elif`'s only once the earlier
conditions were false — and the statement reads the temp. A `return`
that leaves a `with Domain()` still evaluates its value first, then
joins. The call must be the whole condition or value: `return f(x) + 1`
still declines (a park mid-expression).

**The callee may OPEN A DOMAIN OF ITS OWN (gitea #178).** `match
serve(m, port)`, `r = serve(port)` or a bare `serve(port)` — where
`serve`'s body is `with Domain() as d:` over an accept loop spawning one
handler per connection — lowers like any other sync call to a parking
task. It used to decline by name (*"the callee opens a Domain"*), a rule
inherited from the original sync-call ruling and outlived by the nested-
nursery work: a task may be a spawned CHILD and a Domain OWNER at once,
which is exactly what a `spawn serve(...) inside d` has relied on for as
long as `examples/http_hello.velo` has existed, and the implicit spawn a
sync call performs is the same spawn.

What you get is what the VM gives you: the call does not return until
the callee's Domain has closed, because a `with Domain()` joins its
children on every exit edge. A fault in one of those children — or in a
child of a child — propagates out through that join and fails the
caller, on both backends. A DEADLINE (`with Domain(50ms)`) expiring
inside the callee is not a fault: it cancels whatever is still
outstanding, the block closes, and the caller's call returns normally.
None of the other rules move — a mutable-by-reference argument the
callee uses beyond field reads still declines. The argument forwarded
BARE into the callee's own `spawn` — exactly `serve`'s own
`spawn handle(ctx, conn, m) inside d` — is now ADMITTED (gitea #181, the
third read-only-proof carve-out above): the spawn's deep copy severs the
alias regardless of what `handle` does with its own copy, so this is no
longer the exception it once was.

The mirror-image rule is about the CALLER and is unchanged: a task that
opens its OWN `with Domain()` may not make such a call at its top level
(there is no implicit nursery to spawn against — the `with` owns the
nursery's lifecycle). Put the call INSIDE the Domain body, where it
rides that nursery, or in a task that opens no Domain of its own.

**The callee may reach ITSELF (gitea #207 S2).** A parking task that
sync-calls itself — directly, through a chain of callees, or through a
protocol it satisfies and dispatches through (`http.Router.handle`,
which routes rows through `Handler` and is a `Handler`) — lowers, with
the VM's semantics: each call runs the callee as a fresh hidden child
and the recursion unwinds when the program's does. It used to decline
by name (*"a recursive sync call to an async task does not lower — spawn
it"*, the gitea #178 cycle fence); the emitter never needed the fence.
The receiver proof learned the shapes a composite needs along the way:
a method call on `self`, on a field of it, or on an element the loop
variable of a `for x in self.<list>` names (`r.h.handle(req)`) is a read
when every method the call can reach — one for a concrete receiver,
every satisfier for a protocol one — keeps its own non-`mut` receiver
and any argument forwarded bare read-only by the same rule; so is a
`Chan` field read and a value handed to `send`/`ask` (deep-copied into
the channel on both backends). A satisfier whose method writes through
`self` or returns the forwarded argument still declines, by name.

What a parking operation still may NOT be is an ordinary EXPRESSION: it
has no plain C symbol (both backends emit a bespoke park instead), so
`print(handshake_tls(c))`, `return read_tls(c, n)` and a generator's
`match` subject decline by name — *"a parking `tls` operation has no
plain C symbol — it lowers only as a park"*. The three positions with a
park to hoist into are the binding, the `match` subject, and a bare
discarded statement; bind it, match it, or discard it as its own
statement, and use (or drop) the result there. A sync call to a parking
TASK has two more (an `if` condition and a `return` value, gitea #464,
above), but `print(read_request_tls(c))` still declines — a park
mid-expression still has nowhere to hoist to.

**A park LOOP may be nested in a branch (gitea #131).** A plain (non-coop)
`while`/`for` whose body parks each iteration — `while i < 2: c =
accept(s)!` — lowers inside an `if` arm, a `match` arm and another loop
body, not only at a task's top level or inside a `with Domain()`. The
nesting is forced in the programs that want it: unwrapping `listen()`'s
`Socket ! IoError` with a `match` rather than propagating it with `!`
puts the whole accept loop inside an arm, and that one `match` used to
be the difference between a program that lowered and one that ran on
the VM ("an async construct not at a top-level park position").

The admitted loop shapes are unchanged — a resumable range `for` or a
bool-condition `while`, with no `return` from inside the body and no
`break`/`continue` the emitter cannot thread; a recv-first `while` with
a park-free, `return`- and `break`-free tail and a `coop` loop keep their
own lowerings. Any OTHER recv-first `while` — its tail parks (`while
running: m = recv(c); r = work(m); send(out, r)`, `work` a parking task),
receives again, returns, or breaks (gitea #453) — is an ordinary park
loop, in every context the park loop lowers in. Nesting changes WHERE
those rules are consulted, never WHAT they admit, so a `return` from inside such a
loop still declines wherever the loop stands.

**Leaving the block is allowed, and it JOINS.** A `return`, a `fail`, a
`!` propagation (a return edge) and a `break`/`continue` whose loop sits
outside the block all emit the block's join on the way out, so no child
outlives the block whichever edge control takes, on both backends.
Domains nest (one nursery per open block).

**An escape WAITS; it does not cancel.** Every edge behaves exactly like
falling off the end, so a slow child runs to completion before the
escape proceeds. This is a deliberate divergence from Trio's nursery and
asyncio's `TaskGroup`, which CANCEL the remaining children when the
block is left by an error and only then join. The reason is that one
rule covers every edge here: `return`, `break` and `fail` are the same
kind of exit, and making the error edges cancel would split the block's
contract in two — a child would see a different fate depending on which
keyword the parent used. The primitive for the other choice exists
(`velo_nursery_cancel`, which the task-exit cleanup already uses), so
this is a decision and not a limitation.

⚠️ The cost is real: a `fail` whose sibling is parked on a channel that
never fills now HANGS, where the same program used to be a compile
error. A Domain whose children can block indefinitely should cancel them
explicitly before escaping, or not escape.

**A fallible result crosses the task boundary** (the boundary slice): a
spawned task may be fallible — its future carries the union, `await h`
yields `T ! E` in the awaiter, handled by the ordinary rules (`match`
inside a Domain, or `!` — a return edge, which now closes the block
before it propagates rather than being fenced out of it). A child that
`fail`s RESOLVES its future with the error value; a child that FAULTS still
crash-propagates. The socket examples are the showcase: a server is
`-> int ! IoError` with `!` at the mint and a straight-line parking
body, and main matches each awaited union
(`examples/echo_server.velo`).

A `select` over a fallible future works too: the capture binds the
union, the arm matches it — on both backends. An arm can also take a
contained child's fault as a value, `case r = await h ! TaskFault:` (see
"`await h ! TaskFault`").

Remaining staging (each fence is a compile error, lifted by later
slices): a `Chan` of a union, and a generic struct's type argument
holding one, stay out (unspellable — `T ! E` is a return annotation
only); `!` is banned inside `defer`
bodies and lambdas; `main` cannot be fallible; the native backend
declines `!` outside a root position — a LET, an assignment, a `return`, a bare
discarded statement (`f(...) !`, no binding — gitea #148), or the
ITERABLE of a `for`-in over a fallible generator (`for x in gen(...)!`,
FALLIBLE-GEN slice 2b). A `!` in a nested expression
(`return f(n)! + f(n + 1)!`) still declines and runs on the VM with
identical semantics; an ordinary `-> T ! E` task with root-position `!`
lowers natively and has since the error-model slice. The bare-statement
root composes with the sync-call-to-async ruling exactly as the bound
forms do — `g() !` over a PARKING callee is the discarded twin of
`x = g() !` — EXCEPT inside a `with Domain()` body, where that
composition (a parking callee's bare `!` INSIDE the Domain, not merely a
plain callee's) still declines by name rather than lowering; a plain
(non-parking) callee's bare `!` inside a Domain body lowers natively.
(`examples/errors.velo`, `examples/async_guard.velo`,
`examples/fallible_generator.velo`.)

**Exceptions — REMOVED.** `try`/`except`/`finally`/`raise` are parse
errors since the error-model migration completed; the diagnostic names the
replacements. Errors are values (`error struct`, `-> T ! E`, `fail`, `!`,
`match`, `defer`/`errdefer` — above); a built-in fault kills the task and
an isolated Domain contains it; raise-ness never existed at a boundary, and now
does not exist at all. A file `with` still closes its handle at every exit
— since the block-defer re-desugar the close IS a block defer, riding
the same exit edges as every other; error exits (`fail`/`!`) through a
`with` now close on both backends by construction. (The internal
finally-only TRY machinery is DELETED — misfit #2 complete: one cleanup
mechanism in the language.)

**Channels (`Chan[T]`).** A typed task-to-task FIFO, beside futures: where a
future carries one value from a child back to its awaiting parent, a channel is a
repeated conduit any spawned tasks can `send`/`recv` on.

```python
ch: Chan[str] = Chan()      # unbounded-buffered; the element type must be named
cb: Chan[int] = Chan(4)     # BOUNDED at 4 queued (also Chan(cap=4), or a computed int)
send(ch, v)                 # enqueue; never blocks on an unbounded channel
x: str = recv(ch)           # pop the oldest value, or PARK until a send arrives
r = recv(ch, timeout=5s)    # the same, giving up after 5 s: str ! TimeoutError
n: int = len(ch)            # values currently queued
close(ch)                   # drop the minting scope's endpoint (statement)
for msg in ch: ...          # pull messages until closed-and-drained (below)
```

**A timed recv** (gitea #24): `recv(ch, timeout=d)` returns `T !
TimeoutError`, the value or, once `d` has passed with nothing queued,
`TimeoutError(waited)` with `waited` the timeout in ms: an expected value to
`match`, `!` or bind, not a fault. The deadline is absolute, armed when the
recv is first reached, so the wakes in between do not stretch it;
`timeout=0` polls (takes a queued value or times out at once, never
parking), `timeout=None` (or an `int | None` holding None) waits with no
deadline, the socket family's rule, a negative timeout faults, and a closed,
drained channel faults as a bare `recv` does. An enclosing `Domain` deadline that comes first still
fails the wait. A request channel's recv and a channel of channels' recv
take no `timeout` yet.

**A recv arm in a `select`** (gitea #24): `case v = recv(ch):` fires when
`ch` holds a value, bound to `v` at the element type, beside the `await`
arms of a Domain's children and a `timeout` arm, so one wait covers a
channel, children finishing and a deadline:

```python
select:
    case cmd = recv(inbox):     # a message on the channel
        handle(cmd)
    case r = await worker:      # a child finished
        print("done", r)
    timeout 30s:                # neither within 30 s
        print("idle")
```

Arms are polled in source order on each wake. A recv-only select needs no
Domain. `ch` is a variable name, re-read on every wake; a closed, drained
channel faults at the `select` as a bare `recv` does. For now a select takes
at most one recv arm and none beside a `readable` arm (gitea #2073), and a
request channel or a channel of channels is refused there.

The element type must be **concrete**: an unannotated `Chan()` (element `any`)
is a type error, like a bare `list` — a channel is homogeneous and stored
untagged, so its type must be known.

A user-defined task named `Chan`/`send`/`recv` shadows the builtin, identically
on both backends (gitea #91).

A **scalar** element (`int`/`float`/`bool`/`char`, or an enum) rides as a raw 64-bit slot (a
`float` by its bit pattern), no boxing. A **by-reference** element — `str`,
`List[T]`, `Set[T]`, `Dict[K,V]`, a struct, a sum, a protocol, a tuple — is
**deep-copied at the `send`** into a transferable region that the receiver
adopts at the `recv`. Two consequences worth knowing:

- The send is a **snapshot**. Mutating the value after sending it cannot reach
  the receiver, and the receiver's copy is its own — there is no sharing, so no
  cross-task data race.
- A value **sent but never received** is reclaimed when the task that minted the
  channel tears its channel pool down.

A **channel** is an element too (`Chan[Chan[int]]`, gitea #1451): it is
**shared, never copied** — the receiver gets the same channel, so a reply sent
on it reaches whoever minted it (the reply-channel pattern: a client mints
`mine: Chan[int]`, sends it on the server's `Chan[Chan[int]]`, and receives its
answer on `mine`). Each holder counts: the channel lives while the task that
minted it, any task that received it, or any channel it is queued in still
holds it, so it outlives a sender that has ended. A receiving task holds what it
was sent until it ends, except that a name that only sends, receives, closes or
loops over the channel it holds lets that channel go when it is bound to the
next one (a server's `r = recv(reqs)` loop keeps one reply channel, not one per
request). A channel NESTED in an element is shared the same way:
a struct field, a tuple position, a sum variant's field or a List / Dict element
(a request struct with a `reply: Chan[int]` field sent over a `Chan[Req]`, or
`Chan[Tuple[int, Chan[int]]]`); the element's deep copy counts a reference to
each channel inside it. Natively a channel behind a protocol in an element
declines (the VM refuses it at run time). An element type that can reach a channel of
ITSELF is a compile error ("S cannot be a channel element: a value of it can
hold a Chan[S], so a channel could hold itself and never be freed"): such a
channel could hold its own reference and never be freed. A request channel's
request or reply cannot be or hold a channel.

What may *not* be an element is a function value or a single-owner handle (`File`, `Socket`)
or a future: those cannot be copied out of their
owner's lifetime -- nor may an element HOLD one, at any depth (a struct field,
a List / Dict element, a tuple position, a sum variant): a compile error since
gitea #713, where the VM used to fault the `send`. A protocol-typed member is
the exception for a File / Socket / Chan / future: its implementors are an
open set, so such an implementor actually sent (or awaited) is still a
run-time fault; a function value behind a protocol is refused at compile time
like any other. An enum, a char or a
range is fine INSIDE an element (the deep copy carries it), though not as the
element itself. A tuple element is admitted PER POSITION (a tuple of
single-owner handles stays out); a `range` element is not admitted yet.

A **spawned task's result may not carry a channel**
(docs/channel-lifetime.md) -- a `Chan` itself, or one inside a struct field, tuple position, container element, sum variant or the ok half of a
fallible result -- and `await` refuses such a result too. It is a compile error at
the `spawn` (gitea #487), identical on both backends; it used to fault the VM at
run time (1304, kept as a backstop) and decline natively. Mint the channel in the
awaiting task and pass it to the child as an argument; a **synchronous** call that
returns a channel is legal (it shares its caller's channel pool).

The same holds for the other values a result cannot carry out of a finishing
task (gitea #713): **awaiting** -- or capturing in a `select` case -- a result
holding a `File`, a `Socket`, a `Chan` or a future at any depth (a bare
`Socket`, `File`, `Socket ! E` or `File ! E` result MOVES and is fine, gitea
#468; natively a `select` capture of the fallible forms still declines), is a
compile error at
the `await`, identical on both backends (the VM used to fault "awaited task
failed"). A bare or never-awaited `spawn` of such a task stays legal: nothing
crosses. A spawned task that RETURNS a future is refused at the `spawn` (the VM
faulted the child at its finish whether or not it was awaited).

**One rule for every crossing edge (gitea #741, DEC-741 (a)).** A *refused
member* -- a `File` or `Socket` (and, on a result or channel element, a `Chan`
or a future) -- is refused **statically, at any depth** (a struct field, a
container element, a tuple position, a sum variant, a fallible value's error
half), on every edge that copies: a spawn **argument** (a struct holding a
`File` passed to `spawn` is a compile error; a *bare* `File`/`Socket` argument
still MOVES into the child), an `await` result, a `select` capture and a
channel element. **The one exception is a value behind a protocol:** its
implementors are an open set, so the checker does not walk them, and a refused
member reached through a protocol value is a **run-time refusal** on the VM,
whose fault names the protocol, the member (`Implementor.field` path, a
container element written `[]`, a long path cut to its leaf end and marked
`<..>`) and the edge, e.g. `cannot cross the spawn argument: protocol Shape
holds a File at Op.f (open set)`. The C backend declines such a program
(`--why-not-native` names it). Crossable-by-declaration protocols, which would
let the checker close this open-set case, are tracked in gitea #754.

**`close(ch)`** ends the channel's open life explicitly. Everything already
queued stays receivable (the **drain**), and a receiver parked on the empty
channel is woken — its re-run `recv` then FAULTS (closed and drained), which
is the wake's whole point: fail loudly rather than park forever — and a
`send` on a closed channel, a `recv` once a closed channel is drained, and a
second `close` are **runtime errors**, identical on both backends. (`close`
is type-dispatched: on a `File`/`Socket` it is the handle close it always
was; on a `Chan[T]` it is this endpoint drop.) Closedness is runtime state —
the checker does not chase it across tasks. A program with no `close`
behaves — and, in the C backend, compiles — exactly as before.

**`for msg in ch`** (gitea #79, DEC-ITER-5) pulls messages the same way a
bare `recv(ch)` does — parking on an empty, still-open channel — but ends
the loop NORMALLY at closed-and-drained instead of faulting: that is the one
place iterating a channel differs from calling `recv()` directly. A task
parked mid-loop responds to cancellation exactly as a parked `recv()` does.
Both backends lower it (the C backend since gitea #732): natively the loop
head is a recv park whose closed-and-drained edge jumps to the loop's end
instead of faulting. The native loop needs a non-`coop` loop over a bare,
un-rebound channel NAME of a non-request channel; a `coop for` over a channel
is still VM-only (it declines cleanly, same program); see `docs/iterators.md`'s
ITER-CHAN section.

`send` never blocks on an UNBOUNDED channel (the buffer grows). On a
**bounded** channel (`Chan(N)` / `Chan(cap=N)` — the capacity is an int from 1
to 2147483647, a literal outside that a compile error and a computed value
outside it a fault at the mint) a send
on a FULL channel **parks** the sending task until a `recv` frees a slot:
backpressure, on both backends.
`Chan()` stays unbounded on purpose (a bounded default would change where
every program's `send` parks): a producer faster than its consumer grows
the buffer without limit (200 million sends held 530 MB after 60 s and
kept growing), so a channel fed by outside input, a socket's reader or a
client's requests, wants `Chan(N)` (docs/dos-census.md row L1).

**Request channels (`Chan[Req, Resp]`, gitea #207 S1).** A channel whose
every message is a CALL that expects one answer — the reply slot rides the
message, so a reply can never reach the wrong caller (several receivers
parked on one plain channel are first-taker; a shared "outbox + correlation
id" misroutes, `docs/http-resources-design.md` §1.4):

```python
inbox: Chan[Request, Response] = Chan(64)  # bounded like any Chan
resp: Response = ask(inbox, req)  # send + PARK until replied
req: Request = recv(inbox)        # take ONE call: a reply is now OWED
reply(inbox, resp)                # answer it; the asker wakes
```

- Both types cross a task boundary (the request at the `ask`, the reply at
  the `reply`), so both obey the element rules above. `len`, `close` and
  `Chan(cap=N)` work as on `Chan[T]`; a FULL bounded request channel parks
  the asker before its call is posted, as a bounded `send` does.
- `send` on a request channel is a type error (every call expects an
  answer), and a request channel does not iterate (`for req in inbox` is
  refused — the loop has no statement to answer each call at the right
  moment; write `while True: req = recv(inbox) … reply(inbox, rep)`).
  `Chan[T]` and `Chan[Req, Resp]` are different types.
- ONE owed reply per (task, channel): a second `recv` on the channel while
  one is owed, a `reply` with nothing owed, and a second `reply` are
  runtime errors, the same text on both backends. A resource answers in
  order — that is what serialization means; a worker POOL is N tasks behind
  N inboxes, not N receivers on one.
- A task that ends OWING a reply (return, fault, cancel) FAILS it, so its
  asker faults (`ask(): the receiver ended without replying`) instead of
  parking forever; a call still queued when the channel's owner frees its
  pool fails as never taken (the wording below). `close` on a request
  channel FAILS every call
  still queued there (gitea #479) — a closed inbox takes no more calls, so
  unlike a `Chan[T]` it does not drain after the close: a queued asker
  faults with `ask(): the call was never taken (the channel was closed
  or its receiver ended)` (gitea #483; a call a receiver TOOK and left
  unanswered keeps `the receiver ended without replying`), and
  an asker parked on a full closed inbox wakes into `ask() on a closed
  channel`. A resource that stops serving should therefore `close` its
  inbox. One that merely RETURNS leaves the queue for a successor (the
  hand-written restart loop, `docs/http-resources-design.md` §4.5) — as long as a
  successor can still come: once the program's `main` is waiting (a join)
  and nothing is left to run — every task is parked and nothing can wake
  one — the calls still queued on a request channel NO LIVE TASK CAN
  STILL RECEIVE ON fail the same way (gitea #479/#505; on both backends and
  at any core count), so those askers fault instead of the program
  reporting a deadlock. "Can still receive" is the checker's static
  receive summary: a task that `recv`s on a channel parameter, or passes it
  on to a call or spawn that does, receives on it while it lives; a task
  that `recv`s on a channel it minted holds it for good. So a live server
  stuck on its own call to a returned backend loses only the backend call
  and then answers its own queue. When nothing is unreceivable, or the
  program receives somewhere the summary cannot follow (a channel read
  from a struct field, a list, an alias or a closure; a `recv` inside a
  method or a lambda), every call still queued on ANY request channel
  fails instead (the coarse rule). A task that mints a channel and only
  SPAWNS its receivers does not count as one: a receiver it would spawn
  only after some other failure woke it may find that queue already
  failed. A restart loop that is still running keeps the queue
  alive for the successor it is about to spawn. A cancelled asker's late reply is
  dropped by refcount — the reply slot is a refcounted future, never a pointer into the
  asker. A bounded Domain bounds an `ask`'s wait ("the Domain's deadline
  expired while waiting for a reply"). **A timed ask** (gitea #24):
  `ask(ch, v, timeout=d)` returns `Resp ! TimeoutError`, the reply or,
  once `d` has passed, `TimeoutError(waited)`, under the timed recv's rule
  (one absolute deadline armed when the ask is first reached, after its
  value; `timeout=0` polls, `None` or an `int | None` holding None waits
  with no deadline, a negative timeout faults). A full bounded channel's
  wait counts against the deadline (nothing is posted if it passes); a
  call that times out after it was posted is abandoned as a cancelled
  asker's is: the receiver may still take it, and its reply is dropped.
- `reply` belongs to the TASK that took the call: a helper it calls
  synchronously runs in that task and may `recv`/`reply` on its behalf
  (natively such a call declines to the VM for now — a native sync callee is
  its own child task); a generator body may not `reply` (or `ask` — it
  parks). Both backends lower all three in every
  block context a `recv` lowers in; the C backend keeps the recv rules (a
  bare-name channel; a recv loop's tail is park-free, so a `reply` there is
  the loop's own tail statement, not inside an `if`).

A `send` may sit inside control flow, not only as a flat statement. A Domain
**owner** may send on its own channels from inside the block, and from inside
an `if` or a loop there — it feeds the children it just spawned
(`examples/chan_owner_feeds.velo`). On a bounded channel those sends park
exactly like a spawned producer's, so an owner producing in a loop gets
backpressure too (`examples/chan_owner_backpressure.velo`). In a spawned
**child** the same holds, and a `match` arm may send as well
(`examples/chan_producer_branches.velo`).

A `with Domain()` may sit **inside a loop**: each iteration opens its own
nursery and joins it before the next begins, making a Domain a per-iteration
scope rather than a whole-task one. Because the join reclaims that iteration's
futures, a long-running loop of Domains stays flat in memory rather than
accumulating one future per iteration (`examples/domain_in_loop.velo`).
A `with Domain()` may also **NEST** inside another (backlog #60): the task
carries a stack of scopes, and each completion is credited to whichever scope
owns the child that sent it. The INNERMOST block binds `spawn … inside d` and
`d.cancel()`, so an inner block shadows an outer one and naming an enclosing
Domain from inside a nested block is a compile error — addressing an outer
scope by name is not supported yet. A deadline bounds everything nested inside
it: every park honours the TIGHTEST deadline over all open blocks, so an
unbounded inner block cannot escape an enclosing `with Domain(50ms)`. An escape
(`return`/`fail`/`!`/`break`/`continue`) joins every scope it leaves, innermost
first, running each level's `defer`s before that level's join — so an escape
produces exactly what falling off the end produces. When a deadline expires it
cancels the children of the block that ran out **and of every block nested
inside it**, clears those deadlines, and the blocks then finish draining
unbounded (a cancelled child still has to settle). Nesting depth is bounded:
lexically by the lexer's 64-level indentation cap, and dynamically — a called
helper that opens a Domain nests too — at 64 open blocks per task, past which
the Domain fails to open with a clear error. **The C backend declines a nested Domain**, so such a program runs on the
VM. A channel minted OUTSIDE a loop of Domains may not be used inside it, since
the first iteration's join frees it.

A **`match` inside a Domain block may park in its arms** — each arm can spawn,
await or recv against the block's nursery, so a match is the natural dispatcher
for "pick the work, run it concurrently" (`examples/chan_domain_match.velo`). A
`return` from an arm leaves the block and therefore joins it first, like any
other escape; the C backend declines that shape for now, so such a program
lowers on the VM. (A `select` arm's `return` is different since the joint
lift: it lowers on BOTH backends and joins first — while a return buried in
a park-free statement inside the arm still declines natively, identically
to the same shape anywhere in a Domain body.)

