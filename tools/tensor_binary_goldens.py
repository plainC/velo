#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Write the golden cases for the elementwise BINARY tensor rows of the surface
census (gitea #1892): `a ** b` (float only), `a // b`, `a % b`, and the methods
`a.maximum(b)` / `a.minimum(b)`.

    tensor_binary_goldens.py > tests/lang_cases/codegen/99_tensor_binary_goldens.velo
    tensor_binary_goldens.py --torch     # also check the references against torch

The references are binary64 and use the standard library only. They follow
velo's SCALAR rules, which is the ruling for `//` and `%`: `a // b` is
`floor(a / b)` (so `1.0 // 0.1` is 10, where Python and torch answer 9) and
`a % b` takes the divisor's sign; `maximum` / `minimum` propagate a NaN and
order the two zeros. A zero divisor is a fault, so no pair divides by zero
here (the hand cases pin the fault). `--torch` prints the worst relative
difference for `**`, `maximum`, `minimum` and `%` (never `//`).

Each case fills two tensors from the pairs, runs one operator and prints the
count of elements outside the tolerance, so the expected output is `0`. An F32
case compares against the reference rounded to F32 once, which is the kernels'
"compute in binary64, narrow at the store" rule.
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tensor_nn_goldens as nn  # noqa: E402

value = nn.value
f32 = nn.f32
TOL = nn.TOL

VALS = [-3.0, -1.5, -0.5, -0.0, 0.0, 0.5, 1.0, 2.0, 2.5, 7.0, 1e10,
        math.inf, -math.inf, math.nan]


def is_odd_int(y):
    return math.isfinite(y) and y == math.floor(y) and abs(y) < 2.0 ** 53 \
        and int(y) % 2 == 1


def pow_c(x, y):
    """C's pow, which Python's math.pow raises through."""
    try:
        return math.pow(x, y)
    except ValueError:
        if x == 0.0 and y < 0.0:
            return math.copysign(math.inf, x) if is_odd_int(y) else math.inf
        return math.nan
    except OverflowError:
        return -math.inf if x < 0.0 and is_odd_int(y) else math.inf


def floordiv(x, y):
    q = x / y
    return q if math.isnan(q) or math.isinf(q) else float(math.floor(q))


def mod(x, y):
    """velo_lang_fmod: fmod, then the divisor's sign."""
    if math.isnan(x) or math.isnan(y) or math.isinf(x):
        return math.nan
    r = math.fmod(x, y)
    if r == 0.0:
        return math.copysign(0.0, y)
    if (y < 0.0) != (r < 0.0):
        r += y
    return r


def maximum(x, y):
    if math.isnan(x):
        return x
    if math.isnan(y):
        return y
    if x == y:
        return y if math.copysign(1.0, x) < 0 else x
    return x if x > y else y


def minimum(x, y):
    if math.isnan(x):
        return x
    if math.isnan(y):
        return y
    if x == y:
        return x if math.copysign(1.0, x) < 0 else y
    return x if x < y else y


def pairs(skip_zero_divisor):
    out = []
    for x in VALS:
        for y in VALS:
            if skip_zero_divisor and y == 0.0:
                continue
            out.append((x, y))
    return out


def case(name, expr, fn, dtype, doc, zero_div):
    ps = pairs(zero_div)
    xs = [p[0] for p in ps]
    ys = [p[1] for p in ps]
    if dtype == "F32":
        xs = [f32(x) for x in xs]
        ys = [f32(y) for y in ys]
        want = [f32(fn(x, y)) for x, y in zip(xs, ys)]
    else:
        want = [fn(x, y) for x, y in zip(xs, ys)]
    out = [f"# @case {name}", '"""m"""', "from math import inf, nan", "",
           "task main() -> int:", f'    """{doc}"""']
    out.append(f"    xs = [{', '.join(value(x) for x in xs)}]")
    out.append(f"    ys = [{', '.join(value(y) for y in ys)}]")
    out.append(f"    want = [{', '.join(value(w) for w in want)}]")
    out.append(f"    mut a = Array[{dtype}](len(xs))")
    out.append(f"    mut b = Array[{dtype}](len(xs))")
    out.append("    for i in range(len(xs)):")
    out.append("        a[i] = xs[i]")
    out.append("        b[i] = ys[i]")
    out.append(f"    r = {expr}")
    out.append("    mut bad = 0")
    out.append("    for i in range(len(xs)):")
    out.append("        w = want[i]")
    out.append("        if w != w:")
    out.append("            if r[i] == r[i]:")
    out.append("                bad = bad + 1")
    out.append("        elif w == inf or w == -inf or w == 0.0:")
    out.append("            if r[i] != w:")
    out.append("                bad = bad + 1")
    out.append(f"        elif abs(r[i] - w) > {TOL[dtype]} * (abs(w) + "
               "abs(xs[i])) + 1e-300:")
    out.append("            bad = bad + 1")
    out.append("    print(bad)")
    out.append("    return 0")
    return "\n".join(out)


def sign_case(name, expr, fn, dtype, doc):
    """The signed zeros are exact: count the elements whose sign bit is wrong
    (a zero answer must carry the reference's sign)."""
    ps = [(x, y) for x in (0.0, -0.0) for y in (0.0, -0.0)]
    xs = [p[0] for p in ps]
    ys = [p[1] for p in ps]
    want = [fn(x, y) for x, y in ps]
    out = [f"# @case {name}", '"""m"""', "from math import copysign", "",
           "task main() -> int:", f'    """{doc}"""']
    out.append(f"    xs = [{', '.join(value(x) for x in xs)}]")
    out.append(f"    ys = [{', '.join(value(y) for y in ys)}]")
    out.append(f"    want = [{', '.join(value(w) for w in want)}]")
    out.append(f"    mut a = Array[{dtype}](len(xs))")
    out.append(f"    mut b = Array[{dtype}](len(xs))")
    out.append("    for i in range(len(xs)):")
    out.append("        a[i] = xs[i]")
    out.append("        b[i] = ys[i]")
    out.append(f"    r = {expr}")
    out.append("    mut bad = 0")
    out.append("    for i in range(len(xs)):")
    out.append("        if copysign(1.0, r[i]) != copysign(1.0, want[i]):")
    out.append("            bad = bad + 1")
    out.append("    print(bad)")
    out.append("    return 0")
    return "\n".join(out)


ROWS = [
    ("pow", "a ** b", pow_c, False,
     "`**` is libm's pow per element: pow(x, 0) and pow(1, y) are 1 even for "
     "a nan, a negative base with a fractional exponent is nan."),
    ("floordiv", "a // b", floordiv, True,
     "`//` is floor(a / b), velo's scalar rule; nan and infinities flow "
     "through."),
    ("mod", "a % b", mod, True,
     "`%` takes the divisor's sign, velo's scalar rule; an infinite dividend "
     "is nan and an infinite divisor leaves a finite dividend (sign "
     "adjusted)."),
    ("maximum", "a.maximum(b)", maximum, False,
     "maximum propagates a nan from either side."),
    ("minimum", "a.minimum(b)", minimum, False,
     "minimum propagates a nan from either side."),
]
CASES = [(f"tb_golden_{n}_{d.lower()}", e, fn, d, doc, z)
         for n, e, fn, z, doc in ROWS for d in ("F64", "F32")]
SIGN = [
    ("tb_golden_maximum_zeros", "a.maximum(b)", maximum, "F64",
     "maximum of two zeros is +0 whichever side holds it."),
    ("tb_golden_minimum_zeros", "a.minimum(b)", minimum, "F64",
     "minimum of two zeros is -0 whichever side holds it."),
]


def write():
    parts = ["# SPDX" + """-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# GENERATED by tools/tensor_binary_goldens.py: do not edit by hand.
# Part of the `codegen` lang-case group, tests/lang_cases/codegen/ (one
# group split across files by concern; velo_case("codegen", name) and every
# tool search the whole directory, and a case name must be unique across
# it). Each case is generated to C, compiled, run and compared to the VM by
# tests/unit/test_lang_codegen_tensor_binary.c; its stdout is the count of
# elements outside the tolerance, so the expectation is `0`."""]
    for name, expr, fn, dtype, doc, z in CASES:
        parts.append(case(name, expr, fn, dtype, doc, z))
    for name, expr, fn, dtype, doc in SIGN:
        parts.append(sign_case(name, expr, fn, dtype, doc))
    sys.stdout.write("\n\n".join(parts) + "\n")


def check_torch():
    import torch
    fns = {"pow": torch.pow, "mod": torch.remainder,
           "maximum": torch.maximum, "minimum": torch.minimum}
    worst = {}
    for n, e, fn, z, _ in ROWS:
        if n not in fns:
            continue
        ps = pairs(z)
        a = torch.tensor([p[0] for p in ps], dtype=torch.float64)
        b = torch.tensor([p[1] for p in ps], dtype=torch.float64)
        got = fns[n](a, b).tolist()
        for (x, y), g in zip(ps, got):
            w = fn(x, y)
            if math.isnan(w) or math.isinf(w) or math.isnan(g):
                if not ((math.isnan(g) and math.isnan(w)) or g == w):
                    print(f"{n}({x}, {y}): torch {g}, here {w}")
                continue
            d = abs(g - w) / (abs(w) + 1e-300)
            worst[n] = max(worst.get(n, 0.0), d)
    print(f"torch {torch.__version__}")
    for k, v in sorted(worst.items()):
        print(f"{k}: worst relative difference {v:.3g}")


if __name__ == "__main__":
    if sys.argv[1:] == ["--torch"]:
        check_torch()
    else:
        write()
