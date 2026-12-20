#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE RESOLVED-AST CONTRACT, SWEPT (gitea #323): docs/lang/resolved-ast.md's
# contract is enforced in-process for FREE by every ctest case that reaches
# native emission on a Debug build -- codegen_emit calls
# velo_ast_verify_resolved() right after the recording check settles, under
# NDEBUG, and aborts (naming the offending node) the moment a promised
# stamp (rtype/resolved_decl/...) is missing. This script is the DEDICATED,
# clearly-named rung that #323 S1 asks for on top of that: a violation here
# fails under this gate's own name, rather than relying on whichever other
# gate (examples_lower_natively, decline_census, a parity run, ...) happens
# to touch the offending program first and report a bare "Subprocess
# aborted".
#
# Sweeps THREE of the four corpora #323 names, unconditionally (cheap --
# ~24s total for all of them combined, per tools/decline_census.sh's own
# measurement of the identical set):
#   examples/*.velo, apps-velo/*.velo, modules/*/*.velo -- ordinary
#     `task main(...)` programs, enumerated exactly as tools/count_native.sh
#     and tools/decline_census.sh do.
# bench/*.velo is swept too, but ONLY when a bench build exists
# (VELO_BUILD_BENCH=ON) -- it skips 77 otherwise, the same posture
# bench_lang_eval_runs/win_build take for an unbuilt prerequisite.
#
# tests/lang_cases/*.velo is DELIBERATELY NOT swept by this script: every
# `@case` in it already runs through the IDENTICAL in-process Debug guard
# via `test_lang_codegen` (confirmed: 1574/1574 green under this contract at
# #323's own landing), which is a MANDATORY, always-on ctest case -- so that
# corpus already has the simpler, cheaper (no `velo` subprocess per case)
# enforcement #323 S1 calls for, and sweeping it again here would just be
# tools/decline_census.sh's own ~7-8-minute-tests/lang_cases cost for no
# new coverage. If that ever stops being true (test_lang_codegen moves off
# codegen_emit's path, or a case stops going through it), THIS gate gains no
# visibility into the gap either -- the fix belongs in test_lang_codegen's
# own harness, not a second sweep here.
#
# A VIOLATION ABORTS THE EMITTER (SIGABRT, rc 134) -- distinct from an
# ORDINARY DECLINE (rc 1, a program this gate does not care about: nativeness
# is examples_lower_natively's/apps_velo_lower_natively's job, not this
# one's) and from a CAGE KILL (rc 137 memory / 124 clock, translated by
# velo_memcap_run_capped -- FATAL to the whole gate, the same "never let a
# runaway read as a decline" rule every sibling sweep enforces, because an
# OOM'd or hung emitter is not a verdict on this program at all).
#
# Usage: ast_verify_corpus.sh <velo-binary> <repo-root>
set -eu

velo=$1
root=$2
here=$(dirname "$0")

if [ ! -x "$velo" ]; then
    echo "ast_verify_corpus: '$velo' is not an executable file" >&2
    exit 2
fi
if [ ! -d "$root/tests/lang_cases" ]; then
    echo "ast_verify_corpus: '$root' does not look like the repo root (no" \
        "tests/lang_cases/)" >&2
    exit 2
fi

# The cage every emitter sweep in this tree uses -- see tools/count_native.
# sh's own header for the full argument (a runaway emitter must never read
# as anything but a runaway, and an accel-linked velo cannot live under the
# `ulimit` fallback).
. "$here/memcap.sh"
mem_kb=${VELO_PERF_MEM_KB:-2097152}
velo_memcap_require_kb "$mem_kb" VELO_PERF_MEM_KB
velo_memcap_guard_binary "$velo"

# Derived from the same knob tools/perf_smoke.sh uses, not spelled
# independently -- see tools/count_native.sh's identical comment.
file_ms=${VELO_PERF_FILE_MS:-5000}
file_timeout_s=$(( (file_ms * 2 + 999) / 1000 ))
# A SAFETY bound (stops a runaway), so it scales with host load; see
# tools/load_scale.sh. The cap bounds the scale, a real runaway still dies.
. "$here/load_scale.sh"
file_base_s=$file_timeout_s
file_timeout_s=$(velo_load_scale "$file_timeout_s")

tmpdir=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_ast_verify_corpus_XXXXXX") ||
    exit 2
trap 'rm -rf "$tmpdir"' EXIT
trap 'rm -rf "$tmpdir"; exit 130' INT
trap 'rm -rf "$tmpdir"; exit 143' TERM
rcdir="$tmpdir/rc"
mkdir -p "$rcdir"

total=0
violated=""

# run_one <label> <program-path> <emit-flag>
#
# One capped emit invocation (stderr captured, since a violation's own
# report -- the offending node(s), line:col, and which rule -- is on it).
#
# EVERY LOCAL IS `_ro_`-PREFIXED (POSIX sh has no `local`): a caller's own
# loop variable sharing a bare name like `label` with one assigned here
# would be silently clobbered on the FIRST call and keep growing across
# every later one (measured: a run with plain `label`/`prog` produced a
# single filename-length error chaining every program swept so far).
run_one() {
    _ro_label=$1
    _ro_prog=$2
    _ro_flag=$3
    _ro_log="$tmpdir/$(printf '%s' "$_ro_label" | tr '/' '_').log"
    _ro_rc=0
    _ro_clock=$file_timeout_s
    velo_memcap_run_capped "$rcdir/rc" "$mem_kb" "$_ro_clock" \
        "'$velo' '$_ro_flag' '$_ro_prog'" >"$_ro_log" 2>&1 || _ro_rc=$?
    if [ "$_ro_rc" -eq 124 ]; then
        # The clock alone, never the memory cap: once, re-scaled by the load
        # now (tools/load_scale.sh).
        _ro_clock=$(velo_load_retry_clock "$file_base_s" "$file_timeout_s")
        echo "RETRY $_ro_label: clock, load $(velo_load_retry_load)" >&2
        _ro_rc=0
        velo_memcap_run_capped "$rcdir/rc" "$mem_kb" "$_ro_clock" \
            "'$velo' '$_ro_flag' '$_ro_prog'" >"$_ro_log" 2>&1 || _ro_rc=$?
    fi
    total=$((total + 1))
    if [ "$_ro_rc" -eq 124 ] || [ "$_ro_rc" -eq 137 ]; then
        echo "ast_verify_corpus: EMITTER KILLED on $_ro_label (exit" \
            "$_ro_rc) —" \
            "$(velo_memcap_cause "$_ro_rc" "$_ro_clock" "$mem_kb")." \
            "A runaway, never a verdict on this program." >&2
        exit 1
    fi
    # SIGABRT (128+6): codegen_verify_resolved_or_abort's own abort() --
    # the contract violation this gate exists to catch. Anything else
    # (0 = native, 1 = an ordinary decline/compile error unrelated to this
    # contract) is none of this gate's business.
    if [ "$_ro_rc" -eq 134 ]; then
        violated="$violated $_ro_label"
        echo "ast_verify_corpus: CONTRACT VIOLATED on $_ro_label:" >&2
        grep -A 20 "INTERNAL ERROR" "$_ro_log" >&2 || cat "$_ro_log" >&2
    fi
}

# Ordinary programs: examples/, apps-velo/, modules/*/*.velo -- the SAME
# `^task main[[:space:]]*\(` filter and corpus tools/count_native.sh and
# tools/decline_census.sh use (see either's own comment for the corpus
# program a tighter regex once silently dropped).
for pair in "examples examples" "apps-velo apps-velo"; do
    subdir=${pair%% *}
    label=${pair#* }
    for f in "$root/$subdir"/*.velo; do
        [ -e "$f" ] || continue
        command grep -qE '^task main[[:space:]]*\(' "$f" || continue
        run_one "$label/$(basename "$f")" "$f" --emit-c
    done
done
for f in "$root"/modules/*/*.velo; do
    [ -e "$f" ] || continue
    command grep -qE '^task main[[:space:]]*\(' "$f" || continue
    modname=$(basename "$(dirname "$f")")
    run_one "modules/$modname/$(basename "$f")" "$f" --emit-c
done

# bench/*.velo, only when a bench build's own .velo fixtures exist --
# mirrors bench_lang_eval_runs'/win_build's "skip 77 on an unbuilt
# prerequisite, registered unconditionally so absence is visible" posture.
bench_found=0
for f in "$root"/bench/*.velo "$root"/bench/programs/*.velo; do
    [ -e "$f" ] || continue
    bench_found=1
    command grep -qE '^task main[[:space:]]*\(' "$f" || continue
    run_one "${f#"$root"/}" "$f" --emit-c
done

if [ "$total" -eq 0 ]; then
    if [ "$bench_found" -eq 0 ]; then
        echo "ast_verify_corpus: no bench/*.velo and no ordinary program" \
            "found under examples/, apps-velo/, modules/ -- nothing to" \
            "sweep" >&2
    fi
    echo "ast_verify_corpus: SKIP (no corpus program found)" >&2
    exit 77
fi

if [ -n "$violated" ]; then
    echo "ast_verify_corpus: resolved-AST contract violated on:" >&2
    for f in $violated; do
        echo "  $f" >&2
    done
    exit 1
fi

echo "ast_verify_corpus: $total program(s) swept, contract held"
exit 0
