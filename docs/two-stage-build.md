<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The two-stage build (gitea #1002)

## Current state

- **S1 (landed):** the seam and the stage-1 compiler. `velo_stage1` is
  `velo` without the velo-written modules. The apps code reaches a module
  only by name, through `velo/apps/linked_modules.h`. The modules `velo`
  links are one CMake list, `VELO_APPS_VELO_MODULES` (`src/CMakeLists.txt`),
  and the lookup table is generated from it.
- **S2 (landed):** the build emits those modules' C into the build directory
  (`build/src/modules/<name>/<name>.gen.c`). No `modules/*/*.gen.c` is
  checked in, and `.gitignore` keeps it that way.
  - Natively, `velo_stage1` emits.
  - A cross build emits with a host compiler: `-DVELO_EXECUTABLE=<a native
    velo>` when given, else a host stage 1 that it configures and builds
    itself under `<build>/stage1-host/`.
  - Gates: `passes_generated_fresh` (the old `echo_module_generated_fresh`,
    narrowed to the passes) and the new `two_stage_build`.
- **S3 (landed, gitea #1013):** an emit replaces its `.gen.c` only when the
  bytes changed, so a compiler edit that leaves a module's C alone re-runs
  the emit but recompiles nothing (Make and Ninja alike; "Incremental
  builds" below).
- **Stays checked in:** what the compiler itself needs, so a build-time emit
  would need a stage 0: the compiler passes (`src/velo/lang/passes/*.gen.c`,
  `docs/lang/passes.md`, gate `passes_generated_fresh`) and the codegen
  tables (`src/velo/lang/*.gen.inc`, `docs/codegen-tables.md`, gate
  `codegen_tables_generated_fresh`).
- **Open:** the MSVC build has not been run on the change (no box here); see
  "MSVC" below for what it needs.

## Why

`velo` links the shell (`modules/shell/vsh.velo`) and its command modules,
all written in velo. The binary that emits their C cannot be the binary
being linked, so that C was checked in, and a freshness gate re-emitted it on
every ladder. It caused nearly every landing conflict: `vsh.gen.c` changed
with every `vsh.velo` edit and with every codegen change. Only `velo --shell`
and the command stages need it; the compiler itself never does. User ruling
2026-11-06: generated C that is not needed is not kept.

## The shape

```
velo_main (OBJECT: main.c, main_emit.c, main_lang.c, cli.c)
velo_apps_c (OBJECT: the hand-written apps C)

velo_stage1 = velo_main + velo_apps_c + linked_modules_stage1.c
              + velo_modules, velo_lang, velo_lib, velo_core
     |  --emit-module, one custom command per VELO_APPS_VELO_MODULES row
     v
velo_apps   = velo_apps_c + build/src/modules/<name>/<name>.gen.c + the table
velo        = velo_main + velo_apps + the same libraries
```

- **Linked modules are looked up by name.** `velo_apps_linked_module(name)`
  returns the manifest or NULL. `velo_apps_linked_module_register(name)` is
  the register-on-first-use that every consumer used to write by hand: the
  shell, the stage commands, `dbg` in both debug drivers, and `dap`.
  - In `velo` the answer comes from a table that CMake generates from
    `VELO_APPS_VELO_MODULES`.
  - In `velo_stage1` it is always NULL. The shell, `--shell-cmd`, the stage
    commands, `--debug` and `--dap` find no module there and report it the
    way any unregistered module is reported ("velo: cannot start the
    shell").
  - Stage 1 is a build tool: it is never installed and never run by a test.
- **One object set, two links.** The shared sources are OBJECT libraries, so
  stage 1 and the final binary compile them once and cannot drift apart in
  flags. `velo_apps` stays the target the tests link.
- **The emit** is `cmake/VeloEmitModule.cmake` (the `velo_add_module`
  script: a temporary file, renamed only on success), into a directory named
  for the module (unique, as its manifest symbol is), so parallel emits never
  share a temporary. Its OUTPUT is a stamp, `<name>.stamp`, touched on every
  successful emit; the `.gen.c` is a BYPRODUCT, renamed into place only when
  its bytes differ from the file already there (`-DVELO_STAMP`). The stamps
  are `velo_apps` sources, which is what makes the Makefile generator run
  them. A failed emit removes the `.gen.c` and the stamp.
- **Dependencies:**
  - Each emit depends on the compiler and on every `.velo` in its module's
    directory, because a module imports its siblings (`vsh.velo` imports
    `vsh_*.velo`). The glob is `CONFIGURE_DEPENDS`, so a new sibling is
    picked up.
  - The stdlib is embedded in the compiler, so a stdlib edit relinks stage 1
    and re-emits.
  - A module that imported a file outside its own directory would need that
    directory added to its emit's DEPENDS. Nothing pins this edge on an
    incremental build (a clean build cannot miss it); the root fix is a
    depfile from `--emit-module` and `add_custom_command(DEPFILE ...)`.
- **A failed emit fails the build of `velo`** (and so every test linking
  `velo_apps`), where it once failed only the freshness gate: a codegen
  change that makes a linked module decline, or emit C that does not compile,
  stops the build there. Diagnose with `velo_stage1 --why-not-native
  modules/<dir>/<name>.velo` (or `build/src/velo_stage1 --emit-module`).

## Incremental builds (measured, 32-thread box, Debug, -j4)

| Change | Before #1002 | After #1002 |
|---|---|---|
| clean build, everything | 10.7 s | 15.3 s |
| clean build, `velo` only | 5.3 s | 8.9 s |
| compiler edit (`codegen.c`), `velo` | 0.9 s | 6.8 s |
| `vsh_jobs.velo` edit, `velo` | (a hand re-emit) | 5.7 s: re-emit `vsh`, recompile it, relink |
| no-op | | 0.65 s |
| clean MinGW cross build, everything | 23.3 s | 27.1 s (host stage 1 included) |

- **A compiler change re-emits every module.** Their C is stage-1 output, and
  the critical path is the `vsh` emit (about 3.4 s idle). The emit cannot be
  skipped: the C is a function of the compiler, and only running it shows
  whether the bytes changed (no input short of the compiler binary is known
  to be unchanged).
- **A module edit re-emits only that module**, then relinks `velo_apps` and
  `velo` if its C changed.
- **Unchanged C is not recompiled** (gitea #1013). The emit's OUTPUT is the
  stamp and the `.gen.c` a byproduct it rewrites only on a byte change:
  - Ninja: CMake writes `restat = 1` on the emit edges, so a kept `.gen.c`
    is restatted and its object, `libvelo_apps.a` and `velo` stay
    up to date (`velo` still relinks when the compiler libraries changed).
  - Unix Makefiles: the stamps are `velo_apps` sources, which CMake runs in
    the target's `depend` pass, before the `build` pass compares each
    `.gen.c` against its object; a kept `.gen.c` stays older than its object
    and is not recompiled. The stamp is what keeps Make from re-running the
    emits on every build: a kept `.gen.c` named as the OUTPUT would stay
    older than the compiler.
  - Make has no rule for a byproduct, so a `.gen.c` deleted on its own
    beside a current stamp would fail every build. Under Makefile generators
    only, `velo_apps` depends on `velo_apps_emit_guard`, an always-run
    `cmake -P` step that drops the stamp of any missing `.gen.c`, and the
    emit runs again (about 10 ms a build). One gap stays: a per-object
    convenience rule (`make -C build/src modules/vsh/vsh.gen.c.o`) bypasses
    the depend pass and compiles whatever `.gen.c` is there.
  - The Visual Studio generators run the same custom commands but were not
    measured or pinned (no box here).
  - A MinGW cross build gets the same: a compiler edit rebuilds the host
    stage 1 and re-emits, and recompiles no unchanged `.gen.c`.

Measured 2026-11-07, 32-thread box shared with other lanes (load 13 to 26
across the run), Debug, `cmake --build <dir> -j4 --target velo`, best of
three, before and after interleaved:

| Change, `velo` | Make before | Make after | Ninja before | Ninja after |
|---|---|---|---|---|
| no-op | 0.69 s | 0.70 s | 0.60 s | 0.61 s |
| `touch codegen.c` | 8.06 s | 5.62 s | 7.93 s | 5.43 s |
| `vsh_jobs.velo`, comment appended (C unchanged) | 7.14 s | 5.08 s | 7.23 s | 4.94 s |
| `vsh_jobs.velo`, comment line prepended (C changes) | 7.78 s | 7.19 s | 7.75 s | 6.91 s |

What remains of a compiler edit is the compiler's own rebuild, the
stage-1 link, the `vsh` emit and the final link; the `vsh` emit (a Debug
stage 1) is now the critical path, and making it cheaper is compiler work.

## Cross builds (MinGW)

A cross build cannot run its own binaries, so `velo_stage1` is not defined
there.

- **With `-DVELO_EXECUTABLE=<a native velo>`**, the emits run that binary.
  This is the existing option `cmake/VeloModule.cmake` already uses for
  cross-built modules. It must be built from the SAME tree and rebuilt after
  any compiler change: the emits depend only on that file, so a stale binary
  silently emits the old lowering. A stage 1 or a final `velo` of the same
  revision emit the same C.
- **Without it**, an `ExternalProject` (`velo_stage1_host`) configures this
  source tree for the host under `<build>/stage1-host/` and builds only its
  `velo_stage1`.
  - It sees none of the caller's cross setup: the configure runs with `CC`,
    the flag variables and `CMAKE_TOOLCHAIN_FILE` unset and an empty
    toolchain file, and the inner build refuses to be a cross build itself.
  - On Makefile generators the build joins the outer make's jobserver;
    elsewhere it builds with `--parallel 4`.
  - A multi-config generator (Ninja Multi-Config, Visual Studio) is refused
    at configure time with a pointer to `-DVELO_EXECUTABLE`: the host binary's
    per-config path cannot be named ahead of the build.
  - It is asked on every build (`BUILD_ALWAYS`) and is incremental, so a
    compiler edit reaches it, and the emits rerun only when its binary
    changes.
  - `cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake` and
    `tools/win_build.sh` are unchanged.

The emitted C is already platform-`#if`'d, so a host emit is a correct
Windows unit. Measured: the cross build's 18 units are byte-identical to the
native build's.

## MSVC

The maintainer's MSVC box builds natively, so it builds and runs its own
`velo_stage1`.

- `$<TARGET_FILE:velo_stage1>` resolves per configuration on the Visual
  Studio generators.
- The emit is a `cmake -P` step, with no shell.
- A Visual Studio CROSS configuration (say an ARM64 target from an x64 host)
  must pass `-DVELO_EXECUTABLE`; it is refused otherwise (see above).
- Stage 1 links no export `.def`: it hosts no `@extern` at run time.
- The final `velo.exe` keeps `velo_export_host_externs(velo MODULES)`. The
  modules' `.def` is still derived from the `.velo` sources, so it does not
  depend on the emitted C.

Nothing here could be run on MSVC. The MinGW build with
`-DVELO_WIN_EXPORTS_DEF=ON`, which is the MSVC link configuration, linked
both `velo.exe` and `velo_stage1.exe` at S1 (S2 defines no stage 1 in a
cross build).

## Gates

- **`passes_generated_fresh`** (`tools/check_gen_fresh.sh`) keeps the
  checked-in passes equal to a fresh emit.
- **`emit_deterministic`** keeps emission byte-deterministic. Stage 1 and a
  cross host emit the same C because of it.
- **`two_stage_build`** (`tools/check_two_stage_build.sh`) copies the
  worktree to the scratch volume, configures a fresh build directory there,
  builds `velo`, and runs one caged shell line. An incremental ladder cannot
  see a missing ordering edge; teeth-checked by planting one: the emit naming
  stage 1 by path with no edge, which fails the clean build. It also refuses
  a checked-in `modules/*/*.gen.c`. It belongs to the `two_stage` group of
  `tools/ladder_paths.tsv`.
  - Then it pins the incremental contract, under Unix Makefiles and (when
    installed) Ninja: (a) a comment appended to a compiler source relinks
    stage 1 and re-runs the `vsh` emit but leaves `vsh.gen.c` and its object
    older than the edit; (b) an edit to the banner the C backend writes
    replaces `vsh.gen.c` and recompiles it; (c) a `vsh.gen.c` deleted on its
    own is emitted again.
  - Teeth: the emit wiring reverted to always rewriting fails (a) under each
    generator; a compare that never matches fails (a); one that always
    matches fails (b); the Make guard removed fails (c) under Make.

## Adding a velo-written module to `velo`

1. Write `modules/<name>/<name>.velo`.
2. Add `<name>/<name>.velo` to `VELO_APPS_VELO_MODULES` in
   `src/CMakeLists.txt`.
3. A shell command also needs its `_commands` row in `modules/shell/vsh.velo`.
   When its body is the module's `main` on a stage, it also needs its name in
   `k_stage_modules` (`src/velo/apps/builtins.c`).
   `test_shell_table_matches_the_c_side` holds the two together.

No `.gen.c` is written or checked in. The build emits it into
`build/src/modules/<name>/<name>.gen.c`. If the module imports a stdlib
module that another linked module also imports, it needs its own
`@abi[prefix=...]`: the loader merges a whole imported module's declarations
into one binary.
