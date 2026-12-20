#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_table_gen_fresh.sh (gitea #324). Registered as
# the ctest case `check_table_gen_fresh_tooling`, on the cases_gate_tooling
# pattern check_gen_fresh_selftest.sh already established: a new gate is a
# claim until its bug is replanted.
#
# A FAKE `velo` stands in for the real binary: a one-line shell script that
# cats its one argument (the spec path) back out. This suite is about the
# manifest/diff/overwrite/report mechanics, not about running an actual velo
# program, so it needs no build and never touches the real
# tools/tables/manifest.txt or src/velo/lang/ tree — the corpus below is
# entirely synthetic, under mktemp.
set -u

self=$(cd "$(dirname "$0")" && pwd)
gate=$self/check_table_gen_fresh.sh
fails=0
cases=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_tablefresh_selftest_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT

ok() {
    cases=$((cases + 1))
    printf 'ok   %s\n' "$1"
}
bad() {
    cases=$((cases + 1))
    fails=$((fails + 1))
    printf 'FAIL %s\n' "$1"
}
chk() {
    _name=$1
    shift
    if "$@"; then
        ok "$_name"
    else
        bad "$_name"
    fi
}

# The fake velo: `$fake_velo <spec>` prints <spec>'s own content.
# Deterministic, and needs no interpreter — exactly what this suite is
# testing AROUND, not testing.
fake_velo=$sandbox/fake_velo
cat >"$fake_velo" <<'EOF'
#!/bin/sh
set -eu
cat "$1"
EOF
chmod +x "$fake_velo"

# A fake velo that always fails (simulates a real spec error).
fake_velo_dies=$sandbox/fake_velo_dies
cat >"$fake_velo_dies" <<'EOF'
#!/bin/sh
echo "fake_velo_dies: refusing to run" >&2
exit 1
EOF
chmod +x "$fake_velo_dies"

# A throwaway repo shape: <root>/tools/tables/<spec>.velo (the spec) and
# <root>/gen/<name>.gen.inc (the generated file), with
# <root>/tools/tables/manifest.txt pointing from one to the other by
# repo-root-relative path, same as the real manifest does.
root=$sandbox/repo
mkroot() {
    rm -rf "$root"
    mkdir -p "$root/tools/tables" "$root/gen"
    printf 'hello\n' >"$root/tools/tables/t.velo"
    printf 'hello\n' >"$root/gen/t.gen.inc"
    printf '# a comment, and a blank line below are both ignored\n\n' \
        >"$root/tools/tables/manifest.txt"
    printf 'tools/tables/t.velo gen/t.gen.inc\n' \
        >>"$root/tools/tables/manifest.txt"
}

# --- 1. a fresh table reports fresh, exit 0 ---------------------------------
mkroot
out=$(sh "$gate" "$fake_velo" "$root/tools/tables/manifest.txt" 2>&1)
rc=$?
if [ "$rc" -eq 0 ] && printf '%s' "$out" | grep -q '^codegen tables fresh: 1 / 1$'; then
    ok "a fresh table reports fresh, exit 0"
else
    bad "a fresh table reports fresh, exit 0 (rc=$rc, out=$out)"
fi

# --- 2. a stale table is reported, exit 1, names the one-line fix ----------
mkroot
printf 'world\n' >"$root/gen/t.gen.inc"
out=$(sh "$gate" "$fake_velo" "$root/tools/tables/manifest.txt" 2>&1)
rc=$?
chk "a stale table is exit 1" [ "$rc" -eq 1 ]
if printf '%s' "$out" | grep -q 'STALE:'; then
    ok "...and reports STALE"
else
    bad "...and reports STALE"
fi
# Replant by deleting the "fix all" echo in check_table_gen_fresh.sh and this
# goes red while case 2's exit/STALE checks above stay green.
if printf '%s' "$out" | grep -q -- \
    "fix all: sh $gate --fix $fake_velo $root/tools/tables/manifest.txt"; then
    ok "...and prints the one-line 'fix all' command, exact and runnable"
else
    bad "...and prints the one-line 'fix all' command, exact and runnable"
fi
chk "...and the file on disk is left untouched (no --fix given)" \
    grep -q '^world$' "$root/gen/t.gen.inc"

# --- 3. --fix REGENERATES it, reports the change, exits 0 ------------------
out=$(sh "$gate" --fix "$fake_velo" "$root/tools/tables/manifest.txt" 2>&1)
rc=$?
chk "--fix exits 0 after regenerating" [ "$rc" -eq 0 ]
if printf '%s' "$out" | grep -q "REGENERATED: gen/t.gen.inc"; then
    ok "--fix reports the file it regenerated"
else
    bad "--fix reports the file it regenerated (out=$out)"
fi
chk "--fix actually overwrote the stale content" \
    grep -q '^hello$' "$root/gen/t.gen.inc"
if printf '%s' "$out" | grep -q '^codegen tables regenerated: 1 / 1$'; then
    ok "--fix prints the regenerated/checked count"
else
    bad "--fix prints the regenerated/checked count"
fi

# --- 4. guard the guard: --fix on an already-fresh tree changes nothing and
# reports zero regenerated -- replant by dropping the `diff -u ... continue`
# short-circuit and this goes red.
mkroot
before=$(md5sum "$root/gen/t.gen.inc" | cut -d' ' -f1)
out=$(sh "$gate" --fix "$fake_velo" "$root/tools/tables/manifest.txt" 2>&1)
rc=$?
after=$(md5sum "$root/gen/t.gen.inc" | cut -d' ' -f1)
if [ "$rc" -eq 0 ] && [ "$before" = "$after" ] &&
    ! printf '%s' "$out" | grep -q 'REGENERATED'; then
    ok "--fix on an already-fresh tree touches nothing and reports 0"
else
    bad "--fix on an already-fresh tree touches nothing and reports 0"
fi

# --- 5. a real run failure is still exit 1, --fix or not. --------------------
mkroot
sh "$gate" "$fake_velo_dies" "$root/tools/tables/manifest.txt" >/dev/null 2>&1
chk "a run failure is exit 1 without --fix" [ $? -eq 1 ]
sh "$gate" --fix "$fake_velo_dies" "$root/tools/tables/manifest.txt" \
    >/dev/null 2>&1
chk "a run failure is exit 1 WITH --fix too (not silently 'fixed')" \
    [ $? -eq 1 ]

# --- 6. usage / missing-input refusals, each loud rather than a crash. ------
sh "$gate" --fix >/dev/null 2>&1
chk "--fix with nothing else is a usage error (exit 2)" [ $? -eq 2 ]

sh "$gate" "$sandbox/no-such-velo" "$root/tools/tables/manifest.txt" \
    >/dev/null 2>&1
chk "a non-executable velo is refused (exit 2)" [ $? -eq 2 ]

mkroot
sh "$gate" "$fake_velo" "$root/tools/tables/no-such-manifest.txt" \
    >/dev/null 2>&1
chk "a missing manifest is refused (exit 2)" [ $? -eq 2 ]

# --- 7. A MANIFEST WITH NO LIVE ENTRIES IS A LOUD FAILURE, not a silent
# "0 / 0" — the cases_registered lesson: a gate that can pass by having
# nothing to check is the class these gates exist to close. Replant by
# deleting the `[ ! -s "$pairs" ]` check and this goes red.
mkroot
printf '# only comments\n\n' >"$root/tools/tables/manifest.txt"
sh "$gate" "$fake_velo" "$root/tools/tables/manifest.txt" >/dev/null 2>&1
chk "an all-comment manifest is refused (exit 2), not '0 / 0'" [ $? -eq 2 ]

# --- 8. a manifest naming a spec or generated file that does not exist is a
# loud exit 2 (nothing to regenerate from, or nothing to compare against) —
# never silently skipped.
mkroot
rm "$root/tools/tables/t.velo"
sh "$gate" "$fake_velo" "$root/tools/tables/manifest.txt" >/dev/null 2>&1
chk "a manifest naming a missing spec is refused (exit 2)" [ $? -eq 2 ]

mkroot
rm "$root/gen/t.gen.inc"
sh "$gate" "$fake_velo" "$root/tools/tables/manifest.txt" >/dev/null 2>&1
chk "a manifest naming a missing generated file is refused (exit 2)" \
    [ $? -eq 2 ]

# --- 9. A *.gen.inc THAT EXISTS BUT IS NAMED BY NO MANIFEST LINE is a loud
# exit 2, never silently uncovered — the same "a test nothing names is not
# coverage" lesson as #8 above, for the other direction (a file present on
# disk the manifest forgot, rather than a manifest line with nothing behind
# it). Replant by deleting the `comm -23 ... unregistered` check and this
# goes red.
mkroot
mkdir -p "$root/gen/extra"
printf 'stray\n' >"$root/gen/extra/stray.gen.inc"
out=$(sh "$gate" "$fake_velo" "$root/tools/tables/manifest.txt" 2>&1)
rc=$?
chk "an unregistered .gen.inc is refused (exit 2)" [ "$rc" -eq 2 ]
if printf '%s' "$out" | grep -q 'gen/extra/stray.gen.inc'; then
    ok "...and names the unregistered file"
else
    bad "...and names the unregistered file (out=$out)"
fi

# --- 10. a manifest with MULTIPLE entries reports only the stale one, and
# the fresh one is left alone by --fix.
mkroot
mkdir -p "$root/gen2"
printf 'second\n' >"$root/tools/tables/u.velo"
printf 'second\n' >"$root/gen2/u.gen.inc"
printf 'tools/tables/u.velo gen2/u.gen.inc\n' >>"$root/tools/tables/manifest.txt"
printf 'stale\n' >"$root/gen/t.gen.inc"
out=$(sh "$gate" "$fake_velo" "$root/tools/tables/manifest.txt" 2>&1)
rc=$?
chk "one stale of two entries is still exit 1" [ "$rc" -eq 1 ]
if printf '%s' "$out" | grep -q '^codegen tables fresh: 1 / 2$'; then
    ok "...and the count reflects exactly one stale of two"
else
    bad "...and the count reflects exactly one stale of two (out=$out)"
fi
if printf '%s' "$out" | grep -q 'STALE: gen/t.gen.inc'; then
    ok "...naming the stale one"
else
    bad "...naming the stale one"
fi
if printf '%s' "$out" | grep -q 'gen2/u.gen.inc'; then
    bad "...and the fresh second entry is NOT also reported stale"
else
    ok "...and the fresh second entry is NOT also reported stale"
fi

# --- 11. a MALFORMED manifest line (missing the generated-file column) does
# not silently skip that table — `read spec gen` leaves `gen` empty, and an
# empty `genpath` must fail the file-exists check rather than read/compare
# against nothing. t.gen.inc is removed first so this hits THAT check and
# not the unregistered-file one above (which would also be exit 2, but for
# the wrong reason, if the file were still sitting there unregistered).
mkroot
rm "$root/gen/t.gen.inc"
printf 'tools/tables/t.velo\n' >"$root/tools/tables/manifest.txt"
sh "$gate" "$fake_velo" "$root/tools/tables/manifest.txt" >/dev/null 2>&1
chk "a manifest line missing its second column is refused (exit 2)" \
    [ $? -eq 2 ]

printf '\ncheck_table_gen_fresh_selftest: %d cases, %d failed\n' "$cases" \
    "$fails"
[ "$fails" -eq 0 ] || exit 1
