#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The Pillow half of tools/png_pillow_check.sh (gitea #1653, IM2): Pillow
writes PNGs that velo's decoder reads, and reads the PNGs velo's encoder
wrote, each side checked against numpy; and opens the AI bundle velo wrote
(gitea #67, AIC2) as its main image, its `veLY` layers extracted by the
reader docs/ai-container-design.md section 6 describes.

  png_pillow_check.py prepare <dir>          writes Pillow's files, prints
                                              their names on one line
  png_pillow_check.py verify <dir> <out>      checks velo's lines for them
                                              (<out>) and velo's own files
Exit 0 when every check holds, 1 otherwise.
"""
import io
import os
import struct
import sys

import numpy as np
from PIL import Image, PngImagePlugin

PRINTED = ("Software", "prompt")


def pillow_files(d):
    """Pillow's files: name -> (the 8-bit array velo should answer, the
    text entries)."""
    rng = np.random.default_rng(2026)
    a = rng.integers(0, 256, (19, 29, 4), dtype=np.uint8)
    g16 = rng.integers(0, 65536, (9, 13)).astype(np.uint16)
    out = {}

    def text():
        t = {"parameters": "Steps: 30, Seed: 7",
             "workflow": "{\"nodes\": []}" * 100, "Title": "café ✓"}
        info = PngImagePlugin.PngInfo()
        info.add_text("parameters", t["parameters"])
        info.add_text("workflow", t["workflow"], zip=True)
        info.add_itxt("Title", t["Title"])
        return info, {k: len(v.encode()) for k, v in t.items()}

    for name, mode, arr in (("p_l", "L", a[:, :, 0]),
                            ("p_la", "LA", a[:, :, :2]),
                            ("p_rgb", "RGB", a[:, :, :3]),
                            ("p_rgba", "RGBA", a)):
        info, meta = text()
        Image.fromarray(arr, mode).save(os.path.join(d, name + ".png"),
                                        pnginfo=info)
        out[name] = (arr.reshape(arr.shape[0], arr.shape[1], -1), meta)
    pal = Image.fromarray(a[:, :, :3], "RGB").quantize(64)
    pal.save(os.path.join(d, "p_pal.png"))
    out["p_pal"] = (np.array(pal.convert("RGB")), {})
    Image.frombytes("I;16", (13, 9), g16.tobytes()).save(
        os.path.join(d, "p_l16.png"))
    n8 = ((g16.astype(np.uint64) * 255 + 32767) // 65535).astype(np.uint8)
    out["p_l16"] = (n8[:, :, None], {})
    return out


def line(name, arr, meta):
    """velo's line for @p arr and its text entries (UTF-8 byte counts)."""
    a = arr.astype(np.uint64)
    first = " ".join(str(int(x)) for x in a[0, 0])
    last = " ".join(str(int(x)) for x in a[-1, -1])
    keys = ",".join(f"{k}={meta[k]}" for k in sorted(meta))
    h, w, c = a.shape
    return f"{name} {w} {h} {c} {int(a.sum())} {first} / {last} {keys}"


def velo_pattern(w, h, c, wide):
    """The pattern tests/system/scripts/png_interop.velo writes."""
    y, x, k = np.meshgrid(np.arange(h), np.arange(w), np.arange(c),
                          indexing="ij")
    if wide:
        return ((y * 7919 + x * 4099 + k * 30011) % 65536).astype(np.uint16)
    return ((y * 31 + x * 17 + k * 101) % 256).astype(np.uint8)


def check_velo_files(d):
    """Pillow reads each file velo wrote: its pixels and its text."""
    bad = 0
    modes8 = {1: "L", 2: "LA", 3: "RGB", 4: "RGBA"}
    for c in range(1, 5):
        p = os.path.join(d, f"velo8_{c}.png")
        im = Image.open(p)
        im.load()
        want = velo_pattern(23, 17, c, False)
        got = np.array(im).reshape(17, 23, -1)
        meta = im.text
        if im.mode != modes8[c] or not np.array_equal(got, want):
            print(f"FAIL velo8_{c}: Pillow reads mode {im.mode}, pixels "
                  f"{'equal' if np.array_equal(got, want) else 'differ'}")
            bad = 1
        if meta.get("Software") != "velo" or \
                meta.get("prompt") != "ünïcödé " + "x" * 2000:
            print(f"FAIL velo8_{c}: Pillow reads text {sorted(meta)}")
            bad = 1
    for c in range(1, 5):
        p = os.path.join(d, f"velo16_{c}.png")
        raw = open(p, "rb").read()
        want = velo_pattern(11, 7, c, True)
        im = Image.open(p)
        im.load()
        if c == 1:
            got = np.array(im).astype(np.uint16).reshape(7, 11, 1)
            ok = im.mode.startswith("I") and np.array_equal(got, want)
        else:
            # Pillow narrows a 16-bit colour PNG to 8 bits: check the header
            # and Pillow's narrowing of our samples (v >> 8).
            got = np.array(im).reshape(7, 11, -1)
            if c == 2:
                # gray+alpha 16 comes back as RGBA: gray in R, G and B
                got = got[:, :, [0, 3]]
            ok = (raw[24] == 16 and
                  np.array_equal(got[:, :, :c], (want >> 8).astype(np.uint8)))
        if not ok or im.text.get("Software") != "velo":
            print(f"FAIL velo16_{c}: Pillow reads mode {im.mode}")
            bad = 1
    return bad


def bundle_layers(raw):
    """The `veLY` chunks of a PNG: name -> (space, nested PNG bytes)."""
    out = {}
    pos = 8
    while pos < len(raw):
        n = struct.unpack(">I", raw[pos:pos + 4])[0]
        kind = raw[pos + 4:pos + 8]
        data = raw[pos + 8:pos + 8 + n]
        if kind == b"veLY":
            nul = data.index(b"\x00", 4)
            if data[0] != 1 or data[1] != 1 or data[3] != 0:
                raise ValueError("bad veLY header")
            out[data[4:nul].decode("latin-1")] = (data[2], data[nul + 1:])
        pos += 12 + n
    return out


def check_velo_bundle(d):
    """Pillow shows the bundle as its main image; each layer is a PNG."""
    p = os.path.join(d, "velo_bundle.png")
    raw = open(p, "rb").read()
    im = Image.open(p)
    im.load()
    ok = (im.mode == "RGB" and
          np.array_equal(np.array(im), velo_pattern(23, 17, 3, False)) and
          im.text.get("velo:prompt") == "a cube")
    layers = bundle_layers(raw)
    ok = ok and sorted(layers) == ["depth", "mask"]
    if ok:
        sp, png = layers["depth"]
        dep = Image.open(io.BytesIO(png))
        dep.load()
        got = np.array(dep).astype(np.uint16).reshape(7, 11, 1)
        ok = sp == 2 and np.array_equal(got, velo_pattern(11, 7, 1, True))
        sp, png = layers["mask"]
        msk = Image.open(io.BytesIO(png))
        msk.load()
        got = np.array(msk).reshape(17, 23, 1)
        ok = ok and sp == 2 and np.array_equal(
            got, velo_pattern(23, 17, 1, False))
    if not ok:
        print("FAIL velo_bundle: Pillow's view of the bundle or a layer "
              "differs")
        return 1
    return 0


def main():
    if len(sys.argv) == 3 and sys.argv[1] == "prepare":
        print(" ".join(sorted(pillow_files(sys.argv[2]))))
        return 0
    if len(sys.argv) != 4 or sys.argv[1] != "verify":
        print(__doc__, file=sys.stderr)
        return 2
    d = sys.argv[2]
    os.makedirs(os.path.join(d, "again"), exist_ok=True)
    files = pillow_files(os.path.join(d, "again"))
    got = open(sys.argv[3], encoding="utf-8").read().splitlines()
    want = [line(n, *files[n]) for n in sorted(files)]
    bad = 0
    if got != want:
        print("FAIL velo's decode of Pillow's files:")
        for g, w in zip(got + [""] * len(want), want + [""] * len(got)):
            if g != w:
                print(f"  velo   {g}\n  numpy  {w}")
        bad = 1
    bad |= check_velo_files(d)
    bad |= check_velo_bundle(d)
    if not bad:
        print(f"png_pillow_check: OK ({len(want)} Pillow files read by velo, "
              "8 velo files and a bundle of 2 layers read by Pillow)")
    return bad


if __name__ == "__main__":
    sys.exit(main())
