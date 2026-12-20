#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Measure which archive members a native velo app links.

Emits C for every program of the corpus (each `# @case` of tests/lang_cases,
examples/, apps-velo/, modules/), appends the host driver, compiles it and
links it with a link map, then reports the union of the archive members the
maps name and of the velo headers the compiles read.

Foreign libraries (`@extern`, OpenSSL, CBLAS) are left unresolved on purpose:
the question is which of OUR objects a program pulls, and an uninstalled
library must not take a program out of the measurement. An unresolved velo_
symbol is different: that row's status is `undef`, so a run against the runtime
archives alone proves none of them reaches further.

Usage: runtime_census.py [--cc CC] [--jobs N] [--limit N] [--only REGEX]
                         [--emit-flags F] [--strict] [--out FILE]
                         <velo-binary> <repo-root> <archive>...

--cc may name a cross compiler; the emit still runs the native velo binary.
--emit-flags adds to the `--emit-c` line (`--trace-gen` links gen_trace.c).
--strict links the documented line instead: the archives, -lm -lpthread and
`velo --link-libs`, every symbol resolved, so a row the flag owes shows as `ld`
and the exit status is 1. Native only: a cross link would read the host's rows.
--out writes one JSON row per program for a later query. Every emit, compile
and link runs in a 2 GiB cgroup cage with a wall clock; jobs are capped at 4.
"""
import argparse
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

MEMBER_RE = re.compile(r"^(\S*?([^/\s]+\.a))\(([^)]+)\)")
UNDEF_RE = re.compile(r"undefined reference to `(?:__imp_)?(velo_\w+)'")


def scratch_root(root):
    """The one copy of the scratch-root rule is tools/scratch_root.sh."""
    path = subprocess.run(
        ["sh", "-c", '. "$0"; printf %s "$VELO_SCRATCH"',
         os.path.join(root, "tools/scratch_root.sh")],
        capture_output=True,
        text=True,
        check=True,
    ).stdout.strip()
    if not path:
        sys.exit("runtime_census: tools/scratch_root.sh named no directory")
    return path


def corpus(root):
    """Yield (label, source path or None, case text or None)."""
    casedir = os.path.join(root, "tests/lang_cases")
    for dirpath, _, names in sorted(os.walk(casedir)):
        for name in sorted(names):
            if not name.endswith(".velo"):
                continue
            path = os.path.join(dirpath, name)
            with open(path, encoding="utf-8") as f:
                text = f.read()
            rel = os.path.relpath(path, casedir)
            for block in text.split("\n# @case ")[1:]:
                head, _, body = block.partition("\n")
                yield f"case:{rel}:{head.strip()}", None, body + "\n"
    for sub in ("examples", "apps-velo", "modules"):
        for dirpath, _, names in sorted(os.walk(os.path.join(root, sub))):
            for name in sorted(names):
                if not name.endswith(".velo"):
                    continue
                path = os.path.join(dirpath, name)
                with open(path, encoding="utf-8") as f:
                    if not re.search(r"^task main\s*\(", f.read(), re.M):
                        continue
                yield os.path.relpath(path, root), path, None


STEP = r"""
cd "$1" || exit 90
ulimit -c 0
"$VELO" --emit-c $EMIT_FLAGS "$2" >prog.c 2>emit.err || exit 10
printf '\n' >>prog.c
cat "$DRIVER" >>prog.c
$CC -std=c11 -w -O0 -MMD -MF prog.d -I "$INCDIR" -c prog.c -o prog.o 2>cc.err || exit 11
if [ "$STRICT" = 1 ]; then
    "$VELO" --link-libs "$2" >libs.txt 2>ld.err || exit 12
    extra=$(head -c 4096 libs.txt | tr '\n' ' ')
fi
$CC prog.o -Wl,--start-group $LIBS -Wl,--end-group -lm -lpthread $extra \
    -Wl,-Map=prog.map $UNRESOLVED -o prog.bin 2>ld.err || exit 12
"""


def parse_map(path):
    """Return {member: requesting 'file(symbol)'} from a GNU ld map."""
    members = {}
    with open(path, encoding="utf-8", errors="replace") as f:
        pending = None
        for line in f:
            if line.startswith("Archive member included"):
                pending = ""
                continue
            if pending is None:
                continue
            if line.startswith(("Discarded input", "Memory Configuration",
                                "Allocating common", "Linker script")):
                break
            m = MEMBER_RE.match(line)
            if m:
                pending = f"{m.group(2)}:{m.group(3)}"
                rest = line.split(None, 1)
                if len(rest) > 1 and pending:
                    members[pending] = rest[1].strip()
                    pending = ""
            elif pending and line.strip():
                members[pending] = line.strip()
                pending = ""
    return {k: v for k, v in members.items() if ".a:" in k}


def velo_headers(path):
    """The velo/... headers a compile's depfile names."""
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    return sorted(set(re.findall(r"include/(velo/\S+\.h)", text)))


def one(args, tmproot, env, item):
    label, path, text = item
    work = tempfile.mkdtemp(prefix="c_", dir=tmproot)
    row = {"label": label, "status": "ok", "members": {}}
    try:
        if text is not None:
            path = os.path.join(work, "case.velo")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
        script = os.path.join(tmproot, "step.sh")
        cmd = ["timeout", "300", "systemd-run", "--user", "--scope",
               "-p", "MemoryMax=2G", "-p", "MemorySwapMax=0",
               "-p", "OOMPolicy=continue", "--quiet", "--",
               "sh", script, work, path]
        rc = subprocess.run(cmd, env=env, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL, cwd=work).returncode
        if rc == 0:
            row["members"] = parse_map(os.path.join(work, "prog.map"))
            row["headers"] = velo_headers(os.path.join(work, "prog.d"))
            with open(os.path.join(work, "ld.err"), errors="replace") as f:
                undef = sorted(set(UNDEF_RE.findall(f.read(1 << 22))))
            if undef:
                row["status"] = "undef"
                row["why"] = " ".join(undef[:20])
            return row
        names = {10: ("emit", "emit.err"), 11: ("cc", "cc.err"),
                 12: ("ld", "ld.err")}
        stage, errfile = names.get(rc, (f"rc{rc}", None))
        row["status"] = stage
        if errfile:
            with open(os.path.join(work, errfile), errors="replace") as f:
                row["why"] = f.read(600)
        return row
    finally:
        shutil.rmtree(work, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--cc", default=os.environ.get("CC", "cc"))
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--only", default="")
    ap.add_argument("--out", default="")
    ap.add_argument("--emit-flags", default="")
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("velo")
    ap.add_argument("root")
    ap.add_argument("archives", nargs="+")
    args = ap.parse_args()
    root = os.path.abspath(args.root)
    jobs = max(1, min(args.jobs, 4))
    items = list(corpus(root))
    if args.only:
        rx = re.compile(args.only)
        items = [i for i in items if rx.search(i[0])]
    if args.limit:
        items = items[: args.limit]

    tmproot = tempfile.mkdtemp(prefix="velo_census_", dir=scratch_root(root))
    with open(os.path.join(tmproot, "step.sh"), "w") as f:
        f.write(STEP)
    env = dict(os.environ)
    env.update(VELO=os.path.abspath(args.velo),
               DRIVER=os.path.join(root, "tests/system/codegen_driver.c"),
               CC=args.cc, INCDIR=os.path.join(root, "include"),
               LIBS=" ".join(os.path.abspath(a) for a in args.archives),
               UNRESOLVED="" if args.strict else "-Wl,--noinhibit-exec",
               STRICT="1" if args.strict else "0",
               EMIT_FLAGS=args.emit_flags)
    rows = []
    try:
        with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
            for row in pool.map(lambda i: one(args, tmproot, env, i), items):
                rows.append(row)
    finally:
        shutil.rmtree(tmproot, ignore_errors=True)
    if args.out:
        with open(args.out, "w", encoding="utf-8") as f:
            for row in rows:
                f.write(json.dumps(row) + "\n")

    status = {}
    union = {}
    headers = set()
    for row in rows:
        headers.update(row.get("headers", ()))
        status[row["status"]] = status.get(row["status"], 0) + 1
        for member in row["members"]:
            union[member] = union.get(member, 0) + 1
    print("programs:", len(rows), " ".join(
        f"{k}={v}" for k, v in sorted(status.items())))
    for member in sorted(union):
        print(f"{member} {union[member]}")
    for header in sorted(headers):
        print(f"header {header}")
    return 1 if args.strict and status.get("ld") else 0


if __name__ == "__main__":
    sys.exit(main())
