# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""System-test groups for the debugger: debug_repl, debug_shell, dap,
dap_exec and dap_inspect.

The `--debug` REPL fixtures and rows, the debug shell, and the DAP
(`--dap`) framing helper (DAPFramed) with its protocol, execution-control and
inspection rows. Moved verbatim out of tests/system/run_tests.py.
"""

import os
import difflib
import json
import subprocess
import re
import select
import shutil
import signal
import tempfile
import time
from pathlib import Path

from . import common
from .common import (TEXT_UTF8, run_capped, t, timeout_note)


# The debuggee every --debug row below is scripted against. INLINE, beside the
# transcripts it produces, for the reason tests/lang_cases/debug.velo states
# about its own fixtures: a debugger's output NAMES A LINE, so the program and
# the expectation have to move together. The line itself is still never
# hardcoded — the marker below is searched for, and the COLUMN is derived from
# the same line's indentation, so re-indenting the body moves both.
DEBUG_REPL_FIXTURE = (
    '"""A debuggee with two locals and one printed line.\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task main() -> int:\n"
    '    """Count, then report."""\n'
    "    n: int = 0\n"
    '    label: str = "count"\n'
    "    n = n + 41\n"
    '    print(label + "=" + str(n))  # @break-here\n'
    "    return n\n"
)

# A debuggee with a COMPREHENSION (gitea #640): the parser renames its binder
# to `k___C___<n>`, and the locals list must show the name the programmer wrote.
DEBUG_REPL_COMP = (
    '"""A debuggee with a comprehension.\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task main() -> int:\n"
    '    """Build squares, then report."""\n'
    "    squares = [k * k for k in range(4)]\n"
    "    total: int = squares[3]\n"
    "    print(total)  # @break-here\n"
    "    return total\n"
)

# A SECOND debuggee, carrying one local of EVERY shape the REPL renders. It
# exists because the first fixture yields two int/str locals, so every other
# branch of `modules/dbg/dbg.velo` — the float, bool, None and compound arms,
# `<unset>`, `<slot N>`, the escape table, the hex digits, the truncation
# suffix, `locals <frame>` and its reject path — shipped unexecuted (review).
# One transcript covers the lot.
DEBUG_REPL_SHAPES = (
    '"""A debuggee carrying one local of every shape the REPL renders.\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "struct Node:\n"
    "    v: int\n"
    "\n"
    "task show(n: int) -> int:\n"
    '    """A frame with a local of each renderable kind."""\n'
    "    f: float = 0.5\n"
    "    flag: bool = True\n"
    '    text: str = "a\\"b\\\\c\\nd\\teä"\n'
    "    xs: List[int] = [1, 2]\n"
    "    node: Node = None\n"
    "    ranged: bool = 0 < n + 0 < 100\n"
    '    mut big: str = ""\n'
    "    mut i: int = 0\n"
    "    while i < 60:\n"
    '        big = big + "0123456789"\n'
    "        i = i + 1\n"
    "    print(n)  # @break-here\n"
    "    later: int = 9\n"
    "    return later\n"
    "\n"
    "task main() -> int:\n"
    '    """Two frames, so `locals 0` and the innermost frame differ."""\n'
    "    return show(7)\n"
)

# A THIRD debuggee, for the step verbs (D2 slice 2). A HELPER CALLED TWICE is
# the smallest program in which the three kinds differ observably: `step` enters
# `add`, `next` runs a statement inside it without entering anything, and
# `finish` returns to the SECOND call rather than to the first — and a `finish`
# issued at the entry depth then has nowhere shallower to land, which is the
# edge that ends the program instead of stopping it.
DEBUG_REPL_STEPS = (
    '"""A debuggee with a helper, for stepping.\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task add(a: int, b: int) -> int:\n"
    '    """Two statements, so a step lands inside and a finish returns."""\n'
    "    s: int = a + b\n"
    "    return s\n"
    "\n"
    "task main() -> int:\n"
    '    """Two calls, so a finish from the callee lands on the second."""\n'
    "    x: int = add(1, 2)\n"
    "    y: int = add(x, 3)\n"
    "    print(y)\n"
    "    return y\n"
)

# A FOURTH debuggee, for the frame verbs (D2 slice 3). Three frames whose names
# AND lines all differ, which is what makes `bt` assertable: a backtrace over
# frames that share either would pass with the name and position accessors
# crossed, or with every row reading the innermost frame. Each caller's call is
# followed by ANOTHER statement so that "at its call" and "one statement on" are
# different lines here — which is what makes an outer frame's position readable
# at all. (It does NOT discriminate the accessor's `pc - 1` step-back; that is
# inert over today's emitter, measured — see `velo/lang/vmdebug.h`.)
DEBUG_REPL_FRAMES = (
    '"""A debuggee three frames deep: three names, three lines.\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task inner(k: int) -> int:\n"
    '    """The frame the program stops in."""\n'
    "    z: int = k * 2\n"
    "    return z  # @break-here\n"
    "\n"
    "task middle(j: int) -> int:\n"
    '    """A frame between the entry body and `inner`, whose call is followed\n'
    '    by another statement — which is what makes its position observable."""\n'
    "    y: int = inner(j + 1)  # @call-inner\n"
    "    return y + 1  # @after-inner\n"
    "\n"
    "task main() -> int:\n"
    '    """The entry body, which likewise calls and then does something."""\n'
    "    x: int = middle(3)  # @call-middle\n"
    "    return x + 1  # @after-middle\n"
)

# A tail loop's str parameter (gitea #1211): the loop keeps it in a local, which
# the debugger must show under the parameter's own name, holding the value of
# the current round, never the stale first-round parameter row.
DEBUG_REPL_TAIL = (
    '"""A self tail call appending to a str parameter."""\n'
    "\n"
    "task stars(n: int, acc: str) -> str:\n"
    '    """Three rounds of one loop."""\n'
    "    if n == 0:\n"
    "        return acc  # @break-here\n"
    '    return stars(n - 1, acc + "*")\n'
    "\n"
    "task main():\n"
    '    """Calls it."""\n'
    '    print(stars(3, ""))\n'
)

# A static method (gitea #1439) runs as a task with a minted name; its frame
# shows the name the source writes, `P.make`.
DEBUG_REPL_STATIC = (
    '"""A frame in a static method."""\n'
    "\n"
    "struct P:\n"
    '    """A point."""\n'
    "    x: int\n"
    "\n"
    "    @staticmethod\n"
    "    def make(n: int) -> P:\n"
    '        """The frame the program stops in."""\n'
    "        return P(n)  # @break-here\n"
    "\n"
    "task main() -> int:\n"
    '    """Calls it on the type."""\n'
    "    p: P = P.make(4)  # @call-make\n"
    "    return p.x\n"
)

# A static method the accumulator rewrite moves into a worker (gitea #1445):
# the worker's frame is named `Mark.marks`, never the minted name.
DEBUG_REPL_STATIC_ACC = (
    '"""A static method with a carried prefix."""\n'
    "\n"
    "struct Mark:\n"
    '    """A namespace."""\n'
    "    n: int\n"
    "\n"
    "    @staticmethod\n"
    "    def marks(n: int) -> str:\n"
    '        """Three rounds of one loop."""\n'
    "        if n == 0:\n"
    '            return "."  # @break-here\n'
    '        return "x" + Mark.marks(n - 1)\n'
    "\n"
    "task main():\n"
    '    """Calls it on the type."""\n'
    "    print(Mark.marks(2))\n"
)

# The accumulator rewrite's worker (gitea #1211): its minted prefix parameter,
# and the tail loop's copy of it, are compiler names no source spells, so no
# row answers to them.
DEBUG_REPL_TAIL_ACC = (
    '"""A prefix carried by the accumulator rewrite."""\n'
    "\n"
    "task build(n: int) -> str:\n"
    '    """Three rounds of one loop."""\n'
    "    if n == 0:\n"
    '        return "."  # @break-here\n'
    '    return "x" + build(n - 1)\n'
    "\n"
    "task main():\n"
    '    """Calls it."""\n'
    "    print(build(2))\n"
)

# A self tail call carrying a `str` parameter (gitea #1235): the loop keeps the
# parameter in a compiler copy, and the source name must read that copy's live
# value, not the stale argument row.
DEBUG_REPL_TAIL_STR = (
    '"""A string trimmed one character per round."""\n'
    "\n"
    "task skip(s: str, n: int) -> str:\n"
    '    """Drops a character per call."""\n'
    "    if n == 0:\n"
    '        return s  # @break-here\n'
    "    return skip(s[1:], n - 1)\n"
    "\n"
    "task main():\n"
    '    """Calls it."""\n'
    '    print(skip("abcdef", 3))\n'
)

# A FIFTH debuggee, for `inspect` (D2 slice 4). Its point is the pair of VIEWS,
# and which pair is a MEASURED choice rather than the obvious one: a plain
# TRANSPOSE visits exactly the same element SET as its base, only in another
# order, so `count`/`min`/`max`/`nan_count` are permutation-invariant and a
# transposed view CANNOT discriminate a flat scan from the strided odometer —
# the pin `docs/debugger-repl.md` §7 S4 originally named has no teeth on its
# own. `col` is what does: a slice of the TRANSPOSE is a COLUMN, so its
# elements are a stride apart and are neither the base's first three nor a run
# starting at its own offset. It is kept beside `flipped` rather than instead
# of it, because "a view and its base agree" is worth pinning too.
#
# `t` is 1..9 row-major, so `col` is `{3, 6, 9}` — the elements a flat `off + k`
# read would report as `{3, 4, 5}` and a flat `k` read as `{1, 2, 3}`. Every
# expectation below is EXACT in binary64: a mean that only agreed to six
# printed digits would pass with the accumulation subtly wrong.
DEBUG_REPL_TENSOR = (
    '"""A debuggee holding an Array of every shape `inspect` reports on."""\n'
    "\n"
    "task main() -> int:\n"
    '    """A base tensor, two views of it, a NaN-carrying F32, two narrow\n'
    '    float formats, a non-Array local, and one bound BELOW the stop."""\n'
    "    mut t = Tensor[I32, [3, 3]]()\n"
    "    mut k: int = 0\n"
    "    mut i: int = 0\n"
    "    while i < 3:\n"
    "        mut j: int = 0\n"
    "        while j < 3:\n"
    "            t[i, j] = k + 1\n"
    "            k = k + 1\n"
    "            j = j + 1\n"
    "        i = i + 1\n"
    "    flipped = t.transpose()\n"
    "    col = flipped.slice[2, 3]()\n"
    "    mut f = Array[F32, 4]()\n"
    "    f[0] = 1.5\n"
    "    f[1] = -2.5\n"
    '    f[2] = float("nan")\n'
    "    f[3] = 4.0\n"
    "    mut half = Array[F16, 2]()\n"
    "    half[0] = 0.5\n"
    "    half[1] = 2.5\n"
    "    mut brain = Array[BF16, 2]()\n"
    "    brain[0] = 0.5\n"
    "    brain[1] = 2.5\n"
    "    mut wide = Array[F32, 3]()\n"
    "    wide[0] = 1.0\n"
    "    wide[1] = 1e40\n"
    "    wide[2] = -2.0\n"
    "    mut void = Array[F32, 2]()\n"
    '    void[0] = float("nan")\n'
    '    void[1] = float("nan")\n'
    "    n: int = 7\n"
    "    print(n)  # @break-here\n"
    "    mut later = Array[F32, 2]()\n"
    "    return n\n"
)

# A SIXTH debuggee, for the debuggee picker (D2 slice 5). Its point is that at
# `@stop-one` there are THREE live tasks whose visible columns DIFFER — the
# stopped entry task (parked on the debugger's future) and two children still on
# the ready band — because a `tasks` listing over rows that agree is evidence
# about nothing (S2 deviation 10's rule, applied to a reader).
#
# THE LISTING IS DETERMINISTIC FOR TWO REASONS, and neither is sufficient
# alone. DEC-D2-PROMPT (a) keeps the engine running while the prompt is up, so a
# debuggee's other tasks ARE dispatched between typed lines — measured twice: a
# `target` issued one line after a `tasks` that listed ids 2 and 3 found both
# children already finished, and the same fixture typed by hand with two seconds
# between lines lists ONE task. What makes the transcript stable is (a) the
# entry task spawning twice and reaching `@stop-one` WITHOUT YIELDING, so the
# children have not run when the first prompt appears, and (b) the script
# arriving as one pre-filled pipe (`subprocess.run(input=…)` below), so no wall
# time passes between the lines. Measured byte-identical over 40 runs idle and
# 40 under a 16-thread load.
#
# `@stop-two` is what the SKIP pin is about: it is reached in the entry task
# every time (case 13 stops there), so a run that does NOT stop there has been
# filtered rather than merely not arrived.
DEBUG_REPL_TASKS = (
    '"""A debuggee that spawns two children beside two stops in its entry'
    ' body.\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task child(n: int) -> int:\n"
    '    """A spawned task — what `tasks` lists and `target` can pick."""\n'
    "    m: int = n + 1\n"
    "    return m\n"
    "\n"
    "task main() -> int:\n"
    '    """Two spawns, then a stop while both children are still ready."""\n'
    "    mut total: int = 0\n"
    "    with Domain() as d:\n"
    "        a = spawn child(1) inside d\n"
    "        b = spawn child(10) inside d\n"
    "        total = await a + await b  # @stop-one\n"
    "    print(total)  # @stop-two\n"
    "    return total\n"
)

DEBUG_REPL_HELP = (
    "break <line> | <path>:<line>   set a breakpoint            (b)\n"
    "continue                       let the program run on      (c)\n"
    "step                           one statement, into calls   (s)\n"
    "next                           one statement, over calls   (n)\n"
    "finish                         run to the caller         (fin)\n"
    "where                          where the program stopped\n"
    "backtrace                      the call stack             (bt)\n"
    "frame [n]                      select a frame, or show it  (f)\n"
    "locals [frame]                 a frame's local slots\n"
    "print <name>                   one local of the frame      (p)\n"
    "inspect <name>                 an Array's statistics       (i)\n"
    "tasks                          the debuggee's live tasks\n"
    "target [<id> | default]        which task a breakpoint stops\n"
    "quit                           kill the program and detach (q)\n"
    "help                           this list\n"
    "note: a breakpoint stops only a TARGET task, which is the entry task"
    " until 'target <id>' says otherwise.\n"
    "note: quit refuses while a task the PROGRAM spawned is stopped —"
    " abandoning one is unsafe in the debugger core today.\n"
)


# The DAP server's debuggee fixture (D3-S3). Trivial: it prints (to prove the
# driver captures program output OFF the protocol stream rather than corrupting
# it) and returns an int, so a clean run ends in `terminated` + `exited`.
DAP_FIXTURE = (
    '"""A debuggee for the DAP server (D3-S3).\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task main() -> int:\n"
    '    """Print a line and return."""\n'
    "    x: int = 21\n"
    '    print("hello from the DAP debuggee")\n'
    "    return x + x\n"
)

# Breakpoints + threads (D3-S4): one statement to stop on, one to run past it.
# The marker is found by TEXT, not by line number, for the reason every other
# fixture here does that: an edit to the program must not silently desync the
# expectation from where the breakpoint actually lands.
DAP_BP_FIXTURE = (
    '"""A breakpoint/threads debuggee for the DAP server (D3-S4).\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task main() -> int:\n"
    '    """Stop once, then finish."""\n'
    "    x: int = 21\n"
    "    y: int = x + 1  # @break-here\n"
    '    print("done: " + str(y))\n'
    "    return y\n"
)

# Stepping (D3-S4): a CALLED function to step into/over/out of, so `stepOut`
# has a real caller frame to land in and `next`/`stepIn` have a statement past
# the breakpoint to land on.
DAP_STEP_FIXTURE = (
    '"""A step debuggee for the DAP server (D3-S4).\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task helper() -> int:\n"
    '    """Called by main; stopped here, then stepped."""\n'
    "    a: int = 10  # @break-here\n"
    "    b: int = a + 1\n"
    "    return b\n"
    "\n"
    "\n"
    "task main() -> int:\n"
    '    """Call helper, then finish."""\n'
    "    v: int = helper()\n"
    '    print("done: " + str(v))\n'
    "    return v\n"
)

# Pause (D3-S4): a loop that SLEEPS between iterations rather than spinning, so
# the debuggee parks cooperatively and the wall-clock window a test has to
# land `pause` in is generous and deterministic (5s total: 50 * 100ms) without
# burning CPU the way a tight arithmetic loop would.
DAP_PAUSE_FIXTURE = (
    '"""A long-running debuggee for the DAP server\'s `pause` (D3-S4).\n'
    "\n"
    '@author Velo"""\n'
    "import time\n"
    "task main() -> int:\n"
    '    """Sleep in a loop long enough for a client to send `pause`\n'
    '    mid-run."""\n'
    "    mut i: int = 0\n"
    "    mut total: int = 0\n"
    "    while i < 50:\n"
    "        time.sleep(100ms)\n"
    "        total = total + i\n"
    "        i = i + 1\n"
    '    print("done: " + str(total))\n'
    "    return total\n"
)


class DAPFramed:
    """A minimal DAP wire reader/writer over a subprocess's pipes — the same
    reader `run_dap_tests` (D3-S3) uses, promoted to module scope once D3-S4
    needed a second scripted DAP client."""

    def __init__(self, proc):
        self.proc = proc
        self.buf = b""

    def send(self, seq, command, arguments=None):
        msg = {"seq": seq, "type": "request", "command": command}
        if arguments is not None:
            msg["arguments"] = arguments
        body = json.dumps(msg).encode("utf-8")
        try:
            self.proc.stdin.write(
                b"Content-Length: %d\r\n\r\n%s" % (len(body), body))
            self.proc.stdin.flush()
        except (BrokenPipeError, OSError):
            # The debuggee is already gone (e.g. it refuses --dap outright,
            # or exited before this request). Swallow it here rather than
            # letting it escape uncaught: read() then sees EOF, the caller's
            # own checks fail on the missing response, and the REST of the
            # runner still gets to run and print its summaries -- an
            # uncaught BrokenPipeError from a write this deep used to kill
            # the whole script mid-run (gitea #244).
            pass

    def _fill(self, deadline):
        timeout = deadline - time.monotonic()
        if timeout <= 0:
            return False
        r, _, _ = select.select([self.proc.stdout], [], [], timeout)
        if not r:
            return False
        chunk = os.read(self.proc.stdout.fileno(), 65536)
        if not chunk:
            return False  # EOF
        self.buf += chunk
        return True

    def read(self, deadline):
        """The next complete framed message as a dict, or None on
        timeout/EOF."""
        while True:
            sep = self.buf.find(b"\r\n\r\n")
            if sep != -1:
                header = self.buf[:sep]
                clen = None
                for line in header.split(b"\r\n"):
                    if line.lower().startswith(b"content-length:"):
                        clen = int(line.split(b":", 1)[1])
                if clen is not None and len(self.buf) >= sep + 4 + clen:
                    body = self.buf[sep + 4:sep + 4 + clen]
                    self.buf = self.buf[sep + 4 + clen:]
                    return json.loads(body.decode("utf-8"))
            if not self._fill(deadline):
                return None


def run_dap_tests(binary_path):
    """`velo --dap prog.velo` (gitea #50, D3-S3): a scripted DAP client speaks
    Content-Length framing over the pipe, drives the v0 request sequence, and
    asserts the RESPONSE `request_seq`/`success` fields and the EVENT ORDER —
    not byte-exact JSON, since the handler's exact spacing is not the contract
    (docs/dap-design.md §7, D3-S3).

    POSIX-only: the transport is a stdio pipe and the driver refuses on Windows
    (DEC-D3-WINDOWS), so this skips there like the socket-dependent rows do.

    Raw BYTE I/O on the pipe, not subprocess text mode: Content-Length counts
    bytes, so a frame is read as exactly N bytes and each JSON body is decoded
    utf-8 explicitly — which is the runner's UTF-8 rule honoured at the one
    layer that can, a framed reader rather than a locale-decoded line reader."""
    if common.TARGET_WINDOWS:
        print("\n🔌 DAP server tests skipped (POSIX-only transport).\n")
        return 0

    print("\n🔌 Running DAP server (--dap) system test cases.\n")
    binary_path = str(Path(binary_path).resolve())
    failures = 0

    tmpdir = common.mkdtemp()
    prog = os.path.join(tmpdir, "dap_fixture.velo")
    with open(prog, "w", encoding="utf-8") as f:
        f.write(DAP_FIXTURE)

    def check(name, cond, detail=""):
        nonlocal failures
        ok = bool(cond)
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            if detail:
                print(f"   {detail}")

    proc = subprocess.Popen(
        [binary_path, "--quiet", "--dap", prog],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
    )
    try:
        wire = DAPFramed(proc)
        deadline = time.monotonic() + t(20.0)

        # The canned v0 sequence. Each request carries its own client seq; the
        # server echoes it back as `request_seq`.
        wire.send(1, "initialize", {"clientID": "velo-system-test"})
        wire.send(2, "launch", {"program": prog})
        # An unsupported request, interleaved, pins the still-open part of the
        # v0 fence (DEC-D3-REQUESTS): `attach` is out of scope for the whole
        # epic (DEC-D3-LAUNCH — launch-only), unlike `stackTrace`/`scopes`/
        # `variables`/`evaluate`, which D3-S5 implemented (their own pin is
        # run_dap_inspection_tests, below).
        wire.send(3, "attach")
        wire.send(4, "configurationDone")

        # Read every message up to and including `exited`, then disconnect.
        seen = []
        got_exited = False
        while not got_exited:
            m = wire.read(deadline)
            if m is None:
                break
            seen.append(m)
            if m.get("type") == "event" and m.get("event") == "exited":
                got_exited = True

        # request_seq/success on each response, keyed by the command.
        def resp(cmd):
            return next((m for m in seen
                         if m.get("type") == "response"
                         and m.get("command") == cmd), None)

        init = resp("initialize")
        check("dap_initialize_response",
              init is not None and init.get("success") is True
              and init.get("request_seq") == 1,
              detail=f"got {init!r}")
        check("dap_initialize_capabilities",
              init is not None
              and init.get("body", {}).get(
                  "supportsConfigurationDoneRequest") is True,
              detail=f"got {init!r}")

        launch = resp("launch")
        check("dap_launch_response",
              launch is not None and launch.get("success") is True
              and launch.get("request_seq") == 2,
              detail=f"got {launch!r}")

        unsupported = resp("attach")
        check("dap_unsupported_request_declined",
              unsupported is not None and unsupported.get("success") is False
              and unsupported.get("request_seq") == 3,
              detail=f"got {unsupported!r}")

        cfg = resp("configurationDone")
        check("dap_configuration_done_response",
              cfg is not None and cfg.get("success") is True
              and cfg.get("request_seq") == 4,
              detail=f"got {cfg!r}")

        # Event ORDER: `initialized` after the `initialize` response;
        # `terminated` then `exited`, both after `configurationDone`.
        def index_of(pred):
            return next((i for i, m in enumerate(seen) if pred(m)), None)

        i_init_resp = index_of(lambda m: m.get("type") == "response"
                               and m.get("command") == "initialize")
        i_initialized = index_of(lambda m: m.get("type") == "event"
                                 and m.get("event") == "initialized")
        i_cfg = index_of(lambda m: m.get("type") == "response"
                         and m.get("command") == "configurationDone")
        i_terminated = index_of(lambda m: m.get("type") == "event"
                                and m.get("event") == "terminated")
        i_exited = index_of(lambda m: m.get("type") == "event"
                            and m.get("event") == "exited")

        check("dap_initialized_event_after_initialize",
              i_init_resp is not None and i_initialized is not None
              and i_initialized > i_init_resp,
              detail=f"init@{i_init_resp} initialized@{i_initialized}")
        check("dap_terminated_then_exited_at_end",
              None not in (i_cfg, i_terminated, i_exited)
              and i_cfg < i_terminated < i_exited,
              detail=f"cfg@{i_cfg} term@{i_terminated} exit@{i_exited}")

        exited = next((m for m in seen if m.get("type") == "event"
                       and m.get("event") == "exited"), None)
        check("dap_exited_event_has_exit_code",
              exited is not None
              and exited.get("body", {}).get("exitCode") == 0,
              detail=f"got {exited!r}")

        # DAP_FIXTURE has no breakpoint, so its one `print` is never caught by
        # a mid-run poll-tick drain (dap_poll's own) — the debuggee runs to
        # completion before the controller gets a tick to notice anything.
        # The ONLY drain that can have forwarded it is the one call AFTER
        # velo_lang_run_vm returns (debug_dap.c, right before terminated/
        # exited are dispatched) — so this pins THAT call specifically,
        # unlike run_dap_inspection_tests' checks, which a mid-run drain could
        # also satisfy (review, D3-S5).
        output_joined = "".join(
            m.get("body", {}).get("output", "") for m in seen
            if m.get("type") == "event" and m.get("event") == "output")
        i_output = next((i for i, m in enumerate(seen)
                         if m.get("type") == "event"
                         and m.get("event") == "output"), None)
        check("dap_output_event_precedes_exited",
              "hello from the DAP debuggee" in output_joined
              and None not in (i_output, i_exited) and i_output < i_exited,
              detail=f"output={output_joined!r} i_output={i_output}"
                     f" i_exited={i_exited}")

        # Monotonic non-decreasing server seq across every message received.
        seqs = [m.get("seq") for m in seen if isinstance(m.get("seq"), int)]
        check("dap_server_seq_monotonic",
              seqs == sorted(seqs) and len(seqs) == len(seen),
              detail=f"seqs={seqs}")

        # Disconnect and confirm a clean response + a clean process exit.
        wire.send(5, "disconnect")
        disc = None
        while True:
            m = wire.read(deadline)
            if m is None:
                break
            if m.get("type") == "response" and m.get("command") == "disconnect":
                disc = m
                break
        check("dap_disconnect_response",
              disc is not None and disc.get("success") is True
              and disc.get("request_seq") == 5,
              detail=f"got {disc!r}")

        try:
            proc.stdin.close()
        except (BrokenPipeError, OSError):
            pass
        timed_out = False
        try:
            rc = proc.wait(timeout=t(10))
        except subprocess.TimeoutExpired:
            rc = None
            timed_out = True
        check("dap_process_clean_exit", rc == 0,
              detail=(timeout_note(10) if timed_out else f"rc={rc}"))
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
        shutil.rmtree(tmpdir, ignore_errors=True)

    print(f"\n📊 DAP Test Summary: failures={failures}.")
    return 1 if failures else 0


def _dap_marker_line(fixture_text, needle="@break-here"):
    """The 1-based source line of `fixture_text`'s marker comment — the same
    by-TEXT lookup `run_debug_repl_tests`' fixtures use, so an edit to a DAP
    fixture cannot silently desync the breakpoint line from the assertion."""
    lines = fixture_text.split("\n")
    return next(i for i, ln in enumerate(lines) if needle in ln) + 1


def _dap_start(binary_path, fixture_text, fname):
    """Write `fixture_text` to a fresh temp dir and launch `velo --quiet --dap`
    over it. Returns (tmpdir, proc, wire) — the caller is responsible for
    closing stdin, waiting on the process, and removing tmpdir."""
    tmpdir = common.mkdtemp()
    prog = os.path.join(tmpdir, fname)
    with open(prog, "w", encoding="utf-8") as f:
        f.write(fixture_text)
    proc = subprocess.Popen(
        [binary_path, "--quiet", "--dap", prog],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.DEVNULL,
    )
    return tmpdir, prog, proc, DAPFramed(proc)


def _dap_finish(tmpdir, proc):
    """End a scripted DAP session cleanly: close stdin (EOF, in case the
    scenario did not already disconnect), wait, and remove the temp dir. Never
    raises — every scenario's own checks already recorded what mattered."""
    try:
        proc.stdin.close()
    except (BrokenPipeError, OSError):
        pass
    try:
        proc.wait(timeout=t(10))
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
    shutil.rmtree(tmpdir, ignore_errors=True)


def run_dap_execution_control_tests(binary_path):
    """`velo --dap` breakpoints + execution control (gitea #50, D3-S4):
    `setBreakpoints` (over S2's enumerate/clear-while-stopped surface),
    `threads`, and `continue`/`next`/`stepIn`/`stepOut`/`pause`, with the
    `stopped`/`continued` events they produce (docs/dap-design.md §7, D3-S4).
    Three independent sessions, each its own subprocess: breakpoints/re-set/
    threads, stepping, and pause-on-a-running-loop.

    POSIX-only, same reason as `run_dap_tests`: the transport is a stdio pipe
    and the driver refuses `--dap` on Windows (DEC-D3-WINDOWS)."""
    if common.TARGET_WINDOWS:
        print("\n🔌 DAP execution-control tests skipped (POSIX-only "
              "transport).\n")
        return 0

    print("\n🔌 Running DAP breakpoints/execution-control system test "
          "cases.\n")
    binary_path = str(Path(binary_path).resolve())
    failures = 0

    def check(name, cond, detail=""):
        nonlocal failures
        ok = bool(cond)
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            if detail:
                print(f"   {detail}")

    def event(seen, name):
        return next((m for m in seen if m.get("type") == "event"
                     and m.get("event") == name), None)

    def resp(seen, cmd, req_seq):
        return next((m for m in seen if m.get("type") == "response"
                     and m.get("command") == cmd
                     and m.get("request_seq") == req_seq), None)

    def read_until(wire, deadline, pred, seen):
        """Append messages to `seen` until one satisfies `pred` (returned) or
        the deadline/EOF is hit (None)."""
        while True:
            m = wire.read(deadline)
            if m is None:
                return None
            seen.append(m)
            if pred(m):
                return m

    is_stopped_event = (
        lambda m: m.get("type") == "event" and m.get("event") == "stopped")
    is_exited_event = (
        lambda m: m.get("type") == "event" and m.get("event") == "exited")

    # --- set / hit / continue, re-set-while-stopped, threads ----------------
    #
    # One session: the breakpoint fires once, gets re-set (replace-set) while
    # the task is still stopped at it, `threads` is asked, a control request
    # naming a bogus thread is declined, and `continue` runs the rest.
    line = _dap_marker_line(DAP_BP_FIXTURE)
    tmpdir, prog, proc, wire = _dap_start(binary_path, DAP_BP_FIXTURE,
                                          "dap_bp_fixture.velo")
    try:
        deadline = time.monotonic() + t(20.0)
        seen = []
        wire.send(1, "initialize")
        wire.send(2, "launch", {"program": prog})
        wire.send(3, "setBreakpoints",
                  {"source": {"path": prog}, "breakpoints": [{"line": line}]})
        wire.send(4, "configurationDone")

        stop1 = read_until(wire, deadline, is_stopped_event, seen)
        check("dap_bp_set_response_verified",
              (r := resp(seen, "setBreakpoints", 3)) is not None
              and r.get("body", {}).get("breakpoints")
              == [{"verified": True, "line": line}],
              detail=f"got {r!r}")
        check("dap_bp_stopped_reason_breakpoint",
              stop1 is not None
              and stop1.get("body", {}).get("reason") == "breakpoint",
              detail=f"got {stop1!r}")
        target_id = (stop1 or {}).get("body", {}).get("threadId")

        # threads: the stopped task is in the list.
        wire.send(5, "threads")
        m = read_until(wire, deadline,
                       lambda m: m.get("type") == "response"
                       and m.get("command") == "threads", seen)
        thread_ids = [t.get("id") for t in
                      (m or {}).get("body", {}).get("threads", [])]
        check("dap_threads_lists_target",
              target_id in thread_ids, detail=f"got {thread_ids!r}")

        # A control request naming a thread that is NOT the target: declined,
        # per DEC-D3-THREADS — v1 controls exactly one task.
        wire.send(6, "next", {"threadId": 999999})
        decline = read_until(wire, deadline,
                             lambda m: m.get("type") == "response"
                             and m.get("command") == "next", seen)
        check("dap_control_non_target_thread_declined",
              decline is not None and decline.get("success") is False,
              detail=f"got {decline!r}")

        # Re-set the SAME breakpoint while stopped: DAP's replace-set must
        # succeed and the active site must survive (`break_clear_others`,
        # D3-S2), which the next check proves by resuming successfully.
        wire.send(7, "setBreakpoints",
                  {"source": {"path": prog}, "breakpoints": [{"line": line}]})
        reset = read_until(wire, deadline,
                           lambda m: m.get("type") == "response"
                           and m.get("command") == "setBreakpoints", seen)
        check("dap_reset_while_stopped_verified",
              reset is not None and reset.get("success") is True
              and reset.get("body", {}).get("breakpoints")
              == [{"verified": True, "line": line}],
              detail=f"got {reset!r}")

        wire.send(8, "continue", {"threadId": target_id})
        cont = read_until(wire, deadline,
                          lambda m: m.get("type") == "response"
                          and m.get("command") == "continue", seen)
        check("dap_continue_after_reset_response",
              cont is not None and cont.get("success") is True,
              detail=f"got {cont!r}")
        exited = read_until(wire, deadline, is_exited_event, seen)
        check("dap_continue_after_reset_runs_to_exit",
              exited is not None, detail=f"seen={seen!r}")

        wire.send(9, "disconnect")
        disc = read_until(wire, deadline,
                          lambda m: m.get("type") == "response"
                          and m.get("command") == "disconnect", seen)
        check("dap_bp_session_disconnect_response",
              disc is not None and disc.get("success") is True,
              detail=f"got {disc!r}")
    finally:
        _dap_finish(tmpdir, proc)

    # --- stepping: next / stepIn / stepOut -----------------------------------
    line = _dap_marker_line(DAP_STEP_FIXTURE)
    tmpdir, prog, proc, wire = _dap_start(binary_path, DAP_STEP_FIXTURE,
                                          "dap_step_fixture.velo")
    try:
        deadline = time.monotonic() + t(20.0)
        seen = []
        wire.send(1, "initialize")
        wire.send(2, "launch", {"program": prog})
        wire.send(3, "setBreakpoints",
                  {"source": {"path": prog}, "breakpoints": [{"line": line}]})
        wire.send(4, "configurationDone")
        stop = read_until(wire, deadline, is_stopped_event, seen)
        check("dap_step_initial_stop_breakpoint",
              stop is not None
              and stop.get("body", {}).get("reason") == "breakpoint",
              detail=f"got {stop!r}")

        for i, verb in enumerate(("next", "stepIn", "stepOut"), start=5):
            wire.send(i, verb)
            resp_m = read_until(wire, deadline,
                                lambda m: m.get("type") == "response"
                                and m.get("command") == verb, seen)
            check(f"dap_step_{verb}_response",
                  resp_m is not None and resp_m.get("success") is True,
                  detail=f"got {resp_m!r}")
            stop_m = read_until(wire, deadline, is_stopped_event, seen)
            check(f"dap_step_{verb}_stopped_reason_step",
                  stop_m is not None
                  and stop_m.get("body", {}).get("reason") == "step",
                  detail=f"got {stop_m!r}")

        wire.send(8, "continue")
        exited = read_until(wire, deadline, is_exited_event, seen)
        check("dap_step_continue_runs_to_exit",
              exited is not None, detail=f"seen={seen!r}")
    finally:
        _dap_finish(tmpdir, proc)

    # --- pause: interrupt a RUNNING (sleeping-loop) debuggee ----------------
    #
    # This is S2's `interrupt` end-to-end over the wire: no breakpoint is ever
    # set, so the only way the client sees a `stopped` event at all is if
    # `pause` actually arms and lands.
    tmpdir, prog, proc, wire = _dap_start(binary_path, DAP_PAUSE_FIXTURE,
                                          "dap_pause_fixture.velo")
    try:
        deadline = time.monotonic() + t(30.0)
        seen = []
        wire.send(1, "initialize")
        wire.send(2, "launch", {"program": prog})
        wire.send(3, "configurationDone")
        # Drain the launch sequence up to and including configurationDone's
        # own response (no breakpoints to verify here) — a fixed message
        # COUNT would silently under- or over-drain if the sequence ever grows
        # an event, where waiting for the response we actually care about
        # cannot.
        cfg = read_until(wire, deadline,
                         lambda m: m.get("type") == "response"
                         and m.get("command") == "configurationDone", seen)
        check("dap_pause_configuration_done_response",
              cfg is not None and cfg.get("success") is True,
              detail=f"got {cfg!r}")

        time.sleep(0.3)  # let the loop actually start running
        wire.send(4, "pause")
        pause_resp = read_until(wire, deadline,
                                lambda m: m.get("type") == "response"
                                and m.get("command") == "pause", seen)
        check("dap_pause_response",
              pause_resp is not None and pause_resp.get("success") is True,
              detail=f"got {pause_resp!r}")
        stop = read_until(wire, deadline, is_stopped_event, seen)
        check("dap_pause_stopped_reason_pause",
              stop is not None
              and stop.get("body", {}).get("reason") == "pause",
              detail=f"got {stop!r}")

        wire.send(5, "disconnect")
        disc = read_until(wire, deadline,
                          lambda m: m.get("type") == "response"
                          and m.get("command") == "disconnect", seen)
        check("dap_pause_disconnect_response",
              disc is not None and disc.get("success") is True,
              detail=f"got {disc!r}")
    finally:
        _dap_finish(tmpdir, proc)

    print(f"\n📊 DAP execution-control Test Summary: failures={failures}.")
    return 1 if failures else 0


# Inspection + output (D3-S5): a three-deep call chain (main -> outer ->
# inner) so `stackTrace` has more than one frame to order, locals of every
# `local_kind` column `variables`/`evaluate` can render (int/float/str/bool)
# plus an Array, a frame-local-only value (`tag`, in `outer` alone) so a
# `variablesReference` decoded to the WRONG frame is distinguishable from the
# right one, and `print`s both before the stop and after resuming so `output`
# events have something to interleave with `stopped`/`exited`.
DAP_INSPECT_FIXTURE = (
    '"""A stack/locals/output debuggee for the DAP server (D3-S5).\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task inner(n: int) -> int:\n"
    '    """Called by outer; stopped here with a local of every\n'
    '    `local_kind` column plus an Array."""\n'
    "    i_val: int = n\n"
    "    f_val: float = 1.5\n"
    '    s_val: str = "hi"\n'
    "    b_val: bool = True\n"
    "    mut a_val = Array[F32, 3]()\n"
    "    a_val[0] = 1.0\n"
    "    a_val[1] = 2.0\n"
    "    a_val[2] = 3.0\n"
    '    print("inner: about to stop")\n'
    "    y: int = i_val + 1  # @break-here\n"
    "    return y\n"
    "\n"
    "\n"
    "task outer(n: int) -> int:\n"
    '    """Calls inner; the middle call-chain frame. `tag` is a local\n'
    '    `inner`\'s own frame does not have, and vice versa for `a_val` —\n'
    '    proof that `variables` reads the FRAME a reference names, not\n'
    '    always the innermost one."""\n'
    '    tag: str = "outer-tag"\n'
    '    print("outer: before inner")\n'
    "    r: int = inner(n)\n"
    '    print("outer: after inner " + str(r))\n'
    "    return r\n"
    "\n"
    "\n"
    "task main() -> int:\n"
    '    """The entry frame; calls outer, then finishes."""\n'
    '    print("main: start")\n'
    "    v: int = outer(10)\n"
    '    print("main: done " + str(v))\n'
    "    return v\n"
)


def run_dap_inspection_tests(binary_path):
    """`velo --dap` inspection + output (gitea #50, D3-S5): `stackTrace`
    (frame order/names), `scopes` (`variablesReference = frameId + 1`),
    `variables` (every `local_kind` column, plus an Array's shape/dtype/S4
    statistics), `evaluate` (an in-scope name, and the decline of a compound
    expression), and `output` events carrying the debuggee's own `print`s in
    order relative to `stopped`/`exited` (docs/dap-design.md §7, D3-S5).

    POSIX-only, same reason as `run_dap_tests`: the transport is a stdio pipe
    and the driver refuses `--dap` on Windows (DEC-D3-WINDOWS)."""
    if common.TARGET_WINDOWS:
        print("\n🔌 DAP inspection tests skipped (POSIX-only transport).\n")
        return 0

    print("\n🔌 Running DAP inspection/output system test cases.\n")
    binary_path = str(Path(binary_path).resolve())
    failures = 0

    def check(name, cond, detail=""):
        nonlocal failures
        ok = bool(cond)
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            if detail:
                print(f"   {detail}")

    def read_until(wire, deadline, pred, seen):
        while True:
            m = wire.read(deadline)
            if m is None:
                return None
            seen.append(m)
            if pred(m):
                return m

    def resp(seen, cmd, req_seq):
        return next((m for m in seen if m.get("type") == "response"
                     and m.get("command") == cmd
                     and m.get("request_seq") == req_seq), None)

    def index_of(seen, pred):
        return next((i for i, m in enumerate(seen) if pred(m)), None)

    def output_text(seen):
        """Every `output` event's text, concatenated in arrival order — the
        driver may batch several prints into one drained chunk (a whole
        scheduler slice's worth), so a substring/order check on the JOIN is
        the only assertion that does not depend on that batching."""
        return "".join(m.get("body", {}).get("output", "")
                        for m in seen if m.get("type") == "event"
                        and m.get("event") == "output")

    is_stopped_event = (
        lambda m: m.get("type") == "event" and m.get("event") == "stopped")
    is_exited_event = (
        lambda m: m.get("type") == "event" and m.get("event") == "exited")

    line = _dap_marker_line(DAP_INSPECT_FIXTURE)
    tmpdir, prog, proc, wire = _dap_start(binary_path, DAP_INSPECT_FIXTURE,
                                          "dap_inspect_fixture.velo")
    try:
        deadline = time.monotonic() + t(20.0)
        seen = []
        wire.send(1, "initialize")
        wire.send(2, "launch", {"program": prog})
        wire.send(3, "setBreakpoints",
                  {"source": {"path": prog}, "breakpoints": [{"line": line}]})
        wire.send(4, "configurationDone")

        stop = read_until(wire, deadline, is_stopped_event, seen)
        check("dap_inspect_stopped_reason_breakpoint",
              stop is not None
              and stop.get("body", {}).get("reason") == "breakpoint",
              detail=f"got {stop!r}")

        # The three prints before the stop, in order, arrive as `output`
        # events strictly BEFORE `stopped` on the wire.
        i_stopped = index_of(seen, is_stopped_event)
        before_text = output_text(seen[:i_stopped] if i_stopped is not None
                                   else seen)
        check("dap_output_before_stop_order",
              i_stopped is not None
              and before_text.find("main: start") >= 0
              and before_text.find("outer: before inner")
              > before_text.find("main: start")
              and before_text.find("inner: about to stop")
              > before_text.find("outer: before inner"),
              detail=f"got {before_text!r}")

        # stackTrace: three frames, INNERMOST FIRST (DAP's own convention).
        wire.send(5, "stackTrace")
        st = read_until(wire, deadline,
                        lambda m: m.get("type") == "response"
                        and m.get("command") == "stackTrace", seen)
        frames = (st or {}).get("body", {}).get("stackFrames", [])
        names = [f.get("name") for f in frames]
        check("dap_stack_trace_frame_names_innermost_first",
              names == ["inner", "outer", "main"], detail=f"got {names!r}")
        check("dap_stack_trace_total_frames",
              (st or {}).get("body", {}).get("totalFrames") == 3,
              detail=f"got {st!r}")
        inner_id = frames[0].get("id") if len(frames) > 0 else None
        outer_id = frames[1].get("id") if len(frames) > 1 else None

        # scopes: one "Locals" scope, ref = frameId + 1.
        wire.send(6, "scopes", {"frameId": inner_id})
        sc = read_until(wire, deadline,
                        lambda m: m.get("type") == "response"
                        and m.get("command") == "scopes", seen)
        scopes = (sc or {}).get("body", {}).get("scopes", [])
        inner_ref = scopes[0].get("variablesReference") if scopes else None
        check("dap_scopes_ref_is_frame_plus_one",
              len(scopes) == 1 and scopes[0].get("name") == "Locals"
              and inner_ref == inner_id + 1,
              detail=f"got {sc!r}")

        # variables (inner's frame): every local_kind column, plus the Array.
        wire.send(7, "variables", {"variablesReference": inner_ref})
        va = read_until(wire, deadline,
                        lambda m: m.get("type") == "response"
                        and m.get("command") == "variables", seen)
        by_name = {v.get("name"): v
                   for v in (va or {}).get("body", {}).get("variables", [])}
        check("dap_variables_int",
              by_name.get("i_val", {}).get("value") == "10"
              and by_name.get("i_val", {}).get("type") == "int",
              detail=f"got {by_name.get('i_val')!r}")
        check("dap_variables_float",
              by_name.get("f_val", {}).get("value") == "1.5"
              and by_name.get("f_val", {}).get("type") == "float",
              detail=f"got {by_name.get('f_val')!r}")
        check("dap_variables_str",
              by_name.get("s_val", {}).get("value") == "hi"
              and by_name.get("s_val", {}).get("type") == "str",
              detail=f"got {by_name.get('s_val')!r}")
        check("dap_variables_bool",
              by_name.get("b_val", {}).get("value") == "True"
              and by_name.get("b_val", {}).get("type") == "bool",
              detail=f"got {by_name.get('b_val')!r}")
        a_val = by_name.get("a_val", {})
        a_text = a_val.get("value", "")
        check("dap_variables_array_stats",
              a_val.get("type") == "Array[F32]"
              and "[3]" in a_text and "count 3" in a_text
              and "min 1" in a_text and "max 3" in a_text
              and "mean 2" in a_text,
              detail=f"got {a_val!r}")
        check("dap_variables_no_child_expansion",
              all(v.get("variablesReference") == 0
                  for v in by_name.values()),
              detail=f"got {by_name!r}")
        # `tag` belongs to `outer`'s frame, not `inner`'s — proof this request
        # actually decoded the reference to the frame it names.
        check("dap_variables_frame_scoped_inner_has_no_tag",
              "tag" not in by_name, detail=f"got {list(by_name.keys())!r}")

        # variables (outer's frame): `tag` is here, `a_val`/`i_val` are not.
        wire.send(8, "scopes", {"frameId": outer_id})
        sc2 = read_until(wire, deadline,
                         lambda m: m.get("type") == "response"
                         and m.get("command") == "scopes", seen)
        outer_ref = ((sc2 or {}).get("body", {}).get("scopes")
                     or [{}])[0].get("variablesReference")
        wire.send(9, "variables", {"variablesReference": outer_ref})
        va2 = read_until(wire, deadline,
                         lambda m: m.get("type") == "response"
                         and m.get("command") == "variables", seen)
        by_name2 = {v.get("name"): v
                    for v in (va2 or {}).get("body", {}).get("variables", [])}
        check("dap_variables_frame_scoped_outer_has_tag",
              by_name2.get("tag", {}).get("value") == "outer-tag",
              detail=f"got {by_name2!r}")
        check("dap_variables_frame_scoped_outer_lacks_inner_locals",
              "a_val" not in by_name2 and "i_val" not in by_name2,
              detail=f"got {list(by_name2.keys())!r}")

        # evaluate: an in-scope name (inner's frame) succeeds...
        wire.send(10, "evaluate",
                  {"expression": "i_val", "frameId": inner_id})
        ev = read_until(wire, deadline,
                        lambda m: m.get("type") == "response"
                        and m.get("command") == "evaluate", seen)
        check("dap_evaluate_name_succeeds",
              ev is not None and ev.get("success") is True
              and ev.get("body", {}).get("result") == "10"
              and ev.get("body", {}).get("type") == "int",
              detail=f"got {ev!r}")

        # ...and a compound expression is declined, not evaluated.
        wire.send(11, "evaluate",
                  {"expression": "i_val + 1", "frameId": inner_id})
        ev2 = read_until(wire, deadline,
                         lambda m: m.get("type") == "response"
                         and m.get("command") == "evaluate"
                         and m.get("request_seq") == 11, seen)
        check("dap_evaluate_expression_declined",
              ev2 is not None and ev2.get("success") is False,
              detail=f"got {ev2!r}")

        # Resume, then confirm the AFTER prints arrive (as `output` events)
        # strictly between `continue`'s response and `exited`.
        wire.send(12, "continue")
        cont = read_until(wire, deadline,
                          lambda m: m.get("type") == "response"
                          and m.get("command") == "continue", seen)
        i_cont = index_of(seen, lambda m: m is cont)
        exited = read_until(wire, deadline, is_exited_event, seen)
        i_exited = index_of(seen, is_exited_event)
        after_text = output_text(seen[i_cont + 1:i_exited]
                                  if None not in (i_cont, i_exited) else [])
        check("dap_output_after_resume_order",
              exited is not None
              and after_text.find("outer: after inner 11") >= 0
              and after_text.find("main: done 11")
              > after_text.find("outer: after inner 11"),
              detail=f"got {after_text!r}")

        wire.send(13, "disconnect")
        disc = read_until(wire, deadline,
                          lambda m: m.get("type") == "response"
                          and m.get("command") == "disconnect", seen)
        check("dap_inspect_disconnect_response",
              disc is not None and disc.get("success") is True,
              detail=f"got {disc!r}")
    finally:
        _dap_finish(tmpdir, proc)

    # A recursion rewrite's worker is named as the source wrote it (the
    # accumulator rewrite moves `build`'s body into a minted worker).
    acc_line = _dap_marker_line(DEBUG_REPL_TAIL_ACC)
    tmpdir, prog, proc, wire = _dap_start(
        binary_path, DEBUG_REPL_TAIL_ACC, "dap_tail_acc.velo")
    try:
        deadline = time.monotonic() + t(20.0)
        seen = []
        wire.send(1, "initialize")
        wire.send(2, "launch", {"program": prog})
        wire.send(3, "setBreakpoints",
                  {"source": {"path": prog},
                   "breakpoints": [{"line": acc_line}]})
        wire.send(4, "configurationDone")
        read_until(wire, deadline, is_stopped_event, seen)
        wire.send(5, "stackTrace")
        st = read_until(wire, deadline,
                        lambda m: m.get("type") == "response"
                        and m.get("command") == "stackTrace", seen)
        names = [f.get("name") for f in
                 (st or {}).get("body", {}).get("stackFrames", [])]
        check("dap_stack_trace_names_accumulator_worker",
              names == ["build", "build", "main"], detail=f"got {names!r}")
        wire.send(6, "disconnect")
        read_until(wire, deadline,
                   lambda m: m.get("type") == "response"
                   and m.get("command") == "disconnect", seen)
    finally:
        _dap_finish(tmpdir, proc)

    # A parameter a tail loop carries in a compiler copy shows under its
    # source name with the live value; the copy's minted name is no variable.
    str_line = _dap_marker_line(DEBUG_REPL_TAIL_STR)
    tmpdir, prog, proc, wire = _dap_start(
        binary_path, DEBUG_REPL_TAIL_STR, "dap_tail_str.velo")
    try:
        deadline = time.monotonic() + t(20.0)
        seen = []
        wire.send(1, "initialize")
        wire.send(2, "launch", {"program": prog})
        wire.send(3, "setBreakpoints",
                  {"source": {"path": prog},
                   "breakpoints": [{"line": str_line}]})
        wire.send(4, "configurationDone")
        read_until(wire, deadline, is_stopped_event, seen)
        wire.send(5, "stackTrace")
        st = read_until(wire, deadline,
                        lambda m: m.get("type") == "response"
                        and m.get("command") == "stackTrace", seen)
        top = ((st or {}).get("body", {}).get("stackFrames") or [{}])[0]
        wire.send(6, "variables",
                  {"variablesReference": (top.get("id") or 0) + 1})
        va = read_until(wire, deadline,
                        lambda m: m.get("type") == "response"
                        and m.get("command") == "variables", seen)
        vs = (va or {}).get("body", {}).get("variables", [])
        pairs = sorted((v.get("name"), v.get("value")) for v in vs)
        check("dap_variables_tail_carried_parameter_source_names",
              pairs == [("n", "0"), ("s", "def")],
              detail=f"got {pairs!r}")
        wire.send(7, "disconnect")
        read_until(wire, deadline,
                   lambda m: m.get("type") == "response"
                   and m.get("command") == "disconnect", seen)
    finally:
        _dap_finish(tmpdir, proc)

    print(f"\n📊 DAP inspection Test Summary: failures={failures}.")
    return 1 if failures else 0


def run_debug_repl_tests(binary_path):
    """`velo --debug prog.velo` (D2 slice 1), scripted on stdin and diffed
    BYTE-EXACTLY.

    THIS IS THE NATIVE ARM'S ONLY PIN, and DEC-D2-BINDING (c) is what makes it
    necessary: the `debug` module's rows are ordinary `@native`, so both
    backends call one C core and a codegen-parity case cannot see a shared
    wrong answer (the `bits`/`velo.version()` lesson). The absolute expectation
    therefore has to be made once per backend — tests/unit/test_lang_debug.c
    for the VM, and this, which runs the NATIVELY COMPILED `dbg` module
    (emitted from modules/dbg/dbg.velo at build time, linked into the binary
    under test).

    BYTES, not patterns, is the definition of done (the `ps` port's standard):
    a debugger's whole product is its transcript, and a regex row would pass on
    a REPL that printed the right words in the wrong order, echoed the wrong
    command, or lost a prompt.

    EOF IS A QUIT (DEC-D2-SCRIPT (a)), which is what lets a finite stdin script
    a session at all — and which is why DEC-D2-ABANDON-POLICY had to be
    answered first."""
    failures = 0
    print("\n🐛 Running 17 debug-REPL system test cases.\n")

    # Absolute, because every arm runs in the fixture's own directory (see the
    # relative-path note below) and a relative binary path would not survive it.
    binary_path = str(Path(binary_path).resolve())

    lines = DEBUG_REPL_FIXTURE.split("\n")
    marker = next(i for i, ln in enumerate(lines) if "@break-here" in ln)
    brk = marker + 1  # 1-based source line
    col = len(lines[marker]) - len(lines[marker].lstrip()) + 1

    tmpdir = common.mkdtemp()
    prog = "dbg_fixture.velo"
    with open(os.path.join(tmpdir, prog), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_FIXTURE)
    # A RELATIVE path, run from the fixture's own directory, so the position the
    # debugger reports is `dbg_fixture.velo:N` on every box — a stop reports the
    # module path AS GIVEN, and an absolute temp path would put a different
    # string in the expectation on every run.
    at = f"{prog}:{brk}:{col}"
    stop = f"stopped: task 1 at {at}, breakpoint, 1 frame(s)\n"

    # The shapes fixture, and the line/column of its own marker.
    shapes = "dbg_shapes.velo"
    with open(os.path.join(tmpdir, shapes), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_SHAPES)
    slines = DEBUG_REPL_SHAPES.split("\n")
    smark = next(i for i, ln in enumerate(slines) if "@break-here" in ln)
    sbrk = smark + 1
    scol = len(slines[smark]) - len(slines[smark].lstrip()) + 1
    # `big` is 60 turns of a ten-byte literal; the display shows the first
    # `local_str_cap()` bytes and then says how many there really are. The
    # 512 is read from the C constant's ONE home in the same sense the row is:
    # it is the number the transcript itself printed when this row was written,
    # and a change to it fails here loudly rather than silently truncating
    # somewhere else.
    big_all = "0123456789" * 60
    big_shown = big_all[:512]
    big_line = f'  big = "{big_shown}" ... ({len(big_all)} bytes)\n'

    # The tail-loop fixture, and its marker.
    tail = "dbg_tail.velo"
    with open(os.path.join(tmpdir, tail), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_TAIL)
    tlines = DEBUG_REPL_TAIL.split("\n")
    tmark = next(i for i, ln in enumerate(tlines) if "@break-here" in ln)
    tl_brk = tmark + 1
    tl_col = len(tlines[tmark]) - len(tlines[tmark].lstrip()) + 1

    tail_acc = "dbg_tail_acc.velo"
    with open(os.path.join(tmpdir, tail_acc), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_TAIL_ACC)
    alines = DEBUG_REPL_TAIL_ACC.split("\n")
    amark = next(i for i, ln in enumerate(alines) if "@break-here" in ln)
    ta_brk = amark + 1
    ta_col = len(alines[amark]) - len(alines[amark].lstrip()) + 1
    ta_sig = next(i for i, ln in enumerate(alines) if "task build" in ln) + 1
    ta_sig_col = len(alines[ta_sig - 1]) + 1
    ta_call = next(
        i for i, ln in enumerate(alines) if "print(build" in ln) + 1
    ta_if = next(i for i, ln in enumerate(alines) if "if n == 0" in ln) + 1

    tail_str = "dbg_tail_str.velo"
    with open(os.path.join(tmpdir, tail_str), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_TAIL_STR)
    stlines = DEBUG_REPL_TAIL_STR.split("\n")
    stmark = next(i for i, ln in enumerate(stlines) if "@break-here" in ln)
    ts_brk = stmark + 1
    ts_col = len(stlines[stmark]) - len(stlines[stmark].lstrip()) + 1

    static = "dbg_static.velo"
    with open(os.path.join(tmpdir, static), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_STATIC)
    stlines = DEBUG_REPL_STATIC.split("\n")

    def static_at(needle):
        """`(line, col)` of the statement containing @p needle."""
        i = next(k for k, ln in enumerate(stlines) if needle in ln)
        return i + 1, len(stlines[i]) - len(stlines[i].lstrip()) + 1

    sacc = "dbg_static_acc.velo"
    with open(os.path.join(tmpdir, sacc), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_STATIC_ACC)
    saclines = DEBUG_REPL_STATIC_ACC.split("\n")
    sa_i = next(k for k, ln in enumerate(saclines) if "@break-here" in ln)
    sa_brk = sa_i + 1
    sa_col = len(saclines[sa_i]) - len(saclines[sa_i].lstrip()) + 1
    sa_call = next(
        k for k, ln in enumerate(saclines) if "print(Mark.marks" in ln) + 1
    # The wrapper's frame sits at the end of the method's signature line.
    sa_wrap = next(
        k for k, ln in enumerate(saclines) if "def marks" in ln) + 1
    sa_wrap_col = len(saclines[sa_wrap - 1]) + 1

    st_brk, st_col = static_at("@break-here")
    st_call, st_call_col = static_at("@call-make")

    # The steps fixture. Its four interesting statements are found by TEXT, not
    # by number, for the reason the markers above exist: a step transcript names
    # four different lines, so hardcoding them would make any edit to the
    # program a four-place edit to the expectation.
    steps = "dbg_steps.velo"
    with open(os.path.join(tmpdir, steps), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_STEPS)

    def step_at(needle):
        """`<file>:<line>:<col>` of the statement containing @p needle."""
        src = DEBUG_REPL_STEPS.split("\n")
        i = next(k for k, ln in enumerate(src) if needle in ln)
        return i + 1, len(src[i]) - len(src[i].lstrip()) + 1

    # The frames fixture (D2 slice 3), located by TEXT for the same reason.
    frames = "dbg_frames.velo"
    with open(os.path.join(tmpdir, frames), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_FRAMES)

    def frame_at(needle):
        """`(line, col)` of the statement containing @p needle."""
        src = DEBUG_REPL_FRAMES.split("\n")
        i = next(k for k, ln in enumerate(src) if needle in ln)
        return i + 1, len(src[i]) - len(src[i].lstrip()) + 1

    # The tensor fixture (D2 slice 4), located by TEXT for the same reason.
    tensor = "dbg_tensor.velo"
    with open(os.path.join(tmpdir, tensor), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_TENSOR)
    tlines = DEBUG_REPL_TENSOR.split("\n")
    tmark = next(i for i, ln in enumerate(tlines) if "@break-here" in ln)
    tbrk = tmark + 1
    tcol = len(tlines[tmark]) - len(tlines[tmark].lstrip()) + 1

    # The picker fixture (D2 slice 5), located by TEXT for the same reason.
    tasks = "dbg_tasks.velo"
    with open(os.path.join(tmpdir, tasks), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_TASKS)

    def tasks_at(needle):
        """`(line, col)` of the statement containing @p needle."""
        src = DEBUG_REPL_TASKS.split("\n")
        i = next(k for k, ln in enumerate(src) if needle in ln)
        return i + 1, len(src[i]) - len(src[i].lstrip()) + 1

    def tasks_stop(pos):
        ln, col = pos
        return (f"stopped: task 1 at {tasks}:{ln}:{col}, breakpoint, "
                "1 frame(s)\n")

    tk_one = tasks_at("@stop-one")
    tk_two = tasks_at("@stop-two")
    # The listing both picker cases read. Ordered by the report protocol's own
    # walk — the ready bands first, then the four park lists — so the two
    # children precede the entry task parked on the debugger's future.
    tk_listing = (
        "scheduler 0, 3 task(s)\n"
        "  TID STATE   NOTE\n"
        "    2 ready\n"
        "    3 ready\n"
        "    1 future  stopped, target\n"
    )

    def stats_rows(name, dtype, shape, count, lo, hi, mean, nans):
        """The two lines `inspect <name>` prints, as the REPL prints them."""
        return (f"{name}: {dtype} {shape}\n"
                f"  count {count}   min {lo}   max {hi}   mean {mean}"
                f"   nan {nans}\n")

    fr_stop = frame_at("@break-here")
    fr_call_inner = frame_at("@call-inner")
    fr_after_inner = frame_at("@after-inner")
    fr_call_middle = frame_at("@call-middle")

    def frame_row(mark, n, name, pos):
        """One `bt` row, as the REPL prints it."""
        ln, col = pos
        return f"{mark}#{n} {name} at {frames}:{ln}:{col}\n"

    call1_ln, call1_col = step_at("x: int = add(1, 2)")
    call2_ln, call2_col = step_at("y: int = add(x, 3)")
    body_ln, body_col = step_at("s: int = a + b")
    ret_ln, ret_col = step_at("return s")
    print_ln, print_col = step_at("print(y)")

    def step_stop(pos, reason, nframes):
        ln, col = pos
        return (f"stopped: task 1 at {steps}:{ln}:{col}, {reason}, "
                f"{nframes} frame(s)\n")

    def arm(name, stdin_text, want_stdout, want_rc, want_err=None,
            program=prog):
        nonlocal failures
        try:
            r = run_capped(
                [binary_path, "--quiet", "--print-result", "--debug",
                 program],
                input=stdin_text, cwd=tmpdir, timeout=t(30), **TEXT_UTF8,
            )
        except subprocess.TimeoutExpired:
            print(f"❌ {name} ({timeout_note(30)})")
            failures += 1
            return
        ok = (r.stdout == want_stdout and r.returncode == want_rc
              and (want_err is None or want_err in r.stderr))
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            print(f"   rc={r.returncode} (want {want_rc})")
            if r.stdout != want_stdout:
                print("   --- stdout diff (want | got) ---")
                for ln in difflib.unified_diff(
                        want_stdout.splitlines(True), r.stdout.splitlines(True),
                        "want", "got"):
                    print("   " + ln.rstrip("\n"))
            if want_err is not None and want_err not in r.stderr:
                print(f"   stderr missing {want_err!r}: {r.stderr[-200:]}")

    # 1. The payoff: set a breakpoint before the program starts, stop there,
    #    read the frame, and run on. `print nope` is in the same row on purpose
    #    — the miss and the hit have to be told apart by the same reader.
    arm(
        "debug_repl_scripted_session",
        f"break {brk}\ncontinue\nlocals\nprint n\nprint nope\nwhere\n"
        "continue\n",
        f"dbg> break {brk}\n"
        f"breakpoint at line {brk} (1 set)\n"
        "dbg> continue\n"
        + stop
        + "dbg> locals\n"
        "frame 0 of 1, 2 slot(s)\n"
        "  n = 41\n"
        '  label = "count"\n'
        "dbg> print n\n"
        "  n = 41\n"
        "dbg> print nope\n"
        "print: no local named 'nope' in frame 0\n"
        "dbg> where\n"
        + stop
        + "dbg> continue\n"
        "count=41\n"
        "41\n",
        41,
    )

    # 2. `quit` KILLS the debuggee (DEC-D2-ABANDON-POLICY (c)). The teeth are
    #    the absence: `count=41` and the result line are both missing, because
    #    the program never reached them — and the run says so instead of
    #    printing the killed task's zero-initialised result as an answer.
    arm(
        "debug_repl_quit_kills_the_debuggee",
        f"break {brk}\ncontinue\nquit\n",
        f"dbg> break {brk}\n"
        f"breakpoint at line {brk} (1 set)\n"
        "dbg> continue\n"
        + stop
        + "dbg> quit\n",
        1,
        "the program did not finish",
    )

    # 3. Every verb's not-stopped / bad-argument answer, at the PRE-RUN prompt.
    #    That prompt is the only place a breakpoint can be set (the controller
    #    polls before the debuggee's first instruction), so it is also where a
    #    user meets these messages.
    arm(
        "debug_repl_help_and_refusals",
        "nope\nbreak\nbreak 9999\nwhere\nlocals\nprint x\ninspect x\n"
        "help\ncontinue\n",
        "dbg> nope\n"
        "nope: unknown command (try 'help')\n"
        "dbg> break\n"
        "break: usage: break <line> | <path>:<line>\n"
        "dbg> break 9999\n"
        "break: no code at or after that line\n"
        "dbg> where\n"
        "where: not stopped\n"
        "dbg> locals\n"
        "locals: not stopped\n"
        "dbg> print x\n"
        "print: not stopped\n"
        "dbg> inspect x\n"
        "inspect: not stopped\n"
        "dbg> help\n"
        + DEBUG_REPL_HELP
        + "dbg> continue\n"
        "count=41\n"
        "41\n",
        41,
    )

    # 4. EOF at the first prompt is a quit, so the program never runs at all —
    #    one prompt, nothing else, and a nonzero status.
    arm("debug_repl_eof_is_a_quit", "", "dbg> \n", 1,
        "the program did not finish")

    # 5. EVERY RENDERING BRANCH, in one frame: the five readable kinds, a
    #    compound one, an unreached binding, a compiler temporary, the escape
    #    table (including a non-ASCII byte, which is shown as its BYTES rather
    #    than re-encoded), the truncation suffix, both `locals` forms and the
    #    one-letter aliases. Without this row all of them ship unexecuted.
    arm(
        "debug_repl_renders_every_local_shape",
        f"b {sbrk}\nc\nlocals\nlocals 0\nlocals zz\np text\np big\n"
        "p node\np xs\np later\nnope\nq\n",
        f"dbg> b {sbrk}\n"
        f"breakpoint at line {sbrk} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {shapes}:{sbrk}:{scol}, breakpoint, 2 frame(s)\n"
        "dbg> locals\n"
        "frame 1 of 2, 11 slot(s)\n"
        "  n = 7\n"
        "  f = 0.5\n"
        "  flag = True\n"
        '  text = "a\\"b\\\\c\\nd\\te\\xc3\\xa4"\n'
        "  xs = <kind 4>\n"
        "  node = None\n"
        "  <slot 6> = 7\n"
        "  ranged = True\n"
        + big_line
        + "  i = 60\n"
        "  later = <unset>\n"
        # The OUTER frame, reached by index: `main` is a bare `return show(7)`
        # and owns no slots, which is itself the answer.
        "dbg> locals 0\n"
        "frame 0 of 2, 0 slot(s)\n"
        "dbg> locals zz\n"
        "locals: no frame 'zz'\n"
        "dbg> p text\n"
        '  text = "a\\"b\\\\c\\nd\\te\\xc3\\xa4"\n'
        "dbg> p big\n"
        + big_line
        + "dbg> p node\n"
        "  node = None\n"
        "dbg> p xs\n"
        "  xs = <kind 4>\n"
        "dbg> p later\n"
        "  later = <unset>\n"
        "dbg> nope\n"
        "nope: unknown command (try 'help')\n"
        "dbg> q\n",
        1,
        "the program did not finish",
        program=shapes,
    )

    # 6. THE STEP LADDER (D2 slice 2), and EVERY RUNG DISCRIMINATES — which is
    #    the whole design of this row and was learned by teeth-checking a first
    #    version that did not. Three verbs whose rows differ only by an
    #    enumerator is exactly the shape a crossed wire hides in, so each
    #    command below is issued at a statement where the three kinds land in
    #    three DIFFERENT places:
    #      `next` at the first call  -> the second call (an INTO would enter
    #                                   `add`; an OUT would end the program),
    #      `step` at the second call -> inside `add` (an OVER would reach
    #                                   `print`; an OUT would end the program),
    #      `finish` inside `add`     -> `print` in the caller (an OVER or an
    #                                   INTO would reach `return s`).
    #    The last `finish` is the honest edge D0 measured: issued at the entry
    #    depth there is no shallower frame to land in, so the step never
    #    completes and the PROGRAM RUNS TO ITS END — which the driver notices
    #    through debuggee_alive and exits 0 on, rather than hanging at a prompt.
    arm(
        "debug_repl_step_verbs_walk_the_program",
        f"break {call1_ln}\ncontinue\nnext\nstep\nfinish\nfinish\n",
        f"dbg> break {call1_ln}\n"
        f"breakpoint at line {call1_ln} (1 set)\n"
        "dbg> continue\n"
        + step_stop((call1_ln, call1_col), "breakpoint", 1)
        + "dbg> next\n"
        + step_stop((call2_ln, call2_col), "step", 1)
        + "dbg> step\n"
        + step_stop((body_ln, body_col), "step", 2)
        + "dbg> finish\n"
        + step_stop((print_ln, print_col), "step", 1)
        + "dbg> finish\n"
        "6\n"
        "6\n",
        6,
        program=steps,
    )

    # 7. THE THREE REFUSALS AND THE COINCIDENT STOP, plus the short aliases.
    #    At the PRE-RUN prompt nothing is stopped, so a step has nowhere to
    #    start from and each verb says so BY ITS OWN NAME — and the prompt
    #    stays up, which is the whole reason a refusal latches nothing.
    #    Then, with breakpoints on both of `add`'s statements: `s` steps from
    #    the first onto the second, which a breakpoint also wants — one stop,
    #    and it is reported as a BREAKPOINT, because that is the thing the user
    #    asked for by name. The closing `n` shows the other half of the same
    #    rule: a breakpoint interrupts a step-over that wanted a shallower
    #    statement, and the stop is again the breakpoint's.
    arm(
        "debug_repl_a_breakpoint_outranks_a_coincident_step",
        f"step\nnext\nfinish\nbreak {body_ln}\nbreak {ret_ln}\ncontinue\n"
        "s\nfin\nn\nq\n",
        "dbg> step\n"
        "step: not stopped\n"
        "dbg> next\n"
        "next: not stopped\n"
        "dbg> finish\n"
        "finish: not stopped\n"
        f"dbg> break {body_ln}\n"
        f"breakpoint at line {body_ln} (1 set)\n"
        f"dbg> break {ret_ln}\n"
        f"breakpoint at line {ret_ln} (2 set)\n"
        "dbg> continue\n"
        + step_stop((body_ln, body_col), "breakpoint", 2)
        + "dbg> s\n"
        + step_stop((ret_ln, ret_col), "breakpoint", 2)
        + "dbg> fin\n"
        + step_stop((call2_ln, call2_col), "step", 1)
        + "dbg> n\n"
        + step_stop((body_ln, body_col), "breakpoint", 2)
        + "dbg> q\n",
        1,
        "the program did not finish",
        program=steps,
    )

    # 8. THE FRAME VERBS (D2 slice 3), over a stack whose three frames differ in
    #    BOTH name and line — which is the whole design of this row. A backtrace
    #    printed over frames sharing either would pass with the name and
    #    position accessors crossed, or with every row reading the innermost
    #    frame; here each of those is a different transcript. Three further
    #    things are pinned because only a stack this shape can:
    #      * the OUTER frames are reported at their CALL (lines 13 and 18), not
    #        at the statement after it (14 and 19) — which is a different LINE
    #        only because each caller has a tail;
    #      * the innermost `bt` row's position is EXACTLY what `where` prints,
    #        which it must be — both are velo_chunk_position over the same
    #        frame — and the two lines sit next to each other here so a
    #        divergence is visible rather than argued;
    #      * `frame <n>` MOVES what `locals` and `print` read: `print j` answers
    #        from `middle` and `print z` (an `inner` local) is then a MISS,
    #        which no selection-free reading of the same transcript produces.
    arm(
        "debug_repl_bt_names_every_frame",
        f"break {fr_stop[0]}\ncontinue\nbt\nwhere\nframe 1\nbt\nlocals\n"
        "print j\nprint z\nframe\nframe 0\nlocals\nframe 9\nframe zz\nbt\n"
        "continue\n",
        f"dbg> break {fr_stop[0]}\n"
        f"breakpoint at line {fr_stop[0]} (1 set)\n"
        "dbg> continue\n"
        f"stopped: task 1 at {frames}:{fr_stop[0]}:{fr_stop[1]}, breakpoint,"
        " 3 frame(s)\n"
        "dbg> bt\n"
        + frame_row("  ", 0, "main", fr_call_middle)
        + frame_row("  ", 1, "middle", fr_call_inner)
        + frame_row("* ", 2, "inner", fr_stop)
        + "dbg> where\n"
        f"stopped: task 1 at {frames}:{fr_stop[0]}:{fr_stop[1]}, breakpoint,"
        " 3 frame(s)\n"
        "dbg> frame 1\n"
        + frame_row("* ", 1, "middle", fr_call_inner)
        + "dbg> bt\n"
        + frame_row("  ", 0, "main", fr_call_middle)
        + frame_row("* ", 1, "middle", fr_call_inner)
        + frame_row("  ", 2, "inner", fr_stop)
        + "dbg> locals\n"
        "frame 1 of 3, 2 slot(s)\n"
        "  j = 3\n"
        # `y` is the slot this very call will write, so it is correctly still
        # UNBOUND while the debugger is stopped inside `inner`.
        "  y = <unset>\n"
        "dbg> print j\n"
        "  j = 3\n"
        "dbg> print z\n"
        "print: no local named 'z' in frame 1\n"
        "dbg> frame\n"
        + frame_row("* ", 1, "middle", fr_call_inner)
        + "dbg> frame 0\n"
        + frame_row("* ", 0, "main", fr_call_middle)
        + "dbg> locals\n"
        "frame 0 of 3, 1 slot(s)\n"
        "  x = <unset>\n"
        "dbg> frame 9\n"
        "frame: no frame '9'\n"
        "dbg> frame zz\n"
        "frame: no frame 'zz'\n"
        "dbg> bt\n"
        + frame_row("* ", 0, "main", fr_call_middle)
        + frame_row("  ", 1, "middle", fr_call_inner)
        + frame_row("  ", 2, "inner", fr_stop)
        + "dbg> continue\n"
        "10\n",
        10,
        program=frames,
    )

    # 9. A RESUME RESELECTS THE INNERMOST FRAME, which is gdb's rule and the
    #    reason the selection is cleared where the CONTINUE latch is set rather
    #    than by the driver. The walk selects the OUTERMOST frame, steps, and
    #    then asks twice: `bt`'s mark must have moved back to the innermost, and
    #    `locals` must report that frame — a selection that survived would say
    #    `frame 0 of 2` with `main`'s single slot instead.
    #
    #    It also pins the OTHER half of the position rule from the first row's:
    #    `middle` is the INNERMOST frame after the step, so it is positioned at
    #    its own pc (the statement after the call) where the same frame was
    #    positioned at the call a moment earlier. One accessor, both arms.
    #
    #    The three `not stopped` refusals lead, at the PRE-RUN prompt where a
    #    user meets them.
    arm(
        "debug_repl_a_resume_reselects_the_innermost_frame",
        f"bt\nframe\nframe 0\nbreak {fr_stop[0]}\ncontinue\nframe 0\nlocals\n"
        "step\nbt\nlocals\nq\n",
        "dbg> bt\n"
        "bt: not stopped\n"
        "dbg> frame\n"
        "frame: not stopped\n"
        "dbg> frame 0\n"
        "frame: not stopped\n"
        f"dbg> break {fr_stop[0]}\n"
        f"breakpoint at line {fr_stop[0]} (1 set)\n"
        "dbg> continue\n"
        f"stopped: task 1 at {frames}:{fr_stop[0]}:{fr_stop[1]}, breakpoint,"
        " 3 frame(s)\n"
        "dbg> frame 0\n"
        + frame_row("* ", 0, "main", fr_call_middle)
        + "dbg> locals\n"
        "frame 0 of 3, 1 slot(s)\n"
        "  x = <unset>\n"
        "dbg> step\n"
        f"stopped: task 1 at {frames}:{fr_after_inner[0]}:{fr_after_inner[1]},"
        " step, 2 frame(s)\n"
        "dbg> bt\n"
        + frame_row("  ", 0, "main", fr_call_middle)
        + frame_row("* ", 1, "middle", fr_after_inner)
        + "dbg> locals\n"
        "frame 1 of 2, 2 slot(s)\n"
        "  j = 3\n"
        "  y = 8\n"
        "dbg> q\n",
        1,
        "the program did not finish",
        program=frames,
    )

    # 9b. A tail loop's str parameter answers to its own name with the
    #     current round's value (the loop's local copy), not the parameter
    #     row the first round left behind.
    arm(
        "debug_repl_tail_loop_parameter",
        f"b {tl_brk}\nc\np acc\nq\n",
        f"dbg> b {tl_brk}\n"
        f"breakpoint at line {tl_brk} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {tail}:{tl_brk}:{tl_col}, breakpoint, "
        "2 frame(s)\n"
        "dbg> p acc\n"
        '  acc = "***"\n'
        "dbg> q\n",
        1,
        "the program did not finish",
        program=tail,
    )

    # 9c. A static method's frame is named as the source writes it, never by
    #     the task it was hoisted into.
    arm(
        "debug_repl_bt_names_static_method",
        f"b {st_brk}\nc\nbt\nc\n",
        f"dbg> b {st_brk}\n"
        f"breakpoint at line {st_brk} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {static}:{st_brk}:{st_col}, breakpoint, "
        "2 frame(s)\n"
        "dbg> bt\n"
        f"  #0 main at {static}:{st_call}:{st_call_col}\n"
        f"* #1 P.make at {static}:{st_brk}:{st_col}\n"
        "dbg> c\n"
        "4\n",
        4,
        program=static,
    )

    arm(
        "debug_repl_bt_names_static_worker",
        f"b {sa_brk}\nc\nbt\nq\n",
        f"dbg> b {sa_brk}\n"
        f"breakpoint at line {sa_brk} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {sacc}:{sa_brk}:{sa_col}, breakpoint, "
        "3 frame(s)\n"
        "dbg> bt\n"
        f"  #0 main at {sacc}:{sa_call}:5\n"
        f"  #1 Mark.marks at {sacc}:{sa_wrap}:{sa_wrap_col}\n"
        f"* #2 Mark.marks at {sacc}:{sa_brk}:{sa_col}\n"
        "dbg> q\n",
        1,
        "the program did not finish",
        program=sacc,
    )

    arm(
        "debug_repl_bt_names_accumulator_worker",
        f"b {ta_brk}\nc\nbt\nq\n",
        f"dbg> b {ta_brk}\n"
        f"breakpoint at line {ta_brk} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {tail_acc}:{ta_brk}:{ta_col}, breakpoint, "
        "3 frame(s)\n"
        "dbg> bt\n"
        f"  #0 main at {tail_acc}:{ta_call}:5\n"
        f"  #1 build at {tail_acc}:{ta_sig}:{ta_sig_col}\n"
        f"* #2 build at {tail_acc}:{ta_brk}:{ta_col}\n"
        "dbg> q\n",
        1,
        "the program did not finish",
        program=tail_acc,
    )

    # A step into the rewritten task lands on its first source statement:
    # the carried-parameter copy the rewrite binds is no line the source shows.
    arm(
        "debug_repl_step_skips_carried_param_copy",
        f"b {ta_call}\nc\nstep\nstep\nq\n",
        f"dbg> b {ta_call}\n"
        f"breakpoint at line {ta_call} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {tail_acc}:{ta_call}:5, breakpoint, "
        "1 frame(s)\n"
        "dbg> step\n"
        f"stopped: task 1 at {tail_acc}:{ta_sig}:{ta_sig_col}, step, "
        "2 frame(s)\n"
        "dbg> step\n"
        f"stopped: task 1 at {tail_acc}:{ta_if}:5, step, 3 frame(s)\n"
        "dbg> q\n",
        1,
        "the program did not finish",
        program=tail_acc,
    )

    # A parameter carried in the tail loop's copy answers to its source name
    # with the value of the CURRENT round (three rounds trim "abcdef" to "def").
    arm(
        "debug_repl_tail_carried_parameter_reads_the_copy",
        f"b {ts_brk}\nc\np s\np n\nq\n",
        f"dbg> b {ts_brk}\n"
        f"breakpoint at line {ts_brk} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {tail_str}:{ts_brk}:{ts_col}, breakpoint, "
        "2 frame(s)\n"
        "dbg> p s\n"
        '  s = "def"\n'
        "dbg> p n\n"
        "  n = 0\n"
        "dbg> q\n",
        1,
        "the program did not finish",
        program=tail_str,
    )

    arm(
        "debug_repl_accumulator_worker_hides_minted_names",
        f"b {ta_brk}\nc\nlocals\np build___I___pre\nq\n",
        f"dbg> b {ta_brk}\n"
        f"breakpoint at line {ta_brk} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {tail_acc}:{ta_brk}:{ta_col}, breakpoint, "
        "3 frame(s)\n"
        "dbg> locals\n"
        "frame 2 of 3, 5 slot(s)\n"
        '  <slot 0> = ""\n'
        "  n = 0\n"
        '  <slot 2> = ""\n'
        '  <slot 3> = "xx"\n'
        "  <slot 4> = 0\n"
        "dbg> p build___I___pre\n"
        "print: no local named 'build___I___pre' in frame 2\n"
        "dbg> q\n",
        1,
        "the program did not finish",
        program=tail_acc,
    )

    # 10. `inspect` (D2 slice 4, DEC-D2-STATS (a)): the five columns over a
    #     base array, a TRANSPOSE of it, and a COLUMN of that transpose.
    #
    #     THE COLUMN IS THE PIN. `flipped` reports the base's numbers because a
    #     transpose is a permutation of the same elements and four of the five
    #     columns do not depend on order — so on its own it proves only that
    #     the walk is total, and a flat scan passes it. `col` is `{3, 6, 9}`: a
    #     flat read from its own offset would report `{3, 4, 5}` and one from
    #     the block's base `{1, 2, 3}`, both of which differ here in `mean` and
    #     `max`. Crossing min/max, zeroing the accumulator, or dropping the NaN
    #     exclusion each move a number on this row too.
    #
    #     `f` carries a NaN among finite values (excluded from the range and
    #     the mean, COUNTED beside them), `void` is all NaN (so there is no
    #     element to answer about and all three report `nan`), and `half` /
    #     `brain` are the two narrow float formats, whose elements are widened
    #     by the same accessor family the VM reads them with. `wide` holds an
    #     INFINITY (1e40 overflows binary32) and is the pin for the clause that
    #     says an Inf is NOT excluded: it is an ordering extreme, so it is the
    #     max and it carries the mean, and it is not counted as a NaN.
    arm(
        "debug_repl_inspect_reduces_an_array_and_its_views",
        f"break {tbrk}\nc\ni t\ni flipped\ni col\ni f\ni void\ni half\n"
        "i brain\ni wide\nc\n",
        f"dbg> break {tbrk}\n"
        f"breakpoint at line {tbrk} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {tensor}:{tbrk}:{tcol}, breakpoint, 1 frame(s)\n"
        "dbg> i t\n"
        + stats_rows("t", "I32", "[3, 3]", 9, 1, 9, 5, 0)
        + "dbg> i flipped\n"
        + stats_rows("flipped", "I32", "[3, 3]", 9, 1, 9, 5, 0)
        + "dbg> i col\n"
        + stats_rows("col", "I32", "[1, 3]", 3, 3, 9, 6, 0)
        + "dbg> i f\n"
        + stats_rows("f", "F32", "[4]", 4, -2.5, 4, 1, 1)
        + "dbg> i void\n"
        + stats_rows("void", "F32", "[2]", 2, "nan", "nan", "nan", 2)
        + "dbg> i half\n"
        + stats_rows("half", "F16", "[2]", 2, 0.5, 2.5, 1.5, 0)
        + "dbg> i brain\n"
        + stats_rows("brain", "BF16", "[2]", 2, 0.5, 2.5, 1.5, 0)
        + "dbg> i wide\n"
        + stats_rows("wide", "F32", "[3]", 3, -2, "inf", "inf", 0)
        + "dbg> c\n"
        "7\n"
        "7\n",
        7,
        program=tensor,
    )

    # 11. Every way `inspect` says no at a stop (the not-stopped arm is in case
    #     3, at the pre-run prompt where a user actually meets it). The order of
    #     the middle two is the point: `later` is BOTH unbound and not an Array
    #     (an unreached slot reads as None), and the more informative of the two
    #     true answers is the one a user gets.
    arm(
        "debug_repl_inspect_refusals",
        f"break {tbrk}\nc\ninspect n\ninspect later\ninspect nope\ninspect\n"
        "c\n",
        f"dbg> break {tbrk}\n"
        f"breakpoint at line {tbrk} (1 set)\n"
        "dbg> c\n"
        f"stopped: task 1 at {tensor}:{tbrk}:{tcol}, breakpoint, 1 frame(s)\n"
        "dbg> inspect n\n"
        "inspect: 'n' is not an Array or Tensor\n"
        "dbg> inspect later\n"
        "inspect: 'later' is not bound yet\n"
        "dbg> inspect nope\n"
        "inspect: no local named 'nope' in frame 0\n"
        "dbg> inspect\n"
        "inspect: usage: inspect <name>\n"
        "dbg> c\n"
        "7\n"
        "7\n",
        7,
        program=tensor,
    )

    # 12. THE SKIP PIN, and the whole point of the slice: a `target` makes a
    #     breakpoint that WOULD have stopped the entry task stop nothing.
    #     `@stop-two` is reached on every run — case 13 stops there with the
    #     default target — so its absence here is a FILTER, not an arrival that
    #     never happened. The listing above it is what makes the id typeable,
    #     and it is also the S2 deviation-10 rung: three rows whose id AND state
    #     differ, so a column that read the wrong index shows.
    arm(
        "debug_repl_target_picks_one_task",
        f"break {tk_one[0]}\nbreak {tk_two[0]}\ncontinue\ntasks\ntarget 2\n"
        "continue\n",
        f"dbg> break {tk_one[0]}\n"
        f"breakpoint at line {tk_one[0]} (1 set)\n"
        f"dbg> break {tk_two[0]}\n"
        f"breakpoint at line {tk_two[0]} (2 set)\n"
        "dbg> continue\n"
        + tasks_stop(tk_one)
        + "dbg> tasks\n"
        + tk_listing
        + "dbg> target 2\n"
        "stop targets: task 2\n"
        "dbg> continue\n"
        "13\n"
        "13\n",
        13,
        program=tasks,
    )

    # 13. The target set READ BACK and RESET. `target default` restoring the
    #     entry task is what makes the stop at `@stop-two` happen here and not
    #     in case 12 — the pair is the discrimination, and a `targets_default`
    #     that latched nothing would leave case 12's own answer in place. The
    #     refusals lead: `tasks` before the program has a scheduler at all (the
    #     `arm` hook runs before one exists), a non-numeric argument, and id 0 —
    #     which is what every UNREGISTERED task reads, so installing it would
    #     target all of them at once.
    arm(
        "debug_repl_target_reports_and_resets",
        "tasks\ntarget\ntarget zz\ntarget 0\n"
        f"break {tk_one[0]}\nbreak {tk_two[0]}\ncontinue\ntarget 2\ntarget\n"
        "target default\ncontinue\ncontinue\n",
        "dbg> tasks\n"
        "tasks: the program has not started\n"
        "dbg> target\n"
        "stop targets: the entry task (default)\n"
        "dbg> target zz\n"
        "target: usage: target <id> | target default\n"
        "dbg> target 0\n"
        "target: 0 is not a task id\n"
        f"dbg> break {tk_one[0]}\n"
        f"breakpoint at line {tk_one[0]} (1 set)\n"
        f"dbg> break {tk_two[0]}\n"
        f"breakpoint at line {tk_two[0]} (2 set)\n"
        "dbg> continue\n"
        + tasks_stop(tk_one)
        + "dbg> target 2\n"
        "stop targets: task 2\n"
        "dbg> target\n"
        "stop targets: task 2\n"
        "dbg> target default\n"
        "stop targets: the entry task (default)\n"
        "dbg> continue\n"
        + tasks_stop(tk_two)
        + "dbg> continue\n"
        "13\n"
        "13\n",
        13,
        program=tasks,
    )

    # 14. A comprehension's binder is listed under its SOURCE name (gitea #640):
    #     `k`, not the parser's `k___C___<n>` rename. The row is byte-exact, so
    #     a leaked joint changes the transcript; `print k` finds the binder by
    #     the source name too.
    comp = "dbg_comp.velo"
    with open(os.path.join(tmpdir, comp), "w", encoding="utf-8") as f:
        f.write(DEBUG_REPL_COMP)
    clines = DEBUG_REPL_COMP.split("\n")
    cmark = next(i for i, ln in enumerate(clines) if "@break-here" in ln)
    cbrk = cmark + 1
    ccol = len(clines[cmark]) - len(clines[cmark].lstrip()) + 1
    arm(
        "debug_repl_comprehension_binder_source_name",
        f"break {cbrk}\ncontinue\nlocals\nprint k\ncontinue\n",
        f"dbg> break {cbrk}\n"
        f"breakpoint at line {cbrk} (1 set)\n"
        "dbg> continue\n"
        f"stopped: task 1 at {comp}:{cbrk}:{ccol}, breakpoint, 1 frame(s)\n"
        "dbg> locals\n"
        "frame 0 of 1, 4 slot(s)\n"
        "  <slot 0> = <kind 4>\n"
        "  k = 3\n"
        "  squares = <kind 4>\n"
        "  total = 9\n"
        "dbg> print k\n"
        "  k = 3\n"
        "dbg> continue\n"
        "9\n"
        "9\n",
        9,
        program=comp,
    )

    shutil.rmtree(tmpdir, ignore_errors=True)
    return 1 if failures else 0


DEBUG_SHELL_FIXTURE = (
    '"""A debuggee for the SHELL arm of the debug REPL.\n'
    "\n"
    '@author Velo"""\n'
    "\n"
    "task add(a: int, b: int) -> int:\n"
    '    """Sum two numbers."""\n'
    "    s: int = a + b\n"
    "    return s\n"
    "\n"
    "task main() -> int:\n"
    '    """Add, then report."""\n'
    "    n: int = add(2, 40)\n"
    '    print("n=" + str(n))  # @break-here\n'
    "    return n\n"
)

# The `dbg` foreground wait's programs (#1627): each says where it is, then
# sleeps past every guard, so only a Ctrl-C or the shell's exit ends it.
DEBUG_SHELL_PIECES = (
    '"""Talks twice, then sleeps."""\nimport time\n\n'
    "task main() -> int:\n"
    '    """Two pieces, then a long sleep."""\n'
    '    print("piece 1")\n'
    "    time.sleep(100ms)\n"
    '    print("piece 2")\n'
    "    time.sleep(300000ms)\n"
    '    print("woke")\n'
    "    return 0\n"
)

# Talks until its reader goes, and says nothing else.
DEBUG_SHELL_TICKS = (
    '"""Ticks until stopped."""\nimport time\n\n'
    "task main() -> int:\n"
    '    """A tick each 100 ms."""\n'
    "    while True:\n"
    '        print("tick")\n'
    "        time.sleep(100ms)\n"
    "    return 0\n"
)

# Says nothing at all: only the Ctrl-C ends it.
DEBUG_SHELL_SILENT = (
    '"""Sleeps, silent."""\nimport time\n\n'
    "task main() -> int:\n"
    '    """Sleeps."""\n'
    "    time.sleep(300000ms)\n"
    "    return 0\n"
)


def _debug_shell_session(binary_path, tmpdir, name, script, check):
    """Runs `script`, a list of (text to write, word to wait for, None, or a
    number of seconds that must pass first, whether to Ctrl-C the session's
    group after), each step waiting on its word: events, a sleep only as a
    lower bound; then `check(stdout, stderr)`, a list of
    errors. 1 for a failure, else 0."""
    err_file = tempfile.TemporaryFile(dir=tmpdir)
    proc = subprocess.Popen(
        [binary_path, "--shell", "--quiet"], cwd=tmpdir,
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=err_file, start_new_session=True,
    )
    errs = []
    seen = b""
    cap = 1 << 16

    def read_until(word, secs):
        """Reads into `seen` (its last `cap` bytes) until `word`, the EOF
        (None) or the clock; whether it got there."""
        nonlocal seen
        deadline = time.monotonic() + secs
        while (word is None or word.encode() not in seen) and \
                time.monotonic() < deadline:
            ready, _, _ = select.select([proc.stdout], [], [], 0.2)
            if ready:
                chunk = os.read(proc.stdout.fileno(), 4096)
                if not chunk:
                    return word is None
                seen = (seen + chunk)[-cap:]
        return word is not None and word.encode() in seen

    try:
        for text, word, interrupt in script:
            if text:
                proc.stdin.write(text.encode())
                proc.stdin.flush()
            if isinstance(word, (int, float)):
                # Only a lower bound on time: the step must come after it.
                read_until("\0", word)
            elif word is not None and not read_until(word, t(30)):
                errs.append(f"never saw {word!r}")
                break
            if interrupt:
                os.killpg(proc.pid, signal.SIGINT)
        proc.stdin.close()
        if not read_until(None, t(30)):
            errs.append(f"{timeout_note(30)}: the shell did not exit")
    except (BrokenPipeError, OSError) as exc:
        errs.append(f"the session died: {exc}")
    if proc.poll() is None:
        try:
            proc.wait(timeout=t(10))
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
    proc.stdout.close()
    err_file.seek(0)
    err_text = err_file.read(cap).decode("utf-8", "replace")
    err_file.close()
    out = seen.decode("utf-8", "replace")
    if proc.returncode != 0:
        errs.append(f"exit {proc.returncode} (want 0)")
    if "overran slice" in out + err_text:
        errs.append("a `dbg` line blocked a scheduler (watchdog)")
    errs += check(out, err_text)
    print(("✅" if not errs else "❌") + f" {name}")
    for e in errs:
        print(f"   -> {e}")
    if errs:
        print(f"   --- stdout ---\n{out.strip()[-600:]}")
        print(f"   --- stderr ---\n{err_text.strip()[-400:]}")
    return 1 if errs else 0


def _in_order(text, words):
    """An error naming the first of `words` not found after the one before
    it; none when all are there in order."""
    pos = 0
    for w in words:
        at = text.find(w, pos)
        if at < 0:
            return [f"missing (or out of order): {w!r}"]
        pos = at + len(w)
    return []


def _debug_shell_foreground_cases(binary_path, tmpdir):
    """`dbg continue` holds the line, gdb's way (#1627): its output streams
    while the program runs, a Ctrl-C ends the program with `$?` 130 and the
    session goes on; a line in the background takes no foreground Ctrl-C,
    and `exit` ends its program. The failures."""
    for name, text in (("pieces.velo", DEBUG_SHELL_PIECES),
                       ("ticks.velo", DEBUG_SHELL_TICKS),
                       ("silent.velo", DEBUG_SHELL_SILENT)):
        with open(os.path.join(tmpdir, name), "w", encoding="utf-8") as f:
            f.write(text)
    failures = 0

    # 8. Both pieces arrive while the program still runs (the line has not
    #    answered: no "finished", and the next line has not run), then the
    #    Ctrl-C ends it.
    failures += _debug_shell_session(
        binary_path, tmpdir,
        "debug_shell_continue_streams_and_a_ctrl_c_ends_the_program",
        [("dbg run pieces.velo\n", "dbg: debugging", False),
         ("dbg continue\necho next=$?\n", "piece 2", True),
         ("exit\n", None, False)],
        lambda out, err: _in_order(
            out, ["piece 1", "piece 2", "did not finish", "next=130"]))

    # 9. A `dbg continue &` takes no Ctrl-C meant for the foreground line,
    #    and `exit` while it runs ends its program before the shell goes.
    def background(out, err):
        errs = _in_order(out, ["piece 2", "fg=130", "Running",
                               "did not finish"])
        if "still running when the shell exited" in err:
            errs.append("exit left the background line's program running")
        return errs

    failures += _debug_shell_session(
        binary_path, tmpdir,
        "debug_shell_a_background_dbg_line_outlives_a_foreground_ctrl_c",
        [("dbg run pieces.velo\n", "dbg: debugging", False),
         ("dbg continue &\n", "piece 2", False),
         ("echo fg-start; sleep 30\n", "fg-start", True),
         ("echo fg=$?\njobs\n", "Running", False),
         ("dbg where\n", "dbg: busy", False),
         ("echo done\nexit\n", None, False)],
        background)

    # 10. A Ctrl-C long into a silent program, past the line's 5 s handshake
    #     bound, still ends it. The wait only makes sure the bound has passed:
    #     a later Ctrl-C proves the same.
    failures += _debug_shell_session(
        binary_path, tmpdir,
        "debug_shell_a_late_ctrl_c_ends_a_silent_program",
        [("dbg run silent.velo\n", "dbg: debugging", False),
         ("dbg continue\necho next=$?\n", t(6), True),
         ("exit\n", None, False)],
        lambda out, err: _in_order(out, ["did not finish", "next=130"]))

    # 11. A `dbg continue` whose reader goes ends its program, as a writer
    #     whose reader went ends: the line does not hold the pipeline.
    failures += _debug_shell_session(
        binary_path, tmpdir,
        "debug_shell_a_gone_reader_ends_the_program",
        [("dbg run ticks.velo\n", "dbg: debugging", False),
         ("dbg continue | head -n 1\necho pipe=$?\ndbg where\n",
          "dbg: no debuggee", False),
         ("exit\n", None, False)],
        lambda out, err: _in_order(out, ["tick", "pipe=0",
                                         "dbg: no debuggee"]))
    return failures


def run_debug_shell_tests(binary_path):
    """`dbg` as a SHELL command (D2 slice 6), in a `velo --shell` session.

    THE MATCHING IS ORDERED PATTERNS, NOT BYTES. The `velo --debug` arm is
    pinned byte-exactly; here the REPL prints a prompt per line and the task id
    a stop names is the registry slot the debuggee's task took, which the
    session's own tasks share. So each case asserts that its expected lines
    appear IN ORDER — which still catches a reply in the wrong order, a lost
    stop announcement or a missing verb answer.

    THE BYTES THEMSELVES ARE NOT UNPINNED: `modules/dbg/dbg.velo` is unchanged
    by this slice and run_debug_repl_tests diffs every one of them. What is new
    here is the DRIVER, and what these cases are about is the driver's
    contract — a session that survives between command lines, a `continue` that
    answers with the next stop, and a shutdown that winds the debuggee down
    instead of tearing an engine down under a paused task.

    POSIX-only: on Windows the arm answers with a refusal."""
    if common.TARGET_WINDOWS:
        print("\n🐚 Skipping debug-shell system tests on Windows "
              "(the arm answers with a refusal there).\n")
        return 0

    failures = 0
    print("\n🐞 Running 12 debug-shell system test cases.\n")
    binary_path = str(Path(binary_path).resolve())

    tmpdir = common.mkdtemp()
    prog = "dbg_shell.velo"
    with open(os.path.join(tmpdir, prog), "w", encoding="utf-8") as f:
        f.write(DEBUG_SHELL_FIXTURE)
    lines = DEBUG_SHELL_FIXTURE.split("\n")
    marker = next(i for i, ln in enumerate(lines) if "@break-here" in ln)
    brk = marker + 1
    col = len(lines[marker]) - len(lines[marker].lstrip()) + 1
    stop = (r"stopped: task \d+ at " + re.escape(f"{prog}:{brk}:{col}") +
            r", breakpoint, 1 frame\(s\)")

    # The warning velo_apps_debug_shell_join prints when it finds a debuggee
    # STILL RUNNING at process exit — i.e. one the shutdown path never wound
    # down. Two cases assert its ABSENCE; that is the whole disconnect pin.
    torn_down = "still running when the shell exited"
    # …and the POSITIVE half, printed by velo_apps_debug_shell_shutdown when it
    # actually had a live debuggee to end. Absence-only would also be satisfied
    # by a server that CRASHED on the way out, which is the failure the path
    # exists to prevent — so both halves are asserted.
    wound_down = "winding down the debuggee before the shell exits"

    def at_line(pat):
        """@p pat as a whole LINE, allowing the REPL's prompt in front of it.

        The REPL prints `velo> ` and then the line's output on the same line,
        so the first line of every reply carries the prompt and the rest do
        not. Anchoring without allowing for it matched nothing at
        all — and matching without anchoring at all would let a substring of a
        longer line pass, which is what run_shell_tests' own `shell_echo` row
        records paying for."""
        return r"^(?:velo> )*" + pat + r"$"

    def in_order(text, wanted):
        """The first pattern that does not appear after the previous one."""
        pos = 0
        for pat in wanted:
            m = re.compile(pat, re.MULTILINE).search(text, pos)
            if m is None:
                return pat
            pos = m.end()
        return None

    def arm(name, stdin_text, wanted, forbidden=(), want_err=None):
        nonlocal failures
        try:
            r = run_capped(
                [binary_path, "--shell", "--quiet"], input=stdin_text,
                cwd=tmpdir, timeout=t(30), **TEXT_UTF8,
            )
        except subprocess.TimeoutExpired:
            print(f"❌ {name} ({timeout_note(30)} — the shell did not exit)")
            failures += 1
            return
        errs = []
        if r.returncode != 0:
            errs.append(f"exit {r.returncode} (want 0)")
        missing = in_order(r.stdout, wanted)
        if missing is not None:
            errs.append(f"missing (or out of order): /{missing}/")
        for pat in forbidden:
            if re.search(pat, r.stdout + r.stderr, re.MULTILINE):
                errs.append(f"present but must not be: /{pat}/")
        if want_err is not None and want_err not in r.stderr:
            errs.append(f"stderr missing {want_err!r}")
        print(("✅" if not errs else "❌") + f" {name}")
        if errs:
            failures += 1
            for e in errs:
                print(f"   -> {e}")
            print(f"   --- stdout ---\n{r.stdout.strip()}")
            print(f"   --- stderr ---\n{r.stderr.strip()[-400:]}")

    # 1. The payoff: one session across SIX shell command lines. Each `dbg` is
    #    a fresh task, so everything remembered between them — the breakpoint,
    #    the stop, the frame — lives in the C session on the debuggee thread.
    arm(
        "debug_shell_session_walks_a_program",
        f"dbg run {prog}\ndbg break {brk}\ndbg continue\ndbg locals\n"
        "dbg bt\ndbg continue\ndbg\nexit\n",
        [
            at_line(r"dbg: debugging " + re.escape(prog) + r" — .*"),
            at_line(r"breakpoint at line %d \(1 set\)" % brk),
            # `continue` ANSWERS WITH THE NEXT STOP. An immediate empty reply
            # would leave this line to the following command, so this ordering
            # is what pins the deferred reply.
            at_line(stop),
            at_line(r"  n = 42"),
            at_line(r"\* #0 main at " + re.escape(f"{prog}:{brk}:{col}")),
            at_line(r"n=42"),
            at_line(r"dbg: the program finished"),
            at_line(r"dbg: no debuggee"),
        ],
        forbidden=[torn_down],
    )

    # 2. `quit` KILLS the debuggee (DEC-D2-ABANDON-POLICY (c)). The program's
    #    own output is what tells a kill from a resume — `n=42` is printed one
    #    statement AFTER the stop, so its absence is the evidence.
    arm(
        "debug_shell_quit_kills_the_debuggee",
        f"dbg run {prog}\ndbg break {brk}\ndbg continue\ndbg quit\nexit\n",
        [
            at_line(stop),
            at_line(r"dbg: session ended; the program did not finish"),
        ],
        forbidden=[at_line(r"n=42"), torn_down],
    )

    # 3. THE EOF PIN. No `exit`: the session ends at the closed stdin, and
    #    main.c winds the debuggee down BEFORE the process-global shutdown that
    #    would otherwise stop its engine mid-stop.
    arm(
        "debug_shell_eof_at_a_stop_winds_the_debuggee_down",
        f"dbg run {prog}\ndbg break {brk}\ndbg continue\n",
        [at_line(stop)],
        forbidden=[torn_down],
        want_err=wound_down,
    )

    # 4. Without a debuggee nothing is marshalled at all — the refusal is the
    #    DRIVER's, so `dbg.velo`'s own "run `velo --debug`" line (wrong advice
    #    at a shell prompt) stays unreachable from here.
    arm(
        "debug_shell_refuses_a_line_without_a_debuggee",
        "dbg where\nexit\n",
        [at_line(r"dbg: no debuggee — `dbg run <program\.velo>` first")],
        forbidden=[r"velo --debug"],
    )

    # 5. TWO RUNS IN ONE SHELL SESSION — the shape N13's own comment says S6
    #    reaches ("one session, several runs"), pinned at the DRIVER level
    #    where the unit case pins it at the field. The second run's task id has
    #    advanced, and `tasks` names the DEBUGGEE's scheduler: a stale locator
    #    would head the listing with an id belonging to the SHELL's own cluster
    #    and enumerate its tasks as though they were the program's.
    arm(
        "debug_shell_a_second_run_reuses_the_session",
        f"dbg run {prog}\ndbg break {brk}\ndbg continue\ndbg continue\n"
        f"dbg run {prog}\ndbg run {prog}\ndbg break {brk}\ndbg continue\n"
        "dbg tasks\ndbg quit\nexit\n",
        [
            at_line(stop),
            at_line(r"dbg: the program finished"),
            # The second run, and the refusal that a third `dbg run` gets while
            # it is live.
            at_line(r"dbg: debugging " + re.escape(prog) + r" — .*"),
            at_line(r"dbg: already debugging " + re.escape(prog) +
                    r" \(`dbg quit` first\)"),
            # The second run's stop.
            at_line(stop),
            # The listing's heading is the DEBUGGEE's scheduler, and the only
            # task on it is that stopped entry task. A stale locator (N13's
            # shape) would head it with an id from the SHELL's own cluster and
            # list the shell's tasks instead.
            at_line(r"scheduler \d+, 1 task\(s\)"),
            at_line(r"\s+\d+ future\s+stopped, target"),
            at_line(r"dbg: session ended; the program did not finish"),
        ],
        forbidden=[torn_down],
    )

    # 6. A COMPILE ERROR REACHES THE USER, and the case exists because the
    #    front end runs on the DEBUGGEE's thread (it must — see
    #    docs/debugger-repl.md §7 S6 deviation 5), which is exactly the move
    #    that could have left its diagnostics stranded in a buffer nobody
    #    drains. They ride out through the reap instead.
    with open(os.path.join(tmpdir, "dbg_bad.velo"), "w",
              encoding="utf-8") as f:
        f.write('"""A program that does not compile."""\n\n\n'
                "task main() -> int:\n"
                '    """Name nothing."""\n'
                "    return nope\n")
    arm(
        "debug_shell_a_compile_error_reaches_the_prompt",
        "dbg run dbg_bad.velo\ndbg where\nexit\n",
        [
            at_line(r".*dbg_bad\.velo:6:12: error: unbound name 'nope'"),
            at_line(r"dbg: no debuggee — `dbg run <program\.velo>` first"),
        ],
        forbidden=[torn_down],
    )

    # A comprehension the parallel rewrite would take (gitea #2041): under
    #    `dbg run` it is checked with the rewrite off, so `bt` from inside its
    #    element's callee shows the program as written, no chunk task frame.
    with open(os.path.join(tmpdir, "dbg_par.velo"), "w",
              encoding="utf-8") as f:
        f.write('"""A comprehension under the shell debugger."""\n\n\n'
                "task sq(i: int) -> int:\n"
                '    """Square."""\n'
                "    return i * i\n\n\n"
                "task main() -> int:\n"
                '    """Fill a List."""\n'
                "    squares = [sq(k) for k in range(4)]\n"
                "    return len(squares)\n")
    arm(
        "debug_shell_comprehension_shows_no_chunk_frame",
        "dbg run dbg_par.velo\ndbg break 6\ndbg continue\ndbg bt\nexit\n",
        [
            at_line(r"breakpoint at line 6 \(1 set\)"),
            r"#0 main at dbg_par\.velo:11:",
            r"#1 sq at dbg_par\.velo:6:",
        ],
        forbidden=[r"__par"],
    )

    failures += _debug_shell_foreground_cases(binary_path, tmpdir)

    # 7. THE STOP PIN: a session SIGTERM stops runs no `exit`, so main.c has
    #    to wind the debuggee down itself; without that it is torn down by the
    #    global shutdown while it sits at a breakpoint, which is
    #    docs/debugger-core.md §4.3's hazard.
    name = "debug_shell_a_stopped_session_winds_the_debuggee_down"
    proc = subprocess.Popen(
        [binary_path, "--shell", "--quiet"], cwd=tmpdir,
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    try:
        proc.stdin.write(
            (f"dbg run {prog}\ndbg break {brk}\ndbg continue\n").encode())
        proc.stdin.flush()
        # Wait for the stop to appear before the signal, so the session ends
        # with the debuggee PAUSED — which is the only interesting moment.
        stopped = re.compile(stop.encode())
        seen = b""
        deadline = time.monotonic() + t(20.0)
        while not stopped.search(seen) and time.monotonic() < deadline:
            ready, _, _ = select.select([proc.stdout], [], [], 0.2)
            if ready:
                chunk = os.read(proc.stdout.fileno(), 4096)
                if not chunk:
                    break
                seen += chunk
        if not stopped.search(seen):
            print(f"❌ {name} (the debuggee never reached its breakpoint)")
            failures += 1
            proc.kill()
            proc.communicate(timeout=t(20))
        else:
            proc.terminate()
            rest, err = proc.communicate(timeout=t(20))
            err_text = err.decode("utf-8", "replace")
            errs = []
            if proc.returncode != 143:
                errs.append(f"exit {proc.returncode} (want 143)")
            if torn_down in err_text:
                errs.append(f"present but must not be: /{torn_down}/")
            if wound_down not in err_text:
                errs.append(f"stderr missing {wound_down!r}")
            if errs:
                print(f"❌ {name}")
                for e in errs:
                    print(f"   -> {e}")
                print(f"   --- stderr ---\n{err_text.strip()[-400:]}")
                failures += 1
            else:
                print(f"✅ {name}")
    except subprocess.TimeoutExpired:
        print(f"❌ {name} ({timeout_note(20)}, the session did not stop)")
        failures += 1
        # KILL AND THEN REAP: a bare kill() leaves a zombie.
        proc.kill()
        try:
            proc.communicate(timeout=t(20))
        except subprocess.TimeoutExpired:
            pass
    except (BrokenPipeError, OSError) as exc:
        # The shell already exited before (or while) this wrote its script
        # -- e.g. `--shell` refused to start at all. Record it as an ordinary
        # failed row and let every test after this one still run.
        print(f"❌ {name} (broken pipe writing to the shell: {exc})")
        failures += 1
        if proc.poll() is None:
            proc.kill()
        try:
            proc.communicate(timeout=t(20))
        except subprocess.TimeoutExpired:
            pass
    finally:
        # The temp dir goes back whatever happened above, including an
        # exception this block did not name.
        shutil.rmtree(tmpdir, ignore_errors=True)
    return 1 if failures else 0
