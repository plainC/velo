#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Write the golden cases for the elementwise tensor rows of the surface census
(gitea #1890, #1891): `tan`, `asin`, `acos`, `atan`, `sinh`, `cosh`, `floor`,
`ceil`, `trunc` (#1890), `rsqrt`, `square`, `sign`, `round`, `silu` and
`softplus` (#1891).

    tensor_libm_goldens.py > tests/lang_cases/codegen/99_tensor_libm_goldens.velo
    tensor_libm_goldens.py --torch     # also check every reference against torch

It reuses the case writer of tensor_nn_goldens.py (the same inputs, specials
and tolerances; the references use the standard library only), and `--torch`
prints the worst relative difference per kernel against torch in float64.
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tensor_nn_goldens as nn  # noqa: E402

ieee = nn.ieee


def overflow_to_inf(fn):
    """fn with a Python overflow answered the way C does: a signed infinity."""
    def total(x):
        if math.isnan(x):
            return math.nan
        try:
            return fn(x)
        except OverflowError:
            return math.copysign(math.inf, x) if fn is math.sinh else math.inf
    return total


def whole(fn):
    """floor / ceil / trunc as C's double functions: nan, infinities and zeros
    (sign included) pass through, anything else is an exact integer value."""
    def total(x):
        if math.isnan(x) or math.isinf(x) or x == 0.0:
            return x
        return math.copysign(float(fn(x)), x) if abs(x) < 1.0 and fn(x) == 0 \
            else float(fn(x))
    return total


def rsqrt_ref(x):
    """1 / sqrt(x) as C computes it: a negative argument is nan, a zero is a
    signed infinity, an infinity gives zero."""
    if math.isnan(x) or x < 0.0:
        return math.nan
    if x == 0.0:
        return math.copysign(math.inf, x)
    if math.isinf(x):
        return 0.0
    return 1.0 / math.sqrt(x)


def square_ref(x):
    return x * x


def sign_ref(x):
    """-1, 0 or 1; a nan stays nan and a zero of either sign is 0."""
    if math.isnan(x):
        return x
    return float((x > 0.0) - (x < 0.0))


def round_ref(x):
    """Half to even, as Python's round and C's rint; nan, infinities and
    zeros pass through."""
    if math.isnan(x) or math.isinf(x) or x == 0.0:
        return x
    return float(round(x))


def silu_ref(x):
    """x / (1 + exp(-x)) in torch's operation order; exp overflows to inf."""
    if math.isnan(x):
        return x
    try:
        e = math.exp(-x)
    except OverflowError:
        e = math.inf
    if math.isinf(x) and math.isinf(e):
        return math.nan
    return x / (1.0 + e)


def softplus_ref(x):
    """torch's softplus: x above 20, else log1p(exp(x))."""
    if math.isnan(x):
        return x
    if x > 20.0:
        return x
    return math.log1p(math.exp(x))


tan = ieee(math.tan, lambda x: math.isinf(x))
asin = ieee(math.asin, lambda x: abs(x) > 1.0)
acos = ieee(math.acos, lambda x: abs(x) > 1.0)
atan = ieee(math.atan, lambda x: False)
sinh = overflow_to_inf(math.sinh)
cosh = overflow_to_inf(math.cosh)
floor = whole(math.floor)
ceil = whole(math.ceil)
trunc = whole(math.trunc)

nn.EXTRA.update({
    "rsqrt()": [4.0, 1e-300, 1e300],
    "square()": [1e200, -1e200, 1e-200],
    "sign()": [2.5, -2.5, 1e-300, -1e-300],
    "round()": [0.5, 1.5, 2.5, 3.5, -0.5, -1.5, -2.5, 1e300],
    "silu()": [20.0, -20.0, 100.0, -100.0, 1e-10],
    "softplus()": [19.999, 20.0, 20.001, -20.0, -40.0, 1e-10],
    "tan()": [1.5707963267948966, 100.0, 1e-10],
    "asin()": [1.0, -1.0, 2.0, 1e-10],
    "acos()": [1.0, -1.0, 2.0, 1e-10],
    "atan()": [1e-10, 1e10],
    "sinh()": [1e-10, 700.0, -700.0, 711.0, -711.0],
    "cosh()": [1e-10, 700.0, 711.0, -711.0],
    "floor()": [-2.5, 2.5, -0.5, 0.5, 1e300, -1e300],
    "ceil()": [-2.5, 2.5, -0.5, 0.5, 1e300, -1e300],
    "trunc()": [-2.5, 2.5, -0.5, 0.5, 1e300, -1e300],
})

ROWS = [
    ("tan", tan, "tan; tan(inf) is nan and the pole at pi/2 is a huge finite."),
    ("asin", asin, "asin; an argument outside [-1, 1] is nan."),
    ("acos", acos, "acos; an argument outside [-1, 1] is nan."),
    ("atan", atan, "atan; atan(+-inf) is +-pi/2."),
    ("sinh", sinh, "sinh; it overflows to a signed infinity."),
    ("cosh", cosh, "cosh; it overflows to inf."),
    ("floor", floor, "floor keeps the float format; -0.5 floors to -1."),
    ("ceil", ceil, "ceil keeps the float format; -0.5 ceils to -0."),
    ("trunc", trunc, "trunc rounds toward zero."),
    ("rsqrt", rsqrt_ref, "rsqrt; a zero gives an infinity of its sign, a negative one nan."),
    ("square", square_ref, "square overflows to inf."),
    ("sign", sign_ref, "sign; a nan stays nan and a zero is 0."),
    ("round", round_ref, "round is half to even: 0.5 -> 0, 1.5 -> 2, 2.5 -> 2."),
    ("silu", silu_ref, "silu, x / (1 + exp(-x)); silu(-inf) is nan as C's."),
    ("softplus", softplus_ref,
     "softplus returns x above 20, as torch's does."),
]
CASES = [(f"tl_golden_{n}_{d.lower()}", f"{n}()", fn, d, doc)
         for n, fn, doc in ROWS for d in ("F64", "F32")]


def write():
    parts = ["# SPDX" + """-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# GENERATED by tools/tensor_libm_goldens.py: do not edit by hand.
# Part of the `codegen` lang-case group, tests/lang_cases/codegen/ (one
# group split across files by concern; velo_case("codegen", name) and every
# tool search the whole directory, and a case name must be unique across
# it). Each case is generated to C, compiled, run and compared to the VM by
# tests/unit/test_lang_codegen_tensor_libm.c; its stdout is the count of
# elements outside the tolerance, so the expectation is `0`."""]
    for name, method, fn, dtype, doc in CASES:
        parts.append(nn.elementwise_case(name, method, fn, dtype, doc))
    sys.stdout.write("\n\n".join(parts) + "\n")


def check_torch():
    import torch
    torch_fn = {"silu": torch.nn.functional.silu,
                "softplus": torch.nn.functional.softplus}
    worst = {}
    for name, method, fn, dtype, _ in CASES:
        if dtype != "F64":
            continue
        xs = nn.POINTS + nn.EXTRA.get(method, []) + nn.SPECIAL
        fn_t = torch_fn.get(method[:-2]) or getattr(torch, method[:-2])
        got = fn_t(torch.tensor(xs, dtype=torch.float64)).tolist()
        for x, g in zip(xs, got):
            w = fn(x)
            if method == "sign()" and math.isnan(x):
                # torch answers 0 for a nan, numpy and this kernel nan: a
                # nan must reach the numerical guard, not be erased
                continue
            if math.isnan(w) or math.isinf(w):
                if not ((math.isnan(g) and math.isnan(w)) or g == w):
                    raise SystemExit(f"{method}({x}): torch {g}, here {w}")
                continue
            d = abs(g - w) / (abs(w) + 1e-300)
            worst[method] = max(worst.get(method, 0.0), d)
    print(f"torch {torch.__version__}")
    for k, v in sorted(worst.items()):
        print(f"{k}: worst relative difference {v:.3g}")


if __name__ == "__main__":
    if sys.argv[1:] == ["--torch"]:
        check_torch()
    else:
        write()
