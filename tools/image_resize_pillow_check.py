#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The Pillow half of tools/image_resize_pillow_check.sh (gitea #1653, IM3):
Pillow writes source PNGs, velo resizes them, and each result is compared
with Pillow's own resize of the same source.

  image_resize_pillow_check.py prepare <dir>    writes the sources, prints
                                                 the cases on one line
  image_resize_pillow_check.py verify <dir>     compares velo's results
Exit 0 when every case holds, 1 otherwise.

BILINEAR is Pillow's `Image.resize(..., BILINEAR)` and must be EQUAL when
velo runs its passes in Pillow's order (horizontal first). Velo takes the
vertical pass first only when the horizontal-first intermediate would be
larger than both images; then Pillow's 8-bit intermediate rounds at other
places, and the tolerance is 1 per sample, or 3 with alpha (a colour's
difference weighted by its alpha, max_diff: both filter 8-bit premultiplied
colour, whose rounding a division by a small alpha magnifies). AREA is
compared with Pillow's BOX at whole-number factors (the same mean there,
though Pillow rounds premultiplied colour to 8 bits first), within 1, or 2
with alpha. NEAREST is the exact `floor((x + 0.5) * in / out)` per axis,
which Pillow's float arithmetic misses at some ties, so it is checked
against numpy, EQUAL.
"""
import os
import sys

import numpy as np
from PIL import Image

MODES = {1: "L", 2: "LA", 3: "RGB", 4: "RGBA"}
NEAREST, BILINEAR, AREA = 0, 1, 2


def cases():
    """(n, channels, in w, in h, out w, out h, filter), seeded."""
    rng = np.random.default_rng(1653)
    out = []
    for c in range(1, 5):
        # down, up, mixed, identity-width and big downscale per model
        for iw, ih, ow, oh in ((37, 23, 11, 7), (5, 4, 23, 17),
                               (19, 31, 40, 9), (16, 16, 16, 5),
                               (97, 61, 13, 9), (1, 9, 7, 3)):
            out.append((c, iw, ih, ow, oh, BILINEAR))
        out.append((c, 36, 24, 12, 8, AREA))
        out.append((c, 30, 20, 10, 5, AREA))
        out.append((c, 13, 7, 29, 4, NEAREST))
        # a span past the 256 cached taps: 700 to 2 (BILINEAR), 600 to 2
        out.append((c, 700, 3, 2, 3, BILINEAR))
        out.append((c, 600, 2, 2, 1, AREA))
    for _ in range(40):
        c = int(rng.integers(1, 5))
        iw, ih = (int(v) for v in rng.integers(1, 48, 2))
        ow, oh = (int(v) for v in rng.integers(1, 64, 2))
        out.append((c, iw, ih, ow, oh, BILINEAR))
    return [(n,) + t for n, t in enumerate(out)]


def source(n, c, w, h):
    """Case @p n's source pixels: random, a quarter of any alpha 0."""
    rng = np.random.default_rng(7000 + n)
    a = rng.integers(0, 256, (h, w, c), dtype=np.uint8)
    if c in (2, 4):
        a[:, :, -1][rng.random((h, w)) < 0.25] = 0
    return a


def pillow_image(a):
    c = a.shape[2]
    return Image.fromarray(a[:, :, 0] if c == 1 else a, MODES[c])


def expected(a, ow, oh, f):
    """What velo must answer, and the tolerance per sample."""
    h, w, c = a.shape
    if f == NEAREST:
        ys = ((2 * np.arange(oh) + 1) * h) // (2 * oh)
        xs = ((2 * np.arange(ow) + 1) * w) // (2 * ow)
        return a[ys][:, xs], 0
    alpha = c in (2, 4)
    if f == AREA:
        im = pillow_image(a).resize((ow, oh), Image.Resampling.BOX)
        return np.array(im).reshape(oh, ow, c), 2 if alpha else 1
    im = pillow_image(a).resize((ow, oh), Image.Resampling.BILINEAR)
    both = ow != w and oh != h
    hfirst = not both or ow * h <= max(w * h, ow * oh)
    return np.array(im).reshape(oh, ow, c), 0 if hfirst else 3 if alpha else 1


def max_diff(got, want):
    """The largest difference per sample; with alpha, a colour's difference
    counts in proportion to its alpha (straight colour at alpha 1 of 255
    holds a premultiplied value's error times 255, so any two resizers
    that differ in rounding differ there)."""
    g = got.astype(np.float64)
    w = want.astype(np.float64)
    d = np.abs(g - w)
    c = got.shape[2]
    if c in (2, 4):
        d[:, :, :c - 1] *= np.maximum(g[:, :, -1:], w[:, :, -1:]) / 255.0
    return int(np.ceil(d.max() - 1e-9))


def main():
    if len(sys.argv) != 3 or sys.argv[1] not in ("prepare", "verify"):
        print(__doc__, file=sys.stderr)
        return 2
    d = sys.argv[2]
    if sys.argv[1] == "prepare":
        specs = []
        for n, c, iw, ih, ow, oh, f in cases():
            pillow_image(source(n, c, iw, ih)).save(
                os.path.join(d, f"src_{n}.png"))
            specs.append(f"{n},{ow},{oh},{f}")
        print(" ".join(specs))
        return 0
    bad = 0
    exact = 0
    for n, c, iw, ih, ow, oh, f in cases():
        want, tol = expected(source(n, c, iw, ih), ow, oh, f)
        im = Image.open(os.path.join(d, f"out_{n}.png"))
        got = np.array(im).reshape(im.size[1], im.size[0], -1)
        if got.shape != want.shape:
            print(f"FAIL case {n}: velo {got.shape}, want {want.shape}")
            bad = 1
            continue
        diff = max_diff(got, want)
        exact += diff == 0
        if diff > tol:
            print(f"FAIL case {n} ({c} channels, {iw} x {ih} -> {ow} x {oh}, "
                  f"filter {f}): off by {diff}, tolerance {tol}")
            bad = 1
    if not bad:
        print(f"image_resize_pillow_check: OK ({len(cases())} cases, "
              f"{exact} equal to the sample)")
    return bad


if __name__ == "__main__":
    sys.exit(main())
