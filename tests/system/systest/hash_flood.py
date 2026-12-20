# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Hash flooding (docs/security-hashing.md, gitea #1942): keys chosen to
share one home slot under the unkeyed FAST hash stay near O(n) at the keyed
levels, on both backends, CPU-bounded and caged.

The keys are preimages of the splitmix64 finaliser (the FAST int hash):
`unmix(i << 24)` hashes to a value whose low 24 bits are zero, so at FAST
every key lands on one home slot of any index up to 2^24 slots. A
hand-written `__hash__` (`return self.id`) is used as it is at FAST and
post-mixed through the same int hash at the keyed levels, so the struct rows
feed `i << 24`, which floods a struct-keyed dict at FAST. With the probe guard
off, FAST takes over 70 s of CPU on 200k such keys (the VM, Debug); PROCESS
and CONTAINER take about 2 s. Each run's CPU time (getrusage of the reaped
child) must stay under a budget far below the quadratic cost.

Also here, because these rows build native programs: `velo --emit-exe
--hash=` bakes the program's default level, which VELO_HASH overrides when
it runs (R202).
"""

import os
try:
    import resource
except ImportError:  # Windows: the group skips there
    resource = None
from pathlib import Path

from . import common
from .common import (SYSTEM_TEST_DIR, TEXT_UTF8, _caged, _mem_capped,
                     mkdtemp, rmtemp, run_capped, t)

FLOOD = SYSTEM_TEST_DIR / "fixtures" / "hash_flood.velo"
HASH_KEY = SYSTEM_TEST_DIR / "fixtures" / "hash_key.velo"
HASH_PARITY = SYSTEM_TEST_DIR / "fixtures" / "hash_parity.velo"
KEYS = 200000
# CPU seconds per run: the keyed runs take about 2 s (VM) and 0.2 s
# (native); a quadratic run takes over 70 s on the VM.
BUDGET = {"vm": 30.0, "native": 10.0}
_M = (1 << 64) - 1


def _unxorshift(y, s):
    x = y
    for _ in range(64 // s + 1):
        x = y ^ (x >> s)
    return x & _M


def unmix(h):
    """The splitmix64 finaliser's inverse (velo_hash_mix64, velo/hashkey.h):
    the int whose FAST hash is @p h, as a signed 64-bit value."""
    x = _unxorshift(h, 31)
    x = (x * pow(0x94d049bb133111eb, -1, 1 << 64)) & _M
    x = _unxorshift(x, 27)
    x = (x * pow(0xbf58476d1ce4e5b9, -1, 1 << 64)) & _M
    x = _unxorshift(x, 30)
    x = (x - 0x9e3779b97f4a7c15) & _M
    return x - (1 << 64) if x >= 1 << 63 else x


def _mix64(v):
    """velo_hash_mix64 (velo/hashkey.h): the FAST int hash of @p v."""
    x = ((v & _M) + 0x9e3779b97f4a7c15) & _M
    x = ((x ^ (x >> 30)) * 0xbf58476d1ce4e5b9) & _M
    x = ((x ^ (x >> 27)) * 0x94d049bb133111eb) & _M
    x ^= x >> 31
    return x - (1 << 64) if x >= 1 << 63 else x


def _child_cpu():
    r = resource.getrusage(resource.RUSAGE_CHILDREN)
    return r.ru_utime + r.ru_stime


def run_hash_flood_tests(binary_path, cc):
    """The flood rows and the --emit-exe --hash rows."""
    if common.TARGET_WINDOWS or resource is None:
        print("⏭️  hash flood tests skipped (they read a child's CPU time "
              "through getrusage)")
        return 0
    env = {k: v for k, v in os.environ.items()
           if k not in ("VELO_HASH", "VELO_HASH_SEED", "VELO_OUTPUT")}
    if cc:
        env["VELO_CC"] = cc
    binary_path = os.path.abspath(binary_path)
    failures = 0

    def report(name, ok, detail=""):
        nonlocal failures
        print(("✅" if ok else "❌") + f" {name}")
        if not ok:
            failures += 1
            print(f"   {detail}")

    def run(argv, cwd, extra=None, stdin_text=None, timeout=120):
        e = dict(env)
        e.update(extra or {})
        return run_capped(_caged(argv), cwd=cwd, env=e, input=stdin_text,
                          timeout=t(timeout), **TEXT_UTF8, **_mem_capped())

    ids = "".join(f"{unmix(i << 24)}\n" for i in range(1, KEYS + 1))
    raw = "".join(f"{i << 24}\n" for i in range(1, KEYS + 1))
    want = f"{KEYS} {KEYS}\n"
    tmpdir = mkdtemp(prefix="velo_hash_flood_")
    tmp = Path(tmpdir)
    try:
        exe = tmp / "flood"
        b = run([binary_path, "--quiet", "--emit-exe", "-o", str(exe),
                 str(FLOOD)], tmp, timeout=300)
        native = b.returncode == 0 and exe.is_file()
        report("hash_flood_builds_natively", native,
               f"build rc={b.returncode}; stderr tail: {b.stderr[-400:]}")
        for backend in ("vm", "native"):
            if backend == "native" and not native:
                continue
            argv = ([str(exe)] if backend == "native"
                    else [binary_path, "--quiet", str(FLOOD)])
            for level in ("fast", "process", "container"):
                for kind in ("int", "struct"):
                    name = f"hash_flood_{kind}_{level}_{backend}"
                    before = _child_cpu()
                    r = run(argv, tmp, {"VELO_HASH": level},
                            stdin_text=f"{kind}\n{raw if kind == 'struct' else ids}")
                    cpu = _child_cpu() - before
                    report(name, r.returncode == 0 and r.stdout == want
                           and cpu < BUDGET[backend],
                           f"rc={r.returncode} stdout={r.stdout[:80]!r} "
                           f"cpu={cpu:.2f}s (budget {BUDGET[backend]}s); "
                           f"stderr tail: {r.stderr[-300:]}")

        # The VM and a native program agree at every level on counts,
        # membership and hash() values, and FAST's int hash is the
        # splitmix64 finaliser itself (the int step is the identity there).
        pexe = tmp / "hash_parity"
        pb = run([binary_path, "--quiet", "--emit-exe", "-o", str(pexe),
                  str(HASH_PARITY)], tmp, timeout=300)
        if pb.returncode != 0 or not pexe.is_file():
            report("hash_parity_builds_natively", False,
                   f"build rc={pb.returncode}; stderr: {pb.stderr[-400:]}")
        else:
            counts = "200 200 200 59700 300 5"
            for level in ("fast", "process", "container"):
                extra = {"VELO_HASH": level, "VELO_HASH_SEED": "7"}
                vm = run([binary_path, "--quiet", str(HASH_PARITY)], tmp,
                         extra)
                nat = run([str(pexe)], tmp, extra)
                lines = vm.stdout.splitlines()
                ok = (vm.returncode == 0 and nat.returncode == 0
                      and vm.stdout == nat.stdout and len(lines) == 2
                      and lines[0] == counts)
                if level == "fast" and ok:
                    ok = lines[1] == (f"{_mix64(5)} {_mix64(-7)} "
                                      f"{_mix64(5)}")
                report(f"hash_parity_{level}", ok,
                       f"vm={vm.stdout!r} native={nat.stdout!r} "
                       f"rc={vm.returncode}/{nat.returncode}; stderr tail: "
                       f"{vm.stderr[-200:]} {nat.stderr[-200:]}")

        # --emit-exe --hash=: the build's level, unless VELO_HASH names one.
        def vm_hashes(level):
            r = run([binary_path, "--quiet", f"--hash={level}",
                     "--hash-seed=7", str(HASH_KEY)], tmp)
            return r.stdout if r.returncode == 0 else None

        hk = tmp / "hash_key"
        b = run([binary_path, "--quiet", "--emit-exe", "--hash=container",
                 "-o", str(hk), str(HASH_KEY)], tmp, timeout=300)
        if b.returncode != 0 or not hk.is_file():
            report("hash_level_baked_by_emit_exe", False,
                   f"build rc={b.returncode}; stderr: {b.stderr[-400:]}")
            return 1 if failures else 0
        seeded = {"VELO_HASH_SEED": "7"}
        baked = run([str(hk)], tmp, seeded)
        over = run([str(hk)], tmp, {**seeded, "VELO_HASH": "fast"})
        vc, vf = vm_hashes("container"), vm_hashes("fast")
        report("hash_level_baked_by_emit_exe",
               baked.returncode == 0 and vc is not None
               and baked.stdout == vc,
               f"native={baked.stdout!r} vm={vc!r}")
        report("hash_level_baked_yields_to_velo_hash",
               over.returncode == 0 and vf is not None and over.stdout == vf,
               f"native={over.stdout!r} vm={vf!r}")
    finally:
        rmtemp(tmpdir)
    return 1 if failures else 0
