#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""`velo --shell` on a pseudo-terminal, driven through a whole session for
tools/shell_session.sh: each row types a line (or a key) and checks what the
terminal shows before the next prompt. One line per row on stdout,
`ok <label>` or `FAIL <label>: <why>`, then `rows=<n> failed=<n>`; exit 1 when
a row failed.

Usage: shell_session.py <dir> <velo>

The shell runs with <dir> as its cwd, leads a session of its own with the pty
as its controlling terminal (so a typed Ctrl-C is the terminal's SIGINT to its
foreground group, as at a real terminal), and is killed if it outlives the run.
The Windows twin is tests/unit/test_shell_console.c, which replays the same
rows on a real console.
"""

import fcntl
import os
import re
import select
import signal
import subprocess
import sys
import termios
import time

PROMPT = b"velo> "
# How long a row waits for its prompt; scaled by VELO_SESSION_SCALE.
SCALE = float(os.environ.get("VELO_SESSION_SCALE", "1"))
ROW_S = 15 * SCALE
# A program that must still be waiting this long after its line was typed.
WAIT_S = 1.0
OUT_CAP = 1 << 20
# A CSI escape: the line editor's cursor moves and the prompt's colour.
CSI = re.compile(rb"\x1b\[[0-9;?]*[ -/]*[@-~]")


# The shell's parent: it leads a session on the pty, puts velo in a process
# group of its own and makes that the terminal's foreground group, as a login
# shell does. Velo's group then has a parent outside it in the same session,
# so it is not orphaned and the terminal's Ctrl-Z really stops what it sends
# SIGTSTP to (the kernel drops it for an orphaned group).
PARENT = r"""
import fcntl, os, signal, sys, termios, time
os.setsid()
fcntl.ioctl(0, termios.TIOCSCTTY, 0)
signal.signal(signal.SIGTTOU, signal.SIG_IGN)
pid = os.fork()
if pid == 0:
    os.setpgid(0, 0)
    while os.tcgetpgrp(0) != os.getpid():
        time.sleep(0.001)
    signal.signal(signal.SIGTTOU, signal.SIG_DFL)
    os.execvp(sys.argv[1], sys.argv[1:])
try:
    os.setpgid(pid, pid)
except OSError:
    pass
os.tcsetpgrp(0, pid)
_, st = os.waitpid(pid, 0)
code = os.waitstatus_to_exitcode(st)
sys.exit(128 - code if code < 0 else code)
"""


def session_procs(sid):
    """The (pid, comm, state) of every process in session @p sid."""
    out = []
    if not os.path.isdir("/proc"):
        # macOS: ps names them, and getsid(2) says whose session each is.
        ps = subprocess.run(["ps", "-A", "-o", "pid=,stat=,comm="],
                            capture_output=True, text=True, timeout=30)
        for line in ps.stdout.splitlines()[:100000]:
            fields = line.split(None, 2)
            if len(fields) < 3:
                continue
            try:
                if os.getsid(int(fields[0])) != sid:
                    continue
            except OSError:
                continue
            out.append((int(fields[0]), os.path.basename(fields[2]),
                        fields[1][0]))
        return out
    for name in os.listdir("/proc"):
        if not name.isdigit():
            continue
        try:
            with open(f"/proc/{name}/stat", "rb") as f:
                stat = f.read().decode("utf-8", "replace")
        except OSError:
            continue
        comm = stat[stat.find("(") + 1:stat.rfind(")")]
        rest = stat[stat.rfind(")") + 2:].split()
        if len(rest) > 3 and rest[3] == str(sid):
            out.append((int(name), comm, rest[0]))
    return out


class Session:
    """The shell's pty and everything it has written."""

    def __init__(self, cwd, velo, extra=None, shell=("--shell",),
                 log="error"):
        self.master, slave = os.openpty()

        env = dict(os.environ)
        # The runtime's own diagnostics (the slice watchdog's WARN under
        # load) share the terminal with the rows' answers: off by default,
        # on only for the row whose subject they are (`log=`).
        env["VELO_LOG_LEVEL"] = log
        for name in ("NO_COLOR", "FORCE_COLOR", "COLORTERM", "VELO_HISTFILE"):
            env.pop(name, None)
        # A terminal that takes colour and cursor moves, and a history kept
        # beside the cwd, never in the real home.
        env["TERM"] = "xterm"
        env["XDG_STATE_HOME"] = os.path.join(os.path.dirname(cwd), "state")
        env.update(extra or {})
        self.proc = subprocess.Popen([sys.executable, "-c", PARENT, velo,
                                      *shell], stdin=slave,
                                     stdout=slave, stderr=slave, cwd=cwd,
                                     env=env)
        # Kept open, so the terminal's flags can be read once the shell ends.
        self.slave = slave
        self.cwd = cwd
        self.out = b""
        self.mark = 0
        self.eof = False

    def pump(self, until):
        """Reads what is there until @p until (a monotonic deadline) or EOF."""
        while time.monotonic() < until and not self.eof:
            r, _, _ = select.select([self.master], [], [], 0.02)
            if not r:
                continue
            try:
                data = os.read(self.master, 65536)
            except OSError:
                data = b""
            if not data:
                self.eof = True
                return
            if len(self.out) < OUT_CAP:
                self.out += data

    def wait_for(self, needle, secs):
        """True once @p needle shows after the mark, within @p secs."""
        until = time.monotonic() + secs
        while True:
            if self.out.find(needle, self.mark) >= 0:
                return True
            if self.eof or time.monotonic() >= until:
                return False
            self.pump(min(until, time.monotonic() + 0.05))

    def wait_prompt(self, secs=ROW_S):
        """The text since the mark up to the next prompt, which moves the mark
        past it; None when no prompt came."""
        if not self.wait_for(PROMPT, secs):
            return None
        at = self.out.find(PROMPT, self.mark)
        text = self.out[self.mark:at]
        self.mark = at + len(PROMPT)
        return text

    def send(self, data):
        os.write(self.master, data)

    def stopped(self, comm):
        """True when a process named @p comm in the session is stopped."""
        return any(c == comm and st == "T"
                   for _, c, st in session_procs(self.proc.pid))

    def running(self, comm, count=1):
        """True when @p count processes named @p comm in the session run
        (neither stopped nor ended) and the terminal is cooked: the line has
        it, so a key is a signal to them and a typed line is theirs."""
        lflag = termios.tcgetattr(self.slave)[3]
        return (lflag & termios.ICANON != 0 and lflag & termios.ISIG != 0 and
                len([c for _, c, st in session_procs(self.proc.pid)
                     if c == comm and st not in ("T", "Z")]) >= count)

    def touch(self, name):
        """Makes the empty file @p name in the session's cwd."""
        with open(os.path.join(self.cwd, name), "wb"):
            pass

    def wait_until(self, cond, secs=ROW_S):
        """True once @p cond() holds within @p secs, reading the terminal
        meanwhile: a key a running program must take waits for that program,
        never for the clock."""
        until = time.monotonic() + secs
        while not cond():
            if self.eof or time.monotonic() >= until:
                return False
            self.pump(min(until, time.monotonic() + 0.05))
        return True

    def wait_exit(self, secs):
        """The shell's exit status within @p secs, else None. Reads the
        terminal meanwhile: on macOS a writer's drain (the shell restoring
        its modes) waits until the other end has read the output."""
        until = time.monotonic() + secs
        while self.proc.poll() is None and time.monotonic() < until:
            self.pump(min(until, time.monotonic() + 0.05))
            if self.eof:
                break
        try:
            return self.proc.wait(timeout=max(0.0, until - time.monotonic()))
        except subprocess.TimeoutExpired:
            return None

    def close(self):
        for pid, _, _ in session_procs(self.proc.pid):
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass
        self.proc.wait()
        os.close(self.master)
        os.close(self.slave)

    def nonblocking(self):
        """True when the terminal's open file says O_NONBLOCK."""
        return fcntl.fcntl(self.slave, fcntl.F_GETFL) & os.O_NONBLOCK != 0


def output_of(text):
    """The lines after the typed line's own, which the editor drew with
    cursor moves: the first line ends at the Enter."""
    at = text.find(b"\n")
    return lines_of(text[at + 1:] if at >= 0 else b"", None)


def printable(line):
    """@p line as the screen shows it: its last CR-separated redraw, control
    characters (backspace, bell, a stray ESC) dropped, blanks trimmed."""
    last = [x for x in line.split("\r") if x.strip()]
    return re.sub(r"[\x00-\x1f\x7f]", "", last[-1] if last else "").strip()


def gate(name):
    """A program line that ends once the file @p name exists in its cwd."""
    return f"sh -c 'while [ ! -e {name} ]; do sleep 0.05; done'"


def lines_of(text, typed):
    """@p text as the lines a line printed: CRLF as a terminal shows it made LF,
    every leading blank, ^C or echo of the line typed dropped (so an answer
    must not start with its own typed line)."""
    s = CSI.sub(b"", text).replace(b"\r\n", b"\n").decode("utf-8", "replace")
    out = s.split("\n")
    if typed is not None:
        # The echo is the leading lines that are blank, a ^C or the typed line
        # itself: a slow shell lets the terminal's own echo (cooked mode) and
        # the editor's redraw of it both arrive, after the interrupted line's
        # ^C, with backspaces and CR-separated copies in them.
        i = 0
        while i < len(out) and printable(out[i]) in ("", "^C",
                                                     printable(typed)):
            i += 1
        out = out[i:]
    # A blank's run at a line's end is no part of what a row checks: `wc`
    # pads its counts.
    out = [line.rstrip() for line in out]
    out = [line for line in out if line != "" and line != "^C"]
    return out


class Run:
    def __init__(self, session):
        self.s = session
        self.rows = 0
        self.failed = 0
        self.prefix = ""

    def verdict(self, label, why):
        label = self.prefix + label
        self.rows += 1
        if why is None:
            print(f"ok {label}", flush=True)
        else:
            self.failed += 1
            print(f"FAIL {label}: {why}", flush=True)

    def line(self, label, typed, want=None, has=None):
        """Types @p typed and its Enter; the lines before the next prompt must
        be @p want (a list), or one of them must contain @p has."""
        self.s.send(typed.encode() + b"\r")
        text = self.s.wait_prompt()
        if text is None:
            self.verdict(label, f"no prompt after {typed!r}; tail "
                         f"{self.s.out[self.s.mark:][-200:]!r}")
            return None
        got = lines_of(text, typed)
        if want is not None and got != want:
            self.verdict(label, f"wanted {want!r}, got {got!r}; raw "
                         f"{text[-160:]!r}")
        elif has is not None and not any(has in g for g in got):
            self.verdict(label, f"wanted a line with {has!r}, got {got!r}; "
                         f"raw {text[-160:]!r}")
        else:
            self.verdict(label, None)
        return got

    def waits(self, label, typed, reply, want):
        """Types @p typed, which must still be waiting a second later, then
        @p reply: the lines before the next prompt must be @p want."""
        self.s.send(typed.encode() + b"\r")
        self.s.pump(time.monotonic() + WAIT_S)
        early = self.s.out.find(PROMPT, self.s.mark) >= 0
        self.s.send(reply.encode() + b"\r")
        text = self.s.wait_prompt()
        if early:
            self.verdict(label, "the prompt came back before a line was typed")
        elif text is None:
            self.verdict(label, "no prompt after the typed line")
        else:
            got = lines_of(text, typed)
            self.verdict(label, None if got == want else
                         f"wanted {want!r}, got {got!r}")

    def keys(self, label, typed, want):
        """Sends @p typed, keys and all, its Enter included: the lines after
        the edited line's own before the next prompt must be @p want."""
        self.s.send(typed)
        text = self.s.wait_prompt()
        if text is None:
            self.verdict(label, f"no prompt after {typed!r}")
            return None
        got = output_of(text)
        self.verdict(label, None if got == want else
                     f"wanted {want!r}, got {got!r}")
        return text

    def status(self, label, want):
        self.line(label, "echo $?", want=[str(want)])


def session(cwd, velo):
    s = Session(cwd, velo)
    run = Run(s)
    try:
        banner = s.wait_prompt(ROW_S * 2)
        run.verdict("banner", None if banner is not None and
                    b"Velo interactive shell" in banner else
                    f"no banner and prompt: {s.out[-200:]!r}")
        if banner is None:
            return run
        run.line("assign and test", "x=1; [ $x -eq 1 ] && echo yes",
                 want=["yes"])
        run.line("variable", "echo $x", want=["1"])
        run.line("function", "f() { echo \"hi $1\"; }; f there",
                 want=["hi there"])
        run.line("case", "case abc in a*) echo match;; *) echo no;; esac",
                 want=["match"])
        run.line("printf", "printf '%s-%s\\n' a b", want=["a-b"])
        run.line("redirect", "echo hello > t.txt; cat t.txt", want=["hello"])
        run.line("append and stdin", "echo more >> t.txt; wc -l < t.txt",
                 want=["2"])
        run.line("device pipe", "head -c 16 /dev/urandom | wc -c",
                 want=["16"])
        run.line("program status", "sh -c 'exit 3'", want=[])
        run.status("program status $?", 3)
        run.line("missing command", "nosuchthing", has="nosuchthing")
        run.status("missing command $?", 127)
        run.line("program env", "X=hi sh -c 'echo $X'", want=["hi"])
        run.line("job and wait", "true & wait $!; echo $?", want=["0"])

        # #951.1: a foreground line reads the terminal, a module, sh's `read`
        # and a program alike, and the prompt waits for it.
        for label, typed, reply, want in (
                ("module reads the terminal", "head -n 1", "typed line",
                 ["typed line", "typed line"]),
                ("read reads the terminal", "read v; echo \"got $v\"",
                 "word", ["word", "got word"]),
                ("program reads the terminal",
                 "sh -c 'read l; echo \"p:$l\"'", "abc", ["abc", "p:abc"])):
            run.waits(label, typed, reply, want)
            run.status(f"{label} $?", 0)

        # #951.2: Ctrl-C at an idle prompt does nothing to the session but
        # drop what was typed and prompt again.
        s.send(b"half typed\x03")
        text = s.wait_prompt(5 * SCALE)
        run.verdict("Ctrl-C at the prompt",
                    "the shell ended, status "
                    f"{s.proc.poll()}" if s.eof else
                    "no new prompt" if text is None else None)
        s.mark = len(s.out)
        run.line("after Ctrl-C at the prompt, the half line is gone",
                 "echo alive", want=["alive"])

        for label, typed in (("Ctrl-C during sleep", "sleep 30"),
                             ("Ctrl-C during a terminal read", "head -n 1"),
                             ("Ctrl-C during cat /dev/zero",
                              "cat /dev/zero > /dev/null")):
            s.send(typed.encode() + b"\r")
            s.pump(time.monotonic() + WAIT_S)
            if s.out.find(PROMPT, s.mark) >= 0:
                run.verdict(label, "the line ended before the Ctrl-C")
                s.wait_prompt()
            else:
                s.send(b"\x03")
                text = s.wait_prompt(5 * SCALE)
                run.verdict(label, None if text is not None else
                            "no prompt within 5 s of the Ctrl-C")
            run.status(f"{label} $?", 130)

        # A line's read of the terminal leaves stdout blocking: a long output
        # the reader is slow to take still arrives whole.
        s.send(b"i=0; while [ $i -lt 20000 ]; do echo line$i; "
               b"i=$((i+1)); done; echo DONE\r")
        time.sleep(3)
        text = s.wait_prompt(60 * SCALE)
        got = lines_of(text, None) if text is not None else []
        run.verdict("a slow reader loses no output",
                    None if "line19999" in got and "DONE" in got else
                    f"the output stopped at {got[-1:]!r}" if got else
                    "no prompt after the output")
        run.verdict("the terminal stays blocking",
                    None if not s.nonblocking() else
                    "the terminal's open file is O_NONBLOCK")

        run.line("local refused", "local x=1", has="syntax error")
        run.line("[[ refused", "[[ 1 ]]", has="syntax error")
        run.line("session alive", "echo still", want=["still"])
        run.line("help", "help", has="exit")
        run.line("help to a file", "help > h.txt", want=[])
        try:
            with open(os.path.join(s.cwd, "h.txt"), "rb") as f:
                table = f.read()
        except OSError:
            table = b""
        run.verdict("help has no stray CR",
                    "the redirect wrote no table" if table.count(b"\n") < 4
                    else "a line of help ends in CR" if b"\r" in table
                    else None)

        # #337: the line editor, the history, the terminal a program gets.
        run.keys("Ctrl-A, Delete, Ctrl-E",
                 b"xx echo abc\x01\x1b[3~\x1b[3~\x1b[3~\x05d\r", ["abcd"])
        run.keys("Left arrow and insert", b"echo XYZ\x1b[D\x1b[DQ\r",
                 ["XQYZ"])
        run.keys("Ctrl-W", b"echo foo bar\x17baz\r", ["foo baz"])
        run.keys("Ctrl-U and Backspace", b"junk\x15echo abcc\x7f\r", ["abc"])
        run.keys("Ctrl-K, Home and End",
                 b"echo kept cut\x1b[D\x1b[D\x1b[D\x0b\x1b[H\x1b[F!\r",
                 ["kept !"])
        run.keys("a long line wraps and edits", b"echo " + b"w" * 150 +
                 b"\x01\x1b[C\x1b[C\x1b[C\x1b[C\x1b[CZ\r", ["Z" + "w" * 150])
        run.line("a line to recall", "echo hist1", want=["hist1"])
        run.keys("Up recalls it", b"\x1b[A\r", ["hist1"])
        run.keys("Ctrl-R finds it", b"\x12ist1\r", ["hist1"])
        run.line("a line starting with a blank", " echo secret",
                 want=["secret"])
        run.keys("Up skips the blank-led line", b"\x1b[A\r", ["hist1"])
        s.send(b"stty -a\r")
        text = s.wait_prompt()
        words = set(" ".join(lines_of(text or b"", "stty -a")).replace(
            ";", " ").split())
        run.verdict("a program gets the cooked terminal",
                    "no prompt after stty" if text is None else
                    None if "icanon" in words and "echo" in words and
                    "isig" in words else
                    f"stty saw a raw terminal: {sorted(w for w in words if w.lstrip('-') in ('icanon', 'echo', 'isig'))}")
        at = s.out.find(PROMPT)
        run.verdict("the prompt is coloured",
                    None if s.out[:at].endswith(b"\x1b[0;1;32m") else
                    f"no colour before the first prompt: {s.out[max(0, at - 20):at]!r}")
        run.verdict("an error line is coloured",
                    None if b"\x1b[0;1;31mvelo: " in s.out or
                    b"\x1b[0;1;31m" in s.out else
                    "no red error line in the session")
        # #337: job control. Ctrl-Z stops a line's program; the line is a
        # job until `fg` takes it back or `bg` lets it go on. A key is sent
        # once the line's program runs (the shell stops a line only while a
        # program runs). A stopped program waits for a file the row makes:
        # a sleep's deadline runs on while it is stopped, and on macOS a
        # program stopped in a terminal read keeps the typed input from the
        # prompt.
        line = gate("fg.go") + "; echo woke"
        s.send(line.encode() + b"\r")
        s.wait_until(lambda: s.running("sh"))
        s.send(b"\x1a")
        text = s.wait_prompt(5 * SCALE)
        got = lines_of(text or b"", None)
        run.verdict("Ctrl-Z stops the line",
                    "no prompt after Ctrl-Z" if text is None else
                    None if any("Stopped" in g and "fg.go" in g for g in got)
                    else f"no Stopped line: {got!r}")
        run.verdict("Ctrl-Z stops the program",
                    None if s.wait_until(lambda: s.stopped("sh")) else
                    "no stopped sh in the session")
        run.line("jobs lists it", "jobs", has="Stopped")
        run.line("a line above it", "echo above", want=["above"])
        s.send(b"fg\r")
        resumed = s.wait_until(lambda: s.running("sh"))
        run.verdict("fg brings it back", None if resumed else
                    "the stopped sh did not go on with the terminal")
        # The prompt comes only once the program has its file and the
        # line's last command has run.
        s.touch("fg.go")
        text = s.wait_prompt()
        got = lines_of(text or b"", "fg")
        run.verdict("fg waited for the rest of the line",
                    "no prompt after fg" if text is None else
                    None if got == [line, "woke"] else
                    f"wanted {[line, 'woke']!r}, got {got!r}")
        run.status("fg's line $?", 0)
        line = gate("bg.go") + "; echo bgdone"
        s.send(line.encode() + b"\r")
        s.wait_until(lambda: s.running("sh"))
        s.send(b"\x1a")
        run.verdict("Ctrl-Z again", None if s.wait_prompt(5 * SCALE)
                    is not None else "no prompt after Ctrl-Z")
        run.line("bg lets it go on", "bg", has=line + " &")
        s.touch("bg.go")
        # The job is told ended at the first prompt after it ends, which
        # may be a line or two after its last output.
        told = False
        until = time.monotonic() + ROW_S
        while not told and time.monotonic() < until:
            s.send(b"true\r")
            text = s.wait_prompt()
            if text is None:
                break
            if any("Done" in g for g in lines_of(text, "true")):
                told = True
        run.verdict("its end is told at a prompt", None if told
                    else "no Done line at a prompt after the job ended")
        run.line("a job shows in jobs", "sleep 1 & jobs", has="Running")
        # Its end, and the Done told for it, come before the next row's.
        s.send(b"wait\r")
        s.wait_prompt()
        # A job's program has a process group of its own: the terminal's
        # Ctrl-C for the foreground line does not reach it.
        s.send((gate("int.go") + " & " + gate("never.go") + "\r").encode())
        s.wait_until(lambda: s.running("sh", 2))
        s.send(b"\x03")
        s.wait_prompt(5 * SCALE)
        s.touch("int.go")
        run.line("a job's program misses the terminal's Ctrl-C",
                 "wait $!; echo $?", want=["0"])
        # At a terminal a job takes SIGINT as a program does, unlike a script's.
        run.line("a job dies on INT at a terminal",
                 "sleep 30 & kill -s INT $!; wait $!; echo $?", want=["130"])
        # Stopped again after fg: the same job, not a second one.
        s.send(b"sleep 30\r")
        s.wait_until(lambda: s.running("sleep"))
        s.send(b"\x1a")
        s.wait_prompt(5 * SCALE)
        s.send(b"fg\r")
        s.wait_until(lambda: s.running("sleep"))
        s.send(b"\x1a")
        s.wait_prompt(5 * SCALE)
        got = run.line("stopped twice, one job", "jobs", want=None) or []
        run.verdict("stopped twice is one job",
                    None if len([g for g in got if "sleep 30" in g]) == 1
                    else f"jobs shows {got!r}")
        run.line("wait does not wait for a stopped line", "wait %%; echo $?",
                 want=["148"])
        run.line("kill a stopped line", "kill %%", want=[])
        run.status("kill a stopped line $?", 143)
        # An open quote takes the next line at the `> ` prompt, through the
        # editor too; a Ctrl-C there drops the open lines.
        s.send(b"echo 'a\r")
        more = s.wait_for(b"\r\n> ", ROW_S)
        s.mark = len(s.out)
        run.line("a quote spans lines at > ", "b'", want=["a", "b"])
        run.verdict("the > prompt came", None if more else "no > prompt")
        s.send(b"echo 'dropped\r")
        s.wait_for(b"\r\n> ", ROW_S)
        s.pump(time.monotonic() + 0.3)
        s.send(b"more\x03")
        text = s.wait_prompt(5 * SCALE)
        run.verdict("Ctrl-C at > gives the prompt back",
                    None if text is not None else "no prompt after Ctrl-C")
        run.line("Ctrl-C at > dropped the open lines", "echo fresh",
                 want=["fresh"])
        # #225: `top` at a terminal: the alternate screen, frames until a
        # key, the screen and modes back, the prompt after.
        s.send(b"top -d 0.05\r")
        entered = s.wait_for(b"\x1b[?1049h", ROW_S)
        s.pump(time.monotonic() + 0.5)
        s.send(b"q")
        text = s.wait_prompt()
        run.verdict("top runs full screen until a key",
                    "no alternate screen" if not entered else
                    "no prompt after the key" if text is None else
                    None if b"\x1b[?1049l" in text and b"top: up" in text
                    else f"no frame or no way back: {text[-120:]!r}")
        run.line("the editor after top", "echo after-top",
                 want=["after-top"])
        edit_rows(run, s)
        run.line("the line before exit", "echo last-of-one",
                 want=["last-of-one"])

        s.send(b"exit 4\r")
        s.pump(time.monotonic() + ROW_S)
        code = s.wait_exit(ROW_S)
        run.verdict("exit 4", None if code == 4 else
                    f"process status {code}, wanted 4")
        run.verdict("the terminal is blocking after the shell",
                    None if not s.nonblocking() else
                    "the shell left the terminal O_NONBLOCK")
    finally:
        s.close()
    history(run, cwd, velo)
    prompt_wait_overrun(run, cwd, velo)
    edit_on_vm(run, cwd, velo)
    nested_exit(run, cwd, velo)
    no_color(run, cwd, velo)
    return run


UP, DOWN, RIGHT, LEFT = b"\x1b[A", b"\x1b[B", b"\x1b[C", b"\x1b[D"
HOME, END, PGDN, DEL = b"\x1b[H", b"\x1b[F", b"\x1b[6~", b"\x1b[3~"
ALT_ON, ALT_OFF = b"\x1b[?1049h", b"\x1b[?1049l"
CTRL_O, CTRL_X, ENTER, BKSP = b"\x0f", b"\x18", b"\r", b"\x7f"


def edit_one(run, s, label, line, steps, path, want, status=0):
    """`edit` (gitea #997) at the terminal: types @p line, then each of
    @p steps, a (keys, screen text to wait for) pair; the screen must have
    been left, and the file @p path must hold @p want (None: not exist)."""
    s.send(line.encode() + b"\r")
    if not s.wait_for(ALT_ON, ROW_S):
        run.verdict(label, f"no alternate screen: {s.out[s.mark:][-120:]!r}")
        s.send(CTRL_X)
        s.wait_prompt()
        return
    for keys, sees in steps:
        s.send(keys)
        if sees is not None and not s.wait_for(sees, ROW_S):
            run.verdict(label, f"never saw {sees!r}: "
                        f"{s.out[s.mark:][-160:]!r}")
            s.send(CTRL_X + b"n")
            s.wait_prompt()
            return
    text = s.wait_prompt()
    if text is None:
        run.verdict(label, "no prompt after the editor: "
                    f"{s.out[s.mark:][-160:]!r}")
        return
    try:
        with open(os.path.join(s.cwd, path), "rb") as f:
            got = f.read()
    except OSError:
        got = None
    if ALT_OFF not in text:
        run.verdict(label, "the screen was not left")
    elif got != want:
        run.verdict(label, f"the file holds {got!r}, wanted {want!r}")
    else:
        run.verdict(label, None)
    s.send(b"echo $?\r")
    st = s.wait_prompt()
    got_st = lines_of(st or b"", "echo $?")
    if got_st != [str(status)]:
        run.verdict(label + " status", f"{got_st!r}, wanted {status}")


def edit_rows(run, s):
    """The editor: a new file, an existing one edited every way, the prompt
    on a modified buffer, a name asked for, a file that cannot be edited."""
    edit_one(run, s, "edit: a new file typed and written", "edit e1.txt",
             [(b"hello" + ENTER + b"world", None),
              (CTRL_O, b"Wrote 2 lines"), (CTRL_X, None)],
             "e1.txt", b"hello\nworld\n")
    with open(os.path.join(s.cwd, "e2.txt"), "wb") as f:
        f.write(b"one\ntwo\nthree\n")
    # Down, End, !: two! ; Up, Home, Delete: ne ; Right, Enter: n|e ;
    # Down Down: three, End; Backspace twice: thr; Left, Enter, Home, Bksp.
    edit_one(run, s, "edit: an existing file moved, split, joined",
             "edit e2.txt",
             [(DOWN + END + b"!" + UP + HOME + DEL + RIGHT + ENTER, None),
              (DOWN + DOWN + DOWN + END + BKSP + BKSP, None),
              (LEFT + ENTER + HOME + BKSP, None),
              (DEL + CTRL_O, b"Wrote 4 lines"), (CTRL_X, None)],
             "e2.txt", b"n\ne\ntwo!\nth\n")
    # ^X on a modified buffer asks; Esc keeps editing; n leaves unwritten.
    edit_one(run, s, "edit: ^X on a modified buffer asks; n discards",
             "edit e2.txt",
             [(b"Z", None), (CTRL_X, b"modified buffer"),
              (b"\x1b", b"ncelled"), (CTRL_X, b"modified buffer"),
              (b"n", None)],
             "e2.txt", b"n\ne\ntwo!\nth\n")
    edit_one(run, s, "edit: ^X on a modified buffer asks; y writes",
             "edit e2.txt",
             [(b"Z", None), (CTRL_X, b"modified buffer"), (b"y", None)],
             "e2.txt", b"Zn\ne\ntwo!\nth\n")
    edit_one(run, s, "edit: a clean buffer leaves at once", "edit e2.txt",
             [(CTRL_X, None)], "e2.txt", b"Zn\ne\ntwo!\nth\n")
    # A name is asked for when the buffer has none.
    edit_one(run, s, "edit: no name asks for one", "edit",
             [(b"nameless", None), (CTRL_O, b"File name to write"),
              (b"e3.txt" + ENTER, b"Wrote 1 lines"), (CTRL_X, None)],
             "e3.txt", b"nameless\n")
    edit_one(run, s, "edit: a missing file is a new buffer, written on ^O",
             "edit e4.txt",
             [(b"", b"New file"), (b"x", None), (CTRL_O, b"Wrote"),
              (CTRL_X, None)], "e4.txt", b"x\n")
    # An empty file stays empty when nothing is typed.
    with open(os.path.join(s.cwd, "e5.txt"), "wb"):
        pass
    edit_one(run, s, "edit: an empty file written back is still empty",
             "edit e5.txt", [(CTRL_O, b"Wrote"), (CTRL_X, None)],
             "e5.txt", b"")
    # Everything deleted: a buffer of one blank line writes no bytes.
    edit_one(run, s, "edit: a file emptied writes no bytes", "edit e3.txt",
             [(END + BKSP * 8, None), (CTRL_O, b"Wrote"), (CTRL_X, None)],
             "e3.txt", b"")
    # `--` ends the options: a file named -x opens (and is made).
    edit_one(run, s, "edit: -- opens a file named -x", "edit -- -x",
             [(b"dash", None), (CTRL_O, b"Wrote 1 lines"), (CTRL_X, None)],
             "-x", b"dash\n")
    run.line("edit of a bare -x", "edit -x", has="usage")
    run.status("edit of a bare -x $?", 2)
    run.line("edit -- with two files", "edit -- a b", has="usage")
    run.status("edit -- with two files $?", 2)
    # A line of many tabs edits and is written back with its tabs kept.
    with open(os.path.join(s.cwd, "e6.txt"), "wb") as f:
        f.write(b"\t" * 2000 + b"end\nnext\n")
    edit_one(run, s, "edit: a line of 2000 tabs edits and writes back",
             "edit e6.txt",
             [(END + b"Z", None), (CTRL_O, b"Wrote 2 lines"), (CTRL_X, None)],
             "e6.txt", b"\t" * 2000 + b"endZ\nnext\n")
    edit_unwritable(run, s)
    edit_colors(run, s)
    run.line("edit of a device", "edit /dev/zero", has="not a regular file")
    run.status("edit of a device $?", 1)
    run.line("edit of a directory", "edit .", has="is a directory")
    run.status("edit of a directory $?", 1)
    run.line("edit with two files", "edit a b", has="usage")
    run.status("edit with two files $?", 2)
    run.line("edit in a pipe", "echo x | edit", has="needs a terminal")


# A velo file for the colouring rows: a docstring closed on its second line.
VELO_DOC = b'task f() -> int:\n    """Doc\n    more"""\n    return 1\n'
KEYWORD, STRING = b"\x1b[0;1;95m", b"\x1b[0;93m"


def edit_colors(run, s):
    """A velo file in colour by the compiler's tokens (gitea #1100): a
    keyword; then one quote of the docstring's close deleted, and the line
    below it redrawn as the string it now is."""
    with open(os.path.join(s.cwd, "c1.velo"), "wb") as f:
        f.write(VELO_DOC)
    edit_one(run, s, "edit: a velo file in colour, a docstring edited",
             "edit c1.velo",
             [(b"", KEYWORD + b"return"),
              (DOWN + DOWN + END + BKSP, STRING + b"    return 1"),
              (CTRL_X, b"modified buffer"), (b"n", None)],
             "c1.velo", VELO_DOC)


def edit_unwritable(run, s):
    """A file that cannot be opened for writing keeps the buffer modified,
    says so, and ^X then y does not leave: the text would be lost. (A write
    that fails once the file is open is a runtime fault, not pinned here.)
    A needle waited for after a redraw must avoid the cells the previous
    frame shares, as `ro/` does."""
    if os.geteuid() == 0:
        run.verdict("edit: an unwritable file (skipped: root)", None)
        return
    box = os.path.join(s.cwd, "ro")
    os.makedirs(box, exist_ok=True)
    os.chmod(box, 0o555)
    label = "edit: a failed write keeps the editor and the buffer"
    try:
        s.send(b"edit ro/f.txt\r")
        if not s.wait_for(ALT_ON, ROW_S):
            run.verdict(label, "no alternate screen")
            s.send(CTRL_X)
            s.wait_prompt()
            return
        s.send(b"x" + CTRL_O)
        ok = s.wait_for(b"nnot write", ROW_S)
        s.send(CTRL_X)
        s.pump(time.monotonic() + 0.5)
        s.mark = len(s.out)
        s.send(b"y")
        again = s.wait_for(b"ro/", ROW_S)
        s.pump(time.monotonic() + 0.5)
        left = ALT_OFF in s.out[s.mark:]
        run.verdict(label, "no message on the failed write" if not ok else
                    "no message after Y" if not again else
                    "the editor left on a failed write" if left else None)
        run.verdict(label + ": no file", None if not os.path.exists(
            os.path.join(box, "f.txt")) else "a file appeared")
        if not left:
            s.send(CTRL_X + b"n")
        if s.wait_prompt() is None:
            run.verdict(label + ": discard", "no prompt after N")
    finally:
        os.chmod(box, 0o755)


OVERRAN = re.compile(rb"overran slice: (\d+) ms")


def thread_delays(sid):
    """{(pid, tid): ms} the kernel's run_delay (time runnable but off a CPU,
    a total since the thread began) of every thread of session @p sid; empty
    where /proc has none."""
    out = {}
    for pid, _, _ in session_procs(sid):
        try:
            tids = os.listdir(f"/proc/{pid}/task")
        except OSError:
            continue
        for tid in tids:
            try:
                with open(f"/proc/{pid}/task/{tid}/schedstat") as f:
                    out[(pid, tid)] = int(f.read().split()[1]) // 1000000
            except (OSError, ValueError, IndexError):
                continue
    return out


def worst_delay(before, after):
    """The largest run-delay growth of any one thread from @p before to
    @p after; None when there is nothing to read."""
    if not after:
        return None
    return max(ms - before.get(t, 0) for t, ms in after.items())


def unexplained_overruns(out, cut, start, window):
    """The watchdog's overrun lines in @p out that load does not explain. The
    slice clock is wall time, so a thread kept off its CPU for N ms shows as
    an N ms overrun; a wait (asleep) or a busy loop in the slice adds more
    than the delay. A line before byte @p cut (the startup) may be excused by
    up to @p start ms, one after it by up to @p window ms (the most any
    thread's run delay grew meanwhile); None excuses nothing."""
    late = []
    for m in OVERRAN.finditer(out):
        limit = start if m.start() < cut else window
        if limit is None or int(m.group(1)) > limit:
            late.append(int(m.group(1)))
    return late


def prompt_wait_overrun(run, cwd, velo):
    """#950: a wait at the prompt is not a slice overrun. The one session that
    keeps the watchdog's WARN on the terminal, because the line is its subject."""
    box = os.path.join(cwd, "overrun")
    os.mkdir(box)
    s = Session(box, velo, log="warning")
    run.s = s
    try:
        if s.wait_prompt(ROW_S * 2) is None:
            run.verdict("no overran slice", "no prompt")
            return
        cut = len(s.out)
        sid = s.proc.pid
        before = thread_delays(sid)
        s.pump(time.monotonic() + 1.5)
        s.send(b"true\r")
        text = s.wait_prompt()
        after = thread_delays(sid)
        # A WARN under load is judged below, never read as the line's answer.
        got = None if text is None else [
            g for g in lines_of(text, "true") if "watchdog:" not in g]
        late = unexplained_overruns(
            s.out, cut, worst_delay({}, before), worst_delay(before, after))
        run.verdict("no slice overrun",
                    "no prompt after the line" if got is None else
                    f"the line printed {got!r}" if got else None)
        run.verdict("no overran slice at a waiting prompt",
                    None if not late else
                    f"the session printed 'overran slice' ({late} ms)")
        echoed = (b"echo $?\r\necho $?\r\r\n130\r\n",
                  b"\r\n^C\r\n\x08echo $?\r\n130\r\n",
                  b"echo $?\recho $?\r\n130\r\n", b"echo $?\r\n130\r\n")
        run.verdict("the typed echo is never part of a line's answer",
                    None if all(lines_of(t, "echo $?") == ["130"]
                                for t in echoed) else
                    "an echo variant was read as output")
        sample = b"x overran slice: 57 ms > 50 ms budget"
        run.verdict("the overrun check excuses only what load explains",
                    None if unexplained_overruns(sample, 0, 0, 60) == [] and
                    unexplained_overruns(sample, 0, 0, 10) == [57] and
                    unexplained_overruns(sample, 99, 60, 0) == [] and
                    unexplained_overruns(sample, 0, 99, None) == [57] and
                    worst_delay({(1, "2"): 2000}, {(1, "2"): 2010}) == 10 and
                    worst_delay({}, {}) is None else
                    "the classifier misjudged a sample")
    finally:
        s.close()


def edit_on_vm(run, cwd, velo):
    """The editor rows again with the shell on the VM (`velo vsh.velo`), in a
    directory of its own: the same files, byte for byte."""
    box = os.path.join(cwd, "vm")
    os.mkdir(box)
    vsh = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                       "modules", "shell", "vsh.velo")
    s = Session(box, velo, shell=("--log-level", "error", vsh))
    run.s = s
    run.prefix = "vm: "
    try:
        if s.wait_prompt(ROW_S * 4) is None:
            run.verdict("shell on the VM", "no prompt")
            return
        edit_rows(run, s)
    finally:
        run.prefix = ""
        s.close()


def history(run, cwd, velo):
    """The first session's lines, in the history file and back at the
    next session's Up."""
    path = os.path.join(os.path.dirname(cwd), "state", "velo",
                        "shell_history")
    try:
        with open(path, "rb") as f:
            kept = f.read().decode("utf-8", "replace").split("\n")
    except OSError:
        kept = []
    run.verdict("the history file holds the lines",
                None if "echo hist1" in kept and "echo last-of-one" in kept
                else f"{path} holds {kept[-6:]!r}")
    run.verdict("the history file skips the blank-led line",
                None if kept and not any("secret" in k for k in kept) else
                "' echo secret' was kept")
    run.verdict("the history file has no repeat in a row",
                None if all(kept[i] != kept[i + 1] for i in
                            range(len(kept) - 1) if kept[i]) else
                "two equal lines in a row")
    s = Session(cwd, velo)
    run.s = s
    try:
        banner = s.wait_prompt(ROW_S * 2)
        if banner is None:
            run.verdict("a second session reads the history", "no prompt")
            return
        # The last line was `exit 4`; the one before it is recalled.
        run.keys("a second session reads the history", b"\x1b[A\x1b[A\r",
                 ["last-of-one"])
        s.send(b"\x04")
        ended = s.wait_exit(ROW_S) is not None
        run.verdict("Ctrl-D on an empty line ends the session",
                    None if ended else "the shell is still running")
    finally:
        s.close()


def nested_exit(run, cwd, velo):
    """`exit 6` at the prompt above a stopped line: the session ends with 6
    and the stopped program goes with it."""
    s = Session(cwd, velo)
    run.s = s
    try:
        if s.wait_prompt(ROW_S * 2) is None:
            run.verdict("exit above a stopped line", "no prompt")
            return
        s.send(b"sleep 30\r")
        s.pump(time.monotonic() + WAIT_S)
        s.send(b"\x1a")
        s.wait_prompt(5 * SCALE)
        s.send(b"exit 6\r")
        code = s.wait_exit(ROW_S)
        run.verdict("exit above a stopped line ends the session with its "
                    "status", None if code == 6 else
                    f"process status {code}, wanted 6")
        # The program is signalled as the shell leaves and dies a moment
        # later (a loaded box: much later): wait for it, never sample once.
        until = time.monotonic() + ROW_S
        while True:
            left = [c for _, c, st in session_procs(s.proc.pid)
                    if c == "sleep" and st != "Z"]
            if not left or time.monotonic() >= until:
                break
            time.sleep(0.05)
        run.verdict("the stopped program goes with the session",
                    None if not left else "a sleep outlived the shell")
    finally:
        s.close()


def no_color(run, cwd, velo):
    """NO_COLOR: no colour in the prompt or an error line."""
    s = Session(cwd, velo, {"NO_COLOR": "1"})
    run.s = s
    try:
        banner = s.wait_prompt(ROW_S * 2)
        run.verdict("NO_COLOR: a plain prompt",
                    "no prompt" if banner is None else
                    None if b"\x1b[" not in banner else
                    f"an escape before the prompt: {banner[-20:]!r}")
        if banner is None:
            return
        s.send(b"nosuchthing\r")
        text = s.wait_prompt()
        run.verdict("NO_COLOR: a plain error line",
                    "no prompt" if text is None else
                    None if b"\x1b[0;" not in text else
                    f"an SGR in {text!r}")
        with open(os.path.join(cwd, "nc.velo"), "wb") as f:
            f.write(VELO_DOC)
        s.send(b"edit nc.velo\r")
        drawn = s.wait_for(b"return", ROW_S)
        s.send(CTRL_X)
        text = s.wait_prompt()
        run.verdict("NO_COLOR: edit draws a velo file plain",
                    "no frame" if not drawn else
                    "no prompt after the editor" if text is None else
                    None if b"\x1b[0;3" not in text and
                    b"\x1b[0;9" not in text else
                    f"a colour SGR in {text[-160:]!r}")
        s.send(b"exit 0\r")
        s.wait_exit(ROW_S)
    finally:
        s.close()


def main():
    if len(sys.argv) != 3:
        print("usage: shell_session.py <dir> <velo>", file=sys.stderr)
        return 2
    run = session(sys.argv[1], sys.argv[2])
    print(f"rows={run.rows} failed={run.failed}", flush=True)
    return 1 if run.failed else 0


if __name__ == "__main__":
    sys.exit(main())
