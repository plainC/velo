#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Write the Bible search goldens (gitea #956, B2): the prototype's own
`search_verses` run over the tiny fixture checkpoint for a table of queries,
one per scoring adjustment and filter.

    bible_make_goldens.py [PROTOTYPE_DIR] > tests/fixtures/bible/goldens.txt

PROTOTYPE_DIR (default ~/Projects/bible) holds `match.py`; run this with its
venv (torch, sentence-transformers; HF_HUB_OFFLINE=1). The sentence encoder
is replaced by the case's own query vector, so no model is read. Each case
becomes one `C` line and its top-k as `H` lines:

    C<TAB>name<TAB>query text<TAB>16 floats<TAB>key=value;key=value...
    H<TAB>verse index<TAB>score<TAB>semantic<TAB>lexical (6 decimals)

A case whose top k (plus one) holds two scores within 1e-5 of each other is
refused: torch.topk leaves ties unspecified, so the fixture avoids them.
"""
import contextlib
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bible_make_fixture as fx  # noqa: E402

TOP = 5
# (name, query text, options): one row per adjustment, filter and quirk.
CASES = [
    ("base", "love your enemies", {}),
    ("semantic_only", "love your enemies", {"alpha": 1.0}),
    ("lexical_heavy", "the earth was without form", {"alpha": 0.2}),
    ("emotion_fear", "I will fear no evil", {"emotion": "fear", "emotion_weight": 0.7}),
    ("emotion_alias", "the Lord is my shepherd", {"emotion": "happy"}),
    ("emotion_novocab", "zzzz qqqq", {"emotion": "joy"}),
    ("negation_default", "Take therefore no thought", {}),
    ("negation_off", "Take therefore no thought", {"negation_boost": 1.0}),
    ("negation_strong", "I shall not want", {"negation_boost": 3.0}),
    ("plain_query_negation_verses", "mercy and goodness", {}),
    ("length_penalty", "God said let there be light", {"length_penalty": 0.5}),
    ("drama", "blessed are the merciful", {"drama": 0.6}),
    ("no_boring", "Seth lived years begat", {"no_boring": True}),
    ("min_emotion", "comfort me", {"min_emotion": 0.5}),
    ("testament_ot", "love your enemies", {"testament": "ot"}),
    ("testament_nt", "God said let there be light", {"testament": "nt"}),
    ("book_one", "the earth", {"book": "psalms"}),
    ("book_two_prefix", "blessed", {"book": "gen, matt"}),
    ("book_unknown", "the earth", {"book": "zzz"}),
    ("min_score", "blessed are the meek", {"min_score": 0.35}),
    ("negative_dropped", "blessed are the meek", {"alpha": 1.0, "k": 20}),
    ("k_three", "God", {"k": 3}),
    ("negation_substring", "Seth begat Enos not", {}),
    ("emotion_word_in_query", "mercy shall follow", {"emotion": "love"}),
    ("negative_lexical", "no", {"negation_boost": -1.0, "alpha": 0.5, "k": 20, "min_score": -5.0}),
    ("combined", "fear not for I am with thee",
     {"emotion": "peace", "drama": 0.3, "testament": "ot", "alpha": 0.5,
      "length_penalty": 0.2}),
]


def fmt(v):
    """A float, spelled so velo and Python read the same number."""
    return repr(float(v))


def main(argv):
    """Print the goldens to stdout."""
    import torch
    proto = os.path.expanduser(argv[1] if len(argv) > 1 else "~/Projects/bible")
    os.chdir(proto)
    sys.path.insert(0, proto)
    import match
    ck = fx.make_checkpoint()
    recs = ck["records"]

    class Stub:
        """The sentence encoder, answering the vector of the current case."""
        vec = None

        def encode(self, text, **kw):
            return Stub.vec

    sparse = torch.sparse_coo_tensor(ck["i_tensor"], ck["v_tensor"],
                                     ck["shape"]).coalesce()
    engine = {
        "citations": ck["citations"], "verses": ck["verses"], "records": recs,
        "verse_embs": ck["verse_embs"], "st_model": Stub(),
        "vocab": ck["vocab"], "idf_dict": ck["idf_dict"],
        "vocab_size": ck["shape"][1], "sparse_matrix": sparse,
        "negation_tensor": ck["negation_tensor"],
        "word_lengths": ck["word_lengths"],
        "avg_word_length": ck["word_lengths"].mean().item(),
        "emotion_embeddings": ck["emotion_embeddings"],
        "drama_tensor": ck["drama_tensor"],
        "emotion_intensity_tensor": ck["emotion_intensity_tensor"],
        "device": "cpu",
    }
    rng = random.Random(2956)
    out = []
    for name, text, opts in CASES:
        vec = fx.unit(rng)
        Stub.vec = vec
        k = opts.get("k", TOP)
        probe = dict(opts)
        probe["top_k"] = k + 1
        probe.pop("k", None)
        with contextlib.redirect_stdout(sys.stderr):
            res = match.search_verses(text, engine, **probe)
        scores = [r["score"] for r in res]
        for a, b in zip(scores, scores[1:]):
            if abs(a - b) < 1e-5:
                raise SystemExit(f"case {name}: tied scores {a} {b}")
        res = res[:k]
        if not res:
            raise SystemExit(f"case {name}: no hits")
        o = ";".join(f"{key}={val}" for key, val in {"k": k, **opts}.items())
        out.append("C\t%s\t%s\t%s\t%s" % (
            name, text, " ".join(fmt(x) for x in vec.tolist()), o))
        for r in res:
            out.append("H\t%d\t%.6f\t%.6f\t%.6f" % (
                r["idx"], r["score"], r["sem_score"], r["lex_score"]))
    sys.stdout.write("\n".join(out) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
