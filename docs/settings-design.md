<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Settings files: TOML decoded into typed structs (gitea #1597)

## Current state (2026-12-10): RULED (DEC-TOML-1..14 all (a)); D0 and T1-T6 built (T6 for the IDE)

Asked by the user 2026-11-29 for 0.1.5 ("settings format support ...
simpler than JSON, user and editor friendly, like usual /etc files") and
started 2026-12-10 for the IDE, which needs a settings format first.
The user ruled every DEC of section 9 (a), the recommendation, on
2026-12-10, including DEC-TOML-5's sub-question (json gets the same
absent-key default rule, as its own issue). Scope (DEC-TOML-14 (a)):
T0-T5 in 0.1.5; T6 and T7 wait for the IDE.

**The proposal in one paragraph.** TOML is the one settings format
(DEC-TOML-1). A new stdlib module `toml` (ordinary velo, both backends,
native, nothing boxed) parses TOML 1.1 (DEC-TOML-2) into a static sum tree
`Toml` whose every node carries its line and column, and `@derive[toml]`
on a struct, enum or sum mints a typed decoder exactly as `@derive[json]`
does (`typecheck_derive_json.c`), with three settings rules json lacks: an
absent key takes the field's DEFAULT (DEC-TOML-5), an unknown key is an
ERROR by default (DEC-TOML-6), and every error reads
`app.toml:12:8: server.port: expected an integer, got the string "80x"`.
A `TomlDoc` keeps the file's bytes and every node's span, so a program that
changes one key rewrites that key's value only: comments, order and blank
lines survive, and an unedited document renders byte for byte (section 5).
A second module `settings` (DEC-TOML-3) layers code defaults, the system
file, the user file, the environment and `KEY=VALUE` overrides into one
typed value and can say where each value came from (section 6); it also
holds the small `KEY=VALUE` reader for os-release, /etc/default and .env
files (section 7).

**Slice plan (section 8; the 0.1.5 scope is through T5):** T1
`toml.parse` + the tree + errors + bounds;
T2 `@derive[toml]` + `toml.load[T](path)`: the IDE's first need (a typed
settings file with good errors) is complete after T2. Then T3 the
toml-test census, T4 `toml.encode`, T5 the editable `TomlDoc`, T6
`settings` layering, T7 the `KEY=VALUE` reader (independent of the others,
and scheduled after 0.1.5 with T6). T0 is this document; D0,
a pure move of `@derive[json]`'s template machinery to a shared seam
(section 4.5, main 2026-12-10), lands before T2 and CSV's derive.

**Built.** D0: the shared derive seam `typecheck_derive_tpl.{c,h}`
(section 4.5), a pure move with json's output byte-identical. T1:
`toml.parse`, the `Toml` tree, `get`/`get_*`, `TomlError`, the depth
bound, and `datetime.Date`/`Time` (170_toml_parse.velo,
171_toml_more.velo, test_lang_codegen_toml). Measured natively (Debug): a
0.8 MB realistic file parses in 0.07 s and 100k keys (1.7 MB) in 0.19 s;
each 10^5 hostile shape of 4.2 is linear (0.01-0.3 s). Two OPEN items
against 4.4: peak RSS is about 80x the text (target 20x; the flat parse
and the tree both stay live until the parse returns), and the Debug VM
reads about 0.08 MB/s (target 1 MB/s). The column unit is bytes (DEC-FMT-COL-1 (a)),
decided in one helper and pinned by a column after a multi-byte
character. T2:
`@derive[toml]`, `from_toml`, `toml.decode[T]`, `toml.load[T]` as 3.1-3.4
say (172_toml_derive.velo, test_lang_typecheck_toml_derive); a default is
a minted task returning a clone of the declared expression, through the
seam's expression placeholder (4.5). **The IDE can start.** T3:
tools/toml_conformance.* (toml-test v2.2.0): all 262 valid documents
match, all 467 invalid in 1.1 refused. T4: `to_toml`, `encode` (4.3).
T5: `TomlDoc` (5): `parse_doc`, `load_doc`, `render`, the `set_*` verbs,
`set_value`, `remove`, `parse_value`, `update[T]`, `save_doc`
(174_toml_doc.velo); the census also renders every valid document back
byte for byte and edits each of its values (5.3). The parser then moved to
the internal module `_tomlparse` (4.1, gitea #2056), a pure move. T6:
`settings` (6.4: `load[T]`, `explain[T]`, `Origin`, `dump`, the dir
helpers; `toml.TText`, `toml.encode_value`; 177_settings_layers.velo).
T7 waits (DEC-TOML-14).

**Names.** R217, R218 (`@derive[toml]`), R221 (`Date`/`Time`), R222,
R223 (`TomlDoc`), R231 (`settings`, `TText`, `encode_value`); 3.4.

**Next slice reads:** 9 (rulings), its own entry in 8, what that names.

## 1. Use cases, formats, and what others do

The user's examples: /etc-style files people hand-edit, and an editor's
settings file. Concretely:

- an IDE's `settings.toml` (user level, then per workspace), read at start
  and re-read on change, written back when the settings UI changes a value;
- a server's `/etc/<app>/<app>.toml`, overridden by the environment in a
  container and by flags on the command line;
- `velo` itself later (a project file, the loop board, tools);
- reading other programs' files: `Cargo.toml`, `pyproject.toml`,
  `/etc/os-release`, `/etc/default/*`, `.env`.

| Format | Spec | Types | Verdict |
|---|---|---|---|
| INI / key-file (systemd, .desktop, git config, php.ini) | none; every dialect differs (quoting, continuation, `;` vs `#`, repeated keys, case) | strings only | refused as the settings format (DEC-TOML-1) |
| shell `KEY=VALUE` (os-release, /etc/default, .env) | os-release(5) is the tightest | strings only | a small reader (section 7), no writer |
| TOML 1.0 / 1.1 | yes, with a conformance suite | string, int, float, bool, 4 datetimes, array, table | the settings format |
| YAML | yes, huge | implicit (`no` -> false, `3.10` -> 3.1) | skipped (the issue) |
| JSON | yes | no comments | already `json` |

| Library | Copy | Drop |
|---|---|---|
| Rust `toml` + serde | typed decode into structs, `#[serde(default)]`, `deny_unknown_fields`, spans in errors | the attribute zoo |
| Rust `toml_edit` | a format-preserving document: edits keep comments, whitespace, order | its separate API from the typed one |
| Python `tomllib` / `tomlkit` | read-only stdlib + a style-preserving editor | dynamic dicts |
| Go `BurntSushi/toml` | `MetaData.Undecoded()` (unknown keys), `Primitive` (decode later) | reflection |
| pydantic-settings | layering sources, `env_nested_delimiter="__"`, field defaults | runtime validation of dynamic values |
| figment (Rust) | "where did this value come from" metadata per value | profiles |

## 2. TOML coverage

### 2.1 What is read (DEC-TOML-2)

All of TOML 1.0, plus the 1.1 additions (released 2025-12-24): newlines
and a trailing comma inside an inline table, `\xHH` and `\e` escapes,
seconds optional in a time. 1.1 is a superset of 1.0 for valid documents,
so every 1.0 file reads the same; the writer (sections 4.3, 5) emits only
1.0 syntax, so a file velo writes reads in every 1.0 tool.

- **Keys:** bare (`A-Za-z0-9_-`), basic- and literal-quoted, dotted
  (`a.b.c = 1`, whitespace around the dots allowed); case-sensitive.
- **Strings:** basic (escapes `\b \t \n \f \r \" \\ \uXXXX \UXXXXXXXX`,
  1.1 `\e \xHH`), literal, multi-line basic (line-ending backslash trims),
  multi-line literal; the newline right after the opening `"""` dropped.
  A CRLF inside a multi-line string is kept as written (the spec lets a
  parser normalize it; velo does not, so the value is the file's bytes).
- **Integers:** decimal with `_` between digits, `+`/`-`, `0x` `0o` `0b`;
  the int64 range exactly (velo's `int`); leading zeros refused.
- **Floats:** fraction and/or exponent, `_`, `inf` `+inf` `-inf` `nan`
  `+nan` `-nan`; `_` stripped and `inf`/`nan` mapped by hand, the rest
  converted with the runtime's strtod-backed `float(s)` (not json's digit
  accumulator, which is not correctly rounded: a TOML float must
  round-trip).
- **Booleans:** `true`, `false`.
- **Datetimes:** offset date-time, local date-time, local date, local time
  (`T`, `t` or a space separator; fractional seconds kept to the
  microsecond, finer digits truncated as the spec allows). Their velo
  types: DEC-TOML-4.
- **Arrays:** mixed kinds allowed (TOML 1.0), trailing comma, newlines and
  comments inside.
- **Tables:** `[a.b]` headers, implicit super-tables, inline tables
  (closed once written: no later key or header may add to one), arrays of
  tables `[[a.b]]`, a sub-table of the last element of an array of tables.
- **Comments:** `#` to the end of the line, anywhere a newline may follow.

### 2.2 What is refused, and why

Every one of these is the spec's own "invalid", answered as a `TomlError`
at its line and column, never a fault:

- a key defined twice (directly, by a dotted key, or a table header
  repeated; `[a]` after `a.b = 1` defined `a` implicitly through a dotted
  key); a value appended to an inline table or a static array afterwards;
- a non-UTF-8 byte, a control character other than tab in a string or
  comment, a lone surrogate from `\u`, a bare CR;
- an integer outside int64 (the spec says MUST error, not wrap: unlike
  `json.as_int`, which wraps), leading zeros, `_` not between digits;
- a float beyond binary64 either way: one that overflows to infinity
  (`1e400`) or underflows to zero (`1e-400`) is refused as out of range,
  velo's own `float(s)` rule (a subnormal such as `5e-324` reads), so a
  value that is not the text's never reads silently;
- a datetime that is not a real date (`2026-02-30`), a seconds field of 60
  (the spec leaves leap seconds to the implementation; refused, as
  datetime's model has no leap second: its arithmetic rolls 60 into the
  next minute).

Refused by POLICY (not the spec), each a bound of section 4.2: a document
larger than the byte cap, nesting deeper than the depth cap.

### 2.3 The tree

```python
type Toml = TStr | TInt | TFloat | TBool | TDateTime | TDate | TTime | TArr | TTable
struct TEntry:   key: str, value: Toml, line: int, col: int, src: int  # the key's position
struct TTable:   entries: List[TEntry], index: Dict[str, int], line: int, col: int, inline: bool
struct TArr:     items: List[Toml], line: int, col: int
struct TInt:     value: int, line: int, col: int              # likewise every scalar
```

`TEntry.src` is the index of the SOURCE the entry was read from (0 for a
single parse): a merge of layers (6.2) keeps each entry's `src`, and the
merged tree carries the list of sources (file paths, `env NAME`,
`override`), so an error after a merge names the file the bad value came
from and `explain` names each value's source.

The shape is json's (`docs/json-lowering-design.md`, JL-S2): a recursive
sum with `List` children, so it lowers, crosses spawn and await, and has
precedent. Entry order is file order. Unlike `Json`, every node carries a
1-based line and a column counted in bytes (as the compiler's
diagnostics do), so the typed decoder of section 3 can point at any value.
A key's table is found through a `Dict[str, int]` index built while
parsing (the duplicate check needs it anyway: a linear scan would make a
10^5-key table quadratic, section 4.2) and kept on `TTable`.

There is no null in TOML, so `Toml` has no null variant and a `Toml` read
from `parse` is never `None`. A query for a missing key FAILS (`TomlError`
"missing key ..."); the derive reads absence through the table's index,
not through a None.

Queries copy json's: `get(v, "server.port") -> Toml ! TomlError` and the
typed twins `get_str`/`get_int`/`get_float`/`get_bool`, the path written
the way the user writes the key (`server.port`, `servers[1].name`,
`"a.b".c`), not JSONPath's `$.`.

## 3. Typed decoding: `@derive[toml]`

### 3.1 The surface

```python
import toml

@derive[toml]
struct Server:
    """The [server] table."""
    host: str = "127.0.0.1"
    port: int = 8080
    tls: bool = False

@derive[toml]
struct Editor:
    """An editor's settings file."""
    theme: str = "dark"
    font_size: int = 13
    tab_width: int = 4
    rulers: List[int] = []
    server: Server = Server()
    keymap: Dict[str, str] = {}       # a free-form table
    log_file: str | None = None       # absent -> None

match toml.load[Editor]("settings.toml"):
    case toml.TomlError(msg, file, line, col, key):
        print(f"{file}:{line}:{col}: {msg}")
    case cfg:
        use(cfg)
```

Minted, as `@derive[json]` mints (same placeholder template machinery,
same per-type expansion at the call site, same `T.<name>` type-scoped
constructor):

- `T.from_toml(v: toml.Toml, strict=True) -> T ! TomlError` (`strict`
  defaults to True, unlike json's False (R117): DEC-TOML-6; R218 records
  the divergence);
- `toml.decode[T](text, strict=True, file="") -> T ! TomlError`;
- `toml.load[T](path, strict=True, max_bytes=toml.max_file_bytes) -> T !
  TomlError` (reads through `fs.read_file(path, max_bytes)`; an `IoError`
  becomes a `TomlError` naming the file, DEC-TOML-7);
- `x.to_toml() -> toml.Toml` and `toml.encode(x) -> str` (T4);
- `toml.update[T](mut doc: TomlDoc, x: T) -> None ! TomlError` (T5), a
  minted door comparing the trees (5.2);
- `settings.load[T](...)` and `settings.explain[T](...)` (T6).

Every generic, fallible door is a call-site door with tasks minted per
type, for R117's reason (a generic task cannot yet be fallible); the
`toml` doors are recognised in `typecheck_derive_toml.c`, the `settings`
ones beside them (they mint the same per-type decoder).

### 3.2 The mapping

| Field type | TOML | Notes |
|---|---|---|
| `int` | integer | a float is refused ("expected an integer, got the float 1.5") |
| `float` | float or integer | an integer within +-2^53 is exact; beyond it is refused (it would round) |
| `bool` | boolean | `"true"` (a string) is refused: no implicit typing |
| `str` | string | |
| `datetime.DateTime`, `datetime.Date`, `datetime.Time` | the 4 datetime kinds | DEC-TOML-4 |
| `@derive[toml]` struct | table (header or inline) | nested tables are nested structs |
| enum | string: the member's name; a str enum its declared string | the error lists the allowed names |
| `List[T]` | array; an array of tables for `List[<struct>]` | each element at its own position |
| `Dict[str, T]` | a table whose keys the program does not know | key order kept |
| `@derive[toml]` sum | a table with a `type` key naming the variant | json's tag rule; DEC-TOML-8 |
| `T | None` | absent | TOML has no null: None means "not in the file" |

Refused at compile time, naming the field (json's `jd_type_ok` rule): any
other type, a generic struct, a `@flags` enum, a `Dict` whose key is not
`str`, a refined type (a refinement's decode is not designed here; a
later issue).

A heterogeneous array of SCALARS (`[1, "a"]`) has no typed form: a velo
sum's variants are structs, so nothing names "int or str" (DEC-TOML-8);
the `Toml` tree still reads it.

### 3.3 Absent keys, defaults, unknown and duplicate keys

- **An absent key takes the field's default** (DEC-TOML-5): the default
  expression the struct declares, evaluated as the constructor would
  (in the struct's module). A field with no default and no `| None` is
  required: `server.port: missing key (declared at app.velo:7)` (`line 7`
  for the program's own file, whose path the checker does not know) at
  the table's header line (or line 1 for the root table).
- **An absent table** for a struct field is decided in this order:
  (1) the field's declared default (`server: Server = Server(port=1)`);
  (2) a field ANNOTATED `| None` is None (the test reads the annotation,
  `ann->kind == VELO_AST_OPTIONAL_TYPE`, since `Server | None` and
  `Server` are one type); (3) otherwise an empty table is decoded: its own
  fields' defaults apply, and a required field inside it is reported.
  (3) applies only to a struct type that does not reach itself through
  its fields; a self-reaching struct field (`next: Node`) with no default
  and no `| None` is refused at COMPILE time ("add a default or `| None`"),
  since decoding an empty table there would never end. (json decodes an
  absent struct field to None; settings want defaults, DEC-TOML-5.)
- **Unknown keys are an error by default** (`strict=True`, DEC-TOML-6):
  `servr: unknown key; did you mean server?` (a candidate within edit
  distance 2 among the table's field names, and fewer edits than either
  name has letters), at the unknown key. `strict=False` ignores them.
  The error is raised AFTER the known fields decode cleanly, so a file with
  a type error and a typo reports the type error first (the more likely
  cause of a failed start).
- **Duplicate keys** are a parse error (section 2.2), never "last wins".
- **Key spelling:** a key matches a field name exactly
  (`font_size`, not `font-size`); renaming (`@key["font-size"]` on a
  field) is a later slice shared with json (DEC-TOML-9).

### 3.4 Errors, in the user's terms

One error struct (DEC-TOML-7):

```python
error struct TomlError:
    msg: str     # "expected an integer, got the string \"80x\""
    file: str    # "" for decode(text) without file=
    line: int    # 1-based; 0 when there is no position (an IoError)
    col: int     # 1-based, bytes
    key: str     # "server.port", "servers[2].name"; "" for a syntax error
```

`str(e)` renders `settings.toml:12:8: server.port: expected an integer,
got the string "80x"`, the line an editor jumps to. A value is shown with
its TOML kind and, for a scalar, its text cut to 40 code points.

Names for main to assign rows to (working names): the modules `toml` and
`settings`; `Toml` and its variants `TStr TInt TFloat TBool TDateTime
TDate TTime TArr TTable TEntry`; `TomlError`; `parse`, `get`, `get_*`;
`@derive[toml]`, `from_toml`, `to_toml`, `toml.decode[T]`, `toml.load[T]`,
`toml.encode`; `TomlDoc` and its edit verbs (5); `settings.load[T]`,
`settings.explain[T]`, `Origin`, `SettingsError`, the dir helpers (6);
`settings.parse_env`, `settings.read_env_file` (7); `datetime.Date`,
`datetime.Time` (DEC-TOML-4). R117 (`@derive[json]`) is the precedent row.
Reserved by main: R217 (the whole `toml` surface of T1), R218
(`@derive[toml]`, recording `strict=True`), R221 (`datetime.Date`,
`datetime.Time`); each row lands with its slice. The rest are asked for
per slice.

## 4. Implementation, bounds and performance

### 4.1 Where the code goes

- `src/velo/lang/stdlib/toml.velo`: the tree, queries, the decoding
  helpers the derive calls, the writer, `TomlDoc`; and
  `src/velo/lang/stdlib/_tomlparse.velo`, the tokenizer and the flat
  parser, internal to the standard library (a leading `_` on a module,
  gitea #1977; split out for size, DEC-2056-1 (c)), so none of its names
  is public API. Ordinary velo, no `@native`, native on both backends
  (json's and xml's model). Runtime licence (an app links it).
- `src/velo/lang/typecheck_derive_toml.c`: the derive. The template
  machinery of `typecheck_derive_json.c` (`jd_put`, placeholders, the
  graft) moves first, as a pure move, to a shared seam so the derives do
  not fork (slice D0, section 4.5).
- **Field defaults in a derived body:** the template is velo source parsed
  by the parser, but a default is an AST node. T2 mints ONE zero-parameter
  task per defaulted field, `task <minted>() -> <field type>: return
  <default>`, whose body is a clone of the default node (`velo_ast_clone`)
  stamped with the struct's `mod_id`, and the decoder calls it for an
  absent key. Nothing is in scope in that task, so a default naming a
  module constant (`p: str = path`) cannot be captured by the decoder's
  own parameters (`v`, `strict`, `path`, `tag`) or `dj<n>` locals: it
  resolves exactly as `check_field_defaults` resolves it for the
  constructor. To the template it is an ordinary minted-name placeholder.
  json can adopt it later (DEC-TOML-5).
- `src/velo/lang/stdlib/settings.velo` (T6, T7): layering, origins, dirs,
  the `KEY=VALUE` reader; it imports `toml`, `os`, `fs`, `path`.

### 4.2 Denial-of-service bounds (docs/dos-census.md, docs/hardening.md)

A settings file is usually trusted, but `toml.parse` will also read
uploaded `pyproject.toml`s and the like, so it gets the census's parser
rule: a byte bound and a depth bound with safe defaults. As json's and
xml's `max_depth`, each is a keyword defaulting to a module constant; no
profile moves it (DEC-PROF-4 (a)). `load` passes its own `max_bytes` to
`fs.read_file`, so no profile knob of fs applies either. T1 adds the
parser's row to docs/dos-census.md.

| Bound | Default | Knob | Answer |
|---|---|---|---|
| file size (`load`, `settings.*`) | 1 MiB (`toml.max_file_bytes`) | `max_bytes=` (0 = none) | `TomlError` "file larger than 1048576 bytes" (fs's 1413) |
| nesting (tables + arrays + inline tables + dotted-key segments) | 128 | `max_depth=` | `TomlError` at the token that crosses it |
| keys per table, total nodes | none (bounded by bytes: ~4 bytes a key) | - | - |
| per-key lookup | a `Dict` index per table: O(1) | - | - |

Quadratic traps checked in T1's hostile set: 10^5 keys in one table
(a duplicate check by scan would be 5*10^9 compares), 10^5 `[[a]]`
elements, a 1 MiB string of `\u` escapes, a 128-deep dotted key, a
dotted-key chain re-opening one table 10^5 times, a long run of
backslash-newline in a multi-line string, and a long header name over
many keys (no table or value keeps its full key: one is built, walking
the placements up, only for an error). Each: linear time and memory,
measured at 10^5 by hand, pinned at 3*10^4 (`toml_hostile`) under a clock
a scan-based key lookup fails on the VM. Recursion depth
in the velo parser is bounded by `max_depth`, well under the VM's frame
cap and the native stack (#1726).

### 4.3 Writing a fresh file (T4)

`x.to_toml()` builds a derived value's `Toml` tree with no positions
(every line and col 0); `toml.encode(x)` (a struct or a sum: a document
is a table) writes that tree through toml's one writer, `_te_doc`, in
TOML 1.0 syntax: a table's inline values first as `key = value`, then
each sub-table as a `[table]` section and each non-empty array of tables
as `[[table]]` blocks, an array of arrays of tables as inline tables on
one line; None fields and Dict values are omitted, so a None field
reads back as its default (DEC-TOML-5; a None array element
faults: dropping it would shift the indices); strings as basic strings
with `\uXXXX` for a control character; a key bare when it can be, else
quoted; floats shortest round-trip, always with a `.` or an exponent
(`inf`/`nan` as TOML spells them); datetimes RFC 3339 with the offset
kept. `--print-config` uses it. Unlike `json.encode` it builds the tree
first: settings files are kilobytes, and the one writer of the layout is
also what T5's `set_value` renders a value with.

### 4.4 Performance target

Settings files are kilobytes; the cost that matters is an editor's start.
Targets (Release, native): a 10 KB file parsed and decoded in under 1 ms;
throughput at least 20 MB/s (xml's velo tokenizer measured 35-70 MB/s
natively, docs/xml-design.md 6.2); the VM at least 1 MB/s. Memory: the
tree within 20x the text (xml measured about 24x). Measured by a bench row
at T1 and T2 (`bench/`), never by the ladder. T1's row is bench_lang_eval row 42
(`bench/programs/42_toml_parse.velo`, a 10 KB editor settings file):
first reading (Debug runtime, the program's C at -O2, a loaded box) 1.0 ms
natively, about 10 MB/s, and 116 ms on the VM; the VM gap is an open item
of T1, not yet profiled. A C scanner is not planned;
it would be a later measured option, as for xml (DEC-XML-10).

### 4.5 The shared derive template (for `@derive[toml]`, `@derive[csv]`, later ones)

Main's ruling (2026-12-10): the move is a PURE-MOVE slice of its own,
**D0**, landed before T2 and before CSV's derive; json's parity and
typecheck rows (`test_lang_codegen_json_derive`,
`test_lang_typecheck_json_derive`, `test_lang_codegen_optional`) must
stay green and byte-identical in output. The CSV lane designs
`@derive[csv]` on the same seam; this section is the shape both read.

**D0 moves, unchanged in behaviour, from `typecheck_derive_json.c` to
`typecheck_derive_tpl.c` + its own seam header `typecheck_derive_tpl.h`**
(prefix `dtpl_`; a seam of its own, not `typecheck_derive_internal.h`,
which holds the AST-building combinators):

| json today | shared | what it is |
|---|---|---|
| `jd_t` (all of it: `jq` becomes the generic qualifier `mq`, `str_enum` stays) | `dtpl_t` + `derive` (the derive's and its module's name) | the template buffer, OOM flag, fresh-local counter, placeholder table, the decl |
| `jd_put`, `jd_indent`, `jd_field_expr` | `dtpl_put`, ... | writing velo source |
| `jd_ph`, `JD_PH*`, `jd_patch_visit` | `dtpl_ph`, ... | minted-name placeholders |
| `jd_own_tokens`, `jd_ready`, `jd_graft`, `jd_finish` | `dtpl_finish` (the rest static) | parse the template, stamp position and module, inject the method, append the tasks; the internal-error text names the derive |
| `jd_begin` | `dtpl_begin(tc, j, decl, derive, prefix)` | the type-name check against the format's LOCAL prefix (json keeps `dj`) and the `import <derive>` check |
| `jd_json_qualifier` | `dtpl_module_qualifier` (static: only the seam calls it; exported when a derive first needs it) | the alias of the format module's import |
| `jd_type` | `dtpl_type` | a type annotation written back as source |
| `jd_member_text` | `dtpl_member_text` | an enum member's text: its name, or a str enum's declared string |
| `jd_variant_decl`, `jd_put_variant_case` | `dtpl_variant_decl`, `dtpl_put_variant_case` | a sum variant's struct, resolved in the sum's module; its `case` line |
| `jd_named_type`, `jd_call_minted` | `dtpl_named_type`, `dtpl_call_minted(..., derive, mask)` | the call-site rewrite of `T.from_X` / `X.decode[T]` into the minted task, with the privacy check |
| `jd_is_json_member`, the INDEX-over-ATTR test of `json_decode_target` | `dtpl_is_module_member(tc, at, module, name, len)`, `dtpl_index_door(tc, callee, module, name, len)` | recognising a door `<module>.<name>` / `<module>.<name>[T]` |
| `jd_derives` | `dtpl_derives(d, VELO_LANG_META_DERIVE_X)` | does this decl carry the derive |

`dtpl_begin` also refuses a type name that starts with a placeholder
prefix, `djPH` or `djEX`; toml's prefix is `tq`, so
test_lang_typecheck_toml_derive pins both refusals. T2 added the
EXPRESSION placeholder: `dtpl_expr(j, e)` registers an AST expression
(a field's default) and the template writes `djEX<n>` where it stands;
the graft replaces that IDENT by `velo_ast_clone(e)`, which the derived
type's position and module then stamp like the rest.

**What stays per format** (each derive's own file,
`typecheck_derive_<fmt>.c`): the field-type admission (`jd_type_ok`), the
decoder and encoder writers (`jd_decode`, `jd_encode`, `jd_write`,
`jd_append`, which writes json's `djw` list), the door checks
(`check_<fmt>_*_call`), the format module's private `_d<x>_*` helper
tasks in its `.velo` file, and the `synthesize_*` prologues (the
"already declares to_X" check, the generic and `@flags` refusals, the
duplicate-variant check): each names its own method and wording, so they
are copied, and become a `dtpl_` prologue once a second derive shows the
common part. `typecheck_mock.c` holds its own copy of the parse-and-graft
steps; it is a later consumer of the seam, not folded in D0.

**What a new derive adds outside its file** (the CSV lane's checklist):
`meta.h` (a `VELO_LANG_META_DERIVE_<FMT>` bit); `meta.c` at its three
target lists (struct, enum, sum) and their "targets are: ..." error text;
the `typecheck_derive.c` dispatch at its three sites (struct, enum, sum);
the door hooks in `typecheck_call.c` (`from_X`, `decode[T]`, `encode`)
and `typecheck_call_method.c` (a sum's `to_X`); the `@staticmethod`
collision check in `typecheck_class.c` (`from_X` / `to_X`).

**One shape for every derive** (so a user learns it once; each name is
the format's, ruled per format):
- target `@derive[<fmt>]` = the module's name (R117's rule);
- `T.from_<fmt>(v, strict=...) -> T ! <Fmt>Error` from the format's tree,
  `<fmt>.decode[T](text, ...)` from text, `x.to_<fmt>()` and
  `<fmt>.encode(x)` back, each door expanded at the call into a task
  minted per type with `derived_task_lex(tc, decl, "<role>")`;
- `strict`'s DEFAULT is per format and ruled per format (json False,
  R117; toml True, DEC-TOML-6 and R218);
- the field-type error lists the admitted kinds and says "add
  @derive[<fmt>] to that type" for an underived named type;
- a decode error carries the path to the failing value in the format's
  own terms.

**Defaults, added by T2 (not D0):** one minted zero-parameter task per
defaulted field (section 4.1), called by the decoder for an absent key:
an ordinary minted-name placeholder, so the seam needs nothing new. TOML
needs it (DEC-TOML-5); CSV can use it for a missing column; json may
adopt it later (DEC-TOML-5's sub-question).

## 5. Comment-preserving write-back (T5)

### 5.1 The model

`toml.parse_doc(text) -> TomlDoc ! TomlError` (and `toml.load_doc(path)`)
parses as `parse` does and also keeps:

- the original text;
- per entry: the span of its key, its value, and its LINE (from the line
  start through a trailing comment and the newline);
- per table: its header span (none for the root or an implicit table) and
  the end of its last entry line (where a new key goes).

An edit records a REPLACEMENT of a span; `render(doc) -> str` copies the
text with the replacements spliced in. So:

- `render(parse_doc(t)) == t` byte for byte for every document (the census
  of T3 checks this on every valid toml-test file);
- an edited value keeps its line's indentation, the spacing around `=` and
  its trailing comment; nothing else moves;
- a replaced string keeps its style (basic, literal, multi-line) when the
  new value can be written in it, else becomes a basic string.

### 5.2 The edit API

```python
mut doc = toml.load_doc("settings.toml") !
doc.set_int("server.port", 9090)          # replace, or insert
doc.set_str("theme", "light")
doc.set_value("rulers", toml.parse_value("[80, 100]") !)
doc.remove("log_file")                    # the whole line, its comment too
toml.save_doc(doc, "settings.toml") !     # fs.write_file(atomic=True)
```

- `set_*` for each scalar kind and the datetimes, `set_value(key, Toml)`
  for anything else (an array, an inline table): no setter per element
  kind. (`parse_value`, one TOML value from text, is a T5 name.) A key
  that is present is
  replaced in place; an absent key is inserted after the last entry line of
  its table, at that entry's indentation; an absent table is appended at
  the end of the file as `[a.b]` after one blank line. A key inside an
  inline table rewrites that inline table (it is one value).
- A kind change (`set_str` on an integer key) is allowed: the file is the
  user's; the typed load will judge it.
- **Typed write-back:** `toml.update[T](mut doc: TomlDoc, x: T)` writes
  only the fields whose value differs from what the document decodes to,
  so changing one setting in an IDE's UI changes one line, and a default
  never gets written into the file just because the program knows it
  (DEC-TOML-10).
- **Lost update:** `save_doc` refuses (TomlError, "changed on disk since it
  was read") when the file's bytes differ from the text the doc was opened
  from, unless `force=True`; an editor then re-reads and re-applies.

### 5.3 As built (T5)

- **Spans.** The parser records them only for a `TomlDoc` (`_P.keep`;
  `parse` keeps none): per value node its text span; per table
  (`_TSpan`) its header line, the comment lines right above the header
  (`lead`), the last entry line written into it (`tls`..`tail`, for each
  table on a dotted key's path) and the section a dotted key made it in;
  per entry its own line. The walk of a key path notes the first value
  written in the text it goes into (an inline table or an array).
- **Edits are recorded, not applied.** `render` sorts the replacements
  once and splices them in. Each edit CLAIMS a key path (a Dict of the
  claimed paths and their prefixes); an edit whose path is a claimed one,
  a prefix of one, or inside one first applies the recorded edits and
  parses the text again, since the spans it needs may be gone. So n edits
  of distinct keys cost one sort; an edit inside an inline table or an
  array claims that value (it rewrites it), the removal of an
  array-of-tables element claims the array (later indices shift), and a
  new table claims its own path (a second key for it then finds the
  section the first made).
- **Where a new key goes.** After the last line written into its table, at
  that line's indentation; a table a dotted key made gets a dotted line
  there (`tls.key = ...`); the root's first key goes above the first
  header's comment lines; a table with no section of its own (a header
  made it on the way to a deeper one) or a key needing new tables gets a
  section at the end, one blank line after the text, unless an array of
  tables stands above it (a header would name its last element): then a
  dotted line in the nearest section. A table value (not inline) or an
  array of them is written as sections; one replacing sections takes the
  place of the first. Inside an inline table or an array, the value is
  rewritten whole (`_te_value`).
- **Removal** takes the entry's line with its trailing comment, or a
  table's sections (header through its last entry line) and its dotted
  lines; a section between two blank lines takes one along, while the
  comment lines above its header stay. `remove` answers False for an
  absent key.
- **`update[T]`** is minted per `@derive[toml]` struct and sum (not an
  enum: a document is a table): it decodes the document as T, not strict
  (a key T does not name is the user's), and compares `x.to_toml()` with
  the decoded value's tree: nested tables and same-length arrays of tables
  key by key (an array of tables only when the document holds it),
  anything else whole, every field written; only a differing key is set,
  a key x leaves None is removed. A document that does not decode as T fails with
  the decoder's error.
- **`save_doc`** applies and parses the edits first (a document they made
  invalid fails before the file is touched), reads an absent file as
  empty text, writes through
  `fs.write_file` (atomic), and afterwards the saved text is the one a
  later save compares against.

## 6. Layering (T6): the `settings` module

### 6.1 The order

Lowest to highest (the issue's order; DEC-TOML-11 the paths):

1. the struct's field defaults (code);
2. the system file: `/etc/<app>/<app>.toml`; Windows
   `%PROGRAMDATA%\<app>\<app>.toml`;
3. the user file: `$XDG_CONFIG_HOME/<app>/<app>.toml` (default
   `~/.config`), also on macOS (as git, gh and most CLI tools do);
   Windows `%APPDATA%\<app>\<app>.toml`;
4. any extra files the program names (an IDE's workspace file);
5. the environment: `<PREFIX>_<KEY>`, a table step written `__`
   (`MYAPP_SERVER__PORT=9090`; pydantic-settings' convention);
6. overrides: `"server.port=9090"` strings (the program's argparse collects
   them from `--set`; settings does not parse argv).

`config_file=` (the program's `--config PATH`) replaces 2 and 3 with that
one file. A missing system or user file is not an error; a missing
`config_file` is.

### 6.2 How layers merge without boxing

Each file parses to a `Toml` tree; the trees merge at the TREE level
(tables merge key by key, recursively; an array or a scalar replaces the
whole lower value, an array of tables too), and the merged tree is decoded
ONCE into `T`. So the derive is the only typed code, and a value in the
system file that is wrong is reported at ITS file and line even when a
higher layer does not override it.

Environment and override values are TEXT. They enter the merged tree as a
`TText` node, a PUBLIC variant of `toml.Toml` that T6 adds (an unparsed
scalar with its line, column and source; its own R-row then): a sum is
closed, so the variant lives in `toml.velo`, every `match` over `Toml`
sees it, and toml's derived decoder converts it. `toml.parse` never
answers one. The decoder converts `TText` by the FIELD's type: a `str`
field takes the text
verbatim (no quotes needed: `MYAPP_THEME=light`); `int`, `float`, `bool`
and the datetimes take TOML's scalar syntax; a `List`, `Dict` or struct
field takes a TOML value (`[80, 100]`, `{ host = "x" }`). Because the
target type is known, there is no implicit typing: `MYAPP_THEME=no` is the
string "no", and `MYAPP_TLS=no` is "expected a boolean (true or false)".

An env variable with the prefix that names no field is an error under
`strict=True` (a typo in a container spec should not silently fall back);
a field name matches its env spelling upper-cased (`font_size` ->
`FONT_SIZE`).

### 6.3 Where did each value come from

```python
cfg = settings.load[Editor]("myide", env_prefix="MYIDE",
                            files=[".myide/settings.toml"],
                            overrides=args.get_list("set")) !
print(settings.explain[Editor]("myide", ...same keywords...) !)
```

`settings.explain[T]` runs the same layering and answers `List[Origin]`,
one per leaf field:

```python
struct Origin:
    key: str      # "server.port"
    value: str    # its TOML rendering: "9090", "\"light\""
    source: str   # a file path, "env MYIDE_SERVER__PORT", "override", "default"
    line: int     # in that file; 0 otherwise
```

`settings.dump(origins: List[Origin]) -> str` renders a `--print-config`
dump that is itself valid TOML:

```toml
theme = "light"          # ~/.config/myide/myide.toml:3
font_size = 13           # default
[server]
port = 9090              # env MYIDE_SERVER__PORT
```

Separate tasks (rather than a generic `Loaded[T]` result) because, as
R117 records for `json.decode[T]`, a generic task cannot yet be fallible:
each front door is expanded at the call into a task minted per type.

Dirs, for programs that place files themselves: `settings.system_dir(app)`
and `settings.user_dir(app)` (the directories of 2 and 3; nothing made).

### 6.4 As built (T6)

- `settings.velo` builds every layer as a `toml.TTable` and merges them in
  order with `_merge` (a table in both merges key by key and keeps the
  lower one's position; anything else replaces). Each entry's `src` is the
  index of the layer that wrote it in a list of layer names (`default`,
  a path, `env NAME`, `override`), one layer per environment variable and
  per override.
- The doors are minted by `typecheck_derive_toml.c` beside toml's, on a
  `@derive[toml]` STRUCT whose module imports settings (the minted body
  calls settings' private `_layers`, `_located`, `_origins`, as toml's
  derived code calls `_td_*`); a call on any other type, or on a struct
  declared where settings is not imported, is refused naming the call.
  Both decode the merged tree once; on an error `_located` walks the
  error's key path through the merged tree and names the layer of the
  deepest entry on it.
- `explain` decodes, then walks `x.to_toml()`: one `Origin` per leaf (a
  table's keys are walked, an array is one leaf, a None field has none);
  its source is the layer of that exact key's entry, else `default`.
  `Origin.value` is `toml.encode_value` of the leaf.
- `toml.TText(value, line, col)` is decoded by `_td_text`: a `str` field
  takes the text verbatim, any other kind `parse_value`s it, and text that
  is no TOML value is "expected <kind>, got the text ...". An override's
  value is the text after its first `=`, verbatim; a missing extra file is
  skipped like the system and user files; only `config_file` must exist.
  Under `--file-root` the implicit system and user files outside the root
  are skipped too; an extra file or `config_file` outside it is an error.
- A whole table given by one environment variable or override
  (`APP_SERVER='{ host = "e" }'`) replaces the lower table whole, and every
  key under it explains as that variable. A key path is read in TOML's
  spelling, escapes in a `"..."` key included, so `dump` writes any key
  back as valid TOML.
- A module that imports settings may not name settings or toml by an alias
  that is a door's parameter (`import settings as app`): the minted body
  would read the parameter. The derive refuses it naming the alias.

## 7. The `KEY=VALUE` reader (T7)

`settings.parse_env(text) -> Dict[str, str] ! SettingsError` and
`settings.read_env_file(path, max_bytes=...)`, for os-release(5),
`/etc/default/*` and `.env`:

- one assignment per line, `NAME=value`, `NAME` `[A-Za-z_][A-Za-z0-9_]*`,
  an optional leading `export `; blank lines and `#` comment lines skipped;
- a value is unquoted (up to whitespace or ` #`, `\` escapes the next
  character), single-quoted (literal), or double-quoted (`\\ \" \$ \``
  and `\` newline escapes), or several of these adjacent (`a'b'"c"`),
  as a shell joins words;
- NO expansion (`$HOME` stays `$HOME`; os-release forbids expansion, and a
  reader that expands is a reader that runs commands next) (DEC-TOML-12);
- a repeated name: the last wins, as when the shell sources it
  (DEC-TOML-12);
- anything else (a line without `=`, an unterminated quote, a command)
  is a `SettingsError` at its line and column; the order of the file is
  kept in the Dict.

No writer: these files are written by other programs.

## 8. Slices

Each slice: both backends, codegen-parity cases
(`tests/lang_cases/codegen/NNN_toml_*.velo`), new tests at nightly birth
behind `nightly-toml` / `nightly-settings` rows whose globs are the
module, its derive C and its own cases (a regression pin for a bug the
slice fixes starts in the smoke set), `parity-asan.sh` on new shapes, the
census by hand (`rewind_census`, `ast_roundtrip_census`), a NEWS bullet,
docs/api regenerated by prep, a `velo-reviewer` pass, this header updated.

- **T0** this document, after the rulings (docs tier).
- **D0 the shared derive template.** Section 4.5, a pure move; json's
  rows green, its generated code unchanged.
- **T1 `toml.parse`.** The tokenizer and parser for section 2 (TOML 1.1),
  the `Toml` tree with positions, `get`/`get_*`, `TomlError` with
  file/line/col, the bounds of 4.2 and its hostile set, a hand-written
  corpus of valid and invalid documents (every bullet of 2.1 and 2.2),
  bench row, the dos-census row. DEC-TOML-4 (a)'s `datetime.Date` and
  `datetime.Time` (R221) land here or in a slice just before, with a
  validating field constructor for each (and for `DateTime`, which today
  is built only from a timestamp); its name is asked of main.
- **T2 `@derive[toml]`.** The minted default tasks (4.1), the derive,
  `from_toml`, `toml.decode[T]`, `toml.load[T]`, defaults for absent keys,
  unknown-key errors with a suggestion, sums by tag, the error texts of
  3.4; `test_lang_typecheck_toml_derive` for the compile-time refusals;
  an example (`examples/toml_settings.velo`). **The IDE can start here.**
- **T3 conformance census.** `tools/toml_conformance.sh` fetches toml-test
  (MIT, "Copyright (c) 2018 TOML authors") at a pinned tag and checksum
  into the scratch area and runs its valid and invalid documents through
  `parse` on both backends, comparing the valid ones against the suite's
  JSON form (`json` reads it); `tools/toml_conformance.tsv` checked in, a
  nightly-only ctest fails on any change (DEC-TOML-13; xml's
  DEC-XML-18 shape). The suite keeps per-version file lists (1.0, 1.1):
  both run. Also renders every valid document through `parse_doc`/`render`
  from T5 on.
- **T4 `toml.encode`, `to_toml`.** Section 4.3; round-trip pins
  (`encode(decode(encode(x))) == encode(x)`, and the decoded fields read
  back), a None field read back as its default.
- **T5 `TomlDoc`.** Section 5: spans, `render` identity, the edit verbs,
  `update[T]`, `save_doc` with the lost-update check.
- **T6 `settings` layering.** Section 6: dirs, env, overrides, `TText`,
  `explain[T]`, the dump. Windows paths pinned in the wine and MSVC runs
  (relative paths in lang cases; the dir helpers read a session's env).
- **T7 `KEY=VALUE` reader.** Section 7. Independent of T1-T6;
  scheduled after 0.1.5 with T6 (DEC-TOML-14).

## 9. Decisions (all ruled (a) by the user, 2026-12-10)

Each entry keeps its options for the record; (a) is the ruling.

- **DEC-TOML-1 The format.** (a) TOML only (recommended): it reads like
  the INI files users know and has a spec and a test suite, so "valid"
  means one thing; (b) a strict INI / key-file dialect only; (c) both
  behind one typed API (INI has no spec, so (c) means choosing one dialect
  and maintaining a second parser and writer for it).
- **DEC-TOML-2 The version.** (a) read TOML 1.1, write 1.0 syntax
  (recommended): 1.1 is a superset whose additions are editor-friendly
  (multi-line inline tables); (b) 1.0 only.
- **DEC-TOML-3 The modules.** (a) `toml` (format, tree, derive, document)
  and `settings` (layering, dirs, the `KEY=VALUE` reader) (recommended:
  layering is policy and stays out of `toml`; the one trace of it there
  is the `TText` variant T6 adds to `Toml`, section 6.2, since a sum is
  closed);
  (b) one module `toml`; (c) one module `settings` with the format inside.
- **DEC-TOML-4 Datetime values.** (a) add `datetime.Date` and
  `datetime.Time` (local date, local time) to `datetime`, and read an
  offset date-time as `DateTime` with a `Fixed` zone (`Z` is offset 0) and
  a local date-time as `DateTime` with the `Naive` zone (note: datetime's
  `Naive` is the UTC frame, so `.timestamp()` of a TOML local date-time
  reads it as UTC) (recommended: one
  date model in the stdlib, not one per format); (b) `toml`-private
  structs for all four; (c) datetimes read as strings in typed decode.
- **DEC-TOML-5 Absent keys.** (a) an absent key takes the field's default,
  an absent table decodes as an empty table, `T | None` is None
  (recommended; this is what a settings file is for); (b) json's rules
  (absent is an error unless `| None`; an absent struct is None). Sub-
  question: later give `@derive[json]` the same default rule (a behaviour
  change for json: a missing member with a default stops being an error)?
  Recommended: yes, as its own issue.
- **DEC-TOML-6 Unknown keys.** (a) an error by default (`strict=True`),
  with a "did you mean" suggestion; `strict=False` ignores (recommended:
  the issue's "a typo never silently falls back"); (b) ignored by default,
  as json; (c) a warning: needs a warnings channel the language does not
  have for a library (a `mut List[TomlError]` keyword out-list would be
  the shape), so not in v1.
- **DEC-TOML-7 Errors.** (a) one `TomlError(msg, file, line, col, key)`
  for syntax, decode and I/O (recommended: a settings user wants one
  "file:line:col" to fix); (b) json's split (`TomlError` for syntax,
  `TomlPathError` for decode) plus `IoError` passed through.
- **DEC-TOML-8 Sums and mixed arrays.** (a) a sum decodes from a table
  with a `type` key naming the variant, as json; a mixed array of scalars
  has no typed form (recommended); (b) also untagged sums decoded by
  first-variant-that-fits (refused: a later variant can never win and the
  error is unreadable).
- **DEC-TOML-9 Key spelling.** (a) exact field names in v1, a renaming
  field decorator later, shared with json (recommended); (b) also accept
  `-` for `_` (`font-size` for `font_size`): convenient for Cargo-style
  files, but two spellings of one key in one file is then a duplicate to
  define.
- **DEC-TOML-10 Typed write-back.** (a) `update[T]` writes only fields
  whose value differs from the document's, so defaults stay out of the
  file (recommended); (b) it writes every field.
- **DEC-TOML-11 Layer paths.** (a) section 6.1: `/etc/<app>/<app>.toml`,
  XDG on Linux AND macOS, `%PROGRAMDATA%` / `%APPDATA%` on Windows, env
  `<PREFIX>_A__B`, overrides `a.b=v`, `config_file=` replaces the system
  and user files (recommended); (b) the issue's flat
  `/etc/<app>.toml` and `~/.config/<app>.toml`; (c) macOS
  `~/Library/Application Support/<app>/`.
- **DEC-TOML-12 The `KEY=VALUE` reader.** (a) no `$` expansion, the last
  of a repeated name wins (recommended: the shell's meaning without
  running anything); (b) expansion of `${NAME}` from earlier lines (as
  docker compose does); (c) a repeated name is an error.
- **DEC-TOML-13 The conformance suite.** (a) toml-test is MIT: fetch it at
  a pinned tag and checksum into the scratch area, check in only our
  results table (recommended; DEC-XML-18's precedent, no third-party files
  in the tree); (b) vendor its files under `tests/` with their licence and
  an `spdx_headers` area row.
- **DEC-TOML-14 Scope for 0.1.5.** (a) T0-T5 in 0.1.5 (typed read,
  census, encode, editable document), T6-T7 when the IDE needs layering
  (recommended); (b) the whole epic T0-T7 in 0.1.5; (c) T0-T2 only.
