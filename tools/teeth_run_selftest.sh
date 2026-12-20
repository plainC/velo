#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for the caged teeth runner (tools/teeth_run.sh, tools/memcap.sh,
# tools/teeth_lib.sh). Registered as the ctest case `teeth_run_tooling`.
#
# WHY THIS EXISTS. teeth_run.sh's whole value is three REFUSALS — a stale
# binary, a memory runaway, a clock overrun — and a refusal that cannot fire
# is worth less than no refusal at all, because the workflow then trusts it.
# This repo has paid for that shape repeatedly (a tmpfs warning with no
# caller; a gate that swept 154 files at exit 127 and stayed green), and the
# tool being tested here exists precisely because two teeth-checks reported a
# CONFIDENT WRONG ANSWER while nothing errored. So every guard is replanted
# into a failure below: neuter the corresponding arm in teeth_run.sh and a
# named case goes red.
#
# Every case runs against a THROWAWAY copy dir under a mktemp sandbox and
# passes -d, so the suite never makes a repo copy, never touches the real
# VELO_SCRATCH, and cannot eat somebody's review copy.
#
# The memory cases use a 256M cap and a string-doubling awk loop, which
# reaches the cap in well under a second. That is deliberately far below the
# tool's 8G default: the point is to prove the cage FIRES, and a case that
# had to allocate 8 GB to prove it would be the very machine-killer the cage
# exists to prevent.
set -u

# This self-test makes throwaway git repos (`git init` in its sandbox). Under
# the pre-commit hook git EXPORTS GIT_INDEX_FILE (and may export GIT_DIR /
# GIT_WORK_TREE); a sandbox `git add` would then write the COMMIT's own index
# -- the class tools/bench_report_selftest.sh's case 8 pins. Nothing here
# wants an outer repo's git state, so drop it for the whole script.
unset GIT_INDEX_FILE GIT_DIR GIT_WORK_TREE GIT_PREFIX GIT_OBJECT_DIRECTORY \
    GIT_COMMON_DIR

self=$(cd "$(dirname "$0")" && pwd)
fails=0
cases=0

# /var/tmp, not /tmp: /tmp here is a tmpfs, and while this sandbox holds no
# repo copy it does hold build-shaped junk. The sibling suite
# (tools/scratch_selftest.sh) makes the same choice for a stronger reason.
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_teethrun_selftest_XXXXXX")
# gitea #152: an EXIT-only trap does not fire for every way this can end —
# under POSIX `sh` (dash), a script killed by SIGINT/SIGTERM/SIGHUP with no
# trap on THAT SIGNAL terminates directly, skipping the EXIT trap entirely
# (unlike bash, which runs it either way). Two stale
# `velo_teethrun_selftest_*` sandboxes were found under /var/tmp — this
# suite's own memory-runaway cases run for up to ten seconds each under a
# real cage, exactly the window an interrupted ladder run gets killed in.
#
# EACH SIGNAL GETS ITS OWN TRAP THAT ALSO `exit`s, not one trap named for
# all four (review-caught): a single `trap '<cleanup>' EXIT INT TERM HUP`
# cleans up but does not TERMINATE — MEASURED under dash, a script with
# that spelling receiving SIGTERM runs the handler, then CONTINUES to the
# end of the script and exits 0, running the handler a second time at EXIT.
# The old EXIT-only trap at least died promptly (exit 143) on the same
# signal; this one would keep running the remaining cases against a
# deleted sandbox and could report success. The exit codes mirror the
# convention already in use here (`tools/count_native.sh`,
# `tools/cmake_lib_gate.sh`, `tools/emit_link_gate.sh`,
# `tools/perf_smoke_run.sh`): 128 + the signal number.
trap 'rm -rf "$sandbox"' EXIT
trap 'rm -rf "$sandbox"; exit 130' INT
trap 'rm -rf "$sandbox"; exit 143' TERM
trap 'rm -rf "$sandbox"; exit 129' HUP

ok() {
    cases=$((cases + 1))
    printf 'ok   %s\n' "$1"
}
bad() {
    cases=$((cases + 1))
    fails=$((fails + 1))
    printf 'FAIL %s\n' "$1"
}
# An explicit if/else, never `A && ok || bad`: that idiom runs the failure
# branch when the SUCCESS branch fails, which is the "check that cannot fail"
# shape this whole file is about.
chk() {
    _name=$1
    shift
    if "$@"; then
        ok "$_name"
    else
        bad "$_name"
    fi
}

# Is the cgroup cage available here? Cases that can only be decided from the
# cgroup's own oom_kill counter skip without it, VISIBLY — a silent skip is
# the failure mode this whole suite is about.
velo_scope_available() {
    sh -c ". $self/memcap.sh; velo_memcap_have_scope" >/dev/null 2>&1
}

# A directory with the repo shape teeth_run.sh -d insists on, plus a stand-in
# "binary" under build/.
make_copy() {
    _dir=$1
    mkdir -p "$_dir/src/velo" "$_dir/build"
    : >"$_dir/CMakeLists.txt"
    printf '#!/bin/sh\nexit 0\n' >"$_dir/build/bin"
    chmod +x "$_dir/build/bin"
}

# teeth_run.sh with the fixed sandbox arguments. Prints nothing; the caller
# reads $? and any marker files.
tr_run() {
    _dir=$1
    shift
    sh "$self/teeth_run.sh" -d "$_dir" "$@" >"$sandbox/out" 2>&1
}

# Like tr_run, but for cases naming files to revert against a -d copy that IS
# a git repo (velo_teeth_revert reads "HEAD:<path>" from the CALLER's cwd, not
# from the copy — see cases 23-24, which cd first for exactly this reason).
# Run from anywhere else, "HEAD" would resolve against whatever repo happens
# to contain the CURRENT directory instead of $_dir's own history.
tr_run_in() {
    _dir=$1
    shift
    (cd "$_dir" && sh "$self/teeth_run.sh" -d "$_dir" "$@") \
        >"$sandbox/out" 2>&1
}

copy=$sandbox/copy
make_copy "$copy"

# --- 1-2. THE STALE-BINARY TRAP: refuse, and run NOTHING ---------------------
# The recorded incident: a restore that preserved file mtimes made the rebuild
# a silent no-op, so the teeth run executed an UN-NEUTERED binary and reported
# "no teeth". `-B true` is that no-op build. The marker proves the refusal
# happens BEFORE the command, which is the half that matters — a warning
# printed after the run would still have produced the wrong answer.
rm -f "$sandbox/marker"
tr_run "$copy" -b build/bin -B 'true' -r "touch '$sandbox/marker'"
rc=$?
chk "stale binary refused with exit 92" [ "$rc" -eq 92 ]
chk "stale binary: the command never ran" [ ! -f "$sandbox/marker" ]

# --- 3. ...and a build that DOES refresh the binary is allowed through -------
# Guard the guard: without this, an arm that refused unconditionally would
# pass case 1 and be useless.
rm -f "$sandbox/marker"
tr_run "$copy" -b build/bin -B "touch build/bin" -r "touch '$sandbox/marker'"
rc=$?
if [ "$rc" -eq 0 ] && [ -f "$sandbox/marker" ]; then
    ok "a freshly built binary runs the command"
else
    bad "a freshly built binary runs the command (rc=$rc)"
fi

# --- 4. A binary the build never produced is the same refusal ---------------
tr_run "$copy" -b build/does_not_exist -B 'true' -r 'true'
chk "a missing binary is refused with 92" [ $? -eq 92 ]

# --- 5. EVERY named binary must be fresh, not just one -----------------------
# A build that refreshes some of what the command needs and not the rest is
# the same trap wearing a partial disguise, and an `if any` reading of the
# rule would wave it through.
printf '#!/bin/sh\nexit 0\n' >"$copy/build/bin2"
chmod +x "$copy/build/bin2"
tr_run "$copy" -b build/bin -b build/bin2 -B 'touch build/bin' -r 'true'
chk "one fresh binary does not excuse a stale sibling" [ $? -eq 92 ]
tr_run "$copy" -b build/bin -b build/bin2 \
    -B 'touch build/bin build/bin2' -r 'true'
chk "...and refreshing both is allowed through" [ $? -eq 0 ]

# --- 6. NO BINARY TO CHECK IS A REFUSAL, not a silent skip -------------------
# The guard that checks nothing is the failure mode; 95 says so out loud.
tr_run "$copy" -B 'true' -r 'true'
chk "no -b/-t named is refused with 95" [ $? -eq 95 ]

# --- 7. -d must have the repo shape -----------------------------------------
# So a typo cannot aim a build (and an rm -rf) at a home directory.
tr_run "$sandbox" -b build/bin -B 'true' -r 'true'
chk "-d at a non-repo-shaped dir is refused with 2" [ $? -eq 2 ]

# --- 8-9. THE MEMORY CAGE fires, and the box does not feel it ----------------
HOG='awk "BEGIN{s=\"x\";while(1){s=s s}}"'
start=$(date +%s 2>/dev/null || echo 0)
tr_run "$copy" -b build/bin -B 'touch build/bin' -m 256M -T 60 -r "$HOG"
rc=$?
chk "a memory runaway is a CAGE KILL (93), not an answer" [ "$rc" -eq 93 ]
# It must be killed BY THE MEMORY CAP, not merely be dead by the time the
# clock runs out. Without `MemorySwapMax=0` the cgroup pushes the runaway to
# swap and thrashes instead of killing it — MEASURED — and thrashing the box
# for the full 60 s is the outcome this cage exists to prevent, even though
# the exit code would be 93 either way.
grep -q 'memory cap' "$sandbox/out"
chk "the memory cap, not the clock, is what fired" [ $? -eq 0 ]
# ...and the MESSAGE alone does not separate them, which is why the clock
# below is asserted on. MEASURED: with `-p MemorySwapMax=0` dropped, the hog
# thrashes to swap for ~50 s per memory case and is EVENTUALLY OOM-killed —
# so the exit code is still 93 and the message still says "memory cap", and
# this whole suite goes from 4.1 s to 116 s while every case stays green.
# Elapsed time is the discriminator; `start` was captured above reaching for
# exactly this and then read by nothing for eight commits. 20 s is a ~40x
# margin over the two caged runs it spans, which take well under a second
# even under a 16-thread load.
elapsed=$(($(date +%s 2>/dev/null || echo 0) - start))
chk "the cap fired PROMPTLY, not after a swap thrash" [ "$elapsed" -lt 20 ]

# --- 10. THE RUNAWAY ONE LEVEL DOWN, which is the shape that actually occurs
# The kernel's cgroup OOM killer picks the HIGHEST-RSS process in the cgroup,
# and for every case this tooling exists for that is a GRANDCHILD — the
# generated program a harness spawned, not the harness. The harness survives,
# scores its case as failed, and reports an ordinary nonzero. MEASURED before
# the fix, over five identical runs: three classified as an ANSWER and two as
# a memory kill — a nondeterministic wrong answer in the direction that makes
# teeth.sh print "the test has teeth" on the strength of an OOM. The fix
# reads the cgroup's own `oom_kill` counter, so replant THAT and this case
# goes red while case 8 (whose hog is the top-level command) stays green.
if velo_scope_available; then
    tr_run "$copy" -b build/bin -B 'touch build/bin' -m 256M -T 60 \
        -r "sh -c '$HOG' ; exit 1"
    chk "a runaway in a GRANDCHILD is still a CAGE KILL" [ $? -eq 93 ]
else
    printf 'skip no cgroup cage; the grandchild verdict needs oom_kill\n'
fi

# --- 10b. ...INCLUDING where systemd will not keep the scope alive ----------
# The case above was a ~5 % flake on an idle box and 28-of-60 under load, and
# the cause was NOT the kernel: systemd's default `OOMPolicy=stop` STOPS the
# whole scope unit when the kernel OOM-kills anything in it, taking the shell
# that was about to read the cgroup's counter with it. memcap.sh asks for
# `OOMPolicy=continue`, and classifies a missing SENTINEL as a kill for the
# systemd that will not accept it. VELO_MEMCAP_NO_OOM_POLICY=1 reaches that
# second, weaker path — where every outcome must STILL be 93.
#
# ITS TEETH ARE PROBABILISTIC, AND IT IS NOT THE BELT'S PIN. On that path
# most runs lose the STATUS FILE outright and are caught by the arm that
# predates all of this; MEASURED against a deleted counter read, case 10
# reddened 4 of 4 runs and this one 2 of 4. It is kept because it is the only
# end-to-end exercise of the plain-scope fallback. 10c below is the belt's
# pin, and that one is deterministic.
if velo_scope_available; then
    VELO_MEMCAP_NO_OOM_POLICY=1 tr_run "$copy" -b build/bin \
        -B 'touch build/bin' -m 256M -T 60 -r "sh -c '$HOG' ; exit 1"
    chk "a grandchild runaway is a CAGE KILL without OOMPolicy too" [ $? -eq 93 ]
else
    printf 'skip no cgroup cage; the OOMPolicy fallback needs one\n'
fi

# --- 10b-cleanup. THE CAGE'S OWN SCOPE MUST NOT LINGER AS A FAILED UNIT
# (gitea #152) ----------------------------------------------------------------
# Placed HERE, after case 10b, not after case 8's ordinary `OOMPolicy=
# continue` runaway — review-caught by REPLANTING: deleting memcap.sh's
# `reset-failed` call entirely and running this suite twice still passed
# a copy of this check placed after case 8, 0 failed units both times.
# Instrumenting confirmed why: under `OOMPolicy=continue` (case 8's own
# arm, and case 10's) the kernel's OOM kill does NOT mark the scope UNIT
# itself failed on this systemd — only case 10b's `OOMPolicy=stop` fallback
# (`VELO_MEMCAP_NO_OOM_POLICY=1`, systemd's own default) does. So this is
# the one case whose own cage-kill can actually leave a failed unit behind,
# which is what gives the check something to find. `velo-memcap-*` is a
# prefix nothing else on the box uses, so it cannot be confused by an
# unrelated failed unit. Skips without the scope cage: the `ulimit`
# fallback creates no systemd unit at all.
if velo_scope_available; then
    systemctl --user list-units --type=scope --state=failed --no-legend \
        --plain 2>/dev/null | grep -q '^velo-memcap-'
    chk "the cage's own scope does not linger as a FAILED unit" [ $? -ne 0 ]
else
    printf 'skip no cgroup cage; nothing names a scope to check\n'
fi

# --- 10c. A LOST VERDICT IS A KILL, NOT AN ANSWER ---------------------------
# The belt itself, replanted deterministically: the race it covers is too rare
# for luck to exercise it.
# VELO_MEMCAP_TEST_LOSE_VERDICT=1 drops the reporting step exactly as a
# torn-down scope does — the command's own `exit 1` must NOT come back as an
# answer. Neuter the belt in velo_memcap_run and this reads 1.
if velo_scope_available; then
    VELO_MEMCAP_TEST_LOSE_VERDICT=1 tr_run "$copy" -b build/bin \
        -B 'touch build/bin' -r 'exit 1'
    chk "a lost cgroup verdict is a CAGE KILL, not the command's status" \
        [ $? -eq 93 ]
else
    printf 'skip no cgroup cage; the lost-verdict belt is scope-only\n'
fi

# --- 11. THE CLOCK fires, and is reported apart from the memory cap ----------
tr_run "$copy" -b build/bin -B 'touch build/bin' -T 2 -r 'sleep 30'
rc=$?
if [ "$rc" -eq 93 ] && grep -q 'wall clock' "$sandbox/out"; then
    ok "a hang is a CAGE KILL (93) naming the clock"
else
    bad "a hang is a CAGE KILL (93) naming the clock (rc=$rc)"
fi

# --- 12-13. A REAL ANSWER IS NOT A CAGE KILL ---------------------------------
# The direction that matters most: a teeth-check reads a nonzero status as
# "the test failed without the fix". Scoring the command's own verdict as a
# cage kill throws that answer away; scoring a cage kill as a verdict invents
# one. Both halves are pinned.
# `exit 42`, deliberately, not `false`: the status is recorded by a shell the
# command runs INSIDE, so a command that EXITS THAT SHELL would skip the
# recording and be misread as a memory kill.
tr_run "$copy" -b build/bin -B 'touch build/bin' -r 'exit 42'
chk "a command's own nonzero status passes through" [ $? -eq 42 ]
# ...and the same status arriving from one level down, which is the shape
# every real harness has.
tr_run "$copy" -b build/bin -B 'touch build/bin' -r 'sh -c "exit 7"'
chk "a nonzero status from a child passes through" [ $? -eq 7 ]

# --- 14-15. THE ASan RULE: refuse rather than cage it wrongly ----------------
# ASan reserves ~15 TB of shadow ADDRESS SPACE, so `ulimit -v` kills it before
# main. Where no cgroup cage exists, an instrumented run must be REFUSED (94)
# — a fallback would turn every such run into a phantom failure, which is a
# guard producing wrong answers rather than none.
# A subshell: an assignment before a FUNCTION call outlives the call in some
# shells (bash as sh, macOS's /bin/sh), and would reach every later case.
(
    export VELO_MEMCAP_NO_SCOPE=1 VELO_MEMCAP_NO_FOOTPRINT=1
    tr_run "$copy" -b build/bin -B 'touch build/bin' -A -r 'true'
)
chk "an instrumented run with no cgroup cage is refused with 94" [ $? -eq 94 ]

if velo_scope_available; then
    tr_run "$copy" -b build/bin -B 'touch build/bin' -A -r 'true'
    chk "an instrumented run WITH a cgroup cage is allowed" [ $? -eq 0 ]
else
    printf 'skip no systemd user scope here; cannot test the ASan-allowed path\n'
fi

# --- 15b-15c. THE SECOND MEMBER OF THE 94 CLASS: an accel-linked copy -------
# A `-DVELO_TENSOR_ACCEL=ON` build links a threaded OpenBLAS whose ELF
# constructor reserves > 4 GiB of ADDRESS SPACE before `main` (measured), so
# `ulimit -v` kills every binary it produces at startup. That failure is
# byte-identical to "the neutered fix failed", which this tool would score as
# TEETH — a confident wrong answer in the dangerous direction. So it must
# refuse, exactly as the ASan arm does, and it must NOT refuse when a cgroup
# cage is available.
printf 'VELO_HAVE_CBLAS:INTERNAL=1\n' >"$copy/build/CMakeCache.txt"
# A subshell, as in case 15.
(
    export VELO_MEMCAP_NO_SCOPE=1 VELO_MEMCAP_NO_FOOTPRINT=1
    tr_run "$copy" -b build/bin -B 'touch build/bin' -P -r 'true'
)
chk "an accel-linked copy with no cgroup cage is refused with 94" [ $? -eq 94 ]
if velo_scope_available; then
    tr_run "$copy" -b build/bin -B 'touch build/bin' -P -r 'true'
    chk "an accel-linked copy WITH a cgroup cage is allowed" [ $? -eq 0 ]
else
    printf 'skip no systemd user scope here; cannot test the accel-allowed path\n'
fi
rm -f "$copy/build/CMakeCache.txt"

# --- 16. The `ulimit` fallback still bounds a runaway ------------------------
# Weaker than the cgroup cage by construction (a failed malloc, not a kill),
# so this asserts only what it can: the runaway ENDS, and it ends nonzero.
VELO_MEMCAP_NO_SCOPE=1 tr_run "$copy" -b build/bin -B 'touch build/bin' \
    -m 256M -T 60 -r "$HOG"
chk "the ulimit fallback ends a runaway nonzero" [ $? -ne 0 ]

# --- 17. -j IS CLAMPED, and says so -----------------------------------------
# One of the three recorded OOM-kills was a full-parallelism build overlapping
# ctest's per-case compiles, so `-j$(nproc)` out of habit must not be honoured.
tr_run "$copy" -b build/bin -B 'touch build/bin' -j 64 -r 'true'
grep -q 'clamped to 8' "$sandbox/out"
chk "-j is clamped to 8, loudly" [ $? -eq 0 ]

# --- 18-21. Argument validation ---------------------------------------------
sh "$self/teeth_run.sh" -d "$copy" -b build/bin -B 'true' >/dev/null 2>&1
chk "a missing -r is refused with 2" [ $? -eq 2 ]
tr_run "$copy" -b build/bin -B 'true' -m nonsense -r 'true'
chk "a malformed -m is refused with 2" [ $? -eq 2 ]
tr_run "$copy" -b build/bin -B 'true' -T 0 -r 'true'
chk "a zero -T is refused with 2" [ $? -eq 2 ]
tr_run "$copy" -b build/bin -B 'true' -m 0 -r 'true'
chk "a zero -m is refused with 2 (there is no opt-out)" [ $? -eq 2 ]

# --- 22. A failing build never reaches the command --------------------------
rm -f "$sandbox/marker"
tr_run "$copy" -b build/bin -B 'false' -r "touch '$sandbox/marker'"
rc=$?
if [ "$rc" -eq 91 ] && [ ! -f "$sandbox/marker" ]; then
    ok "a failed build is 91 and the command never runs"
else
    bad "a failed build is 91 and the command never runs (rc=$rc)"
fi

# --- 23-24. THE REVERT: teeth_lib.sh puts HEAD's content back ---------------
# The half that decides WHAT a teeth-check tested. Run inside a throwaway git
# repo that is its own copy, so `git cat-file HEAD:` and the checkout agree.
repo=$sandbox/repo
make_copy "$repo"
(
    cd "$repo" || exit 1
    git init -q .
    echo committed >tracked.txt
    git add -A
    git -c user.email=t@t -c user.name=t commit -qm init
    echo worktree >tracked.txt
    echo brandnew >untracked.txt
) >/dev/null 2>&1
(cd "$repo" && sh "$self/teeth_run.sh" -d "$repo" -b build/bin \
    -B 'touch build/bin' -r 'cat tracked.txt' \
    tracked.txt untracked.txt) >"$sandbox/out" 2>&1
rc=$?
if [ "$rc" -eq 0 ] && grep -q '^committed$' "$sandbox/out"; then
    ok "a tracked file is reverted to HEAD in the copy"
else
    bad "a tracked file is reverted to HEAD in the copy (rc=$rc)"
fi
chk "a worktree-new file is removed in the copy" [ ! -f "$repo/untracked.txt" ]

# --- 24b-24e. GUARANTEE (5): -a proves the revert actually changed something
# The recorded gap: guarantee (2) proves the BINARY is fresh, but a `-r`
# command run against files already byte-identical to HEAD "reverts" nothing
# and still builds a fresh binary — freshness passes and the run reports a
# meaningless verdict. Replant it by neutering the -a check in teeth_run.sh
# and case 24b goes green when it should be red.

# 24b: the "fix" is already committed at HEAD, and revert-to-HEAD would
# still leave the marker in place — but the worktree ALSO carries a local
# edit beyond the marker, so this is not the byte-identical no-op guarantee
# (6) below refuses on its own; it is -a's OWN remaining case, where the
# file DID change (guarantee 6 lets it through) yet the fix's marker text
# is still present at HEAD. Must refuse (96) and the command must never run.
(
    cd "$repo" || exit 1
    printf 'MARKER_FIX\n' >tracked.txt
    git add -A
    git -c user.email=t@t -c user.name=t commit -qm 'marker already at HEAD'
    printf 'MARKER_FIX\na later local edit, so the worktree != HEAD\n' \
        >tracked.txt
) >/dev/null 2>&1
rm -f "$sandbox/marker2"
tr_run_in "$repo" -b build/bin -B 'touch build/bin' -a MARKER_FIX \
    -r "touch '$sandbox/marker2'" tracked.txt
rc=$?
chk "a no-op revert (marker already at HEAD) is refused with 96" \
    [ "$rc" -eq 96 ]
chk "...and the command never ran" [ ! -f "$sandbox/marker2" ]

# 24c: guard the guard. HEAD has no marker; the marker is only an UNCOMMITTED
# worktree edit (the shape a real teeth-check tests) — a real revert removes
# it, -a finds nothing, and the command runs.
(
    cd "$repo" || exit 1
    printf 'clean_head\n' >tracked.txt
    git add -A
    git -c user.email=t@t -c user.name=t commit -qm 'HEAD has no marker'
    printf 'MARKER_FIX applied here\n' >tracked.txt
) >/dev/null 2>&1
rm -f "$sandbox/marker2"
tr_run_in "$repo" -b build/bin -B 'touch build/bin' -a MARKER_FIX \
    -r "touch '$sandbox/marker2'" tracked.txt
rc=$?
if [ "$rc" -eq 0 ] && [ -f "$sandbox/marker2" ]; then
    ok "a real revert removes the marker and -a lets the run through"
else
    bad "a real revert removes the marker and -a lets the run through (rc=$rc)"
fi

# 24d: -a with no revert targets named is a usage error, not a silent
# non-check — there would be nothing for it to have checked.
tr_run "$copy" -b build/bin -B 'touch build/bin' -a MARKER_FIX -r 'true'
chk "-a with no files to revert is refused with 2" [ $? -eq 2 ]

# 24e: a revert target that did NOT exist at HEAD is REMOVED, not edited —
# -a must not check it (an absent file trivially "lacks" any marker, proving
# nothing), so the marker in its worktree content is irrelevant and the run
# proceeds. This is the documented "route a new-file slice through -d"
# case: -a is simply not the tool for it.
(
    cd "$repo" || exit 1
    printf 'MARKER_FIX\n' >untracked2.txt
) >/dev/null 2>&1
rm -f "$sandbox/marker2"
tr_run_in "$repo" -b build/bin -B 'touch build/bin' -a MARKER_FIX \
    -r "touch '$sandbox/marker2'" untracked2.txt
rc=$?
if [ "$rc" -eq 0 ] && [ -f "$sandbox/marker2" ] &&
    [ ! -f "$repo/untracked2.txt" ]; then
    ok "-a does not check a file the revert removed (new-file slice)"
else
    bad "-a does not check a file the revert removed (new-file slice) (rc=$rc)"
fi

# --- 24f-24n. GUARANTEE (6) and --from (gitea #318) --------------------------
# THE MOTIVATING CASE: a teeth-check run AFTER its own fix has already
# landed. HEAD IS the fix, so a plain HEAD-revert changes nothing — the
# recorded shape (guarantee 6) that must be refused rather than silently
# report a meaningless verdict. --from=<a commit before the fix> is the way
# out, and it must (a) actually change the content, (b) remove a file that
# did not exist yet at that older commit, exactly like a HEAD-revert does
# for a worktree-new file. A fresh repo, dedicated to this: one commit
# BEFORE the fix, one commit (HEAD) that IS the fix and also introduces a
# second file the pre-fix commit never had.
repo2=$sandbox/repo2
make_copy "$repo2"
(
    cd "$repo2" || exit 1
    git init -q .
    echo prefix >tracked.txt
    git add -A
    git -c user.email=t@t -c user.name=t commit -qm 'pre-fix'
) >/dev/null 2>&1
prefix_sha=$(cd "$repo2" && git rev-parse HEAD)
(
    cd "$repo2" || exit 1
    echo postfix >tracked.txt
    echo new-in-fix >added.txt
    git add -A
    git -c user.email=t@t -c user.name=t commit -qm 'the fix' >/dev/null
) >/dev/null 2>&1

# -d mode reverts INSIDE the given dir directly (there is no separate copy to
# discard), so a case that performs a real revert leaves repo2's worktree
# mutated for the NEXT case. Reset to HEAD's committed content (tracked.txt
# back to "postfix", added.txt recreated) before every case below that
# assumes the pristine "worktree == HEAD" starting point.
reset_repo2() {
    git -C "$repo2" reset -q --hard HEAD >/dev/null 2>&1
}

# 24f: the worktree matches HEAD exactly (the fix just landed, untouched
# since) — a default revert-to-HEAD is refused as a no-op, and the command
# never runs. Neuter guarantee (6) in teeth_run.sh and this goes green when
# it should be red.
rm -f "$sandbox/marker3"
tr_run_in "$repo2" -b build/bin -B 'touch build/bin' \
    -r "touch '$sandbox/marker3'" tracked.txt added.txt
rc=$?
chk "a HEAD revert with the fix already at HEAD is refused with 97" \
    [ "$rc" -eq 97 ]
chk "...and the command never ran" [ ! -f "$sandbox/marker3" ]
grep -q -- '--from' "$sandbox/out"
chk "...and the refusal's message points at --from" [ $? -eq 0 ]

# 24g: guard the guard, same shape as case 3 above — a real difference from
# the tree-ish must NOT be refused as a no-op. Note "=": only the "=" form
# is accepted (see 24l-24n below for why the two-token form is refused
# outright rather than guessed at).
reset_repo2
rm -f "$sandbox/marker3"
tr_run_in "$repo2" -b build/bin -B 'touch build/bin' --from="$prefix_sha" \
    -r "touch '$sandbox/marker3'" tracked.txt added.txt
rc=$?
chk "...but --from=<earlier commit> is NOT a no-op" [ "$rc" -eq 0 ]
chk "...and the command DID run" [ -f "$sandbox/marker3" ]

# 24h: --from actually reverts the CONTENT, not just the freshness stamp —
# the copy must read back the PRE-FIX text, not HEAD's. -d reverted IN
# PLACE above, so start from a clean HEAD again or this would now be a
# genuine no-op (repo2 already matches prefix_sha after case 24g's revert).
reset_repo2
tr_run_in "$repo2" -b build/bin -B 'touch build/bin' --from="$prefix_sha" \
    -r 'cat tracked.txt' tracked.txt added.txt
rc=$?
if [ "$rc" -eq 0 ] && grep -q '^prefix$' "$sandbox/out"; then
    ok "--from=<commit> reverts to that commit's content, not HEAD's"
else
    bad "--from=<commit> reverts to that commit's content, not HEAD's (rc=$rc)"
fi

# 24i: a file that did not exist yet at the --from commit is REMOVED in the
# copy, exactly as a worktree-new file is removed against HEAD (cases
# 23-24) — added.txt postdates prefix_sha. Same reset, same reason.
reset_repo2
tr_run_in "$repo2" -b build/bin -B 'touch build/bin' --from="$prefix_sha" \
    -r 'test -f added.txt && echo PRESENT || echo ABSENT' \
    tracked.txt added.txt
rc=$?
if [ "$rc" -eq 0 ] && grep -q '^ABSENT$' "$sandbox/out"; then
    ok "a file absent at --from's commit is removed in the copy"
else
    bad "a file absent at --from's commit is removed in the copy (rc=$rc)"
fi
reset_repo2 # leave repo2 clean; nothing after this relies on its state

# 24j: a bare --from as the LAST token, nothing following it at all, is a
# usage error.
tr_run "$copy" -b build/bin -B 'touch build/bin' -r 'true' --from
chk "a bare, trailing --from is refused with 2" [ $? -eq 2 ]

# 24k: --from=<empty> is refused too (the non-empty check below the parse
# loop), not treated as "use HEAD".
tr_run "$copy" -b build/bin -B 'touch build/bin' --from= -r 'true'
chk "--from= with an empty value is refused with 2" [ $? -eq 2 ]

# 24l-24n (gitea #318): a two-token "--from <value>" form would silently
# borrow the NEXT token as its value, whatever it was. Two shapes, both
# closed by refusing the bare form outright rather than guessing:

# 24l: --from immediately followed by ANOTHER FLAG would set from="-r"
# and leave -r without its own argument ("-r is required" instead of the true
# "--from needs a value"). It is refused immediately, naming --from.
tr_run "$copy" -b build/bin -B 'touch build/bin' --from -r 'true'
rc=$?
if [ "$rc" -eq 2 ] && grep -q -- '--from needs a value' "$sandbox/out"; then
    ok "--from immediately followed by another flag is refused, naming --from"
else
    bad "--from immediately followed by another flag is refused, naming --from (rc=$rc)"
fi

# 24m: THE DANGEROUS SHAPE — --from immediately followed by a REVERT-TARGET
# FILE would silently swallow that file as the "tree-ish", leaving ZERO
# files to revert: guarantee (6)'s whole `if [ $# -ge 1 ]` block never runs,
# so there is no revert, no refusal, and no error — the command executes
# with NOTHING reverted and exit 0, exactly the confident-but-meaningless-
# verdict class this option exists to close. Neuter the bare "--from" arm
# (route it back to the two-token form) and this goes green when it must
# be red: rc becomes 0 and the marker gets touched.
reset_repo2
rm -f "$sandbox/marker3"
tr_run_in "$repo2" -b build/bin -B 'touch build/bin' \
    -r "touch '$sandbox/marker3'" --from tracked.txt added.txt
rc=$?
chk "--from immediately followed by a revert-target file is refused with 2" \
    [ "$rc" -eq 2 ]
chk "...and the command never ran (nothing silently un-reverted)" \
    [ ! -f "$sandbox/marker3" ]

# 24n: ...and the real files are untouched too — the old bug's "absent at
# treeish" branch would have REMOVED one of them rather than reverting it.
chk "...and repo2's tracked.txt survives, unremoved" [ -f "$repo2/tracked.txt" ]
chk "...and repo2's added.txt survives, unremoved" [ -f "$repo2/added.txt" ]
reset_repo2

# 24o. teeth.sh (tools/teeth.sh) shares the SAME velo_teeth_revert_would_-
# noop through teeth_lib.sh, so the guarantee itself is already covered by
# 24f-24i above (one library, one behaviour). teeth.sh has no -d — it
# always copies the AMBIENT repo via scratch_copy.sh, which this sandboxed
# suite must not do (it would touch the real VELO_SCRATCH). What IS safe to
# check from here, with no git worktree and no copy involved, is that its
# own --from option-parsing is wired the same way: a bare --from (with or
# without a following token) is refused with 2 before any of that
# machinery runs, never guessed at.
sh "$self/teeth.sh" --from >"$sandbox/out" 2>&1
rc=$?
if [ "$rc" -eq 2 ] && grep -q -- '--from needs a value' "$sandbox/out"; then
    ok "teeth.sh: a bare --from is refused with 2, naming itself"
else
    bad "teeth.sh: a bare --from is refused with 2, naming itself (rc=$rc)"
fi
sh "$self/teeth.sh" --from -r 'true' >"$sandbox/out" 2>&1
rc=$?
if [ "$rc" -eq 2 ] && grep -q -- '--from needs a value' "$sandbox/out"; then
    ok "teeth.sh: --from followed by another flag is refused, not guessed at"
else
    bad "teeth.sh: --from followed by another flag is refused, not guessed at (rc=$rc)"
fi

# --- 25-27. memcap.sh's size parsing ----------------------------------------
# The cap is only as good as the number it is handed, and a silently
# mis-parsed size is a silently wrong cap.
kb=$(sh -c ". $self/memcap.sh; velo_memcap_size_to_kb 8G" 2>/dev/null)
chk "8G parses to 8388608 KB" [ "$kb" = 8388608 ]
kb=$(sh -c ". $self/memcap.sh; velo_memcap_size_to_kb 512M" 2>/dev/null)
chk "512M parses to 524288 KB" [ "$kb" = 524288 ]
sh -c ". $self/memcap.sh; velo_memcap_size_to_kb 8Q" >/dev/null 2>&1
chk "a malformed size is rejected" [ $? -ne 0 ]

# --- 28-33. velo_memcap_run_capped, the SWEEP GATES' cage --------------------
# The five sweep gates (perf_smoke.sh, perf_smoke_run.sh, count_native.sh,
# cmake_lib_gate.sh, emit_link_gate.sh) all cage through this one function, and
# it grew a cgroup arm so that an accel-linked `velo` — whose OpenBLAS reserves
# > 4 GiB of ADDRESS SPACE before `main` — can start inside a cap at all. Both
# arms are replanted here, because the fallback is otherwise unreachable on a
# box with a session bus and the scope arm unreachable on one without.
#
# The gates read a cage kill off the STATUS, so what is asserted is the
# translation velo_memcap_run_capped promises: 137 for memory, 124 for the
# clock, the command's own status otherwise. A version that returned a scope's
# raw status would report 15 for an OOM kill on this box, which is what these
# cases exist to keep from happening quietly.
# `velo_memcap_guard_none` stands in for the startup declaration every real
# gate makes with its velo binary; these cases run `sh`/`awk`, not velo. The
# declaration is MANDATORY (case 35 below pins that), so leaving it out here
# would make every case in this block fail for the wrong reason.
capped() {
    # $1 = extra env, $2 = mem_kb, $3 = secs, $4 = command
    env $1 sh -c ". $self/memcap.sh; velo_memcap_guard_none; \
velo_memcap_run_capped '$sandbox/cap.rc' $2 $3 '$4' >/dev/null 2>&1" \
        >/dev/null 2>&1
}

capped VELO_MEMCAP_NO_SCOPE=1 262144 60 'exit 7'
chk "run_capped: the ulimit arm passes a command's own status through" \
    [ $? -eq 7 ]
capped VELO_MEMCAP_NO_SCOPE=1 262144 60 "$HOG"
chk "run_capped: the ulimit arm ends a runaway nonzero" [ $? -ne 0 ]
capped VELO_MEMCAP_NO_SCOPE=1 262144 2 'sleep 30'
chk "run_capped: the ulimit arm reports the clock as 124" [ $? -eq 124 ]

if velo_scope_available; then
    capped VELO_MEMCAP_DUMMY=1 262144 60 'exit 7'
    chk "run_capped: the scope arm passes a command's own status through" \
        [ $? -eq 7 ]
    capped VELO_MEMCAP_DUMMY=1 262144 60 "$HOG"
    chk "run_capped: the scope arm ends a runaway nonzero" [ $? -ne 0 ]
    # THE TRANSLATION ITSELF, and it needs the deterministic seam rather than
    # a real runaway. MEASURED while writing this: with the translation
    # deleted, a real runaway's raw status under the scope was 137 anyway on
    # that run — the very coincidence velo_memcap_run's header documents
    # (137/143/15 across otherwise identical runs), so `== 137` on a runaway
    # is a case that passes its own neutering by luck. VELO_MEMCAP_TEST_LOSE_-
    # VERDICT=1 makes velo_memcap_run report a cage kill for a command that
    # cleanly `exit 7`s, so the two answers are 137 (translated) and 0
    # (untranslated) with nothing in between.
    capped VELO_MEMCAP_TEST_LOSE_VERDICT=1 262144 60 'exit 7'
    chk "run_capped: a cage kill is translated to 137, not passed through" \
        [ $? -eq 137 ]
    capped VELO_MEMCAP_DUMMY=1 262144 2 'sleep 30'
    chk "run_capped: the scope arm reports the clock as 124" [ $? -eq 124 ]
    # gitea #531: a command that merely RETURNS 137 / 143 (nothing was
    # OOM-killed: the cgroup's counter reads 0) is an ANSWER, not a memory
    # kill. Read through velo_memcap_run itself so the verdict is
    # VELO_MEMCAP_KILL, which run_capped's 137 spelling cannot tell apart.
    # Tiny bound (256M, 30 s); the command allocates nothing.
    for ret in 137 143; do
        verdict=$(sh -c ". $self/memcap.sh; \
velo_memcap_run scope 256M 262144 30 '$sandbox/ret.rc' 'exit $ret' \
    && echo \"answer rc=\$VELO_MEMCAP_RC\" || echo \"kill=\$VELO_MEMCAP_KILL\"" \
            2>/dev/null | head -c 200)
        chk "run: a RETURNED $ret is an answer, not a cage kill ($verdict)" \
            [ "$verdict" = "answer rc=$ret" ]
    done
    # gitea #1635: a command SIGKILLed by something other than the cage is no
    # cage kill. After a PLAIN velo_memcap_run the outcome and the cause read
    # the cgroup's evidence (the cage is named by the run itself), so the 137
    # is `exited`/`signal`, never `memory`, and its cause names no cage.
    echo 'kill -9 $$' >"$sandbox/k9.sh"
    verdict=$(sh -c ". $self/memcap.sh; \
velo_memcap_run scope 256M 262144 30 '$sandbox/k9.rc' 'sh $sandbox/k9.sh' \
    && echo \"rc=\$VELO_MEMCAP_RC \$(velo_memcap_outcome \$VELO_MEMCAP_RC) \
\$(velo_memcap_cause \$VELO_MEMCAP_RC 30 262144)\" || echo \"kill=\$VELO_MEMCAP_KILL\"" \
        2>/dev/null | head -c 200)
    chk "run: a non-cage SIGKILL is not read as a memory kill ($verdict)" \
        [ "$verdict" = "rc=137 exited signal 9, which the cage did not send" ]
else
    printf 'skip no systemd user scope here; run_capped scope arm untested\n'
fi

# --- 34. A NON-NUMERIC CAP IS REFUSED, never run uncapped -------------------
# The measured reason is in velo_memcap_run_ulimit's header: `[ notanumber
# -gt 0 ]` reads FALSE, the `ulimit` is skipped, and the child runs UNCAPPED
# with the complaint going to a stderr every caller redirects away. Silently
# uncapped is the one outcome worse than no cap.
capped VELO_MEMCAP_DUMMY=1 notanumber 60 'exit 7'
chk "run_capped: a non-numeric cap exits 2 rather than running uncapped" \
    [ $? -eq 2 ]

# --- 35. THE DECLARATION IS MANDATORY --------------------------------------
# A caller that never declares its binary cannot be told whether the `ulimit`
# fallback is a legal cage for the child, and "cannot know" must not read as
# "safe" — that was the review Blocker's shape, three callers patched one at a
# time while a fourth would have shipped without. So an undeclared call is
# refused outright, which is what makes a NEW gate fail loudly instead of
# quietly lacking the guard. Delete the arm in velo_memcap_run_capped and this
# reads 7.
sh -c ". $self/memcap.sh; velo_memcap_run_capped '$sandbox/cap.rc' \
262144 60 'exit 7' >/dev/null 2>&1" >/dev/null 2>&1
chk "run_capped: an UNDECLARED caller is refused with 2" [ $? -eq 2 ]

# --- 36-39. THE RESERVES-ADDRESS-SPACE REFUSAL, BOTH DIRECTIONS ------------
# THE BUG BEING REPLANTED, in the reviewer's own words: with an accel-linked
# binary and no session bus, `ulimit -v` kills every child before `main` with
# rc=1, and rc=1 is the IGNORABLE class in perf_smoke.sh and parity.sh alike —
# so both passed GREEN over runs that never happened (reproduced with the real
# binary: perf_smoke EXIT=0 over 168 dead emits). The refusal must fire on
# exactly that combination, and the MUST-NOT-FIRE half matters just as much:
# a default build must still run under the fallback, and an accel build must
# still run wherever the scope cage is available.
#
# A stand-in "binary" rather than a real accel velo, because the sniff is a
# DT_NEEDED string match and this suite must not require a CBLAS on the box.
# The pattern is `lib(openblas|cblas|blas)\.so`; measured 1 hit on a real
# accel velo, 0 on the default one.
printf 'ELF stand-in with libopenblas.so.0 among its strings\n' \
    >"$sandbox/fakeaccel"
printf 'ELF stand-in with nothing of the sort\n' >"$sandbox/fakeplain"

sh -c ". $self/memcap.sh; velo_memcap_guard_binary '$sandbox/fakeaccel'" \
    >/dev/null 2>&1
guard_rc_scope=$?
VELO_MEMCAP_NO_SCOPE=1 VELO_MEMCAP_NO_FOOTPRINT=1 sh -c \
    ". $self/memcap.sh; velo_memcap_guard_binary '$sandbox/fakeaccel'" \
    >/dev/null 2>&1
chk "guard: a reserving binary + the ulimit fallback is refused with 2" \
    [ $? -eq 2 ]
VELO_MEMCAP_NO_SCOPE=1 sh -c \
    ". $self/memcap.sh; velo_memcap_guard_binary '$sandbox/fakeplain'" \
    >/dev/null 2>&1
chk "guard: a PLAIN binary under the same fallback is NOT refused" \
    [ $? -eq 0 ]
if velo_scope_available; then
    chk "guard: a reserving binary WITH a cgroup cage is NOT refused" \
        [ "$guard_rc_scope" -eq 0 ]
else
    printf 'skip no systemd user scope here; cannot test the allowed path\n'
fi
# ...and the refusal must reach a READER. A guard that exits 2 while saying
# nothing sends whoever meets it looking for a usage error.
VELO_MEMCAP_NO_SCOPE=1 VELO_MEMCAP_NO_FOOTPRINT=1 sh -c \
    ". $self/memcap.sh; velo_memcap_guard_binary '$sandbox/fakeaccel'" \
    2>"$sandbox/guard.err" >/dev/null
grep -q 'REFUSING TO RUN' "$sandbox/guard.err"
chk "guard: the refusal names itself on stderr" [ $? -eq 0 ]

printf '\nteeth_run_selftest: %d cases, %d failed\n' "$cases" "$fails"
[ "$fails" -eq 0 ] || exit 1
