#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# mingw_deps.sh — build OpenSSL + libffi for the MinGW-w64 cross build
# (cmake/mingw-w64.cmake) into a USER prefix. No sudo. gitea #129 S3a.
#
#   tools/mingw_deps.sh [--prefix DIR] [--only openssl|libffi] [--force]
#                       [-j N] [--dry-run] [--help]
#
# Prefix: --prefix, else $VELO_MINGW_PREFIX, else
# $HOME/.local/x86_64-w64-mingw32. cmake/mingw-w64.cmake reads the same
# variable, so a fresh build-win finds the headers and static libs.
#
# Versions and SHA256s are PINNED below (checksums match the publishers'
# own release assets); a download that does not match is deleted and the
# script fails. A component is skipped when <prefix>/.velo-deps/<name>-<ver>
# exists (--force rebuilds). Sources and build dirs live under the scratch
# root (tools/scratch_root.sh, never the tmpfs /tmp) and are removed on
# success. -j defaults to min(nproc, 4): other lanes share the box.

set -euo pipefail
# A caller's compiler environment must not leak into the cross builds.
unset CC CXX CPP CFLAGS CXXFLAGS CPPFLAGS LDFLAGS LIBS

OPENSSL_VER=3.5.9
OPENSSL_URL="https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VER}/openssl-${OPENSSL_VER}.tar.gz"
OPENSSL_SHA256=603f5602e2eef00d77fbd429d34dcd5822bb301757a1bc9cdb24c670f1eb859a
LIBFFI_VER=3.4.8
LIBFFI_URL="https://github.com/libffi/libffi/releases/download/v${LIBFFI_VER}/libffi-${LIBFFI_VER}.tar.gz"
LIBFFI_SHA256=bc9842a18898bfacb0ed1252c4febcc7e78fa139fd27fdc7a3e30d9d9356119b

TRIPLE=x86_64-w64-mingw32
prefix=${VELO_MINGW_PREFIX:-$HOME/.local/x86_64-w64-mingw32}
only=
force=0
dry=0
jobs=$(nproc 2>/dev/null || echo 2)
[ "$jobs" -gt 4 ] && jobs=4

usage() {
    sed -n '4,19p' "$0" | sed 's/^# \{0,1\}//'
}
die() {
    echo "mingw_deps: $*" >&2
    exit 1
}

while [ $# -gt 0 ]; do
    case $1 in
    --help | -h)
        usage
        exit 0
        ;;
    --prefix)
        [ $# -ge 2 ] || die "--prefix needs a directory"
        prefix=$2
        shift
        ;;
    --only)
        [ $# -ge 2 ] || die "--only needs openssl or libffi"
        only=$2
        shift
        ;;
    --force) force=1 ;;
    --dry-run | -n) dry=1 ;;
    -j)
        [ $# -ge 2 ] || die "-j needs a number"
        jobs=$2
        shift
        ;;
    -j[0-9]*) jobs=${1#-j} ;;
    *) die "unknown argument: $1 (see --help)" ;;
    esac
    shift
done
case $only in "" | openssl | libffi) ;; *) die "--only takes openssl or libffi" ;; esac
case $jobs in '' | *[!0-9]* | 0) die "-j needs a positive integer" ;; esac
[ "$jobs" -le 8 ] || die "-j$jobs exceeds the ceiling of 8 (CLAUDE.md memory caps)"
[ "$jobs" -le 4 ] || echo "mingw_deps: note: -j$jobs exceeds the shared-box default of 4" >&2
case $prefix in /*) ;; *) die "--prefix must be an absolute path: $prefix" ;; esac

stampdir=$prefix/.velo-deps
want() { [ -z "$only" ] || [ "$only" = "$1" ]; }
installed() { [ "$force" -eq 0 ] && [ -e "$stampdir/$1-$2" ]; }

plan() {
    echo "prefix: $prefix   jobs: $jobs   force: $force"
    for c in openssl libffi; do
        want $c || continue
        eval "ver=\$$(echo $c | tr a-z A-Z)_VER url=\$$(echo $c | tr a-z A-Z)_URL"
        if installed $c "$ver"; then
            echo "  $c $ver: already installed (stamp), skip"
        else
            echo "  $c $ver: download $url, verify sha256, cross-build, install"
        fi
    done
}

if [ "$dry" -eq 1 ]; then
    plan
    exit 0
fi

command -v "$TRIPLE-gcc" >/dev/null ||
    die "$TRIPLE-gcc not found (apt install gcc-mingw-w64-x86-64)"
command -v make >/dev/null || die "make not found"
if want openssl; then
    command -v perl >/dev/null || die "perl not found (OpenSSL's Configure needs it)"
fi
if command -v curl >/dev/null; then
    fetch() { curl -fsSL --retry 3 -o "$2" "$1"; }
elif command -v wget >/dev/null; then
    fetch() { wget -q -O "$2" "$1"; }
else
    die "neither curl nor wget found"
fi
command -v sha256sum >/dev/null || die "sha256sum not found"

here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/scratch_root.sh
. "$here/scratch_root.sh"
velo_scratch_require_space
mkdir -p "$VELO_SCRATCH" "$prefix" "$stampdir"
work=$(mktemp -d "$VELO_SCRATCH/mingw_deps_XXXXXX")
trap 'rc=$?; [ "$rc" -eq 0 ] || echo "mingw_deps: build dir kept for inspection: $work" >&2' EXIT

# fetch_verified <name> <url> <sha256> -> sets $tarball
fetch_verified() {
    tarball=$work/$(basename "$2")
    echo "mingw_deps: downloading $2"
    fetch "$2" "$tarball" || die "download failed: $2 (network? proxy?)"
    got=$(sha256sum "$tarball" | cut -d' ' -f1)
    if [ "$got" != "$3" ]; then
        rm -f "$tarball"
        die "SHA256 mismatch for $1: expected $3, got $got"
    fi
}

build_openssl() {
    fetch_verified openssl "$OPENSSL_URL" "$OPENSSL_SHA256"
    tar -xzf "$tarball" -C "$work"
    (
        cd "$work/openssl-$OPENSSL_VER"
        ./Configure mingw64 --cross-compile-prefix="$TRIPLE-" no-shared \
            no-tests --prefix="$prefix" --libdir=lib
        make -j"$jobs"
        make install_sw
    )
}

build_libffi() {
    fetch_verified libffi "$LIBFFI_URL" "$LIBFFI_SHA256"
    tar -xzf "$tarball" -C "$work"
    mkdir "$work/libffi-build"
    (
        cd "$work/libffi-build"
        "$work/libffi-$LIBFFI_VER/configure" --host="$TRIPLE" \
            --prefix="$prefix" --disable-shared --enable-static \
            --disable-docs
        make -j"$jobs"
        make install
    )
}

for c in openssl libffi; do
    want $c || continue
    eval "ver=\$$(echo $c | tr a-z A-Z)_VER"
    if installed $c "$ver"; then
        echo "mingw_deps: $c $ver already installed in $prefix (use --force)"
        continue
    fi
    "build_$c"
    rm -f "$stampdir/$c"-*
    : >"$stampdir/$c-$ver"
    echo "mingw_deps: installed $c $ver into $prefix"
done

rm -rf "$work"
echo "mingw_deps: done. cmake/mingw-w64.cmake reads VELO_MINGW_PREFIX (default $HOME/.local/x86_64-w64-mingw32)."
