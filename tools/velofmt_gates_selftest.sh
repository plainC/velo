#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for the velofmt gates (tools/velofmt_{parity,roundtrip,preserve,
# rules,inplace}.sh). Registered as the ctest case `velofmt_gates_tooling`.
#
# WHY THIS EXISTS (gitea #513): given a velo binary that does not exist,
# velofmt_parity.sh reported PASS for every file (both dumps empty, empty ==
# empty), and the roundtrip/preserve/rules/inplace gates read the dead binary
# as "no libffi" and SKIPPED with exit 0. A gate that cannot fail is not a
# gate. Cases: a nonexistent binary must FAIL every gate; a binary that runs
# but prints nothing (/bin/true) must FAIL the parity gate (empty dump); a
# binary that prints past the output bound must FAIL by name (gitea #656).
set -u

self=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$self/.." && pwd)
fails=0
cases=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_fmt_gates_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT

# A one-file corpus, so the empty-dump case is quick.
mkdir -p "$sandbox/root/examples" "$sandbox/root/apps-velo"
printf 'task main() -> int:\n    return 0\n' >"$sandbox/root/examples/a.velo"

expect_fail() {
    cases=$((cases + 1))
    label=$1
    shift
    if "$@" >"$sandbox/out" 2>&1; then
        echo "FAIL $label: gate exited 0 (must fail)"
        tail -n 20 "$sandbox/out" | sed 's/^/    /'
        fails=$((fails + 1))
    else
        echo "ok   $label"
    fi
}

for g in parity roundtrip preserve rules inplace; do
    expect_fail "$g: nonexistent binary" \
        sh "$self/velofmt_$g.sh" "$sandbox/no-such-velo" "$repo"
done

for g in roundtrip preserve rules inplace; do
    expect_fail "$g: binary that runs but fails (/bin/false)" \
        sh "$self/velofmt_$g.sh" /bin/false "$repo"
done

expect_fail "preserve: binary printing nothing" \
    sh "$self/velofmt_preserve.sh" /bin/true "$sandbox/root"

expect_fail "parity: binary printing nothing (empty dumps)" \
    sh "$self/velofmt_parity.sh" /bin/true "$sandbox/root"

# The bounded capture (gitea #656): a binary that prints ~2.4 MB per run
# against VELO_HARNESS_OUT_MB=1 must FAIL every gate that command-substitutes
# it, and the failure must be NAMED -- the runaway is never read back into the
# gate's shell.
mkdir -p "$sandbox/root/tests/fmt_cases"
cp "$sandbox/root/examples/a.velo" "$sandbox/root/tests/fmt_cases/a.velo"
cp "$sandbox/root/examples/a.velo" "$sandbox/root/tests/fmt_cases/a.expected"
cat >"$sandbox/loud" <<'EOS'
#!/bin/sh
head -c 2400000 /dev/zero | tr '\0' x
EOS
chmod +x "$sandbox/loud"
for g in parity roundtrip preserve rules; do
    cases=$((cases + 1))
    if VELO_HARNESS_OUT_MB=1 sh "$self/velofmt_$g.sh" "$sandbox/loud" \
        "$sandbox/root" >"$sandbox/out" 2>&1; then
        echo "FAIL $g: runaway binary: gate exited 0 (must fail)"
        fails=$((fails + 1))
    elif ! grep -q 'OUTPUT RUNAWAY' "$sandbox/out"; then
        echo "FAIL $g: runaway binary: failed without naming OUTPUT RUNAWAY"
        tail -n 20 "$sandbox/out" | sed 's/^/    /'
        fails=$((fails + 1))
    else
        echo "ok   $g: runaway binary fails by name"
    fi
done

# The libffi SKIP (gitea #532): a velo that refuses with the runtime's own
# "built without libffi" line makes each gate exit 77, the code ctest reads
# (SKIP_RETURN_CODE) as a skip -- never 0, which counted as a pass.
cat >"$sandbox/nofi" <<'EOS'
#!/bin/sh
echo "velo: error: built without libffi" >&2
echo "velo: error: built without libffi"
exit 1
EOS
chmod +x "$sandbox/nofi"
for g in roundtrip preserve rules inplace; do
    cases=$((cases + 1))
    sh "$self/velofmt_$g.sh" "$sandbox/nofi" "$repo" >"$sandbox/out" 2>&1
    rc=$?
    if [ "$rc" -eq 77 ]; then
        echo "ok   $g: libffi skip exits 77"
    else
        echo "FAIL $g: libffi skip exited $rc (must be 77)"
        tail -n 20 "$sandbox/out" | sed 's/^/    /'
        fails=$((fails + 1))
    fi
done

echo "velofmt gates tooling: $((cases - fails)) / $cases"
[ "$fails" -eq 0 ]
