#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test for tools/bench_report.py (gitea #1481), ctest case
# `bench_report_py_tooling`: over a fake build of three stub benches it writes
# report.md in tools/bench_report.sh's shape. The preamble's fields are
# report_preamble.sh's rows, in order, then Bench CPUs; a bench's raw output is
# fenced verbatim, its SPDX lines dropped; a failing bench is named and makes
# the exit 1; a bench that takes arguments is named, not run; an empty stderr
# leaves no file; under the cage a signal death is worded from the scope's
# own oom_kill count (a self-sent kill is not the cage, a memory hog is). Skips
# (77) with no `systemd-run --user --scope`, which the tool needs to cage a
# bench off Windows.
set -u
self=$(cd "$(dirname "$0")" && pwd)
tool=${VELO_BENCH_REPORT_PY:-$self/bench_report.py}
sandbox=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_benchpy_XXXXXX")
trap 'rm -rf "$sandbox"' EXIT
# The tool's run logs go to $VELO_SCRATCH/bench_report: keep them here.
VELO_SCRATCH=$sandbox/logs
export VELO_SCRATCH
fails=0
check() {
    if [ "$2" = "$3" ]; then echo "ok   $1"; else echo "FAIL $1: got '$2' want '$3'" >&2; fails=$((fails + 1)); fi
}
b=$sandbox/build
mkdir -p "$b/src" "$b/bench"
printf 'CMAKE_BUILD_TYPE:STRING=Release\nVELO_EXTERN:BOOL=ON\n' >"$b/CMakeCache.txt"
printf '#!/bin/sh\necho "velo version 9.9.9"\n' >"$b/src/velo"
cat >"$b/bench/bench_alpha" <<'EOF'
#!/bin/sh
echo '<!-- SPDX-License-Identifier: GPL-2.0-only -->'
echo 'alpha row    12 ns'
EOF
printf '#!/bin/sh\necho "beta half"\necho "beta broke" >&2\nexit 3\n' >"$b/bench/bench_beta"
printf '#!/bin/sh\necho usage >&2\nexit 2\n' >"$b/bench/bench_ptrie_append_on"
printf '#!/bin/sh\necho "gamma half"\nkill -9 $$\n' >"$b/bench/bench_gamma"
printf 'not a program\n' >"$b/bench/bench_alpha.o"
chmod +x "$b/src/velo" "$b/bench/bench_alpha" "$b/bench/bench_beta" "$b/bench/bench_gamma" "$b/bench/bench_ptrie_append_on"

st=0
python3 -I "$tool" --build-dir "$b" --out "$sandbox/out" >"$sandbox/stdout" 2>"$sandbox/stderr" || st=$?
if [ "$st" = 2 ] && grep -q 'systemd-run' "$sandbox/stderr"; then
    echo "bench_report_py_selftest: SKIP: no systemd user scope to cage the benches"
    exit 77
fi
r=$sandbox/out/report.md
check "a failing bench: exit 1" "$st" 1
check "title" "$(sed -n 3p "$r")" "# Velo 9.9.9 benchmark report"
# The preamble's fields, against report_preamble.sh's own rows.
want=$(sed -n '/^report_preamble_rows()/,/^}/p' "$self/report_preamble.sh" |
    sed -n 's/^ *echo "| \([^|]*\) |.*/\1/p'; echo "Bench CPUs")
got=$(sed -n '/^|---|---|$/,/^$/p' "$r" | sed -n 's/^| \([^|]*\) |.*/\1/p')
check "preamble fields match report_preamble.sh" "$got" "$want"
check "build type from the cache" "$(grep -c '^| Build type | Release |$' "$r")" 1
check "alpha fenced verbatim" "$(grep -c '^alpha row    12 ns$' "$r")" 1
check "alpha's SPDX line dropped" "$(grep -c 'GPL-2.0-only' "$r")" 0
check "alpha section" "$(grep -c '^## bench_alpha$' "$r")" 1
check "beta named failed" "$(grep -c '^## bench_beta -- exited 3 ' "$r")" 1
check "beta's stderr kept" "$(cat "$sandbox/out/raw/bench_beta.txt.stderr")" "beta broke"
check "alpha's empty stderr dropped" "$([ -e "$sandbox/out/raw/bench_alpha.txt.stderr" ] && echo kept || echo none)" none
check "a signal is KILLED" "$(grep -c '^## bench_gamma -- KILLED (signal 9' "$r")" 1
check "a self-sent signal is not the cage" "$(grep -c '^## bench_gamma -- KILLED (signal 9[^:]*: not the memory cage (oom_kill 0)' "$r")" 1
check "append bench named, not run" "$(grep -c '^## bench_ptrie_append_on -- not run' "$r")" 1
check "append bench has no raw file" "$([ -e "$sandbox/out/raw/bench_ptrie_append_on.txt" ] && echo ran || echo none)" none
check "the .o is no bench" "$(grep -c 'bench_alpha.o' "$r")" 0
check "reproduce block" "$(grep -c '^python tools/bench_report.py --build-dir ' "$r")" 1

# A bench the memory cage kills is named from the scope's own oom_kill count.
printf '#!/bin/sh\npython3 -c "x = bytearray(600 << 20); import time; time.sleep(30)"\n' >"$b/bench/bench_hog"
chmod +x "$b/bench/bench_hog"
VELO_BENCH_REPORT_MEM_KB=262144 python3 -I "$tool" --build-dir "$b" --out "$sandbox/hog" >/dev/null 2>&1
check "the memory cage's kill is named from oom_kill" "$(grep -c '^## bench_hog -- KILLED (signal 9: the memory cage killed it (oom_kill [1-9]' "$sandbox/hog/report.md")" 1
rm -f "$b/bench/bench_hog"
printf '#!/bin/sh\nexit 200\n' >"$b/bench/bench_big"
chmod +x "$b/bench/bench_big"
python3 -I "$tool" --build-dir "$b" --out "$sandbox/big" >/dev/null 2>&1
check "an exit past 128 is no signal 72" "$(grep -c '^## bench_big -- exited 200 (not the memory cage (oom_kill 0)' "$sandbox/big/report.md")" 1
rm -f "$b/bench/bench_big"

rm -f "$b/bench/bench_beta" "$b/bench/bench_gamma"
st=0
python3 -I "$tool" --build-dir "$b" --out "$sandbox/trial" --trial >/dev/null 2>&1 || st=$?
check "all green: exit 0" "$st" 0
check "trial title" "$(sed -n 3p "$sandbox/trial/report.md" | cut -c1-24)" "# TRIAL RUN (box not idl"

st=0
python3 -I "$tool" --build-dir "$sandbox/nothing" --out "$sandbox/none" >/dev/null 2>&1 || st=$?
check "no build: exit 2" "$st" 2

# Windows caches: GetLogicalProcessorInformation's entries decoded to lscpu's
# spelling (L1d is the data half only; Win32_Processor has no L1 field).
caches=$(python3 -I - "$tool" <<'PY'
import importlib.util
import struct
import sys
spec = importlib.util.spec_from_file_location("br", sys.argv[1])
br = importlib.util.module_from_spec(spec)
spec.loader.exec_module(br)
def e(level, kind, size, rel=2):
    return struct.pack("<QI4xBBHII4x", 1, rel, level, 8, 64, size, kind)
buf = (e(1, 2, 48 << 10) * 8 + e(1, 1, 32 << 10) * 8 + e(2, 0, 512 << 10) * 8
       + e(3, 0, 16 << 20) + e(0, 0, 0, rel=0))
c = br.windows_caches_decode(buf)
print(f"{c['L1d']} / {c['L2']} / {c['L3']}")
PY
)
check "Windows caches decoded" "$caches" "384 KiB (8 instances) / 4096 KiB (8 instances) / 16384 KiB (1 instance)"

# A DIRTY row names its paths, and the run's log lands outside the tree.
if command -v git >/dev/null; then
    repo=$sandbox/repo
    mkdir -p "$repo/tools"
    cp "$tool" "$repo/tools/bench_report.py"
    echo one >"$repo/a.txt"
    git -C "$repo" init -q
    git -C "$repo" -c user.name=t -c user.email=t@t add -A
    git -C "$repo" -c user.name=t -c user.email=t@t commit -qm init
    echo two >"$repo/a.txt"
    echo stray >"$repo/stray.log"
    mkdir -p "$sandbox/scratch"
    VELO_SCRATCH=$sandbox/scratch python3 -I "$repo/tools/bench_report.py" \
        --build-dir "$b" --out "$repo/out" >/dev/null 2>"$sandbox/dirty.err"
    check "the DIRTY row names a modified file in full, then the stray" "$(grep -c '^| Git hash | .* (DIRTY (uncommitted changes present: a.txt, stray.log)) |$' "$repo/out/report.md")" 1
    check "a DIRTY tree is warned about" "$(grep -c 'needs a clean tree' "$sandbox/dirty.err")" 1
    check "the log is outside the tree" "$(cat "$sandbox"/scratch/bench_report/*.log | grep -c '^bench_report: ran bench_alpha')" 1
    check "the run wrote nothing else into the tree" "$(git -C "$repo" status --porcelain | grep -v -c -e ' a.txt$' -e ' stray.log$' -e ' out/$')" 0
    : >"$repo/b.log"
    : >"$repo/c.log"
    VELO_SCRATCH=$sandbox/scratch python3 -I "$repo/tools/bench_report.py" \
        --build-dir "$b" --out "$repo/out" >/dev/null 2>&1
    check "past three paths: and N more" "$(grep -c '^| Git hash | .* (DIRTY (uncommitted changes present: a.txt, b.log, c.log and 1 more)) |$' "$repo/out/report.md")" 1
fi

if [ "$fails" -ne 0 ]; then
    echo "bench_report_py_selftest: $fails FAILED" >&2
    exit 1
fi
echo "bench_report_py_selftest: all rows pass"
