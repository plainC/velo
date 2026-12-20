# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The C runtime API pages: one Markdown page per public header.

usage: api_c.py --include <dir> --out <dir>

Reads every <dir>/**/*.h (the input set of the repo's Doxyfile) for its
doxygen blocks (`/** ... */`): the block with `@file` heads the page, every
other block is one entry together with the declaration right under it
(function, typedef, struct, enum, macro, variable). No doxygen is needed, so
the pages are the same on every box.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from api_common import first_line, first_paragraph, header, md_text  # noqa: E402

BLOCK = re.compile(r"/\*\*(?!<)(.*?)\*/", re.S)
TAG_LABELS = (("@param", "Parameter"), ("@return", "Returns"),
              ("@retval", "Returns"), ("@note", "Note"),
              ("@warning", "Warning"), ("@see", "See"),
              ("@pre", "Requires"), ("@post", "Ensures"))


def clean(block):
    lines = []
    for l in block.split("\n"):
        l = re.sub(r"^\s*\* ?", "", l)
        lines.append(l.rstrip())
    return "\n".join(lines).strip("\n")


def doxy_to_md(text):
    """Doxygen prose as Markdown: @brief first, @param/@return as labelled
    lines, @ref X as `X`, other tags left as written."""
    text = re.sub(r"^[ \t]*@(?:def|defgroup|addtogroup|ingroup|struct|enum|union|typedef|fn|var|name)\b[^\n]*\n?",
                  "", text, flags=re.M)
    text = re.sub(r"@ref\s+([A-Za-z_][\w:]*(?:\(\))?)", r"`\1`", text)
    text = re.sub(r"@(?:c|p)\s+([^\s.,;:]+)", r"`\1`", text)
    text = re.sub(r"@(?:details|internal)\b[ \t]*", "", text)
    text = re.sub(r"@deprecated\b[ \t]*", "**Deprecated.** ", text)
    text = re.sub(r"@section\s+\S+\s+([^\n]*)", r"**\1**", text)
    out = []
    in_code = False
    prev_prose = False
    for l in text.split("\n"):
        if re.match(r"\s*@code\b", l):
            out.append("```c")
            in_code = True
            prev_prose = False
            continue
        if re.match(r"\s*@endcode\b", l):
            out.append("```")
            in_code = False
            continue
        if in_code:
            out.append(l)
            continue
        if not l.strip():
            prev_prose = False
        elif prev_prose and l[:1] in " \t" and not re.match(
                r"\s*(?:[-*+]\s|\d+[.)]\s|\||`|@)", l):
            l = l.strip()  # a paragraph's continuation line, re-aligned
        else:
            prev_prose = not re.match(r"\s{4,}\S", l)
        m = re.match(r"\s*@brief\s*(.*)", l)
        if m:
            out.append(m.group(1))
            continue
        for tag, label in TAG_LABELS:
            m = re.match(r"\s*" + re.escape(tag) + r"(?:\[[a-z,]+\])?\s*(.*)",
                         l)
            if m:
                rest = m.group(1)
                if tag == "@param":
                    p = rest.split(None, 1)
                    rest = "`%s`: %s" % (p[0], p[1] if len(p) > 1 else "") \
                        if p else ""
                out.append("- **%s** %s" % (label, rest) if rest
                           else "- **%s**" % label)
                break
        else:
            out.append(l)
    return md_text("\n".join(out)).strip()


def declaration(src, pos):
    """The declaration under a doc block: through the first `;` outside
    parentheses and braces; a `typedef ... { body } name;` has its body shown
    as `{ ... }`; a definition's body (`struct x {`, a function body) is cut
    there; a documented enumerator ends at its `,` and a member list's last
    one at the closing `}`; a #define is its own line(s)."""
    rest = src[pos:].lstrip("\n")
    if rest.lstrip().startswith("/**"):
        return ""  # another doc block follows at once: this one has no decl
    return _strip_comments(_declaration(rest))


def _strip_comments(text):
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    return re.sub(r"\n[ \t]*\n+", "\n", text).strip()


def _declaration(rest):
    while re.match(r"[ \t]*#\s*(?!define\b)\w", rest):
        nl = rest.find("\n")  # a guard line (#ifndef, #if, #else) is not it
        rest = rest[nl + 1:] if nl >= 0 else ""
    if rest.lstrip().startswith("#define"):
        lines = []
        for l in rest.split("\n"):
            lines.append(l)
            if not l.rstrip().endswith("\\"):
                break
        return "\n".join(lines).strip()
    paren = 0
    pieces = []     # text outside the collapsed body
    start = 0
    i = 0
    n = len(rest)
    typedef = rest.lstrip().startswith("typedef")
    while i < n:
        c = rest[i]
        if rest.startswith("/*", i):
            j = rest.find("*/", i)
            i = j + 2 if j >= 0 else n
            continue
        if rest.startswith("//", i):
            j = rest.find("\n", i)
            i = j if j >= 0 else n
            continue
        if c == '"':
            j = i + 1
            while j < n and rest[j] != '"':
                j += 2 if rest[j] == "\\" else 1
            i = j + 1
            continue
        if c == "(":
            paren += 1
        elif c == ")":
            paren -= 1
        elif paren == 0 and c == "\n" and re.match(r"[ \t]*#", rest[i + 1:i + 40]):
            break
        elif paren == 0 and c == ";":
            pieces.append(rest[start:i + 1])
            return "".join(pieces).strip()
        elif paren == 0 and c == ",":
            pieces.append(rest[start:i])
            return "".join(pieces).strip()
        elif paren == 0 and c == "}":
            pieces.append(rest[start:i])
            return "".join(pieces).strip()
        elif paren == 0 and c == "{":
            if not typedef:
                pieces.append(rest[start:i])
                return "".join(pieces).strip() + " { ... }"
            depth = 0
            k = i
            while k < n:
                if rest[k] == "{":
                    depth += 1
                elif rest[k] == "}":
                    depth -= 1
                    if depth == 0:
                        break
                k += 1
            pieces.append(rest[start:i] + "{ ... }")
            start = k + 1
            i = k + 1
            continue
        i += 1
    pieces.append(rest[start:])
    return "".join(pieces).strip()


_ENUMERATOR = re.compile(r"^[A-Za-z_]\w*\s*(?:=[^;]*)?$", re.S)
_FNPTR = re.compile(r"\(\s*\*\s*([A-Za-z_]\w*)\s*\)")


def entry_name(decl):
    d = re.sub(r"/\*.*?\*/", "", decl, flags=re.S).strip()
    m = re.match(r"#define\s+([A-Za-z_]\w*)", d)
    if m:
        return m.group(1)
    if _ENUMERATOR.match(d):
        return re.match(r"[A-Za-z_]\w*", d).group(0)
    m = _FNPTR.search(d)
    if m:
        return m.group(1)
    if d.startswith("typedef"):
        t = d.rstrip(";").rstrip()
        m = re.search(r"([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?$", t)
        if m:
            return m.group(1)
    m = re.match(r"(?:struct|union|enum)\s+([A-Za-z_]\w*)\b", d)
    if m:
        return m.group(1)
    d = d.split("{")[0]
    d = re.sub(r"\bstatic\b|\binline\b|\bextern\b", " ", d)
    d = re.sub(r"_Atomic\s*\([^)]*\)", "_Atomic_", d)
    d = re.sub(r":\s*\d+", "", d)
    if "=" in d:
        d = d.split("=")[0]
    m = re.search(r"([A-Za-z_]\w*)\s*\(", d)
    if m:
        return m.group(1)
    m = re.search(r"([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?\s*;?\s*$", d)
    if m:
        return m.group(1)
    return first_line(d)[:40]


def page_name(rel):
    return rel[:-2].replace(os.sep, "-") + ".md"


def render(rel, src):
    entries = []
    page_doc = ""
    for m in BLOCK.finditer(src):
        body = clean(m.group(1))
        if "@file" in body:
            page_doc = re.sub(r"^\s*@file\s+\S+\s*", "", body, count=1,
                              flags=re.M).strip()
            continue
        decl = declaration(src, m.end())
        if not decl or decl.startswith("/**"):
            continue
        entries.append((entry_name(decl), decl, body))
    out = [header(), "# `velo/%s`\n\n" % rel.replace(os.sep, "/")]
    if page_doc:
        out.append(doxy_to_md(page_doc) + "\n\n")
    for name, decl, body in entries:
        out.append("### `%s`\n\n```c\n%s\n```\n\n%s\n\n"
                   % (name, decl, doxy_to_md(body)))
    return "".join(out), first_paragraph(doxy_to_md(page_doc)), len(entries)


def main(argv):
    args = dict(zip(argv[1::2], argv[2::2]))
    inc, outdir = args["--include"], args["--out"]
    os.makedirs(outdir, exist_ok=True)
    rows = []
    seen = {}
    for base, dirs, names in os.walk(inc):
        dirs.sort()
        for n in sorted(names):
            if not n.endswith(".h"):
                continue
            rel = os.path.relpath(os.path.join(base, n), inc)
            page = page_name(rel)
            if page in seen:
                sys.exit("api_c: %s and %s name the same page %s"
                         % (seen[page], rel, page))
            seen[page] = rel
            with open(os.path.join(base, n), encoding="utf-8",
                      newline="") as f:
                src = f.read().replace("\r\n", "\n")
            text, brief, count = render(rel, src)
            with open(os.path.join(outdir, page), "w", encoding="utf-8",
                      newline="\n") as f:
                f.write(text)
            rows.append((rel.replace(os.sep, "/"), page, brief, count))
    rows.sort()
    out = [header(), "# The C runtime API\n\n",
           "One page per public header under `include/velo/` (the C "
           "runtime a host embeds and the generated C calls), from its "
           "doxygen comments.\n\n",
           "| Header | Entries | Description |\n|---|---|---|\n"]
    for rel, page, brief, count in rows:
        out.append("| [`velo/%s`](%s) | %d | %s |\n"
                   % (rel, page, count, brief.replace("|", "\\|")))
    with open(os.path.join(outdir, "c-runtime.md"), "w", encoding="utf-8",
              newline="\n") as f:
        f.write("".join(out))


if __name__ == "__main__":
    main(sys.argv)
