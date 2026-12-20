#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/check_api_documented.sh. Registered as the ctest case
# `api_documented_tooling`.
#
# A NEW GATE IS A CLAIM UNTIL ITS BUG IS REPLANTED (this project's own rule
# for a new guard): each case below builds a THROWAWAY <root>/src/velo/lang/
# stdlib corpus under mktemp and points the gate at it, so the suite never
# depends on — or disturbs — the real stdlib. Case 2 is the mandatory teeth
# proof: remove one docstring, the gate must fail and name that exact
# declaration.
set -u

self=$(cd "$(dirname "$0")" && pwd)
gate=$self/check_api_documented.sh
fails=0
cases=0

sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_api_doc_gate_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT

mkroot() {
    root=$sandbox/$1
    rm -rf "$root"
    mkdir -p "$root/src/velo/lang/stdlib"
    echo "$root"
}

check() {
    cases=$((cases + 1))
    if [ "$2" = "$3" ]; then
        printf 'ok   %s (rc=%s)\n' "$1" "$2"
    else
        printf 'FAIL %s: rc=%s want %s\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}

# 1. A fully documented module passes: a bodied task's own docstring, a
#    body-less @native row with a `#` comment directly above it, and a
#    module-private `_helper` needing neither.
root=$(mkroot clean)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

# Doubles x.
@native[module="demo", name="dbl"]
task dbl(x: int) -> int

task triple(x: int) -> int:
    """Triples x."""
    return x * 3

task _helper(x: int) -> int:
    return x
EOF
sh "$gate" "$root" >/dev/null 2>&1
check "fully documented module passes" "$?" 0

# 2. THE MANDATORY TEETH PROOF: remove the `#` comment above a body-less
#    @native row. The gate must fail, and must name that exact file:line and
#    declaration — not merely fail.
root=$(mkroot undocumented)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

@native[module="demo", name="dbl"]
task dbl(x: int) -> int
EOF
out=$(sh "$gate" "$root" 2>&1 || true)
rc=1
case $out in
*"demo.velo:4: task dbl"*) rc=0 ;;
esac
check "undocumented body-less row fails, naming file:line and name" "$rc" 0
sh "$gate" "$root" >/dev/null 2>&1
check "undocumented body-less row exits 1" "$?" 1

# 3. Restoring the comment makes the SAME corpus pass again — proves the
#    failure in case 2 was really about the missing docstring and not some
#    other defect in the throwaway fixture.
root=$(mkroot restored)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

# Doubles x.
@native[module="demo", name="dbl"]
task dbl(x: int) -> int
EOF
sh "$gate" "$root" >/dev/null 2>&1
check "restoring the comment passes again" "$?" 0

# 4. An undocumented BODIED task (no leading """ statement) fails too — the
#    two "documented" shapes are both enforced, not just the body-less one.
root=$(mkroot bodied)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

task triple(x: int) -> int:
    return x * 3
EOF
out=$(sh "$gate" "$root" 2>&1 || true)
rc=1
case $out in
*"demo.velo:3: task triple"*) rc=0 ;;
esac
check "undocumented bodied task fails, naming it" "$rc" 0

# 5. A module-PRIVATE declaration (leading `_`, naming.md #27) is EXEMPT even
#    with no docstring at all — this gate is about the PUBLIC surface only.
#    (Beside a documented public row, so the corpus is not ENTIRELY private —
#    that trips the "no public declarations" loud guard, cases 8-9, which is
#    a different property.)
root=$(mkroot private)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

# Doubles x.
@native[module="demo", name="dbl"]
task dbl(x: int) -> int

@native[module="demo", name="dbl_raw"]
task _dbl(x: int) -> int
EOF
sh "$gate" "$root" >/dev/null 2>&1
check "a leading-underscore declaration is exempt" "$?" 0

# 6. A MULTI-LINE decorator: the `#` comment sits above the decorator's
#    OPENING line, with the decorator's own continuation line between the
#    comment and the declaration. The gate must still credit it, since some
#    real @extern rows (pq.velo) spell their keys across two lines.
root=$(mkroot multiline)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

# Doubles x, taking the two attribute keys across two lines.
@extern[header="<demo.h>", name="demo_dbl",
        lib="demo"]
task dbl(x: int) -> int
EOF
sh "$gate" "$root" >/dev/null 2>&1
check "a multi-line decorator still finds the comment above it" "$?" 0

# 6b. A multi-line SIGNATURE (a wrapped parameter list spanning several
#     lines before the ":") is still recognized as BODIED, and its own
#     triple-quoted docstring still counts -- gitea #122's `datasets.velo`
#     `read_delimited`/`train_test_split`/`copy_row` are exactly this shape,
#     the first PUBLIC stdlib declarations to need it (a wrapped signature's
#     first line never ends in ":"). THE MANDATORY
#     TEETH PROOF: dropping the docstring must still fail, naming the task
#     at its own FIRST line (not the line the ":" is actually on).
root=$(mkroot multiline_sig)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

task wrapped(x: int, y: int,
             z: int) -> int:
    """Sums three."""
    return x + y + z
EOF
sh "$gate" "$root" >/dev/null 2>&1
check "a multi-line signature's own docstring still counts" "$?" 0

cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

task wrapped(x: int, y: int,
             z: int) -> int:
    return x + y + z
EOF
out=$(sh "$gate" "$root" 2>&1 || true)
rc=1
case $out in
*"demo.velo:3: task wrapped"*) rc=0 ;;
esac
check "a multi-line signature without a docstring still fails, naming it" \
    "$rc" 0

# 7. AN "error struct" is a struct, and is held to the same rule.
root=$(mkroot errstruct)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

error struct DemoError:
    msg: str
EOF
out=$(sh "$gate" "$root" 2>&1 || true)
rc=1
case $out in
*"demo.velo:3: struct DemoError"*) rc=0 ;;
esac
check "an undocumented 'error struct' fails, naming it as a struct" "$rc" 0

# 8-9. THE LOUD GUARDS: a missing stdlib directory, and one present but empty
# of any public declaration, both exit 2 rather than silently reporting
# "0 / 0" and passing — the cases_registered lesson, re-applied here.
root=$(mkroot nostdlib)
rm -rf "$root/src/velo/lang/stdlib"
out=$(sh "$gate" "$root" 2>&1 || true)
rc=1
case $out in
*"no stdlib directory"*) rc=0 ;;
esac
check "missing stdlib directory names itself" "$rc" 0

root=$(mkroot noneed)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module, with nothing else in it."""
EOF
out=$(sh "$gate" "$root" 2>&1 || true)
rc=1
case $out in
*"no public declarations found"*) rc=0 ;;
esac
check "a corpus with no public declarations fails loudly" "$rc" 0

# 10. A BLOCK-LESS `type X = A | B` must not borrow the docstring of the
#     declaration BELOW it (the signature window used to stop at that next
#     declaration's ":" and credit its block). Teeth: with the old awk this
#     corpus passed.
root=$(mkroot typeborrow)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

type Shape = Circle | Square

struct Circle:
    """A circle."""
    r: int

struct Square:
    """A square."""
    s: int
EOF
out=$(sh "$gate" "$root" 2>&1 || true)
rc=1
case $out in
*"demo.velo:3: type Shape"*) rc=0 ;;
esac
check "an undocumented type alias fails and does not borrow the next block" "$rc" 0

# 11. ...and a `#` comment directly above the alias documents it.
root=$(mkroot typecomment)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

# One of the two shapes.
type Shape = Circle | Square

struct Circle:
    """A circle."""
    r: int

struct Square:
    """A square."""
    s: int
EOF
sh "$gate" "$root" >/dev/null 2>&1
check "a commented type alias passes" "$?" 0

# 12. A PROTOCOL is a declaration the gate must see. Teeth: with the old awk
#     (no `protocol` in its match) this corpus passed.
root=$(mkroot protocol)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

protocol Shape:
    def area(self) -> int
EOF
out=$(sh "$gate" "$root" 2>&1 || true)
rc=1
case $out in
*"demo.velo:3: protocol Shape"*) rc=0 ;;
esac
check "an undocumented protocol fails, naming it" "$rc" 0

# 13. ...and a docstring documents it.
root=$(mkroot protocoldoc)
cat >"$root/src/velo/lang/stdlib/demo.velo" <<'EOF'
"""demo module."""

protocol Shape:
    """Something with an area."""
    def area(self) -> int
EOF
sh "$gate" "$root" >/dev/null 2>&1
check "a protocol with a docstring passes" "$?" 0

printf '\napi_documented_selftest: %d/%d passed\n' "$((cases - fails))" "$cases"
[ "$fails" -eq 0 ] || exit 1
exit 0
