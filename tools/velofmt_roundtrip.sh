#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velofmt round-trip: the reprinter (apps-velo/velofmt.velo, on the VM) must
# reproduce every cleanly-lexing corpus file identically MODULO trailing
# newlines (the shell command substitutions below strip both sides' tails;
# the corpus is canonical — LF, one trailing newline — so nothing real hides
# there), and must FAIL (result line 1, no reprint) on the deliberate
# lex-error fixtures. Identity over the canonical corpus implies idempotence
# over it. velofmt runs under --quiet-result (gap G5): stdout is the pure
# reprint and the exit status is the pass/fail marker.
#
# Both input paths are exercised: `velofmt < f` (stdin) AND `velofmt f` (a file
# argument via the `sys` module, slice 5). For a cleanly-lexing file the two
# must produce byte-identical output — that equivalence is what pins the
# argv plumbing (cli.c -> velo_os_set_args -> sys.args() -> open/read).
#
# Usage: velofmt_roundtrip.sh <velo-binary> <repo-root>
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
    echo "velofmt_roundtrip: no such executable: $velo" >&2
    exit 2
}

# A defensive skip should velofmt ever import an @extern module (it imports only
# `sys`, which is `@native` rows, and `veloscan`): on a build without libffi
# (VELO_EXTERN=OFF, or none found) the VM would then refuse it. Probe once on
# empty input (a no-op that exits 0 when it runs) and skip cleanly, the way the
# codegen-parity suite skips @extern cases rather than failing a supported
# configuration.
probe_out=$(mktemp "${TMPDIR:-/var/tmp}/velofmt_probe.XXXXXX")
trap 'rm -f "$probe_out"' EXIT INT TERM
if ! "$velo" --quiet-result --log-level error "$root"/apps-velo/velofmt.velo \
        </dev/null >"$probe_out" 2>&1; then
    # Skip ONLY for the runtime's own "built without libffi" refusal; any
    # other probe failure is a broken velofmt/binary and must FAIL (gitea
    # #513), not hide as a SKIP that ctest counts as a pass.
    if grep -q "without libffi" "$probe_out"; then
        echo "velofmt round-trip: SKIP (velofmt needs libffi)"
        exit 77
    fi
    echo "velofmt round-trip: probe failed (not a libffi skip)" >&2
    sed 's/^/  /' "$probe_out" >&2
    exit 1
fi

fail=0
total=0
for f in "$root"/examples/*.velo "$root"/tests/lang_cases/*.velo \
         "$root"/tests/lang_cases/*/*.velo \
         "$root"/apps-velo/*.velo "$root"/bench/programs/*.velo; do
    [ -f "$f" ] || continue # an unmatched glob: no directory group
    total=$((total + 1))
    if out=$(velo_memcap_capture "$velo" --quiet-result --log-level error \
                     "$root"/apps-velo/velofmt.velo < "$f"); then
        if [ "$out" != "$(cat "$f")" ]; then
            echo "NOT-IDENTITY $f" >&2
            fail=$((fail + 1))
            continue
        fi
        # The file-argument path (sys.args() -> open/read) must format
        # identically to the stdin path. A failed run leaves arg empty (the
        # assignment does not trip set -e), so a crash here is caught too.
        arg=$(velo_memcap_capture "$velo" --quiet-result --log-level error \
                      "$root"/apps-velo/velofmt.velo "$f")
        if [ "$arg" != "$out" ]; then
            echo "ARG-MISMATCH $f (velofmt FILE != velofmt < FILE)" >&2
            fail=$((fail + 1))
        fi
    else
        # Exit 1 is velofmt's clean refusal (the lex-error fixtures); any
        # OTHER nonzero exit is a crash and must fail the gate, not hide in
        # the refusal path.
        rc=$?
        if [ "$rc" != "1" ]; then
            echo "BAD-EXIT $f (rc $rc)" >&2
            fail=$((fail + 1))
        fi
    fi
done

echo "velofmt round-trip: $((total - fail)) / $total"
[ "$fail" -eq 0 ]
