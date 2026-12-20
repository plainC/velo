#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/checker_verdict_census_selftest.sh <velo-binary> -- the verdict
# census's own teeth (gitea #743 S0): a tool is a claim until its bug is
# replanted. On a tiny fixture tree (never the real corpus) it checks
#   1. the census writes the expected sorted rows: an accepted program (rc 0),
#      a rejected one (rc 1 + its first error), a split `# @case` pair;
#   2. a program that outlives the clock, one that outgrows the memory cage and
#      one that floods its output are each a NAMED row (RUNAWAY(time) /
#      RUNAWAY(memory) / RUNAWAY(output)) with exit 3, the fixture's other
#      rows still written -- the cage kills the stub, not the machine;
#   3. two runs give byte-identical output;
#      (a self-SIGKILL the cgroup did not cause is CRASH(signal 9), not
#      RUNAWAY(memory)); a split case that imports is marked `@loader`;
#   3b. no cgroup scope -> the census REFUSES (exit 4); a quote or backslash
#      in the binary path or VELO_SCRATCH -> exit 2;
#   4. --diff exits 0 on equal files and 1 on a changed verdict, naming it.
# The runaways are a STUB binary that execs the real velo except for files
# named runaway_*, so the cage is proven without a broken checker. Caps are
# tiny (VELO_CENSUS_*) so the whole test is seconds.
# Exit: 0 held, 1 a check failed, 2 usage, 77 no systemd user scope.
set -u
here=$(cd "$(dirname "$0")" && pwd)
[ $# -eq 1 ] && [ -x "$1" ] || {
    echo "usage: $0 <velo-binary>" >&2
    exit 2
}
real=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
. "$here/memcap.sh"
velo_memcap_have_scope || exit 77 # the memory/clock rows need the cgroup cage
. "$here/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/census_selftest_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT INT TERM
census="$here/checker_verdict_census.sh"
fail=0
bad() {
    echo "selftest: $*" >&2
    fail=1
}

r="$tmp/root"
mkdir -p "$r/examples" "$r/tests/lang_cases"
cat >"$r/examples/ok.velo" <<'V'
"""m"""
task main() -> int:
    """d"""
    return 0
V
cat >"$r/examples/bad.velo" <<'V'
"""m"""
task main() -> int:
    """d"""
    return "x"
V
cat >"$r/tests/lang_cases/pair.velo" <<'V'
# @case good
"""m"""
task main() -> int:
    """d"""
    return 1

# @case broken
"""m"""
task main() -> int:
    """d"""
    return "y"
V
printf '"""m"""\n' >"$r/examples/runaway_time.velo"
printf '"""m"""\n' >"$r/examples/runaway_memory.velo"
printf '"""m"""\n' >"$r/examples/runaway_output.velo"
printf '"""m"""\n' >"$r/examples/longdiag.velo"
printf '"""m"""\n' >"$r/examples/selfkill.velo"
printf '"""m"""\n' >"$r/examples/exit124.velo"
# A split case that imports a module: its verdict is the LOADER's (the
# sibling is not split out), so the row is marked @loader.
cat >>"$r/tests/lang_cases/pair.velo" <<'V'

# @case imports_sibling
"""m"""
import nosuchmod_b5
task main() -> int:
    """d"""
    return 0
V

# An import line INSIDE a triple-quoted string is text, not an import: this
# case is NOT marked @loader (the case above, a real import, is).
cat >>"$r/tests/lang_cases/pair.velo" <<'V'

# @case import_in_string
"""m"""
task main() -> int:
    """d
import nosuchmod_b9
    """
    return 0
V

cat >"$tmp/stub" <<EOF2
#!/bin/sh
# argv: --why-pinned <file>
case \$2 in
*runaway_time*) exec sleep 600 ;;
*runaway_memory*) exec awk 'BEGIN { s = "x"; while (1) s = s s }' ;;
*runaway_output*) exec yes ;;
*selfkill*) kill -9 \$\$ ;;
*exit124*) exit 124 ;;
*longdiag*)
    awk 'BEGIN { printf "velo: x.velo:1:1: error: "; for (i = 0; i < 40000; i++) printf "0123456789"; print "" }'
    exit 1
    ;;
esac
exec '$real' "\$@"
EOF2
chmod +x "$tmp/stub"

run() { # run <out> [extra env] -> census exit status
    VELO_CENSUS_MEM_KB=262144 VELO_CENSUS_SECS=5 VELO_CENSUS_OUT_KB=512 \
        sh "$census" -j 2 -r "$r" -o "$1" "$tmp/stub" 2>"$tmp/err"
}
run "$tmp/a.tsv"
rc=$?
[ "$rc" -eq 3 ] || bad "runaways did not exit 3 (got $rc); stderr:" "$(cat "$tmp/err")"
want_paths="examples/bad.velo
examples/exit124.velo
examples/longdiag.velo
examples/ok.velo
examples/runaway_memory.velo
examples/runaway_output.velo
examples/runaway_time.velo
examples/selfkill.velo
tests/lang_cases/pair.velo#broken
tests/lang_cases/pair.velo#good
tests/lang_cases/pair.velo#import_in_string
tests/lang_cases/pair.velo#imports_sibling@loader"
[ "$(cut -f1 "$tmp/a.tsv")" = "$want_paths" ] ||
    bad "wrong or unsorted paths:" "$(cut -f1 "$tmp/a.tsv")"
row() { grep "^$1	" "$tmp/a.tsv"; }
case $(row examples/ok.velo) in *"	0	") ;; *) bad "ok.velo not rc 0: $(row examples/ok.velo)" ;; esac
case $(row examples/bad.velo) in *"	1	"*"error:"*) ;; *) bad "bad.velo not rejected: $(row examples/bad.velo)" ;; esac
case $(row 'tests/lang_cases/pair.velo#good') in *"	0	") ;; *) bad "case good not rc 0" ;; esac
case $(row 'tests/lang_cases/pair.velo#broken') in *"	1	"*"error:"*) ;; *) bad "case broken not rejected" ;; esac
case $(row examples/runaway_time.velo) in *"	124	RUNAWAY(time)") ;; *) bad "time runaway not named: $(row examples/runaway_time.velo)" ;; esac
case $(row examples/runaway_memory.velo) in *"	137	RUNAWAY(memory)") ;; *) bad "memory runaway not named: $(row examples/runaway_memory.velo)" ;; esac
case $(row examples/runaway_output.velo) in *"	153	RUNAWAY(output)") ;; *) bad "output runaway not named: $(row examples/runaway_output.velo)" ;; esac
# A 137 the cgroup did not cause is a CRASH, never RUNAWAY(memory).
case $(row examples/selfkill.velo) in *"	137	CRASH(signal 9)") ;; *) bad "self-SIGKILL not a CRASH: $(row examples/selfkill.velo)" ;; esac
# A 124 the clock did not cause is tagged, not left bare.
case $(row examples/exit124.velo) in *"	124	OTHER(rc 124, not the clock)") ;; *) bad "non-clock 124 not tagged: $(row examples/exit124.velo)" ;; esac
# An import inside a triple-quoted string does not mark the row @loader.
case $(row 'tests/lang_cases/pair.velo#import_in_string') in *"	0	") ;; *) bad "import-in-string row wrong: $(row 'tests/lang_cases/pair.velo#import_in_string')" ;; esac
# A split case that imports is a LOADER row (a rejection, but not checker coverage).
case $(row 'tests/lang_cases/pair.velo#imports_sibling@loader') in *"	1	"*) ;; *) bad "loader row missing or accepted: $(row 'tests/lang_cases/pair.velo#imports_sibling@loader')" ;; esac
# The first-error read is BOUNDED: a 400 KB line comes back as <= 300 bytes.
len=$(row examples/longdiag.velo | cut -f3 | wc -c)
[ "$len" -le 302 ] && [ "$len" -gt 20 ] || bad "longdiag field is $len bytes"
# No scratch path may leak into a row.
if grep -q "$VELO_SCRATCH" "$tmp/a.tsv"; then bad "a scratch path leaked into a row"; fi

run "$tmp/b.tsv"
cmp -s "$tmp/a.tsv" "$tmp/b.tsv" || bad "two runs differ (not deterministic)"

sh "$census" --diff "$tmp/a.tsv" "$tmp/b.tsv" >"$tmp/d.out" 2>&1 ||
    bad "--diff of equal files did not exit 0"
sed 's#^\(examples/ok.velo\)	0	#\1	1	planted: error: x#' "$tmp/a.tsv" >"$tmp/c.tsv"
if sh "$census" --diff "$tmp/a.tsv" "$tmp/c.tsv" >"$tmp/d.out" 2>&1; then
    bad "--diff of a changed verdict exited 0"
fi
grep -q 'changed	examples/ok.velo' "$tmp/d.out" ||
    bad "--diff did not name the changed row: $(cat "$tmp/d.out")"
grep -v '^examples/bad.velo' "$tmp/a.tsv" >"$tmp/e.tsv"
sh "$census" --diff "$tmp/e.tsv" "$tmp/a.tsv" 2>&1 | grep -q '^added	examples/bad.velo' ||
    bad "--diff did not report an added row"
if sh "$census" --diff "$tmp/a.tsv" "$tmp/e.tsv" >"$tmp/d.out" 2>&1; then
    bad "--diff of a removed row exited 0"
fi

# No cgroup scope: the census REFUSES (exit 4, loud), never the ulimit fallback.
VELO_MEMCAP_NO_SCOPE=1 sh "$census" -j 1 -r "$r" "$tmp/stub" >"$tmp/ns.out" 2>&1
[ $? -eq 4 ] || bad "no-scope run did not exit 4"
grep -q 'REFUSING TO RUN' "$tmp/ns.out" || bad "no-scope refusal not loud: $(cat "$tmp/ns.out")"
# A quote or backslash in the binary path is rejected (exit 2), not spliced
# into the worker's sh -c string.
mkdir -p "$tmp/q'dir" "$tmp/b\\dir"
cp "$tmp/stub" "$tmp/q'dir/stub"
cp "$tmp/stub" "$tmp/b\\dir/stub"
sh "$census" -j 1 -r "$r" "$tmp/q'dir/stub" >"$tmp/q.out" 2>&1
[ $? -eq 2 ] && grep -q 'quote or backslash' "$tmp/q.out" || bad "quote path not rejected: $(cat "$tmp/q.out")"
sh "$census" -j 1 -r "$r" "$tmp/b\\dir/stub" >"$tmp/q.out" 2>&1
[ $? -eq 2 ] && grep -q 'quote or backslash' "$tmp/q.out" || bad "backslash path not rejected: $(cat "$tmp/q.out")"
# ... and in VELO_SCRATCH.
mkdir -p "$tmp/s'cratch"
VELO_SCRATCH="$tmp/s'cratch" sh "$census" -j 1 -r "$r" "$tmp/stub" >"$tmp/q.out" 2>&1
[ $? -eq 2 ] && grep -q 'quote or backslash' "$tmp/q.out" || bad "quote VELO_SCRATCH not rejected: $(cat "$tmp/q.out")"
# ... and a backslash in VELO_SCRATCH.
mkdir -p "$tmp/s\\cratch"
VELO_SCRATCH="$tmp/s\\cratch" sh "$census" -j 1 -r "$r" "$tmp/stub" >"$tmp/q.out" 2>&1
[ $? -eq 2 ] && grep -q 'quote or backslash' "$tmp/q.out" || bad "backslash VELO_SCRATCH not rejected: $(cat "$tmp/q.out")"

[ "$fail" -eq 0 ] && echo "checker_verdict_census_selftest: all checks held"
exit "$fail"
