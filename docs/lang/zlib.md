<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The `zlib` module: DEFLATE in bounded memory

`zlib` (gitea #2091, slice Z1 of [docs/zlib-design.md](../zlib-design.md))
compresses and decompresses DEFLATE (RFC 1951) in its three framings: zlib
(RFC 1950), gzip (RFC 1952) and raw. The codec is a vendored zlib 1.4
(`src/velo/lib/zlib/`, every symbol renamed `velo_z_*`), reached through
builtin-registry `@native` rows, so both backends run the same C and write
the same bytes on every platform: a gzip header carries mtime 0 and OS
byte 255, as Python's `gzip` writes it. The module is RUNTIME code an app
links; an app that never compresses carries no zlib code.

```velo
import zlib

task main() -> None ! zlib.ZlibError:
    """A round trip."""
    packed: bytes = zlib.compress(b"hello hello hello hello hello\n")
    print(packed.hex())
    print(zlib.decompress(packed) !)
```

prints `789ccb48cdc9c957c8c04e720100adff0aef`, the bytes Python's
`zlib.compress` makes, and then `b"hello hello hello hello hello\x0a"`.

## One-shots and checksums

| Task | Answers |
|---|---|
| `compress(data, *, level=6, format=Format.ZLIB)` | `data` as one stream; `level` -1..9 |
| `decompress(data, *, format=Format.AUTO, max_output=64 MiB)` | the stream decoded (every member of a gzip one), or a `ZlibError`; `max_output=0` lifts the cap |
| `crc32(data, start=0)`, `adler32(data, start=1)` | the checksum, continued from `start` |

`Format` is `ZLIB`, `GZIP`, `RAW` or `AUTO` (decoding only: zlib or gzip
by the header).

## Streams

`zlib.deflater(*, level, format, window_bits=15, mem_level=8)` makes a
`Deflater`: `feed(chunk)` answers the compressed bytes ready so far,
`flush()` everything fed so far in a form the reader can decode now, and
`finish()` the rest and the trailer.

`zlib.inflater(*, format=Format.AUTO, window_bits=15, max_output=0,
max_ratio=0, multi_member=True)` makes an `Inflater`, a pull decoder:
`feed(chunk)` hands it input, `next()` answers at most `zlib.slice_bytes`
(64 KiB) of output, and `b""` when there is none now (more input is
needed, or `is_done()`). `finish()` says no more input comes.

```velo
mut z: zlib.Inflater = zlib.inflater(max_output=1 << 30)
z.feed(piece)
while True:
    out: bytes = z.next() !
    if len(out) == 0:
        break
    use(out)
```

Each slice is fresh, and no `Inflater` method keeps one, so the loop gives
each slice's memory back: 1 GiB of output costs about one slice of memory
on both backends. `unused()` answers the input after the stream's end (a
zlib or raw stream, or gzip with `multi_member=False`).

## Bounds and errors

A decompression bomb costs at most one slice per `next`. `max_output`
bounds a stream's total (`err_too_large`), `max_ratio` its output over its
input once the output passes 1 MiB (`err_ratio`). Input zlib cannot decode
is a `ZlibError` (`msg`, `code`, `offset`: the compressed bytes taken),
with `code` one of `err_data`, `err_truncated`, `err_checksum`,
`err_header`, `err_too_large`, `err_ratio`, `err_trailing` (bytes other
than zeros after the last gzip member). An error is final: a later `next`
answers it again.

Program mistakes FAULT: a parameter out of range, `AUTO` on a deflater,
`feed` after `finish`, a deflater step after its `finish`, and a stream
used after it was copied. A stream's state lives in an `Array[U8]` it owns
and zlib keeps pointers into it, so a started stream cannot move: a
`.deepcopy()`, a spawn argument or a channel send of one faults at the
copy's next call ("a zlib stream cannot be copied or sent to another
task; create it in the task that uses it"). A shallow `.copy()` would
give two structs over one state, so `Deflater` and `Inflater` are
`@nocopy`: `.copy()` of one is a compile error, and so is `.copy()` of
anything that holds one (a gzip reader or writer, your own struct with a
stream field, a sum or protocol a stream belongs to), through a generic
too ("Deflater is @nocopy: its state cannot be shared by two values, so it
has no .copy() -- make another").

## The `gzip` module: streams over a File or a Socket

`gzip` (slice Z2) reads and writes gzip streams over `zlib`, in bounded
memory. `gzip.file_reader(f, *, max_output=0, max_ratio=0)` and
`gzip.socket_reader(s, *, io_timeout=None, max_output=0, max_ratio=0)`
make a `GzipReader` (every member of the stream, zero padding skipped):
`next()` answers at most 64 KiB as a raw `str` (not checked as UTF-8: a
slice may end inside a character), `next_bytes()` the same as `bytes`,
`readline(max_bytes=gzip.default_max_line_bytes)` a line with its `"\n"`
(a line longer than `max_bytes`, 1 MiB by default, comes in pieces), and
each answers `""` at the end. A socket reader parks until bytes come,
`io_timeout` (ms) bounding each read. Input that ends inside a member is
`err_truncated`; a `ZlibError` or `IoError` is final.

```velo
with open("big.csv.gz") ! as f:
    mut g: gzip.GzipReader = gzip.file_reader(f)
    mut r: csv.CsvReader = csv.feed_reader()
    while True:
        piece: str = g.next() !
        if len(piece) == 0:
            r.finish()
        else:
            r.feed(piece)
        while True:
            row: List[str] | None = r.next() !
            if row is None:
                break
            use(row)
        if len(piece) == 0:
            break
```

The loop gives each slice back: a 1 GiB `.csv.gz` reads in a few MiB of
memory natively. `gzip.writer(f, *, level=6, name="")` and
`gzip.socket_writer(s, *, level=6, io_timeout=None)` make a `GzipWriter`:
`write(s)` and `write_bytes(b)` compress and write what is ready,
`flush()` makes everything so far decodable by a reader now, and `close()`
writes the rest and the trailer (the File or Socket stays open; a second
`close` does nothing; a `write` or `flush` after it FAULTS). An `IoError`
from a writer is final: every later `write`, `flush` and `close` answers it
again. `name` is the member's FNAME, written as its UTF-8 bytes; mtime is
always 0, so the bytes are reproducible.
`gzip.compress(data, *, level=6)` and `gzip.decompress(data, *,
max_output=64 MiB)` are the one-shots; gzip(1), Python's `gzip` and velo
read each other's streams.

## HTTP: compressed responses and request bodies

`http.compress_response(req, r, *, level=6, min_bytes=1024)` (slice Z3a)
answers `r` gzipped, with `Content-Encoding: gzip` and `Vary:
Accept-Encoding`, when the request's `Accept-Encoding` admits gzip
(q-values read: `gzip;q=0` refuses, `*` counts), the content type is
text, JSON, XML, JavaScript, SVG or CSV, the response carries no coding yet
and its body (a `response_stream` one joined) is at least `min_bytes`;
otherwise a copy of `r` unchanged. A pulled body (`response_source`,
`response_source_bytes`) is gzipped as it is pulled and stays chunked:
each piece is flushed, so it reaches the client as soon as the source
answers it (`min_bytes` does not apply; a `text/event-stream` is
gzipped too, which works because each event is flushed). 1xx, 204, 304, 206 and a
`Content-Range` response are never compressed; a
strong ETag becomes weak; a HEAD request gets the headers a GET would.
`http.serve(..., compress=True)` (and `serve_ready`; the TLS servers do not
take it yet) applies it to every handler's response. It is opt-in on
purpose: compressing a response that
reflects what a client sent beside a secret leaks the secret by length
(BREACH).

`http.request_body_decoded(req)` answers a request body with its
`Content-Encoding` (`gzip`, `x-gzip`, `deflate` as zlib or raw, `identity`)
undone, at most `http.max_body_bytes` (1 MiB) decoded: an `HttpError` 413
past it, 400 when the coding is not valid, 415 for any other coding.
`req.body` and `request_body_bytes` stay raw.

`httpclient` (slice Z3b) sends `Accept-Encoding: gzip` with every request
and hands back a `gzip`, `x-gzip` or `deflate` (zlib, else raw) reply
decoded, without its `Content-Encoding` and `Content-Length` headers; the
decoded body counts against `httpclient.max_response_bytes` (16 MiB): a
bomb is `err_too_large` after at most that many bytes, a coding that does
not decode `err_protocol` (deflate is read as zlib, and as raw only after
a bad zlib header; bytes after a deflate stream are ignored, after a gzip
member they are `err_protocol` unless zero padding). A decode holds up to
about 4 times `max_response_bytes` at its peak. An empty body, `identity`, a coding list and a
coding never asked for arrive as sent. Nothing is asked or decoded with
`decompress=False` (every request call and `get`, the session ones too), a
HEAD, a request whose `headers` carry their own `Accept-Encoding` (the
caller reads the coding) or a `Range`. `compress_body=True` (the request
calls) gzips a non-empty body and sends `Content-Encoding: gzip`; many
servers refuse it, and beside a caller's own `Content-Encoding` it is
`err_bad_request`.
