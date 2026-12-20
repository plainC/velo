<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# String-interpolation improvements — design of record (gitea #64)

**ALL DEC-64-* RULED (user, 2026-09-05): the recommendations below are accepted
as ruled.** This is a design-round output; slice 1 of §6 is authorized. The
census (§2) is the argument of record.

## 1. The ask

gitea #64, "Lang: Add string interpolation improvements." f-strings already
exist (`f"…{expr}…"`, parse-time desugar to `("…" + str(expr) + "…")`). This
issue adds the pieces Python f-strings have that velo's lack — dominated by
**format specifiers** (`f"{x:.2f}"`).

## 2. Census (grounded)

- **How f-strings work.** `VELO_TOK_FSTRING` (token.h:39) is a single-line
  lexer rule (lexer.c:68). `parse_fstring` (parser.c:637-749) walks the lexeme,
  turns `{{`/`}}` into literal braces, and for each hole `{…}` (naive scan to
  the first unescaped `}`) emits `str(<hole>)` into a rewrite buffer, then
  **sub-lexes/sub-parses** the whole `("…" + str(h) + "…")` as a real
  expression; `stamp_position` rewrites the subtree to the f-string's source
  coordinates; `flag` marks f-string origin. Both backends share the lowering
  (it is complete at parse time).
- **No formatting primitive exists.** `str(float)` is a fixed
  `snprintf(buf, "%g", v)` (string.c:328) — no precision/width/alignment.
  `round()` is arity-1, returns int. `g_natives` (native.c) has no `format` /
  `printf` / width-precision builtin. A format spec needs a **new** C primitive.
  **UPDATE 2026-09-12 (gitea #124, classifier epic C11): `str(float)` no
  longer means a fixed 6-significant-digit `%g`.** It renders the SHORTEST
  decimal that round-trips to the identical double (Python's `repr()`
  algorithm) through one shared function (`velo_lang_float_shortest_repr`,
  `formatlang.c`) both `str(x)`/a bare `print(x)`/`f"{x}"` hole and
  `format(x, "")` (no type char, no explicit `.prec`) call — see this doc's
  own `format` grammar section below and `docs/lang/README.md`'s format-spec
  paragraph for the current behaviour. An EXPLICIT `.prec` with no type char
  is unaffected (still `%g`'s significant-digit meaning).
- **The improvement surface** and today's behaviour:
  - Format specs `{x:.2f}` / `{x:>10}` → a misleading parse error (`:` breaks
    the hole's sub-parse).
  - Conversion flags `{x!r}` / `!s` → **silently misparse** (`!r` becomes
    `not r`).
  - Self-documenting `{x=}` → not supported.
  - `{{`/`}}` escaping → works.
  - Multiline `f"""…"""` → absent by prior decision (lang/ref-14-the-standard-library-cancel-d-cooperatively.md:179).
  - **The hole scanner is a naive first-`}` match** (parser.c:663) — it does
    NOT track nested braces/brackets/quotes, so `f"{ {1:2} }"` or a hole
    containing `}` inside a nested structure breaks. A latent correctness bug,
    independent of the improvements.
- **Naming freeze.** naming.md:332 records explicitly that the f-string surface
  is "the `f` prefix alone (no format-spec mini-language) — nothing to freeze."
  So a format-spec grammar is **greenfield naming surface** needing a deliberate
  R-entry (the freeze policy: a new name is ruled before it ships). Precedent
  for a mini-language inside a literal: the docstring `@tag` directive parser
  (compiler.c:4934).
- **Pins + docs**: f-strings are pinned in tests/lang_cases/{parser,typecheck,
  parity}.velo + the matching test_lang_*.c drivers; documented at
  lang/ref-10-what-may-cross-the-boundary.md:181 (and the single-line caveat at
  lang/ref-14-the-standard-library-cancel-d-cooperatively.md:179).

## 3. The design (ruled)

**Format specifiers, via a `format(value, spec)` primitive, are the v1 focus.**
Because a hole's spec is literal text known at parse time (v1 forbids a
nested hole in the spec, `{x:{width}}`), `f"{x:.2f}"` desugars to
`format(x, ".2f")` — the spec becomes an ordinary string-literal argument, and
a new native `format(value: <numeric|str>, spec: str) -> str` does the
snprintf-style work at runtime. `format` is also a user-facing builtin (the
natural primitive; `format(x, ".2f")` works outside an f-string too).

The v1 format-spec grammar (DEC-64-2, the naming R-entry) is a **subset** of
Python's `[[fill]align][sign][#][0][width][,][.prec][type]`:

```
[fill]align  align ∈ < > ^        (optional; a fill char may precede it)
0            zero-pad shortcut     ('0' fill between a number's sign and
                                    its digits; DEC-533-8 replaced the
                                    plain 0>-fill of '0')
width        an integer
.prec        '.' integer          (float precision; str truncation)
type         f e g   (float)
             d x X o b  (int, with radix)
             s   (string)
```

covering `f"{x:.2f}"`, `f"{x:>10}"`, `f"{x:08.3f}"`, `f"{n:x}"`, `f"{s:>8}"`.
Left out of v1 (recorded, not built; `#` has since shipped): `sign`, `,` grouping, `%`, nested
hole in a spec, and locale.

**The hole-scanner fix (DEC-64-5) lands first / alongside**, because format-spec
detection needs it: the scanner must find the `:` (and the closing `}`) while
skipping `:`/`}` that sit inside nested `()[]{}` or a string inside the hole.
This closes the latent `f"{ {1:2} }"` bug regardless.

**Self-documenting `{x=}` (DEC-64-3): included** — a pure parser trick: capture
the hole's source text `t` and desugar `{x=}` to `"x=" + str(x)` (and
`{x=:.2f}` to `"x=" + format(x, ".2f")`). No runtime primitive.

**Conversion flags `!r`/`!s` (DEC-64-4): deferred** — `!r` needs a `repr`
distinct from `str`, which velo does not have. v1 turns today's SILENT MISPARSE
into a clean error ("conversion flags `!r`/`!s` are not supported") so the
misparse can't bite; the feature waits for a repr design.

**Multiline `f"""…"""` (DEC-64-1): stays deferred** — a separate question that
interacts with docstring rules; not bundled here.

## 4. Why this shape

- One transform feeds both backends (parse-time desugar), so backend agreement
  is free and the codegen-parity suite pins the formatted output exactly as it
  pins any string — the same property f-strings already rely on.
- `format` as a real native + a compile-time-literal spec keeps the spec out of
  the runtime value model (no boxing), and makes `format(x, spec)` independently
  useful.
- A subset grammar with a fresh R-entry respects the freeze; extending it later
  is adding rows to the subset, not re-deciding the surface.

## 5. Decisions (DEC-64-*) — RULED

- **DEC-64-1 — Scope/order.** Format specifiers are the v1 focus, multi-slice
  (see §6). `{x=}` bundled; `!r/!s` deferred (clean error only); multiline
  deferred. RULED.
- **DEC-64-2 — Grammar subset.** `[fill]align`, `0`, `width`, `.prec`,
  `type ∈ {f e g d x X o b s}` (§3). A naming R-entry. RULED.
- **DEC-64-3 — `{x=}` included.** RULED.
- **DEC-64-4 — `!r/!s` deferred**, today's silent misparse becomes a clean
  error. RULED.
- **DEC-64-5 — Fix the hole-scanner** (nesting/quote-aware). RULED.

## 6. Slice ladder

1. **Hole-scanner fix + the `format` primitive + the core format grammar.**
   The nesting/quote-aware hole scanner (closes the `f"{ {1:2} }"` bug, pinned);
   the `format(value, spec) -> str` native (snprintf-backed: parse the spec into
   align/width/prec/type, format ints and floats and strings); the f-string
   desugar recognizes `{expr:spec}` and emits `format(expr, "spec")`; the
   `type ∈ {f, d, s}` + width + `.prec` + align core. The `!r/!s` clean-error.
   Pins: parser desugar cases, typecheck, **parity + codegen** on formatted
   output (`f"{3.14159:.2f}"` → `3.14`, `f"{42:>5}"` → `   42`, etc.), and the
   scanner-bug regression. naming.md R-entry for `format` + the spec grammar.
   README f-string section updated.
2. **SHIPPED 2026-09-05. The rest of the type set + `{x=}`.**
   `type ∈ {e, g, x, X, o, b}`, the `0` zero-pad shortcut, fill chars (already
   present since slice 1's `[fill]align` parse — verified, not re-built); the
   self-documenting `{x=}` (and `{x=:spec}`). Pins for each, incl. native==VM
   parity and an ASan sweep of the radix/0-pad/huge-width shapes. Two
   deliberate simplifications vs. Python, both recorded in `naming.md`'s R17:
   the `0` shortcut is exactly `0>`-fill (not Python's sign-aware zero-pad —
   no `=` alignment letter exists in this grammar), and combining it with an
   explicit `[fill]align` is a clean error rather than picking a winner.
3. (Future, recorded) `!r/!s` once a `repr` exists; `sign`/`,`/`%`;
   multiline f-strings; a `str.format()` method (collections-audit's separate
   gap).

## 7. Naming (R-entry, ships with slice 1)

`format` — a lowercase R3-borrowed builtin (Python's `format(value, spec)`),
one native row. The format-spec **mini-language** is new surface the freeze
left unruled (naming.md:332): its v1 grammar is DEC-64-2's subset, recorded as
a naming R-entry with the "raised here rather than shipped silently" framing,
modeled on R12. The `f"{x=}"` `=` is a parser-level capture, not a new name.

---

**Slice 1 SHIPPED. Slice 2 SHIPPED 2026-09-05** (§6.2). Slice 3 remains
future work; the deferred items (`!r/!s`, multiline, `sign`/`,`/`%`) are
recorded, not built.
