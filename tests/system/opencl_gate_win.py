#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The OpenCL gate on Windows, ctest case `opencl_gate` there
(tools/opencl_gate.sh is the POSIX one).

Usage: opencl_gate_win.py <velo-binary> <have-opencl 0|1>

The VM legs only, on EVERY OpenCL device: examples/opencl_hello.velo and the
build-log row run with the device number as their argument, and each device's
output must hold every line of tests/system/scripts/opencl_gate.expected (the
one copy of the values). Device 0's output says how many devices there are.
The native legs need the codegen-parity harness, which is POSIX-only.

Exit 77 (ctest SKIP_RETURN_CODE): CMake found no OpenCL, or opencl_hello's
own run-time probe found no platform or device.
"""

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from systest.common import TEXT_UTF8, run_capped  # noqa: E402

# Under ctest stdout is a pipe in the locale code page; the echoed child output
# is UTF-8 (run_tests.py's rule).
for _stream in (sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except (AttributeError, ValueError):
        pass

ROOT = Path(__file__).resolve().parents[2]
PROGRAMS = [ROOT / "examples" / "opencl_hello.velo",
            ROOT / "tests" / "system" / "scripts" / "opencl_compile_error.velo",
            ROOT / "tests" / "system" / "scripts" / "opencl_refcounts.velo"]
EXPECTED = ROOT / "tests" / "system" / "scripts" / "opencl_gate.expected"
SKIP = 77


def run(velo, prog, device):
    """`velo --quiet <prog> <device>`: (exit status, stdout + stderr)."""
    try:
        res = run_capped([velo, "--quiet", str(prog), str(device)],
                         timeout=240, **TEXT_UTF8)
    except Exception as exc:  # the clock or the output bound
        return None, f"{prog.name}: {type(exc).__name__}: {exc}\n"
    return res.returncode, res.stdout + res.stderr


def one_device(velo, device, want):
    """All programs on `device`: (status, opencl_hello's output), status
    0 ok, 1 fail, SKIP when opencl_hello skipped."""
    out = ""
    first = ""
    for prog in PROGRAMS:
        rc, text = run(velo, prog, device)
        print(text, end="")
        if rc == SKIP and prog is PROGRAMS[0]:
            return SKIP, text
        if rc != 0:
            print(f"opencl_gate: FAIL (device {device}: {prog.name} "
                  f"exited {rc})")
            return 1, text
        if prog is PROGRAMS[0]:
            first = text
        out += text
    status = 0
    for line in want:
        if line not in out:
            print(f"opencl_gate: FAIL (device {device}, missing: {line})")
            status = 1
    return status, first


def main():
    if len(sys.argv) != 3:
        print("usage: opencl_gate_win.py <velo-binary> <have-opencl 0|1>",
              file=sys.stderr)
        return 2
    velo, have_opencl = sys.argv[1], sys.argv[2]
    if have_opencl != "1":
        print("opencl_gate: SKIP (CMake found no OpenCL: OpenCL.lib + "
              "<CL/cl.h>)")
        return SKIP
    want = [ln for ln in EXPECTED.read_text(encoding="utf-8").splitlines()
            if ln and not ln.startswith("#")]
    if not want:
        print(f"opencl_gate: FAIL (no expected lines in {EXPECTED.name})")
        return 1
    status, first = one_device(velo, 0, want)
    if status == SKIP:
        print("opencl_gate: SKIP (no OpenCL device: opencl_hello exited 77)")
        return SKIP
    if status != 0:
        return 1
    m = re.search(r"^device 0 of (\d+): ", first, re.MULTILINE)
    if m is None:
        print("opencl_gate: FAIL (opencl_hello did not say how many devices)")
        return 1
    count = int(m.group(1))
    for device in range(1, count):
        status, _ = one_device(velo, device, want)
        if status != 0:
            if status == SKIP:
                print(f"opencl_gate: FAIL (device {device} vanished: rc 77)")
            return 1
    print(f"opencl_gate: OK ({count} device(s), the VM legs, exact values; "
          "native legs POSIX-only)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
