#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Two things MSVC refuses that GCC and clang accept: the gate `msvc_hygiene`.

The maintainer's MSVC build (cl, -std:c11) is run by hand; neither GCC nor
clang diagnoses these, and the MinGW cross-build cannot see them, so they only
surfaced there. Over every tracked *.c / *.h / *.inc under src/, include/,
tests/, bench/ and modules/ (checked-in *.gen.*, tests/vendor and the vendored
zlib, stb_image and libsodium under src/velo/lib/zlib/, src/velo/lib/stb/ and
src/velo/lib/sodium/ excluded):

1. A NAME THAT A WINDOWS HEADER DEFINES AS A MACRO, used as an identifier:
   `small` (rpcndr.h: char), `near`, `far`, `hyper`, `interface` (objbase.h:
   struct) anywhere in code, and, as the NAME of a declaration, the capitals
   IN OUT OPTIONAL CONST VOID ERROR DELETE. Any TU that reaches a
   non-lean <windows.h> breaks on them. Comments and string literals do not
   count. `msvc-ok` on the line says the name is deliberate.
2. A STATIC AGGREGATE INITIALISED FROM A `static const` VARIABLE: ISO C wants
   a constant expression, which a const variable is not (C2099); GCC accepts it
   as an extension. Make the strings macros, or drop `static` from the
   aggregate (it is automatic then). Seen: an aggregate with `static` or at
   file scope whose braces hold a `static const` variable of the same file, and
   a static scalar initialised from one. Not seen: a const variable of another
   file.

The name list is the observed set, not every Windows macro (enumerators such as
`ERROR` in an `enum` are not scanned). Untracked files are scanned too.

Every run first checks itself on a planted tree (`size_t small`, a static
array over a const pointer: both must fail; a clean tree must pass).

Usage: check_msvc_hygiene.py <repo-root>      Exit: 0 clean, 1 findings.
       check_msvc_hygiene.py --selftest       Exit: 0 when the planted rows behave.
"""
import os
import re
import subprocess
import sys
import tempfile

ROOTS = ("src", "include", "tests", "bench", "modules")
NAMES_ANYWHERE = ("small", "near", "far", "hyper", "interface")
NAMES_DECL = ("IN", "OUT", "OPTIONAL", "CONST", "VOID", "ERROR", "DELETE")
EXTS = (".c", ".h", ".inc")

ANY_RE = re.compile(r"(?<![\w$])(" + "|".join(NAMES_ANYWHERE) + r")(?!\w)")
# `<type words> [*]NAME` followed by a declarator terminator.
DECL_RE = re.compile(
    r"\b(?:char|short|int|long|unsigned|signed|float|double|size_t|bool|void|"
    r"const|struct\s+\w+|\w+_t)\b[\s*]*\b(" + "|".join(NAMES_DECL) + r")\b\s*[;=,\[)]"
)
STRIP_RE = re.compile(
    r"/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'", re.S
)
CONST_DECL_RE = re.compile(
    r"^\s*static\b[^()\[\]{};=]*\bconst\b[^()\[\]{};=]*?\b(\w+)\s*=\s*[^{\s;]"
)
INIT_BRACE_RE = re.compile(r"=\s*\{")
SCALAR_INIT_RE = re.compile(r"^\s*(?:static\b)?[^()=;{}]*=\s*(\w+)\s*;")


def blank(m):
    t = m.group(0)
    if t[0] in "\"'":  # keep the quotes: a literal still reads as a value
        return t[0] + re.sub(r"[^\n]", " ", t[1:-1]) + t[-1]
    return re.sub(r"[^\n]", " ", t)


def code_lines(text):
    """Lines with comments and string/char literals blanked (line numbers kept)."""
    return STRIP_RE.sub(blank, text).split("\n")


def tracked(root):
    try:
        out = subprocess.run(
            ["git", "-C", root, "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            check=True,
        ).stdout.decode()
        names = [n for n in out.split("\0") if n]
    except (OSError, subprocess.CalledProcessError):
        names = []
        for r in ROOTS:
            for d, _, fs in os.walk(os.path.join(root, r)):
                for f in fs:
                    names.append(os.path.relpath(os.path.join(d, f), root))
    for n in names:
        if (
            n.endswith(EXTS)
            and n.split("/", 1)[0] in ROOTS
            and ".gen." not in n
            and "/vendor/" not in n
            and not n.startswith(
                ("src/velo/lib/zlib/", "src/velo/lib/stb/", "src/velo/lib/sodium/")
            )
        ):
            yield n


_AGG_MSG = (
    "a static-storage initialiser uses the static const variable '%s' "
    "(declared line %d): not a constant expression in ISO C"
)


def scan_file(path, rel):
    try:
        with open(path, errors="replace") as f:
            raw = f.read()
    except OSError:
        return []
    raw_lines = raw.split("\n")
    lines = code_lines(raw)
    hits = []
    consts = {}
    for i, l in enumerate(lines):
        if "msvc-ok" in raw_lines[i]:
            continue
        m = ANY_RE.search(l)
        if m and not l.lstrip().startswith("#"):
            hits.append((i + 1, "'%s' is a Windows-header macro, not an identifier" % m.group(1)))
        m = DECL_RE.search(l)
        if m:
            hits.append((i + 1, "'%s' is a Windows-header macro, not a declarator name" % m.group(1)))
        m = CONST_DECL_RE.match(l)
        if m and "[" not in l.split("=")[0]:
            consts[m.group(1)] = i + 1
    if consts:
        # brace depth at the START of each line (file scope = 0)
        starts, depth = [], 0
        for l in lines:
            starts.append(depth)
            depth += l.count("{") - l.count("}")
        for i, l in enumerate(lines):
            if "msvc-ok" in raw_lines[i]:
                continue
            m = SCALAR_INIT_RE.match(l)
            if m and m.group(1) in consts and consts[m.group(1)] < i + 1 and (
                re.match(r"^\s*static\b", l) or starts[i] == 0
            ):
                hits.append((i + 1, _AGG_MSG % (m.group(1), consts[m.group(1)])))
                continue
            if not INIT_BRACE_RE.search(l):
                continue
            # The declaration's first line: a `} name[] = {` closes a
            # `struct {` head above it; otherwise the line itself.
            head = i
            if l.lstrip().startswith("}"):
                d = 0
                for k in range(i, max(-1, i - 40), -1):
                    seg = lines[k].split("=", 1)[0]
                    d += seg.count("}") - seg.count("{")
                    if d <= 0:
                        head = k
                        break
            static = re.match(r"^\s*static\b", lines[head]) is not None or starts[head] == 0
            if not static:
                continue
            j, d, body = i, 0, []
            while j < len(lines):
                seg = lines[j].split("=", 1)[1] if j == i and "=" in lines[j] else lines[j]
                body.append(seg)
                d += seg.count("{") - seg.count("}")
                if d <= 0:
                    break
                j += 1
            txt = "\n".join(body)
            for n, ln in consts.items():
                if ln < i + 1 and re.search(r"(?<![\w.>])" + re.escape(n) + r"(?!\w)", txt):
                    hits.append((i + 1, _AGG_MSG % (n, ln)))
    return hits


def scan_root(root):
    findings = []
    for rel in tracked(root):
        for ln, msg in scan_file(os.path.join(root, rel), rel):
            findings.append("%s:%d: %s" % (rel, ln, msg))
    return findings


def selftest():
    ok = True
    with tempfile.TemporaryDirectory(prefix="velo_msvc_hygiene_") as d:
        os.makedirs(os.path.join(d, "tests/unit"))
        clean = os.path.join(d, "tests/unit/clean.c")
        with open(clean, "w") as f:
            f.write(
                "/* small near */ int a(void)\n{\n    const char *s = \"small\";\n"
                "    int max = 3;\n    static const char *const own = \"x\";\n"
                "    const struct { const char *w; } rows[] = {{own}};\n"
                "    return max + (int)(rows[0].w != s);\n}\n"
            )
        if scan_root(d):
            print("msvc_hygiene selftest: the clean tree was refused: %s" % scan_root(d))
            ok = False
        for name, body, want in (
            ("small.c", "int f(void)\n{\n    size_t small = 1;\n    return (int)small;\n}\n", "'small'"),
            ("interface.c", "int g(void)\n{\n    int interface = 1;\n    return interface;\n}\n", "'interface'"),
            ("decl.c", "int h(void)\n{\n    int ERROR = 1;\n    return ERROR;\n}\n", "'ERROR'"),
            (
                "agg.c",
                "int k(void)\n{\n    static const char *const own = \"x\";\n"
                "    static const struct { const char *w; } rows[] = {\n        {own},\n    };\n"
                "    return rows[0].w != 0;\n}\n",
                "static const variable 'own'",
            ),
            (
                "agg1.c",
                "static const char *const m = \"x\";\nstatic const char *arr[] = { m, \"y\" };\n",
                "static const variable 'm'",
            ),
            (
                "agg2.c",
                "static const char *const m = \"x\";\nconst char *t[] = {\n    m,\n};\n",
                "static const variable 'm'",
            ),
            (
                "agg3.c",
                "static const char *const m = \"x\";\nstatic const char *one = m;\n",
                "static const variable 'm'",
            ),
        ):
            p = os.path.join(d, "tests/unit", name)
            with open(p, "w") as f:
                f.write(body)
            got = scan_root(d)
            if not any(name in g and want in g for g in got):
                print("msvc_hygiene selftest: %s was not refused (%s)" % (name, got))
                ok = False
            os.remove(p)
        # An UNTRACKED file in a real git work tree is scanned too.
        g = os.path.join(d, "git")
        os.makedirs(os.path.join(g, "tests/unit"))
        try:
            subprocess.run(["git", "-C", g, "init", "-q", "."], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            with open(os.path.join(g, "tests/unit/new.c"), "w") as f:
                f.write("int n(void)\n{\n    size_t small = 1;\n    return (int)small;\n}\n")
            if not any("new.c" in x for x in scan_root(g)):
                print("msvc_hygiene selftest: an untracked file was not scanned")
                ok = False
        except (OSError, subprocess.CalledProcessError):
            pass  # no git: the os.walk fallback is the only path
        p = os.path.join(d, "tests/unit/marked.c")
        with open(p, "w") as f:
            f.write("int m(void)\n{\n    int small = 1; /* msvc-ok */\n    return small; /* msvc-ok */\n}\n")
        if scan_root(d):
            print("msvc_hygiene selftest: msvc-ok did not exempt its line")
            ok = False
    return ok


def main(argv):
    if len(argv) == 2 and argv[1] == "--selftest":
        return 0 if selftest() else 1
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    if not selftest():
        return 1
    findings = scan_root(argv[1])
    if findings:
        print("msvc_hygiene: MSVC refuses these where GCC and clang do not:")
        for f in findings[:50]:
            print("  " + f)
        if len(findings) > 50:
            print("  ... and %d more" % (len(findings) - 50))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
