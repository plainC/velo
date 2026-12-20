<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `css` module: stylesheets as typed values

`css` (gitea #1691, css S1a of docs/css-design.md) builds a stylesheet from
typed values and renders it to minified CSS text. It is safe by
construction: a value cannot break out of its declaration and a selector
cannot inject a rule, because nothing but checked identifiers, checked
strings, finite numbers and canonical colours ever reaches the text. It is
ordinary velo in the stdlib (`src/velo/lang/stdlib/css.velo`), RUNTIME code
that an app links: it lowers natively, boxes nothing, and the VM and a
native build render the same bytes.

```velo
import css
import html

task main() -> int:
    """A two-rule sheet in a <style> element."""
    sheet: css.Stylesheet = css.sheet([
        css.rule("body", [css.decl("margin", css.rem(1.5)),
                          css.decl("color", css.var("--fg"))]),
        css.media("prefers-color-scheme", css.ident("dark"), [
            css.rule("html", [css.decl("--fg", css.hex("#dde1e6"))])])])
    print(html.render(html.style().text(css.render(sheet))))
    return 0
```

prints `<style>body{margin:1.5rem;color:var(--fg)}@media
(prefers-color-scheme:dark){html{--fg:#dde1e6}}</style>`.

## Values

| Name | What it is |
|---|---|
| `Stylesheet` | `items: List[Item]` and `text`, their canonical render as `sheet` built it: trusted only from `sheet`, so a consumer embedding a sheet calls `render`. |
| `Item = Rule \| Media` | A stylesheet item. |
| `Rule` | `selectors: List[Selector]`, `decls: List[Decl]`. |
| `Media` | `query: MediaQuery`, `rules: List[Rule]`: `@media (feature:value){...}`. |
| `MediaQuery` | `feature: str`, `value: Value`: one feature. |
| `Selector` | `parts: List[Compound]` and `combinators: List[Combinator]`, one fewer. |
| `Compound` | `tag` (`*`, or "" for none), `ids`, `classes`, `attrs: List[AttrSel]`, `pseudos: List[Pseudo]`, `element` (a pseudo-element, "" for none). |
| `Combinator` | `DESCENDANT`, `CHILD` (`>`), `NEXT_SIBLING` (`+`), `SUBSEQUENT_SIBLING` (`~`). |
| `AttrSel` | `name`, `value: str \| None`: `[name]` or `[name="value"]`. |
| `Pseudo` | `name`, `arg` ("" but for `:nth-child(an+b)`). |
| `Decl` | `prop`, `value: Value`, `important: bool`. |
| `Value` | `Keyword \| Length \| Percent \| Number \| color.Color \| Quoted \| VarRef \| Values`. |
| `Keyword` | `name`: an identifier (`bold`, `none`). |
| `Length` | `n: float`, `unit: Unit` (`PX EM REM VH VW VMIN VMAX CH EX`). |
| `Percent`, `Number` | `n: float`. |
| `Quoted` | `text`: a string, rendered double-quoted. |
| `VarRef` | `name`, `fallback` (a `Value` or `None`): `var(--name)`, or `var(--name,fallback)`. |
| `Values` | `items: List[Value]`, `comma: bool`: a space- (or comma-) separated run. |

A colour is a [`color.Color`](color.md); `css.hex` and `css.rgb` build one.

## Building and rendering

| Call | Returns |
|---|---|
| `css.sheet(items)` | A `Stylesheet`, its `text` rendered. |
| `css.rule(selectors, decls)` | A `Rule` for the selector list text `selectors`, parsed. |
| `css.media(feature, value, rules)` | A `Media` block of one feature. |
| `css.decl(prop, value, *, important=False)` | A `Decl`, checked against the property table. |
| `css.px(n)`, `css.em(n)`, `css.rem(n)` | A `Length`. |
| `css.percent(n)`, `css.number(n)` | A `Percent`, a `Number`. |
| `css.ident(name)` | A `Keyword`. |
| `css.string(text)` | A `Quoted`. |
| `css.var(name, *, fallback=None)` | A `VarRef` to custom property `name` (`--accent`), with an optional fallback value (`var(--accent,#336699)`; itself possibly a `var()`). |
| `css.values(items, *, comma=False)` | A `Values` run. |
| `css.rgb(r, g, b, *, a=255)`, `css.hex(text)` | A `color.Color` (`color.rgb`, `color.hex`). |
| `css.render(sheet)` | The minified CSS text. |

The render is canonical: no whitespace but the descendant combinator and
the space in a run, a compound's parts in the order tag, ids, classes,
attributes, pseudo-classes, pseudo-element; an attribute value always
double-quoted; a number fixed-point with at most four decimals, rounded
half away from zero, with no leading or trailing zero (`.3rem`) and never
`-0`; a length keeps its unit (`0px`); a colour `#rrggbb(aa)`.

## What is checked, and the faults

Every builder call checks its argument and FAULTS on a refusal: the values
are the programmer's own (docs/css-design.md §2.2, the `html.attr`
stance). `render` checks everything again, so a value built as a struct
literal (`css.Keyword("red;}x{")`) faults there instead of reaching the
text.

- **Identifiers** (keywords, tags, ids, classes, attribute names) are
  `-?[A-Za-z_][A-Za-z0-9_-]*`, not ending in `--` (a `>` after one would
  spell `-->`); a custom property name is
  `--[A-Za-z0-9_-]+`. ASCII only.
- **Strings** (`Quoted`, an attribute selector's value) hold printable
  ASCII without `" ' \ < > &` (DEC-CSS-5): a string never needs an escape,
  so the render never writes a backslash, `</` or `<!--`, and its output is
  safe as `<style>` text (`html.style().text(...)`).
- **Numbers** are finite and below 1e12 in magnitude.
- **Selectors**: type, `*`, `#id`, `.class`, `[attr]`, `[attr=value]`
  (an identifier or a quoted string), the combinators ` `, `>`, `+`, `~`, a
  comma-separated list; the pseudo-classes `:hover :focus :focus-visible
  :focus-within :active :visited :link :first-child :last-child
  :nth-child(an+b) :disabled :checked` and the pseudo-elements `::before
  ::after ::placeholder ::selection`, last in its compound.
- **Properties** come from one table, each with a value grammar:

| Properties | Values |
|---|---|
| `color`, `background-color`, `border-color`, `border-*-color` | a colour, `currentcolor`, `transparent` |
| `background` | a colour only (no image, gradient or position yet) |
| `display` | `block inline inline-block flex inline-flex grid inline-grid flow-root list-item table table-row table-cell contents none` |
| `margin`, `padding`, `border-radius` | one to four lengths or percentages (`margin` also `auto`; a bare `0`) |
| `margin-*`, `padding-*`, `width`, `height`, `min-*`, `max-*` | a length or percentage, a bare `0`; `auto` (`none` for `max-*`) |
| `border`, `border-*` | `none`, or a width, a style and a colour, each at most once |
| `border-width`, `border-*-width`; `border-style`, `border-*-style`; `border-collapse` | a length, `thin medium thick`; a border style; `collapse separate` |
| `font-family` | a family name or a quoted string, or a comma-separated run of them |
| `font-size`, `font-weight`, `font-style`, `line-height` | a length or a size keyword; a number or `normal bold bolder lighter`; `normal italic oblique`; a number, length or `normal` |
| `text-align`, `vertical-align`, `white-space`, `opacity` | their keywords (`vertical-align` also a length); a number |
| `fill`, `stroke` | a colour, `currentcolor`, `transparent`, `none` (SVG paint; no `url()` yet) |
| `stroke-width` | a number, length or percentage |
| `fill-opacity`, `stroke-opacity` | a number |
| `stroke-linecap`, `stroke-linejoin`, `text-anchor` | `butt round square`; `miter round bevel`; `start middle end` |
| `stroke-dasharray` | `none`, or a run of numbers, lengths and percentages (space- or comma-separated) |
| a custom property `--name` | any value |

  Every property also takes `inherit`, `initial` and `unset`, and a
  `var(--name)` wherever one value goes; a whole value `var(--name, fallback)` needs
  its last fallback to fit the property too (a `var()` inside a run is checked
  for its name only). Not yet in the SVG rows: `url()` paint,
  `context-fill`, `miter-clip`, percentage opacities and sign checks.
- **Media features**: `min-width max-width min-height max-height` (a
  length), `prefers-color-scheme` (`light dark`), `prefers-reduced-motion`,
  `prefers-contrast`, `forced-colors`, `hover`, `orientation`.

## Not yet

This is the generation half (S1a). `css.parse` (with `CssError`), `Style`
and `render_style`, `Call` values (`calc()`, gradients), the
`@stylesheet` literal and the `{css}`/`{style}` template holes, the cascade
resolver and the accessibility checks follow (docs/css-design.md §9). The
property table grows with them.
