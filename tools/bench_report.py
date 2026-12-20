#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""The benchmark report on WINDOWS (gitea #1481, #1486): the Python twin of
tools/bench_report.sh, which needs a POSIX shell the Windows box does not have
on its PATH. It runs every `bench_*` binary of a build directory and writes one
report.md of the same shape: the environment preamble (the same fields, in the
same order, as tools/report_preamble.sh's rows), each bench's raw output
verbatim, and how to reproduce it. No number massaging, no threshold, no
pass/fail: it REPORTS. A by-hand, IDLE-box tool, never a ladder rung.

    <python> tools\\bench_report.py [--build-dir build-vcpkg] [--config Release]
                                   [--out <dir>] [--trial]

<python> is the build's own interpreter, CMakeCache.txt's Python3_EXECUTABLE
(C:\\msys64\\ucrt64\\bin\\python3.14.exe on ThinkWin). There is no `py`
launcher there, and the `python.exe` on PATH is the Microsoft Store stub, which
an unattended run must never reach. From super, tools/winpy.sh reads the
cache and refuses the stub:
    tools/winpy.sh <clone> <build-dir> tools/bench_report.py ...

--build-dir  The build (default build-vcpkg; configured with
             -DVELO_BUILD_BENCH=ON). Relative to the repo root unless absolute.
--config     The multi-config build's configuration (default Release): its
             binaries are <build>/bench/<config>/ and <build>/src/<config>/.
             A single-config build's <build>/bench/ is read when that is
             absent.
--out        Where report.md and raw/ go (default
             docs/reports/<version>/<platform>, platform windows, linux or
             macos, the layout gitea #1486 asks for).
--trial      Labels the title TRIAL RUN with the box's load: a release report
             is taken without it, on an idle box.

The progress lines go to stderr and to a log under $VELO_SCRATCH/bench_report
(else the system's temporary directory), outside the tree. A release report
needs a clean tree: redirect nothing into the checkout (the Git hash row names
the paths that made it DIRTY, and the run warns before the benches start).

On MSVC the bench_lang_eval native column is built with cl: the benches run in
the environment tests/system/systest/msvc.py finds for it (DEC-MSVC-1), with
VELO_CC set and the build configuration's vcpkg bin on PATH. The preamble's
Native C row names the compiler, or says the column is n/a when none is
found; nothing fakes it. No --cpus or --baseline yet:
the benches run unpinned, and the comparison is gitea #1486's summary tool.

THE CAGE. On Windows this process joins a Job object that caps every process in
it at VELO_BENCH_REPORT_MEM_KB (8 GiB) of committed memory, so each bench and
what it starts inherits the cap: an allocation past it FAILS (the bench exits
nonzero) rather than the process being killed, so a nonzero exit reads as a
possible cap hit first. Elsewhere each bench runs in a `systemd-run --user
--scope` (MemoryMax, MemorySwapMax=0), and with no session bus the tool
refuses (tools/bench_report.sh is the POSIX tool). The clock is
VELO_BENCH_REPORT_TIMEOUT_S (600) per bench. A bench's output goes straight to
its raw file; the report reads at most VELO_BENCH_REPORT_OUT_MB (16) of each.

Exit: 0 written; 1 a bench failed or was killed (named loudly in the report);
2 a usage or environment problem.
"""

import argparse
import datetime
import json
import os
import platform
import re
import shutil
import signal
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WINDOWS = sys.platform.startswith("win")
EXE = ".exe" if WINDOWS else ""

# tools/bench_report.sh's lists: benches that sweep their own thread counts,
# and spike benches their own gates drive with arguments.
NEEDS_ARGS = ("bench_ptrie_append_on", "bench_ptrie_append_off")
SPDX_LINE = re.compile(r"^<!-- (SPDX-License-Identifier|Copyright)[: ].* -->$")


def die(msg, code=2):
    sys.stderr.write(f"bench_report: {msg}\n")
    sys.exit(code)


LOG = {"path": None}


def log_dir():
    """Where the run's log goes: $VELO_SCRATCH/bench_report, else the
    system's temporary directory; never inside the tree, where it would make
    the Git hash row read DIRTY."""
    base = Path(os.environ.get("VELO_SCRATCH") or tempfile.gettempdir())
    d = (base / "bench_report").resolve()
    if d == ROOT or ROOT in d.parents:
        d = Path(tempfile.gettempdir()) / "bench_report"
    return d


def say(msg):
    """A progress line on stderr and in the run's log."""
    line = f"bench_report: {msg}\n"
    sys.stderr.write(line)
    if LOG["path"] is not None:
        with open(LOG["path"], "a", encoding="utf-8") as f:
            f.write(line)


def small_run(argv, timeout=60, cap=1 << 16):
    """A system tool's output (powershell, git, velo --version): at most
    @cap bytes of it are kept; '' on failure."""
    try:
        res = subprocess.run(argv, stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, timeout=timeout,
                             cwd=ROOT)
    except (OSError, subprocess.SubprocessError):
        return ""
    return res.stdout[:cap].decode("utf-8", "replace").strip()


# ---- the cage ---------------------------------------------------------------

def windows_cage(mem_bytes):
    """Puts this process, and so every process it starts, in a Job object
    capping each one's committed memory, and ends them all with this one."""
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
    if not job:
        die("cannot create the Job object that cages the benches")
    info = Extended()
    job_limit_process_memory = 0x100
    job_limit_kill_on_job_close = 0x2000
    info.BasicLimitInformation.LimitFlags = (job_limit_process_memory |
                                             job_limit_kill_on_job_close)
    info.ProcessMemoryLimit = mem_bytes
    extended_limit_information = 9
    if not k32.SetInformationJobObject(wintypes.HANDLE(job),
                                       extended_limit_information,
                                       ctypes.byref(info),
                                       ctypes.sizeof(info)):
        die("cannot set the Job object's memory limit")
    if not k32.AssignProcessToJobObject(wintypes.HANDLE(job),
                                        wintypes.HANDLE(k32.GetCurrentProcess())):
        die("cannot join the Job object that cages the benches")
    # The handle stays open for the process's life: closing it ends the job.
    windows_cage.job = job


def posix_cage_prefix(mem_bytes):
    """The systemd scope argv prefix, or None when there is no session bus."""
    if shutil.which("systemd-run") is None:
        return None
    probe = ["systemd-run", "--user", "--scope", "--quiet",
             "-p", "MemoryMax=64M", "-p", "MemorySwapMax=0",
             "-p", "OOMPolicy=continue", "--", "true"]
    try:
        ok = subprocess.run(probe, stdout=subprocess.DEVNULL,
                            stderr=subprocess.DEVNULL, timeout=30).returncode == 0
    except (OSError, subprocess.SubprocessError):
        ok = False
    if not ok:
        return None
    return ["systemd-run", "--user", "--scope", "--quiet",
            "-p", f"MemoryMax={mem_bytes}", "-p", "MemorySwapMax=0",
            "-p", "OOMPolicy=continue", "--", "sh", "-c", CAGE_VERDICT_SH,
            "bench"]


# What runs inside the scope around a bench: its status and the scope's own
# memory.events oom_kill, written to $VELO_BENCH_VERDICT as "<rc> <oom_kill>"
# (the way tools/memcap.sh reads the cgroup's verdict). "?" = not readable.
CAGE_VERDICT_SH = r'''"$@"; rc=$?
cg=$(awk -F: '/^0::/{print $3}' /proc/self/cgroup 2>/dev/null)
ev=$(awk '/^oom_kill /{print $2}' "/sys/fs/cgroup$cg/memory.events" 2>/dev/null)
echo "$rc ${ev:-?}" >"$VELO_BENCH_VERDICT"
exit $rc'''


# ---- the preamble -----------------------------------------------------------

def cache_get(build, key):
    cache = build / "CMakeCache.txt"
    try:
        lines = cache.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return None
    for line in lines:
        if line.startswith(key + ":") or line.startswith(key + "="):
            return line.split("=", 1)[1]
    return None


def windows_facts():
    """CPU, caches, memory and OS from CIM, through one bounded powershell."""
    script = ("$p = Get-CimInstance Win32_Processor | Select-Object -First 1; "
              "$o = Get-CimInstance Win32_OperatingSystem; "
              "$c = Get-CimInstance Win32_ComputerSystem; "
              "$l = (Get-CimInstance Win32_PerfFormattedData_PerfOS_Processor "
              "-Filter \"Name='_Total'\").PercentProcessorTime; "
              "@{cpu=$p.Name; cores=$p.NumberOfCores; "
              "threads=$p.NumberOfLogicalProcessors; l2=$p.L2CacheSize; "
              "l3=$p.L3CacheSize; mem=$c.TotalPhysicalMemory; "
              "os=$o.Caption; build=$o.BuildNumber; ver=$o.Version; "
              "busy=$l} | ConvertTo-Json -Compress")
    text = small_run(["powershell", "-NoProfile", "-Command", script])
    try:
        return json.loads(text) if text else {}
    except ValueError:
        return {}


RELATION_CACHE = 2


def windows_caches_decode(buf, entry=32):
    """{'L1d': ..., 'L2': ..., 'L3': ...} from the bytes of
    GetLogicalProcessorInformation: x64 SYSTEM_LOGICAL_PROCESSOR_INFORMATION
    entries of @p entry bytes, a cache entry's CACHE_DESCRIPTOR at offset 16
    (level, associativity, line size, size, type). Each value is the total
    size and the instance count, spelled as lscpu spells them."""
    sums = {}
    for off in range(0, len(buf) - entry + 1, entry):
        relation = int.from_bytes(buf[off + 8:off + 12], "little")
        if relation != RELATION_CACHE:
            continue
        level = buf[off + 16]
        size = int.from_bytes(buf[off + 20:off + 24], "little")
        kind = int.from_bytes(buf[off + 24:off + 28], "little")
        # PROCESSOR_CACHE_TYPE: 0 unified, 1 instruction, 2 data.
        name = {(1, 2): "L1d", (2, 0): "L2", (2, 2): "L2", (3, 0): "L3",
                (3, 2): "L3"}.get((level, kind))
        if name:
            total, count = sums.get(name, (0, 0))
            sums[name] = (total + size, count + 1)
    return {n: f"{t >> 10} KiB ({c} instance{'' if c == 1 else 's'})"
            for n, (t, c) in sums.items()}


def windows_caches():
    """The cache sizes from GetLogicalProcessorInformation; None when the
    call fails (Win32_Processor has no L1 field, so CIM cannot answer L1d).
    Past 64 logical processors the call sees only this thread's processor
    group, so the instance counts would be low."""
    import ctypes
    from ctypes import wintypes
    if ctypes.sizeof(ctypes.c_void_p) != 8:
        return None  # the decode reads the x64 layout
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    length = wintypes.DWORD(0)
    k32.GetLogicalProcessorInformation(None, ctypes.byref(length))
    if length.value == 0:
        return None
    buf = ctypes.create_string_buffer(length.value)
    if not k32.GetLogicalProcessorInformation(buf, ctypes.byref(length)):
        return None
    return windows_caches_decode(buf.raw[:length.value])


def compiler_line(build):
    cid = cache_get(build, "CMAKE_C_COMPILER_ID")
    ver = None
    files = build / "CMakeFiles"
    if files.is_dir():
        for f in sorted(files.glob("*/CMakeCCompiler.cmake")):
            m = re.search(r'set\(CMAKE_C_COMPILER_VERSION "([^"]*)"\)',
                          f.read_text(encoding="utf-8", errors="replace"))
            if m:
                ver = m.group(1)
                if cid is None:
                    m = re.search(r'set\(CMAKE_C_COMPILER_ID "([^"]*)"\)',
                                  f.read_text(encoding="utf-8",
                                              errors="replace"))
                    cid = m.group(1) if m else None
                break
    if cid or ver:
        return f"{cid or 'unknown'} {ver or ''}".strip()
    return "unknown compiler"


def msvc_bench_env(build, config):
    """The environment bench_lang_eval's native column compiles in on MSVC
    (cl's, by tests/system/systest/msvc.py, with VELO_CC and the vcpkg DLLs
    of @p config), and the preamble's Native C row; (None, why) when no
    compiler is found."""
    sys.path.insert(0, str(ROOT / "tests" / "system"))
    from systest import msvc  # pylint: disable=import-outside-toplevel
    vp = cache_get(build, "VCPKG_INSTALLED_DIR")
    trip = cache_get(build, "VCPKG_TARGET_TRIPLET")
    if vp and trip:
        if not (build / "bench" / config).is_dir():
            config = cache_get(build, "CMAKE_BUILD_TYPE") or config
        sub = "debug/bin" if config == "Debug" else "bin"
        msvc.RUNTIME_PATH = [str(Path(vp) / trip / sub)]
    env = msvc.environment()
    if env is None:
        return None, ("n/a: no MSVC compiler found (VELO_CC, a Developer "
                      "prompt, VELO_VCVARS or vswhere); the bench_lang_eval "
                      "rows are the VM's")
    env["VELO_CC"] = msvc.compiler()
    # The bench reads VELO_BENCH_CC (else the compiler CMake built with), so
    # the row names the compiler that really builds the column.
    env.setdefault("VELO_BENCH_CC", env["VELO_CC"])
    return env, f"cl /O2 /std:c11 ({env['VELO_BENCH_CC']})"


def preamble(build, velo, out_dir, version, config):
    """The rows of tools/report_preamble.sh's report_preamble_rows, in its
    order and spelling, with this platform's readings."""
    now = datetime.datetime.now(datetime.timezone.utc)
    local = datetime.datetime.now().astimezone()
    threads = os.cpu_count() or "unknown"
    cpu = platform.processor() or "unknown"
    cores = f"{threads} (physical count unavailable)"
    cache = "L1d ? / L2 ? / L3 ?"
    mem = "unknown"
    os_line = f"{platform.system()} {platform.release()}"
    libc = f"unknown libc ({'dynamic' if not WINDOWS else 'unknown'})"
    load = "unknown"
    if WINDOWS:
        f = windows_facts()
        cpu = (f.get("cpu") or cpu).strip()
        threads = f.get("threads") or threads
        if f.get("cores"):
            cores = str(f["cores"])
        try:
            caches = windows_caches()
        except (OSError, AttributeError, ValueError):
            caches = None
        if caches is None:
            caches, l1d = {}, "?"
        else:
            l1d = caches.get("L1d", "n/a (GetLogicalProcessorInformation "
                             "lists no level-1 data cache)")
        l2 = caches.get("L2") or (f"{f['l2']} KiB" if f.get("l2") else "?")
        l3 = caches.get("L3") or (f"{f['l3']} KiB" if f.get("l3") else "?")
        cache = f"L1d {l1d} / L2 {l2} / L3 {l3}"
        if f.get("mem"):
            mem = f"{int(f['mem']) / (1 << 30):.1f}"
        if f.get("os"):
            os_line = f"{f['os']} (build {f.get('build', '?')}, {f.get('ver', '?')})"
        # The static CRT only when the build asked for it (/MT); the
        # default MSVC runtime is the DLL one.
        rt = cache_get(build, "CMAKE_MSVC_RUNTIME_LIBRARY") or ""
        linkage = ("static" if rt and "DLL" not in rt else "dynamic")
        libc = f"Universal CRT (MSVC runtime, {linkage})"
        # Windows has no load average: the busy share of all processors now,
        # times the core count, the box reporter's reading.
        if f.get("busy") is not None and isinstance(threads, int):
            load = (f"{int(f['busy']) * threads / 100:.2f} (Windows: busy share "
                    f"x {threads} threads, one sample; no load average)")
    else:
        try:
            load = " ".join(Path("/proc/loadavg").read_text().split()[:3])
        except OSError:
            load = "unknown"
    git_full = small_run(["git", "-C", str(ROOT), "rev-parse", "HEAD"]) or "unknown"
    git_short = git_full[:9] if git_full != "unknown" else "unknown"
    dirty = "unknown"
    if git_full != "unknown":
        try:
            rel = out_dir.resolve().relative_to(ROOT)
            spec = [".", f":!{rel.as_posix()}"]
        except ValueError:
            spec = ["."]
        status = small_run(["git", "-C", str(ROOT), "status", "--porcelain",
                            "--"] + spec)
        # small_run strips the first line's leading blank: drop the status
        # letters by shape, not by column.
        paths = [re.sub(r"^\s*\S+\s+", "", line)
                 for line in status.splitlines() if line.strip()]
        dirty = "clean"
        if paths:
            more = f" and {len(paths) - 3} more" if len(paths) > 3 else ""
            dirty = ("DIRTY (uncommitted changes present: " +
                     ", ".join(paths[:3]) + more + ")")

    def cached(key):
        v = cache_get(build, key)
        return v if v else "unknown"

    build_type = cache_get(build, "CMAKE_BUILD_TYPE")
    if cache_get(build, "CMAKE_CONFIGURATION_TYPES"):
        build_type = f"{config} (multi-config)"
    elif build_type is None and (build / "CMakeCache.txt").is_file():
        build_type = "(unset -- default)"
    rows = [
        ("Timestamp (UTC)", now.strftime("%Y-%m-%dT%H:%M:%SZ")),
        ("Timestamp (local)", local.strftime("%Y-%m-%d %H:%M:%S %z")),
        ("Velo version", version),
        ("CPU", f"{cpu} ({cores} cores / {threads} threads)"),
        ("Cache", cache),
        ("Memory", f"{mem} GB"),
        ("OS", os_line),
        ("Compiler", compiler_line(build)),
        ("libc", libc),
        ("Git hash", f"{git_short} ({dirty})"),
        ("Git hash (full)", git_full),
        ("Build type", build_type or "unknown"),
        ("VELO_TENSOR_ACCEL", cached("VELO_TENSOR_ACCEL")),
        ("VELO_HAVE_CBLAS", cached("VELO_HAVE_CBLAS")),
        ("VELO_EXTERN (FFI)", cached("VELO_EXTERN")),
        ("VELO_HAVE_SQLITE3", cached("VELO_HAVE_SQLITE3")),
        ("CPU affinity", os.environ.get("VELO_CPU_AFFINITY") or "off"),
        ("Load average (1/5/15m)", load),
    ]
    return rows, load


# ---- the run ----------------------------------------------------------------

def find_binaries(build, config):
    """(velo, bench dir) of a multi-config build's <config>, else the
    single-config layout."""
    for sub in (config, ""):
        velo = build / "src" / sub / f"velo{EXE}"
        bench = build / "bench" / sub
        if velo.is_file() and bench.is_dir():
            return velo, bench
    return None, None


def benches(bench_dir):
    found = []
    for p in sorted(bench_dir.iterdir()):
        name = p.name[:-len(EXE)] if EXE and p.name.endswith(EXE) else p.name
        if not name.startswith("bench_") or not p.is_file():
            continue
        if EXE and not p.name.endswith(EXE):
            continue
        if not EXE and (not os.access(p, os.X_OK) or "." in name):
            continue
        found.append((name, p))
    return found


def read_bounded(path, cap):
    with open(path, "rb") as f:
        data = f.read(cap + 1)
    text = data[:cap].decode("utf-8", "replace").replace("\r\n", "\n")
    if len(data) > cap:
        text += f"\n[bench_report: output past {cap >> 20} MiB not shown]"
    return text


def run_bench(name, exe, bench_dir, raw_dir, prefix, timeout_s, env=None):
    """Runs one bench (in @p env, else this process's environment), its
    stdout and stderr straight to raw/. Returns (status, oom_kill): the exit
    code (negative for a signal), or 'timeout'; and under the systemd cage the
    scope's own oom_kill count as a string ('?' when it could not be read,
    None with no scope to ask)."""
    raw = raw_dir / f"{name}.txt"
    err = raw_dir / f"{name}.txt.stderr"
    verdict = raw_dir.parent / f".{name}.verdict"
    verdict.unlink(missing_ok=True)
    caged = bool(prefix)
    if caged:
        env = dict(os.environ if env is None else env)
        env["VELO_BENCH_VERDICT"] = str(verdict)
    with open(raw, "wb") as out, open(err, "wb") as errf:
        try:
            # Its own session: a clock kill reaches the scope's processes,
            # not only the wrapper shell.
            proc = subprocess.Popen(prefix + [str(exe)], cwd=bench_dir,
                                    stdin=subprocess.DEVNULL, stdout=out,
                                    stderr=errf, env=env,
                                    start_new_session=caged)
        except OSError as e:
            errf.write(f"bench_report: could not start: {e}\n".encode())
            return 127, None
        try:
            rc = proc.wait(timeout=timeout_s)
        except BaseException as e:
            # A caged bench has a session of its own: a Ctrl-C here does not
            # reach it, so every way out stops it here.
            try:
                if caged:
                    os.killpg(proc.pid, signal.SIGKILL)
                else:
                    proc.kill()
            except OSError:
                proc.kill()
            proc.wait()
            verdict.unlink(missing_ok=True)
            if isinstance(e, subprocess.TimeoutExpired):
                return "timeout", None
            raise
    if not caged:
        return rc, None
    oom = "?"
    try:
        said_rc, said_oom = verdict.read_text().split()
        rc = int(said_rc)
        oom = said_oom
    except (OSError, ValueError):
        pass
    verdict.unlink(missing_ok=True)
    return rc, oom


def signal_number(rc, caged):
    """The signal behind a bench's status @p rc, or None. Python reports a
    signal as a negative status; the cage's wrapper shell can only say 128 + n,
    which a bench may also have exited with."""
    if isinstance(rc, int) and rc < 0:
        return -rc
    if caged and isinstance(rc, int) and 128 < rc <= 128 + 64:
        return rc - 128
    return None


def signal_why(sig, oom, cage_note, ambiguous=False):
    """The cause of a bench's death by @p sig, from the cage's own verdict."""
    maybe = " (or the bench exited that way itself)" if ambiguous else ""
    if oom is None:
        return f"signal {sig}: the clock or {cage_note}"
    if oom == "?":
        return (f"signal {sig}{maybe}: the cage's verdict could not be read, "
                f"so {cage_note} or another signal")
    if int(oom) > 0:
        return (f"signal {sig}: the memory cage killed it (oom_kill {oom}; "
                f"{cage_note})")
    return (f"signal {sig}{maybe}: not the memory cage (oom_kill 0), so "
            "something else sent it")


def exit_why(rc, oom, cage_note):
    """The note for a bench that exited @p rc nonzero."""
    if oom is None:
        return f"a possible cage hit: {cage_note}"
    if oom == "?":
        return f"the cage's verdict could not be read: {cage_note}"
    if int(oom) > 0:
        return (f"the memory cage killed a process of it (oom_kill {oom}; "
                f"{cage_note})")
    return "not the memory cage (oom_kill 0)"


def main():
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("--build-dir", default="build-vcpkg")
    ap.add_argument("--config", default="Release")
    ap.add_argument("--out", default="")
    ap.add_argument("--trial", action="store_true")
    args = ap.parse_args()

    build = Path(args.build_dir)
    if not build.is_absolute():
        build = ROOT / build
    velo, bench_dir = find_binaries(build, args.config)
    if velo is None:
        die(f"no velo{EXE} and bench/ under {build} (config {args.config}): "
            "configure with -DVELO_BUILD_BENCH=ON and build it first")
    found = benches(bench_dir)
    if not found:
        die(f"no bench_* executables under {bench_dir}")

    mem_kb = int(os.environ.get("VELO_BENCH_REPORT_MEM_KB", "8388608"))
    timeout_s = int(os.environ.get("VELO_BENCH_REPORT_TIMEOUT_S", "600"))
    out_cap = int(os.environ.get("VELO_BENCH_REPORT_OUT_MB", "16")) << 20
    if mem_kb <= 0 or timeout_s <= 0 or out_cap <= 0:
        die("VELO_BENCH_REPORT_MEM_KB, _TIMEOUT_S and _OUT_MB must be positive")
    prefix = []
    if WINDOWS:
        windows_cage(mem_kb * 1024)
        cage_note = f"a Job object, {mem_kb >> 20} GiB committed per process"
    else:
        prefix = posix_cage_prefix(mem_kb * 1024)
        if prefix is None:
            die("no `systemd-run --user --scope` here to cage the benches "
                "(tools/bench_report.sh is the POSIX tool)")
        cage_note = ("a systemd scope, MemoryMax " +
                     (f"{mem_kb >> 20} GiB" if mem_kb >= 1 << 20 else
                      f"{mem_kb >> 10} MiB"))

    version = small_run([str(velo), "--version"]).split()
    if not version:
        die(f"could not read a version from '{velo} --version'")
    version = version[-1]
    plat = ("windows" if WINDOWS else
            "macos" if sys.platform == "darwin" else "linux")
    out_dir = Path(args.out) if args.out else Path("docs/reports") / version / plat
    if not out_dir.is_absolute():
        out_dir = ROOT / out_dir
    raw_dir = out_dir / "raw"
    raw_dir.mkdir(parents=True, exist_ok=True)

    rows, load = preamble(build, velo, out_dir, version, args.config)
    logs = log_dir()
    logs.mkdir(parents=True, exist_ok=True)
    stamp = datetime.datetime.now(datetime.timezone.utc)
    LOG["path"] = logs / (f"{version}-{stamp.strftime('%Y%m%dT%H%M%SZ')}-"
                          f"{os.getpid()}.log")
    say(f"log: {LOG['path']}")
    dirty = dict(rows)["Git hash"]
    if "DIRTY" in dirty:
        say(f"the Git hash row reads {dirty}: a release report needs a "
            "clean tree (keep logs and build directories outside the "
            "checkout)")
    title = f"Velo {version} benchmark report"
    if args.trial:
        title = (f"TRIAL RUN (box not idle: load {load.split()[0]}) -- "
                 f"Velo {version} benchmark report")
    bench_env = None
    if WINDOWS:
        bench_env, native = msvc_bench_env(build, args.config)
        rows.append(("Native C", native))
    rows.append(("Bench CPUs", "unpinned"))

    sections = []
    failed = False
    for name, exe in found:
        if name in NEEDS_ARGS:
            say(f"skipped {name} (takes arguments; its own gate runs it)")
            sections.append(f"## {name} -- not run (takes its sizes as "
                            "arguments; its own gate runs it)\n")
            continue
        rc, oom = run_bench(name, exe, bench_dir, raw_dir, prefix, timeout_s,
                            bench_env)
        err = raw_dir / f"{name}.txt.stderr"
        if err.stat().st_size == 0:
            err.unlink()
        note = ""
        sig = signal_number(rc, bool(prefix))
        if rc == "timeout" or sig is not None:
            why = (f"the {timeout_s}s clock fired" if rc == "timeout" else
                   signal_why(sig, oom, cage_note, ambiguous=rc > 0))
            note = f" -- KILLED ({why} -- see raw/{name}.txt.stderr)"
            failed = True
        elif rc != 0:
            note = (f" -- exited {rc} ({exit_why(rc, oom, cage_note)}; see "
                    f"raw/{name}.txt.stderr)")
            failed = True
        say(f"ran {name} (rc={rc}){note}")
        text = "\n".join(line for line in
                         read_bounded(raw_dir / f"{name}.txt", out_cap).split("\n")
                         if not SPDX_LINE.match(line))
        sections.append(f"## {name}{note}\n\n```\n{text.rstrip(chr(10))}\n```\n")

    try:
        build_rel = build.relative_to(ROOT).as_posix()
    except ValueError:
        build_rel = str(build)
    try:
        out_rel = out_dir.relative_to(ROOT).as_posix()
    except ValueError:
        out_rel = str(out_dir)
    lines = ["<!-- SPDX-License-Identifier: CC-BY-4.0 -->",
             "<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->",
             f"# {title}", "", "| Field | Value |", "|---|---|"]
    lines += [f"| {k} | {v} |" for k, v in rows]
    lines += [""] + sections
    lines += ["## How to reproduce", "", "```bat" if WINDOWS else "```sh"]
    if WINDOWS:
        lines += [f"cmake -S . -B {build_rel} -DVELO_BUILD_BENCH=ON "
                  "-DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake "
                  "-DVCPKG_TARGET_TRIPLET=x64-windows",
                  f"cmake --build {build_rel} --config {args.config} -- /m:8"]
    else:
        lines += [f"cmake -B {build_rel} -DCMAKE_BUILD_TYPE=Release "
                  "-DVELO_BUILD_BENCH=ON", f"cmake --build {build_rel} -j8"]
    lines += [f"python tools/bench_report.py --build-dir {build_rel} --config "
              f"{args.config} --out {out_rel}" + (" --trial" if args.trial else ""),
              "```", "",
              f"Every bench binary above ran in {cage_note}, with a "
              f"{timeout_s}s clock each (VELO_BENCH_REPORT_MEM_KB / "
              "VELO_BENCH_REPORT_TIMEOUT_S override them), matching this "
              "repo's \"cage anything that runs generated or known-broken "
              "code\" rule."]
    report = out_dir / "report.md"
    report.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    say(f"wrote {report}")
    if failed:
        say("at least one bench binary did not exit 0 -- see the notes in "
            f"{report}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
