#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# A loopback test case must not bind a FIXED TCP port (gitea #456), and any
# fixed port literal that remains must be UNIQUE tree-wide (gitea #137).
#
# #456: two CLONES running the same suite at once bind the same fixed ports
# (7 parallel lanes failed 5 socket/TLS cases that pass alone), which
# uniqueness WITHIN a tree cannot prevent. The cure is `listen(0)` +
# `sock_port(s)` (or `serve_ready(0, ...)`) with the port sent over the
# case's Chan[int] ready signal; this gate now FAILS on any fixed port
# literal outside the ALLOWED list below. Adding a name to ALLOWED is a
# decision that needs a reason written next to it.
#
# A `.velo` case that spawns a server and a client, each opening
# `listen(port)`/`connect(host, port)` against a compile-time PORT LITERAL,
# collides with any OTHER case that happens to bind the same port when the
# two run at the same time — two ctest workers under `-j16`, two codegen
# suites racing in two clones, or a client racing a stray listener left by a
# just-finished case. #137's census found this LIVE, not hypothetical: two
# pairs of cases in tests/lang_cases/codegen.velo shared a literal port
# (18787, 18791) before this gate existed, and the strongest sighting in the
# issue (two loopback servers binding at once, from two concurrent clones)
# is exactly this class.
#
# WHAT THIS DOES NOT CATCH, FIVE BLIND SPOTS:
#   - an EPHEMERAL port (`listen(0)` + `sock_port`, gitea #240): the shape
#     the corpus is converted to, which binds no literal and so collides
#     with nothing (docs/loopback-tests.md's ephemeral-ports section);
#   - a port literal passed INLINE as a call argument (`spawn
#     echo_once("a", 18783, ...)`): the VAR/CALL extraction sees an
#     `listen(<literal>)` or a variable that reaches a port position, not an
#     arbitrary call's argument, so such a case passes this gate and must be
#     eyeballed;
#   - a port variable that reaches a port position only through something
#     the reach rule does not read: a plain task call (`r = client(port)`),
#     an alias (`p = port`, then `listen(p)`), a call wrapped over two lines
#     (`listen(` with `port)` on the next line), or a method-style spawn
#     (`n.spawn(server, port)`). Keeping the motivating false positive
#     (`print(out)`) out is why "reach" is not widened to every call;
#   - a COMPUTED port expression (`listen(port + 1)`): this gate extracts
#     LITERAL integers only, so a port computed from another literal is
#     invisible to it and must be eyeballed;
#   - an AF_UNIX path collision (a different class — a stale socket FILE,
#     not a port). Every examples/*.velo AF_UNIX case runs isolated by
#     `run_tests.py`'s `temp_cwd=True`, a fresh directory per process; a
#     tests/lang_cases/*.velo AF_UNIX case has NO such isolation and relies
#     purely on not sharing a literal filename with another case today —
#     two different mechanisms, both outside this gate's scope, neither
#     checked here.
# This gate is about the one thing a literal INTEGER can collide on: the
# port number itself.
#
# SCOPE: tests/lang_cases/codegen/ (a group split by concern into a directory)
# and tests/lang_cases/vm.velo (the two
# EXECUTED language-case corpora — the typecheck group's `listen(9)`-style calls
# never run a program, only the checker, so they never bind a real port),
# every examples/*.velo (each one a whole program, unlike a lang_cases
# `@case` block), every bench/programs/*.velo (bench_lang_eval runs them
# INSIDE ctest, concurrently with every case above, via the
# `bench_lang_eval_runs` case, so their ports are exactly as collision-prone
# as an examples/*.velo file's), and every bench/*.c (a `.velo` program a
# harness may still embed as C STRING LITERALS). A `listen(<port>)`
# under 1024 is a SHADOWED/decoy `listen` (a case pinning that a user task
# named `listen` shadows the builtin, e.g. codegen.velo's
# `user_task_shadows_builtin_same_arity`-style cases) rather than a real
# socket bind — every REAL port in this corpus is >= 18000 — so the floor is
# set at 1024 (the end of the well-known range) to stay well clear of any
# such decoy while still catching every real one.
#
# bench/*.c's embedded `.velo` TEXT lives one line per C string literal
# (`        "    port = 28180\n"`), so it is recovered by stripping the outer C
# quotes and the literal trailing `\n` (two source characters, not a real
# newline byte — this file is only ever read as text, never compiled here)
# before the same `scan_awk` the other loops use runs against it. A
# bench/*.c file that embeds no `.velo` (bench_ptrie.c, bench_task_park.c)
# contributes nothing and is harmless to scan.
#
# A number is a port only where it reaches a port position (`scan_awk` below
# says how); tools/check_loopback_ports_selftest.sh pins both directions.
#
# A DUPLICATE WITHIN THE SAME CASE is not flagged (uniqueness is checked
# ACROSS case identities, never within one).
#
# Usage: check_loopback_ports.sh <repo-root>
set -eu

root=$1
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

hits="$tmp/hits" # "<port>\t<case-id>"
: >"$hits"

# One awk program reads a file's text and prints "<port>\t<scope>" pairs.
# SCOPE is "<group>:<@case name>" for a group file (`-v cased=1`: a
# `# @case` line starts one), else the label alone (one whole program). Two
# shapes are extracted per scope:
#   - a direct `listen(<port>)` literal, 1024 and up;
#   - a `<name> = <port>` assignment (4-5 digits, 1024..65535) whose NAME
#     REACHES A PORT POSITION: it appears as a word on another line of the
#     same scope that calls listen / serve* / connect (sock_connect and
#     ws_connect included), or (in a scope that makes such a call) spawns a
#     task with it, which is how a port travels to a server or client task.
#     A numeric local that never reaches such a line (`out = 5000`, a result
#     value) is not a port. The shapes this misses are the fifth blind spot
#     above.
# `-v cstr=1` first recovers the `.velo` text from a bench/*.c file's C
# string literals (strip the outer quotes and the literal trailing `\n`).
scan_awk='
function is_word_char(c) { return c ~ /[A-Za-z0-9_]/ }
function has_word(line, name,    pos, rest, at, before, after) {
    pos = 1
    while ((at = index(substr(line, pos), name)) > 0) {
        at = pos + at - 1
        before = (at == 1) ? "" : substr(line, at - 1, 1)
        after = substr(line, at + length(name), 1)
        if (!is_word_char(before) && !is_word_char(after)) return 1
        pos = at + 1
    }
    return 0
}
function net_call(line) {
    return line ~ /(^|[^A-Za-z0-9_.])(listen|serve(_[a-z_]+)?|[a-z_]*connect)\(/
}
function spawn_line(line) {
    return line ~ /(^|[^A-Za-z0-9_])spawn[ \t]/
}
function flush(    i, j, n, k, parts, q, line, val, nm, reached, listener) {
    listener = 0
    for (i = 1; i <= nl; i++) if (net_call(lines[i])) listener = 1
    for (i = 1; i <= nl; i++) {
        line = lines[i]
        if (line ~ /listen\([0-9][0-9]*\)/) {
            n = split(line, parts, "listen[(]")
            for (k = 2; k <= n; k++) {
                split(parts[k], q, ")")
                if (q[1] ~ /^[0-9]+$/ && q[1] + 0 >= 1024) print q[1] "\t" scope
            }
        }
        if (line ~ /=[ \t]*[0-9][0-9][0-9][0-9]+[ \t]*$/) {
            sub(/^[ \t]*(mut[ \t]+)?/, "", line)
            if (line ~ /^[A-Za-z_][A-Za-z0-9_]*(: *int)? *= *[0-9]+ *$/) {
                val = line
                sub(/.*= */, "", val)
                gsub(/ /, "", val)
                nm = line
                sub(/(: *int)? *=.*/, "", nm)
                if (val + 0 >= 1024 && val + 0 <= 65535) {
                    reached = 0
                    for (j = 1; j <= nl && !reached; j++) {
                        if (j == i || !has_word(lines[j], nm)) continue
                        if (net_call(lines[j]) ||
                            (listener && spawn_line(lines[j]))) reached = 1
                    }
                    if (reached) print val "\t" scope
                }
            }
        }
    }
    nl = 0
}
BEGIN { scope = cased ? group ":" : group; nl = 0 }
{
    line = $0
    if (cstr) {
        if (line !~ /^[ \t]*"(.*)"[ \t]*$/) next
        sub(/^[ \t]*"/, "", line)
        sub(/"[ \t]*$/, "", line)
        sub(/\\n$/, "", line)
    }
    if (cased && line ~ /^# @case /) {
        flush()
        scope = group ":" substr(line, 9)
        next
    }
    lines[++nl] = line
}
END { flush() }
'

# Pairs from a tests/lang_cases/*.velo GROUP file.
extract_group() {
    [ -f "$2" ] || return 0
    awk -v group="$1" -v cased=1 "$scan_awk" "$2" >>"$hits"
}

# `codegen` is a DIRECTORY group (tests/lang_cases/codegen/*.velo, split by
# concern): every member file is scanned under the one group label; the
# single-file form is scanned too, should a group ever be in both shapes.
for f in "$root/tests/lang_cases/codegen.velo" \
    "$root"/tests/lang_cases/codegen/*.velo; do
    extract_group codegen "$f"
done
extract_group vm "$root/tests/lang_cases/vm.velo"

# Examples and bench_lang_eval's programs: one whole program per file, so the
# case-id is the file's path under the repo.
for ex in "$root"/examples/*.velo "$root"/bench/programs/*.velo; do
    [ -f "$ex" ] || continue
    awk -v group="${ex#"$root"/}" "$scan_awk" "$ex" >>"$hits"
done

# bench/*.c: any `.velo` program a harness embeds as C literals (see the
# SCOPE comment above); the case-id is the whole file.
for bc in "$root"/bench/*.c; do
    [ -f "$bc" ] || continue
    awk -v group="bench/$(basename "$bc")" -v cstr=1 "$scan_awk" "$bc" >>"$hits"
done

# Sanity: "has the corpus moved?" must not depend on a FIXED port existing
# (a fully converted tree has none). Count the corpus's ephemeral binds
# instead: if the scan roots hold no `listen(0)`/`serve_ready(0` at all, the
# paths are wrong and the gate would pass vacuously.
if ! grep -qsE 'listen\(0\)|serve_ready\(0' \
    "$root/tests/lang_cases/codegen.velo" \
    "$root"/tests/lang_cases/codegen/*.velo; then
    echo "no ephemeral loopback binds found in the codegen group — has the" \
        "corpus moved?" >&2
    exit 2
fi
[ -s "$hits" ] || : >"$hits"

# Unique (port, case-id) pairs first — a case that mentions its own port on
# more than one line (a `listen(port)` plus a `port = N` assignment line,
# both extracted) must not read as a self-collision.
sorted=$(LC_ALL=C sort -u "$hits")

# A DUPLICATE is a port whose set of distinct case-ids has more than one
# member.
dupes=$(printf '%s\n' "$sorted" | cut -f1 | LC_ALL=C sort | uniq -d)

# gitea #456: a fixed port is only tolerated for a case-id listed here.
#   codegen:native_local_func_value_named_listen -- `listen(5000)` is a user
#       task SHADOWING the builtin (a decoy, no socket is ever bound).
# Adding a name needs a reason written here.
allowed='codegen:native_local_func_value_named_listen'
fixed=$(printf '%s\n' "$sorted" | cut -f2 | LC_ALL=C sort -u |
    grep -vxF "$allowed" || true)
n_ports=$(printf '%s\n' "$sorted" | cut -f1 | LC_ALL=C sort -u | wc -l | tr -d ' ')
echo "loopback ports checked: $n_ports unique"

if [ -n "$dupes" ]; then
    echo "DUPLICATE loopback port literal(s) — two DIFFERENT cases bind the" \
        "same fixed port, which collides when they run concurrently" \
        "(gitea #137):" >&2
    for p in $dupes; do
        echo "  port $p:" >&2
        awk -F'\t' -v p="$p" '$1==p {print "    " $2}' "$tmp/hits" |
            LC_ALL=C sort -u >&2
    done
    exit 1
fi

if [ -n "$fixed" ]; then
    echo "FIXED loopback port in a test (gitea #456) -- two clones running" \
        "the suite at once collide on it. Use listen(0) + sock_port(s)" \
        "(or serve_ready(0, ...)) and send the port over the ready" \
        "Chan[int]; see docs/loopback-tests.md:" >&2
    for c in $fixed; do
        echo "    $c" >&2
    done
    exit 1
fi

exit 0
