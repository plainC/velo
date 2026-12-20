# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# The ONE copy of the stdlib doc-comment adjacency rule (gitea #54).
#
# Both consumers need the same answer to the same question: "given a
# declaration on line `i`, which line sits directly above its own decorator
# block?" -- tools/check_api_documented.sh (slice a) asks it to decide
# pass/fail; tools/velodoc_filter.awk (slice b) asks it to know which
# comment lines to promote into doxygen-visible ones. Two inline copies of
# this walk is exactly the shape CLAUDE.md's "no drifting second copy" rule
# warns about, so it lives here once and both scripts `awk -f` it in.
#
# A decorator (`@name[...]` or `@name(...)`) may itself span several lines
# (see pq.velo's multi-key @extern rows), so this skips not just a `@...`
# line but any indented continuation line above the declaration too, before
# it ever looks for a comment.
#
# lines: a 1-indexed array of the file's lines (as check_api_documented.sh's
#        and velodoc_filter.awk's own END blocks already build). i: the
#        1-indexed line holding the declaration. Returns the index of the
#        line immediately above the decorator/continuation run, or 0 if the
#        declaration sits at the top of the file.
function velo_doc_find_above(lines, i,    j) {
    j = i - 1
    while (j >= 1) {
        if (lines[j] ~ /^@[A-Za-z_]/) {
            j--
            continue
        }
        if (lines[j] ~ /^[ \t]+[^ \t]/) {
            j--
            continue
        }
        break
    }
    return j
}
