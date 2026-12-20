#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of check_velosh_shellcheck.sh, over a planted shellcheck, so the
# gate's verdicts are proven on a box that has none.
here=$(dirname "$0")
dir=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velosh_gate.XXXXXX") || exit 1
trap 'rm -rf "$dir"' EXIT
mkdir -p "$dir/tests"
echo 'echo hi' > "$dir/tests/a.velosh"
fail=0
expect() { # <want-status> <label> <tool>
    VELO_SHELLCHECK=$3 sh "$here/check_velosh_shellcheck.sh" "$dir" \
        >/dev/null 2>&1
    got=$?
    if [ "$got" -ne "$1" ]; then
        echo "velosh_shellcheck_tooling: $2: status $got, want $1" >&2
        fail=1
    fi
}
printf '#!/bin/sh\nexit 0\n' > "$dir/clean"
printf '#!/bin/sh\nexit 1\n' > "$dir/dirty"
chmod +x "$dir/clean" "$dir/dirty"
expect 0 "a clean tree passes" "$dir/clean"
expect 1 "a finding fails" "$dir/dirty"
expect 77 "no tool skips" "$dir/absent"
rm "$dir/tests/a.velosh"
expect 1 "no scripts fails" "$dir/clean"
[ "$fail" -eq 0 ] && echo "velosh_shellcheck_tooling: ok"
exit "$fail"
