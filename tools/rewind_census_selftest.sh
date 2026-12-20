#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/rewind_census_selftest.sh -- teeth for tools/rewind_census.sh (gitea
# #1158). A fixture tree and a STUB velo that prints the canned
# `--why-not-rewind` lines kept beside each program (<prog>.rewind; none = the
# program does not check). Rows: the baseline just written holds; a loop that
# rewound and now refuses fails (LOST); a rule that grows fails; a rule that
# shrinks and a new eligible loop only hint; the table ranks by count; a stub
# that outlives the clock fails (a runaway is never a verdict); the
# classifier's four classes land in their own table columns; a loop nested
# in a rewinding loop is MINOR unless `while True:`; a malformed scope line
# fails by name.
# Exit: 0 held, 1 a row failed, 2 usage, 77 no systemd user scope.
set -u
here=$(cd "$(dirname "$0")" && pwd)
# The runaway row needs the base clock unscaled: pin the load and speed factors.
VELO_LOAD1=0
VELO_SPEED_MS=160
export VELO_LOAD1 VELO_SPEED_MS
. "$here/memcap.sh"
velo_memcap_have_scope || exit 77
. "$here/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/rewind_selftest_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM
census=$here/rewind_census.sh
fails=0
check() {
    if [ "$2" = "$3" ]; then
        printf 'ok   %s\n' "$1"
    else
        printf 'FAIL %s: got %s want %s\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}

r=$tmp/root
mkdir -p "$r/src/velo/lang/stdlib" "$r/examples"
: >"$r/src/velo/lang/stdlib/a.velo"
: >"$r/examples/b.velo"
: >"$r/examples/broken.velo"
cat >"$r/src/velo/lang/stdlib/a.velo.rewind" <<'V'
scope: f@3 for iteration: eligible
scope: f@9 for iteration: escape: outer-mutation at f@10: a store
scope: g@20 while iteration: escape: outer-mutation at g@21: a store
V
cat >"$r/examples/b.velo.rewind" <<'V'
scope: main@5 for iteration: eligible (mints nothing: no scope)
scope: main@8 for iteration: escape: fail at main@9: raised
V
stub=$tmp/velo
cat >"$stub" <<'S'
#!/bin/sh
for a in "$@"; do f=$a; done
# a standard module is named, not pathed (`stdlib:<module>.velo`)
case $f in
stdlib:*)
    m=${f#stdlib:}
    f=$VELO_SELFTEST_ROOT/src/velo/lang/stdlib/$(printf '%s' "${m%.velo}" | tr . /).velo ;;
esac
if [ -f "$f.sleep" ]; then sleep 30; fi
[ -f "$f.rewind" ] || exit 1
cat "$f.rewind"
S
chmod +x "$stub"

export VELO_SELFTEST_ROOT=$r
export VELO_REWIND_BASELINE=$tmp/base.txt VELO_REWIND_FILE_S=3
run() { sh "$census" "$stub" "$r" >"$tmp/out" 2>"$tmp/err"; }

run_w() { sh "$census" --write-baseline --table "$tmp/t.md" "$stub" "$r" >"$tmp/out" 2>"$tmp/err"; }
run_w
check "baseline written" "$?" 0
run
check "baseline holds" "$?" 0
check "baseline rows" "$(grep -c '^eligible ' "$tmp/base.txt")" 2
check "rule row" "$(grep -c '^rule outer-mutation 2$' "$tmp/base.txt")" 1
check "refused row" "$(grep -c '^refused 3$' "$tmp/base.txt")" 1
check "table ranks outer-mutation first" \
    "$(grep -c '^| 1 | `outer-mutation` | 2 |' "$tmp/t.md")" 1

# A rewinding loop now refuses: LOST.
printf 'scope: f@3 for iteration: escape: fail at f@4: raised\n' >"$r/src/velo/lang/stdlib/a.velo.rewind"
printf 'scope: f@9 for iteration: escape: outer-mutation at f@10: a store\nscope: g@20 while iteration: escape: outer-mutation at g@21: a store\n' >>"$r/src/velo/lang/stdlib/a.velo.rewind"
run
check "a loop that stopped rewinding fails" "$?" 1
grep -q 'LOST.*a.velo f for#1' "$tmp/err" || check "LOST names the loop" no yes

# A rule grows: a new refused loop.
cat >"$r/src/velo/lang/stdlib/a.velo.rewind" <<'V'
scope: f@3 for iteration: eligible
scope: f@9 for iteration: escape: outer-mutation at f@10: a store
scope: g@20 while iteration: escape: outer-mutation at g@21: a store
scope: g@30 while iteration: escape: outer-mutation at g@31: a store
V
run
check "more refused loops fail" "$?" 1
grep -q '4 loops refuse, baseline 3' "$tmp/err" || check "growth names the totals" no yes

# A shrink and a new eligible loop only hint.
cat >"$r/src/velo/lang/stdlib/a.velo.rewind" <<'V'
scope: f@3 for iteration: eligible
scope: f@9 for iteration: eligible
scope: g@20 while iteration: escape: outer-mutation at g@21: a store
V
run
check "a widening only hints" "$?" 0
grep -q 'hint: rule outer-mutation now refuses 1' "$tmp/err" || check "shrink hint" no yes
grep -q 'hint: new eligible' "$tmp/err" || check "new-eligible hint" no yes

# A file that stops checking loses its loops.
rm -f "$r/examples/b.velo.rewind"
run
check "a file that stops checking fails" "$?" 1

# A runaway is never a verdict.
cat >"$r/examples/b.velo.rewind" <<'V'
scope: main@5 for iteration: eligible (mints nothing: no scope)
V
: >"$r/examples/b.velo.sleep"
run
check "a runaway fails" "$?" 1
grep -q 'RUNAWAY on examples/b.velo' "$tmp/err" || check "runaway names the file" no yes

rm -f "$r/examples/b.velo.sleep"
# An improvement that moves a loop to ANOTHER rule passes (the first reason is
# counted, so a widened rule can raise the next one's count).
cat >"$r/src/velo/lang/stdlib/a.velo.rewind" <<'V'
scope: f@3 for iteration: eligible
scope: f@9 for iteration: eligible
scope: g@20 while iteration: escape: fail at g@21: raised
V
cat >"$r/examples/b.velo.rewind" <<'V'
scope: main@5 for iteration: eligible (mints nothing: no scope)
scope: main@8 for iteration: escape: fail at main@9: raised
V
run
check "a loop moving to another rule passes" "$?" 0
grep -q 'hint: rule fail refuses 2' "$tmp/err" || check "growth hint" no yes

# A rule the baseline lacks, with the total over, fails.
cat >"$r/examples/b.velo.rewind" <<'V'
scope: main@5 for iteration: eligible (mints nothing: no scope)
scope: main@8 for iteration: escape: brandnew at main@9: x
scope: main@12 for iteration: escape: brandnew at main@13: x
scope: main@15 for iteration: escape: brandnew at main@16: x
V
run
check "a new refusing rule fails" "$?" 1

# Shifted line numbers change nothing: no failure, no hint.
cat >"$r/src/velo/lang/stdlib/a.velo.rewind" <<'V'
scope: f@103 for iteration: eligible
scope: f@109 for iteration: escape: outer-mutation at f@110: a store
scope: g@120 while iteration: escape: outer-mutation at g@121: a store
V
cat >"$r/examples/b.velo.rewind" <<'V'
scope: main@55 for iteration: eligible
scope: main@58 for iteration: escape: fail at main@59: raised
V
run
check "moved loops hold" "$?" 0
check "moved loops print no hint" "$(grep -c hint "$tmp/err")" 0

# A file with only refused loops that stops checking fails; one that
# crashes (rc 139) fails by name.
printf 'scope: main@8 for iteration: escape: fail at main@9: raised\n' >"$r/examples/c.velo.rewind"
: >"$r/examples/c.velo"
run_w
rm -f "$r/examples/c.velo.rewind"
run
check "a refused-only file that stops checking fails" "$?" 1
grep -q 'c.velo no longer checks' "$tmp/err" || check "names the file" no yes
rm -f "$r/examples/c.velo"

# The classifier reads each loop's header: a small literal range is MINOR, a
# named collection DATA, `while True` MATTERS, a line that is no loop header
# SYNTH; a compound `while` bound is no small literal bound (MATTERS).
rm -f "$r/src/velo/lang/stdlib/a.velo.rewind"
cat >"$r/examples/b.velo" <<'V'
task main():
    xs = [1]
    for i in range(3):
    for j in range(5):
    for k in [1, 2]:
    for x in xs:
    for i in range(len(xs)):
    while True:
    y = 1
    while i < 10 and x:
V
# outer-mutation: MATTERS 1, DATA 2, MINOR 3, SYNTH 4 (lines 1, 2, 9 and one
# past the end are no loop header), so a swapped table column shows.
cat >"$r/examples/b.velo.rewind" <<'V'
scope: main@3 for iteration: escape: outer-mutation at main@3: a store
scope: main@4 for iteration: escape: outer-mutation at main@4: a store
scope: main@5 for iteration: escape: outer-mutation at main@5: a store
scope: main@6 for iteration: escape: outer-mutation at main@6: a store
scope: main@7 for iteration: escape: outer-mutation at main@7: a store
scope: main@8 while iteration: escape: outer-mutation at main@8: a store
scope: main@1 while iteration: escape: outer-mutation at main@1: a store
scope: main@2 while iteration: escape: outer-mutation at main@2: a store
scope: main@9 while iteration: escape: outer-mutation at main@9: a store
scope: main@99 while iteration: escape: outer-mutation at main@99: a store
scope: main@10 coop iteration: escape: fail at main@10: raised
V
sh "$census" --write-baseline --rows "$tmp/rows.tsv" --table "$tmp/t.md" \
    "$stub" "$r" >"$tmp/out" 2>"$tmp/err"
check "the classifier fixture census runs" "$?" 0
cls_of() { awk -F'\t' -v k="$1" '$3 == k { print $6 }' "$tmp/rows.tsv"; }
check "range(3) is MINOR" "$(cls_of 'for#1')" MINOR
check "a literal list is MINOR" "$(cls_of 'for#3')" MINOR
check "a named collection is DATA" "$(cls_of 'for#4')" DATA
check "range(len(xs)) is DATA" "$(cls_of 'for#5')" DATA
check "while True MATTERS" "$(cls_of 'while#1')" MATTERS
check "no loop header is SYNTH" "$(cls_of 'while#4')" SYNTH
check "a compound while bound MATTERS" "$(cls_of 'coop#1')" MATTERS
check "table cells MATTERS/DATA/MINOR/SYNTH" \
    "$(grep -c '^| 1 | `outer-mutation` | 10 | 1 | 2 | 3 | 4 |' "$tmp/t.md")" 1

# A loop inside a rewinding loop of the same declaration is MINOR, judged by
# indentation; a refused encloser, a sibling after a dedent and an inner
# `while True:` leave the header's class.
# An eligible SYNTH scope on the task line (a tail-call loop) and an
# instance scope enclose nothing; a blank line and a column-0 comment inside
# a body do not end it.
cat >"$r/examples/d.velo" <<'V'
task main():
    while True:

# a comment
        while x:
            y = 1
    while True:
        while x:
    for q in xs:
        while True:
            for i in xs:
V
cat >"$r/examples/d.velo.rewind" <<'V'
scope: main@2 while iteration: eligible
scope: main@5 while iteration: escape: outer-binding at main@5: a value
scope: main@7 while iteration: escape: outer-binding at main@7: a value
scope: main@8 while iteration: escape: outer-binding at main@8: a value
scope: main@9 for iteration: eligible
scope: main@10 while iteration: escape: outer-binding at main@10: a value
scope: main@11 for iteration: escape: outer-binding at main@11: a value
scope: main@1 while iteration: eligible
scope: main@7 gen instance: eligible
V
sh "$census" --write-baseline --rows "$tmp/rows.tsv" --table "$tmp/t.md" \
    "$stub" "$r" >"$tmp/out" 2>"$tmp/err"
check "the nesting fixture census runs" "$?" 0
nest_of() {
    awk -F'\t' -v k="$1" '$1 == "examples/d.velo" && $3 == k { print $6 }' \
        "$tmp/rows.tsv"
}
check "a loop in a rewinding loop is MINOR" "$(nest_of 'while#2')" MINOR
check "a top-level while True MATTERS" "$(nest_of 'while#1')" MATTERS
check "a loop in a refused loop MATTERS" "$(nest_of 'while#4')" MATTERS
check "an inner while True MATTERS" "$(nest_of 'while#5')" MATTERS
check "a rewinding grandparent is enough" "$(nest_of 'for#2')" MINOR
check "a rewinding for keeps its class" "$(nest_of 'for#1')" DATA
rm -f "$r/examples/d.velo" "$r/examples/d.velo.rewind"

# A scope line the classifier cannot turn into a row fails by name: the lost
# refused row would otherwise read as an improvement and pass.
printf 'scope:main@3 for iteration: eligible\n' >"$r/examples/b.velo.rewind"
run
check "a malformed scope line fails" "$?" 1
grep -q 'b.velo: 1 scope lines but 0 rows' "$tmp/err" ||
    check "names the malformed file" no yes

[ "$fails" -eq 0 ] || exit 1
echo "rewind_census_selftest: held"
