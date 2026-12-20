#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE TSAN COMPILE GATE (queue Q1a). TSan is in NO test ladder — a fresh
# SanitizeThread ctest run is still red on a HANDFUL of suites (9-11
# depending on -j/timeouts; was 14 before Q1b slice 1 made g_velo_schedulers,
# the per-engine shutdown flag and the task-registry arrays atomic —
# re-measure, never cite, a count). What remains is the TASK-HEADER
# packed-word class (sched_state shares its word with the priority band:
# wake_on_message's READY hint, mailbox_of's tier read, ps's mutable
# field reads) plus per-case residue — Q1b slice 2 owns it. So a TSan test rung
# today would be permanently red and teach everyone to ignore it.
# What CAN be gated today is COMPILATION: the
# SanitizeThread build had failed to compile since a codegen commit and
# NOBODY NOTICED for days, because nothing built it (found 2026-08-18
# during the scheduler-scale S1 slice: a `(void)system()` that the
# fortified TSan flags reject). This gate closes exactly that rot class,
# and it is the seed Q1b's race-fixing slice grows a real test rung from.
#
# Incremental like its sibling tools/asan_rebuild.sh: a warm no-op build
# is seconds; a missing build-tsan/ is a VISIBLE 77 skip (an exit 0 there
# would be a case that cannot fail reporting success — the bench-rung
# lesson). Bootstrap once with:
#     cmake -B build-tsan -DCMAKE_BUILD_TYPE=SanitizeThread
set -eu

root=$(dirname "$0")/..
tsan=${VELO_TSAN_BUILD:-"$root/build-tsan"}

if [ ! -f "$tsan/CTestTestfile.cmake" ]; then
    echo "tsan_build: no SanitizeThread build at $tsan — skipping visibly" \
         "(bootstrap: cmake -B build-tsan -DCMAKE_BUILD_TYPE=SanitizeThread)"
    exit 77
fi

# A dir that EXISTS but is not a SanitizeThread configure would be a
# permanently green gate that gates nothing — review-measured: a Debug
# build-tsan compiled the replanted rot CLEAN and exited 0. Loud failure
# (1), not 77: present-but-wrong is a misconfiguration, not an absence.
# (tools/asan_rebuild.sh had the same latent hole; closed there too —
# it probes for the -fsanitize=address flag, since its bootstrap is
# Debug + explicit flags rather than a build type.)
if ! grep -q '^CMAKE_BUILD_TYPE:STRING=SanitizeThread$' \
        "$tsan/CMakeCache.txt" 2>/dev/null; then
    echo "tsan_build: $tsan is not a SanitizeThread configure —" \
         "re-bootstrap: cmake -B build-tsan" \
         "-DCMAKE_BUILD_TYPE=SanitizeThread"
    exit 1
fi

exec sh "$root/tools/capped_build.sh" "$tsan" "${VELO_TSAN_BUILD_J:-}"
