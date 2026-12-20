#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/cores_sweep.sh (gitea #336 pass 2), ctest case
# `cores_sweep_tooling`. Exit status and SHAPE only -- never a timing:
#   1. stub `velo`: the report has one section per program and one row per
#      core count, the speedup column and the web req/s + p99 + timed columns
#      parse
#   2. a stub that fails at --cores 2 fails the script (exit 1) and names it
#   3. a web run reporting failed requests fails the script
#   4. usage errors exit 2, a missing velo exits 77
#   5. the REAL velo at --scale small runs all three programs (skips this
#      case without a build)
#   6. TEETH: a copy of the script with a wrong expected checksum makes the
#      real compute program fail the run (the checksum check is live)
#   (5 also wants the native column on both compute rows — gitea #447 S1n —
#      or its visible skip reason)
# Usage: cores_sweep_selftest.sh [<build-dir>]   (default <repo>/build)
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=${1:-$root/build}
real=$build/src/velo
sweep=$root/tools/cores_sweep.sh

tmp=$(mktemp -d) || exit 2
trap 'rm -rf "$tmp"' EXIT
fail=0
check() {
    if [ "$2" != ok ]; then
        echo "cores_sweep_selftest: FAIL: $1" >&2
        fail=1
    fi
}

# --- stubs --------------------------------------------------------------
cat >"$tmp/stub" <<'EOT'
#!/bin/sh
# Stand-in for velo: succeeds, prints an httpbench-shaped report and an
# `eligible` verdict for --why-parallel (STUB_WHY replaces the verdict).
case "$*" in
*--why-parallel*)
    echo "comprehension: main@13: ${STUB_WHY:-eligible}: stub" ;;
*httpbench*)
    echo "req/s     1000"; echo "p99       250 us"
    echo "failed    ${STUB_FAILED:-0}" ;;
esac
exit 0
EOT
cat >"$tmp/stub_fail2" <<'EOT'
#!/bin/sh
case "$*" in *"--cores 2"*) echo "boom" >&2; exit 1 ;; esac
exit 0
EOT
chmod +x "$tmp/stub" "$tmp/stub_fail2"

# 1. shape
sh "$sweep" --velo "$tmp/stub" --scale small --cores "1 2 4" >"$tmp/o1" 2>"$tmp/e1" ||
    check "stub sweep exited nonzero" bad
[ "$(grep -c '^== ' "$tmp/o1")" = 4 ] || check "want 4 program sections" bad
[ "$(grep -c '^  cores ' "$tmp/o1")" = 12 ] || check "want 4 programs x 3 cores rows" bad
grep -q '^== automatic parallel comprehension' "$tmp/o1" || check "no autopar section" bad
grep -q 'cores 4 .*speedup' "$tmp/o1" || check "no speedup column" bad
grep -q 'req/s  p99 ' "$tmp/o1" || check "no web req/s + p99 columns" bad
grep -q 'req/s  p99 .*   timed .* req/s' "$tmp/o1" || check "no web timed column" bad
grep -q 'NOTE: flat' "$tmp/o1" || check "flat note missing" bad
grep -q '^cpu affinity: off$' "$tmp/o1" || check "placement not reported as off" bad
sh "$sweep" --velo "$tmp/stub" --scale small --cores 1 --cpu-affinity compact pfor \
    >"$tmp/o1a" 2>"$tmp/e1a" || check "--cpu-affinity sweep exited nonzero" bad
grep -q '^cpu affinity: compact$' "$tmp/o1a" || check "placement not reported" bad
rc=0
sh "$sweep" --velo "$tmp/stub" --scale small --cores 1 --cpu-affinity 0-1 pfor \
    >"$tmp/o1b" 2>"$tmp/e1b" || check "a CPU-list sweep exited nonzero" bad
grep -q '^cpu affinity: 0-1$' "$tmp/o1b" || check "list placement not reported" bad
sh "$sweep" --velo "$tmp/stub" --cpu-affinity sideways >/dev/null 2>&1 || rc=$?
[ "$rc" = 2 ] || check "an unknown --cpu-affinity must exit 2" bad

# 2. a failing run fails the script
if sh "$sweep" --velo "$tmp/stub_fail2" --scale small --cores "1 2" pfor \
    >"$tmp/o2" 2>"$tmp/e2"; then
    check "failing stub passed" bad
fi
grep -q 'FAIL: pfor at --cores 2' "$tmp/e2" || check "failure not named" bad

# 2b. a comprehension the checker keeps sequential is refused, never timed
if STUB_WHY="sequential: loud touches io" sh "$sweep" --velo "$tmp/stub" \
    --scale small --cores "1" autopar >"$tmp/o2b" 2>"$tmp/e2b"; then
    check "a sequential autopar comprehension passed" bad
fi
grep -q 'FAIL: autopar: the comprehension is not eligible' "$tmp/e2b" ||
    check "the ineligible autopar not named" bad
if grep -q '^  cores ' "$tmp/o2b"; then
    check "an ineligible autopar was timed" bad
fi

# 3. failed requests fail the web row
if STUB_FAILED=3 sh "$sweep" --velo "$tmp/stub" --scale small --cores "1" web \
    >"$tmp/o3" 2>"$tmp/e3"; then
    check "web with failed requests passed" bad
fi

# 3b. the timed column's own failure arms: a stub that fails only the
# --duration run (failed requests, then a nonzero exit) fails the script
cat >"$tmp/stub_dur" <<'EOT'
#!/bin/sh
case "$*" in
*--duration*)
    [ "${STUB_DUR:-}" = exit ] && exit 1
    echo "req/s     1000"; echo "p99       250 us"; echo "failed    2" ;;
*httpbench*)
    echo "req/s     1000"; echo "p99       250 us"; echo "failed    0" ;;
esac
exit 0
EOT
chmod +x "$tmp/stub_dur"
for mode in failed exit; do
    if STUB_DUR=$mode sh "$sweep" --velo "$tmp/stub_dur" --scale small \
        --cores "1" web >"$tmp/o3b" 2>"$tmp/e3b"; then
        check "timed run ($mode) passed" bad
    fi
    grep -q 'web (timed)' "$tmp/e3b" || check "timed failure ($mode) not named" bad
done

# 4. usage / missing binary
rc=0
sh "$sweep" --bogus >/dev/null 2>&1 || rc=$?
[ "$rc" = 2 ] || check "unknown argument exit $rc, want 2" bad
rc=0
sh "$sweep" --velo "$tmp/nope" >/dev/null 2>&1 || rc=$?
[ "$rc" = 77 ] || check "missing velo exit $rc, want 77" bad

# 5 + 6. the real binary
if [ -x "$real" ]; then
    sh "$sweep" --velo "$real" --scale small --cores "1 2" >"$tmp/o5" 2>"$tmp/e5" ||
        check "real small sweep exited nonzero: $(head -3 "$tmp/e5")" bad
    [ "$(grep -c '^  cores ' "$tmp/o5")" = 8 ] || check "real sweep: want 8 rows" bad
    # The NATIVE column (gitea #447 S1n) on both compute rows of each N — and
    # since S2 on the web row too (httpbench itself emitted): the program
    # emitted, compiled against the build's libs and run with VELO_CORES —
    # or a visible reason it was skipped, never silence.
    [ "$(grep -c '^  cores .* native .*speedup' "$tmp/o5")" = 8 ] ||
        grep -q 'native column skipped' "$tmp/o5" ||
        check "real sweep: no native column and no skip reason" bad
    sed 's/pf_slots=100; pf_steps=100; pf_want=724580/pf_slots=100; pf_steps=100; pf_want=1/' \
        "$sweep" >"$tmp/wrong.sh"
    grep -q 'pf_want=1$' "$tmp/wrong.sh" || check "teeth sed did not apply" bad
    if sh "$tmp/wrong.sh" --velo "$real" --scale small --cores "1" pfor \
        >/dev/null 2>&1; then
        check "wrong checksum was NOT detected (checksum check is dead)" bad
    fi
    if sh "$tmp/wrong.sh" --velo "$real" --scale small --cores "1" autopar \
        >/dev/null 2>&1; then
        check "wrong autopar checksum was NOT detected" bad
    fi
else
    echo "cores_sweep_selftest: no real velo at $real -- real-binary cases" \
        "skipped" >&2
fi

[ "$fail" = 0 ] || exit 1
echo "cores_sweep_selftest: ok"
