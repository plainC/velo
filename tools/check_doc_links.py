#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Every relative markdown link in the docs must resolve (ctest `doc_links`).

Scans docs/**/*.md, CLAUDE.md, CONTRIBUTING.md, NEWS.md and README.md. A link `[text](path)` or
`[text](path#anchor)` must name an existing file or directory (relative to the
page holding it), and a `#anchor` must be a heading of the target .md page
(GitHub slug rules: lowercased, punctuation dropped, spaces to `-`, a repeated
heading suffixed `-1`, `-2`) or an explicit `<a id=...>`/`<a name=...>`. Bold
text is not an anchor. Fenced code blocks and inline code spans are ignored;
URLs (`scheme:`) and bare words (`](d)`, code split by a line break) are not
checked. Read-only.

Usage: check_doc_links.py [<repo-root>]     (default: the script's repo)
       check_doc_links.py --selftest        (planted fixtures; exits 1 if the
                                             checker misses one)
Exit: 0 no broken link, 1 broken link(s) or a failed selftest, 2 usage, a root
without docs/ or a scan that found no link at all.
Not checked: reference definitions, links with a "title", %-escapes.
Prints `BROKEN <page>:<line> -> <target> (<why>)` per finding and a count line.
"""
import os
import re
import sys
import tempfile

LINK = re.compile(r"\]\(([^)\s]*)\)")
CODE_SPAN = re.compile(r"(`+)[^`].*?\1")
EXPLICIT = re.compile(r"""<a\s+(?:id|name)=["']([^"']+)["']""")


def gh_slug(heading):
    s = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", heading)
    s = re.sub(r"\s+#+\s*$", "", s)
    s = re.sub(r"[`*]", "", s).strip().lower()
    s = re.sub(r"[^\w\- ]", "", s, flags=re.U)
    return s.replace(" ", "-")


def read_lines(path):
    with open(path, encoding="utf-8") as f:
        return f.read().split("\n")


def prose_lines(path):
    """Yield (number, line) outside fenced code blocks."""
    fence = False
    for no, line in enumerate(read_lines(path), 1):
        if line.lstrip().startswith(("```", "~~~")):
            fence = not fence
            continue
        if not fence:
            yield no, line


class Checker:
    def __init__(self, root):
        self.root = os.path.abspath(root)
        self.cache = {}
        self.checked = 0
        self.broken = 0

    def anchors(self, path):
        if path not in self.cache:
            seen, out = {}, set()
            for _, line in prose_lines(path):
                m = re.match(r"#{1,6} (.*)", line)
                if m:
                    s = gh_slug(m.group(1))
                    k = seen.get(s, 0)
                    seen[s] = k + 1
                    out.add(s if k == 0 else "%s-%d" % (s, k))
                out.update(EXPLICIT.findall(line))
            self.cache[path] = out
        return self.cache[path]

    def pages(self):
        out = []
        for base, _, names in os.walk(os.path.join(self.root, "docs")):
            out += [os.path.join(base, n) for n in names if n.endswith(".md")]
        for n in ("CLAUDE.md", "CONTRIBUTING.md", "NEWS.md", "README.md"):
            p = os.path.join(self.root, n)
            if os.path.exists(p):
                out.append(p)
        return sorted(out)

    def report(self, page, no, target, why):
        self.broken += 1
        print("BROKEN %s:%d -> %s (%s)"
              % (os.path.relpath(page, self.root), no, target, why))

    def check_page(self, page):
        for no, line in prose_lines(page):
            for m in LINK.finditer(CODE_SPAN.sub("", line)):
                target = m.group(1)
                if not target or re.match(r"[A-Za-z][A-Za-z0-9+.-]*:", target):
                    continue
                path, _, anchor = target.partition("#")
                if not anchor and not re.search(r"[/.]", path):
                    continue  # a bare word is code (`Dict[K, V](d)`)
                dest = page if not path else os.path.normpath(
                    os.path.join(os.path.dirname(page), path))
                self.checked += 1
                if not os.path.exists(dest):
                    self.report(page, no, target, "no file")
                elif anchor and dest.endswith(".md"):
                    if anchor not in self.anchors(dest):
                        self.report(page, no, target, "no such anchor")

    def run(self):
        if not os.path.isdir(os.path.join(self.root, "docs")):
            print("check_doc_links: no docs/ under %s" % self.root)
            return 2
        for page in self.pages():
            self.check_page(page)
        print("checked %d links, broken %d" % (self.checked, self.broken))
        if not self.checked:
            print("check_doc_links: no link found: wrong root?")
            return 2
        return 1 if self.broken else 0


FIXTURE_DOCS = {
    "docs/a.md": """# A
## Real heading
## 6.10 `with <file>` blocks ##
[punct](b.md#610-with-file-blocks) [bare](d)
[ok file](b.md) [ok anchor](b.md#real-heading) [ok self](#a)
[dup](b.md#twice-1) [explicit](b.md#hand-made) [url](https://x.org/y#z)
""",
    "docs/b.md": """# B
## Real heading
## 6.10 `with <file>` blocks ##
**Not a heading**
## Twice
## Twice
<a id="hand-made"></a>
""",
}
FIXTURE_BAD = {
    "broken relative link": "[x](missing.md)",
    "broken anchor": "[x](b.md#nope)",
    "bold-text pseudo-anchor": "[x](b.md#not-a-heading)",
    "broken self anchor": "[x](#nope)",
    "broken directory link": "[x](nodir/)",
}
FIXTURE_IGNORED = (
    "```\n[x](missing.md)\n```\n"
    "inline `[x](missing.md)` code\n"
)


def selftest():
    failures = []

    def run_on(files):
        with tempfile.TemporaryDirectory(prefix="doc_links_") as root:
            for rel, text in files.items():
                p = os.path.join(root, rel)
                os.makedirs(os.path.dirname(p), exist_ok=True)
                with open(p, "w", encoding="utf-8") as f:
                    f.write(text)
            c = Checker(root)
            c.rc = None
            sys.stdout.flush()
            real, sys.stdout = sys.stdout, open(os.devnull, "w")
            try:
                c.rc = c.run()
            finally:
                sys.stdout.close()
                sys.stdout = real
            return c.broken, c.rc

    base = dict(FIXTURE_DOCS, **{"docs/c.md": FIXTURE_IGNORED})
    if run_on(base) != (0, 0):
        failures.append("valid links or code-block links were flagged")
    else:
        for name, link in FIXTURE_BAD.items():
            files = dict(FIXTURE_DOCS, **{"docs/c.md": "# C\n" + link + "\n"})
            if run_on(files) != (1, 1):
                failures.append("missed: " + name)
    if run_on({"README.md": "x\n"})[1] != 2:
        failures.append("a root without docs/ did not exit 2")
    for f in failures:
        print("selftest FAIL: " + f)
    print("selftest %s" % ("FAILED" if failures else "ok"))
    return 1 if failures else 0


def main(argv):
    if argv == ["--selftest"]:
        return selftest()
    if len(argv) > 1 or argv[:1] in (["-h"], ["--help"]):
        print(__doc__)
        return 2
    default = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    return Checker(argv[0] if argv else default).run()


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
