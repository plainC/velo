<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `color` module: sRGB colours

`color` (gitea #1691, the first part of K1 in docs/css-design.md §9) makes an
sRGB colour a value. It is canonical 8-bit: every way of writing a colour
lands on the same four channels, and the render is one fixed spelling, so
a later contrast check measures byte for byte what a page shows. It is
ordinary velo in the stdlib (`src/velo/lang/stdlib/color.velo`), RUNTIME
code that an app links: it lowers natively, boxes nothing, and both backends
agree.

```velo
import color

task main() -> int:
    """Two spellings of one colour, and a translucent one."""
    print(color.hex("#ccc"))                  # #cccccc
    print(color.rgb(204, 204, 204))           # #cccccc
    print(color.rgb(31, 111, 235, a=20))      # #1f6feb14
    return 0
```

## Values

| Name | What it is |
|---|---|
| `Color` | `r`, `g`, `b`, `a: int`, each 0..255; `a` (alpha) defaults to 255, opaque. `str(c)` is `#rrggbb`, or `#rrggbbaa` when `a` is not 255, in lowercase. |

## Constructors

| Call | Returns |
|---|---|
| `color.rgb(r, g, b, *, a=255)` | The colour of those channels. A channel outside 0..255 FAULTS: it never clamps. |
| `color.hex(text)` | The colour `text` spells as `#rgb`, `#rgba`, `#rrggbb` or `#rrggbbaa`, the digits in either case. A short form doubles each digit, as CSS does (`#abc` is `#aabbcc`). Any other text FAULTS, a missing `#` included. |

Both FAULT on bad input, not return an error: the argument is the
programmer's own, as with `html.attr` (docs/css-design.md §2.2: a builder
error faults). A clamped colour would make a later check measure something
other than what was written. Text from outside the program will
go through a parse that answers an error value, and that parse comes with
`css.parse` (docs/css-design.md §2.2).

A `Color` built as a struct literal (`color.Color(0, 0, 0, 300)`) skips the
constructor's check. Its render makes the same check and FAULTS, so no text
but `#` and hex digits ever leaves a `Color`.

## Not yet

Contrast (`contrast`, `has_contrast`), compositing, colour-vision simulation
and ΔE2000 are the later K1 slices (docs/css-design.md §4.2-§4.3). Named
colours (`red`, `rebeccapurple`) and reading `rgb()`/`rgba()`/`hsl()`/`hsla()`
text are not built either: `hex` reads hex notation only. The
`css` module will take a `Color` as a property value (§2.1).
