# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# shellcheck shell=sh
# VELO_PARITY_LIB_PATH -- the extra library search path tools/parity.sh and
# tools/parity-asan.sh share (gitea #569 S0). SOURCE this, do not execute it.
#
#     VELO_PARITY_LIB_PATH=build/tests/fixtures/extern_abi \
#         tools/parity.sh prog.velo
#
# A program that binds a library by bare soname (`@extern[lib="libfoo.so"]`)
# is resolved by NEITHER backend without help: the VM's dlopen needs the
# directory on its search path, and the native link needs the library on
# its command line, because `velo --link-libs` prints aliases only (a soname
# is "a path, not an alias" -- main_emit.c's run_link_libs). The knob is a
# colon-separated list of directories; for each one this sets
#
#   - `-I <dir> -L <dir> -Wl,-rpath,<dir>` plus every `lib*.so` in it, on the
#     native link (`parity_lib_path_flags`). A library the program does not
#     call costs nothing under --as-needed and an unused NEEDED entry
#     otherwise -- the rpath resolves it either way;
#   - the directory at the FRONT of LD_LIBRARY_PATH, exported, so the VM run
#     (and the native run, belt to the rpath) find the same file.
#
# ONE directory serves both the header and the library: the fixture's CMake
# copies its header next to the built .so for exactly this reason. Before
# this, the measurement in docs/extern-marshalling-design.md §2 needed a
# hand-written CC override per run. Unset = no change at all. Directories
# must not contain spaces (the flags are word-split, like --link-libs').

parity_lib_path_flags=""
if [ -n "${VELO_PARITY_LIB_PATH:-}" ]; then
    parity_lp_old_ifs=$IFS
    IFS=:
    for parity_lp_dir in $VELO_PARITY_LIB_PATH; do
        IFS=$parity_lp_old_ifs
        [ -n "$parity_lp_dir" ] || continue
        case $parity_lp_dir in
        /*) ;;
        *) parity_lp_dir=$PWD/$parity_lp_dir ;;
        esac
        if [ ! -d "$parity_lp_dir" ]; then
            echo "VELO_PARITY_LIB_PATH: no directory $parity_lp_dir" >&2
            exit 2
        fi
        parity_lib_path_flags="$parity_lib_path_flags -I $parity_lp_dir -L $parity_lp_dir -Wl,-rpath,$parity_lp_dir"
        for parity_lp_so in "$parity_lp_dir"/lib*.so; do
            [ -f "$parity_lp_so" ] &&
                parity_lib_path_flags="$parity_lib_path_flags $parity_lp_so"
        done
        LD_LIBRARY_PATH=$parity_lp_dir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
        IFS=:
    done
    IFS=$parity_lp_old_ifs
    export LD_LIBRARY_PATH
    # macOS's dlopen reads DYLD_LIBRARY_PATH, never LD_LIBRARY_PATH, and SIP
    # drops every DYLD_* on its way through /bin/sh: parity.sh's run_capped and
    # parity-asan.sh's footprint-cage arm put it back from this copy inside
    # their shell.
    if [ "$(uname -s)" = Darwin ]; then
        VELO_PARITY_DYLD_PATH=$LD_LIBRARY_PATH
        DYLD_LIBRARY_PATH=$LD_LIBRARY_PATH
        export VELO_PARITY_DYLD_PATH DYLD_LIBRARY_PATH
    fi
fi

# parity_absent_extern_header <cc> <prog.velo> <prog.c> <extra-inc>
#                             [cpp-flags...]
#
# After a FAILED compile (gitea #665): print the first header the emitted C
# includes that this compiler cannot find AND that the program's own
# `@extern[header=...]` names -- or nothing. The caller turns a hit into a
# SKIP, the posture the missing-LIBRARY probe already takes: a binding to a
# header this box does not have is a configuration, not an emitter bug. The
# type-check fixtures bind imaginary headers on purpose
# (tests/lang_cases/typecheck/extern_export.velo's extern_out_several names "h.h", which
# exists nowhere), and parity.sh would read them as exit 4, "the
# generated C did not compile" -- the class that means the EMITTER is wrong.
#
# BOTH conditions, never just the first. A header that fails to preprocess but
# that no `header=` in the program names is the emitter's own include (velo's
# runtime, <stdbool.h>, ...), and a toolchain that cannot find those is broken:
# skipping would turn every program into a SKIP and pass the gate vacuously.
# A header bound only inside an IMPORTED module is not recognised and stays an
# exit 4 -- the conservative side. Two more guards keep a real bug from
# reading as a SKIP (review): a non-empty <extra-inc> (`velo --include-flags`
# claimed to know where this program's headers live, so a miss is VELO's bug
# -- a dropped -isystem for libpq-fe.h must stay exit 4), and a toolchain that
# cannot preprocess <stddef.h> with the same flags (a lost sysroot would make a
# libc `header="<math.h>"` read as absent). Each probe preprocesses `#include <h>` from
# the emitted C's directory, so a quoted header resolves exactly as the real
# compile resolves it. <cc> is word-split, as every caller already does.
parity_absent_extern_header() {
    parity_ah_cc=$1
    parity_ah_velo=$2
    parity_ah_c=$3
    parity_ah_inc=$4
    shift 4
    [ -z "$parity_ah_inc" ] || return 0
    parity_ah_dir=$(dirname "$parity_ah_c")
    # shellcheck disable=SC2086 # cc is a word list
    (cd "$parity_ah_dir" && printf '#include <stddef.h>\n' |
        $parity_ah_cc -E -x c - "$@" -o /dev/null) >/dev/null 2>&1 ||
        return 0
    sed -n 's/^#[[:space:]]*include[[:space:]]*\([<"][^>"]*[>"]\).*/\1/p' \
        "$parity_ah_c" | while IFS= read -r parity_ah_h; do
        # The attribute spelling of this include: a quoted include came from
        # `header="h.h"`, an angled one from `header="<h.h>"`.
        case $parity_ah_h in
        \"*) parity_ah_attr="header=$parity_ah_h" ;;
        *) parity_ah_attr="header=\"$parity_ah_h\"" ;;
        esac
        grep -qF -- "$parity_ah_attr" "$parity_ah_velo" || continue
        # shellcheck disable=SC2086 # cc and the flags are word lists
        if ! (cd "$parity_ah_dir" &&
            printf '#include %s\n' "$parity_ah_h" |
            $parity_ah_cc -E -x c - "$@" -o /dev/null) >/dev/null 2>&1; then
            printf '%s\n' "$parity_ah_h"
            break
        fi
    done
}

# parity_missing_libs <cc> <link-libs words...>: print the `-l` words of a
# `velo --link-libs` answer this system cannot link (space-separated; empty
# when all link). THE ONE COPY of the probe tools/parity.sh, parity-asan.sh
# and parity-ubsan.sh use to turn "this box lacks the program's optional
# library" into a SKIP. A `-L` word (gitea #426: the CUDA toolkit's lib64)
# is not a library but where the next `-l` is found, so every probe carries
# all of them -- probed alone, `-lnvrtc` reads as missing on a box that has
# it. Probed by linking a trivial program, the one answer that matches what
# the real link will do.
parity_missing_libs() {
    _pml_cc=$1
    shift
    _pml_dirs=""
    for _pml_l in "$@"; do
        case $_pml_l in -L*) _pml_dirs="$_pml_dirs $_pml_l" ;; esac
    done
    _pml_missing=""
    for _pml_l in "$@"; do
        case $_pml_l in -L*) continue ;; esac
        # shellcheck disable=SC2086
        if ! echo 'int main(void){return 0;}' |
            $_pml_cc -x c - $_pml_dirs "$_pml_l" -o /dev/null 2>/dev/null; then
            _pml_missing="$_pml_missing $_pml_l"
        fi
    done
    printf '%s' "$_pml_missing"
}
