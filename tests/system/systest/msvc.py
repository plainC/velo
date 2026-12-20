# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The MSVC host compiler for the groups that compile emitted C on Windows.

Which `cl`, the environment it runs in, its flags and the CRT, in one place
(gitea #1501, DEC-MSVC-1..3):

- The compiler is $VELO_CC, else $CC, else `cl`. Either variable means "my
  environment is already a compiler's": it is used as it is.
- Otherwise the environment is this process's when it already is a Developer
  prompt's (`cl` on PATH and INCLUDE set), else the one vcvars64.bat makes:
  $VELO_VCVARS, else the newest Visual Studio install vswhere reports, run
  ONCE per process and its `set` output kept.
- The flags are tools/codegen_parity_msvc.cflags, the twin of
  tools/codegen_parity.cflags; the CRT (/MDd or /MD) is the one the runtime
  libraries were built with, given by CMake (`--msvc-crt=`), and the link runs
  with /WX so a CRT mix (LNK4098) fails instead of putting two CRTs in one
  process.

Run as `python -m systest.msvc [--path=<dir>|<dir>...] --exec <program>
[<arg>...]` it is the launcher ctest starts a C harness through (the
test_lang_codegen_* binaries, DEC-MSVC-5): <program> runs in environment()
with VELO_CC set to compiler(), the --path directories ahead on its PATH (the
DLLs a compiled program loads), inside cage_this_process()'s Job object. Its
exit status is the program's; 77 (a ctest skip) when no compiler is found.
"""

import os
import shutil
import subprocess
import sys
from pathlib import Path

from .common import SYSTEM_TEST_DIR, TEXT_UTF8, run_capped, t

FLAGS_FILE = (SYSTEM_TEST_DIR.parent.parent / "tools"
              / "codegen_parity_msvc.cflags")

# From CMake (run_tests.py's __main__). CRT empty = not an MSVC build, and
# every caller keeps its POSIX arm.
CRT = ""
# Directories the toolchain's packages live in (vcpkg's include and lib, and
# the bin whose DLLs a compiled program loads); empty when none.
EXTRA_INCLUDE = []
EXTRA_LIBDIRS = []
RUNTIME_PATH = []


def enabled():
    """Is the velo under test an MSVC build whose libraries this host links?"""
    return bool(CRT) and sys.platform.startswith("win")


def load_flags():
    """tools/codegen_parity_msvc.cflags: one flag per line, `#` comments. A
    missing file is fatal, never a laxer default (the twin's rule)."""
    if not FLAGS_FILE.is_file():
        raise SystemExit(f"missing {FLAGS_FILE} (the MSVC codegen flags)")
    flags = []
    for line in FLAGS_FILE.read_text().splitlines():
        line = line.split("#", 1)[0].strip()
        if line:
            flags.extend(line.split())
    return flags


def _vswhere_vcvars():
    root = os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
    vswhere = Path(root) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if not vswhere.is_file():
        return None
    try:
        res = run_capped([str(vswhere), "-latest", "-products", "*",
                          "-requires",
                          "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                          "-property", "installationPath"],
                         **TEXT_UTF8, timeout=t(60))
    except (OSError, subprocess.SubprocessError):
        return None
    path = res.stdout.strip().splitlines()
    if res.returncode != 0 or not path:
        return None
    bat = Path(path[0]) / "VC" / "Auxiliary" / "Build" / "vcvars64.bat"
    return str(bat) if bat.is_file() else None


def _capture_vcvars(bat):
    # cmd /u writes its built-ins' output (`set`) as UTF-16, so a non-ASCII
    # PATH or TEMP survives (the default is the OEM code page).
    res = run_capped(["cmd", "/d", "/u", "/c", "call", bat, ">nul", "&&",
                      "set"], timeout=t(180))
    if res.returncode != 0:
        return None
    env = {}
    for line in res.stdout.decode("utf-16-le", "replace").splitlines():
        key, eq, val = line.partition("=")
        if eq and key:
            env[key] = val
    return env if env.get("INCLUDE") else None


_ENV = []


def environment():
    """The environment `cl` runs in, or None when no compiler can be found
    (the caller skips, saying why)."""
    if _ENV:
        return _ENV[0]
    env = None
    if os.environ.get("VELO_CC") or os.environ.get("CC"):
        env = dict(os.environ)
    elif os.environ.get("INCLUDE") and shutil.which("cl"):
        env = dict(os.environ)
    else:
        bat = os.environ.get("VELO_VCVARS") or _vswhere_vcvars()
        if bat:
            env = _capture_vcvars(bat)
    if env is not None and RUNTIME_PATH:
        # Windows names are case-blind and `set` spells it `Path`: one key.
        key = next((k for k in env if k.upper() == "PATH"), "PATH")
        env[key] = os.pathsep.join(RUNTIME_PATH + [env.get(key, "")])
    _ENV.append(env)
    return env


def compiler():
    """The compiler, as a path: CreateProcess searches the PARENT's PATH, not
    the one environment() hands the child, so a bare `cl` is resolved here."""
    cc = os.environ.get("VELO_CC") or os.environ.get("CC") or "cl"
    env = environment() or {}
    path = next((v for k, v in env.items() if k.upper() == "PATH"), None)
    return shutil.which(cc, path=path) or cc


def compile_cmd(cfile, exe, include, libs, link_rows=(), include_rows=(),
                opt=None):
    """The cl command line for one generated unit: the flags file, the CRT,
    the runtime libraries @p libs, and @p link_rows / @p include_rows, the
    program's own `velo --link-libs` / `--include-flags` answer (link.exe
    arguments and `/I` rows on an MSVC velo)."""
    exe = Path(exe)
    cmd = ([compiler(), "/nologo"] + load_flags() + [CRT]
           + ([opt] if opt else [])
           + ["/I", include] + [f"/I{d}" for d in EXTRA_INCLUDE]
           + list(include_rows)
           + [str(cfile), f"/Fe:{exe}", f"/Fo:{exe.with_suffix('.obj')}",
              "/link", "/WX"]
           + list(libs) + [f"/LIBPATH:{d}" for d in EXTRA_LIBDIRS]
           + list(link_rows))
    return cmd


def _split(var):
    return [p for p in os.environ.get(var, "").split(os.pathsep) if p]


def _cache_values(text):
    """The `KEY:TYPE=value` rows of a CMakeCache.txt, as a dict."""
    out = {}
    for line in text.splitlines():
        if line.startswith(("#", "//")) or ":" not in line or "=" not in line:
            continue
        key = line.split(":", 1)[0]
        out[key] = line.split("=", 1)[1].strip()
    return out


def dirs_from_cache(text, debug):
    """(include, libdirs, path) lists a build's CMakeCache.txt names, as
    tests/system/CMakeLists.txt hands them to run_tests.py: vcpkg's
    include/lib/bin for the triplet (the debug/ ones when @p debug), and the
    CUDA and OpenCL toolkits' include dirs and the dirs of their libraries
    when the cache found them (VELO_HAVE_CUDA / VELO_HAVE_OPENCL)."""
    c = _cache_values(text)
    inc, lib, path = [], [], []
    root = c.get("VCPKG_INSTALLED_DIR") or c.get("_VCPKG_INSTALLED_DIR")
    triplet = c.get("VCPKG_TARGET_TRIPLET")
    if root and triplet:
        base = f"{root}/{triplet}"
        inc.append(f"{base}/include")
        lib.append(f"{base}/debug/lib" if debug else f"{base}/lib")
        path.append(f"{base}/debug/bin" if debug else f"{base}/bin")
    for have, hdr, lib_var in (("VELO_HAVE_CUDA", "CUDA_INCLUDE_DIR",
                                "CUDA_DRIVER_LIBRARY"),
                               ("VELO_HAVE_OPENCL", "OPENCL_INCLUDE_DIR",
                                "OPENCL_LIBRARY")):
        if c.get(have) == "1" and c.get(hdr) and c.get(lib_var):
            inc.append(c[hdr])
            lib.append(c[lib_var].replace("\\", "/").rpartition("/")[0])
    return inc, lib, path


def cache_beside(velo):
    """The CMakeCache.txt text of the build tree @p velo (<build>/src/[Cfg]/
    velo.exe) was built in, or "" when none is within three directories."""
    for d in list(Path(velo).resolve().parents)[:3]:
        cache = d / "CMakeCache.txt"
        if cache.is_file():
            return cache.read_text(encoding="utf-8", errors="replace")
    return ""


def configure_from_env(default_crt="", velo=None):
    """tools/parity.py's half of the hand-off: the settings run_tests.py was
    given by CMake arrive as VELO_MSVC_* variables (export_env). A variable
    left unset is read from the CMakeCache.txt of the build @p velo is in."""
    global CRT, EXTRA_INCLUDE, EXTRA_LIBDIRS, RUNTIME_PATH
    if velo is not None:
        inc, lib, path = dirs_from_cache(
            cache_beside(velo), Path(velo).resolve().parent.name == "Debug")
        for var, val in (("VELO_MSVC_INCLUDE", inc),
                         ("VELO_MSVC_LIBDIRS", lib),
                         ("VELO_MSVC_PATH", path)):
            if not os.environ.get(var) and val:
                os.environ[var] = os.pathsep.join(val)
    CRT = os.environ.get("VELO_MSVC_CRT") or CRT or default_crt
    EXTRA_INCLUDE = _split("VELO_MSVC_INCLUDE") or EXTRA_INCLUDE
    EXTRA_LIBDIRS = _split("VELO_MSVC_LIBDIRS") or EXTRA_LIBDIRS
    RUNTIME_PATH = _split("VELO_MSVC_PATH") or RUNTIME_PATH


def export_env(env):
    """@p env plus this configuration, for a tools/parity.py child (a plain
    copy on any other build)."""
    env = dict(env)
    if not enabled():
        return env
    env["VELO_MSVC_CRT"] = CRT
    env["VELO_MSVC_INCLUDE"] = os.pathsep.join(EXTRA_INCLUDE)
    env["VELO_MSVC_LIBDIRS"] = os.pathsep.join(EXTRA_LIBDIRS)
    env["VELO_MSVC_PATH"] = os.pathsep.join(RUNTIME_PATH)
    return env


def cage_this_process(mem_bytes=2 * 1024 * 1024 * 1024):
    """Put this process, and so every process it starts (the compiler, the
    compiled programs, velo), in a Job object capping each one's committed
    memory at common.py's 2 GiB CHILD_MEM_BYTES: RLIMIT_AS's form of that cage,
    not the cgroup's (an allocation past it fails; nothing is killed).
    Idempotent; a failure is fatal, never an uncaged run."""
    if getattr(cage_this_process, "job", None):
        return
    import ctypes
    from ctypes import wintypes

    class IoCounters(ctypes.Structure):
        _fields_ = [(n, ctypes.c_ulonglong) for n in (
            "ReadOperationCount", "WriteOperationCount", "OtherOperationCount",
            "ReadTransferCount", "WriteTransferCount", "OtherTransferCount")]

    class Basic(ctypes.Structure):
        _fields_ = [("PerProcessUserTimeLimit", ctypes.c_longlong),
                    ("PerJobUserTimeLimit", ctypes.c_longlong),
                    ("LimitFlags", wintypes.DWORD),
                    ("MinimumWorkingSetSize", ctypes.c_size_t),
                    ("MaximumWorkingSetSize", ctypes.c_size_t),
                    ("ActiveProcessLimit", wintypes.DWORD),
                    ("Affinity", ctypes.c_size_t),
                    ("PriorityClass", wintypes.DWORD),
                    ("SchedulingClass", wintypes.DWORD)]

    class Extended(ctypes.Structure):
        _fields_ = [("BasicLimitInformation", Basic),
                    ("IoInfo", IoCounters),
                    ("ProcessMemoryLimit", ctypes.c_size_t),
                    ("JobMemoryLimit", ctypes.c_size_t),
                    ("PeakProcessMemoryUsed", ctypes.c_size_t),
                    ("PeakJobMemoryUsed", ctypes.c_size_t)]

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.CreateJobObjectW.restype = wintypes.HANDLE
    k32.GetCurrentProcess.restype = wintypes.HANDLE
    job = k32.CreateJobObjectW(None, None)
    info = Extended()
    job_limit_process_memory = 0x100
    job_limit_kill_on_job_close = 0x2000
    info.BasicLimitInformation.LimitFlags = (job_limit_process_memory
                                             | job_limit_kill_on_job_close)
    info.ProcessMemoryLimit = mem_bytes
    extended_limit_information = 9
    if (not job
            or not k32.SetInformationJobObject(
                wintypes.HANDLE(job), extended_limit_information,
                ctypes.byref(info), ctypes.sizeof(info))
            or not k32.AssignProcessToJobObject(
                wintypes.HANDLE(job),
                wintypes.HANDLE(k32.GetCurrentProcess()))):
        raise SystemExit("cannot create the Job object that cages the "
                         f"compiled programs (error {ctypes.get_last_error()})")
    # The handle stays open for the process's life: closing it ends the job.
    cage_this_process.job = job


def main(argv):
    """The --exec launcher (the module docstring)."""
    global RUNTIME_PATH
    args = list(argv)
    while args and args[0] != "--exec":
        opt = args.pop(0)
        if opt.startswith("--path="):
            RUNTIME_PATH = [d for d in opt[len("--path="):].split("|") if d]
        else:
            print(f"systest.msvc: unknown option {opt}", file=sys.stderr)
            return 2
    if len(args) < 2:
        print("usage: python -m systest.msvc [--path=<dirs>] --exec "
              "<program> [<arg>...]", file=sys.stderr)
        return 2
    env = environment()
    if env is None:
        print("systest.msvc: SKIP: no MSVC compiler (set VELO_CC or "
              "VELO_VCVARS, run from a Developer prompt, or install the VC "
              "tools vswhere can find)", file=sys.stderr)
        return 77
    env["VELO_CC"] = compiler()
    cage_this_process()
    sys.stdout.flush()
    # The program's output goes straight to this process's streams: nothing
    # here reads it, so there is no buffer to bound.
    return subprocess.run(args[1:], env=env, check=False).returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
