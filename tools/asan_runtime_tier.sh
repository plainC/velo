#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The ASan arm for the RUNTIME TEST BINARIES — the third net beside
# codegen_parity_asan (emitted C) and the plain suite (behavior).
#
# WHY IT EXISTS, measured: the must-check velo_ref_dec slice deferred
# velo_task_destroy's resource gut to the last reference, six test binaries
# started leaking ring/storage/arena (up to a 65 KB arena chunk), and the
# WHOLE plain ladder stayed green — 108/108. A leak class in the runtime is
# invisible to every gate that runs uninstrumented binaries, by construction.
# Only a review's hand-run ASan tier caught it; this script is that tier with
# the human removed.
#
# SKIPS (visibly, exit 77) without an instrumented build, same doctrine as
# codegen_parity_asan: a suite that silently skips cannot fail. Build it with:
#   cmake -B build-asan -DCMAKE_BUILD_TYPE=Debug \
#         -DCMAKE_C_FLAGS="-fsanitize=address -fno-omit-frame-pointer -g" \
#         -DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address
#
# REBUILDS INCREMENTALLY FIRST: a stale instrumented binary certifies old
# code — the same stale-binary trap the working-habits notes record — so the
# gate is only honest if what it runs is what the tree says.
#
# THE DEBT LEDGER IS PAID (2026-08-17): every pre-existing ASan failure
# recorded at the 2026-08-16 baseline has been fixed at its source and its
# line deleted — see the PAID entries below for what each one was. NOTHING
# is excluded. The rule stands: never add a name without a dated reason,
# and a new failure here is a REGRESSION to fix, not a line to add.
#
# SHARDS: `asan_runtime_tier.sh K/N` runs part K (1-based) of N of the tier's
# tests, and the ladder registers N cases (`asan_runtime_tier_<K>of<N>`, see
# tests/system/system_sanitizers.cmake) so the outer ctest can fill idle slots with the
# pieces (measurements: docs/dev/verify-ladder.md). A part is every N-th name of
# the tier's sorted test list, starting at K, so the parts partition the list
# exactly and the same way in every case (the list comes from `ctest -N` on
# the same build). No argument runs the whole tier.
set -eu

# `checker` runs only the front-end checker's unit binaries (test_lang_meta,
# test_lang_typecheck_*, test_lang_loader, test_lang_packages,
# test_lang_parser, test_lang_astvalue; test_lang_exit_plan, 168 s under
# ASan, stays in the nightly tiers): the ladder case
# `asan_checker_units`, woken at landing by a diff to the checker, parser,
# meta pass, AST or loader (tools/ladder_paths.tsv), because a use-after-free
# there passes every uninstrumented gate.
# `hoist` runs test_lang_codegen_pysmall, whose cases drive the native ANF
# park hoist (codegen_park_hoist.c) over 42_park_hoist.velo and
# 94_lowering_rewrites.velo: the ladder case `asan_park_hoist`, woken the same
# way by a diff to the hoist.
shard=${1:-}
mode=
case "$shard" in
"" | [1-9]/[1-9]) ;;
checker) mode=checker; shard= ;;
hoist) mode=hoist; shard= ;;
*) echo "asan_runtime_tier: want K/N (1 <= K <= N <= 9) or 'checker' or 'hoist'," \
        "got '$shard'" >&2
   exit 2 ;;
esac
root=$(dirname "$0")/..
asan=${VELO_ASAN_BUILD:-"$root/build-asan"}

if [ ! -f "$asan/CTestTestfile.cmake" ]; then
    echo "asan_runtime_tier: SKIP — no instrumented build at $asan" \
         "(see the header for the cmake line)"
    exit 77
fi

# PAID (2026-08-17, the coverage-hardening slice): test_lang_codegen — the
# last exclusion. Its harness system()-links emitted C against the
# instrumented archives; the link line now splices -fsanitize=address when
# the binary itself is instrumented (VELO_CG_SAN, detected via
# __SANITIZE_ADDRESS__ / __has_feature), so the WHOLE unit+integration set
# runs in this tier. NOTE the cost is real — the binary's 717 cases include
# ~657 that compile AND run an emitted program under ASan (measured by a
# planted leak going red in 657 of them) — so the tier's ctest TIMEOUT has
# headroom (1800 s).
# PAID (2026-08-17, the ASan-gate-honesty slice): test_lang_loader,
# test_lang_parity and test_lang_typecheck all failed on ONE front-end orphan
# class — @derive-synthesized tasks appended to the shallowly-freed merged
# program without expansion-pool ownership, and fold_const_ref's whole-struct
# move orphaning a dotted const ref's base. Both fixed; the three binaries
# now RUN here and pin those classes on every ladder.
# PAID (2026-08-17, the ledger-shrink slice) — the DEBT HALF IS EMPTY. Five
# binaries, five small leaks, each measured and fixed at its source:
#   test_file          — velo_file_read_step re-allocated a 64 B buffer into
#                        a CLOSED reader before EBADF could refuse (the
#                        Windows arm already guarded fd < 0 first; the POSIX
#                        arm now mirrors it — the one RUNTIME fix here);
#   test_engine        — TEST_PASS() is TEST_ABORT(), a longjmp that made the
#                        test's own "manual cleanup" dead code;
#   test_pipeline      — an init'd (not created) header calloc'd by the test:
#                        teardown frees only what create allocated;
#   test_scheduler     — two cases never dropped their creation reference (a
#                        bare-BLOCKED park has no finalizer; the contract-
#                        violation arm deliberately keeps the leak posture);
#   test_timer_timeout — pop_discard without free(peek): the envelope left
#                        the ring unfreed (the canonical consumer frees).
# ONE test is excluded: test_lang_typecheck_scaling is a cost ratio
# (gitea #1165) and ASan's slowdown is not uniform across the two sizes; it
# has no memory-safety content the other checker binaries do not already
# cover, and every ladder runs it on its own (a `# base:` of
# tools/nightly_set.txt).
# A `<name>_smoke` case re-runs part of a binary this sweep runs whole.
exclude='^(test_lang_typecheck_scaling)$|_smoke$'

# The rebuild lives in tools/asan_rebuild.sh (ONE writer). The ladder's
# registration sets VELO_ASAN_NO_REBUILD=1 because the asan_build FIXTURE
# already ran it strictly before this gate — which is what makes this gate
# READ-ONLY there and deleted the RESOURCE_LOCK. A hand run keeps the
# rebuild: a hand-run tool that skips it certifies stale bits (the
# stale-binary trap this header opens with). Skipping the rebuild is only
# honest when the fixture really built THIS tree, so that path asks the build
# stamp and refuses a dir built from any other tree (asan_rebuild.sh --check).
if [ "${VELO_ASAN_NO_REBUILD:-0}" != "1" ]; then
    sh "$(dirname "$0")/asan_rebuild.sh" >/dev/null
else
    sh "$(dirname "$0")/asan_rebuild.sh" --check || exit 1
fi

# -j2 AND IT STAYS -j2, which is a measured decision rather than an inherited
# one. This tier's wall clock is ONE TEST: MEASURED 2026-08-24 on a 32-thread
# box, test_lang_codegen under ASan takes 54.37s and the next slowest test
# takes 4.05s, so the whole 99-test tier costs -j2 54.38s, -j8 54.22s — the
# same number (-j16: 54.50s). Parallelism cannot cross a floor set by a
# single test, and
# raising it here would only oversubscribe: this gate runs INSIDE the outer
# ctest (which is itself at nproc/2), and every ASan process carries a ~3x
# memory multiplier. If this tier ever needs to be faster, it is
# test_lang_codegen that has to split; -j cannot do it.
#
# IT SPLIT (2026-10-02): test_lang_codegen is now four ctest cases
# (VELO_CG_SHARD=K/4, tests/unit/CMakeLists.txt), and under ASan it had grown
# to ~286 s in a loaded ladder -- so -j now follows the shard count where the
# box can afford it: 4 on 8+ cores, still 2 on the memory-fragile 4-core
# travel box (each ASan process carries the ~3x memory multiplier above).
# The shards were replaced 2026-10-13 by a split BY CONCERN into seven
# test_lang_codegen_<concern> binaries (still `^test_`; the two loopback/TLS
# heavy parts keep VELO_CG_SHARD shards); the -j rule above is unchanged.
asan_j=2
if [ "$(nproc 2>/dev/null || echo 4)" -ge 8 ]; then
    asan_j=4
fi
select='^test_'
if [ "$mode" = checker ]; then
    select='^(test_lang_meta|test_lang_typecheck_[A-Za-z0-9_]+|test_lang_(loader|packages|parser|astvalue))$'
    n=$(ctest --test-dir "$asan" -N -R "$select" |
        sed -n 's/^Total Tests: //p')
    [ "${n:-0}" -ge 10 ] || {
        echo "asan_runtime_tier: checker set matched ${n:-0} tests" >&2
        exit 1
    }
    echo "asan_runtime_tier: checker units: $n tests"
fi
if [ "$mode" = hoist ]; then
    select='^test_lang_codegen_pysmall$'
    n=$(ctest --test-dir "$asan" -N -R "$select" |
        sed -n 's/^Total Tests: //p')
    [ "${n:-0}" -eq 1 ] || {
        echo "asan_runtime_tier: hoist set matched ${n:-0} tests" >&2
        exit 1
    }
    echo "asan_runtime_tier: hoist: test_lang_codegen_pysmall"
fi
if [ -n "$shard" ]; then
    k=${shard%/*}
    n=${shard#*/}
    [ "$k" -le "$n" ] || { echo "asan_runtime_tier: K > N in '$shard'" >&2; exit 2; }
    names=$(ctest --test-dir "$asan" -N -R '^test_' -E "$exclude" |
            sed -n 's/^ *Test *#[0-9]*: //p' | LC_ALL=C sort |
            awk -v k="$k" -v n="$n" '(NR - 1) % n == k - 1')
    [ -n "$names" ] || { echo "asan_runtime_tier: shard $shard is empty" >&2; exit 1; }
    # The names become a regex: refuse one with a metacharacter.
    if printf '%s\n' "$names" | grep -q '[^A-Za-z0-9_]'; then
        echo "asan_runtime_tier: a test name is not [A-Za-z0-9_]+" >&2
        exit 2
    fi
    select="^($(printf '%s\n' "$names" | paste -sd'|' -))\$"
    echo "asan_runtime_tier: shard $shard: $(printf '%s\n' "$names" | wc -l) tests"
fi
exec ctest --test-dir "$asan" -j"$asan_j" -R "$select" -E "$exclude" \
     --output-on-failure
