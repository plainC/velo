<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# HTML library: templates, cached rendering, parsing (gitea #56)

## Current state (2026-11-27): RULED (DEC-HTML-1..33; DEC-HTML-5 (b), the JS/CSS seam, §2.7); P1, T1 and C1 BUILT (the 0.1.4 scope is complete)

**Landed (generation, the 0.1.4 scope ruled 2026-11-15):** the stdlib
`html` module (`src/velo/lang/stdlib/html.velo`, naming.md R122): `type Html
= Element | Text | Raw`, `Attr`, the fluent builder (`element`, one task per
common tag, `attr`/`raw_attr`/`flag`/`cls`/`id`/`text`/`add`/`extend`),
`document(title, body, *, lang)` (a required `lang`, the viewport meta;
DEC-CSS-21, #1535), `render` into one list of pieces, context escaping (text; quoted
attribute values; validated names; the URL-scheme guard; the `on*`/`srcdoc`/
`style` refusal; void elements; `</script` in raw text), and
`http.response_html`. H1 f68e809a1; H2, H3 and the refusal 67b818554. Both
backends, native, parity-pinned by `test_lang_codegen_html`.

**Designed here, ruled 2026-11-27:** (a) templates (§2), (b) cached
rendering (§3: a documented pattern over a `shared Dict[str, str]` an owner
task publishes, no `Signal`/`Memo`), (c) parsing (§4). Every name and
choice is a `DEC-HTML-N` in §6; the user took every recommendation, except
DEC-HTML-5, (b) narrowed to the JS/CSS seam of §2.7.

**P1 built (§4, naming.md R130):** `html.parse` with `HtmlError`,
`max_depth` and `allow_code`; the `_loads_code` table read by `attr`,
`render` and `parse` (DEC-HTML-25 (a), plus SVG's
`script href`/`xlink:href` and `frame src`, narrowed by DEC-HTML-27 (a):
`link href` takes the scheme check, `meta content` is refused only
beside `http-equiv`, `_meta_redirects`); attribute names widened
(DEC-HTML-21). Pins: `111_html_parse.velo` via `test_lang_codegen_html`,
the `lang_html_parse_big` system row.

**Slice plan (§7):** for 0.1.4, P1, T1 and C1 (the cache example and
README section) are built. Later: the `h"…"` literal as sugar over T1, pre-rendered static
runs, a bounded cache type, an HTTP response cache with ETag, browser-grade
tree construction, tree queries, a sanitizer.

**Before T1 (§2.6 probes):** the macro sub-check gained module scope
(DEC-HTML-28, gitea #1510) and fuel per literal byte (DEC-HTML-29/30,
`VELO_CONFIG_MACRO_FUEL_PER_BYTE` = 256; `html.parse` costs ~100/byte).

**T1 built (§2, naming.md R132-R134):** `@template` in the stdlib module
`htmltemplate`. It marks each hole with a control-byte sentinel, parses the
literal with `html.parse(allow_code=True)`, decides each hole's context in
one pass over the marked text (`_contexts`: tag or attribute name, quoted
or unquoted value, comment) and from the tree (element content, RCDATA,
script/style), asks `html.attr_admits` (DEC-HTML-33, the one table) for an
attribute hole, and expands to `html.element(...)` with `attr`/`raw_attr`/
`flag` calls and one `extend([...])` per element (a chain of `add`s nests
too deep for reify). Literal decoding is `ast.str_value`/`str_literal`
(DEC-HTML-31/32). Pins: `114_html_template.velo` and
`115_html_template_refused.velo` via `test_lang_codegen_html`. The bench
row is deferred to C1 (§7). A template of any size lowers natively (gitea
#1522, `116_html_template_big.velo`; sizes and costs in §7).

**C1 built (§3):** `examples/html_cached.velo`, both patterns over a `shared
Dict[str, str]`, no new names (the catalog and item pages use `@template`; the
builder chain stays in the bench); the README section "Caching a rendered
page"; the system rows `lang_example_html_cached` and, under `--cores 1` and
`4`, `cores_html_cached_*` (VM) and `cores_native_html_cached_*`. Bench rows
37 (builder chain) and 38 (`@template`) render the same 2000-card page; the
bytes match. A struct method may reach a task holding an `@template`: the
macro sub-program leaves out the methods whose code reaches one (gitea
#1531), and the example's handler calls one.

**Render and foreign content (gitea #1921, §1.1):** a `script`/`style`
text is verbatim only where a browser reads it as raw text; inside `svg`/
`math` and below a text-content element it is escaped; an element that
breaks out of foreign content, one that would end its raw-text ancestor
early, a `frameset` and an `svg`/`math` below a `select` fault (gitea #1969);
text and attribute values write a CR as `&#13;` and a NUL as U+FFFD (#1968).

**Next slice reads:** §6 (the rulings), then the section of the part the
slice builds, then §7.

## 1. What is fixed already, and what this round must respect

- **Static, no boxing, both backends** (CLAUDE.md). Everything below is
  ordinary velo in `html.velo`. The tree is the existing `Html` sum, a
  recursive `List[<sum>]` field: `json`'s `Json` proved that shape lowers
  natively. The work adds no checker rule and no backend arm, except
  DEC-HTML-1 (b) if the user takes it.
- **The H1/H2 safety stance stays.** Text and attribute values are escaped
  where they are rendered. Markup enters only through `Raw`, and code-bearing
  attributes only through `raw_attr`. A programmer's mistake (an invalid
  name, a child on a void element) FAULTS. A template or a parse must not
  open a way around any of that.
- **Errors vs faults** (the `json` precedent): malformed INPUT DATA is a
  value, `! HtmlError`; a PROGRAMMER's mistake faults; a TEMPLATE mistake is
  a compile error (the template is source).
- **Names are the user's** (naming freeze): every name below is a proposal.

### 1.1 Raw text and foreign content at render (gitea #1921)

A `script` or `style` text is written verbatim only where a browser reads
it as that element's raw text. The WHATWG tokenizer switches to raw text
for a `script` or `style` start tag only when the tree builder handles the
tag by the HTML rules. Inside `svg` or `math` it handles it by the
foreign-content rules, the tokenizer stays in the data state, and
`<svg><style><img src=x onerror=alert(1)></style></svg>` builds a live
`img` (the `img` also breaks out of the `svg`). So `render` tracks, per
element, how a browser will process its start tag (`_Ctx`, `_ns_of`,
`_inner_ctx` in `html.velo`):

| Where the `script` / `style` sits | Its text |
|---|---|
| an HTML element, below none of the elements in the next rows | verbatim, with the `</script`/`</style`/`<!--` faults |
| inside `svg` or `math` (nested, `svg` in `math`, `math` in `svg`, an `svg` in a MathML `annotation-xml`), at an `mglyph`/`malignmark` | **escaped** like any text |
| at an HTML integration point (SVG `foreignObject`, `desc`, `title`; a MathML `annotation-xml` whose first `encoding` is `text/html` or `application/xhtml+xml`) or a MathML text integration point (`mi`, `mo`, `mn`, `ms`, `mtext`), and below | HTML again: verbatim |
| below `textarea`, `title`, `xmp`, `iframe`, `noembed`, `noframes`, `noscript`, `plaintext` (their content is text; `noscript`'s is markup with scripting off) | **escaped** |
| a `style` below a `select` | verbatim when the text holds no `<`, else **escaped**: a browser on the older select rules (html5lib, Firefox and Safari today) drops the `style` start tag and reads its text as markup, where only a `<` can open a tag (`<input autofocus onfocus=...>` then leaves the select); on the current rules (Chromium) it is raw text. A `script` below a `select` is raw text on both, so verbatim |

**Escaping, not refusing, is the rule for foreign content**, because it
loses nothing there: in the data state a browser decodes `&lt;`, `&gt;`
and `&amp;` back, so an escaped `svg` `style` is the same CSS, and the
same text is well-formed XML when the SVG is served on its own. Where the
element's text is markup to a browser anyway (`textarea`), escaping keeps
it text.

**The model must be the browser's, so the ways a browser builds a
different tree inside foreign content are closed (the select case, a third,
is below):** an element at which a
browser leaves foreign content (the WHATWG breakout list: `b`, `big`,
`blockquote`, `body`, `br`, `center`, `code`, `dd`, `div`, `dl`, `dt`,
`em`, `embed`, `h1`-`h6`, `head`, `hr`, `i`, `img`, `li`, `listing`,
`menu`, `meta`, `nobr`, `ol`, `p`, `pre`, `ruby`, `s`, `small`, `span`,
`strong`, `strike`, `sub`, `sup`, `table`, `tt`, `u`, `ul`, `var`, and a
`font` with `color`, `face` or `size`) FAULTS at render, and a void element
(`input`, `link`, ...) gets an end tag there, since a browser closes no
foreign element by itself. Without the first, a breakout closes the `svg`
and a LATER sibling's `math > foreignObject > style` lands in MathML (not
an integration point) while `render` thought it was SVG; without the
second, a sibling lands inside the unclosed `input`.

An `svg` or `math` element below a `select` FAULTS too (gitea #1969): a
browser on the older select rules (the "in select" insertion mode) ignores
the start tag, so its children land as HTML where `render` modelled foreign
content. Text and attribute values also write a CR as `&#13;` (a parser
turns a raw one into LF) and a NUL as U+FFFD, as `xml` does (gitea #1968).

**Below a raw-text element the markup can still be live**, so `render`
keeps modelling namespaces there (only the verbatim text is switched off,
by the outermost such element's tag) and closes the ways it comes alive:
an element named like that outermost element (`title > title`,
`textarea > TEXTAREA`, `noscript > noscript`) FAULTS, since its end tag
would end the text early and make the siblings after it live; and an HTML
`frameset` FAULTS anywhere, since a browser ignores one after any content
and keeps its children as ordinary markup in the frameset's parent (a
frameset it honours drops its content, so nothing is lost by refusing it;
`parse` and templates refuse it already). `noscript` with scripting off is
live markup and needs nothing more: the modelling continues below it.

**Assumptions.** `render`'s output lands where a browser reads HTML start
tags by the HTML rules (a page, or an HTML element's content). Inserted
into an `svg` element's `innerHTML`, a top-level `style` is foreign; a
`Raw` that opens `svg` or `math` is the programmer's to close, as a
`raw_attr` is. `parse` refuses `svg`, `math`, `frameset`, `xmp`,
`noembed`, `noframes`, `noscript` and `plaintext`, and a `style` in a
`select`, so it never builds these trees; a template refuses foreign content at compile time (`<svg> is
not parsed`); a `{node}` hole holding such a tree is rendered by these
rules. Pins: `163_html_foreign.velo` via `test_lang_codegen_html`, each
expectation checked against html5lib and headless Chromium when written.

## 2. Templates

### 2.1 The problem

The issue wants "more safe than full string templates" and still fluent.
A string template (`f"<div class=\"{c}\">{x}</div>"`) is unsafe because the
holes are joined as text: the program never learns that `{x}` sits in text
and `{c}` in an attribute value, so it cannot escape each for its context.
The JS answer is a tagged template literal: `html` receives the literal
parts and the hole values apart. Velo has no tagged literals. An f-string
is desugared at PARSE time into `"…" + str(h) + "…"`, so the parts are gone
before anything could ask about them.

### 2.2 Options (DEC-HTML-1)

- **(a) A stdlib procedural macro: `@template("…", h1, h2, …)`.** The macro
  is ordinary velo (`@macro task template(src: Expr, *holes: Expr) -> Expr
  ! MacroError`). The first argument must be a `str` literal, plain or
  triple-quoted for a multi-line template. `{}` marks a hole, filled in
  order from the variadic (str.format's auto-numbering), and `{{`/`}}` are
  literal braces. At compile time the macro tokenizes the literal with the
  SAME tokenizer `parse` uses (§4), builds the tree and decides each hole's
  context. It returns an `Expr` of builder calls (§2.4). Costs: no lexer,
  parser, checker or backend change, and a second consumer of the
  tokenizer, which is also its best test. It needs `import html` at the
  caller (DEC-HTML-9), and the macro cannot see hole TYPES, so the hole
  spelling says which kind of value a hole takes (DEC-HTML-4).
- **(b) A template literal, `h"…"` / `h"""…"""`.** A new lexer row and a
  parser arm, like `f`. The checker types each hole, so a single `{x}`
  accepts a `str` as escaped text and an `Html` as a child. The literal
  parts need an HTML tokenizer in C, in the front end, a second copy beside
  the velo one in §4. It is new syntax and a new prefix letter. It is the
  nicer spelling, and it could later desugar INTO (a) once the checker can
  hand the macro the hole types.
- **(c) Builder only** (today). Safe and fluent, but a page that is mostly
  static markup reads poorly as a chain.
- **(d) A run-time `Template` value**: parse a template string once, fill
  `Dict[str, str]` holes. Errors arrive at run time, every hole is a `str`
  (an `Html` child hole would need a box or a second dict), and it is the
  string template the issue wants to avoid, with escaping added.

**Recommend (a)**, with (b) as later sugar (§7). It is the only option that
checks at compile time, adds no syntax and keeps one tokenizer.
`macros-design.md` already names this use: "a `@sql("select …")` DSL is a
*string* argument the macro parses in velo at compile time".

### 2.3 Contexts: a `{}` hole cannot inject markup or script (DEC-HTML-5, -6, -25)

The macro sees the literal parts, so it knows where every hole sits before
the program runs. Each hole lands in exactly one context, and each context
has one rule. The claim the rules prove: a `str` hole can neither add markup
nor run script, in any position the table admits. A `{node}` hole carries
the node's own trust, as `add` does: a `raw(...)` or a tree parsed with
`allow_code=True` is what it is.

| Hole position | Rule |
|---|---|
| element content (`<p>{}</p>`) | a `str` becomes `Text` (escaped at render); a `{node}` hole takes an `Html` child |
| a whole attribute value (`href={}`, `href="{}"`, `href='{}'`) | `attr(name, value)`: escaped at render (single quotes in the source change nothing: render always double-quotes), the URL-scheme guard on a URL attribute |
| part of a quoted value (`class="btn {}"`) | the parts concatenated, then `attr` as above |
| a `title` or `textarea` body (RCDATA) | `Text`, escaped |
| a `{node}` hole anywhere but element content (an attribute, RCDATA, a partial value) | **compile error**: only element content takes a node |
| an attribute that LOADS code or rebases URLs: `script src`, `base href`, `object data`/`codebase`, `embed src`, `iframe src`/`srcdoc`, a `meta content` beside `http-equiv`, and SVG `animate`/`set`/`animateMotion` `values`/`to`/`from`/`by`/`href`/`attributeName` (`html.attr_admits`, DEC-HTML-33; `link href` and a plain `meta content` are ordinary values, DEC-HTML-27) | **compile error** (DEC-HTML-25): an attacker's `https:` URL passes a scheme guard and still runs script; the literal tag and attribute name make the refusal decidable at compile time |
| inside `<script>` or `<style>` | **compile error today; reserved for the js / css libraries** (§2.7) |
| any attribute of a `script` or `style` element (`type`, `nonce`, `integrity`, ...) and an `http-equiv` | **compile error**: a run-time value would decide whether, or how, the programmer's literal code or `meta` runs |
| in a tag name, an attribute name, a comment, a doctype, an unquoted partial value (`a={}b`), any raw-text element of DEC-HTML-16 | **compile error** |
| the value of a code attribute (`onclick={}`, `style=`, `srcdoc=`) | **compile error**; the `on*` and `style` rows are **reserved for the js / css libraries** (§2.7), `srcdoc` stays refused: the name is literal, so the refusal `attr` makes at run time becomes a compile-time one; written out literally (`onclick="go()"`) it expands to `raw_attr` |

Malformed markup in the literal parts (an unclosed element, a mismatched end
tag, a child of a void element) is a compile error at the template, naming
the line. A literal `on*` attribute with a literal value is the
programmer's own code, so it is allowed through `raw_attr`. A literal
`javascript:` URL is allowed for the same reason. A HOLE in a URL attribute
keeps the run-time scheme guard. That guard faults today (DEC-HTML-6
decides whether a template hole keeps that or renders an inert URL, as Go's
`#ZgotmplZ` does).

The run-time guard behind `attr` has the same gap as row "LOADS code"
above: `_check_url` knows five attribute names, and `attr("src", url)` on a
`script` element passes it. DEC-HTML-25 also asks whether `attr` and
`render` refuse those element/attribute pairs at run time (recommended: yes,
in P1, as one table both the macro and `attr` read).

### 2.4 Expansion (DEC-HTML-7, -8)

`@template("<p class=\"note {}\">Hi {}</p>", kind, name)` expands to (the
shape, hygiene renaming aside):

```
html.element("p").attr("class", "note " + kind).extend([html.Text("Hi "), html.Text(name)])
```

(the children go in one `extend`: a chain of `add`s nests a call per child,
and a long one outgrows the macro bridge's reify depth). The result is one
`Element`, so it chains (`.add(...)`) and composes with
the builder. A template has exactly one root element (DEC-HTML-7); several
siblings go in a list of templates. Whitespace-only text between tags that
holds a newline is dropped (except inside `pre`, `textarea`, `listing`,
where whitespace is content), as JSX drops it, so an indented multi-line
template renders as compactly as the builder (DEC-HTML-8). Run-time cost
equals the hand-written chain. Pre-rendering static runs to `Raw` once at
compile time (lit-html's lesson) is a later optimisation: it would make the
result an opaque string, not an `Element`.

### 2.5 Hole kinds (DEC-HTML-3, -4)

A macro runs before the checker resolves types (DEC-MACRO-8), so a hole's spelling carries
its kind: `{}` takes a `str`, and `{node}` takes an `Html`. A hole is NOT
wrapped in `str()`, unlike an f-string hole: `str(element)` is the opaque
`#<Element>`, so a wrapped `{}` handed an `Element` would put that text on
the page in silence. An `int` hole is a type error at the expanded call, so
the program writes `str(n)` or `f"{n:.2f}"`.

### 2.6 What T1 must prove first (probe, step 0 of the slice)

- A procedural macro in a stdlib module, invoked from a user module, taking
  a `str` literal `Expr` and `*holes: Expr` (DEC-MACRO-11 binds them; no
  cross-module procedural macro with a variadic is pinned yet).
- Its output spells `html.element(...)`. A reified `Attr` is resolved at the
  use site, so the caller must have `import html` (DEC-HTML-9;
  `queryas.velo`'s "PRECONDITION" paragraph records the same rule for
  `pq.*`).
- Fuel: the tokenizer inside the sub-VM over a 300-line template, measured
  against `VELO_CONFIG_MACRO_FUEL`. A template that runs out is a compile
  error naming the bound, never a hang. (Measured: ~100 steps per byte;
  ruled DEC-HTML-29/30, fuel scales with the literal, see Current state.)
- The tokenizer reachable from the macro must pass the purity walk: no
  `print`, no I/O, no park. `fault` inside it is replaced by an error value
  (it returns `HtmlError`, which the macro turns into a `MacroError`).
- The literal arrives as the raw lexeme: `ast.Str.text` is the source slice,
  quotes included, escapes undecoded (`ast.velo`'s `Str`). The macro must
  strip a single or a triple quote, decode every velo escape, re-escape the
  text it emits when it reifies a `Str`, and map a byte offset back to a
  source line for its errors. `queryas.velo`'s `_sql_text_of` handles one
  quote and two escapes only, so this is ONE shared helper in `ast`, not a
  second partial copy.
- Whether a dotted invocation (`@html.template(...)`) parses at all; no
  case in the tree uses one, so the plan assumes the imported name.

### 2.7 Addendum: the JS and CSS seam (DEC-HTML-5 (b), ruled 2026-11-27)

The user ruled (b), then narrowed it: JS and CSS get their own libraries
later, and the HTML library builds no escaper for either. What (b) means now
is a SEAM:

- **Today** a hole in a JS context (a `<script>` body, an `on*` attribute
  value) or a CSS context (a `<style>` body, a `style` attribute value) is a
  compile error, exactly as under (a). `attr` and `render` keep refusing
  `on*` and `style` at run time (DEC-HTML-19 and -25 are unchanged).
- **Later** a hole in those rows takes a TYPED value from the js or css
  library, a value whose own library guarantees it is safe for that context.
  The template then admits the hole and routes it through `raw_attr` or a
  raw-text child, as it routes a literal code attribute today. No `{}` str
  hole is admitted there, ever: the library's type is the proof.
- **The rows stay distinct** in the context table, so that admitting them is
  one change per row and no other row moves. `srcdoc`, `javascript:` URLs
  and the code-loading pairs of DEC-HTML-25 are not part of the seam.
- **No type is named here.** The value types, their hole marker and how the
  macro tells them apart (it sees no types, §2.5) belong to those libraries'
  own design rounds.

## 3. Reactive and cached rendering

### 3.1 What the issue's signals are, and what velo has instead

`createSignal`/`createMemo` (Solid, Preact signals) are a CLIENT-side
model. A signal's subscribers are DOM nodes, and a write re-runs the bound
expressions in the browser. Velo renders on a server and sends a string, so
nothing would subscribe to the server's signal: the `onclick` in the
issue's sketch runs in the browser, not in velo. The server-side questions
in the issue are real, though: render when the data changes or when a
request comes, keep the result for the next user, and reuse fragments.
Velo answers them with what it already has:

- **A signal is a `Chan`, with an owner task** that holds the state,
  receives updates and acts on them. The scheduler already wakes it when a
  message arrives.
- **A memo is a cache entry keyed by its inputs.** The key holds a version
  or the inputs themselves, so an entry is never invalidated, only
  superseded.
- **The cache is a `shared Dict[str, str]`** (gitea #68). Handlers read it
  without a lock or a message (a read is 20-40 ns, against about 330 ns for
  a round trip to an owner). `setdefault` is one get-or-insert commit, so
  two handlers that miss at once both render, but only the first result is
  kept (no torn entry; the duplicate render is the price, and it is
  idempotent).

**Recommend: no `Signal`/`Memo` types** (DEC-HTML-10). A server-side
`Signal[T]` would be a `Chan[T]` and an owner task under a second name.

### 3.2 The two configurations the issue names

- **Render on change.** An owner task `recv`s updates (a product changed,
  stock moved). It re-renders the affected pages and writes
  `pages["/"] = page`. A handler only reads: `response_html(200,
  pages["/"])`. A request does no render work, and a change costs one
  render however many readers follow it. This suits pages read far more
  often than they change.
- **Render on request, cached for the next users.** The handler builds the
  key from the inputs (`f"/item/{id}:{version}"`), and on a miss renders and
  `setdefault`s. It resolves `id` against the known items FIRST (an unknown
  one is a 404 and inserts nothing), so the key set stays bounded (§3.4). This suits a large or sparse key space, where rendering
  everything up front wastes work.

Both are 20-line patterns over existing primitives. C1 ships them as an
example (`examples/html_cached.velo`, self-contained like `html_page.velo`)
and a README section, and names nothing new (DEC-HTML-11, -13).

### 3.3 Fragment caching

A cached fragment is a rendered `str`. It goes back into a tree through
`raw(s)`. That is sound, because `render` produced the string, but it
dilutes the rule that `raw(` marks markup the programmer vouches for
(DEC-HTML-12 asks whether a distinct sum member is worth breaking every
`match` over `Html`). A fragment's key names its inputs in the same way.

### 3.4 Memory and placement

A `shared Dict` never evicts. The pattern keys by ROUTE and VERSION, a set
that stays bounded, and the README says so. A key built from raw request
input is an unbounded cache, and a remote client could fill it. A bounded
cache type (LRU or clear-when-full) waits for a measured need (§7). Under
`--cores N` the handlers are placed on other schedulers. A shared handle in
the handler struct is the supported way to reach the same data from all of
them (`examples/http_stats.velo` holds `shared Dict` fields in its
handler struct). C1 runs its example under `--cores 4` too.

### 3.5 HTTP

A per-route response cache (`GET` only, keyed by the path, with an `ETag`
from the body's hash and `304` on `If-None-Match`) belongs in `http`, not
`html`, and is later work (§7). Nothing in C1 forecloses it.

## 4. Parsing

### 4.1 Grade (DEC-HTML-16)

- **(a) A strict subset.** The tokenizer follows WHATWG's states for what it
  admits: data, tag open and close, attribute names, quoted and unquoted
  values, self-closing, comments, doctype, raw text (`script`, `style`) and
  RCDATA (`title`, `textarea`). The tree builder takes explicit nesting,
  void elements, and the implied end tags of a FIXED list (`p li dt dd tr
  td th option`, closed by a sibling or the parent's end tag, the cases
  hand-written HTML relies on). Anything else is `HtmlError`: a stray or
  mismatched end tag, a misnested `<b><i></b>`, a `<table>` child needing
  foster parenting, the other elements WHATWG reads as raw text (`xmp
  iframe noembed noframes noscript plaintext`), where a plain tree would
  differ from the browser's, and foreign content (`<svg>`, `<math>`: their
  CDATA and their own `<style>` follow other rules). A template refuses the
  same set at compile time.
- **(b) Browser-grade tree construction**: the insertion modes, the
  adoption agency, foster parenting and the html5lib test suite. That is
  thousands of lines and its own epic. It is worth doing only for scraping
  arbitrary pages.

**Recommend (a)** for 0.1.4: parse templates, fixtures, your own pages and
well-behaved input, and fail cleanly on the rest. (b) stays open.

**As built (P1).** The rule that decides every case: where a browser builds
the tree the markup spells, `parse` builds the same tree; where a browser
would RESTRUCTURE the markup, `parse` refuses it.
- A start tag closes an element only when that element is the current one
  (`<p>a<div>`, `<li>a<li>`, `<td>a<tr>`, `<h1>a<h2>`, and their cascades,
  `<ul><li><p>a<li>`). One that would close an element further out (`<p><span>a<div>`,
  `<td><p>a<td>`) is an `HtmlError`, as are `<a>` in `<a>`, `<form>` in
  `<form>`, `<button>` in `<button>`, `<nobr>` in `<nobr>`, and a ruby part
  (`rb rt rp rtc`) inside another. The search stops at WHATWG's scope
  boundaries, so `<li><ul><li>` nests. An end tag closes a left-out `p`,
  `li`, `dd` or `dt` only when a browser lets it (a block, list, heading,
  form, button, table, `template` or `object` end tag); a formatting or other end tag reaching
  one (`<b><p>x</b>`, `<span><p>x</span>`) is an `HtmlError`, since a
  browser ignores it or restructures the tree (the adoption agency).
- `select`: only `option`, `optgroup` and `hr` open inside one (`script`
  and `template` with `allow_code`); a browser drops any other start tag
  there and keeps what follows as text, which could otherwise smuggle
  markup past the check (`<select><title></select><img onerror=...>`).
- Refused too: `image` (a browser renames it `img`), a declarative shadow
  root (`template shadowrootmode`), a NUL byte. The void elements include
  `keygen`, `bgsound` and `basefont`.
- `max_depth` bounds time as well as the stack: each start tag walks the
  open elements, so nesting `d` deep costs `d` squared steps; keep it in
  the hundreds (the VM takes about 47 s for 3 000 levels).
- Tables: a `tr` directly in `table` gets the implied `tbody` a browser
  inserts. Anything a browser would move out of a table (text that is not
  whitespace, an element other than `caption colgroup thead tbody tfoot
  tr`) is an `HtmlError`, as is a table part outside its parent (`<td>` at
  the top, `col` outside `colgroup`).
- `html`, `head` and `body` tags are dropped and their content kept, as a
  browser parsing a fragment drops them; `frame`/`frameset` are refused.
- A comment a browser ends elsewhere (`<!-->`, `<!--->`, a `--!>`) is an
  `HtmlError`, so a check by `parse` cannot hide markup a browser shows.
  So is an end tag with more than its name (`</p foo>`), and a `script`
  body holding `<!--` (the script-data escape states are not read).
- Newlines are normalized (CRLF and CR to LF) and the newline right after
  `<pre>`, `<listing>` and `<textarea>` is dropped (an `&#10;` included),
  as a browser does.

### 4.2 The surface (DEC-HTML-14, -15, -20)

```
task parse(text: str, *, max_depth: int = 256, allow_code: bool = False)
        -> List[Html] ! HtmlError
error struct HtmlError:
    msg: str
    pos: int      # byte offset, as JsonError's
```

It parses a FRAGMENT: a list of top-level nodes, with a leading doctype
skipped. `parse_document` (implied `html`/`head`/`body`) is (b)'s
territory. Nesting deeper than `max_depth` is an `HtmlError`, not a fault:
the input is data. There is no size limit, because the text is already in
memory and the tree is linear in it. The constant is large (a few bytes of
`<a>` become an `Element` with two lists); `lang_html_parse_big` measures
the factor, and DEC-HTML-20 (c) is the `max_nodes` bound if it is too big.
`render` recurses, so the depth bound also protects the render that
follows.

### 4.3 What a parsed tree holds (DEC-HTML-17, -18, -21, -22)

- **Character references** are decoded into `Text.v` and attribute values.
  The numeric forms are complete, with WHATWG's windows-1252 remap of
  128..159. The named ones are a FIXED small table (`amp lt gt quot apos
  nbsp copy reg hellip mdash ndash laquo raquo`), and the table names a
  browser also reads without their `;` decode as a browser decodes them (in
  text always, in an attribute value unless a letter, digit or `=`
  follows). A `&name;` outside the table is an `HtmlError`: a browser knows
  2 231 names, and keeping one literal would let the tree say something
  other than the page (`javascript&colon;`). A name outside the table
  written without its `;` stays literal, in text and in attribute values;
  a browser decodes some of those (`&eacute`), so there the tree and the
  page differ (no scheme can be spelled that way: the legacy names hold
  no `:`).
  `render` re-escapes, so a round trip normalises the markup: the result is
  equivalent, not byte-identical. A value that goes to `raw_attr` (a
  template's literal code attribute or `javascript:` URL, a parsed one
  under `allow_code=True`) keeps its UNDECODED source text: `raw_attr`
  re-escapes only `"`, so a decoded `a&amp;lt;b` would render as `a&lt;b`
  and reach the browser as `a<b` (DEC-HTML-23).
- **Comments, doctype, CDATA and processing instructions are dropped**: the
  `Html` sum has no member for them, and adding one breaks every exhaustive
  `match` over `Html`.
- **Tag and attribute names are lowercased** (the HTML5 tokenizer's rule);
  the builder keeps what the program wrote.
- **Attribute names:** the builder's `[A-Za-z][A-Za-z0-9-:]*` refuses
  names with `_` or `.` (`data-user_id`), which real pages carry.
  DEC-HTML-21 widens ATTRIBUTE names, in the builder and the parser alike,
  to `[A-Za-z_:][A-Za-z0-9_.:-]*`, the ASCII subset of an XML
  Name. Tag names stay as they are. A name outside the rule is `HtmlError`
  in `parse`, and a fault in the builder as today.

### 4.4 Parsing is not sanitizing (DEC-HTML-19)

A parsed `onclick`, `style`, `srcdoc` or `javascript:` URL is the INPUT's
code, and so is a parsed `<script>` or `<style>` element, and an `iframe`,
`object`, `embed`, `base`, `meta` or `link` (each loads or redirects
something). Three outcomes are possible: (a) `parse` fails with
`HtmlError` on any of them, unless `allow_code=True` keeps the attributes as
`raw_attr` attributes and the elements as they are; (b) they are kept, and
`render` faults on the attributes later (a fault driven by remote input)
while the elements render verbatim; (c) they are dropped in silence, a
sanitizer nobody asked for. **Recommend (a).** Every tree `parse` returns
then renders without a fault, and the program states where it allows code.
**A tree parsed from untrusted input is still NOT safe to put in a page:
`allow_code=False` guarantees a render without a fault and refuses the
code it knows, it is not an allow-list.** A real sanitizer (an allow-list
of tags and attributes) is later and separate (§7). The keyword says what
it allows rather than `trusted`, which would read as "False means safe".

### 4.5 Native and limits

The tokenizer is a `while` over `ord(s[i])` with slices, the style of
`_escape` and `json`'s `_Parser`. It lowers natively (the slice pins it
with `--why-not-native` clean and parity cases). Text runs are copied as
slices, one per run. The system row `lang_html_parse_big` parses a page of
20 000 rows under the 2 GiB cap on both backends, as `lang_html_render_big`
does for render.

## 5. Lessons from other designs

- **lit-html** (JS tagged templates): parts and values arrive apart, and
  the hole's POSITION (child, attribute, property, event) picks its
  handling, which is §2.3. It caches the static template by identity.
  Velo's later pre-render of static runs is the same idea, done at compile
  time.
- **JSX**: a compile-time transform to calls, escaping by default,
  `dangerouslySetInnerHTML` as the loud opt-in, and the newline-whitespace
  rule (§2.4). velo's `raw`/`raw_attr` play the opt-in's part.
- **Go `html/template`**: contextual autoescaping, the template parsed once
  and every hole's context inferred, with escapers for JS, CSS and URL too.
  It is the strongest prior art. Velo takes the context inference and moves
  it to compile time. It refuses the JS and CSS contexts instead of escaping
  for them: a smaller, provable rule, at the cost of
  `<script>var x = {}</script>` (write the value into a `data-` attribute,
  or JSON through `raw` deliberately).
- **Rust maud / askama**: maud is a proc-macro DSL checked at compile time,
  escaping by default with `PreEscaped`; askama compiles Jinja-syntax files
  against a struct's types. Both show that the compile-time route is
  ergonomic in a static language, and askama shows that the next step,
  template FILES, needs a typed context (later, if wanted: a template file
  read at compile time is a purity question for the macro tier).
- **Jinja**: a run-time engine whose autoescape was historically OFF by
  default, the classic source of XSS in that ecosystem; `|safe` is the
  opt-in. This is the argument against DEC-HTML-1 (d) and for escaping by
  construction.

## 6. Decisions (DEC-HTML-*)

Each lists options; **bold** is the recommendation.

- **DEC-HTML-1** template mechanism: **(a) stdlib procedural macro over the
  shared tokenizer**; (b) `h"…"` literal typed by the checker; (c) builder
  only; (d) run-time `Template` value. (b) may follow as sugar.
- **DEC-HTML-2** the macro's name: **`template`** (`from html import
  template`, `@template("…", …)`; Go's `html/template`, Python's
  `string.Template`); `markup`; `fragment`; `tmpl`. No case in the tree
  uses a dotted macro invocation (a §2.6 probe), so the name is imported,
  from the module DEC-HTML-26 picks.
- **DEC-HTML-3** hole spelling: **`{}` filled in order from the variadic,
  `{{`/`}}` literal braces** (str.format's auto-numbering); `{0}` indexed;
  `{name}` (the macro would build an `Ident` from the name, which needs the
  free-reference hygiene macros-design DEC-MACRO-5 deferred, and `**kwargs`
  is refused by DEC-MACRO-11).
- **DEC-HTML-4** hole kinds: **`{}` takes a `str` (no `str()` wrap), `{node}`
  takes an `Html`**; (b) `{}` only, with nodes added afterwards by `.add`;
  (c) one `{}` typed by the checker (needs DEC-HTML-1 (b)). The marker word:
  **`node`**, or `html`, or `*`.
- **DEC-HTML-5** contexts: **§2.3's table**: text, RCDATA and attribute values
  admitted; script, style, names, comments, doctype and unquoted partial
  values a compile error; a code attribute's hole a compile error, and its
  literal value through `raw_attr`. The alternative is (b) Go's way, with JS
  and CSS escapers. **Ruled (b), narrowed to a seam (§2.7)**: JS and CSS
  holes stay compile errors until the js / css libraries supply typed
  values for them.
- **DEC-HTML-6** an unsafe URL scheme from a hole (template and `attr` alike):
  **(a) fault, as `attr` does today**; (b) render an inert
  `about:invalid#velo` with no fault (Go's `#ZgotmplZ`), so remote input
  cannot fault the handler.
- **DEC-HTML-7** template result: **exactly one root, type `Element`**; (b)
  `List[Html]` for any number of roots.
- **DEC-HTML-8** template whitespace: **whitespace-only text holding a newline
  is dropped, other text kept as written** (JSX); (b) everything kept; (c)
  every whitespace run trimmed.
- **DEC-HTML-9** the caller's `import html` precondition (the macro output
  spells `html.*`): **(a) accept it, documented, with the "unbound name
  'html'" error at the template site; file the free-reference resolution
  from the macro's own module as a macro-tier issue**; (b) fix that in the
  macro tier first (a refactor ahead of the feature: the user's call).
- **DEC-HTML-10** signals and memo: **no `Signal`/`Memo` types**; the
  server-side model is `Chan` + owner task + keyed cache (§3.1); (b) add
  them as stdlib generics.
- **DEC-HTML-11** cache surface: **(a) a documented pattern and example over
  `shared Dict[str, str]` + `setdefault`, no new names**; (b) an
  `html.Cache` struct (bounded, `get_or_render(key, f)`, needs a function
  value parameter); (c) a response cache in `http`. (b) and (c) are later.
- **DEC-HTML-12** a cached fragment in a tree: **`raw(s)`**; (b) a new `Html`
  member (`Rendered`) marking render's own output (breaks exhaustive matches
  over `Html`).
- **DEC-HTML-13** the configuration the example leads with: **render on change
  (an owner task publishes, handlers read), then render on request with a
  keyed `setdefault`**; (b) the reverse order.
- **DEC-HTML-14** parse entry point: **`parse(text) -> List[Html] ! HtmlError`
  (a fragment)**; (b) `parse` returning one `Element`; `parse_document`
  deferred with browser-grade parsing.
- **DEC-HTML-15** the error: **`error struct HtmlError { msg: str, pos: int }`**
  (`JsonError`'s shape, R2's `*Error`); (b) with `line`/`col` instead of
  `pos`.
- **DEC-HTML-16** parse grade: **(a) the strict subset of §4.1** (WHATWG
  tokenizer states, explicit nesting, void elements, a fixed implied-end
  list, everything else `HtmlError`); (b) browser-grade tree construction.
- **DEC-HTML-17** character references: **numeric complete + the fixed named
  table of §4.3, unknown names kept literally**; (b) the full WHATWG table
  (2 231 names, about 30 KB of runtime data in every app that imports
  `html`).
- **DEC-HTML-18** comments, doctype, CDATA, PIs in parsed input: **dropped**;
  (b) a `Comment` member of `Html`.
- **DEC-HTML-19** code in parsed input (the `on*`/`style`/`srcdoc`
  attributes, unsafe URLs, and the elements `script style iframe object
  embed base meta link`): **(a) `HtmlError`, unless `allow_code=True` keeps
  them (attributes as `raw_attr`)**; (b) keep them (render faults on the
  attributes, the elements pass); (c) drop them. The element list is part of
  the ruling. The keyword name: **`allow_code`**, or `trusted` (claims more
  than it delivers). Either way the docs say a parsed tree is not
  sanitized.
- **DEC-HTML-20** the depth bound: **keyword `max_depth: int = 256`, exceeded
  → `HtmlError`**, no size bound; (b) a fixed module constant; (c) also
  `max_nodes`.
- **DEC-HTML-21** attribute names: **widen to `[A-Za-z_:][A-Za-z0-9_.:-]*` in
  the builder and the parser** (tag names unchanged); (b) keep H1's rule,
  with the parser failing on the rest.
- **DEC-HTML-22** case: **the parser lowercases tag and attribute names; the
  builder keeps the program's spelling**; (b) both preserve.
- **DEC-HTML-23** round trip: **`parse` then `render` is equivalent markup,
  not byte-identical** (decoded references re-escaped, comments dropped,
  names lowercased), except that a value bound for `raw_attr` keeps its
  undecoded source text (§4.3); (b) keep the source spans to render
  byte-identical (later, for an editor).
- **DEC-HTML-24** slice order and milestone: **P1 → T1 → C1 in 0.1.4, the
  rest later (§7)**; (b) C1 first (no tokenizer needed), then P1, T1.
- **DEC-HTML-25** hole refusal by element and attribute: **(a) a `{}` hole in
  an attribute that loads code or rebases URLs (§2.3's table: `script src`,
  `base href`, `link href`, `object data`/`codebase`, `embed src`, `iframe
  src`, `meta content`, SVG animation `values`/`to`/`from`/`by`/`href`/
  `attributeName`) is a compile error, and `attr`/`render` refuse the same
  pairs at run time (one table, read by both; `raw_attr` stays the opt-in);
  P1 lands the run-time half**; (b) the template refuses them, `attr` stays
  as it is; (c) neither (the scheme guard only).
- **DEC-HTML-26** where `@template` lives: **(a) a separate stdlib module
  (proposed `htmltemplate`, after Go's `html/template`; `from htmltemplate
  import template`) that imports `html`'s tokenizer**, so an app that only
  builds pages does not merge `ast`, the precedent `queryas` over
  `sqlparse` set; (b) inside `html` (`from html import template`), which
  makes every `import html` merge `ast.velo`. The module name is part of the
  ruling (`markup` is the alternative).
- **DEC-HTML-27** (ruled (a) 2026-11-27) the code-loading rule, narrowed:
  `link href` is an ordinary URL attribute (the scheme check), and `meta
  content` is refused only on a `meta` that also has `http-equiv`, judged
  per element over its attributes in any order (`_meta_redirects`, read by
  `attr`, `raw_attr`, `flag`, render and parse); the rest of DEC-HTML-25's
  table stays.

## 7. Slice plan

| Slice | What | Milestone |
|---|---|---|
| **P1** | the tokenizer + tree builder in `html.velo`, `parse`, `HtmlError`, `max_depth`, `allow_code`, the attribute-name widening (DEC-HTML-21), the run-time half of DEC-HTML-25, the named-reference table; parity cases (new `tests/lang_cases/codegen/NN_html_parse.velo`), the error and limit cases, `lang_html_parse_big`, `--why-not-native` clean, naming.md R-row | 0.1.4 |
| **T1** | step 0 = the §2.6 probes (incl. the shared literal-decoding helper in `ast`); `@template` in its module (DEC-HTML-26) over P1's tokenizer, the §2.3 contexts with a compile-error case per refused context, the expansion of §2.4, a parity case per admitted context (BUILT; the bench row beside the render row is deferred to C1: the expansion is the hand-written builder chain, so it measures the same code) | 0.1.4 |
| **C1** | `examples/html_cached.velo` (render on change + on request, under `--cores 4` too) and the README section; no new names; the deferred bench rows 37/38 (BUILT) | 0.1.4 |
| later | `h"…"` sugar over T1 (DEC-HTML-1 (b)); static runs pre-rendered at compile time; `html.Cache` (bounded); the `http` response cache with `ETag`/`304`; browser-grade parsing and `parse_document`; tree queries (by tag, id, class; text content); an allow-list sanitizer; template files | 0.2.0+ |

Template size (gitea #1522, provisional numbers on a loaded 32-thread box, gcc
15 -O0): an expansion is one statement with about four sequenced temps per
element that has text, so a page of 2000 such elements emits 8000 temps.
The emitted chain is flat (paren depth 12 at any size). `--emit-c` takes
1.2 s at 2000 elements and 2.8 s at 5000; compiling the C takes 1.4 s
(450 MB) and 4.1 s (1 GB). At 20000 elements `cc` needs 36 s and 3.9 GB:
the C compiler's cost, not the backend's. MSVC is not measured yet.

Template vs builder (C1 bench rows 37 and 38, 2000 cards of four holes, one
`--quick` sample each on a Debug build with the box loaded, so PROVISIONAL):
native 6.8-7.0 ms builder, 7.3-7.6 ms `@template` (about 5-8% more: the
expansion is the builder chain plus one `extend` per element); VM 0.88-0.90 s
and 0.92-0.94 s. Re-measure on an idle Release box (`tools/bench_report.sh`).

Every slice: both backends, parity, ASan parity on the new shapes
(`tools/parity-asan.sh`), the census pair by hand (`rewind_census`,
`ast_roundtrip_census`: a stdlib `.velo` change), a NEWS bullet, the Mac
full ladder and one Linux full ladder.
