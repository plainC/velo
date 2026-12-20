<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
## Diagnostics: `error`, `warning`, `note`

The compiler reports at three severities (`include/velo/lang/diag.h`):

| Severity | Rejects the program? | Raised for |
|---|---|---|
| **`error`** | yes | a syntax/type/name fault — the program is not run |
| **`warning`** | no | it compiles, but it's probably a mistake (calling a `@deprecated` task) |
| **`note`** | no | a lint remark (a task with no docstring) |

```
velo: app.velo:12:5: warning: task 'send' is deprecated: use send_v2 instead
velo: app.velo:31:1: note: task 'helper' has no docstring (a string literal as its first statement)
```

An **error** is sticky and first-one-wins: the check stops there, and it comes
back through the `velo_lang_eval_diag_t` out-param every front-end entry point
takes. **Warnings** and **notes** never stop the check — they *accumulate* into
a `velo_lang_diag_list_t`, so one compile reports all of them.

**Promotion.** `--warnings-as-errors` and `--notes-as-errors` (each also an env
var: `VELO_WARNINGS_AS_ERRORS` / `VELO_NOTES_AS_ERRORS`) make the compiler
*reject* a program for a diagnostic it would otherwise merely report — the
program never runs, and `--emit-c` emits nothing. The two flags are independent:
promoting warnings does not promote notes. A promoted diagnostic fails with its
own error code, and is still stored in the list at the severity it was *raised*
at — only its *reported* severity changes.

Where the policy lives is deliberate: the front end raises diagnostics and holds
no policy — `velo_lang_typecheck_diags` takes the `velo_lang_diag_policy_t` from
its caller. The `velo` driver checks the program, reports, and only *then* runs
it, so the decision is the driver's and the report never lands after the
program's own output.

### Runtime faults: `path:line:col: runtime error`

A **fault** (an out-of-range index, a missing key, a division by zero, a broken
struct invariant) happens after the program was accepted, so it is not a
diagnostic — nothing raised it and no policy can promote it. It is reported
under its own label, in the *same layout* so one parser reads both:

```
velo: app.velo:12:5: runtime error: index out of range
```

**Faulting on purpose: `fault(msg)`.** A program states its own broken
assumption with `fault(msg)`, which takes a `str` and faults the running task
right there, `msg` being the message (truncated to the diagnostic buffer, the
same on both backends):

```python
if n < 0:
    fault(f"check: n must be >= 0, got {n}")
# velo: app.velo:2:5: runtime error: check: n must be >= 0, got -1
```

It is a fault, not an error value: nothing catches it, cleanup on the fault
edge runs as for any fault, and a spawned child's `fault` fails its Domain. A
caller that should be able to recover wants `fail` and a `T ! E` instead. The
call's value is `None`, so a task that must return still says what it returns
after it. The standard library faults this way too (`json.as_str` on a number:
`json: expected string, got number`). A task of your own named `fault` wins,
as for every builtin.

**Ending the program: `exit(code=0)`.** `exit(n)` (positional only) ends the
whole process with status `n` (masked to 0..255, as `main`'s result is) after
every task has run its cleanup, from any task: the caller unwinds first (its
`defer` blocks run, as for a fault, but nothing is reported, and a `Domain`
join above it passes the exit on silently, an `isolate=True` scope included),
then the global stop cancels every other task at its next park, and their
`defer` and `terminate` cleanup runs, bounded by the shutdown budget
(`--shutdown-deadline-ms`; a stop with none set uses the signal path's). Past
that budget plus a grace the process ends with `n` regardless, so a sibling that
never parks cannot hold it. **A difference from Python:** `exit` in a spawned
task or a `Domain` child ends the program, not only that task. The call's value
is `None`, as `fault`'s. `exit()` is status 0. A host that runs a program
without the `velo` driver (an embedder, `--emit-lib`) sees the status through
`velo_stop_signal_exit_status` and owns ending its own process. A task of your
own named `exit` wins, as for every builtin.

**`assert cond` and `assert cond, msg`** state an assumption the same way,
as Python spells it: when `cond` is false the task faults with
`AssertionError: <msg>` (a bare `AssertionError` with no message), at the
`assert` statement. It is sugar for `if not cond: fault("AssertionError: " +
msg)`: `msg` is a `str` evaluated only when the assertion fails, there is no
`-O` mode that strips it, and a condition that holds costs one test. `assert`
is a soft keyword, a statement only where it cannot name a value (`assert = 1`,
`assert.x`, `assert[i]` and `assert += 1` still read as a name), so `assert(x)`
is the statement `assert (x)`, not a call of a task named `assert`.

**A failed comparison names both sides.** When `cond` is one comparison
(`==`, `!=`, `<`, `<=`, `>`, `>=`, `in`, `not in`, `is [not] None`), the
fault text goes on with a line per operand:

```text
AssertionError: one call
  left:  1
  right: 2
```

A name or a stored field is read again (not a `shared` value, which
another task may publish anew); any other computed side, a `@property`
included, is evaluated once, before the comparison, and its value is the
one shown. The left side still runs before the right: when the right is
held, so is the left, and a right side whose holding would move it ahead
of a left one that reads state appears as written. A `str` is quoted, so
`"1"` and `1` read apart (not escaped: a quote or a newline inside shows as
it is); a tuple shows its value as `print` writes it (`[1, "x"]`); a literal, a
constructor call and a value `str()` cannot render appear as written. A fault inside a side is reported at the
`assert`. The rendering is built only on the failing path. A `TaskFault`
read back by an awaiter carries the first 100 bytes of the text.

**Runaway recursion: `call depth exceeded`.** A recursion that never ends
faults the task at a recursive call's statement, like any fault (cleanup
runs, an `isolate=True` Domain contains it). Both backends check at the same
calls: every call through a function value or a dispatched method, and in a
cycle of direct calls the call that closes it (the first such call in source
order, walking the tasks as declared). The VM stops there once a million calls
deep; native code once the call would take the C stack below its floor, the
scheduler thread's stack (8 MiB, the main thread's `ulimit -s` on Linux and
macOS) less a margin of 256 KiB. So a deep but finite recursion that fits one
backend may fault on the other, but a runaway one names the same call on both.
A dunder the runtime calls without a call in the source (`__str__` behind a
print, `str()` or an f-string, `__eq__` / `__hash__` behind a Set or Dict key)
is checked as it is entered when a recursion can pass through it (gitea
#1466): the fault names the statement that printed, rendered, hashed or
compared, on both backends. One recursion is outside this: one through a task
that parks (natively each level is a task of its own, and the run runs out of
task slots first). A dunder recursion inside a compile-time macro is bounded
only by the compiler's C stack.
A program with nothing a fault could unwind (no `spawn`, `defer`, `with` or
lambda) and no fallible operation of its own ends with the same fault line
and status without unwinding.

**THE POSITION RULE (normative, gitea #544, DEC-544-1).** *A fault names the
START (line:col) of the innermost STATEMENT being executed in the innermost
velo frame that is running, in the file that statement is written in.* Every
paragraph below is a corollary both backends implement:

1. a statement's HEAD — an `if`/`elif`/`while` condition, a `match`
   scrutinee, a `for` iterable and each step of a `for` over a Dict or Set
   (its size-change fault, gitea #1030), a `with` expression (a Domain
   deadline included) — belongs to that statement, never to an arm or body
   statement, nor to the caller; a `select`'s `timeout <ms>:` arm reads as a statement
   of its own, so its duration names that arm, not the `select` (gitea #712);
2. a lambda body names the statement that CALLS the lambda;
3. a fused shape (a `recv` loop, the `with open` desugar, a `for` over a
   generator) names the statement the SOURCE shows, not the shape's root;
4. an implicitly-run dunder (`__hash__`, `__eq__`, `__str__`) names its own
   faulting statement, and so does a generator body; a fault crossing a
   nested run (the VM's sub-VM, native's shared slot) keeps the INNER
   position when it has one, else the enclosing statement's;
5. an awaited child's fault names the `await` (with the generic wording),
   and the CHILD's own fault line — its position, its message — is printed
   first (gitea #544 S5, DEC-544-5): one `velo:` line per observed fault, so a
   chain of awaits reads innermost first. A cancelled child is not a fault and
   prints no line of its own;
6. a macro expansion names the invocation statement;
7. position-less is legal ONLY for the deadlock, an out-of-memory with no
   statement to blame, and a failure before or outside any statement (no
   runnable `main`, a scheduler or extern tier that will not boot);
8. a prelude body (`min`, `divmod`, `str.partition`, ...) is not a frame of
   its own for the position, as a lambda body is not: its fault names the
   calling statement in the nearest frame outside the prelude, through any
   number of prelude and lambda frames (`xs.sort(key=f)` with a faulting `f`
   names the `sort`); a prelude generator (`enumerate`, `reversed`, `zip`)
   included, whose fault names the consumer's statement, overriding
   corollary 4. The debugger still shows the prelude frame, at its own
   `<prelude>` line.

The rule is also stated once in `include/velo/lang/faultmsg.h`'s header; a
change to it changes both. It is COMPUTED once, per statement, head and
lambda, by the shared fault plan (`src/velo/lang/fault_plan.c`,
`--dump-fault-plan`; gitea #563 S5): the VM's statement table and native's
`velo__sites[]` are filled from its rows, so neither backend derives a
STATIC position of its own (the run-time halves stay: the VM's
caller-frame fallback for a lambda, corollaries 4 and 5).

**The position is the STATEMENT the fault is in**, on both backends, and that is
a deliberate floor rather than a limit of one of them. The VM knows the
faulting instruction exactly; the C backend records a fault at the per-statement
guard it already emits, because the high-frequency faults (every index, key and
checked division) are raised inside the fixed `static inline` runtime the
generated C includes, which is handed an error word and no source position.
Reporting the statement on both is what lets a fault be *specified* as "faults
at this line" instead of "faults" — and a backend that named a different line
from the other would be a silent wrong answer, since a fault prints nothing to
stdout on either side.

**A fault inside an imported module names that module's file**, not the entry
file: a merged program has one AST and several sources, so a line and column
alone are not a location. The VM's chunks carry the module path beside the
positions; the C backend bakes a fault-site table into the emitted unit.
An imported task's default argument (or a struct's field default) runs as
part of the CALLING statement, so its fault names that statement, in the
caller's file (gitea #1468).

**Natively there is now a message too** (gitea #361): the same fixed wording
the VM uses for the same fault — `index out of range`, `division by zero`,
`key not found`, `tensor shapes disagree`, and so on — comes from ONE
table (`velo/lang/faultmsg.h`) that BOTH backends read (the VM since gitea
#367), so a wording cannot drift between them. A handful of faults bake in a
value only known at the fault site (a struct's own name for a broken
invariant, the two counts in a failed `reshape`, an `@extern` symbol); those
are built where they fire, identically on both backends, rather than drawn
from the fixed table. The emitted unit carries the message alongside the
fault-site table (a `velo__fault_msg` field on the entry task, copied out of
a thread-local slot at terminate exactly like the position is), and the host
program decides what to print — the project's own driver prints the `: <msg>`
half only when one was latched, falling back to the bare position-only line
otherwise. A few sites still carry no message by design (a structurally
unreachable defensive arm in protocol dispatch; the module-spawn-v combined
reserve/refuse check, which no parity case can reach) and a couple carry a
narrower message than the VM's on purpose, documented at the call site (the
`str ! IoError` form of `sock_read`'s bad-`max` fault always says
"sock_read", never "sock_read_bytes" — the plain, non-error-union form
names the real builtin). `tools/parity.sh` compares this stderr fault LINE
between the two backends, not only stdout, whenever either side faults.

One shape does not report the faulting statement's own position: **no
position at all** — the old `velo: runtime error: <msg>`, printed rather than
a guessed line — for a failure that happens before or outside any
instruction: no runnable `main`, a scheduler or extern-tier that would not
boot.

**A fault while evaluating a `return` (or `fail`) expression is blamed at that
`return`/`fail`**, on both backends (gitea #387). Natively those two statements
are exempt from the fault EDGE — they are already leaving and carry the result
— so they used to record no position either, and the CALLER's statement was
reported instead; they now record their own site right after the value is
evaluated, exactly as every other statement does. The innermost faulting
statement still wins: a call inside the expression that faults in its own
body is blamed there.

**A fault inside a user dunder that a statement runs IMPLICITLY is blamed at
the dunder's own faulting statement**, on both backends (gitea #416): a
`__hash__` / `__eq__` faulting while a set or dict literal, `add`/`remove`/`in`,
`d[k]`, `d[k] = v`, `d.get` or a comprehension probes a struct key, and a
`__str__` faulting under an f-string, `str()`, `print` or `print(file=)`. Not the statement that
triggered it — the same innermost-wins rule an explicit call follows. (The VM
runs these dunders in a sub-VM and used to blame the trigger.)

**A fault inside a `defer` / `errdefer` body is blamed at the defer
statement that faulted**, on both backends, whichever edge ran the body —
fall-off, `return`, `break`/`continue`, a `fail` running an errdefer, a loop
iteration's or a `with Domain()` block's exit, or a cancellation (gitea
#421). Natively a defer body skips on the latch rather than jumping, so it
used to record no position and the CALLER's statement (or, in `main`, no
position at all) was reported instead.

**A local a declared `defer` / `errdefer` body reads cannot be retyped
afterwards** (`mut x = 1`, `defer: print(x + 1)`, then `x = x / 2` is an
error naming the local and the defer's line): the body is compiled at the
type the local has where the defer is declared, and the rule holds until the
block that declared the defer ends (every rebinding counts: an assignment, a
`for` variable, a `match` capture). Annotate it (`mut x: float =
1`), or retype it before the defer (gitea #690). Inside a defer / errdefer
body an outer local cannot be retyped either (the body runs after the code
that follows it); a local first bound in the body is the body's own (gitea
#695).

An **awaited child's** fault is not one of these: it is reported at the
`await`, on both backends, because that is the statement the parent stopped
on. The child's own line is not lost: the explicit `await` (or `select` arm)
that observes the failure prints it FIRST, through the same renderer, then the
parent's own report follows (gitea #544 S5):

```
velo: app.velo:5:5: runtime error: division by zero
velo: app.velo:12:9: runtime error: awaited task failed
```

The child's failed future carries its position and message beside the code;
a message longer than the carry (111 bytes) is cut by one rule on both
backends and ends in `…`. Only the explicit observation prints: a contained
fault nobody awaits (`Domain(isolate=True)`) and a scope's own join (`a
spawned task failed`) print no child line.

**A plain CALL of a task that parks is not an await**, even though the C
backend lowers it as one (spawn + immediate await): `r: int = slow(3)` is an
ordinary synchronous call in the source, the VM runs `slow` in a frame of the
caller's own VM, and a fault inside it is blamed at `slow`'s own faulting
statement with its own message — on both backends (gitea #183). Natively the
child's failed future carries the site and message it latched, and the
caller's await edge adopts them; an explicit `await` never does. The two
rules compose: if `slow` itself awaits a spawned child that faults, the report
is `slow`'s own `await` line with the awaited-child wording, because that is
where the fault was inside `slow`. A fault in the callee's `return`
expression is blamed at that `return`, exactly as for a plain synchronous
callee (gitea #387).

**A generator's own fault is the OPPOSITE of the awaited-child case above: it
is blamed inside the generator, never at the consumer** (gitea #360/#234,
ruled 2026-10: an earlier draft of #234 proposed the consumer's own line —
"where the `for`/binding pulled from" — as the spec; that text is
superseded). A `yield xs[9]` whose index is out of range faults at that
`yield`, whether it is pulled lazily (`for v in gen(...):`) or eagerly
(`xs: List[T] = gen(...)`) — two separate native code paths, pinned
separately. A `yield from` delegate that itself faults is blamed at the
DELEGATE's own faulting statement, not at the `yield from` or at the
consumer — the innermost faulting statement wins, through as many lazy or
delegating levels as the program nests. A fault reached only after an
earlier successful resume is blamed at that later yield, not the first one.
The one exception is the generator DELEGATION DEPTH CAP itself (`yields`
recursing past `VELO_GEN_MAX_PULL_DEPTH`, see the generator section below):
a refused pull has no faulting statement of its own — nothing inside the
over-deep generator ever ran — so both backends settle on whichever
delegating `yield from` statement's own recursive pull tripped the cap,
which is simply the ordinary rule applied one level up. Each backend used to
lose this position its own way: the VM's generator pull runs its own nested
VM, and naming it meant overwriting a sub-VM's already-correct position with
the consumer's; the C backend's generator step machine never recorded a
`yield`'s or a delegating statement's own site in the first place. Both are
fixed the same way the ordinary case already worked — preserve/record the
position where the fault actually happened, first-wins, rather than
wherever something later notices it — and a backend that named a different
line from the other here would be exactly the silent divergence the
plain-statement rule above exists to prevent.

**Running out of memory is a fault, not an error value.** Every allocation a
program makes — a string, a list, a dict, a struct, a closure's captures —
comes out of the task's own arena, and when the arena cannot grow the fault is
reported with a position like any other and the task dies: `velo:
app.velo:9:9: runtime error: out of memory`, exit non-zero. It is deliberately
**not** an `! E` on any signature, and **a program cannot catch it**: there is
nothing a `domain.velo` program could do about it that the runtime cannot do
better by stopping, and making every string concatenation fallible would buy a
recovery path the language has no way to use. Both backends report the same
code (`VELO_ERROR_OUT_OF_MEMORY`) and the same message at the same statement.

The one shape without a position is a task that carries **no** other fallible
operation: it has no error latch for the fault to ride, so the report falls
back to the position-less `velo: runtime error: out of memory` rather than
inventing a line. The exit status and the absence of a crash are the same
either way — which is the part that changed, since before gitea #45 item 6 an
allocation failure was a `SIGSEGV`.

