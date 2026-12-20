#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""tools/count_native.sh's twin for Windows, where no POSIX shell runs the
ctest cases (gitea #1501): every `main` program of a directory must emit
native C.

Usage: python tools/count_native.py <velo> <dir>

Same rule, same report, same exit codes as the shell gate: a file with no
`task main(` line is a module and is not counted; `native: N / M` on stdout;
each DECLINED program on stderr and exit 1. An emitter that does not finish
(the per-file clock), floods its output past run_capped's bound (64 MB, about
nine times the largest emit) or runs out of memory is a RUNAWAY, never a
decline: it fails loudly. The clock is the shell gate's base clock,
VELO_PERF_FILE_MS (5000) times two, times the most tools/load_scale.sh ever
grants it (8) on Windows, which has no load average for it to read: a Debug
MSVC velo emits apps-velo/loopboard_selftest.velo in about 12 s on an idle box (estimated from the board's 8 s), and a
runaway still meets the clock (80 s). VELO_PERF_FILE_MS raises it.
The cage is msvc.cage_this_process's Job object on Windows, 2 GiB committed per
process: an allocation past it fails rather than the process being killed, so
velo then exits reporting out of memory, which this reads as a runaway.
Elsewhere the caller cages the run (run_capped never caps velo).
"""

import os
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests" / "system"))
from systest import msvc  # noqa: E402
from systest.common import (TEXT_UTF8, OutputRunaway,  # noqa: E402
                             run_capped)

MAIN = re.compile(r"^task main[ \t]*\(", re.M)
OOM = re.compile(r"out of memory")


def main(argv):
    if len(argv) != 2:
        print("usage: count_native.py <velo> <dir>", file=sys.stderr)
        return 2
    velo, folder = argv
    file_s = (int(os.environ.get("VELO_PERF_FILE_MS", "5000")) * 2
              + 999) // 1000
    if sys.platform.startswith("win"):
        file_s *= 8
    if sys.platform.startswith("win"):
        msvc.cage_this_process()
    total = 0
    native = 0
    declined = []
    for f in sorted(Path(folder).glob("*.velo")):
        if not MAIN.search(f.read_text(encoding="utf-8", errors="replace")):
            continue
        total += 1
        try:
            r = run_capped([velo, "--emit-c", str(f)], **TEXT_UTF8,
                           timeout=file_s)
        except OutputRunaway as exc:
            print(f"count_native: EMITTER KILLED on {f}: {exc}. A runaway, "
                  "never a decline.", file=sys.stderr)
            return 1
        except subprocess.TimeoutExpired:
            print(f"count_native: EMITTER KILLED on {f} (the {file_s}s "
                  "clock). A runaway, never a decline.", file=sys.stderr)
            return 1
        if r.returncode not in (0, 1) or (r.returncode != 0
                                          and OOM.search(r.stderr or "")):
            print(f"count_native: EMITTER FAILED on {f} (exit "
                  f"{r.returncode}): a crash or the 2 GiB cage. A runaway, "
                  "never a decline.", file=sys.stderr)
            return 1
        if r.returncode == 0:
            native += 1
        else:
            declined.append(f)
    print(f"native: {native} / {total}")
    if declined:
        print("DECLINED (every example must lower natively):",
              file=sys.stderr)
        for f in declined:
            print(f"  {f}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
