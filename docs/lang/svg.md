<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `svg` module: drawings as typed values

`svg` (gitea #1923, #1924, #1925, slices S1-S3 of docs/svg-design.md) builds an
SVG drawing from typed values and renders it to SVG text through the `xml`
module. It is safe by construction: element and attribute names are the
module's own, every text and attribute value is escaped by `xml.render`,
and there is no script, event attribute, `style` attribute or URL in the
API beyond a same-document `#id` reference. The output is deterministic:
attributes come in one fixed order per element and every number goes
through one formatter, so the VM and a native build write the same bytes.
It is ordinary velo in the stdlib (`src/velo/lang/stdlib/svg.velo`),
RUNTIME code an app links; it lowers natively and boxes nothing.

```velo
import color
import svg

task main() -> int:
    """A labelled bar."""
    mut d = svg.document(120.0, 40.0, title="Load")
    mut bar = svg.rect(10.0, 10.0, 80.0, 20.0)
    d.add(bar.fill(color.hex("#4e79a7")).cls("bar"))
    mut label = svg.text(110.0, 25.0, "80%", anchor=svg.Anchor.END)
    d.add(label.cls("label"))
    print(svg.render(d))
    return 0
```

prints (one line)

```
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 120 40" width="120"
height="40" role="img" aria-label="Load"><title>Load</title><rect
class="bar" x="10" y="10" width="80" height="20" fill="#4e79a7"/><text
class="label" x="110" y="25" text-anchor="end">80%</text></svg>
```

## The document and the node

| Name | What it is |
|---|---|
| `Svg` | The document: `width`, `height`, `children: List[Node]`, `classes`, `defs: List[Def]` (a `<defs>` before the drawing), `id_prefix` (written before every id and reference), `view_box: ViewBox \| None` (`0 0 width height` when None), `title` (a `<title>` and the root's `aria-label`), `desc` (a `<desc>`), `style: css.Stylesheet \| None` (a `<style>`), `id`, `decorative`, `precision` (decimals, 0..6, default 2). |
| `ViewBox` | `x`, `y`, `width`, `height`. |
| `Node` | One element: `shape: Shape` and the attributes every element shares: `children`, `classes`, `transform: List[Transform]`, `dash: List[float]`, `id`, `fill`/`stroke: Paint \| None`, `stroke_width`, `opacity`, `fill_opacity`, `stroke_opacity: float \| None`, `linecap: LineCap \| None`, `linejoin: LineJoin \| None`, `title`, `clip` (a clip path's id). |
| `Shape` | `Group \| Rect \| Circle \| Ellipse \| Line \| Polyline \| Polygon \| Path \| Text \| TSpan \| Chars \| Use`. |
| `Group` | `<g>`. |
| `Rect` | `x`, `y`, `width`, `height`, `rx`, `ry` (0 writes nothing). |
| `Circle` | `cx`, `cy`, `r`. |
| `Ellipse` | `cx`, `cy`, `rx`, `ry`. |
| `Line` | `x1`, `y1`, `x2`, `y2`. |
| `Polyline`, `Polygon` | `points: List[Point]`; `Point` is `x`, `y`. |
| `Path` | `d: PathData`. |
| `Use` | `ref` (an id in the document), `x`, `y` (0 writes nothing): `href="#ref"`. |
| `Text` | `x`, `y`, `anchor: Anchor`, `baseline: Baseline`; its runs and tspans are the node's children. |
| `TSpan` | `dx`, `dy` (0 writes nothing). |
| `Chars` | `s`: a run of text, only inside a `Text` or `TSpan`, carrying no attributes. |
| `Paint` | `color.Color \| NoPaint \| CurrentColor \| Ref`: `#rrggbb`, `none`, `currentColor`, `url(#id)` (`Ref(id)`, a gradient of the document). A colour's alpha goes into `fill-opacity` / `stroke-opacity`, multiplied into an explicit one (a colour with alpha in `fill` is not SVG 1.1). |
| `Transform` | `Translate(x, y=0)`, `Scale(x, y=None)`, `Rotate(angle, cx=0, cy=0)`, `SkewX(angle)`, `SkewY(angle)`, `Matrix(a, b, c, d, e, f)`, written in list order: `translate(10 20) scale(2)`; a rotation's centre only when it is not the origin. |
| `Anchor` | `START` (written as nothing), `MIDDLE`, `END`. |
| `Baseline` | `AUTO` (written as nothing), `ALPHABETIC`, `MIDDLE`, `CENTRAL`, `HANGING`, `MATHEMATICAL`, `IDEOGRAPHIC`, `TEXT_TOP`, `TEXT_BOTTOM`. |
| `LineCap`, `LineJoin` | `BUTT ROUND SQUARE`; `MITER ROUND BEVEL`. |

## Path data

`path_data()` starts an empty `PathData` (`segs: List[Seg]`, `Seg =
MoveTo | LineTo | CurveTo | QuadTo | ArcTo | Close`, each but `Close` with
`relative: bool`); the verbs append a segment and chain: `move_to(x, y)`,
`line_to(x, y)`, `curve_to(x1, y1, x2, y2, x, y)` (cubic), `quad_to(x1,
y1, x, y)`, `arc_to(rx, ry, rotation, large, sweep, x, y)`, their
relative twins `move_by`, `line_by`, `curve_by`, `quad_by`, `arc_by`, and
`close()`. `path(d)` makes the `<path>` node. The text is chart's: the
command letter (lowercase when relative), `x,y` pairs, one space between
pairs and segments (`M2.5,17.5 L97.5,2.5 Z`); an arc writes `A5,5 0 0,1
5,5`. Path data starts with a move: a drawing verb on an empty `PathData`
FAULTS, and so does render on a struct literal that starts otherwise.

## Defs and references

`Svg.defs` holds `Def = LinearGradient | RadialGradient | ClipPath`,
written as one `<defs>` after `<title>`, `<desc>` and `<style>`:

| Name | What it is |
|---|---|
| `LinearGradient` | `id`, `x1`, `y1`, `x2`, `y2`, `stops: List[Stop]`, `units: GradientUnits`. |
| `RadialGradient` | `id`, `cx`, `cy`, `r`, `fx`, `fy`, `stops`, `units`. |
| `Stop` | `offset` (0..1), `color: color.Color` (its alpha as `stop-opacity`). |
| `GradientUnits` | `BOUNDING_BOX` (the default, written as nothing), `USER_SPACE_ON_USE`. |
| `ClipPath` | `id`, `children: List[Node]`: shapes, texts and uses. |

A node refers to one by id: `fill(svg.Ref("g1"))` writes
`fill="url(#g1)"`, `clip("c1")` writes `clip-path="url(#c1)"`, and
`use("sym", x=, y=)` writes `<use href="#sym">` (SVG 2's `href`, never
`xlink:href`). Render collects every id of the document and FAULTS on a
duplicate and on a reference to an id the document lacks or that names
the wrong kind (a `Ref` must name a gradient, a `clip` a clip path, a
`use` a drawn node, and inside a clip path a shape or text), and on a
`use` inside the node it names: a dangling `url(#x)` silently paints
nothing in a browser, and a circular `use` is dropped.

Several SVGs inline in one page share the page's ids, so a document that
defines ids and sits beside others sets `id_prefix` (`"chart2-"`): render
writes it before every id and every reference, and the program keeps
naming its ids without it.

## Building

| Call | Returns |
|---|---|
| `document(width, height, *, title="", desc="", view_box=None, precision=2)` | An empty `Svg`. |
| `group()` | A `<g>` node. |
| `rect(x, y, width, height, *, rx=0.0, ry=0.0)`, `circle(cx, cy, r)`, `ellipse(cx, cy, rx, ry)`, `line(x1, y1, x2, y2)` | The shape's node. |
| `polyline(points)`, `polygon(points)` | The shape's node. |
| `path(d)`, `path_data()` | A `<path>` drawing `d`; empty path data. |
| `use(ref, *, x=0.0, y=0.0)` | A `<use>` of the element with id `ref`. |
| `text(x, y, s, *, anchor=Anchor.START, baseline=Baseline.AUTO)` | A `<text>` holding the run `s` (none when ""). |
| `tspan(dx, dy, s)` | A `<tspan>` holding the run `s`. |
| `chars(s)` | A run of text, for a text or tspan after a tspan. |

The `Node` methods set one attribute, check it and return the node, so
calls chain (html's `Element` shape): `add(child)`, `extend(children)`,
`id(s)`, `cls(s)` (one class per call; calls join with a space), `fill(p)`,
`stroke(p)`, `stroke_width(w)`, `opacity(a)`, `fill_opacity(a)`,
`stroke_opacity(a)`, `linecap(c)`, `linejoin(j)`, `dash(xs)`, `clip(id)`,
`transform(t)` (appends), `title(s)` (a `<title>` child: the element's
tooltip and accessible name). `Svg` has `add`, `extend`, `id` and `cls`.

A text holds its runs and tspans in order; a run after a tspan is
`chars(s)`. For `t = svg.text(x, y, "a")`, `t.add(svg.tspan(0.0, 0.0,
"b"))` then `t.add(svg.chars(" c"))` writes `a<tspan>b</tspan> c` inside
the `<text>`.

A stylesheet is page-global once the SVG sits inline in a page: scope its
rules by the root's class or id (`.velo-chart rect`); svg does not enforce
it.

## Rendering

| Call | Returns |
|---|---|
| `to_xml(d)` | The `<svg>` as an `xml.Element`, built fresh, every leaf checked. |
| `render(d, *, indent=0, declaration=False)` | `xml.render(to_xml(d), ...)`: standalone SVG text. |
| `to_html(d)` | The `<svg>` as an `html.Element` a page adds as a child (an inline SVG): `to_xml(d)` carried over element by element. |

Attributes come in one order, never the order of the calls: `xmlns` (the
root), `id`, `class`, the geometry in the SVG spec's order (`viewBox width
height` on the root), `text-anchor`, `dominant-baseline`, then `fill
fill-opacity stroke stroke-width stroke-opacity stroke-linecap
stroke-linejoin stroke-dasharray opacity`, `transform`, and on the root
`role="img"` and `aria-label` (with a title), or `aria-hidden="true"` when
`decorative`. A node's `<title>` comes before its children; the root writes
`<title>`, `<desc>`, `<style>`, then the drawing.

**Numbers** (DEC-SVG-3) are written with at most `precision` decimals:
`x` times `10^precision` rounded half away from zero by the module, not by
the C library's `%.Nf` (whose ties differ: `0.125` is `0.13` here),
trailing zeros dropped, a leading `0` kept (`0.5`), never `-0`, never an
exponent. The product is a double, so a value the double holds just
below a tie can round up (`99.995` writes `100`); both backends agree on
it. A magnitude of 1e12 or more FAULTS (css's bound), as does a NaN or an
infinity. Opacities follow `precision` too: at precision 0 they round to 0
or 1.

**Text** goes through `xml.render`: `& < >` escaped in text, `& < "` and
tab/CR/LF in attribute values, a character XML cannot carry written as
U+FFFD.

**Inline in a page** (`to_html`, S3): every element, attribute and text of
`to_xml(d)` goes into html's tree as written, each attribute through
`html.Element.attr` (so html's URL-scheme guard and its code-attribute
refusal apply), and `html.render` writes it with html's escaping (`>`
escaped everywhere, an end tag for every element: `<rect ...></rect>`).
Inside an `<svg>` an HTML parser reads a `<style>`'s text as markup, so
render escapes it (`.bar&gt;rect`, decoded back by the browser), and
`to_html` FAULTS on a `script` element and on `style` text holding `<` or
`&`; css's stylesheet can hold neither. The conversion lives in svg, so
`import html` alone never loads `xml`. The inline route inherits html's
text handling: a CR or a NUL in a text is written as is (the xml route
writes `&#13;` and U+FFFD), so a browser reads CR as LF there.

## Faults

The values are the programmer's (the `html.attr` stance), so a bad one
FAULTS where it is set and again when the document renders (a field set
directly, or a node built as a struct literal, is held to the same rules):

- an id outside `[A-Za-z_][A-Za-z0-9_-]*`; a class that is not one CSS
  identifier `-?[A-Za-z_][A-Za-z0-9_-]*`;
- a NaN or infinite number, or one of 1e12 or more in magnitude; a negative width, height, radius,
  `stroke-width` or dash length; an opacity outside 0..1; a precision
  outside 0..6; a colour channel outside 0..255 (`color`'s own fault);
- a node where SVG does not let it sit: a tspan or a text run outside a
  text or tspan, a drawing element inside a text, any child of a shape; a
  text run carrying an attribute; a group in a clip path;
- a duplicate id, a reference to an id the document lacks (or of the
  wrong kind), an id prefix that does not start an id, path data that
  does not start with a move, a stop offset outside 0..1.

The stylesheet is rendered by `css.render`, which checks it again.
