<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `csv` module: delimited text in and out

`csv` (gitea #1348, slice C1 of [docs/csv-design.md](../csv-design.md))
reads and writes CSV and the files that call themselves CSV: RFC 4180,
Excel's exports (a BOM, CRLF, a `sep=;` first line), TSV, pipe-separated
dumps. It is ordinary velo in the stdlib
(`src/velo/lang/stdlib/csv.velo`), RUNTIME code an app links; it lowers
natively, boxes nothing, and reads the same rows on both backends (and,
for the default dialect, the same rows as Python's `csv`). Rows
are `List[str]`, or a struct per row through `@derive[csv]` (C2, below).

```velo
import csv

task main() -> None ! csv.CsvError:
    """Every row of a small text."""
    for row in csv.parse("name,qty\r\n\"Smith, J\",3\n") !:
        print(row)
```

prints `["name", "qty"]` and `["Smith, J", "3"]`.

## Reading

`csv.reader(text)` is a pull cursor over a whole text,
`csv.file_reader(f)` over a `File` (stdin included: `file_reader(stdin())`)
read in 64 KiB pieces, and `csv.feed_reader()` over chunks the program
passes to `feed` (then `finish`). `next()` answers the next row or `None`.

**A big file is read with the pull loop**, which gives each row's memory
back as it goes (an 81 MB file reads in about 8 MB natively):

```velo
import csv

task main() -> int ! csv.CsvError | IoError:
    """Count the rows of data.csv."""
    mut n: int = 0
    with open("data.csv") ! as f:
        mut r: csv.CsvReader = csv.file_reader(f, file="data.csv")
        while True:
            row: List[str] | None = r.next() !
            if row is None:
                break
            n += 1
    return n
```

**A socket or a subprocess's stdout** is read by `csv.socket_reader(s)`
(the same keywords; `s` stays the caller's to close). It answers a
`csv.SocketReader`, whose `next` parks until its row has come (a
`CsvReader`'s `next` never parks), and streams in bounded memory as the
File loop does. Its `line()`, `record()` and `is_done()` are a
CsvReader's; `csv.bind[T](r)` and `T.from_csv(row, cols, r)` take it for
typed rows; an error, an IoError included, is final. `next` has no
timeout: a peer that sends nothing parks it until the peer closes. A
record ended by a bare CR is answered when the next byte comes (the CR
may start a CRLF), so a peer that ends its records in a lone CR and then
waits gets its row only once it sends more:

```velo
    mut r: csv.SocketReader = csv.socket_reader(s, file="net.csv")  # or p.stdout
    while True:
        row: List[str] | None = r.next() !
        if row is None:
            break
        n += 1
```

A fed reader whose loop (or a task `pull(mut r, s)` it calls) does the
`sock_read` and `feed` itself streams the same way; `feed_reader()` is for
input that comes some other way.

`for row in csv.rows(r) !:` reads the same rows, but until gitea #2046
every row a generator loop is given stays alive to the loop's end, so it
is for small inputs; `rows`, `dict_rows` and `decode_rows` take a
`CsvReader`, not a SocketReader (a generator cannot park).
`csv.parse(text)` collects a whole text's rows.
`csv.dict_rows(r)` reads the first row as the column names and yields
each later row as a `Dict[str, str]` (blank rows skipped; a short row's
missing cells read as `""` and extra cells are ignored, unless
`strict=True`, which makes either an error).

On a fed reader `None` also means "the input ends inside a record":
`is_done()` tells the two apart. `line()` is the physical line where the
last row started, `record()` how many records were read.

What is read:

- a field quoted with `"` may hold the delimiter, line ends and `""` (one
  quote); a quote inside an unquoted field (`5'11"`) is literal;
- a record ends at CRLF, LF or a lone CR; a final line needs no
  terminator; a blank line is the row `[]`;
- a UTF-8 byte order mark is skipped, and Excel's first line `sep=;` sets
  the delimiter (`honor_sep=False` reads it as a row);
- text after a closing quote (`"ab"c`) is an error; `Dialect(strict=False)`
  reads it as Python does (`abc`), but an unterminated quote stays an
  error (docs/csv-design.md section 2 lists where the reader departs
  from Python's);
- invalid UTF-8 is an error at its byte.

### Encodings

The input is UTF-8 unless a reader door (`reader`, `file_reader`,
`feed_reader`) is told otherwise:

```velo
mut r: csv.CsvReader = csv.file_reader(f, encoding=csv.Encoding.CP1252)
```

`encoding=` is `csv.Encoding.UTF8` (the default), `LATIN1` (ISO 8859-1),
`CP1252` (Windows-1252) or `UTF16`, whose byte order its BOM gives
(little-endian without one). The reader decodes each piece it reads to
UTF-8 before it splits records, holding back a character the piece cuts
short, so rows are UTF-8 `str`s and a `CsvError`'s `col` counts the
decoded bytes (a BOM is not a column). `errors=` says what input the
encoding cannot decode becomes: `csv.Errors.STRICT` (the default) a
`CsvError` at its place, such as `byte 0x81 is not CP1252` or `invalid
UTF-16: an odd byte ends the input`; `REPLACE` a U+FFFD (for UTF-8, one per
invalid sequence as Python counts them); `BYTES` nothing at all, UTF-8's
check skipped and the bytes passed on, the fastest way to read a file
that is known good. `BYTES` with an encoding other than `UTF8` FAULTS:
there is no check to skip. `LATIN1` decodes every byte. A text given to
`csv.reader` with an encoding holds the file's raw bytes, as `read`
returns them.

## Dialects

A `csv.Dialect` names the format, in Python's words: `delimiter`,
`quote_char`, `escape_char`, `double_quote`, `quoting`, `line_terminator`
(the writer's; the reader takes any), `skip_initial_space`, `strict`,
`comment_char` (a line starting with it is skipped) and `decimal_char`
(for typed float cells, both ways). The presets are `csv.excel()` (the
defaults), `csv.excel_tab()`, `csv.unix()` (LF, every field quoted) and
`csv.tsv()` (tabs, no quoting, `\` escapes the next byte):

```velo
rows = csv.parse(text, dialect=csv.Dialect(delimiter=";")) !
```

Each character is one byte. `csv.check_dialect(d)` answers why a dialect
cannot work (empty or multi-byte characters, one character in two roles,
CR or LF as a character, `quoting=ALL` without a quote); a reader or
writer given such a dialect FAULTS.

### Sniffing a dialect

`csv.sniff(sample)` finds the dialect of a file you have not seen, from
its start, and guesses whether its first row is a header:

```velo
text: str = read(f)
s: csv.Sniffed = csv.sniff(text) !
mut r: csv.CsvReader = csv.reader(text, dialect=s.dialect)
```

It reads at most the sample's first 64 KiB. The quote char comes first,
by where quotes sit (Python's rule): of `"` and `'`, the one that wraps
more fields, opening one at a line start or after a delimiter (one
space between allowed) and closing it right before a delimiter, a line
end or the sample's end; `"` when neither wraps more. Then each
delimiter of `delimiters` (`",;\t|"` by default) reads the sample with
that quote char, and the reading with the most records that all have
the same number of fields, more than one, wins; a tie goes to the
earlier delimiter, and a reading the reader rejects (a quote left open,
say) does not count. A last record without its line end (a final CR
counts as one) is left out (the sample may cut it) unless it is the
only record, so a short sample such as `"1,2\n3,4"` reads as its first
line alone. An Excel `sep=X` first
line makes X the only delimiter tried, and an X no dialect can use is
the reader's `sep=` error. When no reading fits, `sniff` fails with a
`CsvError` rather than guessing. An empty `delimiters`, or one holding
CR, LF or a character that is not one ASCII byte, FAULTS: that is a
mistake in the program, not in the sample.

`has_header` is Python's `Sniffer.has_header` guess: the first row is a
header when its cells differ from the columns below it (numbers under a
name, or other lengths), judged on the first non-blank record and the
21 records after it, blank ones counted as in Python. With one record
there is nothing to compare, and the guess is a header. Only the
delimiter and the quote char are sniffed.

## Typed rows: `@derive[csv]`

A struct with `@derive[csv]` is a row: each field is one cell, an `int`,
`float`, `bool`, `str`, `char`, an enum that itself derives `csv`, or one
of them `| None` (CSV is flat: a struct, list or sum field is a compile
error naming it).

```velo
import csv

@derive[csv]
struct Order:
    """One order line."""
    id: int
    customer: str
    amount: float
    paid: bool = False          # a missing column takes the default
    note: str | None = None     # ... or None


task main() -> None ! csv.CsvError:
    """Sum the amounts."""
    orders: List[Order] = csv.decode[Order]("ID,Customer,amount\n1,ann,2.5\n") !
    mut total: float = 0.0
    for o in orders:
        total += o.amount
    print(total)
    print(csv.encode(orders), end="")     # the header, then each row
```

The header binds each field to a column ONCE: an exact name wins,
otherwise both are compared normalised (ASCII letters lowercased, each
run of other ASCII bytes but digits one `_`, none at the ends: `Order ID`
matches `order_id`). A field with no column is its default or None; a
required field (neither) with no column, and two columns that would fill
one field (a name twice or, with no exact name, two that normalise
alike), are errors at the header's line. A struct with no fields writes
blank lines, which read back as no rows.
`header=False` reads no header: the columns are the fields in order.

The doors: `csv.decode[T](text, dialect=, file=, header=, strict=)` is a
`List[T]`; `csv.decode_rows[T](r, header=, strict=)` yields each row of a
reader (a generator: small inputs until gitea #2046); `csv.encode(xs,
dialect=, header=True)` writes a `List[T]` (`csv.encode[T](xs)` names T,
for an empty literal); `x.to_csv(dialect=)` is one value's cells and
`csv.header[T]()` the header row, for a `CsvWriter`. **A big file is
read with the pull loop**, binding the header once:

```velo
with open("orders.csv") ! as f:
    mut r: csv.CsvReader = csv.file_reader(f, file="orders.csv")
    cols: csv.Columns = csv.bind[Order](r) !
    while True:
        row: List[str] | None = r.next() !
        if row is None:
            break
        o: Order = Order.from_csv(row, cols, r) !
        total += o.amount
```

Passing the reader places a bad cell: `orders.csv:12:9: record 11,
column amount: expected a number, got "12x"` (without it the line and
column are 0). A bad cell is always an error. An EMPTY cell is `""` for a
`str` or `str | None` field; for another type it is None for `T | None`,
the default for a defaulted field, and an error otherwise. Cells read an
`int` as `int(s)` does, a `float` as `float(s)` (with the dialect's
`decimal_char` as the point: `Dialect(delimiter=";", decimal_char=",")`
reads `12,5`), a `bool` from `true` / `false` in any case or `1` / `0`,
an enum from its member's name (a str enum's string). Writing, a float is
`str(f)` with `.0` added when it has no point (`3.0`, so the column stays
a float column), a bool `true` / `false`, None `""`. `x.to_csv()` writes
`.` as the point; `x.to_csv(dialect=d)` and `csv.encode(xs, dialect=d)`
write `d`'s `decimal_char`. A protocol over derived rows declares
`def to_csv(self, dialect: csv.Dialect) -> List[str]` and passes the
dialect: a slot without the parameter does not match the derived method.

`strict` (False by default, as json's): unknown columns are ignored, a
short row's missing cells read as empty and extra cells are ignored;
`strict=True` makes an unknown column and a row of another width errors.

## Errors and bounds

Every problem in the input is a `csv.CsvError(msg, file, line, col,
record, column_name)`: `line` is 1-based and physical, `col` 1-based in
BYTES (as the compiler's diagnostics count), `record` the record number
with the header. `str(e)` is
`data.csv:12:9: record 11, column amount: ...`. An error is final: `next`
answers it again.

A record longer than `max_record_bytes` (16 MiB,
`csv.default_max_record_bytes`) or with more than `max_fields` fields
(65536) is an error, reported once that much is buffered, so an endless
quoted field costs 16 MiB, never the machine. A fed reader joins each
chunk to the unread part, so feed large chunks: a long record fed in
small ones costs time quadratic in its length. A whole-text `parse` costs
up to about 70 times the text natively (a row per two bytes of `a\n`);
a server bounds the body it parses (`http.max_body_bytes`), as for json.

## Writing

```velo
import csv

task main() -> None ! IoError:
    """Write two rows to out.csv."""
    with open("out.csv", "w") ! as f:
        mut w: csv.CsvWriter = csv.writer(f)
        w.write_row(["name", "note"])
        w.write_row(["Smith, J", "said \"hi\""])
        w.close() !
```

writes `name,note` and `"Smith, J","said ""hi"""`, CRLF-terminated.
`csv.format_row(fields)` gives one row as text. `quoting=MINIMAL` (the
default) quotes only a field that needs it, as Python's writer does
(velo also quotes a leading space under `skip_initial_space` and a
leading `comment_char`, which Python's would leave bare and its reader
misread); `ALL` quotes every field; `NONE` escapes with `escape_char` and
FAULTS on a field it cannot write. `close()` answers a write that failed
(`fs.sync`). `bom=True` writes the BOM Excel needs to read UTF-8;
`guard_formulas=True` puts a `'` before a cell starting with `=`, `+`,
`-`, `@`, a tab or a CR, so a spreadsheet does not run it (it changes the
data, so it is off by default).

`http.response_csv(status, body)` answers a CSV text as a `Response`
(`Content-Type: text/csv; charset=utf-8`). Rows made while the response
is written go through `http.response_source` with a `ChunkSource` whose
`next_chunk` formats the next rows (`csv.format_row`) and answers `""`
after the last.
