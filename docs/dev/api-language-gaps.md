<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Language gaps that bent stdlib APIs (census, 2026-12-11)

Umbrella: gitea #2174. The user (2026-12-11): "we'll fix the apis in the
next release. we do not promise api stability at this point". This census
lists the places where a stdlib API took a WORSE shape because the language
lacked something, so each gap can be closed and the API redone once, in
0.1.6. It is a reading of `src/velo/lang/stdlib/*.velo`, the stdlib design
docs and the naming rulings, plus small probes (VM and `tools/parity.sh`,
caged, on master `35874fb15`).

**Rank** = stdlib APIs hurt x how bad the user-visible result is. **Size**:
S (a slice), M (two to four slices), L (an epic, needs a design doc).
Gaps 2, 5, 6, 7 and 10 had no issue; they were filed from this census.
Every rename or reshape proposed below is a naming change: it needs its
own R-row (docs/lang/naming.md), and where it reverses a ruled row (R11,
R243, R138/R139) a user ruling first. "No API stability promised" does
not lift the naming freeze.

| # | Gap | APIs hurt (examples) | Issue | Size |
|---|---|---|---|---|
| 1 | A stdlib fault is positioned inside the stdlib, never at the caller | every module that faults: 189 `fault(` sites in 31 modules | #1457 (#1497 is the same) | M |
| 2 | Keywords cannot be names (`timeout type match select spawn task const`) | `io_timeout=` (httpclient, websocket, gzip; builtins take `timeout=`), `Stat.kind`, no `regex` `match`, `html.select_`, `subprocess.start`, `TaskFault.name` | #2175 | S-M |
| 3 | A struct or task cannot be generic over a storage format | `Image`/`Image16`/`ImageF32` + `new16`/`new_f32`/`from_pixels16`/`_f32`; safetensors `FlatF32..FlatI64`; `model.save_tensor_f64/_f16/_bf16` and their loads | #1712 | L |
| 4 | No explicit type arguments for a return-only generic; no per-type static call in a generic body | `json`/`toml` `get_str/get_int/get_float/get_bool`, `argparse` `get_*`, `debug.local_*`, R64's `_bytes` read twins, `@derive[json]`'s call-site rewrite | #1630 | M |
| 5 | A sum variant must be a struct (no `str \| Path`, `int \| str`), and no overloading | `path`'s `/` takes only `str`; `json` writer `member_str/_int/_float/_bool`; `toml` `set_*`; `argparse` `opt_int/_str/_float`; the `_bytes` write twins | #2176 | L |
| 6 | No drop hook and no user `with`: `with x as y` only closes a File or Socket | `sodium` keys' `wipe()` plus a runtime special case (planned, docs/sodium-design.md); `close()`/`finish()` on gzip, csv, xml writers; `sqlite3.close/finalize`, `pq.finish`, `tls.close_conn/close_context`, `os.close_session`, `tui.close_terminal` | #2177 | L |
| 7 | `@extern` handle structs cannot carry methods (builtin File/Socket/Chan methods are ruled out by R11) | `pq`, `sqlite3`, `tls` are free functions over handles (`pq.finish(conn)`, `tls.close_conn(c)`) | #2178 | M |
| 8 | A call that MAY park costs a hidden child task even when it does not park | `csv.SocketReader` beside `CsvReader`, and the derived doors `csvbindsock` / `csvfromsock` | #2117 | M |
| 9 | A generator loop does not rewind | `csv.rows` / `dict_rows` documented "small inputs only"; the big-file door is a hand-written `while` pull loop | #2046 | M-L |
| 10 | A protocol slot cannot be a generator (`-> yields T`) | `http` `Handler.handle` cannot stream (`response_stream` takes a pre-built `List[str]`); agents stream through a `Chan` | #2179 | M |
| 11 | A function type cannot be fallible (`(A) -> R ! E`) | no callback that can fail: retry wrappers, a fallible sort key, testing helpers taking a function | #1585 | M |
| 12 | `select` has at most one recv arm, none beside `readable` | a task cannot wait on work and stop channels at once; a websocket server cannot wait on its socket and an outbound channel in one `select` | #2073 | M |
| 13 | Optional residue: function values, compound assignment, `main -> T \| None`, native generator yield | callbacks over optionals; `x += 1` on `int \| None` | #1307, #1310, #1308, #1306 (native half) | S each |
| 14 | No lazy argument, no mutable module state (both by design) | `logging` guards hot paths with `is_enabled_for`; its config lives in C | none (by design) | - |

**Stale or partly stale (probed):**

- **#1533 (fallible protocol slots): works.** A protocol slot
  `def read(mut self) -> str ! E`, an implementing struct and a dispatch
  through the protocol pass `tools/parity.sh` (VM and native agree), and
  the agents design (#1530) already says "closed by #1533, testing S2 G1".
  Closed on gitea from this census.
- **#1496 (bind the whole error in a match arm): the asked-for case works.**
  `case IoError as e:` then `fs.error_kind(e)` runs on both backends.
  Closed and rescoped to its residue, #2180: `case E1 | E2 as e:` is not
  counted as covering E1 and E2 ("'E1' has no UNCONDITIONAL arm"), and a
  sum alias `type Err = E1 | E2` is refused as the error half of `!`, so a task
  cannot pass on "any of its errors" in one arm.
- **#1306 (optional yield): the VM half works.** `-> yields int | None`
  with `yield None` runs on the VM; native declines with
  "internal: a None reached an optional slot whose type the emitter was not
  given". The issue stays open for the native half (and the message should
  not say "internal").
- **Two stale reasons in stdlib comments.** `html.main_`'s docstring says
  "`main` is the program's entry task", but a module task named `main`,
  called as `m.main()` from another module, works (probed with a user
  module; probe a stdlib module before renaming). tls.velo says
  `close_conn` is not `close` because a module `close` shadows the
  builtin for the importer; under dotted import it does not (`import m;
  m.close(c); close(f)` works). Its other reason, the C backend's park
  walkers that recognise `read_tls` etc. BY NAME, still holds (gap 7).
  Both names are for the 0.1.6 API pass.

## 1. Faults point inside the stdlib (#1457, #1497)

A stdlib task that faults on a caller's mistake reports its own line:
`css.ident("1 x")` prints `velo: <css>:325:9: runtime error: css: invalid
keyword '1 x'`, with no line of the caller's file. Every module that
validates its arguments by faulting has this: `logging.basic_config`,
`css`, `csv` dialects, `image.to_tensor`'s mean/std length, `html`,
`regex`, `sodium`'s planned faults. It is the one gap that every stdlib
user meets. **Better:** a task (or a module) marked as a library boundary
reports a fault at the nearest frame outside it (an attribute on the task
or a rule for `<stdlib>` frames), on both backends, with the debugger's
stack kept whole. No API changes; every fault message gets a useful line.
#1497 is the same request and can close into #1457.

## 2. Keywords cannot be names (#2175)

`timeout`, `type`, `match`, `select`, `spawn`, `task` and `const` are
reserved everywhere, so none of them can be a parameter, a field, a method
or a module task (probed: `expected a parameter name but got KW_TIMEOUT`,
`expected a field name but got KW_TYPE`, `expected a method name but got
KW_MATCH`, `expected a task name but got KW_SELECT`). What it cost:

- `io_timeout=` (157 uses in httpclient, websocket and gzip) and
  `run_timeout=` (os), while the BUILTIN socket, TLS and channel calls take
  `timeout=` (R52/R58/R62/R64). The same idea has two spellings, depending
  on who wrote the callee.
- `fs.Stat.kind` and `Entry.kind` (R-row: "`kind`, not `type`, because
  `type` is a keyword"); a user struct cannot have a `type` field either,
  which JSON and HTTP payloads have everywhere.
- `regex` has no `match` method (Python's `re.match`): the docs tell the
  user to anchor `search` with `^`.
- `html.select_()` for `<select>`; `subprocess.start` (not `spawn`);
  `TaskFault.name` (not `task`); `@grad[constants=[...]]` (not `const`).

Precedent: slice L0 made `error` a name after `.`, `task` and `def`
(`logging.error` works). **Better:** the same contextual rule for every
keyword that cannot start an expression where a name is expected: a
parameter name (a call already accepts `timeout=`: R52 widened the
call-argument parse), a field, a method, a member after `.`, a module
task. Then `httpclient.get(url, timeout=30000)`,
`stat.type`, `pattern.match(s)`, `html.select()`. Size S-M (the parser's
name positions plus a census of where a bare keyword stays ambiguous).

## 3. Not generic over a storage format (#1712)

A struct's or a task's type parameter cannot be a storage format
(`'F' is not a storage format`, probed for both `struct Img[F]` and
`task total[T](a: Array[T])`). docs/image-design.md DEC-IMG-1 ruled a
family plus a sum for that reason: `Image`, `Image16`, `ImageF32`,
`type AnyImage = ...`, and the constructors `new16`, `new_f32`,
`from_pixels16`, `from_pixels_f32`. safetensors has `FlatF32 | FlatF16 |
FlatBF16 | FlatF64 | FlatI64`; `model` has `save_tensor`,
`save_tensor_f64`, `_f16`, `_bf16` and four matching loads. Every new
format (U16 is a format; I32, BOOL and FP8 are filed) multiplies each family.
**Better:** `struct Image[F]` with `pixels: Tensor[F, [_, _, _]]`,
`image.new[U16](w, h)`, `model.save_tensor(f, name, t)` for any `F`,
monomorphised per format on both backends (no tag, no boxing). A decoder
that answers "whatever the file holds" keeps a sum, but of one generic
type's instances. Size L (checker, both backends, a DEC for the bound
syntax).

## 4. Return-only generics, per-type static calls (#1630)

A type parameter that appears only in the return type is refused
("cannot be inferred from a call's arguments"), and a generic body cannot
call a per-type static (`T.from_json`). So the result type goes into the
name: `json.get_str / get_int / get_float / get_bool`, the same four in
`toml`, `argparse` `Args.get_int / get_str / get_float`, `debug.local_int
/ local_float / local_bool`, and R64's byte-typed reads (`sock_read_bytes`,
`read_tls_bytes`, `next_bytes`: "a read cannot be overloaded on its RESULT
type"). `json.decode[T]` and `csv.decode[T]` work only as call-site
rewrites the checker does for `@derive` types. **Better:**
`json.get[int](v, "a.b")`, `args.get[float]("rate")`,
`sock_read[bytes](s, n)`, and `json.decode[T]` an ordinary generic.

## 5. No scalar variants in a sum, no overloading (#2176)

A sum's variants must be declared structs (`sum variant 'str' is not a
declared struct`), an inline `str | P` parameter is a parse error, and
there is no overloading. path.velo says it plainly: `p / q` takes only a
`str` ("a `str | Path` sum is not expressible"), so `p / str(q)`. The
same pressure names by argument type: `json`'s writer `member_str`,
`member_int`, `member_float`, `member_bool`; `toml` `set_str / set_int /
set_float / set_bool`; `argparse.opt_int / opt_str / opt_float`; the write
half of R64's `_bytes` twins (16 `*_bytes` tasks and methods). **Better:**
either a sum over any static types (`type PathLike = str | Path`,
dispatched by `match`, no boxing: the variant tag is static per case), or
a bounded generic over a closed set of scalars with per-type dispatch in
the body (`member[T: Scalar](k, v: T)`). Either gives `p / q`,
`w.member(k, v)`, `argparse.opt(name, default)`. Size L; a design DEC
picks one (sums keep the no-boxing invariant if the scalars ride the
existing optional/sum projections).

## 6. No drop hook, no user `with` (#2177)

velo has no destructor (docs/sodium-design.md DEC-SODIUM-5: "velo has no
destructor"), and `with x as y:` closes only a File or a Socket (probed: a
struct with `close` gets `close() cannot take R`). So every resource API
asks the caller to remember: `w.close()` on gzip, csv and xml writers,
`sqlite3.close(db)` and `finalize(stmt)`, `pq.finish(conn)`,
`tls.close_conn` and `close_context`, `os.close_session`,
`tui.close_terminal`, and sodium's `key.wipe()` (with a planned runtime
slice that marks secret arrays so they are zeroed anyway). Python's `with`
and Rust's `Drop` are what these modules' users expect. **Better:** a
resource protocol (`def close(mut self)` or a dunder) that `with` accepts
for any struct, as the smaller step; a drop hook that runs when a region
or a task's last reference goes (deterministic under the region model,
`@nocopy` already marks single-owner values) as the larger one. Then
`with sqlite3.connect(p) ! as db:`, and a secret key that wipes itself.
Size: `with` M, drop L.

## 7. `@extern` handles cannot carry methods (#2178)

An `@extern` opaque handle struct "is a plain C record and cannot have
methods" (probed), so `pq`, `sqlite3` and `tls` are free functions over
their handles (`pq.finish(conn)`, `sqlite3.finalize(stmt)`,
`tls.close_conn(c)`). **Better:** `def` blocks on an `@extern` handle (or
an `impl` block for it), so `conn.exec(sql)`, `db.close()`. Wrapping a
handle in a velo struct works today (probed), so a module can move before
the language does. Size M.

The builtin handles are a separate matter: `f.read(10)` is `method call
requires a struct, enum or protocol, got File`, but R11 (DECIDED, part of
the naming freeze) keeps I/O and concurrency as free functions on
purpose; only the `sock_` prefix waits "until Socket grows a real method
surface". Methods on File, Socket or Chan would reverse R11 and need a
user ruling; this census does not propose them. tls's `_tls` suffix
(`read_tls`, `write_tls`, `accept_tls`) has one reason left that is a
compiler shortcut, not a ruling: the C backend's park walkers recognise
these calls BY NAME.

## 8. A call that may park costs a child task (#2117)

Natively, a task or method that MAY park is a hidden per-call child task
even on a path that never parks. DEC-CSV-27 (c) therefore split the CSV
reader into `CsvReader` (never parks) and `SocketReader` (parks), and the
checker mints two extra derived doors (`csvbindsock`, `csvfromsock`) so
`csv.bind[T]` and `T.from_csv` work over both; the generator doors take a
`CsvReader` only. Measured: 0.60 s against 0.25 s for a 600000-row File
loop. **Better:** one `CsvReader` over any source, once a parking call
whose taken path does not park runs inline. Size M (codegen only).

## 9. A generator loop does not rewind (#2046)

Rows a lazy generator yields stay alive until the `for` ends (775 MB RSS
streaming an 81 MB CSV through `csv.rows`). csv documents `rows` and
`dict_rows` as for small inputs and teaches a `while True: row = r.next()
!` loop as "the big-file door"; any future streaming generator API has
the same limit (xml and gzip offer pull readers only). **Better:**
`for row in csv.rows(r) !:` for any size. Size M-L (escape and rewind).

## 10. A protocol slot cannot be a generator (#2179)

`def items(self) -> yields int` in a protocol is a parse error ("expected
a type name"). The http server's `Handler.handle(self, req) -> Response`
cannot stream a body produced piece by piece (`response_stream` takes a
pre-built `List[str]`, docs/http-server-design.md), and the agents design
chose a `Chan[Event]` for streaming because a generator slot would need a
language change (DEC-AGENT-6 (b)). **Better:** a `yields` slot, so a handler
or a provider yields its chunks. Size M.

## 11. Fallible function types (#1585)

`(int) -> int ! E` as a parameter type is refused ("a function type
cannot be fallible ('(...) -> T ! E') yet"). A higher-order stdlib task
cannot take a callback that fails: a retry wrapper (`retry(f,
attempts)`), a fallible key for `sort`, a testing helper that runs a
function and expects an error, a periodic job that reports failure by
`!` rather than a fault. **Better:** `task retry[T, E](f: () -> T ! E,
n: int) -> T ! E`. Size M.

## 12. `select` with one recv arm (#2073)

A `select` may have at most one `case v = recv(ch):` arm and none beside
`readable` (probed: "a select may have at most one recv arm"). A task
cannot wait on a work channel and a stop channel at once, nor a websocket
server on its socket and an outbound queue; the workaround is a helper
task that forwards one source into the other. **Better:** any number of
recv arms, and a recv arm beside `readable`. Size M (a multi-future
waiter in the runtime).

## 13. Optional residue (#1306-#1310)

Probed: an optional in a function type is "not supported yet" (#1307);
`x += 1` on `int | None` is refused with a hint (#1310, small); `main ->
int | None` is refused (#1308); a generator yielding `int | None` runs on
the VM and declines natively (#1306). #1309 (`@extern`) was not probed.
These hurt callbacks over optional values more than any current stdlib
signature. Size S each.

## 14. By design, recorded for completeness

`logging` has no lazy message argument (hot paths call `is_enabled_for`,
DEC-LOG-9) and keeps its configuration in C because velo has no mutable
module-level state. Both are language choices, not gaps to close in
0.1.6; a macro (`@lazy`-style) could give the lazy form later.
`bits` has no `mulhi` because velo has no 128-bit integer; no stdlib user
asks for it yet.
