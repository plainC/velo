#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Contrast report for the shell `edit`'s syntax theme (gitea #1100).

Reads `_ansi_theme` from src/velo/lang/stdlib/velo/syntax.velo (one
`term.style(...)` row per Capture, ANSI-16 names called as `term.red()`), and the
`term.rgb(r, g, b)` comment row `theme` swaps in at ColorLevel.TRUECOLOR, and,
for
each palette below, reports every capture's
slot, hex, WCAG 2.2 contrast ratio and APCA Lc against the palette background,
the CIEDE2000 distance between capture pairs that sit side by side in code, and
whether such a pair merges for a deuteranope or protanope (Machado 2009,
severity 1.0, in linear RGB).

Targets (docs/shell.md, "Syntax colours"): WCAG >= 4.5 (AA body text), APCA
|Lc| >= 75 for code text and >= 60 for comments; dE2000 >= 20 between
neighbours, and >= 10 after the CVD simulation. YouTube re-encodes 4:2:0
(chroma at half resolution), so thin glyphs keep their legibility in
luminance: the Lc column matters more than hue, and a saturated red or blue
text colour on a dark ground is flagged `smear`.

APCA is the 0.0.98G-4g reference (github.com/Myndex/SAPC-APCA): sRGB
coefficients 0.2126729/0.7151522/0.0721750 on x^2.4, soft black clamp
blkThrs 0.022 and blkClmp 1.414, normBG 0.56, normTXT 0.57, revTXT 0.62,
revBG 0.65, scaleBoW = scaleWoB 1.14, loBoWoffset = loWoBoffset 0.027,
deltaYmin 0.0005, loClip 0.1.

Usage: python3 tools/syntax_contrast.py [--palette NAME] [--strict]
  --strict  exit 1 when a Dracula row of the TRUECOLOR theme misses its
            target (the ANSI theme's comment misses by design, see
            docs/shell.md).
"""

import argparse
import math
import os
import re
import sys

# Ptyxis built-in palettes (gresource /org/gnome/Ptyxis/palettes/*.palette),
# the "Dark" variants; Dracula Light is that palette's light variant.
PALETTES = {
    "dracula": {
        "fg": "f8f8f2", "bg": "282a36",
        "ansi": "21222c ff5555 50fa7b f1fa8c bd93f9 ff79c6 8be9fd f8f8f2 "
                "6272a4 ff6e6e 69ff94 ffffa5 d6acff ff92df a4ffff ffffff",
    },
    "gnome": {
        "fg": "ffffff", "bg": "1c1c1f",
        "ansi": "241f31 c01c28 2ec27e f5c211 1e78e4 9841bb 0ab9dc c0bfbc "
                "5e5c64 ed333b 57e389 f8e45c 51a1ff c061cb 4fd2fd f6f5f4",
    },
    "dracula-light": {
        "fg": "282a36", "bg": "ffffff",
        "ansi": "f1f2ff b60021 006800 515f00 6946a3 a41d74 006274 f8f8f2 "
                "8393c7 ac202f 006803 585e06 6c4993 962f7c 006465 595959",
    },
}

CAPTURES = ["default", "keyword", "type", "string", "number", "comment",
            "function", "constant", "operator", "attribute", "error"]

SLOTS = {n: i for i, n in enumerate(
    "black red green yellow blue magenta cyan white bright_black bright_red "
    "bright_green bright_yellow bright_blue bright_magenta bright_cyan "
    "bright_white".split())}

# Captures that touch in real code: `x: int`, `task f(`, `return True`,
# `a + 1`, `"s" # c`, `@attr`, ...
NEIGHBOURS = [
    ("keyword", "type"), ("keyword", "function"), ("keyword", "constant"),
    ("keyword", "string"), ("keyword", "number"), ("keyword", "operator"),
    ("type", "function"), ("type", "operator"), ("string", "number"),
    ("string", "comment"), ("number", "operator"), ("number", "constant"),
    ("function", "operator"), ("attribute", "string"), ("attribute", "type"),
    ("attribute", "keyword"), ("constant", "operator"),
]

# No pink or purple ANSI slot reaches Lc 75 on Dracula's ground (the best,
# bright_blue, is 63): those captures are held to the 60 floor and carry
# weight or slant instead. The error marker is a few bold glyphs on a ground.
APCA_TARGET = {"comment": 60, "keyword": 60, "number": 60, "constant": 60,
               "attribute": 60, "error": 45}
APCA_DEFAULT = 75
# The TRUECOLOR comment row: WCAG 4.5 and Lc 45 on
# Dracula's ground, a comment kept quieter than code.
APCA_TRUECOLOR_COMMENT = 45


def parse_hex(h):
    return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))


def lin(c):
    c /= 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def luminance(rgb):
    r, g, b = (lin(c) for c in rgb)
    return 0.2126 * r + 0.7152 * g + 0.0722 * b


def wcag(fg, bg):
    a, b = luminance(fg), luminance(bg)
    if a < b:
        a, b = b, a
    return (a + 0.05) / (b + 0.05)


def apca(fg, bg):
    """Lc of text `fg` on `bg` (positive: dark text on light)."""
    def y(rgb):
        r, g, b = (((c / 255.0) ** 2.4) for c in rgb)
        v = 0.2126729 * r + 0.7151522 * g + 0.0721750 * b
        return v if v >= 0.022 else v + (0.022 - v) ** 1.414
    yt, yb = y(fg), y(bg)
    if abs(yb - yt) < 0.0005:
        return 0.0
    if yb > yt:
        s = (yb ** 0.56 - yt ** 0.57) * 1.14
        return 0.0 if s < 0.1 else (s - 0.027) * 100
    s = (yb ** 0.65 - yt ** 0.62) * 1.14
    return 0.0 if s > -0.1 else (s + 0.027) * 100


def to_lab(rgb):
    r, g, b = (lin(c) for c in rgb)
    x = (0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047
    y = 0.2126729 * r + 0.7151522 * g + 0.0721750 * b
    z = (0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883

    def f(t):
        return t ** (1 / 3) if t > 216 / 24389 else (24389 / 27 * t + 16) / 116
    fx, fy, fz = f(x), f(y), f(z)
    return 116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)


def de2000(l1, l2):
    L1, a1, b1 = l1
    L2, a2, b2 = l2
    c1, c2 = math.hypot(a1, b1), math.hypot(a2, b2)
    cb = (c1 + c2) / 2
    g = 0.5 * (1 - math.sqrt(cb ** 7 / (cb ** 7 + 25 ** 7)))
    a1p, a2p = (1 + g) * a1, (1 + g) * a2
    c1p, c2p = math.hypot(a1p, b1), math.hypot(a2p, b2)
    h1 = math.degrees(math.atan2(b1, a1p)) % 360
    h2 = math.degrees(math.atan2(b2, a2p)) % 360
    dl, dc = L2 - L1, c2p - c1p
    if c1p * c2p == 0:
        dh = 0.0
    else:
        dh = h2 - h1
        dh += 360 if dh < -180 else -360 if dh > 180 else 0
    dH = 2 * math.sqrt(c1p * c2p) * math.sin(math.radians(dh / 2))
    lb, cbp = (L1 + L2) / 2, (c1p + c2p) / 2
    if c1p * c2p == 0:
        hb = h1 + h2
    elif abs(h1 - h2) <= 180:
        hb = (h1 + h2) / 2
    else:
        hb = (h1 + h2 + (360 if h1 + h2 < 360 else -360)) / 2
    t = (1 - 0.17 * math.cos(math.radians(hb - 30))
         + 0.24 * math.cos(math.radians(2 * hb))
         + 0.32 * math.cos(math.radians(3 * hb + 6))
         - 0.20 * math.cos(math.radians(4 * hb - 63)))
    sl = 1 + 0.015 * (lb - 50) ** 2 / math.sqrt(20 + (lb - 50) ** 2)
    sc, sh = 1 + 0.045 * cbp, 1 + 0.015 * cbp * t
    dth = 30 * math.exp(-(((hb - 275) / 25) ** 2))
    rc = 2 * math.sqrt(cbp ** 7 / (cbp ** 7 + 25 ** 7))
    rt = -rc * math.sin(math.radians(2 * dth))
    return math.sqrt((dl / sl) ** 2 + (dc / sc) ** 2 + (dH / sh) ** 2
                     + rt * (dc / sc) * (dH / sh))


# Machado, Oliveira, Fernandes 2009, severity 1.0, on linear RGB.
CVD = {
    "deut": ((0.367322, 0.860646, -0.227968),
             (0.280085, 0.672501, 0.047413),
             (-0.011820, 0.042940, 0.968881)),
    "prot": ((0.152286, 1.052583, -0.204868),
             (0.114503, 0.786281, 0.099216),
             (-0.003882, -0.048116, 1.051998)),
}


def simulate(rgb, kind):
    m = CVD[kind]
    v = [lin(c) for c in rgb]
    out = []
    for row in m:
        x = max(0.0, min(1.0, sum(a * b for a, b in zip(row, v))))
        s = 12.92 * x if x <= 0.0031308 else 1.055 * x ** (1 / 2.4) - 0.055
        out.append(round(255 * s))
    return tuple(out)


def read_theme(path):
    """[(slot name or None, bg slot or None, mods)] per capture, in order."""
    src = open(path, encoding="utf-8").read()
    body = src.split("task _ansi_theme(", 1)[1].split("task theme(", 1)[0]
    body = body.split("return [", 1)[1]
    rows = []
    for m in re.finditer(r"term\.style\(((?:[^()]|\(\))*)\)", body):
        args = [a.strip() for a in m.group(1).split(",") if a.strip()]
        if any("=" in a for a in args):
            sys.exit("theme: only positional term.style(...) arguments")
        fg = bg = None
        mods = []
        slot = 0
        for a in args:
            if "Modifier" in a:
                mods.append(a.split("Modifier.")[-1])
                continue
            a = a.replace("term.", "").replace("()", "")
            name = None if a == "Default" else a
            if slot == 0:
                fg = name
            else:
                bg = name
            slot += 1
        rows.append((fg, bg, mods))
    return rows


def read_truecolor_comment(path):
    """The hex of the comment row `theme` returns at ColorLevel.TRUECOLOR."""
    src = open(path, encoding="utf-8").read()
    body = src.split("task theme(", 1)[1].split("# ----", 1)[0]
    m = re.search(r"rows\[int\(Capture\.COMMENT\)\] = term\.style\("
                  r"term\.rgb\((0x[0-9a-f]+), (0x[0-9a-f]+), (0x[0-9a-f]+)\)\)",
                  body)
    if not m:
        sys.exit("theme: no TRUECOLOR comment row found")
    return "".join(f"{int(g, 16):02x}" for g in m.groups())


def report(name, pal, theme, truecolor_comment=None):
    bgc = parse_hex(pal["bg"])
    ansi = [parse_hex(h) for h in pal["ansi"].split()]
    fgd = parse_hex(pal["fg"])
    bad = []
    if truecolor_comment:
        name += " + truecolor comment"
    print(f"== {name}  bg #{pal['bg']}  fg #{pal['fg']}")
    print(f"{'capture':10} {'slot':15} {'hex':8} {'WCAG':>5} {'APCA':>6}"
          f"  notes")
    cols = {}
    for cap, (fgn, bgn, mods) in zip(CAPTURES, theme):
        ground = bgc
        rgb = fgd if fgn is None else ansi[SLOTS[fgn]]
        if cap == "comment" and truecolor_comment:
            rgb = parse_hex(truecolor_comment)
        if bgn is not None:
            ground = ansi[SLOTS[bgn]]
        cols[cap] = rgb
        w, lc = wcag(rgb, ground), apca(rgb, ground)
        need = APCA_TARGET.get(cap, APCA_DEFAULT)
        if cap == "comment" and truecolor_comment:
            need = APCA_TRUECOLOR_COMMENT
        notes = []
        if w < 4.5 or abs(lc) < need:
            notes.append(f"FAIL(need 4.5 / {need})")
            bad.append(cap)
        r, g, b = rgb
        if bgn is None and ((r > 200 and g < 120 and b < 120)
                            or (b > 200 and r < 120 and g < 120)):
            notes.append("smear")
        if mods:
            notes.append("+".join(mods))
        label = (fgn or "default") + (f" on {bgn}" if bgn else "")
        if cap == "comment" and truecolor_comment:
            label = "#" + truecolor_comment
        print(f"{cap:10} {label:15} #{rgb[0]:02x}{rgb[1]:02x}{rgb[2]:02x}"
              f" {w:5.2f} {lc:6.1f}  {' '.join(notes)}")
    print("neighbours (dE2000 normal / deuteranope / protanope):")
    for a, b in NEIGHBOURS:
        ra, rb = cols[a], cols[b]
        d0 = de2000(to_lab(ra), to_lab(rb))
        dd = de2000(to_lab(simulate(ra, "deut")), to_lab(simulate(rb, "deut")))
        dp = de2000(to_lab(simulate(ra, "prot")), to_lab(simulate(rb, "prot")))
        flag = []
        if d0 < 20:
            flag.append("close")
        if min(dd, dp) < 10:
            flag.append("merges-CVD")
        print(f"  {a:9}/{b:9} {d0:5.1f} {dd:5.1f} {dp:5.1f}  "
              f"{' '.join(flag)}")
    print()
    return bad


def comment_options():
    """What a comment could be under Dracula: the profile's own bright black
    lightened toward the foreground until a target is met (a TRUECOLOR row),
    and the ANSI slots that already reach 60."""
    pal = PALETTES["dracula"]
    bgc, fgc = parse_hex(pal["bg"]), parse_hex(pal["fg"])
    base = parse_hex(pal["ansi"].split()[8])
    print("== comment options under dracula (TRUECOLOR applies the |Lc| 45 row)")
    print("  ANSI slots with |Lc| >= 60:", ", ".join(
        n for n, i in SLOTS.items()
        if abs(apca(parse_hex(pal["ansi"].split()[i]), bgc)) >= 60))
    for label, ok in (
            ("WCAG 4.5", lambda c: wcag(c, bgc) >= 4.5),
            ("|Lc| 45", lambda c: abs(apca(c, bgc)) >= 45),
            ("|Lc| 60", lambda c: abs(apca(c, bgc)) >= 60)):
        for k in range(101):
            t = k / 100
            c = tuple(round(a * (1 - t) + b * t) for a, b in zip(base, fgc))
            if ok(c):
                break
        print(f"  bright_black toward fg, {label:8}: #{c[0]:02x}{c[1]:02x}"
              f"{c[2]:02x}  WCAG {wcag(c, bgc):.2f}  Lc {apca(c, bgc):.1f}")
    print()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--palette", choices=sorted(PALETTES))
    ap.add_argument("--strict", action="store_true")
    ap.add_argument("--theme", help="path of velo/syntax.velo")
    args = ap.parse_args()
    here = os.path.dirname(os.path.abspath(__file__))
    path = args.theme or os.path.join(here, "..", "src", "velo", "lang",
                                      "stdlib", "velo", "syntax.velo")
    theme = read_theme(path)
    if len(theme) != len(CAPTURES):
        sys.exit(f"theme has {len(theme)} rows, expected {len(CAPTURES)}")
    tc = read_truecolor_comment(path)
    failed = False
    for name in ([args.palette] if args.palette else PALETTES):
        report(name, PALETTES[name], theme)
        bad = report(name, PALETTES[name], theme, tc)
        if bad and name == "dracula":
            failed = True
    if not args.palette or args.palette == "dracula":
        comment_options()
    if args.strict and failed:
        sys.exit(1)


if __name__ == "__main__":
    main()
