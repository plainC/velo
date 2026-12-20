#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/xml_conformance_selftest.sh -- teeth for tools/xml_conformance.sh
# (gitea #297, X5), with no network: a local archive served through a
# file:// URL and a STUB velo printing the rows kept in a file. Rows: an
# unreachable URL skips (77), but not with a verified archive cached; a
# body over the size cap fails; a checksum other than the pinned one fails;
# --update writes the table and the next run holds; a case that changes
# column fails naming it; a census run that fails is a failure, never a
# verdict; an archive without xmlconf/ fails.
# Exit: 0 held, 1 a row failed, 77 no memory cage or no curl.
set -u
here=$(cd "$(dirname "$0")" && pwd)
. "$here/memcap.sh"
velo_memcap_have_cage || exit 77
command -v curl >/dev/null 2>&1 || exit 77
. "$here/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/xmlconf_selftest_XXXXXX") || exit 2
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

mkdir -p "$tmp/src/xmlconf" "$tmp/bad/other" "$tmp/build/src"
: >"$tmp/src/xmlconf/xmlconf.xml"
: >"$tmp/bad/other/x.xml"
(cd "$tmp/src" && tar -czf "$tmp/suite.tar.gz" xmlconf)
(cd "$tmp/bad" && tar -czf "$tmp/bad.tar.gz" other)
good_sha=$(sha_of "$tmp/suite.tar.gz")
head -c 4096 /dev/zero >"$tmp/big.tar.gz"

stub=$tmp/build/src/velo
cat >"$stub" <<S
#!/bin/sh
[ -f "$tmp/rows.fail" ] && exit 1
cat "$tmp/rows.tsv"
S
chmod +x "$stub"
printf 'a-001\tnot-wf\tREFUSE\t-\tok\nb-002\tvalid\tACCEPT\t-\tok\n' \
    >"$tmp/rows.tsv"

export VELO_SCRATCH="$tmp/scratch" VELO_XMLCONF_TABLE="$tmp/table.tsv"
run() {
    env VELO_XMLCONF_URL="$1" VELO_XMLCONF_SHA256="$2" \
        sh "$here/xml_conformance.sh" --vm-only $3 "$tmp/build" \
        >"$tmp/out" 2>"$tmp/err"
}

run "file://$tmp/missing.tar.gz" "$good_sha" ""
check "an unreachable URL skips" "$?" 77

env VELO_XMLCONF_FETCH_KB=1 VELO_XMLCONF_URL="file://$tmp/big.tar.gz" \
    VELO_XMLCONF_SHA256="$good_sha" \
    sh "$here/xml_conformance.sh" --vm-only "$tmp/build" \
    >"$tmp/out" 2>"$tmp/err"
check "a body over the size cap fails" "$?" 1

run "file://$tmp/suite.tar.gz" 0000 ""
check "a checksum other than the pinned one fails" "$?" 1
check "the checksum failure names the pin" \
    "$(grep -c 'pinned 0000' "$tmp/err")" 1

run "file://$tmp/suite.tar.gz" "$good_sha" --update
check "--update writes the table" "$?" 0
check "the table holds the rows" "$(grep -c '^[ab]-00' "$tmp/table.tsv")" 2
check "the table carries its SPDX line" \
    "$(grep -c '^# SPDX-License-Identifier: GPL-2.0-only$' "$tmp/table.tsv")" 1

run "file://$tmp/suite.tar.gz" "$good_sha" ""
check "the census holds" "$?" 0

# The same archive name, unreachable: the cached copy verifies, no fetch.
run "file://$tmp/gone/suite.tar.gz" "$good_sha" ""
check "offline with a verified archive cached holds" "$?" 0

printf 'a-001\tnot-wf\tACCEPT\t-\tmiss\nb-002\tvalid\tACCEPT\t-\tok\n' \
    >"$tmp/rows.tsv"
run "file://$tmp/suite.tar.gz" "$good_sha" ""
check "a case that changes column fails" "$?" 1
check "the failure names the case" "$(grep -c '^+a-001	' "$tmp/err")" 1

: >"$tmp/rows.fail"
run "file://$tmp/suite.tar.gz" "$good_sha" ""
check "a failed census run fails" "$?" 1
rm -f "$tmp/rows.fail"

run "file://$tmp/bad.tar.gz" "$(sha_of "$tmp/bad.tar.gz")" ""
check "an archive without xmlconf/ fails" "$?" 1

if [ "$fails" -ne 0 ]; then
    echo "xml_conformance_selftest: $fails row(s) failed" >&2
    exit 1
fi
echo "xml_conformance_selftest: all rows held"
exit 0
