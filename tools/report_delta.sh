#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# tools/report_delta.sh -- the ONE delta-column engine of the per-release
# reporters (gitea #390 pass 2). A REPORT helper, never a gate: it prints
# base -> current (percent change) and judges nothing (no "regression", no
# threshold). Exit 0 whenever it could read both inputs; 2 on usage or an
# unreadable file.
#
#   report_delta.sh tsv <baseline.tsv> <current.tsv> <keycols> <valcols>
#       Both files are tab-separated with a header row. <keycols> and
#       <valcols> are comma lists of HEADER names. Rows are joined on the
#       key columns; one table row per key, one cell per value column:
#       "12 -> 15 (+25.0%)". A key in only one file prints "new" / "gone"; a
#       non-numeric value (e.g. "-") prints as-is on both sides.
#   report_delta.sh text <baseline.txt> <current.txt>
#       For a bench binary's free-form stdout (no schema). Pairs lines by
#       position-independent identity: the nearest preceding UNINDENTED line
#       (the section title) + the line with its digits blanked + the
#       occurrence number of that pair. A line whose shape changed between the two runs simply
#       does not pair (listed under "unpaired" by count only). Deliberately
#       a heuristic. Whitespace runs are collapsed before pairing (padded
#       columns change width with the value); on a paired line the FIRST
#       number that differs is compared, an unchanged line is omitted (and
#       counted); the raw files remain the source of truth.
set -eu

mode=${1:-}
case $mode in
tsv) [ $# -eq 5 ] || mode="" ;;
text) [ $# -eq 3 ] || mode="" ;;
*) mode="" ;;
esac
if [ -z "$mode" ]; then
    echo "Usage: $0 tsv <base.tsv> <cur.tsv> <keycols> <valcols>" >&2
    echo "       $0 text <base.txt> <cur.txt>" >&2
    exit 2
fi
for f in "$2" "$3"; do
    [ -r "$f" ] && [ -s "$f" ] ||
        { echo "report_delta: cannot read (or empty) $f" >&2; exit 2; }
done

if [ "$mode" = tsv ]; then
    awk -F'\t' -v keys="$4" -v vals="$5" '
    function pct(b, c) {
        if (b + 0 == 0) return (c + 0 == 0) ? "0.0%" : "n/a"
        return sprintf("%+.1f%%", (c - b) * 100 / b)
    }
    function isnum(s) { return s ~ /^-?[0-9]+(\.[0-9]+)?$/ }
    function cell(b, c) {
        if (isnum(b) && isnum(c)) return b " -> " c " (" pct(b, c) ")"
        return b " -> " c
    }
    FNR == 1 {
        fi++
        delete col
        for (i = 1; i <= NF; i++) col[$i] = i
        nk = split(keys, kn, ","); nv = split(vals, vn, ",")
        for (i = 1; i <= nk; i++) if (!(kn[i] in col)) bad = 1
        for (i = 1; i <= nv; i++) if (!(vn[i] in col)) bad = 1
        if (bad) { print "report_delta: missing column in " FILENAME > "/dev/stderr"; failed = 1; exit 2 }
        for (i = 1; i <= nk; i++) kc[i] = col[kn[i]]
        for (i = 1; i <= nv; i++) vc[i] = col[vn[i]]
        next
    }
    {
        k = ""
        for (i = 1; i <= nk; i++) k = k (i > 1 ? " / " : "") $(kc[i])
        if (fi == 1) {
            if (!(k in bseen)) order_b[++nb] = k
            bseen[k] = 1
            for (i = 1; i <= nv; i++) base[k, i] = $(vc[i])
        } else {
            if (!(k in cseen)) order_c[++nc] = k
            cseen[k] = 1
            for (i = 1; i <= nv; i++) cur[k, i] = $(vc[i])
        }
    }
    END {
        if (failed) exit 2
        printf "| Key |"
        for (i = 1; i <= nv; i++) printf " %s |", vn[i]
        printf "\n|---|"
        for (i = 1; i <= nv; i++) printf "---|"
        printf "\n"
        for (j = 1; j <= nc; j++) {
            k = order_c[j]
            printf "| %s |", k
            for (i = 1; i <= nv; i++) {
                if (k in bseen) printf " %s |", cell(base[k, i], cur[k, i])
                else printf " new |"
            }
            printf "\n"
        }
        for (j = 1; j <= nb; j++) {
            k = order_b[j]
            if (k in cseen) continue
            printf "| %s |", k
            for (i = 1; i <= nv; i++) printf " gone |"
            printf "\n"
        }
    }' "$2" "$3"
    exit 0
fi

# text mode
awk '
    function pct(b, c) {
        if (b + 0 == 0) return (c + 0 == 0) ? "0.0%" : "n/a"
        return sprintf("%+.1f%%", (c - b) * 100 / b)
    }
    function shape_of(l,    t) {
        t = l
        gsub(/[0-9]+(\.[0-9]+)?/, "#", t)
        gsub(/[ \t]+/, " ", t)
        return t
    }
    # all numbers of a line, space-joined
    function nums_of(l,    out, m) {
        out = ""
        while (match(l, /[0-9]+(\.[0-9]+)?/)) {
            out = out (out == "" ? "" : " ") substr(l, RSTART, RLENGTH)
            l = substr(l, RSTART + RLENGTH)
        }
        return out
    }
    FNR == 1 { fi++ }
    {
        line = $0
        if (line ~ /^[^ \t]/) {
            title = line
            tshape = shape_of(line)
        }
        shape = shape_of(line)
        if (shape !~ /#/) next
        nv = nums_of(line)
        id = tshape SUBSEP shape
        if (fi == 1) {
            nb_[id]++
            bval[id, nb_[id]] = nv
        } else {
            nc_[id]++
            if ((id, nc_[id]) in bval) {
                paired++
                nb = split(bval[id, nc_[id]], bn, " ")
                nc = split(nv, cn, " ")
                for (k = 1; k <= nb && k <= nc; k++) {
                    if (bn[k] + 0 != cn[k] + 0) break
                }
                if (k > nb || k > nc) { same++; next }
                n++
                t[n] = substr(tshape, 1, 60); s[n] = shape; kk[n] = k
                b[n] = bn[k]; c[n] = cn[k]
            } else unpaired++
        }
    }
    END {
        print "| Section | Line | Number # | Baseline | Current | Change |"
        print "|---|---|---|---|---|---|"
        for (i = 1; i <= n; i++) {
            lbl = s[i]; gsub(/^[ \t]+/, "", lbl); gsub(/\|/, "\\|", lbl)
            ttl = t[i]; gsub(/\|/, "\\|", ttl)
            printf "| %s | %s | %d | %s | %s | %s |\n", ttl, lbl, kk[i], b[i], c[i], pct(b[i], c[i])
        }
        printf "\n%d line(s) paired (%d unchanged and omitted; a row shows the FIRST number that differs on its line), %d current line(s) with no baseline partner.\n", paired + 0, same + 0, unpaired + 0
    }' "$2" "$3"
