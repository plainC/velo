<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The checker's frame budget — why `typecheck.c` frames are gated

## The story (gitea #190 → #191)

The maintainer's Visual Studio ctest run died inside `test_lang_typecheck`
with `0xC00000FD: Stack overflow` in `__chkstk()` at the ENTRY of
`check_expr_impl`, on the program `task main(): return 0`. Under gdb the
recursion at that point is seven frames deep (`typecheck_impl → check_task →
check_block → check_stmt → check_expr_expected → check_expr →
check_expr_impl`), so the crash was never about depth: it was per-frame
SIZE. GCC's `-fstack-usage` measured the checker's biggest frames at
`check_call` 8544 B, `check_task_sig_call` 7712 B, `check_expr_impl`
5008 B — a 1000–1700-line `switch` accumulates hundreds of `type_t`
temporaries, and where GCC overlaps the arms' locals, MSVC's `/Od` (the
Debug configuration every Visual Studio ctest runs) gives each its own
slot. Linux starts `main` with 8 MB; Windows with 1 MB (MSVC) or 2 MB
(MinGW).

Two fixes, in order:

- **The belt** (top-level `CMakeLists.txt`): every Windows executable links
  with a 16 MiB stack (`/STACK:16777216` on MSVC, `-Wl,--stack,16777216` on
  MinGW). Verified on the cross-build (PE `SizeOfStackReserve` 0x200000 →
  0x1000000) and confirmed by the maintainer: 110/110 green.
- **The root fix** (gitea #191): the giant arms became per-kind `static`
  helpers using the `bool *handled` convention `check_tensor_view` already
  used, so each recursion level carries only its own arm's locals; the
  binding tables too large for any single frame (`tvar_binding_t[16]`,
  `sig_t`, `tc_garg_t[16]`, `tc_dimocc_t[32]`, `velo_bind_result_t`, two
  256-pointer node arrays) moved into six LIFO scratch pools on `tc_t`
  (allocated once in `typecheck_impl`, `velo_arena_mark/_rewind`-style, an
  out-of-memory `tc_fail` on exhaustion, never UB); `intern_sig` takes a
  pointer instead of a 2.5 KB struct by value. Behaviour is unchanged by
  construction and by measurement: the emitted C and the VM's stdout /
  stderr / exit code are byte-identical over the whole corpus, and every
  negative case's diagnostic text and position are identical.

## The gate

`checker_frame_budget` (`tools/check_frame_budget.sh` +
`tools/frame_budget_helper.py`, registered in `tests/system/system_gates.cmake`)
compiles `src/velo/lang/typecheck.c` with its own command from
`compile_commands.json` plus `-fstack-usage` and FAILS on any frame of
2048 bytes or more that is not in the script's documented exception list.
It measures unoptimised (Debug) frames, the proxy for MSVC Debug: on any other
`CMAKE_BUILD_TYPE` an optimised build inlines callees and merges frames the
exception list does not name, so it skips there (gitea #1156).
It skips visibly (77) when there is no `compile_commands.json` or the
compiler does not know `-fstack-usage` (MSVC). Teeth: a planted
`char big[4096]` in `check_call` fails it; removing a real over-budget name
from the exception list fails it; a misspelt exception name is reported.

The exception list is the honest remainder, each with a reason in the
script: `typecheck_impl` (runs once, not recursive), three macro-expansion
functions (their own recursion cap, unreached by ordinary code), and six
open items — `meta_method_matches`, `check_lambda_impl`,
`ty_from_annotation_func_type`, `check_expr_impl`, `check_block`,
`check_stmt` (the last two are dominated by one loop body, not sibling
arms, so arm extraction does not apply). Shrinking those is follow-up work;
adding a NEW name to the list is not — that is the regression the gate
exists to refuse.

`codegen.c` is REPORTED by the same run but not gated: `codegen_emit` is
~37 KB and belongs to its own slice.

## What the gate cannot see

`-fstack-usage` here measures GCC (and the MinGW cross-compiler, whose
table is close to GCC's — with one frame, `check_call_builtin_dict_set`
at 2128 B, just over the line there while comfortably under it natively).
Neither reproduces MSVC's per-local-slot inflation, so the MSVC frame sizes
remain unmeasured; the belt covers them, and the maintainer's ctest is the
only instrument that would see a regression there.
