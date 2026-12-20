#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# GENERATED C CARRIES THE LICENSE OF ITS VELO SOURCE, NEVER ONE OF VELO'S.
# What the compiler emits belongs to whoever owns the source (LICENSES/
# Velo-Tool-exception.txt), so the generator copies the source's own SPDX line to
# line 1 of each file it writes and invents none. This gate pins both halves on
# --emit-c, --emit-module and --emit-lib: the line travels, and a source with no
# line gets no notice at all, even when it imports a stdlib module whose file
# states the runtime license. A line that could close the C comment is dropped.
#
# Usage: check_emit_license.sh <velo-binary>
set -u

velo=${1:?usage: check_emit_license.sh <velo-binary>}
self=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/memcap.sh
. "$self/memcap.sh"
velo_memcap_guard_binary "$velo"

tmp=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo_emit_license_XXXXXX") ||
    exit 2
trap 'rm -rf "$tmp"' EXIT
cd "$tmp" || exit 2
fails=0

fail() {
    echo "check_emit_license: $1" >&2
    fails=$((fails + 1))
}

# emit <out> <flags...>: runs velo in the cage, stdout to <out>.
emit() {
    out=$1
    shift
    rc=0
    velo_memcap_run_capped "$tmp/rc" 2097152 120 \
        "'$velo' $* >'$out' 2>'$out.err'" || rc=$?
    [ "$rc" -eq 0 ] || fail "velo $* exited $rc: $(head -c 400 "$out.err")"
}

body='"""m."""
from math import sqrt


task main() -> int:
    """m."""
    print(sqrt(4.0))
    return 0
'
lib='"""m."""


@export
task add(a: int, b: int) -> int:
    """a."""
    return a + b
'

line='SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception'
want="/* $line */"

{
    printf '#!/usr/bin/env velo\n# %s\n# Copyright (c) 2026 A. Author\n' "$line"
    printf '%s' "$body"
} >with.velo
printf '# %s\n%s' "$line" "$lib" >withlib.velo
printf '%s' "$body" >without.velo
printf '%s' "$lib" >withoutlib.velo
{
    printf '# SPDX-License-Identifier: MIT */ int evil;\n'
    printf '%s' "$body"
} >hostile.velo
{
    printf '"""m."""\n\n# %s\n\n' "$line"
    printf '%s' "$body" | sed 1d
} >below.velo

emit with.c --emit-c with.velo
emit withm.c --emit-module with.velo
emit withlib.c --emit-lib --emit-lib-header=withlib.gen.h withlib.velo
for f in with.c withm.c withlib.c withlib.gen.h; do
    [ "$(head -n 1 "$f")" = "$want" ] ||
        fail "$f: line 1 is not the source's SPDX line"
    [ "$(grep -c 'SPDX-License-Identifier' "$f")" -eq 1 ] ||
        fail "$f: want exactly one SPDX line"
done

emit without.c --emit-c without.velo
emit withoutm.c --emit-module without.velo
emit withoutlib.c --emit-lib --emit-lib-header=withoutlib.gen.h withoutlib.velo
emit hostile.c --emit-c hostile.velo
emit below.c --emit-c below.velo
for f in without.c withoutm.c withoutlib.c withoutlib.gen.h hostile.c below.c; do
    if grep -qE 'SPDX|GPL|evil' "$f"; then
        fail "$f: carries a notice its source does not state"
    fi
done

[ "$fails" -eq 0 ] || exit 1
echo "check_emit_license: ok"
