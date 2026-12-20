#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/parity.sh: the signal-vs-returned-status split (gitea
# #465) and the order knobs (gitea #372 slice 3).
#
#   parity_selftest.sh <build-dir>
#
# 1. a program whose main RETURNS 141 (== 128+SIGPIPE) on both backends is
#    PARITY ok, exit 0  (not "BOTH SIDES DIED ABNORMALLY", exit 5);
# 2. a REAL signal is reported as one: a stub `velo` that runs the program
#    for --emit-c / --link-libs by delegating to the real binary, but dies of
#    SIGSEGV when asked to RUN it, against a native side that RETURNS 139
#    (the same number a SIGSEGV death shows in a shell). Equal rc and equal
#    stdout, so only the real wait status can tell them apart: exit 5 and
#    the "died of a signal" line.
# 3. a killed timer on one side is never PARITY ok.
# 4-12. the order knobs (gitea #372 slice 3): VELO_PARITY_GCHECK and
#    VELO_PARITY_ORDER=sorted (see tools/parity.sh's header).
# Then the generator trace and its invariants, the stdout bound (OUTPUT RUNAWAY) and the
# absent-@extern-header SKIP with its toolchain-break negative (gitea #665).
# SKIPS (77) without velo, static libs, a compiler or GNU time.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=$(CDPATH= cd -- "${1:-$root/build}" && pwd)
velo=$build/src/velo

skip() {
    echo "parity_selftest: SKIP — $1" >&2
    exit 77
}
[ -x "$velo" ] || skip "no velo binary at $velo"
command -v "${CC:-cc}" >/dev/null 2>&1 || skip "no C compiler"
[ -n "$(find "$build/src" -name 'libvelo_*.a' 2>/dev/null | head -1)" ] ||
    skip "no static libvelo_*.a under $build/src"
. "$root/tools/memcap.sh"
velo_memcap_have_gnu_time || skip "no GNU time"
. "$root/tools/scratch_root.sh"

tmp=$(mktemp -d "$VELO_SCRATCH/velo_parity_selftest_XXXXXX")
trap 'rm -rf "$tmp"' EXIT

fails=0
check() {
    if [ "$2" -eq 0 ]; then
        echo "ok - $1"
    else
        echo "FAIL - $1"
        fails=$((fails + 1))
    fi
}
# run_parity <velo> <prog> [NAME=value...]: the trailing assignments are the
# run's environment, through env(1). A prefix assignment before a shell
# function (`X=1 run_parity ...`) persists after it in bash 3.2's sh (macOS).
run_parity() {
    _rp_velo=$1
    _rp_prog=$2
    shift 2
    env "$@" VELO_BIN="$_rp_velo" VELO_PARITY_LIBDIR="$build/src" \
        sh "$root/tools/parity.sh" "$_rp_prog" >"$tmp/out" 2>&1
    prc=$?
}

for n in 141 139; do
    cat >"$tmp/ret$n.velo" <<EOP
"""Returns $n."""

task main() -> int:
    """Return a status above 128 as a plain value."""
    return $n
EOP
done

# 1. returned 141 on both sides: parity ok.
prc=0
run_parity "$velo" "$tmp/ret141.velo" || :
r=1
if [ "$prc" -eq 0 ] && grep -q 'PARITY ok' "$tmp/out"; then r=0; fi
check "returned 141 on both backends is PARITY ok" $r

# 1b. an OUT-OF-TREE build (gitea #1155): parity.sh run from a directory that
#    is no git worktree, with only VELO_BIN naming the build (its archives sit
#    beside the binary), and the ladder planner's --list-regexes likewise.
if (cd "$tmp" && git rev-parse --show-toplevel >/dev/null 2>&1); then
    echo "skip - out-of-tree rows (the scratch root is inside a git worktree)"
else
    prc=0
    (cd "$tmp" && VELO_BIN=$velo sh "$root/tools/parity.sh" "$tmp/ret141.velo") \
        >"$tmp/out" 2>&1 || prc=$?
    r=1
    if [ "$prc" -eq 0 ] && grep -q 'PARITY ok' "$tmp/out"; then r=0; fi
    check "parity.sh works from a directory outside any git worktree" $r
    # a RELATIVE build dir (the VM side runs after a cd)
    prc=0
    rel=$(cd "$tmp" && sh -c 'cd "$1" && pwd' _ "$(dirname "$velo")/..")
    (cd "$(dirname "$rel")" && VELO_BUILD_DIR=$(basename "$rel") \
        sh "$root/tools/parity.sh" "$tmp/ret141.velo") >"$tmp/out" 2>&1 || prc=$?
    r=1
    if [ "$prc" -eq 0 ] && grep -q 'PARITY ok' "$tmp/out"; then r=0; fi
    check "parity.sh takes a relative VELO_BUILD_DIR" $r
    # ladder_paths.sh --list-regexes from a worktree of ANOTHER repo (the
    # table is the script's own, via check_nightly_labels.sh's --table)
    r=1
    if (cd "$tmp" && sh "$root/tools/ladder_paths.sh" --table \
        "$root/tools/ladder_paths.tsv" --list-regexes) >"$tmp/out" 2>&1 &&
        grep -q '^nightly-' "$tmp/out"; then r=0; fi
    check "ladder_paths.sh --list-regexes reads the table it is given" $r
fi

# 2. a stub velo that dies of a real SIGSEGV when it RUNS a program.
cat >"$tmp/stubvelo" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs | --include-flags) exec "$velo" "\$@" ;;
esac
ulimit -c 0
kill -SEGV \$\$
EOS
chmod +x "$tmp/stubvelo"
prc=0
run_parity "$tmp/stubvelo" "$tmp/ret139.velo" || :
r=1
if [ "$prc" -eq 5 ] && grep -q 'died of a signal' "$tmp/out"; then r=0; fi
check "a real signal on one side (equal rc 139) is exit 5, reported as a signal" $r

# 3. time ITSELF killed (empty -o file, rc 137) on the VM side, native
#    returning 137: two non-answers must not be PARITY ok.
cat >"$tmp/stubkill" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs | --include-flags) exec "$velo" "\$@" ;;
esac
kill -KILL \$PPID
sleep 5
EOS
chmod +x "$tmp/stubkill"
printf '"""R."""\n\ntask main() -> int:\n    """R."""\n    return 137\n' >"$tmp/ret137.velo"
prc=0
run_parity "$tmp/stubkill" "$tmp/ret137.velo" || :
r=1
if [ "$prc" -ne 0 ] && ! grep -q 'PARITY ok' "$tmp/out"; then r=0; fi
check "a killed timer on one side is never PARITY ok" $r

# 3b. gitea #543: a main RETURNING 127 (or 126) on both sides is agreement,
#    not "both sides died" -- GNU time ran the program, so there is no
#    "cannot run" evidence. A GENUINE launch failure on both sides still is
#    one: a CC stub deletes the compiled ./prog (native: time cannot run it,
#    127) and a stub velo drops its exec bit once --include-flags has been
#    asked (VM: time cannot run it, 126).
for n in 127 126; do
    printf '"""R."""\n\ntask main() -> int:\n    """R."""\n    return %s\n' "$n" >"$tmp/ret$n.velo"
    prc=0
    run_parity "$velo" "$tmp/ret$n.velo" || :
    r=1
    if [ "$prc" -eq 0 ] && grep -q 'PARITY ok' "$tmp/out"; then r=0; fi
    check "returned $n on both backends is PARITY ok" $r
done
cat >"$tmp/stubcc" <<EOS
#!/bin/sh
${CC:-cc} "\$@" || exit \$?
prev=''
for a in "\$@"; do
    [ "\$prev" = -o ] && [ "\$(basename "\$a")" = prog ] && rm -f "\$a"
    prev=\$a
done
exit 0
EOS
cat >"$tmp/stubnox" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs) exec "$velo" "\$@" ;;
--include-flags)
    "$velo" "\$@"
    rc=\$?
    chmod -x "\$0"
    exit \$rc
    ;;
esac
EOS
chmod +x "$tmp/stubcc" "$tmp/stubnox"
prc=0
run_parity "$tmp/stubnox" "$tmp/ret127.velo" CC="$tmp/stubcc" || :
r=1
if [ "$prc" -eq 5 ] && grep -q 'BOTH SIDES DIED' "$tmp/out"; then r=0; fi
check "a genuine launch failure on both sides is still exit 5" $r

# 4-12. the order knobs (gitea #372 slice 3): VELO_PARITY_GCHECK checks the
#    tagged-line steps on each side; VELO_PARITY_ORDER=sorted compares the
#    lines as a multiset (a stub velo that REVERSES the VM's stdout).
printf '"""G."""\n\ntask main() -> int:\n    """G."""\n    print("@a.1")\n    print("@b.1:x")\n    print("@a.2")\n    return 0\n' >"$tmp/gok.velo"
printf '"""G."""\n\ntask main() -> int:\n    """G."""\n    print("@a.2")\n    print("@a.1")\n    return 0\n' >"$tmp/gbad.velo"
cat >"$tmp/stubrev" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs | --include-flags) exec "$velo" "\$@" ;;
esac
"$velo" "\$@" | awk '{ l[NR] = \$0 } END { for (i = NR; i > 0; i--) print l[i] }'
EOS
chmod +x "$tmp/stubrev"
prc=0
run_parity "$velo" "$tmp/gbad.velo" || :
r=1
if [ "$prc" -eq 0 ]; then r=0; fi
check "a decreasing @key step passes the default exact compare" $r
prc=0
run_parity "$velo" "$tmp/gbad.velo" VELO_PARITY_GCHECK=1 || :
r=1
if [ "$prc" -eq 5 ] && grep -q 'G-order violated' "$tmp/out"; then r=0; fi
check "VELO_PARITY_GCHECK=1: a decreasing @key step on both sides is exit 5" $r
prc=0
run_parity "$velo" "$tmp/gok.velo" VELO_PARITY_ORDER=sorted || :
r=1
if [ "$prc" -eq 0 ] && grep -q 'PARITY ok sorted' "$tmp/out"; then r=0; fi
check "VELO_PARITY_ORDER=sorted: increasing steps are PARITY ok" $r
prc=0
run_parity "$tmp/stubrev" "$tmp/gok.velo" || :
r1=$prc
prc=0
run_parity "$tmp/stubrev" "$tmp/gok.velo" VELO_PARITY_ORDER=sorted || :
r=1
if [ "$r1" -eq 5 ] && [ "$prc" -eq 5 ] && grep -q 'G-order violated' "$tmp/out"; then r=0; fi
check "a reversed VM stdout: exact is exit 5, sorted agrees but the VM's G order fails" $r
printf '"""G."""\n\ntask main() -> int:\n    """G."""\n    print("@a.1")\n    print("@b.1")\n    print("plain")\n    return 0\n' >"$tmp/gmix.velo"
prc=0
run_parity "$tmp/stubrev" "$tmp/gmix.velo" VELO_PARITY_ORDER=sorted || :
r=1
if [ "$prc" -eq 0 ] && grep -q 'PARITY ok sorted' "$tmp/out"; then r=0; fi
check "a reversed VM stdout that keeps every G order is PARITY ok sorted" $r
# The sorted path's other arms: a VM run that DROPS its last line (the
# multiset), exits with another status (the rc), or prints another first
# fault line (stderr) must each be exit 5.
cat >"$tmp/stubdrop" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs | --include-flags) exec "$velo" "\$@" ;;
esac
"$velo" "\$@" | sed '\$d'
EOS
cat >"$tmp/stubrc" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs | --include-flags) exec "$velo" "\$@" ;;
esac
"$velo" "\$@"
exit 7
EOS
cat >"$tmp/stubfault" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs | --include-flags) exec "$velo" "\$@" ;;
esac
echo "velo: x.velo:1:1: runtime error: planted" >&2
exec "$velo" "\$@"
EOS
chmod +x "$tmp/stubdrop" "$tmp/stubrc" "$tmp/stubfault"
for st in drop rc fault; do
    prc=0
    run_parity "$tmp/stub$st" "$tmp/gmix.velo" VELO_PARITY_ORDER=sorted || :
    r=1
    if [ "$prc" -eq 5 ] && grep -q 'DIVERGE' "$tmp/out"; then r=0; fi
    check "VELO_PARITY_ORDER=sorted: a VM stub that differs by $st is exit 5" $r
done
prc=0
run_parity "$velo" "$tmp/gok.velo" VELO_PARITY_ORDER=bogus || :
r=1
if [ "$prc" -eq 2 ]; then r=0; fi
check "an unknown VELO_PARITY_ORDER is a usage error (exit 2)" $r

# VELO_PARITY_GEN_TRACE (gitea #568 S0): the generator trace reaches BOTH
# sides, a side without it diverges, and the VM reaper's task-end free is not
# compared.
printf '"""T."""\n\ntask g(n: int) -> yields int:\n    """G."""\n    for i in range(n):\n        print("p", i)\n        yield i\n\ntask main() -> int:\n    """M."""\n    for v in g(2):\n        print("c", v)\n    return 0\n' >"$tmp/gtrace.velo"
prc=0
run_parity "$velo" "$tmp/gtrace.velo" VELO_PARITY_GEN_TRACE=1 || :
r=1
if [ "$prc" -eq 0 ] && grep -q 'PARITY ok' "$tmp/out" &&
    grep -q '@g1.1:mint g mode=lazy parent=0' "$tmp/out"; then r=0; fi
check "VELO_PARITY_GEN_TRACE=1: a lazy pull's trace agrees on both sides" $r
cat >"$tmp/stubnotrace" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs | --include-flags) exec "$velo" "\$@" ;;
esac
for a in "\$@"; do
    shift
    [ "\$a" = --trace-gen ] || set -- "\$@" "\$a"
done
exec "$velo" "\$@"
EOS
cat >"$tmp/stubtaskend" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs | --include-flags) exec "$velo" "\$@" ;;
esac
"$velo" "\$@"
rc=\$?
echo '@g9.1:free g why=task-end'
exit \$rc
EOS
chmod +x "$tmp/stubnotrace" "$tmp/stubtaskend"
prc=0
run_parity "$tmp/stubnotrace" "$tmp/gtrace.velo" VELO_PARITY_GEN_TRACE=1 || :
r=1
if [ "$prc" -eq 5 ] && grep -q 'DIVERGE' "$tmp/out"; then r=0; fi
check "VELO_PARITY_GEN_TRACE=1: a VM run without the trace is exit 5" $r
prc=0
run_parity "$tmp/stubtaskend" "$tmp/gtrace.velo" VELO_PARITY_GEN_TRACE=1 || :
r=1
if [ "$prc" -eq 0 ] && grep -q 'PARITY ok' "$tmp/out"; then r=0; fi
check "VELO_PARITY_GEN_TRACE=1: a task-end free is a leak report, not compared" $r
prc=0
run_parity "$velo" "$tmp/gtrace.velo" VELO_PARITY_GEN_TRACE=yes || :
r=1
if [ "$prc" -eq 2 ]; then r=0; fi
check "an unknown VELO_PARITY_GEN_TRACE is a usage error (exit 2)" $r

# VELO_PARITY_GEN_CHECK (gitea #568 S7): the trace INVARIANTS on each side.
# A marked lazy site whose consumer prints its prefix between the yields
# passes; the same program whose marker names a prefix the body never
# prints breaks invariant (iii) on BOTH sides -- exit 5 although the two
# streams agree (the both-eager class parity alone cannot see).
printf '"""T."""\n\ntask g(n: int) -> yields int:\n    """G."""\n    for i in range(n):\n        yield i\n\ntask main() -> int:\n    """M."""\n    print("lazy-site g c")\n    for v in g(3):\n        print("c:" + str(v))\n    return 0\n' >"$tmp/ginv_ok.velo"
sed 's/lazy-site g c"/lazy-site g z"/' "$tmp/ginv_ok.velo" >"$tmp/ginv_bad.velo"
prc=0
run_parity "$velo" "$tmp/ginv_ok.velo" VELO_PARITY_GEN_CHECK=1 || :
r=1
if [ "$prc" -eq 0 ] && grep -q 'PARITY ok' "$tmp/out" &&
    grep -q '@g1.1:mint g mode=lazy parent=0' "$tmp/out"; then r=0; fi
check "VELO_PARITY_GEN_CHECK=1: a marked lazy site that is lazy passes" $r
prc=0
run_parity "$velo" "$tmp/ginv_bad.velo" VELO_PARITY_GEN_CHECK=1 || :
r=1
if [ "$prc" -eq 5 ] && grep -q 'gen-trace invariant violated' "$tmp/out"; then r=0; fi
check "VELO_PARITY_GEN_CHECK=1: an invariant both sides break is exit 5" $r
# (iv): a lazy pull marked `eager-site` -- the mint's mode disagrees.
sed 's/lazy-site g c"/eager-site g c"/' "$tmp/ginv_ok.velo" >"$tmp/ginv_eager.velo"
prc=0
run_parity "$velo" "$tmp/ginv_eager.velo" VELO_PARITY_GEN_CHECK=1 || :
r=1
if [ "$prc" -eq 5 ] && grep -q 'eager-site g minted mode=lazy' "$tmp/out"; then r=0; fi
check "VELO_PARITY_GEN_CHECK=1: an eager-site marker over a lazy mint is exit 5" $r
# (ii): a reaper free (why=task-end) in a run that did not fault is a leak,
# although the plain trace compare drops it (the stub above).
prc=0
run_parity "$tmp/stubtaskend" "$tmp/gtrace.velo" VELO_PARITY_GEN_CHECK=1 || :
r=1
if [ "$prc" -eq 5 ] && grep -q '(ii) @g9' "$tmp/out"; then r=0; fi
check "VELO_PARITY_GEN_CHECK=1: a task-end free in a clean run is a leak (exit 5)" $r
prc=0
run_parity "$velo" "$tmp/ginv_ok.velo" VELO_PARITY_GEN_CHECK=2 || :
r=1
if [ "$prc" -eq 2 ]; then r=0; fi
check "an unknown VELO_PARITY_GEN_CHECK is a usage error (exit 2)" $r

# The stdout bound: a side printing past VELO_PARITY_OUT_MB is never read
# back into the shell (a runaway once OOM'd the box through `$(...)`); it is
# an OUTPUT RUNAWAY, exit 5. ~2.4 MB here, bounded, against a 1 MB bound.
cat >"$tmp/loud.velo" <<'EOP'
"""Prints about 2.4 MB, then returns."""

task main() -> int:
    """Print 40000 lines of 60 characters."""
    for i in range(40000):
        print("xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx")
    return 0
EOP
prc=0
run_parity "$velo" "$tmp/loud.velo" VELO_PARITY_OUT_MB=1 || :
r=1
if [ "$prc" -eq 5 ] && grep -q 'OUTPUT RUNAWAY' "$tmp/out"; then r=0; fi
check "stdout past VELO_PARITY_OUT_MB is an OUTPUT RUNAWAY, exit 5" $r
prc=0
run_parity "$velo" "$tmp/loud.velo" VELO_PARITY_OUT_MB=x || :
r=1
if [ "$prc" -eq 2 ]; then r=0; fi
check "a non-integer VELO_PARITY_OUT_MB is a usage error (exit 2)" $r

# tools/parity-ubsan.sh's FILE bound (gitea #656): the same printer against
# VELO_PARITY_OUT_MB=1 stops at the bound on both sides and is an OUTPUT
# RUNAWAY, exit 5 -- before the cap it read "UBSan clean", exit 0. Needs the
# instrumented tree, so it runs only where build-ubsan/ exists.
# A stale or unstamped instrumented build is refused by its readers (gitea
# #1676), so these checks run only against a fresh one and skip, naming why.
ubsan_fresh=0
VELO_UBSAN_BUILD=${VELO_UBSAN_BUILD:-$root/build-ubsan} \
    sh "$root/tools/build_stamp.sh" check ubsan >/dev/null 2>&1 && ubsan_fresh=1
if [ -x "${VELO_UBSAN_BUILD:-$root/build-ubsan}/src/velo" ] &&
    [ "$ubsan_fresh" -eq 1 ]; then
    prc=0
    VELO_BIN=$velo VELO_PARITY_OUT_MB=1 sh "$root/tools/parity-ubsan.sh" \
        "$tmp/loud.velo" >"$tmp/out" 2>&1 || prc=$?
    r=1
    if [ "$prc" -eq 5 ] && grep -q 'native OUTPUT RUNAWAY' "$tmp/out"; then
        r=0
    fi
    check "parity-ubsan: output past VELO_PARITY_OUT_MB is a RUNAWAY, exit 5" $r
else
    echo "skip - parity-ubsan file bound (no fresh build-ubsan/: tools/ubsan_rebuild.sh)"
fi

# tools/parity-asan.sh DIFFS the outputs, not just the sanitizer (gitea
# #1227): a clean program is "ASan clean, PARITY ok"; a stub velo whose RUN
# prints one extra line (a silent native/VM divergence no sanitizer sees) is
# exit 5. Needs the instrumented tree, so it runs only where build-asan/ exists.
asan_dir=${VELO_ASAN_BUILD:-$root/build-asan}
asan_fresh=0
VELO_ASAN_BUILD=$asan_dir sh "$root/tools/build_stamp.sh" check asan \
    >/dev/null 2>&1 && asan_fresh=1
if [ "$asan_fresh" -eq 1 ] && [ -n "$(find "$asan_dir/src" -maxdepth 4 -name 'libvelo_core.a' 2>/dev/null | head -1)" ]; then
    prc=0
    VELO_BIN=$velo VELO_ASAN_BUILD=$asan_dir sh "$root/tools/parity-asan.sh" \
        "$tmp/ret141.velo" >"$tmp/out" 2>&1 || prc=$?
    r=1
    if [ "$prc" -eq 0 ] && grep -q 'ASan clean, PARITY ok' "$tmp/out"; then r=0; fi
    check "parity-asan: a program that agrees with the VM is clean, exit 0" $r
    if velo_memcap_have_lsan; then
        r=1
        if ! grep -q 'leaks unchecked' "$tmp/out"; then r=0; fi
        check "parity-asan: with LeakSanitizer, no leaks-unchecked line" $r
    fi
    # Without LeakSanitizer (macOS; VELO_MEMCAP_UNAME stands in for uname) the
    # run is detect_leaks=0 and says so exactly once, over two programs, and
    # its summary line names it.
    prc=0
    env VELO_MEMCAP_UNAME=Darwin VELO_BIN="$velo" VELO_ASAN_BUILD="$asan_dir" \
        sh "$root/tools/parity-asan.sh" "$tmp/ret141.velo" "$tmp/ret139.velo" \
        >"$tmp/out" 2>&1 || prc=$?
    r=1
    if [ "$prc" -eq 0 ] && [ "$(grep -c -x 'parity-asan: ASan clean (no LeakSanitizer on macOS: leaks unchecked)' "$tmp/out")" -eq 1 ] &&
        grep -q -x 'parity-asan: 2/2 clean (leaks unchecked)' "$tmp/out"; then
        r=0
    fi
    check "parity-asan: without LeakSanitizer a clean run says leaks unchecked, once" $r
    # Three stubs, one per arm of the comparison: extra stdout, another exit
    # status, another runtime-error line on stderr.
    for kind in stdout rc fault; do
        case $kind in
        stdout) extra='echo planted' ;;
        rc) extra='exit 3' ;;
        fault) extra='echo "velo: x.velo:1: runtime error: planted" >&2' ;;
        esac
        cat >"$tmp/plantvelo" <<EOS
#!/bin/sh
case "\$1" in
--emit-c | --link-libs | --include-flags) exec "$velo" "\$@" ;;
esac
"$velo" "\$@"
rc=\$?
$extra
exit \$rc
EOS
        chmod +x "$tmp/plantvelo"
        prc=0
        VELO_BIN=$tmp/plantvelo VELO_ASAN_VM_BIN=$tmp/plantvelo VELO_ASAN_BUILD=$asan_dir sh "$root/tools/parity-asan.sh" \
            "$tmp/ret141.velo" >"$tmp/out" 2>&1 || prc=$?
        r=1
        if [ "$prc" -eq 5 ] && grep -q 'DIVERGE' "$tmp/out"; then r=0; fi
        check "parity-asan: a planted $kind divergence is exit 5" $r
    done
    prc=0
    VELO_PARITY_ASAN_DIFF=0 VELO_BIN=$tmp/plantvelo VELO_ASAN_VM_BIN=$tmp/plantvelo VELO_ASAN_BUILD=$asan_dir \
        sh "$root/tools/parity-asan.sh" "$tmp/ret141.velo" >"$tmp/out" 2>&1 || prc=$?
    r=1
    if [ "$prc" -eq 0 ]; then r=0; fi
    check "parity-asan: VELO_PARITY_ASAN_DIFF=0 skips the comparison" $r
else
    echo "skip - parity-asan output diff (no fresh build-asan/: tools/asan_rebuild.sh)"
fi

# tools/runtime_archives.sh (gitea #1226): the canonical <build>/src archive
# wins over a decoy in a nested sub-build, a nested build tree is never
# searched, and two un-nested candidates are refused.
ra=$tmp/ra
mkdir -p "$ra/src" "$ra/nested/src"
for n in lang_rt lib core; do
    : >"$ra/src/libvelo_$n.a"
    : >"$ra/nested/src/libvelo_$n.a"
done
: >"$ra/nested/CMakeCache.txt"
got=$(sh "$root/tools/runtime_archives.sh" "$ra")
r=1
case $got in
"$ra/src/libvelo_lang_rt.a $ra/src/libvelo_lib.a $ra/src/libvelo_core.a ") r=0 ;;
esac
check "runtime_archives: the canonical archive beats a decoy in a nested build" $r
rm -f "$ra/src/libvelo_core.a"
got=$(sh "$root/tools/runtime_archives.sh" "$ra" 2>/dev/null)
r=1
[ -z "$got" ] && r=0
check "runtime_archives: a nested build's archive is never a fallback" $r
mkdir -p "$ra/a" "$ra/b"
: >"$ra/a/libvelo_core.a"
: >"$ra/b/libvelo_core.a"
got=$(sh "$root/tools/runtime_archives.sh" "$ra" 2>"$tmp/ra.err")
r=1
if [ -z "$got" ] && grep -q ambiguous "$tmp/ra.err"; then r=0; fi
check "runtime_archives: two un-nested candidates are refused as ambiguous" $r
rm -rf "$ra/a" "$ra/b"
rm -f "$ra"/src/libvelo_*.a
mkdir -p "$ra/sp x/deep"
: >"$ra/sp x/deep/libvelo_core.a"
: >"$ra/sp x/deep/libvelo_lib.a"
: >"$ra/sp x/deep/libvelo_lang_rt.a"
got=$(sh "$root/tools/runtime_archives.sh" "$ra" 2>/dev/null)
r=1
case $got in
*"$ra/sp x/deep/libvelo_core.a "*) r=0 ;;
esac
check "runtime_archives: one archive under a path with a space is found, not split" $r
rm -rf "$ra/sp x"
# Two canonical archives and the third only elsewhere: a mixed set is refused.
mkdir -p "$ra/x"
: >"$ra/x/libvelo_core.a"
: >"$ra/src/libvelo_lang_rt.a"
: >"$ra/src/libvelo_lib.a"
got=$(sh "$root/tools/runtime_archives.sh" "$ra" 2>/dev/null)
r=1
[ -z "$got" ] && r=0
check "runtime_archives: a mixed canonical/fallback set is refused" $r
rm -rf "$ra/x"
: >"$ra/src/libvelo_core.a"
got=$(sh "$root/tools/runtime_archives.sh" "$ra//" 2>/dev/null)
r=1
case $got in
"$ra/src/libvelo_lang_rt.a "*) r=0 ;;
esac
check "runtime_archives: a doubled trailing slash is stripped" $r
rm -rf "$ra"

# An `@extern` header this box does not have (gitea #665): a SKIP, exit 0,
# naming the header -- not exit 4, which says the EMITTER is wrong. The
# negative: a compiler that cannot find the emitted C's OWN headers stays an
# exit 4 even so, since no `header=` in the program names them (a toolchain
# break must never read as a corpus of skips).
cat >"$tmp/absenthdr.velo" <<'EOP'
"""Binds a header that exists nowhere."""

@extern[header="velo_selftest_absent_665.h", name="two", lib="x"]
task two(n: i32) -> i32

task main() -> int:
    """Calls it."""
    return int(two(5))
EOP
prc=0
run_parity "$velo" "$tmp/absenthdr.velo" || :
r=1
if [ "$prc" -eq 0 ] &&
    grep -q 'SKIP (no "velo_selftest_absent_665.h" header' "$tmp/out"; then
    r=0
fi
check "an absent @extern header is a SKIP, exit 0 (gitea #665)" $r
cat >"$tmp/brokencc" <<'EOS'
#!/bin/sh
echo "fatal error: stdbool.h: No such file or directory" >&2
exit 1
EOS
chmod +x "$tmp/brokencc"
prc=0
run_parity "$velo" "$tmp/ret141.velo" "CC=$tmp/brokencc" || :
r=1
if [ "$prc" -eq 4 ] && grep -q 'DID NOT COMPILE' "$tmp/out"; then r=0; fi
check "a compiler missing the emitted C's own headers is still exit 4" $r
cat >"$tmp/libchdr.velo" <<'EOP'
"""Binds a libc header every toolchain has."""

@extern[header="<math.h>", name="sqrt", lib="c"]
task csqrt(x: float) -> float

task main() -> int:
    """Calls it."""
    return int(csqrt(16.0))
EOP
prc=0
run_parity "$velo" "$tmp/libchdr.velo" "CC=$tmp/brokencc" || :
r=1
if [ "$prc" -eq 4 ] && grep -q 'DID NOT COMPILE' "$tmp/out"; then r=0; fi
check "a broken compiler on a libc @extern header is exit 4, never a SKIP" $r

# gitea #591: more than 15 warning lines BEFORE the error must not push the
# `error:` line out of the output. A stub compiler prints 20 warnings then an
# error; the head -15 excerpt shows only warnings, and the every-error list
# after the marker still names the error.
cat >"$tmp/warnyccc" <<'EOS'
#!/bin/sh
i=0
while [ "$i" -lt 20 ]; do
    echo "prog.c:$i:1: warning: stub warning $i [-Wunused-function]" >&2
    i=$((i + 1))
done
echo "prog.c:99:1: error: stub error 591" >&2
exit 1
EOS
chmod +x "$tmp/warnyccc"
prc=0
run_parity "$velo" "$tmp/ret141.velo" "CC=$tmp/warnyccc" || :
r=1
if [ "$prc" -eq 4 ] && grep -q '^parity: every compile error:' "$tmp/out" &&
    [ "$(grep -c 'error: stub error 591' "$tmp/out")" -eq 1 ] &&
    [ "$(grep -c 'stub warning' "$tmp/out")" -eq 15 ]; then
    r=0
fi
check "an error line past 15 warning lines is still printed (gitea #591)" $r

# gitea #1600: VELO_PARITY_RUN_SECS. A `timeout` stub on PATH logs its first
# argument (the clock) and runs the real one.
real_timeout=$(command -v timeout || :)
mkdir "$tmp/tbin"
cat >"$tmp/tbin/timeout" <<EOS
#!/bin/sh
echo "\$1" >>"$tmp/timeout.log"
exec "$real_timeout" "\$@"
EOS
chmod +x "$tmp/tbin/timeout"
: >"$tmp/timeout.log"
prc=0
if [ -n "$real_timeout" ]; then
    # VELO_LOAD1=0 and a fast VELO_SPEED_MS pin the load scale to 1.
    run_parity "$velo" "$tmp/ret141.velo" "PATH=$tmp/tbin:$PATH" \
        VELO_LOAD1=0 VELO_SPEED_MS=1 || :
    if [ ! -s "$tmp/timeout.log" ]; then
        echo "skip - the default clock row (no timeout call seen)"
    else
        r=1
        if [ "$prc" -eq 0 ] && grep -qx 60 "$tmp/timeout.log"; then r=0; fi
        check "the per-side clock defaults to 60 s" $r
        # A host loaded to its core count doubles the hang guard.
        : >"$tmp/timeout.log"
        run_parity "$velo" "$tmp/ret141.velo" "PATH=$tmp/tbin:$PATH" \
            VELO_LOAD1="$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN)" \
            VELO_SPEED_MS=1 || :
        r=1
        if [ "$prc" -eq 0 ] && grep -qx 120 "$tmp/timeout.log"; then r=0; fi
        check "the per-side clock scales with load (60 s at load nproc is 120 s)" $r
    fi
else
    echo "skip - the default clock row (no timeout(1))"
fi

# an override that times out: the program sleeps 4 s against a 1 s clock.
cat >"$tmp/nap.velo" <<'EOP'
"""Sleeps four seconds."""
import time
task main() -> int:
    """Sleep, then return."""
    time.sleep(4s)
    return 0
EOP
prc=0
run_parity "$velo" "$tmp/nap.velo" VELO_PARITY_RUN_SECS=1 VELO_LOAD1=0 \
    VELO_SPEED_MS=1 || :
r=1
if [ "$prc" -eq 5 ] && grep -q 'TIMED OUT' "$tmp/out"; then r=0; fi
check "VELO_PARITY_RUN_SECS=1 against a 4 s program is TIMED OUT, exit 5" $r

# an all-zero or non-numeric value is refused: 00 would mean no clock.
for bad in 0 00 abc; do
    prc=0
    run_parity "$velo" "$tmp/ret141.velo" "VELO_PARITY_RUN_SECS=$bad" || :
    r=1
    if [ "$prc" -eq 2 ] && grep -q 'VELO_PARITY_RUN_SECS must be' "$tmp/out"; then r=0; fi
    check "VELO_PARITY_RUN_SECS=$bad is refused, exit 2" $r
done

[ "$fails" -eq 0 ] || {
    cat "$tmp/out"
    exit 1
}
echo "parity_selftest: all ok"
