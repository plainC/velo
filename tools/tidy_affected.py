#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Plan (and run) clang-tidy over the translation units a diff affects.

  tidy_affected.py plan <build-dir> <base>
  tidy_affected.py run  <build-dir> <base> <jobs>

`plan` prints key=value lines:

  mode=none|affected|full
  reason=<why, for the verify output>
  affected=<N>      TUs to tidy (affected mode)
  total=<M>         TUs the full gate would tidy
  regex=<R>         run-clang-tidy file filter (affected mode)
  note=<text>       a config change whose whole-tree effect is the nightly's
  base=<rev>        the base the diff was taken against

A TU is affected when its build depfile (<object>.d, the Unix Makefiles /
Ninja -MD output) lists a file the diff changed, or when the TU file itself is
new or changed. Every finding in an affected TU is reported (headers through
.clang-tidy's HeaderFilterRegex), not only the changed lines.

The scope is the `tidy` target's (CMakeLists.txt): src/*.c except *.gen.c,
vm_goto_check_ndebug.c and the vendored zlib, stb_image and libsodium
(src/velo/lib/zlib/, src/velo/lib/stb/, src/velo/lib/sodium/), plus
tests/(unit|integration)/*.c, plus bench/*.c and
tests/bench/*.c (bench/ is in the compile database only on a
-DVELO_BUILD_BENCH=ON build).

Only the nightly tidies the whole tree. A change to the build configuration
or the checks (CONFIG) does not widen the plan: the TUs reading the other
changed files are tidied and the reason names the config file, whose
whole-tree effect is the nightly's. An in-scope TU with no depfile counts as
affected itself. mode=full (the caller falls back to a diff-scoped tidy) only
when the diff or the compile database cannot be read. mode=none when no
in-scope TU lists a changed file of any extension (a docs-only diff; a `.spec`
an X-macro TU includes does count).
A file the build generates from a source outside the depfiles (the stdlib
`.velo` into a build-dir header) is not seen; findings in build dirs are
excluded by .clang-tidy anyway. `run` runs
run-clang-tidy over the affected set and prints its output (exit status of
run-clang-tidy; 10 for mode=full, 11 when run-clang-tidy selected a different
number of files than planned, 0 for mode=none).
"""

import json
import os
import re
import shlex
import subprocess
import sys

SCOPE = re.compile(
    r"^/src/(?!velo/lib/(zlib|stb|sodium)/).*(?<!\.gen)(?<!vm_goto_check_ndebug)\.c$"
    r"|^/tests/(unit|integration)/.*\.c$"
    r"|^/(tests/)?bench/.*\.c$"
)
# Anything that changes how every TU compiles or what the checks are.
CONFIG = re.compile(
    r"(^|/)(CMakeLists\.txt|CMakeMacros\.cmake|\.clang-tidy)$"
    r"|(^|/)cmake/|\.cmake$|\.in$|(^|/)toolchain[^/]*$"
)


def git(root, *args):
    return subprocess.run(
        ["git", "-C", root, *args],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        check=True,
    ).stdout


def changed_files(root, base):
    names = set()
    names.update(
        git(root, "diff", "--name-only", "--no-renames", "-z", base).split("\0")
    )
    names.update(
        git(
            root, "ls-files", "-z", "--others", "--exclude-standard"
        ).split("\0")
    )
    names.discard("")
    return names


def default_base(root):
    """The base tools/upstream_base.sh prints: the one copy of the rule."""
    helper = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                          "upstream_base.sh")
    out = subprocess.run(
        ["sh", helper, root],
        stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
        text=True,
    )
    if out.returncode != 0 or not out.stdout.strip():
        raise subprocess.CalledProcessError(out.returncode or 1, helper)
    return out.stdout.strip()


def depfile_deps(path, directory):
    """The prerequisites a make-style depfile lists, as absolute paths."""
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read().replace("\\\n", " ")
    _, _, rest = text.partition(": ")
    out = set()
    for tok in re.split(r"(?<!\\)\s+", rest):
        tok = tok.replace("\\ ", " ")
        if tok:
            out.add(os.path.realpath(os.path.join(directory, tok)))
    return out


def tu_object(entry):
    """The -o path of a compile-database entry, absolute."""
    directory = entry["directory"]
    if "arguments" in entry:
        args = entry["arguments"]
    else:
        args = shlex.split(entry["command"])
    for i, a in enumerate(args):
        if a == "-o" and i + 1 < len(args):
            return os.path.join(directory, args[i + 1])
    return None


def plan(root, bdir, base):
    root = os.path.realpath(root)
    try:
        if base is None:
            base = default_base(root)
        changed = changed_files(root, base)
    except (subprocess.CalledProcessError, OSError) as e:
        return {"mode": "full", "reason": "the diff cannot be computed: %s" % e}
    res = plan_changed(root, bdir, changed)
    res["base"] = base
    return res


def plan_changed(root, bdir, changed):
    config = sorted(c for c in changed if CONFIG.search(c))
    note = ""
    if config:
        note = "%s changed: its whole-tree effect is the nightly's" % ", ".join(
            config
        )
    if not changed:
        return {"mode": "none", "reason": "the diff is empty"}
    try:
        with open(os.path.join(bdir, "compile_commands.json")) as f:
            db = json.load(f)
    except (OSError, ValueError) as e:
        return {"mode": "full", "reason": "no compile database: %s" % e}
    abs_changed = {os.path.realpath(os.path.join(root, c)) for c in changed}
    # One TU per source file (the database lists some twice); the regex is
    # spelled as run-clang-tidy matches it, the database's own path.
    tus = {}
    for entry in db:
        spelled = os.path.abspath(
            os.path.join(entry["directory"], entry["file"])
        )
        src = os.path.realpath(spelled)
        if SCOPE.search(src.replace(root, "", 1)) and src.startswith(root + "/"):
            tus.setdefault(src, (spelled, entry))
    affected = []
    for src, (spelled, entry) in sorted(tus.items()):
        if src in abs_changed:
            affected.append(spelled)
            continue
        obj = tu_object(entry)
        dep = obj + ".d" if obj else None
        if dep is None or not os.path.exists(dep):
            # nothing says what it reads: it is affected itself
            affected.append(spelled)
            continue
        if depfile_deps(dep, entry["directory"]) & abs_changed:
            affected.append(spelled)
    affected.sort()
    res = {"affected": str(len(affected)), "total": str(len(tus))}
    if note:
        res["note"] = note
    if not affected:
        res.update(
            mode="none",
            reason="no in-scope TU reads a changed file",
        )
        return res
    res.update(
        mode="affected",
        reason="TUs reading a changed file",
        regex="^(" + "|".join(re.escape(a) for a in affected) + ")$",
    )
    return res


def cache_values(build_dir, keys):
    """The found (not NOTFOUND) values of @p keys in build_dir's CMakeCache."""
    found = {}
    try:
        with open(os.path.join(build_dir, "CMakeCache.txt")) as f:
            for line in f:
                name, _, value = line.rstrip("\n").partition("=")
                key = name.split(":", 1)[0]
                if key in keys and value and not value.endswith("NOTFOUND"):
                    found[key] = value
    except OSError:
        pass
    return found


def main(argv):
    if len(argv) < 4 or argv[1] not in ("plan", "run"):
        print(__doc__, file=sys.stderr)
        return 2
    root = git(".", "rev-parse", "--show-toplevel").strip()
    base = argv[3] if argv[3] != "-" else None
    p = plan(root, argv[2], base)
    if argv[1] == "plan":
        for k in ("mode", "reason", "note", "affected", "total", "regex", "base"):
            if k in p:
                print("%s=%s" % (k, p[k]))
        return 0
    if p["mode"] == "full":
        print("tidy_affected: mode=full: %s" % p["reason"], file=sys.stderr)
        return 10
    if p["mode"] == "none":
        return 0
    # The driver and the clang-tidy the build configured (CMakeCache.txt), so
    # a run-clang-tidy beside a clang-tidy that alone is on PATH is found
    # (Homebrew's llvm@21 on the Mac); RUN_CLANG_TIDY still wins.
    cache = cache_values(argv[2], ("RUN_CLANG_TIDY_EXE", "CLANG_TIDY_EXE"))
    exe = os.environ.get("RUN_CLANG_TIDY") or cache.get(
        "RUN_CLANG_TIDY_EXE") or "run-clang-tidy"
    jobs = argv[4] if len(argv) > 4 else "1"
    cmd = [exe, "-p", argv[2], "-j", jobs, "-quiet"]
    if cache.get("CLANG_TIDY_EXE"):
        cmd += ["-clang-tidy-binary", cache["CLANG_TIDY_EXE"]]
    proc = subprocess.run(
        cmd + [p["regex"]],
        cwd=root,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    sys.stdout.write(proc.stdout)
    # Fail closed: a filter that selects fewer files than planned (a path
    # spelled differently from the database's) must not read as a clean run.
    m = re.search(r"for (\d+) files out of", proc.stdout)
    if m is None or int(m.group(1)) != int(p["affected"]):
        print(
            "tidy_affected: error: run-clang-tidy selected %s files, planned %s"
            % (m.group(1) if m else "?", p["affected"]),
            file=sys.stderr,
        )
        return 11
    return proc.returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv))
