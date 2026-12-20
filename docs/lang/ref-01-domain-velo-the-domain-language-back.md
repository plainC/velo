<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# `domain.velo` — the domain language (backlog #13)

The Python-like, statically-typed, task-oriented surface language that lowers
onto the Velo runtime. This directory documents the compiler as it is built;
the language *vision* lives in [`docs/domain.velo`](../domain.velo) (surface
sketch) and `../items/velo.md` (design notes), and the compiler-architecture
ancestor is backlog §13 (`metascript`).

For where the language stands — and where it's headed — against Python, Go, and
Erlang, see [`comparison.md`](comparison.md); for Erlang and Elixir readers,
what Velo has, lacks and rules out is in [`erlang.md`](erlang.md).

The standard library and the C runtime are documented, declaration by
declaration, in the generated [API reference](../api/README.md); every
command-line option is in [`docs/cli.md`](../cli.md).

## Running a program: `velo prog.velo`

```sh
velo examples/ack.velo      # compile + run; prints the result of main()  -> 61
```

The executable runs the task named **`main`**, compiled + executed on the
bytecode VM. The source (and every file it imports) is read with the
**cooperative file API** (`velo_file_read_all`, `include/velo/file.h`) — a
coroutine over the IO-multiplexing layer, not a blocking off-scheduler read
(single-buffer read-all for now; streaming later). Parse/runtime errors print a
`path:line:col: message` diagnostic to stderr and exit non-zero; the result is
printed to stdout. (Runtime log lines also go to stdout by default — use
`--quiet` for just the program output.)

**Cores.** A program runs on **one** scheduler unless you ask: `velo --cores N
prog.velo` (or `VELO_CORES=N`) boots `N` schedulers, one per OS thread, and
**places** the program's children across them at spawn — its `parallel for`
children, and every `spawn` of a task whose arguments are copied values or
moved handles and whose body touches no channel (the stdlib HTTP server's
per-connection handlers are the shape this was built for); a spawn that shares
a `Chan`, a function value or an `@extern` handle stays on its spawner's core
(`velo --why-pinned prog.velo` prints the verdict and the rule per spawn site,
see [below](ref-18-architecture.md#which-children-run-on-another-core---why-pinned)). The default of 1
keeps every program byte-for-byte as before — the same output, the same fault
line, the same completion order — so nothing changes until you opt in.
Which orders are promised (both backends, every `--cores N`), which are
merely deterministic at `--cores 1`, and which are unspecified: the
classification in `docs/lang/execution-order.md` (RULED 2026-10-16, normative).
`--debug` and `--dap` always run on one core (the debugger stops one task at a
time). `--extern-schedulers N` is a separate knob: dedicated schedulers for
`@extern` runtime calls, booted above the cores. `--cpu-affinity` (or
`VELO_CPU_AFFINITY`) binds each core to one CPU in a named order or an explicit list
([`docs/scheduling.md`](../scheduling.md)).

### The entry task's signature

`main` may be written in any of **four** shapes, all admitted by one checker
rule (`typecheck.c`'s `main_return_cannot_escape` / the entry-args predicates)
so both backends accept and reject the same programs:

```python
task main() -> int: ...
task main(args: List[str]) -> int: ...
task main() -> int ! SomeError: ...
task main(args: List[str]) -> int ! SomeError: ...
```

**Parameters — none, or one.** `main()` takes nothing. `main(args: str)`
receives *the caller's argument line* — for a program the caller is the shell,
so `velo prog.velo a b` and the compiled `./prog a b` both give `"a b"` (a JOIN
of the recorded arguments, not the original unquoted shell line — see
`velo/os_env.h`'s own doc for the distinction). `main(args: List[str])`
receives the *same* recorded arguments as a **list**, one element per
argument — `["a", "b"]`, exactly what `sys.args()` already returns (`from sys
import args`), read a second way: whichever spelling a program uses, it can
never see the two disagree. Anything else — a second parameter, a non-`str`/
non-`List[str]` type, a default, `*args`/`**kwargs` — is refused: nothing
calls `main`, so there is no caller to supply anything else, and a rule that
let a mismatched shape through would hand each backend's binder a shape it
was not written for (a measured segfault, historically, for the `str` case).

**Nothing calls, spawns, or names `main`** (gitea #605). The entry runs
once, as the program's entry: a call `main()`, a `spawn main() inside d`, and
a task value `f = main` are all compile-time errors on both backends ("the
entry 'main' cannot be called or spawned" / "... used as a value") — put the
shared work in a helper task and call that. The rule keys on the *entry*
(the top-level `main` of the program's own file), not the spelling: a struct
method named `main`, or an imported module's own `main` (`util.main()`,
`spawn util.main() inside d`), is an ordinary task and stays callable.

**Return type: escapable, optionally fallible.** The entry `main`'s OK result
must *escape* to the host — it is read off the finished task, whose per-run
arena is then freed. Only a by-value scalar fits its own 64 bits and escapes,
so `main` may return **`int` / `float` / `bool` / a `char` / an `enum` /
`None`** (an enum yields its integer value), *optionally as the OK half of a
fallible `! E`* — `task main() -> int ! IoError:` is exactly as legal as
`task main() -> int:`, and the rule applies to the OK half alone: `-> str !
E` is refused for the same reason a bare `-> str` always was. Every
**by-reference** OK type — a `str`, a `List`/`Dict`/`Set`/`tuple`, a **struct
/ protocol / sum**, a channel/range/file/… — is a pointer into that freed
arena and cannot escape, so returning one from `main` (bare, or as `! E`'s OK
half) is a **compile-time error** on both backends. (This holds even for a
nullable struct that is `None`: declare `-> None` for that. The VM's
value-based runtime check still guards a *non-`main`* top-level entry, which
this rule does not constrain.)

**A fallible `main`'s error half is rendered, not silently dropped.** If
`main` returns (or `fail`s) its error half, the driver prints it to stderr —
one line, the SAME format on both backends, whether or not `main` parks
first (an async fallible `main` lowers natively since gitea #466) — and
exits **1**:

```
velo: error: <TypeName>: <the error struct's __str__ output>
```

or, when the error struct defines no `__str__`, the opaque form every other
struct without one renders as:

```
velo: error: #<TypeName>
```

or, for the AMBIENT error structs (`IoError`, `ValueError`, `EOFError`,
`StopIteration`, `RefineError`), which define no `__str__`, the type name and their first `str`
field (`path`, `text` -- the input that failed to parse, for a `ValueError` --
and `name`):

```
velo: error: <TypeName>: <first str field>
```

Only this line reads that field: `print()` and `str()` of an ambient error
struct still give the opaque `#<TypeName>`.

This is rendered **before** the per-run pool that owns the error struct is
freed (`vm.c`'s `lang_vm_render_main_error`, `codegen.c`'s
`emit_main_error_render`) — the same "the driver is main's one caller, and it
renders before teardown" argument that makes a fallible `main` safe despite
the escape rule above: the error struct itself is pool-owned and never
escapes as a value, only its *rendered text* does. This is a **DISTINCT
event** from a runtime FAULT (an unhandled div-by-zero, an out-of-range
index, …), which reports the `velo: <path>:<line>:<col>: runtime error:
<msg>` form instead (both backends, gitea #361) — the two currently share
exit status 1, but never share the `error:`/`runtime error:` LABEL, so a
transcript can always tell which happened. Its OK half is the result like
any other `main`'s: `return 7` from a `-> int ! E` main exits **7**, as from
a `-> int` one (gitea #466; the VM used to exit 0 there). An error half
whose type is a SUM of several error structs (`! E1 | E2`) is
checker-legal but does not lower **natively** yet
(the driver's report needs one statically-known struct to name; a sum's
actual variant is a runtime fact) — the VM runs it, `--emit-c` declines it.

### `--print-result` (gitea #271; the former default, before `--quiet-result`)

By default the runner does **not** print `main`'s return value — the
process **exit status** carries it instead, unconditionally, which is what
lets `&&`/`||`/`$?` and any other shell tooling built on `velo` see success
or failure the ordinary way. Any **integer-valued** result is masked to the
OS's 0-255: an `int`, an `enum` (its integer value), or a `char` (its code
point); a `bool` exits 0/1; a `float` or `None` exits 0.

`velo --print-result prog.velo` additionally prints that same value as the
last stdout line — useful when running a program interactively or from a
test, less so as a general default (which is why it is no longer one): it
renders an `enum` as its integer value (even one with a `__str__` or
`@derive`, unlike `print`), a `char` as its UTF-8 encoding and a `float` as
its shortest round-trip decimal (`0.30000000000000004`) — the same
renderings `print` gives. (The EXIT STATUS, by contrast, is
always a number: the 8-bit truncation C's own process exit status has — the
same value whether or not `--print-result` is given.)

`--quiet-result` is now a deprecated no-op: it already named exactly
today's default, so it is still accepted for scripts written against the
old flag, but does nothing.

### `--debug`

`velo --debug prog.velo` runs the program under an interactive debugger. A
`dbg> ` prompt comes up **before the program starts** — that is the only place a
breakpoint can be installed before the first instruction — and again every time
the program stops. `continue` at the first prompt starts it.

```
$ velo --debug prog.velo
dbg> break 12
breakpoint at line 12 (1 set)
dbg> continue
stopped: task 1 at prog.velo:12:5, breakpoint, 1 frame(s)
dbg> locals
frame 0 of 1, 2 slot(s)
  n = 41
  label = "count"
dbg> print n
  n = 41
dbg> continue
```

| verb | | what it does |
|---|---|---|
| `break <line>` / `break <path>:<line>` | `b` | stop at the first statement at or after that line (a breakpoint **moves** to it, and the reply says where) |
| `continue` | `c` | resume, or start the program at the first prompt |
| `step` | `s` | run to the next statement **anywhere** — into a call, or out of a return |
| `next` | `n` | run to the next statement **at this depth or shallower**: a call runs through |
| `finish` | `fin` | run to the **caller**: the rest of this frame runs, and the stop is one level out |
| `where` | | the position, task id, stop reason and call depth |
| `backtrace` | `bt` | every frame — name and `path:line:col` — **outermost first**, with `*` on the selected one |
| `frame [n]` | `f` | select frame `n`, which `locals` and `print` then read; with no argument, report the selected one |
| `locals [frame]` | | every slot of a frame, the **selected** one by default; a compiler temporary shows as `<slot N>` and an unreached binding as `<unset>` |
| `print <name>` | `p` | one local of the selected frame — a **slot lookup**, not an expression evaluator |
| `inspect <name>` | `i` | an `Array`/`Tensor` local's format, shape and statistics |
| `tasks` | | the debuggee engine's live tasks: id, park state, and which is stopped or targeted |
| `target [<id>\| default]` | | make one task the only one a breakpoint stops; with no argument, report the set |
| `quit` | `q` | kill the program and detach |
| `help` | | the list above |

**`inspect` summarises a tensor without printing it.** `print` on a compound
local reports its kind and no contents — nothing hands back a pointer into the
paused task's memory — and for an `Array`/`Tensor` that is exactly the wrong
answer, because the question is usually "is this full of garbage". `inspect`
reduces the block in one pass instead:

```
dbg> inspect weights
weights: F32 [128, 64]
  count 8192   min -0.31   max 0.29   mean 0.0004   nan 0
```

The format and the shape are the **object's**, not the annotation's, so a view
reports its own extents and a dynamic `Array[F32]` reports the length it
actually has — and a `transpose`, `slice` or `reshape` is summarised over **its
own** elements, not its base's. **NaNs are excluded from the range and the mean
and counted beside them**: a range that went `nan` the moment one element did
would answer nothing about the other eight thousand. An **infinity** is not
excluded — it is an ordering extreme, so it shows up as the min or the max. An
all-NaN block has no element to answer about and reports `nan` in all three.
For an integer format `nan` is always 0, which is a statement about the
encoding rather than about the data.

**Frame 0 is the entry body, not the innermost frame** — the opposite of gdb,
and the one convention the whole debugger shares (`locals 0`, `frame 0` and
`bt`'s first row all mean the same frame). So `bt` reads most-recent-call-LAST,
the way a Python traceback does, and marks the selected frame:

```
dbg> bt
  #0 main at prog.velo:18:5
  #1 middle at prog.velo:13:5
* #2 inner at prog.velo:8:5
```

An **outer** frame is shown at its **call**, not at the statement after it, and
its locals are what they were when it made that call — so a caller's `x = f()`
reads `<unset>` while you are stopped inside `f`. **Every resume reselects the
innermost frame**, as gdb does: a `frame 0` does not survive a `continue`,
`step`, `next` or `finish`.

**VM only.** A `--emit-c` binary is debugged with gdb; nothing here affects the
C backend. A breakpoint inside a generator or a dunder body is refused at set
time (those run in sub-VMs that cannot suspend), and one *reached* in such a
context is counted rather than silently missed — `where` reports the tally,
which means the count is only visible at a stop.

**A breakpoint stops only a TARGET task, and by default that is the entry task
alone.** A breakpoint is per-*program* — one compiled function is shared by
every task running it — so an unfiltered stop would fire in whichever task
reached the line first. The consequence to know: a breakpoint on a line that
only a *spawned* task reaches is installed and simply never hit, and the miss
is deliberately not counted (the tally above is about "reached somewhere nothing
can stop", which is a different question).

`tasks` and `target` are what you do about it:

```
dbg> tasks
scheduler 0, 3 task(s)
  TID STATE   NOTE
    2 ready
    3 ready
    1 future  stopped, target
dbg> target 2
stop targets: task 2
```

`tasks` lists the debuggee engine's live tasks — the id `target` accepts, where
each one is parked, and which is stopped or targeted. Two things it does not
show: the task that is *running*, which at a prompt is always the debugger's own
controller, and anything on another scheduler (a v1 debuggee has one).

`target <id>` makes that task the **only** one a breakpoint stops, replacing the
previous choice; `target default` restores the entry task; a bare `target`
reports. The set **survives a resume** — unlike the selected frame, which every
resume clears — because "keep stopping this task" is the whole point of setting
it. One id at a time, because a v1 session stops one task: a second target
reaching a breakpoint while one is stopped runs straight through.

**A target that names nothing is silent**, and that is the honest cost of the
one workflow that matters. A spawned task does not exist yet at the pre-run
prompt — which is the only moment at which its target can be set *before* it
reaches a breakpoint — so the id is only checked for being an id at all. The
loop is: run once and read the ids off `tasks`, then run again and `target` one
from the first prompt. Ids are assigned in order and are stable for a given
program. Note also that the debuggee's other tasks **keep running while the
prompt is up**, so a short-lived task listed by one `tasks` may be finished by
the time you type the next line — and task ids are **recycled**, so a target
left installed can later match an unrelated task in the same run.

**A step can end the program instead of stopping again.** `finish` in the entry
task's own body has no shallower frame to land in, and neither does a `return`
from it under any of the three verbs: the step is accepted, never lands, and the
program simply runs to completion. That is the honest outcome rather than a hang
— the prompt does not come back, and the run exits as it normally would.

**A derived dunder is not stepped into.** A `__eq__`, `__hash__` or
`__str__` that `@derive[...]` generates usually runs as one shared C routine
over the struct's layout (both backends call it), not as bytecode: it has no
user source lines, so `step` treats it like a builtin and never stops inside it.
(No dunder body is a stop on the VM — a hand-written one is fenced too, see the
breakpoint note under **VM only** above.) (Ruled 2026-10-16, gitea #593.)

**A breakpoint outranks a coincident step.** When a step lands on a line that
also holds a breakpoint there is one stop, and `where` reports it as
`breakpoint` — it is the thing you asked for by name. A breakpoint also
interrupts a `next` or `finish` that was heading somewhere else, which is why
the reason column is worth reading.

**Stepping costs throughput for the rest of the session.** The first step of a
session patches every statement of the program, and they stay patched until the
session ends (un-patching them under a paused task would swallow its next stop).
A `continue` after a step is therefore slower than one before it. A debug
session is not a throughput context; this is written down so the slowdown is not
a mystery.

**Stdin is read the same way whether it is a terminal or a pipe**, so a session
scripts: `printf 'break 12\ncontinue\nlocals\ncontinue\n' | velo --debug
prog.velo`. EOF is a `quit`.

**`quit` kills the program**, so there is no result to print: the run says
`velo: debug session ended; the program did not finish` on stderr and exits
nonzero, rather than reporting the killed task's zero-initialised value as an
answer. It **refuses** while a task the program *spawned* is stopped —
abandoning one of those is a known-unsafe path in the debugger core — and says
so; `continue` is the way out. That refusal is reachable exactly when `target`
has been pointed at a spawned task, which is the pairing to keep in mind.

The verbs themselves are written in velo (`modules/dbg/dbg.velo`) over the
`debug` standard module; the design of record is `docs/debugger-repl.md`, and
the core it drives is `docs/debugger-core.md`.

#### `dbg` at a shell prompt

The same debugger is a **shell command** (POSIX only, where `velo --shell`'s
client/server split is). `dbg run <program.velo>` starts a debuggee on its own
thread inside the shell server; every other `dbg <line>` is one REPL line, with
the same verbs and the same replies:

```
velo> dbg run prog.velo
dbg: debugging prog.velo — set breakpoints, then `dbg continue`
velo> dbg break 12
breakpoint at line 12 (1 set)
velo> dbg continue
stopped: task 1 at prog.velo:12:5, breakpoint, 1 frame(s)
velo> dbg locals
frame 0 of 1, 2 slot(s)
  n = 41
  label = "count"
velo> dbg continue
count=41
dbg: the program finished
```

The session lives between command lines: `dbg break` and `dbg continue` are
separate shell commands and the breakpoint, the stop and the selected frame
survive both. A line that resumes the program (`continue`, `step`, `next`,
`finish`) answers with the NEXT stop rather than immediately — or, if the
program is still running a second later, with nothing, and the output arrives
with the next `dbg` line. There is one debuggee at a time; `dbg quit` ends it,
and so does leaving the shell. A reply longer than the shell's 8 KB frame is
truncated and says so.

On Windows the row answers "use `velo --debug <program.velo>`".

