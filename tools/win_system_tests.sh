#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE WINDOWS-TARGET SYSTEM-SUITE GATE (gitea #244). `win_build` (compile-only)
# already builds the MinGW cross binary; this runs the SAME black-box suite
# `system_tests` runs against the native binary, against `build-win/src/
# velo.exe`, under wine — so a Windows-only system-row regression is caught
# HERE, on the Linux ladder, before the maintainer's Visual Studio ctest is
# the first thing to see it (twice in one week: #190's test_dynlib table
# assumption + checker stack overflow, then the `--check` row from #108).
#
# THE WHOLE POINT is `--target=windows`: `tests/system/run_tests.py` decides
# every POSIX-only row by TARGET, not by the HOST it happens to run on, so a
# wine run (host = Linux) applies exactly the skips a real Windows/VS ctest
# run applies. Without that flag, wine's Linux host makes the runner attempt
# every POSIX-only row against a binary that refuses it (the AF_UNIX `--shell`
# server, `--check`'s exec of a C compiler, the `--dap` stdio transport,
# velo_ipc sockets) — a pile of artifact failures that buried the one real
# regression, which is the bug #244 exists to close. See
# tests/system/systest/common.py's TARGET_WINDOWS/HOST_WINE comments for the
# full accounting, and its `--host-wine` flag for the (currently empty, but
# named) set of skips that really are wine-only artifacts rather than real
# Windows behaviour.
#
# Skips VISIBLY (77) without a built build-win/src/velo.exe or without
# wine64 on PATH — never a silent pass, the bench-rung/asan_build lesson.
# `win_build` is this gate's ctest FIXTURES_REQUIRED prerequisite, and this
# script ALSO checks for the binary directly — the asan_build posture
# ("each requirer reports its own 77 — four skips, never one fake pass").
#
# RUN FROM `drive_c`, NOT THE LINUX TREE: wine maps Z: to /, so a program
# started from a Unix cwd would resolve a hardcoded "/tmp/x" path to the
# REAL /tmp exactly as POSIX would — hiding the #54 class of bug this gate
# exists to catch. `$prefix/drive_c/t` is this script's cwd for the run.
#
# ISOLATION (gitea #247): the WINEPREFIX and the log are PER BUILD DIR, never
# a fixed shared path. Two concurrent runs (two clones' ladders, a reviewer's copy
# beside an author's, an isolated rerun beside a ladder) must not share one
# prefix or log: one run's `velo.exe` copy would overwrite the other's
# mid-run and one run's log start would truncate the other's, losing the
# failing row's NAME. The prefix is
# keyed on a hash of `$win`'s absolute path, so ONE clone reuses its own warm
# prefix across runs (wine's first-run prefix creation costs real seconds)
# while TWO clones never collide; the log additionally carries a timestamp,
# so even two runs from the SAME clone (a ladder plus a by-hand isolated
# rerun) get distinct logs. Both paths are always printed below, win or
# lose, so the ctest output always names where to look — a truncated or
# GC'd log must not be the only place a failing row's name lived. The
# BY-HAND recipe in CLAUDE.md keeps the plain `$VELO_SCRATCH/velowine`
# prefix (no hash) — it is not this script, and a human running it alone
# has nothing to collide with.
#
# VELO_WIN_SYSTEM_TESTS=0 opts out entirely (documented in CLAUDE.md,
# alongside the honest wall-clock cost this rung adds).
set -eu

if [ "${VELO_WIN_SYSTEM_TESTS:-1}" = 0 ]; then
    echo "win_system_tests: VELO_WIN_SYSTEM_TESTS=0 — skipping"
    exit 77
fi

root=$(cd "$(dirname "$0")/.." && pwd)
win=${VELO_WIN_BUILD:-"$root/build-win"}
velo_exe="$win/src/velo.exe"

if [ ! -f "$velo_exe" ]; then
    echo "win_system_tests: no $velo_exe (bootstrap+build build-win/ —" \
         "cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake" \
         "-DCMAKE_BUILD_TYPE=Debug && cmake --build build-win) —" \
         "skipping visibly"
    exit 77
fi

if ! command -v wine64 >/dev/null 2>&1; then
    echo "win_system_tests: no wine64 on PATH — skipping visibly"
    exit 77
fi

# shellcheck source=tools/scratch_root.sh
. "$root/tools/scratch_root.sh"
velo_scratch_require_space
# shellcheck source=tools/memcap.sh
. "$root/tools/memcap.sh"

# Read the build's optional-feature bits from CMake rather than sniffing —
# the `system_tests` registration in tests/system/CMakeLists.txt makes the
# same argument for the native run: the build already knows, and a sniff
# would be a second, laxer copy of the same fact.
_cache_get() {
    awk -F'=' -v k="$1" '
        index($0, k ":") == 1 { sub(/^[^=]*=/, ""); print; exit }
    ' "$win/CMakeCache.txt"
}
have_ffi=$(_cache_get VELO_HAVE_FFI); have_ffi=${have_ffi:-0}
have_sqlite3=$(_cache_get VELO_HAVE_SQLITE3); have_sqlite3=${have_sqlite3:-0}
have_tls=$(_cache_get VELO_HAVE_TLS); have_tls=${have_tls:-0}
# The -L directory --link-libs prints ahead of -lssl (empty when OpenSSL is
# on the cross compiler's own search path).
tls_libdir=$(_cache_get VELO_TLS_LIB_DIR)
# VELO_PTRIE_HEAP is an option(): the cache holds ON/OFF (unset = the default,
# ON); the runner wants 1/0.
# (CMake keeps a -D value as typed and reads off/no/false/ignore/*-notfound as
# false; an empty value cannot be told from unset, so it reads as the default.)
case "$(_cache_get VELO_PTRIE_HEAP | tr '[:upper:]' '[:lower:]')" in
off | 0 | no | false | n | ignore | notfound | *-notfound) have_ptrie_heap=0 ;;
*) have_ptrie_heap=1 ;;
esac

# Per-build-dir prefix, per-run log (see the ISOLATION comment above). The
# log/rc names embed THIS SCRIPT's own PID ($$), the same idiom
# scratch_gc.sh already uses for verify.sh's tidy log, so scratch_gc.sh can
# tell a finished log from one a still-running gate is appending to — never
# by mtime alone, which a stalled `-n 24`-vs-`0` call cannot distinguish from
# a genuinely stale file.
# shellcheck source=tools/wine_prefix.sh
. "$root/tools/wine_prefix.sh"
velo_wine_prefix "$win"
ts=$(date -u +%Y%m%dT%H%M%SZ)
log="$VELO_SCRATCH/win_system_tests-$hash-$ts.$$.log"
rcfile="$VELO_SCRATCH/win_system_tests-$hash-$ts.$$.rc"
echo "win_system_tests: prefix=$prefix"
echo "win_system_tests: log=$log"

mkdir -p "$prefix/drive_c/t"
# ATOMIC per-file, not just per-clone (gitea #247 review): the prefix is
# keyed on the build dir so two clones never share one, but two CONCURRENT
# invocations against the SAME build dir (a ladder plus an isolated by-hand
# rerun — one of the three trigger scenarios the original postmortem names)
# still land on the identical exe DESTINATION. `cp` is open+truncate+write,
# so interleaved writers can tear velo.exe mid-copy. Copy to a per-process
# temp name and `mv` (rename, same filesystem) onto the real path instead —
# a `wine64` that already opened the OLD inode keeps reading it under
# POSIX's unlink-on-open, and a reader arriving after the rename sees only
# the fully-written new file, never a partial one.
cp "$velo_exe" "$prefix/drive_c/t/velo.exe.$$.tmp"
mv "$prefix/drive_c/t/velo.exe.$$.tmp" "$prefix/drive_c/t/velo.exe"
# Copy any DLLs beside velo.exe too — today's static cross build needs none
# (see CLAUDE.md's wine recipe: KERNEL32.dll/msvcrt.dll only, both host
# DLLs wine supplies itself), but a future dynamically-linked cross build
# would need its own, and a gate that only ever copies the one file it
# knows about today would silently run a binary missing them. Same
# copy-then-rename for the same reason.
for dll in "$win/src"/*.dll; do
    [ -e "$dll" ] || continue
    dllname=$(basename "$dll")
    cp "$dll" "$prefix/drive_c/t/$dllname.$$.tmp"
    mv "$prefix/drive_c/t/$dllname.$$.tmp" "$prefix/drive_c/t/$dllname"
done

wrapper="$prefix/velo-wine-wrapper.sh"
cat >"$wrapper" <<WRAPPER_EOF
#!/bin/sh
export WINEPREFIX="$prefix"
export WINEDEBUG=-all
exec wine64 "$prefix/drive_c/t/velo.exe" "\$@"
WRAPPER_EOF
chmod +x "$wrapper"

# The cage: this run drives velo.exe (under wine) over the whole system-test
# corpus — exactly the "runs generated/known-broken code" case CLAUDE.md's
# memory bullet says to cage. Sized for the WHOLE suite (many child
# invocations), not one file; run_tests.py's OWN per-child cap
# (`--rss-cage`, wired to VELO_HAVE_CBLAS below) already bounds each
# spawned velo.exe individually — this is the outer safety net every gate
# here carries.
mem_kb=${VELO_WIN_SYSTEM_TESTS_MEM_KB:-8388608}
velo_memcap_require_kb "$mem_kb" VELO_WIN_SYSTEM_TESTS_MEM_KB
# The declaration is mandatory regardless of whether it fires (memcap.sh:
# "a new gate fails loudly instead of quietly lacking the guard"). The
# Windows binary links no CBLAS (build-win has none today, and MinGW
# OpenBLAS is unbuilt work regardless — see CLAUDE.md's Windows FFI note),
# so this stays silent either way.
velo_memcap_guard_binary "$velo_exe" "$win/CMakeCache.txt"
have_cblas=$(_cache_get VELO_HAVE_CBLAS); have_cblas=${have_cblas:-0}

timeout_s=${VELO_WIN_SYSTEM_TESTS_TIMEOUT:-900}
# A loaded host stretches every row and run_tests.py reruns a failed group once
# there (systest/retry.py), so a shard's clock holds TWO passes: the idle shard
# times measured above (lang 211 s) times the load factor (up to 3) times two
# passes is ~1270 s, over the old 900. Scaled by the host's load as
# win_unit_tests.sh scales its binaries', capped at 3x; the ctest TIMEOUT
# (tests/system/system_sanitizers.cmake) is 900 * 3 + 300.
load_x=${VELO_WIN_SYSTEM_TESTS_LOAD_X:-$(awk -v n="$(nproc 2>/dev/null || echo 4)" \
    '{ x = int($1 / n) + 1; if (x > 3) x = 3; print x }' /proc/loadavg \
    2>/dev/null || echo 1)}
case $load_x in
[1-9]) ;;
*)
    echo "win_system_tests: VELO_WIN_SYSTEM_TESTS_LOAD_X must be 1-9, got '$load_x'"
    exit 1
    ;;
esac
timeout_s=$((timeout_s * load_x))
# --timeout-scale=<f> passthrough (gitea #247): run_tests.py already defaults
# to 4.0 under --host-wine (always passed below), which is the number the
# #242 slice's 6/6-at-`-j16` failure measured; this env var exists only for a
# slower box or a diagnostic run, the same posture as the MEM_KB/TIMEOUT
# knobs above.
scale_args=""
if [ -n "${VELO_WIN_SYSTEM_TESTS_TIMEOUT_SCALE:-}" ]; then
    scale_args="--timeout-scale=$VELO_WIN_SYSTEM_TESTS_TIMEOUT_SCALE"
fi

# SHARDED (2026-10-02): run_tests.py is serial, and under wine every row
# pays wine's own process-startup cost, so one serial run (~363 s measured)
# was the whole verify ladder's wall-clock floor -- every other ctest case
# finished inside it. MEASURED per group (serial, idle): lang 211 s, diag
# 76 s, everything else ~75 s together. So five shards run concurrently,
# each in its own cage, log and working directory:
#   lang 1/3, lang 2/3, lang 3/3   (--shard=K/3: every third row)
#   diag                            (whole group)
#   rest                            (every other group, taken from
#                                    --list-groups so a NEW group lands here
#                                    automatically -- the shard list cannot
#                                    drift from run_tests.py's own table)
# Together they run each row exactly once. A shard's own subdirectory of
# drive_c/t keeps a row that writes a relative path (without temp_cwd) from
# colliding with the same row's neighbour in another shard. The combined
# $log is the shards' logs concatenated in a fixed order, so the summary and
# failing-row extraction below read it exactly as before.
groups_all=$(python3 "$root/tests/system/run_tests.py" "$wrapper" \
    --list-groups) || {
    echo "win_system_tests: run_tests.py --list-groups failed"
    exit 1
}
rest=$(printf '%s\n' "$groups_all" | grep -v -x -e lang -e diag |
    paste -sd, -)
case ",$rest," in
*,lang,* | *,diag,* | ,,)
    echo "win_system_tests: bad shard partition (rest='$rest')"
    exit 1
    ;;
esac

run_shard() { # <index> <run_tests.py args...>
    i=$1
    shift
    mkdir -p "$prefix/drive_c/t/s$i"
    _ws_rc=0
    velo_memcap_run_capped "$rcfile.$i" "$shard_kb" "$timeout_s" \
        "cd '$prefix/drive_c/t/s$i' && python3 \
            '$root/tests/system/run_tests.py' '$wrapper' --target=windows \
            --host-wine $scale_args --have-ffi=$have_ffi \
            --have-sqlite3=$have_sqlite3 --have-tls=$have_tls \
            --tls-libdir='$tls_libdir' \
            --have-ptrie-heap=$have_ptrie_heap \
            --rss-cage=$have_cblas $*" \
        >"$log.$i" 2>&1 || _ws_rc=$?
    # The cage's own verdict for this shard, read by the caller (the shard is
    # a background job: its globals do not reach the parent).
    velo_memcap_cause "$_ws_rc" "$timeout_s" "$shard_kb" >"$rcfile.$i.why"
    return "$_ws_rc"
}

# HOST-DERIVED, like verify.sh's ctest width (review, 2026-10-02): five
# concurrent cages is the right shape for the 32-thread desktop and the
# wrong one for the 4-core, memory-fragile travel box, so below 8 cores the
# gate runs ONE shard holding every group -- exactly the old serial run.
# With shards, the memory budget is SPLIT (mem_kb / 5, floor 2 GiB) so five
# cages together cannot claim 5x what one serial run could. Probe the scope
# cage once BEFORE forking, so the five shards share the answer instead of
# each re-probing (the result is memoized per process).
ncpu=$(nproc 2>/dev/null || echo 4)
velo_memcap_have_scope >/dev/null 2>&1 || true

# WARM THE WINE SESSION BEFORE ANY ROW RUNS (found during gitea #447 S3). With
# no wine session up, whichever wine program STARTS one launches its
# background processes (services.exe, explorer.exe /desktop, svchost, rpcss,
# winedevice, plugplay), and they INHERIT that program's stdout/stderr. When
# that program is a row, its stdio is run_tests.py's capture pipe: the
# velo.exe exits at once (a zombie) but the pipe reaches EOF only when the
# wine session itself ends, so the row "hangs" for as long as ANY shard
# keeps a wine process alive. Measured 2026-10-13: the first row of two lang
# shards blocked ~40 s behind the cores group -- a TIMEOUT at the 40 s
# (4.0x) row clock once S3's channel rows lengthened that group from ~17 s
# to ~50 s (before S3 the same hold stayed under the clock and showed only
# as a slow group). Starting the session here with /dev/null stdio makes
# those processes inherit /dev/null instead; as long as the shards keep some
# wine process alive (wineserver's idle persistence is 3 s), no row starts
# the session again -- a mid-run gap longer than that would re-arm the hold
# for one row (a persistent `wineserver -p` would close it, but wineserver
# is not on PATH here). Best effort: a failed warm-up only restores the
# old behaviour, so it never fails the gate.
timeout 120 "$wrapper" --version </dev/null >/dev/null 2>&1 || true

pids=""
if [ "$ncpu" -lt 8 ]; then
    nshards=1
    shard_kb=$mem_kb
    run_shard 1 & pids="$pids $!"
else
    nshards=5
    shard_kb=$((mem_kb / 5))
    [ "$shard_kb" -lt 2097152 ] && shard_kb=2097152
    run_shard 1 --groups=lang --shard=1/3 & pids="$pids $!"
    run_shard 2 --groups=lang --shard=2/3 & pids="$pids $!"
    run_shard 3 --groups=lang --shard=3/3 & pids="$pids $!"
    run_shard 4 --groups=diag & pids="$pids $!"
    run_shard 5 "--groups=$rest" & pids="$pids $!"
fi
echo "win_system_tests: $nshards shard(s), $shard_kb KB cap each ($ncpu cpus)"

rc=0
killed=0
i=0
for pid in $pids; do
    i=$((i + 1))
    src=0
    wait "$pid" || src=$?
    if [ "$src" -ge 128 ] || [ "$src" -eq 124 ]; then
        killed=1
        echo "win_system_tests: shard $i KILLED (exit $src):" \
            "$(cat "$rcfile.$i.why" 2>/dev/null)"
    fi
    [ "$src" -ne 0 ] && rc=1
done
: >"$log"
i=0
while [ "$i" -lt "$nshards" ]; do
    i=$((i + 1))
    echo "===== shard $i =====" >>"$log"
    cat "$log.$i" >>"$log" 2>/dev/null || true
    rm -f "$log.$i" "$rcfile.$i" "$rcfile.$i.why"
done

if [ "$killed" -eq 1 ]; then
    echo "win_system_tests: RUN KILLED — a shard was killed (the" \
        "${timeout_s}s clock, the $(velo_memcap_cage_note "$shard_kb"), or" \
        "a signal: see the lines above), not a test" \
        "failure. Tail of $log:"
    tail -n 60 "$log"
    exit 1
fi

echo "win_system_tests: full log at $log"
echo "--- summaries ---"
grep -E '📊|⏭️.*[Ss]kip' "$log" || true
if [ "$rc" -ne 0 ]; then
    # Print every failing row's OWN lines into the ctest output, not only the
    # summaries above — a log this detailed can still be pruned by
    # scratch_gc.sh (or lost to a later run on the same clone) before anyone
    # reads it by hand, and the #242 slice's incident was exactly a failing
    # row's name surviving nowhere else. From each '❌' line, print through
    # to (but not including) the next row marker (🏃/✅/❌/📊) — this keeps a
    # multi-line "-> Expected …" / "--- Got …" block attached to the row that
    # produced it, for every one of this file's differently-shaped FAIL
    # blocks, not just one hand-picked shape.
    echo "--- failing rows ---"
    awk '
        /❌/ { printing = 1; print; next }
        printing {
            if ($0 ~ /^🏃|^✅|^❌|^📊/) { printing = 0 } else { print }
        }
    ' "$log"
    echo "--- tail (context) ---"
    tail -n 60 "$log"
fi
exit "$rc"
