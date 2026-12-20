# NEWS

<!-- Prepend mode: the newest release goes at the TOP, the oldest sits at the
     very end. Each release heading carries the tag name and its date side by
     side (`## <tag> — <YYYY-MM-DD>`); the date is written when the tag is cut. -->

<!-- Sections in a release's notes: "Breaking changes" lists what a development
     line (odd minor, 0.1.x, 0.3.x) removed or changed incompatibly; "Deprecated"
     lists what a stable line (even minor, 0.2.x) warns about and will remove only
     in the next odd line; a stable line's soundness or security fix is also listed
     under "Breaking changes", with a note saying so. docs/versioning.md is the policy. -->

<!-- At each release the previous releases' sections move, unchanged, to
     docs/news/<version>.md; the list at the end names them. -->

## 0.1.5 — 2026-12-19

Velo 0.1.5 hardens what a program faces from outside. Network, file and process
calls are bounded by default under one timeout rule (milliseconds or None, 0
polls), servers cap their connections, requests and queues, dicts and sets hash
under a random key, a macro runs sandboxed within a compile-time memory budget,
and `--profile=hardened` tightens the defaults; docs/hardening.md lists every
bound. The standard library gains the formats programs exchange: `csv`, `toml`
with `settings`, `xml`, `svg`, `markdown`, `zlib` and `gzip`, `image` (PNG,
model tensors, AI bundles) and `sodium` with `hashlib`; `supervise`, `periodic`
and `time` join the concurrency tools, beside timed `recv` and `ask` and a
`select` recv arm. A comprehension runs on several cores with no keyword when it
pays, tensors gain the kernels a small transformer needs, many more loops give
their memory back each pass, `_` fields and methods are private to their module,
and velo-ide, a terminal IDE written in velo, starts. The source tree is
published on GitHub.

Benchmark reports: `docs/reports/0.1.5/` (Linux, Windows and macOS, a
summary, `bench_lang_eval`'s change since 0.1.4 on each platform in
`vs-0.1.4.md`, and the
cores sweep); pre-tag checklist: `docs/release-0.1.5.md`.

### Breaking changes

A breaking change that is a soundness fix (a backend divergence or a
memory-safety bug) is marked "(soundness)", per docs/versioning.md, and a
denial-of-service or sandbox fix "Security:"; Fixes lists the rest.

**Language: changed meaning**

* The `cancel <domain>` statement is gone: inside `with Domain() as d:` write
  `d.cancel()`; `cancel` is no longer a keyword (#1985)
* The `sleep <duration>` statement is gone: `import time`, then
  `time.sleep(<duration>)`; `sleep` is an ordinary name. Each old spelling is a
  parse error naming the new one (#1984)
* A struct field or method whose name starts with `_` is private to the module
  declaring its type: another module cannot read, write, call or pattern-bind
  it, name it in a keyword constructor, or build such a struct positionally
  (`path.Path("x")`: use `path.make("x")`); dunders are not private, and the
  standard library's modules reach one another's (#2123, #2186)
* A module or package directory named `_x` (`vpk/_impl.velo`, `vpk/_impl/`) is
  imported only by modules under its parent package; a top-level `_mod` stays
  open (#1977)
* A parameter's or field's default is evaluated in the scope where it is
  declared: a caller's local named like a task, constant or alias the default
  reads no longer answers for it (#2084)
* Dicts and sets hash under a random per-process key (hash-flooding defence):
  iteration order is unchanged, but `hash(x)` differs between runs;
  `VELO_HASH_SEED=<n>` fixes the key (#1942)
* `with Domain(0ms)` faults instead of meaning no deadline (`Domain(None)` is
  unbounded; `@test[deadline=0ms]` is refused, `deadline=None` allowed); a `us`
  or `ns` literal rounds UP to whole milliseconds, so a `500us` sleep or
  `timeout` waits 1 ms
* A synchronous call of a parking task cut by its block's Domain deadline fails
  with `the Domain's deadline expired`, not `awaited task failed` (#2048)
* A `select`'s `timeout 0:` arm polls on both backends (the VM waited as for no
  timeout); a negative or over-2^32-1 ms duration faults natively too
  (soundness)
* A shared or served collection store whose value reads the same collection
  (`v = d[k]` then `d[k] = v + 1`, through a branch or round a loop too;
  `d[k] = d.get(k, 0) + 1` on a `served Dict`) warns that it loses updates:
  write `d[k] += 1` or `with d.transaction():` (soundness) (#1992)
* A repeat, `ljust`, `rjust`, `center` or `zfill` whose result passes 2^31-1
  elements or bytes faults `out of memory` before allocating, on both backends
  (soundness) (#1970)
* `@derive[json]` decodes an absent member into the field's declared default, so
  a struct-, sum- or `T | None`-typed field with a default no longer reads None
  (#2045)

**Language: newly refused**

* A `match` pattern that names a type is refused (`case A:` captured every
  value: write `case A():`, or `case Pos as p:` for a refinement), as are a bare
  name spelled like a member of the subject's enum (`case RED:`) and, anywhere
  but the last arm, an unguarded capture, `_` or a pattern that takes every
  value (soundness) (#1938, #1959, #1980)
* A struct satisfies a protocol only when each method's annotations match the
  slot's in full (an optional's inner type, type arguments, function types,
  `mut`, effects, `shared`, Array extents): `-> str | None` no longer fills an
  `int | None` slot (soundness) (#2108)
* A spawn's `*args` / `**kwargs` holding a File or Socket is refused (soundness)
  (#1944); an Array row range `a[lo:hi]` is a view as mutable as `a`, so passing
  one of an immutable Array to a `mut` parameter is refused (soundness) (#1721)
* `parallel for` refuses what no backend ran: a `return`, `fail` or `!` in its
  body (#1741, #1744), a captured kind it cannot lower, naming the variable
  (#1874), a result of rank 3 or more, a count that disagrees with the result,
  over 14 captures, a result named like the enclosing loop's variable (#1887),
  and a task-per-iteration body over more than 65,534 iterations (#1742)
* The language's fixed limits are one table checked at the source: at most 32
  `select` arms, 32 defer blocks armed at once, 32 method parameters and 32
  lambda captures; one backend alone used to refuse a program over one (#1875)
* Refused at the declaration: a sum listing one struct twice (#1749); a `const`
  named like a task or struct of its module or one it imports by name (#1694)
* A struct `P | None` as a Set element or Dict key, or a literal `None` there,
  is refused (#1862); lending a Socket field to a spawned task is refused when
  its struct's producer may store one Socket into two holders (#1688)
* A statement macro assigning the loop variable it is given (`@reset(i)` in
  `for i in ...`), or a nested loop target, is refused like the assignment
  written out (#1886, #1887)
* A literal 0 or negative value for a stdlib timeout the call faults on
  (`io_timeout`, `total_timeout`, `request_timeout`, `ask_timeout`,
  `message_timeout`, the `pq` timeouts, `run_timeout`) is a compile error; the
  mark is the new decorator `@positive[param, ...]` (#2036)
* `.copy()` of a `zlib.Deflater` or `Inflater`, or anything holding one, is a
  compile error (the copy shared the stream), as is `@export` of one; the new
  struct decorator `@nocopy` marks such a type (#2151, #2159)
* Only a standard module may declare `@native` (#2136)

**Macros at compile time**

* Security: a procedural `@macro` cannot reach outside the program while it
  runs: IO, `print`, `exit`, `@extern` calls and every registry row touching
  files, network, processes, clock, entropy or the environment are refused,
  through a task value or a dunder too, and so is `id()` (#2138, #2141)
* Security: a name a procedural macro mints must be one identifier, and an
  `@extern` key only the C text it names; such text was pasted into the emitted
  C (#2140)
* Security: a compile is held to one memory budget, 256 MiB by default (64 under
  `--profile=hardened`, none under `trusted`, `--macro-memory-mb`): macro runs
  and output, template clones, const clones, re-checked default arguments,
  struct field defaults, refinement predicates per `case` arm and defaults per
  tail call. A 10 KB source could exhaust the machine's memory, `--outline`
  included (#2142, #2166, #2208, #2217)

**Standard library**

* The standard module `velo` is now `velo.core`; `import velo` works with a
  deprecation warning until 0.2.0 (#1362)
* `regex`: every call that compiles or matches is fallible (`search` is
  `bool ! RegexError`, `Regex.search` `Match | None ! RegexError`, ...), and a
  match past its step budget (`max_steps=`, 2^25 plus 8 a byte) is a RegexError
  instead of holding its thread (#1929), and an undefined escape (`\p{L}`,
  `\1`, `\A`) is refused where it matched the plain letter (#1765); `sed`
  spends one budget per `s` command and line (`regex.step_budget`) (#1965)
* Security: `regex.compile` refuses a program past 65536 instructions
  (`max_program=`) before nested bounds expand (#1929)
* `regex`: a NUL byte in the subject is an ordinary byte, as in Python; C:
  `velo_regex_run_n` and `velo_regex_run_create_n` take the text with its length
  (#1961)
* `subprocess.wait` and `subprocess.call` answer an `Exit` (`Exited(code)`,
  `Signaled(signal)`, `TimedOut()`) instead of an int (#1537)
* `subprocess.run` caps each captured stream at 64 MiB (`max_output=`; IoError
  1413), `fs.read_file` takes `max_bytes=`, and `run_timeout` is `int | None`
  (None, the default, no limit; 0 faults) (#1976)
* `logging` cuts a message past 16 KiB (`basic_config(max_message_bytes=0)`
  turns it off) (#2021); `json.serialize` faults past `max_depth` (512) instead
  of running the stack out (soundness) (#1727)
* Security: `html.render` escapes a `script` or `style` a browser does not read
  as raw text (inside `svg` or `math`, below `textarea`, ...:
  `<svg><style><img onerror=...>` ran script) and faults where a browser leaves
  foreign content (#1921); it writes a carriage return as `&#13;` and NUL as
  U+FFFD, and faults on `svg` or `math` below a `select`
* `sqlparse` refuses a `$N` too large for an int (#2017); `model.save` writes
  `.safetensors` (`model.load` reads either; `save_vtm` writes the text format)

**Networking defaults**

* Security: `http.serve` and `serve_ready` close a kept-alive connection after
  100 responses (`max_conn_requests=`, 0: none), the last saying
  `Connection: close`: one client could grow the server's memory with every
  request; keep-alive benchmarks now reconnect every 100 requests
* Security: the `http` servers bound a request's head and body with
  `request_timeout` (30 s) and a kept-alive wait with `idle_timeout` (20 s)
  (#1958), and hold at most `max_open` connections, by default half the
  descriptor limit (`os.fd_limit()`) (#1957)
* `http.mount` answers `504` after `ask_timeout` (30 s) (#24) and `503` +
  `Retry-After: 1` past `max_queue` (1024) waiting calls (#2020)
* `httpclient` sends `Accept-Encoding: gzip` and hands back a reply decoded,
  under `max_response_bytes` (`decompress=False`) (#2091); it takes
  `total_timeout` (300 s) (#1973); `timeout_ms` is `io_timeout` in `httpclient`
  and `websocket`, with no deprecation window
* Security: `httpclient` refuses a chunked trailer over 64 KiB (#2023), over
  262144 data chunks (#2010) and over 16 interim replies (#1948); `ws_recv`
  takes `message_timeout` (60 s), `max_control_frames` (64) and `close_timeout`
  (5 s), refuses a message in over 1024 frames, `ws_recv(closing=True)` returns
  only the peer's Close, and `ws_connect`'s `io_timeout` bounds the whole 101
  head (#1974, #1947)
* Timeouts take ms or None (no deadline) and 0 polls: `write_timeout=0` polls
  instead of meaning none, `timeout=0` on `sock_read`, `accept`, `connect` and
  the TLS calls polls instead of faulting, and `request_timeout=0` and
  `io_timeout=0` fault (#2004)
* Security: `sock_write`, `sock_write_bytes` and `sock_send` park on
  writability, and they and an untimed `write_tls` give up after 30 s without
  `timeout=`; a task that writes carries the `parks` effect, and a generator,
  `__str__`, `__eq__` or `__hash__` body cannot write to a socket (#1972)
* An untimed `connect` gives up after 30 s (IoError 1508; `timeout=None` waits),
  past 256 waiting lookups fails at once (IoError 1510), and TLS refuses
  renegotiation (#1975); the untimed `accept(s)` returns `Socket ! IoError`
  (#2028)
* `pq.connect` takes `connect_timeout` (30 s) and `statement_timeout`, which
  replace `PGCONNECT_TIMEOUT` and `PGOPTIONS`; a conninfo naming
  `connect_timeout` faults unless `connect_timeout=None` (#2022)

**Files and sessions**

* `cd` and `os.chdir` follow POSIX search permission: under `--file-root` an
  unsearchable directory is refused, and on macOS an execute-only one is entered
  (#2205); a directory more than 128 levels deep is refused where the session
  text is joined (a file root, a World overlay, macOS), not named wrongly
  (#2212)
* The shell's `cd` is physical, as `os.chdir`: unrooted, `cd ..` reaches the
  real parent, and a directory the user may not search is refused (#2199)
* Under `--file-root` on Windows a DOS device name segment (`CON`, `NUL.txt`,
  ...) is a sandbox refusal (1402) (#1582)

**C API, tools and generated programs**

* `velo`'s default log level is warning: a plain run no longer prints the
  engine's INFO notices (`--log-level info` brings them back) (#2118)
* A name the emitted C uses (`VELO_*`, C keywords, `int64_t`, `errno`, `free`,
  ...) is escaped as a local, parameter or field, and an `@export` mirror field
  so named is spelled with the escape (`free_`); `VELO_SUCCESS` as a local made
  native skip work (soundness) (#2145)
* The C supervisor (`include/velo/supervisor.h`, `VELO_TASK_FLAG_SUPERVISOR`) is
  gone: supervision is the `supervise` stdlib (#74); the C JSON parser fails
  past 1024 open containers (`VELO_CONFIG_JSON_DEPTH_LIMIT`) (#2018)
* `velo --emit-exe prog.velo -o out` and the other modes that run nothing refuse
  an option written after the program file (exit 2), where it was dropped

### Security and hardening

* docs/hardening.md is a user's guide to the denial-of-service defences: each
  default bound, its knob and the error a program sees, the deliberate
  exceptions, the one timeout rule, and the settings for an internet-facing
  deployment and for a closed environment that wants speed (#2029)
* `velo --profile=hardened|default|trusted` (and `VELO_PROFILE`) names the run
  profile, which a program reads with `sys.profile()`;
  `velo --emit-exe --profile=` makes it the program's default. A profile moves
  the hash level and the macro memory budget (#2030)
* `velo --hash=fast|process|container` and `--hash-seed=<n>` (`VELO_HASH`,
  `VELO_HASH_SEED`, read by an emitted program too) set the hash-flooding level:
  `container` keys every dict and set apart, `fast` is unkeyed, and a long probe
  re-keys its container at every level; docs/security-hashing.md says what each
  protects (#1942)
* A `regex` match whose caller can park yields its scheduler thread every 65536
  thread-steps, so other tasks run and a cancel or `Domain` deadline stops it at
  its next yield; a `Regex` method still runs to its budget in one go (#1929,
  #1981)
* `http.serve`, `serve_ready` and `serve_tls` survive a connection flood past
  the descriptor limit: a timed `accept` that cannot take a peer returns
  `IoError` 1509 and the servers back off 100 ms, doubling to 1 s; the server
  used to die (#1946)
* A loop in a task whose only park is a `coop` loop's yield (a `parallel for`'s
  chunk driver) no longer opens a per-pass arena scope when its pass mints
  nothing; a `parallel for` on the VM runs about 25% faster
* The keyed int hash has no per-call branch on the hash level, and at
  `--hash=fast` a hand-written `__hash__` is used as it is (no post-mix), as
  before the per-process key, and `--hash=process` hashes as before. At the
  default `process` level the keyed benches stay slower than in 0.1.4 (native
  rows 24-27: +10% to +191% across Linux, Windows and macOS;
  docs/reports/0.1.5/vs-0.1.4.md)

### Language and checker

* Struct and enum methods take defaulted and keyword-only parameters, as tasks
  do (`def scaled(self, k: int = 2, *, add: int = 0)`), generic and parking
  methods included; a protocol signature declaring a default is refused (#2072)
* A struct with `def __next__(mut self) -> T` is iterable by `for`, and its
  `__next__` may park: `-> T` never ends, `-> T | None` ends at None; a named
  iterable is advanced in place, so a second loop continues where a `break` left
  it (#24)
* `case V as v:` tests for the struct variant `V` of a sum and binds the matched
  object itself (#1779), works on a protocol subject (#1808), and is an arm of a
  fallible result binding the error object (`case Bad as b:` over `T ! Bad`)
  (#1802)
* A `match` over a tuple is total when its unguarded arms cover every
  combination of its positions (#1995), and one over a sum is total with an arm
  per variant and `case None:` (#1840), so a task may end in it and a local
  every arm assigns is assigned after it
* Narrowing: a comprehension filter `if v is not None` narrows `v` in the
  element (#1804), and on a fallible optional (`int | None ! E`) a `case None:`
  arm narrows the trailing capture to the payload (#1805)
* Set elements and Dict keys may be tuples (compared position by position)
  (#1834), `int | None`, `bool | None`, `char | None`, `enum | None`,
  `str | None` or `bytes | None`, None a key of its own (#1830), and such a Set
  or Dict crosses a task and `.deepcopy()`s natively (#1880); `str(t)` of a
  tuple gives the text `print` writes (#1834)
* `x in xs` works on a List of an enum, of a struct that declares `__eq__`, of
  tuples and of lists (#1803); `@derive[hash]` on a generic struct builds
  `__hash__` per use (#1836)
* A `type` sum may name a variant through a module:
  `type Value = Keyword | color.Color`, matched with `case color.Color(...)`
  (#1695); a keyword construction can skip a struct field whose default is an
  enum member
* A pure function value is a channel element (`Chan[(int) -> int]`), its closure
  copied by its captures (#1832); a function value whose call can wait
  (`(int) parks -> int`) lowers natively (#984)
* A Socket field can be lent to a spawned task inside its Domain block
  (`spawn drain(p.stdout) inside d`), so a command's stdout and stderr drain in
  two tasks, and a call returning a struct or sum holding no handle may take
  such a Process (#1573)

### Concurrency

* The `supervise` module restarts crashed parts of a program: a `Supervisor`
  runs `Child` values by `ChildSpec` (`Restart.PERMANENT`, `TRANSIENT`,
  `TEMPORARY`; `Strategy.ONE_FOR_ONE`, `ONE_FOR_ALL`, `REST_FOR_ONE`) and gives
  up past `max_restarts` in a sliding `period`, so trees compose
  (docs/lang/supervise.md) (#74, #2076)
* `recv(ch, timeout=d)` returns `T ! TimeoutError` (`timeout=0` polls, None
  waits with no deadline), and `ask(ch, v, timeout=d)` returns
  `Resp ! TimeoutError`, a late reply dropped (#24)
* A `select` arm can receive from a channel: `case v = recv(ch):` beside `await`
  arms and a `timeout`, one recv arm per select for now (#2073, #24)
* The `periodic` module runs work once a period as a `for` loop
  (`for tick in periodic.every(10s):`, fixed rate or `rate=False` for fixed
  delay, a late tick collapsing the missed ones or `missed=Missed.CATCH_UP`),
  and on a `Schedule` (`Every(period)`, `Daily(hour, minute)`) through
  `periodic.ticker`; `tui.ticker` runs on it and no longer drifts (#24)
* The `time` module holds `time.sleep(duration)`, the same timer park as the old
  statement; `spawn time.sleep(d)` and `time.sleep` as a value run the module's
  task (#1984)
* `signals.Signal.USR1` (POSIX): a program may take SIGUSR1 on a channel, a
  server's "reopen your log" under logrotate; it is never a stop, one no channel
  hears is dropped, and a program that takes none keeps the default action
  (#2215)
* A `parallel for` over a long range splits past 256 iterations into at most 256
  contiguous chunks, one child each, so `range(100000)` no longer fills the task
  registry (#1733, #1745); a `coop for` / `coop while` yields once its slice has
  run 10 ms as well as after 1024 iterations (#1742)
* A `parallel for` with an unannotated result, or whose body reads a captured
  list, dict, set, tuple or pure function value, runs on both backends (it
  failed when run) (#1800)

### Automatic parallelism

* An Array comprehension over a `range`, `List` or `Array` whose element touches
  nothing (`r: Array[F64] = [f(i) for i in range(n)]`), and a List comprehension
  of int, float or bool taken whole, runs on several cores with no `parallel`
  keyword when the run has more than one (`--cores N`, `VELO_CORES`) and the
  work is over about 100 us: the same values bit for bit, the lowest index's
  fault with the sequential text (#2041)
* An Array comprehension fills the array directly in index order (it was
  refused), and a static-length target (`a: Array[F64, n] = [...]`, a rank-1
  Tensor) is filled in place, its count checked (#2041); `parallel for x in xs`
  over a `List` or `Array` runs on both backends, sharing a captured List of
  scalars (#2043, #2044)
* `velo --why-parallel prog.velo` prints whether each list comprehension is
  eligible or the first rule that keeps it sequential (`--json` too), and
  `--facts` gains a `touches:` row; docs/lang/ref-06 explains when it pays;
  `tools/cores_sweep.sh autopar` measures the speedup (#2041)
* `math.lgamma` no longer writes the process-global `signgam`, so a parallel
  comprehension may call it from several cores (#2067)

### Files, sessions and processes

* `fs.walk(p)`, `fs.glob(pattern)` (`*`, `?`, `[a-z]`, `**`) and
  `fs.remove_tree(p)` (never following a link), and
  `path.fullmatch(pattern, name)` without touching the disk (#1506)
* `fs.lock`, `fs.try_lock` and `fs.unlock` take an advisory whole-file lock
  (POSIX `flock`, Windows `LockFileEx`), waiting by sleeping so a cancel ends it
  at once; `fs.map_file(f, writable=False)` maps a file for `read_at` /
  `write_at`, and a file truncated under the mapping answers IoError 1400
  instead of a crash (#1506, #1794)
* `fs.temp_dir()`, `fs.make_temp_dir()` and `fs.make_temp_file()`,
  `path.home()`, `path.absolute(p)`, `fs.chmod`, `fs.readlink`, `fs.disk_free`
  and `fs.resolve(p) -> path.Path`, none reaching outside `--file-root` (#1506)
* `fs.read_file` of a FIFO whose writer is silent parks its task until the
  descriptor is readable instead of holding a file helper (#2019); on macOS a
  FIFO reader sees the end of the file when the last writer closes (it slept
  forever) (#2042)
* `subprocess.terminate(p)` stops a started command (SIGTERM, then SIGKILL after
  the grace; TerminateProcess on Windows) (#1362); `run` and `call` take
  `run_timeout=`, ending with `TimedOut()` and what `run` captured (#1537)
* The shell's `cd` is `os.chdir` on the shell's session: a program in a
  pipeline, a job, `$(...)` or a subshell, a program named `./prog`, a redirect,
  `open` and `edit` all use the session directory on every platform; a subshell
  has a session of its own, so its `cd` no longer leaks to its neighbours
  (#2199)

### Networking and web

* `sock_peer(s)` is a connection's peer address (`"203.0.113.7"`,
  `"2001:db8::1"`, an IPv4-mapped peer as IPv4, `""` with none), and the `http`
  servers hand it to the handler as `Request.client` (a new last field, default
  `""`); `http.truncate_ip` cuts an address to its /24 or /48 for a log (#2215)
* `http.compress_response(req, r)` gzips a text, JSON, XML, JavaScript, SVG or
  CSV response for a client that admits it, a pulled body as it streams, and
  `serve(..., compress=True)` does it for every response (opt-in: BREACH);
  `http.request_body_decoded` undoes a request body's gzip or deflate coding
  under `max_body_bytes`, and `httpclient`'s `compress_body=True` sends a
  request body gzipped (#2091)
* An accepted and a dialled TCP socket set `TCP_NODELAY`, so a keep-alive
  response written in pieces no longer waits about 40 ms for the peer's delayed
  ack (a three-chunk streamed response: 24.7 to 46840 requests/s)
* `http.response_csv(status, body)` answers a CSV text as
  `text/csv; charset=utf-8` (#1348); `pq.set_single_row_mode(conn)` makes
  `get_result` hand back one row per Result, so a caller can stop at N rows
  (#2027)

### Data formats

* The `csv` module (docs/lang/csv.md): `csv.reader`, `file_reader`,
  `feed_reader` and `socket_reader` answer rows through `next()` in bounded
  memory (81 MB in about 8 MB natively); `csv.parse`, `rows`, `dict_rows`,
  `writer` and `format_row` quote as Python does; a `csv.Dialect` with Python's
  presets; each error a `CsvError` at its file, line, byte column and record
  (#1348)
* `@derive[csv]` reads and writes typed rows (`csv.decode[T]`, `decode_rows[T]`,
  `bind[T]` with `T.from_csv` for a big file, `csv.encode`,
  `x.to_csv(dialect=d)`); `csv.sniff(sample)` finds a dialect and a header; the
  readers take `encoding=` (`LATIN1`, `CP1252`, `UTF16`) and `errors=` (#1348)
* 4500 generated cases agree with Python's `csv` but for three known departures,
  and all 11 csv-spectrum files with rows read as the suite says (#1348)
* The `toml` module parses TOML 1.1 into a static `Toml` tree (`get_str`,
  `get_int`, ... by key path), each refusal a `TomlError` reading
  `file:line:col: key: message`, and passes the toml-test suite (all 262 valid
  documents, all 467 invalid 1.1 ones refused); `datetime` gains `Date` and
  `Time` (#1597)
* `@derive[toml]` decodes a settings file into typed structs, enums and sums
  (`toml.decode[T]`, `toml.load[T]`; an unknown key suggests a spelling) and
  `toml.encode(x)` writes one; `toml.parse_doc` keeps a document byte for byte,
  its `set_*` and `remove` change only what they touch, and
  `toml.update[T](doc, x)` writes only what differs (#1597)
* The `settings` module merges field defaults, the system and user `<app>.toml`,
  extra files, `<PREFIX>_A__B` environment variables and `a.b=v` overrides into
  one typed value (`settings.load[T]`), each error naming its source;
  `settings.explain` and `dump` say where each value came from (#1597)
* The `xml` module reads XML 1.0 with namespaces into a static tree
  (`xml.parse`, a positioned `XmlError`), processing no DTD; `find`, `find_all`
  and the path accessors (`xml.get`, `get_str`, ... over `Cube/Cube[0]/@rate`)
  answer the elements themselves, and `for el in doc:` visits every element
  (#297, #1779)
* `xml.reader` and `feed_reader` read events in bounded memory; `xml.element`
  and `xml.render` build and write a tree escaped by construction,
  `xml.writer(f)` streams one (102 MB in about 3 MB); 671 of the W3C suite's 672
  judged not-well-formed cases are refused (#297, #1852)
* The `svg` module builds a drawing as typed values (shapes, text, paths,
  gradients, clip paths, `use`, a `css.Stylesheet`) and renders it through
  `xml`, the same bytes on both backends, faulting on a duplicate or missing id
  or a `use` cycle; `svg.to_html(d)` inlines it in a page; `css` knows the SVG
  presentation properties and `css.var` (#1922, #1923, #1924, #1925, #1954)
* The `markdown` module reads a CommonMark subset (ATX headings, emphasis, code,
  nested lists, block quotes, inline links and images, `+++` TOML front matter)
  into a typed `Doc` and renders it through `html` (`to_html`): every text
  escaped, no raw HTML, a link of any scheme but http, https or mailto rendered
  as its text, nesting bounded by `max_depth`, the rest linear (#2218)
* `datetime.date(...)`, `datetime.time(...)` and `datetime.datetime(...)` build
  a value or answer `ValueError` naming the field out of range (#2047);
  `datetime.zone_named`, `next_daily` and `wait_until` target a daily wall-clock
  time across DST changes (#24)

### Compression and cryptography

* The `zlib` module compresses and decompresses DEFLATE in its zlib, gzip and
  raw framings over a vendored zlib 1.4: `zlib.compress` / `decompress` (capped
  at 64 MiB by default), `crc32`, `adler32`, and the streaming `deflater()` /
  `inflater()`, answering at most 64 KiB at a time, so a decompression bomb
  costs one slice; `max_output` and `max_ratio` end one with a `ZlibError`
  (docs/zlib-design.md) (#2091)
* The `gzip` module reads and writes gzip streams over a File or Socket in
  bounded memory: `gzip.file_reader(f)` and `socket_reader(s)` answer 64 KiB
  slices or lines, so a 1 GiB `.csv.gz` streams through csv's fed reader in a
  few MiB; `gzip.writer(f)`, `socket_writer(s)`, `compress` and `decompress`;
  gzip(1) and Python read velo's members and velo reads theirs
  (docs/lang/zlib.md) (#2091)
* The `sodium` module over a vendored libsodium 1.0.22: a `SecretKey`'s bytes
  live in a sensitive array zeroed when its memory is given back (`wipe()` at
  once); `encrypt` / `decrypt` (XChaCha20-Poly1305), `secretbox`, Ed25519
  signing, `box` / `seal` and key exchange (PyNaCl's bytes), no call taking a
  nonce; a small-order or non-canonical public key is refused at import
  (docs/lang/sodium.md) (#2171)
* `sodium` hashes passwords with Argon2id (`hash_password`, `verify_password`
  refusing a stored hash that asks for more than 1 GiB, 8 passes or 1 lane,
  `needs_rehash`), derives keys (`KdfKey`), and streams with secretstream
  (`encryptor` / `decryptor`, a stream `@nocopy` and move-only); Argon2 runs on
  the offload pool; `bench/sodium/` measures it against PyNaCl; a binary that
  ships it carries `LICENSES/ISC.txt` (#2171)
* `hashlib` gains BLAKE2b, SHA-256 and SHA-512 under Python's names
  (`blake2b(data, *, digest_size=64, key=, salt=, person=)`, `sha256`, `sha512`,
  the `_hex` twins, a streaming `Hasher` with `wipe()`); `sodium.generichash`
  takes its key as a `SecretKey`; `secrets` gains `token_bytes`, `token_hex` and
  `compare_digest` (#2171)

### Images and tensors

* The `image` module holds a raster as `Image`, `Image16` or `ImageF32` over an
  H x W x C `Tensor` shared with no copy (docs/lang/image.md); PNG decode and
  encode (16-bit kept, equal images giving equal bytes, the AI tools' text
  chunks in `img.meta`) over the vendored stb_image, bounded by `max_pixels`,
  `max_bytes` and a decoder memory budget (#1653)
* `image` ops answer a new image: `crop`, `flip_h`, `flip_v`, `rotate90`,
  `swap_rb`, `convert(channels)`, `to_u8` / `to_u16` / `to_f32`, `to_linear` /
  `to_srgb`, `resize(w, h, filter=)` (Pillow's antialiased BILINEAR);
  `image.to_tensor` / `stack` make a model's normalised F32 input and
  `from_tensor` / `from_batch` turn its output back; a program importing `image`
  carries Pillow's MIT-CMU notice (#1653)
* `image.decode_bundle` / `encode_bundle` read and write an AI bundle: one PNG
  whose private `veLY` chunks hold named layers (a depth map, a mask) as nested
  PNGs, every viewer showing the main image, held to `max_layers` and a pixel
  budget; `image.parse_a1111` and `a1111_parameters` read and write
  AUTOMATIC1111's `parameters` text (docs/ai-container-design.md) (#67)
* Tensor kernels on both backends, checked against torch:
  `softmax(axis=k, causal=c)`, `gelu()` (exact and `approximate="tanh"`), `erf`,
  `layer_norm`, `rms_norm`, `max`, `argmax`, `top_k`, `normalize`, `take(ids)`
  (the embedding lookup), `matmul` of a rank-1 vector, and numpy's broadcast of
  a rank-1 tensor onto a rank-2 one (#956, #1706)
* Elementwise tensor kernels, fused like `exp()`: `sqrt`, `log2`, `log10`,
  `log1p`, `expm1`, `exp2`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `sinh`,
  `cosh`, `floor`, `ceil`, `trunc`, `rsqrt`, `square`, `sign`, `round`, `silu`,
  `softplus`, `abs` (a domain error IEEE's, not a fault); `**`, `//`, `%`,
  `maximum` and `minimum` as tensor operators; `reshape[-1]()`, `flatten()` and
  `tolist()` (#1889, #1890, #1891, #1892, #1895)
* `@grad` differentiates `t.mean()`, `t.sum(axis=k)`, `t.mean(axis=k)` and the
  rows `erf`, `gelu`, `sqrt`, `log2`, `log10`, `log1p`, `expm1`, `exp2`, `sin`
  and `cos` (#1896); `examples/safetensors_train_roundtrip.velo` trains XOR,
  saves and reloads it
* `U16`, an unsigned 16-bit storage format for `Array` and `Tensor` (#1653); a
  run-time length of 0 makes an empty Array or Tensor that follows numpy (#1844)

### Native backend

* Now lowered natively, where each ran on the VM: parking calls in
  comprehensions, comparison chains, store targets and Domain deadlines, a
  `coop for` over a channel, a `__str__` answering a request-channel call,
  `print` under `pipe()`, a protocol value crossing a task when another
  implementor holds a File, Socket or Chan (refused per value at run time), and
  a program with an unused parking task (#1800); a `match` literal of the other
  kind than its subject (#1799)
* Also native now: a lambda in a struct method or holding a comprehension
  (#1801); a `!` element in a comprehension, a store through a nested indexed
  receiver, a dict comprehension holding a comprehension (#1814); a parking task
  matching a sum it only copies out of (#1826); a File `write` nested in an
  expression under `pipe()` (#1838); a call through a function value converting
  its argument or result (#1861, #1930); a task or lambda passed to a task that
  spawns it (#1996)
* Also native now: a waiting protocol method returning None (#74); a
  `main -> int ! A | B` (#1843); a sum-with-error result (#1537); `d.popitem()`
  over an optional, tuple or sum (#1935); a `!` in a field or subscript store
  (#987, #1781); a `None` or struct-valued comprehension (#1396); a rebound
  spawn-future name (#492); channels in containers (#1492); keyword forwarding
  to a parking task (#2091)
* Native code rounds every `a * b + c` the way the VM does, product first, under
  every compiler velo's builds drive (`velo/lang/fp_contract.h`,
  `-ffp-contract=off`), and a tensor kernel's sums round each product under
  clang and MSVC, so a cancelling sum agrees with the VM bit for bit on an FMA
  target (#1983, #1982). The price is the fused multiply-add an arm64 compiler
  would otherwise use: a float-heavy native loop on Apple silicon runs up to
  about 28% slower than in 0.1.4 (bench row 7, mandelbrot, on an M6); x86
  builds without `-march` never used it. An opt-in for programs that trade
  parity for speed is planned (#2232)

### Performance

* A dict or set probe reads no index header word to learn whether the index
  is keyed until the process holds a keyed index (the `container` hash level,
  or a body the probe guard re-keyed): struct-keyed set and dict bench rows
  24 and 27 run 2 to 4% faster on the VM; compiled code measures the same as
  before (#2242)
* `html.render` on an ordinary page skips the svg and math namespace model it
  does not need and scans text for escapes only at bytes that may need one:
  rendering a 10,000-row table on the VM (bench row 36) takes 11% longer than
  in 0.1.4 on Linux (within its noise), 26% on Windows and 19% on macOS
  (docs/reports/0.1.5/vs-0.1.4.md; #1921, #1968)
* Sensitive arrays cost a program that holds no secret one branch on an
  arena rewind or grow: the wipe is kept out of line, so a rewind-heavy loop
  on Apple clang (arm64) is back to 0.1.4's speed (#2171, #2235)
* Memory: a loop in a parking task or method called rather than spawned, a loop
  changing outer data only through a receiver or field path, and a loop in a
  struct method give their per-pass memory back each pass: 100,000 passes of
  1.4 KB scratch went from 156 / 146 MB (VM / compiled) to 13 / 3 MB, and over a
  hundred more stdlib and app loops rewind (#1756)
* Memory: a loop carries up to eight replaced `str` fields across its passes
  (past it, rule `carry-cap`), through a receiver's method, a field of a field,
  a factory-built receiver or a `mut` parameter's parking method: a pull reader
  fed 60 MB peaks at 3 MB natively and 13 MB on the VM, not 65 and 72 (#1798,
  #1854, #2070, #2074, #2098, #2102, #2104, #2107, #2121, #2122)
* Memory: a loop that awaits, receives or spawns into a future frees each pass's
  result at the next pass: 100,000 awaits of a 4 KB string went from 442 /
  504 MB to 16 / 5 MB (#1746, #1752, #1786, #2080, #2087); a request-table loop
  from 500 / 658 MB to 3 / 14 MB (#2006)
* Memory: the HTTP server gives back each keep-alive request's memory at the end
  of the request when the `Handler` may park (natively 13 KB a request for a
  12 KB body stayed until the connection closed) and when a handler renders the
  ok value of a matched fallible call with `str()` (#2156, #2153)
* Memory on the VM: a struct of scalars crosses a channel in an envelope of its
  own bytes (a million in flight: 550 to 114 MB) (#1792), and per-call regions
  fill the room an earlier call left (`xml.parse` of an 11 MB catalog: 387 to
  344 MB, and 683 back to 264 MB compiled) (#1790, #1791, #1795); `xml.reader`
  gives back each pass's events (210 to 14 MB) (#1852)
* A compiled program running a deep recursive parse in a loop no longer slows on
  the second pass (two scans of a 1 MB document: 21 s to 0.1 s, debug build)
  (#1757)
* A program compiles only the prelude declarations it can reach, so a small
  program's front end is back near 0.1.3's, about a third of 0.1.4's (#1734); a
  native helper storing through a `mut` parameter keeps into its caller's arena
  (#1736); `--emit-c` of the loop board is about 30% faster (#2058)
* `regex` is linear where it was quadratic: a global substitution over a long
  text (the subject is no longer copied or measured) (#1961) and `regex.compile`
  of a long alternation (32000 branches: 0.8 s to 2 ms) (#1939)
* `Set.clear()`, `Dict.clear()` and the filtering set operators cost the entries
  held, not the capacity once grown to (#1778, #1847); the csv reader scans each
  record in C on both backends (a VM loop about 30% faster) (#1348)
* A task receiving an optional scalar or a struct with a `float` field is placed
  on any core (#1853, #1850); a `served Dict`'s owner watches its queue for up
  to 2 µs before it sleeps, so a quick client needs no wake-up (#1616)

### Platforms

* macOS: a parked socket write no longer blocks the scheduler thread on a full
  socket (macOS ignores `MSG_DONTWAIT`); a file truncated under a mapping is
  caught there too, where a page is 16 KiB (#1794)
* Windows: `--file-root C:\` (a drive root, and a UNC share root) no longer
  misreads the root's own location; the C of a timed `recv` or `ask` compiles
  under MSVC (#2109); MinGW's `math.lgamma` takes turns (#2067)
* `__FILE__` in the runtime, the compiler and `velo --emit-exe`'s unit is
  repo-relative, so a binary is the same size in every clone (#2097, #2158)
* The runtime vendors a subset of libsodium 1.0.22 (ISC, every symbol
  `velo_sodium_*`), checked by 60 of upstream's own tests on Linux, macOS, MinGW
  and MSVC (#2171); `docs/vendor.md` inventories every piece of vendored or
  derived third-party code (#2161)

### Tools

* `bench_lang_eval` asks macOS for user-interactive QoS on its own thread and
  on the native column's driver (a child process takes none from its parent), so
  a timed engine row is less likely to run on a slower core tier (the Apple M6
  has three) (#2236)
* `apps-velo/ide.velo`, velo-ide, a terminal IDE: the shell's editor above one
  or two `velo --shell` strips in colour (F2, `[ide] two_shells`), Ctrl-T to
  move the keys, F5 to run the buffer, F6 to build it native and run it, Ctrl-L
  to redraw; build it with `velo --emit-exe -o velo-ide apps-velo/ide.velo`
  (#1362)
* The shell's `edit` saves with Ctrl-S and has nano's cut buffer (Ctrl-K, Alt-6,
  Ctrl-U); its editor is the standard modules `velo.syntax` and `velo.editor`,
  which a program can embed (`Editor.render(area, buf)`), over the language's
  line lexer, now in the runtime; `tui.ansi_spans` and `tui.ansi_style` read
  coloured output (#1362)
* `velo --shell`'s prompt is `[shell] prompt` of `velo.toml`
  (`/etc/velo/velo.toml`, then `~/.config/velo/velo.toml`), read through the new
  standard module `velo.conf`; `VELO_CONFIG=<path>` or `none` overrides (#1362)
* A full-screen program (`tui`, velo-ide, `edit`, `top`) holds the runtime's
  diagnostics while the alternate screen is up and writes them once it leaves,
  so a warning no longer scrolls the screen (#1362)
* `--why-not-native` declines a lambda calling a parking method in its own words
  (#1871); `--why-not-rewind` judges a native program on the unit the native
  backend lowers; `--callers` and `--uses` name the declaration a parallel
  comprehension or `parallel for` was written in (#2054)
* `apps-velo/bible/` is a Bible search app over HTTP (a search page, a chapter
  view, a JSON API) on an index exported from a torch checkpoint by
  `tools/bible_export_index.py` (#956)
* The source tree is published on GitHub, exported by `tools/public_tree.sh`;
  `CONTRIBUTING.md` covers the build, the tests, issues and the engineering
  rules (#1166)
* velolang.org's server is a velo program, `apps-velo/site/site.velo`, built
  `--profile=hardened` on the stdlib's HTTP and HTTPS servers with no proxy and
  deployed by `tools/site_deploy.sh` (the site's content lives in a repository
  of its own). It keeps an access log (`site --access-log FILE`, nginx's
  combined format, the client cut to its /24 or /48, reopened on SIGUSR1) that
  stays flat however long it runs; it bounds what clients hold (ten responses
  per kept-alive plain connection, 4000 open connections); and it ends a silent
  or slow client sooner: 10 s for a request (the TLS handshake included) and
  each read, 5 s between requests on a kept-alive connection, 30 s for writes
  (#2189, #2215). It names itself (`Server: velo`, no version) and serves a
  leading `/.well-known/` (RFC 8615), so the site can publish a
  `security.txt`; every other dot file or directory stays a 404 (the ACME
  route aside)
* `apps-velo/site/sitestats.velo` turns the site's access log and its
  rotations (`.1`, `.N.gz`) into the owner's private statistics: a short
  summary and, with `--out`, a self-contained HTML report of requests and
  estimated visitors per day, top pages and 404s, sources by host, and bots
  against humans with response sizes and times (p50, p99) (#2237)

### Fixes

* VM/native divergences: the C backend ran a `match`'s arms on a zeroed subject
  when the subject faulted (a `case s:` over a faulting `T ! E` segfaulted)
  (#2115); a sync call of a parking task bound to a wider type read the result
  unconverted natively (#1869); a fused integer chain narrower than I64 did not
  wrap each intermediate (#1964); a fault message over 104 bytes was cut
  natively only (#1775)
* The VM compiles a loop whose carried binding is first written after a `break`
  / `continue` edge (it failed with an internal error) (#2095); a `T ! E` result
  bound with `!` to a `T | None` local, two loop variables sharing a long prefix
  and a name past 150 characters no longer make C that does not compile
* A native `@extern` call or coroutine spawn whose argument cannot be copied for
  want of arena memory is skipped and faults, as on the VM, instead of running
  on a stand-in (#2031, #2049); a list or str repeat past the cap reports its
  statement position natively (#1991)
* Macros: hygiene renames a Domain's name with a template local of the same name
  (#2053); reflection keeps a `match` naming an imported sum's variant (#2066);
  a fault in a derived field default names the field's line (#2050); a derive
  refuses an import alias spelled like a name its code uses (#2065)
* A crossing refusal names a generic satisfier as the program spells it
  (`G[int].c`), never by an internal symbol (#1865)
* Files: `fs.make_dir(path, parents=True)` no longer loops forever over a name
  the host cannot make (#1604); `os.chdir` of a short relative name from a cwd
  near the path limit works (#2203); under `--file-root` on Linux a call no
  longer fails when a rename races a `..` in its path (#2108)
* A name lookup queued behind hung ones is no longer stranded when starting a
  helper thread fails (#2093); a parked socket write no longer leaves its
  descriptor non-blocking when cancelled (#1986)
* The slice watchdog no longer warns about a long slice when no other task was
  runnable on that scheduler (#1719); the IDE's F6 works with a long temp
  directory path (macOS's `$TMPDIR`)
* Processes: on Linux the launcher reads SIGCHLD from a signalfd instead of a
  handler, so a ThreadSanitizer build whose launcher started while another
  thread ran no longer leaves an ended child unreaped and its `wait` or `call`
  parked for good (#2247, #1701)

## Earlier releases

Each earlier release's notes, unchanged, in a file of its own:

* [0.1.4](docs/news/0.1.4.md)
* [0.1.3](docs/news/0.1.3.md)
* [0.1.2](docs/news/0.1.2.md)
* [0.1.1](docs/news/0.1.1.md)
* [0.1.0](docs/news/0.1.0.md)
