#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_emit_deterministic.sh (gitea #532): an emitter that
# prints NOTHING on both runs byte-compares equal, and must fail. Registered
# as the ctest case `emit_deterministic_tooling`.
#
#   emit_deterministic_selftest.sh <velo-binary> <repo-root>
set -u

velo=${1:?usage: emit_deterministic_selftest.sh <velo-binary> <repo-root>}
root=${2:?usage: emit_deterministic_selftest.sh <velo-binary> <repo-root>}
self=$(cd "$(dirname "$0")" && pwd)
. "$root/tools/scratch_root.sh"

tmp=$(mktemp -d "$VELO_SCRATCH/velo_emitdet_selftest_XXXXXX")
trap 'rm -rf "$tmp"' EXIT
fails=0

printf '#!/bin/sh\nexit 0\n' >"$tmp/silent"
chmod +x "$tmp/silent"

# Output is a file read back under head -c, never a bare $(...).
if sh "$self/check_emit_deterministic.sh" "$tmp/silent" "$root" \
    >"$tmp/out" 2>&1; then
    echo "FAIL - an emitter printing nothing passed the gate"
    fails=$((fails + 1))
elif ! head -c 65536 "$tmp/out" | grep -q 'EMPTY emit'; then
    echo "FAIL - the empty emit was not named"
    fails=$((fails + 1))
else
    echo "ok - an empty emit on both runs fails, by name"
fi

if sh "$self/check_emit_deterministic.sh" "$velo" "$root" >"$tmp/out" 2>&1; then
    echo "ok - the real emitter still passes"
else
    echo "FAIL - the real emitter fails the gate"
    head -c 4096 "$tmp/out"
    fails=$((fails + 1))
fi
[ "$fails" -eq 0 ]
