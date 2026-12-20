#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Turn the ladder's deferred-test ERE (tools/ladder_paths.sh's exclude regexes,
# joined) into a `ctest -E` argument CMake can compile, and prove it.
#
#     tools/ctest_exclude.sh [--as-is] <build-dir> <ere>
#
# CMake's regex engine takes at most 31 groups (measured on ctest 4.2.3; older
# CMake may allow fewer); a longer regex fails to
# compile and ctest then SILENTLY applies no filter at all (it runs every
# test, the nightly set included). The joined row regexes overflow that for an
# ordinary diff. So the ERE is matched here, by grep, against the names of
# `ctest -N`, and the result is a group-free `^name$|...` list of names.
# Before printing it, `ctest -N -E` checks with CMake's own engine that no
# matched name would still run.
#
# A fixture's setup or cleanup test that a running test requires is never
# excluded (see below), so -E never leaves a requirer without its setup.
#
# Output: the `ctest -E` argument on stdout (empty when the ERE matches no
# test), then exit 0. Exit 1, with the reason on stderr: ctest -N failed or
# listed no test, a deferred test would still run, or a base test would be
# dropped (the argument CMake would apply is not the one planned). Exit 2:
# usage.
#
# --as-is hands CMake the ERE itself instead of the name list: the check alone,
# which is how the selftest shows that the joined regex is refused.
set -u

asis=0
if [ "${1:-}" = "--as-is" ]; then
    asis=1
    shift
fi
[ $# -eq 2 ] || {
    echo "usage: ctest_exclude.sh [--as-is] <build-dir> <ere>" >&2
    exit 2
}
bdir=$1
ere=$2

names=$(ctest --test-dir "$bdir" -N 2>/dev/null) || {
    echo "ctest_exclude: ctest -N failed in $bdir" >&2
    exit 1
}
names=$(printf '%s\n' "$names" | sed -n 's/^ *Test *#[0-9]*: //p')
[ -n "$names" ] || {
    echo "ctest_exclude: ctest -N in $bdir listed no tests" >&2
    exit 1
}
[ -n "$ere" ] || exit 0
excl=$(printf '%s\n' "$names" | grep -E -- "$ere" || true)
[ -n "$excl" ] || exit 0

# A FIXTURE'S SETUP RUNS WITH ITS REQUIRER. ctest re-adds a required fixture's
# setup and cleanup tests to a -R or -L subset, but NOT to one cut by -E
# (measured on ctest 4.2.3): the requirer then reads whatever an earlier run
# left behind.
# So the setup and cleanup tests of every fixture a running test requires
# leave the exclude list, transitively, each named on stderr.
if [ "$asis" = "0" ]; then
    graph=$(ctest --test-dir "$bdir" --show-only=json-v1 2>/dev/null) || {
        echo "ctest_exclude: ctest --show-only=json-v1 failed in $bdir" >&2
        exit 1
    }
    excl=$(printf '%s' "$graph" | EXCL=$excl python3 -I -c '
import json, os, sys
try:
    tests = json.load(sys.stdin)["tests"]
except (ValueError, KeyError) as e:
    sys.exit("ctest_exclude: no test graph from ctest --show-only: %s" % e)
props = {t["name"]: {q["name"]: q["value"] for q in t.get("properties", [])}
         for t in tests}
excl = [n for n in os.environ["EXCL"].split("\n") if n]
out = set(excl)
todo = [n for n in props if n not in out]
while todo:
    n = todo.pop()
    for f in props[n].get("FIXTURES_REQUIRED", []):
        for s, p in props.items():
            if s in out and (f in p.get("FIXTURES_SETUP", []) or
                             f in p.get("FIXTURES_CLEANUP", [])):
                out.discard(s)
                todo.append(s)
                print("ctest_exclude: keeps %s, fixture %s of %s" % (s, f, n),
                      file=sys.stderr)
for n in excl:
    if n in out:
        print(n)
') || exit 1
    [ -n "$excl" ] || exit 0
fi

if [ "$asis" = "1" ]; then
    re=$ere
else
    re=$(printf '%s\n' "$excl" | sed 's/[][\.*^$+?(){}|]/\\&/g; s/^/^/; s/$/$/' |
        paste -sd'|' -)
fi

# CMake's verdict on the regex it will actually be given.
left=$(ctest --test-dir "$bdir" -N -E "$re" 2>/dev/null) || {
    echo "ctest_exclude: ctest -N -E failed in $bdir" >&2
    exit 1
}
left=$(printf '%s\n' "$left" | sed -n 's/^ *Test *#[0-9]*: //p')
still=$(printf '%s\n' "$left" | EXCL=$excl awk '
    BEGIN { n = split(ENVIRON["EXCL"], a, "\n"); for (i = 1; i <= n; i++) want[a[i]] = 1 }
    $0 in want')
if [ -n "$still" ]; then
    echo "ctest_exclude: $(printf '%s\n' "$still" | grep -c .) deferred test(s) would still run (CMake rejected or misread the exclude regex):" >&2
    printf '%s\n' "$still" | sed 's/^/  /' >&2
    exit 1
fi
# and no base test was dropped with them
nl=$(printf '%s\n' "$left" | grep -c .)
nn=$(printf '%s\n' "$names" | grep -c .)
ne=$(printf '%s\n' "$excl" | grep -c .)
if [ "$nl" -ne $((nn - ne)) ]; then
    echo "ctest_exclude: the exclude regex leaves $nl of $nn tests, planned $((nn - ne))" >&2
    exit 1
fi
printf '%s\n' "$re"
