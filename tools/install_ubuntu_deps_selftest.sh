#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/install_ubuntu_deps.sh. Registered as the ctest case
# `install_ubuntu_deps_tooling`. Never runs apt and creates nothing: every
# case uses --list or --dry-run, or a PATH with no apt-get. POSIX sh only, so
# it passes on a box without apt-get too (the Mac), where the script under
# test refuses (the last case).
set -u

self=$(cd "$(dirname "$0")" && pwd)
tool=$self/install_ubuntu_deps.sh
fails=0
cases=0

check() { # check <name> <got> <want>
    cases=$((cases + 1))
    if [ "$2" = "$3" ]; then
        printf 'ok   %s\n' "$1"
    else
        printf 'FAIL %s: got [%s] want [%s]\n' "$1" "$2" "$3" >&2
        fails=$((fails + 1))
    fi
}

has() { # has <word> <list>: how many times <word> is in the list
    printf '%s\n' "$2" | tr ' ' '\n' | grep -c "^$1\$"
}

all=$(sh "$tool" --list)

check "default groups" \
    "$(printf '%s\n' "$all" | cut -d: -f1 | tr '\n' ' ')" \
    "core lint cage sanitizer libs tools win wine "

dups=$(printf '%s\n' "$all" | cut -d: -f2 | tr ' ' '\n' | sed '/^$/d' |
    sort | uniq -d | tr '\n' ' ')
check "no package in two groups" "$dups" ""

want=$(printf '%s\n' "$all" | cut -d: -f2 | tr '\n' ' ' | tr -s ' ' |
    sed 's/^ //; s/ $//')
got=$(sh "$tool" --dry-run)
check "dry-run command" "$got" "apt-get install -y $want"
check "dry-run is one line" "$(printf '%s\n' "$got" | wc -l | tr -d ' ')" "1"

for p in clang-format clang-tidy clang-tools cmake python3 python3-numpy systemd \
    dbus-user-session libffi-dev libssl-dev libopenblas-dev \
    gcc-mingw-w64-x86-64 libicu-dev gir1.2-glib-2.0; do
    check "names $p" "$(has "$p" "$want")" "1"
done

check "--without-wine drops wine64" \
    "$(has wine64 "$(sh "$tool" --without-wine --dry-run)")" "0"
min=$(sh "$tool" --minimal --dry-run)
check "--minimal has no wine64" "$(has wine64 "$min")" "0"
check "--minimal has no libs" "$(has libffi-dev "$min")" "0"
check "--minimal --with-wine adds wine64" \
    "$(has wine64 "$(sh "$tool" --minimal --with-wine --dry-run)")" "1"
sub=0
for p in $(printf '%s\n' "$min" | sed 's/^apt-get install -y //'); do
    [ "$(has "$p" "$want")" = 1 ] || sub=1
done
check "--minimal is a subset of the default" "$sub" "0"

unwired=""
# shellcheck disable=SC2013
for v in $(sed -n 's/^\([a-z]*\)_pkgs=.*/\1/p' "$tool"); do
    grep -q "$v) echo \$${v}_pkgs" "$tool" || unwired="$unwired $v"
done
check "every group variable is selectable" "$unwired" ""

sh "$tool" --nope >/dev/null 2>&1
check "unknown option" "$?" "2"

# No apt-get reachable: a polite refusal, rc 1. The script uses only shell
# builtins up to the refusal, so an empty PATH is enough (and no "not found").
msg=$(PATH=/nonexistent /bin/sh "$tool" 2>&1)
rc=$?
check "no apt-get: refuses (rc)" "$rc" "1"
case $msg in
*"not found"*) check "no apt-get: no external tool needed" "[$msg]" "clean" ;;
*"no apt-get here"*) check "no apt-get: says why" ok ok ;;
*) check "no apt-get: says why" "[$msg]" "a refusal" ;;
esac

if [ "$fails" -ne 0 ]; then
    echo "install_ubuntu_deps_tooling: $fails of $cases case(s) FAILED" >&2
    exit 1
fi
echo "install_ubuntu_deps_tooling: all $cases cases passed"
