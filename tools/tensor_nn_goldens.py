#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Write the golden cases for the neural-network tensor kernels (gitea #956
K1, #1706; T1-1, #1889): `erf`, `gelu`, `sqrt`, `log2`, ...

    tensor_nn_goldens.py > tests/lang_cases/codegen/99_tensor_nn_goldens.velo
    tensor_nn_goldens.py --torch     # also check every reference against torch

The references are computed here in binary64 with the standard library only
(`math.erf`, `math.exp`, ...), so the file can be regenerated without an ML stack;
`--torch` compares each against torch in float64 and prints the worst
difference per kernel (it writes nothing). Each case fills a tensor from the
inputs, runs one kernel and counts the elements outside the tolerance; an F32
case compares against the reference rounded to F32 once, which is the
kernels' "compute in binary64, narrow at the store" rule. Every case prints
its failure count, so the expected output is `0`.
"""
import math
import struct
import sys

SQRT1_2 = 0.70710678118654752440

# The tolerance per storage format, relative to |want| + |x|: a few ulps of
# the input's size, so a platform libm whose erf differs from this one in the
# last bit still passes where gelu's `1 + erf(...)` cancels (x near -3).
TOL = {"F64": 1e-14, "F32": 3e-7}

# Special values ride every elementwise case.
SPECIAL = [0.0, -0.0, -40.0, 40.0, math.inf, -math.inf, math.nan]
POINTS = [-3.0, -1.5, -0.75, -0.1, 0.001, 0.25, 0.5, 1.0, 1.7, 2.5, 6.0]


def f32(x):
    """x rounded to binary32 once; past binary32's range it is +-inf, as the
    store narrows it."""
    try:
        return struct.unpack("f", struct.pack("f", x))[0]
    except OverflowError:
        return math.copysign(math.inf, x)


def gelu(x):
    """The exact (erf) GELU in torch's operation order."""
    return x * 0.5 * (1.0 + math.erf(x * SQRT1_2))


def gelu_tanh(x):
    """GPT-2's tanh GELU in torch's operation order."""
    k = 1.41421356237309504880 * 1.12837916709551257390 * 0.5  # torch kBeta
    return 0.5 * x * (1.0 + math.tanh(k * (x + 0.044715 * (x * x * x))))


def ieee(fn, nan_domain, pole=None):
    """fn made total the way C's libm is: Python raises where C returns nan
    (domain), -inf (a pole at `pole`) or inf (overflow)."""
    def total(x):
        if math.isnan(x):
            return math.nan
        if pole is not None and x == pole[0]:
            return pole[1]
        if nan_domain(x):
            return math.nan
        try:
            return fn(x)
        except OverflowError:
            return math.inf
    return total


sqrt = ieee(math.sqrt, lambda x: x < 0.0)
log2 = ieee(math.log2, lambda x: x < 0.0, (0.0, -math.inf))
log10 = ieee(math.log10, lambda x: x < 0.0, (0.0, -math.inf))
log1p = ieee(math.log1p, lambda x: x < -1.0, (-1.0, -math.inf))
expm1 = ieee(math.expm1, lambda x: False)
exp2 = ieee(lambda x: 2.0 ** x, lambda x: False)
sin = ieee(math.sin, lambda x: math.isinf(x))
cos = ieee(math.cos, lambda x: math.isinf(x))

# Inputs beyond POINTS that probe an op's own edges: a pole, a tiny argument
# (where `exp(x) - 1` and `log(1 + x)` lose every digit), huge ones.
EXTRA = {
    "sqrt()": [4.0, 1e-300, 1e300],
    "log2()": [8.0, 1e-300],
    "log10()": [1000.0, 1e-300],
    "log1p()": [-1.0, -0.5, 1e-10, -1e-10],
    "expm1()": [1e-10, -1e-10, 700.0],
    "exp2()": [10.0, -10.0, 0.5, 1023.0],
    "sin()": [1e-10, 3.141592653589793, 100.0],
    "cos()": [1e-10, 3.141592653589793, 100.0],
}


def lit(x):
    """A velo float literal for x (finite only)."""
    return repr(float(x))


def value(x):
    """A velo expression for x, specials included."""
    if math.isnan(x):
        return "nan"
    if math.isinf(x):
        return "inf" if x > 0 else "-inf"
    return lit(x)


def elementwise_case(name, method, fn, dtype, doc):
    xs = POINTS + EXTRA.get(method, []) + SPECIAL
    want = [fn(x) for x in xs]
    if dtype == "F32":
        xs = [f32(x) for x in xs]
        want = [f32(fn(x)) for x in xs]
    out = [f"# @case {name}", '"""m"""', "from math import inf, nan", "",
           "task main() -> int:", f'    """{doc}"""']
    out.append(f"    xs = [{', '.join(value(x) for x in xs)}]")
    out.append(f"    want = [{', '.join(value(w) for w in want)}]")
    out.append(f"    mut t = Array[{dtype}](len(xs))")
    out.append("    for i in range(len(xs)):")
    out.append("        t[i] = xs[i]")
    out.append(f"    r = t.{method}")
    out.append("    mut bad = 0")
    out.append("    for i in range(len(xs)):")
    out.append("        w = want[i]")
    out.append("        if w != w:")
    out.append("            if r[i] == r[i]:")
    out.append("                bad = bad + 1")
    out.append("        elif w == inf or w == -inf:")
    out.append("            if r[i] != w:")
    out.append("                bad = bad + 1")
    out.append(f"        elif abs(r[i] - w) > {TOL[dtype]} * (abs(w) + abs(xs[i])) + 1e-300:")
    out.append("            bad = bad + 1")
    out.append("    print(bad)")
    out.append("    return 0")
    return "\n".join(out)


CASES = [
    ("nn_golden_erf_f64", "erf()", math.erf, "F64",
     "erf against Python's math.erf, specials included."),
    ("nn_golden_erf_f32", "erf()", math.erf, "F32",
     "erf at F32: the binary64 answer rounded once."),
    ("nn_golden_gelu_f64", "gelu()", gelu, "F64",
     "The exact GELU, x * 0.5 * (1 + erf(x / sqrt(2))); gelu(-inf) is nan "
     "as torch's is."),
    ("nn_golden_gelu_f32", "gelu()", gelu, "F32",
     "The exact GELU at F32: the binary64 answer rounded once."),
    ("nn_golden_gelu_tanh_f64", 'gelu(approximate="tanh")', gelu_tanh, "F64",
     "GPT-2's tanh GELU, 0.5 x (1 + tanh(sqrt(2/pi) (x + 0.044715 x^3)))."),
    ("nn_golden_gelu_tanh_f32", 'gelu(approximate="tanh")', gelu_tanh, "F32",
     "The tanh GELU at F32: the binary64 answer rounded once."),
    ("nn_golden_sqrt_f64", "sqrt()", sqrt, "F64",
     "sqrt; a negative element is nan, as libm's is."),
    ("nn_golden_sqrt_f32", "sqrt()", sqrt, "F32",
     "sqrt; a negative element is nan, as libm's is."),
    ("nn_golden_log2_f64", "log2()", log2, "F64",
     "log2; log2(0) is -inf and a negative element is nan."),
    ("nn_golden_log2_f32", "log2()", log2, "F32",
     "log2; log2(0) is -inf and a negative element is nan."),
    ("nn_golden_log10_f64", "log10()", log10, "F64",
     "log10; log10(0) is -inf and a negative element is nan."),
    ("nn_golden_log10_f32", "log10()", log10, "F32",
     "log10; log10(0) is -inf and a negative element is nan."),
    ("nn_golden_log1p_f64", "log1p()", log1p, "F64",
     "log1p; log1p(-1) is -inf, below -1 nan, and a tiny x keeps its digits."),
    ("nn_golden_log1p_f32", "log1p()", log1p, "F32",
     "log1p; log1p(-1) is -inf, below -1 nan, and a tiny x keeps its digits."),
    ("nn_golden_expm1_f64", "expm1()", expm1, "F64",
     "expm1; a tiny x keeps its digits, expm1(-inf) is -1."),
    ("nn_golden_expm1_f32", "expm1()", expm1, "F32",
     "expm1; a tiny x keeps its digits, expm1(-inf) is -1."),
    ("nn_golden_exp2_f64", "exp2()", exp2, "F64",
     "exp2; exp2(-inf) is 0 and exp2(inf) is inf."),
    ("nn_golden_exp2_f32", "exp2()", exp2, "F32",
     "exp2; exp2(-inf) is 0 and exp2(inf) is inf."),
    ("nn_golden_sin_f64", "sin()", sin, "F64",
     "sin; sin(inf) is nan."),
    ("nn_golden_sin_f32", "sin()", sin, "F32",
     "sin; sin(inf) is nan."),
    ("nn_golden_cos_f64", "cos()", cos, "F64",
     "cos; cos(inf) is nan."),
    ("nn_golden_cos_f32", "cos()", cos, "F32",
     "cos; cos(inf) is nan."),
]

def softmax_lanes(rows, axis, causal):
    """softmax of a list-of-rows matrix along axis, torch's semantics; the
    causal mask keeps column j of row i when j <= i + (C - R)."""
    r, c = len(rows), len(rows[0])
    out = [[0.0] * c for _ in range(r)]
    lanes = range(r) if axis == 1 else range(c)
    for lane in lanes:
        n = c if axis == 1 else r
        keep = lane + (c - r) + 1 if causal else n
        at = (lambda j: (lane, j)) if axis == 1 else (lambda j: (j, lane))
        xs = [rows[at(j)[0]][at(j)[1]] for j in range(keep)]
        m = -math.inf
        for x in xs:
            if x > m:
                m = x
        e = []
        for x in xs:
            try:
                e.append(math.exp(x - m))
            except (ValueError, OverflowError):
                e.append(math.nan)
            if math.isnan(x - m):
                e[-1] = math.nan
        total = 0.0
        for v in e:
            total += v
        for j in range(n):
            i0, j0 = at(j)
            out[i0][j0] = e[j] / total if j < keep else 0.0
    return out


SOFTMAX_ROWS = [
    [0.5, -1.25, 3.0, 0.0, 2.5],
    [10.0, 10.0, 10.0, -10.0, 1e-3],
    [1000.0, 999.0, -1000.0, 0.0, 998.5],
    [-0.3, 0.7, -2.2, 4.1, 0.05],
]
SOFTMAX_SPECIAL = [
    [math.inf, 1.0, 2.0],
    [-math.inf, -math.inf, -math.inf],
    [-math.inf, 0.0, 1.0],
    [math.nan, 1.0, 2.0],
]


def softmax_case(name, rows, dtype, axis, causal, doc):
    """A rank-2 softmax golden: every element, and every kept lane's sum."""
    if dtype == "F32":
        rows = [[f32(x) for x in row] for row in rows]
    want = softmax_lanes(rows, axis, causal)
    if dtype == "F32":
        want = [[f32(x) for x in row] for row in want]
    r, c = len(rows), len(rows[0])
    flat = [x for row in rows for x in row]
    wflat = [x for row in want for x in row]
    kw = f"axis={axis}" + (", causal=True" if causal else "")
    out = [f"# @case {name}", '"""m"""', "from math import inf, nan", "",
           "task main() -> int:", f'    """{doc}"""']
    out.append(f"    xs = [{', '.join(value(x) for x in flat)}]")
    out.append(f"    want = [{', '.join(value(w) for w in wflat)}]")
    out.append(f"    r = {r}")
    out.append(f"    c = {c}")
    out.append(f"    mut t = Tensor[{dtype}](r, c)")
    out.append("    for i in range(r):")
    out.append("        for j in range(c):")
    out.append("            t[i, j] = xs[i * c + j]")
    out.append(f"    p = t.softmax({kw})")
    out.append("    mut bad = 0")
    out.append("    for i in range(r):")
    out.append("        for j in range(c):")
    out.append("            w = want[i * c + j]")
    out.append("            g = p[i, j]")
    out.append("            if w != w:")
    out.append("                if g == g:")
    out.append("                    bad = bad + 1")
    out.append(f"            elif abs(g - w) > {TOL[dtype]} * 4.0 * (abs(w) + 1e-300):")
    out.append("                bad = bad + 1")
    lanes, n = (r, c) if axis == 1 else (c, r)
    out.append(f"    for lane in range({lanes}):")
    out.append("        mut total = 0.0")
    out.append(f"        for k in range({n}):")
    pos = "p[lane, k]" if axis == 1 else "p[k, lane]"
    out.append(f"            total = total + {pos}")
    out.append(f"        if total == total and abs(total - 1.0) > {TOL[dtype]} * {n}.0 * 4.0:")
    out.append("            bad = bad + 1")
    out.append("    print(bad)")
    out.append("    return 0")
    return "\n".join(out)


SOFTMAX_CASES = [
    ("nn_golden_softmax_rows_f64", SOFTMAX_ROWS, "F64", 1, False,
     "softmax along each row: every element and every row sum."),
    ("nn_golden_softmax_rows_f32", SOFTMAX_ROWS, "F32", 1, False,
     "softmax along each row at F32: the binary64 answer rounded once."),
    ("nn_golden_softmax_cols_f64", SOFTMAX_ROWS, "F64", 0, False,
     "softmax down each column."),
    ("nn_golden_softmax_causal_f64", SOFTMAX_ROWS, "F64", 1, True,
     "A causal mask on a [4, 5]: row i keeps columns j <= i + 1."),
    ("nn_golden_softmax_special_f64", SOFTMAX_SPECIAL, "F64", 1, False,
     "+inf, an all -inf lane and a nan lane answer nan as torch's do; one "
     "-inf element answers 0."),
]


RMS_DEFAULT_EPS = {"F64": 2.220446049250313e-16, "F32": 1.1920928955078125e-07}


def norm_rows(rows, g, b, eps):
    """layer_norm (b given) or rms_norm (b None) of each row, torch's
    formula: (x - mean) / sqrt(var + eps) * g + b with the biased variance,
    or x / sqrt(mean(x^2) + eps) * g; every sum in increasing position."""
    out = []
    for row in rows:
        d = len(row)
        mean = 0.0
        if b is not None:
            for x in row:
                mean += x
            mean /= d
        acc = 0.0
        for x in row:
            acc += (x - mean) * (x - mean)
        inv = 1.0 / math.sqrt(acc / d + eps)
        r = []
        for j, x in enumerate(row):
            v = (x - mean) * inv * g[j]
            if b is not None:
                v += b[j]
            r.append(v)
        out.append(r)
    return out


NORM_ROWS = [
    [0.5, -1.25, 3.0, 0.0, 2.5],
    [10.0, 10.0, 10.0, 10.0, 10.0],
    [1e6, 1e6 + 1.0, 1e6 - 2.0, 1e6 + 0.5, 1e6],
    [-0.3, 0.7, -2.2, 4.1, 0.05],
    [math.inf, 1.0, 2.0, 3.0, 4.0],
    [math.nan, 1.0, 2.0, 3.0, 4.0],
]
NORM_G = [1.0, 0.5, -2.0, 1.5, 0.25]
NORM_B = [0.0, 0.1, -0.2, 3.0, -1.0]


def norm_case(name, dtype, layer, eps, doc):
    """A rank-2 layer_norm / rms_norm golden, every element."""
    rows, g, b = NORM_ROWS, NORM_G, NORM_B
    if dtype == "F32":
        rows = [[f32(x) for x in row] for row in rows]
        g = [f32(x) for x in g]
        b = [f32(x) for x in b]
    use_eps = eps if eps is not None else (
        1e-5 if layer else RMS_DEFAULT_EPS[dtype])
    want = norm_rows(rows, g, b if layer else None, use_eps)
    if dtype == "F32":
        want = [[f32(x) for x in row] for row in want]
    r, c = len(rows), len(rows[0])
    flat = [x for row in rows for x in row]
    wflat = [x for row in want for x in row]
    args = "g, b" if layer else "g"
    if eps is not None:
        args += f", eps={eps!r}"
    out = [f"# @case {name}", '"""m"""', "from math import inf, nan", "",
           "task main() -> int:", f'    """{doc}"""']
    out.append(f"    xs = [{', '.join(value(x) for x in flat)}]")
    out.append(f"    gs = [{', '.join(value(x) for x in g)}]")
    out.append(f"    bs = [{', '.join(value(x) for x in b)}]")
    out.append(f"    want = [{', '.join(value(w) for w in wflat)}]")
    out.append(f"    r = {r}")
    out.append(f"    c = {c}")
    out.append(f"    mut t = Tensor[{dtype}](r, c)")
    out.append(f"    mut g = Array[{dtype}](c)")
    out.append(f"    mut b = Array[{dtype}](c)")
    out.append("    for j in range(c):")
    out.append("        g[j] = gs[j]")
    out.append("        b[j] = bs[j]")
    out.append("        for i in range(r):")
    out.append("            t[i, j] = xs[i * c + j]")
    out.append(f"    p = t.{'layer_norm' if layer else 'rms_norm'}({args})")
    out.append("    mut bad = 0")
    out.append("    for i in range(r):")
    out.append("        for j in range(c):")
    out.append("            w = want[i * c + j]")
    out.append("            v = p[i, j]")
    out.append("            if w != w:")
    out.append("                if v == v:")
    out.append("                    bad = bad + 1")
    out.append(f"            elif abs(v - w) > {TOL[dtype]} * 8.0 * (abs(w) + 1.0):")
    out.append("                bad = bad + 1")
    out.append("    print(bad)")
    out.append("    return 0")
    return "\n".join(out)


NORM_CASES = [
    ("nn_golden_layer_norm_bert_f64", "F64", True, 1e-12,
     "BERT's layer_norm (eps 1e-12): a constant row gives the shift; an inf "
     "or a nan row gives nan."),
    ("nn_golden_layer_norm_default_f32", "F32", True, None,
     "layer_norm with torch's default eps 1e-5, at F32."),
    ("nn_golden_rms_norm_default_f64", "F64", False, None,
     "rms_norm with torch's default eps, the format's machine epsilon."),
    ("nn_golden_rms_norm_f32", "F32", False, 1e-06,
     "rms_norm with Llama's eps 1e-6, at F32."),
]


TAKE_TABLE = [[0.5, -1.25, 3.0], [math.inf, -0.0, 1e-300],
              [math.nan, 7.0, -2.5], [1e30, -1e30, 0.1]]
TAKE_IDS = [3, 0, -1, 2, 1, -4, 3]


def take_case(name, dtype, doc):
    """An embedding lookup: the rows at the ids, copied exactly (nan, -0
    and inf included), against Python's own indexing."""
    table = TAKE_TABLE
    if dtype == "F32":
        table = [[f32(x) for x in row] for row in table]
    want = [table[i] for i in TAKE_IDS]
    r, c = len(table), len(table[0])
    flat = [x for row in table for x in row]
    wflat = [x for row in want for x in row]
    out = [f"# @case {name}", '"""m"""', "from math import inf, nan", "",
           "task main() -> int:", f'    """{doc}"""']
    out.append(f"    xs = [{', '.join(value(x) for x in flat)}]")
    out.append(f"    want = [{', '.join(value(w) for w in wflat)}]")
    out.append(f"    ids = [{', '.join(str(i) for i in TAKE_IDS)}]")
    out.append(f"    mut t = Tensor[{dtype}]({r}, {c})")
    out.append(f"    for i in range({r}):")
    out.append(f"        for j in range({c}):")
    out.append(f"            t[i, j] = xs[i * {c} + j]")
    out.append("    e = t.take(ids)")
    out.append("    mut bad = 0")
    out.append("    for i in range(len(ids)):")
    out.append(f"        for j in range({c}):")
    out.append(f"            w = want[i * {c} + j]")
    out.append("            v = e[i, j]")
    out.append("            if w != w:")
    out.append("                if v == v:")
    out.append("                    bad = bad + 1")
    out.append("            elif v != w or str(v) != str(w):")
    out.append("                bad = bad + 1")
    out.append("    print(bad, len(e))")
    out.append("    return 0")
    return "\n".join(out)


def rank_key(xs):
    """max/argmax/top_k's order: a NaN above every number, then larger
    first, then the lower position (torch leaves ties unspecified)."""
    return lambda i: (0 if math.isnan(xs[i]) else 1,
                      0.0 if math.isnan(xs[i]) else -xs[i], i)


SELECT_XS = [0.25, 3.0, -1.0, 3.0, math.nan, -math.inf, 2.0, 3.0, 0.0,
             -0.0, 1e30, math.nan, 2.0, -2.5, 1e30]


def select_case(name, dtype, doc):
    """max, argmax and top_k for every k, against Python's sort."""
    xs = SELECT_XS if dtype != "F32" else [f32(x) for x in SELECT_XS]
    n = len(xs)
    order = sorted(range(n), key=rank_key(xs))
    out = [f"# @case {name}", '"""m"""', "from math import inf, nan", "",
           "task main() -> int:", f'    """{doc}"""']
    out.append(f"    xs = [{', '.join(value(x) for x in xs)}]")
    out.append(f"    order = [{', '.join(str(i) for i in order)}]")
    out.append(f"    mut t = Array[{dtype}](len(xs))")
    out.append("    for i in range(len(xs)):")
    out.append("        t[i] = xs[i]")
    out.append("    mut bad = 0")
    out.append(f"    if t.argmax() != {order[0]}:")
    out.append("        bad = bad + 1")
    out.append("    m = t.max()")
    out.append("    if m == m:")
    out.append("        bad = bad + 1")
    out.append("    for k in range(len(xs) + 1):")
    out.append("        got = t.top_k(k)")
    out.append("        if len(got) != k:")
    out.append("            bad = bad + 1")
    out.append("        for i in range(len(got)):")
    out.append("            if got[i] != order[i]:")
    out.append("                bad = bad + 1")
    out.append("    finite = t.take([0, 1, 2, 3, 6, 7, 8, 9, 10, 12, 13, 14])")
    fin = [xs[i] for i in [0, 1, 2, 3, 6, 7, 8, 9, 10, 12, 13, 14]]
    fo = sorted(range(len(fin)), key=rank_key(fin))
    out.append(f"    if finite.max() != {value(fin[fo[0]])} or finite.argmax() != {fo[0]}:")
    out.append("        bad = bad + 1")
    out.append(f"    if finite.top_k(3) != [{', '.join(str(i) for i in fo[:3])}]:")
    out.append("        bad = bad + 1")
    out.append("    print(bad)")
    out.append("    return 0")
    return "\n".join(out)


def normalize_rows(rows, eps):
    """torch's F.normalize(p=2) along each row: x / max(||x||, eps)."""
    out = []
    for row in rows:
        acc = 0.0
        for x in row:
            acc += x * x
        d = math.sqrt(acc)
        if not d >= eps:
            d = d if math.isnan(d) else eps
        out.append([x / d for x in row])
    return out


NORMALIZE_ROWS = [
    [3.0, 4.0, 0.0, 0.0],
    [0.0, 0.0, 0.0, 0.0],
    [1e-20, -1e-20, 0.0, 0.0],
    [-0.3, 0.7, -2.2, 4.1],
    [math.nan, 1.0, 2.0, 3.0],
]


def normalize_case(name, dtype, eps, doc):
    rows = NORMALIZE_ROWS
    if dtype == "F32":
        rows = [[f32(x) for x in row] for row in rows]
    want = normalize_rows(rows, 1e-12 if eps is None else eps)
    if dtype == "F32":
        want = [[f32(x) for x in row] for row in want]
    r, c = len(rows), len(rows[0])
    flat = [x for row in rows for x in row]
    wflat = [x for row in want for x in row]
    arg = "" if eps is None else f"eps={eps!r}"
    out = [f"# @case {name}", '"""m"""', "from math import inf, nan", "",
           "task main() -> int:", f'    """{doc}"""']
    out.append(f"    xs = [{', '.join(value(x) for x in flat)}]")
    out.append(f"    want = [{', '.join(value(w) for w in wflat)}]")
    out.append(f"    mut t = Tensor[{dtype}]({r}, {c})")
    out.append(f"    for i in range({r}):")
    out.append(f"        for j in range({c}):")
    out.append(f"            t[i, j] = xs[i * {c} + j]")
    out.append(f"    p = t.normalize({arg})")
    out.append("    mut bad = 0")
    out.append(f"    for i in range({r}):")
    out.append(f"        for j in range({c}):")
    out.append(f"            w = want[i * {c} + j]")
    out.append("            v = p[i, j]")
    out.append("            if w != w:")
    out.append("                if v == v:")
    out.append("                    bad = bad + 1")
    out.append(f"            elif abs(v - w) > {TOL[dtype]} * 4.0 * (abs(w) + 1e-300):")
    out.append("                bad = bad + 1")
    out.append("    print(bad)")
    out.append("    return 0")
    return "\n".join(out)


MV_M = [[0.1, -2.5, 3.25, 1e-3], [7.0, 0.0, -0.3, 2.0],
        [1e10, 1.0, -1e10, 0.5]]
MV_V = [0.7, -1.1, 2.3, 4.0]


def matvec_case(name, dtype, doc):
    """[M, K] @ [K]: each element summed over k = 0, 1, ... in one binary64,
    rounded once, matmul's own contract, so the reference is exact."""
    m, v = MV_M, MV_V
    if dtype == "F32":
        m = [[f32(x) for x in row] for row in m]
        v = [f32(x) for x in v]
    want = []
    for row in m:
        acc = 0.0
        for a, b in zip(row, v):
            acc += a * b
        want.append(f32(acc) if dtype == "F32" else acc)
    r, c = len(m), len(v)
    flat = [x for row in m for x in row]
    out = [f"# @case {name}", '"""m"""', "", "task main() -> int:",
           f'    """{doc}"""']
    out.append(f"    xs = [{', '.join(value(x) for x in flat)}]")
    out.append(f"    vs = [{', '.join(value(x) for x in v)}]")
    out.append(f"    want = [{', '.join(value(x) for x in want)}]")
    out.append(f"    mut a = Tensor[{dtype}, [{r}, {c}]]()")
    out.append(f"    mut x = Array[{dtype}]({c})")
    out.append(f"    for j in range({c}):")
    out.append("        x[j] = vs[j]")
    out.append(f"        for i in range({r}):")
    out.append(f"            a[i, j] = xs[i * {c} + j]")
    out.append("    y = a.matmul(x)")
    out.append("    mut bad = 0")
    out.append(f"    for i in range({r}):")
    out.append("        if y[i] != want[i]:")
    out.append("            bad = bad + 1")
    out.append("    print(bad)")
    out.append("    return 0")
    return "\n".join(out)


# The generated file's own license line, split so this script has one.
HEADER = "# SPDX" + """-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# GENERATED by tools/tensor_nn_goldens.py: edit the script, not this file.
# Part of the `codegen` lang-case group, tests/lang_cases/codegen/ (one
# group split across files by concern; velo_case("codegen", name) and every
# tool search the whole directory, and a case name must be unique across
# it). Each case is generated to C, compiled, run and compared to the VM by
# tests/unit/test_lang_codegen_tensor_nn.c. This file: the neural-network
# tensor kernels (gitea #956 K1) against binary64 references computed by
# the script; each case prints its count of elements out of tolerance.
"""


def write():
    parts = [HEADER]
    for name, method, fn, dtype, doc in CASES:
        parts.append(elementwise_case(name, method, fn, dtype, doc))
    for name, rows, dtype, axis, causal, doc in SOFTMAX_CASES:
        parts.append(softmax_case(name, rows, dtype, axis, causal, doc))
    for name, dtype, layer, eps, doc in NORM_CASES:
        parts.append(norm_case(name, dtype, layer, eps, doc))
    parts.append(take_case("nn_golden_take_f64", "F64",
                           "Rows by id, negative ids from the end, exact."))
    parts.append(take_case("nn_golden_take_f32", "F32",
                           "Rows by id at F32: a copy, nothing rounds."))
    parts.append(select_case(
        "nn_golden_select_f64", "F64",
        "max, argmax and every top_k: a NaN ranks first, ties go to the "
        "lower position."))
    parts.append(select_case("nn_golden_select_f32", "F32",
                             "The same order at F32."))
    parts.append(normalize_case(
        "nn_golden_normalize_f64", "F64", None,
        "x / max(||x||, 1e-12) per row: a zero row stays zero, a tiny one "
        "is divided by eps, a nan row is nan."))
    parts.append(normalize_case("nn_golden_normalize_eps_f32", "F32", 0.5,
                                "normalize with eps=0.5 at F32."))
    parts.append(matvec_case(
        "nn_golden_matvec_f64", "F64",
        "The matrix-vector product, exactly the k-order sum (a 1e10 row "
        "cancels)."))
    parts.append(matvec_case("nn_golden_matvec_f32", "F32",
                             "The same at F32: one binary64 sum, rounded "
                             "once."))
    sys.stdout.write("\n\n".join(parts) + "\n")


def check_torch():
    import torch
    fns = {
        "erf()": torch.erf,
        "gelu()": torch.nn.functional.gelu,
        'gelu(approximate="tanh")':
            lambda t: torch.nn.functional.gelu(t, approximate="tanh"),
    }
    fns.update({m: getattr(torch, m[:-2]) for m in EXTRA})
    worst = {}
    for name, method, fn, dtype, _ in CASES:
        if dtype != "F64":
            continue
        xs = POINTS + EXTRA.get(method, []) + SPECIAL
        got = fns[method](torch.tensor(xs, dtype=torch.float64)).tolist()
        for x, g in zip(xs, got):
            w = fn(x)
            if math.isnan(w) or math.isinf(w):
                ok = (math.isnan(g) and math.isnan(w)) or g == w
                if not ok:
                    raise SystemExit(f"{method}({x}): torch {g}, here {w}")
                continue
            d = abs(g - w) / (abs(w) + 1e-300)
            worst[method] = max(worst.get(method, 0.0), d)
    for name, rows, dtype, axis, causal, _ in SOFTMAX_CASES:
        if dtype != "F64":
            continue
        t = torch.tensor(rows, dtype=torch.float64)
        if causal:
            r, c = t.shape
            mask = torch.ones(r, c, dtype=torch.bool).triu(c - r + 1)
            t = t.masked_fill(mask, -math.inf)
        got = torch.softmax(t, axis).tolist()
        want = softmax_lanes(rows, axis, causal)
        for grow, wrow in zip(got, want):
            for g, w in zip(grow, wrow):
                if math.isnan(w) or math.isnan(g):
                    if not (math.isnan(w) and math.isnan(g)):
                        raise SystemExit(f"{name}: torch {g}, here {w}")
                    continue
                d = abs(g - w) / (abs(w) + 1e-300)
                worst["softmax"] = max(worst.get("softmax", 0.0), d)
    F = torch.nn.functional
    for name, dtype, layer, eps, _ in NORM_CASES:
        if dtype != "F64":
            continue
        t = torch.tensor(NORM_ROWS, dtype=torch.float64)
        g = torch.tensor(NORM_G, dtype=torch.float64)
        bt = torch.tensor(NORM_B, dtype=torch.float64)
        d = (len(NORM_G),)
        if layer:
            got = F.layer_norm(t, d, g, bt, 1e-5 if eps is None else eps)
        else:
            got = F.rms_norm(t, d, g, eps)
        use = eps if eps is not None else (1e-5 if layer else
                                           RMS_DEFAULT_EPS[dtype])
        want = norm_rows(NORM_ROWS, NORM_G, NORM_B if layer else None, use)
        key = "layer_norm" if layer else "rms_norm"
        for grow, wrow in zip(got.tolist(), want):
            for gv, wv in zip(grow, wrow):
                if math.isnan(wv) or math.isnan(gv):
                    if not (math.isnan(wv) and math.isnan(gv)):
                        raise SystemExit(f"{name}: torch {gv}, here {wv}")
                    continue
                dd = abs(gv - wv) / (abs(wv) + 1.0)
                worst[key] = max(worst.get(key, 0.0), dd)
    t = torch.tensor(NORMALIZE_ROWS, dtype=torch.float64)
    got = torch.nn.functional.normalize(t, dim=1).tolist()
    for grow, wrow in zip(got, normalize_rows(NORMALIZE_ROWS, 1e-12)):
        for gv, wv in zip(grow, wrow):
            if math.isnan(wv) or math.isnan(gv):
                if not (math.isnan(wv) and math.isnan(gv)):
                    raise SystemExit(f"normalize: torch {gv}, here {wv}")
                continue
            dd = abs(gv - wv) / (abs(wv) + 1e-300)
            worst["normalize"] = max(worst.get("normalize", 0.0), dd)
    v = torch.tensor(SELECT_XS, dtype=torch.float64)
    if int(v.argmax()) != sorted(range(len(SELECT_XS)),
                                 key=rank_key(SELECT_XS))[0]:
        raise SystemExit("argmax: torch disagrees")
    print(f"torch {torch.__version__}")
    for k, v in sorted(worst.items()):
        print(f"{k}: worst relative difference {v:.3g}")


if __name__ == "__main__":
    if sys.argv[1:] == ["--torch"]:
        check_torch()
    else:
        write()
