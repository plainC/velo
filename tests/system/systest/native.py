# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""System-test groups that compile emitted C: cores, link_libs and arena_oom.

The --cores N rows (VM and native twin), the --link-libs rows and the
arena-OOM rows. The codegen-parity suite and the codegen helpers the net
groups reuse (CODEGEN_DRIVER, _extern_link_libs, _load_codegen_cflags...)
live in systest/codegen_parity.py. Moved verbatim out of
tests/system/run_tests.py.
"""

import os
import subprocess
import re
import select
import shutil
import sys
import tempfile
import time
from pathlib import Path

from . import common, msvc
from .codegen_parity import (CODEGEN_DRIVER, _extern_link_libs,
    _load_codegen_cflags)
from .common import (EXAMPLES_DIR, SCRIPT_DIR, SYSTEM_TEST_DIR, TEXT_UTF8,
    _caged, _mem_capped, _resource, run_capped, t, timeout_note)


# --cores N for a .velo program (gitea #447 S1 + S4). Every row is
# ORDER-INSENSITIVE by construction (docs/multicore-runtime-design.md §4.6):
# a checksum, a sorted set of lines, an exit status — never a timing (the
# speedup is tools/cores_sweep.sh's, indicative only). What each pins:
#   - the checksum program prints the SAME total at the default (no flag),
#     --cores 1, 2, 4 and 8, and through the VELO_CORES env alias — placement
#     that raced, lost a completion or double-ran a slot shows as a wrong
#     total or a hang (S0's credit + S1's placement through the real language
#     path);
#   - the 3000-child burst at --cores 8 — the shape that lost 1186 completion
#     reports before S0;
#   - 64 placed children printing 50 long lines each at --cores 4 with no
#     torn line (S4: one fwrite per print line);
#   - the cluster really booted: the INFO line at --log-level info is the
#     discrimination line (a neutered set_cores would still print the right
#     checksum, on one core);
#   - --debug forces one core and says so (DEC-447-7), with the program
#     ended by EOF on the debugger's stdin as every debug row is;
#   - THE NATIVE TWIN (gitea #447 S1n), where the harness has a C compiler and
#     the velo libs: the same programs emitted, compiled with the parity
#     flags and run with VELO_CORES — the checksum at 1/2/4/8, the burst at 8,
#     the print and cwd rows at 4, and the discrimination line natively: an
#     emitted binary logs nothing below warning, so the per-core proof is
#     VELO_SCHEDSTATS's per-scheduler slice count (core 1 must have run
#     something at VELO_CORES=2 — a spawn emitted without its placement keeps
#     every checksum green on core 0).
#   - THE CHANNEL ACROSS CORES (gitea #447 S3): tests/system/scripts/
#     cores_chan.velo — 500 placed senders into one channel the owner drains,
#     struct-with-str elements through the envelope path, eight feeders
#     parked on a bounded channel's per-home send waiters, a close from
#     another core, a contained fault, a deadline and a `d.cancel()` reaching
#     senders parked on a full channel, a receiver and a sender woken by a
#     close from another core — the same eight lines at 1/2/4/8 on the VM
#     and at 1/4/8 natively (every number computed independently of the VM;
#     the program's header names each), `cores_chan_placed_2` (the S3
#     discrimination line), `cores_chan_race` (a Chan(cap=2) under eight
#     placed feeders, 200 rounds: the checksum and zero overshoots) and
#     `cores_chan_ask` (#207 request channels: sixteen placed askers against
#     one pinned resource on a bounded Chan[int, int], the replies' sum).
CORES_PFOR_WANT = "705894"
# cores_par_comp_blocks.velo: the block contexts, fanned out (gitea #2041).
CORES_PAR_BLOCKS_WANT = ["2914 2293 794 1408 1408 524", "deferred 176"]
# cores_par_list.velo: comprehensions over containers and into a List, and a
# `parallel for` over a List reading a captured one (gitea #2041 AP4), and a
# fixed-length Array and a rank-1 Tensor target (AP1b).
CORES_PAR_LIST_WANT = ["459013", "201325", "2397", "427", "4006", "4854",
                       "647239"]
# examples/shared_counter.velo: four workers' hits into one shared Dict.
SHARED_COUNTER_WANT = "4000 4 True"
# VELO_PTRIE_RESERVE_GB (gitea #1112): the heap's one warning for a value it
# cannot parse. The *_bad rows assume the region-heap build (the default):
# under -DVELO_PTRIE_HEAP=OFF the heap never maps a chunk and never warns.
PTRIE_RESERVE_BAD_NOTE = "VELO_PTRIE_RESERVE_GB=\"1x\" is not a whole number"
# examples/http_stats.velo (gitea #1052): the handlers' shared Dict counters
# after 96 requests from 4 concurrent workers plus the final /stats read. The
# /stats body counts 96 statuses (its own reply is not counted yet); the totals
# read off the handles afterwards are 97 routes and 97 statuses, exact at any
# core count.
CORES_HTTP_STATS_WANT = ("routes 24 48 1 24 statuses 72 24\n"
                         "sent 96 answered 96\n"
                         "route total 97 status total 97\n")
# examples/html_cached.velo (gitea #56 C1): the catalog page republished by
# the owner after one change, the on-request item cache (hit, miss, 404), and
# four readers over the shared cache; every line is exact at any core count.
CORES_HTML_CACHED_WANT = (
    'published 1\n'
    '/ 200\n'
    '<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Catalog</title></head><body><main><h1>Catalog</h1><article class="product in-stock"><h2>Tea</h2><p>12 left, 3.50</p></article><article class="product sold-out"><h2>Cup</h2><p>0 left, 8.00</p></article><article class="product in-stock"><h2>Pot&amp;Pan</h2><p>3 left, 20.00</p></article></main></body></html>\n'
    'published 2\n'
    '/ 200\n'
    '<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Catalog</title></head><body><main><h1>Catalog</h1><article class="product in-stock"><h2>Tea</h2><p>12 left, 3.50</p></article><article class="product in-stock"><h2>Cup</h2><p>5 left, 8.00</p></article><article class="product in-stock"><h2>Pot&amp;Pan</h2><p>3 left, 20.00</p></article></main></body></html>\n'
    'cached 0 before any item request\n'
    '/item/Tea 200\n'
    '<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Tea</title></head><body><main><h1>Tea</h1><p>12 left, 3.50</p><p><a href="/">back</a></p></main></body></html>\n'
    '/item/Tea 200\n'
    '<!DOCTYPE html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>Tea</title></head><body><main><h1>Tea</h1><p>12 left, 3.50</p><p><a href="/">back</a></p></main></body></html>\n'
    '/item/Nope 404\n'
    '404 Not Found\n'
    'cached 1 after the miss, the hit and the 404\n'
    "800 readers' answers, 3 cached\n"
    'owner rendered 2 times\n')
# The S2 server program's four lines (tests/system/scripts/cores_http.velo:
# 8 one-shot clients x 25, 8 keep-alive x 50, the contained fault, the
# drained stop) and the cancellation program's two.
CORES_HTTP_WANT = ("oneshot ok 200 bad 0\n"
                   "keepalive ok 400 bad 0\n"
                   "contained 1\n"
                   "drained 1\n")
# The HTTPS server (gitea #460, tests/system/scripts/cores_https.velo):
# 8 one-shot HTTPS clients x 25, the contained fault, a silent client the
# handshake deadline drops, and serve_ready_tls's accepted count.
# The HTTPS placement discrimination program (gitea #460, DEC-460-1 (b),
# tests/system/scripts/cores_https_placed.velo): main is the only client.
CORES_HTTPS_PLACED_WANT = "placed ok 24 bad 0\n"
# Six accept loops (gitea #913, tests/system/scripts/cores_http_loops.velo).
CORES_HTTP_LOOPS_WANT = "loops ok 40 accepted 40\n"
CORES_HTTPS_WANT = ("oneshot ok 200 bad 0\n"
                    "contained 1\n"
                    "silent 1\n"
                    "accepted 203\n")
CORES_DEADLINE_WANT = "deadline cut\ncancel cut\ndeadline values 8\n"
CORES_BURST_WANT = "1498500"
# The S3 channel program's seven lines (tests/system/scripts/cores_chan.velo).
CORES_CHAN_WANT = ("fanout 251390\n"
                   "byref 31577 182\n"
                   "bounded 1409800\n"
                   "closed 4950 0\n"
                   "contained 28\n"
                   "deadline cut\n"
                   "cancel cut\n"
                   "closewake cut\n")
# The bounded channel under contention (tests/system/scripts/
# cores_chan_race.velo): the checksum and ZERO overshoots of the cap.
CORES_CHAN_RACE_WANT = "race 11504000 0\n"
# Request channels across cores (tests/system/scripts/cores_chan_ask.velo,
# #447 S3 x #207): sixteen placed askers against one pinned resource.
CORES_CHAN_ASK_WANT = "ask 217353 0\n"
# A close fails the queued calls across cores (gitea #479,
# tests/system/scripts/cores_chan_ask_close.velo): eight answered, the rest
# of sixty-four placed askers failed by the close instead of parked forever.
CORES_CHAN_ASK_CLOSE_WANT = "ask-close 8 True\n"
# A RETURNED resource's queued calls fail once the run is quiescent with
# main joining (gitea #479 DEC-479-1 (c), tests/system/scripts/
# cores_chan_ask_return.velo), and a successor still drains a queue whose
# supervisor runs (no over-failing).
CORES_CHAN_ASK_RETURN_WANT = "ask-return 8 True\nsuccessor 60\n"
# Only the calls no live task can receive fail (gitea #505,
# tests/system/scripts/cores_chan_ask_exact.velo): a returned backend's
# queued call fails alone; the live server answers its sixteen callers.
CORES_CHAN_ASK_EXACT_WANT = "first 2\nexact 16 1360\n"
# A deadlock is reported, never a silent exit 0 (gitea #482,
# tests/system/scripts/cores_deadlock.velo): no stdout, exit 1, this line.
# gitea #501: a serve_ready whose listen fails signals -1, then fails.
CORES_LISTEN_FAIL_WANT = "ready -1\nserve_ready IoError\n"
# The VELO_IO_WAKEUP_FORCE_FAIL seam's own warning (src/velo/core/io.c) —
# its presence proves a degraded row really ran without a wakeup pair.
IO_WAKEUP_FORCED_LINE = "wakeup pair creation forced to fail"
CORES_DEADLOCK_LINE = ("velo: runtime error: deadlock: every task is "
                       "waiting and nothing can wake one")
# A deadlock is FINALIZED at every core count (gitea #488,
# tests/system/scripts/cores_deadlock_finalize.velo): every parked feeder's
# defer runs on its own core, then main's — the same stdout as one core.
CORES_DEADLOCK_FINALIZE_WANT = "fed\n" * 8 + "main cleanup\n"


# The stderr prefix of velo_cpu_affinity_assign's two boot warnings.
CPU_AFFINITY_BOOT_NOTE = "--cpu-affinity compact: "


def _one_cpu_prefix():
    """argv prefix narrowing a child to one CPU, empty where that is not
    available (the Windows target, no taskset)."""
    if (common.TARGET_WINDOWS or shutil.which("taskset") is None
            or not hasattr(os, "sched_getaffinity")):
        return []
    return ["taskset", "-c", str(min(os.sched_getaffinity(0)))]


def _tls_fixture_args():
    """The checked-in self-signed certificate + key, absolute (the
    classifier_serve rows' own spelling)."""
    root = SYSTEM_TEST_DIR.parent.parent
    fx = root / "tests" / "fixtures" / "tls"
    return [str((fx / "localhost.cert.pem").resolve()),
            str((fx / "localhost.key.pem").resolve())]


def run_cores_tests(binary_path, cc=None, include=None, libs=None,
                    have_tls=True, have_ffi=True):
    """`velo --cores N prog.velo` (gitea #447 S1/S4): checksums, the burst,
    print atomicity, the boot line and the --debug forcing — and the same
    rows for the emitted native binary under VELO_CORES (S1n) when @p cc,
    @p include and @p libs are given (the codegen-parity suite's inputs)."""
    failures = 0
    print("\n🧵 Running the --cores system test cases.\n")

    def run(name, args, stdin_text=None, env_extra=None, secs=120, prefix=()):
        env = None
        if env_extra:
            env = dict(os.environ)
            env.update(env_extra)
        cmd = _caged(list(prefix) + [binary_path] + args)
        try:
            return run_capped(cmd, input=stdin_text, env=env, timeout=t(secs), **TEXT_UTF8,
                                  **_mem_capped())
        except subprocess.TimeoutExpired:
            print(f"❌ {name} ({timeout_note(secs)}) -- a lost completion "
                  "or a hung join")
            return None

    def verdict(name, ok, detail=""):
        nonlocal failures
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            if detail:
                print(f"   {detail}")

    pfor = str(SCRIPT_DIR / "cores_pfor.velo")
    # The checksum at every core count, the flag given or not, plus the env
    # alias — the SAME line each time.
    rows = [("cores_pfor_default", ["--quiet", pfor], None),
            ("cores_pfor_1", ["--quiet", "--cores", "1", pfor], None),
            ("cores_pfor_2", ["--quiet", "--cores", "2", pfor], None),
            ("cores_pfor_4", ["--quiet", "--cores", "4", pfor], None),
            ("cores_pfor_8", ["--quiet", "--cores", "8", pfor], None),
            ("cores_pfor_env_4", ["--quiet", pfor], {"VELO_CORES": "4"})]
    for name, args, env_extra in rows:
        r = run(name, args, env_extra=env_extra)
        if r is None:
            failures += 1
            continue
        ok = r.returncode == 0 and r.stdout.strip() == CORES_PFOR_WANT
        verdict(name, ok, f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                          f"stderr tail: {r.stderr[-300:]}")

    # The same checksum from an Array comprehension the compiler runs in
    # parallel on its own (gitea #2041 AP3): every core count, the query's
    # verdict, the lowest-index fault, and a helper's slices on core 1.
    pcomp = str(SCRIPT_DIR / "cores_par_comp.velo")
    pfault = str(SCRIPT_DIR / "cores_par_comp_fault.velo")
    plit = str(SCRIPT_DIR / "cores_par_comp_fault_lit.velo")
    for cores in ("1", "2", "4", "8"):
        name = f"cores_par_comp_{cores}"
        r = run(name, ["--quiet", "--cores", cores, pcomp])
        if r is None:
            failures += 1
            continue
        ok = r.returncode == 0 and r.stdout.strip() == CORES_PFOR_WANT
        verdict(name, ok, f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                          f"stderr tail: {r.stderr[-300:]}")
        name = f"cores_par_comp_fault_{cores}"
        r = run(name, ["--quiet", "--cores", cores, pfault])
        if r is None:
            failures += 1
            continue
        ok = (r.returncode != 0 and r.stdout == "" and
              re.search(r"cores_par_comp_fault\.velo:16:9: runtime error: "
                        r"bad 400$", r.stderr.strip()) is not None)
        verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                          f"stderr tail: {r.stderr[-300:]}")
        name = f"cores_par_comp_fault_lit_{cores}"
        r = run(name, ["--quiet", "--cores", cores, plit])
        if r is None:
            failures += 1
            continue
        ok = (r.returncode != 0 and r.stdout == "" and
              re.search(r"cores_par_comp_fault_lit\.velo:19:9: runtime "
                        r"error: early$", r.stderr.strip()) is not None)
        verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                          f"stderr tail: {r.stderr[-300:]}")
    pblocks = str(SCRIPT_DIR / "cores_par_comp_blocks.velo")
    for cores in ("1", "8"):
        name = f"cores_par_comp_blocks_{cores}"
        r = run(name, ["--quiet", "--cores", cores, pblocks])
        if r is None:
            failures += 1
            continue
        ok = (r.returncode == 0 and
              r.stdout.splitlines() == CORES_PAR_BLOCKS_WANT)
        verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                          f"stderr tail: {r.stderr[-300:]}")
    plist = str(SCRIPT_DIR / "cores_par_list.velo")
    for cores in ("1", "8"):
        name = f"cores_par_list_{cores}"
        r = run(name, ["--quiet", "--cores", cores, plist])
        if r is None:
            failures += 1
            continue
        ok = (r.returncode == 0 and
              r.stdout.splitlines() == CORES_PAR_LIST_WANT)
        verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                          f"stderr tail: {r.stderr[-300:]}")
    r = run("cores_par_comp_query", ["--why-parallel", pcomp])
    if r is None:
        failures += 1
    else:
        ok = r.returncode == 0 and re.search(
            r"comprehension: main@\d+: eligible: touches nothing; calls lcg "
            r"\(touches nothing\); runs in parallel", r.stdout) is not None
        verdict("cores_par_comp_query", ok,
                f"rc={r.returncode} stdout={r.stdout!r}")
    r = run("cores_par_comp_helper", ["--cores", "2", "--log-level", "info",
                                      pcomp])
    if r is None:
        failures += 1
    else:
        ran = re.findall(r"lang cluster: core (\d+) ran (\d+) task slices",
                         r.stderr)
        busy = {int(c) for c, n in ran if int(n) > 0}
        ok = (r.returncode == 0 and r.stdout.strip() == CORES_PFOR_WANT and
              busy == {0, 1})
        verdict("cores_par_comp_helper", ok,
                f"rc={r.returncode} stdout={r.stdout.strip()!r} ran={ran}")

    # The 3000-child burst at eight cores.
    burst = str(SCRIPT_DIR / "cores_pfor_burst.velo")
    r = run("cores_pfor_burst_8", ["--quiet", "--cores", "8", burst])
    if r is None:
        failures += 1
    else:
        ok = r.returncode == 0 and r.stdout.strip() == CORES_BURST_WANT
        verdict("cores_pfor_burst_8", ok,
                f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                f"stderr tail: {r.stderr[-300:]}")

    # Print atomicity: exactly the 3200 distinct intact lines plus the count,
    # whatever order the cores produced them in (64 children x 50 long
    # lines — heavy enough that a line written in pieces tears; see the
    # script's own header for the 400-one-liners lesson).
    pprint = str(SCRIPT_DIR / "cores_pfor_print.velo")
    r = run("cores_pfor_print_4", ["--quiet", "--cores", "4", pprint])
    if r is None:
        failures += 1
    else:
        lines = r.stdout.splitlines()
        text = ("the quick brown fox jumps over the lazy dog and keeps running "
                "until the line is long enough to tear end")
        want = sorted([f"child {i} line {k} {text}"
                       for i in range(64) for k in range(50)] + ["64"])
        ok = r.returncode == 0 and sorted(lines) == want
        bad = [ln for ln in lines
               if ln != "64" and
               not re.fullmatch(r"child \d+ line \d+ " + re.escape(text), ln)]
        verdict("cores_pfor_print_4", ok,
                f"rc={r.returncode} lines={len(lines)} torn/unexpected="
                f"{bad[:5]!r} stderr tail: {r.stderr[-300:]}")

    # The cluster really booted AND placed: the boot's INFO line (the tier
    # row's pattern) plus the per-core "ran N task slices" lines the join
    # logs — BOTH cores must have dispatched something (review Blocker 1: a
    # lost REMOTE bit or a neutered SPAWN arm keeps every checksum green on
    # one core; only a dispatch count on core 1 can see it).
    r = run("cores_boot_line", ["--cores", "2", "--log-level", "info", pfor])
    if r is None:
        failures += 1
    else:
        ran = re.findall(r"lang cluster: core (\d+) ran (\d+) task slices",
                         r.stderr)
        busy = {int(c) for c, n in ran if int(n) > 0}
        ok = (r.returncode == 0 and r.stdout.strip() == CORES_PFOR_WANT and
              re.search(r"lang cluster: booted 2 cores", r.stderr) is not None
              and busy == {0, 1})
        verdict("cores_boot_line", ok,
                f"rc={r.returncode} stdout={r.stdout.strip()!r} ran={ran} "
                f"stderr tail: {r.stderr[-300:]}")

    # VELO_PTRIE_RESERVE_GB on the VM: the tool takes a number as its
    # --ptrie-reserve-gb (no warning), and leaves one it cannot parse to the
    # heap, which warns once and runs on; the answer is the same either way.
    counter = str(EXAMPLES_DIR / "shared_counter.velo")
    for name, value, warns in (("cores_ptrie_reserve_env_vm", "1", 0),
                               ("cores_ptrie_reserve_env_bad_vm", "1x", 1)):
        if warns and not common.HAVE_PTRIE_HEAP:
            print(f"⏭️  SKIP: {name} (the malloc ptrie pool, "
                  "VELO_PTRIE_HEAP=OFF, never reads the variable)")
            continue
        r = run(name, ["--quiet", "--cores", "4", counter],
                env_extra={"VELO_PTRIE_RESERVE_GB": value})
        if r is None:
            failures += 1
            continue
        ok = (r.returncode == 0 and r.stdout.strip() == SHARED_COUNTER_WANT
              and r.stderr.count(PTRIE_RESERVE_BAD_NOTE) == warns
              and (warns or "VELO_PTRIE_RESERVE_GB" not in r.stderr))
        verdict(name, ok, f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                          f"stderr tail: {r.stderr[-300:]}")

    # A malformed or EMPTY VELO_CORES is "not given", so the run is single-
    # core (DEC-447-1's opt-in; `VELO_CORES=` is how one unsets a variable):
    # the checksum is right and NO cluster boots (both must run with 1 core, not the
    # spec's default 4).
    for name, env_extra in (("cores_env_empty_is_1", {"VELO_CORES": ""}),
                            ("cores_env_malformed_is_1",
                             {"VELO_CORES": "abc"})):
        r = run(name, ["--log-level", "info", pfor], env_extra=env_extra)
        if r is None:
            failures += 1
            continue
        ok = (r.returncode == 0 and r.stdout.strip() == CORES_PFOR_WANT and
              "lang cluster: booted" not in r.stderr)
        verdict(name, ok, f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                          f"stderr tail: {r.stderr[-300:]}")

    # --cpu-affinity changes where the schedulers run, never what the program
    # computes; a refused or absent topology warns and the run goes on. An
    # unknown policy is a usage error, as on every other option.
    for policy in ("compact", "spread"):
        name = f"cores_cpu_affinity_{policy}"
        r = run(name, ["--quiet", "--cores", "2", "--cpu-affinity", policy,
                       pfor])
        if r is None:
            failures += 1
            continue
        verdict(name,
                r.returncode == 0 and r.stdout.strip() == CORES_PFOR_WANT,
                f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                f"stderr tail: {r.stderr[-300:]}")
    # The policy reached the boot: one usable CPU cannot hold two schedulers,
    # and the boot says so (or that this box has no topology to read). Stdout
    # cannot see a lost policy, the program computes the same. Both cluster
    # hosts: a .velo run and run_cluster, which --xcore-selftest boots.
    narrow = _one_cpu_prefix()
    if narrow:
        for name, args in (("cores_cpu_affinity_reaches_vm", [pfor]),
                           ("cores_cpu_affinity_reaches_cluster",
                            ["--xcore-selftest"])):
            r = run(name, ["--quiet", "--cores", "2", "--cpu-affinity",
                           "compact"] + args, prefix=narrow)
            if r is None:
                failures += 1
                continue
            verdict(name, r.returncode == 0 and
                    CPU_AFFINITY_BOOT_NOTE in r.stderr,
                    f"rc={r.returncode} stderr tail: {r.stderr[-300:]}")
    r = run("cores_cpu_affinity_unknown",
            ["--cpu-affinity", "sideways", pfor])
    if r is None:
        failures += 1
    else:
        verdict("cores_cpu_affinity_unknown",
                r.returncode != 0 and "--cpu-affinity" in r.stderr,
                f"rc={r.returncode} stderr tail: {r.stderr[-300:]}")

    # An explicit CPU list: scheduler i takes list[i]. A repeated or
    # malformed list is a usage error; a CPU the process cannot use is fatal
    # at boot, naming the CPU; a list of another length than --cores warns.
    # The placement itself is pinned in test_cpu_affinity.
    r = run("cores_cpu_affinity_list_duplicate",
            ["--cpu-affinity", "0,0", pfor])
    if r is None:
        failures += 1
    else:
        verdict("cores_cpu_affinity_list_duplicate",
                r.returncode != 0 and "--cpu-affinity" in r.stderr,
                f"rc={r.returncode} stderr tail: {r.stderr[-300:]}")
    # macOS has no CPU affinity to read (nor to set).
    if not common.TARGET_WINDOWS and hasattr(os, "sched_getaffinity"):
        mine = sorted(os.sched_getaffinity(0))
        absent = [c for c in (1023, 1022, 1021) if c not in mine][0]
        r = run("cores_cpu_affinity_list_unusable",
                ["--quiet", "--cores", "2", "--cpu-affinity",
                 f"{mine[0]},{absent}", pfor])
        if r is None:
            failures += 1
        else:
            verdict("cores_cpu_affinity_list_unusable",
                    r.returncode != 0 and r.stdout.strip() == "" and
                    f"CPU {absent} is not usable here" in r.stderr,
                    f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                    f"stderr tail: {r.stderr[-300:]}")
        if len(mine) >= 2:
            both = f"{mine[-1]},{mine[0]}"
            r = run("cores_cpu_affinity_list",
                    ["--quiet", "--cores", "2", "--cpu-affinity", both, pfor])
            if r is None:
                failures += 1
            else:
                verdict("cores_cpu_affinity_list",
                        r.returncode == 0 and
                        r.stdout.strip() == CORES_PFOR_WANT and
                        "listed CPUs" not in r.stderr,
                        f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                        f"stderr tail: {r.stderr[-300:]}")
        r = run("cores_cpu_affinity_list_short",
                ["--quiet", "--cores", "2", "--cpu-affinity", str(mine[0]),
                 pfor])
        if r is None:
            failures += 1
        else:
            verdict("cores_cpu_affinity_list_short",
                    r.returncode == 0 and
                    r.stdout.strip() == CORES_PFOR_WANT and
                    "2 schedulers but 1 listed CPUs; the rest stay unpinned"
                    in r.stderr,
                    f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                    f"stderr tail: {r.stderr[-300:]}")

    # The session cwd under placement: 64 children setting and reading it
    # (a process global, locked since the review measured the race); the
    # answer is deterministic. tsan_cores runs the same program sanitized.
    cwd = str(SCRIPT_DIR / "cores_pfor_cwd.velo")
    r = run("cores_pfor_cwd_4", ["--quiet", "--cores", "4", cwd])
    if r is None:
        failures += 1
    else:
        ok = r.returncode == 0 and r.stdout.strip() == "64"
        verdict("cores_pfor_cwd_4", ok,
                f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                f"stderr tail: {r.stderr[-300:]}")

    # Log-line atomicity (gitea #469): 64 placed children fault in an isolated
    # Domain at 8 cores, each core logging its exception frame at once;
    # every non-blank stderr line must be one whole frame (teeth: the old
    # three-call fprintf shape tears 14-30 of the 64).
    lf = str(SCRIPT_DIR / "cores_log_fault.velo")
    # The frame is a DEBUG line since gitea #590 (a language fault is reported
    # by the language layer; only a real crash is CRITICAL), so the run asks
    # for the debug level and reads every other whole log line as intact too.
    r = run("cores_log_fault_8",
            ["--log-level", "debug", "--cores", "8", lf])
    if r is None:
        failures += 1
    else:
        line = (r"\[\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\] \[[A-Z]+\] "
                r"\[[^\]]*\.c:\d+\] .*")
        frame = (r"\[\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\] \[DEBUG\] \[[^\]]*"
                 r"scheduler\.c:\d+\] Exception caught in task type \d+! "
                 r"Error \d+: index out of range")
        errs = [ln for ln in r.stderr.splitlines() if ln.strip()]
        bad = [ln for ln in errs if not re.fullmatch(line, ln)]
        frames = [ln for ln in errs if "Exception caught" in ln]
        torn = [ln for ln in frames if not re.fullmatch(frame, ln)]
        ok = (r.returncode == 0 and r.stdout.strip() == "done" and
              not bad and not torn and len(frames) == 64)
        verdict("cores_log_fault_8", ok,
                f"rc={r.returncode} stdout={r.stdout.strip()!r} "
                f"frames={len(frames)} torn={(bad + torn)[:3]!r}")

    # THE HTTP SERVER ACROSS CORES (gitea #447 S2): tests/system/scripts/
    # cores_http.velo — the stdlib server's per-connection handlers PLACED
    # (its accept loop's `spawn _handle_conn(c, h, …)` is the S2 shape), the
    # clients pinned on core 0 by their Chan arguments. Every reply is a
    # checksum the client recomputes, a faulting handler closes only its own
    # connection, a graceful stop drains an in-flight request — the same four
    # lines at 1, 2 and 4 cores (a wrong core, a torn line, a lost cancel or
    # a mis-routed reply shows as a wrong count, never a flaky pass).
    http = str(SCRIPT_DIR / "cores_http.velo")
    for name, args in (("cores_http_1", ["--quiet", "--cores", "1", http]),
                       ("cores_http_2", ["--quiet", "--cores", "2", http]),
                       ("cores_http_4", ["--quiet", "--cores", "4", http])):
        r = run(name, args, secs=300)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_HTTP_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    # SHARED COUNTERS IN THE HANDLERS (gitea #1052): examples/http_stats.velo,
    # the per-connection handlers placed across cores all `+=` into the same
    # two shared Dicts; the totals read off the handles equal the requests
    # sent, exactly, at every core count (a lost increment shows as a sum).
    hstats = str(EXAMPLES_DIR / "http_stats.velo")
    for name, cores in (("cores_http_stats_1", "1"), ("cores_http_stats_4", "4"),
                        ("cores_http_stats_8", "8")):
        r = run(name, ["--quiet", "--cores", cores, hstats], secs=300)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_HTTP_STATS_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    # CACHED RENDERING (gitea #56 C1): examples/html_cached.velo, an owner
    # task republishing a page and readers on other cores reading the shared
    # cache; the output is identical at every core count.
    hcached = str(EXAMPLES_DIR / "html_cached.velo")
    for name, cores in (("cores_html_cached_1", "1"),
                        ("cores_html_cached_4", "4")):
        r = run(name, ["--quiet", "--cores", cores, hcached], secs=300)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_HTML_CACHED_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    # SIX ACCEPT LOOPS (gitea #913): the total at 1 and 4 cores, then the loops'
    # own spread. Idle at --cores 8 a core with one loop runs 13-16 slices in
    # the 2 s and one without 2-3; the poll is timer-driven, so load delays
    # slices rather than losing them. 10 sits midway between 13 and the 7 a
    # non-loop core reaches when the spawns are in the wrong order, which takes
    # every second core and wraps at the fifth loop. No group on Windows.
    loops = str(SCRIPT_DIR / "cores_http_loops.velo")
    for name, cores in (("cores_http_loops_1", "1"),
                        ("cores_http_loops_4", "4")):
        r = run(name, ["--quiet", "--cores", cores, loops], secs=120)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_HTTP_LOOPS_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    # The spread needs a load-balancing SO_REUSEPORT group; without one
    # serve_ready runs a single loop (Windows, macOS), so ask the runtime.
    sharing = None if common.TARGET_WINDOWS else run(
        "cores_port_sharing",
        ["--quiet", str(SCRIPT_DIR / "cores_port_sharing.velo")])
    if sys.platform.startswith("linux") and not common.TARGET_WINDOWS:
        # A Linux target has the group: a probe that says otherwise is the bug
        # the placed row exists to catch, never a reason to skip it. (A wine
        # run is a Linux host with a Windows target, which has none.)
        verdict("cores_port_sharing", sharing is not None
                and sharing.stdout.strip() == "shared",
                "listen_shared(0) failed: " + (sharing.stdout.strip()
                                               if sharing else "no run"))
    if sharing is not None and sharing.stdout.strip() == "single":
        print("⏭️  SKIP: cores_http_loops_placed_8 (no load-balancing "
              "SO_REUSEPORT group here: one accept loop)")
    elif not common.TARGET_WINDOWS:
        r = run("cores_http_loops_placed_8",
                ["--cores", "8", "--log-level", "info", loops, "idle"],
                secs=120)
        if r is not None:
            slices = [int(n) for n in
                      re.findall(r"core \d+ ran (\d+) task slices", r.stderr)]
            ok = r.returncode == 0 and sum(n >= 10 for n in slices) >= 6
            verdict("cores_http_loops_placed_8", ok,
                    f"rc={r.returncode} slices={slices}")
        else:
            failures += 1
    # The S2 discrimination line: at --cores 2 the handlers run on core 1
    # too (a neutered placement keeps every line above green on one core).
    r = run("cores_http_placed_2",
            ["--cores", "2", "--log-level", "info", http], secs=300)
    if r is not None:
        m = re.search(r"core 1 ran (\d+) task slices", r.stderr)
        ok = (r.returncode == 0 and r.stdout == CORES_HTTP_WANT
              and m is not None and int(m.group(1)) > 0)
        verdict("cores_http_placed_2", ok,
                f"rc={r.returncode} stdout={r.stdout!r} "
                f"core-1 line: {m.group(0) if m else 'missing'}")
    else:
        failures += 1
    # THE DEGRADED IO POLL (gitea #501): with no wakeup pair (forced here;
    # in the wild a Windows loopback-port shortage refuses it) every
    # scheduler's IO poll falls back to a bounded timeout. Slower wakes, the
    # SAME four lines — and the seam's warning proves the pair was absent.
    r = run("cores_http_nowake_2", ["--cores", "2", http],
            env_extra={"VELO_IO_WAKEUP_FORCE_FAIL": "1"}, secs=300)
    if r is not None:
        ok = (r.returncode == 0 and r.stdout == CORES_HTTP_WANT
              and IO_WAKEUP_FORCED_LINE in r.stderr)
        verdict("cores_http_nowake_2", ok,
                f"rc={r.returncode} stdout={r.stdout!r} "
                f"stderr={r.stderr.strip()[-300:]!r}")
    else:
        failures += 1
    # A FAILED LISTEN NEVER STRANDS ITS WAITER (gitea #501): serve_ready
    # sends -1 on `ready`, then fails with the IoError — not the deadlock
    # report a stranded `recv(ready)` would end in.
    lfail = str(SCRIPT_DIR / "cores_listen_fail.velo")
    for name, cores in (("cores_listen_fail_1", "1"),
                        ("cores_listen_fail_4", "4")):
        r = run(name, ["--quiet", "--cores", cores, lfail])
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_LISTEN_FAIL_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    # THE HTTPS SERVER UNDER --cores N (gitea #460): tests/system/scripts/
    # cores_https.velo — `http.serve_ready_tls` (its handlers PLACED since
    # DEC-460-1 (b): each borrows the context the server loop owns) against
    # HTTPS clients placed across cores:
    # checksummed replies over a TLS session each, a contained fault, a
    # silent client dropped by the handshake deadline, the accepted count
    # after a graceful stop. TLS builds only.
    https = str(SCRIPT_DIR / "cores_https.velo")
    if not have_tls:
        print("⏭️  SKIP: cores_https_* (this build has no TLS backend)")
    elif not have_ffi:
        # The VM reaches the `tls` module's shim through @extern.
        print("⏭️  SKIP: cores_https_* (this build has no libffi)")
    else:
        for name, cores in (("cores_https_1", "1"), ("cores_https_2", "2"),
                            ("cores_https_4", "4")):
            r = run(name, ["--quiet", "--cores", cores, https]
                    + _tls_fixture_args(), secs=300)
            if r is not None:
                ok = r.returncode == 0 and r.stdout == CORES_HTTPS_WANT
                verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                                  f"stderr={r.stderr.strip()[-300:]!r}")
            else:
                failures += 1
        # The #460 discrimination line: only the TLS handlers can run on
        # core 1 in cores_https_placed.velo (main is the only client, the
        # server loop is pinned by the context it owns), so a neutered
        # admission leaves core 1 idle while the output stays green.
        r = run("cores_https_placed_2",
                ["--cores", "2", "--log-level", "info",
                 str(SCRIPT_DIR / "cores_https_placed.velo")]
                + _tls_fixture_args(), secs=300)
        if r is not None:
            m = re.search(r"core 1 ran (\d+) task slices", r.stderr)
            ok = (r.returncode == 0 and r.stdout == CORES_HTTPS_PLACED_WANT
                  and m is not None and int(m.group(1)) > 0)
            verdict("cores_https_placed_2", ok,
                    f"rc={r.returncode} stdout={r.stdout!r} "
                    f"core-1 line: {m.group(0) if m else 'missing'}")
        else:
            failures += 1
    # CANCELLATION ACROSS CORES (gitea #447 S2): tests/system/scripts/
    # cores_deadline.velo — sixteen placed sleepers (5 s each) under a
    # `with Domain(300ms)`, then sixteen under a `d.cancel()`: both blocks
    # close in well under the sleeps only if the cancel reached every core
    # (velo_task_signal + the per-scheduler wake, and the bus-refused retry).
    deadline = str(SCRIPT_DIR / "cores_deadline.velo")
    for name, cores in (("cores_deadline_1", "1"), ("cores_deadline_4", "4")):
        r = run(name, ["--quiet", "--cores", cores, deadline], secs=120)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_DEADLINE_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1

    # THE CHANNEL ACROSS CORES (gitea #447 S3): tests/system/scripts/
    # cores_chan.velo — placed SENDERS on every core into channels the owner
    # on core 0 drains (the spinlocked ring and its remote wake, the by-ref
    # envelope path, a bounded channel's per-home send waiters, a close from
    # another core, a contained fault, a deadline and a `d.cancel()` reaching
    # senders parked on a full channel); the same seven lines at every N.
    chan = str(SCRIPT_DIR / "cores_chan.velo")
    for name, cores in (("cores_chan_1", "1"), ("cores_chan_2", "2"),
                        ("cores_chan_4", "4"), ("cores_chan_8", "8")):
        r = run(name, ["--quiet", "--cores", cores, chan], secs=300)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_CHAN_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    # The S3 discrimination line (review-required: every checksum above
    # stays green with placement silently off): at --cores 2 the senders
    # ran on core 1.
    r = run("cores_chan_placed_2",
            ["--cores", "2", "--log-level", "info", chan], secs=300)
    if r is not None:
        m = re.search(r"core 1 ran (\d+) task slices", r.stderr)
        ok = (r.returncode == 0 and r.stdout == CORES_CHAN_WANT
              and m is not None and int(m.group(1)) > 0)
        verdict("cores_chan_placed_2", ok,
                f"rc={r.returncode} stdout={r.stdout!r} "
                f"core-1 line: {m.group(0) if m else 'missing'}")
    else:
        failures += 1
    # The bounded channel under contention from several cores (the review's
    # TSan probe shape): the slot reservation keeps `len` within the cap and
    # the wake claim keeps one fulfil per waiter future.
    race = str(SCRIPT_DIR / "cores_chan_race.velo")
    for name, cores in (("cores_chan_race_4", "4"),
                        ("cores_chan_race_8", "8")):
        r = run(name, ["--quiet", "--cores", cores, race], secs=300)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_CHAN_RACE_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    # REQUEST CHANNELS across cores (gitea #447 S3 x #207 S1): sixteen placed
    # askers on a bounded Chan[int, int] against one resource pinned on core
    # 0 — every ask reserves its slot, parks on its reply future on its own
    # core, and the reply's cross-core fulfil wakes it; the checksum is the
    # sum of 400 replies, and the resource's count of recvs that found the
    # cap exceeded must read 0 (the reservation's teeth).
    askp = str(SCRIPT_DIR / "cores_chan_ask.velo")
    for name, cores in (("cores_chan_ask_4", "4"), ("cores_chan_ask_8", "8")):
        r = run(name, ["--quiet", "--cores", cores, askp], secs=300)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_CHAN_ASK_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    deadp = str(SCRIPT_DIR / "cores_deadlock.velo")
    for name, cores in (("cores_deadlock_1", "1"), ("cores_deadlock_2", "2"),
                        ("cores_deadlock_4", "4")):
        r = run(name, ["--quiet", "--cores", cores, deadp], secs=120)
        if r is not None:
            ok = (r.returncode == 1 and r.stdout == "" and
                  CORES_DEADLOCK_LINE in r.stderr.splitlines())
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    finp = str(SCRIPT_DIR / "cores_deadlock_finalize.velo")
    for name, cores in (("cores_deadlock_finalize_1", "1"),
                        ("cores_deadlock_finalize_2", "2"),
                        ("cores_deadlock_finalize_4", "4")):
        r = run(name, ["--quiet", "--cores", cores, finp], secs=120)
        if r is not None:
            ok = (r.returncode == 1 and
                  r.stdout == CORES_DEADLOCK_FINALIZE_WANT and
                  CORES_DEADLOCK_LINE in r.stderr.splitlines())
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    # The VM twin of the native row below (gitea #705): the VM evaluates the
    # arguments, faults, and never spawns -- no "child ran", exit 1.
    argfp = str(SCRIPT_DIR / "cores_spawn_arg_fault.velo")
    r = run("cores_spawn_arg_fault_4", ["--quiet", "--cores", "4", argfp],
            secs=120)
    if r is not None:
        ok = r.returncode == 1 and r.stdout == ""
        verdict("cores_spawn_arg_fault_4", ok,
                f"rc={r.returncode} stdout={r.stdout!r} "
                f"stderr={r.stderr.strip()[-300:]!r}")
    else:
        failures += 1
    closep = str(SCRIPT_DIR / "cores_chan_ask_close.velo")
    for name, cores in (("cores_chan_ask_close_1", "1"),
                        ("cores_chan_ask_close_4", "4"),
                        ("cores_chan_ask_close_8", "8")):
        r = run(name, ["--quiet", "--cores", cores, closep], secs=300)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_CHAN_ASK_CLOSE_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    returnp = str(SCRIPT_DIR / "cores_chan_ask_return.velo")
    for name, cores in (("cores_chan_ask_return_1", "1"),
                        ("cores_chan_ask_return_4", "4"),
                        ("cores_chan_ask_return_8", "8")):
        r = run(name, ["--quiet", "--cores", cores, returnp], secs=300)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_CHAN_ASK_RETURN_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1
    exactp = str(SCRIPT_DIR / "cores_chan_ask_exact.velo")
    for name, cores in (("cores_chan_ask_exact_1", "1"),
                        ("cores_chan_ask_exact_4", "4"),
                        ("cores_chan_ask_exact_8", "8")):
        r = run(name, ["--quiet", "--cores", cores, exactp], secs=300)
        if r is not None:
            ok = r.returncode == 0 and r.stdout == CORES_CHAN_ASK_EXACT_WANT
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")
        else:
            failures += 1

    # --dap forces one core and says so (the --debug row's twin); EOF on
    # the protocol stream ends the server cleanly (0). --dap is POSIX-only
    # (docs/windows-networking-design.md: "--dap stays POSIX"), so the row
    # skips on the Windows target like its --debug twin.
    if common.TARGET_WINDOWS:
        print("⏭️  SKIP: cores_dap_forces_1 (--dap is POSIX-only here)")
    else:
        r = run("cores_dap_forces_1",
                ["--quiet", "--cores", "4", "--dap", pfor], stdin_text="")
        if r is None:
            failures += 1
        else:
            ok = (r.returncode == 0 and
                  "velo: --dap runs the program on one core "
                  "(--cores 4 ignored)" in r.stderr)
            verdict("cores_dap_forces_1", ok,
                    f"rc={r.returncode} stderr tail: {r.stderr[-300:]}")

    # --debug forces one core and says so; EOF on stdin is the debugger's
    # quit, after which the driver reports the program did not finish (1).
    if common.TARGET_WINDOWS:
        print("⏭️  SKIP: cores_debug_forces_1 (the --debug REPL rows are "
              "POSIX-only here)")
    else:
        r = run("cores_debug_forces_1",
                ["--quiet", "--cores", "4", "--debug", pfor], stdin_text="")
        if r is None:
            failures += 1
        else:
            ok = (r.returncode == 1 and
                  "velo: --debug runs the program on one core (--cores 4 "
                  "ignored)" in r.stderr)
            verdict("cores_debug_forces_1", ok,
                    f"rc={r.returncode} stderr tail: {r.stderr[-300:]}")

    # Two statements, not `failures += f()`: the call's own verdicts bump
    # `failures` through the closure, and `+=` would have read the old value
    # BEFORE the call and written it back over them (measured: a failing
    # native row reported "0 failed").
    lost = _run_cores_native_tests(binary_path, cc, include, libs, verdict,
                                   have_tls)
    failures += lost
    print(f"\n📊 --cores Test Summary: {failures} failed.")
    return 1 if failures else 0


def _blackhole_listener():
    """A loopback listener whose accept queue is full, so further SYNs vanish:
    a silent peer no routing table can spoil. Returns (port, every socket to
    keep open), or None where the kernel will not behave that way."""
    import select
    import socket
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.bind(("127.0.0.1", 0))
    srv.listen(0)
    port = srv.getsockname()[1]
    keep = [srv]
    for _ in range(8):
        c = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        c.setblocking(False)
        keep.append(c)
        c.connect_ex(("127.0.0.1", port))
        if not select.select([], [c], [], 0.2)[1]:
            return port, keep  # this SYN got no answer: the queue is full
    for k in keep:
        k.close()
    return None


# Peak RSS growth a refused dial may add, per dial: what the loop itself mints
# (the IoError and its path, 60-90 bytes measured) sits below it, a Socket left
# in the pool (170-190 measured) above it.
CONNECT_FAILLOOP_BYTES_PER_DIAL = 130


def _connect_failloop_rows(binary_path, cc, include, lib_files, driver, cflags,
                           tmp):
    """A retry loop of refused dials must leave no Socket behind in the pool:
    the growth in peak memory between two loop sizes, on each backend."""
    src = SCRIPT_DIR / "cores_connect_failloop.velo"
    cmds = [("vm", [str(binary_path), "--quiet", str(src)])]
    if cc and include and lib_files:
        emit = run_capped([str(binary_path), "--emit-c", str(src)],
                          **TEXT_UTF8, timeout=t(30), **_mem_capped())
        cfile = tmp / "failloop.c"
        cfile.write_text(emit.stdout + "\n" + driver)
        exe = tmp / "failloop"
        comp = run_capped(
            _caged([cc] + cflags + ["-I", include, str(cfile)] + lib_files
                   + ["-lm", "-lpthread"] + ["-o", str(exe)]),
            **TEXT_UTF8, timeout=t(120), **_mem_capped())
        if emit.returncode != 0 or comp.returncode != 0:
            print("❌ FAIL: connect_park_failloop_native build: "
                  f"{emit.stderr[-200:]} {comp.stderr[-300:]}")
            return 1
        cmds.append(("native", [str(exe)]))
    lost = 0
    small, large = 20000, 220000
    for tag, cmd in cmds:
        got = []
        for n in (small, large):
            env = dict(os.environ, LOOPS=str(n), VELO_CORES="1")
            try:
                r = run_capped(_caged(cmd), env=env, cwd=tmp, timeout=t(60),
                               **TEXT_UTF8, **_mem_capped())
                got.append(int(r.stdout.split()[0]) if r.returncode == 0
                           else None)
            except (subprocess.TimeoutExpired, IndexError, ValueError):
                got.append(None)
        name = f"connect_park_failloop_{tag}"
        print(f"   {name}: peak {got} KiB")
        if None in got or min(got) <= 0:
            print(f"❌ FAIL: {name}: no peak to compare")
            lost += 1
            continue
        per = (got[1] - got[0]) * 1024 / (large - small)
        if per <= CONNECT_FAILLOOP_BYTES_PER_DIAL:
            print(f"✅ PASS: {name} ({per:.0f} bytes per dial)")
        else:
            print(f"❌ FAIL: {name}: {per:.0f} bytes per dial")
            lost += 1
    return lost


def run_connect_park_tests(binary_path, cc, include, libs):
    """The parking `connect` under load (gitea #922), VM and native: more
    clients than the backlog on few schedulers, a silent peer's deadline with
    other tasks running, and cancel during connect. Each failure mode here is a
    hang or the wrong order, so each row has a short clock. POSIX: the
    blackhole relies on Linux dropping SYNs at a full queue."""
    failed = 0
    if common.TARGET_WINDOWS or sys.platform != "linux":
        print("⏭️  SKIP: connect_park (the blackhole is Linux behaviour)")
        return 0
    hole = _blackhole_listener()
    if hole is None:
        print("⏭️  SKIP: connect_park (no full-queue blackhole here)")
        return 0
    port, keep = hole
    rows = [
        ("flood", "cores_connect_flood", "2",
         {"VELO_TCP_BACKLOG": "8"}, 60, ["32", "0"]),
        ("silent", "cores_connect_silent", "1",
         {"BLACKHOLE_PORT": str(port)}, 30,
         ["ticker", "dial 127.0.0.1 1508", "0"]),
        ("cancel", "cores_connect_cancel", "2",
         {"BLACKHOLE_PORT": str(port)}, 30,
         ["unwound", "unwound", "unwound", "done", "0"]),
        ("clients", "cores_connect_clients", "2",
         {"BLACKHOLE_PORT": str(port)}, 30, ["4", "1508", "0"]),
    ]
    lib_files = [p for p in (libs or "").split(";") if p]
    driver = CODEGEN_DRIVER.read_text()
    cflags = _load_codegen_cflags()
    have_native = bool(cc and include and lib_files)
    with tempfile.TemporaryDirectory() as tmp:
        for name, prog, cores, extra, secs, want in rows:
            src = SCRIPT_DIR / f"{prog}.velo"
            env = dict(os.environ)
            env.update(extra)
            env["VELO_CORES"] = cores
            # The VM prints no result line: main's status is its exit code.
            runs = [(f"connect_park_{name}_vm",
                     [str(binary_path), "--quiet", "--cores", cores, str(src)],
                     want[:-1])]
            if have_native:
                emit = run_capped([str(binary_path), "--emit-c", str(src)],
                                  **TEXT_UTF8, timeout=t(30), **_mem_capped())
                if emit.returncode != 0:
                    print(f"❌ FAIL: connect_park_{name}_native emit: "
                          f"{emit.stderr.strip()[:300]}")
                    failed += 1
                    continue
                cfile = Path(tmp) / f"{prog}.c"
                cfile.write_text(emit.stdout + "\n" + driver)
                exe = Path(tmp) / prog
                comp = run_capped(
                    _caged([cc] + cflags + ["-I", include, str(cfile)]
                           + lib_files + ["-lm", "-lpthread"]
                           + _extern_link_libs(binary_path, src)
                           + ["-o", str(exe)]),
                    **TEXT_UTF8, timeout=t(120), **_mem_capped())
                if comp.returncode != 0:
                    print(f"❌ FAIL: connect_park_{name}_native compile: "
                          f"{comp.stderr.strip()[:500]}")
                    failed += 1
                    continue
                runs.append((f"connect_park_{name}_native", [str(exe)], want))
            for rname, cmd, expect in runs:
                try:
                    r = run_capped(_caged(cmd), env=env, timeout=t(secs),
                                   cwd=tmp, **TEXT_UTF8, **_mem_capped())
                except subprocess.TimeoutExpired:
                    print(f"❌ FAIL: {rname} ({timeout_note(secs)}): a hang")
                    failed += 1
                    continue
                ok = r.returncode == 0 and r.stdout.splitlines() == expect
                if ok:
                    print(f"✅ PASS: {rname}")
                else:
                    print(f"❌ FAIL: {rname}: rc={r.returncode} "
                          f"stdout={r.stdout!r} want={expect!r} "
                          f"stderr tail: {r.stderr[-300:]}")
                    failed += 1
        if have_native:
            # An emitted program has no --file-root flag, so a constructor
            # stands in for the CLI's call.
            src = SCRIPT_DIR / "cores_connect_denied.velo"
            emit = run_capped([str(binary_path), "--emit-c", str(src)],
                              **TEXT_UTF8, timeout=t(30), **_mem_capped())
            cfile = Path(tmp) / "denied.c"
            cfile.write_text(
                '#include "velo/file.h"\n' + emit.stdout + "\n" + driver
                + '\n__attribute__((constructor)) static void\n'
                  'velo_test_root(void)\n{\n'
                  '    (void)velo_file_set_root(".");\n}\n')
            exe = Path(tmp) / "denied"
            comp = run_capped(
                _caged([cc] + cflags + ["-I", include, str(cfile)] + lib_files
                       + ["-lm", "-lpthread", "-o", str(exe)]),
                **TEXT_UTF8, timeout=t(120), **_mem_capped())
            r = (run_capped(_caged([str(exe)]), timeout=t(30), cwd=tmp,
                            **TEXT_UTF8, **_mem_capped())
                 if comp.returncode == 0 else None)
            if r is not None and r.stdout.splitlines() == [
                    "../outside.sock 1402", "0"]:
                print("✅ PASS: connect_park_file_root_native")
            else:
                print("❌ FAIL: connect_park_file_root_native: "
                      f"{comp.stderr[-300:]} {r and r.stdout!r}")
                failed += 1
        r = run_capped(_caged([str(binary_path), "--quiet", "--file-root", tmp,
                               str(SCRIPT_DIR / "cores_connect_denied.velo")]),
                       timeout=t(30), cwd=tmp, **TEXT_UTF8, **_mem_capped())
        if r.stdout.splitlines() == ["../outside.sock 1402"]:
            print("✅ PASS: connect_park_file_root_vm")
        else:
            print(f"❌ FAIL: connect_park_file_root_vm: rc={r.returncode} "
                  f"stdout={r.stdout!r} stderr tail: {r.stderr[-300:]}")
            failed += 1
        failed += _connect_failloop_rows(binary_path, cc, include, lib_files,
                                         driver, cflags, Path(tmp))
    for k in keep:
        k.close()
    print(f"📊 connect_park Summary: {failed} failed.")
    return failed


def _first_lines_before_exit(proc, want, secs):
    """What @p proc writes to its stdout pipe: bytes are read until @p want
    has arrived (None: until end of file) or @p secs pass, at most 4 KiB, so a
    line still in the writer's buffer reads as a short answer, never a hang."""
    got = b""
    deadline = time.monotonic() + secs
    while (want is None or not got.startswith(want)) and len(got) < 4096:
        left = deadline - time.monotonic()
        if left <= 0 or not select.select([proc.stdout], [], [], left)[0]:
            break
        chunk = os.read(proc.stdout.fileno(), 4096 - len(got))
        if not chunk:
            break
        got += chunk
    return got


def run_print_flush_tests(binary_path, cc, include, libs):
    """`print(..., flush=True)` on a pipe, VM and native (gitea #1055): the
    reader must see each flushed line while the writer still runs. The writer
    waits on stdin for an answer after each line, so an unflushed line is a
    read that times out here, not a line that turns up at exit, and each
    line's flush (the stdout slot, then a File) is pinned on its own. POSIX:
    select() on a pipe."""
    if common.TARGET_WINDOWS:
        print("⏭️  SKIP: print_flush (select() on a pipe is POSIX)")
        return 0
    src = SCRIPT_DIR / "print_flush_pipe.velo"
    want = (b"ready\n", b"ready again\n")
    failed = 0
    lib_files = [p for p in (libs or "").split(";") if p]
    with tempfile.TemporaryDirectory() as tmp:
        runs = [("print_flush_pipe_vm",
                 [str(binary_path), "--quiet", str(src)])]
        if cc and include and lib_files:
            emit = run_capped([str(binary_path), "--emit-c", str(src)],
                              **TEXT_UTF8, timeout=t(30), **_mem_capped())
            cfile = Path(tmp) / "print_flush_pipe.c"
            cfile.write_text(emit.stdout + "\n" + CODEGEN_DRIVER.read_text())
            exe = Path(tmp) / "print_flush_pipe"
            comp = run_capped(
                _caged([cc] + _load_codegen_cflags() + ["-I", include,
                                                        str(cfile)]
                       + lib_files + ["-lm", "-lpthread", "-o", str(exe)]),
                **TEXT_UTF8, timeout=t(120), **_mem_capped())
            if emit.returncode != 0 or comp.returncode != 0:
                print("❌ FAIL: print_flush_pipe_native build: "
                      f"{emit.stderr[-300:]} {comp.stderr[-500:]}")
                failed += 1
            else:
                runs.append(("print_flush_pipe_native", [str(exe)]))
        for name, cmd in runs:
            proc = subprocess.Popen(_caged(cmd), stdin=subprocess.PIPE,
                                    stdout=subprocess.PIPE,
                                    stderr=subprocess.DEVNULL, cwd=tmp,
                                    **_mem_capped())
            try:
                seen = []
                for line in want:
                    seen.append(_first_lines_before_exit(proc, line, t(20)))
                    if seen[-1] != line:
                        break
                    proc.stdin.write(b"go\n")
                    proc.stdin.flush()
                proc.stdin.close()
                rest = _first_lines_before_exit(proc, None, t(20))
                rc = proc.wait(timeout=t(20))
            except (OSError, subprocess.TimeoutExpired) as exc:
                proc.kill()
                proc.wait()
                print(f"❌ FAIL: {name}: {exc}")
                failed += 1
                continue
            if (tuple(seen) == want and rest.startswith(b"got go go\n")
                    and rc == 0):
                print(f"✅ PASS: {name}")
            else:
                print(f"❌ FAIL: {name}: before each answer {seen!r} "
                      f"(want {want!r}), after {rest!r}, rc={rc}")
                failed += 1
    print(f"📊 print_flush Summary: {failed} failed.")
    return failed


# (script, timed writes to its stdin, expected stdout, runs native too).
_STDIN_STALL_ROWS = (
    ("stdin_stall", ((1.2, b"hello\n"),), b"ticks steady 5\n", True),
    ("stdin_stall_shapes",
     ((1.2, b"one\n"), (0.7, b"b2\n"), (0.7, b"three\n"),
      (0.7, b"x\ny\n"), (0.7, b"")),
     b"ticks steady 4 3 three 2\n", True),
)


def run_stdin_stall_tests(binary_path, cc, include, libs):
    """A task reading a SLOW stdin pipe does not stall a ticker task, VM and
    native (gitea #1297). Reading stdin beside a `spawn` turns the pipe latch
    on, so the read parks; without it the read waits in place and the
    ticker's gap is the whole wait. Each write goes in after its delay (the
    first 1.2 s, then 0.7 s apart), then the pipe closes. The fixture measures
    the ticker's worst gap itself and reports it against a 500 ms bound: a
    loaded host stretches a 50 ms tick by tens of ms, while an unfixed stall
    is a whole delay, so the bound has slack on both sides. POSIX: a Windows
    CRT descriptor cannot park."""
    if common.TARGET_WINDOWS:
        print("⏭️  SKIP: stdin_stall (a Windows stdin read cannot park)")
        return 0
    failed = 0
    lib_files = [p for p in (libs or "").split(";") if p]
    with tempfile.TemporaryDirectory() as tmp:
        for stem, writes, want, native in _STDIN_STALL_ROWS:
            src = SCRIPT_DIR / f"{stem}.velo"
            runs = [(f"{stem}_vm", [str(binary_path), "--quiet", str(src)])]
            if native and cc and include and lib_files:
                emit = run_capped([str(binary_path), "--emit-c", str(src)],
                                  **TEXT_UTF8, timeout=t(30), **_mem_capped())
                cfile = Path(tmp) / f"{stem}.c"
                cfile.write_text(emit.stdout + "\n"
                                 + CODEGEN_DRIVER.read_text())
                exe = Path(tmp) / stem
                comp = run_capped(
                    _caged([cc] + _load_codegen_cflags()
                           + ["-I", include, str(cfile)] + lib_files
                           + ["-lm", "-lpthread", "-o", str(exe)]),
                    **TEXT_UTF8, timeout=t(120), **_mem_capped())
                if emit.returncode != 0 or comp.returncode != 0:
                    print(f"❌ FAIL: {stem}_native build: "
                          f"{emit.stderr[-300:]} {comp.stderr[-500:]}")
                    failed += 1
                else:
                    runs.append((f"{stem}_native", [str(exe)]))
            for name, cmd in runs:
                proc = subprocess.Popen(_caged(cmd), stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE,
                                        stderr=subprocess.DEVNULL, cwd=tmp,
                                        **_mem_capped())
                try:
                    for delay, data in writes:
                        time.sleep(delay)
                        proc.stdin.write(data)
                        proc.stdin.flush()
                    proc.stdin.close()
                    out = _first_lines_before_exit(proc, None, t(30))
                    rc = proc.wait(timeout=t(30))
                except (OSError, subprocess.TimeoutExpired) as exc:
                    proc.kill()
                    proc.wait()
                    print(f"❌ FAIL: {name}: {exc}")
                    failed += 1
                    continue
                # The native driver prints main's result after the program's
                # own output.
                if out.startswith(want) and rc == 0:
                    print(f"✅ PASS: {name}")
                else:
                    print(f"❌ FAIL: {name}: stdout {out!r}, rc={rc}")
                    failed += 1
    print(f"📊 stdin_stall Summary: {failed} failed.")
    return failed


def _run_cores_native_tests(binary_path, cc, include, libs, verdict,
                            have_tls=True):
    """The native half of the `cores` group (gitea #447 S1n): emit, compile
    with the codegen-parity flags, run with VELO_CORES. Returns the number
    of failed rows; SKIPS visibly without a compiler + libs (or on Windows,
    where the parity suite skips too). @p verdict counts its own failures
    in the caller, so this returns only the rows it could not even run."""
    if common.TARGET_WINDOWS or not cc or not include or not libs:
        print("⏭️  SKIP: the native --cores rows (need a C compiler + the "
              "velo libs; POSIX-only like the codegen-parity suite)")
        return 0
    lost = 0
    lib_files = [p for p in libs.split(";") if p]
    driver = CODEGEN_DRIVER.read_text()
    codegen_cflags = _load_codegen_cflags()
    with tempfile.TemporaryDirectory() as tmp:
        exes = {}
        for prog in ("cores_pfor", "cores_par_comp", "cores_par_comp_fault",
                     "cores_par_comp_fault_lit",
                     "cores_par_comp_blocks", "cores_par_list",
                     "cores_pfor_burst", "cores_pfor_print",
                     "cores_pfor_cwd", "cores_http", "cores_http_loops",
                     "http_stats", "cores_deadline",
                     "cores_chan", "cores_chan_race", "cores_chan_ask",
                     "cores_chan_ask_close", "cores_chan_ask_return",
                     "cores_chan_ask_exact",
                     "cores_deadlock", "cores_deadlock_finalize",
                     "cores_spawn_arg_fault",
                     "cores_https", "cores_https_placed", "cores_listen_fail",
                     "shared_counter", "html_cached"):
            if prog in ("cores_https", "cores_https_placed") and not have_tls:
                print("⏭️  SKIP: cores_native_https_* (no TLS backend)")
                continue
            src = ((EXAMPLES_DIR if prog in ("http_stats", "shared_counter",
                                         "html_cached")
                    else SCRIPT_DIR) / f"{prog}.velo")
            emit = run_capped([str(binary_path), "--emit-c", str(src)],
                                  **TEXT_UTF8,
                                  timeout=t(30), **_mem_capped())
            if emit.returncode != 0:
                verdict(f"cores_native_build_{prog}", False,
                        f"emit failed: {emit.stderr.strip()[:300]}")
                continue
            cfile = Path(tmp) / f"{prog}.c"
            cfile.write_text(emit.stdout + "\n" + driver)
            exe = Path(tmp) / prog
            comp = run_capped(
                _caged([cc] + codegen_cflags + ["-I", include, str(cfile)]
                       + lib_files + ["-lm", "-lpthread"]
                       + _extern_link_libs(binary_path, src)
                       + ["-o", str(exe)]),
                **TEXT_UTF8, timeout=t(120),
                **_mem_capped())
            if comp.returncode != 0:
                verdict(f"cores_native_build_{prog}", False,
                        f"generated C did not compile: "
                        f"{comp.stderr.strip()[:800]}")
                continue
            exes[prog] = str(exe)

        def run_native(name, prog, cores, env_extra=None, secs=120,
                       args=(), prefix=()):
            env = dict(os.environ)
            env["VELO_CORES"] = cores
            if env_extra:
                env.update(env_extra)
            try:
                return run_capped(_caged(list(prefix) + [exes[prog]]
                                         + list(args)),
                                      env=env,
                                      timeout=t(secs), cwd=tmp, **TEXT_UTF8,
                                      **_mem_capped())
            except subprocess.TimeoutExpired:
                print(f"❌ {name} ({timeout_note(secs)}) -- a lost completion "
                      "or a hung join")
                return None

        def first_line(r):
            lines = r.stdout.splitlines()
            return lines[0] if lines else ""

        # The checksum at every core count — the driver prints main's
        # result (0) after the program's own line.
        rows = [("cores_native_pfor_1", "cores_pfor", "1", CORES_PFOR_WANT),
                ("cores_native_pfor_2", "cores_pfor", "2", CORES_PFOR_WANT),
                ("cores_native_pfor_4", "cores_pfor", "4", CORES_PFOR_WANT),
                ("cores_native_pfor_8", "cores_pfor", "8", CORES_PFOR_WANT),
                ("cores_native_burst_8", "cores_pfor_burst", "8",
                 CORES_BURST_WANT),
                ("cores_native_cwd_4", "cores_pfor_cwd", "4", "64"),
                ("cores_native_par_comp_1", "cores_par_comp", "1",
                 CORES_PFOR_WANT),
                ("cores_native_par_comp_8", "cores_par_comp", "8",
                 CORES_PFOR_WANT)]
        for name, prog, cores, want in rows:
            if prog not in exes:
                continue  # its build row already failed
            r = run_native(name, prog, cores)
            if r is None:
                lost += 1
                continue
            ok = (r.returncode == 0 and
                  r.stdout.splitlines() == [want, "0"])
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr tail: {r.stderr[-300:]}")

        # A parallel comprehension's helper dispatched on core 1, natively.
        if "cores_par_comp" in exes:
            r = run_native("cores_native_par_comp_helper_2", "cores_par_comp",
                           "2", env_extra={"VELO_SCHEDSTATS": "1"})
            if r is None:
                lost += 1
            else:
                ran = re.findall(r"VELO_SCHEDSTATS sched=(\d+) kind=slice "
                                 r"n=(\d+)", r.stderr)
                busy = {int(c) for c, n in ran if int(n) > 0}
                ok = (r.returncode == 0 and
                      first_line(r) == CORES_PFOR_WANT and busy == {0, 1})
                verdict("cores_native_par_comp_helper_2", ok,
                        f"rc={r.returncode} stdout={r.stdout!r} ran={ran}")

        # Comprehensions over containers and into a List, natively.
        if "cores_par_list" in exes:
            for cores in ("1", "8"):
                name = f"cores_native_par_list_{cores}"
                r = run_native(name, "cores_par_list", cores)
                if r is None:
                    lost += 1
                    continue
                ok = (r.returncode == 0 and
                      r.stdout.splitlines() == CORES_PAR_LIST_WANT + ["0"])
                verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                                  f"stderr tail: {r.stderr[-300:]}")

        # Every block context fanned out, natively (the driver prints main's
        # result after the program's lines).
        if "cores_par_comp_blocks" in exes:
            for cores in ("1", "8"):
                name = f"cores_native_par_comp_blocks_{cores}"
                r = run_native(name, "cores_par_comp_blocks", cores)
                if r is None:
                    lost += 1
                    continue
                ok = (r.returncode == 0 and
                      r.stdout.splitlines() == CORES_PAR_BLOCKS_WANT + ["0"])
                verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                                  f"stderr tail: {r.stderr[-300:]}")

        # The lowest-index fault of a parallel comprehension, natively.
        if "cores_par_comp_fault" in exes:
            for cores in ("1", "4", "8"):
                name = f"cores_native_par_comp_fault_{cores}"
                r = run_native(name, "cores_par_comp_fault", cores)
                if r is None:
                    lost += 1
                    continue
                ok = (r.returncode != 0 and r.stdout == "" and re.search(
                    r"cores_par_comp_fault\.velo:16:9: runtime error: "
                    r"bad 400$", r.stderr.strip()) is not None)
                verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                                  f"stderr tail: {r.stderr[-300:]}")

        if "cores_par_comp_fault_lit" in exes:
            for cores in ("1", "4", "8"):
                name = f"cores_native_par_comp_fault_lit_{cores}"
                r = run_native(name, "cores_par_comp_fault_lit", cores)
                if r is None:
                    lost += 1
                    continue
                ok = (r.returncode != 0 and r.stdout == "" and re.search(
                    r"cores_par_comp_fault_lit\.velo:19:9: runtime error: "
                    r"early$", r.stderr.strip()) is not None)
                verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                                  f"stderr tail: {r.stderr[-300:]}")

        # Print atomicity, natively: the 3200 intact lines, the count and
        # the driver's result line, in any order.
        if "cores_pfor_print" in exes:
            r = run_native("cores_native_print_4", "cores_pfor_print", "4")
            if r is None:
                lost += 1
            else:
                text = ("the quick brown fox jumps over the lazy dog and "
                        "keeps running until the line is long enough to "
                        "tear end")
                want = sorted([f"child {i} line {k} {text}"
                               for i in range(64) for k in range(50)]
                              + ["64", "0"])
                lines = r.stdout.splitlines()
                ok = r.returncode == 0 and sorted(lines) == want
                verdict("cores_native_print_4", ok,
                        f"rc={r.returncode} lines={len(lines)} stderr tail: "
                        f"{r.stderr[-300:]}")

        # THE HTTP SERVER, THE CANCELS AND THE CHANNEL, NATIVELY (gitea #447
        # S2/S3): the same programs as the VM rows above; the native stdout
        # is the program's lines plus the driver's result line ("0").
        for name, prog, cores, want in (
                ("cores_native_http_1", "cores_http", "1", CORES_HTTP_WANT),
                ("cores_native_http_4", "cores_http", "4", CORES_HTTP_WANT),
                ("cores_native_http_stats_1", "http_stats", "1",
                 CORES_HTTP_STATS_WANT),
                ("cores_native_http_stats_4", "http_stats", "4",
                 CORES_HTTP_STATS_WANT),
                ("cores_native_http_stats_8", "http_stats", "8",
                 CORES_HTTP_STATS_WANT),
                ("cores_native_html_cached_1", "html_cached", "1",
                 CORES_HTML_CACHED_WANT),
                ("cores_native_html_cached_4", "html_cached", "4",
                 CORES_HTML_CACHED_WANT),
                ("cores_native_http_loops_4", "cores_http_loops", "4",
                 CORES_HTTP_LOOPS_WANT),
                ("cores_native_deadline_4", "cores_deadline", "4",
                 CORES_DEADLINE_WANT),
                ("cores_native_chan_1", "cores_chan", "1", CORES_CHAN_WANT),
                ("cores_native_chan_4", "cores_chan", "4", CORES_CHAN_WANT),
                ("cores_native_chan_8", "cores_chan", "8", CORES_CHAN_WANT),
                ("cores_native_chan_race_8", "cores_chan_race", "8",
                 CORES_CHAN_RACE_WANT),
                ("cores_native_chan_ask_8", "cores_chan_ask", "8",
                 CORES_CHAN_ASK_WANT),
                ("cores_native_chan_ask_close_4", "cores_chan_ask_close", "4",
                 CORES_CHAN_ASK_CLOSE_WANT),
                ("cores_native_chan_ask_close_8", "cores_chan_ask_close", "8",
                 CORES_CHAN_ASK_CLOSE_WANT),
                ("cores_native_chan_ask_return_4", "cores_chan_ask_return",
                 "4", CORES_CHAN_ASK_RETURN_WANT),
                ("cores_native_chan_ask_return_8", "cores_chan_ask_return",
                 "8", CORES_CHAN_ASK_RETURN_WANT),
                ("cores_native_chan_ask_exact_4", "cores_chan_ask_exact",
                 "4", CORES_CHAN_ASK_EXACT_WANT),
                ("cores_native_chan_ask_exact_8", "cores_chan_ask_exact",
                 "8", CORES_CHAN_ASK_EXACT_WANT),
                ("cores_native_https_1", "cores_https", "1",
                 CORES_HTTPS_WANT),
                ("cores_native_https_4", "cores_https", "4",
                 CORES_HTTPS_WANT)):
            if prog not in exes:
                continue
            r = run_native(name, prog, cores, secs=300,
                           args=(_tls_fixture_args()
                                 if prog == "cores_https" else ()))
            if r is None:
                lost += 1
                continue
            ok = r.returncode == 0 and r.stdout == want + "0\n"
            verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                              f"stderr={r.stderr.strip()[-300:]!r}")

        # The degraded IO poll and the failed listen, natively (gitea #501):
        # the VM rows' programs and expectations, plus the driver's "0".
        if "cores_http" in exes:
            r = run_native("cores_native_http_nowake_4", "cores_http", "4",
                           env_extra={"VELO_IO_WAKEUP_FORCE_FAIL": "1"},
                           secs=300)
            if r is None:
                lost += 1
            else:
                # No stderr check: a native program logs from warning up (the
                # VM row above proves the seam fires — the same core code).
                ok = (r.returncode == 0 and
                      r.stdout == CORES_HTTP_WANT + "0\n")
                verdict("cores_native_http_nowake_4", ok,
                        f"rc={r.returncode} stdout={r.stdout!r} "
                        f"stderr={r.stderr.strip()[-300:]!r}")
        if "cores_listen_fail" in exes:
            r = run_native("cores_native_listen_fail_4", "cores_listen_fail",
                           "4")
            if r is None:
                lost += 1
            else:
                ok = (r.returncode == 0 and
                      r.stdout == CORES_LISTEN_FAIL_WANT + "0\n")
                verdict("cores_native_listen_fail_4", ok,
                        f"rc={r.returncode} stdout={r.stdout!r} "
                        f"stderr={r.stderr.strip()[-300:]!r}")

        # A faulting spawn ARGUMENT never starts a placed child (gitea #705):
        # the fault latch is checked before the enqueue, so the child's
        # first-run print is NEVER seen. Run repeatedly -- the old edge (after
        # the enqueue) lost this race only now and then.
        if "cores_spawn_arg_fault" in exes:
            bad = None
            for k in range(60):
                r = run_native("cores_native_spawn_arg_fault_4",
                               "cores_spawn_arg_fault", "4")
                if r is None:
                    lost += 1
                    bad = False
                    break
                if r.returncode != 1 or r.stdout != "":
                    bad = (f"run {k}: rc={r.returncode} stdout={r.stdout!r} "
                           f"stderr={r.stderr.strip()[-300:]!r}")
                    break
            if bad is not False:
                verdict("cores_native_spawn_arg_fault_4", bad is None,
                        bad or "")

        # The deadlock report, natively (gitea #482): velo_cg_run_task
        # prints the VM's exact line and the driver exits 1 with no result.
        if "cores_deadlock" in exes:
            for name, cores in (("cores_native_deadlock_1", "1"),
                                ("cores_native_deadlock_2", "2"),
                                ("cores_native_deadlock_4", "4")):
                r = run_native(name, "cores_deadlock", cores)
                if r is None:
                    lost += 1
                    continue
                ok = (r.returncode == 1 and r.stdout == "" and
                      CORES_DEADLOCK_LINE in r.stderr.splitlines())
                verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                                  f"stderr={r.stderr.strip()[-300:]!r}")
        # Finalized at every core count, natively: the parked feeders'
        # defers run on their own cores, then main's.
        if "cores_deadlock_finalize" in exes:
            for name, cores in (("cores_native_deadlock_finalize_1", "1"),
                                ("cores_native_deadlock_finalize_2", "2"),
                                ("cores_native_deadlock_finalize_4", "4")):
                r = run_native(name, "cores_deadlock_finalize", cores)
                if r is None:
                    lost += 1
                    continue
                ok = (r.returncode == 1 and
                      r.stdout == CORES_DEADLOCK_FINALIZE_WANT and
                      CORES_DEADLOCK_LINE in r.stderr.splitlines())
                verdict(name, ok, f"rc={r.returncode} stdout={r.stdout!r} "
                                  f"stderr={r.stderr.strip()[-300:]!r}")

        # The #460 discrimination line, natively: only the placed TLS
        # handlers can make core 1 dispatch in cores_https_placed.
        if "cores_https_placed" in exes:
            r = run_native("cores_native_https_placed_2", "cores_https_placed",
                           "2", env_extra={"VELO_SCHEDSTATS": "1"}, secs=300,
                           args=_tls_fixture_args())
            if r is None:
                lost += 1
            else:
                ran = re.findall(r"VELO_SCHEDSTATS sched=(\d+) kind=slice "
                                 r"n=(\d+)", r.stderr)
                busy = {int(c) for c, n in ran if int(n) > 0}
                # The driver prints main's result (0) after the program's
                # own line, as for every native row.
                ok = (r.returncode == 0 and
                      first_line(r) == CORES_HTTPS_PLACED_WANT.strip() and
                      busy == {0, 1})
                verdict("cores_native_https_placed_2", ok,
                        f"rc={r.returncode} stdout={r.stdout!r} ran={ran} "
                        f"stderr tail: {r.stderr[-300:]}")

        # The discrimination line, natively: VELO_SCHEDSTATS prints one
        # `sched=<k> kind=slice n=<count>` line per scheduler at exit, and
        # BOTH cores must have dispatched at VELO_CORES=2.
        if "cores_pfor" in exes:
            r = run_native("cores_native_placed_2", "cores_pfor", "2",
                           env_extra={"VELO_SCHEDSTATS": "1"})
            if r is None:
                lost += 1
            else:
                ran = re.findall(r"VELO_SCHEDSTATS sched=(\d+) kind=slice "
                                 r"n=(\d+)", r.stderr)
                busy = {int(c) for c, n in ran if int(n) > 0}
                ok = (r.returncode == 0 and
                      first_line(r) == CORES_PFOR_WANT and busy == {0, 1})
                verdict("cores_native_placed_2", ok,
                        f"rc={r.returncode} ran={ran} stderr tail: "
                        f"{r.stderr[-300:]}")

        # An emitted binary reads VELO_PTRIE_RESERVE_GB itself (the heap
        # does, at its first chunk): a number reserves silently, a value it
        # cannot parse warns once; the answer is the same either way.
        for name, value, warns in (
                ("cores_native_ptrie_reserve_env", "1", 0),
                ("cores_native_ptrie_reserve_env_bad", "1x", 1)):
            if "shared_counter" not in exes:
                break
            if warns and not common.HAVE_PTRIE_HEAP:
                print(f"⏭️  SKIP: {name} (the malloc ptrie pool, "
                      "VELO_PTRIE_HEAP=OFF, never reads the variable)")
                continue
            r = run_native(name, "shared_counter", "4",
                           env_extra={"VELO_PTRIE_RESERVE_GB": value})
            if r is None:
                lost += 1
                continue
            verdict(name,
                    r.returncode == 0 and
                    r.stdout.splitlines() == [SHARED_COUNTER_WANT, "0"] and
                    r.stderr.count(PTRIE_RESERVE_BAD_NOTE) == warns and
                    (warns or "VELO_PTRIE_RESERVE_GB" not in r.stderr),
                    f"rc={r.returncode} stdout={r.stdout!r} "
                    f"stderr tail: {r.stderr[-300:]}")

        # An emitted binary reads the policy from the environment.
        narrow = _one_cpu_prefix()
        if "cores_pfor" in exes and narrow:
            r = run_native("cores_native_cpu_affinity_reaches_boot",
                           "cores_pfor", "2",
                           env_extra={"VELO_CPU_AFFINITY": "compact"},
                           prefix=narrow)
            if r is None:
                lost += 1
            else:
                verdict("cores_native_cpu_affinity_reaches_boot",
                        r.returncode == 0 and
                        first_line(r) == CORES_PFOR_WANT and
                        CPU_AFFINITY_BOOT_NOTE in r.stderr,
                        f"rc={r.returncode} stderr tail: {r.stderr[-300:]}")
        # A list reaches an emitted binary the same way, and a CPU it cannot
        # use ends the run before the program does anything.
        if ("cores_pfor" in exes and not common.TARGET_WINDOWS
                and hasattr(os, "sched_getaffinity")):
            mine = sorted(os.sched_getaffinity(0))
            absent = [c for c in (1023, 1022, 1021) if c not in mine][0]
            r = run_native("cores_native_cpu_affinity_list_unusable",
                           "cores_pfor", "2",
                           env_extra={"VELO_CPU_AFFINITY":
                                      f"{mine[0]},{absent}"})
            if r is None:
                lost += 1
            else:
                verdict("cores_native_cpu_affinity_list_unusable",
                        r.returncode != 0 and r.stdout == "" and
                        f"CPU {absent} is not usable here" in r.stderr,
                        f"rc={r.returncode} stdout={r.stdout!r} "
                        f"stderr tail: {r.stderr[-300:]}")
            r = run_native("cores_native_cpu_affinity_list_short",
                           "cores_pfor", "2",
                           env_extra={"VELO_CPU_AFFINITY": str(mine[0])})
            if r is None:
                lost += 1
            else:
                verdict("cores_native_cpu_affinity_list_short",
                        r.returncode == 0 and
                        first_line(r) == CORES_PFOR_WANT and
                        "2 schedulers but 1 listed CPUs" in r.stderr,
                        f"rc={r.returncode} stderr tail: {r.stderr[-300:]}")
    return lost


# THE LINK-LINE DIALECT of an MSVC-built velo (main_emit.c): link.exe and
# cl arguments. Each GNU row below is the expectation; on an MSVC build it is
# respelled here, so both dialects are pinned from one table. `m` and `c` are
# the CRT, linked implicitly; the import-library names that are not the alias
# are dynlib.c's velo_dynlib_import_lib rows, restated as an expectation.
_MSVC_IMPORT = {"pq": "libpq", "ssl": "libssl", "crypto": "libcrypto"}


def _msvc_spelling(rows):
    out = []
    for r in rows:
        if r.startswith("-Wl,--stack,"):
            out.append("/STACK:" + r[len("-Wl,--stack,"):])
        elif r.startswith("-l"):
            name = r[2:]
            if name not in ("m", "c"):
                out.append(_MSVC_IMPORT.get(name, name) + ".lib")
        elif r.startswith("-L"):
            out.append("/LIBPATH:" + r[2:])
        elif r.startswith("-isystem"):
            out.append("/I" + r[len("-isystem"):])
        else:
            out.append(r)
    return out


def run_link_libs_tests(binary_path, runtime_libs=(), have_tls=True):
    """`velo --link-libs` — the seam four harnesses link emitted C through.

    Pinned here because nothing else can see it fail cleanly: the codegen-parity
    harness swallows every failure from this flag and returns [], so a
    regression would surface as a confusing missing-symbol link error in one
    example, on machines that happen to have sqlite3.

    The contract is five claims, and each row is one of them.

    @p runtime_libs is the RUNTIME's own optional dependency row (DEC-T6-5(a)):
    `-lopenblas` under -DVELO_TENSOR_ACCEL=ON with CBLAS found, empty on a
    default build. Which of openblas/cblas/blas matched is a property of the
    build machine, so the SPELLING comes down from CMake rather than being
    guessed here — but WHETHER the row prints at all is program-derived again
    (the --link-libs REFINEMENT, riding DEC-T6-4-2's own measurement that the
    unconditional row taxed a tensor-free program with a delegate it would
    never call): it appears only for a program whose emitted C actually calls
    into the tensor kernel funnel. Every case below therefore says so itself
    (`wants_runtime`) rather than getting it unconditionally, and it is still
    expected FIRST when it is expected at all — that is where the flag prints
    it.
    """
    runtime_libs = list(runtime_libs)
    _tls_ldir = ["-L" + common.TLS_LIB_DIR] if common.TLS_LIB_DIR else []
    cases = [
        # An ALIAS the program names becomes a -l flag. Tensor-free: no
        # runtime row even on an ON build.
        ("alias", "sqlite3.velo", ["-lsqlite3"], 0, False),
        # …and libm through the `math` module's bindings. Tensor-free too.
        ("math_alias", "math.velo", ["-lm"], 0, False),
        # A program naming NO library prints nothing and still succeeds —
        # "no flags" must not read as an error to a harness.
        ("none", "ack.velo", [], 0, False),
        # `lib="c"` is skipped (every C program links its runtime) and the
        # `m` alias is DEDUPED across several bindings — extern_out.velo
        # names both, twice over.
        ("dedup_and_skip_c", "extern_out.velo", ["-lm"], 0, False),
        # THE REFINEMENT'S OWN POSITIVE CASE: tensor_kernels.velo calls the
        # real kernel methods (`.matmul`/`.relu`/`.sum`, elementwise `+`/`-`/
        # `*` on Array/Tensor) — the only path into tensoraccel.o — so it
        # wants the runtime row where every case above must NOT. No `@extern`
        # of its own, so the row (if any) is the whole answer.
        ("tensor_kernel_wants_runtime", "tensor_kernels.velo", [], 0, True),
        # REACHABILITY PRUNING (gitea #166, DEC-LOAD-1), and the two rows are
        # one claim each side of the same fact. `http_hello.velo` is the
        # issue's own measured case: it imports `http`, which itself does
        # `from tls import …`, and before pruning this flag answered
        # `-lssl -lcrypto` for a program that is plaintext end to end —
        # linking OpenSSL into a binary that never calls it. It must now
        # print NOTHING. The tls_echo row beside it is what stops that from
        # being satisfied by a pruning bug that dropped TLS from every
        # program: a program that really does reach the binding still gets
        # both flags. Exact-stdout comparison, so either row fails on one
        # spurious line.
        ("prune_http_plaintext_links_nothing", "http_hello.velo", [], 0,
         False),
        # Windows target (gitea #129 S3): a STATIC libcrypto's own system
        # libraries follow -lcrypto, and -lws2_32 is spelled AGAIN there --
        # the unconditional row below came before libcrypto.a, which GNU ld
        # resolves left to right (main_emit.c's run_link_libs says why).
        ("prune_tls_user_still_links_openssl", "tls_echo.velo",
         _tls_ldir + ["-lssl", "-lcrypto"]
         + (["-lws2_32", "-lcrypt32"] if common.TARGET_WINDOWS else []), 0, False),
        # The parking natives alone leave no `@extern` in the unit, so only
        # the emitter's own bit can say this program links OpenSSL.
        ("tls_natives_only_links_openssl", "tls_no_session.velo",
         _tls_ldir + ["-lssl", "-lcrypto"]
         + (["-lws2_32", "-lcrypt32"] if common.TARGET_WINDOWS else []), 0, False),
    ]
    # gitea #426 (G6): the `cuda` module's two aliases, and the -L row that
    # puts the CUDA toolkit's lib64 (off the LINKER's path) ahead of -lnvrtc
    # -- printed only where that directory really holds libnvrtc.so, so the
    # expectation is computed from the same file the probe stats. libcuda
    # itself is the driver's, on the default path: no -L for it. Windows
    # has no fixed toolkit prefix, so no -L row there.
    # The FIRST of dynlib.c's two candidate dirs, the one a standard toolkit
    # install populates (main_emit.c probes both and prints the first that holds
    # libnvrtc.so).
    _nvrtc_dir = "/usr/local/cuda/lib64"
    _cuda_ldir = ([] if common.TARGET_WINDOWS
                  or not os.path.isfile(_nvrtc_dir + "/libnvrtc.so")
                  else ["-L" + _nvrtc_dir])
    cases.append(("cuda_two_aliases_and_libdir", "cuda_hello.velo",
                  ["-lcuda"] + _cuda_ldir + ["-lnvrtc"], 0, False))
    # gitea #1698: `gpu.opencl`'s one alias, the ICD loader (-lOpenCL;
    # OpenCL.lib under MSVC), on the default link path everywhere.
    cases.append(("opencl_alias", "opencl_hello.velo", ["-lOpenCL"], 0,
                  False))
    if not have_tls:
        # No TLS backend in this build => no OpenSSL rows to expect at all,
        # and the positive row would fail for a reason that has nothing to do
        # with pruning.
        print("⏭️  SKIP prune_tls_user_still_links_openssl (build has no TLS)")
        print("⏭️  SKIP tls_natives_only_links_openssl (build has no TLS)")
        cases = [c for c in cases
                 if c[0] not in ("prune_tls_user_still_links_openssl",
                                 "tls_natives_only_links_openssl")]
    passed = 0
    failed = 0
    print(f"\n🔗 Running {len(cases)} --link-libs cases.\n")
    for name, prog, expect, expect_rc, wants_runtime in cases:
        path = EXAMPLES_DIR / prog
        try:
            out = run_capped(
                [str(binary_path), "--link-libs", str(path)],
                **TEXT_UTF8, timeout=t(60))
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL {name} ({timeout_note(60)})")
            failed += 1
            continue
        got = [ln.strip() for ln in out.stdout.splitlines() if ln.strip()]
        # Windows target (gitea #129 S1): `-lws2_32` is the one
        # UNCONDITIONAL row — every scheduler's IO wakeup is a Winsock
        # socket pair, so any emitted program that boots an engine needs it
        # (main_emit.c's run_link_libs says why it is not program-derived). It
        # prints after the CBLAS row and before every other.
        # The main thread's 8 MiB stack follows it on a Windows target (core
        # 0 runs there; main_emit.c's run_link_libs).
        platform_libs = (["-lws2_32", "-Wl,--stack,8388608"]
                         if common.TARGET_WINDOWS else [])
        want = ((runtime_libs if wants_runtime else []) + platform_libs
                + expect)
        if msvc.enabled():
            want = _msvc_spelling(want)
        if out.returncode != expect_rc or got != want:
            print(f"❌ FAIL {name}: rc={out.returncode} got={got} "
                  f"want rc={expect_rc} {want}")
            failed += 1
        else:
            print(f"✅ {name}")
            passed += 1
    # --include-flags (T-INCLUDE), in THIS harness deliberately: exact
    # stdout comparison (a spurious extra -isystem fails), EXAMPLES_DIR paths,
    # and the missing-file pin below — the diag-row shape had none of
    # the three (review SF3). A default-path alias prints NOTHING, and
    # "nothing" must not read as an error; the pq positive runs only
    # where the DEV header dir exists (the probe prints only real
    # directories, so a runtime-only libpq5 box correctly prints
    # nothing).
    inc_cases = [("inc_sqlite3_silent", EXAMPLES_DIR / "sqlite3.velo", [], 0)]
    if os.path.isdir("/usr/include/postgresql"):
        inc_cases.append(("inc_pq", SCRIPT_DIR / "pq_connect_fail.velo",
                          ["-isystem/usr/include/postgresql"], 0))
    else:
        print("⏭️  SKIP inc_pq (no libpq dev headers)")
    # GIR5: an alias can need MORE THAN ONE dir, and the exact-stdout
    # comparison above is what gives this teeth — GLib's <glib.h> sits
    # under a fixed prefix while the glibconfig.h it includes is
    # GENERATED into an arch libdir, so either flag alone compiles
    # nothing. That is precisely what kept every GI program out of the
    # automated native gates. The expectation also pins ORDER (primary
    # dir, then companion) and the per-ALIAS dedup that was already
    # there: the fixture has five glib declarations and must still
    # print two lines. It does NOT reach the per-DIRECTORY dedup, which
    # only fires when two DIFFERENT aliases want the same dir
    # (girepository-1.0 + glib-2.0) — not gate-pinnable on a box without
    # the gobject-introspection dev headers, but verified by hand with a
    # stubbed GI prefix (the GIR5 review: three lines, correct order,
    # zero duplicates).
    # inc_sqlite3_silent above is the negative half — a default-path
    # alias must print nothing, glib row or no glib row.
    # Debian-multiarch-shaped and skipped elsewhere, exactly like
    # inc_pq: a hardcoded literal has teeth a recomputed one would not.
    _glibconf = "/usr/lib/x86_64-linux-gnu/glib-2.0/include"
    if os.path.isdir("/usr/include/glib-2.0") and os.path.isdir(_glibconf):
        inc_cases.append(("inc_glib_two_dirs",
                          SCRIPT_DIR / "gi_emit_ticks.velo",
                          ["-isystem/usr/include/glib-2.0",
                           "-isystem" + _glibconf], 0))
    else:
        print("⏭️  SKIP inc_glib_two_dirs (no GLib dev headers here)")
    # GTK4-NATIVE: the multi-dir answer at its widest — NINE dirs from
    # ONE alias's eight companion groups, in the order the table lists
    # them (primary first, then each group). The exact-stdout comparison
    # is what gives this teeth, and the teeth that matter are twofold.
    # (1) NINE, not seventeen: `pkg-config --cflags gtk4` prints
    # seventeen -I dirs on this box, and the eight with no row here
    # (fribidi, freetype2, libpng16, pixman-1, glycin-2, libmount,
    # blkid, sysprof-6) were each MEASURED unnecessary — the set was
    # derived by compiling the demo's C and adding a group only when the
    # compiler demanded its marker. A future "let's just transcribe
    # pkg-config" fails here. (2) -isystem, not -I: GTK 4.22's own
    # <gtk/gtkaccessiblehypertext.h> ends a G_DECLARE_FINAL_TYPE with a
    # stray `;`, a hard error under the emitted C's -pedantic-errors,
    # and the whole native leg turns on that spelling.
    _grapheneconf = "/usr/lib/x86_64-linux-gnu/graphene-1.0/include"
    if os.path.isdir("/usr/include/gtk-4.0") and os.path.isdir(_grapheneconf):
        inc_cases.append(("inc_gtk4_nine_dirs",
                          SCRIPT_DIR / "gtk4_hello.velo",
                          ["-isystem/usr/include/gtk-4.0",
                           "-isystem/usr/include/glib-2.0",
                           "-isystem" + _glibconf,
                           "-isystem/usr/include/cairo",
                           "-isystem/usr/include/pango-1.0",
                           "-isystem/usr/include/harfbuzz",
                           "-isystem/usr/include/gdk-pixbuf-2.0",
                           "-isystem/usr/include/graphene-1.0",
                           "-isystem" + _grapheneconf], 0))
    else:
        print("⏭️  SKIP inc_gtk4_nine_dirs (no GTK 4 dev headers here)")
    # gitea #426 (G6): <cuda.h> / <nvrtc.h> in the CUDA toolkit's include
    # dir, one line for the two aliases (the per-DIRECTORY dedup, which
    # inc_glib_two_dirs cannot reach: two aliases, one dir).
    if os.path.isfile("/usr/local/cuda/include/cuda.h"):
        inc_cases.append(("inc_cuda_one_dir_two_aliases",
                          EXAMPLES_DIR / "cuda_hello.velo",
                          ["-isystem/usr/local/cuda/include"], 0))
    else:
        print("⏭️  SKIP inc_cuda_one_dir_two_aliases (no CUDA toolkit here)")
    for name, path, expect, expect_rc in inc_cases:
        try:
            # `--log-level info`: the engine notices on stderr are a wine
            # run's witness that it ran; stdout alone is compared.
            out = run_capped(
                [str(binary_path), "--log-level", "info", "--include-flags",
                 str(path)],
                **TEXT_UTF8, timeout=t(60))
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL {name} ({timeout_note(60)})")
            failed += 1
            continue
        got = [ln.strip() for ln in out.stdout.splitlines() if ln.strip()]
        if msvc.enabled():
            expect = _msvc_spelling(expect)
        if out.returncode != expect_rc or got != expect:
            print(f"❌ FAIL {name}: rc={out.returncode} got={got} "
                  f"want rc={expect_rc} {expect}")
            failed += 1
        else:
            print(f"✅ {name}")
            passed += 1

    # A missing file must FAIL rather than print nothing and exit 0 — a silent
    # empty answer is what a harness would take for "needs no libraries".
    # For --include-flags this matters MORE: empty output is its NORMAL
    # answer, so a build script substituting $(velo --include-flags prog)
    # cannot otherwise tell "needs nothing" from "no such program".
    try:
        out = run_capped(
            [str(binary_path), "--link-libs",
             str(EXAMPLES_DIR / "no_such_program.velo")],
            **TEXT_UTF8, timeout=t(60))
        if out.returncode == 0:
            print("❌ FAIL missing_file: --link-libs succeeded on a "
                  "missing file")
            failed += 1
    except subprocess.TimeoutExpired:
        print(f"❌ FAIL missing_file ({timeout_note(60)})")
        failed += 1
    try:
        out = run_capped(
            [str(binary_path), "--include-flags",
             str(EXAMPLES_DIR / "no_such_program.velo")],
            **TEXT_UTF8, timeout=t(60))
        if out.returncode == 0:
            print("❌ FAIL inc_missing_file: --include-flags succeeded on a "
                  "missing file")
            failed += 1
        else:
            print("✅ missing_file")
            passed += 1
    except subprocess.TimeoutExpired:
        print(f"❌ FAIL inc_missing_file ({timeout_note(60)})")
        failed += 1
    print(f"\n📊 --link-libs Summary: {passed} passed, {failed} failed.")
    return 1 if failed else 0




# The address-space cap the arena-OOM fixtures run under. MEASURED on this
# box: a native program that allocates NOTHING runs at 9 MB (5/5), and the
# generated-program host is single-scheduler unless an extern tier is asked
# for, so that floor does not move with `nproc`. 64 MB is therefore ~7x the
# runtime's own need and ~1/5 of what the fixtures ask for — deterministic
# from both sides, and measured 10/10 at 128 MB and 3/3 at 32/64/96 MB.
ARENA_OOM_CAP_BYTES = 64 * 1024 * 1024

# The statement whose fault position is expected. COMPUTED from the fixture
# source below rather than written as a literal, so editing the fixture cannot
# leave a stale expectation that still passes.
ARENA_OOM_FAULT_STMT = "s = s + s"


def _arena_oom_expected_pos(src_path):
    """(line, col) of the fixture's faulting statement, 1-based."""
    for i, line in enumerate(Path(src_path).read_text().splitlines(), start=1):
        if line.strip() == ARENA_OOM_FAULT_STMT:
            return i, len(line) - len(line.lstrip()) + 1
    return None


def run_arena_oom_tests(binary_path, cc, include, libs):
    """Arena OOM in emitted code is a POSITIONED, CLEAN FAULT — never a crash.

    gitea #45 item 6. The generated-code runtime headers must check the
    result of `velo_arena_alloc` before a write, else an arena that cannot
    grow is a SIGSEGV (rc 139).
    Nothing else in the ladder can see that class: every other gate runs
    generated programs with memory to spare, and an allocation that succeeds
    exercises none of this.

    Two fixtures, because the fault has two shapes and only one of them can
    carry a position:
      - a FALLIBLE task has an error latch and a per-statement fault edge, so
        the OOM rides them and reports `<path>:<line>:<col>: runtime error`;
      - an INFALLIBLE one has neither, so it reports the bare form — still
        exit 1, still no signal.

    THE CAP IS THE TEST. Both fixtures are BOUNDED (about 320 MB uncapped), so
    a platform where RLIMIT_AS silently does not apply makes this case FAIL —
    the program simply succeeds and prints a scalar — instead of taking the
    host down. That is deliberate: an unbounded fixture here would be a gate
    whose failure mode is an OOM-kill. Expected GREEN on Linux, SKIPPED on
    Windows (no `resource` module); on macOS RLIMIT_AS is not reliably
    enforced, so this would be a standing red there rather than a skip — a
    reader who meets it should know it is the platform, not the emitter.

    AN INSTRUMENTED BUILD IS SKIPPED, not failed: the `system_<group>` cases are registered
    in build-asan/ too, and ASan reserves ~15 TB of shadow ADDRESS SPACE, so
    under RLIMIT_AS it dies before main with "failed to allocate ... Perhaps
    you're using ulimit -v". That exits 1 with empty stdout, which clears the
    signal / exit-0 / stdout checks and would then fail the stderr match on an
    unrelated message. The sniff below cannot mask a real failure — a real
    fault's stderr is the `velo: ...runtime error` line this case matches on.
    """
    if common.TARGET_WINDOWS or _resource is None or not cc or not include or not libs:
        print("\n⏭️  Skipping arena-OOM tests "
              "(needs RLIMIT_AS + a C compiler + velo libs; POSIX-only).")
        return 0
    # THIS CASE KEEPS RLIMIT_AS WHERE EVERY OTHER ONE MOVED OFF IT, and where
    # it cannot have it the case is SKIPPED rather than re-caged. The cgroup's
    # MemoryMax is not a substitute here in either direction: the assertion is
    # that velo_arena_alloc FAILS GRACEFULLY and the fault is positioned, which
    # needs an allocator that gets a refusal — and a cgroup lets the allocation
    # succeed and SIGKILLs the process on the touch, which is precisely the
    # `returncode < 0` outcome this case is written to call a regression. Under
    # -DVELO_TENSOR_ACCEL=ON the fixture cannot live under a 64 MiB RLIMIT_AS
    # at all (OpenBLAS's pre-`main` reservation, see _mem_capped), so there is
    # no configuration in which this case can run there. Skipping is honest;
    # re-caging it would be a case that does not test what it says.
    if common.RSS_CAGE:
        print("\n⏭️  Skipping arena-OOM tests (this build links a CBLAS whose "
              "pre-main address-space reservation cannot fit a 64 MiB "
              "RLIMIT_AS, and the cgroup cap cannot produce the graceful "
              "allocation failure this case asserts).")
        return 0

    def _cap():
        _resource.setrlimit(_resource.RLIMIT_AS,
                            (ARENA_OOM_CAP_BYTES, ARENA_OOM_CAP_BYTES))
        _resource.setrlimit(_resource.RLIMIT_CORE, (0, 0))

    binary_path = str(Path(binary_path).resolve())
    lib_files = [p for p in libs.split(";") if p]
    driver = CODEGEN_DRIVER.read_text()
    codegen_cflags = _load_codegen_cflags()
    fixtures = SYSTEM_TEST_DIR / "fixtures"
    failed = 0

    print("\n🧱 Running arena-OOM tests (the allocation fault is positioned "
          "and clean).\n")

    for name, positioned in (("arena_oom_positioned", True),
                             ("arena_oom_bare", False)):
        src = fixtures / f"{name}.velo"
        print(f"🏃 [{name}] ", end="")
        emit = run_capped([binary_path, "--emit-c", str(src)],
                              **TEXT_UTF8, timeout=t(15))
        if emit.returncode != 0:
            print("❌ FAIL (the C backend refused to emit)")
            print(f"   {emit.stderr.strip()[:300]}")
            failed += 1
            continue
        with tempfile.TemporaryDirectory() as tmp:
            cfile = Path(tmp) / "prog.c"
            cfile.write_text(emit.stdout + "\n" + driver)
            exe = Path(tmp) / "prog"
            comp = run_capped(
                [cc] + codegen_cflags + ["-I", include, str(cfile)] + lib_files
                + ["-lm", "-lpthread", "-o", str(exe)],
                **TEXT_UTF8, timeout=t(60), **_mem_capped())
            if comp.returncode != 0:
                print("❌ FAIL (generated C did not compile)")
                print(comp.stderr.strip()[:800])
                failed += 1
                continue
            try:
                got = run_capped([str(exe)], **TEXT_UTF8, timeout=t(120),
                                     preexec_fn=_cap)
            except subprocess.TimeoutExpired:
                print(f"❌ FAIL (the capped program {timeout_note(120)})")
                failed += 1
                continue

            # An instrumented runtime cannot live under RLIMIT_AS at all (see
            # the docstring) — that is an environment fact, not a result.
            if ("Sanitizer" in got.stderr
                    or "ReserveShadowMemory" in got.stderr):
                print("⏭️  SKIP (sanitized build: RLIMIT_AS is incompatible "
                      "with the shadow map)")
                continue

            # A SIGNAL is the regression this exists to catch: Python reports
            # a killed child as a NEGATIVE return code, so test it explicitly
            # rather than trusting "nonzero".
            if got.returncode < 0:
                print(f"❌ FAIL (died on signal {-got.returncode} — the "
                      f"unchecked-allocation crash is back)")
                failed += 1
                continue
            if got.returncode == 0:
                print("❌ FAIL (exited 0 — either the cap did not apply or "
                      f"the OOM went unreported; stdout {got.stdout.strip()!r})")
                failed += 1
                continue
            if got.stdout.strip():
                print("❌ FAIL (a faulting program printed a result: "
                      f"{got.stdout.strip()!r})")
                failed += 1
                continue

            err = got.stderr.strip()
            if positioned:
                pos = _arena_oom_expected_pos(src)
                if pos is None:
                    print(f"❌ FAIL (no {ARENA_OOM_FAULT_STMT!r} statement in "
                          "the fixture — the expectation cannot be computed)")
                    failed += 1
                    continue
                # gitea #361: the message half is pinned too, not just the
                # position -- a substring check on the label alone would
                # pass even if the ": out of memory" half went missing or
                # drifted.
                want = f"{src.name}:{pos[0]}:{pos[1]}: runtime error: out of memory"
                if want not in err:
                    print(f"❌ FAIL (expected {want!r}, got {err!r})")
                    failed += 1
                    continue
                print(f"✅ PASS (rc {got.returncode}, {want})")
            else:
                # gitea #361: the position-less form now carries the same
                # message half the positioned arm does.
                want_bare = "velo: runtime error: out of memory"
                if err != want_bare:
                    print(f"❌ FAIL (expected {want_bare!r}, got {err!r})")
                    failed += 1
                    continue
                print(f"✅ PASS (rc {got.returncode}, bare form)")

    return 0 if failed == 0 else 1
