#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Self-test of systest/retry.py (gitea #949), ctest case `system_retry_tooling`.

A fake group fails once, always, or never; the loaded-host rule is forced with
VELO_SYSTEM_TESTS_LOAD_X. Rows: a flaky group passes on its retry on a loaded
host and prints the row as FLAKE; a group that fails twice fails and prints no
FLAKE; an idle host never retries (the group runs once); a clean group runs
once. Teeth: neuter `if load_x <= 1` or the compare of the two runs."""

import contextlib
import io
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from systest import common, retry  # noqa: E402

fails = 0


def check(name, got, want):
    global fails
    if got == want:
        print(f"ok   {name}")
    else:
        print(f"FAIL {name}: got {got!r} want {want!r}", file=sys.stderr)
        fails += 1


def group(modes):
    """modes[n]: pass | fail | fail2 (a different failing line) | skip (the row
    is skipped) | silent (rc 1, no failing row printed) | timeout (raises TimeoutExpired
    after a `Running` line) | timeout_open (the same after a `🏃 [row] ` prefix
    with no newline) | timeout_argv (a hang whose command line differs per
    call) | runaway (raises OutputRunaway)."""
    return _group(modes)


def _group(modes):
    """A group function that behaves as modes[n] on its nth call."""
    calls = []

    def fn():
        mode = modes[min(len(calls), len(modes) - 1)]
        calls.append(mode)
        print("🏃 Running [row_a]...")
        print("✅ PASS: row_a")
        if mode == "timeout":
            print("🏃 Running [row_b]...")
            raise subprocess.TimeoutExpired(["row_b"], 60.0)
        if mode == "timeout_open":
            print("🏃 [row_b] ", end="")
            raise subprocess.TimeoutExpired(["row_b"], 60.0)
        if mode == "timeout_argv":
            raise subprocess.TimeoutExpired(["velo", f"/tmp/t{len(calls)}/a"], 60.0)
        if mode == "runaway":
            common._tl.runaway = common.OutputRunaway(["x"], "stdout", 10)
            raise common._tl.runaway
        if mode == "fail":
            print("🏃 Running [row_b]...")
            print("❌ FAIL: row_b (took 3s)")
            return 1
        if mode == "fail2":
            print("❌ FAIL row_b: rc=1 got=" + str(len(calls)))
            return 1
        if mode == "skip":
            print("🏃 Running [row_b]...")
            print("⏭️ SKIP: row_b")
            return 0
        if mode == "silent":
            return 1
        if mode == "recovered":
            print("🏃 Running [row_b]...")
            print("✅ PASS: row_b")
            return 0
        return 0

    return fn, calls


def run(modes, load):
    os.environ["VELO_SYSTEM_TESTS_LOAD_X"] = str(load)
    fn, calls = group(modes)
    stats = {}
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = retry.run_group_with_retry("g", fn, stats)
    return rc, len(calls), out.getvalue(), stats


rc, n, out, st = run(["fail", "recovered"], 2)
check("flaky, loaded: passes", rc, 0)
check("flaky, loaded: ran twice", n, 2)
check("flaky, loaded: FLAKE by name", "FLAKE g: FAIL: row_b" in out, True)
check("flaky, loaded: counted", st.get("rows_recovered"), 1)

rc, n, out, st = run(["fail", "fail"], 2)
check("always failing, loaded: fails", rc, 1)
check("always failing, loaded: ran twice", n, 2)
check("always failing, loaded: no FLAKE", "FLAKE" in out, False)
check("always failing, loaded: counted twice", st.get("rows_failed_twice"), 1)

rc, n, out, st = run(["fail", "recovered"], 1)
check("flaky, idle: fails", rc, 1)
check("flaky, idle: ran once", n, 1)
check("flaky, idle: no FLAKE", "FLAKE" in out, False)

rc, n, out, st = run(["fail", "skip"], 2)
check("failed then skipped: fails", rc, 1)
check("failed then skipped: no FLAKE", "FLAKE" in out, False)

rc, n, out, st = run(["fail2", "fail2"], 2)
check("failing line differs in got=: failed twice", rc, 1)
check("failing line differs in got=: no FLAKE", "FLAKE" in out, False)
check("failing line differs in got=: counted twice",
      st.get("rows_failed_twice"), 1)

rc, n, out, st = run(["silent", "pass"], 2)
check("rc 1 with no failing row, then pass: passes", rc, 0)
check("rc 1 with no failing row: FLAKE names the group",
      "FLAKE g: (group g exit 1, no failing row printed)" in out, True)
check("rc 1 with no failing row: counted", st.get("rows_recovered"), 1)

# A hang no row caught (TimeoutExpired out of the group) fails the group by
# name; the caller goes on. On a loaded host the group runs once more and a
# recovery is a FLAKE; on an idle one it runs once.
rc, n, out, st = run(["timeout", "pass"], 1)
check("timeout, idle: the group fails", rc, 1)
check("timeout, idle: ran once", n, 1)
check("timeout, idle: named", "❌ group g ABORTED (TIMEOUT:" in out, True)

rc, n, out, st = run(["timeout", "recovered"], 2)
check("timeout, loaded: recovers on the retry", rc, 0)
check("timeout, loaded: ran twice", n, 2)
check("timeout, loaded: FLAKE names the row that hung",
      "FLAKE g: FAIL: row_b" in out, True)

rc, n, out, st = run(["timeout", "timeout"], 2)
check("timeout twice, loaded: fails", rc, 1)
check("timeout twice, loaded: no FLAKE", "FLAKE" in out, False)

# The hang line is cut like any failing line: a prefix left open by a
# `🏃 [row] ` print, and a command line that differs per run, still name one row.
rc, n, out, st = run(["timeout_open", "recovered"], 2)
check("timeout after an open prefix: FLAKE names the group",
      "FLAKE g: group g ABORTED" in out, True)
check("timeout after an open prefix: recovered", rc, 0)

rc, n, out, st = run(["timeout_argv", "timeout_argv"], 2)
check("the same hang twice, other argv: fails", rc, 1)
check("the same hang twice, other argv: no FLAKE", "FLAKE" in out, False)
check("the same hang twice, other argv: counted twice",
      st.get("rows_failed_twice"), 1)

rc, n, out, st = run(["runaway"], 1)
check("a runaway fails the group, named", "OUTPUT" in out.upper()
      or "output" in out.lower(), True)
check("a runaway consumes the pending note",
      getattr(common._tl, "runaway", None), None)

rc, n, out, st = run(["pass"], 3)
check("clean, loaded: passes", rc, 0)
check("clean, loaded: ran once", n, 1)

sys.exit(1 if fails else 0)
