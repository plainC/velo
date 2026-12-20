#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The vendored libsodium subset, derived from an unpacked release.

    sodium_vendor.py copy <release-dir> <dest-dir>
    sodium_vendor.py check <release-dir> <dest-dir>
    sodium_vendor.py sources <dest-dir>

<release-dir> is an unpacked libsodium-<version> tarball; <dest-dir> is
src/velo/lib/sodium. The C sources are the ones <dest-dir>/VENDOR.txt lists
between `BEGIN SOURCES` and `END SOURCES` (paths under the release's
src/libsodium/). The headers are what those sources reach through quoted
#include lines, every #if arm taken (each name resolved against the includer's
directory, then include/sodium, then include), so a header only another
platform's arm needs is still taken. Upstream's LICENSE comes along.

copy    writes the sources, their headers and LICENSE under <dest-dir>, byte
        for byte, at their paths under src/libsodium/ (LICENSE at the top).
check   holds <dest-dir> to the release: every derived file present and equal
        to upstream's, and no file under <dest-dir> beyond those and ours
        (VENDOR.txt, velo_sodium_config.h, velo_sodium_prefix.h). The gate
        `sodium_upstream` runs it on the fetched release.
sources prints the source list, one path per line. src/CMakeLists.txt lists
        the same sources by hand (the spdx boundary reads that list);
        sodium_symbols' member count holds the two lists together.

Exit 0 done, 1 a mismatch (each named on stderr), 2 usage.
"""
import filecmp
import os
import re
import shutil
import sys

OURS = {"VENDOR.txt", "velo_sodium_config.h", "velo_sodium_prefix.h"}
INCLUDE_DIRS = ("include/sodium", "include")
INCLUDE_RE = re.compile(r'^\s*#\s*include\s+"([^"]+)"')


def sources(dest):
    """The C sources VENDOR.txt names, in its order."""
    out = []
    inside = False
    with open(os.path.join(dest, "VENDOR.txt"), encoding="utf-8") as f:
        for line in f:
            word = line.strip()
            if word == "BEGIN SOURCES":
                inside = True
            elif word == "END SOURCES":
                inside = False
            elif inside and word:
                out.append(word)
    if not out:
        sys.exit("sodium_vendor: VENDOR.txt names no sources")
    return out


def closure(lib, srcs):
    """The headers the sources reach, relative to <release>/src/libsodium.

    A name no directory holds is skipped: upstream's randombytes.c names a
    randombytes_internal.h that the release does not ship (an arm velo never
    takes)."""
    seen = set()
    todo = list(srcs)
    while todo:
        rel = todo.pop()
        if rel in seen:
            continue
        seen.add(rel)
        here = os.path.dirname(rel)
        with open(os.path.join(lib, rel), encoding="utf-8",
                  errors="replace") as f:
            for line in f:
                m = INCLUDE_RE.match(line)
                if not m:
                    continue
                for base in (here,) + INCLUDE_DIRS:
                    cand = os.path.normpath(os.path.join(base, m.group(1)))
                    if os.path.isfile(os.path.join(lib, cand)):
                        todo.append(cand)
                        break
    return sorted(p for p in seen if not p.endswith(".c"))


def derived(release, dest):
    """(upstream path, vendored path) for every derived file."""
    lib = os.path.join(release, "src", "libsodium")
    srcs = sources(dest)
    pairs = [(os.path.join(release, "LICENSE"), os.path.join(dest, "LICENSE"))]
    for rel in srcs + closure(lib, srcs):
        pairs.append((os.path.join(lib, rel), os.path.join(dest, rel)))
    return pairs


def copy(release, dest):
    for src, dst in derived(release, dest):
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
    return 0


def check(release, dest):
    bad = 0
    want = set()
    for src, dst in derived(release, dest):
        want.add(os.path.relpath(dst, dest))
        if not os.path.isfile(src):
            print(f"sodium_vendor: {src}: not in the release", file=sys.stderr)
            bad += 1
        elif not os.path.isfile(dst):
            print(f"sodium_vendor: {dst}: missing", file=sys.stderr)
            bad += 1
        elif not filecmp.cmp(src, dst, shallow=False):
            print(f"sodium_vendor: {dst}: differs from upstream",
                  file=sys.stderr)
            bad += 1
    for top, _dirs, files in os.walk(dest):
        for name in files:
            rel = os.path.relpath(os.path.join(top, name), dest)
            if rel not in want and rel not in OURS:
                print(f"sodium_vendor: {rel}: not derived from the release",
                      file=sys.stderr)
                bad += 1
    if bad:
        return 1
    print(f"sodium_vendor: OK ({len(want)} files equal to upstream's)")
    return 0


def main(argv):
    if len(argv) == 3 and argv[1] == "sources":
        print("\n".join(sources(argv[2])))
        return 0
    if len(argv) == 4 and argv[1] in ("copy", "check"):
        if not os.path.isdir(os.path.join(argv[2], "src", "libsodium")):
            sys.exit(f"sodium_vendor: {argv[2]} is no unpacked release")
        return (copy if argv[1] == "copy" else check)(argv[2], argv[3])
    print(__doc__, file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
