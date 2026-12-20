# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Run profiles (docs/profile-design.md, gitea #2030): `--profile` and
VELO_PROFILE name the profile a program sees through `sys.profile()` on both
backends, the command line wins over the environment, a malformed variable is
reported and ignored, `velo --emit-exe --profile=` bakes the program's
default, which VELO_PROFILE overrides, and each profile names a hash level
that `--hash` / VELO_HASH (and a baked `--hash`) override.

A run prints `<profile> <hash("velo")> <hash(12345)>` under VELO_HASH_SEED=7,
so two runs at one hash level print the same hashes and runs at two levels
differ (fast ignores the key; container hashes an int by SipHash).
"""

import os
from pathlib import Path

from . import common
from .common import (SYSTEM_TEST_DIR, TEXT_UTF8, _caged, _mem_capped,
                     mkdtemp, rmtemp, run_capped, t)

PROG = SYSTEM_TEST_DIR / "fixtures" / "profile.velo"
# One @test that passes only under --profile=hardened.
TEST_PROG = SYSTEM_TEST_DIR / "fixtures" / "profile_test" / "profile_test.velo"


def run_profile_tests(binary_path, cc):
    """The profile rows: the VM, then a native build of the same fixture."""
    env = {k: v for k, v in os.environ.items()
           if k not in ("VELO_HASH", "VELO_HASH_SEED", "VELO_PROFILE",
                        "VELO_OUTPUT")}
    env["VELO_HASH_SEED"] = "7"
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

    def run(argv, cwd, extra=None, timeout=60):
        e = dict(env)
        e.update(extra or {})
        return run_capped(_caged(argv), cwd=cwd, env=e, timeout=t(timeout),
                          **TEXT_UTF8, **_mem_capped())

    def out(r):
        return r.stdout.split() if r.returncode == 0 else None

    tmpdir = mkdtemp(prefix="velo_profile_")
    tmp = Path(tmpdir)
    try:
        def vm(*args, extra=None):
            return run([binary_path, "--quiet", *args, str(PROG)], tmp, extra)

        # The hashes of each level, named by --hash alone.
        level = {w: out(vm(f"--hash={w}")) for w in
                 ("fast", "process", "container")}
        hashes = {w: (v[1:] if v else None) for w, v in level.items()}
        report("profile_hash_levels_differ",
               None not in hashes.values()
               and len({tuple(h) for h in hashes.values()}) == 3,
               f"hashes={hashes}")
        want_level = {"hardened": "container", "default": "process",
                      "trusted": "fast"}

        # VM: the option and the variable each name the profile and its
        # hash level; no profile is `default`.
        none = out(vm())
        report("profile_default_when_unnamed_vm",
               none is not None and none[0] == "default"
               and none[1:] == hashes["process"], f"got={none}")
        for word, lvl in want_level.items():
            o = out(vm(f"--profile={word}"))
            report(f"profile_option_{word}_vm",
                   o is not None and o[0] == word and o[1:] == hashes[lvl],
                   f"got={o} want {word} at {lvl}")
            e = out(vm(extra={"VELO_PROFILE": word}))
            report(f"profile_variable_{word}_vm",
                   e is not None and e[0] == word and e[1:] == hashes[lvl],
                   f"got={e} want {word} at {lvl}")

        both = out(vm("--profile=trusted", extra={"VELO_PROFILE": "hardened"}))
        report("profile_option_wins_over_variable_vm",
               both is not None and both[0] == "trusted"
               and both[1:] == hashes["fast"], f"got={both}")
        oh = out(vm("--profile=hardened", "--hash=fast"))
        report("profile_hash_option_wins_vm",
               oh is not None and oh[0] == "hardened"
               and oh[1:] == hashes["fast"], f"got={oh}")
        eh = out(vm("--profile=trusted", extra={"VELO_HASH": "container"}))
        report("profile_hash_variable_wins_vm",
               eh is not None and eh[0] == "trusted"
               and eh[1:] == hashes["container"], f"got={eh}")

        bad = vm(extra={"VELO_PROFILE": "strict"})
        warned = bad.stderr.count("VELO_PROFILE must be")
        # Exactly once, on an accelerated build too (its startup re-exec
        # runs before the variable is read).
        report("profile_variable_malformed_warns",
               out(bad) is not None and out(bad)[0] == "default"
               and warned == 1,
               f"rc={bad.returncode} warnings={warned} "
               f"stderr tail: {bad.stderr[-300:]}")
        refused = vm("--profile=strict")
        report("profile_option_malformed_is_refused",
               refused.returncode != 0 and refused.stdout == ""
               and "invalid value for --profile" in refused.stderr,
               f"rc={refused.returncode} stderr tail: {refused.stderr[-300:]}")

        if common.TARGET_WINDOWS:
            print("⏭️  profile native rows skipped (--emit-exe needs a POSIX "
                  "or an MSVC build; the VM rows ran)")
            return 1 if failures else 0
        # Native: --emit-exe --profile= bakes the default, VELO_PROFILE
        # overrides it, a baked --hash wins over the baked profile's level.
        exe = tmp / "profile_hardened"
        b = run([binary_path, "--quiet", "--emit-exe", "--profile=hardened",
                 "-o", str(exe), str(PROG)], tmp,
                {"VELO_PROFILE": "trusted"}, timeout=300)
        if b.returncode != 0 or not exe.is_file():
            report("profile_baked_by_emit_exe", False,
                   f"build rc={b.returncode}; stderr: {b.stderr[-400:]}")
            return 1
        baked = out(run([str(exe)], tmp))
        report("profile_baked_by_emit_exe",
               baked is not None and baked[0] == "hardened"
               and baked[1:] == hashes["container"], f"got={baked}")
        over = out(run([str(exe)], tmp, {"VELO_PROFILE": "trusted"}))
        report("profile_baked_yields_to_velo_profile",
               over is not None and over[0] == "trusted"
               and over[1:] == hashes["fast"], f"got={over}")
        # An inherited VELO_PROFILE is the build's environment, not a baked
        # profile: the program runs as `default` without one.
        plain = tmp / "profile_plain"
        b = run([binary_path, "--quiet", "--emit-exe", "-o", str(plain),
                 str(PROG)], tmp, {"VELO_PROFILE": "trusted"}, timeout=300)
        unbaked = out(run([str(plain)], tmp))
        report("profile_variable_not_baked_by_emit_exe",
               b.returncode == 0 and unbaked is not None
               and unbaked[0] == "default"
               and unbaked[1:] == hashes["process"],
               f"build rc={b.returncode} got={unbaked}")
        p = out(run([str(plain)], tmp, {"VELO_PROFILE": "hardened"}))
        report("profile_variable_native",
               b.returncode == 0 and p is not None and p[0] == "hardened"
               and p[1:] == hashes["container"],
               f"build rc={b.returncode} got={p}")
        hx = tmp / "profile_hash"
        b = run([binary_path, "--quiet", "--emit-exe", "--profile=trusted",
                 "--hash=container", "-o", str(hx), str(PROG)], tmp,
                timeout=300)
        h = out(run([str(hx)], tmp))
        report("profile_baked_hash_wins_over_baked_profile",
               b.returncode == 0 and h is not None and h[0] == "trusted"
               and h[1:] == hashes["container"],
               f"build rc={b.returncode} got={h}")

        # `velo --test --native` runs its native runner under velo's
        # profile: the fixture's one test passes only when it is hardened.
        def native_test(word):
            return run([binary_path, "--quiet", "--test", "--native",
                        f"--profile={word}", str(TEST_PROG)], tmp,
                       timeout=300)
        th, tt = native_test("hardened"), native_test("trusted")
        report("profile_reaches_the_native_test_runner",
               th.returncode == 0 and "1 passed" in th.stdout
               and tt.returncode != 0 and "1 failed" in tt.stdout,
               f"hardened rc={th.returncode} out={th.stdout[-200:]!r}; "
               f"trusted rc={tt.returncode} out={tt.stdout[-200:]!r}")
    finally:
        rmtemp(tmpdir)
    return 1 if failures else 0
