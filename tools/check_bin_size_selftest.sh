#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The verdicts of tools/check_bin_size.sh (ctest `bin_size_tooling`) over a
# throwaway root and a fake velo whose --emit-exe copies a fixed ELF (the
# host's `true`) to its -o: pass, over the ceiling, the lower-the-row hint,
# no row for the build type, a malformed ceiling, a row with no reason, an
# unknown build type, a missing program, an instrumented tree, a second row
# over its ceiling, an emit that must run with CC and VELO_CC unset, from
# the root with the program named from there, and a program whose loadable
# bytes hold the tree's absolute path.
#
# Usage: check_bin_size_selftest.sh <repo-root>
# Skips 77 where the gate itself would (not Linux x86_64, no GNU size and strings).
set -eu

root=${1:?usage: check_bin_size_selftest.sh <repo-root>}
[ "$(uname -sm)" = "Linux x86_64" ] || {
    echo "bin_size_tooling: SKIP (not Linux x86_64)"
    exit 77
}
{ size --version 2>/dev/null | grep -q GNU &&
    strings --version 2>/dev/null | grep -q GNU; } || {
    echo "bin_size_tooling: SKIP (no GNU size and strings)"
    exit 77
}
elf=
for f in /usr/bin/true /bin/true; do
    [ -n "$elf" ] || [ ! -x "$f" ] || elf=$f
done
[ -n "$elf" ] || {
    echo "bin_size_tooling: SKIP (no true executable)"
    exit 77
}

. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/bin_size_tooling.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

fake=$tmp/root
mkdir -p "$fake/tools" "$fake/examples"
cp "$root/tools/check_bin_size.sh" "$root/tools/memcap.sh" \
    "$root/tools/scratch_root.sh" "$fake/tools/"
: >"$fake/examples/p.velo"
cat >"$tmp/velo" <<VELO
#!/bin/sh
cat >/dev/null
[ -z "\${CC:-}\${VELO_CC:-}" ] || exit 4
[ -f examples/p.velo ] || exit 6
for a in "\$@"; do
    case \$a in /*.velo) exit 7 ;; esac
done
while [ \$# -gt 0 ]; do
    if [ "\$1" = -o ]; then
        cp "\${FAKE_ELF:-$elf}" "\$2"
        exit 0
    fi
    shift
done
exit 3
VELO
chmod +x "$tmp/velo"
bytes=$(size "$elf" | awk 'NR == 2 { print $1 + $2 }')

fails=0
# expect <label> <want-rc> <stderr-or-stdout-regex> <build-type> [<c-flags>]
expect() {
    rc=0
    sh "$fake/tools/check_bin_size.sh" "$tmp/velo" "$fake" "$4" "${5:-}" \
        >"$tmp/out" 2>&1 || rc=$?
    if [ "$rc" -eq "$2" ] && grep -Eq -e "$3" "$tmp/out"; then
        printf 'ok   %s\n' "$1"
    else
        printf 'FAIL %s (rc %s, want %s)\n' "$1" "$rc" "$2"
        sed 's/^/      /' "$tmp/out"
        fails=$((fails + 1))
    fi
}
rows() {
    printf '%s\n' "# a comment" "$@" >"$fake/tools/bin_size_allow.txt"
}

rows "examples/p.velo Debug $bytes fits exactly"
expect "a program at its ceiling passes" 0 "$bytes <= $bytes" Debug
rows "examples/p.velo Debug $((bytes - 1)) one byte short"
expect "one byte over the ceiling fails" 1 "FAIL: .*over its ceiling" Debug
rows "examples/p.velo Debug $((bytes * 2)) far too generous"
expect "far under the ceiling hints to lower it" 0 "lower the row" Debug
rows "examples/p.velo Debug $bytes fits exactly"
expect "no row for the build type skips" 77 "SKIP \\(no row" Release
expect "no build type skips" 77 "SKIP \\(no CMAKE_BUILD_TYPE" ""
expect "an instrumented tree skips" 77 "SKIP \\(an instrumented" Debug \
    "-g -fsanitize=address"
rows "examples/p.velo Debug lots no integer"
expect "a malformed ceiling is unusable" 2 "malformed row" Debug
rows "examples/p.velo Debug $bytes"
expect "a row with no reason is unusable" 2 "has no reason" Debug
rows "examples/p.velo debug $bytes lower-case type"
expect "an unknown build type is unusable" 2 "names no CMake build type" Debug
rows "examples/p.velo Debug $bytes fits exactly" \
    "examples/p.velo Debug $((bytes - 1)) the second row, one byte short"
expect "every row is judged: a second row over its ceiling fails" 1 \
    "FAIL: .*over its ceiling $((bytes - 1))" Debug
rows "examples/p.velo Debug $bytes fits exactly"
CC=/nonexistent/cc VELO_CC=/nonexistent/cc expect \
    "the emit runs with CC and VELO_CC unset" 0 "$bytes <= " Debug
rows "examples/gone.velo Debug $bytes no such program"
expect "a missing program fails" 1 "missing program" Debug
# The fake velo exits 6 unless run from the root and 7 on an absolute
# program path: the cases above pass only when the emit names it from there.
if command -v cc >/dev/null 2>&1; then
    printf '%s\n' "const char p[] = \"$fake/src/x.c\";" \
        'int main(void) { return p[0] == 0; }' >"$tmp/p.c"
    cc -o "$tmp/pathelf" "$tmp/p.c"
    rows "examples/p.velo Debug 100000000 generous"
    FAKE_ELF=$tmp/pathelf expect "the tree's absolute path in a program fails" \
        1 "FAIL: .*absolute path" Debug
else
    echo "skip the tree's absolute path in a program (no cc)"
fi

[ "$fails" -eq 0 ] || {
    echo "bin_size_tooling: $fails case(s) failed" >&2
    exit 1
}
echo "bin_size_tooling: all cases passed"
