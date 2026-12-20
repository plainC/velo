<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# zlib and gzip: streaming compression in bounded memory (gitea #2091)

## Current state (2026-12-11): Z1-Z3c LANDED, Z4 built; the epic done but Z5

Asked by the user 2026-12-10, started 2026-12-11, for 0.1.5. DEC-ZLIB-1..13
are all ruled (a) (section 11). Naming rows: R242 `zlib`, R243 `gzip`, R244
the `http`/`httpclient` additions. User doc: [lang/zlib.md](lang/zlib.md).

**Z1 (landed):** the vendored zlib, `zlib.velo`, gate `zlib_symbols`. A
registry row flagged `array_in_place` takes an outer `Array` without
refusing a rewind; the state is the private `_st`, and both streams are
`@nocopy` (gitea #2151, section 3). **Z2 (landed, section 5 as built):**
`gzip.velo`; the writer frames the member itself over a RAW deflater; a
`bytes` field carries across a rewind as a `str` one does (escape_carry.c),
so the 1 GiB `.csv.gz` pin grows the peak by about 4 MB natively.
**Z3a (landed, section 6):** `http.compress_response`,
`serve`/`serve_ready(compress=)` (the switch rides `_httpwire.Limits`),
`http.request_body_decoded`, logic in `_httpgzip.velo`.

**Z3b (landing, section 6):** `httpclient` sends `Accept-Encoding: gzip`
and decodes gzip, x-gzip and deflate replies under `max_response_bytes`;
`decompress=False`, `compress_body=True`. The sync-call read-only proof
binds a forwarded call (`velo_ast_bind_call`).

**Z3c (built, section 6 as built):** a PULLED body (`response_source`,
`response_source_bytes`) is gzipped as it is pulled: `_TextGzip` /
`_BytesGzip` wrap the source with a small GZIP `Deflater` (about 36 KiB,
one per open connection), each piece FLUSHED so it reaches the client when
the source answers it (DEC-ZLIB-11); `min_bytes` does not apply. Since
#2156 the connection loop gives each response back with its pass: 2400
keep-alive responses a handler gzips with `compress_response` peak at 3.9
MB natively, 29 MB on the VM, and pass the 48 MB cap natively with #2156
reverted (tests/rss/http_gzip_stream_keepalive.velo). **Z4 (built):** the
fuzz smoke `zlib_fuzz_smoke` (section 10). Next: Z5, only on measurement.

**The design in one paragraph.** Two stdlib modules, ordinary velo on
both backends over one C core: `zlib`, the codec (a streaming `Deflater`
and `Inflater`, one-shots, `crc32`/`adler32`, formats zlib, gzip and raw),
and `gzip`, the stream layer (readers and writers over a `File` or a
`Socket`, gzip multi-member, a line reader, the gzip one-shots). The C is
the real zlib, VENDORED (DEC-ZLIB-1), compiled into `velo_lib` under a
`velo_z_` symbol prefix, reached through module-scoped `@native` rows in
`velo_lang_rt` (no libffi). An `Inflater` is a PULL decoder: `feed(chunk)`
hands it input, `next()` answers at most one 64 KiB slice, so a 1 KiB
bomb that expands to 1 TiB costs one slice of memory at a time. The
stream state lives in an `Array[U8]` the velo struct owns (DEC-ZLIB-3):
no handle table, no finaliser, freed and rewound like any velo value.

**Bounds (section 7).** Per slice: 64 KiB out. Per stream: `max_output`
(a total). Per stream, optionally: `max_ratio` (output over input after
the first MiB). The one-shot `decompress` always has a total cap.
`--profile` moves the defaults once profile P2 lands (DEC-ZLIB-8).

**Slices (section 10).** Z0 this document, Z1 `zlib`, Z2 `gzip`, Z3a the
http server, Z3b `httpclient`, Z3c the pulled body streamed, Z4 the fuzz
smoke and census rows, Z5 (later) speed, only on measurement.

**Next slice reads:** section 11's rulings, then the slice's entry in
section 10, then the sections it names.

## 1. Scope and what other languages offer

**In scope.** DEFLATE (RFC 1951) in its three framings: raw, zlib
(RFC 1950: 2-byte header, Adler-32 trailer) and gzip (RFC 1952: a header
with optional name/comment/extra, CRC-32 and size trailer, members
concatenated). Streaming both ways in bounded memory; one-shots for small
data; files, sockets, subprocess pipes; HTTP `Content-Encoding`;
decompression-bomb bounds.

**Out of scope (v1).** zip archives (a container of members with a central
directory: its own module on top of `zlib`'s raw format, later), tar,
zstd/brotli/xz/bz2 (zstd can take the same shape later: section 9),
preset dictionaries (`deflateSetDictionary`), `Z_FULL_FLUSH`, strategy
tuning, parallel (pigz-style) compression, random access into gzip.

What is borrowed:

| Language | Shape | Taken |
|---|---|---|
| Python `zlib` | `compress`, `decompress(wbits, bufsize)`, `compressobj().compress/flush`, `decompressobj().decompress(data, max_length)` + `unconsumed_tail`, `unused_data`, `eof`; `crc32`, `adler32` | the module name, the one-shots, the checksums, `max_length`'s idea (a bounded output per call) |
| Python `gzip` | `open`, `compress(mtime=)`, `decompress` (multi-member), `GzipFile`, `BadGzipFile` | the module split, multi-member, trailing zeros skipped, OS byte 255 |
| Go `compress/*` | `gzip.NewReader(r)` (multistream by default), `gzip.NewWriter(w)`, `Writer.Flush`; `net/http` asks for gzip and decodes it transparently | readers over a stream, `flush`, the http client's transparent decode |
| Rust `flate2` | `Compress`/`Decompress` (in/out buffers, counters), `GzDecoder` vs `MultiGzDecoder` | the explicit in/out accounting |

Python's `wbits` integers (`-15`, `15`, `31`, `47`) become an enum (R4).

## 2. The library (DEC-ZLIB-1, DEC-ZLIB-2)

| | vendored zlib (ruled) | miniz | system zlib, vendored on Windows | zlib-ng | pure velo |
|---|---|---|---|---|---|
| License | Zlib (permissive, no notice in binaries required; LGPL/GPL-compatible) | MIT | Zlib | Zlib | ours |
| MSVC / MinGW / macOS | compiles unchanged on all three; 1.3 dropped K&R definitions | single file, all three | Linux and macOS have it (macOS SDK `libz`), Windows has none (vcpkg), so two configurations | all three, but a CMake build of its own and per-arch SIMD sources | free |
| Size vendored | 8 of its C files (no `gz*.c`, `infback.c`, `compress.c`, `uncompr.c`): 7k lines of C + headers, 63 KB of code (1.4, measured) | about 10k lines, one file | 0 (plus the fallback) | about 30k lines | about 2k lines of velo |
| Speed (1 core, indicative) | inflate 300-600 MB/s out, deflate level 6 40-80 MB/s | inflate similar, deflate faster at low levels, worse ratio | as zlib (distro build) | 2-4x zlib on deflate, about 2x on inflate | 5-50x slower (the VM worst) |
| Output bytes | identical on every platform (one version) | identical, but not zlib's | differ by zlib version: no golden compressed bytes | identical within a version, not zlib's | identical |
| Security upkeep | ours: re-vendor on a CVE (two real ones since 2018, CVE-2018-25032 deflate, CVE-2022-37434 `inflateGetHeader`) | ours, slower upstream | the distro's on Linux/macOS, ours on Windows | ours | ours |
| Streaming API | `z_stream`, the reference | `tinfl`/`tdefl` + a zlib-like subset | `z_stream` | `z_stream` (compat mode) | ours |

**Ruled: vendored zlib** (main's choice in #2091). One code path
on every platform, golden compressed bytes in tests (a wrong emitter shows
as a changed hex, not only a failed round-trip), the reference
implementation, an API zlib-ng can drop into later (Z5) without a velo
change. libdeflate is fastest but has no streaming API, so it is out.

**The build (DEC-ZLIB-2).**

- Vendor dir `src/velo/lib/zlib/` holding the upstream files unchanged
  plus `VENDOR.txt` (version, upstream URL, the release tarball's SHA-256,
  the file list). zlib 1.4 (current on zlib.net 2026-12-11, tar.gz
  SHA-256 `02dd1597...916ad584`, checked). `LICENSES/Zlib.txt`; a
  `tools/check_spdx.areas` row `src/velo/lib/zlib/ skip` ABOVE `src/velo/lib/ runtime`; LICENSE's
  third-party list gains it. zlib's license asks for no notice in a
  binary, so apps ship nothing new.
- Compiled into `velo_lib` (it uses nothing of velo, as the regex engine
  does not), so an app's link line is unchanged: `libvelo_lib.a` already
  is on it, and an archive member is linked only when referenced, so an
  app that never compresses carries no zlib bytes (Z1 checks with
  `tools/runtime_census.py`).
- **Symbols.** Every zlib external symbol is renamed `velo_z_*` with NO
  change to zlib's files: `velo_zprefix.h` (ours, 143 lines, generated
  from zconf.h's stock `Z_PREFIX` list: `#define Z_PREFIX`, then
  `z_<name>` -> `velo_z_<name>` for each, plus `z_errmsg`, which the
  stock list misses) is force-included into each zlib TU and included by
  `velo/formats/zlib.h` before `zlib.h`. An app that also links the
  system `libz.so` (OpenSSL, libpq, a GI library) then never has two
  `deflate`s, one interposing the other. Gate: `nm` on `libvelo_lib.a`
  shows no unprefixed zlib name. Prototyped 2026-12-11 (section 12).
- Per-source flags: zlib 1.4's 8 files compile with NO warning under
  `-std=c11 -Wall -Wextra -Wmissing-prototypes` (gcc and MinGW), so they
  keep the target's flags (MSVC `/W0` if it complains); excluded from
  clang-tidy, from
  `.clang-format-ignore`, from `comment_hygiene` and `file_size` (a path
  rule each, landed in Z1 with the files). `gz*.c` are not vendored: velo
  does the I/O, so `--file-root`, parking and the DoS bounds apply.
- Velo's own C: `include/velo/formats/zlib.h` + `src/velo/lib/zlibcore.c`
  (velo_lib: the state-in-a-buffer allocator, the step functions over
  in/out spans, the error mapping) and `include/velo/lang/zliblang.h` +
  `src/velo/lang/zliblang.c` (velo_lang_rt, runtime license: the row
  entries emitted C calls) + `native_zlib.c` (the VM's `nat_` wrappers),
  the regex module's split (`regexlang.c` / `native_regex.c`).

## 3. Binding both backends, and where the state lives (DEC-ZLIB-3)

The rows are module-scoped `@native[module="zlib", name=...]`, the
`regex`/`subprocess`/`fs` precedent: the VM calls the C directly, the
emitted C calls the same function, no libffi. Both backends therefore
share every byte of the codec, so parity cannot see a wrong answer they
share: the unit tests pin outputs ABSOLUTELY (golden hex), the
`bytesconv` precedent.

**The registry needs `bytes`.** Today a row takes and answers `str`,
scalars, `Array`, `File`, `Socket` (`VELO_NAT_ARG_*`, `VELO_NAT_RET_*`):
no `bytes`. Z1 added `VELO_NAT_ARG_DECLARED` (each argument typed by the
row's declaration alone: scalars, `str`, `bytes`, an `Array` by its
storage) and `VELO_NAT_RET_BYTES` (a minted `bytes`) on both backends,
pinned by zlib's rows.

**The stream state.** A `z_stream` and zlib's internal state hold
pointers into themselves (the window, the hash chains, the pending
buffer), so the state can never move, and it must be freed exactly once.
Velo has no finaliser. The options:

- (a) **In an `Array[U8]` the velo struct owns (ruled).** zlib takes
  an allocator (`zalloc`/`zfree`); ours bumps through the struct's
  `_state: Array[U8]`, sized at creation by zlib's own formula
  (deflate `(1 << (window_bits + 2)) + (1 << (mem_level + 9)) +
  (1 << (mem_level + 6))`, inflate `1 << window_bits`, each plus the
  header and 16 KiB of slack over zlib's own structs, measured at under
  8 KiB on x86-64, zlib 1.4: 295360 bytes for a deflater at the defaults;
  inflate takes its window lazily, so the array is sized for it up
  front). The memory is velo's: freed with the struct, rewound by a loop
  that made it, under a `Domain(memory=)` budget as
  any array is, never leaked, nothing to close. Two hazards, guarded. A
  DEEP copy of the array (a task crossing deep-copies an `Array`, so does
  `.deepcopy()`) would carry pointers into the original: the buffer's
  header records its own address and every row compares it first, so a
  moved state FAULTS ("a zlib stream cannot be copied or sent to another
  task; create it in the task that uses it"), never undefined behaviour;
  Z1 pins the fault on both backends (a spawn argument, a channel send,
  `.deepcopy()`). A SHALLOW `.copy()` keeps the one array at its address,
  so two structs would drive one stream and interleave its output
  (memory-safe: zlib's pointers still name the one buffer; gitea #2151).
  `Deflater` and `Inflater` are `@nocopy` (DEC-NOCOPY-1 (a1), R248): the
  checker refuses `.copy()` of them and of any struct, sum or protocol
  value that can hold one (gzip's reader and writer inherit it), through
  a generic too. A run-time owner check (the stream's starting struct by
  `id`) was built first and dropped: a copy made in a helper each time a
  loop calls it can be allocated at a dead copy's address and pass it.
- (b) A runtime handle table (`int` ids, the subprocess shape) with
  `close()`: a stream dropped unclosed leaks its 262 KiB, and a table
  needs a bound and a per-task owner.
- (c) A new builtin resource kind closed at the owning task's end (File's
  shape): sound, but a new per-task registration wired into the cancel
  set AND the finalisers (CLAUDE.md), a checker type, both backends: an
  epic of its own for one module.
- (d) Implement DEFLATE in velo (the `hashlib` shape): no C, but 5-50x
  slower, and a second implementation to keep right.
- (a2) As (a), but a moved state is RELOCATED (every internal pointer
  shifted by the move) instead of faulting: legal crossings, at the cost
  of knowing zlib's private struct layout, re-checked at every upgrade.
  A later option if crossing a live stream turns out to matter.

A `Deflater` or `Inflater` used from two tasks at once is a data race,
as any shared `Array` is; (a)'s fault makes the common way of getting
there (sending it) loud.

## 4. The `zlib` module: surface (working names, section 8)

```python
enum Format:                   # DEC-ZLIB-5
    ZLIB = 0                   # RFC 1950
    GZIP = 1                   # RFC 1952
    RAW = 2                    # RFC 1951, no framing
    AUTO = 3                   # decoding only: zlib or gzip, by the header

error struct ZlibError:        # DEC-ZLIB-9
    msg: str                   # "invalid stored block lengths"
    code: int                  # one of the err_* constants
    offset: int                # compressed bytes consumed before the error

const err_data: int = 1        # corrupt stream (zlib's Z_DATA_ERROR)
const err_truncated: int = 2   # input ended inside a stream
const err_checksum: int = 3    # Adler-32 / CRC-32 / ISIZE mismatch
const err_header: int = 4      # not a zlib/gzip header, bad gzip flags
const err_too_large: int = 5   # past max_output
const err_ratio: int = 6       # past max_ratio
const err_trailing: int = 7    # non-zero bytes after the last gzip member

const default_level: int = 6
const slice_bytes: int = 65536                 # the most one next() answers
const default_max_output: int = 67108864       # one-shots; DEC-ZLIB-7

struct Deflater: ...           # opaque; the state of section 3
    def feed(mut self, chunk: bytes) -> bytes
    def flush(mut self) -> bytes       # Z_SYNC_FLUSH: all fed so far decodable
    def finish(mut self) -> bytes      # the end of the stream; FAULTS on reuse
    def total_in(self) -> int
    def total_out(self) -> int

struct Inflater: ...
    def feed(mut self, chunk: bytes) -> None
    def next(mut self) -> bytes ! ZlibError    # <= slice_bytes; b"" = none now
    def finish(mut self) -> None ! ZlibError   # no more input; err_truncated
    def is_done(self) -> bool                  # the stream (last member) ended
    def unused(self) -> bytes                  # input after the end (ZLIB/RAW)
    def total_in(self) -> int
    def total_out(self) -> int

task deflater(*, level: int = default_level, format: Format = Format.ZLIB,
              window_bits: int = 15, mem_level: int = 8) -> Deflater
task inflater(*, format: Format = Format.AUTO, window_bits: int = 15,
              max_output: int = 0, max_ratio: int = 0,
              multi_member: bool = True) -> Inflater

task compress(data: bytes, *, level: int = default_level,
              format: Format = Format.ZLIB) -> bytes
task decompress(data: bytes, *, format: Format = Format.AUTO,
                max_output: int = default_max_output) -> bytes ! ZlibError
task crc32(data: bytes, start: int = 0) -> int
task adler32(data: bytes, start: int = 1) -> int
```

**The asymmetry is the bound (DEC-ZLIB-4).** Compression cannot expand
much: one `feed` answers at most about the chunk plus zlib's pending
buffer (`deflateBound`), so `Deflater.feed` answers its output directly,
as Python's `compress` does. Decompression can expand 1032:1 (DEFLATE's
ceiling) per layer, so `Inflater` separates input from output: `feed`
keeps the chunk (the caller's own memory: what it hands is what is held),
and `next` answers at most `slice_bytes` per call. The loop:

```python
mut z: zlib.Inflater = zlib.inflater(max_output=1 << 30)
while True:
    piece: bytes = sock_read_bytes(s, 65536) !
    if len(piece) == 0:
        z.finish() !               # err_truncated if the stream did not end
        break
    z.feed(piece)
    while True:
        out: bytes = z.next() !
        if len(out) == 0:
            break                  # wants input (or is_done())
        use(out)
```

`b""` from `next` means "nothing now": more input is needed, or the
stream is done (`is_done()`); a non-empty slice is never `b""`, so no
union is needed. This is csv's fed reader (DEC-CSV-6 (a)) with an empty
`bytes` in place of `None`. Each `next` slice is a fresh `bytes`, so the
caller's loop rewinds it per iteration (the reader stores counters and
the state array, never an output), the csv/xml rewind rule.

**Faults vs errors.** Outside-world problems are `ZlibError` (corrupt,
truncated, bad header or checksum, past a bound); program mistakes
FAULT: `feed` after `finish`, a level outside -1..9, `window_bits`
outside 9..15, `mem_level` outside 1..9, `RAW`/`AUTO` misuse (`AUTO` on a
deflater), a copied state (section 3). An error is FINAL: `next` after a
`ZlibError` answers the same error again (xml's and csv's rule).

**Determinism.** One vendored version gives the same bytes on every
platform and both backends. The gzip header is written with mtime 0 and
OS byte 255 ("unknown"), as Python does, instead of zlib's per-platform
OS code (Unix 3, Windows 10), so a `.gz` made on Windows equals one made
on Linux and tests can pin golden hex.

**Multi-member gzip.** `multi_member=True` (the default, gzip(1)'s and
Go's behaviour): at a member's end, input that starts `1f 8b` begins the
next member; trailing zero bytes (tar padding) are skipped, as Python
does; any other trailing byte is `err_trailing` (DEC-ZLIB-10). With
`False`, or for `ZLIB`/`RAW`, the stream ends at its trailer and the rest
is `unused()` (Python's `unused_data`), for a protocol that frames a
compressed block inside other bytes.

## 5. The `gzip` module: streams over File and Socket

```python
struct GzipReader: ...
    def next(mut self) -> str ! ZlibError | IoError  # raw, <= 64 KiB; "" = end
    def next_bytes(mut self) -> bytes ! ZlibError | IoError
    def readline(mut self, max_bytes: int = default_max_line_bytes)
        -> str ! ZlibError | IoError                 # keeps "\n"; "" = end
    def is_done(self) -> bool

task file_reader(f: File, *, max_output: int = 0,
                 max_ratio: int = 0) -> GzipReader
task socket_reader(s: Socket, *, io_timeout: int | None = None,
                   max_output: int = 0, max_ratio: int = 0) -> GzipReader

struct GzipWriter: ...
    def write(mut self, s: str) -> None ! IoError
    def write_bytes(mut self, b: bytes) -> None ! IoError
    def flush(mut self) -> None ! IoError   # sync flush: all so far readable
    def close(mut self) -> None ! IoError   # the trailer; File/Socket stay open;
                                            # a second close does nothing

task writer(f: File, *, level: int = 6, name: str = "") -> GzipWriter
task socket_writer(s: Socket, *, level: int = 6,
                  io_timeout: int | None = None) -> GzipWriter

task compress(data: bytes, *, level: int = 6) -> bytes     # mtime 0, OS 255
task decompress(data: bytes, *, max_output: int = zlib.default_max_output)
    -> bytes ! zlib.ZlibError                               # every member
const default_max_line_bytes: int = 1048576  # as built (Z2); 16 MiB drafted
```

- **The str/bytes pair is R64's** (DEC-ZLIB-6): the stream layer's bare
  name answers `str` holding the raw bytes, as `read(f, n)` and
  `sock_read` do; `_bytes` answers `bytes`, as `sock_read_bytes` and
  `next_chunk_bytes` do. The codec (`zlib`) is binary and stays `bytes`
  only, as Python's is. Raw `str` matters for text pipelines: decoding
  each slice as UTF-8 would fail on a character cut by a slice
  boundary; the consumer (csv's reader, `str.splitlines`) validates.
- **Reading** (as built) is `read(f, 65536).encode()` (parks,
  DEC-FILE-24; `encode` is the same bytes) or `sock_read_bytes(s, 65536,
  timeout=io_timeout)` fed to a `zlib.Inflater` (GZIP, multi-member), and
  a `str` slice is `gzip._raw_text` of `Inflater.next`'s (one copy of at
  most 64 KiB, beside zlib's own work; no row takes zlib's state outside
  `zlib`). The source is a sum, `_FileSrc | _SockSrc`, so one
  `GzipReader` serves both. End of input inside a member is
  `err_truncated`, never a hang: the File's EOF ends it, the socket's
  peer close ends it, and `io_timeout` bounds a silent peer (untimed, as
  every raw socket read is under DEC-PROF-3 (a)); an `IoError` is final,
  as csv's SocketReader's is. `socket_reader` parks inside `next`, the
  shape #2104 made rewind-eligible for csv's C3b. The factories build the
  reader in their own body (`GzipReader(...)`, not a helper's result),
  so the caller's loop carries `r._z._in` as a fresh path field
  (outer-mutation-rewind-design.md 7.6, 7.10) and rewinds.
- **`readline`** answers a line with its `"\n"`, at most `max_bytes`
  (a longer line comes back in pieces, Python's `readline(size)`), so a
  gzip without newlines costs one line, never the box (as built: 1 MiB by
  default, since a line in progress holds about 20 times its bytes
  natively: 16 MiB peaked at 299 MB). It is the log
  reader: `zcat`-and-grep in velo.
- **csv** (its fed-reader recipe, csv-design.md 3.2): a `.csv.gz`
  streams as

  ```python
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

  A `csv.gzip_reader(f)` sugar is NOT proposed: csv would import gzip
  for every user. A later generic `csv.source_reader(src)` over a pull
  protocol (http's `ChunkSource` shape) would cover gzip, sockets and
  pipes at once; it belongs to csv's C8.
- **Writing** goes through `write(f, b)` / `sock_write_bytes`, which park
  (30 s untimed default on a socket, S5). `writer(f)`'s `name=` fills the
  gzip FNAME field (Python's `gzip.open` writes it, `compress` does not);
  mtime is 0 always (reproducible output). `close` does not close the
  File, as `csv.CsvWriter.close` does not.
- **Logs**: a program writing a `.gz` log calls `flush` per batch, so
  `zcat` reads up to the last flush; log rotation that compresses is a
  later `logging` slice on `GzipWriter`. **Subprocesses**: `p.stdout` is
  a Socket, so `socket_reader(p.stdout)` reads a child's gzip output.

## 6. HTTP Content-Encoding, both directions (DEC-ZLIB-11, -12)

**Server responses (Z3a).** Opt-in, never automatic: compressing a
response that reflects attacker input beside a secret, over TLS, leaks
the secret by length (BREACH). The helper and the switch:

- `http.compress_response(req: Request, r: Response, *, level: int = 6,
  min_bytes: int = 1024) -> Response`: when `Accept-Encoding` admits
  gzip (q-values parsed; `gzip;q=0` refuses; `*` counts; `identity`
  only refuses), the content type is compressible (text/*, json, xml,
  javascript, svg, csv), the response is not already encoded and the
  body is at least `min_bytes`: the body is gzipped, `Content-Encoding:
  gzip` and `Vary: Accept-Encoding` set, the length recomputed. As
  built (below): a `Pulled`/`PulledBytes` body is gzipped piece by piece
  and stays chunked (Z3c); HEAD gets GET's headers; 1xx, 204, 206, 304
  and a `Content-Range` are untouched.
- `serve(..., compress=False)`: True applies it to every handler's
  response (the switch for a static/JSON API that holds no secrets).

**Server requests.** A request body with `Content-Encoding: gzip` (or
`deflate`) is today handed over raw. New:
`http.request_body_decoded(req) -> bytes ! HttpError` decodes it with
the decoded size capped by `max_body_bytes` (413 past it, 400 if
corrupt, 415 for an unknown coding). The raw accessors stay raw.

**Client (Z3b).** `httpclient` sends `Accept-Encoding: gzip` and decodes
transparently (Go's `net/http`), the decoded body counted against
`max_response_bytes` (16 MiB: a bomb answer is `err_too_large`, after at
most that many bytes); the reply loses `Content-Encoding` and
`Content-Length` and gains nothing a caller must read. `decompress=False`
turns both off (the raw body, the header kept). `deflate` replies are
read as zlib, falling back to raw on a bad zlib header (what browsers
do for broken servers). A request body is sent compressed only on
`compress_body=True` (servers often refuse it).

**As built (Z3a).** `_httpgzip.velo` holds the logic. A response it
builds holds fresh `Header` objects: sharing the handler's made
`_handle_conn`'s keep-alive loop lose its rewind (the carry of `buf`
refused). `Chunks`/`ChunksBytes` are joined and gzipped whole; a pulled
body is gzipped as it is pulled, each piece flushed (Z3c: a flush costs
about 5 bytes and some ratio per piece, the price of streaming; a small
deflater, about 36 KiB, as each piece is flushed anyway); a strong ETag
becomes weak; several Vary headers are joined; a 206 or a `Content-Range` is left alone; HEAD gets
GET's headers (the body gzipped, then not sent). `deflate` request bodies
fall back to raw on a bad zlib header and keep the 413; several
`Content-Encoding` lines are read as one list (415 unless it is one
coding). A handler that parks and calls `compress_response` itself still
declines natively (sync-call-to-async: the result shares the argument's
body); `serve(compress=True)` lowers with a parking handler.

**As built (Z3b).** `Accept-Encoding: gzip` goes with every request except
a HEAD, one whose `headers` carry their own `Accept-Encoding` (the caller
reads the coding, as Go does) or a `Range` (a gzip of a range is not a
range), or `decompress=False`; only a request that asked is decoded. A
reply's `Content-Encoding` lines are one list (an empty element dropped,
RFC 9110 5.6.1); `gzip`, `x-gzip` and `deflate` (zlib, raw only on a bad
zlib header) decode, anything else (`identity`, `br`, a list such as `gzip,
gzip`) and an empty body arrive as sent. The decoded body is a raw `str`
(httpclient's own `raw_text` row over gzip's C function), so a binary body
survives. A coding that does not decode is `err_protocol`, past the bound
`err_too_large`; the coded body was already read whole under C3/C4. One
decode holds up to about 4 times `max_response_bytes` at its peak (the
coded body and its `bytes` copy, zlib's output growing by doubling, the
raw `str` copy: a 16 KiB gzip of 16 MiB measured +63 MB natively), per
request in flight; it is one `zlib.decompress` call, about 30 ms for 16
MiB, so a hostile server can hold a scheduler that long per reply. Bytes
after a deflate stream are ignored (zlib's one-shot), after a gzip member
`err_protocol` unless zero padding. A reply is never mutated: `_decoded`
answers a new one, since a store into a reply received from the session
made the caller's loop lose its rewind. On the VM a loop of the FREE calls
(`get`, `request`) keeps every reply until its task ends (the call does
not rewind: `_tls_ctx` hands a value to C; filed, older than Z3b), about
twice a decoded body's size each; a `client_session` loop rewinds and
keeps nothing. `compress_body=True` gzips a non-empty body; a caller's
`Content-Encoding` beside it is `err_bad_request`.

## 7. Decompression bombs and the DoS census (DEC-ZLIB-7, -8)

| Attack | Bound / answer |
|---|---|
| a small stream expanding hugely (42.zip, a 10 MB gzip of 10 GB of zeros) | streaming: at most `slice_bytes` per `next`, always; the TOTAL by `max_output` (`err_too_large`); one-shot `decompress`: `max_output` always on (64 MiB, DEC-ZLIB-7) |
| a stream whose ratio says bomb long before the total does | `max_ratio` (out / in, checked once out passes 1 MiB; `err_ratio`). DEFLATE cannot pass 1032:1 per layer, so a useful cap is lower (e.g. 200); off by default because sparse data (disk images, zeros) legitimately compresses past it |
| gzip of gzip (layers) | each layer is a separate `Inflater` with its own bounds; nothing decodes twice on its own |
| a truncated or endless stream | `err_truncated` at EOF / peer close; `io_timeout` on the socket reader |
| many tiny members, an endless header (FEXTRA, FNAME, FCOMMENT) | zlib bounds the header fields it keeps (we keep none: no `inflateGetHeader`, the CVE-2022-37434 path); a member costs its own bytes of input |
| corrupt or hostile data reaching zlib | zlib's inflate is hardened and fuzzed upstream (OSS-Fuzz); our fuzz smoke (Z4) runs ASan/UBSan over truncations, bit flips, bombs, on both backends |
| a line without newlines through `readline` | `max_bytes` (1 MiB) per answer |
| HTTP bodies | server: decoded size under `max_body_bytes` (413); client: under `max_response_bytes` |
| compression state per connection (a server with `compress`) | a small deflater (window_bits 12, mem_level 5, about 36 KiB) per streamed response in flight, at most one per connection, so `max_open` bounds them; a client that does not read holds one up to `write_timeout` per write |
| a client that does not read a compressible stream | the connection loop yields once per pulled piece: a gzipped piece is a few wire bytes, so a write that never fills the socket would otherwise hold the scheduler (adversarial review: 64 such clients kept the server from answering for 70 s) |

**Profiles (DEC-ZLIB-8).** profile-design.md's P2 (the knob table and
`_profile_knob`) has not landed. Proposed knobs, for the user to add to
its section 2 table:

| Knob | `hardened` | `default` | `trusted` |
|---|---|---|---|
| `zlib.decompress` / `gzip.decompress` `max_output` | 16 MiB | 64 MiB | 0 (none) |
| `Inflater` / `GzipReader` `max_output` | 1 GiB | 0 (none) | 0 |
| `Inflater` / `GzipReader` `max_ratio` | 200 | 0 (off) | 0 |

`default` is the module constants Z1 ships (`default_max_output`, 0, 0);
when P2 lands, the keyword defaults read the knob (`_profile_knob`),
which changes nothing under `default`. The http caps stay the fixed ones
(DEC-PROF-4 (a)). The census gains rows Z1/Z2 (the one-shot, the stream,
the reader's line) and Z3 (both http directions), each with its probe
pinned; hardening.md 1.3 gains the three lines.

## 8. Names (working; rows R242 zlib, R243 gzip, R244 http, reserved)

The modules `zlib` and `gzip` (R9: flat; Python's names and split, R3;
DEC-ZLIB-13 has the package alternative). `zlib`: `Format` (`ZLIB GZIP
RAW AUTO`), `ZlibError` (`msg code offset`), `err_data err_truncated
err_checksum err_header err_too_large err_ratio err_trailing`,
`default_level slice_bytes default_max_output`, `Deflater` (`feed flush
finish total_in total_out`), `Inflater` (`feed next finish is_done
unused total_in total_out`), `deflater`, `inflater`, `compress`,
`decompress`, `crc32`, `adler32`, the keywords `level format window_bits
mem_level max_output max_ratio multi_member start`. `gzip`:
`GzipReader` (`next next_bytes readline is_done`), `file_reader`,
`socket_reader`, `GzipWriter` (`write write_bytes flush close`),
`writer`, `socket_writer`, `compress`, `decompress`,
`default_max_line_bytes`, the keywords `io_timeout name max_bytes`. `http`:
`compress_response`, `min_bytes`, `serve`'s `compress`,
`request_body_decoded`; `httpclient`: `decompress`, `compress_body`.

The rules applied: Python's names where the meaning matches (`compress`,
`decompress`, `crc32`, `adler32`, `flush`, `readline`, `unused` for
`unused_data`); csv's verbs for the sources (`file_reader`,
`socket_reader`, `writer`, `next`, `feed`, `finish`, `is_done`; main's
`gzip.open_reader` becomes `file_reader` to match csv); R5's `is_` for
the predicate (main's `done()` becomes `is_done()`); R64's `_bytes` twin;
factory tasks (`zlib.deflater()`) because a stream's state must be sized
and set up by the module (csv's `feed_reader()`); `Deflater` /
`Inflater` from Java's `java.util.zip` (Python's `compressobj` names an
object by its factory, which velo has no use for). Python's `wbits`
becomes `format` + `window_bits`, `memLevel` becomes `mem_level` (R6).
`ZlibError` with `code` + `err_*` follows `httpclient.ClientError`
(DEC-ZLIB-9 has the enum alternative). `close` as a METHOD shadows
nothing (the builtin is a free function; tls's `close_conn` problem was
an imported free task).

## 9. Performance and later work

Velo adds a row call and one copy of at most 64 KiB per slice to zlib's
own cost, on both backends (the VM dispatches one native per slice, the
C does the work), so both should be within about 10% of Python's `zlib`
(the same C) for 64 KiB pieces; Z1 measures and records it (an idle
box, `tools/bench_report.sh` style; never a ladder number). Expected:
inflate 300-600 MB/s of output, deflate level 6 40-80 MB/s, level 1
150+ MB/s, crc32 several GB/s.

Later, only on measurement: zlib-ng behind the same rows (Z5, its own
DEC), a parallel gzip writer (pigz: independent 128 KiB blocks on
`parallel for`, concatenated, still one valid stream), and zstd as a
sibling module with the same `feed`/`next` shape (vendored libzstd, BSD).
PNG (#2089) can route stb's deflate through these rows (a compress hook).

## 10. Slices

Each: both backends, codegen-parity cases (`tests/lang_cases/codegen/`,
RELATIVE file paths), `--why-not-native` clean, parity-asan on the new
shapes, golden C unit pins where both backends share the core, NEWS,
docs/api by prep, new tests nightly at birth behind a `nightly-zlib`
row whose globs are `zlib.velo`, `gzip.velo`, their C (`zlibcore.c`,
`zliblang.c`, `native_zlib.c`, `src/velo/lib/zlib/`) and their own test
files (regression pins excepted), Windows (build-win, MSVC nightly).

- **Z0** this document, landed (docs tier) after the rulings.
- **Z1 the codec.** Vendor zlib (section 2: files, VENDOR.txt, prefix,
  flags, gate exclusions, spdx/LICENSE rows); `velo/formats/zlib.h` +
  `zlibcore.c`; the registry's `bytes` kinds; `zliblang.c` +
  `native_zlib.c`; `zlib.velo` (section 4). Pins: golden hex of
  `compress` per format and level (both backends, every OS: the
  determinism claim), crc32/adler32 vectors, round-trips of empty, 1 B,
  64 KiB +- 1, 10 MiB random and repetitive inputs for every format,
  `next` never over `slice_bytes`, a 10 MB-zeros bomb under
  `max_output`/`max_ratio`, truncation, every `err_*` and every FAULT,
  the copied-state fault (spawn, channel, `.copy()`), multi-member +
  zero padding + `err_trailing`, `unused()`. Interop: Python's `zlib`
  and `gzip` as the oracle (always present in the harness) both ways,
  and `gzip(1)` where installed (skip 77 otherwise). The rss row: a
  1 GiB stream of zeros inflated through `next` under 16 MiB peak growth
  natively. Measure section 9's numbers.
- **Z2 the stream layer.** `gzip.velo` (section 5): readers over File and
  Socket (parking), `readline`, writers, one-shots; the csv recipe as a
  case; THE PIN: a 1 GiB `.csv.gz` (numbered rows, written in-test
  through `gzip.writer` so the writer is bounded too) read through
  `file_reader` + csv's fed reader natively under 64 MiB of peak
  growth (`tools/rss_pin.sh`, csv_big_file's shape), 96 MiB on the VM;
  a subprocess `gzip -dc` / `gzip -c` round-trip; a socket pair
  round-trip with a peer that stops mid-member (`err_truncated`), and
  one that stalls (`timeout=`). DoS census rows Z1/Z2, hardening 1.3.
  As built (186_gzip_streams.velo): the golden bytes (a writer's member
  is zlib's GZIP one, FNAME as Python's GzipFile writes it), readers by
  slice and by line, `readline(max_bytes=)` pieces, every error through a
  reader (final), a socket pair whole, cut mid-member and stalled
  (`io_timeout`), csv over a `.csv.gz`, gzip(1) and Python both ways
  (file and a child's stdout; skipped without them), the misuse faults,
  and THE PIN (`gzip_big_file`: 1 GiB natively, 96 MiB on both
  backends). census F19, hardening's two rows.
- **Z3a http server**: `compress_response`, `serve(compress=)`,
  `request_body_decoded`; pins against Python's
  `urllib` (`Accept-Encoding`) and curl `--compressed`; a gzip-bomb
  request body answers 413 after at most `max_body_bytes` decoded.
- **Z3b httpclient**: transparent decode, `decompress=False`,
  `compress_body`; a hostile server's bomb reply ends `err_too_large`;
  census rows for both directions. As built (189_httpclient_gzip.velo):
  every coding against velo's own server answering crafted bodies (gzip,
  zlib and raw bombs by length and chunked), a session, `compress_body`,
  Python's http.server both ways, the RSS pin; census C9, hardening's row.
- **Z3c** the pulled (`response_source`) body compressed as a stream
  (DEC-ZLIB-11, "a streamed body stays streamed"), once the connection
  loop gives per-request memory back (#2156); an RSS pin over keep-alive.
  As built: `http_gzip_bodies` (a text source's first wire chunk alone
  decodes to its first line; an empty source is one whole member),
  `http_gzip_streamed` (curl `--compressed` over a pulled body), the rss
  fixture http_gzip_stream_keepalive (scoped_pools_rss).
- **Z4 fuzz smoke** (nightly, `tools/fuzz_smoke.sh`'s shape): seeded
  truncations, bit flips, header field floods and bombs through both
  backends and parity-asan/ubsan; the outcome is always a `ZlibError` or
  the right bytes, never a crash, a hang, or memory past the bound.
  As built (191_zlib_fuzz.velo, test_lang_codegen_zlib, nightly): an LCG
  (glibc's constants) drives a truncation, bit flips, an inserted or
  deleted run or an appended copy over 13 streams (zlib, gzip, raw of text
  and of zeros; every gzip header field; two members; a 1 MiB FNAME
  without its NUL; a 64 KiB FEXTRA; 2000 empty members; zlib headers with
  FDICT and with a window past 32 KiB, which no bit flip reaches, as FCHECK
  keeps CMF.FLG a multiple of 31), each through `decompress` AUTO and RAW
  under a 1 MiB cap, ZLIB under 100000 bytes (`err_too_large`), an AUTO
  `Inflater` fed random pieces and `gzip.decompress` (the `GzipReader`
  loops are not fuzzed); the pin is the outcome tally
  and a CRC-32 of every outcome, equal on both backends. parity-asan and
  parity-ubsan clean on seeds 1-280 (by hand, 60 a run). Bombs are the
  http and gzip cases' (C9, F19, F22).
- **Z5** (later, own DEC) zlib-ng or parallel gzip, on measurement.

## 11. Decisions (DEC-ZLIB-*), RULED (a) by the user 2026-12-11

Every DEC took its option (a). The rejected options are named so a later
reader knows what was weighed; their arguments are in sections 2-7.

- **DEC-ZLIB-1 Library: (a)** vendored zlib, one version everywhere.
  Rejected: miniz, system zlib with a Windows fallback, zlib-ng now,
  DEFLATE in pure velo.
- **DEC-ZLIB-2 Build and symbols: (a)** `src/velo/lib/zlib/` in
  `velo_lib`, 8 files unchanged, every symbol `velo_z_` prefixed through
  a force-included header. Rejected: the stock `Z_PREFIX`, no prefix.
- **DEC-ZLIB-3 State: (a)** an owned `Array[U8]` through zlib's
  allocator; a moved copy FAULTS (a self-address check). Rejected: (a2)
  relocation, a handle table, a builtin resource kind, pure velo. An
  explicit `Deflater.copy()` over `deflateCopy` can follow on demand.
- **DEC-ZLIB-4 Streaming shape: (a)** `Deflater.feed -> bytes`;
  `Inflater.feed -> None` + `next -> bytes` (<= 64 KiB, `b""` = nothing
  now) + `is_done` + `finish`, csv's fed reader. Rejected: a draining
  `feed`, Python's `unconsumed_tail`, `next -> bytes | None`.
- **DEC-ZLIB-5 Formats: (a)** `enum Format {ZLIB GZIP RAW AUTO}`;
  encoding defaults `ZLIB`, decoding `AUTO`, `gzip.*` always `GZIP`.
  Rejected: integer `wbits`, decoding defaulting to `ZLIB`.
- **DEC-ZLIB-6 str and bytes: (a)** the codec is `bytes` only; the
  stream layer pairs R64-style (`next`/`next_bytes`,
  `write`/`write_bytes`).
- **DEC-ZLIB-7 One-shot cap: (a)** `decompress` always capped,
  `max_output=64 MiB` by default, `0` = no cap.
- **DEC-ZLIB-8 Profile knobs: (a)** the three rows of section 7 join
  profile-design.md's table; Z1/Z2 ship the `default` column as module
  constants, read through the knob once P2 lands.
- **DEC-ZLIB-9 Errors: (a)** `ZlibError(msg code offset)` with `err_*`
  int constants; File and Socket failures stay `IoError`.
- **DEC-ZLIB-10 Trailing data: (a)** zero bytes after the last gzip
  member are skipped, anything else is `err_trailing`.
- **DEC-ZLIB-11 Server compression: (a)** opt-in:
  `http.compress_response(req, r)` and `serve(compress=False)`.
- **DEC-ZLIB-12 Client decoding: (a)** on by default, transparent, the
  decoded body under `max_response_bytes`, `decompress=False` opts out.
  It changes the request bytes velo sends (`Accept-Encoding: gzip`):
  NEWS says so in Z3b.
- **DEC-ZLIB-13 Modules: (a)** flat `zlib` (codec) and `gzip` (streams).
  Rejected: one module, a `compress.*` package.

## 12. Prototype (2026-12-11, outside the tree)

zlib 1.4's 8 files built with the force-included prefix header, gcc and
MinGW, no warning, no unprefixed symbol; a C probe ran zlib on a bump
allocator over one fixed buffer (DEC-ZLIB-3 (a)'s allocator) for
window_bits 9/15 x mem_level 1/8: 1 MiB round-trips through gzip with
`AUTO` decoding, OS byte 255 via `deflateSetHeader`, the state sizes of
section 3. Kept at `notes/zlib1-proto/` for Z1.
