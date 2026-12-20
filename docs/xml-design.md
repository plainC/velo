<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# XML library: tree, reader, writer (gitea #297; #302)

## Current state (2026-12-04): RULED (DEC-XML-1..18 (a), 16 amended); X0-X5 built: the 0.1.5 epic is complete

Asked by the user 2026-12-02 for gitea #297 (#302 is the same text,
DEC-XML-15). Every DEC is ruled (a); DEC-XML-17 (the query name, 3.3) came
when X0 found that a method takes no keyword default, DEC-XML-16 was
amended 2026-12-04 (X4 and X5 complete in 0.1.5), and DEC-XML-18 (X5's
suite is fetched, not vendored) came with X5.

**The module in one paragraph.** `src/velo/lang/stdlib/xml.velo` (its name rules in `_xmlname.velo`, its one serializer, `Serializer`, in `_xmlout.velo`), ordinary
velo on both backends, native, nothing boxed. The tree is the static sum
`Xml = Element | Text | Comment | Pi` (CDATA a flag on `Text`). `parse`
reads UTF-8 XML 1.0 with namespaces resolved and depth and token size
bounded; no DTD is processed (section 5). Queries take Clark names; the
`get_*` path accessors read typed values; the builder and `render` write a
tree; the pull `XmlReader` streams events; the `XmlWriter` streams output.

**Built** (pins in section 7). X0 `parse`, the tree, queries, the
hostile documents of 5 (146_xml_parse.velo; rss `xml_parse_10m`: 11 MB in
about 1 s natively, Debug, about 24x the text in peak RSS). X1 the path
accessors, the ECB fixtures (147). X2 the builder and `render` (148,
examples/xml_feed.velo). X3 the pull reader, `parse` on its tokenizer
(151); a caller's loop over `next`/`feed` rewinds (#1852, #1854): rss
`xml_stream_100m` streams 110 MB natively at about 3.6 MB under a 64 MB
cap. X4 the `XmlWriter` (156; rss `xml_write_100m`: 102 MB at about 3 MB);
render, writer and reader share one table of the names met (`_xmlout`'s `Serializer`).

**X5, the conformance census.** `tools/xml_conformance.sh` fetches the W3C
suite (`xmlts20130923`, checksum-pinned) into the scratch area
(DEC-XML-18) and runs 1261 documents through `parse` on both backends;
`tools/xml_conformance.tsv` is checked in and the nightly-only ctest
`xml_conformance` fails on any change from it. Judged not-wf cases: 671 of
672 refused, 211 as not well-formed and 460 by policy (440 for a DTD
internal subset); the miss, `not-wf-sa-085`, is a doctype public id not
checked against PubidChar, section 5's documented deviation. Judged
well-formed documents: all 130 accepted (115 canonical outputs, 15
namespace-invalid cases). DEC-XML-4's measured cost: all 127 `valid` cases
carry an internal subset and are refused by policy, so the canonical
outputs stand in as the accept side.

**Measured (section 6.2).** A velo-written tokenizer runs natively at
about 35-70 MB/s, the VM about 4 MB/s (Debug about 0.25 MB/s); C would be
1300-1500 MB/s, expat 270 MB/s. A C scanner stays a later, measured option
(DEC-XML-10). The writer: 102 MB in about 5 s natively (Debug), the Debug
VM about 0.2 MB/s (about 1.2 us per call).

**Slice plan (section 7):** X0-X5 built, the 0.1.5 scope (DEC-XML-16 as
amended) complete. Later: `@derive[xml]`, a C scanner, a `Document` with
its prolog (DEC-XML-15 files them).

**Next slice reads:** none queued in this design; a later item starts at
its section 7 entry and the DEC it names.

## 1. Scope, use cases, and what other languages offer

**In scope (v1).** Reading and writing well-formed XML 1.0 with
Namespaces 1.0 in UTF-8: configuration files (Maven `pom.xml`, MSBuild,
Android manifests, plists), feeds (RSS, Atom, sitemaps, the ECB's
`eurofxref-daily.xml`, gitea #1349), API payloads that are still XML (S3
and WebDAV listings, SOAP envelopes, XML-RPC), SVG and XHTML output
(#1700), and reports velo itself could write (JUnit XML from
`velo --test` for CI runners).

**Out of scope.** Validation (DTD, XSD, RELAX NG), XSLT, XInclude, full
XPath, XML 1.1, encodings other than UTF-8 (DEC-XML-11), Office formats
(zip + XML: possible later on top of this module and a zip reader), and
XMPP's endless stream (the fed `Reader` of section 3.2 makes it possible
later, nothing more).

| Library | What it offers | Copy | Drop |
|---|---|---|---|
| Python ElementTree | `Element(tag, attrib, text, tail)`, `find`/`findall` with an XPath subset, `iterparse`; names in Clark notation `{uri}local` | the query verbs, a small path language, keeping comments optional | `text`/`tail` (text lives in the element BEFORE and AFTER, a famous trap), Clark strings, unsafe defaults (`defusedxml` exists because of them) |
| lxml | libxml2: XPath 1.0, XSLT, validation | nothing for v1 | the size |
| Go `encoding/xml` | a pull `Decoder.Token()` (StartElement, EndElement, CharData, Comment, ProcInst, Directive), struct tags (`xml:"name,attr"`, `,chardata`, `a>b`), `Name{Space, Local}`, invalid characters written as U+FFFD | the pull reader, the tag vocabulary for derive, resolved names, U+FFFD on output | losing the prefix on a round trip (its writer invents `ns1:` prefixes) |
| Rust quick-xml | a fast pull reader of borrowed events, a writer, serde mapping (`@attr`, `$text`, `$value`) | event shapes, serde's naming of text and attributes | borrowed slices (velo slices are copies) |
| Rust roxmltree | a read-only tree, namespaces resolved at parse, DTD entity limits, line/column errors | resolved namespaces + kept prefixes, positions | read-only (velo needs a builder) |
| Java StAX | `XMLStreamReader.next()` / `XMLStreamWriter` | the pull + streaming writer pair | external entities on by default (the XXE history) |

The common shape of the good ones: a tokenizer, a pull reader on it, a
tree built from the reader, a writer that cannot produce ill-formed
output, and no entity machinery unless asked. Velo copies exactly that.

## 2. The tree

### 2.1 The sum (DEC-XML-2)

```
type Xml = Element | Text | Comment | Pi

struct Element:
    name: str           # as written: "Cube", "gesmes:Envelope"
    ns: str             # the resolved namespace URI, "" for none
    attrs: List[Attr]
    children: List[Xml]

struct Attr:
    name: str           # as written, "xmlns:p" and "xml:lang" included
    ns: str
    value: str          # decoded

struct Text:
    v: str              # decoded
    cdata: bool = False # came from (or renders as) <![CDATA[...]]>

struct Comment:
    v: str

struct Pi:
    target: str
    data: str

error struct XmlError:
    msg: str
    pos: int            # byte offset, as JsonError and HtmlError
    line: int           # 1-based, computed only when failing
    col: int            # 1-based, in bytes
```

It is the `json`/`html` shape: a recursive `List[<sum>]` field, proven to
lower natively and to cross a `spawn`/`await` by gitea #69. Nothing boxes.

- **CDATA is a flag, not a member.** A parsed CDATA section is a `Text`
  with `cdata=True`: its content IS text (every library above treats it so),
  and a fifth member would put an arm in every `match` for a serialization
  detail. Keeping the flag lets a round trip write it back as CDATA.
- **Comments and PIs are members**, unlike `html` (which drops them):
  config files carry their comments, and an editing round trip must keep
  them. `parse(comments=False)` drops them for code that only reads
  (DEC-XML-2 (b) drops them always, like html).
- **The doctype is not a node.** Under DEC-XML-4 it is skipped, so nothing
  could fill it.
- **Text runs are kept as the document has them.** Adjacent text and CDATA
  stay separate nodes; `e.text_content()` joins them.
- **Prolog and epilog.** `parse` returns the root `Element`; comments and
  PIs before and after it are dropped. A `Document` holding them (and the
  `standalone` flag) is a later slice, if an editing use asks.

### 2.2 Attributes

Document order is kept (a `List`, not a `Dict`): output must be
deterministic for golden tests (#1700 asks for exactly that), and a round
trip must not reorder. A duplicate attribute (same expanded name) is not
well-formed: `parse` answers `XmlError`, and the builder's `attr` FAULTS
(a programmer error, html's precedent). The duplicate check is linear for
a few attributes and goes through a `Set` past 16, so a hostile element
with 100 000 attributes costs linear time, not quadratic (section 5).

Attribute values are normalized as the spec says for an undeclared
attribute (section 3.3.3 of XML 1.0): a literal tab, CR or LF becomes a
space, a `&#10;` stays a newline. The writer escapes tab, CR and LF in a
value as character references, so a value survives a round trip.

### 2.3 Namespaces (DEC-XML-3)

The problem: a name means a (namespace URI, local name) pair, the prefix
is only the spelling, and a document may rebind prefixes at any depth.
Users want to match `Cube` without caring, and must be able to match
`(ATOM, "entry")` exactly.

- **(a) Resolved at parse, prefix kept** (roxmltree's model, recommended).
  `name` is the name as written; `ns` is the URI that the declarations in
  scope bind its prefix to (the default namespace for an unprefixed
  element; none for an unprefixed attribute, per the spec). The `xmlns`
  and `xmlns:p` declarations stay as ordinary `Attr`s, so a round trip
  writes them where they were. An undeclared prefix is an `XmlError`
  (namespace well-formedness). Queries take the name in Clark notation
  (section 3.3, DEC-XML-17): a local name matches any namespace, `{}name`
  only no namespace, `{uri}name` only that one. The builder takes
  `element(name, *, ns="")`, and `render` keeps the output
  namespace-well-formed: when an element's or attribute's prefix is not
  bound to its `ns` by a declaration in scope, `render` writes the
  declaration on that element; an explicit declaration on the SAME element
  binding the prefix elsewhere FAULTS. The cost: two fields to keep
  consistent in a built tree, and a builder that must say `ns=` on each
  element of a namespaced document (an SVG builder does that once, in its
  own constructors; an application binds `task atom(n: str) -> Element`).
- **(b) Prefixed names only**, resolved by queries walking from a root
  (ElementTree's `namespaces=` map): a detached element loses its
  namespace. **(c) Resolved names only** (Go): the writer invents prefixes,
  so a config round trip rewrites them all. **Recommend (a).**

### 2.4 Whitespace and entities

All character data is kept, whitespace-only runs between elements
included (the spec passes it all to the application); the query methods
skip non-element children, so indentation never gets in the way of a
lookup. `parse(ignore_space=True)` drops whitespace-only runs for code that
wants a cleaner tree (DEC-XML-13). Line ends are normalized (CRLF and CR to
LF) before anything else, as the spec requires.

References: the five predefined entities (`amp lt gt quot apos`) and
character references (`&#38;`, `&#x26;`) are decoded; a character
reference to a character XML forbids (`&#0;`, a surrogate) is an
`XmlError`. Any other `&name;` is an `XmlError` naming it: without a DTD
there is nothing it could mean (section 5).

### 2.5 Mutability

One type, built and parsed alike, mutable like `html.Element` (builder
methods take `mut self` and return the element so they chain). There is no
parent pointer: a parent link would make every tree a cyclic graph, and
the copy across a task boundary would need the identity map for every
document. A walk that needs the path carries it.

## 3. Reading

### 3.1 The whole-document parse

```
task parse(text: str, *, max_depth: int = 256, comments: bool = True,
           ignore_space: bool = False) -> Element ! XmlError
```

It checks well-formedness: one root element, matching end tags, quoted
attribute values, no `<` in a value, no `]]>` in text, names that are XML
Names, characters XML 1.0 allows (no C0 control but tab, LF, CR; no
U+FFFE/U+FFFF), valid UTF-8 (DEC-XML-11), the XML declaration only at
byte 0 (`version="1.0"`, `encoding` UTF-8 if present, `standalone`
ignored), a leading UTF-8 BOM skipped. Nesting deeper than `max_depth` is
an `XmlError` (the input is data), and so is a token (a name, an
attribute value, a stretch of text between markup, a comment, a PI, a
CDATA section) over 16 MiB: DEC-XML-14's `max_token`, a fixed bound in
`parse` (no keyword; a document carrying a bigger blob is read with the
reader's `max_token`, X3). Natively a `max_depth` raised far past the
default can end the program with `call depth exceeded` (the parse
recurses per element), as a deep `json.serialize` can. `render` and `XmlWriter.node` take
their own `max_depth` (default 256) and FAULT past it, as
`json.serialize` does: a BUILT tree has no parse bound.

`parse` is the pull `Reader` (section 3.2) driven to the end into a tree:
one tokenizer, as `@template` and `html.parse` share one (DEC-HTML-1).

### 3.2 The pull reader (DEC-XML-6)

```
type Event = StartElement | EndElement | Text | Comment | Pi | NeedInput | EndOfInput
struct StartElement: name: str; ns: str; attrs: List[Attr]; empty: bool
struct EndElement:   name: str; ns: str
struct XmlReader: ...                     # the cursor and the scope stack
task reader(text: str, *, max_depth: int = 256) -> XmlReader
task feed_reader(*, max_depth: int = 256, max_token: int = 16777216) -> XmlReader
    def next(mut self) -> Event ! XmlError
    def feed(mut self, chunk: str) -> None      # a feed_reader only
    def finish(mut self) -> None                # no more input
```

`Text`, `Comment` and `Pi` are the tree's own structs (one decoder).
A `reader(text)` never answers `NeedInput`. A `feed_reader` answers it when
its buffer ends inside a token; the caller feeds the next chunk (from a
`File` with `read`, which parks, DEC-FILE-24; from an `httpclient` body's
chunks; from a `Chan[str]`) and calls `next` again. `max_token` bounds what
one token may buffer (a 1 GB attribute value is an `XmlError`, not an OOM).
The reader checks the same well-formedness as `parse` (it IS `parse`'s
engine): end tags match, namespaces resolve, depth is bounded.

The shape is DEC-XML-6: (a) this pull struct (Go's Decoder, StAX,
quick-xml, expat's `Parse(data, final)`): one explicit loop, fallible per
call, any source, nothing new needed. (b) A fallible generator `task
events(text: str) -> yields Event ! XmlError` (generators fail mid-stream
on both backends) reads well in a `for` but ties the reader to one source
kind; it is good sugar over (a) later. (c) SAX callbacks: handlers share
state through captures and their errors have nowhere to go. (d) A C task
on a mailbox like `src/velo/lib/json.c`, which has no velo surface: the
shape for a future C core (DEC-XML-10), not a surface.

**As built (X3).** An `EndElement` follows every `StartElement`, an empty
one's too (`empty` says how it was written), so a consumer tracks depth
one way. Comments and processing instructions outside the root element
are events; whitespace there is not. A whole start tag is one token
against `max_token` (its attributes cannot be read apart from it). An
`XmlError` is final: `next` answers it again. A `feed_reader` checks each
chunk's UTF-8 and characters as `feed` takes it (holding back a character
the chunk cuts short) and reports a problem when `next` reaches it: it
refuses exactly what `parse` refuses, at the same place when a document
has one problem; with several it may report an earlier one than `parse`,
whose UTF-8 and character check runs over the whole text first, and a
token that fails only after more than `max_token` bytes reports its
length. Waiting on a long token searches each byte once (the search for
its end resumes where it stopped); `feed` still copies the pending token
with each chunk, so chunks of a few KiB or more keep that linear. The tokenizer finds a token and checks it
(`_step`); its value is made where it is used, a start tag by
`_start_tag`, which `next` makes into a `StartElement` and `parse` into an
`Element`: a value stored into a reader field would be one more copy per
token, and would keep a caller's loop from rewinding (#1852). `parse`
keeps its open elements' names as offsets into its text, an `XmlReader`
for `next` as indexes into its table of the names met (a fed buffer moves
on), with the namespace bindings and a crowd's duplicate check (stamps)
on the same table render and the writer use; `next` decodes character
data when it makes the `Text`, `parse` keeps it in a run it joins. The
table keeps every distinct element name, prefix, namespace URI and crowd
key for the reader's life, so its memory grows with a document's
distinct names, not its length (measured on the Debug VM: 200k elements
of distinct names and namespaces 183 MB, one repeated name 58 MB).

### 3.3 Typed access without derive (DEC-XML-5)

Methods on `Element` (R11: lookups on a container-shaped value are
methods; `html.Element`'s builder methods set the precedent):

```
def elements(self) -> List[Element]               # child elements
def find(self, name: str) -> Element | None
def find_all(self, name: str) -> List[Element]
def attribute(self, name: str) -> str | None
def text_content(self) -> str                     # all descendant text
```

**The query name (DEC-XML-17 (a), ruled 2026-12-02).** A method takes no
keyword default (the checker refuses one), so the namespace rides in the
name, in ElementTree's Clark notation: a local name (`entry`) matches in
any namespace, `{uri}entry` only in namespace `uri`, and `{}entry` only in
no namespace. A local-name `attribute` skips the namespace declarations
(`xmlns`, `xmlns:p`, whose `ns` is `http://www.w3.org/2000/xmlns/`):
`attribute("p")` never reads `xmlns:p`, which is
`attribute("{http://www.w3.org/2000/xmlns/}p")`.

`text` is a BUILDER verb (it appends, as in `html`), so reading text is
`text_content` (the DOM's word). `attribute` rather than ElementTree's
`get`, which `xml.get(e, path)` below takes with `json`'s meaning.
`find` returns an element, not an index as `str.find` does: ElementTree's
spelling, kept because the receiver type says which one is meant.

Path accessors, the `json` family (R116's `get_*` (R3), fallible, the path in
the error):

```
task get(e: Element, path: str) -> Element ! XmlPathError
task get_str(e: Element, path: str) -> str ! XmlPathError    # also _int _float _bool
task get_all(e: Element, path: str) -> List[Element] ! XmlPathError
error struct XmlPathError: msg: str; path: str
```

The path is a tiny XPath subset: child steps by local name separated by
`/`, `*` for any element, a 0-based `[i]` (as `json`'s `$.items[3]`, not
XPath's 1-based, said loudly in the docs; DEC-XML-5 (b) takes 1-based),
and a final `@name` for an attribute; a step without `@` that ends the path
reads the element's `text_content`. Namespaces: a step matches the local
name in any namespace; a `{uri}name` step pins one (the only place Clark
notation appears, and only in a path). Errors say what was missing where:
"no element Cube at Cube/Cube[2]", "expected float, got 'n/a' at
Cube/Cube/Cube[4]/@rate". The ECB feed (#1349) then reads as:

```
root: xml.Element = xml.parse(text) !
day: xml.Element = xml.get(root, "Cube/Cube") !
date: str = xml.get_str(day, "@time") !
for c in day.find_all("Cube"):
    rates[xml.get_str(c, "@currency") !] = xml.get_float(c, "@rate") !
```

### 3.4 `@derive[xml]` (DEC-XML-7)

The same front doors as json: `xml.decode[T](text) -> T ! XmlError |
XmlPathError`, `T.from_xml(e)`, `x.to_xml() -> Element`,
`xml.encode(x) -> str`, synthesized by the checker beside
`typecheck_derive_json.c` (ordinary velo out; lowers natively; boxes
nothing). The mapping defaults, if ruled:

- the struct is an element named as the struct (or by the field that
  holds it, below);
- a scalar field (`int float bool str`, an enum) is an ATTRIBUTE; decoding
  also accepts a child element of that name holding only text (feeds use
  both; both present is an error);
- a struct field is a child element; `List[T]` of a struct is a run of
  repeated child elements; `List[T]` of a scalar is repeated child
  elements with text;
- `T | None` may be absent; anything else must be present;
- one field marked as the element's text holds its character content;
- a sum type is decided by the ELEMENT NAME of the variant (natural in
  XML, unlike json's `"type"` member);
- unknown attributes and children are ignored; `strict=True` refuses them.

**The blocker:** real documents name things velo fields cannot: `Cube`
(CapWords; fields are snake_case, R3), `pubDate`, `content:encoded`,
`xml:lang`; and the ECB nests three levels of the SAME name. Every library
above solves this with per-field metadata (Go's tags, serde's `rename`,
JAXB's annotations). Velo has no field-level attributes, and
`@derive[json]` says "member renaming is not supported yet" for the same
reason. **Recommend deferring derive until a per-field attribute exists**
(DEC-XML-7 (a)); 0.1.5 reads typed data through section 3.3, which handles
every document today.

### 3.5 Errors and conventions

Malformed input is a value (`! XmlError`); a document of the wrong shape
is `! XmlPathError`; a programmer's mistake (an invalid name in the
builder, a duplicate attribute, a child on a closed writer) FAULTS; file
errors stay `IoError` from `fs.read_file`, so reading a file is two calls
(`xml.parse(fs.read_file(p) !) !`) and `xml` itself never touches the file
system or the `--file-root` seam. `XmlError` carries `pos` like `JsonError`
and `HtmlError`, plus `line` and `col`, which are computed from `pos` only
when an error is made (a config-file user wants `pom.xml:12:7`; the happy
path pays nothing; DEC-XML-12).

## 4. Writing

### 4.1 The builder (DEC-XML-1 names)

`html`'s shape (R122), with XML's rules:

```
task element(name: str, *, ns: str = "") -> Element
task text(s: str) -> Text
task cdata(s: str) -> Text
task comment(s: str) -> Comment
task pi(target: str, data: str) -> Pi
    def attr(mut self, name: str, value: str) -> Element       # {uri}p:name
    def declare(mut self, prefix: str, uri: str) -> Element   # xmlns[:prefix]
    def text(mut self, s: str) -> Element
    def add(mut self, mut child: Xml) -> Element
    def extend(mut self, mut children: List[Xml]) -> Element
task render(e: Element, *, indent: int = 0, declaration: bool = False,
           max_depth: int = 256) -> str
```

**A namespaced attribute (per DEC-XML-17 (a)).** A method takes no
keyword default, so `Element.attr` takes a Clark-notation name:
`attr("{http://www.w3.org/1999/xlink}xlink:href", "#a")` sets name
`xlink:href` in that namespace. An unprefixed `{uri}name` FAULTS (an
unprefixed attribute is in no namespace, and render never invents a
prefix, DEC-XML-3 (a)), as does a prefixed name without one; `xml:lang`
and the other `xml:` names need no braces. `element(name, *, ns="")` (a
task) and `declare(prefix, uri)` are as above.

**Escaping by construction.** Text escapes `& < >` (so `]]>` cannot occur)
and writes CR as `&#13;` (a parser would turn a literal CR into LF);
an attribute value is double-quoted and escapes `& < "` and tab, CR, LF as
character references; names are checked as XML Names when added (a FAULT,
as html's `_check_name`); a comment holding `--` or ending in `-` faults; a
PI target `xml` (any case) or data holding `?>` faults; a CDATA text
holding `]]>` is written as two sections (`]]]]><![CDATA[>`), the standard
split, never a fault. The comment and PI checks are programmer-error
faults on purpose: a comment or PI is the program's own annotation, never
a place for user data (put that in text). A character XML cannot carry (a C0 control, U+FFFE)
is written as U+FFFD (DEC-XML-9). There is no `raw` node in v1: XML has no
script or style contexts that need one, and a `raw` makes the
"`render` output is always well-formed" claim false. `xml.parse` output
pasted in is the way to include a fragment.

**Pretty printing.** `indent=0` writes the tree as it is. `indent=n`
indents elements whose content is elements only (no text sibling), and
never touches mixed content, so no text node changes; whitespace-only text
nodes are replaced by the indentation. `declaration=True` writes
`<?xml version="1.0" encoding="UTF-8"?>` first.

**As built (X2).** Below mixed content, and below an element with
`xml:space="preserve"`, nothing is indented (libxml2's rule: an inserted
run inside such a subtree would be a new text node). The declaration is
followed by a newline. An element without children renders `<a/>`. A CDATA
text holding a CR renders as escaped text (no section can carry a CR, and
the content matters more than the flag). Render rechecks every name,
comment and PI, so an `Element` built as a struct literal cannot make it
write a malformed document. **Round trips:** `render(parse(x))` is `x`
normalized (double quotes, `<a/>`, references written back only where
needed, the prolog and epilog dropped) and parses back to the same tree;
`parse(render(t))` is `t` with the declarations render added among its
attributes, adjacent text nodes merged, characters XML cannot carry and
bytes that are not UTF-8 read as U+FFFD, a CR in a comment or PI read as
LF (neither can escape one), and leading whitespace in PI data dropped.
The builder's `attr` leaves the duplicate check to `render` (one linear
pass; a check per `attr` call would make building a crowd quadratic).

### 4.2 The streaming writer

A new shape for a document too large for one `str`: a builder that
writes to a `File` as it goes (`json.JsonWriter` builds in memory; only
its begin/end vocabulary is borrowed). As built (the design's sketch had
`ns=` keywords on `start` and `attr` and a 64 KiB buffer; both changed,
below):

```
struct XmlWriter: ...
task writer(f: File, *, indent: int = 0, declaration: bool = False,
            max_depth: int = 256) -> XmlWriter
    def start(mut self, name: str) -> None                 # {uri}p:name
    def declare(mut self, prefix: str, uri: str) -> None   # before attributes
    def attr(mut self, name: str, value: str) -> None      # before content
    def text(mut self, s: str) -> None
    def node(mut self, n: Xml) -> None                     # a built subtree
    def end(mut self) -> None                              # closes the open element
    def close(mut self) -> None ! IoError                  # checks balance, fs.sync
```

The same escaping and namespace rules as `render` (one escaper); misuse
FAULTS (the list below). Writes go through the builtin `write`, which
parks (DEC-FILE-24).

**As built (X4).** A method takes no keyword default (DEC-XML-17), so
`start(name)` takes a Clark-notation name (`{uri}name`, `{uri}p:name`) as
`Element.attr` does, and `attr(name, value)` the same as `Element.attr`.
Added: `declare(prefix, uri)` (an explicit declaration, `Element.declare`'s
rule; before the tag's attributes, so it cannot rebind a prefix one of
them used), and on `writer` the `declaration=` and `max_depth=` keywords
`render` takes. `writer(f, *, indent=0, declaration=False, max_depth=256)`.

One serializer: the writer holds render's `_Out` (bindings, checks), and
both write through the one escaper `_put`; `node(n)` is `render`'s element
walk at the writer's depth. `_Out` keeps every prefix, URI and attribute
key it meets once, in a table, and works in indexes (binding stacks of
ints, a stamp per key for the duplicate check), because a store of a `str`
or a fresh list into a long-lived object keeps it until that object dies
and a `Dict` of lists refuses the caller's loop rewind (#1756): with them,
a writer loop of 500 000 items grew to 2 GB natively; without, it stays at
about 3 MB. For the same reason there is no 64 KiB buffer: a `str` field
grown by concatenation is copied and kept per append, and a `List[str]` of
pieces keeps every piece, so each call writes its piece at once through
`write` (the File buffers; 4 million writes of a 92 MB document natively
take about 5 s in a Debug build). The table keeps one entry per distinct
name, URI and attribute key, so memory is bounded by the vocabulary: a
stream of generated names (`item{i}`) grows with them.

`close() -> None ! IoError` writes a final newline and answers a write
that failed through `fs.sync` (so the bytes are durable when it returns);
the File stays the caller's. With `indent`, an element's children go on
their own lines until its first text (the writer cannot look ahead the way
`render` checks for element-only content), after which its content is
written as it comes; `xml:space="preserve"` stops the layout below, as in
`render`. `close`'s fsync is deliberate: one per document, the price of
answering a failed write there (a program writing many small documents
may prefer `fs.close_checked`, which answers it without the sync).
FAULTS: `end` with nothing open, a second root (by `start` or `node`),
text outside the root, `attr`/`declare` outside a start tag (after
`text`, `node` or a child) and `declare` after an attribute, a duplicate
attribute, a prefix rebound on the element whose name or earlier
attribute uses it, `close` with an element open or without a root, any
call after `close`, nesting deeper than `max_depth`, and whatever
`render` refuses in a `node`.

### 4.3 html, svg and chart (DEC-XML-8)

`html.Element` is not a special case of `xml.Element`, and should not
become one: HTML has void elements, raw-text and RCDATA elements,
case-insensitive names, URL-scheme and `on*` guards, and no namespaces in
its syntax; XML has none of those and needs namespaces, CDATA and PIs.
One type would put HTML's guards on every XML document or drop them from
HTML. What they share is small and worth sharing by copy, not by type:
the escape table (`& < > "`) and the Name check.

SVG is the one overlap. Inline in an HTML page, an `<svg>` is parsed by
HTML's foreign-content rules, which is why `chart` builds an `html` tree
today. A standalone `.svg` file is XML: it needs `xmlns`, takes no
`&nbsp;`, and is read by XML parsers. **Recommend (DEC-XML-8 (a))**: `svg`
builds `xml.Element`s and `html` gains `html.from_xml(e) -> Html` for
inline use (through html's own checks, so the URL guard still applies).
Staying on `html` ((b)) works for what `chart` emits and breaks at the
first entity or namespaced attribute. This must not block #1700: if `svg`
lands first on `html`, its move to `xml` is one later slice with
byte-identical goldens.

## 5. Security (not negotiable)

The attacks on XML parsers, and how each is closed by construction rather
than by a limit:

| Attack | Closed by |
|---|---|
| XXE: `<!ENTITY x SYSTEM "file:///etc/passwd">`, SSRF through `http://` entities, parameter entities, external DTD subsets | No DTD processing: nothing is ever fetched or opened. A doctype with an internal subset (`[...]`) is an `XmlError` before any declaration is read (DEC-XML-4) |
| Billion laughs (nested entity expansion), quadratic blowup (one large entity referenced many times) | No user-declared entities exist, so no reference expands to more than one character |
| Deep nesting (stack exhaustion in `parse`, `render`, the copy across tasks) | `max_depth` on `parse` (default 256, html's; json uses 512), an `XmlError`; on `render` and `XmlWriter.node` a FAULT, since a built tree never passed a parse |
| Many attributes (quadratic duplicate check) | the `Set` past 16 (section 2.2), replaced rather than cleared when the largest crowd since it was made was over 4 times this one (clearing costs the capacity a huge crowd left, so its siblings would each pay it) |
| Many namespace declarations (100 000 prefixes in scope, then a million prefixed names: a scope-stack scan is quadratic) | hashed resolution: a `Dict[str, List[str]]` from prefix to a stack of URIs, pushed by a declaration and popped at its element's end tag |
| Huge tokens in a streamed source | `max_token` on the fed reader |
| Huge names, values, text in an in-memory parse | the same 16 MiB bound, fixed in `parse` (3.1): an `XmlError`, not an override (the tree is linear in the input, section 6.2 gives the factor) |
| Invalid UTF-8, NUL, controls smuggled into text | refused at parse (`XmlError`), U+FFFD on output |
| Namespace confusion (a prefix rebound mid-document to pass a check) | names are matched by resolved URI (DEC-XML-3 (a)) |

A doctype is skipped unread, so its public-id literal is not checked
against PubidChar: a document a strict parser refuses for that alone is
accepted, which costs nothing, since nothing in the doctype is used.

What a hostile document can cost: time linear in its size (the tokenizer
never backtracks; `find` on an end tag is a forward scan), memory a
constant factor of its size for `parse` (section 6.2: about 30x in the
spike, a factor the slice must measure and shrink), and bounded memory for
the reader (`max_token` plus the open-element stack, `max_depth` deep).
A server parsing request bodies still bounds the BODY size (`http`'s
`max_body_bytes`), as for json.

DTD policy (DEC-XML-4) in short: a doctype with only a name and an
external id (`<!DOCTYPE svg PUBLIC "..." "...">`, common in SVG 1.1 and
XHTML files) is skipped unread; an internal subset is refused. The doctype
is TOKENIZED, never searched for `[` or `>`: its name, an optional
`PUBLIC`/`SYSTEM` external id whose quoted literals may hold either
character (`<!DOCTYPE x SYSTEM "a>[b">`), then `[` (refused) or `>`.

## 6. Backends, native lowering, the runtime/tool split, Windows

### 6.1 Where the code lives

`src/velo/lang/stdlib/xml.velo`, a RUNTIME module (LGPL with the runtime
exception, covered by the `src/velo/lang/stdlib/` runtime row of
`tools/check_spdx.areas`), ordinary
velo over `str`, `List`, `Set`: the `json` and `html` precedent. Nothing in
it is new to either backend: a recursive `List[<sum>]` lowers (gitea #69),
`T | None` returns lower, a fallible struct method lowers. The lessons from
`docs/json-lowering-design.md` and `json.velo` that apply:

- `_Parser`-style cursor structs with `mut self` methods lower; keep the
  ok half of a fallible helper a real value (json's `_expect_word` returns
  `bool` for that reason; re-probe whether `None` ok halves lower now).
- A fallible `main` with a SUM of error types lowers natively (the driver names the runtime variant); a module's public tasks still fail with one error struct each where that reads better.
- `--why-not-native` clean is part of every slice's definition of done;
  `examples/xml_*.velo` join `examples_lower_natively`.

No `@native` and no C in v1 (DEC-XML-10). Windows needs nothing: no file
or socket code lives in the module, and CRLF is normalized by the parser
itself.

### 6.2 Measurement: velo-written vs a C scanner

A throwaway spike (`/var/tmp/velo-scratch/xmlspike-run/`, sources kept for
the bug repro below): one tokenizer, written once in velo in the
`json._Parser` style (names, attributes with the five entities decoded,
text, CDATA, comments, PIs, recursive descent over elements, `str.find` to
jump to the next `<`) and once in C with the same logic. Input: a 10.5 MB
generated catalog (52 000 records: attributes with entities, a namespaced
element, CDATA, comments, empty elements; 873 520 events). Release build of
gitea/master 80dcd78d9, `--emit-exe` for native, every run caged (2-4 GB);
the box was at load 25-41 on 32 threads, so the native figures scatter
(three runs each, wall time including process start and the 10 ms file
read).

| Run | Time | Throughput | Peak RSS |
|---|---|---|---|
| velo, native, events only | 0.15-0.30 s | 35-70 MB/s | 337 MB |
| velo, native, building the tree | 0.19-0.30 s | 35-55 MB/s | 369 MB |
| velo, VM, events only | 2.5 s | 4.2 MB/s | 214 MB |
| velo, VM, building the tree | 2.8 s | 3.8 MB/s | 308 MB |
| C, same tokenizer, -O2 (10 reps) | 0.07-0.08 s / rep | 1300-1500 MB/s | |
| Python expat, no handlers | 0.039 s | 270 MB/s | |
| Python expat, 2 handlers | 0.12 s | 88 MB/s | |
| Python `ElementTree.fromstring` | 0.17 s | 63 MB/s | |

Reading: native velo is within 2x of ElementTree (a C parser plus Python
object building), so a velo-written module is a fair 0.1.5 answer; a 10 MB
feed parses in a fraction of a second natively and in seconds on the VM.
A C scanner is 20-40x faster at tokenizing, but `@native` rows take and
return scalars and `str`, so C could only return token boundaries for velo
to slice (one native call per token: little gain on native, a large one on
the VM) or validate a whole buffer in one call (UTF-8 and character
validity, the cheapest big win). That is DEC-XML-10's later option.

**Memory is the number to fix first**: about 32x the input even when the
spike built no tree, most likely because every decoded slice lives in the
parse call's arena until it returns (not yet confirmed). The pull reader's loop must give each event's
garbage back (the parking-loop iteration scope, gitea #1746, is the shape
to probe), and X0 measures the factor in a `lang_xml_parse_big` system row
under the 2 GiB cap, as `lang_html_parse_big` does.

**Found, outside this design (gitea #1757, fixed: a rewind walked every
spare arena chunk an earlier pass left):** natively, calling the spike's
`parse` from a `for` loop a second time is superlinear (400 KB: one
iteration 0.00 s, two 1.94 s; 10 MB: the second did not end in 120 s).
Two straight-line calls take 0.04 s, the VM is linear (0.13 / 0.19 /
0.24 s for 1 / 2 / 3 iterations), and a plain slice-heavy task in the same
loop does not show it. The repro (sources, input generator, commands) is
saved in `$VELO_SCRATCH/notes/xml-spike-repro/` until it is filed.
Suspect: the loop's per-iteration scope rewind after a deep recursive
call with a large arena.

## 7. Slice plan

Each slice: both backends, parity cases in
`tests/lang_cases/codegen/NNN_xml_*.velo` through a new
`test_lang_codegen_xml` (html's `test_lang_codegen_html` shape),
`--why-not-native` clean, `docs/lang/xml.md`, a NEWS bullet, names from
main's registry.

- **X0: the module, `parse`, the queries.** `Xml`, `Element`, `Attr`,
  `Text`, `Comment`, `Pi`, `XmlError`; `parse` with every well-formedness
  rule of 3.1, namespaces (2.3), references (2.4), the DTD policy; the
  query methods of 3.3. Pins: one parity case per rule and one refusal case
  per `XmlError` message; the security fixtures as parse-refusal rows
  (billion laughs, XXE file and http, quadratic blowup, 10 000-deep
  nesting, 100 000 attributes, 100 000 namespace declarations before a
  million prefixed names, a doctype whose quoted literal holds `[` and `>`
  (accepted) and one whose subset follows it (refused), invalid UTF-8, a
  NUL); `lang_xml_parse_big`
  under the cap on both backends with the memory factor recorded.
- **X1: path accessors and the ECB acceptance.** `get`, `get_str`,
  `get_int`, `get_float`, `get_bool`, `get_all`, `XmlPathError`; the
  ECB's daily and 90-day documents as checked-in fixtures (a few KB, one
  date and the 90-day history) read on both backends; #1349's app may then
  read the ECB's XML instead of SDMX-JSON (the issue's option (b), its
  owner's choice).
- **X2: builder and `render`.** 4.1, with `indent`; round trip pins
  (`render(parse(x))` equals a normalized `x` for every X0 fixture;
  `parse(render(t))` equals `t` for built trees, namespaces included);
  goldens; an `examples/xml_feed.velo` writing an Atom feed.
- **X3: the pull `XmlReader`.** `reader` and `feed_reader` (3.2); `parse`
  rebuilt on it (one tokenizer; the parity cases of X0 unchanged prove
  it); a system row streaming a 100 MB generated file from a `File` in
  64 KiB chunks under a 64 MB cap. Built; the cap row is rss pin
  `xml_stream_100m` (native, 110 MB made in memory in chunks of about
  64 KiB, since the harness bounds a program's files to 64 MB; peak about
  3.5 MB), met with #1852 and #1854 (Current state).
- **X4: `XmlWriter`.** 4.2; a system row writing 100 MB under a small cap.
  Built (0.1.5, DEC-XML-16 amended): the rss pin `xml_write_100m` writes
  102 MB to /dev/null (the harness bounds a program's files to 64 MB)
  under a 6 MB cap.
- **X5: the conformance census.** The W3C XML Conformance Test Suite
  (`xmlts20130923`: James Clark's `xmltest` `valid/sa` and `not-wf/sa`, the
  Sun and IBM well-formedness cases, the Edinburgh namespace tests under
  `eduni/namespaces/1.0`), fetched by a script, never vendored
  (DEC-XML-18). Every case is ACCEPT, REFUSE or REFUSED-BY-POLICY (a
  DTD-bearing case, an entity declaration, a non-UTF-8 encoding), the
  census checked in, a test that fails when a case changes column. The
  target: every `not-wf` case refused, every standalone well-formed case
  without an internal subset accepted. In 0.1.5 (DEC-XML-16 amended).
  Built: `tools/xml_conformance.sh` (fetch, checksum, run on both
  backends, compare), `tools/xml_conformance.velo` (reads the catalogs
  with `parse` itself), the table `tools/xml_conformance.tsv`, the
  nightly-only ctest `xml_conformance` (row `nightly-xmlconf`, woken by
  `xml.velo` and the census) and its offline selftest
  `xml_conformance_tooling`. Not judged, per the suite's own rules
  (`testcases.dtd`): `error` cases, a not-wf case only before the fifth
  edition, a `NAMESPACE="no"` or XML 1.1 case, and the acceptance of a
  not-wf case whose error may sit in an external entity a non-validating
  parser does not read. Each case's OUTPUT document (its canonical form,
  standalone) is a row of its own, `<id>.out`. Result: one miss,
  `not-wf-sa-085` (Current state).
- **Later:** `@derive[xml]` after the field-metadata feature (DEC-XML-7);
  a C validation pass or scanner (DEC-XML-10); `Document` with prolog and
  epilog; a generator over `XmlReader`; `html.from_xml` (DEC-XML-8);
  `velo --test --junit` writing JUnit XML through `XmlWriter`.

## 8. Decisions (DEC-XML-*)

Each option is argued in the section named; **(a) is recommended
throughout**.

- **DEC-XML-1, module and names.** (a) One module `xml` (R9; the format's
  and Python's name): `Xml`, `Element`, `Attr`, `Text`, `Comment`, `Pi`,
  `XmlError`, `XmlPathError`, `XmlReader`, `XmlWriter`, `Event`,
  `StartElement`, `EndElement`, `NeedInput`, `EndOfInput`; tasks `parse`,
  `reader`, `feed_reader`, `element`, `text`, `cdata`, `comment`, `pi`,
  `render`, `writer`, `get`, `get_str`, `get_int`, `get_float`, `get_bool`,
  `get_all`; the methods of 3.3, 4.1, 4.2. `Element`/`Text`/`Attr` repeat
  `html`'s nouns inside their own module (R122's reasoning); `Pi` is the
  spec's own abbreviation. (b) A package `xml.tree`/`xml.stream` (R9 keeps
  packages for a family of modules; this is one API). Rows from main.
- **DEC-XML-2, the tree (2.1).** (a) `Element | Text | Comment | Pi`,
  CDATA a flag on `Text`, `comments=` on `parse`; (b) `Element | Text`,
  comments and PIs dropped like `html` (loses config comments); (c) a
  fifth `CData` member (an arm in every match for a serialization detail).
- **DEC-XML-3, namespaces (2.3).** (a) resolved at parse, prefix kept,
  `ns: str | None` on queries, `render` adds missing declarations; (b)
  prefixed names only; (c) resolved names only, prefixes invented on write.
- **DEC-XML-4, DTDs (5).** (a) skip a doctype without an internal subset,
  refuse one with it (cost: an XHTML file using `&nbsp;` or `&copy;` from
  its external DTD is refused, since that DTD is never read); (b) refuse
  every doctype (defusedxml's `forbid_dtd`;
  breaks real SVG 1.1 files); (c) parse the internal subset, apply its
  attribute defaults, expand internal entities under a budget (legacy
  documents need it; the home of every expansion attack); (d) skip the
  internal subset unread (its entities then fail honestly at the first
  use, its attribute defaults silently do not apply). Nothing external is
  fetched under any option.
- **DEC-XML-5, typed access (3.3).** (a) query methods plus the `get_*`
  path family with a 0-based `[i]` (json's R116 family, one index meaning);
  (b) the same with XPath's 1-based `[i]`; (c) methods only.
- **DEC-XML-6, streaming (3.2).** (a) the pull `XmlReader` (`next`,
  `feed`, `finish`); (b) a fallible generator (later sugar over (a)); (c)
  SAX callbacks; (d) a C mailbox task.
- **DEC-XML-7, `@derive[xml]` (3.4).** (a) defer until a per-field
  attribute (rename, attribute or element, text) exists, filed as its own
  language issue that serves `@derive[json]`'s missing rename too; (b)
  struct-level conventions only (cannot read the ECB or RSS without
  wrapper structs named like elements); (c) field names equal element names
  (breaks R3).
- **DEC-XML-8, html and svg (4.3).** (a) `svg` builds on `xml`,
  `html.from_xml` for inline SVG, not blocking #1700; (b) `svg` stays on
  `html` as `chart` does; (c) `svg` waits for `xml`.
- **DEC-XML-9, characters XML cannot carry, on output.** (a) U+FFFD (Go's
  choice; data never faults a render); (b) FAULT (user data could kill a
  server task); (c) a fallible `render`.
- **DEC-XML-10, implementation (6.2).** (a) velo-written in v1 (measured
  35-70 MB/s native, 4 MB/s VM), a C validation pass or scanner behind
  `@native` rows later if a consumer needs it; (b) a C core in `velo_lib`
  now (two copies of the rules; parity stops covering the core); (c)
  libxml2 or expat through `@extern` (a dependency, a large attack surface,
  the XXE defaults).
- **DEC-XML-11, encodings.** (a) UTF-8 only (BOM accepted; any other
  declared encoding or a UTF-16 BOM is an `XmlError` naming it); (b) UTF-8
  and UTF-16; (c) also ISO-8859-1 and windows-1252. A codec module can
  feed the others later.
- **DEC-XML-12, error positions (3.5).** (a) `pos`, `line`, `col`, the last
  two computed only when failing (XML is hand-edited config); (b) `pos`
  only plus an `xml.line_col(text, pos)` helper (json's and html's shape).
- **DEC-XML-13, whitespace (2.4).** (a) keep every run, `ignore_space=True`
  drops whitespace-only ones (the spec; lossless); (b) drop by default.
- **DEC-XML-14, duplicates and limits.** (a) duplicate attributes an
  `XmlError` (parse) and a fault (builder), `max_depth=256` (html's figure;
  render recurses), `max_token` 16 MiB, no node-count limit; (b) the same
  with json's `max_depth=512`.
- **DEC-XML-15, #302.** (a) close it as a duplicate of #297 (same text),
  filing the later items (derive, C scanner, `Document`) as their own
  issues when X5 lands; (b) keep #302 for 0.2.1 as their home.
- **DEC-XML-17, the query name (3.3).** (a) a local name matches any
  namespace, `{uri}name` and `{}name` pin one (Clark notation, no new
  names); (b) twin methods `find_ns`, `find_all_ns`, `attribute_ns`; (c)
  module tasks with the `ns=` keyword (against R11); (d) default
  parameters on methods first (a language feature). Ruled (a).
- **DEC-XML-16, milestones.** (a) 0.1.5 = X0-X3 (read, query, write,
  stream-read: enough for #1349, #1700, config files), X4-X5 in 0.1.6,
  derive and C later; (b) 0.1.5 = X0-X2; (c) everything in 0.1.5.
  Amended 2026-12-04 (user: "let's complete it in this milestone"): X4
  and X5 complete in 0.1.5 too; derive and C stay later.
- **DEC-XML-18, the conformance suite (7, X5).** (a) fetch it: a script
  downloads `xmlts20130923` into the scratch area, checks a pinned
  checksum and runs it; only our result table (case ids and verdicts) is
  checked in, a nightly-only ctest re-runs it and skips when offline;
  (b) vendor the suite under the W3C document license (about 11 MB of
  third-party files and notices in the tree, every lane ladder could run
  it). Ruled (a) by the user.
