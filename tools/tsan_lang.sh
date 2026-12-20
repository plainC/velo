#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE TSAN LANG SHARD (nightly only): the test_lang_* unit binaries of the
# SanitizeThread build (build-tsan/, compiled by tools/tsan_build.sh), each
# run by itself, failing on ANY ThreadSanitizer report or a nonzero exit.
# tools/tsan_cores.sh covers the placed-children path and the ptrie; no other
# rung runs the language's own tests under TSan, so a race in the checker,
# the VM or the emitter's harness would pass every gate.
#
# `tsan_lang.sh <repo-root> K/N [build-tsan-dir]` runs part K (1-based) of N:
# every N-th name of the sorted test_lang_* list, starting at K, so the parts
# partition it exactly (the ladder registers `tsan_lang_<K>of<N>`,
# tests/system/system_sanitizers.cmake). The list comes from `ctest -N` on the same build.
#
# CAGE: each test runs under tools/memcap.sh's cgroup scope (VELO_TSAN_LANG_MEM_KB
# RSS, TSan's shadow is address space), else UNCAGED with the clock only:
# `ulimit -v` is illegal for an instrumented binary (CLAUDE.md memory caps).
# A test still running 60 s before its clock has every thread backtraced by gdb
# into the rows file (tools/tsan_bt.sh, shared with tsan_cores.sh).
# VELO_TSAN_ROW_SECS / VELO_TSAN_BT_SECS / VELO_TSAN_GDB / VELO_TSAN_LANG_NAMES
# (an ERE replacing '^test_lang_') exist for the self-test.
#
# Exit: 0 ok; 1 a report / nonzero test / wrong config; 77 no SanitizeThread
# build (bootstrap: cmake -B build-tsan -DCMAKE_BUILD_TYPE=SanitizeThread, then
# tools/tsan_build.sh) or nothing built; 2 usage.
set -eu

[ $# -ge 2 ] || {
    echo "usage: tsan_lang.sh <repo-root> K/N [build-tsan-dir]" >&2
    exit 2
}
root=$(cd "$1" && pwd) || exit 2
shard=$2
tsan=${3:-${VELO_TSAN_BUILD:-$root/build-tsan}}
case $shard in
[1-9]/[1-9]) ;;
*)
    echo "tsan_lang: want K/N (1 <= K <= N <= 9), got '$shard'" >&2
    exit 2
    ;;
esac
k=${shard%/*}
n=${shard#*/}
[ "$k" -le "$n" ] || {
    echo "tsan_lang: K > N in '$shard'" >&2
    exit 2
}

if [ ! -f "$tsan/CMakeCache.txt" ] || [ ! -f "$tsan/CTestTestfile.cmake" ]; then
    echo "tsan_lang: no SanitizeThread build at $tsan -- skipping visibly" \
        "(bootstrap: cmake -B build-tsan -DCMAKE_BUILD_TYPE=SanitizeThread)"
    exit 77
fi
if ! grep -q '^CMAKE_BUILD_TYPE:STRING=SanitizeThread$' "$tsan/CMakeCache.txt"; then
    echo "tsan_lang: $tsan is not a SanitizeThread configure -- a Debug" \
        "build here would sanitize nothing and pass" >&2
    exit 1
fi

select=${VELO_TSAN_LANG_NAMES:-^test_lang_}
# DATED EXCLUSIONS, each with its reason (never add a name without one; a new
# failure here is a regression to fix, not a line to add). None today.
# A `<name>_smoke` case re-runs part of a binary this sweep runs whole.
exclude='_smoke$'
[ -z "${VELO_TSAN_LANG_NAMES:-}" ] || exclude='^$'
names=$(ctest --test-dir "$tsan" -N -R "$select" -E "$exclude" |
    sed -n 's/^ *Test *#[0-9]*: //p' | LC_ALL=C sort |
    awk -v k="$k" -v n="$n" '(NR - 1) % n == k - 1')
if [ -z "$names" ]; then
    echo "tsan_lang: shard $shard is empty (nothing built under $tsan?)" \
        "-- skipping visibly"
    exit 77
fi
if printf '%s\n' "$names" | grep -q '[^A-Za-z0-9_]'; then
    echo "tsan_lang: a test name is not [A-Za-z0-9_]+" >&2
    exit 2
fi

# shellcheck source=tools/memcap.sh
. "$root/tools/memcap.sh"
mem_kb=${VELO_TSAN_LANG_MEM_KB:-8388608}
velo_memcap_require_kb "$mem_kb" VELO_TSAN_LANG_MEM_KB
velo_memcap_guard_binary "$tsan/src/velo" "$tsan/CMakeCache.txt"
caged=yes
velo_memcap_have_scope || caged=no
[ "$caged" = yes ] || echo "tsan_lang: NOTE: no session scope -- running" \
    "UNCAGED (clock only); an instrumented binary cannot live under ulimit -v"

# shellcheck disable=SC1091
. "$(dirname -- "$0")/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_tsan_lang_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
# tools/tsan.supp: libcrypto's own libc calls only (its header says why).
export TSAN_OPTIONS="${TSAN_OPTIONS:-halt_on_error=0 report_signal_unsafe=0} suppressions=$root/tools/tsan.supp"

rows=$VELO_SCRATCH/tsan_lang.$(printf '%s' "$root" | cksum | cut -d' ' -f1).$k.rows
{ echo "tsan_lang $shard rows of $root, $(date)"; } 2>/dev/null >"$rows" ||
    rows=/dev/null
row_note() {
    { echo "$*"; } 2>/dev/null >>"$rows" || :
}

# The clock per test (1800 s): the slowest binary, test_lang_exit_plan, runs
# as four corpus shards (tests/unit/CMakeLists.txt) so each fits; see
# docs/dev/verify-ladder.md.
row_secs=${VELO_TSAN_ROW_SECS:-1800}
bt_lead=${VELO_TSAN_BT_SECS:-60}
gdb=${VELO_TSAN_GDB:-gdb}
case $row_secs:$bt_lead in
0* | *:0?* | *[!0-9:]* | :* | *:)
    echo "tsan_lang: VELO_TSAN_ROW_SECS/VELO_TSAN_BT_SECS must be" \
        "whole seconds" >&2
    exit 2
    ;;
esac
rown=0
gate_pid=$$
. "$root/tools/tsan_bt.sh"

fail=0
total=$(printf '%s\n' "$names" | wc -l)
echo "tsan_lang: shard $shard: $total tests, ${row_secs}s each, cap ${mem_kb} KB"
for t in $names; do
    rc=0
    t0=$(date +%s)
    row_note "start $t"
    rown=$((rown + 1))
    rowf=$tmp/row$rown
    if [ "$bt_lead" -gt 0 ] && [ "$bt_lead" -lt "$row_secs" ]; then
        bt_watch "$t" "$rowf" &
    fi
    # The test binary itself is the row's process (its own pid recorded, so
    # the watcher's gdb may attach), not a ctest around it: the command,
    # working directory and environment come from ctest's own JSON.
    if ! ctest --test-dir "$tsan" --show-only=json-v1 -R "^$t\$" |
        python3 -I -c '
import json, shlex, sys
t = json.load(sys.stdin)["tests"][0]
p = {x["name"]: x["value"] for x in t["properties"]}
# Properties that change ctest'"'"'s verdict and are not modelled here: refuse,
# so a later registration cannot make this shard disagree with ctest.
for bad in ("SKIP_RETURN_CODE", "WILL_FAIL", "PASS_REGULAR_EXPRESSION",
            "FAIL_REGULAR_EXPRESSION", "SKIP_REGULAR_EXPRESSION"):
    if bad in p:
        sys.stderr.write("tsan_lang: %s sets %s, which this script does not model\n" % (t["name"], bad))
        sys.exit(1)
out = []
if "WORKING_DIRECTORY" in p:
    out.append("cd " + shlex.quote(p["WORKING_DIRECTORY"]) + " || exit 2")
env = " ".join(shlex.quote(e) for e in p.get("ENVIRONMENT", []))
for m in p.get("ENVIRONMENT_MODIFICATION", []):
    var, _, rest = m.partition("=")
    op, _, val = rest.partition(":")
    q = shlex.quote(val)
    if op == "set":
        out.append("export %s=%s" % (var, q))
    elif op in ("unset", "reset"):
        out.append("unset %s" % var)
    elif op == "string_append":
        out.append("export %s=\"${%s:-}\"%s" % (var, var, q))
    elif op == "string_prepend":
        out.append("export %s=%s\"${%s:-}\"" % (var, q, var))
    elif op in ("path_list_append", "cmake_list_append"):
        sep = ":" if op.startswith("path") else ";"
        out.append("export %s=\"${%s:+$%s%s}\"%s" % (var, var, var, sep, q))
    elif op in ("path_list_prepend", "cmake_list_prepend"):
        sep = ":" if op.startswith("path") else ";"
        out.append("export %s=%s\"${%s:+%s$%s}\"" % (var, q, var, sep, var))
    else:
        sys.stderr.write("tsan_lang: %s: unknown ENVIRONMENT_MODIFICATION op %s\n" % (t["name"], op))
        sys.exit(1)
out.append("exec env " + env + " " + " ".join(shlex.quote(c) for c in t["command"]))
print("\n".join(out))' >"$tmp/row$rown.sh"; then
        echo "tsan_lang: FAIL: $t: no usable command in ctest's JSON" >&2
        fail=1
        continue
    fi
    if [ "$caged" = yes ]; then
        velo_memcap_run_capped "$tmp/rc" "$mem_kb" "$row_secs" \
            "exec sh '$pidexec' '$rowf.pid' $gate_pid sh '$tmp/row$rown.sh' >'$tmp/out' 2>'$tmp/err'" ||
            rc=$?
    else
        timeout "$row_secs" sh "$pidexec" "$rowf.pid" "$gate_pid" \
            sh "$tmp/row$rown.sh" >"$tmp/out" 2>"$tmp/err" || rc=$?
    fi
    : >"$rowf.done"
    secs=$(($(date +%s) - t0))
    reports=$(cat "$tmp/out" "$tmp/err" |
        grep -c 'WARNING: ThreadSanitizer' || true)
    if [ "$reports" != 0 ]; then
        echo "tsan_lang: FAIL: $t: $reports ThreadSanitizer report(s)" >&2
        cat "$tmp/out" "$tmp/err" | grep -A 12 'WARNING: ThreadSanitizer' |
            head -60 | sed 's/^/  | /' >&2
        verdict=FAIL-report
    elif [ "$rc" != 0 ]; then
        echo "tsan_lang: FAIL: $t: exit $rc (${secs}s of ${row_secs}s;" \
            "124 = the clock, 137 = the memory cap)" >&2
        cat "$tmp/out" "$tmp/err" | tail -n 15 | sed 's/^/  | /' >&2
        verdict=FAIL-exit
    else
        echo "tsan_lang: ok: $t (${secs}s)"
        verdict=ok
    fi
    [ "$verdict" = ok ] || fail=1
    row_note "${secs}s rc=$rc reports=$reports $verdict $t"
done
[ "$fail" = 0 ] || {
    echo "tsan_lang: FAILED (rows: $rows)" >&2
    exit 1
}
echo "tsan_lang: all ok"
