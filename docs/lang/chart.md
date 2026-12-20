<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `chart` module: SVG charts

`chart` (gitea #1652) makes a chart a value and renders it as SVG text: an
`<svg>` element that embeds directly in an HTML page, scales through its
`viewBox`, opens as a standalone `.svg` file, and diffs cleanly in a golden
test. It is ordinary velo in the stdlib (`src/velo/lang/stdlib/chart.velo`):
it lowers natively, boxes nothing, and the VM and a native build render the
same bytes.

```velo
import chart

task main() -> int:
    """A line chart of two series, printed as SVG."""
    mut c = chart.line(["Mon", "Tue", "Wed"], title="Ladder time",
                       y_label="minutes")
    c.add("lane", [21.0, 19.5, 24.0]).add("landing", [6.0, 5.5, 7.0])
    print(chart.render(c))
    return 0
```

Examples: [`examples/chart_page.velo`](../../examples/chart_page.velo) (a report
page with a line chart, a stacked bar chart and a sparkline, themed for light
and dark) and [`examples/chart_svg.velo`](../../examples/chart_svg.velo) (a
standalone SVG with a gap in its data).

## Values

| Name | What it is |
|---|---|
| `Chart` | A chart: `kind`, `labels: List[str]` (the x positions' names), `series: List[Series]`, `title`, `x_label`, `y_label`, `width`, `height` (the SVG's size in user units, also its `viewBox`) and `legend: bool`. |
| `Series` | One named run of values: `name: str`, `values: List[float]`, one value per x position. |
| `Kind = Line \| Bar \| Sparkline` | What the chart draws, with that kind's own option: `Line(markers)` (a dot on every point), `Bar(stacked)`, `Sparkline(dot)` (a dot on the last value). |

The fields are public: a chart built by a constructor can be changed before
it is rendered (`c.title = "..."`).

## Building and rendering

| Call | Returns |
|---|---|
| `chart.line(labels, *, title="", x_label="", y_label="", width=640, height=320, markers=False, legend=True)` | A line chart: one line per series over evenly spaced x positions. |
| `chart.bar(labels, *, stacked=False, title="", x_label="", y_label="", width=640, height=320, legend=True)` | A bar chart: per label one bar per series side by side, or with `stacked` one bar whose segments stack (positive values up from zero, negative ones down). The y range always holds zero. |
| `chart.sparkline(values, *, width=100, height=20, dot=True, title="")` | A sparkline: a small line with no axes, ticks, labels or legend. `title` is its accessible name, not drawn. |
| `Chart.add(name, values) -> Chart` | Appends a series; returns the chart, so calls chain. |
| `chart.render(c) -> str` | The SVG text. |

A chart keeps its own copy of the lists it is given, so the caller's list
need not be `mut` and changing it later does not change the chart.

## What `render` writes

- The root is `<svg xmlns=... class="velo-chart" viewBox="0 0 W H" width="W"
  height="H" role="img">`, with `aria-label` and a `<title>` child when the
  chart has a title. To make an embedded chart fluid, a page sets
  `svg.velo-chart{width:100%;height:auto}`.
- Axes: a y axis with about one tick per 30 units of plot height (3 to 6),
  at NICE values (1, 2 or 5 times a power of ten, Heckbert's choice) with a
  horizontal grid line each; every label prints the same number of decimals.
  The x labels thin out (every k-th) when they would overlap. A line chart's
  y range follows its data; a bar chart's holds zero, and a range that
  crosses zero draws its zero line as the x axis.
- A legend below the plot, wrapping into rows, when `legend` is set and any
  series has a name.
- Every text (the title, a label, a series name) goes through the `html`
  module's escaping, so `<`, `&` and quotes in data are text, never markup.
- DETERMINISTIC: coordinates print with at most two decimals, rounded half
  away from zero by the module itself rather than by the C library's
  `%.2f` (trailing zeros dropped, never `-0`), tick values are built from exact products rather
  than `log10`, and nothing reads a clock or a locale, so the same chart is
  the same bytes everywhere.

## Degenerate data

Nothing renders a NaN coordinate:

- A NaN or infinite value (or one beyond 1e300) is a GAP: a line breaks
  there, a bar is left out, a sparkline skips it.
- A point with no neighbour on either side is drawn as a dot, so a lone
  value is visible.
- No values: the axes over 0..1 (a sparkline renders an empty `<svg>`).
- All-equal values: the range widens by a tenth of the value each way (a
  bar chart keeps zero), or to -1..1 around zero (0..1 for bars); a flat
  sparkline runs through its middle, however large its value. Values within
  1e-290 of zero (subnormals) count as zero.
- Negative values: a line chart's range follows them; a bar hangs below the
  zero line.
- A width or height below 1 is taken as 1, and a plot area its margins
  would leave smaller than 10 units keeps that minimum.

## Colours and themes

The SVG carries a stylesheet scoped to `.velo-chart`. Every colour is a CSS
custom property with a fallback, so an embedding page themes the charts by
setting the properties, per colour scheme if it likes:

| Property | Colours | Fallback |
|---|---|---|
| `--chart-1` .. `--chart-8` | Series 1..8 (series 9 cycles back to 1): lines, bars, dots, legend swatches. | A fixed mid-tone palette that reads on light and dark backgrounds. |
| `--chart-fg` | Text. | `currentColor` |
| `--chart-axis` | The axes (at 60% opacity). | `currentColor` |
| `--chart-grid` | The grid lines (at 15% opacity). | `currentColor` |

With none set, text, axes and grid follow the page's own text colour, so a
page with a dark theme gets readable charts without doing anything.

```css
:root { --chart-1: #2b6cb0; --chart-2: #c05621; }
@media (prefers-color-scheme: dark) {
  :root { --chart-1: #63b3ed; --chart-2: #f6ad55; }
}
```

## Not yet

Scatter, area and histogram charts and annotations (#1652 S3), a numeric x
axis, and rasterizing into an image are later slices. Tick labels print
every digit (no SI suffix or exponent yet), so values past about 1e7 make
wide labels, and the left margin is not capped: a label wider than the
chart pushes the plot out of its viewBox.
