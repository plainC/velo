#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# check-header-weight.sh — enforce the core-header include guardrails from
# CLAUDE.md. These rules are deterministic, so they live here in tooling rather
# than as judgment items in the velo-reviewer subagent. Exit non-zero on any
# violation. Run standalone or from the git pre-commit hook.
#
# Note: no `set -e` — the `[ test ] && fail` idiom below legitimately yields a
# non-zero compound when a test is false, which `set -e` would mistake for an
# error. Violations are tracked in $status and surfaced via the final exit.
set -u

root=$(git rev-parse --show-toplevel 2>/dev/null || echo .)
inc="$root/include/velo"
status=0

fail() {
    printf 'header-weight: %s\n' "$1" >&2
    status=1
}

# Emit the bare names of every system include (<...>) in a file, one per line.
sys_includes() {
    grep -oE '^[[:space:]]*#[[:space:]]*include[[:space:]]*<[^>]+>' "$1" \
        2>/dev/null | sed -E 's/.*<([^>]+)>.*/\1/'
}

HEAVY='stdio.h stdlib.h string.h pthread.h'

# Flag a header that includes any system header outside its allow-list.
check_allowlist() {
    file=$1
    shift
    allowed=" $* "
    [ -f "$file" ] || return 0
    for name in $(sys_includes "$file"); do
        case "$allowed" in
        *" $name "*) : ;;
        *) fail "$file includes <$name> (only allowed: $*)" ;;
        esac
    done
}

# Emit every project include ("...") in a file, one per line.
proj_includes() {
    grep -oE '^[[:space:]]*#[[:space:]]*include[[:space:]]*"[^"]+"' "$1" \
        2>/dev/null | sed -E 's/.*"([^"]+)".*/\1/'
}

# Flag a header that includes any PROJECT header outside its allow-list.
check_proj_allowlist() {
    file=$1
    shift
    allowed=" $* "
    [ -f "$file" ] || return 0
    for name in $(proj_includes "$file"); do
        case "$allowed" in
        *" $name "*) : ;;
        *) fail "$file includes \"$name\" (only allowed: $*)" ;;
        esac
    done
}

# Flag a header that includes any of the named heavy system headers.
check_forbidden() {
    file=$1
    shift
    [ -f "$file" ] || return 0
    for name in $(sys_includes "$file"); do
        for bad in "$@"; do
            [ "$name" = "$bad" ] &&
                fail "$file includes <$name> (heavy header forbidden in a core header)"
        done
    done
}

# macros.h — only <stddef.h>, <stdint.h>
check_allowlist "$inc/macros.h" stddef.h stdint.h

# config.h — zero system headers (pure constants)
if [ -f "$inc/config.h" ] && [ -n "$(sys_includes "$inc/config.h")" ]; then
    fail "$inc/config.h must include zero system headers"
fi

# types.h, task.h, scheduler.h — lightweight only; no heavy headers
for h in types.h task.h scheduler.h; do
    check_forbidden "$inc/$h" $HEAVY
done

# lang/cgkeyed.h — the keyed-container library BOTH backends compile (gitea
# #412 S1, DEC-412-6): it sits inside every emitted unit AND in the VM's
# set.c/dict.c, so it may depend on the arena, the keyed-hash seam
# (velo/hashkey.h, a leaf of standard headers) and velo/types.h only. Never
# velo/lang/cgrt.h -- its thread-local fault latch would give the VM a
# private, never-bound latch whose OOM arm _Exit(1)s instead of faulting --
# and never velo/lang/value.h, the VM's tagged slot the emitted C must not see.
check_proj_allowlist "$inc/lang/cgkeyed.h" velo/arena.h velo/hashkey.h \
    velo/lang/int_ops.h velo/types.h

# lang/cgstr.h -- the string span core BOTH backends compile (gitea #533 S1,
# DEC-533-2 (a)): it sits inside every emitted unit that has a str AND in the
# VM's string/native/dict/list units and the checker. The same two bans as
# cgkeyed.h, for the same reasons (cgrt.h's never-bound latch, value.h's
# tagged slot); its project dependencies are the leaf formatlang.h (the
# strtod ERANGE rule its parse reads) and the leaf int_ops.h (the repeat and
# justify length cap).
check_proj_allowlist "$inc/lang/cgstr.h" velo/lang/formatlang.h \
    velo/lang/int_ops.h

# lang/cgstruct.h -- the derived-dunder routines BOTH backends call (gitea
# #560 S5, DEC-560-5 (a)): inside every emitted unit with a @derive'd struct
# AND in the VM's vm.c. The same two bans as cgkeyed.h; its dependencies are
# the leaf codecs a field's value is compared, hashed or rendered by.
check_proj_allowlist "$inc/lang/cgstruct.h" velo/lang/cgstr.h \
    velo/lang/int_ops.h velo/lang/render.h velo/lang/type.h

# lang/render.h -- THE renderer BOTH backends call (gitea #547 S1, DEC-547-1
# (a)): inside every emitted unit (through cgstruct.h, cgobj.h) AND in the
# VM's native.c / vm.c. The same two bans as cgkeyed.h; its dependencies are
# the leaf codecs a slot is rendered by (cgkeyed.h's float-slot codec, the
# str span, the float repr, the bytes repr, UTF-8) and the kind enum.
check_proj_allowlist "$inc/lang/render.h" velo/lang/bytesrepr.h \
    velo/lang/cgkeyed.h velo/lang/cgstr.h velo/lang/formatlang.h \
    velo/lang/type.h velo/lang/utf8.h

exit $status
