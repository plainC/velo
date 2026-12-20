# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""One retry of a failed group on a LOADED host (gitea #949, #940, #941).

Beside other lanes' ladders, rows that pass alone fail by clock or by a
starved child. A group that printed a failing row is run once more, on a
loaded host only; a row that failed and passes on the rerun is printed as
`FLAKE <row>` (never hidden), a row that fails twice fails, and an idle host
never retries. Rows are named by their failing line: the `❌` line without its
parenthetical, prefixed by the row that was running for the `FAIL` lines that
name none.
"""

import contextlib
import io
import os
import re
import subprocess
import sys

from . import common

_RUNNING = re.compile(r"^🏃 Running \[([^\]]*)\]")
_BARE_FAIL = re.compile(r"^❌ FAIL( \(|$)")
_NAME_CUT = re.compile(r" \(| rc=| got=|: rc=")


def host_load_factor():
    """1 on an idle host, up to 3 as load1 passes the core count; the same
    arithmetic as tools/win_unit_tests.sh. VELO_SYSTEM_TESTS_LOAD_X forces it."""
    forced = os.environ.get("VELO_SYSTEM_TESTS_LOAD_X")
    if forced:
        if not re.fullmatch(r"[1-9]", forced):
            print(f"VELO_SYSTEM_TESTS_LOAD_X must be 1-9, got {forced!r}")
            sys.exit(2)
        return int(forced)
    try:
        load1 = float(open("/proc/loadavg").read().split()[0])
    except (OSError, ValueError, IndexError):
        return 1
    try:
        ncpu = len(os.sched_getaffinity(0))
    except AttributeError:
        ncpu = os.cpu_count() or 4
    return min(int(load1 / ncpu) + 1, 3)


def failed_rows(text):
    """The set of failing row lines in a group's printed output."""
    rows = set()
    running = ""
    for line in text.splitlines():
        m = _RUNNING.match(line)
        if m:
            running = m.group(1)
        elif line.startswith("✅"):
            running = ""
        elif line.startswith("❌"):
            if running:
                row = f"❌ FAIL: {running}"
            else:
                row = _NAME_CUT.split(line, maxsplit=1)[0]
            rows.add(row)
    return rows


class _Tee(io.StringIO):
    """Writes through to the real stdout and keeps a copy."""

    def __init__(self, real):
        super().__init__()
        self._real = real

    def write(self, s):
        self._real.write(s)
        return super().write(s)

    def flush(self):
        self._real.flush()


def abort_line(name, exc):
    """The failing line for a group a TimeoutExpired (or OutputRunaway) ended.
    It starts on a fresh line (a `🏃 [row] ` prefix may be open) and keeps the
    detail in a parenthesis, which failed_rows() cuts, so the same hang twice
    is one row whatever temp path its command line holds."""
    if isinstance(exc, common.OutputRunaway):
        common.timeout_note(0)  # consume the pending runaway note
        note = str(exc)
    else:
        note = f"TIMEOUT: {exc}"
    return f"\n❌ group {name} ABORTED ({note})"


def _capture(name, fn):
    """fn() -> (rc, its printed text). A TimeoutExpired (or OutputRunaway) that
    no row caught fails the GROUP, by name, as a failing line the retry reads
    like any other: the groups after it still run."""
    tee = _Tee(sys.stdout)
    with contextlib.redirect_stdout(tee):
        try:
            rc = fn()
        except subprocess.TimeoutExpired as exc:
            print(abort_line(name, exc))
            rc = 1
    return rc, tee.getvalue()


def run_group_with_retry(name, fn, stats):
    """fn() -> rc. Retries once when the group failed on a loaded host.
    @p stats is a dict of counters the caller prints at the end."""
    rc, text = _capture(name, fn)
    if rc == 0:
        return rc
    load_x = host_load_factor()
    if load_x <= 1:
        return rc
    first = failed_rows(text)
    must_pass = len(first)
    if not first:
        first = {f"(group {name} exit {rc}, no failing row printed)"}
    print(f"🔁 group {name}: failed on a loaded host (load factor "
          f"{load_x}); running it once more")
    stats["groups_retried"] = stats.get("groups_retried", 0) + 1
    rc2, text2 = _capture(name, fn)
    second = failed_rows(text2)
    if rc2 == 0 and text2.count("✅") < text.count("✅") + must_pass:
        # A row that failed and is skipped or absent on the rerun did not pass.
        print(f"❌ group {name}: retry ran fewer passing rows than it "
              "recovered (skipped or absent)")
        stats["rows_failed_twice"] = (stats.get("rows_failed_twice", 0) +
                                      len(first))
        return 1
    for row in sorted(first - second):
        shown = row[2:].strip() if row.startswith("❌") else row
        print(f"FLAKE {name}: {shown}")
        stats["rows_recovered"] = stats.get("rows_recovered", 0) + 1
    stats["rows_failed_twice"] = (stats.get("rows_failed_twice", 0) +
                                  len(first & second))
    return rc2


def print_summary(stats):
    """One line a ladder reads: always printed, zeros included."""
    print("📊 retry on a loaded host: "
          f"groups_retried={stats.get('groups_retried', 0)} "
          f"rows_recovered={stats.get('rows_recovered', 0)} "
          f"rows_failed_twice={stats.get('rows_failed_twice', 0)}")
