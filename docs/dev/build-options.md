<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Build options

## Build

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Debug && cmake --build build
ctest --test-dir build
```

Release: `-DCMAKE_BUILD_TYPE=Release`. Thread-sanitizer: `-DCMAKE_BUILD_TYPE=SanitizeThread` — bootstrap `build-tsan/` with it once per clone so the `tsan_build` compile gate stops skipping (see Tests).

**`-DVELO_ARCH_POPCNT=ON` is a COMPATIBILITY PROMISE, not a tuning knob**, which
is why it is off by default. POPCNT is not baseline x86-64, so `velo/bitops.h`
dispatches on it at run time (1.21 ns/op); the option lets the compiler assume
it and the dispatch collapses to one inlined `popcntq` (0.44 ns/op — both
MEASURED at -O2 over 200M ops, and the gap is INLINING, which no runtime
mechanism recovers). The cost is that the binary then requires a 2008-or-later
CPU (Nehalem / Barcelona — the x86-64-v2 baseline RHEL 9 already assumes), so
leave it off for anything that must run on older hardware. It adds `-mpopcnt`
on GNU-like x86 compilers and defines `VELO_BITOPS_ASSUME_POPCNT` for ALL of
them, which is what lets MSVC skip its cached-CPUID check and call
`__popcnt64` directly. No consistency between translation units is required:
each picks its own arm from the same header, and every one has INTERNAL LINKAGE,
so there is no ABI to mismatch. Verified with the option on: zero `__cpu_model`
references in the binary, and `ctest` green.

**`-DVELO_PTRIE_WIDTH=5|6` picks the ptrie's bits per level; 6 is the
default.** It is private to `ptrie.c` (no ABI, nothing reaches the emitted C);
the default build also runs the width-sensitive ptrie tests at 5 (`*_w5`);
the default is read from ptrie.c's `#define`.
Measurements and the reason for the default: docs/ptrie/README.md "WIDTH 5
vs 6".

**`-DVELO_PTRIE_HEAP=OFF` is the malloc A/B build; the system runner learns
it as `--have-ptrie-heap=0`** (CMake and `tools/win_system_tests.sh` pass it),
so the `cores_*ptrie_reserve_env_bad*` rows, which expect the region heap's
warning, skip there. By hand on that build:
`python3 tests/system/run_tests.py <velo> --groups=cores --have-ptrie-heap=0`.

**`-DVELO_VM_DISPATCH=switch|goto` picks the bytecode VM's dispatcher
(gitea #410 S3); `switch` is the default.** `switch` is the ISO C11 reference
and the only choice on MSVC; `goto` is computed goto (labels as values,
threaded: every instruction ends in its own indirect jump), GCC/clang only,
and a configure error elsewhere. Both run the SAME instruction bodies
(`src/velo/lang/vm_ops_*.inc`, through `VM_OP`/`VM_NEXT`; vm.c's dispatch
comment). Opt-in rather than auto (DEC-410-S3-1): measured with GCC 15 at
Release on a loaded 32-thread box, `goto` was 1-5% faster on dispatch-bound
programs and within noise across `bench_lang_eval` (geomean 0.986); re-measure
on an idle box before flipping the default. Every GCC/clang switch build also
compiles vm.c the goto way (`vm_goto_check.c`, never linked), so an opcode
without an instruction body fails the build in either mode.

**`VELO_TENSOR_ACCEL` is AUTO-DETECT (ruled 2026-09-04, docs/tensor-design.md
DEC-T6-4-2): ON when a CBLAS is found at configure time, OFF when it is not**
— the same `option(... ON)` + graceful-`find_library`-miss idiom `VELO_EXTERN`
(libffi, `src/CMakeLists.txt`) already uses, picked over a tri-state cache var
because nothing downstream needs to tell "auto-detected" apart from
"explicitly requested". `-DVELO_TENSOR_ACCEL=OFF` remains a fully working
opt-out (skips `find_library` entirely — no CBLAS reference in the binary,
verified with `nm`); explicit `=ON` is unchanged from before (a miss there was
always a STATUS message and the pure-C core, never a hard failure). See the
option's own comment in `src/CMakeLists.txt` for the full argument and the
history of why it was OFF by default before this ruling.
**CACHE SEMANTICS: this only affects a FRESH configure.** `option()` sets a
cache variable once; an existing `build/` directory keeps the
`VELO_TENSOR_ACCEL` it was first configured with. To pick up the new default
on an existing clone: `cmake -B build -UVELO_TENSOR_ACCEL` (unsets just that
cache entry and lets `option()` re-evaluate it) or delete `build/` and
reconfigure from scratch. Either way, explicitly passing `-DVELO_TENSOR_ACCEL=
ON`/`=OFF` on any configure still overrides the default, cached build dir or
not, same as any other CMake option.
**THE HONEST COST: on a box where CBLAS is present, the now-default ON build
links OpenBLAS, and `test_lang_codegen` (the suite's own wall-clock floor,
~1750 spawned children) takes the cgroup-cage's SCOPE arm instead of its
`ulimit` arm** — MEASURED on the 32-thread desktop box, pinned-pool ON build:
~90-92 s for that one test standalone vs the cage slice's 52.7 s
`ulimit`-arm figure on the same box (the 52.7/90.4 pairing recorded in
docs/tensor-design.md's cage-migration note), so
`tools/verify.sh`'s whole-ladder wall clock grows by roughly the same amount
(see the ctest-width bullet below for the measured whole-ladder number). This
is a real, permanent cost of the new default wherever CBLAS is installed, not
a regression to chase — the pure-C core's answers are bit-identical either
way, and `-DVELO_TENSOR_ACCEL=OFF` opts back out of it. **On the 4-core travel
box, CBLAS is presently absent, so auto-detect stays OFF there and this
default change is a no-op** — verify this each time before assuming otherwise,
since installing any BLAS package would flip it.

Module build options (see `docs/modules.md`): `-DVELO_MODULES=<a;b>` statically
links the named `modules/<name>/<name>.c` into the binary; `-DVELO_PLUGINS=<a;b>`
builds them as loadable `.so` plugins instead (POSIX only).

Windows (MinGW-w64 cross-compile from Linux), needs `gcc-mingw-w64-x86-64`:

(see docs/dev/windows-and-wine.md)

## What a native program links (section gc, gitea #526)

The runtime archives (`velo_core`, `velo_lib`, `velo_lang_rt`) are compiled a
section per function and per object (`-ffunction-sections -fdata-sections`;
MSVC `/Gy /Gw`), and a native program's link keeps only the sections it
reaches: `velo --emit-exe` and `velo_add_executable()` pass `--gc-sections`
(Apple `-dead_strip`; MSVC's link does `/OPT:REF` by default without
`/DEBUG`) and compile the emitted unit the same way. Without it the linker
pulls an archive member whole for one reference, and every program carried
the whole engine, the file-root world and the extern tier. The `velo`
executable links with no gc: it exports the runtime to plugins, and every
exported symbol is a gc root anyway. `velo_cmake_app` case 4b pins both
routes' flags.

Measured on Linux, GCC, a Release tree (2026-12-01), file bytes:

| program | before | after |
|---|---|---|
| examples/ack.velo | 342,688 | 174,752 (-49%) |
| examples/inventory.velo | 462,328 | 266,984 (-42%) |
| examples/tls_echo.velo | 514,448 | 328,488 (-36%) |
| examples/http_hello.velo | 716,872 | 536,376 (-25%) |
| apps-velo/landq.velo | 1,935,296 | 1,758,032 (-9%) |
| apps-velo/loopboard.velo | 2,321,376 | 1,989,600 (-14%) |

What stays: in a trivial program, the runtime (about 86 KB of text: scheduler,
engine, the file-root world, cpu topology, the cluster boot); in an http
program, the http module's own code (about 160 KB of text, reachable through
the server's dispatch, so not dead). `tools/compiler_report.sh` links the same
way, so its `bin_bytes` is what a user's `--emit-exe` gets.

## Repo-relative `__FILE__` (gitea #2097)

The tree builds with `-fmacro-prefix-map=<source root>/=` (gcc 8+, clang 10+;
top-level `CMakeLists.txt`), so `__FILE__` in a log line, a raise or an assert
reads `src/velo/core/scheduler.c`, not the clone's absolute path. Before, the
same tree measured bigger in a clone with a longer path (a remote
ladder ran 8 bytes over `bin_size`'s ack row on a tree green elsewhere).
`velo --emit-exe` maps the app's own unit too, when it runs the default `cc`
(a compiler named by `VELO_CC` or `CC` gets the flags it got before): the
runtime headers it inlines read `include/velo/<h>` (in the runtime archives,
the repo-relative `src/../include/velo/<h>`), the temp unit one fixed name,
`velo_emit.c`. Not `-ffile-prefix-map`:
that also rewrites the debug info, and a debugger or a sanitizer report run
outside the root would no longer find the source. MSVC takes `/d1trimfile:`
(undocumented, probed at configure time; cl rejects an unknown `/d1` flag),
skipped for a root holding a space, with the root in forward slashes (cl trims
a backslash `__FILE__` with it; a backslash root is an escape error inside
CMake 4.3's `check_c_compiler_flag`); `--emit-exe` under MSVC does not map yet.
The out-of-tree helpers (`cmake/Velo*.cmake`) compile only the emitted unit,
whose header paths stay absolute (they do not affect the runtime archives).

## Further details

- "`-DVELO_TENSOR_ACCEL=OFF` is a full opt-out; ON takes the cgroup-cage SCOPE arm in `test_lang_codegen` (a real, permanent cost; ~90 s vs ~53 s there). The 4-core travel box has no CBLAS — verify before assuming. ctest width is the standard `nproc/2` for ON too."
