#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Write the tiny Bible fixture (gitea #956, DEC-956-6: no model and no full
index in the tree, tiny fixtures yes).

    bible_make_fixture.py OUTDIR

OUTDIR gets `tiny_matcher.pt`, a checkpoint with the structure of the
prototype's `bible_matcher.pt` (3 books, 20 verses of the King James text,
16-dimensional unit embeddings drawn from a fixed seed), built the way the
prototype's `build_matcher_index` builds it: BM25 postings over its lexical
tokens (terms in at least two verses), the negation flags, the word counts,
the drama score from two anchor vectors and the genealogy penalty, and the
emotion intensity as a percentile. Then `bible_export_index.py` turns it into
`bible_index.safetensors` and `bible_index.txt` beside it.

The checked-in copies live in tests/fixtures/bible/; regenerate them with
this script and the prototype's venv (torch, safetensors) and commit all
three. Python's random is seeded, so the same interpreter writes the same
numbers.
"""
import math
import os
import random
import re
import sys
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bible_export_index as exp  # noqa: E402

DIM = 16
NEGATION_WORDS = {"not", "no", "never", "none", "neither", "nor", "without",
                  "nothing", "cannot", "nay"}
GENEALOGY_WORDS = {"begat", "cubits", "cubit", "shekels", "gerahs"}

# (book, testament, chapter, first verse, [texts])
PASSAGES = [
    ("Genesis", "ot", 1, 1, [
        "In the beginning God created the heaven and the earth.",
        "And the earth was without form, and void; and darkness was upon the"
        " face of the deep. And the Spirit of God moved upon the face of the"
        " waters.",
        "And God said, Let there be light: and there was light.",
        "And God saw the light, that it was good: and God divided the light"
        " from the darkness.",
        "And God called the light Day, and the darkness he called Night. And"
        " the evening and the morning were the first day."]),
    ("Genesis", "ot", 5, 6, [
        "And Seth lived an hundred and five years, and begat Enos:",
        "And Seth lived after he begat Enos eight hundred and seven years,"
        " and begat sons and daughters:"]),
    ("Psalms", "ot", 23, 1, [
        "The LORD is my shepherd; I shall not want.",
        "He maketh me to lie down in green pastures: he leadeth me beside the"
        " still waters.",
        "He restoreth my soul: he leadeth me in the paths of righteousness"
        " for his name's sake.",
        "Yea, though I walk through the valley of the shadow of death, I will"
        " fear no evil: for thou art with me; thy rod and thy staff they"
        " comfort me.",
        "Thou preparest a table before me in the presence of mine enemies:"
        " thou anointest my head with oil; my cup runneth over.",
        "Surely goodness and mercy shall follow me all the days of my life:"
        " and I will dwell in the house of the LORD for ever."]),
    ("Matthew", "nt", 5, 3, [
        "Blessed are the poor in spirit: for theirs is the kingdom of heaven.",
        "Blessed are they that mourn: for they shall be comforted.",
        "Blessed are the meek: for they shall inherit the earth.",
        "Blessed are they which do hunger and thirst after righteousness: for"
        " they shall be filled.",
        "Blessed are the merciful: for they shall obtain mercy."]),
    ("Matthew", "nt", 5, 44, [
        "But I say unto you, Love your enemies, bless them that curse you, do"
        " good to them that hate you, and pray for them which despitefully use"
        " you, and persecute you;"]),
    ("Matthew", "nt", 6, 34, [
        "Take therefore no thought for the morrow: for the morrow shall take"
        " thought for the things of itself."]),
]

# The prototype's emotion keys, in the order the exporter stacks them.
EMOTIONS = exp.EMOTIONS


def tokenize_lexical(text):
    """train_match.tokenize_lexical."""
    words = re.findall(r"[a-z0-9]+", text.lower())
    tokens = []
    for w in words:
        tokens.extend([w] * 3)
    for i in range(len(words) - 1):
        tokens.extend([f"{words[i]}_{words[i + 1]}"] * 4)
    for w in words:
        if len(w) >= 4:
            for i in range(len(w) - 3):
                tokens.append(f"#{w[i:i + 4]}")
    return tokens


def unit(rng):
    """A random unit vector of DIM F32 values."""
    import torch
    v = torch.tensor([rng.gauss(0.0, 1.0) for _ in range(DIM)])
    return (v / v.norm()).float()


def make_checkpoint():
    """The prototype's checkpoint dict for the fixture verses."""
    import torch
    rng = random.Random(956)
    records, book_names = [], []
    for book, testament, chapter, first, texts in PASSAGES:
        if book not in book_names:
            book_names.append(book)
        for k, text in enumerate(texts):
            i = len(records)
            records.append({
                "idx": i, "book_idx": book_names.index(book),
                "book_name": book, "testament": testament,
                "chapter": chapter, "verse_num": first + k,
                "citation": f"{book} {chapter}:{first + k}", "text": text,
                "word_count": len(text.split())})
    n = len(records)
    verses = [r["text"] for r in records]
    embs = torch.stack([unit(rng) for _ in range(n)])
    emotion = {e: unit(rng) for e in EMOTIONS}
    epic, boring = unit(rng), unit(rng)

    negation = torch.zeros(n, dtype=torch.bool)
    lengths = torch.zeros(n, dtype=torch.float32)
    lex_boring = torch.zeros(n, dtype=torch.float32)
    for i, r in enumerate(records):
        words = set(re.findall(r"[a-z0-9]+", r["text"].lower()))
        negation[i] = bool(words & NEGATION_WORDS)
        lengths[i] = max(r["word_count"], 1)
        hits = len(words & GENEALOGY_WORDS) + (3 if "begat" in words else 0)
        if hits > 0:
            lex_boring[i] = min(0.5, hits * 0.12)
    drama = (embs @ epic - embs @ boring) - lex_boring
    sims = torch.stack([embs @ emotion[e] for e in EMOTIONS], dim=1)
    raw = sims.max(dim=1).values
    ranks = torch.zeros(n, dtype=torch.float32)
    ranks[raw.argsort()] = torch.arange(n, dtype=torch.float32) / (n - 1)

    docs = [tokenize_lexical(v) for v in verses]
    lens = [len(d) for d in docs]
    avgdl = sum(lens) / n
    df = Counter()
    for d in docs:
        for t in sorted(set(d)):
            df[t] += 1
    vocab = {t: i for i, t in enumerate(t for t, c in df.items() if c >= 2)}
    idf = {t: math.log((n - df[t] + 0.5) / (df[t] + 0.5) + 1.0) for t in vocab}
    k1, b = 1.5, 0.75
    index, values = [], []
    for doc_id, d in enumerate(docs):
        norm = k1 * (1 - b + b * (lens[doc_id] / avgdl))
        for t, cnt in Counter(d).items():
            if t in vocab:
                index.append((doc_id, vocab[t]))
                values.append(idf[t] * (cnt * (k1 + 1)) / (cnt + norm))
    return {
        "citations": [r["citation"] for r in records], "verses": verses,
        "records": records, "verse_embs": embs,
        "embedding_model_name": "tiny_fixture",
        "vocab": vocab, "idf_dict": idf,
        "i_tensor": torch.tensor(index, dtype=torch.long).t().contiguous(),
        "v_tensor": torch.tensor(values, dtype=torch.float32),
        "shape": (n, len(vocab)), "negation_tensor": negation,
        "word_lengths": lengths, "emotion_embeddings": emotion,
        "drama_tensor": drama, "emotion_intensity_tensor": ranks,
    }


def write_bad(out):
    """bad_*/ beside the index: the same safetensors with one edit to the
    lines file each, for the loader's refusals (apps-velo/bible/search_test)."""
    import shutil
    with open(os.path.join(out, exp.TXT_NAME), encoding="utf-8") as f:
        lines = f.read().split("\n")[:-1]
    first_term = lines.index(next(x for x in lines if x.startswith("T\t")))
    edits = {
        "bad_header": [lines[0].replace("-1", "-9")] + lines[1:],
        "bad_order": lines[:5] + ["B\tExtra"] + lines[5:],
        "bad_dup_term": lines[:-1] + [lines[first_term]],
        "bad_terms": lines[:-1],
        "bad_notrecord": lines[:4] + ["Vx"] + lines[4:],
    }
    for name, new in edits.items():
        d = os.path.join(out, name)
        os.makedirs(d, exist_ok=True)
        shutil.copyfile(os.path.join(out, exp.ST_NAME),
                        os.path.join(d, exp.ST_NAME))
        with open(os.path.join(d, exp.TXT_NAME), "w", encoding="utf-8",
                  newline="\n") as f:
            f.write("\n".join(new) + "\n")


def main(argv):
    """Write tiny_matcher.pt and its export into argv[1]."""
    import torch
    if len(argv) != 2:
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    out = argv[1]
    os.makedirs(out, exist_ok=True)
    pt = os.path.join(out, "tiny_matcher.pt")
    torch.save(make_checkpoint(), pt)
    exp.write(pt, out)
    write_bad(out)
    print(f"bible_make_fixture: wrote {pt} and its index")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
