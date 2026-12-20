<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Velo for Erlang and Elixir people

Velo takes Erlang's ideas at the level of the runtime (share-nothing tasks,
copied messages, a fault kills the task, not the process) and of **fault
containment** (`Domain(isolate=True)`), and **supervision** in the
`supervise` stdlib (one_for_one / one_for_all / rest_for_one, written in
velo on `isolate=True` Domains: [supervise.md](supervise.md),
`docs/supervision.md`).

What you reach for in the first hour, and the answer today:

| You reach for | Velo | Status |
|---|---|---|
| `spawn` / `Task.async` / `await` | `spawn f() inside d`, `await h` | implemented |
| `receive` with patterns | `recv(ch)` then `match` on a sum type | implemented; no selective receive (non-goal below) |
| `send(pid, msg)` | `send(ch, v)`: the channel is the address; a channel may itself travel in a message (`Chan[Chan[T]]`, README "Channels") | implemented |
| `self()`, pids | none: a task has no address; give a service a channel | non-goal |
| `Registry` / `{:global, name}` | none: wire channels in the parent | non-goal |
| `GenServer.call` | `Chan[Req, Resp]` with `ask` / `reply`; a dead server FAULTS the asker instead of hanging it | implemented (`ask` has no `timeout=` yet: docs/http-resources-design.md DEC-207-6) |
| `Supervisor.start_link` | `spawn supervise.run(Supervisor(name, [ChildSpec(child), ...])) inside d` ([supervise.md](supervise.md)) | implemented |
| `Process.monitor`, `trap_exit` | `await h ! TaskFault` yields a contained child's fault as a value | implemented |
| link / `spawn_link` | a plain `Domain` is linked by scope: a child's fault cancels the siblings and propagates at the join | implemented (per scope, not per pair) |
| `try`/`catch` on a crash | none: a fault is uncatchable; expected errors are `T ! E` | by design |
| ETS / Agent | shared `Dict` / `Set` / `List` | implemented |
| `:observer` | `ps`, `top` in the shell; `debug.tasks_*` | partial (no task names yet) |

## Non-goals

One sentence each, so the answer is "decided":

- **Hot code upgrade.** Not planned (backlog #20's task-serialization vision lists live upgrade as a possible benefit); a program is replaced by restarting it.
- **Distribution.** No nodes, remote send or cross-node monitors; task
  serialization is a vision item only (docs/backlog.md #20, #21).
- **Pids and a process registry.** A task is not addressable; the address of a
  service is a channel passed to its clients, and a channel can be sent over a
  channel, but there is no global name table.
- **Selective receive.** `recv` takes the next message; use one channel per
  purpose, or a sum type and `match` after the `recv`.
- **Preemption.** Scheduling is cooperative; a task that never yields is
  detected by the watchdog, not preempted.

## Not yet built (planned or open)

- `select` over several channels, or a channel beside a socket (one
  `case v = recv(ch):` arm per select today, gitea #2073; design:
  [periodic-tasks-design.md](../periodic-tasks-design.md), gitea #24).
- `d.cancel()` on one child (it takes a Domain today).
