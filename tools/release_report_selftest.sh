#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/release_report.sh and tools/report_preamble.sh (gitea
# #390 pass 1), ctest case `release_report_tooling`. Gates EXIT STATUS and
# SHAPE only, never a measured value:
#   1. a busy box (fabricated /proc/loadavg) is REFUSED, exit 3, nothing written
#   2. --trial without --out, and --trial under docs/reports, are refused (2)
#   3. a --trial run (memory + latency over two tiny programs) exits 0 and
#      writes report.md: TRIAL RUN title, LOADED stamp on the fabricated busy
#      box, every shared-preamble row non-blank, a summary row per reporter
#      with status ok, a section per reporter, the reporters' own files linked
#   4. --only / --skip select reporters (an idle box needs no --trial)
#   5. a reporter that fails to run (bench on a build without bench/) makes
#      the driver exit 1 and the report names the FAILED section
#   6. the preamble is shared: no reporter script re-reads /proc/cpuinfo
#   7. (pass 2) report_embed_md: heading demotion is code-fence aware, the
#      shared preamble rows are dropped and a reporter's OWN rows re-emitted
#   8. (pass 2) the compiler and static sections through the driver, over a
#      miniature corpus: counters, rewind verdicts and the Opaque census (a
#      baseline-REGRESSED census is a recorded exit status, never a failure)
#   9. (pass 2) --baseline: a planted baseline change is REPORTED as a delta
#      value in the compiler and static sections (never judged), and the
#      summary names the baseline
#  10. (gitea #525) the compiler section's per-pass front-end table (the
#      VELO_CHECK_STATS hook) and its budget: a planted tiny baseline total is
#      a FLAG line in the report, never a failure
# Usage: release_report_selftest.sh [<build-dir>]   (default <repo>/build)
# Skips 77 without a built velo + libs, GNU time, a compiler or the cgroup
# cage (the memory section's prerequisites).
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=$(CDPATH= cd -- "${1:-$root/build}" 2>/dev/null && pwd) || build=${1:-$root/build}
velo=$build/src/velo
script=$root/tools/release_report.sh

skip() {
    echo "release_report_selftest: SKIP -- $1" >&2
    exit 77
}
[ -x "$velo" ] || skip "no velo binary at $velo"
command -v "${CC:-cc}" >/dev/null 2>&1 || skip "no C compiler"
[ -n "$(find "$build" -name 'libvelo_*.a' 2>/dev/null | head -1)" ] ||
    skip "no static libvelo_*.a under $build"
. "$root/tools/memcap.sh"
velo_memcap_have_gnu_time || skip "no GNU time (/usr/bin/time or gtime)"
velo_memcap_guard_binary "$velo"
velo_memcap_have_cage || skip "no cgroup scope cage (no user session bus) or footprint cage"

# The scratch root (disk), never /tmp: tmpfs is RAM (CLAUDE.md).
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_release_selftest_XXXXXX")
trap 'rm -rf "$tmp"' EXIT

fails=0
check() {
    if [ "$2" -eq 0 ]; then
        echo "ok - $1"
    else
        echo "FAIL - $1"
        fails=$((fails + 1))
    fi
}

cat >"$tmp/a.velo" <<'EOP'
"""Tiny program A."""

task main():
    """Print a sum."""
    mut total: int = 0
    mut i: int = 0
    while i < 100:
        total = total + i
        i = i + 1
    print(total)
EOP
cat >"$tmp/b.velo" <<'EOP'
"""Tiny program B."""

task main():
    """Print a string."""
    print("hello")
EOP
printf '9.00 9.00 9.00 1/100 1\n' >"$tmp/busy_loadavg"
printf '0.01 0.01 0.01 1/100 1\n' >"$tmp/idle_loadavg"
progs="$tmp/a.velo $tmp/b.velo"

# 1. busy box refused without --trial
rc=0
VELO_REPORT_LOADAVG_FILE=$tmp/busy_loadavg sh "$script" --build-dir "$build" \
    --out "$tmp/out-refused" --only memory --programs "$progs" \
    >/dev/null 2>"$tmp/refused.err" || rc=$?
r=1
{ [ "$rc" -eq 3 ] && [ ! -e "$tmp/out-refused/report.md" ] &&
    grep -q REFUSING "$tmp/refused.err"; } && r=0
check "a busy box is refused (exit 3), nothing written" $r

# 2. trial needs a scratch --out
rc=0
sh "$script" --build-dir "$build" --trial --only memory \
    >/dev/null 2>&1 || rc=$?
check "--trial without --out is refused (exit 2)" $([ "$rc" -eq 2 ] && echo 0 || echo 1)
rc=0
sh "$script" --build-dir "$build" --trial --only memory \
    --out "$root/docs/reports/selftest-never" --programs "$progs" \
    >/dev/null 2>&1 || rc=$?
r=1
{ [ "$rc" -eq 2 ] && [ ! -e "$root/docs/reports/selftest-never" ]; } && r=0
[ "$r" -eq 0 ] || rm -rf "$root/docs/reports/selftest-never"
check "--trial under docs/reports is refused (exit 2)" $r

# 3. a trial run on a (fabricated) busy box
out=$tmp/out
rc=0
VELO_REPORT_LOADAVG_FILE=$tmp/busy_loadavg sh "$script" --build-dir "$build" \
    --out "$out" --trial --only memory --only latency --programs "$progs" \
    >/dev/null 2>"$tmp/run.err" || rc=$?
report=$out/report.md
check "trial run exits 0 and writes report.md" $([ "$rc" -eq 0 ] && [ -f "$report" ] && echo 0 || echo 1)
check "title says TRIAL RUN and LOADED" \
    $(grep -q '^# .*TRIAL RUN.*LOADED' "$report" 2>/dev/null && echo 0 || echo 1)
# A second run over one --out, with a report that stamped itself in place.
out2=$tmp/out2
cp -R "$out" "$out2"
mkdir -p "$out2/bench"
printf '%s\n' '<!-- SPDX-License-Identifier: CC-BY-4.0 -->' '# b' \
    >"$out2/bench/report.md"
VELO_REPORT_LOADAVG_FILE=$tmp/busy_loadavg sh "$script" --build-dir "$build" \
    --out "$out2" --trial --only latency --programs "$progs" \
    >/dev/null 2>>"$tmp/run.err" || true
check "every report carries the docs license line exactly once" \
    $(find "$out2" -name '*.md' | while read -r m; do
        head -1 "$m" | grep -q '^<!-- SPDX-License-Identifier: CC-BY-4.0 -->$' &&
            [ "$(grep -c '^<!-- SPDX-License-Identifier: ' "$m")" -eq 1 ] ||
            echo "$m"
    done | grep -q . && echo 1 || echo 0)
bad=0
for f in "Timestamp (UTC)" "Velo version" "CPU" "Cache" "Memory" "OS" \
    "Compiler" "libc" "Git hash" "Build type" "Load average"; do
    grep -q "^| $f[^|]*| [^ ]" "$report" 2>/dev/null || bad=1
done
check "shared preamble rows present and non-blank" $bad
bad=0
for n in memory latency; do
    grep -q "^| $n | ok |" "$report" 2>/dev/null || bad=1
    grep -q "^## $n\$" "$report" 2>/dev/null || bad=1
done
check "a summary row (ok) and a section per reporter" $bad
bad=0
for f in $(sed -n 's/^Full output: \[`\([^`]*\)`.*/\1/p' "$report" 2>/dev/null); do
    [ -s "$out/$f" ] || bad=1
done
[ -n "$(ls "$out"/memory-*.md "$out"/latency-*.md 2>/dev/null)" ] || bad=1
check "the reporters' own files exist and are linked" $bad

# 4. --only / --skip
r=1
{ ! grep -q '^## declines$' "$report" 2>/dev/null &&
    ! grep -q '^## bench$' "$report" 2>/dev/null; } && r=0
check "--only leaves the other reporters out" $r
out2=$tmp/out-skip
VELO_REPORT_LOADAVG_FILE=$tmp/idle_loadavg sh "$script" --build-dir "$build" \
    --out "$out2" --skip memory --skip bench --skip declines \
    --programs "$progs" >/dev/null 2>&1 || true
r=1
{ grep -q '^## latency$' "$out2/report.md" 2>/dev/null &&
    ! grep -q '^## memory$' "$out2/report.md" 2>/dev/null; } && r=0
check "--skip drops a reporter; an idle box needs no --trial" $r

# 5. a reporter that cannot run fails the driver, loudly, report still written
fake=$tmp/fakebuild
mkdir -p "$fake/src"
ln -s "$velo" "$fake/src/velo"
rc=0
VELO_REPORT_LOADAVG_FILE=$tmp/idle_loadavg sh "$script" --build-dir "$fake" \
    --out "$tmp/out-fail" --only bench >/dev/null 2>&1 || rc=$?
r=1
{ [ "$rc" -eq 1 ] && grep -q 'FAILED' "$tmp/out-fail/report.md" 2>/dev/null; } && r=0
check "a reporter that fails to run -> exit 1, FAILED in the report" $r

# 6. the preamble is shared, not re-read
r=0
if grep -l '/proc/cpuinfo' "$root"/tools/bench_report.sh \
    "$root"/tools/memory_report.sh "$root"/tools/latency_report.sh \
    "$root"/tools/release_report.sh "$root"/tools/compiler_report.sh \
    "$root"/tools/static_report.sh >/dev/null 2>&1; then
    r=1
fi
check "no reporter re-reads the preamble (tools/report_preamble.sh)" $r

# 7. report_embed_md: fence-aware demotion + reporter-specific rows
. "$root/tools/report_preamble.sh"
cat >"$tmp/emb.md" <<'EOM'
# Velo 9 thing report

| Field | Value |
|---|---|
| CPU | shared row |
| Slice budget | 50 ms |

## Real heading

```
# data, not a heading
## also data
```

~~~
# tilde fence data
~~~

```
<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Somebody -->
inner body
```

### Sub heading
EOM
printf 'CPU\nMemory\n' >"$tmp/emb-fields"
report_embed_md "$tmp/emb.md" "$tmp/emb-fields" >"$tmp/emb.out"
r=0
grep -q '^#### Real heading$' "$tmp/emb.out" || r=1
grep -q '^##### Sub heading$' "$tmp/emb.out" || r=1
grep -q '^# data, not a heading$' "$tmp/emb.out" || r=1
grep -q '^## also data$' "$tmp/emb.out" || r=1
grep -q '^# tilde fence data$' "$tmp/emb.out" || r=1
grep -q '^| Slice budget | 50 ms |$' "$tmp/emb.out" || r=1
grep -q 'shared row' "$tmp/emb.out" && r=1
grep -q 'thing report' "$tmp/emb.out" && r=1
grep -q '^inner body$' "$tmp/emb.out" || r=1
grep -q 'SPDX-License-Identifier\|^<!-- Copyright' "$tmp/emb.out" && r=1
check "embed: fence-aware demotion, shared rows and SPDX lines dropped, own rows kept" $r

# 8/9. compiler + static through the driver over a miniature corpus
mini=$tmp/mini
mkdir -p "$mini/src/velo/lang/passes" "$mini/src/velo/lang/stdlib" \
    "$mini/include/velo/lang" "$mini/examples" "$mini/apps-velo" \
    "$mini/tests/lang_cases" "$mini/docs/reports"
printf 'a\nb\n' >"$mini/src/velo/lang/passes/p.velo"
cat >"$mini/include/velo/lang/m.h" <<'EOM'
/* VELO_LANG_CELL_TAG_READ( in a comment is not a site */
#define VELO_LANG_CELL_TAG_READ(v) read(v)
int f(void) { return VELO_LANG_CELL_TAG_READ(a) + VELO_LANG_CELL_TAG_READ(b); }
EOM
cp "$tmp/a.velo" "$mini/examples/a.velo"
cat >"$mini/examples/m.velo" <<'EOM'
"""Match fixture."""

task main():
    """Match a sequence pattern (not curated by ast.PatKind, gitea #372)."""
    x: int = 3
    match [x]:
        case [1]:
            print("one")
        case _:
            print("other")
EOM
printf 'MATCH 0\n' >"$mini/docs/reports/ast-opaque-baseline.txt"
# Baseline release: planted values (compiler c_bytes of a.velo = 1; static
# tag-read sites = 1; the real mini corpus has 2).
base=$tmp/basedir
mkdir -p "$base"
printf 'program\tstatus\tcheck_ms\temit_ms\tc_lines\tc_bytes\tcc_ms\tbin_bytes\n%s\tok\t1\t1\t1\t1\t1\t1\n' \
    "$tmp/a.velo" >"$base/compiler-19990101T000000Z.tsv"
printf 'metric\tvalue\nvm.tag_read_sites\t1\n' >"$base/static-19990101T000000Z.tsv"
printf 'program\tphase\tn\tus\n%s\ttotal\t1\t0.1\n' \
    "$tmp/a.velo" >"$base/frontend-19990101T000000Z.tsv"
out3=$tmp/out-cs
rc=0
VELO_REPORT_LOADAVG_FILE=$tmp/idle_loadavg sh "$script" --build-dir "$build" \
    --out "$out3" --only compiler --only static --programs "$tmp/a.velo" \
    --static-corpus "$mini" --baseline "$base" >/dev/null 2>"$tmp/cs.err" || rc=$?
rep3=$out3/report.md
check "driver with compiler+static exits 0 (a regressed census is data)" \
    $([ "$rc" -eq 0 ] && [ -f "$rep3" ] && echo 0 || echo 1)
bad=0
for n in compiler static; do
    grep -q "^| $n | ok | tsv vs basedir |" "$rep3" 2>/dev/null || bad=1
    grep -q "^## $n\$" "$rep3" 2>/dev/null || bad=1
done
check "compiler/static summary rows name the baseline" $bad
ctsv=$(ls "$out3"/compiler-*.tsv 2>/dev/null | head -1)
r=1
{ [ -n "$ctsv" ] && awk -F'\t' -v p="$tmp/a.velo" \
    'NR > 1 && $1 == p && $2 == "ok" && $4 + 0 >= 0 && $6 + 0 > 100 && $8 + 0 > 1000 { f = 1 } END { exit !f }' "$ctsv"; } && r=0
check "compiler tsv has a real row: status ok, C bytes, binary bytes" $r
stsv=$(ls "$out3"/static-*.tsv 2>/dev/null | head -1)
r=0
[ -n "$stsv" ] || r=1
grep -q "^vm.tag_read_sites	2\$" "$stsv" 2>/dev/null || r=1
grep -q "^velo.passes	1\$" "$stsv" 2>/dev/null || r=1
grep -q "^velo.pass_lines	2\$" "$stsv" 2>/dev/null || r=1
grep -q "^opaque.MATCH	[1-9]" "$stsv" 2>/dev/null || r=1
awk -F'\t' '$1 ~ /^rewind\./ && $1 !~ /programs/ { n += $2 } END { exit !(n > 0) }' "$stsv" 2>/dev/null || r=1
check "static counters: tag reads, passes, rewind verdicts, Opaque census" $r
r=0
grep -q 'REGRESSED\|exit 1' "$out3"/static-*.md 2>/dev/null || r=1
check "a census regressed against its baseline is recorded, not fatal" $r
r=0
grep -q '^#### Delta vs basedir$' "$rep3" 2>/dev/null || r=1
grep -q '^##### Delta vs basedir$' "$rep3" 2>/dev/null && r=1
grep "$tmp/a.velo" "$rep3" | grep -q '| 1 -> [0-9]* (+' || r=1
grep '^| vm.tag_read_sites | 1 -> 2 (+100.0%) |$' "$rep3" >/dev/null || r=1
check "a planted baseline change is REPORTED in the Delta columns" $r
r=0
grep -q 'Front-end time per pass$' "$rep3" 2>/dev/null || r=1
grep -q '^| lex | 1 | ' "$rep3" 2>/dev/null || r=1
grep -q '^| bodies | 1 | ' "$rep3" 2>/dev/null || r=1
grep -q '^| total | 1 | ' "$rep3" 2>/dev/null || r=1
grep -q '^\*\*FLAG: front-end total (us) grew' "$rep3" 2>/dev/null || r=1
check "per-pass front-end table + a planted budget overrun is FLAGGED" $r

# report_delta text mode: a planted change in free-form bench output
# (padded columns: the value gains a digit, so the padding shrinks; a leading
# unchanged number -- the "2 pairs" count -- must not fake a 0% row)
printf 'bench\n  loop :  %7.1f us/op   100 K/s\n  2 pairs/op : %7.1f ns/op\n' 9.0 11.0 >"$tmp/d-base.txt"
printf 'bench\n  loop :  %7.1f us/op   100 K/s\n  2 pairs/op : %7.1f ns/op\n' 125.0 22.0 >"$tmp/d-cur.txt"
r=1
sh "$root/tools/report_delta.sh" text "$tmp/d-base.txt" "$tmp/d-cur.txt" >"$tmp/d.out"
{ grep -q '| 9.0 | 125.0 | +1288.9% |' "$tmp/d.out" &&
    grep -q '| 11.0 | 22.0 | +100.0% |' "$tmp/d.out" &&
    ! grep -q '| 2 | 2 |' "$tmp/d.out"; } && r=0
check "report_delta text mode reports planted changes (digit-width, leading count)" $r
# a baseline whose schema lacks a column: no table, nonzero, never a hang
printf 'program\tzzz\nx\t1\n' >"$tmp/bad.tsv"
r=1
if ! sh "$root/tools/report_delta.sh" tsv "$tmp/bad.tsv" "$ctsv" program emit_ms \
    >"$tmp/bad.out" 2>/dev/null && ! grep -q '^| Key' "$tmp/bad.out"; then r=0; fi
check "report_delta tsv: a schema mismatch prints no table and exits nonzero" $r

[ "$fails" -eq 0 ] || exit 1
echo "release_report_selftest: all checks passed"
