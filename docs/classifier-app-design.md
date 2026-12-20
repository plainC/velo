<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Text classifier over HTTPS — Design Round, DREAM MODE (gitea #109)

## Current state (2026-10-10): COMPLETE -- C1..C19 landed; exit criterion MET

Status: gitea #109 epic. The two listings (sections 1.4 train, 1.5 serve)
compile byte-for-byte as examples/classifier_train.velo and
examples/classifier_serve.velo, gated by ctest
`classifier_examples_match_listings` (the doc's "The exit criterion" says
MET since gitea #187). Sections 0-3 are the original dream-mode scoring and
are HISTORICAL (gap sizes there predate the fixes); trust the per-slice
"AS LANDED" / "CLOSED" notes in section 4 over section 0's "twenty slices".

Landed (short hashes from git log):
- Design + DEC-CLS-1..6 ruled: ded5280a, e8692dce
- C1 Array/Tensor crossing (#111): bfe97d73 (C1a), 94f4e144 (C1b)
- C2 dyn-shaped Tensor (#112) f492bd11; C3 tensor `/` + broadcast (#116)
  dfa58b0d; C4 exp/log/sigmoid/tanh (#117) 971ecb2d
- C5 mean + axis reductions (#118) 24f4357b; C6 run-time row views (#119)
  fc5d33c0
- C7 @grad VJPs as loops (#113) 4f8862f3; C8 per-param grads (#114)
  abfd6c44; C9 @grad op set (#115) 9dd811bb; C10 @elementwise count (#120)
  aa818a20
- C11 str(float) round-trip (#124) dc6d8826; C12 fallible/argv main (#125)
  3fa825ae
- C13 model + .vtm (#121) 3e9bad5b; C14 datasets (#122) 51db5e3b
- C15 TLS C shim (#126) bc065900; C16 parking TLS ops (#127) 26f7217c
  (+78a69e40, af4f819c); C17 tls module + http TLS tasks (#128) 734cac5d
  (+798aa90b, aef8b1bb)
- C18 train example 6ff3ccc3 (INTERIM, re-cut by 9b1f7759 #173,
  1b12299b #174, 1920cff8 #185, 40261f39 #186); C19 serve example
  ac8ce4c0 (INTERIM); both CLOSED against listings by 7998d9cb (#187,
  argparse v2, DEC-CLS-7)
- Serve-path fences: #90 (see http-server-design), #156/#131 7e300e9c,
  #133 99d70ae3, fault containment CF-S3 faf093f7 (#134)

Model format (2026-12-02): `model.save` now writes a standard `.safetensors`
file (tensors `w1`/`b1`[/`w2`/`b2`], metadata `format`=`velo-classifier-2`,
`hidden`, `vocab` as a JSON array); `model.load` reads either that or an old
`.vtm` (sniffed by its `velo-model-1` magic). C13's `.vtm` text grammar,
described in the later sections, is the legacy format.

Independent check: ctest `classifier_numpy_crosscheck` (tools/classifier_numpy_check.sh)
trains the model at hidden 0 and 6 and replays it in NumPy through `struct` +
`json` alone (file format, tokenizer, vocabulary mapping, forward pass); the
probabilities match velo's within 1e-5 (measured 6e-8). It skips without
python3-numpy.

Decisions: DEC-CLS-1..6 ruled as recommended (2026-09-12; OpenSSL behind
the shim); DEC-CLS-7 ruled 2026-09-17 (argparse hybrid). No open DEC items.

Open / residue (section 6 "did NOT settle"): fd exposure policy for
Socket (shim keeps it hidden; sock_fd retired); keep-alive for the endpoint
(since shipped in http.velo #195, not re-checked here); training wall-clock
performance unmeasured (bench tooling c537b400 exists; result unverified);
no real trained-model accuracy recorded in section 1 listings.

**Next slice reads:** "The exit criterion" (end of section 4) and the
relevant "C<n> AS LANDED" note in section 4; section 5 for the DEC being
touched (DEC-CLS-2 model format, -4 TLS scope, -7 argparse). Editing an
example means editing section 1.4/1.5 in lockstep (the match gate). Skip
sections 0, 2, 3.


The method is `docs/velofmt-dream.md`'s: **write the application as it should
read in velo if every feature existed, then score that listing honestly against
today's compiler — by COMPILING PROBES, never by reading.** Everything in §2 has
a probe behind it; every probe was run in a scratch copy
(`tools/scratch_copy.sh -p dream-109`), on both backends, under the memory cage,
and the nine shapes that already work were additionally run through
`tools/parity.sh` (9/9 native==VM).

Written 2026-09-12 against `master` at `29a99cf6` (HTTP epic #55 through S4).

---

## 0. The verdict

**The dream is about twenty slices away, and the distance is NOT in the places
the issue title suggests.** The HTTP half is nearly done (#55 S1-S4 shipped; only
the S5 accept-loop driver and the already-filed #107 crossing remain), the string
/ dict / file / JSON / sort surface a tokenizer and a model file need is complete
and native TODAY (probed, parity-clean), and a whole logistic regression —
sigmoid, log-loss, SGD update, converging — is *already* expressible by hand at
arbitrary width on both backends (probe `p37`, parity ok). What blocks the dream
is three walls, each measured:

1. **The T3 crossing fence.** An `Array`/`Tensor` cannot be a struct field, a
   spawned task's parameter, the OK half of a `!` union, or a container element
   (gitea #49 T3 — *"its 64-aligned storage block has no cross-region copy"*).
   That single refusal deletes `struct Model`, `spawn handle(conn, model)`,
   `load_model(path) -> Model ! IoError`, and `List[Array[F32]]` — i.e. the whole
   *shape* of a trained-model-served-over-HTTP application, independently of any
   arithmetic. The tree already names the root fix: `velo_region_alloc_aligned`
   (docs/tensor-design.md:513).
2. **`@grad`'s fence is sized for a demo, not for a model.** Every extent must be
   a bare literal in **[1, 32]** with **≤ 256 elements total**, only the **FIRST**
   tensor parameter is differentiated, and the op set is **`+ - *`, an index read,
   literals, `relu()`/`sum()`/`matmul()`/`matmul_accel()`** — no `exp`, no `log`,
   no `/`, no transpose, no broadcast. A bag-of-words logistic regression over a
   1000-word vocabulary is outside it by a factor of four in *each* dimension, and
   its loss function is outside it by op set. The ceiling is not a constant to
   raise: the macro **unrolls** every VJP per element, so scaling it means
   emitting the adjoints as *loops*.
3. **There is no TLS, and it cannot be bound the way `sqlite3` is.** Probed: a
   velo `Socket` has no fd accessor (`fileno` — *unknown function*), an
   `Array` is not an `@extern` boundary type, and `Out[T]` takes only scalars and
   opaque handles — so OpenSSL's `SSL_set_fd`/`SSL_read(buf)` cannot be reached
   from velo at all. The honest shape is a velo-side C shim (`velo_tls_*` host
   symbols, the way `sys`/`secrets`/`regex` bind velo's own C) plus **a new
   parking op pair on both backends**, an exact mirror of #55 S1's `sock_read`.

Nothing here is unbounded. Every item is either a mirror of machinery that
exists, or a fence whose root fix the tree already names. The epic is **big but
not speculative** — and its exit criterion is exact: **the §1 listings compile
unchanged.**

---

## 1. The dream listings

Five files. They are written as if every gap in §2 were closed; nothing below is
compilable today. Divergences from real velo are tagged `D1..D14` and scored in
§2.

### 1.1 `src/velo/lang/stdlib/datasets.velo`

Loaders, not data.

```python
# The `datasets` standard-library module: load a corpus into tensors.
#
# Ordinary velo over `str`, `List`, `Dict` and `Tensor` -- nothing here is
# `@extern` or `@native`, the same dogfood posture `json` and `http` take.
# The module loads DATA; it ships NONE (see examples/data/README.md for the
# vendored sample and the licence it travels under).
"""datasets: read a delimited corpus, tokenize it, and turn it into tensors.

@author Velo"""

from sort import sorted
from random import seeded, Random


error struct DataError:
    """A corpus that could not be read or made sense of. `line` is the 1-based
    source line, or 0 when the fault is not positional."""
    msg: str
    line: int


struct Table:
    """A delimited file, read whole: the header's column names (empty when the
    file had no header) and every data row, split and unmodified."""
    columns: List[str]
    rows: List[List[str]]


task read_delimited(path: str, sep: str,
                    has_header: bool) -> Table ! DataError:
    """Read `path`, splitting each line on `sep`. A row whose field count
    disagrees with the header's is a `DataError` naming the line -- a silent
    ragged table is the bug this check exists to prevent."""
    mut cols: List[str] = []
    mut rows: List[List[str]] = []
    mut n: int = 0
    with open(path) ! as f:                          # D1: IoError -> DataError
        for line in lines(f):
            n = n + 1
            if line == "":
                continue
            fields: List[str] = line.split(sep)
            if n == 1 and has_header:
                cols = fields
                continue
            if len(cols) > 0 and len(fields) != len(cols):
                fail DataError("row has the wrong field count", n)
            rows.append(fields)
    return Table(cols, rows)


task column(t: Table, i: int) -> List[str]:
    """Column `i` of every row, in order."""
    mut out: List[str] = []
    for r in t.rows:
        out.append(r[i])
    return out


# --- tokenizing and vectorizing -------------------------------------------

task tokenize(text: str) -> List[str]:
    """Lowercase, then split on every run of non-alphanumeric bytes. The
    tokenizer a bag of words wants: `"WIN CASH now!"` is
    `["win", "cash", "now"]`."""
    mut out: List[str] = []
    mut cur: str = ""
    for c in text.lower():
        if c.is_alnum():                             # D2: char-class methods
            cur = cur + c
        elif cur != "":
            out.append(cur)
            cur = ""
    if cur != "":
        out.append(cur)
    return out


struct Vocab:
    """A fitted bag-of-words vocabulary: a word's index is its column in every
    feature row this vocabulary produces. `terms` is index order, so a model
    saved beside it stays readable."""
    index: Dict[str, int]
    terms: List[str]

    def dim(self) -> int:
        """The feature width -- one column per term."""
        return len(self.terms)

    def transform(self, texts: List[str]) -> Tensor[F32]:   # D3: dynamic rank 2
        """Every text as one row of term counts: an `[len(texts), dim()]`
        tensor. A term outside the vocabulary is dropped, not an error."""
        mut x = Tensor[F32](len(texts), self.dim())         # D3
        mut i: int = 0
        for t in texts:
            for w in tokenize(t):
                if w in self.index:
                    j: int = self.index[w]
                    x[i, j] = x[i, j] + 1.0
            i = i + 1
        return x


task fit_vocab(texts: List[str], min_count: int) -> Vocab:
    """Build a vocabulary from `texts`, keeping every term seen at least
    `min_count` times. The kept terms are SORTED, so the same corpus always
    yields the same column order on either backend -- a model file is
    meaningless otherwise."""
    mut counts: Dict[str, int] = {}
    for t in texts:
        for w in tokenize(t):
            if w in counts:
                counts[w] = counts[w] + 1
            else:
                counts[w] = 1
    mut kept: List[str] = []
    for w in counts:
        if counts[w] >= min_count:
            kept.append(w)
    terms: List[str] = sorted(kept)
    mut index: Dict[str, int] = {}
    mut j: int = 0
    for w in terms:
        index[w] = j
        j = j + 1
    return Vocab(index, terms)


# --- labels ----------------------------------------------------------------

struct Label:
    """One row's label: its `code` and the original text `name`."""
    code: int
    name: str


struct Labels:
    """An encoded label column: one Label per row it came from, in row
    order."""
    labels: List[Label]

    def code_of(self, name: str) -> int ! DataError:
        """The code of label `name`; fails DataError when no row has it."""
        for label in self.labels:
            if label.name == name:
                return label.code
        fail DataError(f"no label named {name}", 0)

    def classes(self) -> List[Label]:
        """The distinct labels, one each, in code (first-seen) order."""
        mut seen: Set[str] = set()
        mut out: List[Label] = []
        for label in self.labels:
            if label.name not in seen:
                seen.add(label.name)
                out.append(label)
        return out


task encode_labels(raw: List[str]) -> Labels:
    """Map each distinct label to a code, in FIRST-SEEN order."""
    mut index: Dict[str, int] = {}
    mut labels: List[Label] = []
    for s in raw:
        if s not in index:
            index[s] = len(index)
        labels.append(Label(index[s], s))
    return Labels(labels)


task label_column(labels: List[Label], positive: int) -> Tensor[F32]:
    """A `[len(labels), 1]` target tensor: 1.0 where the code is `positive`,
    else 0.0 -- the shape a binary loss wants."""
    mut y = Tensor[F32](len(labels), 1)                     # D3
    mut i: int = 0
    for label in labels:
        if label.code == positive:
            y[i, 0] = 1.0
        i = i + 1
    return y


# --- splitting -------------------------------------------------------------

struct Split:
    """A train/test partition of one feature matrix and its targets."""
    x_train: Tensor[F32]
    y_train: Tensor[F32]
    x_test: Tensor[F32]
    y_test: Tensor[F32]


task train_test_split(x: Tensor[F32], y: Tensor[F32],
                      test_frac: float, seed: int) -> Split ! DataError:
    """Shuffle the rows with a SEEDED generator and cut them at `test_frac`.
    Same seed, same split, on either backend -- which is what lets an accuracy
    pin be an exact number rather than a tolerance."""
    n: int = len(x)                                  # len is axis 0
    if len(y) != n:
        fail DataError("x and y disagree on the row count", 0)
    n_test: int = int(float(n) * test_frac)
    if n_test < 1 or n_test >= n:
        fail DataError("test_frac leaves one side empty", 0)
    mut order: List[int] = []
    mut i: int = 0
    while i < n:
        order.append(i)
        i = i + 1
    mut rng: Random = seeded(seed)
    mut k: int = n - 1
    while k > 0:                                     # Fisher-Yates
        j: int = rng.randint(0, k)
        tmp: int = order[k]
        order[k] = order[j]
        order[j] = tmp
        k = k - 1
    d: int = len(x[0])                               # D4: len of a row view
    mut xtr = Tensor[F32](n - n_test, d)
    mut ytr = Tensor[F32](n - n_test, 1)
    mut xte = Tensor[F32](n_test, d)
    mut yte = Tensor[F32](n_test, 1)
    mut r: int = 0
    while r < n:
        src: int = order[r]
        if r < n_test:
            copy_row(xte, r, x, src)
            yte[r, 0] = y[src, 0]
        else:
            copy_row(xtr, r - n_test, x, src)
            ytr[r - n_test, 0] = y[src, 0]
        r = r + 1
    return Split(xtr, ytr, xte, yte)


task copy_row(mut dst: Tensor[F32], di: int,
              src: Tensor[F32], si: int):
    """Copy one row. Both row VIEWS are taken at a RUN-TIME index."""
    dst.row(di).assign(src.row(si))                  # D5: runtime row views
```

### 1.2 `src/velo/lang/stdlib/model.velo`

The trained-model file.

```python
# The `model` standard-library module: save and load a trained model.
#
# The format is velo's own, and it is TEXT (DEC-CLS-2): one header line, then
# the vocabulary one term per line, then the weights one `%.17g` float per
# line. `f"{x:.17g}"` round-trips a double EXACTLY (measured, both backends),
# so a text file costs nothing in fidelity and buys a model a human can read,
# a reviewer can diff and `git` can store without a filter.
"""model: save and load a trained classifier as a readable `.vtm` file.

@author Velo"""

from datasets import Vocab


const magic: str = "velo-model-1"


error struct ModelError:
    """A model file that is absent, truncated, or not a `.vtm` at all."""
    msg: str
    line: int


struct Classifier:
    """A trained linear or one-hidden-layer model: the vocabulary its columns
    were built from, and the parameters. `hidden == 0` means a plain logistic
    regression (`w2`/`b2` are then empty)."""
    vocab: Vocab
    hidden: int
    w1: Tensor[F32]                                  # D6: a Tensor as a FIELD
    b1: Tensor[F32]
    w2: Tensor[F32]
    b2: Tensor[F32]


task save(path: str, m: Classifier) -> int ! ModelError:
    """Write `m` to `path`, returning the byte count."""
    with open(path, "w") ! as f:                     # D1
        write(f, magic + " " + str(m.vocab.dim()) + " " + str(m.hidden) + "\n")
        for t in m.vocab.terms:
            write(f, t + "\n")
        write_tensor(f, m.w1)!
        write_tensor(f, m.b1)!
        if m.hidden > 0:
            write_tensor(f, m.w2)!
            write_tensor(f, m.b2)!
    return 0


task load(path: str) -> Classifier ! ModelError:     # D7: a Tensor-bearing
    """Read back what `save` wrote."""                     # OK half
    ...


task write_tensor(f: File, t: Tensor[F32]) -> int ! ModelError:
    """`rows cols`, then one `%.17g` float per line, row-major."""
    write(f, str(len(t)) + " " + str(len(t[0])) + "\n")
    for v in t.flat():                               # D8: flat iteration
        write(f, f"{v:.17g}\n")
    return 0
```

### 1.3 `src/velo/lang/stdlib/tls.velo`

The HTTPS half. **Server-side only in v1** (DEC-CLS-4).

```python
# The `tls` standard-library module: TLS over an accepted TCP socket.
#
# This is a BINDING of OpenSSL, but NOT a direct one, and the difference is
# the whole design. `sqlite3`/`pq` bind their library's own symbols because
# every argument they pass is a velo boundary type (a scalar, a `str`, an
# opaque handle). OpenSSL is not like that: `SSL_set_fd` wants the fd behind a
# velo `Socket` (which the language does not expose) and `SSL_read` wants a
# WRITABLE buffer (which no velo boundary type is). So `tls` binds a small
# velo-side C shim -- `velo_tls_*` host symbols, exactly how `sys`/`secrets`/
# `regex` reach velo's OWN C -- and that shim owns the fd, the buffer, and the
# OpenSSL handle triple. `--link-libs` still prints `-lssl -lcrypto`.
#
# The two BLOCKING calls (`accept_tls`, `read`) are NOT `@extern` rows: an
# `@extern` call is synchronous, and a TLS handshake or read that must wait
# for the peer would block the whole scheduler thread. They are language ops
# that PARK, the exact mirror of `sock_read` (gitea #55 S1).
"""tls: wrap an accepted TCP connection in a TLS session (server side).

@author Velo"""


error struct TlsError:
    """A TLS failure: a bad certificate, a failed handshake, a peer that broke
    the connection. `detail` is OpenSSL's own message where there is one."""
    msg: str
    detail: str


@extern[header="velo/lang/tls.h", name="velo_tls_ctx_t *"]
struct TlsContext

@extern[header="velo/lang/tls.h", name="velo_tls_conn_t *"]
struct TlsConn


task server_context(cert_path: str, key_path: str) -> TlsContext ! TlsError:
    """A server context holding a certificate chain and its private key. One
    context serves every connection; mint it once, before the accept loop."""
    ...


task accept_tls(ctx: TlsContext, s: Socket) -> TlsConn ! TlsError:   # D9: a
    """Run the TLS handshake over an already-accepted TCP connection.        #
    PARKS on the fd while the handshake waits for the peer."""               # PARKING op
    ...


task read(c: TlsConn, max: int) -> str ! TlsError:                  # D9
    """Up to `max` plaintext bytes, PARKING on the fd exactly as
    `sock_read` does. A partial read is normal; `""` means the peer closed the
    session cleanly."""
    ...


task write(c: TlsConn, data: str) -> int ! TlsError:
    """Encrypt and send `data`; the plaintext byte count written."""
    ...


task close(c: TlsConn):
    """Send `close_notify` and release the session (the fd stays the
    Socket's)."""
    ...
```

`http.velo` gains exactly two tasks, beside the two it already has, so a
handler is written once and served over either transport:

```python
task read_request_tls(c: TlsConn) -> Request ! HttpError: ...
task write_response_tls(c: TlsConn, r: Response) -> int ! TlsError: ...
```

### 1.4 `examples/classifier_train.velo`

```python
# SPDX-License-Identifier: 0BSD
# TEXT CLASSIFIER, THE TRAINING HALF (gitea #109, classifier epic slice C18).
#
# Reads a labelled corpus, fits a bag-of-words vocabulary, trains a logistic
# regression (or a one-hidden-layer MLP with --hidden) by plain gradient
# descent on `@grad`'s synthesized derivative, reports accuracy on a held-out
# split, and writes the model. The SERVING half is a separate program
# (DEC-CLS-1, C19) that reads the file this one writes.
#
# Run it:  velo examples/classifier_train.velo examples/data/sms_sample.tsv \
#              --out spam.safetensors --seed 7
#
# THIS FILE IS docs/classifier-app-design.md SECTION 1.4'S LISTING, BYTE FOR
# BYTE (gitea #187, DEC-CLS-7) -- gated by the ctest case
# `classifier_examples_match_listings` (tools/check_listing_match.sh). Every
# naming/API delta the earlier slices (D-CT1..D-CT11) found and fixed at the
# root -- the argparse hybrid surface included -- is folded into the listing
# itself now rather than tracked here as a difference from it; see the design
# doc's own C18 history for how each one closed.
"""Train a spam classifier from a labelled TSV corpus and save it."""

from argparse import parser, opt_str, opt_int, opt_float, parse, Spec, ArgError
from autograd import grad
from datasets import read_delimited, column, fit_vocab, encode_labels
from datasets import label_column, train_test_split, DataError
from model import Classifier, save, ModelError, init_model


@grad[constants=[x, y]]
task logistic_loss(w: Tensor[F32], b: Tensor[F32], x: Tensor[F32],
                   y: Tensor[F32]) -> float:
    """Mean binary cross-entropy of `sigmoid(x @ w + b)` against `y`, over
    the WHOLE batch -- every extent run-time, read off the arguments
    (gitea #173, D-CT7). Straight-line three-address code, as every
    `@grad` body is: the training LOOP lives outside, in `run`. `b` is
    section 1.4's own `Tensor[F32]` bias, a `[1, 1]` that BROADCASTS down
    every row of `z` (gitea #174, D-CT8 closed) and is differentiated like
    any other Tensor parameter -- its gradient is the column sum. `n` is
    now section 1.4's own `n = float(len(x))` -- CLOSED by gitea #185
    (DEC-TM-17): a non-differentiable scalar CALL over a tracked tensor's
    own SHAPE is an admitted constant-producing `@grad` body statement, so
    `n` is no longer a caller-computed parameter (D-CT10 CLOSES; see the
    file's own header). `m = 0.0 - s` is section 1.4's own text, verbatim
    -- CLOSED by gitea #186 (DEC-TM-18): a bare float literal combined
    with a plain scalar body-local is now an admitted `@grad` binary
    shape, so the `zero: float = 0.0` workaround (D-CT11) is gone."""
    z = x.matmul(w)
    zb = z + b
    p = zb.sigmoid()
    lp = p.log()
    t1 = y * lp
    one = 1.0 - y
    q = 1.0 - p
    lq = q.log()
    t2 = one * lq
    tot = t1 + t2
    s = tot.sum()
    m = 0.0 - s
    n = float(len(x))
    loss = m / n
    return loss


@grad[constants=[x, y]]
task mlp_loss(w1: Tensor[F32], b1: Tensor[F32], w2: Tensor[F32],
              b2: Tensor[F32], x: Tensor[F32], y: Tensor[F32]) -> float:
    """The same loss behind one hidden ReLU layer of `--hidden` units --
    every extent run-time (gitea #173, D-CT7), so the hidden width is
    whatever the caller asked for rather than a fixed compile-time one.
    Both biases are section 1.4's own `Tensor[F32]` rows (gitea #174):
    `b1` is a `[1, hidden]` that stretches down the batch, `b2` a
    `[1, 1]`, and both are trained. `n` is section 1.4's own `n =
    float(len(x))`, computed inside the body -- CLOSED by gitea #185
    (D-CT10; see the file's own header and `logistic_loss`'s doc
    above). `m = 0.0 - s` is section 1.4's own text, verbatim -- CLOSED by
    gitea #186 (DEC-TM-18; D-CT11, see the file's own header)."""
    h0 = x.matmul(w1)
    h1 = h0 + b1
    h = h1.relu()
    o0 = h.matmul(w2)
    o1 = o0 + b2
    p = o1.sigmoid()
    lp = p.log()
    t1 = y * lp
    one = 1.0 - y
    q = 1.0 - p
    lq = q.log()
    t2 = one * lq
    tot = t1 + t2
    s = tot.sum()
    m = 0.0 - s
    n = float(len(x))
    loss = m / n
    return loss


task predict(m: Classifier, x: Tensor[F32]) -> Tensor[F32]:
    """Forward pass only -- shared verbatim with
    `examples/classifier_serve.velo` (`+ m.b1` is the singleton-axis
    broadcast of a `[1, k]` bias across every row of the batch)."""
    if m.hidden == 0:
        return (x.matmul(m.w1) + m.b1).sigmoid()
    h = (x.matmul(m.w1) + m.b1).relu()
    return (h.matmul(m.w2) + m.b2).sigmoid()


task accuracy(m: Classifier, x: Tensor[F32], y: Tensor[F32]) -> float:
    """The fraction of rows whose predicted class matches the target, over
    a whole `Classifier`."""
    n: int = len(x)
    p = predict(m, x)
    mut hits: int = 0
    mut i: int = 0
    while i < n:
        yes: bool = p[i, 0] >= 0.5
        want: bool = y[i, 0] >= 0.5
        if yes == want:
            hits = hits + 1
        i = i + 1
    return float(hits) / float(n)


task run(argv: List[str]) -> int ! DataError | ArgError | IoError:
    """Load, split, train, score, save (the error set widens for `parse`'s
    and `read_delimited`'s own propagated errors)."""
    mut specs: List[Spec] = []
    specs.append(opt_str("out", "model.safetensors",
                         "where to write the model"))
    specs.append(opt_int("seed", 7, "the shuffle/init seed"))
    specs.append(opt_int("epochs", 200, "how many gradient steps"))
    specs.append(opt_float("lr", 0.5, "the learning rate"))
    specs.append(opt_int("hidden", 0,
                         "hidden units (0 = logistic regression)"))
    p = parser("classifier_train", "train a text classifier", specs)
    opts = parse(p, argv) !
    if len(opts.rest()) < 1:
        fail DataError("missing corpus path " +
                       "(usage: classifier_train <corpus.tsv> [options])", 0)
    corpus: str = opts.rest()[0]

    table = read_delimited(corpus, "\t", False) !
    labels = encode_labels(column(table, 0))
    vocab = fit_vocab(column(table, 1), 2)
    # No vocabulary CAP and no zero-padding: the fitted matrix goes into
    # `@grad` at its own run-time shape.
    x = vocab.transform(column(table, 1))
    y = label_column(labels.labels, labels.code_of("spam")!)
    split = train_test_split(x, y, 0.2, opts.get_int("seed")) !

    lr: float = opts.get_float("lr")
    hidden: int = opts.get_int("hidden")
    d: int = vocab.dim()
    mut m: Classifier = init_model(vocab, d, hidden, opts.get_int("seed"))
    epochs: int = opts.get_int("epochs")

    mut loss: float = 0.0
    mut epoch: int = 0

    if hidden == 0:
        mut w: Tensor[F32] = m.w1
        mut b: Tensor[F32] = m.b1
        mut gw: Tensor[F32] = Tensor[F32](d, 1)
        mut gb: Tensor[F32] = Tensor[F32](1, 1)
        while epoch < epochs:
            loss = logistic_loss_grad(w, b, split.x_train, split.y_train,
                                      gw, gb)
            w = w - lr * gw
            b = b - lr * gb
            if epoch % 20 == 0:
                print(f"epoch {epoch}: loss = {loss:.6f}")
            epoch = epoch + 1
        m.w1 = w
        m.b1 = b
    else:
        mut w1: Tensor[F32] = m.w1
        mut b1: Tensor[F32] = m.b1
        mut w2: Tensor[F32] = m.w2
        mut b2: Tensor[F32] = m.b2
        mut g1: Tensor[F32] = Tensor[F32](d, hidden)
        mut gb1: Tensor[F32] = Tensor[F32](1, hidden)
        mut g2: Tensor[F32] = Tensor[F32](hidden, 1)
        mut gb2: Tensor[F32] = Tensor[F32](1, 1)
        while epoch < epochs:
            loss = mlp_loss_grad(w1, b1, w2, b2, split.x_train,
                                 split.y_train, g1, gb1, g2, gb2)
            w1 = w1 - lr * g1
            b1 = b1 - lr * gb1
            w2 = w2 - lr * g2
            b2 = b2 - lr * gb2
            if epoch % 20 == 0:
                print(f"epoch {epoch}: loss = {loss:.6f}")
            epoch = epoch + 1
        m.w1 = w1
        m.b1 = b1
        m.w2 = w2
        m.b2 = b2
    train_acc: float = accuracy(m, split.x_train, split.y_train)
    test_acc: float = accuracy(m, split.x_test, split.y_test)
    print(f"vocabulary: {vocab.dim()} terms")
    print(f"train accuracy = {train_acc:.4f}")
    print(f"test accuracy  = {test_acc:.4f}")

    match save(opts.get_str("out"), m):
        case ModelError(msg, line):
            print(f"could not save the model: {msg}")
            return 1
        case IoError(path, code):
            print(f"could not save the model: {path} ({code})")
            return 1
        case n2:
            # A method call nested inside a single-quoted string inside an
            # f-string's own double-quoted interpolation does not parse
            # ("invalid f-string interpolation", probed directly), so
            # `opts.get_str("out")` is bound to a local first, the same
            # idiom `model.velo`'s own `save` uses one line above it.
            out_path: str = opts.get_str("out")
            print(f"saved {out_path}")
    return 0


task main(argv: List[str]) -> int:
    """Report a corpus, argument, or I/O problem as a message and a
    status, never a traceback."""
    match run(argv):
        case DataError(msg, line):
            print(f"corpus error at line {line}: {msg}")
            return 2
        case ArgError(msg):
            print(f"argument error: {msg}")
            return 2
        case IoError(path, code):
            print(f"io error: {path} ({code})")
            return 3
        case rc:
            return rc
```

### 1.5 `examples/classifier_serve.velo`

`serve`'s accept loop below opens `with Domain(isolate=True) as d:` (gitea
#134 CF-S3, DEC-CF-6): one handler's bug is contained to its OWN connection
rather than taking down every other in-flight request, the posture a
dream server should ship with by default.

```python
# SPDX-License-Identifier: 0BSD
# TEXT CLASSIFIER, THE SERVING HALF (gitea #109, classifier epic slice C19).
#
# Loads the model `classifier_train.velo` wrote and answers
# `POST /classify` over HTTPS: a JSON body `{"text": "..."}` in, a JSON body
# `{"label": "...", "score": 0.93}` out. TLS is terminated HERE (`tls.velo`
# over OpenSSL), not by a proxy -- Nginx in front stays a supported
# deployment, not the only one. `--plain` serves the same route over plain
# HTTP instead (no TLS context at all): the mode for a TLS-terminating proxy
# in front, and the one a build without a TLS backend can run.
#
# Run it:  velo examples/classifier_serve.velo spam.safetensors \
#              --cert server.pem --key server-key.pem --port 8443
# Try it:  curl --cacert ca.pem -d '{"text":"win cash now"}' \
#              https://localhost:8443/classify
# Plain:   velo examples/classifier_serve.velo spam.safetensors --plain \
#              --port 8080
# Stream:  `GET /stream` upgrades to a WebSocket (`wss://`, gitea #206 S2):
#          every text frame in is classified, one JSON text frame out --
#          `new WebSocket("wss://localhost:8443/stream")` in a browser.
#
# THIS FILE IS docs/classifier-app-design.md SECTION 1.5'S LISTING, BYTE FOR
# BYTE (gitea #187, DEC-CLS-7) -- gated by the ctest case
# `classifier_examples_match_listings` (tools/check_listing_match.sh). Every
# naming/API delta the earlier slices (D-CS1..D-CS8) found and fixed at the
# root -- the argparse hybrid surface and the two pre-existing bugs in the
# dream's own `listen`/`server_context` calls included -- is folded into the
# listing itself now rather than tracked here as a difference from it; see
# the design doc's own C19 history for how each one closed.
"""Serve a trained text classifier as POST /classify over HTTPS (or plain
HTTP with --plain), and as a wss:// /stream of predictions."""

from argparse import parser, flag, opt_str, opt_int, parse, Spec, ArgError
from http import Request, Response, HttpError, Text, header_get, is_upgrade
from http import accept_key
from http import read_request, write_response
from http import read_request_tls, write_response_tls
from http import response_json, response_error
from json import parse as json_parse, obj_get, as_str, JsonError
from model import Classifier, load, ModelError
from tls import TlsContext, TlsConn, TlsError, server_context, accept_tls
from tls import close_conn as tls_close, error_string, write_tls
from websocket import ws_recv_tls, ws_send_text_tls, ws_ping_tls
from websocket import ws_close_tls, WsError, TEXT, CLOSE
from base64 import b64decode, Base64Error


task predict(m: Classifier, x: Tensor[F32]) -> Tensor[F32]:
    """Forward pass only -- shared verbatim with the trainer (`+ m.b1` is
    the singleton-axis broadcast of a `[1, k]` bias across every row)."""
    if m.hidden == 0:
        return (x.matmul(m.w1) + m.b1).sigmoid()
    h = (x.matmul(m.w1) + m.b1).relu()
    return (h.matmul(m.w2) + m.b2).sigmoid()


task body_text(r: Response) -> str:
    """`r`'s body text: `classify` always answers a `Text` body."""
    match r.body:
        case Text(t):
            return t
    return ""


task classify(m: Classifier, text: str) -> Response:
    """The whole application logic: one text in, one JSON response out."""
    x = m.vocab.transform([text])
    p = predict(m, x)  # shared with the trainer
    score: float = p[0, 0]
    label: str = "spam" if score >= 0.5 else "ham"
    return response_json(200, f"{{\"label\":\"{label}\",\"score\":{score:.4f}}}")


task route(m: Classifier, req: Request) -> Response:
    """POST /classify, and nothing else."""
    if req.path != "/classify":
        return response_error(404)
    if req.method != "POST":
        return response_error(405)
    match json_parse(req.body):
        case JsonError(msg, pos):
            return response_json(400, "{\"error\":\"body is not JSON\"}")
        case doc:
            return classify(m, as_str(obj_get(doc, "text")))


task key_ok(key: str) -> bool:
    """RFC 6455 §4.1's `Sec-WebSocket-Key`: base64 of exactly 16 bytes."""
    if len(key) != 24:
        return False
    match b64decode(key):
        case Base64Error(msg, pos):
            return False
        case raw:
            return len(raw) == 16


task upgrade(c: TlsConn, version: str, key: str) -> bool:
    """Answer a `GET /stream` upgrade over the TLS session (gitea #206 S2):
    `426` for a WebSocket version other than 13, `400` for a malformed key
    (RFC 6455 §4.2.1 -- the checks `http.serve` makes for a `ws=` server),
    else the raw 101 head. True when the session is now a WebSocket."""
    if version.strip() != "13":
        refused = write_tls(c, "HTTP/1.1 426 Upgrade Required\r\n" +
                            "Sec-WebSocket-Version: 13\r\n" +
                            "Content-Length: 0\r\n\r\n")
        return False
    if not key_ok(key):
        bad = write_tls(c, "HTTP/1.1 400 Bad Request\r\n" +
                        "Content-Length: 0\r\n\r\n")
        return False
    switched = write_tls(c, "HTTP/1.1 101 Switching Protocols\r\n" +
                         "Upgrade: websocket\r\nConnection: Upgrade\r\n" +
                         "Sec-WebSocket-Accept: " + accept_key(key) +
                         "\r\n\r\n")
    return True


task handle(ctx: TlsContext, s: Socket, m: Classifier) -> int:
    """One connection, handshake to response, entirely inside this task.
    Both closes are `defer`s armed as soon as there is something to close,
    so a handler cancelled while parked (mid-read, a Domain deadline) still
    frees the session and the socket (gitea #154, #424). LIFO: the session
    goes first, then the socket."""
    defer:
        close(s)
    match accept_tls(ctx, s):
        case TlsError(msg, detail):
            return 1
        case c:
            defer:
                tls_close(c)
            match read_request_tls(c):
                case HttpError(msg2, status, pos):
                    return 1
                case req if req.path == "/stream" and is_upgrade(req):
                    # A stream of predictions (gitea #206 S2): one JSON
                    # text frame out per text frame in, until a Close.
                    # Inline, not a helper: a parking callee may only READ
                    # the model's fields, and `classify` does more.
                    upgraded: bool = upgrade(
                        c, header_get(req, "sec-websocket-version"),
                        header_get(req, "sec-websocket-key"))
                    if not upgraded:
                        return 1
                    mut pinged: bool = False
                    while True:
                        got = ws_recv_tls(c)
                        match got:
                            case WsError(wmsg, close_code, io_code):
                                # Idle for one read timeout: ping once and
                                # keep listening; idle for two: give up.
                                if io_code == 1504 and close_code == 0 and not pinged:
                                    p = ws_ping_tls(c)
                                    pinged = True
                                else:
                                    return 0
                            case frame:
                                pinged = False
                                if frame.kind == CLOSE:
                                    return 0
                                if frame.kind == TEXT:
                                    out = body_text(classify(m, frame.text))
                                    sent = ws_send_text_tls(c, out)
                                else:
                                    # A binary frame: 1003, unsupported data.
                                    bye = ws_close_tls(c, 1003)
                                    return 0
                    return 0
                case req:
                    match write_response_tls(c, route(m, req)):
                        case TlsError(wmsg, wcode):
                            return 1
                        case written:
                            return 0


task handle_plain(s: Socket, m: Classifier) -> int:
    """`handle` without the TLS session: one plain-HTTP connection, the same
    route. The close is a `defer` for the same reason (gitea #154, #424)."""
    defer:
        close(s)
    match read_request(s):
        case HttpError(msg, status, pos):
            return 1
        case req:
            match write_response(s, route(m, req)):
                case IoError(wpath, wcode):
                    return 1
                case written:
                    return 0


task serve_plain(m: Classifier, port: int) -> int ! IoError:
    """`serve` over plain HTTP: no TLS context, otherwise the same loop."""
    listener = listen(port)!
    print(f"listening on http://0.0.0.0:{port}/classify")
    with Domain(isolate=True) as d:
        while True:
            conn = accept(listener)!
            spawn handle_plain(conn, m) inside d
    close(listener)
    return 0


task serve(m: Classifier, port: int,
           cert: str, key: str) -> int ! TlsError | IoError:
    """Accept forever, one task per connection, all under one Domain so a
    shutdown cancels every live handler."""
    ctx = server_context(cert, key)
    if ctx == None:
        fail TlsError("server_context", error_string())
    listener = listen(port)!
    print(f"listening on https://0.0.0.0:{port}/classify")
    with Domain(isolate=True) as d:
        while True:
            conn = accept(listener)!
            spawn handle(ctx, conn, m) inside d  # the model crosses
    close(listener)
    return 0


task main(argv: List[str]) -> int:
    """Load the model, then serve. `argv` is the entry PARAMETER (gitea #182
    lowers `main(argv: List[str])` for an ASYNC entry too -- this one is
    async only because it sync-calls `serve`, a Domain-opening callee)."""
    mut specs: List[Spec] = []
    specs.append(opt_int("port", 8443, "the TCP port to listen on"))
    specs.append(flag("plain", "serve plain HTTP (no TLS; --cert/--key unused)"))
    specs.append(opt_str("cert", "server.pem",
                         "the server certificate chain (PEM)"))
    specs.append(opt_str("key", "server-key.pem",
                         "the server private key (PEM)"))
    p = parser("classifier_serve", "serve a text classifier over HTTPS", specs)
    match parse(p, argv):
        case ArgError(amsg):
            print(f"argument error: {amsg}")
            return 2
        case opts:
            if len(opts.rest()) < 1:
                print("argument error: missing model path " +
                     "(usage: classifier_serve <model.safetensors> [options])")
                return 2
            match load(opts.rest()[0]):
                case ModelError(mmsg, line):
                    print(f"could not load the model: {mmsg}")
                    return 2
                case IoError(path, code):
                    print(f"could not load the model: {path} ({code})")
                    return 2
                case m if opts.get_flag("plain"):
                    match serve_plain(m, opts.get_int("port")):
                        case IoError(path3, code3):
                            print(f"io error: {path3} ({code3})")
                            return 3
                        case v2:
                            return v2
                case m:
                    # `serve` opens its own `Domain` AND forwards `m` bare
                    # into `spawn handle(ctx, conn, m) inside d` below.
                    match serve(m, opts.get_int("port"),
                               opts.get_str("cert"),
                               opts.get_str("key")):
                        case TlsError(msg2, detail):
                            print(f"tls: {msg2} ({detail})")
                            return 3
                        case IoError(path2, code2):
                            print(f"io error: {path2} ({code2})")
                            return 3
                        case v:
                            return v
```

### 1.6 The tests the dream ships with

- `tests/lang_cases/codegen/` — `assert_codegen` cases per slice (§4 names
  each one). The application-level ones: `classifier_vectorize_counts`,
  `classifier_logistic_step_exact`, `classifier_model_round_trip`,
  `classifier_split_deterministic`.
- `tests/lang_cases/typecheck.velo` — the checker-only edges: a ragged row, a
  `test_frac` that empties a side, a `.vtm` with the wrong magic.
- A system row per program (`tests/system/run_tests.py`):
  `lang_example_classifier_train` asserts the **exact** transcript on the
  vendored sample (a fixed seed, an exact accuracy — DEC-CLS-6), and
  `lang_example_classifier_serve` starts the server with a throwaway self-signed
  certificate, `curl --cacert`s it, and asserts the JSON body (and, since
  gitea #129 S2, the same transcript over `--plain` HTTP, which also runs on
  the Windows target).
- `examples/data/sms_sample.tsv` (≤ 300 lines) + `examples/data/README.md`
  carrying the CC BY 4.0 notice and the citation (DEC-CLS-3).
- Both examples wired into the codegen-parity list and into
  `tools/count_native.sh`'s glob (every `examples/*.velo` must emit native C).

---

## 2. The honest scoring — every row has a probe

Probes live in the scratch copy, one file each; the diagnostic column is quoted
verbatim from the run. `WORKS` means both backends, and the nine shapes marked
`WORKS✓` were additionally run through `tools/parity.sh` (**9/9 native==VM**).

### 2a. What already works — more than the issue suggests

| # | Shape the dream uses | Probe | Class |
|---|---|---|---|
| — | `Dict[str,int]` build + `in` + `for k in v` iteration | `p17` | **WORKS✓** |
| — | `str.lower()`/`.split(sep)`/`.splitlines()`/`.strip()` | `p15` | **WORKS** |
| — | `open`/`lines(f)`/`read`/`write(f,s)`/`with … as f` | `p15`,`p16` | **WORKS** |
| — | `float(s)`/`int(s)` as `T ! ValueError` | `p18` | **WORKS** |
| — | A task RETURNING a dynamic `Array[F32]` (the vectorizer) | `p30` | **WORKS✓** |
| — | An `Array`/`Tensor` as an ordinary (non-spawned) task parameter | `p19`,`p07` | **WORKS✓** |
| — | A `mut Array` OUT-parameter aliasing the caller's storage | `p36` | **WORKS✓** |
| — | `Tensor` RETURNED from a plain task | `p04` | **WORKS✓** |
| — | Const-generic dimensions (`task f[n: int, d: int](t: Tensor[F32,[n,d]])`) | `p07` | **WORKS✓** |
| — | `parallel for` building an `Array` from a `Tensor` | `p23` | **WORKS✓** |
| — | `json.parse` + `obj_get` + `as_str` over a request body | `p24` | **WORKS✓** |
| — | `sort.sorted` over a `List[float]` | `p25` | **WORKS✓** |
| — | `List[List[float]]` (the dataset fallback) | `p22` | **WORKS✓** |
| — | `@elementwise` with `exp` — a fused sigmoid kernel | `p31` | **WORKS✓** |
| — | **A whole logistic regression trained by hand, dynamic width** | `p37` | **WORKS✓** |
| — | `f"{x:.17g}"` round-trips a double EXACTLY | `p43` | **WORKS** |
| — | `@grad` over `matmul`/`relu`/`sum` with 2+ tensor params | `p14` | **WORKS** |
| — | A text model file written and read back | `p36` | **WORKS✓** |

That `p37` row is the most important one in this document: **the arithmetic is
not the problem.** A converging logistic regression over a runtime-width feature
vector already compiles, runs and agrees on both backends today. The dream's
distance is structural, not numerical.

### 2b. The walls

| D | Dream shape | Class | Probe diagnostic (verbatim) | Item |
|---|---|---|---|---|
| D6 | `struct Classifier { w1: Tensor[F32] }` | ~~checker rejects~~ **SHIPPED** | was `p01`/`p20`: *"a Tensor[F32, [2, 3]] cannot be a struct field yet — its 64-aligned storage block has no cross-region copy (gitea #49 T3)"*; gitea #111 gave the region an aligned allocation and the field a deep copy | **G1** |
| D6 | `spawn handle(ctx, conn, m) inside d` with a tensor inside `m` | ~~checker rejects~~ **SHIPPED** | was `p26`: *"an Array[F32, 4] cannot be a spawned task's parameter yet — … no cross-region copy"*; the argument is now snapshotted like any other by-reference argument | **G1** |
| D7 | `load(path) -> Classifier ! ModelError` | ~~checker rejects~~ **SHIPPED** | was `p33`: *"an Array[F32] cannot be the ok half of a fallible '!' yet — … no cross-region copy"*; gitea #111 C1b copies the ok half into the region under the union's `is_err` guard | **G1** |
| — | `List[Array[F32]]` (a list of feature rows) | ~~checker rejects~~ **SHIPPED** | was `p38`: *"an Array[F32] cannot be a list element yet — … no cross-region copy"*; C1b gave each container axis a per-element array dup | **G1** |
| D3 | `Tensor[F32](len(texts), dim)` — a runtime shape above rank 1 | ~~checker rejects~~ **SHIPPED** | was `p02`/`p08`/`p39`: *"'n' is not a constant, so it cannot be a Tensor extent"*, *"the value argument for 'n' … must fold to a compile-time int constant"*, *"reshape needs a statically shaped source"*; gitea #112 made an extent a run-time fact the descriptor carries, rank still static | **G2** |
| D10 | `@grad` over a real vocabulary | ~~checker rejects~~ **SHIPPED** | was `p13`: *"'@grad' requires a Tensor parameter's extent to be between 1 and 32; 'w' has 64"* (and ≤ 256 elements total); gitea #113 emits the reverse sweep as loops, so both caps are gone and `[1000, 64]` differentiates | **G3** |
| D10 | one gradient out-parameter PER tensor parameter | **checker rejects** | `p09`: *"too many positional arguments (expected 5)"* — only the FIRST tensor parameter is differentiated; the rest ride as constants | **G4** |
| D12 | `p.sigmoid()`, `p.log()`, `z.exp()` inside `@grad` | ~~checker rejects~~ **SHIPPED** | was `p10`: *"'@grad' body may not call another task or method (v1: '+ - *', indexing, literals, 'relu()', 'sum()', 'matmul()' and 'matmul…'"*; gitea #115 gives all four transcendentals a VJP | **G5** |
| — | `w.transpose()` inside `@grad` | ~~checker rejects~~ **SHIPPED** | was `p11`: same diagnostic; gitea #115's VJP is `dx += transpose(dy)` | **G5** |
| D13 | `loss = m / n` inside `@grad` | ~~checker rejects~~ **SHIPPED** | was `p12`: *"a '@grad' body's local 'h' must be initialized from a single named operation"* (`/` was not an op it knew); gitea #115 gives tensor/tensor `/` and a tensor<->scalar broadcast (both operand orders, all four operators) a VJP | **G5** |
| D11 | `a / b` on two tensors | ~~checker rejects~~ **SHIPPED** | was `p05`: *"only '+', '-' and '*' are defined for tensors (elementwise)"*; gitea #116 added `/` for float dtypes, with a zero divisor faulting exactly as the scalar operator's does (DEC-T-DIV-1) | **G6** |
| D11 | `z + b` (broadcast), `lr * g` (tensor⊗scalar) | ~~checker rejects~~ **SHIPPED** | was `p06`: *"elementwise arithmetic needs two tensors, got Tensor[F32, [2, 2]] and float"*; a tensor and a number now mix in BOTH operand orders for all four operators, and the chain fuses with the scalar in a register | **G6** |
| D12 | `t.sigmoid()` / `.exp()` / `.log()` / `.tanh()` outside `@grad` | ~~runtime absent~~ **SHIPPED** | was: no such kernel — the set was `sum`/`relu`/`matmul`/`matmul_accel` (README §Tensor); gitea #117 added the four transcendentals as exact mirrors of `relu()` | **G7** |
| — | `t.mean()`, `t.sum(axis=0)` | **runtime absent** | `sum()` is a FULL reduce to one scalar; no axis form exists | **G8** |
| D5 | `x.row(i)` at a RUN-TIME index (mini-batches, `copy_row`) | ~~runtime absent~~ **SHIPPED** | was *"`slice[lo, hi]` rides the compile-time bracket; there is no runtime row view"*; gitea #119 made a SUBSCRIPT shorter than the rank a view (`x[i]`) and `x[lo:hi]` the run-time row range | **G9** |
| — | `@elementwise(n, …)` with a runtime `n` | **checker rejects** | `p32`: *"macro 'elementwise': elementwise: n must be an integer literal"* | **G10** |
| D8 | `write_tensor` / `t.flat()` / any tensor file I/O | **runtime absent** | nothing in the stdlib reads or writes a tensor | **G11** |
| D1/D2 | `datasets.velo` as a whole; `c.is_alnum()` | **runtime absent** | no `datasets` module; no char-class methods (`docs/velofmt-dream.md`'s own D6, still open) | **G12** |
| — | MNIST IDX / `.npy` (binary corpora) | **runtime absent** | no `bytes` type (`http.velo`'s own DEC-HTTP-2 records the same) | **G13** |
| — | `str(x)` in a model file | **WART** | `p42`: `str(1.0/3.0)` is `"0.333333"`, `exact=False` — 6 significant digits, no round-trip; `f"{x:.17g}"` is the spelling that works | **G14** |
| D14 | `task main(argv: List[str])`, `run(...) -> int ! DataError` | ~~WART~~ **SHIPPED** | was `p15`: *"the entry task 'main' may only return int, float, bool, a char, an enum, or None"*; gitea #125 admits `main(args: List[str])` (a spelling delta from `sys.args()`, which already returned the identical list — see the item's own note) and a fallible `-> T ! E` main whose OK half is held to the same rule, with the driver rendering the error half | **G15** |
| — | the accept loop + `read_request` (with OR without `spawn`) | **VM-only (native declines)** | `p21`/`p35`: `decline: serve@9: the callee has no plain symbol (it lowers only as a state-machine run_fn) (codegen_gate.c:1750)` | **gitea #107** (in flight) |
| — | the server driver itself | **runtime absent** | `http.velo` has no accept loop; it is gitea #55's unbuilt **S5** row | **gitea #55 S5** |
| D9 | `tls.server_context` / `accept_tls` / `read` | **runtime absent** | there is no TLS anywhere in the tree | **G16/G17/G18** |
| D9 | binding OpenSSL the way `sqlite3` binds SQLite | **checker rejects** | `p28`: *"unknown function 'fileno'"* (a `Socket`'s fd is unreachable); `p41`: *"parameter 'dst' is not an '@extern' boundary type"* (an `Array` cannot cross); `p40`: *"'Out[T]' takes a scalar … or an opaque '@extern' handle"* (no writable buffer) | **G16** |

---

## 3. The gap items

> **Filed on gitea 2026-09-12** (one issue per item, all linked from #109):

> - C1: **#111** — Lang: an Array/Tensor cannot cross a region boundary (struct field, spawn arg/result, `!` OK half, container element) — **COMPLETE**: C1a `bfe97d73` (struct field, spawn arg/result, `select` capture), C1b `94f4e144` (`!` ok half, List element, Dict value)
> - C2: **#112** — Lang: a dynamically shaped Tensor above rank 1 — **COMPLETE**: `f492bd11` (`_` extents, the bare `Tensor[T]` rank-2 shorthand, one run-time extent per `_` axis at the constructor; naming.md R35, DEC-T-DYN-1/2/3)
> - C7: **#113** — Lang/Meta: `@grad` extent ceiling -- emit the VJPs as loops instead of unrolling — **COMPLETE**: `4f8862f3` (the three per-element VJP sites become one `for` nest each; extents may be any literal the language admits, so `[1000, 64]` works; emitted C is O(1) in the extents; every pinned gradient unchanged, DEC-TM-13. Dynamic extents remain the residue)
> - C8: **#114** — Lang/Meta: `@grad` differentiates only the FIRST tensor parameter — **COMPLETE**: `abfd6c44` (every Tensor parameter differentiated, one `<param>_grad` out-parameter each in parameter order; `@grad_const[[x, y]]` the explicit opt-out, re-spelled `@grad[constants=[x, y]]` by gitea #145; the 3-constant cap gone; DEC-TM-14)
> - C9: **#115** — Lang/Meta: `@grad`'s op set has no exp, log, division, transpose or broadcast
> - C3: **#116** — Lang: tensor `/` and tensor-scalar broadcast are undefined — **COMPLETE**: `dfa58b0d` (float-only `/` with a faulting zero divisor, scalar broadcast in both orders, both fused and unfused; DEC-T-DIV-1/2/3)
> - C4: **#117** — Lang: elementwise transcendental tensor kernels (exp, log, sigmoid, tanh) — **COMPLETE**: `971ecb2d` (four exact mirrors of `relu()`, float-class only, `exp`/`log`/`tanh` sharing libm entry points with the scalar `math` module, `sigmoid`'s numerically stable form, all four joining automatic fusion)
> - C5: **#118** — Lang: `mean()` and axis reductions for tensors —
>   **COMPLETE**: `24f4357b` (`mean()`, `sum(axis=)`/`mean(axis=)` on rank-2,
>   `axis=` a keyword; rank > 2 and the `@grad` adjoint are named residue)
> - C6: **#119** — Lang: run-time row views / mini-batches — **COMPLETE**: `fc5d33c0` (`t[i]` is a rank-reducing view at every rank, `t[lo:hi]` is the run-time row range, both aliasing and both materialized at a crossing; DEC-T-VIEW-1..6)
> - C10: **#120** — Lang/Meta: `@elementwise` requires a LITERAL element count
> - C13: **#121** — Stdlib: no tensor file I/O and no `model` module
> - C14: **#122** — Stdlib: a `datasets` module -- delimited reader, tokenizer, bag-of-words vectorizer, label encoder, seeded split
> - (deferred): **#123** — Lang: a `bytes` type -- binary corpora and binary model formats
> - C11: **#124** — Lang: `str(float)` does not round-trip -- a printed number is a different number
> - C12: **#125** — Lang: the entry task cannot be fallible and cannot take argv — **COMPLETE**: `3fa825ae` (`main(args: List[str])` beside EMB5's `main(args: str)`; a fallible `-> T ! E` main whose OK half is held to `main_return_cannot_escape`'s existing rule; the driver renders a returned error half — `__str__` or the opaque `#<Name>` form — to stderr, distinct from a runtime fault's report)
> - C15: **#126** — Lang/Stdlib: OpenSSL cannot be bound the way sqlite3 is -- three missing @extern boundary capabilities
> - C16: **#127** — Engine/Lang: a PARKING TLS read and handshake
> - C17: **#128** — Stdlib: a `tls` module + http.read_request_tls / write_response_tls


Eighteen. The same content is in the drafts JSON the orchestrator files;
`blocks` names which dream file each one unblocks.

**G1 — Lang: an `Array`/`Tensor` cannot cross a region boundary (struct field,
spawn arg/result, `!` OK half, container element)** *(Lang, feature, big — slice
C1)*. **FULLY SHIPPED** — C1a (gitea #111, `bfe97d73`: struct field, spawn
argument, spawned result, `select` capture) and C1b (`94f4e144`: the OK HALF of a
bare `-> Array[F32] ! E`, a LIST ELEMENT and a DICT VALUE). The root fix was
named in the tree and landed as named: `velo_region_alloc_aligned`, plus one
materialization rule (`velo_tensor_pack`, dtype.h) both backends copy through
and one predicate (`type_crosses_by_aligned_copy`) every gate that used to
refuse now asks — eight readers after C1b, the last two being the fallible
ok-half namer and the container-element crossing rule. `struct Model { w:
Array[F32] }`, `spawn handle(conn, model)`, `load_model(path) -> Model !
IoError`, `load(path) -> Classifier ! ModelError` and `List[Array[F32]]` all
compile and run on both backends. What a container element needed was the thing
C1a predicted — a per-element array dup on each axis
(`velo_cglist_array_dup` and the two dict twins, all calling the ONE crossing
copy) — because the existing dups copy slots RAW, which is faithful for an
`int` and a dangling pointer for a block. See docs/tensor-design.md's *The
crossing slice* and *The container element and the `!` ok half* for both
fence-lift findings and the residue that remains (a set element / dict KEY,
refused on value-equality grounds rather than copying ones; a bare channel
element; a tuple position; a generic type argument; a refinement base).
Blocks: `classifier_serve.velo` and `model.velo` UNBLOCKED.

**G2 — Lang: a dynamically shaped `Tensor` above rank 1** *(Lang, feature, big —
C2)*. **SHIPPED** (gitea #112, `f492bd11`). The README sentence it quoted — *"there
is no dynamically-shaped tensor above rank 1 to widen into; when there is, it
will inherit the same per-axis rule"* — held exactly: the per-axis rule was
inherited with no edit, and the whole slice turned out to be a FRONT-END one,
because the run-time descriptor already carried `ndim` and a `shape[]` (a
rank-1 `Array[T]` has always had a run-time length) and T4 had reserved
`VELO_LT_ARRAY_DYNAMIC` at every axis rather than at axis 0.

The rule: **rank is always static; each EXTENT is a constant or a run-time
value; an agreement is a compile error where both sides are constants and a
positioned fault where either is not.** Surface (naming.md R35): `_` marks a
dynamic axis in a shape list, a bare `Tensor[F32]` IS `Tensor[F32, [_, _]]`
(so the dream's own annotations compile verbatim), and the constructor takes
one run-time extent per `_` axis — `Tensor[F32](len(texts), dim)`, the dream's
own spelling, unchanged.

What the fence lift found was four things, and only four: `reshape` emitting
the `-1` sentinel as a literal extent, `tn()` leaking it into a real
diagnostic, the elementwise result taking the LEFT operand's shape (so
`dyn + fixed` silently lost a compile-time bound), and `@grad`'s refusal naming
the wrong property for a bare `Tensor[F32]`. Construction, indexing and its
bounds fault, every kernel including `matmul_accel`, **automatic fusion**,
`transpose`, the #111 crossing and F16/BF16 all worked at the first build. See
docs/tensor-design.md's *Dynamic shapes above rank 1* for the full finding and
DEC-T-DYN-1/2/3.

Residue, each named: a run-time row view is #119 (C6) and `len(t)` still reads
axis 0 only, which is how the dream itself reads axis 1 (`len(x[0])`); `slice`
keeps its static-source rule; `@grad`/`@elementwise` keep their literal-extent
fences (#113 / #120). Blocks `datasets.velo` and both examples — UNBLOCKED for
the shape half.

**G3 — Lang/Meta: `@grad`'s extent ceiling (1..32 per axis, ≤ 256 elements) —
emit the VJPs as LOOPS, not unrolled** *(Lang, Meta, feature, big — C7)* —
**COMPLETE**: `4f8862f3` (gitea #113). The ceiling existed because every adjoint
was unrolled per element (`_ag_index_lit`, relu's *"masked scatter unrolled
over the operand's flat indices"*) — a bound on the emitted PROGRAM, never on
differentiation. Exactly THREE sites unrolled (relu's masked scatter, sum's
broadcast, the out-parameter copy-out); each is now one `for` nest per tensor
axis (`_ag_wrap_loops`/`_ag_index_loop`), and every other VJP was already a
whole-tensor expression. Measured: a 16x16 loss went from 633,398 B of
generated C in 0.40 s to 136,249 B in 0.10 s, and the 1000x64 weight matrix
this gap named — 250x the elements the old cap admitted, previously a compile
error — emits 138,484 B in the same 0.10 s, so the sibling's size is O(1) in
the extents.

The open question this slice was told to *decide rather than discover* —
whether the loop form can stay bit-exact with the unrolled one — answered
**yes, with nothing given up** (DEC-TM-13): the nests visit elements in
exactly the row-major order the flat unroll did, and more fundamentally every
statement they carry touches one element and reads only that element, so no
iteration's rounding reaches another. The order-dependent accumulations (a
`matmul`'s inner product, a `sum`'s reduction) are whole-tensor kernel calls
in both directions and were never touched. Evidence, not argument: every
`grad_*_exact`/`_fd` and `autograd_*` case passes UNCHANGED.

Residue, named: **dynamic** extents (`Tensor[F32]`, a `_` axis) are still
refused — the loop bounds are compile-time literals. The reflection surface
is not the obstacle (measured: a `_` axis reflects as an ordinary
`ast.Ident("_")`); `_AgShape.dims` being a `List[int]` is, together with the
`matmul` result shape the macro manufactures from it. See
docs/tensor-macro-design.md §9 for the sketch and what it would cost.
Unblocks `classifier_train.velo`'s loss/grad pair for the shape half; G4
(#114, one out-parameter per tensor parameter) and G5 (#115, the op set)
still block it.

**G4 — Lang/Meta: `@grad` differentiates only the FIRST tensor parameter**
*(Lang, Meta, feature — C8)* — **COMPLETE**: `abfd6c44` (gitea #114). An MLP has
four parameter tensors; a bias has one of its own even for logistic
regression — and this was a MISSING GRADIENT, not a refusal: the sibling
compiled, ran, and returned the right loss with every parameter past the
first silently untracked. Fixed exactly as this item proposed, one trailing
`<name>_grad` out-parameter per tracked tensor in declaration order, with the
one thing the item did not settle ruled as DEC-TM-14: **every** Tensor
parameter is tracked by default and `@grad[constants=[x, y]]` names the ones
to hold constant (a batch, a target — spelled `@grad_const[[x, y]]` when C8
shipped, re-spelled by gitea #145 once a macro could take an optional
argument). The dream's own `loss(x, w, b)` and
`loss_grad(x, w, b, w_grad, b_grad)` compile verbatim; the MLP's
`mlp_loss_grad(w1, b1, w2, b2, x, y, g1, gb1, g2, gb2)` shape does too, with
`@grad[constants=[x, y]]` added above the declaration — the ONE delta against
§1.4's listing, which marks nothing and would today differentiate the batch.
The `GRAD_MAX_CONSTS` cap (3 constant tensors) went with it, the C7 way: it
was the retired C builtin's fixed-size table, and the MLP loss declares six
Tensor parameters. See `docs/tensor-macro-design.md` §10 for DEC-TM-14, the
fence-lift findings and the pins. Unblocks `classifier_train.velo`'s
loss/grad pair for the PARAMETER half; G5 (#115, the op set) still blocks
it.

**G5 — Lang/Meta: `@grad`'s op set has no `exp`/`log`/`/`/transpose/broadcast**
*(Lang, Meta, feature — C9)* — **COMPLETE**: `9dd811bb` (gitea #115). Every
op the language already had (gitea #116's `/`/broadcast, gitea #117's four
transcendentals, T4's `transpose()`) now has a VJP: `exp`: `dx += dy * y`;
`log`: `dx += dy / x`; `sigmoid`: `dx += dy * y * (1 - y)`; `tanh`: `dx +=
dy * (1 - y * y)`; tensor/tensor `a / b`: `da += dy / b`, `db -= dy * y /
b`; a tensor<->scalar broadcast in either operand order for all four
operators (`t + s`/`s + t`: `dt += dy`; `t - s`: `dt += dy`, `s - t`: `dt -=
dy`; `t * s`/`s * t`: `dt += dy * s`; `t / s`: `dt += dy / s`, `s / t`: `dt
-= dy * y / t`); `transpose()`: `dx += transpose(dy)`, riding the same
zero-copy view the matmul adjoint already builds internally, now admitted
in the FORWARD direction too. The scalar operand of a broadcast is never
itself differentiated, and is refused by name if it is a body-local value
rather than a literal or an ordinary scalar parameter (a missing gradient
would otherwise be silent). See `docs/tensor-macro-design.md` §11 for the
fence-lift baseline, the full VJP table, the pins and the teeth. Unblocks
`classifier_train.velo`'s op set entirely — G3/G4/G5 together close every
`@grad` gap the dream's own loss functions needed.

**G6 — Lang: tensor `/` and tensor⊗scalar broadcast are undefined** *(Lang,
feature — C3)* — **COMPLETE**: `dfa58b0d` (gitea #116). `w = w - lr * g` is the
SGD step every model writes, and it is now one line rather than an
`@elementwise` macro call with a literal count. The rule as landed:
`+ - * /` admit ONE scalar operand in either order, the result is the tensor's
type, the scalar keeps full binary64 precision (never pre-narrowed to the
storage format), and the classes must match. `/` is FLOAT-DTYPE ONLY
(true division always produces a float and tensor arithmetic does not promote
a format — DEC-T-DIV-2), and the per-element zero-divisor answer the README
flagged is **a fault**, the same one velo's scalar `/` already raises
(DEC-T-DIV-1) — including inside a FUSED chain, which is where it had to be
plumbed because `velo_ast_tensor_binop` is one map and both backends' fusion
detection reads it. Row/column broadcasting stayed out by name — **and the
SINGLETON-AXIS half of it came back, deliberately, as gitea #174
(DEC-T-BCAST)**: an operand axis whose extent is exactly 1 stretches, which
is the bias shape this whole app needs; rank promotion and `[k]`-against-
`[n, k]` are still out. See docs/tensor-design.md's "Division and the
broadcast scalar" and "Singleton-axis broadcasting".

**G7 — Lang: elementwise transcendental kernels (`exp`/`log`/`sigmoid`/`tanh`)**
*(Lang, feature — C4)* — **SHIPPED**: `971ecb2d` (gitea #117). Exact mirrors of
`relu()`: one new arm each in the checker, the VM and the emitter, and each
joins the automatic fusion set. FLOAT-CLASS ONLY (the same refusal `/` has);
`exp`/`log`/`tanh` call the same libm entry points the scalar `math.exp`/
`math.log`/`math.tanh` are bound to, so the two agree exactly, not merely
closely; `sigmoid` uses the numerically stable `exp(-|x|)`-symmetric form.
`@elementwise` proves the numerics already reach `math.exp` from a fused loop
(`p31`); the four new kernels supersede that macro's own hand-written
`sigmoid_into` for the closed-set case (kept as an example of the macro's
more general reach — a richer expression, or a naive form on purpose). See
docs/tensor-design.md's *The four transcendental kernels*. Blocks
`classifier_train.velo`, `classifier_serve.velo`.

**G8 — Lang: `mean()` and axis reductions (`sum(axis=)`)** *(Lang, feature —
C5)* — **COMPLETE**: `24f4357b` (gitea #118). `sum()` was a full reduce to one
scalar; `t.mean()` (`sum()/count`, ONE division against `sum()`'s own
accumulator, FLOAT-CLASS ONLY) and `t.sum(axis=k)`/`t.mean(axis=k)` (a
RANK-2 -> RANK-1 reduction, `axis=` a KEYWORD mirroring `print(file=)`'s own
precedent rather than a second positional) now ship as methods through the
SAME one-core discipline `sum`/`relu`/`matmul` already use
(`velo_tensor_reduce_axis`, tensorkern.h). The axis form reuses gitea #112's
existing dynamic-extent machinery rather than needing new type-level work: a
literal axis out of range is a compile error, a non-literal one records the
result's extent `VELO_LT_ARRAY_DYNAMIC` (exactly a run-time reshape target's
own posture) and faults at run time if out of range. Accumulation order is
pinned the way `sum()`'s already is — per output element, row-major over the
reduced axis into one binary64 (or wrapping `int64_t`), narrowed once at the
store — and `sum(axis=)`/`mean(axis=)` are NOT absorbed into automatic
fusion (an axis reduction is not an elementwise leaf). `@grad`/`@autograd`'s
op set stays closed to all three (an axis reduction's adjoint is a
broadcast, real follow-up work). See `docs/tensor-design.md`'s "`mean()` and
the axis reductions" section for the full rule and the residue (rank > 2,
a multi-axis `axis=(0, 1)` form, the unbuilt adjoint). Unblocks
`classifier_train.velo`'s own `sum()` full-reduce usage; no call site in the
dream listing itself needed the axis form directly, since `@grad` synthesizes
the loss's own gradient rather than the program spelling one by hand — the
feature is the general capability G8 named, not a literal blocker in the
shown code.

**G9 — Lang: run-time row views / mini-batches** *(Lang, feature — C6)* —
**COMPLETE**: `fc5d33c0` (gitea #119). The spelling is the SUBSCRIPT rather than
the `x.row(i)` method the dream wrote: **a subscript with fewer indices than
the rank is a view of the axes that remain**, so `x[i]` is row `i` of a rank-2
tensor and `len(x[0])` is how axis 1 is read (D4), and `x[lo:hi]` is the
run-time row range a mini-batch loop is written over. Zero-copy like every
other view, and aliasing like every other view — a write through `x[i][j]` is
visible in `x`, which is the property the two teeth-checks neuter. The index
rule is the ELEMENT access's, because both halves call `velo_tensor_offset`:
`x[i][j]` is in range exactly when `x[i, j]` is, on both backends.

What the fence lift found was a gate/emitter disagreement rather than a design
problem: the native gate's ARRAY arm delegated the RANK to the checker
outright, so with the fence down it admitted a partial index the emitter
lowered as an element read and the generated C stopped compiling (seven probes,
`parity.sh` exit 4). Two named predicates now carry the decision to all four
sites. See docs/tensor-design.md's *Run-time views* for the full finding and
DEC-T-VIEW-1..6 — including DEC-T-VIEW-5, which records that a row range of a
NON-CONTIGUOUS base is admitted rather than refused, because the bracketed
`slice[lo, hi]()` has admitted exactly that base since T4.

Residue, each named: the `.row(i)` / `.assign(...)` method pair the dream's
`copy_row` writes does not exist (the subscript covers the read half; an
assigning copy is `x[i][j] = y[j]` in a loop, or a kernel nobody has asked
for); `t[lo:hi]` takes no step and no omitted bound (DEC-T-VIEW-3); and
`@grad` / `@elementwise` refuse both spellings by name until #113 / #120.
Blocks `datasets.velo` — UNBLOCKED.

**G10 — Lang/Meta: `@elementwise` requires a LITERAL element count** *(Lang,
Meta, feature, small — C10)* — **SHIPPED (gitea #120, `aa818a20`)**. Was
`elementwise: n must be an integer literal`, so the one escape hatch that
exists for a missing kernel could not be used on a runtime-sized array.
`elementwise`'s own literal-only check (DEC-TM-2(c), written before gitea
#112 gave `reshape` a run-time extent arm) is GONE — `n` is now any
int-valued expression, spliced verbatim into `reshape[n]()`/`range(n)`
exactly as before, so the ordinary checker and `reshape`'s own pre-existing
run-time agreement (#112) do all of the work the macro used to gate by
hand. The count comes from the tensor itself in the sense the item asked
for: the CALLER now writes `n = len(t)` (rank 1) or
`n = len(t) * len(t[0])` (rank 2, or a run-time row view's own `len()`),
because a `@macro` task's compile-time body runs before any type is
resolved and so cannot itself branch on `out`'s rank — see
docs/tensor-macro-design.md DEC-TM-15 for the full account, including why a
#145 default bracket argument cannot auto-derive it either. The literal
form is NOT retired (every existing literal-`n` call, `examples/
elementwise_kernels.velo` and `examples/grad_descent.velo` included, keeps
compiling unchanged) — it is simply one more `Expr`, and a literal `n`
against a static tensor is still a compile-time mismatch, as it always was.

**G11 — Stdlib: no tensor file I/O; no `model` module** *(Stdlib, feature —
C13)* **SHIPPED (gitea #121, `3e9bad5b`)**. `src/velo/lang/stdlib/model.velo`: a
`Classifier` struct, `save`/`load`, and the `.vtm` text grammar (DEC-CLS-2) —
a magic/version header line, the vocabulary one term per line, then one
`TENSOR` section per parameter (name, dtype, rank, extents, a redundant
element count, then the elements one `str(float)` per line, row-major).
`str(float)`'s shortest round-tripping repr (gitea #124, C11 of this epic)
round-trips exactly, so the plainer `str(x)` is used throughout rather than
the dream's `f"{x:.17g}"` (the two are equivalent; see `model.velo`'s own
module docstring, DELTA D-M6). One delta from the dream worth a second look
before C14 lands: `w1`/`b1` are `Tensor[F32]`/`Array[F32]` rather than two
`Tensor[F32]`s (D-M2 — a bias is naturally rank-1, and this slice's own
pins asked for exactly a rank-1/rank-2 pair). `Classifier.vocab` WAS a bare
`List[str]` (D-M1 — no `datasets.Vocab` yet, since C14 had not landed) —
**CLOSED by gitea #179 (`5658e93e` + nits `9436e292`)**: `Classifier.vocab` is now a real
`datasets.Vocab`, `save`/`load` serialize it (`m.vocab.dim()`/
`m.vocab.terms`, and `datasets.vocab_from_terms` — naming.md R48 — to
rebuild it on load), and `examples/classifier_serve.velo`'s own locally
re-implemented `vectorize`/`_vocab_index` (its D-CS3) are gone, replaced by
`m.vocab.transform([text])` directly, same as the dream. A real LANGUAGE
GAP found along the way (D-M7): a Tensor's dtype bracket cannot bind a
generic type parameter, so
the F64/F16/BF16 `save_tensor_*`/`load_tensor_*` pairs are concrete
copies, not one generic —
filed for the compiler backlog, not worked around. Depends on G1 (a
`Classifier ! ModelError` result).

**G12 — Stdlib: no `datasets` module (delimited reader, tokenizer,
bag-of-words vectorizer, label encoder, seeded train/test split)** *(Stdlib, App,
feature — C14)* **SHIPPED (gitea #122, `51db5e3b`)**. `src/velo/lang/stdlib/
datasets.velo`: the section 1.1 dream listing compiles with three named
deltas, all body-level, none touching the public surface's shape. D-DS1
(the dream's own inline "D1" comment): `read_delimited`'s error union
widens from `! DataError` to `! DataError | IoError`, `model.velo`'s own
D-M5 pattern (`with open(path) ! as f:` inside a task WIDENS the enclosing
error set). D-DS2 (the dream's own inline "D2" comment): `c.is_alnum()` is
not a real method (probed: `str has no method 'is_alnum'`); the real
classification methods are `isalnum()`/`isdigit()`/`isalpha()`/`isspace()`
(`docs/velofmt-dream.md`'s own D6 is CLOSED — the family exists, just under
Python's own spelling, not the dream's guess), shared between `str` (a
1-byte string, since `for c in s` iterates bytes) and `char`. D-DS3 (the
dream's own inline "D5" comment): `x.row(i).assign(...)` does not exist
yet (G9's own residue note); `copy_row` writes the copy as an explicit
per-column loop over two ordinary rank-2 subscripts instead. Every other
line — the dynamic-rank `Tensor[F32](len(texts), self.dim())` constructor
(G2), `len(x[0])` through a run-time row view (G9), `Dict[str, int]`
build/`in`/iteration (insertion order), `sorted()` and `Random`/`seeded()`
(the `sort`/`random` stdlib modules) — is unchanged.

A fourth finding, D-DS4, was a genuine LANGUAGE/COMPILER GAP rather than a
delta (filed, not fixed in this slice — since FIXED, gitea #151): a
program importing from `datasets` (or from `model`, reproduced identically
against the already-shipped module) that omitted a struct used only in
ANOTHER task's error union elsewhere in that module failed at check time —
`sum variant 'DataError' is not a declared struct` — even though the
calling program never reached the fallible task that names it. Four of
this module's own test cases imported the error struct purely defensively
for this reason (never naming it otherwise); those workaround imports have
since been removed. See `datasets.velo`'s own module docstring for the
root cause and the fix, and gitea #151 for the pins.

DEC-CLS-3's vendored sample (`examples/data/sms_sample.tsv`, 300 lines,
SYNTHETIC — not real SMS Spam Collection text — with
`examples/data/README.md` carrying the citation, licence and a SHA-256
placeholder for the user-fetched full corpus) and `examples/
datasets_demo.velo` (the whole `read → tokenize → vocab → vectorize →
split` pipeline against it, lowering natively, output verified identical
between the compiled C and the VM) both landed in the same slice.

**G13 — Lang: a `bytes` type** *(Lang, feature, big — filed, OUT of this
ladder)*. Needed for binary corpora (MNIST IDX, `.npy`) and for any binary model
format. `http.velo`'s DEC-HTTP-2 records the same absence. The dream deliberately
routes around it with text formats; this stays a north-star item.

**G14 — Lang: `str(float)` does not round-trip** *(Lang, bug, small — C11)*.
**SHIPPED (gitea #124, `dc6d8826`)**: `str(1.0/3.0)` was `"0.333333"` — a number
written by `print`/`str` and read back was a DIFFERENT number, silently, the
class of defect a model file or a test transcript is most exposed to. Fixed as
a shortest-round-trip default (Python's `repr()` algorithm), through ONE
shared function (`velo_lang_float_shortest_repr`, `formatlang.c`) both
backends call for `str(x)`/a bare `print(x)`/`f"{x}"` hole and `format(x, "")`
— `str(1.0/3.0)` is now `"0.3333333333333333"`, matching the double's own
value, and `float(str(x)) == x` bit-for-bit for every probed value including
the smallest subnormal (`5e-324`) and `-0.0`'s sign. An EXPLICIT `.prec` with
no type char is unchanged (still `%g`'s significant-digit meaning), and an
integer-valued float still renders without a decimal point (`"1"`, not
Python's `"1.0"`) — this fixes the ROUND-TRIP PRECISION bug, not that
separate spelling question. Two pre-existing bugs surfaced and were fixed
alongside it: `strtod`'s ERANGE on a merely-subnormal nonzero result was
misread as a parse failure by `float(s)` (both backends, plus the compile-time
literal check in `typecheck.c`), and `int(s)`/`float(s)` on a string that
ALIASES a file's read buffer (any line from `lines()`) failed to parse at all
on the C backend, silently — found while pinning the `.vtm`-shaped file
round-trip this item's own DEC-CLS-2 dependency needs.

**G15 — Lang: the entry task cannot be fallible and cannot take argv** *(Lang,
feature, small — C12)* — **SHIPPED** (gitea #125, `3fa825ae`). `main` may only
return `int`/`float`/`bool`/char/enum/None, so every program that can fail used
to pay a `match` wrapper, and argv arrived only through `sys.args()`. Both are
closed: `main` admits `int`/`float`/`bool`/char/enum/None *optionally as the OK
half of `! E`* (the checker's `main_return_cannot_escape` now recurses into the
OK half rather than refusing `TY_ERRUNION` outright), and `main(args:
List[str])` is a second legal parameter form beside EMB5's `main(args: str)` —
the SAME recorded argv, built the VM's way (`vm.c`'s `entry_takes_args_list`)
and the native way (`codegen.c`'s `entry_args_is_list`), agreeing with each
other and with `sys.args()` by construction.

**THE SPELLING DELTA, named as the probe asked for**: `sys.args()` already
returned exactly this list (`args()`'s own doc: "the arguments after the
program name … as a List[str]") before this slice — so D14's `sys.args()`
half was *already* a match for the dream's needs, and the actual gap this
slice closed was purely the SIGNATURE FORM (`main(args: List[str])` as a
parameter, and `-> T ! E` as the RETURN of the entry itself), not a missing
capability underneath. The dream's own `main(argv: List[str]) -> int` (both
`classifier_train.velo` and `classifier_serve.velo`, §1.4/§1.5) now compiles
UNCHANGED on both backends.

**A fallible main's error half is a driver-level concern, as this item's Model
column predicted**: the VM (`lang_vm_render_main_error`) and the native backend
(`emit_main_error_render`) each render the returned error struct — its
`__str__` if it has one, else the opaque `#<Name>` form — to stderr as `velo:
error: <TypeName>: ...` and exit 1, BEFORE the per-run pool backing the struct
is freed; a genuine runtime FAULT keeps its pre-existing, textually distinct
`velo: ...: runtime error` report. A sum error half (`! E1 | E2`) is checker-
legal but declines to lower natively (the driver needs one statically-named
struct); the VM runs it.

**G16 — Lang/Stdlib: OpenSSL cannot be bound the way `sqlite3` is — three
missing boundary capabilities** *(Lang, Stdlib, TechDepth, feature — C15)*.
Measured: a `Socket` exposes no fd (`unknown function 'fileno'`), an `Array` is
not an `@extern` boundary type, and `Out[T]` admits no writable buffer. Fix (as
recommended): a velo-side C shim exporting `velo_tls_*` host symbols — the
`sys`/`secrets`/`regex` pattern — which owns the fd, the buffer and the OpenSSL
handles, with `-lssl -lcrypto` reaching `--link-libs` through the alias. The
same boundary widening is what gitea #30 (OpenBLAS bindings) needs; keep them
cross-referenced.

> **SHIPPED, C15 (`bc065900`, gitea #126).** All three, plus the shim, plus a
> loopback round trip that runs on BOTH backends.
>
> - **The shim** is `include/velo/tls.h` + `src/velo/lib/tls.c`, in
>   **`velo_lib`** — beside `csprng.c`, whose `velo_os_random_u64` is the exact
>   precedent for a velo-owned C primitive a stdlib module binds by host-symbol
>   `@extern`. Not `velo_lang`: the shim takes an `int` fd and returns opaque
>   handles and knows nothing of the AST, the VM or codegen, so the layering
>   table puts it at the lowest tier its dependencies allow. (The dream listing
>   says `header="velo/lang/tls.h"`; the shipped spelling is `"velo/tls.h"`,
>   matching `velo/csprng.h` and the flat public-header namespace.) The header
>   names no library, so gitea #129's Windows arm is a second `.c`; a build
>   without OpenSSL compiles the not-supported arm and `tls.available()`
>   answers false. `docs/modules.md` now carries the pattern in full.
> - **Capability 1 — `sock_fd(s) -> int`**, a bare builtin beside
>   `sock_read`/`sock_write`. Read-only (velo gets an `int`), the pool keeps
>   the descriptor, and a CLOSED `Socket` faults rather than answering `-1`.
> - **Capability 2 — `Array[U8]` is an `@extern` boundary type**, paired with
>   `array_len=` exactly as `List[u8]` (T-CAP c) is, and admitted by the same
>   one-counted-parameter rule. The difference is the whole point: a `List[u8]`
>   is COPIED in and is therefore read-only, while an `Array[U8]` crosses as
>   its own storage BY ADDRESS and the callee may WRITE it — which is what
>   `SSL_read(buf, cap)` needs. `U8` and rank 1 only (`I8` has no consumer;
>   a wider element is a future capability, not a misbind). A non-contiguous
>   view **faults** on both backends — same code, same position — because a
>   bare pointer and a length promise consecutive bytes that a strided view
>   does not have. (It degraded to an empty buffer until the C15 review, which
>   was a silent wrong answer; `velo_tensor_ref_is_byte_block` is now the one
>   spelling of the rule, read by all four sites that care.)
> - **Capability 3 — `Out[T]` was NOT the gap.** Probed: `Out[int]` composes
>   with an `Array[U8]` + `array_len=` parameter and lowers natively today.
>   What G16 read as "no writable buffer" was capability 2 alone. One real
>   limitation was measured next door and is NOT `Out[T]`'s: an `@extern` whose
>   `Out[T]` result and C return share a TYPE declines natively ("the shape is
>   a list, not a by-value tuple", `codegen.c`) — and a step code and a byte
>   count are both ints. That is why `velo_tls_read_step` reports its count
>   through `velo_tls_bytes_transferred(conn)` instead of the `(…, int64_t
>   *out_n)` a C API would normally take: one spelling for C and velo both,
>   rather than a twin free to drift.
> - **`str(Array[U8])`** copies the bytes back out (velo's `str` is already a
>   byte buffer), so a read through TLS becomes an ordinary `str` with no
>   per-byte loop — and a STRIDED view is copied THROUGH its strides rather
>   than refused, since a read has a correct value where a borrowed pointer
>   does not (the review's other half of the same rule). The REVERSE, `Array[U8](s)`, is deliberately **not** here:
>   it is a constructor whose argument is not an extent, needing its own
>   lowering on both backends, and it is unblocking — writing bytes into a
>   `mut Array[U8]` with `ord()` is an ordinary O(n) loop. C17's call.
> - **`velo --link-libs` grows a runtime row**, `-lssl -lcrypto`, for a program
>   that binds anything from `velo/tls.h` — program-derived, so a TLS-free
>   program gets none. Without it the emitted C compiles and dies at the link,
>   the failure DEC-T6-5(a) describes for CBLAS.
> - **Gates:** `tests/unit/test_tls_shim.c` (the step codes by
>   `_Static_assert`, a real handshake over a `socketpair` waiting on the
>   direction each return value NAMES, and a case that forces a real
>   `WANT_WRITE`); the codegen-parity cases `native_sock_fd` and
>   `native_str_of_u8_array`, `native_str_of_strided_u8_view` (absolute
>   expected strings, since a degrade to `""` used to pass) and
>   `extern_u8_buf_strided_faults` (a fault-POSITION and class pin, both
>   backends); and the system row `tls_round_trip`, which drives
>   `examples/tls_echo.velo` through `tools/parity.sh` with the checked-in
>   fixture pair as ARGUMENTS (DEC-CLS-4(b)) and guards against a vacuous
>   agreement. Every one skips visibly without OpenSSL.
>
> **RULED 2026-09-13 (user): the Socket's fd stays HIDDEN.** `sock_fd` (C15) is REMOVED in C16; the TLS operations become `@native` builtins beside `sock_read`/`accept` (the fd never leaves C; the park happens inside the native, exactly as `sock_read` parks), not `@extern` rows; the shim and the `Array[U8]` boundary capability stay. Opening the fd later is an additive change; hiding after exposing would not have been. The list below is therefore read with 'keyed on the fd sock_fd exposes' replaced by 'keyed on the Socket's own fd inside the native'.
>
> **What C16 (#127) must add, exactly:**
> 1. A VM opcode returning `VM_OUTCOME_IO_WAIT` and a C-backend
>    `emit_async_tls_read_park`, both keyed on the fd `sock_fd` already
>    exposes, replacing this slice's `time.sleep(1ms)` retry loops.
> 2. **The park must honour the DIRECTION**, not just "wait": the shim already
>    distinguishes `WANT_READ` from `WANT_WRITE`, and `velo_io_wait`'s event
>    mask already expresses both. This is the one rule a one-engine polling
>    loop cannot test — `tests/unit/test_tls_shim.c` is where it is pinned, and
>    a plant that answered `WANT_WRITE` as `WANT_READ` was measured GREEN
>    through every velo-level gate before that file's forced-`WANT_WRITE` case
>    existed.
> 3. Parking versions of `handshake_step`/`read_step`/`write_step` on the
>    `tls` module's surface (the non-parking steps stay: a C16 park is built
>    ON them), plus an `EU_FAM_TLS_*` error-union family so a failure is a
>    `TlsError` value rather than the `Step.ERROR` + `error_string()` pair v0
>    offers.
> 4. Two pre-existing codegen fences shaped `examples/tls_echo.velo` and
>    should be re-checked once the parks land, since a park in a helper is
>    exactly what they refuse: a task that can park has no plain C symbol, so
>    it cannot be CALLED synchronously; and a park nested inside an
>    `if`/`elif`/`else` arm (including a `while` inside one) does not lower.

> **C16 (#127) AS LANDED — the parking TLS operations, `@native`, both backends.** Landed on master as `26f7217c` + the review fixes `78a69e40` (write-direction manifest, SIGPIPE on the CLI path, decl-resolved tls park predicates; the cancellation leak is gitea #154) + `af4f819c` (the two remaining bare-name readers).
>
> **DEC-C16-1 — the operations are `@native` BUILTIN ROWS, five of them, and the
> fd never leaves C.** `tls.accept_tls` / `connect_tls` / `handshake_tls` /
> `read_tls` / `write_tls` are module-scoped rows in velo's own builtin registry
> (`native.c`, the `bits`/`debug` precedent), reached through body-less `@native`
> declarations in `stdlib/tls.velo`. `sock_fd` is REMOVED — the row, the gate and
> emitter arms, `cgsock.h`'s `velo_cg_sock_fd`, the naming entry and the README
> section — and its codegen-parity case is replaced by a REFUSAL pin
> (`test_tc_sock_fd_is_retired`: the name is `VELO_ERROR_LANG_NAME`, unbound, and
> `velo_lang_native_find("sock_fd")` is -1).
>
> **DEC-C16-2 — ONE opcode and ONE emitter for all five, though only three
> wait.** `VELO_OP_TLS_STEP` (its operand a `velo_nat_park_t`) on the VM and
> `emit_async_tls_park` natively. `accept_tls`/`connect_tls` do not themselves
> park; they ride the same pair because what they need is its other half — a velo
> `Socket` turned into a descriptor inside C, and an error-union VALUE built from
> the shim's message, which no direct-call `@native` row can do (that convention
> passes only the user arguments: no arena, no fault latch). A second joint would
> be a second place for the two backends to disagree about what a `tls` call is.
> The cost is honest: a task whose only `tls` call is an `accept_tls` still lowers
> as a state machine.
>
> **DEC-C16-3 — the session is an ORDINARY OPERAND, never hidden state, and that
> is what settles ownership.** The park re-enters the same instruction/label and
> re-steps with the same operands (the shim's own "call the SAME function again
> with the SAME arguments" contract), so nothing about a TLS operation is held in
> a per-task slot. Consequently `TlsContext`/`TlsConn` stay what C15 made them —
> opaque `@extern` handles the PROGRAM owns and closes (`close_conn`, then
> `close`, then `close_context`) — and are NOT pool-owned like `Socket`/`File`.
> A pool would need a new first-class value kind, a new per-task pool on both
> backends and a #110 move rule; the conservative option is the one that adds no
> lifetime machinery, and the reason it is also the SAFE one is the sentence
> above: a task cancelled mid-park orphans nothing, because the session it was
> waiting on is a value its own program still holds. What follows from this and
> is worth writing down: using a `TlsConn` after `close_conn` is undefined (the
> handle is freed and velo does not null the binding), exactly as for a
> `sqlite3` handle; a session crossing a `spawn` boundary is a pointer COPY, not
> a move, so two tasks must not both close one.
>
> **UPDATE (gitea #154, 2026-10): the leak described below is GONE.** DEC-C16-3
> stands unchanged -- TLS handles are still not pool-owned -- but a cancelled
> task now runs its armed `defer:` blocks, so the program's
> `defer: close_conn(c)` / `defer: close_context(ctx)` run and the handles are
> freed (pinned by `defer_on_cancel_tls_handshake` / `_tls_read`, with an ASan
> arm) -- for a program that arms the close as a `defer`. NOTE:
> `examples/classifier_serve.velo`'s `handle()` now arms both closes as
> `defer:` (gitea #424), so a handler cancelled mid-read frees its session. The text below is the record of the gap as the #127 review found it,
> kept as history; read "never runs its `defer:` blocks" and "leaks for the
> process's lifetime" as true only before #154. What still leaks: a close
> that is NOT armed as a `defer` before the park.
>
> **"Orphans nothing" is a claim about the OPERAND, not about the RESOURCE, and
> a review (gitea #127) found the gap between those two readings.** The
> sentence above is true exactly as written -- a cancelled park leaves no
> dangling reference, no half-updated per-task slot, nothing another task could
> read after the fact -- but it is easy to over-read as "nothing leaks", which
> is false. A task cancelled by a Domain deadline never runs its `defer:`
> blocks (a pre-existing, general runtime property, unrelated to `tls`: the
> reviewer confirmed it with a plain-`sleep` control that leaks the same way).
> So a `handshake_tls`/`read_tls`/`write_tls` cancelled mid-park never reaches
> the program's `close_conn`/`close_context`, and the underlying `SSL*` /
> `velo_tls_conn_t` / `velo_tls_ctx_t` leak for the REST OF THE PROCESS's life
> — measured under ASan: 118 KB across 392 allocations leaked from one
> cancelled handshake, versus zero from an uncancelled round trip. `TlsConn`/
> `TlsContext` are deliberately not pool-owned (that is the whole point of this
> decision), so no scheduler finalizer ever reclaims them the way a `Socket`'s
> pool slot would.
>
> This is NOT fixed here, and is not a `tls`-specific bug to chase: it is the
> general "does cleanup run across a cancellation" question, tracked as gitea
> #99 ("should a `defer` run when a task PANICS?" — cancellation is the same
> question from the other side, a termination the task did not choose). Fixing
> it would change runtime-wide termination behaviour, which is out of scope for
> a `tls` slice. Until #99 is settled: a program that cancels a task holding an
> open `TlsConn`/`TlsContext` (a Domain deadline is the only way to do this
> today, since nothing else here cancels a parked task) leaks those handles for
> the process's lifetime, exactly as it would leak any other `defer`-guarded
> resource under the same cancellation.
>
> **DEC-C16-4 — the error is a MODULE-DECLARED `error struct TlsError {msg,
> detail}`, not an ambient builtin error.** The declaration is in
> `stdlib/tls.velo`, the checker takes each call's union from the `@native`
> signature, and both backends build the same two fields from the same two
> sources (`velo_tlslang_op_name` for `msg`, `velo_tls_error_string()` for
> `detail`). It matches §1.3's dream listing, which declares `TlsError` in the
> module with exactly these two fields — an ambient error is `{<f0>: str, code:
> int}` and could not. The checker REFUSES a parking declaration whose error half
> is not two `str` fields (`check_native_park_signature`), because neither
> backend reads the field list: the VM mints a two-field struct and the emitted C
> calls a two-argument constructor.
>
> **Every peer-caused failure is a VALUE; the ONE fault is a non-positive
> `max`** (`sock_read`'s posture and its reason — a request that can never
> succeed must not wait on a peer), checked before the session is stepped. A
> None/closed session is a `TlsError` too, through the shim's own NULL guard, so
> a caller's single `TlsError` arm covers every way an operation can fail to
> happen.
>
> **THREE MEASURED DELTAS FROM THE PLAN, each a fence-lift finding:**
> 1. **`handshake_tls` returns `bool ! TlsError`, not `None ! TlsError`.** `None`
>    as an error union's OK half does not lower natively — measured: *"the return
>    type is not a native ctype (codegen.c:7646)"* — so the plan's spelling would
>    have declined the whole program. `True` means established.
> 2. **The names carry a `_tls` SUFFIX** (`read_tls`, not `read`). Two
>    independent reasons: a bare `read`/`write`/`accept` shadows a builtin for the
>    whole importing file (C15 measured exactly this with `close_conn`), and the C
>    backend's three recursive "does this subtree park" walkers take a bare AST
>    node with no module id, so they cannot resolve a declaration and recognise a
>    call by NAME — which a bare `read` could not safely be. §1.3's listing needs
>    updating for `read`/`write`; `accept_tls` is unchanged.
> 3. **The plan's one-call `accept_tls` is split**: `accept_tls` begins the
>    session and `handshake_tls` drives it. Forced by the same fence C15 hit from
>    the other side — a park may not sit inside an `if`/`match` arm, so the
>    handshake cannot be nested under a check of the accept's result — and it is
>    the better shape anyway, since it is what keeps the session an operand
>    (DEC-C16-3).
>
> **What the emitter needed that the plan did not predict** (both found by
> compiling, both silent out of an `--emit-c` that exits 0): the five unions
> needed their own `EU_FAM_TLS_*` FAMILIES, because a body-less `@native`
> declaration carries NO `rtype` (it is NULL — the bake reads the CALL node's
> type instead) and so the typedef scan over declarations cannot see them
> (*"unknown type name 'velo_cgeu_str_TlsError_1'"*); and `native_has_fallible`
> needed a `program_has_tls` term, or the emitted bad-`max` guard references an
> undeclared `velo__err`.
>
> **THE TWO PRE-EXISTING FENCES STILL STAND and are gitea #131's class, named
> not fixed:** a park inside an `if`/`elif`/`else` or `match` ARM does not lower,
> and `x = read_tls(c, n) !` (a `!` over a park) has no walker arm — measured on
> the socket twin too (`chunk = sock_read(c, 64) !` declines at
> `codegen_gate.c:5721`). Both shape `examples/tls_echo.velo`, which reads each
> result out of a following `match` instead. A park-bearing helper still has no
> plain C symbol, so `server` and `client` stay whole.
>
> **Pins.** `tests/lang_cases/codegen/`: `tls_parking_round_trip` (a loopback
> handshake and echo with the client silent for 50 ms, so the server spends the
> delay parked), `tls_parks_two_pairs` (four tasks, two sessions in flight on one
> engine: a blocking park deadlocks; the results print in a fixed order), `tls_handshake_name_mismatch_is_value`
> (verification against a name the certificate does not carry — a `TlsError`
> value on both sides, no fault), `tls_no_session_is_value` and
> `tls_read_bad_max_faults` (a fault POSITION, which pins the ordering: the check
> precedes the step, so a None session faults rather than answering). The first
> three take the checked-in fixture pair as ARGUMENTS through a new
> `assert_codegen_tls_args_value`, which adds an ABSOLUTE expectation to the
> differential — `assert_codegen` alone is blind to a wrong answer the two
> backends SHARE, and the whole `tls` surface is one shared C core (bits.velo's
> note). `tests/unit/test_tls_shim.c` gains
> `test_tls_step_events_names_the_direction` (the direction rule, absolutely, all
> four answers including the two zeros) and
> `test_tls_cg_wait_reports_the_mask_and_the_fd` (the C backend's whole park
> decision over a real session, plus `velo_tls_conn_fd`). The direction rule is
> only pinnable there, and that was measured in C15: a loopback handshake never
> produces a WANT_WRITE, so no velo-level round trip can reach it.

> **C17 (#128) AS LANDED — `stdlib/tls.velo`'s remaining surface (none needed)
> + `http.read_request_tls`/`write_response_tls`, both backends.** Landed on
> master as `734cac5d` + review fixes `798aa90b` + follow-up `aef8b1bb`.
>
> **`tls.velo` needed NO further additions.** G18 asks for
> `TlsContext`/`TlsConn`, `server_context`/`accept_tls`/`read`/`write`/`close`,
> and the two `http` tasks; C16 already shipped everything but the last two
> under the R43/R44 departures (`read_tls`/`write_tls`/`close_conn`/
> `close_context`, `accept_tls` begin-only). Re-reading §1.3 against the
> landed module found nothing else missing — this slice is the `http` half
> only.
>
> **DEC-C17-1 — EITHER new task drives the handshake itself, idempotently,
> rather than requiring a separate caller-side `handshake_tls` line.**
> `accept_tls` is begin-only (C16's own finding: a park may not sit inside an
> `if`/`match` arm, so the handshake could not be nested under a check of the
> accept's result), so its `TlsConn` has not shaken hands yet. Rather than push
> that detail onto every caller, `read_request_tls`/`write_response_tls` each
> open with a plain `handshake_tls(c)` call (bound to a name first, then
> matched — see the next finding) before their own first `read_tls`/
> `write_tls`; `handshake_tls` is documented idempotent, so a caller that
> already drove it (or a `write_response_tls` called first, with no prior
> read) pays nothing extra either way. This is what lets §1.5's `handle` call
> `read_request_tls` straight off `accept_tls`'s result with no handshake line
> of its own — unaffected by the two fences below.
>
> **A GENUINE EMITTER BUG WAS FOUND AND WORKED AROUND IN THIS SLICE'S OWN
> CODE, not fixed at the root, and is filed here rather than absorbed
> silently.** The first draft of both new tasks matched directly on a `tls`
> parking call (`match handshake_tls(c):`), exactly the shape every OTHER
> `tls`-using program in this codebase avoids (`tests/lang_cases/
> codegen.velo`'s existing `tls_*` cases always bind the park's result to a
> name first, `hs = handshake_tls(tc)`, then match the name on its own
> statement). That shape SEGFAULTS the C backend — not a decline — when the
> callee (`write_response_tls`, here) is compiled as a spawned/awaited async
> task rather than a program's entry: `emit_goto_match_subject` ->
> `lower_native_expr` treats the match subject's `CALL` node as an ordinary
> native/extern call and dereferences a NULL `cname` (`codegen_cx.c`'s
> `cx_text`, `strlen(NULL)`), because a `tls` park op's TWO-PHASE lowering
> (DEC-C16-2's one shared opcode) is not one of the shapes `lower_native_expr`
> handles for an inline expression position — only as a LET/ASSIGN
> statement's right-hand side does the state machine correctly install it as
> a park point. **The gate ADMITS this shape and the emitter crashes on it —
> exactly the "gate accepts, emitter doesn't handle" class CLAUDE.md's
> construct-checklist warns about**, reproduced with a minimal repro (two
> struct-typed error unions, a `tls`-free stand-in for `handshake_tls`) that
> narrows the trigger to "a park call used as a `match` statement's subject,
> inside a task compiled as an async callee" — NOT specific to `write_tls`
> or to this slice's own two tasks. Both `read_request_tls` and
> `write_response_tls` were rewritten to the established two-step idiom
> (`hs = handshake_tls(c)` then `match hs:`) before landing, which avoids the
> crash entirely and matches every existing `tls` case's own style — so
> nothing SHIPPED here still hits it. The underlying robustness gap (the gate
> should decline a park-as-match-subject shape, never crash on it) is
> UNFIXED and is recommended as a follow-up gitea issue under gitea #131's
> class (the two other "gate accepts, park-shaped code the emitter can't
> reach" fences already tracked there). **FILED as gitea #156** ("`match
> <parking call>(...)` on a spawned/awaited async callee SEGFAULTS the emitter
> — gate admits, `emit_goto_match_subject` derefs a NULL `cname`"), which is
> the number to cite for it from here on.
>
> **THE §1.5 LISTING STILL DOES NOT COMPILE UNCHANGED, on TWO PRE-EXISTING,
> ALREADY-NAMED fences, neither opened or closed by this slice — confirmed by
> extracting `handle`/`serve` into a probe with a stub `Classifier`/`route`
> and running `--why-not-native`/`tools/parity.sh` over it (never committed;
> `examples/classifier_serve.velo` itself is C19's job):**
> 1. **`handle`'s nested `match`.** `read_request_tls(c)`'s `match` sits
>    inside the `case c:` arm of the outer `match accept_tls(ctx, s):` —
>    **gitea #156** is the filed number (a park call used as a `match`
>    SUBJECT; the crash paragraph above is the same issue's worse half), and
>    **gitea #131** is the class it sits in, "a park inside an if/elif/else
>    or `match` ARM does not lower" (an async sync-call-to-async callee
>    counts as a park here). Declines: `the callee has no plain symbol (it
>    lowers only as a state-machine run_fn)` and `this match scrutinee
>    EXPRESSION does not lower natively` (`codegen_gate.c:1889`/`:5650`).
>    Flattening to the established idiom — bind, then match, at the SAME
>    nesting level, the shape every pin in this slice and in C16 uses —
>    removes it; the dream's own Pythonic nesting is what trips it.
> 2. **`write_response_tls(c, route(m, req))` as a bare call.** **gitea #90
>    HAS LANDED** (`6afa73e4` the struct RESULT, `3fd914f6` the read-only
>    by-ref struct ARGUMENT), so this is no longer "the by-ref crossing is
>    unimplemented" — a plain-struct argument crosses a sync-call-to-async
>    now, on the proof that the callee only READS it. What declines here is
>    `write_response_tls` specifically, because it does not: it FORWARDS its
>    `r` to `serialize_response(r)` rather than reading fields off it, so
>    `param_is_read_only` says no and `call_to_async_ok` answers
>    `sync-call-to-async: the callee uses this struct argument beyond field
>    reads (the VM shares the reference; a spawn deep-copies)`
>    (the decline is `async_call_inputs_alias_free`'s, on the
>    `param_is_read_only` term — cited by PREDICATE NAME rather than by
>    line, because a line number rots). That is a TRUE statement about this
>    callee, not a missing capability: the VM would run the blocked call
>    against the caller's own `Response` while a spawn hands the child a deep
>    copy, and nothing proves those are indistinguishable once the object is
>    passed on.
>    An EXPLICIT `spawn write_response_tls(c, resp) inside d; await` (a plain
>    `spawn`, not sync-call-to-async) is unaffected — confirmed directly — and
>    is the shape this slice's own `tls_http_round_trip` pin uses. `serve`
>    itself (the accept loop, `spawn handle(ctx, conn, m) inside d`) lowers
>    NATIVELY with no declines once `handle` is stubbed out — the fences are
>    entirely `handle`'s, not `serve`'s.
>
> **A THIRD, UNRELATED PRE-EXISTING BUG in the illustrative listing itself
> (not a compiler gap): `serve`'s own signature is `-> int ! TlsError`, but
> its body calls `listener = listen(port)` with no `!` and no `match` —
> `listen` is `Socket ! IoError`, a DIFFERENT error type, so the line as
> written is a type error (`'!' propagates Socket ! IoError, but the
> enclosing task's error set (TlsError) does not include every error it can
> carry` once a `!` is added). Left for C19 to fix when the real file is
> written (map it into a `TlsError` or widen the sum) — noted here because it
> surfaced while building this slice's exit-criterion probe, not from
> reading the text.**
>
> **Pins.** `tests/lang_cases/codegen/`: `tls_http_round_trip` (a real
> HTTP/1.1 POST end to end through `read_request_tls`/`write_response_tls`
> only, never `sock_read`/`sock_write`, an ABSOLUTE `assert_codegen_tls_args_
> value` expectation of `11`) and `tls_http_plaintext_client_gets_value` (a
> plain TCP client with no TLS handshake at all; `read_request_tls`'s own
> internal `handshake_tls` fails and the task answers an `HttpError` VALUE,
> never a fault or a hang — expectation `2`). Both skip visibly without
> OpenSSL/libffi, matching every other `tls` case. Teeth (`tools/
> teeth_run.sh -t test_lang_codegen -r './build/tests/unit/
> test_lang_codegen' src/velo/lang/stdlib/http.velo`): reverting `http.velo`
> alone (the test files stay) turns both new cases red —
> `module 'http' has no 'read_request_tls'` — while the rest of the 1169-case
> suite stays green, 2 Failures exactly the two new cases. `tools/
> parity-asan.sh` over both: clean (`11` / `2`).
>
> **REVIEW FIXES, landed as a second commit on top of the slice.** Four
> findings, and three of them changed behaviour rather than prose:
> 1. **`from tls import ...` in `http.velo` links OpenSSL into every `http`
>    consumer, and that cost is RECORDED rather than worked around (gitea
>    #166).** Measured: `examples/http_hello.velo`, plaintext end to end,
>    went from zero `tls` references in its emitted C and nothing on `velo
>    --link-libs` to 35 references and `-lssl -lcrypto` — because the loader
>    merges a module's WHOLE declaration set, reached or not. The twins stay
>    in `http` (the dream's own spelling; one `Request`/`Response`, either
>    transport), and #166 — reachability pruning of unreached declarations,
>    and per-declaration link attribution — is the root fix. Splitting an
>    `http_tls` module would have put a workaround in the stdlib where the
>    gap is in the loader. Noted in `docs/http-module-notes.md`, in
>    `tls.velo`'s (whose `--link-libs` sentence was also simply WRONG: it
>    said "a program that binds anything here") and in `velo/tls.h`.
>    **#166 HAS SINCE LANDED (DEC-LOAD-1, `docs/loader-pruning-design.md`):**
>    the C backend and both link/include flags are handed only the
>    declarations a program reaches, so `examples/http_hello.velo` is back to
>    zero `tls` references and no link libraries while `examples/
>    tls_echo.velo` still prints both. The twins stayed in `http`, and the
>    cost that justified recording rather than working around is gone.
> 2. **DEC-C17-1 — the handshake drive — WAS UNPINNED, and now is.** Deleting
>    `hs = handshake_tls(c)` from both tasks left the whole suite green,
>    because OpenSSL's `SSL_read_ex`/`SSL_write_ex` drive the handshake
>    implicitly. What the drive changes is WHOSE failure a plaintext peer
>    produces: with it the handshake fails first (a 400), without it the
>    first `read_tls` does (a 500). `tls_http_plaintext_client_gets_value`
>    now asserts `status == 400` instead of accepting any `HttpError`, which
>    also closes a second hole — a `tc` left None by a failed `accept_tls`
>    produced an `HttpError` the old case counted as a pass.
> 3. **The documented 400 "connection closed before a complete request" arm
>    was UNREACHABLE on the TLS path, and needed one bit from the shim.**
>    `read_request_tls`'s empty-chunk arm only ever sees a CLEAN
>    `close_notify`; every other way a peer disappears (a half-written body
>    then `close`, with or without a lingering socket) arrives as an ordinary
>    `TlsError` and took the 500 arm with everything else. `velo/tls.h` gains
>    `velo_tls_last_error_is_peer_close()` — a thread-local bit written by the
>    same step that writes the message, bound as an ordinary `@extern` row
>    (`tls.last_error_is_peer_close`) and read inside that arm. String-matching
>    the detail text from velo was the alternative, and a message is not an
>    interface. MEASURED while building it: **OpenSSL 3 does not report a
>    failing syscall as `SSL_ERROR_SYSCALL` + `errno` the way 1.1 did** — it
>    pushes the errno onto the error queue with the SYSTEM flag and answers
>    `SSL_ERROR_SSL`, so the first version of the predicate (which read
>    `errno` in the `SSL_ERROR_SYSCALL` arm) was false for exactly the case it
>    exists for (`read: error:80000020:system library::Broken pipe`, status
>    500). Pinned at two levels: `tests/unit/test_tls_shim.c`'s
>    `test_tls_peer_close_is_told_apart_from_other_failures` (an abrupt
>    hang-up reads TRUE; an ordinary failure on either side of it reads
>    FALSE, so the bit cannot outlive its failure) and the new codegen-parity
>    case `tls_http_peer_close_is_400` (a real TLS client that promises a
>    five-byte body, sends two, and drops the session with no `close_notify`).
> 4. **`write_response_tls` LOOPS ON THE REMAINDER.** `velo/tls.h`'s
>    `velo_tls_write_step` documents a PARTIAL write as a legal DONE and
>    tells the caller to loop, so a single `write_tls` call would truncate a
>    response on exactly the responses big enough to matter. A step that
>    accepts ZERO bytes of a non-empty remainder fails rather than spinning.
>    **The loop is UNPINNABLE against today's one backend, and the follow-up
>    review measured it** — see the follow-up block below.
>
> **One harness change came with finding 3, and it is a real environment
> divergence rather than test scaffolding**: `tests/unit/test_lang_codegen_*.c`
> now ignores `SIGPIPE`, as `src/velo/main.c` and
> `tests/system/codegen_driver.c` already do. The VM oracle runs IN the
> harness process while the compiled side runs in the driver's, so without it
> the two halves of the differential ran under different dispositions — and
> the new peer-close case took the whole harness down mid-run (exit 13, a
> truncated log, no summary) while its native half answered correctly.

> **C17 FOLLOW-UP REVIEW (SF-A, SF-B) — and the one finding that could NOT be
> resolved as prescribed.**
>
> - **SF-A asked for a codegen-parity case that goes red when
>   `write_response_tls`'s remainder loop is reverted to a single `write_tls`
>   call. No such case can exist while OpenSSL is the only backend, MEASURED.**
>   The shim calls `SSL_write_ex` without `SSL_MODE_ENABLE_PARTIAL_WRITE`, and
>   OpenSSL then reports success only once the WHOLE buffer is written, parking
>   on `WANT_WRITE` until it is — so `write_tls` cannot return a short count,
>   and the loop and a single call are behaviourally identical. Probed
>   directly: one `write_tls` of a 4 MiB body, against a peer that stalls
>   300 ms before draining, answers **4194304 of 4194304**. The prescribed
>   teeth-check was then run anyway on the real case and confirms it (the
>   neutered copy stays GREEN). The loop STAYS — the contract it defends is
>   the SHIM's, not OpenSSL's, and the SChannel arm DEC-CLS-4 names for Windows
>   may answer partially — and it is now documented as unpinned in
>   `write_response_tls`'s own docstring and in the new case's, so it cannot
>   be mistaken for covered. **The case was written anyway**
>   (`tls_http_write_backpressure_loop`) because SF-A's premise was right even
>   though its mechanism was not: every other HTTP case moves tens of bytes, so
>   `write_response_tls` had never been driven across a WRITE-DIRECTION park at
>   all. It pins 4194408 absolutely on both sides — the count
>   `write_response_tls` returns (compared in-program against
>   `len(serialize_response(r))`) and the count the stalled client reads back.
>   **Giving the loop real teeth means setting `SSL_MODE_ENABLE_PARTIAL_WRITE`
>   (plus `SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER`) in the shim** — a change to
>   the TLS write path's behaviour, not a test change, and its own slice.
>   (Done in gitea #172.)
> - **SF-B: the peer-close bit's contract said "on this thread", which is the
>   wrong invariant to hand a velo caller.** A task parks, is re-queued on its
>   home scheduler and can be stolen by another core before it runs, so
>   "nothing else on this thread" does not bound what a TASK may observe.
>   Restated in `velo/tls.h` and `stdlib/tls.velo` as the task-level rule: read
>   it before this task parks again.

**G17 — Engine/Lang: a PARKING TLS read and handshake** *(Engine, Lang, feature —
C16)*. An `@extern` call is synchronous, so a TLS handshake or read that waits
for the peer blocks the whole scheduler thread — unacceptable for a server. This
is an exact mirror of #55 S1's `sock_read`: a VM opcode returning
`VM_OUTCOME_IO_WAIT`, a C-backend `emit_async_tls_read_park` beside
`emit_async_socket_read_park`, and an `EU_FAM_TLS_*` error-union family. It needs
NO new core primitive — `velo_io_wait` already does the waiting.

**G18 — Stdlib: `tls.velo` + `http.read_request_tls`/`write_response_tls`**
*(Stdlib, feature — C17)*. The velo surface over G16/G17: `TlsContext`/`TlsConn`
opaque handles, `server_context`/`accept_tls`/`read`/`write`/`close`, and the two
`http` tasks that let one handler serve either transport.

**Already filed, do not duplicate:** gitea **#107** (a fallible task whose OK
half is a struct cannot cross spawn/await or a sync-call-to-async — the accept
loop declines natively without it; assumed landed before this epic starts),
gitea **#55 S5** (the server driver), gitea **#30** (OpenBLAS — same boundary
widening as G16), gitea **#38** (libcurl — a client-side TLS consumer once G16
lands), gitea **#65** (a package manager — where a fetched corpus would
eventually live).

### What #55's S5 must look like for the dream to compile unchanged

**UPDATE 2026-09-12, S5 SHIPPED:** the three properties below are addressed,
with one recorded DELTA rather than an exact match to this section's original
wording — see `docs/http-server-design.md`'s S5 row and `http.velo`'s own
module docstring's "THE CLASSIFIER DREAM'S SPELLING" section for the full
argument; the short version is under each property.

S5 is specified in `docs/http-server-design.md` as *"accept loop +
per-connection handler task under a `Domain`, single `handle(req) -> Response`
API"*. Three properties this epic needs from it, none of which contradicts that
row:

1. **The handler takes application state.** The dream spawns
   `handle(ctx, conn, model)`. If S5 ships a fixed `handle(req) -> Response`
   signature with no state parameter, a served model has nowhere to live —
   velo has no mutable module-level state (probe `p34`: `const` is the only
   module-level binding, and it is immutable). S5's handler must be
   parameterised over a caller-supplied value, and that value must be allowed
   to carry tensors (G1).
   **ADDRESSED, via a different mechanism than a plain extra parameter**:
   S5's `serve(port, h: Handler, max_conns)` takes a `Handler` — a
   `protocol`, not a bare value — and a handler's application state lives
   in the FIELDS of whichever struct implements it, crossing each
   connection's spawn as an ordinary part of that boundary-copyable
   protocol value. This satisfies the underlying need (state has somewhere
   to live and reaches the handler) without a `model` parameter on `serve`
   itself. **DELTA, recorded rather than silently accepted**: this is NOT
   what the classifier dream's OWN `classifier_serve.velo` listing does —
   that program's `task serve(m: Classifier, port, cert, key)` binds `m`
   as its OWN parameter and passes it straight through to
   `spawn handle(ctx, conn, m) inside d`, never calling `http.serve` at
   all. The dream's shape remains fully supported (it is the same
   accept-loop PATTERN `native_socket_move_accept_loop` already pins,
   written directly against `http`'s primitives) — it simply is not a
   caller of the generic driver this property originally asked S5 to grow
   a parameter on.
2. **Transport-agnostic.** S5's loop should call an injected read/write pair, or
   the epic duplicates the whole loop for TLS. The dream's `read_request_tls`/
   `write_response_tls` are the plaintext pair's exact shape.
   **NOT ADDRESSED, and not S5's to address**: `http.serve`'s accept loop
   is plaintext-only (calls `read_request`/`write_response` inline, not
   through an injected pair), and TLS is still S7/G16-G18, entirely
   unbuilt. Nothing here forecloses adding an injected-transport variant
   once TLS exists; it is simply not part of what S5 shipped. A program
   needing TLS today writes its own accept loop by hand (as (1)'s DELTA
   describes), which is transport-agnostic BY CONSTRUCTION — it calls
   whatever read/write pair it likes.
3. **It lowers natively.** Today the whole shape declines on #107 — with OR
   without `spawn` (probe `p35`). S5 is VM-only until #107 lands.
   **ADDRESSED**: #107 (the struct-ok-half crossing) and #110 (the
   Socket-argument move rule) both landed before S5, and S5's own five
   `tests/lang_cases/codegen/` cases are native == VM
   (`assert_codegen_loaded_pure`) with no VM-only carve-out — the accept
   loop, the per-connection handler, and the `Handler` protocol dispatch
   all lower. `examples/http_hello.velo` emits native C and passes
   codegen parity.

---

## 4. The slice ladder

Ordered by dependency. Each slice is one gap item or a tight group; each names
its pin and its teeth. **Teeth** are always a plant in a scratch copy through
`tools/teeth_run.sh` (caged, stale-binary-checked), never an in-tree stash.
Every slice that widens a crossing or admits a new shape also runs
`tools/parity-asan.sh` over what it newly admits — the #60-slice-3 rule.

| # | Slice | Items | Model | Why |
|---|---|---|---|---|
| C1 | Region-crossing for `Array`/`Tensor` | G1 | **Opus** | New deep-copy machinery across an over-aligned block; the T3 fence is a *whitelist of positions* and its own history records seven that were missed. Highest-risk slice in the epic. |
| C2 | Dynamically shaped `Tensor` above rank 1 | G2 | **Opus** | Descriptor, bounds checks, agreement rule and fusion all key on a static shape today. |
| C3 | Tensor `/` and tensor⊗scalar broadcast | G6 | **Opus** | A new agreement rule plus its interaction with automatic fusion and the numerical guard; `/`'s zero-divisor answer is a semantics decision. |
| C4 | `exp`/`log`/`sigmoid`/`tanh` kernels | G7 | Sonnet | Four exact mirrors of `relu()`: checker arm, VM op, emitter arm, fusion-set row. The pattern is fixed by C3. |
| C5 | `mean()` + axis reductions | G8 | Sonnet (`mean`) / **Opus** (axis) | `mean` is `sum`/count. An axis reduction changes the result RANK, which is a type-level change. |
| C6 | Run-time row views | G9 | **Opus** | A view whose offset is not a compile-time constant touches every place a view's staticness is assumed. |
| C7 | `@grad` VJPs as loops; raise the extent ceiling | G3 | **Opus** | The macro's core walk. The ceiling is a *consequence* of unrolling, not a constant. |
| C8 | `@grad` one out-parameter per tensor parameter | G4 | **Opus** | Contained, but it is the macro's parameter-classification core and its diagnostics. |
| C9 | `@grad` op-set widening (`exp`/`log`/`/`/transpose/broadcast) | G5 | Sonnet | Once C3/C4/C7 land, each is one forward arm + one VJP, mirroring the three that exist. |
| C10 | `@elementwise` with a non-literal count | G10 | Sonnet | One structural check relaxed; the flat views come from the tensor. |
| C11 | `str(float)` round-trip / `repr` | G14 | Sonnet | Small, self-contained, and it must be pinned on BOTH backends byte-for-byte. |
| C12 | Fallible / argv-taking entry task | G15 | Sonnet | Driver-level: the error half is reported and mapped to a status. |
| C13 | `stdlib/model.velo` + `.vtm` | G11 | Sonnet | Ordinary velo once C1/C2 land. |
| C14 | `stdlib/datasets.velo` | G12 | Sonnet | Ordinary velo; the largest pure-velo slice in the epic. |
| C15 | The TLS C shim + boundary capabilities | G16 | **Opus** | New C, a new `@extern` boundary type, and the fd-exposure decision. |
| C16 | The parking TLS read/handshake ops | G17 | **Opus** | A new opcode + a new async emitter arm on both backends — S1's own weight. |
| C17 | `stdlib/tls.velo` + the two `http` TLS tasks | G18 | Sonnet | The velo surface over C15/C16. |
| C18 | `examples/classifier_train.velo` | — | Sonnet | The dream listing predicted this would be unchanged; it was NOT (see "C18 AS LANDED" below — `@grad` needed compile-time literal extents, a bigger gap than any naming delta). CLOSED by gitea #173 (DEC-TM-16) and the file RE-CUT onto §1.4's own shapes; the scalar bias is CLOSED by gitea #174 (DEC-T-BCAST, "C18 RE-CUT, PART 2"); the `n = float(len(x))` residue is CLOSED by gitea #185 (DEC-TM-17, "PART 3"); the last delta, `m = 0.0 - s`, is CLOSED by gitea #186 (DEC-TM-18, "PART 4"); the last six, ordinary naming/API deltas (D-CT1..D-CT6) are CLOSED by gitea #187 (DEC-CLS-7, "C18 CLOSED") — §1.4 IS the file, byte for byte, gated. |
| C19 | `examples/classifier_serve.velo` | — | Sonnet | The dream listing predicted this would be unchanged; it was NOT (see "C19 AS LANDED" below — D-CS5..D-CS8 are new findings, none in the async-lowering lane). D-CS3/D-CS4/D-CS5/D-CS8 CLOSED by gitea #179/#174/#177/#181+#182; the last two, D-CS1/D-CS2, are CLOSED by gitea #187 (DEC-CLS-7, "C19 CLOSED") — §1.5 IS the file, byte for byte, gated. |

**#90 AS LANDED (`6afa73e4`, `3fd914f6`) — C19's serve path has no fences left.**
`http.serve` with a PARKING `Handler` declined on two `call_to_async_ok`
fences that had nothing to do with protocols: a native-struct RESULT
(`-> Response`) and a mutable by-ref ARGUMENT (`req: Request`). gitea #90
lifted both — part 1 admits a boundary-copyable struct result, part 2 admits
a struct argument the callee provably only READS — so the whole accept loop
with a parking handler now LOWERS and runs with the VM's answer (measured
through `tools/parity.sh` and `tools/parity-asan.sh`). See
`docs/http-server-design.md`'s "gitea #90" sections for each fence's argument
and what stays declined (a handler that WRITES through its `Request`, or that
reads a by-reference FIELD of it such as `req.headers`, keeps declining by
name — the residue C19 has to write around, and `req.method`/`req.path`/
`req.body` are all str fields the fence admits).

**#156 / #131 AS LANDED (`f5b8ce83`, `7e300e9c`, review fixes `7bbea6d2`) — C19's `handle` shape.**
§1.5's `handle` writes each park as a `match` SUBJECT (`match accept_tls(ctx,
s):`) and nests the next one inside an arm. Two C-backend gaps stood in the
way and both are now closed:

- **gitea #156** — a parking call as a `match` subject SEGFAULTED the emitter.
  The gate admitted it (a `@native` declaration is body-less, so nothing about
  the DECLARATION says it parks) and `lower_native_expr` then read the registry
  row's `cname`, which is NULL for every parking kind. It now HOISTS: the
  subject temp is filled by `emit_async_tls_park_into`, the same walker a
  `x = <op>(...)` binding goes through, so the two spellings of one program are
  one lowering. Every OTHER expression position (an argument, a `return`, a
  generator's subject) declines BY NAME instead — a parking row has no plain C
  symbol, and only a binding and a `match` subject have a park to hoist into.
- **gitea #131** — a park LOOP nested in a `match`/`if` arm declined
  (`async_branch_ok` had no arm for one, where its Domain-body sibling
  `domain_branch_ok` did). It now lowers, so `serve`'s accept loop under a
  `match listen(port):` and any loop inside `handle`'s arms both reach the C
  backend. The emitter needed NOTHING — established by lifting the fence in a
  throwaway copy and emitting, before any emitter work was designed.

What `handle` still needs beyond these is C17's own surface: `read_request_tls`
is a velo-level task that PARKS, and a sync call to a parking task has no plain
symbol either — so `match read_request_tls(c):` declines by that (older,
separate) rule until C17 lands a shape the C backend can reach.

**#167 AS LANDED (`713c6142`) — that last rule, closed.** `match
read_request_tls(c):` now lowers: a sync call to a PARKING VELO TASK as a
`match` SUBJECT is hoisted exactly as #156's `tls` row is, except that it is
filled by the LET form's own two halves — `lower_native_async_call_root` (the
spawn) and the await park — rather than by the `tls` park walker. The await
park was SPLIT to take a destination lvalue (`emit_async_await_park_into`),
the same way #156 split `emit_async_tls_park_into` out of its statement
wrapper, so the five payload reads (complex-struct / error-union / tuple /
by-ref / scalar), the bool width normalisation and the future recycle stay in
ONE body and the two spellings of one program cannot lower differently. One
predicate, `match_subject_async_call_ok`, names its five readers: both match
gates, the OWNER-SHAPE predicate `stmt_is_async_call_root` (without which the
task minted no nursery and no future pool while the emitter spawned into
both), `collect_spawn_futures` (the synthetic future must be a persisted
member), `native_block_park_count` (+1, the same one the binding contributes
— verified by emitting both spellings and counting resume labels: 4 and 4),
and the subject emitter. `handle`'s §1.5 body now reports **zero declines**
once its last obstacle is removed, and that obstacle is NOT this position's:

- `write_response_tls(c, route(m, req))` is written as a BARE STATEMENT in
  §1.5, and a bare statement call to a parking task has no park to hoist into
  (only a binding and a `match` subject do) — write it as
  `match write_response_tls(c, …):`;
- and then it declines on **#90's by-ref ARGUMENT crossing**: `Response` is a
  native struct the callee uses beyond field reads, so `call_to_async_ok`
  refuses it — *in the binding spelling too*, in the identical words. C19
  needs that fence lifted either way; the subject position inherits the fix
  when it comes.

A **measured** refusal was recorded rather than widened: a DOTTED callee
(`match p.serve(path):`) stays declined. Admitting it works for a plain-int
method and emits UNCOMPILABLE C for a FALLIBLE one — and that defect is
pre-existing and position-independent (the ordinary two-statement
`t = P(1).serve(p)` / `match t:` over a `-> int ! IoError` METHOD produces the
identical implicit-`velo_cgproto_copy` exit-4 C today, with nothing from #167
involved). Admitting the callee here would have turned
`test_codegen_async_method_declines`' socket-park source — which declines only
because it happens to be written as a `match` subject — from a green pin into
broken C. **Worth its own issue**: the binding form's fallible-method
sync-call-to-async lowering, with the dotted-callee widening riding on it.

**#169 AS LANDED (`59a371c0`) — the bare-statement position, closed.**
`write_response_tls(c, route(m, req))`, written directly as §1.5's own BARE
STATEMENT rather than `match write_response_tls(...):`, now lowers too: a
sync call to a PARKING velo task as a DISCARDED `EXPR_STMT` is hoisted the
same way #167 hoists a `match` subject, filled by the identical two halves
(`lower_native_async_call_root` + `emit_async_await_park_into`), through the
SAME `hoisted_async_call_ok` predicate #167's `match_subject_async_call_ok`
was renamed and broadened into (one shape test now serving both positions,
rather than a second copy of it). The ONE difference this position adds: a
`-> None` callee is admitted HERE ONLY, since there is no destination — no
binding, no `match` capture — for a void result to fill; `async_callee_
fences_ok` grew one `allow_void` parameter, threaded from the EXPR_STMT
caller alone, so the binding and the `match` subject keep declining a
`-> None` callee exactly as before. The VM's own rule for what a
DISCARDED result means was read from `compiler.c` rather than assumed:
`VELO_AST_EXPR_STMT` compiles the expression and emits a bare `POP`, no
inspection at all — so a discarded `T ! E` drops its error half completely
unexamined, on both backends, and native's discard mirrors that by never
reading `.velo__is_err` either (a `-> None` callee's future carries no
payload at all and takes the identical GIR1 bare-complex-None discard
path, `emit_async_await_park_discard`; every other admitted result is read
into an anonymous, unused temp and `(void)`-cast). Every fence the binding
and the subject already carry is inherited verbatim: a mutable-by-reference
argument the callee uses beyond field reads still declines, and a DOTTED
callee still declines for the SAME measured reason #167 names (the binding
form's own fallible-method lowering has to be fixed first — still worth its
own issue, unwidened by this slice either).

**#171 AS LANDED (`5f47bfc1`) — the "worth its own issue" from #167/#169,
closed.** The root cause was in `program_needs_proto_copy`: it asked every
top-level TASK whether ITS OWN boundary crossing (a fallible result, a
cgproto param/return) needed `velo_cgproto_copy`'s definition emitted, but
never asked the identical question of a struct/enum METHOD — so the
ordinary two-statement binding `t = P(1).serve(p)` / `match t:` over a
`-> int ! IoError` METHOD emitted an implicit `velo_cgproto_copy`
declaration and a `velo_cgproto` assigned from an `int`: uncompilable C,
never a decline, exactly the exit-4 class `--emit-c`'s "exits 0 on C that
does not compile" gap lets through. The fix is a named predicate
(`task_boundary_needs_proto_copy`) extracted from the top-level-task arm and
called for BOTH a top-level task and each struct/enum method the spawn
graph marks reachable and child-shaped — the same reachability/child-shape
questions the free-task arm already asked, now asked of a method too. With
the root fixed, `hoisted_async_call_ok` was re-widened to a DOTTED callee
(the refusal #167/#169 each recorded, by name, as measured rather than
structural): `match p.serve(path):` and a bare discarded `p.serve(path)`
both admit a fallible method now, on the identical terms an `IDENT` callee
always had (the synthetic future temp keys on the `ATTR` node's method
name exactly as it keys on an `IDENT`'s). `native_match_subject_method_
declines` and `native_expr_stmt_dotted_declines` are RETARGETED to
positive, absolute-valued pins (`native_match_subject_method_admitted` /
`native_expr_stmt_dotted_method_admitted`, plus a FALLIBLE sibling of each);
`test_codegen_async_method_declines`' socket-park case — the one #167's own
note named as what a careless widening would have broken — is RESHAPED to
call its parking method from a `return` (a position no hoist covers, so it
still declines by the SAME #46 containment the other five cases in that
array pin), rather than removed, so the containment stays covered by the
exact array it always lived in. The receiver fence (`self` used beyond
field reads) and the by-ref-argument fence (#90's crossing, `write_response_
tls`'s own remaining decline just below) are both UNCHANGED — #171 widened
only the shape test that named a dotted callee out on sight, never the
per-callee admission rules underneath it.

`handle`'s §1.5 body reported **one decline** at this slice's base (ZERO since #155 landed — see its note below), and it was the one #167's
own note already named as the remaining obstacle: `write_response_tls`
itself FORWARDS its `Response` argument to `serialize_response` rather than
only reading its fields, so `call_to_async_ok`'s by-ref-ARGUMENT read-only
proof refuses the CALLEE — not the position. `--why-not-native` over §1.5's
`handle` (a stubbed `Classifier`/`route`, master's real `http.velo`) traces
exactly that and nothing else:

```
decline: write_response_tls@<line>: sync-call-to-async: the callee uses this
  struct argument beyond field reads (the VM shares the reference; a spawn
  deep-copies)
decline: handle@<line>: the callee has no plain symbol (it lowers only as a
  state-machine run_fn)
```

Pins: seven `assert_codegen_value` cases with absolute expectations (the
error half AND the ok half of a fallible callee both discarded across three
sequential calls, a `-> None` callee, a Domain body, a 3-iteration loop with
a real park discarded each time, nested in a `match` arm, a read-only by-ref
struct argument, two discarded calls in sequence), plus two
`assert_codegen_declines` pins (a dotted/method callee; a mutable by-ref
List argument). Teeth: reverting the four sources to HEAD turns exactly
those nine cases red and `tools/parity.sh` back to exit 3 on each admitted
shape. Verified: `tools/parity.sh` and `tools/parity-asan.sh` green on all
seven admitted shapes (ASan clean); the two refusals at exit 3; full
`tools/verify.sh` ladder green.

**#170 AS LANDED (`d631d6a9`) — the read-only proof made TRANSITIVE, and §1.5's
`handle` STILL reports the same one decline, for a reason this slice found
rather than closed.** `param_is_read_only` gained a second carve-out: `<name>`
forwarded BARE and POSITIONALLY to a plain (non-async, non-generic-original,
real-bodied) task whose own corresponding parameter is — recursively, cycle-
guarded and depth-capped — itself read-only counts as a READ, so passing a
struct argument ON to another ordinary sync callee is no longer a
disqualifying bare-name mention by itself. A `mut`-declared forwarded-to
parameter still refuses (the declaration is the promise, whether or not the
body acts on it), and a keyword argument / omitted default / method or
protocol-dispatched callee / parking callee all still refuse, unchanged.

**`write_response_tls` still declines, and `--why-not-native` over the SAME
flattened `handle`/`serve` probe (stubbed `Classifier`/`route`, master's real
`http.velo`) traces the identical one line, before and after this slice:**

```
decline: write_response_tls@<line>: sync-call-to-async: the callee uses this
  struct argument beyond field reads, or passes it to a callee that does (the
  VM shares the reference; a spawn deep-copies)
```

The reason is NOT that the forwarding carve-out failed to reach
`serialize_response(r)` — it does reach it, resolving the real declaration
and recursing into its body exactly as designed. The reason is that
`serialize_response`'s OWN body does not stop at scalar/str field reads:
`for h in r.headers:` reads `r.headers`, a `List[Header]` field, DIRECTLY —
the SAME pre-existing by-ref-field residue `docs/http-server-design.md`
already names for `Handler`/`req.headers`
(`native_http_serve_handler_byref_field_declines`), confirmed by constructing
the minimal case directly: a struct argument forwarded bare to a callee whose
ENTIRE body is `len(b.items)` over a `List` field — no loop, no forward
beyond that one read — already declines on an unmodified tree, independent
of this slice. **This was checked BEFORE writing any code**, per the
fence-lift-first discipline: a throwaway probe reproduced the exact decline
this slice was asked to close, traced it to `serialize_response`'s
`r.headers` read rather than to the forwarding rule, and confirmed no
version of the bare-name carve-out this issue scopes (`Keep the name-based
walk... not #155's alias analysis`) can close it — widening `serialize_
response` needs an ALIAS analysis over the loop (does a `Header` reference
ever escape, get stored, or get mutated through?), not a wider set of
admitted call shapes.

**What DID move:** the abstract claim "passing a struct argument on to
another callee always declines" is no longer true. A helper narrowed to the
fields that already admit — `status_line(r)` touching only
`r.status`/`r.reason` — forwards cleanly through an async caller and lowers,
agreeing with the VM (ASan-clean) on the exact mutate-after-call divergence
this whole family exists to refuse
(`native_sync_call_struct_arg_forward_http_response_admitted`,
`tests/lang_cases/codegen/`, over the real `http.Response` type). Pins:
thirteen more `tests/lang_cases/codegen/` cases
(`native_sync_call_struct_arg_forward_*`) covering every admitted and
declined shape the issue's sweep names (a two-level read-only chain, a
two-level chain that writes, a `mut` forwarded-to parameter with a read-only
body, storing into a List, returning the argument, forwarding to a parking
callee, forwarding a by-ref FIELD rather than the whole struct, a keyword
argument, a default parameter supplied in full, a generic callee resolved
through its monomorphized clone, a self-recursive callee proving the cycle
guard, a method callee) plus the real-`Response` case above. `tools/
parity.sh`/`tools/parity-asan.sh` clean (exit 0) on every admitted shape,
exit 3 on every declined one; full `tools/verify.sh` ladder green. Teeth:
reverting `codegen.c` to HEAD turns every `_admitted` pin's native side back
to a decline (exit 3), the pre-existing #90 part 2 pins untouched. See
`docs/http-server-design.md`'s own "gitea #170 AS LANDED" note for the full
argument and `docs/lang/README.md`'s sync-call-to-async section for the
user-facing rule.

**#155 AS LANDED (`2783a1d8` + review fix `a0648b4b`) — the by-ref FIELD read-only proof, and §1.5's
`handle` now reports ZERO declines.** `node_uses_binding_beyond_reads`
gained a THIRD carve-out, alongside the scalar/str-field read (pre-existing)
and the #170 bare-forward: a by-ref `List` FIELD (`<name>.<field>`, or a
forwarded field, or a plain container parameter one forwarding hop down)
counts as a read when the enclosing loop's BODY makes no other mention of
the ORIGINAL binding (`<name>`) AND every use of the loop variable it binds
is itself one of iteration (`for x in <field>:`, admitted for a scalar/str
element once that sibling check clears, or recursively through the same
rule for a struct element), `len(<field>)`,
indexing (`<field>[i]`, admitted for a scalar/str element or one more
scalar/str field read for a struct element), or a further bare forward of
the field to another callee's own read-only container parameter. This is
exactly the shape #170's note above predicted would be needed: an ALIAS
analysis over `for h in r.headers:`, not a wider set of admitted CALL
shapes — implemented narrowly (name-based, not a full alias analysis) by
recognising the FOR/`len()`/INDEX syntactic positions a by-ref field or a
loop variable derived from one can occupy, rather than by tracking
aliasing in general.

**`write_response_tls`/`serialize_response` now ADMIT, and `--why-not-native`
over the SAME flattened `handle`/`serve` probe (stubbed `Classifier`/
`route`, master's real `http.velo`) traces ZERO declines** — the one line
#170's note quoted is gone. `serialize_response`'s `for h in r.headers:`
reads only `h.name`/`h.value` (both `str`), so the loop variable's every use
is itself read-only; composed with #170's bare-forward carve-out
(`write_response_tls` forwards `r` bare to `serialize_response`),
`param_is_read_only` is satisfied end-to-end. Confirmed on the REAL
end-to-end path, not only the flattened probe: `tls_http_round_trip`
(`tests/lang_cases/codegen/`) drives a genuine loopback TLS handshake
(`tests/fixtures/tls/localhost.{cert,key}.pem`) through
`http.read_request_tls`/`write_response_tls`; `write_response_tls` used to
be reached only through an explicit `spawn ... inside d; await`, and now
lowers as a BARE call, with `tools/parity.sh`/`tools/parity-asan.sh` both
reporting clean agreement (`'11'`, real TLS, both backends) on the exact
same case.

**What did NOT move:** #155 admits READING a by-ref field; WRITING through
one (`.append()`, an index-write) still declines by the pre-existing
ASSIGN-target and plain-ATTR rules, unchanged
(`native_http_serve_handler_byref_field_writes_declines`). A `Dict`/`Set`
by-ref field admits only `len()`; a `Tensor` (`Array`) field admits neither
`len()` nor iteration/index — both refused BY NAME as outside what this
name-based proof reasons about (dict/set iteration order, Tensor view/accel
state), not as unbuilt work. A container ARGUMENT passed directly (not as a
struct's field) is UNCHANGED and still declines — item 2 of this issue's own
scope, the one thing #155 explicitly left for later.

**#155 REVIEW FIX (a follow-up commit on the same issue) — the FOR arm's
first landing checked the loop VARIABLE's uses but not a SIBLING use of
the ORIGINAL binding.** `for it in rec.items: mutate(rec)` — where the
loop's own container shape and `it`'s uses were both fine — used to admit
regardless of the `mutate(rec)` call sitting right next to the iteration,
a confirmed VM/native DIVERGENCE. `serialize_response`'s own loop stays
admitted because its body genuinely makes no other mention of `r` besides
`r.headers` itself (verified directly: `--why-not-native` over the same
flattened `handle`/`serve` probe still traces ZERO declines after this
fix), so nothing about the landed shape moved — the fix is a stricter
PROOF of the same admitted cases, not a narrower admitted set. See
`src/velo/lang/codegen.c`'s `node_uses_binding_beyond_reads` FOR arm for
the corrected rule.

Pins: `native_http_serve_handler_byref_field_admitted` (RETARGETED from
`_declines`) plus a new `_writes_declines` sibling;
`native_sync_call_struct_arg_forward_field_list_admitted` (RETARGETED from
`_declines`); eleven new `tests/lang_cases/codegen/` cases prefixed
`native_sync_call_struct_arg_field_*` sweeping iteration/`len`/index/nested-
field/forward admissions and loop-var-escape/alias/append/parking-element/
Tensor declines; `tls_http_round_trip`'s bare-call retargeting; and a
`test_codegen_async_method_receiver_byref_field_len_admitted` unit row moved
OUT of the pre-existing decline table (`len(self.xs)` used to be the one row
only this fence's by-ref-read term declined). `tools/parity.sh`/`tools/
parity-asan.sh` clean (exit 0) on every admitted shape, exit 3 on every
declined one; full `tools/verify.sh` ladder green. Teeth: reverting
`codegen.c` to HEAD while keeping every new/retargeted test turned exactly
9 tests red — every new/retargeted admitted pin and no others. See
`docs/http-server-design.md`'s own "gitea #155 AS LANDED" note for the full
argument and `docs/lang/README.md`'s sync-call-to-async section for the
user-facing rule.

**Item 2 of this issue remains open:** a container ARGUMENT (not a struct
field) passed directly to a sync-called async task still declines
unconditionally — the read-only proof has no name-shaped position for a
BARE container parameter to occupy. Filed as its own follow-up, not
attempted here (this slice's scope was the FIELD form only).

**External dependencies, not slices of this epic:** gitea #107 (assumed landed
before C1) and gitea #55 S5 (needed before C19; see §3's three properties).

**C18 AS LANDED (`6ff3ccc3`, INTERIM) — `examples/classifier_train.velo`, NOT byte-for-
byte, and the reason recorded rather than absorbed.** The exit criterion
("the §1 listings compile unchanged") is NOT met for this file, and the gap
that stops it is bigger than every naming/API delta the earlier slices
(`model.velo`'s D-M*, `datasets.velo`'s D-DS*) already carry: **`@grad`
requires EVERY Tensor parameter -- tracked or held constant -- to have
compile-time LITERAL extents**, probed directly against this tree on the
dream's own signature:

```
'x' has a run-time shape (gitea #113 lifts this)
```

This is independent of gitea #112/C2's dynamic-RANK work (an ORDINARY
tensor op already accepts a run-time shape, proven throughout
`datasets.velo`) -- it is `@grad`'s OWN macro, whose reverse-sweep VJPs are
emitted as C `for` loops bounded by the shape's own extents
(`docs/tensor-macro-design.md` §9's own residue: "`_AgShape.dims` being a
`List[int]`... together with the matmul result shape the macro
manufactures from it"). Since a fitted vocabulary's width and a train/test
split's row count are both genuinely RUN-TIME values, `logistic_loss`/
`mlp_loss` as the dream writes them cannot be called at all. FIXING this
(loop bounds that can be a run-time value, not only a literal) is real
macro/codegen work matching the scale of C7's own extent-ceiling removal
(Opus-sized by this epic's own estimate for the sibling shape-literal
work) -- out of scope for a Sonnet slice, and named here as the follow-up
against gitea #113 rather than attempted.

A second, narrower consequence of the SAME macro rule: the dream's
`b: Tensor[F32]` bias, added by row-broadcast (`zb = z + b`), also does
not compile -- probed directly:

```
elementwise arithmetic needs the same shape on both sides;
Tensor[F32, [4, 1]] and Tensor[F32, [1, 1]] disagree on axis 0
```

docs/tensor-design.md's own "Row/column broadcasting is OUT" ruling
(G6/C3), reached here independently of the extent-literal gap above.
**(SUPERSEDED: gitea #174's DEC-T-BCAST admits exactly this shape — see
"C18 RE-CUT, PART 2" above. The paragraph records what was true when C18
shipped.)** This
one was already anticipated: the epic's own C9 oracle cases
(`tests/lang_cases/codegen/`'s `grad_logreg_sigmoid_logloss_64x32_fd`
and `grad_mlp_tanh_hidden_fd`, both captioned "THE DREAM'S OWN SHAPE") had
already substituted a plain scalar `float` bias for the dream's `Tensor`
one. `examples/classifier_train.velo` follows that exact, already-proven
precedent.

**What shipped instead, and it is real, working, parity-clean code, not a
stub:** the file trains a `@grad`-differentiated logistic regression (and,
behind `--hidden`, a one-hidden-layer MLP) by mini-batch SGD over three
fixed compile-time constants -- `VOCAB_CAP = 256` (the vendored sample's
own fitted vocabulary is 207 terms), `BATCH = 32`, `HIDDEN_CAP = 32` (the
last two matching the exact extents the C9 oracle cases already use for
"the classifier's own shape") -- with the fitted feature matrix
zero-padded into `VOCAB_CAP` columns and each step's mini-batch drawn by a
seeded `Random`. Both backends produce a BIT-IDENTICAL transcript (proven
via `tools/parity.sh`, and `tools/parity-asan.sh` clean on both the
logistic-regression and MLP paths); the file emits native C
(`tools/count_native.sh`: 199/199) and runs in well under a second on
either backend (measured on the 32-thread desktop -- see the timing
paragraph below; the 4-core travel box was not re-measured for this
slice). Nine deltas are recorded in the file's own header (D-CT1..D-CT9);
the load-bearing one (D-CT7) is the gap above, D-CT8/D-CT9 are its direct
fallout (a literal-shaped/dynamic-shaped copy boundary between
`Classifier`'s own storage and `@grad`'s requirement; no `predict(m:
Classifier, ...)` helper, since it would hit the identical row-broadcast
refusal `logistic_loss`'s own `b` did).

Two genuine stdlib gaps were found and fixed AT THE ROOT while writing this
file, both small, both proven parity-clean and ASan-clean on their own:
`argparse.velo` had no float option kind (`Kind.FLOAT`/`opt_float`/
`Args.get_float`/`_to_float`, mirroring `opt_int`/`get_int`/`_to_int`
exactly; docs/lang/naming.md R46) and `model.velo` had no seeded
`Classifier` constructor (`init_model`, SplitMix64-seeded and bit-identical
on both backends; docs/lang/naming.md R47).

Pins: the codegen-parity case `classifier_logistic_step_exact`
(`tests/lang_cases/codegen/` -- one SGD step of `logistic_loss` at a
small `[4, 1]`/`[4, 4]` literal shape, the analytic gradient cross-checked
against a central difference, the post-step weight checked bit-exact
against an independently-computed, single-narrowing-at-store tensor);
the system row `lang_example_classifier_train`
(`tests/system/run_tests.py`) asserting the EXACT transcript byte for byte
on the vendored sample at `--seed 7`; a dedicated `VELO_PARITY_ARGS`
codegen-parity check (`tests/system/run_tests.py`, beside the shared
`argline_cases` loop -- a corpus PATH argument needs its own env, not the
loop's shared `"alpha beta"`); wired into `tools/count_native.sh`'s glob
automatically (every `examples/*.velo`). Teeth: perturbing
`model.velo`'s seeded weight-init SCALE (`0.2` -> `0.4`, in a
`tools/scratch_copy.sh` copy) changed every loss line and turned
`lang_example_classifier_train` red:

```
$ tools/scratch_copy.sh -p c18-teeth -q   # copy, then hand-edit model.velo
$ sed -i 's/(rng.random() - 0.5) \* 0.2/(rng.random() - 0.5) * 0.4/' \
      src/velo/lang/stdlib/model.velo
$ cmake -B build -DCMAKE_BUILD_TYPE=Debug && cmake --build build -j16 --target velo
$ python3 -c "import sys; sys.path.insert(0,'tests/system'); import run_tests; \
      run_tests.run_classifier_train_test('build/src/velo')"
❌ lang_example_classifier_train
   --- diff ---
-epoch 0: loss = 0.689055
+epoch 0: loss = 0.688818
   [... every loss line changed ...]
```

**Timings (32-thread desktop, one measurement each -- the design round's
own §6 residue note asked for this at C18):** VM (`--quiet`) 0.71 s wall
clock (200 epochs, logistic regression); native (compiled, `-O2`, linked
against the tree's own libs) 0.016 s. Both are far inside the whole
`system_tests` ctest case's 900 s ceiling and inside `tools/parity.sh`'s
own 180 s per-fixture timeout with room to spare -- this program does not
need the "if it exceeds ~60 s, say so" caveat the task brief raised. The
watchdog logs one cooperative-slice overrun on the VM side (the training
loop is one long computation with no yield point inside it, ~0.6-1.8 s
depending on the run) -- informational only (detection, not preemption;
see CLAUDE.md's scheduler note), and it never affects the exact-transcript
pin since the system test compares stdout only.

`examples/classifier_serve.velo` (C19) is unaffected by any of this: it
needs its own by-ref/struct-crossing residue from #90 and gitea #55 S5,
already tracked separately.

**C18 RE-CUT (`9b1f7759`) — the extent gap is CLOSED (gitea #173, DEC-TM-16);
what remains is the BIAS alone (gitea #174).** Everything the "AS LANDED"
note above records as INTERIM is now history, and the exit criterion moved
from "not met, by a wide margin" to "one named delta short". `@grad` takes
run-time tensor extents: a parameter's RANK is still static, and each extent
is either a literal or `_`, read at run time off the argument
(`len(v)` / `len(v[0])`). The diagnostic the note quotes is gone.

So `examples/classifier_train.velo` is re-cut onto §1.4's own shapes, and
every workaround D-CT7/D-CT8/D-CT9 described goes with the fence:

- **`VOCAB_CAP = 256` and the zero-padding are GONE.** The fitted feature
  matrix goes into `@grad` at its own `[n, d]` shape, and the `DataError`
  that used to refuse a corpus whose vocabulary exceeded the cap is gone
  with it — a corpus of any size now runs.
- **`BATCH = 32` and the seeded mini-batch draw are GONE.** Training is
  plain FULL-BATCH gradient descent over the real training split, which is
  the loop shape §1.4 itself writes. The `random` import goes with it (the
  split's own seed is unchanged), and the loss now falls monotonically
  rather than wandering the way a 32-row draw made it.

**C18 RE-CUT, PART 2 — the BIAS is closed too (gitea #174, DEC-T-BCAST; master `1b12299b` + review nits `89eaf156`).**
D-CT8 and D-CT9 are gone, and with them the last delta between
`examples/classifier_train.velo` and §1.4's listing that is not an ordinary
naming/API one. Singleton-axis broadcasting admits an operand axis of extent
exactly 1, so `zb = z + b` with `b` a `[1, 1]` and `h1 = h0 + b1` with `b1` a
`[1, hidden]` are ordinary statements; both losses take §1.4's own
`b: Tensor[F32]` parameters, and because a Tensor parameter IS differentiated
(DEC-TM-14) the bias is TRAINED rather than frozen at its initial zero — each
carries a `gb`/`gb1`/`gb2` out-parameter and its own descent step. `predict(m:
Classifier, x)` is written, verbatim from the listing, and shared with
`examples/classifier_serve.velo` (whose D-CS4 closes on the same change);
`accuracy` takes a whole `Classifier` again and the weight/bias-taking
`accuracy`/`accuracy_mlp` pair is gone. `model.Classifier.b1`/`b2` moved to
`Tensor[F32]` `[1, cols]` rows (that module's **D-M2**, closed) — the `.vtm`
FORMAT is unchanged, deliberately: a bias serializes as a RUN of numbers,
which is what its rank-1 section already was, so a model file written before
#174 still loads (`save` hands `save_array` the row view `m.b1[0]`; `load`
widens the run back with `_as_row`).

The transcript moved again, and again the move is the evidence rather than a
cost — a trained bias is a different optimizer trajectory:

```
epoch 0: loss = 0.700952        epoch 100: loss = 0.075381
epoch 20: loss = 0.203670       epoch 120: loss = 0.065521
epoch 40: loss = 0.140836       epoch 140: loss = 0.058013
epoch 60: loss = 0.108745       epoch 160: loss = 0.052101
epoch 80: loss = 0.088923       epoch 180: loss = 0.047322
vocabulary: 207 terms
train accuracy = 0.9958         test accuracy  = 1.0000
```

`epoch 0` is IDENTICAL, because the bias is still zero when the first loss is
computed; every later epoch differs and the accuracy lines do not. The served
answers moved with the model (`classifier_serve_*_spam` 0.9524 -> 0.9536,
`_ham` 0.0460 -> 0.0417 — both further from the 0.5 boundary, labels
unchanged). A run that reproduced the OLD numbers would mean the bias
gradient never reached the descent step.
- **`HIDDEN_CAP = 32` is GONE.** `--hidden N` means N.
- **The literal-shaped local copies are GONE** (`_copy_w_in`/`_copy_w_out`,
  `_copy_w1_*`, `_copy_w2_*`, `_pad_cols`, `_sample_batch` — six tasks).
  `Classifier.w1`/`w2` are `Tensor[F32]` and go straight into the
  differentiated loss; the trained weight goes back with an ordinary field
  assignment.
- **D-CT8 is now the BIAS delta** (renumbered; the old D-CT8 crossing no
  longer exists) — **CLOSED IN TURN by gitea #174, see "C18 RE-CUT, PART 2"
  above; what follows records what was true at the #173 re-cut** —
  `b`/`b1`/`b2` were plain `float`s rather than the dream's
  `b: Tensor[F32]`, because row/column broadcasting is a separate ruling
  (docs/tensor-design.md, filed as **gitea #174**). A scalar parameter is
  never differentiated (DEC-TM-14), so the bias stays at its initial 0.0 for
  the whole run — a real, visible mathematical simplification, named in the
  file's own header rather than absorbed. **D-CT9** (no `predict(m:
  Classifier, ...)`) now follows from that one alone.

The transcript moved, and the move is the evidence rather than a cost —
full-batch GD is a different optimizer from seeded mini-batch SGD:

```
epoch 0: loss = 0.700952        epoch 100: loss = 0.073889
epoch 20: loss = 0.208209       epoch 120: loss = 0.064201
epoch 40: loss = 0.139784       epoch 140: loss = 0.056838
epoch 60: loss = 0.107034       epoch 160: loss = 0.051044
epoch 80: loss = 0.087259       epoch 180: loss = 0.046361
vocabulary: 207 terms
train accuracy = 0.9958         test accuracy  = 1.0000
```

Accuracy is unchanged (0.9958 / 1.0000). `tools/parity.sh` and
`tools/parity-asan.sh` are clean on the re-cut file,
`tools/count_native.sh` still reads 199/199, and the VM run is 0.28 s wall
clock (down from 0.71 s — one full-batch step per epoch over 239 rows costs
less than the old 200 padded 32x256 draws). The exact-transcript row's own
teeth were re-proven against the new numbers: the model's seeded init scale
perturbed `0.2` -> `0.25` in a `tools/scratch_copy.sh` copy moves every
loss line (`0.700952` -> `0.703836`, and so on down).

`examples/classifier_serve.velo` (C19) inherits the simplification: it needs
the #174 bias crossing, and no literal-extent boundary at all.

**C18 RE-CUT, PART 3 — the last D-CT7 residue is CLOSED (gitea #185,
DEC-TM-17; master `1920cff8`).** `n` was still a caller-computed `n: float`
parameter after PART 2 (D-CT10, `examples/classifier_train.velo`'s own
header) — `@grad`'s body classifier admitted only its named three-address
OPERATION forms, so `n = float(len(x))` (a plain, non-kernel CALL) fell to
the shared "may not call another task or method" catch-all, probed
directly on section 1.4's own line. `@grad` now admits a
NON-DIFFERENTIABLE scalar CALL as a constant-producing body statement for
the explicit set `len`/`float`/`int`, nested arbitrarily deep
(`docs/tensor-macro-design.md` section 15) — reading a tracked tensor's
own SHAPE through `len()` is not a differentiable use of it, so there is
no gradient contribution the macro could ever drop by treating the result
as a constant. `logistic_loss`/`mlp_loss` are re-cut onto section 1.4's
own `n = float(len(x))` / `loss = m / n`, `run` no longer threads
`n_train`/`nf` through the training loop, and both `_grad` call sites drop
the trailing argument. **The exact transcript
(`lang_example_classifier_train`) is UNCHANGED, byte for byte** — proven
directly (`tools/parity.sh` clean; the VM run reproduces the identical
`epoch 0: loss = 0.700952` ... `saved <path>` / `0` transcript PART 2
pins above) — because the arithmetic `n` participates in is identical
either way; only HOW its value reaches the body moved.

**One residual delta was FOUND while re-cutting, not closed by this
slice, and named rather than silently absorbed (D-CT11).** Section 1.4
also writes `m = 0.0 - s` — a bare float literal combined with a plain
SCALAR body-local, neither operand a tracked Tensor — and that exact line
is refused independently of the `n` gap above (`_ag_classify_rhs`'s
Binary arm has an admitted arm for "literal `OP` tensor" and for "Ident
`OP` Ident" scalar arithmetic, but none for "literal `OP` scalar Ident").
The file keeps its pre-existing `zero: float = 0.0` workaround (`m = zero
- s`) for this reason; DEC-TM-17's admitted set is CALLS, not this
binary-operand shape, so this is a separate, still-open gap rather than
folded into #185. What remains between `classifier_train.velo` and
section 1.4's own listing is therefore the six ordinary naming/API deltas
(D-CT1..D-CT6) plus this one small arithmetic delta (D-CT11) — no other
gap.

**C18 RE-CUT, PART 4 — D-CT11 is CLOSED too (gitea #186, DEC-TM-18;
master `40261f39`).** `@grad` now admits a scalar body-local combined with a
bare LITERAL, in either order, for `+ - * /` — sharing the ordinary
scalar chain-rule adjoint code the pre-existing "two bare Idents" arm
already had (`_ag_operand_val`, for the two ops — `mul`/`div` — whose own
contribution reads the OTHER operand's VALUE rather than only its name).
`logistic_loss`/`mlp_loss` are re-cut onto section 1.4's own `m = 0.0 -
s`, and the `zero: float = 0.0` workaround local is GONE. **The exact
transcript (`lang_example_classifier_train`) is UNCHANGED, byte for
byte** — proven directly (`tools/parity.sh` clean; the VM run reproduces
the identical PART 2 transcript above) — because the arithmetic `m`
participates in is identical either way; only whether the literal `0.0`
is spelled through a named local or written inline moved.
D-CT7/D-CT8/D-CT9/D-CT10/D-CT11 are now ALL closed (gitea #173, #174,
#185, #186), so what remains between `classifier_train.velo` and section
1.4's own listing is ONLY the six ordinary naming/API-surface deltas
(D-CT1..D-CT6) — no other gap. See `docs/tensor-macro-design.md` section
16 for the full mechanism, pins, and teeth.

**C18 CLOSED (gitea #187, DEC-CLS-7; master `7998d9cb`) — D-CT1..D-CT6 are gone
too, and section 1.4 above IS `examples/classifier_train.velo`, byte for
byte, gated by `classifier_examples_match_listings`
(`tools/check_listing_match.sh`).** The argparse hybrid (`parser`, bare
option names, an optional trailing `short`) closed D-CT1; re-cutting the
file onto the listing's own body closed the rest (D-CT2's positional
spelling, D-CT3's `index_of`, D-CT4's `init_model`, D-CT5's dropped
`from sys import args`, D-CT6's error-set widening) without changing any
of their underlying behaviour — every one was already how the real file
read, just not how the listing above it did. The exact-transcript row
(`lang_example_classifier_train`) is unaffected: same corpus, same seed,
same weights, same accuracy.

**C19 AS LANDED (`ac8ce4c0`, INTERIM) — `examples/classifier_serve.velo`, NOT
byte-for-byte, eight named deltas (D-CS1..D-CS8). The exit criterion ("the §1
listings compile unchanged", §4 below) is NOT met for this file — exactly as
C18's note says of `classifier_train.velo` — and the blockers are filed:
gitea #174 (the bias broadcast, DEC-T-BCAST — LANDED `1b12299b`), #177 (the conditional
expression), #178 (a sync call to a Domain-opening callee), #179
(`Classifier.vocab` is a bare `List[str]`, not a `Vocab` — D-CS3). What the
interim DOES establish: the program compiles with named deltas, lowers
natively on both backends, and is curl-able end to end.**

**gitea #179 CLOSED (`5658e93e` + nits `9436e292`) — D-CS3 is gone.** `Classifier.vocab` is now
a real `datasets.Vocab`; `classify` calls `m.vocab.transform([text])`
directly, the dream's own §1.5 spelling, and the locally re-implemented
`vectorize`/`_vocab_index` are deleted. The served answers
(`{"label":"spam","score":0.9524}` / `{"label":"ham","score":0.0460}`) and
`lang_example_classifier_serve` are UNCHANGED — the counting rule is the
same rule, only its second copy is gone — and the codegen-parity case's own
mirror (`classifier_serve_round_trip`) picked up the identical fix so it
does not keep pinning a shape the real file no longer has. The exit
criterion is STILL not met: #174/#177/#178 remain open, each independent of
this one. **(#174 has since LANDED — DEC-T-BCAST; D-CS4 is CLOSED and
`predict` below is §1.5's own spelling. The paragraph is left as written
because it records what was true when C19 shipped; the served scores it
quotes moved with the retrained model, to 0.9536 / 0.0417.)** Applying
#174's own then-shipped workaround
(D-CS4, `predict` reads `m.b1[0]`/`m.b2[0]` out to a scalar rather than
row-broadcasting `Tensor` biases) and the ordinary naming/API-surface deltas
`classifier_train.velo` already carries copies of (D-CS1/D-CS2, argparse's
real surface and `tls.close_conn`) got the file to type-check, but three
NEW findings surfaced building this slice, none of them absorbed silently:

- **D-CS5 — no ternary conditional expression.** `label: str = "spam" if
  score >= 0.5 else "ham"` does not parse (`expected a newline after the
  statement but got KW_IF`); the grammar has `if`/`elif`/`else` only as a
  STATEMENT. Filed as **gitea #177**. Worked around with an ordinary `if`
  over a `mut` local — the same two answers, one extra line.
- **D-CS6/D-CS7 — two independent pre-existing bugs IN THE DREAM LISTING
  itself**, both already flagged as findings while an earlier slice (#155)
  built its own exit-criterion probe, and both fixed here rather than left
  for a THIRD slice to trip over: `serve`'s `listener = listen(port)` needs
  a `!` and an `IoError` arm in its error set (the same error-set-widening
  fix `classifier_train.velo`'s own D-CT6 already uses); `server_context`
  is not fallible at all (`-> TlsContext`, `None` on failure, exactly the
  idiom `tls_http_round_trip`'s own server task already uses) — the
  dream's `server_context(cert, key)!` does not compile.
- **D-CS8 — the biggest one: `main` cannot call `serve` PLAINLY.** `serve`
  opens its own `Domain`, and `async_callee_fences_ok`'s `task_has_domain`
  check refuses ANY sync call to a Domain-opening callee, unconditionally,
  before the alias-freedom proof the rest of this epic's own C15-C19 lane
  (#90/#155/#156/#167/#169/#170) narrowed instead of leaving as a blanket
  refusal:

  ```
  decline: serve@<line>: sync-call-to-async: callee opens a Domain
    (#60 slice 4) (codegen.c:2904)
  ```

  `examples/http_hello.velo`'s own `main` already carries the identical
  finding and already ships the fix: spawn the Domain-opening callee into
  a `Domain` and `await` it. Doing that in `classifier_serve.velo`'s `main`
  makes `main` itself async, which trips a SECOND, orthogonal, already-
  scoped-out fence: `main(argv: List[str])` (gitea #125's own newer
  parameter-argv shape) lowers natively "only for a plain sync entry"
  (`codegen.c:14665`, the code's own comment naming this as follow-up work
  gitea #125 does not cover). The fix for that one already exists in this
  tree too: `from sys import args` (the pre-#125 idiom), the same one
  `tls_http_round_trip`'s own async `main` uses. Filed **gitea #178** for
  the general capability (an alias-freedom exemption for `task_has_domain`,
  mirroring #90's own proof) — not attempted here.

**Every fence this file's own `handle`/`serve`/`route`/`classify` chain
needed from the rest of this epic (#90, #155, #156, #167, #169, #170) was
ALREADY CLOSED before this slice started** — `--why-not-native` over the
finished file traces ZERO declines, confirming the "C19's serve path has no
fences left" note recorded against #155 above. The three findings D-CS5/6/7/8
are NEW, found by actually writing the file rather than predicted, and none
of them are in the C15-C19 async-lowering lane at all (a missing expression
form, two bugs in the dream's own prose, and a #60-vintage rule the
established `http_hello.velo` idiom already routes around).

**`Classifier.vocab` needing a locally-written `vectorize`/`_vocab_index`
(D-CS3) was the identical `Vocab`-vs-`List[str]` finding `classifier_train
.velo`'s own D-CT9 already named** as belonging to this file — no surprise,
recorded for completeness rather than as a new discovery at the time.
CLOSED by gitea #179 (see above): the local copy is gone.

**A PERFORMANCE FINDING, FIXED AT THE ROOT: merging all six modules this
program needs (`argparse`, `sys`, `tls`, `http`, `json`, `model`, `datasets`)
at once made `--emit-c` take roughly 10.7 SECONDS on this box (Debug build,
32-thread desktop) — measured, isolated, and reproducible, against 0.05 s
for the SAME merged program on the VM (`--quiet`) and 0.005 s for
`--dump-tokens` (lexer only), which placed the cost entirely inside the
native-gate/emit path, not loading, merging or typechecking. gdb sampling
(`gdb -batch -ex run -ex bt`, `SIGINT` after ~2 s, six independent samples)
landed 6/6 times inside `find_task_by_name`'s linear scan (`codegen.c`) —
one call resolution costs O(declaration count) since the loader merges a
WHOLE imported module's declarations regardless of which names a program
actually reaches (the same root cause **gitea #166** was already filed for,
as link-line bloat rather than compile TIME; #166 has since landed and cut
the declaration count the scan walks — `classifier_serve.velo`'s whole
`--emit-c` is 0.95 s -> 0.35 s on top of C19's memo) — invoked once per call-site
reference from `node_has_async_call`'s recursive call-graph walk, which
itself re-walks a callee's whole body from scratch for every caller that
asks "is this async" with no memoization of its own. A program merging
several large stdlib modules multiplies both costs together; the codebase
already knew the scan alone was measurable (`codegen.c`'s own pre-existing
comment on `call_name_is`: "a `find_task_by_name` scan measured +5.9%
emitter wall time over the corpus" for adding a SECOND call site), just not
at the severity six modules' worth of declarations produces.

**The fix**: `find_task_by_name`'s `(mod, name)` -> decl resolution is a pure
function of the merged program once it is merged, so it is memoized in a
small file-static hash table (`cg_ftbn_*`, `src/velo/lang/codegen.c`),
reset unconditionally at the top of `emit_program` — the one place every
`codegen_emit` entry point funnels through, mirroring where the existing
`cg_spawn_graph_build`'s own once-per-compile artifact is built, and
avoiding any risk of a stale entry surviving into a different program a
single process (a unit-test binary, especially) compiles next. File-static
rather than a `cg_t` field on purpose: `find_task_by_name`'s callers on the
GATE side take `const cg_t *` by design (the gate must not mutate compile
state), so a cache field on `cg_t` would need to break that constness at
every gate call site — `cg_decline_scope_push`/`pop` and
`g_cg_last_used_tensor_kernel` already keep their own mutable state outside
`cg_t` for the identical reason, and the new cache follows the same shape,
including that state's own "process-wide, single-threaded per program, no
synchronisation needed" posture.

**Measured before/after** (32-thread desktop, Debug build, three runs each):
`classifier_serve.velo`'s `--emit-c` 10.70 s -> 0.94-0.97 s (~11x);
`classifier_train.velo` (a smaller merge, not this finding's own target)
2.51-2.91 s -> 0.53 s, confirming the win is the resolution itself and not
anything specific to one file. The emitted C is BYTE-IDENTICAL before and
after (diffed directly) — this is a pure performance fix, no behaviour
change. `tools/perf_smoke.sh`'s full 200-example sweep: EMITTER KILLED (the
10 s cage) -> a clean 24.7 s TOTAL (ceiling 90 s), slowest three
`classifier_serve.velo` 1.01 s / `classifier_train.velo` 0.61 s / `ack.velo`
0.51 s — no other file's timing moved outside noise, and
`tools/count_native.sh` reads 200/200. Pin: none added beyond the existing
`perf_smoke`/`examples_lower_natively` gates themselves, which are now the
ones proving this stays fixed (CLAUDE.md's own ruling on that rung: it gates
the EXIT STATUS/TIMEOUT, never a numeric threshold pinned in a test body).
Teeth (verified, `tools/teeth_run.sh`, which owns the copy/build/cage so the
real tree is never touched):

```
$ tools/teeth_run.sh -t velo \
      -r 'timeout 300 tools/perf_smoke.sh "$(pwd)/build/src/velo" "$(pwd)/examples"' \
      src/velo/lang/codegen.c src/velo/lang/codegen_internal.h
...
teeth_run: running under the scope cage (8G, 600s): timeout 300 tools/perf_smoke.sh ...
perf_smoke: EMITTER KILLED on .../examples/classifier_serve.velo (exit 124 after 10111 ms)
  — the 10s timeout or the 2097152 KB RSS cap (cgroup MemoryMax). A runaway, never a decline.
teeth_run: command exited 1
```

Reverting the cache to HEAD reproduces the EXACT SAME failure (same file,
same ~10.1 s) `perf_smoke`/`examples_lower_natively` showed before this fix
— the cache is load-bearing for the gate passing, not decorative.

**The end-to-end transcript, both backends, real TLS, the vendored corpus at
seed 7 (identical numbers on the VM and the natively compiled binary):**

```
$ velo examples/classifier_train.velo examples/data/sms_sample.tsv \
      --out spam.safetensors --seed 7
...
saved spam.safetensors

$ velo examples/classifier_serve.velo spam.safetensors \
      --cert tests/fixtures/tls/localhost.cert.pem \
      --key tests/fixtures/tls/localhost.key.pem --port 8443 &
listening on https://0.0.0.0:8443/classify

$ curl -s --cacert tests/fixtures/tls/localhost.cert.pem \
      -d '{"text":"free entry to win a brand new car text win now"}' \
      https://127.0.0.1:8443/classify
{"label":"spam","score":0.9524}

$ curl -s --cacert tests/fixtures/tls/localhost.cert.pem \
      -d '{"text":"lets catch up over coffee this week"}' \
      https://127.0.0.1:8443/classify
{"label":"ham","score":0.0460}

$ curl -s -o /dev/null -w '%{http_code}\n' \
      --cacert tests/fixtures/tls/localhost.cert.pem \
      https://127.0.0.1:8443/nope
404
$ curl -s -o /dev/null -w '%{http_code}\n' \
      --cacert tests/fixtures/tls/localhost.cert.pem \
      https://127.0.0.1:8443/classify
405
```

Bit-identical on the natively compiled binary (same corpus, same seed, same
requests) — confirmed directly, not merely asserted, and pinned two ways:
`tools/parity.sh`/`tools/parity-asan.sh` over the codegen-parity CASE
(`classifier_serve_round_trip`, `tests/lang_cases/codegen/` — a hand-
built tiny `Classifier`, no `.vtm` file, chosen so `sigmoid(4.0)`/
`sigmoid(-2.0)` land unambiguously on either side of the 0.5 boundary; this
is what actually exercises a LOOPBACK TLS client against `route`/`classify`/
`predict`/`vectorize` through `tools/parity.sh`, since `examples/classifier
_serve.velo`'s own `serve` never returns and so cannot be driven to
completion through `parity.sh` directly), and the system row
`lang_example_classifier_serve` (`tests/system/run_tests.py`) which trains
the REAL model and curls the REAL example file as a subprocess, once per
backend, terminating it afterward and asserting the exit reflects the
SIGNAL (`-15`; no `SIGTERM` handler anywhere in `src/velo/main.c`/
`engine.c`, so the default disposition applies) rather than a fault or a
clean 0. Both examples are wired into `tools/count_native.sh`'s glob (every
`examples/*.velo`) automatically.

**Teeth, both pins:** flipping the label threshold (`>= 0.5` -> `> 1.5`) in
a `tools/scratch_copy.sh` copy turns exactly the two `_spam` rows red in
`lang_example_classifier_serve` (VM and native) while every other row
(`_ham`, `_404`, `_405`, `_exit_is_signal`, `_started`) stays green — the
threshold is the ONLY thing that changed, so it is the only thing that
should move, and it is what moved:

```
❌ classifier_serve_vm_spam
   got '{"label":"ham","score":0.9524}\n200'
❌ classifier_serve_native_spam
   got '{"label":"ham","score":0.9524}\n200'
📊 classifier_serve.velo Test Summary: failures=2.
```

The same edit against the codegen-parity case's own copy of the same line
turns its result from `11` to `1` (the server still routes both requests to
200; the client's spam check is what fails) on the VM — the two pins do not
share code, so this proves BOTH have teeth independently, not one twice.

**gitea #177 AS LANDED (`ce73298c` + review fix `12e1ae81`) — §1.5's `label: str = "spam" if score >=
0.5 else "ham"` line, closed at the ROOT, not worked around.** This is the
gap the dream listing's own §1.5 flagged from the start: the language had
`if`/`elif`/`else` only as a STATEMENT, so the line as written did not parse
("expected a newline after the statement but got KW_IF"). Per the
fix-don't-go-around policy, the fix is a new conditional EXPRESSION grammar
(`X if C else Y`, Python's precedence, right-associative) landed across the
parser, the checker (the arms joined via `type_join`, DEC-TERN-3 — no
boxing), the VM (the same jump shape the `if` *statement* already emits, no
new opcode), and the C backend (`?:` when the condition and both arms are
already native; declines by name — an `await` or a sync call to an `async`
task inside an arm — through the existing recursive native-expression gate,
with no special async arm needed). See docs/lang/README.md's "Conditional
expressions" section for DEC-TERN-1..3 in full. C19's own line now lowers
exactly as written, with no `VOCAB_CAP`-style workaround absorbed into the
example.

**#178 AS LANDED (`d07de108` + review fix `b001bf77`) — a sync call to a DOMAIN-OPENING callee lowers,
and §1.5's `main` is down to two named blockers.** `async_callee_fences_ok`
(codegen.c) refused EVERY callee that opens a `with Domain()`, unconditionally
and before the alias proof — `sync-call-to-async: callee opens a Domain (#60
slice 4)` — which is exactly what §1.5's `match serve(m, port, cert, key)`
hits, `serve` being one long-lived `Domain` over an accept loop. The refusal
is GONE: it was one item in the original ruling's "the child fences
`native_spawn_ok` carries, mirrored" list (commit `ee772361`, August), and that
premise expired with #60 slice 3, which made OWNER-ness and CHILD-ness
independent axes. `native_spawn_ok` itself stopped refusing a Domain-opening
target long ago — `spawn serve(...) inside d` is what `examples/
http_hello.velo` has lowered on ever since — so the mirror was refusing a
shape its own original admits. The same expired-premise argument that removed
the "a spawned child spawns at its own top level" fence for the implicit-owner
chain (#47) removes this one.

**THE GATE WAS THE WHOLE WORK — no emitter composition was needed, and that is
a finding rather than an assumption.** The fence-lift (a `tools/
scratch_copy.sh` throwaway with the four lines deleted, per CLAUDE.md's
gate-widening discipline) produced ZERO diagnostics: every probe emitted,
compiled and agreed with the VM on the first build. The reason is structural.
The callee's own emission never depended on HOW it is called — `task_is_owner_
shape` keys on `task_has_domain`, so a Domain-opening callee already got its
`velo__nursery` members, its Domain emitter and its terminate sweep — and the
implicit spawn edge the sync-call lowering records (`cg_spawn_graph`'s
`edge_call`) gives it the CHILD-axis members independently. Owner and child
compose, which is precisely what slice 3 built. What the caller awaits is the
callee's ordinary future, and the callee's `with Domain()` joins its children
on EVERY exit edge (the Domain escape edge, backlog #42b), so the future is fulfilled only
after the whole scope has closed — the blocked-caller semantics the VM gives a
plain call, unchanged.

**What the sweep covered** (all `tools/parity.sh` + `tools/parity-asan.sh`
clean): the three root positions (LET, `match` subject, bare statement), an
`int`/`str`/struct/`T ! E`-with-struct-ok-half result, a callee whose children
open Domains of their own and spawn grandchildren, two different Domain
callees in sequence, one called from inside a `for` body, one called from
inside ANOTHER Domain's body, a call CHAIN through a plain async middle task,
a Domain-opening METHOD, and a PROTOCOL-dispatched call whose implementations
both open Domains. The two fault-ish edges agree too: a grandchild's
divide-by-zero propagates through the callee's Domain join to the caller's
await and fails BOTH backends (pinned with `assert_case_vm_fails`, the
absolute half parity cannot give), and a DEADLINE expiring inside the callee's
bounded Domain is not a fault (DEC-FP-9) — it cancels the outstanding child
and the block closes, so the caller's await succeeds and the cancelled child's
`print` never happens on either side.

**§1.5's `main`, probed verbatim** (real `argparse`/`tls`, stubbed `load`/
`route`): the Domain decline is gone and TWO named blockers remain, in this
order.

1. **The model crossing — CLOSED, gitea #181, see "#181 AS LANDED" below.**
   `serve` forwards its `m: Classifier` parameter BARE into
   `spawn handle(ctx, conn, m) inside d`, and at the time this probe was
   first run `node_uses_binding_beyond_reads` admitted only `<name>.<field>`
   — #170's see-through carve-out was for a plain forwarding CALL, not for a
   SPAWN — so `decline: serve@<line>: sync-call-to-async: the callee uses
   this struct argument beyond field reads, or passes it to a callee that
   does`. **This looked widenable and the measurement was recorded**
   (`native_sync_call_domain_callee_struct_arg_spawn_forward_declines`'s own
   docstring, since renamed): a spawn's struct argument is DEEP-COPIED on
   BOTH backends — a `mut` spawn parameter writing through its struct leaves
   the spawner's field unchanged on the VM and on native alike — so the
   forward is alias-free in exactly the sense #170's call forward is. `gitea
   #181` is that change to `param_is_read_only`. `http.serve`'s `h: Handler`
   hits a DIFFERENT wall one arm earlier (a PROTOCOL argument is not even
   CT_STRUCT, so it lands on the "a mutable by-ref argument" refusal) — NOT
   touched by #181, a separate widening this issue does not attempt.
2. **The argv entry (#125).** With blocker 1 reduced to a scalar crossing in a
   probe, the ONLY remaining line is `decline: main@<line>: main(args:
   List[str]) lowers natively only for a plain sync entry (gitea #125)`. #178
   is what makes this bite: the sync call is what makes `main` async, and an
   async entry emits through `emit_native_async_run` rather than
   `emit_native_main_task`, which is where the argument-line prologue lives.
   NOT widened here (it is a separate emitter, and the decline is honest); the
   `sys.args()` idiom is the meanwhile answer and is now PINNED beside a
   Domain-opening callee (`native_sync_call_domain_callee_sys_args_main`) so
   it cannot rot while #125's own widening is pending.

**What `examples/classifier_serve.velo` (D-CS8) could drop once blocker 1
widened — DONE, see "#181 AS LANDED" below:** the wrapper-Domain workaround
for the `serve` call itself — a plain `match serve(...)` from a non-Domain
`main` now lowers, with no `spawn`/`await` pair and no enclosing
`with Domain()` of its own. It must KEEP the `sys.args()` entry (blocker 2,
gitea #182 below — still open) since blocker 1 alone does not touch `main`'s
own async-lowering. `examples/http_hello.velo` is UNCHANGED and its wrapper
Domain is not a workaround: it runs a client task CONCURRENTLY with the
server, which is what a Domain is for.

**Pins:** seventeen `tests/lang_cases/codegen/` cases
(`native_sync_call_domain_callee_*`), fifteen of them
`assert_codegen_value`/`assert_case_vm_fails` with an ABSOLUTE expectation
beside the VM == native diff, plus two decline pins: the CALLER-side rule #178
does not touch (a Domain-BEARING caller's own top-level call root has no
nursery to spawn against and still declines) and the spawn-forward above (now
`#181 AS LANDED` below — the case NAME the decline pin used to carry is now an
admission pin instead). Teeth: reverting `codegen.c` to HEAD (`tools/
teeth_run.sh -t test_lang_codegen`) turns exactly the fourteen admitted pins
red with "the C backend cannot natively compile this program"; the
CALLER-side decline pin stays green, which is correct — it pins a rule the
fence was not the only cause of.

**#181 AS LANDED (`fc2413cf` + round-trip rewire `dda69955`) — the model crossing itself, blocker 1 above,
CLOSED.** `node_uses_binding_beyond_reads` (codegen.c) gains a THIRD carve-out
beside #155's by-ref-field read and #170's forwarding-CALL admission: `<name>`
(or `<name>.<field>` when the field is a `List`) passed BARE and POSITIONALLY
into a `spawn`'s own argument list is a READ, unconditionally — no proof about
the spawned callee's own body is needed at all, unlike #170's forwarding-CALL
shape, because a spawn's positional struct/list argument is DEEP-COPIED into
the child's own region AT THE SPAWN CALL on both backends, before the child's
body ever runs. **Premise measured directly** (a small probe program, `tools/
parity.sh` clean on both backends): a `mut` spawn parameter writing a scalar
field leaves the spawner's own copy unchanged (`seen=1 parent_n=42` — the
child observes the PRE-spawn value, and the spawner's post-spawn write is
invisible to the child, both directions agreeing with the deep-copy-at-the-
spawn-call model); the same holds for a `List` field the child appends to
(`parent_xs_len=4`, the spawner's own append counted, the child's private
append not leaked back). **THE GATE WAS AGAIN THE WHOLE WORK**: the fence-lift
probe (delete the third carve-out's guard in a scratch copy) produced ZERO new
diagnostics on the real `serve`/`handle` shape — the spawn's own argument-
packing emitter (`native_spawn_ok`, `emit_native_spawn_arg`) already deep-
copies a struct/list positional argument regardless of how the proof that
ADMITS the call classifies it, so widening the proof reaches code that already
existed. `http.serve`'s own `h: Handler` argument is UNAFFECTED (its own
paragraph above): a PROTOCOL type never reaches `param_is_read_only` at all,
landing on the "a mutable by-ref argument" refusal one arm earlier, regardless
of how `serve` forwards it.

**`examples/classifier_serve.velo` (D-CS8) UPDATED**: `main` now calls `serve`
exactly as the dream listing spells it, `match serve(m, opts.get_int(
"--port"), opts.get_str("--cert"), opts.get_str("--key")):`, with no
`with Domain() as d: h = spawn serve(...) inside d; result = await h` wrapper
— confirmed end to end by the `system_tests` ctest case's own
`classifier_serve_*_native_*` checks (spam/ham/404/405, all passing against
the rebuilt native binary). It KEEPS `sys.args()` for `argv` (blocker 2 below,
still open).

**Blocker 2, RENAMED gitea #182 and STILL OPEN — `main`'s own async-lowering,
independent of blocker 1.** Probed directly with #178 AND #181 both applied,
`serve`'s call site already in its plain dream form: the ONLY remaining line
is `decline: main@<line>: main(args: List[str]) lowers natively only for a
plain sync entry (gitea #125) (codegen.c:14968)`. This is `main`'s OWN fence,
not `serve`'s: `task_needs_async_lowering` counts "a direct sync call to an
async task" as async-effective — the SAME clause that #178/#181 rely on to
ADMIT the call in the first place — so `main` still emits through
`emit_native_async_run` rather than `emit_native_main_task`, and the
`List[str]`-over-argv prologue lives only in the latter. Neither #178 nor #181
changes which emitter `main` uses; only a THIRD widening (`entry_args_is_list`
support in `emit_native_async_run`) would close this, named gitea #182 and NOT
attempted here — see docs/http-server-design.md's own #178 section (updated)
for the fuller argument. The `sys.args()` idiom remains the meanwhile answer,
pinned beside BOTH a Domain-opening callee AND (now) a spawn-forwarded struct
argument by the sweep below.

**#181 pins:** five new `tests/lang_cases/codegen/` cases —
`native_sync_call_domain_callee_struct_arg_spawn_forward_admitted` (the
renamed decline, now an absolute value: a `mut` write through the forwarded
struct proves the admission rather than merely opening the gate),
`native_sync_call_domain_callee_struct_field_list_spawn_forward` (the by-ref
LIST FIELD shape), `native_sync_call_domain_callee_struct_arg_two_spawns`
(the same struct forwarded into two independent children), `native_sync_
call_domain_callee_struct_arg_spawn_forward_loop` (an accept-loop shape, one
child per iteration — the classifier's own `serve`), and `native_sync_call_
domain_callee_struct_arg_kwarg_spawn_declines` (a keyword forward still
declines by name — a spawn argument must be positional regardless). The
existing `classifier_serve_round_trip` case (a real TLS+HTTP loopback) is
UPDATED to add a `handle` task spawned per connection with `m` forwarded bare
— the literal `examples/classifier_serve.velo` shape rather than an inlined
approximation of it. Swept with `tools/parity.sh` + `tools/parity-asan.sh`:
the five new shapes plus a spawned METHOD (`spawn obj.run(m)` — confirmed
UNAFFECTED, refused earlier and independently: `spawn` only ever resolves a
flat/dotted task call, `spawn_target_decl`'s own IDENT-only requirement, a
pre-existing restriction #181 does not touch). Teeth: reverting `codegen.c`
to HEAD turns the four admitted pins red (declines again); the keyword pin
stays green, unaffected by the revert — it pins the spawn's own separate
positional-only rule.

**#182 AS LANDED (`52ca34ee`) — §1.5's own blocker 2, closed: `main(argv:
List[str])` lowers on an ASYNC entry too.** `emit_native_async_run`'s
start-once block had NO fill for the `List[str]` shape at all (it fell
through to the `str` arm and would have written a `velo_cgstr *` into a
`velo_list_i64 *` member — GENERATED C DID NOT COMPILE, measured before the
fix, `parity.sh` exit 4) — a narrower gap than the `str` form's own async
history (#125), which SEGFAULTED instead because its fill existed but was
missing from one entry; here the fill was missing from BOTH shapes reaching
that entry until now. The fix is ONE HELPER
(`emit_entry_argv_list_fill`, `codegen.c`), shared by `emit_native_main_task`'s
sync local and `emit_native_async_run`'s async member fill, so the two
entries can no longer drift the way the `str` form once did — the same
"one predicate, several readers" shape `entry_args_param`'s own doc already
argues for. The gate (`program_is_native`, `codegen.c`) narrows from "SYNC
entry only" to "PROGRAM mode only" — MODULE mode stays refused (the
factory's copied argument line has no equivalent recording to build a list
from), but sync and async now share the SAME program-mode rule.

**Where `argv` lives in the async entry:** a task-struct MEMBER, exactly like
every other persisted local an async entry carries (`collect_async_locals`
already treated every parameter as a persisted local, so the struct
declaration and the resume-path restore/save-back needed NO change) — only
the ONE-TIME FILL inside the `!velo__t->velo__started` start-once block was
missing, mirroring the `str` form's own fill one call below it.

**The sweep** (all `tools/parity.sh` + `tools/parity-asan.sh` clean): §1.5's
own repro (a sync call to a Domain-opening callee reading `argv[1]`), a sync
call to a plain (non-Domain) async callee, a direct `spawn`/`await` in
`main`'s own body with `argv` read on both sides of the resulting park
(persistence), an `argv` element crossing into a spawned child, and
`sys.args()` used alongside the `List[str]` parameter in the same async main
(both surfaces agree). Six `tests/lang_cases/codegen/` cases
(`entry_args_list_async*`), five run through `assert_codegen`/
`assert_codegen_args`/`assert_codegen_loaded`/`assert_codegen_loaded_args`
with both the empty and the two-word arm; the sixth
(`entry_args_list_async_fallible_declines`; graduated to
`entry_args_list_async_fallible_lowers` by gitea #466) pinned that an ASYNC FALLIBLE
`main(argv: List[str]) -> int ! E` still declines — an ORTHOGONAL rule
(`codegen.c`'s "an async fallible main does not lower natively yet")
untouched by this widening. Teeth: reverting `codegen.c`,
`codegen_async.c` and `codegen_internal.h` to HEAD
(`tools/teeth_run.sh -t test_lang_codegen`) turns the two async-list test
functions red with "the C backend cannot natively compile this program";
the fallible-decline pin stays green, correctly — it pins a rule the fence
was never the cause of.

`examples/classifier_serve.velo`'s own D-CS8 is now CLOSED on both halves:
`main` declares `argv: List[str]` directly (the dream's own spelling), the
`from sys import args` / `argv: List[str] = args()` workaround is gone from
this file, and `--why-not-native` reports ZERO declines for the whole
program — it lowers, compiles (`--emit-c --check`) and is unchanged in
every OTHER respect (the `serve` call line, D-CS8's first half, is untouched
here; see gitea #181 for that lane). `examples/classifier_train.velo`
already used `main(argv: List[str])` (a SYNC entry, never gated by this
rule) and needed no change; its D-CT5 already recorded the closure.

**C19 CLOSED (gitea #187, DEC-CLS-7; master `7998d9cb`) — D-CS1/D-CS2 are gone
too, and section 1.5 above IS `examples/classifier_serve.velo`, byte for
byte, gated by `classifier_examples_match_listings`
(`tools/check_listing_match.sh`).** The argparse hybrid closed D-CS1 the
same way it closed `classifier_train.velo`'s own D-CT1; D-CS2 (`tls.close`
vs `close_conn`) was already how the real file read. One MORE finding
surfaced re-cutting this file onto its listing, independent of #187 and
not previously recorded against either file: D-CS5's ternary conditional
expression (gitea #177) had ALREADY LANDED — proven directly, and pinned
by its own dedicated case, `cond_expr_dream_listing_line` in
`tests/lang_cases/codegen/` — but neither `classifier_serve.velo` nor
its own codegen-parity mirror (`classifier_serve_round_trip`) had been
updated to use it; both now spell `label: str = "spam" if score >= 0.5
else "ham"` exactly as section 1.5 always has. Every served answer is
unchanged (`0.9536`/`0.0417`, spam/ham unchanged): the ternary and the
`if`-statement workaround compute the identical value, proven by
`tools/parity.sh` and the exact-transcript system rows
(`classifier_serve_{vm,native}_{spam,ham}`).


### Pins and teeth, per slice

- **C1** — Pin: `assert_codegen` cases for each refused position now admitted (a
  tensor as a struct field read back after a spawn; a `Tensor ! IoError`
  returned across a call; a `List[Array[F32]]` whose elements survive the
  region reset), plus an **ASan parity run over every one** — a crossing that
  copies too little prints the right answer and passes uninstrumented (#60
  slice 3 shipped exactly that twice). Teeth: revert
  `velo_region_alloc_aligned` to the unaligned allocator in a scratch copy —
  every case must go red, and the ASan run must report the misalignment rather
  than merely differing.
- **C2** — Pin: a parity case building `Tensor[F32](n, d)` from a run-time `n`,
  writing and reading every element, and one that FAULTS on an out-of-range
  index with its `path:line:col` identically on both backends. Teeth: drop the
  dynamic bound from the index check; the fault case must stop faulting.
- **C3/C4/C5** — Pin: a parity case per operation comparing against a
  hand-written per-element loop **in the same program** (the cross-oracle shape
  TM-S6 used for the autograd kernels, which is what made those teeth-provable);
  a fused and an unfused spelling must agree bit-for-bit, and an ARMED numerical
  guard must still fault on the intermediate. Teeth: perturb one kernel's
  arithmetic; only its own cases go red.
- **C6** — Pin: a parity case shuffling rows through run-time views and checking
  the permutation; one proving a view ALIASES (a write through the row is
  visible through the base). Teeth: make the view copy instead of alias — the
  aliasing case must go red. **AS LANDED**: thirteen `assert_codegen` cases
  (`tensor_row_view_*`, `tensor_row_range_*`), each with an absolute
  `assert_case_vm_int` expectation beside the VM == native diff, plus two
  `assert_fault_position` pins and five refusal rows across typecheck.velo and
  meta.velo. The permutation pin became the aliasing pair plus
  `tensor_row_range_batches`' clamped last partial batch, which is the shape
  the dream actually needs; the three teeth are in the report for the slice.
- **C7/C8/C9** — Pin: the epic's strongest available pin, and it already exists
  as a pattern: a **cross-oracle** case that computes each gradient a second
  way (finite differences for the new transcendental ops, the existing unrolled
  path for the ops that already work) and asserts bit-exactness where the
  unrolled path is still legal, and a tight tolerance where it is not. Teeth:
  drop one VJP term; the cross-oracle must disagree.
- **C10/C11/C12** — Pin: `assert_codegen` + a `typecheck.velo` row for each
  refused edge. C11 additionally pins the exact bytes of a round-tripped
  awkward double on both backends. Teeth: restore the literal-only check / the
  6-digit default; the new cases go red.
- **C13/C14** — Pin: `classifier_model_round_trip` (write, read, assert every
  weight is bit-identical), `classifier_vectorize_counts` (an exact count
  vector), `classifier_split_deterministic` (the same seed gives the same
  partition on both backends). Teeth: perturb the shuffle's index arithmetic;
  the determinism case must go red while the count case stays green.
- **C15/C16/C17** — Pin: a loopback TLS round trip with a throwaway self-signed
  certificate, `assert_codegen`-style on both backends, plus a case where the
  handshake fails (a wrong CA) and arrives as a `TlsError`, not a fault. Teeth:
  neuter the park (report not-ready as an immediate error) — the round trip
  must go red; and route a plaintext read through the TLS path — the
  handshake case must fail.
- **C18/C19** — Pin: the two system rows in §1.6, plus both examples wired into
  the codegen-parity list and `tools/count_native.sh`'s glob. Teeth: change one
  weight's initialisation; the exact-accuracy row must go red (which is the
  whole argument for DEC-CLS-6's exact pin over a tolerance).

### The exit criterion

**The §1 listings compile unchanged.** Not "an equivalent program compiles" —
these files, byte for byte, after C19, on both backends, with
`tools/parity.sh` clean and both examples inside
`tools/count_native.sh`'s every-example-lowers glob. If a listing has to be
edited to make it build, that edit is a gap that was not closed, and it is filed
rather than absorbed (`feedback_fix_dont_go_around`).

**MET, and mechanical, since gitea #187 (DEC-CLS-7).** The byte-for-byte half
of this criterion used to be a claim a reader had to verify by diffing two
files themselves; it is now a ctest case, `classifier_examples_match_listings`
(`tools/check_listing_match.sh`), which extracts the §1.4/§1.5 fenced blocks
from this document and `diff`s each one against its own `examples/*.velo`
file. A one-character edit to either side goes red — the exit criterion's own
teeth, proven the same way every other gate in this epic is (a
`tools/scratch_copy.sh` throwaway, not the tree under review).

---

## 5. DEC-CLS-* — for the user to rule

> **RULED 2026-09-12 (user): all six AS RECOMMENDED.** DEC-CLS-4 additionally confirmed OpenSSL as the library behind the shim; Windows arms (OpenSSL cross-built like libffi, or SChannel) come later behind the same shim and are gated on Windows networking, gitea #129.
>
> **DEC-CLS-7 RULED 2026-09-17 (user): the argparse HYBRID** (gitea #187) — see its own entry below.

**DEC-CLS-1 — one program or two?**
*Recommendation: TWO, sharing a model file.* Training and serving have different
lifetimes, different failure modes, different arguments and different deployment
(one is a batch job, one is a daemon). A single program would have to carry a
mode flag and, worse, would make the model file optional — which is exactly the
artefact the epic most wants under test, since it is the only thing that crosses
from one half to the other. Two programs also give the ladder two independent
system rows instead of one branchy one. The shared forward pass (`predict`) is
a handful of lines and belongs in `model.velo` rather than being duplicated.

**DEC-CLS-2 — the model file format.** *Amended 2026-12-02 (user: "could we
also port the spam web app to it [safetensors]?"): `model.save` writes
`.safetensors`, `model.load` reads it and a `.vtm`; the text below is the
original ruling.*
*Recommendation: a velo-native TEXT format (`.vtm`), with `.npy` filed as a
follow-up that needs `bytes` (G13).* Measured, not assumed: `f"{x:.17g}"`
round-trips a double exactly on both backends (probe `p43`), so text costs
nothing in fidelity. It buys a model that is diffable, reviewable, greppable and
`git`-storable, and a format whose reader is ten lines of velo the epic can pin
directly. JSON was considered and declined: it adds a dependency and a quoting
layer for no gain over one-float-per-line. `.npy` is genuinely attractive for
cross-checking a gradient against NumPy — but it is a BINARY format, so it
cannot be written at all until `bytes` exists, and making it the v1 format would
put G13 (big) on the critical path of an epic that otherwise routes around it.
Recommend shipping `.vtm` in v1 and a `model.save_npy`/`load_npy` pair in the
slice that lands `bytes`.

**DEC-CLS-3 — the corpus.**
*Recommendation: the UCI SMS Spam Collection — licence CONFIRMED.* Checked
against the UCI record for this round: **Creative Commons Attribution 4.0
International (CC BY 4.0)**, **5,574 instances**, citation requested (Almeida,
T. & Hidalgo, J. (2011). *SMS Spam Collection* [Dataset]. UCI Machine Learning
Repository. https://doi.org/10.24432/C5CC84). CC BY 4.0 permits redistribution
and adaptation with attribution, so vendoring a **≤ 300-line sample** under
`examples/data/sms_sample.tsv` is clean provided `examples/data/README.md`
carries the licence name, a link and that citation. The **full** corpus stays
user-fetched, with a SHA-256 recorded in that README so a silently different
download is caught rather than trained on. Both `classifier_train.velo`'s
system row and every `assert_codegen` case run against the VENDORED sample only
— a test that needs a network fetch is not a test.

**DEC-CLS-4 — TLS binding scope.**
*Recommendation, in four parts.* (a) **Server side only in v1.** A client
(`connect` + `SSL_connect` + certificate verification against a CA store) is a
second, separable design with its own trust-policy surface; gitea #38's libcurl
item is the other natural home for it. (b) **Cert and key as CLI arguments**
(`--cert`/`--key`, PEM paths), never compiled in and never environment-only;
`argparse` already supports it. (c) **The API surface must be a velo-side C
shim, not a direct OpenSSL binding** — this is a probe FINDING, not a
preference: `fileno` on a `Socket` does not exist, an `Array` is not an
`@extern` boundary type, and `Out[T]` takes no writable buffer, so
`SSL_set_fd`/`SSL_read` are unreachable from velo as it stands (probes
`p28`/`p41`/`p40`). The shim (`velo_tls_ctx_new`, `_accept`, `_read`, `_write`,
`_shutdown`, `_free`) owns the fd, the buffer and the handle triple, and is bound
by `@extern` with no `lib=`, exactly as `sys`/`secrets`/`regex` bind velo's own
C; `-lssl -lcrypto` reaches the link line through the alias. (d) **A parked TLS
read needs a NEW op pair, not a new core primitive.** `velo_io_wait` already does
the waiting; what is missing is a VM opcode returning `VM_OUTCOME_IO_WAIT` and a
C-backend `emit_async_tls_read_park`, both exact mirrors of #55 S1's
`sock_read` — with one wrinkle S1 did not have: OpenSSL's `SSL_read` can return
`WANT_WRITE`, so the park must be able to wait on writability too, which
`velo_io_wait`'s event mask already expresses.

**DEC-CLS-5 — logistic regression first, MLP second, or MLP from the start?**
*Recommendation: logistic regression first, the MLP in the SAME slice as a
`--hidden` option.* Not two epics: once C7/C8/C9 admit `exp`/`log`, a bias, and
per-parameter gradients, the MLP is four more lines in the same `@grad` body and
two more out-parameters. But the logistic model must come first as the
*oracle* — its gradient has a closed form, so C7's cross-oracle teeth can check
the synthesized derivative against arithmetic a reviewer can verify by hand.
An MLP-only epic would have no such check, and "the gradient is subtly wrong"
is precisely the defect class that trains to a plausible-looking accuracy and
fails nothing.

**DEC-CLS-6 — what accuracy pin is acceptable as a ctest row?**
*Recommendation: an EXACT integer correct-count on the vendored sample, at a
fixed seed, asserted bit-identically on both backends.* Not a float accuracy and
not a tolerance. The reasoning is the project's own: a tolerance pin cannot be
given teeth — perturb the model and it still passes — whereas an exact count
goes red on any change to the arithmetic, the shuffle, the vocabulary order or
the initialisation. The three determinism preconditions are all already true or
already scheduled: `random.velo` is SplitMix64 in pure velo and replays exactly
on both backends; `fit_vocab` sorts its terms; and the split is a seeded
Fisher-Yates. The one real risk is FP path sensitivity — `matmul_accel` rounds
differently under OpenBLAS, and `examples/grad_descent.velo` already records
exactly that hazard and answers it by pinning a QUALITATIVE claim instead. So:
the classifier uses plain `matmul` (pinned accumulation order), never
`matmul_accel`, and gets the exact pin; a second, separate row may use
`matmul_accel` and pin only "accuracy ≥ the plain path's, minus zero" as a
qualitative claim. If a measured run shows the exact count is not stable across
the two FP paths even with plain `matmul`, the fallback is the grad_descent
posture — pin monotonic loss decrease and an accuracy FLOOR — and that fallback
should be taken only on evidence, not pre-emptively.

**DEC-CLS-7 — the argparse dogfooding complaint, gitea #187 (RULED
2026-09-17, user): a HYBRID, not a rewrite.** Both examples' own headers
(D-CT1/D-CS1) name the same three ergonomic complaints against the shipped,
fully-dashed `argparse` surface, independently, from actually writing this
epic's two programs. *Ruled: keep the DESIGN* (typed defaults declare an
option's kind once, readers are `Args` methods, `rest()` is the positional
spelling, a declarative `List[Spec]`, a pure `parse`) *and take three
call-site wins from the dream listing*: (1) `parser(prog, about, specs)`
replaces `make` — retired, not aliased. (2) Every option NAME is BARE
(`opt_int("seed", 7, "help")`) — the library adds the dashes itself, both
at `parse`'s match time and `format_help`'s display time, so the two can
never disagree and the RENDERED help text is unaffected. (3) `short`
becomes an OPTIONAL TRAILING parameter (`opt_int("seed", 7, "help", "s")`)
rather than a leading positional that was `""` at nearly every call site.
A name still spelled with its pre-#187 leading dash is a run-time
`ArgError` from `parse` — a half-migrated caller's guard rail, not a
silently-inert option. See `docs/lang/naming.md` R49 for the full naming
argument. Both `examples/classifier_train.velo` and `examples/
classifier_serve.velo` are re-cut onto the hybrid spelling, and this slice
took the opportunity to close the listings' remaining deltas entirely
rather than leave a partial one behind: `classifier_train.velo`'s own
D-CT2..D-CT6 (the positional-argument spelling, `index_of`, `init_model`,
dropping `from sys import args`, and the error-set widening for `parse`'s
and `read_delimited`'s propagated errors) and `classifier_serve.velo`'s own
D-CS2..D-CS8 were EITHER already how the real files read (naming/API
deltas the earlier slices had long since fixed at the root) or, for
D-CS5's ternary specifically, a genuinely independent language gap (gitea
#177) that had ALREADY LANDED but was never back-applied to this file until
now — found while re-cutting for this ruling, fixed at the root rather
than left as a stale delta, per `feedback_fix_dont_go_around`. So every
named delta between either file and its own §1 listing is closed, and
**§1.4 and §1.5 above are now each file's listing, byte for byte**, gated
by the ctest case
`classifier_examples_match_listings` (`tools/check_listing_match.sh`): a
one-character edit to either file or its own listing goes red. See
"§1.4/§1.5 closed" below the C18/C19 histories for the landing commit.

---

## 6. What this round did NOT settle

- **The cost of C1 and C2.** Both are marked Opus and both are estimated from
  their diagnostics and from `docs/tensor-design.md`'s own account of the fence,
  not from a fence-lift probe. The project's rule for exactly this situation is
  to **lift the fence in a throwaway copy first** (`CLAUDE.md`: *"the gate is
  almost never the work; the emitter is, and the compiler will tell you which
  parts if you let it"*). That probe belongs at the top of C1, before any
  design, and it may well reorder this ladder.
- ~~**Whether `@grad`'s loop-emitting VJPs (C7) can keep bit-exactness with
  the unrolled path.**~~ ANSWERED by C7 as **DEC-TM-13**: YES, and nothing
  had to be given up. The three sites that unrolled each emit one statement
  per element that touches ONLY that element, so the loop nest — visiting in
  the same row-major order — performs the identical sequence of operations
  and no iteration's rounding is visible to another. The accumulations that
  really are order-dependent (a `matmul`'s inner product, a `sum`'s
  reduction) are whole-tensor kernel calls this slice never touched. Every
  `grad_*_exact`/`_fd` and `autograd_*` pin passes UNCHANGED, which is the
  evidence rather than the reasoning. Recorded in
  docs/tensor-macro-design.md §9.
- ~~**The division-by-zero semantics for tensor `/` (C3).**~~ ANSWERED by C3
  as **DEC-T-DIV-1**: it FAULTS, with the code, the wording and the statement
  position velo's SCALAR `/` already uses. The IEEE alternative was built in a
  fence-lift copy and worked (parity-clean `inf`/`-nan`); it was refused so
  that one operator does not mean two things depending on whether its operands
  are tensors. Recorded in docs/tensor-design.md.
- **Whether exposing a `Socket`'s fd (G16) is acceptable at all.** The shim
  avoids exposing it to *velo*, which is the recommendation — but if a future
  `os` module (gitea #82) or a capability model (gitea #73) wants a general fd
  surface, that is a policy question this epic should not settle unilaterally.
- **Keep-alive.** The dream serves one request per connection because
  `http.velo` v1 does (DEC-HTTP-5). A classifier endpoint under real load would
  want keep-alive; it is out of scope here and belongs to #55.
- **Performance.** Nothing in this round measured a training run's wall clock,
  and the `perf_smoke` family gates emission time, not training time. Whether a
  1000-term bag of words over 5,574 rows trains in seconds or minutes on the
  4-core travel box is unknown and should be measured at C18, not assumed.
- **Any numbers from an actual trained model.** No model was trained in this
  round; every accuracy in §1 is a placeholder in a listing that does not
  compile.
