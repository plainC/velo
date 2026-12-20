<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo as an AI language (gitea #50) — the reviewed plan

## Current state (2026-10-10): PARTLY LANDED - umbrella plan for gitea #50; most tracks shipped, parts of the text are stale

Status: this is the REVIEWED PLAN umbrella (DEC-50-META / -GPU / -DEBUG /
-SCOPE, decided 2026-08-28), not a single slice. Per track:
- N1 symbolic dims (T4b): SHIPPED, 02848ce6.
- N3 elementwise fusion (T5): SHIPPED, 949d8fcd.
- D1 numerical guards (trap half): SHIPPED, d3259877. Underflow warnings NOT
  built (needs a runtime warning channel).
- D0 debugger core: COMPLETE (docs/debugger-core.md). D2 debug REPL: COMPLETE
  (docs/debugger-repl.md). D3 DAP server: S1-S5 landed, S6 unverified
  (docs/dap-design.md). NOTE: the text here says "NEXT: D3"; that is stale.
- EMB1-EMB5 reverse bridge: SHIPPED (EMB1 e0d90255, EMB2 1eabe20c, EMB3
  46730ce2, EMB4 b0fe3db9, EMB5 5a6b2fd9).
- Shell-in-velo slice 1 (`echo`) and slice 2 (`version`; `ps` via D0 slice 1,
  445394d4): SHIPPED. `proc` keeps its C body, named as the next port.
- N4 / T6 device story: T6-1 f45b396b, T6-2 2a218f0d, T6-3 0bc72e67, T6-4
  99cce766, DEC-T6-4-* ruled 2de564af ("T6 is complete"). Device MEMORY
  deliberately out of T6. Text in N4 was corrected by DEC-T6-1 (device is a
  property of the BLOCK, not a region kind).
- T7 autodiff: T7-1 797a1b63 .. T7-4 b680241f (tensor epic closed, gitea
  #49). Later tensor-macro epic (gitea #50, DEC-50-META) re-expressed @grad
  as macros: TM-S1 55276329 .. TM-S7 622855eb (C @grad deleted); design
  1d4b6aa8. This doc does not describe the TM epic.

Open DEC / residue:
- DEC-50-SCOPE declined items (revisitable): multi-GPU, MLIR/Triton, full
  dependent types, Rust-style ownership, time-travel debugging.
- "EMB leftovers (recorded, not built)" section; emitted symbol prefix item
  is marked SHIPPED.
- Underflow warning channel; T6 device memory; GPU delegation beyond CBLAS.

**Next slice reads:** pick the track: D-track -> "### N2" plus the track's own
doc; EMB/shell -> "## The EMB track" and "## The synced ladder" (shell-in-velo
slice 2 text); device -> "### N4" correction paragraph then
docs/tensor-design.md T6; declined items -> "## Declined, with reasons".


Gitea #50 asks what velo needs beyond the Tensor type (#49,
`docs/tensor-design.md`) to be a full AI language. This document is the
REVIEWED version of that issue: what velo already has, what is genuinely
new, what is declined, and how the new work slices into the existing #49
phase ladder. Four decisions were made by the maintainer on 2026-08-28
(DEC-50-META / -GPU / -DEBUG / -SCOPE, recorded inline). The delivery
principle is itself one of those decisions: **#50 is never a package** —
every item ships as a small, independently-deliverable slice interleaved
with the rest of the language queue.

## Already answered — say so before planning anything

A large fraction of the issue describes things velo has or has scheduled:

- **No garbage collector, no GC pauses**: velo never had a GC. Arenas,
  spawn-owned regions and refcounted tasks ARE the compile-time memory
  story. The issue's "needs a Rust ownership model" framing is wrong for
  this language — bolting borrowing onto the region/task model would be a
  parallel value model, the class the no-engine-drift rule forbids. The
  genuinely new part is extending regions to DEVICE memory (T6, below).
- **Pool/arena allocators**: `velo/arena.h` + the region pools are the
  "custom AI allocator" the issue asks for; T3's 64-aligned block rides
  them.
- **Zero-copy views**: T4's design verbatim. **Mixed-precision storage**:
  T2, shipped, bit-exact F16/BF16 with convert-on-access. **Shapes in
  types**: T1 (const generics) shipped; T4 carries the shape lists.
- **Constant folding**: the one constant evaluator (the #44 slice-0
  machinery) folds at compile time; graph-level folding waits for a graph
  (see autodiff).
- **C interop without overhead**: `@extern` (libffi on the VM, direct
  calls natively) shipped. Python interop: through the C seam when a
  consumer appears; no dedicated machinery is planned.
- **REPL**: the shell, `eval`, and `.velosh` exist; the shell-in-velo
  rewrite (below) is where interactive AI development lands.
- **Async prefetch / double buffering**: the issue treats this as
  compiler magic. Velo's coroutines and channels already EXPRESS it as
  ordinary code — a producer task prefetching batch N+1 while a consumer
  computes batch N. This is a strength to demonstrate (an example/bench
  program), not a feature to build. **DEMONSTRATED:
  `examples/double_buffer.velo`** — a producer held exactly one batch
  ahead by a `Chan(1)`, running identically on both backends, and it
  needed no language change at all (bounded channels and the send park
  shipped with the `close(ch)` arc, `docs/channel-lifetime.md` 3b). Note
  what its test row pins: the **interleave**, not the total. An unbounded
  channel produces the same sum with the producer running to completion
  first, so a value assertion cannot see backpressure — the same blind
  spot backlog #52 measured. The system row
  (`lang_example_double_buffer`) matches one ordered regex over the whole
  output for that reason.

## Genuinely new — ranked by leverage, sliced

### N1 — Symbolic dimensions (T4b, directly after T4) *(SHIPPED)*
The issue's "dependent types" section, de-mystified: `matmul(A:
Tensor[F32, [M, K]], B: Tensor[F32, [K, N]])` where the dims are not
written at the call but checked for AGREEMENT — unification over
dimension variables, no solver, no value-arithmetic proofs. This is
backlog #73's original headline case and the highest-value type-system
item in #50. It rides T1's parameter machinery. Full dependent types are
declined (DEC-50-SCOPE); the #44 posture holds — runtime checks are the
semantics, a solver is a later optimization.

**SHIPPED 2026-08-29** (`docs/tensor-design.md`'s T4b section,
`docs/lang/README.md`'s *Symbolic dimensions*, `examples/matmul.velo`).
Three things are worth carrying forward from it. The dimensions are
compile-time facts, not run-time ones — the issue's framing said
"unknown at compile time", and what actually pays is that they are known
but not WRITTEN: the caller stops spelling a shape the argument already
carries, and the agreement check is a compile error. The bracket became
OPTIONAL rather than partial, so every T1 spelling still compiles and
the inferred and explicit forms are one clone. And the unification is a
walk over two shape vectors — the reason the epic started at const
generics rather than at a solver is that this is all #73's headline case
ever needed.

### N2 — The D-track: the AI debugger, smallest pieces first (DEC-50-DEBUG)
- **D1 — numerical guards** (right after T3): a trap mode that faults on
  NaN/Inf produced into an Array/Tensor, plus underflow warnings. Rides
  the fault seam directly: T2b's fault positions plus the parameterized
  fault builtin give "which operation, which line" for free. Runtime and
  compiler work only — independent of any shell.

  **THE TRAP HALF SHIPPED 2026-08-29** (`velo.set_trap_numeric_enabled` /
  `trap_numeric_enabled`; `include/velo/lang/trap.h`, `docs/lang/README.md`'s
  *Numerical guards*). It is the proof the slice was chosen to be: the
  whole feature is ONE named predicate read at ONE site per backend — the
  float element store — and everything else came from seams already
  standing. The position is T2b's, unchanged; the fault edge is the one
  every index violation already uses; the toggle is the DEFERRED gate's
  shape, row for row. No new subsystem, and the D-track's claim that it
  rides existing seams is now measured rather than asserted: disarmed it
  costs **0.107 ns per float store** (`-O2`, 5.0 x 10^8 stores; ~26 % of a
  store-only loop — the worst case; in real kernels it AMORTIZES, one
  guarded store per K inner-loop FMAs, indistinguishable at 120x120x12), and the int
  path and every read cost nothing at all.

  Two things are worth carrying forward. The guard is keyed on the
  dtype's CLASS, which is selected at one site per backend — so "the int
  path has no branch" is unrepresentable rather than checked, and
  deliberately has no behavioural pin, because no integer value is
  non-finite (planting the guard on the integer path leaves the whole
  suite green — measured). And the native side needed its OWN error code
  (`VELO_ERROR_TRAP_NUMERIC`): natively a fault carries a code and a
  position and no message, so reusing the generic runtime code would make
  "a NaN reached your tensor" indistinguishable from an out-of-range
  index. The code agreement between backends needed its own driver to
  pin, since every existing harness flattens a fault to `E` or to a
  position.

  **UNDERFLOW WARNINGS ARE NOT BUILT, and are recorded here rather than
  half-shipped.** A nonzero that narrows to zero in `F16`/`BF16` — and its
  sibling, a finite value that OVERFLOWS a format to Inf — is a statement
  about the FORMAT's range, not about a broken value, so it wants a
  *warning* channel: a program should keep running and be told. Velo has
  no runtime warning channel at all today (the three diag severities are
  compile-time), and designing one is its own slice — where the warnings
  go, how they are rate-limited when a kernel produces millions, and
  whether they carry a position the way a fault does. The trap
  deliberately keys on the value BEING STORED, before narrowing, so that
  it never half-answers that question.

**THE REST OF THE D-TRACK IS ONE THING WITH TWO FACES, AND IT IS WRITTEN
IN VELO.** The order below is the reviewed one (2026-08-29). What changed
from the first draft is that D2 and D3 stopped being two independent
items: a tensor-stats command and a DAP server both need the same thing
underneath — a way to stop a running program, look at it, and continue —
and building either one first without that layer means building it twice.

- **D0 — the debugger CORE** (VM hooks: breakpoints, pause/step,
  state inspection). The prerequisite for both faces, and the only part
  that is C: the VM has to be able to stop at a position, hand out a
  frame's locals, and resume. Nothing above it is a protocol yet, and
  nothing about it is AI-specific — a breakpoint is a breakpoint.
  **DESIGNED AND RULED (2026-08-30): `docs/debugger-core.md` is the
  design of record** — eight DEC-D0-* rulings and four implementation
  slices (enumeration -> stop/continue -> step -> locals). Headlines:
  pause parks on a debugger-owned future (no new runtime machinery, the
  cancel set already covers it); breakpoints ride the unconditional
  position table via bytecode patching (zero steady-state cost, vs a
  measured 2-5% for a loop-top gate); v1 is honestly VM-only; a paused
  task's Domain deadline blows on resume, documented.
  **SLICE 1 SHIPPED (the task-enumeration surface):**
  `include/velo/debug.h`'s `velo_debug_tasks_*` cursor over the existing
  scheduler report protocol, the `debug` stdlib module over it
  (thirteen `@native` rows), a per-thread command-context slot for
  `num_schedulers`, and — the pin — a velo-written `ps` whose output is
  byte-identical to the C body it retired. The fence held: no name
  column (DEC-D0-ENUM (c)).
  **SLICE 2 SHIPPED (VM stop and continue):**
  `include/velo/lang/vmdebug.h`'s session — `VELO_OP_BREAK` patched over
  an instruction the position table resolves from `path:line`, a
  `VM_OUTCOME_PAUSE` parked on a debugger-owned future, and a continue
  that fulfils it — plus a debug CONTROLLER task in the debuggee's own
  engine, which is both DEC-D0-ATTACH (a) and the thing that stops a
  pairless engine tearing down under a paused task. Three findings the
  design did not have: the set-time no-park fence cannot be complete (a
  helper called from `__str__` is breakable but un-pausable, so the
  run-time belt is the load-bearing half — removing it segfaults); a VM
  task registers ON DEMAND, so the design's own noun needed the session
  to hold the debuggee's registration or every id read 0; and
  un-patching under a stopped task would swallow its next stop, so
  `break_clear_all` refuses while one is stopped. A fourth came out of
  the review: abandoning a stopped task used to report SUCCESS with a
  result the program never computed, so a run whose engine stops with a
  task still paused now FAILS (the latch had to live on the SESSION —
  keyed on the task it condemned correct runs, because "resume, then
  clear" un-patches the site before the woken task gets there). ONE
  OPEN DEFECT, recorded not worked around: abandoning a stopped task
  inside a `with Domain()` is unsafe — a nursery-owned registration
  outlives the run and teardown double-releases the owner; force-clearing
  it trades that for a 67 KB leak of the abandoned child's VM state. It
  needs the same ruling `docs/async-terminate.md` gives the give-up
  edge. VM-only, C API only —
  a velo binding would be the `debug` module's first backend-dependent
  row, and belongs with D2.
  **SLICE 3 SHIPPED (step by statement):** `velo_lang_debug_step(id, kind)`
  with INTO / OVER / OUT, riding the SAME `VELO_OP_BREAK` patch and the same
  future park — no loop-top flag, no new opcode, no new outcome, one changed
  call site in the VM. The three kinds differ only in a frame-count
  comparison; what a step patches is every statement row of every function in
  the program, because the sketch's "the current chunk" cannot catch a callee
  (INTO) or a caller (OUT). Two findings the design did not have: the sketch's
  "un-patch on the next stop" un-patches UNDER a stopped task by construction,
  which is exactly the swallowed-stop hazard slice 2's `break_clear_all`
  refuses for — so step sites stay patched until detach, trading throughput
  (every statement dispatches through the BREAK arm for the rest of the
  session) for correctness; and once every statement is patched, a NEW
  breakpoint cannot own its site, so it shadows the step site and is
  recognised by `(chunk, at)` instead. A step landing on a breakpoint reports
  BREAKPOINT — the stop's new `reason` column is how a debugger tells them
  apart. Measured edges, pinned not filtered: a `return` lands in the caller,
  an OUT at the entry depth never lands and the program finishes, and an
  `if`/`else` visits its own line twice.
  **SLICE 4 SHIPPED (locals debug info) — AND WITH IT D0 IS COMPLETE:**
  every chunk carries `{name, len, first_defined_at, type}` per local slot,
  always (DEC-D0-DEBUGINFO (a)), and nine accessors read a stopped frame's
  slots — name, in-scope-yet, static type, and the fixed scalar value columns
  DEC-D0-VALUE (b) names. The table REPLACED `num_locals` and the compiler's
  own name array rather than sitting beside them: both were the same rows, and
  two spellings of one count is a drift waiting to happen. Four findings the
  design did not have, all measured: the visibility comparison must be STRICT
  or a caller's `a = f()` reads as already bound while the debugger sits inside
  `f` (the `CALL`'s resume point IS the `STORE` the row names); a row of 0 is
  its own category, since no body binding can be created before the body's
  first instruction (swept, then asserted); a pc comparison is FORWARD-ONLY, so
  a variable bound inside a loop body read as not-yet-defined on every later
  iteration while holding the previous one's value — the answer has to be about
  the SLOT, not the control flow that reached it; and a single `for` variable
  has no AST node to hang a type on, so
  the checker records the element type on the FOR node itself (PROVEN inert for
  codegen — emitted C byte-identical across all 168 examples plus apps-velo,
  modules and the stdlib); and a first `x = e` binding is never stamped by the
  checker, which took static-type coverage of named slots from 88.2 % to
  98.4 % once the initializer's type was used as the fallback. Cost, measured
  not estimated: 1,602 slots over the whole example corpus = 38 KB, a third of
  the position table that was already unconditional — and the table is trimmed
  to its used rows at the end of each compile, because the doubling growth was
  holding 96 KB to state 38. Fences held — no velo
  binding (D2 owns the verb set), no tensor statistics (D2 owns those too; this
  slice delivers the `Array[F32]` static type they will be asked for), no
  codegen change. Slice 2's OPEN DEFECT is unchanged.
  `docs/debugger-core.md` §7 carries what landed, how each slice deviated
  from the sketch, and what D2 will find missing.
- **D2 — the debug REPL, through the SHELL-IN-VELO rewrite.** The core's
  **first consumer**, and it is a velo program: shell slices land beside
  the language work (never a big-bang replacement), and the debug REPL is
  one of them. D2's tensor inspection — `inspect`-style stats
  (min/max/mean/NaN count), ANSI histograms — rides there rather than in
  the C shell's command table, which is what stops it being written
  twice and what makes it dogfood the tensor surface from a real velo
  application. CLI-FIRST STANDS: a debugger you can drive from a terminal
  is the one that gets used while the language is being built.

  **DESIGN ROUND DONE (2026-08-30): `docs/debugger-repl.md`** — six slices
  and eight `DEC-D2-*` questions, none of them ruled yet. Three census
  findings reshape the plan and are worth having here: there is **no way to
  run a velo program as a task in an existing engine** (every entry boots its
  own engine and blocks), a **velo shell command can never own a prompt**
  (a command's synchronous `run` seam refuses a task that parks, so velo's
  parking `stdin()` is unreachable there) — which makes the velo REPL a **line handler** driven
  by C, exactly the shape `echo`/`ps` already are — and a **VM-only `@native`
  row is not expressible**, which retires D0's "the binding would be
  backend-dependent" fence as keyed on the wrong axis. v1 is
  `velo --debug prog.velo` with the REPL driven from the controller's poll
  hook (DEC-D0-ATTACH (a), already built); the shell arm is a later slice
  because the forked server has no terminal and its frames carry no type.

  **ALL EIGHT `DEC-D2-*` RULED 2026-08-30, and SLICES 1-5 SHIPPED.**
  `velo --debug prog.velo` works: a `dbg> ` prompt before the program starts
  (where breakpoints are set) and at every stop, with `break` / `continue` /
  `where` / `locals` / `print` / `quit` / `help` written in velo
  (`modules/dbg/dbg.velo`) over FIFTY new `debug` rows — ordinary
  `@native` over the process-global session, DEC-D2-BINDING (c), so the two
  backends cannot disagree. Two findings are worth having here because they
  bound what the surface can be: the pre-run prompt has to be the **`arm`
  hook**, since a poll that returns true merely yields and the debuggee runs
  beside the prompt (measured); and **an `@native` row could not return a
  dynamic `str`** — a row's C function got no arena, so it could only alias
  storage it owns while the VM's arm returns a pooled copy, which is a backend
  divergence. S1 read names and string values a byte at a time because of it
  and named the root fix; **S3 did the fix**: the call emitter now hands a
  `VELO_NAT_RET_STR` row's C function `velo__arena`, exactly as it already did
  for a str-returning `@extern` wrapper, so such a row mints on both sides and
  neither aliases. `quit` kills the debuggee and REFUSES over a stopped task
  the program spawned, which is DEC-D2-ABANDON-POLICY (c) with (a) as the
  fallback: it routes around D0's OPEN DEFECT rather than answering
  DEC-D0-ABANDON. S2 added the three STEP verbs — `step` (`s`) into a call, `next`
  (`n`) over one, `finish` (`fin`) out to the caller — over three rows that
  share one C core, and pinned the two edges a REPL meets rather than a core:
  a `finish` at the ENTRY depth is accepted, never lands, and the program runs
  to completion (the driver's existing `debuggee_alive` arm is what makes that
  an exit rather than a hang), and a BREAKPOINT outranks a coincident step in
  the stop banner `where` prints. S3 added the FRAME verbs — `backtrace` (`bt`)
  and `frame` (`f`) — behind DEC-D2-FRAMES (a), which pulled two accessors
  forward from D3 (`velo_lang_debug_frame_name`, `_frame_position`) over data
  the chunk already carries. Three things ride with them: a frame is no longer
  anonymous, `frame <n>` SELECTS (so `locals` and `print` follow it, and every
  resume reselects the innermost frame, as gdb does), and an OUTER frame is
  positioned at its CALL rather than at the statement after it — a frame's
  saved `pc` is its resume point. Frame 0 stays the ENTRY body, the numbering
  D0 fixed, so `bt` prints most-recent-call-last. S4 added `inspect <name>`
  (`i`) — DEC-D2-STATS (a)'s five columns beside the format and the shape, over
  a `velo_lang_array_stats` in `array.c` that walks the block ONCE through the
  strided odometer every kernel already shares, so a VIEW is summarised over
  its OWN elements. It carries the D-track's first tensor-shaped finding:
  **the pin the design named for it does not work.** A TRANSPOSED view visits
  the same element set as its base, and four of the five statistics do not
  depend on order — measured, a flat scan reports base and transpose both
  correct — so what discriminates is a SLICE OF the transpose, i.e. a COLUMN,
  whose elements are a stride apart. NaNs are excluded from the range and the
  mean and COUNTED beside them (an all-NaN block reports `nan` in all three,
  and an integer format reports 0 NaNs as a statement about the encoding); an
  INFINITY is not excluded, because it is an ordering extreme. The histogram
  `docs/ai-language-design.md` asks for stays velo-side work over a bucket
  accessor — the split that keeps data in C and presentation in velo.
  S5 added the DEBUGGEE PICKER — `tasks` and `target [<id> | default]` — which
  is the first slice where the REPL debugs something other than the entry task,
  and it is the honest fix S1 recorded as owing: a breakpoint stops only a
  TARGET task, so one on a line only a spawned task reaches was installed and
  silently never hit, with nothing a user could do about it. Two findings.
  **"Reuses the shipped slice-1 cursor unchanged" is true of the rows and false
  of the caller**: the cursor answers per SCHEDULER and nothing inside a
  `velo --debug` line could name one — `num_schedulers()` reports what a shell
  DISPATCHER installed and is 0 there — so the session now records the
  scheduler its controller was queued on and hands it over as
  `debug.debuggee_scheduler()`. Recorded rather than derived, because reading
  the entry task's home bits would dereference a header this session only
  COMPARES and `velo_scheduler_self()` would answer about the calling thread,
  which is the debuggee's only until S6 moves it. **And a target id is checked
  for being an id, not for naming a live task** — the first spelling checked the
  registry and was measured wrong twice: the debuggee's other tasks keep running
  while the prompt is up (a `tasks` listing was already stale one line later),
  and a spawned child does not exist at all at the pre-run prompt, which is the
  only moment its target can be set before it reaches a breakpoint. The verb
  takes ONE id because a v1 session stops one task; the C surface keeps the SET
  DEC-D0-SCOPE reserved for a v2 subtree pause. Two smaller things ride along:
  the D-track's first EMITTER finding — two checked-in generated modules cannot
  define a task of the same name, because a bodied helper is emitted with
  external linkage as `velo_user_<name>` with no module namespacing (a link
  error between `dbg.gen.c` and `ps.gen.c` over `rjust`; wants an issue) — and
  `quit`'s spawned-task refusal, whose "costs a user nothing they can reach"
  justification this slice retires rather than leaves standing.
  S6 CLOSES THE EPIC — `dbg` is a shell command, over a debuggee on its own
  OS thread inside the shell server. DEC-D2-TOPOLOGY (b), and it is a SECOND
  DRIVER rather than a rewrite: `modules/dbg/dbg.velo` and its fifty rows are
  unchanged, and `modules/dbg/dbg.gen.c` was not even regenerated — which is
  what the ruling's (a)-then-(b) ordering was for. Every session operation is
  marshalled onto the debuggee's thread through the controller's poll hook (the
  report protocol's one-slot handshake, for its reason: the session is
  unsynchronised process-global state and only that hook may touch it), and the
  reply is the bytes the hook captured — the program's own `print` included,
  since both cross one per-thread stream. Three findings.
  **A line that leaves the prompt has to DEFER its reply**: answering `continue`
  the moment it is latched sends an empty frame, and the transcript is one
  command behind itself for the rest of the session — so the request is held
  and completed at the next stop, at the end of the run, or at a settle
  deadline. **A LOST CLIENT NOW RUNS `exit`**: the shell server requested a
  process-global shutdown on disconnect with nothing given a chance to run, and
  that flag stops the debuggee's engine mid-stop — the abandon defect arriving
  from a new direction — so the disconnect path dispatches the table's own
  `exit`, which keeps the shell layer command-agnostic and winds the debuggee
  down first. **And the D-track's second CORE finding**: `velo_file_read_all`
  boots a private scheduler and ATTACHES it to the calling thread, so its
  teardown left a shell core with no scheduler at all — a crash a long way from
  the read. Fixed at both ends (the load moved to the debuggee's thread; the
  read restores the caller's binding), and found only because a pin that
  asserted the ABSENCE of a warning was strengthened with a POSITIVE marker: a
  crashing server had been satisfying it.
  `docs/debugger-repl.md` §7 S1-S6 carry what landed and every deviation, and
  its closing note records D2 as COMPLETE.
  NEXT: D3 (the DAP server, written in velo).
- **D3 — a DAP server, WRITTEN IN VELO.** The core's **second** consumer,
  and that is the argument for it existing at all: this project
  generalizes when a second consumer appears, not before, and a protocol
  is no exception — D0's shape is designed against the REPL, and DAP is
  what tells us which parts of it were REPL-specific. One server then
  serves the CLI, VS Code and everything else.

  **DAP is JSON over stdio or a socket, and velo has one of those two
  halves.** The sockets are there: `connect` / `listen` / `accept` /
  `sock_send` / `sock_recv` are language builtins on both backends
  (`src/velo/lang/native.c`, gated in `codegen_gate.c`), POSIX-only —
  `velo_ipc` is stubbed on Windows, so a Windows DAP server would need
  that filled in first. **JSON is NOT there at the language level.**
  `velo/formats/json.h` is a C-runtime coroutine parser in `velo_lib`;
  no stdlib module, builtin or `@extern` binding exposes it to a velo
  program. So D3's first cost is a velo-level JSON layer — a stdlib
  module over the existing parser, or a native one — and it is recorded
  here as a prerequisite rather than discovered during the slice.
  Gradient watchpoints belong to whichever phase gives velo a tape (T7).
  Time-travel debugging and GPU-state sync: declined for now
  (DEC-50-SCOPE).

**WRITING THE DEBUGGER IN VELO IS THE POINT, NOT A FLOURISH.** It gives
the language a demanding consumer that improves it as it goes — the same
bargain `apps-velo/` already pays off in miniature. A debugger needs
sockets, JSON, string handling, sum types over protocol messages and
long-lived tasks; every rough edge it hits is a rough edge a user would
have hit later, found by us first. It also forces the reverse bridge into
existence, which is the EMB track below: a velo-written debugger has to
be callable from, and shipped with, the C host.

### N3 — Elementwise fusion at the emitter (inside T5) *(SHIPPED)*
The issue's graph-compiler section (fusion, CSE, DCE, rematerialization,
kernel scheduling) assumes an MLIR-shaped architecture velo does not have
and will not adopt (DEC-50-SCOPE — an engine fork). The payoff case —
fusing `relu(a * b + c)` chains into ONE loop so intermediates never
touch memory — is a TREE-level emitter transform over T4 tensor
expressions and lives in T5 with the kernels. Surface: a compiler-owned
attribute (`@fused`-class) per DEC-50-META — a g_attrs row plus the T5
pass, hygiene guaranteed by the compiler. **Full user-space comptime
metaprogramming is NOT declined: it moved to the GENERAL language
roadmap as its own future epic** — desired for the language at large,
decoupled from the AI track, and when it lands the compiler-owned
transforms become its worked examples. Graph-level optimization
(rematerialization/checkpointing, CSE over a graph, kernel scheduling)
is recorded under T7: the "graph" only exists once a tape does.

**SHIPPED 2026-08-29** (`docs/tensor-design.md`'s T5 section,
`docs/lang/README.md`'s *Elementwise fusion*,
`examples/tensor_kernels.velo`). Three things are worth carrying forward.

**`@fused` WAS NOT BUILT, and that is the result rather than a
shortfall.** Automatic fusion covers the payoff case with zero new
surface — measured at `-O2` on a 1024x1024 `F32` `(a*b + c).relu()` run 30
times: 0.06 s and 137 MB peak against 0.33 s and 383 MB for the same
chain written one statement at a time, 5.5x faster and 2.8x less memory.
DEC-50-META says the compiler owns the transform; a compiler that owns it
and also asks the user to request it owns nothing. The attribute is
therefore recorded as the ESCAPE HATCH for when automatic fusion chooses
wrong, to be added when a case shows that it does — not ahead of one.

**THE D-TRACK AND THE FUSION PASS INTERSECT, and the intersection is a
semantics requirement rather than an optimization detail.** D1's guard
traps values stored into a tensor. WHILE THE GUARD IS ARMED, the VM does
not fuse either (gitea #50's tensor-fp fix gave it the identical
disarmed-vs-armed choice native's own guard makes, `docs/tensor-design.md`'s
T5 section has the fix), so it materialises `a * b` and traps on a
non-finite product even when the chain's final value is finite (`relu(-Inf)`
is `+0.0`). A fused loop storing only the final value would not — a silent
backend divergence in the one feature that exists to catch silent numerical
wrongness. The answer is that an ARMED guard runs the unfused arm on both
backends, which is literally the code the unfused emitter/compile produces
rather than an imitation of it; the alternative, checking each intermediate
inside the fused loop, was
refused because it changes WHICH non-finite value is found first (the VM
finishes every element of one operation before starting the next; a fused
loop interleaves them) and because a relaxed atomic load per element per
intermediate is what the vectoriser stumbles on. Two teeth checks pin it:
removing the guard makes the VM fault where the native binary returns
success.

**A VALUE ASSERTION CANNOT SEE FUSION, by construction.** The fused and
unfused forms are value-identical — that IS the transform — so with the
pass neutered every number in the suite stays green. The evidence has to
be structural: an emitted-C pin on the fusion guard, whose absence means
the chain was lowered as three kernel calls with two intermediate blocks.
Any future compiler-owned transform in this shape needs the same kind of
pin, and needs it written before the transform is believed.

**SIMD on CPU stays the C compiler's vectorizer** (T5 v1 as planned); an
intrinsics arm behind the bitops-style dispatch discipline waits on a
measured case. **GGML delegation is unchanged and unstarted** — the
pure-C core shipped here is its specification, and the delegation is
T6-adjacent work under `--link-libs` with skip-77 gates. **Division on
tensors is deferred** with its own reason: velo's scalar `/` faults on a
zero divisor, and "which element divided by zero" wants its own answer.

### N4 — Heterogeneous memory as typed regions (inside T6)
The issue's best structural idea: device placement in the TYPE, so a CPU
read of a GPU tensor is a compile error and transfers are explicit
operations. Velo's shape for this is the region model — a device is a
region kind; T6's device tag is the type-level half. GPU EXECUTION is
delegation-first (DEC-50-GPU): GGML or similar under `--link-libs` with
the pure-C fallback and skip-77 gates — the sqlite3 posture, exactly as
T5 already plans — with device-typed tensors routing to delegated
kernels. A native CUDA emission arm is far-horizon and recorded, not
planned. SIMD on CPU: the C compiler's vectorizer first (T5 v1), an
intrinsics arm behind the bitops-style dispatch discipline only when a
measured case demands it.

**THE T6 CENSUS (2026-09-03) RETIRED THE "REGION KIND" FRAMING ABOVE —
DEC-T6-1 RULED (a), user 2026-09-03: device is a property of the BLOCK,
and this paragraph is the correction** — see `docs/tensor-design.md`'s T6
section, which carries the census, the slice ladder and the full DEC-T6-*
list. In short: a region is `velo_arena_t` plus a three-state field
(`src/velo/core/region.c:37-40`), the arena's chunk header is interleaved with
its payload (`src/velo/core/arena.c:31`), regions are a native-backend
mechanism the VM never adopts (`region_pool.h:44-46`), and a tensor cannot
enter a crossing on either backend at all (`vm.c:1413`, `typecheck.c:3027`).
So device placement in the TYPE — the half of this paragraph the census
CONFIRMS — most likely attaches to the storage BLOCK rather than to a region
kind. The census also finds that the delegation half can be built today and
the device-memory half cannot (no device backend, and no per-block destructor
on either side), which is why the ladder there puts delegation first and
leaves device MEMORY out of T6.

## The EMB track — the missing reverse bridge (gitea #6)

The track is filed as **gitea #6, "Meta: better handling of generated C
and cmake integrated build environment"** — EMB1 and EMB2 below are its
shipped halves; EMB3, EMB4 and EMB5 have since shipped too, and what is
left is the leftovers list below rather than a numbered slice.

**VELO CALLS C; C CANNOT CALL VELO.** `@extern` shipped one direction of
the bridge (libffi on the VM, direct calls natively) and the C backend
already emits ISO C11 for a whole program — but what it emits is a
PROGRAM, with a driver `main`, and there is no way to take a velo task
and hand it to a C caller as an ordinary library function. Every
consumer of velo is therefore a velo program run by the `velo` binary.
That is the gap the D-track walks straight into: a debugger written in
velo has to be *shipped with* and *called from* the C host, and so will
every velo-written shell command after it.

This track is not AI-specific and does not belong to #50's ladder except
by scheduling. It is recorded here because the D-track is what made it
urgent, and because the three slices are small and ordered.

- **EMB1 — `--emit-lib`. SHIPPED.** The same emitter, minus the driver
  `main`, plus a generated `.h`. Which tasks appear in that header is
  declared: an `@export` decorator, which is **a `g_attrs` row and
  nothing else** per the attribute recipe — no grammar change. v1
  signatures are the **extern-scalar whitelist, REUSED**:
  `velo_lang_extern_scalar_ctype` is already the one copy of "which velo
  types are C scalars at a boundary", shared by the checker, the VM's
  marshaling and the native reclaim gate, and reusing it is what makes
  the gate's belief and the generated header's ABI unable to drift.
  Everything else — a str, a list, a struct, a task value, a tensor — is
  refused with a named diagnostic, exactly as `@extern` refuses them.
  The refusals were the slice's real content; the emission was a
  subtraction. Surface and worked example: `docs/lang/README.md`,
  *`@export` — velo code callable FROM C*.

  Three things the slice DECIDED, none of which the plan had settled:

  - **The boot factored to nothing engine-shaped.** The driver's boot is
    calloc + task-header init + `velo_cg_run_task` (scheduler, worker,
    one-core engine, tick loop), and a SYNC export needs none of it: the
    exported task lowers to an ordinary C function, so the host's own
    thread runs the body. `<stem>_init`/`<stem>_fini` therefore own only
    what was a MEMBER of the driver's entry-task struct — the arena and
    the pools — and deliberately never call `velo_init`, which resets the
    scheduler id space and would stamp on a host that already runs an
    engine. Each call brackets its own arena mark/rewind inside the
    library arena, which is safe for exactly the reason the whitelist is
    scalar-only: nothing escapes.
  - **A fault crosses as an out-parameter**, `velo_export_err_t *`
    (`velo/lang/cgexport.h`), on every exported function including one
    that cannot fault — so the ABI does not move when a body gains an
    index expression. Not an errno-style latch: the fault seam is
    per-call while its position is a thread-local slot, so a global
    would make two hosts share one report.
  - **A library has no entry point.** The entry rule INVERTS rather than
    disappearing: `--emit-c` needs a `main` because the driver hardcodes
    `velo_user_main_run`; `--emit-lib` refuses one, and refuses a
    program with no `@export`.

  Left for EMB2+ and recorded rather than smuggled: a `str` (or any
  by-reference value) crossing, which needs the ownership decision; a
  `name=` override on `@export`; exporting a task reached through an
  import, or a named generic INSTANTIATION; a per-thread library context
  (the surface is single-threaded by construction today); and exporting
  an ASYNC entry point, which wants the host to own an engine loop.
- **EMB2 — `velo_add_library()`. SHIPPED.** `cmake/VeloLibrary.cmake`:
  `velo_add_library(<target> <source.velo> [HEADER <path>] [LINK_LIBS
  <lib>...])` emits at build time, compiles the generated unit into a
  static library, and publishes the generated header's directory and the
  velo runtime as usage requirements — a host writes
  `target_link_libraries(app <target>)` and one `#include`. Nothing about
  it is clever, and that was the requirement.

  What the slice actually decided:
  - **ONE SOURCE PER TARGET**, not the set the plan asked for.
    `--emit-lib` compiles one module: the stem is the C symbol prefix and
    the header's identity, so several sources per target needs a rule for
    which prefix wins — a decision EMB1 did not make.
  - **`--link-libs` IS EXPLICIT, not discovered.** Reading it means
    RUNNING velo at CONFIGURE time, and in-tree the compiler's path is a
    build-time generator expression no `execute_process` can resolve. The
    only way to have it is an out-of-tree-only second code path, i.e. one
    behaviour in two spellings — so `LINK_LIBS` names them instead.
  - **BUILD-TREE-FIRST.** In-tree the `velo`/`velo_lang` targets are in
    scope; out of tree, three cache variables name the build tree. An
    installed `find_package(velo)` is the follow-up, and it is a decision
    about what velo INSTALLS rather than about this function.
  - **The link set was CENSUSED, not guessed**: every `examples/*.velo`
    compiled to an object leaves 95 undefined `velo_*` symbols across all
    three libraries, so the target links `velo_lang` (which brings
    `velo_lib` and `velo_core`) — the same set EMB1's test has linked
    since it landed.
  - **The emit step runs no shell**, so it cross-compiles: verified under
    the MinGW toolchain with a native `VELO_EXECUTABLE`, and the
    resulting `host.exe` prints under wine what the Linux binary prints.

  Pinned by `tools/cmake_lib_gate.sh` (ctest `velo_cmake_library`), which
  configures, builds and RUNS a standalone sample project
  (`tests/cmake_lib/`) against the build tree; `tests/integration`'s
  `test_lang_emit_lib` is the in-tree arm and now calls the function
  rather than hand-rolling it.
- **EMB3 — a velo-SOURCED module. SHIPPED.** `velo --emit-module` emits
  what `--emit-c` emits plus a `VELO_MODULE` manifest whose one task
  factory mints the program's entry task, so a velo-written module is
  `dlopen`-able by the loader that already exists (`docs/modules.md`)
  **and** statically linkable — both arms landed, and both were proven
  end to end. **THIS IS THE SLICE THAT MAKES THE SHELL REWRITE
  INCREMENTAL**: the C shell dispatches against a caller-supplied
  command table and names no concrete command, and a velo-written
  command now joins that table with one row and a four-line thunk. D2's
  debug REPL is then a module like any other. Surface and worked
  example: `docs/modules.md`.

  What the slice DECIDED, none of which the plan had settled:

  - **NO NEW MARKER, and that is the finding rather than a shortcut.**
    The plan expected an attribute. The census says the two candidate
    contracts do not unify — `@export` means a SYNC C FUNCTION over the
    extern-scalar whitelist, while a module task is a TASK minted for an
    engine with a string argument — so reuse was out; but a new `g_attrs`
    row would have been a second spelling of a rule the file already
    carries. **The module's task is `main`**: the ENTRY RULE, reused, and
    the module's identity is the file's stem, which is the decision EMB2
    already made for `--emit-lib`'s symbol prefix. The payoff is that a
    module stays an ordinary runnable velo program — `velo vhello.velo`
    prints what the command prints — so nothing in it works only once
    packaged. A `@module[name=…, version=…]` decorator belongs in the
    same bucket as the two leftovers below, and needs the same naming
    ruling.
  - **THE FACTORY IS THE DRIVER'S BOOT MINUS ITS LAST STEP, and nothing
    in the engine had to move.** Probed before a line was written: a
    hand-written factory over an *unmodified* `--emit-c` unit minted, ran
    and freed cleanly under LSan on a host-owned engine — for a sync
    entry AND an async one. The driver's `calloc` + header init + READY
    is exactly what `velo_module_task_fn_t` owes; its fourth step
    (`velo_cg_run_task`: a scheduler, a worker, an engine, a tick loop)
    is precisely what a module must NOT do, because the caller's engine
    is the one that runs it.
  - **v1 REFUSES AN ASYNC `main`** — not because the factory cannot mint
    one (it can, and the spike did) but because a manifest carries a
    factory and **no completion or result channel**, so nothing a v1
    consumer holds could see such a task finish. That same missing
    channel is what keeps the shell's `spawn`/`poll_result` job arm out
    of v1: `poll_result` must return NULL until done and then a string
    the task owns. One follow-up, not two.
  - **THE IN-TREE STATIC ARM IS A BOOTSTRAP CYCLE.** `VELO_MODULES`
    links a module into the `velo` binary, and a velo-written module has
    to be emitted BY that binary — CMake detects the strongly-connected
    component and will not generate. It is a property of THIS tree only
    (a downstream host's compiler is a different binary; a plugin has no
    link edge), so the refusal names the three ways out, one of which —
    `-DVELO_EXECUTABLE=<a velo built earlier>` — makes the in-tree static
    arm genuinely work and was verified doing so.
  - **THE SHELL NEEDED NO CHANGE.** `velo_shell_command_t::spawn` and
    `velo_module_task_fn_t` are already the same signature; the only
    missing piece was a SYNCHRONOUS entry, since `run` is the arm every
    dispatcher calls and `velo_shell_run_script` has no engine at all.
    That piece is `velo_apps_module_command_run` in the APPS layer, where
    the command set lives — so "can a module command join the table?" was
    a table-entry question after all, which is what the shell being
    command-agnostic was supposed to buy.

  Left for later and recorded rather than smuggled: typed factory
  arguments (the `const char *args` is accepted and dropped); more than
  one task per module (which needs the entry-task emission generalised
  from `main` to N declared entries); and the async/completion pair
  above. The fourth item — a command whose output reaches the
  dispatcher's `FILE *out` rather than stdout — is EMB4, below.

- **EMB4 — module output reaches the C caller. SHIPPED.** A velo-written
  command's `print` now writes to the `FILE *out` its handler was given.
  `velo_apps_module_command_run` installs that stream as the calling
  thread's **print stream** (`velo/lang/print_stream.h`) around
  `velo_task_drive` and restores the previous one; the C backend's
  emitted `fwrite`/`fprintf` and the VM's print opcode both resolve their
  stream there. Surface and the four pinned properties:
  `docs/modules.md`.

  **WHY IT GATES THE SHELL TRACK.** "A shell command" and "text on the
  handler's `out`" are the same thing. The real client/server shell (the
  one POSIX `--shell` always forks) runs every command into an
  `open_memstream` and ships the captured bytes over AF_UNIX, so a v1
  velo command's client response was EMPTY while its text sat on the
  server's console. Nothing else in the track could move until that was
  true, and the case that proves it is a real server on a spawned engine
  thread with a real socket, not the memstream shim.

  What the slice DECIDED:

  - **A SINK, NOT A RESULT.** The alternative was a `main() -> str`
    captured from the task result and copied out. It was rejected on the
    constraint that decides this: an ordinary velo program expresses
    output with `print`, and a shell command must be that program with
    NO AUTHORING CHANGE — `modules/vhello/vhello.velo` already printed,
    and EMB4 makes its output reach `out` without touching it. A result
    string also makes streaming and multi-line output the author's
    concatenation problem, and the manifest has no result channel to
    carry it (the same one the async follow-up needs). Recorded, not
    built.
  - **THE CENSUS SAID SINK-SHAPED, WHICH IS WHY THIS IS SMALL.** Every
    byte an emitted program prints leaves through exactly FIVE `stdout`
    spellings, all inside `lower_render*` in codegen_render.c — literal, string
    bytes, `%lld`/`%g` scalar, UTF-8 char, bool. f-strings desugar to
    strings and a struct's `__str__` renders through the string arm, so
    both ride the same five. The VM's is one. Had it been many sites the
    slice would have stopped and reported.
  - **THE SLOT IS A COMPILED THREAD-LOCAL, NOT A HEADER ONE.** cgrt.h's
    latches are `static VELO_THREAD_LOCAL` and each including TU gets its
    own copy — fine for a latch one generated unit writes and reads,
    fatal here, since the installer (apps) and the reader (the generated
    module) are always different translation units. Hence
    `src/velo/lang/print_stream.c` and a `velo_apps -> velo_lang` link
    edge, and hence a function rather than an exported TLS variable: a
    velo module may be a `dlopen`ed plugin, and a cross-DSO call is far
    safer than a cross-DSO TLS reference.
  - **OWNERSHIP FALLS OUT OF THE MECHANISM.** Text crossing the boundary
    is COPIED — `fwrite` puts the bytes in the caller's stream — so no
    pointer into the task's arena survives the call and the arena is
    freed at `terminate:` as usual. This does NOT settle EMB1's deferred
    `str` crossing: an `@export`ed `-> str` returns a POINTER, and its
    contract (caller frees? valid until the next call?) is a separate
    decision this slice did not make and did not need.
  - **BOTH BACKENDS, ONE SLOT.** The VM arm has no consumer yet — the
    bridge drives generated C only. It shipped in the same commit anyway,
    because a sink honoured by one backend is a silent divergence about
    where a captured program's output went, and it is one line and one
    pin.

- **EMB5 — the caller's ARGUMENT LINE reaches the velo `main`. SHIPPED.**
  EMB4 gave a velo-written command an output channel; its input was still
  discarded — `emit_module_surface` VOIDED `velo__args`, so `echo` written
  in velo could not see its own text. An entry task may now declare one
  parameter, `main(args: str)`, and the factory marshals the line into it.
  The `echo` port is unblocked.

  What the slice DECIDED (**DEC-EMB5**, the maintainer's ruling):

  - **ONE RULE IN EVERY MODE: `args` is THE CALLER'S ARGUMENT LINE.** The
    alternative was to admit the parameter in module mode only and refuse
    it elsewhere, which is smaller but breaks the property EMB3 paid for
    — that a module file *stays an ordinary velo program*. So both
    program entries fill it too: `velo prog.velo a b` and the compiled
    `./prog a b` agree, and a module developed with `velo x.velo` behaves
    as it will when packaged.
  - **PROGRAM MODE JOINS; MODULE MODE IS VERBATIM.** Not a wart —
    `exec` already destroyed the program's line (quoting, escapes and
    whitespace runs are gone before the process starts), while the shell
    never split its own. The program arm therefore rebuilds a line from
    `argv` with single spaces, from the SAME recording `sys.args()` reads
    as a list so the two cannot disagree; the module arm hands over the
    exact bytes. `docs/modules.md` states both, and states that the
    rebuild does not round-trip.
  - **THE ENTRY RULE IS CLOSED, IN THE SHARED CHECKER.** `main()` or
    `main(args: str)`, nothing else — not two parameters, not a non-`str`
    one, not a default. Whatever it admits, TWO BACKENDS then fill
    without re-checking, and the guard it replaced existed because they
    could not: with it lifted in a scratch copy the VM SEGFAULTED on an
    unset frame slot and `--emit-c` emitted C referencing an undeclared
    `args` while still exiting 0. Both halves were built in the same
    commit as the widening, because either alone is a live crash.
  - **THE LINE CROSSES BY COPY, INTO THE TASK'S OWN ALLOCATION.** The
    inbound direction of E1/EMB4's boundary-copy principle. `args` is
    borrowed for the `velo_module_make` call and the shell's copy is a
    STACK LOCAL of the dispatcher, dead before the task runs, so the
    factory sizes its one `calloc` for `sizeof *t + n + 1` and copies the
    bytes in after the struct. A second `malloc` freed at `terminate:`
    would have leaked on every destroy path that never runs the body —
    the parks-flag refusal in the bridge is one — and the trailing-bytes
    layout removes the question rather than answering it.
  - **THE CENSUS FOUND NO SHAPE TO REUSE, AND ONE TO FIX.** No inbound
    `str` from C existed anywhere in the backend: `@export` refuses one
    in both directions ("who owns the bytes is undecided") and a spawned
    `str` arg SHARES the parent's arena rather than copying. The helper
    that did fit was `velo_cg_extern_str` — the one copy of "a C string
    crosses into velo", already used by every `@extern` returning `str`,
    NULL-normalizing and arena-copying. The fix: `sys.args()` was
    **silently empty in every natively compiled program** — the driver
    never called `velo_os_set_args`, though `velo/os_env.h` documented
    that it did — a pre-existing backend divergence that nothing could
    see until a parity case compared the two argument lines.

### EMB leftovers (recorded, not built)

**These are what the track still owes**, plus the two crossings EMB4
deliberately did not make:

- **An `@export`ed `-> str` (or any by-reference value) still refuses.**
  EMB4's copy-not-alias answer does not transfer: `print` crosses as a
  BYTE WRITE into a stream the caller owns, whereas a `-> str` return
  crosses as a POINTER, and what a C host is handed needs an ownership
  contract stated in `velo/lang/cgexport.h` — caller frees, or a
  library-owned buffer valid until the next call on that thread. Decide
  it C-idiomatically and write it into that header; the export ABI
  already has the out-parameter precedent for the shape of such a
  decision.
- **A module task that returns text.** The result slot on a module task
  (`velo_module_result_t`, `docs/modules.md`) carries a status and a fault
  line; a `main` that returns a `str` to its caller is still open.
- **The VM's print stream has no consumer.** It ships and is pinned so
  the two backends cannot diverge, but nothing yet captures VM output; a
  host `eval` command running velo source is the case that would use it.

And two items the maintainer surfaced under gitea #6 that none of
EMB1–EMB4 closed. Both are about NAMES the emitter fixes and a user
cannot move, and both want a design round before code:

- **~~TWO GENERATED FALLIBLE UNITS CANNOT LINK INTO ONE BINARY~~ — FIXED
  (H2).** Every fallible unit used to emit an EXTERNAL `velo_cg_fault_site()`
  — deliberately, since that is the seam the appended driver reads a fault's
  POSITION through (`tests/system/codegen_driver.c`) — so a second one was a
  duplicate definition and the link failed. Found by EMB4 splitting its
  fixture in two and watching `ld` refuse; `vprobe.velo` is one module
  carrying three probes because of it, and a host could link at most ONE
  fallible generated unit — a real ceiling on "a shell whose commands are
  velo modules".

  **The prediction above held, and the census is what settled it**: the
  accessor's linkage is now PER EMIT MODE, decided by who reads it.

  | mode | reader | linkage |
  |---|---|---|
  | `--emit-c` | the appended driver, a different TU | **external** (unchanged) |
  | `--emit-lib` | the `@export` wrapper, same TU | **`static`** |
  | `--emit-module` | nobody | **not emitted** |

  Module mode emits nothing rather than a `static` table, because a `static`
  array plus a `static` accessor that nothing calls is two fatal warnings
  under `tools/codegen_parity.cflags`. The bodies still intern their sites
  and still latch an index into `velo__fault_site`; when the
  completion/result channel below lands, module mode gets a `static` table
  back and a manifest-level reader — never a fixed external name again.

  **Measured, both directions.** Before: two minimal fallible modules,
  compiled with the parity flags, `ld: multiple definition of
  'velo_cg_fault_site'`. After: the same pair links. The pin is
  `tests/integration/emit_module/vfault.velo`, a second explicitly-fallible
  module linked beside `vprobe` into `test_shell_velo_command` — **the link
  itself is the teeth**, and reverting `codegen.c` reproduces exactly that
  `ld` message on `vfault.c`/`vprobe.c`.

  **The `--emit-lib` arm needed a gate of its own**, and finding that out is
  the reason to say so: reverting its `static` back to external left the WHOLE
  suite green, because nothing else in the tree links an `--emit-lib` unit
  beside another accessor-carrying unit. `emit_units_link_together`
  (`tools/emit_link_gate.sh`) builds exactly that pair — an `--emit-c` unit
  with the appended driver, and an `--emit-lib` unit — links them into one
  binary and runs it, with the same neutering reproducing the duplicate
  symbol.

  **What is still not allowed, stated precisely because the ceiling moved
  rather than vanished.** The next item's hardcoded `velo_user_` prefix was
  the binding constraint, and it reached MODULE units too — measured, not
  assumed: an emitted module's ENTRY task is `static velo_user_main_run`, but
  every other top-level task it declares is external, so two modules each
  declaring `task helper(...)` failed with `multiple definition of
  velo_user_helper`. **That constraint is now LIFTED by `@abi[prefix=…]`** (the
  next item, shipped), so the honest rule is *any number of module units whose
  programs share no top-level task name — **or carry distinct prefixes***. Two
  `--emit-c` PROGRAM units remain out for a second reason that no prefix
  touches (each keeps its driver's accessor, and each has a `main`, so one per
  binary is the shape by construction); two `--emit-lib` units are now
  allowed on the same terms as modules.

  One pre-existing defect fell out of the same probe and is fixed with it:
  `--emit-module` emitted a factory calling `calloc` without forcing
  `<stdlib.h>`. Every other emitted `calloc` rides a feature that pulls the
  header for itself (strings, dicts, async), so it was invisible until a
  module whose program used none of them was compiled with the parity flags
  — where it is a `-Werror=implicit-function-declaration` error, not a
  warning.
- ~~**The emitted symbol prefix is hardcoded `velo_user_`.**~~ ✅ **SHIPPED
  as `@abi[prefix="myns"]`**, a module-position decorator; the naming ruling
  it needed is **R13** in `docs/lang/naming.md` (which also records why the
  maintainer's first direction, hanging it off `@extern`, was withdrawn —
  `@extern` binds TO an external symbol, the opposite direction).

  **The scope is exactly one family, and the linker said so.** `nm` over
  every `examples/*.velo` object defines `velo_user_*` and nothing else of
  the user's — every sibling family the emitter mints (`velo_new_`,
  `velo_gen_`, `velo_dispatch_`, `velo_cguser_copy_`) has internal linkage,
  so none of them can meet another unit's. The one exemption inside the
  moved family is the ENTRY pair `velo_user_main_task_t` /
  `velo_user_main_run`: `static`, plus a fixed ABI that
  `tests/system/codegen_driver.c` constructs by name. That is the unit's
  entry contract rather than its linkage surface, so the prefix does not
  reach it — asserted in `test_codegen_abi_prefix_renames_the_user_namespace`
  rather than merely left alone.

  **The default is unchanged and byte-identical**, measured over 177
  programs across `examples/`, `apps-velo/`, `modules/` and the emit-module
  fixtures — which is what `echo_module_generated_fresh` then confirms from
  the other side: the one committed `.gen.c` needed no regeneration.

  **The FILE-PATH-BASED DEFAULT was studied, and is DEFERRED** — this item
  used to guess it "may remove the need for the knob in most cases", and
  three measured findings say otherwise:

  1. **It would not remove the need.** Two units built from files with the
     same stem in different directories (`a/util.velo`, `b/util.velo`) still
     collide, and that is an ordinary source layout rather than an edge case.
     So the knob is required either way, and a stem default would only change
     what it defaults to.
  2. **`<stem>_` IS ALREADY TAKEN, on a colliding axis.** `--emit-lib` spells
     an `@export` wrapper `<stem>_<task>` and its boot pair `<stem>_init` /
     `<stem>_fini`. `export_task_ok` already refuses `@export task init`
     because of that overlap — but a NON-exported `task init` is legal today
     and mints `velo_user_init` (measured). Under a `<stem>_` user default it
     would mint `<stem>_init`, i.e. the boot function's own symbol, with no
     gate anywhere and a signature clash inside a generated header the author
     cannot edit. Making the user namespace a second producer of `<stem>_`
     names turns one recorded hazard into a class.
  3. **It would move every emitted byte**, forfeiting the property above:
     `echo.gen.c` and every golden would regenerate, and "nothing changed"
     would stop being provable. And `--emit-c` accepts any path, including
     stems that are not C identifiers (`my-program.velo`), so a stem default
     would have to sanitize — an unreadable mapping — or start refusing
     programs that compile today.

  Left as an explicit non-goal rather than an open question.
- **The generated source and header PATHS are not configurable.**
  `--emit-lib-header` half-answers it (the header may be relocated and
  renamed), but the SOURCE has no equivalent: `--emit-c`, `--emit-lib`
  and `--emit-module` all write the unit to **stdout**, and every caller
  that wants a file redirects or, in CMake, goes through the `-P` drivers
  (`VeloEmitLib.cmake`, `VeloEmitModule.cmake`) that exist partly to make
  that redirect unnecessary. A `--emit-out <path>` (or a velo-file-name
  based default) would let the drivers stop being about redirection at
  all; the stdout convention is load-bearing for hand use and would have
  to stay the default.

## Declined, with reasons (DEC-50-SCOPE — all revisitable)

1. **Multi-GPU auto-distribution** ("hundreds of GPUs without manual
   tuning") — research-lab scale; the honest promise is single-node CPU
   plus delegated GPU.
2. **MLIR/Triton adoption** — an engine fork; velo's leverage is its one
   checker and its C emission.
3. **Full dependent types** — symbolic AGREEMENT ships (T4b);
   value-arithmetic proofs stay solver-later.
4. **Rust-style ownership** — already solved differently by
   regions/tasks; a second value model is the drift the project forbids.
5. **Time-travel debugging / GPU-state sync** — far beyond the D-track's
   deliverable slices.

## The synced ladder

Shipped so far, in order: **T2b (fault positions) -> T3 (block + Array)
-> T4 (Tensor + views) -> T4b symbolic dims -> D1 numerical guards (trap
half; the underflow warning waits on a runtime warning channel) -> T5
kernels + elementwise fusion (`@fused` recorded as the escape hatch, not
built)**.

**The approved order from here** (2026-08-29), each its own slice:

**DEC-49-WIDEN (the fixed -> dynamic Array widening — SHIPPED with this
ruling, `docs/tensor-design.md`'s T4) -> EMB1 `--emit-lib` (SHIPPED) ->
EMB2 `velo_add_library()` (SHIPPED) -> EMB3 velo-sourced module
(SHIPPED) -> EMB4 module output reaches the C caller (SHIPPED) ->
EMB5 the caller's argument line reaches `main` (SHIPPED) ->
shell-in-velo slice 1 — whose `echo` port EMB5 unblocked, since a
command that cannot read its own text cannot be ported at all.
(SHIPPED.) -> shell-in-velo slice 2 — `version` (SHIPPED); `ps`
SHIPPED by D0 slice 1, which owns the task-enumeration surface it
needed.**

**Shell-in-velo slice 1 SHIPPED, and the motion is proven.** `echo`'s C
body is deleted; `modules/echo/echo.velo` is the implementation, and
`src/velo/apps/builtins.c` keeps only the table row and a thunk into
`velo_apps_module_command_run`. The load-bearing evidence is that
**nothing else moved**: the shell was not touched, and every existing
shell test passes unchanged — including `test_shell_echo_to_buffer`,
which pins `"hello world\n\n"` byte-exactly and now exercises velo code
to do it. A 13-session byte-parity comparison against the HEAD binary's
C `echo` (tricky spacing, tabs, empty, unicode, format specifiers,
backslashes, a 300-char line) found zero differences in command output.
The long line was a weaker item than it looked, and H3 has since
replaced what it was measuring: both shell paths capped a line at 256
bytes from THREE copies of the number, and the interactive readers SPLIT
an over-long line into two commands while `velo_shell_run_command`
silently TRUNCATED an over-long server frame. There is now one cap
(`VELO_SHELL_LINE_MAX`, `shell_internal.h`) and one behaviour: a line
over 255 bytes is REFUSED, identically, on every path. See
`docs/modules.md`, *A command line is at most 255 bytes*.

Two things the slice had to answer that the EMB slices did not:

- **The generated C is CHECKED IN** (`modules/echo/echo.gen.c`), because
  `velo_apps` links into `velo` and an emit step there would need the
  binary it is building — the cycle `src/CMakeLists.txt` already refuses.
  Emission is byte-deterministic (measured), and
  `echo_module_generated_fresh` re-emits and diffs so drift is loud. The
  rejected alternative was a two-stage bootstrap: it buys nothing and
  costs a second configure-and-build of the compiler. `docs/modules.md`
  carries the full argument.
- **Metadata stayed C-side.** The table row is the shell's data
  structure — `help` reads it without minting a task — so only the
  BEHAVIOUR moved. A `@module` decorator that would let the `.velo`
  declare its own name/usage/summary is recorded in `docs/modules.md`'s
  "Not yet", and is what a second ported command will want first.

**Shell-in-velo slice 2: `version` SHIPPED; `ps` DEFERRED to D0.** The
slice was proposed as two ports. Only one of them turned out to be a
port.

`version` is the second C body retired (`modules/version/version.velo`),
and it is the first port that needed the language to GAIN something: the
retired body printed a C macro, and a velo program cannot read one. The
honest answer was a stdlib addition rather than a workaround —
`velo.version()`, a module-scoped native — and the one thing it had to
get right is that the constant stays single-sourced: the C backend's
direct call and the VM's `fn` read ONE static object built from ONE
spelling of `VELO_VERSION` (`src/velo/lang/velolang.c`). Because both
backends read that object, a codegen-parity case cannot catch a wrong
answer here; the pin is `test_shell_version_to_buffer`, an absolute
expectation built from the macro itself. It is also the first module
native returning a `str`, which needed no checker or emitter change —
only a shim, because the two backends hold a `str` differently
(`include/velo/lang/velolang.h`).

**`ps` was not a port, and that was the slice's real finding — it shipped
as D0 slice 1 instead.** The census stands and is worth keeping, because
it is why the surface has the shape it has. `ps` read three things velo
had no channel for, and only one of them was an accessor:

- **The task rows do not come from the registry.** `cmd_ps` used to walk
  `g_velo_task_registry` and read four fields out of each header; that was a
  use-after-free (a task can be freed between the slot load and the
  field read) and it was replaced by the report request/reply protocol —
  each scheduler copies its OWN live tasks out, at its own slice
  boundary, into a caller-owned array. So the "small read-only
  introspection accessors" the slice was scoped around are precisely
  what the code deliberately does not have. Exposing the protocol to
  velo means a latched record buffer plus an index accessor per column
  (a stateful cursor), because a native has no way to return an array of
  structs. **CLOSED by `velo_debug_tasks_*` and the `debug` module.**
- **`num_schedulers` is not engine state at all.** It is a parameter the
  shell hands each command (`velo_shell_command_t::run`), and no global
  carries it — the integration tests pass `1` against clusters with more
  live schedulers, so a "count the live slots" native would answer a
  DIFFERENT question and change existing output. **CLOSED by
  `velo/lang/command_ctx.h`**, a per-thread install/restore slot in the
  shape EMB4 established for the print stream, installed by the apps
  layer's thunk (the bridge itself has callers with no shell dispatch).
- **`proc` shares `ps`'s three policy constants** (report capacity,
  timeout, how many unanswered schedulers are named) and is not being
  ported, so porting `ps` alone would fork them across two languages.
  **CLOSED by moving all three to `include/velo/debug.h`:** C reads the
  macros, velo reads them through `debug.tasks_capacity()`,
  `tasks_timeout_ms()` and `unanswered_shown()`.

That was a new engine-introspection SURFACE, not an accessor set — and
it was exactly **D0's seed**: the same task-enumeration channel a
debugger core needs, designed once for both consumers rather than shaped
by one command's columns. Waiting is what bought the module being named
`debug` with `tasks_*` rows that D2's debuggee picker reads unchanged
(S5 confirmed it: the picker added no enumeration row), rather than a
`ps_*` family that would have had to be renamed or duplicated. What it
DID need was one row those cursor rows could not supply — the scheduler
to ask, since the cursor is per-scheduler and a `velo --debug` line is
in no shell command's context. `proc` keeps its C body and is the natural next port; it
needs two scheduler fields (`quantum_ticks`, whether the global sync
pair is wired) that the enumeration surface does not carry.

Then: **T6 — the device story** interleaves with those whenever it is ready.
It has been CENSUSED AND DESIGNED (2026-09-03) and is not yet built:
`docs/tensor-design.md`'s T6 section carries the four censuses, a four-slice
ladder (the type-level device slot; the delegation seam proved with a
bit-exact kernel; the delegated matmul; the measurement), and **ten DEC-T6-*
items, ALL RULED as recommended (user, 2026-09-03)** — the sharpest being
that T5's accumulation-order
contract forbids a bit-exact delegated matmul, so an accelerated reduce
answers differently in the low bits and that has to be an explicit act rather
than a consequence of which libraries a box has installed. Device MEMORY is
out of T6 by that census; it reopens with a chosen backend. **T7 autodiff** (rematerialization, graph
optimization, gradient watchpoints) stays behind its own design round —
the tape's ownership question is open, and nothing above may assume a
tape exists.

The D-track threads through the shell stream rather than sitting after
it: **D0 (the debugger core)** is the prerequisite for both faces, **D2**
is the debug REPL that arrives as shell slices, and **D3 (the
velo-written DAP server)** is the second consumer that tells us which of
D0's shape was REPL-specific. The EMB slices come first in the list above
for one reason: without the reverse bridge, a velo-written shell command
cannot be loaded into the C shell, and the rewrite stops being
incremental.
