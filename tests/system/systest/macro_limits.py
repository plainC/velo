# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""System-test rows for the macro compile-time limits: the purity walk
(gitea #2138) and the memory budget of a procedural (gitea #2142) and a
template (gitea #2166) macro. Moved verbatim out of systest/cli.py, whose
`misc` group calls them."""

import os
import tempfile

from .common import TEXT_UTF8, _caged, _mem_capped, run_capped, t

MACRO_PURITY_PROGRAMS = {
    # gitea #2138's repro: a task taken as a value, refused by the walk.
    "fn_value": ('"""m"""\nfrom ast import *\nimport fs\n\n'
                 'task helper() -> int:\n    """d"""\n'
                 '    _ = fs.make_dir("MADE_AT_COMPILE_TIME")\n    return 1\n\n'
                 '@macro\ntask m(e: Expr) -> Expr:\n    """d"""\n'
                 '    f = helper\n    f()\n    return e\n\n'
                 'task main() -> int:\n    """d"""\n    return @m(0)\n',
                 "calls '_make_dir'"),
    # A dunder `str()` reaches, refused when it runs.
    "dunder": ('"""m"""\nfrom ast import *\nimport fs\n\n'
               'struct S:\n    """d"""\n    x: int\n\n'
               '    def __str__(self) -> str:\n        """d"""\n'
               '        _ = fs.make_dir("MADE_AT_COMPILE_TIME")\n'
               '        return "s"\n\n'
               '@macro\ntask m(e: Expr) -> Expr:\n    """d"""\n'
               '    t = str(S(1))\n    return e\n\n'
               'task main() -> int:\n    """d"""\n    return @m(0)\n',
               "'fs.make_dir' cannot run at compile time"),
}


def run_macro_purity_rows(binary_path):
    """gitea #2138: a macro's compile-time run reaches nothing outside the
    program in any mode, the query and emit modes (which promise to run
    nothing) included: each is refused, names the call, and the directory
    the macro would make does not appear."""
    failures = 0
    for prog, (src, want) in MACRO_PURITY_PROGRAMS.items():
        for mode in (["--outline"], ["--emit-c"], []):
            name = f"macro_purity_{prog}_{(mode or ['run'])[0].lstrip('-')}"
            with tempfile.TemporaryDirectory() as d:
                path = os.path.join(d, "m.velo")
                with open(path, "w", encoding="utf-8") as f:
                    f.write(src)
                r = run_capped([binary_path] + mode + ["m.velo"], cwd=d,
                               timeout=t(60), **TEXT_UTF8)
                made = os.path.exists(os.path.join(d, "MADE_AT_COMPILE_TIME"))
            said = want in r.stdout or want in r.stderr
            ok = r.returncode != 0 and said and not made
            print(("✅" if ok else "❌") + f" {name}")
            if not ok:
                failures += 1
                print(f"   rc={r.returncode}; made={made}; said={said}; "
                      f"stderr tail: {r.stderr[-200:]}")
    return failures


# gitea #2142: a macro whose string doubles 40 times, and one that holds a
# 32 MiB string and returns its length.
MACRO_MEMORY_DOUBLING = ('"""m"""\nfrom ast import *\n\n@macro\n'
                         'task m(e: Expr) -> Expr:\n    """d"""\n'
                         '    mut s = "x"\n    mut i = 0\n'
                         '    while i < 40:\n        s = s + s\n'
                         '        i += 1\n    return e\n\n'
                         'task main() -> int:\n    """d"""\n'
                         '    return @m(0)\n')
MACRO_MEMORY_BOUNDED = ('"""m"""\nfrom ast import *\n\n@macro\n'
                        'task m(e: Expr) -> Expr:\n    """d"""\n'
                        '    s = "x" * 33554432\n'
                        '    return Int(str(len(s)))\n\n'
                        'task main() -> int:\n    """d"""\n'
                        '    print(@m(0))\n    return 0\n')


def run_macro_memory_rows(binary_path):
    """gitea #2142: a macro's compile-time run holds at most its memory
    budget in every mode (a query reads no more than a run): 256 MiB by
    default, moved by --macro-memory-mb, its environment twin and the
    profile, never by the program. Each run is caged, so a regression fails
    the row instead of the box."""
    failures = 0
    rows = [
        ("default", [], {}, MACRO_MEMORY_DOUBLING, "256 MB"),
        ("flag", ["--macro-memory-mb=8"], {}, MACRO_MEMORY_DOUBLING, "8 MB"),
        ("env", [], {"VELO_MACRO_MEMORY_MB": "16"}, MACRO_MEMORY_DOUBLING,
         "16 MB"),
        ("hardened", ["--profile=hardened"], {}, MACRO_MEMORY_DOUBLING,
         "64 MB"),
        ("flag_over_profile", ["--profile=hardened", "--macro-memory-mb=4"],
         {}, MACRO_MEMORY_DOUBLING, "4 MB"),
        ("bounded", [], {}, MACRO_MEMORY_BOUNDED, None),
        ("trusted_no_limit", ["--profile=trusted"], {}, MACRO_MEMORY_BOUNDED,
         None),
        ("bounded_refused", ["--macro-memory-mb=16"], {},
         MACRO_MEMORY_BOUNDED, "16 MB"),
    ]
    env0 = {k: v for k, v in os.environ.items()
            if k not in ("VELO_MACRO_MEMORY_MB", "VELO_PROFILE")}
    for label, flags, env_extra, src, limit in rows:
        for mode in (["--outline"], ["--emit-c"], []):
            name = (f"macro_memory_{label}_"
                    f"{(mode or ['run'])[0].lstrip('-')}")
            with tempfile.TemporaryDirectory() as d:
                path = os.path.join(d, "m.velo")
                with open(path, "w", encoding="utf-8") as f:
                    f.write(src)
                r = run_capped(_caged([binary_path] + flags + mode +
                                      ["m.velo"]),
                               cwd=d, timeout=t(120),
                               env={**env0, **env_extra}, **TEXT_UTF8,
                               **_mem_capped())
            text = r.stdout + r.stderr
            if limit is None:
                ok = (r.returncode == 0 and "memory budget" not in text
                      and (mode or "33554432" in r.stdout))
            else:
                want = (f"macro 'm': compile-time evaluation exceeded its "
                        f"{limit} memory budget")
                ok = r.returncode != 0 and want in text
            print(("✅" if ok else "❌") + f" {name}")
            if not ok:
                failures += 1
                print(f"   rc={r.returncode}; stderr tail: {r.stderr[-300:]}")
    return failures


# gitea #2166: a template that holds its parameter 2500 times, handed an
# argument of 2500 nodes (a 10 KB source): 6M node clones, 2 GB uncharged.
MACRO_TEMPLATE_CLONES = (
    '"""m"""\n@macro\ntask big(x: int) -> int:\n    """d"""\n'
    "    return @quote(" + "+".join(["x"] * 2500) + ")\n\n"
    'task main() -> int:\n    """d"""\n'
    "    return @big(" + "+".join(["1"] * 2500) + ")\n")


MACRO_CONST_CLONES = (
    '"""m"""\nconst BIG: int = ' + "+".join(["1"] * 2400) + "\n\n"
    'task main() -> int:\n    """d"""\n'
    "    return " + "+".join(["BIG"] * 2500) + "\n")


# gitea #2217: a default parameter is re-checked at every call that omits it,
# each check allocating a type record per node of the default.
_BIG_DEFAULT = "+".join(["1"] * 2400)
DEFAULT_CHECKS = (
    '"""m"""\ntask f(x: int = ' + _BIG_DEFAULT + ') -> int:\n'
    '    """d"""\n    return x\n\n'
    'task main() -> int:\n    """d"""\n'
    "    return " + "+".join(["f()"] * 4000) + "\n")
DEFAULT_CHECKS_METHOD = (
    '"""m"""\nstruct P:\n    """d"""\n    n: int\n\n'
    '    def get(self, x: int = ' + _BIG_DEFAULT + ') -> int:\n'
    '        """d"""\n        return x\n\n'
    'task main() -> int:\n    """d"""\n    p: P = P(1)\n'
    "    return " + "+".join(["p.get()"] * 4000) + "\n")
DEFAULT_CHECKS_CONST = (
    '"""m"""\nconst BIG: int = ' + _BIG_DEFAULT + '\n\n'
    'task f(x: int = BIG) -> int:\n    """d"""\n    return x\n\n'
    'task main() -> int:\n    """d"""\n'
    "    return " + "+".join(["f()"] * 4000) + "\n")


DEFAULT_CHECKS_FIELD = (
    '"""m"""\nstruct S:\n    """d"""\n    n: int = ' + _BIG_DEFAULT + '\n\n'
    'task main() -> int:\n    """d"""\n'
    "    return " + "+".join(["S().n"] * 8000) + "\n")


DEFAULT_CHECKS_REFINE = (
    '"""m"""\ntype Pos = int where self > ' + _BIG_DEFAULT + '\n\n'
    'task main() -> int:\n    """d"""\n    v: int = 5\n    match v:\n' +
    "".join(f"        case Pos as y{i}:\n            return {i}\n"
            for i in range(400)) +
    "        case _:\n            return 0\n    return 0\n")
DEFAULT_CHECKS_TAIL = (
    '"""m"""\ntask f(n: int, d: int = ' + _BIG_DEFAULT + ') -> int:\n'
    '    """d"""\n' +
    "".join(f"    if n == {i}:\n        return f(n - 1)\n"
            for i in range(400)) +
    '    return d\n\ntask main() -> int:\n    """d"""\n    return f(3)\n')


DEFAULT_CHECKS_KWFIELD = (
    '"""m"""\nstruct S:\n    """d"""\n' +
    "".join(f"    f{i}: int = 0\n" for i in range(2000)) +
    '\ntask main() -> int:\n    """d"""\n'
    "    return " + "+".join(["S(f1999=1).f0"] * 2000) + "\n")


def run_macro_template_rows(binary_path):
    """gitea #2166, #2208 and #2217: a template macro's clones, the clones a
    reference to a big const makes, and the re-checks, constructions and
    copies of a big default or predicate, are held to the macro memory budget
    (256 MiB by default, 64 hardened, --macro-memory-mb), so each hostile
    source is a compile error naming it. Caged."""
    failures = 0
    rows = [("default", [], "256 MB"), ("hardened", ["--profile=hardened"],
                                        "64 MB"),
            ("flag", ["--macro-memory-mb=8"], "8 MB")]
    shapes = [("macro_template_memory", MACRO_TEMPLATE_CLONES,
               "template macro expansion exceeded its {} memory budget"),
              ("const_clone_memory", MACRO_CONST_CLONES,
               "constant references exceeded the {} memory budget"),
              ("default_check_memory", DEFAULT_CHECKS,
               "default arguments exceeded the {} memory budget"),
              ("default_check_method_memory", DEFAULT_CHECKS_METHOD,
               "default arguments exceeded the {} memory budget"),
              ("default_check_const_memory", DEFAULT_CHECKS_CONST,
               "default arguments exceeded the {} memory budget"),
              ("default_check_field_memory", DEFAULT_CHECKS_FIELD,
               "default arguments exceeded the {} memory budget"),
              ("default_check_kwfield_memory", DEFAULT_CHECKS_KWFIELD,
               "default arguments exceeded the {} memory budget"),
              ("refine_copy_memory", DEFAULT_CHECKS_REFINE,
               "refinement predicates spliced into case arms exceeded the "
               "{} memory budget"),
              ("tail_default_copy_memory", DEFAULT_CHECKS_TAIL,
               "default arguments copied into tail calls exceeded the {} "
               "memory budget")]
    for prefix, source, message in shapes:
        for label, flags, limit in rows:
            for mode in (["--outline"], []):
                name = (f"{prefix}_{label}_"
                        f"{(mode or ['run'])[0].lstrip('-')}")
                with tempfile.TemporaryDirectory() as d:
                    with open(os.path.join(d, "m.velo"), "w",
                              encoding="utf-8") as f:
                        f.write(source)
                    r = run_capped(_caged([binary_path] + flags + mode +
                                          ["m.velo"]),
                                   cwd=d, timeout=t(120), **TEXT_UTF8,
                                   **_mem_capped())
                ok = (r.returncode != 0 and
                      message.format(limit) in r.stdout + r.stderr)
                print(("✅" if ok else "❌") + f" {name}")
                if not ok:
                    failures += 1
                    print(f"   rc={r.returncode}; stderr tail: "
                          f"{r.stderr[-300:]}")
    return failures
