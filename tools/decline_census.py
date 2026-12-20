#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Helper for tools/decline_census.sh (gitea #326) — the two parts of the
census that are painful in POSIX sh: pulling one standalone program out of
each `# @case` block in tests/lang_cases/*.velo, and aggregating the JSON
Lines `--decline-report` fragments the shell driver collects for every
corpus program into totals, a rule-ID breakdown, and (against a checked-in
baseline) a delta. The shell driver OWNS every `velo` invocation (so every
one goes through the shared memcap cage — see its own header); this file
never launches `velo` itself.

Subcommands (all print to stdout; a caller-facing message on stderr):
  extract-cases <lang_cases_dir> <out_dir> <repo_root>
      For every `# @case <name>` block in every `<lang_cases_dir>/*.velo`
      (and `<lang_cases_dir>/<group>/*.velo`, a group split into a directory),
      either write it as a standalone `<out_dir>/lang_cases__<group>__
      <name>.velo` and print `WROTE\\t<path>\\t<group>\\t<name>`, or print
      `SKIP\\t<reason>\\t<group>\\t<name>` for a block that is not a program
      (no `task main(`) or that imports a module this extractor cannot
      resolve on its own (anything outside the embedded stdlib list under
      `<repo_root>/src/velo/lang/stdlib/` — a case importing a sibling
      TEST fixture would need that fixture written beside it, which no case
      does today; see test_velo_load.h's own comment).
  aggregate --manifest <path> [--baseline <path>] [--write-report <path>]
            [--write-baseline]
      Reads the shell driver's manifest (TSV: category, label, outcome,
      report-path-or-'-') plus every referenced JSON-Lines report fragment,
      and prints a markdown census: totals by outcome/category, then every
      distinct rule ID by DECLINE COUNT (descending), each with up to 5
      example programs. `--baseline` (default docs/reports/declines-
      baseline.json, if present) adds a delta section — new/gone rules and
      count changes since that file was written. `--write-report` also
      writes the same markdown to a file (for the dated snapshot under
      docs/reports/); `--write-baseline` overwrites the baseline file with
      this run's counts, for the NEXT run to diff against.
"""

import argparse
import json
import re
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

IMPORT_RE = re.compile(
    r"^\s*(?:from\s+([A-Za-z_][\w.]*)\s+import\b|import\s+([A-Za-z_][\w.]*))",
    re.M,
)
CASE_MARKER_RE = re.compile(r"^# @case (\S+)\s*$", re.M)
MAIN_RE = re.compile(r"^task main\s*\(", re.M)
# Every domain.velo docstring opens with `"""` (parser.c's `docstring_ok`
# makes this TOTAL — a plain `"..."` or an f-string in a docstring position
# is a parse error), so a non-greedy DOTALL strip of `"""..."""` spans is a
# sound, bounded way to keep IMPORT_RE off PROSE. Review finding (gitea
# #326): `tests/lang_cases/meta.velo`'s `spawn_priority_on_a_coroutine_
# extern` case has a real `task main(` and no import at all, but its
# docstring's line-wrapped text "...and lets this case avoid the\n    import
# that the direct-parse harness..." put "import that" at the START of a
# physical line, which IMPORT_RE (with no notion of what is prose vs. code)
# matched as `import that` and mis-skipped the case as an unresolved
# import — silently dropping a real program from the native/declined counts
# into a misleadingly-named skip bucket.
DOCSTRING_RE = re.compile(r'""".*?"""', re.S)


def stdlib_module_names(repo_root: Path) -> set:
    """Every stdlib module path and each one's head segment (an import
    names `gpu.cuda` and is resolved by its head), from the ONE lister,
    tools/stdlib_files.sh."""
    out = subprocess.run(
        ["sh", str(Path(__file__).resolve().parent / "stdlib_files.sh"),
         str(repo_root)], capture_output=True, text=True, check=True).stdout
    names = set()
    for line in out.splitlines():
        dotted = line.split("\t")[1]
        names.add(dotted)
        names.add(dotted.split(".")[0])
    return names


def extract_cases(lang_cases_dir: Path, out_dir: Path, repo_root: Path):
    out_dir.mkdir(parents=True, exist_ok=True)
    stdlib_names = stdlib_module_names(repo_root)
    rows = []
    # A group is `<group>.velo` or a `<group>/` directory of `.velo` files
    # (a group split by concern, e.g. codegen/) -- each member is read on its
    # own, so a case still ends at the next marker or the end of ITS file
    # (tests/test_velo_case.h's boundaries).
    members = [(p.stem, p) for p in lang_cases_dir.glob("*.velo")]
    members += [(d.name, p) for d in lang_cases_dir.iterdir() if d.is_dir()
                for p in d.glob("*.velo")]
    for group, group_file in sorted(members, key=lambda gp: str(gp[1])):
        text = group_file.read_text()
        markers = list(CASE_MARKER_RE.finditer(text))
        for i, m in enumerate(markers):
            name = m.group(1)
            start = m.end() + 1  # past the marker's own newline
            end = markers[i + 1].start() if i + 1 < len(markers) else len(text)
            body = text[start:end]
            if MAIN_RE.search(body) is None:
                rows.append(("SKIP", "no_main", group, name))
                continue
            # Scan for imports OUTSIDE docstrings only — see DOCSTRING_RE's
            # own comment for the false positive this closes.
            code_only = DOCSTRING_RE.sub("", body)
            unresolved = sorted({
                (a or b).split(".")[0]
                for a, b in IMPORT_RE.findall(code_only)
            } - stdlib_names)
            if unresolved:
                rows.append(
                    ("SKIP", "unresolved_import_" + "_".join(unresolved), group,
                     name))
                continue
            fname = f"lang_cases__{group}__{name}.velo"
            path = out_dir / fname
            path.write_text(body)
            rows.append(("WROTE", str(path), group, name))
    for verb, a, b, c in rows:
        print(f"{verb}\t{a}\t{b}\t{c}")


def load_reports(manifest_path: Path):
    """Returns (outcome_counts, category_counts, rule_counter, rule_examples)
    -- rule_counter maps rule ID -> decline COUNT (records, not programs: one
    program's cascade contributes several), rule_examples maps rule ID -> a
    list of up to 5 (program, decl, line) triples, first-seen order."""
    outcome_counts = Counter()
    category_counts = defaultdict(Counter)
    rule_counter = Counter()
    rule_examples = defaultdict(list)
    rule_message = {}
    total_programs = 0
    with manifest_path.open(newline="") as mf:
        for line in mf:
            line = line.rstrip("\n")
            if not line:
                continue
            parts = line.split("\t")
            if len(parts) != 4:
                raise ValueError(f"malformed manifest row: {line!r}")
            category, label, outcome, report_path = parts
            total_programs += 1
            outcome_counts[outcome] += 1
            category_counts[category][outcome] += 1
            if report_path == "-" or not report_path:
                continue
            rp = Path(report_path)
            if not rp.exists():
                # A program that declined/natived still gets an empty file
                # from --decline-report (see codegen.h); a MISSING one is the
                # shell driver failing to write it at all -- a tool bug, not
                # a census fact, so this is loud rather than silently
                # treated as zero declines.
                raise FileNotFoundError(
                    f"manifest names report '{report_path}' for {label!r} "
                    "which does not exist")
            with rp.open() as rf:
                for jline in rf:
                    jline = jline.strip()
                    if not jline:
                        continue
                    rec = json.loads(jline)
                    rule = rec.get("rule", "?")
                    rule_counter[rule] += 1
                    rule_message.setdefault(rule, rec.get("message", ""))
                    if len(rule_examples[rule]) < 5:
                        # The manifest's own LABEL, never the record's "file"
                        # field: for a tests/lang_cases/*.velo entry, "file"
                        # is the extracted case's throwaway scratch path
                        # (gone by the time anyone reads this report), while
                        # LABEL is the durable "lang_cases/<group>/<name>"
                        # identity the manifest already carries for every
                        # other purpose. For every other corpus the two agree
                        # (the real repo-relative path is what was compiled).
                        rule_examples[rule].append(
                            (label, rec.get("decl"), rec.get("line")))
    return (total_programs, outcome_counts, category_counts, rule_counter,
            rule_examples, rule_message)


def render_markdown(total_programs, outcome_counts, category_counts,
                    rule_counter, rule_examples, rule_message, delta=None):
    lines = []
    lines.append("# domain.velo C-backend decline census (gitea #326)")
    lines.append("")
    native = outcome_counts.get("native", 0)
    declined = outcome_counts.get("declined", 0)
    lines.append(f"Programs considered: **{total_programs}**")
    lines.append(f"  - native (fully lowers): **{native}**")
    lines.append(f"  - declined (at least one gate refused): **{declined}**")
    other = total_programs - native - declined
    if other:
        lines.append(f"  - other outcome (skipped/error/killed): **{other}**")
    lines.append("")
    lines.append("## By category")
    lines.append("")
    lines.append("| category | native | declined | other | total |")
    lines.append("|---|---|---|---|---|")
    for cat in sorted(category_counts):
        c = category_counts[cat]
        cn = c.get("native", 0)
        cd = c.get("declined", 0)
        ctot = sum(c.values())
        cother = ctot - cn - cd
        lines.append(f"| {cat} | {cn} | {cd} | {cother} | {ctot} |")
    lines.append("")
    lines.append("## Outcomes")
    lines.append("")
    lines.append("| outcome | count |")
    lines.append("|---|---|")
    for outcome, n in outcome_counts.most_common():
        lines.append(f"| {outcome} | {n} |")
    lines.append("")
    lines.append("## Decline rules, by DECLINE-RECORD count (a program's "
                 "cascade counts once per gate, not once per program)")
    lines.append("")
    lines.append("| rule | count | message | example programs |")
    lines.append("|---|---|---|---|")
    for rule, n in rule_counter.most_common():
        examples = ", ".join(
            f"{p}" + (f"@{ln}" if ln else "")
            for p, _decl, ln in rule_examples[rule])
        msg = rule_message.get(rule, "").replace("|", "\\|")
        if len(msg) > 100:
            msg = msg[:97] + "..."
        lines.append(f"| `{rule}` | {n} | {msg} | {examples} |")
    lines.append("")
    if delta is not None:
        lines.append("## Delta vs baseline")
        lines.append("")
        new_rules, gone_rules, changed = delta
        if not new_rules and not gone_rules and not changed:
            lines.append("No change since the baseline.")
        else:
            if new_rules:
                lines.append("**New rules** (not in the baseline):")
                for r in sorted(new_rules):
                    lines.append(f"  - `{r}`: {rule_counter[r]}")
            if gone_rules:
                lines.append("**Rules no longer firing** (were in the "
                             "baseline, absent now):")
                for r in sorted(gone_rules):
                    lines.append(f"  - `{r}`")
            if changed:
                lines.append("**Count changes:**")
                for r, (old, new) in sorted(changed.items()):
                    lines.append(f"  - `{r}`: {old} -> {new}")
        lines.append("")
    return "\n".join(lines) + "\n"


def compute_delta(rule_counter, baseline_path: Path):
    if not baseline_path.exists():
        return None
    if not rule_counter:
        # tests/lang_cases/ (where virtually every decline record comes
        # from) is opt-in (see decline_census.sh's own cost comment) — the
        # DEFAULT ctest rung sweeps only corpora the ladder already forces
        # fully native, so its rule_counter is always empty. Reading that as
        # "every one of the baseline's rules stopped firing" would be a
        # false alarm every single run, not a real delta; only a run that
        # actually swept the corpus that can produce a rule has anything
        # honest to diff against the baseline.
        return None
    baseline = json.loads(baseline_path.read_text())
    base_rules = baseline.get("rules", {})
    cur_rules = set(rule_counter)
    old_rules = set(base_rules)
    new_rules = cur_rules - old_rules
    gone_rules = old_rules - cur_rules
    changed = {}
    for r in cur_rules & old_rules:
        old_n = base_rules[r]
        new_n = rule_counter[r]
        if old_n != new_n:
            changed[r] = (old_n, new_n)
    return (new_rules, gone_rules, changed)


def cmd_aggregate(args):
    (total_programs, outcome_counts, category_counts, rule_counter,
     rule_examples, rule_message) = load_reports(Path(args.manifest))
    baseline_path = Path(args.baseline)
    delta = compute_delta(rule_counter, baseline_path)
    report = render_markdown(total_programs, outcome_counts, category_counts,
                             rule_counter, rule_examples, rule_message, delta)
    print(report)
    if args.write_report:
        Path(args.write_report).write_text(report)
        print(f"(written to {args.write_report})", file=sys.stderr)
    if args.write_baseline:
        baseline_path.parent.mkdir(parents=True, exist_ok=True)
        baseline_path.write_text(json.dumps(
            {"total_programs": total_programs,
             "outcomes": dict(outcome_counts),
             "rules": dict(rule_counter)},
            indent=2, sort_keys=True) + "\n")
        print(f"(baseline written to {baseline_path})", file=sys.stderr)
    return 0


def main(argv):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest="cmd", required=True)

    pe = sub.add_parser("extract-cases")
    pe.add_argument("lang_cases_dir")
    pe.add_argument("out_dir")
    pe.add_argument("repo_root")

    pa = sub.add_parser("aggregate")
    pa.add_argument("--manifest", required=True)
    pa.add_argument("--baseline", default="docs/reports/declines-baseline.json")
    pa.add_argument("--write-report", default=None)
    pa.add_argument("--write-baseline", action="store_true")

    args = p.parse_args(argv)
    if args.cmd == "extract-cases":
        extract_cases(Path(args.lang_cases_dir), Path(args.out_dir),
                      Path(args.repo_root))
        return 0
    if args.cmd == "aggregate":
        return cmd_aggregate(args)
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
