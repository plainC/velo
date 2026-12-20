#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
"""Self-test of systest/msvc.py's CMakeCache reading (gitea #1716), ctest case
`msvc_cache_tooling`: tools/parity.py takes the vcpkg, CUDA and OpenCL
directories from the build's CMakeCache.txt when VELO_MSVC_INCLUDE /
VELO_MSVC_LIBDIRS / VELO_MSVC_PATH are unset, as run_tests.py gets them from
CMake. Rows: a Debug and a Release cache; a toolkit the cache did not find is
left out; a variable already set wins; no cache gives nothing. Python only."""

import os
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from systest import msvc  # noqa: E402

fails = 0


def check(name, got, want):
    global fails
    if got == want:
        print(f"ok   {name}")
    else:
        print(f"FAIL {name}: got {got!r} want {want!r}", file=sys.stderr)
        fails += 1


CACHE = """# This is the CMakeCache file.
//Where vcpkg installs
VCPKG_INSTALLED_DIR:PATH=C:/b/vcpkg_installed
VCPKG_TARGET_TRIPLET:STRING=x64-windows
CUDA_INCLUDE_DIR:PATH=C:/cuda/include
CUDA_DRIVER_LIBRARY:FILEPATH=C:/cuda/lib/x64/cuda.lib
OPENCL_INCLUDE_DIR:PATH=C:/cuda/include
OPENCL_LIBRARY:FILEPATH=C:/cuda/lib/x64/OpenCL.lib
VELO_HAVE_CUDA:INTERNAL=0
VELO_HAVE_OPENCL:INTERNAL=1
"""

inc, lib, path = msvc.dirs_from_cache(CACHE, True)
check("debug include", inc, ["C:/b/vcpkg_installed/x64-windows/include",
                             "C:/cuda/include"])
check("debug libdirs (CUDA off, OpenCL on)",
      lib, ["C:/b/vcpkg_installed/x64-windows/debug/lib", "C:/cuda/lib/x64"])
check("debug path", path, ["C:/b/vcpkg_installed/x64-windows/debug/bin"])
inc, lib, path = msvc.dirs_from_cache(CACHE, False)
check("release libdirs", lib[0], "C:/b/vcpkg_installed/x64-windows/lib")
check("release path", path, ["C:/b/vcpkg_installed/x64-windows/bin"])
both = CACHE.replace("VCPKG_INSTALLED_DIR", "_VCPKG_INSTALLED_DIR").replace(
    "VELO_HAVE_CUDA:INTERNAL=0", "VELO_HAVE_CUDA:INTERNAL=1").replace(
    "C:/cuda/lib/x64/cuda.lib", "C:\\cuda\\lib\\x64\\cuda.lib")
inc, lib, path = msvc.dirs_from_cache(both, False)
check("only _VCPKG_INSTALLED_DIR cached", path,
      ["C:/b/vcpkg_installed/x64-windows/bin"])
check("CUDA on, backslashed library path", lib[1], "C:/cuda/lib/x64")
check("no cache", msvc.dirs_from_cache("", True), ([], [], []))

with tempfile.TemporaryDirectory() as tmp:
    build = Path(tmp) / "build"
    exe = build / "src" / "Debug" / "velo.exe"
    exe.parent.mkdir(parents=True)
    exe.write_text("")
    check("no CMakeCache.txt beside velo", msvc.cache_beside(exe), "")
    # No drive letter: os.pathsep is ":" on a POSIX host running this test.
    plain = CACHE.replace("C:/", "/")
    (build / "CMakeCache.txt").write_text(plain)
    check("CMakeCache.txt found two levels up",
          msvc.cache_beside(exe) == plain, True)
    for var in ("VELO_MSVC_INCLUDE", "VELO_MSVC_LIBDIRS", "VELO_MSVC_PATH"):
        os.environ.pop(var, None)
    msvc.configure_from_env(default_crt="/MDd", velo=exe)
    check("configure reads the cache",
          msvc.EXTRA_INCLUDE[0], "/b/vcpkg_installed/x64-windows/include")
    os.environ["VELO_MSVC_INCLUDE"] = ""
    os.environ["VELO_MSVC_LIBDIRS"] = "/mine"
    msvc.configure_from_env(default_crt="/MDd", velo=exe)
    check("a variable already set wins", msvc.EXTRA_LIBDIRS, ["/mine"])
check("an empty one is filled from the cache",
      msvc.EXTRA_INCLUDE[0], "/b/vcpkg_installed/x64-windows/include")

sys.exit(1 if fails else 0)
