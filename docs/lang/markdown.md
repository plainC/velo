<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `markdown` module: Markdown to typed HTML

`markdown` (gitea #2218, slice 1 of the Markdown epic #1610) reads a
CommonMark subset into a typed document and renders it through the typed
`html` library. It is safe by construction: every piece of document text
becomes an escaped `html` text node, raw HTML in the source is text, and
a link or image whose URL has a scheme other than `http`, `https` or
`mailto` renders as its text. It is ordinary velo in the stdlib
(`src/velo/lang/stdlib/markdown.velo`), RUNTIME code an app links; it
lowers natively and boxes nothing.

```velo
import markdown

task main() -> int:
    """Render a document."""
    match markdown.to_html("# Hi\n\nSome *emphasis* and `code`.\n"):
        case markdown.MarkdownError(m, f, l, c):
            print(f"line {l}: {m}")
        case h:
            print(h)
    return 0
```

prints

```
<h1>Hi</h1>
<p>Some <em>emphasis</em> and <code>code</code>.</p>
```

## The API

| Name | What it does |
|---|---|
| `parse(text, *, max_depth=default_max_depth, front_matter=False, file="") -> Doc ! MarkdownError` | the typed document |
| `to_html(text, *, max_depth=default_max_depth, file="") -> str ! MarkdownError` | `parse`, `to_nodes`, each node through `html.render`, a final newline |
| `to_nodes(doc) -> List[html.Html]` | the blocks as `html` nodes, a newline text between blocks, for a page layout to embed |
| `plain_text(xs: List[Inline]) -> str` | inlines without their markup (a heading as a page title, an image's alt); a line break reads as a space |
| `default_max_depth` | 32 |

Every text parses; the only errors (`MarkdownError(msg, file, line, col)`,
`str()` gives `file:line:col: msg`) are nesting deeper than `max_depth`
and bad front matter.

## The document

`Doc(blocks: List[Block], front_matter: toml.TTable)`.

`Block` is one of `Heading(level, children, line)`,
`Paragraph(children, line)`, `CodeBlock(info, text, line)` (`info` the
fence's info string, `text` its lines each ending in a newline),
`BlockQuote(children, line)`, `BulletList(items, tight, line)`,
`OrderedList(items, start, tight, line)` (`items` are
`ListItem(children, line)`) and `ThematicBreak(line)`. Lines are 1-based
lines of the whole text, front matter included.

`Inline` is one of `Text(text)`, `Code(text)`, `Emph(children)`,
`Strong(children)`, `Link(url, title, children)`, `Image(url, title,
alt)`, `SoftBreak()` and `HardBreak()`. Backslash escapes and character
references are decoded in the tree; a URL is kept as written (decoded),
and the safety rules apply when it is rendered.

## The subset

- ATX headings `#` to `######` (an optional closing `#` run is dropped).
- Paragraphs; a line ending inside one is a soft break, after two spaces
  or a backslash a hard break (`<br>`).
- Emphasis and strong emphasis with `*` and `_`, by CommonMark's
  delimiter-run rules (intraword `_` is literal).
- Code spans of any backtick run length.
- Fenced code blocks (three or more backticks or tildes); the info
  string's first word becomes `class="language-<word>"` on the `code`.
  Indented code blocks (four spaces).
- Bullet lists (`-`, `+`, `*`) and ordered lists (`1.`, `1)`, a start
  other than 1 kept), nested by indentation, tight or loose as CommonMark
  decides (a tight list's paragraphs render without `<p>`); a change of
  bullet or delimiter starts a new list.
- Block quotes, nested, with lazy continuation lines.
- Inline links `[text](url "title")` and images `![alt](url "title")`,
  the destination in `<...>` or bare with balanced parentheses, the title
  in `"`, `'` or `(`.
- Thematic breaks `---`, `***`, `___`.
- Backslash escapes of ASCII punctuation; numeric character references
  (`&#65;`, `&#x41;`) and the common named ones (`&amp;`, `&lt;`, `&gt;`,
  `&quot;`, `&apos;`, `&nbsp;`, `&copy;`, `&reg;`, `&trade;`, `&mdash;`,
  `&ndash;`, `&hellip;`, `&laquo;`, `&raquo;`, `&times;`, `&rarr;`,
  `&larr;`); any other `&` is text.
- Tabs count to the next multiple of 4 columns where indentation matters.
- CRLF and CR line endings read as LF; a NUL byte reads as U+FFFD.

Not in the subset (the epic #1610 keeps them): setext headings (a `---`
under a paragraph is a thematic break), reference links and definitions,
autolinks, raw HTML (always text here), GFM tables, task lists,
strikethrough and footnotes, and the full table of named references.

## Front matter

With `front_matter=True`, a text whose first line is `+++` opens TOML front
matter closed by the next line that is `+++`; it is read with
`toml.parse` into `Doc.front_matter` (an empty table otherwise, and always
without the keyword). An unclosed block or invalid TOML is a
`MarkdownError` at the document's line:

```velo
match markdown.parse(src, front_matter=True, file="post.md"):
    case markdown.MarkdownError(m, f, l, c):
        print(str(markdown.MarkdownError(m, f, l, c)))
    case d:
        title: str = toml.get_str(d.front_matter, "title") !
```

## Safety

- All text goes into `html.Text` nodes (`& < >` escaped); `<div>` in the
  source shows as `&lt;div&gt;`.
- A link renders as `<a href>` only when its URL is relative (no scheme
  before the first `/`, `?` or `#`) or its scheme is `http`, `https` or
  `mailto`, read as a browser reads it: case folded, whitespace and
  control bytes dropped. Otherwise the link renders as its text, and an
  image as its alt text. So `html`'s own scheme check never faults on a
  document.
- Spaces and control bytes in a URL are percent-encoded; titles and alt
  texts are attribute values, escaped by `html.render`.

## Bounds

docs/dos-census.md row F28: block nesting and inline nesting are each at
most `max_depth` levels; past that `parse` fails at the line. The block
phase reads a container's lines as views (no copy per level), so it is
linear in the text times the nesting depth; the inline phase uses
CommonMark's delimiter algorithm over a linked list, finds a code span's
closing run through a table, bounds a destination's parentheses at 32
and remembers a title's failed search for its closing quote, so the
pathological inputs of the CommonMark suite stay linear (`markdown_bounds`
renders the cmark suite's quadratic shapes at a length where a quadratic
parser runs past the test's clock). `max_depth` is 1 to 256; another
value is a fault.

Memory is linear too, but large: a parse holds a few hundred bytes per
input byte at depth 1 (about 190 MB for 1 MB of plain words, natively),
more with nesting (about 4 KB per byte for lazy lines under 31 nested
quotes), and a task's calls accumulate until the task ends. A caller
rendering untrusted text caps its size first.

## Differences from CommonMark's reference output

The HTML is equivalent to the reference renderer's but not laid out the
same: a loose list item is `<li><p>a</p></li>` on one line, an empty
block quote keeps a blank line, the whitespace past 4 columns on a blank
line of indented code is dropped, and a code span's continuation lines
lose their leading whitespace. `to_html` takes no `front_matter`: a
document with front matter goes through `parse(text, front_matter=True)`
and `to_nodes`.
