<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The velo daemon, phase 1: a local, single-user server for runs (gitea #229)

## Current state (2026-11-21): RULED; S1-S4 landed, the small client and the #1433 follow-ups committed

This note is phase 1 of #229 only: one user, one machine, an AF_UNIX socket,
no network listener, no several-client sessions, no remote. It follows the
security framing agreed on #229 (2026-11-06) and adds the run-work use
(2026-11-20, merged from #1392). Slices: S1 server + client (landed:
`src/velo/apps/daemon{,_client,_wire}.c`, the `daemon` system test group);
S2 per-request cage (landed: `daemon_cage.c`; `--serve-memory-mb` and
`--attach-caged`, DEC-229-10); S3 the program cache (landed:
`daemon_program.c`, the `cache_*` rows; "The program cache" below says what
it keys on); S4 bench mode (landed: `bench/bench_daemon.c`,
docs/bench-method.md "Daemon mode"). The small client `veloattach`
(DEC-229-11 a; its name DEC-229-13 b, naming.md R127; "The small client"
below) is committed. Phase 2 is #1449.

**Rulings (user, 2026-11-20), every one as recommended in the last section:**
- DEC-229-1: fork a fresh, caged child per request from a single-threaded
  daemon that runs no user code.
- DEC-229-2: `--serve`; `--attach prog.velo [args]`; `serve` is exempt from
  the environment alias.
- DEC-229-3: without a delegated cgroup, start uncaged, loudly.
- DEC-229-4: the cache lives in caged per-program processes.
- DEC-229-5: a client that cannot reach a daemon exits 125; no fallback.
- DEC-229-6: forward SIGINT, SIGTERM, SIGHUP, SIGQUIT.
- DEC-229-7: `--attach` serves every mode a direct run has.
- DEC-229-8: the macOS orphan watcher (kqueue `NOTE_EXIT`) lands in S1.

## Threat model

The daemon is **not a privilege boundary**. Its peer is the same user, with
the same authority. What it must guarantee is that it hands **no one any
authority they did not already have**, and that it cannot be turned into a
way to reach this user's account from outside it.

| Threat | Phase 1 answer |
| --- | --- |
| Another local user connects | The socket sits in a 0700 directory the user owns and is itself 0600; the daemon checks the peer's uid on EVERY accept (`SO_PEERCRED` on Linux, `getpeereid` on macOS) and closes a mismatch at once, before reading a byte. |
| Another local user plants the path (a socket, a symlink or a directory before the daemon or client gets there) | The directory is verified with `lstat` before use, by the server AND the client: a real directory, owned by this uid, no group or other bits. A failure is refused, never repaired (no chmod, no chown, no unlink outside a verified directory). The client also checks the SERVER's uid on the connected socket before it sends anything, since it is about to send its environment and descriptors. |
| A stale socket (the daemon crashed) | A lock file beside the socket, held with an `fcntl` lock for the daemon's life, is released by the kernel on any death. A new `--serve` takes the lock first; holding it, it may unlink the old socket and bind. A client that finds the path refused says that no daemon runs there. |
| Confused deputy: a request runs with more than the client has | The child takes the CLIENT's environment, working directory, stdio, umask and resource limits (`RLIMIT_AS`, `DATA`, `STACK`, `NOFILE`, `CPU`, `FSIZE`, `CORE`), all sent in the request: the hard limit only comes down (the child may raise a soft limit up to it, as the client could), a client soft limit above the daemon's hard one refuses the request, and so does a stack limit other than the daemon's (glibc fixes thread stacks from it at process start). The run's environment is the client's less `VELO_ATTACH`, so the run's own velo children run directly instead of queueing behind it. Nothing of the daemon's (its environment, its cwd, every descriptor from 3 up, whoever opened it) reaches it. `--file-root` and every other option apply per request, from the request's own argv. **Not carried: the client's cgroup and CPU affinity.** `systemd-run -p MemoryMax=2G velo --attach` or `taskset velo --attach` does NOT cage or pin the run; the run is in the daemon's cgroup, under the daemon's per-request cage (S2) when it has one. |
| Network attacker | Out of scope: no listener exists. Remote is phase 3, by ssh tunnelling to the Unix socket. |
| Attach exhaustion (one user's runaway client floods the daemon) | Bounded: live children (default: the core count), pending connections (the listen backlog), request size (argv + environment at most 1 MiB, the launcher's order of limits), and a request deadline: a client that connects and sends nothing is closed after 5 s. The daemon is one poll loop and never blocks on one client. |
| A request that runs away (memory, a crash, `abort`, a hang) | It runs in its own process, so a crash ends that request only. Memory: the per-request cage (S2), which holds an accidental runaway, not a hostile run (same uid; see "The cage"). Time: the client's own business, as for a direct run; a client that dies takes its child with it. |
| Crashed-daemon leftovers | The lock (above); the socket (replaced by the next server); the children: on Linux each child has `PR_SET_PDEATHSIG` = `SIGKILL`; on macOS a thread in each child waits on a kqueue `NOTE_EXIT` for the daemon and kills the run's session. |

## The names (DEC-229-2)

The working names, vetted against `include/velo/cli_options.spec` and
`docs/lang/naming.md` (the CLI's flags are lowercase verbs or modes, BOOL when
they select a mode: `--shell`, `--debug`, `--dap`, `--emit-c`, `--check`):

- **`velo --serve`**: run the daemon in the foreground, on this user's socket.
  A verb, like `--debug`. Not `--server` (a noun, and `--cores`'s help already
  speaks of "the server") and not `--daemon` (it does not detach:
  backgrounding is the caller's or the service manager's).
- **`velo --attach prog.velo [args]`**: run `prog.velo` in the daemon, exactly
  as `velo prog.velo [args]` would run it here. **No `run` word:** velo's CLI
  has no subcommands, and `cli_parse` would take a bare `run` as the program's
  path. `--attach` with no program is reserved for phase 2's interactive
  session and refused in phase 1. "attach" fits the later phases (attach a
  session, an observer); the debugger's `attach` is a function name, not a
  flag, so the two do not collide on the command line.
- Every option also reads `VELO_<NAME>` from the environment (cli.c). So
  `VELO_ATTACH=1` sends every `velo prog.velo` through the daemon, which is
  exactly what a ladder wants, and `VELO_SERVE=1` would turn every velo run
  into a server, which nobody wants. Ruling: `serve` does NOT read the
  environment (a per-row opt-out in the spec, one new column or a name list in
  `cli_apply_env`), and the child of a request never honours `attach` or
  `serve` from the request's environment (no recursion).

## The protocol

One AF_UNIX `SOCK_STREAM` connection per request (macOS has no
`SOCK_SEQPACKET`). Messages are length-framed: a 4-byte length, a 1-byte
type, the body.

1. Client: `HELLO` with the protocol version and the binary's identity
   (`VELO_VERSION` plus the executable file's device, inode, size and
   modification time, read when the process starts). The daemon answers `HELLO` with
   its own; **any mismatch ends the request** with a message naming both
   ("the daemon runs velo X, this is velo Y; restart it"). A rebuilt velo must
   never have its runs served by a stale daemon (the stale-binary trap).
2. Client: `RUN` with the argv (everything but `--attach`, the program and its
   arguments included), the whole environment, the umask and the resource
   limits; the ancillary
   data (`SCM_RIGHTS`) carries the client's stdin, stdout and stderr and an
   `O_DIRECTORY` descriptor of its cwd.
3. Daemon: `STARTED` with the child's pid, then `EXIT` with the status: `n >=
   0` exited with n, `n < 0` killed by signal -n (the launcher's encoding,
   launcher.h). A request the daemon refuses ends with `ERROR` and a text the
   client prints before it exits 125; a child that fails before velo's main
   path (its cwd gone, say) prints to the client's stderr and exits 125.
4. Client, any time before `EXIT`: `SIGNAL n` for SIGINT, SIGTERM, SIGHUP and
   SIGQUIT it received; the daemon sends n to the child's process group (the
   child leads one, as a terminal's foreground job would be signalled). Not
   forwarded in phase 1: SIGTSTP and SIGCONT (no job control through the
   daemon) and SIGWINCH.
5. EOF from the client before `EXIT` (it died, or was killed): the daemon
   sends SIGTERM to the child's group, SIGKILL after the launcher's grace.

**Output is not relayed.** The child's 0, 1 and 2 ARE the client's descriptors
(`dup2` of the passed ones), so the program writes straight to the client's
terminal, pipe or file: `isatty`, buffering, backpressure, `SIGPIPE`/EPIPE at
a closed reader and interleaving of stdout and stderr all behave as in a direct
run, and the daemon moves no byte of output. "Streamed back" in #229 is
satisfied by construction; there is nothing to stream.

The client exits with the child's status; a child killed by signal n makes the
client restore that signal's default and raise it, so its caller sees the same
death. A client that cannot reach a daemon prints why (no daemon at the path,
the path failed verification, the version mismatch) and exits **125** with no
fallback to a local run (DEC-229-5).

## Isolation (DEC-229-1), the core decision

#22, a Domain memory budget, is not built, and when it is, it counts arena
allocation only: a budget, not a cage. The candidates:

**(a) Trusted work in-process**, each request a task in the daemon's engine.
Rejected for phase 1:

- No memory cage exists in-process, and CLAUDE.md requires one around any
  generated or known-broken program. One runaway takes the daemon and every
  other request with it.
- A run is full of PROCESS state: the stop signal and `exit()`'s status, the
  program's `sys.args` (`velo_os_set_args`), the cwd (#80's 80-4), the
  environment, `--file-root`, the log level and destination, the extern tier
  count and cores (`velo_lang_cluster_set_cores`), the launcher, the stdio
  entry state, programs `velo_lang_run_vm` retains for a noreturn `@extern`
  (with their leaked tier threads), the debugger slot. Making each per-request
  is a refactor of its own (phase 2's per-session state starts it), and every
  missed one is a leak from one request into the next.
- Its output would have to be redirected per task, and a `@extern` C call
  writes to fd 1 whatever the task's stream says.
- And it buys little: bench method 2 (#1032) already measures a program's
  steady state inside one engine without process start.

**(b) Pre-forked workers, each serving N requests**, recycled after N or a
fault. With N > 1 every item of (a)'s process-state list leaks between the
requests a worker serves, so each would need resetting all the same; with
N = 1 it is (b'):

**(b') RECOMMENDED: fork per request from a daemon that runs no user code.**
The daemon stays single-threaded and never boots an engine (a threaded process
can neither fork safely nor cheaply: launcher.h). Per request it forks a
child; the child applies the request (cwd, environment, umask, stdio, its own
process group, the cage), then runs the ordinary `velo` main path on the
request's argv, so `--attach` runs anything a direct run does, `--emit-c` and
the queries included (the ladders run thousands of those). The child exits;
the daemon reaps it and reports.

- **No state survives a request**: each child is a fresh copy of a daemon that
  never ran a program. Nothing to reset, nothing to audit per global.
- **A crash, an `abort`, an `exit()` or a cage kill ends one request.**
- **Fidelity**: the child is a velo process whose descriptors are the
  client's; only what happens before `main`'s dispatch is shared (the binary's
  constructors, the OpenBLAS pin, static module registration), the same in
  every run.
- **Cost, measured on the Linux desktop (loaded, load 14)**: `velo --version`
  takes 7.5 ms there (the accel build re-execs itself, `tensoraccel.c`); a
  fork, exit and `waitpid` of a process with 8 to 128 MiB touched takes 0.1 to
  0.23 ms. A velo process holds about 10 MiB. Bench method 2 puts the start of
  its harness, which links what velo links, at about 2 ms on both boxes. So fork per
  request keeps most of the win without a pool. A pool of pre-forked spares
  (fork ahead, hand the request to a waiting child) is a later optimisation,
  measured first, and it does not change the model.

**(c) Both, chosen per request**: (a) is what would be added, and is rejected
above. Revisit with #22 and phase 2's per-session state; the protocol leaves
room for a mode field.

## The cage (S2, DEC-229-3)

- **Linux**: the cgroup v2 `memory.max` + `memory.swap.max = 0` the ladder
  uses (`tools/memcap.sh`), per run. The daemon builds it only in a cgroup it
  occupies alone and may write, a scope of its own started with `-p
  Delegate=yes` (`systemd-run --user --scope -p Delegate=yes velo --serve`).
  Delegation is REQUIRED and the daemon cannot verify it: a scope without it
  is writable too, but systemd may rewrite its `subtree_control` on a reload,
  which takes `memory.max` off live leaves (new requests then fail closed).
  The daemon moves itself into a `daemon` leaf, turns on the memory
  controller below the scope and makes a `run-<n>` leaf per request
  (`memory.max`, `memory.swap.max` 0, `memory.oom.group` 1, so a kill takes
  the whole run), which the child enters before anything else. Without swap
  accounting (no `memory.swap.max`) on a box with swap the daemon runs
  uncaged and says why: a run could pass `memory.max` into unaccounted swap.
  A cage kill is read from the leaf's `memory.events` (`oom_kill`). The leaf is removed at reap; one a
  straggler still holds is killed through `cgroup.kill` and retried. In a
  shared cgroup (a terminal's) the daemon touches nothing and starts with
  `REQUESTS RUN UNCAGED: <why>` on stderr (DEC-229-3). `ulimit -v` is not a
  cage here: illegal under ASan and refused for an accel build (CLAUDE.md).
  `systemd-run` finds the user bus through `XDG_RUNTIME_DIR`, so a test that
  points the daemon elsewhere sets it for velo only (`-- env
  XDG_RUNTIME_DIR=... velo --serve`).
- **macOS**: no cgroup. Each run leads its process group, and the daemon's
  poll loop sums the `ri_phys_footprint` (the number jetsam reads) of that
  group and of every
  descendant of the run (a child that left the group is still counted) every
  2 ms while a run lives, and kills them all at the limit. A process that
  double-forks away (reparented to launchd) is out of reach. This is a
  re-implementation of what `tools/macos_cage.c` does, not a copy.
- **A cage kill** ends the client with status 137 (memcap.sh's) and the line
  `velo: --attach: the run passed its memory cage (N MiB) and was killed`;
  the daemon logs it. EXIT carries the flag and the limit (protocol 2).
- **The limit**: one per daemon, `--serve-memory-mb`, default 2048 (the
  harnesses' per-child cap), 16 to 1048576. It is per run: the worst case is
  the live-run cap (the core count) times the limit, not a box-level bound.
- **Clients see it.** The daemon's HELLO says whether its runs are caged, and
  with what limit; `velo --attach --attach-caged` (a ladder's
  `VELO_ATTACH_CAGED=1`) refuses an uncaged daemon with status 125 before
  sending the run. Without the flag an uncaged run says nothing, so a direct
  run and an attached one keep the same stderr.
- **Not a containment boundary.** The cage guards against a run that runs
  away by accident, not a hostile one: a run is the same uid, so it can raise
  its leaf's `memory.max`, join the `daemon` leaf, or simply kill or ptrace
  the daemon; on macOS a double fork leaves the watch. A real boundary needs
  another uid, or a user and cgroup namespace under `nsdelegate`: not in
  phase 1.
- **The names** `--serve-memory-mb` and `--attach-caged` are the lane's
  proposals, not yet vetted by the user.
- **Time** is not the cage's: a client bounds its run as it would a direct one
  (`timeout velo --attach ...` kills the client, and the client's EOF stops
  the child).

## State leakage between requests

None across requests, by the fork. Inside the daemon:

- **The daemon runs no user code.** The front end (which runs `@macro`
  bodies and has run away before: CLAUDE.md's emitter OOM) runs in caged
  program processes (next section), never in the daemon.
- **Descriptors**: every daemon descriptor is close-on-exec, and the child
  closes all but its stdio before it runs.
- **Signals**: the child restores default dispositions and an empty mask
  before it runs; the daemon's SIGCHLD handling (a self-pipe) is not
  inherited.
- **Threads**: the daemon must be single-threaded at every fork. `--syslog`
  starts a reader thread (log.c), so `--serve` refuses it; a debug check
  counts threads before each fork (Linux `/proc/self/status`, macOS
  `task_threads`) and refuses the fork rather than fork a threaded process.

## The program cache (S3, DEC-229-4)

`velo prog.velo` loads and checks the program, then checks it again and
compiles it (`velo_lang_run_vm`). The cache does all of that once per program
and starts each later run from the compiled program.

**Where it lives: a caged program process per cached program, never the
daemon** (`daemon_program.c`). On a miss the daemon forks a program process,
caged like a run (a cgroup leaf of its own on Linux; on macOS its footprint
is watched while its front end runs). It takes the request's directory,
argv, environment and umask (not its resource limits, which are the run's),
with stdin `/dev/null` and stdout and stderr captured, and runs the ordinary
velo main path on that argv. `run_lang_file` front-ends and compiles
(`velo_lang_vm_prepare`) and hands over: the process sends READY and stays,
single-threaded, holding the program. For each run the daemon sends it the
RUN (one in flight at a time) with the run's own cgroup leaf; it forks the
run's child, which takes the request exactly as a daemon child does
(`velo_daemon_child_setup`), takes back the main path's signal dispositions,
replays the captured stderr (the front end's warnings, in their place) and
continues `run_lang_file` from the compiled program with its own program
arguments (`velo_lang_run_vm_prepared`). The program process reaps it and
reports STARTED and EXIT; the daemon relays them. A runaway front end kills
one program process; the daemon learns why from the leaf.

- **The key.** A request reuses a program process only when all of these
  are equal: the build (every client passed HELLO against this daemon's own
  identity, so every entry is this build's); the request's directory (device
  and inode of the cwd descriptor); the argv strings up to and including the
  program's path, byte for byte (the process's READY says how many: they are
  what `cli_parse` read, so every option is in the key); and every `VELO_`
  environment variable, byte for byte and in order. The front end and the
  main path before the run read no other variable (`getenv` across
  `src/velo/lang`, `cli.c`, `main*.c`); the rest of the environment reaches
  each run, so a per-invocation variable (a systemd scope's `INVOCATION_ID`)
  does not defeat the cache.
- **The files, before every run.** The program process opens every file of
  the module graph through the path its front end used (embedded stdlib
  modules aside: they are the binary's) from the run's directory, and
  compares its bytes with the bytes the front end read (the lexer's copy).
  Not a hash and not a time: any difference, a file now missing, a symlink
  now pointing elsewhere or not a regular file is STALE: the run goes to a
  new program process and the old one drains (it exits after its last run).
  An import resolves to the stdlib or to one path under the entry file's
  directory, and a front end that failed (a missing module included) is
  never cached. The front end's NEGATIVE lookups are part of the entry too:
  every module file and package directory its search looked for and did not
  find (the loader's `velo_lang_loaded_absent`) is probed again from the
  run's directory, and one that now exists is STALE. So a module file
  created later beside a package directory a cached program imports from
  (`gpu.velo` beside `gpu/`, a load error since docs/packages-design.md
  DEC-PKG-3) is noticed on the next request. A load whose probes could not
  all be recorded (out of memory) is not cached.
- **Only a plain run is cached.** The daemon sends a request to the cache
  only when its first non-option argument is a `.velo` file and no option
  before it names a mode, a log, a root or a plugin directory; the program
  process then decides on the parsed CLI (`daemon_cacheable` in `main.c`:
  no compile mode, query, `--debug`, `--dap`, `--log-file`, `--syslog`,
  `--file-root`, `--plugin-dir`, `VELO_MEMSTATS`, `VELO_CHECK_STATS`) and
  after the front end (it checks and compiles, wrote nothing to stdout).
  Anything else declines: the process exits before READY and the request runs
  the uncached way, so a mode reached through its `VELO_` variable, and a
  program that does not check, cost one extra fork each time. A miss is never
  wrong.
- **Bounds.** 16 cached programs, the least recently used drained past that;
  64 program processes in all; a RUN over 64 KiB (its environment) runs
  uncached. A program process that dies takes its started runs with it (their
  clients get 125, "the program process of this run died"); a request it held
  but had not started is routed again once, then runs uncached.
- **Signals reach the right process.** A cached run is its program
  process's child, and the daemon signals it by pid (its group). The
  program process reports a run's end without reaping it (`waitid` with
  `WNOWAIT`) and reaps it only at the daemon's REAP, which the daemon sends
  once it has the EXIT and will signal that run no more; until then the
  zombie holds the pid and the group's id. The daemon signals a cached run
  only while its program process lives (a dead one's runs were orphaned and
  reaped by someone else). Left open: the program process dying between that
  check and the signal while the run's pid comes round in the same instant.
- **A front end that never ends** (a module that is a FIFO whose writer
  sends nothing) is killed at `--serve-front-end-deadline-ms` (default
  60000, 100 to 86400000), with a line in the daemon's log; the requests it
  held run uncached, exactly as a direct run would (blocked on the same
  FIFO, if it still blocks). There is no negative cache: the next request
  for that program starts a new program process, which holds a slot until
  its own deadline.
- **Module init hooks.** A run's child is forked from the program process
  after `velo_module_init_all`: whatever a static module's `module_init`
  made (a descriptor, which the child closes; a thread, which the fork
  drops; a pid it kept) is not the run's own. So a program process in which
  any hook ran declines (`main.c`; the count is
  `velo_module_init_all`'s return, pinned in `test_module.c`), and those
  runs go uncached. Today's default build links no static module.
- **The front end's log lines are replayed as they were**, timestamps
  included: they say when the front end that the run reuses wrote them, and
  the replay is a byte copy of the captured stderr, where diagnostics and
  log lines interleave (restamping would mean parsing them apart). A cached
  run's log lines from its own run carry its own time.
- **The daemon's own identity must be exact.** `--serve` refuses to start
  when it cannot read its executable's file (the identity would be the
  version alone, shared by every build of it).
- **Measured (Linux desktop, Debug, a program importing six stdlib modules,
  2026-11-21):** direct 191 ms, attached cold 199 ms, attached warm 21 ms.
- Native builds later (#229: "later native builds"): the same key, the
  emitted binary as the cached artifact.

## The small client (DEC-229-11 a)

`velo --attach` is velo itself: it starts the whole binary (and, on a Linux
accel build, re-execs once for OpenBLAS's thread count, `tensoraccel.c`)
only to send a request. `veloattach` (`src/velo/attach_main.c`) is the
client and wire code alone (`daemon_client.c`, `daemon_wire.c`): no velo
library, no OpenBLAS, about 65 KiB.

- **`veloattach [velo options] prog.velo [args]`** sends its arguments as
  they are, as `velo --attach` with the same arguments would; with none it
  prints its usage and exits 1. `--attach-caged` (or `--attach-caged=<any>`,
  as velo's parser reads it) before the first `.velo` argument, or
  `VELO_ATTACH_CAGED` (velo's true spellings), refuses an uncaged daemon.
- **It speaks for the `velo` beside it**: its HELLO carries that binary's
  identity (`velo_apps_daemon_client_identity`), and the run's `argv[0]` is
  that binary's real path. So the daemon serves it only when the `velo` next
  to it is the daemon's own build. The cache keys on `argv[0]` too, so its
  runs share cached programs with a `velo --attach` started by that same
  absolute path only. Its own code is the same build's protocol: the two are
  built together (one build directory). Alone, or beside a velo that is not
  the daemon's, it exits 125 and says why. A request with nothing to run
  (no program, no mode) is refused by the daemon's child itself, as
  `velo --attach` refuses it.
- **Linux and macOS only** (it finds its own executable through
  `/proc/self/exe` or `_NSGetExecutablePath`). No Windows build has it;
  there `velo --attach` runs the program in its own process (below).
- **Measured** (2026-11-21; the Linux desktop, 32 threads, load 13 to 17;
  the Mac mini, 12 cores, load 3 to 4; 60 interleaved rounds from a clean
  environment, each process caged, median ms; the cache warm):

  | program | box, build | `velo prog.velo` | `velo --attach` | `veloattach` |
  | --- | --- | --- | --- | --- |
  | trivial | Linux Debug | 10.6 | 10.8 | 1.3 |
  | trivial | Linux Release | 9.5 | 9.8 | 1.3 |
  | trivial | Mac Debug | 3.0 | 2.9 | 1.4 |
  | trivial | Mac Release | 2.9 | 2.9 | 1.4 |
  | six stdlib imports | Linux Debug | 204 | 16.0 | 6.6 |
  | six stdlib imports | Linux Release | 98.9 | 16.1 | 6.3 |
  | six stdlib imports | Mac Debug | 152 | 4.8 | 2.9 |
  | six stdlib imports | Mac Release | 51.3 | 4.7 | 2.8 |

  A velo process from a shell pays the accel re-exec, so `velo --attach`
  costs what a direct run of a trivial program costs; the small client does
  not. (bench_lang_eval's own figures are lower for both velo columns: the
  harness's children inherit the `OPENBLAS_NUM_THREADS` its constructor
  sets, so they skip the re-exec.) The Mac has no re-exec; there the small
  client saves velo's own process start.

## Crash and cleanup

- `velo --serve` is foreground; it stops on SIGTERM, SIGINT or SIGHUP: it
  stops accepting, sends SIGTERM to every live child's group (SIGKILL after
  the grace), reports `EXIT` to their clients, unlinks the socket, releases
  the lock and exits 0.
- The lock file holds the daemon's pid for a reader; its `fcntl` lock is the
  truth (a pid alone can be reused). A second `--serve` finds the lock held
  and exits 1 naming the pid.
- A crashed daemon: lock released by the kernel, socket left behind (refused,
  then replaced by the next `--serve`), children killed on Linux by
  `PR_SET_PDEATHSIG` and on macOS by the child's kqueue `NOTE_EXIT` watcher
  (DEC-229-8). The client sees EOF on the connection and exits 125 ("lost
  the daemon").
- A child keeps the daemon's command line (`/proc` shows `velo --serve` for
  every run), so `pgrep -f 'velo --serve'` matches the runs as well.

## Paths

- `$XDG_RUNTIME_DIR/velo/` when `XDG_RUNTIME_DIR` is set (created 0700 if
  absent, verified as above), else `$TMPDIR/velo-<uid>/` (macOS's `TMPDIR` is
  already per user), else `/tmp/velo-<uid>/`. Inside: `daemon.sock` (0600:
  bound under umask 077) and `daemon.lock`.
- A path too long for `sun_path` (104 bytes on macOS, 108 on Linux) is refused
  with its length, never truncated.
- Tests point a daemon and its clients at a throwaway directory by setting
  `XDG_RUNTIME_DIR`; no extra option is needed in phase 1.

## Windows

The stated fallback: `velo --attach prog.velo` runs the program in-process,
as `velo prog.velo` does today, without a note (a note would change the
program's stderr). `velo --serve` exits 1 with "not available on Windows". The
named pipe with a DACL for the user's SID (#229, phase 1 for Windows) is a
later slice. The daemon and client sources build on Windows as stubs, so
MinGW and MSVC stay green and the wine gates see the fallback.

## Layers

All of it is TOOL code (the licence boundary in CLAUDE.md): nothing reaches
`velo_lang_rt` or an emitted app. Both halves live in `velo_apps`
(`daemon.c`, the server, `daemon_client.c`, and `daemon_wire.c` for what they
share), so the bench harness and `veloattach` can compile the client half
alone: those two files need no velo library. The executable's `main`
decides `--serve` before anything else runs and hands the server a callback,
`velo_main`, the main path the child runs on the request's argv.

## Bench mode (S4)

`bench_lang_eval` has a daemon section (`bench/bench_daemon.c`;
docs/bench-method.md, "Daemon mode"): it starts a daemon of its own under a
throwaway `XDG_RUNTIME_DIR` and times whole requests of a trivial program and
of one with stdlib imports, five ways: the direct `velo prog.velo` process,
the `velo --attach` client process, the `veloattach` process, and the
client half in the harness
(`daemon_client.c` and `daemon_wire.c` compiled into it, nothing of the
compiler; `velo_apps_daemon_client_identity` makes its HELLO the velo
binary's) with the cache warm and uncached. The lines end in `us`, so
`idle_bench.sh`'s `rows.tsv` and `bench_report.sh` pick them up unchanged;
the quick ladder case checks the exit status only, as today.

## Slices (one commit each, `(gitea #229)`)

- **S1**: the server and the client, fork per request, no cage, no cache.
  System test: a daemon started and stopped under a throwaway runtime dir;
  owner-only modes on the directory and socket; a stale socket replaced; a
  planted path (wrong owner or mode, a symlink) refused; output, exit status,
  a signal death, `SIGINT` forwarding and client death checked against a
  direct run; `HELLO` mismatch refused. The peer-uid refusal cannot be tested
  without a second uid: it is pinned by a unit test of the check's decision
  and by review. The security review of the socket handling (brief).
- **S2**: the per-request cage, Linux and macOS, with a cage-kill pin.
- **S3**: the program cache in program processes.
- **S4**: the bench mode.
Each proved on the Mac (lane l2) as well.

## Decisions for the user

- **DEC-229-1** Isolation: (b') fork a caged child per request from a
  single-threaded daemon that runs no user code. (a) deferred until #22 and
  phase 2's per-session state; (c) not in phase 1.
- **DEC-229-2** Names: `--serve`; `--attach <prog> [args]` with no `run`
  word; `serve` exempt from the environment alias; the cage-limit option's
  name to be proposed with S2.
- **DEC-229-3** Without a delegated cgroup: start with a loud "uncaged" line
  (recommended, so the daemon is usable on a box without systemd), or refuse.
- **DEC-229-4** Cache in caged per-program processes, not in the daemon.
- **DEC-229-5** A client that cannot reach a daemon exits 125 with a message;
  no silent local fallback (a fallback would hide a dead daemon from the very
  ladders that want it).
- **DEC-229-6** Signals forwarded: INT, TERM, HUP, QUIT. Not job control.
- **DEC-229-7** `--attach` serves every mode a direct run has (emit, queries,
  `--debug`), not only a plain run, since the child runs the ordinary path.
- **DEC-229-8** The macOS orphan gap: a follow-up, or close it in S1.
