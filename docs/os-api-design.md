<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The process and OS API: census and a design (gitea #1537)

## Current state (2026-12-02): ALL RULED (DEC-OS-1..45, (a) except 29 = (b)); S0, S1, S6a, S2, S6 env table, S3 built

Status: every decision is ruled (a) except DEC-OS-29, ruled (b): add
`chdir` (5.1 records the rulings). Section 7 designs `chdir` through
SESSIONS (7.1) and POSIX signals on Windows (7.2), DEC-OS-32..43; where 4
and 5 say "no chdir" or "a process environment table", 7.1 rules, and 7.2
amends 4.2 and 4.3. DEC-OS-44 (a), ruled 2026-11-28: an `os.Session` value
is a struct over an id into a C registry, and `os.close_session(s)`
(idempotent) drops the value's reference, like sqlite3's `Db`. DEC-OS-45
(a), ruled 2026-11-28: under `--file-root` an absolute `chdir` or a `..`
above the root is 1402, never clamped (7.1). Temp files, permissions,
locking and mmap are `docs/file-api-design.md`'s; UDP is #1366.

What existed before (section 1): a graceful stop on INT/TERM/HUP,
subprocess `run call start wait`, `sys.getenv`, `path.is_windows()`.

The ruled design (section 4, amended by 7): a new `os` (#82); `signals`
grown to a `Signal` enum (HUP INT USR1 USR2 TERM) over the `Chan[int]`
mechanism, a taken TERM letting the program drain (reversing
`docs/async-terminate.md` section 11's "Only SIGINT", ruled);
`subprocess` with `cwd=`, `env=`/`clear_env=`/`unset_env=`,
`run_timeout=`, stream dispositions, `new_group=`, `File` streams, an
`Exit` sum, `terminate`/`kill`/`send_signal`/`pid`, `which`; the user
directories beside `path.home()`. All `@native` rows, both backends,
every wait parks.

Ruled in 7.1: an `os.Session` holds a cwd (a held directory
descriptor; an absolute path on Windows), the environment table and an
optional narrower root. `with Domain(session=s)` binds one, spawns inherit
it, the default session is built at startup. `os.chdir` changes the
current session's cwd; the process cwd and libc's `environ` are never
written after startup. Relative paths resolve through the session's
descriptor (`*at`). Children start in the session's cwd with its
environment. The shell's `cd`/`export` and #1449's state become sessions.

Ruled in 7.2: on Windows a velo parent signals a velo child
(TERM/HUP/INT/USR1/USR2) through unnamed events the launcher hands the
child, waited on by the child's existing stop-signal watcher thread;
a child that has not acknowledged its events (non-velo, or velo without
a watcher) gets Ctrl-Break in its group or the POSIX default action;
a job ended for signal n reports 128 + n.

Slice plan (section 6, amended in 7.4), BUILT: S0 subprocess on `@native`
rows (no libffi needed); S1 TERM as a channel (`Signal` has INT and TERM);
S6a sessions: S6a-1 `velo/session.h` (the cwd record, the default session,
the per-task binding copied at spawn, every `velo_file_*` path through it),
S6a-2 the `os` module over `velo/lang/oslang.h` (DEC-OS-44 (a): a Session is
an id), S6a-3 `with Domain(session=s)` (R153); S2 `cwd=`/`env=` (the
directory opened through the session at the call, 1403 there; the child's
environment from the session's table, 128 KiB; Windows joins `./tool`; R160);
S6's environment table (`session_env.c`: an immutable sorted record a change
swaps in, copied by `new_session`; `os.getenv`... and `sys.getenv`; R162);
S3 (R195): `Exit = Exited | Signaled | TimedOut` (DEC-1133-8 (a) moved
`Completed.status` onto it first), `wait`/`call` answer it, and `run`/`call`
take `run_timeout=`. The stop is a shutdown of the reply socket's write side:
the launcher (and the macOS relay) takes the EOF as the stop a close is and
still writes the status line, so the end is awaited (Windows: FD_CLOSE ends
the job). A sum or protocol ok half of `T ! E` now crosses a sync call and a
spawn's await natively (`eu_cname_buf_impl`), and a call returning a
handle-free struct or sum keeps nothing of a lent Socket field.
The shell's `cd` is a chdir of its session (#2199, `path.cwd_set` over
`velo_session_chdir_flags`), so its programs, redirects and opens follow it;
each subshell runs under a session of its own (a job shares its line's);
its `export` is still to come.
To come: S4 `File` streams; S5 terminate/kill/pid (#952); S6's identity,
platform, `cpu_count`, per-session roots and C path joins; S7 user
directories and `which`; S8 HUP/USR1/USR2 and the Windows signal events.

Next slice reads: section 4's part, section 7's part, its DECs, its row.
Evidence probes: `/var/tmp/velo-scratch/notes/osapi-probe/` (p1-p15).

## 1. Census: what exists today

### 1.1 Signals

| Signal | Today, both backends (evidence) |
|---|---|
| SIGINT (Ctrl-C) | A graceful global stop; or, while a channel takes it, the value 2 sent to that channel (`signals.interrupts()`, `src/velo/lang/stdlib/signals.velo:20-50`; rules in `docs/async-terminate.md` section 11). A Ctrl-C that finds every taking channel still holding the last one exits 130 at once. |
| SIGTERM | Always a stop (`include/velo/stop_signal.h`, `docs/async-terminate.md` section 10): TERMINATE to every task, defers and `terminate:` run, drain `VELO_CONFIG_STOP_SIGNAL_DRAIN_MS` 5000 ms (`include/velo/config.h:190`) or `--shutdown-deadline-ms`, a hard exit 500 ms after (`config.h:197`), status 143. A second signal exits at once. A program cannot take it. |
| SIGHUP | As SIGTERM, status 129. |
| The three, together | One handler table, `g_signals[] = {SIGINT, SIGTERM, SIGHUP}` (`src/velo/core/stop_signal.c:191`); a self-pipe and a watcher thread; `SA_RESTART`. Installed by the `velo` driver and the native `main` (`src/velo/main.c:725`, `:741`, `:785`; `src/velo/main_lang.c`; `tests/system/codegen_driver.c`), never by an embedder, `--emit-lib`, `--debug`, `--dap`. |
| Windows console events | `CTRL_C_EVENT` = INT, `CTRL_BREAK_EVENT` = TERM, `CTRL_CLOSE_EVENT` = HUP (`stop_signal.c:155-171`); `CTRL_LOGOFF_EVENT` and `CTRL_SHUTDOWN_EVENT` fall to `default: return FALSE`, the system's default. |
| SIGPIPE | Ignored process-wide (`src/velo/main.c:696`, and the lang file layer `src/velo/lang/file.c:974-975` when still default); a write to a gone reader is an error; a `print` to a gone stdout ends the run quietly with `VELO_EXIT_BROKEN_PIPE` 141 (`include/velo/task_stdio.h:187`, `include/velo/lang/faultmsg.h:633-641`). Open: #930 item 9 (a task `main` ended by a broken pipe exits 0). |
| SIGCHLD | Never seen by the program: the launcher, a separate process, reaps (`src/velo/core/launcher.c:844`, `:1649`); the runtime never calls `waitpid`. |
| SIGWINCH | Taken by the `term` module for its `Resize` event (`src/velo/lib/term.c:918-965`), from its reader's first start on (the handler is never restored) and only when the disposition was default. |
| SIGUSR1, SIGUSR2, SIGQUIT | Untouched: the OS default (terminate; core for QUIT), no defers. |
| `exit(code)` | A builtin (`src/velo/lang/native.c:2928`; `docs/lang/ref-02-diagnostics-error-warning-note.md:67`): the same global stop with the program's status. |

Pins: `tools/stop_signals.sh` (ctest `stop_signals`), the `stop_signals`
group of `tests/system/run_tests.py` (wine's Ctrl-C arm),
`tests/unit/test_stop_signal.c`, `tests/lang_cases/codegen/46_signals.velo`
(every block context, both backends), the SIGTERM rows of
`tools/tsan_cores.sh`.

### 1.2 Subprocess

| Call | Type | Notes (evidence) |
|---|---|---|
| `run(args, input="")` | `Completed ! IoError` | captures stdout and stderr, feeds `input`, serves all three streams at once (`subprocess.velo:194-234`) |
| `call(args)` | `int ! IoError` | the task's own streams (`:149`) |
| `start(args)` | `Process ! IoError` | `stdin stdout stderr` are `Socket`s (`:65-74`, `:128`) |
| `wait(p)` | `int ! IoError` | parks on the reply socket; once (`:142`) |
| `Completed.status` | `int` | (as of the census; since DEC-1133-8 an `Exit`) exit code, or the negative signal on POSIX (probe p9: `sh -c 'kill -TERM $$'` gives `-15`); #1133 asks for a sum |

- **No options.** Probe p2: `subprocess.run(["pwd"], cwd="/")` is
  `error: unexpected keyword argument 'cwd'`. No `env`, no `timeout`, no
  kill, no pid.
- **The C side has more than the module uses.** The launcher sends the
  child's working directory as a descriptor, today always the caller's
  `open(".")` (`src/velo/core/launcher.c:2272`; `fchdir` in the launcher,
  `:919`), and `velo_launcher_spawn_env` takes a whole environment
  (`include/velo/launcher.h`, Windows `launcher.c:600-640` builds a wide
  block). `velo_subprocess_env` (`include/velo/subprocess.h`) exposes it;
  its one caller is the shell (`src/velo/apps/shell_scope.c:730-748`).
  Windows passes `NULL` as the directory, the caller's
  (`launcher.c:565-568`).
- **A deadline already stops a command.** Probe p3/p13b: a `run` of
  `sleep 30` under `with Domain(200ms)` ends in 249 ms, and
  `sh -c 'sleep 377 & wait'` leaves no `sleep 377` (the tree stop; #927
  item 2 holds on Linux). But the awaiting task FAULTS ("awaited task
  failed"), also under `isolate=True` (probe p14): a program cannot answer
  "it timed out" as a value.
- **Streaming is chunks, not lines.** Probe p6: `start` + `sock_read`
  sees `a` then `b` as they come; there is no socket line reader, and a
  generator cannot park (#930 item 3, #568), so a lazy `lines(sock)` cannot
  be written in velo today.
- **The stop.** Closing the reply socket sends SIGTERM, then SIGKILL after
  `VELO_LAUNCHER_GRACE_MS` 2000 (`launcher.h`); the launcher follows parent
  links (/proc, sysctl on macOS) and is a subreaper on Linux; Windows puts
  each child in a job object (status 1, no grace). Children stay in the
  launcher's process group; `VELO_LAUNCHER_OWN_GROUP` exists for the
  shell's background jobs.
- **The reply** is one decimal line, then EOF; no pid (#952). The caller
  never writes to it: "readable means gone" (`launcher.c:806-811`).
- **Binding.** HOST-symbol `@extern` (`subprocess.velo:17-30`), so the VM
  needs libffi: the system rows skip without it
  (`tests/system/systest/cli.py:1028-1030`), the `#1476` class.
- **Native.** Probe p7: `return subprocess.call(...) !`, a fallible call in
  a loop, and `subprocess.call` in a `with Domain()` body all lower (parity
  ok): #927 item 1's shapes are no longer declines.
- **Sandbox.** Refused with `EACCES` under `--file-root`/`VELO_FILE_ROOT`
  (`src/velo/lib/subprocess.c:191-193`).
- **Consumers.** The loop board (`apps-velo/loopboard_box.velo:179`
  shells out to `tools/box_probe.sh`); the agents' tool runner (#1530) needs cwd, env, a timeout and streaming; the
  shell runs a program in the PROCESS cwd, not the session's
  (`docs/shell.md:725-726`),
  which `cwd=` fixes.

### 1.3 Environment and process identity

- `sys.getenv(name) -> str`: `""` for unset (`sys.velo:56-60`); one C
  call, `getenv` (`src/velo/lib/os_env.c:117-120`). On Windows the CRT's
  `getenv` answers in the ANSI code page, so a non-ASCII value is not
  UTF-8 (the file API's Windows (a), `docs/file-api-design.md` section 2).
- `sys.args() -> List[str]`, `main(args)`; `sys.has_library`.
- Probe p1: `OSAPI_EMPTY= velo p1.velo` prints `empty=[]` and
  `unset=[]` alike.
- No setenv, unsetenv, environ listing. The runtime writes the
  environment once, in a constructor before `main`
  (`src/velo/lang/tensoraccel.c:203`, `OPENBLAS_NUM_THREADS`), and the
  launcher swaps `environ` in its own single-threaded process
  (`launcher.c:974-977`). The shell keeps its variables in its own table and
  hands a child a whole environment (`shell_scope.c:358`, `:730-748`): the
  model section 4.4 generalises.
- The runtime reads its own knobs with libc `getenv`: `VELO_FILE_ROOT`
  once per process (`docs/file-root.md`), `VELO_FILE_NOWAIT` at every
  parked file read (`src/velo/core/file_nowait.c:38-40`). A libc `setenv`
  on one scheduler would race those reads on another.
- No `getpid`/`getppid` for a program (the daemon uses them in C,
  `src/velo/apps/daemon.c:1468`).
- No CPU count for a program. In C: `velo_thread_usable_cpus`
  (`src/velo/core/thread.h:176-188`; `thread.c:440-470`: the affinity
  mask on Linux, the process mask on Windows, nothing elsewhere) and one
  `sysconf(_SC_NPROCESSORS_ONLN)` in the daemon (`daemon.c:1616`). No
  cgroup `cpu.max` read anywhere. A `.velo` program runs on one scheduler
  unless `--cores` is given (`include/velo/cli_options.spec:65-70`), and
  cannot ask its own scheduler count.

### 1.4 Platform and user information

- `path.is_windows()` (`path.velo:37-38`), decided when the emitted C is
  compiled (the target), on the VM by the host. Nothing else: no OS name,
  arch, release, hostname, user name.
- `path.home()` is ruled (DEC-FILE-22 (a)) and planned in F6
  (`docs/file-api-design.md` section 7.7), not built.
- User directories exist only in C: the shell's history
  (`src/velo/apps/shell_history.c:88-89`, `XDG_STATE_HOME`, `%LOCALAPPDATA%`
  on Windows), the daemon's `XDG_RUNTIME_DIR`
  (`src/velo/apps/daemon_wire.c:156`).
  #1119 and #1530 want `$XDG_CONFIG_HOME/velo`
  (#1530).
- Temp directories: `fs.temp_dir` and kin (DEC-FILE-20, F6).

### 1.5 The shell's own process code (tool side, GPL)

`src/velo/apps/shell_host.c` holds what a program lacks: a Linux-numbered
signal table mapped to the host's (`:860-875`, #1243), `kill` of a pid
(`:913-947`; Windows: only 0, 9, 15 through `TerminateProcess`, exit code
128 + the signal), `kill(0, SIGCONT)` for job control. It is tool code
(`velo_apps`), never in an app; the runtime design below must not depend
on it, and the shell can later call the runtime's.

### 1.6 Platforms

- **Windows/MSVC.** The launcher's Windows arm is in-process
  `CreateProcessW` plus pump threads (`launcher.h`); `.bat`/`.cmd`
  refused; job objects. #1511 (1): seven subprocess cases print nothing on
  the VM under MSVC. Measured on the w-clone (S0, before and after the
  move off libffi): the binding is not the cause; each of the seven runs
  `sh`, which Windows does not have, so its first call is IoError 1901 and
  `main` fails before it prints. `cmd /c` runs on the same VM.
- **macOS** (#960, #1114): the tree walk is sysctl (#1239 closed);
  stdin to a child is not relayed (#1345); the shell maps signal numbers
  (#1243 closed). `velo_thread_usable_cpus` answers 0 there.
- **wine** runs the stop-signal Ctrl-C row; Ctrl-Break and the console
  close have not run under wine (#936 item 4).

### 1.7 Issues folded in

| Issue | What this design does with it |
|---|---|
| #936 | item 3 done (`interrupts()`); item 2 (back-edge poll) stays measured out; item 4 (Windows events) gets S8's wine/MSVC pins |
| #952 | S5: a pid on the reply, a signal request to the launcher |
| #927 | item 1 resolved (probe p7); item 2 resolved on Linux (probe p13b); item 4 (a stream failure read as EOF) is fixed by S4's `File` streams; item 5 (Windows job failure) already refuses the start (`launcher.h`); items 3, 6 unchanged |
| #1511 | (1) S0, measured on MSVC |
| #1133 | the subprocess item: S3's `Exit` sum |
| #960, #961 | the cgroup and affinity reads of S6 go behind the #960 seam; #961 is the test cage, unrelated |
| #930 | item 1 (a slot's descriptor to a child) holds; item 9 (broken-pipe status) is not changed here |
| #82 | founds `os` (DEC-OS-1) |
| #1119, #1530 | consumers of S2-S4 and S7 |
| #1366 | UDP, not designed here |

### 1.8 Probes

p1 env unset vs empty; p2 no `cwd=`; p3/p13b/p14 a deadline stops the
command and its grandchild but faults the awaiter; p6 chunk streaming; p7
#927's shapes lower; p8 a velo task cannot declare a `timeout` parameter
(`expected a parameter name but got KW_TIMEOUT`); p9 a signal death is
`-15`; p10/p12 a `Dict` parameter default works on both backends, a
`Dict[str, str] | None` match declines natively; p11 an empty-dict struct
field default (`env: Dict[str, str] = {}`) trips the checker's stamp audit
(`typecheck.c:2141`, an assertion: a bug, reported to main, not designed
around); p15 an optional `str` result and an enum with explicit values
lower (parity ok).

## 2. What is missing, ranked by how often a real program hits it

| # | Gap | Who hits it | Today |
|---|---|---|---|
| 1 | A program takes SIGTERM and drains (stop accepting, finish requests, flush) | every server under systemd, Docker, Kubernetes | the stop cancels at the next park; the program cannot choose the order |
| 2 | Subprocess `cwd=`, `env=`, timeout as a value, kill | build tools, test runners, #1530's tool runner, the shell | none at the module; a Domain deadline faults |
| 3 | A child's output line by line, as it comes | progress UIs, log followers, the agents' runner | chunked `sock_read` |
| 4 | Unset vs empty; environment listing; set/unset for the program and its children | config loaders, `env`-style tools | `""` for both; nothing else |
| 5 | CPU count (affinity- and container-aware) | `parallel for` sizing, worker pools, `--cores` choice | none |
| 6 | OS name/arch, hostname, pid | logs, pidfiles, portable tools | `path.is_windows()` |
| 7 | User config / cache / data / state directories | the agents' config, models (#1119), any CLI | C only |
| 8 | `which` | "skip if git is missing" | spawn and read 1901 |
| 9 | HUP reload, USR1/USR2 | daemons | HUP stops; USR kills |
| 10 | A pid on a Process and a real signal to it (#952) | the shell, supervisors | tree stop only |
| 11 | A process group / new session for a child | job control, daemons | the shell's bit only |

## 3. Lessons from other designs (brief)

- **Python** spreads this over `os` (environ, getpid, cpu_count,
  kill), `signal` (handlers that run arbitrary code between bytecodes),
  `subprocess` (Popen's 20 keyword options), `platform`, `shutil.which`,
  and none for user directories. What ages badly: handlers as callbacks
  (re-entrancy, only the main thread), `os.environ` writes going to libc
  `putenv`, `cpu_count()` ignoring affinity (`process_cpu_count` came in
  3.13), `env=None`/`env={}` meaning inherit/empty. What ages well:
  `run(..., timeout=)` raising with the partial output; `cwd=`.
- **Go** puts everything in `os` (Getenv, LookupEnv, Environ, Setenv,
  Getpid, Hostname, UserConfigDir/UserCacheDir/UserHomeDir, Exit),
  `os/exec` (Cmd with Dir, Env, Stdin/Stdout/Stderr, Cancel/WaitDelay,
  `LookPath`), `os/signal.Notify(ch, sigs...)` delivering to a channel.
  What ages well: signals as channel values; LookupEnv's (value, ok);
  `exec.CommandContext` tying a child to a cancellation. What ages badly:
  `os.Setenv` racing C code's `getenv` under cgo; `NumCPU` still ignores
  cgroup quotas (1.25 made only the default GOMAXPROCS cgroup-aware).
- **Rust**: `std::process::Command` builder (current_dir, env, env_remove,
  env_clear, stdin/stdout/stderr `Stdio::{inherit, piped, null}`),
  `ExitStatus` with `code()`/`signal()`, `available_parallelism()`
  (affinity and cgroup quota); `env::set_var` became `unsafe` in the 2024
  edition because it races C.
- What velo already has that they lack: the launcher (no fork of a big
  threaded process), the tree stop owned by a value, every wait a park,
  and signals as channel values (Go's shape, with velo's "deaf program is
  killable" rule).

## 4. The proposal

### 4.1 Shape

- **`os`** (new, #82): the environment, process identity, platform, the
  working directory, the CPU count. Free functions (R11), velo over
  private `@native` rows (the `sys`/`regex`/`datetime` precedent of #1474
  and #1476: both backends, no libffi, MSVC).
- **`signals`** (grown, R99): a `Signal` enum and a generic
  `catch`/`release` over the existing `Chan[int]` mechanism;
  `interrupts()`/`catch_interrupts`/`release_interrupts` stay as the INT
  forms.
- **`subprocess`** (grown, R98): keyword options on `run`/`call`/`start`,
  `File` streams, an `Exit` sum, `terminate`/`kill`/`send_signal`/`pid`,
  `which`.
- **`path`** (grown): the user directories beside `path.home()`
  (DEC-FILE-22).
- `sys` keeps `args` and `has_library`; `sys.getenv` stays (its `""`
  contract) and forwards to `os` (DEC-OS-1).

```python
# os (DEC-OS-1, -13..-20, -29)
os.getenv(name: str) -> str | None
os.environ() -> Dict[str, str]
os.setenv(name: str, value: str) -> None ! ValueError
os.unsetenv(name: str) -> None
os.getpid() -> int
os.getppid() -> int
os.getcwd() -> str ! IoError
os.chdir(p: str) -> None ! IoError    # DEC-OS-29 ruled (b); section 7.1
os.current_session() -> Session       # sessions, section 7.1
os.new_session(cwd="", env={}, clear_env=False, unset_env=[],
               root="") -> Session ! IoError
# with Domain(session=s): ...         # binds s (7.1)
os.cpu_count() -> int
os.scheduler_count() -> int
os.platform() -> Platform          # enum LINUX, MACOS, WINDOWS, OTHER
os.arch() -> Arch                  # enum X86_64, AARCH64, OTHER
os.platform_release() -> str
os.hostname() -> str ! IoError
os.username() -> str ! IoError
# signals (DEC-OS-2..-8)
enum Signal: HUP = 1, INT = 2, USR1 = 10, USR2 = 12, TERM = 15
signals.catch(ch: Chan[int], sig: Signal) -> bool
signals.release(ch: Chan[int], sig: Signal) -> None
signals.channel(sig: Signal) -> Chan[int]
# subprocess (DEC-OS-9..-12, -22..-28)
subprocess.run(args, input="", cwd="", env={}, clear_env=False,
               unset_env=[], run_timeout=0) -> Completed ! IoError
subprocess.call(args, cwd=..., env=..., clear_env=..., unset_env=...,
                run_timeout=0) -> Exit ! IoError
subprocess.start(args, cwd=..., env=..., clear_env=..., unset_env=...,
                 stdin=Stream.PIPE, stdout=Stream.PIPE,
                 stderr=Stream.PIPE, new_group=False) -> Process ! IoError
subprocess.wait(p: Process) -> Exit ! IoError
subprocess.terminate(p: Process) -> None ! IoError
subprocess.kill(p: Process) -> None ! IoError
subprocess.send_signal(p: Process, sig: int) -> None ! IoError
subprocess.pid(p: Process) -> int
subprocess.which(name: str) -> str ! IoError
type Exit = Exited | Signaled | TimedOut
struct Completed: status: Exit; stdout: str; stderr: str
struct Process: stdin: File; stdout: File; stderr: File; ...
enum Stream: INHERIT, PIPE, NULL, STDOUT
# path (DEC-OS-21)
path.config_dir() -> str ! IoError
path.cache_dir() -> str ! IoError
path.data_dir() -> str ! IoError
path.state_dir() -> str ! IoError
```

The `call` and `wait` result changes from `int` to `Exit`: DEC-OS-11
weighs that against keeping `int` (section 4.9).

### 4.2 Signals (DEC-OS-2..-8)

**The channel, generalised.** `signals.catch(ch, Signal.TERM)` makes `ch`
take SIGTERM exactly as `catch_interrupts(ch)` makes it take SIGINT: the
value sent is `int(sig)`, the Linux number on every host (the
`VELO_STOP_SIGNAL_*` numbers already are; macOS's USR1 30 and USR2 31 map
to 10 and 12, as the shell's table does, `shell_host.c:860-875`).
`signals.channel(sig)` is `interrupts()`'s twin. One channel may take
several signals. `Chan[int]` and not `Chan[Signal]`: an enum element
is admitted (#1333), so `Chan[Signal]` is a widening (DEC-OS-3).

**The mechanism** stays section 10's: one handler writing one byte per
signal to the self-pipe, the watcher thread offering it to the listeners
under the listeners' lock and `g_engine_lock`, `velo_chan_send_raw`. Three
changes. (1) The listener table is keyed by signal
(`velo_stop_signal_listen(chan, signo)`; today's call is the INT form).
(2) USR1 and USR2 get a handler only while a channel takes them, and give
the default back when the last is released, so an uncaught USR1 keeps the
OS default (DEC-OS-7). (3) `velo_stop_signal_listening` (the keep-alive
that keeps an idle engine waiting for the watcher) holds for any listener.

**This reverses a recorded rule.** `docs/async-terminate.md` section 11
says "Only SIGINT. SIGTERM and SIGHUP stay stops", because SIGTERM is how
a supervisor or `kill` ends a program (also `stop_signal.h:51-52` and the
`interrupts()` docstring, `signals.velo:38-39`). The answer: a supervisor
sends SIGTERM to ASK for a stop and holds SIGKILL for the end, so a server
that drains before it goes is what the supervisor wants, and the rules
below keep a program that does not answer stoppable (an unread TERM is the
default stop; SIGKILL is never catchable). DEC-OS-5 (a) and DEC-OS-6 (a)
reverse section 11 for TERM and HUP only if the user rules so; S1 then
updates section 11, `stop_signal.h` and the docstring.

**A taken SIGTERM (DEC-OS-5 (a)).** The first SIGTERM goes to the channel
and stops nothing. The program drains in its own order (an HTTP server's
`stop` and `drain_timeout`, R60; a queue consumer's last ack) and ends by
returning from `main` or `exit(n)`. A SIGTERM that finds every taking
channel still holding the last one is the DEFAULT STOP (TERMINATE, defers,
the drain budget, 143), not an instant exit: TERM means "stop gracefully",
and a deaf program still gets its defers. The instant exit stays reserved
for a signal during a stop already under way (section 10's second signal).
No runtime timer bounds a taken TERM: the supervisor that sent it has its
own (systemd `TimeoutStopSec`, Kubernetes `terminationGracePeriodSeconds`,
Docker `--stop-timeout`) and follows with SIGKILL; a velo timer would only
guess shorter or longer than that. A program that wants its own bound
writes `with Domain(25s)` around its drain.

**HUP (DEC-OS-6).** Catchable on the same terms (a config reload is the
classic use). Windows' console close counts as HUP and is catchable, but
the system ends the process about 5 s after the event whatever is done
(`stop_signal.h`); documented as "at most 5 s".

**What is not catchable (DEC-OS-4).** CHLD (the launcher owns children;
the program never forks), PIPE (ignored by policy; writes answer errors),
WINCH (the `term` module's `Resize`), QUIT (the core-dump escape),
KILL/STOP (cannot be). They are not `Signal` members, so a request for one
cannot be written.

**Windows (DEC-OS-8).** INT, TERM, HUP as today. USR1/USR2 do not exist:
`catch` answers False (amended by 7.2: True when the process holds signal
events, that is a velo parent started it and its watcher runs).
`CTRL_SHUTDOWN_EVENT` and `CTRL_LOGOFF_EVENT` stay out of scope. Microsoft
documents that a console process that loads `user32.dll` or `gdi32.dll` gets
no console handler call for either, and the Windows TLS link already pulls
both in (`src/CMakeLists.txt:208`, `:216`), as S7's Known Folders (shell32)
would. And a handler that returns for SHUTDOWN ends the process, as for
CLOSE, so it would need CLOSE's `Sleep(INFINITE)` arm
(`stop_signal.c:165-167`), not TERM's immediate return (`:161-163`). The
real route for a velo service is an SCM control handler
(`SERVICE_CONTROL_STOP`/`_SHUTDOWN`) or a hidden window that gets
`WM_QUERYENDSESSION`/`WM_ENDSESSION`, a service-hosting design of its own.

**Embedders.** Unchanged: with no stop-signal arrangement installed
`catch` answers False and takes nothing.

### 4.3 Subprocess (DEC-OS-9..-12, -22..-28)

**Options are keywords** on `run`, `call` and `start` (DEC-OS-9 (a)), each
with a default meaning "as today", so every existing call keeps its
meaning:

- `cwd: str = ""`: the child's working directory; `""` is the caller's
  process cwd. The CALLER opens it (`LAUNCHER_CWD_FLAGS`, which is
  `O_PATH | O_DIRECTORY` on Linux and `O_RDONLY` elsewhere,
  `launcher.c:786-789`, plus `O_DIRECTORY`; on macOS `O_RDONLY` fails on an
  execute-only directory, as the launcher's own open does today; relative to
  the process cwd) and sends that descriptor where it sends `open(".")` today
  (`launcher.c:2272`), so a missing or non-directory `cwd` is an `IoError`
  from `start`/`run`/`call` with the `fs` error code (1403 NOT_FOUND, 1406
  NOT_DIR), not a mystery at `wait`. Windows: `lpCurrentDirectory`, the
  path converted from UTF-8 (DEC-OS-28).
  A relative program name differs by platform today: POSIX `fchdir`s before
  `posix_spawnp` (`launcher.c:919`), so `./tool` resolves against `cwd`;
  `CreateProcessW` with no application name searches the PARENT's
  directory and current directory, not `lpCurrentDirectory`. S2 resolves a
  program name containing a separator against `cwd` on Windows too, so the
  rule is one: a name with a separator is relative to `cwd`, a bare name is
  searched on PATH (DEC-OS-28).
- `env: Dict[str, str] = {}`, `clear_env: bool = False`,
  `unset_env: List[str] = []`: the child's environment is the program's
  (section 4.4's table, not the launcher's startup copy), minus
  `unset_env`, plus `env`; `clear_env=True` starts from empty (DEC-OS-12).
  Sent only when something differs: a spawn whose `env`/`unset_env`/
  `clear_env` are the defaults and whose program never changed its table
  passes a `NULL` environment (inherit), as every spawn does today (POSIX;
  on Windows always a block, 7.2). A sent
  environment counts against the launcher's limits, shared with argv
  (`VELO_LAUNCHER_MAX_ARGV_BYTES` 65000 bytes, `MAX_ARGS` 4096 entries,
  `launcher.c:90-92`, `:2235-2246`), and CI environments can pass 64 KB, so
  S2 raises or chunks that limit for the environment and pins a spawn
  with a large changed environment.
- `run_timeout: int = 0` on `run` and `call` (milliseconds, a duration
  literal reads best; 0 = none; since gitea #1976 `int | None = None`, 0 and
  negative fault, R210): at expiry the command is stopped as a dropped
  `Process` is (TERM,
  the grace, KILL; the job on Windows), its end is awaited, and `run`
  answers `Completed` with `status = TimedOut()` and what was captured;
  `call` answers `TimedOut()`. A value, because a Domain deadline already
  covers "cancel me" and faults the awaiter (probe p14). Not `timeout=`:
  `timeout` is a hard keyword a velo task cannot declare (probe p8); every
  `timeout=` today is a builtin kwarg let through `parse_call_arg`, and R52
  and R60 already give a declared module parameter a name for what it bounds
  (`read_timeout`, `drain_timeout`), the shape `run_timeout` takes
  (DEC-OS-10).
- `stdin=`, `stdout=`, `stderr=` on `start` (DEC-OS-27): a
  `subprocess.Stream`: `INHERIT` (the task's slot, as `call` does), `PIPE`
  (a `File` on the Process), `NULL` (the null device), and for `stderr`
  `STDOUT` (2>&1 into the same pipe). `run` is `PIPE` for all three, `call`
  `INHERIT`.
- `new_group: bool = False` on `start` (DEC-OS-25): the child leads a
  process group of its own (`VELO_LAUNCHER_OWN_GROUP`; Windows
  `CREATE_NEW_PROCESS_GROUP`), so a terminal's Ctrl-C does not reach it and
  `send_signal` reaches its whole group.

**Streams are Files (DEC-OS-26 (a)).** `Process.stdin/stdout/stderr`
become `File`s over the same pipe ends. A velo pipe `File` already parks on
both platforms (a loopback socket on Windows, `docs/task-stdio-design.md`
section *Windows*), so `readline(p.stdout)`, `for line in p.stdout`,
`write(p.stdin, s)` and `print(..., file=p.stdin)` work and park, with no
socket line reader and no generator that would need to park. A read error
is a fault or `! IoError` as for any `File`, never EOF, which closes #927
item 4. The module's internals (`_feed`, `_drain`) move to the same Files.
Two pieces S4 adds. (1) A builtin that wraps a spawn-table descriptor as a
`File`, the counterpart of `subprocess_socket` (R98; still never an fd from
a program, C16). (2) On Windows the caller's stdout and stderr ends are
made with `velo_ipc_pair`, plain sockets without `VELO_IPC_PIPE_MARK`;
only stdin uses `velo_ipc_pipe` (`launcher.c:636-650`). A CRT call
dispatches on `velo_ipc_fd_is_pipe`, and an unmarked socket reaching `_read`
is an invalid parameter, fatal under UCRT (`docs/task-stdio-design.md`
*Windows*). So S4 mints those ends as marked pipe ends (`velo_ipc_pipe`),
which also gives them its FIN-peek EPIPE rule.
An unused stream is `close`d by the program or by the Process's end.

**The `Exit` sum (DEC-OS-11).** `struct Exited: code: int`,
`struct Signaled: signal: int` (the Linux number, POSIX only),
`struct TimedOut` (fields none), `type Exit = Exited | Signaled | TimedOut`.
`Completed.status` is the `Exit` (DEC-1133-8 (a) supersedes the plan
that kept `status: int` through 0.2.0 beside an `exit` field; built
2026-12-01; `TimedOut` and `wait`/`call` built in S3). A Windows NTSTATUS stays `Exited(code)`, with
`STATUS_CONTROL_C_EXIT` read as `Exited(130)` as today, EXCEPT where the
program's own watch thread caused the end (section 7.2 amends this:
`Signaled(n)` for a job ended or a signal sent by the program).

**Signals to a child (DEC-OS-23, -24, #952).** `send_signal` takes an
`int`, not a `Signal`: it may send any host signal (STOP, CONT, KILL), not
only the catchable set the enum names.
- The reply gains the pid: `pid <n>\n` before the status line (the launcher
  knows it after `posix_spawn`; Windows `GetProcessId`). `subprocess.pid(p)`
  answers it; 0 before the launcher has said (a `start` whose spawn failed).
- A request goes the other way on the same reply socket: the caller writes
  `k<signo>\n`; the launcher, which today reads only "readable means stop"
  (since S3 a shutdown of the caller's write side is a stop that still gets
  the status line, the `run_timeout` stop), parses requests until EOF. `terminate(p)` = TERM to the child (its group
  with `new_group`); `kill(p)` = KILL to the tree the stop finds, at once;
  `send_signal(p, sig)` = that number to the child (its group with
  `new_group`), POSIX only, the Linux numbering mapped to the host.
- Windows: `terminate` sends `CTRL_BREAK_EVENT` to a `new_group` child (the
  only console signal that can be aimed), else ends the job; `kill` ends the
  job; `send_signal` answers an `IoError` (EINVAL) for anything but
  TERM/KILL, as `shell_host.c:919-921` does.
- After any of these, `wait` reports the outcome as usual; a request after
  the child has ended is a no-op.
- No raw-pid `os.kill` (DEC-OS-23 (a)): a program signals what it started,
  through the value that owns it.

**`which` (DEC-OS-22).** `subprocess.which(name) -> str ! IoError`: the
absolute path the launcher would run, searched on the program's PATH
(section 4.4's table); Windows adds `PATHEXT` but never `.bat`/`.cmd`
(they are refused to start). A miss is 1901 (`_NOT_FOUND`); under
`--file-root` 1402 (SANDBOX).

**Binding (DEC-OS-31).** S0 moves the module's five `@extern`s to `@native`
rows over `velo/subprocess.h`, as #1476 moved `sys` and `secrets`; the new
calls are rows from the start.

### 4.4 The environment (DEC-OS-12..-15)

**The table.** (With sessions, 7.1, this is the DEFAULT session's
table, and `getenv`/`setenv`/`environ` act on the current session's.)
At startup, before any scheduler thread (where
`velo_os_set_args` runs), the runtime copies `environ` into a velo-owned
table: names to values, an immutable sorted snapshot a change rebuilds and
swaps in (S6 built it copy-on-write, so a reader holds no lock). `os.getenv`,
`os.environ`, `os.setenv`, `os.unsetenv` and every child's environment read
or write only that table. libc's `environ` is never written after the
threads start (DEC-OS-13 (a)), which is the only way `setenv` is safe
here: glibc's `setenv` may move the array under a `getenv` on another
scheduler or inside a C library (`getaddrinfo`, `localtime`'s `TZ`), the
crash class that made Rust's `set_var` `unsafe`.

What follows, documented:
- A C library reached by `@extern` sees the environment the process
  started with, not the program's changes.
- The runtime's own knobs (`VELO_FILE_ROOT`, `VELO_FILE_NOWAIT`, ...) keep
  reading libc's startup environment, so `os.setenv("VELO_FILE_ROOT", "")`
  cannot widen a sandbox, and a per-call `getenv` like `VELO_FILE_NOWAIT`'s
  never meets a moving array.
- Windows: the table is filled from `GetEnvironmentStringsW`, converted to
  UTF-8, names compared case-insensitively (the platform's rule), and a
  child's block is built from it (`launcher_env_block` already converts).
  This also fixes `getenv`'s ANSI-code-page answer for non-ASCII values.

**Unset vs empty (DEC-OS-14 (a)).** `os.getenv(name) -> str | None`:
`None` for unset, `""` for set-and-empty (probe p15: an optional `str`
lowers on both backends). `sys.getenv` keeps its `""` contract.

**Listing (DEC-OS-15 (a)).** `os.environ() -> Dict[str, str]`, a snapshot,
filled in name order so iteration is the same on every platform and
backend.

**Setting.** `os.setenv(name, value)` fails `ValueError` for a name that is
empty or holds `=` or NUL, or a value holding NUL. `os.unsetenv(name)`
removes; unsetting what is unset does nothing.

### 4.5 Identity, platform, CPU count, user directories (DEC-OS-16..-21)

- `os.getpid()`, `os.getppid()`: POSIX calls; Windows
  `GetCurrentProcessId` and the parent from a Toolhelp snapshot (which may
  name a process that has since exited and whose id was reused: documented).
  The launcher is the PARENT of a velo program's children, not the program.
- `os.cpu_count()` (DEC-OS-17 (a)): the CPUs this process may use. Linux:
  the affinity mask (`velo_thread_usable_cpus`), capped by a cgroup v2
  `cpu.max` quota rounded up (`ceil(quota / period)`) when one is set;
  macOS `hw.activecpu`; Windows active processors across all groups
  (`GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)`), capped by the process
  and group affinity (`start /affinity`) and by a job's hard CPU rate when
  one is set. At least 1. Read once at the first call:
  a container's quota does not change under a running program in practice,
  and #960's seam holds the reads.
- `os.scheduler_count()` (DEC-OS-18 (a)): how many schedulers this run has
  (`--cores`), what a program sizes its own fan-out by.
- `os.platform()`, `os.arch()` (DEC-OS-19 (a)): enums, decided as
  `path.is_windows()` is (the target on the C backend, the host on the VM,
  which agree for a program run where it was built). `platform_release()`:
  `uname` release, Windows `RtlGetVersion` as `"10.0.26100"`.
- `os.hostname()`, `os.username()` (DEC-OS-20): `gethostname`,
  `GetComputerNameExW(ComputerNameDnsHostname)`; `getpwuid_r(geteuid())`
  then `$USER`, `GetUserNameW`. `IoError` on failure, never `""`.
- `os.getcwd() -> str ! IoError`. (As proposed: read only, no `chdir`.
  RULED otherwise: DEC-OS-29 (b) adds `os.chdir`, designed in 7.1.)
- User directories (DEC-OS-21 (a)) in `path`, beside `home()`:

| | Linux/BSD | macOS | Windows |
|---|---|---|---|
| `config_dir` | `$XDG_CONFIG_HOME`, else `~/.config` | `~/Library/Application Support` | `FOLDERID_RoamingAppData` |
| `cache_dir` | `$XDG_CACHE_HOME`, else `~/.cache` | `~/Library/Caches` | `FOLDERID_LocalAppData` |
| `data_dir` | `$XDG_DATA_HOME`, else `~/.local/share` | `~/Library/Application Support` | `FOLDERID_RoamingAppData` |
| `state_dir` | `$XDG_STATE_HOME`, else `~/.local/state` | `~/Library/Application Support` | `FOLDERID_LocalAppData` |

  An XDG variable that is set but relative is ignored (the spec's rule).
  Each answers the base; the program appends its own name
  (`path.config_dir() / "velo"`, the `shell_history.c` precedent). A home
  that cannot be found is an `IoError` (kind `NOT_FOUND`). Nothing is
  created. `XDG_RUNTIME_DIR` is left out (no consumer outside the daemon).

### 4.6 The sandbox (`--file-root`; DEC-OS-30)

A sandboxed program gets: the environment (read and its own table's
writes, which reach nothing outside: no child can start and the runtime's
knobs were read at startup), identity, platform, CPU count, signal
channels. It does not get: a child (unchanged, EACCES), `which` (it probes
the filesystem outside the root: 1402), the user directories (1402 unless
the directory lies inside the root, as DEC-FILE-20 rules `temp_dir`),
`getcwd` answers the root-relative view (the root prints as `/`), never
the host path; `chdir` moves only that view, inside the root (7.1).

### 4.7 Windows and macOS arms

Every new row has a Windows arm in the same slice and a w-clone MSVC proof
(the #1481 rule); macOS arms ride #960's seam files (no new `#ifdef
__APPLE__` outside them). The Windows specifics are stated where they
arise: console events (4.2), `CREATE_NEW_PROCESS_GROUP` and Ctrl-Break
(4.3), the wide environment (4.4), Toolhelp's parent, processor groups,
Known Folders (4.5).

### 4.8 Fault or value (normative)

Anything the outside world decides answers `T ! E`: a spawn, a `cwd` that
is not there, a signal request the launcher refuses, `hostname`,
`username`, `getcwd`, the user directories, `which`. A programmer error is
a fault: a `Signal` outside the enum cannot be written; a negative
`timeout` faults (as a negative `Domain` budget does). A timeout is a value
(`TimedOut`). `os.getpid`, `cpu_count`, `scheduler_count`, `platform`,
`arch` cannot fail.

### 4.9 Compatibility

- `sys.getenv`, `sys.args`, `signals.interrupts`/`catch_interrupts`/
  `release_interrupts` unchanged.
- `subprocess.run(args, input)` keeps its meaning; `Completed.status`
  is an `Exit` (DEC-1133-8 supersedes keeping the `int` beside an `exit`
  field).
- Breaking, each named by a DEC: `Process`'s streams become `File`
  (DEC-OS-26; in-tree users of the `Socket` streams:
  `tests/lang_cases/codegen/44_subprocess.velo`,
  `tests/system/scripts/stop_tree.velo`, `stop_tree_group.velo`,
  `stream_exit_fault.velo`, `subprocess_write_fault.velo`, and the docs,
  rewritten in the same slice; `examples/` has none); `wait` and `call`
  return `Exit` (DEC-OS-11; users of the `int`:
  `tests/system/scripts/cores_stages.velo`, `stop_tree.velo`,
  `stop_tree_group.velo`; a caller doing arithmetic on it matches
  instead).
- A SIGTERM a program does not take is the stop it is today.

## 5. Decisions for the user

### 5.1 Rulings (user, 2026-11-27)

DEC-OS-1..31 ruled as recommended, (a), EXCEPT DEC-OS-29, ruled (b): add
`chdir` (designed in section 7.1). So, in particular: `os` is founded
(DEC-OS-1); a taken SIGTERM drains and reverses
`docs/async-terminate.md` section 11's "Only SIGINT" for TERM and HUP
(DEC-OS-5, -6); the timeout is `run_timeout=` (DEC-OS-10); the child
environment extends the program's table (DEC-OS-12, -13); `Process`'s
streams become `File`s (DEC-OS-26); Windows shutdown and logoff stay out of
scope (DEC-OS-8). DEC-OS-32..43 (section 7.3) were ruled (a) afterwards
(user, relayed 2026-11-28):
sessions and `chdir` (32..39), POSIX signals on Windows (40..43).

### 5.2 The decisions as put

Each: options, **recommendation**, reason. Names are checked against
`docs/lang/naming.md`: R3 snake_case and borrowed spellings, R4 ALL_CAPS
members, R5 predicates, R9 modules, R10 keywords, R11 free functions,
R52/R53/R60 for declared two-word parameters (`read_timeout`,
`keep_alive`, `drain_timeout`; here `clear_env`, `unset_env`, `new_group`,
`run_timeout`), R98 `subprocess`, R99 `signals`.

- **DEC-OS-1: where the environment, identity and platform live.** (a) a
  new `os` (#82), `sys` keeping `args` and `has_library` and its `getenv`
  forwarding to the table; (b) grow `sys`; (c) `env` for the environment
  plus `platform` for the rest. **(a)**: one home, the Go and Rust shape;
  #82 and DEC-FILE-1's reasoning already reserve `os` for exactly this;
  `sys` stays "the program as it was run".
- **DEC-OS-2: the signal API shape.** (a) a generic
  `signals.catch(ch, sig)` / `release(ch, sig)` / `channel(sig)` over a
  `Signal` enum, the INT forms kept; (b) a family per signal
  (`terminations()`, `hangups()`); (c) callbacks. **(a)**: one mechanism
  and one rule set; Go's `signal.Notify` shape; callbacks are what made
  Python's handlers fragile.
- **DEC-OS-3: the channel's element.** (a) `Chan[int]` carrying
  `int(sig)`, the Linux number on every host, widened to `Chan[Signal]`
  once #1333 admits enum elements; (b) wait for #1333 and ship
  `Chan[Signal]` only. **(a)**: nothing waits on #1333, and the values
  already mean the same on every platform (R99).
- **DEC-OS-4: the catchable set.** (a) `HUP INT USR1 USR2 TERM`; (b) also
  `QUIT` and `WINCH`. **(a)**: QUIT is the core-dump escape, WINCH is
  `term`'s; CHLD/PIPE are runtime policy; KILL/STOP cannot be caught.
- **DEC-OS-5: what a taken SIGTERM means.** (a) the first goes to the
  channel; a TERM finding every channel still holding the last is the
  default graceful stop; no runtime timer; (b) Ctrl-C's rule (an unread one
  exits 143 at once, no defers); (c) a taken TERM starts the shutdown
  budget, after which the stop runs anyway. (a) and (c) reverse
  `docs/async-terminate.md` section 11's "Only SIGINT" (4.2 answers its
  reason). **(a)**: TERM asks for
  grace, so even a deaf program's defers run; the sender (systemd,
  Kubernetes, Docker) holds the real bound and follows with SIGKILL.
- **DEC-OS-6: HUP.** (a) catchable on TERM's terms, the Windows close
  catchable with its 5 s limit documented; (b) HUP always a stop. **(a)**:
  reload on HUP is the daemon convention.
- **DEC-OS-7: an uncaught USR1/USR2.** (a) the OS default (terminate, no
  defers): a handler only while caught; (b) a velo stop; (c) ignored.
  **(a)**: what every other runtime does; a stray `kill -USR1` should not
  silently do nothing, and making it a stop would change a default the
  program did not ask about.
- **DEC-OS-8: Windows shutdown and logoff events.** (a) out of scope: both
  stay the default, and a velo Windows service is its own design (an SCM
  control handler or a `WM_QUERYENDSESSION` window); (b) map
  `CTRL_SHUTDOWN_EVENT` to TERM with CLOSE's blocking arm. **(a)**: a
  process that loads `user32`/`gdi32` (the TLS link does) never gets those
  events in its console handler, so (b) would work only in builds without
  TLS (4.2).
- **DEC-OS-9: how options are given.** (a) keyword arguments on
  `run`/`call`/`start` with "as today" defaults; (b) a `Command` struct
  built and then run (Rust); (c) both. **(a)**: velo has keyword arguments
  with defaults and no builder idiom; one call reads like Python's and
  every existing call is unchanged. (Note: probe p11, an empty-dict struct
  field default crashes the checker today, which a `Command` struct would
  hit first.)
- **DEC-OS-10: spelling the timeout.** (a) `run_timeout=` in ms, R52's
  and R60's shape for a declared module parameter (`read_timeout`,
  `drain_timeout`: named for what it bounds, here the whole run); (b)
  `timeout=`, the parser accepting the hard keyword `timeout` as a declared
  parameter name (a keyword-rule change, R10, under the freeze's
  "absolutely necessary" bar); (c) `timeout_ms=`; (d) no timeout, only
  Domain deadlines. **(a)**: no keyword change, and the existing
  precedent for exactly this case; (b) reads like `sock_read` at the call
  site but changes R10 for one module; (d) faults the awaiter (probe p14).
- **DEC-OS-11: the exit status type.** (a) `type Exit = Exited | Signaled |
  TimedOut`; `wait`/`call` return it; `Completed` gains `exit` and keeps
  `status` until 0.2.0 (the field plan superseded by DEC-1133-8 (a):
  `Completed.status` is the `Exit`, no `int` kept); (b) keep `int` everywhere, timeouts as `IoError`
  1905; (c) `Exit` only on new calls. **(a)**: #1133's ask; a negative
  int for a signal and a magic code for a timeout are what the error model
  replaced elsewhere.
- **DEC-OS-12: the child's environment.** (a) `env=` overrides on top of
  the program's table, `unset_env=` removes, `clear_env=True` starts
  empty; (b) Python's: a non-empty `env` replaces everything; (c) an `Env`
  value. **(a)**: Go's and Rust's "extend by default" is what callers mean
  nine times in ten, and an empty `Dict` default cannot also mean "empty
  environment" without (b)'s ambiguity.
- **DEC-OS-13: process-wide environment changes.** (a) a velo-owned table,
  libc's `environ` never written after the threads start; (b) libc
  `setenv` under a velo lock; (c) no `setenv`, only child `env=`. **(a)**:
  (b) cannot lock C code or libc's own `getenv` readers; (c) leaves the
  common "set it for everything I start" case to every caller.
- **DEC-OS-14: unset vs empty.** (a) `os.getenv(name) -> str | None`; (b)
  `os.has_env(name) -> bool` beside a `""` getenv; (c)
  `getenv(name, default)`. **(a)**: the optional is the type that says it
  (Go's `LookupEnv`); lowers natively (probe p15).
- **DEC-OS-15: listing.** (a) `os.environ() -> Dict[str, str]`, filled in
  name order; (b) the same under a name that does not borrow Python's
  (`os.environ_snapshot()`); (c) `List[(str, str)]`. **(a)**: a lookup
  table is what a caller does with it. The name is borrowed for a
  different behaviour: Python's `os.environ` is a live mapping whose writes
  call `putenv`, this is a snapshot, and R99/R18 say a borrowed name
  promises the borrowed behaviour; the call syntax `environ()` (not an
  attribute) marks the difference, and (b) is the answer if that is not
  enough.
- **DEC-OS-16: identity names.** (a) `getpid`, `getppid` (R3 borrowed,
  one-to-one POSIX calls, as `getenv`, `stat`, `chmod`); (b) `pid()`,
  `parent_pid()`. **(a)**: the file API's rule for one-to-one wrappers.
- **DEC-OS-17: what `cpu_count` counts.** (a) usable CPUs: affinity, capped
  by a cgroup v2 quota (Linux) or a job's CPU rate (Windows); (b) online
  CPUs; (c) both, as `cpu_count` and `usable_cpu_count`. **(a)**: the
  number a program should size work by (Rust's `available_parallelism`,
  Go 1.25); the online count is the number that oversubscribes a
  container.
- **DEC-OS-18: the run's own width.** (a) `os.scheduler_count()`; (b) not
  exposed. **(a)**: under `--cores N` a program fanning out N ways wants
  N, not the machine's count; "scheduler" is the project's term.
- **DEC-OS-19: platform and arch.** (a) enums `Platform` (`LINUX MACOS
  WINDOWS OTHER`) and `Arch` (`X86_64 AARCH64 OTHER`) plus
  `platform_release() -> str`; (b) strings (`sys.platform`,
  `platform.machine()`). **(a)**: a `match` over an enum is checked; a
  string compare misspelt is silently false.
- **DEC-OS-20: hostname and user name.** (a) `os.hostname()`,
  `os.username()`, both `-> str ! IoError`; (b) `-> str`, `""` on
  failure. **(a)**: section 4.8.
- **DEC-OS-21: user directories.** (a) `path.config_dir`, `cache_dir`,
  `data_dir`, `state_dir`, each `-> str ! IoError`, beside DEC-FILE-22's
  `path.home()` (whose `-> str` the user may want aligned to `! IoError` in
  the same slice); (b) in `os`; (c) one `path.user_dir(kind)` over an
  enum. **(a)**: they are paths, and `home` already lives in `path`;
  four names read better than an enum argument at every call site.
- **DEC-OS-22: `which`.** (a) `subprocess.which(name) -> str ! IoError`;
  (b) `os.which`; (c) none. **(a)**: it answers "what would `start` run",
  so it belongs with `start`, on the same PATH and PATHEXT rules.
- **DEC-OS-23: who may be signalled.** (a) only a `Process`:
  `terminate`, `kill`, `send_signal`, plus `pid(p)`; (b) also
  `os.kill(pid, sig)`. **(a)**: a value that owns the child cannot
  signal a reused pid; a raw-pid kill is the shell's, and can come later.
- **DEC-OS-24: kill's reach.** (a) `terminate` = TERM to the child (its
  group under `new_group`); `kill` = KILL to the whole tree at once; (b)
  both tree-wide. **(a)**: TERM lets the child stop its own children
  gracefully; KILL is the "make it gone" call, and the tree is what the
  stop already finds.
- **DEC-OS-25: a process group of its own.** (a) `start(...,
  new_group=False)`; (b) always. **(a)**: an inheriting child keeps the
  terminal by default, as today; a supervisor asks.
- **DEC-OS-26: the stream type.** (a) `Process`'s streams become `File`s;
  (b) `File` views beside the `Socket`s; (c) `Socket`s plus a socket line
  reader. **(a)**: a pipe `File` already parks and reads by line on both
  platforms; two typed views of one pipe invite a mixed read; (c) needs a
  second line-reading implementation.
- **DEC-OS-27: stream dispositions.** (a) `Stream` enum `INHERIT PIPE
  NULL STDOUT` per `stdin=`/`stdout=`/`stderr=` keyword on `start`; (b) a
  sum that can also carry a `File` to redirect into, now. **(a)**: covers
  every use the census found; a `File` arm is a widening when a consumer
  appears.
- **DEC-OS-28: `cwd=`.** (a) `cwd: str = ""`, opened by the caller,
  errors at start, and a program name with a separator resolved against
  `cwd` on Windows too; (b) a path the launcher `chdir`s to, and the
  Windows lookup left to `CreateProcessW` (documented as differing, as
  Python does). **(a)**: the descriptor already travels; the caller's open
  reports the error where the call was made; one lookup rule.
- **DEC-OS-29: the program's own cwd.** RULED (b), section 7.1. (a)
  `os.getcwd()` read only, no `chdir`; (b) add `chdir`. **(a)**: a
  process-wide cwd under many schedulers moves every relative path at once;
  DEC-80-6's session cwd is
  the precedent.
- **DEC-OS-30: the sandbox.** (a) as section 4.6: environment, identity,
  platform, signals yes; children, `which`, user directories outside the
  root no; (b) also refuse environment reads. **(a)**: the root bounds the
  filesystem, and the environment is the program's input like its
  arguments.
- **DEC-OS-31: subprocess's binding.** (a) S0 moves its `@extern`s to
  `@native` rows first; (b) keep `@extern`. **(a)**: the VM then runs it
  without libffi (MSVC, `-DVELO_EXTERN=OFF`), the #1476 rule, and #1511's
  silent cases get their first real test.

## 6. Slice plan

Order: what a server or a tool hits first. Each slice: both backends, the
codegen-parity case in every block context the construct reaches
(`tests/lang_cases/codegen/44_subprocess.velo`, `46_signals.velo`), the
system rows (`tests/system/systest/cli.py`, `stop.py`), the Windows arm and
a w-clone MSVC run, and a teeth check (`tools/teeth_run.sh`) on the slice's
central fix.

| Slice | Content | Pins | Milestone |
|---|---|---|---|
| S0 | subprocess `@extern` -> `@native` rows (DEC-OS-31) | `tools/noffi_build.sh` runs the subprocess cases; the `run_subprocess_tests` ffi skip goes; #1511 (1) re-run on MSVC | 0.1.5 |
| S1 | `Signal`, `signals.catch/release/channel`, TERM taken (DEC-OS-2..-5); listener table keyed by signal; `docs/async-terminate.md` section 11, `stop_signal.h` and the `interrupts()` docstring updated | `tools/stop_signals.sh` rows: a taken TERM drains and exits 0 with only its receive parked; a second unread TERM is the default stop (defers run, 143); an untaken TERM unchanged; `tools/tsan_cores.sh` row; wine/MSVC Ctrl-Break row | 0.1.5 |
| S2 | `cwd=`, `env=`, `clear_env=`, `unset_env=` (DEC-OS-9, -12, -28); the launcher's environment limit raised or chunked | parity cases; a missing cwd is 1403 at start; a child sees exactly the table; a large changed environment spawns; `./tool` under `cwd=` runs the same program on POSIX and MSVC; MSVC proof of `lpCurrentDirectory` with a non-ASCII directory | 0.1.5 |
| S3 | `run_timeout=` and `Exit` (DEC-OS-10, -11) | `TimedOut` with partial output; the child and grandchild gone (the p13b row as a system row); `Completed.status` already an `Exit` (DEC-1133-8) | 0.1.5 |
| S4 | `File` streams, `Stream` dispositions (DEC-OS-26, -27); the spawn-slot `File` builtin; Windows capture ends as marked pipe ends | line-by-line rows; a read failure is not EOF (#927 item 4, teeth); `STDOUT` merge order; Windows pump; `readline` of a child's stdout on MSVC | 0.1.5 |
| S5 | pid on the reply, `terminate`/`kill`/`send_signal`/`pid`, `new_group` (DEC-OS-23..-25; #952) | the launcher's request parser under TSan; a USR1 reaches a child that traps it; `kill` takes a grandchild; Windows Ctrl-Break to a group | 0.1.6 |
| S6 | `os`: the environment table, `getenv`/`environ`/`setenv`/`unsetenv`, identity, platform, `cpu_count` (cgroup + affinity behind #960's seam), `scheduler_count`, per-session roots, the C path joins (7.1; sessions themselves are S6a) (DEC-OS-1, -13..-20, -30, -37, -38) | a setenv storm on 8 schedulers beside `getaddrinfo` under TSan; `VELO_FILE_ROOT` set late does not widen a root; `cpu_count` under `taskset` and a `systemd-run -p CPUQuota=200%` scope reads 2 | 0.1.6 |
| S7 | `path` user directories, `subprocess.which` (DEC-OS-21, -22) | XDG fallbacks with variables unset and relative; Known Folders on MSVC; PATHEXT | 0.1.6 |
| S8 | HUP and USR1/USR2 catchable (DEC-OS-6, -7; DEC-OS-8 (a) adds nothing) | HUP reload row; an uncaught USR1 still terminates; #936 item 4's Windows events under wine and on MSVC | 0.1.6 |

`os` (S6) is later than the subprocess slices because nothing blocks on it
but `cpu_count`; S2's `env=` reads the startup environment until S6 puts
the table under it, which changes nothing a program can see until
`os.setenv` exists.

## 7. Addendum: sessions and `chdir` (DEC-OS-29 (b)), POSIX signals on Windows

### 7.1 Sessions and `os.chdir` (DEC-OS-29 ruled (b); DEC-OS-32..39)

The user's direction (2026-11-27): "should we actually have sessions, so
chdir would be session specific. Domain(session=...)". This section
designs `chdir` that way and recommends it (DEC-OS-32 (a)); the
process-cwd alternatives are kept as the other options.

**The problem a session solves.** The OS cwd is one per process. Every
scheduler thread, the offload helpers (`velo/offload.h`) and every C
library reached by `@extern` resolve a relative path against it, so a real
`chdir` on one task moves the relative paths of all of them; the same holds
for libc's `environ` and `setenv` (4.4). A SESSION is a runtime value that
holds what a process holds once, so that each part of a program can have
its own, and the process-wide state is never written after startup.

**What a session holds (DEC-OS-33 (a)).**
- **The cwd:** on POSIX a held directory descriptor (`O_PATH |
  O_DIRECTORY` on Linux, the launcher's `LAUNCHER_CWD_FLAGS` elsewhere)
  plus its path text for `getcwd`; on Windows the absolute path text
  (DEC-OS-39). Kept as an immutable, refcounted CWD RECORD that `chdir`
  replaces. The text is what `chdir` resolved; if an ancestor is renamed
  afterwards, velo's opens follow the descriptor while `getcwd` and the C
  path joins (DEC-OS-37) still use the old text, so the two disagree until
  the next `chdir` (documented; Linux could re-derive the text from
  `/proc/self/fd/N`, the other platforms cannot cheaply).
- **The environment table** of 4.4 (DEC-OS-13): `getenv`, `environ`,
  `setenv`, `unsetenv` act on the CURRENT session's table. DEC-OS-13's
  process-wide table becomes the default session's table.
- **An optional root**, narrower than the process's `--file-root`
  (DEC-OS-38).
- **Not stdio.** A task's stdin/stdout/stderr slots already belong to the
  task and are inherited by its children (`docs/task-stdio-design.md`),
  with the shell's redirect and pipe rules built on them; a second owner
  would make "which stdout" a two-step question (DEC-OS-33 (b) puts them in).

**The default session.** At startup, before any scheduler thread, the
runtime builds one: the cwd record is `AT_FDCWD` plus `getcwd`'s text
(the process cwd never moves, so no descriptor is needed, and an
unreadable cwd on macOS cannot fail startup), the
environment table from `environ` (Windows `GetEnvironmentStringsW`), the
process root if `--file-root` is set. A task with no session bound uses
it. After startup the process cwd and `environ` are never written by velo:
there is no process `chdir` and no libc `setenv` at all.

**Binding and inheritance (DEC-OS-34 (a)).** `with Domain(session=s):`
binds `s` for the body (the current task, for the body's length) and for
every task spawned inside it, as a deadline bounds what runs inside it. A
`Domain` without `session=` inherits the enclosing binding. Every `spawn`
inherits its spawner's session, as it inherits the stdio slots: the
session pointer rides in the same per-task table behind
`velo_task_header_t.stdio`, copied in `velo_task_header_init`, the one
place every spawn passes, so the header's 72-byte budget (`limits.h`) is
untouched and a task with no redirect and no session still has a NULL
table. The table holds a reference on its session, taken where the table
is made or copied (`stdio_table_new`, `task_stdio.c:67`, the one function
both the copy at `:487` and a first table at `:320` pass) and dropped when
it is freed. The body's exit restores the previous binding on every edge
(return, fault, cancel), the way a `defer` runs. A parking callee's table
travels back to its caller (`velo_stdio_call_end`,
`task_stdio.c:513-521`); that hand-back is right for sessions only because
a binding made inside the callee is restored before it returns, so the
table it hands back carries the caller's own session.

**Sharing (DEC-OS-35 (a)).** A `Session` is a reference: binding the same
`s` in two Domains shares it, and a `chdir` under one is seen by the other.
`os.new_session(...)` makes a new one, starting from a copy of the current
session with the given changes. So isolation is explicit: a tool that runs
untrusted or concurrent work in its own directory makes a session for it.
A `chdir` in a parking callee needs no hand-back to its caller (unlike a
stdio slot): it mutates the shared session object, not a per-task copy.

**`os.chdir(p)`** changes the CURRENT session's cwd: it resolves `p`
against the session's cwd, checks it is a directory, and publishes a new
cwd record; the old one is released when the last operation holding it
ends. `getcwd` answers the session's path text. Errors are the `fs` codes
(1403 NOT_FOUND, 1406 NOT_DIR, 1404 PERMISSION, 1402 SANDBOX).

**How a relative path resolves.**
- **POSIX:** through the session's cwd descriptor and the `*at` calls
  (`openat`, `fstatat`, `mkdirat`, `renameat`, `unlinkat`), the
  dirfd-relative seam the FILE lane plans for the mutations under a root:
  its F4c, "the mutations over a rooted `*at` seam with their Windows
  arms", on that lane's unlanded branch of `docs/file-api-design.md`,
  whose F4a also routes `stat` through `openat2` beneath the root's
  descriptor. On master today `velo_file_stat_rooted` joins the canonical
  root text and realpath-checks (`src/velo/core/file.c:1119-1146`). The
  seam takes a base descriptor; the session supplies it: the session cwd,
  or under a root the root descriptor with the session's root-relative
  path joined (below). S6a and F4c agree that seam's signature before
  either lands.
- **Windows:** no `*at` family. The session's absolute path is joined with
  the relative path before the wide open; a drive-relative path (`D:x`)
  resolves against the session cwd when it is on drive D and against `D:\`
  otherwise, and a rooted path with no drive (`\x`) against the session
  cwd's drive or UNC share root (DEC-OS-39).
- **Absolute paths** never touch the session (except the root's refusal).
- **An operation captures the record once.** A relative open that hops to
  the offload pool takes a reference on the session's cwd record at the
  call, so a `chdir` after the call cannot redirect it, and a multi-step
  operation (`write_file(atomic=True)`, `make_dir(parents=True)`, `walk`,
  `remove_tree`) runs every step against the one record it captured.
- **Every path consumer, or it is wrong silently.** A runtime call left on
  plain `open`/`stat`/`realpath`/`opendir`/`CreateFileW` with a relative
  path resolves against the startup cwd: a wrong answer no test fails. S6a
  routes, and lists in `velo/file.h`, every one: the `velo_file_*` opens,
  stats and readdir and their `_rooted` variants (`src/velo/core/file.c`),
  `src/velo/lang/file.c`'s `open`, the `path` predicates and `dir_request`
  (`pathlang.c`), `fs.*` including `fs.resolve`'s realpath, the AF_UNIX
  paths of `ipc.c`, the launcher's `cwd=` and program path. A grep gate
  (the `runtime_link_boundary` pattern) refuses a new bare path call in
  those files outside the seam.

**Hot-path cost.** For a relative path: one load of the task's table
pointer (already loaded by `print`), one of the session pointer (NULL means
the default session, a global), a reference taken and dropped on the cwd
record under the session's spinlock (tens of nanoseconds uncontended, beside a
system call of a microsecond or more), and `openat` in place of `open`
(the same kernel work). On Windows, a join and the UTF-8 to UTF-16
conversion the open already does. Absolute paths and operations on an open
`File` pay nothing. One descriptor per session that has chdir'd (the
default session uses `AT_FDCWD`); sessions are few, not per task. A spawn
under a non-default session copies the task table (one allocation), as a
spawn under a redirect already does.

**Subprocesses.** `cwd=""` is the SESSION's cwd: the caller sends the
session's descriptor where it sends `open(".")` today (`launcher.c:2272`),
and on Windows passes the session's path as `lpCurrentDirectory`
(`launcher.c:565-568` passes `NULL` today); a relative `cwd=` resolves
against the session's cwd. `CreateProcessW` resolves a relative program
name against the PROCESS cwd, not `lpCurrentDirectory`, so a program name
with a separator is joined with the child's directory before the call (on
POSIX the launcher `fchdir`s before `posix_spawnp`, `launcher.c:919`, so it
already resolves there; DEC-OS-28). A child's environment is the
session's table plus `env=`/`unset_env=`/`clear_env=` (DEC-OS-12); on
POSIX a child of the default session whose table is unchanged still gets a
`NULL` environment (4.3); on Windows the launcher always sends a block,
writing `VELO_SIGNAL_HANDLES` last, after `env=`/`unset_env=`/`clear_env=`
(even under `clear_env=True`), so a user's own value for it is
overridden (7.2). A
session with its own root refuses children, as the process root does.

**C code (DEC-OS-37 (a)).** A C library resolves a relative path against
the PROCESS cwd, which is the startup cwd forever. So the stdlib modules
that hand a path to C join the session cwd first and pass an absolute
path: `sqlite3.open`, `tls`'s certificate and key files, an AF_UNIX
`listen`/`connect` path (no `bindat`/`connectat` exists; a joined path
longer than `sun_path` is an `IoError`). Not `@extern lib=`: the VM
opens it at load and native code links it at build time, so a join would
do nothing or split the backends. A program's
own `@extern` taking a path gets the text as written, against the startup
cwd: documented, with `path.absolute` (which follows the session) as the
fix.

**`--file-root` (DEC-OS-38 (a)).** The process root stays the outer bound
and its descriptor never moves. A session may carry a root of its own,
which must lie inside the binding session's root: a session can narrow,
never widen. On Linux it is opened beneath the outer root with `openat2
RESOLVE_BENEATH`; on the fallback and Windows arms, which confine by a
canonical-string prefix and a realpath check (`file.c:521`, `:1136`,
`:1167`, `:1204`, `:1233`, Windows `velo_file_root_open` `:1730`), a
session root is a longer canonical prefix. Under any root the session's
cwd is a ROOT-RELATIVE path. DEC-OS-45 (a), ruled by the user 2026-11-28:
`chdir` REFUSES, with 1402 SANDBOX, an absolute argument and a `..` that
would climb above the root (it is not clamped at the root, as the shell
`cd`'s lexical join is), and `getcwd` prints the root-relative view. The
lexical join is today a `static` in
`src/velo/lang/pathlang.c:414` (`cwd_join_clamped`, with the `static`
`cwd_root_prefix_len` it calls, `:357`; layer `velo_lang_rt`); S6a moves
both down into core (`file.c`) and `pathlang.c` calls it, so there
is one copy and core calls nothing upward. ONE core helper turns (session,
relative path) into what each rooted entry point above takes, and every
one of them calls it; the result is checked as each already checks, and a
relative path joins the view before the open beneath the root, so the
root stays the boundary (a cwd descriptor with `RESOLVE_BENEATH` would
refuse a legitimate `..` toward the root). An
absolute `chdir` argument, a `..` above the root, or one naming nothing
beneath the root, is 1402 SANDBOX (DEC-OS-45 (a)); `getcwd` prints the
root as `/`. This moves a cwd into the core
seam, which `docs/file-root.md` kept cwd-free ("the core seam stays
cwd-free"); S6a records the change there. A per-session root is the
per-session sandbox the shell and the daemon want.

**The shell and the daemon.** vsh already keeps, per shell session, a cwd
string (`path.cwd_get`/`cwd_set`, `src/velo/lang/pathlang.c`) and a table
of exported variables (`src/velo/apps/shell_scope.c`), and its programs
still run in the PROCESS cwd (`docs/shell.md:725-726`). (Since gitea #2199
`cwd_set` moves the current session's cwd and the shell's programs,
redirects and opens follow it; each subshell binds a session copied from
its parent's.) With sessions a
shell session IS an `os.Session`: `cd` is `os.chdir` under it, a program,
a redirect and `open` all follow `cd`, a subshell `( list )` binds a new
session copied from its parent's, and `export` writes the session's table.
#1449 (daemon phase 2: per-session state, isolation) gets its per-attach
state as one `Session` per client, with a root per session for isolation
inside the daemon's own root.

**Windows (DEC-OS-39 (a)).** The session's cwd is its absolute path text
(`GetFullPathNameW` at `chdir`), not a held handle: no handle pins the
directory, so a directory a session is in can be removed or renamed, after
which relative opens fail with NOT_FOUND (a POSIX descriptor would keep
naming the moved directory; documented as a difference). The process's
per-drive directories (the hidden `=X:` variables) are never consulted, so
a session's behaviour does not depend on what the process inherited. A
path over `MAX_PATH` follows the file API's Windows (b) (`\\?\`).

**Names (DEC-OS-36 (a)).** The type `os.Session`; `os.current_session() ->
Session`; `os.new_session(cwd: str = "", env: Dict[str, str] = {},
clear_env: bool = False, unset_env: List[str] = [], root: str = "") ->
Session ! IoError` (a copy of the current session with the changes;
`cwd` relative to the current session; `root` narrows); `os.chdir(p) ->
None ! IoError`; the `Domain` keyword `session=`. R3 borrowed `chdir` and
`getcwd` as `getenv`; R11 free functions; R6/R53 for the kwarg.
Naming row candidate for `docs/lang/naming.md`: "R1xx: sessions.
`os.Session` (R2 CapWords) is the runtime value holding a cwd, an
environment table and an optional root; `os.current_session()` and
`os.new_session(...)` (R3, the verb-noun of `open_device`); `os.chdir` /
`os.getcwd` keep the POSIX spellings and act on the current session;
`Domain(session=s)` binds one, a lowercase short kwarg beside `isolate=`
(R6). `session` names what a shell and the daemon already call it.
Enforcement: review."

**The alternatives (DEC-OS-32 (b)..(e)).** (b) The real process cwd, no
lock, multi-step operations anchored to a descriptor captured at their
start (one system call is atomic; what splits is a several-step
operation). (c) The real cwd under a process rwlock around every velo
relative resolution (cannot lock C code). (d) A process-wide velo-only cwd
joined onto relative paths (one cwd, but velo and C libraries disagree).
(e) `chdir` only before a second thread exists (admits nothing a program
can call, since `main` runs after the engine and the stop-signal watcher
start). Sessions are (d) made per-part and given the environment as well,
which is what removes the `environ` race (4.4) rather than working around
it.

**Slices.** Sessions come first among the `os` work because S2's `cwd=""`
and `env=` and `chdir` all read them:
- **S6a** (before S2): the `Session` value, the default session, the
  per-task binding and inheritance, `Domain(session=)`, the cwd record and
  the dirfd resolution seam (agreed with F4c), `os.getcwd`/`os.chdir`,
  `new_session`/`current_session`. Pins: a chdir then a relative `open`
  on both backends, in every block context a `with Domain` body reaches
  (`tests/lang_cases/codegen/`); two Domains with two sessions in two
  directories under `--cores 4`, each opening a relative name 10 000 times,
  every open landing in its own directory (TSan); a spawned child inherits,
  a sibling outside the Domain does not; a fault and a cancel in the body
  restore the binding; the process cwd unchanged at exit (a POSIX-only
  system row reading `/proc/self/cwd`, Linux);
  under `--file-root` an escape by `..` and an absolute argument are 1402
  and the view prints `/`; MSVC: a relative open after chdir, `D:x`.
- **S2** then sends the session's cwd and table to children.
- **S6** (after S5): the environment calls on the session's table,
  identity, platform, CPU count; per-session roots (DEC-OS-38) and the C
  path joins (DEC-OS-37); the shell moves its `cd` and `export` onto
  sessions as a follow-up slice of its own.

### 7.2 POSIX signals on Windows (DEC-OS-40..43)

**What Windows has.** No signals between processes. A console process
gets console control events on a thread the system makes
(`SetConsoleCtrlHandler`): Ctrl-C, Ctrl-Break, the close, logoff and
shutdown (the last two not to a process that has loaded `user32` or
`gdi32`, which velo's TLS link does). Another process can raise Ctrl-Break,
and only
Ctrl-Break, in a target PROCESS GROUP sharing its console
(`GenerateConsoleCtrlEvent`; Ctrl-C cannot be aimed at a group). The rest
is kernel objects: events, process handles, job objects.

**The schedulers do not wait on event handles.** The Windows I/O backend
parks in `WSAPoll`, which takes sockets only (`src/velo/core/io.c:204-221`,
DEC-129-6), and an idle scheduler on a condition variable
(`src/velo/core/engine.c:792`, `:893`); there is no IOCP anywhere in
`src/velo`, and `WaitForMultipleObjects` appears only in the launcher's
watch thread and the terminal reader, never in a scheduler's wait. Putting a
signal event in a scheduler's wait would mean
a second wait primitive there. But one thread already waits for exactly
this: the stop-signal watcher, which on Windows blocks in
`WaitForSingleObject(g_wake_event, ...)` (`src/velo/core/stop_signal.c:125`)
and receives the console handler's posts through `g_posted`
(`:97-105`). It is the thread that hands a signal to the listening
channels (`velo_chan_send_raw`), so a signal event belongs in ITS wait.

**The design.**

- **Inbound, between velo processes (DEC-OS-41 (a)).** The launcher
  creates, for each child, five UNNAMED auto-reset events (`INT TERM HUP
  USR1 USR2`) and the ACK event below. The recipe, as for the stdio ends today
  (`launcher_win_stream`'s inheritable `DuplicateHandle`,
  `launcher.c:431`, `:443`): the parent creates each event
  non-inheritable and keeps it for `SetEvent`; it makes an inheritable
  duplicate for `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` (which requires
  inheritable handles and `bInheritHandles=TRUE`; the launcher passes
  `ninherit > 0`, `launcher.c:565`, and its `inherit[3]`, `:531`, grows to
  9), and closes the duplicate after `CreateProcessW`. It writes the values
  into the child's block as `VELO_SIGNAL_HANDLES=<parent pid>:<h1>,...,<h6>`.
  A velo child, at startup: trusts the variable only when the pid is its
  parent's (`NtQueryInformationProcess`'s `InheritedFromUniqueProcessId`;
  Windows has no `getppid`); checks each of the six handles, ACK included,
  with `GetHandleInformation` and that it is an event (`NtQueryObject`'s
  type name); clears `HANDLE_FLAG_INHERIT` on all six (the precedent is
  `ipc.c:1647-1648`), so its own children never inherit them; and removes
  the variable from its default session's table. A stale or foreign
  variable (a non-velo parent passed its own down) is ignored. A non-velo
  child never looks; its handles stay inheritable and may reach its own
  children, which can do nothing with them unless they are velo children
  of it, and those check the parent pid. DEC-OS-23 already limits targets
  to the program's own children, so no namespace, no pid reuse and no
  squatting is involved; the cost is that nothing outside can signal a
  velo process by pid (option (b), named `Local\velo-sig-<pid>-<NAME>`
  events, would allow that, and a squatter holding a name makes the
  sender's `SetEvent` succeed while the target never hears it).
- **The child's wait.** Its watcher's `WaitForSingleObject` becomes
  `WaitForMultipleObjects` over its wake event and all five events: 6
  handles of the call's 64, no new thread, no polling. A fired event takes
  the path `velo_stop_signal_deliver` takes for a console event
  (`stop_signal.c:612-622`), in line on the watcher thread: with a stop
  already under way ANY signal, a caught USR1 or HUP during a drain
  included, ends the process now (the second-signal rule, as on POSIX);
  otherwise it `atomic_fetch_or`s its code into `g_posted` (`:97-105`), so
  `stop_signal_wait`'s top-down scan never lets a signal pass the quit,
  code 0 (`:113`); then the listeners, the taker, the stop. An uncaught
  USR1 or USR2 takes the POSIX default (DEC-OS-7): the process ends at
  once, no defers, with status `128 + n`. Two sends before the watcher
  wakes deliver one, as two pending POSIX signals of one number do; an
  event set before the watcher's first wait stays set, so nothing is lost.
  With the events held and the watcher running, `signals.catch` of USR1
  or USR2 answers True on Windows; otherwise False (4.2).
- **Outbound, `send_signal(p, sig)` and `terminate(p)`** (DEC-OS-23: only a
  `Process` the program started, so the target is a child in a job object
  the launcher made, `launcher.c:385-388`, `:577`). A sixth event, ACK,
  goes with the five (manual-reset, never reset; the parent reads it with
  `WaitForSingleObject(ack, 0)`). The stop-signal install path sets it,
  and only once the watcher thread exists: a velo process with no watcher
  (an embedder, `--emit-lib`, the debugger) still clears
  `HANDLE_FLAG_INHERIT`, closes the six handles and leaves ACK unset, so
  its parent takes the default action rather than set an event nobody
  waits on. A signal sent between the child's start and its ACK takes the
  default action (or Ctrl-Break), as on POSIX a signal that arrives before
  the handler is installed does. Then: (1) an acknowledged
  child gets its event for that signal and nothing else (it answers USR1
  and USR2 with the default above when it does not catch them); (2) for
  TERM to a child that has not acknowledged and was started `new_group`,
  `GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, pid)`, which a console
  program meets as Ctrl-Break; it fails when the two do not share a console
  (a parent with none, a child given its own), and then (3); (3) for any
  other signal to such a child, the POSIX default action, DEC-OS-42. KILL
  is `TerminateJobObject`, the tree, as `kill(p)` is (DEC-OS-24).
- **The status a child reports** (amends 4.3's Windows sentence): a
  `Signaled(n)` exists on Windows only where the program's own watch thread
  caused the end: it ended the job for signal `n` (`TerminateJobObject(job,
  128 + n)`; today the reply-close stop uses 1, `launcher.c:329`), or it
  sent TERM and the child then exited `0xC000013A` (Ctrl-Break), or it sent
  USR1/USR2 and the child exited `128 + n` (a velo child's default). Every
  other code stays `Exited(code)`: a child that exits 143 on its own is
  `Exited(143)`, and a Ctrl-C from the child's console stays `Exited(130)`
  (`launcher_win_status`, `:304`).
- **Child exit, the SIGCHLD analogue.** Not a signal in velo on any
  platform (DEC-OS-4): `wait(p)` parks on the reply socket. On Windows a
  per-child watch thread already waits on the process handle and the reply
  socket's close (`launcher_watch_main`, `launcher.c:321-335`); S5's
  signal requests (4.3, `k<signo>` on the reply socket) are read by that
  same thread (`FD_READ` beside `FD_CLOSE` in its `WSAEventSelect`), so S5
  adds no thread. DEC-OS-43 asks whether to replace the per-child threads
  with one job-object completion port.
- **Killing a tree.** Already the job object: `TerminateJobObject` takes
  every process the child started, double forks included; a child that
  exits on its own releases its job (`launcher_release_job`).
- **SIGPIPE.** Nothing to emulate: Windows has no SIGPIPE, and velo's
  POSIX policy already makes a write to a gone reader an error value (the
  ignored SIGPIPE, `src/velo/main.c:696`); on Windows the same write answers
  `ERROR_NO_DATA`/EPIPE, read by `velo_stdio_write_broke`
  (`docs/task-stdio-design.md` *Windows*), and a `print` to a gone stdout
  ends the run as on POSIX. One rule, two platforms.
- **Close, logoff, shutdown.** The console close stays HUP (catchable, the
  system ends the process about 5 s later). Logoff and shutdown are out of
  scope (DEC-OS-8 ruled (a)): a velo console program at logoff or
  shutdown is ended by the system without its defers, and a velo program
  that must drain there is a Windows service, whose SCM control handler is
  its own design.

**The map.**

| velo signal | A velo process receives it from | A non-velo console child receives |
|---|---|---|
| INT | its console's Ctrl-C (today); its INT event from a velo parent | nothing aimable (Ctrl-C cannot target a group): DEC-OS-42 |
| TERM | Ctrl-Break (today); its TERM event | Ctrl-Break when `new_group` and a shared console, else DEC-OS-42 |
| HUP | the console close (today); its HUP event | DEC-OS-42 |
| USR1, USR2 | its USR1/USR2 event: a channel when caught, else ended at once (`128 + n`) | cannot be emulated: DEC-OS-42 |
| KILL | `TerminateJobObject` (tree) | the same |
| CHLD | not a velo signal; `wait` parks | the same |
| PIPE | a write error value | the same |
| WINCH | `term`'s console reader reports a resize | n/a |

**What cannot be emulated.** A program that is not velo has no event and
no handler: it cannot receive USR1, USR2, HUP or INT from velo, and
TERM reaches it only as Ctrl-Break in its own group. A velo program run
without the stop-signal arrangement (an embedder, `--emit-lib`, the
debugger) waits on no events; a velo process started by a non-velo
parent has none to wait on, and gets only its console's events. A
signal cannot interrupt a thread inside a blocking `@extern` here any
more than on POSIX: it lands at a park.

**The cost.** Per child the launcher starts: 6 events (the parent keeps
its 6 handles, the child inherits 6), closed with the child. Per velo
process: 6 slots of the watcher's one `WaitForMultipleObjects`; no
thread. Per send: one `SetEvent`. Per child, unchanged from today: a job
object, the process handle, one watch thread (64 KiB stack,
`launcher.c:350`), and one pump thread per captured stream. Every Windows
spawn now carries an environment block (the variable), so 4.3's "a
`NULL` environment" holds on POSIX only.

**Safety.** Unnamed handles reach the child they were listed for (and,
for a non-velo child, possibly its children); no other process can open
them by name, though a same-user process holding `PROCESS_DUP_HANDLE` on
the parent or child can duplicate them, the same bound as option (b). So
in practice only the parent signals, as only the owner
of a `Process` may (DEC-OS-23). Under option (b) the default security
descriptor would admit the same user, SYSTEM and, for an elevated token,
Administrators (like `kill` and root), and any `CreateEventW` failure or
`ERROR_ALREADY_EXISTS` (a squatter; a denying DACL answers
`ERROR_ACCESS_DENIED`) would have to leave that signal to the console
route.

### 7.3 New decisions (DEC-OS-32..43)

- **DEC-OS-32: how `chdir` works.** (a) SESSIONS: `os.chdir` changes the
  current session's cwd; the process cwd is never changed after startup;
  (b) the real process cwd, no lock, multi-step velo operations anchored
  to a descriptor captured at their start; (c) the real cwd under a
  process rwlock; (d) one process-wide velo-only cwd; (e) `chdir` only
  before a second thread exists. **(a)**: the user's direction; one task's
  `chdir` cannot move another's paths, and the same value removes the
  `environ` race (7.1).
- **DEC-OS-33: what a session holds.** (a) the cwd, the environment table
  and an optional narrower root; stdio stays the per-task slots; (b) also
  the stdio slots; (c) the cwd only. **(a)**: the slots already have an
  owner and inheritance rules the shell is built on.
- **DEC-OS-34: binding.** (a) `with Domain(session=s)` binds for the body
  and everything spawned inside, every spawn inherits its spawner's
  session, the binding is restored on every exit edge; (b) a statement of
  its own, `with s:`; (c) a `spawn` keyword. **(a)**: a Domain already
  scopes a deadline and isolation this way; no new statement.
- **DEC-OS-35: sharing.** (a) a `Session` is a reference: the same `s`
  bound twice is shared, a new one comes from `os.new_session`; (b) each
  binding takes a private copy. **(a)**: a shell session and a daemon
  client must see their own `cd` across the commands they run; isolation is
  one call away.
- **DEC-OS-36: names.** (a) `os.Session`, `os.current_session()`,
  `os.new_session(cwd=, env=, clear_env=, unset_env=, root=)`, `os.chdir`,
  `os.getcwd`, `Domain(session=)`; (b) `os.session()` for the current one
  and `os.Session(...)` construction; (c) a `context` word instead of
  `session`. **(a)**: verbs for what touches the runtime (R11), the noun
  the shell and #1449 already use.
- **DEC-OS-37: relative paths handed to C.** (a) the stdlib modules that
  pass a path to C (`sqlite3.open`, `tls` files, AF_UNIX paths; not
  `@extern lib=`, opened at load or linked at build) join the session cwd
  first; a program's own `@extern` gets the
  startup cwd, documented; (b) every C path stays relative to the startup
  cwd. **(a)**: `sqlite3.open("db")` after a `chdir` must open the file
  `open("db")` would.
- **DEC-OS-38: a session's root.** (a) a session may carry a root, only
  inside its binding session's root (narrow, never widen); a rooted session
  refuses children; (b) no per-session roots in v1. **(a)**: the
  per-session sandbox the shell and #1449 want, on the seam the process
  root already uses.
- **DEC-OS-39: the Windows session cwd.** (a) absolute path text, no held
  handle; a drive-relative `D:x` resolves against the session cwd on D,
  else `D:\`; the process's `=X:` directories never consulted; (b) also
  hold a directory handle, pinning it as the real cwd does. **(a)**: no
  handle per session, and a session's behaviour does not depend on what the
  process inherited; the difference from POSIX (a removed directory) is
  documented.
- **DEC-OS-40: where Windows signal events are waited.** (a) in the
  stop-signal watcher thread's wait, which becomes `WaitForMultipleObjects`
  over its wake event and the signal events; (b) in the schedulers' wait
  (a second wait primitive beside `WSAPoll`, which takes sockets only); (c)
  a thread per signal. **(a)**: the thread exists, already delivers console
  events to the channels, and costs nothing new.
- **DEC-OS-41: how a velo child gets its signal events.** (a) the
  launcher makes five unnamed auto-reset signal events and a manual-reset
  ACK the child sets when its watcher is up, per child, passes them
  through `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` and names their values in
  `VELO_SIGNAL_HANDLES`, which the child reads and removes; (b) named
  `Local\velo-sig-<pid>-<NAME>` events the child creates (the
  coordinator's sketch), a name that exists or cannot be made left to the
  console route; (c) one named event plus a shared-memory signal mask.
  **(a)**: DEC-OS-23 limits targets to the program's own children, so
  inherited handles remove the namespace, the pid-reuse question and the
  squat hole of (b), in which the sender's `SetEvent` succeeds while the
  child never hears it; the price is that nothing outside can signal a
  velo process by pid.
- **DEC-OS-42: a signal to a child that has not acknowledged** (non-velo,
  not yet ready, or velo with no watcher). (a) the POSIX
  default action: end the child's job (TERM to a `new_group` child first
  tries Ctrl-Break), so an uncaught USR1 ends a velo child as on POSIX
  (DEC-OS-7) and ends a non-velo child too; (b) an `IoError` (EINVAL),
  sending nothing. **(a)**: the same program gets the same outcome on both
  platforms for the signals it does not handle; the cost is that a
  non-velo child that would have handled USR1 on POSIX is ended, which (b)
  would only turn into a silent no-op.
- **DEC-OS-43: child exit notifications.** (a) keep the per-child watch
  thread, which also reads S5's signal requests; (b) one job-object I/O
  completion port (`JOB_OBJECT_MSG_EXIT_PROCESS`) and one thread for every
  child. **(a)** now: no change for S5; (b) when a program measures the
  thread cost (64 KiB of stack per live child; 1024 children is 64 MiB
  reserved), filed then.

### 7.4 Slice plan changes

- **S6a** (sessions, 7.1) goes BEFORE S2: S2's `cwd=""` and `env=` read
  the session. Section 6's S6 keeps the rest of `os` and gains per-session
  roots and the C path joins; S6a records DEC-OS-38's cwd-in-the-seam
  change in `docs/file-root.md` and agrees the dirfd seam with the FILE
  lane's F4c.
- **S8** gains the Windows signal events (DEC-OS-40..42): pins on MSVC
  (the w-clone) and wine, each sending only after the child reports ready
  (a line on its stdout), or the pin races the ACK: a velo parent's
  `terminate` and `send_signal(USR1)` reach a velo child that catches them
  and drains; an uncaught USR1 ends a velo child at once (`Signaled(10)`
  read by the parent that sent it) and a non-velo child by the default
  action; an embedder-style velo child with no watcher gets the default
  action; TERM to a `new_group` non-velo console child arrives as
  Ctrl-Break, and with no shared console falls to the default action; a
  non-velo child ignores `VELO_SIGNAL_HANDLES`, and a stale or foreign one
  (wrong parent pid, a handle that is not an event) is ignored; a job ended
  for TERM, and a Ctrl-Break exit sent for TERM, read `Signaled(15)`; the
  watcher's multi-wait gets a unit row in `tests/unit/test_stop_signal.c`
  (`tools/tsan_cores.sh` has no Windows arm).
- Order: S0, S1, S6a, S2, S3, S4, S5, S6, S7, S8.
