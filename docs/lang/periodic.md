<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `periodic` module

`periodic` (gitea #24, naming row R226, docs/periodic-tasks-design.md
section 4.4) runs work once a period as an ordinary `for` loop:

```velo
import periodic

task main() -> None:
    """Refreshes every 10 s, the first time at once."""
    for tick in periodic.every(10s):
        print(f"tick {tick.n}")
        if tick.missed > 0:
            print(f"{tick.missed} runs skipped")
```

The loop body holds any local, and `break`, `continue`, `return` and a label
mean what they mean in any `for`. `every` returns a `Ticker`, a parking
iterator (its `__next__` sleeps until the next tick), so the loop never ends
by itself: leave it with `break` or `return`, or cancel the task that runs it.

- **`every(period, rate=True, missed=Missed.COLLAPSE) -> Ticker`**: `period`
  is a duration (`500ms`, `10s`; a bare int is milliseconds); a period that is
  not positive or is longer than 2^42 ms (about 139 years) faults. The first
  tick fires at once.
- **Fixed rate (`rate=True`)**: tick `n` is due at `start + n * period`, so a
  body that takes time does not drift the schedule.
- **Fixed delay (`rate=False`)**: each tick is due `period` after the body
  returned; nothing is ever late, and `missed=` has nothing to do.
- **A late tick** under a fixed rate: `Missed.COLLAPSE` fires once and counts
  the targets it passed in `tick.missed` (`n` jumps past them);
  `Missed.CATCH_UP` fires every passed target back to back.
- **`Tick(n, missed, due)`**: `n` is the index of the tick's target from 0,
  `missed` the targets collapsed into it, `due` its target in microseconds on
  the monotonic clock (`datetime.monotonic_ns() // 1000`).
- **Never early**: the wait rounds up to the millisecond. A late tick still
  yields once, so an always-late ticker cannot starve the tasks beside it.
- **Under `velo --virtual-time`** (and in `velo --test`) the clock jumps to
  each tick, so a test of an hourly job takes no time.
- **Restart** after a fault: run the loop in a task under `supervise` (the
  supervisor starts it again with a fresh ticker).
- `tui.ticker` runs on this schedule, one period after it starts, with
  COLLAPSE and its own count: `term.Tick(1)`, `Tick(2)`, ... with no gap, and
  one tick, not a burst, after its receiver stalled.

## Schedules

A **`Schedule`** says when a ticker fires next, as a pure value (naming row
R232, docs/periodic-tasks-design.md section 5.2):

```velo
protocol Schedule:
    def next_after(self, t: int, zone: Zone) -> int | None
    def clock(self) -> Clock
```

`next_after` gives the first instant strictly after `t` (an answer at or
before `t` faults the ticker), in microseconds on the schedule's `clock()`:
`Clock.MONOTONIC` (`datetime.monotonic_ns() // 1000`, never steps) or `Clock.WALL` (epoch microseconds, `timestamp_us`).
`None` means the schedule has ended. `zone` is the ticker's zone, for a wall
schedule's local times. The module has two schedules, and any struct with
those two methods is a third:

- **`Every(period)`**: every `period` on the monotonic clock.
- **`Daily(hour, minute)`**: every day at `hour:minute` in the zone,
  by `datetime.next_daily` (its DST rules).

**`ticker(s, zone=Fixed(0), rate=True, missed=Missed.COLLAPSE) ->
ScheduleTicker`** runs any schedule as a `for` loop with `every`'s `rate=` and
`missed=` policies. Its first tick is the schedule's first instant after now,
so `ticker(Every(10s))` first fires 10 s in, where `every(10s)` fires at once.
With `rate=False` each next tick is the schedule's first instant after the
body returned. The loop ends when `next_after` answers `None`, and then runs
its `else:`. `zone` (UTC by default) is resolved beforehand:

```velo
import datetime
import periodic

task main() -> None:
    """Refreshes the rates at 16:15 Berlin time, every day."""
    match datetime.zone_named("Europe/Berlin"):
        case datetime.TzError(m, z):
            print(m, z)
        case berlin:
            for tick in periodic.ticker(periodic.Daily(16, 15), zone=berlin):
                print("refresh the rates")
```

A wall ticker waits with `datetime.wait_until`, so a clock step or a suspend
is noticed within a minute. `Tick.due` is on the schedule's clock. Under a
fixed rate, a late tick collapses by asking `next_after` for each instant it
passed: one call per missed instant, so after a long stall a fine-grained
`Every` costs that many calls, and `periodic.every` (which counts them in one
step) is the cheaper choice for a short monotonic period. A `next_after`
that answers an instant not after the one it was given faults, as does an
`Every` period `every` would refuse.
