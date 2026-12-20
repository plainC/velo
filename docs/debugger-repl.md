<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# D2 — the debug REPL: census and design round

## Current state (2026-10-10): D2 COMPLETE (S1-S6 shipped); D-MEM (gitea #62) designed + ruled, NOT built

Status: D2 design of record; all eight DEC-D2-* RULED 2026-08-30 and
implemented. The doc's own "D2 IS COMPLETE" section (before section 8)
confirms it. The second half of the file, "D-MEM", is a separate design round
(gitea #62); its four DEC-62-* were ALL RULED 2026-09-04 as recommended, and
no D-MEM slice has landed (no D-MEM-N commit found in git log).

Landed D2 slices (git log):
- Design commit:                                              5ecaf996
- S1 `velo --debug`, smallest REPL:                           6cd5456e
- S2 step / next / finish:                                    cf8b4ed4
- S3 backtrace + frame (and @native rows can mint str):       d5700e4d
- S4 inspect (tensor statistics):                             256304a6
- S5 tasks + target (debuggee picker):                        e5c65c08
- S6 `dbg` in the shell, debuggee on its own thread:          646403f4
- `dbg` line as a stage, gdb-style foreground wait (#1627,
  DEC-1627-1/2 ruled 2026-12-01): see S6 deviation 3; the 1 s settle
  deadline is gone.
- Prerequisite D0 core (see docs/debugger-core.md):           2acfa29f et al.
- D3 (DAP) later reused the same fifty `debug` rows (docs/dap-design.md).

Open DEC / residue:
- DEC-D0-ABANDON: this doc says "unruled / OPEN DEFECT" in places; it was
  RULED 2026-09-03 (see debugger-core.md). D2 `quit` routes around it:
  kills the debuggee then detaches, refuses if the stopped task is a spawned
  child inside `with Domain()` (DEC-D2-ABANDON-POLICY).
- Named but not fixed (D2 IS COMPLETE section): velo_file_read_all's nested
  engine is still re-entrant even with the binding restored; two emitted
  modules cannot define a same-named helper task (S5 deviation 8).
- Fenced out (section 6): wire protocol (became D3), `--emit-c --debug`,
  watchpoints, conditional breakpoints/expression evaluation, stop queue,
  Domain/nursery subtree pause.
- D-MEM ladder (ruled, unbuilt): D-MEM-1 `mem` + `stack [n]` (8KB/truncation
  rule + truncation pin); D-MEM-2 `dump` over pools; D-MEM-3 hex format +
  `dump arena hex`. DEC-62-1..4 ruled: pools+arena as regions; verbs
  mem/stack/dump; typed+hex+summary formats (raw-to-file and JSON recorded as
  growth points); pool indices valid only within a stop.

**Next slice reads:** for D-MEM-1: "# D-MEM", "## What the words mean here,
censused", "## The surface", "## New accessor rows", "## DEC-62-*", "## The
slice ladder", plus section "7. The slice ladder" S4 (inspect) and S3 (frames)
for the transcript-pin style. For a new D2 verb: "## 3. Census C", "## 7" S1
and S5 deviations, "### DEC-D2-VERBS". For quit/abandon: "### DEC-D2-ABANDON-
POLICY" and "## 4. Census D".


**Status: RULED — this is the design of record for D2. All eight
`DEC-D2-*` questions were put to the maintainer and ruled 2026-08-30, each
as §8's recommendation: TOPOLOGY = (a) `velo --debug` first, the shell arm
as S6; BINDING = (c) ordinary `@native` rows over the process-global
session (reversing D0's fence, whose axis §2.1 measures as wrong);
ABANDON-POLICY = (c) `quit` kills the debuggee then detaches, with (a)
refuse as the fallback when the stopped task is a spawned child inside a
`with Domain()`; FRAMES = (a) pull both accessors forward; PROMPT = (a)
poll-with-timeout; VERBS = (a) gdb spellings with one-letter aliases;
STATS = (a) the five columns; SCRIPT = (a) non-interactive sessions in
scope. Implementation proceeds by §7's slice ladder.** Every fact in the
census below is read from the tree at `2acfa29f` (`lang: locals debug info in
every chunk — inspect completes D0 (s4)`) and cited `file:line`; three are
MEASURED by probe rather than argued and are marked as such.

## Why this is its own file, not a section of `docs/debugger-core.md`

The repo's convention is **one mechanism, one doc** — `arena.md`,
`timer-subsystem.md`, `modules.md`, `async-terminate.md` each own a mechanism
and its rulings. Two things make D2 a different mechanism from D0:

1. **`docs/debugger-core.md` is CLOSED.** Its header says every DEC "was RULED
   by the maintainer on 2026-08-30", and its §7 ends "**D0 IS COMPLETE**"
   (`docs/debugger-core.md:1258`). Appending a live design round with eight
   unruled questions to a design *of record* makes it ambiguous which rulings
   are settled — the exact thing that file's header exists to state.
2. **The subject is different.** D0 is a C API over the VM: patch an
   instruction, park a task, read a frame. D2 is a *topology and a surface* —
   where the debuggee runs relative to the debugger, where a session lives
   across commands, which verbs a user types. Its DECs are about policy and
   scope, D0's were about mechanism.

So: this file, cross-linked. `docs/debugger-core.md` §7 stays the record of
what the core does; every "what D2 will find missing" line there
(`:1264-1266`) is answered here.

---

## 0. The three facts that order everything else

The census produced three hard constraints. Together they eliminate most of the
design space before any preference is expressed, and the first person to design
D2 without them will design something that cannot be built.

1. **There is no way to run a velo program as a task in an existing engine.**
   The only production entries are `velo_lang_run_vm` /
   `velo_lang_run_source_vm` (`include/velo/lang/vm.h:195`, `:208`), both of
   which funnel into `velo_lang_vm_run` (`src/velo/lang/vm.c:6805`), which
   creates its *own* scheduler (`vm.c:6958`), its own engine, and **blocks in
   `velo_engine_run(engine)` (`vm.c:7049`) until the program ends.** A debuggee
   is therefore always "whatever thread called `velo_lang_vm_run`, for the
   duration of the whole program".

2. **A velo-written shell command cannot park, and is driven with no engine at
   all.** `velo_apps_module_command_run` mints the task and runs it to
   completion on the *calling thread* with `velo_task_drive(t, 0)`
   (`src/velo/apps/module_command.c:119`), which loops on YIELD only
   (`include/velo/task.h:280-329`) and turns a BLOCKED return into a failure
   (`task.h:286-295`). The emitter refuses the shape outright:

   > "`--emit-module` needs a `main` that runs to completion in one slice; this
   > one is asynchronous (it spawns, awaits or parks) and a module task reached
   > through a command's synchronous handler has no engine to park on"
   > — `src/velo/lang/codegen.c:21521-21527`

   **So a velo command can never own an interactive prompt.** velo's only stdin
   is `stdin()` → a `File` (`src/velo/lang/native.c:2284`) whose reads are
   parking `IO_READ*` opcodes (`native.c:2280-2281`). A velo REPL *loop* is
   unrepresentable in the one packaging the shell rewrite uses.

3. **A VM-only `@native` row is not expressible.** MEASURED (probe): a
   `@native` decl naming no registry row is a *typecheck* error on both
   backends whether or not it is called — `'@native' task 'X' names no known
   builtin`, `src/velo/lang/typecheck.c:18496-18512` — and the C backend emits
   `row->cname` unconditionally with no NULL guard (`codegen.c:14513-14515`);
   a NULL `cname` would `strlen(NULL)` in `cx_text`
   (`src/velo/lang/codegen_cx.c:127-131`), i.e. **segfault the compiler rather
   than decline.** There is no "this row is VM-only" mechanism to reach for.

Fact 2 is the one that reshapes the plan. It does *not* kill a velo-written
REPL — it says the REPL is a **line handler, not a loop**: C reads one line and
hands it to a velo command as its `args`, exactly as the shell already does
(`docs/modules.md`, "the entry's arguments"). That is the whole of §1.4's
answer and it costs nothing new.

---

## 1. Census A — the debuggee/debugger topology

### 1.1 What the attach model supports today

`velo_lang_vm_run` arms the session before anything is queued
(`velo_lang_debug_arm(program, &t->header.base)`, `vm.c:6954`), queues
the **controller task ahead of the entry task** (`vm.c:7047`), runs the engine
(`vm.c:7049`), and disarms after it stops. The controller's `poll` hook is
called on every one of its dispatches, and the header states the property that
matters:

> "BOTH RUN ON THE DEBUGGEE'S OWN THREAD, which is what makes this safe without
> a lock" — `include/velo/lang/vmdebug.h:203-205`

and, in the "Not here, recorded for the next slice" list:

> "The session is unsynchronised process-global state, safe today only because
> a VM task never leaves the single-core engine `velo_lang_vm_run` boots"
> — `docs/debugger-core.md:894-897`

**So the poll hook is the ONLY place a debugger may touch the session while a
debuggee is live.** Everything below is a question of how a user's typed line
gets to that hook.

### 1.2 The shell is a fork, and the server has no terminal

On POSIX `--shell` **always** forks (`velo_shell_serve`,
`src/velo/main.c:1924`). The split, censused:

- The **server** runs every command, into an `open_memstream`, and ships the
  captured bytes back as one frame (`src/velo/shell/shell_server.c:67`,
  `:72-73`, `:81-85`). The **client** is a pure relay; it never dispatches.
- **Frames carry no type discriminator.** Request = the command line verbatim
  (`shell_client.c:100`); response = whatever bytes the command wrote
  (`shell_server.c:83`) or a `snprintf`'d `[id] …` job line (`:112`, `:161`).
  The client just `fwrite`s them (`shell_client.c:79-87`). There is no way for
  a client to tell a command response from an async job result from an event.
- **Client disconnect requests a process-global shutdown**
  (`shell_server.c:256-260`).
- The command line is capped at 255 usable bytes
  (`src/velo/shell/shell_internal.h:43`, refused at `shell.c:198-201`).

Consequence: **a debuggee running inside the shell server cannot prompt the
user**, because the user's terminal belongs to the client process and the wire
between them cannot express a prompt.

### 1.3 The four topologies, and what each would cost

**(T-A) `velo --debug prog.velo` — one process, the REPL driven from the poll
hook.** The CLI parses `--debug`, `run_lang_file` attaches a session whose
`poll` hook reads a line from the real stdin when
`velo_lang_debug_stopped()` and dispatches it; `velo_lang_vm_run` blocks as it
already does. This is **DEC-D0-ATTACH (a) exactly**, already implemented on the
core side — the controller, the arm ordering and the engine-idle fix
(`vmdebug.h:72-81`) were all built for it. New code: one
`include/velo/cli_options.spec` row (a `BOOL` row needs no consumer edits,
`cli_options.spec:14-31`), a poll hook, and the velo command it dispatches to.
Cost: **not reachable from `--shell`**, because §1.2.

**(T-B) The session persists across shell commands; the debuggee runs on a
second OS thread in the shell server; every debug operation is marshalled onto
that thread through the poll hook.** Each `dbg …` shell command runs to
completion synchronously (satisfying fact 2), posting a request into a one-slot
handshake and spinning on the reply — precisely the shape of
`velo_scheduler_request_report` (`src/velo/core/scheduler.c:926`) and for the
identical reason: the operation must happen where the data is coherent. Costs:
a thread (`src/velo/core/thread.h` exists), a handshake with a timeout and a
withdraw, and an answer for the debuggee's own `print` (the print stream is
per-thread — `include/velo/lang/print_stream.h:79` — so the debuggee's output
lands on the debuggee thread's stream and a `dbg` command must drain a buffer
rather than see it live). This is the only option that makes `dbg` a *real
shell command*, which is what DEC-50-DEBUG's "D2 lands IN the shell-in-velo
rewrite" asks for.

**(T-C) The debuggee is a child process; the REPL speaks a line protocol.**
Removes every threading and terminal question and is the shape D3 wants anyway.
Costs a wire protocol — which D0 explicitly fenced out of v1
(`docs/debugger-core.md:1272-1274`: "Any wire protocol. v1 is a C API plus velo
bindings; **D2 shapes the first protocol**") — plus a second `velo` process and
a second untyped-frame problem to solve.

**(T-D) Stop-the-world / out-of-engine controller.** Refused already by
`docs/debugger-core.md` §4.1 and §4.3: there is no engine-wide pause primitive,
and a controller outside the engine lets a pairless engine tear down under a
paused task.

**Recommendation: (T-A) for v1, (T-B) as the shell arm behind its own DEC.**
(T-A) is the only option that is *already built* on the core side, and it makes
the REPL's velo source and verb set identical to what (T-B) would later drive —
so (T-B) becomes "a second driver for the same command", not a rewrite. This is
DEC-D2-TOPOLOGY.

### 1.4 Where the velo half lives, given fact 2

**The velo REPL is a line handler.** Under (T-A):

```
poll hook (C, on the debuggee's thread)
  └─ stopped? read one line from stdin
       └─ velo_apps_module_command_run("dbg", "main", stdout, line)
            └─ modules/dbg/dbg.velo :: task main(args: str) -> int
                 └─ debug.break_set(...) / debug.resume(...) / debug.locals_*(...)
```

Everything on the right of the arrows already exists as a mechanism: the
argument line crosses by copy into the task's own allocation
(`modules/echo/echo.gen.c:90-106`), the output crosses through the per-thread
print stream (`module_command.c:118-120`), and the whole shape is what `echo`,
`version` and `ps` already are. **The command is a fresh task per line**, which
has one consequence worth stating before it is discovered: **a `dbg` invocation
keeps no state between lines.** Any REPL state — a selected frame, a last
`list` position — must live in the C session and be read back through a row.
That is an R7 setter/getter pair (`debug.set_frame(n)` / `debug.frame()`), not
a velo global.

Three things must be probed before slice 1 is written, in a throwaway copy, per
CLAUDE.md's "lift the fence first" rule:

- driving a module task with `velo_task_drive` from **inside** a task's own
  `run_fn` (the controller's) — legal by inspection (`velo_task_drive` touches
  no scheduler) but re-entrant into the task machinery, so measure it;
- the print stream install/restore **nesting** across that re-entry;
- LSan over a hundred REPL lines, since each line mints and destroys a full
  emitted task with its own arena and pools.

---

## 2. Census B — the velo binding, and the both-backends question

This is the headline DEC in the brief, and the census **settles it**: two of
the three candidate answers do not exist as mechanisms.

### 2.1 What was measured

| claim | verdict | evidence |
|---|---|---|
| a `@native` row can be VM-only (native arm declines) | **impossible** | codegen emits `row->cname` with no NULL guard, `codegen.c:14513-14515`; a NULL cname `strlen`s in `cx_text`, `codegen_cx.c:127-131` |
| an unbound `@native` row is a *decline* | **no — a hard error, both backends, even uncalled** | `typecheck.c:18496-18512`; MEASURED on a probe importing a module with a bogus uncalled row: both `--emit-c` and the VM run fail with `names no known builtin` |
| an **unused** `@native` row in an imported module costs a native consumer something | **no** | a body-less TASK_DECL is skipped before any per-task gate, `codegen.c:11323` + `decl_is_extern` at `:9696-9701`; MEASURED: a probe importing `debug` and calling nothing emits fine |
| an unused **bodied** velo helper that declines costs a native consumer | **yes — the whole program fails** | `program_is_native` is whole-program, `codegen.c:11241`; `--emit-c` hard-fails at `:22753-22766`. MEASURED on an uncalled `set_priority` helper |
| the corpora a new row could regress | `examples` 168/168, `apps-velo` 2/2 | MEASURED, `tools/count_native.sh` against the tree's `build/src/velo`. It globs **`<dir>/*.velo` only** (non-recursive) and skips files with no `task main(`, so neither `src/velo/lang/stdlib/` nor `modules/` is in that corpus |
| a stdlib module's rows reach a native binary | yes, via `modules/ps/ps.gen.c` | `modules/ps/ps.velo:53-57` imports all 13 rows; `ps.gen.c` is checked in, compiled into `velo` (`src/CMakeLists.txt:288-295`) and re-emitted/diffed by `tools/check_gen_fresh.sh` (ctest `echo_module_generated_fresh`) |

### 2.2 The three options, honestly

**(a) Rows on both backends, the native arm returning "not available".**
Coherent — a `cname` shim can return an error code — but it buys nothing: the
thing that is VM-only is the **debuggee**, not the debugger. A native `dbg`
asking a *VM* session a question has a perfectly good answer.

**(b) VM-only rows, fenced from native lowering.** **INCOHERENT — the
mechanism does not exist** (§2.1, rows 1 and 2). Even a separate stdlib module
does not help: the moment a native-lowered program calls a row, the emitter
emits `cname` or crashes; it never declines. This is the option D0's slice-2
deviation 1 was avoiding, and the census now says it was avoiding something
unbuildable rather than something merely awkward.

**(c) Ordinary `@native` rows over the process-global SESSION.** Both backends
call the identical C (`velo_debuglang_*` → `velo_lang_debug_*`), so they
**cannot disagree** — which is the existing posture of every row in the module
and is stated in its own header comment:

> "EVERY ROW BINDS TO velo/lang/debuglang.h, which is ALSO the C symbol the
> code generator emits a direct call to — so the VM and native backends run the
> same cursor and a disagreement between them is not expressible."
> — `src/velo/lang/stdlib/debug.velo:24-27`

**The fence D0 held was keyed on the wrong axis.** Slice 2's deviation 1 said a
`debug.break_set` row "would be the first in the `debug` stdlib module whose
ANSWER depends on the backend". It does not: it depends on the **session**,
which is process-global state, exactly like `tasks_request`'s latch. What
depends on the backend is whether a *debuggee* can be stopped at all — a
different question, already ruled by DEC-D0-BACKEND (a), and one no row asks.

**Recommendation: (c).** DEC-D2-BINDING records it, because reversing a fence
three shipped slices held is the maintainer's call, not an implementer's.

### 2.3 What the parity gate can and cannot pin — say it out loud

The `debug_cursor_answers_identically_on_both_backends` case
(`tests/lang_cases/codegen.velo:22263-22322`, registered
`tests/unit/test_lang_codegen.c:16063-16073`) runs the program on the VM
oracle, then emits, compiles and runs the C, and requires byte-identical
stdout. Because both arms call one C core, **a shared wrong answer is invisible
to it** — the `bits`/`velo.version()` lesson, already conceded in the case's own
docstring. The pin for a new row is therefore, per that precedent:

- the parity case, extended, for "it lowers and the two agree" (cheap, keep it);
- **an absolute expectation, once per backend**, against a session set up in C
  — `tests/unit/test_lang_debug.c` for the VM arm, and a scripted
  `velo --debug` system case for the native arm (the `dbg` module is
  native-compiled, so that case *is* the native pin).

"One object is not one test" (`docs/modules.md`, the `version` port).

### 2.4 Two shims the rows need, and why they are the safer spelling

- **`break_set` takes a `const velo_lang_program_t *`** (`vmdebug.h:277-279`),
  which a velo program has no way to name. The shim is
  `velo_debuglang_break_set(path, line)` over the session's **armed** program.
  That is strictly safer than exposing the pointer: `break_set` already refuses
  any program but the armed one (`docs/debugger-core.md:845-849`), so the shim
  makes the refusal unreachable instead of reportable.
- **The frame accessors take a `struct vm_state_s *`** (`vmdebug.h:513` ff.),
  likewise unnameable from velo. The shim resolves it from the *stopped* task:
  `velo_debuglang_frame_locals(frame)` over
  `velo_lang_debug_vm_state_of(<the stopped task's header>)`. This needs one
  thing the C surface lacks — see §3.2.

---

## 3. Census C — the REPL surface

### 3.1 The verb set, and what each already has

| verb | needs | status |
|---|---|---|
| `break <path>:<line>` / `b` | `velo_lang_debug_break_set` | exists (`vmdebug.h:277`) — needs the §2.4 shim |
| `delete` / `clear` | `break_clear_all`, `break_count` | exists (`vmdebug.h:307`, `:310`); refuses while stopped, so `delete` must say "resume first" |
| `continue` / `c` | `velo_lang_debug_resume` | exists (`vmdebug.h:343`) |
| `step` / `next` / `finish` | `velo_lang_debug_step(id, INTO/OVER/OUT)` | exists (`vmdebug.h:399`) |
| `where` (the current position) | `velo_lang_debug_stopped` → path/line/col/nframes/reason | exists (`vmdebug.h:191-198`, `:332`) |
| `locals` | `frame_locals` + name/defined/type + five scalar columns | exists (`vmdebug.h:513-599`) |
| `print <name>` | a name→slot scan over `locals`, then the scalar columns | **derivable in velo** — no C needed. Not expression evaluation, which D0 excludes |
| `tasks` (pick a debuggee) | the slice-1 `debug.tasks_*` cursor | exists, already shipped and already imported by `ps` |
| `target <id>` | `velo_lang_debug_targets_set` | exists (`vmdebug.h:324`) |
| `bt` / `frame <n>` | a frame's **own** position and name | **MISSING — §3.2** |
| `inspect <name>` (tensor stats) | array min/max/mean/nan_count | shipped in S4 — `velo_lang_array_stats` (§5) plus a latch and eight columns |
| `quit` | see DEC-D2-ABANDON-POLICY | the OPEN DEFECT sits here |

Two more the census says are needed and that nobody has written down:

- **"is the debuggee still alive?"** The poll hook must return `false` when the
  program has finished, or the controller keeps `has_tasks` true forever and
  `velo_engine_run` never returns (`vmdebug.h:216-220` states the obligation;
  nothing answers it). Today a hook can only infer it by sweeping
  `velo_debug_tasks_*` for the entry id. One accessor —
  `velo_lang_debug_debuggee_alive()` over the header the session already holds
  from `_arm` (`vmdebug.h:622-623`) — closes it. This is not optional: without
  it slice 1 cannot terminate.
- **REPL state across lines** (§1.4): the selected frame. `debug.set_frame(n)`
  / `debug.frame()`, an R7 pair.

### 3.2 Frames are anonymous, and a debugger without a backtrace is not one

D0 slice 4 recorded this deliberately:

> "**No frame position and no frame NAME.** A debugger can enumerate frame *k*'s
> locals but cannot ask which function or line frame *k* is at, so an outer
> frame is anonymous. Both are one accessor each over data the chunk already
> has (`velo_chunk_position`, and the function table's `name`), and both belong
> to a STACK TRACE — `stackTrace`/`scopes` in DAP terms — which is D3's
> surface" — `docs/debugger-core.md:1227-1233`

The argument for pulling them forward, stated as an argued deviation rather
than a preference:

- **A REPL *can* ship without them**, showing only the innermost stop position
  from the stop event. `where` works; `locals 0` works; `bt` does not, and
  `frame 2` is a number with nothing attached to it.
- **The cost is two functions over data that is already there.**
  `velo_chunk_position(chunk, pc)` (`src/velo/lang/compiler.c:5857`)
  binary-searches `at ≤ pc` and returns false rather than inventing a position;
  the frame's `chunk` and `pc` are both in `vm_frame_t`
  (`vm.c:155-164`). The name is the program function table's `name` matched by
  chunk pointer. No new debug info, no new lifetime rule (both borrow exactly
  what `velo_lang_debug_stop_t::path` already borrows).
- **It is not D3-specific.** `stackTrace` is the DAP *spelling*; `bt` is the
  REPL one. The datum is the same, and D0's own §6 lists "inspect a stopped
  task (frames, locals, values)" as the shared surface of all three consumers.

Recommendation: pull both forward. DEC-D2-FRAMES, because "which D-slice owns
this" is a scope call.

### 3.3 Where the session lives, and the forked-shell consequence

The session is a single process-global (`g_dbg` in `src/velo/lang/vmdebug.c`),
unsynchronised, with `velo_lang_debug_attach` replacing any previous one
(`vmdebug.h:226-237`). Under (T-A) that is exactly right: one process, one
debuggee, one session, all on one thread.

Under (T-B) the consequences are worth having in front of you before that DEC
is answered:

- The shell **server** holds the session; the client holds the terminal. A
  session is therefore per-server, i.e. per `--shell` invocation, and there is
  exactly one because there is exactly one connection (`shell_server.c:188-205`
  never re-accepts).
- Every touch of the session must be marshalled to the debuggee thread. Reads
  are not exempt: `velo_lang_debug_stopped` reads a struct the BREAK arm writes.
- Client disconnect requests a global shutdown (`shell_server.c:256-260`),
  which would tear down under a stopped task — i.e. §4.3's hazard arriving from
  a new direction, and the abandon defect (§6) with it.

---

## 4. Census D — blocking and liveness

### 4.1 What blocks where

- The **shell REPL task does not park on I/O.** It polls stdin with a 50 ms
  timeout *inside its slice* (`src/velo/shell/shell.c:284-296`,
  `VELO_SHELL_POLL_TIMEOUT_MS 50` at `:32`), reads with a blocking `fgets`
  (`shell.c:61`, `:303-308`), yields (`:388`, `:409`, `:431`), and declares
  `VELO_TASK_FLAG_BLOCKING_IO` (`:376-377`). There is no `VELO_TASK_IO_WAIT`
  anywhere in `shell.c`.
- The **shell server** does park properly — `VELO_TASK_IO_WAIT` on the listen
  and conn fds (`shell_server.c:197`, `:234`) — but yields instead whenever
  jobs are in flight (`:231-233`).
- A **velo command** may neither park nor (in practice) yield: `velo_task_drive`
  loops on YIELD, but an async `main` declares `VELO_TASK_FLAG_SUSPENDS` and
  the runtime flag guard `VELO_APPS_MODULE_PARKS` (`module_command.c`) refuses
  it on the command path.

So under (T-A) the debug prompt is read **in C, from the poll hook**, and the
choice is the shell REPL's own choice again: block, or poll-with-timeout.

### 4.2 The consequence nobody has written down

`docs/debugger-core.md` §4.2 promises that while one task is paused, everything
else keeps running — children keep running, futures keep resolving, senders
keep sending. **That promise is only true if the prompt does not block the
engine thread.** Under (T-A) the controller, the debuggee and every child the
debuggee spawned share one single-core engine (`vm.c:7049` runs it on the
calling thread), so a blocking `fgets` in the poll hook freezes all of them for
as long as the user is thinking.

That is not obviously wrong — a coherent whole-program snapshot is arguably
what a user wants, and it is what §4.1's "stop the world" was refused for
lacking. But it silently changes a documented promise, so it is
DEC-D2-PROMPT rather than an implementation detail:

- **poll-with-timeout** keeps §4.2 true and matches `shell.c:284-296` exactly;
  costs a busy core while the user thinks (which the shell REPL already spends).
- **blocking read** is simpler, spends nothing, and turns a one-task pause into
  a de facto engine pause. §4.2's table would need a row saying so.

### 4.3 What the report protocol and H3 already solved, and what they did not

- **The report protocol** (`scheduler.c:926`, serviced at the slice boundary,
  `:1211`) is the worked precedent for (T-B)'s handshake: a one-slot CAS with a
  timeout, a withdraw, an own-scheduler inline arm, a driverless fast-fail and
  a busy refusal. If (T-B) is chosen, that is the shape to copy, not to invent.
- **H3** (`codegen.c:21769-21800`) made an OOM inside a module command end the
  *command* rather than `_Exit` the server — a hosted unit is emitted fallible
  whether or not its source faults. A velo `dbg` command inherits this for free.
  What it does **not** buy is reporting: a module task latches its fault and
  still returns SUCCESS (`module_command.h:97-102`), so a `dbg` line that faults
  produces **truncated output and no diagnostic**. For a debugger that is worse
  than for `echo`, and the honest v1 answer is to keep `dbg`'s velo body free of
  fallible operations wherever possible and to let the C driver print a marker
  when the drive returns FAILURE (`module_command.c:121-133` already
  distinguishes the BLOCKED arm).
- **The engine-idle hazard** (`docs/debugger-core.md` §4.3) is closed by the
  controller and stays closed under (T-A). Under (T-B) it must be re-examined:
  the debuggee thread's engine is a separate pairless engine and the same
  argument applies to it unchanged, but the *shell's* engine now has a reason to
  stay alive that nothing counts.

---

## 5. Census E — tensor statistics

DEC-D0-VALUE (b) named `array_min/max/mean/nan_count` as D2's point
(`docs/debugger-core.md:1466-1471`), and slice 4 delivered the prerequisite: a
stopped local's **static type** is a borrowed `const velo_lang_type_t *`
(`vmdebug.h:557`), so a debugger can already see that a slot is `Array[F32]`
with a known dtype, rank and shape before asking anything about storage.

**What a stat costs, from the representation.** `struct velo_lang_array`
(`include/velo/lang/array.h:90-129`) is `{owner, data, block, count, dtype,
ndim, offset, shape[], strides[]}`, where `data` is **raw storage in dtype
format, never `velo_lang_value_t`**, strides are **in elements**, and a VIEW
borrows its base's `data` with a non-zero `offset` and permuted strides. So:

- the walk is a **strided odometer over `shape`/`strides`**, not a flat scan —
  a `transpose`d or `slice`d view would otherwise report the base's numbers;
- it is **one pass, no allocation, no park**, using the same dtype accessors
  `velo_lang_array_get` selects on `velo_dtype_class` (`array.h:157-172`);
- it is **O(count)** and unbounded in principle. A 1024×1024 `F32` is 1M
  elements — sub-millisecond — and it runs while the debuggee is stopped, so
  the only thing it delays is the user's own next prompt. No budget is needed;
  a `Ctrl-C` story is not this slice's.

**Who walks: `src/velo/lang/array.c`.** A `velo_lang_array_stats(a, &out)`
belongs with the type, not in `vmdebug.c` — it is an Array operation that a
future `Array.min()` method would call too, and putting it in the debugger
would be the "condition spelled twice" trap one release early.

**Engineering decided here, not a DEC:** report min/max/mean as `double` for
every dtype (exact for integer formats up to 2^53, and a mean is a float
anyway), `count` and `nan_count` as ints, and `nan_count` as 0 for every
integer-class dtype — because it is a statement about the *format*, and an
integer has no non-finite value. That mirrors D1's guard, which is keyed on the
dtype's class at exactly one site per backend.

The **ANSI histogram** `docs/ai-language-design.md:229-231` asks for is velo-side
work over a bucketing accessor, not a fifth C stat — which is the right split,
because the histogram is presentation and the buckets are data.

---

## 6. Scope fence — what is NOT this epic, and where each lives

| out of scope | home |
|---|---|
| DAP, JSON, any wire protocol | **D3** (`docs/ai-language-design.md:235-253`; velo has sockets, no JSON — that is D3's first cost) |
| debugging a `--emit-c` binary or a native shell command | **DEC-D0-BACKEND (c)**, `--emit-c --debug`, an epic (`docs/debugger-core.md:1300-1305`) |
| watchpoints on tensors / gradients | **T7**, once a tape exists (`docs/ai-language-design.md:253`) |
| conditional breakpoints, expression evaluation at a stop | still out; `print <name>` here is a **slot lookup**, not an evaluator (`docs/debugger-core.md:1271`) |
| a stop QUEUE (more than one task stopped) | v2; `targets_set` already takes a set so it stays open (`vmdebug.h:313-324`) |
| pausing a Domain/nursery subtree | **DEC-D0-SCOPE (c)**, v2 |
| a task NAME column | **DEC-D0-ENUM (c)** — a later per-id request through `velo_task_request_info` |
| porting `proc` to velo | `docs/modules.md`, "the natural next port"; needs two scheduler fields the cursor lacks |
| **the OPEN DEFECT: abandoning a stopped task inside `with Domain()`** | **DEC-D0-ABANDON**, RULED 2026-09-03: resume or kill, never abandon (`docs/debugger-core.md`, "DEC-D0-ABANDON") |

**D2 touches the OPEN DEFECT directly and cannot avoid it**, which is the one
scope line that needs more than a table row. A REPL's `quit`, and an EOF on
stdin, and (under T-B) a client disconnect, are all *exactly* "detach while a
task is stopped" — the reproducer. Measured behaviours from D0: as it stands
that path is a heap use-after-free under ASan when the stopped task is a
spawned child of a `with Domain()`, and force-clearing the slot trades it for a
67,360-byte leak. So D2's `quit` must not be a bare detach. The options are
DEC-D2-ABANDON-POLICY; the underlying ruling remains DEC-D0-ABANDON's and this
epic must not answer it unilaterally.

---

## 7. The slice ladder

Each slice is independently shippable and independently pinnable, in the proven
style: the mechanism and its first consumer land together, so nothing
unreachable is committed.

### S1 — `velo --debug`, the driver, and the smallest REPL that works — **SHIPPED**

As landed, with the deviations argued below:

- **CLI:** `include/velo/cli_options.spec` gained one `BOOL` row (`--debug`);
  `src/velo/main.c`'s `run_lang_file` attaches the REPL before
  `velo_lang_run_vm` and detaches after.
- **Driver:** `src/velo/apps/debug_repl.{c,h}` —
  `velo_apps_debug_repl_attach(in, out)` / `_detach` / `_quit_requested`, an
  `arm` hook (the pre-run prompt) and a `poll` hook (the stop prompt,
  poll-with-timeout), dispatching each line through
  `velo_apps_module_command_run("dbg", "main", out, line)`.
- **C surface:** `velo_lang_debug_debuggee_alive`, `velo_lang_debug_break_at`
  and `velo_lang_debug_stopped_vm` (the two §2.4 shims), plus
  `velo_lang_debug_quit_check` / `velo_lang_debug_kill_debuggee`.
- **`debug` rows:** twenty-six, in `src/velo/lang/stdlib/debug.velo` over
  `velo/lang/debuglang.{h,c}` and `native.c`.
- **`modules/dbg/dbg.velo` + the checked-in `dbg.gen.c`**, compiled into
  `velo_apps`; the freshness gate picked it up by scan with no edit.
- **Pins:** five BYTE-EXACT `velo --debug` transcripts in
  `tests/system/run_tests.py` (the native arm — one of them renders a local of
  every shape the REPL can print, because the payoff transcript alone leaves
  most of `dbg.velo`'s rendering unexecuted), five cases in
  `tests/unit/test_lang_debug.c` plus a `quit_check` verdict recorded on two
  existing stops (the VM arm), a new `locals_with_a_long_string` fixture in
  `tests/lang_cases/debug.velo`, and
  `debug_repl_rows_answer_identically_on_both_backends` in
  `tests/lang_cases/codegen/`.

**Where it deviates from the sketch above, and why.**

1. **THE PRE-RUN PROMPT IS THE `arm` HOOK, NOT THE FIRST POLL — measured, and
   the first spelling got it wrong.** §7 put the whole REPL in `poll`. A poll
   that returns true only YIELDS the controller, and the ready band is FIFO, so
   the entry task's first dispatch follows immediately: a prompt printed from
   the first poll reads one line while the debuggee runs to completion beside
   it. Measured on a five-command script — only the first command was
   dispatched into a live session, and the program ran undebugged. `arm` runs
   before any task is queued, which is the only point that can hold the program.
   It also makes a BLOCKING read correct at that one prompt: DEC-D2-PROMPT (a)'s
   concern is a blocking read freezing the debuggee's engine, and there is no
   engine yet. The stop prompt, in `poll`, polls with a 50 ms timeout as (a)
   requires.
2. **NO `-b path:line` FLAG.** §7's driver bullet posited one for the arm hook
   to consume, which its own CLI bullet ("one `BOOL` row") did not provide. The
   pre-run prompt is strictly better: it is interactive, it needs no second row,
   and it is what makes a scripted session express its own breakpoints.
3. **`break_set` TAKES ONE `str`, NOT `(path, line)` — a registry constraint,
   measured.** `velo_lang_native_t` carries ONE `arg_kind` for the whole row and
   the checker applies it to every parameter (`typecheck.c`), so a mixed
   `(str, int)` signature is not expressible. The row takes the verb's own
   spelling and one C parser serves both backends.
4. **NO ROW RETURNS A `str`; names, module paths and string values are read a
   BYTE AT A TIME.** A `@native` row's C function receives only the user
   arguments — `codegen.c` routes a native call through the extern convention,
   so no `velo__arena` — which leaves a str-returning row able to hand back only
   storage it owns: a static, or a per-thread buffer the next call clobbers. The
   VM's arm returns an immutable pooled copy, so the two backends would ALIAS
   DIFFERENTLY (`a = name(0); b = name(1);` leaves `a == b` natively and
   distinct on the VM) — the backend-divergence class this project pays most
   for. `chr(n)` is the byte pair of `ord` (a one-byte string from 0..255), so
   velo assembles the bytes exactly and identically on both backends.
   **Follow-up, named rather than worked around:** thread `velo__arena` into a
   `str`-returning `@native` call the way `codegen.c` already does for a
   str-returning `@extern` WRAPPER. S3's frame NAMES want it.
5. **`quit` IS SPLIT INTO A POLICY AND AN ACT** (`velo_lang_debug_quit_check` /
   `_kill_debuggee`), because they want different moments. `velo_task_signal`
   routes through the CALLER's own scheduler id, and the pre-run prompt runs
   before any scheduler is attached — a kill issued from a `dbg` line there
   fails silently and the program runs anyway. So the verb decides and latches;
   the driver kills from its poll hook, which is an ordinary task dispatch.
6. **THE REFUSAL IS CONSERVATIVE:** any stopped task that is not the ENTRY task,
   not only one inside a `with Domain()`. The session cannot see a nursery
   scope, the superset costs a user nothing reachable in v1 (nothing but the
   entry task is a stop target until `targets_set` gets a verb in S5), and
   refusing too much is the safe direction for a defect whose other arm corrupts
   the heap.
7. **A HOST MUST BE TOLD THE PROGRAM WAS KILLED.** `velo_lang_vm_run`'s
   abandoned-run guard cannot see a `quit`: a killed task unwinds properly and
   clears its own stop, which is exactly NOT abandonment — so the run returned
   SUCCESS with the task's zero-initialised result and `velo` printed `0` for a
   program that never reached its `return` (§9's own failure, arriving by a new
   route). `velo_apps_debug_repl_quit_requested` is what `run_lang_file` reads
   to print a stderr note and exit nonzero instead.
8. **NO `set_frame`/`frame` PAIR.** §7 listed it, but the verb that would set it
   (`frame <n>`) is S3's, so the pair would have been an unused row. `locals`
   takes an OPTIONAL frame index instead, which needs no session state and
   exercises the accessors' `frame` parameter.
9. **`unpausable_hits` IS SURFACED BY `where`**, not by a verb of its own — it
   is the only thing that tells "your breakpoint was reached somewhere nothing
   can stop" from "your line never ran", and a user asks that question at a
   stop.
10. **THE DRIVER TYPES `where` AT A NEW STOP.** The announcement is a dispatched
    LINE rather than a formatter in C, so every byte of presentation stays in
    `modules/dbg/dbg.velo` — including for S6, whose whole argument is that the
    velo source does not change.
11. **The generated program's link needed libffi.** The `debug` module's rows
    now read the VM debug session, which pulls `src/velo/lang/vm.c` — and with
    it `extern_ffi.c` — into any program that calls one, where before this the
    module's rows reached only `velo/debug.c`. The archives are handed to those
    links by PATH, so `velo_lang`'s own system dependencies do not travel with
    them: `tests/unit/CMakeLists.txt` now repeats `${FFI_LIBRARY}`, and
    `tools/parity.sh` / `parity-asan.sh` probe for `-lffi` the way they already
    probe a program's own `@extern` libraries. This is distinct from
    `--link-libs`, which answers about the PROGRAM's bindings.

12. **A BREAKPOINT ONLY A SPAWNED TASK REACHES IS SILENT, and slice 1 is what
    first puts that in front of a user.** The default stop target is the ENTRY
    task alone, and `velo_lang_debug_should_stop`'s target filter returns
    without bumping `unpausable_hits` — deliberately, since that counter answers
    "reached somewhere nothing can stop", which is a different question. So
    `break <line in a spawned task>` reports `breakpoint at line N (1 set)`, the
    program runs to its end, and nothing says why. The docs now say so
    (`docs/lang/README.md`'s `--debug` section) rather than the counter being
    widened: `targets_set` gets its verb in S5, which is where the honest fix
    is — until then there is nothing a user could do with the information.
    Noted here because the second half is the same shape: the tally that IS
    kept is read only by `where`, so a program that never stops never shows it.

Recorded, not fixed: `probe_arm` in `tests/unit/test_lang_debug.c` widens the
target set to ids `1..16`, which is only correct while the registry's rotating
cursor is still low — by the thirtieth case in that file the live ids are past
it. A D2 case placed at the end of the file hit this and was moved onto the
existing spawned-child stop instead of guessing.

#### The original slice text

The payoff slice, and deliberately the first: it forces exactly the binding
rows its five verbs need and no more.

- **CLI:** one `include/velo/cli_options.spec` `BOOL` row (`--debug`), free
  today — no consumer edits, env var and precedence come with the row
  (`cli_options.spec:14-31`).
- **Driver (C, in `src/velo/` or `src/velo/apps/`):** attach a session whose
  `arm` hook sets any `-b path:line` breakpoints and whose `poll` hook, when
  `velo_lang_debug_stopped()`, reads one line and calls
  `velo_apps_module_command_run("dbg", "main", stdout, line)`.
- **C surface additions:** `velo_lang_debug_debuggee_alive()` (§3.1 — without
  it the run never terminates) and the two §2.4 shims.
- **`debug` rows:** `attached`, `break_set`, `break_clear_all`, `break_count`,
  `stopped`, the stop columns (`stop_task_id/path/line/col/nframes/reason`),
  `resume`, `unpausable_hits`, `frame_locals`, `local_name`, `local_defined`,
  `local_kind`, `local_int/float/bool/str`, and the `set_frame`/`frame` pair.
- **`modules/dbg/dbg.velo` + `dbg.gen.c`** (checked in; the freshness gate
  scans `modules/` and needs no edit — `tools/check_gen_fresh.sh:36-44`,
  `tests/system/system_generated.cmake`). Verbs: `break`, `continue`, `where`,
  `locals`, `print <name>`, `quit`, `help`.
- **Pin:** a system-runner case feeding a scripted session on stdin
  (`stdin_text` is already the case shape — `tests/system/run_tests.py:2396`)
  against a fixture program, diffed byte-exactly. Plus the extended parity case
  and the VM-arm unit case (§2.3). **Definition of done is bytes**, as `ps`'s
  was.
- **Constraint to respect:** `dbg.velo` must lower natively — its `.gen.c` is
  compiled into the binary and re-emitted by the gate — so every construct it
  uses is native-gate-clean, and a bodied helper that declines fails the build
  (§2.1, row 4).

### S2 — step / next / finish — **SHIPPED**

As landed, with the deviations argued below:

- **`debug` rows:** three, `repl_step_into` / `repl_step_over` /
  `repl_step_out`, in `src/velo/lang/stdlib/debug.velo` over
  `velo/lang/debuglang.{h,c}` and `native.c` — bringing the REPL surface to
  twenty-nine rows.
- **Verbs:** `step` (`s`), `next` (`n`), `finish` (`fin`) in
  `modules/dbg/dbg.velo`, sharing one `do_step` renderer, plus three rows in
  `help`; `modules/dbg/dbg.gen.c` regenerated.
- **Pins:** two new byte-exact `velo --debug` transcripts
  (`debug_repl_step_verbs_walk_the_program`,
  `debug_repl_a_breakpoint_outranks_a_coincident_step`) over a third inline
  fixture, `DEBUG_REPL_STEPS`; two cases in `tests/unit/test_lang_debug.c`
  (`..._step_rows_drive_the_three_kinds`,
  `..._finish_at_the_entry_depth_runs_to_completion`) over the existing
  `step_over_a_call` fixture, plus the three rows added to the
  no-session totality case; and the three rows added to
  `debug_repl_rows_answer_identically_on_both_backends`.

**Where it deviates from the sketch above, and why.**

1. **NO NEW STOP RENDERING WAS NEEDED — S1 already surfaced the `reason`
   column.** The brief allowed for adding it here; the census found `do_where`
   printing `breakpoint` / `step` since slice 1, and the driver typing `where`
   at every new stop. So a step-stop and a breakpoint-stop are already
   distinguishable at the prompt, and the work was to PIN that they stay so —
   which the coincident-stop transcript does, in both directions (a step that
   lands on a breakpoint, and a breakpoint that interrupts a `next`).
2. **THREE ROWS, NOT ONE TAKING A KIND.** A kind argument would fork
   `velo_lang_debug_step_kind_t`'s three numbers into velo as constants a
   reader has to look up — the same fork `dbg.velo`'s value renderer refuses
   for `velo_lang_value_kind_t`, and the one the module's own comment argues
   against. The three share one C core (`repl_step` in `debuglang.c`), so they
   cannot drift; only the enumerator differs. It also keeps the registry row
   shape uniform: every one is a nullary `VELO_NAT_RET_INT`, like
   `repl_continue` and `repl_quit`.
3. **AN ACCEPTED STEP LATCHES `REPL_CONTINUE`, AND A REFUSED ONE LATCHES
   NOTHING.** No fourth request kind: the enum names what the DRIVER must do,
   and a step is a resume with a landing condition, so "leave the prompt and
   let the debuggee run" is the same act. The refusal half is the load-bearing
   one — at the PRE-RUN prompt nothing is stopped, and a step that latched
   anyway would start the program on a command that did nothing. Pinned from
   both sides: the transcript's three `not stopped` replies with the prompt
   still up, and the unit case's `arm_step_rc == 1` with the take reading
   `NONE`.
4. **THE STEP CORE IS ASKED, NOT RE-ASKED.** `repl_step` reads the stop event
   for its task id and hands a zeroed one straight to
   `velo_lang_debug_step`, which tests the session and then the stop in that
   order. Testing either again in `debuglang.c` would be the two-copies-of-one
   condition trap; the four result codes map 1:1 onto 0/1/2/3 instead.
5. **THE RESULT CODES ARE AN ENUM FORK, and a deliberate one.** `repl_quit`
   already returns 0/1/2 with the row's comment naming each, and
   `break_set` already returns -1..-6; a step's four outcomes join that
   convention rather than inventing a second. `_NOT_STOPPED` and `_NO_MEMORY`
   are rendered by name (`step: not stopped`, `step: could not arm the step
   sites (out of memory)`) rather than swallowed — the point of the core
   having named them.
6. **A STEP THAT ENDS THE PROGRAM NEEDED NO DRIVER CHANGE, which is worth
   stating because it was the slice's stated risk.** `finish` at the entry
   depth is ACCEPTED and then never lands, so the debuggee runs to completion
   — and `repl_poll`'s existing `!velo_lang_debug_debuggee_alive()` arm
   retires the controller exactly as it does after a `continue`. Measured on
   the transcript (exit 0, the program's own output, no prompt afterwards) and
   pinned at the row level by the unit case, which asserts the run ended
   through `retired_on_dead_debuggee` rather than through the controller's
   self-bound.
7. **THE UNIT ARM PINS THE BINDING, NOT THE SEMANTICS.** D0 slice 3 already
   owns which statement each kind lands on, driving `velo_lang_debug_step`
   directly. The new cases drive the ROWS, which is the thing parity cannot
   see and D0 cannot either: a `repl_step_over` wired to `INTO` passes every
   D0 case. **Which half of the binding, stated exactly** (review): the
   transcripts run `dbg.gen.c`, which calls each row's `cname` directly, so
   they pin the CODEGEN side; the unit case calls the C functions themselves.
   A crossed **VM `fn`** in the registry row is therefore unpinned — the
   parity case's VM run has no session, so all three rows answer 2 either way.
   That is the same limit the other twenty-six REPL rows carry and
   `tests/lang_cases/codegen/` already states it; recorded here so "the
   transcript pins the binding" is not read as covering both arms.
8. **`fin`, NOT `f`.** DEC-D2-VERBS (a) names the alias set `b c s n fin bt p
   i q`, which gdb accepts — `fin` as a unique-prefix abbreviation of `finish`
   rather than as a declared alias, and `f` is gdb's `frame`, which S3 wants. The help
   table's alias column is right-aligned rather than left-aligned so the
   three-letter alias does not push the row past 62 columns.
9. **A THIRD SYSTEM FIXTURE rather than stepping through one of S1's.**
   `DEBUG_REPL_FIXTURE` is one frame deep (no `into` to do) and
   `DEBUG_REPL_SHAPES` carries a sixty-turn loop (stepping it is noise). A
   helper called TWICE is the smallest program in which all three kinds differ
   observably AND in which `finish` demonstrably lands on the *second* call —
   the return boundary — rather than back where it started. Its five
   interesting lines are located by TEXT, like S1's markers, so an edit to the
   program is not a five-place edit to the expectation.
10. **A STEP WALK PINS NOTHING UNLESS EVERY RUNG DISCRIMINATES — and the first
    version of this slice's pins did not.** MEASURED, in a scratch copy:
    crossing `velo_debuglang_repl_step_over` to `VELO_LANG_DEBUG_STEP_INTO`
    left the WHOLE suite green. The reason is a property of the position table
    rather than of the test: at a statement with **no call in it** all three
    kinds land in the same place — the next row, one depth or shallower — so
    a step issued there is evidence about nothing. Both the original walk and
    the original transcript contained such rungs.
    The fix is structural, not a stronger assertion: **every step is now
    issued at a site where the three kinds land in three different places.**
    The system fixture's two calls make that one ladder (`next` at the first
    call reaches the second; `step` at the second enters `add`; `finish`
    inside `add` reaches `print`); `step_over_a_call` has only ONE call, so
    the unit case is TWO WALKS from that one breakpoint — INTO-then-OUT, and
    a single OVER — which is what it takes to separate three kinds there.
    Teeth re-proven afterwards on four neuters, each caught: the crossed C
    row (unit + transcript), an unconditional latch in `repl_step` (unit +
    transcript), a crossed VERB in `dbg.velo` with `dbg.gen.c` regenerated
    (transcript), and `do_step` swallowing every refusal (transcript). The
    generalisable form, worth carrying to S3 and S5: **a debugger pin must
    place its command where the alternatives would answer differently**, and
    the cheapest way to find out that it does not is to cross the wire.

#### The original slice text

`velo_lang_debug_step` already exists with all three kinds; this is three
`debug` rows, three verbs, and a scripted pin per kind. Includes the honest
edges D0 measured: a `return` lands in the caller, an `OUT` at entry depth
never lands, an `if`/`else` visits its line twice.

### S3 — frames: `bt` and `frame <n>` — **SHIPPED**

As landed, with the deviations argued below:

- **The root fix S1 named:** a `str`-RETURNING `@native` row's C function now
  takes `velo__arena` first. `codegen.c`'s call emitter pushes it for exactly
  the `VELO_NAT_RET_STR` rows — the same thing it already did for a
  str-returning `@extern` WRAPPER — so such a row MINTS its answer instead of
  aliasing storage it owns, and the aliasing divergence S1 measured is gone
  rather than routed around.
- **C accessors:** `velo_lang_debug_frame_name` and
  `velo_lang_debug_frame_position` in `include/velo/lang/vmdebug.h` /
  `src/velo/lang/vm.c` — DEC-D2-FRAMES (a), over the program function table and
  `velo_chunk_position`. No new debug info, no new lifetime rule.
- **`debug` rows:** six, bringing the REPL surface to **thirty-five** —
  `frame_name` and `frame_path` (the module's first `str` RETURNS, two C
  symbols each), `frame_line`, `frame_col`, and the R7 pair
  `set_frame` / `frame` §1.4 predicted.
- **Verbs:** `backtrace` (`bt`) and `frame` (`f`) in `modules/dbg/dbg.velo`,
  over two new shared renderers (`position_text`, `frame_row`); `locals` and
  `print` now default to the SELECTED frame; `dbg.gen.c` regenerated.
- **Pins:** two new byte-exact transcripts
  (`debug_repl_bt_names_every_frame`,
  `debug_repl_a_resume_reselects_the_innermost_frame`) over a fourth inline
  fixture, `DEBUG_REPL_FRAMES`; one case in `tests/unit/test_lang_debug.c`
  (`..._frame_rows_name_and_place_every_frame`, a new `D2_MODE_FRAMES` probe)
  over a new `three_frames_with_a_tail_after_each_call` fixture in
  `tests/lang_cases/debug.velo`, plus the six rows added to the no-session
  totality case; and the six rows added to
  `debug_repl_rows_answer_identically_on_both_backends`.

**Where it deviates from the sketch above, and why.**

1. **THE ROOT FIX WAS CENSUSED FIRST AND IT LANDED, because it is contained to
   the native-call seam.** S1 deviation 4 named it and S1's own header called it
   "follow-up work, not a workaround to keep growing". What the census found:
   the emitter's arm is ONE condition (`codegen.c`'s
   `(!is_extern_call && native_uses_arena(cg)) || extern_wrap_arena`, plus a
   `native_ret_str` disjunct), the VM side needs NOTHING (a str-returning row's
   `fn` already mints in `ctx->strings` — `nat_velo_version` has since the shell
   rewrite), and the only other site that emits a native `cname` call is the
   `#include` scan. **No existing row's adapter signature moves**; one existing
   SYMBOL's does, and that is the whole cost — see deviation 2.
2. **THE CONVENTION IS UNIFORM, WHICH COST `velo_velolang_version` AN IGNORED
   ARGUMENT.** The emitter keys on `ret_kind == VELO_NAT_RET_STR` rather than on
   a per-row opt-in column, so `velo.version()`'s shim — the tree's one
   pre-existing str row, whose answer is a compile-time constant in `.rodata`
   with nothing to allocate — now takes `velo_arena_t *` and ignores it, and
   `modules/version/version.gen.c` was regenerated. The alternative was a
   `bool cname_takes_arena` column, i.e. a SECOND AXIS beside the return kind
   for one fact; this project has paid for that shape repeatedly. Both spellings
   fail loudly if the emitter and a prototype disagree (the generated C does not
   compile), so the tie-break is that one rule has nothing to drift.
3. **THE STR ROWS DEEP-COPY rather than alias, though aliasing would have been
   safe.** A function name is a slice of the source and a position row's path is
   borrowed with the chunk, so both outlive the run — and no emitted-runtime
   helper reads a `velo_cgstr` as a NUL-terminated C string (checked: `cgobj.h`,
   `cgfile.h` and `cgsock.h` all go through `velo__len`, and `cgfile.h`'s
   `open()` copies into its own buffer). Copying is still what was written,
   because it gives the native answer the SAME ownership story as the VM's
   pooled copy instead of two that happen to agree, and `velo_cgstr_dup` already
   carries the NUL and the arena-OOM latch. The cost is a memcpy of a name per
   backtrace row.
4. **`stop_path` STAYS A BYTE PAIR, and it is named rather than hidden.** It
   could be a `str` row now. It is not converted because its two rows are pinned
   in two suites and the change would be churn with no observable difference —
   the slice's fence is frames. The byte pairs that are NOT legacy are
   `local_name_*` and `local_str_*`: a string local is CAPPED for display and
   reported with its TRUE length, which a single `str` return cannot express.
5. **`frame <n>` IS STATEFUL, which §7's one-line sketch did not say and §1.4
   did.** The setter/getter pair was §1.4's own prediction ("a selected frame …
   must live in the C session and be read back through a row … an R7
   setter/getter pair, not a velo global") and S1 deviation 8 deferred it
   precisely until the verb existed. So `locals` and `print` default to the
   selection; an EXPLICIT `locals <n>` answers about that frame and leaves the
   selection alone, which is gdb's split between `frame` and `info locals <n>`.
6. **THE SELECTION IS CLEARED WHERE THE CONTINUE LATCH IS SET, not by the
   driver.** Every way out of a stop is a row in `debuglang.c` —
   `repl_continue` and the three step rows — so both live in one helper
   (`repl_latch_continue`) and the S6 shell arm, which is a second DRIVER,
   cannot forget the reset. Keying the reset on the stop's identity instead was
   rejected: two stops at the same site in a loop are indistinguishable through
   `velo_lang_debug_stop_t`, so that spelling would silently keep a stale
   selection exactly where a user is most likely to have one.
7. **THE NUMBERING IS NOT gdb's, and `bt`'s ORDER follows the numbering rather
   than the other way round.** D0 fixed frame 0 as the ENTRY BODY and `locals 0`
   has meant that since slice 1, so renaming for `bt` alone would give one
   debugger two numberings. `bt` therefore prints outermost first — most recent
   call LAST, a Python traceback's order — and `frame_row` marks the selected
   frame with `*`, which is what makes an unfamiliar numbering readable at a
   glance.
8. **AN OUTER FRAME IS LOOKED UP AT `pc - 1`, AND THAT ADJUSTMENT IS MEASURED
   INERT — recorded, not claimed as coverage.** A frame's saved `pc` is where it
   RESUMES: the stopping instruction itself for the innermost frame (the BREAK
   arm writes it back before returning PAUSE — so a `bt`'s innermost row and
   `where` agree BY CONSTRUCTION), but the instruction AFTER the CALL for every
   outer one. Stepping back to the CALL is the structurally right lookup and is
   what the VM's fault reporter already does.
   **It changes no answer today**, and the teeth check is what said so: deleting
   the adjustment left the unit case AND both transcripts green. The cause is a
   property of the emitter — positions are stamped PER STATEMENT (`compile_stmt`
   is the one site, saving and restoring around the statement) and no statement
   form ends with its CALL: an assignment emits the STORE after it, a bare call
   the POP, a `return` the RETURN, all inheriting the same position. So the
   resume point shares the CALL's row. Probed over nine caller shapes
   (assignment, bare call, tail call, an `if` body, a `for` body, a `while`
   body, a multi-line statement, a None-returning callee, a two-call
   expression) in a build with the adjustment and one without: byte-identical.
   KEPT rather than removed, for the reason D0 slice 4 keeps `cc_resolve_tvar`:
   it is the correct lookup, a statement form that did end with a CALL would
   report its caller a line on, and the alternative is a second spelling of what
   the fault path does. Every comment that claimed it was observable now says
   this instead. The fixtures still give each caller a TAIL — not because it
   pins the adjustment (it does not) but because it makes "at its call" and "one
   statement on" different LINES, so a caller's position is readable at all.
9. **A PARAMETER NAMED `frame` SHADOWS THE ROW, AND THE GATE — NOT THE CHECKER —
   IS WHAT SAYS SO.** Importing `frame` made four of `dbg.velo`'s existing
   helpers (`local_name`, `local_str_text`, `local_text`, `show_local`) declare
   a parameter with that name; the checker accepted it and `--emit-module` then
   failed with `decline: local_name@127: this statement does not lower
   natively`. Renamed to `fr`, with the reason recorded at the first one.
   **This wants a gitea issue of its own, and slice 3 is what makes it
   likely**: it is a BACKEND ACCEPTANCE DIVERGENCE — the VM runs such a program
   and only `--emit-c` refuses — in the safe direction, but with a diagnostic a
   long way from the cause, and exporting a row as commonly spelled as `frame`
   puts it in reach of any importer. Reproduced independently in review
   (`decline: pick@9: this statement does not lower natively`).
10. **A `bt` PIN NEEDS FRAMES THAT DIFFER IN BOTH NAME AND LINE** — S2 deviation
    10's rule, applied to a READER rather than to a verb. Over a stack sharing
    either, a row that read the wrong frame, or the name and position accessors
    crossed, answers correctly by accident. Both fixtures are therefore three
    frames of three names at three lines. Teeth checked on NINE neuters, each
    hand-planted in a scratch copy: a frame NAME that reads the innermost frame
    (unit + both transcripts), the same for the POSITION (unit + both), a
    `set_frame` that latches nothing (unit + both), a resume that does not clear
    the selection (unit + one), the arena disjunct removed from the emitter
    (`codegen_parity` exit 4 — the generated C does not compile — and the
    generated-unit freshness gate), a `frame_name`/`frame_path` ROW cross (the
    freshness gate), and — the one that matters most, since it is the slice's
    headline fix — **`cgstr_copy` replaced by a per-thread static buffer, i.e.
    the aliasing the arena exists to prevent**: caught by both new transcripts,
    where a `bt` row reads a name and a path into ONE line and the second call
    clobbers the first (review, independently planted). Two came back **without
    teeth** and are recorded above rather than papered over: the `pc - 1`
    adjustment (deviation 8) and a registry row's VM `fn` crossed ALONE
    (deviation 12).
11. **THE UNIT ARM PINS BOTH C SYMBOLS OF A STR ROW.** The transcripts exercise
    the `velo_cgstr` arm (they run `dbg.gen.c`) and the VM case the bytes arm,
    which leaves "the two hand back the same object" unpinned in the middle —
    the very thing two symbols per row exist to guarantee. So the unit case
    calls `velo_debuglang_frame_name(&arena, 0)` with an arena of its OWN (the
    caller's storage by contract) and compares it byte for byte with the bytes
    form.
12. **A REGISTRY ROW's VM `fn` CROSSED ALONE IS STILL UNPINNED, and now
    measured.** S2 deviation 7 states the limit; slice 3 put a number on it.
    Crossing `frame_name`'s and `frame_path`'s WHOLE rows (fn and cname) is
    caught — by `echo_module_generated_fresh`, because re-emitting
    `modules/dbg/dbg.gen.c` then names a different C symbol than the checked-in
    unit does. Crossing only the `fn` is caught by NOTHING: the transcripts run
    the checked-in `dbg.gen.c`, which calls each cname directly; the unit case
    calls the C symbols itself; and the parity case has no session, where
    `frame_name` and `frame_path` both answer `""`. Closing it needs the VM case
    to drive the row THROUGH the registry (`velo_lang_native_find_in_module` +
    the row's `fn`, with a string pool in the ctx for the `str` rows) — worth
    doing for all thirty-five rows at once, which is why it is named here rather
    than done for six of them inside a frames slice.

#### The original slice text

Two C accessors (`frame_position`, `frame_name`) over `velo_chunk_position`
(`compiler.c:5857`) and the function table, two rows, two verbs.

### S4 — tensor statistics: `inspect <name>` — **SHIPPED**

As landed, with the deviations argued below:

- **The walk:** `velo_lang_array_stats(a, &out)` in `src/velo/lang/array.c`
  (§5's own placement), over `velo_tensor_lin` — the ONE index rule every
  kernel and the emitted C already share. One strided pass, no allocation, no
  park, O(count).
- **C accessor:** `velo_lang_debug_local_array_stats` in
  `include/velo/lang/vmdebug.h` / `src/velo/lang/vm.c` — the ONE compound a
  debugger may look inside, and a reduction rather than an exception to that
  header's rule: what crosses is a value struct the caller owns, so no pointer
  into the paused task's pools is handed out.
- **`debug` rows:** nine, bringing the REPL surface to **forty-four** — the
  request `array_request(frame, index)` plus `array_count`, `array_nan_count`,
  `array_min`, `array_max`, `array_mean`, `array_ndim`, `array_dim(axis)` and
  `array_dtype` (the module's third `str` return, two C symbols). The request
  is `array_request` and not `array_stats` because it is the one row with a
  SIDE EFFECT, which is exactly what `tasks_request(sid)` already is in this
  module (review); the C reduction keeps `_stats`, since it computes them and
  holds no latch. `docs/lang/naming.md` carries the family's record, as it does
  for every prior D2 slice.
- **Verb:** `inspect` (`i`) in `modules/dbg/dbg.velo`, over two new renderers
  (`shape_text`, `show_array`), resolving its name in the SELECTED frame
  exactly as `print` does; `dbg.gen.c` regenerated.
- **Pins:** two new byte-exact transcripts
  (`debug_repl_inspect_reduces_an_array_and_its_views`,
  `debug_repl_inspect_refusals`) over a fifth inline fixture,
  `DEBUG_REPL_TENSOR`, plus an `inspect` row added to the pre-run refusals
  transcript and to the help table; one case in `tests/unit/test_lang_debug.c`
  (`..._array_rows_reduce_a_block_and_its_views`, a new `D2_MODE_ARRAY` probe)
  over a new `arrays_and_views_at_a_stop` fixture in
  `tests/lang_cases/debug.velo`, plus the nine rows added to the no-session
  totality case; and the nine rows added to
  `debug_repl_rows_answer_identically_on_both_backends`.

**Where it deviates from the sketch above, and why.**

1. **THE TRANSPOSED-VIEW PIN THIS SECTION NAMED HAS NO TEETH — MEASURED, and it
   is the slice's headline finding.** §7 S4 said to pin "a base array and a
   transposed view (the stride term is the thing a flat scan gets wrong)". A
   transpose visits exactly the same element SET as its base, only in another
   order, and `count`, `min`, `max` and `nan_count` do not depend on order at
   all — `mean` does only in the last bits, and not for exactly-representable
   values. Planted in a scratch copy: with the odometer replaced by a flat
   `off + k` scan, the base AND the transpose both still report
   `count 9 min 1 max 9 mean 5`, byte for byte correct. **The transposed pin
   passes a flat scan.**
   The discriminating view is a **slice OF the transpose** — a COLUMN, whose
   elements are a stride apart and are neither the block's first *n* elements
   nor a run starting at the view's own offset. The fixture's `col` is
   `{3, 6, 9}`; the same neuter reports it as `{3, 4, 5}` (`max 5 mean 4`
   instead of `max 9 mean 6`). Both fixtures carry the base, the transpose AND
   the column, because "a view and its base agree" is worth pinning too — it
   just is not what makes the odometer assertable. This is S2 deviation 10's
   rule applied to a READER rather than to a verb, and it was found the same
   way: by crossing the wire and watching nothing happen.
2. **NINE ROWS, AND A LATCH — the one stateful family in the REPL surface.** A
   velo native has no receiver and cannot return a struct, so nine answers
   about one object are nine calls; nine independent walks would be nine
   chances for a `min` and a `max` to describe different objects, and O(9n) on
   a block with no bound. `array_request` walks once and the columns read what it
   left, which is this module's own idiom (the slice-1 task cursor, and
   `docs/modules.md`'s prediction for a velo `ps`). It is deliberately the
   OPPOSITE choice from `local_str_byte`, which re-copies per byte rather than
   latching precisely so there is nothing to invalidate — the difference is
   cost, and a string local is capped at 512 bytes where an array is not.
   The latch is made safe the way the task cursor is: **a refused request
   EMPTIES it**, so a column can never serve the previous request's numbers as
   this one's.
3. **NO PER-REQUEST "is it valid" FLAG, because the empty DESCRIPTION is one.**
   A zero count, a rank of 0, NaN in all three number columns and a dtype that
   is not a format (`VELO_DTYPE_LIMIT`, whose `velo_dtype_name` is NULL and
   whose class is NONE). Every column is therefore total over ONE state instead
   of over a state and a flag that could disagree with it — and the first
   spelling DID have such a flag, which immediately made `array_dtype` the one
   column that read it while the other seven did not. **`tl_array_ready` is a
   different bit and survives**: the one-shot INITIALISED flag the slice-1
   cursor also carries, because a zero-initialised thread-local aggregate is
   all zeros while the neutral description is NaN in three columns. Every
   column reaches it through one accessor, so it cannot be the column that
   disagrees (review caught the comment claiming otherwise).
4. **NaNs ARE EXCLUDED FROM min/max/mean AND COUNTED BESIDE, and an INFINITY is
   not.** numpy's `nanmin` posture, and the only one that answers the question
   the verb exists for: "is my tensor full of garbage" is answered by a range,
   and a range that goes NaN the moment ONE element does says nothing about the
   other million. An infinity IS an ordering extreme, so it is honestly the min
   or the max, and a mean over one is honestly infinite — DEC-D2-STATS (a)
   names five columns and an `inf_count` is not among them, so a reader sees
   `inf` in the range instead. An ALL-NaN block answers NaN in all three
   rather than 0 or an infinity: there is no element to report, and the
   format's own "no value" is the honest spelling. Both fixtures carry a local
   for each half — `void` is all NaN, and `wide` holds an Inf (a `1e40` literal
   overflows binary32) and reports `max inf`, `mean inf`, `nan 0`. The Inf
   clause is the one that would otherwise have shipped stated and unexecuted.
5. **THE ANSWER IS THE OBJECT's, NOT THE ANNOTATION's**, and that closes the
   brief's symbolic-dimension question by making it unreachable. dtype and
   shape are read from the storage block rather than from
   `velo_lang_debug_local_type`, so a DYNAMIC `Array[F32]` — whose static type
   carries no extent at all — still reports the shape it has, and a view
   reports its own rather than its base's. There is no symbolic extent to
   render either way: `shape_extent` mints a dimension variable only under
   `dimvar_scope` and monomorphization erases every one before a backend runs
   (T4b), so a LIVE array's shape is always concrete.
6. **NOT A `tensorkern.h` KERNEL, though `sum` is one.** That header holds the C
   the EMITTED PROGRAM runs, and the split exists so a wrong answer cannot
   exist on only one backend; no emitted program computes this — the debugger
   reads a VM task's `velo_lang_array` objects on either backend, through the
   one `velo_debuglang_*` core. Putting it there would add a kernel to a header
   included by every emitted tensor program that nothing calls. The day
   `Array.min()` gives the emitter something to lower, the loop moves into
   tensorkern.h and `velo_lang_array_stats` wraps it exactly as
   `velo_lang_array_sum` does; the header says so at the function.
7. **ONE STRUCT CARRIES THE DESCRIPTION *AND* THE NUMBERS.** The debugger's
   rule is that no accessor hands back a pointer into the paused task, so
   everything a caller may learn about a local's storage has to cross in a
   value — and two accessors, one for the shape and one for the statistics,
   would be two lookups of one slot that could answer about different objects
   if anything moved between them. One struct, one walk, one consistent answer;
   `vmdebug.h` gains `#include "velo/lang/array.h"` for it, which is IWYU on a
   header that already pulls `vm.h`.
8. **THE REFUSALS ARE CLASSIFIED IN C, NOT IN velo**, and 3 outranks 4. Telling
   "not an Array" from "not bound yet" in `dbg.velo` would mean forking
   `VELO_LANG_ARRAY`'s tag into the module as a magic constant — the same fork
   `local_text` refuses for the whole value enum. The three conditions are read
   from rows a caller already has (`frame_locals`, `local_defined`,
   `local_kind`), so nothing new is decided, only named where the numbers live.
   An UNSET slot reads as `None`, so it is both unbound and not-an-Array;
   reporting it as UNBOUND is the more informative of two true answers, which
   is the same reason `velo_lang_debug_local_defined` exists at all.
9. **`i` IS THE ALIAS, AND IT IS gdb's `info`.** DEC-D2-VERBS (a) names the set
   `b c s n fin bt p i q` explicitly, so the ruling is followed rather than
   pre-empted; this REPL has no `info`, and a later one would have to take a
   different abbreviation or `inspect` would have to give `i` up. Recorded at
   the dispatch site, not decided there.
10. **THE LATCH-EMPTIED PIN NEEDED A SPECIFIC SEQUENCE, and the obvious one
    was toothless — measured.** The refusal has to be one that returns BEFORE
    the array accessor (an out-of-range SLOT does; a wrong-KIND slot does not,
    since that accessor writes the neutral description on its own false arm),
    and it has to be issued IMMEDIATELY AFTER a success. The first version of
    the case asked the wrong-kind refusal first, so the accessor's own neutral
    write left the columns empty anyway: planting "a refusal no longer clears
    the latch" in a scratch copy left the whole suite green. Reordered, the
    same plant fails the unit arm. Same lesson as deviation 1, in a second
    place: a check placed where the alternatives agree is evidence about
    nothing.
11. **TEETH, planted in a scratch copy, NINE neuters**, each named with what
    caught it, and all nine re-run after the review's fixes landed. The
    odometer replaced by a flat `off + k` scan (unit + payoff transcript), min
    and max crossed on both class arms (unit + transcript), the NaN `continue`
    dropped so NaNs enter the range and the mean (unit + transcript), the mean
    accumulator's `acc +=` deleted on both arms (unit + transcript), an
    INFINITY classified as a NaN — excluded from the range and counted (unit +
    transcript), `array_dim`'s upper bound term deleted so a large axis reads
    past the latch (unit), the two refusal tests swapped so 4 outranks 3 (unit
    + refusals transcript), the refusal's latch clear moved after the checks
    (unit), and `array_min`'s row CNAME crossed to `velo_debuglang_array_max`
    (`echo_module_generated_fresh` — and the payoff transcript once
    `dbg.gen.c` is regenerated under the cross).
    **Four came back WITHOUT teeth before they had them**, and all four are
    recorded rather than papered over: the transposed-view pin alone
    (deviation 1), the latch-clear plant before deviation 10's reorder, and
    the Inf and `array_dim`-bound pair, which the REVIEW found — both were
    rules stated prominently in four places apiece and executed nowhere, the
    "a claim nobody has watched fail" shape. The fixtures gained a `wide`
    local holding an Inf, and the totality case two out-of-range `array_dim`
    calls; the same plants then fail. A registry row's VM `fn` crossed ALONE
    remains unpinned — S3 deviation 12's recorded limit, unchanged — and the
    review measured that this family COLLAPSES further than earlier ones under
    it: with no session all five numeric columns answer NaN or 0, so crossing
    any two of the seven scalar `nat_debug_array_*` bodies among themselves is
    invisible on both backends. Named here, not closed here.

#### The original slice text

`velo_lang_array_stats` in `array.c` (§5), four value columns beside the five
scalar ones, four rows, one verb. Pinned against a fixture with a known
`Array[F32]` including a NaN, on both a base array and a **transposed view**
(the stride term is the thing a flat scan gets wrong).

### S5 — the debuggee picker: `tasks`, `target <id>` — **SHIPPED**

As landed, with the deviations argued below:

- **C accessors:** four in `include/velo/lang/vmdebug.h` /
  `src/velo/lang/vmdebug.c` — `velo_lang_debug_debuggee_scheduler` (the
  ENUMERATION's missing half, §7 S5's own claim re-examined below), and the
  three readers `targets_set` never had: `velo_lang_debug_targets_count`,
  `velo_lang_debug_target_id` and `velo_lang_debug_is_target`. The last is the
  session's own filter EXPORTED rather than copied — it was already the static
  `is_target` the VM's break arm calls, and `velo_lang_debug_should_stop` now
  calls the public spelling, so there is one copy and nothing to drift.
- **`debug` rows:** six, bringing the REPL surface to **fifty** —
  `debuggee_scheduler`, `targets_set(id)`, `targets_default()`,
  `targets_count()`, `targets_id(i)` and `targets_has(id)`. **No enumeration
  row was added**: `tasks` is D0 slice 1's cursor, called through the same
  `tasks_request` / `tasks_id` / `tasks_state` / `tasks_truncated` /
  `tasks_capacity` rows `ps` uses.
- **Verbs:** `tasks` and `target` in `modules/dbg/dbg.velo`, over five new
  renderers (`pad_left`, `pad_right`, `state_word`, `task_note`,
  `target_text`), plus two rows and a second note in `help`; `dbg.gen.c`
  regenerated.
- **Pins:** two new byte-exact transcripts
  (`debug_repl_target_picks_one_task`,
  `debug_repl_target_reports_and_resets`) over a sixth inline fixture,
  `DEBUG_REPL_TASKS`, plus the two help rows and the new note in the help
  table; one case in `tests/unit/test_lang_debug.c`
  (`..._picker_rows_enumerate_and_filter`, a new `D2_MODE_PICK` probe run
  TWICE) over a new `two_children_at_a_stop` fixture in
  `tests/lang_cases/debug.velo`, plus the six rows added to the no-session
  totality case; and the six rows added to
  `debug_repl_rows_answer_identically_on_both_backends`.

**Where it deviates from the sketch above, and why.**

1. **"REUSES THE SHIPPED SLICE-1 CURSOR UNCHANGED" IS TRUE OF THE ROWS AND
   FALSE OF THE CALLER — measured, and it is the slice's first finding.** The
   cursor answers PER SCHEDULER (`tasks_request(sid)`), and inside a
   `velo --debug` line nothing could supply the id: `debug.num_schedulers()`
   reports what a shell DISPATCHER installed on the thread
   (`velo/lang/command_ctx.h`) and `src/velo/apps/debug_repl.c` deliberately
   installs none, so it reads 0 and `ps`'s own `for sid in 0..total` loop
   enumerates nothing. Sweeping ids from 0 instead would fork
   `VELO_CONFIG_MAX_SCHEDULERS` into velo AND would enumerate whatever else the
   process is running — which is exactly wrong under the S6 shell arm, where the
   process is a shell server. Hence one locator row.
   **It is RECORDED, not derived, and the two rejected derivations are the
   argument.** `velo_lang_debug_controller_queue` is handed the scheduler the
   entry task is queued on in the same breath (`vm.c` queues both in
   consecutive statements), so the session stamps it there. Reading the ENTRY
   TASK's home bits instead would dereference the header this session only ever
   COMPARES (`velo_lang_debug_debuggee_alive`'s stated rule); `velo_scheduler_self()`
   would answer about the CALLING thread, which is the debuggee's only while the
   topology is DEC-D2-TOPOLOGY (a)'s — the exact assumption S6 removes.
   The rest of the claim held: the cursor's rows, the report protocol's
   own-scheduler-inline arm and the latch all work unchanged from inside the
   poll hook, which the unit case pins by finding the stopped task in the
   answer.
2. **THE ID CHECK IS A RANGE GUARD, AND THE FIRST SPELLING WAS A LIVENESS ONE —
   measured wrong twice over.** `target <id>` originally refused an id
   `g_velo_task_registry` did not hold, on the reasoning that a target naming nothing
   is silent in exactly the way S1 deviation 12's untargeted breakpoint is.
   Two measurements killed it:
   - **A task is not a stable thing to name.** DEC-D2-PROMPT (a) keeps the
     engine running while the prompt is up, so the debuggee's other tasks are
     dispatched BETWEEN typed lines. On the two-child fixture, `tasks` listed
     ids 2 and 3 and the very next line's `target 2` found the registry slot
     already cleared — both children had run to completion in between. A
     liveness guard refuses ids that were true one line earlier.
   - **It refuses the one workflow the verb exists for.** A spawned child cannot
     be named before it exists, and the only moment at which a target can be
     installed BEFORE that child reaches a breakpoint is the pre-run prompt,
     where by construction no child is registered.
   What survives is the guard that is about ids rather than about tasks: 0 and
   negatives and anything past the registry. **0 in particular**, because it is
   what every UNREGISTERED task reads, so installing it would target all of them
   at once — the same hazard `velo_lang_debug_is_target`'s own "never id 0"
   closes for the DEFAULT set. The silence is answered by SHOWING the set
   (`target` reports; `tasks` marks live targets) and by documenting the loop —
   run once to read the ids, then target from the pre-run prompt — rather than
   by a refusal that would break it.
3. **ONE ID, WHERE THE C SURFACE TAKES A SET, and the reason is v1 semantics
   rather than the binding.** A `@native` row carries one `arg_kind` and no
   variadic form, so a set would arrive as an add/clear pair — but that is the
   weaker half of the argument. The stronger one is in `vmdebug.h` already: a
   second target reaching a breakpoint while one is stopped **runs straight
   through and is counted in `unpausable_hits`**, a tally whose message says
   "reached somewhere nothing could stop". A multi-target verb would therefore
   drop hits under a diagnostic about something else. The slice is a PICKER, as
   §7 named it; the C set stays a set for the v2 Domain/nursery subtree pause
   DEC-D0-SCOPE reserved it for.
4. **THE S2/S1 PROMISE IS NARROWED IN PLACE, not left to read as still true.**
   `velo_lang_debug_quit_check`'s doc argued that refusing every spawned task
   "costs a user nothing they can reach in v1 (nothing but the entry task is a
   stop target until `targets_set` gets a verb)". That half has now expired: a
   user can deliberately stop a spawned task and then be refused a `quit`. The
   refusal stands — DEC-D0-ABANDON is RULED (2026-09-03: never abandon a stopped task) and the other arm is a heap
   use-after-free — so what changed is the honesty, not the behaviour: the
   header says the limitation is now MET rather than fenced out of reach, the
   help table carries a second note naming the target rule, and
   `docs/lang/README.md` pairs the two.
5. **THE DEAD-DEBUGGEE ARM WAS RE-ARGUED, as S1 recorded it would have to be,
   AND NO CODE CHANGED — but the reason is not the one S1 gave.** `repl_poll`'s
   `!debuggee_alive()` arm detaches, and a detach over a stop LATCHES
   abandonment and fails the run. S1's argument had two halves; `target`
   destroys the first ("the entry task is the only stop target this slice ever
   sets"), and the second — "a stopped spawned task is one the entry task is
   awaiting, because `spawn` needs a `with Domain()` and that block JOINS" — is
   TRUE OF THE ORDINARY PATH AND NOT OF ALL OF THEM. The counterexample is
   `--shutdown-deadline-ms`: a cleanup join that gives up ABANDONS live children
   and the owner dies under them (`docs/async-terminate.md`'s bounded shutdown).
   **What actually carries the conclusion is that a stopped task clears its own
   stop**: a VM task's terminate and unwind edges call
   `velo_lang_debug_stop_clear`, and a cleanup join cancels its children before
   it can complete, so `velo_lang_debug_stopped()` is already false by the time
   the entry task is gone. The review probed the deadline path directly — a
   fixture whose entry sleeps so a targeted child stops, then faults before the
   join, with and without the deadline — and could not produce a detach over a
   stop. **No defensive guard was added**: an unreachable arm cannot be pinned,
   and if the reasoning is ever wrong the failure is LOUD (the run reports the
   detach) rather than a silent success. A stop that could outlive its task's
   terminate edge is what would change this, and the comment now says that
   rather than naming the join.
6. **THE COLUMNS ARE `TID`, `STATE` AND A NOTE — no `TYPE`, no `CPU`, no
   `PRIO`.** `ps` prints six; a picker needs the id it accepts, why the task is
   not running, and which one is stopped or targeted. `TYPE` was dropped because
   every task in a VM debuggee is `'V'` and a column that is constant across
   every row is not evidence — the same test S2 deviation 10 applies to a
   command, applied to a column. `CPU(ms)` and `OVR` are worse than useless
   here: they are NON-DETERMINISTIC, and a byte-exact transcript is this arm's
   whole definition of done.
7. **THE STATE IS A WORD, WHICH IS THE SECOND velo-SIDE FORK OF
   `velo_task_report_state_t`, and deliberately not `ps`'s letters.** `ps`
   renders `R/S/D/W/T` — Linux's process-state letters in a table wide enough to
   read at a glance. A debugger has a whole line, and its user is asking WHY a
   task is not running, which `S` does not answer and `mailbox` does. The fork
   itself is the one `local_text` already makes for the value enum in the same
   file, named at both sites for the same reason; the two renderings are two
   ANSWERS to one enum rather than a drift, and neither can be reached from the
   other's module (velo modules cannot import one another's helpers).
8. **TWO EMITTED MODULES CANNOT DEFINE A TASK OF THE SAME NAME — a LINK error,
   found by hitting it.** `dbg.velo`'s first padding helpers were spelled
   `rjust`/`ljust`, as `modules/ps/ps.velo`'s are; the build failed with
   `multiple definition of 'velo_user_rjust'` between `dbg.gen.c` and
   `ps.gen.c`, both of which are CHECKED IN and linked into `velo_apps`. The
   emitter gives a bodied helper task EXTERNAL linkage as `velo_user_<name>`
   with no module namespacing — `main`'s machinery escapes only because it is
   emitted `static`. Worked around by renaming to `pad_left`/`pad_right`;
   **this wants a gitea issue of its own**, because the collision is silent
   until two checked-in modules happen to agree on a helper name, and the
   diagnostic is a linker message a long way from either `.velo` file. Same
   shape as S3 deviation 9's shadowed-row finding, and found the same way.
9. **THE LISTING'S DETERMINISM HAS TWO PRECONDITIONS, and only one of them is
   the fixture's.** A byte-exact transcript of a task list needs (a) the entry
   task to spawn twice and reach its stop WITHOUT YIELDING, so both children are
   still on the ready band at the first prompt, and (b) the whole script to
   arrive as ONE PRE-FILLED PIPE, which `run_tests.py` gives it
   (`subprocess.run(input=…)`). (b) is not decoration: the review measured the
   same fixture with two seconds between typed lines and got a listing of ONE
   task, because the children are dispatched between the controller's polls
   (deviation 2's measurement, from the other end). Measured byte-identical over
   40 runs idle and 40 under a 16-thread load here, and 30/30 + 40/40 again in
   review. The fixture's comment carries both, because "no yield before the
   stop" reads as sufficient and is not.
10. **THE SKIP IS PINNED TWICE, AND NEITHER HALF IS EVIDENCE ALONE.** "A target
    makes a breakpoint stop one task and not another" needs a site that
    demonstrably DOES stop under one target and does not under the other —
    S2 deviation 10's rule applied to a filter. So the unit case runs its
    fixture TWICE, differing in exactly one call (which id
    `d2_snapshot_pick` leaves installed before it resumes) and asserting
    opposite stop counts at the SAME second breakpoint; and the two
    transcripts do the same across cases 12 and 13, where `target default`
    restoring the entry task is what makes the second stop happen in one and
    not the other.
11. **TEETH, planted in a scratch copy, ELEVEN neuters, each caught**, and every
    one re-run against a restored baseline: the target filter admitting
    everything (unit ×2 + transcript), `targets_set` latching nothing (unit +
    both transcripts), `targets_default` a no-op (unit + transcript), the
    locator answering 0 instead of -1 while attached (unit + transcript), the
    locator not stamped at all in `controller_queue` (unit + transcript),
    `tasks_id` reading the state column (unit + transcript), `targets_has`
    re-derived from `targets_count`/`targets_id` so the DEFAULT is lost (unit +
    transcript — this is the "one copy of the rule" argument executed rather
    than asserted), the `tasks` NOTE dropping its target term with `dbg.gen.c`
    regenerated (transcript only, as a velo-side neuter should be), a resume
    CLEARING the target set the way it clears the frame selection (unit +
    transcript), the range guard removed (unit + transcript), and a registry row
    CNAME crossed to a sibling (`echo_module_generated_fresh`: 3/4 fresh).
    **The review found a TWELFTH that nothing caught, and it is now pinned**:
    the `attached` term dropped from the locator, which left the whole suite
    green while a session-free program reported scheduler 0 — a REAL id, the
    exact confusion the term exists to prevent. Nothing saw it because the only
    `-1` assertion for a never-attached process sat twenty rungs into
    `tests/unit/test_lang_debug.c`, by which point some case had detached and
    `detach`'s own reset had written -1 anyway. Closed by a case registered
    FIRST in that file, whose comment says why the order is the pin; the same
    neuter now fails it.
    **THREE THINGS ARE RECORDED WITHOUT TEETH rather than papered over.**
    (a) `velo_lang_debug_disarm` forgetting to clear the new field: added on the
    review's prescription because a session OUTLIVES a disarm, and measured
    inert — under DEC-D2-TOPOLOGY (a) the controller is gone by then and nothing
    can ask. The S6 shell arm (one session, several runs, a REPL the retired
    controller does not drive) is the shape that reaches it. (b) `state_word`'s
    `mailbox`, `io` and `timer` arms, which no test executes: the mapping is
    checked against `velo/types.h` and `modules/ps/ps.velo` but it is a
    hand-written second fork of an enum, i.e. exactly deviation 7's own drift
    class. The review's suggested cover — a transcript over a fixture whose
    entry SLEEPS while a targeted child is stopped — is not taken, because a
    sleeping fixture puts wall time between the typed lines and deviation 9 has
    just measured that that is what makes a listing non-deterministic; a pin
    that needed a timing race would be worse than a named gap. (c) `do_tasks`'s
    truncation line, unreachable with three tasks against a 64-row cursor.
    A registry row's VM `fn` crossed ALONE remains unpinned — S3 deviation 12's
    recorded limit, unchanged.

#### The original slice text

Reuses the shipped slice-1 cursor unchanged (`debug.tasks_*`), plus a
`targets_set` row. The first slice where the REPL debugs something other than
the entry task.

### S6 — the shell arm — **SHIPPED**

As landed, with the deviations argued below:

- **The driver:** `src/velo/apps/debug_shell.{c,h}` — a SECOND driver for the
  same velo source. `dbg run <prog.velo>` spawns an OS thread that runs
  `velo_lang_run_vm`; every other `dbg <line>` is posted into a one-slot
  handshake and executed by the debuggee's own controller poll hook. The reply
  is the bytes that hook captured.
- **The handshake** is `velo_scheduler_request_report`'s shape and for the
  identical reason (§4.3): one slot claimed by CAS, the servicer CLAIMING by
  exchange so a timing-out requester's withdraw is exact, a driverless
  fast-fail, and a deadline.
- **The drain:** one `open_memstream` per debuggee thread, installed as that
  thread's print stream (`velo/lang/print_stream.h`) and passed to every
  dispatched verb — so the program's own `print` and the debugger's output
  interleave in the order they happened, and each reply carries everything
  written since the last one.
- **`dbg` as a builtins row** (`cmd_dbg` in `src/velo/apps/builtins.c`), listed
  by `help` like any other command.
- **The shutdown route:** `cmd_exit` calls `velo_apps_debug_shell_shutdown`
  before returning "stop the engine"; `src/velo/shell/shell_server.c`'s
  disconnect path dispatches the table's own `exit` so a client that DIES takes
  the same route as one that closes stdin; `src/velo/main.c` joins any
  surviving thread before `velo_shutdown()` and says loudly if it finds one.
- **One core fix, measured:** `velo_file_read_all` (`src/velo/core/file.c`) now
  RESTORES the caller's scheduler binding — see deviation 5.
- **`modules/dbg/dbg.velo` IS UNCHANGED**, and `modules/dbg/dbg.gen.c` was not
  regenerated. That was the epic's claim for doing S1 first, and it held
  exactly.
- **Pins:** seven system cases in `tests/system/run_tests.py`
  (`run_debug_shell_tests`, over the real forked client/server), one case in
  `tests/unit/test_lang_debug.c` (`..._disarm_clears_the_debuggee_scheduler`,
  N13), and one in `tests/unit/test_file.c`
  (`..._read_all_restores_the_callers_scheduler`).

**Where it deviates from the sketch above, and why.**

1. **`run` IS A C VERB, NOT A velo ONE, and that is what keeps the velo source
   unchanged.** §7 S6's sketch did not say how a debuggee STARTS. It cannot be a
   `dbg.velo` verb: fact 2 — a velo command runs to completion on the calling
   thread with no engine — is exactly the reason the debuggee needs a thread of
   its own, and a velo command cannot own one. So `dbg run <path>` is parsed and
   served by the driver, and everything else is passed through verbatim.
2. **A LINE WITH NO DEBUGGEE IS REFUSED BY THE DRIVER, so `dbg.velo`'s own
   refusal stays unreachable from here.** Its text names `velo --debug
   <prog.velo>` — right for the CLI arm and wrong advice at a shell prompt. The
   driver answers ``dbg: no debuggee — `dbg run <program.velo>` first`` and
   dispatches nothing, which is a second way of saying the velo source did not
   have to change. Pinned, including that `velo --debug` does NOT appear.
3. **A LINE THAT LEAVES THE PROMPT DEFERS ITS REPLY — MEASURED, and the first
   spelling got it wrong.** `continue`, the three step verbs and an accepted
   `quit` all mean "let the debuggee run". Answering them the moment they are
   latched sends back an EMPTY frame: measured, `dbg continue` followed by
   `dbg where` reported `where: not stopped`, because the entry task had not
   been dispatched yet — the shell's transcript was one command behind itself
   for the rest of the session. So the request is HELD and completed where the
   CLI arm would have printed: at the next stop, or at the end of the run.
   **The line follows the run in the foreground, as gdb's does** (#1627,
   DEC-1627-1 (a)): the program's output also answers a held request, marked
   `more`, and the line writes it and posts a WAIT ROUND (a line that
   dispatches nothing), held the same way, until the stop or the end. The
   `dbg` row therefore runs on a stage's thread of its own (the C command
   table's `on_stage`), where its wait parks no scheduler and its output
   streams; the settle deadline (1 s) that used to answer a `continue` into
   long work is gone. A Ctrl-C cancels the stage; the line sees it
   (`velo_stdio_cancelled`), the poll hook answers its held request at once,
   and the line types `quit` (DEC-1627-2 (a)): the debuggee is killed, `$?`
   is 130 and the session goes on. **The withdraw stays exact** because the
   deferral happens after the claim: the slot is already NULL, so a timing-out requester's CAS fails, which is precisely
   how it learns the servicer owns the request — and every arm out of the poll
   hook completes a pending one.
4. **THE NEW STOP'S `where` IS QUEUED, NOT PUSHED, and that is also what makes
   the module registry safe.** S1 deviation 10 has the driver typing `where` at
   every new stop; there is nowhere to push it to here (§1.2: the shell's frames
   carry no event channel), so it is queued and rides out with the next reply.
   The safety half is the reason it is queued rather than dispatched on sight:
   `velo_module_register` is unsynchronised, and a `dbg` command is BLOCKED on
   its reply for the whole time the debuggee thread is dispatching a line — so
   with the announcement inside a serviced request, the two threads never touch
   the registry at once.
5. **THE FRONT END RUNS ON THE DEBUGGEE THREAD, AND THE REASON IS A CORE BUG
   THIS SLICE FOUND.** `velo_lang_load_file_diags` reads its source through
   `velo_file_read_all`, which BOOTS A PRIVATE SCHEDULER AND ENGINE — attaching
   that scheduler to whatever thread called it, and DETACHING it at the end,
   which clears the thread's binding outright. On a thread already running a
   scheduler that is a theft, not a restore. Loading from inside the `dbg`
   command left the shell's core-0 thread with `velo_scheduler_self() == NULL`;
   its next dispatch raised `velo__io_wait: no running scheduler` and then
   tripped `velo_scheduler_dispatch_inbound`'s own-thread assert — a crash a
   long way from the read. **Found by the pin, not by reading**: the
   lost-client case originally asserted only the ABSENCE of a warning, which a
   crashing server satisfies; adding the POSITIVE marker (`winding down the
   debuggee…`) turned a green case red. Fixed at both ends — the load moved to
   the debuggee's own thread (where it is exactly what `velo prog.velo` does),
   and `velo_file_read_all` now re-attaches the caller's scheduler, with its
   comment stating what that does NOT make safe (a nested engine inside a task
   dispatch is still re-entrant; the rule is still "call it off a scheduler
   thread"). The move is also what lets a compile error reach the user
   synchronously: it lands in the transcript, the run ends, and `dbg run` reaps
   and drains it into its own reply.
6. **THE DISCONNECT TAKES THE KILL ROUTE, AND IT TOOK ONE CHANGE TO THE SHELL
   LAYER.** This was the slice's stated STOP condition, and the census says the
   route exists. A client that closes stdin turns the EOF into an `exit` FRAME
   itself (`shell_client.c`), so it already reached `cmd_exit`; a client that
   DIES reached only `shell_server.c`'s disconnect label, which requested the
   process-global shutdown with nothing given a chance to run — and that flag
   stops EVERY engine loop, the debuggee's included, mid-stop (§4.3's hazard,
   and with a stopped spawned child the OPEN DEFECT). So the disconnect path now
   dispatches the table's own `exit` first. That keeps `velo_shell` command-
   AGNOSTIC — it names a string and the caller's table decides what it means,
   which is what `velo_shell_run_command` already is — instead of teaching the
   shell layer about a command it must not know, and it is independently
   defensible: a lost client ends the session exactly as a typed `exit` does.
7. **THE REFUSAL AT SHUTDOWN RESUMES AND WAITS, UNBOUNDED, and this epic still
   does not answer DEC-D0-ABANDON.** `quit` is marshalled like any other line,
   so DEC-D2-ABANDON-POLICY (c) applies unchanged — and its (a) fallback fires
   when the stopped task is one the program SPAWNED. At a disconnect there is
   nobody to refuse to. The remaining safe move is the one `velo --debug`
   already makes at EOF: resume, and let the program finish. It is therefore
   UNBOUNDED, deliberately — the CLI arm's own posture rather than a new one —
   and it says so on stderr rather than silently. Abandoning instead is the
   heap use-after-free; bounding it and then abandoning would be the same thing
   with a delay. **The refusal is told from the acceptance by `ending`**, the
   servicer's own "the run is over" flag, not by parsing the refusal's text:
   an accepted `quit` leaves the prompt, so its reply is deferred and arrives
   only once the debuggee is gone. Reading it any other way cost a measured 5 s
   of spinning shell core before this.
8. **THE PINS ARE ORDERED PATTERNS, NOT BYTES, and that is the TRANSPORT's
   property rather than a lowered standard.** S1–S5 diff `velo --debug`
   transcripts byte-exactly because one process reads one pipe. Here the client
   prints a prompt per RESPONSE FRAME (so a command with no output silently eats
   one), the server's log lines share the same stderr, and `run_shell_tests`'
   own comment records a "~3-5% prompt-ordering flake" on this path. The cases
   therefore assert their lines IN ORDER, which still catches a reply out of
   order, a lost stop announcement or a missing verb answer. The BYTES are not
   unpinned: `dbg.velo` did not change and `run_debug_repl_tests` still diffs
   every one of them.
9. **THE IDLE WAIT IS 20 ms, NOT THE CLI ARM's 50 — measured.** The wait happens
   INSIDE a task's slice, and the cooperative watchdog's budget is 50 ms, so
   idling the CLI arm's number logged `watchdog: task 0 (type 68) overran slice:
   51 ms` at every poll of every stop. The CLI arm does not trip it because a
   `poll()` returns the instant a byte arrives and a sleep cannot — which is
   also why this one is sliced into 2 ms steps rather than taken in one.
10. **N13 IS PINNED AS A UNIT CASE, NOT THROUGH THE SHELL.** S5 recorded
    `velo_lang_debug_disarm`'s clearing of the debuggee-scheduler field as
    "measured inert", with the S6 shell arm named as the shape that would reach
    it. It is reachable in principle — one session, several runs — and the wrong
    answer would be specific rather than merely stale: `tasks` calls
    `tasks_request(debuggee_scheduler())`, and in a shell server the ids below
    the debuggee's belong to the SHELL's cluster, so a stale id would enumerate
    the shell's own tasks under the heading `scheduler N`. But the driver
    detaches when a run ends, and the `attached` term then covers the field —
    so reaching it through the shell would mean CONTRIVING a driver that keeps a
    session across runs. The case instead drives the sequence directly (attach →
    record → disarm → still attached), which is exact and has teeth: deleting
    the clear fails it.
11. **THE SHELL ARM IS POSIX-ONLY, where the shell server is.** The drain is an
    `open_memstream` and the client/server split is already
    `#if !defined(_WIN32)`; on Windows the `dbg` row answers "use `velo --debug
    <program.velo>`", which is the arm that works there. `win_build` compiles
    both arms.
12. **THE SHUTDOWN'S VERDICT IS THE POST's, NOT THE REPLY TEXT's** (review). A
    single `false` from the marshal conflated four outcomes — delivered,
    busy, the run already over, and never answered — and the abandon branch
    read every one of them as "the quit was REFUSED". It therefore printed the
    DEC-D0-ABANDON message for a program that had merely finished, and for a
    debuggee that had stopped answering it RESUMED one nobody refused and then
    waited for it forever. The marshal now names its verdict; only DELIVERED
    with the reply deferred is a refusal, and a debuggee that is not answering
    gets a bounded wait and a loud line instead of a remedy for a ruling nobody
    gave.
13. **AN ARM THAT NEVER COMPLETES IS RECORDED, NOT JUST REPORTED** (review). The
    5 s wait for the pre-run prompt could return with the session live and
    nothing serving it, so every later line paid a full timeout and the shutdown
    took the unbounded path above. The failure is latched, and both the command
    and the shutdown refuse cheaply against it.
14. **THE SETTLE DEADLINE WAS A COOPERATIVE BOUND** (gone since #1627; the
    bound now applies to a Ctrl-C's `quit`, answered at the next yield), **and
    the comment that claimed otherwise was measured wrong** (review). It is
    read when the CONTROLLER is dispatched, so its granularity is the debuggee's own yield granularity: a
    `continue` into a 40M-iteration loop held the reply for the whole 7.8 s of
    that loop, because a VM task in a tight loop never yields. The behaviour is
    the right one; the claim was not, and the comment now states the real bound.
15. **THE WAITS SLEEP RATHER THAN SPIN** (review). A `velo_thread_yield()` loop
    inside a shell task burns a scheduler core, and on the ordinary
    deferred-`continue` path that is the program's ENTIRE run. The requester
    spins briefly — an ordinary line is answered on the next dispatch — and then
    sleeps in 1 ms steps.
16. **`"exit"` HAS ONE SPELLING** (review). The client already hardcoded it for
    its EOF frame and the disconnect path added a second copy;
    `VELO_SHELL_EXIT_COMMAND` in `shell_internal.h` is now the only one. The
    layer still names a STRING and lets the caller's table decide what it means
    — a per-table callback is the cleaner seam if a second such moment ever
    appears, and is recorded rather than built for one.
17. **TEETH, planted in a scratch copy.** `cmd_exit`'s wind-down removed (the
    EOF disconnect case), the disconnect path's `exit` dispatch removed (the
    lost-client case), the deferred reply completed immediately (the session
    case), the queued announcement dropped (the session case),
    `velo_lang_debug_disarm`'s field clear deleted (the unit N13 case), and
    `velo_file_read_all`'s re-attach deleted (the unit file case). The
    lost-client case is the one worth recording: it had **no teeth at all**
    until the positive `winding down…` marker was added, because a server that
    CRASHED satisfied an absence-only assertion — and crashing is precisely what
    it was doing (deviation 5).
    **A seventh case was added on the review's prescription**: TWO runs in one
    shell session, which is the shape N13's own comment says S6 reaches. It
    pins at the DRIVER level what the unit case pins at the field — the second
    run's task id has advanced and `tasks` heads its listing with the
    DEBUGGEE's scheduler, where a stale locator would name one of the SHELL's
    and enumerate its tasks as the program's — and it carries the
    already-debugging refusal along the way.

**Residue, named rather than discovered later.** One debuggee at a time (a
second `dbg run` is refused while one is live). A reply is capped at the shell's
own 8192-byte frame and says so when it truncates. A `continue` into more than a
second of work answers empty, and the output arrives with the next line. A
runaway debuggee holds the shell's `exit` for as long as it runs — the same wait
`velo --debug` makes, in a place where more than one person may be waiting.

---

## D2 IS COMPLETE

All six slices are shipped and all eight `DEC-D2-*` rulings are implemented:
`velo --debug prog.velo` (S1) with `step`/`next`/`finish` (S2), `backtrace` and
`frame` (S3), `inspect` (S4), `tasks` and `target` (S5), and `dbg` as a shell
command over a debuggee on its own thread (S6). Fifty `debug` rows, one velo
source for both drivers, and the OPEN DEFECT routed around rather than answered
— DEC-D0-ABANDON was RULED 2026-09-03 (never abandon), and `docs/debugger-core.md` §7 is
still the record of what the core does.

What D2 deliberately did not do is unchanged from §6: no wire protocol (D3), no
`--emit-c --debug`, no watchpoints, no conditional breakpoints or expression
evaluation, no stop queue, no Domain/nursery subtree pause. Two things this
slice found and named rather than fixed: `velo_file_read_all`'s nested engine is
still re-entrant even with the binding restored, and two emitted modules still
cannot define a helper task of the same name (S5 deviation 8).

---

## 8. The DEC questions

### DEC-D2-TOPOLOGY — where does the debuggee run, and where does the session live?

**(a) `velo --debug prog.velo`: one process, one thread, the REPL driven from
the controller's poll hook (recommended for v1).**
Already built on the core side — the controller, the arm ordering and the
engine-idle fix were all built for this attach model (`vmdebug.h:72-81`). New
code is a CLI row, a poll hook and the velo command. Cost: **not reachable from
`--shell`**, because the server runs commands and the client owns the terminal,
and the frames between them carry no type discriminator (§1.2).

**(b) The shell arm: the debuggee on a second OS thread in the server, every
operation marshalled onto it through the poll hook.**
The only option that makes `dbg` a real shell command, which is what
DEC-50-DEBUG asks for. Costs a thread, a report-protocol-shaped handshake, and
an answer for the debuggee's own per-thread `print` stream. Also inherits the
disconnect-shuts-down-the-server path as a new route into the abandon defect.

**(c) A child process and a line protocol.**
Removes every threading and terminal question and is the shape D3 wants anyway
— but D0 explicitly fenced "any wire protocol" out and said **D2 shapes the
first one** (`docs/debugger-core.md:1272-1274`), so this is doing D3's design
work early, with a second `velo` process and a second framing problem.

*Recommendation: (a) for v1, (b) as slice S6.* The velo source and the verb set
are identical under both, so (b) becomes a second driver rather than a rewrite.
(c) belongs to D3.

### DEC-D2-BINDING — how do the new `debug` rows stay both-backends-honest?

**(a) Rows on both backends, native arm returns "not available".**
Coherent and pointless: what is VM-only is the *debuggee*, not the debugger.
A natively-compiled `dbg` asking a VM session a question has a real answer.

**(b) VM-only rows, fenced from native lowering.**
**INCOHERENT — measured.** An unbound `@native` row is a typecheck error on
both backends even when uncalled (`typecheck.c:18496-18512`), and codegen emits
`row->cname` with no NULL guard (`codegen.c:14513-14515`), so a "VM-only" row
segfaults the compiler rather than declining. There is no fence to build.

**(c) Ordinary `@native` rows over the process-global session (recommended).**
Both backends call the identical C, so a disagreement is not expressible — the
posture every existing row in the module already has
(`stdlib/debug.velo:24-27`). The fence D0's slices 2–4 held was keyed on the
wrong axis: the answer depends on the SESSION, not on the backend the *debugger*
compiled under. Cost, stated: a codegen-parity case cannot catch a shared wrong
answer, so each new row needs an absolute expectation **once per backend** (the
`bits`/`version` posture) — which the S1 ladder already provides, since the
scripted `velo --debug` case exercises the native arm and
`test_lang_debug.c` the VM one.

*Recommendation: (c).* It reverses a fence three shipped slices held, which is
why it is a DEC and not a design decision.

### DEC-D2-FRAMES — pull the frame position and name accessors forward from D3?

**(a) Yes (recommended).** Two accessors over data the chunk already has
(`velo_chunk_position`, `compiler.c:5857`; the function table's `name`), no new
debug info and no new lifetime rule. Ships `bt` and `frame <n>` in S3.

**(b) No.** v1 shows only the innermost stop position from the stop event.
`where` works, `locals 0` works, `bt` does not, and `frame 2` is a bare number.
Cost: the single most-used debugger command is absent from the first debugger.

*Recommendation: (a).* D0 filed them under `stackTrace`/`scopes`, which is the
DAP **spelling**; the datum is the same one `bt` needs.

### DEC-D2-PROMPT — how does the REPL wait for a line?

**(a) Poll-with-timeout, the shell REPL's own shape (recommended).**
`poll(stdin, 50 ms)` inside the poll hook, matching `shell.c:284-296` exactly.
Keeps `docs/debugger-core.md` §4.2 true: a paused task's children, timers and
senders keep running. Costs a busy core while the user thinks — which the shell
REPL already spends.

**(b) Blocking read.** Simpler and free, but it freezes the whole single-core
engine — the debuggee's children included — for as long as the prompt is up.
Arguably *better* (a coherent whole-program snapshot), but it silently
contradicts §4.2's table, which would then need a row saying so.

*Recommendation: (a)*, for consistency with the shell REPL and because §4.2 is a
published promise. (b) is defensible if the maintainer prefers the coherent
snapshot; it is a documentation change, not just a code one.

### DEC-D2-VERBS — gdb spellings, or velo-flavoured ones?

**(a) gdb spellings with one-letter aliases (recommended):** `b c s n fin bt p
i q`, long forms `break continue step next finish backtrace print inspect
quit`. R3 explicitly allows borrowed names to keep their borrowed spelling, and
a debugger is the strongest case in the language for that rule.

**(b) Spelled-out velo-flavoured:** `break continue step over out where locals
show quit`. Internally consistent, and `over`/`out` name what the step kinds
actually are; costs every user their muscle memory.

**(c) Both, aliased.** Two names per verb in `help`, which is where a small
command table stops being self-documenting.

*Recommendation: (a).* Note two mechanical constraints either way: `break` and
`continue` are live velo **keywords** (`docs/lang/naming.md`'s keyword
inventory), so the `debug` module's rows must be `break_set`/`break_clear_all`
— never a bare `break` — and R9 keeps the module lowercase and single-word,
which is why the new rows join the existing `debug` module rather than minting
a second one.

### DEC-D2-ABANDON-POLICY — what does `quit` do while a task is stopped?

The OPEN DEFECT (`docs/debugger-core.md:857-887`) was RULED 2026-09-03 (resume or kill, never abandon), and `quit`, EOF
on stdin, and a client disconnect are all its reproducer.

**(a) Refuse: `quit` while stopped says "resume, kill, or use `quit!`".**
Zero risk, and honest about a defect that exists. Cost: a user can get stuck
holding a debuggee they no longer want.

**(b) `quit` = resume-then-detach.** The program runs to completion and the
process exits normally. Safe (this is the pinned, ASan-clean path), but a user
who wanted to *stop* has just run their program to the end — including its side
effects.

**(c) `quit` = kill the debuggee, then detach (recommended).** Also pinned and
ASan-clean today (`kill` on a paused task works — the future park is already in
the cancel set), and it is what a user means. A stopped task unwinds and cleans
up properly, and `_stop_clear` deliberately does not latch abandonment for it
(`vmdebug.h:445-446`).

*Recommendation: (c), with (a) as the fallback the moment the stopped task is a
spawned child inside a `with Domain()`* — which is the exact defect shape, and
which the session can test for. Either way this epic must **not** resolve
DEC-D0-ABANDON; it must route around it and say so in `help`.

### DEC-D2-STATS — which tensor statistics, in v1?

**(a) `count`, `min`, `max`, `mean`, `nan_count` (recommended).**
Exactly what DEC-D0-VALUE named. One strided pass in `array.c`, no allocation,
no park; four new value columns beside slice 4's five scalar ones.

**(b) (a) plus a histogram in C.** `docs/ai-language-design.md:229-231` wants
ANSI histograms; putting the bucketing in C makes the *presentation* a C
decision and adds a column per knob (bucket count, range).

**(c) Minimal: `count` and `nan_count` only.** Cheap, and misses the case the
feature exists for — "is my tensor full of garbage" is answered by min/max.

*Recommendation: (a)*, with the histogram computed in velo over a bucket
accessor in a later slice — the split that keeps data in C and presentation in
velo, and the one that makes the histogram dogfood the tensor surface, which is
DEC-50-DEBUG's stated point.

### DEC-D2-SCRIPT — is a non-interactive `--debug` session in scope for v1?

**(a) Yes, implicitly: stdin is read the same way whether it is a tty or a pipe
(recommended).** Costs nothing — it falls out of §4's reader — and it is how S1
is pinned at all (a scripted session diffed byte-exactly, the shape
`tests/system/run_tests.py:2396` already supports). EOF at a stop is then a
`quit`, which is why DEC-D2-ABANDON-POLICY has to be answered first.

**(b) No: refuse `--debug` without a tty.** Removes the pin, and with it the
only end-to-end coverage the native arm of the binding can have (§2.3).

**(c) Yes, plus an explicit `-ex '<command>'` batch flag.** A second way to say
the same thing; worth having only once someone scripts a session that a pipe
cannot express.

*Recommendation: (a).* (c) is a later row if anyone asks.

---

## 9. Appendix — census method

- Everything is read from the tree at `2acfa29f`; no repo copy was made and
  nothing was built.
- **The three MEASURED claims in §2.1** were probed with the tree's existing
  `build/src/velo` against throwaway `.velo` files in the session scratchpad
  (small text files only — no repo copy, per CLAUDE.md's scratch-root rule):
  an uncalled bogus `@native` row in an imported module (both backends fail at
  typecheck), an import of `debug` with no call (`--emit-c` exit 0, header still
  emitted by the merged-decl scan at `codegen.c:21901`), and an uncalled bodied
  helper that declines (whole-program `--emit-c` failure with the decline named).
- `tools/count_native.sh` was run against the same binary: `examples` 168/168,
  `apps-velo` 2/2.
- File:line citations are point-in-time. `src/velo/lang/vm.c` and
  `src/velo/lang/codegen.c` in particular move on nearly every slice.

---

# D-MEM — memory dumps of a stopped task's stack and regions (gitea #62)

*Design round 2026-09-04 (Fable, in-session). DEC-62-* below await the
maintainer's ruling; nothing here is built.*

## What the words mean here, censused

The issue asks to "explore the stack and heap of the task while we debug,
with many kinds of outputs supported." For a VM debuggee — the only kind
that exists (native `--emit-c --debug` is recorded D2 residue) — the
task's memory is exactly `vm_state_s` (`vm.c` ~200):

- **THE STACK** = the growable operand stack (`velo_lang_value_t *stack`,
  `sp`, `stack_cap` — tagged values, so every slot renders typed for free)
  plus the call-frame array (`frames`/`nframes`, already walked by `bt`).
- **THE REGIONS** = the per-task `locals_arena` (a bump arena,
  mark-on-call/rewind-on-return; `velo_arena_used` exists for its extent)
  plus the SEVEN object pools: list, array, struct, string, dict, set,
  chan. These pools ARE the VM task's heap — every live object the task
  ever minted sits in one of them. `velo_region_t` is native-backend-only
  (`region_pool.h`) and has no debugger to serve; it is OUT of this
  feature's vocabulary, recorded so nobody re-derives the confusion.

Everything below rides D2's shipped machinery unchanged: the session owns
a STOPPED task (stopped-task-only is inherited, not new), values cross as
VALUES (the S4 rule — no pointer into the paused task ever escapes; every
accessor copies or returns scalars), and REPL verbs are `dbg.velo` rows
dispatching to `@native` accessor rows (the D2 recipe; `hex_digit`/
`esc_byte` helpers already exist in `dbg.velo` and are reused, not
duplicated).

## The surface (DEC-62-2's recommendation, spelled out)

Three verbs, none colliding with the shipped table (censused against
`dbg.velo`'s dispatch):

- **`mem`** — the summary, `ps`-shaped: one row per region (operand stack,
  frames, locals arena, each pool) with live-object count and byte extent.
  The orientation verb; cheap; always fits the 8KB handshake frame.
- **`stack [n]`** — the operand stack, innermost `n` slots (default a
  small cap), typed: slot index, value kind, rendered value through the
  same kind-aware rendering `locals` already uses. The five-column
  local-accessor pattern (`_kind`/`_int`/`_float`/`_bool`/`_str`) repeats
  for stack slots — same shape, same copying rules.
- **`dump <region> [index] [hex]`** — enumerate a pool (`dump strings`)
  as index + type + summary rows, or inspect one object (`dump strings 3`)
  rendered typed; the trailing `hex` word switches the object's payload
  rendering to canonical hex rows (offset + bytes + ASCII gutter,
  `esc_byte`'s sibling). `dump arena hex` renders the locals arena's used
  extent as hex rows — the one raw-bytes window, bounded by
  `velo_arena_used`.

Output caps are a design rule, not an option: every verb takes the D2
handshake's 8KB frame as a hard ceiling, truncates with an explicit
`... +N more (dump <region> <from>)` continuation line, and accepts an
offset argument for paging. A dump that silently truncated would be the
gate-that-cannot-fail shape in miniature.

## New accessor rows (the whole C surface)

Per-pool: `mem_pool_count(pool)`, `mem_pool_bytes(pool)`,
`mem_pool_kind(pool, i)` + a per-kind summary text accessor (reusing the
existing renderers). Stack: `stack_depth()`, `stack_kind(i)` + the four
value columns. Arena: `mem_arena_used()`, `mem_arena_byte(off)` (the hex
window reads bytes one at a time through the accessor — copies, never a
pointer; the S1 chr() lesson made unnecessary for STRINGS by the S3
arena-str fix, but a raw byte is a scalar and needs nothing more). All
rows are backend-agnostic per the D2 binding ruling (the SESSION answers).

## DEC-62-* — for the maintainer

**ALL FOUR RULED (user, 2026-09-04): each item is decided AS ITS STATED
RECOMMENDATION** — pools+arena as the region vocabulary, the three-verb
set, the typed/hex/summary format trio with (b)/(c) as named growth
points, and stop-scoped pool indices. The option lists below are the
argument of record; D-MEM-1 is startable.

**DEC-62-1 — what "regions" means for the VM debuggee.**
(a) **The pools + the locals arena** (above) — that IS the task's memory,
enumerable safely from a stop.
(b) Also surface native `velo_region_t` somehow. Refused: there is no
native debugger to ask, and inventing one row of it here would be the
backend-divergence shape.
**Recommend (a).**

**DEC-62-2 — the verb set.**
(a) **`mem` / `stack [n]` / `dump <region> [index] [hex]`** (above) —
three verbs, summary-first, no collisions, gdb's `x` deliberately NOT
borrowed (it is address-based; this surface is task-relative and has no
addresses to spell).
(b) One `dump` verb with subcommands for everything. Fewer table rows,
worse discoverability; `help` output already lists verbs one per line.
(c) gdb's `x/FMT`. Rejected — address-based semantics do not transfer.
**Recommend (a).**

**DEC-62-3 — the v1 format set ("many kinds of outputs").**
(a) **Typed (default) + hex (opt-in word) + the `mem` summary** — three
formats, each pinned by transcript.
(b) Also raw-dump-to-file (`dump strings 3 > file` shape). Real value for
big tensors, but it crosses into the module-output/file-write story and
wants the iterator/file work's conventions; DEFER, recorded.
(c) Also JSON. D3 DAP's serialization will want this — defer to D3, where
it is load-bearing rather than a third pretty-printer.
**Recommend (a), with (b) and (c) recorded as the named growth points.**

**DEC-62-4 — pool-object identity across stops.**
(a) **Pool index, valid only within the current stop** — documented, cheap,
honest (a resume can recycle slots; the D0 registry-generation lesson says
so).
(b) Stable object ids via a generation counter. Real machinery for a
convenience v1 does not need.
**Recommend (a).**

## The slice ladder

- **D-MEM-1** — `mem` + `stack`: the accessor rows, the two verbs, the
  8KB/truncation rule, transcript pins (byte-exact `--debug` transcripts +
  VM unit cases, the D2 style) including a truncation pin (a deep stack
  must show the continuation line — the pin that keeps the cap honest).
- **D-MEM-2** — `dump` over the pools: enumeration + single-object typed
  rendering, the paging argument, per-pool pins (an array's dump must
  agree with `inspect`'s stats on the same object — a cross-verb
  consistency pin).
- **D-MEM-3** — the hex format + `dump arena hex`, reusing `hex_digit`/
  `esc_byte`; pins include a non-ASCII payload (the cp1252 lesson) and
  the byte-window bounds (first/last byte of the used extent, one past =
  refused).

Each slice is Sonnet-sized once ruled; the rounds' shared caution: the
accessor rows must appear in `naming-inventories.md`'s inventory conventions as the
debug module's rows already do, and every new `@case`/transcript is named
by a test (`cases_registered`).
