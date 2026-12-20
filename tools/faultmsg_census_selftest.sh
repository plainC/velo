#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/faultmsg_census_selftest.sh — the faultmsg census's own teeth
# (gitea #575): a gate is a claim until its bug is replanted.
#
# Copies the census's inputs (include/velo/lang, src/velo/lang) into a
# throwaway tree on the scratch root and checks that
#   1. the unplanted copy passes;
#   2. a NEW textless native latch (a `*velo__err = ` with no message beside
#      it, planted in a cgsock.h helper that has none allow-listed) FAILS
#      rule 4;
#   3. one more textless latch in an ALLOW-LISTED function (over its count)
#      FAILS rule 4 too;
#   4. a runtime-formatted row grown past the 111 bytes a failed future
#      carries FAILS rule 5 (gitea #612).
#
# Exit: 0 every check held, 1 a check failed, 77 no python3 (ctest SKIP).
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
command -v python3 >/dev/null 2>&1 || exit 77
. "$root/tools/scratch_root.sh" # sets + creates VELO_SCRATCH (never /tmp)
tmp=$(mktemp -d "$VELO_SCRATCH/faultmsg_selftest_XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

fresh() {
    rm -rf "$tmp/t"
    mkdir -p "$tmp/t/include/velo" "$tmp/t/src/velo"
    cp -r "$root/include/velo/lang" "$tmp/t/include/velo/"
    cp -r "$root/src/velo/lang" "$tmp/t/src/velo/"
}

fail=0
fresh
if ! sh "$root/tools/faultmsg_census.sh" "$tmp/t" >"$tmp/out" 2>&1; then
    echo "selftest: the UNPLANTED copy fails:"
    cat "$tmp/out"
    fail=1
fi

# Plant 2: sock_port's failed getsockname loses its wording.
python3 -I - "$tmp/t/include/velo/lang/cgsock.h" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = "velo_cgfault_kind(velo__err, VELO_LANG_FAULT_SOCK_PORT_FAILED);"
assert old in s, "plant site moved: update the selftest"
open(p, "w").write(s.replace(old, "*velo__err = VELO_ERROR_LANG_RUNTIME;"))
PY
if sh "$root/tools/faultmsg_census.sh" "$tmp/t" >"$tmp/out" 2>&1 ||
    ! grep -q 'textless native latch in velo_cg_sock_port' "$tmp/out"; then
    echo "selftest: a planted textless latch was NOT caught:"
    cat "$tmp/out"
    fail=1
fi

# Plant 3: a second textless latch in an allow-listed export converter.
fresh
python3 -I - "$tmp/t/src/velo/lang/codegen_export_convert.c" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = '"        *velo__err = VELO_ERROR_INVALID_ARGUMENT;\\n"'
i = s.index(old)
s = s[:i] + old + "\n" + old + s[i + len(old):]
open(p, "w").write(s)
PY
if sh "$root/tools/faultmsg_census.sh" "$tmp/t" >"$tmp/out" 2>&1 ||
    ! grep -q 'textless native latch in emit_export_in_str (2 site' "$tmp/out"; then
    echo "selftest: an over-count in an allow-listed function was NOT caught:"
    cat "$tmp/out"
    fail=1
fi

# Plant 4: the reshape row grows past the carried text.
fresh
python3 -I - "$tmp/t/include/velo/lang/faultmsg.h" <<'PY'
import sys
p = sys.argv[1]
s = open(p).read()
old = '"reshape must preserve the element count: source %lld, requested %lld"'
assert old in s, "plant site moved: update the selftest"
new = '"reshape must preserve the element count: the source holds %lld, the requested shape holds %lld"'
open(p, "w").write(s.replace(old, new))
PY
if sh "$root/tools/faultmsg_census.sh" "$tmp/t" >"$tmp/out" 2>&1 ||
    ! grep -q 'RESHAPE_COUNT_FMT: worst case' "$tmp/out"; then
    echo "selftest: an over-long runtime-formatted row was NOT caught:"
    cat "$tmp/out"
    fail=1
fi

[ "$fail" -eq 0 ] && echo "faultmsg_census_selftest: OK (4 checks)"
exit "$fail"
