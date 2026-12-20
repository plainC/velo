#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/bench_report.sh (gitea #189 prep), on the
# cases_gate_tooling / scratch_selftest.sh pattern: a throwaway mktemp
# sandbox stands in for a real build directory (a tiny fake `velo`
# executable + a couple of fake `bench_*` scripts), so this never touches a
# real build, never runs a real benchmark, and makes no repo copy.
#
# Registered as the ctest case `bench_report_tooling`, on tools/bench_lang_gate
# .sh's own default-path convention: SKIPS (77), visibly, without a
# bench-enabled build (no build/bench/bench_lang_eval -- override with
# VELO_BENCH_LANG_EVAL, the same variable that gate reads) — the fixtures
# below are entirely self-contained fakes, so this self-test does not
# strictly NEED the real bench build to exercise tools/bench_report.sh
# itself, but bench_report.sh is meaningless tooling on a checkout that never
# builds bench/ at all, and a visible skip beats a green self-test nobody
# would trust the day it matters (the same posture every `*_tooling` gate in
# this suite takes).
#
# Sixteen cases, each replantable into a failure by construction (asserted
# directly, no hand-waving):
#   1. preamble fields are ALL present and non-empty
#   2. --trial stamps the report's title
#   3. a missing bench binary directory is reported LOUDLY (nonzero exit,
#      a message on stderr) rather than a silently-empty report
#   4. a missing velo binary is likewise reported loudly
#   5. TEETH: a neutered copy of the script (CPU-model detection forced
#      empty) produces a report an empty-field check catches -- proving
#      case 1's check can fail, not merely that it happened to pass here.
#   6. the report's own output directory does not mark the tree DIRTY
#   7. the reproduce block spells an in-repo --out path repo-relative
#   7b. a DIRTY row names the paths that made it so, and the run's own log
#      lands under VELO_SCRATCH, outside the tree
#   8. sandbox git leaves an INHERITED GIT_INDEX_FILE untouched (the
#      pre-commit hook exports one; see sandbox_git)
#   9. --baseline reports a planted change as a delta value
#  10. --cpus runs a bench under that CPU list (the fake bench prints its
#      own Cpus_allowed_list), leaves the thread-sweep benches
#      (bench_multicore, bench_shared_coll) on the full mask, and names the list in the preamble and the
#      reproduce block; VELO_BENCH_CPUS does the same
#  11. a malformed --cpus is refused (exit 2) before anything runs
#  12. a bench that takes its sizes as arguments (bench_ptrie_append_on) is
#      named in the report, not run; a Delta against a baseline pinned
#      differently says the runs are unlike, and case 9 (both unpinned) does
#      not
#  13. an embedded bench's own SPDX/Copyright comment lines are stripped
#  14. a bench with no stdout does not abort the report
#  15. macOS only: --cpus is refused (exit 2, no report), a macos_qos in
#      the build directory runs every bench and is named in the preamble, and
#      a Delta against an unwrapped (plain unpinned) baseline says unlike
#  16. a bench whose `bench method:` line differs from the baseline's is
#      named and not compared; the same method on both sides is compared
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)

# Every git command this self-test runs against its OWN throwaway repo goes
# through sandbox_git, which strips the variables that point git at a
# particular repository or index. Under the pre-commit hook git EXPORTS
# GIT_INDEX_FILE (and may export GIT_DIR/GIT_WORK_TREE): a bare `git add -A`
# in the sandbox then wrote the sandbox's three files into the COMMIT's own
# index, and the hook's commit went out deleting the other ~980 files of the
# tree (2026-10-01, caught before push). Case 8 pins it with a decoy index.
sandbox_git() {
    env -u GIT_INDEX_FILE -u GIT_DIR -u GIT_WORK_TREE -u GIT_PREFIX \
        -u GIT_OBJECT_DIRECTORY -u GIT_COMMON_DIR \
        git -c user.email=t@t -c user.name=t "$@"
}

script="$root/tools/bench_report.sh"

bench_probe=${VELO_BENCH_LANG_EVAL:-"$root/build/bench/bench_lang_eval"}
if [ ! -x "$bench_probe" ]; then
    echo "bench_report_selftest: no bench-enabled build at $bench_probe —" \
        "skipping visibly (enable with:" \
        "cmake -B build -DVELO_BUILD_BENCH=ON)"
    exit 77
fi

if [ ! -x "$script" ]; then
    echo "bench_report_selftest: no $script" >&2
    exit 1
fi

# On the scratch root (disk), never /tmp: tmpfs is RAM (CLAUDE.md).
# shellcheck disable=SC1091
. "$(dirname -- "$0")/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/velo_benchselftest_XXXXXX")
# The tool's own run logs go to $VELO_SCRATCH/bench_report: keep them in the
# sandbox.
VELO_SCRATCH=$tmp/scratch
export VELO_SCRATCH
mkdir -p "$VELO_SCRATCH"
# Under `set -e` a step that fails ends the script: say so, and where.
finished=0
trap 'rc=$?; [ "$finished" -eq 1 ] || echo "bench_report_selftest: ABORTED" \
    "(exit $rc) before its summary; run it with sh -x to see the step" >&2
rm -rf "$tmp"' EXIT

fails=0
# check <name> <0|1> [<log>]: a FAIL prints the tail of the run's log, which
# the EXIT trap would otherwise delete unread.
check() {
    if [ "$2" -eq 0 ]; then
        echo "ok - $1"
    else
        echo "FAIL - $1"
        if [ -n "${3:-}" ] && [ -f "$3" ]; then
            tail -n 20 "$3" | sed 's/^/    | /'
        fi
        fails=$((fails + 1))
    fi
}

# ---------------------------------------------------------------------------
# Fixture: a fake build directory good enough for bench_report.sh's own
# needs (a `src/velo` that answers --version, a CMakeCache.txt with the
# fields it reads, two fake bench_* executables under bench/). Not a real
# velo -- memcap's own binary guard only greps the file for library-name
# strings (tools/memcap.sh: velo_memcap_reserves_address_space), so a shell
# script satisfies it exactly as a real ELF would for a non-accel build.
# ---------------------------------------------------------------------------
make_fixture() {
    _mf_dir=$1
    mkdir -p "$_mf_dir/src" "$_mf_dir/bench"
    cat >"$_mf_dir/src/velo" <<'EOF'
#!/bin/sh
case "${1:-}" in
--version) echo "Velo version 9.9.9-selftest" ;;
*) exit 1 ;;
esac
EOF
    chmod +x "$_mf_dir/src/velo"
    cat >"$_mf_dir/CMakeCache.txt" <<'EOF'
CMAKE_BUILD_TYPE:STRING=Release
VELO_TENSOR_ACCEL:BOOL=OFF
VELO_HAVE_CBLAS:INTERNAL=0
VELO_EXTERN:BOOL=ON
VELO_HAVE_SQLITE3:INTERNAL=0
EOF
    cat >"$_mf_dir/bench/bench_fake_a" <<'EOF'
#!/bin/sh
echo "fake bench A: 42 widgets/s"
EOF
    cat >"$_mf_dir/bench/bench_fake_b" <<'EOF'
#!/bin/sh
echo "fake bench B: 7 gadgets/s"
EOF
    chmod +x "$_mf_dir/bench/bench_fake_a" "$_mf_dir/bench/bench_fake_b"
}

build_dir="$tmp/build-fake"
make_fixture "$build_dir"
out_dir="$tmp/out"

# --- case 1: preamble fields all present and non-empty --------------------
report="$out_dir/report.md"
rc=0
"$script" --build-dir "$build_dir" --out "$out_dir" >"$tmp/run1.log" 2>&1 ||
    rc=$?
case1_ok=0
[ "$rc" -eq 0 ] || case1_ok=1
[ -f "$report" ] || case1_ok=1
if [ "$case1_ok" -eq 0 ]; then
    # Every "| Field | Value |" data row (skip the header + separator rows)
    # must have a non-blank, non-placeholder Value column.
    empty_fields=$(awk -F'|' '
        NR > 2 && NF >= 3 && $2 !~ /^[[:space:]]*$/ {
            v = $3
            gsub(/^[ \t]+|[ \t]+$/, "", v)
            if (v == "") print $2
        }' "$report")
    [ -z "$empty_fields" ] || case1_ok=1
    # And the fields the issue names by name must actually be present as
    # rows, not merely "some row is non-empty" -- a check that could pass
    # with the whole table missing one requested field is not the check the
    # issue asked for.
    for field in "Timestamp (UTC)" "Timestamp (local)" "Velo version" "CPU" \
        "Cache" "Memory" "OS" "Compiler" "libc" "Git hash" \
        "Load average"; do
        grep -qF "$field" "$report" || case1_ok=1
    done
fi
check "preamble fields all present and non-empty" "$case1_ok" "$tmp/run1.log"

# --- case 2: --trial stamps the title --------------------------------------
trial_out="$tmp/out-trial"
"$script" --build-dir "$build_dir" --out "$trial_out" --trial \
    >"$tmp/run2.log" 2>&1 || true
case2_ok=1
if [ -f "$trial_out/report.md" ] &&
    grep -q '^# .*TRIAL RUN' "$trial_out/report.md"; then
    case2_ok=0
fi
check "--trial stamps the report title" "$case2_ok" "$tmp/run2.log"

# --- case 3: a missing bench directory is reported loudly ------------------
no_bench_dir="$tmp/build-no-bench"
mkdir -p "$no_bench_dir/src"
cp "$build_dir/src/velo" "$no_bench_dir/src/velo"
cp "$build_dir/CMakeCache.txt" "$no_bench_dir/CMakeCache.txt"
set +e
"$script" --build-dir "$no_bench_dir" --out "$tmp/out-no-bench" \
    >"$tmp/run3.out" 2>"$tmp/run3.err"
rc3=$?
set -e
case3_ok=1
if [ "$rc3" -ne 0 ] && [ -s "$tmp/run3.err" ] &&
    [ ! -f "$tmp/out-no-bench/report.md" ]; then
    case3_ok=0
fi
check "a missing bench/ directory fails loudly, no silent empty report" \
    "$case3_ok" "$tmp/run3.err"

# --- case 4: a missing velo binary is reported loudly -----------------------
no_velo_dir="$tmp/build-no-velo"
mkdir -p "$no_velo_dir/bench"
set +e
"$script" --build-dir "$no_velo_dir" --out "$tmp/out-no-velo" \
    >"$tmp/run4.out" 2>"$tmp/run4.err"
rc4=$?
set -e
case4_ok=1
if [ "$rc4" -ne 0 ] && [ -s "$tmp/run4.err" ] &&
    [ ! -f "$tmp/out-no-velo/report.md" ]; then
    case4_ok=0
fi
check "a missing velo binary fails loudly, no silent empty report" \
    "$case4_ok" "$tmp/run4.err"

# --- case 6: the report's OWN output directory is not "dirt" ----------------
# The first real 0.1.0 report (2026-09-18) read "DIRTY" on a clean tree
# because `git status --porcelain` saw the report directory it had just
# created. Reproduce inside a throwaway git repo: a clean commit, then the
# tool writes its report under the repo -- the Git hash row must say clean.
case6_ok=1
if command -v git >/dev/null 2>&1; then
    repo="$tmp/repo6"
    mkdir -p "$repo/tools" && cp "$script" "$repo/tools/bench_report.sh"
    cp "$root/tools/memcap.sh" "$root/tools/report_preamble.sh" \
        "$repo/tools/" 2>/dev/null || true
    cp "$root/tools/scratch_root.sh" "$repo/tools/" 2>/dev/null || true
    (cd "$repo" && sandbox_git init -q && sandbox_git add -A &&
        sandbox_git commit -qm init)
    "$repo/tools/bench_report.sh" --build-dir "$build_dir" \
        --out "$repo/docs/reports/x" >"$tmp/run6.log" 2>&1 || true
    if [ -f "$repo/docs/reports/x/report.md" ] &&
        grep -q '^| Git hash | .* (clean) |' "$repo/docs/reports/x/report.md"; then
        case6_ok=0
    fi
else
    case6_ok=0 # no git: nothing to decide, not a failure of the tool
fi
check "the report's own output directory does not mark the tree DIRTY" \
    "$case6_ok" "$tmp/run6.log"

# --- case 7: the reproduce block is repo-relative ---------------------------
# An absolute /home/<user>/... path is a fact about the box that wrote the
# report, not a command a reader can run.
# The fixture build dir lives OUTSIDE the repo (a mktemp sandbox), so it
# legitimately stays absolute; the report written INSIDE case 6's throwaway
# repo is the one whose --out must have been made repo-relative.
case7_ok=1
r6="$tmp/repo6/docs/reports/x/report.md"
if [ -f "$r6" ] && awk '/^## How to reproduce/{f=1} f' "$r6" |
    grep -q -- '--out docs/reports/x'; then
    case7_ok=0
elif ! command -v git >/dev/null 2>&1; then
    case7_ok=0 # case 6 could not run without git; nothing to decide here
fi
check "the reproduce block spells an in-repo --out path repo-relative" "$case7_ok"

# --- case 7b: a DIRTY row names its paths; the log lands outside the tree ---
# A stray file in case 6's repo is named in the row, and the run's own log
# lands under VELO_SCRATCH, not in the repo; an --out outside the tree still
# writes a report with a real Git hash row.
case7b_ok=1
if command -v git >/dev/null 2>&1 && [ -d "$tmp/repo6" ]; then
    (cd "$tmp/repo6" && sandbox_git add -A && sandbox_git commit -qm case6)
    echo stray >"$tmp/repo6/stray.log"
    mkdir -p "$tmp/scratch7b"
    VELO_SCRATCH="$tmp/scratch7b" "$tmp/repo6/tools/bench_report.sh" \
        --build-dir "$build_dir" --out "$tmp/repo6/docs/reports/y" \
        >"$tmp/run7b.log" 2>&1 || true
    if grep -q '^| Git hash | .* (DIRTY (uncommitted changes present: stray.log)) |$' \
        "$tmp/repo6/docs/reports/y/report.md" &&
        grep -q 'needs a clean tree' "$tmp/run7b.log" &&
        grep -q '^bench_report: wrote ' "$tmp/scratch7b"/bench_report/*.log &&
        [ -z "$(cd "$tmp/repo6" && sandbox_git status --porcelain -- . \
            ':!docs/reports/y' ':!stray.log')" ]; then
        case7b_ok=0
    fi
    VELO_SCRATCH="$tmp/scratch7b" "$tmp/repo6/tools/bench_report.sh" \
        --build-dir "$build_dir" --out "../out7b" >>"$tmp/run7b.log" 2>&1 ||
        case7b_ok=1
    grep -q '^| Git hash | .* (DIRTY (uncommitted changes present: docs/reports/y/, stray.log)) |$' \
        "$tmp/out7b/report.md" 2>/dev/null || case7b_ok=1
    : >"$tmp/repo6/stray2.log"
    : >"$tmp/repo6/stray3.log"
    : >"$tmp/repo6/stray4.log"
    VELO_SCRATCH="$tmp/scratch7b" "$tmp/repo6/tools/bench_report.sh" \
        --build-dir "$build_dir" --out "$tmp/repo6/docs/reports/y" \
        >>"$tmp/run7b.log" 2>&1 || case7b_ok=1
    grep -q '^| Git hash | .* (DIRTY (uncommitted changes present: stray.log, stray2.log, stray3.log and 1 more)) |$' \
        "$tmp/repo6/docs/reports/y/report.md" || case7b_ok=1
    rm -f "$tmp/repo6/stray.log" "$tmp/repo6/stray2.log" \
        "$tmp/repo6/stray3.log" "$tmp/repo6/stray4.log"
elif ! command -v git >/dev/null 2>&1; then
    case7b_ok=0
fi
check "a DIRTY row names its paths and the log stays outside the tree" \
    "$case7b_ok" "$tmp/run7b.log"

# --- case 8: sandbox git never writes an INHERITED index ---------------------
# The pre-commit hook runs ctest with GIT_INDEX_FILE exported. Build a real
# outer repo with a two-entry index, point GIT_INDEX_FILE at it, and run the
# exact sandbox sequence case 6 runs: the outer index must still hold its own
# two entries afterwards. Replant: drop the `env -u` line from sandbox_git and
# the outer index ends up holding the sandbox's files instead.
case8_ok=1
if command -v git >/dev/null 2>&1; then
    outer="$tmp/outer8" sand="$tmp/sand8"
    mkdir -p "$outer" "$sand"
    (cd "$outer" && sandbox_git init -q && echo a >a.txt && echo b >b.txt &&
        sandbox_git add a.txt b.txt)
    printf 'x\n' >"$sand/x.txt"
    (export GIT_INDEX_FILE="$outer/.git/index" &&
        cd "$sand" && sandbox_git init -q && sandbox_git add -A &&
        sandbox_git commit -qm init) >/dev/null 2>&1 || true
    got=$(cd "$outer" && sandbox_git ls-files | tr '\n' ' ')
    if [ "$got" = "a.txt b.txt " ]; then
        case8_ok=0
    fi
else
    case8_ok=0 # no git: nothing to decide
fi
check "sandbox git leaves an inherited GIT_INDEX_FILE untouched" "$case8_ok"

# --- case 5: TEETH -- a neutered CPU-model detection is CAUGHT --------------
# Copy the shared preamble (never edit the real one; since gitea #390 it lives
# in tools/report_preamble.sh) and force the FINAL assembled `rp_cpu_line`
# empty, right after it is built -- neutering the intermediate
# `cpu_model` alone is not enough, because the script's own "unknown"
# fallback (`[ -n "$cpu_model" ] || cpu_model=unknown`) would silently repair
# an empty `cpu_model` before it ever reaches the report, giving a FALSE
# "teeth" pass (measured while writing this: neutering cpu_model produced a
# report whose CPU field read "unknown (...)", not empty, so case 5 read
# green for the wrong reason). Clobbering the line AFTER the fallback runs
# is what actually reaches the rendered table empty.
#
# The neutered copy needs `tools/memcap.sh` BESIDE it: bench_report.sh
# derives its own `root` from its own path (`$(dirname "$0")/..`), so a
# lone copy elsewhere sources a memcap.sh that is not there. A miniature
# tree (tools/bench_report.sh + memcap.sh + scratch_root.sh, nothing else) keeps that
# resolution correct without touching the real tree.
neutered_tree="$tmp/neutered-tree"
mkdir -p "$neutered_tree/tools"
cp "$root/tools/memcap.sh" "$neutered_tree/tools/memcap.sh"
cp "$root/tools/scratch_root.sh" "$neutered_tree/tools/scratch_root.sh"
cp "$script" "$neutered_tree/tools/bench_report.sh"
neutered="$neutered_tree/tools/bench_report.sh"
awk '
    { print }
    /^ *rp_cpu_line=/ && !done { print "    rp_cpu_line=\"\"  # SELFTEST NEUTER"; done = 1 }
' "$root/tools/report_preamble.sh" >"$neutered_tree/tools/report_preamble.sh" || true
chmod +x "$neutered"
if ! grep -q "SELFTEST NEUTER" "$neutered_tree/tools/report_preamble.sh"; then
    echo "FAIL - teeth setup: neuter marker did not land (script shape changed?)"
    fails=$((fails + 1))
else
    neutered_out="$tmp/out-neutered"
    sh "$neutered" --build-dir "$build_dir" --out "$neutered_out" \
        >"$tmp/run5.log" 2>&1 || true
    case5_ok=1
    if [ -f "$neutered_out/report.md" ]; then
        empty_fields5=$(awk -F'|' '
            NR > 2 && NF >= 3 && $2 !~ /^[[:space:]]*$/ {
                v = $3
                gsub(/^[ \t]+|[ \t]+$/, "", v)
                if (v == "") print $2
            }' "$neutered_out/report.md")
        case "$empty_fields5" in
        *CPU*) case5_ok=0 ;;
        esac
    fi
    check "TEETH: neutered CPU-model detection is caught as an empty field" \
        "$case5_ok" "$tmp/run5.log"
fi

# --- case 9 (gitea #390 pass 2): --baseline adds a Delta section, and a
# planted change (baseline 21 widgets/s, now 42) is REPORTED as a value; a bench the baseline lacks says so.
mkdir -p "$tmp/base/raw"
echo "fake bench A: 21 widgets/s" >"$tmp/base/raw/bench_fake_a.txt"
delta_out="$tmp/out-delta"
"$script" --build-dir "$build_dir" --out "$delta_out" --baseline "$tmp/base" \
    >"$tmp/run9.log" 2>&1 || true
case9_ok=1
if grep -q '^## Delta vs base' "$delta_out/report.md" 2>/dev/null &&
    grep -q '| 21 | 42 | +100.0% |' "$delta_out/report.md" &&
    grep -q 'no baseline raw output' "$delta_out/report.md" &&
    ! grep -q '^UNLIKE RUNS:' "$delta_out/report.md"; then
    case9_ok=0
fi
check "--baseline reports a planted change as a delta value" "$case9_ok" \
    "$tmp/run9.log"

# --- case 10: --cpus pins the single-thread benches, not the sweeps ---------
# The pinned list is the FIRST CPU of this process's own mask, so it exists
# here; a box whose mask is one CPU cannot tell pinned from unpinned, so the
# case prints a skip line there and records no result.
own_mask=$(sed -n 's/^Cpus_allowed_list:[[:space:]]*//p' /proc/self/status 2>/dev/null || true)
first_cpu=$(printf '%s\n' "$own_mask" | sed 's/[-,].*//')
if ! command -v taskset >/dev/null 2>&1 || [ -z "$first_cpu" ]; then
    echo "skip - case 10: no taskset or no /proc mask here"
elif [ "$own_mask" = "$first_cpu" ]; then
    echo "skip - case 10: this process may run on one CPU only ($own_mask)"
else
    pin_build="$tmp/build-pin"
    make_fixture "$pin_build"
    for b in bench_fake_a bench_multicore bench_shared_coll; do
        printf '%s\n' '#!/bin/sh' \
            'echo "mask: $(sed -n "s/^Cpus_allowed_list:[[:space:]]*//p" /proc/self/status)"' \
            >"$pin_build/bench/$b"
        chmod +x "$pin_build/bench/$b"
    done
    rm -f "$pin_build/bench/bench_fake_b"
    case10_ok=0
    for how in flag env; do
        pin_out="$tmp/out-pin-$how"
        if [ "$how" = flag ]; then
            "$script" --build-dir "$pin_build" --out "$pin_out" \
                --cpus "$first_cpu" >"$tmp/run10-$how.log" 2>&1 || true
        else
            VELO_BENCH_CPUS=$first_cpu "$script" --build-dir "$pin_build" \
                --out "$pin_out" >"$tmp/run10-$how.log" 2>&1 || true
        fi
        if ! { grep -qx "mask: $first_cpu" "$pin_out/raw/bench_fake_a.txt" 2>/dev/null &&
            grep -qx "mask: $own_mask" "$pin_out/raw/bench_multicore.txt" &&
            grep -qx "mask: $own_mask" "$pin_out/raw/bench_shared_coll.txt" &&
            grep -q "^| Bench CPUs | \`taskset -c $first_cpu\`" "$pin_out/report.md" &&
            grep -q -- "--cpus $first_cpu\$" "$pin_out/report.md"; }; then
            echo "case 10 ($how): see $tmp/run10-$how.log"
            case10_ok=1
        fi
    done
    check "--cpus pins the single-thread benches, not the thread sweeps" "$case10_ok"
fi

# --- case 11: a malformed --cpus is refused before anything runs ------------
# `N-N:1` is a stride list taskset itself accepts, so only the script's own
# grammar (digits, ',' and '-') can refuse it: neuter that and this fails.
bad_cpus="${first_cpu:-0}-${first_cpu:-0}:1"
set +e
"$script" --build-dir "$build_dir" --out "$tmp/out-badcpus" --cpus "$bad_cpus" \
    >"$tmp/run11.out" 2>"$tmp/run11.err"
rc11=$?
set -e
case11_ok=1
if [ "$rc11" -eq 2 ] && [ -s "$tmp/run11.err" ] &&
    [ ! -f "$tmp/out-badcpus/report.md" ]; then
    case11_ok=0
fi
check "a malformed --cpus is refused (exit 2), no report" "$case11_ok" \
    "$tmp/run11.err"

# --- case 12: a takes-arguments bench is named, not run; an unlike Delta ---
args_build="$tmp/build-args"
make_fixture "$args_build"
printf '%s\n' '#!/bin/sh' 'echo ran >"$0.ran"' 'exit 2' \
    >"$args_build/bench/bench_ptrie_append_on"
chmod +x "$args_build/bench/bench_ptrie_append_on"
args_out="$tmp/out-args"
# A pinned baseline against this unpinned run: unlike, with no taskset needed.
mkdir -p "$tmp/base-pinned/raw"
cp "$tmp/base/raw/bench_fake_a.txt" "$tmp/base-pinned/raw/"
printf '%s\n' '| Bench CPUs | `taskset -c 2,4` (not: x) |' >"$tmp/base-pinned/report.md"
set +e
"$script" --build-dir "$args_build" --out "$args_out" \
    --baseline "$tmp/base-pinned" >"$tmp/run12.log" 2>&1
rc12=$?
set -e
case12_ok=1
if [ "$rc12" -eq 0 ] && [ ! -e "$args_build/bench/bench_ptrie_append_on.ran" ] &&
    grep -q '^## bench_ptrie_append_on -- not run' "$args_out/report.md" &&
    grep -q '^UNLIKE RUNS:' "$args_out/report.md"; then
    case12_ok=0
fi
check "a takes-arguments bench is named, not run; an unlike Delta says so" \
    "$case12_ok" "$tmp/run12.log"

# --- case 13: a bench that prints its own SPDX header embeds without it ----
spdx_build="$tmp/build-spdx"
make_fixture "$spdx_build"
printf '%s\n' '#!/bin/sh' \
    'echo "<!-- SPDX-License-Identifier: CC-BY-4.0 -->"' \
    'echo "<!-- Copyright (c) 2026 Somebody -->"' \
    'echo "inner report body"' >"$spdx_build/bench/bench_fake_c"
chmod +x "$spdx_build/bench/bench_fake_c"
spdx_out="$tmp/out-spdx"
"$script" --build-dir "$spdx_build" --out "$spdx_out" >"$tmp/run13.log" 2>&1 ||
    true
case13_ok=1
if [ "$(grep -c 'SPDX-License-Identifier' "$spdx_out/report.md")" -eq 1 ] &&
    [ "$(grep -c '^<!-- Copyright' "$spdx_out/report.md")" -eq 1 ] &&
    grep -q '^inner report body$' "$spdx_out/report.md"; then
    case13_ok=0
fi
check "an embedded bench's own SPDX header is stripped (one header total)" \
    "$case13_ok" "$tmp/run13.log"

# --- case 14: a bench with no stdout still gets its section and the report --
empty_build="$tmp/build-empty"
make_fixture "$empty_build"
printf '%s\n' '#!/bin/sh' 'exit 3' >"$empty_build/bench/bench_fake_0empty"
chmod +x "$empty_build/bench/bench_fake_0empty"
empty_out="$tmp/out-empty"
"$script" --build-dir "$empty_build" --out "$empty_out" >"$tmp/run14.log" 2>&1 ||
    true
case14_ok=1
if [ -f "$empty_out/report.md" ] &&
    grep -q '^## bench_fake_0empty' "$empty_out/report.md" &&
    grep -q '^fake bench A: 42 widgets/s$' "$empty_out/report.md"; then
    case14_ok=0
fi
check "a bench with no output is reported and the later benches still run" \
    "$case14_ok" "$tmp/run14.log"

# --- case 15: macOS refuses --cpus and runs the benches through macos_qos --
if [ "$(uname -s)" != Darwin ]; then
    echo "skip - case 15: macOS only"
else
    qos_build="$tmp/build-qos"
    make_fixture "$qos_build"
    printf '%s\n' '#!/bin/sh' 'echo "$2" >>"$0.ran"' 'shift' 'exec "$@"' \
        >"$qos_build/macos_qos"
    chmod +x "$qos_build/macos_qos"
    set +e
    "$script" --build-dir "$qos_build" --out "$tmp/out-qoscpus" --cpus 0 \
        >"$tmp/run15a.out" 2>"$tmp/run15a.err"
    rc15=$?
    set -e
    qos_out="$tmp/out-qos"
    mkdir -p "$tmp/base-plain/raw"
    cp "$tmp/base/raw/bench_fake_a.txt" "$tmp/base-plain/raw/"
    printf '%s\n' '| Bench CPUs | unpinned |' >"$tmp/base-plain/report.md"
    "$script" --build-dir "$qos_build" --out "$qos_out" \
        --baseline "$tmp/base-plain" >"$tmp/run15.log" 2>&1 || true
    case15_ok=1
    if [ "$rc15" -eq 2 ] && grep -q 'macOS' "$tmp/run15a.err" &&
        [ ! -f "$tmp/out-qoscpus/report.md" ] &&
        grep -qx './bench_fake_a' "$qos_build/macos_qos.ran" &&
        grep -qx './bench_fake_b' "$qos_build/macos_qos.ran" &&
        grep -q '^fake bench A: 42 widgets/s$' "$qos_out/report.md" &&
        grep -q '^| Bench CPUs | unpinned (macOS: foreground role' \
            "$qos_out/report.md" &&
        grep -q '^UNLIKE RUNS:' "$qos_out/report.md"; then
        case15_ok=0
    fi
    check "macOS: --cpus is refused; every bench runs through macos_qos" \
        "$case15_ok" "$tmp/run15.log"
fi

# --- case 16 (gitea #1032): a bench whose `bench method:` line differs from
# the baseline's is named, not compared; the same method line on both sides
# is compared as before.
method_dir="$tmp/build-method"
make_fixture "$method_dir"
printf '%s\n' '#!/bin/sh' 'echo "bench method: 2 (docs/bench-method.md)"' \
    'echo "fake bench A: 42 widgets/s"' >"$method_dir/bench/bench_fake_a"
chmod +x "$method_dir/bench/bench_fake_a"
mkdir -p "$tmp/base-m1/raw" "$tmp/base-m2/raw"
echo "fake bench A: 21 widgets/s" >"$tmp/base-m1/raw/bench_fake_a.txt"
printf '%s\n' "bench method: 2 (docs/bench-method.md)" \
    "fake bench A: 21 widgets/s" >"$tmp/base-m2/raw/bench_fake_a.txt"
"$script" --build-dir "$method_dir" --out "$tmp/out-m1" \
    --baseline "$tmp/base-m1" >"$tmp/run16.log" 2>&1 || true
"$script" --build-dir "$method_dir" --out "$tmp/out-m2" \
    --baseline "$tmp/base-m2" >>"$tmp/run16.log" 2>&1 || true
case16_ok=1
if grep -q '^(not compared: this run is bench method: 2' \
    "$tmp/out-m1/report.md" 2>/dev/null &&
    ! grep -q '| 21 | 42 |' "$tmp/out-m1/report.md" &&
    grep -q '| 21 | 42 | +100.0% |' "$tmp/out-m2/report.md" &&
    ! grep -q '^(not compared' "$tmp/out-m2/report.md"; then
    case16_ok=0
fi
check "--baseline never compares across bench methods" "$case16_ok" \
    "$tmp/run16.log"

finished=1
if [ "$fails" -ne 0 ]; then
    echo "bench_report_selftest: $fails case(s) FAILED" >&2
    exit 1
fi
echo "bench_report_selftest: all cases passed"
exit 0
