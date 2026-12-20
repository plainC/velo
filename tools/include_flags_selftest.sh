#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for gitea #531 item 3: tools/perf_smoke_run.sh and tools/rss_pin.sh
# pass the program's `--include-flags` to the C compiler, as
# tools/compiler_report.sh and parity.sh do (an @extern's include= lives off
# the default path). Registered as the ctest case `include_flags_tooling`.
#
#   include_flags_selftest.sh <velo-binary> <libdir> <repo-root>
#
# A stub velo delegates everything to the real one but answers
# `--include-flags` with -DVELO_INCFLAGS_PIN=1; a stub CC logs its arguments
# and then FAILS, so the script stops at "FIXTURE ROT" before running any
# program (nothing allocates here). The log must hold the flag.
# SKIPS (77) when neither script can run here.
set -u

velo=${1:?usage: include_flags_selftest.sh <velo> <libdir> <repo-root>}
libdir=${2:?}
root=${3:?}
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_incflags_selftest_XXXXXX")
trap 'rm -rf "$tmp"' EXIT

cat >"$tmp/stubvelo" <<EOS
#!/bin/sh
case "\$1" in
--include-flags) echo -DVELO_INCFLAGS_PIN=1 ;;
*) exec "$velo" "\$@" ;;
esac
EOS
cat >"$tmp/stubcc" <<EOS
#!/bin/sh
echo "\$@" >>"$tmp/cc.log"
exit 1
EOS
chmod +x "$tmp/stubvelo" "$tmp/stubcc"

fails=0
ran=0
pin() {
    # $1 = label, rest = the script command line
    label=$1
    shift
    : >"$tmp/cc.log"
    rc=0
    CC="$tmp/stubcc" timeout 120 "$@" >"$tmp/out" 2>&1 || rc=$?
    if [ "$rc" -eq 77 ]; then
        echo "skip - $label (script skipped itself)"
        return
    fi
    ran=$((ran + 1))
    if head -c 1048576 "$tmp/cc.log" | grep -q -- '-DVELO_INCFLAGS_PIN=1'; then
        echo "ok - $label passes --include-flags to the compiler"
    else
        echo "FAIL - $label did not pass --include-flags to the compiler (rc=$rc)"
        head -c 2000 "$tmp/out"
        fails=$((fails + 1))
    fi
}

pin perf_smoke_run sh "$root/tools/perf_smoke_run.sh" "$tmp/stubvelo" "$libdir" \
    "$root/examples/ack.velo"
pin rss_pin sh "$root/tools/rss_pin.sh" "$tmp/stubvelo" "$libdir" \
    "$root/tests/rss/str_loop.velo"

[ "$ran" -gt 0 ] || exit 77
[ "$fails" -eq 0 ]
