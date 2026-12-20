#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""A message's line end is velo_stdio_text_eol(): the gate `text_eol`.

In a Windows process velo owns, stdout and stderr are binary, so a message must
write "\\r\\n" itself (docs/task-stdio-design.md, *Windows*). velo/text_out.h's
writers do; a bare stdio call writes "\\n", which a console with VT on and no
auto return shows as a staircase. So this refuses, under src/ and include/velo/:

1. anywhere, a stdio text write to stderr or stdout: fprintf, vfprintf, fputs,
   fputc, printf, puts, putchar, perror;
2. in the files whose every write is a message (MESSAGE_DIRS, MESSAGE_FILES),
   any of those, whatever the stream.

Bytes that are data (link flags, a token dump, a relayed text) say so on the
line with `text-eol: data`. Every run first checks itself on a planted tree.

Not judged: the vendored zlib (src/velo/lib/zlib/), byte for byte upstream's,
whose stdio calls are its debug builds' (velo never defines ZLIB_DEBUG), and
the vendored stb_image (src/velo/lib/stb/; STBI_NO_STDIO), and the vendored
libsodium (src/velo/lib/sodium/), which writes no message.

Not seen: fwrite, write(2), _write, a write through an alias of stderr or a
function pointer, and velo_ipc_pipe_write_all; none of those is a message today.

Usage: check_text_eol.py <repo-root>
"""
import os
import re
import sys
import tempfile

MESSAGE_DIRS = ("src/velo/apps",)
MESSAGE_FILES = {"src/velo/lib/lisp_repl.c", "src/velo/core/memstats.c",
                 "src/velo/core/schedstats.c", "src/velo/lang/checkstats.c",
                 "src/velo/utils/log.c"}
NOT_MESSAGES = {"src/velo/apps/debug_dap.c"}  # its writes are DAP frames
SEAM = {"src/velo/core/text_out.c"}
# Third-party code kept byte for byte (VENDOR.txt), not velo's messages.
VENDORED = ("src/velo/lib/zlib/", "src/velo/lib/stb/", "src/velo/lib/sodium/")

# Compiled only where a line ends in "\n" (no Windows build has them), so a
# bare stdio message is already right there.
POSIX_ONLY = {"src/velo/apps/daemon_client.c", "src/velo/attach_main.c"}
MARK = "text-eol: data"
CALL = re.compile(r"(?<![A-Za-z0-9_.>])(v?fprintf|fputs|fputc|putc|v?printf|"
                  r"puts|putchar|perror)\s*\(")


def args_of(src, start):
    """The top-level arguments of the call whose '(' ends at @p start."""
    depth, i, cur, args, quote = 1, start, start, [], None
    while i < len(src):
        c = src[i]
        if quote:
            if c == "\\":
                i += 2
                continue
            if c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                args.append(src[cur:i].strip())
                return args
        elif c == "," and depth == 1:
            args.append(src[cur:i].strip())
            cur = i + 1
        i += 1
    return None


def strip_comments(src):
    """Comments and string contents blanked, offsets kept."""
    out, i, n = list(src), 0, len(src)
    while i < n:
        if src.startswith("/*", i):
            j = src.find("*/", i + 2)
            j = n if j < 0 else j + 2
            for k in range(i, j):
                if out[k] != "\n":
                    out[k] = " "
            i = j
        elif src.startswith("//", i):
            j = src.find("\n", i)
            j = n if j < 0 else j
            for k in range(i, j):
                out[k] = " "
            i = j
        elif src[i] in "\"'":
            q, j = src[i], i + 1
            while j < n and src[j] != q:
                j += 2 if src[j] == "\\" else 1
            for k in range(i + 1, min(j, n)):
                if out[k] != "\n":
                    out[k] = "x"
            i = j + 1
        else:
            i += 1
    return "".join(out)


def violations(root):
    found = []
    for top in ("src", os.path.join("include", "velo")):
        for d, _, files in os.walk(os.path.join(root, top)):
            for f in sorted(files):
                if not f.endswith((".c", ".h", ".inc")) or ".gen." in f:
                    continue
                path = os.path.join(d, f)
                rel = os.path.relpath(path, root).replace(os.sep, "/")
                if rel in SEAM or rel in POSIX_ONLY or rel.startswith(VENDORED):
                    continue
                every = (rel.startswith(MESSAGE_DIRS) or rel in MESSAGE_FILES) \
                    and rel not in NOT_MESSAGES
                with open(path, encoding="utf-8", errors="replace") as fh:
                    raw = fh.read()
                code = strip_comments(raw)
                lines = raw.split("\n")
                for m in CALL.finditer(code):
                    name = m.group(1)
                    args = args_of(raw, m.end())
                    if args is None:
                        continue
                    if name in ("printf", "vprintf", "puts", "putchar",
                                "perror"):
                        stream = "stdout"
                    elif name in ("fputs", "fputc", "putc"):
                        stream = args[-1]
                    else:
                        stream = args[0]
                    if stream not in ("stderr", "stdout") and not every:
                        continue
                    lineno = raw.count("\n", 0, m.start()) + 1
                    end = lineno + raw.count("\n", m.start(),
                                             raw.find(";", m.start()))
                    if any(MARK in lines[k - 1] for k in range(lineno, end + 1)):
                        continue
                    found.append(f"{rel}:{lineno}: {name} to {stream}")
    return found


def self_test():
    with tempfile.TemporaryDirectory() as tmp:
        os.makedirs(os.path.join(tmp, "src", "velo", "apps"))
        os.makedirs(os.path.join(tmp, "src", "velo", "lang"))
        with open(os.path.join(tmp, "src/velo/lang/a.c"), "w") as f:
            f.write('void a(void) {\n    fprintf(stderr, "x\\n");\n'
                    '    fputs("y\\n",\n          stderr);\n'
                    '    printf("z\\n"); /* text-eol: data */\n'
                    '    /* fprintf(stderr, "in a comment"); */\n'
                    '    velo_text_printf(stderr, "ok\\n");\n'
                    '    fprintf(f, "a file\\n");\n'
                    '    puts("fprintf(stderr, a string");\n}\n')
        with open(os.path.join(tmp, "src/velo/apps/b.c"), "w") as f:
            f.write('void b(FILE *out) {\n    fprintf(out, "row\\n");\n}\n')
        with open(os.path.join(tmp, "src/velo/apps/debug_dap.c"), "w") as f:
            f.write('void d(FILE *out) {\n    fprintf(out, "frame");\n}\n')
        os.makedirs(os.path.join(tmp, "src", "velo", "core"))
        with open(os.path.join(tmp, "src/velo/core/text_out.c"), "w") as f:
            f.write('void s(void) {\n    fputs("x", stderr);\n}\n')
        with open(os.path.join(tmp, "src/velo/attach_main.c"), "w") as f:
            f.write('void p(void) {\n    fprintf(stderr, "x\\n");\n}\n')
        got = violations(tmp)
        want = ["src/velo/apps/b.c:2: fprintf to out",
                "src/velo/lang/a.c:2: fprintf to stderr",
                "src/velo/lang/a.c:3: fputs to stderr",
                "src/velo/lang/a.c:9: puts to stdout"]
        if sorted(got) != want:
            print("text_eol: FAIL: the self-test found", got, "not", want)
            return False
    return True


def main():
    if len(sys.argv) != 2:
        print("usage: check_text_eol.py <repo-root>", file=sys.stderr)
        return 2
    if not self_test():
        return 1
    found = violations(sys.argv[1])
    for v in found:
        print(f"text_eol: {v}: write messages through velo/text_out.h, or "
              f"mark data with '{MARK}'")
    if found:
        print(f"text_eol: FAIL ({len(found)})")
        return 1
    print("text_eol: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
