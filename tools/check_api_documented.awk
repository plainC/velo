# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The stdlib docstring scan itself (gitea #54 slice a). See
# tools/check_api_documented.sh for the full "documented means" contract; see
# tools/api_doc_adjacency.awk (loaded first, via a second -f) for the shared
# `velo_doc_find_above` walk this reuses rather than re-inlining.
{
    gsub(/\r$/, "", $0) # CRLF-safe: strip a trailing CR at ingestion so every
                         # downstream test (the ":" suffix, the "#"/"@" prefix
                         # walks) sees identical text on any line-ending style
                         # -- the review reproduced a false MISS on a correctly
                         # documented CRLF declaration without this.
    lines[NR] = $0
}
END {
    n = NR
    for (i = 1; i <= n; i++) {
        line = lines[i]
        if (!match(line, /^(error[ \t]+)?(task|struct|enum|const|type|protocol)[ \t]+[A-Za-z_][A-Za-z0-9_]*/)) {
            continue
        }
        matched = substr(line, RSTART, RLENGTH)
        rest = matched
        sub(/^error[ \t]+/, "", rest)
        nparts = split(rest, parts, /[ \t]+/)
        kind = parts[1]
        name = parts[2]
        if (nparts < 2 || substr(name, 1, 1) == "_") {
            continue  # module-private (naming.md, #27) -- not public API
        }
        total++

        documented = 0

        # (a) a BODIED declaration: does its SIGNATURE open a block, and is
        # its first non-blank body line a triple-quoted docstring? The
        # signature may wrap across several lines (a long parameter list,
        # e.g. `datasets.velo`'s `read_delimited`) -- scan forward from the
        # declaration line for the line whose trimmed end is ":", bounded
        # BOTH by the next top-level declaration (or decorator) start, so a
        # BODY-LESS signature (which never ends in ":") cannot run on and
        # false-match some later declaration's own colon, AND by a fixed
        # 16-line window (i..i+16: the longest wrapped signature in this
        # stdlib, `serve_ready`'s, spans 13 lines), so a stray ":" at the
        # end of an intervening comment line cannot be mistaken for the
        # signature's close either.
        sig_end = 0
        sig_bound = (i + 16 < n ? i + 16 : n)
        for (k = i; k <= sig_bound; k++) {
            kt = lines[k]
            sub(/[ \t]+$/, "", kt)
            # The next declaration is checked BEFORE the ":" test: a
            # block-less row (`type X = A | B`, a body-less binding) must not
            # borrow the docstring of the declaration that follows it.
            if (k > i &&
                match(lines[k], /^(error[ \t]+)?(task|struct|enum|const|type|protocol|@)/)) {
                break  # ran into the next declaration -- this one is body-less
            }
            if (substr(kt, length(kt), 1) == ":") {
                sig_end = k
                break
            }
        }
        if (sig_end > 0) {
            j = sig_end + 1
            while (j <= n) {
                t = lines[j]
                gsub(/[ \t]/, "", t)
                if (t == "") { j++; continue }
                break
            }
            if (j <= n) {
                bt = lines[j]
                sub(/^[ \t]*/, "", bt)
                if (substr(bt, 1, 3) == "\"\"\"") {
                    documented = 1
                }
            }
        }

        # (b) a BODY-LESS declaration (or one whose own docstring is absent):
        # a `#` comment directly above it, skipping any decorator block
        # (itself possibly spanning several lines) with no blank line
        # in between.
        if (!documented) {
            j = velo_doc_find_above(lines, i)
            if (j >= 1 && match(lines[j], /^#/)) {
                documented = 1
            }
        }

        if (documented) {
            doc_count++
        } else {
            printf "MISS\t%s\t%d\t%s\t%s\n", FILENAME, i, kind, name
        }
    }
    printf "TOTAL\t%s\t%d\t%d\n", FILENAME, total + 0, doc_count + 0
}
