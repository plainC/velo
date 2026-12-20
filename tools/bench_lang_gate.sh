#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE BENCH EXECUTION GATE. This is NOT the bench rung that CLAUDE.md says the
# ladder deliberately does not have, and the difference is the whole point.
#
# The removed rung printed a line and executed NOTHING — reporting inside a
# green ladder while checking nothing at all, the same "a suite that cannot
# fail" defect the cases_registered gate exists to close. The fix was never
# "run no bench"; it was "do not report what you did not check".
#
# So this gate checks something REAL and says plainly what it does not check:
#
#   GATED:     the harness's EXIT STATUS. bench_lang_eval parses, compiles,
#              lowers and RUNS ~23 embedded .velo programs through both
#              backends, exiting non-zero when one stops parsing, stops
#              compiling, or the C backend stops lowering it. That is the
#              stale-embedded-.velo class CLAUDE.md flags as caught ONLY by a
#              hand run nobody remembers to do — the bench programs are kept
#              "in lockstep with examples/*.velo" and drift the moment the
#              language moves under them.
#              gitea #415 added the size-scaling S1-S5 collection rows: each
#              program faults on a wrong count, and the harness itself exits 1
#              if either backend declines one or answers non-zero (a declined
#              native column there would otherwise read as a benign "n/a").
#   NOT GATED: the TIMINGS. There is no regression threshold in the harness,
#              and there could not be a trustworthy one here anyway: inside a
#              parallel ctest the numbers are contended. A true ~10 % regression
#              bench is separate work and wants an idle box. Do not read a
#              number out of this gate's log and believe it.
#
# FREE IN WALL CLOCK, which is why it can be a ctest case rather than a rung:
# MEASURED 2026-08-24 on the 32-thread box, 16.7 s idle for the original ~16
# programs. gitea #189 prep added 7 more (HTTP/TLS/classifier
# train+predict/JSON/matmul x2), MEASURED 2026-09-18 idle on the same box at
# ~26 s (gitea #415's size-scaling rows then took it to ~43 s Debug) — still entirely inside the suite's ~90 s floor
# (test_lang_codegen under -DVELO_TENSOR_ACCEL=ON's cgroup cage arm; see
# CLAUDE.md's ctest-width bullet for that number's own history), so at
# nproc/2 it finishes while the floor test is still running and costs the
# suite nothing.
set -eu

root=$(dirname "$0")/..
bench=${VELO_BENCH_LANG_EVAL:-"$root/build/bench/bench_lang_eval"}

# A VISIBLE 77 skip, never an exit 0: an exit 0 here would be a case that
# cannot fail reporting success, which is the exact defect this gate's own
# header is about (tools/tsan_build.sh cites the same lesson). The benchmark
# harnesses are behind an option that is OFF by default, deliberately — they
# cost minutes on a slow box, and the 4-core travel machine should not pay
# for them.
if [ ! -x "$bench" ]; then
    echo "bench_lang_gate: no bench_lang_eval at $bench — skipping visibly" \
         "(enable with: cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

# Output to stdout so a FAILURE is diagnosable from --output-on-failure.
# --quick (docs/bench-method.md): every program once per backend, no
# calibration, no warm-up, no probes. The exit status needs each program run,
# not a measurement, and the full method costs >= 200 ms per row and backend.
exec "$bench" --quick
