#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Replay a velo-trained classifier in NumPy and compare its probabilities.

    classifier_numpy_check.py <model.safetensors> <texts.txt> <velo-probs.txt>

Reads the model with `struct` + `json` only (no safetensors package, no
torch), tokenizes every line of <texts.txt> the way stdlib/datasets.velo's
`tokenize` does, builds the bag-of-words row through the model's `vocab`
metadata, runs the forward pass of examples/classifier_train.velo's `predict`
in float32, and compares with the probabilities velo printed (one per line,
<velo-probs.txt>).

TOLERANCE: 1e-5 absolute plus 1e-5 relative, on a probability in [0, 1]. Both
sides compute in float32 over the same operands, but the sum order of the
matrix product and the library `exp` differ (velo's tensor kernel against
NumPy's pairwise/BLAS sum and its own `exp`), and a bag-of-words row adds up
to a few hundred terms; the disagreement is a few float32 ulps (about 6e-8
each), so 1e-5 leaves two orders of headroom and still catches a wrong index,
a wrong tokenization or a wrong bias (those move a probability by 1e-3 or
more). Exit 0 = agree, 1 = differ, 2 = unusable input.
"""

import json
import struct
import sys

import numpy as np


def read_safetensors(path):
    """The tensors (float32 arrays) and the string metadata of a file."""
    with open(path, "rb") as f:
        raw = f.read()
    (n,) = struct.unpack("<Q", raw[:8])
    header = json.loads(raw[8:8 + n])
    meta = header.pop("__metadata__", {})
    data = raw[8 + n:]
    tensors = {}
    for name, ent in header.items():
        if ent["dtype"] != "F32":
            raise ValueError(f"{name}: dtype {ent['dtype']}, expected F32")
        lo, hi = ent["data_offsets"]
        arr = np.frombuffer(data[lo:hi], dtype="<f4").reshape(ent["shape"])
        tensors[name] = arr.astype(np.float32)
    return tensors, meta


def tokenize(text):
    """datasets.velo `tokenize`: lowercase, then split on every run of
    non-alphanumeric BYTES. Both steps are ASCII-only there (a non-ASCII
    character splits byte-wise at its own encoding), so this works on bytes
    and touches nothing outside a-z, A-Z and 0-9."""
    out = []
    cur = bytearray()
    for b in text:
        if 65 <= b <= 90:
            b += 32
        if 97 <= b <= 122 or 48 <= b <= 57:
            cur.append(b)
        elif cur:
            out.append(bytes(cur).decode("ascii"))
            cur = bytearray()
    if cur:
        out.append(bytes(cur).decode("ascii"))
    return out


def sigmoid(z):
    """The float32 logistic function."""
    return (np.float32(1.0) / (np.float32(1.0) + np.exp(-z))).astype(np.float32)


def predict(tensors, meta, texts):
    """The classifier's forward pass over `texts`, in float32."""
    terms = json.loads(meta["vocab"])
    hidden = int(meta["hidden"])
    index = {t: i for i, t in enumerate(terms)}
    x = np.zeros((len(texts), len(terms)), dtype=np.float32)
    for r, text in enumerate(texts):
        for w in tokenize(text):
            if w in index:
                x[r, index[w]] += np.float32(1.0)
    if hidden == 0:
        z = x @ tensors["w1"] + tensors["b1"]
    else:
        h = np.maximum(x @ tensors["w1"] + tensors["b1"], np.float32(0.0))
        z = h @ tensors["w2"] + tensors["b2"]
    return sigmoid(z.astype(np.float32))[:, 0]


def main(argv):
    if len(argv) != 4:
        print(__doc__.split("\n")[2], file=sys.stderr)
        return 2
    tensors, meta = read_safetensors(argv[1])
    with open(argv[2], "rb") as f:
        body = f.read()
    texts = body.split(b"\n")
    if texts and texts[-1] == b"":
        texts.pop()
    with open(argv[3], "r", encoding="ascii") as f:
        want = [float(line) for line in f.read().split("\n") if line != ""]
    if len(want) != len(texts):
        print(f"classifier_numpy_check: velo printed {len(want)} "
              f"probabilities for {len(texts)} texts", file=sys.stderr)
        return 2
    got = predict(tensors, meta, texts)
    worst = 0.0
    bad = 0
    for i, (g, w) in enumerate(zip(got, want)):
        err = abs(float(g) - w)
        worst = max(worst, err)
        if err > 1e-5 + 1e-5 * abs(w):
            bad += 1
            print(f"DIFFER text {i}: numpy {float(g)!r} velo {w!r}")
    print(f"classifier_numpy_check: hidden {meta['hidden']}, {len(texts)} "
          f"texts, worst abs difference {worst:.3g}"
          f"{'' if not bad else ', ' + str(bad) + ' DIFFER'}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
