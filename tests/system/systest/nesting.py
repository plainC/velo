# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""System-test group nesting_limit: the depth and operator-chain limits (a
deep program is a parse error, never a crash) and the small-stack walker and
fold rows. Moved verbatim out of systest/cli.py."""

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

from . import common
from .common import (SYSTEM_TEST_DIR, TEXT_UTF8, _caged, _mem_capped,
    run_capped, t, timeout_note)


def _nesting_program(expr):
    """A one-statement program printing @p expr (gitea #611 rows)."""
    return ('"""m"""\n\n\ntask main() -> int:\n    """d"""\n'
            f"    print(str({expr}))\n    return 0\n")


def _nested_list(depth):
    return "[" * depth + "1" + "]" * depth


# (name, generated source, want_rc, required stdout+stderr patterns). gitea
# #611: the parser's ONE nesting limit (VELO_LANG_MAX_NESTING = 256,
# docs/lang/README.md "Nesting depth"). The 10,000-deep rows must give a
# diagnostic, never overflow the C stack (a SIGSEGV); the boundary pair
# pins the limit's exact edge: `print(str(len(<251 brackets>)))` nests 256
# levels counting the task body, the statement and the three call
# arguments, one more bracket is level 257.
NESTING_LIMIT_DIAG = r"nesting too deep: more than 256 levels"
NESTING_LIMIT_TEST_CASES = [
    ("nesting_limit_list_10k",
     _nesting_program(f"len({_nested_list(10000)})"), 1,
     [NESTING_LIMIT_DIAG]),
    ("nesting_limit_paren_10k",
     _nesting_program("(" * 10000 + "1" + ")" * 10000), 1,
     [NESTING_LIMIT_DIAG]),
    ("nesting_limit_neg_10k", _nesting_program("-" * 10000 + "1"), 1,
     [NESTING_LIMIT_DIAG]),
    ("nesting_limit_not_10k", _nesting_program("not " * 10000 + "True"), 1,
     [NESTING_LIMIT_DIAG]),
    ("nesting_limit_pow_10k", _nesting_program("**".join(["1"] * 10000)), 1,
     [NESTING_LIMIT_DIAG]),
    ("nesting_limit_type_10k",
     '"""m"""\n\n\ntask main() -> int:\n    """d"""\n'
     "    x: " + "List[" * 10000 + "int" + "]" * 10000 + " = []\n"
     "    print(str(len(x)))\n    return 0\n", 1, [NESTING_LIMIT_DIAG]),
    ("nesting_limit_pattern_10k",
     '"""m"""\n\n\nstruct A:\n    """s"""\n    v: int\n\n\n'
     'task main() -> int:\n    """d"""\n    x: int = 1\n    match x:\n'
     "        case " + "A(" * 10000 + "1" + ")" * 10000 + ":\n"
     "            print(\"a\")\n        case _:\n            print(\"b\")\n"
     "    return 0\n", 1, [NESTING_LIMIT_DIAG]),
    ("nesting_limit_edge_257",
     _nesting_program(f"len({_nested_list(252)})"), 1,
     [NESTING_LIMIT_DIAG]),
    ("nesting_limit_edge_256_runs",
     _nesting_program(f"len({_nested_list(251)})"), 0, [r"^1$"]),
]

# gitea #637 (after #624): a flat left-associative chain is a tree as deep as
# it is long, but the front end and the VM follow its spine in a loop, so it
# has its own limit (VELO_LANG_MAX_CHAIN = 100,000 operators) and does not
# count against the 256-level nesting budget. The run rows are the VM (`--quiet`);
# the 10k / 50k rows would overflow the checker's C stack (~810 terms under
# ASan) without the bound (#624). The native backend still recurses, so a
# chain past VELO_AST_RECURSIVE_CHAIN_MAX = 256 operators is DECLINED by its
# gate (`--emit-c` exits 1, "cannot natively compile"), and the edge pair
# 256 / 257 operators pins that line.
def _stacked_chain(levels, ops=250):
    """-( -( chain + 1 ... ) + 1 ... ): short chains stacked through
    unary nodes, each level adding `ops` spine nodes to the tree depth."""
    e = " + ".join(["1"] * (ops + 1))
    for _ in range(levels):
        e = "-(" + e + ")" + " + 1" * ops
    return e


# The shapes that reached a still-recursive walker at 100,000 operators in
# review (gitea #637): the constant fold (`@compile_assert`), a generator that
# owes a close (gen plan), an element-wise tensor chain (fusion), and a chain
# of a struct's `__add__` (rewritten to nested method calls).
_HDR = '"""m"""\n\n\n'
CHAIN_FOLD_SOURCE = (
    '"""m"""\n\n@compile_assert(' + " + ".join(["1"] * 100000)
    + ' == 100000, "sum")\n\n\ntask main() -> int:\n    """d"""\n'
    "    print(\"ok\")\n    return 0\n")
CHAIN_GEN_SOURCE = (
    _HDR + "task g(x: int) -> yields int:\n    \"\"\"d\"\"\"\n"
    "    defer:\n        print(\"closed\")\n"
    "    yield " + " + ".join(["x"] * 50000) + "\n\n\n"
    "task main() -> int:\n    \"\"\"d\"\"\"\n    for v in g(1):\n"
    "        print(str(v))\n        break\n    return 0\n")
CHAIN_DUNDER_SOURCE = (
    _HDR + "struct V:\n    \"\"\"s\"\"\"\n    n: int\n\n"
    "    def __add__(self, o: V) -> V:\n        \"\"\"d\"\"\"\n"
    "        return V(self.n + o.n)\n\n\n"
    "task main() -> int:\n    \"\"\"d\"\"\"\n    x = V(1)\n"
    "    y = " + " + ".join(["x"] * 400) + "\n    print(str(y.n))\n"
    "    return 0\n")

_ASSERT_MAIN = '\n\n\ntask main() -> int:\n    """d"""\n    print("ok")\n    return 0\n'


def _assert_program(expr, want):
    return ('"""m"""\n\n@compile_assert(' + expr + " == " + str(want)
            + ', "x")' + _ASSERT_MAIN)


CHAIN_ASSERT_AND_SOURCE = (
    '"""m"""\n\n@compile_assert(' + " and ".join(["True"] * 99000)
    + ', "x")' + _ASSERT_MAIN)
CHAIN_ASSERT_INT_AND_SOURCE = _assert_program(
    "0 + (" + " and ".join(["1"] * 99000) + ")", 1)
CHAIN_ASSERT_LEAD_AND_SOURCE = _assert_program(
    "(1 and 1)" + " + 1" * 300, 301)
CHAIN_STACKED_MACRO_SOURCE = (
    '"""m"""\nfrom ast import *\n\n\n@macro\ntask _echo(td: TaskDecl) -> '
    'List[TaskDecl]:\n    """d"""\n    sib: TaskDecl = TaskDecl(td.name + '
    '"_sib", td.params, td.has_ret, td.ret_type, td.body, td.doc)\n    '
    'return [sib]\n\n\n@_echo\ntask big(a: int) -> int:\n    """d"""\n'
    "    return " + _stacked_chain(60, 250).replace("1", "a") + "\n\n\n"
    'task main() -> int:\n    """d"""\n    print(str(big_sib(1) == big(1)))\n'
    "    return 0\n")

_STR_CHAIN_TERMS = ["x" if i % 3 else "yz" for i in range(3000)]
STR_CHAIN_CONTENT_SOURCE = _nesting_program(
    "(" + " + ".join('"%s"' % w for w in _STR_CHAIN_TERMS) + ') == "'
    + "".join(_STR_CHAIN_TERMS) + '"')
STR_CHAIN_ORDER_SOURCE = (
    '"""m"""\n\n\ntask tag(s: str) -> str:\n    """d"""\n    print(s)\n'
    '    return s\n\n\ntask main() -> int:\n    """d"""\n    r = tag("1") + '
    'tag("2") + tag("3") + (tag("4") + tag("5")) + tag("6")\n    print(r)\n'
    '    return 0\n')

CHAIN_LIMIT_DIAG = (r"expression too deep: an operator chain .* passes 100000 "
                    r"operators")
CHAIN_RUN_TEST_CASES = [
    ("chain_run_add_10k", _nesting_program(" + ".join(["1"] * 10000)), 0,
     [r"^10000$"]),
    ("chain_run_add_50k", _nesting_program(" + ".join(["1"] * 50000)), 0,
     [r"^50000$"]),
    ("chain_run_sub_mul_mixed_20k",
     _nesting_program(" - ".join(["3 * 1"] * 20000)), 0, [r"^-59994$"]),
    ("chain_run_and_10k",
     _nesting_program(" and ".join(["True"] * 10000)), 0, [r"^True$"]),
    ("chain_run_or_10k",
     _nesting_program(" or ".join(["False"] * 10000)), 0, [r"^False$"]),
    ("chain_run_paren_nested",
     _nesting_program("(" * 200 + " + ".join(["1"] * 60) + ")" * 200), 0,
     [r"^60$"]),
    # The edge of the limit itself: 100,001 terms are 100,000 operators.
    ("chain_run_fold_100k", CHAIN_FOLD_SOURCE, 0, [r"^ok$"]),
    ("chain_run_generator_defer_50k", CHAIN_GEN_SOURCE, 0,
     [r"^50000$", r"^closed$"]),
    ("chain_run_assert_and_99k", CHAIN_ASSERT_AND_SOURCE, 0, [r"^ok$"]),
    ("chain_run_assert_int_and_99k", CHAIN_ASSERT_INT_AND_SOURCE, 0,
     [r"^ok$"]),
    ("chain_run_assert_leading_and_300", CHAIN_ASSERT_LEAD_AND_SOURCE, 0,
     [r"^ok$"]),
    ("chain_run_stacked_macro_argument", CHAIN_STACKED_MACRO_SOURCE, 0,
     [r"^True$"]),
    ("chain_run_stacked_chains", _nesting_program(_stacked_chain(10)), 0,
     [r"^-?\d+$"]),
    ("chain_run_edge_limit", _nesting_program(" + ".join(["1"] * 100001)), 0,
     [r"^100001$"]),
    # A str `+` chain compiles to CONCAT_STR_N groups: one allocation per
    # group, so 100,000 terms are linear in bytes (nested concatenations
    # minted a pooled intermediate per prefix, > 4 GB; the row runs under the
    # runner's child memory cap).
    ("chain_run_str_concat_100k",
     _nesting_program('len(' + " + ".join(['"a"'] * 100000) + ')'), 0,
     [r"^100000$"]),
    # Group boundaries (1,024 operands a group) keep order and content.
    ("chain_run_str_concat_content_3000", STR_CHAIN_CONTENT_SOURCE, 0,
     [r"^True$"]),
    ("chain_run_str_concat_eval_order", STR_CHAIN_ORDER_SOURCE, 0,
     [r"\A1\n2\n3\n4\n5\n6\n123456\n?\Z"]),
    # An f-string's holes are one concat chain: 8,000 holes ran only because
    # of the grouping, and are far from the limit now.
    ("chain_run_fstring_8000_holes",
     _nesting_program('len(f"' + ",".join(["{1}"] * 8000) + '")'), 0,
     [r"^15999$"]),
]
CHAIN_LIMIT_TEST_CASES = [
    ("chain_limit_over", _nesting_program(" + ".join(["1"] * 100002)), 1,
     [CHAIN_LIMIT_DIAG]),
    ("chain_limit_dunder_400", CHAIN_DUNDER_SOURCE, 1,
     [r"limited to 256 operators"]),
    ("chain_limit_and_200k",
     _nesting_program(" and ".join(["True"] * 200000)), 1,
     [CHAIN_LIMIT_DIAG]),
]
CHAIN_NATIVE_TEST_CASES = [
    # The native backend loops a chain's spine, so a chain of any length
    # lowers; only a tree deeper than VELO_AST_RECURSIVE_DEPTH_MAX = 512
    # levels apart from its chains' spines declines.
    ("chain_native_edge_400_terms",
     _nesting_program(" + ".join(["1"] * 400)), 0, []),
    ("chain_native_520_terms",
     _nesting_program(" + ".join(["1"] * 520)), 0, []),
    ("chain_native_10k",
     _nesting_program(" + ".join(["1"] * 10000)), 0, []),
    # Ten chains stacked through unary nodes: each costs one level.
    ("chain_native_stacked",
     _nesting_program(_stacked_chain(10)), 0, []),
    # Short chains (61 terms, lowered nested) cost a level a term: ten
    # stacked pass 512.
    ("chain_native_declines_stacked_short",
     _nesting_program(_stacked_chain(10, 60)), 1,
     [r"cannot natively compile"]),
]

# gitea #638: a run of postfix trailers (`x.a.a...`, `f()()...`, `x[0][0]...`,
# `x!!!...`) and a long `elif` ladder counted nothing and overflowed the C
# stack at tens of thousands; they count one level apiece on the nesting
# budget. The 50,000-long rows are generated inputs that stress the C stack.
# Edge pairs: in `print(str(a.b.b...))` 252 trailers reach the checker (an
# unbound-name error, no depth message) and 253 do not; an 253-arm ladder runs
# and 254 does not. COMPARISONS: #638 counted the up to 15 comparison / `in`
# nodes over an operand too; gitea #637 reconciles that -- a comparison run is
# a flat operator chain, walked in a loop under VELO_LANG_MAX_CHAIN, so it
# costs the nesting budget nothing and the old 237/238-paren edge pair is now
# one row that passes (a 16-term `==` run inside 245 parens).
POSTFIX_LIMIT_DIAG = (r"expression too deep: a run of postfix trailers "
                      r"counts one level per trailer; .* passes 256 levels")
ELIF_LIMIT_DIAG = NESTING_LIMIT_DIAG


def _elif_ladder(arms):
    src = ('"""m"""\n\n\ntask main() -> int:\n    """d"""\n    x = 3\n'
           '    if x == 0:\n        print("0")\n')
    for i in range(1, arms):
        src += f'    elif x == {i}:\n        print("{i}")\n'
    return src + "    return 0\n"


POSTFIX_LIMIT_TEST_CASES = [
    ("postfix_limit_attr_50k", _nesting_program("a" + ".b" * 50000), 1,
     [POSTFIX_LIMIT_DIAG]),
    ("postfix_limit_call_50k", _nesting_program("a" + "()" * 50000), 1,
     [POSTFIX_LIMIT_DIAG]),
    ("postfix_limit_index_50k", _nesting_program("a" + "[0]" * 50000), 1,
     [POSTFIX_LIMIT_DIAG]),
    ("postfix_limit_bang_50k", _nesting_program("a" + "!" * 50000), 1,
     [POSTFIX_LIMIT_DIAG]),
    ("postfix_limit_edge_253", _nesting_program("a" + ".b" * 253), 1,
     [POSTFIX_LIMIT_DIAG]),
    ("postfix_limit_edge_252_checks", _nesting_program("a" + ".b" * 252), 1,
     [r"unbound name 'a'"]),
    ("compare_run_is_a_flat_chain_245_runs",
     _nesting_program("(" * 245 + " == ".join(["1"] * 16) + ")" * 245), 0,
     [r"^True$"]),
    ("elif_limit_50k", _elif_ladder(50000), 1, [ELIF_LIMIT_DIAG]),
    ("elif_limit_edge_254", _elif_ladder(254), 1, [ELIF_LIMIT_DIAG]),
    ("elif_limit_edge_253_runs", _elif_ladder(253), 0, [r"^3$"]),
]

# gitea #624's review: before the grouping, ~127 f-string holes used the
# whole budget. A 300-hole f-string runs (VM only: the C backend declines
# a statement with that many sequenced str() calls, a pre-existing limit).
FSTRING_HOLES_TEST_CASES = [
    ("fstring_300_holes_runs",
     _nesting_program('len(f"' + ",".join(["{1}"] * 300) + '")'), 0,
     [r"^599$"]),
]

# gitea #626's re-review: check_assign_target held its target's sym_t
# across the right-hand side, and with exactly 16 symbols a comprehension
# binder's define regrew the table under it -- `free(): invalid size`
# (abort) through the CLI. The in-process unit pin
# (comp_scope_assign_rhs_crosses_table_growth) passes either way on this
# heap, so the CLI run is the one with teeth.
COMP_TABLE_GROWTH_SOURCE = (
    '"""m"""\n\n\ntask main() -> int:\n    """d"""\n    t = 0\n'
    + "".join(f"    v{i} = {i}\n" for i in range(15))
    + "    t = t + len([i for i in [1, 2]])\n"
    "    t += len([i for i in [1, 2, 3]])\n"
    "    print(str(t))\n    return 0\n")
FSTRING_HOLES_TEST_CASES.append(
    ("comp_assign_rhs_table_growth_runs", COMP_TABLE_GROWTH_SOURCE, 0,
     [r"^5$"]))


def _run_depth_limit_rows(binary_path, cases, title, modes):
    """Run each (name, source, want_rc, patterns) row of @p cases under every
    flag in @p modes; the patterns are matched on the run (`--quiet`) mode
    only, and on every mode for a refused (rc 1) row, whose diagnostic comes
    from the shared parser. The sources are GENERATED here (a 10,000-deep
    literal is noise as a checked-in file)."""
    binary_path = str(Path(binary_path).resolve())
    tmpdir = common.mkdtemp()
    failed = 0
    total = len(cases) * len(modes)
    print(f"\n🪆 Running {total} {title} system test cases.\n")
    for name, source, expect_rc, required in cases:
        fixture = os.path.join(tmpdir, name + ".velo")
        with open(fixture, "w", encoding="utf-8") as f:
            f.write(source)
        for mode in modes:
            label = f"{name} {mode}"
            print(f"🏃 Running [{label}]...")
            try:
                r = run_capped(_caged([binary_path, mode, fixture]),
                                   timeout=t(30),
                                   **TEXT_UTF8, **_mem_capped())
            except subprocess.TimeoutExpired:
                print(f"❌ FAIL: {label} ({timeout_note(30)})")
                failed += 1
                continue
            combined = r.stdout + r.stderr
            check = required if (mode == "--quiet" or expect_rc != 0) else []
            missing = [p for p in check
                       if not re.search(p, combined, re.MULTILINE)]
            if r.returncode != expect_rc or missing:
                print(f"❌ FAIL: {label}: rc={r.returncode} (want "
                      f"{expect_rc}); missing={missing}; tail: "
                      f"{combined[-300:]}")
                failed += 1
            else:
                print(f"✅ PASS: {label}")
    shutil.rmtree(tmpdir, ignore_errors=True)
    print(f"\n📊 {title} Test Summary: {total - failed} passed, "
          f"{failed} failed.")
    return 0 if failed == 0 else 1


def run_fault_site_table_tests(binary_path):
    """gitea #783: the native emitter's fault-site table GROWS. 2100 distinct
    fallible statements in one task (the table was a fixed 2048 rows, which
    aborted a Debug build and declined a Release one) must still lower to
    native C -- the emitted `velo__sites[]` carries every row -- and the VM
    must print the same absolute answer."""
    binary_path = str(Path(binary_path).resolve())
    n = 2100
    source = ('"""m"""\n\n\ntask main() -> int:\n    """d"""\n'
              "    d = 4\n    s = 0\n" + "    s = s + 100 // d\n" * n +
              "    print(str(s))\n    return 0\n")
    tmpdir = common.mkdtemp()
    failed = 0
    try:
        fixture = os.path.join(tmpdir, "fault_sites_2100.velo")
        with open(fixture, "w", encoding="utf-8") as f:
            f.write(source)
        print("\n🏃 Running [fault_sites_2100 --quiet / --emit-c]...")
        try:
            rv = run_capped([binary_path, "--quiet", fixture],
                            timeout=t(60), **TEXT_UTF8)
            re_ = run_capped([binary_path, "--quiet", "--emit-c", fixture],
                             timeout=t(60), **TEXT_UTF8)
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL: fault_sites_2100 ({timeout_note(60)})")
            return 1
        rows = re_.stdout.count("\n    {") if re_.returncode == 0 else 0
        if (rv.returncode != 0 or rv.stdout.strip() != str(25 * n)
                or re_.returncode != 0 or "velo__sites[]" not in re_.stdout
                or rows <= 2048):
            print(f"❌ FAIL: fault_sites_2100: vm rc={rv.returncode} "
                  f"out={rv.stdout[-80:]!r}; emit rc={re_.returncode} "
                  f"rows={rows}; err: {re_.stderr[-300:]}")
            failed += 1
        else:
            print(f"✅ PASS: fault_sites_2100 ({rows} site rows)")
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)
    return 1 if failed else 0


def run_small_stack_native_test(binary_path):
    """gitea #637/#827: `--emit-c` stays inside the C stack. A 900-term
    chain lowers under a 1 MB stack (POSIX): the gates and the emitter loop
    the spine instead of recursing a frame a term."""
    if os.name == "nt":
        return 0
    binary_path = str(Path(binary_path).resolve())
    tmpdir = common.mkdtemp()
    fixture = os.path.join(tmpdir, "small_stack_native.velo")
    with open(fixture, "w", encoding="utf-8") as f:
        f.write(_nesting_program(" + ".join(["1"] * 900)))
    r = run_capped(["sh", "-c", 'ulimit -s 1024; exec "$0" "$@"',
                    binary_path, "--quiet", "--emit-c", fixture],
                   timeout=t(60), **TEXT_UTF8)
    shutil.rmtree(tmpdir, ignore_errors=True)
    if r.returncode != 0 or "velo_user_main___I___run" not in r.stdout:
        print(f"FAIL: small_stack_native rc={r.returncode}: "
              f"{(r.stdout + r.stderr)[-300:]}")
        return 1
    print("PASS: small_stack_native")
    return 0


def run_small_stack_fold_test(binary_path):
    """gitea #637: the constant fold of chains stacked through unary nodes
    must not scale the C stack with the chain lengths -- run under a 2 MB
    stack (POSIX), where the recursive fold needed far more."""
    if os.name == "nt":
        return 0
    binary_path = str(Path(binary_path).resolve())
    levels, ops = 90, 250
    expr = _stacked_chain(levels, ops)
    want = ops + 1  # the closed form of the chain's value
    for _ in range(levels):
        want = -want + ops
    tmpdir = common.mkdtemp()
    fixture = os.path.join(tmpdir, "small_stack_fold.velo")
    with open(fixture, "w", encoding="utf-8") as f:
        f.write(_assert_program(expr, want))
    r = run_capped(["sh", "-c", 'ulimit -s 2048; exec "$0" "$@"',
                    binary_path, "--quiet", fixture],
                   timeout=t(60), **TEXT_UTF8)
    shutil.rmtree(tmpdir, ignore_errors=True)
    if r.returncode != 0 or "ok" not in r.stdout:
        print(f"FAIL: small_stack_fold rc={r.returncode}: "
              f"{(r.stdout + r.stderr)[-300:]}")
        return 1
    print("PASS: small_stack_fold")
    return 0


# The tree walkers past the parser -- checker passes (macro expansion, defer
# and capture analysis, lambda slots, generic instantiation), the shared
# plans, the VM compiler, the native backend's scans, gates and emitter and
# the ast-roundtrip comparison -- each reached by a 100,000-operator chain,
# one program per family, plus one chain nested at the parser's 256-level
# limit.
# Each must finish on a 1 MB stack: a walker that recursed down the chain's
# spine needs several.
# A struct's dunder chain at its cap (one past it is refused) is a nest of
# method calls as deep as the chain.
_WALK_CHAIN = "(1" + " + 0" * 100000 + ")"
SMALL_STACK_PARITY = "--parity"
# Every other compile-only mode, for one nest.
# `--log-level info`: several of these modes print nothing for this program,
# so the engine's notices on stderr are a wine run's witness that it ran.
SMALL_STACK_COMPILE_MODES = [
    ([flag, "--log-level", "info"], 0, None) for flag in (
        "--include-flags", "--link-libs", "--why-not-rewind", "--why-pinned",
        "--why-parallel",
        "--dump-cancel-plan", "--dump-exit-plan", "--dump-fault-plan",
        "--dump-extern-plan", "--dump-capture-plan", "--dump-gen-plan")
]
SMALL_STACK_SANITIZED = ("nest_", "walk_dunder_chain_255")
# Parity on the default stack: gcc's own recursion over C nested this deep
# needs more than 1 MB, which says nothing about velo.
SMALL_STACK_PARITY_HOST = "--parity-host-stack"
# A nest at the budget in every mode the compiler reaches, none of which may
# depend on the host stack. EOF on stdin ends a --debug session unfinished.
SMALL_STACK_NEST_MODES = [
    (["--quiet"], 0, None),
    (["--quiet", "--debug"], 1, r"debug session ended"),
    (["--quiet", "--emit-c"], 0, r"velo_user_main___I___run"),
    (["--quiet", "--emit-module"], 0, r"VELO_MODULE\("),
    (["--quiet", "--dump-bytecode"], 0, r"."),
    (["--quiet", "--ast-roundtrip"], 0,
     r"ast-roundtrip: \d+ ok, 0 mismatch, 0 declined"),
    ([SMALL_STACK_PARITY_HOST], 0, r"PARITY ok"),
]
SMALL_STACK_WALKER_SOURCES = [
    ("walk_macro",
     _HDR + "@macro\ntask use() -> int:\n    \"\"\"d\"\"\"\n"
     "    return @quote:\n        print(str(CH))\n        return 0\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n    @use()\n    return 1\n",
     r"^1$"),
    ("walk_defer_spawn",
     _HDR + "error struct Boom:\n    \"\"\"e\"\"\"\n    code: int\n\n\n"
     "task work(n: int) -> int ! Boom:\n    \"\"\"d\"\"\"\n"
     "    defer:\n        print(str(n + CH))\n"
     "    errdefer:\n        print(str(CH))\n"
     "    if n < 0:\n        fail Boom(CH)\n    return n + CH\n\n\n"
     "task main():\n    \"\"\"d\"\"\"\n    with Domain() as d:\n"
     "        h = spawn work(CH) inside d\n        r = await h\n"
     "        match r:\n            case Boom(code):\n"
     "                print(code)\n            case v:\n"
     "                print(v)\n",
     r"^2\n2$"),
    ("walk_lambda",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n    k = 2\n"
     "    f: (int) -> int = lambda y: y + k + CH\n"
     "    print(str(f(CH)))\n    return 0\n",
     r"^4$"),
    ("walk_generic",
     _HDR + "struct Box[T]:\n    \"\"\"s\"\"\"\n    v: T\n\n"
     "    def get(self) -> T:\n        \"\"\"d\"\"\"\n"
     "        return self.v\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n    b: Box[int] = Box(CH)\n"
     "    xs: List[int] = [CH, b.get() + CH]\n    for x in xs:\n"
     "        print(str(x + CH))\n    return 0\n",
     r"^2\n3$"),
    ("walk_frozen_mut_arg",
     _HDR + "protocol Sized:\n    def size(self) -> int\n\n\n"
     "struct Box[T]:\n    \"\"\"s\"\"\"\n    v: T\n    w: List[int]\n\n"
     "    def size(self) -> int:\n        \"\"\"d\"\"\"\n"
     "        return len(self.w)\n\n\n"
     "task f(mut s: Sized) -> int:\n    \"\"\"d\"\"\"\n"
     "    return s.size()\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    print(str(f(Box(CH, [1]))))\n    return 0\n",
     r"^1$"),
    ("walk_borrow_return",
     _HDR + "task ident(xs: List[int]) -> List[int]:\n    \"\"\"d\"\"\"\n"
     "    return xs if CH > 0 else [CH]\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n    mut ys = [1]\n"
     "    mut a = ident(ys)\n    a.append(CH)\n"
     "    f: (List[int]) -> List[int] = lambda q: [q[0] + CH]\n"
     "    mut b = f(ys)\n    b.append(2)\n"
     "    g: (List[int]) -> int = lambda q: q[0] + CH\n"
     "    print(str(len(ys) + len(b) + g(ys)))\n    return 0\n",
     r"^6$"),
    # Well inside what the backend, and gcc on a 1 MB stack, can lower.
    ("walk_dunder_chain_lowers",
     _HDR + "struct V:\n    \"\"\"s\"\"\"\n    n: int\n\n"
     "    def __add__(self, o: V) -> V:\n        \"\"\"d\"\"\"\n"
     "        return V(self.n + o.n)\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n    x = V(1)\n"
     "    y = " + " + ".join(["x"] * 128) + "\n    print(str(y.n))\n"
     "    return 0\n",
     r"^128$",
     # Apple clang's own recursion over these 128 nested calls needs more
     # than 1 MB (it dies of SIGILL), which says nothing about velo: there the
     # compile runs on the default stack. The emitter's 1 MB run is --emit-c.
     *([[(["--quiet"], 0, None),
         (["--quiet", "--emit-c"], 0, r"velo_user_main___I___run"),
         ([SMALL_STACK_PARITY_HOST], 0, r"PARITY ok"),
         (["--quiet", "--ast-roundtrip"], 0,
          r"ast-roundtrip: \d+ ok, 0 mismatch, 0 declined")]]
       if sys.platform == "darwin" else [])),
    ("walk_dunder_chain",
     _HDR + "struct V:\n    \"\"\"s\"\"\"\n    n: int\n\n"
     "    def __add__(self, o: V) -> V:\n        \"\"\"d\"\"\"\n"
     "        return V(self.n + o.n)\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n    x = V(1)\n"
     "    y = " + " + ".join(["x"] * 257) + "\n    print(str(y.n))\n"
     "    return 0\n",
     r"^257$",
     # A dunder link is a real nest, not a spine: at the cap the tree is
     # past the native depth bound, so the backend declines it.
     [(["--quiet"], 0, None),
      (["--quiet", "--emit-c"], 1, r"cannot natively compile"),
      ([SMALL_STACK_PARITY], 3, r"cannot natively compile|DECLINED"),
      (["--quiet", "--ast-roundtrip"], 0,
       r"ast-roundtrip: \d+ ok, 0 mismatch, 0 declined")]),
    ("walk_dunder_chain_over",
     _HDR + "struct V:\n    \"\"\"s\"\"\"\n    n: int\n\n"
     "    def __add__(self, o: V) -> V:\n        \"\"\"d\"\"\"\n"
     "        return V(self.n + o.n)\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n    x = V(1)\n"
     "    y = " + " + ".join(["x"] * 258) + "\n    print(str(y.n))\n"
     "    return 0\n",
     r"limited to 256 operators",
     [(["--quiet"], 1, r"limited to 256 operators")]),
    # A dunder chain just under the cap (a nest of method calls), which the
    # emitter walks ~2 levels a link: the window under the 512-level bound.
    ("walk_dunder_chain_255",
     _HDR + "struct V:\n    \"\"\"s\"\"\"\n    n: int\n\n"
     "    def __add__(self, o: V) -> V:\n        \"\"\"d\"\"\"\n"
     "        return V(self.n + o.n)\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n    x = V(1)\n"
     "    y = " + " + ".join(["x"] * 255) + "\n    print(str(y.n))\n"
     "    return 0\n",
     r"^255$",
     SMALL_STACK_NEST_MODES),
    ("walk_nested_250",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n    defer:\n"
     "        print(str(" + "(" * 250 + "CH" + ")" * 250 + "))\n"
     "    return 0\n",
     r"^1$"),
    # Nests at the budget of what costs the compiler most a level.
    ("nest_task_call",
     _HDR + "task f(x: int) -> int:\n    \"\"\"d\"\"\"\n    return x + 1\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    print(str(" + "f(" * 250 + "0" + ")" * 250 + "))\n    return 0\n",
     r"^250$", SMALL_STACK_NEST_MODES),
    ("nest_task_call_compile_modes",
     _HDR + "task f(x: int) -> int:\n    \"\"\"d\"\"\"\n    return x + 1\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    print(str(" + "f(" * 250 + "0" + ")" * 250 + "))\n    return 0\n",
     r".*", SMALL_STACK_COMPILE_MODES),
    ("nest_abs",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    print(str(" + "abs(" * 250 + "1" + ")" * 250 + "))\n    return 0\n",
     r"^1$", SMALL_STACK_NEST_MODES),
    ("nest_str",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    print(" + "str(" * 250 + "1" + ")" * 250 + ")\n    return 0\n",
     r"^1$", SMALL_STACK_NEST_MODES),
    ("nest_max",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    print(str(" + "max(1, " * 250 + "2" + ")" * 250 + "))\n    return 0\n",
     r"^2$", SMALL_STACK_NEST_MODES),
    ("nest_index",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n    xs = [0, 1]\n"
     "    print(str(" + "xs[" * 250 + "0" + "]" * 250 + "))\n    return 0\n",
     r"^0$", SMALL_STACK_NEST_MODES),
    # Two levels a link, so 120 links is the budget here.
    ("nest_method_chain",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    print(\"a\"" + ".replace(\"a\", \"a\")" * 120 + ")\n    return 0\n",
     r"^a$", SMALL_STACK_NEST_MODES),
    ("nest_method_arg",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    print(" + "\"a\".replace(\"a\", " * 250 + "\"a\"" + ")" * 250 + ")\n"
     "    return 0\n",
     r"^a$", SMALL_STACK_NEST_MODES),
    ("nest_list_literal",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    x = " + "[" * 250 + "1" + "]" * 250 + "\n"
     "    print(str(len(x)))\n    return 0\n",
     r"^1$", SMALL_STACK_NEST_MODES),
    ("nest_constructor",
     _HDR + "type L = Nil | Cons\n\n\nstruct Nil:\n    \"\"\"s\"\"\"\n    n: int\n\n\n"
     "struct Cons:\n    \"\"\"s\"\"\"\n    h: int\n    t: L\n\n\n"
     "task main() -> int:\n    \"\"\"d\"\"\"\n"
     "    x: L = " + "Cons(1, " * 250 + "Nil(0)" + ")" * 250 + "\n"
     "    print(\"ok\")\n    return 0\n",
     r"^ok$", SMALL_STACK_NEST_MODES),
    # --emit-lib's unit: an @export task, no main.
    ("nest_emit_lib",
     _HDR + "task f(x: int) -> int:\n    \"\"\"d\"\"\"\n    return x + 1\n\n\n"
     "@export\ntask nested(x: int) -> int:\n    \"\"\"d\"\"\"\n"
     "    return " + "f(" * 250 + "x" + ")" * 250 + "\n",
     r"nested",
     [(["--quiet", "--emit-lib", "--emit-lib-header", "NEST_LIB_HEADER"], 0,
       r"nested")]),
    # A chain that does not fold: the native backend lowers it flat, a temp
    # a spine node (20,000 terms keeps gcc -O0's own walk of the function
    # inside the 1 MB stack too).
    ("walk_native_flat",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n    x = 1\n"
     "    print(str(x" + " + x" * 20000 + "))\n    return 0\n",
     r"^20001$"),
    # The shared may-fault rule on a long chain as a statement's value and
    # as an `if` / `while` head (a 20,000-term spine head: it lowers flat).
    ("walk_fault_head",
     _HDR + "task main() -> int:\n    \"\"\"d\"\"\"\n    x = 1\n"
     "    mut y = x + CH\n    if y + CH > 0:\n        y += CH\n"
     "    while y" + " + 0" * 20000 + " < 6:\n        y = y + CH\n"
     "    print(str(y))\n    return 0\n",
     r"^6$"),
]
# (mode args, want_rc, required pattern or None for the row's own output).
# SMALL_STACK_PARITY runs tools/parity.sh under the same 1 MB stack: the
# emitter, the C compiler and the compiled program, against the VM.
SMALL_STACK_WALKER_MODES = [
    (["--quiet"], 0, None),
    (["--quiet", "--emit-c"], 0, r"velo_user_main___I___run"),
    ([SMALL_STACK_PARITY], 0, r"PARITY ok"),
    (["--quiet", "--ast-roundtrip"], 0,
     r"ast-roundtrip: \d+ ok, 0 mismatch, 0 declined"),
]
PARITY_SH = SYSTEM_TEST_DIR.parent.parent / "tools" / "parity.sh"


def run_small_stack_walker_tests(binary_path, sanitized=False):
    """Every SMALL_STACK_WALKER_SOURCES row, in every mode, on a 1 MB stack
    (POSIX): exits as wanted with its output, never a signal. `sanitized`
    (an ASan velo, tools/small_stack_asan.sh) takes the nests at the budget
    alone, without parity: the 100,000-term chains are the parser's limit, not
    the compiler stack's."""
    if os.name == "nt":
        return 0
    binary_path = str(Path(binary_path).resolve())
    tmpdir = common.mkdtemp()
    failed = 0
    try:
        for name, src, out, *own_modes in SMALL_STACK_WALKER_SOURCES:
            if sanitized and not name.startswith(SMALL_STACK_SANITIZED):
                continue
            fixture = os.path.join(tmpdir, name + ".velo")
            with open(fixture, "w", encoding="utf-8") as f:
                f.write(src.replace("CH", _WALK_CHAIN))
            for args, want_rc, pat in (own_modes[0] if own_modes
                                       else SMALL_STACK_WALKER_MODES):
                host_stack = SMALL_STACK_PARITY_HOST in args
                if sanitized and host_stack:
                    continue
                if common.TARGET_WINDOWS and ("--ast-roundtrip" in args or
                                              SMALL_STACK_PARITY in args or
                                              host_stack):
                    continue  # POSIX-only flag (mkstemps); a host compile
                label = f"{name} {' '.join(args)}"
                args = [a.replace("NEST_LIB_HEADER", fixture + ".h")
                        for a in args]
                if SMALL_STACK_PARITY in args or host_stack:
                    cmd, env = [str(PARITY_SH)], dict(
                        os.environ, VELO_BIN=binary_path,
                        VELO_PARITY_LIBDIR=str(Path(binary_path).parent))
                else:
                    cmd, env = [binary_path] + args, None
                try:
                    stack_kb = 8192 if host_stack else 1024
                    r = run_capped(["sh", "-c",
                                    f'ulimit -s {stack_kb}; exec "$0" "$@"']
                                   + cmd + [fixture], env=env, input="",
                                   cwd=str(PARITY_SH.parent),
                                   timeout=t(300), **TEXT_UTF8)
                except subprocess.TimeoutExpired:
                    print(f"❌ FAIL: small_stack {label} ({timeout_note(300)})")
                    failed += 1
                    continue
                text = r.stdout.strip() if pat is None else r.stdout + r.stderr
                if (r.returncode != want_rc
                        or not re.search(pat or out, text, re.M)):
                    print(f"❌ FAIL: small_stack {label}: rc={r.returncode} "
                          f"{(r.stdout + r.stderr)[-300:]}")
                    failed += 1
                else:
                    print(f"✅ PASS: small_stack {label}")
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)
    return 1 if failed else 0


def run_nesting_limit_tests(binary_path):
    """gitea #611: a deeply nested program is a parse error naming the
    limit and exit status 1 -- never a crash -- and one level under the limit
    still runs. gitea #637: a long flat operator chain runs on the VM up to
    its own limit and is refused past it; the native backend declines one past
    256 operators."""
    rc = _run_depth_limit_rows(binary_path, NESTING_LIMIT_TEST_CASES,
                               "nesting-limit", ["--quiet"])
    rc |= _run_depth_limit_rows(binary_path, CHAIN_RUN_TEST_CASES,
                                "chain-run", ["--quiet"])
    rc |= _run_depth_limit_rows(binary_path, CHAIN_LIMIT_TEST_CASES,
                                "chain-limit", ["--quiet", "--emit-c"])
    rc |= _run_depth_limit_rows(binary_path, POSTFIX_LIMIT_TEST_CASES,
                                "postfix-limit", ["--quiet", "--emit-c"])
    rc |= _run_depth_limit_rows(binary_path, CHAIN_NATIVE_TEST_CASES,
                                "chain-native", ["--emit-c"])
    rc |= _run_depth_limit_rows(binary_path, FSTRING_HOLES_TEST_CASES,
                                "f-string-holes", ["--quiet"])
    rc |= run_small_stack_fold_test(binary_path)
    rc |= run_small_stack_native_test(binary_path)
    rc |= run_small_stack_walker_tests(binary_path)
    rc |= run_fault_site_table_tests(binary_path)
    return rc
