#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Write the PNG test fixtures of the `image` module (gitea #1653,
docs/image-design.md section 10, IM2) and print each good file's golden
values: width, height, file depth, channels, the sum of its sample values,
the first pixel and the last, as numpy reads Pillow's decode (16-bit files
through the raw `I;16` buffer, palettes and tRNS expanded as velo decodes
them). The files are checked in under tests/fixtures/png/, so the tests need
no Python; rerun only to add a fixture.

The good files are Pillow's (12.1 when written). The bad ones are built
here from struct and zlib: a bad CRC, a truncation, an IDAT bomb (a 64 x 64
header over 64 MiB of zeros), 257 text chunks, a bad keyword, an axis past
2^24, a header past a tensor's 2^28 samples, an unknown critical chunk, a
zTXt bomb; and the low-bit gray, Adam7 and 16-bit RGBA files Pillow does
not write.

Usage: make_png_fixtures.py [--out DIR]
"""
import argparse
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


def ihdr(w, h, depth=8, ct=2, interlace=0):
    """An IHDR chunk."""
    return chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, depth, ct, 0, 0,
                                      interlace))


def gray_png(w, h, rows, extra=b""):
    """A plain 8-bit gray PNG of the given filtered rows."""
    return (SIG + ihdr(w, h, 8, 0) + extra +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def packed_gray(a, bits):
    """A gray PNG of the 0..255 array @p a at @p bits (1, 2, 4) per sample,
    each sample its top bits; and what a decode answers (each scaled back
    to 0..255 as the PNG spec's sample depth scaling: v * 255 / max)."""
    h, w = a.shape
    top = (1 << bits) - 1
    v = (a.astype(np.uint32) >> (8 - bits)).astype(np.uint32)
    raw = b""
    for y in range(h):
        acc = 0
        n = 0
        row = bytearray()
        for x in range(w):
            acc = (acc << bits) | int(v[y, x])
            n += bits
            if n == 8:
                row.append(acc)
                acc = 0
                n = 0
        if n:
            row.append(acc << (8 - n))
        raw += b"\x00" + bytes(row)
    data = (SIG + ihdr(w, h, bits, 0) + chunk(b"IDAT", zlib.compress(raw)) +
            chunk(b"IEND", b""))
    return data, (v * 255 // top).astype(np.uint64)[:, :, None]


ADAM7 = ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4),
         (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2))


def interlaced_rgb(a):
    """An Adam7-interlaced 8-bit RGB PNG of @p a (H x W x 3), filter 0."""
    h, w, _ = a.shape
    raw = b""
    for x0, y0, dx, dy in ADAM7:
        sub = a[y0::dy, x0::dx]
        if sub.shape[0] == 0 or sub.shape[1] == 0:
            continue
        for row in sub:
            raw += b"\x00" + row.tobytes()
    return (SIG + ihdr(w, h, 8, 2, 1) + chunk(b"IDAT", zlib.compress(raw)) +
            chunk(b"IEND", b""))


def line(name, a, depth):
    """A golden line from the decoded array @p a (H x W x C)."""
    h, w, c = a.shape
    first = " ".join(str(int(x)) for x in a[0, 0])
    last = " ".join(str(int(x)) for x in a[-1, -1])
    return f"{name} {w} {h} {depth} {c} {int(a.sum())} {first} / {last}"


def golden(path):
    """The golden line of a good fixture: what velo's decode_png answers."""
    im = Image.open(path)
    depth = {"1": 1, "L": 8, "LA": 8, "RGB": 8, "RGBA": 8, "P": 8,
             "I;16": 16, "I;16B": 16, "I": 16}[im.mode]
    bits = im.info.get("bits")
    if im.mode == "P" or im.mode == "L":
        # the file's own depth, from IHDR
        with open(path, "rb") as f:
            depth = f.read()[24]
    if im.mode in ("I;16", "I;16B", "I"):
        a = np.array(im, dtype=np.uint32).astype(np.uint64)
        if "transparency" in im.info:
            t = im.info["transparency"]
            alpha = np.where(a == t, 0, 65535).astype(np.uint64)
            a = np.stack([a, alpha], axis=-1)
    elif im.mode == "1":
        a = (np.array(im.convert("L"), dtype=np.uint64))
    elif im.mode == "P":
        has_t = "transparency" in im.info
        a = np.array(im.convert("RGBA" if has_t else "RGB"), dtype=np.uint64)
    elif im.mode in ("L", "RGB") and "transparency" in im.info:
        a = np.array(im.convert("LA" if im.mode == "L" else "RGBA"),
                     dtype=np.uint64)
    else:
        a = np.array(im, dtype=np.uint64)
    if a.ndim == 2:
        a = a[:, :, None]
    h, w, c = a.shape
    first = " ".join(str(int(x)) for x in a[0, 0])
    last = " ".join(str(int(x)) for x in a[-1, -1])
    return f"{w} {h} {depth} {c} {int(a.sum())} {first} / {last}"


def main():
    ap = argparse.ArgumentParser()
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--out", default=os.path.join(here, "..", "tests",
                                                  "fixtures", "png"))
    out = ap.parse_args().out
    os.makedirs(out, exist_ok=True)
    rng = np.random.default_rng(1653)
    a = rng.integers(0, 256, (5, 7, 4), dtype=np.uint8)
    good = []

    def save(name, im, **kw):
        p = os.path.join(out, name + ".png")
        im.save(p, **kw)
        good.append(name)

    save("rgba", Image.fromarray(a, "RGBA"))
    save("rgb", Image.fromarray(a[:, :, :3], "RGB"))
    save("gray8", Image.fromarray(a[:, :, 0], "L"))
    save("gray_alpha", Image.fromarray(a[:, :, :2], "LA"))
    save("gray1", Image.fromarray(a[:, :, 0] > 128).convert("1"))
    extra = []
    for bits in (2, 4):
        data, dec = packed_gray(a[:, :, 0], bits)
        with open(os.path.join(out, f"gray{bits}.png"), "wb") as f:
            f.write(data)
        extra.append(line(f"gray{bits}", dec, bits))
    save("palette", Image.fromarray(a[:, :, :3], "RGB").quantize(16))
    save("palette_trns",
         Image.fromarray(a[:, :, :3], "RGB").quantize(16), transparency=3)
    save("gray_trns", Image.fromarray(a[:, :, 0], "L"),
         transparency=int(a[0, 0, 0]))
    with open(os.path.join(out, "rgb_interlaced.png"), "wb") as f:
        f.write(interlaced_rgb(a[:, :, :3]))
    assert np.array_equal(
        np.array(Image.open(os.path.join(out, "rgb_interlaced.png"))),
        a[:, :, :3])
    extra.append(line("rgb_interlaced", a[:, :, :3].astype(np.uint64), 8))
    # Adam7 past stb's first guess of its stream (the budget's Adam7 term).
    y, x, k = np.meshgrid(np.arange(1024), np.arange(1024), np.arange(3),
                          indexing="ij")
    big = ((y * 3 + x * 5 + k * 85) % 256).astype(np.uint8)
    with open(os.path.join(out, "rgb_interlaced_1024.png"), "wb") as f:
        f.write(interlaced_rgb(big))
    extra.append(line("rgb_interlaced_1024", big.astype(np.uint64), 8))
    g16 = rng.integers(0, 65536, (4, 6)).astype(np.uint16)
    save("gray16", Image.frombytes("I;16", (6, 4), g16.tobytes()))
    info = PngImagePlugin.PngInfo()
    info.add_text("parameters", "a cat, Steps: 20, Sampler: Euler a, "
                  "CFG scale: 7, Seed: 1653, Size: 7x5, café")
    save("a1111", Image.fromarray(a[:, :, :3], "RGB"), pnginfo=info)
    info = PngImagePlugin.PngInfo()
    info.add_text("prompt", "{\"3\": {\"class_type\": \"KSampler\"}}")
    info.add_text("workflow", "{\"nodes\": [" + ", ".join(
        "{\"id\": %d}" % i for i in range(200)) + "]}", zip=True)
    info.add_itxt("Comment", "ünïcödé ✓", lang="en", tkey="Kommentar")
    save("comfyui", Image.fromarray(a[:, :, :3], "RGB"), pnginfo=info)
    info = PngImagePlugin.PngInfo()
    info.add(b"gAMA", struct.pack(">I", 100000))
    save("linear", Image.fromarray(a[:, :, :3], "RGB"), pnginfo=info)
    info = PngImagePlugin.PngInfo()
    info.add(b"sRGB", b"\x00")
    info.add(b"gAMA", struct.pack(">I", 100000))
    save("srgb", Image.fromarray(a[:, :, :3], "RGB"), pnginfo=info)

    # 16-bit RGBA: Pillow has no RGBA;16 mode, so written here (filter 0).
    r16 = rng.integers(0, 65536, (3, 2, 4)).astype(">u2")
    raw = b"".join(b"\x00" + r16[y].tobytes() for y in range(3))
    with open(os.path.join(out, "rgba16.png"), "wb") as f:
        f.write(SIG + ihdr(2, 3, 16, 6) + chunk(b"IDAT", zlib.compress(raw)) +
                chunk(b"IEND", b""))
    s = int(r16.astype(np.uint64).sum())
    golden_rgba16 = (f"2 3 16 4 {s} " +
                     " ".join(str(int(x)) for x in r16[0, 0]) + " / " +
                     " ".join(str(int(x)) for x in r16[-1, -1]))

    rows = b"".join(b"\x00" + bytes(range(y * 4, y * 4 + 4)) for y in range(3))
    bad = {}
    ok = gray_png(4, 3, rows)
    bad["bad_crc"] = ok[:-5] + bytes([ok[-5] ^ 1]) + ok[-4:]
    bad["truncated"] = ok[:40]
    bad["not_png"] = b"GIF89a" + b"\x00" * 40
    bad["no_iend"] = ok[:-12]
    bom = (SIG + ihdr(64, 64, 8, 0) +
           chunk(b"IDAT", zlib.compress(b"\x00" * (64 << 20), 9)) +
           chunk(b"IEND", b""))
    bad["idat_bomb"] = bom
    many = b"".join(chunk(b"tEXt", b"k%d\x00v" % i) for i in range(257))
    bad["text_flood"] = gray_png(4, 3, rows, many)
    bad["bad_keyword"] = gray_png(4, 3, rows, chunk(b"tEXt", b" lead\x00v"))
    bad["axis_huge"] = (SIG + ihdr(1 << 25, 1, 8, 0) +
                        chunk(b"IDAT", zlib.compress(b"")) +
                        chunk(b"IEND", b""))
    bad["tensor_cap"] = (SIG + ihdr(11585, 11585, 8, 6) +
                         chunk(b"IDAT", zlib.compress(b"")) +
                         chunk(b"IEND", b""))
    bad["huge_ihdr"] = (SIG + ihdr(65535, 65535, 16, 6) +
                        chunk(b"IDAT", zlib.compress(b"")) +
                        chunk(b"IEND", b""))
    bad["unknown_critical"] = gray_png(4, 3, rows, chunk(b"ABCD", b"x"))
    ztxt = zlib.compress(b"a" * (2 << 20), 9)
    bad["ztxt_bomb"] = gray_png(4, 3, rows, chunk(b"zTXt", b"k\x00\x00" + ztxt))
    one_mib = zlib.compress(b"a" * (1 << 20), 9)
    bad["text_total"] = gray_png(4, 3, rows, b"".join(
        chunk(b"zTXt", b"k%d\x00\x00" % i + one_mib) for i in range(9)))
    with open(os.path.join(out, "empty_text.png"), "wb") as f:
        f.write(gray_png(4, 3, rows,
                         chunk(b"zTXt", b"k\x00\x00" + zlib.compress(b"")) +
                         chunk(b"iTXt", b"k2\x00\x01\x00\x00\x00" +
                               zlib.compress(b""))))
    assert Image.open(os.path.join(out, "empty_text.png")).text == \
        {"k": "", "k2": ""}
    bad["bad_idat"] = (SIG + ihdr(4, 3, 8, 0) +
                       chunk(b"IDAT", b"\x78\x9c\xff\xff\xff") +
                       chunk(b"IEND", b""))
    for name, data in bad.items():
        with open(os.path.join(out, name + ".png"), "wb") as f:
            f.write(data)

    for name in good:
        print(name, golden(os.path.join(out, name + ".png")))
    print("rgba16", golden_rgba16)
    for x in extra:
        print(x)


if __name__ == "__main__":
    main()
