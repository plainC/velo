#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velofmt lexer parity: the velo-written lexer (apps-velo/veloscan.velo via
# the velodump app, run
# on the bytecode VM) must produce the C lexer's exact token stream
# (`velo --dump-tokens`) for every corpus file. Normalization before the diff:
#   - veloscan's COMMENT tokens are dropped (the C lexer keeps comments out
#     of band, veloscan emits them — a formatter lives on them);
#   - an ERROR token is compared by position only (the message texts differ);
#   - velodump runs under --quiet-result (gap G5), so its stdout is pure
#     dump; the result rides in the exit status (absorbed by the pipeline).
# The corpus is examples/ + tests/lang_cases/ + apps-velo/ — every language
# feature, the deliberate lex-error fixtures, and the apps lexing themselves.
#
# Usage: velofmt_parity.sh <velo-binary> <repo-root>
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
    echo "velofmt_parity: no such executable: $velo" >&2
    exit 2
}

fail=0
total=0
for f in "$root"/examples/*.velo "$root"/tests/lang_cases/*.velo \
         "$root"/tests/lang_cases/*/*.velo \
         "$root"/apps-velo/*.velo; do
    [ -f "$f" ] || continue # an unmatched glob: no directory group
    total=$((total + 1))
    cdump=$(velo_memcap_capture "$velo" --dump-tokens "$f" \
            | sed -E 's/^([0-9]+:[0-9]+ ERROR).*/\1/')
    vdump=$(velo_memcap_capture "$velo" --quiet-result --log-level error \
                    "$root"/apps-velo/velodump.velo < "$f" \
            | grep -v '^[0-9]*:[0-9]* COMMENT ' \
            | sed -E 's/^([0-9]+:[0-9]+ ERROR).*/\1/')
    # A real program always dumps something: an empty side is a dead run
    # (missing binary, crash before output), not a match (gitea #513).
    if [ -z "$cdump" ] || [ -z "$vdump" ]; then
        echo "PARITY-EMPTY $f (a dump came out empty)" >&2
        fail=$((fail + 1))
    elif [ "$cdump" != "$vdump" ]; then
        echo "PARITY-FAIL $f" >&2
        fail=$((fail + 1))
    fi
done

echo "velofmt lexer parity: $((total - fail)) / $total"
[ "$fail" -eq 0 ]
