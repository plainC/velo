#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Builds the Velo API document with Doxygen (gitea #54 slice b). Registered
# as the ctest case `api_doc_build`.
#
# OPTIONAL LIKE ITS build-asan/build-tsan SIBLINGS, NEVER A HARD LADDER
# DEPENDENCY (CLAUDE.md): skips loudly-but-harmlessly (77) when `doxygen` is
# not installed, and fails loudly (1) only when doxygen itself errors or
# produces no output -- a present-but-broken run, the same shape those
# gates use for a present-but-wrong-type build dir.
#
# Generated HTML goes under the given BUILD directory (never checked in --
# .gitignore's `build/` entry already covers it); the checked-in artifacts
# are the repo-root Doxyfile and tools/velodoc_filter.{sh,awk} +
# tools/api_doc_adjacency.awk.
#
# Usage: gen_api_doc.sh <repo-root> <build-dir>
set -eu

root=$1
build=$2

command -v doxygen >/dev/null 2>&1 || {
    echo "doxygen not found -- skipping the API doc build" >&2
    exit 77
}

[ -f "$root/Doxyfile" ] || {
    echo "no $root/Doxyfile -- has the API doc config moved?" >&2
    exit 2
}

out=$build/apidoc
log=$build/apidoc.log
rm -rf "$out"
mkdir -p "$out"

# Doxygen resolves the Doxyfile's relative INPUT/FILTER_PATTERNS paths (and
# any @INCLUDE) against the CURRENT DIRECTORY, not the Doxyfile's own -- so
# this must run from the repo root regardless of who invoked it. The
# OUTPUT_DIRECTORY override goes in on doxygen's own config stdin ("-"),
# rather than editing the checked-in Doxyfile, so a build-asan/build-tsan
# style rebuild never writes into the tree under test.
rc=0
( cd "$root" && { cat Doxyfile; printf 'OUTPUT_DIRECTORY = %s\n' "$out"; } | doxygen - ) \
    >"$log" 2>&1 || rc=$?

if [ "$rc" -ne 0 ]; then
    echo "doxygen exited $rc -- see $log" >&2
    tail -n 40 "$log" >&2
    exit 1
fi

[ -f "$out/html/index.html" ] || {
    echo "doxygen produced no $out/html/index.html -- see $log" >&2
    tail -n 40 "$log" >&2
    exit 1
}

# doxygen is lenient almost to a fault: a missing/renamed INPUT directory is
# only a WARNING, and it still exits 0 and writes a valid (empty) index.html
# -- measured directly, pointing INPUT at a nonexistent path. So exit status
# and index.html's presence alone cannot catch "the config no longer points
# at anything real". Assert one page from EACH input set instead: a stdlib
# EVERY stdlib module's namespace page (the mapping is exact and free:
# namespace<name>.html for stdlib/<name>.velo, and it scales automatically
# as modules are added -- the review demonstrated a garbled single module
# shipping green when only one representative page was asserted) and a C
# struct page (proves include/velo is still there and still native-parsed).
# The include/velo side deliberately stays at ONE representative page:
# those comments are native-parsed with no filter risk, and there is no
# 1:1 filename mapping to exploit as cheaply -- an explicit compromise,
# not an oversight.
# One path per line (a space in the root stays in its path).
stdlib_paths=$(sh "$(dirname "$0")/stdlib_files.sh" "$root" | cut -f1 |
    sed "s|^|$root/|")
[ -n "$stdlib_paths" ] || {
    echo "tools/stdlib_files.sh listed no stdlib module under $root" >&2
    exit 1
}
IFS='
'
for f in $stdlib_paths; do
    # doxygen writes each `_` of a name as `__` (`namespace__tomlparse`).
    name=$(basename "$f" .velo | sed 's/_/__/g')
    [ -f "$out/html/namespace$name.html" ] || {
        echo "doxygen produced no namespace$name.html for $f -- has the" \
            "*.velo filter chain silently stopped firing for it?" >&2
        tail -n 40 "$log" >&2
        exit 1
    }
done
unset IFS
[ -f "$out/html/structvelo__engine.html" ] || {
    echo "doxygen produced no structvelo__engine.html -- has" \
        "include/velo/engine.h moved, or has the INPUT setting regressed?" >&2
    tail -n 40 "$log" >&2
    exit 1
}

echo "API doc built: $out/html/index.html"
exit 0
