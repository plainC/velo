#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/tidy_affected.py (the full ladder's affected-TU tidy),
# ctest case `tidy_affected_tooling`. A throwaway repo with two TUs and a
# header, a hand-written compile database and real -MD depfiles:
#   - a finding planted ONLY in the header is reached through the TU that
#     includes it (an unchanged line of that TU is where it would hide from a
#     changed-lines run), and the TU that does not include it is not tidied
#   - a .c change tidies its own TU only
#   - a .clang-tidy / CMakeLists.txt change never widens the plan to the
#     whole tree (only the nightly tidies it): alone it tidies nothing, beside
#     a .c change only that TU, and the reason names the config file
#   - a missing depfile makes that TU affected, not the whole tree
#   - only an uncomputable diff answers mode=full (the caller's diff-scoped
#     fallback)
#   - a docs-only diff tidies nothing
#   - a lane clone with a stale origin/master plans against the upstream's
#     master, and its FETCH_HEAD is left alone
# Teeth: drop bench/ or tests/bench/ from SCOPE, make depfile_deps return
# nothing, drop the CONFIG note, restore the whole-tree answer for a config
# change, or skip the origin refresh.
#
# Usage: tidy_affected_selftest.sh <repo-root>
[ $# -eq 1 ] || { echo "usage: tidy_affected_selftest.sh <repo-root>" >&2; exit 2; }
tool=$1/tools/tidy_affected.py
for c in python3 git cc run-clang-tidy clang-tidy; do
    command -v "$c" >/dev/null 2>&1 || {
        echo "tidy_affected_selftest: SKIP: no $c" >&2
        exit 77
    }
done
. "$1/tools/scratch_root.sh"
sb=$(mktemp -d "$VELO_SCRATCH/velo_tidy_affected_XXXXXX") || exit 2
trap 'rm -rf "$sb" "$sb.lane"' EXIT
fails=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1" >&2; fails=$((fails + 1)); }
expect() { # name text-haystack pattern
    if printf '%s\n' "$2" | grep -q -- "$3"; then ok "$1"; else bad "$1: '$3' not in: $2"; fi
}
refute() {
    if printf '%s\n' "$2" | grep -q -- "$3"; then bad "$1: '$3' in: $2"; else ok "$1"; fi
}

cd "$sb" || exit 2
git init -q -b master .
git config user.email t@t
git config user.name t
mkdir -p src/velo bench tests/bench build docs
cat >.clang-tidy <<'T'
Checks: '-*,bugprone-sizeof-expression'
WarningsAsErrors: '*'
HeaderFilterRegex: '.*'
T
printf 'static inline int n(int *p)\n{\n    return (int)(sizeof(int[4]) / sizeof(*p));\n}\n' >src/velo/h.h
printf '#include "h.h"\nint a(int v)\n{\n    return n(&v);\n}\n' >src/velo/a.c
printf 'int b(int v)\n{\n    return v;\n}\n' >src/velo/b.c
printf 'notes\n' >docs/n.md
printf 'int c(int v)\n{\n    return v;\n}\n' >bench/c.c
printf 'int d(int v)\n{\n    return v;\n}\n' >tests/bench/d.c
real=$(pwd -P)
: >build/compile_commands.json
printf '[' >build/compile_commands.json
sep=""
for f in a b; do
    (cd build && cc -I"$real/src/velo" -MD -MF "$f.o.d" -o "$f.o" -c "$real/src/velo/$f.c") || exit 2
    printf '%s{"directory":"%s/build","file":"%s/src/velo/%s.c","command":"cc -I%s/src/velo -MD -MF %s.o.d -o %s.o -c %s/src/velo/%s.c"}' \
        "$sep" "$real" "$real" "$f" "$real" "$f" "$f" "$real" "$f" >>build/compile_commands.json
    sep=","
done
# a bench TU (a -DVELO_BUILD_BENCH=ON database lists it)
(cd build && cc -MD -MF c.o.d -o c.o -c "$real/bench/c.c") || exit 2
printf ',{"directory":"%s/build","file":"%s/bench/c.c","command":"cc -MD -MF c.o.d -o c.o -c %s/bench/c.c"}' \
    "$real" "$real" "$real" >>build/compile_commands.json
(cd build && cc -MD -MF d.o.d -o d.o -c "$real/tests/bench/d.c") || exit 2
printf ',{"directory":"%s/build","file":"%s/tests/bench/d.c","command":"cc -MD -MF d.o.d -o d.o -c %s/tests/bench/d.c"}' \
    "$real" "$real" "$real" >>build/compile_commands.json
printf ']\n' >>build/compile_commands.json
printf 'build/\n' >.gitignore
git add -A
git commit -q -m base

plan() { python3 "$tool" plan build "${1:-HEAD}" 2>&1; }

p=$(plan)
expect "clean tree: mode none" "$p" '^mode=none'

# Planted finding, header only.
printf 'static inline int n(int *p)\n{\n    return (int)(sizeof(p) / sizeof(*p));\n}\n' >src/velo/h.h
p=$(plan)
expect "header change: affected" "$p" '^mode=affected'
expect "header change: only the including TU" "$p" '^affected=1$'
expect "header change: a.c named" "$p" 'a\\.c'
refute "header change: b.c not named" "$p" 'b\\.c'
out=$(RUN_CLANG_TIDY=run-clang-tidy python3 "$tool" run build HEAD 1 2>&1)
expect "header-only finding is reported" "$out" 'bugprone-sizeof-expression'
git checkout -q src/velo/h.h
printf '// x\n' >>src/velo/a.c
out=$(python3 "$tool" run build HEAD 1 2>&1)
expect "clean affected TU: tidied" "$out" 'for 1 files out of 4'
refute "clean affected TU: no warning" "$out" 'warning:'
git checkout -q src/velo/a.c

# A non-C file a TU includes (an X-macro .spec) wakes that TU.
printf 'row\n' >src/velo/rows.spec
printf '#include "h.h"\nint a(int v)\n{\n    return n(&v);\n}\n#include "rows.spec"\n' >src/velo/a.c
(cd build && cc -I"$real/src/velo" -MD -MF a.o.d -o a.o -c "$real/src/velo/a.c" 2>/dev/null)
git add -A
git commit -q -m spec
printf 'row2\n' >>src/velo/rows.spec
p=$(plan)
expect ".spec change: affected" "$p" '^affected=1$'
git checkout -q src/velo/rows.spec

# A database spelled through a symlink: the filter must still select the TU.
ln -s "$real" "$sb.link"
sed "s#$real#$sb.link#g" build/compile_commands.json >build/cc.sym
mkdir build_sym
cp build/cc.sym build_sym/compile_commands.json
printf '// x\n' >>src/velo/b.c
out=$(python3 "$tool" run build_sym HEAD 1 2>&1)
expect "symlinked database: TU selected" "$out" 'for 1 files out of'
git checkout -q src/velo/b.c
rm -f "$sb.link"

# A .c change tidies its own TU.
printf '// x\n' >>src/velo/b.c
p=$(plan)
expect "b.c change: one TU" "$p" '^affected=1$'
expect "b.c change: b.c" "$p" 'b\\.c'
refute "b.c change: not a.c" "$p" 'a\\.c'
git checkout -q src/velo/b.c

# A bench TU is in scope: its change is tidied, and the total counts it.
printf '// x\n' >>bench/c.c
p=$(plan)
expect "bench change: one TU" "$p" '^affected=1$'
expect "bench change: c.c named" "$p" 'bench/c\\.c'
expect "bench change: bench counts in the total" "$p" '^total=4$'
git checkout -q bench/c.c
printf '// x\n' >>tests/bench/d.c
p=$(plan)
expect "tests/bench change: one TU" "$p" '^affected=1$'
expect "tests/bench change: d.c named" "$p" 'tests/bench/d\\.c'
expect "tests/bench change: counted in the total" "$p" '^total=4$'
git checkout -q tests/bench/d.c

# A config change never means the whole tree outside the nightly.
for f in .clang-tidy CMakeLists.txt cmake/x.cmake; do
    mkdir -p "$(dirname "$f")"
    printf '# x\n' >>"$f"
    p=$(plan)
    expect "$f change alone: nothing tidied" "$p" '^mode=none'
    expect "$f change alone: named for the nightly" "$p" "^note=$f changed: its whole-tree effect is the nightly's"
    printf '// x\n' >>src/velo/b.c
    p=$(plan)
    expect "$f + b.c change: only b.c" "$p" '^affected=1$'
    refute "$f + b.c change: never full" "$p" '^mode=full'
    git checkout -q src/velo/b.c
    git checkout -q "$f" 2>/dev/null || rm -f "$f"
done
printf '// x\n' >>src/velo/b.c
mv build/a.o.d build/a.o.d.gone
p=$(plan)
expect "missing depfile: that TU affected" "$p" '^affected=2$'
refute "missing depfile: never full" "$p" '^mode=full'
mv build/a.o.d.gone build/a.o.d
git checkout -q src/velo/b.c
p=$(plan no-such-rev)
expect "uncomputable diff: mode full (diff-scoped fallback)" "$p" '^mode=full'

# Docs only.
printf 'more\n' >>docs/n.md
p=$(plan)
expect "docs-only: none" "$p" '^mode=none'
git checkout -q docs/n.md

# A lane copy: a clone whose origin is this LOCAL repository, moved forward
# through FETCH_HEAD, which leaves its origin/master stale. The default base
# must be the upstream's master, not the stale ref, or every commit landed
# since the clone counts as the lane's diff.
git clone -q "$sb" "$sb.lane" || exit 2
printf 'landed\n' >>docs/n.md
git commit -q -am landed
up=$(git rev-parse HEAD)
(cd "$sb.lane" && git fetch -q "$sb" master && git merge -q --ff-only FETCH_HEAD) || exit 2
# a lane's own FETCH_HEAD (its rebase / cherry-pick handle) must survive
held=$(git -C "$sb.lane" rev-parse HEAD~1)
printf '%s\n' "$held" >"$sb.lane/.git/FETCH_HEAD"
p=$(cd "$sb.lane" && env -u VELO_LAND_BASE python3 "$tool" plan build - 2>&1)
expect "lane copy: base is the upstream's master" "$p" "^base=$up\$"
expect "lane copy: a landed commit is not the lane's diff" "$p" '^reason=the diff is empty'
expect "lane copy: FETCH_HEAD left as the lane set it" \
    "$(git -C "$sb.lane" rev-parse -q --verify FETCH_HEAD)" "^$held\$"

[ "$fails" = 0 ] || { echo "tidy_affected_selftest: $fails FAILED" >&2; exit 1; }
echo "tidy_affected_selftest: all ok"
