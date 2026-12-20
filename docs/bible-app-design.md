<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# AI Bible search over HTTP: design round and gap analysis (gitea #956; #1706)

## Current state (2026-12-04): B1, B2 and B3 BUILT (milestone M1 done), DEC-956-1..10 ruled (a), K1 in progress (G3, G1, G2, G4, G5, G6, G7 built)

B1 is `tools/bible_export_index.py` (`--check` mode), the fixture script
`tools/bible_make_fixture.py` and the checked-in tiny index in
`tests/fixtures/bible/` (3 books, 20 verses, 16-dimensional embeddings);
ctest `bible_export_index` runs them and skips (77) without torch. The
safetensors writer is the exporter's own (the library's orders `__metadata__`
by a hash map, so its bytes vary run to run). The metadata also carries
`ot_books` (the count of Old Testament books: the testament filter's split,
39 for the full Bible).

B2 is `apps-velo/bible/{index,search}.velo` (hand loops over flat Arrays, no
new tensor kernels) and `search_test.velo`, run by ctest `bible_search_tests`
on both backends: 26 goldens that `tools/bible_make_goldens.py` writes from
the prototype's own `search_verses` (query vectors stand in for the encoder),
one per adjustment, filter and prototype quirk. The parity is `velo --test --both` (VM against native) rather than a tests/lang_cases/codegen case, since the app is not a lang case. `search` takes the query VECTOR; the encoder is
B5. Prototype behaviour kept as is: an unknown book name filters nothing,
`min_score` defaults to 0.0 (negative scores drop), the emotion's own words
join the lexical query only when a query term is in the vocabulary. The full
index's top-5 agreement is NOT wired (a nightly row needs a ctest case that
skips without $VELO_BIBLE_DATA, a `# pin:` line and a globless `nightly-*`
row; left for main, to file with section 7).

B3 is `apps-velo/bible/bible.velo` (`velo bible.velo <index-dir> [--port N]
[--host ADDR] [--vectors FILE]`) and `bible_test.velo`, run by ctest
`bible_web_tests` on both backends over real loopback connections (the
server on `listen(0)`, the ready channel). Routes: `GET /` (the form and the
demo queries), `/search?...` (results, each with its score breakdown behind
`<details>`), `/verse/<n>` (the chapter, `rel=prev/next`), `/keys.js`,
`/api/search?...` (JSON); a bad parameter is 400 with its name, an unknown
path or verse 404, a non-GET 405. The vectors file (`--vectors`) is one
`<query><TAB><floats>` line per demo query (`tests/fixtures/bible/vectors.txt`
is the fixture's); a query with no vector there is searched by its words
alone (alpha 0) and the page and the JSON `mode` (`words`) say so, DEC-956-2.
Parameters are decoded by a `match` per field and routes are string tests
(`decode_query`, `Bible.handle`), written so the later `http.decode_query` /
`http.route` swap (DEC-956-9) is local. `serve` copies the handler (the whole
index) into each connection's task, so the full 31k-verse index costs a copy
per request: a handler holding shared state is a platform question, not
solved here.

K1 (the kernels) lands one gap at a time; the names are ruled (DEC-956-11).
G3 is built: `t.erf()`, `t.gelu()` and `t.gelu(approximate="tanh")` join the
elementwise transcendentals, fused like `exp()`. G1 is built: `t.softmax()`
/ `t.softmax(axis=k, causal=c)` in `include/velo/lang/tensorkern_nn.h`, the
header the later kernels join; the causal mask keeps `j <= i + (C - R)` in
row i, so a KV-cache decode row sees every column. G2 is built:
`t.layer_norm(g, b, eps=)` and `t.rms_norm(g, eps=)` over the last axis,
torch's formulas and default eps. G4 is built: `t.take(ids)` with `ids:
List[int]` (the tokenizer's output), rows of a rank-2 table or elements of a
rank-1 one. G5 is built: `max()`, `argmax()`, `top_k(k)` (a `List[int]`,
ties to the lower position, NaN first) and `normalize(eps=)`; `top_k` ships
without `mask=`: the mask is the coming `Tensor[BOOL]` (DEC-TC-2, #1897),
and G25 ships `fill=` and slice assignment but no comparison-to-mask. G6
is built: `[n, d] op [d]` broadcasts along the last axis, numpy's rule for
that pair (DEC-TC-5 (a)); the rule is `tensor_bcast_types`
(typecheck_types.c) and `velo_tensor_bcast_shape` /
`velo_tensor_ref_stretch` (tensorkern.h), all three already the general
rule, so #1900 widens only the rank-pair gate in `check_tensor_binary`. G7 is
built: `m.matmul(v)` / `matmul_accel(v)` with a rank-1 `v` is the rank-1
`[M]`, the kernel reading `v` and the result as one-column matrices. The
kernels' numeric references are `tools/tensor_nn_goldens.py`
(standard-library Python, `--torch` cross-checks against torch) writing
`tests/lang_cases/codegen/99_tensor_nn_goldens.velo`; the hand cases are
`99_tensor_nn.velo`, both run by `test_lang_codegen_tensor_nn`. Next: G25.

Asked by the user 2026-12-02 ("let's start BIBLEDESIGN") for gitea #956
(0.1.7, the INFERENCE half; training is #1101). The prototype is
`~/Projects/bible` (Python, ~3,100 lines; the app is `match.py`). This doc
is the dream listing (section 1), a probed gap table (section 2), a spike
(section 3), the plan joint with #1706 (section 4), the slices (section 5)
and the user's decisions (section 6). B1 is built; every name in the
listings is a working name until main assigns its naming row.

**The proposal in one paragraph.** An app in `apps-velo/bible/`: an index
module (verse vectors, scoring signals, lexical postings) loaded from a
safetensors file plus a UTF-8 text file that a checked-in Python script
exports from the prototype's `bible_matcher.pt` (velo cannot read a torch
pickle, and should not); a search that mixes the semantic score, the
IDF lexical score, the emotion, drama, negation and length adjustments and
the testament/book filters, then takes the top k; an HTTP server with an
HTML search page (the `html` builder), a chapter view with up/down verse
navigation (arrow keys through a six-line static script), and a JSON API.
The query encoder is the stdlib's: a `tokenizer` module reading Hugging
Face `tokenizer.json` (WordPiece here, BPE for #1706) and a `transformer`
module whose Linear, LayerNorm, attention and encoder layer serve BERT here
and GPT-2 in #1706.

**The spike's verdict (section 3): the whole app is buildable on today's
master, natively, and the numbers already agree.** `safetensors.load` reads
the 133 MB model (199 F32 tensors) in 60-150 ms natively and 0.45 s on the
VM, both backends byte-identical. The search over the exported index
reproduces the prototype's top 5 exactly (scores to 6 decimals) for every
probed query and filter. The BERT forward pass written with today's tensor
surface plus hand loops matches sentence-transformers within 1.6e-7 (the
target is 1e-5) on BOTH backends: 12-21 ms per query natively with
OpenBLAS, 0.2-0.4 s with the portable matmul, 0.95 s on the VM. What is
missing is the comfort and the VM's speed, not the capability: nine small
tensor methods (G1-G5), rank-2 + rank-1 broadcast, matrix-vector `matmul`,
a BLAS path for a transposed view, run-time reshape views (#1710), Unicode
tables for the tokenizers, and `json.parse`'s memory (a 5 MB document takes
437 MB natively and 20 s on the VM).

**Slices (section 5):** B1 the export script, B2 index + search, B3 web
UI + JSON API (milestone M1: the prototype's search over HTTP, query
vectors precomputed for the demo queries, DEC-956-2), K1-K4 the shared
kernels, views, Unicode and JSON fixes, B4 the WordPiece tokenizer, B5 the
encoder (milestone M2: free-text queries), B6 the polish. K1-K3 and the
tokenizer loader are the slices #1706 shares.

**Next slice reads:** section 6 (ruled), then section 5's slice, then
the section of the gap table its rows name.

## 1. The dream listings

Written first, as the app SHOULD read, ignoring what velo lacks; section 2
scores every line against master. A `...` elides a run of lines of the
same shape (one field read per index field); B2 writes them out, and B2/B5
define the helper methods the listings call (`Index.citation`,
`chapter_start`, `chapter_range`, `book_mask`) and `ModelError`. The data
files are not in the tree (section 5, DEC-956-6).

### 1.1 `apps-velo/bible/index.velo`

```velo
"""The Bible search index: verse vectors, scoring signals and lexical
postings, exported from the prototype by tools/bible_export_index.py."""
import fs
import regex
import safetensors
from safetensors import SafetensorsError

EMOTIONS: List[str] = ["joy", "fear", "peace", "grief", "anger", "love", "hope"]
NEGATIONS: Set[str] = {"not", "no", "never", "none", "neither", "nor",
                       "without", "nothing", "cannot", "nay"}

@derive[json]
struct Verse:
    """One verse and where it stands."""
    book: int
    chapter: int
    number: int
    text: str

struct Index:
    """Everything a query reads. Row i of every per-verse array is verse i."""
    verses: List[Verse]
    books: List[str]
    book_start: List[int]       # book b's verses: [book_start[b], book_start[b + 1])
    embs: Tensor[F32]           # [N, 384], unit rows
    emotion_embs: Tensor[F32]   # [7, 384], one row per EMOTIONS entry
    drama: Array[F32]
    intensity: Array[F32]       # emotion intensity as a percentile in [0, 1]
    negation: Array[F32]        # 1.0 where the verse negates, else 0.0
    log_len: Array[F32]         # log(words / mean words)
    vocab: Dict[str, int]
    idf: Array[F32]
    post_start: Array[I64]      # term t's postings: [post_start[t], post_start[t + 1])
    post_verse: Array[I32]
    post_value: Array[F32]

task load(dir: str) -> Index ! SafetensorsError | IoError:
    """Read bible_index.safetensors and bible_index.txt from `dir`."""
    st = safetensors.load(dir + "/bible_index.safetensors") !
    mut ix = Index(st.matrix_view("verse_embs") !, ...)   # one call per field
    for line in fs.read_lines(dir + "/bible_index.txt") !:
        ...                                                # B, V and T records
    return ix

task lexical_words(text: str) -> List[str]:
    """The prototype's `[a-z0-9]+` over the lowercased text."""
    return regex.find_all("[a-z0-9]+", text.lower())

task lexical_terms(words: List[str]) -> Dict[str, int]:
    """train_match.tokenize_lexical, counted: a word 3 times, a pair of
    neighbours 4 times, each 4-gram of a word once (prefixed `#`)."""
    mut terms: Dict[str, int] = {}
    for w in words:
        terms[w] = terms.get(w, 0) + 3
    for i in range(len(words) - 1):
        pair = words[i] + "_" + words[i + 1]
        terms[pair] = terms.get(pair, 0) + 4
    for w in words:
        for i in range(len(w) - 3):
            gram = "#" + w[i:i + 4]
            terms[gram] = terms.get(gram, 0) + 1
    return terms
```

### 1.2 `apps-velo/bible/search.velo`

```velo
"""Scoring, filters and the top k."""
import index
from index import Index, EMOTIONS, NEGATIONS
from transformer import SentenceEncoder

@derive[json, query]
struct Query:
    """A search, as the form and the JSON API spell it."""
    q: str
    k: int = 10
    alpha: float = 0.6          # semantic vs lexical
    emotion: str = ""           # one of EMOTIONS, or ""
    emotion_weight: float = 0.5
    drama: float = 0.0
    no_boring: bool = False
    min_emotion: float = 0.0
    negation_boost: float = 1.5
    length_penalty: float = 0.0
    testament: str = ""         # "", "ot" or "nt"
    book: str = ""              # a name or prefix, comma separated

@derive[json]
struct Hit:
    """One result and the parts of its score."""
    verse: int
    citation: str
    text: str
    score: float
    semantic: float
    lexical: float

task lexical_scores(ix: Index, words: List[str], negated: bool, q: Query) -> Array[F32]:
    """IDF-weighted term matches, scaled so the best verse scores 1."""
    mut lex = Array[F32](len(ix.verses))
    for term, count in index.lexical_terms(words).items():
        if term not in ix.vocab:
            continue
        t = ix.vocab[term]
        mut w = ix.idf[t] * count
        if negated and any(n in term for n in NEGATIONS):
            w = w * q.negation_boost
        for p in range(ix.post_start[t], ix.post_start[t + 1]):
            lex[ix.post_verse[p]] += w * ix.post_value[p]
    top = lex.max()
    return lex / top if top > 0.0 else lex

task allowed(ix: Index, q: Query) -> Array[U8]:
    """1 for each verse the filters keep."""
    mut keep = Array[U8](len(ix.verses), fill=1)
    if q.testament == "ot":
        keep[ix.book_start[39]:] = 0
    elif q.testament == "nt":
        keep[:ix.book_start[39]] = 0
    if q.book != "":
        keep = keep * ix.book_mask(q.book)
    if q.no_boring:
        keep = keep * (ix.drama >= 0.05)
    if q.min_emotion > 0.0:
        keep = keep * (ix.intensity >= q.min_emotion)
    return keep

task search(ix: Index, enc: SentenceEncoder, q: Query) -> List[Hit]:
    """The prototype's search_verses, step for step."""
    words = index.lexical_words(q.q)
    negated = any(w in NEGATIONS for w in words)
    mut qv = enc.encode(q.q)                         # [384], unit length
    mut bonus = Array[F32](len(ix.verses))
    if q.emotion in EMOTIONS:
        ev = ix.emotion_embs[EMOTIONS.index(q.emotion)]
        qv = (qv + q.emotion_weight * ev).normalize()
        bonus = (q.emotion_weight * 0.2) * ix.embs.matmul(ev)
    sem = ix.embs.matmul(qv)                         # [N]: 31,102 dot products
    lex = lexical_scores(ix, words, negated, q) if q.alpha < 1.0 else Array[F32](len(ix.verses))
    mut total = q.alpha * sem + (1.0 - q.alpha) * lex + bonus
    b = 0.08 * (q.negation_boost - 1.0)
    if b > 0.0:
        total = total * ((1.0 - b + 2.0 * b * ix.negation) if negated else (1.0 - b * ix.negation))
    if q.length_penalty > 0.0:
        total = total / (q.length_penalty * ix.log_len).exp()
    if q.drama > 0.0:
        total = total + (q.drama * 0.3) * ix.drama
    return [Hit(i, ix.citation(i), ix.verses[i].text, total[i], sem[i], lex[i])
            for i in total.top_k(q.k, mask=allowed(ix, q))]
```

### 1.3 `apps-velo/bible/bible.velo`: the server

```velo
"""AI Bible search over HTTP: a search page, a chapter view with up/down
navigation and a JSON API. Run: velo bible.velo <data-dir> --port 8080"""
import argparse
import html
import http
import index
import json
import safetensors
import search
import transformer
from http import Request, Response, response_error, response_html, response_json

KEYS_JS: str = """document.addEventListener("keydown", (e) => {
  const rel = {ArrowDown: "next", ArrowUp: "prev", j: "next", k: "prev"}[e.key];
  const a = rel && document.querySelector(`a[rel=${rel}]`);
  if (a) { e.preventDefault(); location.href = a.href; }
});"""

task controls(q: search.Query) -> html.Element:
    """The search form: the query, the feeling, the sliders, the filters."""
    mut f = html.form().attr("method", "get").attr("action", "/search")
    f.add(html.input().attr("name", "q").attr("value", q.q).flag("autofocus"))
    mut emo = html.select_().attr("name", "emotion")
    for e in [""] + index.EMOTIONS:
        emo.add(html.option().attr("value", e).flag_if("selected", e == q.emotion).text(e or "any feeling"))
    f.add(html.label().text("Feeling ").add(emo))
    f.add(slider("emotion_weight", "Feeling strength", q.emotion_weight))
    f.add(slider("drama", "Drama", q.drama))
    f.add(slider("alpha", "Meaning vs words", q.alpha))
    f.add(slider("min_emotion", "At least this emotional", q.min_emotion))
    mut t = html.select_().attr("name", "testament")
    for v, label in [("", "Whole Bible"), ("ot", "Old Testament"), ("nt", "New Testament")]:
        t.add(html.option().attr("value", v).flag_if("selected", v == q.testament).text(label))
    f.add(t).add(html.input().attr("name", "book").attr("value", q.book).attr("placeholder", "Book"))
    return f.add(html.button().text("Search"))

task results_page(ix: index.Index, q: search.Query, hits: List[search.Hit]) -> str:
    """The form, then each hit linking to its chapter view."""
    mut list = html.ol()
    for h in hits:
        list.add(html.li()
                 .add(html.a().attr("href", f"/verse/{h.verse}").text(h.citation))
                 .add(html.p().text(h.text))
                 .add(html.small().text(f"{h.score * 100.0:.1f}%")))
    return html.document("Bible search", html.main_().add(controls(q)).add(list), lang="en")

task verse_page(ix: index.Index, v: int) -> str:
    """Verse v in its chapter; prev/next move one verse (arrow keys too)."""
    mut ch = html.ol().attr("start", str(ix.chapter_start(v) + 1))
    for i in ix.chapter_range(v):
        ch.add(html.li().cls_if("hit", i == v).attr("id", str(i)).text(ix.verses[i].text))
    mut nav = html.nav()
    if v > 0:
        nav.add(html.a().attr("rel", "prev").attr("href", f"/verse/{v - 1}").text("Previous"))
    if v + 1 < len(ix.verses):
        nav.add(html.a().attr("rel", "next").attr("href", f"/verse/{v + 1}").text("Next"))
    body = html.main_().add(html.h1().text(ix.citation(v))).add(ch).add(nav)
    return html.document(ix.citation(v), body.add(html.script().raw_attr("src", "/keys.js")), lang="en")

struct Bible:
    """The routes."""
    ix: index.Index
    enc: transformer.SentenceEncoder

    def handle(self, req: Request) -> Response:
        """GET only; anything else 404."""
        match http.route(req, ["/", "/search", "/verse/{n:int}", "/api/search",
                               "/api/verse/{n:int}", "/keys.js"]):
            case http.Route("/", _):
                return response_html(200, results_page(self.ix, search.Query(""), []))
            case http.Route("/search", _):
                q = http.decode_query[search.Query](req) ?? return response_error(400)
                return response_html(200, results_page(self.ix, q, search.search(self.ix, self.enc, q)))
            case http.Route("/verse/{n:int}", args) if args.int("n") < len(self.ix.verses):
                return response_html(200, verse_page(self.ix, args.int("n")))
            case http.Route("/api/search", _):
                q = http.decode_query[search.Query](req) ?? return response_error(400)
                return response_json(200, json.encode(search.search(self.ix, self.enc, q)))
            case http.Route("/api/verse/{n:int}", args) if args.int("n") < len(self.ix.verses):
                return response_json(200, json.encode(self.ix.verses[args.int("n")]))
            case http.Route("/keys.js", _):
                return http.response_typed(200, KEYS_JS, "text/javascript; charset=utf-8")
            case _:
                return response_error(404)

task main() -> int ! IoError | safetensors.SafetensorsError | transformer.ModelError:
    """Load the index and the encoder once; serve."""
    args = argparse.parse(["data", "--port=8080", "--model=finetuned_bible_bge"]) !
    ix = index.load(args.str("data")) !
    enc = transformer.load_sentence_encoder(args.str("model")) !
    print(f"{len(ix.verses)} verses; listening on {args.int('port')}", flush=True)
    return http.serve(args.int("port"), Bible(ix, enc)) !
```

### 1.4 The shared core: `transformer.velo` (stdlib, with #1706)

```velo
"""Transformer inference over safetensors weights: the blocks BERT (#956)
and GPT-2 (#1706) share, and the two models built from them."""
import math
import safetensors
import tokenizer
from safetensors import Safetensors

struct Linear:
    """y = x W + b. W is [in, out]: torch's [out, in] stored weight as a
    transposed VIEW, so nothing is copied (#1710) and BLAS sees TransB."""
    w: Tensor[F32]
    b: Array[F32]

    def apply(self, x: Tensor[F32]) -> Tensor[F32]:
        """[L, in] -> [L, out]."""
        return x.matmul(self.w) + self.b                # rank-2 + rank-1 broadcast

struct LayerNorm:
    """Per-row normalisation, then scale and shift."""
    g: Array[F32]
    b: Array[F32]
    eps: float

struct Attention:
    """Multi-head self-attention; `causal` masks the future (GPT-2)."""
    q: Linear
    k: Linear
    v: Linear
    o: Linear
    heads: int

    def apply(self, x: Tensor[F32], causal: bool = False) -> Tensor[F32]:
        """[L, d] -> [L, d]."""
        d = len(x[0]) // self.heads
        qs, ks, vs = self.q.apply(x), self.k.apply(x), self.v.apply(x)
        mut ctx = Tensor[F32](len(x), len(x[0]))
        for h in range(self.heads):
            cols = h * d
            s = qs.cols(cols, cols + d).matmul(ks.cols(cols, cols + d).transpose())
            p = (s * (1.0 / math.sqrt(d))).softmax(axis=1, causal=causal)
            ctx.cols(cols, cols + d).assign(p.matmul(vs.cols(cols, cols + d)))
        return self.o.apply(ctx)

struct EncoderLayer:
    """BERT's post-norm block: x = LN(x + attn(x)); x = LN(x + mlp(x))."""
    attn: Attention
    ln1: LayerNorm
    up: Linear
    down: Linear
    ln2: LayerNorm

    def apply(self, x: Tensor[F32]) -> Tensor[F32]:
        """One block."""
        a = (x + self.attn.apply(x)).layer_norm(self.ln1.g, self.ln1.b, eps=self.ln1.eps)
        return (a + self.down.apply(self.up.apply(a).gelu())).layer_norm(self.ln2.g, self.ln2.b, eps=self.ln2.eps)

struct Bert:
    """A BERT encoder (bge-small: 12 layers, 12 heads, d = 384)."""
    word: Tensor[F32]
    position: Tensor[F32]
    kind: Tensor[F32]
    ln: LayerNorm
    layers: List[EncoderLayer]

    def forward(self, ids: List[int]) -> Tensor[F32]:
        """Token ids -> hidden states [L, d]."""
        mut x = self.word.take(ids) + self.position[0:len(ids)] + self.kind[0]
        x = x.layer_norm(self.ln.g, self.ln.b, eps=self.ln.eps)
        for layer in self.layers:
            x = layer.apply(x)
        return x

struct SentenceEncoder:
    """A sentence-transformers directory: tokenizer, model, pooling, normalise."""
    tok: tokenizer.Tokenizer
    model: Bert
    pooling: str            # "cls" or "mean" (1_Pooling/config.json)
    normalize: bool         # a 2_Normalize module is present

    def encode(self, text: str) -> Array[F32]:
        """One sentence vector."""
        h = self.model.forward(self.tok.encode(text, special=True))
        v = h[0] if self.pooling == "cls" else h.mean(axis=0)
        return v.normalize() if self.normalize else v

task load_bert(st: Safetensors, config: str) -> Bert ! ModelError
task load_sentence_encoder(dir: str) -> SentenceEncoder ! ModelError | IoError
```

## 2. Gap analysis

Probes ran on master `847c2d16d` in `/var/tmp/velo-scratch/bible-spike`,
each caged (cgroup memory cap + clock), on BOTH backends (`velo` and
`--emit-exe`; outputs diffed, all identical), `--emit-c --why-not-native`
clean for every probe that compiles. The spike programs are saved under
`$VELO_SCRATCH/notes/bibledesign/`.

### 2.1 What already works

| Dream shape | Probe | Result |
|---|---|---|
| `safetensors.load` of the real 133 MB model, 199 F32 tensors | `st_bge` | both backends, identical; section 3 |
| `safetensors.load` of the exported 76 MB index (F32 + I64) | `search` | 19-75 ms native |
| `st.matrix(name)` (a copy), `t[i]` row views, `t[lo:hi]` | `search`, `encoder` | works; the copy's cost is gap G8 |
| `matmul` / `matmul_accel` of [31102, 384] x [384, 1] | `search` | 9-10 ms native, 77 ms VM |
| the prototype's search (sem + lex + negation + filter + top 5) | `search` | top 5 equal to the prototype's, scores to 6 decimals, 5 query/filter combinations |
| the BERT forward pass with hand loops for the missing kernels | `encoder*` | within 1.6e-7 of sentence-transformers, both backends |
| struct with `Tensor` fields in a `List`, methods over them | `probe_core` | works, native |
| `html`: form, `select_`/`option`, `input type=range`, `a rel=`, `accesskey` | `probe_web` | works; `script src` needs `raw_attr` (by design, DEC-HTML-25) |
| `http.parse_query` / `query_of`, `response_html`, `response_json` | `probe_web` | works |
| rank-1 dynamic `Array[F32]` arithmetic (`0.6 * x + 0.4 * y`, `.sum()`) | `probe_web` | works |

### 2.2 The gaps

Size: S (a slice of a day or less), M (a few slices), L (an epic). Area:
tensor, tokenizer, stdlib, language, codegen, web, runtime. "#1706" says
whether GPT-2 inference needs the same thing.

| G | Gap (dream line) | Probe evidence | Size | Area | #1706 |
|---|---|---|---|---|---|
| G1 | `softmax(axis=1[, causal])` kernel | none in the 9 kernels (ref-05); hand loop in `encoder` | S | tensor | yes (causal) |
| G2 | `layer_norm(g, b, eps=)` kernel | none; hand loop | S | tensor | yes (+ RMSNorm for Llama, S) |
| G3 | `gelu()` (exact, erf) and `erf()` elementwise | none; `math.erf` loop | S | tensor | yes (GPT-2's tanh form: `gelu(approximate="tanh")`) |
| G4 | `take(ids)`: rows by index (embedding lookup) | none; flat-index loop | S | tensor | yes |
| G5 | `top_k(k, mask=)`, `argmax()`, `max()`, `normalize()` (L2) | none; `sort.sorted` has no key | S | tensor | yes (greedy = argmax, top-k sampling) |
| G6 | rank-2 + rank-1 broadcast (`x.matmul(w) + b`) | "elementwise arithmetic needs the same rank on both sides" | S | tensor | yes |
| G7 | `matmul` of [N, d] by a rank-1 [d] (matrix-vector) | rank-2 only; spike used a [384, 1] tensor | S | tensor | yes (one-token decode steps) |
| G8 | run-time reshape/views without copying (#1710), `matrix_view` | `matrix()` copies: 12M elements 31-42 ms native, **26-35 s VM** | M | tensor | yes (#1710 is its slice) |
| G9 | `matmul_accel` with a transposed view operand takes BLAS (TransB) | [out, in] weights as a `transpose()` view: 217 ms/query vs 12 ms pre-transposed contiguous | S | tensor/runtime | yes (Llama is [out, in]; GPT-2's Conv1D is [in, out]) |
| G10 | a faster portable `matmul` (blocked, no BLAS: the travel box, Windows) | 196-393 ms/query portable vs 12-21 ms OpenBLAS | M | runtime | yes (dominant cost) |
| G11 | column views `t.cols(lo, hi)` and assignment through a view | spike used `t.transpose()[lo:hi].transpose()` (works) and an element loop to write | S | tensor | yes (heads) |
| G12 | VM per-element loop cost (~2-3 µs per tensor element) | VM encode 951 ms (weights ready) vs native 12 ms; VM `prepare` 113 s | M | VM | yes; kernels G1-G5 remove most loops |
| G13 | a value computed FROM an immutable parameter's data still "holds" it | `gelu(mid)` / `ws.w[base] = st.matrix(...)`: "cannot mutate a member of 'ws': it holds immutable parameter 'st'" (docs/safetensors-design.md's DREAMST G13) | S-M | language | yes |
| G14 | `json.parse` memory and VM speed | 5.2 MB document: native 0.21 s and **437 MB RSS**; VM 19.7 s, 528 MB (a lines file: 0.02 s / 27 MB, VM 0.26 s) | M | stdlib | yes (`tokenizer.json` is 0.7-2 MB) |
| G15 | Unicode: code-point iteration, lower-casing, NFD accent stripping, general categories | `for ch in "naïve"` yields bytes; `"CAFÉ".lower()` is `cafÉ` | M | runtime/stdlib | yes (GPT-2's pre-tokenizer needs `\p{L}`, `\p{N}`) |
| G16 | `regex`: `\p{L}` is silently a literal `p{L}` (should be supported or refused); no `find_all` | `regex.search("\\p{L}", "p{L}")` is True | S (bug) + S | stdlib | yes |
| G17 | WordPiece tokenizer from `tokenizer.json` (BertNormalizer, BertPreTokenizer, greedy longest-match, `[CLS]`/`[SEP]`) | none | M | tokenizer | shares the loader; GPT-2 needs byte-level BPE (M) |
| G18 | `transformer` module: Linear, LayerNorm, Attention, EncoderLayer, Bert, SentenceEncoder | none (the spike is a hand version) | M | stdlib | shares all blocks but EncoderLayer/Bert |
| G19 | `@derive[query]` + `http.decode_query[T]`: a query string into a struct with defaults | `float(s)` is `float ! ValueError`: one `match` per field today | M | web | no |
| G20 | `http.route` with typed path parameters (`/verse/{n:int}`) | `req.path` string compares and a hand `int()` today | S-M | web | no (the later serving example: yes) |
| G21 | `?? <stmt>` / mapping an error at a call | #1711 G8 (a DEC there); `match` today | - | language | yes |
| G22 | a multi-error `main` lowers natively | #1711 G9: `match` in `main` today | S | codegen | yes |
| G23 | `html`: `flag_if`, `cls_if`, `small()` | absent; an `if` per attribute and `element("small")` today | S | web | no |
| G24 | `http.response_typed(status, body, content_type)` | `response` + `response_set_header` (works, two lines) | S | web | no |
| G25 | `Array[U8](n, fill=1)`, slice assignment `keep[a:] = 0`, comparisons to a mask (`drama >= 0.05`) | absent; loops today | S-M | tensor | partly (causal mask) |
| G26 | `any(<generator>)`, `dict.get(k, default)`, `list.index` | not probed one by one: confirm in B2 | S | language | - |
| G27 | safetensors U8/BOOL/I32 dtypes | refused by design (5 dtypes); the export uses F32 0/1 and I64 | S | stdlib | yes (quantized later) |
| G28 | `fs.read_lines(path)` | absent; `fs.read_file(p)` + `split("\n")` today | S | stdlib | no |
| G29 | `argparse.parse([spec strings])` | master's form is `parse(p: Parser, argv)`; B3 uses it | S | stdlib | no |

Sizes add up to: 17 S, 3 S-M, 8 M, one unsized (G21, a DEC of #1711),
no L. The L-sized work is #1101 (training).

### 2.3 What the gaps mean

Nothing in the table blocks the app: the spike computes every number with
today's surface. The gaps are (a) **ergonomics** (G1-G7, G11, G23-G26:
the listing reads like the prototype, the spike reads like C), (b) **VM
speed and memory** (G8, G12, G14: the VM is 50-1000x slower on per-element
loops and copies; kernels and views remove the loops), and (c) **the
tokenizer's Unicode** (G15-G17: correctness on non-ASCII input, which the
prototype's queries include: `naïve café –` tokenizes to `naive cafe –`).

## 3. The spike

Box: super (32 threads, load 24-29 from other lanes; numbers are
medians of three runs, loaded), Debug build of `velo` with OpenBLAS
(`VELO_TENSOR_ACCEL=ON`), generated C compiled with the default flags.

### 3.1 Loading the model with `safetensors.load`

`finetuned_bible_bge/model.safetensors`: 133,462,128 bytes, 199 tensors,
all F32, 33,360,000 elements, `__metadata__` = `{"format": "pt"}`.

| | load | `matrix()` of the [30522, 384] word embeddings | peak RSS |
|---|---|---|---|
| native | 60 ms (149 ms cold) | 33-42 ms | 179 MB |
| VM | 452 ms | **35.1 s** | 205 MB |

No validation surprise: the 12 rules of `docs/safetensors-design.md`
accept the PyTorch-written file; every dtype is F32; both backends print
the same 199 names, shapes and values. No safetensors bug found. The one
cost is `matrix()`'s element-by-element copy on the VM (G8, G12): 3 µs per
element. Peak RSS is the data plus one copied matrix.

### 3.2 The search over the exported index

`tools/bible_export_index.py` (section 5, B1) was prototyped as
`export_index.py`: it reads `bible_matcher.pt` with `weights_only=True`
(no code execution) and writes a 76 MB safetensors file (verse_embs
[31102, 384], emotion_embs [7, 384], drama, emotion_intensity,
word_lengths, negation, book, chapter, verse_num, the lexical matrix as
CSC postings: lex_start [77201], lex_verse and lex_value [2,162,212], idf
[77200]) plus the strings. Export: 5.1 s, 813 MB peak.

| | load index | strings (5.2 MB JSON) | `matmul` 31102x384 | score + top 5 | RSS |
|---|---|---|---|---|---|
| native | 19-75 ms | 205 ms | 9-10 ms | 0-1 ms | 569 MB |
| VM | 75 ms | 19.7 s | 77 ms | 648 ms | 672 MB |
| Python (prototype, torch, 4 threads) | | | | 47-54 ms per search | |

The strings as a JSON sidecar cost 437 MB of the native RSS and 19.7 s on
the VM (G14); the same strings as a lines file load in 20 ms / 27 MB
natively, 0.26 s on the VM. Hence DEC-956-3.

### 3.3 The encoder, by hand, against sentence-transformers

`encoder*.velo` implements bge-small's forward pass (embeddings,
12 x (attention with 12 heads, post-LayerNorm, GELU MLP), CLS pooling,
L2 normalisation) with the hand loops of G1-G4, from the token ids the
reference produced. The reference is `ref.py`, run in the prototype's own
venv (torch 2.11.0, sentence-transformers 6.2.0, transformers 5.20.2,
tokenizers 0.23.3, safetensors 0.8.0; `HF_HUB_OFFLINE=1`).

| query (tokens) | max abs diff | native, OpenBLAS | native, portable | VM | Python |
|---|---|---|---|---|---|
| `love your enemies` (5) | 1.6e-7 | 12 ms | 196 ms | 951 ms | 8 ms |
| `I am afraid of the dark` (8) | 8.9e-8 | | | | 8 ms |
| `God will not forsake me` (9) | 1.5e-7 | | | | 8 ms |
| `naïve café – rock & roll!!` (10) | 1.1e-7 | 21 ms | 393 ms | | 6 ms |

Both backends print the same difference to the last digit. Three findings
decide the plan: the weights must be stored transposed-contiguous or BLAS
must take a transposed view (G9: 217 ms vs 12 ms), the portable `matmul` is
16-20x slower than OpenBLAS (G10), and the VM's encode is loop-bound
(G12): copying and transposing the 21M weight elements took 113 s, and the
encode with ready weights 0.95 s.

## 4. The joint plan with #1706

One inference core serves both: BERT (an encoder, bidirectional, post-norm,
exact GELU, WordPiece) here, GPT-2 small (a decoder, causal, pre-norm,
tanh GELU, byte-level BPE, a KV cache, sampling) there.

| Piece | #956 BERT | #1706 GPT-2 | Where |
|---|---|---|---|
| safetensors load | yes (landed, #1707) | yes | `safetensors` |
| views without copy (#1710), TransB BLAS (G9) | yes | yes | runtime + tensor |
| `softmax`, `layer_norm`, `gelu`, `take`, `top_k`/`argmax`, broadcast, mat-vec (G1-G7) | yes | yes | tensor kernels |
| `tokenizer.json` loader, Unicode tables (G15, G16) | WordPiece | byte-level BPE + its regex | `tokenizer` |
| Linear, LayerNorm, Attention | yes | yes (+ causal, + KV cache) | `transformer` |
| EncoderLayer, Bert, SentenceEncoder | yes | no | `transformer` |
| DecoderLayer, Gpt2, generate | no | yes | `transformer` |
| portable matmul speed (G10) | yes | yes, more (124M params) | runtime |

**Order.** K1 (G1-G7 kernels) and #1710 come first: both models need them
and they are small. Then the `tokenizer` module's loader + Unicode tables
(G15-G16), then WordPiece (#956 B4) and BPE (#1706 S2) as two slices of
the same module, in either order. Then `transformer`'s shared blocks with
BERT as the first model (#956 B5: the smaller model, and its acceptance
test is a single vector), then GPT-2 (#1706 S3) on the same blocks.
G10 (portable speed) runs in parallel, owned by the runtime.

**Numerical acceptance.** (1) Tokenizer: token ids EQUAL to the reference
`tokenizers` library over a fixed corpus (ASCII, accents, punctuation,
CJK, the KJV verses, empty and 512+ token inputs); (2) BERT: the sentence
vector within 1e-5 absolute per component of sentence-transformers' for
the same corpus (the spike reached 1.6e-7); (3) GPT-2: logits within 1e-4
and greedy continuations equal for 32 tokens (#1706's own rule). The
references are produced by `tools/make_transformer_fixtures.py`, run by
hand in a venv with the pinned versions above, writing checked-in fixtures
so CI needs no Python ML stack (the `make_safetensors_fixtures.py`
precedent); the script records its versions in the fixture metadata.

**Test models.** The real models are 133 MB (bge-small) and 500 MB
(GPT-2); neither goes into the tree. The fixture script also writes a
TINY random model of the same architecture (2 layers, 2 heads, d = 16,
a 200-token vocabulary; a few KB as safetensors) with its references;
parity cases run on it. The real model runs in a nightly-only system
row when `$VELO_BIBLE_DATA` points at it (the wine-gate pattern).

## 5. Slice plan

Each slice: both backends, parity cases under `tests/lang_cases/codegen/`,
`--why-not-native` clean, names from main's registry, docs/lang pages,
NEWS. Performance rows report super (OpenBLAS) and elite (no BLAS) on
an idle box (`tools/bench_report.sh`), never ladder logs.

**Milestone M1: the prototype's search over HTTP, the encoder still
Python-side for the query.** Until B5, a query needs a vector: M1 ships
with a `--vectors` file of precomputed query vectors for the demo queries
and the emotion anchors, and the free-text box searches the lexical score
alone when no vector is known (alpha forced to 0, said on the page). This
keeps M1 honest and small; DEC-956-2 decides whether M1 ships alone.

- **B1: the export script.** `tools/bible_export_index.py` (the spike's
  `export_index.py`, hardened): reads `bible_matcher.pt` with
  `weights_only=True`, refuses a checkpoint without the expected keys,
  writes `bible_index.safetensors` (F32/I64 only: negation as F32 0/1,
  postings `lex_verse` as I64 until G27) with `__metadata__`
  `{format: velo-bible-index-1, source_sha256, model, ot_books}` and
  `bible_index.txt` (UTF-8 lines: `#velo-bible-index-1`, then `B\t<book>`
  x 66, `V\t<text>` x 31102, `T\t<term>` x 77200 in id order; the script
  refuses a tab or newline in any string). A `--check` mode re-reads both
  and compares. Pins: a tiny fixture checkpoint (3 books, 20 verses)
  exported and checked in with its outputs.
- **B2: index + search.** `apps-velo/bible/{index,search}.velo` with
  today's surface plus K1 where landed; the fixture index; parity cases
  for every adjustment and filter; an ABSOLUTE pin against the
  prototype's top 5 for the tiny index (written by the fixture script).
  The full index's top-5 agreement (section 3.2) is a nightly-only row.
- **B3: web + JSON API.** `apps-velo/bible/bible.velo`: the routes of 1.3
  (with G19/G20 if landed, else a `match` per field and string routes),
  `/keys.js`, loopback system rows (`listen(0)`, the ready channel), HTML
  escaping of verse text and the query, `apps_velo_codegen_parity` runs
  it. **M1 is B1-B3.**
- **K1: kernels.** G1-G7 and G25 as tensor methods, both backends, fused where
  the elementwise fusion admits them; numerics pinned against Python
  goldens (`softmax` row sums, `layer_norm` with eps 1e-12, `gelu` against
  erf); `top_k` order for ties = lower index first (torch's is
  unspecified: tests avoid ties). Joint with #1706.
- **K2: #1710 views + G9 TransB + G11 column views.** Joint with #1706.
- **K3: Unicode tables (G15) and the regex `\p` fix (G16).** The width
  table precedent (`term_width_ranges.inc`, Unicode-3.0 notice): lower
  case, NFD decomposition for accent stripping, general category.
- **K4: `json.parse` memory (G14).** Measure first; the 84x RSS factor is
  a bug-class finding to file whatever B1 decides.
- **B4: `tokenizer` module, WordPiece.** `tokenizer.load(path)` over HF
  `tokenizer.json`; `Tokenizer` a sum `WordPiece | Bpe` (Bpe from #1706
  S2); ids equal to the reference over the fixture corpus.
- **B5: `transformer` module, BERT, `SentenceEncoder`.** Section 1.4;
  the tiny model's references exact to 1e-5 on both backends in CI; the
  real bge-small nightly; a bench row (encode one 10-token query) on super
  and elite. **M2 is B5: free-text queries, the Python dependency gone at
  run time.**
- **B6: polish.** Cross references (the prototype's `-x`), the verse
  context count, `@template` pages, the results' score breakdown, a
  README walkthrough, a demo video candidate (#1167).

## 6. Decisions (DEC-956-*)

**(a) is recommended throughout** unless the item says otherwise. All ruled (a) by the user on 2026-12-02 (DEC-956-11: the package will be `ml`).

- **DEC-956-1, milestone.** (a) Keep #956 in 0.1.7, with K1, K2, K3 and the
  tokenizer loader landing in 0.1.6 as #1706's slices (they are #1706's
  critical path anyway); (b) pull M1 (B1-B3, all buildable now) into 0.1.6
  as a web dogfood beside #1349; (c) everything in 0.1.7.
- **DEC-956-2, M1 without an encoder.** (a) Ship M1 with precomputed
  query vectors for the demo queries and a lexical-only free-text box,
  clearly labelled; (b) hold the web UI until B5 so the first release is
  the whole app; (c) M1 calls the Python encoder through `subprocess`
  (a dependency velo should not ship).
- **DEC-956-3, the index format.** (a) One safetensors file for the
  numbers + one UTF-8 lines file for the strings (measured: 20 ms native,
  0.26 s VM); (b) one safetensors file holding the strings too, as U8
  blobs + I64 offsets (needs G27's U8 dtype and bytes -> str; one file,
  zero parsing); (c) a JSON sidecar (437 MB RSS, 20 s on the VM until
  G14 is fixed). (a) now, (b) when G27 lands is a fine follow-up.
- **DEC-956-4, the tokenizer's scope.** (a) Read HF `tokenizer.json`
  (it carries the normalizer, pre-tokenizer, model and post-processor for
  BERT and GPT-2 alike); support WordPiece (+ BertNormalizer,
  BertPreTokenizer, TemplateProcessing) and byte-level BPE, refuse other
  components with a named error; (b) also read the legacy `vocab.txt` /
  `vocab.json` + `merges.txt`; (c) a general pipeline engine for every HF
  component. (b) is cheap to add later; (c) is out of proportion.
- **DEC-956-5, where tensor ops live.** (a) New kernels are tensor
  METHODS in the runtime C (the 9 existing kernels' rule: naming.md says
  why not a module), delegating to CBLAS where it is bit-exact or
  explicitly `_accel`; the models (`transformer`) are ordinary stdlib velo;
  (b) write the kernels in stdlib velo over loops (the VM pays 50-1000x,
  section 3.3); (c) bind a C inference library (ggml/llama.cpp): fastest
  path to GPT-2, but it makes velo a wrapper and splits the tensor world.
- **DEC-956-6, data files.** (a) No model or index in the tree: tiny
  random fixtures + references in CI, the real files fetched by a script
  (`tools/bible_fetch.sh`: KJV is public domain, bge-small-en-v1.5 is MIT;
  the fine-tuned model is the user's, kept outside); nightly rows read
  `$VELO_BIBLE_DATA`; (b) vendor the index (76 MB) and model (133 MB)
  with Git LFS; (c) build the index in velo from the KJV text (needs the
  encoder over 31k verses, ~10 min natively; later, with #1101).
- **DEC-956-7, the web UI's interaction model.** (a) Server routes for
  everything (search as `GET /search?...`, the verse view as
  `/verse/<n>` with `rel=prev/next` links) plus ONE static six-line script
  for the arrow keys, served by the app as `/keys.js`, loaded with
  `raw_attr("src")`; works without JS (the links); (b) no script at all:
  `accesskey` on the links (not the arrow keys the issue asks for); (c) a
  client-side app calling the JSON API (needs the js library of
  DEC-HTML-5, not designed).
- **DEC-956-8, module names (placeholders for main's rows).** (a)
  `tokenizer` (module; `Tokenizer = WordPiece | Bpe`, `load`, `encode`,
  `decode`, `TokenizerError`) and `transformer` (module; `Linear`,
  `LayerNorm`, `Attention`, `EncoderLayer`, `Bert`, `SentenceEncoder`,
  `load_bert`, `load_sentence_encoder`, `ModelError` reused from `model`
  or its own); tensor methods `softmax`, `layer_norm`, `gelu`, `erf`,
  `take`, `top_k`, `argmax`, `max`, `normalize` (numpy/torch borrowings,
  R3; `take` is numpy's, torch says `index_select`); (b) a package `nn`
  (`nn.bert`, `nn.gpt2`, `nn.layers`) when GPT-2 lands, per R9's family
  rule; (c) one module `ai`. (a) now; the R9 family question returns when
  a third model arrives.
- **DEC-956-9, query and route decoding (G19, G20).** (a) Build
  `@derive[query]` + `http.decode_query[T]` (defaults from the struct,
  a typed error per bad field) and a small `http.route` with typed path
  parameters, as #956 slices (they serve every web app, #1349 too);
  (b) write the app with today's `match` per field and string routes and
  file the two as separate issues; (c) only (b), no new web surface.
- **DEC-956-10, training stays #1101.** (a) Yes: #956 runs models only;
  the emotion/drama heads and the fine-tuning come from Python through the
  export until #1101 lands; (b) port the small MLP heads (`train_heads.py`)
  into #956 now, since today's autograd covers matmul/relu/sigmoid nets.

## 7. Filed from this round (for main to file)

G16 (the regex `\p{L}` bug), G14 (`json.parse` memory: 84x the document),
G13 (DREAMST G13 again: a computed tensor "holds" the parameter it came
from), G22 (a #1711 G9 follow-up), G28 and G29.
