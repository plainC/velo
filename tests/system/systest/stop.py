# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""A signal stops a program gracefully. tools/stop_signals.sh is the POSIX gate;
this group is what also runs under wine, whose loader turns SIGINT into the
console's Ctrl-C event for velo.exe. Wine's SIGTERM ends the process before any
handler, so one row per park: SIGINT, 130, and the defer's line. One more row
is a program that takes Ctrl-C (the `signals` module): its own status and
lines, which on Windows is the console Ctrl-C arm of the listeners. On Windows
itself the rows are Ctrl-Break, which velo counts as SIGTERM, sent to a process
group of the fixture's own: untaken it is the stop, 143; taken it is the
program's value 15."""

import os
import shutil
import signal
import subprocess
import tempfile
import time

from . import common
from .common import SCRIPT_DIR, t


def _sigint_default():
    """A job started in the background inherits SIGINT ignored, which a program
    must keep."""
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    common.die_with_harness()


def _stop_row(binary_path, name, want_rc=130, want_out="cleanup",
              ctrl_break=False):
    """Runs fixture `name` to its ready file, sends SIGINT (Ctrl-Break to its
    own process group with `ctrl_break`, on Windows), returns a verdict: None
    when it ended with `want_rc` having printed `want_out`."""
    tmpdir = tempfile.mkdtemp(dir=os.getcwd())
    try:
        shutil.copy(SCRIPT_DIR / (name + ".velo"), tmpdir)
        out_path = os.path.join(tmpdir, "out")
        if ctrl_break:
            spawn = {"creationflags": subprocess.CREATE_NEW_PROCESS_GROUP}
        else:
            spawn = {"preexec_fn": _sigint_default}
        with open(out_path, "wb") as out, open(os.devnull, "rb") as nul:
            proc = subprocess.Popen(
                [binary_path, "--quiet", name + ".velo"], cwd=tmpdir,
                stdin=nul, stdout=out, stderr=subprocess.DEVNULL, **spawn)
        try:
            ready = os.path.join(tmpdir, "stop.ready")
            limit = time.monotonic() + t(20.0)
            while not os.path.exists(ready):
                if proc.poll() is not None or time.monotonic() > limit:
                    return f"never ready (rc={proc.poll()})"
                time.sleep(0.02)
            try:
                proc.send_signal(signal.CTRL_BREAK_EVENT if ctrl_break
                                 else signal.SIGINT)
            except OSError as e:
                return f"could not send the signal: {e}"
            rc = proc.wait(timeout=t(20.0))
        except subprocess.TimeoutExpired:
            return "did not stop"
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        with open(out_path, encoding="utf-8") as f:
            text = f.read()
        if rc != want_rc or text.strip() != want_out:
            return f"rc={rc} stdout={text!r}"
        return None
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


def run_stop_signal_tests(binary_path):
    """One row per park, and the program that takes Ctrl-C."""
    ctrl_break = common.TARGET_WINDOWS and not common.HOST_WINE
    failures = 0
    if ctrl_break:
        rows = [("stop_recv", 143, "cleanup"),
                ("stop_term_take", 0, "term 15\ncleanup")]
    else:
        rows = [(name, 130, "cleanup")
                for name in ("stop_recv", "stop_sleep", "stop_accept")]
        rows.append(("stop_int_take", 3, "interrupt 2\ncleanup"))
    for name, want_rc, want_out in rows:
        verdict = _stop_row(binary_path, name, want_rc, want_out, ctrl_break)
        kind = "ctrl_break" if ctrl_break else "sigint"
        print(("✅" if verdict is None else "❌") + f" {kind}_{name}")
        if verdict is not None:
            failures += 1
            print(f"   {verdict}")
    return 1 if failures else 0
