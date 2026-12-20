#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/toml_conformance_selftest.sh -- teeth for tools/toml_conformance.sh
# (gitea #1597, T3), with no network: a local archive served through a
# file:// URL and a STUB velo printing the rows kept in a file. Rows: an
# unreachable URL skips (77), but not with a verified archive cached; a
# body over the size cap fails; a checksum other than the pinned one fails;
# --update writes the table and the next run holds; a document that changes
# column fails naming it; a census run that fails is a failure, never a
# verdict; an archive without the suite's file lists fails.
# Exit: 0 held, 1 a row failed, 77 no memory cage or no curl.
set -u
here=$(cd "$(dirname "$0")" && pwd)
. "$here/memcap.sh"
velo_memcap_have_cage || exit 77
command -v curl >/dev/null 2>&1 || exit 77
. "$here/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/tomlconf_selftest_XXXXXX") || exit 2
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

mkdir -p "$tmp/src/toml-test-x/tests" "$tmp/bad/toml-test-x/tests" "$tmp/build/src"
: >"$tmp/src/toml-test-x/tests/files-toml-1.0.0"
: >"$tmp/src/toml-test-x/tests/files-toml-1.1.0"
: >"$tmp/bad/toml-test-x/tests/files-toml-1.0.0"
(cd "$tmp/src" && tar -czf "$tmp/suite.tar.gz" toml-test-x)
(cd "$tmp/bad" && tar -czf "$tmp/bad.tar.gz" toml-test-x)
good_sha=$(sha_of "$tmp/suite.tar.gz")
head -c 4096 /dev/zero >"$tmp/big.tar.gz"

stub=$tmp/build/src/velo
cat >"$stub" <<S
#!/bin/sh
[ -f "$tmp/rows.fail" ] && exit 1
cat "$tmp/rows.tsv"
S
chmod +x "$stub"
printf 'invalid/a.toml\t1.0+1.1\tREFUSE\t-\tok\nvalid/b.toml\t1.1\tACCEPT\tmatch\tok\n' \
    >"$tmp/rows.tsv"

export VELO_SCRATCH="$tmp/scratch" VELO_TOMLCONF_TABLE="$tmp/table.tsv"
run() {
    env VELO_TOMLCONF_URL="$1" VELO_TOMLCONF_SHA256="$2" \
        sh "$here/toml_conformance.sh" --vm-only $3 "$tmp/build" \
        >"$tmp/out" 2>"$tmp/err"
}

run "file://$tmp/missing.tar.gz" "$good_sha" ""
check "an unreachable URL skips" "$?" 77

env VELO_TOMLCONF_FETCH_KB=1 VELO_TOMLCONF_URL="file://$tmp/big.tar.gz" \
    VELO_TOMLCONF_SHA256="$good_sha" \
    sh "$here/toml_conformance.sh" --vm-only "$tmp/build" \
    >"$tmp/out" 2>"$tmp/err"
check "a body over the size cap fails" "$?" 1

run "file://$tmp/suite.tar.gz" 0000 ""
check "a checksum other than the pinned one fails" "$?" 1
check "the checksum failure names the pin" \
    "$(grep -c 'pinned 0000' "$tmp/err")" 1

run "file://$tmp/suite.tar.gz" "$good_sha" --update
check "--update writes the table" "$?" 0
check "the table holds the rows" "$(grep -c '^[a-z]*/[ab].toml' "$tmp/table.tsv")" 2
check "the table carries its SPDX line" \
    "$(grep -c '^# SPDX-License-Identifier: GPL-2.0-only$' "$tmp/table.tsv")" 1

run "file://$tmp/suite.tar.gz" "$good_sha" ""
check "the census holds" "$?" 0

# The same archive name, unreachable: the cached copy verifies, no fetch.
run "file://$tmp/gone/suite.tar.gz" "$good_sha" ""
check "offline with a verified archive cached holds" "$?" 0

printf 'invalid/a.toml\t1.0+1.1\tACCEPT\t-\tmiss\nvalid/b.toml\t1.1\tACCEPT\tmatch\tok\n' \
    >"$tmp/rows.tsv"
run "file://$tmp/suite.tar.gz" "$good_sha" ""
check "a document that changes column fails" "$?" 1
check "the failure names the document" "$(grep -c '^+invalid/a.toml	' "$tmp/err")" 1

: >"$tmp/rows.fail"
run "file://$tmp/suite.tar.gz" "$good_sha" ""
check "a failed census run fails" "$?" 1
rm -f "$tmp/rows.fail"

run "file://$tmp/bad.tar.gz" "$(sha_of "$tmp/bad.tar.gz")" ""
check "an archive without both file lists fails" "$?" 1

if [ "$fails" -ne 0 ]; then
    echo "toml_conformance_selftest: $fails row(s) failed" >&2
    exit 1
fi
echo "toml_conformance_selftest: all rows held"
exit 0
