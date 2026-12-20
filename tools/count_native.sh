#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Every examples/*.velo must emit native C — the invariant whose ad-hoc form
# caught the over-declines of backlog #33 ("run it after ANY gate change; a
# refusal that is correct in the abstract can still refuse real code").
# Registered as the ctest case `examples_lower_natively`, so the pre-commit
# hook enforces it on every commit. It COMPLEMENTS the codegen-parity suite
# (run_tests.py, which compiles and runs each wired example): this check
# needs only the velo binary + sh, and it globs ALL of examples/, so it
# catches an example nobody wired into the parity list, and the DECLINE
# failure mode (vs the parity suite's miscompile/divergence class).
#
# Usage: count_native.sh <velo-binary> <examples-dir>
set -eu

velo=$1
dir=$2

# THE EMITS ARE MEMORY-CAPPED, through the one shared cage in tools/memcap.sh.
# This gate sweeps the SAME corpus tools/perf_smoke.sh does, and it usually
# runs FIRST, so leaving it uncapped means the runaway-emitter class
# (measured 2026-08-14: 3.1 GB in 2.2 s, 13.3 GB before the kernel took the
# session) takes the box here before the capped sweep can report it. A
# runaway also reads as a DECLINE to the arm below, which is this gate's own
# "safe" class — the same conflation tools/parity.sh keeps a separate exit
# code for.
#
# THE CAGE IS THE CGROUP'S WHERE ONE IS AVAILABLE (velo_memcap_run_capped),
# and `ulimit -v` only where it is not. That distinction became load-bearing
# rather than stylistic with -DVELO_TENSOR_ACCEL=ON: an OpenBLAS-linked velo
# reserves > 4 GiB of ADDRESS SPACE before `main` and dies under RLIMIT_AS, so
# under the old cage this gate reported all 154 examples DECLINED — the
# measurement and the reasoning are in tools/memcap.sh.
. "$(dirname "$0")/memcap.sh"
mem_kb=${VELO_PERF_MEM_KB:-2097152}
velo_memcap_require_kb "$mem_kb" VELO_PERF_MEM_KB
# ...and the cage must be LEGAL for this binary: an accel-linked velo cannot
# live under the `ulimit` fallback, and every program would read as DECLINED.
# The one copy of that refusal is in tools/memcap.sh.
velo_memcap_guard_binary "$velo"
# The cage's status file. Its own directory, because the scope arm writes
# three files beside it and this gate has no sandbox of its own.
rcdir=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_count_native_XXXXXX") ||
    exit 2
trap 'rm -rf "$rcdir"' EXIT
trap 'rm -rf "$rcdir"; exit 130' INT
trap 'rm -rf "$rcdir"; exit 143' TERM
# The per-file clock is DERIVED from the same knob tools/perf_smoke.sh uses,
# not spelled independently: two hardcoded numbers for the same corpus drift,
# and this gate must never be the tighter of the two (it would then report an
# emitter regression the timing gate owns). It only stops a runaway, so it has
# real headroom: x6 the ceiling, floored at VELO_EMIT_FLOOR_S (default 30 s),
# then load-scaled (at most 240 s, under the ctest TIMEOUT): a loaded
# ladder's slow emit of a large app is not a runaway. count_native.py keeps
# its own Windows clock.
file_ms=${VELO_PERF_FILE_MS:-5000}
file_timeout_s=$(( (file_ms * 6 + 999) / 1000 ))
floor_s=${VELO_EMIT_FLOOR_S:-30}
[ "$file_timeout_s" -ge "$floor_s" ] || file_timeout_s=$floor_s
# A SAFETY bound (stops a runaway), so it scales with host load; see
# tools/load_scale.sh. The cap bounds the scale, a real runaway still dies.
. "$(dirname "$0")/load_scale.sh"
file_timeout_s=$(velo_load_scale "$file_timeout_s")

total=0
native=0
declined=""
for f in "$dir"/*.velo; do
    # A main-less .velo is a MODULE, not a program: --emit-c refuses it by
    # design ("needs a `main` task"), and its nativeness is enforced through
    # every app that imports it (the merged program must lower whole).
    #
    # `main[[:space:]]*(`, because `task main () -> int:` is legal velo and the
    # tight spelling silently classified it as a MODULE — dropping a real
    # program out of this gate (and out of the parity gate, which had the same
    # regex) with everything still green. A skip that looks like a pass is the
    # failure mode these scripts exist to prevent.
    if ! grep -qE "^task main[[:space:]]*\(" "$f"; then
        continue
    fi
    total=$((total + 1))
    # The paths go into a shell string in single quotes. Nothing in this
    # repo can contain a `'`, and a corpus filename that did would break the
    # command loudly rather than quietly — the same splice the sibling
    # gates use.
    rc=0
    velo_memcap_run_capped "$rcdir/rc" "$mem_kb" "$file_timeout_s" \
        "'$velo' --emit-c '$f'" \
        >/dev/null 2>&1 || rc=$?
    # A CAGE KILL IS NOT A DECLINE, and this gate's own header says why the
    # conflation matters: a runaway emitter reads as "declined" to the arm
    # below, which is the class this gate reports rather than the class it
    # must scream about. velo_memcap_run_capped translates a cage kill to
    # 137 (memory) or 124 (the clock), so the two are now separable here.
    if [ "$rc" -ge 128 ] || [ "$rc" -eq 124 ]; then
        echo "count_native: EMITTER KILLED on $f (exit $rc) —" \
            "$(velo_memcap_cause "$rc" "$file_timeout_s" "$mem_kb"). A" \
            "runaway, never a" \
            "decline." >&2
        exit 1
    fi
    if [ "$rc" -eq 0 ]; then
        native=$((native + 1))
    else
        declined="$declined $f"
    fi
done

echo "native: $native / $total"
if [ -n "$declined" ]; then
    echo "DECLINED (every example must lower natively):" >&2
    for f in $declined; do
        echo "  $f" >&2
    done
    exit 1
fi
exit 0
