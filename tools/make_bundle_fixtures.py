#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Write the AI bundle fixtures of the `image` module (gitea #67,
docs/ai-container-design.md, AIC1) under tests/fixtures/png/: PNGs whose
main image and nested layer PNGs are Pillow's (12.1 when written), with
`veLY` layer chunks and a `caBX` store spliced in here, and the bad bundles
the bounds refuse. Each `veLY` chunk is: version 1, format, space (0 SRGB,
1 LINEAR, 2 DATA), flags 0, the Latin-1 name, a NUL, the payload. The files
are checked in, so the tests need no Python; rerun only to add a fixture.

Usage: make_bundle_fixtures.py [--out DIR]
"""
import argparse
import io
import os
import struct
import zlib

import numpy as np
from PIL import Image, PngImagePlugin

SIG = b"\x89PNG\r\n\x1a\n"


def chunk(kind, data):
    """One chunk: length, type, data, CRC."""
    return (struct.pack(">I", len(data)) + kind + data +
            struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF))


def png(im, text=None):
    """Pillow's PNG of @p im, with tEXt entries @p text."""
    info = None
    if text:
        info = PngImagePlugin.PngInfo()
        for k, v in text.items():
            info.add_text(k, v)
    b = io.BytesIO()
    im.save(b, "PNG", pnginfo=info)
    return b.getvalue()


def layer(name, payload, space=2, fmt=1, version=1, flags=0):
    """A veLY chunk."""
    return chunk(b"veLY", bytes([version, fmt, space, flags]) +
                 name.encode("latin-1") + b"\x00" + payload)


def chunks_of(data):
    """The (type, whole chunk bytes) list of a PNG."""
    out = []
    pos = 8
    while pos < len(data):
        n = struct.unpack(">I", data[pos:pos + 4])[0]
        out.append((data[pos + 4:pos + 8], data[pos:pos + 12 + n]))
        pos += 12 + n
    return out


def splice(main, before=b"", after=b""):
    """@p main with @p before inserted ahead of its first IDAT and @p after
    ahead of IEND."""
    out = SIG
    seen_idat = False
    for kind, raw in chunks_of(main):
        if kind == b"IDAT" and not seen_idat:
            out += before
            seen_idat = True
        if kind == b"IEND":
            out += after
        out += raw
    return out


def main():
    ap = argparse.ArgumentParser()
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--out", default=os.path.join(here, "..", "tests",
                                                  "fixtures", "png"))
    out = ap.parse_args().out
    os.makedirs(out, exist_ok=True)
    rng = np.random.default_rng(67)
    a = rng.integers(0, 256, (5, 7, 3), dtype=np.uint8)
    d16 = rng.integers(0, 65536, (5, 7), dtype=np.uint16)
    mask = (a[:, :, 0] > 127).astype(np.uint8) * 255
    pose = rng.integers(0, 256, (3, 4, 3), dtype=np.uint8)
    main_png = png(Image.fromarray(a, "RGB"),
                   {"velo:prompt": "a red cube", "velo:seed": "67"})
    depth = png(Image.frombytes("I;16", (7, 5), d16.astype("<u2").tobytes()))
    mask_png = png(Image.fromarray(mask, "L"))
    pose_png = png(Image.fromarray(pose, "RGB"),
                   {"preprocessor": "openpose"})
    files = {}
    files["bundle3"] = splice(main_png, after=layer("pose", pose_png, 0) +
                              layer("depth", depth, 2) +
                              layer("mask", mask_png, 2))
    files["bundle_before"] = splice(main_png, before=layer("mask", mask_png))
    files["bundle_unknown"] = splice(
        main_png, after=layer("mask", mask_png) +
        layer("flow", b"\x00" * 16, 2, fmt=2))
    files["bundle_cabx"] = splice(main_png,
                                  before=chunk(b"caBX", b"c2pa-store-67"),
                                  after=layer("mask", mask_png))
    # The bad ones.
    files["bundle_dup"] = splice(main_png, after=layer("mask", mask_png) +
                                 layer("mask", mask_png))
    files["bundle_nested"] = splice(
        main_png, after=layer("outer", splice(mask_png,
                                              after=layer("inner", depth))))
    files["bundle_nested_cabx"] = splice(
        main_png, after=layer("outer", splice(mask_png,
                                              before=chunk(b"caBX", b"x"))))
    files["bundle_two_cabx"] = splice(main_png, before=chunk(b"caBX", b"a") +
                                      chunk(b"caBX", b"b"))
    files["bundle_bad_version"] = splice(main_png, after=layer(
        "mask", mask_png, version=2))
    files["bundle_bad_flags"] = splice(main_png, after=layer(
        "mask", mask_png, flags=1))
    files["bundle_bad_space"] = splice(main_png, after=layer(
        "mask", mask_png, space=3))
    files["bundle_bad_name"] = splice(main_png, after=layer(" mask",
                                                              mask_png))
    files["bundle_no_nul"] = splice(main_png, after=chunk(
        b"veLY", b"\x01\x01\x02\x00mask"))
    files["bundle_flood"] = splice(main_png, after=b"".join(
        layer("m%d" % i, mask_png) for i in range(65)))
    # A nested PNG cut inside its IHDR: the nested walk's err_truncated,
    # whose offset (8 in the nested PNG) moves into the outer file.
    files["bundle_truncated"] = splice(main_png, after=layer(
        "mask", mask_png[:20]))
    bomb = (SIG + chunk(b"IHDR", struct.pack(">IIBBBBB", 64, 64, 8, 0, 0, 0,
                                             0)) +
            chunk(b"IDAT", zlib.compress(b"\x00" * (64 << 20), 9)) +
            chunk(b"IEND", b""))
    files["bundle_bomb"] = splice(main_png, after=layer("mask", bomb))
    # Text spread over the main image and a layer: each file is within its
    # own 8 MiB, the bundle is past it.
    one_mib = zlib.compress(b"a" * (1 << 20), 9)
    many = b"".join(chunk(b"zTXt", b"k%d\x00\x00" % i + one_mib)
                    for i in range(5))
    heavy = splice(mask_png, before=many)
    files["bundle_text_total"] = splice(splice(main_png, before=many),
                                        after=layer("mask", heavy))
    # One key repeated: the dict keeps the last value, but every value was
    # decoded, so each 7 MiB file still spends the bundle's budget.
    dup = b"".join(chunk(b"zTXt", b"k\x00\x00" + one_mib) for _ in range(7))
    dup += chunk(b"tEXt", b"k\x00x")
    files["bundle_text_dup"] = splice(splice(main_png, before=dup),
                                      after=layer("mask", splice(
                                          mask_png, before=dup)))
    flood = b"".join(chunk(b"tEXt", b"k%d\x00v" % i) for i in range(150))
    files["bundle_text_flood"] = splice(splice(main_png, before=flood),
                                        after=layer("mask", splice(
                                            mask_png, before=flood)))
    for name, data in files.items():
        with open(os.path.join(out, name + ".png"), "wb") as f:
            f.write(data)
    # Every bundle is a PNG Pillow opens, showing the main image.
    for name in ("bundle3", "bundle_before", "bundle_unknown", "bundle_cabx"):
        im = Image.open(os.path.join(out, name + ".png"))
        im.load()
        assert im.size == (7, 5) and np.array_equal(np.asarray(im), a), name
    print("main", int(a.astype(np.uint64).sum()),
          " ".join(str(int(x)) for x in a[0, 0]))
    print("depth", int(d16.astype(np.uint64).sum()), int(d16[0, 0]))
    print("mask", int(mask.astype(np.uint64).sum()), int(mask[0, 0]))
    print("pose", int(pose.astype(np.uint64).sum()),
          " ".join(str(int(x)) for x in pose[0, 0]))
    t = files["bundle_truncated"]
    print("truncated layer payload offset", t.index(b"veLY") + 4 + 4 + 5)


if __name__ == "__main__":
    main()
