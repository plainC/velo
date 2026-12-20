# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The stdlib API pages: one Markdown page per module of the standard library.

usage: api_stdlib.py --velo <velo> --stdlib <dir> --out <dir> --index <json>

The module set and the sources are the ones the `api_documented` gate reads
(tools/check_api_documented.sh): every src/velo/lang/stdlib/**/*.velo, every
public top-level declaration (a name not starting with `_`). Signatures and
the docstring of a bodied declaration come from `velo --outline --json`
(the compiler's own answer); the documentation of a body-less
`@extern`/`@native`/const row is the `#` comment above it, found with the
same walk as tools/api_doc_adjacency.awk (skip the decorator run, then take
the contiguous comment lines). A public declaration with neither exits 3
naming it: the page would be wrong, and the gate would already be red.
"""

import json
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from api_common import (dedent_doc, first_paragraph, header,  # noqa: E402
                        md_text)

TOP = ("task", "struct", "enum", "const", "type", "protocol", "error struct")
MISSING = []
SECTIONS = (("Constants", ("const",)),
            ("Types", ("struct", "error struct", "enum", "type", "protocol")),
            ("Tasks", ("task",)))


def modules(stdlib):
    """The public modules: a module or package named `_x` is internal."""
    found = []
    for base, _, names in os.walk(stdlib):
        for n in names:
            if n.endswith(".velo"):
                rel = os.path.relpath(os.path.join(base, n), stdlib)
                parts = rel[:-5].split(os.sep)
                if not any(p.startswith("_") for p in parts):
                    found.append(".".join(parts))
    return sorted(found)


def outline(velo, module, cwd):
    r = subprocess.run([velo, "--quiet", "--outline", module, "--json"],
                       cwd=cwd, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE, text=True, encoding="utf-8")
    if r.returncode != 0:
        sys.exit("api_stdlib: velo --outline %s failed: %s"
                 % (module, r.stderr.strip()))
    data = json.loads(r.stdout)
    if data["errors"]:
        sys.exit("api_stdlib: %s does not outline: %s"
                 % (module, data["errors"]))
    return data


def comment_above(lines, line_no):
    """The `#` comment block directly above declaration `line_no` (1-based),
    skipping the decorator run, as api_doc_adjacency.awk does."""
    j = line_no - 2  # 0-based index of the line above
    while j >= 0:
        s = lines[j]
        if s[:1] == "@" and s[1:2].isalpha():
            j -= 1
        elif s[:1] in (" ", "\t") and s.strip():
            j -= 1
        else:
            break
    block = []
    while j >= 0 and lines[j].startswith("#"):
        block.append(lines[j])
        j -= 1
    block.reverse()
    return "\n".join(b[2:] if b.startswith("# ") else b[1:] for b in block)


def public(name):
    return not name.startswith("_")


def doc_of(decl, lines):
    if decl["doc"]:
        return dedent_doc(decl["doc"])
    return comment_above(lines, decl["line"]).strip()


def render_module(module, data, lines):
    out = [header(), "# `%s`\n\n" % module]
    mdoc = dedent_doc("\n".join(
        l for l in (data["doc"] or "").split("\n")
        if not l.startswith("@author")))
    if mdoc:
        out.append(md_text(mdoc) + "\n\n")
    decls = data["decls"]
    owned = {}
    for d in decls:
        if d["owner"] is not None:
            owned.setdefault(d["owner"], []).append(d)
    for title, kinds in SECTIONS:
        entries = [d for d in decls if d["owner"] is None
                   and d["kind"] in kinds and public(d["name"])]
        if not entries:
            continue
        out.append("## %s\n\n" % title)
        for d in entries:
            doc = doc_of(d, lines)
            if not doc:
                MISSING.append("%s:%d: public %s `%s`"
                               % (module, d["line"], d["kind"], d["name"]))
                continue
            out.append("### `%s`\n\n```\n%s\n```\n\n%s\n\n"
                       % (d["name"], d["signature"], md_text(doc)))
            kids = [k for k in owned.get(d["name"], [])
                    if public(k["name"])]
            for label, kk in (("Members", "member"), ("Fields", "field"),
                              ("Methods", "method")):
                items = [k for k in kids if k["kind"] == kk]
                if not items:
                    continue
                out.append("**%s**\n\n" % label)
                seen = set()
                for k in items:
                    # A comma-grouped enum line (`A, B, C`) is one outline
                    # entry per member, each carrying the whole line.
                    where = (k["line"], k["signature"])
                    if where in seen:
                        continue
                    seen.add(where)
                    kdoc = first_paragraph(doc_of(k, lines)) if kk == "method" \
                        else first_paragraph(dedent_doc(k["doc"] or ""))
                    tail = " -- " + md_text(kdoc) if kdoc else ""
                    out.append("- `%s`%s\n" % (k["signature"], tail))
                out.append("\n")
    return "".join(out)


def main(argv):
    args = dict(zip(argv[1::2], argv[2::2]))
    velo, stdlib, outdir = args["--velo"], args["--stdlib"], args["--out"]
    if os.sep in velo or "/" in velo:
        velo = os.path.abspath(velo)  # the outline runs in another cwd
    index_path = args["--index"]
    os.makedirs(outdir, exist_ok=True)
    index = []
    with tempfile.TemporaryDirectory() as scratch:
        for module in modules(stdlib):
            path = os.path.join(stdlib, *module.split(".")) + ".velo"
            with open(path, encoding="utf-8", newline="") as f:
                lines = f.read().replace("\r\n", "\n").split("\n")
            data = outline(velo, module, scratch)
            page = render_module(module, data, lines)
            with open(os.path.join(outdir, module + ".md"), "w",
                      encoding="utf-8", newline="\n") as f:
                f.write(page)
            index.append((module, first_paragraph(dedent_doc("\n".join(
                l for l in (data["doc"] or "").split("\n")
                if not l.startswith("@author"))))))
    if MISSING:
        sys.exit("api_stdlib: public declarations with no documentation "
                 "(a docstring, or a `#` comment directly above a body-less "
                 "one):\n  " + "\n  ".join(MISSING))
    with open(index_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(index, f)


if __name__ == "__main__":
    main(sys.argv)
