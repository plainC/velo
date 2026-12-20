#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Writes the generated API reference into <out-dir> (docs/api/ in the repo):
#   README.md        the index
#   stdlib/<m>.md    one page per standard-library module
#   c/<header>.md    one page per public C header, and c/c-runtime.md
# The stdlib pages need a built velo (`velo --outline --json`): $VELO_BIN, set
# by tools/check_docgen_fresh.sh --velo. Everything is python3 -I over the
# sources the api_documented gate reads; no doxygen.
#
# Usage: api.sh <repo-root> <out-dir>
set -eu
[ $# -eq 2 ] || { echo "usage: api.sh <repo-root> <out-dir>" >&2; exit 2; }
root=$1
out=$2
: "${VELO_BIN:?api.sh: VELO_BIN names the velo binary (check_docgen_fresh.sh --velo)}"
here=$root/tools/docgen
tmp=$(mktemp -d "${TMPDIR:-/tmp}/velo-docgen-api.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

mkdir -p "$out/stdlib" "$out/c"
python3 -I "$here/api_stdlib.py" --velo "$VELO_BIN" \
    --stdlib "$root/src/velo/lang/stdlib" --out "$out/stdlib" \
    --index "$tmp/stdlib.json"
python3 -I "$here/api_c.py" --include "$root/include/velo" --out "$out/c"
python3 -I "$here/api_index.py" --stdlib-index "$tmp/stdlib.json" \
    --out "$out/README.md"
