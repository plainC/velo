#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Function-level questions about this repo's C, so a reader need not open it.

    c_query.py outline <file>...    every function and type, with no bodies
    c_query.py find <regex>         the functions and types whose name matches
    c_query.py slice <name>         one function or type, verbatim
    c_query.py callers <name>       every site in the linked C that calls or
                                    names a function; tests are not searched
    c_query.py callees <name>       what a function calls, with signatures
    c_query.py selfcheck            the index against the source (the gate)

<name> is a function, or `<file>:<name>` when two statics share it. See
docs/dev/c-query.md for the answers. Everything printed is sorted and relative
to the repository; exit 0 answered, 1 no answer (one line on stderr), 3 answered
without the translation units a `not indexed:` line counts, 77 no index can be
built here (no gcc, no compile database): grep still works.

What exists and who calls whom is gcc's -fcallgraph-info over the compile
database. The source is read only where the compiler's location leads, and that
relies on clang-format: a function's body ends at the first `}` in column 0.
"""
import argparse
import bisect
import functools
import hashlib
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

EXIT_OK = 0
EXIT_REFUSED = 1
EXIT_PARTIAL = 3
EXIT_NO_INDEX = 77

OBJC_SUFFIXES = (".m", ".mm")
SOURCE_SUFFIXES = (".c", ".h", ".inc", ".spec")
# Not C the program links: no index entry, no stat for the stamp.
PRUNED_DIRS = {"tests", "docs", "examples", "bench", "apps-velo", "tools"}
# Past this a slice prints the function's map and not its body.
SLICE_MAX_LINES = 300
# -O0 drops an unused static inline; keeping it keeps a header's helpers.
# Lax vector conversions: Apple's vecLib headers (Accelerate) convert between
# vector types the way clang allows and gcc refuses.
GCC_FLAGS = (
    "-w",
    "-flax-vector-conversions",
    "-O0",
    "-g0",
    "-fcallgraph-info",
    "-fkeep-inline-functions",
    "-fkeep-static-functions",
)
TU_SECONDS = 120
TIMED_OUT = 124
ERROR_BYTES = 4096

NODE = re.compile(r'^node: \{ title: "(.*?)" label: "(.*?)\\n(.*?):(\d+):(\d+)')
EDGE = re.compile(
    r'^edge: \{ sourcename: "(.*?)" targetname: "(.*?)" '
    r'label: "(.*?):(\d+):(\d+)"'
)
TYPE_OPEN = re.compile(r"^(?:typedef )?(struct|union|enum)\s+(\w+)?\s*\{\s*$")
TYPE_CLOSE = re.compile(r"^\}\s*(\w+)?\s*;\s*$")
TYPEDEF_LINE = re.compile(r"^typedef .*?\(?\*?(\w+)\)?(?:\(.*\))?;\s*$")
MACRO = re.compile(r"^#\s*define\s+(\w+)")
CASE_LABEL = re.compile(r"^\s+case\s+([\w:]+)\s*:")
# A declaration's name: on a line starting in column 0, which no call does.
DECLARES = re.compile(r"^(?:[A-Za-z_][\w ]*[ *]+)?(\w+)\(")
FORWARD = re.compile(r"^typedef (?:struct|union|enum) (\w+) \w+;")


class NoIndex(Exception):
    """An index cannot be built on this box."""


class Refused(Exception):
    """The question has no answer."""


def plural(n, noun):
    return f"{n} {noun}{'' if n == 1 else 's'}"


def die_refused(message):
    raise Refused(message)


def blank_noise(text):
    """@p text with comments and string and character literals turned to spaces,
    newlines and columns kept. One pass over the file, since a line alone cannot
    say whether it is inside a comment."""
    out = list(text)
    i = 0
    n = len(text)

    def blank(start, end):
        for k in range(start, end):
            if out[k] != "\n":
                out[k] = " "

    while i < n:
        two = text[i : i + 2]
        if two == "/*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            blank(i, end)
            i = end
        elif two == "//":
            end = text.find("\n", i)
            end = n if end < 0 else end
            blank(i, end)
            i = end
        elif text[i] in "\"'":
            quote = text[i]
            j = i + 1
            while j < n and text[j] not in (quote, "\n"):
                j += 2 if text[j] == "\\" else 1
            blank(i, min(j + 1, n))
            i = j + 1
        else:
            i += 1
    return "".join(out)


@functools.lru_cache(maxsize=None)
def real_path(path):
    """@p path with symlinks resolved, as the root is: the fallback for a path
    that lands outside the root only lexically (on macOS /var is /private/var,
    so a database written under /var/tmp names files the root spells
    /private/var/tmp). A symlinked build/ inside the root keeps its own name."""
    return os.path.realpath(path)


class Tree:
    """The source text, one read per file, paths relative to the root."""

    def __init__(self, root):
        self.root = root
        self.cache = {}
        self.blanked = {}

    def lines(self, rel):
        if rel not in self.cache:
            with open(
                os.path.join(self.root, rel), encoding="utf-8", errors="replace"
            ) as f:
                self.cache[rel] = f.read().split("\n")
        return self.cache[rel]

    def code(self, rel):
        """@p rel's lines with comments and literals blanked, columns kept."""
        if rel not in self.blanked:
            self.blanked[rel] = blank_noise(
                "\n".join(self.lines(rel))
            ).split("\n")
        return self.blanked[rel]

    def rel(self, path, cwd=None):
        """@p path relative to the root, or None for a file outside it."""
        full = os.path.normpath(os.path.join(cwd or self.root, path))
        inside = os.path.relpath(full, self.root)
        if inside.startswith(".."):
            inside = os.path.relpath(real_path(full), self.root)
        return None if inside.startswith("..") else inside

    def spec(self, path):
        """A file a user named: from the root, or else from the cwd."""
        for base in (self.root, os.getcwd()):
            rel = self.rel(path, base)
            if rel is not None and os.path.isfile(os.path.join(self.root, rel)):
                return rel
        return None

    def files(self, generated=False):
        out = []
        for here, dirs, names in os.walk(self.root):
            dirs[:] = sorted(
                d
                for d in dirs
                if not d.startswith((".", "build")) and d not in PRUNED_DIRS
            )
            for n in sorted(names):
                if n.endswith(SOURCE_SUFFIXES) and (
                    generated or ".gen." not in n
                ):
                    out.append(os.path.relpath(os.path.join(here, n), self.root))
        return out


def compile_entries(tree, db_path):
    """The compile database's translation units under the root, one per file."""
    try:
        with open(db_path, encoding="utf-8") as f:
            db = json.load(f)
    except (OSError, ValueError) as e:
        raise NoIndex(f"no compile database: {e}") from e
    seen = {}
    for e in db if isinstance(db, list) else [None]:
        if (
            not isinstance(e, dict)
            or "file" not in e
            or not os.path.isdir(e.get("directory", ""))
            or not ("arguments" in e or "command" in e)
        ):
            raise NoIndex("the compile database is malformed")
        rel = tree.rel(e["file"], e["directory"])
        top = None if rel is None else rel.split(os.sep)[0]
        # Of a build dir's units only the emitted modules (*.gen.c) are kept:
        # they include the runtime cg headers no hand-written unit reaches;
        # the test fixtures there are not the tree's code.
        built = top is not None and top.startswith("build")
        # Objective-C units (src/velo/lib/metal.m, macOS only) are not C: gcc
        # cannot parse the Foundation headers' blocks (`^`), so none is indexed.
        if rel is not None and rel.endswith(OBJC_SUFFIXES):
            continue
        if top is None or top in PRUNED_DIRS or (
            built and ".gen." not in os.path.basename(rel)
        ):
            continue
        seen.setdefault(rel, e)
    return sorted(seen.items())


def compile_argv(entry, out, gcc):
    """@p entry's flags, compiled by @p gcc to @p out with a call graph."""
    argv = entry.get("arguments") or shlex.split(entry["command"])
    keep = []
    i = 1
    while i < len(argv):
        a = argv[i]
        if a in ("-o", "-MF", "-MT", "-MQ"):
            i += 2
            continue
        if a not in ("-c", "-MD", "-MMD", "-flto") and not a.startswith("-O"):
            if not a.startswith("-g"):
                keep.append(a)
        i += 1
    return [gcc, *keep, *GCC_FLAGS, "-c", "-o", out]


def compile_one(job):
    rel, entry, base, gcc = job
    with open(base + ".err", "w+b") as err:
        try:
            done = subprocess.run(
                compile_argv(entry, base + ".o", gcc),
                cwd=entry["directory"],
                stdin=subprocess.DEVNULL,
                stdout=subprocess.DEVNULL,
                stderr=err,
                timeout=TU_SECONDS,
                check=False,
            )
            status = done.returncode
        except subprocess.TimeoutExpired:
            status = TIMED_OUT
        err.seek(0)
        text = err.read(ERROR_BYTES).decode("utf-8", "replace")
    first = next((x for x in text.split("\n") if ": error" in x), "")
    return rel, status, first, base + ".ci", entry["directory"]


def stamp_of(tree, db_path):
    h = hashlib.sha256()
    for rel in tree.files(generated=True):
        st = os.stat(os.path.join(tree.root, rel))
        h.update(f"{rel} {st.st_mtime_ns} {st.st_size}\n".encode())
    h.update(str(os.stat(db_path).st_mtime_ns).encode())
    for rel, _ in compile_entries(tree, db_path):
        if rel.startswith("build"):
            try:
                st = os.stat(os.path.join(tree.root, rel))
            except OSError:
                continue
            h.update(f"{rel} {st.st_mtime_ns} {st.st_size}\n".encode())
    h.update(str(os.stat(__file__).st_mtime_ns).encode())
    # The compiler the index was made with: another one re-indexes.
    h.update(f"gcc {gcc_candidates()}\n".encode())
    return h.hexdigest()


def body_end(lines, start):
    """The index of the `}` closing the definition whose name is at @p start."""
    for i in range(start, len(lines)):
        if lines[i].startswith("}"):
            return i
    return len(lines) - 1


def decl_start(lines, at):
    """The first line of the declaration whose name is at index @p at: its
    return type, which clang-format puts on the lines just above."""
    i = at
    while i > 0:
        above = lines[i - 1]
        s = above.strip()
        if (
            not s
            or above.startswith(("}", "#", " ", "\t"))
            or s.endswith((";", "*/", "{"))
            or s.startswith("//")
        ):
            break
        i -= 1
    return i


def doc_start(lines, start):
    """The first line of the comment directly above index @p start, or @p
    start."""
    i = start
    if i > 0 and lines[i - 1].rstrip().endswith("*/"):
        i -= 1
        while i > 0 and "/*" not in lines[i]:
            i -= 1
        return i
    while i > 0 and lines[i - 1].startswith("//"):
        i -= 1
    return i


def doc_summary(lines, first, last):
    """The first sentence of the comment on @p first..@p last-1."""
    words = []
    for line in lines[first:last]:
        s = re.sub(r"^\s*(/\*+|\*+/|\*|//+)\s?", "", line)
        s = re.sub(r"\*+/\s*$", "", s).strip()
        s = re.sub(r"^@(brief|file)\s+", "", s)
        if not s:
            if words:
                break
            continue
        if s.startswith("@"):
            break
        words.append(s)
    text = " ".join(words)
    m = re.match(r"(.+?\.)(\s|$)", text)
    return m.group(1) if m else text


def signature(lines, start, at):
    """The header from @p start to its `{` or `;`, on one line."""
    parts = []
    for line in lines[start : at + 40]:
        if line.startswith("{"):
            break
        parts.append(line.strip())
        if line.rstrip().endswith((";", "{")):
            break
    return re.sub(r"\s+", " ", " ".join(parts)).rstrip(" ;{")


def scan_types(tree, rel):
    """The types column 0 of @p rel defines: (name, kind, first, last), indices."""
    lines = tree.lines(rel)
    out = []
    i = 0
    while i < len(lines):
        m = TYPE_OPEN.match(lines[i])
        if m:
            for j in range(i + 1, len(lines)):
                close = TYPE_CLOSE.match(lines[j])
                if close:
                    name = close.group(1) or m.group(2)
                    if name:
                        out.append((name, m.group(1), i, j))
                    i = j
                    break
                if lines[j].startswith("}"):
                    i = j
                    break
        else:
            m = TYPEDEF_LINE.match(lines[i])
            if m:
                out.append((m.group(1), "typedef", i, i))
        i += 1
    return out


def add_function(index, tree, rel, name, line, column, unit):
    """The record of the definition at @p rel:@p line, made once."""
    key = f"{rel}:{line}"
    fn = index["functions"].get(key)
    if fn is not None:
        return key
    lines = tree.lines(rel)
    at = line - 1
    start = decl_start(lines, at)
    doc = doc_start(lines, start)
    index["functions"][key] = {
        "name": name,
        "file": rel,
        "line": line,
        "column": column,
        "first": doc + 1,
        "start": start + 1,
        "end": body_end(lines, at) + 1,
        "signature": signature(lines, start, at),
        "doc": doc_summary(lines, doc, start),
        "unit": unit,
    }
    return key


def read_callgraph(index, tree, rel, path, cwd):
    """Folds one TU's .ci into @p index. Titles are the TU's own, so a static's
    identity is resolved here and an extern's after every TU is read."""
    titles = {}
    edges = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for text in f:
            m = NODE.match(text)
            if m:
                title, name, file, line, col = m.groups()
                where = tree.rel(file, cwd)
                if where is None or not os.path.isfile(
                    os.path.join(tree.root, where)
                ):
                    titles[title] = ("extern", name)
                elif "shape : ellipse" in text:
                    titles[title] = ("extern", name)
                elif name not in tree.lines(where)[int(line) - 1]:
                    # A macro wrote it: no source to point at.
                    titles[title] = ("extern", name)
                else:
                    # gcc qualifies a static's title with its unit.
                    unit = None if title == name else rel
                    key = add_function(
                        index, tree, where, name, int(line), int(col), unit
                    )
                    titles[title] = ("defined", key)
                    if title == name:
                        index["externs"][name] = key
                continue
            m = EDGE.match(text)
            if m:
                edges.append(m.groups())
    for source, target, file, line, col in edges:
        caller = titles.get(source)
        where = tree.rel(file, cwd)
        if caller is None or caller[0] != "defined" or where is None:
            continue
        index["edges"].append(
            [caller[1], titles.get(target, ("extern", target)), where, int(line),
             int(col)]
        )


def writes_callgraph(gcc, tmp):
    """Does @p gcc write a call graph at all?"""
    probe = os.path.join(tmp, "probe.c")
    with open(probe, "w", encoding="utf-8") as f:
        f.write("int c_query_probe;\n")
    out = os.path.join(tmp, "probe.o")
    ci = os.path.join(tmp, "probe.ci")
    if os.path.exists(ci):
        os.remove(ci)
    subprocess.run(
        [gcc, *GCC_FLAGS, "-c", "-o", out, probe],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return os.path.exists(ci)


def gcc_candidates():
    """$VELO_GCC alone when set; else `gcc`, then each `gcc-<N>` on the PATH,
    newest first: where `gcc` is another compiler (Apple clang on macOS) a
    versioned GCC (Homebrew's gcc-16) is the real one."""
    named = os.environ.get("VELO_GCC")
    if named:
        found = shutil.which(named)
        return [found] if found else []
    found = [shutil.which("gcc")]
    versioned = {}
    for d in os.environ.get("PATH", "").split(os.pathsep):
        try:
            names = os.listdir(d or ".")
        except OSError:
            continue
        for name in names:
            m = re.fullmatch(r"gcc-(\d+)", name)
            if m and name not in versioned:
                path = shutil.which(name)
                if path:
                    versioned[name] = (int(m.group(1)), path)
    found += [p for _, p in sorted(versioned.values(), reverse=True)]
    return [p for p in found if p]


def find_gcc(tmp):
    """The first candidate that writes a call graph; else the first candidate
    at all, so the index's own failure names the problem."""
    candidates = gcc_candidates()
    if not candidates:
        raise NoIndex("no gcc")
    for gcc in candidates:
        if writes_callgraph(gcc, tmp):
            return gcc
    return candidates[0]


def build_index(tree, db_path, jobs):
    entries = compile_entries(tree, db_path)
    if not entries:
        raise NoIndex("the compile database names nothing under the root")
    index = {
        "functions": {},
        "externs": {},
        "edges": [],
        "failed": {},
        "units": len(entries),
        "compiled": [rel for rel, _ in entries],
        "cacheable": True,
    }
    with tempfile.TemporaryDirectory(prefix="c_query-") as tmp:
        gcc = find_gcc(tmp)
        work = [
            (rel, entry, os.path.join(tmp, str(n)), gcc)
            for n, (rel, entry) in enumerate(entries)
        ]
        with ThreadPoolExecutor(jobs) as pool:
            done = list(pool.map(compile_one, work))
        worked = 0
        for rel, status, first, ci, cwd in done:
            if status == 0 and os.path.exists(ci):
                read_callgraph(index, tree, rel, ci, cwd)
                worked += 1
            else:
                index["failed"][rel] = first or f"exit {status}"
                # Load, not the source: the next query tries again.
                index["cacheable"] &= status != TIMED_OUT
        if worked == 0:
            if not writes_callgraph(gcc, tmp):
                raise NoIndex("gcc 10 or later is needed for -fcallgraph-info")
            rel = sorted(index["failed"])[0]
            die_refused(f"no unit compiled: {rel}: {index['failed'][rel]}")
    # An extern edge's target is known once every TU has been read.
    final = set()
    for caller, target, file, line, col in index["edges"]:
        if target[0] == "extern":
            key = index["externs"].get(target[1])
            target = ("defined", key) if key else target
        final.add((caller, target[0], target[1], file, line, col))
    index["edges"] = sorted(final)
    index["functions"] = dict(sorted(index["functions"].items()))
    return index


def load_index(tree, db_path, cache_dir, jobs):
    if not os.path.exists(db_path):
        raise NoIndex(f"no {os.path.relpath(db_path, tree.root)}; configure first")
    stamp = stamp_of(tree, db_path)
    cache = os.path.join(cache_dir, "index.json")
    try:
        with open(cache, encoding="utf-8") as f:
            index = json.load(f)
        if index.get("stamp") == stamp:
            return index
    except (OSError, ValueError):
        pass
    index = build_index(tree, db_path, jobs)
    index["stamp"] = stamp
    if index["cacheable"]:
        # Two queries may race: each writes its own file; the rename is atomic.
        try:
            os.makedirs(cache_dir, exist_ok=True)
            fd, tmp = tempfile.mkstemp(dir=cache_dir)
            with os.fdopen(fd, "w", encoding="utf-8") as f:
                json.dump(index, f)
            os.replace(tmp, cache)
        except OSError:
            pass  # An unwritable cache costs the next query a rebuild.
    # As a later query will read it: JSON has no tuples.
    return json.loads(json.dumps(index))


def resolve(index, spec):
    """The function @p spec names, or refuses."""
    file, _, name = spec.rpartition(":")
    hits = [
        k
        for k, fn in index["functions"].items()
        if fn["name"] == name
        and (not file or fn["file"] == file or fn["file"].endswith("/" + file))
    ]
    if len(hits) == 1:
        return hits[0]
    if not hits:
        die_refused(f"no function '{spec}' in the compiled configuration")
    places = ", ".join(sorted(index["functions"][k]["file"] for k in hits))
    die_refused(f"'{name}' is defined in {places}; say <file>:{name}")
    return None


def find_type(tree, name, file):
    """Where the type or macro @p name is defined, in @p file when not empty:
    (file, first, last), or None. A forward typedef leads to its definition."""
    types = []
    macros = []
    for rel in tree.files():
        if file and rel != file and not rel.endswith("/" + file):
            continue
        for tname, kind, first, last in scan_types(tree, rel):
            if tname == name:
                types.append((kind, rel, first, last))
        lines = tree.lines(rel)
        for i, line in enumerate(lines):
            m = MACRO.match(line)
            if m and m.group(1) == name:
                j = i
                while lines[j].endswith("\\"):
                    j += 1
                macros.append((rel, i, j))
    full = [t[1:] for t in types if t[0] != "typedef"]
    if not full and types:
        _kind, rel, first, last = types[0]
        m = FORWARD.match(tree.lines(rel)[first])
        if m and m.group(1) != name:
            found = find_type(tree, m.group(1), rel)
            found = found or find_type(tree, m.group(1), "")
            if found:
                return found
        full = [t[1:] for t in types]
    hits = full or macros
    if len({h[0] for h in hits}) > 1:
        places = ", ".join(sorted({h[0] for h in hits}))
        die_refused(f"'{name}' is defined in {places}; say <file>:{name}")
    return hits[0] if hits else None


def header(index, out):
    """The second line of an answer that misses translation units."""
    failed = index["failed"]
    if failed:
        first = sorted(failed)[0]
        print(
            f"not indexed: {len(failed)} of {index['units']} units; {first}",
            file=out,
        )


def status_of(index):
    return EXIT_PARTIAL if index["failed"] else EXIT_OK


def cut(rows, limit, noun, out):
    """Prints @p rows up to @p limit and says what is left."""
    shown = rows if limit is None else rows[:limit]
    for row in shown:
        print(row, file=out)
    left = len(rows) - len(shown)
    if left:
        print(f"... {plural(left, 'more ' + noun)}", file=out)


def cmd_outline(args, tree, index, out):
    for spec in args.files:
        if tree.spec(spec) is None:
            die_refused(f"no file '{spec}'")
    header(index, out)
    status = status_of(index)
    known = {fn["name"] for fn in index["functions"].values()}
    for spec in args.files:
        rel = tree.spec(spec)
        rows = []
        if (
            rel.endswith(".c")
            and rel not in index["compiled"]
            and not any(fn["file"] == rel for fn in index["functions"].values())
        ):
            print(f"not compiled: {rel}", file=out)
            status = EXIT_PARTIAL
            continue
        for fn in index["functions"].values():
            if fn["file"] == rel:
                rows.append((fn["line"], fn["signature"], fn["start"], fn["end"],
                             fn["doc"]))
        lines = tree.lines(rel)
        # A prototype: the compiler's name, spelled at the head of a line.
        taken = {r[0] for r in rows}
        for at, text in enumerate(lines):
            m = DECLARES.match(text)
            if m and m.group(1) in known and at + 1 not in taken:
                start = decl_start(lines, at)
                doc = doc_start(lines, start)
                rows.append((at + 1, signature(lines, start, at), at + 1, at + 1,
                             doc_summary(lines, doc, start)))
        for name, kind, first, last in scan_types(tree, rel):
            doc = doc_summary(lines, doc_start(lines, first), first)
            rows.append((first + 1, f"{kind} {name}", first + 1, last + 1, doc))
        rows.sort()
        print(f"{rel}: {plural(len(rows), 'declaration')}; {len(lines) - 1} lines",
              file=out)
        for line, sig, start, end, doc in rows:
            span = f"{start}-{end}" if end != start else f"{line}"
            print(f"{sig}  # {span}", file=out)
            if doc:
                print(f"    {doc}", file=out)
    return status


def cmd_find(args, tree, index, out):
    try:
        rx = re.compile(args.regex)
    except re.error as e:
        die_refused(f"bad regex: {e}")
    rows = [
        (fn["name"], fn["file"], fn["start"], fn["end"])
        for fn in index["functions"].values()
        if rx.search(fn["name"])
    ]
    for rel in tree.files():
        for name, _kind, first, last in scan_types(tree, rel):
            if rx.search(name):
                rows.append((name, rel, first + 1, last + 1))
    rows.sort()
    print(f"find {args.regex}: {plural(len(rows), 'declaration')}", file=out)
    header(index, out)
    if args.count:
        per = {}
        for r in rows:
            per[r[1]] = per.get(r[1], 0) + 1
        cut([f"{f} {n}" for f, n in sorted(per.items())], args.limit, "file", out)
    else:
        cut([f"{n} {f}:{a}-{b}" for n, f, a, b in rows], args.limit, "declaration",
            out)
    return status_of(index)


def callee_rows(index, key):
    """What @p key calls, one row per callee, sorted by the first call."""
    seen = {}
    for caller, kind, target, _file, line, _col in index["edges"]:
        if caller == key and target not in seen:
            seen[target] = (line, kind, target)
    return sorted(seen.values(), key=lambda r: (r[0], r[2]))


def cmd_slice(args, tree, index, out):
    key = None
    file, _, name = args.name.rpartition(":")
    if any(fn["name"] == name for fn in index["functions"].values()):
        key = resolve(index, args.name)
    if key is None:
        hit = find_type(tree, name, file)
        if hit is None:
            die_refused(
                f"no function, type or macro '{args.name}' in the compiled "
                "configuration"
            )
        rel, first, last = hit
        lines = tree.lines(rel)
        doc = doc_start(lines, first)
        print(f"{rel}:{first + 1}-{last + 1} {name}", file=out)
        print("\n".join(lines[doc : last + 1]), file=out)
        return EXIT_OK
    fn = index["functions"][key]
    lines = tree.lines(fn["file"])
    size = fn["end"] - fn["start"] + 1
    print(f"{fn['file']}:{fn['start']}-{fn['end']} {fn['name']}", file=out)
    header(index, out)
    if size <= SLICE_MAX_LINES or args.all:
        print("\n".join(lines[fn["first"] - 1 : fn["end"]]), file=out)
        return status_of(index)
    print("\n".join(lines[fn["first"] - 1 : fn["start"] - 1]), file=out)
    print(fn["signature"], file=out)
    print(f"body: {size} lines; --all prints it. Its case labels:", file=out)
    for i in range(fn["start"], fn["end"]):
        m = CASE_LABEL.match(lines[i])
        if m:
            print(f"{i + 1} {m.group(1)}", file=out)
    return status_of(index)


def function_spans(index):
    per = {}
    for fn in index["functions"].values():
        per.setdefault(fn["file"], []).append((fn["start"], fn["end"], fn["name"]))
    for spans in per.values():
        spans.sort()
    return per


def enclosing(spans, file, line):
    rows = spans.get(file, [])
    i = bisect.bisect_right(rows, (line, float("inf"), "")) - 1
    if i >= 0 and rows[i][0] <= line <= rows[i][1]:
        return rows[i][2]
    return "-"


def ref_scope(tree, fn):
    """The files that can name @p fn: a static of a .c file is seen by that unit
    and the fragments it includes, anything else by the tree."""
    unit = fn["unit"]
    if unit is None or fn["file"].endswith(".h"):
        return tree.files()
    text = "\n".join(tree.lines(unit))
    return sorted(
        {fn["file"], unit}
        | {
            rel
            for rel in tree.files()
            if rel.endswith(".inc") and f'"{os.path.basename(rel)}"' in text
        }
    )


def cmd_callers(args, tree, index, out):
    key = resolve(index, args.name)
    fn = index["functions"][key]
    name = fn["name"]
    sites = []
    calls = set()
    spans = function_spans(index)
    for caller, kind, target, file, line, col in index["edges"]:
        if kind == "defined" and target == key:
            calls.add((file, line))
            inside = enclosing(spans, file, line)
            if inside == "-":
                inside = index["functions"][caller]["name"]
            sites.append((file, line, col, inside, "call"))
    # The compiler saw one configuration and only calls; what else spells the
    # name (a table row, an #ifdef arm, a macro body) is a ref.
    word = re.compile(rf"\b{re.escape(name)}\b")
    others = {
        f["file"]
        for k, f in index["functions"].items()
        if f["name"] == name and k != key
    }
    for rel in ref_scope(tree, fn):
        if rel in others:
            continue
        for n, text in enumerate(tree.code(rel), 1):
            if name not in text or (rel, n) in calls:
                continue
            head = DECLARES.match(text)
            if head and head.group(1) == name:
                continue
            m = word.search(text)
            if m:
                sites.append((rel, n, m.start() + 1, enclosing(spans, rel, n), "ref"))
    sites.sort()
    ncall = sum(1 for s in sites if s[4] == "call")
    print(
        f"callers {fn['file']}:{name}: {plural(ncall, 'call')}, "
        f"{plural(len(sites) - ncall, 'ref')}; {plural(index['units'], 'unit')}; "
        "tests not searched",
        file=out,
    )
    header(index, out)
    if args.count:
        per = {}
        for s in sites:
            per.setdefault(s[0], [0, 0])[0 if s[4] == "call" else 1] += 1
        rows = [
            f"{f} {plural(c, 'call')}, {plural(r, 'ref')}"
            for f, (c, r) in sorted(per.items())
        ]
        cut(rows, args.limit, "file", out)
    else:
        rows = []
        for file, line, col, inside, kind in sites:
            row = f"{file}:{line}:{col} {inside} {kind}"
            if args.source:
                row += " | " + tree.lines(file)[line - 1].strip()
            rows.append(row)
        cut(rows, args.limit, "site", out)
    return status_of(index)


def cmd_callees(args, tree, index, out):
    key = resolve(index, args.name)
    fn = index["functions"][key]
    rows = []
    for line, kind, target in callee_rows(index, key):
        if kind == "defined":
            to = index["functions"][target]
            rows.append(f"{line} {to['signature']}  # {to['file']}:{to['start']}")
        elif target == "__indirect_call":
            rows.append(f"{line} a call through a pointer")
        else:
            rows.append(f"{line} {target}  # extern")
    print(f"callees {fn['file']}:{fn['name']}: {plural(len(rows), 'function')}",
          file=out)
    header(index, out)
    cut(rows, args.limit, "function", out)
    return status_of(index)


def vendored(tree, areas):
    """The test for third-party files: a path whose first matching row of the
    license table (tools/check_spdx.areas, the one list of vendored code) is
    `skip`. A row is a path prefix; the first match wins, the rule
    tools/check_spdx.sh's awk applies to the same table."""
    path = areas or os.path.join(tree.root, "tools", "check_spdx.areas")
    rows = []
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                words = line.split()
                if words and not words[0].startswith("#"):
                    rows.append((words[0], words[1:] == ["skip"]))
    except OSError as e:
        if areas:
            raise Refused(f"cannot read {path}: {e.strerror}")
    def test(rel):
        for prefix, skip in rows:
            if rel.startswith(prefix):
                return skip
        return False
    return test


def cmd_selfcheck(args, tree, index, out):
    """The index against the source: a broken assumption is a failed gate, not a
    quietly wrong answer. Column-0 function headers are the independent view;
    a platform's #if arm and a header no unit includes are not compiled, hence
    the ceilings on what is missing. Vendored code keeps its own style, so its
    functions are indexed but not checked against the clang-format layout."""
    complaints = []
    named = set()
    third_party = vendored(tree, args.areas)
    for key, fn in index["functions"].items():
        named.add((fn["file"], fn["line"]))
        if third_party(fn["file"]):
            continue
        lines = tree.lines(fn["file"])
        if fn["name"] not in lines[fn["line"] - 1]:
            complaints.append(f"{key}: the line does not spell {fn['name']}")
        if not lines[fn["end"] - 1].startswith("}"):
            complaints.append(f"{key}: the body does not end at a }}")
        if not fn["signature"] or fn["name"] not in fn["signature"]:
            complaints.append(f"{key}: no signature")
        if not fn["first"] <= fn["start"] <= fn["line"] <= fn["end"]:
            complaints.append(f"{key}: the span is out of order")
    head = re.compile(r"^([a-z_]\w*)\(")
    missing = 0
    missing_inline = 0
    defined = 0
    absent = []
    absent_inline = []
    per = function_spans(index)
    for rel, spans in per.items():
        if third_party(rel):
            continue
        for (_, end, name), (start, _, other) in zip(spans, spans[1:]):
            if end >= start:
                complaints.append(f"{rel}: {name} overlaps {other}")
    exempt = set(args.emitted_only)
    for rel in tree.files():
        if rel.endswith(".spec") or not rel.startswith(tuple(args.under)):
            continue
        if rel in exempt:
            continue
        inline = rel.endswith(".h")
        lines = tree.lines(rel)
        for i, text in enumerate(lines):
            m = head.match(text)
            if not m or m.group(1) in ("defined", "sizeof"):
                continue
            j = i
            while j + 1 < len(lines) and not lines[j].rstrip().endswith((")", ";")):
                j += 1
            if j + 1 < len(lines) and lines[j + 1].startswith("{"):
                defined += 1
                if (rel, i + 1) not in named:
                    if inline:
                        missing_inline += 1
                        absent_inline.append(
                            f"{rel}:{i + 1}: {m.group(1)} is not indexed"
                        )
                    else:
                        missing += 1
                        absent.append(f"{rel}:{i + 1}: {m.group(1)} is not indexed")
    if missing > args.max_missing:
        complaints.extend(absent)
    if missing_inline > args.max_missing_inline:
        complaints.append(f"{missing_inline} header definitions are not indexed")
    if args.list_missing:
        for line in absent_inline:
            print(line, file=sys.stderr)
    for floor, have, what in (
        (args.min_functions, len(index["functions"]), "functions"),
        (args.min_edges, len(index["edges"]), "edges"),
    ):
        if have < floor:
            complaints.append(f"only {have} {what}, floor {floor}")
    for name in index["failed"]:
        complaints.append(
            f"{name}: {index['failed'][name]}".replace(tree.root + os.sep, "")
        )
    print(
        f"selfcheck: {len(index['functions'])} functions, {len(index['edges'])} "
        f"edges, {index['units']} units; under {','.join(args.under)} {defined} "
        f"definitions, {missing} not indexed, {missing_inline} in headers",
        file=sys.stderr if args.quiet else out,
    )
    for c in complaints[:40]:
        print(c, file=sys.stderr)
    return EXIT_REFUSED if complaints else EXIT_OK


def parser():
    p = argparse.ArgumentParser(prog="c_query.py", description=__doc__.split("\n")[0])
    p.add_argument("--root", help="the repository; default: this script's")
    p.add_argument("--db", help="default: <root>/build/compile_commands.json")
    p.add_argument("--cache", help="default: <db's directory>/c_query")
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("outline")
    s.add_argument("files", nargs="+")
    s.set_defaults(fn=cmd_outline)
    s = sub.add_parser("find")
    s.add_argument("regex")
    s.add_argument("--limit", type=int)
    s.add_argument("--count", action="store_true")
    s.set_defaults(fn=cmd_find)
    s = sub.add_parser("slice")
    s.add_argument("name")
    s.add_argument("--all", action="store_true")
    s.set_defaults(fn=cmd_slice)
    s = sub.add_parser("callers")
    s.add_argument("name")
    s.add_argument("--limit", type=int)
    s.add_argument("--count", action="store_true")
    s.add_argument("--source", action="store_true")
    s.set_defaults(fn=cmd_callers)
    s = sub.add_parser("callees")
    s.add_argument("name")
    s.add_argument("--limit", type=int)
    s.set_defaults(fn=cmd_callees)
    s = sub.add_parser("selfcheck")
    s.add_argument("--min-functions", type=int, default=0)
    s.add_argument("--min-edges", type=int, default=0)
    s.add_argument(
        "--under", action="append", default=[], help="check definitions here"
    )
    s.add_argument("--max-missing", type=int, default=0)
    s.add_argument("--max-missing-inline", type=int, default=0)
    s.add_argument(
        "--emitted-only",
        action="append",
        default=[],
        help="a header only generated C calls into: not counted",
    )
    s.add_argument(
        "--list-missing",
        action="store_true",
        help="print every header definition no unit indexed (headers only)",
    )
    s.add_argument(
        "--areas",
        help="the license table whose `skip` rows are vendored code; "
        "default: <root>/tools/check_spdx.areas, none when it is missing",
    )
    s.add_argument("--quiet", action="store_true")
    s.set_defaults(fn=cmd_selfcheck)
    return p


def main():
    args = parser().parse_args()
    if getattr(args, "limit", None) is not None and args.limit < 0:
        print("c_query: --limit takes a count", file=sys.stderr)
        return EXIT_REFUSED
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.realpath(args.root or os.path.dirname(here))
    db = os.path.abspath(args.db or os.path.join(root, "build/compile_commands.json"))
    cache = os.path.abspath(args.cache or os.path.join(os.path.dirname(db), "c_query"))
    tree = Tree(root)
    jobs = min(4, max(1, (os.cpu_count() or 2) // 2))
    try:
        index = load_index(tree, db, cache, jobs)
        return args.fn(args, tree, index, sys.stdout)
    except NoIndex as e:
        print(f"c_query: {e}", file=sys.stderr)
        return EXIT_NO_INDEX
    except Refused as e:
        print(f"c_query: {e}", file=sys.stderr)
        return EXIT_REFUSED


if __name__ == "__main__":
    sys.exit(main())
