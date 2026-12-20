# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The `os` module's sessions through the real CLI (docs/os-api-design.md
7.1): under --file-root `os.chdir` stays beneath the root (DEC-OS-45 (a)), and
on Linux the process's own working directory never moves, whatever the
program chdirs; two `Domain(session=)` blocks under --cores 4 each read their
own directory; clearing VELO_FILE_ROOT in the environment table does not
widen the root. The block-context matrix on both backends is
tests/unit/test_lang_codegen_os.c's."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

from . import common
from .common import SYSTEM_TEST_DIR, TEXT_UTF8, run_capped, t, timeout_note

_ROOT_WANT = [
    "os-root start: /",
    "os-root up refused: .. 1402",
    "os-root absolute refused: / 1402",
    "os-root inside: /ls_fixture",
    "os-root climb refused: ../.. 1402",
    "os-root still: /ls_fixture",
    "os-root relative open: FileType.FILE",
    "os-root back: /",
]

# The program moves its session into `sub`; a relative read then finds
# sub's marker, and the same name through /proc/self/cwd (an absolute path,
# so the process cwd) finds the outer one.
_PROC_CWD_PROG = '''"""m"""
import fs
import os

task main() -> None ! IoError:
    """d"""
    fs.make_dir("sub")!
    fs.write_file("sub/marker.txt", "session")!
    os.chdir("sub")!
    print(fs.read_file("marker.txt")!)
    print(fs.read_file("/proc/self/cwd/marker.txt")!)
    return None
'''


# Two readers on two sessions, spawned into two nested `Domain(session=)`
# blocks, run at once under --cores 4: each reads its own directory's marker
# by one relative name, and counts the reads that found the other's. The
# nested block's close puts the outer binding back for the owner's last read.
_CORES_PROG = '''"""m"""
import fs
import os

task reader(want: str, n: int) -> int ! IoError:
    """d"""
    mut bad: int = 0
    for i in range(n):
        t: str = fs.read_file("marker.txt")!
        if t != want:
            bad = bad + 1
    return bad

task main() -> None ! IoError:
    """d"""
    fs.make_dir("a")!
    fs.make_dir("b")!
    fs.write_file("a/marker.txt", "a")!
    fs.write_file("b/marker.txt", "b")!
    sa: os.Session = os.new_session("a")!
    sb: os.Session = os.new_session("b")!
    with Domain(session=sa) as d1:
        h1 = spawn reader("a", 10000) inside d1
        with Domain(session=sb) as d2:
            h2 = spawn reader("b", 10000) inside d2
            r2: int = (await h2)!
        r1: int = (await h1)!
        print(r1, r2, fs.read_file("marker.txt")!)
    os.close_session(sa)
    os.close_session(sb)
    return None
'''


# Under --file-root the program clears VELO_FILE_ROOT in its table: the root
# was read at startup, so a file outside it and a child stay refused (1402).
_LATE_ROOT_PROG = '''"""m"""
import fs
import os
import subprocess

task main() -> None:
    """d"""
    match os.setenv("VELO_FILE_ROOT", ""):
        case ValueError(t, c):
            print("refused")
        case ok:
            print("cleared", os.getenv("VELO_FILE_ROOT") == "")
    match fs.read_file("../outside.txt"):
        case IoError(p, c):
            print("outside", c)
        case text:
            print("read", text)
    match subprocess.run(["true"]):
        case IoError(p, c):
            print("child", c)
        case done:
            print("ran")
    return None
'''


# A DOS device name under --file-root (Windows only: gitea #1582): every
# spelling is refused (1402), and a name that only starts like one reads.
_DOS_DEVICE_PROG = '''"""m"""
import fs

task main() -> None:
    """d"""
    for name in ["CON", "nul.txt", "sub/Com1.log", "aux.", "lpt9", "sub/PRN"]:
        match fs.read_file(name):
            case IoError(p, c):
                print(name, c)
            case text:
                print(name, "read")
    match fs.write_file("NUL", "x"):
        case IoError(p, c):
            print("write", c)
        case done:
            print("write", "ok")
    match fs.read_file("conx.txt"):
        case IoError(p, c):
            print("conx", c)
        case text:
            print("conx", text)
    return None
'''


def _row(name, verdict):
    print(("✅" if verdict is None else "❌") + f" {name}")
    if verdict is not None:
        print(f"   {verdict}")
    return 0 if verdict is None else 1


def _root_row(binary_path):
    fixtures = SYSTEM_TEST_DIR / "fixtures"
    r = run_capped([binary_path, "--quiet", "--file-root", str(fixtures),
                    str(fixtures / "os_root_chdir.velo")],
                   timeout=t(60), **TEXT_UTF8)
    got = [line.rstrip() for line in r.stdout.splitlines()]
    if r.returncode != 0 or got != _ROOT_WANT:
        return f"rc={r.returncode} stdout={got!r} stderr={r.stderr!r}"
    return None


def _proc_cwd_row(binary_path):
    with tempfile.TemporaryDirectory(dir=os.getcwd()) as tmp:
        Path(tmp, "marker.txt").write_text("process")
        prog = Path(tmp, "cwd.velo")
        prog.write_text(_PROC_CWD_PROG)
        r = run_capped([binary_path, "--quiet", str(prog)], cwd=tmp,
                       timeout=t(60), **TEXT_UTF8)
    got = [line.rstrip() for line in r.stdout.splitlines()]
    if r.returncode != 0 or got != ["session", "process"]:
        return f"rc={r.returncode} stdout={got!r} stderr={r.stderr!r}"
    return None


def _cores_row(binary_path):
    with tempfile.TemporaryDirectory(dir=os.getcwd()) as tmp:
        prog = Path(tmp, "cores.velo")
        prog.write_text(_CORES_PROG)
        r = run_capped([binary_path, "--quiet", "--cores", "4", str(prog)],
                       cwd=tmp, timeout=t(120), **TEXT_UTF8)
    got = [line.rstrip() for line in r.stdout.splitlines()]
    if r.returncode != 0 or got != ["0 0 a"]:
        return f"rc={r.returncode} stdout={got!r} stderr={r.stderr!r}"
    return None


def _late_root_row(binary_path):
    with tempfile.TemporaryDirectory(dir=os.getcwd()) as tmp:
        Path(tmp, "outside.txt").write_text("outside")
        root = Path(tmp, "root")
        root.mkdir()
        prog = Path(root, "late.velo")
        prog.write_text(_LATE_ROOT_PROG)
        r = run_capped([binary_path, "--quiet", "--file-root", str(root),
                        str(prog)], cwd=str(root), timeout=t(60), **TEXT_UTF8)
    got = [line.rstrip() for line in r.stdout.splitlines()]
    if r.returncode != 0 or got != ["cleared True", "outside 1402",
                                    "child 1402"]:
        return f"rc={r.returncode} stdout={got!r} stderr={r.stderr!r}"
    return None


def _dos_device_row(binary_path):
    with tempfile.TemporaryDirectory(dir=os.getcwd()) as tmp:
        root = Path(tmp, "root")
        (root / "sub").mkdir(parents=True)
        Path(root, "conx.txt").write_text("fine")
        prog = Path(root, "dev.velo")
        prog.write_text(_DOS_DEVICE_PROG)
        r = run_capped([binary_path, "--quiet", "--file-root", str(root),
                        str(prog)], cwd=str(root), timeout=t(60), **TEXT_UTF8)
    got = [line.rstrip() for line in r.stdout.splitlines()]
    want = ["CON 1402", "nul.txt 1402", "sub/Com1.log 1402", "aux. 1402",
            "lpt9 1402", "sub/PRN 1402", "write 1402", "conx fine"]
    if r.returncode != 0 or got != want:
        return f"rc={r.returncode} stdout={got!r} stderr={r.stderr!r}"
    return None


def _guarded(row, binary_path, secs):
    """The row's verdict; a TimeoutExpired (or OutputRunaway) fails this row
    only, so the shard and the groups after it still run. `secs` is the
    row's clock, for the failure note."""
    try:
        return row(binary_path)
    except subprocess.TimeoutExpired:
        return timeout_note(secs)


def run_os_sessions_tests(binary_path):
    """The --file-root rows everywhere; the process cwd row on Linux only
    (it reads /proc/self/cwd)."""
    binary_path = str(Path(binary_path).resolve())
    failures = _row("os_chdir_under_file_root",
                    _guarded(_root_row, binary_path, 60))
    failures += _row("os_domain_sessions_on_four_cores",
                     _guarded(_cores_row, binary_path, 120))
    failures += _row("os_setenv_cannot_widen_the_root",
                     _guarded(_late_root_row, binary_path, 60))
    if common.TARGET_WINDOWS:
        failures += _row("file_root_refuses_dos_device_names",
                         _guarded(_dos_device_row, binary_path, 60))
    if sys.platform.startswith("linux") and not common.TARGET_WINDOWS:
        failures += _row("os_chdir_leaves_the_process_cwd",
                         _guarded(_proc_cwd_row, binary_path, 60))
    return 1 if failures else 0
