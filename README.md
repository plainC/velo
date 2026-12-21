# Velo

Velo is a C11 cooperative multitasking runtime for systems that need
predictable, low-overhead concurrency without OS threads. It provides a
work-stealing multi-core scheduler, stackless coroutine tasks, lock-free
inter-thread messaging, and a streaming JSON parser built on top of the
task primitives. See [NEWS.md](NEWS.md) for what each release shipped
and a bullet-point tour of the codebase.

- Website: [velolang.org](https://velolang.org)
- Video introduction: [I Built a Programming Language That Looks Like Python
  and Runs Like C](https://www.youtube.com/watch?v=OUvkPq8J3Bw)

## Versions

Versions are `MAJOR.MINOR.PATCH`: an **even** minor is a **stable** line, an
**odd** minor a **development** line. 0.1.x is the public preview (breaking
changes expected, called out in [NEWS.md](NEWS.md)); 0.2.x is stable (0.2.0
hardens the preview, 0.2.1 and later extend the standard library additively);
0.3.x starts the next development cycle. What a stable line promises, and how a
removal is announced: [docs/versioning.md](docs/versioning.md).

## Requirements

To configure and build the core runtime and language:

- CMake 3.21+ (ctest 3.21+ for `tools/verify.sh`, which refuses an older one)
- C11 compiler (GCC or Clang)
- pthreads (Linux/macOS)

That is enough for `cmake -B build && cmake --build build && ctest --test-dir
build` to succeed — every dependency below is either needed only to run the
full system-test suite, or is auto-detected and gates a handful of ctest
cases that **skip (exit 77) rather than fail** when it is absent. None of
them are required for the core library, `velo`, or the unit/integration
tests.

**Required to run the system tests** (`ctest --test-dir build -R
'^system_'` and most of the other `tests/system/CMakeLists.txt` gates —
without it, the `system_<group>` cases are not even registered):

- `python3` — runs `tests/system/run_tests.py`

**Optional, for the pre-commit hook and `tools/verify.sh`:**

- `clang-format` — format + include-order enforcement for this repo's own
  hand-written C. It plays no part in the `domain.velo` C backend: the C
  `--emit-c`/`--emit-lib`/`--emit-module` emitter produces its own
  byte-deterministic output regardless of whether this tool is installed
  (gitea #233) — run your own `clang-format` over the emitted C afterward if
  you want it reformatted.
- `clang-tidy` (+ `run-clang-tidy`) — the `tidy` build target and the hook's
  diff-scoped check

**Optional, auto-detected by `src/CMakeLists.txt`** (each `find_library`/
`find_package` miss is a STATUS message, never a hard configure failure; the
build falls back to a pure-C core with that feature's surface refused at
compile/run time rather than absent from the binary):

- **libffi** (`find_library(FFI_LIBRARY NAMES ffi)`) — the `@extern` C FFI on
  the VM backend. Without it, `VELO_LANG_HAVE_FFI` is unset and
  `run_tests.py --have-ffi=0` skips the FFI-dependent system rows (the
  host-`@extern` cases such as `tls` and `term`).
- **sqlite3** (`find_library(SQLITE3_LIBRARY NAMES sqlite3)`) — the `sqlite3`
  stdlib module's tests (`--have-sqlite3`).
- **libpq** (`find_library(LIBPQ_LIBRARY NAMES pq)`) — the `pq` stdlib
  module's tests.
- **OpenSSL** (`find_package(OpenSSL)`) — the `tls` stdlib module's C shim
  (`velo/tls.h`); velo links this one itself, so a miss compiles the shim's
  not-supported arm and the system suite's `--have-tls=0` skips the
  handshake rows.
- **A CBLAS** (`find_library(CBLAS_LIBRARY NAMES openblas cblas blas)`,
  `-DVELO_TENSOR_ACCEL`) — lets the tensor kernels' elementwise ops and
  `matmul_accel` delegate to it. Auto-detect ON when found (see
  `src/CMakeLists.txt`'s own comment for the full history); `-DVELO_TENSOR_ACCEL=OFF`
  is always a working opt-out. A build with this ON also switches
  `test_lang_codegen` and the system-test child processes to a cgroup memory
  cage instead of `ulimit -v` (see "systemd user session" below).
- **libgirepository** — `gi_bind_tooling`'s round trip against a real GLib
  typelib; skips 77 on a GI-less box, a supported configuration.
- **doxygen** — `api_doc_build`/`api_doc_tooling`, the generated API
  document (`docs/apidoc.md`); skips 77 without it.
- **MinGW-w64** (`gcc-mingw-w64-x86-64`) — the Windows cross build
  (`cmake --toolchain cmake/mingw-w64.cmake`) and the `win_build` compile-only
  gate; skips 77 without a bootstrapped `build-win/`. Running the resulting
  `.exe`s is the by-hand `wine` recipe in this README's Windows section, not
  a ctest case.
- **curl** — `run_tests.py`'s optional curl-based check of the HTTP module's
  server rows; skipped (not failed) when not on `PATH`.
- **A systemd user session** (`systemctl --user`) — the memory cage
  `tools/memcap.sh` uses to bound a spawned/generated program
  (`systemd-run --user --scope`); falls back to `ulimit -v` when no session
  bus is available (illegal for an ASan binary — see `tools/memcap.sh`).

## Quick start

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Debug && cmake --build build && ctest --test-dir build
```

Velo is not under one license; `LICENSE` is the guide and `LICENSES/` holds the texts.

- **Runtime** (`velo_core`, `velo_lib` except `lisp*`, `velo_lang_rt`, the headers those and generated C compile from, the standard library, `velo/module.h`): LGPL-2.1-or-later with the Velo Runtime Library Exception. A program compiled by Velo may use all of it under any license, statically linked included.
- **Tool** (the compiler, VM and C generator, `lisp*`, the shell, the built-in commands, the `velo` executable, `modules/`): GPL-2.0-or-later with the Velo Tool Exception. What the compiler emits from your source is yours, and a module that uses only the Module API may have any license (`docs/modules.md`).
- `tools/`, `tests/`, `apps-velo/`, `bench/`, `cmake/` and `scripts/`: GPL-2.0-only; except `tests/vendor/` and `include/vendor/`, which keep their own licenses.
- `examples/`, `modules/hello/`, `modules/vhello/`, the program entry `tests/system/codegen_driver.c`, the out-of-tree build helpers `cmake/Velo{Module,Library,EmitLib,EmitModule,App,EmitExe}.cmake`, `templates/` and `docs/velo-for-agents.md` (what `velo --new` writes into an app): 0BSD (copy freely, no attribution).
- `docs/` (except `docs/velo-for-agents.md`): CC-BY-4.0.

Every source file carries a one-line `SPDX-License-Identifier` header. The `spdx_headers` ctest gate (`tools/check_spdx.sh`) checks each file against the table in `tools/check_spdx.areas`, with its few exceptions named in `tools/check_spdx.allow`. Generated C carries the license line of the velo source it came from, or none.

## Architecture

Tasks are the unit of execution. Every concrete task embeds
`velo_task_header_t` as its first member, enabling zero-cost polymorphism
via pointer arithmetic (the same pattern as Linux's `container_of`). A
task's `run_fn` returns a status on each call:

- **YIELD** — re-queue at the tail for the next slice
- **BLOCKED** — suspend until an external event wakes the task
- **SUCCESS / FAILURE** — terminal; the task is dropped from the queue

The **scheduler** maintains an O(1) intrusive doubly-linked ready queue and
runs as a coroutine itself, processing up to `quantum_ticks` tasks per
slice before yielding back to the engine.

The **engine** drives one scheduler per core. When a core's local queue
drains it attempts work-stealing from other cores, backing off through
three levels (`sched_yield` → `nanosleep` → `pthread_cond_wait`) before
sleeping until new work arrives.

Messaging uses a two-tier pipeline:

1. **Cross-thread** (`velo_zero_alloc_bus_t`) — cache-aligned lock-free SPSC
   ring with fixed 128-byte slots; zero heap allocation in the hot path.
2. **Per-task local** (`velo_task_mailbox_t`) — non-atomic pointer ring
   touched only by the owning worker thread.

Stackless coroutines are implemented with per-task embedded pointer-triplet
stacks (`prefix_base / prefix_top / prefix_max`). The JSON parser uses two
such stacks — one for parser state addresses, one for structural frames —
to resume mid-document across mailbox yields with no heap allocation.

### Layers

The build is split into layers whose dependencies point strictly downward.
Each is its own static library, and per-target linkage flags make an
accidental upward dependency fail to link rather than compile silently.

```
velo_core  ◄──  velo_lib  ◄──  velo_lang_rt  ◄──  velo_lang  ◄──  velo_apps  ◄──  velo (executable)
```

- **`velo_core`** (`src/velo/core/`) — the runtime needed by everything:
  engine, scheduler, task, messaging, sync/thread primitives, qsbr, ipc, and
  logging.
- **`velo_lib`** (`src/velo/lib/`) — collections and formats built on core but
  not needed by the scheduler: ptrie, hashmap, json, regex.
- **`velo_lang_rt`** and **`velo_lang`** — the domain language's runtime and
  its front end, VM and C generator.
- **`velo_apps`** (`src/velo/apps/`) — the shell (`modules/shell/vsh.velo`,
  written in velo: the `--shell` REPL, the command table and the POSIX sh
  language) and the C half of its commands. Add a command as a row of
  `vsh.velo`'s table and its body (docs/shell.md, *The command table*).
- **`velo`** (`src/velo/main.c`, `src/velo/cli.c`) — the executable. It parses
  the CLI and configures logging, then drives the engine cluster.

Public headers live under `include/velo/` in a flat namespace (with
`collections/`, `formats/`, `utils/`, `apps/` subgroups); only the source tree
is grouped by layer, so include paths do not encode the layer.

## Module map

| Module | Layer | Header | Source | Purpose |
|---|---|---|---|---|
| Engine | core | `include/velo/engine.h` | `src/velo/core/engine.c` | Master tick loop, work-stealing, multi-core orchestration |
| Scheduler | core | `include/velo/scheduler.h` | `src/velo/core/scheduler.c` | O(1) round-robin ready queue, runs as a coroutine |
| Task | core | `include/velo/task.h` | `src/velo/core/task.c` | Base task header, exception raise macros |
| Task Pipeline | core | `include/velo/task_pipeline.h` | `src/velo/core/task_pipeline.c` | SPSC buses and mailbox routing for inter-thread messaging |
| Mailbox | core | `include/velo/mailbox.h` | *(inline)* | Per-task local ring-buffer queue (non-atomic) |
| Ref | core | `include/velo/ref.h` | `src/velo/core/ref.c` | Lock-free atomic reference counting |
| Sync | core | `src/velo/core/sync.h` | `src/velo/core/sync.c` | Platform-abstracted mutex/condvar |
| Log | core | `include/velo/utils/log.h` | `src/velo/utils/log.c` | Log levels, stream routing, string-driven config seam |
| SPSC Queue | core | `include/utils/spsc_queue.h` | `src/velo/core/spsc_queue.c` | Generic lock-free single-producer/single-consumer ring buffer |
| JSON | lib | `include/velo/formats/json.h` | `src/velo/lib/json.c` | Streaming JSON parser as a multi-stack coroutine task |
| Regex | lib | `include/velo/formats/regex.h` | `src/velo/lib/regex.c` | Thompson/Pike NFA regex: bytecode compiler + streaming matcher |
| Ptrie | lib | `include/velo/collections/ptrie.h` | `src/velo/lib/ptrie.c` | Lock-free-read path-compressed bitmap trie (QSBR reclamation) |
| Shell | apps | `include/velo/apps/shell_host.h` | `modules/shell/vsh.velo` | The REPL, the command table and the POSIX sh language, in velo (docs/shell.md) |
| Shell apps | apps | `include/velo/apps/builtins.h` | `src/velo/apps/builtins.c` | The C commands (`proc`/`eval`/`dbg`; `stats` in `live_view.c`) |
| CLI | exe | `include/velo/cli.h` | `src/velo/cli.c` | X-macro driven argument/env parser (executable only) |
| Types | core | `include/velo/types.h` | — | Central data dictionary — enums and structs |
| Config | core | `include/velo/config.h` | — | Hardware constants and build-mode flags |
| Macros | core | `include/velo/macros.h` | — | `VELO_CONTAINER_OF`, stack push/pop, error macros |

## Building

### Debug (with tests)

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build
```

### Release

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### Thread sanitizer

```sh
cmake -B build -DCMAKE_BUILD_TYPE=SanitizeThread
cmake --build build
ctest --test-dir build
```

> **Note:** Switching build type requires reconfiguring. Either remove
> `build/` first or pass `-DCMAKE_BUILD_TYPE=<type>` again — CMake will
> regenerate the cache.

### A velo application

`velo --emit-exe app.velo` builds a program into a native executable with
the host C compiler (`-o <path>` names it). In a CMake project,
`velo_add_executable(app app.velo)` from `cmake/VeloApp.cmake` does the same
as a target, installable and packageable with CPack (`cpack -G TGZ`, `DEB`,
...). Both link the runtime of a velo build tree. Details:
`docs/lang/README.md`, "Building an executable".

## Runtime options

The velo binary accepts the following flags:

| Flag | Values | Description |
|---|---|---|
| `--log-level <level>` | `debug` `info` `warning` `error` `critical` `fatal` | Set the minimum log severity (default: `info`; `warning` for `--shell`, `--shell-cmd` and a `.velosh` script) |
| `--log-file <target>` | A writable path, or `stdout` / `stderr` / `syslog` | Where log output goes (default: `stderr`, so diagnostics stay out of the program's own stdout) |
| `--syslog` | — | Redirect standard error and diagnostic output to syslog (POSIX only) |
| `--stderr-to-syslog` | — | Alias for `--syslog` |

## Debugging with GDB

To allow GDB to auto-load the project's `.gdbinit`, add the repository
path to your global GDB safe-path (run once):

```sh
echo "add-auto-load-safe-path $(pwd)" >> ~/.gdbinit
```
