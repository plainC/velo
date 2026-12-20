#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# velofmt -i (in-place rewrite): four properties, none of them about layout
# rules (those are velofmt_rules.sh's job) — this gate is about the write
# itself.
#   1. `velofmt -i <f>` on a valid-but-non-canonical file rewrites it to the
#      formatted form, and a second `-i` run is a no-op (idempotent).
#   2. `velofmt -i <f>` on a file that does not lex leaves it BYTE-FOR-BYTE
#      UNCHANGED and exits nonzero — the load-bearing anti-clobber property:
#      a formatter that truncates a file it could not parse is a data-loss
#      bug, not a formatting bug.
#   3. `velofmt -i` with no file arguments (there is no stdin to rewrite in
#      place) is a clean nonzero refusal, not a hang or a crash.
#   4. `velofmt <f>` (no `-i`) is unchanged: it still formats to stdout and
#      leaves the file alone (regression guard against `-i` becoming the
#      default, or the flag leaking into the file list).
# Runs in a scratch directory of small throwaway text fixtures (not a repo
# copy or a build dir), so CLAUDE.md's scratch-root rule does not apply here.
#
# Both $velo and $root must be ABSOLUTE paths: run_fmt below cd's into the
# scratch dir before invoking velofmt (so a relative FILE ARGUMENT it passes
# names the fixture on disk, not wherever ctest's cwd happens to be), which
# would break a relative $velo/$fmt. CMake always passes $<TARGET_FILE:velo>
# (absolute), so this only bites a by-hand invocation with a relative path.
#
# Byte-for-byte comparisons use `cmp` on files, never a `$(...)` variable —
# command substitution strips ALL trailing newlines from both sides, which
# would make a missing-final-newline regression (one of velofmt's own
# documented normalizations) invisible to this gate.
#
# Usage: velofmt_inplace.sh <velo-binary> <repo-root>
set -eu

velo=$1
root=$2

# A missing / non-executable binary must FAIL, never PASS or SKIP: every
# comparison below would otherwise read two empty outputs as equal (gitea
# #513), and the libffi probe would read the dead binary as "no libffi".
[ -x "$velo" ] || {
    echo "velofmt_inplace: no such executable: $velo" >&2
    exit 2
}
fmt="$root/apps-velo/velofmt.velo"

dir=$(mktemp -d)
trap 'rm -rf "$dir"' EXIT INT TERM

# Runs velofmt from inside $dir (so a relative path names the fixture on
# disk, not wherever ctest's own cwd happens to be) with the given args.
run_fmt() {
    (cd "$dir" && "$velo" --quiet-result --log-level error "$fmt" "$@")
}

# A defensive skip should velofmt ever import an @extern module (today it needs
# no libffi); skip cleanly on a build without it (see velofmt_roundtrip.sh). The
# probe passes a real FILE ARGUMENT rather than running with none, on
# purpose: with none, a regression that makes `-i` the DEFAULT (exactly the
# defect pin 4 exists to catch) would make this ordinary run fail too — for
# the wrong reason (no file to rewrite in place) — and get read as "no
# libffi", SKIPPING the whole gate instead of failing pin 4. A file argument
# formats successfully (to stdout, or in place if `-i` really did default
# on) either way, so the probe can only fail here on an actual
# libffi/native problem.
printf 'task main() -> int:\n    return 0\n' > "$dir/probe.velo"
if ! run_fmt "probe.velo" >"$dir/probe.out" 2>&1; then
    # Skip ONLY for the runtime's own "built without libffi" refusal; any
    # other probe failure is a broken velofmt/binary and must FAIL (gitea
    # #513), not hide as a SKIP that ctest counts as a pass.
    if grep -q "without libffi" "$dir/probe.out"; then
        echo "velofmt -i: SKIP (velofmt needs libffi)"
        exit 77
    fi
    echo "velofmt -i: probe failed (not a libffi skip)" >&2
    sed 's/^/  /' "$dir/probe.out" >&2
    exit 1
fi

fail=0
total=0

# --- 1: -i rewrites a valid, non-canonically-laid-out file; idempotent. ----
total=$((total + 1))
t1_ok=1
printf 'task main() -> int:\n\n\n\n    x: int = 1\n    return x\n' > "$dir/ok.velo"
if ! "$velo" --quiet-result --log-level error "$fmt" <"$dir/ok.velo" >"$dir/ok.want"; then
    echo "INPLACE-SETUP (ok.velo would not even format to stdout)" >&2
    t1_ok=0
fi
if [ "$t1_ok" -eq 1 ] && ! run_fmt -i "ok.velo" >/dev/null; then
    echo "INPLACE-EXIT (ok.velo, -i should succeed)" >&2
    t1_ok=0
fi
if [ "$t1_ok" -eq 1 ] && ! cmp -s "$dir/ok.want" "$dir/ok.velo"; then
    echo "INPLACE-MISMATCH (ok.velo not rewritten to the formatted form)" >&2
    t1_ok=0
fi
if [ "$t1_ok" -eq 1 ]; then
    cp "$dir/ok.velo" "$dir/ok.before"
    if ! run_fmt -i "ok.velo" >/dev/null; then
        echo "INPLACE-NOT-IDEMPOTENT-EXIT (second -i run failed)" >&2
        t1_ok=0
    elif ! cmp -s "$dir/ok.before" "$dir/ok.velo"; then
        echo "INPLACE-NOT-IDEMPOTENT (ok.velo changed on a second -i run)" >&2
        t1_ok=0
    fi
fi
[ "$t1_ok" -eq 1 ] || fail=$((fail + 1))

# --- 2: -i on a file that does not lex leaves it byte-for-byte unchanged. -
total=$((total + 1))
t2_ok=1
printf 'task main() -> int:\n    print(`nope`)\n    return 0\n' > "$dir/bad.velo"
cp "$dir/bad.velo" "$dir/bad.before"
# velofmt's own diagnostics go through `print()`, same as every other error
# message in this file (`cannot open`, `cannot write`) — there is no process
# stderr surface exposed to a velo program — so the message is checked on
# STDOUT, not stderr.
if run_fmt -i "bad.velo" >"$dir/bad.out" 2>&1; then
    echo "INPLACE-CLOBBER-RC (bad.velo: -i exited 0 on a lex error)" >&2
    t2_ok=0
fi
if ! cmp -s "$dir/bad.before" "$dir/bad.velo"; then
    echo "INPLACE-CLOBBER (bad.velo: content changed despite a lex error)" >&2
    t2_ok=0
fi
if [ ! -s "$dir/bad.out" ]; then
    echo "INPLACE-SILENT (bad.velo: -i reported nothing on failure)" >&2
    t2_ok=0
fi
[ "$t2_ok" -eq 1 ] || fail=$((fail + 1))

# --- 3: -i with no file arguments is a clean nonzero refusal. -------------
total=$((total + 1))
t3_ok=1
if run_fmt -i </dev/null >"$dir/noargs.out" 2>&1; then
    echo "INPLACE-NOARGS-RC (-i with no files should exit nonzero)" >&2
    t3_ok=0
elif [ ! -s "$dir/noargs.out" ]; then
    echo "INPLACE-NOARGS-SILENT (-i with no files printed nothing)" >&2
    t3_ok=0
fi
[ "$t3_ok" -eq 1 ] || fail=$((fail + 1))

# --- 4: without -i, a file argument still formats to stdout, unchanged. ---
total=$((total + 1))
t4_ok=1
printf 'task main() -> int:\n\n\n\n    x: int = 1\n    return x\n' > "$dir/reg.velo"
cp "$dir/reg.velo" "$dir/reg.before"
if ! "$velo" --quiet-result --log-level error "$fmt" <"$dir/reg.velo" >"$dir/reg.want"; then
    echo "NO-I-SETUP (reg.velo would not even format via stdin)" >&2
    t4_ok=0
fi
if [ "$t4_ok" -eq 1 ] && ! run_fmt "reg.velo" >"$dir/reg.out"; then
    echo "NO-I-EXIT (reg.velo, plain run should succeed)" >&2
    t4_ok=0
fi
if [ "$t4_ok" -eq 1 ] && ! cmp -s "$dir/reg.before" "$dir/reg.velo"; then
    echo "NO-I-CLOBBER (reg.velo: a plain file argument wrote to the file)" >&2
    t4_ok=0
fi
if [ "$t4_ok" -eq 1 ] && ! cmp -s "$dir/reg.want" "$dir/reg.out"; then
    echo "NO-I-MISMATCH (reg.velo: stdout output changed)" >&2
    t4_ok=0
fi
[ "$t4_ok" -eq 1 ] || fail=$((fail + 1))

echo "velofmt -i: $((total - fail)) / $total"
[ "$fail" -eq 0 ]
