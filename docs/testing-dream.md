<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Testing in the dream dialect (gitea #13)

## Current state (2026-12-01): RULED (DEC-TEST-1..44); S1 BUILT; S2 BUILT; S3 `uses:` and `@facts` BUILT; S4 G4, `deadline=` and `memory=` BUILT; S5 BUILT; S6.1, S6.2 BUILT

Sections 12.2 to 12.4 (the decisions as put) live in `docs/testing-dream-decisions.md`.

**What this is.** The dream-mode design for #13 ("unit tests for private
tasks that never reach a production binary; stubs, spies and mocks through
interfaces"), widened as the user asked (2026-11-28) to effects, resources,
and a SIMULATE mode: "a task runs but all side effects go nowhere, or can be
thrown away at the end of the task". Eight test programs are written in a
fictional dialect that has every testing feature wished for. **Not
compilable.** Every divergence from today's velo is tagged `T1..T30` and
scored (a) exists, (b) planned, (c) new (a DEC). A shape that would box or
would not lower natively is a GAP (`G1..G14`), never "VM-first". The format
is `docs/bulk-ops-dream.md`'s. Written against master f5c67d9e3; the
"exists" rows marked "probed" ran on the VM and through `tools/parity.sh`
at that tree, caged (the probe programs are section 1.1).

**The design in five sentences.**
1. A test is a task marked `@test`, inline beside the code it tests or in a
   sibling `x_test.velo` that may import `x`'s `_private` names; the loader
   drops both unless `velo --test` asked, so no test reaches a binary.
2. A dependency the program owns is a `protocol`, and `Mock[P]` is a struct
   the checker synthesizes for it: typed `calls`, typed `returns`, no
   strings, no boxing; it is one more satisfier in the native tag switch.
3. A dependency the WORLD owns (files, the environment, the clock, the
   network, child processes, an AI provider) is reached through the task's
   session, so a test binds a `sim.World`: real code runs, every effect
   lands in an overlay and a typed journal, and the end of the scope
   discards it (or commits it by replaying the journal).
4. Because the runtime owns the scheduler and the timers, time is virtual
   and the interleaving is a seed: a concurrent test explores schedules and
   prints the seed that failed.
5. What the compiler already proves is assertable: `@facts[parks=0,
   native=True, rewinds=True]` on a task is a contract checked with the
   tests, and a new `uses:` fact says statically which capabilities a task
   can reach, so "this test is hermetic" is a verdict, not a hope.

**What velo already has (section 9 (a)).** `assert`; a fault read as a
value (`Domain(isolate=True)`, `r = await h ! TaskFault`); structural
protocols, a recording fake and a generic `Recorder[A, R]` behind one;
the memory budget and the deadline as values (all probed, parity); `_` privacy; a
seedable `random` and a deterministic single-core order, both equal on the
two backends; deadlock detection; per-task stdio; `--facts`; parity and teeth.

**GAPs to close first (section 10).** G1 is CLOSED (S2, #1533: a slot may
be `-> T ! E`, both backends) and G6 is CLOSED (S2, `Mock[P]` is checker
synthesis); G4 is CLOSED (S4); G7 (a) and (c) CLOSED (S5: the clock
seam, engine-wide virtual time on one core), still no dispatch-choice hook
or network seam; G8 sessions are unbuilt,
and file OPENS are not on the base seam yet.

**Slices (section 11).** S1 `@test`, `--test`, the sibling-module rule,
the rich `assert`, `--json`; BUILT: the rich `assert`, `@test` with the
loader drop and `x_test` privacy, `velo --test` (`--only`, `--list`,
`--json`, `--native`, `--both`; `src/velo/main_test.c`; DEC-TEST-26..28
(a), 12.1), and `loopboard`'s `*_checks` moved into its six
`loopboard_<x>_test.velo` siblings (ctest `loopboard_tests`, `--both`).
Residue: `--uses`/`--callers` do not see the call sites inside tests yet
(a query load drops them); `loopboard_scan.scan_fixture` stays a public
production name, read by the self-test program as well as its test. `--native`
builds the runner as `--emit-exe` does (not on a MinGW-built velo); a
runner the C backend declines is split, each test it declines alone
`declined` (it does not fail the run), the rest run. `--both` compares
the verdict, the failure's kind, line and text; a test's own output goes
to stderr (DEC-TEST-26), so it is not compared. Unpinned so far: a
runner whose tests each lower alone but not together (all `declined`),
and a native run ended by a signal; a decline costs one load and codegen
per test. S2 BUILT, four commits: G1 (a slot may be `-> T ! E`,
`codegen/120_fallible_slots.velo`); `T ! E` as a value type (DEC-TEST-30;
natively an arena cell of the `velo_cgeu_*` record,
`codegen/121_stored_results.velo`); `testing.Recorder[A, R]`, ordinary velo
in `src/velo/lang/stdlib/testing.velo` (`codegen/122_testing_recorder.velo`);
`Mock[P]` (`typecheck_mock.c`): where `Mock[P]` or `Mock[P]()` names
testing's marker struct, the checker writes `Mock[P]`, `.calls`, `.returns`
as velo source in P's module and retargets the use, so no backend learns of
mocks (`codegen/123_testing_mock.velo`, `typecheck/mocks.velo`). Residue: a
fallible function type (so no `on.<slot>`), `==`/`print` of a result, a
native crossing, a Recorder answering `T ! E`. S3 `uses:` BUILT: a class on
every registry row and by-name builtin (gate `native_uses_classified`),
`--facts`' `uses:` over the reach walk (velo/lang/reach.h, shared with
placement). `@facts[parks=, native=, rewinds=, uses=]` BUILT
(velo/lang/facts.h): a C-backend compile checks the main module's contracts
(DEC-TEST-35; a unit with no `main` as this module alone, its `native=`
noted, not checked); `fails=` BUILT on DEC-TEST-44 (a) (an upper
bound on the return's error half); `velo --test` checking them BUILT
(DEC-TEST-43 (a)): a task's broken contracts are one failing row
`<module>.<task> @facts` and the tests still run; each selected module is
loaded as the main module (an `x_test` in test mode, any other without its
tests) and judged as a build of it is, a library with a `main` appended
(the prune roots only the main module); one that then does not load is one
row `<module>.@facts`; `--only` and `--list` check none. S4
G4 BUILT (DEC-TEST-37 (a)): `velo_nursery_expire` marks each child's record, and
the child fails its future with code 6 (`codegen/125_domain_deadline.velo`).
`@test[deadline=<duration>]` BUILT: the runner's Domain for each test takes
it, or 10 s (8.5; `0ms` none); the Domain's own expiry (code 6, line 0) is
reported as `the test's deadline <d> expired` at the test's line, an inner
Domain's is the test's own fault (a sync call it cuts too, #1639).
`@test[memory=, memory_vm=]` BUILT (DEC-TEST-41, -42 (a)): the native
runner's Domain takes `memory=`, the VM runner's `memory_vm=`, none by
default; a fault whose text ends in that budget's own (a nested join's
too) is reported as `the test's memory budget <m> is spent` at the test's
line; the checker holds both to Domain's 1MB floor. The G5 gap stays: the VM
counts arena chunks only, so a List or str grower may never trip it
(`domain_memory_strings_vm`). S5 virtual time BUILT
(`docs/timer-subsystem.md`,
"Virtual time"): `velo_clock_now_ns` is the seam both backends read; when
every task waits the single-core engine jumps the clock to the next timer
deadline; both clocks start at 2000-01-01T00:00:00Z; `velo --test` runs in
it (its ms are virtual, equal on both backends), `--virtual-time` runs a
program in it, a native binary reads `VELO_VIRTUAL_TIME` (and the
`VELO_LOG_LEVEL` `velo --test` sets: `error` at info or warning). Jobs in flight
hold the clock; a real descriptor wait advances it by the real time taken.
DEC-TEST-38..40 (one core, the start instant, real I/O) ruled (a).
Residue: `@test[real=[clock]]`, a settable start, multi-core jumps. S6 the World: S6.1 BUILT (refusal
and the journal, 5.7) and S6.2 BUILT (the copy-on-write file overlay and
its honest limits, 5.8); S6.3 commit and the outbox wait for OS S6, S6.4
`--dry-run` for OS S2 (seams in 5.7 and 5.8). S7 properties. S8 exploration
and injection. S9 tapes, snapshots, mutation, coverage.

**Decisions.** DEC-TEST-1..33 ruled 2026-11-28, all (a) but 32 (b); 34 and 35 (a) on 2026-11-29 (12.1;
22..25: the World, decisions.md 12.3; 26..28: S1's runner; 30..33: S2's mocks, 12.1);
DEC-TEST-36 (a) ruled 2026-11-29 (decisions.md 12.3: an `@extern` in a World faults);
37 (S4's deadline value) (a) on 2026-11-30, as built; 38..40 (a) ruled
2026-11-30 while S5 was built (12.1: virtual time on one core; both clocks
start at 2000-01-01T00:00:00Z; a real descriptor wait advances the clock by
the real time taken).
DEC-TEST-41 (what `@test[memory=]` bounds on the VM), DEC-TEST-42 (a
test's default memory budget), DEC-TEST-43 (how `--test` reports a broken
`@facts`) and DEC-TEST-44 (what `fails=` means) put and ruled (a)
2026-12-01 (decisions.md 12.4).
Next slice reads its section 11 row, listing and DECs.

---

Tags: T1 `@test`; T2 the sibling test module; T3 the rich `assert`; T4
`Mock[P]`; T5 a fallible protocol slot; T6 `testing.Recorder`; T7 a
`sim.World` bound by `Domain(session=)`; T8 the effect journal; T9 commit
and discard; T10 the policies for effects that cannot be undone; T11
virtual time; T12 schedule exploration; T13 typed fault injection; T14
resource bounds and outcomes as values; T15 leak checks; T16 `@facts`; T17
the `uses:` fact; T18 a parameterised test is a property; T19 seed replay
and tape shrinking; T20 golden files; T21 doctests; T22 the runner; T23
both backends; T24 mutation; T25 coverage; T26 `--dry-run`; T27 an agent's
tool call previewed, then committed; T28 the in-world network; T29
`--changed`; T30 tapes.

## 1. Ground truth

**The evidence that #13 is real** (as it stood before S1 moved them).
`apps-velo/loopboard_lanes.velo:259` was `task lane_checks() -> List[str]`, a PUBLIC task in a production module
whose only caller is `apps-velo/loopboard_selftest.velo`; beside it sits
`const lane_checks_expected`. `loopboard_issue`, `_box`, `_plan` and
`_page` carry the same pair. They exist because a test cannot reach a
private task from another module, so the test body moved INTO the module
and was made public. Commit 73249592f then moved the self-test's driver to
its own program "so the board's emit has headroom", but the `*_checks`
tasks and their expected texts are still public names of production
modules, checked on every compile of the server (its emitted C drops them
as unreached). Every dream
feature below is measured against deleting that pattern.

**Today's surface (probed where marked).**

| What | Today |
|---|---|
| `assert cond, msg` | A soft keyword the parser rewrites to `if not cond: fault("AssertionError: " + msg)` (`parser_stmt.c:2466-2560`); no operand values; never stripped (`docs/lang/ref-02-diagnostics-error-warning-note.md:83-91`) |
| A fault | Ends the task; nothing catches it in place. `with Domain(isolate=True)` contains a child's; `r = await h ! TaskFault` reads it as `TaskFault(name, text, code, line, spawn_line)` (probed, parity; natively only as a binding's whole right side, `codegen_native.c:233`) |
| Privacy | A top-level name starting `_` is module-private; `from lib import _f` is "'_f' is private to module 'lib' (a leading '_' means module-private)" (`loader.c:1051`; probed). No escape hatch for user code; fields have no privacy |
| `protocol` | Bodiless `def` slots; satisfaction is structural; no generics, no defaults, no decorator above one (`parser_decl.c:1276-1330`, `:1833`); natively a `{tag, obj}` pair dispatched by a switch over the known satisfiers (`codegen_program.c:1185`) |
| A fallible slot `def get(mut self, u: str) -> str ! Down` | Was a PARSE error: "expected a newline (a protocol method has no body) but got BANG" (probed). the agents design (#1530) DEC-AGENT-3 works around it with a sum return. Closed by S2 (#1533) |
| A hand-written recording fake behind a protocol | Works (probed, parity) |
| A generic `Recorder[A, R]` with `calls: List[A]`, the mock holding `Recorder[Tuple[str, str], bool]`, `assert m.send_.calls == [("ann", "hi ann"), ...]` | Works (probed, parity). The explicit `Recorder[A, R](...)` constructor is "unbound name" (inference from the field type works) |
| Function values | In fields, lists, dicts; effects `parks`/`mutates` on the type (`docs/function-effects-design.md`). A `parks` value is VM-only until FX3. A closure captures a `mut` int BY VALUE, so a closure cannot count its own calls |
| Macros | An item macro above a struct returns methods, above a task returns tasks; none can mint a struct, and the `ast` module has no `ProtocolDecl` (`docs/macros-design.md:26-28`; `stdlib/ast.velo:751-755`) |
| `@if` | Folds type tests and constant ints; a `const` does not fold, and there is no build-flag test, so nothing can say "only in a test build" |
| `Domain(50ms, memory=1MB, isolate=True)` | Landed on both backends. A memory overrun is a fault, readable as a `TaskFault` (probed, parity). A deadline overrun cancels; `await h ! TaskFault` of the cancelled child raised "awaited task failed" in the awaiter (probed), and since S4 reads as a `TaskFault` with code 6 (G4 closed) |
| The clock | `velo_clock_now_ns` (`timer.c:48`) and `velo_clock_realtime_ns` call the OS; no seam. A virtual clock was "rejected as an epic-sized change ... unless the maintainer wants deterministic replay later, in which case it is the same mechanism" (`docs/debugger-core.md`, DEC-D0-TIME (c)) |
| The scheduler | One core by default; FIFO per priority band; the single-core order is deterministic and equal on both backends (`docs/lang/execution-order.md`: class G guaranteed, class D deterministic at one core but "not promised"). No hook picks the next task. File I/O offload completion order is not classified there; inferred unordered (helper threads) even at one core |
| Park points | Enumerated per task by the cancel plan; `--facts m.t` prints `parks: 2: 87:5 scope-join; 89:9 parking-call 'recv'` |
| `random` | `random.seeded(n)` gives a `Random` VALUE the caller passes; written in velo, the same sequence on both backends |
| Clock, env, files, sockets, subprocess | AMBIENT free calls (`datetime.now()`, `sys.getenv`, `open`, `fs.*`, `connect`, `subprocess.run`, `httpclient.request`) |
| Sessions | `os.Session` (cwd, environment, optional narrower root) bound by `with Domain(session=s)`: `docs/os-api-design.md` 7.1, DEC-OS-32..39 OPEN, nothing built |
| The file base | `velo_file_base_t {dirfd, dir}` under the five mutations (`include/velo/file.h:414`, landed b9c5dce08); opens, stat and readdir join it in OS S6a |
| The network | `velo_ipc_*` free functions over an fd; `http.velo` is velo over `listen`/`accept`/`sock_read`/`sock_write`; no transport seam |
| Fault injection | A handful of single-purpose env seams (`VELO_STREAM_FAULT`, `VELO_OFFLOAD_TEST_DELAY_MS`, ...); no framework |
| A test runner for velo programs | None. `velo --new`'s CMake registers `velo --quiet main.velo` and a `main_native` run of the built executable, and reads the exit status |
| Coverage, mutation | None (`tools/teeth_run.sh` is mutation by hand, one fix at a time) |
| Fuzzing | `tools/fuzz/gen.velo` builds well-typed programs, differential through `parity.sh`, minimised by line deletion (`docs/fuzzer.md`): it fuzzes the COMPILER, not a user's task |

### 1.1 The probes

Each ran on the VM and through `tools/parity.sh` ("PARITY ok") unless it
says otherwise. Reduced to the lines that carry the claim:

```python
# p1: a recording fake behind a protocol (parity)
protocol Clock:
    def now_ms(mut self) -> int
struct FakeClock:
    t: int
    calls: List[int]
    def now_ms(mut self) -> int:
        self.calls.append(self.t)
        self.t += 10
        return self.t
# stamp(mut c: Clock) calls it twice; then: assert f.calls == [0, 10]

# p2: a child's failed assert read as a value (parity)
with Domain(isolate=True) as d:
    h1 = spawn bad() inside d           # bad: assert len(xs) == 2, "expected two"
    r1 = await h1 ! TaskFault           # natively only in this binding form
    match r1:
        case TaskFault(name, text, code, line, spawn_line):
            print(f"FAIL {name}: {text} @{line}")   # FAIL bad: AssertionError: expected two @6

# p3: `def get(mut self, url: str) -> str ! Down` in a protocol
#     error: expected a newline (a protocol method has no body) but got BANG

# p4: a generic recorder, typed call tuples (parity)
struct Recorder[A, R]:
    calls: List[A]
    script: List[R]
    def call(mut self, a: A) -> R:
        self.calls.append(a)
        return self.script[len(self.calls) - 1]
struct MockMailer:
    send_: Recorder[Tuple[str, str], bool]
    def send(mut self, to: str, body: str) -> bool:
        return self.send_.call((to, body))
# mut m: MockMailer = MockMailer(Recorder([], [True, False]))
# assert m.send_.calls == [("ann", "hi ann"), ("bob", "hi bob")]
# `Recorder[Tuple[str, str], bool]([], [...])` instead: unbound name 'Recorder'

# p5: a memory overrun as a value (parity)
with Domain(memory=1MB, isolate=True) as d:
    h = spawn hog() inside d            # fills a Dict[int, int] with 400k keys
    r = await h ! TaskFault             # "the Domain's memory budget (1 MB) is spent"
# with Domain(20ms, isolate=True) and a child sleeping 200 ms instead (VM):
#     runtime error: awaited task failed      (in the awaiter: G4, closed by
#     S4: now TaskFault("slow", "the Domain's deadline expired", 6, 0, ...))

# p6: `from lib6 import _twice` in lib6_test.velo
#     error: '_twice' is private to module 'lib6' (a leading '_' means module-private)
```

## 2. L1. A private helper (T1, T2, T3)

```python
# wordfreq.velo
"""wordfreq: the most frequent words of a text."""

task _fold(w: str) -> str:
    """Lowercase, edge punctuation stripped."""
    return w.lower().strip(".,;:!?\"'")

task top(text: str, n: int) -> List[Tuple[str, int]]:
    """The n most frequent folded words, ties by first appearance."""
    ...

@test                                           # T1
task fold_strips_edges_only() -> None:
    """Inner punctuation survives."""
    assert _fold("Don't!") == "don't"           # T3: a failure prints both sides
    assert _fold("...") == ""
```

```python
# wordfreq_test.velo                              T2: the sibling module
"""Tests for wordfreq that need more than its own imports."""

import fs
from wordfreq import top, _fold                 # T2: `_fold` is importable HERE

@test
task counts_the_fixture() -> None ! IoError:    # an error return is a failure
    """The checked-in sample."""
    got = top(fs.read_file("fixtures/sample.txt")!, 2)   # (planned: F5)
    assert got == [("the", 14), ("of", 9)]
```

```
$ velo --test wordfreq.velo
wordfreq.fold_strips_edges_only ... FAIL
  wordfreq.velo:14:5: assert _fold("Don't!") == "don't"
    left:  "don't!"
    right: "don't"
wordfreq_test.counts_the_fixture ... ok
1 failed, 1 passed (2 tests, VM, 3 ms virtual, seed 0)
```

A `@test` task takes no parameters (one that does is a property, L7) and
returns `None` or `None ! E`. Inline, it sees every name of its module,
which is the whole answer to "private tasks". It may use only what its
module already imports: a test that needs a mock, a fixture reader or the
`sim` module lives in the sibling, so production modules never grow
test-only imports and nothing needs conditional compilation (G10).
`x_test.velo` beside `x.velo` is the one module allowed to import `x`'s
`_` names; nothing may import a `_test` module, so it is never in a
program's import graph.

Unless `--test` is given the loader drops every `@test` task after parsing
it (so a syntax error is still reported) and before the check. An
`--emit-c` therefore cannot contain a test (it already drops a task
nothing reaches; the drop makes it a rule), and a gate in the pattern of
`runtime_link_boundary` proves it over the apps. With this, `lane_checks`
becomes a `@test` in `loopboard_lanes.velo`, its expected text a golden
file (L8), and the production modules lose both public names.

## 3. L2. A handler with a mocked client and a virtual clock (T4, T5, T6, T11)

```python
# quotes.velo
"""quotes: an HTTP handler caching an upstream price for a minute."""

from datetime import monotonic_ns
from http import Request, Response, response

error struct Down:
    why: str

protocol Upstream:
    def price(mut self, symbol: str) -> int ! Down      # T5 (G1 today)

struct Quotes:
    up: Upstream
    cached: Dict[str, Tuple[int, int]]          # symbol -> (price, at_s)

    def handle(mut self, req: Request) -> Response:
        """GET /<symbol>: the price, at most 60 s old."""
        sym = req.path[1:]
        now = monotonic_ns() // 1000000000       # ambient: the engine's clock
        if sym in self.cached and now - self.cached[sym][1] < 60:
            return response(200, str(self.cached[sym][0]))
        match self.up.price(sym):
            case Down(why):
                return response(502, why)
            case p:
                self.cached[sym] = (p, now)
                return response(200, str(p))
```

```python
# quotes_test.velo
"""quotes: the cache, against a mock upstream, in virtual time."""

from http import Request
from quotes import Down, Quotes, Upstream

task _get(mut q: Quotes, sym: str) -> str:
    """One request's body."""
    return q.handle(Request("GET", "/" + sym, "HTTP/1.1", [], "")).body

@test
task a_fresh_price_is_served_from_the_cache() -> None:
    """Two requests inside a minute reach the upstream once."""
    mut up = Mock[Upstream]()                    # T4
    up.returns.price = [101, 102]                # typed: List[int | Down]
    mut q = Quotes(up, {})
    assert _get(q, "VELO") == "101"
    time.sleep(59s)                              # T11: virtual, costs nothing
    assert _get(q, "VELO") == "101"
    time.sleep(2s)
    assert _get(q, "VELO") == "102"
    assert up.calls.price == ["VELO", "VELO"]    # typed: List[str]

@test
task an_upstream_failure_is_a_502() -> None:
    """The error half of the slot is scripted like a value."""
    mut up = Mock[Upstream]()
    up.returns.price = [Down("timeout")]
    mut q = Quotes(up, {})
    assert q.handle(Request("GET", "/X", "HTTP/1.1", [], "")).status == 502
    assert up.order == ["price"]                 # across slots, in call order
```

`Mock[P]` is a TYPE the checker synthesizes once per protocol used that
way, the way it mints an enum's `.of` task: a struct with one method per
slot of `P`, and three members whose fields are named after the slots:

- `calls.<slot>`: a `List` of the slot's arguments, the bare type for one
  parameter and a `Tuple` for several (`List[Tuple[str, str]]`).
- `returns.<slot>`: a `List` of the slot's result type, consumed one per
  call. For a fallible slot `-> T ! E` the element is the SUM `T | E`, the
  shape a `match` on the call already sees and a `List` of which lowers
  today; `List[int ! Down]` does not parse and is not asked for (G14). Running past its end faults `Mock[Upstream].price: no scripted
  return for call 3`; a slot returning `None` needs no script.
- `on.<slot>`: optionally a function value of the slot's type, called
  instead of the script (a fake's behaviour, a spy's record).
- `order`: `List[str]`, the slot names in call order.

Nothing here is dynamic. A misspelled slot is a compile error; a scripted
value of the wrong type is a compile error; a slot added to the protocol
appears in every mock at the next compile. There is no expectation DSL
(`expect().times(2).with(...)`): the record is typed data and `assert`
compares data, so the test reads in program order (arrange, act, assert)
and the failure prints both lists. Natively the mock is one more satisfier
of `P` in the tag switch; it exists only in programs that name `Mock[P]`,
which are test programs.

`time.sleep(59s)` returns at once: under `--test` the engine's clock is virtual
(T11). When every task is parked and the earliest thing that can wake one
is a timer, the clock jumps to that deadline. `monotonic_ns()` and
`datetime.now()` read the same virtual clock, so TTLs, timeouts, retries
with backoff and `Domain` deadlines are tested exactly, in microseconds,
with no flake.

What works TODAY without any of this (probed, parity): write
`struct FakeUpstream` by hand with a `calls: List[str]` field, or hold a
generic `Recorder[A, R]`. `Mock[P]` removes the hand-writing and keeps the
mock in step with the protocol; S2 ships `testing.Recorder` first.

## 4. L3. A producer and a consumer under schedule exploration (T12, T19)

```python
# pipeline_test.velo
"""pipeline: every item is delivered once, in order, on every schedule."""

import sort
from pipeline import batcher, produce          # Chan[int] in, Chan[List[int]] out

@test[explore=2000]                             # T12
task no_item_is_lost_or_duplicated() -> None:
    """Three producers, one batcher that flushes on size or on a timer."""
    items: Chan[int] = Chan(4)
    batches: Chan[List[int]] = Chan(2)
    mut seen: List[int] = []
    with Domain(5s) as d:                        # virtual: a hang fails fast
        spawn batcher(items, batches, 8, 10ms) inside d
        for p in range(0, 3):
            spawn produce(items, p * 100, 20) inside d
        while len(seen) < 60:
            seen += recv(batches)
        d.cancel()
    assert sort.sorted(seen) == [p * 100 + i for p in range(0, 3) for i in range(0, 20)]
```

```
pipeline_test.no_item_is_lost_or_duplicated ... FAIL (schedule 417 of 2000)
  pipeline_test.velo:21:5: assert sorted(seen) == [...]
    left:  59 items; first difference at [19]: 100, expected 19
  seed 0x5eed0417, 9 choices; shrunk to 3:
    at pipeline.velo:44 (parking-call 'recv') ran produce#2 before batcher
    at pipeline.velo:51 (select) the 10 ms timer fired before the send
    at pipeline.velo:58 (scope-join) batcher was cancelled holding 1 item
  replay: velo --test pipeline_test.velo --only no_item_is_lost --seed 0x5eed0417
```

A velo task runs until it parks, and the park points are a list the
compiler prints (`--facts`: `parks:`). So an interleaving is a sequence of
choices "which ready task runs next", one per park, and a seed names it.
With `explore=N` the runner runs the test N times on one core, replacing
the FIFO pick with a seeded one (random walks first, then PCT-style
priority schedules that find shallow ordering bugs with few runs); timers
that are due together fire in a seeded order. A failing choice sequence is
shrunk (drop choices back to FIFO while it still fails) and printed as
source positions, because each choice IS a park site the plan names.
`--seed` replays it, under the debugger too (`debug`, DAP), which turns a
one-in-a-thousand failure into a breakpoint session.

The claim that one core suffices: between two parks a task touches only
its own memory (tasks share nothing by default), so its steps commute with
every other task's and a multi-core run is equivalent to SOME single-core
interleaving of park-to-park blocks. The exceptions are exactly the things
that are shared: a `shared` collection (each operation or `transaction` is
one atomic commit, so the explorer treats each as a choice point too), the
world outside (L4 makes that deterministic), and `@extern` C. This is the
design's hypothesis, not a proved theorem; S8 validates it against the class-U
`--cores N` divergences the suite has met (the `system_cores` failures):
each must be reached by some one-core schedule. Data races inside the
runtime itself are not in scope (8.6).

Without `explore`, a test still runs on the deterministic single-core
order (`docs/lang/execution-order.md`, classes G and D), so every run of
a test is the same run, file offload completion aside (G11). `--test`
would make class D a promise for tests; today it is "not promised".

## 5. L4. A file tool in a World (T7, T8, T9, T10, T13, T26): the centrepiece

The user's dream: "a task runs but all side effects go nowhere, or can be
thrown away at the end of the task."

```python
# rotate.velo
"""rotate: compress logs older than a week, drop those older than a month."""

import fs
import subprocess
from datetime import now

task rotate(dir: str) -> int ! IoError:
    """Returns how many files it touched."""
    mut n = 0
    for e in fs.list_dir(dir)!:
        age = now().sub_ns(fs.stat(dir + "/" + e.name)!.modified_ns).days()
        if not e.name.endswith(".log"):
            continue
        if age > 30:
            fs.remove_file(dir + "/" + e.name)!
            n += 1
        elif age > 7:
            _ = subprocess.run(["gzip", dir + "/" + e.name])!
            n += 1
    fs.write_file(dir + "/.rotated", now().isoformat())!     # (planned: F5)
    return n
```

```python
# rotate_test.velo
"""rotate: the REAL code, in a World; the assertions are on what it did."""

import fs
import sim
from rotate import rotate
from sim import FileRemove, FileWrite, Spawn

@test
task old_logs_go_and_week_old_logs_are_compressed() -> None ! IoError:
    """Three logs of three ages."""
    w = sim.current()                            # T7: the test's own World
    fs.make_dir("logs")!                         # lands in the overlay
    for name, days in [("a.log", 40), ("b.log", 10), ("c.log", 1)]:
        fs.write_file("logs/" + name, "x")!
        w.set_modified("logs/" + name, w.now().sub_days(days))
    w.on_run(["gzip"], sim.exit(0))              # T10: a child process is FAKED
    w.clear()                                    # the arrangement is not the act

    assert rotate("logs")! == 2

    assert w.effects() == [                      # T8: a typed journal
        FileRemove("logs/a.log"),
        Spawn(["gzip", "logs/b.log"]),
        FileWrite("logs/.rotated", 20),
    ]
    assert fs.exists("logs/c.log")               # reads see the overlay

@test
task a_full_disk_is_reported_not_swallowed() -> None:
    """T13: an injected error must be one the signature declares."""
    w = sim.current()
    fs.make_dir("logs")!
    w.fail(sim.Cap.FS_WRITE, 1409)               # NO_SPACE on the next file write
    match rotate("logs"):
        case IoError(path, code):
            assert code == 1409
        case n:
            assert False, "rotate hid a failed write"
```

```
$ velo --dry-run rotate_main.velo /var/log/app            # T26
would remove  /var/log/app/access.2026-10-01.log
would remove  /var/log/app/access.2026-10-02.log
would run     gzip /var/log/app/access.2026-11-15.log     (not run: answered exit 0)
would write   /var/log/app/.rotated (20 bytes)
4 effects, none applied; 0 escaped
```

### 5.1 What a World is

A `sim.World` is a session (`docs/os-api-design.md` 7.1) whose capabilities
write to an overlay and a journal instead of the world. It is bound the
way every session is, `with Domain(session=w.session):`, so structured
concurrency bounds it: every task the body spawns inherits it, the scope's
join waits for them, and the World's effects are complete when the scope
ends. A deadline and a memory budget on the same `Domain` bound its time
and space. Worlds nest: an inner World's lower layer is the outer one, and
committing the inner one lands its effects in the outer overlay (a
savepoint).

| Effect | In a World | Kind |
|---|---|---|
| File and directory writes, removes, renames (`open` for write, `fs.*`) | A copy-on-write OVERLAY: the first write to a file copies it up into the World's upper directory (a reflink where the volume has them); a remove is a whiteout; `list_dir` merges upper, lower and whiteouts. Reads see the overlay first, then the real file | contained |
| `os.chdir`, `setenv`, `unsetenv` | The session's own cwd record and table: sessions give this with no new mechanism | contained |
| `print`, the task's streams | Untouched by default (a task's stdio is not session state); the test runner redirects them per test with the existing per-task slots | contained by the caller |
| `sleep`, timers, `now()` | The clock policy: `Policy.REAL`, or virtual when the engine runs in virtual time (T11) | harmless or virtual |
| Randomness from `secrets` | Seeded from the World's seed | virtual |
| `subprocess.run`/`start` | By policy: refuse (default), fake (`w.on_run`), or record and answer exit 0 | cannot be undone |
| `connect`, `listen`, `httpclient.request`, `pq`, `tls` | By policy: refuse (default), tape (T30), in-world peer (T28), outbox for one-way sends, or pass through | cannot be undone |
| An AI provider call | The provider is a `protocol` (the agents design, #1530): a `Mock[Provider]` or `ai.fake`; a real provider is a network call and falls under the network policy | cannot be undone |
| `@extern` C, `sqlite3` | `sqlite3.open` will join the session cwd (DEC-OS-37 (a), open; OS S6), so the database file is copied up like any file. Any other `@extern` is refused unless its declaration says `@extern[contained]` | outside the seam |

### 5.2 Discard, commit, and what cannot be undone

**Discard is the default**, and it is free: the upper directory is removed,
the session is dropped, the journal is freed. A World that is never
committed leaves the real world exactly as it found it, except for effects
that ESCAPED (below), which the journal lists as escaped.

**Commit is a replay**, `w.commit() -> None ! CommitError`. It applies the
journal in order against the lower layer: each file is renamed into place
from the upper directory (atomic per file), whiteouts remove, the cwd and
environment changes are stored into the binding session, the outbox is
sent. It is NOT an atomic transaction: no file system offers one over
several files. If step k fails, `CommitError(applied, failed, why)` says
how far it got and the World keeps the rest, so the caller can retry or
report. Before applying anything, commit VALIDATES: each lower file the
World read or copied up must still have the identity (inode, size, mtime)
it had then, or commit refuses with a conflict and applies nothing. That
is the optimistic rule `with d.transaction():` already uses for shared
collections: validate the reads, then publish.

**Three kinds of effect, honestly:**

1. **Contained** (files, cwd, environment, streams): the World holds them;
   discard forgets, commit replays.
2. **Deferrable** (a one-way send: a detached child nobody waits for, a
   datagram, a webhook whose reply is ignored): journaled in an OUTBOX and
   performed at commit. Only valid when the program does not read a reply,
   which the types say: the call's result is discarded (`_ = ...`) or
   `None`.
3. **Interactive** (a request whose reply the program reads, a child whose
   exit status it branches on, C code): the program cannot continue without
   an answer NOW, and the answer cannot be un-asked. There are exactly
   four honest options, chosen per capability when the World is made:
   **refuse** (the call returns its ordinary error, `IoError` with a new
   code beside 1402 SANDBOX, so the program's own error path runs);
   **fake** (a scripted answer: `w.on_run`, a `Mock`, an in-world peer);
   **tape** (answer from a recording, T30); **pass through** (do it for
   real and mark the journal entry `escaped=True`). Time is the fourth
   uncontainable thing: real time that passed has passed. Under virtual
   time none passes.

`w.escaped()` is the list of effects that reached the real world. A test
asserts it is empty; `--dry-run` prints its count.

### 5.3 The journal is a value

```python
type Effect = (FileWrite | FileRemove | DirMake | DirRemove | Rename
               | Chdir | EnvSet | EnvUnset | Spawn | Connect | Listen
               | Send | HttpRequest | Refused)

struct FileWrite:
    path: str               # as the program named it, session-relative
    size: int               # the file's size when the World ended
```

One sum type in the `sim` module, so `assert w.effects() == [...]`
compares typed data and a `match` filters it. Writes to one file coalesce
into one `FileWrite` (the overlay is file-granular; `w.read(path)` gives
the content). `Refused(what, detail)` records each refusal, so "it tried
to open a socket" is assertable even though nothing happened. This is the
mock of the whole world: no per-dependency mock is written, and the code
under test is the real code calling the real `fs`.

### 5.4 Cost, and the static rules

**Simulate mode is a runtime property of the session, not a compile mode.**
The seams it uses are the ones sessions already add: a relative path loads
the task's session pointer (NULL means the default session); a World is a
non-NULL session whose base carries an overlay. A program that never makes
a World pays the session's own cost and nothing more; there is no second
build of the stdlib and no flag in emitted C. Both backends agree by
construction where the effect is an `@native` row: a row is the SAME C
function on the VM and natively (`include/velo/lang/native.h`: "the only
arrangement in which they cannot drift"). The compiler builtins (`open`,
`connect`, `listen`, `sleep`; `builtin_names.c`) are lowered by each
backend separately onto shared runtime calls (`velo_file_*`,
`velo_ipc_*`, `velo_task_sleep_ms`), so the World's check sits IN that
shared call, below both lowerings. The journal crosses into velo as
scalars (`_effect_count()`, `_effect_kind(i)`, `_effect_path(i)`) that
`sim.velo` assembles into the sum, so no native returns a boxed list.

**The overlay is a third kind of base.** `velo_file_base_t` is a cwd today
(`dirfd`, `dir`), and 7.8 of `docs/file-api-design.md` already plans a
separate field for a session's own root. The overlay is one more: an upper
directory descriptor and a whiteout set. The rooted `*at` helpers resolve
"upper, then whiteout, then lower" for a read and "copy up, then upper"
for a write. It needs OS S6a first (opens, stat and readdir on the base).
Honest limits, as overlayfs has them: renaming a lower DIRECTORY copies
the tree up or is refused in v1; hard links break at copy-up; an `mmap`
for write copies up first; a `File` opened BEFORE the World was bound
bypasses the path seam, so a write through a handle from another session
is refused (each handle records its session; one pointer compare).

**The simulation is provably total, which interception never is.** rr,
gVisor and Antithesis catch effects at the system-call boundary and must
handle whatever arrives. Velo's effects are a CLOSED set: every way out
of the language is an `@native` row, a compiler builtin (`builtin_names.c`,
lowered per backend onto shared runtime calls) or an `@extern`
declaration, and the call graph is static. So each row and each builtin
gains a capability column (`fs`, `net`,
`proc`, `clock`, `entropy`, `env`, `extern`, or none), `--facts` gains a
`uses:` line (T17) closed over the calls, and a gate refuses a row or a
builtin with no class, as `spdx_headers` refuses a file with no area. Then:

- `velo --dry-run` can say BEFORE running: "`main` reaches `@extern
  libusb_open` (not contained); refusing", or run it with that call
  refused.
- The test runner knows statically which tests are hermetic (`uses:` is
  empty or all contained) and may run them in parallel and cache their
  verdict against the sources' hash.
- "This parser does no I/O" is `@facts[uses=none]` on the parser.

### 5.5 Beyond tests

- **`velo --dry-run prog.velo`** (T26): `main` in a World, the journal
  printed, everything discarded. `terraform plan` for any velo program,
  with no cooperation from the program.
- **An agent's tool call, previewed** (T27, L5): the tool runs in a World;
  the user sees the journal; approval commits it.
- **The shell**: `try <command>` runs a command in a World and prints what
  it would do; a subshell is already a session in 7.1.
- **A safe what-if** in a server: run a migration against the overlay,
  check invariants, commit or drop.

### 5.6 Prior art, and what differs

| Prior art | What it gives | What velo's World does differently |
|---|---|---|
| Database transactions | Atomic commit, isolation, rollback | Commit is a validated replay, not atomic; isolation is optimistic (validate at commit) |
| Haskell STM | Refuses I/O in a transaction by type, because I/O cannot be undone | The same honesty, one step further: contained I/O is allowed, the rest is refused, faked or marked escaped |
| overlayfs, container layers | Copy-on-write files for a process tree | Per SCOPE, inside one process, portable (no namespaces, works on Windows and macOS), and journaled |
| Nix, Bazel sandboxes | Hermetic builds by denying the world | The same default (refuse), plus an overlay so writes work, plus a static proof from `uses:` |
| rr, VCR cassettes | Record and replay of a run or of HTTP | Tapes are one policy (T30); determinism comes from the scheduler and clock, not from recording them |
| Effect handlers (Koka, OCaml 5, Unison abilities) | A handler chosen by dynamic scope; aborting or resuming | The same shape with a FIXED effect set: refuse is the aborting handler, fake and tape resume with a value, the outbox resumes with unit and logs. Kept closed on purpose (section 8.3) |
| Antithesis, FoundationDB, TigerBeetle simulation | A whole system in a deterministic simulator | Language-level and far cheaper, at any `Domain`; stops at `@extern` |
| `terraform plan` / `apply` | The plan is the journal, apply is the commit | For arbitrary code, not a declarative config |

### 5.7 What S6.1 built, and its seams

A World is a session made with `velo_session_create_world`
(`include/velo/world.h`, `src/velo/core/world.c`); `sim.new_world()` makes
one and holds it by an id, as an `os.Session` is (`velo/lang/simlang.h`).
The check is `velo_world_current()` inside the shared runtime calls: the
`velo_file_*` write entries, `velo_session_chdir` (journals), the
`velo_ipc_listen_*` and `velo_connect_create_*` calls,
`velo_subprocess_start`, and before each `@extern` call (DEC-TEST-36 (a):
the VM's EXTERN_CALL, the emitted `velo_extwrap_`/dispatch wrapper or a
direct call's `(<refused> ? 0 : <call>)`, after every argument, and not at
all once an argument faulted). A session made inside a World
(`os.new_session()` in the block) is in that World too. While no
World is alive it is one relaxed load. An offload job runs in its
submitter's World. Until S6.2 every file write was refused as well; 5.8
says what the overlay made of them. The journal has one
entry per kind and subject, first position kept: `Chdir(path)` (the
session's latest cwd) and `Refused(what, detail)`; `w.effects()` assembles
it from scalar rows (`_effect_kind(id, i)`, ...), `w.discard()` forgets it
and refuses what follows (naming R158; `codegen/124_sim_world.velo`,
`tests/unit/test_world.c`, TSan in `tools/tsan_cores.sh`).

Residue: a World is dropped only by `w.discard()` (a World a program
forgets, or never reaches the discard of, stays in the registry and keeps
the check live for the rest of the process: no discard at scope end yet);
calling any non-contained `@extern` makes the whole program thread the
fault latch (DEC-TEST-36 (a)), unmeasured by a bench so far; a coroutine
`@extern` (a module spawn) is not refused; no stdlib
`@extern` is declared contained (`tls`, `term`, `tui`, `pq`, `sqlite3` fault
in a World); `sim.current_world()`, `w.escaped()`, `Policy` and `on_run`
wait for their slices, the environment rows for OS S6. Seams: S6.3's commit
replays the journal's kinds against the World's session (the cwd is its
`Chdir`), and needs OS S6's environment table for `EnvSet`; S6.4's
`--dry-run` runs `main` under `velo_session_create_world` and needs OS S2's
`cwd=`/`env=` before a child process can be faked rather than refused.

### 5.8 What S6.2 built: the overlay, and its honest limits

The overlay (`src/velo/core/world_fs.c`, seam `world_internal.h`) is the
"third kind of base" of 5.4, built one level up: each `velo_file_*` path
entry (file_session.c, file_mutate.c) hands a World's operation to it before
any base is readied, so both backends reach it through the same call. Its
UPPER directory is made on the World's first write, `velo-world-*` under the
system temporary directory (`$TMPDIR`, else `/tmp`; `GetTempPath` on
Windows), and mirrors the absolute path of every file the World wrote. A
table keyed by the absolute, lexically clean path records what the World did
there: a file copied up, a directory made, one made where a lower directory
was removed (it hides the old entries), a whiteout. Reads, `fs.stat`,
`path.exists` and `fs.list_dir` see the merged view; the first write to a
lower file copies it up (its bytes for an append or a read-write open, empty
with its permission bits for a truncating write); a remove unlinks the copy
and leaves a whiteout; a rename moves the copy (or copies the lower file up)
and whites the source out. Every operation holds the World's lock across its
I/O. The journal gains `FileWrite(path, size)`, `FileRemove`, `DirMake`,
`DirRemove`, `Rename(src, dst)`, one per kind and file, named as the program
first named it; `size` is the file's size in the World when the journal is
read; `w.read(path)` reads through the overlay. `discard` and the World's
last reference remove the upper directory; process exit removes any still
alive (`codegen/125_sim_overlay.velo`, `tests/unit/test_world_fs.c` with a
TSan pin; naming R159).

Honest limits, each pinned by `sim_overlay_limits` or stated here:

- **Renaming a directory the lower layer has is refused** (`Refused("fs",
  "rename <dir>")`, IoError 1412), and so is one the World made where it
  removed a lower one, and a lower symbolic link; a directory the World made
  renames, onto an empty one too, as rename(2) does.
- **A device, FIFO or socket is not copied up**: a write to one (`/dev/null`)
  is refused, `Refused("fs", "write <path>")`; reading one passes through.
- **A `File` opened before the World was bound writes the real file**: the
  handle check of 5.4 (each handle records its session) is not built yet.
- **`os.chdir` sees the lower tree**: a directory the World made is not
  there for it (1403), and one it removed still is.
- Paths are keyed LEXICALLY: two names of one file (a symlink, a hard link,
  a `..` after a link; on Windows another case or a drive-relative form) are
  two files to the overlay. A copy-up breaks a hard link and copies a
  symlink's target. No reflinks yet.
- Under `--file-root` there is no overlay (a root's view has no absolute
  text to key by): every write is refused, as S6.1 did. A path whose
  absolute key passes about half of the host's path limit
  (`VELO_FILE_PATH_MAX`, or the host's `PATH_MAX` where smaller: macOS's
  1024) is IoError 1400 in a World, and so is a directory rename that
  would move a key past it, so every upper path fits whole and the host
  can remove it; on Windows a UNC path is 1400 (no drive to mirror). Otherwise each call answers as the real one would: the
  text checks (`""`, a `.` or `..` leaf, a trailing separator), a link's own
  kind for a remove, the lower layer's own error (pinned pairwise in
  `test_world_fs`).
- Seam for S6.3: the TABLE, not the journal's order, is what commit replays
  (the journal keeps each entry's first position, so "write, remove, write"
  reads FileWrite then FileRemove while the file exists);
  commit's identity check needs the lower file's inode, size and mtime at
  copy-up, which S6.3 records (the table has a row per copied-up file).

## 6. L5. An agent's tool loop: a fake provider, tools in a World (T27, T30)

```python
# assistant_test.velo
"""assistant: the tool loop edits files only after approval."""

import agent
import fs
import sim
from ai import fake
from assistant import run_turn, tools           # tools: read_file, write_file, run_tests
from sim import FileWrite, Policy

@test
task a_rejected_edit_changes_nothing() -> None ! AgentError:
    """The model asks to overwrite a file; the user says no."""
    mut p = agent.providers([fake.from_file("fixtures/edit_readme.jsonl")])  # T30
    inner = sim.world(fs=Policy.OVERLAY, proc=Policy.REFUSE, net=Policy.REFUSE)
    with Domain(30s, memory=64MB, session=inner.session):
        reply = run_turn(p, tools(), "fix the typo in README")!
    assert inner.effects() == [FileWrite("README.md", 1204)]                 # the preview
    assert inner.escaped() == []
    # the user declines: no commit; the scope's end discards
    assert fs.read_file("README.md")! == "teh readme\n"
    assert reply.usage.input_tokens > 0
```

`ai.fake` (planned, #1530) is a JSONL transcript and a
request capture: it is a TAPE. The same mechanism serves `httpclient`
(T30): `sim.world(net=Policy.TAPE, tape="fixtures/api.jsonl")` answers each
request from the file in order and fails the test on a request the tape
does not hold; `velo --test --record` writes the tape from one real run.
One format, one recorder, for HTTP and for models.

The agent design gets a property it could not otherwise have: an agent's
tools run in a World by default, the journal IS the confirmation prompt
("the model wants to write README.md (1204 bytes) and run `make test`"),
and approval is `commit()`. The capability set of the World is the
agent's authority, which is what gitea #73 asks for (authority tied to a
scope, attenuated, revocable): a World is a capability set that also
happens to keep a journal.

## 7. L6-L8. Resources, properties, contracts

### L6. Resource bounds are assertions (T14, T15, T16)

```python
# index_test.velo
"""index: building an index of 100k keys stays inside its budget."""

from index import build, lookup

@test[deadline=200ms, memory=8MB]                # T14: virtual ms; arena bytes
task builds_100k_within_budget() -> None:
    """Too slow or too big is a failure with the number that overran."""
    ix = build(range(0, 100000))
    assert lookup(ix, 4242) == 4242

@test
task a_hostile_input_is_cut_off_not_fatal() -> None:
    """T14: the overrun as a value."""
    with Domain(50ms, memory=1MB, isolate=True) as d:
        h = spawn build(range(0, 100000000)) inside d
        r = await h ! TaskFault
    match r:
        case TaskFault(name, text, code, line, spawn_line):
            assert "budget" in text or "deadline" in text   # a deadline code: G4
        case ix:
            assert False, "an index of 100M keys fit in 1 MB"
```

```python
# index.velo (production): the contract sits on the task itself
@facts[parks=0, native=True, rewinds=True, uses=none]   # T16
task lookup(ix: Index, k: int) -> int:
    """A point read: never waits, lowers natively, its loop rewinds."""
    ...
```

- **Time.** Under virtual time a deadline counts only time the code ASKED
  for (sleeps, timeouts), so `deadline=200ms` is exact and never flakes.
  It does not bound CPU. A CPU bound is a benchmark, and the ladder
  deliberately has no bench rung; the dream keeps it that way.
- **Built (S4).** `deadline=` takes a duration literal; without one a
  test has 10 s (8.5), and `deadline=None` none (`0ms` is refused). The runner tells the
  test's own deadline from one inside it by the fault's line: the Domain's
  expiry fails the child at line 0 (DEC-TEST-37), so only the runner's
  Domain can produce it for the test itself.
- **Memory.** `memory=` is the Domain budget (#22): arena bytes, "approximate
  per backend" (`docs/domain-memory-budget-design.md`). The VM and native
  trip at different points (G5), so a tight budget is asserted per backend
  (`memory=8MB` means native; `memory_vm=` when the VM must also hold).
- **Leaks.** No task can outlive its test: the test's `Domain` joins them
  (structured concurrency), so "leaked task" is unrepresentable. After
  each test the runner checks what CAN leak: handles opened inside the
  test's World and still open (`w.open_handles()`), and a deadlock is
  already a runtime error ("every task is waiting and nothing can wake
  one"). T15.
- **`@facts`** turns the compiler's reports into contracts. `parks=0`: the
  task never waits (safe to call from `__str__`, from a transaction);
  `native=True`: the C backend lowers it (a decline is a failing test with
  the `--why-not-native` line); `rewinds=True`: every loop in it gives its
  memory back each pass (the `--why-not-rewind` line otherwise); `fails=`
  and `uses=` pin the error set and the capabilities. Zero run-time cost,
  on a production task, checked by `--test` and by `--emit-c`. The
  repository's own ratchets (`decline_census`, `rewind_census`) are this
  idea at corpus scale; `@facts` gives it to a user at task scale.

### L7. A property (T18, T19)

```python
# codec_test.velo
"""codec: decode inverts encode, for every message."""

from codec import Message, decode, encode       # struct Message: id: int; tags: List[str]; body: str | None

@test[runs=500]
task decode_inverts_encode(m: Message) -> None ! CodecError:   # T18
    """A parameter makes it a property; the checker derives the generator."""
    assert decode(encode(m))! == m

@test[cases=[("", 0), ("a", 1), ("ab", 2)]]
task length_table(s: str, n: int) -> None:      # the same shape, fixed rows
    """A table test is a property with its inputs written down."""
    assert len(encode(Message(0, [], s))) == 9 + n
```

```
codec_test.decode_inverts_encode ... FAIL (run 37 of 500, seed 0x2a)
  shrunk from 214 draws to 3: m = Message(0, [""], None)
  codec_test.velo:9:5: assert decode(encode(m))! == m
    left:  Message(0, [], None)
    right: Message(0, [""], None)
  saved: codec_test.regress (re-run first from now on)
```

A `@test` with parameters is run many times with generated arguments. The
generator is derived from the STATIC type by the front end's
monomorphization, the way `@derive[json]` derives a codec: an `int` draws
from a size-biased range, a struct draws its fields, a sum picks a
variant, `List[T]` a length then elements, `T | None` a coin, a refinement
type (gitea #44) draws until its predicate holds. It is ordinary velo over
`random.Random`, so both backends generate the SAME inputs from one seed.
Shrinking is by TAPE (T19, Hypothesis's design): every draw reads a
`List[int]`; to shrink, the runner shortens and lowers the tape and re-runs
the generator, so a shrunk value is always one the generator can produce,
no per-type shrinker is written, and refinements stay satisfied. The same
entry is a fuzz target (`--fuzz name --for 60s`, coverage-guided on the
VM's counters, G12); `tools/fuzz/gen.velo` already proves a typed generator in
velo works, for programs.

### L8. Golden files, doctests, both backends, mutation (T20-T25, T29)

```python
@test
task the_lane_table_renders() -> None ! IoError:
    """The page, against a checked-in golden file."""
    testing.golden("lane_table.html", html.render(lane_table(_fixture())))!   # T20

task _fold(w: str) -> str:
    """Lowercase, edge punctuation stripped.

    >>> _fold("Don't!")                          # T21: a docstring example runs
    "don't"
    """
```

```
$ velo --test apps-velo --both --json            # T22, T23
{"test":"loopboard_lanes.the_lane_table_renders","vm":"ok","native":"ok","ms":2}
{"test":"wordfreq.fold_strips_edges_only","vm":"fail","native":"fail","at":"wordfreq.velo:14:5","left":"\"don't!\"","right":"\"don't\""}
{"summary":{"tests":212,"failed":1,"diverged":0,"declined":3,"seed":0}}
$ velo --test apps-velo --changed                # T29: only tests that reach the diff
$ velo --test wordfreq.velo --mutate             # T24
wordfreq.velo:9:19  `<` -> `<=`  in top: SURVIVED (4 tests reach it, none failed)
14 mutants, 13 killed, 1 survived
```

- **Golden files** (T20): `testing.golden(name, text)` compares against
  `<module>_test.golden/<name>`; `--update` rewrites it. In a World the
  rewrite is one more journaled effect, and `--update` is the runner
  committing exactly the `FileWrite`s under a `.golden` directory.
- **Doctests** (T21): docstrings are mandatory and `"""` only, so `>>>`
  lines are found by the parser, compiled as `@test`s of the module, and
  see its privates.
- **Both backends** (T23): the runner is itself a velo `main` the driver
  synthesizes (spawn each test in an isolating `Domain`, read its
  `TaskFault`), so it lowers through the same C backend as any program.
  `--native` builds and runs it; `--both` runs both and reports a
  `diverged` test (verdict or captured output differs) as loudly as a
  failure. That is `tools/parity.sh` as a user feature. A test the C
  backend declines is `declined`, with its `--why-not-native` line.
- **Mutation** (T24): `tools/teeth_run.sh` asks "does this test fail
  without the fix" by hand. `--mutate` asks it of every test: the front
  end applies one typed mutation at a time (a comparison's boundary, a
  swapped arm, a dropped statement, a changed constant), discards mutants
  the checker refuses, runs ONLY the tests whose static call graph reaches
  the mutated task (`--callers`), on the VM (no C compile per mutant; G12),
  and lists the survivors.
- **`--changed`** (T29): the same reachability, from `git diff` to tests.
- **Coverage** (T25): `--coverage` counts lines and branches on the VM
  from the bytecode's line table and writes lcov. VM only: G12.

## 8. The design questions, answered

### 8.1 Why not `@cfg(test)`?

Rust's `#[cfg(test)]` is conditional compilation, and velo has none: `@if`
folds types and constant ints, on purpose. The dream does not add it. Two
narrower rules do the job: the loader drops `@test` tasks, and a `_test`
module is outside every import graph. What is lost is test-only helpers
and imports INSIDE a production module, and that loss is the point: they
go in the sibling.

### 8.2 Why spies-as-data and not an expectation DSL?

Strict mocks (`expect` first, verify at the end) couple a test to the call
sequence and fail far from the cause. With static types the record is
already exact (`List[Tuple[str, str]]`), so the test asserts on it with
the language's own `==`, and the rich `assert` prints the difference.
Mox's best idea, that a mock is only allowed for a declared behaviour, is
simply true here: `Mock[P]` exists only for a `protocol`.

### 8.3 Why not general effect handlers, or replacing a free task?

Three ways to swap an AMBIENT dependency were weighed:

- **Replace a free task for the test program** (`@replace[datetime.now]`):
  static, but per program, not per test; and the replacement needs mutable
  test state that tasks do not share. Rejected.
- **Context parameters** (`task f() using Clock`; Scala `given`, Koka's
  evidence passing): static and unboxed, an extra hidden argument. A real
  option for USER-defined ambient dependencies, and deferred: an explicit
  protocol parameter says the same today, and the cost is a new axis in
  every signature.
- **The session** (chosen): the OS capabilities are a fixed, small set the
  runtime already routes per task (stdio slots today, cwd and environment
  with sessions). A World swaps them all at one scope boundary with no
  change to any signature.

So: what the program owns is a protocol and a parameter; what the world
owns is the session. User-defined algebraic effects are not in the dream.
In velo a resumable handler is spelled a task on the other end of a
`Chan`, and a test spawns a different one.

### 8.4 Why virtual time engine-wide?

Timers live in one min-heap per scheduler keyed on one clock, so two
Worlds with different jumping clocks on one scheduler would need a heap
per World. v1: virtual time is a property of the ENGINE RUN (`--test`
sets it; `--virtual-time` for a program). A World's `clock=` may then be
`Policy.REAL` or a fixed offset, never an independent jumping clock (G7c).
The jump rule is the idle arm that exists: a single-core engine with
nothing ready already sleeps until the next timer deadline
(`docs/timer-subsystem.md`); virtual time sets the clock to that deadline
instead of sleeping. Real I/O readiness (a socket to a real peer) has no
virtual time, so a test with `net` passed through runs on the real clock,
and the runner says so. The wall clock starts at a fixed, documented
instant (settable), so `now().isoformat()` is stable in golden files.

### 8.5 What does `--test` isolate by default?

Each test runs as a child of an isolating `Domain` with a deadline (10 s
virtual), a memory budget, its own World (overlay over the test file's
directory, `net` and `proc` refused, entropy seeded), and its streams
captured. So tests cannot see each other's files, cannot collide on a
port, cannot leave a temp directory behind, and can run in parallel
across cores. A test that truly needs the world says so,
`@test[real=[net]]`, and the report counts those.

### 8.6 What velo gets free that others bolted on

| Elsewhere | Bolted on as | Velo already has |
|---|---|---|
| Go `testing/synctest` (1.25): fake time for goroutines in a bubble, "durably blocked" detection | A runtime feature added in 2025 | A cooperative scheduler that knows when every task is parked (the deadlock detector), and one timer heap |
| Rust `loom`: permutes interleavings by replacing `std::sync` | A shim library; programs are rewritten onto it; every atomic is a choice | Interleaving points are the park sites the compiler lists; nothing is rewritten |
| FoundationDB/TigerBeetle simulation | The whole code base written against a simulator from day one | The runtime IS the seam: scheduler, timers, I/O registry in one place |
| pytest `tmp_path`, `monkeypatch`, `responses`, `freezegun` | One plugin per effect, each patching at run time | One World; nothing is patched |
| Mockito, `unittest.mock`, gomock, mockall | Reflection, code generators or proc macros | The checker knows every slot's type |
| Hypothesis, proptest | Generators written or derived by macro | Types are static and total; monomorphization derives the generator |
| Mull, mutmut, cargo-mutants | Rebuild per mutant, run everything | The checker filters mutants; the call graph picks tests; the VM runs without a C compile |
| Differential testing of two implementations | Rarely available at all | Two backends under one checker, and a parity culture |
| Jepsen | Real clusters, real partitions, a checker | T28 gives partitions in one process; the linearizability checker stays out of scope |

What velo does NOT get free: anything through `@extern`; multi-core data
races inside the runtime itself (TSan's job, not a simulation's); real
kernel behaviour (a World's overlay is not a file system and will not
reproduce `ENOSPC` timing or `fsync` loss unless injected).

### 8.7 The AI-agent angle

An agent writing velo needs four things from tests, all cheap in tokens:
`--json` (one object per test, a summary line last), failures first and
only the differing values, `--only <glob>` and `--changed`, and a replay
line it can paste. `velo --test --explain <test>` prints the `--slice` of
the task that failed. Seeds make "it failed once" a fact an agent can act
on.

## 9. The comparison, scored

### (a) Exists today

| Tag | What | The real spelling |
|---|---|---|
| T3, half | `assert cond, msg`, a fault | `parser_stmt.c:2466`; no operand values |
| T22, half | A test's fault contained and read as a value | `with Domain(isolate=True) as d:` + `r = await h ! TaskFault` (probed, parity) |
| T2, half | Module privacy | `_name`; `loader.c:1051` (probed) |
| T4, by hand | A recording fake behind a protocol | a struct with a `calls` field (probed, parity) |
| T6, by hand | `Recorder[A, R]`, typed call tuples compared with `==` | generic struct, field-typed inference (probed, parity) |
| T14, half | A memory overrun as a value | `Domain(memory=1MB, isolate=True)` + `TaskFault` (probed, parity) |
| T12, base | A reproducible single-core order, equal on both backends | `docs/lang/execution-order.md` classes G, D |
| T15, half | No task outlives its scope; a deadlock is reported | structured concurrency; the runtime's deadlock error |
| T16, source | `parks`, `fails`, `rewinds`, `native` per task | `velo --facts`, `--json` |
| T18, base | A seedable generator identical on both backends; a typed generator written in velo | `random.velo`; `tools/fuzz/gen.velo` |
| T22, half | Per-task stdout and stderr capture | `docs/task-stdio-design.md` |
| T23, tool | VM against native on one program | `tools/parity.sh` (a repo tool, not a user feature) |
| T24, tool | Does the test fail without the fix | `tools/teeth_run.sh` (by hand) |
| T29, source | Every caller of a declaration | `velo --callers` |
| T7, part | Confinement beneath a directory | `--file-root` (process-wide) |

### (b) Planned

| Tag | What | Where |
|---|---|---|
| T7 | `os.Session`, `Domain(session=)`, per-task binding and inheritance, the cwd and environment in it | `docs/os-api-design.md` 7.1: OS S6a (the session, cwd), OS S6 (the environment calls); DEC-OS-32..39 open |
| T7 | A session's own narrower root; opens, stat, readdir on the base | DEC-OS-38; `docs/file-api-design.md` 7.8, OS S6a and OS S6 |
| T5 | Fallible protocol slots | the language issue DEC-AGENT-3 (a) files |
| T30 | `ai.fake`: a JSONL transcript with request capture; the `Provider` protocol | the agents design (#1530) |
| T4 `on.` | A `parks` function value natively | FX3 (DEC-FX-8) |
| L4 | `fs.write_file`, `read_file`; temp dirs | `docs/file-api-design.md` F5, F6 |
| #73 | Capabilities tied to scopes | gitea #73 (vision); a World is its first concrete set |

### (c) New: each a user decision (all since ruled (a), section 12.1)

| Tag | Proposal (recommendation) | Cost, and what it is vetted against | DEC |
|---|---|---|---|
| T1 | `@test` on a task (yes) | A `g_attrs` row, task position; R5 lowercase; no keyword, so `test` stays a free name | 1 |
| T2 | Inline tests use the module's own imports; `x_test.velo` may import `x`'s `_` names (yes, both) | One loader rule beside `velo_ast_visible_from`; R9: `x_test` is not a single word, a named exception | 2 |
| T1 | Tests parsed always, checked and lowered only under `--test` (yes) | The loader drop; a gate proving no test in emitted C | 3 |
| T22 | `velo --test [path...]` and its option family (yes) | The CLI is flags (`--new`, `--shell`); a row in `cli_options.spec` | 4 |
| T3 | `assert` renders both operands of a failed comparison (yes); no soft `check` | The parser rewrite grows a `str()` of each side on the FAILING path only | 5 |
| T4, T6 | `Mock[P]` synthesized by the checker, after `testing.Recorder` (yes) | A minted struct per protocol (G6); R2 CapWords; `calls`, `returns`, `on`, `order` | 6 |
| T5 | Fallible protocol slots BEFORE `Mock[P]` (yes) | A checker and both-backend change (G1); without it every mock scripts a sum | 7 |
| T7 | Ambient effects through the session; no replaced tasks, no context parameters in v1 (yes) | Section 8.3 | 8 |
| T7-T10, T26, T27 | The World (and an agent's tool call previewed in one, then committed): overlay, journal, discard by default, commit by validated replay, `--dry-run` (yes) | The largest item: OS S6a first, then an overlay base, a journal, policies | 9 |
| T10 | Interactive effects are REFUSED unless faked, taped or passed through; an outbox only for one-way sends (yes) | A new `IoError` code; a session check at `connect`/`listen`/spawn | 10 |
| T10 | `@extern` in a World is refused unless declared `@extern[contained]` (yes) | The one hole in totality; a `uses: extern` verdict | 11 |
| T7 | Every test in its own World by default; `@test[real=[...]]` opts out (yes) | Needs DEC 9 and OS S6a; until then tests share the process cwd | 12 |
| T11 | Virtual time as an engine mode, jumping when all tasks wait on timers (yes) | A seam in `velo_clock_now_ns` and the idle arm; reverses DEC-D0-TIME (c)'s rejection on the ground it named | 13 |
| T12, T19 | Seeded schedule exploration at one core, shrunk and replayable (yes, after T11) | A dispatch-choice hook in the scheduler (G7b); validation of the one-core hypothesis | 14 |
| T17 | A capability column on `@native` rows and `uses:` in `--facts` (yes) | Every row classified, a gate; designated initializer, so no positional row moves | 15 |
| T16 | `@facts[...]` contracts on tasks (yes) | A `g_attrs` row; checked where the facts are decided (`--test`, `--emit-c`), not by a plain run | 16 |
| T18, T19 | A parameterised `@test` is a property; derived generators; tape shrinking; `cases=` (yes) | A derive over every type kind; `.regress` files | 17 |
| T23 | `--test` runs the VM; `--native` and `--both` opt in (yes) | The synthesized runner must lower natively; `declined` is a reported state | 18 |
| T13 | Typed fault injection: `w.fail(cap, code)` and seeded `w.chaos(rate)`, only errors the callee declares (yes, with exploration) | The World's seams already see every call | 19 |
| T20, T21, T30 | Golden files with `--update`, tapes with `--record` (yes, v2); doctests (yes, v3) | `testing.golden`; one JSONL format shared with `ai.fake` | 20 |
| T24, T25, T29 | `--changed` (yes, v2); `--mutate` and VM `--coverage` (yes, v3) | Reuses `--callers`; native coverage stays G12 | 21 |
| T28 | An in-world network: a World's port table pairs an in-world `connect` with an in-world `listen` over a socket pair (later; no DEC yet) | Real descriptors, so the poller is untouched; partitions need a relay task | – |
| T15 | `w.open_handles()` and the runner's leak check (yes, inside DEC 9) | A counter per session | 9 |

## 10. GAPs: what would box or not lower, and what to close first

| GAP | What | Closes with |
|---|---|---|
| G1 | A protocol slot cannot be fallible (parse error). Every mock of a fallible dependency would script a sum and every caller would `match` twice | DEC-TEST-7, before S2. CLOSED (S2, #1533) |
| G2 | A `parks` function value is VM-only (FX3). `Mock[P].on.<slot>` with a parking stub would not lower | Restrict `on.` to non-parking values until FX3; the script list never parks |
| G3 | `await h ! TaskFault` lowers natively only as a binding's whole right side | Not a blocker: the synthesized runner uses that form |
| G4 | A deadline overrun is not a value: `await h ! TaskFault` of a deadline-cancelled child raises "awaited task failed" in the awaiter (probed) | S4: a `TaskFault` with a deadline code (or `d.expired`), both backends. CLOSED (S4, `VELO_ERROR_DEADLINE`, DEC-TEST-37 (a)) |
| G5 | The memory budget is approximate per backend; one number cannot be tight on both | `memory=` (native) and `memory_vm=`; documented |
| G6 | No decorator may sit above a `protocol`, macros cannot mint structs, `ast` has no `ProtocolDecl`. `@derive[mock]` cannot be written as a macro | `Mock[P]` is checker synthesis (DEC-TEST-6 (a)). CLOSED (S2, typecheck_mock.c) |
| G7 | The runtime has no clock seam (a), no dispatch-choice hook (b), a per-scheduler timer heap that admits one jumping clock (c), and no network seam (d) | S5 (a), S8 (b), engine-wide virtual time (c), refusal at `connect`/`listen` first and T28 later (d). (a) and (c) CLOSED (S5; (c) as one core, DEC-TEST-38) |
| G8 | Sessions are unbuilt; file opens, stat and readdir are not on the base seam | OS S6a (and OS S6 for the environment), before this doc's S6 |
| G9 | `Recorder[A, R](...)` as an explicit generic constructor is "unbound name" | Inference from the annotation works; fix or document |
| G10 | `@if` cannot test a build flag | Not needed: the loader rule replaces it (8.1) |
| G11 | File I/O offload helper threads: completion order is unordered even at one core (inferred; `execution-order.md` does not classify it) | In a World under exploration, file jobs complete at seeded choice points |
| G12 | Coverage, coverage-guided fuzzing and mutation run on the VM | Tool limitations, not language shapes: sound only because parity holds the backends together; native coverage (via `#line` and the C compiler's own tooling) is unproven |
| G13 | A closure captures a `mut` int by value, so a closure cannot be a spy | By design; `Recorder` and `Mock` are structs |
| G14 | `T ! E` is not a type a container can hold (`List[int ! Down]`: "expected ']' but got BANG") | A sum variant must be a struct, so the sum `T \| E` does not exist for an int `T`: DEC-TEST-30 (a) makes `T ! E` a value type. CLOSED (S2) for a List element, a Dict value, a field, a parameter and a local; a fallible function type is still a parse error |

No dream shape needs a boxed value. `Mock[P]` is a struct per protocol;
its members are monomorphic lists; the journal is a sum; a generator is a
task per type. Each (c) row above ships only with a codegen-parity case
per shape and an ASan parity run, as any new construct does.

## 11. The recommended v1 surface, and the slice plan

| Slice | What | Needs | Size |
|---|---|---|---|
| **S1** | `@test`; the loader drop; `x_test` may import `x`'s privates; `velo --test [path...]` with `--only`, `--list`, `--json`, `--native`, `--both`; each test a child of an isolating `Domain`, in the process cwd; the rich `assert`; the no-test-in-emitted-C gate. Then: `loopboard`'s `*_checks` become `@test`s | Nothing | M |
| **S2** | Fallible protocol slots (G1); `testing.Recorder[A, R]`; `Mock[P]` | DEC 6, 7 | L |
| **S3** | The capability column, `uses:` in `--facts`; `@facts[...]` | DEC 15, 16 | M |
| **S4** | The deadline outcome as a value (G4); `@test[deadline=, memory=]` (G4, `deadline=` and `memory=` BUILT) | S1 | S |
| **S5** | Virtual time: the clock seam, the idle-arm jump, the fixed wall-clock start | DEC 13 | M |
| **S6** | The World. S6.1 a World over a session: environment, cwd, `net`/`proc`/`@extern` refused, `Refused` in the journal (cwd after OS S6a, the environment after OS S6). S6.2 the file overlay and whiteouts on the base seam, the file effects, `w.effects()`, discard. S6.3 `commit()` with validation, the outbox. S6.4 `w.on_run`, `--dry-run`. Then tests default to a World (DEC 12) | OS S6a, OS S6; DEC 9-12 | XL |
| **S7** | Properties: derived generators, `runs=`, `cases=`, tape shrinking, `.regress` | S1; DEC 17 | L |
| **S8** | Exploration: the dispatch-choice hook, seeded and PCT schedules, choice shrinking, `--seed`; typed injection | S5, S6.1; DEC 14, 19 | L |
| **S9** | Tapes and `--record`; golden files and `--update`; `--changed`; doctests; `--mutate`; VM `--coverage`; the in-world network | S1, S6 | each S-M |

S1 alone answers #13's first half and deletes the `*_checks` pattern. S1
and S2 answer #13 as filed. S3 to S5 are independent of each other and of
the OS lane. S6 is the user's simulate dream and is the only slice that
waits on sessions. "OS S6a" and "OS S6" are always the OS lane's slices
(`docs/os-api-design.md` 7.4); a bare S-number is this doc's.

## 12. Decisions for the user

### 12.1 Rulings (user, 2026-11-28)

DEC-TEST-1..21 ruled as recommended, all (a). So, in particular: a test
is a `@test` task, inline or in a sibling `x_test.velo` that may import
`x`'s private names, parsed always and checked only under `velo --test`
(DEC-TEST-1..4); there is one `assert`, which prints both operands
(DEC-TEST-5); `testing.Recorder` ships first and `Mock[P]` is synthesized
by the checker, after protocol slots become fallible (DEC-TEST-6, -7);
ambient effects go through the session and nothing else (DEC-TEST-8); the
World is built WITH commit and `--dry-run`, refuses what it cannot undo
unless granted, refuses `@extern` unless declared contained, and is every
test's default (DEC-TEST-9..12); virtual time is an engine mode, which
reverses DEC-D0-TIME (c)'s rejection on the ground that option named
(DEC-TEST-13); exploration is seeded and PCT at one core (DEC-TEST-14);
the capability class and `uses:` are static, and `@facts` is a decorator
on any task (DEC-TEST-15, -16); a parameterised `@test` is a property
(DEC-TEST-17); `--test` runs the VM, `--native` and `--both` opt in
(DEC-TEST-18); injection is typed (DEC-TEST-19); golden files and tapes
come in v2, doctests, `--mutate` and VM `--coverage` in v3, `--changed`
in v2 (DEC-TEST-20, -21). The slice plan of section 11 stands as written:
no ruling removed or reordered a slice.

DEC-TEST-26..28, put while S1 was built, ruled (a) 2026-11-28: the
runner points each test's stdout at stderr, so stdout carries only the
report and `--json` is pure JSON lines (DEC-TEST-26); `x.velo` runs its
own tests and `x_test.velo`'s, a directory every `.velo` directly in it,
no path the current directory, and every selected module loads and checks
as ONE program, the exit status 1 when a test fails, diverges or the
program does not compile (DEC-TEST-27); a failure is reported from its
`TaskFault` value, its text cut at 100 bytes and `at` the test's module
file with the fault's line, and a full-text channel is a follow-up issue
(DEC-TEST-28).

DEC-TEST-30..32, put while S2 was built, ruled 2026-11-28: `T ! E` becomes
a first-class value type (a List element, a field, a function return), so a
mock's `returns.price` is a `List[int ! Down]`, one more S2 slice, since a
sum variant must be a struct and `List[int ! Down]` did not parse
(DEC-TEST-30 (a)); `Mock` is imported, `from testing import Mock,
Recorder`, the checker synthesizing behind the imported marker, so no
production module reserves the name (DEC-TEST-31 (a)); `on.<slot>` is left
out of S2 until an optional function type is spellable, so `Mock[P]` has
`calls`, `returns` and `order` (DEC-TEST-32 (b)). The order: G1, the value
type, Recorder, Mock[P]. DEC-TEST-33, put while Mock[P] was built, ruled
the same day: a protocol with a `self` slot is refused, naming the slot,
since a read-only receiver cannot record its calls and a copied one would
lose the record (DEC-TEST-33 (a)).

DEC-TEST-22..25 ruled the same day, all (a): a World binds through `with
Domain(session=w.session)`, DEC-OS-34's session binding, with no new
`Domain` keyword (spawns inherit it and the scope's join completes its
journal); `commit()` validates the identity (inode, size, mtime) of every
lower file the World read or copied up, and one conflict refuses the whole
commit; the journal has one entry per file and kind, writes coalesced,
content through `w.read(path)`; the World's operations are METHODS on its
value (`w.effects()`, `w.commit()`, `w.fail(...)`), a named R11 exception.

DEC-TEST-34, put while S3 was built, ruled (a) 2026-11-29, as built: a
task's own streams (`print`, `stdin()`, `input`) carry no capability class;
a File operation is `fs` and a Socket operation `net` whatever the handle
(so a subprocess's pipes, which are Sockets, read as `net`); the session cwd
(`os.chdir`, `os.getcwd`, `path.*`) is `fs`; `exit` and `signals` are
`proc`; `logging.record` is `fs` and `clock`; `datetime.tz_*` is `fs` (the
zone database); `sys.has_library` is `fs`.

DEC-TEST-35, put the same day, ruled (a) 2026-11-29, as built: in
`@facts[...]`, `parks=N` is the EXACT park count (the `--facts` row);
`uses=[...]` is an UPPER bound, and a walk that cannot follow a callee fails
it; `native=False` and `rewinds=False` are accepted as negative contracts; a
C-backend compile checks the MAIN module's contracts only (an imported
module's are checked when it is compiled itself); `fails=` built on
DEC-TEST-44 (a), ruled 2026-12-01.

DEC-TEST-37, put while S4 was built, ruled (a) 2026-11-30, as built: a child the
Domain's deadline cancels fails its future with `VELO_ERROR_DEADLINE` (6)
and the text `the Domain's deadline expired`, line 0, its own name and spawn
line, so `await h ! TaskFault` reads it and a plain `await` prints that line
before raising. The deadline's cancel (`velo_nursery_expire`, both
backends' one expiry function) stores the code on each child's completion
record before the TERMINATE it sends; the child reads it at its settle
(`velo_task_cancel_code`). A child cancelled any other way (`d.cancel()`, a
sibling's fault, its owner's cancel) and a sync call the deadline cuts keep
the broken future: the view raises, the call faults with `awaited task
failed`. That call's fault takes the deadline's code 6 at the call's line, as
an explicit await of a cut child does, so a view above the caller reads it
(#1639: with the broken future's code a test's cut call ended the whole
`--test` run). Options put: (b) `d.expired`, a bool on the Domain, the child's
future still broken; (c) as (a) without the plain await's child line.

DEC-TEST-38..40, put while S5 was built, ruled (a) 2026-11-30, as built:
under virtual time a multi-core run executes on one core, a given `--cores
N` (or `VELO_CORES`) said so on stderr, as `--debug` does; the TSan story is
the one exploration has (DEC-TEST-38). Both clocks start equal at
2000-01-01T00:00:00Z and cannot be set in S5 (DEC-TEST-39). A wait on a
real descriptor takes real time and advances the virtual clock by it, capped
at the next timer deadline; offload and `@extern` jobs in flight hold the
clock still (DEC-TEST-40).

### 12.2 The decisions as put (DEC-TEST-1..21)

Moved, whole, to `docs/testing-dream-decisions.md` (same section number).

### 12.3 The four choices inside the World, as put (DEC-TEST-22..25)

Moved, whole, to `docs/testing-dream-decisions.md` (same section number).

### 12.4 Put while S4's `@test` keys and S3's leftover were built, ruled (a) 2026-12-01 (DEC-TEST-41..44)

Moved, whole, to `docs/testing-dream-decisions.md` (same section number).

## 13. Naming candidates

Each is a candidate for `docs/lang/naming.md` (next free row R145). The
rulings fix the shapes (a decorator, a sibling module, methods on the
World); the spellings below still get their naming rows before they ship.

| Name | What | Rule it is vetted against |
|---|---|---|
| `@test`, `@facts` | Decorators on a task | R5: lowercase; `g_attrs` is the gate. Arguments `explore=`, `runs=`, `cases=`, `deadline=`, `memory=`, `real=` are R6 short lowercase words; `deadline=` and `memory=` repeat `Domain`'s |
| `x_test` | The sibling module of `x` | R9 says single lowercase words; this is the one suffix exception, and the module is never imported |
| `--test`, `--only`, `--list`, `--seed`, `--native`, `--both`, `--changed`, `--update`, `--record`, `--mutate`, `--coverage`, `--dry-run`, `--virtual-time` | Options | `cli_options.spec` spells options as lowercase words with dashes; `--json` and `--check` exist and keep their meaning |
| `testing` | The stdlib module: `Recorder`, `golden` | R9. `test` would shadow a common local name |
| `Mock[P]`, `Recorder[A, R]` | Types | R2 CapWords. Members `calls`, `returns`, `on`, `order`: plain nouns; `returns` is a noun here ("the returns") |
| `sim` | The stdlib module of the World | R9; short as `fs`, `os`. `world` and `dry` were weighed: `sim` names the mode the user asked for |
| `sim.World`, `sim.world(...)`, `sim.current()` | The type, its maker, the bound one | R2; R3 with the precedent `os.new_session` / `os.current_session`: so `sim.new_world` and `sim.current_world` are the spelled-out forms and may be preferred |
| `sim.Policy` (`OVERLAY`, `REFUSE`, `RECORD`, `TAPE`, `OUTBOX`, `PASS`, `REAL`), `sim.Cap` (`FS_WRITE`, `NET`, `PROC`, ...); `sim.exit(n)` | Policies and capabilities | Enums, so R4 allows the upper-case members (a module constant would be snake_case, R3); `tape=` is an R6 kwarg; makers are R3 |
| `w.effects()`, `w.escaped()`, `w.commit()`, `w.clear()`, `w.read(p)`, `w.fail(cap, code)`, `w.chaos(rate)`, `w.on_run(args, answer)`, `w.open_handles()` | Methods | A named R11 EXCEPTION, ruled (DEC-TEST-25 (a)): R11 keeps I/O and concurrency as free functions (`os.chdir`), and methods for container and str operations. The case for methods: a World is a value the test holds and these read or change THAT value, as `xs.append` does; none is I/O on a stream. The R11 spelling is `sim.commit(w)`, `sim.effects(w)`. Verbs for actions, plural nouns for lists |
| `Effect` and `FileWrite`, `FileRemove`, `DirMake`, `DirRemove`, `Rename`, `Chdir`, `EnvSet`, `EnvUnset`, `Spawn`, `Connect`, `Listen`, `Send`, `HttpRequest`, `Refused` | The journal's sum | R2. `Spawn` reads as the keyword `spawn`; `ProcessStart` is the alternative |
| `CommitError(applied, failed, why)` | An `error struct` | R2, the `...Error` suffix of `IoError` |
| `SIMULATED` | An `IoError` code and `ErrorKind` member: "refused by the World" | Beside 1402 `SANDBOX` in `docs/file-api-design.md` 4.5 |
| `uses:` | A `--facts` row | Beside `parks`, `fails`, `mutates`: a verb in the third person |

## 14. What the dream deliberately does NOT contain

- **No conditional compilation** (`@cfg`, `@if(@testing)`): 8.1.
- **No dynamic mocks, no monkey-patching, no `any`**: a mock is a struct.
- **No user-defined effects or handlers, no context parameters**: 8.3.
- **No fixtures by injection** (pytest's argument-name magic): a helper
  task and a `defer` say it; a World removes most cleanup.
- **No soft assertions, no matcher library**: `==` on typed data and one
  good failure message.
- **No bench rung**: a time bound in a test is virtual time, never CPU.
- **No linearizability checker, no multi-process simulation**: Jepsen and
  Antithesis remain their own tools.
- **No in-memory file system**: the overlay over a real directory is the
  file fake, and it has real semantics.

## 15. Bottom line

#13 as filed is two small things: a `@test` the loader drops, with a
sibling module that may see privates (S1), and a `Mock[P]` the checker can
write because protocols are static (S2, after fallible slots). Both fit
the language as it is, box nothing, and delete a pattern the apps already
suffer from.

The larger result is that velo's existing shape makes three hard things
cheap. The runtime owns scheduling and time, so virtual time and
reproducible, explorable schedules are a seam and a seed, not a rewrite.
The compiler already proves facts about tasks, so effect and performance
contracts are an attribute. And every way out of the language is a native row, a
builtin or an `@extern`, a closed set reached through a session, so the user's dream (run the
real code, let the effects go nowhere, look at them, then throw them away
or keep them) is a session with an overlay and a journal: one mechanism
that is the test double for the whole world, the dry run of any program,
and the confirmation step of an agent. It is honest about its edge: a
packet sent, a process run and C called are refused, faked, taped or
marked escaped, never silently undone.
