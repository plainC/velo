# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# shellcheck shell=sh
# The loaded-host retry of tools/term_restore.sh's rows (gitea #949). SOURCE it
# after defining `fail <message>`. A failed row gets ONE more run on a loaded
# host only; one that then passes prints `FLAKE term_restore: <label>`; an idle
# host never retries. VELO_TERM_RESTORE_LOAD_X (1-9) forces the load factor.

loaded() {
    x=${VELO_TERM_RESTORE_LOAD_X:-$(awk -v n="$(nproc 2>/dev/null || echo 4)" \
        '{ x = int($1 / n) + 1; if (x > 3) x = 3; print x }' /proc/loadavg \
        2>/dev/null || echo 1)}
    case $x in
    [1-9]) ;;
    *)
        echo "term_restore: VELO_TERM_RESTORE_LOAD_X must be 1-9, got '$x'" >&2
        exit 2
        ;;
    esac
    [ "$x" -gt 1 ]
}

# retried <label> <function> [args]: run the function; on its failure, once more
# when the host is loaded. The function returns nonzero WITHOUT counting a
# failure and leaves its message in $why.
retried() {
    label=$1
    shift
    why=
    if "$@"; then
        return 0
    fi
    if loaded; then
        echo "term_restore: $label: retrying once (loaded host): $why"
        if "$@"; then
            echo "FLAKE term_restore: $label"
            return 0
        fi
    fi
    fail "$why"
}
