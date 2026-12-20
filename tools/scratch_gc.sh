#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Prune stale repo copies out of the scratch root.
#
# Usage:
#     tools/scratch_gc.sh          # remove copies untouched for 24h+
#     tools/scratch_gc.sh 2        # ...for 2h+
#     tools/scratch_gc.sh 0        # remove ALL of them — INCLUDING copies a
#                                  # teeth.sh or a reviewer is using RIGHT NOW
#     tools/scratch_gc.sh -n 24    # dry run: list what would go
#     tools/scratch_gc.sh 24 -n    # (either order)
#
# teeth.sh cleans up after itself (an EXIT trap), but a HAND-MADE copy — the
# reviewer's, the gate-lifting throwaway, the neutered build — has no owner
# and no trap, and nothing else reclaims it. Fifteen of those accumulated to
# 2.3 GB before anyone looked. This is the reclaim step; run it when a slice
# ends, or from cron.
#
# ONLY directories that look like a Velo repo copy are touched (they must
# contain BOTH CMakeLists.txt and src/velo) — so a scratch root shared with
# notes, logs, or a fixture directory does not lose them. Stray verify.sh
# logs are swept too; /var/tmp is aged by systemd-tmpfiles at 30 days, so
# nothing else here reclaims them in useful time.
#
# gitea #247: `velowine-*` wine prefixes (tools/win_system_tests.sh,
# win_unit_tests.sh — ~100 MB each, one per build dir that has ever run
# either gate) and their `win_system_tests-*`/`win_unit_tests-*` per-run
# logs/`.rc` files (plus the `.rc.oom`/`.rc.end` memcap sidecars) are aged
# the same way — a prefix by the newest mtime ANYWHERE inside it (the same
# repo-copy rule: a gate running RIGHT NOW is still touching files under
# `drive_c/`, so this is never a running gate's prefix even under the
# default threshold), a log/`.rc`/sidecar set by its own mtime plus the PID
# embedded in its name (the verify-log idiom below) so a gate still writing
# one is never swept out from under it.
set -eu

dry=0
hours=""
for arg in "$@"; do
    case $arg in
    -n) dry=1 ;;
    -*)
        echo "scratch_gc: unknown option '$arg'" >&2
        exit 2
        ;;
    *)
        if [ -n "$hours" ]; then
            echo "scratch_gc: give at most one age argument" >&2
            exit 2
        fi
        hours=$arg
        ;;
    esac
done
hours=${hours:-24}

# VALIDATE, do not coerce. `[ "$hours" -gt 0 ]` returns 2 on a non-integer,
# and as an `if` condition that reads as FALSE — which is the hours=0
# "remove everything" branch. So `scratch_gc.sh --help` or a typo'd `24h`
# would silently wipe live copies, exit 0, with only a stray `[: Illegal
# number` line as the tell. The unparseable case must be the CONSERVATIVE
# one, so refuse outright.
case $hours in
'' | *[!0-9]*)
    echo "scratch_gc: hours must be a non-negative integer (got '$hours')" >&2
    exit 2
    ;;
esac

# Resolve the helper relative to THIS SCRIPT, not the cwd: the header
# advertises cron, and from cron's cwd `git rev-parse` fails, leaving an
# empty prefix and a confusing abort on `/tools/scratch_root.sh`.
. "$(dirname "$0")/scratch_root.sh"

freed=0
found=0
for d in "$VELO_SCRATCH"/*; do
    [ -d "$d" ] || continue
    # A symlink passes -d and the shape test below, but rm -rf would only
    # unlink the link while the report claims the copy was removed. Skip it
    # rather than print something untrue.
    [ ! -L "$d" ] || continue
    # The repo-copy shape test. A directory failing it is somebody's data.
    [ -f "$d/CMakeLists.txt" ] && [ -d "$d/src/velo" ] || continue
    # Age by the NEWEST mtime ANYWHERE in the tree, not the top directory's.
    # A build writes into $d/build/... and never touches $d itself, so a
    # top-dir-only test happily prunes a copy that is being built in right
    # now — and a copy deleted mid-build surfaces as a compile error, the
    # exact false "the test has teeth" signal this tooling exists to avoid.
    # -print -quit short-circuits on the first hit, so this is cheap.
    if [ "$hours" -gt 0 ]; then
        newer=$(find "$d" -mmin "-$((hours * 60))" -print -quit 2>/dev/null)
        [ -z "$newer" ] || continue
    fi
    found=$((found + 1))
    mb=$(du -sm "$d" 2>/dev/null | awk '{print $1}')
    freed=$((freed + ${mb:-0}))
    if [ "$dry" -eq 1 ]; then
        echo "would remove: $d (${mb:-?} MB)"
    else
        echo "removing: $d (${mb:-?} MB)"
        rm -rf "$d"
    fi
done

# gitea #247: `velowine-*` wine prefixes (win_system_tests.sh/
# win_unit_tests.sh, ~100 MB each). Not a repo copy (no CMakeLists.txt/
# src/velo), so the shape test above never touches these — a SEPARATE loop,
# same "newest mtime ANYWHERE inside" rule as the repo-copy one and for the
# same reason: a gate running right now is still copying velo.exe / unit
# .exe's and writing wine's own state under `drive_c/`, so its prefix's
# newest mtime is "now" and it survives at any threshold short of `0`.
for d in "$VELO_SCRATCH"/velowine-*; do
    [ -d "$d" ] || continue
    [ ! -L "$d" ] || continue
    if [ "$hours" -gt 0 ]; then
        newer=$(find "$d" -mmin "-$((hours * 60))" -print -quit 2>/dev/null)
        [ -z "$newer" ] || continue
    fi
    found=$((found + 1))
    mb=$(du -sm "$d" 2>/dev/null | awk '{print $1}')
    freed=$((freed + ${mb:-0}))
    if [ "$dry" -eq 1 ]; then
        echo "would remove: $d (${mb:-?} MB, wine prefix)"
    else
        echo "removing: $d (${mb:-?} MB, wine prefix)"
        rm -rf "$d"
        rm -f "$d.lock"
    fi
done

# verify.sh unlinks its logs on every exit path, but a KILLED verify (or the
# session crash that prompted all this) leaves them behind. The filename
# embeds the writer's PID (velo_verify_tidy.$$.log); a log whose writer is
# STILL ALIVE is a LADDER IN FLIGHT, not a stray — an unguarded sweep here
# deleted a running ladder's tidy log and failed a green ladder (2026-08-17).
for f in "$VELO_SCRATCH"/velo_verify_*.log; do
    [ -f "$f" ] || continue
    pid=${f%.log}
    pid=${pid##*.}
    case $pid in
    *[!0-9]* | '') pid= ;;
    esac
    if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
        echo "keeping: $f (writer PID $pid is alive — ladder in flight)"
        continue
    fi
    if [ "$dry" -eq 1 ]; then
        echo "would remove: $f (stray verify log)"
    else
        rm -f "$f"
        echo "removing: $f (stray verify log)"
    fi
done

# gitea #247: win_system_tests.sh/win_unit_tests.sh's own per-run logs and
# `.rc` files. Unlike the verify-log loop above, these are MEANT to survive
# their writer (that is the whole point of naming them per-run instead of
# truncating one shared path) — so a log is only a candidate once it is both
# past the age threshold AND its embedded writer PID is dead; a fresh log is
# kept regardless of the threshold argument the same way a running gate's
# wine prefix is, so `-n 0`'s "remove everything" still never races a gate
# that is mid-run right now.
for f in "$VELO_SCRATCH"/win_system_tests-*.log "$VELO_SCRATCH"/win_unit_tests-*.log; do
    [ -f "$f" ] || continue
    pid=${f%.log}
    pid=${pid##*.}
    case $pid in
    *[!0-9]* | '') pid= ;;
    esac
    if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
        echo "keeping: $f (writer PID $pid is alive — gate in flight)"
        continue
    fi
    if [ "$hours" -gt 0 ]; then
        newer=$(find "$f" -mmin "-$((hours * 60))" -print -quit 2>/dev/null)
        [ -z "$newer" ] || continue
    fi
    rcfile="${f%.log}.rc"
    # gitea #247 review: memcap.sh's cgroup-cage reader writes two SIDECARS
    # beside the `.rc` file itself (`.rc.oom` — the cgroup's own oom_kill
    # counter, `.rc.end` — a sentinel marking the reader finished), and a
    # gate killed externally before its own cleanup (a ctest TIMEOUT,
    # Ctrl-C) leaves them orphaned exactly like the `.log`/`.rc` pair — same
    # sweep, same four files.
    if [ "$dry" -eq 1 ]; then
        echo "would remove: $f (stale wine-gate log)"
    else
        rm -f "$f" "$rcfile" "$rcfile.oom" "$rcfile.end"
        echo "removing: $f (stale wine-gate log)"
    fi
done

if [ "$found" -eq 0 ]; then
    echo "scratch_gc: no repo copies or wine prefixes to prune in $VELO_SCRATCH"
elif [ "$dry" -eq 1 ]; then
    echo "scratch_gc: $found copies, ${freed} MB (dry run)"
else
    echo "scratch_gc: removed $found copies, freed ${freed} MB"
fi
