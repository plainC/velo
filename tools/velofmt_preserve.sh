#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velofmt token preservation: the formatter's REAL invariant. Formatting owns
# whitespace and layout only — it must NEVER change the token stream itself.
# For every cleanly-lexing file, the (KIND, lexeme) sequence of dump(x) and
# dump(fmt(x)) must be identical; the line:col POSITIONS are stripped before
# the diff, because moving tokens around the page is exactly what a formatter
# does. Byte-identity (velofmt_roundtrip) is only the degenerate, no-rules-yet
# form of this; once real layout rules land, THIS is the gate that proves a
# rule reflowed the source without corrupting a lexeme (e.g. eating a space
# inside a string, or dropping a trailing comma).
#
# Runs over the corpus AND the tests/fmt_cases fixtures — the fixtures are the
# strongest teeth, since their whole point is that fmt CHANGES the layout.
# Files velofmt refuses (the deliberate lex-error fixtures) have no reprint to
# re-lex, so token preservation is vacuous there and they are skipped; the
# roundtrip gate owns the refusal/crash split.
#
# Usage: velofmt_preserve.sh <velo-binary> <repo-root>
set -eu

velo=$1
root=$2
# Every velo run below is command-substituted through the bounded capture
# (gitea #656): a runaway fails this gate by name, never grows the shell.
# shellcheck disable=SC1091
. "$(dirname "$0")/memcap.sh"

# A missing / non-executable binary must FAIL, never PASS or SKIP: every
# comparison below would otherwise read two empty outputs as equal (gitea
# #513), and the libffi probe would read the dead binary as "no libffi".
[ -x "$velo" ] || {
    echo "velofmt_preserve: no such executable: $velo" >&2
    exit 2
}

# A defensive skip should velofmt ever import an @extern module (today it needs
# no libffi); skip cleanly on a build without it (see velofmt_roundtrip.sh).
probe_out=$(mktemp "${TMPDIR:-/var/tmp}/velofmt_probe.XXXXXX")
trap 'rm -f "$probe_out"' EXIT INT TERM
if ! "$velo" --quiet-result --log-level error "$root"/apps-velo/velofmt.velo \
        </dev/null >"$probe_out" 2>&1; then
    # Skip ONLY for the runtime's own "built without libffi" refusal; any
    # other probe failure is a broken velofmt/binary and must FAIL (gitea
    # #513), not hide as a SKIP that ctest counts as a pass.
    if grep -q "without libffi" "$probe_out"; then
        echo "velofmt token preservation: SKIP (velofmt needs libffi)"
        exit 77
    fi
    echo "velofmt token preservation: probe failed (not a libffi skip)" >&2
    sed 's/^/  /' "$probe_out" >&2
    exit 1
fi

# Drop the "<line>:<col> " position prefix each dump line carries, leaving
# `<KIND> "<escaped lexeme>"` — the part a formatter must hold invariant.
strip='s/^[0-9]+:[0-9]+ //'

fail=0
total=0
for f in "$root"/examples/*.velo "$root"/tests/lang_cases/*.velo \
         "$root"/tests/lang_cases/*/*.velo \
         "$root"/apps-velo/*.velo "$root"/tests/fmt_cases/*.velo; do
    [ -f "$f" ] || continue # an unmatched glob: no directory group
    total=$((total + 1))
    rc=0
    out=$(velo_memcap_capture "$velo" --quiet-result --log-level error \
                       "$root"/apps-velo/velofmt.velo < "$f") || rc=$?
    if [ "$rc" -eq 1 ]; then
        continue                         # a refused (lex-error) file: vacuous
    elif [ "$rc" -ne 0 ]; then
        # Exit 1 is velofmt's clean refusal; any OTHER nonzero exit (a crash,
        # or the capture's 125 OUTPUT RUNAWAY) is a failure, never a vacuous
        # pass -- velofmt_roundtrip.sh's BAD-EXIT rule (gitea #656 found
        # this gate reading a runaway as a refusal).
        echo "BAD-EXIT $f (rc $rc)" >&2
        fail=$((fail + 1))
        continue
    fi
    orig=$(velo_memcap_capture "$velo" --quiet-result --log-level error \
                   "$root"/apps-velo/velodump.velo < "$f" \
           | sed -E "$strip")
    reprinted=$(printf '%s\n' "$out" \
           | velo_memcap_capture "$velo" --quiet-result --log-level error \
                     "$root"/apps-velo/velodump.velo \
           | sed -E "$strip")
    if [ -z "$orig" ] || [ -z "$reprinted" ]; then
        echo "PRESERVE-EMPTY $f (a token dump came out empty)" >&2
        fail=$((fail + 1))
    elif [ "$orig" != "$reprinted" ]; then
        echo "NOT-PRESERVED $f (formatting changed the token stream)" >&2
        fail=$((fail + 1))
    fi
done

echo "velofmt token preservation: $((total - fail)) / $total"
[ "$fail" -eq 0 ]
