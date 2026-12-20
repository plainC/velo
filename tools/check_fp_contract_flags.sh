#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# NO FLOATING-POINT CONTRACTION IN A GNU / CLANG BUILD. Every compile command
# in a CMake compile_commands.json (only those whose source path contains
# <substr>, when given) must carry -ffp-contract=off: a fused multiply-add
# rounds `a * b + c` once where the VM rounds twice, and gcc in GNU mode
# (CMake's default gnu11) fuses on an FMA host and ignores the source pragma
# in include/velo/lang/fp_contract.h. Gate `fp_contract_flags` runs it on
# velo's own build; tools/cmake_app_gate.sh and cmake_lib_gate.sh run it on
# the generated unit the cmake/ helpers compile.
#
# Usage: check_fp_contract_flags.sh <compile_commands.json> [<substr>]
# Exit: 0 every matched command carries the flag; 1 one does not (each is
# named); 2 usage, an unreadable file, or no command matched.
set -eu

[ $# -ge 1 ] && [ $# -le 2 ] || {
    echo "usage: check_fp_contract_flags.sh <compile_commands.json> [<substr>]" >&2
    exit 2
}
db=$1
want=${2:-}
[ -r "$db" ] || {
    echo "check_fp_contract_flags: cannot read $db" >&2
    exit 2
}

# CMake writes one "command" line, then its "file" line, per entry.
rc=0
awk -v want="$want" '
    /^[[:space:]]*"command":/ { cmd = $0; next }
    /^[[:space:]]*"file":/ {
        file = $0
        sub(/^[[:space:]]*"file":[[:space:]]*"/, "", file)
        sub(/",?[[:space:]]*$/, "", file)
        if (want != "" && index(file, want) == 0) {
            next
        }
        seen++
        # The LAST -ffp-contract= wins, so a later =fast undoes an =off.
        last = cmd
        while (match(last, /-ffp-contract=/)) {
            last = substr(last, RSTART + RLENGTH)
        }
        if (last == cmd || last !~ /^off([[:space:]]|"|$)/) {
            print "no -ffp-contract=off: " file
            bad++
        }
    }
    END {
        if (seen == 0) {
            exit 2
        }
        printf "check_fp_contract_flags: %d of %d compile commands lack the flag\n", bad, seen
        exit bad > 0 ? 1 : 0
    }
' "$db" || rc=$?
if [ "$rc" = 2 ]; then
    echo "check_fp_contract_flags: no compile command matched in $db" >&2
fi
exit "$rc"
