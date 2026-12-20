#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Write the safetensors test fixtures (gitea #1707) with the standard
library only: struct for the bytes, json for the header, and a pure-Python
forward pass for the golden outputs. No torch, numpy or safetensors needed;
the files are checked in under tests/fixtures/safetensors/ so the tests need
no Python at all.

Every file is laid out as the reference writer (the `safetensors` library)
lays it out: tensors ordered by dtype (I64, F64, F32, BF16, F16) then name,
the header compact JSON with `__metadata__` first, padded with spaces to a
multiple of 8. `--check` proves that claim when the library is importable:
it re-serializes every well-formed fixture with `safetensors.serialize` and
requires identical bytes.

Usage: make_safetensors_fixtures.py [--out DIR] [--check]
"""
import argparse
import json
import math
import os
import random
import struct
import sys

FORMATS = {"F32": "<f", "F16": "<e", "F64": "<d", "I64": "<q"}
SIZE = {"F32": 4, "F16": 2, "BF16": 2, "F64": 8, "I64": 8}
WRITER_RANK = {"I64": 5, "F64": 4, "F32": 3, "BF16": 2, "F16": 1}


def f32(x):
    """`x` rounded to the nearest F32, as a Python float."""
    return struct.unpack("<f", struct.pack("<f", x))[0]


def bf16_bytes(x):
    """BF16 of `x`: the top half of its F32 bits, rounded to nearest even."""
    (u,) = struct.unpack("<I", struct.pack("<f", x))
    u = (u + 0x7FFF + ((u >> 16) & 1)) >> 16
    return struct.pack("<H", u & 0xFFFF)


def pack(dtype, vals):
    """`vals` as little-endian `dtype` bytes."""
    if dtype == "BF16":
        return b"".join(bf16_bytes(v) for v in vals)
    return b"".join(struct.pack(FORMATS[dtype], v) for v in vals)


def serialize(tensors, metadata=None):
    """The reference writer's bytes for `tensors` ({name: (dtype, shape,
    values)}) and `metadata`."""
    names = sorted(tensors, key=lambda n: (-WRITER_RANK[tensors[n][0]], n))
    hdr = {}
    if metadata is not None:
        hdr["__metadata__"] = metadata
    data = b""
    for n in names:
        dtype, shape, vals = tensors[n]
        raw = pack(dtype, vals)
        hdr[n] = {"dtype": dtype, "shape": shape,
                  "data_offsets": [len(data), len(data) + len(raw)]}
        data += raw
    return frame(json.dumps(hdr, separators=(",", ":"), ensure_ascii=False).encode(), data)


def frame(header, data):
    """An 8-byte length, `header` padded with spaces to 8, then `data`."""
    header += b" " * ((8 - len(header) % 8) % 8)
    return struct.pack("<Q", len(header)) + header + data


def raw_header(obj):
    """A header from a JSON-able object, for the malformed set."""
    return json.dumps(obj, separators=(",", ":"), ensure_ascii=False).encode()


def mlp():
    """A 2-layer MLP 4 -> 8 -> 3 with torch.nn.Linear's layout (weight is
    [out, in]), F32, and its golden forward pass over a batch of 2."""
    rng = random.Random(1707)

    def rnd(n):
        return [f32(rng.uniform(-1.0, 1.0)) for _ in range(n)]

    n_in, n_hid, n_out = 4, 8, 3
    w1, b1 = rnd(n_hid * n_in), rnd(n_hid)
    w2, b2 = rnd(n_out * n_hid), rnd(n_out)
    weights = {
        "fc1.weight": ("F32", [n_hid, n_in], w1),
        "fc1.bias": ("F32", [n_hid], b1),
        "fc2.weight": ("F32", [n_out, n_hid], w2),
        "fc2.bias": ("F32", [n_out], b2),
    }
    xs = [[0.5, -1.0, 0.25, 2.0], [-0.75, 0.125, 1.5, -0.5]]
    ys = []
    for x in xs:
        h = [max(0.0, b1[j] + sum(w1[j * n_in + i] * x[i]
                                  for i in range(n_in)))
             for j in range(n_hid)]
        ys.append([b2[k] + sum(w2[k * n_hid + j] * h[j]
                               for j in range(n_hid))
                   for k in range(n_out)])
    golden = {
        "x": ("F32", [2, n_in], [v for x in xs for v in x]),
        "y": ("F64", [2, n_out], [v for y in ys for v in y]),
    }
    return weights, golden


def mixed():
    """One tensor of each supported dtype, edge values included, and a
    rank-0 scalar."""
    return {
        "a_f32": ("F32", [2, 2], [1.0, -2.5, 3.25, 0.125]),
        "b_f16": ("F16", [3], [1.0, 0.5, -65504.0]),
        "c_bf16": ("BF16", [2], [1.0, 3.140625]),
        "d_f64": ("F64", [2], [math.pi, -1e300]),
        "e_i64": ("I64", [2, 3], [0, 1, -1, 2**40, -2**62, 7]),
        "s_f32": ("F32", [], [42.5]),
    }


def entry(dtype, shape, lo, hi):
    """One header entry."""
    return {"dtype": dtype, "shape": shape, "data_offsets": [lo, hi]}


def malformed(good):
    """Each file breaks one rule; `load` must refuse each with its own
    message (tests/lang_cases/codegen/143_safetensors.velo). The reference
    reader accepts two of them: `bad_dtype` (C64, a dtype velo has no
    storage format for) and `bad_duplicate` (it keeps the last entry; velo
    refuses an ambiguous file)."""
    z8, z12 = b"\0" * 8, b"\0" * 12
    two = {"x": entry("F32", [2], 0, 8)}
    return {
        "bad_short": good[:5],
        "bad_header_len": struct.pack("<Q", 1 << 40) + good[8:],
        "bad_truncated": good[:-5],
        "bad_json": frame(b'{"a":', b""),
        "bad_dtype": frame(raw_header({"x": entry("C64", [1], 0, 8)}), z8),
        "bad_overlap": frame(raw_header({"x": entry("F32", [2], 0, 8),
                                         "y": entry("F32", [2], 4, 12)}),
                             z12),
        "bad_offsets": frame(raw_header({"x": entry("F32", [2], 8, 0)}), z8),
        "bad_shape": frame(raw_header({"x": entry("F32", [3], 0, 8)}), z8),
        "bad_gap": frame(raw_header({"x": entry("F32", [1], 0, 4),
                                     "y": entry("F32", [1], 8, 12)}), z12),
        "bad_tail": frame(raw_header(two), z12),
        "bad_duplicate": frame(b'{"x":' + raw_header(two["x"]) + b',"x":' +
                               raw_header(two["x"]) + b"}", z8),
        "bad_utf8": frame(b'{"\xff":' + raw_header(two["x"]) + b"}", z8),
        "bad_brace": frame(b"[1]", b""),
        "bad_missing_key": frame(raw_header(
            {"x": {"dtype": "F32", "shape": [2]}}), z8),
        "bad_fraction": frame(raw_header({"x": entry("F32", [2.0], 0, 8)}),
                              z8),
        "bad_huge_shape": frame(raw_header(
            {"x": entry("F32", [1 << 31, 1 << 31, 4], 0, 8)}), z8),
        "bad_deep": frame(b'{"x":' + b"[" * 8 + b"]" * 8 + b"}",
                          b""),
        "bad_dup_key": frame(b'{"x":{"dtype":"F32","dtype":"F64",'
                             b'"shape":[1],"data_offsets":[0,8]}}', z8),
        "bad_entry": frame(raw_header({"x": [1]}), b""),
        "bad_dtype_type": frame(raw_header(
            {"x": dict(entry("F32", [2], 0, 8), dtype=32)}), z8),
        "bad_offsets_len": frame(raw_header(
            {"x": {"dtype": "F32", "shape": [2], "data_offsets": [0, 4, 8]}}),
            z8),
        "bad_metadata_obj": frame(raw_header(
            {"__metadata__": "k", "x": entry("F32", [2], 0, 8)}), z8),
        "bad_metadata_dup": frame(b'{"__metadata__":{"k":"a","k":"b"},"x":' +
                                  raw_header(two["x"]) + b"}", z8),
        "bad_metadata": frame(raw_header(
            {"__metadata__": {"k": 1}, "x": entry("F32", [2], 0, 8)}), z8),
    }


def library_bytes(st, tensors, metadata):
    """`safetensors.serialize`'s bytes for the same tensors."""
    import ctypes
    names = {"F32": "float32", "F16": "float16", "BF16": "bfloat16",
             "F64": "float64", "I64": "int64"}
    keep, specs = [], {}
    for n, (dtype, shape, vals) in tensors.items():
        raw = pack(dtype, vals)
        buf = ctypes.create_string_buffer(raw, len(raw))
        keep.append(buf)
        specs[n] = st.TensorSpec(dtype=names[dtype], shape=shape,
                                 data_ptr=ctypes.addressof(buf),
                                 data_len=len(raw))
    return bytes(st.serialize(specs, metadata=metadata))


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default=os.path.join(
        root, "tests", "fixtures", "safetensors"))
    ap.add_argument("--check", action="store_true",
                    help="require identical bytes from safetensors.serialize")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)

    weights, golden = mlp()
    good = {
        "mlp": (weights, {"format": "pt"}),
        "golden": (golden, None),
        "mixed": (mixed(), {"source": "make_safetensors_fixtures.py"}),
    }
    files = {n: serialize(t, m) for n, (t, m) in good.items()}
    files.update(malformed(files["mixed"]))
    # Well-formed, with a key the format does not define: ignored, as the
    # reference reader ignores it.
    files["extra_key"] = frame(raw_header(
        {"x": dict(entry("F32", [2], 0, 8), extra=1)}), pack("F32", [1, 2]))
    # Well-formed: an extent of 0 is an empty tensor (an empty Array).
    files["empty_extent"] = frame(raw_header(
        {"x": entry("F32", [0], 0, 0)}), b"")
    for name, blob in sorted(files.items()):
        with open(os.path.join(args.out, name + ".safetensors"), "wb") as f:
            f.write(blob)
    print(f"wrote {len(files)} files to {args.out} "
          f"(python {sys.version.split()[0]})", file=sys.stderr)

    if args.check:
        import safetensors
        for name, (tensors, meta) in good.items():
            if library_bytes(safetensors, tensors, meta) != files[name]:
                sys.exit(f"{name}: differs from safetensors.serialize")
        print(f"identical to safetensors {safetensors.__version__}'s "
              f"serialize for {', '.join(sorted(good))}", file=sys.stderr)


if __name__ == "__main__":
    main()
