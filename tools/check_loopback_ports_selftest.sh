#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Self-test of tools/check_loopback_ports.sh (ctest loopback_ports_tooling): a
# gate is a claim until its bug is replanted. A throwaway corpus under mktemp,
# one scenario per row; the real tests/ tree is never read. The negative rows
# pin the narrowing of gitea #2024: a 4-5 digit number counts as a port only
# where it reaches a port position.
set -u
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d "${VELO_SELFTEST_TMP:-/var/tmp}/velo-loopback-st.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM
fails=0

# run <name> <want-rc> <want-text> : the gate on the corpus under $tmp/root.
run() {
    name=$1 want=$2 text=$3
    out=$(sh "$here/check_loopback_ports.sh" "$tmp/root" 2>&1)
    got=$?
    if [ "$got" -ne "$want" ]; then
        printf 'FAIL %s: exit %s, want %s: %s\n' "$name" "$got" "$want" "$out" >&2
        fails=$((fails + 1))
        return
    fi
    case $out in
    *"$text"*) printf 'ok   %s\n' "$name" ;;
    *)
        printf 'FAIL %s: no "%s" in: %s\n' "$name" "$text" "$out" >&2
        fails=$((fails + 1))
        ;;
    esac
}

# fresh <codegen-body> : a corpus whose codegen group holds the given text
# (after a case that binds ephemerally, which the gate's sanity check needs).
fresh() {
    rm -rf "$tmp/root"
    mkdir -p "$tmp/root/tests/lang_cases/codegen" "$tmp/root/examples" \
        "$tmp/root/bench/programs"
    {
        printf '# @case ephemeral_ok\ns = listen(0)\n'
        printf '%s\n' "$1"
    } >"$tmp/root/tests/lang_cases/codegen/a.velo"
}

fresh ''
run "a corpus with only an ephemeral bind passes" 0 "loopback ports checked"

fresh '# @case result_value
s = listen(0)
out = 5000
print(out)'
run "a result-valued literal in a listening case is no port" 0 "loopback ports checked"

fresh '# @case result_value_typed
s = listen(0)
mut out: int = 5000
out += 1
return out'
run "a typed mut result value is no port" 0 "loopback ports checked"

fresh '# @case numeric_spawn_no_listener
n = 10000
spawn worker(n)'
run "a spawned number in a case with no listener is no port" 0 "loopback ports checked"

fresh '# @case var_to_listen
port = 19001
s = listen(port)'
run "a variable passed to listen is a fixed port" 1 "FIXED loopback port"

fresh '# @case var_to_connect
port = 19002
c = sock_connect("127.0.0.1", port)'
run "a variable passed to sock_connect is a fixed port" 1 "codegen:var_to_connect"

fresh '# @case var_to_serve_tls
port = 19008
serve_ready_tls(port, ctx, ch, h)'
run "a variable passed to serve_ready_tls is a fixed port" 1 "codegen:var_to_serve_tls"

fresh '# @case var_via_spawn
s = listen(0)
port = 19003
spawn client(port, ch)'
run "a variable spawned into a task of a listening case is a fixed port" 1 "codegen:var_via_spawn"

fresh '# @case lit_a
s = listen(19004)
# @case lit_b
s = listen(19004)'
run "one literal in two cases is a duplicate" 1 "DUPLICATE loopback port"

fresh '# @case word_boundary
rport = 19005
s = listen(prport)'
run "a name inside a longer word is not a reach" 0 "loopback ports checked"

fresh ''
printf 'out = 5000\nserve_ready(0, ch)\nprint(out)\n' >"$tmp/root/examples/e1.velo"
run "an example's result value is no port" 0 "loopback ports checked"
printf 'p = 19006\nc = connect("h", p)\n' >"$tmp/root/examples/e2.velo"
run "an example's connect variable is a fixed port" 1 "examples/e2.velo"

fresh ''
printf '    "out = 5000\\n"\n    "serve_ready(0, ch)\\n"\n' >"$tmp/root/bench/b1.c"
run "a bench C literal's result value is no port" 0 "loopback ports checked"
printf '    "port = 19007\\n"\n    "listen(port)\\n"\n' >"$tmp/root/bench/b2.c"
run "a bench C literal's listen variable is a fixed port" 1 "bench/b2.c"

if [ "$fails" -ne 0 ]; then
    echo "check_loopback_ports_selftest: $fails failed" >&2
    exit 1
fi
echo "check_loopback_ports_selftest: ok"
