# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The Windows pipeline rows of the `shell_pipes` group (pipes on Windows are
sockets, velo_ipc_pipe). Moved verbatim out of systest/shell.py, which calls
_run_windows_pipe_tests."""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

from . import common
from .common import (SCRIPT_DIR, TEXT_UTF8, die_with_harness, run_capped, t,
    timeout_note)
from .shell import (FAULT_PROGRAM, LINES_PROGRAM, NEWLINES_PROGRAM,
    NEWLINES_STDOUT, PROC_BAD, SLOT_PROGRAM, WIN_JOB, _pipe_argv,
    _pipe_prepare, shell_backends)

# (name, line, expected stdout, status, {file: expected text})
WINDOWS_PIPE_CASES = [
    # kill -0 on a pid that is none (OpenProcess fails): status 1.
    ("kill_no_such_pid", "kill -0 99999999; echo $?", "1\n", 0, {}),
    ("module_to_module", "cat in.txt | head -n 2", "a\nb\n", 0, {}),
    ("builtin_to_module", "help | head -n 1", "Commands:\n", 0, {}),
    ("c_row_to_module", "proc 99999 | head -n 1", PROC_BAD, 0, {}),
    ("module_to_c_row", "cat in.txt | eval 1", "1\n", 0, {}),
    ("c_rows_together", "proc 99999 | proc 99999 | cat", PROC_BAD, 0, {}),
    ("module_to_program", "cat in.txt | findstr /r \"^\"", "a\nb\nc\n", 0, {}),
    ("program_to_module", "cmd /c echo hi | wc -l", "1\n", 0, {}),
    ("program_to_program", "cmd /c echo hi | findstr /r \"^\"", "hi\n", 0, {}),
    ("long_chain_eof", "echo a | cat | cat | cat | cat | wc -l", "1\n", 0, {}),
    ("big_stream", "cat big.txt | wc -l", "60000\n", 0, {}),
    ("big_stream_through_a_program", "cat big.txt | findstr /r \"^\" | wc -l",
     "60000\n", 0, {}),
    # CRLF text: a line reader takes the CR with the LF, and in.txt is such a
    # file on Windows and not under wine, so these name the bytes.
    ("crlf_to_stdout", "cat crlf.txt", "a\nb\n", 0, {}),
    ("crlf_through_a_pipe", "cat crlf.txt | head -n 2", "a\nb\n", 0, {}),
    ("program_crlf_to_module", "cmd /c echo hi | head -n 1", "hi\n", 0, {}),
    # A File slot, which a program takes as a handle with its offset.
    ("program_to_file", "cmd /c echo hi > f", "", 0, {"f": "hi\n"}),
    ("file_to_program", "findstr /r \"^\" < in.txt", "a\nb\nc\n", 0, {}),
    ("program_appends", "cmd /c echo hi >> g", "", 0, {"g": "before\nhi\n"}),
    ("redirect_in_a_pipe", "cat < in.txt | wc -l > f", "", 0, {"f": "3\n"}),
    # stderr over a pipe end: a print, then a stage's own diagnostic.
    ("stderr_into_a_pipe", "cat nosuchfile 2>&1 | wc -l", "1\n", 0, {}),
    ("diagnostic_into_a_pipe", "nosuchcommand 2>&1 | wc -l", "1\n", 0, {}),
    ("c_row_to_file", "proc 99999 > f", "", 1, {"f": PROC_BAD}),
    # Status.
    ("last_status_wins", 'cmd /c "exit 3" | cmd /c "exit 4"', "", 4, {}),
    ("missing_last_is_127", "echo x | nosuchcommand", "", 127, {}),
    # STATUS_CONTROL_C_EXIT (0xC000013A), what Ctrl-C ends a console program
    # with, is 130 as on POSIX; another NTSTATUS stays the code itself.
    ("ctrl_c_exit_is_130", 'cmd /c "exit -1073741510"; echo $?', "130\n", 0,
     {}),
    # `$?` keeps the code's low byte: 0xC0000005 is 5, not a signal's 128 + n.
    ("ntstatus_stays_code", 'cmd /c "exit -1073741819"; echo $?', "5\n", 0,
     {}),
    ("pipefail", 'set -o pipefail; cmd /c "exit 3" | cat', "", 3, {}),
    # A reader that goes stops its writer, of every kind.
    ("reader_gone_module", "set -o pipefail; cat big.txt | head -n 1 > f", "",
     141, {"f": "line\n"}),
    ("reader_gone_builtin", 'help | cmd /c "exit 5"', "", 5, {}),
    ("reader_gone_c_row", 'proc 0 | cmd /c "exit 5"', "", 5, {}),
    ("reader_gone_program",
     "set -o pipefail; velo.exe --quiet forever.velo | head -n 2 > f", "", 141,
     {"f": "y\ny\n"}),
    # The sh subset, which has no program to lean on there: `[`, `test`, `echo`
    # and `printf` are the shell's own.
    ("builtin_bracket", "[ a = a ] && test 2 -gt 1 && echo y; [ -f in.txt ] "
     "&& echo file", "y\nfile\n", 0, {}),
    ("builtin_printf_echo", "printf '%s-%03d\\n' a 7; echo -n x; echo y",
     "a-007\nxy\n", 0, {}),
    ("function_and_case", "f() { case $1 in a*) echo \"A $#\";; *) echo "
     "other;; esac; }; f ab c; f z", "A 2\nother\n", 0, {}),
    ("subshell_and_substitution", "x=1; (x=2); y=$(echo $x); echo \"$x $y\"",
     "1 1\n", 0, {}),
    ("read_a_crlf_line", "read -r a < crlf.txt; echo \"[$a]\"", "[a]\n", 0,
     {}),
    ("parameter_forms", "s=abc.txt; echo \"${s%.txt} ${#s} ${u:-d}\"",
     "abc 7 d\n", 0, {}),
    ("glob_relative", "echo *.txt", "big.txt crlf.txt in.txt\n", 0, {}),
    ("export_to_a_program", "export VSH_W=seen; cmd /c echo %VSH_W%",
     "seen\n", 0, {}),
    ("job_and_wait", "cmd /c \"exit 3\" & wait $!; echo $?", "3\n", 0, {}),
    # `kill` stops a job through the launcher's tree stop; TERM and KILL only.
    ("kill_a_job", WIN_JOB + "kill $!; wait $!; echo $?", "143\n", 0, {}),
    ("kill_9_a_job", WIN_JOB + "kill -9 $!; wait $!; echo $?", "137\n", 0,
     {}),
    ("kill_a_signal_windows_lacks", WIN_JOB + "kill -s INT $!; echo $?",
     "2\n", 0, {}),
    ("kill_list_a_status", "kill -l 143", "TERM\n", 0, {}),
]


# Pipe programs, each case of 45_task_stdio.velo with its output, on the VM: no
# gate here compiles C. A byte count of printed lines is one higher a line than
# on POSIX, since print writes "\r\n" there; a count of write()s is not.
WINDOWS_STDIO_CASES = [
    ("stdio_ctx_if", "100100 1\n"),
    ("stdio_ctx_domain", "100100 50\n"),
    ("stdio_ctx_select", "100100 5\n"),
    ("stdio_ctx_write", "100000 6\n"),
    ("stdio_yes_head", "y\ny\ny\nhead 3\ndone\n"),
    ("stdio_broken_pipe_in_a_called_helper", "end\n"),
    ("stdio_cancel_at_a_full_pipe", "end\n"),
    ("stdio_two_jobs_two_redirects", "20000 30000\n"),
    ("stdio_slot_pipe_set_in_a_parking_callee", "7\n"),
]


# How many 1000-byte lines a socket pipe may take with no reader: its 64 KiB is
# 65 of them; twice that where the kernel doubles every SO_SNDBUF and SO_RCVBUF
# asked for, as Linux does under wine; and half as much again for what a kernel
# accounts per segment. docs/task-stdio-design.md, *Windows*.
WINDOWS_PIPE_HOLDS_LINES = 200


WINDOWS_BACKPRESSURE = "stdio_backpressure_stops_the_writer"


WINDOWS_BIG_LINES = 60000


WINDOWS_FOREVER = ('"""Writes until stopped."""\n\ntask main() -> int:\n'
                   '    """Prints."""\n    while True:\n'
                   '        print("y")\n    return 0\n')


def _windows_row_errors(r, want_out, want_status, files, tmp):
    """What a row got wrong. A program's text is CRLF on Windows."""
    errs = []
    got_out = r.stdout.replace("\r\n", "\n")
    if r.returncode != want_status:
        errs.append(f"status {r.returncode}, want {want_status}")
    if got_out != want_out:
        errs.append(f"stdout {got_out!r}, want {want_out!r}")
    for path, text in files.items():
        try:
            with open(os.path.join(tmp, path), encoding="utf-8") as f:
                got = f.read().replace("\r\n", "\n")
        except OSError as e:
            got = str(e)
        if got != text:
            errs.append(f"{path} holds {got!r}, want {text!r}")
    return errs


def _windows_report(name, errs, r):
    """Prints a row's verdict; 1 when it failed."""
    print(("✅" if not errs else "❌") + f" {name}")
    if not errs:
        return 0
    for e in errs:
        print(f"   -> {e}")
    print(f"   --- stderr ---\n{r.stderr.strip()[-400:]}")
    return 1


def _windows_run(argv, tmp, name, env=None, empty_ok=False):
    """A row's run; None and a report when it timed out. @p empty_ok: the
    row's program legitimately prints nothing."""
    try:
        return run_capped(argv, input="", cwd=tmp, timeout=t(60), env=env,
                          empty_ok=empty_ok, **TEXT_UTF8)
    except subprocess.TimeoutExpired:
        print(f"❌ {name} ({timeout_note(60)})")
        return None


def _windows_shell_rows(binary, vsh, tmp):
    failures = 0
    for backend in shell_backends():
        for name, line, want_out, want_status, files in WINDOWS_PIPE_CASES:
            _pipe_prepare(tmp)
            name = f"{backend} {name}"
            r = _windows_run(_pipe_argv(binary, vsh, backend, line), tmp, name,
                             empty_ok=not want_out)
            if r is None:
                failures += 1
                continue
            failures += _windows_report(name, _windows_row_errors(
                r, want_out, want_status, files, tmp), r)
    return failures


def _windows_cd_row(binary, vsh, tmp):
    """`cd` moves where a program runs and where `.\\name.exe` is found
    (gitea #2199): a copy of velo, with the DLLs beside it, in `rd` runs a
    program named relative to its own directory, and `cmd` and a redirect
    read `rd`'s file."""
    rd = os.path.join(tmp, "rd")
    os.makedirs(rd, exist_ok=True)
    exe = binary
    if not exe.lower().endswith(".exe"):
        # The wine gate's wrapper script names the velo.exe it runs.
        with open(binary, encoding="utf-8") as f:
            exe = re.search(r'"([^"]+\.exe)"', f.read()).group(1)
    here = os.path.dirname(exe)
    shutil.copy(exe, os.path.join(rd, "stem.exe"))
    for name in os.listdir(here):
        if name.lower().endswith(".dll"):
            shutil.copy(os.path.join(here, name), rd)
    with open(os.path.join(rd, "hi.velo"), "w", encoding="utf-8") as f:
        f.write('"""A program run from its own directory."""\n\n\n'
                'task main() -> int:\n    """Says so."""\n'
                '    print("stem")\n    return 0\n')
    with open(os.path.join(rd, "here.txt"), "w", encoding="utf-8") as f:
        f.write("yes\n")
    line = ("(cd rd && '.\\stem.exe' --quiet hi.velo); "
            "(cd rd && cmd /c type here.txt); "
            "cd rd && findstr /r \"^\" < here.txt")
    failures = 0
    for backend in shell_backends():
        _pipe_prepare(tmp)
        name = f"{backend} cd_moves_a_program"
        r = _windows_run(_pipe_argv(binary, vsh, backend, line), tmp, name)
        if r is None:
            failures += 1
            continue
        failures += _windows_report(name, _windows_row_errors(
            r, "stem\nyes\nyes\n", 0, {}, tmp), r)
    return failures


def _windows_repl_row(binary, tmp):
    """`velo --shell`, the velo REPL, driven by a piped script: the built-ins,
    a variable kept from one line to the next, a pipeline, a program, and the
    status `$?` reads; `exit` ends the session with 0."""
    _pipe_prepare(tmp)
    script = ("x=1; [ $x -eq 1 ] && echo builtins\n"
              "cat in.txt | wc -l\n"
              "cmd /c echo program\n"
              'cmd /c "exit 3"\n'
              "echo status=$? kept=$x\n"
              "exit\n"
              "echo never\n")
    name = "repl"
    try:
        r = run_capped([binary, "--quiet", "--cores", "2", "--shell"],
                       input=script, cwd=tmp, timeout=t(60), **TEXT_UTF8)
    except subprocess.TimeoutExpired:
        print(f"❌ {name} ({timeout_note(60)})")
        return 1
    out = r.stdout.replace("\r\n", "\n")
    errs = []
    if r.returncode != 0:
        errs.append(f"status {r.returncode}, want 0")
    pos = 0
    for want in ("Velo interactive shell", "velo> builtins\n", "velo> 3\n",
                 "velo> program\n", "velo> status=3 kept=1\n"):
        at = out.find(want, pos)
        if at < 0:
            errs.append(f"missing or out of order: {want!r} in {out!r}")
            break
        pos = at + len(want)
    if "never" in out:
        errs.append("a line after `exit` ran")
    return _windows_report(name, errs, r)


def _windows_script_row(binary, tmp):
    """A pipeline in a `.velosh`, which `--shell-cmd` shares only its parser
    with."""
    script = os.path.join(tmp, "pipe.velosh")
    with open(script, "w", encoding="utf-8") as f:
        f.write("cat in.txt | head -n 1\nhelp | wc -l > f\ncat in.txt | wc -l\n")
    r = _windows_run([binary, "--quiet", "--cores", "2", script], tmp, "script")
    if r is None:
        return 1
    return _windows_report("script", _windows_row_errors(
        r, "a\n3\n", 0, {}, tmp), r)


def _windows_stdio_rows(binary, tmp):
    failures = 0
    source = (Path(__file__).resolve().parents[2]
              / "lang_cases/codegen/45_task_stdio.velo").read_text("utf-8")
    bodies = dict(c.split("\n", 1) for c in source.split("# @case ")[1:])
    for name, want in WINDOWS_STDIO_CASES:
        path = os.path.join(tmp, name + ".velo")
        with open(path, "w", encoding="utf-8") as f:
            f.write(bodies[name])
        r = _windows_run([binary, "--quiet", path], tmp, name)
        if r is None:
            failures += 1
            continue
        failures += _windows_report(name, _windows_row_errors(
            r, want, 0, {}, tmp), r)
    return failures + _windows_backpressure_row(binary, tmp, bodies)


def _windows_backpressure_row(binary, tmp, bodies):
    """The writer stops at what the socket holds; the count is in the row, so a
    failure on a box nobody can reach still says what it measured."""
    path = os.path.join(tmp, "backpressure.velo")
    body = bodies[WINDOWS_BACKPRESSURE].replace("print(seen <= holds)",
                                                "print(seen)")
    assert "print(seen)" in body, "the case no longer prints the bound check"
    with open(path, "w", encoding="utf-8") as f:
        f.write(body)
    r = _windows_run([binary, "--quiet", path], tmp, WINDOWS_BACKPRESSURE)
    if r is None:
        return 1
    lines = r.stdout.split()
    seen = int(lines[0]) if lines and lines[0].isdigit() else -1
    print(f"   a pipe held {seen} lines")
    want = f"{seen}\n1001000 1000\n"
    errs = _windows_row_errors(r, want, 0, {}, tmp)
    if not 0 < seen <= WINDOWS_PIPE_HOLDS_LINES:
        errs.append(f"held {seen} lines, bound {WINDOWS_PIPE_HOLDS_LINES}")
    return _windows_report(WINDOWS_BACKPRESSURE, errs, r)


def _windows_bytes_row(name, argv, tmp, want_out, want_err_end=None,
                       files=None):
    """A row on the bytes a stream holds."""
    try:
        r = run_capped(argv, input=b"", cwd=tmp, timeout=t(60),
                       empty_ok=not want_out and not want_err_end)
    except subprocess.TimeoutExpired:
        print(f"❌ {name} ({timeout_note(60)})")
        return 1
    errs = []
    if want_out is not None and r.stdout != want_out:
        errs.append(f"stdout {r.stdout!r}, want {want_out!r}")
    if want_err_end is not None and not r.stderr.endswith(want_err_end):
        errs.append(f"stderr {r.stderr[-60:]!r} does not end {want_err_end!r}")
    for path, data in (files or {}).items():
        with open(os.path.join(tmp, path), "rb") as f:
            got = f.read(1 << 16)
        if got != data:
            errs.append(f"{path} holds {got!r}, want {data!r}")
    print(("✅" if not errs else "❌") + f" {name}")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _windows_redirect_row(binary, path, tmp):
    """`velo prog > f`: the file holds print's CRLF and write's bytes."""
    out_path = os.path.join(tmp, "redirected.txt")
    with open(out_path, "wb") as out, open(os.devnull, "rb") as null:
        try:
            subprocess.run([binary, "--quiet", path], stdin=null, stdout=out,
                           cwd=tmp, timeout=t(60), check=False)
        except subprocess.TimeoutExpired:
            print(f"❌ redirect_holds_text_and_bytes ({timeout_note(60)})")
            return 1
    with open(out_path, "rb") as f:
        got = f.read(1 << 16)
    ok = got == NEWLINES_STDOUT
    print(("✅" if ok else "❌") + " redirect_holds_text_and_bytes")
    if not ok:
        print(f"   -> holds {got!r}, want {NEWLINES_STDOUT!r}")
    return 0 if ok else 1


def _windows_no_bare_lf_row(name, argv, tmp, stream, must_hold, env=None):
    """Messages of the tool and the runtime: every line end is CRLF."""
    try:
        r = run_capped(argv, input=b"", cwd=tmp, timeout=t(60), env=env)
    except subprocess.TimeoutExpired:
        print(f"❌ {name} ({timeout_note(60)})")
        return 1
    data = r.stdout if stream == "stdout" else r.stderr
    errs = []
    if must_hold not in data:
        errs.append(f"{stream} lacks {must_hold!r}: {data[-200:]!r}")
    bare = data.count(b"\n") - data.count(b"\r\n")
    if bare != 0:
        errs.append(f"{bare} bare LF in {stream}: {data[-200:]!r}")
    if b"\r\r" in data:
        errs.append(f"a doubled CR in {stream}: {data[-200:]!r}")
    print(("✅" if not errs else "❌") + f" {name}")
    for e in errs:
        print(f"   -> {e}")
    return 1 if errs else 0


def _windows_message_rows(binary, prog, tmp):
    """The text_eol gate's rule, seen from outside: a report, a CLI error and
    a C command's text end their lines in CRLF."""
    env = dict(os.environ, VELO_MEMSTATS="1")
    failures = _windows_no_bare_lf_row(
        "memstats_report_is_text", [binary, "--quiet", prog], tmp, "stderr",
        b"velo-memstats", env)
    failures += _windows_no_bare_lf_row(
        "cli_message_is_text", [binary, "--quiet", "--cores", "0", prog], tmp,
        "stderr", b"--cores")
    failures += _windows_no_bare_lf_row(
        "c_command_text_is_text",
        [binary, "--quiet", "--cores", "2", "--shell-cmd", "help"], tmp,
        "stdout", b"Commands:")
    failures += _windows_bytes_row(
        "c_command_text_to_a_file",
        [binary, "--quiet", "--cores", "2", "--shell-cmd", "help > h.txt"],
        tmp, b"", files={})
    with open(os.path.join(tmp, "h.txt"), "rb") as f:
        held = f.read(1 << 16)
    ok = held.startswith(b"Commands:\r\n") and b"\r\r" not in held and \
        held.count(b"\n") == held.count(b"\r\n")
    print(("✅" if ok else "❌") + " c_command_text_file_is_text")
    if not ok:
        print(f"   -> h.txt holds {held[:120]!r}")
        failures += 1
    return failures


def _windows_newline_rows(binary, vsh, tmp):
    """Windows newlines: text output says CRLF, bytes stay bytes."""
    prog = os.path.join(tmp, "newlines.velo")
    with open(prog, "w", encoding="utf-8") as f:
        f.write(NEWLINES_PROGRAM)
    fault = os.path.join(tmp, "fault.velo")
    with open(fault, "w", encoding="utf-8") as f:
        f.write(FAULT_PROGRAM)
    failures = _windows_bytes_row(
        "print_text_write_bytes", [binary, "--quiet", prog], tmp,
        NEWLINES_STDOUT, files={"nl.txt": b"p\r\nw\n"})
    failures += _windows_redirect_row(binary, prog, tmp)
    failures += _windows_bytes_row("fault_line_is_text",
                                   [binary, "--quiet", fault], tmp, None,
                                   b"range\r\n")
    failures += _windows_message_rows(binary, prog, tmp)
    for backend in shell_backends():
        failures += _windows_bytes_row(
            f"{backend} crlf_to_stdout_bytes",
            _pipe_argv(binary, vsh, backend, "cat crlf.txt"), tmp,
            b"a\r\nb\r\n")
    return failures


def _windows_lines_row(binary, tmp):
    """readline (minus its kept newline), `for line in f` and lines() agree on
    a CRLF line's end."""
    path = os.path.join(tmp, "lines.velo")
    with open(path, "w", encoding="utf-8") as f:
        f.write(LINES_PROGRAM)
    r = _windows_run([binary, "--quiet", path], tmp, "crlf_line_readers")
    if r is None:
        return 1
    return _windows_report("crlf_line_readers", _windows_row_errors(
        r, "1\n1\n1\n1\n1\n", 0, {}, tmp), r)


def _windows_slot_row(binary, tmp):
    """A File in a task's slot is the program's stream, offset and all."""
    path = os.path.join(tmp, "slot.velo")
    with open(path, "w", encoding="utf-8") as f:
        f.write(SLOT_PROGRAM)
    r = _windows_run([binary, "--quiet", path], tmp, "file_slot_to_a_program",
                     empty_ok=True)
    if r is None:
        return 1
    return _windows_report("file_slot_to_a_program", _windows_row_errors(
        r, "", 0, {"slot.txt": "first\nsecond\nthird\n"}, tmp), r)


def _run_windows_pipe_tests(binary, vsh):
    """Pipes on Windows, where one is a socket (velo_ipc_pipe)."""
    tmp = common.mkdtemp()
    print(f"\n🐚 Running {len(WINDOWS_PIPE_CASES)} Windows pipeline rows on "
          f"{' and '.join(shell_backends())}.\n")
    with open(os.path.join(tmp, "big.txt"), "w", encoding="utf-8",
              newline="") as f:
        f.write("line\n" * WINDOWS_BIG_LINES)
    with open(os.path.join(tmp, "crlf.txt"), "w", encoding="utf-8",
              newline="") as f:
        f.write("a\r\nb\r\n")
    with open(os.path.join(tmp, "forever.velo"), "w", encoding="utf-8") as f:
        f.write(WINDOWS_FOREVER)
    try:
        failures = _windows_shell_rows(binary, vsh, tmp)
        failures += _windows_cd_row(binary, vsh, tmp)
        failures += _windows_script_row(binary, tmp)
        failures += _windows_repl_row(binary, tmp)
        failures += _windows_stdio_rows(binary, tmp)
        failures += _windows_slot_row(binary, tmp)
        failures += _windows_lines_row(binary, tmp)
        failures += _windows_newline_rows(binary, vsh, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    return failures
