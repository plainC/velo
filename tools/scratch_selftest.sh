#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for the scratch-root tooling (scratch_root.sh / scratch_gc.sh /
# scratch_copy.sh). Registered as the ctest case `scratch_tooling`.
#
# WHY THIS EXISTS: the scratch tooling's whole job is to protect the directory
# reviewers keep in-flight work in, and its first review found TWO argument-
# handling defects that a ten-line smoke test would have caught — a typo'd age
# (`scratch_gc.sh 24h`) escalating to "delete everything including live
# copies", and a tmpfs warning that no caller invoked. Both were guards that
# could not fail. This file makes each of them fail on demand: replant either
# defect and cases 4-7 (or case 9) go red. Verified by actually replanting
# both, not by assuming.
#
# Every case runs against a THROWAWAY VELO_SCRATCH under a mktemp dir, never
# the real scratch root, so the suite can never eat somebody's review copy.
set -u

self=$(cd "$(dirname "$0")" && pwd)
fails=0
cases=0

# The sandbox goes on /var/tmp, not /tmp, and NOT merely to honour the policy
# this suite tests: case 10 asserts the tooling is SILENT on a disk-backed
# root, so a sandbox on a tmpfs makes that case fail for the wrong reason.
# (It did, on the very first run — the suite caught its own defect.) Case 10
# also skips if this turns out RAM-backed, so the suite stays honest on hosts
# where /var/tmp is a tmpfs too.
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_scratch_selftest_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT

ok() {
    cases=$((cases + 1))
    printf 'ok   %s\n' "$1"
}
bad() {
    cases=$((cases + 1))
    fails=$((fails + 1))
    printf 'FAIL %s\n' "$1"
}
# chk "<name>" <command...> — an explicit if/else, not `A && ok || bad`:
# that idiom runs the failure branch when the SUCCESS branch fails, which is
# exactly the "a check that cannot fail" shape this repo keeps paying for.
chk() {
    _name=$1
    shift
    if "$@"; then
        ok "$_name"
    else
        bad "$_name"
    fi
}

# Build a directory that passes the repo-shape test, with a chosen age.
make_copy() {
    _dir=$1
    _age=$2 # e.g. '3 days ago', or '' for now
    mkdir -p "$_dir/src/velo" "$_dir/build"
    : >"$_dir/CMakeLists.txt"
    : >"$_dir/build/artifact.o"
    if [ -n "$_age" ]; then
        find "$_dir" -exec touch -d "$_age" {} +
    fi
}

root=$sandbox/scratch
mkdir -p "$root"

# --- 1. The GC prunes a stale repo copy, and only that -----------------------
make_copy "$root/stale" '3 days ago'
mkdir -p "$root/notes"
echo keep >"$root/notes/notes.txt" # no CMakeLists.txt -> not a copy
VELO_SCRATCH=$root sh "$self/scratch_gc.sh" 24 >/dev/null 2>&1
chk "gc removes a stale repo copy" [ ! -d "$root/stale" ]
chk "gc spares a non-repo directory" [ -f "$root/notes/notes.txt" ]

# --- 2. A FRESH copy survives ------------------------------------------------
make_copy "$root/fresh" ''
VELO_SCRATCH=$root sh "$self/scratch_gc.sh" 24 >/dev/null 2>&1
chk "gc spares a fresh copy" [ -d "$root/fresh" ]

# --- 3. A copy being BUILT IN survives, even with an old top dir --------------
# The regression: ageing by the top directory's mtime alone prunes a copy that
# a build is actively writing into, because a build never touches $d itself.
make_copy "$root/building" '3 days ago'
touch "$root/building/build/artifact.o" # "the build just wrote this"
VELO_SCRATCH=$root sh "$self/scratch_gc.sh" 24 >/dev/null 2>&1
chk "gc spares a copy with recent activity inside" [ -d "$root/building" ]
rm -rf "$root/building"

# --- 4-6. A NON-NUMERIC age is REFUSED, and deletes nothing ------------------
# The Blocker: `[ "$hours" -gt 0 ]` returns 2 on a bad integer, which as an
# `if` condition reads FALSE — the "remove everything" branch. So `24h`,
# `--help` or `2d` silently wiped live copies and exited 0.
for badarg in 24h 2d xyz; do
    make_copy "$root/live" ''
    VELO_SCRATCH=$root sh "$self/scratch_gc.sh" "$badarg" >/dev/null 2>&1
    rc=$?
    if [ "$rc" -eq 2 ] && [ -d "$root/live" ]; then
        ok "gc refuses non-numeric age '$badarg' and deletes nothing"
    else
        bad "gc refuses non-numeric age '$badarg' (rc=$rc, copy gone?)"
    fi
    rm -rf "$root/live"
done

# --- 7. An unknown OPTION is refused ----------------------------------------
make_copy "$root/live" ''
VELO_SCRATCH=$root sh "$self/scratch_gc.sh" --help >/dev/null 2>&1
rc=$?
if [ "$rc" -eq 2 ] && [ -d "$root/live" ]; then
    ok "gc refuses an unknown option and deletes nothing"
else
    bad "gc refuses an unknown option and deletes nothing (rc=$rc)"
fi
rm -rf "$root/live"

# --- 8. -n is a DRY RUN in EITHER argument order ------------------------------
# The regression: -n honoured only in position 1, so `scratch_gc.sh 24 -n`
# really deleted while looking like a preview.
for args in "-n 24" "24 -n"; do
    make_copy "$root/stale2" '3 days ago'
    # shellcheck disable=SC2086 # deliberate split: two args under test
    VELO_SCRATCH=$root sh "$self/scratch_gc.sh" $args >/dev/null 2>&1
    chk "gc -n is a dry run ('$args')" [ -d "$root/stale2" ]
    rm -rf "$root/stale2"
done

# --- 9. hours=0 really does remove everything --------------------------------
make_copy "$root/any" ''
VELO_SCRATCH=$root sh "$self/scratch_gc.sh" 0 >/dev/null 2>&1
chk "gc 0 removes even a fresh copy" [ ! -d "$root/any" ]

# --- 10. Stray verify logs are swept -----------------------------------------
: >"$root/velo_verify_ctest.999.log"
VELO_SCRATCH=$root sh "$self/scratch_gc.sh" 0 >/dev/null 2>&1
chk "gc sweeps stray verify logs" [ ! -f "$root/velo_verify_ctest.999.log" ]

# --- 11. The tmpfs warning FIRES, and via the SOURCE PATH ---------------------
# The Blocker: the warning function existed but had zero callers, so the guard
# against pointing VELO_SCRATCH back at a RAM disk could never fire. Test the
# SOURCE, not the function — that is exactly the distinction that was missed.
tmpfs_dir=$(df -PT /dev/shm 2>/dev/null |
    awk 'NR==2 && ($2=="tmpfs"||$2=="ramfs") {print "/dev/shm"}')
if [ -n "$tmpfs_dir" ]; then
    warn=$(VELO_SCRATCH=$tmpfs_dir/velo_selftest_probe \
        sh -c ". $self/scratch_root.sh" 2>&1)
    rmdir "$tmpfs_dir/velo_selftest_probe" 2>/dev/null
    case $warn in
    *WARNING*RAM-backed*) ok "sourcing warns when the scratch root is a tmpfs" ;;
    *) bad "sourcing warns when the scratch root is a tmpfs (got: $warn)" ;;
    esac
else
    printf 'skip no tmpfs available to probe the RAM-backed warning\n'
fi

# --- 12. A disk-backed root does NOT warn ------------------------------------
# Guard the guard: assert the sandbox really is on disk before concluding
# anything from silence, or a RAM-backed /var/tmp turns this into a spurious
# failure — and a "passing" version of it would prove nothing at all.
root_fs=$(df -PT "$root" 2>/dev/null | awk 'NR==2 {print $2}')
case $root_fs in
tmpfs | ramfs)
    printf 'skip sandbox is %s; cannot test the disk-backed quiet path\n' "$root_fs"
    ;;
*)
    warn=$(VELO_SCRATCH=$root sh -c ". $self/scratch_root.sh" 2>&1)
    if [ -z "$warn" ]; then
        ok "sourcing is silent on a disk-backed root"
    else
        bad "sourcing is silent on a disk-backed root (got: $warn)"
    fi
    ;;
esac

# --- 13. The space check REFUSES when the demand cannot be met ---------------
VELO_SCRATCH=$root sh -c \
    ". $self/scratch_root.sh; velo_scratch_require_space 999999999" >/dev/null 2>&1
chk "space check refuses an impossible demand" [ $? -ne 0 ]

# --- 14. ...and PASSES a satisfiable one -------------------------------------
VELO_SCRATCH=$root sh -c \
    ". $self/scratch_root.sh; velo_scratch_require_space 1" >/dev/null 2>&1
chk "space check passes a satisfiable demand" [ $? -eq 0 ]

# --- 14b. A failed verify run keeps its log readable (gitea #852) -----------
# verify.sh's exit trap deletes its per-run logs, so the log a red rung names
# must have been copied beside the build dir first; a fresh run clears the old
# copies. Drive the helper verify.sh's die() calls, then the trap's rm.
vk=$sandbox/verifykeep
mkdir -p "$vk/build"
printf 'file.c:1:1: error: planted tidy finding\n' >"$vk/tidy.log"
: >"$vk/empty.log"
(
    . "$self/verify_keep_logs.sh"
    verify_keep_failed_logs "$vk/build" tidy="$vk/tidy.log" \
        build="$vk/empty.log" ctest="$vk/absent.log"
)
rm -f "$vk/tidy.log" "$vk/empty.log"
chk "a failed run's tidy log outlives the per-run log" \
    grep -q 'planted tidy finding' "$vk/build/verify-failed.tidy.log"
chk "an empty or absent log is not kept" \
    sh -c "[ ! -e $vk/build/verify-failed.build.log ] \
        && [ ! -e $vk/build/verify-failed.ctest.log ]"
(
    . "$self/verify_keep_logs.sh"
    verify_clear_failed_logs "$vk/build"
)
chk "a fresh run clears the kept logs" \
    [ ! -e "$vk/build/verify-failed.tidy.log" ]
chk "verify.sh keeps the logs in die() and names the kept path" \
    sh -c "grep -q 'verify_keep_failed_logs \"\$bdir\"' $self/verify.sh \
        && grep -q 'verify-failed.tidy.log' $self/verify.sh"

# --- 15. parity.sh / parity-asan.sh compile on the scratch root (gitea #475) --
# They used a bare `mktemp -d` (/tmp = tmpfs = RAM). Drive parity.sh with a
# fake emitter and a fake cc that records where the compile dir is and keeps
# going so the dir exists while cc runs; then assert (a) it was under
# $VELO_SCRATCH and (b) it is gone afterwards, on a normal exit AND when the
# script is TERMinated mid-compile.
# (The tools that hold only small text files -- extern_ticks, gi_bind, velofmt_
# inplace, check_loopback_ports, the check_*_fresh gates and the selftests --
# keep a plain mktemp on purpose; the tools grepped below hold compiled
# artifacts.)
chk "build-artifact tools have no bare mktemp -d" \
    sh -c "cd $self && ! grep -n 'mktemp -d)\|mktemp -d \"\\\${TMPDIR' parity.sh parity-asan.sh cores_sweep.sh rss_pin.sh tsan_cores.sh latency_report.sh perf_smoke_run.sh check_frame_budget.sh"
pt=$sandbox/parity
mkdir -p "$pt/lib" "$pt/scr"
: >"$pt/lib/libvelo_core.a"
: >"$pt/lib/libvelo_lib.a"
: >"$pt/lib/libvelo_lang_rt.a"
printf '#!/bin/sh\necho "int x;"\n' >"$pt/velo"
cat >"$pt/cc" <<'EOF2'
#!/bin/sh
case "$*" in *"-x c -"*) cat >/dev/null; exit 0 ;; esac
echo "$@" >>"$CCLOG"
[ -n "${CC_HANG:-}" ] && { echo $$ >"$CCLOG.pid"; exec sleep 5; }
exit 1
EOF2
chmod +x "$pt/velo" "$pt/cc"
printf 'task main()\n' >"$pt/p.velo"
run_parity() {
    CCLOG=$pt/log VELO_PARITY_LIBDIR=$pt/lib VELO_SCRATCH=$pt/scr \
        VELO_BIN=$pt/velo CC=$pt/cc exec sh "$self/parity.sh" "$pt/p.velo"
}
: >"$pt/log"
(run_parity) >/dev/null 2>&1
chk "parity.sh compiles under VELO_SCRATCH" grep -q "$pt/scr/velo_parity_" "$pt/log"
chk "parity.sh removes its compile dir on exit" \
    sh -c "[ -z \"\$(ls -A $pt/scr)\" ]"
: >"$pt/log"
CC_HANG=1 run_parity >/dev/null 2>&1 &
ppid=$!
n=0
while [ ! -s "$pt/log.pid" ] && [ "$n" -lt 100 ]; do
    sleep 0.1
    n=$((n + 1))
done
# A terminal ^C/TERM reaches the whole process group; mimic that by killing
# the hung cc too, since sh runs its trap only once the foreground child ends.
kill -TERM "$ppid" 2>/dev/null
[ -s "$pt/log.pid" ] && kill -TERM "$(cat "$pt/log.pid")" 2>/dev/null
wait "$ppid" 2>/dev/null
chk "parity.sh reached cc before the TERM" [ -s "$pt/log.pid" ]
chk "parity.sh removes its compile dir when TERMinated mid-compile" \
    sh -c "[ -z \"\$(ls -A $pt/scr)\" ]"

# parity-asan.sh: same fake emitter / cc, plus a fake instrumented-lib dir.
mkdir -p "$pt/asan/src"
: >"$pt/asan/src/libvelo_core.a"
: >"$pt/asan/src/libvelo_lib.a"
: >"$pt/asan/src/libvelo_lang_rt.a"
: >"$pt/log"
(CCLOG=$pt/log VELO_ASAN_BUILD=$pt/asan VELO_SCRATCH=$pt/scr \
    VELO_BIN=$pt/velo CC=$pt/cc exec sh "$self/parity-asan.sh" "$pt/p.velo") \
    >/dev/null 2>&1
chk "parity-asan.sh compiles under VELO_SCRATCH" grep -q "$pt/scr/velo_parity_asan_" "$pt/log"
chk "parity-asan.sh removes its compile dir on exit" \
    sh -c "[ -z \"\$(ls -A $pt/scr)\" ]"
: >"$pt/log"
rm -f "$pt/log.pid"
(CC_HANG=1 CCLOG=$pt/log VELO_ASAN_BUILD=$pt/asan VELO_SCRATCH=$pt/scr \
    VELO_BIN=$pt/velo CC=$pt/cc exec sh "$self/parity-asan.sh" "$pt/p.velo") \
    >/dev/null 2>&1 &
apid=$!
n=0
while [ ! -s "$pt/log.pid" ] && [ "$n" -lt 100 ]; do
    sleep 0.1
    n=$((n + 1))
done
kill -TERM "$apid" 2>/dev/null
[ -s "$pt/log.pid" ] && kill -TERM "$(cat "$pt/log.pid")" 2>/dev/null
wait "$apid" 2>/dev/null
chk "parity-asan.sh reached cc before the TERM" [ -s "$pt/log.pid" ]
chk "parity-asan.sh removes its compile dir when TERMinated mid-compile" \
    sh -c "[ -z \"\$(ls -A $pt/scr)\" ]"

# --- 16. A copy of a worktree or submodule owns its git state (gitea #1542) --
# Their .git is a file naming a git dir the source owns; copied as is, a teeth
# revert in the copy (`git checkout <rev> -- f`) would rewrite the source's
# index and a commit in the copy would move the source's branch. Three
# sources: a worktree of a clone, a worktree of a bare repo (core.bare must
# not reach the copy) and a submodule (nor its relative core.worktree).
wt=$sandbox/wt
mkdir -p "$wt/main/tools"
cp "$self/scratch_copy.sh" "$self/scratch_root.sh" "$wt/main/tools/"
(
    cd "$wt/main" && git init -q . && git config user.email t@t &&
        git config user.name t && echo one >f && git add -A &&
        git commit -q -m c0 && echo two >f && git commit -q -am c1 &&
        git worktree add -q -b side "$wt/side" &&
        git clone -q --bare . "$wt/bare.git" &&
        git -C "$wt/bare.git" worktree add -q -b bside "$wt/bside" &&
        mkdir "$wt/super" && cd "$wt/super" && git init -q . &&
        git -c protocol.file.allow=always submodule add -q "$wt/main" sub &&
        git -c user.email=t@t -c user.name=t commit -q -m s0
) >/dev/null 2>&1
wt_state() {
    (cd "${1:?}" && git status --porcelain && git rev-parse HEAD &&
        git symbolic-ref -q HEAD)
}
committed_in_copy() {
    [ -n "$cp_dir" ] &&
        [ "$(cd "$cp_dir" && git rev-parse HEAD)" != "$(cd "$s" && git rev-parse HEAD)" ]
}
for src in side bside super/sub; do
    s=$wt/$src
    (cd "$s" && echo staged >f && git add f && echo loose >g) >/dev/null 2>&1
    before=$(wt_state "$s")
    cp_dir=$(cd "$s" && VELO_SCRATCH=$root sh tools/scratch_copy.sh -q 2>/dev/null)
    chk "$src: the source holds a staged change" [ -n "$before" ]
    chk "$src: the copy has a git dir of its own" [ -d "${cp_dir:-/nonexistent}/.git" ]
    chk "$src: the copy keeps the source's status, HEAD and branch" \
        [ "$(wt_state "$cp_dir")" = "$before" ]
    (
        cd "${cp_dir:?}" && git checkout -q HEAD~1 -- f &&
            git -c user.email=t@t -c user.name=t commit -q -m copy
    ) >/dev/null 2>&1
    chk "$src: a revert and a commit in the copy leave the source untouched" \
        [ "$(wt_state "$s")" = "$before" ]
    chk "$src: the copy's commit landed in the copy" committed_in_copy
    [ -n "$cp_dir" ] && rm -rf "$cp_dir"
done

printf '\nscratch_selftest: %d cases, %d failed\n' "$cases" "$fails"
[ "$fails" -eq 0 ] || exit 1
