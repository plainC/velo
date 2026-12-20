<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# --file-root: the file-system sandbox (backlog #80, security step 1)

*Design round 2026-09-04 (Fable, in-session); ALL DEC-80-* RULED the same
day (see below). Backlog #18 (capability security)
stays the destination; this is the ambient, process-wide first step whose
policy seam is where #18's file capability later attaches.*

## Census

- **THE CHOKEPOINT IS TIGHT.** `velo_file_reader_open` and
  `velo_file_writer_open` in `src/velo/core/file.c` (both the POSIX and
  Windows arms) are the ONLY opens the language surface reaches: their
  sole callers are core file.c itself and `src/velo/lang/file.c` (the
  `open`/read/write builtins and the `with <file>` desugar). Two
  functions, one seam — the policy is a root check inside them.
- **Velo's OWN io never touches that seam**: the loader reading `.velo`
  source, `--emit-c` writing output, the log file (`log.c`), plugin
  dlopens (`module_loader.c`) all open directly. So the natural scope of
  "the only location visible INSIDE velo" is the LANGUAGE surface — the
  sandbox governs what a velo PROGRAM can reach, not whether velo can
  compile it (a program cannot read /etc/passwd via `open()`; velo can
  still read the program's own source).
- **AF_UNIX socket paths are separate functions** —
  `velo_ipc_listen(path)` / `velo_ipc_connect(path)` (`ipc.c`, both
  arms) — coverable by the same check without touching the TCP forms.
- **openat2(RESOLVE_BENEATH) is available here** (kernel 7.x, header
  present): the kernel-enforced mechanism — the root held as a dirfd,
  every open resolved beneath it, symlinks contained, no TOCTOU.
- The CLI is the X-macro spec + a string-driven config seam
  (`velo_log_set_destination` is the precedent); the engine owns no
  policy — the executable parses `--file-root` and calls the core seam.
- **CORRECTION (80-1's adversarial review, S1): "THE CHOKEPOINT IS TIGHT" was
  WRONG.** A third, unguarded function reaches the language surface:
  `velo_file_stat` (called directly by `src/velo/lang/pathlang.c`'s
  `path.exists`/`is_file`/`is_dir`/`size` family, both backends). A
  sandboxed program could probe the existence/type/size of ANY host path
  through it. Closed in 80-1 itself (not deferred) by a stat-only sibling,
  `velo_file_stat_rooted` — see "80-1 — as landed" below. A FOURTH,
  lower-severity one remains, deliberately left open and documented rather
  than silently missed: `src/velo/lib/tz.c`'s `datetime` timezone lookup
  (`fopen(<zoneinfo root> "/" zone)`) IS reachable from a running sandboxed
  program (unlike the loader/log/plugin exemptions below, which are velo's
  OWN io) — but the path is confined to ONE zoneinfo root
  (`/usr/share/zoneinfo`, or `$TZDIR`, set by whoever LAUNCHES velo — the
  stdlib gives a program no way to set it) with its own traversal guard
  (`tz_name_ok`), and what it discloses is public system tzdata, not a
  user's files. A distinct, narrower justification from the loader's, not
  the same one — recorded here so it is not confused with the DEC-80-1(a)
  exemption below, and left as an explicit, named gap rather than an
  unspoken one.

## DEC-80-* — for the maintainer

**ALL SIX RULED (user, 2026-09-04): each item is decided AS ITS STATED
RECOMMENDATION** — language-surface scope, the tiered kernel-first
enforcement with documented fallback caveats, AF_UNIX coverage, refused
absolutes with root-relative resolution, the VELO_FILE_ROOT env seam for
generated programs, and the session-local chroot-presented cwd model.
The option lists below are the argument of record; slice 80-1 is
startable.

**DEC-80-1 — scope.** (a) **The language file surface only** (the two-
open seam; velo's own compiler/loader/log/plugin io exempt, documented
as such). (b) Everything including velo's own io — refused: velo could
not read the program it was asked to run. **Recommend (a).**

**DEC-80-2 — the enforcement mechanism.** (a) **Tiered, strongest
available**: Linux = `openat2(RESOLVE_BENEATH)` with the root as a
dirfd (kernel-enforced; `..` and symlinks contained by the kernel, not
by string logic); non-Linux POSIX fallback = realpath-then-prefix with
the TOCTOU caveat DOCUMENTED at the seam; Windows = canonicalize
(GetFullPathName) + prefix, same caveat. The mechanism in use is
observable (a --version/--help note or log line) so nobody assumes
kernel enforcement where the fallback runs. (b) realpath-prefix
everywhere — simpler, but discards the kernel guarantee where it is
free. **Recommend (a).** Escape attempts are PINNED security tests with
teeth: `..` traversal, a symlink pointing out of the root, an absolute
path, and (fallback arms) the caveat documented rather than pretended
away.

**DEC-80-3 — AF_UNIX socket paths.** (a) **Covered** — the consistent
reading of "the only location visible"; the check lands in the two ipc
path functions. (b) Exempt, documented as a hole. **Recommend (a).**

**DEC-80-4 — path semantics under the root.** (a) **Absolute paths are
REFUSED** ("an absolute path is not visible under --file-root") and
relative paths resolve against the ROOT (not the process cwd) — v1 has
no cwd notion; the root is the whole world. (b) Rebase absolute paths
chroot-style (`/x` means `<root>/x`) — surprising, and fakes a chroot
the process does not have. **Recommend (a)**; rebasing can be revisited
when cd/pwd land.

**Windows DOS device names (gitea #1582).** Windows (before 11, for the extension forms) opens `CON`, `PRN`,
`AUX`, `NUL`, `COM1`-`COM9` and `LPT1`-`LPT9` (also with a superscript digit,
and `CONIN$`, `CONOUT$`) as the device, whatever directory they sit in and
with or without an extension (`sub\nul.txt`), so the name never reaches a file
beneath the root. Under `--file-root` a rooted path with such a segment is
refused (`VELO_ERROR_FILE_DENIED`, `fs.ErrorKind.SANDBOX`, 1402) before
anything is opened, and a warning names the device ("'sub/nul.txt' names
the DOS device NUL, which no file beneath the root can have; refused").
The check is on Windows only and reads the path below the root, so a root
that is itself called `CON` still works; `velo_file_dos_device_name` is the
pure test. Pinned by `test_dos_device_names` and, on Windows,
`file_root_refuses_dos_device_names` (systest os_sessions).

**DEC-80-5 — how the policy reaches a generated native program** (it
links the same core file layer but parses no velo CLI). (a) **The core
seam reads a `VELO_FILE_ROOT` environment variable at first use, and
velo's own `--file-root` flag sets the same seam directly (flag wins
over env within velo)** — one implementation; a generated program is
sandboxed by running it with the env var, documented. (b) A
compiled-in root when emitted under a rooted velo — surprising action
at a distance, refused. (c) Nothing — generated programs are outside
the sandbox, documented as a hole. **Recommend (a).**

**DEC-80-6 — the cd/pwd/ls model (the maintainer's sequenced follow-up).**
`ls` needs a directory-enumeration surface that does not exist (a
readdir core reader + @native row, the uptime_ns recipe, built
POLICY-FOLLOWING from birth). `cd`/`pwd` need a cwd: (a) **a
SESSION-LOCAL cwd in the shell** (never chdir(2) — the process cwd is
velo's own business), with `pwd` presenting the path ROOT-RELATIVE
(chroot-style: the root prints as `/`) and relative opens resolving
against it. (b) chdir(2) — leaks the sandbox abstraction and mutates
process state every command. **Recommend (a).** The commands are
modules/ slices on the echo/ps pattern once the surface exists.

## The slice ladder (once ruled)

- **80-1** — the seam (`velo_file_set_root` + the check in the two
  opens, Linux openat2 arm + documented fallbacks), the `--file-root`
  CLI row, the `VELO_FILE_ROOT` env read, and the ESCAPE-TEST pins
  (.., symlink-out, absolute; teeth by replanting a bypass).
- **80-2** — AF_UNIX coverage (the two ipc path functions) + pins.
- **80-3** — the readdir surface (core reader + @native row +
  policy-following) + `ls` (modules/ pattern).
- **80-4** — the session cwd + `cd`/`pwd` (chroot-style presentation)
  + relative-open resolution against it.

Each Sonnet-sized; 80-1 is the security-sensitive one and its review
must probe the escape tests adversarially.

## 80-1 — as landed

Shipped as designed, with one census correction and one hygiene fix found
while building it:

- **The census's "loader opens directly" was wrong** — `loader.c` actually
  reads a module's source through `velo_file_read_all`, which itself calls
  `velo_file_reader_open`. Routing THAT through the sandbox unmodified would
  have made `--file-root` refuse velo's own absolute script path the first
  time anyone passed one — caught by hand-testing the CLI end to end, not by
  a unit test, since no existing test drives the loader with a root active.
  Fixed by giving `velo_file_reader_open` a shared `velo_file_reader_bind`
  helper (open-then-check vs. size-the-buffer) and having
  `velo_file_read_all`'s task call the raw, UNSANDBOXED `open()` directly —
  it is velo's own io (the loader, and the debug REPL's program-load path),
  never the language's `open()` builtin, which still goes through
  `velo_lang_file_open`/`_open_write` → the two checked entry points
  unchanged.
- **The seam**: `velo_file_set_root(path)` (`file.h`/`file.c`) opens and
  validates the root IMMEDIATELY (fail fast on a bad `--file-root`
  argument), holding it as a directory fd on Linux. A lazy,
  exactly-once-per-process `VELO_FILE_ROOT` env read
  (`velo_file_root_ensure_configured`, CAS-guarded so concurrent early
  opens in a generated program cannot race the check) covers a generated
  native binary, which parses no velo CLI; an explicit call — including an
  explicit `NULL` — always wins over the environment from then on
  (DEC-80-5). `velo_file_root_active()` / `velo_file_root_is_kernel_enforced()`
  expose the state for diagnostics and tests.
- **Enforcement, tiered as designed**: Linux resolves every checked open via
  a raw `syscall(SYS_openat2, root_dirfd, path, &how)` with
  `RESOLVE_BENEATH` (not glibc's own wrapper, which is a recent addition —
  the raw syscall keeps working on an older glibc where the symbol is
  absent); `EXDEV` maps to the new `VELO_ERROR_FILE_DENIED`, `EAGAIN` (a
  rename or mount racing a `..` of the walk) retries the walk a bounded
  number of times, `ENOSYS` (a
  pre-5.6 kernel or a seccomp filter) downgrades the process to the
  fallback and logs once. Every other POSIX platform, Windows, and a
  downgraded Linux process use realpath-then-prefix (Windows:
  `GetFullPathNameA`, which is lexical-only and does not resolve reparse
  points — documented as an extra, platform-specific weakness on top of the
  shared TOCTOU caveat). `VELO_FILE_ROOT_FORCE_FALLBACK` (env, undocumented
  in `--help`, the `VELO_BITOPS_FORCE_SOFTWARE` precedent) forces the
  fallback even where openat2 works, so this box's own kernel does not
  leave the weaker arm untested.
- **Path semantics**: an absolute path is refused with the new
  `VELO_ERROR_FILE_DENIED` (1402, after `VELO_ERROR_FILE_OPEN` 1400 /
  `VELO_ERROR_FILE_READ` 1401 — nothing existing renumbered, since a lang
  test pins `VELO_ERROR_FILE_OPEN == 1400` verbatim); a relative path joins
  against the root, never the process cwd (pinned by planting a
  same-named decoy file in the test binary's own cwd).
- **A finding worth keeping in mind, not a bug**: on Linux the fallback's
  explicit `path[0] == '/'` refusal is *redundant* for actual escape
  prevention — `RESOLVE_BENEATH` independently refuses an absolute
  `pathname` argument, and the fallback's own `snprintf("%s/%s", root,
  path)` join happens to fold an injected absolute path into a harmless
  extra segment under root (a middle `//` is not a POSIX path reset) rather
  than escaping. Removing the explicit check (planted and reverted) only
  degrades the FALLBACK arm's answer from `VELO_ERROR_FILE_DENIED` to a
  plain `VELO_ERROR_FILE_OPEN` for that one case — never an actual escape —
  but the check stays: DEC-80-4 promises a *distinguishable* refusal, not
  merely a safe one.
- **Teeth**: `tools/teeth_run.sh -t test_file -r
  './build/tests/unit/test_file' -a 'velo_file_set_root' src/velo/core/file.c
  include/velo/file.h` — reverting the seam files to HEAD fails the BUILD
  (exit 91), since the escape-pin tests cannot even compile without the new
  API; the strongest form of "the sandbox vanishes". Separately, hand-planted
  bugs in a scratch copy (never committed) confirmed the specific
  mechanisms: neutering the fallback's `under_root` prefix check fails
  exactly the tests that exercise the fallback arm (the ones under
  `VELO_FILE_ROOT_FORCE_FALLBACK`, isolated to just those once `tearDown`
  was fixed to unconditionally `unsetenv` it — a first version of that test
  left the var set across a FAILING assertion, since Unity's `TEST_ASSERT_*`
  longjmps past a test's own trailing cleanup but never past `tearDown`,
  and one real failure cascaded into unrelated-looking ones downstream).
- **Scope note for 80-2/80-3/80-4**: `velo_ipc`'s two path functions,
  directory enumeration, and cwd/`cd`/`pwd` are UNTOUCHED by this slice, as
  designed — `velo_file_root_open` is the one new chokepoint and nothing
  outside `velo_file_reader_open`/`velo_file_writer_open` calls it yet
  (`velo_file_stat_rooted`, added below for S1, is a second, narrower one:
  resolve + prefix-check, no fd).

## 80-1 — adversarial review resolution

A first pass shipped with one BLOCKER (a live, demonstrated escape) and two
Should-fixes; all three resolved, plus both nits, before landing:

- **B1 (BLOCKER, fixed) — the fallback arm's CREATE path followed a
  pre-existing symlink at the LEAF.** `velo_file_writer_open` always passes
  `for_create=true`, and the old code checked only the target's PARENT
  directory, then opened the literal joined path with no symlink guard. A
  symlink planted INSIDE the root and pointing OUTSIDE it — a real,
  pre-existing target, or a dangling one — was silently followed by
  `open()`/`_open()`'s own resolution, writing/creating outside the sandbox
  with **no race required** (demonstrated live: `PWNED_BY_SANDBOX_ESCAPE`
  written to a file outside the root through a symlink under it). The
  kernel arm (`RESOLVE_BENEATH`) always refused both shapes; only the
  fallback — the ONLY arm on Windows — was vulnerable, and it shipped with
  zero test coverage for exactly this case.

  Fixed by checking whether the JOINED path already exists BEFORE deciding
  which check to run: POSIX `lstat` (never follows), Windows
  `GetFileAttributesA`. Nothing there → the original parent-only check
  (an ordinary new-file create). Something there and POSIX can `realpath`
  it → resolve and prefix-check the FULL LEAF, exactly like the read
  branch — this is what keeps "overwrite a real file already inside the
  root" working. Something there but POSIX's `realpath` CANNOT resolve it
  (a dangling symlink — the target itself does not exist) → refused
  outright as `VELO_ERROR_FILE_DENIED`: an unresolvable leaf that `lstat`
  proves exists is never an ordinary "create failed", so it is a denial,
  not `VELO_ERROR_FILE_OPEN`. Windows has no `realpath` equivalent that
  resolves reparse points at all (the existing, documented lexical-only
  limitation of `GetFullPathNameA`), so its version is stricter still: an
  existing REPARSE POINT at the create target is refused unconditionally,
  never resolved — there is nothing safe to resolve it against on that
  platform. Verified live against the review's exact probe shapes (a
  real-target and a dangling symlink, both arms): both refused with
  `VELO_ERROR_FILE_DENIED`, and the outside file/absence stayed untouched.
  Pinned by `test_root_refuses_symlink_escape_on_create` (default arm) and
  `..._forced_fallback` (the arm that was actually broken), mirroring the
  read-side symlink pair; teeth confirmed by re-planting the old
  parent-only logic in a scratch copy — the forced-fallback pin alone
  fails (1402 expected, 0 got), isolated, no cascade.

- **S1 (Should-fix, resolved with code) — a THIRD unguarded filesystem
  entry point.** `src/velo/lang/pathlang.c`'s `path.exists`/`is_file`/
  `is_dir`/`size` family called `velo_file_stat` directly, on both
  backends, letting a sandboxed program probe existence/type/size of ANY
  host path. Closed by `velo_file_stat_rooted` (`file.h`/`file.c`, both
  arms): with no root, identical to `velo_file_stat`; with a root, an
  absolute or escaping-relative path answers EXACTLY as an absent path
  would (every field zeroed, still `VELO_SUCCESS`) rather than inventing a
  new fallible surface — the four `path.*` functions are plain `bool`/`int`
  natives that have never had one, and their own callers already discard
  `velo_file_stat`'s return code today, so a stat failure was already
  invisible to the language before this slice existed. Deliberately uses
  the portable resolve-then-prefix-check on EVERY platform, kernel-enforced
  open mechanism or not: a metadata query is not a content read/write, so
  the TOCTOU window an actual open() must close does not carry the same
  stakes here. `pathlang.c`'s `velo_pathlang_stat` now calls it instead of
  `velo_file_stat`. Pinned at the core seam
  (`test_stat_rooted_hides_outside_reports_inside`); the language-level
  wiring (the one-line call-site swap) was additionally verified live
  through the actual `path` module (`from path import exists, is_file,
  size`): `/etc/passwd` reads as `exists=False, is_file=False, size=0`
  under a root, a legitimate in-root path unaffected, both unaffected
  rootless.
  `path.is_symlink` (gitea #1350) joined the family later through
  `velo_file_is_symlink_rooted`: it asks `velo_file_stat_rooted` first and
  answers `False` for anything that reads as absent, then `lstat`s the
  root-joined path, so it tells a sandboxed program nothing the stat family
  does not (pinned in `test_pathlang_dir.c`'s `test_is_symlink_rooted`).
- **S2 (Should-fix, fixed) — the env arm degraded SILENTLY.** DEC-80-5's
  whole purpose — sandboxing a generated native binary via
  `VELO_FILE_ROOT` — was exactly the one deployment shape where a broken
  value (empty, nonexistent, or a file) fell back to fully unrestricted
  with ZERO diagnostic output: `VELO_WARNING` is a no-op until
  `velo_log_set_destination` has run, which a generated binary (no CLI)
  never does. Fixed by writing directly to `stderr` via `fprintf` in
  `velo_file_root_ensure_configured` (both arms), mirroring what `main.c`
  already does for the CLI flag's own failure, and by treating an
  explicitly-set-but-EMPTY `VELO_FILE_ROOT` as a reportable
  misconfiguration rather than silently equivalent to unset. Verified live
  against the review's exact three probes (empty / nonexistent / a file,
  via a real standalone native binary so the lazy env path is actually
  exercised) — all three now print a `velo: VELO_FILE_ROOT=… running
  UNRESTRICTED` line. Pinned by `test_env_var_misconfigured_root_is_loud`,
  which needed a FRESH PROCESS (the lazy check fires once per process, and
  every other test in the binary already consumes it): this binary re-execs
  itself into a one-shot probe mode (`VELO_TEST_FILE_S2_PROBE`), and the
  parent captures the child's stderr through a new `velo_capture_stderr_*`
  pair in `tests/test_helpers.h` (the `velo_capture_stdout_*` idiom's twin
  — redirecting fd 2 in the parent is inherited by `system()`'s child
  exactly as it would be by any other fork+exec).
- **N1 (nit, taken)** — `test_env_var_root_before_any_other_open` now
  asserts `!velo_file_root_active()` before doing anything else, naming the
  ordering constraint directly if it is ever violated.
- **N2 (nit, checked)** — the "redundant absolute-path check" finding below
  is about a DIFFERENT case than B1 (which was never a race — a static,
  always-reproducible missing check, now fixed) and was not reworded; the
  seam's actual TOCTOU-caveat comments (`file.c`) already scoped the race
  to "between the realpath() and the open() a path component could be
  replaced", which never covered an unchecked leaf and needed no change.
- **N3 (nit, taken)** — the `tz.c` census correction above.

## 80-2 — as landed

AF_UNIX socket paths (DEC-80-3: covered), with one design correction found
during the census and a documented, permanent limitation rather than a
deferred one:

- **The census's assumption that the check could reuse `velo_file_root_open`
  unchanged was wrong.** That function OPENS and returns an fd; `bind(2)` and
  `connect(2)` take a path and never open anything the caller receives a
  handle to, so there is no fd-returning primitive to protect. Worse,
  `velo_ipc_listen`/`velo_ipc_connect` (`ipc.c`) are called from TWO places:
  the language surface (`native.c`'s `connect`/`listen` builtins, and
  `cgsock.h`'s `velo_cg_{listen,connect}_unix` for the C backend) AND velo's
  OWN io — `main.c`'s `--shell` client/server rendezvous socket, an absolute
  path under `$XDG_RUNTIME_DIR` (or `/tmp`). Putting the check straight
  inside `velo_ipc_listen`/`velo_ipc_connect` would have refused that
  absolute rendezvous path the moment `--shell --file-root` were combined —
  the EXACT trap 80-1 already hit once with the loader's own file read (see
  the census correction above). Fixed the same way: `velo_ipc_listen` /
  `velo_ipc_connect` stay UNCHECKED and are still what `main.c` calls
  directly; two NEW functions, `velo_ipc_listen_rooted(path)` /
  `velo_ipc_connect_unix_try(path)` (`ipc.c`/`ipc.h`), resolve+validate the
  path first and then call the plain ones — and it is THESE the language
  surface calls instead, at all four sites (native.c's two AF_UNIX arms,
  cgsock.h's two `_unix` shims; the TCP forms are network, not filesystem,
  and are untouched). Verified live, not just by inspection: `velo --shell
  --file-root <dir>` still starts and serves `help` normally (the rendezvous
  socket lands wherever `$XDG_RUNTIME_DIR`/`/tmp` says, unaffected), while a
  `.velo` program's own `listen("probe.sock")` under the same root lands
  INSIDE it and a `connect("../outside.sock")` is refused, on both the VM and
  the native (`--emit-c`, compiled and run) backend — the same C core
  (`ipc.c`) backs both, so there is no cross-backend divergence to catch
  here.
- **One-copy resolver, reused, not re-derived.** `velo_file_root_resolve_path`
  (`file.h`/`file.c`, both platform arms) is the new function the two `_rooted`
  ipc wrappers call. It reuses 80-1's resolve+prefix-check core rather than
  re-deriving it: the POSIX arm's inline logic in `velo_file_root_open`'s
  fallback branch and in `velo_file_stat_rooted` was ALSO not yet one copy —
  each had its own inline realpath-then-prefix block — so this slice first
  extracted that core into `velo_file_root_check_joined` (POSIX) and its
  Windows twin (the `GetFullPathNameA`/`GetFileAttributesA` equivalent), and
  rebuilt `velo_file_root_open`, `velo_file_stat_rooted`, AND the new
  `velo_file_root_resolve_path` on top of the one shared helper per platform.
  `test_file`'s full pre-existing pin suite (22 tests, all of 80-1's escape
  tests included) passed unchanged after the extraction, confirming it is a
  refactor and not a behaviour change.
- **AF_UNIX has NO kernel-enforced beneath-root primitive, on any platform,
  permanently — this is not a fallback, it is the ONLY mechanism** (the
  census's predicted subtlety, confirmed). A file open gets `openat2`'s
  `RESOLVE_BENEATH`, resolved and enforced entirely inside the kernel with no
  window between "checked" and "used". There is no `bindat()`/`connectat()`
  taking a root-relative dirfd the way `openat()` does, on Linux or anywhere
  else — so `velo_file_root_resolve_path` NEVER runs the kernel arm even on a
  box where the file-open seam does: it always does realpath (POSIX) /
  `GetFullPathNameA` (Windows) then a prefix compare, hands the caller the
  validated (but not re-resolved) JOINED path, and the caller's own
  `bind()`/`connect()` runs against that path afterward. That is a real,
  permanent TOCTOU-shaped window on every platform, stated here rather than
  glossed over: between the check and the syscall, a path component COULD in
  principle be swapped. `velo_file_root_is_kernel_enforced()` continues to
  describe only the FILE-open seam, exactly as before — it must never be read
  as also describing socket paths, and nothing in the socket path calls it or
  implies otherwise (the observability rule 80-1 established: never claim a
  stronger guarantee than what actually ran).
- **`bind()` and `connect()` have DIFFERENT symlink exposure, established by
  probing live rather than assumed — the census's third predicted subtlety,
  confirmed with a measurement.** A probe program (planted in scratch, never
  committed) built a dangling symlink inside a sandboxed directory pointing
  at a nonexistent path outside it and called `bind()` straight at the
  symlink: `bind()` refused with `EADDRINUSE` and created NOTHING at the
  symlink's target — unlike `open(O_CREAT)`, which happily follows a
  dangling symlink and creates the target, `bind()`'s creation path (kernel
  `filename_create`, the same one `mkdir()`/`mknod()` use) never follows a
  symlink at the final component at all; ANY existing node there, symlink or
  not, dangling or not, is `EADDRINUSE`. So `listen()`'s escape surface is
  narrower than a file create's by construction, and the seam's `for_create`
  policy (denying an existing leaf that resolves outside the root, exactly
  like `velo_file_root_open`'s B1 fix) is a defense in front of a syscall
  that was already safe on this axis — pinned anyway
  (`test_ipc_root_refuses_symlink_escape_bind`), both because "the kernel
  happens to be safe here" is not a promise this repo makes ABOUT `bind()`
  going forward, and because the pin's assertion is about OUR check refusing
  before any syscall runs, not about what the syscall itself would have
  done. `connect()`, by contrast, resolves an existing node the ordinary way
  and DOES follow a symlink at the leaf — verified the same way (a live
  socket outside the root, a symlink to it inside), so a naive `connect()`
  reached the outside peer with zero syscall-level protection; this is the
  case the seam actually EXISTS to close, pinned by
  `test_ipc_root_refuses_symlink_escape_connect`.
- **Pins** (`tests/unit/test_ipc.c`, POSIX-only — AF_UNIX does not exist on
  the Windows arm; ipc.c's Windows stub for both new functions is `(void)path;
  return -1;`, matching the plain functions' own stubs, and the whole file
  still builds under `tools/win_build.sh`): `..` traversal refused for both
  `listen` and `connect`; an absolute path refused for both, including one
  that would resolve to the same place as a legitimate root-relative path
  (DEC-80-4(b) — no rebasing, ever); the symlink-escape pair above; a
  legitimate path inside the root round-trips end to end (listen, connect,
  accept); and a no-root regression case proving the two `_rooted` entry
  points behave BYTE FOR BYTE like the plain ones (an absolute `/tmp` path
  still works) when no sandbox is active.
- **Teeth**: `tools/teeth_run.sh -t test_ipc -r
  './build/tests/unit/test_ipc' -a 'velo_ipc_listen_rooted' src/velo/core/ipc.c
  include/velo/ipc.h src/velo/core/file.c include/velo/file.h
  src/velo/lang/native.c include/velo/lang/cgsock.h` — reverting the seam
  files (but not the new test file) to HEAD fails the BUILD (exit 91): the
  new pins call `velo_ipc_listen_rooted`/`velo_ipc_connect_unix_try`, which
  cease to exist the moment the revert lands, so — mirroring 80-1's own
  strongest teeth form — the sandbox cannot silently vanish here; the tests
  cannot even compile without it.
- **The distinct denial code (review resolution)**: a `--file-root`
  refusal of a socket path now returns the `VELO_IPC_DENIED` sentinel
  (distinct from the plain `-1` a real `bind()`/`connect()` OS failure
  yields), which both backends surface as `VELO_ERROR_FILE_DENIED` in the
  `Socket ! IoError` — so a program can tell "your sandbox forbids this
  path" from "the peer isn't listening" / "address in use", the same
  distinction the file arm already threads. Not a security change (both
  fail closed); a diagnosability one.
- **The abstract-socket / embedded-NUL question (review, confirmed benign
  by construction, not luck)**: a Linux AF_UNIX *abstract* socket is named
  by a `sun_path` beginning with a NUL byte and has NO filesystem path for
  any sandbox to police. Can a velo program reach one under `--file-root`
  to bypass the check? No, structurally: a NUL cannot enter a string
  literal (`string.c`'s unescape knows no `\0`), only at runtime via
  `chr(0) + "..."`; but every C-string consumer (`nat_dup_cstr`) truncates
  at the first NUL, so a leading `chr(0)` makes the path the EMPTY string,
  which `velo_file_root_resolve_path` joins to `"<root>/"` — an ordinary
  absolute path whose first byte is `/`, never the leading NUL an abstract
  socket requires. So the resulting `sun_path` can never begin with NUL
  while a root is active; the vector is unreachable through the `_rooted`
  entry points. (With NO root, `chr(0) + "x"` DOES make an abstract socket,
  as it always has — unrestricted, and abstract sockets have no path for a
  sandbox to govern anyway.) Recorded because the reasoning leans on
  `nat_dup_cstr`'s truncate-at-first-NUL behavior staying that way.
- **Scope note for 80-3/80-4**: directory enumeration and cwd/`cd`/`pwd`
  remain untouched, as designed.

## 80-3 — as landed

The readdir surface (DEC-80-6) plus `ls`, with one design IMPROVEMENT over
the census's own prediction rather than a correction:

- **The census expected readdir to have no kernel-enforced beneath-root
  primitive, the AF_UNIX shape — WRONG, and better than predicted.** 80-2's
  own text reads "there is no `bindat()`/`connectat()` taking a root-relative
  dirfd the way `openat()` does", and the natural first guess for `opendir`
  was the same permanent gap. It is not: `openat2(..., O_DIRECTORY,
  RESOLVE_BENEATH)` opens a DIRECTORY exactly like it opens a file, and
  POSIX's `fdopendir(3)` turns any already-open directory fd into a `DIR *`
  stream with no further path resolution at all. So the new core function,
  `velo_file_readdir_rooted` (`file.h`/`file.c`), reuses
  `velo_file_root_open` UNCHANGED — the same chokepoint
  `velo_file_reader_open` calls — with `O_DIRECTORY`, then `fdopendir`s the
  fd it returns. On Linux this is genuinely kernel-enforced with NO TOCTOU
  window, the same guarantee a file read gets, not a downgraded one; on
  every other platform it falls to the same portable resolve-then-check
  fallback file opens already use. `for_create` is `false` (the
  `connect()`-style arm): the target must already exist and resolve under
  the root, a symlink at the leaf followed and then checked, exactly like a
  read. This is a strictly BETTER outcome than the AF_UNIX case, not a
  variant of it, and is recorded here so the two are not conflated: sockets
  have no beneath-root primitive on ANY platform, permanently; a directory
  open does, wherever a file open does.
- **The Windows arm has no such primitive either way** (as the census
  predicted) and resolves through `velo_file_root_resolve_path` first —
  the same function the AF_UNIX wrappers use — before enumerating the
  validated (joined, unresolved) path with `FindFirstFileA`/`FindNextFileA`.
  The same TOCTOU caveat every other Windows entry in this seam carries
  applies here too.
- **The type marker never resolves a symlink, on either platform, ever —
  narrower than the leaf-escape check above and closing a DIFFERENT leak.**
  `is_dir` reads the directory ENTRY's own reported type (POSIX `d_type`,
  refusing to fall back to a `stat()` even when `d_type` is `DT_UNKNOWN`;
  Windows' `dwFileAttributes`, which describes a reparse point's own node
  and never follows it) rather than resolving anything. Without this, a
  symlink planted INSIDE the root pointing at a directory OUTSIDE it would
  let a sandboxed program learn "that path exists and is a directory"
  merely by listing the directory it sits in — a narrower, cheaper probe
  than the leaf-escape case (no attempt to READ the target, just to name
  its type), and the escape-test pins below treat it as a distinct
  property to hold rather than a corollary of the leaf check.
- **The cursor is a FIXED per-thread latch, never a lazily-allocated one —
  the SAME reason `debug.tasks_*`'s header gives, applied to a source walk
  that is NOT itself capacity-bounded.** `velo_file_readdir_rooted` returns
  an ordinary dynamically-sized listing (a directory has no scheduler-report
  -style fixed ceiling); `path.dir_request` (`pathlang.h`/`pathlang.c`)
  copies it into a fixed thread-local buffer and frees the dynamic listing
  BEFORE RETURNING, so nothing allocated ever survives to thread exit —
  C11 has no portable thread-local destructor, so anything that did would be
  a real, LSan-visible leak, not a stale one. A directory with more entries
  than the latch holds is TRUNCATED, never overflowed, and
  `path.dir_truncated()` reports how many more — "a count, never a silent
  drop", `tasks_truncated()`'s own contract.
- **`dir_name` is the `path` module's first str-RETURNING row**, on
  `debug.frame_name`'s exact two-symbol shape (the C backend's cname mints a
  `velo_cgstr` in the caller's arena; the VM's `_bytes` sibling hands back
  borrowed bytes its native wrapper copies into the VM's own pool) —
  both backends reach the SAME C either way, so `tests/unit/
  test_pathlang_dir.c` pins the two symbols' agreement directly, the
  blindness a language-level parity case has for exactly this reason.
- **No new stdlib module.** `path.velo`'s own header already predicted this
  slice almost verbatim ("`exists()`, `is_dir()` and directory iteration are
  a separate concern — they need `stat` and a directory reader with a
  Windows arm, which the file layer does not yet have") — so the four new
  rows (`dir_request`/`dir_truncated`/`dir_name`/`dir_is_dir`) extend `path`
  rather than founding a new module, keeping `docs/lang/naming.md`'s
  16-module stdlib count unchanged. Family-prefixed (`dir_*`) on the
  `tasks_*`/`array_*` precedent, recorded in `naming.md` alongside them.
- **`ls.velo` needed no `sort.sorted`.** The stdlib generic could not be
  instantiated at `DirRow`, a struct type declared in the CALLING module —
  monomorphizing a stdlib generic body against a caller-declared struct is
  not visible from `sort.velo`'s own scope (`unknown type 'DirRow'`, probed
  live) — a cross-module generics gap this slice's scope does not include
  fixing. `ls.velo` hand-rolls an insertion sort by name instead; a
  directory's entry count is small enough in practice that O(n²) costs
  nothing real.
- **`ls` has no cwd (backlog #80 slice 80-4's own scope), and needs no
  special-casing for that.** A bare `ls` lists `"."` literally; DEC-80-4's
  own resolution rule already answers correctly for both cases with no
  branch in `ls.velo` — relative resolves against the ROOT when
  `--file-root` is active (so `"."` names the root, the whole visible
  world) and against the ordinary process cwd otherwise (so `"."` is the
  honest DEC-80-6(a) answer with no root active). Verified live both ways.
- **Pins**: `tests/unit/test_file_readdir.c` (POSIX-only — every escape
  fixture plants a real symlink, so it is excluded from the Windows build
  entirely rather than guarded in-file, the `test_log.c` precedent; the
  Windows ARM of `velo_file_readdir_rooted` itself still compiles under
  `tools/win_build.sh`) covers the core seam: lists inside a rooted
  directory, refuses `..` / absolute / a symlink escape on BOTH enforcement
  arms (forced fallback included), and pins the type-marker property
  directly (a symlink to a REAL, inside-the-root directory still reads
  `is_dir = false`). `tests/unit/test_pathlang_dir.c` (portable — a small
  `_mkdir`/`mkdir` shim, no symlinks) pins the `@native` cursor's own
  contract: the two-symbol str-return agreement, the `-1`/`-2` error split,
  latch-clearing on a negative return, out-of-range totality, and that a
  directory with far more entries than the latch's capacity is fully
  accounted for between `dir_request`'s return and `dir_truncated()`.
  `dir_root_escape_refused` (`tests/system/run_tests.py`, over
  `tests/system/fixtures/dir_root_escape.velo`) is `file_root_escape_refused`'s
  sibling: the CLI end-to-end pin that a real `--file-root` run refuses `..`
  through readdir, not just through `open()`. `shell_ls_lists_directory` /
  `shell_ls_no_such_directory` (over a small checked-in fixture,
  `tests/system/fixtures/ls_fixture`) are the `date`/`uptime` SHAPE-pin
  precedent applied to a filesystem-dependent command rather than a
  time-dependent one.
- **Teeth**: `tools/teeth_run.sh -t test_file_readdir -t test_pathlang_dir
  -r './build/tests/unit/test_file_readdir && ./build/tests/unit/test_pathlang_dir'
  include/velo/file.h src/velo/core/file.c include/velo/lang/pathlang.h
  src/velo/lang/pathlang.c` — reverting the seam files to HEAD fails the
  BUILD (exit 91): neither test file can even compile without the new
  types/functions, the same strongest form 80-1/80-2 established. A
  hand-planted mechanism check (scratch copy, never committed) went
  further, replacing `velo_file_readdir_rooted`'s ONE call to
  `velo_file_root_open` with a raw, unchecked `opendir(path)`: every
  root-behaviour pin failed, and the security-relevant ones failed in the
  dangerous direction specifically — `test_rooted_absolute_is_minus_two`
  read back `128` (an actual, live enumeration of `/etc`) instead of `-2`,
  and the `..`/symlink pins reported the wrong error code (`1400`,
  `VELO_ERROR_FILE_OPEN`, in place of `1402`,
  `VELO_ERROR_FILE_DENIED`) rather than merely failing to compile — proving
  the ONE reused call, not just the surface's existence, is what does the
  work.

## 80-4 — as landed

The session cwd plus `cd`/`pwd`, closing the file-root ladder. Built as (A),
not (B) — the scope question the slice brief itself raised — with the
census that settled it, plus one link-time discovery neither the census nor
the design doc predicted.

- **(A) vs (B), settled: the session cwd is a SHELL AFFORDANCE, and the core
  seam stays cwd-free.** The brief's own tension — DEC-80-6 says "relative
  opens resolve against it [the session cwd]" while also saying "session-
  local... in the shell" — resolves in favour of (A) once the actual
  callers are counted: the language surface's relative-path resolution
  (`open()`, `dir_request()`, `path.exists()` and the rest) is reached by a
  velo PROGRAM, and a program is not a shell session — nothing at that
  layer has ever taken a "current shell directory" as an implicit
  parameter, and DEC-80-6(a) itself says a session cwd must never
  `chdir(2)`, which is the only mechanism that would make a REAL process cwd
  change visible to those calls without threading a new parameter through
  every one of them. (B) would have meant widening `velo_file_root_resolve_path`
  itself to accept a mutable cwd, re-deriving the escape check's
  after-a-cd re-validation, and deciding what an unrelated PROGRAM run from
  the shell inherits from a prior `cd` — none of which this backlog item, or
  any existing test, asks for. So the core seam (`velo_file_root_resolve_path`,
  `velo_file_stat_rooted`, `velo_file_readdir_rooted`) is **completely
  unchanged** by this slice; only three new `path` natives and two new
  shell commands exist on top of it.
  *Superseded by sessions (`docs/os-api-design.md` 7.1, OS S6a-1):* the core
  seam now carries a cwd. Every public `velo_file_*` path entry readies a
  relative path against the running task's session (`velo/session.h`):
  under a root, a session's ROOT-RELATIVE view is joined into the path
  before the check beneath the root, so the root stays the boundary; with
  no root, POSIX resolves against the session's held descriptor. The
  default session's record is the process cwd (or the root itself), so a
  program that never changes directory resolves exactly as before. The
  clamped join is core's `velo_path_join_clamped`, which this shell `cd`
  calls; the shell's own cwd moves onto sessions in a later slice. (Done,
  gitea #2199: `cwd_set` is a chdir of the current session; the
  `g_pathlang_cwd` string the census below describes is gone.)
- **THE SESSION-STATE FEASIBILITY CENSUS — the one that decides whether (A)
  is even buildable.** Every module command (`echo`/`ps`/`date`/`ping`/`ls`)
  is a FRESH TASK PER LINE (`velo_apps_module_command_run` mints, drives to
  completion, and destroys one task per dispatch — `src/velo/apps/module_command.c`),
  so nothing about a module task's own storage survives between two command
  lines. The precedent that answers "where does cross-line state live,
  then" is `src/velo/apps/debug_shell.c`'s OWN file-static `g_repl` struct,
  whose header says it directly: "the session is one per process and so is
  its driver". `velo_file_root` itself is the same shape one layer down (a
  process-global config, not a per-task one). The session cwd follows both:
  a single process-global string in `src/velo/lang/pathlang.c`
  (`g_pathlang_cwd`), read and written through three ordinary `@native`
  rows a fresh `cd`/`pwd` task calls each time. **Deliberately NOT
  thread-local**, unlike the `dir_request` cursor two rows above it in the
  same file: the shell's own dispatcher task can be WORK-STOLEN onto a
  different OS thread between two command lines (nothing pins it), so a
  thread-local cwd would silently reset to "." the moment that happened —
  a bug a single-threaded manual test could never catch. A plain global
  needs no synchronisation because this project's shell already guarantees
  ONE dispatcher runs at a time (the same non-concurrency `run_velo_command`'s
  own doc comment leans on for its lazy module registration).
- **No C-side shell affordance beyond the natives was needed.** The brief
  flagged this as the load-bearing finding to watch for; it did not
  materialise. `cd`/`pwd` are ordinary `run_velo_command` thunks
  (`src/velo/apps/builtins.c`), identical in shape to `date`/`ping`/`ls`,
  because the state they need lives in the LANGUAGE layer's own native
  registry rather than requiring a bespoke C-side session object the way
  the debugger's stop/breakpoint state does (that state is inherently
  C-only — a scheduler, a task pointer, a signal — where a session cwd is
  just a string a native can own).
- **The cwd's ONE representation resolves correctly on both sides of
  `--file-root` with no branch anywhere that reads it — but only once the
  review's Blocker below was fixed.** `cwd_get()` returns a root-relative
  text ("." by default, "sub" after `cd sub`) that is handed DIRECTLY to
  `dir_request`/`velo_file_stat_rooted` exactly as a literal "." always
  was — rooted, it resolves against the root (unchanged from 80-3);
  unrooted, the SAME string resolves against the real process cwd via
  ordinary OS semantics, because that is what an unrooted relative path has
  always done. `cd`'s validation and commit therefore need no "is a root
  active" branch either, beyond the one absolute-path refusal DEC-80-4
  already draws a line at. That claim was FALSE for one shape until the
  adversarial review caught it: unrooted, the representation can also be
  ABSOLUTE (a prior absolute `cd`), and `cwd_join_clamped` originally
  dropped that leading root marker on the very next relative `cd`, silently
  turning an absolute cwd into a relative one — see the "80-4 — adversarial
  review resolution" section below for the mechanism and the fix.
- **The `..`-clamp is LEXICAL and pure, deliberately separate from
  `path.velo`'s own `_normalize`** (which KEEPS `..` on purpose, since
  collapsing it lexically can be wrong across a symlink — a concern that
  does not apply here, because `cd` never `chdir(2)`s: there is no physical
  filesystem step for a symlink to make "wrong", only the SUBSEQUENT
  security check). `cwd_join_clamped` (`pathlang.c`) walks a component
  stack that pops on `..` and never goes negative, so **any number of
  leading `..`s at the root is silently absorbed** — DEC-80-6 gives no
  meaning to a root's own parent, so `cd ..` there is a no-op, not a
  refusal, and the clamp is what makes that true without ever asking the
  security check about a candidate that was never going to leave the root
  anyway.
- **The security check itself is the ONE already built**: whatever the
  clamp produces is handed to `velo_file_stat_rooted` unchanged — the same
  function `path.exists`/`is_file`/`is_dir` already call (80-1's S1
  section) — which answers an absolute or escaping path exactly as an
  absent one. Composing these two properties is what makes an actual escape
  attempt (`cd ../real-dir-just-outside-root`) structurally
  indistinguishable from a typo: the clamp never lets `..` alone reach
  outside the root, so the only way to even ASK about something outside is
  a non-`..` component after the clamp settles, and the existing check
  refuses that exactly as it refuses any other out-of-root name — reusing
  the mechanism rather than adding a second, narrower one for `cd`
  specifically.
- **A THIRD refusal reason, `-3` (exists but is not a directory), is new to
  this seam** — `velo_file_stat_rooted`'s existing `is_dir` field, not a new
  check, but the first `path.*` caller to actually BRANCH on it rather than
  discard it (`exists`/`is_file`/`is_dir` are each already a single
  predicate with nothing else to report).
- **`pwd`'s presentation is a SEPARATE concern from `cd`'s resolution**,
  and deliberately: `cwd_display()` answers the chroot-style question
  ("/","/sub") under a root, or REALPATH'S the logical string against the
  real filesystem otherwise (`realpath(path, NULL)` on POSIX — the same
  malloc-the-buffer form `file.c`'s own fallback resolver already uses,
  avoiding a `PATH_MAX`-sized stack buffer's own portability caveat;
  `_fullpath` on Windows) — DEC-80-6's "no cwd notion, so the honest answer
  is the process's own" rule, applied to DISPLAY rather than to resolution.
  Nothing else in this slice needs to know which mode `pwd` is in; `cd` and
  `ls` never branch on it.
- **THE LINK-TIME COLLISION — a finding, not a plan.** `ls` was the sole
  `path` importer through 80-3; `cd`/`pwd` importing it too (for
  `cwd_set`/`cwd_display`) broke the moment all three module units first
  linked into `velo_apps` together: `ld` reported `path`'s own lexical
  helper functions (`with_suffix`, `joined`, `Path`'s dunders, and the
  rest) DEFINED TWICE. The loader merges an imported module's declarations
  WHOLLY, not only the names a program actually calls, and every module
  unit's emitted symbols default to the SAME `velo_user_` prefix regardless
  of which module originally declared them — so any two checked-in units
  sharing a non-native-only stdlib import collide the instant they land in
  one binary, a class `docs/modules.md`'s existing "Several module units in
  one binary" section already had a fix for (`@abi[prefix="myns"]`) but no
  worked example yet needing it for a MERGED stdlib import rather than for
  two modules' own same-named helpers. `cd.velo` carries
  `@abi[prefix="cdcmd"]`, `pwd.velo` carries `@abi[prefix="pwdcmd"]`;
  `ls.velo` needed no change, remaining the tree's one default-prefix
  `path` consumer. Full account in `docs/modules.md`'s `cd`/`pwd` section.
- **Pins**: `tests/unit/test_pathlang_cwd.c` covers the C layer directly —
  a language-level parity case is blind here for the same reason it is
  blind to `dir_request` (both backends reach the identical C) — including
  the default cwd, the join/clamp's root-absorption property, all three
  refusal codes, the two-symbol `cwd_get`/`cwd_display` agreement, and the
  escape-reads-as-missing property. `tests/system/run_tests.py` adds seven
  `--shell --file-root` rows over the existing `ls_fixture` fixture plus a
  new sibling, `tests/system/fixtures/cwd_outside_marker/` (a real
  directory one level above that root, for the escape row): pwd showing
  `/` then `/sub`, `cd` into a subdirectory then `ls` listing it (the whole
  point of `cd`), `cd ..` at the root staying at the root, and the three
  refusals (absolute, escape, non-directory) each independently. `help`
  now lists `cd`/`pwd` too.
- **Teeth**: `tools/teeth_run.sh -t test_pathlang_cwd -r
  './build/tests/unit/test_pathlang_cwd' -a 'velo_pathlang_cwd_set'
  include/velo/lang/pathlang.h src/velo/lang/pathlang.c src/velo/lang/native.c
  src/velo/lang/stdlib/path.velo` — reverting the seam to HEAD fails the
  BUILD (exit 91): the new pin file calls functions that do not exist there,
  the same strongest form every prior slice in this ladder established.
  Separately, a hand-planted mechanism check (scratch copy, never
  committed) replaced `cwd_set_bytes`'s ROOTED stat call
  (`velo_file_stat_rooted`) with the plain, unrooted `velo_file_stat` —
  the dedicated escape test flips from refusing (`-2`) to ACCEPTING (`0`)
  the exact out-of-root target it exists to refuse, the dangerous direction
  specifically, not merely "something now fails" — proving the escape check
  is load-bearing rather than incidental to the surrounding plumbing.

## 80-4 — adversarial review resolution

A first pass shipped with one BLOCKER — not in the security path (the sandbox
held under every rooted probe the review threw at it: multi-step escapes,
symlinks, absolute refusals) but a real silent correctness bug in UNROOTED
mode — and one nit; both resolved as prescribed.

- **B1 (BLOCKER, fixed) — `cwd_join_clamped` dropped an absolute `base`'s
  leading root marker.** The segment loop treated the empty component before
  the first `/` (the very thing that marks a path absolute) as an ordinary
  stray slash and discarded it, so re-joining always produced a RELATIVE
  string regardless of what `base` was. Since `cwd_set_bytes` calls
  `cwd_join_clamped(g_pathlang_cwd, arg, ...)` for every relative argument,
  and an unrooted `cd` can leave `g_pathlang_cwd` holding an absolute path
  verbatim (DEC-80-6(a)'s "the process cwd" world — rooted refuses an
  absolute `cd` argument outright, so this never happens while a root is
  active), the corruption fired on the very NEXT relative `cd` — including a
  bare `cd ..` — after an absolute one. Reproduced live:
  `cwd_join_clamped("/var/tmp/.../root", "sub")` returned
  `"var/tmp/.../root/sub"`, no leading `/`. Worst case: a directory that
  happens to exist under the REAL process cwd with that corrupted relative
  suffix made the corrupted `cd` "succeed" silently, and `pwd` reported the
  wrong place with no error anywhere — exactly the kind of bug this project's
  own security-review culture exists to catch before it ships, even though
  this particular instance never crossed the sandbox boundary.

  Fixed by capturing `base`'s absolute-ness BEFORE tokenizing
  (`cwd_root_prefix_len`, a length-returning sibling of `cwd_arg_is_absolute`
  that both now share): the captured root marker is skipped when walking
  `base`'s own components (so it is never re-discovered as a stray empty
  segment) and is instead seeded directly into the output ahead of the
  joined segments — including the "absolute, no segments" early return,
  which used to always answer `"."` regardless of `base` and now answers the
  bare root (`"/"`) when `base` was absolute. Windows drive/backslash forms
  are handled by the same helper (`cwd_root_prefix_len` already knew the
  shapes; `cwd_join_clamped` reproduces whichever one `base` had), with one
  DOCUMENTED, narrower-than-full-Windows-semantics choice: a drive-relative
  base (`"C:x"`, no separator after the colon) captures only the two-byte
  drive rather than modelling a per-drive working directory, since nothing
  else in this module tracks one either — untested by any ladder rung either
  way (the interactive `--shell` this module serves is POSIX-only; the
  Windows arm is compile-checked only, by `tools/win_build.sh`), so this is
  recorded as a known, deliberate scope line rather than a silent gap.
  Verified live against the review's own repro after the fix:
  `cwd_join_clamped("/var/tmp/.../root", "sub")` now returns
  `"/var/tmp/.../root/sub"`.

  Pinned by two new tests exercising exactly the multi-step-after-absolute
  shapes `test_absolute_accepted_when_unrooted` never did (that test itself
  was ALSO corrected in the same pass — it asserted on a relative argument
  despite its own name and comment claiming to test absolute acceptance, a
  second latent gap the review's framing surfaced by implication):
  `test_absolute_base_then_relative_cd_stays_absolute` (`cd <abs>; cd <rel>`
  must read back the composed ABSOLUTE path) and
  `test_absolute_base_then_dotdot_stays_absolute` (`cd <abs>; cd ..` must
  read back the absolute PARENT, the report's own named repro shape). Teeth
  confirmed by re-planting the bug in a scratch copy (`root_len` forced to
  0, simulating "the marker was never captured"): both new pins fail
  (`Expected 0 Was -2` — the corrupted candidate did not resolve under this
  particular checkout, a different failure mode than the review's own
  "silently lands somewhere real" case, but the same root cause and the
  same proof that the fix is what closes it) while every pre-existing test
  still passes, isolated exactly as intended.
- **N1 (nit, taken)** — the `ls` table row's `help` text in `builtins.c`
  still said `("." with no argument)`, stale since a bare `ls` now reads the
  session cwd rather than a literal `.`. Reworded to "the session's cwd with
  no argument".

### THE FILE-ROOT LADDER IS COMPLETE

Backlog #80's four slices — the seam (80-1), AF_UNIX coverage (80-2), the
readdir surface plus `ls` (80-3), and the session cwd plus `cd`/`pwd`
(80-4) — are all shipped. `--file-root <dir>` now sandboxes everything a
`.velo` program's language surface can reach: `open()`/`read()`/`write()`,
`connect()`/`listen()` over AF_UNIX, `path.exists`/`is_file`/`is_dir`/`size`,
directory listing, and (through the shell only, never through a program) a
session's own notion of "where am I". Every enforcement arm is
kernel-verified where the platform allows it (Linux `openat2`/
`RESOLVE_BENEATH` for file and directory opens) and falls back to a
documented, TOCTOU-caveated resolve-then-check everywhere else (AF_UNIX
paths, always; every seam on non-Linux POSIX and Windows). What remains
outside the sandbox by design, not by oversight: velo's OWN io (the loader,
`--emit-c` output, the log file, plugin `dlopen`s — DEC-80-1(a)); the
`datetime` module's fixed-directory `tzdata` lookup (DEC-80-1's tz.c note);
and, permanently, AF_UNIX abstract sockets (structurally unreachable while a
root is active, not merely unchecked — 80-2's NUL-byte analysis). Backlog
#18 (capability security) remains the destination this ambient, process-wide
mechanism was always a first step toward.

## One answer for every outside path (gitea #1495)

An open of a path outside the root answers the sandbox refusal (1402) whether
or not the target exists, under both mechanisms; the kernel arm always did
(`RESOLVE_BENEATH` answers `EXDEV` before it looks at the target). The
fallback used to run `realpath` first, so a missing outside path answered
"not found" (1403) and an existing one 1402, which let a program probe the
host. The fallback now settles a path `realpath` cannot resolve by its
longest resolvable prefix (`velo_file_root_missing_answer`): a prefix outside
the root is the refusal, one inside reports the open error. On Windows the
lexical prefix check runs before the existence check. A path whose
resolvable part is inside the root and which climbs out through a missing
directory (`gone/../../x`) answers 1403 on both POSIX mechanisms whether or not
`x` exists, so it discloses nothing.
