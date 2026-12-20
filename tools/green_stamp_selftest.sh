#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for scripts/green-stamp.sh (gitea #401 A): the stamp is
# PATH-INDEPENDENT yet still STRICT. Builds two throwaway git trees at
# different absolute paths with identical content and a CMakeCache that
# embeds each tree's own path, and asserts:
#   1. same content + options at two paths  -> SAME stamp
#   2. a changed CMake option               -> DIFFERENT stamp (replant)
#   3. a changed compiler path              -> DIFFERENT stamp (replant)
#   4. a changed (untracked) source file               -> DIFFERENT stamp
#   5. a path OUTSIDE the tree that differs -> DIFFERENT stamp (only the
#      tree's own prefixes are normalised, not every path)
#   6. --docs-only (gitea #1253) binds HEAD: the same bits on another HEAD
#      (a `git reset --soft` past a code commit) -> DIFFERENT stamp, and it
#      never equals the full stamp of the same bits
#   7. a symlink, to a directory or a file, is hashed by its text: the stamp
#      is made, and retargeting the link changes it
# Runs in a mktemp sandbox under the scratch root; never touches the repo.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
src=$here/../scripts/green-stamp.sh
. "$here/scratch_root.sh"
sandbox=$(mktemp -d "${VELO_SCRATCH:-/var/tmp}/green-stamp-selftest.XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
fail=0

mk() { # dir
    mkdir -p "$1/scripts" "$1/build"
    cp "$src" "$1/scripts/green-stamp.sh"
    printf 'int main(void){return 0;}\n' >"$1/a.c"
    printf "build/\n" >"$1/.gitignore"
    (cd "$1" && git init -q .)
    mkcache "$1" Debug /usr/bin/cc ON /opt/other
}
mkcache() { # dir type cc opt outside
    cat >"$1/build/CMakeCache.txt" <<CACHE
# For build in directory: $1/build
CMAKE_BUILD_TYPE:STRING=$2
CMAKE_C_COMPILER:FILEPATH=$3
CMAKE_CACHEFILE_DIR:INTERNAL=$1/build
CMAKE_HOME_DIRECTORY:INTERNAL=$1
velo_SOURCE_DIR:STATIC=$1
VELO_TENSOR_ACCEL:BOOL=$4
SOME_LIB:FILEPATH=$5/libx.so
CACHE
}
stamp() { (cd "$1" && sh scripts/green-stamp.sh build); }
check() { # name test-command...
    name=$1
    shift
    if "$@"; then echo "ok   $name"; else echo "FAIL $name"; fail=1; fi
}

mk "$sandbox/one"
mk "$sandbox/two/deeper"
s1=$(stamp "$sandbox/one")
s2=$(stamp "$sandbox/two/deeper")
check "same content+options at two paths: same stamp" [ "$s1" = "$s2" ]

mkcache "$sandbox/two/deeper" Debug /usr/bin/cc OFF /opt/other
s3=$(stamp "$sandbox/two/deeper")
check "changed CMake option: different stamp" [ "$s1" != "$s3" ]

mkcache "$sandbox/two/deeper" Debug /usr/bin/clang ON /opt/other
s4=$(stamp "$sandbox/two/deeper")
check "changed compiler: different stamp" [ "$s1" != "$s4" ]

mkcache "$sandbox/two/deeper" Release /usr/bin/cc ON /opt/other
s5=$(stamp "$sandbox/two/deeper")
check "changed build type: different stamp" [ "$s1" != "$s5" ]

mkcache "$sandbox/two/deeper" Debug /usr/bin/cc ON /opt/elsewhere
s6=$(stamp "$sandbox/two/deeper")
check "changed out-of-tree path: different stamp" [ "$s1" != "$s6" ]

mkcache "$sandbox/two/deeper" Debug /usr/bin/cc ON /opt/other
printf 'int main(void){return 1;}\n' >"$sandbox/two/deeper/a.c"
s7=$(stamp "$sandbox/two/deeper")
check "changed (untracked) source file: different stamp" [ "$s1" != "$s7" ]

# 7. A symlink is hashed by its text, never followed: a link to a directory
# stamps, and retargeting a link changes the stamp.
mkdir -p "$sandbox/two/deeper/dir"
printf 'x\n' >"$sandbox/two/deeper/dir/f"
ln -s dir "$sandbox/two/deeper/dirlink"
ln -s a.c "$sandbox/two/deeper/filelink"
s8=$(stamp "$sandbox/two/deeper") && rc=0 || rc=$?
check "a symlink to a directory: the stamp is made" test "$rc" -eq 0 -a -n "$s8"
rm "$sandbox/two/deeper/filelink"
ln -s dir/f "$sandbox/two/deeper/filelink"
s9=$(stamp "$sandbox/two/deeper")
check "a retargeted symlink: different stamp" [ "$s8" != "$s9" ]
rm -rf "$sandbox/two/deeper/dir" "$sandbox/two/deeper/dirlink" \
    "$sandbox/two/deeper/filelink"

# An unreadable cache must FAIL the script, never hash to the empty-string
# constant (root can read mode 000, so skip there).
if [ "$(id -u)" -ne 0 ]; then
    mkcache "$sandbox/two/deeper" Debug /usr/bin/cc ON /opt/other
    chmod 000 "$sandbox/two/deeper/build/CMakeCache.txt"
    out=$(stamp "$sandbox/two/deeper" 2>/dev/null) && rc=0 || rc=$?
    chmod 644 "$sandbox/two/deeper/build/CMakeCache.txt"
    check "unreadable cache: nonzero exit, no stamp" \
        test "$rc" -ne 0 -a -z "$out"
fi

# 8. The worktree permission bits are part of the stamp, through either stat
# dialect, and a stat that fails fails the script.
m=$sandbox/two/deeper
sm0=$(stamp "$m")
chmod +x "$m/a.c"
sm1=$(stamp "$m")
chmod -x "$m/a.c"
check "a chmod: different stamp" [ "$sm0" != "$sm1" ]
shim=$sandbox/shim
mkdir -p "$shim"
cat >"$shim/stat" <<'SHIM'
#!/bin/sh
exit 1
SHIM
chmod +x "$shim/stat"
out=$(PATH="$shim:$PATH" stamp "$m" 2>/dev/null) && rc=0 || rc=$?
check "a failing stat: nonzero exit, no stamp" test "$rc" -ne 0 -a -z "$out"
real=$(command -v stat)
cat >"$shim/stat" <<SHIM
#!/bin/sh
# BSD dialect: no -c; -f '%Lp %N' is GNU's -c '%a %n'.
if [ "\$1" = -c ]; then exit 1; fi
if [ "\$1" = -f ]; then shift; shift; exec "$real" -c '%a %n' "\$@"; fi
exit 1
SHIM
out=$(PATH="$shim:$PATH" stamp "$m" 2>/dev/null) && rc=0 || rc=$?
check "BSD stat dialect: the same stamp" test "$rc" -eq 0 -a "$out" = "$sm0"

# 6. The docs-tier stamp is bound to HEAD.
d=$sandbox/one
(cd "$d" && git add -A && git -c user.email=t@t -c user.name=t commit -q -m c0)
(cd "$d" && printf 'int f(void);\n' >b.c && git add b.c &&
    git -c user.email=t@t -c user.name=t commit -q -m c1)
sd1=$(cd "$d" && sh scripts/green-stamp.sh --docs-only build)
sf1=$(stamp "$d")
check "--docs-only names HEAD" sh -c "printf '%s' '$sd1' | grep -q \" docs-only-head=$(cd "$d" && git rev-parse HEAD)\$\""
check "--docs-only differs from the full stamp" [ "$sd1" != "$sf1" ]
(cd "$d" && git reset -q --soft HEAD~1)
sd2=$(cd "$d" && sh scripts/green-stamp.sh --docs-only build)
sf2=$(stamp "$d")
check "same bits, full stamp: unchanged by a soft reset" [ "$sf1" = "$sf2" ]
check "same bits, another HEAD: different docs-only stamp" [ "$sd1" != "$sd2" ]

exit $fail
