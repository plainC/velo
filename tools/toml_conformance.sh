#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/toml_conformance.sh -- the TOML conformance census (gitea #1597, T3;
# docs/settings-design.md section 8, DEC-TOML-13).
#
#   toml_conformance.sh [--update] [--vm-only] <build-dir>
#
# WHAT. Fetches toml-test (MIT, "Copyright (c) 2018 TOML authors") at a
# pinned tag into the scratch area ($VELO_SCRATCH/tomlconf, never the tree),
# checks the archive against the pinned SHA-256 below, unpacks it into a
# fresh directory and runs tools/toml_conformance.velo over its tests/: every
# document of the suite's TOML 1.0 and 1.1 file lists through toml.parse,
# each valid one compared with the suite's JSON form of it, one row per
# document (path, lists, ACCEPT / REFUSE, match / differ, the target
# judgement; the program's header says what each column means). The census
# FAILS (exit 1) when the rows differ from tools/toml_conformance.tsv in any
# way, printing the diff: a document that changed column is either a parser
# change to own (re-run with --update in the same commit, with the reason)
# or a regression. The table holds our own results only: no suite file is
# ever in the tree.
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
# Knobs (the selftest's seams, not for everyday use): VELO_TOMLCONF_URL,
# VELO_TOMLCONF_SHA256, VELO_TOMLCONF_TABLE (default
# tools/toml_conformance.tsv), VELO_TOMLCONF_MEM_KB (2097152),
# VELO_TOMLCONF_FETCH_KB (4096, the download's size cap), VELO_BIN (default
# <build-dir>/src/velo).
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
        echo "toml_conformance: unknown option '$1'" >&2
        exit 2
        ;;
    *) break ;;
    esac
    shift
done
if [ $# -ne 1 ]; then
    echo "usage: toml_conformance.sh [--update] [--vm-only] <build-dir>" >&2
    exit 2
fi
build=$(cd "$1" 2>/dev/null && pwd) || {
    echo "toml_conformance: no build directory '$1'" >&2
    exit 2
}
velo=${VELO_BIN:-$build/src/velo}
if [ ! -x "$velo" ]; then
    echo "toml_conformance: '$velo' is not an executable file" >&2
    exit 2
fi
# The census runs from a scratch directory: the binary's path must not be
# relative to the caller's.
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")

# The tag's archive; its one top directory holds tests/.
tag=v2.2.0
url=${VELO_TOMLCONF_URL:-https://github.com/toml-lang/toml-test/archive/refs/tags/$tag.tar.gz}
sha=${VELO_TOMLCONF_SHA256:-fdab2779b3902eb08030f389a5d53e95c5b49404149ac6f2eda5227a5363c232}
table=${VELO_TOMLCONF_TABLE:-$root/tools/toml_conformance.tsv}
mem_kb=${VELO_TOMLCONF_MEM_KB:-2097152}
# The archive is 99 KB; the cap only stops a runaway response.
fetch_kb=${VELO_TOMLCONF_FETCH_KB:-4096}

skip() {
    echo "toml_conformance: SKIP: $*" >&2
    exit 77
}

. "$here/memcap.sh"
velo_memcap_require_kb "$mem_kb" VELO_TOMLCONF_MEM_KB
velo_memcap_guard_binary "$velo"
. "$here/scratch_root.sh"

if command -v sha256sum >/dev/null 2>&1; then
    sha_of() { sha256sum "$1" | awk '{print $1}'; }
elif command -v shasum >/dev/null 2>&1; then
    sha_of() { shasum -a 256 "$1" | awk '{print $1}'; }
else
    skip "no sha256sum or shasum to verify the archive with"
fi

cache="$VELO_SCRATCH/tomlconf"
mkdir -p "$cache" || {
    echo "toml_conformance: cannot create $cache" >&2
    exit 1
}
# Named by the pin: a tag's archive is only `<tag>.tar.gz`.
archive="$cache/toml-test-$sha.tar.gz"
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
        echo "toml_conformance: FAIL: $url answered an HTTP error or a body" \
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
        echo "toml_conformance: FAIL: $url has SHA-256 $got, pinned $sha" >&2
        echo "toml_conformance: the suite the census was taken on is not" \
            "what the URL serves; the download is left out of the cache" >&2
        exit 1
    fi
    mv -f "$part" "$archive" || exit 1
fi

suite="$work/suite"
mkdir -p "$suite" && tar -xzf "$archive" -C "$suite" || {
    echo "toml_conformance: FAIL: could not unpack $archive" >&2
    exit 1
}
tests=
for d in "$suite"/*/tests; do
    if [ -f "$d/files-toml-1.0.0" ] && [ -f "$d/files-toml-1.1.0" ]; then
        tests=$d
    fi
done
if [ -z "$tests" ]; then
    echo "toml_conformance: FAIL: $archive holds no tests/ directory with" \
        "the files-toml-1.0.0 and files-toml-1.1.0 lists" >&2
    exit 1
fi

prog="$root/tools/toml_conformance.velo"
rc=0
velo_memcap_run_capped "$work/rc" "$mem_kb" 600 \
    "cd '$work' && '$velo' --quiet '$prog' '$tests'" 65536 \
    >"$work/census.tsv" 2>"$work/census.err" || rc=$?
if [ "$rc" -ne 0 ]; then
    echo "toml_conformance: FAIL: the census run exited $rc" \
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
        echo "toml_conformance: FAIL: the native census differs from the" \
            "VM's (tools/parity.sh exit $rc)" >&2
        tail -n 30 "$work/parity.log" >&2
        exit 1
    fi
fi

summary() {
    awk -F '\t' '
        { verdict[$3]++; json[$4]++
          if ($5 == "miss") miss = miss "  " $1 " (" $2 ", " $3 ", " $4 ")\n" }
        END {
            printf "toml_conformance: %d documents: %d ACCEPT (%d match the JSON, %d differ), %d REFUSE\n",
                NR, verdict["ACCEPT"], json["match"], json["differ"], verdict["REFUSE"]
            if (miss != "") printf "toml_conformance: target misses:\n%s", miss
        }' "$1"
}

if [ "$update" -eq 1 ]; then
    {
        echo "# SPDX-License-Identifier: GPL-2.0-only"
        echo "# Copyright (c) 2026 Jukka-Pekka Iivonen"
        echo "# The TOML conformance census over toml-test $tag (MIT,"
        echo "# Copyright (c) 2018 TOML authors), written by"
        echo "# tools/toml_conformance.sh --update; tools/toml_conformance.velo"
        echo "# says what each column means. Our results only, no suite text."
        echo "# path	lists	verdict	json	target"
        cat "$work/census.tsv"
    } >"$table.tmp" && mv -f "$table.tmp" "$table" || exit 1
    summary "$work/census.tsv"
    echo "toml_conformance: wrote $table"
    exit 0
fi

if [ ! -f "$table" ]; then
    echo "toml_conformance: FAIL: no table $table (--update writes it)" >&2
    exit 1
fi
grep -v '^#' "$table" >"$work/expected.tsv"
if ! diff -u "$work/expected.tsv" "$work/census.tsv" >"$work/diff.txt"; then
    echo "toml_conformance: FAIL: the census differs from $table" \
        "(- table, + this run):" >&2
    grep '^[-+][^-+]' "$work/diff.txt" >&2
    echo "toml_conformance: a parser change that moves a document re-runs" \
        "tools/toml_conformance.sh --update in the same commit" >&2
    exit 1
fi
summary "$work/census.tsv"
echo "toml_conformance: the census holds ($table)"
exit 0
