# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""System-test groups over loopback sockets: tls, http_hello,
classifier_train and classifier_serve.

The TLS round trip, the http.serve hello client, and the classifier app's
train transcript and serve rows (HTTP + WebSocket stream, VM and native).
Moved verbatim out of tests/system/run_tests.py.
"""

import os
import difflib
import subprocess
import re
import shutil
import socket
import sys
import tempfile
import time
from pathlib import Path

from . import common
from .common import (EXAMPLES_DIR, SYSTEM_TEST_DIR, TEXT_UTF8, run_capped, t,
    timeout_note)
from .codegen_parity import (CODEGEN_DRIVER, _extern_include_flags,
    _extern_link_libs, _load_codegen_cflags)


# The `http` stdlib module's server driver (gitea #55 S5), server-ONLY --
# no embedded client, unlike examples/http_hello.velo's self-contained
# demonstration -- so an EXTERNAL client (this runner, or curl) is the one
# connection `serve`'s `max_conns=1` allows. A throwaway fixture (the
# DAP_FIXTURE pattern in systest/debug.py) rather than a second examples/*.velo, since
# every file under examples/ is also bound by the "every example lowers
# natively" gate and this program exists only to be driven from Python.
# `main` calls `serve` PLAINLY (no `spawn`/`await`) -- a shape the NATIVE
# backend declines for a Domain-opening callee (`call_to_async_ok`'s
# `task_has_domain` fence) but the VM runs correctly, and this fixture only
# ever runs on the VM (`velo --quiet <file>`, never `--emit-c`).
HTTP_HELLO_SERVER_FIXTURE = '''"""Server-only http.serve fixture, gitea #55 S5 (run_tests.py-generated,
never emitted natively -- see the comment above this constant)."""
from http import Request, Response, response, response_error, serve, Handler

struct HelloHandler:
    """Answers GET / with 200, everything else with 404."""
    def handle(self, req: Request) -> Response:
        """d"""
        if req.method == "GET" and req.path == "/":
            return response(200, "hello from velo")
        return response_error(404)

task main() -> int:
    """Accept exactly one connection, then exit -- closing the listener."""
    port = {port}
    h = HelloHandler()
    match serve(port, h, 1):
        case IoError(p, c):
            return 2
        case n:
            return 0
'''


def _free_tcp_port():
    """An OS-assigned ephemeral port on 127.0.0.1, freed immediately --
    picking one in Python (rather than a fixed literal) is what keeps this
    row from colliding with another test's listener, own or concurrent."""
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


def _http_get_raw(port, path="/", timeout=5.0):
    """A raw `GET path HTTP/1.1` over a fresh TCP connection to 127.0.0.1:
    port, retrying the CONNECT for up to `timeout` seconds (the server
    subprocess needs a moment to start and reach `listen`), then reading
    the whole reply. Returns the decoded reply text, or None if it never
    connected in time.

    SENDS `Connection: close` (gitea #195): the server now defaults to
    HTTP/1.1 keep-alive, so without this header it would NOT close after
    answering, and the read-to-EOF loop below would sit out its own 3s
    `settimeout` on every call instead of returning as soon as the reply
    arrives -- still eventually correct (the caller's own socket closing
    at the end of this `with` block lets the server's subsequent read see
    EOF and close silently), but needlessly slower and a needless brush
    with `run_one_shot`'s 5s `proc.wait` deadline. Asking for `close`
    explicitly keeps this helper's timing exactly what it was before
    keep-alive existed."""
    deadline = time.monotonic() + timeout
    last_err = None
    while time.monotonic() < deadline:
        try:
            with socket.create_connection(("127.0.0.1", port),
                                           timeout=1.0) as s:
                s.sendall(
                    f"GET {path} HTTP/1.1\r\nHost: x\r\n"
                    "Connection: close\r\n\r\n".encode("utf-8"))
                s.settimeout(3.0)
                chunks = []
                try:
                    while True:
                        b = s.recv(4096)
                        if not b:
                            break
                        chunks.append(b)
                except socket.timeout:
                    pass
                return b"".join(chunks).decode("utf-8", errors="replace")
        except OSError as e:
            last_err = e
            time.sleep(0.05)
    print(f"   (connect never succeeded: {last_err})")
    return None


def run_tls_round_trip_test(binary_path, have_tls=True, have_ffi=True):
    """A real TLS handshake and echo, on BOTH backends (gitea #126 / C15).

    THE ONLY ROW THAT RUNS THE SHIM FROM velo, and it goes through
    tools/parity.sh rather than the codegen-parity loop (systest/codegen_parity.py) for one reason
    the loop cannot meet: the program needs ARGUMENTS (the certificate and key
    paths, DEC-CLS-4(b)), and LANG_TEST_CASES carries no argv field. The
    argument-line parity block is the precedent for exactly this shape, down to
    the vacuity guard.

    The fixture pair is CHECKED IN (tests/fixtures/tls/, self-signed,
    CN=localhost, generated once — see that directory's README). Nothing here
    generates a certificate: a test that shells out to `openssl req` would be
    testing the box's openssl binary, and a 2048-bit keygen is not a thing to
    pay for on every ladder.

    What it proves that no other gate does: that the PARKING operations
    (gitea #127 / C16) complete a real handshake and echo with no spin loop
    anywhere, that each one reaches the shim through the `Socket` itself (the
    fd is never named in velo — `sock_fd` is retired), that an `Array[U8]`
    still crosses the `@extern` boundary as a buffer the C side WRITES for the
    non-parking `Step` surface, and that the VM and the emitted C agree on all
    of it. The WANT_* direction rule is NOT provable here — on one engine a
    loopback handshake never produces a WANT_WRITE at all — and is pinned by
    tests/unit/test_tls_shim.c instead, which waits on the direction each
    return value names and asserts the mask directly.

    WINDOWS TARGET (gitea #129 S3): the VM half only -- parity.sh compiles the
    native half with a HOST C compiler, which the cross build does not have
    -- run directly, with the same two absolute expectations parity.sh's
    vacuity guard asserts plus the exit status (69: the bytes both rounds
    moved, which is what `main` returns on every backend).
    """
    if not have_tls:
        print("\n🔐 TLS round trip — SKIPPED (velo built without a TLS "
              "backend).\n")
        return 0
    if not have_ffi:
        # Both sides are needed and the VM reaches the shim through @extern.
        print("\n🔐 TLS round trip — SKIPPED (velo built without libffi: "
              "the VM cannot reach the TLS shim).\n")
        return 0
    root = SYSTEM_TEST_DIR.parent.parent
    parity_sh = root / "tools" / "parity.sh"
    prog = root / "examples" / "tls_echo.velo"
    cert = root / "tests" / "fixtures" / "tls" / "localhost.cert.pem"
    key = root / "tests" / "fixtures" / "tls" / "localhost.key.pem"
    if common.TARGET_WINDOWS:
        print("\n🔐 TLS round trip (VM only on the Windows target: no host C "
              "compiler for the native half).\n")
        print("🏃 [tls_round_trip] ", end="")
        try:
            r = run_capped([str(binary_path), "--quiet", str(prog),
                                str(cert), str(key)], **TEXT_UTF8, timeout=t(120))
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL ({timeout_note(120)} — a handshake that never "
                  "completed)")
            return 1
        want = "tls: echo: hello over tls\ntls: plain: no tls here\n"
        if r.returncode != 69 or r.stdout != want:
            print(f"❌ FAIL (rc={r.returncode}, want 69)")
            print((r.stdout + r.stderr).strip()[:600])
            return 1
        print("✅ PASS")
        return 0
    print("\n🔐 TLS round trip (parity.sh, cert/key as arguments).\n")
    print("🏃 [tls_round_trip] ", end="")
    env = dict(os.environ)
    env["VELO_BIN"] = str(Path(binary_path).resolve())
    env["VELO_PARITY_ARGS"] = f"{cert} {key}"
    try:
        r = run_capped([str(parity_sh), str(prog)], **TEXT_UTF8, timeout=t(300), env=env)
        out = r.stdout + r.stderr
    except subprocess.TimeoutExpired:
        print(f"❌ FAIL (parity.sh {timeout_note(300)} — a handshake that "
              "never completed)")
        return 1
    if r.returncode != 0 or "PARITY ok" not in out:
        print(f"❌ FAIL (rc={r.returncode})")
        print(out.strip()[:600])
        return 1
    # The vacuity guards, and both shapes of it: two empty outputs, or two runs
    # that agreed on an answer neither produced. Without the second, a program
    # that printed its usage line on both sides — which is what it does with no
    # certificate — would pass while shaking no hands at all.
    if ("both ''" in out or "tls: echo: hello over tls" not in out
            or "tls: plain: no tls here" not in out):
        print("❌ FAIL (vacuous: the echoed line reached neither side)")
        print(out.strip()[:600])
        return 1
    print("✅ PASS")
    return 0


def run_http_hello_client_test(binary_path):
    """gitea #55 S5's EXTERNAL-client half of the end-to-end pin (see
    docs/http-server-design.md §7): start a server-only `http.serve`
    fixture as a SUBPROCESS, connect an ordinary TCP client (this
    runner's own `socket`, never sharing the server's process) and assert
    the status line + body -- exactly the acceptance criterion gitea #55
    itself states ("could be coupled with Nginx ... curl-able"). Also runs
    a `curl`-based check of the SAME shape when `curl` is on PATH (skipped,
    not failed, otherwise -- the issue's own "curl-able" acceptance, as a
    second, independent client), PLUS (gitea #305) a THIRD `curl` exercise
    over its own fresh server instance: `Expect: 100-continue` answered
    with an interim `100` before the final status (curl's `-i` prints
    both, in order, which is what makes this an ORDERING check and not
    merely "eventually 200") and a well-formed `Date` response header.
    Runs on the Windows target too (gitea #129 S2, DEC-129-10): under wine
    the listener's sockets are the HOST's, so this runner's own python client
    and `curl` reach the `velo.exe` server on 127.0.0.1; on real Windows the
    only requirement is python (always here) and, for the curl halves, `curl`
    on PATH (their existing skip-if-absent branch)."""
    print("\n🌐 Running http.serve external-client system test.\n")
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

    def run_one_shot(prog_path, port):
        """Start the fixture, drive one client against it, wait for exit."""
        proc = subprocess.Popen(
            [binary_path, "--quiet", prog_path],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
        )
        try:
            reply = _http_get_raw(port, timeout=t(5.0))
            check(f"http_hello_client_response_{port}",
                  reply is not None and "200" in reply.splitlines()[0]
                  and "hello from velo" in reply,
                  detail=f"got {reply!r}")
            try:
                rc = proc.wait(timeout=t(5.0))
            except subprocess.TimeoutExpired:
                proc.kill()
                rc = proc.wait()
            check(f"http_hello_server_exit_{port}", rc == 0,
                  detail=f"server exit code {rc}")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()

    tmpdir = common.mkdtemp()
    try:
        port1 = _free_tcp_port()
        prog1 = os.path.join(tmpdir, "http_hello_fixture1.velo")
        with open(prog1, "w", encoding="utf-8") as f:
            f.write(HTTP_HELLO_SERVER_FIXTURE.format(port=port1))
        run_one_shot(prog1, port1)

        curl = shutil.which("curl")
        if curl is None:
            print("   (curl not on PATH -- curl-based check skipped, not "
                  "failed)")
        else:
            port2 = _free_tcp_port()
            prog2 = os.path.join(tmpdir, "http_hello_fixture2.velo")
            with open(prog2, "w", encoding="utf-8") as f:
                f.write(HTTP_HELLO_SERVER_FIXTURE.format(port=port2))
            proc = subprocess.Popen(
                [binary_path, "--quiet", prog2],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            try:
                deadline = time.monotonic() + t(5.0)
                out = None
                while time.monotonic() < deadline:
                    # -H "Connection: close" (gitea #195): the server
                    # defaults to keep-alive now, so ask curl to close
                    # explicitly -- makes the server's own close
                    # deterministic rather than depending on exactly when
                    # curl's own process-exit closes its socket.
                    r = run_capped(
                        [curl, "-s", "-i", "--max-time", "1",
                         "-H", "Connection: close",
                         f"http://127.0.0.1:{port2}/"],
                        **TEXT_UTF8)
                    if r.returncode == 0 and r.stdout:
                        out = r.stdout
                        break
                    time.sleep(0.05)
                check("http_hello_curl_response",
                      out is not None and "200" in out.splitlines()[0]
                      and "hello from velo" in out,
                      detail=f"got {out!r}")
                try:
                    proc.wait(timeout=t(5.0))
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait()

            # gitea #305: a real `curl` exercise of Expect: 100-continue
            # and Date, over a FRESH server (the fixture's own
            # `max_conns=1` means port2's listener above is already spent
            # -- one connection per fixture instance). `-i` prints every
            # response curl reads off the wire IN ORDER, including a 1xx
            # interim one (verified by hand: curl 8.18 prints "HTTP/1.1
            # 100 Continue" as its own block, blank line, then the final
            # status line and headers) -- so the first line being `100`
            # is a real ordering assertion, not merely "the body eventually
            # got a 200": if the server instead waited for the whole
            # request before answering at all, curl would still complete
            # (it gives up waiting for 100 after `--expect100-timeout`,
            # 1s by default, and sends the body anyway), but the FIRST
            # line would be `200`/`404`, never `100`. The handler answers
            # 404 for a non-GET//, which is fine here -- this is checking
            # the interim reply and the Date header, not routing.
            port3 = _free_tcp_port()
            prog3 = os.path.join(tmpdir, "http_hello_fixture3.velo")
            with open(prog3, "w", encoding="utf-8") as f:
                f.write(HTTP_HELLO_SERVER_FIXTURE.format(port=port3))
            proc3 = subprocess.Popen(
                [binary_path, "--quiet", prog3],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            try:
                deadline = time.monotonic() + t(5.0)
                out3 = None
                while time.monotonic() < deadline:
                    r3 = run_capped(
                        [curl, "-s", "-i", "--max-time", "2",
                         "-H", "Expect: 100-continue",
                         "-H", "Connection: close",
                         "--data-binary", "x" * 2000,
                         f"http://127.0.0.1:{port3}/upload"],
                        **TEXT_UTF8)
                    if r3.returncode == 0 and r3.stdout:
                        out3 = r3.stdout
                        break
                    time.sleep(0.05)
                lines3 = out3.splitlines() if out3 else []
                date_re = re.compile(
                    r"^Date: [A-Za-z]{3}, \d{2} [A-Za-z]{3} \d{4} "
                    r"\d{2}:\d{2}:\d{2} GMT\r?$")
                check("http_hello_curl_expect_100_continue_first",
                      bool(lines3) and "100" in lines3[0],
                      detail=f"got {out3!r}")
                check("http_hello_curl_final_status_after_100",
                      out3 is not None and "404" in out3,
                      detail=f"got {out3!r}")
                check("http_hello_curl_date_header_format",
                      out3 is not None and
                      any(date_re.match(ln) for ln in lines3),
                      detail=f"got {out3!r}")
                try:
                    proc3.wait(timeout=t(5.0))
                except subprocess.TimeoutExpired:
                    proc3.kill()
                    proc3.wait()
            finally:
                if proc3.poll() is None:
                    proc3.kill()
                    proc3.wait()
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)

    print(f"\n📊 http.serve external-client Test Summary: "
          f"failures={failures}.")
    return 1 if failures else 0


# gitea #913: a group of accept loops driven from outside; argv names the port
# and the count.
HTTP_ACCEPT_LOOPS_FIXTURE = '''"""Server-only group of accept loops."""
from http import Request, Response, response, serve_ready
from sys import args

struct Hello:
    """Fixed reply."""
    def handle(self, req: Request) -> Response:
        """Answer."""
        return response(200, "hello from velo")

task main() -> int ! ValueError:
    """Serve until killed; a failed bind prints what the caller got."""
    ready: Chan[int] = Chan(1)
    port: int = int(args()[0]) !
    loops: int = int(args()[1]) !
    with Domain() as d:
        srv = spawn serve_ready(port, Hello(), ready,
                                accept_loops=loops) inside d
        print(recv(ready))
        r = await srv
        match r:
            case IoError(p, c):
                print("failed", c)
            case n:
                print("served", n)
    return 0
'''


def _listen_rows(port):
    """How many LISTEN sockets the kernel has on @p port."""
    want = f":{port:04X}"
    n = 0
    for table in ("/proc/net/tcp", "/proc/net/tcp6"):
        with open(table, encoding="ascii") as f:
            next(f)
            for line in f:
                cols = line.split()
                n += cols[3] == "0A" and cols[1].endswith(want)
    return n


def run_http_accept_loops_test(binary_path):
    """gitea #913, the half a program cannot see: the kernel really holds one
    listener per loop, every one has a live accept loop (connections hash
    over them, so a dead member strands some), and a bind that fails part way
    through the group fails the server and frees what it bound. Without port
    sharing (the Windows target) only the service row applies: it is the one
    run of the one-loop fallback."""
    group = not common.TARGET_WINDOWS and sys.platform.startswith("linux")
    print("\n🌐 Running http accept-loops system test.\n")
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

    with tempfile.TemporaryDirectory() as tmpdir:
        prog = Path(tmpdir) / "loops.velo"
        prog.write_text(HTTP_ACCEPT_LOOPS_FIXTURE, encoding="utf-8")
        port = _free_tcp_port()
        proc = subprocess.Popen(
            [binary_path, "--quiet", "--cores", "4", str(prog), str(port), "4"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        try:
            rows = 0
            deadline = time.monotonic() + t(10.0)
            while group and rows < 4 and time.monotonic() < deadline:
                rows = _listen_rows(port)
                time.sleep(0.01)
            if group:
                check("http_accept_loops_listeners", rows == 4,
                      f"rows={rows}")
            replies = [_http_get_raw(port) for _ in range(64)]
            good = sum(r is not None and "hello from velo" in r
                       for r in replies)
            check("http_accept_loops_all_served", good == 64, f"good={good}")
        finally:
            proc.kill()
            proc.wait()

        # 64 listeners cannot fit under 40 descriptors.
        if not group:
            return failures
        try:
            r = run_capped(
                ["sh", "-c", f"ulimit -n 40; exec '{binary_path}' --quiet "
                             f"--cores 4 '{prog}' 0 64"],
                timeout=t(30), **TEXT_UTF8)
            check("http_accept_loops_bind_failure",
                  r.returncode == 0 and r.stdout == "-1\nfailed 1501\n",
                  f"rc={r.returncode} out={r.stdout!r} "
                  f"err={r.stderr[-300:]!r}")
        except subprocess.TimeoutExpired:
            check("http_accept_loops_bind_failure", False, "hung")
    return failures


# gitea #1946 (docs/dos-census.md row S1): a connection flood past the
# process's descriptor limit. argv names the port.
HTTP_ACCEPT_EXHAUSTED_FIXTURE = '''"""Serve until killed."""
from http import Request, Response, response, serve
from sys import args

struct Hello:
    """Fixed reply."""
    def handle(self, req: Request) -> Response:
        """Answer."""
        return response(200, "hello from velo")

task main() -> int ! ValueError:
    """Serve; a failed serve prints what the caller got."""
    port: int = int(args()[0]) !
    match serve(port, Hello()):
        case IoError(p, c):
            print("failed", c)
        case n:
            print("served", n)
    return 0
'''


def _proc_cpu_seconds(pid):
    """User + system CPU seconds of @p pid so far (Linux /proc)."""
    with open(f"/proc/{pid}/stat", encoding="ascii") as f:
        fields = f.read().rsplit(")", 1)[1].split()
    return (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")


def run_http_accept_exhausted_test(binary_path, cc=None):
    """gitea #1946: 80 clients held open against `http.serve` under a
    48-descriptor limit. The accepts past the limit fail; the server must
    neither die (accept failure used to fault, ending `serve`) nor spin
    (the failed peer stays in the backlog, so the loop backs off): its CPU
    time over two seconds of the flood stays under half a second. Once the
    clients close, a new request is served. Runs on the VM and, with a host
    C compiler, natively. Linux only (it reads the server's CPU time from
    /proc)."""
    if common.TARGET_WINDOWS or not sys.platform.startswith("linux"):
        print("\n🌐 http accept-exhausted test skipped (Linux only).\n")
        return 0
    print("\n🌐 Running http accept-exhausted system test.\n")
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

    def flood(label, argv):
        port = _free_tcp_port()
        inner = ["sh", "-c", 'ulimit -n 48 && exec "$@"', "sh"] + argv
        proc = subprocess.Popen(
            common._caged(inner + [str(port)]),
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            **common._mem_capped())
        held = []
        try:
            first = _http_get_raw(port, timeout=t(20))
            check(f"{label}_serves", first is not None
                  and "hello from velo" in first, f"reply={first!r}")
            for _ in range(80):
                try:
                    held.append(socket.create_connection(
                        ("127.0.0.1", port), timeout=t(5)))
                except OSError:
                    break
            check(f"{label}_flooded", len(held) > 48, f"held={len(held)}")
            time.sleep(1.0)
            cpu0 = _proc_cpu_seconds(proc.pid)
            time.sleep(2.0)
            alive = proc.poll() is None
            cpu = _proc_cpu_seconds(proc.pid) - cpu0 if alive else -1.0
            check(f"{label}_survives", alive, f"rc={proc.returncode}")
            check(f"{label}_no_spin", alive and cpu < 0.5,
                  f"cpu={cpu:.2f}s over 2s, held={len(held)}")
            for c in held:
                c.close()
            held = []
            after = _http_get_raw(port, timeout=t(15))
            check(f"{label}_serves_after", after is not None
                  and "hello from velo" in after, f"reply={after!r}")
        finally:
            for c in held:
                c.close()
            proc.kill()
            proc.wait()

    with tempfile.TemporaryDirectory() as tmpdir:
        prog = Path(tmpdir) / "flood.velo"
        prog.write_text(HTTP_ACCEPT_EXHAUSTED_FIXTURE, encoding="utf-8")
        flood("http_accept_exhausted_vm",
              [binary_path, "--quiet", str(prog)])
        if cc is not None:
            exe = Path(tmpdir) / "flood"
            b = run_capped([binary_path, "--quiet", "--emit-exe", "-o",
                            str(exe), str(prog)], timeout=t(300),
                           cwd=tmpdir, **TEXT_UTF8)
            check("http_accept_exhausted_native_build", b.returncode == 0,
                  f"rc={b.returncode} err={b.stderr[-300:]!r}")
            if b.returncode == 0:
                flood("http_accept_exhausted_native", [str(exe)])
    return failures


# gitea #2028 (docs/dos-census.md row S1b): the UNTIMED accept(s) with no
# descriptor left returns IoError 1509 (`Socket ! IoError`), where it used to
# fault. One peer waits in the backlog, every descriptor is then taken, and
# the accept must answer with the code.
ACCEPT_UNTIMED_EXHAUSTED_FIXTURE = '''"""Untimed accept with no descriptors left."""

task fill(l: Socket) -> int:
    """Hold one more descriptor per level until none is left, then accept."""
    match listen(0):
        case IoError(p, c):
            match accept(l):
                case IoError(q, code):
                    print("exhausted", code)
                case s:
                    print("accepted")
            return 0
        case x:
            return fill(l)

task main() -> int ! IoError:
    """Queue one peer on a listener, then run out of descriptors."""
    match listen(0):
        case IoError(p, c):
            return 1
        case l:
            peer: Socket = connect("127.0.0.1", sock_port(l))!
            return fill(l)
    return 2
'''


def run_accept_untimed_exhausted_test(binary_path, cc=None):
    """The untimed accept's IoError 1509 under a 24-descriptor limit, on the
    VM and, with a host C compiler, natively. POSIX only (`ulimit`)."""
    if common.TARGET_WINDOWS:
        print("\n🌐 untimed accept-exhausted test skipped (POSIX only).\n")
        return 0
    print("\n🌐 Running untimed accept-exhausted system test.\n")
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

    def run(label, argv):
        r = run_capped(["sh", "-c", 'ulimit -n 24 && exec "$@"', "sh"] + argv,
                       timeout=t(60), **TEXT_UTF8)
        check(label, r.returncode == 0 and r.stdout == "exhausted 1509\n",
              f"rc={r.returncode} out={r.stdout!r} err={r.stderr[-300:]!r}")

    with tempfile.TemporaryDirectory() as tmpdir:
        prog = Path(tmpdir) / "fill.velo"
        prog.write_text(ACCEPT_UNTIMED_EXHAUSTED_FIXTURE, encoding="utf-8")
        run("accept_untimed_exhausted_vm",
            [binary_path, "--quiet", str(prog)])
        if cc is not None:
            exe = Path(tmpdir) / "fill"
            b = run_capped([binary_path, "--quiet", "--emit-exe", "-o",
                            str(exe), str(prog)], timeout=t(300),
                           cwd=tmpdir, **TEXT_UTF8)
            check("accept_untimed_exhausted_native_build", b.returncode == 0,
                  f"rc={b.returncode} err={b.stderr[-300:]!r}")
            if b.returncode == 0:
                run("accept_untimed_exhausted_native", [str(exe)])
    return failures


# gitea #1947 (docs/dos-census.md rows W2, W3): a WebSocket echo server
# fed hostile fragmentation. argv names the port.
WS_FLOOD_FIXTURE = '''"""Echo WebSocket messages until killed."""
from http import Request, Response, response, pass_through, serve
from websocket import ws_recv, ws_send_text, ws_send_binary, WsError, TEXT, CLOSE
from sys import args

struct Plain:
    """Not a WebSocket request."""
    def handle(self, req: Request) -> Response:
        """404."""
        return response(404, "no")

struct Echo:
    """Upgrades /ws and echoes every message."""
    def accept(self, req: Request) -> Response:
        """101 for /ws."""
        if req.path == "/ws":
            return response(101, "")
        return pass_through()

    def session(self, s: Socket, req: Request) -> int:
        """Echo until the peer closes or fails."""
        mut code: int = -1
        mut running: bool = True
        while running:
            m = ws_recv(s)
            match m:
                case WsError(em, cc, io):
                    code = cc
                    running = False
                case msg:
                    if msg.kind == CLOSE:
                        code = msg.close_code
                        running = False
                    elif msg.kind == TEXT:
                        t = ws_send_text(s, msg.text)
                    else:
                        b = ws_send_binary(s, msg.data)
        return code

task main() -> int ! ValueError:
    """Serve."""
    port: int = int(args()[0]) !
    match serve(port, Plain(), ws=Echo()):
        case IoError(p, c):
            print("failed", c)
        case n:
            print("served", n)
    return 0
'''


def _ws_open(port):
    """A WebSocket client socket to /ws on 127.0.0.1:@p port, upgraded."""
    s = socket.create_connection(("127.0.0.1", port), timeout=t(10))
    s.sendall(b"GET /ws HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\n"
              b"Connection: Upgrade\r\n"
              b"Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
              b"Sec-WebSocket-Version: 13\r\n\r\n")
    head = b""
    while b"\r\n\r\n" not in head:
        got = s.recv(4096)
        if not got:
            break
        head += got
    return s, head.split(b"\r\n", 1)[0]


def _ws_frame(opcode, payload, fin):
    """A masked client frame (zero mask key: the payload goes as it is)."""
    b0 = (0x80 if fin else 0) | opcode
    n = len(payload)
    if n < 126:
        hdr = bytes([b0, 0x80 | n])
    elif n < 65536:
        hdr = bytes([b0, 0x80 | 126]) + n.to_bytes(2, "big")
    else:
        hdr = bytes([b0, 0x80 | 127]) + n.to_bytes(8, "big")
    return hdr + b"\0\0\0\0" + payload


def _ws_read_frame(s):
    """(opcode, payload) of the next server frame, or None at EOF."""
    def exact(n):
        out = b""
        while len(out) < n:
            got = s.recv(n - len(out))
            if not got:
                return None
            out += got
        return out
    h = exact(2)
    if h is None:
        return None
    n = h[1] & 0x7F
    if n >= 126:
        ext = exact(2 if n == 126 else 8)
        if ext is None:
            return None
        n = int.from_bytes(ext, "big")
    payload = exact(n)
    if payload is None:
        return None
    return h[0] & 0x0F, payload


def _proc_peak_rss_kb(pid):
    """The peak resident set (VmHWM) of @p pid, in KiB (Linux /proc)."""
    with open(f"/proc/{pid}/status", encoding="ascii") as f:
        for line in f:
            if line.startswith("VmHWM:"):
                return int(line.split()[1])
    return -1


def run_ws_flood_test(binary_path, cc=None):
    """gitea #1947: the stdlib WebSocket server under hostile fragmentation,
    on the VM and, with a host C compiler, natively. A 1 MiB message in 1024
    fragments of 1 KiB is echoed whole with the server's peak RSS under
    256 MiB (joining each fragment onto the whole message cost about 512 MiB
    of copies); a message of 1100 EMPTY continuations is refused with a
    Close 1009 once its 1024 frames are spent (it used to keep `ws_recv`
    reading for ever). Linux only (it reads the server's peak RSS from
    /proc)."""
    if common.TARGET_WINDOWS or not sys.platform.startswith("linux"):
        print("\n🌐 ws flood test skipped (Linux only).\n")
        return 0
    print("\n🌐 Running ws flood system test.\n")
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

    def flood(label, argv):
        port = _free_tcp_port()
        proc = subprocess.Popen(
            common._caged(argv + [str(port)]),
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            **common._mem_capped())
        try:
            first = _http_get_raw(port, timeout=t(20))
            check(f"{label}_up", first is not None, "never listened")
            s, status = _ws_open(port)
            check(f"{label}_upgrade", b" 101 " in status, f"{status!r}")
            piece = b"x" * 1024
            msg = _ws_frame(2, piece, False)
            msg += _ws_frame(0, piece, False) * 1022
            msg += _ws_frame(0, piece, True)
            s.sendall(msg)
            got = _ws_read_frame(s)
            echoed = (got is not None and got[0] == 2
                      and got[1] == piece * 1024)
            check(f"{label}_fragments_echoed", echoed,
                  "" if echoed else f"got={got!r}"[:200])
            rss = _proc_peak_rss_kb(proc.pid) if proc.poll() is None else -1
            check(f"{label}_fragments_rss", 0 < rss < 256 * 1024,
                  f"peak={rss} KiB")
            s.close()
            s, status = _ws_open(port)
            flood_frames = _ws_frame(1, b"a", False)
            flood_frames += _ws_frame(0, b"", False) * 1100
            try:
                s.sendall(flood_frames)
            except OSError:
                pass
            try:
                got = _ws_read_frame(s)
            except OSError:
                got = None
            code = (int.from_bytes(got[1][0:2], "big")
                    if got is not None and got[0] == 8
                    and len(got[1]) >= 2 else None)
            check(f"{label}_empty_fragments_refused", code == 1009,
                  f"got={got!r}"[:200])
            s.close()
            check(f"{label}_survives", proc.poll() is None,
                  f"rc={proc.returncode}")
        except OSError as e:
            check(f"{label}_io", False, repr(e))
        finally:
            proc.kill()
            proc.wait()

    with tempfile.TemporaryDirectory() as tmpdir:
        prog = Path(tmpdir) / "wsflood.velo"
        prog.write_text(WS_FLOOD_FIXTURE, encoding="utf-8")
        flood("ws_flood_vm", [binary_path, "--quiet", str(prog)])
        if cc is not None:
            exe = Path(tmpdir) / "wsflood"
            b = run_capped([binary_path, "--quiet", "--emit-exe", "-o",
                            str(exe), str(prog)], timeout=t(300),
                           cwd=tmpdir, **TEXT_UTF8)
            check("ws_flood_native_build", b.returncode == 0,
                  f"rc={b.returncode} err={b.stderr[-300:]!r}")
            if b.returncode == 0:
                flood("ws_flood_native", [str(exe)])
    return failures


# The exact transcript `examples/classifier_train.velo` (gitea #109,
# classifier epic slice C18) prints for the vendored
# `examples/data/sms_sample.tsv` sample at `--seed 7` with every other
# option left at its default (200 epochs, lr 0.5, `--hidden 0` --
# logistic regression). DEC-CLS-6: an EXACT pin, not a tolerance -- the
# corpus, the seeded weight initialisation, the seeded split, and the
# plain (non-accelerated) `matmul` are all bit-deterministic on both
# backends, so a training run either reproduces this exactly or a real
# change (in the arithmetic, the shuffle, the vocabulary order, or the
# initialisation) moved it. `{out_path}` is filled in with the run's own
# throwaway `--out` path.
#
# THE NUMBERS MOVED WITH gitea #173 (DEC-TM-16), and the move is the point
# rather than a maintenance cost: `@grad` takes run-time tensor extents now,
# so the example no longer pads its feature matrix to a fixed `VOCAB_CAP`
# and no longer draws fixed-width mini-batches to get literal extents. It
# runs plain FULL-BATCH gradient descent over the real training split, which
# is why the loss now falls monotonically instead of wandering the way a
# seeded 32-row draw made it. There are no seeded mini-batch draws left to
# be part of the determinism argument above.
#
# THEY MOVED AGAIN WITH gitea #174 (DEC-T-BCAST), and again the move IS the
# evidence: singleton-axis broadcasting made the dream's `b: Tensor[F32]`
# bias compile, so the example trains the BIAS as well as the weights
# instead of leaving it frozen at zero (D-CT8, which a scalar `float`
# parameter forced -- `@grad` differentiates only Tensor parameters,
# DEC-TM-14). `epoch 0` is UNCHANGED, because the bias is still zero when
# the first loss is computed; every later epoch differs, and the accuracy
# lines do not. A run that reproduced the old numbers would mean the bias
# gradient never reached the descent step.
CLASSIFIER_TRAIN_TRANSCRIPT = """epoch 0: loss = 0.700952
epoch 20: loss = 0.203670
epoch 40: loss = 0.140836
epoch 60: loss = 0.108745
epoch 80: loss = 0.088923
epoch 100: loss = 0.075381
epoch 120: loss = 0.065521
epoch 140: loss = 0.058013
epoch 160: loss = 0.052101
epoch 180: loss = 0.047322
vocabulary: 207 terms
train accuracy = 0.9958
test accuracy  = 1.0000
saved {out_path}"""


def run_classifier_train_test(binary_path):
    """gitea #109 classifier epic slice C18: `examples/classifier_train.velo`
    over the vendored `examples/data/sms_sample.tsv` sample (DEC-CLS-3,
    300 lines, CC BY 4.0) at a fixed seed prints the EXACT transcript
    above on the VM interpreter (DEC-CLS-6) -- every loss line, the fitted
    vocabulary size, train/test accuracy to 4 decimals, and the final
    "saved <path>" line. Not a pattern match: a full stdout equality
    check, which is what an exact-accuracy pin actually means. Teeth:
    perturb the model's seeded weight initialisation (or any op in the
    training loop, in a scratch copy) and at least one loss line changes,
    failing this row -- see docs/classifier-app-design.md's "C18 AS
    LANDED" section for the recorded plant."""
    print("\n🔤 Running classifier_train.velo exact-transcript system "
          "test.\n")
    binary_path = str(Path(binary_path).resolve())
    corpus = str((EXAMPLES_DIR / "data" / "sms_sample.tsv").resolve())
    prog = str(EXAMPLES_DIR / "classifier_train.velo")
    tmpdir = common.mkdtemp()
    try:
        out_path = os.path.join(tmpdir, "spam.safetensors")
        cmd = [binary_path, "--quiet", prog, corpus, "--out", out_path,
              "--seed", "7"]
        try:
            r = run_capped(cmd, **TEXT_UTF8,
                               timeout=t(60))
        except subprocess.TimeoutExpired:
            print(f"❌ FAIL: lang_example_classifier_train ({timeout_note(60)})")
            return 1
        want = CLASSIFIER_TRAIN_TRANSCRIPT.format(out_path=out_path)
        got = r.stdout.rstrip("\n")
        ok = (r.returncode == 0 and got == want
              and os.path.exists(out_path))
        print(("✅" if ok else "❌") + " lang_example_classifier_train")
        if not ok:
            print(f"   rc={r.returncode}")
            if got != want:
                diff = "\n".join(difflib.unified_diff(
                    want.splitlines(), got.splitlines(),
                    lineterm="", fromfile="expected", tofile="got"))
                print(f"   --- diff ---\n{diff}")
            if r.stderr.strip():
                print(f"   stderr tail: {r.stderr.strip()[-300:]}")
            return 1
        return 0
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)


def _ws_stream_roundtrip(port, cafile, text):
    """One wss:// round trip against classifier_serve's `/stream` (gitea
    #206 S2): handshake, one masked text frame, read the text reply, send a
    Close and read the peer's Close. Returns (reply_text, close_code), or
    an error string. Only the tiny subset of RFC 6455 the row needs."""
    import base64
    import hashlib
    import ssl
    import struct
    ctx = ssl.create_default_context(cafile=cafile)
    try:
        raw = socket.create_connection(("127.0.0.1", port), timeout=t(5.0))
    except OSError as e:
        return f"connect: {e}"
    try:
        conn = ctx.wrap_socket(raw, server_hostname="localhost")
    except OSError as e:
        raw.close()
        return f"tls: {e}"
    try:
        key = base64.b64encode(os.urandom(16)).decode()
        conn.sendall((f"GET /stream HTTP/1.1\r\nHost: localhost:{port}\r\n"
                      "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                      f"Sec-WebSocket-Key: {key}\r\n"
                      "Sec-WebSocket-Version: 13\r\n\r\n").encode())
        head = b""
        while not head.endswith(b"\r\n\r\n"):
            b = conn.recv(1)
            if not b:
                return f"closed during handshake: {head!r}"
            head += b
        want = base64.b64encode(hashlib.sha1(
            (key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest())
        if not head.startswith(b"HTTP/1.1 101 ") or want not in head:
            return f"bad handshake: {head!r}"

        def send_frame(opcode, payload):
            mask = os.urandom(4)
            body = bytes(c ^ mask[i % 4] for i, c in enumerate(payload))
            n = len(payload)
            hdr = bytes([0x80 | opcode])
            if n < 126:
                hdr += bytes([0x80 | n])
            else:
                hdr += bytes([0x80 | 126]) + struct.pack(">H", n)
            conn.sendall(hdr + mask + body)

        def recv_exact(n):
            out = b""
            while len(out) < n:
                b = conn.recv(n - len(out))
                if not b:
                    raise OSError("eof")
                out += b
            return out

        def recv_frame():
            b0, b1 = recv_exact(2)
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack(">H", recv_exact(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", recv_exact(8))[0]
            return b0 & 0x0F, recv_exact(n)

        send_frame(1, text.encode())
        op, payload = recv_frame()
        if op != 1:
            return f"reply opcode {op}"
        reply = payload.decode()
        send_frame(8, struct.pack(">H", 1000))
        op, payload = recv_frame()
        if op != 8 or len(payload) < 2:
            return f"close opcode {op} payload {payload!r}"
        return (reply, struct.unpack(">H", payload[:2])[0])
    except OSError as e:
        return f"io: {e}"
    finally:
        conn.close()


def run_classifier_serve_test(binary_path, have_tls=True, cc=None,
                              include=None, libs=None, have_ffi=True):
    """gitea #109 classifier epic slice C19: `examples/classifier_serve.velo`
    -- the model `classifier_train.velo` wrote (same corpus, same `--seed 7`
    as `run_classifier_train_test`, so the served answers are the vendored
    sample's own, not a throwaway fixture), served over a REAL TLS listener
    with the checked-in self-signed fixture
    (`tests/fixtures/tls/localhost.{cert,key}.pem`), driven with `curl`
    exactly the way gitea #109's own acceptance criterion states
    ("curl-able") -- the same second, independent client
    `run_http_hello_client_test` already uses `curl` for.

    `serve`'s accept loop is `while True` (no `max_conns`, unlike
    `http.serve`'s own driver): the server never exits on its own, so this
    starts it as a SUBPROCESS, curls it, then TERMINATES it and asserts the
    exit reflects the SIGNAL (143 on POSIX, the graceful stop both the VM
    process and a natively compiled binary install) -- not a fault (a 1, which
    would mean the process crashed on its own before the kill ever landed)
    and not a clean 0 (which would mean `serve`'s infinite loop somehow
    returned).

    Runs the check TWICE -- once against the VM (`--quiet`) and once
    against the NATIVELY COMPILED binary (`--emit-c` + `cc` against this
    build's own static libs, mirroring `tools/parity.sh`'s own recipe) --
    since `examples/classifier_serve.velo` is engineered (D-CS6..D-CS8) to
    lower on BOTH backends; the codegen-parity CASE
    (`classifier_serve_round_trip`, `tests/lang_cases/codegen.velo`) already
    pins the underlying `route`/`classify`/`predict`/`vectorize` shapes
    bit-for-bit between the two backends via `tools/parity.sh`'s own loopback
    mechanism, so THIS row's own job is the thing that pin cannot reach: the
    real example file, its own `main`/argument parsing, a model file loaded
    off disk, and an external `curl` process.

    TWO MODES (gitea #129 S2 / #304 item 2): `--plain` (plain HTTP, no TLS
    context at all) ALWAYS runs when `curl` is on PATH -- including on the
    Windows target under wine, where the host's `curl` reaches the
    `velo.exe` listener on 127.0.0.1 -- and the HTTPS mode runs on top when
    this build has a TLS backend, on either target (the shim's Windows arm
    is gitea #129 S3). The native-backend half needs a host C compiler, so
    it is POSIX-target only.
    Skips VISIBLY (not failed) without `curl` on PATH -- gitea #109's "could
    be coupled with Nginx" acceptance criterion is about capability, not
    about every box having `curl` installed."""
    run_tls = have_tls
    curl = shutil.which("curl")
    if curl is None:
        print("\n🔒 classifier_serve.velo system test skipped "
              "(curl not on PATH).\n")
        return 0

    print("\n🔒 Running classifier_serve.velo end-to-end system test "
          "(both backends).\n")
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

    root = SYSTEM_TEST_DIR.parent.parent
    cert = str((root / "tests" / "fixtures" / "tls" / "localhost.cert.pem")
               .resolve())
    key = str((root / "tests" / "fixtures" / "tls" / "localhost.key.pem")
              .resolve())
    corpus = str((EXAMPLES_DIR / "data" / "sms_sample.tsv").resolve())
    serve_prog = str(EXAMPLES_DIR / "classifier_serve.velo")
    train_prog = str(EXAMPLES_DIR / "classifier_train.velo")

    # One spam and one ham line straight off the vendored corpus (DEC-CLS-3),
    # so the exact scores below are the real model's, not a hand-picked
    # fixture text — and the EXACT `%.4f` scores are themselves an absolute
    # expectation (like every other exact-transcript row this epic pins),
    # measured directly against this seed/corpus rather than assumed.
    spam_text = "free entry to win a brand new car text win now"
    ham_text = "lets catch up over coffee this week"
    # BOTH SCORES MOVED WITH gitea #174 (DEC-T-BCAST), deliberately: the
    # model the trainer writes now has a TRAINED bias rather than one frozen
    # at zero (`examples/classifier_train.velo`'s D-CT8), so this is a
    # different, better-fit model answering — and `predict` reads the bias
    # by singleton-axis broadcast, the statement that was unwritable before.
    # 0.9524 -> 0.9536 and 0.0460 -> 0.0417, both further from the 0.5
    # boundary; the LABELS are unchanged.
    want_spam = '{"label":"spam","score":0.9536}'
    want_ham = '{"label":"ham","score":0.0417}'

    def curl_args(tls, port, path):
        """The scheme-dependent head of every curl call: `--cacert` + https
        for the TLS mode, a bare http URL for `--plain`."""
        if tls:
            return (["--cacert", cert], f"https://127.0.0.1:{port}{path}")
        return ([], f"http://127.0.0.1:{port}{path}")

    def curl_post(tls, port, path, body):
        extra, url = curl_args(tls, port, path)
        r = run_capped(
            [curl, "-s", "-o", "-", "-w", "\\n%{http_code}"] + extra
            + ["--max-time", "3", "-d", body, url],
            **TEXT_UTF8)
        return r.stdout

    def curl_get(tls, port, path):
        extra, url = curl_args(tls, port, path)
        r = run_capped(
            [curl, "-s", "-o", "-", "-w", "\\n%{http_code}"] + extra
            + ["--max-time", "3", url],
            **TEXT_UTF8)
        return r.stdout

    def wait_for_port(tls, port, timeout=10.0):
        """(Plain mode answers as soon as it listens; the rest of this
        applies to TLS.) A TLS listener does not answer a raw connect
        usefully until the server has reached `listen()` — retry a real
        TLS request instead of a bare TCP connect (which would succeed against a half-started
        process on some kernels' accept-queue backlog)."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            out = curl_get(tls, port, "/classify")
            lines = out.strip().splitlines()
            # "000" is curl's OWN %{http_code} for "never got a response"
            # (connection refused/reset/timed out) -- a non-empty STRING
            # that is not evidence of anything listening yet. Retrying on
            # it (rather than treating any non-empty output as "started")
            # is load-bearing: without it, this returns True on the very
            # FIRST attempt (curl always emits SOMETHING for -w), and every
            # request that follows races the server's own startup instead
            # of waiting for it.
            if lines and lines[-1] != "000":
                return True
            time.sleep(0.1)
        return False

    def run_one_backend(label, cmd, run_dir=None, tls=True):
        port = _free_tcp_port()
        mode_args = (["--cert", cert, "--key", key] if tls else ["--plain"])
        proc = subprocess.Popen(
            cmd + [train_out, "--port", str(port)] + mode_args,
            cwd=run_dir, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            **TEXT_UTF8)
        try:
            started = wait_for_port(tls, port)
            check(f"classifier_serve_{label}_started", started,
                  detail="server never answered a request")
            if started:
                spam_out = curl_post(tls, port, "/classify",
                                     f'{{"text":"{spam_text}"}}')
                check(f"classifier_serve_{label}_spam",
                      spam_out.strip().splitlines()[:1] == [want_spam]
                      if spam_out.strip() else False,
                      detail=f"got {spam_out!r}")
                ham_out = curl_post(tls, port, "/classify",
                                    f'{{"text":"{ham_text}"}}')
                check(f"classifier_serve_{label}_ham",
                      ham_out.strip().splitlines()[:1] == [want_ham]
                      if ham_out.strip() else False,
                      detail=f"got {ham_out!r}")
                notfound = curl_get(tls, port, "/nope")
                check(f"classifier_serve_{label}_404",
                      notfound.strip().splitlines()[-1:] == ["404"],
                      detail=f"got {notfound!r}")
                wrongmethod = curl_get(tls, port, "/classify")
                check(f"classifier_serve_{label}_405",
                      wrongmethod.strip().splitlines()[-1:] == ["405"],
                      detail=f"got {wrongmethod!r}")
                if tls:
                    # gitea #206 S2: `GET /stream` as a wss:// WebSocket,
                    # driven by a hand-rolled RFC 6455 client (stdlib ssl +
                    # socket, no extra package): the spam line in as a
                    # masked text frame, its JSON prediction out as one
                    # text frame, then a Close answered with a Close.
                    got = _ws_stream_roundtrip(port, cert, spam_text)
                    check(f"classifier_serve_{label}_stream",
                          got == (want_spam, 1000),
                          detail=f"got {got!r}")
        finally:
            proc.terminate()
            try:
                rc = proc.wait(timeout=t(5.0))
            except subprocess.TimeoutExpired:
                proc.kill()
                rc = proc.wait()
            # POSIX stops gracefully: 143. Wine's wrapper `exec`s a wine64
            # that dies of the real SIGTERM before any handler: -15. On REAL
            # Windows Popen.terminate() is TerminateProcess(h, 1), so 1: still
            # "killed from outside", never the 0 of a loop that returned.
            if common.HOST_WINE:
                want_rc = -15
            else:
                want_rc = 1 if common.TARGET_WINDOWS else 143
            check(f"classifier_serve_{label}_exit_is_signal", rc == want_rc,
                  detail=f"server exit code {rc} (own output: "
                         f"{(proc.stdout.read() if proc.stdout else '')!r})")

    tmpdir = common.mkdtemp()
    try:
        train_out = os.path.join(tmpdir, "spam.safetensors")
        tr = run_capped(
            [binary_path, "--quiet", train_prog, corpus, "--out", train_out,
             "--seed", "7"],
            **TEXT_UTF8, timeout=t(60))
        check("classifier_serve_model_trained",
              tr.returncode == 0 and os.path.exists(train_out),
              detail=f"train rc={tr.returncode}: {tr.stderr.strip()[:300]}")
        if tr.returncode == 0 and os.path.exists(train_out):
            # (mode label prefix, tls?) -- plain first: it needs no TLS
            # backend, so it runs on every build.
            modes = [("plain_", False)] + ([("", True)] if run_tls else [])
            if not run_tls:
                print("   (HTTPS mode skipped: no TLS backend in this build "
                      "-- plain HTTP still runs)")

            # Backend 1: the VM interpreter. Its HTTPS mode needs libffi:
            # the VM reaches the `tls` module's shim through @extern.
            if run_tls and not have_ffi:
                print("   (VM HTTPS mode skipped: no libffi in this build)")
            for prefix, tls in modes:
                if tls and not have_ffi:
                    continue
                run_one_backend(prefix + "vm",
                                [binary_path, "--quiet", serve_prog], tls=tls)

            # Backend 2: natively compiled -- --emit-c, compile against
            # THIS build's own static libs (`libs`, the same ones
            # run_codegen_parity_tests receives from CMake), run the
            # resulting binary. Skipped (not failed) when this
            # configuration cannot build one (no cc/no velo libs — the
            # same gate run_codegen_parity_tests already uses).
            lib_files = [p for p in (libs or "").split(";") if p]
            if common.TARGET_WINDOWS:
                print("   (native-backend half skipped on the Windows target: "
                      "no host C compiler for the cross build)")
            elif not cc or not include or not lib_files:
                print("   (no C compiler/velo libs configured for this "
                      "run — native-backend half skipped, not failed)")
            else:
                emit = run_capped([binary_path, "--emit-c", serve_prog],
                                      **TEXT_UTF8,
                                      timeout=t(30))
                if emit.returncode != 0:
                    check("classifier_serve_native_emits", False,
                          detail=emit.stderr.strip()[:300])
                else:
                    run_dir = common.mkdtemp()
                    try:
                        src = os.path.join(run_dir, "serve.c")
                        with open(src, "w", encoding="utf-8") as f:
                            f.write(emit.stdout)
                            f.write(CODEGEN_DRIVER.read_text())
                        exe = os.path.join(run_dir, "serve_bin")
                        extra_libs = _extern_link_libs(binary_path,
                                                       serve_prog)
                        extra_inc = _extern_include_flags(binary_path,
                                                          serve_prog)
                        codegen_cflags = _load_codegen_cflags()
                        comp = run_capped(
                            [cc] + codegen_cflags + ["-I", include]
                            + extra_inc + [src] + lib_files
                            + ["-lm", "-lpthread"] + extra_libs
                            + ["-o", exe],
                            **TEXT_UTF8, timeout=t(60))
                        if comp.returncode != 0:
                            check("classifier_serve_native_compiles", False,
                                  detail=comp.stderr.strip()[:400])
                        else:
                            for prefix, tls in modes:
                                run_one_backend(prefix + "native", [exe],
                                                run_dir=run_dir, tls=tls)
                    finally:
                        shutil.rmtree(run_dir, ignore_errors=True)
    finally:
        shutil.rmtree(tmpdir, ignore_errors=True)

    print(f"\n📊 classifier_serve.velo Test Summary: failures={failures}.")
    return 1 if failures else 0
