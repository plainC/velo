#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# ROUTING PIN for `--ast-census-impl` / VELO_AST_CENSUS_IMPL (gitea #375).
# The velo pass and the C hook agree on every answer by design, so a
# comparison of their results cannot show that the flag selects anything.
# `velo --ast-roundtrip` prints "ast-roundtrip-census: N tasks by the velo
# pass, M by the C hook" -- the report's routing witnesses, bumped at the
# site that actually runs each implementation. Exactly one must be nonzero.
#
# Usage: ast_census_impl_smoke.sh <velo-binary> <repo-root>
set -eu
velo=$1
root=$2
prog=$root/examples/ack.velo

line() { # <flag-or-empty> <env-or-empty>
    if [ -n "$2" ]; then
        VELO_AST_CENSUS_IMPL="$2"
        export VELO_AST_CENSUS_IMPL
    else
        unset VELO_AST_CENSUS_IMPL || true
    fi
    "$velo" --ast-roundtrip $1 "$prog" 2>&1 |
        grep '^ast-roundtrip-census: '
}
expect() { # <label> <got> <want>
    if [ "$2" != "$3" ]; then
        echo "FAIL $1: got '$2', want '$3'" >&2
        exit 1
    fi
}
nz() { # <line>: "pass=<0|nz> hook=<0|nz>"
    echo "$1" | awk '{p=($2>0)?"nz":"0"; h=($8>0)?"nz":"0"; print "pass=" p " hook=" h}'
}

expect "default" "$(nz "$(line '' '')")" "pass=nz hook=0"
expect "flag velo" "$(nz "$(line --ast-census-impl=velo '')")" "pass=nz hook=0"
expect "flag c" "$(nz "$(line --ast-census-impl=c '')")" "pass=0 hook=nz"
expect "env c" "$(nz "$(line '' c)")" "pass=0 hook=nz"
expect "env velo" "$(nz "$(line '' velo)")" "pass=nz hook=0"
expect "flag beats env" "$(nz "$(line --ast-census-impl=velo c)")" "pass=nz hook=0"
echo "ast_census_impl_routing: ok"
