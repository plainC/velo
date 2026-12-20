#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The nests at the parser's budget on a 1 MB `ulimit -s`, with an ASan velo:
# the compiler's largest frames on the smallest stack the rows pin
# (run_small_stack_walker_tests, tests/system/systest/nesting.py).
#
# SKIPS (exit 77) without build-asan/ or a cage (cgroup scope, or macOS's
# footprint cage): an instrumented binary may not sit under `ulimit -v`
# (RLIMIT_AS makes malloc fail, not a kill). A missing or stale build stamp is
# refused (exit 1) even on a box with no cage.
set -eu

root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
asan=${VELO_ASAN_BUILD:-"$root/build-asan"}
velo=$asan/src/velo

if [ ! -x "$velo" ]; then
    echo "small_stack_asan: SKIP -- no instrumented velo at $velo"
    exit 77
fi

# A binary built from another tree certifies old code: refuse it
# before asking for a cage, so a box without one still refuses.
rc=0
sh "$root/tools/build_stamp.sh" check asan || rc=$?
if [ "$rc" -ne 0 ] && [ "$rc" -ne 77 ]; then
    exit 1
fi

. "$root/tools/memcap.sh"
if ! velo_memcap_have_cage; then
    echo "small_stack_asan: SKIP -- no cage for an ASan binary"
    exit 77
fi

velo_memcap_guard_binary "$velo"

rcdir=$(mktemp -d)
trap 'rm -rf "$rcdir"' EXIT
cd "$root/tests/system"
cat >"$rcdir/run.py" <<'PY_EOF'
import sys
sys.path.insert(0, ".")
from systest import nesting
sys.exit(nesting.run_small_stack_walker_tests(sys.argv[1], sanitized=True))
PY_EOF
rc=0
velo_memcap_run_capped "$rcdir/rc" $((8 * 1024 * 1024)) 900 \
    "python3 '$rcdir/run.py' '$velo'" || rc=$?
exit "$rc"
