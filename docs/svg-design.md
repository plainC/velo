<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The svg module: a typed SVG builder (gitea #1700; chart #1652)

## Current state (2026-12-04): RULED (DEC-SVG-1..10 all (a), the user 2026-12-04); S1, S2, S3, S6 built

**S1 (#1923), S2 (#1924), S3 (#1925) built** (svg.velo, docs/lang/svg.md,
R199, 163_svg.velo, 164_svg_defs.velo, 165_svg_html.velo): S4 adds
`Custom`. S3 is `svg.to_html` with the xml -> html conversion inside svg
(the user's LEAN-HTML ruling on #1925: html must not import xml, so there
is no `html.from_xml`; 5.3 says what changed); `import html` alone loading
no xml is pinned (`test_stdlib_html_loads_no_xml`).

Asked by the user 2026-12-04 ("let's run the design") for gitea #1700: a
typed `svg` builder, the sibling of `css` (#1691) and the base `chart`
(#1652) moves onto. Generation only, no SVG parsing. The public names
are ruled by DEC-SVG-1 (a) (section 8 lists each with the rule it
follows); naming rows come from main when S1 lands.

**The module in one paragraph (DEC-SVG-1, -2).** `src/velo/lang/stdlib/
svg.velo`, ordinary velo on both backends, RUNTIME (the
`src/velo/lang/stdlib/` row of `tools/check_spdx.areas` already says so; no
new row). A document is `Svg` (size, viewBox, title and description, a
`css.Stylesheet`, defs, children). Every element drawn is ONE struct,
`Node`: the attributes every element shares (id, classes, fill, stroke,
opacity, transform, clip) plus `shape: Shape`, a static sum of the
geometry (`Group | Rect | Circle | Ellipse | Line | Polyline | Polygon |
Path | Text | TSpan | Chars | Use | Custom`). Colours are `color.Color`;
a paint is `Paint = Color | Ref | NoPaint | CurrentColor`; transforms a
`List[Transform]`; path data a `PathData` built by `move_to`/`line_to`/
`curve_to`/`quad_to`/`arc_to`/`close` and their relative `_by` twins.
`render` lowers the tree to an `xml.Element` (DEC-XML-8 (a)) and calls
`xml.render`; `to_html` goes through `html.from_xml` for a page.

**Decided by the design, not DECs:** attribute order fixed per element
(section 4.2); SVG 2 `href`, never `xlink:href`; every leaf re-checked at
render (the css/html stance); ids and references checked (a dangling
`Ref` or a duplicate id FAULTS); no `script`, `foreignObject`, `on*`,
animation or `style` attribute anywhere (absent from the typed API,
refused in `custom`).

**Found while designing (master 9e39398af, probes in section 9):**
- `xml.render` writes an undeclared default namespace AFTER the other
  attributes; `svg` must `declare("", SVG_NS)` first to keep chart's order.
- `html.render` writes the text of a `<style>` verbatim even inside
  `<svg>`, where an HTML parser reads it as markup: `<svg><style><img
  src=x onerror=alert(1)></style></svg>` comes out unchanged. A page
  built that way breaks out of the SVG and runs script. Filed as gitea #1921
  (html); `html.from_xml` must not inherit it (section 5.3).
- `format(x, ".2f")` rounds ties to even through the C library (0.125
  gives `0.12`); chart's own rounding gives `0.13`. The number rule
  (DEC-SVG-3) keeps chart's.
- An `enum` cannot be a sum member ("sum variant 'Kw' is not a declared
  struct"); fieldless structs can, and lower natively.

**Measured (Debug build, 10 000 `<rect>`s of 5 attributes, section 6.4):**
`xml` build + render natively 50-70 ms, 721 KB of text; the VM 7.4 s.
`html` the same order. svg S1 natively: build 25-52 ms, render 190-400
ms (load ~55); the VM 1.0 s + 11.9 s. S6 (section 6.4): build +
render 51 ms natively, 5.3 s on the VM; peak RSS 41 / 96 MB.

**Slice plan (section 7):** C1 css rows for SVG paint (S, #1922), S1
core (L, #1923), S2 path data and defs (M, #1924), S3 `html.from_xml`
(M, security, #1925), S4 `custom` (M, security, #1926), S5 chart onto
svg (M, #1927), S6 the 10k bench row (S, #1928).

**Next slice reads:** section 8 (the rulings), then the
section the slice names, then section 7.

## 1. Scope and what other libraries offer

**In scope (v1).** Building an SVG drawing as a typed value and rendering
it to text: standalone (`.svg` files, golden tests, the bench reports'
attachments) and inline in an HTML page (the loop board, the reports).
Charts (#1652) are the first consumer; diagrams, badges, icons and simple
plots are the next.

**Out of scope.** Parsing SVG (an SVG file is XML: `xml.parse` reads it as
a tree), rasterizing (a separate Image epic), animation (SMIL and CSS
animation), scripting, filters and text layout measurement (velo cannot
know a font's metrics: chart estimates widths, and so would a user).

| Library | What it offers | Copy | Drop |
|---|---|---|---|
| Python `svgwrite` | one class per element, attributes as `**kwargs`, a validator per SVG profile | element coverage, validation at build | untyped kwargs (`stroke_width=` vs `stroke-width`), a profile switch |
| Python `drawsvg` | shapes plus a `Path` builder (`M`, `L`, `C`, `A`, `Z` methods), gradients by object reference | the path builder; references by value, checked | Jupyter-centric rendering, raw `**kwargs` |
| Rust `svg` crate | `Document`, nodes with `.set(name, value)`, `Data::new().move_to(..).line_by(..).close()` | the `_to`/`_by` path verbs | stringly attributes: any name, any value |
| JS d3 | selection API, `d3.path()` (canvas verbs), number formatting by the caller | the path builder's verbs as canvas spells them | mutation through a live DOM |
| Go `svgo` | functions writing straight to an `io.Writer`, a string `style` argument | streaming output | strings for style and attributes |

The common gap: every one of them takes attribute values as strings, so a
`javascript:` URL, an `onload` or a `fill="url(https://...)"` passes
through. The velo design takes the opposite end: typed values for what the
module draws, and one checked door (`custom`) for everything else.

## 2. The value model (DEC-SVG-2)

### 2.1 The document and the node

```
struct Svg:
    width: float                 # user units; also the viewBox when view_box is None
    height: float
    view_box: ViewBox | None = None
    title: str = ""              # <title> first, aria-label on the root
    desc: str = ""               # <desc>
    style: css.Stylesheet | None = None
    defs: List[Def]              # rendered as one <defs>, before the drawing
    children: List[Node]
    id: str = ""
    classes: List[str]
    decorative: bool = False     # aria-hidden="true" instead of role="img"
    precision: int = 2           # decimals in every number (DEC-SVG-3)

struct ViewBox:  x: float, y: float, width: float, height: float

struct Node:
    shape: Shape
    children: List[Node]         # Group, Text, TSpan (and Custom's own tree)
    id: str = ""
    classes: List[str]
    fill: Paint | None = None
    stroke: Paint | None = None
    stroke_width: float | None = None
    opacity: float | None = None
    fill_opacity: float | None = None
    stroke_opacity: float | None = None
    linecap: LineCap | None ...  # see 3.3 for the rest
    transform: List[Transform]
    clip: str = ""               # a ClipPath's id: clip-path="url(#clip)"
    title: str = ""              # a <title> child: the element's tooltip / name

type Shape = Group | Rect | Circle | Ellipse | Line | Polyline | Polygon |
             Path | Text | TSpan | Chars | Use | Custom
type Def = LinearGradient | RadialGradient | ClipPath
```

Each geometry struct holds only its own attributes: `Rect(x, y, width,
height, rx, ry)`, `Circle(cx, cy, r)`, `Ellipse(cx, cy, rx, ry)`, `Line(x1,
y1, x2, y2)`, `Polyline(points: List[Point])`, `Polygon(points)`,
`Path(d: PathData)`, `Text(x, y, anchor: Anchor, baseline)`, `TSpan(dx,
dy)`, `Chars(s)` (a text run, only inside a `Text` or `TSpan`), `Use(ref:
str, x, y)` (a same-document id), `Group()` and `Custom(e: xml.Element)`.

The constructors return a `Node`, and the shared attributes are methods
that chain, `html.Element`'s shape (R122):

```velo
import svg
import color

task main() -> int:
    """A labelled bar."""
    mut d = svg.document(120.0, 40.0, title="Load")
    mut bar = svg.rect(10.0, 10.0, 80.0, 20.0)
    d.add(bar.fill(color.hex("#4e79a7")).cls("bar"))
    mut label = svg.text(100.0, 25.0, "80%")
    d.add(label.cls("label"))
    print(svg.render(d))
    return 0
```

Methods take no keyword default (DEC-XML-17's finding), so an attribute
with options is two calls (`stroke(p)`, `stroke_width(w)`), and a
constructor carries the keywords (`svg.rect(x, y, w, h, *, rx=0.0,
ry=0.0)`). A method storing a value takes it `mut` (`fill(mut p: Paint)`,
`add(mut child: Node)`): the checker refuses storing an immutable
parameter into `self` (probe 7), as for `html.Element.add`.

### 2.2 Why one Node struct and a geometry sum

- **(a) `Node` + `Shape` (recommended).** The fourteen shared attributes
  live once, so one method set (`fill`, `stroke`, `cls`, `id`,
  `transform`, ...) serves every element, and one render function writes
  them in one order. A `match n.shape` picks the geometry. The shape is
  the json/html/xml one: a recursive `List[Node]` field and a sum field,
  which lower natively (probe 7: a `Node` with a sum field, `Paint | None`
  and `float | None` fields, recursive children and chained `mut self`
  methods, parity ok). A shape the element cannot have (`children` on a
  `Rect`) FAULTS at `add` and at render.
- **(b) A sum of whole element structs** (`type Node = Rect | Circle |
  ...`, each repeating id, classes, fill, stroke, ...): every attribute
  is spelled thirteen times, every method thirteen times (velo has no
  inheritance), and a new shared attribute is thirteen edits.
- **(c) A protocol** (`Shape` with `def to_xml(self) -> xml.Element`): open
  to user types, which is the point, and also the problem: a user's
  `to_xml` returns any tree, so the guards of section 5 would run on
  whatever comes back, which is (d) of DEC-SVG-4 with extra steps.
  Protocol values inside a recursive container are also a less trodden
  lowering path than a sum.

A user adds an element the module lacks with `custom` (section 5.2), not
by a new type.

### 2.3 Text

`svg.text(x, y, s, *, anchor=Anchor.START)` makes a `Text` node holding
one `Chars(s)` child; `tspan(dx, dy, s)` a `TSpan`. `Chars` is escaped by
xml at render (`& < >`); a `Chars` anywhere but under a `Text` or `TSpan`
FAULTS. Mixed runs are children in order (`text(...).add(tspan(...))`).
There is no text measurement: a layout that needs widths estimates them
(chart's `_width_of`, 6.5 units per character at 11 px).

### 2.4 Defs and references

Gradients and clip paths are `Def`s in `Svg.defs`, rendered as one
`<defs>` after `<title>`, `<desc>` and `<style>`. A node refers to one by
id: `Ref(id)` as a paint (`fill="url(#g1)"`), `clip` (`clip-path=
"url(#c1)"`), `Use(ref)` (`href="#sym"`). Render collects every id in the
document (defs and nodes) into a `Set` and FAULTS on a duplicate id and on
a reference to an id the document does not hold: a dangling `url(#x)`
silently paints nothing in a browser, which is a bug the module can name.
An id is `[A-Za-z_][A-Za-z0-9_-]*` (a subset of an XML NCName and a CSS
identifier, so `#id` works in `href`, `url()` and a selector).

**Inline, ids are page-global.** Several SVGs inline in one page (the
loop board shows four charts) share the page's id namespace: a second
`url(#g1)` resolves to the first `#g1` in the page, and render, which
sees one document, cannot catch it. The rule: a document that defines ids
and is meant to sit beside others in a page takes a distinct prefix,
`Svg.id_prefix` (S2; a NEW field after the rulings, naming row from
main), which render prepends to every id and every reference it writes.
Chart defines no ids, so its output is unaffected.

```
struct LinearGradient: id: str, x1, y1, x2, y2: float, stops: List[Stop],
                       units: GradientUnits = GradientUnits.BOUNDING_BOX
struct RadialGradient: id: str, cx, cy, r, fx, fy: float, stops, units
struct Stop: offset: float (0..1), color: Color      # stop-opacity from Color.a
struct ClipPath: id: str, children: List[Node]
```

`Stop.color`'s alpha renders as `stop-opacity` (a colour with alpha in
`stop-color` is CSS Color 4, not SVG 1.1; an `#rrggbbaa` there is ignored
by older renderers).

## 3. Typed attributes

### 3.1 Numbers and lengths

Every coordinate, length and opacity is a `float` in user units, written
by one formatter (DEC-SVG-3). Units other than user units (`%`, `em`,
`mm`) are not offered in v1: inside an SVG with a viewBox, user units are
what geometry means, and `Svg.width`/`height` take a `css.Length` later
if a page needs `100%` (today a page sets that through CSS, as chart's
page does: `svg.velo-chart{width:100%;height:auto}`). Opacities FAULT
outside 0..1; a negative width, height, radius or `stroke_width` FAULTS
(SVG calls it an error and browsers disagree on what to draw).

### 3.2 Paint

```
type Paint = Color | Ref | NoPaint | CurrentColor
struct Ref: id: str           # url(#id): a gradient (later a pattern)
struct NoPaint                # none
struct CurrentColor           # currentColor
```

`Color` is `color.Color` (R182), rendered `#rrggbb`; alpha other than 255
goes into `fill-opacity`/`stroke-opacity` (multiplied into an explicit
opacity there), for the same SVG 1.1 reason as `Stop`. The keywords are
fieldless structs because an enum cannot be a sum member (probe 5).
`var(--x)` is NOT a paint: presentation attributes do not take `var()`
in browsers; theming goes through classes and the document's stylesheet
(3.5), as chart does.

### 3.3 The shared attributes, typed

| Method | Attribute | Type |
|---|---|---|
| `id(s)` | `id` | checked id (2.4) |
| `cls(s)` | `class` | one token per call, no whitespace (FAULT); several calls join with a space |
| `fill(p)`, `stroke(p)` | `fill`, `stroke` | `Paint` |
| `stroke_width(w)` | `stroke-width` | float >= 0 |
| `opacity(a)`, `fill_opacity(a)`, `stroke_opacity(a)` | same | float 0..1 |
| `linecap(c)`, `linejoin(j)` | `stroke-linecap`, `stroke-linejoin` | enums `LineCap.BUTT ROUND SQUARE`, `LineJoin.MITER ROUND BEVEL` |
| `dash(xs)` | `stroke-dasharray` | `List[float]`, each >= 0 |
| `transform(t)` | `transform` | appends one `Transform` |
| `clip(id)` | `clip-path` | `url(#id)`, checked |
| `title(s)` | a `<title>` child | text, escaped |

Text nodes add `anchor` (`text-anchor`: `Anchor.START MIDDLE END`, START
written as nothing, chart's rule) and `baseline` (`dominant-baseline`,
an enum). Font size and family are CSS (3.5), not attributes, in v1.

### 3.4 Transforms

```
type Transform = Translate | Scale | Rotate | SkewX | SkewY | Matrix
struct Translate: x: float, y: float = 0.0       # translate(x y)
struct Scale:     x: float, y: float | None     # scale(x) / scale(x y)
struct Rotate:    angle: float, cx: float = 0.0, cy: float = 0.0
struct SkewX: angle: float      struct SkewY: angle: float
struct Matrix:    a, b, c, d, e, f: float
```

Rendered space-separated in list order, one space between functions:
`rotate(-90 12 160)` (chart's y label: the centre written when either
coordinate is not zero), `translate(10 20) scale(2)`.

### 3.5 Path data

```velo
mut p = svg.path_data()
p.move_to(10.0, 10.0).line_to(90.0, 10.0).arc_by(5.0, 5.0, 0.0, False,
    True, 5.0, 5.0).close()
mut n = svg.path(p)
```

`PathData` holds a `List[Seg]`, `Seg` a sum of `MoveTo LineTo CurveTo
QuadTo ArcTo Close`, each with a `relative: bool`. The verbs:
`move_to/move_by`, `line_to/line_by`, `curve_to/curve_by` (cubic,
`x1 y1 x2 y2 x y`), `quad_to/quad_by`, `arc_to/arc_by` (`rx ry rotation
large sweep x y`), `close`. A path must start with a move (FAULT
otherwise). The canonical text is chart's: the command letter, each
coordinate pair `x,y`, pairs and segments separated by one space
(`M2.5,17.5 L97.5,2.5`); an arc writes `A5,5 0 0,1 5,5` (radii, rotation,
flags, end point). `H`/`V`/`S`/`T` are later sugar (they shorten text, add
nothing a drawing needs). A 10 000-point line is one `PathData` of 10 000
segments, not 10 000 nodes.

### 3.6 class, id, style: the CSS hooks (DEC-SVG-8)

Three hooks, all typed: `id` and `cls` on any node, and `Svg.style`, a
`css.Stylesheet` (R183) rendered into a `<style>` child by `css.render`
(which re-checks every value, so a struct-literal sheet is held to the
builder's rules). There is no `style` attribute in v1: html refuses it
through `attr` (a code context, DEC-HTML-5), css's typed `Style` for an
attribute is a later css slice (R183 deferred it), and `html.from_xml`
would have to trust it (section 5.3). Chart's stylesheet needs css rows
it does not have yet (slice C1). Inline, `Svg.style` is a page-global
stylesheet like any `<style>`: its rules must be scoped by the root's
class or id (chart's `.velo-chart` prefix), which svg documents and does
not enforce.

## 4. Rendering

### 4.1 Through xml (DEC-XML-8 (a))

```
task document(width: float, height: float, *, title: str = "",
              desc: str = "", view_box: ViewBox | None = None,
              precision: int = 2) -> Svg
task to_xml(d: Svg) -> xml.Element          # the <svg> element, checked
task render(d: Svg, *, indent: int = 0, declaration: bool = False) -> str
task to_html(d: Svg) -> html.Element        # html.from_xml(to_xml(d))
```

`to_xml` walks the typed tree once, checking every leaf, and builds a
fresh `xml.Element` per node (so nothing of the caller's is adopted: the
aliasing rule needs no copy except for `Custom`, which is deep-copied,
probe 6). `render` is `xml.render(to_xml(d), indent=, declaration=)`:
XML's escaping (text `& < >`, attributes `& < "` and tab/CR/LF), its name
checks and DEC-XML-9's U+FFFD for characters XML cannot carry all come
from the one serializer. `indent` is xml's (element-only content is laid
out; a `Text` with mixed runs is left as it is, so no text changes).

**xmlns.** The root is `xml.element("svg", ns=SVG_NS)` with
`declare("", SVG_NS)` called FIRST, so `xmlns` is the root's first
attribute (chart's order); every other element is in the same namespace
and needs no declaration. Without the explicit `declare`, `xml.render`
adds it after the other attributes (probe 2: `<svg viewBox="0 0 10 10"
aria-label="..." xmlns="http://www.w3.org/2000/svg">`). No `xlink` is
ever declared: v1 writes SVG 2 `href` (every current browser, librsvg and
Inkscape 1.x read it).

**Standalone vs inline.** `render` gives a standalone document (with
`declaration=True` it starts `<?xml version="1.0" encoding="UTF-8"?>`).
For a page, `to_html` returns an `html.Element` a page adds as a child,
so no `html.raw` is needed (the loop board's charts use `html.raw` today).
`html.render` writes an empty element as `<path ...></path>` and escapes
`'` and `>` in attribute values (probe 3); both are valid XML too. The
inline form is for a page, not a file: html's escaper passes C0 controls
and invalid UTF-8 through and leaves tab and LF in attribute values,
where xml writes U+FFFD and character references.

### 4.2 Deterministic attribute order

Fixed per element, never insertion order, so two programs building the
same drawing in a different call order render the same bytes:

1. the root only: `xmlns`;
2. `id`, `class`;
3. geometry in the SVG spec's order for the element: `viewBox width
   height` (root), `x y width height rx ry` (rect), `cx cy r` (circle),
   `cx cy rx ry` (ellipse), `x1 y1 x2 y2` (line), `points`, `d`, `x y dx
   dy` (text, tspan), `href x y` (use), the gradient's own;
4. text attributes: `text-anchor`, `dominant-baseline`;
5. presentation: `fill fill-opacity stroke stroke-width stroke-opacity
   stroke-linecap stroke-linejoin stroke-dasharray opacity clip-path`;
6. `transform`;
7. the root only: `role` (or `aria-hidden`), `aria-label`.

Children: a node's `<title>` first, then its children in order; the root
writes `<title>`, `<desc>`, `<style>`, `<defs>`, then the drawing. Every
rule above matches what chart writes today (section 6.1), so its
geometry migrates byte for byte.

### 4.3 Numbers (DEC-SVG-3)

**Recommended (a): fixed decimals, rounded by the module.** Each number is
written with at most `Svg.precision` decimals (default 2, allowed 0..6),
rounded half away from zero by velo itself (chart's `_num`: a float
multiply by 10^precision, `floor(a + 0.5)`, then integer digits; so only
exact binary ties differ from `%.2f`, and 1.005, stored below the tie,
gives `1`), trailing zeros dropped, a leading `0` kept (`0.5`), never
`-0`, never an exponent. A NaN, an infinity or a magnitude of 1e12 or
more FAULTS (css's own bound): a NaN coordinate makes the whole element
invalid, chart turns non-finite data into gaps before it draws, and the
bound keeps `a * 10^6` far below the int64 range the floor converts to.
Chart's `_num` writes values of 1e15 or more through `format(x,
".0f")`, which is not exact rounding between 1e15 and 2^53 (doubles
there are not all integers: `1000000000000000.5` gives
`1000000000000000`); svg drops that branch for the fault, and chart
never draws a coordinate that large (its own sizes bound them).

Why not the alternatives:

- **(b) Shortest round-trip (`str(x)`).** Deterministic for one double
  (velo's `velo_lang_float_shortest_repr` searches `%.*e` precisions and
  checks with `strtod`, so it is correct where the C library rounds
  correctly), but a coordinate is computed, and computed values carry
  last-bit noise: `str(0.1 + 0.2)` is `0.30000000000000004` (probe 1),
  three times the bytes of a chart's text for nothing visible, and any
  one-ulp difference between two evaluations shows. The emitted C is
  compiled by the user's compiler and `tools/codegen_parity.cflags` sets
  no `-ffp-contract`: clang's documented default contracts `a*b+c` into
  a fused multiply-add on targets that have one, the VM does not, so a
  native Mac build and the VM can differ in the last bit. Fixed decimals
  hide that except within an ulp of a rounding boundary (S1 measures how
  often a chart hits one); shortest round-trip shows it every time. It
  also writes exponents (`1e-07`, `1e+21`) and `-0`.
- **(c) The C library's `format(x, ".2f")`.** Ties go to even, through
  the platform's printf (`0.125` gives `0.12`, chart's rule `0.13`):
  correctly-rounded printfs agree, but chart's design already chose its
  own rounding so the bytes do not depend on which C library is linked.
- **(d) css's `_num`** (four decimals, leading zero dropped: `.5`): right
  for a stylesheet, but `0.5` vs `.5` in every coordinate would change
  every chart golden for no gain; the stylesheet inside an SVG keeps
  css's own formatting, since `css.render` writes it.

Precision 2 at a viewBox of a few hundred units is a hundredth of a user
unit, below a device pixel at any normal zoom; a drawing at a tiny scale
(a viewBox of `0 0 1 1`) raises `precision`.

## 5. Safety

### 5.1 By construction

- **Text and attribute values** are escaped by `xml.render` (and by
  `html.render` on the inline route): data cannot become markup.
- **Names** are the module's own (element and attribute names are string
  constants in svg.velo; `custom` checks its tree, 5.2).
- **No code-bearing surface.** The typed API has no `script`,
  `foreignObject`, event attribute (`on*`), animation element (`set`,
  `animate`, `animateMotion`, `animateTransform`, `discard`), `style`
  attribute or URL-taking element (`a`, `image`) in v1. Absent, not
  refused: there is nothing to call.
- **References are ids, not URLs.** `Ref`, `clip` and `Use` take an id
  (2.4) and render `url(#id)` or `#id`: no value reaches a paint or a
  reference that could name another document.
- **Every leaf is re-checked at render** (ids, class tokens, numbers,
  opacities, enum values, the path starting with a move), so a `Node`
  built as a struct literal, bypassing the constructors, is held to the
  same rules, as css's `render` and html's `_render` do.

`xml` alone gives none of the last three: it builds and renders any
well-formed tree, `<script onload="alert(1)">` and `<foreignObject/>`
included (probe 2b). That is right for a general XML library and is why
svg owns a guard for the one place a user's tree enters.

### 5.2 The escape hatch, `custom` (DEC-SVG-4)

`svg.custom(e: xml.Element) -> Node` puts an element the module lacks (a
`marker`, a `pattern`, a filter primitive, a `symbol`) into the drawing.
It is checked when added and again at render, recursively, and FAULTS
(a programmer error: the tree is the programmer's, the `html.attr`
stance) on:

| Refused | Why |
|---|---|
| an element outside the SVG namespace, at any depth | a foreign element inside an `<svg>` is how XHTML or MathML gets in |
| an element not on the allow-list: SVG 2's structural, shape, text, paint-server, clipping/masking and filter elements, minus `script`, `foreignObject`, `style`, `a`, `image`, `feImage`, the animation elements, `mpath`, `discard`, `handler`, `listener` | an allow-list, so an element a later browser gives a new meaning is refused until named |
| an attribute html refuses: `on*`, `style`, `srcdoc` and what `html.attr_admits` (DEC-HTML-33) names | one table, html's, read through its public predicate |
| `href` or `xlink:href` that is not a same-document `#id` | `use`, `pattern`, `textPath` and gradients may then not pull in another document |
| a value holding a quote or a backslash, or a `(` that does not open `url(#id)` (any case) or, in `transform`, `gradientTransform` and `patternTransform` only, one of the six transform functions | presentation attributes are CSS-parsed: a CSS escape (`\75 rl(`) spells `url(`, function names are case-insensitive (`URL(`), and `image-set("...")`, `image(...)` and the `mask` property's images load by string without `url(` |
| an attribute in a namespace other than none, xlink (`xlink:href`, checked as `href`), and `xml:lang`/`xml:space` | the same reason as foreign elements; `xml:base` would rebase every relative `#id` |

`custom` deep-copies the element (`e.deepcopy()`), so the drawing owns
it and the caller's tree stays the caller's. Text inside is escaped by
xml as everywhere; comments and processing instructions are kept on the
standalone route (xml checks them) and dropped on the inline route (html
has no comment node).

Options: **(a) the checked `custom` above (recommended).** (b) No escape
hatch in v1: every missing element waits for a typed slice (safest, and
the first diagram needing a `marker` is blocked). (c) A raw string node
(`svg.raw(s)`): refused by #1700's own text (escaping by construction)
and by DEC-XML-8's reasoning (no `raw` in xml either). (d) A protocol for
user shapes (2.2 (c)): the same guard, run on a user's `to_xml` output.

### 5.3 The inline route and `html.from_xml`

**As built (S3, #1925, the user's LEAN-HTML ruling):** there is no
`html.from_xml`; html imports nothing. svg's private `_html_of` does the
conversion described below and `svg.to_html(d)` is `_html_of(to_xml(d))`,
with the `script` and `style`-text faults. Until S4's `custom` those
faults are belts: no typed node can carry a script, and css's sheet holds
no `<` or `&`. A general bridge for MathML or XHTML, if one is wanted,
is a small module of its own (the placement this section left open). The
rest of this section is the design as written.

`html.from_xml(e: xml.Element) -> html.Element` (DEC-XML-8 sketched `->
Html`; the input is an element, so the narrower type, which `add`
takes as an `Html` member) is DEC-XML-8 (a)'s promise and is not built yet. It belongs to html (slice S3) and is general
(MathML and XHTML too). It copies names as written, attributes through
html's own `attr` (so its URL-scheme guard, the `on*`/`style`/`srcdoc`
refusal and the loads-code table apply to SVG exactly as to HTML), text
as `Text`, and drops comments and processing instructions.

**Its cost.** In html, `from_xml` makes every `import html` program merge
`xml.velo` (2667 lines) and what it imports; html imports nothing today,
and DEC-HTML-26 put the template in its own module for that merge cost.
S3 measures the check time of a small html program with and without
it; if the cost shows, the placement (a small module of its own, say
`htmlxml`) goes back to the user, since DEC-XML-8 named `html.from_xml`.

One rule it must add, found here: html treats `style` (and `script`) as
raw text by tag name and writes their text verbatim (`_kind`), but inside
`<svg>` an HTML parser is in foreign content, where `<style>` text is
ordinary markup. Probe 8: `html.render` of an `svg` holding a `style`
with the text `<img src=x onerror=alert(1)>` writes exactly that, and a
browser leaves the SVG at `<img` (a breakout tag) and runs the handler.
So `from_xml` FAULTS on a `script` element and on `style` text holding
`<` or `&`. svg's own `<style>` is `css.render` output, which can hold
neither (css refuses `< > &` in strings and validates every identifier;
the `>` combinator is harmless), so both routes carry the same sheet:
xml and html both write a `>` in text as `&gt;`, and a parser reads both
as `>`. The html builder has the same hole for a hand-built `svg > style`
(gitea #1921, fixed in html by its own lane; section 9).

## 6. chart onto svg, backends, performance

### 6.1 What chart writes today (every item is a must-have)

From `chart.velo` (S1, b5f3d7a53): the root `svg` with `xmlns class
viewBox width height role aria-label` in that order; `title` (text);
`style` (one CSS text); `text` (`class x y text-anchor`, and `transform`
`rotate(-90 12 Y)` on the y label); `line` (`class x1 y1 x2 y2`); `rect`
(`class x y width height`); `circle` (`class cx cy r`); `path` (`class
d`, `d` as `M x,y L x,y ...`, broken at gaps by a new `M`). No fill,
stroke or opacity attribute: every colour is a class rule in the
stylesheet, which reads CSS custom properties with fallbacks
(`fill:var(--chart-1,#4e79a7)`) and `currentColor`. Numbers through
`_num` (two decimals, half away from zero), tick labels through
`_fixed`. It renders through `html.render`, and the loop board embeds it
with `html.raw(chart.render(c))` (`apps-velo/loopboard_load.velo`).

### 6.2 The migration (DEC-SVG-7)

**Recommended (a):** chart gains `to_svg(c) -> svg.Svg` and draws into it
(its `_el`/`_text`/`_line_el`/`_rect`/`_dot` helpers become svg
constructors, `_num` moves into svg); `chart.render(c)` stays `str` and
becomes `html.render(svg.to_html(chart.to_svg(c)))`. The html route keeps
`<path ...></path>` and html's attribute escaping, so every byte outside
the stylesheet is identical to today's goldens
(`tests/unit/test_lang_codegen_chart.c`, 5 cases; `chart_line_svg`'s title
`CPU <%> & "io"` renders `aria-label="CPU &lt;%&gt; &amp; &quot;io&quot;"`
on the html route and would render `&lt;%>` on the xml one). The
stylesheet becomes a `css.Stylesheet` (slice C1 adds the rows), and its
bytes change where css spells differently, each diff explained in the
slice: `currentColor` becomes `currentcolor` (forced, not cosmetic:
css's `_single` compares the keyword case-sensitively against
`currentcolor`, so `Keyword("currentColor")` is refused), and `font:11px sans-serif` becomes `font-size:11px;
font-family:sans-serif` unless C1 adds the `font` shorthand. The loop
board then adds `svg.to_html(chart.to_svg(c))` and drops `html.raw`.

(b) `chart.render` switches to `svg.render` (XML serialization): one
output form everywhere, but every golden changes (`/>`, `'` and `>`
unescaped in attributes). (c) chart keeps its own html tree and only
standalone users go through svg: two serializations of one chart.

### 6.3 Both backends, the runtime boundary

Ordinary velo in the stdlib, embedded like html/xml/css: the VM and a
native build run the same source; nothing boxes (sums, `T | None`,
recursive `List[Node]`, all proven by probes 5-7 and by json/html/xml).
`svg` imports `xml`, `html` (for `to_html` and `attr_admits`), `css` and
`color`; an app importing svg links them all (they are RUNTIME already).
The tests: a `codegen` lang-case file per slice (`tests/lang_cases/
codegen/NNN_svg*.velo`, golden output compared on both backends by a
`test_lang_codegen_svg.c`), `tools/parity-asan.sh` on each new shape,
teeth for every refusal of section 5, docs/lang/svg.md, NEWS.

### 6.4 Performance

Measured, Debug build of master 9e39398af, 10 000 `<rect>` elements of
five attributes each (numbers through chart's `_num`), probe 4:

| | native | VM |
|---|---|---|
| xml: build the tree | 18-21 ms | 2.7 s |
| xml: render (721 KB) | 32-46 ms | 4.8 s |
| html: build + render (781 KB) | 40 ms | 7.3 s |

Peak RSS natively 38 MB. svg adds its own tree in front (one `Node` per
element) and the `to_xml` walk: expected about twice the xml figures,
so a 10k-element chart natively in about 0.1-0.2 s (Debug); the Debug VM
in the tens of seconds, a Release VM roughly an order of magnitude less
(not measured). A line chart is
one `path` per series, so a 10 000-point series is one element, not
10 000. If a consumer needs more: a `write(d, w: xml.XmlWriter)` that
streams nodes through `XmlWriter.node` without building the whole xml
tree (later, measured first).

Measured by S6 (#1928), Debug build, 10 000 `<rect>`s with a fill and a
class each, built through svg and rendered (717 908 bytes): bench_lang_eval
row 43 gives 51 ms natively and 5.3 s on the VM (about 105x). Peak RSS,
pinned by `tests/rss/svg_render_10k.velo` (native, cap 49152 KB) and
`svg_render_10k_vm.velo` (cap 106496 KB): 40.9 MB natively and 96.7 MB on the VM (KB/1000).

## 7. Slice plan

| Slice | What | Size | Model |
|---|---|---|---|
| **C1** #1922 | css rows for SVG paint in the one property table: `fill`, `stroke` (COLOR plus `none`), `stroke-width`, `stroke-opacity`, `fill-opacity`, `stroke-linecap`, `stroke-linejoin`, `stroke-dasharray`, `text-anchor`, `font` shorthand if cheap; the `var()` fallback (css-design's `Call`, or a fallback on `VarRef`: css's decision) | S | Sonnet |
| **S1** #1923 | svg core: `Svg`, `Node`, the shapes, `Group`, `Text`/`TSpan`/`Chars`, `Paint`, `Transform`, the shared attributes, numbers (DEC-SVG-3), attribute order, `to_xml`, `render`, re-checks, ids; docs/lang/svg.md, NEWS, naming row, `NNN_svg.velo` + `test_lang_codegen_svg.c` | L | Opus |
| **S2** #1924 | `PathData` and its verbs; `Def`s (`LinearGradient`, `RadialGradient`, `Stop`, `ClipPath`), `Use`, the id set (duplicate and dangling FAULTS) | M | Opus |
| **S3** #1925 | BUILT: `svg.to_html` with the conversion inside svg (no `html.from_xml`, the LEAN-HTML ruling; 5.3), its `script`/`style` rule, both routes pinned | M | Opus |
| **S4** #1926 | `custom` and its guard (5.2), one teeth-checked refusal case per row | M | Opus |
| **S5** #1927 | chart onto svg (6.2), goldens byte-identical outside the stylesheet, its diffs listed in the commit; the loop board drops `html.raw` | M | Opus |
| **S6** #1928 | BUILT: the 10k-element bench row and an rss row (both backends), the numbers into 6.4 | S | Sonnet |

C1 and S1 are independent; S2 needs S1; S3 needs only xml; S5 needs C1,
S1 and S3; S4 needs S1 and S3 (it reads `attr_admits`, and its inline
route is `from_xml`). S1-S3 make 0.1.6's svg; S4-S6 follow.

## 8. Decisions (DEC-SVG-*)

**Ruled 2026-12-04: the user took (a), the recommendation, for every
DEC.** The open naming points of DEC-SVG-1 stay as (a) spells them
(`Svg`, `group`, `cls`).

- **DEC-SVG-1, module and names.** (a) Module `svg` (R9: the format's
  own name, like `xml`, `css`, `json`; chart took the domain word because
  it may rasterize, svg is the format). R2 types: `Svg` (the document;
  `svg.Svg` reads as the format, as `html.Html` is the sum), `ViewBox`,
  `Node`, `Shape`, `Group`, `Rect`, `Circle`, `Ellipse`, `Line`,
  `Polyline`, `Polygon`, `Path`, `Text`, `TSpan` (SVG's own element
  names in CapWords, as html and xml reuse DOM nouns, R122), `Chars`,
  `Use`, `Custom`, `Point`, `Paint`, `Ref`, `NoPaint`, `CurrentColor`,
  `Transform`, `Translate`, `Scale`, `Rotate`, `SkewX`, `SkewY`,
  `Matrix` (the SVG transform functions' names), `PathData`, `Seg`,
  `MoveTo`, `LineTo`, `CurveTo`, `QuadTo`, `ArcTo`, `Close`, `Def`,
  `LinearGradient`, `RadialGradient`, `Stop`, `ClipPath`; R4 enums
  `Anchor`, `Baseline`, `LineCap`, `LineJoin`, `GradientUnits` with SVG's
  keywords in ALL_CAPS. R3 tasks: `document` (html's word for the whole
  page), one constructor per shape named as the element (`rect`,
  `circle`, `ellipse`, `line`, `polyline`, `polygon`, `path`, `text`,
  `tspan`, `group` for `g`, `use`, `custom`, `path_data`), `to_xml`,
  `to_html`, `render`. Methods (R122's chaining, `mut self -> Node`):
  `add`, `extend`, `id`, `cls`, `fill`, `stroke`, `stroke_width`,
  `opacity`, `fill_opacity`, `stroke_opacity`, `linecap`, `linejoin`,
  `dash`, `transform`, `clip`, `title`; on `PathData` the verbs of 3.5
  (the Rust crate's `_to`/`_by`, canvas's `move`/`line`/`close`); fields
  R5 (`view_box`, `decorative`, `precision`). Open points, ruled as (a) spells them:
  `Svg` vs `Document` for the type (`svg.Document` matches `document()`;
  `Svg` matches the root element), `group` vs `g`, `cls` (html's) vs
  `class_`. (b) A package `svg.shapes`/`svg.paint` (R9 keeps packages for
  module families; this is one API).
  The bare setters (`fill`, `stroke`, `id`, `title`, `transform`, ...)
  depart from R7's `set_<x>` the way R122's `cls`/`id`/`attr` do: builder
  methods that chain, not a setter/getter pair (a field and a method of
  one name coexist, VM and native). `decorative` takes no `is_` (R170's
  "settings, not predicates"). `Svg` also has `add`/`extend` (the
  document's children). Clashes, all dotted so harmless (R182's
  `term.Color` precedent): `svg.Path` vs `path.Path`, `svg.Text` vs
  `html.Text`/`xml.Text`, `svg.Line` vs `chart.Line`; `TSpan` keeps SVG's
  capital S where `Html`/`Xml` write an acronym as a word.
- **DEC-SVG-2, the value model (2.2).** (a) one `Node` struct with the
  shared attributes and a `Shape` geometry sum; (b) a sum of whole element
  structs, each repeating the shared attributes and methods; (c) a
  protocol `Shape` with `to_xml`.
- **DEC-SVG-3, number formatting (4.3).** (a) fixed decimals per document
  (`precision`, default 2), rounded half away from zero by the module,
  no exponent, never `-0`, a non-finite value FAULTS; (b) shortest
  round-trip (`str`); (c) the C library's `format(x, ".Nf")`; (d) css's
  formatter (four decimals, `.5`).
- **DEC-SVG-4, the escape hatch (5.2).** (a) `custom(e: xml.Element)`,
  checked by an element allow-list and html's attribute table, at add and
  at render, deep-copied; (b) none in v1; (c) a raw string node; (d) a
  user protocol.
- **DEC-SVG-5, the inline route (5.3).** (a) `html.from_xml` as DEC-XML-8
  (a) ruled, general, with the `script` refusal and the `style`-text rule
  (the from_xml side of gitea #1921), plus `svg.to_html` as its one-call
  use; (b) `svg.to_html` building `html.Element`s directly, no `from_xml` (an svg-only route, and the
  XML-in-HTML rule then lives in svg instead of html).
- **DEC-SVG-6, v1 scope.** (a) the elements of 2.1 (shapes, group, text
  and tspan, gradients and stops, clip paths, `use`) plus `custom`;
  `image`, `a`, `symbol`, `marker`, `pattern`, `mask`, filters, `textPath`
  and H/V/S/T path sugar later as typed slices (the URL-taking `a` and
  `image` get html's scheme guard when they come); (b) also `a` and
  `image` in v1; (c) only what chart needs (rect, circle, line, path,
  text), the rest later.
- **DEC-SVG-7, chart's migration (6.2).** (a) `chart.to_svg` plus
  `render` through `svg.to_html`: byte-identical outside the stylesheet,
  whose diffs are explained; (b) `chart.render` through `svg.render`
  (XML serialization, every golden changes); (c) chart stays on its own
  html tree.
- **DEC-SVG-8, styling hooks (3.6).** (a) `id`, `cls`, typed presentation
  attributes and `Svg.style: css.Stylesheet`; no `style` attribute until
  css's `Style` exists; (b) a `style` attribute from a list of
  `css.Decl`s now (html's `attr` refuses `style`, so `from_xml` would need
  a trusted path for it).
- **DEC-SVG-9, accessibility defaults.** (a) the root carries
  `role="img"` and, with a title, `aria-label` plus a `<title>` first
  child (chart's choice), and `decorative=True` writes
  `aria-hidden="true"` instead; (b) `<title>` only, no ARIA (the SVG
  spec's own naming; screen readers vary on inline SVG without
  `role="img"`).
- **DEC-SVG-10, a builder for a text run.** (a) `chars(s) -> Node`, the
  builder of a `Chars` run for a text or tspan after a tspan (named for
  its type, as `text` and `tspan` are; module-qualified, so it does not
  clash with `str.chars()`); (b) keep the struct literal
  `svg.Node(svg.Chars(s), [], [], [], [])`. **RULED (a)** (the user,
  2026-12-04); built in S3.

## 9. Probes (master 9e39398af, Debug build, caged, both backends)

Files in `/var/tmp/velo-scratch/svgdesign-probes`, not checked in. Output
quoted as printed.

1. **Numbers.** `str`, `format(x, ".2f")`, `format(x, ".4f")` of a list:
   `str=0.30000000000000004 two=0.30` (0.1 + 0.2), `str=0.125 two=0.12`,
   `str=1e-07 two=0.00`, `str=1e+21`, `str=-0 two=-0.00`,
   `str=0.3333333333333333 two=0.33`. VM and native agree (parity ok).
2. **xml namespace order.** `xml.element("svg", ns=SVG)` with attributes
   and no `declare` renders `<svg viewBox="0 0 10 10"
   aria-label="a'b&lt;c>&amp;&quot;d" xmlns="http://www.w3.org/2000/svg">`;
   text renders `x &lt; y &amp; 'z' &gt; "w"`; a style text `.a&gt;b{...}`;
   an `xlink:href` attribute declares `xmlns:xlink` on its own element.
   2b: with `declare("", SVG)` first, `<svg xmlns="..." class="velo-chart"
   viewBox="0 0 10 10"><rect x="1"/><foreignObject/><script
   onload="alert(1)">alert(2)</script></svg>`: xml refuses neither.
3. **html route.** chart's sparkline with title `a'b<c>&"d`:
   `aria-label="a&#39;b&lt;c&gt;&amp;&quot;d"`, `<title>a'b&lt;c&gt;&amp;"d
   </title>`, `<path ...></path>`, `<circle ...></circle>`.
4. **10k elements** (6.4). xml 721 329 bytes, html 781 329 bytes.
5. **Paint sum.** An `enum` member: refused, `sum variant 'Kw' is not a
   declared struct`. With fieldless structs `NoPaint`, `CurrentColor`
   and `color.Color` as members: parity ok (`#010203`, `url(#g1)`,
   `none`, `currentColor`).
6. **Recursive sum with an `xml.Element` member**, lowered to an xml tree:
   storing a shared child is refused (`cannot pass argument 1 to 'mut'
   parameter 'child' of 'add': it shares immutable parameter 'n'`); with
   `el.deepcopy()` parity ok:
   `<svg xmlns="..."><g class="a"><rect x="1" y="2"/><desc>raw child</desc>
   </g><rect class="b" x="3.5" y="4"/></svg>`.
7. **The `Node` shape** (2.2 (a)): a geometry sum field, `Paint | None`,
   `float | None`, recursive children, chained `mut self` methods (a
   stored parameter needs `mut`): parity ok. The probe names the method
   `set_fill`; the review checked that a field and a method both named
   `fill` coexist (VM and native agree).
8. **html `style` inside `svg`**: `html.render` writes
   `<svg><style><img src=x onerror=alert(1)></style></svg>`.

**Filed as gitea #1921 (not this design's to fix):** html: the text of a `style`
inside `svg` (or `math`) is written verbatim, but an HTML parser reads it
as markup there (foreign content), so text holding `<img onerror=...>`
breaks out and runs script (probe 8). `html.parse` and the template
holes should be checked for the same assumption.
