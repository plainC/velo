#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""tools/fuzz_min.py -- greedy minimizer for a tools/fuzz.sh finding (gitea
#322 v1). Invoked through tools/fuzz_min.sh; see that script's header for
usage. Not registered as a ctest case (it is a human-in-the-loop tool, not a
gate) -- tests/system/fuzz_smoke_selftest-style self-tests are future work
if this grows teeth of its own.

Algorithm: two greedy passes repeated to a fixpoint, each re-running
tools/parity.sh on every candidate and requiring the SAME exit class the
original program had (never a looser one -- a minimizer that accepts "any
other nonzero" would happily wander from a divergence into an unrelated
compile failure, which is a different bug).

  Pass A (whole-block removal): a candidate is one source line plus every
    following line more deeply indented than it (blank lines span a block
    without ending it) -- this is both an ordinary single statement (no
    deeper-indented follower) and a whole compound statement/declaration
    (if/while/for/struct/task), so one pass covers both "drop an unrelated
    statement" and "drop an unrelated helper task" without separate logic.

  Pass B (body collapse): for a block HEADER line (stripped text ends with
    ':') whose own removal (Pass A) was rejected -- the block is load-
    bearing -- replace its body with a single `pass` at one indent level
    deeper, shrinking what is inside without losing the header a later
    statement may still reference (a struct's own name, a task other code
    calls, the condition structure itself).

Each accepted edit is kept immediately (re-minimizes against the smaller
program from then on); a full A+B round that changes nothing ends the loop.
"""

import argparse
import subprocess
import sys


def indent_of(line):
    return len(line) - len(line.lstrip(" "))


def block_end(lines, i):
    """Exclusive end index of the block starting at lines[i]."""
    base = indent_of(lines[i])
    j = i + 1
    while j < len(lines):
        if lines[j].strip() == "":
            j += 1
            continue
        if indent_of(lines[j]) <= base:
            break
        j += 1
    return j


def run_parity(parity_sh, path, timeout_s, must_contain=None):
    try:
        p = subprocess.run(
            [parity_sh, path],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=timeout_s,
        )
        if must_contain and must_contain.encode() not in p.stdout:
            return -2  # right exit class, wrong root cause -- reject
        return p.returncode
    except subprocess.TimeoutExpired:
        return -1  # never equals a real parity.sh class; candidate rejected


def write_candidate(path, lines):
    with open(path, "w") as f:
        f.write("\n".join(lines))
        if lines:
            f.write("\n")


def try_candidate(parity_sh, work_path, candidate_lines, target_rc, timeout_s, must_contain=None):
    write_candidate(work_path, candidate_lines)
    return run_parity(parity_sh, work_path, timeout_s, must_contain) == target_rc


def pass_a(parity_sh, work_path, lines, target_rc, timeout_s, must_contain=None):
    changed = False
    i = 0
    while i < len(lines):
        end = block_end(lines, i)
        candidate = lines[:i] + lines[end:]
        if candidate != lines and try_candidate(
            parity_sh, work_path, candidate, target_rc, timeout_s, must_contain
        ):
            lines = candidate
            changed = True
            # do not advance i -- a new line now sits at i
        else:
            i += 1
    return lines, changed


def pass_b(parity_sh, work_path, lines, target_rc, timeout_s, must_contain=None):
    changed = False
    i = 0
    while i < len(lines):
        stripped = lines[i].strip()
        if stripped.endswith(":") and not stripped.startswith("#"):
            end = block_end(lines, i)
            base = indent_of(lines[i])
            collapsed = [" " * (base + 4) + "pass"]
            if lines[i + 1 : end] != collapsed:
                candidate = lines[: i + 1] + collapsed + lines[end:]
                if try_candidate(
                    parity_sh, work_path, candidate, target_rc, timeout_s, must_contain
                ):
                    lines = candidate
                    changed = True
        i += 1
    return lines, changed


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("prog")
    ap.add_argument("--parity-sh", required=True)
    ap.add_argument("--work", required=True, help="scratch file to overwrite per candidate")
    ap.add_argument("-o", "--output", default=None)
    ap.add_argument("--timeout", type=int, default=60)
    ap.add_argument("--must-contain", default=None, help="require this substring in parity.sh output (isolates one root cause when several trigger the same exit class)")
    args = ap.parse_args()

    with open(args.prog) as f:
        text = f.read()
    lines = text.split("\n")
    if lines and lines[-1] == "":
        lines = lines[:-1]

    target_rc = run_parity(args.parity_sh, args.prog, args.timeout, args.must_contain)
    if target_rc == 0:
        print(
            "fuzz_min: input has parity (rc=0) -- nothing to minimize",
            file=sys.stderr,
        )
        return 2
    if target_rc == -1:
        print(
            f"fuzz_min: the INPUT itself timed out (> {args.timeout}s) -- "
            "refusing to start: every candidate would then compare against "
            "a timeout too, so EVERY deletion would look like it \"keeps "
            "the same class\" and the result would be meaningless",
            file=sys.stderr,
        )
        return 2
    if target_rc == -2:
        print(
            f"fuzz_min: --must-contain {args.must_contain!r} does not "
            "appear in the INPUT's own parity.sh output -- refusing to "
            "start: with no real target class, every candidate (including "
            "an empty file) would spuriously match",
            file=sys.stderr,
        )
        return 2
    if target_rc in (1, 2):
        print(
            f"fuzz_min: tools/parity.sh exited {target_rc} on the INPUT --"
            " that is one of its own USAGE/SETUP error codes, not a"
            " program-behavior class (3 decline / 4 compile fail / 5"
            " diverge / 6 emitter crash). Refusing to minimize toward a"
            " setup error; fix whatever parity.sh is complaining about"
            " first.",
            file=sys.stderr,
        )
        return 2
    print(f"fuzz_min: target class rc={target_rc}, starting at {len(lines)} lines",
          file=sys.stderr)

    rounds = 0
    while True:
        rounds += 1
        lines, a_changed = pass_a(args.parity_sh, args.work, lines, target_rc, args.timeout, args.must_contain)
        lines, b_changed = pass_b(args.parity_sh, args.work, lines, target_rc, args.timeout, args.must_contain)
        print(f"fuzz_min: round {rounds}: {len(lines)} lines", file=sys.stderr)
        if not a_changed and not b_changed:
            break

    out = "\n".join(lines) + ("\n" if lines else "")
    if args.output:
        with open(args.output, "w") as f:
            f.write(out)
        print(f"fuzz_min: wrote {args.output} ({len(lines)} lines, rc={target_rc})",
              file=sys.stderr)
    else:
        sys.stdout.write(out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
