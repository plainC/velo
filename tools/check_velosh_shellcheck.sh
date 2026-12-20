#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# VELOSH SHELLCHECK GATE (gitea #10). The shell's goal is the scripts shellcheck
# accepts, so every checked-in `.velosh` is held to it as POSIX sh, at warning
# severity: `--severity=warning` lets a line after `exit` stand, which a fixture
# needs. Skips 77 without shellcheck.
#
# Usage: check_velosh_shellcheck.sh <repo-root>
# $VELO_SHELLCHECK names the binary, which is how the self-test plants one.
root=${1:-.}
tool=${VELO_SHELLCHECK:-shellcheck}
if ! command -v "$tool" >/dev/null 2>&1; then
    echo "velosh_shellcheck: SKIP: no $tool on PATH" >&2
    exit 77
fi
# Every script git tracks or has staged, wherever it lives, so a new fixture is
# held to it once added; a tree that is no git work tree (the self-test's) is
# searched instead.
if git -C "$root" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    files=$(git -C "$root" ls-files --cached '*.velosh' | sed "s|^|$root/|" | sort)
else
    files=$(find "$root" -name '*.velosh' | sort)
fi
if [ -z "$files" ]; then
    echo "velosh_shellcheck: no .velosh under $root: wrong root?" >&2
    exit 1
fi
failed=0
count=0
for f in $files; do
    count=$((count + 1))
    "$tool" --shell=sh --severity=warning "$f" || failed=1
done
if [ "$failed" -ne 0 ]; then
    echo "velosh_shellcheck: FAIL" >&2
    exit 1
fi
echo "velosh_shellcheck: $count scripts clean"
