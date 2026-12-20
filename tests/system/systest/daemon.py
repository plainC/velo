# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""`velo --serve` and `velo --attach` (docs/daemon-design.md, gitea #229).

Every daemon here runs under a throwaway XDG_RUNTIME_DIR, so none meets the
user's own. A run through the daemon must match a direct run (stdout, stderr,
status, argv, environment, stdin, cwd); the socket's directory, the socket and
the lock are the owner's alone; a stale socket is replaced and a planted path
refused; `veloattach`, the small client, runs what `--attach` runs and
speaks for the velo beside it only; a forwarded SIGINT, a client that dies
and a daemon that dies each end the run, as does a client that breaks the
protocol; the run takes the client's resource limits. The peer-uid refusal
needs a second uid, so no row here can reach it (the review accepted that: a
test hook for it would be a back door). On Windows the one row is the stated
fallback: `--attach` runs in the client's own process."""

import os
import shutil
import signal
import socket
import stat
import struct
import subprocess
import sys
import time

try:
    import resource
except ImportError:  # Windows: only the fallback row runs there
    resource = None

from . import common
from .common import SCRIPT_DIR, t

FIXTURES = ("daemon_echo", "daemon_fault", "daemon_hog", "stop_sleep")


def _env(rt, **extra):
    env = {k: v for k, v in os.environ.items()
           if k not in ("VELO_ATTACH", "VELO_SERVE")}
    env["XDG_RUNTIME_DIR"] = rt
    env.update(extra)
    return env


def _workdir():
    work = common.mkdtemp(prefix="velo_daemon_")
    for name in FIXTURES:
        shutil.copy(SCRIPT_DIR / (name + ".velo"), work)
    with open(os.path.join(work, "daemon_cwd.txt"), "w") as f:
        f.write("here\n")
    rt = os.path.join(work, "rt")
    os.mkdir(rt, 0o700)
    return work, rt


def _sock(rt):
    return os.path.join(rt, "velo", "daemon.sock")


def _sock_id(rt):
    try:
        st = os.lstat(_sock(rt))
    except FileNotFoundError:
        return None
    # An unlinked socket's inode number may come straight back to the new
    # one: the change time tells the two apart.
    return st.st_dev, st.st_ino, st.st_ctime_ns


def _serve(binary, work, rt):
    """Starts a daemon and waits for ITS socket (a stale one may be there
    first: the daemon renames its own into place); None if it never came."""
    stale = _sock_id(rt)
    proc = subprocess.Popen(
        [binary, "--serve"], cwd=work, env=_env(rt),
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE, preexec_fn=common.die_with_harness)
    limit = time.monotonic() + t(10.0)
    while _sock_id(rt) in (None, stale):
        if proc.poll() is not None or time.monotonic() > limit:
            _stop(proc)
            return None
        time.sleep(0.02)
    return proc


def _stop(proc, sig=signal.SIGTERM):
    """Stops a daemon; its stderr."""
    if proc.poll() is None:
        proc.send_signal(sig)
    try:
        _, err = proc.communicate(timeout=t(20.0))
    except subprocess.TimeoutExpired:
        proc.kill()
        _, err = proc.communicate()
    return (err or b"").decode("utf-8", "replace")


def _run(args, work, env, stdin_text=""):
    """(status, stdout, stderr); a status of None when the clock ran out (a
    `--serve` that should have refused and is serving instead)."""
    try:
        res = common.run_capped(args, input=stdin_text, cwd=work, env=env,
                                timeout=t(30.0), **common.TEXT_UTF8)
    except subprocess.TimeoutExpired:
        return None, "", "timed out"
    return res.returncode, res.stdout, res.stderr


def _parity(binary, work, rt, prog, stdin_text):
    """None when `--attach prog` matches `prog` run here."""
    env = _env(rt, VELO_DAEMON_PROBE="probe-value")
    direct = _run([binary, "--quiet", prog, "a", "b c"], work, env, stdin_text)
    attached = _run([binary, "--attach", "--quiet", prog, "a", "b c"], work,
                    env, stdin_text)
    if attached != direct:
        return f"direct {direct!r}\n   attached {attached!r}"
    return None


def _wait_ready(work, proc):
    ready = os.path.join(work, "stop.ready")
    limit = time.monotonic() + t(20.0)
    while not os.path.exists(ready):
        if proc.poll() is not None or time.monotonic() > limit:
            return False
        time.sleep(0.02)
    os.unlink(ready)
    return True


def _sigint_default():
    signal.signal(signal.SIGINT, signal.SIG_DFL)
    common.die_with_harness()


def _attach_sleeper(binary, work, rt, out):
    return subprocess.Popen(
        [binary, "--attach", "--quiet", "stop_sleep.velo"], cwd=work,
        env=_env(rt), stdin=subprocess.DEVNULL, stdout=out,
        stderr=subprocess.DEVNULL, preexec_fn=_sigint_default)


def _wait_text(path, want):
    limit = time.monotonic() + t(20.0)
    while time.monotonic() < limit:
        with open(path, encoding="utf-8") as f:
            if want in f.read():
                return True
        time.sleep(0.05)
    return False


def _row_modes(binary, work, rt):
    d = os.path.join(rt, "velo")
    modes = {name: stat.S_IMODE(os.lstat(os.path.join(d, name)).st_mode)
             for name in ("daemon.sock", "daemon.lock")}
    modes["dir"] = stat.S_IMODE(os.lstat(d).st_mode)
    if modes != {"daemon.sock": 0o600, "daemon.lock": 0o600, "dir": 0o700}:
        return f"modes {modes!r}"
    if not stat.S_ISSOCK(os.lstat(os.path.join(d, "daemon.sock")).st_mode):
        return "daemon.sock is not a socket"
    return None


def _row_echo(binary, work, rt):
    return _parity(binary, work, rt, "daemon_echo.velo", "line1\n")


def _row_fault(binary, work, rt):
    return _parity(binary, work, rt, "daemon_fault.velo", "")


def _row_env_attach(binary, work, rt):
    rc, out, _ = _run([binary, "--quiet", "daemon_echo.velo"], work,
                      _env(rt, VELO_ATTACH="1"), "x\n")
    want = _run([binary, "--quiet", "daemon_echo.velo"], work, _env(rt),
                "x\n")
    return None if (rc, out) == want[:2] else f"rc={rc} out={out!r}"


def _row_hash(binary, work, rt):
    """The request's hash settings reach the daemon's child, which draws its
    own key (docs/security-hashing.md): a seed gives the direct run's
    hashes, VELO_HASH its level, and two unseeded runs in two program
    processes (a VELO_ variable is part of the cache key) two keys."""
    prog = str(common.SYSTEM_TEST_DIR / "fixtures" / "hash_key.velo")
    base = {k: v for k, v in _env(rt).items()
            if k not in ("VELO_HASH", "VELO_HASH_SEED")}

    def out(args, **extra):
        rc, text, _ = _run([binary, *args, "--quiet", prog], work,
                           {**base, **extra})
        return text if rc == 0 else None

    seeded = out([], VELO_HASH_SEED="7")
    for label, got, want in (
            ("seed", out(["--attach"], VELO_HASH_SEED="7"), seeded),
            ("level", out(["--attach"], VELO_HASH_SEED="7", VELO_HASH="fast"),
             out([], VELO_HASH_SEED="7", VELO_HASH="fast"))):
        if got is None or got != want:
            return f"{label}: attached {got!r}, direct {want!r}"
    a = out(["--attach"], VELO_HASH="process", VELO_HASH_ROW="a")
    b = out(["--attach"], VELO_HASH="process", VELO_HASH_ROW="b")
    if a is None or a == b or a == seeded:
        return f"two unseeded attached runs: {a!r} {b!r}"
    return None


def _row_env_serve_ignored(binary, work, rt):
    rc, out, _ = _run([binary, "--quiet", "daemon_echo.velo"], work,
                      _env(rt, VELO_SERVE="1"), "x\n")
    return None if rc == 7 and "args" in out else f"rc={rc} out={out!r}"


def _row_usage(binary, work, rt):
    # A daemon that inherits VELO_ATTACH (a ladder's switch) still serves.
    rc, _, err = _run([binary, "--serve"], work, _env(rt, VELO_ATTACH="1"))
    if rc != 1 or "another daemon" not in err:
        return f"VELO_ATTACH=1 --serve: rc={rc} stderr={err!r}"
    for args, want in (([binary, "--serve"], "another daemon"),
                       ([binary, "--serve", "daemon_echo.velo"], "no program"),
                       ([binary, "--attach"], "needs a program")):
        rc, _, err = _run(args, work, _env(rt))
        if rc != 1 or want not in err:
            return f"{args[1:]}: rc={rc} stderr={err!r}"
    return None


def _row_mismatch(binary, work, rt):
    copy = os.path.join(work, "velo_copy")
    shutil.copy2(binary, copy)
    rc, _, err = _run([copy, "--attach", "daemon_fault.velo"], work, _env(rt))
    os.unlink(copy)
    if rc != 125 or "restart the daemon" not in err:
        return f"rc={rc} stderr={err!r}"
    return None


def _row_sigint(binary, work, rt):
    out_path = os.path.join(work, "sigint.out")
    with open(out_path, "wb") as out:
        proc = _attach_sleeper(binary, work, rt, out)
    try:
        if not _wait_ready(work, proc):
            return f"never ready (rc={proc.poll()})"
        proc.send_signal(signal.SIGINT)
        rc = proc.wait(timeout=t(20.0))
    except subprocess.TimeoutExpired:
        return "did not stop"
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    with open(out_path, encoding="utf-8") as f:
        text = f.read()
    return None if rc == 130 and text.strip() == "cleanup" else \
        f"rc={rc} stdout={text!r}"


def _row_client_dies(binary, work, rt):
    out_path = os.path.join(work, "client.out")
    with open(out_path, "wb") as out:
        proc = _attach_sleeper(binary, work, rt, out)
    if not _wait_ready(work, proc):
        proc.kill()
        proc.wait()
        return "never ready"
    proc.kill()
    proc.wait()
    # The daemon reads EOF and sends SIGTERM: the run's defer prints.
    return None if _wait_text(out_path, "cleanup") else \
        "the run outlived its client"


def _row_daemon_dies(binary, work, rt):
    """The daemon dies by SIGKILL with a run live: the client exits 125, and
    the run dies with it (PR_SET_PDEATHSIG, macOS's NOTE_EXIT watcher), which
    the closing of the run's stdout pipe shows. Then the stale socket: no
    daemon answers, and a new one replaces it."""
    daemon = _serve(binary, work, rt)
    if daemon is None:
        return "no second daemon"
    proc = subprocess.Popen(
        [binary, "--attach", "--quiet", "stop_sleep.velo"], cwd=work,
        env=_env(rt), stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, preexec_fn=common.die_with_harness)
    try:
        if not _wait_ready(work, proc):
            return "never ready"
        _stop(daemon, signal.SIGKILL)
        try:
            _, err = proc.communicate(timeout=t(20.0))
        except subprocess.TimeoutExpired:
            return "the run outlived the daemon (its stdout stayed open)"
        if proc.returncode != 125 or b"lost the daemon" not in err:
            return f"client rc={proc.returncode} stderr={err!r}"
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    if not os.path.exists(_sock(rt)):
        return "the killed daemon's socket is gone: no stale path to test"
    rc, _, err = _run([binary, "--attach", "daemon_fault.velo"], work,
                      _env(rt))
    if rc != 125 or "no daemon" not in err:
        return f"stale socket: rc={rc} stderr={err!r}"
    daemon = _serve(binary, work, rt)
    if daemon is None:
        return "no daemon over the stale socket"
    try:
        rc, _, _ = _run([binary, "--attach", "--quiet", "daemon_fault.velo"],
                        work, _env(rt))
    finally:
        _stop(daemon)
    return None if rc == 1 else f"after the restart: rc={rc}"


def _row_planted(binary, work, rt):
    """Each planted path is refused by the daemon and the client alike."""
    cases = []
    open_dir = os.path.join(work, "rt_open")
    os.makedirs(os.path.join(open_dir, "velo"))
    os.chmod(os.path.join(open_dir, "velo"), 0o755)
    cases.append((open_dir, "lets others in"))
    link_dir = os.path.join(work, "rt_link")
    os.mkdir(link_dir, 0o700)
    os.symlink(os.path.join(work, "rt_open", "velo"),
               os.path.join(link_dir, "velo"))
    cases.append((link_dir, "symlink"))
    file_dir = os.path.join(work, "rt_file")
    os.makedirs(os.path.join(file_dir, "velo"), 0o700)
    with open(os.path.join(file_dir, "velo", "daemon.sock"), "w") as f:
        f.write("planted\n")
    cases.append((file_dir, "not a socket"))
    for d, want in cases:
        rc, _, err = _run([binary, "--serve"], work, _env(d))
        if rc != 1 or want not in err:
            return f"--serve under {os.path.basename(d)}: rc={rc} {err!r}"
        rc, _, err = _run([binary, "--attach", "daemon_fault.velo"], work,
                          _env(d))
        if rc != 125:
            return f"--attach under {os.path.basename(d)}: rc={rc} {err!r}"
    return None


def _row_rlimit(binary, work, rt):
    """The run takes the client's limits: under RLIMIT_FSIZE of 2 bytes the
    sleeper's ready file is over the limit, direct or attached."""
    def small_files():
        common.die_with_harness()
        resource.setrlimit(resource.RLIMIT_FSIZE, (2, 2))

    got = []
    for args in (["--quiet"], ["--attach", "--quiet"]):
        try:
            res = subprocess.run([binary] + args + ["stop_sleep.velo"],
                                 cwd=work, env=_env(rt),
                                 stdin=subprocess.DEVNULL,
                                 stdout=subprocess.DEVNULL,
                                 stderr=subprocess.DEVNULL,
                                 preexec_fn=small_files, timeout=t(20.0))
        except subprocess.TimeoutExpired:
            return f"{args}: ran on past its RLIMIT_FSIZE"
        got.append(res.returncode)
    if os.path.exists(os.path.join(work, "stop.ready")):
        os.unlink(os.path.join(work, "stop.ready"))
    return None if got[0] == got[1] else f"direct rc={got[0]} attached " \
        f"rc={got[1]}"


def _row_stack_refused(binary, work, rt):
    """A client whose stack limit differs from the daemon's is refused, not
    run with the daemon's (glibc fixed thread stacks from it at start)."""
    soft, hard = resource.getrlimit(resource.RLIMIT_STACK)
    want = 1 << 20
    if hard != resource.RLIM_INFINITY and hard < want:
        return None  # nothing lower to ask for here

    def small_stack():
        common.die_with_harness()
        resource.setrlimit(resource.RLIMIT_STACK, (want, hard))

    if soft == want:
        return "the daemon already runs under a 1 MiB stack limit"
    try:
        res = common.run_capped([binary, "--attach", "daemon_fault.velo"],
                                cwd=work, env=_env(rt),
                                stdin=subprocess.DEVNULL,
                                preexec_fn=small_stack, timeout=t(20.0),
                                **common.TEXT_UTF8)
    except subprocess.TimeoutExpired:
        return "timed out"
    if res.returncode != 125 or "stack limit" not in res.stderr:
        return f"rc={res.returncode} stderr={res.stderr!r}"
    return None


def _msg(kind, body=b""):
    return struct.pack("<I", len(body)) + kind + body


def _recv_msg(sock):
    """One message as (type, body), or None at EOF."""
    head = b""
    while len(head) < 5:
        part = sock.recv(5 - len(head))
        if not part:
            return None
        head += part
    n = struct.unpack("<I", head[:4])[0]
    body = b""
    while len(body) < n:
        part = sock.recv(n - len(body))
        if not part:
            return None
        body += part
    return head[4:5], body


def _raw(rt):
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.settimeout(t(20.0))
    sock.connect(_sock(rt))
    return sock


def _run_body(argv):
    limits = b""
    for res in ("RLIMIT_AS", "RLIMIT_DATA", "RLIMIT_STACK", "RLIMIT_NOFILE",
                "RLIMIT_CPU", "RLIMIT_FSIZE", "RLIMIT_CORE"):
        soft, hard = resource.getrlimit(getattr(resource, res))
        limits += struct.pack("<QQ", soft & (2**64 - 1), hard & (2**64 - 1))
    env = [f"{k}={v}" for k, v in os.environ.items()]
    strings = b"".join(x.encode() + b"\0" for x in argv + env)
    return struct.pack("<III", len(argv), len(env), 0o022) + limits + strings


def _row_raw_protocol(binary, work, rt):
    """A client that breaks the protocol ends its own request, never the
    daemon: descriptors on a HELLO, a length over the cap, and descriptors on
    a SIGNAL while the run is live (the run is stopped and reaped, and the
    daemon still stops cleanly)."""
    daemon = _serve(binary, work, rt)
    if daemon is None:
        return "no daemon"
    out_path = os.path.join(work, "raw.out")
    try:
        # The daemon answers a HELLO of another build with its own identity.
        with _raw(rt) as s:
            s.sendall(_msg(b"H", struct.pack("<III", 1, 0, 0) +
                           b"not this build"))
            reply = _recv_msg(s)
        if reply is None or reply[0] != b"H":
            return f"HELLO of another build: {reply!r}"
        ident = reply[1][12:]
        # its protocol, no flags, its build
        hello = _msg(b"H", reply[1][:4] + bytes(8) + ident)
        with _raw(rt) as s, open(os.devnull, "rb") as nul:
            socket.send_fds(s, [hello], [nul.fileno()])
            reply = _recv_msg(s)
            if reply is None or reply[0] != b"E":
                return f"fds on HELLO: {reply!r}"
        with _raw(rt) as s:
            s.sendall(struct.pack("<I", 2 << 20) + b"R")
            if _recv_msg(s) is not None:
                return "an oversized length was answered"
        with _raw(rt) as s, open(os.devnull, "rb") as nul, \
                open(out_path, "wb") as out:
            s.sendall(hello)
            reply = _recv_msg(s)
            if reply is None or reply[0] != b"H" or reply[1][12:] != ident:
                return f"HELLO: {reply!r}"
            cwd = os.open(work, os.O_RDONLY)
            try:
                body = _run_body([binary, "--quiet", "stop_sleep.velo"])
                socket.send_fds(s, [_msg(b"R", body)],
                                [nul.fileno(), out.fileno(), nul.fileno(),
                                 cwd])
            finally:
                os.close(cwd)
            reply = _recv_msg(s)
            if reply is None or reply[0] != b"S":
                return f"RUN: {reply!r}"
            limit = time.monotonic() + t(20.0)
            ready = os.path.join(work, "stop.ready")
            while not os.path.exists(ready):
                if time.monotonic() > limit:
                    return "the raw run never got ready"
                time.sleep(0.02)
            os.unlink(ready)
            socket.send_fds(s, [_msg(b"G", struct.pack("<I", 2))],
                            [nul.fileno()])
            reply = _recv_msg(s)
            if reply is not None and reply[0] != b"E":
                return f"fds on SIGNAL: {reply!r}"
        if not _wait_text(out_path, "cleanup"):
            return "the run outlived a client that broke the protocol"
    finally:
        err = _stop(daemon)
    if "velo --serve: stopped" not in err:
        return f"the daemon did not stop: {err!r}"
    return None


def _cage_daemon(binary, work, rt, stderr=subprocess.PIPE):
    """A daemon with a 128 MiB cage, or (None, reason) when this host cannot
    give it one: Linux needs a user systemd for a scope of its own, which
    reads XDG_RUNTIME_DIR itself, so only velo gets the throwaway one."""
    args = [binary, "--serve", "--serve-memory-mb", "128"]
    env = _env(rt)
    if sys.platform.startswith("linux"):
        probe = subprocess.run(
            ["systemd-run", "--user", "--scope", "--quiet", "true"],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL, timeout=t(20.0)) \
            if shutil.which("systemd-run") else None
        if probe is None or probe.returncode != 0:
            return None, "no user systemd to give the daemon a scope"
        args = ["systemd-run", "--user", "--scope", "--quiet",
                "-p", "Delegate=yes", "-p", "MemoryMax=2G",
                "-p", "MemorySwapMax=0", "--", "env",
                f"XDG_RUNTIME_DIR={rt}"] + args
        env = {k: v for k, v in os.environ.items()
               if k not in ("VELO_ATTACH", "VELO_SERVE")}
    stale = _sock_id(rt)
    proc = subprocess.Popen(args, cwd=work, env=env,
                            stdin=subprocess.DEVNULL,
                            stdout=subprocess.DEVNULL, stderr=stderr,
                            preexec_fn=common.die_with_harness)
    limit = time.monotonic() + t(10.0)
    while _sock_id(rt) in (None, stale):
        if proc.poll() is not None or time.monotonic() > limit:
            return None, f"the caged daemon never served: {_stop(proc)!r}"
        time.sleep(0.02)
    return proc, None


def _row_attach_caged(binary, work, rt):
    """--attach-caged refuses an uncaged daemon before the run (the shared
    daemon is uncaged on Linux) and runs as usual in a caged one (macOS)."""
    daemon = _serve(binary, work, rt)
    if daemon is None:
        return "no daemon"
    try:
        rc, _, err = _run([binary, "--attach", "--attach-caged", "--quiet",
                           "daemon_fault.velo"], work, _env(rt))
    finally:
        _stop(daemon)
    if sys.platform == "darwin":
        return None if rc == 1 else f"caged daemon: rc={rc} {err!r}"
    if rc != 125 or "no memory cage" not in err or "division" in err:
        return f"uncaged daemon: rc={rc} stderr={err!r}"
    return None


def _row_cage(binary, work, rt):
    """A run past the cage is killed: the client exits 137 and says so, the
    daemon logs it, and the next run is unharmed."""
    cage_rt = os.path.join(work, "rt_cage")
    os.mkdir(cage_rt, 0o700)
    daemon, why = _cage_daemon(binary, work, cage_rt)
    if daemon is None:
        return f"SKIP {why}"
    try:
        rc, _, err = _run([binary, "--attach", "--quiet", "daemon_hog.velo"],
                          work, _env(cage_rt))
        if rc != 137 or "memory cage (128 MiB)" not in err:
            return f"hog: rc={rc} stderr={err!r}"
        # --attach-caged accepts a caged daemon (its HELLO says so).
        rc, _, err = _run([binary, "--attach", "--attach-caged", "--quiet",
                           "daemon_fault.velo"], work, _env(cage_rt))
        if rc != 1:
            return f"the run after the kill: rc={rc} {err!r}"
    finally:
        err = _stop(daemon)
    if "memory cage of 128 MiB" not in err or "passed its memory cage" \
            not in err:
        return f"daemon stderr {err!r}"
    return None


# ---- the program cache (S3) ---------------------------------------------

_CACHE_LIB = '"""A helper the cache rows edit."""\n\n' \
    'task greeting() -> str:\n    """The greeting."""\n    return "{}"\n'
_CACHE_MAIN = '"""Imports a helper; warns at compile time."""\n' \
    'import sys\nfrom lib import greeting\n' \
    '@compile_warning("from the front end")\n\n' \
    'task main() -> int:\n    """Prints the greeting and its arguments."""\n' \
    '    print(greeting(), sys.args())\n    return 3\n'


def _write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)


def _cache_tree(work, name, greeting):
    """<work>/<name>/main.velo importing lib.velo, which greets with
    @p greeting; the directory."""
    d = os.path.join(work, name)
    _write(os.path.join(d, "main.velo"), _CACHE_MAIN)
    _write(os.path.join(d, "lib.velo"), _CACHE_LIB.format(greeting))
    return d


def _serve_to(binary, work, rt, err, extra=()):
    stale = _sock_id(rt)
    proc = subprocess.Popen(
        [binary, "--serve", *extra], cwd=work, env=_env(rt),
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=err,
        preexec_fn=common.die_with_harness)
    limit = time.monotonic() + t(10.0)
    while _sock_id(rt) in (None, stale):
        if proc.poll() is not None or time.monotonic() > limit:
            _stop(proc)
            return None
        time.sleep(0.02)
    return proc


class _LoggedDaemon:
    """A daemon of its own, under a runtime directory of its own, whose
    stderr goes to a file the rows read while it serves: the cache's
    decisions are its lines."""

    def __init__(self, binary, work, name, caged=False, extra=()):
        self.rt = os.path.join(work, name)
        os.mkdir(self.rt, 0o700)
        self.log = self.rt + ".log"
        self._f = open(self.log, "wb")
        self.why = None
        if caged:
            self.proc, self.why = _cage_daemon(binary, work, self.rt, self._f)
        else:
            self.proc = _serve_to(binary, work, self.rt, self._f, extra)

    def text(self):
        with open(self.log, encoding="utf-8", errors="replace") as f:
            return f.read()

    def started(self):
        """The pids of the program processes started so far."""
        return [int(line.split()[4]) for line in self.text().splitlines()
                if line.startswith("velo --serve: program process ") and
                line.endswith(" started")]

    def wait_text(self, want):
        limit = time.monotonic() + t(20.0)
        while time.monotonic() < limit:
            if want in self.text():
                return True
            time.sleep(0.02)
        return False

    def stop(self):
        if self.proc is not None:
            _stop(self.proc)
        self._f.close()
        return self.text()


def _same(binary, cwd, rt, args, label, env=None):
    """(None, attached result) when `--attach args` matches `args` run
    directly from @p cwd, else (why, None)."""
    env = env or _env(rt)
    direct = _run([binary] + args, cwd, env)
    attached = _run([binary, "--attach"] + args, cwd, env)
    if attached != direct:
        return f"{label}: direct {direct!r}\n   attached {attached!r}", None
    return None, attached


def _row_cache_hit(binary, work, rt):
    """A second run of a program is served by the program process the first
    one made (a hit), with its own arguments and the front end's warning
    replayed; a run with other velo options, or another VELO_ variable, is a
    miss, and a variable outside VELO_ is not. Every run matches a direct
    one."""
    d = _cache_tree(work, "hit", "hello")
    daemon = _LoggedDaemon(binary, work, "rt_hit")
    if daemon.proc is None:
        return "no daemon"
    try:
        for i, args in enumerate((["--quiet", "main.velo"],
                                  ["--quiet", "main.velo", "x", "y z"],
                                  ["--quiet", "main.velo"])):
            bad, got = _same(binary, d, daemon.rt, args, f"run {i}")
            if bad:
                return bad
            if got[0] != 3 or "hello" not in got[1] or \
                    "from the front end" not in got[2]:
                return f"run {i}: {got!r}"
        if len(daemon.started()) != 1:
            return f"three runs of one program: {daemon.text()!r}"
        bad, _ = _same(binary, d, daemon.rt,
                       ["--quiet", "--print-result", "main.velo"],
                       "other options")
        if bad or len(daemon.started()) != 2:
            return bad or f"other options hit: {daemon.text()!r}"
        bad, _ = _same(binary, d, daemon.rt, ["--quiet", "main.velo"],
                       "another VELO_ variable",
                       _env(daemon.rt, VELO_CORES="2"))
        if bad or len(daemon.started()) != 3:
            return bad or f"another VELO_ variable hit: {daemon.text()!r}"
        bad, _ = _same(binary, d, daemon.rt, ["--quiet", "main.velo"],
                       "another variable",
                       _env(daemon.rt, VELO_CORES="2", UNRELATED="1"))
        if bad or len(daemon.started()) != 3:
            return bad or f"an unrelated variable missed: {daemon.text()!r}"
    finally:
        daemon.stop()
    return None


def _relink(d):
    """lib.velo becomes a symlink to another file with other text."""
    _write(os.path.join(d, "lib2.velo"), _CACHE_LIB.format("linked"))
    os.unlink(os.path.join(d, "lib.velo"))
    os.symlink("lib2.velo", os.path.join(d, "lib.velo"))


def _row_cache_edit(binary, work, rt):
    """An edited imported module is never served from the old entry: the run
    sees the new text, the old program process is dropped and a new one
    made. So is a module turned into a symlink to other text, a same-length
    one-byte edit, and an edit of the entry program itself."""
    d = _cache_tree(work, "edit", "before")
    daemon = _LoggedDaemon(binary, work, "rt_edit")
    if daemon.proc is None:
        return "no daemon"
    try:
        steps = (("before", None),
                 ("after", lambda: _write(os.path.join(d, "lib.velo"),
                                          _CACHE_LIB.format("after"))),
                 ("linked", lambda: _relink(d)),
                 ("Linked", lambda: _write(os.path.join(d, "lib2.velo"),
                                           _CACHE_LIB.format("Linked"))),
                 ("Linked", lambda: _write(
                     os.path.join(d, "main.velo"),
                     _CACHE_MAIN.replace("its arguments", "its argumentz"))))
        for i, (want, edit) in enumerate(steps):
            if edit is not None:
                edit()
            for k in range(2):
                bad, got = _same(binary, d, daemon.rt,
                                 ["--quiet", "main.velo"], f"step {i}.{k}")
                if bad:
                    return bad
                if f"{want} " not in got[1]:
                    return f"step {i}.{k}: {got!r}"
        if len(daemon.started()) != len(steps) or \
                daemon.text().count("a file of its program changed") != \
                len(steps) - 1:
            return f"program processes: {daemon.text()!r}"
    finally:
        daemon.stop()
    return None


def _row_cache_negative(binary, work, rt):
    """A module file created beside an imported package directory (`pkg.velo`
    beside `pkg/`, a load error) is noticed on the next request, not when the
    cached program process drains: the entry also holds what the front end
    looked for and did not find. Removing it again restores the program."""
    d = os.path.join(work, "negative")
    _write(os.path.join(d, "pkg", "util.velo"), _CACHE_LIB.format("pk"))
    _write(os.path.join(d, "main.velo"),
           '"""Imports from a package."""\nfrom pkg.util import greeting\n\n'
           'task main() -> int:\n    """Prints the greeting."""\n'
           '    print(greeting())\n    return 3\n')
    shadow = os.path.join(d, "pkg.velo")
    daemon = _LoggedDaemon(binary, work, "rt_negative")
    if daemon.proc is None:
        return "no daemon"
    try:
        steps = ((None, True), (None, True),
                 (lambda: _write(shadow, _CACHE_LIB.format("x")), False),
                 (lambda: os.unlink(shadow), True))
        for i, (edit, good) in enumerate(steps):
            if edit is not None:
                edit()
            bad, got = _same(binary, d, daemon.rt, ["--quiet", "main.velo"],
                             f"step {i}")
            if bad:
                return bad
            ok = got[0] == 3 and "pk" in got[1]
            if ok != good or (not good and
                              "both a module" not in got[2]):
                return f"step {i}: {got!r}"
        if len(daemon.started()) != 3:
            return f"program processes: {daemon.text()!r}"
    finally:
        daemon.stop()
    return None


def _row_cache_rebuilt(binary, work, rt):
    """A rebuilt velo never reaches the daemon (or the cache) of the old
    build: its HELLO is refused before a run is sent."""
    copy = os.path.join(work, "velo_rebuilt")
    shutil.copy2(binary, copy)
    d = _cache_tree(work, "rebuilt", "old build")
    daemon = _LoggedDaemon(copy, work, "rt_rebuilt")
    if daemon.proc is None:
        return "no daemon"
    try:
        args = [copy, "--attach", "--quiet", "main.velo"]
        rc, out, err = _run(args, d, _env(daemon.rt))
        if rc != 3 or "old build" not in out:
            return f"warm-up: rc={rc} {out!r} {err!r}"
        fresh = copy + ".new"
        shutil.copy2(binary, fresh)
        os.replace(fresh, copy)
        rc, out, err = _run(args, d, _env(daemon.rt))
        if rc != 125 or "restart the daemon" not in err or out:
            return f"the rebuilt client: rc={rc} {out!r} {err!r}"
        if len(daemon.started()) != 1:
            return f"program processes: {daemon.text()!r}"
    finally:
        daemon.stop()
        os.unlink(copy)
    return None


def _row_cache_directories(binary, work, rt):
    """The same text in two directories never shares an entry: a relative
    path from each directory, then absolute paths from a third; each run
    sees its own directory's module."""
    a = _cache_tree(work, os.path.join("dirs", "a"), "from a")
    b = _cache_tree(work, os.path.join("dirs", "b"), "from b")
    daemon = _LoggedDaemon(binary, work, "rt_dirs")
    if daemon.proc is None:
        return "no daemon"
    try:
        runs = ((a, "main.velo", "from a"), (b, "main.velo", "from b"),
                (a, "main.velo", "from a"),
                (work, os.path.join(a, "main.velo"), "from a"),
                (work, os.path.join(b, "main.velo"), "from b"),
                (work, os.path.join(a, "main.velo"), "from a"))
        for i, (cwd, prog, want) in enumerate(runs):
            bad, got = _same(binary, cwd, daemon.rt, ["--quiet", prog],
                             f"run {i}")
            if bad:
                return bad
            if want not in got[1]:
                return f"run {i} ({prog} from {cwd}): {got!r}"
        if len(daemon.started()) != 4:
            return f"program processes: {daemon.text()!r}"
    finally:
        daemon.stop()
    return None


def _row_cache_killed(binary, work, rt):
    """A program process killed by its cage (Linux, a daemon in a delegated
    scope: its leaf's memory.max is pulled under its usage), or by SIGKILL
    where there is no such cage, is replaced: the next run rebuilds and is
    right."""
    d = _cache_tree(work, "killed", "survives")
    linux = sys.platform.startswith("linux")
    daemon = _LoggedDaemon(binary, work, "rt_killed", caged=linux)
    caged = linux and daemon.proc is not None
    if daemon.proc is None:
        daemon = _LoggedDaemon(binary, work, "rt_killed_bare")
        if daemon.proc is None:
            return "no daemon"
    try:
        args = [binary, "--attach", "--quiet", "main.velo"]
        rc, out, err = _run(args, d, _env(daemon.rt))
        pids = daemon.started()
        if rc != 3 or len(pids) != 1:
            return f"warm-up: rc={rc} {out!r} {err!r} {daemon.text()!r}"
        if caged:
            with open(f"/proc/{pids[0]}/cgroup", encoding="utf-8") as f:
                leaf = f.read().strip().split("::", 1)[1]
            with open(f"/sys/fs/cgroup{leaf}/memory.max", "w") as f:
                f.write("4096")
            if not daemon.wait_text(f"program process {pids[0]} passed its "
                                    "memory cage"):
                return f"no cage line: {daemon.text()!r}"
        else:
            os.kill(pids[0], signal.SIGKILL)
            limit = time.monotonic() + t(20.0)
            while True:
                try:
                    os.kill(pids[0], 0)
                except ProcessLookupError:
                    break
                if time.monotonic() > limit:
                    return "the program process was never reaped"
                time.sleep(0.02)
        rc, out, err = _run(args, d, _env(daemon.rt))
        if rc != 3 or "survives" not in out or len(daemon.started()) != 2:
            return f"after the kill: rc={rc} {out!r} {err!r} " \
                f"{daemon.text()!r}"
    finally:
        daemon.stop()
    return None


def _row_cache_uncached(binary, work, rt):
    """What the cache does not keep still runs, as a direct run does: a
    compile mode by flag and by its VELO_ variable, a dump mode, and a
    program that does not check (twice: a failure is never cached)."""
    d = _cache_tree(work, "uncached", "plain")
    _write(os.path.join(d, "bad.velo"),
           '"""Does not check."""\n\ntask main() -> int:\n'
           '    """Wrong."""\n    return "x"\n')
    daemon = _LoggedDaemon(binary, work, "rt_uncached")
    if daemon.proc is None:
        return "no daemon"
    try:
        cases = ((["--emit-c", "main.velo"], {}),
                 (["main.velo"], {"VELO_EMIT_C": "1"}),
                 (["--quiet", "bad.velo"], {}),
                 (["--quiet", "bad.velo"], {}),
                 (["--quiet", "--dump-bytecode", "main.velo"], {}))
        for i, (args, extra) in enumerate(cases):
            env = _env(daemon.rt, **extra)
            bad, got = _same(binary, d, daemon.rt, args, f"case {i}", env)
            if bad:
                return bad
            if i < 2 and "#include" not in got[1]:
                return f"case {i} emitted no C: {got!r}"
            if i in (2, 3) and (got[0] != 1 or "error" not in got[2]):
                return f"case {i}: {got!r}"
        # The variable's mode and each failing run made a program process
        # that declined; the flagged modes never left the daemon.
        if len(daemon.started()) != 3:
            return f"program processes: {daemon.text()!r}"
    finally:
        daemon.stop()
    return None


def _row_cache_sigpipe(binary, work, rt):
    """A cached run writes into a closed pipe as a direct run does: an EPIPE
    the run ends on quietly, not a SIGPIPE death (the main path ignores the
    signal before the front end, and a cached run's child keeps that)."""
    d = os.path.join(work, "sigpipe")
    _write(os.path.join(d, "yes.velo"),
           '"""Prints until its reader leaves."""\n\ntask main() -> int:\n'
           '    """Many lines."""\n    for i in range(1000000):\n'
           '        print("y")\n    return 0\n')
    daemon = _LoggedDaemon(binary, work, "rt_sigpipe")
    if daemon.proc is None:
        return "no daemon"

    def head_one(args):
        proc = subprocess.Popen([binary] + args, cwd=d, env=_env(daemon.rt),
                                stdin=subprocess.DEVNULL,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                preexec_fn=common.die_with_harness)
        try:
            proc.stdout.readline()
            proc.stdout.close()
            err = proc.stderr.read(65536)
            return proc.wait(timeout=t(20.0)), err
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            return None, b"timed out"

    try:
        want = head_one(["--quiet", "yes.velo"])
        if want[0] is None or want[0] < 0:
            return f"direct: {want!r}"
        for k in range(2):
            got = head_one(["--attach", "--quiet", "yes.velo"])
            if got != want:
                return f"attached {k}: {got!r}, direct {want!r}"
        if len(daemon.started()) != 1:
            return f"program processes: {daemon.text()!r}"
    finally:
        daemon.stop()
    return None


def _row_cache_drain_in_flight(binary, work, rt):
    """A program process drained while a RUN it was sent is still in its
    socket (here: stopped) keeps that run: the request runs once, on that
    process, and is never routed again. The daemon is uncaged, so a second
    run would reach the client's output."""
    d = os.path.join(work, "inflight")
    for name in [f"p{i}" for i in range(16)] + ["q"]:
        _write(os.path.join(d, f"{name}.velo"),
               f'"""Program {name}."""\n\ntask main() -> int:\n'
               f'    """Says which."""\n    print("ran {name}")\n'
               f'    return 0\n')
    daemon = _LoggedDaemon(binary, work, "rt_inflight")
    if daemon.proc is None:
        return "no daemon"
    stopped = None
    client = None
    try:
        for i in range(16):
            rc, out, err = _run([binary, "--attach", "--quiet", f"p{i}.velo"],
                                d, _env(daemon.rt))
            if rc != 0 or out != f"ran p{i}\n":
                return f"p{i}: rc={rc} {out!r} {err!r}"
        stopped = daemon.started()[0]
        os.kill(stopped, signal.SIGSTOP)
        client = subprocess.Popen(
            [binary, "--attach", "--quiet", "p0.velo"], cwd=d,
            env=_env(daemon.rt), stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            preexec_fn=common.die_with_harness)
        time.sleep(0.3)
        for name in [f"p{i}" for i in range(1, 16)] + ["q"]:
            rc, out, err = _run([binary, "--attach", "--quiet",
                                 f"{name}.velo"], d, _env(daemon.rt))
            if rc != 0 or out != f"ran {name}\n":
                return f"{name}: rc={rc} {out!r} {err!r}"
        if not daemon.wait_text(f"program process {stopped}: least "
                                "recently used; drained"):
            return f"p0's process was not drained: {daemon.text()!r}"
        os.kill(stopped, signal.SIGCONT)
        stopped = None
        try:
            out, err = client.communicate(timeout=t(20.0))
        except subprocess.TimeoutExpired:
            return "the in-flight run never ended"
        if client.returncode != 0 or out != b"ran p0\n" or err:
            return f"in flight: rc={client.returncode} {out!r} {err!r}"
    finally:
        if stopped is not None:
            os.kill(stopped, signal.SIGCONT)
        if client is not None and client.poll() is None:
            client.kill()
            client.wait()
        daemon.stop()
    return None


def _row_cache_signal_building(binary, work, rt):
    """A SIGTERM to a client whose program is still being front-ended (its
    RUN waits on a building program process) ends it as a direct run's
    would: the client dies of the signal, and the run never starts."""
    d = os.path.join(work, "building")
    _write(os.path.join(d, "slow.velo"),
           '"""A front end with work to do."""\nimport html\nimport json\n'
           'from http import Request, Response, response_error\n'
           'from argparse import parser, flag, parse, Spec, ArgError\n'
           'from websocket import WsError\nfrom base64 import b64decode\n\n'
           'task main() -> int:\n    """Says it ran."""\n'
           '    print("ran")\n    return 0\n')
    daemon = _LoggedDaemon(binary, work, "rt_building")
    if daemon.proc is None:
        return "no daemon"
    try:
        for k in range(3):
            n = len(daemon.started())
            proc = subprocess.Popen(
                [binary, "--attach", "--quiet", "slow.velo",
                 f"variant{k}"], cwd=d, env=_env(daemon.rt),
                stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                stderr=subprocess.PIPE, preexec_fn=common.die_with_harness)
            limit = time.monotonic() + t(20.0)
            # Once the program process exists the client has sent its RUN.
            while len(daemon.started()) == n:
                if time.monotonic() > limit:
                    proc.kill()
                    proc.wait()
                    return "no program process was started"
                time.sleep(0.002)
            proc.send_signal(signal.SIGTERM)
            out, err = proc.communicate(timeout=t(20.0))
            if proc.returncode not in (-signal.SIGTERM, 128 + signal.SIGTERM) \
                    or b"lost the daemon" in err or out:
                return f"try {k}: rc={proc.returncode} {out!r} {err!r}"
            # Each try a fresh build: the argv after the path is the
            # program's, so the same entry; drop it by editing the file.
            with open(os.path.join(d, "slow.velo"), "a") as f:
                f.write(f"# {k}\n")
    finally:
        daemon.stop()
    return None


def _gone_or_zombie(pid):
    st = subprocess.run(["ps", "-o", "stat=", "-p", str(pid)],
                        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                        timeout=t(10.0), **common.TEXT_UTF8).stdout.strip()
    return st == "" or st.startswith("Z")


def _row_cache_build_deadline(binary, work, rt):
    """A front end that never ends (a module that is a FIFO whose writer
    sends nothing) loses its program process at
    --serve-front-end-deadline-ms; the request then runs uncached and ends
    as a direct run would once the module is there."""
    d = os.path.join(work, "deadline")
    _write(os.path.join(d, "stuck.velo"),
           '"""Imports a module that is a FIFO."""\nimport fifomod\n\n'
           'task main() -> int:\n    """Says it ran."""\n'
           '    print("ran", fifomod.one())\n    return 0\n')
    module = (b'"""A module."""\n\ntask one() -> int:\n'
              b'    """One."""\n    return 1\n')
    fifo = os.path.join(d, "fifomod.velo")
    os.mkfifo(fifo)
    # A writer that stays: a reader of the FIFO waits for bytes, not EOF.
    held = os.open(fifo, os.O_RDONLY | os.O_NONBLOCK)
    writer = os.open(fifo, os.O_WRONLY)
    os.close(held)
    daemon = _LoggedDaemon(binary, work, "rt_deadline",
                           extra=("--serve-front-end-deadline-ms", "1000"))
    proc = None
    try:
        if daemon.proc is None:
            return "no daemon"
        proc = subprocess.Popen(
            [binary, "--attach", "--quiet", "stuck.velo"], cwd=d,
            env=_env(daemon.rt), stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            preexec_fn=common.die_with_harness)
        if not daemon.wait_text("passed --serve-front-end-deadline-ms; "
                                "killed"):
            return f"no deadline kill: {daemon.text()!r}"
        started = daemon.started()
        limit = time.monotonic() + t(20.0)
        while not _gone_or_zombie(started[0]):
            if time.monotonic() > limit:
                return f"program process {started[0]} outlived its kill"
            time.sleep(0.02)
        # The module as a file for any later open; a reader already in the
        # FIFO gets it there, then EOF.
        tmp = os.path.join(d, "fifomod.tmp")
        with open(tmp, "wb") as f:
            f.write(module)
        os.replace(tmp, fifo)
        try:
            os.write(writer, module)
        except BrokenPipeError:
            pass
        os.close(writer)
        writer = -1
        out, err = proc.communicate(timeout=t(30.0))
        if proc.returncode != 0 or out != b"ran 1\n":
            return f"rc={proc.returncode} {out!r} {err!r}"
    finally:
        if writer >= 0:
            os.close(writer)
        if proc is not None and proc.poll() is None:
            proc.kill()
            proc.wait()
        daemon.stop()
    return None


def _row_cache_reaped(binary, work, rt):
    """Every run's REAP reaches its program process (which holds each
    ended run's zombie until the daemon has its EXIT): after three runs it
    has no child left."""
    d = os.path.join(work, "reaped")
    _write(os.path.join(d, "r.velo"),
           '"""Exits."""\n\ntask main() -> int:\n    """Zero."""\n'
           '    return 0\n')
    daemon = _LoggedDaemon(binary, work, "rt_reaped")
    if daemon.proc is None:
        return "no daemon"
    try:
        for _ in range(3):
            rc, out, err = _run([binary, "--attach", "--quiet", "r.velo"], d,
                                _env(daemon.rt))
            if rc != 0:
                return f"rc={rc} {out!r} {err!r}"
        started = daemon.started()
        if len(started) != 1:
            return f"program processes {started!r}"
        limit = time.monotonic() + t(10.0)
        while True:
            kids = subprocess.run(["pgrep", "-P", str(started[0])],
                                  stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, timeout=t(10.0),
                                  **common.TEXT_UTF8).stdout.split()
            if not kids:
                return None
            if time.monotonic() > limit:
                return f"program process {started[0]} keeps children {kids}"
            time.sleep(0.05)
    finally:
        daemon.stop()


def _row_cache_lru(binary, work, rt):
    """Past the cache's count the least recently used program drains: of
    seventeen programs the first misses again, the last hits."""
    d = os.path.join(work, "lru")
    for i in range(17):
        _write(os.path.join(d, f"p{i}.velo"),
               f'"""Program {i}."""\n\ntask main() -> int:\n'
               f'    """Exits {i}."""\n    return {i}\n')
    daemon = _LoggedDaemon(binary, work, "rt_lru")
    if daemon.proc is None:
        return "no daemon"
    try:
        for i in list(range(17)) + [16, 0]:
            rc, _, err = _run([binary, "--attach", "--quiet", f"p{i}.velo"],
                              d, _env(daemon.rt))
            if rc != i:
                return f"p{i}: rc={rc} {err!r}"
        if len(daemon.started()) != 18 or \
                "least recently used; drained" not in daemon.text():
            return f"program processes: {daemon.text()!r}"
    finally:
        daemon.stop()
    return None


def _tiny(binary):
    return os.path.join(os.path.dirname(os.path.abspath(binary)),
                        "veloattach")


def _row_tiny(binary, work, rt):
    """`veloattach` (the small client beside velo) runs what `velo --attach`
    runs: output, status, argv, environment, stdin and cwd match a direct
    run, a fault and its status too."""
    tiny = _tiny(binary)
    if not os.path.isfile(tiny):
        return f"no {tiny}"
    env = _env(rt, VELO_DAEMON_PROBE="probe-value")
    for prog, stdin_text in (("daemon_echo.velo", "line1\n"),
                             ("daemon_fault.velo", "")):
        direct = _run([binary, "--quiet", prog, "a", "b c"], work, env,
                      stdin_text)
        tiny_run = _run([tiny, "--quiet", prog, "a", "b c"], work, env,
                        stdin_text)
        if tiny_run != direct:
            return f"{prog}: direct {direct!r}\n   veloattach {tiny_run!r}"
    rc, _, err = _run([tiny], work, _env(rt))
    if rc != 1 or "usage: veloattach" not in err:
        return f"no arguments: rc={rc} stderr={err!r}"
    # Nothing to run: the daemon's child refuses as `velo --attach` does.
    for args in ([tiny, "--quiet"], [tiny, "--serve"]):
        rc, _, err = _run(args, work, _env(rt))
        if rc != 1 or "needs a program" not in err:
            return f"{args[1:]}: rc={rc} stderr={err!r}"
    return None


def _row_tiny_identity(binary, work, rt):
    """`veloattach` speaks for the velo beside it: alone it refuses (125),
    beside another build's velo the daemon refuses it, and
    VELO_ATTACH_CAGED or --attach-caged (=<any> too) refuses an uncaged
    daemon (the shared one, on Linux)."""
    tiny = _tiny(binary)
    alone = os.path.join(work, "tiny_alone")
    other = os.path.join(work, "tiny_other")
    for d in (alone, other):
        os.mkdir(d)
        shutil.copy2(tiny, d)
    shutil.copy2(binary, os.path.join(other, "velo"))
    try:
        rc, _, err = _run([os.path.join(alone, "veloattach"),
                           "daemon_fault.velo"], work, _env(rt))
        if rc != 125 or "no velo binary" not in err:
            return f"alone: rc={rc} stderr={err!r}"
        rc, _, err = _run([os.path.join(other, "veloattach"),
                           "daemon_fault.velo"], work, _env(rt))
        if rc != 125 or "restart the daemon" not in err:
            return f"another build: rc={rc} stderr={err!r}"
    finally:
        shutil.rmtree(alone)
        shutil.rmtree(other)
    for args, env in (([tiny, "--quiet", "daemon_fault.velo"],
                       _env(rt, VELO_ATTACH_CAGED="yes")),
                      ([tiny, "--attach-caged", "--quiet",
                        "daemon_fault.velo"], _env(rt)),
                      ([tiny, "--attach-caged=1", "--quiet",
                        "daemon_fault.velo"], _env(rt))):
        rc, _, err = _run(args, work, env)
        if sys.platform == "darwin":
            if rc != 1:
                return f"{args[1:]}: caged daemon: rc={rc} {err!r}"
        elif rc != 125 or "no memory cage" not in err:
            return f"{args[1:]}: rc={rc} stderr={err!r}"
    return None


def _row_windows_fallback(binary, work, rt):
    return _parity(binary, work, rt, "daemon_echo.velo", "line1\n")


def run_daemon_tests(binary_path):
    """The daemon group: one daemon for the rows that share it."""
    work, rt = _workdir()
    failures = 0

    def report(name, verdict):
        nonlocal failures
        if verdict is not None and verdict.startswith("SKIP "):
            print(f"⏭  daemon_{name} ({verdict[5:]})")
            return
        print(("✅" if verdict is None else "❌") + f" daemon_{name}")
        if verdict is not None:
            failures += 1
            print(f"   {verdict}")

    try:
        if common.TARGET_WINDOWS:
            report("windows_fallback",
                   _row_windows_fallback(binary_path, work, rt))
            return 1 if failures else 0
        daemon = _serve(binary_path, work, rt)
        if daemon is None:
            report("start", "the daemon never made its socket")
            return 1
        try:
            for name, row in (("modes", _row_modes), ("echo", _row_echo),
                              ("fault", _row_fault),
                              ("env_attach", _row_env_attach),
                              ("hash", _row_hash),
                              ("env_serve_ignored", _row_env_serve_ignored),
                              ("usage", _row_usage),
                              ("mismatch", _row_mismatch),
                              ("sigint", _row_sigint),
                              ("rlimit", _row_rlimit),
                              ("stack_refused", _row_stack_refused),
                              ("client_dies", _row_client_dies),
                              ("tiny", _row_tiny),
                              ("tiny_identity", _row_tiny_identity)):
                report(name, row(binary_path, work, rt))
        finally:
            err = _stop(daemon)
        stopped = None if "velo --serve: stopped" in err and \
            not os.path.exists(_sock(rt)) else f"stderr {err!r}"
        report("stop", stopped)
        # This daemon shares the runner's cgroup: on Linux it must say, at
        # start, that its runs are uncaged; macOS always cages.
        want = "memory cage of" if sys.platform == "darwin" else \
            "REQUESTS RUN UNCAGED"
        report("cage_announced",
               None if want in err else f"no {want!r} in {err!r}")
        report("attach_caged", _row_attach_caged(binary_path, work, rt))
        report("cage", _row_cage(binary_path, work, rt))
        report("daemon_dies", _row_daemon_dies(binary_path, work, rt))
        report("raw_protocol", _row_raw_protocol(binary_path, work, rt))
        report("planted", _row_planted(binary_path, work, rt))
        for name, row in (("cache_hit", _row_cache_hit),
                          ("cache_edit", _row_cache_edit),
                          ("cache_negative", _row_cache_negative),
                          ("cache_rebuilt", _row_cache_rebuilt),
                          ("cache_directories", _row_cache_directories),
                          ("cache_killed", _row_cache_killed),
                          ("cache_uncached", _row_cache_uncached),
                          ("cache_sigpipe", _row_cache_sigpipe),
                          ("cache_signal_building",
                           _row_cache_signal_building),
                          ("cache_lru", _row_cache_lru),
                          ("cache_build_deadline",
                           _row_cache_build_deadline),
                          ("cache_reaped", _row_cache_reaped),
                          ("cache_drain_in_flight",
                           _row_cache_drain_in_flight)):
            report(name, row(binary_path, work, rt))
    finally:
        common.rmtemp(work)
    return 1 if failures else 0
