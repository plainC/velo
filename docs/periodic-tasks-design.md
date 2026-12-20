<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Periodic tasks and timeout waits (design round, gitea #24)

## Current state (2026-12-10): REVISED to the rulings; PT-S1, S1b, S2, S2b, S3a, S3b, S4, S5, S6 landed

**Ruled (user, 2026-12-04/05).** PT-1/PT-2 (a): `recv`/`ask` take
`timeout=` and return `T ! TimeoutError`. PT-3: BOTH fixed rate and fixed
delay (`rate=`). PT-4: BOTH policies, per ticker (`missed=`: collapse,
counted, or a catch-up burst). PT-5: restart is `supervise` around the
loop now, a callback `periodic.run(..., restart=)` after FX3 (its spelling
open: DEC-SUP-11). PT-6R: periodic work is a LIBRARY ITERATOR,
`for tick in periodic.every(10s)`. PT-10 (c): a PARKING ITERATOR PROTOCOL,
`def __next__(mut self) -> T` that may park, desugared by the checker into a
`while` (section 4.4). PT-11 (a): `-> T` never ends, `-> T | None` ends on
None. PT-7 (a) now, AMENDED by gitea #1993: cron and its variants are
PLANNED later as `Schedule` values (section 5). PT-13 (a): instants are
epoch microseconds with a `Clock` tag. PT-8, PT-9 (a).
PT-12 (a): the first tick fires at once. DEC-TIMEOUT-1 (a): every
`timeout=` reads 0 as a poll, `None` as no deadline, an absent keyword as
the family default (none for `recv`).
PT-18 (a) a named iterable is advanced in place; PT-19 (a) `next_daily`
over a resolved `Zone`; PT-20 (a) `rate=True` and `missed=COLLAPSE` by
default.
**Open:** DEC-SUP-11 (the callback's restart); PT-14..17 for the cron
slice (section 5.5).
**Landed:** PT-S1 `recv(ch, timeout=d)` (section 3, R204), both backends,
every block context; a request channel's and a channel of channels' timed
recv are refused for now. Residue: a timed recv's by-reference binding takes
the region pool, never a per-binding slot (a loop's pool rewind reclaims it;
measured flat over 300k messages); PT-S2's `ask` inherits it. PT-S1b:
`timeout=None` or an `int | None` holding None waits with no deadline.
PT-S2: `ask(ch, v, timeout=d) -> Resp ! TimeoutError` on both backends (a
full channel's wait counts; a timed-out posted call is abandoned). The http
proxy's `504` is PT-S2b: `mount(..., ask_timeout=30s)` (DEC-PT-26 (b),
R224), `None` for no bound, 0 or negative faults; a `--profile` table row.
PT-S3a: `def __next__(mut self)`, `-> T` or `-> T | None` (R205), the section 4.4
desugar in check_block (desugar_next_for, typecheck_stmt_loop.c) after the
loop is checked as a `for`, so its diagnostics are the for's own; the
generator, defer and immutable-name refusals come from the desugared call.
PT-S3b: `periodic.every` / `Ticker` / `Tick` / `Missed` (R226; DEC-PT-22..24
(a): `n` the target index from 0, a period <= 0 faults (and one over 2^42 ms;
longer than time.sleep's bound sleeps in pieces); `tui.ticker` sleeps a period
then runs COLLAPSE with its own count, gapless and burst-free as before).
PT-S4: `datetime.next_daily` (pure, fold=0, faults outside 0..23:0..59 and
years 1..9999), `wait_until` (re-reads the clock every minute) and
`zone_named` (R229, DEC-PT-25 (a)).
PT-S5: `periodic.Schedule`, `Clock`, `Every`, `Daily`, `ticker(s, zone=,
rate=, missed=) -> ScheduleTicker` (R232, DEC-PT-27/28 (a): all in
`periodic`, the first tick at `next_after(now)`); `every` keeps `Ticker`.
PT-S6: `select: case v = recv(ch):` (DEC-PT-30 (a)), both backends, every
block context: one recv arm per select, none beside `readable` (#2073); a
request channel and a channel of channels refused; the park is the core's
`velo_future_await_receive` (future OR message OR deadline).
**Next:** SUP-S6 (#2076): supervise's watcher waits on its stop channel
with a recv arm (section 9).

### The design round (2026-12-03), condensed

Gitea #24 asks for waits with a timeout as VALUES and periodic work without
drift; its dogfood user is #1349 (ECB rates at startup and daily). Census
section 1, probes section 2, decisions sections 3 to 7, #1349 before and
after section 8, slices section 9, working names section 10.
- I/O timeouts were done (`sock_read`/`accept`/`connect`/TLS/`subprocess`);
  a CHANNEL wait had none (probe P4: a child per wait, and a value can be
  lost when the timeout arm cancels it). PT-S1 closes `recv`'s half.
- Virtual time (timer-subsystem.md) is the fake clock on both backends.
- A callback runner does not lower natively before FX3 (#984), and a lambda
  crossing a spawn cannot capture a `Chan` (P3); a struct with a parking
  method lowers today (P2).
- Drift: 10 000 ticks of 1 ms, `time.sleep(P)` 0.23 s to 2.05 s late, absolute
  targets 0.04 ms to 2.2 ms (P1).
- The daily wall-clock case needs a pure `next_daily` over
  `datetime.in_zone` to get DST right (P5).

**Next slice reads:** sections 3 and 9, then the DEC-PT list (section 11).

---

## 1. What exists

### 1.1 The language surface

| Wait | Timeout today | Result on timeout | Both backends |
|---|---|---|---|
| `time.sleep(<dur>)` | is one | n/a | yes |
| `select: ... timeout <dur>:` | the arm | the arm runs | yes (G11, lang/execution-order.md) |
| `with Domain(<dur>)` | bounds the CHILDREN, not the owner's own parks | the children are cancelled; a child's `recv`/`send` FAILS (a fault) | yes |
| `sock_read`/`sock_write`/`accept`/`connect`, `read_tls`/`write_tls`/`handshake_tls` | `timeout=` (R52, R58, R60, R62; `connect`'s: the #922 note in lang/naming.md) | `IoError` with a timeout code (`VELO_ERROR_SOCKET_READ_TIMEOUT`, ...); `TlsError` with `detail="operation timed out"` plus `tls.last_error_is_timeout()` (expected, not a fault) | yes |
| `subprocess.run`/`call` | `run_timeout=` (R195) | `TimedOut()` exit | yes |
| `select: case readable(s):` | the select's arm | the arm runs | yes (#461) |
| `await h` | only through `select` | the arm runs | yes |
| `recv(ch)` | `timeout=` (PT-S1, R204) | `TimeoutError(waited)`, an expected value | yes |
| `ask(ch, v)` | `timeout=` (PT-S2) | `TimeoutError(waited)`, an expected value | yes |
| `send(ch, v)` on a full bounded channel | **none** | parks | n/a |

Durations are `int` milliseconds; the literal suffixes are `ns`, `us`, `ms`
and `s` (`src/velo/lang/lexer.c`, the duration row), so a day is `86400s`.

### 1.2 The runtime

`include/velo/timer.h` has the monotonic clock (`velo_clock_now_ns`), the
wall clock (`velo_clock_realtime_ns`), a per-scheduler min-heap of absolute
deadlines (`velo_scheduler_timer_arm_at`), the timed mailbox receive
(`velo_task_receive_timeout`); `include/velo/io.h` has the timed fd wait
(`VELO_TASK_IO_WAIT_TIMEOUT`, the sockets' `timeout=`). A channel receive
parks on the channel's wake FUTURE (`include/velo/chan.h`), and both
backends already have a bounded park on futures (select's timeout arm), so a
timed `recv` needs no new runtime primitive.

`include/velo/periodic.h` is a C periodic task: absolute deadlines, a
missed deadline SKIPPED. No program reaches it (it takes a C callback).

### 1.3 Periodic loops in the tree

Every one is `work; sleep P`, a fixed delay:

| Site | Shape | Drift matters? |
|---|---|---|
| `apps-velo/loopboard.velo` `box_prober`, `scan_prober` | probe or scan, `time.sleep(probe_period_s * 1000)` / `time.sleep(period_s * 1000)` | no (a poll) |
| `apps-velo/landq_daemon.velo` `serve_locked` | poll the queue, `time.sleep(cfg.poll_s * 1000)` | no |
| `apps-velo/velo_load.velo` | `time.sleep(tick_s * 1000)` then measure | a little (a load sampler) |
| `apps-velo/landq_store.velo` `sleep_beating` | sleep in 1 s chunks, touch a beat file | no |
| `src/velo/lang/stdlib/tui.velo` `ticker` | `time.sleep(every_ms)`, send `Tick(n)` | yes: a frame clock |
| `modules/shell/vsh_top.velo` `_batch` | print a frame, `time.sleep(o.every_ms)` | a little |

So the fixed delay is the common case and `sleep` already spells it. The
fixed rate has one in-tree user (`tui.ticker`) and #1349's daily refresh.

---

## 2. Probes

Programs and outputs: `/var/tmp/velo-scratch/notes/periodic-probe/` (not
landed). Debug build of `fc0b0db73` on super (32 threads, load 14 to 23 from
other lanes), each run caged.

**P1, drift (both backends).** 10 000 ticks of 1 ms; each tick does a little
work, then either `time.sleep(1)` (RELATIVE) or sleeps until `start + i * 1 ms`
rounded up to the next millisecond (ABSOLUTE). Total lateness after the last
tick (two runs each):

| Backend | Relative | Absolute | Absolute, worst single tick |
|---|---|---|---|
| VM | +1.49 s, +2.05 s | +0.04 ms, +0.64 ms | 5.3 ms, 5.5 ms |
| native | +0.23 s, +0.29 s | +0.64 ms, +2.2 ms | 3.9 ms, 11.1 ms |
| either, `--virtual-time` | 0 | 0 | 0 |

The relative loop loses the work time and the wake latency on EVERY tick;
absolute targets lose them once. A first VM run with ten times the work per
tick (more than the 1 ms period) ended +13.0 s relative and +1.83 s
absolute: absolute targets with no catch-up policy run behind for good,
back to back, which is the "queue every missed run" policy by accident
(section 4.2). Under virtual time the work costs no time, so drift cannot be
seen there (section 6).

**P2, a Ticker as a plain struct (both backends).** A `struct Ticker` with
`period_ns`, `next_ns`, `missed` and a `def wait(mut self) -> int` that
sleeps until the next absolute target. 20 ticks of 10 ms where every fourth
run takes 25 ms: `elapsed_ms=255 missed=5` on the VM and natively, in real
and in virtual time. It needs no function value and no new syntax, and
`--why-not-native` is clean. The prototype module (section 8) has the same
body as a free task `tick(mut t: Ticker) -> int`, which section 4.4's
`__next__` replaces; a free task over a `mut` struct parameter mutates the
caller's struct and lowers today the same way.

**P3, a callback runner.** `task every[S](period_ms, times, f: (S, int)
parks -> int, s: S)` runs on the VM. Natively it declines: "a task that
lowers only as a state-machine run_fn (a parking callee) is read as a
function value: a value whose call can wait is VM-only this round
(DEC-567-9)" (codegen_gate.c), i.e. FX3, gitea #984 (0.1.6). With `-> None`
it declines earlier (a function type with a None result is not a native
parameter). The lambda form `spawn every(10, 5, lambda n: refresh(c, n))` is
a compile error on both: "a lambda cannot capture 'c' (Chan[int]): a
function value crosses a task boundary by copying its captures". A
periodic task's body nearly always holds a channel, a socket or a database,
so a runner over callbacks forces its state through an extra generic
parameter even after FX3.

**P4, today's timed `recv` (both backends).** A child `take(c)` receives;
the owner `select`s `case v = await f:` against `timeout ms:` and cancels
the Domain on the timeout. It works (`-1` then `7`, both backends, virtual
time), at one task spawn per receive. And if the child takes the value
between the timeout arm's decision and `d.cancel()`, the value is gone: the
future holding it is dropped with the scope.

**P5, a daily wall-clock target.** `next_daily_after(t, 16, 15,
"Europe/Berlin")`: the local seconds-of-day from `in_zone(t, zone)`, the
next occurrence by arithmetic, then one correction by the offset at the
candidate instant. Around the 2026 changes: from 03-28 20:00Z the next is
03-29 14:15Z (CEST), from 10-24 20:00Z the next is 10-25 15:15Z (CET), both
right. The ECB refresher on the prototype (section 8) prints the same lines
on both backends in virtual time.

---

## 3. Timeout waits

### 3.1 DEC-PT-1: how a timed channel wait reads

**(a) A keyword on the call, the result fallible:**
`recv(ch, timeout=5s) -> T ! TimeoutError`, `ask(ch, v, timeout=5s) -> Resp
! TimeoutError`. The `sock_read(..., timeout=)` precedent (R52: `timeout`
is a hard keyword, so the builtin's grammar takes it, as it does for the
socket family). Without `timeout=` the call is unchanged. A timeout is an
EXPECTED value, not a fault, the socket family's posture; the Domain
deadline stays the fault that cancels a whole subtree. The VM parks on the
channel's wake future with a deadline (the select timeout's bounded park,
re-derived on resume as the socket waits do); native emits the same bounded
park `select` emits. Virtual time needs nothing (a timer in the heap). Cost:
one slice per call (S1 `recv`, S2 `ask`); `ask` reuses S1's park. Three
points fixed with it:
- The result type depends on whether `timeout=` is present (`T` without it,
  `T ! TimeoutError` with it): a bespoke arm in the checker and in each
  backend, the cost R52 already pays for the socket family.
- `timeout=0` means POLL: take a value if one is queued, else fail at once
  (the `try_recv` need, no park). `sock_read` refuses a non-positive duration
  and `run_timeout=0` meant none (since gitea #1976 it faults, R210); for a channel the poll is the useful
  meaning, and "no timeout" is spelled by leaving the keyword out. A negative
  duration faults, as a bad socket `timeout=` does. DEC-TIMEOUT-1 (a) made
  this the rule for every `timeout=` keyword, and added `timeout=None`, no
  deadline (PT-S1b for `recv`, landed).
- A timed-out `ask` leaves its envelope queued: the server still runs it and
  the reply is dropped at the future's last release, as for a cancelled
  asker (http-resources-design.md section 4.4).

**(b) `T | None`.** Shorter to read, but ambiguous whenever `T` admits
`None` (`Chan[Rates | None]`), and it drops the "how long" a log line
wants. No precedent among the waits.

**(c) Only through `select`: add `case v = recv(ch):` and keep `recv`
untimed.** More general (several channels, a socket and a child in one
wait, Erlang's `receive ... after`), and lang/erlang.md lists it as planned. But
the common case, one channel and a deadline, becomes a four-line block, and
the arm still needs the bounded future park (a), so it is (a)'s machinery
plus parser and gate work.

**Recommendation: (a) now, (c) later (section 9's PT-S6 row)** when a
program needs several channels in one wait. `await h` keeps its timeout
through `select` (one way to say it; a timed await has no second caller in
the tree). `send(ch, v, timeout=)` on a full bounded channel is the same
park on the send-side future; it waits for a first user (none in the tree
or in #1349).

**Ruled: (a)** (user, 2026-12-04); landed as PT-S1 (R204). **(c) landed as
PT-S6** (DEC-PT-30 (a), user 2026-12-10): `case v = recv(ch):` is a
`select` arm on both backends, polled in source order with the others. At
most one recv arm per select and none beside a `readable` arm: the park
waits on one channel's wake future OR a message OR the deadline
(`velo_future_await_receive`, the future-side twin of
`velo__io_wait_receive`); several channels, or a channel and a socket, are
gitea #2073. The channel is a variable name; a request channel and a
channel of channels are refused; a closed, drained channel faults at the
`select`, as `recv` does.

### 3.2 DEC-PT-2: the timeout's error value

**(a) One prelude error struct for channel waits, `TimeoutError`, with one
field `waited: int` (the duration waited, in milliseconds like every
duration; R195 keeps the unit out of duration names).** `recv` and `ask` share it, which fixes the name
DEC-207-6 left to #207 S3. The socket family keeps its `IoError`/`TlsError`
codes (a socket timeout is one of many I/O failures there, and changing it
is churn for no reader).
**(b) (a), and move the socket family onto `TimeoutError` too** (an `IoError
| TimeoutError` result on every socket call): one spelling everywhere, a
breaking change across http, websocket and every app.
**(c) A name per operation** (`RecvTimeout`, `AskTimeout`): more names, the
same struct twice.

`subprocess.TimedOut` (R195) is the neighbour and is not reused: it is a
variant of `Exit`, a way a command ENDED, not an error struct.

**Recommendation: (a).** Python spells it `TimeoutError` and the `*Error`
suffix is the error-struct convention.

**Ruled: (a)** (user, 2026-12-04; R204: one field, `waited`).

---

## 4. Periodic work

### 4.1 DEC-PT-3: fixed rate, fixed delay, or both

A fixed DELAY (`work; sleep P`) starts the next run P after the last one
ENDED. A fixed RATE starts runs at `t0 + k * P` whatever they took.

**(a) The new API is fixed rate; fixed delay stays `time.sleep(P)`.** Section 1.3
shows every in-tree loop is a fixed delay and reads fine as `sleep`; what
nothing can spell today without hand arithmetic is the rate. The docs name
both and say which is which.
**(b) Both in the new API** (`every(P)` and a delay twin): a second spelling
of `sleep` with a struct around it.
**(c) Delay only:** leaves `tui.ticker`'s frame clock and #1349 drifting.

**Ruled: (b) BOTH** (user 2026-12-04, against the round's
recommendation (a)): the keyword `rate=` picks it, a bool (DEC-PT-20
(a)): `rate=True` the fixed rate and the default, `rate=False` the fixed
delay (each target `P` after the body
returned). Drift: the rate's targets are ABSOLUTE monotonic instants,
`next = previous_target + P`, never `now + P` (probe P1); the wake rounds
UP to the millisecond, so a run never starts early.

### 4.2 DEC-PT-4: a run that overruns

When a run takes longer than P, one or more targets are already past at the
next `__next__` call. The policies:

- **ONE (coalesce):** fire at once, once; the missed targets collapse into
  it and the schedule continues on its grid. Go's `time.Ticker`.
- **SKIP:** do not fire late; wait for the next target still in the future.
  The C `velo_periodic_t`.
- **ALL (burst):** fire every missed target back to back. Java's
  `scheduleAtFixedRate`, and what P1's absolute loop did by accident.
- **PARALLEL:** start the next run while the last still runs.

Runs never overlap in any of the first three: the loop is one task, and
the next `__next__` call comes only after a run ends. PARALLEL is a program spawning
each run as a child (section 4.3), not a policy of the ticker.

The round's options (superseded by the ruling below):
**(a) ONE by default, SKIP on request** (`every(P, catch_up=CatchUp.SKIP)`),
no ALL, and `tick(t)` RETURNS how many targets it collapsed (`Ticker.missed`
keeps the total), so a program that cares can log or compensate.
**(b) SKIP by default** (the C runtime's choice; an overrun waits up to P
for the next start).
**(c) All three, ONE by default.** ALL turns one slow run into a burst of
back-to-back runs, the load spike a scheduler is meant to prevent; a program
that wants every missed run can read the count and loop.

The round recommended (a): work that was due runs as soon as it can, and
the count makes an overrun visible rather than silent.

**Ruled: BOTH, settable per ticker** (user 2026-12-04): `missed=
Missed.COLLAPSE` (ONE above; the default, DEC-PT-20 (a)) or
`missed=Missed.CATCH_UP` (ALL above, every missed target back to back).
SKIP is not offered. The tick carries the count: `Tick.missed` is the
targets collapsed into it (0 under CATCH_UP and under `rate=False`, where
nothing is ever late).

### 4.3 DEC-PT-5: cancellation, faults and restart (ruled; section 4.4)

The round proposed (a): a periodic loop gets no rules of its own. A
`cancel`, an enclosing deadline and the stop signal reach the ticker's park
as they reach any park, with nothing to unregister; a fault in a run is the
loop task's fault, and a program that wants the loop to survive a bad run
runs each run in its own `Domain(isolate=True)` and awaits it `!
TaskFault`. The user ruled the RESTART with PT-6R (`supervise` around the
loop's task now, a callback form later; the last paragraph of section
4.4); the rest stands as the round's proposal, which the ruling does not
change.

### 4.4 DEC-PT-6R and DEC-PT-10: the shape, as ruled

**Ruled (user, 2026-12-04, DEC-PT-6R (a), replacing PT-6 (c)): periodic
work is a LIBRARY ITERATOR**, not a statement:

```python
import periodic

for tick in periodic.every(10s):
    refresh(feed)
    if tick.missed > 0:
        print(f"{tick.missed} runs skipped")
```

The loop is an ordinary `for`, so its body holds any local (a socket, a
channel, a database), `break`/`continue`/`return` and a label mean what they
mean in any `for`, and the knobs are keywords on `every`, not grammar.

**The probe that shaped it.** A generator body that parks is refused by the
checker on both backends (`a generator body cannot suspend`, gitea #411: a
native generator step is a leaf function, not a coroutine), so `every`
cannot be a `yields` task. **DEC-PT-10 ruled (c): a PARKING ITERATOR
PROTOCOL.** A struct with a method `def __next__(mut self) -> T` that may
park is iterable by `for`, and the checker DESUGARS the loop; both backends
then lower a plain `while` over a parking method call, which they do today
(probe P2).

**The desugar** (front end, before either backend; `__next__`'s ending is
DEC-PT-11 below):

```python
for x in obj:            mut _it = obj
    body          =>     mut _done = False
else:                    while True:
    tail                     _n = _it.__next__()
                             if _n is None:      # only for `-> T | None`
                                 _done = True
                                 break
                             x = _n              # immutable, as a for's var
                             body
                         if _done:               # the else clause, OUTSIDE
                             tail                # the loop
```

The rules it must keep (the user's): the `else` clause runs only when the
iterator is exhausted, never after a `break`, and it runs OUTSIDE the
hidden loop, so a `break` or `continue` in it targets the enclosing loop as
in any for-else; the loop variable stays immutable (a write to it is the
for-loop's own error, with the for-loop's message); `break`, `continue`,
`return` and a labelled loop (`outer: for ...`, `break outer`) target the
source loop (the `while` takes the `for`'s label); it is legal in every
block context a `for` is (task and method bodies, nested blocks, `match`
and `select` arms, `with Domain()`, `with <file>`). And, since the call
parks, it is refused where a park is: a generator body, a defer body, and a
comprehension (a comprehension's element walk cannot park). Diagnostics
inside the body keep their source positions.

For PT-S3a:
- **DEC-PT-18 ruled (a) (user, 2026-12-05): the iterable is ADVANCED IN
  PLACE, as Python's is**: `for t in
  ticker:` over a named `mut` struct advances that struct (the hidden `_it`
  is an alias of the name, made as a `mut` parameter is, probe P2), so a
  loop that breaks and a second loop over the same ticker continue its
  schedule; an iterable that is not a name (`periodic.every(1s)`) is
  evaluated once into a hidden `mut` local the loop owns.
- **`__iter__` and `__next__`** (main, 2026-12-05: fine as proposed): a
  struct that defines both is refused (`for` would have two meanings); an `__iter__` that returns a `__next__`
  struct is not Python's two-step protocol here (`__iter__` stays the
  list-returning or yielding dunder it is).
- **An `else` on a never-ending iterator** (`-> T`) is a compile error: it
  could never run (main, 2026-12-05: fine as proposed).

**DEC-PT-11 ruled (a) (user, 2026-12-04): the return type says when it
ends.** `def __next__(mut self) -> T` never ends: the loop leaves only by
`break`, `return`, a fault or a cancel (every periodic ticker is this, and
its `for` has no reachable `else`). `-> T | None` ends when it returns
None, and only then does the `else` clause run. A `__next__` whose element
type itself admits None (`-> (int | None) | None` would collapse) is refused
with a hint to wrap the element in a struct. No exception is control flow
and nothing new is named besides the dunder (`__next__`, naming row R205
reserved; the row lands with PT-S3a: it takes `mut self` because it
advances its receiver, and it is the one dunder that may park, a parking
METHOD where R11 keeps I/O and concurrency free functions, by the PT-10 (c)
ruling). The alternatives were (b) `-> T ! StopIteration` (an error union
as loop control) and (c) a prelude `Next[T] = Item(T) | Done` sum.

**The periodic module on it** (working names, naming rows at landing; the
keywords `rate=` and `missed=` and the two policies of each are ruled, the
value types and defaults are DEC-PT-20 (a), ruled 2026-12-05: `rate=` a
bool, fixed rate by default; `missed=` the `Missed` enum, COLLAPSE by
default):

| Name | What |
|---|---|
| `periodic.every(period, rate=True, missed=Missed.COLLAPSE) -> Ticker` | the iterator; `rate=True` fixed RATE (targets `t0 + k * period`), `rate=False` fixed DELAY (each target `period` after the body returned); DEC-PT-20 (a) |
| `Missed.COLLAPSE`, `Missed.CATCH_UP` | PT-4, per ticker: a late tick fires once and the missed targets collapse into it (counted), or every missed target fires back to back |
| `Ticker` | a struct whose fields are private (`_period`, `_next`, ...), with `__next__(mut self) -> Tick`; never ends |
| `Tick(n, missed, due)` | the tick: its index, the targets collapsed into it (0 under `CATCH_UP` and `rate=False`), its target in microseconds on the ticker's clock (DEC-PT-13) |

Targets are ABSOLUTE monotonic instants (probe P1); the wake rounds up to
the millisecond, so a tick never fires early; `__next__` always yields, even
when late, so an always-late ticker cannot starve its neighbours. Under
`rate=False` nothing is ever late and `missed=` has nothing to do (it is
accepted and ignored, documented, with DEC-PT-20 (a)).

**DEC-PT-12 ruled (a) (user, 2026-12-04): the first tick fires at once**,
at the loop's start (t0, t0 + P, ...): #1349 fetches at startup and a frame
clock draws its first frame; a program that wants the first one a period in
writes `time.sleep(P)` before the loop.

**Faults and restart (DEC-PT-5 as ruled with DEC-PT-6R, user
2026-12-04).** A fault in the body is the loop task's fault, as in any
`for`. The built-in restart is, NOW, `supervise` around the task that runs
the loop (#1321): the supervisor restarts the task and the loop begins
again with a fresh ticker. LATER, after FX3 (#984) lets a parking function
value lower natively, a callback form `periodic.run(ticker, f,
restart=...)` (working name). How its `restart=` is spelled is OPEN:
SUPERVISE1's docs/supervision-lang-design.md proposes DEC-SUP-11 (a), a
one-child ONE_FOR_ONE supervisor that shares `supervise.Restart` and its
restart window, pending the user. Cancellation needs nothing: `__next__`
parks in `sleep`, which a `cancel`, a deadline and a stop reach like any
park.

---

## 5. Calendars, schedules, and cron later (DEC-PT-7, amended by gitea #1993)

A fixed rate of 24 h is not "daily at 16:15 Berlin": it moves with the
process start, and twice a year the local time shifts an hour. Two clocks
are involved and must stay apart: the MONOTONIC clock for durations and
rates (never steps), the WALL clock for calendar instants (steps with NTP,
jumps across a suspend).

gitea #1993 amends DEC-PT-7 (a)'s "cron strings never" into **planned
later**: cron expressions and their modern variants are a later slice, and
nothing #24 builds may block them. Sections 5.2 to 5.5 are the plan
(nothing there is built).

### 5.1 The minimal calendar now (DEC-PT-7 (a), ruled)

DEC-PT-7 (a) is ruled; its calendar, in `datetime`, in the units of
DEC-PT-13 (a) (section 5.5):
- `next_daily(t_us: int, hour: int, minute: int, zone: Zone) -> int`: the
  epoch microsecond of the next `hour:minute` in `zone` strictly after
  `t_us`. DEC-PT-19 ruled (a) (user, 2026-12-05), replacing PT-7 (a)'s
  `str ... ! TzError`: from the Schedule design (section 5.2): datetime's `Zone`
  value, resolved once beforehand (a bad name is its `TzError` there), so
  the call is total. PURE (no clock read), so a test can ask it about
  any date, DST changes included (probe P5). Both transitions follow zoneinfo's
  `fold=0`: a time inside a spring-forward gap is read with the offset before
  the gap (02:30 in Berlin's gap becomes 03:30), an ambiguous fall-back time
  is its FIRST occurrence.
- `wait_until(t_us: int)`: parks until the WALL clock reads `t_us`,
  re-reading it at least every 60 s, so a clock step or a suspend is noticed
  within a minute rather than after the monotonic delay measured before it.

### 5.2 One protocol, one ticker

Every way to say "when next" is a **Schedule**, a PURE value:

```python
protocol Schedule:
    def next_after(self, t: int, zone: Zone) -> int | None
        """The first instant strictly after t, or None: the schedule ends."""
    def clock(self) -> Clock
        """Which clock its instants are on: Clock.MONOTONIC or Clock.WALL."""
```

and ONE ticker turns any Schedule into the parking `__next__` the `for`
desugar calls (section 4.4), so the rate and missed-tick policies
(PT-3, PT-4) are written once and every schedule shares them:

| Schedule | Clock | Later or now |
|---|---|---|
| `Every(period)`, the schedule of `periodic.every(d)` | MONOTONIC | PT-S5, built (its function: PT-S3b) |
| `Daily(hour, minute)`, what `datetime.next_daily` asks | WALL | PT-S5, built (its function: PT-S4) |
| `Cron("15 16 * * 1-5")`, POSIX/Vixie five fields | WALL | later |
| Quartz (seconds and years fields, `L`, `W`, `#`), systemd `OnCalendar=` (`Mon..Fri 16:15`), iCalendar `RRULE` (RFC 5545) | WALL | later |
| a fluent builder (`every(1).day().at("16:15")`, the issue's own) | WALL | later, as a builder of one of the above |

`next_after` returning None is the finite schedule's end, which the
ticker's `__next__` passes through as `-> Tick | None` (DEC-PT-11 (a)); a
schedule that never ends answers an instant every time. A WALL schedule's
ticker waits with `wait_until` (re-reading the wall clock at least every
minute, so a step or a suspend is noticed); a MONOTONIC one sleeps to an
absolute monotonic target (probe P1). `zone` is datetime's `Zone` value,
resolved once when the ticker is built, so `next_after` is total; a bad
zone name is a `TzError` at that point, not on every tick.

### 5.3 Literals checked at compile time

A cron string stays a string in the source, but it is not an untyped
language inside a string: a literal argument is parsed by the `@` meta
layer at compile time (the `@query_as` precedent, which parses SQL in the
checker and refuses `SELECTi` with its own message), so `Cron("61 * * * *")`
is a compile error at the literal's position on both backends, and the
parsed fields reach the program as a struct (`Cron.fields`), never re-parsed
at run time. A non-literal (read from a config file) goes through
`Cron.of(s) -> Cron ! ValueError`, a type-scoped constructor in the
refinement `.of` shape (naming.md).

### 5.4 What #24's slices must not block (checked)

- **`Ticker` and `Tick`** (the two-type split below: main, 2026-12-05,
  fine as proposed). Public surface: `__next__` and the `Tick`
  fields `n` (its index), `missed` (targets collapsed into it) and `due`
  (its target in microseconds on the ticker's clock: monotonic for
  `every`, epoch for a wall schedule). The period, the next target and
  the schedule stay private fields, so no `Ticker.period` exists that a
  cron ticker could not answer. One type cannot carry both `__next__`
  signatures, so `every` keeps `Ticker` (`-> Tick`, never ends)
  and `periodic.ticker(s)` returns `ScheduleTicker` (`-> Tick | None`, a
  finite schedule ends), both over one private policy core; a schedule
  that never ends could later get its own `-> Tick` ticker.
- **`every(period, rate=..., missed=...)`** keeps its signature and its
  `Ticker` (as built, PT-S5: its first tick fires at once, PT-12 (a));
  `periodic.ticker(s: Schedule, zone=..., rate=..., missed=...)` takes any
  schedule with the same keywords, its first tick at the schedule's first
  instant after now (DEC-PT-28 (a)), so `ticker(Every(10s))` first fires
  10 s in. More keywords may join `ticker` later. `rate=False` (fixed delay) means "the next instant after
  the body returned" for every schedule.
- **`next_daily(t, hour, minute, zone)`** stays a convenience over
  `Daily(hour, minute).next_after`, in the protocol's unit (DEC-PT-13
  (a): epoch microseconds), so the two never differ.
- **Names.** `Schedule`, `Clock`, `Every`, `Daily` and `periodic.ticker`
  landed with PT-S5 (R232); `Cron` stays a reserved working name (a naming
  row when it lands).

### 5.5 Decisions: PT-13 ruled; PT-14..17 for the user when the cron slice starts

- **DEC-PT-13 ruled (a) (user, 2026-12-04): instants are epoch
  MICROSECONDS** (`int`, datetime's `timestamp_us`) tagged with a `Clock`
  (WALL or MONOTONIC; a MONOTONIC schedule's instants are monotonic
  microseconds). It fixes PT-S4: `next_daily(t_us: int, hour: int, minute:
  int, zone: Zone) -> int` and `wait_until(t_us: int)`, both in epoch
  microseconds. (Rejected: epoch seconds, too coarse for a sub-second
  schedule; a `DateTime` value, a heavier struct per tick.)
- **DEC-PT-14, DST.** A local time in a spring-forward gap (02:30 in
  Berlin on the last Sunday of March): skip that day (Vixie cron's
  behaviour for a gap), run at 03:30 (zoneinfo `fold=0`, the offset before
  the gap: what PT-S4's `next_daily` does), or run at the first valid
  instant, 03:00 (what systemd does is to be checked before it is cited). A time in
  the fall-back overlap: once (the first, `fold=0`) or twice. And a schedule
  with a step in its hour field across the change (`0 */2 * * *`).
- **DEC-PT-15, day-of-month OR day-of-week.** POSIX cron ORs the two
  fields when both are restricted (`0 0 13 * 5` is the 13th AND every
  Friday); Quartz refuses that combination (`?` in one of them); systemd
  ANDs them. Which one `Cron` follows, and whether the other is refused at
  compile time.
- **DEC-PT-16, the dialects.** One `Cron` type with Vixie's extensions
  (`@daily`, names, steps) and separate `Quartz`/`OnCalendar`/`RRule`
  types, or one type with a dialect keyword; and which ship first.
- **DEC-PT-17, catch-up across a restart.** Whether a schedule missed while
  the process was down runs once at start (anacron, systemd `Persistent=`);
  DEC-PT-9 put durable schedules out of scope (proposed default: no).

---

## 6. DEC-PT-8: testability

**(a) Virtual time is the fake clock; the API adds a pure calendar.** Every
wait in sections 3 to 5 is a timer park or a clock read through
`velo_clock_now_ns`/`velo_clock_realtime_ns`, so under `--virtual-time` and
`velo --test` a day of ticks costs no real time and every run prints the
same instants on both backends (probe P2, section 8). Two limits, stated:
the work inside a run costs no virtual time, so drift and overrun are tested
by a run that SLEEPS to model its work (P2's `slow`); and the virtual clock
starts at 2000-01-01 (DEC-TEST-39), so DST and weekday cases go through the
pure `next_daily` rather than the clock.
**(b) A clock-source parameter on every API** (inject a fake): a second
fake beside the one the runtime has, and a parameter on every call for
tests' sake.

**Recommendation: (a).** Pins are codegen-parity cases that print absolute
virtual instants (`2000-01-01T15:25:00.300000`), the testing-dream style;
an absolute expectation, so a ticker that does nothing cannot pass.

**Ruled: (a)** (user, 2026-12-04).

---

## 7. DEC-PT-9: out of scope

The issue's last two paragraphs: a distributed lock hook (a job that must
run once across several instances), event-driven delayed work (a TTL queue,
"run this in 30 days"), and durable schedules that survive a restart.

**(a) Out of scope, recorded here.** A velo process schedules its own work;
a cluster-wide once-only job needs an external lock or scheduler, which the
program can take inside its run (a database row, a lock file) with today's
I/O. A delayed one-off in-process is `spawn` of a task that sleeps first.
**(b) A lock hook on the ticker:** an interface nothing in the tree would
implement.

**Recommendation: (a).** **Ruled: (a)** (user, 2026-12-04).

---

## 8. #1349 before and after

The refresher alone (the HTTP side is #1349's): fetch at startup, then daily
at 16:15 Berlin; a failed fetch retries every 10 minutes. `fetch` is a stub
that takes 300 ms and fails on its second call. Both listings run in virtual
time; the AFTER one runs on the prototype module
(`notes/periodic-probe/proto/periodic.velo`), on both backends. The
prototype keeps all four calls in that one module for the probe; the
listing shows the proposal's homes (`next_daily` and `wait_until` in
`datetime`, section 5).

**Before (today):**

```python
task ms_until_daily(hour: int, minute: int, zone: str) -> int ! TzError:
    """Milliseconds until the next hour:minute in zone, by hand."""
    t: int = now().timestamp()
    local = in_zone(t, zone)!
    sod: int = local.hour * 3600 + local.minute * 60 + local.second
    mut left: int = (hour * 3600 + minute * 60 - sod) % 86400
    if left == 0:
        left = 86400
    return left * 1000


task refresher(feed: Chan[Snapshot], days: int) -> int:
    mut n: int = 0
    mut d: int = 0
    while d < days:
        mut ok: bool = False
        while not ok:
            match fetch(n):
                case FetchError(msg):
                    print(f"{now().isoformat()} fetch failed: {msg}")
                    time.sleep(600s)
                case s:
                    send(feed, s)
                    ok = True
            n = n + 1
        match ms_until_daily(16, 15, "Europe/Berlin"):
            case TzError(msg, zone):
                return 1
            case ms:
                time.sleep(ms)
        d = d + 1
    return 0
```

```text
2000-01-01T00:00:00.300000 rates 2000-01-01 usd=1.05
2000-01-01T15:15:00.600000 fetch failed: 503
2000-01-01T15:25:00.900000 rates 2000-01-01 usd=1.07
2000-01-02T15:15:01.200000 rates 2000-01-02 usd=1.08
```

Each wait is measured from the end of the 300 ms fetch and the
whole-second arithmetic never snaps back to the target, so the schedule
slips 0.3 s per run, forever; on a DST day the wait is an hour off (the
offset is read at `now`, not at the target); a monotonic `sleep` of 15
hours does not notice a wall-clock step.

**After (the rulings; a sketch, run once S3b and S4 land):** the probe's
prototype ran the round's `tick(t)` spelling on both backends and printed the
lines below; the loop is now the ruled `for`.

```python
from datetime import next_daily, wait_until, zone_named
import periodic


task refresher(feed: Chan[Snapshot], days: int) -> int:
    berlin = zone_named("Europe/Berlin")!
    mut n: int = 0
    mut d: int = 0
    while d < days:
        for tick in periodic.every(600s):
            match fetch(n):
                case FetchError(msg):
                    print(f"{now().isoformat()} fetch failed: {msg}")
                case s:
                    send(feed, s)
                    break
            n = n + 1
        wait_until(next_daily(now().timestamp_us(), 16, 15, berlin))
        d = d + 1
    return 0
```

(`zone_named` is datetime's named-zone lookup, `! TzError` (R229);
the first retry tick fires at once, DEC-PT-12 (a).)

```text
2000-01-01T00:00:00.300000 rates 2000-01-01 usd=1.05
2000-01-01T15:15:00.300000 fetch failed: 503
2000-01-01T15:25:00.300000 rates 2000-01-01 usd=1.07
2000-01-02T15:15:00.300000 rates 2000-01-02 usd=1.08
```

Every run starts on its target. The listing is barely shorter: the gain is
that the arithmetic which was wrong in three ways moved into two tested
calls. With PT-S1 the app's state owner also gets a timed `recv` for its
"stale" banner (`recv(updates, timeout=26 * 3600s)` failing
`TimeoutError` marks the rates stale), and a run's fault is contained by
the round's proposal in section 4.3.

---

## 9. Slices

| Slice | What | Size | Depends |
|---|---|---|---|
| PT-S1 | LANDED: `recv(ch, timeout=)` -> `T ! TimeoutError` (section 3, R204), both backends, every block context, virtual-time pins | M | - |
| PT-S1b | LANDED: `recv(ch, timeout=None)` = no deadline (DEC-TIMEOUT-1 (a)): the keyword is `int \| None`; pins on both backends | S | S1 |
| PT-S2 | LANDED: `ask(ch, v, timeout=)` on S1's machinery (VM CHAN_ASK_TIMED, native ask post-and-wait): a full bounded channel's send-side wait counts against the deadline; a timed-out ask abandons its call as a Domain deadline does | S | S1 |
| PT-S2b | LANDED: the http proxy maps `TimeoutError` to 504 (#207 S3's timeout half): `mount(..., ask_timeout=30s)`, `int \| None`, 0 or a negative one faults (DEC-PT-21 (a), DEC-PT-26 (b), R224); a row of the `--profile` table (hardened 10 s, trusted None) | S | S2, DEC-PT-21 |
| PT-S3a | LANDED: the parking iterator protocol (section 4.4): `__next__` (R205), the checker's `for` desugar, every block context and labelled loops, the `else` clause on exhaustion, refusals (a generator or defer body, a comprehension, an element type that admits None under `-> T \| None`, a struct with both `__iter__` and `__next__`, an `else` on a never-ending iterator, section 4.4), a named iterable advanced in place (DEC-PT-18 (a)), both backends; pins with a user-written iterator | M | - |
| PT-S3b | LANDED: stdlib `periodic`: `every(period, rate=, missed=)`, `Ticker`, `Tick`, `Missed`; virtual-time pins (rate and delay, COLLAPSE and CATCH_UP, missed counts, the first tick at once); `tui.ticker` onto it | S | S3a |
| PT-S4 | LANDED: `datetime.next_daily(t_us, hour, minute, zone)` (pure) and `wait_until(t_us)`, epoch microseconds (DEC-PT-13); gap and fold rules; DST rows through the pure function; `zone_named` (R229) | S | - |
| PT-S5 | LANDED: `Schedule` protocol and one ticker over it (section 5.2); `Every`/`Daily` schedules over `every`'s and `next_daily`'s rules, `ticker(s, zone=, rate=, missed=)` (R232) | S | S3b, S4 |
| PT-S6 | LANDED: `select: case v = recv(ch):` (section 3.1 (c), DEC-PT-30 (a)): one recv arm per select, none beside `readable` (#2073); the core park `velo_future_await_receive`; both backends, every block context; then SUP-S6 (#2076) drops supervise's `_wait_stop` helper task for it | M | S1 |
| later | cron / Quartz / OnCalendar / RRULE / a fluent builder as Schedules (section 5, PT-14..17); `periodic.run(ticker, f, restart=)` after FX3 (#984) and DEC-SUP-11 | - | - |

S1, S3a and S4 are independent. #1349 is written on today's primitives
first and moves onto S3b and S4 as its own follow-up.

---

## 10. Working names

Each is for main to check against naming.md before it ships:

| Name | Where | Note |
|---|---|---|
| `timeout=` on `recv` (R204), `ask` | builtins | R52's keyword |
| `TimeoutError(waited)` | prelude error struct | R204 |
| `__next__` | dunder | R205: Python's name; a mutating dunder (`mut self`, like `__setitem__`) and the one that may park |
| `periodic` | stdlib module | alternatives: `ticker`, `schedule` |
| `every(period, rate=True, missed=Missed.COLLAPSE) -> Ticker` | `periodic` | the issue's own word; `rate` per the ruling |
| `Missed` with `COLLAPSE`, `CATCH_UP` | `periodic` | R4 ALL_CAPS members; the ruling's own words |
| `Ticker` | `periodic` | Go's noun; public surface `__next__` only (section 5.4) |
| `Tick(n, missed, due)` | `periodic` | the tick value; `due` on the ticker's clock |
| `next_daily(t_us, hour, minute, zone) -> int`, `wait_until(t_us)` | `datetime` | DEC-PT-13 (a), R229 |
| `zone_named(name) -> Zone ! TzError` | `datetime` | R229 (DEC-PT-25 (a)): the named-zone lookup section 8 uses |
| `Clock` (`WALL`, `MONOTONIC`) | `periodic` | R232 (DEC-PT-27 (a)); DEC-PT-13 (a) tags instants with it |
| `Schedule`, `Every`, `Daily`, `ScheduleTicker`, `periodic.ticker` | `periodic` | R232 (DEC-PT-27 (a)) |
| `Cron`, `Cron.of`, `periodic.run`, the DEC-PT-16 dialect types (`Quartz`, `OnCalendar`, `RRule`) | later | reserved working names (section 5) |

---

## 11. Decisions

Ruled (user, 2026-12-04/05): **PT-1 (a)**, **PT-2 (a)** (`TimeoutError`,
section 3); **PT-3 BOTH** rate and delay (`rate=`); **PT-4 BOTH**, per
ticker (`missed=`); **PT-5** `supervise` around the loop now, a callback
form later; **PT-6R (a)** a library iterator (replacing PT-6 (c), a
statement); **PT-7 (a)**, amended by gitea #1993 (cron planned later,
section 5); **PT-8 (a)**, **PT-9 (a)**; **PT-10 (c)** the parking iterator
protocol; **PT-11 (a)** the return type says when it ends; **PT-13 (a)**
epoch microseconds with a `Clock` tag; **PT-12 (a)** the first tick at
once; **DEC-TIMEOUT-1 (a)** one rule for every `timeout=` keyword: 0 polls,
`None` is no deadline, absent is the family default (`recv(ch,
timeout=None)` follows PT-S1 as PT-S1b; the socket families' change is
lane DOSFIX3's; `subprocess`'s `run_timeout=` is a differently named
keyword and is not covered by this ruling; gitea #1976 later put it on the
rule: `int | None = None`, 0 and negative fault, R210); **PT-18 (a)** a named `mut`
iterable is advanced in place, an unnamed one evaluated once into a hidden
local; **PT-19 (a)** `next_daily(t_us, hour, minute, zone: Zone) -> int`,
total over a resolved zone; **PT-20 (a)** `rate=` a bool, fixed rate by
default, `missed=` the `Missed` enum, COLLAPSE by default. Ruled (user,
2026-12-10), all (a): **PT-21** `http.mount` takes a 30 s timeout (`int |
None`, None no bound) and the proxy answers 504 when it expires (R224; a
future `--profile` row); **PT-22** `Tick.n` is the target's index from 0;
**PT-23** `every` faults on a period <= 0 (as built also above 2^42 ms, so
its microsecond targets cannot overflow); **PT-24** `tui.ticker` keeps its
behaviour (one period's sleep, then `every`; as built it counts its own
ticks under COLLAPSE rather than sending `Tick(t.n + 1)`: CATCH_UP would
send a burst after a stall and COLLAPSE's `n` would skip numbers, and the
old loop did neither);
**PT-25** the zone resolver is `datetime.zone_named(name) -> Zone ! TzError`;
**PT-27** the schedule names all live in `periodic` (which imports
`datetime`); **PT-28** `ticker`'s first tick is the schedule's first
instant after now (keyword parameters may join `ticker` later).
**PT-26 (b)** (user, 2026-12-10): that keyword is `ask_timeout`
(`timeout` is a hard keyword); landed as PT-S2b, where 0 and a negative
value fault (DEC-TIMEOUT-3's rule).

Open:
- **DEC-SUP-11, `periodic.run`'s restart** (docs/supervision-lang-design.md,
  pending the user): a one-child ONE_FOR_ONE supervisor sharing
  `supervise.Restart` and its window.
- **DEC-PT-14..17** (section 5.5), when the cron slice starts.
