<!-- SPDX-License-Identifier: CC-BY-4.0 -->
# Per-task stdin, stdout and stderr (gitea #909)

## Current state

Shipped: three stream slots per task, inherited by children, read by both
backends through `velo/task_stdio.h`; `pipe()` with backpressure, and with no
`pipe()` a write that waits in place; a stdin read beside a `spawn` latches
like a `pipe()` (*The choice*); a broken pipe
ends the writer, and a `main` ended that way exits 141; a subprocess inherits
the slots of the task that starts it; a module command runs as a pipeline stage
on its own thread (`velo/apps/module_stage.h`); the shell's pipes and redirects
are built on these (`docs/shell.md`); on Windows a pipe is a loopback socket with
the same rules (*Windows*). Open: the items under *Limits*.

## What a slot is

A descriptor belongs to the process, so a stage of an in-process pipeline
cannot `dup2`. A slot belongs to the task. It holds one of three things:

| Slot value | Where it comes from | `print` does |
|---|---|---|
| process default (NULL) | nothing was set | `fwrite` to `stdout`, as ever |
| a borrowed `FILE *` | a host: `velo_lang_set_print_stream` | `fwrite` to it |
| an owned descriptor | `set_stdout(f)` dups `f`'s fd | `write(2)`, non-blocking on a pipe |

The process default is process 0/1/2.

The table lives behind `velo_task_header_t.stdio`, NULL for a task with no
redirect. That costs 8 bytes per task (header 64 to 72 B): the header had no
spare bytes, and a side table would have cost a lookup at every print.

A child gets a COPY of the table in `velo_task_header_init`, the one place
every spawn passes. A slot set after a spawn does not reach that child, which
is what makes the shell's `set; spawn; restore` sequence correct.

A slot belongs to the task, and a call is no task. So a slot a callee sets stays
set in its caller, whether the callee parks or not, as it does on the VM, where
every call is a frame. A parking callee is natively a task of its own with a
copy of the table, so when the program names a setter, the call marks its future
(`velo_stdio_call_begin`), the callee hands its table to the cell at its end, a
fault or a cancel included (`velo_stdio_call_end`), and the caller takes it as it
wakes (`velo_stdio_call_return`).

The task's gut releases the table at exit, whoever still holds the header: that is what
delivers EOF to a reader and EPIPE to a writer when the last holder EXITS.

A task born outside any task inherits the thread's seed, the slot
`velo_lang_set_print_stream` writes when no task is running. `velo_task_drive`
hands a driven task the driver's table, since a synchronous drive runs inside
its driver.

## The choice: a park, behind a latch

The first step was a spike, on 3821 programs (the examples and every codegen
case), lifting the fence so that `print` counted as a park:

| | programs that emit native C |
|---|---|
| base | 3646 |
| `print` always a park, the walkers admit it | 2824 (822 lost) |

A helper that holds a park it never takes cost its caller 286 ns a call, against
an inlined direct call. Every transitive caller of a printing task turns into a
state machine. So `print` cannot be a park in every program.

Running each stage where blocking is allowed was the alternative. Its data path
is no cheaper (119 ns/line for two blocking threads against 70 ns/line for one
scheduler alternating non-blocking ends), the extern tier is fixed at boot and
defaults to 0, a pipeline longer than the tier deadlocks behind itself, and a
stage's spawned child would block an ordinary scheduler.

The answer is the bounded-channel precedent: a PROGRAM-WIDE LATCH. A program
that does not name `pipe` keeps its sync `print`. A program that does has every
`print`, `write` and File read as a park (`cg->native_has_pipe`,
`stmt_is_io_park`). No new suspension form exists: the park is an IO park on
the existing state machine, `VELO_LANG_CANCEL_PARK_PARKING_CALL` in the shared
plan, read by the VM's cancel chain and the native resume states alike.

The VM could decide at run time, but the plans are built from the latch
(`typecheck_defer.c`), so a park with no latch would stand at no cancel position.
It reads `program->has_pipe` as the C backend reads `native_has_pipe`.

The latch is `pipe`, plus a read of standard input beside a `spawn`
(`velo_lang_program_pipe_latched`, the one copy both backends read). A read that
waits in place stalls every task on its scheduler, which only matters when there
is another task, so a program that reads stdin and spawns nothing stays
unlatched. The predicate is a READ, not a mention: `read`, `readline` or
`lines` of S, or a `for` over S, where S is `stdin()` or a name the same
declaration binds to `stdin()` (`input()`'s minted helper is that shape). A
`stdin()` that is only revived, passed or returned does not latch, and a File
that reaches a callee as an argument is not followed: a read there waits in
place, and so does one under `with ... as f` or in a comprehension. Natively
the park hoist binds a read's `stdin()` operand (or a `for`'s) to a temp before
the read fills, so `stdin()` runs once, as on the VM: run twice, a `stdin()`
past its end of input would read its descriptor again. That rewrite is why the
alias rule is load-bearing: the re-check after the hoist must still see a read.
A Windows
CRT stdin is a blocking descriptor, so under the latch its read still waits in
place; the latch is decided in the front end and is the same on every host.

Naming `set_stdout` in the latch as well would have fixed a
full FIFO by parking, but every print is then a park, and `with open(p, "w") as
f: set_stdout(f); print(x)` is a top-level `with` holding one, which declines.
That is the ordinary way to redirect, and a program with no pipe has no reader of
its own to wait for. So with no latch `velo_lang_print_put` waits in place
(`velo_lang_print_put_park` is the latched write).

## How a statement parks

A write stages and drains. `print` renders once, writes what the fd takes, and
the rest pends on the task's table (`velo_stdio_write`, `velo_stdio_pend` for a
File). Natively the statement is the ordinary sync lowering followed by a drain
state (`emit_async_io_park`), so an argument never evaluates twice. The VM
re-runs `OP_PRINT`, which sees the pending write and drains instead of
rendering.

A read fills first: `velo_cg_fill` parks until the sync read behind it cannot
block. Its operands are named again, so they must re-read
(`chan_park_operand_ok`).

`set_stdin`, `set_stdout` and `set_stderr` take a File of their direction.
`stdout()` and `stderr()` return a File over the slot, so `set_stderr(stdout())`
is `2>&1` and the order of redirects means what it means in a shell. A File over
a default or `FILE *` slot writes through that `FILE *`, in order with `print`.

## Backpressure and a broken pipe

The bound is the kernel pipe's (64 KiB on Linux). A pipe is non-blocking, so a
full one is `EAGAIN` and a park.

A write that finds its reader gone ends the task as a cancellation does:
`velo_task_terminate_self`, then a yield, and the next dispatch is the terminate
path at the park the statement stood at. A sync-call child is a frame of its
caller, so the outermost caller ends too, through its own cancel chain. So armed
defers run, a Domain does not fault, and `await` of the writer reports a
cancelled child. `close` of a pipe makes one attempt at what is pending and drops
the rest; a task ending has no promise to keep, and waiting would stop the
scheduler. A cleanup's own print or write to a pipe it cannot reach is dropped the
same way on the VM. `SIGPIPE` is ignored
from the first `pipe()`, as the launcher does.

## A subprocess and a slot

A stream a subprocess does not capture is the slot of the task that starts it:
`velo_subprocess_start` reads the three slots and hands their descriptors to the
launcher, which is a separate process, so they go as SCM_RIGHTS (on Windows, in
process, `_get_osfhandle` and an inheritable duplicate, or a pump for a pipe: see
*Windows*). On POSIX no byte passes through velo, so the kernel's backpressure and EOF are the same on both sides of the
boundary: `yes | head` works with either side a command.

On POSIX a task's pipe slot is already a descriptor, so nothing here pumps. A pump would
add a buffer and a task per stream, and it would have to outlive the task that
started the command. The obstacle is `O_NONBLOCK`, which belongs to the open
file: a dup of the slot would give the child a stdout that says EAGAIN, and
clearing the flag would make the task's own writes block a scheduler. So the
child gets a second open of the same pipe, through `/proc/self/fd`, which shares
the pipe and nothing else (`velo_ipc_blocking_view`). A regular file is a plain
dup, because the offset must be shared: `2>&1` and a task's next `print` land
after the child's bytes. A borrowed `FILE *` goes as its `fileno`, flushed first;
one with no descriptor, a memory stream, is refused with
`VELO_ERROR_SUBPROCESS_NO_STREAM` rather than quietly writing to the process's
stdout. Where a second open does not exist (POSIX without Linux's `/proc`), a
non-blocking pipe slot is refused the same way.

The call that parks holds its slots, so the read end of a pipe a command reads
stays open in the caller until the call returns. That is a shell's parent, which
closes its copy; here the task ends or restores the slot.

## A broken pipe at the top of the program

`velo_task_terminate_self` names the task that ends, and when that is the entry
task the run ends with `VELO_EXIT_BROKEN_PIPE`, 141, and no fault line, read by
both drivers. A spawned child's broken pipe stays the child's. Since `velo` and
the driver ignore SIGPIPE, a `print` to a closed process stdout comes back as
EPIPE, and takes the same path.

Without the pipe latch a print is no park and no cancel position, on either
backend, so a broken pipe there takes the fault edge, whose defers do run, with
`VELO_LANG_FAULT_PIPE_CLOSED_NO_PARK`. The drivers read that fault as the same
end, 141 and quiet, whether `main` wrote or a joined child's report carries it:
a Domain with a worker printing to a closed stdout ends the program, as SIGPIPE
would have, while under the latch the same worker is a cancelled child and the
program goes on. The difference is deliberate: it falls out of keeping a plain
`print` plain, and a reachable `pipe()` anywhere in the program selects it. A fault raised first stays that fault, since a defer's own fault is
dropped, and a join prefers any other child's note to a broken pipe's (a cut
note that lost the phrase reports as an ordinary fault). A native unit with no fault latch has no edge, and nothing to clean up,
so it leaves by `_Exit(141)`. A library unit ignores it: the process is not its
to end.

## A module command as a stage

A shell stage that is an `--emit-module` command has no engine and, with no pipe
latch, a print that cannot park (`velo/apps/module_stage.h`). So it gets a thread
of its own where blocking is allowed, and blocking views of the host's
descriptors in its slots, through the seed a task inherits.

The stage's thread is not a scheduler, so a module that declares it suspends is
refused, by the rule and the message a synchronous command has. A module unit
always has the fault latch once it prints, so a stage whose reader goes ends at
its next write and reports 141. A line reader takes 4 KiB at a time and drops what
it consumed: greedy reads would have turned a stage into an unbounded buffer
whenever its writer kept pace, or its file was large.

## Windows

A CRT descriptor cannot park: it has no non-blocking mode, and `WSAPoll` takes
sockets alone. So `pipe()` there is `velo_ipc_pipe`, one `velo_ipc_pair` used one
way, parked on by the IO backend like any socket.

A descriptor is an `int` in a slot, a File, a stage's `stdio[3]` and a pending
write, and a socket and a CRT descriptor are two numberings that overlap. A second
field through all of those would be read at every one, so the int of a pipe end
has `VELO_IPC_PIPE_MARK` set, above any CRT descriptor and any socket handle in
use. `velo_ipc_*` and the IO backend strip it. Each CRT call asks
`velo_ipc_fd_is_pipe` first, in one small dispatch per file: a marked int reaching
`_write` is an invalid parameter, which UCRT makes fatal and wine does not.

| Rule | How a socket keeps it |
|---|---|
| bounded, a full pipe parks the writer | 32 KiB `SO_SNDBUF` and `SO_RCVBUF`, set before the connect, so the first window advertised is the small one, and an explicit send size turns off Windows' dynamic send buffering; a full socket is `WSAEWOULDBLOCK`, read as `EAGAIN`, and the same park |
| EOF at the last writer | `closesocket` of the last descriptor, each a `WSADuplicateSocket`; never `shutdown`, which would not wait for the others |
| a gone reader ends the writer | TCP takes one more write after a peer's FIN and loses it, so a write first peeks for that FIN (`ipc_pipe_reader`) and answers `EPIPE` |
| a write says as soon as it can | `TCP_NODELAY`, or a small print waits for the ack of the last |

A task's ends stay non-blocking, since `FIONBIO` is the socket's and no second
open exists. So a blocking view of one is only a dup, and a holder that cannot park
waits in place with `WSAPoll`, in `velo_lang_file_wait_readable` and `_writable`.
That is the path an unlatched print takes on POSIX at a full FIFO. A stage's thread
therefore needs nothing else, and a CRT `_pipe` handed to a stage still works.

A process cannot take a socket as a stream: a CRT in the child would `ReadFile` an
overlapped, non-blocking handle. So a task's pipe in a subprocess's slot gets the
pump a capture already has, a Win32 pipe to the child and a thread holding a dup
of the end. The child's bound is that pipe plus the pump's 4 KiB. The pump's dup
is why EOF still comes at the last writer: it closes when the child's end does. A
reader that goes fails the pump's write, which closes the Win32 pipe, and the child
meets `ERROR_NO_DATA`. No signal follows: a program that ignores a failed write
runs on, as any does on Windows. velo's own `print` heeds it, and reads the last
error as well as `errno`, because a CRT need not map that code to `EPIPE`
(`velo_stdio_write_broke`; wine's msvcrt says `EINVAL`). A regular file is no pipe end: the child gets an
inheritable duplicate of its handle, and so shares the offset. `_O_APPEND` lives
in the CRT, so an append open also seeks to the end, or a child writes over the
file.

A stdin pump would otherwise outlive its child, asleep on a socket the pipe's next
reader shares, and take that reader's bytes. So it asks after the child every 50 ms
and before each read, and a child that never started gets no pump. What a pump
took for a live child that then exits, up to 4 KiB, is lost, as bytes in a dead
reader's kernel buffer are.

A pipe's rules hold across a pump with three differences. `2>&1` into a task's pipe
is two Win32 pipes and two pumps, so a child's stdout and stderr keep their order
only within each. And `subprocess.call` returns at the child's exit, which does not
wait for its pump, so a task that writes to the same pipe next can land ahead of
the child's last bytes. And a stdin pump ends with the direct child, so a grandchild
the child leaves running meets EOF on that stream. A file has no pump and none of
these.

The stdin of a subprocess that captures it is also a `velo_ipc_pipe`, for the one
thing a pair cannot say. A pump's `WriteFile` can fail with the child still there.
A close cannot tell the writer that, so the pump writes one byte back
(`velo_ipc_pipe_fail`) and reads on to EOF, since a close over unread bytes is a
reset that may drop it. The writer's peek finds the byte and reports error 1507
rather than a closed peer. `ERROR_BROKEN_PIPE` and `ERROR_NO_DATA` are the child's
close.

The pumps and the watch threads are stopped before the process ends. `exit()` runs
the `atexit` handlers (last registered first), then the CRT's last flush of stdio,
then `ExitProcess`, which ends every other thread wherever it is: inside a Winsock
or CRT call, holding what that call holds. A program that returned while a pump sat
in a call could lose all it had printed and still exit 0 (#1613). So the first
spawn registers one handler, which first flushes stdio, so the output is out
whatever follows, and then stops every helper the launcher started, waiting at
most 500 ms for all of them. Each sees a stop flag at its next check: a pump's
socket waits, idle at a child's stdin or full at the program's side of a stream
nobody reads, are 50 ms steps (`CancelSynchronousIo` does not reach a Winsock
wait), and the watch threads wait on a stop event too. A `WriteFile` or
`ReadFile` a pump is blocked in, a write to a child that never reads above all,
is cancelled with `CancelSynchronousIo`, every helper in each 5 ms round, as a
cancel that lands between two calls cancels nothing and one helper the cancel
misses must not hold back the others. No helper starts after the stop. The
handlers registered before that first spawn, the CRT's flush and `ExitProcess`
then run with no helper mid-call. A stopped watch thread leaves the child's job
open, and the process's end closes it, which ends the child (`KILL_ON_JOB_CLOSE`);
a helper the bound misses is ended by `ExitProcess`. A stream a stop cut short
closes abortively: it is no EOF.
A runtime linked into a DLL would run its `atexit` at `DLL_PROCESS_DETACH`: at the
process's end the other threads are gone by then, and at a `FreeLibrary` a helper
cannot finish under the loader lock, which the bound turns into a 500 ms wait,
not a hang (no such build exists; plugins are POSIX-only).

Newlines on Windows have one rule: translation lives in text output alone, as in
Python, and belongs to whoever owns the process's streams. `velo` and an emitted
app own theirs: their entry point puts stdout and stderr in binary mode
(`velo_stdio_binary_streams`), so the CRT translates nothing, and from then on
`print` writes `\r\n` itself wherever its line goes, the stdout slot, a File and
a pipe alike (`velo_lang_print_text`), as do a diagnostic, a fault line and a
`--trace-gen` line (`velo_stdio_text_eol`). A host that embeds velo keeps its own
modes and gets `\n`, which its text-mode stream translates; so does a test
binary. `write` and a byte relay stay raw. A line
reader drops a `\r` before the `\n` (`velo_lang_file_line_len`), so a CRLF line
read and printed comes out CRLF once, never CR CR LF. A read by size stays bytes.
The tool's and the runtime's other messages, a report, an engine that fails to
start, a VM internal error, the CLI, the log, and the C shell's and C rows' text,
write through `velo/text_out.h`, whose `velo_text_printf` and kin say each `\n`
as `velo_stdio_text_eol()` does. The gate `text_eol` refuses a stdio text write
to stderr or stdout anywhere, and any in a file whose writes are messages. Bytes
that are data, link flags and a token dump, say `text-eol: data` on their line;
generated C, the `--dump-*` and query outputs, and JSON keep `\n`.
`test_console_render` reads a real console's screen back: every line at column
0 on the default console, and on one with VT on and no auto return, print and
fault lines at column 0 while a `write` of a bare LF keeps the column.
`test_console_render_lf_residue` asks the same of the `VELO_MEMSTATS` report on
that console, which now ends its lines as print does. Wine's console reads back but returns
the carriage in any mode, so there the VT cases skip, by a control the test
writes before any program runs.

A `FILE *` cannot sit on a pipe end, so a C row's text goes through
`velo_ipc_pipe_write_all`, and a reply stage's diagnostics wait in a temporary file
until the stage ends. That file, and a C row's text, come from
`velo_apps_stage_tmpfile`: `GetTempPath`, since msvcrt's `tmpfile()` takes the root
of the drive, which a user who is no administrator cannot write.

A send offers at most one side's buffer (`ipc_send_len`). Windows can take a
non-blocking stream send whole past `SO_SNDBUF`, so the bound would otherwise grow
with the largest write. A write is taken at most one buffer, 32 KiB, past it:
a capped send into a partly full buffer is still taken whole. Under wine a send of
64 KiB or more to a pipe end, with a process started meanwhile, lost the close's
FIN, so a program reading the pipe waited for an EOF that never came; 48 KiB and
below never did, and the cause inside wine was not seen. The 64 KiB bound in the
table is a Windows figure: under wine the Linux buffers behind the sockets hold
about 176 KiB.

What a Windows pipe costs against a kernel's: each `pipe()` is a TCP connection, so
it takes an ephemeral port and holds one in `TIME_WAIT` for a while after its
close, which bounds a sustained rate of new pipes. A write is two calls, the peek
and the send: about 24 us a line under wine. And a local firewall product that
intercepts loopback sits in its path.

## Limits

- A context that cannot park cannot wait for a pipe. On the VM, a generator body,
  a dunder sub-VM or a cancel-time cleanup (`no_park`) that meets a full pipe
  faults; suspending a generator is the new form #568 owns. Natively the same
  contexts write in place (`velo_cg_print_nopark`, `velo_cg_write_nopark`; the
  set is the shared `nopark_plan.h`, read by the wait classification, the gate
  and the emitters): a generator body, a `__str__` no source calls explicitly,
  and a `defer` written in a task body whose every exit is unreachable (the task
  ends only by a cancel or a fault). A print in a `defer` an ordinary exit can
  reach, in a `lambda`, and in any other dunder declines
  (`node_has_stray_pipe_io`; `emit_async_io_park` is the only lowering that
  allows a parking one, and every other reaches a `cg_fail`). A File that is no
  pipe and would block waits in place there, where the VM parks.
- Natively under the latch a File read parks only bound whole (`x = readline(f)`)
  or discarded. `print(readline(f))`, a read in a condition and `for line in f`
  decline; the VM runs them. A print whose argument awaits declines too.
- A top-level `with <file>` holding a park declines natively, with or without a
  pipe. Nested in a branch it lowers.
- A File moved into a spawned VM child stays in its minting pool, so such a pipe
  end needs its `close`. Slots and the Files a task mints over them close at task
  exit on both backends.
- A program with no `pipe()` does not park at a print or a write, on either
  backend, so a full FIFO from `open` is waited for in place and its scheduler
  waits with it. Nothing is lost, and a reader in another process or on another
  scheduler sees every byte. A reader on the same scheduler never runs: a
  program that reads its own FIFO needs `pipe()`, which makes these parks. A File
  read of a FIFO waits in place the same way, on both backends (`readline`,
  `read`, `for line in f`). The wait is no cancel position, so no `cancel`,
  Domain deadline or shutdown deadline reaches a task inside it.
- A detached child that faults at a broken pipe still reports its fault line:
  nothing joins it.
- A runtime fault line goes to the process stderr, not the slot. It is a
  diagnostic, like `velo_cgalloc_die`'s.
- `--trace-gen` writes through `velo_lang_print_stream`, so a descriptor slot
  leaves it on stdout.
