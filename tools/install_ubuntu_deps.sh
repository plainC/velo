#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Install the Ubuntu packages velo's build, tests and tools need, so a fresh
# box matches the development machine. Ubuntu/Debian ONLY (apt-get): it
# refuses politely elsewhere, and so is not one of the tools that run on the
# Mac. The steps after it are docs/dev/new-box.md.
#
#     tools/install_ubuntu_deps.sh [--dry-run] [--simulate] [--minimal]
#                                  [--with-wine | --without-wine] [--list]
#
#   (default)       every group below, wine included
#   --minimal       core, lint and cage only: what the base ladder needs
#                   (a missing optional library only skips its ctest cases)
#   --without-wine  drop the wine group (wine is large; the wine gates are
#                   weekly-only and skip 77 without wine64)
#   --with-wine     the default, spelled out; with --minimal it adds wine
#   --dry-run       print the apt-get command, run nothing
#   --simulate      apt-get -s: resolve every name, install nothing, no root
#   --list          print "group: packages" lines, run nothing
#
# SUDO: the one privileged step is `apt-get install`, run through sudo when
# you are not root (it says so first). Idempotent: apt-get install -y on an
# installed set is a no-op. Nothing but apt is touched: no git config, no
# systemd unit, nothing under $HOME. Package names and the versions the
# development machine ran (Ubuntu 26.04) are in the
# group tables below and checked by tools/install_ubuntu_deps_selftest.sh.

# The package lists are deliberately word-split (several names per variable).
# shellcheck disable=SC2086
set -u

dry=0
simulate=0
minimal=0
wine=default
list=0

usage() {
    sed -n '/^#     tools/,/^# The package lists/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'
}

for a in "$@"; do
    case $a in
    --dry-run) dry=1 ;;
    --simulate) simulate=1 ;;
    --minimal) minimal=1 ;;
    --with-wine) wine=yes ;;
    --without-wine) wine=no ;;
    --list) list=1 ;;
    -h | --help)
        usage
        exit 0
        ;;
    *)
        echo "install_ubuntu_deps: unknown option: $a" >&2
        usage >&2
        exit 2
        ;;
    esac
done

# ---- the groups: <name>: why, then its packages ---------------------------
# (versions as of Ubuntu 26.04 "resolute")

# core: the C11 toolchain and what drives it.
#   build-essential  gcc/g++ 15.2, make 4.4.1, libc6-dev (the default compiler)
#   cmake            4.2.3 (the project's build system)
#   ninja-build      1.13.2 (check_two_stage_build also configures Ninja)
#   git              2.53 (hooks, finish_slice, the clone itself)
#   python3          3.14 (tests/system/run_tests.py and tools/*.py: standard
#                    library only, except classifier_numpy_check.py, which
#                    needs python3-numpy from the tools group)
#   ca-certificates, curl  mingw_deps.sh downloads source tarballs
#   openssh-client   cloning from the LAN git host and the Mac/Windows hops
#   rsync            the sync and backup tools
core_pkgs="build-essential cmake ninja-build git python3 ca-certificates curl
    openssh-client rsync"

# lint: the ladder's format and tidy rungs. All three must be the SAME major
# (21 on super): clang-tidy's check set and clang-format's layout move between
# majors, and a mismatch fails the format dry-run or adds tidy findings.
#   clang-format     1:21.1  (.clang-format; the hook and verify.sh --dry-run)
#   clang-tidy       1:21.1  (.clang-tidy; also ships run-clang-tidy and
#                    clang-tidy-diff-21.py, which verify.sh looks up)
#   clang-tools      1:21.1  (the clang-tools-21 bundle the tidy wrappers use;
#                    it depends on clang-21, which handle_pin_clang needs)
lint_pkgs="clang-format clang-tidy clang-tools"

# cage: the memory cage (tools/memcap.sh) and the scripts' own probes. The
# cage is `systemd-run --user --scope -p MemoryMax=`: it needs a systemd USER
# session, which dbus-user-session provides (see docs/dev/new-box.md).
#   systemd, dbus-user-session  259.5 / the user bus the cage runs on
#   time             1.9  (/usr/bin/time: the GNU time memcap measures with)
#   procps           ps, pgrep, uptime (load checks, stray sweeps)
#   util-linux       flock, taskset, lscpu (lock files, bench pinning, report preambles)
#   iproute2         ss (socket checks the orchestration scripts make before a ladder)
cage_pkgs="systemd dbus-user-session time procps util-linux iproute2"

# sanitizers: build-asan / build-ubsan / build-tsan need only the compiler's
# runtime libraries. gcc-15 pulls libasan8/libubsan1/libtsan2/liblsan0 in as
# dependencies, so the names are spelled out here to make that visible.
#   libasan8 libubsan1 libtsan2 liblsan0   (gcc 16's runtime packages)
#   libc6-dbg        2.43 (readable frames in sanitizer and gdb reports)
sanitizer_pkgs="libasan8 libubsan1 libtsan2 liblsan0 libc6-dbg"

# libs: the optional features CMake auto-detects (a miss is a status line,
# not a failure: the matching ctest cases skip 77).
#   libffi-dev       3.5.2   @extern in the VM (src/CMakeLists.txt FFI_LIBRARY)
#   libssl-dev       3.5.5   tls (find_package(OpenSSL)); openssl the CLI too
#   libsqlite3-dev   3.46    the sqlite3 module (SQLITE3_LIBRARY)
#   libpq-dev        18.6    the libpq module (LIBPQ_LIBRARY, libpq-fe.h)
#   libopenblas-dev  0.3.32  VELO_TENSOR_ACCEL (CBLAS_LIBRARY, cblas.h)
#   ocl-icd-opencl-dev, opencl-headers  OpenCL loader + CL/cl.h (OPENCL_LIBRARY)
#   libicu-dev       78.2    find_package(ICU) in tests/unit: two ICU tests
#                    are IGNORED without it
#   libgirepository-1.0-1, gir1.2-glib-2.0   the GObject-introspection
#                    binder's selftest and the NEEDS_GI_DIAG system rows
#   clinfo, mesa-opencl-icd  list devices / a software-or-GPU ICD for the
#                    opencl gate; a box with Intel or NVIDIA OpenCL installs
#                    that vendor ICD INSTEAD of mesa (CUDA is found only if
#                    the NVIDIA toolkit is present; not apt-installed here)
libs_pkgs="libffi-dev libssl-dev openssl libsqlite3-dev libpq-dev
    libopenblas-dev libicu-dev libgirepository-1.0-1 gir1.2-glib-2.0
    ocl-icd-opencl-dev opencl-headers clinfo mesa-opencl-icd"

# tools: what scripts call (each skips or degrades without it).
#   gdb 17.1         tsan_cores/tsan_lang backtraces
#   strace 6.19      vm_run_syscalls gate
#   doxygen 1.15     the api_doc gates
#   (pkg) shellcheck 0.11  the shell-script lint gates
#   linux-perf       perf, for profiling bench runs by hand
#   python3-numpy 2.3  the classifier_numpy_crosscheck gate (NumPy replays a
#                    velo-trained model; skips 77 without it)
tools_pkgs="gdb strace doxygen shellcheck linux-perf python3-numpy"

# win: the Windows cross-build (cmake/mingw-w64.cmake, tools/mingw_deps.sh).
#   gcc-mingw-w64-x86-64, mingw-w64-x86-64-dev   13.2 / 13.0 (the posix
#                    thread variant is a dependency of the first)
#   perl             mingw_deps.sh builds OpenSSL (Configure is perl)
#   make             mingw_deps.sh builds libffi and OpenSSL
win_pkgs="gcc-mingw-w64-x86-64 mingw-w64-x86-64-dev perl make"

# wine: runs the cross-built unit and system tests (weekly gates).
#   wine64           10.0 (a wine prefix goes on the scratch volume: new-box.md)
wine_pkgs="wine64"

# ---- choose -----------------------------------------------------------------
groups="core lint cage"
if [ "$minimal" = 0 ]; then
    groups="$groups sanitizer libs tools win"
fi
case $wine in
yes) groups="$groups wine" ;;
default) [ "$minimal" = 0 ] && groups="$groups wine" ;;
esac

group_pkgs() {
    case $1 in
    core) echo $core_pkgs ;;
    lint) echo $lint_pkgs ;;
    cage) echo $cage_pkgs ;;
    sanitizer) echo $sanitizer_pkgs ;;
    libs) echo $libs_pkgs ;;
    tools) echo $tools_pkgs ;;
    win) echo $win_pkgs ;;
    wine) echo $wine_pkgs ;;
    esac
}

if [ "$list" = 1 ]; then
    for g in $groups; do
        echo "$g: $(group_pkgs "$g")"
    done
    exit 0
fi

pkgs=""
for g in $groups; do
    pkgs="$pkgs $(group_pkgs "$g")"
done
# one name once, order kept
deduped=""
for p in $pkgs; do
    case " $deduped " in
    *" $p "*) ;;
    *) deduped="$deduped $p" ;;
    esac
done
pkgs=${deduped# }

flags="-y"
[ "$simulate" = 1 ] && flags="-s"
cmd="apt-get install $flags $pkgs"

if [ "$dry" = 1 ]; then
    echo "$cmd"
    exit 0
fi

# ---- run --------------------------------------------------------------------
if ! command -v apt-get >/dev/null 2>&1; then
    echo "install_ubuntu_deps: no apt-get here; this script is for Ubuntu" >&2
    echo "  (Windows: docs/dev/windows-and-wine.md)." >&2
    exit 1
fi
if [ -r /etc/os-release ]; then
    # shellcheck disable=SC1091
    os_id=$(. /etc/os-release && echo "${ID:-}")
    case $os_id in
    ubuntu | debian) ;;
    *) echo "install_ubuntu_deps: note: ID=$os_id is not ubuntu or debian;" \
        "package names may differ" >&2 ;;
    esac
fi

if [ "$simulate" = 1 ] || [ "$(id -u)" = 0 ]; then
    exec apt-get install $flags $pkgs
fi
if ! command -v sudo >/dev/null 2>&1; then
    echo "install_ubuntu_deps: not root and no sudo; run as root" >&2
    exit 1
fi
echo "install_ubuntu_deps: using sudo for: $cmd" >&2
# shellcheck disable=SC2086
exec sudo apt-get install $flags $pkgs
