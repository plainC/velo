#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# `velo --shell` at a terminal, a whole session replayed on a pseudo-terminal
# (tools/shell_session.py): the sh subset, a foreground program reading the
# terminal, Ctrl-C at the prompt and during a program, no slice overrun at a
# waiting prompt, `help` and `exit 4`. One line per row, so a failure names the
# line. The Windows twin is test_shell_console (a real console).
#
# Usage: shell_session.sh <repo-root> <velo>   (absolute paths)
root=$1
velo=$2
[ $# -eq 2 ] || { echo "usage: shell_session.sh <repo-root> <velo>" >&2; exit 2; }
command -v python3 >/dev/null 2>&1 || { echo "shell_session: no python3, skipping"; exit 77; }
. "$root/tools/memcap.sh"
velo_memcap_guard_binary "$velo" || exit 2
. "$root/tools/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_shell_session_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/cwd" || exit 2
velo_memcap_run_capped "$tmp/rc" 4194304 300 \
    "python3 '$root/tools/shell_session.py' '$tmp/cwd' '$velo' >'$tmp/out' 2>&1" || true
cat "$tmp/out"
if [ "$VELO_MEMCAP_RC" -ne 0 ]; then
    echo "shell_session: FAIL (exit $VELO_MEMCAP_RC)" >&2
    exit 1
fi
echo "shell_session: ok"
