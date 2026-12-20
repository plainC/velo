#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# THE CHECKED-IN PRELUDE TOKEN TABLE MUST MATCH THE PRELUDE (ctest
# prelude_tokens_generated_fresh). src/velo/lang/prelude_tokens.gen.c is the
# embedded src/velo/lang/stdlib/prelude.velo lexed by the real lexer
# (tools/prelude_tokens_gen.c), so the loader copies it instead of lexing the
# prelude in every compile. It is checked in, like the compiler passes and the
# codegen tables, so a cross build needs no host tool. This re-runs the
# just-built generator and diffs its output against the checked-in file. A
# stale table is never wrong at run time (the loader checks the source hash
# and lexes instead, with a note in a Debug build), only slow.
#
# Usage: check_prelude_tokens_fresh.sh [--fix] <velo_prelude_tokens_gen>
# --fix rewrites the checked-in table with the generator's output.
# Exit: 0 fresh (or fixed), 1 stale, 2 usage / generator failure.
set -eu

fix=0
if [ "${1:-}" = "--fix" ]; then
    fix=1
    shift
fi
if [ $# -ne 1 ] || [ ! -x "$1" ]; then
    echo "usage: check_prelude_tokens_fresh.sh [--fix] <velo_prelude_tokens_gen>" >&2
    exit 2
fi
gen=$1
root=$(cd "$(dirname "$0")/.." && pwd)
table=$root/src/velo/lang/prelude_tokens.gen.c

tmp=$(mktemp -d "${TMPDIR:-/tmp}/velo-preludetoks.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM

# The generator is a fixed, small program over an embedded source (no input):
# its output is a few dozen KiB, bounded by the prelude's size.
if ! "$gen" >"$tmp/fresh.c"; then
    echo "check_prelude_tokens_fresh: $gen failed" >&2
    exit 2
fi
if cmp -s "$table" "$tmp/fresh.c"; then
    echo "check_prelude_tokens_fresh: fresh ($table)"
    exit 0
fi
if [ "$fix" -eq 1 ]; then
    cp "$tmp/fresh.c" "$table"
    echo "check_prelude_tokens_fresh: rewrote $table"
    exit 0
fi
echo "check_prelude_tokens_fresh: STALE: $table does not match the prelude" >&2
diff -u "$table" "$tmp/fresh.c" | head -40 >&2 || true
echo "  fix: sh $0 --fix $gen" >&2
exit 1
