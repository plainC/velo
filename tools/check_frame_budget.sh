#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE CHECKER FRAME-BUDGET GATE (gitea #191). MSVC Debug gives every local a
# distinct stack slot even where GCC overlaps sibling scopes, so a checker
# frame GCC measures at a few KB can be several times larger there — that
# gap is exactly what turned typecheck.c's giant per-kind switches/if-chains
# into a real stack overflow (test_lang_typecheck, 0xC00000FD in
# check_expr_impl's ENTRY, on nothing deeper than `task main(): return 0`).
# We cannot run MSVC here, so this gates the number we CAN measure: GCC
# -fstack-usage over typecheck.c (the checker both backends share) and, best
# effort, codegen.c. Shrinking every frame under the budget is what makes
# the *aggregate* recursion-chain depth survive a 1 MiB stack; a single
# function's GCC-measured size is a proxy, not the real MSVC number, so the
# budget has headroom baked in on purpose (see BUDGET below).
#
# WHAT IT DOES: takes each file's own compile command straight from
# compile_commands.json (so this can never be laxer OR stricter than the
# real build — no hand-copied flag list to drift), adds -fstack-usage,
# compiles to a scratch object, and inspects the resulting .su. Any frame at
# or above BUDGET bytes fails the gate; the top 10 frames print either way
# (so a passing run still shows where the headroom is going).
#
# SKIPS VISIBLY (77), never silently: a non-Debug CMAKE_BUILD_TYPE (optimised
# frames are inlined and merged; the known-over list is Debug-tuned), no
# compile_commands.json (an
# unconfigured build dir — this needs CMAKE_EXPORT_COMPILE_COMMANDS, ON by
# default at the top-level CMakeLists.txt), the file missing from it, or a
# compiler that rejects -fstack-usage (MSVC, most clang builds). A gate that
# cannot measure anything must never report "0 over budget" as if it had.
#
# TEETH: plant `char big[4096];` in some checker function in a SCRATCH COPY
# (never the tree under test — see CLAUDE.md's scratch-root policy) and
# re-run; the planted function must appear in the failure list.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
# The build dir to read compile_commands.json from: an explicit $1 (how the
# ctest registration points this at CMAKE_BINARY_DIR, which is not always
# literally named "build"), else VELO_FRAME_BUDGET_BUILD for a by-hand run
# against a differently-named tree, else "$root/build" for the common case.
build=${1:-${VELO_FRAME_BUDGET_BUILD:-"$root/build"}}
budget=${VELO_FRAME_BUDGET_BYTES:-2048}

# KNOWN EXCEPTIONS (gitea #191 slice 1), not a way to silence a NEW
# regression: every one of these was open when this gate was written, is
# individually measured below, and is one of two shapes neither of which
# compounds with the ORDINARY (non-macro) recursive expression-checking
# depth the bug report's crash actually walks (typecheck_run -> check_task
# -> check_block -> check_block_stmts -> check_stmt -> check_expr -> check_expr_impl, on nothing
# but `task main(): return 0`):
#   - RUNS ONCE PER COMPILE, never recursively: typecheck_run (the
#     top-level driver; typecheck_impl is its timing wrapper, #525) -- its
#     size is real setup/teardown code, mostly calloc/OOM-check pairs for
#     the pools, but it is one frame total, not one frame PER nesting
#     level).
#   - ON THE MACRO-EXPANSION PATH, which already has its own SEPARATE
#     recursion cap (VELO_LANG_MACRO_MAX_DEPTH=64, tc->macro_expand_depth,
#     checked before either of these can recurse) and is never reached by
#     ordinary (non-@macro) code at all -- macro_expand,
#     macro_expand_procedural and macro_item_expand_procedural were the
#     three named here, until gitea #327 moved all three (verbatim) into
#     typecheck_macro.c, which is report-only below for the same reason
#     codegen.c's split-out siblings are: they keep whatever frame size
#     they had, and the fatal gate now only watches the file they left.
# The rest (meta_method_matches, check_lambda_impl,
# ty_from_annotation_func_type, check_expr_impl, check_block_stmts, check_stmt)
# are real, measured, open follow-up -- see the #191 landing report for
# each one's current size and what was tried. Removing a name from this
# list without shrinking the function it names makes the gate lie; add a
# name here only with the same measurement discipline.
frame_budget_known_over="typecheck_run meta_method_matches check_lambda_impl
ty_from_annotation_func_type check_expr_impl check_block_stmts check_stmt"
# codegen.c is reported (its own giant per-kind emit switches are the same
# shape) but does not fail the gate yet -- this slice's mandate is the
# checker typecheck.c shares with both backends; codegen.c is named as
# future work, not silently swept in.
# gitea #401 split the rest of typecheck.c by concern into
# typecheck_types.c, typecheck_annot.c, typecheck_sig.c, typecheck_call.c,
# typecheck_expr.c and typecheck_stmt.c. Unlike the #318/#327 satellites
# below, these carry the ORDINARY recursive expression-checking path this
# gate exists for (check_block -> check_block_stmts -> check_stmt -> check_expr ->
# check_expr_impl), so they stay FATAL: the move must not take that path
# out of the gate's sight. The known-over list is shared; check_one hands
# each file only the names it defines.
files="src/velo/lang/typecheck.c
src/velo/lang/typecheck_types.c
src/velo/lang/typecheck_types_diag.c
src/velo/lang/typecheck_types_lookup.c
src/velo/lang/typecheck_types_proto.c
src/velo/lang/typecheck_annot.c
src/velo/lang/typecheck_annot_reach.c
src/velo/lang/typecheck_annot_subst.c
src/velo/lang/typecheck_sym.c
src/velo/lang/typecheck_sig.c
src/velo/lang/typecheck_sig_inst.c
src/velo/lang/typecheck_sig_call.c
src/velo/lang/typecheck_call.c
src/velo/lang/typecheck_call_tensor.c
src/velo/lang/typecheck_call_method.c
src/velo/lang/typecheck_call_builtin.c
src/velo/lang/typecheck_call_keyed.c
src/velo/lang/typecheck_expr.c
src/velo/lang/typecheck_expr_ops.c
src/velo/lang/typecheck_expr_literal.c
src/velo/lang/typecheck_expr_errors.c
src/velo/lang/typecheck_stmt.c
src/velo/lang/typecheck_stmt_assign.c
src/velo/lang/typecheck_stmt_pattern.c
src/velo/lang/typecheck_stmt_flow.c
src/velo/lang/typecheck_stmt_loop.c"
# gitea #318 split codegen_seq.c (evaluation-order sequencing),
# codegen_eq.c (per-shape eq/copy/typedef emission), codegen_ctype.c
# (the static-type -> ctype mapping), and codegen_stmt.c (C-statement
# lowering onward: statement emitters, per-task/enum/struct emission,
# program assembly, the public entry points) out of codegen.c verbatim;
# their functions keep whatever frame size they had, so all four join the
# same report-only set rather than silently dropping out of sight.
# gitea #327 likewise split typecheck_macro.c (the `@` meta-expansion forms
# and all three `@macro` tiers), typecheck_decl.c (monomorphization plus
# task/struct declaration checking), and typecheck_derive.c (`@derive`
# struct-method synthesis plus refinement-constructor synthesis) out of
# typecheck.c; report-only for the same reason -- moving a giant frame to a
# new TU does not shrink it.
report_only_files="src/velo/lang/codegen.c src/velo/lang/codegen_borrow.c src/velo/lang/codegen_borrow_alias.c src/velo/lang/codegen_decline.c src/velo/lang/codegen_seq.c src/velo/lang/codegen_eq.c src/velo/lang/codegen_eq_tuple.c src/velo/lang/codegen_ctype.c src/velo/lang/codegen_stmt.c src/velo/lang/typecheck_macro.c src/velo/lang/typecheck_macro_item.c src/velo/lang/typecheck_macro_procedural.c src/velo/lang/typecheck_meta.c src/velo/lang/typecheck_meta_fold.c src/velo/lang/typecheck_decl.c src/velo/lang/typecheck_decl_extern.c src/velo/lang/typecheck_decl_struct.c src/velo/lang/typecheck_decl_task.c src/velo/lang/typecheck_derive.c src/velo/lang/typecheck_derive_iter.c src/velo/lang/typecheck_derive_pfor.c src/velo/lang/typecheck_derive_refine.c"
# gitea #401 split codegen_stmt.c by concern (codegen_stmt_lower.c,
# codegen_task.c, codegen_struct.c, codegen_export.c, codegen_program.c),
# then codegen.c (codegen_classify.c, codegen_types.c, codegen_native.c,
# codegen_feature.c, codegen_extern.c, codegen_render.c, codegen_expr.c);
# the moved functions stay report-only, for the same reason.
report_only_files="$report_only_files src/velo/lang/codegen_stmt_lower.c src/velo/lang/codegen_task.c src/velo/lang/codegen_struct.c src/velo/lang/codegen_export.c src/velo/lang/codegen_program.c"
# gitea #906 split codegen_stmt.c, codegen_export.c and codegen_struct.c further.
report_only_files="$report_only_files src/velo/lang/codegen_stmt_match.c src/velo/lang/codegen_stmt_exit.c"
report_only_files="$report_only_files src/velo/lang/codegen_export_convert.c src/velo/lang/codegen_export_wrap.c src/velo/lang/codegen_struct_keyed.c src/velo/lang/codegen_struct_closure.c src/velo/lang/codegen_struct_proto.c"
report_only_files="$report_only_files src/velo/lang/codegen_types_ctype.c src/velo/lang/codegen_types_closure.c src/velo/lang/codegen_types_frame.c"
report_only_files="$report_only_files src/velo/lang/codegen_classify_call.c src/velo/lang/codegen_classify_await.c"
report_only_files="$report_only_files src/velo/lang/codegen_feature_spawn.c src/velo/lang/codegen_eq_nest.c src/velo/lang/codegen_native_graph.c src/velo/lang/codegen_stmt_fuse.c"
report_only_files="$report_only_files src/velo/lang/codegen_classify.c src/velo/lang/codegen_types.c src/velo/lang/codegen_native.c src/velo/lang/codegen_native_boundary.c src/velo/lang/codegen_feature.c src/velo/lang/codegen_extern.c src/velo/lang/codegen_render.c src/velo/lang/codegen_expr.c"
# gitea #1864 moved the refusal walk out of codegen_native_boundary.c.
report_only_files="$report_only_files src/velo/lang/codegen_refusal_walk.c"
report_only_files="$report_only_files src/velo/lang/codegen_expr_aggregate.c src/velo/lang/codegen_expr_binary.c src/velo/lang/codegen_expr_builtin.c src/velo/lang/codegen_expr_keyed.c src/velo/lang/codegen_expr_call.c src/velo/lang/codegen_expr_net.c src/velo/lang/codegen_expr_tensor.c"

cc_json="$build/compile_commands.json"
if [ ! -f "$cc_json" ]; then
    echo "check_frame_budget: no $cc_json — configure the build first" \
         "(CMAKE_EXPORT_COMPILE_COMMANDS is ON by default) — skipping visibly"
    exit 77
fi

# DEBUG BUILDS ONLY (gitea #1156). The gate is a proxy for MSVC Debug, where
# every local gets its own slot; the known-over list below names the frames of
# an unoptimised GCC build. An optimised build inlines callees into callers
# and merges frames the list does not name, so a Release run fails on frames
# that say nothing about the Debug stack. Nothing relies on a Release stack
# depth guarantee: the overflow this guards is MSVC Debug's. Skip visibly.
build_type=$(sed -n 's/^CMAKE_BUILD_TYPE:[A-Z]*=//p' "$build/CMakeCache.txt" \
    2>/dev/null | head -1)
case $build_type in
[Dd][Ee][Bb][Uu][Gg] | "") ;;
*)
    echo "check_frame_budget: CMAKE_BUILD_TYPE=$build_type, not Debug: the" \
         "known-over list is tuned to unoptimised frames — skipping visibly"
    exit 77
    ;;
esac

# GCC ONLY. The known-over list and the budget's headroom are GCC's Debug
# numbers; clang (any vendor) accepts -fstack-usage but lays frames out
# otherwise (Apple clang measured typecheck.c over budget in five frames GCC
# keeps under it), so its report would be a different gate. Skip visibly.
compiler_id=$(sed -n 's/^set(CMAKE_C_COMPILER_ID "\(.*\)")$/\1/p' \
    "$build"/CMakeFiles/*/CMakeCCompiler.cmake 2>/dev/null | head -1)
case $compiler_id in
*Clang*)
    echo "check_frame_budget: the C compiler is $compiler_id: the budget and" \
         "the known-over list are GCC's Debug frames — skipping visibly"
    exit 77
    ;;
esac

# Compiled artifacts live here, so the dir goes on the scratch root, never
# /tmp (tmpfs = RAM; CLAUDE.md, gitea #475).
# shellcheck disable=SC1091
. "$(dirname -- "$0")/scratch_root.sh"
scratch=$(mktemp -d "$VELO_SCRATCH/velo_frame_budget_XXXXXX") || exit 2
trap 'rm -rf "$scratch"' EXIT

# Probe -fstack-usage support with the FIRST target file's own compiler
# (never assume `cc`==the build's compiler — a cross toolchain's cc1 may
# differ). A compiler that silently ignores the flag (some clang builds)
# still emits no .su file, which the per-file check below catches the same
# way as an outright rejection.
first_file=$(printf '%s\n' "$files" | head -1)
probe_out=$(python3 "$root/tools/frame_budget_helper.py" probe-cmd \
    "$cc_json" "$first_file" 2>&1) || {
    echo "check_frame_budget: $probe_out"
    exit 77
}

all_ok=1
all_rows=""

check_one() {
    file=$1
    fatal=$2
    cmd_json=$(python3 "$root/tools/frame_budget_helper.py" cmd \
        "$cc_json" "$file" 2>&1) || {
        echo "check_frame_budget: $file not in compile_commands.json —" \
             "skipping visibly"
        return 77
    }
    obj="$scratch/$(basename "$file").o"
    su="$scratch/$(basename "$file").su"
    # The command from compile_commands.json begins with `cd <builddir>/src &&`,
    # so eval it in a SUBSHELL: eval'd at top level it changed this script's
    # own cwd, and every relative path resolved afterwards (a by-hand
    # `./tools/check_frame_budget.sh build-win`, the report-only second file)
    # resolved against the build dir instead of where the caller stood
    # (the #191 review's Should-fix).
    # shellcheck disable=SC2086
    if ! ( eval "$cmd_json" -fstack-usage -o "$obj" -c "$root/$file" ) \
            >"$scratch/cc.log" 2>&1; then
        echo "check_frame_budget: compiling $file with -fstack-usage failed:"
        cat "$scratch/cc.log"
        return 1
    fi
    if [ ! -f "$su" ]; then
        echo "check_frame_budget: no .su produced for $file — this" \
             "compiler likely ignores -fstack-usage — skipping visibly"
        return 77
    fi
    # Only the known-over names THIS file defines (a function definition
    # starts its line with its name), so a name that lives in a sibling of
    # the split family is not reported here as "no longer over budget".
    known=""
    for fn in $frame_budget_known_over; do
        if grep -q "^$fn(" "$root/$file"; then
            known="$known $fn"
        fi
    done
    if [ "$fatal" -eq 0 ]; then
        known="" # report-only files (codegen.c) don't share typecheck.c's list
    fi
    python3 "$root/tools/frame_budget_helper.py" report "$su" "$file" \
        "$budget" "$fatal" "$known"
}

# A known-over name that no fatal file defines any more (renamed, or moved
# out of the gated family) would otherwise drop out of every report
# silently; say so, so the list cannot go stale unseen.
for fn in $frame_budget_known_over; do
    defined=0
    for f in $files; do
        if grep -q "^$fn(" "$root/$f"; then
            defined=1
        fi
    done
    if [ "$defined" -eq 0 ]; then
        echo "check_frame_budget: NOTE: known-over name $fn is defined in" \
             "no fatal file -- moved, renamed or gone; review the list"
    fi
done

status=0
for f in $files; do
    check_one "$f" 1 || status=$?
    [ "$status" -eq 77 ] && exit 77
    [ "$status" -ne 0 ] && all_ok=0
done
for f in $report_only_files; do
    check_one "$f" 0 || true
done

if [ "$all_ok" -eq 0 ]; then
    echo "check_frame_budget: FAIL — one or more frames at or above" \
         "$budget bytes (see above)"
    exit 1
fi
echo "check_frame_budget: OK — every checker frame under $budget bytes"
