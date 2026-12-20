<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# D0 — the debugger core: design round

## Current state (2026-10-10): COMPLETE (D0, all 4 slices shipped); one residue open

Status: design of record; all eight DEC-D0-* RULED 2026-08-30 (BACKEND = VM-only
v1, STOP = bytecode patching, SCOPE = one task / API takes a set of ids, TIME,
DEBUGINFO, ENUM, ATTACH = `velo --debug`, VALUE). Section 7 ends "D0 IS
COMPLETE". Consumers: D2 (docs/debugger-repl.md, complete) and D3
(docs/dap-design.md, S1-S5 landed, S6 status unverified).

Landed (git log):
- Slice 1 task-enumeration surface; `ps` written in velo: 445394d4
- Slice 2 VM stop/continue, breakpoints by bytecode patching:  991432d0
- Slice 3 step/next/finish (INTO/OVER/OUT):                     334169a0
- Slice 4 locals debug info (completes D0):                     2acfa29f
- DEC-D0-ABANDON part 1 (force-clear the entry task's registry slot on
  abandoned-stop child; the UAF fix):                           4338eb17
- D3-S2 added `interrupt` + breakpoint enumeration/clear-while-stopped to the
  core: 157d2ff4 (not described in this doc; see dap-design.md section 7).

Open DEC / residue:
- DEC-D0-ABANDON: RULED (user, 2026-09-03) in three parts: (1) UAF fixed
  (shipped, above); (2) the 67,360-byte leak of an abandoned stopped child
  STAYS deliberately; (3) contract: resume or kill a stopped task, never
  abandon it. D2/D3 text that calls it "unruled/the OPEN DEFECT" predates the
  ruling; the leak itself remains by design.
- Known residue, section 10 (gitea #358, UNFIXED): velo_lang_debug_break_set
  keeps ONE best row per (path, line); two PARKABLE functions tied on the same
  line (now possible after reflected statements keep real lines, 9d3e969e)
  arm only the first in program->functions[] order, silently.
- Not in v1 (section 7 "Deliberately NOT in v1"): native execution control,
  stop-the-world, watchpoints, conditional breakpoints, expression evaluation
  at a stop, wire protocol, debugging the debugger.
- Session state is unsynchronised process-global, safe only because a VM task
  never leaves the single-core engine (documented, not asserted; section 7
  slice 2 notes). Belt term `vm->owner != NULL` and the armed-program fence
  are unpinned.

**Next slice reads:** for core changes (new verb, break_set fix): "## 7.
Proposed v1 scope" slices 2-3 (stop/continue patching, the swallowed-stop
rules, DEC-D0-ABANDON text near the end of slice 2), "## 10. Known residue",
"### DEC-D0-STOP", "### DEC-D0-SCOPE", "### DEC-D0-TIME". For a new consumer:
"## 6. The one surface all three consumers share" and "## 4. Census D".


**Status: DESIGN OF RECORD — every DEC below was RULED by the maintainer on
2026-08-30.** The rulings: DEC-D0-BACKEND = (a) VM-only v1, with (c)
build-time native hooks recorded as the future shape and the core API kept
backend-neutral where possible; DEC-D0-STOP = (b) bytecode patching;
DEC-D0-SCOPE = (a) pause one task, the API taking a SET of ids so subtree
pause stays open; DEC-D0-TIME = (a) nothing — wall time passes and the
consequence is documented in the debugger's own help text; DEC-D0-DEBUGINFO
= (a) always recorded in the chunk; DEC-D0-ENUM = (c) the cursor now, a name
as a per-id second request; DEC-D0-ATTACH = (a) `velo --debug` with the
controller as a task in the same engine; DEC-D0-VALUE = (b) fixed per-column
accessors including the tensor stats. Implementation proceeds as the four
slices of §7. Measurements were taken in a throwaway scratch copy against
tree 9d1aafaa; the census's file:line citations are point-in-time.

D0 is the prerequisite for D2 (the debug REPL with tensor inspection) and D3
(the DAP server), and — since shell-in-velo slice 2 — for a velo-written `ps`.
The reason to design it once is that all three want the same thing: **name a
task, look inside it safely, and control whether it runs.**

---

## 0. The finding that orders everything else

Two facts from the census, together, decide most of the design:

1. **`velo prog.velo` runs on the VM**, and it boots its own single scheduler
   and engine internally (`src/velo/lang/vm.c:6598`, `:6664`, `:6683`); the C
   backend runs only under `--emit-*` (`src/velo/main.c:978-981`,
   dispatch chain `:1911-1916`).
2. **The debugger is written in velo and runs in the same process** — D2 is a
   shell command, D3 is a velo program. A shell command runs as a *module*,
   which is generated C (`modules/echo/echo.gen.c`,
   `modules/version/version.gen.c`).

So the debuggee is a VM task and the debugger is native code, in one process,
usually in one engine. That is not a limitation to apologise for; it is the
configuration that makes a cooperative debugger possible at all — and it means
**"stop the world" would stop the debugger too.** §4 develops this.

---

## 1. Census A — what exists for STOP

### 1.1 The scheduler cannot preempt, and the watchdog only counts

Confirmed. `velo_scheduler_slice` (`src/velo/core/scheduler.c:1180`) dispatches
`task->run_fn(task)` (`:1253`) and regains control only when the run_fn
returns. The watchdog (`:1261-1294`) compares elapsed wall time against
`VELO_CONFIG_SLICE_BUDGET_NS`, bumps the saturating `overruns` counter and
logs — detection only, as documented. There is no signal, no timer interrupt,
no stack switching. **Nothing in the runtime can stop a task between two of its
own C statements.**

Therefore "stop" must be *cooperative*, and it must be implemented by whatever
executes the user's program: the VM's dispatch loop, or code the C backend
emits.

### 1.2 The VM's dispatch loop, and what a per-instruction check costs

`vm_run_until_suspend` (`src/velo/lang/vm.c:2158`) is one flat switch over
`chunk->code[pc++]`, with the hot state cached in C locals (`stack`, `sp`,
`chunk`, `pc`, `locals`, `nframes`). The loop top **already** performs two
tests per instruction (`vm.c:2192`, `:2205`): an operand-stack headroom check
and an end-of-chunk check. A third test is architecturally free to add.

It is not free to *run*. **MEASURED** in the scratch copy: a relaxed
`atomic_bool` load plus a not-taken branch at the loop top, guarding an
out-of-line `noinline` predicate (the exact shape `trap.h` uses at
`include/velo/lang/trap.h:78-92`), disarmed, `-DCMAKE_BUILD_TYPE=Release`, three
paired runs of `bench_lang_eval`'s floor-amortized A series:

| kernel | baseline (µs) | with the check (µs) | delta |
|---|---|---|---|
| A1 integer hash (100-step LCG) | 3.286 | 3.401 | **+3.5 %** |
| A2 recursion (fibonacci) | 94.305 | 98.632 | **+4.6 %** |
| A3 float kernel (mandelbrot) | 5.917 | 6.054 | **+2.3 %** |
| A4 list build + sum | 3.924 | 4.017 | **+2.4 %** |

Means of three runs each, interleaved base/probe. The sign was consistent in
12 of 12 paired samples. The box had other work on it, which inflates noise but
not bias — the paired interleaving is what makes the comparison sound. Treat
these as "2–5 %, call-heavy code worst", not as three significant figures.

For scale: D1's numerical guard cost **0.107 ns per float store**
(`docs/ai-language-design.md`, D1 section) and was accepted. A flat 2–5 % on
*all* VM dispatch is a larger, always-on bill for a feature almost no run uses.

**There is a mechanism with no steady-state cost at all**, and the census says
it is available: `velo_instr_t` is `{uint8_t op; int32_t arg;}`
(`include/velo/lang/bytecode.h:457-460`) and **125 of 256 opcode values are used**.
A breakpoint can be *installed into the bytecode* — replace the instruction at
the target `pc` with `VELO_OP_BREAK`, keep the displaced `{op,arg}` in a side
table, and dispatch does the check for free because the check *is* the switch.
The classic `INT3`. Costs: chunks become mutable (they are plain `malloc`ed
arrays, so this is a `const` question, not an allocation one), and a chunk is
shared by every task running that function, so a breakpoint is per-*program*
and the BREAK handler must ask "is this the task I am debugging?" before
stopping (standard, and cheap — it happens only at a breakpoint).

Stepping is the case a patch cannot serve directly, and it does not need to:
after a stop, throughput is irrelevant, so stepping can either flip a per-VM
`step` flag read at the loop top (costly, but only while stepping) or — more
elegantly, one mechanism instead of two — **patch a BREAK at every
position-table row start in the current chunk, resume, and un-patch on the next
stop.** §3 develops this.

### 1.3 What the native backend offers: nothing, and one exact number

The emitted C has no dispatch loop to hang a check on. It has exactly one
per-statement choke point — `lower_native_stmt`
(`src/velo/lang/codegen.c:17990`), which `lower_block_stmts_scoped`
(`codegen.c:14851-14862`) documents as the mandatory funnel every statement
list must pass through — and that is where a hook would go.

**MEASURED** by instrumenting that function in the scratch copy and emitting
every example:

- **2,386 statement-lowering sites across all 168 `examples/*.velo`.**
- Largest single program: `paths.velo`, **166**. Mean ≈ 14 per example.
- For comparison, the emitter already emits **1,898** `velo_cgsite(N);` calls
  and **1,640** per-statement `if (*velo__err == VELO_SUCCESS) {` guards across
  the same corpus, over **64,609** lines of emitted C (agent census).

So **code size is not the objection**: one hook per statement is ~2,400 extra
call sites corpus-wide, a few percent of emitted lines. The objections are two
others, and both are real:

- **It is an optimisation barrier.** An opaque call in the middle of a loop body
  stops the C compiler keeping values in registers across it. Natively, the cost
  is not "a predictable branch" — it is the loss of the optimisation that makes
  the native backend worth having (2.2×–70× over the VM, `bench_lang_eval`).
- **It would defeat N3 fusion.** The precedent is already in the tree:
  `codegen.c:17050` emits `if (!velo_lang_trap_numeric_enabled() && ...)` so the
  *fused* elementwise arm is taken **only when the trap is disarmed**
  (rationale at `codegen.c:16830-16853`). An armed debug feature already causes
  the emitter to run different code. A per-statement debug hook generalises that
  from one guard to every statement.

The conclusion the tree points at is that a native debug hook, if it happens at
all, should be **emitted on request** (`--emit-c --debug`) rather than compiled
in and gated at run time — you rebuild to debug, and a production binary is
byte-identical to today's. That is DEC-D0-BACKEND option (c).

### 1.4 Is v1 honestly VM-only, and what that costs

Yes, and the cost is precise and worth stating rather than glossing:

- **`velo prog.velo` is debuggable.** That is the primary way programs are run
  and the way every example, test fixture and `apps-velo/` program runs.
- **`--emit-c` binaries are not.** A user who ships a native binary debugs it
  with gdb, on generated C whose only source mapping is the fault-site table
  (`velo__sites[]`, 2,165 distinct `path:line:col` corpus-wide) — which exists
  and is honest, but is a *fault* map, not a *statement* map, and is emitted
  only for fallible programs (128 of 168 examples).
- **The shell's own velo-written commands are not debuggable**, because
  `echo` and `version` run as modules — i.e. as the checked-in generated C
  `modules/echo/echo.gen.c` / `modules/version/version.gen.c`. If `ps` is
  ported to velo it joins them. **A VM-only D0 cannot debug the debugger's
  siblings, or the debugger itself.**

That last point deserves its own sentence because it is counter-intuitive: D2
is a shell command, therefore native, therefore *not steppable by D0-v1*. D2
debugs VM tasks; nobody debugs D2 except `printf`. That is acceptable for v1 —
it is exactly how most debuggers bootstrap — but it should be written down now,
because the first person to hit it will assume it is a bug.

There is a mitigation that costs nothing to keep open: the shell can run a velo
program **on the VM** (`velo_lang_run_vm` is already embedded in the shell's
eval session, `main.c:956-972`). A debug session can therefore always be
arranged to have a VM debuggee, even inside a native shell.

---

## 2. Census B — what exists for INSPECT

### 2.1 Positions: already there, always on, statement-granular

`velo_pos_entry_t {at, line, col, path}`
(`include/velo/lang/bytecode.h:60-65`), appended by `record_position`
(`src/velo/lang/compiler.c:433`) from `emit` — **unconditionally, on every
compile**, one row per statement whose position changed
(`compile_stmt` at `compiler.c:3641-3664` is the single stamping site).
`velo_chunk_position` (`compiler.c:5857`) binary-searches `at ≤ pc` and returns
false rather than inventing a position. Today it is read on the fault path only
(`vm.c:5333-5352`).

**This is a complete, free, already-shipped `pc → path:line:col` map.** A
breakpoint by `path:line` needs no new debug info in the VM: scan each
function's `positions` for the first row whose `path` matches and `line` is
`>= requested`, take its `at` as the breakpoint pc. The standard "breakpoint
moved to line N" behaviour falls out of the "row only where the position
changed" rule, and is correct rather than a compromise.

The native backend's equivalent is the per-TU `velo__sites[]` table with
`velo_cg_fault_site(i)` (`codegen.c:20892-20940`), indexed by an int32 latched
per statement into the thread-local `tl_velo_cg_fault_site` (`cgrt.h:96`) — but
only on the fault path, and only for fallible programs.

### 2.2 Frames and locals: reachable, and safe to read while parked

`vm_frame_t {chunk, pc, locals, locals_mark, stack_base}` (`vm.c:155-164`).
`vm_state_t` (`vm.c:199`) is **heap-resident by design** — its own comment says
"so it survives a `sleep` park" — and frame locals come from a *per-task* arena
(`locals_arena`), explicitly not the slice-reset scheduler scratch arena.
Frames are `malloc`ed and grow by realloc; `locals` are a stable arena pointer.

Consequences, all favourable:

- A **paused (parked) task's whole frame stack is intact and stable.** Nothing
  about inspection requires stopping anything else.
- `frame_locals_alloc` **memsets the locals to zero** (`vm.c:435`), and
  `VELO_LANG_NONE == 0` (`include/velo/lang/value.h:26`). **An
  as-yet-unassigned local reads as `None`, not as garbage** — so enumerating
  every slot of a frame is memory-safe with no liveness analysis.
- Every compound value is pool-owned by the *same* `vm_state_t`
  (`list_pool`, `struct_pool`, `string_pool`, `array_pool`, …), so a paused
  task's `Array` is reachable and alive for exactly as long as the task is.

### 2.3 Names: the one thing that is genuinely missing

The compiler keeps `local_t {const char *name; uint32_t len;}` in
`co->locals` (`compiler.c:77-80`) and resolves identifiers through
`local_get`/`local_define` (`compiler.c:694`, `:760`). **It is discarded when
the compile finishes** — the chunk keeps only `num_locals`, an integer.

Two properties make recording it unusually cheap, and both are load-bearing:

- **Slots are never popped, rewound or reset.** `local_append`
  (`compiler.c:735-758`) carries an explicit comment: "The ONLY write to
  `local_count` is the increment below… it is never popped, rewound or reset."
  So the name→slot map is **flat and function-wide**, not a scope tree. Dumping
  `co->locals` at end-of-compile is a faithful, complete record.
- **`local_define` dedupes by name**, so one name is one slot for the whole
  function. There is no shadowing to represent.

The costs, stated honestly:

- Compiler-generated temporaries are appended with an empty name
  (`local_append(co, "", 0)` — e.g. `compiler.c:1681`, `:2140`), so the table
  has anonymous rows that a debugger should skip or show as `<temp N>`.
- The flat table **over-reports scope**: a variable declared later in the
  function exists as a slot from instruction 0 and reads `None` until assigned.
  A debugger showing "every local" at a stop will show `None` for names not yet
  reached. Fixing that needs a per-slot `first_defined_at` pc — one `uint32_t`
  per row, and the compiler knows it at `local_append` time. Cheap enough to do
  in the same slice; worth doing, because "why is `x` None" is the first
  question this will otherwise generate.
- **Types.** The chunk already carries `const velo_lang_type *` borrowed from
  the checker's arena for another purpose — `print_types`
  (`compiler.c:546-567`), kept alive across the run. A local's static type can
  ride the identical mechanism. This is what D2 needs: to know a paused local is
  an `Array[F32]` before asking for its stats.

So the debug-info slice is: **per chunk, an array of
`{name, len, first_defined_at, type}` — one row per local slot.** No new
lifetime rules (names borrow the AST exactly as `velo_lang_function_t::name`
already does at `vm.h:66`; types borrow the checker arena exactly as
`print_types` already does).

Its default-on cost is a pointer + a length + a pc + a pointer per local slot,
per compiled function — tens of bytes per function, allocated once at compile.
For comparison the position table is already unconditional and is larger. See
DEC-D0-DEBUGINFO for the two alternatives.

### 2.4 Finding the VM state from a task

`lang_vm_task_t` (`vm.c:5730`) embeds the messaging header first and holds the
`vm_state_t` by value; the run_fn is `lang_vm_run_fn` (`vm.c:5949`). Given a
`velo_task_header_t *`, the safe recovery is **identity by run_fn**:
`hdr->run_fn == lang_vm_run_fn` ⇒ `VELO_CONTAINER_OF` is valid. Any other
header — a C task, an emitted native task — answers "not a VM task" rather than
being misread. That is the whole of the "is this debuggable" test, and it needs
no new field on the 64-byte header (which has **no spare bits**: hot unit 16/16
used, cold unit 32/32 used, `include/velo/types.h:1005-1030`).

### 2.5 Task-level state: the report protocol, and what it does not carry

`velo_task_report_t` (`include/velo/types.h:1244-1251`) is six scalars:
`task_id`, `cpu_ns`, `type`, `priority`, `overruns`, `state`. Deliberately **no
pointer back to the task** — that is what makes the snapshot safe.

The protocol (`velo_scheduler_request_report`, `scheduler.c:926`; serviced by
`scheduler_service_report` at the slice boundary, `scheduler.c:1211`) is a
one-slot CAS handshake with a timeout and a withdraw. Its documented reason for
being own-thread is worth quoting because it is exactly the reason a *debugger*
must use the same discipline (`include/velo/scheduler.h:287-299`):

> "**Snapshot consistency, not memory safety, is the reason this stays
> own-thread.**"

Three properties D0 inherits by using this shape rather than inventing one:

- It is serviced **at the quiescent slice boundary**, where no `run_fn` is on
  the stack — so anything read there is coherent by construction.
- It costs **one relaxed load per slice** when unused (`types.h:1540-1543`).
- It already handles the awkward topologies: own-scheduler inline
  (`scheduler.c:946-956` — "not an optimisation, it is the only correct
  answer", because `cmd_ps` runs inside a task), driverless fast-fail
  (`:964-966`), busy refusal (`:968-973`), timeout withdraw (`:996-1013`), and
  teardown drain (three call sites).

**What it cannot carry today:** a name. The header has no name field; the name
lives in a `static const velo_task_info_t` reachable only by *calling* `run_fn`
with a query header (`velo_task_request_info`, `include/velo/task.h:976`) —
which `velo_apps_module_command_run` does *before* the run (`module_command.c:59-63`)
precisely because it cannot be done to a running task. A debugger's "which task
is this" wants a name, and getting one is not free. Options in
DEC-D0-ENUM.

---

## 3. Census C — what exists for CONTINUE and STEP

### 3.1 The resume seam already exists, and is generic

`lang_vm_run_fn` (`vm.c:5949`) maps each `vm_outcome_t` to a park, and every
park is one the runtime already cancels on terminate. The list (`vm.c:343-357`):
`DONE`, `SLEEP`, `JOIN`, `AWAIT`, `IO_WAIT`, `RECV_TIMEOUT`, `EXTERN_WAIT`,
`CHAN_RECV`, `YIELD`, `GEN_YIELD`.

**A `VM_OUTCOME_PAUSE` that parks on a debugger-owned future is the whole of
"stop", and it costs no new runtime machinery**:

```
outcome == VM_OUTCOME_PAUSE  ->  velo_future_await(self, dbg_future)
```

Everything else follows from what already exists:

- The task leaves the ready bands, so a paused task costs zero CPU.
- It registers in `scheduler->future_waiters[]` with a reference
  (`future.c:428-435`), so it cannot be freed under the debugger.
- **`velo_scheduler_future_cancel` is already in `velo_task_apply_signal`'s
  cancel set** (`task_pipeline.c:1136`), so `kill <id>` on a paused task works
  with no new code, and the three teardown finalizers already cover it. This is
  the "wire a new registration into both the cancel set and the finalizer" rule
  (`include/velo/task.h:775-800`) being satisfied by *not adding a new
  registration*.
- Continue = `velo_promise_fulfill` on that future. The task is re-queued and
  re-enters `vm_run_until_suspend` at the saved `pc`, exactly as a `sleep`
  resume does.

This is the strongest structural finding of the census: **"pause" needs no new
task state, no new signal, no new registry.** Contrast with the alternative,
which the census shows is expensive: a `VELO_TASK_SIGNAL_PAUSE` would need a
new `velo_task_status_t` value (the dispatch loop's `default:` arm *fails* an
unknown status, `scheduler.c:1402-1409`), a fourth per-task registry with its
own cancel and fini, and a bit on a header that has none free.

The one thing to get right is the **wake-vs-cleanup ordering**, and the code
already shows how: `lang_vm_run_fn` tests `TERMINATING || velo_task_is_unwinding`
*before* the body path (`vm.c:5960-5972`) precisely because "parking overwrites
`sched_state`, so a woken cleanup arrives as READY". A pause resume must be
told apart from a body resume the same way — by a flag on the `vm_state`, not
by `sched_state`.

### 3.2 What "step" means here

There are three defensible definitions, and the tree already prefers one:

- **Next position-table row** — i.e. next *statement*. The compiler stamps
  positions once per statement (`compiler.c:110-123`), and that comment states
  the granularity is a **cross-backend** decision: "the C backend records a
  fault's site at the per-statement latch guard it already emits, so a finer VM
  position would make the two backends disagree." **Statement is therefore the
  project's existing unit of source granularity, in both backends.** A debugger
  that steps by anything else invents a second unit.
- Next instruction — useful for debugging the VM, not the program. Keep as a
  hidden `stepi` at most.
- Next *line* — a superset of statement (a line can hold several statements
  only via `;`, which velo does not have), so in practice identical.

`step over` (a call) and `step out` (to the caller) both reduce to "step, but
only stop when `nframes <= N`" — a comparison the frame stack answers directly.

The mechanism follows §1.2: with bytecode patching, a step is "patch BREAK at
every `positions[i].at` for rows after the current one in this chunk, plus the
caller's resume pc for step-out, resume, un-patch on stop." With a runtime
flag, it is "set `vm->step` and check at the loop top". The former reuses one
mechanism; the latter is simpler but pays §1.2's 2–5 % permanently unless the
flag is only read when a global "any debugger attached" flag is set — which is
two loads instead of one and does not escape the measurement.

**Derived dunders have no statements to step to (gitea #593, ruled
2026-10-16 as accepted behaviour).** Since #560 S5 a `@derive`d `__eq__` /
`__hash__` / `__str__` is the shared C routine in `include/velo/lang/cgstruct.h`
(`velo_cgstruct_derived_eq/_hash/_str`); the VM short-circuits the call to it
when the routine carries the layout (`CALL_METHOD`, the render hook,
`vm_call_dunder`); otherwise the synthesized chunk runs. Either way no step or
breakpoint stops inside it: every dunder body is fenced (`fn_cannot_park`,
§3.3). This is the intended
behaviour, not a residue: there is no user source to show.

### 3.3 The no-park contexts are a hard fence

`vm_state_t::no_park` (`vm.c:256`) marks contexts that **reject every park
outcome**: the `__str__`/dunder sub-VMs and a generator's frame run. (Since
#568 S6 a generator has no sub-VM: a suspended instance is a record, and a pull
pushes its frame on the CONSUMER's own `vm_state`, above a `gen_floor`, with
`no_park` set for the run -- `docs/generators-design.md` §4.6.) A pause inside
one of them cannot park, so **it must not stop there.** v1 should simply refuse
to install a breakpoint inside a dunder or a generator body, and say so, rather
than fault at run time. The `no_park` flag is the exact test, and it already
exists for exactly this class of reason (its comment records a use-after-free
caused by rejecting a park *after* the fact rather than before).

**What the debugger shows above a generator's frame floor** (checked by
running it; pinned by `test_debug_a_hit_above_a_generator_floor_is_counted_not_stopped`
and `test_debug_a_step_over_a_generator_pull_never_enters_the_generator`, case
`helper_called_from_generator`). A breakpoint in the generator body is refused
at set time (`fn_cannot_park`). A breakpoint in an ordinary helper the body
calls is accepted at set time and **reached but not stopped** at run time:
the hit is counted in `velo_lang_debug_unpausable_hits()` and the program's
output is unchanged (the dunder behaviour above). A step never enters the
generator or such a helper and does not count their statements: stepping a
`for v in gen(2):` visits only the consumer's header and body lines, each stop
one frame deep. So no stop ever reports a frame above a generator floor, and a
*suspended* instance is a record, not a frame, so no backtrace lists one; the
frames a stop shows are the consumer task's own.

---

## 4. Census D — stop one task, or stop the engine?

### 4.1 The structural answer

**Stop one task.** Not as a preference — as a consequence of §0: the debugger
runs in the same engine. A stop-the-world that suspended every task would
suspend the shell's REPL task, the shell server's control task, and the DAP
server task, and nothing would remain to issue `continue`. The only topology in
which stop-the-world is even expressible is an out-of-process debugger over a
socket, which is a bigger v1 than this project's slicing style allows.

Additionally, there is no engine-wide "pause" primitive to build on.
`velo_engine_request_global_shutdown` is one-way; the DEFERRED priority band
(`scheduler.c:1021-1046`) is band-granular and process-wide, not per-task; and
`velo_scheduler_has_tasks` reads only `ready_band_count[]` (`scheduler.c:1474`),
so a scheduler holding only paused tasks **reads as idle and a pairless engine
takes the exit arm** (`engine.c:637`). That last one is a live hazard for
pause-one-task too — see §4.3.

### 4.2 Interaction with every park/wake source

Enumerated against the termination-invariant list plus the two the census
added (mailbox, send-space, channels):

| source | a task PAUSED before reaching it | a task PAUSED while another holds it |
|---|---|---|
| **timer** (`sleep`, `*_timeout`) | not yet armed; no effect | n/a — a paused task is parked on the debug future, not on a timer |
| **io** (`velo_io_wait`) | fd stays readable; data waits in the kernel | n/a |
| **future** (`await`) | the awaited child keeps running; the future resolves and waits | fine — resolution is a store, not a rendezvous |
| **mailbox** (`BLOCK_RECEIVE`) | senders keep sending; **the ring can overflow** — `VELO_CONFIG_MBOX_CAPACITY` is finite and a dropped completion is a real failure (`vm.c:5972-5978` documents the accumulate-one-envelope-per-child hazard) | **this is the sharpest risk of pausing a receiver** |
| **send-space** (full mailbox) | senders park on the shared wake future (`task_pipeline.c:944-980`) | correct backpressure; senders stall, nothing is lost |
| **channel recv** | producers fill to `limit`, then park on `velo_chan_send_future` (`chan.c:127-133`, VM `vm.c:2956-2979`) | **correct backpressure** — exactly as the user wrote it |
| **channel send** (bounded, full) | the consumer keeps draining; nothing degrades | fine |
| **nursery join / Domain drain** | children keep running to completion and report; the owner drains them on resume | fine, and `vm_scopes_drain_all` already runs before every resume (`vm.c:5979`) |

So the *only* park interaction that silently loses information is **mailbox
overflow on a paused receiver**, and it is the same hazard the VM already
documents for `await`. v1 should state it, not solve it: a receiver paused long
enough will drop messages, and that is visible as a runtime failure rather than
a wrong answer.

### 4.3 The engine-exit hazard, and why the attach choice decides it

`velo_scheduler_has_tasks` counts only ready bands (`scheduler.c:1474`). The
engine's idle predicates are `has_tasks || has_inbound || has_report_request ||
future_any_ready` (`engine.c:370`, `:509-514`, `:559-564`) — note the last term
is **`future_any_ready`** (a *resolved* future with waiters), not "has future
waiters". A task parked on an *unresolved* future contributes nothing to any of
them.

That is correct behaviour in general — a lone task awaiting a future nobody can
fulfil is a deadlock, and a pairless engine exits (`engine.c:637`) rather than
spinning. **`velo prog.velo` boots exactly such a pairless single-core engine**
(`vm.c:6620-6621`: no sync pair on the tier-less boot). So:

- **If the debug controller is a TASK in the same engine** (DEC-D0-ATTACH
  option (a)), `has_tasks` is true whenever it is runnable and the hazard does
  not arise. This is another argument for that option.
- **If the controller is driven from outside the engine** — the main thread,
  another OS thread, a socket reader — then a program whose only task is paused
  reads as idle and **the engine tears down under the debugger.** The symptom
  would be "my session just ended", with nothing logged.

The fix, if an out-of-engine controller is ever wanted, has a precedent: the
timer subsystem keeps the engine alive while timers pend
(`docs/timer-subsystem.md`), and `has_report_request` was added to all three
predicates for exactly this reason ("A pending REPORT REQUEST is work too",
`engine.c:365-368`). A `has_debug_session` term would follow that pattern, one
line in three places. **v1 should either take option (a) or add that term —
not leave it implicit.**

### 4.4 The deadline question, answered precisely

A `with Domain(50ms)` deadline is an **absolute `deadline_ns`** per open scope
(`vm.c:184-192`; native twin `velo__deadline[]`, `codegen.c:2229`), evaluated
as the **tightest over all open scopes** (`vm.c:520-543`), and — critically —
**enforced by a check at park sites, never by a timer and never per statement**
(five sites named at `vm.c:573-574`: await, select, recv, join, chan-wait).

Therefore:

- **A paused task's Domain deadline does not fire while it is paused.** Nothing
  is armed; nothing polls it. The deadline is only ever *observed* the next time
  the task reaches a wait site.
- **But wall time passes.** On continue, the very next park sees an expired
  deadline. Depending on the site that is either "cancel the children and drain
  unbounded" (await, join — `vm.c:568-593`) or "fault" (chan send/recv, extern —
  `vm.c:1897-1908`). So **pausing inside a bounded Domain changes program
  behaviour**, deterministically and in the direction of "the deadline blows".
- The clock is `CLOCK_MONOTONIC` (`timer.c:68`) and **nothing anywhere
  compensates for lost time**: no offset, no virtual clock, no re-arm. The
  census confirmed this by exhaustion — `wake_ns` is written once at arm
  (`timer.c:186`) and afterwards only moved by heap sifts.

The same is true of an ordinary `sleep` that was *already armed* when a
different task paused: overdue timers all fire in the first drain after the
pause, late and together (`velo_scheduler_timer_drain`, `timer.c:378`).

This is a genuine semantic decision, not an implementation detail — hence
DEC-D0-TIME. Note that "suspend the deadlines" is only half-coherent: the
paused task's children are *not* paused, so shifting the owner's deadline while
its children run changes the meaning of the bound rather than preserving it.

---

## 5. Census E — the attach surface

### 5.1 What the shell channel already is

Better than expected. `velo_ipc` frames are LE-uint32-length-prefixed with
`VELO_IPC_FRAME_MAX 8192` (`include/velo/ipc.h:28-31`), over one AF_UNIX
connection (or TCP — `velo_ipc_connect_tcp`/`listen_tcp` exist). Critically:

- **The channel already carries server-pushed asynchronous frames.** Spawned
  jobs ship unsolicited id-tagged results (`shell_server.c:104-118`), and the
  client drains all pending frames every slice regardless of whether it sent
  anything (`shell_client.c:53-94`, `:124-129`). A "breakpoint hit" push needs
  no transport work.
- **But frames carry no type discriminator** — they are raw text, and the
  client just `fwrite`s them (`shell_client.c:78-88`). Any protocol needs one.
- The command line is capped at **255 usable bytes**
  (`VELO_SHELL_LINE_MAX 256`, `shell_internal.h:43`), enforced before dispatch.
  A debugger command like `bp examples/foo.velo:120` fits; a DAP JSON message
  does not.
- **One connection, never re-accepted** (`shell_server.c:188-205`), and
  disconnect triggers `velo_engine_request_global_shutdown` (`:256-261`). A
  second, concurrent debug connection is not expressible on this socket.

### 5.2 The CLI is a one-line change

`cli_options.spec` is `X(sopt, lopt, field, type, nargs, def, valid, help)`,
and a new `BOOL`/`INT` row needs **no consumer edits** — env var
`VELO_<UPPER(lopt)>` comes free, precedence defaults < env < argv
(`cli_options.spec:14-31`). `--debug` and `--debug-port` are two rows.

### 5.3 The per-thread context seam is already modelled

`velo_lang_set_print_stream` / restore (`include/velo/lang/print_stream.h:79`,
`:94`; used at `module_command.c:118-120`) is the save-and-restore per-thread
slot pattern, with its caveats already written down. A debug session context —
"which task am I debugging, where do stop events go" — should be the same
shape, and the header even flags the future problem: "a task that moved its
work to another thread would print to *that* thread's stream."

### 5.4 What is missing for D3

Recorded in `docs/ai-language-design.md` and confirmed: **sockets exist at the
language level** (`connect`/`listen` as natives, `accept`/`sock_recv` as
parking opcodes, POSIX-only), **JSON does not** — `grep -in json
src/velo/lang/native.c` returns nothing, and there is no stdlib JSON module.
D3's first cost is a velo-level JSON layer. That is D3's bill, not D0's, but it
means the v1 wire format should not assume JSON.

---

## 6. The one surface all three consumers share

Stripped to what `ps`, D2 and D3 all need, it is three verbs and one noun:

| verb | `ps` | D2 (REPL) | D3 (DAP) |
|---|---|---|---|
| **enumerate** tasks with scalar state | the whole command | pick a debuggee | `threads` request |
| **control** one task (pause / continue / step) | — | `pause`, `step` | `pause`/`continue`/`next`/`stepIn`/`stepOut` |
| **inspect** a stopped task (frames, locals, values) | — | tensor stats | `stackTrace`, `scopes`, `variables` |

The noun is **a task id that is stable across the request** — which the report
protocol already provides (`VELO_TASK_INDEX(task_id)`, the id `kill` and `proc`
accept, `builtins.c:271-275`).

**Enumerate is the piece `ps` needs and D0 needs identically**, and it is
already built in C. Exposing it to velo needs three things the census named:

1. a **latched record buffer + cursor** in the language (a native cannot return
   an array of structs);
2. a **`num_schedulers`** answer — which is *not* engine state; it is a
   parameter handed to each command (`velo_shell_command_t::run`,
   `include/velo/shell.h:86`), and counting live `g_velo_schedulers[]` slots answers
   a different question (the tests pass `1` against larger clusters);
3. the three policy constants `VELO_SHELL_REPORT_CAP` (64),
   `VELO_SHELL_REPORT_TIMEOUT_MS` (200), `VELO_SHELL_UNANSWERED_SHOWN` (8)
   (`builtins.c:141-143`; now `VELO_DEBUG_*` in `include/velo/debug.h` — §7) — file-local `#define`s that `cmd_proc` also reads, so
   porting `ps` alone forks them across two languages.

**Design it once as `debug.tasks_*`, not as `ps_*`.** The columns `ps` prints
are a subset of what a debugger's thread list wants, and the missing column —
a *name* — is missing for both.

---

## 7. Proposed v1 scope, with the fences stated

**D0-v1: VM-only execution control, plus the task-enumeration surface, plus
opt-in name→slot debug info.** Sliced so that each slice is independently
pinnable.

### Slice 1 — the task-enumeration surface (also unblocks `ps`) — **SHIPPED**

As landed, with the deviations argued below:

- **`include/velo/debug.h` + `src/velo/core/debug.c`** — `velo_debug_tasks_*`:
  `_init` points a caller-owned cursor at a caller-owned record array,
  `_request` wraps `velo_scheduler_request_report` (every arm intact —
  own-scheduler inline, driverless fast-fail, busy refusal, timeout withdraw),
  and eight total accessors index the latch. Plus
  `velo_debug_scheduler_ready_count(sid)`.
- **`src/velo/lang/stdlib/debug.velo` + `include/velo/lang/debuglang.h`** — the
  thirteen `@native` rows, over ONE thread-local cursor. Both backends call the
  same C core (the VM through the row's `fn`, native through its `cname`).
- **`include/velo/lang/command_ctx.h`** — the `num_schedulers` install/restore
  slot, in the print stream's exact shape.
- **`modules/ps/ps.velo` + `ps.gen.c`** — the velo `ps`, checked-in generated
  unit, covered by the scanning freshness gate with no build-system edit.
- **Pins:** `tests/unit/test_debug_tasks.c` (nine cases over the C cursor),
  `tests/integration/test_shell_ps_velo.c` (four, byte-exact against the
  retired C body's own format strings), and the
  `debug_cursor_answers_identically_on_both_backends` codegen-parity case.

**Where it deviates from the sketch above, and why.**

1. **The layer is CORE, not apps or lang.** The seam names only core surface
   (`velo/scheduler.h`'s report protocol and `velo/types.h`'s record), and both
   consumers sit above it — the language binding in `velo_lang` and the shell's
   `proc` in `velo_apps`. Putting it in either would point the other's edge
   sideways or up, which the per-target linkage flags turn into a link failure
   rather than a convention. It is not inside `velo/scheduler.h` because a
   cursor is a CONSUMER's data structure, not the scheduler's.

2. **The constants MOVED rather than became parameters — both, actually.** The
   C surface still takes a capacity (at `_init`) and a deadline (at
   `_request`), exactly as the report API does and for the same reason. What
   moved is the three SHELL defaults, to `include/velo/debug.h` as
   `VELO_DEBUG_REPORT_CAP` / `_TIMEOUT_MS` / `_UNANSWERED_SHOWN`: C's `proc`
   reads the macros, velo reads them through `debug.tasks_capacity()`,
   `tasks_timeout_ms()` and `unanswered_shown()`. Parameters alone would have
   left `ps` hardcoding 64/200/8 to PRINT them ("report capacity 64", "within
   200 ms"), which is the fork the move exists to prevent.

3. **The command-context seam is installed by `run_velo_command` (apps), not
   inside `velo_apps_module_command_run`.** That bridge is a general
   module-to-command adapter whose other callers — the integration tests — have
   no shell dispatch and therefore no `num_schedulers` to pass; widening its
   signature would push a shell-specific parameter into a layer without the
   concept. The install/restore discipline is the print stream's, unchanged.

4. **THE SURFACE IS THIRTEEN ROWS, NOT EIGHT.** The cursor itself is the
   predicted eight (`tasks_request`, `tasks_truncated`, and six columns). The
   other five are what byte-identity actually required and the design under-
   counted: `num_schedulers()` (item 2 of §6), `scheduler_ready_count(sid)` —
   `ps`'s FIRST block is a scheduler enumeration, and it also supplies the
   present-vs-wedged split a single `false` from the protocol cannot express —
   and the three policy readers.

5. **`tasks_id` reports the REGISTRY INDEX, and `tasks_priority` reports the
   DECODED band.** Both are §6's own noun ("the id `kill` and `proc` accept")
   and both are things a velo consumer could not compute for itself: the index
   needs `VELO_TASK_INDEX` and the band needs `VELO_PRIORITY_DECODE`, and both
   are C macros. Decoding once at the boundary is what stops each consumer
   carrying a bit rule.

6. **The thread-local latch is a fixed array, not an allocation.** C11 has no
   portable thread-local destructor, so a lazily-allocated latch would be lost
   at thread exit — a leak, and one LSan reports. The cost is
   `VELO_DEBUG_REPORT_CAP` records (~1.5 KiB) of TLS on every thread that links
   `velo_lang`, paid whether or not it enumerates. Stated rather than hidden;
   the honest alternative is a `velo_thread`-level TLS-with-destructor seam,
   which does not exist yet and which one debug feature should not invent.

7. **A refused request EMPTIES the latch.** Not in the sketch, and the sharpest
   thing in the slice: a cursor that kept its previous answer would serve one
   scheduler's rows as another's, which from outside is indistinguishable from
   a correct answer. `ps` walks the ids in order, so "a good answer followed by
   a failed one" is the second iteration of the loop whenever a slot is empty.

**Fence held:** no name column (DEC-D0-ENUM (c)). The place it would go is a
per-id request through the existing `velo_task_request_info` path, alongside
`cmd_info`'s — recorded here so the next slice does not re-derive it.

**One measured surprise:** the own-scheduler INLINE arm never consults the
scheduler's request slot, so a planted BUSY squatter cannot refuse a request
about the scheduler this thread drives. The busy arm belongs to the transport
path and stays pinned where it lives, in `test_pipeline.c`; the cursor's
empty-on-failure contract is pinned through the unoccupied-id arm instead.

### Slice 2 — VM stop and continue — **SHIPPED**

As landed, with the deviations argued below:

- **`include/velo/lang/vmdebug.h` + `src/velo/lang/vmdebug.c`** — the session:
  `velo_lang_debug_attach`/`_detach` (two hooks — `arm`, run once before any
  task is queued, and `poll`, run on every controller dispatch),
  `_break_set`/`_break_clear_all`/`_break_count`, `_targets_set`,
  `_stopped`/`_resume`, and `_unpausable_hits`. Plus the VM's side of the seam
  (`_arm`, `_controller_queue`, `_disarm`, `_displaced`, `_should_stop`,
  `_stop_record`, `_stop_clear`).
- **`VELO_OP_BREAK`** (`include/velo/lang/bytecode.h`) — never emitted by the
  compiler; patched over an existing instruction, `arg` indexing the session's
  displaced-instruction table.
- **`src/velo/lang/vm.c`** — the `VELO_OP_BREAK` arm, `VM_OUTCOME_PAUSE` and its
  park (`lang_vm_debug_park`, shared by the top-level and child run_fns),
  `vm_state_t::dbg_resume_at1`, the `_stop_clear` call on both unwind entries,
  `velo_lang_debug_vm_state_of` / `_vm_nframes`, and the three run edges in
  `velo_lang_vm_run` (arm before queueing, controller queued ahead of the entry
  task, disarm after the engine stops).
- **Pins:** `tests/unit/test_lang_debug.c` (nine cases) over
  `tests/lang_cases/debug.velo` (three fixtures). The slice's own acceptance is
  one case end to end: a program pauses at a line, the slice-1 enumeration
  cursor shows it `W` (future-parked), `velo_lang_debug_vm_state_of` resolves
  its state through the registry, it continues, and it prints exactly what an
  un-paused run prints. Plus the `kill`-a-paused-task case, a stop inside a
  SPAWNED CHILD (which is also the first use of DEC-D0-SCOPE's target SET —
  the default target is the entry task alone), and the abandoned-debuggee case
  of deviation 9.

**Where it deviates from the sketch above, and why.**

1. **NO VELO BINDING — the slice is a C API only.** A `debug.break_set` row
   would be the first in the `debug` stdlib module whose ANSWER depends on the
   backend (DEC-D0-BACKEND: VM-only), and that module's thirteen existing rows
   are pinned by a codegen-parity case asserting the two backends answer
   IDENTICALLY. A row that cannot satisfy its own module's gate is the backend-
   divergence trap wearing a stdlib hat. D2 is the consumer that decides the
   velo-visible verb set; the naming room (`debug.break_*`, `debug.locals_*`)
   is reserved and unused.

2. **The re-dispatch sub-choice §7 left open: EXECUTE THE SAVED ORIGINAL, by
   re-pointing the dispatch loop's instruction pointer and jumping back into
   the switch** (a `dispatch:` label above it). The alternative —
   single-step-over-the-patch: restore, step one instruction, re-patch — needs
   the VM to stop again after exactly one instruction, which is a second
   mechanism with a second cost. This one costs the hot path NOTHING: `in` was
   already a pointer variable, so the arm assigns it the table's copy and
   `goto`s. The loop-top checks the jump skips are exactly the two that are
   already satisfied — the operand-stack headroom test covers ONE instruction
   and a BREAK pushes none, and `pc` has already been range-checked.

3. **The set-time no-park fence CANNOT BE COMPLETE, so there is a run-time belt
   and it is the load-bearing half.** §3.3 reads as though `no_park` were a
   property of a function; it is a property of the execution CONTEXT. An
   ordinary top-level task called from `__str__` runs inside the dunder
   sub-VM, so `break_set` accepts a breakpoint there (correctly — the function
   is perfectly breakable when called normally) and the hit arrives with
   `no_park` set. The belt refuses the stop and counts it in
   `velo_lang_debug_unpausable_hits`, so a user gets the difference between
   "your line never ran" and "it ran somewhere nothing can stop". **Removing
   the belt SEGFAULTS** (teeth-checked: exit 139, the exact class `no_park`'s
   own comment records — rejecting a park after the fact).

4. **THE DESIGN'S NOUN NEEDED A REGISTRATION HOLDER.** §6 says the noun is "a
   task id that is stable across the request — the id `kill` and `proc`
   accept". Registration in `g_velo_task_registry` is ON DEMAND
   (`velo_task_registration_acquire`, used by nurseries and shell jobs), so a
   VM entry task that never opens a `with Domain()` **is not registered and its
   `VELO_TASK_INDEX` reads 0** — an id `kill` rejects and `proc` cannot
   resolve, shared by every other unregistered task. A debug session therefore
   becomes a HOLDER of the debuggee's registration for its lifetime, which is
   exactly what the holder-counted seam exists for; `_disarm` releases it. This
   is not a protocol change — it is the existing mechanism, used as intended —
   but it was invisible until a `kill` on a paused task was actually attempted.

5. **The engine-idle hazard (§4.3) is closed by the CONTROLLER, i.e. by
   DEC-D0-ATTACH option (a), not by a `has_debug_session` idle-predicate
   term.** `velo_lang_vm_run` queues a light controller task — running the
   session's `poll` hook and yielding — AHEAD of the entry task, and the FIFO
   ready band is what guarantees a breakpoint is installed before the
   debuggee's first dispatch. It keeps `velo_scheduler_has_tasks` true, so the
   pairless single-core engine `velo prog.velo` boots cannot take its exit arm
   under a paused task. The idle-predicate term would have kept the engine
   alive but left nobody to issue the continue; something has to be runnable
   regardless. **Cost, stated:** while a session is attached the engine never
   idles. A debugger with nothing left to do returns false from `poll` and the
   controller retires, restoring ordinary idling for the rest of the run.
   Teeth-checked: without the controller the paused run's engine tears down and
   two cases fail.

6. **`break_clear_all` REFUSES while a task is stopped.** The resume is told
   from the stop by a per-task record of the pc (`vm_state_t::dbg_resume_at1`)
   — per-task rather than per-session because two tasks may be stopped at the
   same site in the same shared chunk. The one hole in that record is
   un-patching UNDER a stopped task, so that nothing ever consumes it and the
   NEXT stop at that pc is swallowed. Refusing the clear is the whole of the
   fix and costs a debugger nothing: resume, then clear.

7. **The unpausable tally SURVIVES a detach** (only `attach` zeroes it). Found
   the hard way: a debugger that gives up ends its session BY detaching, so
   zeroing there wiped the one number that distinguishes "reached somewhere
   nothing can stop" from "never reached" — the act of asking destroyed the
   answer.

8. **`velo_debug_vm_state_of` became `velo_lang_debug_vm_state_of` and lives in
   the LANG layer**, not in core beside `velo/debug.h`. Every type slice 2
   names — a chunk, a program, a `vm_state` — is the VM's, and core cannot see
   any of them; the layer flags would turn the alternative into a link failure
   rather than a convention. It has TWO arms, not one: `lang_vm_run_fn` and
   `lang_vm_child_run` are distinct task types with distinct enclosing structs,
   so a shared container-of would hand back a `vm_state` at the wrong offset.
   For the same reason **both run_fns carry the PAUSE arm** — an outcome
   without an arm does not suspend, it falls through to the DONE path and
   resolves the child's future with a zero result (#60's own lesson).

**Fences held.** A breakpoint in a generator or dunder body is refused at set
time with a distinct reason. Only ONE task stops at a time (DEC-D0-SCOPE taken
literally); a second target hitting a breakpoint runs through and is counted.
The debugger's park is **UNBOUNDED**, unlike every other park in the VM: a
Domain deadline must not resume a stopped task behind the debugger's back —
which is DEC-D0-TIME (a) exactly, and §4.4's consequence is unchanged and
un-suppressed. **Wall time passes across a pause: the next park after the
continue sees an expired deadline, so a bounded `with Domain(50ms)` block is
effectively un-debuggable, and the mailbox-overflow hazard of pausing a
receiver (§4.2) stands as stated.** Both belong in the debugger's own help text
when D2 gives it one.

**One measured surprise, and it cost the first version of the pin its teeth.**
The obvious poll hook resumes the task and detaches in the same dispatch — and
detaching un-patches the site, so the woken task runs the RESTORED original and
the resume-through-the-patch path never executes at all. Every assertion still
passed with that path neutered. The pin now keeps polling for a while after the
resume, and the fixture PRINTS the value the displaced instruction computes, so
a patch that stops correctly but never runs what it displaced fails loudly
(measured `before\n1042\n` against `before\n42\n` — a corrupted operand stack,
not a missing line).

**Three more, added by the review pass.**

9. **ABANDONING A STOPPED TASK MUST NOT LOOK LIKE SUCCESS.** MEASURED: a poll
   hook that detaches while a task is paused (or that merely retires the
   controller, letting the pairless engine idle out from under the parked task)
   made `velo_lang_run_source_vm` return `VELO_SUCCESS` with the task's
   zero-initialised `None` — an ANSWER for a program that never reached its
   `return` and printed nothing. A `velo prog.velo` host would have printed `0`
   and exited 0. `velo_lang_vm_run` now fails the run with "the debugger
   detached while the task was stopped".

   **THE PREDICATE HAS TWO TERMS AND THE SECOND ONE HAD TO MOVE OFF THE TASK.**
   `_detach` CLEARS the session's stop, so `velo_lang_debug_stopped()` alone
   misses the commonest way to abandon a debuggee. The first attempt at the
   second term read the task's own `dbg_resume_at1` — and a review pass showed
   that was WRONG in the dangerous direction: the documented order is "resume,
   then clear", and `break_clear_all` un-patches the site BEFORE the woken task
   reaches it, so the task never re-enters the BREAK arm, the field stays set,
   and a **correct** run was condemned (measured: rc 1304 with the full correct
   output). Abandonment is a property of what the DEBUGGER did, so the latch
   (`velo_lang_debug_abandoned`) lives on the SESSION and is set where the
   debugger acts. `_stop_clear` deliberately does not set it: a task killed at a
   stop unwinds and cleans up properly, which is not abandonment. Both terms are
   separately pinned — deleting either fails exactly one case, and a different
   one each time.

10. **The armed program is a FENCE, not advice.** A breakpoint row holds a raw
    borrowed `velo_chunk_t *` with no lifetime link to the program it points
    into, and `detach`/`disarm` WRITE through it. `break_set` now refuses any
    program but the one `_arm` was handed, so a row set outside a run cannot
    outlive its chunk.

11. **Two aliasing guards on registry index 0.** If the registration acquire
    fails (a full registry) `entry_task_id` stays 0 — which is the index EVERY
    unregistered VM task reads, so the default target would silently become
    "all of them" and `_stop_clear(0)` from any unwinding VM task would clear
    whatever stop was outstanding. `is_target` and `_stop_clear` both refuse 0.

**OPEN DEFECT — ABANDONING A STOPPED SPAWNED CHILD IS UNSAFE, AND IT IS NOT
FIXABLE INSIDE THIS SLICE.** Reproducer: the `pause_in_a_spawned_child` fixture
with the probe's `.widen_targets = true, .abandon = true`. Two measurements,
both under ASan:

- **As it stands: a heap use-after-free.** The freed block is the ENTRY task
  (`vm.c`'s `calloc`), not the child. `velo_nursery_init` acquires a
  registration for the OWNER, released only at scope fini — which never runs for
  a Domain whose child was abandoned. So the entry task's slot outlives
  `_disarm`'s `velo_task_registration_release` (that drops the SESSION's holder;
  the nursery's remains), its last reference is `velo_task_destroy` in
  `velo_lang_vm_run`, and it is retired to QSBR limbo with the slot still
  populated. `velo_scheduler_destroy`'s stray sweep then finds the slot and
  releases it for real, and the limbo entry is freed a second time. This is the
  CLAUDE.md contract "a task's registry slot must be cleared before its last
  release", broken by a holder that belongs to the NURSERY, not to the debugger.
- **Force-clearing the entry task's slot in the abandoned-stop teardown removes
  the use-after-free and leaves a 67,360-byte LEAK in 3 allocations** — the
  abandoned child's own stack, frame array and locals arena. A task that never
  resumes never runs `vm_state_fini`. The leak is inherent to abandoning a
  stopped child; the use-after-free was merely aborting the process before LSan
  could report it.

So the fix is neither "unregister the stopped task" (done here anyway, as the
contract asks — but it clears the CHILD's slot, and the offender is the entry's)
nor a one-line extension of it. It needs a ruling on what an abandoned stopped
task's VM state should do, which is the same question `docs/async-terminate.md`
answers for the give-up edge ("releases NOTHING a live child can reach") and
which this slice must not answer unilaterally.

**DEC-D0-ABANDON — RULED (user, 2026-09-03).** Three parts, mirroring the
async-terminate give-up edge:

1. **The use-after-free is fixed** by force-clearing the ENTRY task's registry
   slot in the abandoned-stop teardown (measured ASan-clean above). That is the
   memory-corruption half and it ships as its own small slice.
2. **The 67,360-byte leak stays, deliberately.** An abandoned stopped child's
   header still exists and the scheduler-teardown paths may still run its
   `terminate:` cleanup, so freeing the VM state (stack, frame array, locals
   arena) from outside trades the leak for a double-free at teardown — exactly
   the "releases NOTHING a live child can reach" rule. A handoff flag letting
   the child's cleanup skip externally-freed state would be a new cross-layer
   protocol to save 67 KB on a path that is C-API misuse to begin with:
   declined.
3. **The contract stands: resume or kill a stopped task, never abandon it.**
   The leak edge is avoidable in practice — a debugger-stopped task is parked
   on a future the SESSION owns, so a deterministic resume-to-terminate is
   always available (D2's `quit` already does kill-then-detach with the
   child-in-Domain refuse fallback); `velo_nursery_abandon` exists for wedged
   tasks, which a stopped one is not. Making `velo_nursery_abandon` itself
   refuse a debugger-stopped task was considered and DECLINED: it couples the
   nursery to debugger session state, an upward dependency the layer rules
   forbid.

**Part 1 SHIPPED.** `abandon_stop` (`src/velo/lang/vmdebug.c`) now
force-clears the entry task's registry slot too — `velo_task_unregister_task`,
the same unconditional identity-guarded clear already used on the stopped
task — whenever the abandoned stop belongs to a spawned CHILD (the stopped
task's id differs from the entry's). Pinned by
`test_debug_abandoning_a_stopped_spawned_child_force_clears_the_entry_slot`
(`tests/unit/test_lang_debug.c`), which teeth-checks clean (a revert of
`vmdebug.c` alone reproduces the heap-use-after-free at
`velo_task_mailbox_of` under ASan) and passes green under `build-asan` with
LeakSanitizer left ON — the deliberate 67,360-byte leak from part 2 is masked
for that one case only, via `__lsan_disable`/`__lsan_enable` bracketing the
run, exactly because this case (unlike the give-up edge's text-only pin) has
to actually execute the abandon path to prove the UAF is gone.

**Not here, recorded for the next slice:** the belt's `vm->owner != NULL` term
is structurally required — it is what stops `velo_lang_vm_exec`'s engine-free
path returning PAUSE to a driver with no task to park — but is unpinnable
through this API, since `no_park` covers every context the session can
currently reach; the armed-program fence (10) is likewise unpinned, since no
case sets a breakpoint on a program the session was not armed on. The session
is unsynchronised process-global state, safe today only because a VM task never
leaves the single-core engine `velo_lang_vm_run` boots (the tiered boot pins
the steal domain to 1); that precondition is documented, not asserted.

### Slice 3 — step — **SHIPPED**

As landed, with the deviations argued below:

- **`include/velo/lang/vmdebug.h` + `src/velo/lang/vmdebug.c`** —
  `velo_lang_debug_step(task_id, kind)` (the three kinds `_INTO` / `_OVER` /
  `_OUT`, the four results `_OK` / `_NOT_STOPPED` / `_NO_SESSION` /
  `_NO_MEMORY`), `_step_site_count`, `_step_pending`, and a `reason` column on
  `velo_lang_debug_stop_t` (`velo_lang_debug_stop_reason_t`: BREAKPOINT or
  STEP). Internally: a session-owned `debug_step_site_t` table, `step_arm` /
  `step_disarm` / `step_walk_sites` / `step_wants` / `patch_is_breakpoint`, and
  a `patched` flag on the breakpoint row.
- **`src/velo/lang/vm.c`** — ONE call site changed:
  `velo_lang_debug_should_stop` now takes the patch index and the VM's live
  `nframes` as well. No new opcode, no new outcome, no new park; a step reaches
  the debugger through exactly the machinery slice 2 built.
- **Pins:** eight cases in `tests/unit/test_lang_debug.c` over two new
  `tests/lang_cases/debug.velo` fixtures (`step_over_a_call`,
  `step_through_a_branch`) plus the existing `helper_called_from_dunder`.

**Where it deviates from the sketch above, and why.**

1. **A STEP PATCHES EVERY STATEMENT OF THE PROGRAM, NOT "the current chunk".**
   §1.2's sketch said "patch a BREAK at every position-table row start in the
   current chunk". That is enough for `step over` inside one function and for
   nothing else: `into` must catch a callee whose chunk is not the current one,
   and `out` must catch a CALLER whose chunk likewise is not. Both would need
   the sketch's scheme extended with "…plus the first row of every other chunk,
   plus the caller's resume pc", i.e. three special cases keyed on the step
   KIND. Patching every eligible row in every function of the armed program is
   one rule instead of three, and the predicate — the frame-count comparison —
   is then the ONLY thing that differs between the kinds. Corpus scale says it
   is affordable: 2,386 statement sites across all 168 examples, ≈14 per
   program (§1.3's measurement, taken for the native backend, counts the same
   things).

2. **STEP SITES ARE NEVER UN-PATCHED MID-SESSION, and that is a correctness
   choice with a stated cost, not an omission.** §1.2 said "un-patch on the next
   stop", which is exactly what deviation 6 of slice 2 forbids: a paused task
   tells "stop again" from "run through" by the pc it recorded at the pause
   (`vm_state_t::dbg_resume_at1`), and restoring instructions under it strands
   that record — the next stop at the same site is swallowed. The next stop is
   precisely where the un-patch would happen, so "un-patch on the next stop"
   un-patches under a stopped task by construction. The alternatives were a
   conditional un-patch that spares the stopped site (which then needs a fourth
   piece of state to remember the one patch nothing tracks) or a new VM seam to
   clear the per-task record from the session. Keeping the patches costs
   THROUGHPUT ONLY: after the first step of a session, every statement of the
   program dispatches through the BREAK arm until detach, so a later `continue`
   runs slower than an un-stepped one. A debug session is not a throughput
   context; a swallowed stop is a wrong answer. `velo_lang_debug_disarm` and
   `_detach` are the two teardowns, and they run only when nothing will resume.
   The bill in full, since "dispatches through the BREAK arm" understates it:
   one arm dispatch per statement, PLUS a 32-row site scan per hit — but only
   when a breakpoint is set at all, since `nbps == 0` short-circuits it, and
   that is the common case and the whole of a plain step session.

3. **ONE INDEX SPACE OVER TWO TABLES, split at
   `VELO_LANG_DEBUG_MAX_BREAKPOINTS`.** The BREAK instruction's `arg` already
   named the displaced-instruction row; a step site needs the same thing, but
   32 fixed slots cannot hold a program's worth of statements. Below the split
   the index is a breakpoint slot, at or above it a step site — so
   `velo_lang_debug_displaced` stays one function, the VM's arm is unchanged,
   and the session (which is the only party that needs to know which is which)
   answers it for itself.

4. **A BREAKPOINT SET AFTER A STEP CANNOT OWN ITS SITE, so it SHADOWS.** Once
   stepping has patched every statement, `break_set` at any of them would save
   the `VELO_OP_BREAK` as "the original" and lose the instruction for good —
   the identical accident the `ALREADY` answer prevents between two
   breakpoints, arriving from a new direction. The row is recorded with
   `patched = false` and recognised by SITE instead (`patch_is_breakpoint`
   scans the 32 rows by `(chunk, at)`), so a breakpoint set after a step
   behaves exactly like one set before, and `break_clear_all` leaves the step
   site's patch alone. Teeth-checked BOTH ways: dropping the site scan makes
   the stop report STEP instead of BREAKPOINT, and letting `break_set` patch
   anyway faults the run with "a debugger breakpoint outlived its table".

5. **WHO WINS WHEN BOTH WOULD STOP: the BREAKPOINT names the stop, and the
   step is consumed either way.** There is one stop to have. A step that landed
   on a breakpoint has arrived where the user was already waiting, and
   reporting it as an anonymous step would hide that — so `reason` is a column
   on the event rather than a question a debugger has to answer by
   re-deriving. Leaving the step active instead would make the NEXT `continue`
   behave like a step nobody asked for.

6. **A STEP PASSING THROUGH A NO-PARK CONTEXT IS NOT COUNTED IN
   `unpausable_hits`, which is why `should_stop` now takes the patch index.**
   The belt refuses the stop identically for both — that half is unchanged and
   still load-bearing. But the tally answers ONE question, "the breakpoint you
   set was reached somewhere nothing can stop", and a step patches every
   statement: a single `print(p)` of a struct walks a `__str__` sub-VM into an
   ordinary helper whose statements are all patched, so counting step passes
   would bury the answer under hits nobody asked for. Pinned: stepping over
   `print(p)` in `helper_called_from_dunder` leaves the tally at 0 and the step
   still lands, at the next statement that CAN stop.

7. **CLEARING A BREAKPOINT WHILE STEPPING IS ARMED HANDS ITS SITE TO THE STEP
   TABLE rather than restoring the instruction — found by the review pass, and
   REPRODUCED before it was fixed.** The step walk skips a site *because* a
   breakpoint already holds it, and `step_armed` is one-way, so a plain restore
   left that statement neither a breakpoint nor a step site: stepping never
   visited it again for the rest of the session. Measured on a loop body cleared
   after one step — it executed three more times and was stepped onto zero. That
   is the same swallowed-stop class deviation 2 argues against, arriving from
   the direction deviation 2 did not consider. The adoption is the SAFE half of
   the un-patch problem: `break_clear_all` already refuses while a task is
   stopped, so there is no recorded resume pc an adoption could strand. A growth
   failure falls back to the restore — a degraded step walk, never a corrupted
   chunk. Pinned by the site count (`sites_armed + 1`) AND by the loop body
   still being visited; each half fails on its own with the adoption neutered.

8. **The step-arm skips a body that cannot park** (`fn_cannot_park`, the same
   predicate `break_set` uses at set time) — and this one is
   **UNPINNABLE BY CONSTRUCTION**, recorded rather than claimed as coverage: a
   generator body always runs under `no_park` (its frame, pushed on the
   consumer's `vm_state` above the generator floor, #568 S6) and a dunder
   always through the dunder sub-VM, so the run-time belt refuses those stops anyway and
   removing the fence changes no observable behaviour. It stays because it
   mirrors the set-time fence and because patching thousands of sites that can
   only ever be refused is waste, not because a test says so.

**Fences held.** No `stepi`, hidden or otherwise: the position table is per
STATEMENT in both backends, and a debugger stepping by instruction would invent
a second unit of source granularity (§3.2). No velo binding (slice 2's
deviation 1 stands — D2 decides the verb set; `debug.step_*` naming room stays
reserved and unused). No new per-task scheduler-side registration: a step is a
RESUME with a landing condition, so it rides the same debugger-owned future.
DEC-D0-TIME is unchanged and gets worse in the obvious way — every step is
another pause, so wall time accumulates across a stepping session and a bounded
`with Domain()` is even less debuggable than one pause made it.

**What a step does at the edges, all measured rather than asserted.**

- **A `return` lands in the CALLER**, at its next statement — one level
  shallower, which every kind admits. Nothing implements that; it is what "the
  next position row" means once the frame has popped.
- **A `STEP_OUT` at the entry depth never lands**, because no frame is
  shallower than the entry body, and the program simply runs to its end. The
  same is true of a `return` from the entry frame under any kind. Pinned as an
  outcome rather than left to be discovered as a hang.
- **A line can be visited TWICE for one execution of it.** MEASURED: an
  `if`/`else` emits its jump-over-the-else at the `if`'s own restored position,
  so stepping the taken branch shows `if` -> body -> `if` -> next. (A bare `if`
  emits no instruction there and shows the line once — also measured.) Pinned
  rather than filtered: a same-line filter would tidy this away and would also
  swallow the second iteration of a loop, which is a stop a user very much
  wants.

**Interaction with the OPEN DEFECT below: none, and deliberately so.** Stepping
adds no abandon path — `velo_lang_debug_step` only ever resumes a task the
session is already stopping, and the two teardowns it touches are the ones
slice 2 already owns. A step outstanding against a task that is `kill`ed is
dropped by `_stop_clear` (otherwise it would sit armed against an id the
registry is free to re-issue), which is the one new line on any teardown path.
The defect's reproducer and its ruling are unchanged.

**Not here, recorded for the next slice.** `step_wants`' `task_id` term — a
step is issued against ONE task, and another task running the same shared chunk
must not consume it — is structurally required but UNPINNED: with the default
target set, `is_target` already filters to the entry task, so a case that
discriminates the two terms needs two sibling children racing the same
statement, which is a timing-dependent pin rather than a deterministic one.
It joins slice 2's `vm->owner != NULL` term and the armed-program fence on the
same list.

### Slice 4 — locals debug info — **SHIPPED**

As landed, with the deviations argued below:

- **`include/velo/lang/bytecode.h`** — `velo_local_entry_t`
  `{name, len, first_defined_at, type}`, exactly the sketch's row, as the
  chunk's `locals` / `nlocals` / `locals_cap`. Recorded unconditionally
  (DEC-D0-DEBUGINFO (a)).
- **`src/velo/lang/compiler.c`** — the slot table MOVED into the chunk:
  `local_append` / `local_define` take the slot's static type and stamp its pc,
  `local_temp` is the anonymous-slot spelling, and `velo_chunk_free` is now its
  one owner. `compiler_t::locals` / `local_count` / `local_cap` are gone, and so
  is `velo_chunk_t::num_locals`.
- **`src/velo/lang/typecheck.c`** — ONE line: the loop variable's element type
  is recorded on the FOR node (see deviation 3).
- **`src/velo/lang/vm.c`** — nine accessors beside `velo_lang_debug_vm_nframes`:
  `_frame_locals`, `_local_name`, `_local_defined`, `_local_type`, and the five
  value columns `_local_kind` / `_int` / `_float` / `_bool` / `_str`, over one
  shared bounds check.
- **Pins:** six cases in `tests/unit/test_lang_debug.c` over three new
  `tests/lang_cases/debug.velo` fixtures (`locals_of_a_frame`,
  `locals_in_a_generic_clone`, `locals_across_a_loop_back_edge`).

**Where it deviates from the sketch above, and why.**

1. **THE TABLE IS THE SLOT COUNT — `num_locals` IS GONE.** The sketch reads as
   "a debug table beside the existing count", and that is two spellings of one
   number: `num_locals` was a high-water mark written *inside* `local_append`,
   so it was always exactly the row count. Keeping both would have let a future
   grower increment one and not the other, and nothing would notice until a
   frame was allocated a slot short. The compiler's own `co->locals` array is
   gone the same way — it held `{name, len}` for the identical rows — so
   `local_get` scans the chunk directly and `velo_chunk_free` is the ONE
   destructor (the two `free(co.locals)` sites are deleted). Net: one array
   where there were two, and a compile-time peak that is *lower* than before.

2. **THE VISIBILITY TEST HAS THREE TERMS, AND EVERY ONE OF THEM WAS FOUND BY A
   MEASUREMENT RATHER THAN CHOSEN.** §2.3 says "a per-slot `first_defined_at`
   pc" and leaves the comparison implicit; every simpler spelling is wrong in a
   way a debugger user would see. The landed rule is
   `at == 0 || at < pc || slot is not None`.

   - `pc >= at` reports a CALLER's pending binding as bound — `a = pick(7)`'s
     row IS the `STORE`, and the `CALL`'s resume point is that same
     instruction, so a debugger stopped inside the callee shows `a` as already
     assigned. Measured; it is what the first version did. Hence the STRICT
     comparison.
   - `at < pc` alone breaks PARAMETERS, whose row is 0 and which are in scope
     at instruction 0 — measured on a breakpoint at a body's first statement,
     where the parameter read as not-yet-defined. Hence `at == 0`, and that is
     a category rather than a sentinel: **no body binding can be created at pc
     0**, because every binding form emits its value before defining the slot.
     That is the one claim here an argument alone would not settle, so it was
     SWEPT — a probe flagging any named binding created at pc 0 outside the
     parameter/capture loops, over `examples/`, `apps-velo/`, `modules/` and
     the stdlib, reported **nothing** — and then made permanent as an assert on
     a `prologue_done` flag, so a future eighth binding site cannot break it
     silently.
   - **A pc-only rule is FORWARD-ONLY, and a loop back edge runs backwards.**
     Found by the review pass, and it is the sharpest thing in the slice: a
     variable first bound INSIDE a loop body has its row above the body's top,
     so at the top of iteration 2 the frame's pc is BELOW the row and the
     accessor answered "not yet defined" for a slot holding iteration 1's
     value. MEASURED over three turns: `defined 0` beside a value of 10, then
     20. "A variable assigned in a loop, inspected on the next iteration" is
     one of the commonest things a debugger is pointed at, so the third term
     makes the answer about the SLOT — a non-None slot was written by a `STORE`,
     since `frame_locals_alloc` zeroes and `VELO_LANG_NONE == 0` — rather than
     about the control flow that reached it. It adds no false positive for the
     same reason.

   All three terms are separately pinned, and each fails exactly one case.
   Isolating the `at == 0` one needed a parameter that is IN SCOPE and yet
   reads None (a struct-typed parameter passed `None`), because the third term
   otherwise carries every parameter on its value — the pin was toothless until
   the fixture had one, and the teeth check said so.

3. **THE ONE CHECKER CHANGE IS THE LOOP VARIABLE, AND IT WAS PROVEN INERT FOR
   CODEGEN BEFORE IT WAS KEPT.** Every other binding site already had a node
   carrying the checker's answer — a param's, a `let`'s annotation or
   initializer, a `match` pattern, a dict-pair value target. A single `for`
   variable has no node at all: its name lives in the FOR node's own `text`.
   The alternatives were to derive the element type from the iterable in the
   compiler — a second copy of a rule the checker computes and codegen's
   `binding_ctype` already re-derives — or to leave the commonest local in the
   language untyped. So the checker records `elem` on the FOR node, one line
   beside the `sym_define` that consumes the same value. **MEASURED: the
   emitted C is byte-identical for all 168 `examples/`, plus `apps-velo/`,
   `modules/` and the stdlib** — an `rtype` on a statement node is something no
   codegen path reads, and that was checked rather than argued.

4. **A NEW `x = e` BINDING TAKES ITS TYPE FROM THE INITIALIZER**, because the
   checker stamps an assign TARGET only when it already had a symbol for it —
   a first binding is inferred into the symbol table and the node keeps no
   record. Without the fallback the single commonest unannotated shape in the
   corpus (`h = spawn … inside d`) landed untyped: **static-type coverage of
   named slots measured 88.2 % before the fallback and 98.4 % after.**

5. **A `let`'s ANNOTATION IS READ BEFORE ITS INITIALIZER**, which is the only
   ordering the two sources can disagree about: `widened: float = 3` records an
   int on the initializer and a float on the annotation. Pinned with that exact
   shape — the earlier fixture set could not tell the two orders apart, and the
   teeth check said so.

6. **A TYPE IS A POINTER; A VALUE IS A COPY.** `velo_lang_debug_local_type`
   hands back the borrowed `const velo_lang_type_t *` — one accessor instead of
   a column per property, because a debugger needs `Array[F32]`'s dtype, rank
   and shape and DEC-D0-VALUE's fixed-column shape would have to grow a native
   for each. That is safe precisely because a type is compile-time data with the
   chunk's lifetime, the same pointers `print_types` and `param_types` already
   hold. The VALUE side is the opposite and deliberately so: fixed scalar
   columns, and `_local_str` COPIES into a caller buffer rather than lending a
   pointer into the paused task's string pool — the discipline
   `velo_lang_debug_stop_t` states about itself, and the lifetime rule
   DEC-D0-VALUE (c) exists to defer.

7. **A COMPILER TEMPORARY ANSWERS A NULL NAME, NOT AN EMPTY SLICE.** The rows
   are real slots (a `match` subject, a comprehension collector, a chained
   comparison's middle operand — nine sites), and handing back a zero-length
   name would make a debugger print a nameless variable rather than skip a row
   that is not a variable at all. Measured on the corpus: **1,602 slots, 89.1 %
   of them named.**

**Fences held.** No velo binding — slice 2's deviation 1 and slice 3's fence
both stand, and `debug.locals_*` naming room stays reserved for D2, which is
the consumer that decides the verb set (every answer here is VM-only, so a row
could not satisfy the `debug` module's both-backends-agree parity gate). No
tensor statistics: DEC-D0-VALUE names `array_min/max/mean/nan_count` as D2's
point, and the slice-4 fence is "names + types + scalars" — a debugger can now
see that a local IS an `Array[F32]` of a known shape, which is exactly the
prerequisite D2 needs and nothing more. No codegen change; `--emit-c --debug`
remains the recorded future shape (DEC-D0-BACKEND (c)). No new per-task
scheduler-side registration: nothing here parks, allocates or mutates.

**THE CHUNK-SIZE COST, MEASURED RATHER THAN ESTIMATED — AND THE TABLE IS
TRIMMED SO THE MEASUREMENT IS THE TRUTH.** Over all 168 `examples/` compiled
for the VM: **1,602 local slots across 658 functions — 24 bytes each, 38,448
bytes for the whole corpus, a mean of 229 bytes per program.** The first
version of that number was the USED rows, and the review measured what was
actually HELD: growth doubles from 8 while the mean function has 2.4 slots, so
the corpus held 4,016 rows of capacity — **96 KB, two and a half times the
figure DEC-D0-DEBUGINFO (a) was being argued on**. One `realloc` down to
`nlocals` at the end of each compile (`local_table_trim`, called from both
`compile_one` and `compile_lambda`) makes held equal used: re-measured,
capacity is now 1,602 rows exactly. For scale, in the same measurement the position table (already
unconditional) is 3,032 rows / 72,768 bytes and the bytecode itself is 14,161
instructions / 113,288 bytes. So the always-on locals table is **a third of the
position table and a third of the code**, at compile time only, on a backend
that always compiles from source in-process. §2.3's "tens of bytes per
function" was right; the number is 58 bytes per function, 229 per program.

**Static-type coverage, also measured:** 1,404 of 1,427 named slots (98.4 %)
carry a `const velo_lang_type_t *`. The 23 that do not are the two binding
forms the checker records nothing for and that were left untyped ON PURPOSE
rather than re-derived: a **comprehension binder** and a **`select` case
capture**. Codegen owns a derivation for each (`binding_ctype`,
`select_capture_ctype`); copying either into the compiler is the "condition
spelled twice" trap, and the honest fix is to have the checker record them the
way deviation 3 does for `for` — a one-line change per form, in a slice that
has a consumer asking for it.

**What is NOT here, recorded so the next slice does not re-derive it.**

- **No frame position and no frame NAME.** A debugger can enumerate frame *k*'s
  locals but cannot ask which function or line frame *k* is at, so an outer
  frame is anonymous. Both are one accessor each over data the chunk already
  has (`velo_chunk_position`, and the function table's `name`), and both belong
  to a STACK TRACE — `stackTrace`/`scopes` in DAP terms — which is D3's surface,
  not this fence's.
- **`cc_resolve_tvar` in `local_append` is UNPINNED and measured INERT.** It
  mirrors what every other type-reading site in `compiler.c` does
  (`node_type_kind`), and it is there so a specialized generic body cannot land
  a type VAR — which prints as `T` — in the table. Probed across the whole
  corpus AND a generic struct method: **no local ever receives a raw VAR**,
  because front-end monomorphization substitutes each clone's nodes before the
  compiler sees them. Kept for the reason slice 3's deviation 8 keeps its
  step-arm fence, and recorded rather than claimed as coverage.
- **`compile_lambda`'s `memset` would orphan the table if one lambda node were
  compiled twice.** The old code freed the compiler-side array unconditionally;
  the array now lives on the lambda's chunk, and `compile_lambda` zeroes that
  chunk on entry. The only caller that could compile a node twice is the
  multi-slot generic-specialization path, which is measured DEAD on the whole
  corpus — and `code` / `consts` / `positions` would leak there identically, so
  the new array joins a pre-existing hole rather than opening one. Recorded so
  that whoever revives that path knows the `memset` is the wrong reset.
- **`local_get` refuses an empty name.** `memcmp(_, _, 0) == 0` would otherwise
  hand a caller asking for `""` the first anonymous slot. No caller passes one,
  so it is unpinnable; it is there because the table now has a second reader.

**The OPEN DEFECT of slice 2 is untouched and unchanged**: abandoning a stopped
task inside a `with Domain()` is governed by DEC-D0-ABANDON (RULED
2026-09-03: resume or kill it, never abandon it).

---

**D0 IS COMPLETE.** Four slices: enumerate (slice 1), stop and continue
(slice 2), step (slice 3), inspect (slice 4) — which is §6's whole table, VM
side, as a C API with no protocol and no velo binding. What D2 can now build
on: a task list with state, a breakpoint by `path:line`, a stop event with a
reason, three step kinds, a frame depth, and a stopped frame's locals by name
with their static types and scalar values. What it will find missing, all
recorded above and none of it accidental: the frame's own position and name,
a stop QUEUE (only one task stops at a time), tensor statistics, a velo
binding, and any answer at all on the native backend.

**D2's design round is `docs/debugger-repl.md`**, and it answers every item on
that list — including one this file got wrong in the safe direction: the fence
"a velo binding would be the `debug` module's first backend-dependent row"
(slice 2's deviation 1, restated in slices 3 and 4) is keyed on the wrong axis.
A row's answer depends on the SESSION, which is process-global state, not on
the backend the *debugger* compiled under; what depends on the backend is
whether a DEBUGGEE can be stopped, which is DEC-D0-BACKEND (a) and which no row
asks. The census also measured that the alternative the fence implied — a
VM-only row — is not expressible at all: an unbound `@native` row is a
typecheck error on both backends even when uncalled, and codegen emits
`row->cname` with no NULL guard. The reversal is put to the maintainer as
DEC-D2-BINDING rather than taken here.

### Deliberately NOT in v1
- Native execution control (DEC-D0-BACKEND).
- Stop-the-world (§4.1).
- Watchpoints, conditional breakpoints, expression evaluation at a stop.
- Any wire protocol. v1 is a C API plus velo bindings; D2 shapes the first
  protocol and D3 tells us what was REPL-specific — which is the D-track's own
  stated argument for the ordering.
- Debugging the debugger (§1.4).

---

## 8. The DEC questions

### DEC-D0-BACKEND — VM-only, native hooks, or both?

**(a) VM-only (recommended for v1).**
Cost: zero on the native backend; `velo prog.velo` is debuggable, `--emit-c`
binaries and velo-written shell commands are not (§1.4). Effort: the four
slices above.

**(b) Emitted native hooks, runtime-gated.**
One call per statement at `lower_native_stmt` — **2,386 sites across
`examples/`, 166 in the largest program** (measured). Code size is a non-issue;
the optimisation barrier is not, and it would force the N3 fusion arm off
whenever debug is compiled in, generalising the existing
`if (!velo_lang_trap_numeric_enabled() && …)` guard (`codegen.c:17050`) from one
site to every statement. Effort: emitter arm + gate + a whole second
inspection story (a native task has no frame array and no value pool — locals
are C variables in a struct, and the emitter's name allocation is per
`(name, identity)`), which is *much* larger than the VM half. Not a slice; an
epic.

**(c) Emitted native hooks, BUILD-time (`--emit-c --debug`).**
Zero cost for every binary that does not ask. You rebuild to debug. Keeps
option (b)'s inspection problem, but removes the performance objection entirely
and matches how the tree already treats an armed debug feature. **The honest
"both" answer, if both is wanted — but it is still an epic, and it is not v1.**

Recommendation: **(a) for v1, with (c) recorded as the shape the native half
would take**, so that nothing in v1's API assumes VM-ness where it need not
(the enumeration surface and the stop-event record should be backend-neutral;
the frame/locals surface honestly cannot be).

### DEC-D0-STOP — how does the VM notice a breakpoint?

**(a) A per-instruction gate at the dispatch loop top.**
Simple, one site, mirrors `trap.h` exactly. **MEASURED cost when disarmed:
+2.3 % to +4.6 % on VM dispatch** (§1.2). Serves stepping with no extra
mechanism.

**(b) Bytecode patching (`VELO_OP_BREAK` + a displaced-instruction table).**
**Zero steady-state cost** — the dispatch switch *is* the check. 125 of 256
opcodes used, so there is room. Costs: chunks become mutable (a `const`
question, not an allocation one); a breakpoint is per-*program*, so the handler
must filter by task; installing a patch must happen where no task is mid-chunk
— which the slice-boundary handshake of the report protocol already provides.
Stepping is expressed as "patch every position row, resume, un-patch".

**(c) Both** — patch for breakpoints, flag for stepping.
Two mechanisms; the flag is read per instruction only while a session is
attached *and* stepping, so its 2–5 % is paid only when nobody cares about
throughput. Slightly more code than (b), noticeably simpler than (b)'s
step-by-patching.

Recommendation: **(b) or (c)**. (a) charges every velo program on the planet
2–5 % forever so that a debugger nobody has attached can be attached faster.

### DEC-D0-SCOPE — pause one task, or pause the engine?

**(a) Pause one task (recommended, and effectively forced).**
The debugger is in the same engine (§0, §4.1). Costs: the mailbox-overflow
hazard on a paused receiver (§4.2) and the engine-idle hazard (§4.3), both
statable and the second one fixable.

**(b) Pause the engine.**
Needs an out-of-process debugger, a second connection the shell socket cannot
express (§5.1), and a suspend concept that does not exist anywhere in the
scheduler. Buys: a coherent whole-program snapshot, which for a *concurrent*
language is genuinely more useful than one task's view. Not v1; possibly never,
given §0.

**(c) Pause a Domain / nursery subtree.**
Between the two, and it maps onto a real language concept the user wrote. No
mechanism exists; it would be built on (a) by pausing each task in the scope.
Recordable as a v2 idea; the surface should not preclude it (i.e. "pause"
should take a set of task ids, even if v1 only ever passes one).

### DEC-D0-TIME — what happens to deadlines and timers across a pause?

**(a) Nothing — wall time passes, deadlines blow on resume (recommended).**
Honest, zero code, and matches what the runtime already does to *any* task that
is descheduled for a long time. Cost: pausing inside `with Domain(50ms)`
reliably changes behaviour, so a bounded block is effectively un-debuggable.
Must be documented in the debugger's own help text, not only in a design doc.

**(b) Shift the paused task's Domain deadlines by the paused duration.**
Cheap to implement (`deadline_ns += paused_ns` over the scope stack, at exactly
one place, since the deadline is only ever *read* at parks). But **only
half-coherent**: the paused task's children are not paused, so the bound now
means something different from what the program said. Also does nothing for
already-armed `sleep` timers on other tasks.

**(c) A global "debug time base" — a virtual clock the whole runtime reads.**
The only fully coherent answer, and by far the most invasive: `velo_clock_now_ns`
is read from the timer heap, the watchdog, CPU accounting and the Domain
checks. Rejected as an epic-sized change to the runtime's most load-bearing
primitive, unless the maintainer wants deterministic replay later, in which case
it is the same mechanism and worth doing once.

### DEC-D0-DEBUGINFO — where do local names live, and is it default-on?

**(a) Always recorded in the chunk (recommended).**
`{name, len, first_defined_at, type}` per local slot; names borrow the AST,
types borrow the checker arena — both patterns already in the chunk
(`velo_lang_function_t::name`, `print_types`). Cost: ~24 bytes per local slot
per compiled function, at compile time only. The position table is already
unconditional and larger. Simplest, and there is no "I compiled without debug
info" failure mode.

**(b) Behind a compile flag (`--debug` / a `velo_lang_compile_opts` bit).**
Zero cost for non-debug runs; costs a second compile path, and the first user
experience is "no locals — recompile", which is the failure mode `-g` has
trained everyone to hate. Also: the VM *always* compiles from source in-process
(there is no serialized-chunk path yet — `#20`), so the flag saves nothing at
distribution time, only a few kB of RAM.

**(c) A side table keyed by chunk, built on demand from the AST.**
Zero cost, no chunk change — but requires keeping the AST alive for the run
(the chunk already borrows AST pointers, so this is nearly free) and
re-deriving the slot allocation, which means **a second copy of
`local_append`'s ordering rule**. That is precisely the "condition spelled
twice" drift this project has paid for before. Not recommended.

### DEC-D0-ENUM — what shape is the task-enumeration surface, and does it carry a name?

**(a) A cursor over the six existing report columns (smallest).**
`request(sched_id) -> count`, then `task_id(i)`, `state(i)`, `cpu_ns(i)`, … —
~8 natives. Unblocks a velo `ps` byte-identically. No name.

**(b) (a) plus a name.**
A name requires either a new header field (the header has **no spare bits** —
`types.h:1005-1030`) or calling `velo_task_request_info(hdr)`, which *invokes
`run_fn`* with a query header. That is safe for a task that is not running
(`module_command.c:59-63` does it pre-run) and is exactly what `cmd_info`
already does for one id (`builtins.c:486-527`) — but doing it for every task in
a sweep, from a shell task, on tasks that may be mid-park, is a stronger claim
than the report protocol makes. It would need to happen **at the serviced slice
boundary**, i.e. inside the report protocol, not after it. That is a real
extension to a protocol whose whole safety argument is "six scalars and no
pointer".

**(c) (a) now, name as a second request keyed by one id.**
`ps` gets no name (it has none today either); a debugger's thread list resolves
names one at a time for the handful it displays, through the existing
`cmd_info` path. Cheapest correct thing.

Recommendation: **(c)**, with (b) recorded as what a "task name" column would
actually cost.

### DEC-D0-ATTACH — where does a debugger attach?

**(a) `velo --debug prog.velo` + the debugger as a task in the same engine.**
Matches §0 and needs one `cli_options.spec` row. The debug REPL reads stdin,
the debuggee is the program's `main` task. No socket, no protocol, no framing.
Smallest thing that gives a working CLI debugger — and **CLI-FIRST is the
D-track's stated position**. It also **closes §4.3's engine-exit hazard for
free**, because a runnable controller task keeps `has_tasks` true; every other
option has to add an idle-predicate term instead.

**(b) Through the shell's existing control channel.**
Free transport, free async push (`shell_server.c:104-118`), free client drain
(`shell_client.c:53-94`). Costs: a frame type discriminator (frames are raw
text today), and the 255-byte command-line cap constrains what a *request* can
say. One connection only, and disconnect shuts the server down. Good for D2's
REPL, structurally wrong for D3's DAP (which wants its own long-lived
connection and 8 KiB-plus messages).

**(c) A dedicated socket (`--debug-port`), the DAP shape.**
`velo_ipc_listen_tcp` and `listen(port)` already exist at both the C and
language level, POSIX-only. This is where D3 ends up regardless. Costs a
second listener and a session lifecycle nothing else in the tree has.

Recommendation: **(a) for v1**, because it is the only option that makes the
core usable before any protocol exists — and the D-track's own argument is that
D0's shape should be designed against the REPL, with DAP telling us afterwards
which parts were REPL-specific. Keep (c) unblocked by not baking a transport
into the core API.

### DEC-D0-VALUE — how does a velo debugger see a velo value?

The question D2 forces and D0 must not answer accidentally. A stopped frame's
local is a `velo_lang_value_t` in another task's pools. velo has no type for
"a foreign runtime value".

**(a) Render to a string in C; velo gets `str`.**
Trivial, works for every type, and **kills tensor stats** — D2's whole point is
min/max/mean/NaN-count over an `Array`, not its `repr`.

**(b) Fixed scalar accessors per column, exactly like the `ps` cursor.**
`local_kind(f,i) -> ValueKind`, `local_int(f,i)`, `local_float(f,i)`,
`local_str(f,i)`, plus `array_min/max/mean/nan_count(f,i)` computed C-side.
Concrete, statically typed, no new language concept — and it is the same shape
as DEC-D0-ENUM(a), so one idiom serves both. Cost: the column set is fixed at
the C boundary, so every new inspection is a new native.

**(c) An opaque `DebugValue` handle type in the language.**
The general answer, and the one that lets D2 grow without touching C. Costs a
new language-level opaque type whose lifetime is tied to a paused task's pools —
i.e. a handle that is *invalidated by continue*. That is a genuinely new
lifetime rule in a language whose values otherwise never outlive their run, and
getting it wrong is a use-after-free across a task boundary.

Recommendation: **(b) for v1** — it is the idiom the enumeration surface
already needs, it delivers exactly D2's tensor stats, and it defers (c) until
there is a second consumer asking for something (b) cannot express.

---

## 9. Appendix — measurement method

- **Scratch copy** `/var/tmp/velo-scratch/velo_d0probe_H3ilPs` via
  `tools/scratch_copy.sh -p d0probe`; source restored to HEAD after each probe
  (`git checkout`), copy left for the author to gc.
- **VM pause-check cost**: `cmake -DCMAKE_BUILD_TYPE=Release
  -DVELO_BUILD_BENCH=ON`, `--target bench_lang_eval`, `-j8`. The plant was a
  `relaxed` `atomic_bool` load at `vm_run_until_suspend`'s loop top guarding a
  `noinline` predicate returning `true` — i.e. the *cheapest* honest shape, and
  the flag never armed. Both binaries were kept and run alternately, three
  paired runs, on the floor-amortized A-series (the B-series carries a ~245 µs
  per-run engine create/destroy floor that swamps dispatch). The box was under
  concurrent load from other agents; interleaving is what makes the paired
  comparison usable, and no absolute number here should be quoted as a
  benchmark.
- **Native statement-site count**: one `fprintf(stderr, "DBGSTMT\n")` at the top
  of `lower_native_stmt` (`codegen.c:17990`), then `--emit-c` over every
  `examples/*.velo` counting stderr lines. Exact, not a proxy: **2,386 total,
  166 max (`paths.velo`), ≈14 mean**.
- Everything else is read from the tree at
  `9d1aafaa` (`shell: version is written in velo; ps waits for D0's surface`),
  with the file:line citations inline above.

## 10. Known residue — a same-line tie between two PARKABLE functions (gitea
    #358, review finding, UNFIXED)

`velo_lang_debug_break_set` (vmdebug.c) walks every function's position table
and keeps exactly ONE "best" row for a requested `(path, line)`: nearest line
wins, and on a tie a body that CAN park beats one that is fenced
(`fn_cannot_park`), so a fenced function never shadows a usable site at the
same line. What the tie-break does NOT cover: two functions that are BOTH
parkable, both on the SAME `(path, line)`. There the loop's `if` never fires a
second time (its condition is false for an exact tie between two non-fenced
candidates), so the FIRST one encountered in `program->functions[]` iteration
order wins silently and every later same-line candidate is invisible to this
call — not reported, not armed, not mentioned in the return code.

Before gitea #358 this tie was vanishingly rare (a macro-generated sibling's
every statement collapsed onto its own decorator line, which does not
collide with the ORIGINAL task's body lines in the ordinary case). After
#358, a REFLECTED (not minted) statement in a sibling keeps its real line —
which, for a zero-transform echo macro or a `@grad` sibling's spliced
forward pass, is now LITERALLY the same `(path, line)` as the statement in
the task it was reflected from. A breakpoint request at that shared line now
arms in only ONE of the two functions, and if the running program only ever
calls the OTHER one, the breakpoint never fires — silently, with no error.

**Not fixed in #358.** A real fix changes `velo_lang_debug_break_set`'s own
contract (arm every tied row, not the first; or thread enough caller context
to prefer the function actually reachable from where execution will run) and
touches the D0 stop/resume core directly, with no existing test harness
pinning either the current one-best-row behaviour or a corrected one — the
risk of a behavior change here outweighs rolling it into a position-carry
fix. Filed as follow-up work for whoever next touches `velo_lang_debug_
break_set`; a repro is two sibling tasks (an echo macro is enough) whose
bodies share a source line, with a breakpoint request at that line and only
the SECOND sibling actually called.
