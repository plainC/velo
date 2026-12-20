#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/csv_spectrum.sh -- the csv-spectrum census (gitea #1348, C1b;
# docs/csv-design.md section 10, DEC-CSV-1).
#
#   csv_spectrum.sh [--update] [--vm-only] <build-dir>
#
# WHAT. Fetches csv-spectrum (BSD-2-Clause by its package.json; the repo
# holds no LICENSE file, so it is fetched, never vendored) at a pinned
# commit into the scratch area ($VELO_SCRATCH/csvspectrum, never the tree),
# checks the archive against the pinned SHA-256 below, unpacks it into a
# fresh directory and runs tools/csv_spectrum.velo over it: every file of
# its csvs/ through csv.dict_rows, compared with the suite's JSON form of
# it, one row per file (name, ACCEPT / REFUSE, match / differ / not-rows,
# the target judgement; the program's header says what each column means).
# The census FAILS (exit 1) when the rows differ from tools/csv_spectrum.tsv
# in any way, printing the diff: a file that changed column is either a
# reader change to own (re-run with --update in the same commit, with the
# reason) or a regression. The table holds our own results only: no suite
# file is ever in the tree.
#
# The same program also runs natively through tools/parity.sh (--vm-only
# skips it): both backends must print the same census.
#
# THE FETCH is bounded: curl with a 120 s clock, a size cap, https only,
# inside the memory cage (tools/memcap.sh) like every program run here. The
# archive is cached next to its checksum and reused while it verifies; a
# fresh download lands in a temp file renamed into place, so concurrent runs
# never read a half-written archive. Offline (no curl, no SHA-256 tool, the
# host unreachable, a failed connection or transfer): SKIP, exit 77, never a
# failure. An HTTP error (the archive moved or gone), a body over the size
# cap and a download whose checksum differs are FAILURES (exit 1): the
# pinned suite is no longer what the URL serves, which someone has to look
# at, rather than a skip forever once the cache is lost.
#
# Knobs (the selftest's seams, not for everyday use): VELO_CSVSPEC_URL,
# VELO_CSVSPEC_SHA256, VELO_CSVSPEC_TABLE (default tools/csv_spectrum.tsv),
# VELO_CSVSPEC_MEM_KB (2097152), VELO_CSVSPEC_FETCH_KB (1024, the
# download's size cap), VELO_BIN (default <build-dir>/src/velo).
# Exit: 0 the census holds; 1 it changed, a run failed or the checksum
# differs; 2 usage; 77 skipped (offline).
set -u

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)

update=0
vm_only=0
while [ $# -gt 0 ]; do
    case $1 in
    --update) update=1 ;;
    --vm-only) vm_only=1 ;;
    -*)
        echo "csv_spectrum: unknown option '$1'" >&2
        exit 2
        ;;
    *) break ;;
    esac
    shift
done
if [ $# -ne 1 ]; then
    echo "usage: csv_spectrum.sh [--update] [--vm-only] <build-dir>" >&2
    exit 2
fi
build=$(cd "$1" 2>/dev/null && pwd) || {
    echo "csv_spectrum: no build directory '$1'" >&2
    exit 2
}
velo=${VELO_BIN:-$build/src/velo}
if [ ! -x "$velo" ]; then
    echo "csv_spectrum: '$velo' is not an executable file" >&2
    exit 2
fi
# The census runs from a scratch directory: the binary's path must not be
# relative to the caller's.
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")

# The commit's archive; its one top directory holds csvs/ and json/.
commit=d30e80f8b99d2eecb3778f1d7b9ed1cb425502ec
url=${VELO_CSVSPEC_URL:-https://codeload.github.com/max-mapper/csv-spectrum/tar.gz/$commit}
sha=${VELO_CSVSPEC_SHA256:-5b8ddb407b11fc44cf363041a5372c003adc801f13078a279ba726e81850a7ed}
table=${VELO_CSVSPEC_TABLE:-$root/tools/csv_spectrum.tsv}
mem_kb=${VELO_CSVSPEC_MEM_KB:-2097152}
# The archive is 3 KB; the cap only stops a runaway response.
fetch_kb=${VELO_CSVSPEC_FETCH_KB:-1024}

skip() {
    echo "csv_spectrum: SKIP: $*" >&2
    exit 77
}

. "$here/memcap.sh"
velo_memcap_require_kb "$mem_kb" VELO_CSVSPEC_MEM_KB
velo_memcap_guard_binary "$velo"
. "$here/scratch_root.sh"

if command -v sha256sum >/dev/null 2>&1; then
    sha_of() { sha256sum "$1" | awk '{print $1}'; }
elif command -v shasum >/dev/null 2>&1; then
    sha_of() { shasum -a 256 "$1" | awk '{print $1}'; }
else
    skip "no sha256sum or shasum to verify the archive with"
fi

cache="$VELO_SCRATCH/csvspectrum"
mkdir -p "$cache" || {
    echo "csv_spectrum: cannot create $cache" >&2
    exit 1
}
# Named by the checksum: the URL's archive name is only the commit.
archive="$cache/csv-spectrum-$sha.tar.gz"
work=$(mktemp -d "$cache/run_XXXXXX") || exit 1
trap 'rm -rf "$work"' EXIT
trap 'rm -rf "$work"; exit 130' INT
trap 'rm -rf "$work"; exit 143' TERM
# A run killed outright (a ctest timeout) leaves its unpacked suite behind.
find "$cache" -maxdepth 1 -name 'run_*' -mmin +1440 -exec rm -rf {} + \
    2>/dev/null

if [ ! -f "$archive" ] || [ "$(sha_of "$archive")" != "$sha" ]; then
    command -v curl >/dev/null 2>&1 || skip "no curl to fetch $url"
    part="$work/download.part"
    rc=0
    velo_memcap_run_capped "$work/rc" 262144 150 \
        "curl -fsSL --proto '=https,file' --proto-redir '=https' --max-time 120 --max-filesize $((fetch_kb * 1024)) -o '$part' '$url'" \
        "$fetch_kb" >"$work/curl.log" 2>&1 || rc=$?
    case $rc in
    22 | 63)
        sed 's/^/  /' "$work/curl.log" >&2
        echo "csv_spectrum: FAIL: $url answered an HTTP error or a body" \
            "over ${fetch_kb} KB (curl $rc)" >&2
        exit 1
        ;;
    esac
    if [ "$rc" -ne 0 ] || [ ! -s "$part" ]; then
        sed 's/^/  /' "$work/curl.log" >&2
        skip "could not fetch $url (exit $rc): offline?"
    fi
    got=$(sha_of "$part")
    if [ "$got" != "$sha" ]; then
        echo "csv_spectrum: FAIL: $url has SHA-256 $got, pinned $sha" >&2
        echo "csv_spectrum: the suite the census was taken on is not" \
            "what the URL serves; the download is left out of the cache" >&2
        exit 1
    fi
    mv -f "$part" "$archive" || exit 1
fi

suite="$work/suite"
mkdir -p "$suite" && tar -xzf "$archive" -C "$suite" || {
    echo "csv_spectrum: FAIL: could not unpack $archive" >&2
    exit 1
}
tests=
for d in "$suite"/*; do
    if [ -d "$d/csvs" ] && [ -d "$d/json" ]; then
        tests=$d
    fi
done
if [ -z "$tests" ]; then
    echo "csv_spectrum: FAIL: $archive holds no directory with csvs/ and" \
        "json/" >&2
    exit 1
fi

prog="$root/tools/csv_spectrum.velo"
rc=0
velo_memcap_run_capped "$work/rc" "$mem_kb" 600 \
    "cd '$work' && '$velo' --quiet '$prog' '$tests'" 65536 \
    >"$work/census.tsv" 2>"$work/census.err" || rc=$?
if [ "$rc" -ne 0 ]; then
    echo "csv_spectrum: FAIL: the census run exited $rc" \
        "($(velo_memcap_outcome "$rc"))" >&2
    tail -n 20 "$work/census.err" >&2
    tail -n 5 "$work/census.tsv" >&2
    exit 1
fi

if [ "$vm_only" -eq 0 ]; then
    rc=0
    env VELO_BUILD_DIR="$build" VELO_BIN="$velo" \
        VELO_PARITY_ARGS="$tests" \
        sh "$here/parity.sh" "$prog" >"$work/parity.log" 2>&1 || rc=$?
    if [ "$rc" -ne 0 ]; then
        echo "csv_spectrum: FAIL: the native census differs from the" \
            "VM's (tools/parity.sh exit $rc)" >&2
        tail -n 30 "$work/parity.log" >&2
        exit 1
    fi
fi

summary() {
    awk -F '\t' '
        { verdict[$2]++; json[$3]++
          if ($4 == "miss") miss = miss "  " $1 " (" $2 ", " $3 ")\n" }
        END {
            printf "csv_spectrum: %d files: %d ACCEPT (%d match the JSON, %d differ, %d not-rows), %d REFUSE\n",
                NR, verdict["ACCEPT"], json["match"], json["differ"], json["not-rows"], verdict["REFUSE"]
            if (miss != "") printf "csv_spectrum: target misses:\n%s", miss
        }' "$1"
}

if [ "$update" -eq 1 ]; then
    {
        echo "# SPDX-License-Identifier: GPL-2.0-only"
        echo "# Copyright (c) 2026 Jukka-Pekka Iivonen"
        echo "# The csv-spectrum census at commit $commit (BSD-2-Clause"
        echo "# by its package.json), written by"
        echo "# tools/csv_spectrum.sh --update; tools/csv_spectrum.velo"
        echo "# says what each column means. Our results only, no suite text."
        echo "# location_coordinates is not-rows: the suite's JSON for it is one"
        echo "# object (not a list), with another phone number than the CSV's."
        echo "# name	verdict	json	target"
        cat "$work/census.tsv"
    } >"$table.tmp" && mv -f "$table.tmp" "$table" || exit 1
    summary "$work/census.tsv"
    echo "csv_spectrum: wrote $table"
    exit 0
fi

if [ ! -f "$table" ]; then
    echo "csv_spectrum: FAIL: no table $table (--update writes it)" >&2
    exit 1
fi
grep -v '^#' "$table" >"$work/expected.tsv"
if ! diff -u "$work/expected.tsv" "$work/census.tsv" >"$work/diff.txt"; then
    echo "csv_spectrum: FAIL: the census differs from $table" \
        "(- table, + this run):" >&2
    grep '^[-+][^-+]' "$work/diff.txt" >&2
    echo "csv_spectrum: a reader change that moves a file re-runs" \
        "tools/csv_spectrum.sh --update in the same commit" >&2
    exit 1
fi
summary "$work/census.tsv"
echo "csv_spectrum: the census holds ($table)"
exit 0
