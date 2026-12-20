#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Drop from a unified diff every changed .c file that is absent from the
build's compile_commands.json, so clang-tidy-diff never lints a file with
guessed flags (a platform-only unit such as tools/macos_cage.c fails there on
a header the host lacks). A file in the database passes through untouched, as
does every non-.c file (headers have no database entry of their own).

Usage: git diff -U0 ... | tidy_diff_filter.py <build-dir> <skip-note-file>
stdout is the filtered diff. When files were dropped, <skip-note-file> gets one
line `tidy: skipped N file(s) not in the compile database: a.c, b.c`; the
caller prints it in the rung output and the green line. Run from the repo root
(the diff's paths are relative to it).
"""
import io
import json
import os
import sys


def database(bdir):
    with open(os.path.join(bdir, "compile_commands.json")) as f:
        rows = json.load(f)
    known = set()
    for r in rows:
        p = os.path.join(r.get("directory", ""), r["file"])
        known.add(os.path.realpath(p))
    return known


def main():
    # A diff is bytes, not text: one Latin-1 byte in a changed line must reach
    # clang-tidy-diff untouched, never crash the filter (a crash would hand the
    # linter an empty diff and the gate would pass).
    sys.stdin = io.TextIOWrapper(sys.stdin.buffer, encoding="utf-8",
                                 errors="surrogateescape", newline="")
    sys.stdout = io.TextIOWrapper(sys.stdout.buffer, encoding="utf-8",
                                  errors="surrogateescape", newline="")
    bdir, note = sys.argv[1], sys.argv[2]
    try:
        known = database(bdir)
    except (OSError, ValueError, KeyError) as e:
        # fail open and say so: an unreadable database must not lint nothing
        with open(note, "w") as f:
            f.write("tidy: compile-database filter unavailable (%s); "
                    "linted unfiltered\n" % e.__class__.__name__)
        sys.stdout.write(sys.stdin.read())
        return
    skipped = []
    keep = True
    out = sys.stdout
    pending = None
    for line in sys.stdin:
        if line.startswith("diff --git "):
            path = line.rstrip("\n").split(" b/", 1)[-1]
            keep = not path.endswith(".c") or (
                os.path.realpath(path) in known)
            pending = None if keep else path
            if pending is not None:
                continue
        elif pending is not None and not (
                line.startswith("--- ") or line.startswith("@@")):
            # header lines of a dropped section; a deleted file has nothing
            # to lint, so it is dropped without being named
            if line.startswith("deleted file mode"):
                keep = False
                pending = None
            continue
        elif pending is not None:
            if pending not in skipped:
                skipped.append(pending)
            pending = None
        if keep:
            out.write(line)
    if skipped:
        with open(note, "w") as f:
            f.write("tidy: skipped %d file(s) not in the compile database: "
                    "%s\n" % (len(skipped), ", ".join(skipped)))


main()
sys.stdout.flush()
