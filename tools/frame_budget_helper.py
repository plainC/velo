#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Helper for tools/check_frame_budget.sh (gitea #191) — the JSON/.su parsing
half of the checker frame-budget gate; kept out of the sh script because
compile_commands.json is JSON and a GCC .su file needs real parsing, neither
of which sh/sed can do without inviting a quoting mistake.

Subcommands (all print to stdout; a caller-facing message on stderr):
  probe-cmd <compile_commands.json> <file>
      Verify FILE's own compiler accepts -fstack-usage, using a throwaway
      one-line C file compiled with FILE's actual compiler binary (never a
      hardcoded 'cc' — a cross toolchain's driver may differ). Exit 77 with
      a message if the compiler rejects the flag or produces no .su.
  cmd <compile_commands.json> <file>
      Print FILE's own compile command with its trailing '-o ... -c ...'
      (and any bare source-file positional) stripped, so the caller can
      `eval` it with its own -fstack-usage/-o/-c appended. This is what
      keeps the gate from being a hand-copied, driftable flag list: every
      flag FILE is actually built with (macros, include paths, -std, the
      project's -Werror set) rides straight from the build.
  report <su-file> <source-file> <budget> <fatal> [known-over-space-list]
      Parse a GCC .su file, print the top 10 frames sorted descending, and
      (when fatal != "0") exit 1 if any frame at/above budget is NOT named
      in the known-over list (a documented, measured exception -- see
      check_frame_budget.sh's own comment for what belongs there and why).
      A frame at/above budget that IS in the list still prints, so the gate
      never silently hides a real number; it just does not fail the BUILD
      for one already tracked as open follow-up. A name in the list that is
      no longer over budget prints a note (the list should shrink to match).
"""
import json
import os
import subprocess
import sys
import tempfile


def load_entry(cc_json_path, file_rel):
    with open(cc_json_path) as f:
        entries = json.load(f)
    # A file may appear more than once (e.g. also picked up by a test
    # target with different defines) — the FIRST entry is the library
    # target's own compile, which is what a checker frame in production
    # actually looks like; later entries are usually test harnesses.
    for e in entries:
        f = e.get("file", "")
        if f.endswith(file_rel) or os.path.normpath(f).endswith(
            os.path.normpath(file_rel)
        ):
            return e
    return None


def split_command(entry):
    if "arguments" in entry:
        return list(entry["arguments"])
    # Older compile_commands.json emitters use a single shell-quoted
    # "command" string instead of "arguments".
    import shlex

    return shlex.split(entry["command"])


def strip_output_and_source(args, source_file):
    """Remove '-o <out>', a bare '-c', and the trailing source-file
    positional from an argument list, leaving the flags the caller appends
    its own -o/-c/-fstack-usage to. The compiler itself (argv[0]) stays —
    the caller's `eval` invokes it directly."""
    out = []
    i = 0
    n = len(args)
    src_base = os.path.basename(source_file)
    while i < n:
        a = args[i]
        if a == "-o":
            i += 2
            continue
        if a == "-c":
            i += 1
            continue
        if a == source_file or os.path.basename(a) == src_base:
            i += 1
            continue
        out.append(a)
        i += 1
    return out


def sh_quote(s):
    if s == "" or any(c in s for c in " \t\n\"'\\$`"):
        return "'" + s.replace("'", "'\\''") + "'"
    return s


def cmd_probe(cc_json_path, file_rel):
    entry = load_entry(cc_json_path, file_rel)
    if entry is None:
        print(f"{file_rel} not found in {cc_json_path}", file=sys.stderr)
        return 77
    args = split_command(entry)
    compiler = args[0]
    with tempfile.TemporaryDirectory() as d:
        probe_c = os.path.join(d, "probe.c")
        with open(probe_c, "w") as f:
            f.write("int velo_frame_budget_probe(void) { return 0; }\n")
        probe_o = os.path.join(d, "probe.o")
        r = subprocess.run(
            [compiler, "-fstack-usage", "-c", probe_c, "-o", probe_o],
            cwd=d,
            capture_output=True,
            text=True,
        )
        probe_su = os.path.join(d, "probe.su")
        if r.returncode != 0 or not os.path.exists(probe_su):
            print(
                f"{compiler} does not support -fstack-usage "
                f"(rc={r.returncode}): {r.stderr.strip()}",
                file=sys.stderr,
            )
            return 77
    print("ok")
    return 0


def cmd_cmd(cc_json_path, file_rel):
    entry = load_entry(cc_json_path, file_rel)
    if entry is None:
        print(f"{file_rel} not found in {cc_json_path}", file=sys.stderr)
        return 1
    args = split_command(entry)
    source = entry.get("file", file_rel)
    stripped = strip_output_and_source(args, source)
    directory = entry.get("directory")
    prefix = f"cd {sh_quote(directory)} && " if directory else ""
    print(prefix + " ".join(sh_quote(a) for a in stripped))
    return 0


def cmd_report(su_path, source_file, budget_s, fatal_s, known_over_s=""):
    budget = int(budget_s)
    fatal = fatal_s != "0"
    known_over = set(known_over_s.split())
    rows = []
    with open(su_path) as f:
        for line in f:
            parts = line.rstrip("\n").split("\t")
            if len(parts) < 3:
                continue
            loc, size_s, kind = parts[0], parts[1], parts[2]
            try:
                size = int(size_s)
            except ValueError:
                continue
            # loc is "path:line:col:function"
            fn = loc.rsplit(":", 1)[-1]
            rows.append((size, fn, loc, kind))
    rows.sort(key=lambda r: -r[0])

    print(f"--- {source_file}: top {min(10, len(rows))} frames "
          f"(of {len(rows)} functions) ---")
    over = []
    for size, fn, loc, kind in rows[:10]:
        flag = " OVER BUDGET" if size >= budget else ""
        print(f"{size:6d}  {fn:<40s} {kind:<16s}{flag}")
    for size, fn, loc, kind in rows:
        if size >= budget:
            over.append((size, fn))

    if over:
        print(
            f"{source_file}: {len(over)} frame(s) at or above "
            f"{budget} bytes:"
        )
        unexpected = []
        for size, fn in over:
            tag = " (known, tracked)" if fn in known_over else ""
            print(f"    {size:6d}  {fn}{tag}")
            if fn not in known_over:
                unexpected.append((size, fn))
        fixed = known_over - {fn for _, fn in over}
        for fn in sorted(fixed):
            print(
                f"    NOTE: {fn} is in the known-over list but is no "
                f"longer over budget -- remove it from the list"
            )
        if not fatal:
            print(f"{source_file}: report-only file, not gated")
            return 0
        if unexpected:
            print(
                f"{source_file}: {len(unexpected)} UNEXPECTED frame(s) "
                f"over budget (not in the known-over list):"
            )
            for size, fn in unexpected:
                print(f"    {size:6d}  {fn}")
            return 1
        return 0
    print(f"{source_file}: every frame under {budget} bytes")
    return 0


def main(argv):
    if len(argv) < 2:
        print("usage: frame_budget_helper.py <probe-cmd|cmd|report> ...",
              file=sys.stderr)
        return 2
    sub = argv[1]
    rest = argv[2:]
    if sub == "probe-cmd":
        return cmd_probe(*rest)
    if sub == "cmd":
        return cmd_cmd(*rest)
    if sub == "report":
        return cmd_report(*rest)
    print(f"unknown subcommand: {sub}", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
