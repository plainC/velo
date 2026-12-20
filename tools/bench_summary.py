#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The cross-platform benchmark summary (gitea #1486 step 4): reads a release's
three platform reports, <release-dir>/{linux,windows,macos}/report.md (written
by tools/bench_report.sh or tools/bench_report.py), and writes
<release-dir>/summary.md: the three environment preambles side by side, then
one table per bench (`## bench_*` section of the reports) with the platforms
side by side. A by-hand release tool, never a ladder rung.

    tools/bench_summary.py <release-dir> [--out <file>] [--report NAME=PATH]...
                           [--allow-missing] [--strict]

<release-dir>  e.g. docs/reports/0.1.4; relative to the repo root unless
               absolute. The summary goes to <release-dir>/summary.md.
--out          Another place for the summary (relative to the repo root
               unless absolute).
--report       NAME=PATH reads platform NAME (linux, windows or macos) from
               PATH instead of <release-dir>/NAME/report.md (PATH relative
               to the repo root unless absolute).
--allow-missing  Writes the summary with a platform's report missing (its
               column reads "no report"); without it a missing report is
               refused (exit 1) and nothing is written.
--strict       The release run: exit 1 (after writing the summary) when a
               report is missing, the platforms ran different commits or
               Velo versions, a report names no commit, or one is DIRTY or a
               TRIAL. Unlike runs are listed but do not fail it.

NO NUMBER MASSAGING. A bench's output is free-form text, so rows are paired by
their text, not by a schema: a line's LABEL is its words up to the first token
that starts with a digit (a leading enumerator such as `2.` stays in the
label), and its CELL is the rest of the line as printed, whitespace runs
collapsed. A line is paired across the platforms by (the heading it sits under,
its label, which occurrence of that label it is), so a sweep that reaches
n=32 on one box and n=12 on another gives each its own row. A line with no
label (it starts with a number: a table's first column) pairs by that first
token and its occurrence, so a sweep in its SECOND column pairs by position. Every cell is a
verbatim substring of the line in its platform report, so every number in the
summary is traceable to it; `-` means the platform printed no such line. Lines
with no number are headings (a bold row); a heading that reads differently on
the platforms gets a `(heading as printed)` row with each one's text. A
platform report's own `| Field | Value |` table inside a bench's output (a
bench that prints the preamble again) is left out: the environment table at the
top already holds it.

FLAGS. A row whose platforms ran different commits (the reports' `Git hash
(full)` rows) is flagged MIXED COMMITS in its notes cell, and the summary's
head says so in bold; so are a DIRTY tree, a TRIAL report, differing Velo
versions and unlike runs (the platforms' `Bench CPUs` or `Build type`
differ). A bench a platform's report lacks, or names as not run, killed or
failed, is a note under that bench's heading.

Exit: 0 written; 1 a report missing (without --allow-missing), or --strict and
a flag above; 2 a usage problem or an unreadable report.
"""

import argparse
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PLATFORMS = (("linux", "Linux"), ("windows", "Windows"), ("macos", "macOS"))
SPDX = ("<!-- SPDX-License-Identifier: CC-BY-4.0 -->",
        "<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->")

# What each bench measures, in the summary's order (gitea #1486's families);
# a bench not named here follows, alphabetically, with no line.
FAMILIES = (
    ("bench_lang_eval", "The language: VM and native C per program, engine "
     "phases, process start, daemon mode, HTTP and HTTPS."),
    ("bench_task_park", "Task park/wake cycle."),
    ("bench_multicore", "Multicore scheduler: yield, spawn, ping-pong and "
     "work stealing over a scheduler sweep sized by the box."),
    ("bench_collections", "Collections: hashmap, spsc queue, mailbox, region."),
    ("bench_bulk", "Bulk insert into a ptrie map."),
    ("bench_ptrie", "ptrie: insert, find, walk, replace, reclaim."),
    ("bench_ptrie_writers", "ptrie: concurrent writers."),
    ("bench_ptrie_attempts", "ptrie: commit attempts under contention."),
    ("bench_ptrie_census", "ptrie: node layout census (counts, not times)."),
    ("bench_regex", "Regex scan speed."),
    ("bench_served_dict", "Served vs shared Dict."),
    ("bench_shared_coll", "Shared collections through the language."),
)

HEADING = re.compile(r"^(#{2,6}) (bench_[A-Za-z0-9_]+)(.*)$")
VALUE_TOKEN = re.compile(r"^[-+]?\.?[0-9]")
ENUMERATOR = re.compile(r"^[0-9]+[.)]$")
NO_WORDS = re.compile(r"^[^A-Za-z0-9]*$")


def die(msg, code=2):
    sys.stderr.write(f"bench_summary: {msg}\n")
    sys.exit(code)


def split_line(line):
    """(label, cell) of one output line, whitespace runs collapsed."""
    toks = line.split()
    i = 1 if toks and ENUMERATOR.match(toks[0]) else 0
    while i < len(toks) and not VALUE_TOKEN.match(toks[i]):
        i += 1
    return " ".join(toks[:i]), " ".join(toks[i:])


def parse_report(path):
    """{'fields': [(name, value)], 'title': str, 'sections': {bench: sec}}
    where sec = {'suffix', 'line', 'raw': [(lineno, text)] or None}."""
    try:
        lines = path.read_text(encoding="utf-8",
                               errors="replace").splitlines()
    except OSError as e:
        die(f"cannot read {path}: {e}")
    rep = {"fields": [], "title": "", "sections": {}}
    i = 0
    while i < len(lines) and not lines[i].startswith("# "):
        i += 1
    if i < len(lines):
        rep["title"] = lines[i][2:].strip()
    # The first table is the preamble.
    while i < len(lines) and not lines[i].startswith("|"):
        i += 1
    while i < len(lines) and lines[i].startswith("|"):
        cells = [c.strip() for c in lines[i].strip().strip("|").split("|", 1)]
        if len(cells) == 2 and cells[0] not in ("Field", "---"):
            rep["fields"].append((cells[0], cells[1]))
        i += 1
    # The bench sections: the level of the first `bench_*` heading, so a
    # deeper `Delta vs` subsection of the same names is not one.
    level = None
    fenced = False
    cur = None
    for n, text in enumerate(lines[i:], start=i + 1):
        if text.startswith("```"):
            if fenced:
                fenced = False
                if cur is not None and cur["state"] == "in":
                    cur["state"] = "done"
            else:
                fenced = True
                if cur is not None and cur["state"] == "wait":
                    cur["state"] = "in"
                    cur["raw"] = []
            continue
        if fenced:
            if cur is not None and cur["state"] == "in":
                cur["raw"].append((n, text))
            continue
        m = re.match(r"^(#{1,6}) ", text)
        if not m:
            continue
        depth = len(m.group(1))
        h = HEADING.match(text)
        if h and (level is None or depth == level):
            level = depth
            cur = {"suffix": h.group(3).strip(), "line": n, "raw": None,
                   "state": "wait"}
            rep["sections"].setdefault(h.group(2), cur)
        elif level is not None and depth <= level:
            cur = None
    return rep


def section_entries(raw):
    """A bench's raw output as an ordered list of entries:
    ('head', key, text) for a heading line, ('row', key, label, cell)."""
    out = []
    lines = [t for _, t in raw]
    ctx = ("", 0)
    head_seen = {}
    row_seen = {}
    in_field_table = False
    for idx, text in enumerate(lines):
        if in_field_table:
            if text.startswith("|"):
                continue
            in_field_table = False
        if re.match(r"^\| *Field *\| *Value *\|", text):
            in_field_table = True
            continue
        if not text.strip() or NO_WORDS.match(text):
            continue
        label, cell = split_line(text)
        indented = text[:1].isspace()
        nxt = next((t for t in lines[idx + 1:] if t.strip()), "")
        leads = not indented and nxt[:1].isspace()
        if text.lstrip().startswith("|"):
            # A markdown table's row: its label is the cells before the first
            # number; its column header is a bold row that opens no heading.
            cells = [c.strip() for c in text.strip().strip("|").split("|")]
            n = 0
            while n < len(cells) and not VALUE_TOKEN.match(cells[n]):
                n += 1
            label = " | ".join(cells[:n])
            if n == len(cells):
                k = ("|", ctx, label)
                occ = head_seen.get(k, 0) + 1
                head_seen[k] = occ
                out.append(("head", (k, occ), " ".join(text.split())))
                continue
            cell = text.strip()[1:].split("|", n)[-1].strip()
            cell = " ".join(cell.rstrip("|").split())
        elif not cell or leads:
            hkey = (label if cell else " ".join(text.split()))
            occ = head_seen.get(hkey, 0) + 1
            head_seen[hkey] = occ
            ctx = (hkey, occ)
            out.append(("head", ctx, " ".join(text.split())))
            continue
        # A line with no label pairs by its first token (a table row's first
        # cell): the sweep point of a table whose first column is a number.
        pair = label if label else ("#", cell.split("|")[0].split()[0])
        k = (ctx, pair)
        occ = row_seen.get(k, 0) + 1
        row_seen[k] = occ
        out.append(("row", (ctx, pair, occ), label, cell))
    return out


def entry_key(entry):
    """The key an entry pairs by across the platforms."""
    return (entry[0], entry[1])


def merge_order(seqs):
    """One order holding every key of @p seqs, each sequence's relative order
    kept where they agree (the first sequence is the reference)."""
    order = []
    pos = {}
    for seq in seqs:
        last = -1
        for k in seq:
            if k in pos:
                last = pos[k]
                continue
            order.insert(last + 1, k)
            pos = {key: n for n, key in enumerate(order)}
            last = pos[k]
    return order


def code(text):
    """A table cell's text as a code span: no markdown inside it, `|`
    escaped for the table."""
    if text == "":
        return ""
    text = text.replace("|", "\\|")
    tick = "``" if "`" in text else "`"
    pad = " " if tick == "``" else ""
    return f"{tick}{pad}{text}{pad}{tick}"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("release_dir")
    ap.add_argument("--out", default="")
    ap.add_argument("--report", action="append", default=[])
    ap.add_argument("--allow-missing", action="store_true")
    ap.add_argument("--strict", action="store_true")
    args = ap.parse_args()

    rel = Path(args.release_dir)
    if not rel.is_absolute():
        rel = ROOT / rel
    paths = {p: rel / p / "report.md" for p, _ in PLATFORMS}
    for spec in args.report:
        name, sep, path = spec.partition("=")
        if not sep or name not in paths or not path:
            die(f"--report wants NAME=PATH with NAME one of "
                f"{', '.join(paths)}: '{spec}'")
        paths[name] = Path(path) if Path(path).is_absolute() else ROOT / path
    out = Path(args.out) if args.out else rel / "summary.md"
    if not out.is_absolute():
        out = ROOT / out

    missing = [p for p, _ in PLATFORMS if not paths[p].is_file()]
    if missing and not args.allow_missing:
        for p in missing:
            sys.stderr.write(f"bench_summary: no {p} report at {paths[p]}\n")
        die("a platform report is missing (--allow-missing writes the "
            "summary anyway)", 1)
    reps = {p: parse_report(paths[p]) for p, _ in PLATFORMS
            if p not in missing}
    if not reps:
        die("no platform report to summarise", 1)
    present = [(p, nice) for p, nice in PLATFORMS if p in reps]

    def field(p, name):
        return dict(reps[p]["fields"]).get(name, "")

    # ---- the flags ---------------------------------------------------------
    flags = []
    commit = {p: field(p, "Git hash (full)") or "unknown" for p, _ in present}
    for p, nice in present:
        if commit[p] == "unknown":
            flags.append(f"COMMIT UNKNOWN: the {nice} report names no commit.")
    mixed = len(set(commit.values())) > 1
    if mixed:
        flags.append("MIXED COMMITS: " + ", ".join(
            f"{nice} {commit[p][:9]}" for p, nice in present) +
            ". Every row whose platforms ran different commits is flagged.")
    versions = {field(p, "Velo version") for p, _ in present}
    if len(versions) > 1:
        flags.append("MIXED VELO VERSIONS: " + ", ".join(
            f"{nice} {field(p, 'Velo version')}" for p, nice in present) + ".")
    for p, nice in present:
        if "DIRTY" in field(p, "Git hash"):
            flags.append(f"DIRTY TREE: the {nice} report ran on a tree with "
                         "uncommitted changes.")
        if reps[p]["title"].startswith("TRIAL RUN"):
            flags.append(f"TRIAL: the {nice} report is a trial run "
                         f"({reps[p]['title'].split(' -- ')[0]}).")
    for p, nice in PLATFORMS:
        if p in missing:
            flags.append(f"NO REPORT: {nice} ({paths[p]} is missing).")
    unlike = []
    for name in ("Bench CPUs", "Build type"):
        vals = {field(p, name) for p, _ in present}
        if len(vals) > 1:
            unlike.append(f"{name}: " + "; ".join(
                f"{nice} {field(p, name) or '-'}" for p, nice in present))
    strict_fail = bool(flags)

    # ---- the document ------------------------------------------------------
    rel_link = {p: Path(os.path.relpath(paths[p], out.parent)).as_posix()
                for p, _ in PLATFORMS}
    version = sorted(versions)[0] if len(versions) == 1 else "/".join(
        sorted(versions))
    doc = list(SPDX)
    doc += [f"# Velo {version} benchmark summary: Linux, Windows, macOS", ""]
    doc += ["Written by `tools/bench_summary.py` from " + ", ".join(
        f"[{nice}]({rel_link[p]})" for p, nice in PLATFORMS) + ". "
        "A cell is its platform report's line from the first number on, as "
        "printed (whitespace runs collapsed), next to the line's words up to "
        "that number; `-` means the platform printed no such line. Nothing is "
        "computed, converted or rounded: read a number in its report for its "
        "context. Rows pair by text, so a line whose words differ between the "
        "platforms (a different sweep size, say) is a row of its own.", ""]
    if flags:
        doc += ["**FLAGS**", ""]
        doc += [f"- **{f}**" for f in flags]
        doc += [""]
    if unlike:
        doc += ["UNLIKE RUNS (the platforms differ in how the benches ran; "
                "read a small difference as the setup, not the code):", ""]
        doc += [f"- {u}" for u in unlike]
        doc += [""]

    head_cols = " | ".join(nice for _, nice in PLATFORMS)
    sep_cols = "|".join("---" for _ in PLATFORMS)
    doc += ["## Environment", "", f"| Field | {head_cols} |",
            f"|---|{sep_cols}|"]
    names = merge_order([[k for k, _ in reps[p]["fields"]]
                         for p, _ in present])
    for name in names:
        cells = [code(field(p, name)) if p in reps else "no report"
                 for p, _ in PLATFORMS]
        doc.append(f"| {name} | " + " | ".join(cells) + " |")
    doc.append("")

    benches = set()
    for p, _ in present:
        benches.update(reps[p]["sections"])
    known = [b for b, _ in FAMILIES]
    order = [b for b in known if b in benches] + sorted(benches - set(known))
    blurb = dict(FAMILIES)
    flagged_rows = 0
    for bench in order:
        doc += [f"## {bench}", ""]
        if bench in blurb:
            doc += [blurb[bench], ""]
        srcs = []
        notes = []
        entries = {}
        for p, nice in PLATFORMS:
            sec = reps.get(p, {}).get("sections", {}).get(bench)
            if p not in reps:
                srcs.append(f"{nice}: no report")
            elif sec is None:
                srcs.append(f"{nice}: not in its report")
            else:
                srcs.append(f"[{nice}]({rel_link[p]}) line {sec['line']}")
                if sec["suffix"]:
                    notes.append(f"{nice}: {sec['suffix'].lstrip('- ')}")
                if sec["raw"] is not None:
                    entries[p] = section_entries(sec["raw"])
                elif not sec["suffix"]:
                    notes.append(f"{nice}: no output in its report")
        doc += ["Source: " + "; ".join(srcs) + ".", ""]
        if notes:
            doc += [f"- {n}" for n in notes] + [""]
        if not entries:
            continue
        by_p = {p: {entry_key(e): e for e in ents}
                for p, ents in entries.items()}
        keys = merge_order([[entry_key(e) for e in entries[p]]
                            for p, _ in PLATFORMS if p in entries])
        doc += [f"| Row | {head_cols} | Notes |", f"|---|{sep_cols}|---|"]
        for k in keys:
            have = [p for p, _ in PLATFORMS if k in by_p.get(p, {})]
            note = []
            absent = [nice for p, nice in PLATFORMS
                      if p in entries and p not in have]
            if absent:
                note.append("not on " + ", ".join(absent))
            if k[0] == "row" and len({commit[p] for p in have}) > 1:
                note.append("**MIXED COMMITS**")
                flagged_rows += 1
            if k[0] == "head":
                texts = {p: by_p[p][k][2] for p in have}
                first = texts[have[0]]
                blank = " | " * len(PLATFORMS)
                doc.append(f"| **{code(first)}** |{blank}"
                           f"{'; '.join(note)} |")
                if len(set(texts.values())) > 1:
                    cells = [code(texts[p]) if p in texts else "-"
                             for p, _ in PLATFORMS]
                    doc.append("| (heading as printed) | " +
                               " | ".join(cells) + " |  |")
                continue
            label = by_p[have[0]][k][2]
            pair, occ = k[1][1], k[1][2]
            shown = (code(label) if label else
                     f"(starts {code(pair[1])}, #{occ})")
            cells = [code(by_p[p][k][3]) if p in have else "-"
                     for p, _ in PLATFORMS]
            doc.append(f"| {shown} | " + " | ".join(cells) +
                       f" | {'; '.join(note)} |")
        doc.append("")

    doc += ["## How to reproduce", "", "```sh",
            "tools/bench_summary.py " +
            Path(os.path.relpath(rel, ROOT)).as_posix() + " --strict", "```"]
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text("\n".join(doc) + "\n", encoding="utf-8", newline="\n")
    sys.stderr.write(f"bench_summary: wrote {out}\n")
    for f in flags:
        sys.stderr.write(f"bench_summary: {f}\n")
    if mixed:
        sys.stderr.write(f"bench_summary: {flagged_rows} rows flagged MIXED "
                         "COMMITS\n")
    if missing and args.strict:
        return 1
    return 1 if args.strict and strict_fail else 0


if __name__ == "__main__":
    sys.exit(main())
