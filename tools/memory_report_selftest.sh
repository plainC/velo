#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Smoke test for tools/memory_report.sh and the VELO_MEMSTATS hook (gitea
# #388), on the *_tooling self-test pattern. Gates EXIT STATUS and SHAPE only,
# never a measured value: a peak-RSS figure is whatever the box says, and the
# report is a reporting tool (docs/reports/README.md).
#
#   memory_report_selftest.sh <build-dir> [<asan-build-dir>]
#
# Runs the REAL script over two tiny programs in a throwaway output
# directory (never docs/reports/), and a third that must be SKIPPED with a
# reason, then checks:
#   1. the script exits 0 and writes a .md and a .tsv
#   2. both runnable programs have a numeric VM and native peak in the TSV
#   3. the stdin-reading program is a skip row with a reason and was not run
#   4. the preamble rows are all present and non-blank
#   5. the hook: VELO_MEMSTATS=1 makes a VM run AND a native run print the
#      `velo-memstats:` arena line (ONE report function behind both), and with
#      it unset NEITHER prints anything (the off arm: no stray output)
#   6. a planted retention is REPORTED: a program holding 20000 live strings
#      shows string count_peak >= 20000 in the stats line (checked as a
#      a reported value, never gated against a number of KB)
#   7. fixtures + heuristic: a stdin program WITH a registered fixture
#      (read_input) is measured on both arms, not skipped; a program that
#      merely `import http`s and mentions "connect" in a comment is measured;
#      one that CALLS listen() is skipped as opening sockets
#   8. LIVE AT EXIT, with teeth: an ASan-built C fixture that plants a never-
#      freed allocation reads > 0 through the same cage + parser the report
#      uses, and a clean twin reads exactly 0; through the REAL script a fake
#      ASan dir whose `velo` is the leaker puts that > 0 in the VM column of
#      the TSV and the report; against the real ASan build (build-asan) the
#      tiny programs read 0 / 0; against a missing one the column is n/a. The
#      parts that need an ASan-capable compiler / the ASan build announce a
#      SKIP line (and still pass) rather than pass vacuously and silently.
# SKIPS (77), visibly, without a built velo + static libs, GNU time (probed
# by behaviour),
# a C compiler, or the cgroup scope cage — each a prerequisite of the script.
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=${1:-$root/build}
asan=${2:-$root/build-asan}
# Whether the ASan build matches this tree: a stale one (another clone's
# history, an edit since its build) is skipped, never a failure of the checks
# below that need a real instrumented build.
asan_fresh=0
VELO_ASAN_BUILD=$asan sh "$root/tools/build_stamp.sh" check asan \
    >/dev/null 2>&1 && asan_fresh=1
velo=$build/src/velo
script=$root/tools/memory_report.sh

skip() {
    echo "memory_report_selftest: SKIP — $1" >&2
    exit 77
}
[ -x "$velo" ] || skip "no velo binary at $velo"
command -v "${CC:-cc}" >/dev/null 2>&1 || skip "no C compiler"
[ -n "$(find "$build" -name 'libvelo_*.a' 2>/dev/null | head -1)" ] ||
    skip "no static libvelo_*.a under $build"
. "$root/tools/memcap.sh"
velo_memcap_guard_binary "$velo"
unset VELO_MEMSTATS
velo_memcap_have_gnu_time || skip "no GNU time (/usr/bin/time or gtime: -f '%M %e' -o)"
velo_memcap_have_cage || skip "no cgroup scope cage (no user session bus) or footprint cage"
. "$root/tools/scratch_root.sh"

tmp=$(mktemp -d "$VELO_SCRATCH/velo_memreport_selftest_XXXXXX")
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

mkdir -p "$tmp/progs"
cat >"$tmp/progs/tiny_a.velo" <<'EOP'
"""Tiny program A."""

task main():
    """Print a sum."""
    mut total: int = 0
    mut i: int = 0
    while i < 100:
        total = total + i
        i = i + 1
    print(total)
EOP
cat >"$tmp/progs/tiny_b.velo" <<'EOP'
"""Tiny program B."""

task main():
    """Print a string."""
    s: str = "hello"
    print(s + " world")
EOP
cat >"$tmp/progs/needs_stdin.velo" <<'EOP'
"""Reads stdin: must be skipped, never run."""

task main():
    """Read."""
    src: str = read(stdin())
    print(src)
EOP
cat >"$tmp/progs/retain.velo" <<'EOP'
"""Planted retention: 20000 strings live at once."""

task main():
    """Hold them all."""
    mut xs: List[str] = []
    mut i: int = 0
    while i < 20000:
        xs.append(f"retained-{i}")
        i = i + 1
    print(len(xs))
EOP

cp "$root/examples/read_input.velo" "$tmp/progs/read_input.velo"
cat >"$tmp/progs/http_text.velo" <<'EOP'
"""Imports http for its parsers only; a comment says connect and listen."""

import http

# This does not connect( to anything and never calls listen( either.
task main():
    """Print."""
    print(1)
EOP
cat >"$tmp/progs/opens_socket.velo" <<'EOP'
"""Calls listen: must be skipped."""

task main():
    """Listen."""
    s: Socket = listen(0) !
    print(1)
EOP

cat >"$tmp/progs/qual_serve.velo" <<'EOP'
"""Qualified server call: must be skipped."""

import http

task main():
    """Serve."""
    http.serve(0)
EOP
cat >"$tmp/progs/qual_accept.velo" <<'EOP'
"""Method accept: must be skipped."""

task main():
    """Accept."""
    c: Socket = srv.accept()
EOP
cat >"$tmp/progs/db_connect.velo" <<'EOP'
"""A dotted connect is a database open, not a socket: not skipped."""

import sqlite3

task main():
    """Open."""
    db = sqlite3.connect(":memory:")
    print(1)
EOP

# gitea #517: a main that RETURNS 141 (== 128+SIGPIPE) is `ok`, not `crashed`.
cat >"$tmp/progs/ret141.velo" <<'EOP'
"""Returns a status that looks like a signal death."""

task main() -> int:
    """Return 141."""
    return 141
EOP

# gitea #679: a main that RETURNS 137 (what a cage kill is re-spelled to) is
# ok, not killed-memory.
cat >"$tmp/progs/ret137.velo" <<'EOP'
"""Returns the status a memory cage kill is re-spelled to."""

task main() -> int:
    """Return 137."""
    return 137
EOP

out=$tmp/out
rc=0
sh "$script" --build-dir "$build" --out "$out" --trial --asan-dir "$asan" \
    "$tmp/progs/tiny_a.velo" "$tmp/progs/tiny_b.velo" \
    "$tmp/progs/needs_stdin.velo" "$tmp/progs/read_input.velo" \
    "$tmp/progs/http_text.velo" "$tmp/progs/opens_socket.velo" \
    "$tmp/progs/qual_serve.velo" "$tmp/progs/qual_accept.velo" \
    "$tmp/progs/db_connect.velo" "$tmp/progs/ret141.velo" \
    "$tmp/progs/ret137.velo" \
    >"$tmp/run.log" 2>&1 || rc=$?
check "script exits 0" "$([ "$rc" -eq 0 ] && echo 0 || echo 1)"
md=$(ls "$out"/memory-*.md 2>/dev/null | head -1)
tsv=$(ls "$out"/memory-*.tsv 2>/dev/null | head -1)
check "report .md and .tsv written" \
    "$([ -n "$md" ] && [ -n "$tsv" ] && echo 0 || echo 1)"
if [ "$rc" -ne 0 ] || [ -z "$tsv" ]; then
    cat "$tmp/run.log"
    echo "memory_report_selftest: $fails check(s) failed"
    exit 1
fi

# 2. numeric peaks on both arms for the two runnable programs.
bad=0
for p in tiny_a tiny_b; do
    awk -F'\t' -v p="$p" '$2 == p && $4 == "ok" && $10 == "ok" &&
        $6 ~ /^[0-9]+$/ && $12 ~ /^[0-9]+$/ { f = 1 } END { exit !f }' "$tsv" ||
        bad=1
done
check "VM and native peak RSS are numeric for the runnable programs" "$bad"

# 2a. (gitea #517) a RETURNED 141 is ok on both arms with its rc recorded; a
# real signal death (measured by velo_memcap_measure, the one wait-status
# reader) is told apart from it, and a plain exit 141 from a shell is not one.
bad=1
if awk -F'\t' '$2 == "ret141" && $4 == "ok" && $5 == 141 && $10 == "ok" &&
    $11 == 141 { f = 1 } END { exit !f }' "$tsv"; then
    bad=0
fi
check "main returning 141 is ok/141 on both backends, not crashed" "$bad"
velo_memcap_measure "$tmp/.rc517" 2097152 30 "exec sh -c 'kill -SEGV \$\$'" \
    >/dev/null 2>&1 || :
check "a real SIGSEGV death sets VELO_MEMCAP_SIGNAL=11" \
    "$([ "${VELO_MEMCAP_SIGNAL:-}" = 11 ] && echo 0 || echo 1)"
velo_memcap_measure "$tmp/.rc517" 2097152 30 "exec sh -c 'exit 141'" \
    >/dev/null 2>&1 || :
check "a returned 141 leaves VELO_MEMCAP_SIGNAL empty" \
    "$([ -z "${VELO_MEMCAP_SIGNAL:-}" ] && echo 0 || echo 1)"

# gitea #679: the kill verdict is the cage's own evidence, not a 137/124
# status. A program that RETURNS 137 or 124 is `exited`; a real memory kill
# (a 400 MB resident fill under a 128 MB cage) is `memory`; a real clock kill
# is `clock`. Tiny fixtures, caged by the very scope under test.
check "main returning 137 is ok/137 on both backends, not killed-memory" \
    "$(awk -F'\t' '$2 == "ret137" && $4 == "ok" && $5 == 137 && $10 == "ok" &&
        $11 == 137 { f = 1 } END { print f ? 0 : 1 }' "$tsv")"
for _r in 137 124; do
    velo_memcap_measure "$tmp/.rc679" 2097152 30 "exec sh -c 'exit $_r'" \
        >/dev/null 2>&1 || :
    check "a returned $_r is outcome=exited" \
        "$([ "$(velo_memcap_outcome "$VELO_MEMCAP_RC")" = exited ] && echo 0 || echo 1)"
done
velo_memcap_measure "$tmp/.rc679" 131072 30 \
    "exec python3 -I -c \"b = b'x' * 400000000; print(len(b))\"" \
    >/dev/null 2>&1 || :
check "a real memory-cage kill is outcome=memory" \
    "$([ "$(velo_memcap_outcome "$VELO_MEMCAP_RC")" = memory ] && echo 0 || echo 1)"
velo_memcap_measure "$tmp/.rc679" 131072 2 "exec sleep 30" \
    >/dev/null 2>&1 || :
check "a real clock-cage kill is outcome=clock" \
    "$([ "$(velo_memcap_outcome "$VELO_MEMCAP_RC")" = clock ] && echo 0 || echo 1)"

# gitea #531 (2): the `crashed` branch, with a program that REALLY dies by a
# signal. A fake build dir whose `velo` delegates everything to the real one
# except a RUN of a program (`--quiet`, no --emit-c), which dies of SIGSEGV;
# the archives are the real ones, symlinked. Tiny: nothing here allocates.
abs_build=$(cd "$build" && pwd)
mkdir -p "$tmp/fakebuild/src"
for a in "$abs_build"/src/libvelo_*.a; do
    ln -s "$a" "$tmp/fakebuild/src/$(basename "$a")"
done
cat >"$tmp/fakebuild/src/velo" <<EOS
#!/bin/sh
case " \$* " in
*" --emit-c "* | *" --link-libs "* | *" --include-flags "* | *" --version "*)
    exec "$abs_build/src/velo" "\$@" ;;
*" --quiet "*)
    ulimit -c 0
    kill -SEGV \$\$ ;;
esac
exec "$abs_build/src/velo" "\$@"
EOS
chmod +x "$tmp/fakebuild/src/velo"
rc=0
sh "$script" --build-dir "$tmp/fakebuild" --out "$tmp/out-crash" --trial \
    --no-lsan "$tmp/progs/ret141.velo" >"$tmp/run-crash.log" 2>&1 || rc=$?
tsv_c=$(ls "$tmp"/out-crash/memory-*.tsv 2>/dev/null | head -1)
bad=1
if [ -n "$tsv_c" ] && awk -F'\t' '$2 == "ret141" && $4 == "crashed" && $10 == "ok" \
    { f = 1 } END { exit !f }' "$tsv_c"; then
    bad=0
fi
check "a VM run that really dies of SIGSEGV is crashed (native ok)" "$bad"

# 2b. (gitea #390 pass 2) --baseline names the delta baseline explicitly: the
# first run's directory becomes the second run's baseline, and the report says
# so (the default walk-back only ever looks under docs/reports/).
rc=0
sh "$script" --build-dir "$build" --out "$tmp/out-b" --trial --no-lsan \
    --baseline "$out" "$tmp/progs/tiny_a.velo" >"$tmp/run-b.log" 2>&1 || rc=$?
md_b=$(ls "$tmp"/out-b/memory-*.md 2>/dev/null | head -1)
bad=1
if [ "$rc" -eq 0 ] && [ -n "$md_b" ] &&
    grep -q '^| Delta baseline | out |$' "$md_b"; then
    bad=0
fi
check "--baseline <dir> is the delta baseline named in the report" "$bad"

# 3. the stdin program is a skip row with a reason.
if awk -F'\t' '$2 == "needs_stdin" && $3 == "reads stdin" && $4 == "-" { f = 1 }
    END { exit !f }' "$tsv"; then
    check "stdin program skipped with a reason, not run" 0
else
    check "stdin program skipped with a reason, not run" 1
fi

# 3b. a registered stdin fixture is fed, not skipped; the socket heuristic
# keys on CALLS.
bad=0
for p in read_input http_text; do
    awk -F'\t' -v p="$p" '$2 == p && $3 == "-" && $4 == "ok" && $10 == "ok" &&
        $6 ~ /^[0-9]+$/ { f = 1 } END { exit !f }' "$tsv" || bad=1
done
check "stdin program with a fixture, and an http-importer, are measured" "$bad"
if awk -F'\t' '$2 == "opens_socket" && $3 == "opens sockets" && $4 == "-" { f = 1 }
    END { exit !f }' "$tsv"; then
    check "a program that calls listen() is skipped as opening sockets" 0
else
    check "a program that calls listen() is skipped as opening sockets" 1
fi

for p in qual_serve qual_accept; do
    if awk -F'\t' -v p="$p" '$2 == p && $3 == "opens sockets" && $4 == "-" { f = 1 }
        END { exit !f }' "$tsv"; then
        check "$p (qualified server call) is skipped as opening sockets" 0
    else
        check "$p (qualified server call) is skipped as opening sockets" 1
    fi
done

if awk -F'\t' '$2 == "db_connect" && $3 == "-" { f = 1 } END { exit !f }' "$tsv"; then
    check "sqlite3.connect( (dotted) is not skipped as a socket" 0
else
    check "sqlite3.connect( (dotted) is not skipped as a socket" 1
fi

# 8a. live-at-exit through the real script against the real ASan build (or its
# absence). The runnable programs are leak-free on both backends.
if [ -x "$asan/src/velo" ] && [ "$asan_fresh" -eq 1 ] &&
    velo_memcap_have_lsan; then
    if awk -F'\t' '($2 == "tiny_a" || $2 == "tiny_b" || $2 == "read_input") &&
        $16 == "0" && $17 == "0" { n++ } END { exit !(n == 3) }' "$tsv" &&
        grep -q '^| Live at exit | LSan' "$md"; then
        check "live at exit reads 0 / 0 for leak-free programs (real ASan build)" 0
    else
        check "live at exit reads 0 / 0 for leak-free programs (real ASan build)" 1
    fi
else
    echo "SKIP - no fresh ASan build at $asan (missing, stale or unstamped: tools/asan_rebuild.sh), or no LeakSanitizer here: real-build live-at-exit check not run"
    if awk -F'\t' '$2 == "tiny_a" && $16 == "n/a" && $17 == "n/a" { f = 1 }
        END { exit !f }' "$tsv" && grep -q '^| Live at exit | n/a' "$md"; then
        check "live at exit is n/a, and says so, without an ASan build" 0
    else
        check "live at exit is n/a, and says so, without an ASan build" 1
    fi
fi

# 4. preamble rows named and non-blank.
bad=0
for f in "Velo version" "Git" "Build type" "CPU" "Memory" "OS" "Compiler" \
    "libc" "Load average" "Delta baseline"; do
    grep -q "^| $f[^|]*| [^ ]" "$md" || bad=1
done
check "preamble names every field, non-blank" "$bad"

# 5. the hook, both backends, on and off. Every run of generated code goes
# through the cage (CLAUDE.md), never bare.
capped() { # capped <stderr-file> <cmd-string>; stdout discarded
    velo_memcap_run_capped "$tmp/.rc" 2097152 60 "$2" 65536 \
        >/dev/null 2>"$1" || true
}
cflags=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' \
    "$root/tools/codegen_parity.cflags" | tr '\n' ' ')
libs=$(sh "$root/tools/runtime_archives.sh" "$build")
link_libs=$(sh "$root/tools/runtime_archives.sh" --link "$build")
build_native() { # build_native <prog.velo> <out-binary>
    "$velo" --quiet --emit-c "$1" >"$tmp/n.c" 2>/dev/null || return 1
    printf '\n' >>"$tmp/n.c"
    cat "$root/tests/system/codegen_driver.c" >>"$tmp/n.c"
    # shellcheck disable=SC2086
    "${CC:-cc}" $cflags -I "$root/include" "$tmp/n.c" $link_libs -lm -lpthread -o "$2" 2>"$tmp/cc.err"
}
if build_native "$tmp/progs/tiny_b.velo" "$tmp/b" &&
    build_native "$tmp/progs/retain.velo" "$tmp/r"; then
    check "native test binaries compiled" 0
else
    cat "$tmp/cc.err"
    check "native test binaries compiled" 1
fi
for arm in vm native; do
    if [ "$arm" = vm ]; then
        cmd="'$velo' --quiet '$tmp/progs/tiny_b.velo' </dev/null"
    else
        cmd="'$tmp/b' </dev/null"
    fi
    capped "$tmp/on.err" "export VELO_MEMSTATS=1; $cmd"
    capped "$tmp/off.err" "$cmd"
    if grep -q '^velo-memstats: arena ' "$tmp/on.err"; then
        check "$arm: VELO_MEMSTATS=1 prints the arena line" 0
    else
        check "$arm: VELO_MEMSTATS=1 prints the arena line" 1
    fi
    if grep -q velo-memstats "$tmp/off.err"; then
        check "$arm: VELO_MEMSTATS unset prints no velo-memstats line" 1
    else
        check "$arm: VELO_MEMSTATS unset prints no velo-memstats line" 0
    fi
done

# 5b. the arena counters actually SAMPLE (a report line with zero samples
# would pass the check above vacuously): the native retention program holds
# megabytes in its arena, so used_peak, reserved_peak and samples are > 0.
capped "$tmp/arena.err" "export VELO_MEMSTATS=1; '$tmp/r' </dev/null"
line=$(grep '^velo-memstats: arena ' "$tmp/arena.err" || true)
ok=1
for k in reserved_peak used_peak samples; do
    v=$(printf '%s\n' "$line" | sed -n "s/.* $k=\([0-9]*\).*/\1/p")
    [ -n "$v" ] && [ "$v" -gt 0 ] || ok=0
done
if [ "$ok" -eq 1 ]; then
    check "native arena counters sample (reserved/used/samples > 0)" 0
else
    check "native arena counters sample (reserved/used/samples > 0)" 1
fi

# 6. planted retention is reported (VM string pool).
capped "$tmp/ret.err" "export VELO_MEMSTATS=1; '$velo' --quiet '$tmp/progs/retain.velo' </dev/null"
n=$(sed -n 's/^velo-memstats: pool\.string .*count_peak=\([0-9]*\) .*/\1/p' \
    "$tmp/ret.err")
if [ -n "$n" ] && [ "$n" -ge 20000 ]; then
    check "planted retention reported (string count_peak=$n >= 20000)" 0
else
    check "planted retention reported (string count_peak=${n:-none} >= 20000)" 1
fi

# 8a'. THE NATIVE column's teeth: a CC wrapper links a constructor that leaks
# 777 bytes into every program, so the real parity-asan pipeline must report it.
if [ -x "$asan/src/velo" ] && [ "$asan_fresh" -eq 1 ] &&
    velo_memcap_have_lsan; then
    cat >"$tmp/leakctor.c" <<'EOC'
#include <stdlib.h>

static void *volatile sink;

__attribute__((constructor)) static void
leak_at_startup(void)
{
    sink = malloc(777);
    sink = NULL;
}
EOC
    printf '#!/bin/sh\nexec "%s" "$@" "%s"\n' "${CC:-cc}" "$tmp/leakctor.c" >"$tmp/leakcc"
    chmod +x "$tmp/leakcc"
    CC="$tmp/leakcc" sh "$script" --build-dir "$build" --out "$tmp/out3" --trial \
        --asan-dir "$asan" "$tmp/progs/tiny_a.velo" >"$tmp/run3.log" 2>&1 || true
    tsv3=$(ls "$tmp"/out3/memory-*.tsv 2>/dev/null | head -1)
    nv=$(awk -F'\t' '$2 == "tiny_a" { print $17 }' "$tsv3" 2>/dev/null)
    if [ -n "$nv" ] && [ "$nv" -ge 777 ] 2>/dev/null; then
        check "native column reads a planted startup leak ($nv bytes)" 0
    else
        tail -5 "$tmp/run3.log"
        check "native column reads a planted startup leak (got '${nv:-none}')" 1
    fi
fi

# 8c. parser-level row for "LSan could not run" (ptrace forbidden cannot be
# forced portably): the fatal-error text must read lsan-unavailable, never 0.
printf '==1==LeakSanitizer has encountered a fatal error.\n' >"$tmp/lsan_fatal.out"
if [ "$(velo_memcap_lsan_parse "$tmp/lsan_fatal.out")" = lsan-unavailable ]; then
    check "LSan fatal-error text parses as lsan-unavailable" 0
else
    check "LSan fatal-error text parses as lsan-unavailable" 1
fi

# 8b. THE TEETH of the live-at-exit column: plant a never-freed allocation in
# an ASan-built C program and require the cage + parser to read it; a clean
# twin must read exactly 0. Without these, a parser that always printed 0
# would pass 8a.
if velo_memcap_have_lsan && echo 'int main(void){return 0;}' |
    "${CC:-cc}" -x c - -fsanitize=address -o "$tmp/asan_probe" 2>/dev/null &&
    "$tmp/asan_probe" 2>/dev/null; then
    cat >"$tmp/leak.c" <<'EOC'
#include <stdlib.h>

static void *volatile sink;

int
main(void)
{
    sink = malloc(4096); /* planted: never freed */
    sink = NULL;
    return 0;
}
EOC
    cat >"$tmp/clean.c" <<'EOC'
#include <stdlib.h>

static void *volatile sink;

int
main(void)
{
    sink = malloc(4096);
    free(sink);
    sink = NULL;
    return 0;
}
EOC
    "${CC:-cc}" -g -fsanitize=address -fno-omit-frame-pointer \
        "$tmp/leak.c" -o "$tmp/leak" &&
        "${CC:-cc}" -g -fsanitize=address -fno-omit-frame-pointer \
            "$tmp/clean.c" -o "$tmp/clean" || {
        echo "FAIL - could not build the ASan fixtures"
        fails=$((fails + 1))
    }
    rcl=0
    velo_memcap_lsan_run "$tmp/.rc" 2097152 60 "exec '$tmp/leak'" \
        "$tmp/leak.out" || rcl=$?
    leaked=$(velo_memcap_lsan_parse "$tmp/leak.out")
    if [ "$leaked" -ge 4096 ] 2>/dev/null; then
        check "planted leak reads $leaked bytes (>= 4096)" 0
    else
        cat "$tmp/leak.out"
        check "planted leak reads >= 4096 bytes (got '$leaked')" 1
    fi
    rcl=0
    velo_memcap_lsan_run "$tmp/.rc" 2097152 60 "exec '$tmp/clean'" \
        "$tmp/clean.out" || rcl=$?
    clean=$(velo_memcap_lsan_parse "$tmp/clean.out")
    if [ "$clean" = 0 ] && [ "$rcl" -eq 0 ]; then
        check "clean fixture reads exactly 0" 0
    else
        cat "$tmp/clean.out"
        check "clean fixture reads exactly 0 (got '$clean', rc $rcl)" 1
    fi
    # Through the REAL script: a fake ASan dir whose `velo` is the leaker.
    mkdir -p "$tmp/fakeasan/src"
    printf '#!/bin/sh\nexec "%s" "$@"\n' "$tmp/leak" >"$tmp/fakeasan/src/velo"
    chmod +x "$tmp/fakeasan/src/velo"
    sh "$script" --build-dir "$build" --out "$tmp/out2" --trial --no-native \
        --asan-dir "$tmp/fakeasan" "$tmp/progs/tiny_a.velo" \
        >"$tmp/run2.log" 2>&1 || true
    tsv2=$(ls "$tmp"/out2/memory-*.tsv 2>/dev/null | head -1)
    md2=$(ls "$tmp"/out2/memory-*.md 2>/dev/null | head -1)
    v=$(awk -F'\t' '$2 == "tiny_a" { print $16 }' "$tsv2" 2>/dev/null)
    if [ -n "$v" ] && [ "$v" -ge 4096 ] 2>/dev/null &&
        grep -q '^| tiny_a .*| [0-9][0-9]* / n/a |' "$md2"; then
        check "real script: planted leak reaches the VM column ($v bytes)" 0
    else
        cat "$tmp/run2.log"
        check "real script: planted leak reaches the VM column (got '${v:-none}')" 1
    fi
else
    echo "SKIP - the C compiler cannot build+run an ASan program: planted-leak teeth not run (or no LeakSanitizer here)"
fi

# A stale ASan build: a --trial run SKIPS the live-at-exit column and says why,
# a real run (no --trial) refuses (exit 1) and names the rebuild command.
if velo_memcap_have_lsan; then
    mkdir -p "$tmp/staleasan/src"
    printf '#!/bin/sh\nexit 0\n' >"$tmp/staleasan/src/velo"
    chmod +x "$tmp/staleasan/src/velo"
    : >"$tmp/staleasan/CTestTestfile.cmake"
    printf 'deadbeef\n' >"$tmp/staleasan/.velo-asan-tree"
    src=0
    sh "$script" --build-dir "$build" --out "$tmp/out_stale_trial" --trial --no-native \
        --asan-dir "$tmp/staleasan" "$tmp/progs/tiny_a.velo" \
        >"$tmp/run4.log" 2>&1 || src=$?
    md3=$(ls "$tmp"/out_stale_trial/memory-*.md 2>/dev/null | head -1)
    if [ "$src" -eq 0 ] && grep -q 'SKIPPED (trial).*STALE' "$tmp/run4.log" &&
        [ -n "$md3" ] && grep -q 'SKIPPED (trial)' "$md3"; then
        check "trial: a stale ASan build skips live-at-exit, naming why" 0
    else
        cat "$tmp/run4.log"
        check "trial: a stale ASan build skips live-at-exit (rc $src)" 1
    fi
    src=0
    sh "$script" --build-dir "$build" --out "$tmp/out_stale_real" --no-native \
        --asan-dir "$tmp/staleasan" "$tmp/progs/tiny_a.velo" \
        >"$tmp/run5.log" 2>&1 || src=$?
    if [ "$src" -eq 1 ] && grep -q 'STALE' "$tmp/run5.log" &&
        grep -q 'asan_rebuild.sh' "$tmp/run5.log"; then
        check "real run: a stale ASan build is refused (exit 1)" 0
    else
        cat "$tmp/run5.log"
        check "real run: a stale ASan build is refused (rc $src, want 1)" 1
    fi
else
    echo "SKIP - no LeakSanitizer here: the stale-ASan-build checks were not run"
fi

if [ "$fails" -ne 0 ]; then
    echo "memory_report_selftest: $fails check(s) failed"
    exit 1
fi
echo "memory_report_selftest: all checks passed"
