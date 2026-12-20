#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/fuzz.sh -- the differential fuzzer's driver (gitea #322 v1).
#
# Loops a range of seeds; for each, runs tools/fuzz/gen.velo (the velo-
# written generator/printer -- see that file's own header for what is
# genuinely random vs templated) to produce one program, then hands it to
# tools/parity.sh (VM vs native backend comparison, already run inside a
# memory cage -- see tools/memcap.sh). Every program tools/fuzz/gen.velo
# produces is DESIGNED to type-check; one that does not is a GENERATOR bug
# and is counted/reported SEPARATELY from a backend finding (parity.sh's own
# exit classes), per the issue's own instruction not to conflate the two.
#
# TELLING A CHECKER REJECTION APART FROM A NATIVE DECLINE, BOTH OF WHICH
# EXIT 1 FROM `--emit-c`: this is the one piece of textual coupling in this
# tool, so it is isolated to one variable, `decline_sentinel` below. A
# whole-program native decline's diagnostic is that FIXED, generic string
# (src/velo/lang/codegen_program.c's velo_lang_codegen_c entry point); any OTHER
# "error:" line on a dry-run `--emit-c` is a real type error, i.e. this
# generator produced an ill-typed program. If a future codegen_program.c change
# rewords that sentinel, this script's "generator bug" / "decline" counts
# would swap meaning for whole-program declines -- `check_sentinel_present`
# below fails loudly at startup instead of silently miscounting, by grepping
# both the live SOURCE (so an edited tree is caught before a rebuild) and
# the velo BINARY itself (so a `--velo` pointing at a stale or different
# build, which could still match the source check, is also caught).
#
# A DRY-RUN EMIT THAT NEITHER SUCCEEDS NOR EXITS EXACTLY 1 (a cage-killed
# clock/memory timeout, 124, or a signal, >=128) IS NOT A CHECKER REJECTION
# -- only a plain "the type checker said no" exits 1. Anything else is left
# for tools/parity.sh's own caged, more careful run to classify (it has its
# own timeout/crash/decline handling); counting it here as a checker
# rejection would hide a real emitter crash or runaway behind the wrong
# bucket (found in review).
#
# Usage:
#   tools/fuzz.sh [-n count] [-s start-seed] [-o outdir] [--size N]
#                 [--velo PATH] [--coverage] [--no-parity] [--conc N|mix]
#                 [--gens S] [--ext S] [--fnval S] [--flow S] [--asan]
#
# -n count       how many seeds to run (default 100)
# -s start-seed  first seed (default 1); seeds run start-seed..start-seed+n-1
# -o outdir      where generated programs + findings go (default a fresh
#                dir under $VELO_SCRATCH -- NEVER /tmp, see CLAUDE.md)
# --size N       fixed --size for every seed (default: varies 1..6 by seed,
#                for shape variety across one run)
# --velo PATH    the velo binary to use for gen.velo (default: build/src/velo
#                next to this script's repo root)
# --coverage     after the run, report AST-KIND COVERAGE (gitea #372): which
#                curated `ast` variants the seed range's programs were built
#                from, against every variant src/velo/lang/stdlib/ast.velo
#                itself defines (see `coverage_report` below for how "all"
#                is derived -- never a hand list here)
# --no-parity    generate (and, with --coverage, measure) only: skip the
#                dry-run emit and tools/parity.sh entirely (so a --flow
#                program's `# fuzz-expect:` is not checked either)
# --conc N|mix   the CONCURRENCY knob (gitea #372 slice 3): gen.velo builds
#                its concurrency family for N cores and parity.sh runs the
#                program at VELO_CORES=N, per docs/lang/execution-order.md
#                §3.2 -- N = 1 compares EXACTLY (G and D orders), N > 1
#                compares VELO_PARITY_ORDER=sorted (sorted lines + rc +
#                first fault line); both add VELO_PARITY_GCHECK (the tagged
#                G-subsequence check). `mix` picks per seed: seed % 3 = 0
#                off, 1 one core, 2 two cores. A finding's file name
#                carries `_conc<N>`; reproduce it with the same VELO_CORES /
#                VELO_PARITY_ORDER / VELO_PARITY_GCHECK in the environment.
# --gens S       the GENERATOR-CONVERGENCE family (gitea #568 S7;
#                docs/generators-design.md §7): S is `all` or a comma list
#                of shape numbers (gen.velo's section header lists them).
#                Its programs run with VELO_PARITY_GEN_CHECK=1 -- the trace
#                on (`--trace-gen` on both sides) plus the trace invariants
#                of tools/gen_trace_invariants.awk -- and a finding's file
#                name carries `_gens`; reproduce it with
#                VELO_PARITY_GEN_CHECK=1 in the environment.
# --ext S        the @EXTERN MARSHALLING family (gitea #569 S6;
#                docs/extern-marshalling-design.md §6), S as for --gens. The
#                program carries its own C library as `#H| ` (header) and
#                `#C| ` (source) comment lines; this script extracts them
#                into <outdir>/seed_<N>.ext/, compiles libvelo_fuzzext.so
#                there (a compile failure is a GENERATOR failure) and runs
#                parity with VELO_PARITY_LIB_PATH on that directory and
#                VELO_EXTERN_SCHEDULERS=1 (shape 7's dispatch tier). A
#                finding's name carries `_ext`, and its .ext/ directory is
#                saved beside it: reproduce with VELO_PARITY_LIB_PATH=<it>
#                VELO_EXTERN_SCHEDULERS=1.
# --fnval S      the FUNCTION-VALUE family (gitea #567 S6 + S4;
#                docs/function-values-design.md §6), S as for --gens (shape
#                5 is the crossing: a closure as a spawn argument / await
#                result / struct field / list element). A finding's name
#                carries `_fnval`.
# --flow S       the CHECKER-SOUNDNESS family (gitea #745; docs/fuzzer.md),
#                S as for --gens: 1 handle moves across if/else, loops and
#                defer bodies, 2 refined locals rebound on loop edges and
#                joins, 3 defer/errdefer bodies on outer locals, 4 labelled
#                break/continue carrying state, 5 lambdas shadowing outer
#                names. One program in four carries one deliberately ILLEGAL
#                unit and a `# fuzz-expect: <diagnostic substring>` line this
#                script holds the checker to: an ACCEPTED one is a WRONG
#                ACCEPTANCE finding (class 7, file `_class7_wrongaccept`), a
#                refusal with another diagnostic a WRONG DIAGNOSTIC one
#                (class 8). Every checker refusal, expected or not, is
#                tallied per diagnostic in the closing `refusals:` block. A
#                finding's name carries `_flow`; reproduce it by running
#                `velo --emit-c` on the saved program (tools/fuzz_min.sh
#                keeps a parity.sh class and does not apply to class 7/8).
#                The illegal unit is drawn only when no other knob family
#                is on: a refused program never reaches parity, which would
#                leave that family's units unrun.
# --asan         run tools/parity-asan.sh (needs build-asan/) INSTEAD of
#                tools/parity.sh: the sanitizer pass over the native side
#                (shape 4's `free=` leak class). Refused (exit 2) with
#                --gens or a --conc that can reach N > 1 (parity-asan.sh
#                reads no order/trace knob), and without build-asan/.
#
# Exit status: 0 even when findings are reported (this is a SURVEY tool, not
# a gate -- tests/system's fuzz_smoke ctest case is the gate, and it fails on
# an unlisted finding). Non-zero only for a USAGE/SETUP error.
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
# shellcheck disable=SC1091
. "$root/tools/scratch_root.sh"
# shellcheck disable=SC1091
. "$root/tools/memcap.sh"

count=100
start_seed=1
outdir=""
size_fixed=""
velo="${VELO_BUILD_DIR:-$root/build}/src/velo"
decline_sentinel="the C backend cannot natively compile this program"
coverage=0
parity=1
conc_mode=0
gens_spec=""
ext_spec=""
fnval_spec=""
flow_spec=""
parity_tool=parity.sh

while [ $# -gt 0 ]; do
    flag=$1
    case "$flag" in
    -n | -s | -o | --size | --velo | --conc | --gens | --ext | --fnval | --flow)
        if [ $# -lt 2 ]; then
            echo "fuzz.sh: $flag requires a value" >&2
            exit 2
        fi
        ;;
    esac
    case "$flag" in
    -n)
        count=$2
        shift 2
        ;;
    -s)
        start_seed=$2
        shift 2
        ;;
    -o)
        outdir=$2
        shift 2
        ;;
    --size)
        size_fixed=$2
        shift 2
        ;;
    --velo)
        velo=$2
        shift 2
        ;;
    --coverage)
        coverage=1
        shift
        ;;
    --conc)
        conc_mode=$2
        case "$conc_mode" in
        mix | [0-9] | [0-9][0-9]) ;;
        *)
            echo "fuzz.sh: --conc takes a core count or 'mix': $conc_mode" >&2
            exit 2
            ;;
        esac
        shift 2
        ;;
    --gens)
        gens_spec=$2
        case "$gens_spec" in
        all) ;;
        "" | *[!0-9,]*)
            echo "fuzz.sh: --gens takes 'all' or a comma list of shapes: $gens_spec" >&2
            exit 2
            ;;
        esac
        shift 2
        ;;
    --ext)
        ext_spec=$2
        case "$ext_spec" in
        all) ;;
        "" | *[!0-9,]*)
            echo "fuzz.sh: --ext takes 'all' or a comma list of shapes: $ext_spec" >&2
            exit 2
            ;;
        esac
        shift 2
        ;;
    --fnval)
        fnval_spec=$2
        case "$fnval_spec" in
        all) ;;
        "" | *[!0-9,]*)
            echo "fuzz.sh: --fnval takes 'all' or a comma list of shapes: $fnval_spec" >&2
            exit 2
            ;;
        esac
        shift 2
        ;;
    --flow)
        flow_spec=$2
        case "$flow_spec" in
        all) ;;
        "" | *[!0-9,]*)
            echo "fuzz.sh: --flow takes 'all' or a comma list of shapes: $flow_spec" >&2
            exit 2
            ;;
        esac
        shift 2
        ;;
    --asan)
        parity_tool=parity-asan.sh
        shift
        ;;
    --no-parity)
        parity=0
        shift
        ;;
    *)
        echo "fuzz.sh: unknown argument: $flag" >&2
        exit 2
        ;;
    esac
done

# A shape list must name at least one shape the family has (gen.velo's
# parse_shapes drops an out-of-range number silently, which would run a
# `_gens`-named seed with no family in it).
check_shapes() {
    [ -n "$2" ] || return 0
    [ "$2" = all ] && return 0
    for cs_n in $(printf '%s\n' "$2" | tr ',' ' '); do
        if [ "$cs_n" -ge 1 ] 2>/dev/null && [ "$cs_n" -le "$3" ]; then
            return 0
        fi
    done
    echo "fuzz.sh: $1 names no shape in 1..$3: $2" >&2
    exit 2
}
check_shapes --gens "$gens_spec" 8
check_shapes --ext "$ext_spec" 7
check_shapes --fnval "$fnval_spec" 6
check_shapes --flow "$flow_spec" 5
# --asan runs tools/parity-asan.sh, which reads none of the order or trace
# knobs: refuse the combinations it would silently weaken, and a missing
# instrumented build once, up front (its 77 would otherwise land per seed).
if [ "$parity_tool" = parity-asan.sh ]; then
    if [ -n "$gens_spec" ]; then
        echo "fuzz.sh: --asan cannot run --gens (parity-asan.sh has no trace or invariants)" >&2
        exit 2
    fi
    case "$conc_mode" in
    0 | 1) ;;
    *)
        echo "fuzz.sh: --asan needs --conc 0 or 1 (parity-asan.sh compares exactly)" >&2
        exit 2
        ;;
    esac
    if [ ! -d "${VELO_ASAN_BUILD:-$root/build-asan}" ]; then
        echo "fuzz.sh: --asan needs an instrumented build at ${VELO_ASAN_BUILD:-$root/build-asan}" >&2
        exit 2
    fi
fi

if [ ! -x "$velo" ]; then
    echo "fuzz.sh: no velo binary at $velo (build first)" >&2
    exit 2
fi
# ABSOLUTIZE: parity.sh cd's into a scratch build directory before
# its own VM-comparison run, so a RELATIVE --velo/$1 (e.g. plain
# "build/src/velo", exactly what a caller at the repo root naturally
# types) resolves against the WRONG directory there and the VM side
# fails with a bare "command not found" (rc=127) that looks exactly
# like a VM/native divergence finding until read closely -- found live
# while building this tool (gitea #322) by this script.
velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo")

check_sentinel_present() {
    if ! grep -qF "$decline_sentinel" \
        "$root/src/velo/lang/codegen_program.c" 2>/dev/null; then
        echo "fuzz.sh: the whole-program decline sentinel string is not" \
            "present (verbatim) in src/velo/lang/codegen_program.c any more --" \
            "this script's checker-rejected-vs-declined split depends on" \
            "it; update \$decline_sentinel above and this check together" >&2
        exit 2
    fi
    if ! grep -qaF "$decline_sentinel" "$velo" 2>/dev/null; then
        echo "fuzz.sh: the decline sentinel string is not present in the" \
            "velo binary '$velo' -- it may be stale or built from a" \
            "different tree than the source this check just read; rebuild" \
            "before running" >&2
        exit 2
    fi
}
check_sentinel_present

# Memory cage declaration (mandatory before any velo_memcap_run_capped
# call -- see tools/memcap.sh's own header). Every child this script spawns
# is the velo binary itself, directly, so velo_memcap_guard_binary is the
# right declaration (not velo_memcap_guard_none).
mem_kb=${VELO_FUZZ_MEM_KB:-2097152}
velo_memcap_require_kb "$mem_kb" VELO_FUZZ_MEM_KB
velo_memcap_guard_binary "$velo"

velo_scratch_require_space 2048
if [ -z "$outdir" ]; then
    outdir=$(mktemp -d "$VELO_SCRATCH/fuzz-run-XXXXXX")
else
    mkdir -p "$outdir"
fi
findings_dir="$outdir/findings"
mkdir -p "$findings_dir"
rcdir="$outdir/.memcap"
mkdir -p "$rcdir"
: >"$outdir/.coverage.keys" # this run's keys only, even in a reused -o dir

gen_ok=0
gen_failed=0
checker_rejected=0
native_ok=0
declined=0
f_compile=0
f_diverge=0
f_crash=0
f_other=0
expected_rejected=0
f_wrongacc=0
f_wrongdiag=0
: >"$outdir/.refusals" # this run's refusal tally only, even in a reused -o dir

end_seed=$((start_seed + count - 1))
seed=$start_seed
while [ "$seed" -le "$end_seed" ]; do
    if [ -n "$size_fixed" ]; then
        size=$size_fixed
    else
        size=$(((seed % 6) + 1))
    fi
    if [ "$conc_mode" = mix ]; then
        conc=$((seed % 3))
    else
        conc=$conc_mode
    fi
    # The parity environment for this seed's core count (see --conc).
    p_cores=''
    p_order=exact
    p_gcheck=0
    csuf=''
    if [ "$conc" -gt 0 ]; then
        p_gcheck=1
        csuf=_conc$conc
        if [ "$conc" -gt 1 ]; then
            p_cores=$conc
            p_order=sorted
        fi
    fi

    # The convergence families (gitea #372 rows of #568 S7 / #569 S6 /
    # #567 S6): their gen.velo knobs and the parity environment they need.
    fam_args=''
    p_gencheck=0
    if [ -n "$gens_spec" ]; then
        fam_args="$fam_args --gens $gens_spec"
        p_gencheck=1
        csuf=${csuf}_gens
    fi
    if [ -n "$fnval_spec" ]; then
        fam_args="$fam_args --fnval $fnval_spec"
        csuf=${csuf}_fnval
    fi
    if [ -n "$flow_spec" ]; then
        fam_args="$fam_args --flow $flow_spec"
        csuf=${csuf}_flow
    fi
    p_libpath=${VELO_PARITY_LIB_PATH:-}
    p_xsched=${VELO_EXTERN_SCHEDULERS:-}
    extdir=''
    if [ -n "$ext_spec" ]; then
        fam_args="$fam_args --ext $ext_spec"
        csuf=${csuf}_ext
        extdir="$outdir/seed_${seed}.ext"
        p_libpath=$extdir
        p_xsched=1
    fi

    prog="$outdir/seed_${seed}.velo"
    gen_log="$outdir/seed_${seed}.gen.log"
    gen_rc=0
    velo_memcap_run_capped "$rcdir/seed_${seed}_gen" "$mem_kb" 20 \
        "'$velo' --quiet '$root/tools/fuzz/gen.velo' --seed $seed --size $size --conc $conc$fam_args" \
        >"$prog" 2>"$gen_log" || gen_rc=$?
    if [ "$gen_rc" -ne 0 ]; then
        gen_failed=$((gen_failed + 1))
        echo "seed=$seed size=$size GENERATOR ITSELF FAILED rc=$gen_rc (see $gen_log)"
        seed=$((seed + 1))
        continue
    fi
    # The @extern family's own C library (--ext): extracted from the
    # program's `#H| `/`#C| ` lines and compiled; a library that does not
    # compile is the GENERATOR's bug.
    if [ -n "$extdir" ]; then
        rm -rf "$extdir"
        mkdir -p "$extdir"
        sed -n 's/^#H| //p' "$prog" >"$extdir/velo_fuzzext.h"
        sed -n 's/^#C| //p' "$prog" >"$extdir/velo_fuzzext.c"
        if ! timeout 120 ${CC:-cc} -shared -fPIC -O1 -Wall -Wextra -Werror \
            -I "$extdir" -o "$extdir/libvelo_fuzzext.so" \
            "$extdir/velo_fuzzext.c" >"$extdir/cc.log" 2>&1; then
            gen_failed=$((gen_failed + 1))
            cat "$extdir/cc.log" >>"$gen_log"
            echo "seed=$seed size=$size GENERATOR ITSELF FAILED (its --ext C library did not compile; see $gen_log)"
            seed=$((seed + 1))
            continue
        fi
    fi
    gen_ok=$((gen_ok + 1))
    # The generator's own coverage line (gen.velo's `cov_*` walk), one key
    # per line, for coverage_report below.
    sed -n 's/^# fuzz-coverage: //p' "$prog" | tr ' ' '\n' >>"$outdir/.coverage.keys"
    if [ "$parity" -eq 0 ]; then
        seed=$((seed + 1))
        continue
    fi

    dryrun_err="$outdir/seed_${seed}.emit.err"
    dryrun_rc=0
    velo_memcap_run_capped "$rcdir/seed_${seed}_emit" "$mem_kb" 30 \
        "'$velo' --emit-c '$prog'" >/dev/null 2>"$dryrun_err" || dryrun_rc=$?
    # The --flow family's expectation: a program carrying one illegal unit
    # names the diagnostic the checker must refuse it with.
    expect=$(sed -n 's/^# fuzz-expect: //p' "$prog" | head -n 1)
    if [ -n "$expect" ]; then
        wa_first=$(grep -m1 "error:" "$dryrun_err" || true)
        case "$dryrun_rc:$wa_first" in
        0:* | 1:*"$decline_sentinel"*)
            # the checker ACCEPTED a program built to be refused
            f_wrongacc=$((f_wrongacc + 1))
            cp "$prog" "$findings_dir/seed_${seed}${csuf}_class7_wrongaccept.velo"
            {
                echo "fuzz: WRONG ACCEPTANCE: the checker accepted a program built to be refused"
                echo "fuzz: expected a diagnostic containing: $expect"
                echo "fuzz: emit-c rc=$dryrun_rc: ${wa_first:-none}"
            } >"$findings_dir/seed_${seed}${csuf}_class7_wrongaccept.log"
            echo "seed=$seed size=$size FINDING class=7 (WRONG ACCEPTANCE: expected '$expect') -- saved"
            seed=$((seed + 1))
            continue
            ;;
        1:*"$expect"*)
            expected_rejected=$((expected_rejected + 1))
            printf 'expected %s\n' "$wa_first" >>"$outdir/.refusals"
            seed=$((seed + 1))
            continue
            ;;
        1:*)
            f_wrongdiag=$((f_wrongdiag + 1))
            cp "$prog" "$findings_dir/seed_${seed}${csuf}_class8_wrongdiag.velo"
            {
                echo "fuzz: WRONG DIAGNOSTIC: expected a diagnostic containing: $expect"
                echo "fuzz: got: $wa_first"
            } >"$findings_dir/seed_${seed}${csuf}_class8_wrongdiag.log"
            printf 'wrongdiag %s\n' "$wa_first" >>"$outdir/.refusals"
            echo "seed=$seed size=$size FINDING class=8 (WRONG DIAGNOSTIC: expected '$expect', got: $wa_first) -- saved"
            seed=$((seed + 1))
            continue
            ;;
        *)
            # a cage kill, a signal or an odd exit on the dry run: no verdict
            # on the expectation, and the program must NOT go on to
            # parity.sh (its own emit would exit 1 on the checker error and
            # read as a safe DECLINE, silently dropping the expectation)
            f_other=$((f_other + 1))
            cp "$prog" "$findings_dir/seed_${seed}${csuf}_classOTHER_rc${dryrun_rc}.velo"
            cp "$dryrun_err" "$findings_dir/seed_${seed}${csuf}_classOTHER_rc${dryrun_rc}.log"
            echo "seed=$seed size=$size FINDING class=OTHER (dry-run emit rc=$dryrun_rc on an expect-refuse program) -- saved"
            seed=$((seed + 1))
            continue
            ;;
        esac
    fi
    if [ "$dryrun_rc" -eq 0 ]; then
        : # type-checks and lowers natively at the whole-program level
    elif [ "$dryrun_rc" -eq 1 ]; then
        # ONLY a plain exit-1 is "the checker said no" -- see this script's
        # own header for why 124/>=128 are handled in the else arm instead.
        first_err=$(grep -m1 "error:" "$dryrun_err" || true)
        case "$first_err" in
        *"$decline_sentinel"*)
            : # whole-program native decline -- let parity.sh classify below
            ;;
        *)
            checker_rejected=$((checker_rejected + 1))
            printf 'unexpected %s\n' "$first_err" >>"$outdir/.refusals"
            echo "seed=$seed size=$size CHECKER REJECTED: $first_err"
            seed=$((seed + 1))
            continue
            ;;
        esac
    else
        : # cage-killed clock (124) or signal (>=128) on the dry run --
          # not a checker rejection; fall through and let parity.sh's own
          # caged run classify it (its own timeout/crash handling).
    fi

    par_log="$outdir/seed_${seed}.parity.log"
    # VELO_CORES is set only for a multi-core seed and unset for a --conc 1
    # seed: unset is the single-core run (tools/parity.sh's header); a
    # caller's own value is kept only without the concurrency family.
    if (
        if [ -n "$p_cores" ]; then
            VELO_CORES=$p_cores
            export VELO_CORES
        elif [ "$conc" -eq 1 ]; then
            # the one-core shapes are exact only at one core
            unset VELO_CORES
        fi
        if [ -n "$p_libpath" ]; then
            VELO_PARITY_LIB_PATH=$p_libpath
            export VELO_PARITY_LIB_PATH
        fi
        if [ -n "$p_xsched" ]; then
            VELO_EXTERN_SCHEDULERS=$p_xsched
            export VELO_EXTERN_SCHEDULERS
        fi
        VELO_BIN=$velo VELO_PARITY_ORDER=$p_order VELO_PARITY_GCHECK=$p_gcheck \
            VELO_PARITY_GEN_CHECK=$p_gencheck \
            exec timeout 120 "$root/tools/$parity_tool" "$prog"
    ) >"$par_log" 2>&1; then
        par_rc=0
    else
        par_rc=$?
    fi

    case "$par_rc" in
    0)
        native_ok=$((native_ok + 1))
        ;;
    3)
        declined=$((declined + 1))
        ;;
    4)
        f_compile=$((f_compile + 1))
        cp "$prog" "$findings_dir/seed_${seed}${csuf}_class4_compile.velo"
        cp "$par_log" "$findings_dir/seed_${seed}${csuf}_class4_compile.log"
        [ -z "$extdir" ] || cp -r "$extdir" "$findings_dir/seed_${seed}${csuf}.ext"
        echo "seed=$seed size=$size conc=$conc FINDING class=4 (C compile failure) -- saved"
        ;;
    5)
        f_diverge=$((f_diverge + 1))
        cp "$prog" "$findings_dir/seed_${seed}${csuf}_class5_diverge.velo"
        cp "$par_log" "$findings_dir/seed_${seed}${csuf}_class5_diverge.log"
        [ -z "$extdir" ] || cp -r "$extdir" "$findings_dir/seed_${seed}${csuf}.ext"
        echo "seed=$seed size=$size conc=$conc FINDING class=5 (VM/native DIVERGENCE) -- saved"
        ;;
    6)
        f_crash=$((f_crash + 1))
        cp "$prog" "$findings_dir/seed_${seed}${csuf}_class6_crash.velo"
        cp "$par_log" "$findings_dir/seed_${seed}${csuf}_class6_crash.log"
        [ -z "$extdir" ] || cp -r "$extdir" "$findings_dir/seed_${seed}${csuf}.ext"
        echo "seed=$seed size=$size conc=$conc FINDING class=6 (emitter crashed) -- saved"
        ;;
    *)
        f_other=$((f_other + 1))
        cp "$prog" "$findings_dir/seed_${seed}${csuf}_classOTHER_rc${par_rc}.velo"
        cp "$par_log" "$findings_dir/seed_${seed}${csuf}_classOTHER_rc${par_rc}.log"
        echo "seed=$seed size=$size conc=$conc FINDING class=OTHER rc=$par_rc -- saved"
        ;;
    esac

    seed=$((seed + 1))
done

# AST-KIND COVERAGE (gitea #372). "All" is read from the `ast` module's own
# source every run, so a variant added there shows up here as MISSING until
# the generator builds it -- never silently absent from the denominator:
#   Expr / Stmt   the members of `type Expr = ...` / `type Stmt = ...`,
#                 minus `Opaque` (the reflect-side stability valve: a
#                 handle to a REAL node, which a generator cannot mint);
#   BinOp / UnOp / AssignOp / PatKind   the members of those enums;
#   TypeForm      the fields of `struct Type` -- `name` stands for a bare
#                 named type, every other field for the form it carries
#                 (generic `args`, an error union's `errors`, ...);
#   NumEdge       the numeric family's edge-constant pool (gitea #372
#                 slice 2), read from gen.velo's `PoolConst("<name>", ...)`
#                 rows -- the one category whose "all" is the generator's
#                 own table, since the pool is not an `ast` variant;
#   Shape         (slice 3) the text-spliced shapes (generators,
#                 concurrency, f-strings, parse edges) the ast walk cannot
#                 see, read from gen.velo's `"Shape.<name>"` literals.
# The NUMERATOR is gen.velo's `cov_*` walk over the values it built (keys
# like `Expr.Call`, `BinOp.12`; enums by ordinal). Two checks keep the walk
# honest: a key outside the derived set is an UNKNOWN key, and a derived
# variant the walk has no arm for (its key never appears in gen.velo) is a
# WALKER GAP -- both are reported and make fuzz_smoke fail.
coverage_report() {
    ast_src="$root/src/velo/lang/stdlib/ast.velo"
    all="$outdir/.coverage.all"
    {
        for sum in Expr Stmt; do
            sed -n "s/^type $sum = //p" "$ast_src" | tr '|' '\n' |
                sed 's/^ *//; s/ *$//' | grep -v '^Opaque$' |
                sed "s/^/$sum./"
        done
        for en in BinOp UnOp AssignOp PatKind; do
            awk -v en="$en" '
                $0 ~ "^enum " en ":" { on = 1; next }
                on && /^[^ ]/ { on = 0 }
                on && /^    [A-Z_][A-Z0-9_]* = [0-9]+$/ {
                    print en "." $3 " " $1
                }' "$ast_src"
        done
        # A field line is one outside the struct's docstring (which can
        # itself hold an indented `word: ...` line).
        awk '
            /^struct Type:/ { on = 1; indoc = 0; next }
            on && /^[^ ]/ { on = 0 }
            on {
                n = gsub(/\"\"\"/, "&")
                if (n % 2 == 1) { indoc = !indoc; next }
                if (n > 0 || indoc) { next }
                if ($0 ~ /^    [a-z_]+: /) {
                    f = $1; sub(":", "", f); print "TypeForm." f
                }
            }
        ' "$ast_src"
        # NumEdge (gitea #372 slice 2): the numeric family's edge-constant
        # pool, read from gen.velo's own `PoolConst("<name>", ...)` rows.
        grep -o 'PoolConst("[a-z0-9_]*"' "$root/tools/fuzz/gen.velo" |
            sed 's/^PoolConst("\(.*\)"$/NumEdge.\1/' | sort -u
        # Shape (gitea #372 slice 3): the text-spliced shapes the `ast` walk
        # cannot see (generators, concurrency, f-strings, ...), read from
        # gen.velo's own `"Shape.<name>"` literals.
        grep -o '"Shape\.[a-z0-9_]*"' "$root/tools/fuzz/gen.velo" |
            tr -d '"' | sort -u
    } >"$all"
    seen="$outdir/.coverage.seen"
    sort -u "$outdir/.coverage.keys" 2>/dev/null | grep -v '^$' >"$seen" || true
    cov_bad=0
    summary="fuzz-coverage:"
    for cat in Expr Stmt TypeForm BinOp UnOp AssignOp PatKind NumEdge Shape; do
        n_all=0
        n_hit=0
        missing=""
        # Each line of $all is "<key>" or "<key> <member name>" (enums).
        while read -r key name; do
            case "$key" in "$cat".*) ;; *) continue ;; esac
            n_all=$((n_all + 1))
            label=${name:-${key#*.}}
            if grep -qxF "$key" "$seen"; then
                n_hit=$((n_hit + 1))
            else
                missing="$missing $label"
            fi
            if ! grep -qF "\"$cat." "$root/tools/fuzz/gen.velo"; then
                echo "coverage: WALKER GAP: gen.velo has no $cat key at all" >&2
                cov_bad=1
            elif [ "$cat" = Expr ] || [ "$cat" = Stmt ]; then
                if ! grep -qF "\"$key\"" "$root/tools/fuzz/gen.velo"; then
                    echo "coverage: WALKER GAP: gen.velo's cov_* walk has no arm for $key" >&2
                    cov_bad=1
                fi
            fi
        done <"$all"
        echo "coverage: $cat $n_hit/$n_all missing:${missing:- none}"
        summary="$summary $cat=$n_hit/$n_all"
    done
    while read -r key; do
        if ! cut -d' ' -f1 "$all" | grep -qxF "$key"; then
            echo "coverage: UNKNOWN key '$key' (not a variant ast.velo defines)" >&2
            cov_bad=1
        fi
    done <"$seen"
    echo "$summary walker_ok=$((1 - cov_bad))"
}

# The refusal mix (gitea #745): every checker refusal, expected (a --flow
# program built to be refused) or not, per diagnostic. The diagnostic is
# normalised -- quoted names and numbers dropped -- so one message is one row.
refusal_report() {
    [ -s "$outdir/.refusals" ] || return 0
    echo "refusals:"
    sed -e "s/^\([a-z]*\) .*: error: /\1 /" \
        -e "s/'[^']*'/'_'/g" -e 's/[0-9][0-9]*/N/g' "$outdir/.refusals" |
        sort | uniq -c | sort -rn | sed 's/^/refusals:   /'
}

total=$((gen_ok))
echo "fuzz: outdir=$outdir"
echo "fuzz: requested=$count generated=$total gen_failed=$gen_failed" \
    "checker_rejected=$checker_rejected expected_rejected=$expected_rejected" \
    "native_ok=$native_ok declined=$declined" \
    "findings[compile=$f_compile diverge=$f_diverge crash=$f_crash other=$f_other" \
    "wrong_accept=$f_wrongacc wrong_diag=$f_wrongdiag]"
refusal_report
if [ "$coverage" -eq 1 ]; then
    coverage_report
fi
