<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Supervision trees

A supervisor keeps parts of a program running: when a child crashes it
starts it again, and when the crashes come too fast it gives up and lets its
own owner decide. In velo this is the `supervise` stdlib module, written in
velo and run the same way by both backends. The reference is
[lang/supervise.md](lang/supervise.md). The design and its rulings are in
[supervision-lang-design.md](supervision-lang-design.md).

## The pieces it stands on

- **Fault containment.** A child spawned into `Domain(isolate=True)` can
  fault without cancelling its siblings, and `await h ! TaskFault` reads the
  fault as a value ([contained-fault-design.md](contained-fault-design.md)).
  A supervisor runs each start of a child that way, so it sees each crash.
- **Protocols.** A child is any value with `def run(self) -> None` (the
  protocol `Child`). A `Supervisor` has that method too, so a tree is
  supervisors nested as children.
- **Structured concurrency.** A supervisor's children live inside its own
  `Domain`, so cancelling the supervisor stops the whole subtree
  ([structured-concurrency.md](structured-concurrency.md)).

## Nursery vs supervisor

Both own child tasks; they differ in what a child's exit means.

- **A `Domain` (nursery)** aborts its scope: the first failure cancels the
  siblings. Use it for "do these together, all or nothing".
- **A supervisor** starts the child again according to its restart type
  (`PERMANENT`, `TRANSIENT`, `TEMPORARY`) and its strategy (`ONE_FOR_ONE`,
  `ONE_FOR_ALL`, `REST_FOR_ONE`), and keeps the rest running. Use it for
  "keep these services alive".

## What it guarantees

- At most `max_restarts` restarts in any span of `period` milliseconds (a
  sliding window); one more makes it give up.
- Giving up stops the live children youngest first, each one ended before
  the next, then faults with `<name>: gave up (<max_restarts> in <period> ms): <text>`,
  which a parent supervisor reads as its child's crash.
- No exit is lost while a group restart stops its set.
- A `Control` handle counts restarts while the tree runs, and its `stop`
  channel stops the tree in order.

## History

The runtime once had a C supervisor (`velo_supervisor_t`) with C factory
functions for children. No velo program could reach it, its restart window
reset at fixed intervals rather than sliding, and it could leave a child
down after a concurrent exit. The `supervise` module replaced it (gitea
#74; supervision-lang-design.md section 6).
