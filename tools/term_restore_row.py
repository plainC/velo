#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""One run of a tests/system/scripts/term_*.velo program on a pseudo-terminal
for tools/term_restore.sh: wait for READY, send the signals, and say how the
program ended and what it left the terminal as.

Usage: term_restore_row.py <dir> <sig|keys|tui|-> <sig2|-> <command...>

`keys` types a fixed script of keys, a paste and a mouse report instead of
sending a signal. `tui` runs a full-screen program on an 80x24 terminal: it
waits for the program's first frame (its title, `vtop`) instead of READY and
types arrows, Tab and the `q` that ends it. Prints one line:
`status=<n> ready=<0|1> sane=<0|1> left=<0|1> warn=<a>/<b> ms=<n>
events=<a;b;...>`, where the events are the lines the program printed after
READY and `warn` counts the runtime's WARN lines written after READY on the
alternate screen (a) and after the program left it (b).
`sane` is the terminal's input and local modes after the run equal to before
it; `left` is the leave sequences of the alternate screen and the hidden cursor
written after READY. Runs with <dir> as the program's cwd; the program leads a
session of its own and is killed if it outlives the row.
"""

import fcntl
import os
import re
import select
import signal
import struct
import subprocess
import sys
import termios
import time

READY_S = 20
# What `keys` types, each after the last has been read: a key, an arrow with
# Ctrl, Ctrl-C, a lone ESC, a paste, a mouse press, then the `q` that ends it.
KEYS = (b"a", b"\x1b[1;5A", b"\x03", b"\x1b", b"\x1b[200~xy\nz\x1b[201~",
        b"\x1b[<0;3;4M", b"q")
# What `tui` types, each after the last has been read: Down, j, Up, Tab twice,
# then `q`.
TUI_KEYS = (b"\x1b[B", b"j", b"\x1b[A", b"\t", b"\t", b"q")
TUI_SIZE = (24, 80)
END_S = 30
LEAVE = (b"\x1b[?25h", b"\x1b[?1049l")
# A runtime diagnostic's level (velo/utils/log.h).
WARN = b"] [WARN] ["
# The bytes kept of a program's output: the row needs the leave sequences.
OUT_CAP = 1 << 20


def read_some(fd, buf, until):
    """Reads @p fd into @p buf until @p until (a monotonic deadline) or EOF."""
    while time.monotonic() < until:
        r, _, _ = select.select([fd], [], [], 0.05)
        if not r:
            return True
        try:
            data = os.read(fd, 65536)
        except OSError:
            return False
        if not data:
            return False
        if len(buf) < OUT_CAP:
            buf.extend(data[: OUT_CAP - len(buf)])
    return True


def main(argv):
    if len(argv) < 5:
        print("usage: term_restore_row.py <dir> <sig|-> <sig2|-> <cmd...>",
              file=sys.stderr)
        return 2
    cwd, sig, sig2, cmd = argv[1], argv[2], argv[3], argv[4:]
    master, slave = os.openpty()
    marker = b"READY"
    if sig == "tui":
        fcntl.ioctl(slave, termios.TIOCSWINSZ,
                    struct.pack("HHHH", TUI_SIZE[0], TUI_SIZE[1], 0, 0))
        marker = b"vtop"
    before = termios.tcgetattr(slave)
    slave_name = os.ttyname(slave)
    start = time.monotonic()
    proc = subprocess.Popen(cmd, stdin=slave, stdout=slave, stderr=slave,
                            cwd=cwd, start_new_session=True)
    # Test seam: a program that prints and exits before the row first reads.
    time.sleep(float(os.environ.get("VELO_TERM_ROW_DELAY_S") or "0"))
    out = bytearray()
    ready = False
    deadline = time.monotonic() + READY_S
    while time.monotonic() < deadline and proc.poll() is None:
        read_some(master, out, time.monotonic() + 0.1)
        if marker in out:
            ready = True
            break
    if not ready:
        # A program that exits at once leaves its output in the pty: the
        # loop above stops on the exit, not on the read.
        read_some(master, out, time.monotonic() + 0.2)
        ready = marker in out
    at = out.find(marker)
    if ready and sig in ("keys", "tui"):
        for k in (KEYS if sig == "keys" else TUI_KEYS):
            os.write(master, k)
            read_some(master, out, time.monotonic() + 0.15)
    elif ready and sig != "-" and proc.poll() is None:
        os.kill(proc.pid, getattr(signal, "SIG" + sig))
        if sig2 != "-":
            read_some(master, out, time.monotonic() + 0.3)
            if proc.poll() is None:
                os.kill(proc.pid, getattr(signal, "SIG" + sig2))
    end = time.monotonic() + END_S
    while proc.poll() is None and time.monotonic() < end:
        read_some(master, out, time.monotonic() + 0.1)
    if proc.poll() is None:
        os.killpg(proc.pid, signal.SIGKILL)
        proc.wait()
    ms = int((time.monotonic() - start) * 1000)
    read_some(master, out, time.monotonic() + 0.2)
    try:
        after = termios.tcgetattr(slave)
    except termios.error:
        # macOS revokes a session's terminal when its leader exits, and this
        # descriptor with it: a fresh open still reads the same terminal.
        fd = os.open(slave_name, os.O_RDWR | os.O_NOCTTY)
        try:
            after = termios.tcgetattr(fd)
        finally:
            os.close(fd)
    os.close(slave)
    os.close(master)
    rc = proc.returncode
    status = 128 - rc if rc < 0 else rc
    tail = bytes(out[at:]) if at >= 0 else b""
    left = all(seq in tail for seq in LEAVE)
    cut = tail.rfind(LEAVE[1])
    on_screen = tail[:cut] if cut >= 0 else tail
    after_leave = tail[cut:] if cut >= 0 else b""
    # PENDIN is the terminal's state, not a mode: macOS sets it whenever
    # ICANON comes back on.
    pendin = getattr(termios, "PENDIN", 0)
    sane = (before[0] == after[0]
            and before[3] & ~pendin == after[3] & ~pendin)
    text = re.sub(rb"\x1b\[[0-9;?<]*[A-Za-z~]", b"", tail.replace(b"\r", b""))
    events = ";".join(l.decode("utf-8", "replace")
                      for l in text.split(b"\n")[1:] if l)
    print("status=%d ready=%d sane=%d left=%d warn=%d/%d ms=%d events=%s"
          % (status, ready, sane, left, on_screen.count(WARN),
             after_leave.count(WARN), ms, events))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
