#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE CAGED TEETH RUNNER. Copy the worktree, revert the named files to HEAD
# (or to --from's tree-ish) *inside the copy*, build there, PROVE the build
# actually produced fresh binaries, and run the command inside a memory cage
# with a wall clock.
#
# Usage:
#     tools/teeth_run.sh -t <cmake-target> -r '<command>' <file-to-revert>...
#     tools/teeth_run.sh -d <prepared-copy> -b <binary> -r '<command>'
#     tools/teeth_run.sh --from=<commit> -t <target> -r '<cmd>' <file>...
#
# Example — prove a new codegen case fails without the fix it pins, run
# BEFORE the fix is committed (the default, HEAD-relative, case; the C-backend
# differential is several test_lang_codegen_<concern> binaries -- name the one
# that registers the case):
#     tools/teeth_run.sh -t test_lang_codegen_sums_generators \
#         -r './build/tests/unit/test_lang_codegen_sums_generators' \
#         src/velo/lang/codegen.c
#
# Example — the SAME proof run AFTER the fix already landed at HEAD (gitea
# #318): a plain HEAD-revert would now be a no-op (the fix IS HEAD), so name
# the commit BEFORE the fix instead. `git log --oneline -- <file>` finds it;
# in practice it is the fix's own parent, `<fix-sha>^`. NOTE the `=`: only
# `--from=<value>` is accepted, never `--from <value>` as two tokens — see
# the option's own doc below for why.
#     tools/teeth_run.sh --from=HEAD^ -t test_lang_codegen_sums_generators \
#         -r './build/tests/unit/test_lang_codegen_sums_generators' \
#         src/velo/lang/codegen.c
#
# WHY THIS EXISTS, and what each guarantee is paying for. Both failures below
# are RECORDED INCIDENTS in this repo, not hypotheticals, and neither is
# something a reader can be asked to remember:
#
#   THE STALE-BINARY TRAP (two scalps). A restore that PRESERVED FILE MTIMES
#   made the rebuild a silent no-op, so the "teeth" run executed an
#   UN-NEUTERED binary and reported "no teeth" — a confident wrong answer
#   about the one thing the run existed to decide. Note the shape: nothing
#   errored. Guarantee (2) below turns it into a hard refusal.
#
#   THE OOM CLASS (three OOM-kills of the host this week). Every `timeout` in
#   this repo's tooling bounds TIME, not MEMORY, and a NEUTERED fix is
#   exactly how a swallowed failure becomes an unbounded loop in a generated
#   program: the teeth-check is the workflow that deliberately runs known-
#   broken code. Measured 2026-08-14: 3.1 GB in 2.2 s, 13.3 GB before the
#   kernel took the session. Guarantee (3) below caps it.
#
# THE FOUR GUARANTEES, each ENFORCED here rather than documented at the
# caller:
#   (1) The build runs at -j8 MAX and NEVER concurrently with the command.
#       (The third OOM-kill was a full-parallelism build overlapping ctest's
#       per-case generated-program compiles.) Enforced by clamping -j and by
#       the build and the run being sequential steps of this script.
#   (2) After the build, every binary the command needs must have an mtime
#       STRICTLY NEWER than the moment the revert finished. Otherwise the run
#       is REFUSED with exit 92.
#
#       THE POST-REVERT STAMP, NOT A COMPARISON AGAINST THE SOURCES, and the
#       difference is the whole guarantee. Comparing a binary to the reverted
#       SOURCES cannot see the recorded trap at all: a preserved old source
#       mtime is older than the PREVIOUS build's output too, so the stale
#       binary compares fresh. Against the stamp it cannot — a no-op build
#       leaves the binary on the far side of it. The stamp is also the
#       STRICTER of the two here, not merely the more useful one:
#       `git checkout <tree-ish> -- <path>` rewrites the path
#       unconditionally, so every reverted source ends up dated at the revert
#       and the stamp sits at or after all of them.
#   (3) The command runs under a memory cage and a wall clock (defaults 8G /
#       600 s). A cage kill exits 93 — DISTINCT, because a teeth-check reads
#       "the command failed" as its ANSWER, and a run the box killed is not
#       an answer.
#   (4) The cap and the timeout are flags.
#   (5) OPTIONALLY (-a): after the revert, the named files must not contain a
#       given marker string. Guarantee (2) proves the BINARY is fresh; it
#       cannot prove the REVERT actually changed anything, because a `-r`
#       command run against files that were already byte-identical to HEAD
#       "reverts" nothing and still builds a fresh, un-neutered binary — the
#       freshness stamp passes and the run reports a meaningful-looking but
#       meaningless verdict. -a closes that for the "changed but the marker
#       is still there" case: hand it the fix's own marker text (a
#       distinctive symbol or comment the fix added) and the revert is
#       refused (exit 96) unless that text is gone from every named,
#       still-present file. A file that did not exist at HEAD is REMOVED by
#       the revert rather than edited, so -a proves nothing about it (an
#       absent file trivially "lacks" any marker) — route a new-file slice's
#       proof through -d instead, with a copy you have prepared by hand to
#       hold the exact pre-fix state you want to test.
#   (6) UNCONDITIONALLY (needs no flag; gitea #318): before touching the
#       build, if EVERY named file is already byte-identical to <treeish>
#       (HEAD by default) in the worktree, the revert is refused outright —
#       exit 97, distinct from every other exit here — rather than run. This
#       is guarantee (5)'s case with no marker to check for: a `-r` command
#       whose revert changes nothing still builds a perfectly ordinary
#       binary and passes freshness, so the run reports a confident but
#       meaningless verdict either way. THE MOTIVATING CASE: a slice whose
#       fix already landed at HEAD, teeth-checked afterward (to confirm
#       coverage, or by a reviewer) — reverting to HEAD is then a no-op by
#       construction. `--from=<a commit before the fix>` (below) is the way
#       out; the refusal's own message says so.
#
# Options:
#   -r '<cmd>'  the command to run inside the copy (REQUIRED)
#   -t <target> cmake target to build; repeatable. Its binary is also
#               derived for the freshness check below.
#   -b <path>   a binary the command needs, relative to the copy (or
#               absolute); repeatable. Use it when -t cannot name it.
#   -d <dir>    run in an ALREADY-PREPARED copy instead of making one. The
#               dir must have the repo shape (CMakeLists.txt + src/velo), so
#               a typo cannot point this at a home directory. Implies -k.
#   -B '<cmd>'  replace the build step (default: cmake configure + build).
#               Exists for the self-test, which must exercise the freshness
#               guard without paying for a real build.
#   --from=<treeish>
#               revert the named files to this commit/tag/tree-ish instead
#               of HEAD — for a teeth-check run AFTER the fix already
#               landed, where a HEAD-revert is exactly guarantee (6)'s
#               no-op. Name the commit BEFORE the fix (its parent, if the
#               fix is one commit: `<fix-sha>^`). Still subject to
#               guarantee (6): if the given tree-ish also fails to change
#               anything, it is refused the same way — pick an earlier one.
#               ONLY the `=` form is accepted (`--from <value>` as two
#               separate tokens is refused with exit 2, never guessed at) —
#               found by review (gitea #318): with a plain `--from`
#               consuming "the next token" as its value, that next token
#               can just as easily be another flag or one of the TRAILING
#               REVERT-TARGET FILES, silently leaving zero files to revert
#               and no error at all (the exact confident-but-meaningless-
#               verdict class this whole option exists to close). Selftest
#               cases 24m-24n replant it.
#   -m <size>   memory cap: 8G / 512M / a byte count (default 8G)
#   -T <secs>   wall-clock timeout for the command (default 600)
#   -j <n>      build parallelism, CLAMPED to 8 (default 8)
#   -k          keep the copy (default: remove it, unless -d)
#   -A / -P     force / forbid the "instrumented build" posture; see below
#   -a '<str>'  ASSERT-ABSENT: after the revert, refuse (exit 96) if this
#               string is still present in any named, still-present revert
#               target. See guarantee (5) above.
#
# ASan AND `ulimit -v` ARE INCOMPATIBLE, and that decides which cage is
# legal. ASan reserves ~15 TB of shadow ADDRESS SPACE at startup, so an
# instrumented binary under RLIMIT_AS dies with "ReserveShadowMemoryRange
# failed" before main — a cage that turns every run into a phantom failure.
# systemd-run's cgroup cap bounds RESIDENT memory instead and is ASan-safe.
# So: an instrumented run REQUIRES the scope cage, and when it is
# unavailable this script REFUSES (exit 94) rather than falling back. A
# silent fallback there is the "guard that cannot fire" shape this repo keeps
# paying for. Instrumentation is sniffed from the command string and the
# copy's CMakeCache; -A/-P override the sniff.
#
# Exit status:
#     0   the command ran and exited 0
#     2   usage / environment problem
#    91   the copy or the build failed (the command never ran)
#    92   STALE BINARY — the build did not refresh what the command needs
#    93   CAGE KILL — the memory cap or the wall clock fired; NOT an answer
#    94   NO SAFE CAGE — an instrumented run with no cgroup cage available
#    95   CANNOT VERIFY FRESHNESS — no binary named or derivable to check
#    96   REVERT DID NOT LAND — an -a marker is still present after the revert
#    97   NO-OP REVERT — every named file already matches <treeish> (HEAD by
#         default); nothing would be reverted. See guarantee (6) and --from.
#     *   otherwise the command's own status (the teeth-check's answer)
#
# tools/teeth.sh remains the VERDICT tool ("does the test have teeth?"); it
# shares this script's copy/revert machinery through tools/teeth_lib.sh and
# its own cage through tools/memcap.sh, but it does not own a build and so
# cannot offer guarantee (2). Prefer this script.
set -eu

run=""
build_cmd=""
copy_in=""
targets=""
bins=""
mem=8G
secs=600
jobs=8
keep=0
asan=auto
assert_marker=""
from=HEAD
from_given=0

# --from is a long option and getopts only understands short ones (a lone
# "-" is not in its optstring), so pull it out of "$@" first rather than
# teach getopts a dash it does not support. Standard "rotate everything
# else to the back" idiom: bounded by the ORIGINAL argument count, so a
# non-matching arg's round trip (append then shift) does not loop forever.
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
        # ONLY the "=" form is accepted — NOT "--from <value>" as two
        # tokens. A two-token form is ambiguous here in a way that is not
        # cosmetic: by the time a LATE --from is reached, the rotation
        # below has already moved earlier tokens to the tail, so "the next
        # token" is not reliably --from's own value — it can be another
        # flag (`--from -r 'cmd'` silently set from="-r" and left `-r`
        # missing) or, worse, one of the TRAILING REVERT-TARGET FILES
        # (`-r 'cmd' --from src/velo/lang/codegen.c` silently set
        # from="src/velo/lang/codegen.c" and left ZERO files to revert —
        # guarantee 6's whole `if [ $# -ge 1 ]` block then never runs, and
        # the command executes with NOTHING reverted and no error at all,
        # which is exactly the confident-but-meaningless-verdict class this
        # option exists to close). Found by review (gitea #318) and
        # replanted as selftest cases 24m-24n below. Refusing the bare
        # form outright removes the ambiguity structurally rather than
        # trying to guess which token is the value.
        echo "teeth_run: --from needs a value: use --from=<commit/tag/tree-ish>" >&2
        exit 2
        ;;
    *)
        set -- "$@" "$1"
        shift
        _from_seen=$((_from_seen + 1))
        ;;
    esac
done

while getopts r:t:b:d:B:m:T:j:kAPa: opt; do
    case $opt in
    r) run=$OPTARG ;;
    t) targets="$targets $OPTARG" ;;
    b) bins="$bins $OPTARG" ;;
    d) copy_in=$OPTARG ;;
    B) build_cmd=$OPTARG ;;
    m) mem=$OPTARG ;;
    T) secs=$OPTARG ;;
    j) jobs=$OPTARG ;;
    k) keep=1 ;;
    A) asan=yes ;;
    P) asan=no ;;
    a) assert_marker=$OPTARG ;;
    *) exit 2 ;;
    esac
done
shift $((OPTIND - 1))

[ -n "$run" ] || {
    echo "teeth_run: -r '<command>' is required" >&2
    exit 2
}
[ -n "$from" ] || {
    echo "teeth_run: --from needs a non-empty commit/tag/tree-ish" >&2
    exit 2
}
case $secs in
'' | *[!0-9]* | 0)
    echo "teeth_run: -T must be a positive integer of seconds: $secs" >&2
    exit 2
    ;;
esac
case $jobs in
'' | *[!0-9]* | 0)
    echo "teeth_run: -j must be a positive integer: $jobs" >&2
    exit 2
    ;;
esac
# GUARANTEE (1), the -j half. Clamped, not merely defaulted: the OOM-kill
# this bounds came from a full-parallelism build, and a caller reaching for
# `-j$(nproc)` out of habit is exactly the case that must not be honoured.
if [ "$jobs" -gt 8 ]; then
    echo "teeth_run: -j$jobs clamped to 8 (guarantee 1: a full-parallelism" \
        "build overlapping compiles is one of the recorded OOM-kills)" >&2
    jobs=8
fi

self=$(cd "$(dirname "$0")" && pwd)
. "$self/memcap.sh"

mem_kb=$(velo_memcap_size_to_kb "$mem") || {
    echo "teeth_run: -m must be a size like 8G / 512M / 2097152: $mem" >&2
    exit 2
}
[ "$mem_kb" -gt 0 ] || {
    echo "teeth_run: -m must be greater than zero (there is no opt-out;" \
        "read this script's header for why)" >&2
    exit 2
}

# --- the copy ---------------------------------------------------------------
if [ -n "$copy_in" ]; then
    # A PREPARED copy. The repo-shape test is the same one scratch_gc.sh
    # prunes by, and it is here so that a typo'd -d cannot aim a build and a
    # `rm -rf` at a home directory.
    if [ ! -f "$copy_in/CMakeLists.txt" ] || [ ! -d "$copy_in/src/velo" ]; then
        echo "teeth_run: -d $copy_in does not have the repo shape" \
            "(CMakeLists.txt + src/velo) — refusing to build or delete it" >&2
        exit 2
    fi
    copy=$(cd "$copy_in" && pwd)
    keep=1
else
    root=$(git rev-parse --show-toplevel 2>/dev/null) || {
        echo "teeth_run: not inside a git worktree (use -d for a prepared copy)" >&2
        exit 2
    }
    cd "$root"
    . "$self/teeth_lib.sh"
    copy=$(velo_teeth_copy teethrun) || exit 91
    [ "$keep" -eq 1 ] || trap 'rm -rf "$copy"' EXIT
    echo "teeth_run: copy at $copy"
fi

# --- the revert -------------------------------------------------------------
if [ $# -ge 1 ]; then
    [ -n "${root:-}" ] || {
        # -d mode: the lib still needs a worktree to read HEAD out of.
        git rev-parse --show-toplevel >/dev/null 2>&1 || {
            echo "teeth_run: naming files to revert needs a git worktree" >&2
            exit 2
        }
        # SOURCED FROM $self, NOT from the copy: in -d mode the prepared copy
        # is somebody else's directory and need not have a tools/ at all.
        . "$self/teeth_lib.sh"
    }

    # GUARANTEE (6), UNCONDITIONAL: refuse before touching the build if the
    # revert would change nothing at all. gitea #318's motivating case is the
    # default ("$from" = HEAD): a teeth-check run after its own fix already
    # landed reverts to a HEAD that already IS the fix, so this would
    # otherwise build a perfectly ordinary binary and report a confident but
    # meaningless verdict either way.
    if velo_teeth_revert_would_noop "$from" "$@"; then
        echo "teeth_run: NO-OP REVERT — every named file already matches" >&2
        echo "  '$from' in the worktree; there is nothing to revert, so the" >&2
        echo "  command would run against an un-neutered binary either way." >&2
        if [ "$from_given" -eq 1 ]; then
            echo "  Pick an earlier --from=<treeish>: this one already" >&2
            echo "  matches the worktree for these files." >&2
        else
            echo "  The fix is likely already committed at HEAD. Use" >&2
            echo "  --from=<a commit before the fix> (often <fix-sha>^) to" >&2
            echo "  test the real pre-fix state." >&2
        fi
        exit 97
    fi

    velo_teeth_revert "$copy" "$from" "$@" || {
        echo "teeth_run: the revert failed" >&2
        exit 91
    }

    # GUARANTEE (5): the revert actually changed something IN THE SPECIFIC
    # WAY the fix's own marker names, not merely a binary-freshness proof
    # (guarantee 2, below) that a no-op revert would pass just as easily.
    # Guarantee (6) above already catches a file left byte-identical to
    # "$from"; -a is for the narrower case it cannot see, where the file DID
    # change but the fix's own marker text is still present at "$from" (so
    # reverting there does not remove it). Checked against the SAME file
    # list the revert was given, before $@ is used for anything else.
    if [ -n "$assert_marker" ]; then
        for f in "$@"; do
            fp=$copy/$f
            # A file the revert REMOVED (absent at "$from") is not checked
            # here: it trivially "lacks" any marker, which would prove
            # nothing about it — see -a's doc above; route that slice's
            # proof through -d.
            [ -f "$fp" ] || continue
            if grep -qF -- "$assert_marker" "$fp"; then
                echo "teeth_run: REVERT DID NOT LAND — the -a marker" >&2
                echo "  '$assert_marker' is still present in $f after" >&2
                echo "  reverting it to '$from'. A '-r' command run against" >&2
                echo "  files this unchanged tests nothing; refusing rather" >&2
                echo "  than report a meaningless verdict." >&2
                exit 96
            fi
        done
    fi
elif [ -n "$assert_marker" ]; then
    echo "teeth_run: -a needs at least one file to revert to check" >&2
    exit 2
fi

# GUARANTEE (2), the load-bearing half: a stamp taken AFTER the revert and
# BEFORE the build. Every binary the command needs must end up newer than
# this instant. Comparing binaries against the reverted SOURCES alone cannot
# see the recorded trap — a restore that preserved an old source mtime leaves
# that source older than the previous build's output, so the comparison
# passes while the binary is stale.
stamp=$copy/.teeth_run.stamp
: >"$stamp"
# ...and then WAIT OUT ONE FILESYSTEM TIMESTAMP TICK, which is not paranoia:
# MEASURED here, a `touch` issued immediately after this stamp landed on the
# IDENTICAL nanosecond value (the kernel's coarse mtime granularity), so
# "strictly newer" was false for a build that had genuinely just written the
# file — a build fast enough to tie the clock got reported as the
# stale-binary trap. Spinning until a fresh file IS strictly newer costs a
# few milliseconds and makes the comparison below mean what it says. Bounded,
# because an unbounded spin on an exotic filesystem is a hang, and falling
# through merely restores the conservative direction (a refusal, never a
# false pass).
tick=$copy/.teeth_run.tick
spins=0
while [ "$spins" -lt 100000 ]; do
    : >"$tick"
    [ -z "$(find "$tick" -newer "$stamp" 2>/dev/null)" ] || break
    spins=$((spins + 1))
done
rm -f "$tick"

# --- the build (GUARANTEE 1: sequential, never overlapping the run) ---------
if [ -n "$build_cmd" ]; then
    echo "teeth_run: building (custom): $build_cmd"
    (cd "$copy" && sh -c "$build_cmd") || {
        echo "teeth_run: the build command failed — the run never happened" >&2
        exit 91
    }
else
    echo "teeth_run: configuring + building in $copy at -j$jobs"
    cmake -S "$copy" -B "$copy/build" -DCMAKE_BUILD_TYPE=Debug \
        >"$copy/.teeth_run.cmake.log" 2>&1 || {
        echo "teeth_run: cmake configure failed in the copy" >&2
        tail -20 "$copy/.teeth_run.cmake.log" >&2
        exit 91
    }
    if [ -n "$targets" ]; then
        for t in $targets; do
            sh "$self/capped_build.sh" "$copy/build" "$jobs" -- --target "$t" || {
                echo "teeth_run: building target $t failed" >&2
                exit 91
            }
        done
    else
        sh "$self/capped_build.sh" "$copy/build" "$jobs" || {
            echo "teeth_run: the build failed" >&2
            exit 91
        }
    fi
fi

# --- GUARANTEE (2): the freshness check -------------------------------------
# Derive a binary per -t target when the caller did not name one. A target's
# executable lands under build/ with the target's own name; searching beats
# hardcoding tests/unit/<name>, which is true for four directories and false
# for the fifth.
# shellcheck disable=SC2086 # deliberate split: the accumulated -t list
for t in $targets; do
    found=$(find "$copy/build" -type f -name "$t" -perm -u+x 2>/dev/null |
        head -1)
    if [ -n "$found" ]; then
        bins="$bins $found"
    fi
done

# NO BINARY TO CHECK IS A REFUSAL, not a skip. A freshness guard that
# silently checks nothing is precisely the "gate that cannot fail" this
# script exists to remove from the workflow.
if [ -z "${bins# }" ]; then
    echo "teeth_run: CANNOT VERIFY FRESHNESS — no binary named (-b) or" >&2
    echo "  derivable from a target (-t), so the stale-binary guard would" >&2
    echo "  check nothing. Name one; do not run blind." >&2
    exit 95
fi

# shellcheck disable=SC2086 # deliberate split: the accumulated lists
for b in $bins; do
    case $b in
    /*) bp=$b ;;
    *) bp=$copy/$b ;;
    esac
    if [ ! -e "$bp" ]; then
        echo "teeth_run: STALE BINARY — the build produced no $bp" >&2
        exit 92
    fi
    if [ -z "$(find "$bp" -newer "$stamp" 2>/dev/null)" ]; then
        echo "teeth_run: STALE BINARY — $bp is NOT newer than the revert." >&2
        echo "  The build was a no-op, so the command would run the code you" >&2
        echo "  thought you had just changed. This is the recorded" >&2
        echo "  preserved-mtime trap; it has produced a false 'no teeth'" >&2
        echo "  twice. Refusing to run." >&2
        exit 92
    fi
done

# --- GUARANTEE (3): the cage ------------------------------------------------
if [ "$asan" = auto ]; then
    # ONE sniff, in tools/memcap.sh, shared with teeth.sh.
    if velo_memcap_looks_instrumented "$run" "$copy/build/CMakeCache.txt"; then
        asan=yes
    else
        asan=no
    fi
fi

if velo_memcap_have_scope; then
    cage=scope
elif velo_memcap_have_footprint; then
    # macOS: the physical footprint, which counts neither ASan's shadow
    # reservation nor a BLAS pool's untouched address space.
    cage=footprint
elif [ "$asan" = yes ]; then
    echo "teeth_run: NO SAFE CAGE — this run is instrumented (ASan) and" >&2
    echo "  'systemd-run --user --scope' is unavailable here. RLIMIT_AS is" >&2
    echo "  NOT a legal fallback: ASan reserves ~15 TB of shadow address" >&2
    echo "  space and dies under 'ulimit -v' before main, which would turn" >&2
    echo "  every run into a phantom failure. Run where a user session bus" >&2
    echo "  exists, or cage it yourself." >&2
    exit 94
elif velo_memcap_reserves_address_space "" "$copy/build/CMakeCache.txt"; then
    # The CACHE arm, with no binary to name: this script reverts and builds a
    # COPY, and chooses its cage before it knows which binary the command will
    # reach. The build dir it just configured is the authority here.
    # THE SECOND MEMBER OF THE 94 CLASS. Same consequence as the ASan arm —
    # `ulimit -v` is not a legal cage — for an unrelated reason: this copy's
    # build links a CBLAS whose threaded OpenBLAS reserves its buffer pool in
    # an ELF constructor, so every binary it produces needs > 4 GiB of address
    # space to reach `main` and would die under the fallback before running a
    # single test. That failure is indistinguishable from the neutered fix
    # failing, i.e. it would be scored as TEETH — a confident wrong answer in
    # the dangerous direction, which is the whole reason this tool exists.
    echo "teeth_run: NO SAFE CAGE — this copy is built with" >&2
    echo "  -DVELO_TENSOR_ACCEL=ON, whose CBLAS reserves >4 GiB of address" >&2
    echo "  space before main, and 'systemd-run --user --scope' is" >&2
    echo "  unavailable here. RLIMIT_AS would kill every run before it" >&2
    echo "  started, which this tool would score as TEETH. Run where a user" >&2
    echo "  session bus exists, or build the copy without the option." >&2
    exit 94
else
    cage=ulimit
    echo "teeth_run: no systemd user scope here — falling back to" \
        "'ulimit -v' (address space, not RSS)" >&2
fi

echo "teeth_run: running under the $cage cage (${mem}, ${secs}s): $run"
if velo_memcap_run "$cage" "$mem" "$mem_kb" "$secs" \
    "$copy/.teeth_run.rc" "cd '$copy' && $run"; then
    rc=$VELO_MEMCAP_RC
else
    if [ "$VELO_MEMCAP_KILL" = clock ]; then
        echo "teeth_run: CAGE KILL — the command outlived the ${secs}s" \
            "wall clock. That is not an answer: re-run with -T, or fix the" \
            "hang." >&2
    else
        echo "teeth_run: CAGE KILL — the command hit the ${mem} memory cap." \
            "That is not an answer (a neutered fix turning into an unbounded" \
            "loop in a generated program is the recorded shape); it is also" \
            "the box surviving, which is the point." >&2
    fi
    exit 93
fi
if [ "$rc" -ge 128 ] && [ "$cage" = ulimit ]; then
    echo "teeth_run: NOTE the command died on signal $((rc - 128)). Under" \
        "the 'ulimit -v' fallback an allocation failure surfaces as a failed" \
        "malloc — SIGSEGV, an abort, or a graceful nonzero exit — rather" \
        "than the SIGKILL a cgroup cap produces, so read this as a possible" \
        "cap hit before reading it as a crash." >&2
fi
echo "teeth_run: command exited $rc"
exit "$rc"
