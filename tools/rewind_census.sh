#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/rewind_census.sh -- the rewind census and its ratchet (gitea #1158).
#
#   rewind_census.sh [--table <out.md>] [--rows <out.tsv>] [--write-baseline]
#                    <velo-binary> <repo-root>
#
# WHAT. Runs `velo --why-not-rewind` over every velo source file the tree
# carries (src/velo/lang/stdlib, src/velo/lang/passes, modules, apps-velo,
# examples, bench, tools) and reads one verdict per loop / generator scope:
# `eligible`, or the FIRST escape rule that refuses it. A scope's identity is
# `<file> <decl> <kind>#<n>` (the n-th loop of that kind in that declaration),
# so an edit that only moves a loop to another line changes nothing.
#
# THE GATE. tools/rewind_baseline.txt holds a `refused <n>` row (the loops
# that refuse), one `rule <id> <count>` row per refusing rule (the FIRST
# escape reason), one `eligible <file> <decl> <kind>#<n>` row per eligible
# loop (one that rewinds, or one that mints nothing: no scope to rewind) and
# one `unchecked <file>` row per file that does not check alone.
# The census FAILS (exit 1) when
#   - a baseline `eligible` loop is no longer eligible (it now refuses, or its
#     file no longer checks, or it is gone),
#   - more loops refuse in all than the `refused` row says, or
#   - a file that checked no longer does.
# Per-rule counts are NOT gated: widening a rule moves a loop to the next
# rule it hits (the first reason is what is counted), so one rule can grow
# while the whole improves. A rule that grows, a rule that shrinks and a new
# eligible loop only print a hint to regenerate the baseline
# (`--write-baseline`): lower it in the commit that widens a rule. Raising
# `refused` needs a reason: a new example whose loop is refused fails the
# nightly until the count is raised on purpose.
#
# --table writes the ranked table (refusing rules by loops blocked, with the
# MATTERS / DATA / MINOR / SYNTH split read off each loop's header, the per-corpus
# split and the files carrying the most). --rows writes the raw
# per-scope rows.
#
# HARNESS RULES. Every run goes through tools/memcap.sh (cgroup MemoryMax,
# default 2 GiB, clock outside; the clock is load-aware, tools/load_scale.sh).
# A killed run is a runaway, never a verdict: exit 1 naming the file. A file
# that does not check (rc 1: a fixture that is not a program on its own, an
# imported fragment, a library whose generic is never instantiated there)
# contributes no scopes and is a baseline `unchecked <file>` row: a file that
# newly stops checking fails. Any other nonzero exit (a crash) fails, and so
# does a file whose classifier fails or yields fewer rows than its `scope:`
# lines (a lost refused row would read as an improvement). Parallelism is 4.
#
# Blind spot: a generic task's loops are traced only where it is instantiated
# (the importer's trace skips imported modules), so a library module whose
# generics are never called at a concrete type shows none of them.
#
# Knobs: VELO_REWIND_MEM_KB (2097152), VELO_REWIND_FILE_S (60),
# VELO_REWIND_BASELINE (tools/rewind_baseline.txt), VELO_REWIND_J (4, max 4).
# Exit: 0 holds; 1 ratchet failed or a runaway; 2 usage/environment.
set -u

here=$(cd "$(dirname "$0")" && pwd)

# ---- worker: one file -> rows ------------------------------------------
if [ "${1:-}" = --one ]; then
    velo=$2
    root=$3
    tmp=$4
    f=$5
    . "$here/memcap.sh"
    velo_memcap_guard_binary "$velo"
    rel=${f#"$root"/}
    tag=$(printf '%s' "$rel" | cksum | tr ' ' '_')
    cd "$tmp" || exit 2
    # A standard module is loaded by name (`stdlib:<module>.velo`), the one
    # copy the loader holds, not by its file.
    entry=$f
    case $rel in
    src/velo/lang/stdlib/*)
        m=${rel#src/velo/lang/stdlib/}
        entry="stdlib:$(printf '%s' "${m%.velo}" | tr / .).velo" ;;
    esac
    rc=0
    velo_memcap_run_capped "$tmp/rc.$tag" "$VELO_REWIND_MEM_KB" \
        "$VELO_REWIND_FILE_S" \
        "exec '$velo' --quiet --why-not-rewind '$entry' </dev/null >'$tmp/raw.$tag' 2>/dev/null" \
        >/dev/null 2>&1 || rc=$?
    if [ "$rc" -eq 124 ] || [ "$rc" -eq 137 ]; then
        echo "rewind_census: RUNAWAY on $rel (exit $rc):" \
            "$(velo_memcap_cause "$rc" "$VELO_REWIND_FILE_S" \
                "$VELO_REWIND_MEM_KB"). Never a verdict." >&2
        exit 1
    fi
    if [ "$rc" -ne 0 ] && [ "$rc" -ne 1 ]; then
        echo "rewind_census: $rel: velo exited $rc (a crash or a harness" \
            "refusal, not a check failure)" >&2
        exit 1
    fi
    if [ "$rc" -eq 1 ]; then
        printf '%s\t-\t-\tUNCHECKED\t-\t-\n' "$rel" >"$tmp/rows.$tag"
        exit 0
    fi
    # scope: <decl>@<line> <kind> <iteration|instance>: eligible
    # scope: <decl>@<line> <kind> <...>: escape: <rule> at <decl>@<line>: <text>
    awk -v rel="$rel" -v src="$f" '
        # MATTERS, DATA, MINOR or SYNTH, from the loop header alone: a loop
        # bounded by a small literal (range, a `<` bound, a literal list) is
        # MINOR, a `for` over a named collection or `range(len(...))` is DATA
        # (it runs as long as its data), any other loop (`while True`, a
        # stream or a call, a computed bound) MATTERS; a scope whose line is
        # no loop header (a synthesized or macro-made loop) is SYNTH. A loop
        # header inside a loop header of the same declaration that rewinds is
        # MINOR (its garbage dies with the enclosing pass), unless it is
        # `while True:`; read off indentation, conservatively (a line at a
        # lower indent between the two, a continuation included, ends it).
        function cls(line,   h, m, n, a) {
            if (!(line in hdr)) return "SYNTH"
            h = hdr[line]; sub(/^[ \t]+/, "", h)
            sub(/^[A-Za-z_][A-Za-z_0-9]*(: *[^=]+)? *= */, "", h)
            if (h !~ /^(coop |parallel )?(for|while) /) return "SYNTH"
            if (match(h, /in range\([0-9_]+(, *[0-9_]+)?(, *[0-9_]+)?\)/)) {
                m = substr(h, RSTART + 9, RLENGTH - 10); gsub(/[_ ]/, "", m)
                n = split(m, a, ",")
                return a[n == 1 ? 1 : 2] + 0 < 10000 ? "MINOR" : "MATTERS"
            }
            if (h ~ /in range\(len\([A-Za-z_][A-Za-z_0-9.]*\)\)/) return "DATA"
            if (h ~ /^(coop |parallel )?for .* in [[(]/) return "MINOR"
            if (h ~ /^(coop |parallel )?for .* in [A-Za-z_][A-Za-z_0-9.]*( as [A-Za-z_][A-Za-z_0-9]*)?:/)
                return "DATA"
            if (match(h, /^while [A-Za-z_][A-Za-z_0-9.]* *<=? *[0-9_]+ *:/)) {
                m = h; sub(/^while [A-Za-z_][A-Za-z_0-9.]* *<=? */, "", m)
                gsub(/_/, "", m)
                return m + 0 < 10000 ? "MINOR" : "MATTERS"
            }
            return "MATTERS"
        }
        function ind(line) { match(hdr[line], /^[ \t]*/); return RLENGTH }
        # Is the loop at line b in the block of the loop header at line a?
        function encloses(a, b,   k, ia) {
            if (!(a in hdr) || !(b in hdr) || a >= b) return 0
            ia = ind(a)
            if (ind(b) <= ia) return 0
            for (k = a + 1; k < b; k++)
                if (hdr[k] !~ /^[ \t]*(#.*)?$/ && ind(k) <= ia) return 0
            return 1
        }
        function forever(line,   h) {
            h = hdr[line]; sub(/^[ \t]+/, "", h)
            sub(/^[A-Za-z_][A-Za-z_0-9]*(: *[^=]+)? *= */, "", h)
            return h ~ /^(coop |parallel )?while \(?True\)? *:/
        }
        BEGIN { while ((getline l < src) > 0) hdr[++ln] = l; close(src) }
        $1 == "scope:" {
            d = $2; sub(/@.*/, "", d); kind = $3
            at = $2; sub(/.*@/, "", at)
            n[d SUBSEP kind]++
            if ($0 ~ /: eligible( \(mints nothing: no scope\))?$/) { v = "eligible"; text = "-" }
            else {
                v = $0; sub(/.*: escape: /, "", v)
                text = v; sub(/^[^ ]+ at [^ ]+: /, "", text)
                sub(/ .*/, "", v)
            }
            nr++
            row[nr] = sprintf("%s\t%s\t%s#%d\t%s\t%s", rel, d, kind, n[d SUBSEP kind], v, text)
            dd[nr] = d; ll[nr] = at + 0; vv[nr] = v
            it[nr] = $4 ~ /^iteration/
        }
        END {
            for (i = 1; i <= nr; i++) {
                c = cls(ll[i])
                for (j = 1; c != "SYNTH" && c != "MINOR" && !forever(ll[i]) && j <= nr; j++)
                    if (j != i && dd[j] == dd[i] && it[j] && vv[j] == "eligible" && cls(ll[j]) != "SYNTH" && encloses(ll[j], ll[i]))
                        c = "MINOR"
                print row[i] "\t" c
            }
        }' "$tmp/raw.$tag" >"$tmp/awk.$tag" || {
        echo "rewind_census: $rel: the row classifier failed (awk exit" \
            "$?); its refused rows would be lost" >&2
        exit 1
    }
    want=$(grep -c '^scope:' "$tmp/raw.$tag")
    got=$(wc -l <"$tmp/awk.$tag" | tr -d ' ')
    if [ "$want" -ne "$got" ]; then
        echo "rewind_census: $rel: $want scope lines but $got rows" \
            "(a malformed scope line?)" >&2
        exit 1
    fi
    LC_ALL=C sort "$tmp/awk.$tag" >"$tmp/rows.$tag" || {
        echo "rewind_census: $rel: sorting its rows failed" >&2
        exit 1
    }
    exit 0
fi

usage() {
    echo "usage: $0 [--table out.md] [--rows out.tsv] [--write-baseline]" \
        "<velo-binary> <repo-root>" >&2
    exit 2
}

table=
rows_out=
write_base=0
while [ $# -gt 0 ]; do
    case $1 in
    --table) [ $# -ge 2 ] || usage; table=$2; shift 2 ;;
    --rows) [ $# -ge 2 ] || usage; rows_out=$2; shift 2 ;;
    --write-baseline) write_base=1; shift ;;
    -*) usage ;;
    *) break ;;
    esac
done
[ $# -eq 2 ] || usage
velo=$1
root=$2
[ -x "$velo" ] || { echo "rewind_census: '$velo' is not executable" >&2; exit 2; }
[ -d "$root/src/velo/lang/stdlib" ] || {
    echo "rewind_census: '$root' is not the repo root" >&2
    exit 2
}
case $velo$root in
*\'* | *\\*) echo "rewind_census: quote or backslash in a path" >&2; exit 2 ;;
esac
case $velo in /*) ;; *) velo=$(cd "$(dirname "$velo")" && pwd)/$(basename "$velo") ;; esac
root=$(cd "$root" && pwd)
baseline=${VELO_REWIND_BASELINE:-$root/tools/rewind_baseline.txt}

. "$here/memcap.sh"
. "$here/load_scale.sh"
VELO_REWIND_MEM_KB=${VELO_REWIND_MEM_KB:-2097152}
velo_memcap_require_kb "$VELO_REWIND_MEM_KB" VELO_REWIND_MEM_KB
velo_memcap_guard_binary "$velo"
VELO_REWIND_FILE_S=$(velo_load_scale "${VELO_REWIND_FILE_S:-60}")
export VELO_REWIND_MEM_KB VELO_REWIND_FILE_S
jobs=${VELO_REWIND_J:-4}
case $jobs in 1 | 2 | 3 | 4) ;; *) jobs=4 ;; esac

. "$here/scratch_root.sh"
tmp=$(mktemp -d "$VELO_SCRATCH/rewind_census_XXXXXX") || exit 2
trap 'rm -rf "$tmp"' EXIT
trap 'rm -rf "$tmp"; exit 130' INT
trap 'rm -rf "$tmp"; exit 143' TERM

( cd "$root" && {
    sh "$here/stdlib_files.sh" "$root" 2>/dev/null | cut -f1
    ls src/velo/lang/passes/*.velo \
        modules/*/*.velo apps-velo/*.velo tools/*.velo 2>/dev/null
    find examples bench tools -name '*.velo' 2>/dev/null
} | LC_ALL=C sort -u ) >"$tmp/files"
[ -s "$tmp/files" ] || { echo "rewind_census: no corpus found" >&2; exit 2; }
sed "s|^|$root/|" "$tmp/files" >"$tmp/paths"

rc=0
tr '\n' '\0' <"$tmp/paths" |
    xargs -0 -n1 -P "$jobs" sh "$here/rewind_census.sh" --one "$velo" "$root" "$tmp" ||
    rc=$?
if [ "$rc" -ne 0 ]; then
    echo "rewind_census: a run failed (see above)" >&2
    exit 1
fi

cat "$tmp"/rows.* | LC_ALL=C sort >"$tmp/rows.all"
[ -n "$rows_out" ] && cp "$tmp/rows.all" "$rows_out"
unchecked=$(awk -F'\t' '$4 == "UNCHECKED"' "$tmp/rows.all" | wc -l | tr -d ' ')
awk -F'\t' '$4 != "UNCHECKED"' "$tmp/rows.all" >"$tmp/scopes"

total=$(wc -l <"$tmp/scopes" | tr -d ' ')
elig=$(awk -F'\t' '$4 == "eligible"' "$tmp/scopes" | wc -l | tr -d ' ')

# Current state in baseline format.
{
    echo "refused $((total - elig))"
    awk -F'\t' '$4 != "eligible" { n[$4]++ }
        END { for (r in n) printf "rule %s %d\n", r, n[r] }' "$tmp/scopes" |
        LC_ALL=C sort
    awk -F'\t' '$4 == "eligible" { printf "eligible %s %s %s\n", $1, $2, $3 }' \
        "$tmp/scopes" | LC_ALL=C sort
    awk -F'\t' '$4 == "UNCHECKED" { printf "unchecked %s\n", $1 }' \
        "$tmp/rows.all" | LC_ALL=C sort
} >"$tmp/current"

echo "rewind_census: $total scopes in $(wc -l <"$tmp/files" | tr -d ' ') files" \
    "($unchecked do not check alone): $elig eligible, $((total - elig)) refused"

if [ -n "$table" ]; then
    awk -F'\t' -v total="$total" -v elig="$elig" '
        function grp(f) {
            if (f ~ /^src\/velo\/lang\/stdlib\//) return "stdlib"
            if (f ~ /^src\/velo\/lang\/passes\//) return "passes"
            if (f ~ /^modules\//) return "modules"
            if (f ~ /^apps-velo\//) return "apps"
            if (f ~ /^examples\//) return "examples"
            return "other"
        }
        $4 != "eligible" {
            n[$4]++; g[$4 SUBSEP grp($1)]++; fc[$4 SUBSEP $1]++
            if ($6 == "MINOR") mi[$4]++; else if ($6 == "DATA") da[$4]++
            else if ($6 == "SYNTH") sy[$4]++; else ma[$4]++
            if (!($4 in txt)) txt[$4] = $5
        }
        $4 == "eligible" { e[grp($1)]++ }
        END {
            print "# Rewind census"
            print ""
            printf "%d loop/generator scopes: %d rewind (eligible), %d refuse. ", total, elig, total - elig
            print "Generated by `tools/rewind_census.sh --table`; the baseline is `tools/rewind_baseline.txt`."
            print "Rules rank by loops blocked (first escape reason per scope)."
            print ""
            print "MATTERS / DATA / MINOR, from the loop header (a report, not a gate): a loop bounded by a small literal (`range(N)`, `while i < N`, a literal list; N < 10000) is MINOR, a `for` over a named collection or `range(len(...))` is DATA (it runs as long as its data), any other (`while True`, a stream or a call, a computed bound) MATTERS, and a scope whose line is no loop header (a synthesized or macro-made loop) is SYNTH. A loop header inside a rewinding loop header of the same declaration is MINOR (its garbage dies with the enclosing pass), unless it is `while True:`."
            print ""
            print "| # | Rule | Loops | MATTERS | DATA | MINOR | SYNTH | stdlib | passes | modules | apps | examples | other | Most in | Meaning (first instance) |"
            print "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|"
            k = 0
            for (r in n) order[++k] = r
            for (i = 1; i <= k; i++)
                for (j = i + 1; j <= k; j++)
                    if (n[order[j]] > n[order[i]] ||
                        (n[order[j]] == n[order[i]] && order[j] < order[i])) {
                        t = order[i]; order[i] = order[j]; order[j] = t
                    }
            for (i = 1; i <= k; i++) {
                r = order[i]
                best = ""; bn = 0; second = ""; sn = 0
                for (key in fc) {
                    split(key, p, SUBSEP)
                    if (p[1] != r) continue
                    if (fc[key] > bn || (fc[key] == bn && p[2] < best)) {
                        second = best; sn = bn; best = p[2]; bn = fc[key]
                    } else if (fc[key] > sn || (fc[key] == sn && p[2] < second)) {
                        second = p[2]; sn = fc[key]
                    }
                }
                where = best " (" bn ")"
                if (second != "") where = where ", " second " (" sn ")"
                printf "| %d | `%s` | %d | %d | %d | %d | %d | %d | %d | %d | %d | %d | %d | %s | %s |\n", i, r, n[r], ma[r], da[r], mi[r], sy[r],
                    g[r SUBSEP "stdlib"], g[r SUBSEP "passes"], g[r SUBSEP "modules"],
                    g[r SUBSEP "apps"], g[r SUBSEP "examples"], g[r SUBSEP "other"], where, txt[r]
            }
            printf "| | eligible | %d | | | | | %d | %d | %d | %d | %d | %d | | |\n", elig, e["stdlib"], e["passes"],
                e["modules"], e["apps"], e["examples"], e["other"]
        }' "$tmp/scopes" >"$table"
fi

if [ "$write_base" -eq 1 ]; then
    {
        echo "# REWIND CENSUS BASELINE (tools/rewind_census.sh, gitea #1158)."
        echo "# refused <n>: a CEILING on all refused loops (the gate)."
        echo "# rule <id> <count>: the loops a rule refuses by first escape reason (hints only)."
        echo "# eligible <file> <decl> <kind>#<n>: a loop that must stay eligible: one that"
        echo "#   rewinds, or one that mints nothing and so has no scope to rewind"
        echo "#   (\`--why-not-rewind\` prints \`eligible (mints nothing: no scope)\` for it)."
        echo "# Regenerate: tools/rewind_census.sh --write-baseline <velo> <root>. Lower it in the"
        echo "# commit that widens a rule; raise a rule's ceiling only with a reason."
        cat "$tmp/current"
    } >"$baseline"
    echo "rewind_census: wrote $baseline"
    exit 0
fi

[ -f "$baseline" ] || {
    echo "rewind_census: no baseline $baseline (run with --write-baseline)" >&2
    exit 2
}
# A baseline row about a file this tree does not hold (the public export
# leaves some apps out) is not a loss.
grep -vE '^[[:space:]]*(#|$)' "$baseline" |
    awk -v root="$root" '
        ($1 == "eligible" || $1 == "unchecked") &&
            system("test -f \"" root "/" $2 "\"") != 0 { next }
        { print }' >"$tmp/base"

awk '
    FILENAME == ARGV[1] {
        if ($1 == "refused") bt = $2
        else if ($1 == "rule") bc[$2] = $3
        else if ($1 == "eligible") be[$2 " " $3 " " $4] = 1
        else if ($1 == "unchecked") bu[$2] = 1
        next
    }
    {
        if ($1 == "refused") ct = $2
        else if ($1 == "rule") cc[$2] = $3
        else if ($1 == "eligible") ce[$2 " " $3 " " $4] = 1
        else if ($1 == "unchecked") cu[$2] = 1
    }
    END {
        bad = 0
        for (k in be)
            if (!(k in ce)) {
                printf "rewind_census: LOST a loop that rewound before: %s\n", k
                bad++
            }
        for (f in cu)
            if (!(f in bu)) {
                printf "rewind_census: %s no longer checks alone\n", f
                bad++
            }
        for (f in bu)
            if (!(f in cu)) printf "rewind_census: hint: %s checks now\n", f > "/dev/stderr"
        if (ct > bt) {
            printf "rewind_census: %d loops refuse, baseline %d\n", ct, bt
            bad++
        }
        for (r in cc)
            if (cc[r] > (r in bc ? bc[r] : 0))
                printf "rewind_census: hint: rule %s refuses %d (baseline %d)\n", r, cc[r], (r in bc ? bc[r] : 0) > "/dev/stderr"
        for (r in bc)
            if ((r in cc ? cc[r] : 0) < bc[r])
                printf "rewind_census: hint: rule %s now refuses %d (baseline %d): lower it\n", r, (r in cc ? cc[r] : 0), bc[r] > "/dev/stderr"
        for (k in ce)
            if (!(k in be)) { printf "rewind_census: hint: new eligible loop %s\n", k > "/dev/stderr"; hint = 1 }
        if (bad) exit 1
    }' "$tmp/base" "$tmp/current" >&2
st=$?
if [ "$st" -ne 0 ]; then
    echo "rewind_census: FAILED: a loop stopped rewinding or more loops refuse." \
        "Fix the regression, or (a deliberate change) regenerate with" \
        "--write-baseline and say why in the commit. A loop inserted before" \
        "another of its kind in one declaration renumbers the later ones:" \
        "regenerate then." >&2
    exit 1
fi
echo "rewind_census: holds against $(basename "$baseline")"
exit 0
