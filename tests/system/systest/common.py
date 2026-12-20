# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Shared plumbing for the system-test groups (tests/system/run_tests.py).

Everything more than one group reads lives here: the UTF-8 child-decode
kwargs (TEXT_UTF8), the bounded output capture every capturing child goes
through (run_capped / OutputRunaway), the per-child memory cage (_caged / _mem_capped), the
fixture paths, the target/host knobs main() sets from the command line
(TARGET_WINDOWS, HOST_WINE, TIMEOUT_SCALE, RSS_CAGE), the timeout scaler t()
and the output matchers. The knobs are assigned AFTER import, so a group
module reads them as `common.NAME` (module attribute access), never through a
`from .common import NAME` copy taken before main() ran.
"""

import atexit
import locale
import os
import shutil
import sys
import subprocess
import re
import signal
import tempfile
import threading
import time
from pathlib import Path

PR_SET_PDEATHSIG = 1
_prctl = None
if sys.platform == "linux":
    import ctypes
    _prctl = ctypes.CDLL(None).prctl


# UTF-8 on every CHILD's output too, which is a separate decode from
# run_tests.py's own stream reconfigure. A velo program prints UTF-8 bytes, but
# `subprocess.run(text=True)` decodes them with the LOCALE codec — cp1252 on a
# Finnish Windows box — so `ä` came back as `Ã¤` and lang_example_char_result
# failed there while passing on Linux (issue #16). Fixing our own streams
# (run_tests.py) does not cover this; the two are independent. Spread into
# every capturing subprocess.run.
#
# backslashreplace, NOT replace: the codegen-parity suite compares the VM's
# stdout against the compiled program's byte-for-byte, and `replace` collapses
# every undecodable byte to the same U+FFFD — so two DIFFERENT bytes would
# compare equal and hide a real divergence. The language can emit such a byte
# today (chr(200) is a bare 0xC8, invalid UTF-8 standalone). backslashreplace
# is injective: distinct bytes stay distinct, and stay printable in a failure
# report.
TEXT_UTF8 = {"text": True, "encoding": "utf-8", "errors": "backslashreplace"}

# POSIX only: `resource` is not on Windows, and this runner runs there. Read by
# run_capped's process-group kill and file-size backstop, and by the memory
# cage below.
try:
    import resource as _resource
except ImportError:          # Windows
    _resource = None


# THE OUTPUT BOUND (gitea #656). Every child this runner CAPTURES goes through
# run_capped below, never `subprocess.run(capture_output=True)`.
#
# The memory cage further down bounds the CHILD; nothing bounded THIS process.
# `capture_output=True` reads a child's whole stdout and stderr into Python
# strings, so a row whose program prints in a loop grows the ctest process for
# as long as its timeout= lets it run. That is the class that took the session
# on 2026-10-16: tools/parity.sh's `native=$(./prog)` grew the SHELL to 12 GB
# and the kernel's global OOM killer took the terminal scope with it. No cage
# covers it -- a cgroup or an RLIMIT_AS bounds the child, RLIMIT_FSIZE bounds
# files, and a pipe into the harness is neither. The rule that fix wrote down:
# a harness that runs generated or broken programs bounds its OWN buffers.
#
# So the child writes to anonymous temp FILES on the scratch volume (never
# /tmp: a tmpfs is RAM, CLAUDE.md), a watchdog polls their sizes while it
# runs, and they are read back only when both are under the bound. Past it the
# child is killed and the row fails with OutputRunaway, named as such.
#
# 64 MB by default, deliberately generous for the reason CHILD_MEM_BYTES is:
# the bound stops a BUG from taking the box, it never polices a legitimate
# row (the largest legitimate capture in this suite is a few hundred KB).
# VELO_HARNESS_OUT_MB=<n> overrides it (a positive integer of MB).
OUT_BOUND_ENV = "VELO_HARNESS_OUT_MB"
OUT_BOUND_DEFAULT_MB = 64


def out_bound_bytes():
    """The capture bound in bytes, from VELO_HARNESS_OUT_MB (default 64 MB).
    A malformed value is FATAL to the run, never a silent fallback: an unset
    knob and a mistyped one must not read the same."""
    raw = os.environ.get(OUT_BOUND_ENV, "")
    if raw == "":
        return OUT_BOUND_DEFAULT_MB * 1024 * 1024
    if not raw.isdigit() or int(raw) == 0:
        print(f"{OUT_BOUND_ENV}={raw!r} must be a positive integer of MB")
        sys.exit(2)
    return int(raw) * 1024 * 1024


class OutputRunaway(subprocess.TimeoutExpired):
    """A captured child wrote more than the output bound to one stream and was
    killed. A SUBCLASS OF TimeoutExpired on purpose: every row already owns a
    `except subprocess.TimeoutExpired` arm that fails it and moves on, and a
    runaway is the same shape -- a child stopped from outside with no answer to
    compare. timeout_note() names it as a runaway rather than a timeout, and a
    site with no such arm is caught per GROUP (systest/retry.py), so a runaway
    never passes a row and never kills the runner."""

    def __init__(self, cmd, stream, bound):
        super().__init__(cmd, 0)
        self.stream = stream
        self.bound = bound

    def __str__(self):
        return runaway_note(self.cmd, self.stream, self.bound)


def runaway_note(cmd, stream, bound):
    """THE one spelling of the runaway failure, read by OutputRunaway.__str__,
    run_capped's own report line and timeout_note."""
    argv0 = cmd[0] if isinstance(cmd, (list, tuple)) and cmd else cmd
    return (f"OUTPUT RUNAWAY: {Path(str(argv0)).name} wrote more than "
            f"{bound} bytes to {stream}; killed, output left unread "
            f"({OUT_BOUND_ENV} bounds it)")


# The runaway the most recent run_capped raised, until timeout_note() reports
# it. One slot per thread: the codegen-parity group runs examples in a pool.
_tl = threading.local()


def _out_dir():
    """Where run_capped's temp files live: $VELO_SCRATCH, else the scratch
    root tools/scratch_root.sh names (a MIRROR of its default -- that file is
    the one copy of the rule), else /var/tmp -- a DISK, never a tmpfs.
    On Windows (the maintainer's MSVC ctest runs this runner) the platform
    temp dir. Memoized."""
    if _out_dir.path is None:
        if sys.platform.startswith("win"):
            _out_dir.path = tempfile.gettempdir()
        else:
            for cand in (os.environ.get("VELO_SCRATCH"),
                         "/var/tmp/velo-scratch", "/var/tmp"):
                if not cand:
                    continue
                try:
                    os.makedirs(cand, exist_ok=True)
                except OSError:
                    continue
                if os.access(cand, os.W_OK):
                    _out_dir.path = cand
                    break
            else:
                print("run_capped: no writable scratch dir "
                      "($VELO_SCRATCH, /var/tmp/velo-scratch, /var/tmp)")
                sys.exit(2)
    return _out_dir.path


_out_dir.path = None


# Every scratch directory a row makes lives under _out_dir() (a disk) and is
# removed when the runner exits, however it exits (an exception, a timeout, a
# SIGTERM from ctest): /tmp is tmpfs, and an 88 MB fixture left behind by
# every run piled up in RAM. A row still removes a big one itself as soon as
# it is done (rmtemp).
_made_dirs = set()


def mkdtemp(prefix="velo_systest_"):
    """tempfile.mkdtemp under the scratch volume, removed at exit."""
    d = tempfile.mkdtemp(prefix=prefix, dir=_out_dir())
    _made_dirs.add(d)
    return d


def rmtemp(path):
    """Remove a mkdtemp directory now."""
    _made_dirs.discard(path)
    shutil.rmtree(path, ignore_errors=True)


def _rm_made_dirs():
    for d in list(_made_dirs):
        rmtemp(d)


def _on_sigterm(signum, frame):
    sys.exit(128 + signum)


atexit.register(_rm_made_dirs)
if hasattr(signal, "SIGTERM"):
    try:
        signal.signal(signal.SIGTERM, _on_sigterm)
    except ValueError:
        pass  # imported off the main thread

# tempfile's own default (NamedTemporaryFile, TemporaryDirectory) follows.
tempfile.tempdir = _out_dir()


def _decode(data, encoding, errors):
    """subprocess.run(text=True)'s own decode, byte for byte: decode, then
    universal newlines (Popen._translate_newlines)."""
    data = data.decode(encoding, errors)
    return data.replace("\r\n", "\n").replace("\r", "\n")


def _kill_tree(proc):
    """Kill @p proc and, on POSIX, its whole process group (run_capped starts
    every child as a session leader), then reap it. Harmless on a child that
    already exited: its group may still hold an orphan, which is the point."""
    if _resource is not None:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            pass
    if proc.poll() is None:
        proc.kill()
    proc.wait()


def die_with_harness():
    """A preexec_fn for a child in a session of its own: nothing aimed at this
    runner's process group reaches it, so its parent's death has to, whatever
    ended the runner."""
    if _prctl is not None:
        _prctl(PR_SET_PDEATHSIG, int(signal.SIGKILL))


def _fsize_capped(inner, limit):
    """A preexec_fn setting RLIMIT_FSIZE to @p limit bytes, then running the
    caller's own @p inner (the memory cage's) if there is one."""
    def _cap():
        die_with_harness()
        _resource.setrlimit(_resource.RLIMIT_FSIZE, (limit, limit))
        if inner is not None:
            inner()
    return _cap


def _run_capped_once(args, *, input=None, timeout=None, out_bound=None,
                     **kwargs):
    """`subprocess.run(args, capture_output=True, ...)` with a bound on what
    is read back -- run_capped's single attempt (gitea #656; see the
    OUTPUT BOUND comment above). Same arguments and the same return value
    (a CompletedProcess with .stdout/.stderr as str under **TEXT_UTF8, bytes
    otherwise), the same TimeoutExpired on the clock (the child killed first,
    exactly as subprocess.run does), plus OutputRunaway when either stream
    passes @p out_bound bytes (default: out_bound_bytes()).

    Pass-through kwargs reach Popen unchanged (cwd, env, preexec_fn, stdin).
    stdout/stderr/capture_output are refused: this function owns them."""
    for k in ("stdout", "stderr", "capture_output", "check",
              "start_new_session"):
        if k in kwargs:
            raise TypeError(f"run_capped does not take {k}=")
    bound = out_bound if out_bound is not None else out_bound_bytes()
    text = bool(kwargs.pop("text", False))
    text = bool(kwargs.pop("universal_newlines", False)) or text
    encoding = kwargs.pop("encoding", None)
    errors = kwargs.pop("errors", None)
    if encoding is not None or errors is not None:
        text = True
    if text:
        encoding = encoding or locale.getpreferredencoding(False)
        errors = errors or "strict"
    _tl.runaway = None
    out_dir = _out_dir()
    files = []
    proc = None
    try:
        fo = tempfile.TemporaryFile(dir=out_dir, prefix="velo_systest_")
        files.append(fo)
        fe = tempfile.TemporaryFile(dir=out_dir, prefix="velo_systest_")
        files.append(fe)
        if input is not None:
            if "stdin" in kwargs:
                raise ValueError("stdin and input arguments may not both "
                                 "be used")
            fi = tempfile.TemporaryFile(dir=out_dir, prefix="velo_systest_")
            files.append(fi)
            if text:
                # Popen's text-mode stdin is a TextIOWrapper with the default
                # newline translation: '\n' becomes os.linesep on write.
                if os.linesep != "\n":
                    input = input.replace("\n", os.linesep)
                input = input.encode(encoding, errors)
            fi.write(input)
            fi.flush()
            fi.seek(0)
            kwargs["stdin"] = fi
        if _resource is not None:
            # POSIX: the child leads its own process group, so a kill reaches
            # every descendant (a wrapper script's grandchild, wine's emulated
            # process), and RLIMIT_FSIZE at twice the bound is the backstop
            # for anything that still outlives it. Pipes stopped such an
            # orphan for free (SIGPIPE once they closed); a file does not, so
            # without these an orphan writes into the unlinked temp file
            # unbounded (review-reproduced). The watchdog below stays the
            # primary check; the rlimit also caps its polling overshoot.
            kwargs["start_new_session"] = True
            kwargs["preexec_fn"] = _fsize_capped(kwargs.get("preexec_fn"),
                                                 2 * bound)
        proc = subprocess.Popen(args, stdout=fo, stderr=fe, **kwargs)
        deadline = None if timeout is None else time.monotonic() + timeout
        delay = 0.0005
        runaway = None
        while True:
            try:
                rc = proc.wait(timeout=delay)
                break
            except subprocess.TimeoutExpired:
                pass
            for stream, f in (("stdout", fo), ("stderr", fe)):
                if os.fstat(f.fileno()).st_size > bound:
                    runaway = stream
                    break
            if runaway is not None:
                break
            if deadline is not None and time.monotonic() >= deadline:
                _kill_tree(proc)
                raise subprocess.TimeoutExpired(args, timeout)
            delay = min(delay * 2, 0.05)
        if runaway is None:
            # A child can pass the bound and exit between two polls.
            for stream, f in (("stdout", fo), ("stderr", fe)):
                if os.fstat(f.fileno()).st_size > bound:
                    runaway = stream
                    break
        if runaway is not None:
            _kill_tree(proc)
            exc = OutputRunaway(args, runaway, bound)
            _tl.runaway = exc
            raise exc
        out = []
        for f in (fo, fe):
            f.seek(0)
            data = f.read()
            out.append(_decode(data, encoding, errors) if text else data)
        return subprocess.CompletedProcess(args, rc, out[0], out[1])
    finally:
        if proc is not None:
            _kill_tree(proc)
        for f in files:
            f.close()


# A WINE RUN THAT PRODUCED NOTHING (gitea #940). Under heavy host load a
# wine64 child has come back with exit 0 and empty stdout AND stderr (a whole
# gate's rows at ctest width 16 beside other lanes); the row's own checks then
# either failed with no reason or, for a row that asserts only an exit status,
# PASSED a run that never executed. Under --host-wine run_capped therefore
# runs such a child ONCE MORE and, if it is empty again, reports exit
# WINE_EMPTY_RC with the reason on stderr, so the row fails by name. A row
# whose program legitimately prints nothing says so with empty_ok=True (the
# census is in tests/system/README.md).
WINE_EMPTY_RC = 125
WINE_EMPTY_NOTE = ("run_capped: wine run exited 0 with no output, twice "
                   "(gitea #940); host starved or wine session lost")


def _is_empty_run(res):
    return res.returncode == 0 and not res.stdout and not res.stderr


def run_capped(args, *, input=None, timeout=None, out_bound=None,
               empty_ok=False, **kwargs):
    """_run_capped_once plus the wine empty-run guard above. @p empty_ok
    marks a row whose child legitimately exits 0 printing nothing."""
    res = _run_capped_once(args, input=input, timeout=timeout,
                           out_bound=out_bound, **kwargs)
    if not HOST_WINE or empty_ok or not _is_empty_run(res):
        return res
    census = os.environ.get("VELO_SYSTEST_EMPTY_CENSUS")
    if census:
        with open(census, "a") as f:
            f.write(" ".join(str(a) for a in args) + "\n")
        return res
    res = _run_capped_once(args, input=input, timeout=timeout,
                           out_bound=out_bound, **kwargs)
    if not _is_empty_run(res):
        return res
    note = WINE_EMPTY_NOTE
    if isinstance(res.stderr, bytes):
        note = note.encode()
    return subprocess.CompletedProcess(args, WINE_EMPTY_RC, res.stdout, note)


# THE PER-CHILD MEMORY CAGE for the codegen-parity harness.
#
# Every timeout= below bounds TIME, not MEMORY, and the failure that takes the
# box is an ALLOCATION runaway far too fast for a clock: measured 2026-08-14,
# an emitter bug reached 3.1 GB in 2.2 SECONDS and 13.3 GB before the kernel
# OOM-killed the session. The host has been OOM-killed three times this week.
# A generated program that loops on `append` is exactly what a MISCOMPILE
# looks like, which is the class this harness exists to find, so its children
# must be bounded.
#
# 2 GiB, deliberately generous — the cap stops a BUG from killing the machine,
# it does not police a budget, so it must never be what a legitimate program
# trips over first. (The whole examples/ corpus emits under 32 MB and runs
# under 64 MB; the measurement lives in tools/parity.sh.)
#
# APPLIED TO THE HOST COMPILER AND THE COMPILED PROGRAM ONLY, never to the
# `velo` binary this runner is given. That is not an oversight: the runner is
# also pointed at a one-line WINE WRAPPER (the CLAUDE.md recipe), and wine
# reserves large address ranges that an RLIMIT_AS would refuse. The velo
# binary's own emit runaway is bounded in the ladder by tools/perf_smoke.sh,
# which caps it directly.
#
# AND ON ONE CONFIGURATION IT CANNOT BE RLIMIT_AS AT ALL. Under
# -DVELO_TENSOR_ACCEL=ON velo_lang_rt links a threaded OpenBLAS, which reserves
# its buffer pool in an ELF CONSTRUCTOR, before `main`: MEASURED 2026-09-03 on
# the 32-thread box, a binary linking it needs more than 4 GiB of ADDRESS SPACE
# to start (ok at 6144 MB, fails at 4096) while its peak RSS is unchanged at
# ~85 MB. Every program this suite compiles links velo_lang_rt, so under the
# address-space cap they all died before `main` with "OpenBLAS error: Memory
# allocation still failed after 10 retries" and the parity rows read it as a
# fault. RLIMIT_DATA is not an escape either — measured, the same binary needs
# `ulimit -d` above 4 GiB, because the pool is private anonymous memory and
# Linux >= 4.7 counts exactly that against it.
#
# So on that build the cage becomes the CGROUP's MemoryMax, an RSS cap, at the
# same 2 GiB. WHICH BUILD THIS IS COMES FROM CMAKE (`--rss-cage=1`), never from
# sniffing the `--libs` list for a library name: the runner is also pointed at
# a wine wrapper and at hand-built trees, and a sniff would be a second, laxer
# copy of a fact the build already knows.
#
# POSIX only: `_resource` (imported above) is None on Windows.

CHILD_MEM_BYTES = 2 * 1024 * 1024 * 1024

# Set from `--rss-cage=1` in run_tests.py's __main__. Default False = "an
# ordinary build", the same posture as `--have-ffi`'s default: a hand-run of
# this script gets the behaviour the default build has.
RSS_CAGE = False

# The path of tools/macos_cage (`--footprint-cage=`), on a host with neither a
# cgroup nor an enforced RLIMIT_AS (macOS refuses it). It replaces both cages:
# the same 2 GiB, counted as the process group's physical footprint.
FOOTPRINT_CAGE = None

# The directory `velo --link-libs` names with -L ahead of -lssl (an OpenSSL
# off the compiler's own search path, Homebrew's on macOS); "" for none.
TLS_LIB_DIR = ""


def _rss_cage_available():
    """Is `systemd-run --user --scope` usable here? Probed by RUNNING one —
    `--user` needs a session bus, whose absence no PATH lookup would see.
    Memoized; the answer cannot change under a running process."""
    if _rss_cage_available.answer is None:
        _rss_cage_available.answer = False
        for extra in (["-p", "OOMPolicy=continue"], []):
            try:
                probe = run_capped(
                    ["systemd-run", "--user", "--scope", "--quiet",
                     "-p", "MemoryMax=64M"] + extra + ["--", "true"],
                    timeout=t(30))
            except (OSError, subprocess.SubprocessError):
                break
            if probe.returncode == 0:
                _rss_cage_available.answer = True
                _rss_cage_available.extra = extra
                break
    return _rss_cage_available.answer


_rss_cage_available.answer = None
_rss_cage_available.extra = []


def _caged(argv):
    """The argv to actually run, wrapped in a transient cgroup scope when this
    build needs an RSS cap rather than an address-space one. A plain list
    otherwise, so every other configuration is byte-for-byte unchanged.

    MemorySwapMax=0 and OOMPolicy=continue are the two properties
    tools/memcap.sh measured to be load-bearing: without the first the cgroup
    swaps and thrashes instead of killing, and without the second systemd tears
    the whole scope down at the first OOM event."""
    if FOOTPRINT_CAGE:
        # The clock stays the caller's (run_capped's timeout); this one only
        # outlasts it.
        return ([FOOTPRINT_CAGE, "-m", str(CHILD_MEM_BYTES >> 20),
                 "-t", "86400", "-s", "--"] + list(argv))
    if not (RSS_CAGE and _rss_cage_available()):
        return list(argv)
    return (["systemd-run", "--user", "--scope", "--quiet",
             "-p", f"MemoryMax={CHILD_MEM_BYTES}",
             "-p", "MemorySwapMax=0"]
            + _rss_cage_available.extra + ["--"] + list(argv))


def _mem_capped():
    """preexec_fn kwargs capping a child's address space, or {} where the
    platform has no RLIMIT_AS — or where this build needs the cgroup cage
    instead, which `_caged` puts around the argv rather than around the fork.
    preexec_fn's documented hazard is a fork from a multi-threaded parent (the
    codegen-parity group runs a pool): the callbacks only call setrlimit, and
    each row's own timeout bounds a hang."""
    if _resource is None or RSS_CAGE or FOOTPRINT_CAGE:
        return {}

    def _cap():
        _resource.setrlimit(_resource.RLIMIT_AS,
                            (CHILD_MEM_BYTES, CHILD_MEM_BYTES))
        _resource.setrlimit(_resource.RLIMIT_CORE, (0, 0))

    return {"preexec_fn": _cap}

# Setup paths relative to tests/system (this package's parent directory)
SYSTEM_TEST_DIR = Path(__file__).parent.parent
EXPECTED_DIR = SYSTEM_TEST_DIR / "expected"
SCRIPT_DIR = SYSTEM_TEST_DIR / "scripts"
# The shippable domain.velo showcase programs double as system-test fixtures, so
# a broken example or a silent language regression fails the build.
EXAMPLES_DIR = SYSTEM_TEST_DIR.parent.parent / "examples"

# The `--shell` server (AF_UNIX, multi-core fork) is POSIX-only; Windows has
# only the best-effort in-process REPL fallback, so the heuristic shell-command
# checks below are not meaningful there. The CLI/log and script cases stay
# platform-neutral and run everywhere.
#
# TARGET_WINDOWS is about the BINARY under test, not the machine running this
# script -- the two diverge under wine (a Linux HOST running a MinGW-built
# velo.exe): every decision below is about what the *compiled velo* refuses
# or cannot do on Windows (`--shell`'s AF_UNIX server, `--check`'s exec of a C
# compiler, `--dap`'s stdio transport, velo_ipc sockets, ...), which is a
# property of the TARGET, so it must hold under wine exactly as it holds on a
# real Windows box. Left at its `sys.platform` default (`--target=auto`, or no
# flag at all) it is simply the host's own platform, which is what every
# non-wine run -- including the maintainer's own hand runs -- has always
# meant. `--target=windows`/`--target=posix` overrides it explicitly; the
# wine gate (`tools/win_system_tests.sh`) always passes `--target=windows`.
# See gitea #244: without this, a wine run's HOST is Linux, so every one of
# these checks read the wrong platform, the POSIX-only rows all attempted to
# run against a binary that refuses them, and the resulting pile of artifact
# failures buried the one real Windows-only regression the maintainer's own
# Visual Studio ctest had already caught (the #108 `--check` row).
TARGET_WINDOWS = sys.platform.startswith("win")

# Set from `--host-wine` (the wine gate wrapper passes it): the runner is
# exercising a Windows-target BINARY through wine on a POSIX host, rather
# than on real Windows or under the maintainer's Visual Studio ctest. A small
# number of failures are artifacts of WINE ITSELF (msvcrt vs the real
# Windows CRT, a DLL wine does not ship, a behaviour wine emulates
# differently) rather than of velo, and get a narrow skip keyed on this flag
# -- never folded into TARGET_WINDOWS, which must keep meaning exactly "the
# binary is a Windows build" so a real Windows run takes the identical code
# path. Each such skip names its reason at the site; see CLAUDE.md's wine
# recipe for the list.
HOST_WINE = False

# Every `subprocess` timeout= in this runner goes through `t()` (gitea #247),
# scaled by this ONE knob. Set from `--timeout-scale=<f>` when given, else
# 4.0 under `--host-wine` and 1.0 otherwise -- see run_tests.py's __main__.
# Why 4x: MEASURED
# in the #242 slice's clone, `tools/win_system_tests.sh` failed 6/6 under
# `ctest -j16` beside `test_lang_codegen` (the ladder's own wall-clock floor)
# and passed standalone and at `-j8`; a wine process start plus a row's own
# work exceeds a 5s literal under exactly that contention, which is CLAUDE.md's
# "a ctest Timeout is a contention signal first" rule applied to this
# runner's own rows, not evidence any row got slower to actually run.
TIMEOUT_SCALE = 1.0


def box_clock_default():
    """This platform's `system` factor in tools/box_clocks.tsv ("1" if none).

    run_tests.py multiplies TIMEOUT_SCALE by it unless VELO_SYSTEM_TIMEOUT_SCALE
    is set; a wine run is a linux host's (docs/dev/verify-ladder.md, "Box
    clocks")."""
    plat = ("darwin" if sys.platform == "darwin" else
            "windows" if sys.platform.startswith("win") else
            "linux" if sys.platform.startswith("linux") else "")
    path = os.environ.get("VELO_BOX_CLOCKS") or os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools",
        "box_clocks.tsv")
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                cols = line.rstrip("\n").split("\t")
                if len(cols) >= 3 and cols[0] == plat:
                    return cols[2]
    except OSError:
        pass
    return "1"


# Whether CMake found CUDA (run_tests.py's --have-cuda, gitea #426): the
# CUDA example's lang row runs only without it (lang.py's NEEDS_NO_CUDA;
# tools/cuda_gate.sh runs it otherwise), its native parity only with it
# (codegen_parity.py's NATIVE_NEEDS_CUDA).
HAVE_CUDA = False

# Whether the built VM can call C (run_tests.py's --have-ffi). The velo shell
# reaches its host through @extern, so without libffi only the native shell
# runs: the shell groups' VM rows skip (shell.py's shell_backends).
HAVE_FFI = True

# Whether this harness runs on macOS, where the `gpu.metal` shim is the real
# one (src/velo/lib/metal.m): the Metal example's no-device rows skip there,
# since tools/metal_gate.sh runs it under the `gpu` resource lock.
HOST_MACOS = sys.platform == "darwin"

# Whether CMake found OpenCL (run_tests.py's --have-opencl, gitea #1698): the
# same split for the OpenCL example (lang.py's NEEDS_NO_OPENCL, codegen_
# parity.py's NATIVE_NEEDS_OPENCL; tools/opencl_gate.sh runs it otherwise).
HAVE_OPENCL = False

# The smoke tier (gitea #1951): None runs every row of a case table; a set
# runs only the rows of those names (run_tests.py sets it per group from
# tools/smoke_cases.tsv under VELO_TEST_SMOKE / --smoke).
SMOKE_CASES = None
# Set when a listed name is no row of the table its group runs: the group
# fails rather than run fewer rows than the list says.
SMOKE_MISSING = False


def smoke_rows(rows):
    """The rows of a case table (first field the row's name) the smoke tier
    runs: all of them outside it. A listed name no row carries is reported
    and fails the group (SMOKE_MISSING)."""
    global SMOKE_MISSING
    if SMOKE_CASES is None:
        return rows
    for name in sorted(SMOKE_CASES - {r[0] for r in rows}):
        print(f"❌ smoke: {name}: no row of this group's table")
        SMOKE_MISSING = True
    return [r for r in rows if r[0] in SMOKE_CASES]


def load_smoke_list(path):
    """{key: [case, ...]} from a smoke list (rows `<key> <case> <reason>`,
    `#` a comment); None when the file cannot be read."""
    try:
        with open(path, encoding="utf-8") as fh:
            lines = fh.read().splitlines()
    except OSError:
        return None
    rows = {}
    for line in lines:
        fields = line.split()
        if len(fields) < 2 or fields[0].startswith("#"):
            continue
        rows.setdefault(fields[0], []).append(fields[1])
    return rows

# Whether the ptrie node pool runs over the region heap (run_tests.py's
# --have-ptrie-heap; CMake VELO_PTRIE_HEAP). The malloc build (OFF) never reads
# VELO_PTRIE_RESERVE_GB, so the rows that expect its bad-value warning skip
# there. Absent => assume ON, the default.
HAVE_PTRIE_HEAP = True


def t(secs):
    """Scale a `subprocess` timeout= value by TIMEOUT_SCALE -- THE ONE PLACE
    every one of the runner's 43 timeout= sites reads the scale from. Call it
    at the site (`timeout=t(30)`), never hand-multiply, so a future
    `--timeout-scale` change (or a new site) cannot silently miss one. A wine
    run needs more slack than a native one for the SAME row: wine's own
    process-start cost is added on top of the row's real work, and under a
    loaded ladder (`ctest -j16` beside `test_lang_codegen`) that start cost
    itself grows with contention -- see TIMEOUT_SCALE's own comment for the
    measurement that set the default multiplier."""
    return secs * TIMEOUT_SCALE


def timeout_note(secs):
    """The matching failure-message fragment for a timeout= built as
    `t(secs)` -- keeps the reported wall-clock value and the reported scale
    in lockstep with what was actually passed to `subprocess`, and spells the
    row's failure as a named TIMEOUT rather than a bare 'timed out' that
    reads like an ordinary answer. Gitea #247: the caller adds whatever else
    it wants ("shell did not exit", "parity.sh timed out"); this is only the
    number."""
    if getattr(_tl, "runaway", None) is not None:
        # The arm that called this caught an OutputRunaway (a TimeoutExpired
        # subclass): name what actually happened, never a phantom timeout.
        note, _tl.runaway = str(_tl.runaway), None
        return note
    return f"TIMEOUT after {t(secs)}s (scale {TIMEOUT_SCALE}x)"


def normalize_output(output):
    """Remove timestamps and other non-deterministic parts from output."""
    # Remove timestamp: [YYYY-MM-DD HH:MM:SS]
    output = re.sub(r"\[\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\]", "[TIMESTAMP]", output)
    # Collapse the [path/file.c:123] source tag to just [file.c:LINE]: strip the
    # machine-specific __FILE__ prefix (absolute build path, '/' or '\' separators)
    # and the line number, so fixtures aren't tied to one checkout location or OS.
    output = re.sub(r"\[[^\]]*?([^\\/:\]]+\.c):\d+\]", r"[\1:LINE]", output)
    return output


def result_only(output):
    """Drop runtime log lines (`[YYYY-MM-DD HH:MM:SS] [LEVEL] …`) so a scheduler
    warning (e.g. a watchdog slice-overrun on a deep-recursion example) in the
    interpreter's stdout does not mask the scalar result. The compiled C runs
    with no scheduler, so it never emits these — comparing only the non-log
    lines keeps the codegen-parity oracle honest."""
    return "\n".join(
        line for line in output.splitlines()
        if not re.match(r"^\[\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\]", line)
    ).strip()


def find_missing_lines(actual, expected):
    """Return the expected lines that are absent from the actual output.

    We assert containment, not equality: every line in the expected fixture
    must appear somewhere in the output, but the output may carry additional
    log lines. This way new logging noise never breaks the fixtures.
    """
    actual_lines = {
        normalize_output(line.strip())
        for line in actual.splitlines()
        if line.strip()
    }
    missing = []
    for line in expected.splitlines():
        norm = normalize_output(line.strip())
        if norm and norm not in actual_lines:
            missing.append(norm)
    return missing


def missing_patterns(output, patterns):
    """Heuristic match: return the regexes that do NOT appear in output.

    Shell output (banner text, ps/proc column labels and spacing) is not yet
    final, so these tests deliberately assert on stable *tokens* via regex
    rather than comparing against a fixed expected file. A test passes when
    every required pattern is found somewhere in the output.
    """
    return [p for p in patterns if not re.search(p, output, re.MULTILINE)]


# The runaway printer the out_bound group runs as a REAL velo program: it
# prints until something outside stops it.
_RUNAWAY_VELO = '''"""Runaway printer (gitea #656): prints until something stops it."""


task main() -> int:
    """Never returns on its own."""
    while True:
        print("runaway runaway runaway runaway runaway runaway runaway")
    return 0
'''


def run_out_bound_tests(binary_path):
    """The output bound's own rows (gitea #656): run_capped must fail a
    runaway BY NAME and must not touch an ordinary capture. Each runaway row is
    a 2.4 MB printer against a 1 MB bound; the endless velo row proves the
    watchdog stops a child the clock never would (a 300 s timeout it must beat
    by far). A row passes only on the exact outcome it names."""
    global HOST_WINE
    failures = 0
    mb = 1024 * 1024
    py = sys.executable
    print("\n🧯 Running the output-bound (gitea #656) rows.\n")

    def verdict(name, ok, detail=""):
        nonlocal failures
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            if detail:
                print(f"   {detail}")

    def expect_runaway(name, argv, stream, **kw):
        t0 = time.monotonic()
        try:
            r = run_capped(argv, timeout=t(300), **TEXT_UTF8, **kw)
        except OutputRunaway as exc:
            took = time.monotonic() - t0
            note = timeout_note(300)
            verdict(name, exc.stream == stream
                    and str(exc).startswith("OUTPUT RUNAWAY:")
                    and note == str(exc) and took < t(60),
                    f"stream={exc.stream} took={took:.1f}s note={note!r}")
            return
        except subprocess.TimeoutExpired:
            verdict(name, False, "the CLOCK fired, not the output bound")
            return
        verdict(name, False, f"no runaway: rc={r.returncode} "
                f"stdout={len(r.stdout)} B stderr={len(r.stderr)} B")

    # 1. The env knob at 1 MB against a 2.4 MB stdout.
    saved = os.environ.get(OUT_BOUND_ENV)
    os.environ[OUT_BOUND_ENV] = "1"
    try:
        expect_runaway("out_bound_stdout_env_knob_1mb",
                       [py, "-c", "import sys; sys.stdout.write('x' * "
                        f"{int(2.4 * mb)})"], "stdout")
    finally:
        if saved is None:
            del os.environ[OUT_BOUND_ENV]
        else:
            os.environ[OUT_BOUND_ENV] = saved
    # 2. The same on stderr, through the explicit bound.
    expect_runaway("out_bound_stderr_1mb",
                   [py, "-c", "import sys; sys.stderr.write('x' * "
                    f"{int(2.4 * mb)})"], "stderr", out_bound=mb)
    # 3. Under the bound the capture is whole and exact, \r\n translated the
    # way subprocess.run(text=True) translates it.
    try:
        r = run_capped([py, "-c", "import sys; sys.stdout.buffer.write("
                        f"b'y' * {mb // 2} + b'\\r\\nz')"],
                       timeout=t(60), out_bound=mb, **TEXT_UTF8)
        verdict("out_bound_under_bound_reads_whole",
                r.returncode == 0 and r.stdout == "y" * (mb // 2) + "\nz",
                f"rc={r.returncode} len={len(r.stdout)}")
    except subprocess.TimeoutExpired as exc:
        verdict("out_bound_under_bound_reads_whole", False, str(exc))
    # 4. A real velo program printing forever. Not under wine, and only for
    # the fixture's PATH: it lives on the scratch volume, and an absolute
    # POSIX path is not reliably reachable from a wine process (CLAUDE.md's
    # relative-path rule). The kill itself is the process-group one.
    if HOST_WINE:
        print("⏭  out_bound_endless_velo_printer (skipped under wine: "
              "absolute POSIX fixture path)")
    else:
        src = tempfile.NamedTemporaryFile(
            mode="w", suffix=".velo", dir=_out_dir(), delete=False,
            encoding="utf-8")
        try:
            src.write(_RUNAWAY_VELO)
            src.close()
            expect_runaway("out_bound_endless_velo_printer",
                           [str(binary_path), "--quiet", src.name], "stdout",
                           out_bound=mb)
        finally:
            os.unlink(src.name)
    # 4b. The wine empty-run guard (gitea #940): a planted child that exits 0
    # printing nothing must FAIL under host-wine, run twice; a child that is
    # empty only the first time passes on the retry; empty_ok and a non-wine
    # host leave an empty run alone.
    saved_wine = HOST_WINE
    flag = Path(_out_dir()) / f"velo_wine_empty_{os.getpid()}"
    census_saved = os.environ.pop("VELO_SYSTEST_EMPTY_CENSUS", None)
    silent = [py, "-c", f"open({str(flag)!r}, 'a').write('x')"]
    flaky = [py, "-c",
             f"import os; f = {str(flag)!r}; first = not os.path.exists(f); "
             "open(f, 'a').write('x'); "
             "import sys; sys.stdout.write('' if first else 'ran')"]

    def runs():
        n = len(flag.read_text()) if flag.exists() else 0
        flag.unlink(missing_ok=True)
        return n

    try:
        HOST_WINE = True
        r = run_capped(silent, timeout=t(60), **TEXT_UTF8)
        n = runs()
        verdict("wine_empty_run_fails_after_one_retry",
                r.returncode == WINE_EMPTY_RC and "gitea #940" in r.stderr
                and n == 2, f"rc={r.returncode} runs={n} "
                f"stderr={r.stderr!r}")
        r = run_capped(flaky, timeout=t(60), **TEXT_UTF8)
        n = runs()
        verdict("wine_empty_first_run_passes_on_retry",
                r.returncode == 0 and r.stdout == "ran" and n == 2,
                f"rc={r.returncode} runs={n} out={r.stdout!r}")
        r = run_capped(silent, timeout=t(60), empty_ok=True, **TEXT_UTF8)
        n = runs()
        verdict("wine_empty_ok_row_runs_once", r.returncode == 0 and n == 1,
                f"rc={r.returncode} runs={n}")
        HOST_WINE = False
        r = run_capped(silent, timeout=t(60), **TEXT_UTF8)
        n = runs()
        verdict("wine_guard_off_without_host_wine",
                r.returncode == 0 and n == 1, f"rc={r.returncode} runs={n}")
    finally:
        HOST_WINE = saved_wine
        flag.unlink(missing_ok=True)
        if census_saved is not None:
            os.environ["VELO_SYSTEST_EMPTY_CENSUS"] = census_saved
    # 5. "Every capturing call goes through run_capped" is a claim this row
    # pins: a new `capture_output=True` in the runner fails it by file.
    here = Path(__file__).parent
    raw = [f"{p.name}:{n}" for p in sorted(here.glob("*.py"))
           + [here.parent / "run_tests.py"]
           for n, line in enumerate(p.read_text(encoding="utf-8")
                                    .splitlines(), 1)
           if "capture_output=True" in line and p.name != "common.py"]
    verdict("out_bound_no_raw_capture_output", not raw,
            f"subprocess.run(capture_output=True) bypasses run_capped: {raw}")
    print(f"\n📊 Output-bound Summary: {failures} failed.")
    return 1 if failures else 0
