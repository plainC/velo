<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The css library and compile-time accessibility checks (gitea #1502)

## Current state (2026-12-01): RULED (DEC-CSS-1..28, all (a)); K2 part built: `html.document(title, body, *, lang)` + the viewport meta (gitea #1535; `head=` follows with LOOK G3); K1's `color.Color` type and the `css` generation half built (#1691); the rest not built

**Built (#1691, css S1a):** `color.Color` (`color.rgb`/`color.hex`, faulting,
`#rrggbb(aa)`) and the `css` values, builder and minified `render` (§2.1;
docs/lang/css.md). Not yet: K1's maths and colour parsing, `css.parse`,
`Style`, `Call`, `@stylesheet`, the template holes, cascade, a11y checks.

**What this is.** The CSS half of EPIC #1502 (the JS half is a later round):
(1) a stdlib `css` library whose values (`Stylesheet`, `Rule`, `Selector`,
`Decl`, typed property values) are safe by construction for the HTML style
contexts that docs/html-design.md §2.7 reserved; (2) a cascade resolver that
runs in the compiler over the page structure velo knows statically; (3)
accessibility and UX checks to WCAG 2.2 level AA on the resolved styles and
on the HTML tree, each finding naming its success criterion and the numbers.

**Fixed before this round (kept):** static typing, no boxing, both backends
(CLAUDE.md); the HTML seam is a typed value per CSS context, never a `{}`
str hole (html-design §2.7, DEC-HTML-5 (b)); the CSS allow-list LOOK needs
is owned here (DEC-LOOK-11 (a), gitea #1529); the look tool feeds model output through the same checks
(#1529, the user's comment on #1502); the css library an app links is
RUNTIME, the checker is TOOL (CLAUDE.md, the license boundary).

**Found while designing (master 71fa54e86):**
- The issue comment's focus ids are off: in WCAG 2.2, 2.4.11 is Focus Not
  Obscured (Minimum) (AA), Focus Appearance 2.4.13 (AAA); 2.3.3 is AAA; a
  `:disabled` control is exempt from 1.4.3 and 1.4.11; 4.1.1 is obsolete
  in 2.2. §4 holds the corrected table.
- No compile-time pass sees a whole page today: a macro sees only its own
  literal, and a nested `@template` is `ast.Opaque` to it (LOOK §2.2). The
  checks therefore run after the check, over the EXPANDED program (§5).
- For 8-bit sRGB input the old (0.03928) and current (0.04045) linearization
  thresholds give identical luminance: no 8-bit channel value lies between
  them (10/255 = 0.0392, 11/255 = 0.0431). Contrast can be computed from a
  256-entry table, bit-identical on every platform (§4.2).

**Ruled 2026-11-27 (§10):** every DEC as recommended, (a), including the
required `lang` of `html.document` (DEC-CSS-21, gitea #1535) and the names
of DEC-CSS-27. **The ruled shape:** `@stylesheet("""...""")` is a compile-time-checked
stylesheet literal (as `@template` is for HTML) with typed `${}` value
holes; `css.parse(text) -> Stylesheet ! CssError` is the strict parse for
untrusted text; `{css}`/`{style}` template holes take `Stylesheet`/`Style`.
After the recording check, the driver extracts every static page (templates
and literal builder chains, composed through calls), pairs it with its
sheets, and a velo-written tool module resolves the cascade per element,
state and variant and runs the rules. A/AA findings are errors, AAA notes
under `level="AAA"` (not emitted at the default AA);
a waiver is a decorator with a reason; `velo --a11y-report` lists checked,
failed, unchecked and waived.

**Phasing (§9):** 0.1.5 groundwork: the runtime `color` module (contrast,
compositing, CVD, ΔE2000) and `document(lang=)` + viewport beside LOOK's
G1-G3. 0.1.6: css values and parse (the `#1502` row LOOK's L1 waits for),
`@stylesheet` and the template seam, the extractor and HTML-side checks, the
resolver, contrast + CVD, focus/target/forced colours, text/motion, and the
restyle feedback after LOOK's L2. Later: APCA by default, flash analysis
over `@keyframes`, layout-based reflow and target spacing.

**Next slice reads:** §10 (the rulings), the section it names, then §9.

## 1. What this design must respect

- **Static, no boxing, both backends.** Every CSS value is a struct or a sum
  of structs. A checker verdict is a front-end diagnostic, raised before the
  backend split, so the VM and native refuse or accept a program alike by
  construction (no backend arm, nothing at run time).
- **Unknown is reported, never passed.** Whatever the analysis cannot decide
  (a run-time class, a background image, a colour from a hole, a layout
  question) is a finding of its own kind, UNCHECKED, counted and listed.
- **Runtime vs tool.** `css` and `color` are runtime stdlib (LGPL with the
  runtime exception), lowered into an app that imports them. The extractor
  (C, in the driver) and the a11y module (velo, two-stage, `modules/a11y/`)
  are tool code (GPL with the tool exception) and never reach an app.
- **Names are proposals** (naming freeze, docs/lang/naming.md). Every new
  name is a candidate (DEC-CSS-27).
- **The `@template` stance** (html-design §2.3): a `{}` str hole never fills
  a CSS context. Only a value of the css library's types does, and its type
  is the proof.

## 2. The css library (runtime)

### 2.1 Values (DEC-CSS-1)

```
type Item = Rule | Media
struct Stylesheet:  items: List[Item], text: str      # text: the canonical render
struct Media:       query: MediaQuery, rules: List[Rule]
struct Rule:        selectors: List[Selector], decls: List[Decl]
struct Selector:    parts: List[Compound], combinators: List[Combinator]
struct Compound:    tag: str, ids: List[str], classes: List[str],
                    attrs: List[AttrSel], pseudos: List[Pseudo], element: str
struct Decl:        prop: str, value: Value, important: bool
struct Style:       decls: List[Decl]                  # a style= value
type Value = Keyword | Length | Percent | Number | Color | Quoted
           | Call | VarRef | Values
# Color is color.Color (the K1 runtime module, §9): r, g, b, a in 0..255
struct Length:      n: float, unit: Unit               # enum: PX EM REM ...
```

`css` reuses `color.Color` rather than defining a second one: the
contrast and CVD functions and the stylesheet values then speak one type.
`Values` is a space- or comma-separated run (a recursive `List[Value]`,
the shape `Json` and `Html` lower natively). `Call` holds a function name
from the allow-list and its arguments (`calc`, gradients, `cubic-bezier`,
transforms). The `var()` fallback is a field of `VarRef` (`fallback: Value |
None`, built, #1922), checked against the property it sits in.

One property table, data in `css.velo`, holds per property: its name, its
value grammar (a small enum of grammar classes: `<color>`,
`<length-percentage>`, keyword set, shorthand expansion), whether it is
inherited, and its initial value. The parser, the builder's run-time check,
the `@stylesheet` slot typing (§2.3) and the resolver (§3) read the one table.

**Canonical colour.** Every colour syntax the subset admits (`#rgb`,
`#rgba`, `#rrggbb`, `#rrggbbaa`, the named colours, `rgb() rgba() hsl()
hsla()`) is parsed to 8-bit `Color` and rendered as `#rrggbb` or
`#rrggbbaa`. An `hsl()` that lands between integers rounds to nearest. The
point: what the checker measures is byte for byte what the page renders.

Options: **(a) the typed tree above, the sheet also carrying its canonical
text**; (b) a sheet as validated text only (no tree: the resolver and a
program that inspects rules re-parse); (c) per-property typed setters
generated from the table (`rule.color(c)`, `rule.margin(l)`): the most
static, a large surface, later sugar over (a).

### 2.2 Building a sheet (DEC-CSS-2)

- **`@stylesheet("""...""")`**, a stdlib procedural macro in its own module
  (`cssliteral`, DEC-CSS-27), checks its literal at compile time with the same
  parser `css.parse` runs, and expands to ONE call,
  `css.literal("<canonical text>", [<hole values>], distinct=[...])`
  (§2.3; `distinct`, the declared CVD groups of §4.3, defaults to `[]` and
  is written only when the `@stylesheet` invocation passes it). A refused
  literal is a compile error naming the CSS line. The expansion stays one
  statement with one string literal at any sheet size (no #1522-style
  temps), and the extractor reads the literal (and a literal `distinct`)
  straight from the call (§5.3).
- **The expansion's callee is PUBLIC.** A name with a leading `_` is private
  to its module (docs/lang/README.md; `typecheck_call.c` refuses the call
  with "is private to module"), and a macro's expansion is spliced into the
  user's module, so `css.literal(text: str, holes: List[Value], *,
  distinct: List[List[str]] = []) -> Stylesheet` is an ordinary public
  task: it parses `text` at the LITERAL level (`url()`,
  `@font-face`: the trust of `css.parse(t, allow_url=True)`, so untrusted
  text belongs in `css.parse`, never here) and FAULTS on a refusal (the `html.attr` stance: the argument is the
  programmer's). From `@stylesheet` it cannot fault, since the macro already
  accepted the same text with the same parser; a program that calls it by
  hand gets a fault, not a `CssError`. The extractor treats only a call
  whose first argument is a string LITERAL as a known sheet; any other
  `css.literal(...)` is an UNKNOWN sheet.
- **Parse once.** `css.literal` re-parses each time it runs; a page handler
  that styles every response holds its sheet in a module-level `const` or
  builds it once in `main` and passes it down.
- **`css.parse(text) -> Stylesheet ! CssError`** for text from outside the
  program (a look file, a model reply, a user upload). `CssError { msg: str,
  line: int, col: int }` (CSS errors are reported per line, unlike
  `HtmlError.pos`).
- **A builder** over the same values: `css.rule(selector_text, [decls])`,
  `css.decl(prop, value)`, value constructors (`css.px(4)`, `css.rem(1.5)`,
  `css.rgb(17, 34, 51)`, `css.hex("#123456")`, `css.ident("bold")`,
  `css.string(s)`), `css.sheet(items)`. `css.hex` and `css.rgb` return a
  `color.Color`, which, as a `Value` variant, also fills a `decl`. A builder error (an unknown
  property, a value outside the property's grammar, an invalid selector or
  identifier) FAULTS: it is the programmer's (the `html.attr` precedent).
- **`css.render(sheet) -> str`** (minified, canonical) and
  `css.render_style(style) -> str` (`prop:value;...`, no braces).

Options: **(a) `@stylesheet` + `css.parse` + the builder, the `@stylesheet` expansion
one call of the public `css.literal(text, holes, distinct=)`, which faults
on a refusal**; (b) a private `_literal` callee plus a checker change that
exempts macro-expanded calls from module privacy, as `derived` bodies are
exempt (a wider rule that needs its own design text); (c) `@stylesheet` expanding
to a reified builder tree (no run-time parse, but an expansion that grows
with the sheet, as #1522 measured for templates); (d) builder and
`css.parse` only (no compile-time literal: a typo is a run-time fault).

### 2.3 Holes in `@stylesheet` (DEC-CSS-3)

CSS uses `{}` for blocks, so `@template`'s `{}` hole would force every brace
of a sheet to be doubled. A value hole is `${}`. Outside strings and
comments `${` is not CSS (the subset admits no `$=` operator at all), and
a `@stylesheet` literal refuses `${` inside a string or a comment, so every `${`
is a hole. A hole sits in a VALUE slot only (never a selector, property
name, at-rule or inside `url()`), and the macro types it from the slot
through the property table: `color: ${}` expands the hole to
`css.color_value(<expr>)`, a public task taking a `Color` and returning a
`Value`; `margin: ${}` to `css.length_value(<expr>)` taking the sum `type
LengthPercentage = Length | Percent`. The checker then rejects a `str` hole
with an ordinary type error at the hole, and no run-time check is needed. A
macro sees no types (macros-design §1.6; html-design §2.5), which is why
the SLOT decides.

**The expansion with holes.** The canonical literal keeps each hole as
`${N}` (its index), and the second argument of `css.literal` is the
`List[Value]` of the converted holes in order:
`css.literal(".btn{background:${0}}", [css.color_value(brand)])`.
`css.literal` substitutes each `${N}` while parsing. The extractor reads
the same literal and resolves each hole expression statically where it can
(§5.2), else marks that slot UNKNOWN.

```
import color
import css
from cssliteral import stylesheet

brand: color.Color = css.hex("#0b5394")
sheet: css.Stylesheet = @stylesheet("""
  .btn { color: #fff; background: ${}; padding: 0.5rem 1rem }
  .btn:focus-visible { outline: 2px solid ${} }
""", brand, brand)
```

Options: **(a) `${}` value holes typed by their slot**; (b) no holes:
dynamic values go only through custom properties set per element by a
typed `css.Style` (`style="--accent: ..."`), the sheet stays a constant;
(c) `{}` holes with `{{`/`}}` for literal braces, as `@template`.

The analysis can still check a hole whose expression it can resolve to a
constant (a literal constructor call, a `const`, a zero-parameter task
returning one, §5.2); any other hole value is UNKNOWN at its slot.

### 2.4 The allow-list and escaping (DEC-CSS-4, DEC-CSS-5)

The strict level is LOOK's §6.1 subset and §6.2 refusals and caps, ruled as
this library's (DEC-LOOK-11 (a)); this doc does not restate them. The
checks of §3-§4 read CSS that LOOK's subset does not admit yet, and a sheet
cannot hold what the strict parse refuses, so the library widens the
subset by these rows (DEC-CSS-28), each ordinary CSS with no loading or
script vector:

| Kind | Added |
|---|---|
| pseudo-classes / elements | `:focus-within`, `:link`, `::selection` |
| media features | `forced-colors`, `prefers-contrast` |
| properties | `color-scheme`, `forced-color-adjust`, `position` (incl. `fixed`, `sticky`) with `top right bottom left inset inset-*` and `z-index`, `scroll-padding-*`, `scroll-margin-*`, `animation-*` (`@keyframes` itself stays later, §9); and, where LOOK's "box model, typography" table does not already hold them, `float`, `visibility`, `overflow`, `white-space`, `display` |

Two levels of trust:

| Source | Level | On top of the strict subset |
|---|---|---|
| `css.parse(text)` (model output, a `.look.css`, user input) | strict | nothing |
| `@look(...)` | strict | nothing (DEC-LOOK-11) |
| `@stylesheet("""...""")` (the programmer's literal) | literal | `url("<literal>")` (the scheme rule of `html`'s `_check_url`: `javascript:`, `vbscript:` and non-image `data:` refused; never a hole; a string refuses `&`, so a URL with a query string is not writable), `@font-face` with literal `src`, and later `@keyframes` (§9) |
| `css.parse(text, allow_url=True)` | literal | as `@stylesheet`, for a trusted file the program reads |

At the strict level `data:` stays refused in any token (LOOK §6.2).
Refused at EVERY level: `@import` (it loads a stylesheet the checks never
see), `expression(`, `behavior`, `-moz-binding`, `javascript:`/
`vbscript:` in any token, a backslash anywhere, `</`, `<!--`, `-->`, NUL
and other control bytes but TAB/LF/CR, a bidi or other Unicode format
character, an unknown property, function, unit or pseudo-class.

**Strings never need an escape (DEC-CSS-5).** A CSS string (in
`font-family`, `content`, `quotes`, a literal `url()`) refuses `"`, `'`,
`\`, `<`, `>`, `&` and control bytes. So `css.render` never emits a
backslash, `</` or `<!--`, and its output is safe as `<style>` text (where
`html` faults on `</style`), and `render_style`'s output is safe as a
double-quoted attribute value once `raw_attr` escapes `"` (the string
delimiters): the attribute decoder gives the CSS parser back exactly what
was rendered. Options: **(a) refuse those bytes in strings**; (b) admit
them and have `render` emit CSS escapes (`\22 `), which `parse` must then
admit too, reopening the backslash door the subset closes.

### 2.5 Where a sheet reaches a page (DEC-CSS-6)

| Context | Builder | `@template` hole (html-design §2.7's reserved rows) |
|---|---|---|
| `<style>` body | `html.style().text(css.render(s))` (exists; DEC-LOOK-14 (a)) | `<style>{css}</style>`: a `Stylesheet`, expands to `.text(css.render(h))` |
| `style=` value | `.raw_attr("style", css.render_style(st))` | `style="{style}"` (a whole quoted value only): a `Style`, expands to `.raw_attr("style", css.render_style(h))` |
| a linked file | `css.render(s)` served as `text/css`; `<link rel="stylesheet" href="/site.css">` | none: `link href` is an ordinary URL (DEC-HTML-27) |

The hole marker words follow `{node}` (DEC-HTML-4): `{css}` and `{style}`.
`htmltemplate` emits the `css.*` spelling and does not import `css`, so a
template user who never styles merges nothing; the caller must `import css`
(the DEC-HTML-9 precondition, the same error). A `{}` str hole in either
row stays a compile error. The `<style>`/`style=` hole is admitted ONLY
with its marker; the other refusals of html-design §2.3 (`on*`, `srcdoc`,
attributes of `script`/`style`) do not move.

A linked sheet is invisible to the analysis unless the page says which
sheet it is: the `<link>` element's `href` is a run-time URL. §5.3 pairs it
explicitly.

Options: **(a) the table: the existing `html.style()` and `raw_attr`, two
template markers, no new `html` method**; (b) `html` gains
`Element.style(st: css.Style)` and `html.stylesheet(s)`, which makes every
`import html` merge `css`; (c) a third module (`htmlcss`) with those
helpers.

## 3. The cascade resolver

### 3.1 Input and output

Input: one PAGE (§5.2): an element tree whose nodes carry a tag, their
literal attributes (a value or UNKNOWN), a class set that may be OPEN (a
hole may add classes), and children that may include UNKNOWN subtrees
(a `{node}` hole the extractor could not follow); plus the sheets paired
with it (§5.3). Output: per element, per STATE (§3.4) and per VARIANT
(§3.5), the computed value of each property the rules need, each value
either KNOWN or UNKNOWN with the reason.

### 3.2 Selectors: what is decidable (DEC-CSS-10)

| Selector part | Decidable on a static tree |
|---|---|
| type, `*`, `#id`, `.class`, `[attr]`, `[attr="v"]` on literal values | yes |
| descendant, `>`, `+`, `~` | yes, unless the path crosses an UNKNOWN subtree (then MAY) |
| `:first-child`, `:last-child`, `:nth-child(an+b)` | yes among known siblings; MAY beside an unknown or repeated sibling |
| `:not(<simple>)` | yes when its argument is |
| `:hover :focus :focus-visible :active :visited :checked :disabled ::placeholder ::selection` | enumerated as states (§3.4) |
| `::before ::after` | yes (a generated box; its `content` is limited by the subset) |
| a class or attribute a hole may supply | MAY |

A MAY match is resolved by layering: the definite style first, then each
may-apply rule alone on top of it (linear, not every subset). A check that
passes on the definite style but fails under a may-apply rule is a WARNING
naming the class ("if the class hole holds `danger`: contrast 3.1:1 ...").
Two may-apply rules can fail only TOGETHER (one sets `color`, the other
`background`), and layering one at a time cannot see that; so an element
with two or more may-apply rules that touch the properties a check reads
also gets one UNCHECKED row ("combinations of 3 may-apply rules not
enumerated"), listed in the report. Nothing is passed silently.
Options: **(a) may-apply layering, findings as warnings**; (b) an element
with an open class set is UNCHECKED for every rule a may-apply selector
touches; (c) assume a hole adds no class (unsound: a silent pass).

### 3.3 Cascade, inheritance, custom properties

Origin and importance (the UA sheet, then author normal, then author
`!important`), specificity `(ids, classes + attributes + pseudo-classes,
types + pseudo-elements)` with `:not()` taking its argument's, then source
order across the paired sheets in document order. Inherited properties
(`color`, `font-*`, `line-height`, `letter-spacing`, `word-spacing`,
`direction`, `visibility`, custom properties) flow from the parent's
computed value; the rest take the initial value. `var(--x)` resolves
against the element's inherited custom properties; a cycle or a missing
name without a fallback is invalid at computed-value time (the CSS rule:
the property behaves as `unset`). A custom property set from an UNKNOWN
hole makes every use UNKNOWN.

**The UA sheet** is a fixed table in the a11y module: the HTML standard's
rendering section for the defaults the rules read (`:link` `#0000EE`,
`:visited` `#551A8B`, heading sizes, `body { margin: 8px }`, form controls
focusable, the default focus ring treated as visible). The canvas is
white with black text in the light scheme. In the dark scheme the system
colours (`Canvas`, `CanvasText`, `LinkText`) differ per browser, so a
colour the author leaves to the UA under `color-scheme: dark` is UNKNOWN
(reported, never assumed). A `color-scheme` declaration is the property
on the root or a `<meta name="color-scheme">` in the head (`head=`); the
resolver reads both. A page with neither is
rendered light by browsers even under a dark OS preference, while its
`prefers-color-scheme: dark` rules still apply; the resolver models exactly
that (the classic half-themed page: dark author text on the UA's white).

### 3.4 States (DEC-CSS-13)

Per element: `default`; `hover`, `active` for an element a rule names with
those pseudo-classes (hover and active also hold on every ancestor, as in a
browser); `focus`/`focus-visible` for a focusable element (`a[href]`,
`button`, `input` but hidden, `select`, `textarea`, `summary`, an element
with `tabindex`), with `:focus-within` on its ancestors; `visited` for a
link; `checked` for a checkbox or radio; `placeholder` for an input with a
`placeholder`; `selection` when the sheet styles `::selection`;
`disabled` for a control with a literal or hole `disabled`.

**Combinations.** Two states can hold at once (visited and hover, hover and
active, checked and focus, placeholder and focus), and then the rules of
both apply together: `a:visited{color:X}` with `a:hover{background:Y}`
puts X on Y in a state that neither single state shows. So for each PAIR
of states that can hold together on an element, where each state's rules
touch a property a check reads, the pair is resolved and checked as a
state of its own (about nine states, so at most 36 pairs per element). A
rule that names a longer combination (`:visited:hover:focus-visible`)
enumerates that combination too. Triples no rule names are an UNCHECKED
row, as in §3.2.

WCAG exempts the text and boundaries of an INACTIVE component from 1.4.3
and 1.4.11, so the `disabled` state is not an AA finding; a house rule
reports it as a note (DEC-CSS-13 (a)). `::placeholder` text is text a
user must read, so it is held to 1.4.3 (the slice cites the exact
Understanding passage before pinning the rule). `::selection` is a house
rule (warning).

### 3.5 Variants (DEC-CSS-11)

A variant is one assignment of the media features the paired sheets
mention: `prefers-color-scheme` (light, dark), `prefers-reduced-motion`
(no-preference, reduce), `forced-colors` (none, active), `prefers-contrast`
(no-preference, more), `hover` (hover, none), `orientation`, and the
width axis cut at every `min-`/`max-width` boundary the sheets use, plus
320 CSS px (1.4.10) and 1280. Only features the sheets mention are
enumerated, so a sheet with no media queries has two variants, the 320 and
1280 widths (the other checks read one; reflow reads 320). Display rules
(`display: none`, `visibility: hidden`) are resolved per variant, and a
hidden element is skipped in that variant. The product is capped at 64 variants per page;
past the cap the remaining combinations are UNCHECKED and listed. Contrast
runs in every variant; motion only on the reduced-motion axis; reflow only
at 320.

Options: **(a) enumerate the mentioned features, 64-variant cap**; (b) a
fixed set (light/dark x default/forced) whatever the sheet says; (c) every
feature always (512+ variants, most identical).

## 4. The checks

### 4.1 The criterion table (WCAG 2.2; level; what is checked statically)

| Id | Name | Level | Rule here | Certainty |
|---|---|---|---|---|
| 1.4.3 | Contrast (Minimum) | AA | text vs its resolved background: 4.5:1, or 3:1 for large text | definite when both colours are KNOWN and the box is in normal flow (§4.2); else heuristic |
| 1.4.6 | Contrast (Enhanced) | AAA | 7:1, or 4.5:1 for large text | definite (a note under `level="AAA"`; not emitted by default) |
| 1.4.11 | Non-text Contrast | AA | a control's identifying boundary (border, or its background against the surrounding one) and the focus indicator vs adjacent colours: 3:1 | heuristic (which part identifies a control is a judgement) |
| 1.4.1 | Use of Color | A | a link in running text that differs from the text around it by colour alone (§4.4) | definite for that pattern; others unchecked |
| 2.4.7 | Focus Visible | AA | every focusable element has a visible indicator in the focus state (§4.5) | definite |
| 2.4.11 | Focus Not Obscured (Minimum) | AA | a `position: fixed`/`sticky` box that can cover focusable content with no `scroll-padding`/`scroll-margin` compensation | heuristic (layout) |
| 2.4.12 | Focus Not Obscured (Enhanced) | AAA | the same, any overlap | heuristic, note |
| 2.4.13 | Focus Appearance | AAA | indicator at least a 2 CSS px perimeter, 3:1 between focused and unfocused pixels | definite for an outline indicator |
| 2.5.8 | Target Size (Minimum) | AA | 24 x 24 CSS px, or the spacing exception; inline targets exempt | definite where the size resolves; else unchecked |
| 2.5.5 | Target Size (Enhanced) | AAA | 44 x 44 CSS px | as above, note |
| 1.4.4 | Resize Text | AA | font size in viewport units only (failure F94); a fixed-height text box with `overflow: hidden` (F69's clipping) | definite / heuristic |
| 1.4.12 | Text Spacing | AA | a fixed-height text box that clips when line-height 1.5, paragraph spacing 2, letter-spacing 0.12 and word-spacing 0.16 (times the font size) are applied | heuristic |
| 1.4.10 | Reflow | AA | at the 320 CSS px variant: a fixed or minimum width over 320 px on a non-table, non-media box; `white-space: nowrap` on long text | heuristic |
| 2.1.1 | Keyboard | A | content revealed by `:hover` with no matching `:focus`/`:focus-within` reveal (a keyboard user cannot reach it) | heuristic |
| 1.4.13 | Content on Hover or Focus | AA | content revealed by `:hover`/`:focus` in pure CSS: it is hoverable and persistent, but not dismissible (no Escape without script) | heuristic |
| 2.2.2 | Pause, Stop, Hide | A | an infinite `animation` (more than 5 s) needs a pause control, which CSS cannot show: a warning. Dead until `@keyframes` is admitted (§9): without it no animation runs | heuristic, later |
| 2.3.1 | Three Flashes or Below Threshold | A | `@keyframes` alternating luminance faster than 3 Hz over a large area | later (§9; `@keyframes` is outside the subset today) |
| 2.3.3 | Animation from Interactions | AAA | every animation and transition neutralised under `prefers-reduced-motion: reduce` | definite, note |
| 1.3.4 | Orientation | AA | an element `display: none` (or a `transform: rotate` of the page root) under one `orientation` value and shown under the other (§4.7) | heuristic |

The AAA rows are notes, and only under `level="AAA"`; at the default
`"AA"` they are counted by the report and not emitted (§6.1).

House rules, not WCAG criteria, each a warning or note and configurable:
colour-vision distinguishability (§4.3), dark-mode completeness (every
element themed in both schemes, §3.3), forced colours (§4.5), a minimum
body text size and line height (1.4.8 is the AAA neighbour), RTL logical
properties (§4.7), `::selection` and `disabled` contrast.

The HTML-side rows are §4.8.

### 4.2 Contrast arithmetic (DEC-CSS-12)

- **Relative luminance**: `L = 0.2126 R + 0.7152 G + 0.0722 B` over the
  linearized sRGB channels (`c / 12.92` at or below 0.04045, else
  `((c + 0.055) / 1.055) ^ 2.4`). **Ratio**: `(L1 + 0.05) / (L2 + 0.05)`,
  L1 the lighter.
- **8-bit, tabled.** Colours are 8-bit after canonicalization and after
  compositing (rounded to nearest, which is what an 8-bit pipeline
  displays), so the linearization is a 256-entry table of constants
  generated once and checked in with its generator. No `pow` at check time:
  the result is bit-identical on Linux, macOS and MSVC, in the VM and native.
  Determinism stops at contrast: CVD simulation, Lab and ΔE00 need `pow`,
  `cbrt`, `atan2`, `cos` and `exp`, which may differ in the last bit between
  libm builds. Those verdicts compare with a guard band: a ΔE00 within
  0.01 of the threshold is reported as a borderline warning rather than
  passed or failed, and the K1 goldens are asserted to 1e-9, not
  bit-exactly. A simulated colour is rounded to 8-bit before the table
  lookup of §4.3's contrast re-check, and a channel within 1e-6 of a .5
  rounding boundary makes that verdict borderline too.
- **Thresholds are exact.** WCAG gives no rounding: 4.499:1 fails 4.5:1. The
  comparison is `L1 + 0.05 >= k * (L2 + 0.05)`, never a rounded ratio, and
  a message prints the ratio TRUNCATED to two decimals, so a failing ratio
  never reads as the threshold (4.47:1 for `#777777` on `#ffffff`, not 4.5).
- **Large text**: at least 18 pt (24 CSS px), or 14 pt (18.666... CSS px)
  with `font-weight` 700 or more. Compared exactly: `px >= 24`, or bold and
  `3 * px >= 56`. Font sizes resolve through `em`/`rem`/`%` from a 16 px
  root (a user's larger default only raises sizes).
- **Background**: the nearest ancestor-or-self background colour, with every
  semi-transparent layer and every `opacity` below 1 composited in order
  down to the canvas (in sRGB-encoded space, as browsers blend). The text
  colour's own alpha composites over that. This is the painted background
  only for a box in normal flow: a box with `position: absolute`/`fixed`,
  a negative margin or a `transform` on it or an ancestor between it and
  the background may sit over something else, so its pair is HEURISTIC (a
  warning, not an error).
- **Gradients**: checked at every stop and at 64 samples per segment (the
  luminance of an interpolated colour is not monotonic in general), the
  worst result reported as HEURISTIC (the text may not overlap the worst
  sample). **Images** (`url()` backgrounds, which only a
  literal `@stylesheet` admits) make the pair UNKNOWN. `text-shadow` is ignored
  (it can only help, and WCAG does not credit it reliably).
- **APCA** (DEC-CSS-14): an opt-in second opinion, notes only. APCA was
  proposed for WCAG 3, but current WCAG 3 drafts name no contrast algorithm;
  it is not part of any W3C Recommendation, and its constants have changed
  between versions. It lives only in the tool module, never in the runtime
  `color`, and is blocked unless its licence is compatible with the tool's
  GPL-2.0-or-later (the slice records the version and licence it
  implements). The notes print `Lc` and the bronze-level target for the
  text's size and weight.

Options for DEC-CSS-12: **(a) the above (8-bit table, exact compare,
truncated display, stops + samples for gradients)**; (b) floating `pow`
per channel (platform `libm` may differ in the last bit at a threshold);
(c) gradients always UNKNOWN.

### 4.3 Colour-vision deficiency (DEC-CSS-15)

- **Models.** Protanopia and deuteranopia: Viénot, Brettel and Mollon
  (1999): the projection is done in LMS, and the whole transform folds to
  one 3x3 matrix applied in linear RGB. Tritanopia: Brettel, Viénot
  and Mollon (1997), two half-planes (the single-plane form is poor for
  tritan). Achromatopsia: luminance only (`Y` from §4.2). Anomalous
  trichromacy (Machado, Oliveira and Fernandes 2009, severity 0..1) is a
  later option: the dichromat is the worst case of each type.
- **Distinguishable** means CIEDE2000 ΔE00 of at least 10 between the two
  simulated colours (a house threshold, configurable). A pair that is
  also text on its background is re-checked for §4.2 contrast on the
  SIMULATED colours (protanopia darkens reds a lot), as a house warning.
- **Which pairs must stay distinguishable.** No criterion says which colours
  carry meaning, so the pairs are: (1) automatic: a link and the text around
  it (§4.4), each state of a control and its default state, and sibling
  rules of one selector family that differ only in colour declarations
  (`.status-ok`, `.status-error`), as WARNINGS (a heuristic); (2) declared:
  a `@stylesheet` keyword `distinct=[["--ok", "--warn", "--error"], ...]`
  (carried into the expansion as `css.literal`'s `distinct=`, §2.2) naming
  custom properties whose resolved colours must stay pairwise
  distinguishable under every model, as WARNINGS by default (a house
  rule, §6.1), raisable to errors by the setting (`@a11y[cvd="error"]`).
  (Chart series colours are declared this way.)

Options: **(a) the above: Viénot 1999 / Brettel 1997 / luminance, ΔE00 >= 10,
declared groups plus heuristic pairs**; (b) Machado 2009 at severity 1.0 for
all three types (one matrix family, weaker for tritan); (c) simulation as a
report only (`--a11y-report` renders the palette under each model), no
diagnostics.

### 4.4 1.4.1 Use of Color (DEC-CSS-16)

The failure is F73 (links not visually evident without colour vision);
the decidable case is the sufficient technique G183: a link inside running
text
(an `a[href]` with text siblings in a block) whose computed style differs
from the surrounding text only in colour (no underline, border, weight,
style or background difference) passes only if (i) the link and text
colours have 3:1 contrast with each other and (ii) the link gains a
non-colour cue on hover and on focus. Otherwise an error. Every other
colour-only signal (a red status dot) needs the meaning of the content,
which the analysis does not have; the declared groups of §4.3 cover the
colours, and the rule reports "colour may be the only cue" as a note when
the elements of a declared group carry no text or icon child that differs.

Options: **(a) G183 as an error, the rest notes**; (b) every link without
an underline an error (stricter than WCAG; G183 is a sufficient technique,
not a rule); (c) notes only.

### 4.5 Focus and forced colours (DEC-CSS-17)

- **2.4.7**: in the focus state (`:focus-visible` preferred, `:focus`
  otherwise), the element's computed outline, border, box-shadow, background
  or text decoration must differ from the default state, and the difference
  must be VISIBLE: `outline: none`/`0` with nothing else changed is an
  error; a change whose colours are within 1.1:1 of the unfocused pixels
  is an error (1.1:1 is a house threshold for "not visible", configurable). The UA's default ring counts as visible.
- **1.4.11 on the indicator**: an outline's colour against the background
  it sits on (outside the element, so the PARENT's background), 3:1.
- **2.4.13 (AAA note)**: an outline at least 2 CSS px wide, solid, with 3:1
  between its colour and the unfocused pixels it replaces.
- **2.4.11**: a fixed or sticky box (a header) plus focusable content in the
  scrolling flow, and no `scroll-padding-top`/`scroll-margin-top` at least
  its height: a warning.
- **Forced colours** (`forced-colors: active` variant): the browser forces
  `box-shadow` to `none` and repaints colours with system colours, so an
  indicator made only of a box-shadow or a background change disappears; a
  warning suggesting `outline: 2px solid transparent` (forced colours paint
  it). A control whose boundary is only a background colour loses it too.
  `forced-color-adjust: none` on a large box is a note.

Options: **(a) the above (2.4.7 and 1.4.11 errors, 2.4.11 and forced colours
warnings, 2.4.13 note)**; (b) forced colours as errors (no WCAG criterion
names them); (c) 2.4.11 omitted until a layout engine exists.

### 4.6 Target size (DEC-CSS-18)

A target is a focusable or clickable element (`a[href]`, `button`,
`input`, `select`, `summary`, `[role=button]`, `label` of a control). Its
size is decidable when its box resolves: explicit `width`/`height` or
`min-*`, or `inline-block`/`block` with `padding` + `line-height` (or
`font-size` x the UA's `normal` 1.2) + border. Exceptions applied: inline
(a link in a sentence: exempt), user-agent control (an unstyled native
control: exempt), and spacing (a 24 px diameter circle centred on each
undersized target's bounding box intersects no other target and no other
undersized target's circle; decidable only between siblings in a flex row
with a known `gap`). The equivalent and essential exceptions are not
credited by the analysis: a waiver states them. Anything else is
UNCHECKED. 2.5.8 failures are errors
when the size is definite, 2.5.5 is a note.

Options: **(a) the computable subset, the rest unchecked**; (b) a warning
whenever a target has no explicit size; (c) defer to a layout engine
(later).

### 4.7 Text, reflow, motion, RTL (DEC-CSS-19, DEC-CSS-20)

- **1.4.4**: a `font-size` whose value scales only with the viewport
  (`vw`, `vh`, `vmin`, `vmax`, or `calc`/`clamp` with no `rem`/`em`/`%`/`px`
  term) is an error (F94). A text-bearing box with a fixed height in `px`
  and `overflow: hidden` is a warning (it clips at 200%).
- **1.4.12**: the same box re-resolved with the four spacing overrides: a
  warning when its content would need more height. Text content is not
  known, so the rule is the presence of the fixed height, not a measured
  overflow.
- **1.4.10**: in the 320 px variant, a box with a resolved `width` or
  `min-width` over 320 px that is not a `table`, `pre`, `img`, `video` or
  `canvas` (the two-dimensional exception): a warning. (A missing viewport
  meta is not a 1.4.10 failure, which is judged by zooming a 1280 px
  window; it is a house rule of §4.8.)
- **1.3.4**: an element hidden under one `orientation` value and shown
  under the other, or a rotation of the page root under one value: a
  warning (the "essential" exception is a waiver).
- **Motion**: every `animation`/`transition` that is not cancelled
  (`none`, duration 0) under `prefers-reduced-motion: reduce` is a 2.3.3
  note; an infinite animation is a 2.2.2 warning ("needs a pause
  control"). Flash analysis (2.3.1) waits for `@keyframes` (§9).
- **House rules (DEC-CSS-20)**: body text at least 16 px and line height at
  least 1.5 (notes, configurable); a page or element with `dir="rtl"`, or
  `lang` of a right-to-left script, whose rules use physical properties
  (`margin-left`, `padding-right`, `left`, `float: left`, `text-align:
  left`, `border-left`) gets a note naming the logical twin
  (`margin-inline-start`); dark-mode completeness: when a sheet has a
  `prefers-color-scheme: dark` block, an element whose colours resolve only
  from the light rules gets a warning in the dark variant.

DEC-CSS-19 options: **(a) the list above at the stated severities**; (b)
the text and reflow heuristics as notes only; (c) only F94 now, the rest
with a layout engine. DEC-CSS-20 options: **(a) the house rules as notes and
warnings, each a setting**; (b) none (WCAG only); (c) house rules as errors.

### 4.8 HTML-side checks (DEC-CSS-21)

These need the tree, not the cascade, and run in the same pass (one walk,
one report). They are the HTML-side checks the user's comment on #1502
assigns to the html library (#56) and to "this pass", hosted here because
one extractor and one report serve both.

| Id | Level | Rule | Certainty |
|---|---|---|---|
| 1.1.1 Non-text Content | A | `img` with an `alt` (empty marks decoration); `input type=image` with `alt`; an `svg` with `role="img"` needs a name | definite |
| 2.4.2 Page Titled | A | `document`'s title non-empty when literal | definite |
| 3.1.1 Language of Page | A | `<html lang>` present and a well-formed BCP 47 tag | definite |
| 3.1.2 Language of Parts | AA | a `lang` on a part is well-formed (which text is foreign is not decidable) | definite (well-formedness only) |
| 1.3.1 Info and Relationships | A | a form control has a label (`label for=` an existing id, a wrapping `label`, `aria-label`, `aria-labelledby` naming existing ids); `aria-describedby`/`-labelledby` IDREFs exist | definite |
| 1.3.1 Info and Relationships | A | a `table` with no `th` (a layout table is not decidable), `scope` missing where both axes have headers; `ul`/`ol` children other than `li`, `script`, `template` | heuristic |
| 3.3.2 Labels or Instructions | A | as the label rule (one finding, both ids) | definite |
| 4.1.2 Name, Role, Value | A | a `button` and an `a[href]` have an accessible name (text, `aria-label`, an `img` child's `alt`); a `role` is a WAI-ARIA 1.2 role; `aria-*` attributes are allowed on the role and their literal values are valid | definite (a `{}` text child counts as a name) |
| 4.1.2 / ARIA in HTML | A | no role that contradicts the element; ARIA where a native element exists (`div role=button`) is a note | definite / note |
| 2.5.3 Label in Name | A | a literal `aria-label` contains the literal visible text | definite |
| 2.4.4 Link Purpose (In Context) | A | link text that is only "click here", "here", "more", "read more" (a fixed list) | heuristic |
| 2.4.1 Bypass Blocks | A | a page with a `nav` or a `header` has a `main` (landmarks are a sufficient technique) | heuristic |
| 2.4.3 Focus Order | A | a positive `tabindex` (F44) | heuristic |
| 2.1.1 Keyboard | A | an `on*` handler (`raw_attr`) on a non-focusable element with no `tabindex` and role | heuristic |
| 1.3.5 Identify Input Purpose | AA | an `autocomplete` value is a valid HTML autofill token | definite |
| 1.3.5 Identify Input Purpose | AA | an `input` of type `email`/`tel`, or a `name` that names personal data, with no `autocomplete` (whether the field is about the user is not decidable) | heuristic |
| (best practice) | - | headings do not skip a level, one `h1` per page | note |
| (house rule) | - | the page has a viewport meta, and its `content` holds no `user-scalable=no` and no `maximum-scale` below 2 (the second is a 1.4.4 risk: it blocks pinch zoom on phones) | warning |

4.1.1 Parsing is obsolete and removed in WCAG 2.2: duplicate ids are not
reported under it, but a duplicate id that an IDREF names is a 1.3.1
finding (the reference is ambiguous).

**The `html` library change.** `document()` cannot pass 3.1.1 today. It
gains a `lang` parameter (no default: a page's language is a fact the
author states) and writes `<meta name="viewport" content="width=device-width,
initial-scale=1">` always. A required keyword-only parameter exists today
(docs/lang/README.md). It is a breaking change: every in-tree caller
(`git grep 'html\.document('` at the slice's base) is updated in the same
slice, with a NEWS bullet. Options: **(a) `document(title, body, *, lang,
head=[])` with `lang` required**, in the same slice as LOOK's G3 `head=`;
(b) `lang="en"` by
default (silently wrong for a Finnish page, and the check cannot tell);
(c) leave `document` alone and let the check report every page.

## 5. Where it runs (DEC-CSS-7, -8, -9)

### 5.1 The pass (DEC-CSS-7)

After the recording check in `lang_front_end` (`src/velo/main_lang.c`),
which already reports into one diagnostic list and applies the
`--warnings-as-errors` policy. Two parts:

1. **The extractor** (C, the driver; tool): walks the checked, expanded
   PROGRAM and builds PAGE FACTS (§5.2) as plain records.
2. **The a11y module** (`modules/a11y/a11y.velo`, a two-stage
   `VELO_APPS_VELO_MODULES` row, emitted to C and linked into `velo`, as the
   shell is): takes the facts, parses the sheets with the stdlib `css`
   parser, resolves (§3), runs the rules (§4), returns findings. The driver
   turns them into diagnostics at their source positions.

**The hook.** `lang_front_end` drops the recorded types right after the
check and reports the diagnostic list itself; the pass runs between the
two, on the PROGRAM and the still-held type info (the extractor needs a
call's resolved callee and a const's value), and appends to the list before
it is reported. **The seam** to the velo module is the linked-module table
(`velo_apps_linked_module`): the driver hands the facts over as one
serialized text in a fixed line format (`velo-page-facts 1`, the pattern
of LOOK's structure text), and the module returns findings in the same
way; no C struct crosses the boundary.

Both backends get one verdict: the pass runs once, before either backend,
and puts nothing into the program. `velo_stage1` has no linked modules, so
it skips the pass; it compiles only the tool's own modules, which build no
pages. Cost: the module is native code; the bounds are caps, not fuel:
20000 elements per page, LOOK's sheet caps (2000 rules, 64 declarations per
rule), 64 variants; past a cap the rest is UNCHECKED and listed. Rules are
bucketed by their rightmost compound's id, class and tag (browsers' trick),
so matching is near-linear. The slice measures a 2000-element page with a
2000-rule sheet and records the time beside the check's own. No incremental
cache in v1; the `--attach` daemon (which keeps a checked program) can cache
facts by hash later.

Options: **(a) a driver pass: C extractor plus a velo-written tool module**;
(b) all in C inside `typecheck.c` (the colour and CSS logic written twice:
the runtime `css`/`color` in velo and the checker in C); (c) inside the
macros: `@template(look=)` checks its own literal against its look (sees no
ancestor background, no composed component, and spends sub-VM fuel); (d) a
separate command only (`velo --a11y-check`), no compile-time diagnostics.

### 5.2 What is static (DEC-CSS-8)

The extractor recognizes the `html` builder calls by a table (the tag
constructors, `element`, `Element(...)`, `attr`, `raw_attr`, `flag`,
`cls`, `id`, `text`, `add`, `extend`, `html.text`, `html.raw`,
`html.Text`, `html.Raw`,
`document`), so an expanded `@template` and a literal builder chain are the
same thing. It follows: literals; `const`s; a call to a task whose body is
one `return <static expression>` (its parameters bound to the call's
arguments when those are static, else UNKNOWN), to a depth of 16; a
`{node}`/`add`/`extend` argument that is one of those; a `List` literal.
It stops at: a variable mutated by statements (`t.add(...)` in a loop),
a comprehension, a branch (`if` choosing between trees: both arms could be
followed later), a parameter of the page task. A stop yields an UNKNOWN
subtree (or attribute value), reported once per site. `html.Raw` content is
UNKNOWN (it is markup the program trusts, not markup the program states).

PAGE ROOTS: a `document(...)` call, and a template or chain whose root is
`html`. A component (a task returning an `Element`) is checked inside every
page that reaches it; one reached by no page gets the HTML-side checks only,
its CSS checks UNCHECKED ("no page reaches this component").

A test of the table: a gate case that fails when `html.velo` gains a
builder method the table does not name.

Options: **(a) the above**; (b) templates only (builder chains are
UNKNOWN); (c) also both arms of an `if`, as two variants of the page (more
coverage, more variants; a later widening of (a)).

### 5.3 Which sheets a page uses (DEC-CSS-9)

A page's sheets are found in its own tree: a `<style>` whose text is
`css.render(X)` (or a `{css}` hole) where X resolves statically to a
`css.literal("...", ...)` call with a literal text (`@stylesheet`, or `@look` once L1 builds it), in
document order. A `<link rel="stylesheet">` is opaque; the program pairs it
by naming the sheet in a decorator on the page task, `@a11y_sheets[site]`
(an `Ident` of a `const` or zero-parameter task holding the sheet). A page
with a link the program did not pair gets its CSS checks UNCHECKED, listed.

Options: **(a) found in the tree, plus the explicit decorator for a linked
sheet**; (b) explicit only (every page names its sheets); (c) every sheet in
the program applies to every page (wrong for a multi-site program).

## 6. Diagnostics, waivers, report (DEC-CSS-22..24)

### 6.1 Message and severity (DEC-CSS-22)

```
home.velo:14:12: error: contrast 4.47:1 for <p class="muted"> (#777777 on #ffffff, 16px, normal weight) needs 4.5:1 [WCAG 2.2 1.4.3 AA; light; default state]
  home.velo:3:5: note: color from `.muted` (site sheet, line 7); background from `body` (line 2)
```

The position is the element's own: for a builder call, the call; for a
template element, its line and column inside the literal. That needs a step
in A1: `htmltemplate` today builds its expansion nodes with no `pos`, so
reify gives every node the invocation's position (`ast.velo`'s
`SourcePos`). A1 stamps each element's node with the literal's `Str`
position plus the element's offset (as the macro already computes "line N
of the template" for its own errors). A second note points at the
declaration that set each colour. The numbers are always printed.

Severity = level x certainty:

| | definite | heuristic | unchecked |
|---|---|---|---|
| A, AA | error | warning | (report; one summary note per compile) |
| AAA | note | note | report only |
| house rule | its setting (warning or note) | note | report only |

The project setting is a module decorator on the entry module,
`@a11y[level="AA"]` (`"A"`, `"AA"`, `"AAA"`, `"off"`), with keywords for
the house rules (`cvd`, `apca`, `min_font`, `rtl`). The level is the
highest level REPORTED: under `level="AA"`, AAA findings are not emitted at
all (the report still counts them), so `--notes-as-errors` does not fail a
build on AAA; `level="AAA"` emits them as notes. `--warnings-as-errors`
and `--notes-as-errors` promote as for any diagnostic. The unchecked items
are not diagnostics; one summary note appears per compile only when
something was unchecked (`a11y: 7 checks could not be decided statically;
velo --a11y-report lists them`), and `@a11y[unchecked="quiet"]` drops it.

**The default and the migration.** With no `@a11y` decorator the level is
`"AA"`: the user asked for the checks to be the compiler's. The pass then
runs on today's pages, and every `document()` page fails 3.1.1 until K2
gives it a `lang`. So the order is: K2 updates every in-tree caller
(§4.8) first; A1 lands with the default on and the in-tree pages passing;
each later slice that adds a rule fixes or waives the in-tree pages it
flags, in the same commit.

Options: **(a) the table, a module decorator for the setting, `"AA"` by
default**; (b) every
finding a warning (nothing breaks a build); (c) a CLI flag as the setting
(not in the source, so a build differs by who runs it).

### 6.2 Waivers (DEC-CSS-23)

`@a11y_waive["1.4.3", "p.muted", "brand grey, approved in design review
2026-11"]` on a task (applies to the elements its trees build) or on a
module (`META_POS_MODULE`, as `@deprecated`). The second argument is a
selector over the element tree (the same matcher); the reason is required
and non-empty. A waiver that matches no finding is a warning (stale). The
report lists every waiver with its reason. A model-written look carries no
waiver (§7). Options: **(a) the decorator**; (b) a comment pragma in the
literals (`<!-- a11y-waive ... -->`, `/* a11y-waive ... */`): `@template`
drops comments, so the macro would have to carry them through the
expansion; (c) a separate waiver file.

### 6.3 The report (DEC-CSS-24)

`velo --a11y-report <prog.velo>` (no run; a `cli_options.spec` row, and
the slice checks that the spec takes an optional value for `=json`) prints, per page and variant, the
rules checked and passed (counts), every failure, every UNCHECKED item
with its reason (a class hole, an image background, an unpaired link, a
cap), and every waiver. `--a11y-report=json` for tooling. The CVD palette
view (each declared group under each model, the hex values and ΔE00) is a
section of it. Options: **(a) a driver flag, text and JSON**; (b) a
companion program `veloa11y` (two programs for one act, LOOK's DEC-LOOK-7
argument); (c) only the per-compile diagnostics.

## 7. The restyle feedback loop (#1529, #1530) (DEC-CSS-25)

`velo --restyle` (DEC-LOOK-7 (a)) already loads and checks the program,
finds the look's member templates, and validates the model's reply with
`css.parse`. Here it also runs the a11y pass with the CANDIDATE sheet in
place of the look's current one, over every page that uses the look (the
driver has the program, so the pages and their composition are known).
A finding is fed back and gates the look only when the model can fix it:
a CSS-side finding (§4.1, never the HTML-side rows of §4.8) whose
provenance includes a declaration of the candidate sheet. Provenance
decides: a finding with a candidate declaration in its provenance gates
even when the page also failed without the look (the look set a colour
that still fails). A finding with no candidate declaration in its
provenance (a missing `alt`, another sheet's colour) is the program's own:
it is reported by the compile as usual and never refuses a look. Each gating error finding becomes a line of the repair turn
(DEC-LOOK-10 (a), at most two repair turns, through #1530's agent layer):

```
contrast 3.45:1 for p.muted (#8a8a8a on #ffffff, 16px) needs 4.5:1 (WCAG 2.2 1.4.3); variant light
.btn:focus-visible sets outline: none with no other change (WCAG 2.2 2.4.7)
```

A look that still has gating error findings after the last turn is REFUSED with
the findings, and nothing is written (the issue: an AI look is accessible
by construction). The look cannot waive: a waiver lives in the program, and
`@a11y_waive` covering an element suppresses that finding in the repair
turn too. The system prompt (LOOK §5.3) states the targets (AA contrast in
both schemes when the instructions ask for a dark mode, a visible focus
indicator, 24 px targets) so the first answer usually passes.

**Privacy.** A finding line holds a tag, classes and ids (already in the
structure LOOK sends), the model's own colours and lengths, and a criterion
id. No text, hole value, path or task name (the HTML-side rows, the only
ones that read literal text, such as 2.5.3 and 2.4.4, are never sent). LOOK §7's list grows by "the
a11y findings of the model's own sheet"; L2 states it.

Options: **(a) findings as repair-turn lines, a still-failing look refused**;
(b) the look is written with the findings left as compile warnings; (c) no
a11y in restyle (the compile reports after the fact).

## 8. Testability

- **Golden numbers** (the runtime `color` module, parity cases through
  `assert_codegen`, so the VM and native agree; computed with the formula of
  §4.2 by an independent script, recorded with the doc):

  | Pair | Ratio (truncated) | Verdict |
  |---|---|---|
  | `#777777` on `#ffffff` | 4.47 | fails 1.4.3 normal text |
  | `#767676` on `#ffffff` | 4.54 | passes 1.4.3 normal text |
  | `#959595` on `#ffffff` | 2.99 | fails 3:1 (large text, 1.4.11) |
  | `#949494` on `#ffffff` | 3.03 | passes 3:1 |
  | `#595959` on `#ffffff` | 7.00 | passes 1.4.6 (7.0047) |
  | `#0000ee` on `#000000` | 2.23 | the UA link colour on a dark page: fails |
  | `#ff0000` on `#ffffff` | 3.99 | large text only |
  | `#000000` on `#ffffff` | 21.00 | the maximum |

  Boundary twins for every size rule: 24 px vs 23.99 px, bold 18.67 px vs
  18.66 px, a 24 x 24 target vs 23 x 24. CVD goldens (each model on the
  primaries, a red/green status pair that fails deuteranopia and passes with
  a blue/orange pair) computed by an independent implementation, recorded
  with its name and version.
- **Fixture pages**: `tests/lang_cases/a11y/*.velo`, each a page plus a
  sheet with an expected diagnostic list, through a new runner
  (`test_lang_a11y`, the expected text pinned). One fixture per row of
  §4.1 and §4.8, a passing twin beside each failing one, and the UNKNOWN
  cases (a class hole, an image background, a statement-built subtree, an
  unpaired link) pinned as reported, never passed.
- **Both backends**: a system row runs `velo prog.velo` and
  `velo --emit-c prog.velo` on a failing page and pins the same refusal.
- **Teeth**: each rule's row reverted with `tools/teeth_run.sh` must turn its
  failing fixture green (and so fail the test).
- **The restyle loop**: `--model fake:<file>` with a reply that fails 1.4.3,
  then a passing one, pins one repair turn and its finding line; a reply
  that fails three times pins the refusal and that nothing was written.
- Each new stdlib `.velo` file: the census pair by hand, ASan parity on its
  shapes.

## 9. Phasing

| Slice | What | Milestone | Needs |
|---|---|---|---|
| **K1** | stdlib `color` (runtime): `Color`, parse of the subset's colour syntaxes, the luminance table and its generator, `contrast(a, b)`, `has_contrast(a, b, ratio)`, compositing, CVD models, ΔE2000 (goldens to 1e-9, §4.2); parity goldens (§8) | 0.1.5 | - |
| **K2** | `html.document(..., lang=, head=)` + the viewport meta: one slice with LOOK's **G3** (DEC-CSS-21, DEC-LOOK-14) | 0.1.5 | - |
| **S1** | `css` values, the property table, `css.parse` (strict and `allow_url`), `CssError`, the builder, `render`/`render_style` (the "#1502" row of LOOK §9, which LOOK's **L1** waits for) | 0.1.6 | K1 |
| **S2** | `@stylesheet` with `${}` slot holes and the literal level; the `{css}`/`{style}` markers in `htmltemplate` (the §2.7 rows admitted, one per row) | 0.1.6 | S1 |
| **A1** | the extractor, the `a11y` two-stage module, the diagnostics plumbing, `@a11y`, `@a11y_waive`, `--a11y-report`; the HTML-side checks of §4.8 (no CSS needed) | 0.1.6 | K2 (lang) |
| **A2** | the resolver (§3): selectors, cascade, var(), the UA table, states, variants; report-only until A3 | 0.1.6 | S2, A1 |
| **A3** | contrast (1.4.3, 1.4.6, 1.4.11), G183 (1.4.1), CVD with declared groups, dark-mode completeness | 0.1.6 | A2, K1 |
| **A4** | focus (2.4.7, 2.4.11, 2.4.13), forced colours, target size (2.5.8, 2.5.5) | 0.1.6 | A3 |
| **A5** | text and reflow (1.4.4, 1.4.12, 1.4.10), 1.4.13 and the 2.1.1 hover-only reveal, motion (2.3.3, 2.2.2), orientation, RTL notes | 0.1.6 | A2 |
| later | APCA (opt-in note first; default only if WCAG 3 adopts it); `@keyframes` and flash analysis (2.3.1); anomalous trichromacy (Machado 2009); both arms of an `if`; a layout engine for reflow, target spacing and 2.4.11; per-property typed setters (DEC-CSS-1 (c)); the JS library (#1502's other half) | 0.2.0+ | - |

Every slice: both backends, parity, ASan parity on new shapes, the census
pair by hand (stdlib `.velo`), naming rows, a NEWS bullet.

## 10. Decisions (DEC-CSS-*)

Each lists options; **(a)** was the recommendation. **Ruled by the user
2026-11-27: every DEC as recommended, (a).** DEC-CSS-21's breaking change
(a required `lang` for `html.document`, every in-tree caller updated in
K2) is tracked as gitea #1535. The DEC-CSS-27 names (`css`, `color`,
`cssliteral`, `@stylesheet`, the `a11y` names) are ruled; each still gets
its naming.md row in the slice that ships it.

- **DEC-CSS-1** value model (§2.1): **(a) a typed tree (`Stylesheet`, `Rule`,
  `Selector`, `Decl`, a `Value` sum) carrying its canonical text, colours
  canonical 8-bit, one property table**; (b) validated text only; (c)
  per-property typed setters now.
- **DEC-CSS-2** construction (§2.2): **(a) `@stylesheet` literal + `css.parse` +
  builder; `@stylesheet` expands to one call of the PUBLIC `css.literal(text,
  holes, distinct=)`, which re-parses the canonical literal at the literal
  level and faults on a refusal**;
  (b) a private callee plus a checker exemption for macro-expanded calls;
  (c) `@stylesheet` expands to a reified builder tree; (d) no literal macro.
- **DEC-CSS-3** `@stylesheet` holes (§2.3): **(a) `${}` in value slots, typed by the
  slot through the property table (`css.color_value`, `css.length_value`),
  `${` refused in strings and comments**; (b) no holes, custom properties via
  `Style`; (c) `{}` with doubled braces.
- **DEC-CSS-4** trust levels (§2.4): **(a) strict (LOOK's subset) for
  `css.parse`/`@look`; literal level for `@stylesheet` and `parse(allow_url=True)`:
  a literal `url()` and `@font-face`; `@import` refused everywhere**; (b)
  one level for all (no `url()` ever); (c) `@stylesheet` admits full CSS.
- **DEC-CSS-5** strings (§2.4): **(a) a CSS string refuses `" ' \ < > &`
  and controls, so rendering needs no escape**; (b) render CSS escapes and
  admit them in `parse`.
- **DEC-CSS-6** the HTML seam (§2.5): **(a) `html.style().text(css.render(s))`
  and `raw_attr("style", css.render_style(st))`; template markers `{css}`
  (`<style>` body) and `{style}` (a whole `style` value); `htmltemplate`
  spells `css.*` without importing it**; (b) new `html` methods taking css
  types; (c) a third module of helpers.
- **DEC-CSS-7** where the checks run (§5.1): **(a) a driver pass after the
  recording check: a C extractor plus the velo-written two-stage
  `modules/a11y`**; (b) all in C in the checker; (c) inside the macros; (d)
  a separate command only.
- **DEC-CSS-8** what is static (§5.2): **(a) templates and builder chains
  through literals, consts and single-return tasks (depth 16); statement-
  built trees, comprehensions, branches and parameters are UNKNOWN**; (b)
  templates only; (c) (a) plus both arms of an `if`.
- **DEC-CSS-9** pairing pages with sheets (§5.3): **(a) `<style>` sheets
  found in the tree, plus `@a11y_sheets[...]` for a linked sheet**; (b)
  explicit only; (c) every sheet everywhere.
- **DEC-CSS-10** a hole that may add a class or attribute (§3.2): **(a)
  may-apply layering, findings as warnings naming the class, and an
  UNCHECKED row for the combinations of two or more may-apply rules**; (b) the
  element UNCHECKED for those rules; (c) assume no class (unsound).
- **DEC-CSS-11** variants (§3.5): **(a) the media features the sheets
  mention, width cut at their boundaries plus 320 and 1280, at most 64
  per page, the rest UNCHECKED**; (b) a fixed set; (c) every feature always.
- **DEC-CSS-12** contrast arithmetic (§4.2): **(a) 8-bit colours, the
  256-entry table, exact threshold comparison, truncated display, gradient
  stops plus 64 samples per segment, images UNKNOWN**; (b) floating `pow`;
  (c) gradients always UNKNOWN.
- **DEC-CSS-13** states (§3.4): **(a) default, hover, active, focus/
  focus-visible, visited, checked, placeholder (1.4.3), selection (house
  warning), disabled (exempt by WCAG; a house note); every pair of states
  that can hold together and whose rules touch a checked property resolved
  as a state of its own, a longer combination when a rule names it, other
  triples UNCHECKED**; (b) disabled held to
  1.4.3 as an error (stricter than WCAG); (c) default and focus only.
- **DEC-CSS-14** APCA (§4.2): **(a) opt-in (`@a11y[apca=True]`), notes
  only, the version and licence recorded by the slice**; (b) not at all
  until WCAG 3 is a Recommendation; (c) on by default as warnings.
- **DEC-CSS-15** colour-vision deficiency (§4.3): **(a) Viénot 1999
  (protan, deutan), Brettel 1997 (tritan), luminance (achromatopsia);
  ΔE00 >= 10 with a 0.01 borderline band; declared `distinct=` groups and
  heuristic pairs as warnings (house rule, raisable to errors)**; (b) Machado 2009 at severity 1.0 for all;
  (c) a report view only.
- **DEC-CSS-16** 1.4.1 (§4.4): **(a) a colour-only link in running text
  (F73) is an error unless it meets G183, other colour-only signals
  notes**; (b) every non-underlined link an
  error; (c) notes only.
- **DEC-CSS-17** focus and forced colours (§4.5): **(a) 2.4.7 and the
  indicator's 1.4.11 as errors, 2.4.11 and forced colours as warnings,
  2.4.13 a note**; (b) forced colours as errors; (c) 2.4.11 omitted.
- **DEC-CSS-18** target size (§4.6): **(a) the computable subset with the
  inline, user-agent and sibling-spacing exceptions; the rest UNCHECKED**;
  (b) a warning for every target with no explicit size; (c) defer to a
  layout engine.
- **DEC-CSS-19** text, reflow, motion (§4.7): **(a) F94 error; fixed-height
  clipping, text spacing, reflow at 320, 1.3.4, the hover-only reveal
  (2.1.1) and the non-dismissible reveal (1.4.13) warnings; 2.2.2 a
  warning once `@keyframes` exists; 2.3.3 note; 2.3.1 later**; (b) all heuristics as notes; (c) only F94 now.
- **DEC-CSS-20** house rules (§4.7): **(a) minimum body size and line height,
  RTL logical properties, dark-mode completeness, `::selection`: notes or
  warnings, each a setting**; (b) WCAG only; (c) house rules as errors.
- **DEC-CSS-21** HTML-side checks and `document()` (§4.8): **(a) §4.8's
  table in the same pass; `document(title, body, *, lang, head=[])` with a
  required `lang` (a breaking change: every in-tree caller updated, a
  NEWS bullet) and an always-written viewport meta, in LOOK's G3
  slice**; (b) `lang="en"` by default; (c) `document` unchanged.
- **DEC-CSS-22** severity and setting (§6.1): **(a) level x certainty
  (A/AA definite errors, heuristics warnings, AAA notes), the setting a
  module decorator `@a11y[level=...]` defaulting to `"AA"` (findings above
  the level not emitted), one summary note when anything is unchecked**; (b) everything a warning; (c) a CLI flag as the setting.
- **DEC-CSS-23** waivers (§6.2): **(a) `@a11y_waive[criterion, selector,
  reason]` on a task or module, the reason required, a stale waiver a
  warning**; (b) comment pragmas in the literals; (c) a waiver file.
- **DEC-CSS-24** the report (§6.3): **(a) `velo --a11y-report <prog>`, text
  and `=json`, with the CVD palette view**; (b) a companion program; (c)
  diagnostics only.
- **DEC-CSS-25** restyle (§7): **(a) CSS-side error findings the candidate
  sheet causes become repair-turn lines; a look still failing after the
  last turn is refused, nothing written; findings the page has without the
  look never gate it; the privacy list grows by the findings**; (b) written with the
  findings as warnings; (c) no a11y in restyle.
- **DEC-CSS-26** phasing (§9): **(a) K1 and K2 (with G3) in 0.1.5; S1, S2,
  A1-A5 and R1 in 0.1.6 in §9's order; APCA default, flash analysis, a
  layout engine later**; (b) everything in 0.1.6; (c) the CSS library in
  0.1.6, the checks in 0.2.0.
- **DEC-CSS-27** names (candidates, each vetted against naming.md; R9
  modules lowercase single words, R3 snake_case callables, R5 attributes,
  R2 CapWords types): **(a) runtime modules `css` and `color`; `@stylesheet` in its
  own module `cssliteral` (the `htmltemplate` precedent, DEC-HTML-26: an app
  that only builds or parses sheets does not merge `ast`). The macro is
  `stylesheet`, not `css`: the expansion spells `css.literal`, so the
  caller must `import css` (the DEC-HTML-9 precondition), and a macro
  imported as `css` would shadow that module (a dotted `@cssliteral.css`
  invocation is unproven, html-design §2.6). Types
  `Stylesheet Item Media MediaQuery Rule Selector Compound Combinator
  AttrSel Pseudo Decl Style Value Keyword Length Percent Number Quoted Call
  VarRef Values LengthPercentage Unit CssError`, `color.Color`;
  `css.parse(text, *, allow_url=False)`, `css.literal`, `css.render`,
  `css.render_style`, `css.color_value`, `css.length_value`, the builder
  (`rule`, `decl`, `sheet`, `px`, `rem`, `rgb`, `hex`, `ident`, `string`);
  `color.contrast(a, b) -> float`, `color.has_contrast(a, b, ratio) ->
  bool` (R5's `has_` predicate), `color.composite(top, under)`,
  `color.simulate(c, deficiency)`, `color.delta_e(a, b)` (CIEDE2000);
  template markers `{css}`/`{style}`; `@stylesheet` keyword `distinct=`;
  decorators `@a11y` (keywords `level`, `cvd`, `apca`, `min_font`, `rtl`,
  `unchecked`), `@a11y_waive`, `@a11y_sheets`; flag `--a11y-report`; tool
  module `modules/a11y`. `a11y` is a numeronym, against R3's "velo-original
  names spell words out"; it is kept because it is the field's own
  established term (as `i18n`), short where it repeats in five names, and
  (c) is the spelled-out alternative. Two-word kwargs (`allow_url`,
  `min_font`) follow the `allow_code`/`max_depth` precedent (R130)**; (b)
  as (a) but the macro inside `css` itself (`from css import
  stylesheet`; every `import css` then merges `ast`); (c) `colour` (British, against CSS's own
  spelling) and `accessibility` spelled out (`@accessibility`,
  `--accessibility-report`).
- **DEC-CSS-28** subset additions (§2.4): **(a) the css library widens
  LOOK's strict subset by `:focus-within`, `:link`, `::selection`, the
  `forced-colors` and `prefers-contrast` features, and the `color-scheme`,
  `forced-color-adjust`, `position`, `scroll-padding-*`,
  `scroll-margin-*` and `animation-*` properties, so a sheet can state what
  §3-§4 check**; (b) keep LOOK's subset and drop the rules that read them
  (forced colours, 2.4.11, `::selection`, the color-scheme model); (c) admit
  them only at the literal level (`@stylesheet`), so a model-written look cannot
  use them.
