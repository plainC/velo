#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""tools/parity.sh's twin for an MSVC-built velo on Windows.

Emit C for each program, compile it with cl (tests/system/systest/msvc.py:
the compiler, its environment, tools/codegen_parity_msvc.cflags and the CRT),
run it and the VM on the same arguments and stdin, and compare stdout, exit
status and the fault line, exactly as parity.sh does in its default (exact)
order. Same report lines and exit codes:

    0 every program agreed       3 the backend DECLINED (safe)
    4 the C did not compile      5 native and VM DISAGREE (a timeout is a 5)
    6 the emitter crashed        2 unusable setup (fatal)

Usage: python tools/parity.py <prog.velo>...

Environment: VELO_BIN (default build-vcpkg/src/Debug/velo.exe beside this
tree); VELO_PARITY_ARGS (words both sides get); VELO_PARITY_STDIN (a file
each side opens independently); VELO_MSVC_CRT, VELO_MSVC_INCLUDE,
VELO_MSVC_LIBDIRS, VELO_MSVC_PATH (os.pathsep lists; unset or empty: the CRT from
the build configuration's directory name, and the vcpkg, CUDA and OpenCL
directories the velo's own CMakeCache.txt names). Every other
variable (VELO_EXTERN_SCHEDULERS, VELO_CORES...) reaches both sides as it is.
The sorted/gen-trace modes of parity.sh are not here: VELO_PARITY_ORDER
other than `exact` is refused. The cage is a Job object's per-process commit
limit (msvc.cage_this_process), RLIMIT_AS's form rather than a cgroup's: a
process over it sees its allocations fail instead of being killed, so an
emitter that runs out reports 6 by its own out-of-memory message, and a
compiled program that does so faults like any other.
"""

import os
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests" / "system"))
from systest import common, msvc  # noqa: E402
from systest.common import TEXT_UTF8, run_capped  # noqa: E402

FAULT = re.compile(r"^velo: .*runtime error", re.M)
OOM = re.compile(r"out of memory")


def fatal(msg):
    print(f"parity.py: {msg}", file=sys.stderr)
    sys.exit(2)


def lines_of(velo, flag, prog):
    try:
        r = run_capped([velo, "--quiet", flag, prog], **TEXT_UTF8, timeout=60)
    except subprocess.TimeoutExpired:
        fatal(f"velo {flag} timed out on {prog}")
    return [ln.strip() for ln in r.stdout.splitlines() if ln.strip()] \
        if r.returncode == 0 else []


def side(argv, cwd, stdin_path, env):
    """Run one side: (rc, stdout, stderr); rc 124 on the clock."""
    fin = open(stdin_path, "rb") if stdin_path else subprocess.DEVNULL
    try:
        r = run_capped(argv, cwd=cwd, stdin=fin, env=env, **TEXT_UTF8,
                       timeout=60)
        return r.returncode, r.stdout, r.stderr
    except subprocess.TimeoutExpired:
        return 124, "", ""
    finally:
        if fin is not subprocess.DEVNULL:
            fin.close()


def first_fault(err):
    return [ln for ln in err.splitlines() if FAULT.match(ln)]


def one(velo, libs, prog, pargs, pstdin, env, driver):
    base = Path(prog).stem
    tmp = tempfile.mkdtemp(prefix="velo_parity_")
    try:
        try:
            emit = run_capped([velo, "--emit-c", prog], **TEXT_UTF8,
                              timeout=120)
        except subprocess.TimeoutExpired:
            print(f"{base}: EMITTER TIMED OUT")
            return 6
        if emit.returncode not in (0, 1):
            print(f"{base}: EMITTER CRASHED (rc={emit.returncode})")
            return 6
        if emit.returncode != 0 and OOM.search(emit.stderr):
            # The Job cage fails a commit rather than killing: an emitter
            # that ran away reports out of memory and exits 1, which is a
            # crash of the compiler, never a decline.
            print(f"{base}: EMITTER RAN OUT OF MEMORY (the 2 GiB cage)")
            return 6
        if emit.returncode != 0:
            print(f"{base}: EMIT DECLINED — {emit.stderr.strip()[:300]}")
            return 3
        cfile = Path(tmp) / "prog.c"
        cfile.write_text(emit.stdout + "\n" + driver, encoding="utf-8")
        exe = Path(tmp) / "prog.exe"
        cmd = msvc.compile_cmd(
            cfile, exe, str(ROOT / "include"), libs,
            link_rows=lines_of(velo, "--link-libs", prog),
            include_rows=lines_of(velo, "--include-flags", prog))
        comp = run_capped(cmd, cwd=tmp, env=env, **TEXT_UTF8, timeout=300)
        if comp.returncode != 0:
            print(f"{base}: COMPILE FAILED")
            # cl reports on stdout: its first lines, then every error line.
            out = comp.stdout.splitlines()
            print("\n".join(out[:15] + [ln for ln in out[15:]
                                         if " error " in ln]))
            return 4
        nrc, nout, nerr = side([str(exe)] + pargs, tmp, pstdin, env)
        vrc, vout, verr = side([velo, "--quiet", "--print-result", prog]
                               + pargs, tmp, pstdin, env)
        native, vm = nout.rstrip("\n"), vout.rstrip("\n")
        if nrc == 124 or vrc == 124:
            print(f"{base}: TIMED OUT (native rc={nrc}, vm rc={vrc}) — no "
                  "answer to compare")
            return 5
        if native == vm and nrc == vrc:
            nf, vf = first_fault(nerr), first_fault(verr)
            if nf == vf:
                print(f"{base}: PARITY ok (both '{vm}', rc={vrc})")
                return 0
            print(f"{base}: DIVERGE fault line native='{chr(10).join(nf)}' "
                  f"vm='{chr(10).join(vf)}' (stdout agreed: both '{vm}', "
                  f"rc={vrc})")
            return 5
        print(f"{base}: DIVERGE native='{native}'(rc={nrc}) "
              f"vm='{vm}'(rc={vrc})")
        return 5
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def main():
    progs = sys.argv[1:]
    # Both runs hash under one key, as tools/parity.sh sets it.
    if not os.environ.get("VELO_HASH_SEED"):
        os.environ["VELO_HASH_SEED"] = "0"
    if not progs:
        fatal("usage: python tools/parity.py <prog.velo>...")
    if os.environ.get("VELO_PARITY_ORDER", "exact") != "exact":
        fatal("only VELO_PARITY_ORDER=exact is supported here")
    velo = os.environ.get("VELO_BIN") or str(
        ROOT / "build-vcpkg" / "src" / "Debug" / "velo.exe")
    velo = str(Path(velo).resolve())
    if not Path(velo).is_file():
        fatal(f"no velo binary at {velo} (set VELO_BIN)")
    libdir = Path(velo).parent
    libs = [str(libdir / n) for n in
            ("velo_lang_rt.lib", "velo_lib.lib", "velo_core.lib")]
    if not all(Path(p).is_file() for p in libs):
        fatal(f"the runtime libraries are not beside {velo}")
    msvc.configure_from_env(default_crt="/MDd" if libdir.name == "Debug"
                            else "/MD", velo=velo)
    env = msvc.environment()
    if env is None:
        fatal("no MSVC compiler: run from a Developer prompt, or set "
              "VELO_CC, CC or VELO_VCVARS")
    pstdin = os.environ.get("VELO_PARITY_STDIN") or None
    if pstdin and not Path(pstdin).is_file():
        fatal(f"VELO_PARITY_STDIN={pstdin} is not a readable file")
    pargs = shlex.split(os.environ.get("VELO_PARITY_ARGS", ""), posix=False)
    msvc.cage_this_process()
    driver = (ROOT / "tests" / "system" / "codegen_driver.c").read_text()
    first = 0
    ok = 0
    for prog in progs:
        rc = one(velo, libs, str(Path(prog).resolve()), pargs, pstdin, env,
                 driver)
        ok += rc == 0
        # parity.sh's rule: an emitter crash (6) outranks any earlier code.
        if rc == 6 or (first == 0 and rc != 0):
            first = rc
    if len(progs) > 1:
        print(f"parity: {ok}/{len(progs)} ok")
    return first


if __name__ == "__main__":
    common.TARGET_WINDOWS = True
    sys.exit(main())
