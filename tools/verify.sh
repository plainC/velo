#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The per-slice verification ladder, in order, one command:
#
#     format -> build -> [tidy in the background] ctest -> metric
#              -> join tidy
#
# Run it after every slice and before proposing a commit. Each rung fails
# loudly; tidy's output is filtered to REAL findings (its "N warnings
# generated" suppressed-count line reads like a failure and has nearly been
# misread as one).
#
# Tidy needs only compile_commands.json, not the built test binaries, so it
# runs in the BACKGROUND behind ctest/metric/bench — hiding most of its ~137s
# (the floor is codegen.c's single TU — split BY CONCERN into siblings as it
# grows, per CMakeLists.txt's tidy-target comment, rather than left to grow
# unbounded, but still the biggest one here) behind the test rungs. It is
# launched strictly AFTER the build rung completes: two build-tool
# invocations in one build dir can race, and ctest does not invoke the
# build tool, so the overlap is safe there.
#
# Usage: tools/verify.sh [--full | --land | --fast | --weekly [--only]]
#                         [build-dir]               (default: --full, build)
#
#   --full   (the default) the complete ladder: the whole ctest suite and
#            clang-tidy over every TU the diff affects (tools/tidy_affected.py;
#            the diff-scoped tidy when it cannot plan). ONLY under
#            VELO_LADDER_CONTEXT=nightly the whole tree (the tree-wide
#            zero-findings gate); no other run ever tidies it.
#            The tier before a commit. The diff is vs the base
#            tools/upstream_base.sh prints.
#   --land   the LANDING tier: build, ctest restricted by the path-rule table
#            tools/ladder_paths.tsv (the base set always runs; a deferred group
#            -- sanitizers, win, tooling, ... -- runs only when the diff
#            touches its paths; tools/ladder_paths.sh prints the plan) and
#            never the `landing-skip*` rows' cases, NO tidy (the lane's full
#            ladder tidied the patch, the nightly tidies the tree), the
#            examples-native metric. The diff is
#            `git diff $VELO_LAND_BASE` (default HEAD) plus untracked files;
#            with VELO_LAND_BASE set, format is CHECK-ONLY (a landing never
#            rewrites committed files). A docs-only diff runs the docs tier
#            (below). NEVER stamps: its ctest is partial, so the hook must not
#            trust it. Its green line reads LAND GREEN (never ALL GREEN) and
#            names what was deferred and skipped.
#   --fast   inner-loop mode: diff-scoped tidy (clang-tidy-diff over the
#            working-tree diff vs HEAD — the same tool the pre-commit hook
#            runs over staged lines; affected-TU when an *.inc changed or no
#            clang-tidy-diff is installed) instead of the full zero-findings gate.
#            Only changed FILES are analyzed, so a non-codegen.c slice checks
#            in seconds. NOTE the hook's commit-time tidy is ALSO diff-scoped
#            — the affected-TU gate runs only through this script WITHOUT
#            --fast, so run the full ladder before proposing a commit.
#
#   --weekly the full tier plus THE WEEKLY SET (tools/weekly_set.txt, DEC-SMOKE-7):
#            the main ctest pass leaves those names out and a second ctest
#            pass runs exactly them, its stats rows under context `weekly`,
#            tier `weekly`; the green line says `weekly set ran: N`. Without
#            --weekly, a run under VELO_WEEKLY_DEFER=1 leaves them out and its
#            green line says `weekly set deferred: N` (both nightly roles set
#            it, and pass --weekly instead on their weekly night). Lane,
#            landing and hand runs defer them as nightly-set names already.
#   --only   a MODIFIER of a set tier (only --weekly today; with any other
#            tier it is refused, exit 2): no format, no plan, no tidy, no
#            suite: the build, then that set's ctest pass alone, stats
#            context `weekly`. It never stamps (it proves nothing about the
#            tree) and its green line is `WEEKLY-ONLY GREEN (...; nothing else
#            ran)`, never ALL GREEN.
#
# THE DOCS TIER (gitea #1253): under --fast or --land, a diff whose every path
# is docs-only (tools/ladder_paths.tsv's `docs-only` row) runs format and the
# ctest cases of the `docs-*` rows (the doc gates, plus a test that reads a
# changed doc), with no build unless a `docs-bin-*` row wakes, no suite, no
# tidy, no metric. --fast then writes the docs-only stamp
# (scripts/green-stamp.sh --docs-only, bound to HEAD); --full runs everything.
#
# Environment:
#   VELO_VERIFY_CTEST_J=n   ctest width (default nproc/2, floor 2; see below)
#   VELO_VERIFY_BUILD_J=n   build -j (default min(nproc, 8)); the build runs in
#                           tools/capped_build.sh's scope (VELO_BUILD_MEM)
#   VELO_VERIFY_NICE=n      `nice -n n` for the build, ctest and tidy (a lane
#                           ladder yields to the landing verify; default none)
#   VELO_LAND_BASE=<rev>    --land: diff against <rev> instead of the working
#                           tree (the landing script sets the pre-pick commit)
#   VELO_LADDER_CONTEXT=lane|landing|nightly|hand   stats column (default hand)
#   VELO_TEST_TIMEOUT_SCALE, VELO_SYSTEM_TIMEOUT_SCALE, VELO_PERF_SCALE
#                           a slower box's clocks (tools/box_clocks.tsv gives
#                           each platform's default; tools/box_clock.sh)
#   VELO_LADDER_STATS=<file>|off   where the stats rows go (default
#                           $VELO_SCRATCH/ladder-stats.tsv); see ladder_stats.sh
#   VELO_WEEKLY_DEFER=1     leave the weekly set out (tools/nightly.sh)
#   VELO_VERIFY_PARSE_ONLY=1  print the parsed `tier= weekly= only= bdir=`
#                           and exit 0 before touching anything (the test
#                           seam of verify_args_tooling)
set -u

# tier = fast | land | full. `fast` = diff-scoped tidy (fast only; land runs
# no tidy and also restricts ctest by the path table). --weekly is the full
# tier plus the weekly set; --only narrows a set tier to its set alone.
tier=full
weekly=0
only=0
while [ $# -gt 0 ]; do
    case $1 in
    --fast) tier=fast ;;
    --land) tier=land ;;
    --full) tier=full ;;
    --weekly) weekly=1 ;;
    --only) only=1 ;;
    -*) echo "verify: unknown option $1" >&2; exit 2 ;;
    *) break ;;
    esac
    shift
done
if [ "$weekly" = "1" ] && [ "$tier" != "full" ]; then
    echo "verify: --weekly is the full tier plus the weekly set: not with --$tier" >&2
    exit 2
fi
if [ "$only" = "1" ] && [ "$weekly" = "0" ]; then
    echo "verify: --only narrows a set tier (--weekly) to its set: it means nothing with --$tier" >&2
    exit 2
fi
bdir=${1:-build}
if [ -n "${VELO_VERIFY_PARSE_ONLY:-}" ]; then
    echo "tier=$tier weekly=$weekly only=$only bdir=$bdir"
    exit 0
fi

root=$(git rev-parse --show-toplevel)
cd "$root"

# The ladder's ctest floor (gitea #883): refuse up front, never fall back.
sh "$root/tools/ctest_floor.sh" || exit 2

# Sourced HERE, before rung 1 formats anything in place: an unusable scratch
# root should refuse before the ladder mutates the tree, not after. Also
# warns if VELO_SCRATCH has been pointed back at a tmpfs.
. "$root/tools/scratch_root.sh"
. "$root/tools/verify_keep_logs.sh"

# ONE ladder at a time per tree: a reviewer's scratch build racing ctest on the
# 4-core box produced false test timeouts twice before the one-at-a-time
# habit; flock makes the discipline structural. A second invocation FAILS
# LOUDLY rather than queueing — a queued ladder would verify a tree that may
# have changed under it. (No flock binary -> skip the guard, keep working.)
if command -v flock >/dev/null 2>&1; then
    # git-path, not "$root/.git/...": in a linked worktree .git is a FILE (a
    # gitdir pointer) and the open would fail, silently skipping the guard.
    exec 9>"$(git rev-parse --git-path velo-verify.lock)"
    if ! flock -n 9; then
        echo "verify: another verify.sh holds the lock — refusing to race it" >&2
        exit 1
    fi
fi

fast=0
land=0
[ "$tier" != "full" ] && fast=1
[ "$tier" = "land" ] && land=1
# The base the diff-scoped rungs (format check, tidy, path plan) read.
dbase=HEAD
[ "$land" = "1" ] && dbase=${VELO_LAND_BASE:-HEAD}

land_req=$land
if [ "$land" = "1" ]; then
    git rev-parse --verify -q "$dbase^{commit}" >/dev/null || {
        echo "verify: --land base '$dbase' is not a commit" >&2
        exit 2
    }
fi

nicep=""
if [ -n "${VELO_VERIFY_NICE:-}" ]; then
    case $VELO_VERIFY_NICE in
    *[!0-9]* | '') echo "verify: VELO_VERIFY_NICE must be a number" >&2; exit 2 ;;
    esac
    nicep="nice -n $VELO_VERIFY_NICE"
fi

# Test parallelism: the suites are separate processes (the per-process
# scheduler-id resets stay safe), but several integration tests drive REAL
# multi-core engine clusters and timers, so oversubscription risks timing
# flakes.
#
# DERIVED FROM THE HOST, NOT HARDCODED — half the hardware threads, floor 2.
# The maintainer runs this on two very different boxes (a 4-core travel
# machine and a 32-thread desktop), and a second slow-machine COPY of this
# script would rot exactly the way an unbuilt target does: exercised only
# when travelling, drifting the rest of the time. One rule that reproduces
# the measured optimum on BOTH is strictly better than two scripts.
#
# Half is the right half BECAUSE the other half is spoken for: this ladder
# runs tidy concurrently, and the tests spin up real multi-core clusters of
# their own. MEASURED WITH THAT CONCURRENT TIDY — the only configuration that
# counts, since measuring ctest ALONE is how the first version of this picked
# the wrong number:
#
#   4-core box, 2026-08-15:  -j2 235/237s  vs  -j3 243/242s          -> 2
#   32-thread box, 2026-08-24, tidy at 31 jobs:
#       -j2 83.1s, -j8 54.2s, -j16 55.0s, -j24 49.6s, -j32 48.2s
#   32-thread box, 2026-08-24, tidy CAPPED at 8 jobs (see VELO_TIDY_JOBS in
#   CMakeLists.txt — its floor is codegen.c's single TU, so the jobs above 8
#   bought nothing and merely contended with ctest), 4 repeats each:
#       -j16  44.71 44.75 44.81 44.88s   all 122 passed               -> 16
#       -j32  44.75 44.86 44.89 44.90s   all 122 passed
#
# -j32 and -j16 are the SAME NUMBER. Half the threads is therefore free: it
# buys the identical wall clock with half the oversubscription against the
# tests' own multi-core clusters, which is the risk this comment opened with.
#
# AND NOTE WHAT THE 32-THREAD ROW ACTUALLY SAYS: -j8 through -j32 are within
# noise of each other because the suite's wall clock is bounded by its
# LONGEST SINGLE TEST — test_lang_codegen alone is 43.9s — not by -j. Raising
# this number past half the threads buys nothing and only risks the timing
# flakes above. If the floor ever needs to move, it is that test that has to
# split; -j cannot do it.
#
# Override: VELO_VERIFY_CTEST_J=n tools/verify.sh
if [ -z "${VELO_VERIFY_CTEST_J:-}" ]; then
    ctest_j=$(( $(nproc 2>/dev/null || echo 4) / 2 ))
    if [ "$ctest_j" -lt 2 ]; then
        ctest_j=2
    fi
else
    ctest_j=$VELO_VERIFY_CTEST_J
fi

# STATS (docs/dev/verify-ladder.md#ladder-tiers): one row per rung and per
# ctest case into tools/ladder_stats.sh's TSV. Best-effort, never a rung.
now() { date +%s.%N; }
stats() {
    [ "${VELO_LADDER_STATS:-}" = "off" ] && return 0
    sh "$root/tools/ladder_stats.sh" "$@" >/dev/null 2>&1 || true
}
stats_weekly() { # stats_weekly <ladder_stats args>: rows under context weekly
    [ "${VELO_LADDER_STATS:-}" = "off" ] && return 0
    VELO_LADDER_CONTEXT=weekly sh "$root/tools/ladder_stats.sh" "$@" \
        >/dev/null 2>&1 || true
}
# THE WEEKLY SET (tools/weekly_set.txt): its names as one anchored regex.
weekly_names=$(grep -vE '^[[:space:]]*(#|$)' "$root/tools/weekly_set.txt" 2>/dev/null | LC_ALL=C sort -u)
weekly_n=$(printf '%s\n' "$weekly_names" | grep -c . || true)
weekly_re=""
[ -n "$weekly_names" ] && weekly_re="^($(printf '%s\n' "$weekly_names" | paste -sd '|' -))\$"
if [ "$only" = "1" ]; then
    # --only: every row this run writes is the weekly set's
    tier=weekly
    VELO_LADDER_CONTEXT=weekly
    export VELO_LADDER_CONTEXT
fi
rung_id=""
rung_t0=0
rung_close() { # rung_close <pass|fail>: record the open rung
    [ -n "$rung_id" ] || return 0
    rung_s=$(awk -v a="$rung_t0" -v b="$(now)" 'BEGIN { printf "%.2f", b - a }')
    if [ "$rung_id" = "weekly" ]; then
        stats_weekly row weekly "rung:$rung_id" "$rung_s" "$1"
    else
        stats row "$tier" "rung:$rung_id" "$rung_s" "$1"
    fi
    rung_id=""
}
step=0
rung() { # rung "<label>" <stats-id>
    rung_close pass
    step=$((step + 1))
    rung_id=${2:-}
    rung_t0=$(now)
    printf '== %d. %s\n' "$step" "$1"
}
die() { # die <message> [build|ctest|tidy]: the rung whose log to keep
    printf 'verify: FAILED at rung %d (%s)\n' "$step" "$1" >&2
    rung_close fail
    # The exit trap deletes the per-run logs; keep the failing run's copies
    # next to the build dir (named in the messages below).
    case ${2:-} in
    build) verify_keep_failed_logs "$bdir" build="${blog:-}" ;;
    ctest) verify_keep_failed_logs "$bdir" ctest="${clog:-}" ;;
    tidy) verify_keep_failed_logs "$bdir" tidy="${tlog:-}" ;;
    esac
    exit 1
}

if [ "$only" = "0" ]; then
rung "clang-format (modified tracked + untracked C/H/INC files)" format
# NOTE: formats IN PLACE — verify.sh is the tree owner's tool; a reviewer
# runs it in their scratch copy. Unquoted word-split is fine: the repo forbids
# spaces in paths.
#
# UNTRACKED-NOT-IGNORED FILES MUST BE INCLUDED, not just modified tracked
# ones: `git diff --name-only HEAD` cannot see a brand-new file at all (there
# is nothing at HEAD to diff against), so a freshly authored .c/.h skipped the
# format gate entirely until its first commit. `git ls-files --others
# --exclude-standard` is the same "everything git would consider" query
# scripts/green-stamp.sh already uses for its own file list — so a file this
# rung now formats was already covered by the stamp, and stamping needs no
# change. `--exclude-standard` is what keeps an ignored file (build/*.c under
# a gitignored build dir, say) out of both.
files=$( {
    git diff --name-only "$dbase" -- '*.c' '*.h' '*.inc'
    git ls-files --others --exclude-standard -- '*.c' '*.h' '*.inc'
} | sort -u)
if [ -n "$files" ]; then
    for f in $files; do
        [ -f "$f" ] || continue
        if [ "$land" = "1" ] && [ -n "${VELO_LAND_BASE:-}" ]; then
            clang-format --dry-run -Werror "$f" 2>/dev/null ||
                die "clang-format would change $f (landing is check-only)"
        else
            clang-format -i "$f"
        fi
    done
fi
fi # --only: no format rung

# The --land PLAN, from the formatted tree (tools/ladder_paths.tsv). A
# docs-only diff (under --fast or --land) takes the docs tier.
ctest_excl=""
deferred=""
docs_only=0
if [ "$fast" = "1" ]; then
    dplan=$(sh "$root/tools/ladder_paths.sh" --base "$dbase") ||
        die "tools/ladder_paths.sh failed"
    if printf '%s\n' "$dplan" | grep -q '^tier: docs-only'; then
        docs_only=1
        docs_re=$(printf '%s\n' "$dplan" | sed -n 's/^docs-regex: *//p')
        docs_build=$(printf '%s\n' "$dplan" | sed -n 's/^docs-build: *//p')
        docs_run=$(printf '%s\n' "$dplan" | sed -n 's/^docs-run: //p' | tr '\n' ' ')
        [ -n "$docs_re" ] || die "tools/ladder_paths.sh: no docs-regex for a docs-only diff"
        echo "   (docs-only diff: the docs tier, running ${docs_run% }; no suite, no tidy)"
        tier=docs
        land=0
    fi
fi
if [ "$land" = "1" ]; then
    plan=$dplan
    if printf '%s\n' "$plan" | grep -q '^tier: empty'; then
        echo "   (--land: EMPTY diff vs $dbase — no diff-scoped rung checks anything;"
        echo "    set VELO_LAND_BASE to the pre-pick commit when the change is committed)"
    fi
    ctest_excl=$(printf '%s\n' "$plan" | sed -n 's/^exclude-regex: *//p')
    deferred=$(printf '%s\n' "$plan" | sed -n 's/^defer: //p' | tr '\n' ' ')
    printf '   (--land: running: base%s; deferred: %s)\n' \
        "$(printf '%s\n' "$plan" | sed -n 's/^run: / +/p' | tr -d '\n')" \
        "${deferred:-none}"
fi

# THE LANDING AXIS (user ruling 2026-11-19): the `landing-skip*` rows of
# tools/ladder_paths.tsv name cases --land never runs, whatever the diff
# wakes: the lane's full ladder ran them on the same patch and the nightly
# runs them on what landed.
land_skip_re=""
land_prior_re=""
if [ "$land" = "1" ]; then
    land_skip_re=$(printf '%s\n' "$plan" | sed -n 's/^exclude-landing-regex: *//p')
    if [ -n "$land_skip_re" ]; then
        land_prior_re=$ctest_excl
        ctest_excl=${ctest_excl:+$ctest_excl|}$land_skip_re
    fi
fi

# THE NIGHTLY SET (gitea #962, docs/dev/verify-ladder.md): the checks of
# tools/nightly_set.txt run only in the nightly (VELO_LADDER_CONTEXT=nightly,
# tools/nightly.sh); every other tier defers them unless a `nightly-*` row of
# tools/ladder_paths.tsv wakes one for the diff. The tier (full, fast or land)
# does not matter: a lane's ladder and the landing ladder both defer.
# The wakes are planned against the upstream base (tools/upstream_base.sh, the
# --full tidy's base too), not HEAD: a ladder run on a branch already committed must
# still wake what its commits touch. --land plans against its own base.
nightly_excl=""
nightly_deferred=""
nbase=""
nbase_name=""
if [ "${VELO_LADDER_CONTEXT:-hand}" != "nightly" ] && [ "$docs_only" = "0" ] &&
    [ "$only" = "0" ]; then
    if [ "$land" = "1" ]; then
        nbase=$dbase
        nplan=$plan
    else
        nbase=$(sh "$root/tools/upstream_base.sh" "$root" 2>/dev/null) || nbase=""
        [ -n "$nbase" ] || nbase=HEAD
        nplan=$(sh "$root/tools/ladder_paths.sh" --base "$nbase") ||
            die "tools/ladder_paths.sh failed"
    fi
    nbase_name=$(git rev-parse --short "$nbase" 2>/dev/null || echo "$nbase")
    [ "$nbase" = "HEAD" ] && nbase_name="HEAD $nbase_name"
    nightly_excl=$(printf '%s\n' "$nplan" | sed -n 's/^exclude-nightly-regex: *//p')
    nightly_deferred=$(printf '%s\n' "$nplan" | sed -n 's/^nightly-defer: //p' | tr '\n' ' ')
    if [ -n "$nightly_excl" ]; then
        ctest_excl=${ctest_excl:+$ctest_excl|}$nightly_excl
        printf '   (nightly set deferred: %s; planned vs %s)\n' "${nightly_deferred% }" "$nbase_name"
    fi
fi
# THE WEEKLY SET leaves the main ctest pass of a --weekly run (whose own pass
# below runs it) and of a run under VELO_WEEKLY_DEFER=1 (the nightly, either role,
# except on its weekly night); every other run defers it as nightly-set names (or
# runs it, a hand nightly-context run).
weekly_deferred=""
if [ -n "$weekly_re" ] && [ "$only" = "0" ] &&
    { [ "$weekly" = "1" ] || [ "${VELO_WEEKLY_DEFER:-}" = "1" ]; }; then
    ctest_excl=${ctest_excl:+$ctest_excl|}$weekly_re
    if [ "$weekly" = "0" ]; then
        weekly_deferred=$weekly_n
        printf '   (weekly set deferred: %s)\n' "$(printf '%s\n' "$weekly_names" | tr '\n' ' ')"
    fi
fi
# The Linux nightly's ladder leaves out the `# mac:` cases (tools/nightly.sh
# --role linux sets it, a ctest -E regex, and runs them after the ladder
# unless the Mac's verdict carries them).
if [ "${VELO_LADDER_CONTEXT:-hand}" = "nightly" ] && [ -n "${VELO_NIGHTLY_EXCLUDE:-}" ]; then
    ctest_excl=${ctest_excl:+$ctest_excl|}$VELO_NIGHTLY_EXCLUDE
    printf "   (left to the Mac's verdict or the nightly's own pass: %s)\n" "$VELO_NIGHTLY_EXCLUDE"
fi

# Per-run log names so two overlapping verify runs cannot clobber each other.
# On the scratch volume, not /tmp: /tmp is a tmpfs here and a verbose ctest
# log has reached 145 MB of RAM. See tools/scratch_root.sh.
#
# The space check is NOT belt-and-braces here. Under --fast the tidy rung
# deliberately ignores tidy_rc and judges by grepping $tlog, so a log
# truncated by ENOSPC — the very condition this change is about — yields
# zero findings and a GREEN ladder. A logs-only run needs far less than a
# repo copy, hence the lower floor.
velo_scratch_require_space 1024
blog=$VELO_SCRATCH/velo_verify_build.$$.log
clog=$VELO_SCRATCH/velo_verify_ctest.$$.log
tlog=$VELO_SCRATCH/velo_verify_tidy.$$.log
tskip=$tlog.skip
rm -f "$tskip"
junit=$VELO_SCRATCH/velo_verify_junit.$$.xml
wjunit=$VELO_SCRATCH/velo_verify_wjunit.$$.xml
verify_clear_failed_logs "$bdir"

# ONE cleanup policy for every exit path (a die() rung, Ctrl-C, or success):
# kill the background tidy's whole process GROUP (a bare kill of the cmake
# launcher leaves the expensive clang-tidy subtree running) and remove the
# logs. Background launches go through setsid when available so $! is a
# group leader the group-kill can reach; tidy_pid is cleared after a
# successful join so the trap kills nothing on the happy path.
tidy_pid=""
tidy_green=""
cleanup() {
    if [ -n "$tidy_pid" ]; then
        kill -- -"$tidy_pid" 2>/dev/null || kill "$tidy_pid" 2>/dev/null
    fi
    rm -f "$blog" "$clog" "$tlog" "$tskip" "$junit" "$wjunit"
}
# INT/TERM must EXIT after cleaning up — a bare handler resumes the script,
# which then runs the remaining rungs against deleted logs (measured).
trap 'cleanup; trap - EXIT; exit 130' INT
trap 'cleanup; trap - EXIT; exit 143' TERM
trap cleanup EXIT
launch() { # launch "$@" in the background as a group leader when possible
    if command -v setsid >/dev/null 2>&1; then
        setsid "$@" &
    else
        "$@" &
    fi
    tidy_pid=$!
}

# The GREEN-TREE STAMP, part one: snapshot the bits NOW, before the ladder
# spends minutes on them. The stamp is only written at the end if this still
# matches — see the write, and the TOCTOU it closes.
stamp_before=""
[ "$only" = "1" ] || # --only never stamps
    stamp_before=$(sh "$root/scripts/green-stamp.sh" "$bdir" 2>/dev/null || echo "")
VELO_LADDER_COMMIT=$(sh "$root/tools/ladder_stats.sh" ident 2>/dev/null || echo unknown)
export VELO_LADDER_COMMIT

# THE BOX CLOCK (tools/box_clocks.tsv): the factors in effect; a factor
# other than 1 is named in the green line, so a slow pass on a scaled box is
# never read as a super result.
box_ctest=$(sh "$root/tools/box_clock.sh" ctest)
box_system=$(sh "$root/tools/box_clock.sh" system)
box_perf=$(sh "$root/tools/box_clock.sh" perf)
box_green=""
if [ "$box_ctest$box_system$box_perf" != "111" ]; then
    box_green="box clock: ctest ${box_ctest}x, system ${box_system}x, perf ${box_perf}x"
fi
build_rung() {
    rung "build ($bdir)" build
    # The ctest clocks are scaled at configure time: a build dir configured
    # under another factor is configured again first.
    box_have=$(sed -n 's/^scale=\([^ ]*\) .*/\1/p' "$bdir/tests/box_clock.txt" 2>/dev/null)
    if [ -f "$bdir/CMakeCache.txt" ] && [ "$box_have" != "$box_ctest" ]; then
        echo "   (box clock: ctest ${box_ctest}x, $bdir has ${box_have:-none}: configuring again)"
        VELO_TEST_TIMEOUT_SCALE=$box_ctest cmake -B "$bdir" >"$blog" 2>&1 ||
            die "configure for the box clock (see $bdir/verify-failed.build.log)" build
    fi
    # Incremental: catches any warning EMITTED THIS BUILD (a file not
    # recompiled this run is vouched for by the tidy rung and the hook's full
    # runs).
    brc=0
    $nicep sh "$root/tools/capped_build.sh" "$bdir" "${VELO_VERIFY_BUILD_J:-}" \
        >"$blog" 2>&1 || brc=$?
    if [ "$brc" -eq 137 ]; then
        grep '^capped_build:' "$blog" >&2
        die "build: memory cage (VELO_BUILD_MEM)" build
    fi
    [ "$brc" -eq 0 ] || die "see $bdir/verify-failed.build.log" build
    if grep -qE 'warning:|error:' "$blog"; then
        grep -E 'warning:|error:' "$blog" >&2
        die "build warnings"
    fi
}

# THE DOCS TIER (gitea #1253; the header says what it runs). Its stamp is the
# docs-only one: it proves the doc gates on these bits ON TOP OF this HEAD and
# nothing about the code, so the hook trusts it only while HEAD is unmoved.
if [ "$docs_only" = "1" ]; then
    docs_stamp_before=$(sh "$root/scripts/green-stamp.sh" --docs-only "$bdir" 2>/dev/null || echo "")
    [ "$docs_build" = "yes" ] && build_rung
    rung "ctest -j$ctest_j (docs tier: ${docs_run% })" ctest
    ctest_rc=0
    $nicep ctest --test-dir "$bdir" -j"$ctest_j" --no-tests=error \
        --output-junit "$junit" -R "$docs_re" >"$clog" 2>&1 || ctest_rc=$?
    [ -f "$junit" ] && stats junit "$tier" "$junit"
    if [ "$ctest_rc" != "0" ]; then
        tail -30 "$clog" >&2
        die "ctest (log: $bdir/verify-failed.ctest.log; rerun: ctest --test-dir $bdir -R '$docs_re' --output-on-failure)" ctest
    fi
    grep '% tests passed' "$clog" || true
    rung_close pass
    if [ "$land_req" = "1" ]; then
        echo "verify: LAND GREEN ($step rungs, tier docs; NOT the full ladder; ran: ${docs_run% }; build: $docs_build${box_green:+; $box_green})"
        rm -f "$bdir/.velo-green-stamp"
        exit 0
    fi
    echo "verify: ALL GREEN ($step rungs; docs tier: ${docs_run% }; build: $docs_build; no suite, no tidy${box_green:+; $box_green})"
    docs_stamp_after=$(sh "$root/scripts/green-stamp.sh" --docs-only "$bdir" 2>/dev/null || echo "")
    if [ -n "$docs_stamp_before" ] && [ "$docs_stamp_before" = "$docs_stamp_after" ]; then
        printf '%s\n' "$docs_stamp_after" >"$bdir/.velo-green-stamp" 2>/dev/null || true
    else
        rm -f "$bdir/.velo-green-stamp"
        echo "verify: tree or HEAD changed during the run — NOT stamping."
    fi
    exit 0
fi

# Rows a loaded-host retry recovered (tests/system/systest/retry.py and
# tools/term_restore.sh print `FLAKE <group-or-term_restore>: <row>`): ctest
# keeps a green test's output only in LastTest.log, so read it after each
# ctest pass and record one `<test>:flake:<row>` row each (result `flake`)
# for ladder_stats.sh report. record_flakes <stats|stats_weekly> <tier>.
record_flakes() {
    lastlog="$bdir/Testing/Temporary/LastTest.log"
    [ -f "$lastlog" ] || return 0
    flakes=$(sh "$root/tools/ladder_stats.sh" flakes "$lastlog" | LC_ALL=C sort -u)
    [ -n "$flakes" ] || return 0
    printf '%s\n' "$flakes" | while IFS="$(printf '\t')" read -r t what; do
        "$1" row "$2" "$t:flake:$what" 0 flake
        echo "verify: FLAKE $t: $what (recovered on the loaded-host retry)"
    done
}
# A red ctest pass's log, copied where no later run overwrites it (the newest
# 40 stay) and named in the verdict.
keep_failed_ctest_log() {
    fdir=$VELO_SCRATCH/ladder-failures
    fkept=$fdir/$(date -u +%Y%m%dT%H%M%SZ).$(basename "$root").ctest.log
    if mkdir -p "$fdir" 2>/dev/null && cp "$clog" "$fkept" 2>/dev/null; then
        ls -t "$fdir"/*.ctest.log 2>/dev/null | tail -n +41 |
            while IFS= read -r fold; do rm -f "$fold"; done
        echo "verify: the failing tests' output is kept in $fkept" >&2
    fi
}

# weekly_pass: the weekly set's own ctest pass (--weekly, --weekly --only):
# exactly its names (ctest adds their fixtures' setup cases), rows under
# context `weekly`, tier `weekly`.
weekly_pass() {
    [ -n "$weekly_re" ] || die "tools/weekly_set.txt names no case"
    rung "ctest -j$ctest_j (the weekly set: $weekly_n cases)" weekly
    wrc=0
    # The Linux nightly leaves the Mac's cases to the Mac (or its own fallback
    # pass), weekly ones included.
    wexcl=""
    [ "${VELO_LADDER_CONTEXT:-hand}" != nightly ] || wexcl=${VELO_NIGHTLY_EXCLUDE:-}
    $nicep ctest --test-dir "$bdir" -j"$ctest_j" --no-tests=error \
        --output-on-failure --output-junit "$wjunit" -R "$weekly_re" \
        ${wexcl:+-E "$wexcl"} >"$clog" 2>&1 || wrc=$?
    [ -f "$wjunit" ] && stats_weekly junit weekly "$wjunit"
    record_flakes stats_weekly weekly
    if [ "$wrc" != "0" ]; then
        tail -30 "$clog" >&2
        keep_failed_ctest_log
        die "ctest, the weekly set (log: $bdir/verify-failed.ctest.log; rerun: ctest --test-dir $bdir -R '$weekly_re' --output-on-failure)" ctest
    fi
    grep '% tests passed' "$clog" || true
}

# --only: the build and the set's pass, nothing else; never a stamp.
if [ "$only" = "1" ]; then
    build_rung
    weekly_pass
    rung_close pass
    echo "verify: WEEKLY-ONLY GREEN ($step rungs; weekly set ran: $weekly_n; nothing else ran: no format, no suite, no tidy, no stamp${box_green:+; $box_green})"
    exit 0
fi

build_rung
rung_close pass

# The deferred tests as a `ctest -E` argument CMake can compile: the joined row
# regexes overflow CMake's 31-group limit, and ctest then silently runs every
# test. tools/ctest_exclude.sh expands them to test names and stops the ladder
# if CMake would still run a deferred test.
land_skipped=""
if [ -n "$land_skip_re" ]; then
    # name only what the skip adds: not a case already deferred or nightly
    land_skipped=$(ctest --test-dir "$bdir" -N 2>/dev/null |
        sed -n 's/^ *Test *#[0-9]*: //p' | grep -E -- "$land_skip_re" |
        grep -vE -- "${land_prior_re:-^$}${nightly_excl:+|$nightly_excl}" |
        tr '\n' ' ')
fi
if [ -n "$ctest_excl" ]; then
    ctest_excl=$(sh "$root/tools/ctest_exclude.sh" "$bdir" "$ctest_excl") ||
        die "tools/ctest_exclude.sh: the deferred tests cannot be excluded"
fi

# The build is DONE — safe to start tidy in the background now.
# clang-tidy-diff ships under several names (bare, .py, versioned like
# clang-tidy-diff-21.py) — a bare `command -v clang-tidy-diff` guard finds
# none of the packaged spellings on Debian-family systems and SILENTLY skips.
tidy_judge_rc=1 # the planner's and the whole-tree target's status counts
tidy_unplannable=""
tidy_diff_bin=""
for c in clang-tidy-diff clang-tidy-diff.py \
    $(ls /usr/bin/clang-tidy-diff-*.py 2>/dev/null | sort -rV); do
    if command -v "$c" >/dev/null 2>&1; then
        tidy_diff_bin=$c
        break
    fi
done
tidy_diff=""
[ "$fast" = "1" ] && [ "$land" = "0" ] && tidy_diff=$tidy_diff_bin
# A changed .c file absent from the compile database is NOT linted (guessed
# flags fail on a platform-only unit); tools/tidy_diff_filter.py drops it and
# writes the note to $tskip, which the join prints and the green line carries.
# The diff-scoped tidy: --fast's, and the fallback of every other non-nightly
# run whose affected-TU plan failed. Exclude modules/*/*.gen.c the way the
# whole-tree target does: its anchored regex only walks src/, tests/ and
# bench/, so a generated module unit never reaches it (the
# emitter-normal classes it carries are deliberately never tidy-gated; see
# .clang-format-ignore). A diff-scoped run is fed a raw pathspec that reaches
# every .c/.h, hence the exclusions. codegen_driver.c and tests/cmake_lib/
# mirror the hook's tidy pathspec (the driver is a TEMPLATE fragment;
# cmake_lib is gated by velo_cmake_library): keep these spellings identical
# to .githooks/pre-commit's. The src/velo/lang/passes/ pair (compiler passes
# checked in as `--emit-lib` units) is generated text, header included.
launch_tidy_diff() { # launch_tidy_diff <clang-tidy-diff> <base>
    tidy_judge_rc=0 # its exit status is unreliable across versions
    launch $nicep sh -c "git diff -U0 '$2' -- '*.c' '*.h' \
        ':!tests/system/codegen_driver.c' ':!tests/cmake_lib/*' \
        ':!modules/*/*.gen.c' ':!src/velo/lang/passes/*.gen.c' \
        ':!src/velo/lang/passes/*.gen.h' ':!src/velo/lib/zlib/*' ':!src/velo/lib/stb/*' \
        ':!src/velo/lib/sodium/*' |
        { if command -v python3 >/dev/null 2>&1; then \
            python3 '$root/tools/tidy_diff_filter.py' '$bdir' '$tskip'; \
          else echo 'tidy: no python3, compile-database filter off' \
            >'$tskip'; cat; fi; } |
        '$1' -p1 -path '$bdir' -quiet >'$tlog' 2>&1"
}
# One-TU fragments (*.inc, docs/dev/conventions.md) are compiled only through
# their parent's TU, so a diff-scoped run cannot tidy them: the '*.c' '*.h'
# pathspec never selects one, and adding '*.inc' would make clang-tidy-diff
# lint a fragment as its own TU (it fails on the parent's locals). A fragment
# edit therefore takes the affected-TU tidy: the parent's depfile lists the
# fragment, and HeaderFilterRegex reports its findings through the parent.
if [ -n "$tidy_diff" ] &&
    { git diff --name-only "$dbase" -- 'src/velo/*.inc' ':!*.gen.inc'
        git ls-files --others --exclude-standard -- \
            'src/velo/*.inc' ':!*.gen.inc'; } | grep -q .; then
    echo "   (--fast: a *.inc fragment changed — affected-TU tidy instead)"
    tidy_diff=""
fi
if [ "$land" = "1" ]; then
    # --land runs no tidy (user ruling 2026-11-19): the lane's full ladder
    # tidied the TUs this patch affects, and the nightly tidies the tree.
    # No launch, no join rung; the stats get one `skip` row.
    tidy_mode="none (--land)"
    tidy_green="tidy: the lane's full ladder + nightly"
elif [ "$fast" = "1" ] && [ -n "$tidy_diff" ]; then
    tidy_mode="diff-scoped (--fast, $tidy_diff)"
    launch_tidy_diff "$tidy_diff" "$dbase"
else
    tidy_mode="full zero-findings gate"
    # ONLY THE NIGHTLY TIDIES THE WHOLE TREE (user ruling 2026-11-06). Every
    # other run tidies the TUs the diff affects (tools/tidy_affected.py,
    # docs/dev/verify-ladder.md, "Affected-TU tidy" bullet), --fast included
    # when it has no clang-tidy-diff or a fragment changed; a plan the planner
    # cannot make falls back to the diff-scoped tidy, never to the whole tree.
    tidy_plan=""
    if [ "${VELO_LADDER_CONTEXT:-hand}" != "nightly" ]; then
        tidy_base=-
        [ "$fast" = "1" ] && tidy_base=$dbase
        if command -v python3 >/dev/null 2>&1; then
            tidy_plan=$(python3 "$root/tools/tidy_affected.py" plan "$bdir" "$tidy_base") ||
                tidy_plan="mode=full
reason=tools/tidy_affected.py failed"
        else
            tidy_plan="mode=full
reason=no python3"
        fi
    fi
    tidy_pmode=$(printf '%s\n' "$tidy_plan" | sed -n 's/^mode=//p')
    tidy_preason=$(printf '%s\n' "$tidy_plan" | sed -n 's/^reason=//p')
    tidy_n=$(printf '%s\n' "$tidy_plan" | sed -n 's/^affected=//p')
    tidy_m=$(printf '%s\n' "$tidy_plan" | sed -n 's/^total=//p')
    tidy_note=$(printf '%s\n' "$tidy_plan" | sed -n 's/^note=//p')
    tidy_pbase=$(printf '%s\n' "$tidy_plan" | sed -n 's/^base=//p')
    case $tidy_pmode in
    none)
        tidy_mode="affected-TU: none ($tidy_preason)"
        tidy_green="tidy: none ($tidy_preason)${tidy_note:+; $tidy_note}"
        : >"$tlog"
        launch true
        ;;
    affected)
        tidy_mode="affected-TU: $tidy_n/$tidy_m TUs"
        tidy_green="tidy: $tidy_n/$tidy_m TUs affected${tidy_note:+; $tidy_note}"
        tidy_jobs=$(sed -n 's/^VELO_TIDY_JOBS:[A-Z]*=//p' "$bdir/CMakeCache.txt" 2>/dev/null)
        launch $nicep sh -c "python3 '$root/tools/tidy_affected.py' run '$bdir' '${tidy_pbase:-$tidy_base}' '${tidy_jobs:-4}' >'$tlog' 2>&1"
        ;;
    full)
        # the plan's own base (tidy_affected.py's `base=`, which refreshes a
        # lane copy's stale origin/master); --fast's is $dbase;
        # with no base= (the planner failed first), tools/upstream_base.sh
        # (VELO_LAND_BASE, else the refreshed merge base), HEAD only when
        # that is what failed
        tidy_fbase=$dbase
        [ "$fast" = "0" ] && tidy_fbase=${tidy_pbase:-$(sh "$root/tools/upstream_base.sh" "$root" 2>/dev/null || echo HEAD)}
        if [ -z "$tidy_diff_bin" ]; then
            # judged at the join, so the failure is the tidy rung's
            tidy_unplannable="no affected-TU plan ($tidy_preason) and no clang-tidy-diff for the diff-scoped fallback; only the nightly tidies the whole tree"
            tidy_judge_rc=1
            : >"$tlog"
            launch true
        else
            echo "   (tidy: diff-scoped vs $tidy_fbase instead of affected TUs: $tidy_preason)"
            tidy_mode="diff-scoped (fallback: $tidy_preason)"
            tidy_green="tidy: diff-scoped vs $tidy_fbase ($tidy_preason)"
            launch_tidy_diff "$tidy_diff_bin" "$tidy_fbase"
        fi
        ;;
    *)
        [ "${VELO_LADDER_CONTEXT:-hand}" = nightly ] ||
            die "tidy: unexpected plan mode '$tidy_pmode'" tidy
        tidy_mode="whole tree (nightly)"
        launch $nicep sh -c "cmake --build '$bdir' --target tidy >'$tlog' 2>&1"
        ;;
    esac
fi
tidy_t0=$(now)

rung "ctest -j$ctest_j (tidy running behind: $tidy_mode)" ctest
ctest_rc=0
# Every context of the code tiers keeps each failing test's own output in the
# kept ctest log (the nightly files it; a lane reads it after a red):
# LastTest.log is overwritten by any re-run.
ctest_ofail="--output-on-failure"
if [ -n "$ctest_excl" ]; then
    $nicep ctest --test-dir "$bdir" -j"$ctest_j" --no-tests=error $ctest_ofail \
        --output-junit "$junit" -E "$ctest_excl" >"$clog" 2>&1 || ctest_rc=$?
else
    $nicep ctest --test-dir "$bdir" -j"$ctest_j" $ctest_ofail \
        --output-junit "$junit" >"$clog" 2>&1 || ctest_rc=$?
fi
[ -f "$junit" ] && stats junit "$tier" "$junit"
record_flakes stats "$tier"
if [ "$ctest_rc" != "0" ]; then
    tail -30 "$clog" >&2
    keep_failed_ctest_log
    die "ctest (log: $bdir/verify-failed.ctest.log; rerun: ctest --test-dir $bdir --output-on-failure)" ctest
fi
grep '% tests passed' "$clog" || true
[ "$weekly" = "1" ] && weekly_pass

rung "examples-native metric" metric
sh tools/count_native.sh "$bdir/src/velo" examples || die "an example declined"

# STILL NO BENCH RUNG, and there does not need to be one any more. The rung
# that was removed 2026-08-02 printed a line and executed nothing — reporting
# as part of a green ladder while checking nothing at all, the same "a suite
# that cannot fail" defect the cases_registered gate was built to close,
# sitting in the tool that enforces it.
#
# The bench harness is a ctest CASE, `bench_lang_eval_runs`
# (tools/bench_lang_gate.sh), executed by the ctest rung above: it gates the
# harness's EXIT STATUS (a stale embedded .velo) and the TIMINGS not at all. It costs the suite nothing (16.7s inside a ~54s
# floor) and skips visibly when VELO_BUILD_BENCH is OFF, which is its default.
#
# If you want TRUSTWORTHY NUMBERS rather than a pass/fail, that is still a
# by-hand run on an idle box: inside a parallel ctest the timings are
# contended, and no threshold gates them.

if [ "$land" = "1" ]; then
    rung_close pass
    stats row "$tier" rung:tidy 0 skip
else
    rung "clang-tidy — join ($tidy_mode)" tidy
    rung_t0=$tidy_t0 # the tidy row is launch-to-join (it overlaps ctest)
    tidy_rc=0
    wait "$tidy_pid" || tidy_rc=$?
    tidy_pid="" # joined — the exit trap must not signal a recycled pgid
    [ -n "${tidy_unplannable:-}" ] && die "tidy: $tidy_unplannable" tidy
    if [ "$tidy_judge_rc" = "0" ]; then
        # clang-tidy-diff exit status is unreliable across versions; judge by
        # findings in the log, exactly like the gates below.
        :
    elif [ "$tidy_rc" != "0" ]; then
        die "tidy target failed (see $bdir/verify-failed.tidy.log)" tidy
    fi
    if [ -s "$tskip" ]; then
        tidy_skip=$(cat "$tskip")
        echo "verify: $tidy_skip"
        tidy_green="${tidy_green:+$tidy_green; }$tidy_skip"
        rm -f "$tskip"
    fi
    findings=$(grep -cE 'warning:|error:' "$tlog" || true)
    if [ "$findings" != "0" ]; then
        grep -E 'warning:|error:' "$tlog" | head -20 >&2
        die "tidy findings: $findings (full log: $bdir/verify-failed.tidy.log)" tidy
    fi
fi
rung_close pass
# rung:tidy-tus is a TU COUNT, not seconds: the whole tree's only in the nightly
# (no plan); a diff-scoped fallback (full) has no TU count and records none.
case ${tidy_pmode:-} in
none) stats row "$tier" rung:tidy-tus 0 pass ;;
affected) stats row "$tier" rung:tidy-tus "$tidy_n" pass ;;
'') [ "$fast" = "0" ] && stats row "$tier" rung:tidy-tus \
    "$(grep -c '"file"' "$bdir/compile_commands.json" 2>/dev/null || echo 0)" pass ;;
esac
if [ "$land_req" = "1" ]; then
    # Deliberately NOT "ALL GREEN": a push gate keyed on that token must not
    # accept a partial tier.
    echo "verify: LAND GREEN ($step rungs, tier $tier; NOT the full ladder${tidy_green:+; $tidy_green}${deferred:+; deferred: ${deferred% }}${land_skipped:+; landing-skip: ${land_skipped% }}${nightly_deferred:+; nightly set deferred: ${nightly_deferred% }}${nbase_name:+; nightly wakes planned vs $nbase_name}${box_green:+; $box_green})"
else
    weekly_green=""
    [ "$weekly" = "1" ] && weekly_green="weekly set ran: $weekly_n"
    [ -n "$weekly_deferred" ] && weekly_green="weekly set deferred: $weekly_deferred"
    echo "verify: ALL GREEN ($step rungs${tidy_green:+; $tidy_green}${nightly_deferred:+; nightly set deferred: ${nightly_deferred% }}${nbase_name:+; nightly wakes planned vs $nbase_name}${weekly_green:+; $weekly_green}${box_green:+; $box_green})"
fi

# The GREEN-TREE STAMP: record exactly which bits just passed, so a commit of
# the SAME bits need not repeat build + ctest + tidy (.githooks/pre-commit
# recomputes it and says loudly when it skips). Written last, and only here:
# a ladder that died never reaches this line, so a stale stamp cannot outlive a
# red run. Kept inside the build dir, which ties it to the build tree it was
# proved against and makes `rm -rf build` invalidate it for free.
#
# A --fast run may stamp, but NOT unconditionally. Its tidy input is
# `git diff -U0 HEAD`, which does not list UNTRACKED files, while the hook's is
# `git diff --cached --diff-filter=ACM`, which lists them once staged. So a new
# .c file would be built, tested and stamped without any tidy ever seeing it —
# and the stamp would then suppress the one run that would have. For a
# MODIFIED file the two inputs do agree, which is what makes the rest of
# --fast's claim true.
# WRITE ONLY IF THE TREE DID NOT MOVE UNDER THE LADDER. The rungs take
# minutes, and editing a file while waiting for them is the normal way to use
# this tool — but a stamp taken at the END would then certify bits NOTHING
# tested, and the hook would skip build, ctest and tidy on a completely
# unchecked change while printing "already proved on these exact bits". So the
# snapshot from before the build rung must still hold.
stamp_ok=1
if [ "$land" = "1" ]; then
    stamp_ok=0 # a partial ctest must not license the hook to skip the rest
fi
if [ "$land_req" = "1" ]; then
    stamp_ok=0 # --land never stamps
fi
if [ "$fast" = "1" ] && [ "$land" = "0" ]; then
    untidied=$(git ls-files --others --exclude-standard -- '*.c' '*.h' \
        '*.inc')
    if [ -n "$untidied" ]; then
        stamp_ok=0
        echo "verify: --fast cannot stamp — these files are UNTRACKED, so its"
        echo "        diff-scoped tidy never saw them:"
        printf '        %s\n' $untidied
        echo "        (git add them and re-run, or run the full ladder.)"
    fi
fi
stamp_after=$(sh "$root/scripts/green-stamp.sh" "$bdir" 2>/dev/null || echo "")
if [ "$stamp_ok" = "0" ]; then
    rm -f "$bdir/.velo-green-stamp"
elif [ -n "$stamp_before" ] && [ "$stamp_before" = "$stamp_after" ]; then
    printf '%s\n' "$stamp_after" >"$bdir/.velo-green-stamp" 2>/dev/null || true
else
    rm -f "$bdir/.velo-green-stamp"
    echo "verify: tree changed during the run — NOT stamping (the next commit"
    echo "        will run the full pre-commit ladder)."
fi
# NOTE what is deliberately NOT printed here any more: the old
# "NOT RUN — bench_lang_eval" advisory. It became a LIE the moment the harness
# became the ctest case `bench_lang_eval_runs` — the ctest rung above now runs
# it — and an advisory that misreports which work happened is the same defect
# as a rung that reports without checking. If that case ever leaves the suite,
# bring the advisory back with it.
exit 0
