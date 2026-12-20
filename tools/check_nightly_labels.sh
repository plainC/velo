#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The ctest label `nightly` is exactly tools/nightly_set.txt (ctest case
# `nightly_labels`; gitea #962).
#
# The nightly set is the checks with 0 catches in their last 300 runs and a
# mean over 30 s (`tools/ladder_stats.sh nightly-set` prints it); the checked-in
# list is what CMake labels and what tools/ladder_paths.tsv's `nightly-*` rows
# wake by path. This gate fails when
#   - a ctest case carries the label that the list does not name, or the list
#     names a registered case that lacks it;
#   - a `# pin: <name>` line (a manual pin) names a case the list does not;
#   - a `# mac: <name>` line (a case the Mac nightly carries) names a case
#     the list does not;
#   - a `# base: <name> <reason>` line (a check kept always-on on purpose)
#     names a case the list also names, or gives no reason;
#   - a `# smoke: <name> <reason>` line (a same-slice regression pin) names a
#     listed case or gives no reason;
#   - a `# base:` or `# smoke:` line names a case this configuration does not
#     register (a stale line; on Linux, the reference configuration; a note
#     elsewhere, where some cases are not registered);
#   - a NEW ctest case (registered by the work tree, not by its base) is not
#     placed in the list (tools/check_new_cases.sh, SMOKE-1);
#   - a name of tools/weekly_set.txt (the weekly set) is not a listed name;
#   - a `nightly-*` row of the path table names a case outside the list, or a
#     listed case no row names (a row with `-` globs, `nightly-win`, says on
#     purpose that its cases run only in tools/nightly.sh).
# It also PRINTS (never fails on) the drift against the live stats:
# names `nightly-set` prints that the list lacks (a `# base:` name is not
# drift), and listed names it no longer prints, so the list is refreshed by
# hand from data, not kept by memory.
#
# Usage: check_nightly_labels.sh <repo-root> <build-dir>
set -eu
[ $# -eq 2 ] || { echo "usage: check_nightly_labels.sh <repo-root> <build-dir>" >&2; exit 2; }
root=$1
build=$2
list=$root/tools/nightly_set.txt
[ -f "$list" ] || { echo "check_nightly_labels: no $list" >&2; exit 1; }
want=$(grep -vE '^[[:space:]]*(#|$)' "$list" | sort -u)
all=$(ctest --test-dir "$build" -N | sed -n 's/^ *Test *#[0-9]*: //p' | sort -u)
labelled=$(ctest --test-dir "$build" -N -L '^nightly$' -FA . | sed -n 's/^ *Test *#[0-9]*: //p' | sort -u)
status=0
for n in $want; do
    if printf '%s\n' "$all" | grep -qx "$n"; then
        if ! printf '%s\n' "$labelled" | grep -qx "$n"; then
            echo "check_nightly_labels: $n is in tools/nightly_set.txt but not labelled nightly" >&2
            status=1
        fi
    else
        echo "check_nightly_labels: note: $n is listed but not registered in this configuration"
    fi
done
for n in $labelled; do
    if ! printf '%s\n' "$want" | grep -qx "$n"; then
        echo "check_nightly_labels: $n is labelled nightly but not in tools/nightly_set.txt" >&2
        status=1
    fi
done
# every listed case is woken by some nightly-* row, and every row names listed cases
set -f
rows=$(sh "$root/tools/ladder_paths.sh" --table "$root/tools/ladder_paths.tsv" \
    --list-regexes | awk '$1 ~ /^nightly-/ { print $2 }')
for n in $want; do
    hit=0
    for re in $rows; do
        if printf '%s\n' "$n" | grep -qE "$re"; then hit=1; break; fi
    done
    if [ "$hit" = "0" ]; then
        echo "check_nightly_labels: $n has no nightly-* row in tools/ladder_paths.tsv" >&2
        status=1
    fi
done
for re in $rows; do
    for n in $(printf '%s\n' "$all" | grep -E "$re" || true); do
        if ! printf '%s\n' "$want" | grep -qx "$n"; then
            echo "check_nightly_labels: a nightly-* row matches $n, which is not in tools/nightly_set.txt" >&2
            status=1
        fi
    done
done
# every `# pin:` names a listed case
pins=$(sed -n 's/^# pin: *\([^ ]*\).*/\1/p' "$list" | sort -u)
for n in $pins; do
    if ! printf '%s\n' "$want" | grep -qx "$n"; then
        echo "check_nightly_labels: pin $n is not a listed name" >&2
        status=1
    fi
done
# every `# mac:` names a listed case
macs=$(sed -n 's/^# mac: *\([^ ]*\).*/\1/p' "$list" | sort -u)
for n in $macs; do
    if ! printf '%s\n' "$want" | grep -qx "$n"; then
        echo "check_nightly_labels: mac $n is not a listed name" >&2
        status=1
    fi
done
# every `# base:` names a case the list does not
bases=$(sed -n 's/^# base: *\([^ ]*\).*/\1/p' "$list" | sort -u)
for n in $bases; do
    if printf '%s\n' "$want" | grep -qx "$n"; then
        echo "check_nightly_labels: base $n is also a listed name" >&2
        status=1
    fi
    if ! grep -qE "^# base: *$n +[^ ]" "$list"; then
        echo "check_nightly_labels: base $n has no reason" >&2
        status=1
    fi
done
# SMOKE-1 (gitea #1950): the `# smoke:` lines of a NEW-case regression pin.
smokes=$(sed -n 's/^# smoke: *\([^ ]*\).*/\1/p' "$list" | sort -u)
for n in $smokes; do
    if printf '%s\n' "$want" | grep -qx "$n"; then
        echo "check_nightly_labels: smoke $n is also a listed name" >&2
        status=1
    fi
    if ! grep -qE "^# smoke: *$n +[^ ]" "$list"; then
        echo "check_nightly_labels: smoke $n has no reason" >&2
        status=1
    fi
done
# a `# base:` or `# smoke:` line names a registered case
for n in $bases $smokes; do
    printf '%s\n' "$all" | grep -qx "$n" && continue
    if [ "$(uname -s)" = Linux ]; then
        echo "check_nightly_labels: $n (a # base: or # smoke: line) is no registered case: drop or rename the line" >&2
        status=1
    else
        echo "check_nightly_labels: note: $n (a # base: or # smoke: line) is not registered in this configuration"
    fi
done
# SMOKE-1: every NEW case is placed in the list
sh "$(dirname -- "$0")/check_new_cases.sh" "$root" "$list" || status=1
# every name of tools/weekly_set.txt is a listed name (DEC-SMOKE-7)
weekly=$root/tools/weekly_set.txt
if [ -f "$weekly" ]; then
    for n in $(grep -vE '^[[:space:]]*(#|$)' "$weekly" | sort -u); do
        if ! printf '%s\n' "$want" | grep -qx "$n"; then
            echo "check_nightly_labels: weekly $n is not a listed name" >&2
            status=1
        fi
    done
fi
# drift against the stats (informational); a pin or a base is not drift
if [ -z "${VELO_NIGHTLY_NO_STATS:-}" ] && printed=$(sh "$root/tools/ladder_stats.sh" nightly-set --names --list "$list" 2>/dev/null); then
    printed=$(printf '%s\n%s\n' "$printed" "$pins" | grep -v '^$' | sort -u)
    for n in $printed; do
        printf '%s\n' "$bases" | grep -qx "$n" && continue
        printf '%s\n' "$all" | grep -qx "$n" || continue # a stale name in the stats
        printf '%s\n' "$want" | grep -qx "$n" ||
            echo "check_nightly_labels: drift: nightly-set prints $n, not in the list"
    done
    for n in $want; do
        printf '%s\n' "$printed" | grep -qx "$n" ||
            echo "check_nightly_labels: drift: $n is listed, nightly-set no longer prints it"
    done
fi
[ "$status" -eq 0 ] && echo "check_nightly_labels: the nightly label is the $(printf '%s\n' "$want" | wc -l)-case list"
exit "$status"
