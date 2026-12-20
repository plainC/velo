<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Cooperative IO Multiplexing

How a task waits for a file descriptor without busy-polling, and how the engine
wakes it. This is the sanctioned way to do socket/file IO from inside a Velo
task; the older `velo_ipc_poll_in(fd, timeout)`-then-`YIELD` spin is what it
replaces.

- **Public API:** [`include/velo/io.h`](../include/velo/io.h)
- **Implementation:** [`src/velo/core/io.c`](../src/velo/core/io.c) (one platform-neutral registry over a
  POSIX `poll(2)` or Windows `WSAPoll` backend) plus the engine integration in
  [`src/velo/core/engine.c`](../src/velo/core/engine.c).
- **Worked task example:** the reader task in
  [`tests/integration/test_io_multiplexing.c`](../tests/integration/test_io_multiplexing.c).
- **Production use:** the socket tasks the C generator emits for velo
  programs ([`src/velo/lang/codegen_async_net.c`](../src/velo/lang/codegen_async_net.c))
  park on their listen/connection sockets this way.

## The model: readiness, not completion

A task that needs an fd calls **`VELO_TASK_IO_WAIT(self, fd, events)`**, which
registers `(fd, events, self)` on the scheduler currently running the task and
returns `VELO_TASK_STATUS_BLOCKED`. The task is now off every ready queue. The
engine `poll()`s the registry; when the fd is ready it sets the task `READY` and
re-queues it onto that scheduler. The woken task resumes and performs the actual
`read()`/`write()` **itself** — the wait reports *readiness*, it does not move
bytes.

`VELO_TASK_IO_WAIT` is a thin checked wrapper over the internal primitive
`velo__io_wait`: it first verifies `events` are covered by the I/O capabilities
the task declared in its `VELO_TASK_INFO` (`velo_task_io_allowed`) — a violation
warns and asserts in debug — then delegates. Declare the manifest as
`{name, access}` entries (`name` is for introspection; `access` is a bitwise-OR
of `VELO_IO_READ`/`VELO_IO_WRITE`):

```c
static const velo_task_io_t srv_io[] = {
    {"listen", VELO_IO_READ},
    {"client", VELO_IO_READ},
};
VELO_TASK_INFO(0, 1, 0, "shell-server", "...",
               .io = srv_io,
               .io_count = (uint16_t)(sizeof(srv_io) / sizeof(srv_io[0])));
```

Runtime internals that legitimately bypass the manifest call `velo__io_wait`
directly; task code should always go through the macro.

`events` is a bitwise-OR of `VELO_IO_READ` / `VELO_IO_WRITE`. `POLLHUP`/`POLLERR`
also wake the task, so the resumed `read()` observes EOF/errors normally.

Two consequences make this more than a convenience:

1. A task blocked on an fd no longer burns a scheduler slice per poll.
2. The engine treats a scheduler with pending IO as **not idle**
   (`velo_scheduler_has_io`), so an fd-blocked-but-otherwise-empty engine stays
   alive instead of exiting — a server task can block on a listen socket and the
   run loop will not terminate under it.

## Writing a task that waits on an fd

`VELO_TASK_IO_WAIT` is a tail-return from your `run_fn`; on wake the task is
re-entered in the `READY` state, so use the standard resume-label machinery to
continue past the wait. Minimal shape (full version in `test_io_multiplexing.c`):

```c
VELO_TASK_STATES_2(IO_START, IO_WAITED);

static velo_task_status_t
reader_run(velo_task_header_t *self)
{
    my_task_t *t = VELO_CONTAINER_OF(self, my_task_t, header);

    VELO_TASK_ENTRY_1(self, READY);     /* re-entered READY after the wake */
READY:
    VELO_TASK_READY_ENTER_2(self, IO_START, IO_WAITED);

IO_START_label:
    self->user_state = IO_WAITED;        /* resume point for after the wake */
    return VELO_TASK_IO_WAIT(self, t->fd, VELO_IO_READ);

IO_WAITED_label:
    t->n = read(t->fd, t->buf, sizeof t->buf);   /* fd is ready */
    VELO_TASK_SUCCEED(self);

terminate:
    return VELO_TASK_STATUS_SUCCESS;
}
```

Rules:

- Call `VELO_TASK_IO_WAIT` only from the task's own `run_fn`, on its scheduler's thread.
  The waiter registry is **single-owner** (only that scheduler's thread touches it),
  exactly like the mailbox — no lock, and no calling it from another thread.
- It registers on the *running* scheduler (`velo_scheduler_self()`),
  not the task's `task_id` home bits, so it is correct even before a task's home is
  assigned.
- On a bad fd, no running scheduler, or a full registry it raises the task exception
  and returns `VELO_TASK_STATUS_FAILURE` (sets `sched_state` to `FAILURE` too); tail-
  returning it lets the scheduler tear the task down normally.
- The registry holds **one reference** on the task while it is parked (the scheduler
  drops the pop reference on `BLOCKED`). It is released on wake or at
  `velo_scheduler_destroy`; you do not manage it.
- Adjustable bound: `VELO_CONFIG_MAX_IO_WAITERS` (per scheduler).

### Migrating a busy-poll site

The old shape — `int r = velo_ipc_poll_in(fd, 50); if (!r) YIELD;` — becomes a
non-blocking readiness gate plus a park:

```c
int r = velo_ipc_poll_in(fd, 0);     /* 0 = non-blocking check + error detect */
if (r < 0)  goto disconnect;
if (r == 0) return VELO_TASK_IO_WAIT(self, fd, VELO_IO_READ);   /* park, don't spin */
/* r > 0: the fd is ready — do the read/accept */
```

`shell_server.c` does exactly this for its accept and serve phases.

## Engine integration

`velo_engine_tick` drives it (see `engine.c`):

- **Per tick (non-blocking):** after running the slice it calls
  `velo_scheduler_io_poll(sched, 0)` when there are waiters, so a ready fd makes
  progress even while other tasks keep the queue busy.
- **When idle:** if the ready queue drains and there is pending IO, instead of the
  `cond_wait` deep sleep (which cannot wake on fd readiness) or exiting, the engine
  blocks in `velo_scheduler_io_poll(sched, -1)`. It parks QSBR-offline around the
  blocking poll — exactly like the `cond_wait` path — so a blocked core never freezes
  reclamation for cores still doing work.

`velo_scheduler_io_poll` builds a `pollfd` set from the waiters, polls, drains the
wakeup pipe (below), then re-queues every ready waiter (`READY` + `queue_task`,
balancing the parked reference) and compacts the registry. It returns the number of
tasks woken (`0` when only the wakeup pipe fired, `-1` on a `poll` error).

## Waking a blocking poll across cores (the wakeup self-pipe)

An indefinite `poll(-1)` would never see an event delivered by *another* thread —
a message sent to a `BLOCKED_RECEIVE` task on this core, work queued to it, or a
shutdown request — because those wake `cond_wait` sleepers via a condition
broadcast, and a poll-blocked core is not in `cond_wait`. So each scheduler owns a
**wakeup self-pipe** whose read end is in the poll set:

- `velo_scheduler_io_wakeup_signal(sched)` writes one byte to break the poll. It is
  thread-safe and called wherever work is published to a possibly-IO-parked
  scheduler, *after* the work is visible: `velo_scheduler_queue_task` (multicore),
  the cross-core branch of `velo_task_send`, and both shutdown requesters
  (`velo_engine_request_shutdown`, `velo_engine_request_global_shutdown` — the
  latter signals every scheduler).
- A wakeup-pipe break returns `woke == 0`; the engine loop falls through, re-runs
  `dispatch_inbound` (which drains the cross-core bus and re-queues the receiver) and
  the shutdown check, turning the break into `RUNNING` or `IDLE`.

**Lost-wakeup safety** is the standard self-pipe contract: the signaller publishes
the work *before* writing the pipe; the poller checks for work *before* polling and
drains the pipe *after*. A signal landing in between leaves a pending byte, so the
next `poll` returns immediately (the pipe is level-triggered). No hang, no missed
wakeup.

The pipe is created by `velo_scheduler_io_init` (from `velo_scheduler_create`) and
closed by `velo_scheduler_io_fini` (from `velo_scheduler_destroy`, which also drops
any still-parked waiter references). If pipe creation fails, IO degrades gracefully:
`velo_scheduler_io_poll` caps any timeout above `VELO_CONFIG_IO_POLL_TIMEOUT_MS`
(an indefinite one, and a pending timer's deadline too) so the loop re-checks for
work and shutdown periodically instead of hanging. The cap is the worst-case
latency of a cross-core enqueue to that scheduler: a finite timer deadline is
capped too, since nothing else breaks the poll (gitea #971).
On Windows the "pipe" is a loopback TCP pair, so a loopback-port shortage can
refuse it (WSAEADDRINUSE); creation is retried a few times (5 ms apart) before
degrading. The degraded mode runs end to end in the suite (gitea #501): the
`VELO_IO_WAKEUP_FORCE_FAIL` environment variable (a test seam) skips the pair,
and the `cores_http_nowake_2` / `cores_native_http_nowake_4` system rows run
the stdlib HTTP server across cores without one, VM, native and under wine.
They exercise the mode; the cap itself, timer deadline included, is pinned by
`test_io_pairless_poll_caps_timer_deadline` (`tests/integration/test_io_multiplexing.c`).

## Behaviour notes

- **Tradeoff:** a core blocked in `poll(-1)` does not opportunistically work-steal
  while parked — it wakes for its own fd, for work/messages routed *to* it, or for
  shutdown. This is not a deadlock (work queued elsewhere runs on its own core) and
  is the intended posture: a core waiting on IO prioritises its IO.
- **No-IO cores are unchanged:** a scheduler with no waiters still uses the
  `cond_wait` deep sleep; only has-IO cores take the poll path.
- **Regular files are always "ready":** `poll()` reports a regular-file fd
  readable immediately and a regular-fd `read()` never returns `EAGAIN`
  (`O_NONBLOCK` is a no-op for them), so a task waiting on a regular file never
  actually parks — it reads in one pass. The cooperative shape is still correct
  and load-bearing for pipes / sockets / FIFOs (and a future streaming
  `import`); see the cooperative file reader `include/velo/file.h`.
- **Windows (gitea #129 S1):** `io.c` is one platform-neutral registry over a
  backend; the Windows arm polls with `WSAPoll` and its wakeup is a
  `velo_ipc_pair` loopback socket pair. Only SOCKETs park there: a non-socket
  fd is refused at registration (`VELO_ERROR_INVALID_ARGUMENT`), and a socket
  closed underneath a parked task wakes it. See
  `docs/windows-networking-design.md`.
