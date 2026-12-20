<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# CSV: read and write every CSV, typed rows, streaming, parallel (gitea #1348)

## Current state (2026-12-11): RULED; C1 to C4b, C5a, C5b, C5c built

Asked by the user 2026-11-20 ("dream one that reads and writes everything"),
started 2026-12-10 for 0.1.5. The user ruled every DEC-CSV-1..19 (a) and
DEC-FMT-COL-1 (a) on 2026-12-10 (section 11): `col` counts BYTES, 1-based;
then DEC-CSV-20 (b) (a parking `socket_reader`, shaped by DEC-CSV-27)
and DEC-CSV-21 (a) (after gitea #2074), DEC-CSV-22..26 (a) (BOM column,
sniff, encodings, quote char first, `BYTES` only with UTF-8), DEC-CSV-27
(c) (a `SocketReader` type parks; `CsvReader.next` never does).

**The proposal in one paragraph.** A stdlib module `csv` (ordinary velo,
both backends, native, nothing boxed) reads RFC 4180 and what real files
do beyond it (section 2) through ONE pull reader, `CsvReader`, over a
text, a `File` or fed chunks (a `Socket` through `SocketReader`, C3b).
A row is a `List[str]`; a `Dialect` (Python's vocabulary, four presets)
names the format. `@derive[csv]` binds a header ONCE to a struct's fields and decodes each
row into a typed value on the shared derive shape (settings-design.md
4.5). Every error is a `CsvError` (file, line, col, record, column name).
A reader holds at most one record (16 MiB) plus a 64 KiB buffer; the
caller's `next` loop rewinds each row's memory (section 5, an rss row in
C1 and C2; a generator loop does not rewind until gitea #2046).

**Speed (section 7).** Python's `csv.reader` ~140 MB/s, a native velo
`bytes` loop 155-260 MB/s; then a C scanner (C5), split (C6), SIMD (C7).

**Slices (section 10).** C1, C1b, C2, C3a, C3b, C4a, C4b, C5a, C5b,
C5c BUILT. C6 the parallel split. C7 SIMD. C8 integrations, #1363's
tool.

**Built** (each slice's entry in section 10 has the detail).
**C1** (R230; `176_csv_core.velo`, user page `docs/lang/csv.md`): the
81 MB file natively in 0.5 s in 8 MB RSS. **C1b** (`csv_oracle`,
`csv_spectrum`, nightly): 4500 seeded cases agree with Python's `csv`
or are one of three known departures (section 2). **C2** (R233;
`typecheck_derive_csv.c`): `@derive[csv]`, `T.from_csv(row, cols,
reader)` (the reader a third argument, gitea #2070), `csv.bind[T]`,
`decode`, `decode_rows`, `header`, `encode`, `x.to_csv(dialect=)`.
**C3a** (R235; `179_csv_sources.velo`): `http.response_csv`, a socket
or a subprocess's stdout through a fed reader, 1 GiB natively under
64 MiB of peak growth. **C3b** (R245, DEC-CSV-27 (c)):
`csv.socket_reader(s)` answers a parking `SocketReader`;
`CsvReader.next` never parks. Every streaming `next` loop (File, fed,
typed, pull, socket) rewinds each row on both backends, an rss row
each. **C4a** (R240): `csv.sniff`, `has_header` as Python's. **C4b**
(R240): `encoding=`, `errors=`, decoded per piece. **C5a**
(`bench/csv/`): the bench, numbers to take on an idle box. **C5b**
(7.2; `csvscan.{c,h}` in `velo_lang_rt`): each record scanned in C on
both backends, velo keeping the state, the BOM / `sep=` start and every
message. **C5c** (`csv_engines`, `test_csvscan`, nightly): the C scanner
held to the velo loops (the reference, `_REFERENCE` set in a copy of
the module) on seeded inputs, whole and in every piece size up to 9.

**Next slice reads:** section 11, then the slice's entry in section 10.

## 1. Scope and what other languages offer

**In scope.** Reading and writing delimited text: RFC 4180, Excel's
exports (`;` and decimal commas in European locales, `sep=;`, a BOM,
CRLF), TSV, Unix dumps (`\` escapes, LF), pipe-separated files. Typed
rows; untyped rows for exploration; huge files in bounded memory; every
core.

**Out of scope.** Inferring column types into a data frame (pandas' job;
a later `table` module could sit on this), fixed-width files,
spreadsheets (`.xlsx` is zip + XML), CSVW metadata, thousands
separators, comment lines other than an opt-in `comment_char`.

What is borrowed: Python `csv`'s dialect vocabulary, presets and
sniffer (not `QUOTE_NONNUMERIC`, which types cells by their quotes, nor
`field_size_limit` as global state); Go `encoding/csv`'s position per
field, lenient switch and ragged-row check; Rust `csv`'s binding by
header NAME and a byte path without UTF-8 checks (not serde's attribute
zoo); pandas' `decimal=` and `usecols` (through the typed struct; not
its object columns); simdcsv / zsv / simdjson's 64-byte bitmask scan
for C7.

## 2. The format: what is read

One state machine, the dialect's characters as parameters:

- A field is unquoted (it runs to the delimiter or a line end) or quoted
  (it starts with `quote_char` and may hold delimiters, line ends and
  the quote doubled `""`; with `escape_char` set, the escape and the
  byte after it stand for that byte).
- A record ends at CRLF, LF or a lone CR (all three on read; the writer
  writes `line_terminator`), or at the end of the input (a final line
  with or without its terminator reads the same).
- A UTF-8 BOM at the start is skipped. Excel's first line `sep=;` sets
  the delimiter when `honor_sep` is on (default on, DEC-CSV-3) and is
  then not a row.
- A blank line is a row of ZERO fields, `[]`, as Python's `reader`
  returns it; `dict_rows` and the typed doors skip it, as `DictReader`
  does.
- After a closing quote only a delimiter or a line end may follow:
  `Dialect.strict` (True by default, DEC-CSV-4) makes `"ab"c` a
  `CsvError` at `c`; False keeps Python's reading (`abc`). A quote
  inside an unquoted field (`ab"c`, `5'11"`) is literal in both modes
  (Python and Go's `LazyQuotes` agree).
- An unterminated quote at the end of the input is an error naming
  where the quote OPENED, not where the input ended.
- **Where the reader departs from Python's** (deliberate; C1b's oracle
  lists them as known rows): an unterminated quote is an error whether
  or not `strict` (Python's lenient reader ends the field silently);
  with `double_quote=False` a quote that ends a quoted field followed by
  more text is "text after a closing quote" (Python reads on with no
  strict check); after a closing quote under `strict=False` the rest of
  the field reads as an unquoted field, escapes included (Python adds
  the escape char literally). And where Python's departs from its own
  rule: with an escape char, a record whose last line follows an escaped
  line end and ends the input without a line end is "unexpected end of
  data" to Python's strict reader (`a\<LF>b`, while `a\<LF>b<LF>` reads);
  velo ends the record there, as at every final line. The default
  dialect and `skip_initial_space` agree with Python on every fuzzed
  seed (`tools/csv_oracle_known.tsv` holds the departures by dialect).
- A ragged row (another field count than the first row) is returned as
  it is by the untyped reader; `dict_rows` and the typed doors apply
  DEC-CSV-7 (3.4).
- NUL bytes are data inside a field; invalid UTF-8 is a `CsvError` by
  default (section 6).

Positions: `line` is the PHYSICAL line (1-based) where the reported
field starts, so a multi-line quoted field reports its own line;
`record` is the 1-based record number, header included (the row number
a spreadsheet shows); `col` is 1-based in bytes (xml's rule, DEC-XML-12:
computed only when an error is made).

## 3. Surface

### 3.1 The dialect (DEC-CSV-2)

```python
enum Quoting: MINIMAL, ALL, NONE

struct Dialect:
    delimiter: str = ","
    quote_char: str = "\""        # "" for no quoting at all
    escape_char: str = ""         # "" = quotes are doubled
    double_quote: bool = True
    quoting: Quoting = Quoting.MINIMAL     # the writer's rule
    line_terminator: str = "\r\n"          # the writer's; the reader takes any
    skip_initial_space: bool = False
    strict: bool = True                    # text after a closing quote is an error
    comment_char: str = ""                 # a line starting with it is skipped
    decimal_char: str = "."                # a typed float cell's point (DEC-CSV-18)
```

Each character is a one-byte `str` (a `str` is bytes and the scanner
compares bytes; no file in the wild needs a multi-byte delimiter).
Presets are zero-argument tasks returning a `Dialect`: `excel()` (the
defaults), `excel_tab()` (`\t`), `unix()` (LF, `ALL`), `tsv()` (`\t`, no
quoting, `escape_char="\\"`: the escape and the next byte stand for that
byte). A `const` must be a compile-time constant, so a struct-valued
module constant is refused (probed 2026-12-10); a keyword default
`dialect: Dialect = Dialect()` runs on both backends (probed; precedent
`term.style(fg: Color = Default())`).

`check_dialect(d) -> None ! CsvError` answers whether a dialect is
usable, for one built from a command line (#1363); a reader or writer
given an unusable one FAULTS. Unusable: a character longer than a byte;
`delimiter` empty, CR or LF; any two of `delimiter`, `quote_char`,
`escape_char`, `comment_char` equal (the empty ones aside);
`decimal_char` equal to `quote_char`, `escape_char` or `comment_char`;
CR or LF as any of the four characters; `quote_char=""` with
`quoting=ALL`; an empty `line_terminator`. Allowed: `decimal_char` equal to
`delimiter` (`"12,50"` in a `,` file: such cells must be quoted, and
the writer quotes them), and `quoting=NONE` with `double_quote` and no
escape (`NONE` never quotes).

`QUOTE_NONNUMERIC` is left out: on a `List[str]` row the writer has no
types to go by (a `007` cell is a string), and a typed writer knows its
types but writes from `to_csv`'s strings (Python 3.12's
`QUOTE_STRINGS`/`QUOTE_NOTNULL` are DEC-CSV-17 (b)'s analogue).

### 3.2 Reading rows (DEC-CSV-6)

```python
struct CsvReader: ...                          # the cursor; opaque
task reader(text: str, *, dialect: Dialect = Dialect(), file: str = "",
            max_record_bytes: int = default_max_record_bytes,
            max_fields: int = default_max_fields) -> CsvReader
task file_reader(f: File, *, <the same keywords>) -> CsvReader
task socket_reader(s: Socket, *, <the same keywords>) -> SocketReader  # C3b
task feed_reader(*, <the same keywords>) -> CsvReader
    def next(mut self) -> List[str] | None ! CsvError | IoError
    def feed(mut self, chunk: str) -> None     # a feed_reader only
    def finish(mut self) -> None               # a feed_reader: no more input
    def is_done(self) -> bool                  # None from next meant the end
    def line(self) -> int                      # where the last row started
    def record(self) -> int

task parse(text: str, *, dialect: Dialect = Dialect()) -> List[List[str]] ! CsvError
task rows(mut r: CsvReader) -> yields List[str] ! CsvError | IoError
task dict_rows(mut r: CsvReader, *, strict: bool = False)
    -> yields Dict[str, str] ! CsvError | IoError

struct SocketReader: ...                       # C3b, DEC-CSV-27 (c); opaque
    def next(mut self) -> List[str] | None ! CsvError | IoError  # parks
    def is_done(self) -> bool
    def line(self) -> int
    def record(self) -> int
```

`reader(text)` takes a text, as `xml.reader(text)` does; the other
sources have their own verb (`file_reader`, `socket_reader`,
`feed_reader`). `next` answers a row or `None`. `None` means the end
(`is_done()` True), except on a fed reader, where it also means its
buffer ends inside a record (`is_done()` False): the caller feeds the
next chunk and calls `next` again. This is xml's DEC-XML-6 (a): one
pull struct, fallible per call, any source. DEC-CSV-6 (b) is xml's
other spelling, a sum `Next = Row | NeedInput | EndOfInput`, which needs
a `Row` struct around each list.

**The big-file door is the pull loop** until gitea #2046 lands:

```python
with open("big.csv") ! as f:
    mut r: csv.CsvReader = csv.file_reader(f)
    while True:
        row: List[str] | None = r.next() !
        if row is None:
            break
        use(row)
```

`rows(r)` is the generator for `for row in csv.rows(r) !:` (a fallible
generator lowers on both backends, generators-design.md); it streams
lazily, but until gitea #2046 (a generator loop does not rewind) every
row it yields stays alive to the loop's end, so it serves small inputs
(section 5). A
`file_reader` reads 64 KiB pieces with `read(f, n)`, which parks
(DEC-FILE-24); stdin is `file_reader(stdin())`. The reader stores byte
offsets and counters, never a row or a field (xml 3.2, #1852), so a
caller's loop over `next` rewinds each row's memory.

`dict_rows` reads the first row as the keys (a duplicate name is a
`CsvError`) and skips blank rows; a ragged row follows DEC-CSV-7.

### 3.3 Writing (DEC-CSV-8)

```python
struct CsvWriter: ...
task writer(f: File, *, dialect: Dialect = Dialect(), bom: bool = False,
            guard_formulas: bool = False) -> CsvWriter
    def write_row(mut self, fields: List[str]) -> None
    def close(mut self) -> None ! IoError      # fs.sync, as XmlWriter.close
task format_row(fields: List[str], *, dialect: Dialect = Dialect()) -> str
```

`MINIMAL` is Python's rule, byte for byte (C1 fuzzed it against
Python's writer for the default, an escape char, `double_quote=False`,
`NONE`, `ALL`, a space delimiter and an odd line terminator): the
delimiter, CR, LF or a byte of the line terminator quotes a field; the
quote is doubled (or escaped without `double_quote`) and the escape
char escaped, neither quoting by itself; the one field of a one-field
row that is empty is quoted (else it reads back as a blank line), as an
empty field is with a space delimiter and `skip_initial_space`. velo
ADDS what Python's writer leaves bare and its reader would not read
back: a leading space under `skip_initial_space` and a leading
`comment_char` in a row's first field are quoted (escaped under
`NONE`). `ALL` quotes every field. `NONE` escapes those bytes with
`escape_char` and FAULTS on a field it cannot spell (a dialect that cannot write the
program's data is the program's mistake). `write_row` writes its line
at once through `write` (the File buffers; xml's X4 found a growing
`str` buffer field keeps every piece). A failed `write` LATCHES on the
File (file-api-design.md); `close` consumes the latch through
`fs.sync` and answers it as an `IoError`. `bom=True` writes the BOM
Excel needs to read UTF-8. `guard_formulas` is section 9's defence.

### 3.4 Typed rows: `@derive[csv]` (DEC-CSV-9, DEC-CSV-10)

Built on the shared derive shape (settings-design.md 4.5): the D0
seam (`typecheck_derive_tpl.{c,h}`, `dtpl_*`, on master) writes the
template, `typecheck_derive_csv.c` what stays per format, `csv.velo` the
private `_dc_*` helpers; a defaulted field's default is a minted task per
field through the seam's expression placeholder, as `@derive[toml]` (T2)
and `@derive[json]` (#2045) do for an absent member. The derive bit is
13 (`VELO_LANG_META_DERIVE_CSV`). C2 touches the
plan's checklist of files outside its own (struct and enum targets; an
enum cell's type carries `@derive[csv]`, json's rule; a sum is
refused), and its door hooks add `decode_rows[T]`, `bind[T]`,
`header[T]`; the seam itself needs nothing new for CSV.

```python
import csv

@derive[csv]
struct Order:
    """One order line."""
    id: int
    customer: str
    amount: float
    paid: bool = False          # a missing column takes the default
    note: str | None            # a missing column is None

with open("orders.csv") ! as f:                 # the big-file door (#2046)
    mut r: csv.CsvReader = csv.file_reader(f)
    cols: csv.Columns = csv.bind[Order](r) !    # reads the header row
    while True:
        row: List[str] | None = r.next() !
        if row is None:
            break
        o: Order = Order.from_csv(row, cols, r) !
        total += o.amount
for o in csv.decode_rows[Order](r) !:          # the same, small inputs until #2046
    total += o.amount
orders: List[Order] = csv.decode[Order](text) !             # ! CsvError
out: str = csv.encode(orders)                               # header + rows
# o.to_csv(dialect=Dialect()) -> List[str]    csv.header[Order]() -> List[str]
# csv.bind[Order](mut r: CsvReader, header=True, strict=False) -> csv.Columns ! CsvError | IoError
# Order.from_csv(row: List[str], cols: csv.Columns, reader: CsvReader | None = None) -> Order ! CsvError
# csv.decode[Order](text, dialect=, file=, header=True, strict=False) -> List[Order] ! CsvError
# csv.encode(xs: List[Order], dialect=, header=True) -> str
```

CSV has no tree, so decoding is two steps: (1) `bind[T](r)` reads the
header row (none with `header=False`) and maps
each field to a column index ONCE (a missing optional or defaulted
field gets -1; a missing required field and two columns that would fill
one field are `CsvError`s at the header's line; an empty input binds no
column and reads no row); (2) `from_csv(row, cols, r)` decodes a row by
index, and the reader `r` the row came from places a bad cell (its line
and byte column are found again from the record's start, which the
reader keeps; a fed reader fed since, or no reader, gives 0). A
`Columns` never holds its reader: a reader that a second struct also
holds keeps every buffer its loop reads (measured: a 17 MB file grew the
`next` loop's peak by 19 MB on both backends, against 1 MB unaliased;
gitea #2070, which C2 designs around). `decode_rows[T]` does both over a reader (a generator:
small inputs until gitea #2046), `decode[T]`
collects a text's rows into a `List[T]`, and `encode` takes a list: the
shared plan's `decode[T](text) -> T` becomes `-> List[T]` because a CSV
text is a list of rows (DEC-CSV-9). `Columns` (the indexes plus the
header, for messages) and `bind`, `header`, `decode_rows` are CSV's
additions to the plan; nothing changes in the seam.

- **Header matching** (DEC-CSV-10): an exact match wins; otherwise both
  names are NORMALISED on bytes (ASCII letters lowercased, digits kept,
  each run of other ASCII bytes made one `_`, `_` trimmed at both ends,
  bytes 0x80 and up kept as they are): `Order ID` matches `order_id`,
  `Größe` stays `größe`. Two columns normalising to one field (or one
  name twice) is an error naming both; a duplicate no field binds is
  ignored unless `strict`. Two fields whose names normalise alike (`a_b`,
  `a__b`) may both bind one column; a field-less struct writes blank
  lines, which read back as no rows. A renaming decorator is DEC-TOML-9's later
  shared slice.
- **No header** (`header=False` on `decode_rows` / `decode`): columns
  are the fields in declaration order.
- **Cell types:** `int` (as velo's `int(s)` reads it), `float` (`float(s)`; with
  `decimal_char=","` the comma is read as the point), `bool` (DEC-CSV-12),
  `str`, `char`, an enum (its member's name, a str enum its string, json's
  rule), and `T | None` of these. `datetime` cells (`DateTime`, `Date`, `Time`)
  wait for a public text parser in `datetime` (the types exist, toml's T1,
  DEC-TOML-4; toml.velo's own date-time reader could be lifted); until then a
  `str` field. A struct, list or dict field is a compile error naming the field
  (CSV is flat); a sum is refused.
- **Empty cells** (DEC-CSV-17): an empty cell is `""` for any `str` or
  `str | None` field, defaulted or not; for another type it is None for
  `T | None`, the default for a defaulted field, and an error otherwise
  ("empty cell, expected an integer"). A MISSING column is the default
  or None, for every type.
- **Errors:** a bad cell is a `CsvError` with the CELL's line and col,
  the record and the column name: `orders.csv:12:9: record 11, column
  amount: expected a number, got "12x"`. Always an error, whatever
  `strict` says.
- **`strict`** (DEC-CSV-7; the derive's, on `bind`, `decode_rows`,
  `decode` and `dict_rows`, apart from the reader's `Dialect.strict`):
  False by default (json's R117 rule): unknown columns are ignored, a
  SHORT row's missing cells read as empty, EXTRA cells are ignored.
  True makes an unknown column and a ragged row errors.
- **Write:** `to_csv()` renders each field: ints in decimal; floats as
  `str(f)` (the shortest text that reads back as the same float,
  formatlang.c) plus `.0` when that text has no `.`, `e`, `n` or `i`
  (`3` -> `3.0`, `-0` -> `-0.0`, `1e+16` and `nan` as they are), with
  `decimal_char` for the point (DEC-CSV-13); bools as DEC-CSV-12; None
  as `""`; enums by name. `csv.encode` adds the header (`header=False`
  leaves it out); a stream writes `w.write_row(csv.header[T]())` then
  `w.write_row(x.to_csv())`; `x.to_csv(dialect=d)` writes `d`'s
  `decimal_char` (the default dialect's is `.`), so a decimal-comma
  stream writes `w.write_row(x.to_csv(dialect=d))`.

### 3.5 Sources and sinks

| Source | How |
|---|---|
| a path | `with open(p) ! as f:` + `csv.file_reader(f)`; `--file-root` applies |
| stdin | `csv.file_reader(stdin())` |
| a text, an `httpclient` body | `csv.reader(s)`, `csv.parse(s)`, `csv.decode[T](s)`; a reply body is a whole `str` today (16 MiB cap; a streaming body is httpclient's own later work) |
| a socket, a subprocess's stdout (a `Socket`) | `csv.socket_reader(s)`, whose `next` parks for each piece (C3b); or a fed reader whose loop, or a `pull(mut r, s)` task, does `sock_read` (C3a) |
| anything else | `feed_reader()` + `feed(chunk)` |

| Sink | How |
|---|---|
| a File, stdout | `csv.writer(f)`, `csv.writer(stdout())` |
| a `str`, a socket | `csv.encode(xs)`, `format_row` (+ `sock_write`) |
| an HTTP response | `http.response_csv(status, body)` (a `text/csv; charset=utf-8` response); streamed, a `ChunkSource` whose `next_chunk` formats the next rows, through `response_source` (C3a) |

### 3.6 Names for main to assign rows to (working names)

The module `csv`; `Dialect` and its fields `delimiter quote_char
escape_char double_quote quoting line_terminator skip_initial_space
strict comment_char decimal_char`; `Quoting` (`MINIMAL ALL NONE`); the
presets `excel excel_tab unix tsv`; `check_dialect`; `CsvReader`,
`reader`, `file_reader`, `socket_reader`, `feed_reader`, `chunk_reader`,
`next`, `feed`, `finish`, `is_done`, `line`, `record`; `parse`, `rows`,
`dict_rows`; `CsvWriter`, `writer`, `write_row`, `close`, `format_row`;
`CsvError` (`msg file line col record column_name`); `@derive[csv]`,
`from_csv`, `to_csv`, `decode[T]`, `encode`, `decode_rows[T]`,
`bind[T]`, `header[T]`, `Columns`; `sniff`, `Sniffed` (`dialect`,
`has_header`); `split`, `Chunk` (`path offset length line record`); the
keywords `max_record_bytes max_fields strict header honor_sep bom
guard_formulas errors encoding`, the module constants
`default_max_record_bytes default_max_fields` (DEC-PROF-6's `default_*`
spelling); `http.response_csv`.

The rule applied: Python's names are borrowed where the meaning
matches (R3): `reader`, `writer`, `delimiter`, `quoting`, `strict`,
`excel`, `excel_tab`, `sniff`; Python's run-together attribute words are
the same words in velo's snake_case (R5, R6): `quotechar` ->
`quote_char`, `escapechar` -> `escape_char`, `doublequote` ->
`double_quote`, `lineterminator` -> `line_terminator`, `skipinitialspace`
-> `skip_initial_space`, `writerow` -> `write_row`. `DictReader` (a
class) becomes `dict_rows` (a generator). `max_record_bytes` follows
`max_body_bytes`. `write[T]` is avoided: `from csv import write` would
shadow the builtin `write`.

## 4. Errors

### 4.1 One error struct (DEC-CSV-5, DEC-CSV-19)

```python
error struct CsvError:
    msg: str          # "expected an integer, got \"12x\""
    file: str         # "" unless the reader was given file=
    line: int         # 1-based physical line; 0 for no position
    col: int          # 1-based, in bytes
    record: int       # 1-based record number, header included; 0 for none
    column_name: str  # the header name, "#3" without a header; "" for syntax
```

`TomlError` is `msg file line col key`; CSV keeps the first four in the
same order and replaces `key` by the pair a CSV user reads, so a tool
printing `file:line:col: msg` treats both alike. `col` counts bytes in
all of them (DEC-FMT-COL-1 (a): the compiler's diagnostics, xml, csv;
toml and json move to bytes in SMALLFIX6). `str(e)` renders
`orders.csv:12:9: record 11, column amount: expected an integer, got "12x"`.

File errors stay `IoError`: `next` on a `file_reader` fails
`! CsvError | IoError` with the read's own error, as
`datasets.read_delimited` fails `DataError | IoError`. TOML folds them
into its error (DEC-TOML-7); CSV keeps them apart (DEC-CSV-19 (a)).

### 4.2 Faults (the program's mistakes) and final errors

FAULTS: an unusable dialect (3.1), `NONE` quoting with a field it cannot
spell, `feed` on a reader that is not fed, `write_row` after `close`.
An error is FINAL: `next` after a `CsvError` answers the same error again
(xml's rule), it does not fault.

## 5. Streaming and bounded memory

- **The buffer.** A reader holds one `str` buffer and a cursor. When a
  record is cut by the buffer's end, the unread tail and the next piece
  are joined (one copy of at most one record plus 64 KiB), and the scan
  RESUMES where it stopped (it keeps the quote state and the offset it
  reached), so a long record costs linear time, not quadratic (xml's
  `max_token` lesson). This holds for the File reader, whose read grows
  with the record. A FED reader joins each chunk to the unread tail, so
  a record fed in small chunks costs time quadratic in its length over
  the chunk size (a 4 MiB field in 1 KiB chunks: 0.6 s natively), and a
  caller's loop that does not rewind keeps every intermediate buffer (a
  1 MiB record peaked at 1 GB). Feed large chunks; `socket_reader` (C3b)
  reads as the File reader does.
- **The bounds.** A record longer than `max_record_bytes` (16 MiB, xml's
  `max_token`) is a `CsvError` naming where it started, after at most
  that many bytes are buffered: an endless quoted field costs 16 MiB,
  never the box. A record of more than `max_fields` fields (65536,
  DEC-CSV-14) is an error too: 16 MiB of commas would otherwise be 16 M
  empty strings. Per DEC-PROF-4 (a) the caps are module constants
  (`default_max_record_bytes`, `default_max_fields`), each a keyword's
  default, not a profile knob.
- **The rewind.** No `str` or list made per row is stored in the
  reader, so a caller's loop over `next` gives each row's memory back
  per iteration (#1746, #1852; xml streamed 110 MB at 3.6 MB RSS). The
  generator doors (`rows`, `dict_rows`, `decode_rows`) do NOT stream
  in bounded memory today: measured on the prototype (7.1), the lazy
  pull `for row in csv.rows(r) !:` keeps every row it was given until
  the loop ends (775 MB RSS for the 81 MB file natively), where the
  `next` loop holds 8 MB: the rows a generator makes live in its
  instance's memory, which no loop rewinds ("no generator loop is an
  eligible rewind scope today", generators-design.md). Filed as
  gitea #2046 (a language change for another lane); until it lands the
  generators serve small inputs and the pull loop over `next` is the
  documented big-file door (DEC-CSV-6). C3a pins 1 GiB natively (96
  MiB on the VM) under 64 MiB of peak growth through a fed reader.
- **Amplification.** A whole-text `parse` or `decode` is linear in the
  text but not 1:1: a 1 MiB body of `a\n` is 512 K one-field rows. C1
  measures the factor for its census row (base64's row states its 9x).
- **Zero copy** (the issue's "a field is a view into the buffer"): not
  in v1. A `str` slice is a copy (cgobj.h `velo_cgstr_slice`) and no
  view type exists; the copy is per field, rewound per row. A view
  `str` belongs to the runtime's str-representation work.

## 6. Encodings, sniffing, Excel quirks

- **UTF-8** is checked by default (C1): an invalid byte is a `CsvError`
  at its line and col. `col` does not count a skipped BOM on line 1
  (DEC-CSV-22 (a)).
- **`encoding=` and `errors=`** (C4b, built; DEC-CSV-15, DEC-CSV-24 (a),
  DEC-CSV-26 (a)): the keywords of the reader doors (`reader`,
  `file_reader`, `feed_reader`) take the enums `csv.Encoding` (`UTF8`,
  the default, `LATIN1`, `CP1252`, `UTF16`, whose byte order its BOM
  decides, little-endian without one, as Python on every common machine)
  and `csv.Errors` (`STRICT`, the default: undecodable input is a
  `CsvError` at its place; `REPLACE`: U+FFFD, for UTF-8 one per maximal
  valid start as Python and the Unicode standard count them; `BYTES`: no
  check, a `str` is bytes, the fastest path, and UTF-8 only: with another
  encoding the door FAULTS, DEC-CSV-26 (a)). A decoding reader (any
  encoding but UTF-8, or `REPLACE`) puts each raw piece (a File read, a
  `feed`, the whole text) through a velo decoder to UTF-8 before the
  scan; the decoder keeps a character the piece cuts short (a UTF-8
  sequence, a UTF-16 unit or surrogate pair) in the reader's `_raw` for
  the next piece, and stops under `STRICT` at the first undecodable
  input, whose message (`byte 0x81 is not CP1252`, `invalid UTF-16: a
  low surrogate without its high`) the reader fails with once the scan
  reaches it. A UTF-16 BOM decodes to U+FEFF, which the reader skips as
  UTF-8's. `col` counts bytes of the decoded text, and a BOM is not a
  column also when the error comes before the first record (a File
  reader counted it before C4b). ASCII runs of LATIN1 and CP1252 are kept
  as slices. A native decoder only if C5's bench asks for one.
- **Writing** is UTF-8; `bom=True` for Excel.
- **`sep=;`** is read in C1 (default `honor_sep=True`, DEC-CSV-3).
- **Sniff** (C4a, DEC-CSV-23 (a), built). `csv.sniff(sample, *,
  delimiters=",;\t|") -> Sniffed ! CsvError`, `Sniffed(dialect,
  has_header)`. The sample is cut to 64 KiB (a character the cut splits
  held back) and read by the real reader, fed and not finished, so a last
  record no line end closes is left out (it may be cut) unless it is the
  only one; a final CR closes its record. The quote char comes FIRST
  (DEC-CSV-25 (a)), by where quotes sit, Python's heuristic on the raw
  bytes: of `"` and `'`, the one that
  wraps more fields wins, `"` on a tie; a field is wrapped when the quote
  opens it (at a line start or after a byte of `delimiters`, one space
  between allowed) and the next quote that is not doubled closes it
  right before such a byte, a line end or the end. Then each delimiter
  of `delimiters` (duplicates dropped) with that quote char is a
  candidate `Dialect(delimiter=, quote_char=)`; a candidate scores its
  non-blank records when they all have one field count above 1, and 0
  when they do not or the reader fails. The most records wins; ties go to
  the earlier delimiter. An Excel `sep=X` first line makes `X` the only
  delimiter (the quote char switches to the other one if `X` is it), and
  an `X` no dialect can use is the reader's `sep=` error (line 1, col 5).
  No candidate scoring is a `CsvError` (no position), never a guess of
  `,`. `has_header` is Python's `Sniffer.has_header` on the winner's
  first non-blank record and the 21 records after it, blank ones counted
  as Python counts them: each
  column of the later records as wide as the first keeps one kind (a
  number by `float`, standing in for Python's `complex`, or a length in
  characters) or is dropped; the first record is a header when more kept
  columns differ from it than agree, and a column no later record fills
  counts as differing (Python's quirk, kept: a one-record sample has a
  header). Agreed with Python's `has_header` on 1200 seeded samples
  given the same dialect and the same cut. Choosing the quote char first
  keeps a quote char that joins lines into one field: `"a,b\nc",d\ne,f`
  sniffs `"` (two records), not `'` (three; pinned). Not sniffed:
  `skip_initial_space`, the escape char,
  the line terminator (the reader takes any).

## 7. Performance

### 7.1 Measured (2026-12-10; super at load 12-24; indicative)

Files: `narrow.csv` 81 MB (2 M rows, 5 fields, no quotes) and
`quoted.csv` 93 MB (a third of rows with a quoted multi-line field
holding `""` and `,`), written by Python's writer. Every run caged.

| Run | narrow | quoted |
|---|---|---|
| Python 3 `csv.reader`, counting fields (C reader) | 0.60 s, 135 MB/s | 0.65 s, 143 MB/s |
| velo native (Release `--emit-exe`, `-O2`), loop on `str` (`s[i]`) | 2.65 s, 31 MB/s | 2.63 s, 35 MB/s |
| velo native, loop on `bytes` (`b[i]`) | 0.31 s, 262 MB/s | 0.60 s, 156 MB/s |
| velo VM (Release), `bytes` loop, first 10 MB | 0.77 s, 13 MB/s | 0.69 s, 14.5 MB/s |
| velo VM, `str` loop, first 10 MB | 1.17 s, 8.5 MB/s | 1.00 s, 10 MB/s |
| C1 prototype, native: `file_reader` + `next` loop | 0.38 s, 214 MB/s, 8 MB RSS | 0.43 s, 215 MB/s, 7 MB RSS |
| C1 prototype, VM: the same, first 10 MB | 1.05 s, 9.5 MB/s, 14 MB RSS | |
| C1 prototype, native: `for row in csv.rows(r) !:` | 0.53 s, 775 MB RSS (nothing rewound) | |

The spikes (`$VELO_SCRATCH/notes/csv1-spike/`) read the whole file,
scan it once building and dropping each row's `List[str]`; the
prototype is section 2's reader (64 KiB `read` pieces, a `bytes` view
of the buffer, every dialect knob but comments and encodings), agreeing
with Python on 11 hand cases on both backends; times include
process start and the read; field counts equal Python's. **Indicative,
not the streaming reader's figures:** the native `bytes` spike peaked at
675 MB RSS (one call whose arena never rewinds; section 5's loop bounds
the real reader) on a loaded box. pandas (no pyarrow), Go and Rust (no
toolchain) were not run; C5's bench rows add them where present.

### 7.2 The plan (DEC-CSV-11)

1. **C1: velo-written**, section 2's state machine over `bytes`
   (integer byte reads), `str.find` to jump over quoted content. It
   stays for good as the REFERENCE engine: kept in the tree (a test
   build selects it), tested against Python's `csv`, and every later
   engine is tested against it.
2. **C5: a C record scanner** in `velo_lang_rt` (runtime licence, a row
   in `tools/check_spdx.areas`) through an `@native` row
   `_scan(buf: str, pos: int, dialect_bits: int, max: int) -> str`
   answering the record's field boundaries as BINARY offsets packed in a
   `str` (read back through `.encode()` and `b[i]`, no text parse;
   regex's `_run_text` precedent, since `@native` cannot return a list);
   velo slices the fields. One call per record; a `_scan_many` variant
   (up to N records per call) amortizes the call on the VM. **Its cost:**
   two copies of the rules, and a shared C core is invisible to parity
   (both backends call the same C, the `bits` lesson), so a differential
   fuzz gate runs C5 against C1 (and Python) on generated files.
   **As built (C5b, C5c):** two rows, `_scan_record(buf, n, pos, line,
   ls, bits, max_record, max_fields) -> str` (velo/lang/csvscan.h's
   words, 8 bytes each, little-endian, then the bytes of fields that are
   no span of the buffer, padded to whole words and read back as one
   `Array[I64].from_le_bytes`) and `_find_end_at(...) -> int`
   (`at << 4 | state << 1 | found`); `bits` holds the dialect and the
   input's end. `_start` (BOM, `sep=`) and every message stay in velo.
   The reference is chosen by the module constant `_REFERENCE`, not a
   reader field: a test outside the module cannot reach a private
   constructor, and the gate (`tools/csv_engines.sh`) imports a copy of
   the module with the constant set. Python judges the C engine in
   `csv_oracle`, the reference judges it in `csv_engines` (rows, lines,
   each error's message and place, and which fed piece answers each row).
   `_scan_many` waits for the bench.
3. **C7: SIMD**, a bitmask pass in the C5 scanner, the scalar path as
   fallback, held to C5's and C1's output by the same gate.
4. **Typed cells**: `int(s)`/`float(s)` per cell; a scanner answering an
   int directly is a later, measured option.

Targets come from C1's measurement, not promised here. Bench rows (C5):
rows/s and MB/s for narrow, wide (100 columns) and quoted-heavy files,
untyped and typed, against Python `csv` (`reader`, `DictReader`) and
pandas / Go / Rust where present.

## 8. Parallel parse (C6, DEC-CSV-16)

A record boundary cannot be found from an arbitrary offset: a line end
may be inside quotes. The method is SPECULATIVE AND VERIFIED at every
boundary, so a wrong guess costs time, never wrong rows:

1. **Guess.** `csv.split(path, parts) -> List[Chunk] ! CsvError |
   IoError` cuts the file into equal byte ranges; per range, in
   parallel, it counts quote bytes and line ends (a CRLF cut across two
   ranges counted once, a lone CR counted, as `line` counts). With
   doubled-quote escaping, a prefix sum of quote parity guesses whether
   each range starts inside a quoted field, and each cut moves forward
   to the first line end the guess says is outside quotes. The guess is
   wrong when a quote byte did not open or close a field (`ab"c`, a
   comment line, a `\` escape).
2. **Parse and verify.** Each `Chunk` (`path`, `offset`, `length`, its
   first `line` and `record`) is read by its own `chunk_reader(c)`,
   which opens its OWN File (no shared read state). A chunk reader must
   end exactly at its chunk's end, outside quotes, on a record
   boundary; it reports where it ended. The collector checks every
   boundary in file order; at a mismatch it re-parses from the last
   verified boundary sequentially and discards the speculative rows
   after it. A file whose guesses fail stays correct at sequential speed.
3. **Errors** carry global positions (the line prefix sum); the error a
   caller sees is the first in file order, as a sequential read gives.

Ordered vs unordered: a program needing rows in order keeps each
chunk's result in its slot and walks the slots after verification
(memory: all results); an aggregation reduces per chunk and combines
(memory: one chunk's rows per task). The header is chunk 0's first
row; `split` returns it so each chunk can `bind[T]` it. stdin and
sockets are not seekable: `split` refuses a non-regular file.
`parts` is clamped to at most 256 and at least 1 MiB per chunk, and at
most twice the cores' count of chunk readers are open at once (the
rest wait): each open reader is a task and a File descriptor, and the
default descriptor limit is 1024.

The showcase is `with Domain() as d:` with one `spawn ... inside d` per
chunk, each child returning its chunk's typed result or its
`CsvError | IoError`, awaited in file order (C6 writes it as
`examples/csv_parallel.velo`). `parallel for` fits only an error-free
aggregate: its body must be synchronous, refuses `fail` and a postfix
`!`, and yields an `Array` of scalars (parallel-for.md).

## 9. Security and denial of service (docs/dos-census.md rules)

| Attack | Bound / answer |
|---|---|
| an endless or huge record (an unterminated quote over a 10 GB file) | `max_record_bytes` 16 MiB, a `CsvError` naming where it opened |
| millions of tiny fields in one record | `max_fields` 65536 |
| a huge header of chosen names (hash flooding the binding dict) | `max_fields`, and `Dict` takes the process hash level (#1942) |
| invalid UTF-8 | checked by default (C1) |
| a whole-text `parse`/`decode` of a client's body | linear (C1 measures the factor); a server bounds the BODY (`max_body_bytes`), as for json |
| sniff on a huge sample | cut to 64 KiB |
| a `split` into many parts | at most 256 parts, 1 MiB each, 2 x cores open at once |
| CSV (formula) injection: a cell starting `=`, `+`, `-`, `@`, tab or CR, opened in a spreadsheet | `guard_formulas=True` on the writer prefixes such a cell with `'` (OWASP's advice); off by default because it changes data (DEC-CSV-8) |

C1 adds the census rows (the reader, the writer) to docs/dos-census.md
and hardening.md 1.3, each with its probe pinned.

## 10. Slices

Each: both backends, codegen-parity cases (`tests/lang_cases/codegen/`),
`--why-not-native` clean, parity-asan on the new shapes, NEWS, docs/api
by prep, new tests in the nightly set at birth behind a `nightly-csv`
row whose globs are `src/velo/lang/stdlib/csv.velo`, its native C and
its own test files (regression pins excepted). Windows: lang cases open
RELATIVE paths.

- **C0** this document, landed (docs tier) after the rulings.
- **C1 core** (`csv.velo`), BUILT: `Dialect`, the presets,
  `check_dialect`, `Quoting`, `CsvError`; `CsvReader` over a text, a
  File and fed chunks, `rows`, `parse`, `dict_rows`; `CsvWriter`,
  `format_row`; the bounds, the BOM, `honor_sep`, `comment_char`, the
  UTF-8 check, the writer's `bom` and `guard_formulas` (every DEFAULT
  behaviour and every knob the structs already name, so later slices only
  add options); `176_csv_core.velo` + `test_lang_codegen_csv` (nightly,
  `nightly-csv`), an rss row for the `next` loop (4 MB, native); the
  `docs/lang/csv.md` page; census row F17 and hardening 1.3. The `rows`
  generator's lack of rewind is gitea #2046's, documented, not pinned.
- **C1b the oracle harness** (below), BUILT: `tools/csv_oracle.*` with its
  selftest (a tooling slice, run once on the Mac), and the csv-spectrum
  census (DEC-CSV-1 (a)), both nightly. A departure with no error on
  either side (the third above: escapes after a closing quote under
  `strict=False`) cannot be told from a bug by the oracle, so no
  generated dialect combines `strict=False` with an escape char.
- **C2 typed**, BUILT (`typecheck_derive_csv.c` on the D0 seam, bit 13):
  `@derive[csv]`, `bind`, `from_csv`, `decode_rows`, `decode`,
  `to_csv`, `header`, `encode`, header normalisation, `decimal_char`;
  the json derive's typecheck and codegen-parity row shapes; an rss row
  for `decode_rows`; defaulted fields through the seam's default tasks
  (D0 and T2 are on master). After C1+C2 the common need is met.
- **C3a sources and sinks**, BUILT: `http.response_csv` and the
  streamed response; a socket and a subprocess's stdout through a fed
  reader whose loop reads them; the big file under 64 MiB of peak growth
  (VmHWM reset through `/proc/self/clear_refs`, Linux): 1 GiB natively,
  96 MiB on the VM (a Debug VM reads about 0.2 MB/s), nightly.
- **C3b `socket_reader`**, BUILT after gitea #2074 and #2080: a
  `SocketReader` (R245, DEC-CSV-27 (c)) whose `next` parks; it feeds a
  fed `CsvReader` (`_step`, the scan, is the one scanner every source
  shares) and `CsvReader.next` never parks, so a File or text loop keeps
  its speed (a parking `next` on every reader made each native call a
  hidden child task: 0.60 s against 0.25 s for 600000 rows). The loop over
  a SocketReader's `next` is a rewind scope (escape_carry.c carries a
  confined method's `str` fields when it parks, outer-mutation-rewind-
  design.md 7.7; 7.11 for a `mut` parameter). The generator doors take a
  `CsvReader` only, so a SocketReader in one is a type error;
  `csv.bind[T]` and `T.from_csv` over a SocketReader are their own
  derived doors (`csvbindsock`, `csvfromsock`). A record past 64 KiB
  reads on until twice its bytes, a piece holding a line end, or the end
  (a request/reply peer waits on its answer, so a whole record never
  waits for more), so a long field is linear (not under UTF-16, where
  any line end returns: a copy per piece). A record ended by a bare CR
  at the buffer's end is answered once the next byte comes (a CR may
  start a CRLF). A read's IoError is final, as a CsvError is (a retry
  would parse past the lost bytes). `encoding=`/`errors=` as on every
  door. rss rows
  on both backends for every streaming `next` loop at 256000 rows or
  more: File (`csv_next_rss_bounded`, `csv_encoding_rss_bounded`), typed
  (`csv_derive_rss_bounded`), fed (`csv_socket_feed_rss_bounded`,
  `csv_encoding_fed_rss_bounded`, `csv_big_file`), pull
  (`csv_socket_pull_rss_bounded`), socket
  (`csv_socket_reader_rss_bounded`). DEC-CSV-21.
- **C4a `sniff`**, BUILT (R240, section 6; `181_csv_sniff.velo`):
  `sniff`, `Sniffed`, the 64 KiB bound, has_header.
- **C4b `encoding=`, `errors=`**, BUILT (R240, DEC-CSV-24 (a), DEC-CSV-26
  (a); `182_csv_encodings.velo`): the enums, the per-piece decoders
  holding back a cut character, each encoding through every door on both
  backends, malformed input under each `Errors` mode, a 5 MB LATIN1 file
  (File) and a 4.8 MB UTF16 one (fed) in bounded memory.
- **C5** in three: **C5a** the bench rows (`bench/csv/`, section 7; built);
  **C5b** the C scanner behind `@native` and **C5c** the differential
  gate (C5b against C1 and Python on seeded files), landed together,
  BUILT (7.2's as-built note): `test_csvscan`, `csv_engines` (both
  nightly); the escape walk reads `Array[fmt].from_le_bytes` as a fresh
  mint, so the File, fed and socket loops still rewind each row.
- **C6** `split`, `Chunk`, `chunk_reader`, the verified collector, the
  showcase example.
- **C7** SIMD behind the same gate.
- **C8** integrations: `datasets.read_delimited` onto `csv` (it does no
  quoting today), sqlite3/pq import and export examples, CSV <-> JSON
  through derived structs, a numeric CSV into a `Tensor` (F32/F64) by
  column, and #1363 (the dogfood CLI tool, which files every gap).

**The test corpus and oracle.** The ORACLE is Python's `csv` module, run
at test time (nothing vendored): a seeded generator
(`tools/csv_oracle.py`) writes nasty files (quotes, CRLF and lone CR in
and out of quotes, BOMs, ragged rows, `""` runs, empty fields, blank
lines, a final line without its terminator) and both backends' rows
must equal Python's per dialect; with `Dialect.strict` the files Python
reads leniently are expected errors at a named position. Third-party
corpora (checked 2026-12-10): csv-spectrum, 12 small files, whose
`package.json` says BSD-2-Clause while the repo has no LICENSE file
(fetch, never vendor); the W3C CSVW tests (W3C Document License) and
rust-csv's tests (Unlicense/MIT) hold little for a parser. No
conformance suite like XML's exists (DEC-CSV-1).

As built (C1b): `tools/csv_oracle.sh` generates 300 seeds per dialect
(read: excel, skip_initial_space, an escape, an escape without
double_quote, lenient, tsv, `|` with `'`; write: Python's writer in eight
dialects), reads each file from a File, whole and fed in 1-, 3- and
7-byte chunks, and compares on both backends; a departure needs its row
in `tools/csv_oracle_known.tsv` (dialect, the side that stops, its
message, a regex matched at velo's error position, whether the other
side reads exactly one more record) and the rows before the stop equal.
The writer half needs Python 3.12.3 or later; Python 3.9's reader
answers every generated case as 3.14's does.
A reader that skips only one leading space and a writer that leaves CR
unquoted each fail it. `tools/csv_spectrum.sh` (commit d30e80f, SHA-256
pinned): the 11 files with rows match the suite's JSON;
`location_coordinates` has none to compare with (its JSON is one object,
with another phone number than its CSV; its U+FFFD bytes are valid
UTF-8, so nothing is refused).

## 11. Decisions (DEC-CSV-*), ruled

The user ruled 2026-12-10: every DEC-CSV-1..19 **(a)**, as recommended,
and DEC-FMT-COL-1 **(a)** (`col` counts bytes, 1-based, in every format
module). The options are kept for the record.

- **DEC-FMT-COL-1 Column unit.** RULED (a): bytes, 1-based, as the
  compiler's diagnostics and xml (toml and json follow, SMALLFIX6); (b)
  code points everywhere.

- **DEC-CSV-1 Corpus.** RULED (a). (a) The Python oracle + generated files, and
  csv-spectrum fetched checksum-pinned by a nightly census, xml's
  DEC-XML-18 shape (recommended); (b) vendor csv-spectrum's 12 files
  (no licence text exists to ship beside them); (c) the oracle only.
- **DEC-CSV-2 Dialect.** RULED (a). (a) A struct with defaults + presets as
  zero-argument tasks `csv.excel()` (recommended: runs on both backends
  today, reads like Python's `csv.excel`); (b) loose keywords
  (`delimiter=`, `quote_char=`) on every entry point instead; (c) both,
  as Python does.
- **DEC-CSV-3 `sep=` and comments.** RULED (a). (a) `honor_sep=True`,
  `comment_char` off by default (recommended: `sep=` is Excel's own); (b) both
  off.
- **DEC-CSV-4 Reader strictness.** RULED (a). (a) `Dialect.strict=True`: text
  after a closing quote is an error (recommended: almost always a broken file);
  (b) Python's lenient reading (`"ab"c` reads `abc`) by default.
- **DEC-CSV-5 Error shape.** RULED (a). (a) `CsvError(msg file line col record
  column_name)`, TomlError's first four fields, `col` in bytes as xml
  (recommended; the unit is DEC-FMT-COL-1's); (b) TomlError's exact five (`key`
  = `"record 11, column amount"` as text).
- **DEC-CSV-6 Reader shape.** RULED (a). (a) one pull `CsvReader`, `next ->
  List[str] | None` + `is_done()`, generators `rows`/`dict_rows`/
  `decode_rows` as sugar (recommended; its cost: on a fed reader a loop
  that tests only for None stops early); (b) xml's sum `Next = Row |
  NeedInput | EndOfInput` (a `Row` struct per row, one shape for both
  modules); (c) generators only; (d) a channel of rows from a reader
  task.
- **DEC-CSV-7 Derive `strict`, ragged rows.** RULED (a). (a) untyped rows as
  they are; the derive's and `dict_rows`' `strict` False by default (json's
  R117): unknown columns ignored, a short row padded, extra cells ignored; True
  refuses all three (recommended: CSV exports carry extra columns far more often
  than settings files carry typos); (b) True by default (toml's choice); (c) a
  ragged row always an error.
- **DEC-CSV-8 Writer defaults.** RULED (a). (a) MINIMAL, CRLF (RFC 4180, Excel),
  no BOM, `guard_formulas=False` (recommended); (b) LF by default (Unix tools);
  (c) `guard_formulas=True` by default (safe in a spreadsheet, but silently
  rewrites a `-5` cell).
- **DEC-CSV-9 Derive doors.** RULED (a). (a) the shared four with CSV's list
  shapes (`decode[T](text) -> List[T]`, `encode(xs: List[T])`) plus
  `bind[T]`, `Columns`, `header[T]`, `decode_rows[T]` (recommended: a
  CSV text is a list of rows, and the header plan stands where json's
  tree is); (b) the shared four only, over `List[List[str]]`.
- **DEC-CSV-10 Field mapping.** RULED (a). (a) an exact name, else the
  normalised match (3.4); flat fields only; sums refused; renaming waits for the
  shared field decorator (recommended); (b) exact names only (TOML's choice;
  most CSV headers would then need a rename that does not exist).
- **DEC-CSV-11 Engine.** RULED (a). (a) velo-written first and kept as the
  reference, then a C scanner in `velo_lang_rt` behind `@native` with a
  differential gate, then SIMD (recommended: the speed claim needs C,
  unlike xml's DEC-XML-10, which kept velo for 0.1.5; the cost is two
  engines and a gate); (b) velo only in 0.1.5, C later.
- **DEC-CSV-12 Bool cells.** RULED (a). (a) `true`/`false` any case and `1`/`0`
  in, `true`/`false` out (recommended); (b) also `yes`/`no`; (c) `True`/`False`
  only.
- **DEC-CSV-13 Float text.** RULED (a). (a) `str(f)` plus `.0` when it has none
  (`3.0`), so a float column stays a float column (recommended); (b)
  `str(f)` as velo prints it (`3`).
- **DEC-CSV-14 Bounds.** RULED (a). (a) 16 MiB per record and 65536 fields
  (recommended); (b) the record bound only.
- **DEC-CSV-15 Encodings.** RULED (a). (a) UTF-8 checked (C1), then `errors=`
  and `encoding=` latin1/cp1252/utf-16 (C4) (recommended); (b) UTF-8 only in
  0.1.5.
- **DEC-CSV-16 Parallel.** RULED (a). (a) the speculative split verified at
  every boundary, re-parsed sequentially on a mismatch (recommended: exact rows
  always, fast on ordinary files); (b) parse each chunk in both quote states and
  pick (simdcsv's research: no re-parse, twice the work); (c) no parallel parse
  in 0.1.5.
- **DEC-CSV-17 Empty cells and None.** RULED (a). (a) 3.4's rule: an empty cell
  is `""` for every `str` and `str | None` field (a default or None only for a
  missing column), None or the default for other types; a `str | None` field's
  None writes `""` and reads back `""` (documented) (recommended: simple, the
  common reading); (b) PostgreSQL's rule: an UNQUOTED empty cell is None, a
  quoted `""` an empty string, and the writer quotes an empty string (exact
  round trip; the reader must keep a quoted bit per field, so `from_csv` takes a
  row type richer than `List[str]`; Python 3.12's
  `QUOTE_STRINGS`/`QUOTE_NOTNULL` are the writer half of this); (c) an empty
  cell is None for every optional (Python users' reading, loses `""`).
- **DEC-CSV-18 Decimal comma.** RULED (a). (a) `Dialect.decimal_char` (`.` by
  default), used by typed float cells both ways (recommended: `;`
  exports from European Excel write `12,50`); (b) out of scope: such
  files read floats as `str` fields.
- **DEC-CSV-19 File errors.** RULED (a). (a) keep `IoError` apart: `! CsvError |
  IoError` (recommended: a caller matches the `IoError` code, as with
  `datasets`); (b) fold it into `CsvError` as TOML's DEC-TOML-7 does
  (one error to match, the code lost).
- **DEC-CSV-20 Socket reader.** RULED (b) (2026-12-10, raised in C3; its
  parking `next` on `CsvReader` superseded by DEC-CSV-27 (c)):
  `csv.socket_reader(s)` with a parking `CsvReader.next`, rather than (a)
  a fed-reader recipe only or (c) a separate socket reader type. Its cost
  is DEC-CSV-21's.
- **DEC-CSV-21 Order of C3.** RULED (a) (2026-12-10). A `next` that may
  park makes EVERY `next` loop (File, fed, typed) no rewind scope until
  gitea #2074 (96 MB of rows natively peaked at 2.4 GB). (a) split: C3a
  without `socket_reader` (all bounded, `next` does not park), then
  #2074, then C3b `socket_reader` once every loop is proven still bounded
  (RULED); (b3) hold C3 until #2074; (b2) land the parking `next` with
  today's ceilings; (b1) a public non-parking `next` twin.
- **DEC-CSV-22 BOM column.** RULED (a) (2026-12-10): `col` does not count
  a skipped BOM on line 1 (as C1 does); (b) it counts the BOM's 3 bytes.
- **DEC-CSV-23 Sniff.** RULED (a) (2026-12-10): `csv.sniff(sample, *,
  delimiters=",;\t|") -> Sniffed(dialect, has_header) ! CsvError`, the
  sample cut to 64 KiB and its last complete record, each delimiter x
  quote char scored with the real reader (the most records with one
  consistent field count above 1 wins, ties by the delimiters' order), no
  consistent candidate a `CsvError` and never a guess, `has_header`
  Python's heuristic; (b) Python's regex and frequency guesses.
- **DEC-CSV-24 Encodings.** RULED (a) (2026-12-10): enums `csv.Encoding`
  (`UTF8`, `LATIN1`, `CP1252`, `UTF16` by BOM) and `csv.Errors`
  (`STRICT`, `REPLACE`, `BYTES`) as the keywords `encoding=` / `errors=`
  of the reader doors; velo decoders per buffer holding back a cut
  character, a native one only if C5's bench asks; (b) strings
  (`encoding="latin-1"`) as Python spells them.
- **DEC-CSV-25 Sniff's quote char.** RULED (a) (2026-12-10): the quote
  char is found first, by where quotes sit (Python's heuristic), then the
  delimiters are scored with it, so a quote char that joins lines is not
  outvoted by one that reads more records; (b) score every delimiter x
  quote char pair by records (C4a as first built).
- **DEC-CSV-26 `errors=BYTES` with another encoding.** RULED (a)
  (2026-12-10): `BYTES` means "no check of UTF-8", so with any encoding
  but `UTF8` it is a misuse and the reader door FAULTS; (b) it acts as
  `REPLACE`.
- **DEC-CSV-27 Where the Socket reader parks.** RULED (c) (2026-12-11):
  a separate type, `csv.SocketReader` (R245), with its own parking `next`
  and the typed doors it needs (`csv.bind[T]`, `T.from_csv`), sharing the
  scanner with `CsvReader`, whose `next` stays non-parking; (a) one
  `CsvReader` whose `next` may park (C3b as first built: every native
  `next` call became a hidden child task, a 600000-row File loop 0.60 s
  against 0.25 s); (b) a fast path in the C backend for a parking call
  whose taken path does not park (filed as its own issue).
