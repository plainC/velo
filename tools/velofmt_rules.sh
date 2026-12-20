#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velofmt formatting rules: each tests/fmt_cases/<name>.velo is a
# NON-canonical input; velofmt must produce exactly <name>.expected, and be
# IDEMPOTENT on it (fmt(expected) == expected). These fixtures live outside
# the parity/roundtrip corpus on purpose: they violate the canonical layout
# the identity gate requires. velofmt runs under --quiet-result (gap G5),
# so stdout is the pure reprint.
# As in velofmt_roundtrip.sh, the comparisons are MODULO trailing newlines
# (command substitution strips both sides' tails), so the final-newline
# normalization itself is not pinned by this gate.
#
# Usage: velofmt_rules.sh <velo-binary> <repo-root>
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
    echo "velofmt_rules: no such executable: $velo" >&2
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
        echo "velofmt rules: SKIP (velofmt needs libffi)"
        exit 77
    fi
    echo "velofmt rules: probe failed (not a libffi skip)" >&2
    sed 's/^/  /' "$probe_out" >&2
    exit 1
fi

fail=0
total=0
for f in "$root"/tests/fmt_cases/*.velo; do
    total=$((total + 1))
    exp="${f%.velo}.expected"
    got=$(velo_memcap_capture "$velo" --quiet-result --log-level error \
                  "$root"/apps-velo/velofmt.velo < "$f")
    want=$(cat "$exp")
    if [ -z "$got" ] || [ "$got" != "$want" ]; then
        echo "RULE-FAIL $f (output != expected)" >&2
        fail=$((fail + 1))
        continue
    fi
    again=$(velo_memcap_capture "$velo" --quiet-result --log-level error \
                    "$root"/apps-velo/velofmt.velo < "$exp")
    if [ "$again" != "$want" ]; then
        echo "NOT-IDEMPOTENT $f" >&2
        fail=$((fail + 1))
    fi
done

echo "velofmt rules: $((total - fail)) / $total"
[ "$fail" -eq 0 ]
