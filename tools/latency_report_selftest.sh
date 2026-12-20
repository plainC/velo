#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/latency_report.sh (gitea #389), ctest case
# `latency_report_tooling`. Checks EXIT STATUS and SHAPE of the report, plus
# the two teeth the issue asks for, read as REPORTED values (never a gate on
# a timing in the product, only a relative check here):
#   1. the hook is OFF by default (no VELO_SCHEDSTATS line without the env)
#   2. a program touching a socket is skipped with a reason
#   3. the TSV has the documented header and one row per program per backend
#   4. TEETH: tests/latency/busy_loop.velo (no yield point) reports a longer
#      VM slice max than tests/latency/busy_coop.velo (same work, `coop`), over
#      10x it, and at least one over-budget slice.
# Usage: latency_report_selftest.sh [<build-dir>]   (default <repo>/build)
# Skips 77 when the build or a compiler is missing.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=${1:-$root/build}
velo=$build/src/velo
if [ ! -x "$velo" ] || ! command -v cc >/dev/null 2>&1 ||
    ! ls "$build"/src/libvelo_*.a >/dev/null 2>&1; then
    echo "latency_report_selftest: no built velo / archives / cc —" \
        "skipping visibly" >&2
    exit 77
fi

# shellcheck disable=SC1091
. "$root/tools/memcap.sh"
velo_memcap_have_gnu_time || {
    echo "latency_report_selftest: no GNU time — skipping visibly" >&2
    exit 77
}

# On the scratch root (disk), never /tmp: tmpfs is RAM (CLAUDE.md).
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_latselftest_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
fail=0
check() {
    if [ "$2" != ok ]; then
        echo "latency_report_selftest: FAIL: $1" >&2
        fail=1
    fi
}

# 1. off by default
"$velo" --quiet "$root/tests/latency/busy_coop.velo" </dev/null \
    >/dev/null 2>"$tmp/off.err" || true
if grep -q '^VELO_SCHEDSTATS' "$tmp/off.err"; then
    check "hook printed without VELO_SCHEDSTATS" bad
fi
VELO_SCHEDSTATS=1 "$velo" --quiet "$root/tests/latency/busy_coop.velo" \
    </dev/null >/dev/null 2>"$tmp/on.err" || true
grep -q '^VELO_SCHEDSTATS sched=[0-9]* kind=slice ' "$tmp/on.err" ||
    check "no slice line with VELO_SCHEDSTATS=1" bad

# 2. a skip fixture
cat >"$tmp/net.velo" <<'EOT'
"""skip fixture"""
import net
task main():
    """x"""
    socket
EOT

# gitea #517: a main that RETURNS 141 is ok, never `killed141`.
cat >"$tmp/ret141.velo" <<'EOT'
"""Returns a status that looks like a signal death."""
task main() -> int:
    """x"""
    return 141
EOT

# gitea #679: a main that RETURNS 137 (what a cage kill is re-spelled to) is
# ok too, never killed-memory; the kill is read from the cage's evidence.
cat >"$tmp/ret137.velo" <<'EOT'
"""Returns the status a memory cage kill is re-spelled to."""
task main() -> int:
    """x"""
    return 137
EOT

# Only under the scope cage: the ulimit fallback has no cgroup evidence and
# keeps the 137 -> memory guess (velo_memcap_outcome).
progs_137=
if velo_memcap_have_scope; then
    progs_137="$tmp/ret137.velo"
    nprogs=5
else
    echo "latency_report_selftest: no scope cage -- ret137 row skipped" >&2
    nprogs=4
fi

out="$tmp/out"
sh "$root/tools/latency_report.sh" --build-dir "$build" --out "$out" --trial \
    --programs "$root/tests/latency/busy_loop.velo \
$root/tests/latency/busy_coop.velo $root/tests/latency/spawn_pair.velo $tmp/net.velo $tmp/ret141.velo $progs_137" 2>"$tmp/run.err" ||
    check "latency_report.sh exited nonzero" bad
tsv=$(ls "$out"/latency-*.tsv 2>/dev/null | head -1)
md=$(ls "$out"/latency-*.md 2>/dev/null | head -1)
[ -n "$tsv" ] && [ -n "$md" ] || { check "no report files written" bad; exit 1; }

grep -q 'net.velo.*network' "$md" || check "socket program not skipped" bad
grep -q '^# TRIAL RUN' "$md" || check "--trial not stamped" bad

# 3. shape
hdr=$(head -1 "$tsv")
case "$hdr" in
program*backend*status*slice_max_ns*overruns*wait_p99_ns*) ;;
*) check "tsv header: $hdr" bad ;;
esac
[ "$(tail -n +2 "$tsv" | wc -l)" -eq $((nprogs * 2)) ] ||
    check "expected $((nprogs * 2)) rows ($nprogs programs x 2 backends)" bad
if [ -n "$progs_137" ]; then
    [ "$(awk -F'\t' '$1 ~ /ret137/ && $3 == "ok"' "$tsv" | wc -l)" -eq 2 ] ||
        check "a main returning 137 must be ok on both backends (gitea #679)" bad
fi
[ "$(awk -F'\t' '$1 ~ /ret141/ && $3 == "ok"' "$tsv" | wc -l)" -eq 2 ] ||
    check "a main returning 141 must be ok on both backends" bad

# gitea #531 (2): the `crashed` branch, with a program that REALLY dies by a
# signal. A fake build dir whose `velo` delegates everything to the real one
# except a RUN of a program (`--quiet`, no --emit-c), which dies of SIGSEGV;
# the archives are the real ones, symlinked. Tiny: nothing here allocates.
abs_build=$(cd "$build" && pwd)
mkdir -p "$tmp/fakebuild/src"
for a in "$abs_build"/src/libvelo_*.a; do
    ln -s "$a" "$tmp/fakebuild/src/$(basename "$a")"
done
cat >"$tmp/fakebuild/src/velo" <<EOS
#!/bin/sh
case " \$* " in
*" --emit-c "* | *" --link-libs "* | *" --include-flags "* | *" --version "*)
    exec "$abs_build/src/velo" "\$@" ;;
*" --quiet "*)
    ulimit -c 0
    kill -SEGV \$\$ ;;
esac
exec "$abs_build/src/velo" "\$@"
EOS
chmod +x "$tmp/fakebuild/src/velo"
out3="$tmp/out3"
sh "$root/tools/latency_report.sh" --build-dir "$tmp/fakebuild" --out "$out3" \
    --trial --programs "$tmp/ret141.velo" >"$tmp/run3.log" 2>&1 || :
tsv3=$(ls "$out3"/latency-*.tsv 2>/dev/null | head -1)
if [ -n "$tsv3" ] &&
    [ "$(awk -F'\t' '$2 == "vm" && $3 == "crashed11"' "$tsv3" | wc -l)" -eq 1 ] &&
    [ "$(awk -F'\t' '$2 == "native" && $3 == "ok"' "$tsv3" | wc -l)" -eq 1 ]; then
    :
else
    check "a VM run that really dies of SIGSEGV must be crashed11 (native ok)" bad
fi

# 4. teeth (VM rows; columns: 7 = slice_max_ns, 8 = overruns)
field() { awk -F'\t' -v p="$1" -v b="$2" -v c="$3" \
    '$1 ~ p && $2 == b { print $c }' "$tsv"; }
busy_max=$(field busy_loop vm 7)
coop_max=$(field busy_coop vm 7)
busy_ov=$(field busy_loop vm 8)
coop_ov=$(field busy_coop vm 8)
echo "latency_report_selftest: vm slice max busy=$busy_max coop=$coop_max" \
    "overruns busy=$busy_ov coop=$coop_ov"
case "$busy_max$coop_max" in *-* | '') check "vm rows have no histogram" bad ;; esac
if [ "$fail" -eq 0 ]; then
    [ "$busy_max" -gt "$coop_max" ] ||
        check "busy loop did not report a longer slice than its coop twin" bad
    # The coop twin's slices are a few ms of work, so a wall-clock overrun of
    # one is the OS descheduling it on a loaded box: the claim is relative,
    # the busy loop overruns and its longest slice dwarfs the coop twin's.
    [ "$busy_ov" -ge 1 ] && [ "$busy_max" -gt $((coop_max * 10)) ] ||
        check "busy must overrun, with a slice max over 10x the coop twin's" bad
fi

# 5. the ready-wait half and the native half are reported too
# (a program's unregistered main has no registry slot, so ready-wait samples
# come from spawned tasks: tests/latency/spawn_pair.velo)
pair_w=$(field spawn_pair vm 9)
pair_wn=$(field spawn_pair native 9)
nat_n=$(field busy_coop native 4)
case "$pair_w$pair_wn$nat_n" in *-* | '') check "wait/native histogram missing" bad ;; esac
if [ "$fail" -eq 0 ]; then
    [ "$pair_w" -gt 100 ] && [ "$pair_wn" -gt 100 ] ||
        check "ready-wait samples: vm $pair_w, native $pair_wn" bad
    [ "$nat_n" -gt 100 ] || check "native slice count $nat_n" bad
fi

# 6. the DELTA (gitea #390 pass 2): a baseline whose busy_loop VM slice max is
# planted at 1 ns must show up as "1 -> <current>" in the Delta table (a
# reported value, never a verdict).
mkdir -p "$tmp/base"
awk -F'\t' 'BEGIN { OFS = "\t" }
    NR > 1 && $1 ~ /busy_loop/ && $2 == "vm" { $7 = 1 }
    { print }' "$tsv" >"$tmp/base/latency-19990101T000000Z.tsv"
out2="$tmp/out2"
sh "$root/tools/latency_report.sh" --build-dir "$build" --out "$out2" --trial \
    --baseline "$tmp/base" --programs "$root/tests/latency/busy_loop.velo" \
    2>"$tmp/run2.err" || check "latency_report.sh --baseline exited nonzero" bad
md2=$(ls "$out2"/latency-*.md 2>/dev/null | head -1)
grep -q '^## Delta vs base' "$md2" 2>/dev/null ||
    check "no Delta section with --baseline" bad
grep 'busy_loop.velo / vm' "$md2" 2>/dev/null | grep -q '| 1 -> [0-9]* (+' ||
    check "planted baseline change not reported in the Delta column" bad

[ "$fail" -eq 0 ] && echo "latency_report_selftest: ok"
exit "$fail"
