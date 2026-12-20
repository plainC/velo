#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Export the Bible matcher checkpoint (a torch pickle) to the index the
velo app reads (gitea #956, docs/bible-app-design.md section 5, B1).

    bible_export_index.py CHECKPOINT OUTDIR           write the index
    bible_export_index.py --check CHECKPOINT OUTDIR   re-read it and compare

Two files land in OUTDIR:

  bible_index.safetensors  F32 and I64 tensors only (negation is F32 0/1,
      the lexical postings are CSC: lex_start, lex_verse, lex_value, idf), and
      `__metadata__` {format, source_sha256, model, ot_books}.
  bible_index.txt          UTF-8 lines: `#velo-bible-index-1`, then
      `B<TAB><book>` per book, `V<TAB><text>` per verse, `T<TAB><term>` per
      lexical term in id order. A tab, newline or carriage return inside any
      of those strings is refused (the format has no escape). Readers split
      on "\n" only: other Unicode line breaks inside a verse are data.

The checkpoint is read with `torch.load(weights_only=True)`, so a pickle that
runs code is refused by torch, and one that lacks the expected keys or is
inconsistent is refused here. Needs torch and safetensors; both writes are
deterministic, so the same checkpoint always yields the same bytes.
"""
import hashlib
import json
import os
import struct
import sys

FORMAT = "velo-bible-index-1"
EMOTIONS = ["joy", "fear", "peace", "grief", "anger", "love", "hope"]
ST_NAME = "bible_index.safetensors"
TXT_NAME = "bible_index.txt"
KEYS = [
    "verses", "records", "verse_embs", "embedding_model_name", "vocab",
    "idf_dict", "i_tensor", "v_tensor", "shape", "negation_tensor",
    "word_lengths", "emotion_embeddings", "drama_tensor",
    "emotion_intensity_tensor",
]
RECORD_KEYS = ["book_idx", "book_name", "testament", "chapter", "verse_num",
               "text"]


class ExportError(Exception):
    """The checkpoint is not one this exporter accepts, or a check failed."""


def need(cond, msg):
    """Raise ExportError(msg) unless cond."""
    if not cond:
        raise ExportError(msg)


def load_checkpoint(path):
    """The checkpoint dict, read without executing anything."""
    import torch
    try:
        ck = torch.load(path, map_location="cpu", weights_only=True)
    except Exception as e:  # torch raises several types for a refused pickle
        raise ExportError(f"cannot load {path} with weights_only=True: {e}")
    need(isinstance(ck, dict), "checkpoint is not a dict")
    missing = [k for k in KEYS if k not in ck]
    need(not missing, "checkpoint lacks keys: " + ", ".join(missing))
    return ck


def text_ok(what, s):
    """A string the lines file can carry."""
    need(isinstance(s, str), f"{what} is not a string")
    need(not any(c in s for c in "\t\n\r"),
         f"{what} holds a tab, newline or carriage return: {s[:40]!r}")
    return s


def sha256_of(path):
    """Hex SHA-256 of the file."""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def build(ck, source_sha):
    """(tensors, metadata, lines) for a checkpoint dict; validates it."""
    import torch

    recs = ck["records"]
    verses = ck["verses"]
    need(isinstance(recs, list) and isinstance(verses, list), "records/verses")
    n = len(recs)
    need(n > 0, "checkpoint has no verses")
    need(len(verses) == n, "verses and records differ in length")
    emb = ck["verse_embs"]
    need(torch.is_tensor(emb) and emb.dtype == torch.float32 and emb.dim() == 2
         and emb.shape[0] == n, "verse_embs is not an [N, D] float32 tensor")
    dim = emb.shape[1]
    need(bool(torch.isfinite(emb).all()), "verse_embs holds a non-finite value")

    books, testaments = [], []
    book_of, chapter_of, number_of = [], [], []
    prev = (-1, 0, 0)
    for i, r in enumerate(recs):
        need(isinstance(r, dict) and all(k in r for k in RECORD_KEYS),
             f"record {i} lacks one of {RECORD_KEYS}")
        b = r["book_idx"]
        if b == len(books):
            books.append(text_ok(f"book {b} name", r["book_name"]))
            testaments.append(r["testament"])
        need(b == len(books) - 1 and books[b] == r["book_name"]
             and testaments[b] == r["testament"],
             f"record {i}: book {b} is not contiguous or changes its name")
        key = (b, r["chapter"], r["verse_num"])
        need(all(isinstance(x, int) and not isinstance(x, bool) for x in key)
         and key[0] >= 0 and key > prev,
             f"record {i}: not in book, chapter, verse order")
        prev = key
        need(text_ok(f"verse {i}", r["text"]) == verses[i],
             f"record {i}: text differs from verses[{i}]")
        book_of.append(b)
        chapter_of.append(r["chapter"])
        number_of.append(r["verse_num"])
    need(set(testaments) <= {"ot", "nt"}, "testament is neither ot nor nt")
    ot = testaments.count("ot")
    need(testaments == ["ot"] * ot + ["nt"] * (len(books) - ot),
         "old testament books do not come first")

    for name in ("negation_tensor", "word_lengths", "drama_tensor",
                 "emotion_intensity_tensor"):
        t = ck[name]
        need(torch.is_tensor(t) and t.shape == (n,), f"{name} is not [N]")
        need(bool(torch.isfinite(t.float()).all()), f"{name} not finite")
    need(ck["negation_tensor"].dtype == torch.bool, "negation_tensor not bool")

    emo = ck["emotion_embeddings"]
    need(isinstance(emo, dict) and all(e in emo for e in EMOTIONS),
         "emotion_embeddings lacks one of " + ", ".join(EMOTIONS))
    for e in EMOTIONS:
        need(torch.is_tensor(emo[e]) and emo[e].shape == (dim,),
             f"emotion_embeddings[{e!r}] is not [{dim}]")
    emotion_embs = torch.stack([emo[e].float() for e in EMOTIONS])

    vocab = ck["vocab"]
    need(isinstance(vocab, dict) and isinstance(ck["idf_dict"], dict),
         "vocab and idf_dict must be dicts")
    vsize = len(vocab)
    need(tuple(ck["shape"]) == (n, vsize), "shape is not (verses, terms)")
    terms = [None] * vsize
    for t, k in vocab.items():
        need(isinstance(k, int) and 0 <= k < vsize and terms[k] is None,
             f"vocab id of {t!r} is out of range or repeated")
        terms[k] = text_ok(f"term {k}", t)
    idf_dict = ck["idf_dict"]
    need(all(t in idf_dict for t in terms), "idf_dict lacks a vocab term")
    idf = torch.tensor([idf_dict[t] for t in terms], dtype=torch.float32)
    need(bool(torch.isfinite(idf).all()), "idf not finite")

    ij, vals = ck["i_tensor"], ck["v_tensor"]
    need(torch.is_tensor(ij) and ij.dtype == torch.int64 and ij.dim() == 2
         and ij.shape[0] == 2, "i_tensor is not a [2, nnz] int64 tensor")
    need(torch.is_tensor(vals) and vals.shape == (ij.shape[1],),
         "v_tensor is not [nnz]")
    rows, cols = ij[0], ij[1]
    if rows.numel():
        need(int(rows.min()) >= 0 and int(rows.max()) < n, "row out of range")
        need(int(cols.min()) >= 0 and int(cols.max()) < vsize,
             "column out of range")
    need(bool(torch.isfinite(vals).all()), "v_tensor not finite")
    order = torch.argsort(cols * n + rows)
    rows, cols, vals = rows[order], cols[order], vals[order]
    key = cols * n + rows
    need(not bool((key[1:] == key[:-1]).any()), "a verse repeats a term")
    start = torch.zeros(vsize + 1, dtype=torch.int64)
    start[1:] = torch.cumsum(torch.bincount(cols, minlength=vsize), 0)

    def i64(xs):
        return torch.tensor(xs, dtype=torch.int64)

    tensors = {
        "verse_embs": emb.contiguous(),
        "emotion_embs": emotion_embs.contiguous(),
        "drama": ck["drama_tensor"].float().contiguous(),
        "emotion_intensity": ck["emotion_intensity_tensor"].float().contiguous(),
        "word_lengths": ck["word_lengths"].float().contiguous(),
        "negation": ck["negation_tensor"].float().contiguous(),
        "book": i64(book_of),
        "chapter": i64(chapter_of),
        "verse_num": i64(number_of),
        "lex_start": start,
        "lex_verse": rows.contiguous(),
        "lex_value": vals.float().contiguous(),
        "idf": idf,
    }
    model = ck["embedding_model_name"]
    need(isinstance(model, str), "embedding_model_name is not a string")
    metadata = {"format": FORMAT, "source_sha256": source_sha, "model": model,
                "ot_books": str(ot)}
    lines = ["#" + FORMAT]
    lines += ["B\t" + b for b in books]
    lines += ["V\t" + v for v in verses]
    lines += ["T\t" + t for t in terms]
    return tensors, metadata, lines


def tensor_bytes(t):
    """The little-endian bytes of a contiguous tensor."""
    need(sys.byteorder == "little", "needs a little-endian host")
    try:
        return t.contiguous().numpy().tobytes()
    except (ImportError, RuntimeError):
        raise ExportError("writing the index needs numpy")


def save_safetensors(path, tensors, metadata):
    """Write `tensors` and `metadata` as the reference writer lays them out
    (I64 before F32, then by name; compact header with `__metadata__` first,
    padded to 8). The library's own writer orders the metadata by a hash
    map, so its bytes differ run to run; this one is reproducible."""
    import torch
    names = {torch.int64: "I64", torch.float32: "F32"}
    order = sorted(tensors, key=lambda n: (tensors[n].dtype != torch.int64, n))
    header, blob = {"__metadata__": metadata}, bytearray()
    for n in order:
        t = tensors[n]
        need(t.dtype in names, f"{n}: only F32 and I64 are written")
        raw = tensor_bytes(t)
        header[n] = {"dtype": names[t.dtype], "shape": list(t.shape),
                     "data_offsets": [len(blob), len(blob) + len(raw)]}
        blob += raw
    hdr = json.dumps(header, separators=(",", ":"), ensure_ascii=False)
    hdr = hdr.encode("utf-8")
    hdr += b" " * ((8 - len(hdr) % 8) % 8)
    with open(path, "wb") as f:
        f.write(struct.pack("<Q", len(hdr)) + hdr + blob)


def write(ck_path, outdir):
    """Write both files for the checkpoint at ck_path into outdir."""
    ck = load_checkpoint(ck_path)
    tensors, metadata, lines = build(ck, sha256_of(ck_path))
    os.makedirs(outdir, exist_ok=True)
    st, txt = os.path.join(outdir, ST_NAME), os.path.join(outdir, TXT_NAME)
    try:
        save_safetensors(st + ".tmp", tensors, metadata)
        with open(txt + ".tmp", "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(lines) + "\n")
    except BaseException:
        for path in (st, txt):
            if os.path.exists(path + ".tmp"):
                os.remove(path + ".tmp")
        raise
    for path in (st, txt):
        os.chmod(path + ".tmp", 0o644)
        os.replace(path + ".tmp", path)
    return st, txt


def check(ck_path, outdir):
    """Re-read both files in outdir and compare them with the checkpoint."""
    import torch
    from safetensors import safe_open
    from safetensors.torch import load_file
    ck = load_checkpoint(ck_path)
    want_t, want_m, want_l = build(ck, sha256_of(ck_path))
    st, txt = os.path.join(outdir, ST_NAME), os.path.join(outdir, TXT_NAME)
    with safe_open(st, framework="pt") as f:
        got_m = f.metadata()
    need(got_m == want_m, f"metadata differs: {got_m} != {want_m}")
    got_t = load_file(st)
    need(sorted(got_t) == sorted(want_t), "tensor names differ")
    for name, w in want_t.items():
        g = got_t[name]
        need(g.dtype == w.dtype and g.shape == w.shape,
             f"{name}: dtype or shape differs")
        need(w.dtype in (torch.float32, torch.int64), f"{name}: dtype")
        need(torch.equal(g, w), f"{name}: values differ")
    with open(txt, "rb") as f:
        raw = f.read()
    need(raw.endswith(b"\n") and b"\r" not in raw, f"{TXT_NAME}: line ends")
    got_l = raw.decode("utf-8").split("\n")[:-1]
    need(got_l == want_l, f"{TXT_NAME}: lines differ")
    return len(want_l)


def main(argv):
    """CLI: see the module docstring. Exit 0 ok, 1 refused, 2 usage."""
    args = argv[1:]
    do_check = args[:1] == ["--check"]
    if do_check:
        args = args[1:]
    if len(args) != 2:
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    try:
        if do_check:
            n = check(*args)
            print(f"bible_export_index: check ok ({n} lines, {ST_NAME})")
        else:
            st, txt = write(*args)
            print(f"bible_export_index: wrote {st} and {txt}")
    except (ExportError, TypeError, ValueError, KeyError, IndexError,
            AttributeError) as e:
        print(f"bible_export_index: refused: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
