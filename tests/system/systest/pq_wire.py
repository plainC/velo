# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""System-test group pq_wire: the `pq` module against a FAKE PostgreSQL
server, so the single-row-mode surface (set_single_row_mode) is pinned
without a database on the box.

The server is a thread of this runner speaking just enough of the v3
wire protocol: startup, AuthenticationOk, ReadyForQuery, and a simple
`Query` whose text `rowsN` answers a one-column RowDescription, N
DataRows ("1".."N"), CommandComplete and ReadyForQuery. It listens on
port 0 (the port is substituted into the fixture), every read is
size-capped, and every socket carries a clock.
"""

import os
import socket
import struct
import threading
from pathlib import Path

from . import common
from .common import SYSTEM_TEST_DIR, TEXT_UTF8, run_capped, t

PQ_WIRE_FIXTURE = SYSTEM_TEST_DIR / "scripts" / "pq_single_row.velo"

# A message is at most this long on the fake wire; the client's startup
# packet and queries are far smaller.
_MAX_MSG = 64 * 1024


def _msg(tag, body=b""):
    return tag + struct.pack(">I", len(body) + 4) + body


def _read_exact(conn, n):
    buf = b""
    while len(buf) < n:
        chunk = conn.recv(n - len(buf))
        if not chunk:
            return None
        buf += chunk
    return buf


def _read_startup(conn):
    """The untagged startup packet, after any SSL/GSS refusals."""
    while True:
        head = _read_exact(conn, 4)
        if head is None:
            return False
        (length,) = struct.unpack(">I", head)
        if length < 8 or length > _MAX_MSG:
            return False
        body = _read_exact(conn, length - 4)
        if body is None:
            return False
        (code,) = struct.unpack(">I", body[:4])
        if code in (80877103, 80877104):  # SSLRequest, GSSENCRequest
            conn.sendall(b"N")
            continue
        return code == 196608


def _serve_query(conn, sql):
    if not sql.startswith("rows"):
        conn.sendall(_msg(b"E", b"SERROR\0C42601\0Mbad\0\0") +
                     _msg(b"Z", b"I"))
        return
    n = int(sql[4:])
    out = [_msg(b"T", struct.pack(">H", 1) + b"n\0" +
                struct.pack(">IHIhIH", 0, 0, 23, 4, 0xFFFFFFFF, 0))]
    for i in range(1, n + 1):
        v = str(i).encode()
        out.append(_msg(b"D", struct.pack(">HI", 1, len(v)) + v))
        if len(out) >= 64:
            conn.sendall(b"".join(out))
            out = []
    out.append(_msg(b"C", b"SELECT %d\0" % n))
    out.append(_msg(b"Z", b"I"))
    conn.sendall(b"".join(out))


def _handle(conn):
    conn.settimeout(t(20.0))
    try:
        if not _read_startup(conn):
            return
        conn.sendall(_msg(b"R", struct.pack(">I", 0)) + _msg(b"Z", b"I"))
        while True:
            head = _read_exact(conn, 5)
            if head is None or head[:1] == b"X":
                return
            (length,) = struct.unpack(">I", head[1:])
            if length < 4 or length > _MAX_MSG:
                return
            body = _read_exact(conn, length - 4) if length > 4 else b""
            if body is None:
                return
            if head[:1] == b"Q":
                _serve_query(conn, body.rstrip(b"\0").decode())
    except (OSError, ValueError):
        pass
    finally:
        conn.close()


def _have_libpq():
    try:
        import ctypes.util
        return ctypes.util.find_library("pq") is not None
    except Exception:
        return False


def run_pq_wire_tests(binary_path, have_ffi=True):
    """Run the single-row fixture against the fake server; return the
    failure count."""
    print("\n🐘 Running pq fake-server system tests.\n")
    if not have_ffi:
        print("SKIP pq_wire: this build has no libffi")
        return 0
    if common.TARGET_WINDOWS or not _have_libpq():
        print("SKIP pq_wire: needs a host libpq")
        return 0
    failures = 0
    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    listener.bind(("127.0.0.1", 0))
    listener.listen(4)
    listener.settimeout(t(1.0))
    port = listener.getsockname()[1]
    stop = threading.Event()

    def accept_loop():
        while not stop.is_set():
            try:
                c, _ = listener.accept()
            except socket.timeout:
                continue
            except OSError:
                return
            threading.Thread(target=_handle, args=(c,), daemon=True).start()

    th = threading.Thread(target=accept_loop, daemon=True)
    th.start()
    tmpdir = common.mkdtemp()
    try:
        prog = os.path.join(tmpdir, "pq_single_row.velo")
        text = Path(PQ_WIRE_FIXTURE).read_text()
        Path(prog).write_text(text.replace("@PORT@", str(port)))
        res = run_capped([str(Path(binary_path).resolve()), "--quiet",
                          "--extern-schedulers", "1", prog],
                         timeout=t(60.0), **TEXT_UTF8)
        want = [
            "single_ok=True",
            "row=1 status=9 n=1 v=1",
            "row=2 status=9 n=1 v=2",
            "row=3 status=9 n=1 v=3",
            "end status=2 n=0",
            "late_ok=False",
            "plain status=2 n=3 last=3",
            "bounded_ok=True",
            "got=2 status=9",
            "done",
        ]
        got = res.stdout.splitlines()
        ok = res.returncode == 0 and got == want
        print(("✅" if ok else "❌") + " pq_single_row")
        if not ok:
            failures += 1
            print(f"   exit {res.returncode}\n   want {want}\n   got  {got}\n"
                  f"   {res.stderr[:400]}")
    finally:
        stop.set()
        listener.close()
        th.join(timeout=t(5.0))
        common.rmtemp(tmpdir)
    return failures
