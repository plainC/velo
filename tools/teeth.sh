#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Teeth-check a test WITHOUT touching the working tree: copy the worktree to a
# scratch dir, revert the named files to HEAD *inside the copy* (removing files
# that are new in the worktree), configure a fresh build there, and run the
# given command. The real tree is never stashed, checked out, or modified —
# the project's own docs record in-tree stash/restore accidents as the
# costliest failure class (CLAUDE.md "A reviewer must not modify the working
# tree"; the same applies to an author's teeth-check).
#
# PREFER tools/teeth_run.sh. This script is the VERDICT tool — it answers
# "does the test have teeth?" — but it does not own the build (the build is
# inside your -r command), so it CANNOT offer teeth_run.sh's freshness
# guarantee: the recorded preserved-mtime trap, where a silent no-op rebuild
# made a teeth-check run an UN-NEUTERED binary and report "no teeth", is
# invisible from here. teeth_run.sh builds the copy itself and refuses to run
# on a stale binary. Use this one when you want the verdict sentence and are
# checking the rebuild yourself.
#
# Usage:
#     tools/teeth.sh -r '<command run inside the copy>' <file-to-revert>...
#     tools/teeth.sh --from=<commit> -r '<command>' <file-to-revert>...
#
# Example — prove a new test fails without the fix it pins:
#     tools/teeth.sh \
#         -r 'cmake --build build -j8 \
#                 --target test_lang_codegen_sums_generators &&
#             ./build/tests/unit/test_lang_codegen_sums_generators' \
#         src/velo/lang/codegen.c
#
# --from=<treeish> reverts to that commit/tag/tree-ish instead of HEAD — for
# a teeth-check run AFTER its own fix already landed, where HEAD IS the fix
# and a HEAD-revert would be a no-op. ONLY the `=` form is accepted (a bare
# `--from <value>` as two tokens is refused with exit 2 — gitea #318
# review, see tools/teeth_run.sh's header for why). See tools/teeth_run.sh's
# header (guarantee 6) for the full argument; this script shares the same
# refusal (exit 4, distinct from every other exit here — see below) through
# tools/teeth_lib.sh's velo_teeth_revert_would_noop.
#
# -j8, not -j"$(nproc)": a full-parallelism build overlapping per-case
# generated-program compiles is one of this week's three recorded OOM-kills of
# the host.
#
# The command is expected to FAIL (that is the point); teeth.sh reports the
# command's exit status either way and cleans the copy up.
#
# THE COMMAND RUNS IN A MEMORY CAGE (8G, 30 min by default — override with
# VELO_TEETH_MEM / VELO_TEETH_SECS). A teeth-check deliberately runs
# KNOWN-BROKEN code, which is how a swallowed failure becomes an unbounded
# loop in a generated program; every `timeout` in this tooling bounds TIME,
# not MEMORY, and that is how the host was OOM-killed twice during
# teeth-check work this week. A cage kill is reported as INCONCLUSIVE and
# exits 3 — never as "the test has teeth", because a run the box killed
# decided nothing.
#
# NOTE THE ASYMMETRY WITH teeth_run.sh: your -r command IS the build here, so
# the build runs INSIDE the cage, and under the cgroup cage the cap is an
# AGGREGATE over every concurrent cc1 — 8G is generous but it is 8G for
# `-j8` compiles of this repo's largest TU plus the test run, not 8G for the
# test alone. teeth_run.sh keeps the build outside the cage precisely because
# it owns it. If you get an INCONCLUSIVE you believe is the build rather than
# the test, raise VELO_TEETH_MEM, drop the build's -j, or use teeth_run.sh.
#
# Exit status:
#     0   command FAILED with the revert in place — the test has teeth
#     1   command PASSED with the revert in place — no teeth (or wrong files)
#     2   usage / environment problem
#     3   INCONCLUSIVE — the memory cap or wall clock fired; nothing decided
#     4   NO-OP REVERT — every named file already matches <treeish> (HEAD by
#         default); nothing would be reverted. See --from above.
set -eu

run=""
from=HEAD
from_given=0

# --from is a long option; getopts only understands short ones. Same
# bounded rotate as tools/teeth_run.sh — see its header for why this
# terminates.
_from_n=$#
_from_seen=0
while [ "$_from_seen" -lt "$_from_n" ]; do
    case ${1:-} in
    --from=*)
        from=${1#--from=}
        from_given=1
        shift
        _from_seen=$((_from_seen + 1))
        ;;
    --from)
        # ONLY the "=" form is accepted — see tools/teeth_run.sh's own
        # doc for why a two-token "--from <value>" is refused rather than
        # guessed at (gitea #318 review): the next token can just as
        # easily be another flag or one of the trailing revert-target
        # files, silently leaving zero files to revert and no error at all.
        echo "teeth.sh: --from needs a value: use --from=<commit/tag/tree-ish>" >&2
        exit 2
        ;;
    *)
        set -- "$@" "$1"
        shift
        _from_seen=$((_from_seen + 1))
        ;;
    esac
done

while getopts r: opt; do
    case $opt in
    r) run=$OPTARG ;;
    *) exit 2 ;;
    esac
done
shift $((OPTIND - 1))
[ -n "$run" ] || {
    echo "teeth.sh: -r '<command>' is required" >&2
    exit 2
}
[ -n "$from" ] || {
    echo "teeth.sh: --from needs a non-empty commit/tag/tree-ish" >&2
    exit 2
}
[ $# -ge 1 ] || {
    echo "teeth.sh: name at least one file to revert in the copy" >&2
    exit 2
}

root=$(git rev-parse --show-toplevel)
cd "$root"

# The copy goes on DISK, never on /tmp: /tmp is a tmpfs here, and a repo copy
# plus its build dir is 90-400 MB of RAM. See tools/scratch_root.sh.
# The copy/revert machinery is shared with tools/teeth_run.sh — one copy of
# the rule, because two spellings of "what did this teeth-check actually
# test?" drift into a confident wrong answer rather than an error.
. "$root/tools/teeth_lib.sh"
. "$root/tools/memcap.sh"

# NO-OP REVERT, unconditional (gitea #318): checked BEFORE paying for a copy.
# The motivating case is the default ("$from" = HEAD): a teeth-check run
# after its own fix already landed reverts to a HEAD that already IS the
# fix, so the command would run against a perfectly ordinary binary and
# report a confident but meaningless verdict either way.
if velo_teeth_revert_would_noop "$from" "$@"; then
    echo "teeth.sh: NO-OP REVERT — every named file already matches" >&2
    echo "  '$from' in the worktree; there is nothing to revert." >&2
    if [ "$from_given" -eq 1 ]; then
        echo "  Pick an earlier --from=<treeish>: this one already matches" >&2
        echo "  the worktree for these files." >&2
    else
        echo "  The fix is likely already committed at HEAD. Use" >&2
        echo "  --from=<a commit before the fix> (often <fix-sha>^) to test" >&2
        echo "  the real pre-fix state." >&2
    fi
    exit 4
fi

copy=$(velo_teeth_copy teeth)
trap 'rm -rf "$copy"' EXIT

velo_teeth_revert "$copy" "$from" "$@"

cmake -S "$copy" -B "$copy/build" -DCMAKE_BUILD_TYPE=Debug \
    >/dev/null 2>&1 || {
    echo "teeth.sh: cmake configure failed in the copy" >&2
    exit 1
}

mem=${VELO_TEETH_MEM:-8G}
secs=${VELO_TEETH_SECS:-1800}
mem_kb=$(velo_memcap_size_to_kb "$mem") || {
    echo "teeth.sh: VELO_TEETH_MEM must be a size like 8G / 512M: $mem" >&2
    exit 2
}

echo "teeth: running in $copy (caged at $mem / ${secs}s): $run"
if velo_memcap_have_scope; then
    cage=scope
else
    # No user session bus: RLIMIT_AS instead. NOT legal for an INSTRUMENTED
    # command — ASan reserves ~15 TB of shadow address space and dies under
    # `ulimit -v` before main — so an ASan teeth-check belongs in
    # tools/teeth_run.sh, which refuses rather than caging it wrongly.
    # ONE sniff, in tools/memcap.sh, shared with teeth_run.sh.
    if velo_memcap_looks_instrumented "$run" "$copy/build/CMakeCache.txt"; then
        echo "teeth.sh: this command looks instrumented and there is no" >&2
        echo "  cgroup cage here; 'ulimit -v' would kill ASan before main." >&2
        echo "  Use tools/teeth_run.sh (it refuses explicitly) or run where" >&2
        echo "  a systemd user session exists." >&2
        exit 3
    fi
    cage=ulimit
fi

# A CAGE KILL IS NOT TEETH. The verdict below reads any nonzero status as
# "the test failed without the fix", so a run the memory cap or the clock
# killed would be scored as a pass of the thing being proved — the worst
# possible direction for this tool to be wrong in.
rc=0
if velo_memcap_run "$cage" "$mem" "$mem_kb" "$secs" \
    "$copy/.teeth.rc" "cd '$copy' && $run"; then
    rc=$VELO_MEMCAP_RC
else
    echo "teeth: INCONCLUSIVE — the run hit the ${mem} memory cap or the" >&2
    echo "       ${secs}s clock ($VELO_MEMCAP_KILL). Nothing was decided" >&2
    echo "       about teeth." >&2
    echo "       NOTE your -r command includes the BUILD, so the cap covered" >&2
    echo "       the compiles too. Raise VELO_TEETH_MEM, lower the build's" >&2
    echo "       -j, or use tools/teeth_run.sh (which builds outside the" >&2
    echo "       cage)." >&2
    exit 3
fi

if [ "$rc" -eq 0 ]; then
    echo "teeth: command PASSED with the file(s) reverted — the test may have"
    echo "       NO TEETH (or you reverted the wrong files)."
    exit 1
fi
# CAVEAT: any non-zero exit reads as teeth — including an UNRELATED build
# break in the reverted copy. Skim the failure output above: it must be the
# pinned assertion failing, not a compile error somewhere else.
#
# AND UNDER THE `ulimit` FALLBACK, a memory-cap hit is one of those unrelated
# nonzero exits. RLIMIT_AS makes malloc FAIL rather than killing anything, so
# a cap hit surfaces as SIGSEGV, an abort, or a graceful nonzero — none of
# which velo_memcap_run can distinguish from a real assertion failure. On
# that path read an rc >= 128 as a possible cap hit BEFORE reading it as
# teeth. tools/teeth_run.sh prints the same caveat at the same moment; under
# the cgroup cage neither applies, because there the kill is detected from
# the cgroup itself.
echo "teeth: command FAILED with the file(s) reverted — the test has teeth"
echo "       (check the failure above IS the pinned assertion, not an"
echo "       unrelated break in the reverted copy)."
exit 0
