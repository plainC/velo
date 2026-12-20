<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Windows, MinGW, wine and MSVC

## MinGW cross-build and libffi

```sh
cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Debug
cmake --build build-win
```

The library and `velo.exe` build unmodified. `test_log` (POSIX `fmemopen`) is
skipped on Windows; `test_cli` shims `setenv`/`unsetenv` onto `_putenv_s`.
Loadable plugins are POSIX-only (PE/COFF can't leave host imports undefined), so
on Windows the shell links statically and the plugin/dlopen tests
(`test_module_dynamic`) and the AF_UNIX shell tests are
skipped; the `dynlib`/`module_loader` shim still compiles. The MSVC/Visual
Studio build is also kept green (LLP64) — the maintainer runs `ctest` there; the
recurring Windows test-bug classes are tracked in the windows-portability note.
**The `@extern` C FFI works on Windows (backlog #3), and needs libffi for the
TARGET.** Debian packages libffi for the host only, so build it once from a
source tree. `tools/mingw_deps.sh` does it for you (pinned libffi + OpenSSL,
SHA256-verified, cross-built, installed under a user prefix — no sudo):

```sh
tools/mingw_deps.sh            # -> ${VELO_MINGW_PREFIX:-~/.local/x86_64-w64-mingw32}
```

`cmake/mingw-w64.cmake` adds that prefix to the find roots (the system sysroot
stays the fallback), so the existing `find_library(NAMES ffi)` then picks it up
and `VELO_LANG_HAVE_FFI` turns on. The script also installs a STATIC OpenSSL, which
`find_package(OpenSSL)` picks up on Windows since gitea #129 S3
(`VELO_HAVE_TLS=1` in build-win's cache). A static libcrypto drags in
system libraries its CMake targets do not declare (`ws2_32`, `crypt32`, and
per its pkg-config `gdi32`): `src/CMakeLists.txt` appends them to
`OpenSSL::Crypto`'s own interface so they land AFTER `libcrypto.a` (beside it
on `velo_lib`, CMake's de-duplication kept `velo_core`'s earlier `-lws2_32`
and GNU ld left `gai_strerrorA` undefined), and `velo --link-libs` prints
`-lws2_32 -lcrypt32` after `-lcrypto` for a TLS program. Two things were
NOT free — both invisible until libffi made the path reachable — and a third
was MSVC-only:

- **`dlopen(NULL)` has no LoadLibrary equivalent.** A host-symbol `@extern` (the
  stdlib's `tls` — no `lib=`) opens the host process;
  `LoadLibraryA(NULL)` simply fails. `velo_dynlib_open` uses
  `GetModuleHandleExA(0, NULL, &h)` there instead — the `Ex` form because it
  TAKES A REFERENCE, which the plain one does not, and `extern_ffi.c` closes
  every handle it opened (POSIX's `dlopen(NULL)`/`dlclose` is likewise
  balanced). Pinned by `test_dynlib`'s host-handle case, which also pins the
  export table below and runs on every Linux ladder.
- **GetProcAddress reads an EXPORT TABLE, and a MinGW exe has none by default.**
  Both `velo.exe` and any TEST executable that runs the VM are hosts in this
  sense, so both link with `--export-all-symbols` on MinGW, and the
  `--undefined=` retention flags that keep dlsym-only objects alive are no
  longer POSIX-only. Both flag families are **GNU ld spellings**, so they are
  gated on `if(NOT MSVC)` / `if(MINGW)` and not on the platform: CMake defines
  no `LINKER:` wrapper for MSVC, so an ungated flag reaches `link.exe` verbatim
  and retains nothing.
- **MSVC links a GENERATED `.def`** (gitea #129/#304; until then MSVC
  exported nothing and every host-symbol `@extern` failed there with "symbol
  '...' not found in the host process"). MSVC has no `--export-all-symbols`,
  so `cmake/host_exports.cmake` derives an `EXPORTS` list from the stdlib's
  host `@extern` TASK bindings (no `lib=`, no `module=`; a `struct`'s `name=`
  is a C type and is skipped) on every build, and
  `velo_export_host_externs(<target>)` (`cmake/VeloHostExports.cmake`) links it
  with `/DEF:` into `velo.exe`, `test_lang_parity`, `test_lang_codegen` and
  `bench_lang_eval`. The stdlib sources are the one copy of the list: a new
  host `@extern` is exported by the next build. An `EXPORTS` entry is also an
  undefined reference `link.exe` resolves from the static archive, so it
  replaces the `--undefined=` retention role there. `test_dynlib` links only
  `velo_core` and resolves its own `velo_dynlib_lib_candidates`, so it gets a
  one-entry `.def` (`SYMBOLS velo_dynlib_lib_candidates`) and asserts on MSVC
  too (its former MSVC-only IGNORE is gone). Rejected alternatives:
  `__declspec(dllexport)` on the functions (a second copy of the list, in C
  headers), a hand-written `.def` (drifts), and `WINDOWS_EXPORT_ALL_SYMBOLS`
  (scans only the target's own `.obj` files, not the static archives these
  symbols live in). Install libffi there with
  `vcpkg install libffi:x64-windows`.
- **The list is proven without MSVC.** `-DVELO_WIN_EXPORTS_DEF=ON` makes a
  MinGW build link the SAME generated `.def` instead of
  `--export-all-symbols` (GNU ld takes a `.def` as a link input, and an
  explicit export turns its auto-export off, so the image exports the list and
  nothing else: `x86_64-w64-mingw32-objdump -p build-win-def/src/velo.exe`
  shows the table). Configure a separate `build-win-def/` with it and run the
  wine gates against it:
  `VELO_WIN_BUILD=$PWD/build-win-def sh tools/win_unit_tests.sh` and the same
  for `tools/win_system_tests.sh`. A missing entry fails them exactly the way
  it fails MSVC. On Linux, the `host_exports_complete` ctest diffs the
  generated list against an independent re-scan of the stdlib and modules/,
  and the `win_exports_def` gate relinks build-win's `velo.exe` with that
  `.def` and resolves a stdlib and a module `@extern` through it under wine.

## Wine runs the cross-build's tests

**Wine is installed, so the cross-build's tests can be RUN here** — the whole
Windows UNIT suite executes (63 binaries as of #244, all green or a visible
skip — e.g. `test_tensoraccel_cblas.exe` with no CBLAS in this cross build —
including the three FFI-dependent parity cases that could not run before).
`tools/win_unit_tests.sh` (ctest case `win_unit_tests`) now runs this
automatically — measured idle, all 63 binaries in ~11-19s, wine-startup-
dominated — so the by-hand recipe below is for a one-off/single-binary debug
session, not the way to get coverage:

```sh
export WINEPREFIX=/var/tmp/velo-scratch/velowine WINEDEBUG=-all
mkdir -p "$WINEPREFIX/drive_c/t" && cp build-win/tests/unit/*.exe "$WINEPREFIX/drive_c/t/"
cd "$WINEPREFIX/drive_c/t" && wine64 test_file.exe
```

The 38 integration binaries build but are not run by any gate (unbuilt
follow-up, same as before #244).

**THE SYSTEM SUITE RUNS AGAINST THE WINDOWS BINARY TOO**, and it is the rung
that catches what the unit tests cannot — a language feature that is simply
absent there. `tools/win_system_tests.sh` (ctest case `win_system_tests`,
gitea #244) runs this in the weekly set only (by hand: `ctest --test-dir
build -R '^win_(unit|system)_tests$'`) — see its own
header and `tests/system/systest/common.py`'s `TARGET_WINDOWS`/`HOST_WINE`
comments for the full mechanism. `VELO_WIN_SYSTEM_TESTS=0` /
`VELO_WIN_UNIT_TESTS=0` opt out of either gate; both skip 77 without a
built `build-win/` or without `wine64`. Measured idle wall clock:
`win_system_tests` **~79 s, SHARDED** (2026-10-02; it was ~5m44–6m09 serial
and the whole ladder's wall-clock floor — every other ctest case finished
inside it). `run_tests.py` is serial and under wine every row pays wine's
startup cost, so the gate now runs FIVE caged shards concurrently, each in
its own log and `drive_c/t/s<i>` directory: `lang` split three ways by
`--shard=K/3` (every third row), `diag` whole, and every other group
(`--groups=`, the list taken from `run_tests.py --list-groups` so a new group
lands there automatically — an unknown group name is fatal, never skipped).
HOST-DERIVED like verify.sh's ctest width: below 8 cores (the memory-fragile
4-core travel box) the gate runs ONE shard with every group — the old serial
run, full 8 GiB cap — and with five shards the cap is SPLIT (`mem_kb/5`,
floor 2 GiB) so concurrent cages cannot claim 5x a serial run's budget
(both paths measured: 76 s sharded, 366 s serial, same 297 rows).
Back to back on a lightly loaded box: serial 369 s, sharded 79 s, identical
297 passing rows; the gain is larger than the split alone because five
concurrent shards keep `wineserver` warm. The sharding exposed a latent
`tools/memcap.sh` bug its own comment had predicted: concurrent `&` callers
in one script shared `$$` and the call counter, so their scopes collided on
one unit name and came back as fake cage kills (exit 137) — the unit name
now uses the calling shell's real pid. `win_unit_tests` ~11-19s. The by-hand recipe (a one-line wrapper that execs `wine64
velo.exe`) is still useful for a single reproduction:

```sh
printf '#!/bin/sh\nexport WINEPREFIX=/var/tmp/velo-scratch/velowine WINEDEBUG=-all\nexec wine64 %s "$@"\n' \
    "$PWD/build-win/src/velo.exe" > /tmp/velo-wine && chmod +x /tmp/velo-wine
python3 tests/system/run_tests.py /tmp/velo-wine --target=windows --host-wine \
    --have-ffi=<VELO_HAVE_FFI of build-win> --have-sqlite3=<ditto> \
    --have-tls=<ditto>
```

This by-hand recipe's plain `$VELO_SCRATCH/velowine` prefix (no hash) is fine —
a human running it alone has nothing to collide with. **The two GATE scripts
never use that plain path** (gitea #247, below).

## Both gates are isolated per build dir; timeout scale

**BOTH GATES ARE ISOLATED PER BUILD DIR, and the runner's own row timeouts
SCALE under wine (gitea #247).** Found the first day the gates existed
(#244, 2026-09-19 01:32): both scripts used a FIXED `WINEPREFIX`
(`$VELO_SCRATCH/velowine`) and a FIXED log
(`$VELO_SCRATCH/win_system_tests.log`), so two concurrent runs — two clones'
ladders (the normal workflow here), a reviewer's copy beside an author's, an
isolated rerun beside a ladder — silently overwrote each other's `velo.exe`
mid-run and truncated each other's log, losing a failing row's NAME (exactly
what happened: "Script Test Summary: 2 passed, 1 failed", row unknown,
because the isolated rerun that followed zeroed the log that held it).
Separately, `run_tests.py` had 43 `subprocess` `timeout=` sites (seven at
5s, three of them the `.velosh` script rows) with no notion of wine's own
per-process startup cost, so under `ctest -j16` beside `test_lang_codegen`
(the ladder's own wall-clock floor) a row's wine-plus-work time could exceed
its literal — MEASURED, the gate failed 6/6 at `-j16` and passed standalone
and at `-j8`. Both fixed together, one slice:
- **Isolation**: the `WINEPREFIX` is `$VELO_SCRATCH/velowine-<hash>`, keyed
  on a hash of the build dir's absolute path — ONE clone reuses its own warm
  prefix across runs (wine's first-run prefix creation costs real seconds)
  and TWO clones never collide. The two gates share the hash formula so they
  share one warm prefix per clone. `tools/wine_prefix.sh` (sourced by the two
  gates and `win_exports_def.sh`) creates and initialises it ONCE, under an
  `flock` on `<prefix>.lock`: two gates starting at once on a fresh prefix used
  to race the first-run creation and `reg add` and could leave a broken prefix
  (OpenSSL "reason(36)" in `test_tls_shim.exe`; gitea #938). The log is
  `$VELO_SCRATCH/win_system_tests-<hash>-<timestamp>.<pid>.log` (and
  `win_unit_tests-...` for the twin) — the PID makes even two runs from the
  SAME clone (a ladder plus a by-hand isolated rerun) get distinct logs, and
  lets `tools/scratch_gc.sh` tell a finished log from one a still-running
  gate is appending to. Both paths are printed into the ctest output on
  every run, win or lose. On FAILURE the gate additionally greps every `❌`
  line (and the lines after it, up to the next row marker) out of the full
  log and prints that block into the ctest output too — not only the
  `📊` summaries — so a failing row's name and its `-> Expected …`/
  `--- Got …` detail survive even if the log itself is later pruned or lost.
  `tools/scratch_gc.sh` ages `velowine-*` prefixes by the newest mtime
  ANYWHERE inside them (the same rule as a repo copy: a gate running right
  now is still copying `velo.exe` / touching wine's own state, so its prefix
  survives at any threshold short of `scratch_gc.sh 0`) and ages the
  per-run logs/`.rc` files the same way the verify-log sweep already does —
  by mtime, deferring to a still-alive writer PID regardless of the age
  argument.
- **Timeout scale**: every one of those 43 sites now reads through one
  helper, `t(secs)` (`tests/system/systest/common.py`), scaled by
  module-level `TIMEOUT_SCALE` — 4.0 under `--host-wine`, 1.0 otherwise,
  overridable with `--timeout-scale=<f>` (`win_system_tests.sh` also honours
  `VELO_WIN_SYSTEM_TESTS_TIMEOUT_SCALE` as an env passthrough to that flag,
  the same posture as its `_MEM_KB`/`_TIMEOUT` knobs; `win_unit_tests.sh`
  spawns no `run_tests.py` row, so it has no equivalent knob and needs
  none). A row that times out is reported as `TIMEOUT after Ns (scale Xx)` in
  its failure line, so a timeout reads as a named failure rather than a bare
  "timed out" that could be mistaken for a real answer. The scale only
  raises the CEILING a row may wait against — it does not slow a passing
  row down — so `tests/system/system_sanitizers.cmake`'s `win_system_tests` `TIMEOUT
  1200` is unchanged: three `tools/verify.sh` runs at the ladder's standard
  `-j16` after the fix measured `win_system_tests` at 351.9s / 187.2s /
  241.9s, all green and comfortably under both 1200s and the ~345s
  idle-standalone figure above. `PROCESSORS 4` was reassessed at the same
  time and left unchanged — it was already enough to make those three runs
  green; the timeout scale, not more `PROCESSORS`, is what fixed the flake.

## target=windows is the whole point

**`--target=windows` IS THE WHOLE POINT (gitea #244), NEVER OMIT IT FOR A
WINE RUN.** `tests/system/run_tests.py` decides every POSIX-only-on-Windows
row (the AF_UNIX `--shell` server, `--check`'s exec of a C compiler, the
`--dap` stdio transport, velo_ipc sockets, ...) from `TARGET_WINDOWS`, which
defaults to the HOST's own `sys.platform` — under wine the host is Linux, so
a flag-less invocation makes the runner attempt every one of those rows
against a binary that refuses them, and the resulting pile of artifact
failures buries any real signal (measured before the fix: 7 socket
examples, 8 shell rows, 19 `lang_extern_*_compiles`/`_lowers` diag rows, 1
`--link-libs` OpenSSL row, plus the runner itself dying with a
BrokenPipeError before printing its summaries). `--host-wine` is the
companion flag for the OTHER direction — narrow skips for failures that are
artifacts of wine itself rather than of velo — but as of #244 there are NONE
registered: every failure class the `--target=windows` fix does not already
resolve turned out to be a real Windows-only behaviour (an absent OpenSSL/
libffi/sqlite3 in this cross build, correctly read from CMake) rather than a
wine emulation gap. The flag exists and is wired through so the NEXT such
gap gets a narrow, documented skip instead of a reason to weaken
`--target=windows` itself.

**Pass the `--have-*` flags** (read them from build-win's CMakeCache):
a flag-less invocation defaults both to 1 — ctest passes them from the
build config — so FFI/sqlite3-gated rows RUN against a prefix with no
Windows DLLs and fail as noise (the R-SMALL sweep read 30 failures,
27 of them artifacts of exactly this and the host-detection classes
below). `win_system_tests.sh` reads them from build-win's CMakeCache itself,
so a gate run never needs this spelled by hand.

The prefix is on the **scratch volume**, not `/tmp`: the recipes above copy
dozens of unit binaries plus a whole wine prefix, which is build artifacts on
a tmpfs — the thing the scratch-root bullet forbids. Nothing about the lesson
below depends on the prefix's location. (The `/tmp` spellings in the
paragraphs that follow are different: those are about what a *program's*
hardcoded `"/tmp/x"` resolves to under Windows, and must keep saying `/tmp`.)

**The socket-skip class is now handled AUTOMATICALLY by `--target=windows`**
(the #244 audit found all ~14 `IS_WINDOWS`-keyed decisions in run_tests.py are
about the BINARY under test, not the host running the script, so every one of
them became `TARGET_WINDOWS`; nothing stayed on `sys.platform` for a per-row
skip — the runner's few genuinely host-only behaviours, e.g. where Python's
own `tempfile` module puts its scratch directories, are not `IS_WINDOWS`
conditionals at all and need no flag). One class remains worth knowing,
though, and `--target=windows` cannot fix it because it is not about which
rows RUN — it is about whether a row that DOES run can tell right from wrong:
MEASURED 2026-09-18 while building #244's own teeth-check, correcting the
paragraph below, the hardcoded-`/tmp`-path class is **not** reliably caught by
a wine run even from `drive_c`: this box's wine resolves ANY leading-`/`
absolute path (e.g. a fixture that hardcodes `"/tmp/x.txt"`) straight to the
real host filesystem via its own `Z:`-drive unix-path shortcut, **independent
of the process's cwd** — verified by planting `"/tmp/report.txt"` into
`examples/write_file.velo` and running it both from `$WINEPREFIX/drive_c/t`
and from a plain `/tmp` cwd: both silently SUCCEEDED, writing to the real
Linux `/tmp`, where a real Windows box would ENOENT on the (nonexistent)
`C:\tmp\` directory. A Windows-*styled* absolute path (`"C:\\tmp\\x.txt"`)
DOES still fail correctly under wine either way (verified the same way; this
is #244's actual teeth-check for the class, since the POSIX-spelled one no
longer reproduces here) — so the rule stays "a lang case that opens a file
must use a RELATIVE path", but do not rely on a bare wine run (`drive_c` cwd
or not) to catch the POSIX-absolute spelling of that mistake; a real Windows
box or MSVC ctest run remains the backstop for that exact shape.

**Run from a directory on `drive_c`, not from the Linux tree, regardless** —
it is still correct for every OTHER path-shaped behaviour (a RELATIVE path
resolving against the process's own cwd, which the paragraph above does not
change), and it is what `win_system_tests.sh` does. Wine maps `Z:` to `/`, so
a program started from a Unix cwd resolves paths differently than one started
from `drive_c` for everything except the leading-`/`-absolute shortcut just
described. That is how #54 originally caught the lang fixtures' relative-
vs-absolute path handling, and how #3's follow-up REPRODUCED the
`print(…, file=f)` gap the maintainer's MSVC `ctest` had reported as one
failing system row among green unit binaries.

Wine is a strong check, not a substitute for MSVC: it runs the MinGW build
against msvcrt, so UCRT-specific behaviour and MSVC-only compile errors still
surface only on the maintainer's run.

## Portability gotchas (MSVC C mode)

**Portability gotchas (MSVC C mode) — these recur, check before reaching for a
POSIX/GNU API:**
- **No POSIX time.** `clock_gettime` / `CLOCK_MONOTONIC` (and `<time.h>`'s
  `struct timespec` monotonic path) are not in MSVC's C runtime. Never time by
  hand with a raw `clock_gettime` — use a portable wrapper: **tests &
  benchmarks** call **`velo_get_monotonic_time()`** (`tests/test_helpers.h`,
  returns seconds as `double`; `QueryPerformanceCounter` on Windows,
  `clock_gettime(CLOCK_MONOTONIC)` on POSIX); **runtime code** uses
  **`velo_clock_now_ns()`** (`velo/timer.h`, ns). Both hide the `#ifdef _WIN32`
  split — prefer them over a per-test `#if defined(_MSC_VER)` skip, which leaves
  the assertion untested on Windows.
- **No `max_align_t` in C mode.** MSVC only declares it under C++/`<cstddef>`.
  For the widest scalar alignment use `_Alignof` over a
  `union { long long; long double; void *; }` (see `VELO_ARENA_ALIGN` in
  `velo/arena.h`), not `_Alignof(max_align_t)`. `_Alignof`/`_Alignas` themselves
  are fine on MSVC.
- **`<windows.h>` reserves ordinary words as macros.** `<rpcndr.h>` (pulled
  in by `<windows.h>`/`<winsock2.h>`) does `#define small char` and
  `#define hyper __int64`, so `int small = 4096;` is `int char = 4096;`
  ("illegal use of type"). Never name an identifier `small`, `hyper`,
  `near`, `far`, `interface`, `min` or `max` in a file that can include
  `<windows.h>` (`tests/unit/test_tls_shim.c` hit `small` the first time
  MSVC built it with OpenSSL, #129).
- **No `<unistd.h>` at all**, and the descriptor calls are `_`-prefixed in
  `<io.h>` (`_dup`/`_dup2`/`_close`/`_fileno`; the bare POSIX names exist but
  are deprecated and warn). **MinGW does NOT catch this** — it ships
  `<unistd.h>` — so a bare `#include <unistd.h>` builds on Linux *and* the
  cross-build and still breaks Visual Studio (issue #15,
  `tests/unit/test_lang_vm.c`). Test-side, take the spelling from
  **`tests/test_helpers.h`** (`velo_capture_stdout_begin`/`_end` for the
  stdout-capture pattern; `VELO_TEST_DUP` & co. if you need the raw calls) —
  never include `<unistd.h>` from a test that runs on Windows. A test that is
  POSIX-only instead belongs in a `#if !defined(_WIN32)` block, or removed
  from the Windows build in its `CMakeLists.txt` like `test_shell.c` is.
  **Nothing in `tests/test_helpers.h` may call `TEST_ASSERT_*` from a
  function** — benches include it for `velo_get_monotonic_time` and do not
  link Unity, so an assert inside a static helper breaks the bench link
  (helpers report failure by return value; Unity may appear only in macros).
- **File I/O AND TCP sockets work on BOTH platforms; only AF_UNIX paths are POSIX-only.**
  `src/velo/core/file.c` has two full arms — POSIX (`open`/`read`/`write` on a
  non-blocking fd, parking through the IO layer) and Windows (`_open`/`_read`/
  `_write`/`_close` from `<io.h>`, backlog #54). Two Windows properties are
  load-bearing: **`_O_BINARY` is mandatory** (the default TEXT mode translates
  CRLF, which desynchronises every byte count against POSIX), and the CRT
  descriptors are **blocking**, so `VELO_FILE_WOULDBLOCK` never occurs there —
  which is already the POSIX behaviour for a regular file. `velo_ipc` has a
  Winsock arm and `io.c` a WSAPoll backend (gitea #129 S1/S2): TCP sockets
  (`listen(port)`/`connect(host, port)`/`accept`/`sock_send`/`sock_recv`,
  `velo_ipc_pair` for test fixtures) run unguarded on both platforms, so
  prefer `listen(0)` + `sock_port` over a literal port. What stays
  POSIX-only is an AF_UNIX PATH (`listen(path)`/`connect(path)` are an
  `IoError` refusal on Windows, DEC-129-5): guard that test
  `#if !defined(_WIN32)`, and name a system-runner example in
  `NEEDS_AF_UNIX`. TLS runs on Windows too (gitea #129 S3): the same
  OpenSSL arm of `src/velo/lib/tls.c`, whose only Windows seams are the
  socket mode (FIONBIO through `velo_ipc_set_[non]blocking`, with a
  "was blocking" SHADOW since Winsock cannot read a mode back, DEC-129-8)
  and the peer-close codes (`WSAECONNRESET`/`WSAECONNABORTED`/`WSAESHUTDOWN`
  from `WSAGetLastError()`, never `errno`). With `ca` omitted `https://` verifies
  against the Windows ROOT store (S4; wine's holds 125 certs; precedence in
  `httpclient.velo`'s `_tls_ctx`). Do not re-use a
  case's shape (`temp_cwd`, `stdin_text`) as a proxy for "skip on Windows" — that conflation is what
  hid the file gap until issue #16.
- **A lang case that opens a file must use a RELATIVE path.** Windows has no
  `/tmp`: `"/tmp/x.txt"` resolves to `<drive>:\tmp\x.txt` and fails ENOENT, so
  a hardcoded POSIX absolute path fails there even though the file layer
  works. Write to the CWD (`"velo_thing.tmp"`, the idiom `tests/unit/
  test_file.c` already uses) and have the C test `remove()` it. This replaced
  the `#if !defined(_WIN32)` guards when #54 landed — and note **wine does
  NOT reliably catch it even from `drive_c`** (gitea #244 corrected the
  original #54-era claim here, MEASURED: this box's wine maps a bare
  leading-`/` absolute path to the real host filesystem regardless of cwd —
  see the wine-recipe section above for the full finding and the
  Windows-*styled* absolute-path variant that DOES still fail under wine).
  Only a real Windows box or the maintainer's MSVC `ctest` run is a reliable
  backstop for the POSIX-spelled shape of this mistake. A socket case's
  AF_UNIX path is exempt: those stay POSIX-guarded anyway.
- **The Python runner decodes CHILD output separately from its own streams.**
  `run_tests.py` reconfigures `sys.stdout`/`sys.stderr` to UTF-8, but
  `subprocess.run(text=True)` decodes a child's bytes with the LOCALE codec —
  cp1252 on a Finnish Windows box — so a velo program printing `ä` came back
  as `Ã¤`. Every capturing `subprocess.run` must spread `**TEXT_UTF8`. Two
  independent decodes; fixing one does not fix the other. **Reproducible on
  Linux** — no Windows box needed:
  `LC_ALL=C PYTHONCOERCECLOCALE=0 PYTHONUTF8=0 python3 tests/system/run_tests.py <velo>`
  (before the fix: a `UnicodeDecodeError` traceback at
  `lang_example_char_result`). Use it to regression-test any future change to
  how the runner captures output.
- General rule: a POSIX/GNU libc symbol that builds on Linux + MinGW can still
  fail under MSVC. When one does, prefer an existing Velo platform-abstracted
  seam (`velo_clock_now_ns`, `velo/core/sync.h`, `velo/core/thread.h`,
  `dynlib.h`) over a per-call `#ifdef _WIN32`.

## Native codegen on MSVC (gitea #1501)

An MSVC build compiles and runs the emitted C on Windows, through the same
gates as POSIX. The settings are the user's rulings DEC-MSVC-1..4 (2026-11-27).

- **Which compiler.** The harnesses (`tests/system/systest/msvc.py`, read by
  `run_tests.py`'s codegen-parity and emit-check groups and by
  `tools/parity.py`) use `$VELO_CC`, else `$CC`, else `cl`. Without either
  variable and outside a Developer prompt they run `vcvars64.bat` once
  (`$VELO_VCVARS`, else the newest install `vswhere` reports) and keep its
  environment, so a ctest run from a plain shell or ssh still finds `cl`.
  `velo --emit-c --check` itself needs a Developer prompt or `VELO_CC`/`CC`
  and says so when it finds no compiler.
- **Which flags.** `tools/codegen_parity_msvc.cflags`, the twin of
  `tools/codegen_parity.cflags`: `/W4 /WX` with five measured demotions
  (C4100, C4702, C4116, C4324, and C4189 by DEC-MSVC-6) and the CRT's own
  "unsafe" / POSIX-name deprecations (C4996) off through
  `_CRT_SECURE_NO_WARNINGS` and `_CRT_NONSTDC_NO_DEPRECATE`. The ISO-C
  policing of `-pedantic-errors` stays with the POSIX twin.
- **Which CRT.** The one the runtime libraries were built with: CMake passes
  `--msvc-crt=/MDd` for Debug and `/MD` otherwise, and the link runs with
  `/WX`, so a CRT mix (LNK4098) fails instead of loading two CRTs.
- **The link line.** An MSVC-built velo prints link.exe arguments from
  `--link-libs` (`ws2_32.lib`, `/STACK:<bytes>`, `/LIBPATH:<dir>`, an alias's
  import library by `velo_dynlib_import_lib`: `pq` is `libpq.lib`, `m` is the
  CRT) and `/I<dir>` from `--include-flags`; a caller puts the link rows after
  `cl`'s `/link`. The package directories (vcpkg's include, lib and the bin a
  program loads its DLLs from; CUDA's) come from CMake as `--msvc-include=`,
  `--msvc-libdirs=`, `--msvc-path=`.
- **The cage.** A Job object around the harness process caps every process
  it starts at 2 GiB committed: the POSIX harness's RLIMIT_AS form of the
  per-child cap (an allocation past it fails, nothing is killed), so
  `tools/parity.py` reads an emitter's out-of-memory exit as a crash (6).
- **The hand tool.** `python tools/parity.py <prog.velo>` is `tools/parity.sh`'s
  twin for an MSVC velo: the same report lines and exit codes, exact order only.
- **The benchmark's native column.** An MSVC build compiles `bench_lang_eval`'s
  native-C column with cl (`/O2`, the CRT of the runtime libraries); ctest's
  `bench_lang_eval_runs` starts it through the same launcher, and
  `tools/bench_report.py` runs the benches in the environment `msvc.py` finds.
- **The examples-native metric.** `tools/count_native.py <velo> <dir>` is
  `tools/count_native.sh`'s twin: the same rule, report and exit codes, under
  the Job-object cage; an MSVC build registers `examples_lower_natively` and
  `apps_velo_lower_natively` through it.
- **The unit harness.** The `test_lang_codegen_*` binaries run on MSVC too
  (`VELO_CG_RUNS`; a MinGW build still compiles their bodies out). ctest starts
  each through the launcher in `systest/msvc.py` (DEC-MSVC-5, CMake's
  `TEST_LAUNCHER`, CMake 3.29 or newer): `python -m systest.msvc --path=<DLL
  dirs> --exec <binary>` gives it `cl`'s environment by the rules above, hands
  it the compiler as `VELO_CC`, and runs it inside the 2 GiB Job object, so a
  ctest timeout ends the shard and everything it started. To run one by hand,
  start it from a Developer prompt (with the vcpkg `bin` on `PATH` for its
  programs' DLLs) or through the same launcher with `PYTHONPATH=tests\system`.
  The flags are the MSVC twin, checked for `/WX /W4 /std:c11` by
  `tests/test_cflags.h`. Cases that need POSIX (AF_UNIX, a C fixture built
  with a GNU compiler line, `libvelo_extern_probe.so`) stay off Windows, and
  the runtime gaps gitea #1511 lists (subprocess, FIFOs, TLS, socket write
  timeouts, the WebSocket codec) are guarded naming it.

## Line endings (`.gitattributes`, gitea #376)

The top-level `.gitattributes` forces LF (`* text=auto eol=lf`) so
byte-compared oracles, checked-in `*.gen.*` units and `.velo` sources are not
CRLF-converted by `core.autocrlf` on a Windows checkout. Attributes only apply
at checkout: an EXISTING Windows clone needs a re-checkout (commit or stash local changes first, then `git rm --cached -r
. && git reset --hard`; or a fresh clone) before they take effect. The
reader-side `\r` strip in `tests/integration/test_lang_emit_lib.c` stays as a belt.

## Real Windows: MSVC and vcpkg (gitea #1481)

The MinGW cross-build under wine (above) is the weekly wine gate
(`win_unit_tests` / `win_system_tests`; by hand `ctest --test-dir build -R
'^win_(unit|system)_tests$'`). Ordinary builds compile the cross-build
(`win_build`, `win_exports_def`), and wine remains an on-demand repro tool;
the **MSVC build on real Windows** is the proof that counts.

- **Toolchain.** Visual Studio 18 2026 (generator `Visual Studio 18 2026`, `-A
  x64`), with the CMake that ships in it. Libraries come from vcpkg at
  `C:\vcpkg`, triplet `x64-windows`: libffi, openssl, sqlite3, libpq, openblas,
  zlib. The CUDA toolkit (13.5) is found through `CUDA_PATH`, which its
  installer sets (`src/CMakeLists.txt` reads it). Configure once per clone:
  `cmake -S . -B build-vcpkg -G "Visual Studio 18 2026" -A x64
  -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
  -DVCPKG_TARGET_TRIPLET=x64-windows`; then build `--config Debug -- /m:8` and
  run `ctest -C Debug -j8 --timeout 1800`. `/m:8` is a sensible ceiling on a shared box.
- **Not registered on Windows.** The Windows ctest has far fewer cases than
  Linux's: every gate that is an `sh` script (the `*_tooling` cases,
  `spdx_headers`, `file_size`, the censuses, the bench gates (but
  `bench_lang_eval_runs` has a Windows registration of its own),
  ...) sits under `if(UNIX)` in `tests/system/CMakeLists.txt` (its rows live in `system_*.cmake`). A case that needs
  only `velo` or Python belongs outside that block, like `cuda_gate`.

### LNK1235: MSVC links non-incrementally (gitea #1525)

**Symptom.** An incremental `/m:8` Debug build failed `..\..\src\Debug\velo_core.lib
: fatal error LNK1235: corrupt or invalid COFF symbol table` linking some test
executables, while other tests linked against the same archive before and after
it, and a rebuild was clean. It looked like a race on `velo_core.lib`; it is not.

**Ruled out (2026-11-27, on two clones).** *One producer*: of the 356 generated
`.vcxproj`, only `velo_core.vcxproj` writes the archive; all 320 that link it
hold a plain `ProjectReference` to it (no differing global properties), and no
custom command or post-build step names it. *One write*: a watcher polling the
archive's write time and size every 20 ms during a failing build saw a single
write, about 45 s before the first LNK1235 and over a minute before the last.
*Same bytes*: the archive saved after a failure is byte-identical (`fc /b`) to
the one the next build (no source change) then linked every test against, and
`dumpbin /symbols` reads all 48 members. *Not a race*: see below.

**Cause: the incremental linker.** CMake's Debug default is `/INCREMENTAL`, and
`link /VERBOSE:INCR` shows a test relinked in place after a runtime change (`0
new modules and 24 (out of 79) modules have changed since prior linking`). That
path is what fails, and DETERMINISTICALLY. A snapshot of `build-vcpkg` (robocopy
/MIR) was taken before each step of a walk through master's history and
restored after a failing step: from the state built at 046b7e120, the build at
96447544d failed `test_dtype` and `test_file_stat` on both clones, three times
from the one snapshot on each; at two later steps the same set failed every
time (27 tests on one clone; 12 and 39 on the two at the last). The restored snapshot built with
`/p:LinkIncremental=false` linked every test (five steps, both clones); built with `/m:1`
(one MSBuild node, no concurrency at all) it failed the same 12 tests. A clean
build never takes the incremental path, which is why a rebuild "fixed" it, and
which tests failed depended on each clone's link history. So the top-level
`CMakeLists.txt` rewrites CMake's Debug and RelWithDebInfo linker defaults to
`/INCREMENTAL:NO` on MSVC (proof: the two restored snapshots that had failed 12
and 39 tests every time built green with it); a nightly may keep a retry as a
belt that reports (and files an issue even when the retry is green).

Cost: on the same restored snapshots the whole build took 62-132 s linking in
full against 48-144 s linking incrementally, within run-to-run noise; a clean
build is about 2 minutes either way. An out-of-tree MSVC app built with
`cmake/VeloApp.cmake` keeps CMake's default `/INCREMENTAL` and could meet the
same failure after a runtime upgrade; a clean relink clears it.

### Benches on Windows

`tools/bench_report.py` is the Windows twin of `tools/bench_report.sh` (no POSIX
shell on the PATH there). Run it by hand on an idle box, against a dedicated
bench build (`-DVELO_BUILD_BENCH=ON`, Release; never the ordinary test build's
`build-vcpkg`). A box may have no `py` launcher and a PATH `python.exe` that
is the Microsoft Store stub (never run it unattended), so use the build's own
interpreter, `Python3_EXECUTABLE` in `<build>/CMakeCache.txt`
(for example `C:/msys64/ucrt64/bin/python3.14.exe`), and run
`tools/bench_report.py --build-dir build-bench --config Release` with it. It runs every bench of that build in
a Job object that caps each process's committed memory
(`VELO_BENCH_REPORT_MEM_KB`, 8 GiB; an allocation past it fails, so a nonzero
exit reads as a possible cap hit) and writes `report.md` plus the raw outputs.
The native column of `bench_lang_eval` reads "n/a" on MSVC until the harnesses
compile emitted C there (gitea #1501). The emitted C itself already compiles
with `cl` and matches the VM on every case tried.

## Further details

- `tools/mingw_deps.sh` builds libffi (and OpenSSL, for #129 TLS) into `$VELO_MINGW_PREFIX` (default `~/.local/x86_64-w64-mingw32`, no sudo; the toolchain file reads it).
- MSVC exports host `@extern`s through a `.def` generated from the stdlib and modules/ (`cmake/VeloHostExports.cmake`; prove it under wine with `-DVELO_WIN_EXPORTS_DEF=ON`).
- Wine gates are `tools/win_unit_tests.sh` and `tools/win_system_tests.sh`; isolated per build dir (`WINEPREFIX=$VELO_SCRATCH/velowine-<hash>`, per-run log with PID); `run_tests.py` row timeouts scale 4.0 under `--host-wine`.
- File I/O and TCP sockets work on both platforms (Winsock/WSAPoll). TLS works on Windows through the same OpenSSL shim arm (`tls.c`; MinGW links `tools/mingw_deps.sh`'s static OpenSSL), and `https://` with `ca` omitted verifies against the Windows `ROOT` store (`velo_tls_client_ctx_system_new`, crypt32). Real-Windows ROOT contents and a public fetch are #129 S5.

- `win_unit_tests.sh` runs only the executables the current configure registered (`build-win/tests/registered_exes.txt`, written by `tests/CMakeLists.txt`); a stale `.exe` of a removed target is warned about and skipped, an unreadable list, a zero-test run or a binary that exits 0 without printing a Unity summary fails. Pinned by `win_unit_tests_tooling`. (gitea #884)
