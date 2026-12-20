<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# docs/dev — engineering reference

The reasoning behind the project's engineering rules: why a rule exists,
what was measured, which failures shaped it. [CONTRIBUTING.md](../../CONTRIBUTING.md)
gives the short form; the files here hold the long one.

| File | What it holds |
|---|---|
| [language-invariants.md](language-invariants.md) | The static-typing / no-boxing invariant in full; the front-end seams table |
| [adding-constructs.md](adding-constructs.md) | The "every block context, both backends" checklist in full |
| [architecture-layers.md](architecture-layers.md) | The layer table and seams in full |
| [architecture-patterns.md](architecture-patterns.md) | Tasks, tiers, termination cleanup, stacks, messaging, ptrie/QSBR, code style in full |
| [conventions.md](conventions.md) | `init`/`create`/`destroy`/`release`, scheduler terminology, include policy in full |
| [module-map.md](module-map.md) | The full module table |
| [build-options.md](build-options.md) | `VELO_ARCH_POPCNT`, `VELO_TENSOR_ACCEL` auto-detect and cost, module options |
| [teeth-and-parity.md](teeth-and-parity.md) | `teeth_run.sh`/`teeth.sh`, `parity.sh`/`parity-asan.sh` exit codes, the shared cflags file, `cases_registered`, the park-count rule |
| [test-gates.md](test-gates.md) | The complete list of ctest gates and what each pins |
| [windows-and-wine.md](windows-and-wine.md) | MinGW cross-build, libffi, wine gates, `--target=windows`, MSVC portability gotchas |
| [c-query.md](c-query.md) | `tools/c_query.py`: outline, slice, callers and callees of the repo's C, from gcc's call graph |
| [api-language-gaps.md](api-language-gaps.md) | Census of the language gaps that bent stdlib APIs, ranked |

Comments elsewhere in the tree that name a rule by its old label point here:

| Old name | Now |
|---|---|
| wine recipe | [windows-and-wine.md](windows-and-wine.md#wine-runs-the-cross-builds-tests) |
| Windows FFI note | [windows-and-wine.md](windows-and-wine.md#mingw-cross-build-and-libffi) |
| `build-asan` / `build-ubsan` recipe | [teeth-and-parity.md](teeth-and-parity.md#a-native-slices-inner-loop-is-paritysh-and-parity-asansh) |
| "Task Header Tiers", "Termination Cleanup Invariant", "Messaging — Two-Tier Pipeline" | [architecture-patterns.md](architecture-patterns.md) |
