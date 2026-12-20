#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/landq.sh's stale-velo refusal (gitea #1718), ctest case
# `landq_launcher_tooling`: in a sandbox tree with a stub velo, a velo newer
# than the front-end sources builds and runs the launcher; a source (a
# stdlib .velo or a lang .c) newer than the velo is refused (exit 1, names
# the file, builds nothing); LANDQ_ALLOW_STALE=1 builds anyway.
set -u
self=$(cd "$(dirname "$0")" && pwd)
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_landqlaunch_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
fails=0
check() {
    if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got '$2' want '$3'" >&2; fails=$((fails + 1)); fi
}
t=$sandbox/tree
mkdir -p "$t/tools" "$t/apps-velo" "$t/src/velo/lang/stdlib" "$t/build/src"
cp "$self/landq.sh" "$self/scratch_root.sh" "$t/tools/"
echo x >"$t/apps-velo/landq.velo"
echo x >"$t/src/velo/lang/vm.c"
echo x >"$t/src/velo/lang/stdlib/subprocess.velo"
# The stub velo "emits" a program that prints its arguments.
cat >"$t/build/src/velo" <<'STUB'
#!/bin/sh
[ "$1" = --emit-exe ] || exit 2
printf '#!/bin/sh\necho launched "$@"\n' >"$3"
chmod +x "$3"
STUB
chmod +x "$t/build/src/velo"
export VELO_SCRATCH=$sandbox/scratch LANDQ_BIN=$sandbox/bin
unset LANDQ_ALLOW_STALE
touch -t 202601010000 "$t/apps-velo/landq.velo" "$t/src/velo/lang/vm.c" \
    "$t/src/velo/lang/stdlib/subprocess.velo"
touch -t 202601020000 "$t/build/src/velo"
run() { (cd "$sandbox" && sh "$t/tools/landq.sh" "$@" 2>"$sandbox/err"); }

out=$(run list); rc=$?
check "fresh velo builds and runs" "$rc:$out" "0:launched list"

rm -f "$LANDQ_BIN/landq"
touch -t 202601030000 "$t/src/velo/lang/stdlib/subprocess.velo"
out=$(run list); rc=$?
check "stale vs stdlib: refused" "$rc:$out" "1:"
grep -q 'subprocess.velo' "$sandbox/err" && grep -q 'rebuild' "$sandbox/err"
check "message names the file" "$?" "0"
[ ! -e "$LANDQ_BIN/landq" ]
check "nothing built" "$?" "0"

touch -t 202601010000 "$t/src/velo/lang/stdlib/subprocess.velo"
touch -t 202601030000 "$t/src/velo/lang/vm.c"
out=$(run list); rc=$?
check "stale vs lang .c: refused" "$rc:$out" "1:"

out=$(LANDQ_ALLOW_STALE=1 run list); rc=$?
check "override builds anyway" "$rc:$out" "0:launched list"

touch -t 202601040000 "$t/build/src/velo"
rm -f "$LANDQ_BIN/landq"
out=$(run list); rc=$?
check "rebuilt velo builds again" "$rc:$out" "0:launched list"

# A stdlib source touched without a content change: the build stamps itself
# (velo is not relinked), and the stamp, not the binary, is the reference.
rm -f "$LANDQ_BIN/landq"
touch -t 202601050000 "$t/src/velo/lang/stdlib/subprocess.velo"
out=$(run list); rc=$?
check "stdlib newer than velo, no stamp: refused" "$rc:$out" "1:"
: >"$t/build/src/velo_stdlib.stamp"
touch -t 202601060000 "$t/build/src/velo_stdlib.stamp"
out=$(run list); rc=$?
check "stdlib older than the build stamp: builds" "$rc:$out" "0:launched list"
rm -f "$LANDQ_BIN/landq"
touch -t 202601070000 "$t/src/velo/lang/stdlib/subprocess.velo"
out=$(run list); rc=$?
check "stdlib newer than the stamp: refused" "$rc:$out" "1:"

[ "$fails" -eq 0 ] || exit 1
echo "landq_launcher_selftest: all rows pass"
