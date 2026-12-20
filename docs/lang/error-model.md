<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Error Model Redesign: Errors as Values, Faults as Task Death

Status: ACCEPTED (2026-08-02), landing before 0.1.0. Slice 1 (the additive
core) is implemented on both backends; slice-1 staging restrictions are
marked inline. This document is the design record; the README documents
what ships.
Supersedes, if adopted: the `try`/`except`/`finally`/`raise` surface described
in `README.md` §Exceptions, and moots the "native skips a `finally` on an
early `return`" item on `docs/release-0.1.0.md`.

## Why change

The short version: **the native backend already implements errors-as-values,
and every divergence we have in this area is the cost of pretending
otherwise.**

1. **There is no unwinding in C.** Native lowering threads a fault latch
   (`velo_error_code_t *velo__err`) through every generated function and
   checks it at function entries and loop heads. That *is* an explicit error
   return — Zig's model, hand-emulated. Python `try`/`except`/`finally`
   semantics sit on top as an emulation layer, and the emulation is where the
   bugs live: the `finally`-skip-on-early-return miscompile (0.1.0 checklist,
   wrong-answer class) is not a stray bug, it is the model mismatch surfacing.
   The gate also declines any `try` whose body raises *directly*
   (`node_raises_directly`, codegen_gate.c) — the emulation cannot even
   express the simplest case without boxing the program.

2. **Hidden control flow composes badly with a cooperative runtime.** An
   unwind crossing a park (`time.sleep`, `await`, a coop yield) forces the VM to
   carry a handler stack that survives suspension (`SETUP_EXCEPT` /
   `POP_EXCEPT` / `RAISE` with frame unwinding). An error *value* crossing a
   park is nothing — it's a value. The README already documents VM-only
   behavior in this area ("the VM additionally lets you `time.sleep` / open a
   `Domain` from anywhere" under a handler) — a standing backend divergence.

3. **The static ethos.** Velo removed `any` and boxing; exceptions are the
   last construct whose control flow and payload typing are invisible in a
   signature. `raise <value>` throws *any* value past every intermediate
   caller with no signature trace — dynamic typing through the back door.

4. **The runtime was built for the other half.** Velo has nurseries,
   supervision with restart policies (the `supervise` stdlib,
   `docs/lang/supervise.md`), and a task failure record
   (`velo_task_error_t`, `VELO_TASK_STATUS_FAILURE`). Erlang's insight —
   *expected* errors are values you handle; *bugs* kill the process and
   something above it recovers — fits this runtime natively. Python's model fights
   it.

5. **The infrastructure for the replacement already exists.** Payload-carrying
   sum types cross every task boundary (spawn-arg, await-result,
   select-capture, channels — the `velo_cgproto` machinery), and `match`
   dispatches them. Zig's acknowledged gap — errors carry no payload — is a
   solved problem here. The new model is mostly *sugar over what shipped*,
   plus deletion of the emulation.

## What exists today (inventory, verified 2026-08-02)

- **Surface** (README §Exceptions): `raise <value>` (a struct = a typed
  exception, matched by runtime type tag); ordered `except Struct as e:` /
  bare `except [as e]:` clauses; bare `raise` re-raise inside a handler;
  `finally` with return/raise-override semantics; unwinding across called
  tasks; a spawned child's uncaught exception fails its future and re-raises
  at `await`.
- **Catchable built-in faults**: index out of range, `//` and `%` by zero, a
  field of `None`, `float("abc")`-style conversion faults. NOT catchable:
  OOM, compile errors, backend "unsupported" rejections.
- **VM**: handler-stack opcodes, unwinds call frames, survives `time.sleep`.
- **Native**: latch emulation; declines direct raises in a `try` body; the
  `finally` early-return skip is a live wrong-answer divergence.
- **Usage** (the migration bill): ~60 `except` sites across
  `tests/lang_cases/` (parity 20, typecheck 20, codegen 21, vm 1, parser 3,
  meta 1), 3 examples (`exceptions.velo`, `async_guard.velo`,
  `enum_main.velo`), **zero** stdlib uses.

## The proposed model

Two disjoint kinds of "something went wrong", with different machinery:

### 1. Expected errors: error unions over sum types

An error is a declared value type. A fallible task says so in its signature;
the caller either handles the error or propagates it explicitly. No hidden
control flow — every propagation point is spelled at the call site.

```python
error struct ParseError:
    pos: int
    msg: str

error struct IoError:
    path: str

task parse(s: str) -> Token ! ParseError:
    if bad:
        fail ParseError(pos, "expected digit")
    return tok

task load(path: str) -> Config ! ParseError | IoError:
    text: str = read(path) !          # `!` = try: propagate the error up
    tok: Token = parse(text) !        # error set must be ⊆ caller's
    return build(tok)

task main() -> int:
    match load("app.cfg"):            # or handle instead of propagating:
        case ParseError(pos, msg):
            print(f"parse: {msg} at {pos}")
            return 1
        case IoError(path):
            print(f"io: {path}")
            return 2
        case c:                       # the trailing capture binds the OK value
            return c.port
```

Design points (each is a decision, recommendations marked):

- **`error struct` is a struct with a marker bit.** It lowers identically to a
  struct; the marker exists so the checker can (a) forbid an error type in a
  non-`!` position where that would be ambiguous, (b) drive `!` propagation
  without guessing which sum variants are "the error half". RECOMMENDED over
  the fully-structural alternative (any sum + "propagate the variants both
  signatures share"), which breaks when `T` itself is a sum.
- **`T ! E1 | E2` is sugar for a sum** of the success type and the error
  structs — it reuses the existing sum machinery wholesale: `velo_cgproto`
  crossing, `match` dispatch, `__str__` rendering. No new runtime
  representation on either backend.
- **Propagation is postfix `!`** (`expr !`): if the value is one of the
  expression's error variants, return it from the enclosing task (checker
  verifies the enclosing return's error set is a superset); otherwise the
  expression narrows to the success type. This is Zig's `try` as a postfix,
  chosen because prefix `try` now collides with the construct being removed
  during the migration window. SPELLING IS OPEN — `expr!`, `try expr` (after
  the old `try` dies), or `expr else return` are all implementable; the
  semantics above are the fixed part.
- **Handling is `match` with the EXISTING pattern grammar** — no new
  `catch` construct: an error arm is the destructuring struct pattern
  (`case ParseError(pos, msg):`) or the variant pattern (`case ParseError as
  e:`, which binds the error object itself and covers its error when
  unguarded), and a trailing capture (`case c:`) binds the ok value. The checker requires an
  arm for EVERY error variant — a fallible result cannot be partially
  matched, or the capture arm would silently bind an error at the ok type. An ok arm (a capture, `_`, a literal) takes the ok half only, wherever it stands among the error arms; an error arm with a literal field (`case Bad(0):`) does not cover its variant. An or of error variants (`case ParseError(_, m) | IoError(m):`) is one error arm that covers each of them when it is unguarded and its fields are captures or `_` (gitea #1039, DEC-1039-1); an or mixing an error variant with an ok value is refused. A default-value
  shorthand (Zig's `catch default`) can come later as sugar; it is not needed
  for the core model.
- **A fallible result is never dropped unseen** (gitea #1453, DEC-1453): a
  `T ! E` result (or a container holding one) used as a bare statement is a
  compile error, whatever `T` is. It is handled by `!`, by `match`, or
  discarded on purpose with `_ = f()`, where `_` is the discard: it binds
  nothing, takes any type, may repeat and cannot be read. Both backends
  lower `_ = e` as the bare statement `e`. A bare `spawn` of a fallible task
  never awaited is refused the same way (gitea #1456, DEC-1456): a spawn
  of a `-> T ! E` task whose handle is never read is a compile error, as a
  bare statement and as `h = spawn ...` with `h` never read (any read of the
  name in its task counts). `_ = spawn f() inside d` discards the value AND the
  failure, like `_ = f()`. Residue, documented not closed: a handle read on
  only SOME paths (a `select` another arm wins, `if c: await h`), rebound
  before it is read, kept in a container, produced by a conditional
  expression or copied to an alias that is never read still drops its `fail`
  on the paths that do not read it (the runtime follow-up is tracked in a
  separate issue).
- **Error-set inference** (`-> T !` with the set inferred from the body) is
  DEFERRED — explicit sets first, inference only if the annotation burden
  proves real. (Same staging discipline as `any`: don't add convenience that
  weakens signatures until the strict form has been lived with.)

**Stored results (built 2026-11-28, DEC-TEST-30 in docs/testing-dream.md).**
`T ! E` is also a value type: a List element, a Dict value, a field, a
parameter and a local may hold one. Such a slot takes the union, its ok
value or one of its errors; a `return` still takes only the ok value (a
task fails with `fail`). The ok half may not hold one of the errors (the
error struct itself, a sum naming it, a protocol it satisfies): the VM tells
the halves apart by the value's own type, so such a union would be
ambiguous, and the checker refuses it where the union is written (and a
generic struct's field may not take a type parameter as its ok half, since
an instantiation at an error would be the same ambiguity). Not yet:
a fallible function type, `==` and `print` of a container of results, a
generic's type argument, a tuple position, a variadic element, and a native
spawn or channel crossing of one.

**Generic fallible tasks (built 2026-11-30, gitea #1284).** A generic task
or generator may be fallible: `task decode[T](text: str) -> T ! E1 | E2`.
The error set is fixed by the declaration (an error struct is never generic);
each instantiation is a monomorphized clone whose union has its ok half
substituted, so `!`, `match`, `fail`, a spawn's future and a select capture
read it as they read any concrete union, on both backends. A generic
parameter may also be a stored result, `r: T ! E`, which binds `T` from the
argument's ok half, or from a bare ok value (one of the errors alone binds
nothing). An instantiation whose ok half can hold one of the errors
(`T` bound to `E` itself, a sum naming it, a protocol it satisfies) is
refused at the call or spawn that binds it, for the ambiguity above.

### 2. Bugs and faults: the task dies

Division by zero, index out of range, a field of `None`, a failed conversion:
these become **task-fatal panics**, not values and not catchable. A program
faults on purpose with `fault(msg)` (README, "Faulting on purpose"), where it
would have raised an error nothing was meant to catch. The task's
`run_fn` returns `VELO_TASK_STATUS_FAILURE` with the existing
`velo_task_error_t` record (code, message, file/line). Recovery is
*structural*, at the boundaries the runtime already has:

- A **spawned child's** panic fails its result future (exactly as an uncaught
  exception does today). The default at `await` is **crash propagation** —
  the parent panics too (Erlang links). A parent that wants to survive a
  child's crash opts in at the await site, where the failure becomes a value.
  BUILT (gitea #1318) as `r = await h ! TaskFault` (and `case r = await h !
  TaskFault:` in a `select`): it binds either the result or the prelude's
  `TaskFault(name, text, code, line, spawn_line)` error struct, on a future
  spawned into `Domain(isolate=True)` (in a plain Domain the fault has
  already cancelled the siblings). A cancelled child is not a fault and still
  raises. README "`await h ! TaskFault`" has the rules.
- **Fault containment** is how code keeps running past a bug: a
  `Domain(isolate=True)` scope contains a child's fault and `await h !
  TaskFault` hands it over as a value. RESTARTING the child is the
  `supervise` stdlib (one_for_one / one_for_all / rest_for_one on isolated
  Domains, docs/lang/supervise.md).
- `main`'s panic = nonzero exit with the fault report, as today.
- **SHIPPED (gitea #125, docs/classifier-app-design.md C12):** `main` may
  additionally be declared fallible — `task main() -> int ! E:` — and its
  error half, unlike a panic, is *reported as data*: the driver renders it
  (`<TypeName>: <the struct's __str__ output>`; an ambient error struct
  (`IoError`, `ValueError`, `EOFError`, `StopIteration`, `RefineError`) renders
  `<TypeName>: <its first str field>`; any other struct with no `__str__`
  the opaque `#<TypeName>`) to stderr as `velo: error: ...` and exits 1,
  DISTINCT WORDING from the fault report above even though both currently
  share the exit status. The escape rule is unchanged for the OK half (still
  only a by-value scalar) — the error struct itself is exempt (it is
  rendered, not returned, so it never has to escape the freed per-run pool).
  A `main(args: List[str])` parameter (argv, one element per argument) ships
  alongside this; see `docs/lang/README.md`'s "The entry task's signature".

This is the observable semantics change: **programs that today catch
`1 // 0` with `except` stop compiling** (the construct is gone) and their
faults kill the task instead. The corpus has such tests; they become tests of
the fault report. This must be a deliberate decision — it is the only part of
the proposal that removes a capability rather than re-spelling one.

### 3. Cleanup: `defer` replaces `finally`

> **As built — the four exits of a block** (gitea #154 added the last):
>
> | exit | `defer` | `errdefer` |
> |---|---|---|
> | ok (fall-through, `return`, `break`/`continue`) | runs | does not run |
> | error (`fail`, a `!` propagation) | runs | runs |
> | fault (a built-in fault; gitea #99) | runs | runs |
> | cancel (Domain deadline, `d.cancel()`, a top-level kill) | runs | runs |
>
> On the cancel exit a task runs the defers armed at the park it was cancelled
> at, innermost scope first, cancel-joining each Domain scope after its own
> defers; a fault inside a cancel-time defer wins (the task fails instead of
> breaking its future). On the fault exit the order is the cancel one, from
> where the task faulted; there the ORIGINAL fault wins: a fault inside a
> defer is dropped and the remaining defers still run (DEC-99-2). A defer body cannot WAIT (checker error; file I/O is
> fine), which is what keeps every chain straight-line. Full rules:
> `docs/lang/README.md` ("A cancelled task runs its cleanup") and
> `docs/defer-on-cancel-design.md`.

`defer <stmt-block>` runs at scope exit (any exit: fall-through, `return`,
error propagation via `!`); `errdefer` runs only on the error-propagation
exits (and on cancel — see the table above). Both lower to plain code at the exit edges — which the native backend
can do *correctly* with no unwinder, because every exit edge is explicit.
This deletes the `finally` override semantics ("a `return` inside the finally
overrides the pending outcome") that produced the current divergence. The
file `with` block stays — it already desugars to open/close around a block
and gains `defer` underneath rather than a wrapping handler.

## What each backend gains and loses

| | gains | deletes |
|---|---|---|
| checker | error-set subset checks at `!`; `error struct` marker; `T ! E` sum sugar | raise-outside-handler rule; except-type-must-be-struct rule |
| VM | nothing new (sums + match exist) | `SETUP_EXCEPT`/`POP_EXCEPT`/`RAISE`, the handler stack, frame unwinding, finally-aware return codegen |
| native | nothing new (`velo_cgproto` + match exist; `!` = match + early return; `defer` = code at exit edges) | the try/except emulation, `node_raises_directly` decline, the `finally` divergence class |

The latch (`velo__err`) remains for **faults** — it is exactly the right
mechanism for "the task is dying, stop doing work on the way out" — but stops
carrying user-level control flow.

## Interactions checked

- **Generators**: a generator that can fail expectedly yields
  `-> yields T ! E`. ADMITTED (DEC-FALLIBLE-GEN chose A1 over the two
  alternatives this entry once recommended): the error belongs to the
  ITERATION, not to an element — the stream terminates and the consumer
  receives it ONCE. So the call's type is `List[T] ! E`, a pull site spells
  it `for x in gen(...)!`, and handling is the ordinary `match` one level up;
  no new construct. Rejected: `yields (T ! E)` per pull, which would tax every
  consumer's match forever to express something that happens only at the end;
  and yielding a sum, which conflates "here is an element" with "the stream
  died". A `fail` is DISTINCT from a fault: a fault still ends the stream and
  latches, unchanged.
- **Channels**: `send`/`recv` don't fail expectedly today (unbounded buffer,
  park-on-empty). The future parking-send / backpressure work
  (the engine-improvement backlog, item 5) can return
  `() ! ChanClosed`-style errors naturally under this model — better than
  inventing exceptions for it.
- **`@extern`**: C functions returning error codes map to `T ! E` wrappers
  cleanly (a C `int` status → an error struct); the current model gives them
  no principled surface at all.
- **velofmt**: token-level; needs the new keywords (`error`, `fail`, `defer`,
  `errdefer`, the `!` type/postfix forms) in its table — a row-add, same as
  enums were.
- **The meta layer**: `@compile_error` etc. are compile-time and untouched.

## Migration plan (slices, each ladder-green)

1. **Additive core** (no removals): `error struct`, `T ! E` unions, `fail`,
   postfix `!`, `match` over unions, `defer`/`errdefer`. Both backends +
   parity corpus. Old model still works; new corpus cases only.
2. **Migrate** the examples and README to the new model. REVISED at
   execution (2026-08-02): the survey showed every corpus `except` site is a
   SUBJECT-pin (exceptions_1..12, finally_1..8, bare_raise, native_
   exception_*) — tests OF the old model, which gate the still-alive
   construct. They ride until slice 4 removes it (deleting them earlier
   would un-gate try/except while it still ships). What migrated:
   `examples/exceptions.velo` → `examples/errors.velo` (the new-model
   showcase), `examples/async_guard.velo` (the sync-seam pattern for async
   consumers), README's new "Errors as values" section + the deprecation
   banner on §Exceptions, and the review-debt cross-module fixture
   (test_cross_module_same_named_error_structs_stay_distinct).
3. **The flip** — DONE (2026-08-02): built-in faults are task-fatal on both
   backends (VM: the unwinder requires `exc_raised`, so a fault bypasses
   the handler stack; native: an untyped raise marks the frame with the -2
   sentinel and the catch-all requires `error_tag != -1`), a fault runs NO
   `finally` (since gitea #99 it runs the armed `defer`s and `errdefer`s,
   §3's table), and a child's crash
   propagates through `await`/`select` (a failed future faults the
   awaiter). REVISED: the opt-in `await` CAPTURE form moved OUT of the flip
   to the future boundary-crossing slice — a `T ! E` future cannot exist
   while fallible spawn is fenced, so there is nothing to capture yet;
   supervisors are the recovery boundary. Explicit `raise` stays catchable
   until slice 4 removes the construct. Corpus surgery: 5 parity goldens
   flipped to the fault outcome (plus the inline typed-exceptions case), the 2 Domain-catch pins rewritten to
   crash propagation, absolute VM pins added (fault_uncatchable, and the
   defer pin now named fault_runs_defer since gitea #99).
4. **Removal** — DONE (2026-08-03): `try`/`except`/`finally`/`raise` are
   parse errors with pointed replacement guidance; the VM handler opcodes,
   handler stack and unwinder, the native raise/except emulation, and the
   core exception-frame payload/tag are all deleted (~1,400 net lines).
   The file-`with` desugar keeps an INTERNAL finally-only form, now
   inlined at every compile-time exit edge on BOTH backends — return AND
   break/continue (the native close used to trail an early return as dead
   code: the fd-leak residue of the finally-skip item this epic was
   seeded by, fixed here and pinned by an emitted-C text assertion). The
   statement guard completes the flip natively (a mid-body fault stops
   the task; RETURN/FAIL exempt to keep valued functions terminal).
   Region reclaim WIDENED: the raised-payload escape channel died with
   `raise`, so exception-era programs now get per-binding region slots.
   apps-velo/veloscan migrated to errors-as-values (the dogfood the
   inventory missed). README §Exceptions replaced by a removal note.

### Follow-on arc: fallible builtins (open — DONE 2026-08-03)

The epic's first consumer beyond user code: `open(path, mode)` returns
**`File ! IoError`** instead of faulting on a missing/forbidden path — the
textbook expected error the model exists for. The pieces:

- **`IoError` is a checker-SYNTHESIZED ambient error struct**
  (`{path: str, code: int}`, `code` = the core `velo_error_code_t`,
  1400 = `VELO_ERROR_FILE_OPEN`, 1403..1410 the kinds `fs.error_kind`
  reads, 1900+ = `subprocess`), appended to the program on demand when a
  fallible builtin or a `! IoError` annotation is seen — both backends then
  emit its ctor/union machinery through the ordinary error-struct paths.
  The name is RESERVED: a user `IoError` declaration is a type error.
- **The registry marker** `VELO_NAT_RET_FILE_EU` types the builtin's call;
  the VM constructs the error VALUE from the native ctx's `expected` flag
  (bad mode / OOM leave it false — still faults); native lowers the call
  to a per-program emitted `velo_cgopen_eu` wrapper over the out-param
  core shim `velo_cg_open2`, with `CT_FILE` joining the union's ok-half
  set. The union exists at CALL SITES only (no user task need return it),
  so the codegen gates scan call rtypes, not just decl signatures.
- **The split, demonstrated**: missing file → `IoError(path, code)` value;
  invalid mode string / pool exhaustion → fault. Pinned by absolute VM
  pins (`open_missing_ioerror`: path + 1403; `open_bad_mode_faults`) plus
  the `open_missing_error_path` parity case; `ioerror_reserved` pins the
  name reservation.
- `with open(p) ! as f:` composes with no new syntax (the desugar binds
  through a LET, `!`'s root position). Migration swept the corpus,
  examples (`write_file`, `async_file` — match-then-park in async bodies),
  and velofmt.

**Sockets migrated too (same template, 2026-08-03)**: `connect`/`listen`
return `Socket ! IoError` (codes 1500/1501; the path field = the address
tried, the RENDERED port for `listen(port)` — both backends render the
same digits). The enabling increment: the native async match emitter
accepts parking arms over an error-union subject, so a server matches
`listen(p)` and parks on `accept` inside the ok arm (there is no
infallible placeholder mint for sockets — the open-arc idiom could not
apply). The socket pool is threaded through SYNC functions exactly like
the file pool. `connect` parks since gitea #922, with an optional `timeout=`
(1508 on expiry, the expected half; 30 s when absent), and a name lookup
that finds the resolver's queue full is 1510, local overload, told apart
from a refused dial's 1500. `accept(s)`
returns `Socket ! IoError` too, with or without `timeout=` (gitea #2028):
running out of descriptors or buffers (1509) is the expected half, and so
is the expiry of a timeout (1506). sock_recv / sock_send are unchanged
(parking ops; their failures fault).
Out-of-range TCP ports fault on BOTH backends (the native shims gained
the VM's 1..65535 validation).

**Raw-stream sockets (gitea #55 slice S1, 2026-09-11) DEPART from that
fault-only posture on purpose.** `sock_read(s, max) -> str ! IoError` and
`sock_write(s, data) -> int ! IoError` share codes 1502/1503/1507 against the
SAME ambient `IoError` connect/listen/open already use (not a fourth error
family) — but where `sock_recv`/`sock_send` always fault on a
real fd/peer failure, a genuine `sock_read`/`sock_write` failure is the
EXPECTED half of the union, matched like `connect`/`listen`'s. The reason
is the payload: these two exist to talk to an untrusted or flaky RAW peer
(an HTTP client, `curl`) rather than another Velo process over the
trusted framed protocol, so a dropped connection is an ordinary outcome a
handler should be able to catch and respond to, not a crash. The `path`
field is always the empty string — an already-open socket has no
"address attempted" to report, unlike `connect`/`listen`'s rendered
target. `sock_read`'s own ARGUMENT validation (a non-positive `max`) still
FAULTS, the same posture `sock_send`'s oversized-message check and a
CLOSED Socket (your own `close(s)`, not the peer's) use on both — a
program cannot catch "you passed a bad argument" as an `IoError`, only a
peer's real failure. `sock_read` also parks on the fd like `accept`/
`sock_recv` (VM: `VELO_OP_SOCK_READ`; C backend: an emitted poll-then-park
state machine), the first construct to combine parking with a checked
`! IoError` result. `sock_write` parks on writability the same way
(`VELO_OP_SOCK_WRITE`; gitea #1972 made every write park, with a 30 s
default deadline).

**Conversions migrated last (2026-08-03) — the builtin arc is COMPLETE.**
`int(s)`/`float(s)` on a RUNTIME string return `T ! ValueError` (the
second ambient error struct, `{text, code}`, codes 1600/1601; overflow
rides the expected route — strtoll ERANGE is BAD_STRING on both
backends). The load-bearing design point is **literal decidability**: a
string LITERAL argument is decided at compile time — one that parses is
a plain scalar (so `const INF: float = float("inf")` and every
`int("42")` keep working unchanged, proven infallible; the stdlib's own
inf/nan spellings depend on this), and one that can never parse is a
CHECKER error. Only a runtime string is fallible, which is exactly the
"parse user input" case the migration exists for. Every other overload
(float→int, char/enum/bool) stays a plain infallible conversion; `!` on
one is a type error. Conservative fences: an escaped or oversized
literal falls back to the fallible union rather than guessing runtime
bytes.

**The boundary slice (misfit #3, 2026-08-03): `T ! E` crosses the task
boundary.** A spawned task may be fallible; the future carries the
union; `await` yields it; a `fail` resolves the future with the error
half while a fault still crash-propagates (the split is untouched). VM:
the union-at-runtime is the plain value (ok half or error struct), so
the child-result deep-copy gained the either-half dispatch
(result_borrows_pool's ERRUNION arm + the tag-fallback copy). Native:
the union rides the region machinery — the fulfill deep-copies the
error half (velo_cgproto_copy) / dups a str ok half into the child's
region, the awaiter adopts it; the fail/`!`/return paths gained
task-context arms (store into velo__result + drain, where a sync fn
returns). Ok halves admitted crossing: int/float/bool/str
(eu_cname_buf's set); enum/struct ok halves box for now. `!` on an
await is fenced BY CONSTRUCTION: postfix `!` binds tighter than await,
and a parenthesized `(await h) !` is a return edge inside the Domain —
the join fence rejects it, so match-in-Domain is the idiom. select
over a fallible future lowers on BOTH backends (slice 2 flipped the
decline baseline: the capture binds the union through the shared
region read, the arm matches it; the gate admits the same ok-half set
as the await).
The socket examples returned to honest fallible servers — the
smuggled-negative-int idiom the builtins arc had to introduce is gone.

Decision gate: slices 1–4 land **before 0.1.0**, or the whole proposal waits
for 0.2.0 and 0.1.0 ships (and freezes) the Python model — including fixing
the `finally` divergence for real. Half-migrated is the one state that must
not be tagged. RECOMMENDED: decide now, ship 0.1.0 with the new model; the
usage inventory says the migration is a few sessions, not an era.

## Open decisions (need the user)

**STATUS: ACCEPTED (2026-08-02) and shipped (Migration plan slices 1-4; follow-ons under "Misfit #2" below); the
list is kept as the record of what was asked.**

1. Adopt at all? And if so: before 0.1.0 (recommended) or after?
2. Spelling: `error struct` / `fail` / postfix `!` / `T ! E1 | E2` /
   `defer`+`errdefer` are proposals — bikeshed freely, semantics are the
   substance.
3. The capability removal: catchable built-in faults become task death. Any
   fault that must stay recoverable *in-task* (index probes?) needs a
   value-returning API instead (`get(xs, i) -> T ! OutOfRange`) — name any
   such cases now so slice 1 adds the APIs.
4. `await` capture spelling and whether bare `spawn` children's panics
   propagate at drain-join (recommended: yes, same rule as await).
5. Error-set inference: deferred as proposed, or wanted from day one?

**Misfit #2 slice 1 (2026-08-04): defer is BLOCK-SCOPED.** A
`defer:`/`errdefer:` may sit at any block depth; its bodies run at the
enclosing block's exits (top-level block exit == task exit, so the lift
is backward compatible by construction). Arming is lexical (Zig): a
loop-body defer arms per iteration. Both backends emit bodies at
compile-time exit edges from a marked scope stack (the VM's
compile_block marks mirror codegen's lower_native_block; break/continue
emit down to the loop-entry mark, defers before the with-file closes —
inner scopes first). defer-inside-defer is a parse error; a defer
inside a `with` block is CHECKER-staged one slice (the return edge
would run close-then-defer until the close itself becomes a defer).
Next: the with-file re-desugar onto block-defer, then VELO_AST_TRY
dies.

**Misfit #2 slice 2 (2026-08-04): the with-file re-desugar.**
parse_with_file mints `{ let name = resource; defer: close(name);
<body SPLICED> }` — no TRY node. The close-defer arms FIRST so LIFO
runs it LAST (the handle outlives user cleanup; pinned through file
bytes — a user defer WRITES through the handle and the read-back
proves the order). Both staged fences lifted: defer-in-with is
ordinary block-defer nesting; the generator fence lifted too — the
gen walker gained the same scoping (walker mark + exhaustion-edge
emission), a yield-free with inside a generator rides the sync block
machinery, and the remaining unhandled yield-bearing shapes decline
LOUDLY. The eu-edge residue (fail/`!` through a with declining
natively) died by construction. VELO_AST_TRY is now UNMINTED dead
machinery — slice 3 deletes it.

**Misfit #2 slice 3 (2026-08-06): VELO_AST_TRY is DELETED — the misfit
closes.** The kind (and VELO_AST_EXCEPT) left ast.h; the checker's TRY
arm (and its by-then-unreachable with-defer fence + block_contains_
defer), the VM's try_scopes/n_try + emit_unwind_to/emit_return_unwind
(the unwinder that taught the defer machinery its down-to edge
discipline), codegen's lower_native_try + the wf_finallys family, and
the gate's TRY arm are all gone. Every cleanup in the language is a
block defer; the exception building's demolition is complete.
