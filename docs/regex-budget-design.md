<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Regex matching that yields (gitea #1929, slice C)

## Current state (2026-12-04): slice C landed, DECs 1929-3..5 ruled (a); slice D designed

Slice D (gitea #1981, `Regex`/`Match` methods yield) is designed in section
5, not started in code; DEC-1981-1 ruled (a).

Slices A and B of #1929 put a program-size cap on compile (`max_program`,
65536 instructions) and a STEP BUDGET on every match (`max_steps`, 2^25
thread-steps, about 0.2 s of a Release build, plus 8 a byte of the text; a
byte costs every thread it expands, its epsilon closure included). Every
`regex` call is `T ! RegexError`. A negative `max_steps` to the C entry is a
budget of exactly that many steps (`velo_regex_run_left_n` reports what is
left), which a `regex.StepBudget` (`search_span_from(..., budget=b)`) carries over the searches of
one line: sed's `s///g` spends one budget per line (gitea #1965), `max_steps`
plus 64 a byte of the line (`VELO_CONFIG_REGEX_LINE_STEPS_PER_BYTE`, DEC-1965-2 (a)).

Slice C: a match whose caller can park yields its scheduler thread every
`VELO_CONFIG_REGEX_YIELD_STEPS` (65536) thread-steps, so other tasks run
and a cancel or a `Domain` deadline reaches it at its next yield. A match
whose caller cannot park stays the budgeted call of slice B. Either way it
is one C matcher with one budget, so the answer (a match, or the same
RegexError at the same step) does not depend on the lowering.

- C core: `velo_regex_run_create` / `_step` / `_result` / `_destroy`
  (velo/formats/regex.h) run a match as a record in quanta;
  `velo_regex_run` is create, one unbounded step, result, destroy.
- The row: `regex.run` (`_run_text` in `regex.velo`) is park kind
  `VELO_NAT_PARK_REGEX`. Its `velo_lang_offload_ops_t` carries a `step`
  and no `body`: at a park site it takes the OFFLOAD kind's site plan,
  slot and arms on both backends, with a yield where OFFLOAD waits on its
  job (section 2).
- Which calls yield: the file-park-plan wrapper rule made a fixpoint
  (`wrappers_settle`, file_park_plan.c), only in a program under the file
  latch (section 3).
- Pins: `test_run_stepped_matches_the_run` (test_regex.c: stepped and
  unbounded runs agree, the budget failing at the same step);
  `regex_yield_*` in tests/lang_cases/codegen/126_regex_compile.velo (a
  sibling runs, the same budget, cancel and deadline, a sync caller).

Open (follow-ups): a `Regex` or `Match` method never yields (slice D, gitea
#1981, DESIGNED in section 5: natively a parking `search_from` returns a
`Match` sharing its receiver, which the C backend declines,
codegen_classify_call.c `async_call_inputs_alias_free`; D admits it where
the receiver is a fresh non-`mut` local and nothing tests identity, and only
for a bound call, DEC-1981-1 (a)); a
sync-only caller of a helper anywhere in the program keeps that helper budgeted
for every caller (DEC-1929-4 (b), per-call cloning, would lift it).

## 1. The matcher yields at the byte boundary

The Pike VM advances every thread in lockstep, one input byte per step.
Between two steps the whole match is plain data: the current work list
(pc, state, class_end per thread), each thread's capture row, the best
accept so far, the input position and the previous byte. regex.c keeps it
in an `rx_run_t` (`rx_run_open`, `rx_run_advance`), which a quantum may
stop between any two bytes; `rx_run_buffer` is open plus one unbounded
advance, so every buffer run goes through the same loop.

A run record (`struct velo_regex_run`, regex_oneshot.inc) holds the
compiled programs (from the cache), the work storage (allocated once), the
budget left and the pass it is in: one pass for SEARCH, MATCH and FULL; for
LEFTMOST the `.*(?:...)`-wrapped pass to the earliest end of a match, then
the anchored pass at each start up to that end. `velo_regex_run_step(r, q)`
runs passes until the match ends or `q` thread-steps are spent; the steps
and the budget's charges are the same however the match is cut. A match
holds its programs' cache slots for its whole run, yields included, so
many long matches in flight at once can hold all 32 slots, and other
patterns then compile per call until one ends. `velo_regex_run` keeps its
work storage on the stack, as `rx_run_buffer` does; only a record made to
step (`velo_regex_run_create`) allocates.

## 2. The lowering

At a park site the row's call runs as the OFFLOAD kind's does
(velo/lang/cgoffload.h), the task's slot holding the context:

- VM: the CALL_NATIVE flagged `VELO_INSTR_FILE_PARK` prepares the context
  on its first run (`velo_lang_offload_begin_steps`), runs a quantum
  (`velo_lang_offload_step`) and, while the match is not done, returns
  `VM_OUTCOME_YIELD` with the pc on the op, so the re-run steps on; once
  done it finishes and ends the slot.
- Native: `emit_async_offload_park` emits the same: begin at the label,
  then `return VELO_TASK_STATUS_YIELD` while a quantum leaves more; a task
  with such a site re-enters on `VELO_TASK_STATUS_YIELD` (as a coop loop's
  does, `task_has_step_site`).
- A yield is a park position, so a cancel or a deadline lands there, and
  the task's teardown abandons the slot (`velo_lang_offload_abandon`),
  which frees the record: the same edges as an offload park.

No new opcode: the yield is the CALL_NATIVE's park, as the offload wait is.
DEC-1929-3 (a) named a VM opcode; the ruling is about semantics (a park
kind of its own, a yield a cancel and a deadline see), and reusing the
OFFLOAD kind's site plan and arms keeps them with less new surface
(accepted 2026-12-04).
Elsewhere the row is the direct, budgeted call of slice B.

## 3. Which calls yield (DEC-1929-4 (a))

A helper that parks makes every caller a parking caller, and a sync-only
context (a `parallel for` body, a `__str__`, a generator, a task some
sync-only context calls) cannot take that. So, under the file latch only (a
program that names `spawn`, `pipe()`, a `parallel` loop or a
`with Domain()`):

- a WRAPPER is a task, not itself eligible, whose body calls a row with
  park-site ops or another wrapper (a fixpoint: `regex.search` -> `_run`
  -> `_run_text`);
- down the chain a wrapper is TAKEN when each of its calls is spawned or a
  call site (`x = f(...)`, `f(...)`, `match f(...)`, with or without `!`)
  of an eligible task or a taken wrapper, and nothing else names it;
- up the chain a taken wrapper PARKS when its body holds a site of such a
  row, or a call site of a wrapper that parks. Its sites are stamped.

One sync caller anywhere keeps that helper, and so the chain below it,
budgeted for every caller. The rule is the file plan's, shared by every row
with park-site ops: a chain of helpers over an OFFLOAD row (`fs.list_dir`
under a task of the program's own) now parks on the pool as a one-level
wrapper already did (pin `file_park_helper_chain`,
tests/lang_cases/codegen/110_file_park.velo). `regex.velo` binds each call before using it
(`spans: List[int] = _run(...)!`) so its helpers are call sites; the
`Regex` and `Match` methods call the row directly and never yield.

## 4. The DECs (ruled 2026-12-04, all (a))

**DEC-1929-3, the mechanism.** (a) a park kind of its own that yields on
the task's thread, the record freed by the task's unwind; not (b) the
OFFLOAD pool, where a cancelled match would be abandoned and still run its
budget on a helper shared with file I/O.

**DEC-1929-4, which calls yield.** (a) per helper, the file-park-plan rule
made a fixpoint, under the file latch; (b) per-call cloning of the helper
chain is a follow-up should the census say (a) leaves real servers
budgeted.

**DEC-1929-5, the budget of a yielding match.** (a) unchanged: a yielding
match keeps its `max_steps` budget and fails at the same step; yielding
changes only who else runs meanwhile.

## 5. Slice D (gitea #1981): `Regex` and `Match` methods yield

Status: DESIGN, not started in code. Direction: codegen admits the call
where nothing can tell the copy from the shared receiver; `Match`'s API does
not change. DEC-1981-1 (which call shapes yield) ruled (a), section 5.3. Section 5.5 answers the
soundness questions with probes p1-p12 (`velo` at master, 2026-12-04, VM).

### 5.1 What blocks it

The park plan can take a struct method as a wrapper (prototyped and reverted
in slice C: `struct_method` / `callee_of` / `names_method` in
file_park_plan.c; dunders, generic structs and a same-name call on a protocol
receiver excluded). With that the VM yields for `r.search(t)`, and the C
backend declines the whole program twice:

1. `Regex.search_from` returns `Match(self, text, pos, spans)`, so `self`
   reaches the result: `param_result_may_alias` holds and
   `async_call_inputs_alias_free` (codegen_classify_call.c) answers
   `CG_RESULT_ALIAS_DECLINE`. Natively a parking callee's result is deep
   copied out of its region, so `m.re` would be a COPY of `r`; on the VM
   `m.re` IS `r`.
2. A parking METHOD call anywhere but a bound call (`match r.m(...)`, a bare
   `r.m(...)`) declines: "the method has no plain symbol"
   (codegen_gate_call.c). A parking TASK call there lowers.

### 5.2 The rule: admit the copy where nothing can tell

The copy and the VM's shared object differ observably in exactly two ways: a
WRITE to either side after the call (seen through the other on the VM only),
and an IDENTITY test (`id(m.re) == id(r)` is True on the VM, False on the
copy). The gate admits a parking method call whose receiver reaches its
result, the result copied exactly as today, when neither can happen. At a
bound call `x = r.m(...)` (`x: T = ...`, with or without `!`):

- (R1) The receiver is never written again, by anyone. `r` is a local of
  the calling task, bound once without `mut`, from a FRESH value: a call or
  constructor none of whose arguments may reach its result
  (`param_result_may_alias` false for each), or a literal. Not a parameter
  (the caller may hold a `mut` alias: probe p9), not another name, field or
  subscript (an immutable alias of a `mut` binding is legal: probe p8, and
  through a call, p12). The checker then guarantees the rest: nothing writes
  through a non-`mut` binding, a nested path of one, a container holding one,
  or a `mut` alias of one (5.5).
- (R2) Nothing asks for identity of a value that can reach the receiver's
  type: no `id(e)` anywhere in the PROGRAM with
  `cg_types_may_alias(type(e), type(r))`. Program-wide because the copy
  travels (`return m`, a container, a channel): two Matches of one `r`
  compared by `id(a.re) == id(b.re)` in another task tell the copies apart.
  `id()` takes no `str` and `is` compares only with None (probes p5, p6), so
  `id()` on a struct is the only identity test.
- (R3, implied by R1) The callee does not write through `self`: a
  non-`mut` `r` cannot call a `mut self` method at all (probe p4), so the
  predicate needs no separate test for it.

Then the receiver is immutable for the rest of the run and nobody compares
identities, so the copy and the shared object are the same to the program.
The result needs no rule of its own: what it shares with `r` is immutable,
and its other parts (the text, the spans) are copied as for any parking
callee's result today.

ONE predicate, `async_recv_result_unobserved(caller, call)`, fail-closed.
It reads only the AST and the checker's stamps, so it lives in the park
plan's own tool-side file (file_park_plan.c, velo_lang). The plan asks it at each call of a method and
takes the method only when it holds at every call (5.3: every call a bound
call site), then marks the method's declaration. The native gate's
admission is per callee, not per call (`async_call_inputs_alias_free(cg,
mod, decl, is_method, res)` sees no call node), so it reads that mark: for a
marked method's receiver, where `CG_RESULT_ALIAS_DECLINE` fires today, it
admits the receiver as a COPY. The emitter is unchanged: a receiver that is
not a BORROW is already copied into the child's region
(`lower_native_async_spawn_call`, codegen_async_spawn.c), and the result,
holding the child's copy, is deep copied out as for any parking callee.
Other parameters keep today's rule.

What it cannot prove keeps the method synchronous on BOTH backends: the park
plan takes a method only where every call is a call site, and D adds the
predicate to `call_site_of` for a method callee. So the gate never sees a
parking call it would decline, and no program loses native lowering. An
unmarked parking method whose receiver reaches its result still meets the
existing `CG_RESULT_ALIAS_DECLINE` (`async_call_inputs_alias_free`) as
today.

### 5.3 The second decline (DEC-1981-1, ruled (a))

Only BOUND method calls yield: the plan's call sites for a method are the
shapes the native gate lowers for a parking method, `x = r.m(...)` and `x: T
= r.m(...)`, each with or without `!`. `match r.m(...)` and a bare
`r.m(...)` stay synchronous on both backends; widening the gate for them is a
later issue. `regex.velo`'s own methods already bind their calls.

### 5.4 Pins

- The method probe as a case: on one scheduler a ticker reports before
  `r.search(t)` ends, on both backends (the `regex_yield_*` shape of
  126_regex_compile.velo).
- One case per clause that fails it, each keeping the method synchronous on
  both backends (the ticker reports last), and natively lowered: a `mut r`
  (R1), `r = q` of a `mut q` (R1), `r` a parameter (R1), `id(m.re)` anywhere
  (R2).
- `decline_census` and `examples_lower_natively`: no loss.
- parity and parity-asan on every newly admitted shape.

### 5.5 Soundness (answered by probe, VM, master 2026-12-04)

- Field write through a non-`mut` binding (`m.re.max_steps = 5`): refused,
  "cannot mutate 'm': it is immutable" (p2); a nested write likewise.
- A `mut` alias of a non-`mut` value (`mut q = m.re`): writes through it are
  refused, "it shares immutable 'm'" (p3); a list holding a non-`mut` struct
  cannot be written through (p10), nor can a `mut` binding taken out of it
  (p11).
- A `mut self` method on a non-`mut` binding: refused (p4).
- An immutable alias OF a `mut` binding is legal, and the `mut` side's write
  shows through it on the VM: `r = q` (p8), a parameter (p9), a call
  returning its argument (p12). Hence R1's FRESH clause and no parameters.
- A write to a `mut r` after the call shows through `m.re` on the VM (p7):
  hence R1's non-`mut`.
- Identity: `id(m.re) == id(r)` is True on the VM (p1); `id()` takes no
  `str` (p5); `is` compares only with None (p6). Hence R2.
- `Match` fields are plain fields; mutability is the binding's, covered
  above. Dunders are read-only by the language rule (ref-09, "Dunders are
  read-only"), so a `__str__` of `m` only reads `m.re`.
- A `Match` method can read `self.re` (a hand-built Match searches again);
  that is a read of an object R1 keeps immutable, so it agrees on both sides.
