#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/csv_oracle_selftest.sh -- teeth for tools/csv_oracle.sh and
# tools/csv_spectrum.sh (gitea #1348, C1b), with no network and a STUB
# velo. The oracle: a stub answering Python's lines holds; a changed row,
# rows where Python stopped at an error (but one more record with a python
# row in the known table), a DIFFERS line, a reading that differs fed and a
# failed run fail; a departure holds only with its row in the known table
# (and its input regex matching); a bad --seeds is a usage error. The
# census, over a local archive served through a file:// URL: an
# unreachable URL skips (77), but not with a verified archive cached; a
# body over the size cap fails; a checksum other than the pinned one
# fails; --update writes the table and the next run holds; a file that
# changes column fails naming it; a failed run fails; an archive without
# csvs/ and json/ fails.
# Exit: 0 held, 1 a row failed, 77 no memory cage or no python3 (or no
# curl, once the oracle's rows held).
set -u
here=$(cd "$(dirname "$0")" && pwd)
. "$here/memcap.sh"
velo_memcap_have_cage || exit 77
command -v python3 >/dev/null 2>&1 || exit 77
. "$here/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/csv_oracle_selftest_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM
fails=0
check() {
    if [ "$2" = "$3" ]; then
        printf 'ok   %s\n' "$1"
    else
        printf 'FAIL %s: got %s want %s\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}
if command -v sha256sum >/dev/null 2>&1; then
    sha_of() { sha256sum "$1" | awk '{print $1}'; }
else
    sha_of() { shasum -a 256 "$1" | awk '{print $1}'; }
fi

# --- the oracle ---------------------------------------------------------
# The stub answers the expectations with a position on each error, then
# applies the edit named in $tmp/edit (an awk program over its lines).
mkdir -p "$tmp/build/src"
stub=$tmp/build/src/velo
cat >"$stub" <<S
#!/bin/sh
[ -f "$tmp/run.fail" ] && exit 1
for a; do top=\$a; done
if [ -f "\$top/expect.txt" ]; then
    sed 's/^ERR /ERR 1:1 /' "\$top/expect.txt" | awk -f "$tmp/edit"
else
    cat "$tmp/rows.tsv"
fi
S
chmod +x "$stub"
printf '%s\n' '# SPDX-License-Identifier: GPL-2.0-only' >"$tmp/known.tsv"
oracle() {
    env VELO_CSV_ORACLE_KNOWN="$1" VELO_CSV_ORACLE_SHOW=2 \
        sh "$here/csv_oracle.sh" --vm-only --seeds 20 "$tmp/build" \
        >"$tmp/out" 2>"$tmp/err"
}

echo '{ print }' >"$tmp/edit"
oracle "$tmp/known.tsv"
check "the oracle holds when velo answers Python's lines" "$?" 0

# The first excel case Python reads to its end without an error: its last
# row becomes velo's error `boom`.
cat >"$tmp/edit" <<'A'
function flush() {
    if (n > 0 && !done && c ~ /^== r-excel-/ && l[n] ~ /^R/) {
        l[n] = "ERR 1:1 boom"; done = 1
    }
    if (c != "") print c
    for (i = 1; i <= n; i++) print l[i]
    n = 0
}
/^== / { flush(); c = $0; next }
{ l[++n] = $0 }
END { flush() }
A
oracle "$tmp/known.tsv"
check "velo stopping where Python reads on fails" "$?" 1
check "the failure names the case" "$(grep -c '^MISMATCH r-excel-' "$tmp/out")" 1
printf 'excel\tvelo\tboom\t\t1\ta test departure\n' >>"$tmp/known.tsv"
oracle "$tmp/known.tsv"
check "a departure with its known row holds" "$?" 0
check "the summary counts it" \
    "$(grep -c 'known excel, velo stops at "boom": 1' "$tmp/out")" 1
printf 'excel\tvelo\tboom\tNEVER-AT-THE-ERROR\t1\twrong regex\n' \
    >"$tmp/known2.tsv"
oracle "$tmp/known2.tsv"
check "a known row whose regex misses the input fails" "$?" 1
# `boom` is printed at 1:1; a regex that matches the input only past it.
printf 'excel\tvelo\tboom\t(?<=.)\t1\tnot at the error\n' >"$tmp/known4.tsv"
oracle "$tmp/known4.tsv"
check "a velo row's regex is matched at the error, not anywhere" "$?" 1
printf 'excel\tvelo\tboom\n' >"$tmp/known3.tsv"
oracle "$tmp/known3.tsv"
check "a known row without its six columns fails" "$?" 1

echo '/^R/ && !done { print $0 "x"; done = 1; next } { print }' \
    >"$tmp/edit"
oracle "$tmp/known.tsv"
check "a changed row fails" "$?" 1

# A case Python stopped at an error that velo reads to its end.
echo '/^ERR / && !done { done = 1; next } { print }' >"$tmp/edit"
oracle "$tmp/known.tsv"
check "rows where Python stopped at an error fail" "$?" 1

echo '{ print } /^== r-/ && !done { done = 1; print "FEED-DIFFERS 3" }' \
    >"$tmp/edit"
oracle "$tmp/known.tsv"
check "a reading that differs fed fails" "$?" 1

echo '{ print }' >"$tmp/edit"
: >"$tmp/run.fail"
oracle "$tmp/known.tsv"
check "a failed velo run fails" "$?" 1
rm -f "$tmp/run.fail"

sh "$here/csv_oracle.sh" --vm-only --seeds x "$tmp/build" >/dev/null 2>&1
check "a --seeds that is not a count is a usage error" "$?" 2

# A case Python stopped at an error that velo reads on: one more record is
# what a python-side known row admits, two more or a DIFFERS line are not.
# The first run records Python's message, so the row can name it.
pyside() {
    cat >"$tmp/edit" <<A
/^== r-excel-/ { inx = 1 }
/^== / && !/^== r-excel-/ { inx = 0 }
inx && /^ERR 1:1 / && !done {
    done = 1; print substr(\$0, 9) >"$tmp/msg"; print "R1:x"; $1; next
}
{ print }
A
}
pyside ''
oracle "$tmp/known.tsv"
check "one more record where Python stopped fails without a row" "$?" 1
printf 'excel\tpython\t%s\t.\t1\ta test departure\n' "$(cat "$tmp/msg")" \
    >>"$tmp/known.tsv"
oracle "$tmp/known.tsv"
check "one more record where Python stopped holds with its row" "$?" 0
pyside 'print "R1:y";'
oracle "$tmp/known.tsv"
check "two more records where Python stopped fail" "$?" 1
pyside 'print "TEXT-DIFFERS";'
oracle "$tmp/known.tsv"
check "a DIFFERS line in a known case fails" "$?" 1
echo '{ print }' >"$tmp/edit"

sh "$here/csv_oracle.sh" --vm-only --seeds 0 "$tmp/build" >/dev/null 2>&1
check "--seeds 0 is a usage error" "$?" 2

# --- the csv-spectrum census --------------------------------------------
if ! command -v curl >/dev/null 2>&1; then
    echo "csv_oracle_selftest: no curl: the census rows are skipped" >&2
    if [ "$fails" -ne 0 ]; then
        exit 1
    fi
    exit 77
fi
mkdir -p "$tmp/src/csv-spectrum-x/csvs" "$tmp/src/csv-spectrum-x/json" \
    "$tmp/bad/other"
: >"$tmp/src/csv-spectrum-x/csvs/a.csv"
: >"$tmp/bad/other/x.csv"
(cd "$tmp/src" && tar -czf "$tmp/suite.tar.gz" csv-spectrum-x)
(cd "$tmp/bad" && tar -czf "$tmp/bad.tar.gz" other)
good_sha=$(sha_of "$tmp/suite.tar.gz")
head -c 4096 /dev/zero >"$tmp/big.tar.gz"
printf 'a\tACCEPT\tmatch\tok\nb\tACCEPT\tnot-rows\t-\n' >"$tmp/rows.tsv"

export VELO_SCRATCH="$tmp/scratch" VELO_CSVSPEC_TABLE="$tmp/table.tsv"
run() {
    env VELO_CSVSPEC_URL="$1" VELO_CSVSPEC_SHA256="$2" \
        sh "$here/csv_spectrum.sh" --vm-only $3 "$tmp/build" \
        >"$tmp/out" 2>"$tmp/err"
}

run "file://$tmp/missing.tar.gz" "$good_sha" ""
check "an unreachable URL skips" "$?" 77

env VELO_CSVSPEC_FETCH_KB=1 VELO_CSVSPEC_URL="file://$tmp/big.tar.gz" \
    VELO_CSVSPEC_SHA256="$good_sha" \
    sh "$here/csv_spectrum.sh" --vm-only "$tmp/build" \
    >"$tmp/out" 2>"$tmp/err"
check "a body over the size cap fails" "$?" 1

run "file://$tmp/suite.tar.gz" 0000 ""
check "a checksum other than the pinned one fails" "$?" 1
check "the checksum failure names the pin" \
    "$(grep -c 'pinned 0000' "$tmp/err")" 1

run "file://$tmp/suite.tar.gz" "$good_sha" --update
check "--update writes the table" "$?" 0
check "the table holds the rows" "$(grep -c '^[ab]	' "$tmp/table.tsv")" 2
check "the table carries its SPDX line" \
    "$(grep -c '^# SPDX-License-Identifier: GPL-2.0-only$' "$tmp/table.tsv")" 1

run "file://$tmp/suite.tar.gz" "$good_sha" ""
check "the census holds" "$?" 0

# The same archive, unreachable: the cached copy verifies, no fetch.
run "file://$tmp/gone/suite.tar.gz" "$good_sha" ""
check "offline with a verified archive cached holds" "$?" 0

printf 'a\tACCEPT\tdiffer\tmiss\nb\tACCEPT\tnot-rows\t-\n' >"$tmp/rows.tsv"
run "file://$tmp/suite.tar.gz" "$good_sha" ""
check "a file that changes column fails" "$?" 1
check "the failure names the file" "$(grep -c '^+a	' "$tmp/err")" 1

: >"$tmp/run.fail"
run "file://$tmp/suite.tar.gz" "$good_sha" ""
check "a failed census run fails" "$?" 1
rm -f "$tmp/run.fail"

run "file://$tmp/bad.tar.gz" "$(sha_of "$tmp/bad.tar.gz")" ""
check "an archive without csvs/ and json/ fails" "$?" 1

if [ "$fails" -ne 0 ]; then
    echo "csv_oracle_selftest: $fails row(s) failed" >&2
    exit 1
fi
echo "csv_oracle_selftest: all rows held"
exit 0
