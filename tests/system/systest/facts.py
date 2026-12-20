# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""`@facts[...]` contracts through the CLI: checked by a C-backend compile,
never by a plain run."""

import tempfile
from pathlib import Path

from .common import TEXT_UTF8, run_capped


_FACTS_PROGRAM = '''"""A contract that does not hold."""
import time

@facts[parks=0, uses=none]
task napper() -> None:
    """Sleeps: one park, the clock."""
    time.sleep(1ms)


@facts[parks=0, native=True, rewinds=True, uses=none]
task find(xs: List[int], k: int) -> int:
    """Holds every fact it names."""
    for x in xs:
        if x == k:
            return x
    return -1


task main() -> None:
    """Calls both."""
    napper()
    print(find([1, 2], 2))
'''


def _in_dir(text, bare, d):
    """@p text with the directory @p bare spelled as @p d: as written, and as a
    C string literal writes it (every backslash doubled, a Windows path)."""
    c_bare = str(bare).replace("\\", "\\\\")
    c_d = str(d).replace("\\", "\\\\")
    return text.replace(c_bare, c_d).replace(str(bare), str(d))


def run_facts_contract_tests(binary_path):
    """`@facts[...]` (#13 S3): a C-backend compile checks every contract and
    fails on one that does not hold, naming the fact and what the compiler
    found; a plain run checks none."""
    failures = 0

    def check(name, ok, detail=""):
        nonlocal failures
        print(("✅" if ok else "❌") + f" facts_{name}")
        if not ok:
            failures += 1
            print(f"   {detail}")

    with tempfile.TemporaryDirectory() as d:
        bad = Path(d) / "contract.velo"
        bad.write_text(_FACTS_PROGRAM, encoding="utf-8")
        good = Path(d) / "holds.velo"
        good.write_text(_FACTS_PROGRAM.replace(
            "@facts[parks=0, uses=none]", "@facts[parks=1, uses=clock]"),
            encoding="utf-8")
        run = run_capped([binary_path, "--quiet", str(bad)], **TEXT_UTF8)
        check("plain_run_unchecked", run.returncode == 0 and
              run.stdout == "2\n", f"rc={run.returncode} {run.stderr[-200:]}")
        emit = run_capped([binary_path, "--quiet", "--emit-c", str(bad)],
                          **TEXT_UTF8)
        want = ("contract.velo:4:1: error: @facts[parks=0] does not hold for "
                "'napper': it parks 1 time: 7:5 sleep")
        check("emit_refuses", emit.returncode == 1 and want in emit.stderr and
              "@facts[uses=none] does not hold for 'napper': it reaches "
              "clock" in emit.stderr and emit.stdout == "",
              f"rc={emit.returncode} {emit.stderr[-300:]}")
        held = run_capped([binary_path, "--quiet", "--emit-c", str(good)],
                          **TEXT_UTF8)
        check("emit_holds", held.returncode == 0 and "@facts" not in
              held.stderr and "velo_user_find" in held.stdout,
              f"rc={held.returncode} {held.stderr[-300:]}")
        bare = Path(d) / "bare"
        bare.mkdir()
        (bare / "holds.velo").write_text("".join(
            "\n" if ln.startswith("@facts") else ln
            for ln in good.read_text(encoding="utf-8").splitlines(True)),
            encoding="utf-8")
        plain = run_capped([binary_path, "--quiet", "--emit-c",
                            str(bare / "holds.velo")], **TEXT_UTF8)
        check("emit_identical", plain.returncode == 0 and held.stdout != ""
              and _in_dir(plain.stdout, bare, d) == held.stdout,
              f"rc={plain.returncode} {plain.stderr[-300:]}")
        lib = Path(d) / "adder.velo"
        lib.write_text('''"""A library unit."""


@facts[native=True, parks=0]
@export
task add(a: int, b: int) -> int:
    """No main: native= is noted, not checked."""
    return a + b
''', encoding="utf-8")
        emit_lib = run_capped([binary_path, "--emit-lib", str(lib)], cwd=d,
                              **TEXT_UTF8)
        check("emit_lib_notes_native", emit_lib.returncode == 0 and
              "@facts[native=...] is not checked for 'add'" in
              emit_lib.stderr, f"rc={emit_lib.returncode} "
              f"{emit_lib.stderr[-300:]}")
    return 1 if failures else 0
