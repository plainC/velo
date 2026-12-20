<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `supervise` module: supervision trees

`supervise` (gitea #74, docs/supervision-lang-design.md) restarts the parts
of a program that crash. A `Supervisor` runs its children, each a value of
the protocol `Child`, and when one exits it starts it again according to
the child's restart type, until too many restarts fall within one period.
Then it stops the children that are still running and faults, so whatever
runs the supervisor sees a crash. A `Supervisor` is a `Child` itself, so a
tree of supervisors is ordinary composition. The module is ordinary velo in
the stdlib (`src/velo/lang/stdlib/supervise.velo`), built on
`Domain(isolate=True)` and `await h ! TaskFault`. It lowers natively, boxes
nothing, and both backends agree.

```velo
import supervise
from supervise import Child, ChildSpec, Restart, Supervisor

struct Sender:
    """Sends one value per start; a fault is restarted."""
    out: Chan[int]

    def run(self) -> None:
        """One start: runs until it returns or faults."""
        send(self.out, 42)

task main() -> int:
    """One TRANSIENT child: restarted after a fault, done after a return."""
    out: Chan[int] = Chan()
    top = Supervisor("top", [ChildSpec(Sender(out), name="send",
                                       restart=Restart.TRANSIENT)],
                     max_restarts=3, period=5s)
    with Domain() as d:
        spawn supervise.run(top) inside d
        print(recv(out))
    return 0
```

## Values

| Name | What it is |
|---|---|
| `Child` | A protocol with one method, `def run(self) -> None`: one start of a child. Returning is a normal exit and a fault is a crash. |
| `ChildSpec(child, restart=Restart.PERMANENT, name="")` | A child: the `Child` value each start runs, its restart type, and the name the log lines use (the child's index when empty). |
| `Restart` | `PERMANENT`: start it again after any exit. `TRANSIENT`: after a fault only. `TEMPORARY`: never. |
| `Strategy` | Which children a restart starts again. `ONE_FOR_ONE`: only the child that exited. `ONE_FOR_ALL`: every child. `REST_FOR_ONE`: the child that exited and every child after it in `children`. |
| `Supervisor(name, children, strategy=Strategy.ONE_FOR_ONE, max_restarts=3, period=5000, control=None)` | A supervisor, and a `Child` too. `period` is in milliseconds (`period=5s` is 5000). `control` is an optional handle on it while it runs. |
| `Control` | The handle: `stop: Chan[int]` and `counters: shared Dict[str, int]`. `supervise.control()` makes one with a fresh channel and no counters. |
| `supervise.run(s)` | The task to spawn: runs `s` until no child is live. It FAULTS when `s` gives up. (A method cannot be spawned, so this task exists.) |

## How it runs

- **Every start runs a copy of the spec's value**, because spawning copies
  its arguments. What one start changes in its own fields is gone when the
  next start begins. State that must outlive a restart belongs in something
  the value shares, such as a channel or a `shared` collection.
- **Children start in list order.** Each start runs in its own isolated
  scope, so a crash never cancels a sibling.
- **A restart is charged to a sliding window.** The supervisor gives up
  when a restart would make more than `max_restarts` restarts in any span of
  `period` milliseconds. The span slides: it does not reset at fixed
  intervals.
- **A group restart** (`ONE_FOR_ALL`, `REST_FOR_ONE`) first stops the
  live children of the set, the youngest first, each one ended before the
  next is stopped, then starts the set again in list order. It counts as
  one restart. A `TEMPORARY` child in the set is stopped and not started
  again, and neither is a `TRANSIENT` child that had already ended
  normally. The child whose exit caused the restart is always started. A
  start that is stopped before its `run` has begun never runs it.
- **No exit is lost during a group restart.** If a child in the set exits
  on its own while the set is being stopped, it is not stopped again and is
  started with the rest. If a child outside the set exits meanwhile, its
  exit is handled once the set has started again, unless another group
  restart has started that child again first.
- **Giving up** stops every live child, the youngest first, and waits for
  each to end before stopping the next. It then faults with
  `<name>: gave up (<max_restarts> in <period> ms): <the last exit>`. A
  parent supervisor reads that fault as its own child's crash, so the
  texts nest:
  `top: gave up (1 in 5000 ms): inner: gave up (1 in 5000 ms): bomb`. A
  fault's text is cut at 104 bytes, but the log lines keep each level's
  text whole.
- **A supervisor returns** once no child is live, which can only happen
  when every child is `TEMPORARY`, or `TRANSIENT` and ended normally.
- **Logging.** Each restart writes one WARNING on the `supervise` logger:
  `<name>: restarting <child> (<n> in the last <period> ms) after: <text>`.
  Giving up writes one more.
- **Counters.** A supervisor given a `control` counts in
  `ctl.counters`, which the program can read while the tree runs:
  `restarts` (every restart), `<child>.restarts` (that child's), and
  `gave_up` (1 once it gives up). A key is absent until its first count.
- **Shutdown.** `send(ctl.stop, 1)` asks a supervisor to stop: it stops
  every live child, the youngest first, each one ended (its `defer`s run)
  before the next is stopped, and `run` then returns normally. When a
  supervisor's ordered stop reaches a child that is itself a supervisor,
  that child is cancelled, so its own children stop together. A stop sent
  on a nested supervisor's own `control` returns it normally, so its parent
  starts it again unless its `ChildSpec` is `TRANSIENT` or `TEMPORARY`.
  Give each supervisor its own handle: a stop no running supervisor takes
  stays in the channel and stops the next run given that handle.
  Cancelling the scope a supervisor runs in also cancels every child, all
  at once, and each child's `defer`s run.

