<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# lisp — a cooperative Lisp evaluator as a Velo task

This is a **design document**, not yet code. It describes how to bring the
Lisp core from the older `threadmill` project into Velo as a first-class
cooperative task, with the central requirement that **evaluating Lisp never
monopolises a worker** — a long or runaway computation must yield the scheduler
regularly, the way every other Velo task does.

The data model and the tagged-pointer trick are ported almost verbatim from
threadmill. The *evaluator* is the new work: threadmill runs each request to
completion inside one actor activation, so a deep `(eval …)` blocks. We replace
that with an explicit **work-stack abstract machine** that reduces one step at a
time and yields on a step budget.

## Where it lives

| Concern | Layer | Dir | Rationale |
|---|---|---|---|
| value types, reader, printer, evaluator task | **lib** (`velo_lib`) | `src/velo/lib/` | Builds on `core` (task, stacks, mailbox); the scheduler does not need it — same status as `json` and `regex`. |
| `lisp` / `eval` shell command | **apps** (`velo_apps`) | `src/velo/apps/builtins.c` | A `{name, …, run}` descriptor that spawns/drives a lisp task. The shell framework is untouched. |

Public header: `include/velo/formats/lisp.h` (grouped with `json.h`/`regex.h`).
No new dependency is introduced — `velo_lib` already depends on `velo_core`.

## Why threadmill's design blocks (and what we keep)

threadmill's `actor.h` builds a stackful-looking coroutine on a stackless
function with two GCC tricks: **computed gotos** (`&&label`, `goto *p`) for
resume points and an **explicit return-address stack** (`thrm_stack_t`) holding
those labels. `ACTOR_SUBROUTINE_CALL`/`_RETURN` push/pop labels — a hand-rolled
call stack. That is how `internal_print` recurses over nested cons cells without
the C stack.

The limitation: that machinery exists so the *actor* can park **between
requests** (the cooperative seam is `ACTOR_ON_RUN_CONTEXT`). Within a single
request, `internal_print`/`internal_intern` run to completion. Evaluation of a
deeply recursive or long-running form would therefore block the worker for the
entire computation.

**What we keep:** the value representation and the "reify recursion onto an
explicit stack" idea. **What we add:** the eval recursion is reified *and* the
loop yields on a budget, so suspension can happen mid-computation, not only
between requests.

This mirrors Velo's existing precedent — the JSON parser (`src/velo/lib/json.c`)
is a two-stack coroutine (`state` = resume points, `data` = per-nesting frames).
The Lisp evaluator is the same shape with richer frames.

## Type system & memory model (decided)

Two questions settled during design: how Lisp values are represented, and
whether that representation is shared with the future (statically typed)
`domain.velo` language.

### Lisp does fit Velo — if the heap is per-task

A classic Lisp heap (one global mutable cons graph + global GC) fights every
Velo invariant: share-nothing tasks, no global pauses, no heap churn in hot
loops. So we don't build one. **Each evaluator task owns its own heap.** Values
live and die inside one task and cross task boundaries only by being serialised
into a message — exactly the constraint Velo already imposes on everything else.
A per-task-heap Lisp is *idiomatic*, not grafted on. (Cross-task symbol identity,
if ever wanted, is a later shared-symbol-table feature, not the default.)

### Tagged pointers: 3-bit, with immediates and a header for boxed objects

Tag lives in the **low 3 bits** (8-byte alignment is guaranteed by `malloc`).
Threadmill's 4-bit, one-tag-per-type scheme is rejected: it burned 16-byte
alignment and still ran out of tags. NaN-boxing is also rejected — it hides
pointers, which hurts ASan/Valgrind and a precise GC in this C-struct codebase.

```c
typedef void *lisp_value_t;                  /* tagged */

LISP_TAG_OBJECT    = 0b000  /* boxed; 1-word header discriminates type   */
LISP_TAG_FIXNUM    = 0b001  /* immediate 61-bit signed int (no alloc)    */
LISP_TAG_SYMBOL    = 0b010  /* interned symbol pointer                   */
LISP_TAG_CONS      = 0b011  /* cons pointer, no header (16 bytes)        */
LISP_TAG_IMMEDIATE = 0b100  /* nil, t, char, eof — tag-encoded constants */
/* 0b101..0b111 reserved */
```

The two hottest, simplest types — **cons** and **symbol** — get direct tags
(single-mask check, no header word; cons stays 16 bytes). Everything *else*
boxed (`string`, later `closure`/`vector`/`bignum`) is one `LISP_TAG_OBJECT`
whose **1-word header** carries the concrete type, so new boxed types cost no
tag bits. **Immediates** (`fixnum`, `nil`, `t`) never allocate — which is what
serves Velo's no-heap-churn ethos: small-integer arithmetic touches zero heap.
`nil` is a non-zero immediate, deliberately distinct from C `NULL`.

### Share the heap, not the value slot

`domain.velo` is **statically typed** (`task background_worker(id: int)`).
Forcing its typed `int` locals through a dynamically tagged `lisp_value_t` would
tax the language that doesn't need the tag — the lowest-common-denominator trap.
So, the JVM/CLR split:

| Layer | Shared across languages? |
|---|---|
| boxed-object header + arena/GC + (optional) shared symbol table | **yes** |
| `lisp_value_t` tagged slot (3-bit, immediates) | dynamic frontends only (Lisp) |
| typed unboxed locals, box-into-the-shared-heap on demand | per-language |

Same heap and same boxed-object model — yes; same tagged value slot — no.
Boxing is the shared seam; the dynamic tag is Lisp's private concern. A Lisp
value and a domain-language `object` can still be the *same heap thing* (real
interop, shared printer/GC) without taxing static code.

### Memory: per-heap bump arena + per-heap symbol interning

`lisp_heap_t` bundles a bump allocator (cons/string come from it) and a
per-heap symbol intern table. `lisp_heap_destroy` frees everything wholesale —
no collector yet. Per-heap interning keeps the value layer self-contained and
matches the per-task-heap model; a global interned-symbol **ptrie** (lock-free
reads, the genuinely Velo-idiomatic fit) is a later option for cross-task
identity, not a milestone-1 requirement.

## The cooperative evaluator

A concrete task embedding `velo_task_header_t` first, with two embedded
pointer-triplet stacks (the `VELO_MULTI_STACK_*` convention: `<prefix>_base`,
`<prefix>_top`, `<prefix>_max`):

```c
typedef struct {
    velo_task_header_t header;       /* MUST be first */

    lisp_value_t  result;            /* final value, read after SUCCESS */
    lisp_value_t  env;               /* global environment / package */
    uint32_t      budget;            /* reductions left in this slice */

    /* STACK 1 (prefix: ctrl) — work items to reduce, like JSON's "state" */
    lisp_frame_t *ctrl_base, *ctrl_top, *ctrl_max;

    /* STACK 2 (prefix: val) — evaluated operands awaiting apply */
    lisp_value_t *val_base, *val_top, *val_max;
} velo_lisp_task_t;
```

`lisp_frame_t` is one unit of pending work — an `(expr, env)` to evaluate, or a
continuation marker (`APPLY n`, `IF`, `BEGIN-REST`, `DEFINE sym`, …). This is a
small **CESK-style explicit machine**: control = `ctrl` stack, store/operands =
`val` stack, environment carried per frame.

### The run loop (shape)

```c
velo_task_status_t
velo_lisp_eval_run(velo_task_header_t *self)
{
    velo_lisp_task_t *t = VELO_CONTAINER_OF(self, velo_lisp_task_t, header);

    VELO_TASK_ENTRY_2(self, READY, YIELD);
  READY:
  YIELD:
    t->budget = LISP_STEP_BUDGET;            /* refill each slice */

    while (!VELO_MULTI_STACK_IS_EMPTY(t, ctrl)) {
        if (t->budget-- == 0)
            VELO_TASK_YIELD(self);           /* fair: resume from stacks */

        lisp_frame_t *f = VELO_MULTI_STACK_PEEK_PTR(t, ctrl, NULL);
        /* one reduction: dispatch on f->kind / expr tag.
         * self-evaluating  -> push to val stack, pop ctrl
         * symbol           -> look up, push value, pop ctrl
         * (if c a b)       -> pop ctrl, push IF-cont + eval(c)
         * (f a b ...)      -> push APPLY(n) cont, push eval of each arg
         * APPLY            -> pop n operands off val, apply, push result
         * builtins/lambda  -> ...
         */
    }

    t->result = VELO_MULTI_STACK_PEEK_VAL(t, val, nil);
    VELO_TASK_SUCCEED(self);

  terminate:
    return VELO_TASK_STATUS_SUCCESS;          /* heap is caller-owned */
}
```

The heap is caller-owned, so `terminate:` releases nothing — the caller frees
the `lisp_heap_t` (and the stack buffers) once the result has been read out.

Key properties:

- **No C recursion.** Sub-expression evaluation is pushing frames, not calling
  `eval`. Depth is bounded by `ctrl_max`; overflow raises
  `VELO_ERROR_STACK_OVERFLOW` via the stack macros (a Lisp "stack too deep"),
  rather than smashing the C stack.
- **Yielding is preemption-like fairness.** Every `LISP_STEP_BUDGET`
  reductions the task returns `YIELD`; the scheduler runs other tasks and
  re-enters at `YIELD:`, resuming straight off the two stacks. A runaway
  `(loop)` just keeps yielding — visible in the shell's `ps`, killable via the
  `TERMINATING` → `terminate:` contract.
- **Tail calls** fall out naturally: an `APPLY` in tail position replaces the
  current frame instead of pushing, so `ctrl` depth stays flat — no separate
  TCO pass needed.

### Reader and printer

Both become the same bounded-loop shape:

- **Reader** (`read`): a streaming tokenizer + parser that consumes source from
  the task mailbox (like the JSON parser consumes envelopes), builds cons
  structure, and yields on the step budget. For the first cut it can parse a
  whole in-memory string per activation; streaming-from-mailbox is a later
  refinement once the eval loop is proven.
- **Printer** (`print`): the `internal_print` tree walk reified onto a stack
  (threadmill already half-does this) with a budget check, so printing a huge
  structure also yields.

## Memory & lifetime (the open hard problem)

threadmill `malloc`s every `cons`/`symbol` and never frees them — fine for a
demo, unacceptable for a long-lived runtime task. Options, in order of
increasing effort:

1. **Arena per evaluation.** All cells for one `eval` come from a bump arena
   freed wholesale at `terminate:`. Simple, no collector, bounded lifetime —
   **recommended starting point.** The result value must be copied out (or the
   arena handed to the caller) before teardown.
2. **Reference counting** via `velo_ref_t` on boxed cells. Fits Velo's existing
   `ref` module but cons graphs can form cycles.
3. **A real GC** (mark/sweep or the ptrie-style QSBR retire). Largest effort;
   defer until there is a reason.

The arena approach (1) keeps the first version self-contained and aligns with
Velo's "no heap churn in the hot loop" preference. Revisit only when a
persistent REPL session needs cross-evaluation object lifetime.

## What to reuse vs. write

| Piece | Source | Action |
|---|---|---|
| tagged pointers, `cons`/`symbol`/`package` | threadmill `lisp_types*.h` | port verbatim into `lisp.h` |
| `LIST(…)`, `CAR`/`CDR`, `*_FOR_EACH` | threadmill `lisp_types_cons.h` | port (drop the Boost-PP overload; hand-roll a few arities) |
| `internal_intern`, `internal_find_symbol` | threadmill | port as plain C helpers (no actor) |
| `internal_print` | threadmill | reify onto a stack + budget |
| `ACTOR_SUBROUTINE_CALL/RETURN` | threadmill `actor.h` | **drop** — replaced by `ctrl` work-stack frames |
| `eval`/`apply` | — (threadmill has none) | **new**: the CESK loop above |

Note threadmill leans on Boost.Preprocessor and `wondermacros`; **none of that
comes across**. Velo is dependency-free C11 — arities are hand-rolled.

## Milestones

1. **Value layer** ✅ *(done)* — `include/velo/formats/lisp.h` +
   `src/velo/lib/lisp.c`: tagged values, per-heap bump arena, per-heap symbol
   interning, reader (lists, dotted pairs, `'` quote, integers, strings,
   comments) and a truncation-safe printer. 15 isolated cases in
   `tests/unit/test_lisp_value.c`. No task yet.
   *Known limits, revisit later:* the printer is still recursive (depth-guarded,
   reified later); the reader was reified onto an explicit stack in milestone 6a;
   fixnum parsing does not yet check overflow.
2. **Eval machine** ✅ *(done)* — `include/velo/formats/lisp_eval.h` +
   `src/velo/lib/lisp_eval.c`: the budgeted two-stack machine (`ctrl` +
   `val`), special forms `quote`/`if`/`define`/`lambda`/`begin`, builtins
   `cons`/`car`/`cdr`/`list`/`+`/`-`/`*`/`<`/`=`/`eq`/`null`/`not`, closures
   with lexical capture, and an alist environment that `define` mutates in
   place (so top-level redefinition reaches existing closures). 15 cases in
   `tests/unit/test_lisp_eval.c` including factorial, a 300-step tail loop that
   yields >5 times at `step_budget = 16`, and a budget-independence check
   (same result at budget 1 vs 10000). Clean under ASan+UBSan.
   *Known limits, revisit later:* the reader still recurses. (*Non-tail*
   recursion grows the `ctrl` stack toward `ctrl_max` — a clean overflow error
   rather than a C-stack smash; *tail* recursion is already flat, see milestone
   5c. `set!`/`cond`/`let` landed in phase 5a, varargs/rest params in 5b — see
   milestone 5.)
3. **Shell integration** — exposing the evaluator through `--shell`. This is
   itself phased (see below); the north star is a shell that **spawns a task for
   every non-trivial command** and **sessions** that own persistent state.
4. **GC** ✅ *(done)* — non-moving mark-sweep collector so a session's heap
   stays bounded (see "Garbage collection" below).
5. **Language depth** *(in progress)* — the milestone-4 "Later" language work,
   split into phases:
   - **5a** ✅ *(done)* — `set!` (assignment to an existing binding, distinct
     from `define`), `cond` (with `else` and bodiless clauses), and `let`
     (parallel binding, desugared to an immediately-applied lambda). New frame
     kinds `LISP_K_SET`/`LISP_K_COND`; `step_cond`/`step_let` helpers. 4 new
     cases in `tests/unit/test_lisp_eval.c`; clean under ASan+UBSan.
   - **5b** ✅ *(done)* — varargs / rest parameters: a dotted param list
     `(lambda (a . rest) …)` binds `rest` to the leftover arguments, and a
     bare-symbol param list `(lambda args …)` binds the whole argument list.
     Fixed params still arity-check (too-few faults). The leftovers are consed
     into a fresh list in the closure application path. 2 new cases; clean
     under ASan+UBSan. Prerequisite for the heavy-load system test.
   - **5c** ✅ *(done)* — tail-call verification. The CESK machine is already
     properly tail-recursive: `K_IF` pushes only the chosen branch and is then
     popped, so the caller's continuation is fully consumed before the tail
     call's frames are pushed — `ctrl` returns to depth 1 and `val` to empty
     each iteration. No separate tail-call-elision pass was needed; confirmed by
     `test_tail_recursion_is_flat` (100000 iterations on a 64-frame stack
     completes). Note the heap still grows within a single eval — collection
     runs only in the REPL/session driver at eval boundaries, not inside the
     eval task itself.
6. **Streaming reader** *(in progress)* — reify the recursive reader and let it
   consume source incrementally, phased:
   - **6a** ✅ *(done)* — the reader is now an explicit shift-reduce machine
     (`read_frame_t` stack + `read_deliver`) instead of recursive descent, so
     nesting is bounded by an on-stack frame array (a clean `LISP_ERR_DEPTH` at
     the limit) rather than the C call stack. The `lisp_read` API and output are
     unchanged. New tests cover deep nesting, the depth-limit error, nested
     quotes, and dotted-tail syntax errors; clean under ASan+UBSan.
   - **6b** ✅ *(done)* — a resumable `lisp_reader_t` (`create`/`feed`/`finish`/
     `next`/`destroy`) that returns `LISP_INCOMPLETE` when the bytes so far end
     mid-form and resumes when more arrive — a form may span any number of
     chunks. The shift-reduce core (`read_dispatch`) is now shared: `lisp_read`
     is a one-shot wrapper (`finished = true`, so `INCOMPLETE` never escapes) and
     the streaming reader persists the frame stack + input cursor across calls.
     The lexer became bounded/resumable (atoms, strings, comments can split on a
     chunk boundary); a consumed prefix is compacted away on each feed, and the
     in-progress structure lives in the frame stack (heap pointers), not the byte
     buffer, so compaction is safe. 8 new cases; clean under ASan+UBSan.
     *Caveat (a 6c concern):* a partial form held between `next` calls is **not**
     a GC root — the heap must not be collected mid-form.
   - **6c** ✅ *(done)* — a streaming eval task (`velo_lisp_stream_*`) that
     consumes source from its **mailbox** and evaluates forms as they complete.
     It drains the mailbox through the **public API** (`is_empty`/`peek`/
     `pop_discard` + `free`), frames input by `message_type`
     (`VELO_LISP_MSG_SOURCE` / `…_EOF`), and **copies** each envelope's bytes
     into a `lisp_reader_t` (so a form may span any number of envelopes with no
     aliasing of envelope memory). It returns `YIELD` mid-eval (evaluator
     budget), `BLOCK_RECEIVE` while awaiting input (auto-requeued on delivery),
     and `SUCCESS` when finished. The GC caveat from 6b is resolved: collection
     runs only at a form's completion, when the reader is quiescent (`sp == 0`),
     and roots both the session env **and** the form's result value (which may be
     a fresh heap object not yet reachable from the env). Modeled on
     `ptrie_writer` — **not** `json.c`, whose mailbox handling is an anti-pattern
     (bypasses the API, zero-copy token UAF, structural EOF). 5 tests; clean
     under ASan/UBSan and TSan.
7. **Later** — revisit the memory model only if persistent sessions need
   cross-evaluation lifetime beyond the collector.

## Shell integration — the goal and the phases

**Goal.** The shell becomes a *supervisor*: trivial commands (`exit`, and
similarly cheap ones) run inline, but anything substantial — `eval` first, then
others — is **spawned as an engine task** that yields cooperatively, so a long
command shares cores and can be shown in `ps` / `kill`ed. A **session** owns a
long-lived Lisp heap + global env, so `define`s persist across REPL lines.

The obstacle is structural: `velo_shell_command_t.run` is **synchronous**
(`FILE*` in, `bool` out), and the client/server shell ships one request→one
response over AF_UNIX. True spawning needs *deferred* responses, so that
protocol change is the last phase, not the first. (A handler also cannot
synchronously block waiting on a queued task — on a single core that deadlocks,
since the awaited task shares the scheduler — which is exactly why spawning
forces an async REPL.)

| Phase | What | Status |
|---|---|---|
| **3a** | `eval`/`lisp` builtin, **synchronous**: the handler drives a caller-owned task to completion (init-style, no scheduler queuing → the refcount Blocker does not apply), ephemeral heap, multiple forms per line, bounded by a total-step ceiling so a runaway loop aborts instead of hanging the shell. The read-eval-print core is a reusable helper, `velo_lisp_eval_to_stream(heap, src, out, max_steps)`. | **done** |
| **3b** | **Session**: `velo_lisp_session_t` (create/destroy/eval) owns a persistent heap + reused evaluator task, so `define`s survive across lines. The shared drive core is factored out as `velo_lisp_run_line(task, …)`; `eval` now runs against one process-wide session (correct for the current single-client shell), torn down by `velo_apps_shutdown()`. | **done** |
| **3c-i** | **Spawnable eval job** ✅ *(done)* — `velo_lisp_job_create`: a refcounted, schedulable task that *borrows* a session's heap+env and drives the session evaluator one scheduler slice at a time (so a long eval yields and shares cores). Owns nothing external — source and result live in embedded buffers, so the generic completion path frees it cleanly; the result is read with `velo_lisp_job_result`. Tested on a real engine + ASan. | **done** |
| **3c-ii-a** | **Task-spawning in-process shell** ✅ *(done)* — `velo_shell_command_t` gains optional `spawn` (task factory) + `poll_result` (NULL while running, text when done); a spawn-aware dispatcher queues the task on its scheduler and polls it each slice instead of running inline. The interactive shell task uses this for `eval`; the job carries an **atomic completion flag** (release/acquire) so a poller on another core sees the result safely. `eval` keeps its synchronous `run` for the client/server dispatch (which has no scheduler to spawn onto). | **done** |
| **3c-ii-b** | **Task-spawning server control task** ✅ *(done)* — the server now spawns `eval` as a job too and sends the result frame when it completes (a new `SRV_AWAIT` phase; deferred socket response). The spawn-match lookup is shared with the in-process shell via `shell_internal.h`. One job in flight per connection. *Deferred:* per-connection sessions (the server still uses the process-wide session; only matters once the server accepts concurrent clients, which it does not). | **done** |
| **3c-iii-a** | **`ps` tasks + `kill <id>` mechanism** ✅ *(done)* — `ps` also lists registered tasks (id + type); `kill <id>` cancels a running eval. Cancellation uses an **atomic flag the job polls** (not `sched_state`, which the yielding job overwrites with `YIELD` each slice and which would be a cross-thread racy write) — the job finalizes as `eval: interrupted`. The task registry is touched only by the control task (register on spawn / reap), so reads are race-free. Validated by direct command dispatch against a live job under ASan + TSan. | **done** |
| **3c-iii-b** | Interactive same-shell `kill` of a running eval — **deferred** (a known limitation of the sequential model; see below). | deferred |

Instead of a heap-owning `velo_lisp_task_create()`, 3c-i uses a job that
**borrows** the session heap: this sidesteps heap-ownership/free-timing tangles
with the scheduler's `velo_task_destroy` path entirely (the job owns only its own
single allocation), and reuses the persistent session from 3b so spawned
`define`s persist. Constraint: one in-flight job per session (the session heap is
not concurrency-safe); the supervisor in 3c-ii serialises them.

**Known 3b limits:** one process-wide session (not per-connection — that needs
3c's handler context). (The heap-growth limit is now addressed — see Garbage
collection below.)

## Garbage collection (phase 4) ✅ *(done)*

A session's heap would otherwise grow monotonically (each eval leaves throwaway
conses behind). A **non-moving mark-sweep collector** keeps it bounded:

- **Allocator.** Collectable values (cons, string, closure, builtin) are
  individually `malloc`'d, each with an 8-byte GC header (intrusive next-pointer
  with the mark bit in its low bit) threaded onto the heap's object list. The
  tagged pointer still points at the payload, so value accessors are unchanged.
  Interned **symbols are permanent** (identity-significant) — a separate chain,
  never collected.
- **Self-describing objects.** The collector lives in the value layer but must
  trace closures (defined in the evaluator layer). To avoid the coupling, the
  boxed-object header carries `n_refs` — the count of leading `lisp_value_t`
  fields to trace — so the GC traces generically (closure = 3, string/builtin =
  0). cons is traced by tag (car + cdr).
- **Roots = the session env.** `lisp_gc_collect(heap, roots, n)` mark-sweeps
  from a caller-supplied root set. It is triggered (threshold-based, via
  `lisp_gc_maybe_collect`) at a **safe point** — when an eval finishes and the
  evaluator's `ctrl`/`val` stacks are empty, so everything live is reachable
  from `global_env`. Both the synchronous path (`velo_lisp_run_line`) and the
  spawned job (`JOB_DONE`) collect there. Single-owner session ⇒ no concurrent
  mutation ⇒ no locking; TSan-clean.
- **Bounds.** The threshold re-arms to ~2× the survivor count (floor 1024), so
  collections amortise. Validated: thousands of throwaway evals keep the live
  count bounded while defines survive (ASan + TSan clean).
- **Cooperative (incremental).** The collector is also a budgeted state machine:
  `lisp_gc_start(heap, roots, n)` seeds the mark set, then each
  `lisp_gc_step(heap, budget)` does up to `budget` mark traces or sweep visits
  and reports completion — so a collection yields rather than pausing the
  scheduler for the whole heap. `lisp_gc_collect` is the synchronous drive-to-completion
  wrapper (used by the job and the engine-less REPL path); the **streaming task**
  (`velo_lisp_stream`) drives the steps across scheduler slices, so its GC is
  truly async (the "everything is a task" audit's one fix). Correct without a
  write barrier: each heap is single-owner, and while a collection runs the owner
  steps the GC instead of evaluating, so the heap stays quiescent across yields.

Limits/future: collection starts only at eval boundaries (a single eval's peak is
bounded by the step ceiling); the job/REPL still drive it synchronously (bounded
use); mark uses an explicit worklist and aborts conservatively (retains all) on
OOM; no compaction.
**Interned symbols are never collected** (identity-significant), so a session
that reads ever-distinct symbol names still grows there — bounded in practice by
the program's symbol set, not by eval count.

**Why 3c-iii-b is deferred (sequential-model limitation).** The shell dispatches
one command line at a time and waits for a spawned eval to finish before reading
the next line — which is exactly what makes a queued script of sequential evals
(and "eval then exit") behave correctly. Reading input *while* a job is pending
to accept a `kill` would read (and act on) the next line before the current eval
completes, breaking that sequencing. So `kill <id>` (3c-iii-a) is reachable from
a *separate* context — a test, or a future control channel — but not from the
same blocked shell. The clean ways to interrupt a running eval without breaking
sequencing, for whenever this is picked up:

- **SIGINT (Ctrl-C):** a handler sets an atomic flag the shell checks while a job
  is pending, then calls `velo_lisp_job_request_cancel` — no stdin reading, so
  sequencing is preserved. The standard REPL interrupt UX.
- **A separate control connection:** the server accepts a second admin
  connection for `ps`/`kill` while the first runs an eval (multi-connection
  server).

The cancellation *mechanism* (atomic flag, registry, `ps`/`kill`) is in place and
tested; only the same-shell interactive trigger is deferred.

## Review checklist (Velo-specific)

- `header` is the **first** member; recover with `VELO_CONTAINER_OF`.
- `lisp.h` stays light per the include policy (it's a `formats/` header like
  `json.h` — `<stdbool.h>`/`<stddef.h>`/`<stdint.h>` + `macros.h`/`types.h`).
- `lisp_heap_destroy` is NULL-safe and frees every object and symbol wholesale.
- the eval task is **init-style and caller-owned**: it allocates nothing of its
  own, so there is no matching `destroy` and `terminate:` releases nothing. It
  must not be queued on a scheduler (whose completion path would `free()` the
  caller-owned storage) until a heap-allocated, refcounted `create()`/`destroy()`
  variant exists.
- run `clang-format -i`, the header-weight guard, and the `velo-reviewer`
  subagent before any commit.
