#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_gen_fresh.sh's --fix flag (gitea #318) and its
# two-output `--emit-lib` arm (gitea #350 S6).
# Registered as the ctest case `check_gen_fresh_tooling`.
#
# WHY THIS EXISTS: the gate itself (passes_generated_fresh) already
# proves the READ side against the real src/velo/lang/passes/ tree on every
# ladder run —
# it re-emits and diffs. --fix is new WRITE behaviour (overwrite a stale
# .gen.c in place) that the real gate invocation never exercises (it never
# passes --fix), so without a dedicated test it would be an unpinned code
# path: a "new gate is a claim until its bug is replanted" case on the
# cases_gate_tooling pattern. The library arm (cases 7-13) is in the same
# position for a different reason: the real gate runs that arm only on
# FRESH units (since #351 checked in src/velo/lang/passes/opaque_census's
# pair), so THIS suite is the only thing that runs its REFUSALS — and its
# teeth case (8: a stale header ALONE
# must fail, naming the HEADER) pins the weakness a gate that recognises the
# pair but diffs only the `.gen.c` would have: such a gate reads a stale
# header as `fresh: 2 / 2`. (The pre-S6 gate fails case 8 too, but for a
# different reason — it re-emits the library as a module and the `.gen.c`
# mismatches — so the honest teeth plant is the header `judge` call
# replaced by `:`, not the old script.)
#
# A FAKE `velo` stands in for the real binary: a one-line shell script that
# echoes its `--emit-module <src>` argument's own content back out. This
# suite is about the DIFF/OVERWRITE/REPORT mechanics, not the emitter, so it
# needs no build and no real .velo/.gen.c pair — the throwaway corpus below
# is entirely synthetic, under mktemp, and the real modules/ tree is never
# touched or read.
set -u

self=$(cd "$(dirname "$0")" && pwd)
gate=$self/check_gen_fresh.sh
fails=0
cases=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_genfresh_selftest_XXXXXX")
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

# The fake velo: `$fake_velo --emit-module <src>` prints <src>'s own
# content. Deterministic and needs no compiler, which is exactly what this
# suite is testing AROUND (the diff/overwrite mechanics), not testing.
#
# Its `--emit-lib --emit-lib-header <hpath> <src>` arm (gitea #350 S6) models
# the three properties of the real emitter the gate's library arm leans on:
# the unit `#include`s the header by the BASENAME it was emitted under (so a
# gate that re-emitted into a temp header of a different name would see every
# library unit as stale on that line — case 7 is what catches that); the
# unit EMBEDS THE SOURCE PATH AS PASSED (the real unit's `velo__sites[]`
# fault table does — here one `/* <src arg> */` line — so a gate that passes
# anything but the bare basename from the unit's own directory makes a pair
# emitted in one clone stale in every other; cases 7 and 13 hold that, the
# committed unit below being written with the basename); and the header is
# a SECOND output derived from the same source (here: the source's lines
# prefixed `H:`), written at the path given.
fake_velo=$sandbox/fake_velo
cat >"$fake_velo" <<'EOF'
#!/bin/sh
set -eu
if [ "$1" = "--emit-module" ]; then
    cat "$2"
    exit 0
fi
if [ "$1" = "--emit-lib" ] && [ "$2" = "--emit-lib-header" ]; then
    printf '#include "%s"\n/* %s */\n' "$(basename "$3")" "$4"
    cat "$4"
    sed 's/^/H:/' "$4" >"$3"
    exit 0
fi
echo "fake_velo: unexpected args: $*" >&2
exit 2
EOF
chmod +x "$fake_velo"

# A fake velo that FAILS on a specific source (simulates a real emit error) —
# --fix must not paper over that; it is still exit 1.
fake_velo_dies=$sandbox/fake_velo_dies
cat >"$fake_velo_dies" <<'EOF'
#!/bin/sh
echo "fake_velo_dies: refusing to emit" >&2
exit 1
EOF
chmod +x "$fake_velo_dies"

mods=$sandbox/modules
mkroot() {
    rm -rf "$mods"
    mkdir -p "$mods/foo"
    printf 'hello\n' >"$mods/foo/foo.velo"
    printf 'hello\n' >"$mods/foo/foo.gen.c"
}
# A LIBRARY unit beside the module one: a `.gen.c` + `.gen.h` pair, both fresh
# with respect to the fake emitter above. The sibling `bar.gen.h` is what tells
# the gate this unit is `--emit-lib`'s (there is no list and no marker in the
# text), so the two-output arm is exercised by nothing but the files' presence.
mklib() {
    mkroot
    mkdir -p "$mods/bar"
    printf 'lib\n' >"$mods/bar/bar.velo"
    printf '#include "bar.gen.h"\n/* bar.velo */\nlib\n' >"$mods/bar/bar.gen.c"
    printf 'H:lib\n' >"$mods/bar/bar.gen.h"
}

# --- 1. a fresh unit reports fresh, exit 0, no --fix needed -----------------
mkroot
out=$(sh "$gate" "$fake_velo" "$mods" 2>&1)
rc=$?
if [ "$rc" -eq 0 ] && printf '%s' "$out" | grep -q '^generated units fresh: 1 / 1$'; then
    ok "a fresh unit reports fresh, exit 0"
else
    bad "a fresh unit reports fresh, exit 0 (rc=$rc, out=$out)"
fi

# --- 2. a stale unit is reported, exit 1, and names the ONE-LINE fix --------
mkroot
printf 'world\n' >"$mods/foo/foo.gen.c"
out=$(sh "$gate" "$fake_velo" "$mods" 2>&1)
rc=$?
chk "a stale unit is exit 1" [ "$rc" -eq 1 ]
if printf '%s' "$out" | grep -q 'STALE:'; then
    ok "...and reports STALE"
else
    bad "...and reports STALE"
fi
# THE POINT OF THIS SLICE: the failure message names the ONE COMMAND that
# fixes every stale unit found, not just a per-file diff hunk — replant by
# deleting that echo in check_gen_fresh.sh and this goes red while case 2's
# "exit 1"/"STALE" checks above stay green (they read a different line).
if printf '%s' "$out" | grep -q -- "fix all: sh $gate --fix $fake_velo $mods"; then
    ok "...and prints the one-line 'fix all' command, exact and runnable"
else
    bad "...and prints the one-line 'fix all' command, exact and runnable"
fi
chk "...and the file on disk is left untouched (no --fix given)" \
    grep -q '^world$' "$mods/foo/foo.gen.c"

# --- 3. --fix REGENERATES it, reports the change, and exits 0 ---------------
out=$(sh "$gate" --fix "$fake_velo" "$mods" 2>&1)
rc=$?
chk "--fix exits 0 after regenerating" [ "$rc" -eq 0 ]
if printf '%s' "$out" | grep -q "REGENERATED: $mods/foo/foo.gen.c"; then
    ok "--fix reports the file it regenerated"
else
    bad "--fix reports the file it regenerated (out=$out)"
fi
chk "--fix actually overwrote the stale content" \
    grep -q '^hello$' "$mods/foo/foo.gen.c"
chk "--fix prints the regenerated/checked count" \
    sh -c "printf '%s' \"$out\" | grep -q '^generated units regenerated: 1 / 1\$'"

# --- 4. guard the guard: --fix on an ALREADY-fresh tree changes nothing and
# reports zero regenerated, not a false REGENERATED — replant by dropping the
# `diff -u ... continue` short-circuit and this goes red.
mkroot
before=$(md5sum "$mods/foo/foo.gen.c" | cut -d' ' -f1)
out=$(sh "$gate" --fix "$fake_velo" "$mods" 2>&1)
rc=$?
after=$(md5sum "$mods/foo/foo.gen.c" | cut -d' ' -f1)
if [ "$rc" -eq 0 ] && [ "$before" = "$after" ] &&
    ! printf '%s' "$out" | grep -q 'REGENERATED'; then
    ok "--fix on an already-fresh tree touches nothing and reports 0"
else
    bad "--fix on an already-fresh tree touches nothing and reports 0"
fi

# --- 5. a real emit failure is still exit 1, --fix or not — --fix must not
# paper over the class that isn't an ordinary stale diff.
mkroot
sh "$gate" "$fake_velo_dies" "$mods" >/dev/null 2>&1
chk "an emit failure is exit 1 without --fix" [ $? -eq 1 ]
sh "$gate" --fix "$fake_velo_dies" "$mods" >/dev/null 2>&1
chk "an emit failure is exit 1 WITH --fix too (not silently 'fixed')" \
    [ $? -eq 1 ]

# --- 6. usage: --fix must appear before the binary/dirs, and --fix alone
# (no binary/dirs) is still a usage error, not a crash.
sh "$gate" --fix >/dev/null 2>&1
chk "--fix with nothing else is a usage error (exit 2)" [ $? -eq 2 ]

# --- 7. a fresh LIBRARY unit (a .gen.c + .gen.h pair) beside the module one
# reports 2 / 2 fresh, exit 0 — the pair is ONE unit. This also pins that the
# gate re-emits the header under the checked-in BASENAME: the fake unit
# `#include`s `bar.gen.h`, so a temp header named anything else would make
# the unit read as stale here (gitea #350 S6).
mklib
out=$(sh "$gate" "$fake_velo" "$mods" 2>&1)
rc=$?
if [ "$rc" -eq 0 ] && printf '%s' "$out" | grep -q '^generated units fresh: 2 / 2$'; then
    ok "a fresh library pair beside a module unit reports 2 / 2, exit 0"
else
    bad "a fresh library pair beside a module unit reports 2 / 2, exit 0 (rc=$rc, out=$out)"
fi

# --- 8. THE TEETH OF THE SLICE: a stale HEADER ALONE must fail. The unit
# matches its source byte for byte; only the second output has drifted. A
# gate that re-emits only the .gen.c (the pre-S6 script, or one that reads a
# library unit as a module unit) reports this tree fresh.
mklib
printf 'H:old\n' >"$mods/bar/bar.gen.h"
out=$(sh "$gate" "$fake_velo" "$mods" 2>&1)
rc=$?
chk "a stale header alone is exit 1" [ "$rc" -eq 1 ]
if printf '%s' "$out" | grep -q "^STALE: $mods/bar/bar.gen.h no longer matches"; then
    ok "...and names the HEADER as the stale file"
else
    bad "...and names the HEADER as the stale file (out=$out)"
fi
if printf '%s' "$out" | grep -q "^STALE: $mods/bar/bar.gen.c"; then
    bad "...and does NOT report the fresh .gen.c beside it as stale"
else
    ok "...and does NOT report the fresh .gen.c beside it as stale"
fi
# The per-unit fix line must spell the LIBRARY emit — `cd` into the unit's
# directory and bare basenames, the one spelling every clone agrees on —
# because `--emit-module` would refuse this source outright and an absolute
# path would bake this sandbox's path into the unit.
if printf '%s' "$out" | grep -q -- "fix: cd $mods/bar && $fake_velo --emit-lib --emit-lib-header bar.gen.h bar.velo > bar.gen.c\$"; then
    ok "...and the fix line spells the cd-and-basenames --emit-lib command"
else
    bad "...and the fix line spells the cd-and-basenames --emit-lib command (out=$out)"
fi
chk "...and the fix line is printed ONCE for the unit" \
    sh -c "[ \$(printf '%s\n' \"$out\" | grep -c -- '  fix: ') -eq 1 ]"
chk "...and the stale header is left untouched (no --fix given)" \
    grep -q '^H:old$' "$mods/bar/bar.gen.h"

# --- 9. a stale .gen.c alone in a library unit is exit 1 and names the unit,
# not the header — the two outputs are judged separately.
mklib
printf '#include "bar.gen.h"\n/* bar.velo */\nold\n' >"$mods/bar/bar.gen.c"
out=$(sh "$gate" "$fake_velo" "$mods" 2>&1)
rc=$?
chk "a stale library .gen.c alone is exit 1" [ "$rc" -eq 1 ]
if printf '%s' "$out" | grep -q "^STALE: $mods/bar/bar.gen.c no longer matches" &&
    ! printf '%s' "$out" | grep -q "^STALE: $mods/bar/bar.gen.h"; then
    ok "...and names the .gen.c, not the fresh header"
else
    bad "...and names the .gen.c, not the fresh header (out=$out)"
fi

# --- 10. --fix repairs BOTH halves of a library unit when both are stale,
# reports each file, counts the pair as ONE regenerated unit, and a second
# run is clean.
mklib
printf '#include "bar.gen.h"\n/* bar.velo */\nold\n' >"$mods/bar/bar.gen.c"
printf 'H:old\n' >"$mods/bar/bar.gen.h"
out=$(sh "$gate" --fix "$fake_velo" "$mods" 2>&1)
rc=$?
chk "--fix on a doubly stale library unit exits 0" [ "$rc" -eq 0 ]
if printf '%s' "$out" | grep -q "REGENERATED: $mods/bar/bar.gen.c" &&
    printf '%s' "$out" | grep -q "REGENERATED: $mods/bar/bar.gen.h"; then
    ok "--fix reports both the unit and the header"
else
    bad "--fix reports both the unit and the header (out=$out)"
fi
chk "--fix rewrote the unit" grep -q '^lib$' "$mods/bar/bar.gen.c"
chk "--fix rewrote the header" grep -q '^H:lib$' "$mods/bar/bar.gen.h"
chk "--fix counts the pair as one unit (regenerated 1 / 2)" \
    sh -c "printf '%s' \"$out\" | grep -q '^generated units regenerated: 1 / 2\$'"
sh "$gate" "$fake_velo" "$mods" >/dev/null 2>&1
chk "...and the tree is fresh afterwards" [ $? -eq 0 ]

# --- 11. --fix with ONLY the header stale rewrites the header and leaves the
# fresh .gen.c byte-identical — it writes exactly the files that differ.
mklib
printf 'H:old\n' >"$mods/bar/bar.gen.h"
before=$(md5sum "$mods/bar/bar.gen.c" | cut -d' ' -f1)
out=$(sh "$gate" --fix "$fake_velo" "$mods" 2>&1)
rc=$?
after=$(md5sum "$mods/bar/bar.gen.c" | cut -d' ' -f1)
if [ "$rc" -eq 0 ] && [ "$before" = "$after" ] &&
    grep -q '^H:lib$' "$mods/bar/bar.gen.h" &&
    ! printf '%s' "$out" | grep -q "REGENERATED: $mods/bar/bar.gen.c"; then
    ok "--fix with only the header stale rewrites the header and not the unit"
else
    bad "--fix with only the header stale rewrites the header and not the unit (out=$out)"
fi

# --- 12. a .gen.h with no .gen.c twin is a file nothing can regenerate:
# exit 2, the same class as a .gen.c with no .velo — not a silent skip.
mklib
rm "$mods/bar/bar.gen.c"
out=$(sh "$gate" "$fake_velo" "$mods" 2>&1)
rc=$?
if [ "$rc" -eq 2 ] && printf '%s' "$out" | grep -q "bar.gen.h has no unit"; then
    ok "an orphan .gen.h (no .gen.c twin) is exit 2 and named"
else
    bad "an orphan .gen.h (no .gen.c twin) is exit 2 and named (rc=$rc, out=$out)"
fi

# --- 13. THE CLONE-INDEPENDENCE PIN (review finding, S6): a library unit
# embeds its source path as passed, so the gate must hand the emitter the
# bare basename from the unit's own directory whatever spelling the gate
# itself was given. The committed unit says `/* bar.velo */`; case 7 gated
# through the ABSOLUTE sandbox path and must read fresh, and this one gates
# the same tree through a RELATIVE directory from a different cwd and must
# read the same. Replant by passing `$src` to the emitter instead of
# `cd`-ing: case 7 reads `/* /abs/.../bar.velo */` and this one
# `/* modules/bar/bar.velo */`, both stale.
mklib
out=$(cd "$sandbox" && sh "$gate" "$fake_velo" modules 2>&1)
rc=$?
if [ "$rc" -eq 0 ] && printf '%s' "$out" | grep -q '^generated units fresh: 2 / 2$'; then
    ok "a library pair gated through a RELATIVE dir reads fresh like the absolute one"
else
    bad "a library pair gated through a RELATIVE dir reads fresh like the absolute one (rc=$rc, out=$out)"
fi
# ...and with a RELATIVE velo binary too: the gate must absolutise it before
# the cd, or the emit fails inside the unit's directory.
out=$(cd "$sandbox" && sh "$gate" ./fake_velo modules 2>&1)
rc=$?
chk "...and with a relative velo path (absolutised before the cd)" [ "$rc" -eq 0 ]

printf '\ncheck_gen_fresh_selftest: %d cases, %d failed\n' "$cases" "$fails"
[ "$fails" -eq 0 ] || exit 1
