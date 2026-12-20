#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Velo mangling-joint guard — the joint is OWNED (mangle_reserved.h), not
# SPELLED.
#
# The compiler mints C names by joining two halves with `___`, and the lexer
# reserves that run so no source can forge one. That rule is held in several
# hands (the lexer reserves it; the checker and the C backend mint with it), and
# when each hand spelled it for itself, moving it was a sweep across ~40 sites
# in five mechanisms — which took four review rounds and produced three real
# defects, every one "two places must agree, and only one moved" (backlog #30).
#
# mangle_reserved.h owns the spelling, VELO_MANGLE_SEP (runtime side, so the
# line lexer reserves what the compiler's lexer does); mangle.h includes it and
# builds every family's joint from it. This guard keeps it owned: a NEW
# minting family that writes the joint into a string literal of its own would
# work today and drift on the next change, exactly like the last one did. A
# convention that nothing checks is a convention that something eventually
# violates.
#
# The rule: outside mangle_reserved.h, no C source under src/velo or
# include/velo (mangle.h included) may put the joint inside a string literal.
# Comments may — they illustrate what is minted, and that is the point of them.
# Use VELO_MANGLE_SEP instead.
#
# WHAT THIS DOES NOT CATCH, and do not read it as catching: a joint built
# character by character (`buf[n++] = '_';` three times over) is invisible to
# any grep, and that is not a hypothetical — it is how typecheck.c's two mono
# minters spelled it, which is why the `___` sweep could not see them. The
# guard covers the four string-literal mechanisms. The fifth is why the fix is
# a HELPER and not a lint: velo_mangle_for_temp / VELO_MANGLE_SEP are what make
# the drift unrepresentable; this only keeps the easy path honest.
set -eu

root=$(git rev-parse --show-toplevel 2>/dev/null || echo .)
cd "$root"

owner='include/velo/lang/mangle_reserved.h'

# `".*___` — the joint inside a string literal. NOT `"[^"]*___`: ugrep (which
# ships as `grep` on some systems) silently matches NOTHING for that pattern,
# so the guard would pass by never looking. This spelling is verified to fire
# on both GNU grep and ugrep; if you change it, plant a violation and watch it
# fail before you trust it.
# A checked-in GENERATED unit (`*.gen.c` / `*.gen.h`, e.g.
# src/velo/lang/passes/) is skipped: it is the emitter's OUTPUT, where a minted
# name may sit on a line after a string literal, not a site that mints;
# tools/check_gen_fresh.sh holds it to the emitter instead.
# `*.inc` too: vm.c's dispatch-switch bodies are textual fragments
# (src/velo/lang/vm_ops_*.inc, gitea #410 S2), and code moved out of a .c
# must not move out of this guard's sight with it.
hits=$(grep -rnE '".*___' src/velo include/velo \
    --include='*.c' --include='*.h' --include='*.inc' 2>/dev/null |
    grep -vF "${owner}:" |
    grep -vE '^[^:]+\.gen\.[ch]:' |
    grep -vE '^[^:]+:[0-9]+:[[:space:]]*(\*|/\*|//)' || true)

if [ -n "$hits" ]; then
    echo "check-mangle-joint: the joint is spelled outside ${owner}:" >&2
    printf '%s\n' "$hits" >&2
    echo "" >&2
    echo "Use VELO_MANGLE_SEP (velo/lang/mangle_reserved.h, which" >&2
    echo "velo/lang/mangle.h includes) so the lexers' reservation" >&2
    echo "and every minter cannot disagree. See docs/backlog-done.md #30." >&2
    exit 1
fi

exit 0
