#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# gi_bind.sh — generate a velo module from a GObject-Introspection
# typelib (gitea #35 slice 2; the design is docs/gi-binder.md's).
#
#     tools/gi_bind.sh <Namespace> <version> <header> <lib> [name ...] \
#         > bindings.velo
#
# A thin runner for tools/gi_bind.velo: resolves the velo binary
# (VELO_BIN overrides build/src/velo) and adds --quiet --quiet-result —
# without the latter the CLI prints main's return value as a trailing
# line and CORRUPTS the generated module (measured; the reason this
# wrapper exists). Everything else, including the admission rules and
# the printed skip reasons, is the .velo tool's.
#
# Exit codes are the tool's: 0 = module printed; 1 = the typelib did
# not load (the message is in the OUTPUT as a # comment — check before
# trusting a redirect); 2 = usage / no binary.
#
# A full-namespace walk can log a cooperative-watchdog WARN to stderr
# (one long slice over the ~50 ms budget) — harmless, and it never
# reaches a `>` redirect of the module.

set -eu

if ! root=$(git -C "$(dirname "$0")" rev-parse --show-toplevel 2>/dev/null)
then
    echo "gi_bind: not inside a git worktree" >&2
    exit 2
fi
velo=${VELO_BIN:-$root/build/src/velo}
[ -x "$velo" ] || { echo "gi_bind: no velo binary at $velo" >&2; exit 2; }

exec "$velo" --quiet --quiet-result "$root/tools/gi_bind.velo" "$@"
