#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Print the runtime archives under <dir>, one line, space-separated: what a
# native velo program links, and the ONE shell copy of that list (CMake's is
# VELO_RUNTIME_ARCHIVES_* in src/CMakeLists.txt). Compiler and tool archives
# are never named: docs/dev/architecture-layers.md, gate
# runtime_link_boundary. Prints nothing unless all three exist, so a build dir
# from before the split reads as "no libs" at every caller.
#
# <dir> is a build dir or its src/ dir. An archive is taken from the canonical
# CMake path (<dir>/<name>, then <dir>/src/<name>) when it exists. Otherwise
# the tree is searched, but never inside a NESTED build tree (a directory
# below <dir> holding its own CMakeCache.txt, e.g. a sub-build the nightly
# leaves under build/): its archives can be stale and of another ABI. Two or
# more candidates outside nested trees are AMBIGUOUS and refused (stderr
# names them, stdout stays empty). The three come from one tree: all
# canonical or none (a mixed set is refused).
#
# With --link the list is printed ready for a link line: inside
# -Wl,--start-group/--end-group (the archives refer to each other), except
# where the linker is Apple's, which has no groups and needs none (it searches
# every archive until nothing is undefined). Nothing found still prints
# nothing.
#
# Usage: runtime_archives.sh [--link] <dir>
link=no
if [ "${1:-}" = --link ]; then
    link=yes
    shift
fi
dir=$1
while [ "${dir%/}" != "$dir" ] && [ -n "${dir%/}" ]; do
    dir=${dir%/}
done
out=
ncanon=0
for name in libvelo_lang_rt.a libvelo_lib.a libvelo_core.a; do
    path=
    for cand in "$dir/$name" "$dir/src/$name"; do
        if [ -f "$cand" ]; then
            path=$cand
            ncanon=$((ncanon + 1))
            break
        fi
    done
    if [ -z "$path" ]; then
        found=
        count=0
        nl='
'
        # Newline-split with globbing off: a path may hold a space or a `*`.
        set -f
        oldifs=$IFS
        IFS=$nl
        for m in $(find -H "$dir" -name "$name" 2>/dev/null | sort); do
            IFS=$oldifs
            nested=no
            d=$(dirname -- "$m")
            while [ "$d" != "$dir" ] && [ "$d" != / ] && [ "$d" != . ]; do
                if [ -f "$d/CMakeCache.txt" ]; then
                    nested=yes
                    break
                fi
                d=$(dirname -- "$d")
            done
            IFS=$nl
            [ "$nested" = no ] || continue
            found="$found$nl$m"
            count=$((count + 1))
        done
        IFS=$oldifs
        set +f
        [ "$count" -ne 0 ] || exit 0
        if [ "$count" -gt 1 ]; then
            echo "runtime_archives.sh: ambiguous $name under $dir:$(printf %s "$found" | tr "\n" " ")" >&2
            exit 0
        fi
        path=${found#"$nl"}
    fi
    out="$out$path "
done
# One link line is never a mix of trees: canonical for all three or for none.
if [ "$ncanon" -ne 0 ] && [ "$ncanon" -ne 3 ]; then
    echo "runtime_archives.sh: under $dir only $ncanon of 3 archives are at the canonical path; refusing a mixed set" >&2
    exit 0
fi
if [ "$link" = yes ] && [ "$(uname -s)" != Darwin ]; then
    out="-Wl,--start-group ${out}-Wl,--end-group"
fi
printf '%s' "$out"
