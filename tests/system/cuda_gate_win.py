#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The CUDA gate on Windows, ctest case `cuda_gate` there (tools/cuda_gate.sh
is the POSIX one).

Usage: cuda_gate_win.py <velo-binary> <have-cuda 0|1>

The VM legs only: examples/cuda_hello.velo and the NVRTC compile-error row
must exit 0 and print every line of tests/system/scripts/cuda_gate.expected
(the one copy of the values), and cuda_hello must still compute them with the
PTX JIT and its cache off (the cubin leg: only machine code for the device
loads). The native legs need the codegen-parity harness, which is POSIX-only.

Exit 77 (ctest SKIP_RETURN_CODE): CMake found no CUDA, or a program's own
run-time probe found no usable GPU.
"""

import os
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
PROGRAMS = [ROOT / "examples" / "cuda_hello.velo",
            ROOT / "tests" / "system" / "scripts" / "cuda_compile_error.velo"]
EXPECTED = ROOT / "tests" / "system" / "scripts" / "cuda_gate.expected"
SKIP = 77


def run(velo, prog, env_extra=None):
    """`velo --quiet <prog>`: (exit status, stdout + stderr)."""
    env = dict(os.environ)
    env.update(env_extra or {})
    try:
        res = run_capped([velo, "--quiet", str(prog)], env=env, timeout=240,
                         **TEXT_UTF8)
    except Exception as exc:  # the clock or the output bound
        return None, f"{prog.name}: {type(exc).__name__}: {exc}\n"
    return res.returncode, res.stdout + res.stderr


def main():
    if len(sys.argv) != 3:
        print("usage: cuda_gate_win.py <velo-binary> <have-cuda 0|1>",
              file=sys.stderr)
        return 2
    velo, have_cuda = sys.argv[1], sys.argv[2]
    if have_cuda != "1":
        print("cuda_gate: SKIP (CMake found no CUDA: cuda + nvrtc + headers)")
        return SKIP
    out = ""
    for prog in PROGRAMS:
        rc, text = run(velo, prog)
        print(text, end="")
        if rc == SKIP and prog is PROGRAMS[0]:
            print("cuda_gate: SKIP (no usable GPU: cuda_hello exited 77)")
            return SKIP
        if rc != 0:
            print(f"cuda_gate: FAIL ({prog.name} exited {rc})")
            return 1
        out += text
    want = [ln for ln in EXPECTED.read_text(encoding="utf-8").splitlines()
            if ln and not ln.startswith("#")]
    if not want:
        print(f"cuda_gate: FAIL (no expected lines in {EXPECTED.name})")
        return 1
    fail = 0
    for line in want:
        if line not in out:
            print(f"cuda_gate: FAIL (missing: {line})")
            fail = 1
    if fail:
        return 1
    rc, text = run(velo, PROGRAMS[0],
                   {"CUDA_CACHE_DISABLE": "1", "CUDA_DISABLE_PTX_JIT": "1"})
    print(text, end="")
    if rc != 0 or "checked 1048576 elements on the GPU: 0 wrong" not in text:
        print(f"cuda_gate: FAIL (the cubin leg: no PTX JIT; exit {rc})")
        return 1
    print("cuda_gate: OK (the VM legs, exact values; native legs POSIX-only)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
