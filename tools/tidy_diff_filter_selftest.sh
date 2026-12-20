#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/tidy_diff_filter.py (the diff-scoped tidy's compile
# database filter), ctest `tidy_diff_filter_tooling`. A diff touching a .c in
# the database, a .c outside it and a .h: the outside .c is dropped and named
# in the note, the other two pass through, and a diff with nothing outside the
# database writes no note.
# Teeth: drop the skip (keep always True) and the first row fails; skip every
# .c unconditionally and the second fails.
set -u
self=$(cd "$(dirname "$0")" && pwd)
command -v python3 >/dev/null 2>&1 || exit 77
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_tidy_filter_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT INT TERM
fails=0
ok() { # ok <label> <cond-rc>
    if [ "$2" = 0 ]; then echo "ok   $1"; else
        echo "FAIL $1" >&2
        fails=$((fails + 1))
    fi
}
mkdir -p "$sandbox/repo/src" "$sandbox/repo/tools" "$sandbox/repo/build"
cd "$sandbox/repo" || exit 1
cat >build/compile_commands.json <<JSON
[{"directory": "$sandbox/repo/build", "command": "cc -c ../src/in.c",
  "file": "../src/in.c"}]
JSON
diff3() {
    for f in "$@"; do
        printf 'diff --git a/%s b/%s\n--- a/%s\n+++ b/%s\n@@ -0,0 +1 @@\n+x\n' \
            "$f" "$f" "$f" "$f"
    done
}

diff3 src/in.c tools/macos_cage.c src/in.h |
    python3 "$self/tidy_diff_filter.py" build "$sandbox/note" >"$sandbox/out"
grep -q 'macos_cage.c' "$sandbox/out"
ok "a .c outside the database is dropped" $((! $?))
grep -q 'tools/macos_cage.c' "$sandbox/note"
ok "the drop is named in the note" $?
grep -q 'skipped 1 file(s) not in the compile database' "$sandbox/note"
ok "the note counts it" $?
grep -q 'src/in.c' "$sandbox/out" && grep -q 'src/in.h' "$sandbox/out"
ok "a .c inside the database and a header still pass through" $?

rm -f "$sandbox/note"
diff3 src/in.c |
    python3 "$self/tidy_diff_filter.py" build "$sandbox/note" >"$sandbox/out"
[ ! -e "$sandbox/note" ] && grep -q 'src/in.c' "$sandbox/out"
ok "nothing outside the database: no note, diff intact" $?

# deleted .c outside the database: dropped, not named
printf 'diff --git a/src/gone.c b/src/gone.c\ndeleted file mode 100644\n--- a/src/gone.c\n+++ /dev/null\n@@ -1 +0,0 @@\n-x\n' |
    python3 "$self/tidy_diff_filter.py" build "$sandbox/note2" >"$sandbox/out"
[ ! -e "$sandbox/note2" ] && ! grep -q gone.c "$sandbox/out"
ok "a deleted .c is dropped without being named" $?

# an unreadable database fails OPEN with a note
diff3 src/in.c tools/macos_cage.c |
    python3 "$self/tidy_diff_filter.py" nonesuch "$sandbox/note3" >"$sandbox/out"
grep -q macos_cage.c "$sandbox/out" && grep -q 'filter unavailable' "$sandbox/note3"
ok "a missing database passes the diff through and says so" $?

# a non-UTF-8 byte in a changed line: the diff passes through byte for byte
# (a filter crash would hand the linter nothing and pass the gate)
{ diff3 src/in.c; printf 'diff --git a/src/l.h b/src/l.h\n--- a/src/l.h\n+++ b/src/l.h\n@@ -0,0 +1 @@\n+caf\351\n'; } >"$sandbox/in8"
python3 "$self/tidy_diff_filter.py" build "$sandbox/note4" <"$sandbox/in8" >"$sandbox/out8"
cmp -s "$sandbox/in8" "$sandbox/out8"
ok "a non-UTF-8 byte passes through untouched" $?

[ "$fails" -eq 0 ] || { echo "tidy_diff_filter_selftest: $fails failure(s)" >&2; exit 1; }
echo "tidy_diff_filter_selftest: all rows pass"
