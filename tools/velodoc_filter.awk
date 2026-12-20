# SPDX-License-Identifier: GPL-2.0-only
# Copyright (c) 2026 Jukka-Pekka Iivonen
# Doxygen INPUT_FILTER for *.velo (gitea #54 slice b).
#
# THE CENSUS FINDING THIS IS BUILT ON: doxygen's Python parser understands a
# module docstring, a class/def docstring, and a `##` line comment -- which is
# nearly velo's own shape (`domain.velo` was modeled on Python's), so a real
# doxygen run over a hand-filtered math.velo (kept as the census record) came
# back fully documented with zero extra machinery. What made that true rather
# than an accident: (1) doxygen's Python parser SILENTLY drops the WHOLE FILE
# -- no warning, no page, nothing -- if a `##` doc-comment (not a plain `#`
# one) sits ABOVE the module's docstring; every stdlib file opens with exactly
# that shape (a `#` banner, then `"""..."""`), so this filter must never
# promote the banner. (2) a body-less declaration's `#` comment (the ONLY
# convention slice (a) enforces for it) is invisible to doxygen unless
# doubled to `##`, so this filter promotes precisely the comment adjacency
# that gate already recognizes as "documented" -- reusing its
# `velo_doc_find_above` rule (api_doc_adjacency.awk, loaded first via a
# second `-f`) rather than re-deriving it. Promoting only THAT comment, not
# every `#` line, is what keeps section banners (harmless prose elsewhere)
# from becoming doxygen doc blocks that misfire on a stray `@word` in prose
# (e.g. "bridged through @extern" -- an "unknown command" warning if it were
# ever promoted, since `@extern` is prose there, not a decorator).
#
# WHAT ELSE HAS TO CHANGE, because doxygen's Python parser must see valid
# Python, not velo:
#   - `task`/`struct`/`enum`/`type`/`protocol` -> `def`/`class`/`class`/
#     `class`/`class`. `def` already appears as-is for a struct METHOD
#     (velo's method syntax is already Python's); a protocol's method rows
#     are body-less, so each gets the same `: ...` stub a body-less task
#     gets.
#   - `const NAME: TYPE = VAL` -> `NAME: TYPE = VAL` (a bare annotated
#     assignment is ordinary Python -- PEP 526).
#   - `@extern[k=v, ...]` / `@native[...]` -> `@extern(k=v, ...)` (Python
#     decorators are calls, not `[...]` subscripts) -- across HOWEVER MANY
#     LINES the brackets span (pq.velo's multi-key @extern rows wrap).
#   - A BODY-LESS declaration (`task`/`struct`, however many lines its
#     signature spans) has no `:` and no body for Python to parse as a
#     statement; append `: ...` once its parens balance.
#   - A FALLIBLE return type (`-> T ! E`) is not a Python expression; `!`
#     has no meaning there. Fold it into a quoted forward-ref annotation
#     (`-> "T ! E"`) so the signature still parses and the doc still shows
#     the real contract, rather than silently dropping the error type.
#
# NOT HANDLED (none appear in the stdlib today; extend here if one lands):
# a top-level `type X = A | B` sum type, `@derive[...]`/`@flags`/`@unique`
# annotating a top-level decl; a `(`/`)`/`[`/`]` INSIDE a string literal on
# a decorator or multi-line-signature line (the depth counter is
# string-literal-unaware, so such a bracket miscounts the span -- failure
# shape: garbled-but-present output for that one declaration, caught by the
# per-module page assertions only if the whole page drops). A construct doxygen's Python mode still can't
# parse just makes THAT declaration invisible to the generated doc -- same
# failure shape as a gate DECLINE, not a crash -- so extending this list is
# always safe to defer.
{
    lines[NR] = $0
}
END {
    n = NR

    # Pass 1: find every body-less task/struct/const line (however many
    # lines its own signature/decorator spans) and mark the "#" comment
    # block directly above it (walking past decorators/continuations via
    # the shared rule) for promotion to "##".
    for (i = 1; i <= n; i++) {
        if (!is_bodyless_start(lines, n, i)) {
            continue
        }
        j = velo_doc_find_above(lines, i)
        while (j >= 1 && lines[j] ~ /^#/) {
            promote[j] = 1
            j--
        }
    }

    # Pass 2: emit, applying the keyword/decorator/signature transforms.
    # `paren_depth` tracks an open, not-yet-closed task/struct signature or
    # decorator bracket across lines (pq.velo wraps both); `pending_bodyless`
    # remembers that the declaration which just closed was body-less, so the
    # ": ..." stub is appended to whatever line actually closed it.
    paren_depth = 0
    in_signature = 0
    pending_bodyless = 0
    for (i = 1; i <= n; i++) {
        line = lines[i]

        if (promote[i]) {
            sub(/^#/, "##", line)
            print line
            continue
        }

        # `mut NAME: TYPE = VAL` (a local variable declaration) is not
        # Python syntax anywhere it appears -- always inside a body, so it
        # never collides with the top-level patterns below. Only the
        # keyword needs to go, preserving the indentation before it (awk's
        # sub()/gsub() have no backreference to do this in one call, unlike
        # sed); the annotated assignment left behind is ordinary Python.
        if (match(line, /^[ \t]*/)) {
            indent = substr(line, 1, RLENGTH)
            rest = substr(line, RLENGTH + 1)
            if (rest ~ /^mut[ \t]+/) {
                sub(/^mut[ \t]+/, "", rest)
                line = indent rest
            }
        }

        # `error struct`/`error task`'s `error` prefix (a fallible
        # declaration) needs no marker in the Python-facing signature --
        # the "! E" return-type fold already carries that information, and
        # `error` is anchored to exactly these two keywords so a variable
        # that happens to be named `error` is never touched.
        sub(/^error[ \t]+task/, "task", line)
        sub(/^error[ \t]+struct/, "struct", line)

        # `fail EXPR` (raise an error value, part of the T!E error model) is
        # not a Python statement; `raise EXPR` is (and stays meaningful,
        # since a fallible task's error struct is emitted as a `class`
        # above, so `raise SomeError(...)` is a real, well-typed raise).
        if (match(line, /^[ \t]*/)) {
            indent = substr(line, 1, RLENGTH)
            rest = substr(line, RLENGTH + 1)
            if (rest ~ /^fail[ \t]+/) {
                sub(/^fail[ \t]+/, "raise ", rest)
                line = indent rest
            }
        }

        # `EXPR!` (postfix error-propagation, the T!E model's `?`-equivalent)
        # is not a Python operator; `)!` is by far the common shape (a call
        # result propagated straight through), so drop the `!` there. Safe
        # to apply blindly, including inside an ordinary "#" comment (never
        # promoted, so its exact text is never rendered) -- verified no
        # docstring in the stdlib contains the literal text ")!".
        gsub(/\)!/, ")", line)

        if (line ~ /^protocol[ \t]/) {
            in_protocol = 1
        } else if (line ~ /^[^ \t#]/) {
            in_protocol = 0
        }

        if (in_signature) {
            paren_depth += count_char(line, "(") - count_char(line, ")")
            paren_depth += count_char(line, "[") - count_char(line, "]")
            if (decorator_open) {
                gsub(/\[/, "(", line)
                gsub(/\]/, ")", line)
            }
            if (paren_depth <= 0) {
                in_signature = 0
                if (pending_bodyless) {
                    trimmed = line
                    sub(/[ \t]+$/, "", trimmed)
                    if (substr(trimmed, length(trimmed), 1) != ":") {
                        line = trimmed ": ..."
                    }
                    pending_bodyless = 0
                }
            }
            print fold_fallible(line)
            continue
        }

        # @extern[...] / @native[...] decorator, opening this line.
        if (match(line, /^@[A-Za-z_]+\[/)) {
            depth = count_char(line, "[") - count_char(line, "]")
            gsub(/\[/, "(", line)
            gsub(/\]/, ")", line)
            if (depth > 0) {
                in_signature = 1
                decorator_open = 1
                paren_depth = depth
            }
            print line
            continue
        }

        # const NAME: TYPE = VALUE -> NAME: TYPE = VALUE
        if (match(line, /^const[ \t]+/)) {
            sub(/^const[ \t]+/, "", line)
            print line
            continue
        }

        # struct/enum/type NAME: (bodied) -> class NAME:
        if (match(line, /^(struct|enum|type|protocol)[ \t]+[A-Za-z_][A-Za-z0-9_]*:/)) {
            sub(/^(struct|enum|type|protocol)/, "class", line)
            print line
            continue
        }

        # struct NAME (opaque, no colon, no body) -> class NAME: ...
        if (match(line, /^struct[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*$/)) {
            sub(/^struct/, "class", line)
            print line "  : ..."
            continue
        }

        # task NAME(...) ... -- body-less or bodied, however many lines the
        # parens span. Track the opener so later continuation lines are
        # still seen (for the "-> ...:" close-line check) even though they
        # carry no "task"/"def" keyword themselves.
        if (match(line, /^task[ \t]+[A-Za-z_][A-Za-z0-9_]*\(/)) {
            sub(/^task/, "def", line)
            depth = count_char(line, "(") - count_char(line, ")")
            if (depth > 0) {
                in_signature = 1
                decorator_open = 0
                paren_depth = depth
                trimmed = line
                sub(/[ \t]+$/, "", trimmed)
                pending_bodyless = (substr(trimmed, length(trimmed), 1) != ":")
                print fold_fallible(line)
                continue
            }
            trimmed = line
            sub(/[ \t]+$/, "", trimmed)
            if (substr(trimmed, length(trimmed), 1) != ":") {
                line = trimmed ": ..."
            }
            print fold_fallible(line)
            continue
        }

        # A protocol's method row: `def name(...) -> T`, no body.
        if (in_protocol && match(line, /^[ \t]+def[ \t]+[A-Za-z_][A-Za-z0-9_]*\(/)) {
            depth = count_char(line, "(") - count_char(line, ")")
            trimmed = line
            sub(/[ \t]+$/, "", trimmed)
            if (depth > 0) {
                in_signature = 1
                decorator_open = 0
                paren_depth = depth
                pending_bodyless = (substr(trimmed, length(trimmed), 1) != ":")
                print fold_fallible(line)
                continue
            }
            if (substr(trimmed, length(trimmed), 1) != ":") {
                line = trimmed ": ..."
            }
            print fold_fallible(line)
            continue
        }

        if (match(line, /^task[ \t]+/)) {
            sub(/^task/, "def", line)
            print fold_fallible(line)
            continue
        }

        print line
    }
}

# Does the (possibly multi-line) declaration opening at `i` end up
# body-less -- no bodied ":" once its signature's parens/brackets close?
# Used only to decide which comment blocks Pass 1 promotes.
function is_bodyless_start(lines, n, i,    line, depth, k, trimmed) {
    line = lines[i]
    sub(/^error[ \t]+/, "", line)  # same optional prefix check_api_documented.awk allows
    if (line ~ /^const[ \t]+/) {
        return 1  # a const row is always body-less; always eligible
    }
    if (line ~ /^struct[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]*$/) {
        return 1  # opaque struct, no "(" to balance at all
    }
    if (line !~ /^task[ \t]+[A-Za-z_][A-Za-z0-9_]*\(/) {
        return 0
    }
    depth = count_char(line, "(") - count_char(line, ")")
    k = i
    while (depth > 0 && k < n) {
        k++
        depth += count_char(lines[k], "(") - count_char(lines[k], ")")
    }
    trimmed = lines[k]
    sub(/[ \t]+$/, "", trimmed)
    return substr(trimmed, length(trimmed), 1) != ":"
}

function count_char(s, c,    cnt, pos) {
    cnt = 0
    pos = index(s, c)
    while (pos > 0) {
        cnt++
        s = substr(s, pos + 1)
        pos = index(s, c)
    }
    return cnt
}

# `-> T ! E` (a fallible return type) is not a Python expression -- fold it
# into a quoted forward-ref annotation so the line still parses, without
# silently dropping the error type from the generated signature.
function fold_fallible(line) {
    if (match(line, /->[ \t]*[^:]+![ \t]*[A-Za-z_][A-Za-z0-9_]*[ \t]*:?[ \t]*(\.\.\.)?[ \t]*$/)) {
        head = substr(line, 1, RSTART - 1)
        tail = substr(line, RSTART, RLENGTH)
        sub(/^->[ \t]*/, "", tail)
        trail = ""
        if (match(tail, /:[ \t]*(\.\.\.)?[ \t]*$/)) {
            trail = substr(tail, RSTART)
            tail = substr(tail, 1, RSTART - 1)
        }
        gsub(/[ \t]+$/, "", tail)
        return head "-> \"" tail "\"" trail
    }
    return line
}
