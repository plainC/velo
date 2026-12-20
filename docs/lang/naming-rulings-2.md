<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Naming rulings, R200 onward

The numbered per-name rulings from R200 on, the continuation of
[naming-rulings.md](naming-rulings.md) (R100-R199), which holds the earlier
rows. [naming.md](naming.md) stays the NORMATIVE document: a ruling here binds
exactly as a rule there does. New rulings are appended HERE, numbered on from
the last row (`tools/finish_slice.sh prep` prints the next free number across
the three files). When this file nears 1500 lines, the next rows go to
`naming-rulings-3.md`, the same shape (`tools/check_naming_rules.sh` and the
prep read every `naming-rulings*.md`).

- **R200 — `http.serve`'s `max_open=` and `os.fd_limit()` (gitea #1957,
  docs/dos-census.md DEC-DOS-2 (a)).** `max_open: int` on `serve`,
  `serve_ready`, `serve_tls` and `serve_ready_tls` bounds the connections
  OPEN at once, beside `max_conns` (accepts over the server's life): the
  `max_<noun>` shape of `max_conns`, `max_body_bytes` and `max_queue`,
  `open` the state it counts (`max_conns` already names the accepts, so
  `max_connections` would blur the two). `0` is unbounded (DEC-DOS-0, the
  `max_conns=0` spelling). `os.fd_limit() -> int` reads the process's
  descriptor limit (soft `RLIMIT_NOFILE`; unlimited on Windows): `fd` is
  the POSIX word, and R44 (no descriptor reaches a program) is untouched
  because this returns a count, not a descriptor; `limit` the rlimit word
  without POSIX's `RLIMIT_` spelling; a function, not a constant, because
  the limit can change while the program runs. Enforcement: review; pinned
  by test_lang_codegen_dos (http_max_open, http_max_open_tls, os_fd_limit).

- **R201 — `http.serve`'s `request_timeout=` and `idle_timeout=`,
  `default_request_timeout_ms`, `default_idle_timeout_ms` (gitea #1958,
  docs/dos-census.md DEC-DOS-3 (a), DEC-DOS-4 (a)).** R52's and R195's shape
  for a duration keyword named for what it bounds, in milliseconds without a
  unit suffix (`read_timeout`, `write_timeout`, `drain_timeout`):
  `request_timeout` bounds one whole request (head and body),
  `idle_timeout` the wait between kept-alive requests (at most
  `read_timeout`). Both on `serve` and
  `serve_ready`; `serve_tls`/`serve_ready_tls` take `request_timeout` only
  (their connections serve one request). The defaults are module constants
  beside `default_read_timeout_ms`, in its `default_<keyword>_ms` spelling.
  Enforcement: review; pinned by test_lang_codegen_dos
  (http_request_idle_timeout, http_request_timeout_tls).

- **R202 — `--hash=fast|process|container`, `--hash-seed=<n>`,
  `VELO_HASH_SEED`, `VELO_HASH` (gitea #1942, docs/hash-flooding-design.md,
  DEC-HASH-3 (a), DEC-HASH-5 (a)).** The keyed-hash settings. `--hash=`
  takes the level as a lowercase word, the `--<noun>=<word>` shape of
  `--log-level=`; the words name what the key covers: `fast` (no key, the
  same values in every run), `process` (one key per process, the default)
  and `container` (one key per dict or set). `--hash-seed=<n>` and
  `VELO_HASH_SEED=<n>` fix the key from a decimal seed in [0, 2^64)
  (PYTHONHASHSEED's role); an empty value is unset. Each variable is its
  option's name by cli_options.spec's rule (`--log-level` /
  `VELO_LOG_LEVEL`); `VELO_HASH` also overrides an emitted app's build-time
  `--hash=` default at run time. `VELO_HASH_SEED` shipped with H1/H2, the
  rest with H5. The C API (velo/hashkey.h) keeps the header's
  `velo_hash_` stem: `velo_hash_set_level(level)` changes the level after
  startup (the shape of `velo_log_set_destination`), and
  `velo_hash_set_build_level(level)` sets an emitted program's build-time
  level, which yields to `VELO_HASH`. Enforcement: review; pinned by
  test_hashkey and the hash_seed_* / hash_key_* / hash_option* /
  hash_level_baked_* system rows.

- **R203 — `sock_write`'s default deadline and `timeout=0` (gitea #1972,
  docs/dos-census.md DEC-DOS-5 (a)).** No new name: R58's `timeout=`
  keyword keeps its spelling and gains two meanings. Omitted, it is 30 s
  (`VELO_LANG_SOCK_WRITE_DEFAULT_TIMEOUT_MS`, the value of
  `http.default_write_timeout_ms`, so the raw call and the HTTP writer agree);
  `timeout=None` parks with no deadline, `timeout=0` POLLS (DEC-TIMEOUT-1 (a);
  io_timeout.h), for the five writes and, since #2004, every socket and TLS
  read, accept, connect and handshake, each also taking an `int | None`;
  `http`, `httpclient` and `websocket`'s timeout knobs take the same rule
  (#2004; `request_timeout`, `httpclient`'s and `ws_connect`'s fault on 0,
  `drain_timeout` stays an int; counts such as `max_open=0` keep 0 = none). A
  timed-out write may have sent a prefix; a negative value faults.
  Enforcement: review; pinned by test_lang_codegen_dos (sock_write_parks,
  sock_write_poll, read_timeout_rule, connect_timeout_rule).

- **R204 — `recv(ch, timeout=d)` and the prelude `TimeoutError(waited)`
  (gitea #24, docs/periodic-tasks-design.md DEC-PT-1 (a), DEC-PT-2 (a)).**
  `timeout` is R52's keyword (the socket family's), a duration in
  milliseconds; with it `recv` returns `T ! TimeoutError`, without it `T` as
  before. `TimeoutError` is Python's name and the `*Error` suffix of the
  error structs; one prelude struct for every channel wait (`ask`'s comes
  next), not a name per operation. Its one field `waited: int` is the
  timeout waited, in ms (R195 keeps the unit out of duration names). It
  departs from the `{<first>, code}` pair of `IoError`/`ValueError` on
  purpose: their `code` tells apart the many failures one builtin can have,
  while a TimeoutError has one cause, so a `code` would always hold the same
  value; and its first field is the `int` a program logs ("stale after N
  ms"), not a `str` detail (naming.md's ambient-error paragraph lists it). Not `subprocess.TimedOut`
  (R195), which is a way a command ENDED, an `Exit` variant. Enforcement:
  the checker; pinned by test_lang_typecheck_io_handles (timed_recv_*) and
  test_lang_codegen_chan_domain (timed_recv_*).

- **R205 — the dunder `__next__` (gitea #24, docs/periodic-tasks-design.md
  DEC-PT-10 (c), DEC-PT-11 (a), section 4.4).** Python's name for the step
  of an iterator: `def __next__(mut self) -> T` makes a struct iterable by
  `for`, and the checker desugars the loop into a `while` over the call.
  It takes `mut self` (it advances its receiver, as `__setitem__` writes
  its own) and it is the one dunder that may park: a parking METHOD where
  R11 keeps I/O and concurrency free functions, by the PT-10 (c) ruling.
  The return type says when it ends (`-> T` never, `-> T | None` on None),
  so no `StopIteration` and no `Next[T]` sum is named. Python's two-step
  `__iter__` returning an iterator is not taken: `__iter__` stays the
  list-returning dunder, and a struct with both is refused. Enforcement:
  the checker; pinned by test_lang_typecheck_operators_dunders
  (next_iter_*) and test_lang_codegen_periodic (next_iter_*).

- **R206 — `supervise`: `Child`, `ChildSpec`, `Restart`, `Strategy`,
  `Supervisor`, `supervise.run` (gitea #74, docs/supervision-lang-design.md
  section 4).** R2/R4/R9 shapes; the members are OTP's words (`PERMANENT`,
  `TRANSIENT`, `TEMPORARY`, `ONE_FOR_ONE`). `ChildSpec`, not `Spec`
  (`argparse.Spec` exists). `run` is the protocol's method and the module's
  entry task (a method cannot be spawned). `period` is ms without a unit
  suffix (R52). Field order is the design's: `ChildSpec(child, restart,
  name)`, `Supervisor(name, children, strategy, max_restarts, period,
  control)` (a keyword construction may skip a field with an enum default).
  Enforcement: review;
  pinned by test_lang_codegen_supervise and supervise_tests.

- **R207 — `supervise.Control`, `supervise.control()`, `Supervisor.control`
  (gitea #74, DEC-SUP-14 (a)).** One handle on a running supervisor:
  `stop: Chan[int]` is R60's bare noun for a graceful-stop channel the
  caller sends on (`send(ctl.stop, 1)`, as `http.serve(stop=)`), so there
  is no `stop()` task; `counters: shared Dict[str, int]` with keys
  `restarts`, `gave_up`, `<child>.restarts`. `control()` makes a fresh one.
  Enforcement: review; pinned by test_lang_codegen_supervise.

- **R208 — `httpclient`'s `total_timeout` (gitea #1973, docs/dos-census.md
  DEC-DOS-10 (a)).** A keyword on `get`, `request`, `request_bytes`,
  `client_request`, `client_request_bytes` and `client_get` (last, after
  `ca`), and the last field of `ClientCall`: the bound on one whole request,
  connect to the reply's last byte (through a session, from when it takes the
  call), in ms, 300 s by default (`default_total_timeout_ms`). R195's and
  R201's shape, named for what it bounds with no unit suffix (the user's
  ruling DEC-NAME-R208; `timeout_ms` beside it is renamed separately). It
  takes `io_timeout`'s ruling (DEC-TIMEOUT-5 (a)): None is no total bound, 0
  or a negative value faults in the call. Enforcement: review; pinned by
  test_lang_codegen_dos (httpclient_total_timeout,
  httpclient_session_total_timeout, httpclient_total_timeout_zero_fault).
  Its sibling, renamed by the same ruling (DEC-NAME-R208B (b)): the per-step
  keyword of `httpclient` and `websocket`, formerly `timeout_ms`, is
  `io_timeout` (it bounds every connect, handshake, read and write), and so
  is `ClientCall`'s field; a clean break, superseding R83's `timeout_ms`
  clause. `default_timeout_ms` keeps R80's spelling, and `websocket`'s
  `default_recv_timeout_ms` / `default_send_timeout_ms` keep R83's.
  Enforcement: review; pinned by test_lang_codegen_dos
  (httpclient_timeout_zero_fault, ws_connect_timeout_zero_fault).

- **R209 — `websocket`'s `message_timeout`, `max_control_frames` and
  `close_timeout` (gitea #1974, docs/dos-census.md DEC-DOS-8 (a)).** Three
  keywords on `ws_recv` and `ws_recv_tls`, after `closing`, with the
  constants `default_message_timeout_ms` (60 s), `default_max_control_frames`
  (64) and `default_close_timeout_ms` (5 s). R195's and R201's shape, named
  for what each bounds with no unit suffix (main, 2026-12-04): a timeout is
  ms or None (no bound) under DEC-TIMEOUT-1, except that `message_timeout`
  faults on 0 like `request_timeout` (DEC-TIMEOUT-3: every message would be
  late) while `close_timeout=0` polls for a Close already there; a count's
  0 is no cap, as `max_conns=0`, and a negative one faults.
  `message_timeout` bounds one message from its first byte to its FIN
  (1008, `io_code` 1504); `close_timeout` the whole `closing=True` call,
  which drops data messages (main's ruling Q2 (a)). The client's 101 head
  takes `ws_connect`'s existing `io_timeout` as a total bound, no new name.
  Enforcement: review; pinned by test_lang_codegen_dos (ws_control_frame_cap,
  ws_message_and_close_timeout, ws_handshake_head_deadline, ws_tls_bounds,
  ws_recv_message_timeout_zero_fault, ws_recv_control_frames_negative_fault).

- **R210 — `subprocess.run`'s `max_output=`, `fs.read_file`'s
  `max_bytes=`, `fs.ErrorKind.TOO_LARGE`, `subprocess.default_max_output_bytes`
  (gitea #1976, docs/dos-census.md DEC-DOS-11 (a)).** Caps in bytes named
  `max_<what>`, as `max_message_bytes` and `max_conns`: `max_output` bounds
  EACH captured stream (64 MiB by default), `max_bytes` the file (0, the
  default, is none); 0 is no cap as for every count, a negative one faults.
  Past either cap the call fails with IoError 1413, `VELO_ERROR_FILE_TOO_LARGE`
  (the 14xx file category's next code), whose `ErrorKind` member is
  `TOO_LARGE` (UPPER_SNAKE like its neighbours, value 11). The default's
  name adds only the unit, `_bytes`, to the keyword, as
  `default_read_timeout_ms` does to `read_timeout`. `run_timeout`
  (R195) joins the timeout rule: `int | None = None`, None is no limit, 0 and
  a negative value fault (DEC-TIMEOUT-3's reasoning: a 0 would stop every
  command at once; main's ruling). Enforcement: review; pinned by
  test_lang_codegen_subprocess (subprocess_run_max_output, the run_timeout and
  max_output faults) and test_lang_codegen_file_api (fs_read_file_max_bytes,
  fs_error_kind_codes).

- **R211 — `logging.basic_config`'s `max_message_bytes=` (gitea #2021,
  docs/dos-census.md DEC-DOS-14 (a)).** A cap in bytes named
  `max_<what>_bytes`, as `max_body_bytes`: a record's message longer than
  it (16 KiB by default, also before any `basic_config`) is cut at a UTF-8
  character boundary and ends `... (N bytes cut)`; 0 is no cap, as for
  every count, and a negative one faults. Keyword-only, after `force`, like
  the rest of `basic_config`. C: `VELO_LOGGING_MAX_MESSAGE_DEFAULT`.
  Enforcement: review; pinned by test_lang_codegen_logging
  (logging_message_cap, logging_negative_cap_faults) and test_logging
  (test_message_cap).
- **R212 — `pq.connect` / `pq.connect_raw`'s `connect_timeout=` (gitea
  #2022, docs/dos-census.md DEC-DOS-15 (a)).** libpq's own keyword, kept:
  `timeout` is a hard keyword and cannot name a velo task parameter
  (R52/R195), and `connect_timeout` is the name a PostgreSQL user already
  knows. Milliseconds like every velo timeout, `int | None = 30000`, None
  is no bound, 0 and a negative value fault (DEC-TIMEOUT-3's rule); sent
  as libpq's whole seconds, rounded up, at least 2. Enforcement: review;
  pinned by the system rows lang_pq_timeouts and
  lang_pq_connect_timeout_zero.

- **R213 — `pq.connect` / `pq.connect_raw`'s `statement_timeout=` (gitea
  #2022, DEC-DOS-15 (a)).** PostgreSQL's setting name, kept for the same
  reason; `int | None = None`, None keeps the server's setting, 0 and a
  negative value fault; sent as `options=-c statement_timeout=N`.
  Enforcement: review; pinned by lang_pq_timeouts and
  lang_pq_statement_timeout_options.

- **R214 — `--profile=hardened|default|trusted`, `VELO_PROFILE`,
  `sys.profile()`, `velo_profile_*` (gitea #2030, docs/profile-design.md,
  DEC-PROF-9 (a)).** The run profile: one named set of denial-of-service
  defaults. `--profile=` takes the profile as a lowercase word, the
  `--<noun>=<word>` shape of `--hash=` (R202); the words are adjectives of
  the run ("a hardened run"), and `default` names the behaviour of a run
  that names none. `VELO_PROFILE` is the option's name by cli_options.spec's
  rule and also overrides an emitted program's build-time `--profile=`.
  `--profile` was weighed against `--posture=` and `--trust=` (a profiler
  reading in other toolchains) and kept; `strict|normal|fast` was rejected
  (`fast` collides with `--hash=fast`, one knob of the profile). The
  program's view is R7's bare getter `sys.profile() -> str`, with no setter.
  The C API (velo/profile.h) keeps the header's `velo_profile_` stem:
  `velo_profile_set`, `velo_profile_set_build` (yields to `VELO_PROFILE`,
  the twin of `velo_hash_set_build_level`), `velo_profile_current`,
  `velo_profile_parse`, `velo_profile_name`, `velo_profile_hash_level`,
  `velo_profile_read_env` (velo_hash_init's read of `VELO_PROFILE`), and
  in velo/hashkey.h `velo_hash_env_names_level`; the
  emitted define is `VELO_CG_MAIN_PROFILE`, the twin of
  `VELO_CG_MAIN_HASH_LEVEL`. Enforcement: review; pinned by test_profile and
  the profile_* rows of system_profile.

- **R215 — the stdlib module `time` and `time.sleep(duration: int)` (gitea
  #1984, DEC-SLEEP-1 (b)).** The `sleep <duration>` statement becomes a
  library call in a new module, Python's spelling: `import time`, then
  `time.sleep(50ms)`. `time` was free in the corpus (no identifier, field or
  module of that name). The parameter is `duration`, the word the docs use
  for what `sleep` takes (an int of milliseconds; `50ms` is one), not
  Python's `secs`. The task returns None. A statement-position call is lowered
  to the timer park itself (velo_ast_lower_time_sleep), so `sleep` stays one
  park on both backends; the module's real `task sleep` serves `spawn` and a
  function value. Enforcement: review; pinned by test_lang_codegen_time,
  time_tests and test_lang_typecheck_crossings_spawn's test_tc_time_sleep.
- **R216 — `d.cancel()`, the Domain's cancel (gitea #1985, DEC-SLEEP-3
  (a)).** The `cancel d` statement becomes a method-call spelling on the
  Domain's `as` name: `d.cancel()`, R7's verb-first method shape, the
  English verb the docs already used ("cancel the Domain"). A Domain name
  is still not a value; the checker reads a statement `<name>.cancel()`
  whose name is an open `with Domain() as <name>:` block's as the cancel
  statement, so the semantics (cooperative, bounds the work never the
  scope, the innermost Domain only; docs/lang ref-14) are unchanged. A
  local bound inside the block under that name is the newer name (its own
  `cancel()` runs); one bound before the block is refused as ambiguous; any
  other `.cancel()` is an ordinary method call. Enforcement: review; pinned
  by test_lang_codegen_cancel, test_tc_domain_cancel and every swept
  corpus case.

- **R217 — the `toml` module surface (gitea #1597, docs/settings-design.md
  T1, DEC-TOML-1..3 (a)).** Module name `toml` (R9: the format's own
  lowercase name, as `json` and `xml`). `parse(text, *, max_depth=128,
  file="") -> TTable ! TomlError` is R18's one entry point; it answers the
  root table, which a TOML document always is. The tree is the static sum
  `Toml = TStr | TInt | TFloat | TBool | TDateTime | TDate | TTime | TArr |
  TTable`, plus `TEntry(key, value, line, col, src)`: json's `J` prefix
  (R18) with TOML's own initial, and each variant named for the TOML spec's
  value type. It is `TTable`, not json's `JObj`, because "table" is the TOML
  spec's word for the construct and every TOML user meets it in `[table]`
  headers. `TInt` and `TFloat` stay apart (TOML types them by syntax, where
  JSON has one number). `TomlError(msg, file, line, col, key)` is one error
  for syntax and shape (DEC-TOML-7 (a)), unlike json's
  `JsonError`/`JsonPathError` pair: a settings user wants one
  `file:line:col` to fix. `get(v, path)` and `get_str` / `get_int` /
  `get_float` / `get_bool` are json's path accessors (R18's `get_*`
  shape), with the path in TOML's own key spelling (`server.port`,
  `servers[1].name`, `"a.b".c`), not JSONPath's `$.`. The constants
  `max_depth` / `max_file_bytes` are lowercase module constants (R3), as
  `subprocess.default_max_output_bytes` and `limits.int_max` are. Enforcement: review; pinned by test_lang_codegen_toml.

- **R221 — `datetime.Date` and `datetime.Time` (gitea #1597,
  docs/settings-design.md DEC-TOML-4 (a)).** `Date(year, month, day)` is a
  calendar date with no time and no zone, and `Time(hour, minute, second,
  microsecond)` is a time of day with no date and no zone: Python's
  `datetime.date` / `datetime.time`, with R2's CapWords for a struct, as
  `DateTime` already has. They are TOML's local date and local time.
  TOML's offset date-time is a `DateTime` with a `Fixed` zone (`Z` is
  `Fixed(0)`), and its local date-time is a `DateTime` with the `Naive`
  zone (R169). Field names are `DateTime`'s. Each has `isoformat()`, as
  `DateTime` does. The validating constructors are R227's.
  Enforcement: review; pinned by
  test_lang_codegen_toml.

- **R219 — `--why-parallel` (gitea #2041, DEC-AUTOPAR-14).** The report
  that prints, per list comprehension, whether it is eligible to run its
  elements on several cores or why it stays sequential:
  `comprehension: <task>@<line>: eligible: ...` or `... sequential: <rule>`,
  one JSON object per row with `--json` (`site`, `line`, `verdict`, `rule`,
  `calls`). A positive question, so it pairs with `--why-pinned` and
  `--why-not-rewind` rather than `--why-not-native`'s negative form
  (`--why-not-parallel` was weighed: most rows of a program that pays will say
  eligible). The C side is velo/lang/par_verdict.h's
  `velo_lang_par_trace`. Enforcement: review; pinned by the why_parallel_*
  rows of the query goldens.

- **R220 — the `touches` fact and effect (gitea #2041, DEC-AUTOPAR-14).**
  The `--facts` row `touches:` names what a call of a task or method can do
  that a concurrent copy of it could observe or disturb: `none`, or members
  in the order `io`, `chan`, `shared`, `tls`, `extern`, `clock`, `parks`,
  `writes`, `dynamic`, each with its first site, `io (print at 14:5)`. It
  reads as a verb, like `parks` and `mutates`; `effects` and `world` were
  rejected (the first is the function-type effect set, which `touches` does
  not join, the second names nothing). The C side is velo/lang/touches.h:
  `velo_lang_touches_t`, `velo_lang_touch_t` (`VELO_LANG_TOUCH_<MEMBER>`),
  `velo_lang_touches_create` / `_destroy` / `_of` / `_of_expr` /
  `_format`. No surface syntax: nothing annotates
  it. Enforcement: review; pinned by the facts_touches_* rows of the query
  goldens.
- **R218 — `@derive[toml]` (gitea #1597, docs/settings-design.md T2,
  DEC-TOML-5..8 (a)).** The derive target `toml` (R117's shape: the
  target is the format module's name). It mints `T.from_toml(v,
  strict=True)` and the generic call-site doors `toml.decode[T](text,
  strict=True, file="")` and `toml.load[T](path, strict=True,
  max_bytes=toml.max_file_bytes)`: json's `from_json` / `decode[T]`, plus
  `load[T]` because a settings file is read from a path. `strict` defaults
  to True, where json's is False (R117): an unknown key in a settings
  file is a typo to report (DEC-TOML-6). An absent key takes the field's
  default (DEC-TOML-5). `to_toml` / `toml.encode` are R222's (T4). Enforcement:
  review; pinned by test_lang_codegen_toml and
  test_lang_typecheck_toml_derive.
- **R222 — `x.to_toml()` and `toml.encode(x)` (gitea #1597,
  docs/settings-design.md T4, DEC-TOML-2 (a)).** R117's `to_json` /
  `json.encode`, for toml: `@derive[toml]` mints `x.to_toml() ->
  toml.Toml` on a struct, an enum (its member's string) and a sum (the
  variant's table with its `type` tag first), and `toml.encode(x) -> str`
  (also `toml.encode[T](x)`, a variant written as the sum T) takes a
  struct or a sum, since a document is a table. The tree `to_toml` builds
  carries no positions (every line and col 0); a None field or Dict value
  is left out (TOML has no null; absent reads back as the field's
  default, None when that is the default). `encode`
  writes TOML 1.0 syntax, which a 1.0 and a 1.1 reader both take, while
  `parse` reads 1.1 (DEC-TOML-2). Enforcement: review; pinned by
  test_lang_codegen_toml and test_lang_typecheck_toml_derive.
- **R223 — `TomlDoc` and its verbs (gitea #1597, docs/settings-design.md
  T5, section 5).** `TomlDoc` (R2 CapWords, `TomlError`'s `Toml` prefix:
  the module's one kept-for-editing document, as R217's tree types take
  its initial) with the public field `file` (as `TomlError.file`). The
  R3 tasks: `parse_doc(text, *, max_depth=128, file="")` and
  `load_doc(path, *, max_bytes=toml.max_file_bytes)` (`parse`'s and
  `load`'s keywords; `parse` reads text, `load` a path, as `decode[T]` /
  `load[T]` already split them (first spelled `open_doc`, renamed by
  DEC-TOML-15 (a)), and the `_doc` suffix keeps both apart
  from `parse` and `load[T]`, which answer a tree or a T), `save_doc(doc,
  path, *, force=False)` (R42's save/load pair; `force` names the one
  thing it overrides, the lost-update check), `render(doc)` (R199's
  `svg.render` / `html.render`: the document's text), `parse_value(text,
  *, max_depth=128)` (`parse` of one value), and the generic door
  `update[T](doc, x)` (R218's call-site door shape; Python's
  `dict.update`, writing x's values into the document). The `mut self`
  methods `set_str`, `set_int`, `set_float`, `set_bool`, `set_datetime`,
  `set_date`, `set_time` (R7's `set_<x>`, `<x>` the value's kind: the
  write twins of R217's `get_str` / `get_int` / `get_float` /
  `get_bool`, which take the same key path), `set_value(key, v: Toml)`
  for any other value (no setter per element kind), and `remove(key) ->
  bool` (Python's `list.remove` / `set.remove` verb; True when the key
  was there, so removing an absent key is not an error). Enforcement:
  review; pinned by test_lang_codegen_toml (174_toml_doc.velo) and
  test_lang_typecheck_toml_derive.
- **R225 — `pq.set_single_row_mode` and `ExecStatus.SINGLE_TUPLE` (gitea
  #2027, DEC-DOS-15).** `set_single_row_mode(conn) -> bool` (R3 task, the
  module's libpq-verb snake_case beside `send_query` / `get_result`;
  libpq's `PQsetSingleRowMode`, a 0/1 answer read as `bool` as
  `send_query`'s is): called after a `send_query`, it makes `get_result`
  hand back one Result per row. The `ExecStatus` member `SINGLE_TUPLE`
  (R4's CAPS enum member, libpq's `PGRES_SINGLE_TUPLE` without the
  prefix, value 9 as libpq's) is that Result's `result_status`. There
  is no bare `single_row_mode()` getter beside the setter (R7): libpq
  has none, and the mode is per command, not a property of the
  connection.
  Enforcement: review; pinned by `test_pq_codes` (the value) and
  `system_pq_wire` (a fake wire-protocol server).

- **R230 — the `csv` module surface, reading and writing (gitea #1348,
  docs/csv-design.md C1, DEC-CSV-2..8 (a)).** Module `csv` (R9, Python's
  name). `Dialect` (R2) carries Python's dialect attributes in snake_case
  (R5, R6: `quote_char`, `escape_char`, `double_quote`, `line_terminator`,
  `skip_initial_space`; `delimiter`, `quoting` and `strict` as Python's)
  plus `comment_char` and `decimal_char`; the enum `Quoting` is `MINIMAL` /
  `ALL` / `NONE` (Python's `QUOTE_*` without the prefix). The presets
  `excel()`, `excel_tab()`, `unix()` and `tsv()` are zero-argument tasks (a
  struct-valued module constant is refused). `check_dialect(d) -> None !
  CsvError`. `CsvError(msg, file, line, col, record, column_name)` keeps
  TomlError's first four fields in their order, `col` in bytes
  (DEC-FMT-COL-1). `CsvReader` comes from `reader(text)`,
  `file_reader(f)` and `feed_reader()`, with the verbs `next` / `feed` /
  `finish` / `is_done` (xml's spellings, R18) and the getters `line()` /
  `record()` (R7 nouns). `parse(text)`; the generators `rows(r)` and
  `dict_rows(r, strict=)` (Python's `DictReader` as a noun, not a class).
  `CsvWriter`, `writer(f, bom=, guard_formulas=)`, `write_row` (Python's
  `writerow`, R5), `close`, `format_row(fields)`. The keywords `dialect`,
  `file`, `max_record_bytes` (as `max_body_bytes`), `max_fields` and
  `honor_sep`; the constants `default_max_record_bytes` /
  `default_max_fields` (DEC-PROF-6).
  Enforcement: review; pinned by `test_lang_codegen_csv`.
- **R227 — `datetime.date`, `datetime.time`, `datetime.datetime` (gitea
  #2047, DEC-DT-1 (a)).** The validating constructors are lowercase R3
  tasks named for Python's `datetime.date` / `datetime.time` /
  `datetime.datetime`, beside R221's CapWords structs `Date` / `Time` /
  `DateTime` (a plain `Date(y, m, d)` stays the unchecked struct
  literal). Each answers `T ! ValueError` (the type `float(s)` fails
  with) as `ValueError(name, 1700)`: `name` is the field out of range,
  1700 the refinement code (a value outside its domain), not a parse
  code. Their
  parameters are the structs' field names (R7), the defaults Python's:
  `time(hour, minute, second=0, microsecond=0)` and `datetime(year,
  month, day, hour=0, minute=0, second=0, microsecond=0,
  offset_minutes=None)`, whose `offset_minutes` is `at_offset`'s name
  (None is a naive value, a number a `Fixed` zone). A `Date.of(...)`
  spelling was the alternative; the module-level task reads as Python's.
  Enforcement: review; pinned by
  test_lang_codegen_toml (175_toml_datetime_ctors.velo).
- **R226 — the `periodic` module: `every`, `Ticker`, `Tick`, `Missed`
  (gitea #24, docs/periodic-tasks-design.md DEC-PT-6R (a), DEC-PT-20 (a),
  DEC-PT-22..24 (a)).** `periodic` names what the module is for (the issue's
  own word; not `ticker` or `schedule`, which are a type here and a planned
  protocol). `every(period, rate=True, missed=Missed.COLLAPSE)` reads as the
  loop says it (`for tick in periodic.every(10s)`), the issue's own word;
  `rate` a bool (fixed rate by default, DEC-PT-20), `missed` the policy enum.
  `Ticker` is Go's noun, a struct whose only public surface is R205's
  `__next__`. `Tick(n, missed, due)`: `n` the target's index from 0
  (DEC-PT-22), `missed` the targets collapsed into it, `due` the target in
  microseconds on the monotonic clock (DEC-PT-13, R195 keeps the unit out of
  the name). `Missed.COLLAPSE` / `Missed.CATCH_UP`: R4 ALL_CAPS members, the
  ruling's own words. `periodic.Tick` shares its name with `term.Tick`, the
  event `tui.ticker` sends: accepted (the section 4.4 table chose it; the two
  meet only qualified, and a module importing both by name renames one).
  Enforcement: review; pinned by test_lang_codegen_periodic and
  periodic_tests.
- **R228 — `regex.StepBudget`, `regex.step_budget` and the `budget=` keyword
  (gitea #1965, DEC-1965-1 (a)).** `StepBudget` (R2 CapWords, the
  module's one carried-budget record) with the public fields `left` (the
  thread-steps still to spend) and `total` (the budget it began with, what a
  failed search names), read as `RegexError`'s fields are. The R3 task
  `step_budget(text, *, max_steps=0) -> StepBudget` (the noun of
  `max_steps` and "step budget"; `max_steps` is `compile`'s keyword with
  its 0 default): the budget one match over `text` gets, `max_steps` plus 64
  a byte. The keyword `budget=` on `search_span_from` (R6's keyword
  options, `mut` as the caller's own budget is what is charged): the
  search spends from it, so a caller walking a text with many searches
  (sed's `s///g`) is bounded for the text, not per match. There is no
  `_within` twin task. Enforcement: review; pinned by
  test_lang_codegen_regex_api (regex_step_budget_within) and the
  `sed_global_line_budget_is_1` row of the shell group.
- **R231 — the `settings` module and its toml additions (gitea #1597,
  docs/settings-design.md section 6).** The module `settings` (DEC-TOML-3:
  layering is policy, kept out of `toml`). The call-site doors
  `settings.load[T](app, *, env_prefix="", files=[], overrides=[],
  config_file="", strict=True) -> T ! toml.TomlError` and
  `settings.explain[T](...same...) -> List[Origin] ! toml.TomlError`
  (R218's door shape, minted per `@derive[toml]` struct whose module
  imports settings; `load` as `toml.load`, `explain` the verb of a report
  of where each value came from); the struct `Origin(key, value, source,
  line)` (a noun, as pydantic-settings and Spring name a value's source);
  `dump(origins) -> str` (R117's `dumps` family without the `s`: one
  rendering, no file); `system_dir(app)` / `user_dir(app)` (the directory
  each layer's file lives in, Python's `platformdirs` names). In `toml`:
  the variant `TText` (a `T`-prefixed Toml variant like `TStr`: text not
  yet read as a value) and `encode_value(v) -> str` (the twin of T5's
  `parse_value`, as `encode` is of `parse`). Errors stay R217's
  `TomlError`, `file` naming the layer (a path, `env NAME`, `override`).
  Enforcement: review; pinned by test_lang_codegen_toml
  (177_settings_layers.velo) and test_lang_typecheck_toml_derive.
- **R233 — `@derive[csv]`, typed rows (gitea #1348, docs/csv-design.md
  C2, DEC-CSV-7, DEC-CSV-9, DEC-CSV-10 (a)).** The derive target is the
  module's name, `csv` (R117's rule), on a struct (a row) and an enum (a
  cell); the doors keep the shared derive shape's spellings (R117, R218):
  `T.from_csv(row, cols, reader=None)`, `csv.decode[T](text)`,
  `x.to_csv()` and `csv.encode(xs)` / `csv.encode[T](xs)`, where
  `decode` answers and `encode` takes a `List[T]` (a CSV text is a list of
  rows, DEC-CSV-9). CSV's additions are nouns and verbs of the header
  binding: `csv.bind[T](r)` binds a reader's header once and answers a
  `Columns` (R2, the noun a header binds: Rust csv's `headers`, pandas'
  `columns`), `csv.header[T]()` answers T's header row (a noun, R7), and
  `csv.decode_rows[T](r)` is `decode` over a reader, a generator (the
  `rows` / `dict_rows` family). The keywords are `header` (False: no
  header row, columns in field order; pandas' `header=None` as a bool)
  and `strict` (json's R117 meaning, False by default, DEC-CSV-7), beside
  `dialect` and `file` (R230's); `from_csv`'s third parameter is `reader`,
  the reader the row came from, which places a bad cell (no position
  without it). `to_csv()` takes no dialect (a method has no defaulted
  parameter): it writes `.` as the point, and `csv.encode(xs, dialect=d)`
  writes a dialect's `decimal_char`. Amended 2026-12-10 (#2072, methods
  take defaults): `x.to_csv(dialect=d)`, keyword-only like `csv.encode`'s
  (R230's keyword), writes a dialect's `decimal_char`.
  Enforcement: review; pinned by `test_lang_codegen_csv`
  (178_csv_derive.velo) and `test_lang_typecheck_csv_derive`.
- **R224 — `http.mount(..., ask_timeout=30s)` (gitea #24,
  docs/periodic-tasks-design.md DEC-PT-21 (a), DEC-PT-26 (b)).** The bound
  on a mount's call to its resource, answered `504` on expiry. Not
  `timeout`, a hard keyword (the `select` statement's `timeout` arm); not
  `request_timeout`, which `serve` already spells for reading a request.
  `ask_` names the operation it bounds (the proxy's `ask` and its
  `timeout=`), beside the mount's `max_queue`. `int | None` in ms, `None`
  for no bound; DEC-TIMEOUT-3's rule: 0 and a negative value fault.
  Enforcement: review; pinned by test_lang_codegen_dos
  (mount_ask_timeout_504).
- **R229 — `datetime.next_daily`, `datetime.wait_until`,
  `datetime.zone_named` (gitea #24, docs/periodic-tasks-design.md
  DEC-PT-13 (a), DEC-PT-19 (a), DEC-PT-25 (a)).** `next_daily(t_us, hour,
  minute, zone: Zone) -> int`: R3 snake_case, "the next daily occurrence",
  in epoch microseconds (`t_us`: R195 keeps a unit out of a duration name,
  but an instant's unit suffix is datetime's own `timestamp_us` /
  `in_zone_us` spelling). `wait_until(t_us)`: a wait for an instant, not a
  duration, so it is not `time.sleep` with another argument; `until` reads
  as the instant it waits for. `zone_named(name) -> Zone !
  TzError`: resolves a name once into datetime's `Zone` value, so
  `next_daily` is total; the `<thing>_named` shape reads as a constructor
  by name and stays apart from `in_zone` / `to_zone`, which convert an
  instant. Enforcement: review; pinned by test_lang_codegen_periodic
  (next_daily_*) and periodic_tests.
- **R235 — `http.response_csv` (gitea #1348, docs/csv-design.md C3a).**
  `response_csv(status, body) -> Response` is the exact shape of its
  siblings `response_json` / `response_html` (the parameter is `body`, not
  `text`), named for the media type `text/csv`. `csv.socket_reader(s, *,
  dialect=, file=, max_record_bytes=, max_fields=, honor_sep=)`, R230's
  reader family named for its source, is granted the same row and lands
  with C3b (DEC-CSV-21).
  Enforcement: review; pinned by `test_lang_codegen_csv`
  (179_csv_sources.velo).
- **R232 — `periodic.Schedule`, `Clock`, `Every`, `Daily`, `ticker`,
  `ScheduleTicker` (gitea #24, docs/periodic-tasks-design.md section 5.2,
  DEC-PT-27 (a), DEC-PT-28 (a)).** `Schedule` is the protocol (R2 CapWords,
  the design's own noun), its methods `next_after(t, zone) -> int | None`
  ("the next instant after", R3 snake_case; None ends it) and `clock()`
  (the clock its instants are on). `Clock` with `WALL` / `MONOTONIC`
  (R4 ALL_CAPS members; the two clocks' usual names). `Every(period)` and
  `Daily(hour, minute)` read as the schedule says (`ticker(Every(5s))`,
  `ticker(Daily(16, 15))`), `Every` the struct form of `every`.
  `ticker(s, ...)` is the verb-less constructor of a `ScheduleTicker`
  (`every`'s `Ticker` keeps its name; one type cannot carry both
  `__next__` signatures). All live in `periodic`, which imports
  `datetime`, so `datetime` names none of them.
  Enforcement: review; pinned by test_lang_codegen_periodic
  (periodic_ticker_schedules) and periodic_tests.
- **R234 — the standard package `velo`: `velo.core` and `velo.conf`
  (gitea #1362, DEC-IDE-9 (a), DEC-IDE-10 (a1), ruled by the user
  2026-12-10).** `velo` names the package of velo's own parts, as `gpu`
  names the GPU modules: the runtime's vocabulary module that was `velo`
  (`TaskPriority`, the DEFERRED gate, the numerical guard, `version()`) is
  `velo.core` (`core`, the package's base, as `asyncio`'s core pieces and
  Rust's `core`); the one schema of `velo.toml` is `velo.conf` (`Conf` with
  `ShellConf` / `IdeConf` / `EditorConf`, and `load()`); the shared editor
  later `velo.editor` / `velo.syntax`. A flat `velo.velo` cannot sit beside
  a `velo/` package (DEC-PKG-3), hence the move. A RENAME ROW in the
  loader's `k_module_renames` keeps `import velo` and `from velo import
  <member>` working, with a deprecation warning, until 0.2.0 (the `cuda` ->
  `gpu.cuda` precedent, DEC-PKG-7); `from velo import core` names the
  package's module and is not renamed. Enforcement: review and the
  release-checklist row; pinned by the `velo_import_renamed_*` rows of
  the lang system group.
- **R236 — `@positive[param, ...]`, the per-parameter check-time marker
  (gitea #2036, DEC-TIMEOUT-1 (a) follow-up).** A task decorator (R5:
  attributes are lowercase) naming parameters, bare, as `@edges` names fields:
  a literal under 1 for a named parameter is refused at the call. `positive`
  is the property the check enforces (not `@timeout`, which would tie a
  general marker to one use, nor `@nonzero`, which would not refuse a
  negative), and is `>= 1` for an int of milliseconds or any count. Enforcement:
  review; pinned by test_lang_typecheck_strings_scalars_consts
  (test_tc_positive_param_literals).
- **R240 — `csv.sniff`, `Sniffed`, `has_header`, `delimiters=`,
  `Encoding`, `Errors`, `encoding=`, `errors=` (gitea #1348,
  docs/csv-design.md C4, DEC-CSV-23 (a), DEC-CSV-24 (a)).**
  `sniff(sample, *, delimiters=",;\t|") -> Sniffed ! CsvError` keeps
  Python's verb (`csv.Sniffer().sniff`) as a module task; `Sniffed` (R2
  CapWords) is what it found, a struct of `dialect` and `has_header`
  (Python's `Sniffer.has_header`, a predicate as a bool field); the
  keyword `delimiters` is Python's own, a `str` of one-byte candidates in
  tie order. `Encoding` with `UTF8`, `LATIN1`, `CP1252`, `UTF16` (R4
  ALL_CAPS members, the encodings' usual names without punctuation;
  `UTF16` decides its byte order by the BOM) and `Errors` with `STRICT`,
  `REPLACE`, `BYTES` (Python's `errors=` vocabulary as an enum; `BYTES`
  skips the check, a `str` being bytes) are the keywords `encoding=` /
  `errors=` of the reader doors (`reader`, `file_reader`, `feed_reader`,
  `socket_reader`), Python's `open()` keywords. `sniff`, `Sniffed`,
  `has_header` and `delimiters` land with C4a; the encodings with C4b.
  Enforcement: review; pinned by `test_lang_codegen_csv`
  (181_csv_sniff.velo, 182_csv_encodings.velo).
  (181_csv_sniff.velo).
- **R241 — `VELO_CONFIG`, the `velo.toml` file velo's tools read
  (gitea #1362, DEC-IDE-11 (a), ruled by the user 2026-12-10).** The
  environment variable `VELO_CONFIG` chooses the settings file of
  `velo.conf.load()`: a path replaces the system and user files (it must
  exist, as `settings.load`'s `config_file=`), `none` reads no file (the
  defaults only), unset or empty reads both. `VELO_` as every variable of
  velo's own (docs/cli.md), `CONFIG` as git's `GIT_CONFIG_GLOBAL` names
  the file it replaces; `none` says what it does. It is no CLI option
  (`velo.toml` is read by the tools velo builds, the shell and the IDE,
  not by the compiler). Every test harness sets `VELO_CONFIG=none`
  (ctest's environment, run_tests.py), so no developer's file reaches a
  test. The file's keys are the fields of R234's structs, R3 snake_case:
  `[shell] prompt`, `[ide] shell_percent` and `two_shells` (a plain bool,
  the `keyword_only` precedent), `[editor] tab_width`.
  Enforcement: review; pinned by test_lang_codegen_toml (`velo_conf`) and
  the `session_prompt_from_velo_toml` row of the shell_sessions group.
- **R237 — `velo.syntax` and `velo.editor`, the shell's editor as
  standard modules (gitea #1362, DEC-IDE-2, DEC-IDE-10 (a1), ruled by main
  2026-12-10).** The shell's `vsh_syntax` and `vsh_editor_view` move into
  the `velo` package with today's spellings (R110 and the `edit` names):
  `velo.syntax` is `Capture`, `Span`, `LineSpans`, `Mode`, `Token`,
  `LineTokens`, `line_tokens(line, state)`, `modes()`,
  `mode_for(table, path)`, `theme(level)`, `color_text(c)`,
  `same_style(a, b)` and `capture_letter(c)`; `Span` is kept beside
  `tui.Span`, a module-qualified name never colliding (naming.md's
  module-scope rule). `velo.editor` is `Editor`, `EditorMode`,
  `editor(path, lines, width, height)`, `set_syntax`, `set_color_level`,
  `resize`, `press`, `paste`, `text_of`, `note_saved(ed, ok, count)` and
  `draw(ed, buffer)`. `wrote` is renamed `note_saved`: a verb-first
  mutator (the `mark_timeout` precedent), where `saved(...)` would read as
  a query. The draw into a part of a frame is the method
  `Editor.render(area, buf)`: tui's `Widget` protocol spells it so, which
  makes an Editor a widget a layout places like any other (not a free
  `draw_in`). `Editor`'s fields ship with today's spellings: `path`,
  `lines`, `row`, `col`, `want`, `top`, `left`, `height`, `width`,
  `modified`, `mode`, `ask`, `note`, `leave`, `save`, `exit_after`,
  `syntax`, `colors`, `syn_in`, `syn_known`, `syn_from`, `syn_to`,
  `scanned`, `cut`, `cutting`, `past_end`. `mode` is an `EditorMode`
  (`TEXT`, `CONFIRM`, `NAME`): an enum, not a public int with private
  values (decided by main under this row). Enforcement: review; pinned by
  the `shell_syntax_modes` and `shell_edit_frames` lang rows
  (tests/system/scripts/velo_syntax_modes.velo, velo_editor_frames.velo).
  Amended 2026-12-10 (DEC-IDE-15 (a), ruled by the user): the editor's
  file side joins `velo.editor`, which the shell's `edit` and the IDE
  share: `load(name, lines) -> Loaded` (`Loaded.READ`, `UNREADABLE`,
  `MISSING`: an enum, as `EditorMode` is, not the int codes the shell's
  private `_load` answered) and `save(name, text) -> bool`: the stdlib's
  write/read pair is `save`/`load` (R42: `model.save`/`model.load`,
  `save_tensor`/`load_tensor`), and the editor already says save
  (`Editor.save`, `note_saved`, ^S), so the shell's private `_store`
  does not become a third verb for it.
- **R238 — `tui.ansi_spans` and `tui.ansi_style` (gitea #1362, slice I2,
  ruled by main 2026-12-10).** One line of a program's coloured output as
  `tui.Span`s: `ansi_spans(text, style=term.style()) -> List[Span]` the
  printable runs in the styles its SGR escapes set, every other escape
  and control character dropped (a tab becomes spaces to the next stop),
  and `ansi_style(text, style=term.style()) -> term.Style` the style in
  force after it, which the next line starts in. "ansi" is the word of
  rich's `Text.from_ansi` and the ansi-to-tui crate; `_spans` as
  `wrap_spans` (R100: a noun for what it answers); a free task, not
  `Span.from_ansi`, because it answers a list. Both decode SGR with the
  one decoder `tui.apply` reads. Enforcement: review; pinned by
  test_lang_codegen_term (`tui_ansi_spans`, 47_tui.velo).
- **R239 — `subprocess.terminate` (gitea #1362, slice I2, ruled by main
  2026-12-10).** `terminate(p: Process) -> None` stops a started command:
  SIGTERM, then SIGKILL after the grace period (TerminateProcess on
  Windows), through the path the Process's end and `run(timeout=)` take;
  nothing for a command that has ended. Python's spelling, a free task
  beside `start` and `wait` (the module's surface is free tasks).
  Enforcement: review; pinned by test_lang_codegen_subprocess
  (`subprocess_terminate`, 44_subprocess.velo: a child ignoring SIGTERM is
  killed after the grace, one that has ended keeps its exit), which the
  POSIX and MSVC rows run (a MinGW build does not run generated C).
- **R247 — `U16`, the unsigned 16-bit storage format (gitea #1653,
  docs/image-design.md DEC-IMG-4 (a), ruled by the user 2026-12-11).**
  R12's spelling extended by one row: the class letter `U` as in `U8`,
  then the width, recognised only inside the `Array[...]`/`Tensor[...]`
  bracket (contextual, reserving nothing). A read zero-extends to `int`, a
  write wraps modulo 2^16, as `U8`'s does. It holds 16-bit image samples
  and depth maps (`image.Image16`, R246). `U32` and `U64` stay reserved
  (`U64` would not widen to `int` exactly). Enforcement: review; pinned
  by test_dtype (the table row, the accessors) and
  test_lang_codegen_tensor_binary (184_u16_storage.velo).
- **R246 — the `image` module and its surface (gitea #1653,
  docs/image-design.md DEC-IMG-1..14 (a), ruled by the user 2026-12-11).**
  `image` (R3 lowercase module, Pillow's and image-rs's noun). Types (R2
  CapWords): `Image` (8-bit, Pillow's and image-rs's name), `Image16` and
  `ImageF32` (the sample format as a suffix, image-rs's `Rgb32F`
  shortened to the format's own spelling), `AnyImage` (the sum a decoder
  answers: `Any` + the noun, image-rs's `DynamicImage`; the first such
  sum), `ImageError` (zlib's `ZlibError` shape, `msg`/`code`/`offset`,
  DEC-ZLIB-9), `ImageInfo` (what `png_info` answers: fields `width`, `height`,
  `depth` (the file's bits per sample, PNG's own word), `channels`,
  `space`, `interlaced`, `meta`). Enums with R4 ALL_CAPS members:
  `Channels` (`GRAY`, `GRAY_ALPHA`, `RGB`, `RGBA`; the member value is the
  channel count, so `int(c)` is C), `ColorSpace` (`SRGB`, `LINEAR`,
  `DATA`; the US spelling as CSS and `color` use), `Layout` (`HWC`, `CHW`,
  torch's and numpy's axis-order names). Fields `pixels`, `channels`,
  `space`, `meta`; methods `width()` and `height()` (Pillow's names; a
  query reads as a noun). Constants `err_format`, `err_corrupt`,
  `err_truncated`, `err_too_large`, `err_input_too_large`, `err_memory`,
  `err_metadata`, `default_max_pixels`, `default_max_bytes` (R3
  snake_case, csv's and zlib's `err_*` / `default_max_*` precedent). Tasks
  (R3): `new`, `new16`, `new_f32` (land with IM1's types); `from_pixels`,
  `from_pixels16`, `from_pixels_f32`, `to_tensor`, `stack`,
  `from_tensor`, `from_batch` (IM1's conversions); `decode_png`,
  `decode_png8`, `load_png`, `load_png8`, `encode_png`, `save_png`,
  `png_info` (IM2: the format in the name, `decode_`/`encode_` for bytes
  and `load_`/`save_` for a path as Pillow's `open`/`save` read). The IM3
  ops, methods of `Image`, `Image16` and `ImageF32` (R3): `crop`,
  `resize`, `convert` (Pillow's), `flip_h`/`flip_v` (the axis as a
  suffix, Pillow's `FLIP_LEFT_RIGHT`/`TOP_BOTTOM` shortened), `rotate90`
  (numpy's `rot90` spelled out: quarter turns, not degrees), `swap_rb`
  (the two channels it swaps), `to_u8`/`to_u16`/`to_f32` (`to_` + the
  storage format's own name, lowercase), `to_linear`/`to_srgb` (`to_` +
  the ColorSpace member); the enum `Filter` (R2) with R4 members
  `NEAREST`, `BILINEAR`, `AREA` (Pillow's and OpenCV's filter names); the
  keywords `filter` and `max_pixels` (the decoders'). Enforcement: review;
  pinned by test_lang_codegen_image (185_image_types.velo,
  186_image_convert.velo, 189_image_ops.velo).
- **R245 — `csv.SocketReader` (gitea #1348, slice C3b, DEC-CSV-27 (c),
  ruled by the user 2026-12-11).** What `csv.socket_reader(s)` answers: a
  cursor over CSV rows read from a `Socket`, whose `next` parks until its
  row has come, so `CsvReader.next` never parks. The spelling is the
  user's (DEC-CSV-27 (c), main's recommendation): the reader of a Socket,
  beside the `socket_reader` door that makes it (R235); its methods
  `next`, `line`, `record` and `is_done` are CsvReader's, and
  `csv.bind[T]` / `T.from_csv` take either reader.
  Enforcement: review; pinned by test_lang_codegen_csv
  (`csv_socket_reader`, `csv_socket_reader_interactive`,
  `csv_socket_reader_bound`, `csv_socket_reader_breaks_rss`,
  `csv_socket_reader_keywords`, `csv_socket_reader_interactive_dialects`,
  179_csv_sources.velo).
- **R242 — the `zlib` module (gitea #2091, slice Z1, docs/zlib-design.md
  section 8, DEC-ZLIB-1..13 ruled (a) by the user 2026-12-11).** A flat
  stdlib module (R9) under Python's name (R3): the R4 enum `Format`
  (`ZLIB GZIP RAW AUTO`: Python's `wbits` integers as an enum), the error
  struct `ZlibError` (`msg code offset`, `httpclient.ClientError`'s
  shape) with the constants `err_data err_truncated err_checksum
  err_header err_too_large err_ratio err_trailing`, `default_level`,
  `slice_bytes`, `default_max_output`; the structs `Deflater` (`feed
  flush finish total_in total_out`) and `Inflater` (`feed next finish
  is_done unused total_in total_out`: `Deflater`/`Inflater` from Java's
  `java.util.zip`, csv's fed-reader verbs, R5's `is_done`, `unused` for
  Python's `unused_data`), made by the factory tasks `deflater` and
  `inflater` (a stream's state is sized and set up by the module, csv's
  `feed_reader`); the one-shots `compress`, `decompress` and the
  checksums `crc32`, `adler32` (Python's); the keywords `level format
  window_bits mem_level max_output max_ratio multi_member start` (R6:
  `memLevel` becomes `mem_level`). Enforcement: review; pinned by
  test_lang_codegen_zlib (184_zlib_core.velo) and test_zlibcore.
- **R243 — the `gzip` module (gitea #2091, slice Z2, docs/zlib-design.md
  sections 5 and 8, DEC-ZLIB-6 and -13 ruled (a)).** A flat stdlib module
  (R9) under Python's name (R3), the stream layer over `zlib`: the struct
  `GzipReader` (`next next_bytes readline is_done`: csv's reader verbs,
  R64's `_bytes` twin, Python's `readline`) made by `file_reader` and
  `socket_reader` (csv's source factories); the struct `GzipWriter`
  (`write write_bytes flush close`: R64's pair, Python's `flush` and
  `close`) made by `writer` and `socket_writer`; the one-shots `compress`
  and `decompress` (Python's) and `default_max_line_bytes`; the keywords
  `max_output max_ratio` (zlib's), `level name` (Python's
  `compresslevel` as zlib's `level`, `GzipFile`'s `filename` as `name`),
  `max_bytes` (Python's `readline(size)` as a bound) and `io_timeout`
  (websocket's: `timeout` is a keyword, and the bound is each read's or
  write's, in ms, None for none). Enforcement: review; pinned by
  test_lang_codegen_zlib (186_gzip_streams.velo).
- **R248 — `@nocopy`, the struct decorator that refuses `.copy()` (gitea
  #2151, DEC-NOCOPY-1 (a1) and DEC-NOCOPY-2 (a), user 2026-12-11).** An
  argless `g_attrs` decorator on a struct (as `@unique` and `@flags` are on
  an enum): its instances own state no second value may share, so `.copy()`
  of it, or of any struct, sum or protocol value that can hold one, is a
  compile error. R5: an attribute is lowercase and a borrowed systems term
  stays solid, here Go's `noCopy` marker and the C++ `NoCopy` idiom, one
  word as `staticmethod` is; it also pairs with the builtin it refuses.
  Rejected: `@noncopyable` (Swift's and Boost's word; Swift's sense also
  forbids the implicit value copies velo's aliasing never makes) and
  `@no_copy` (R3 spells words out only for velo-original names). The
  spelling lives in one constant, `VELO_LANG_META_NOCOPY` (meta.h).
  Enforcement: the checker (tc_type_reaches_nocopy); pinned by
  test_lang_typecheck_nocopy (nocopy.velo) and test_lang_codegen_zlib.
- **R244 — `http`'s and `httpclient`'s Content-Encoding (gitea #2091,
  slices Z3a and Z3b, docs/zlib-design.md sections 6 and 8, DEC-ZLIB-11 and
  -12 ruled (a)).**
  `http.compress_response(req, r, *, level, min_bytes)` (a verb over the
  response, as `response_set_header`; `level` is zlib's, `min_bytes` a size
  in bytes as `max_body_bytes`), `serve(..., compress=False)` and
  `serve_ready(..., compress=False)` (a bool switch, as `isolate`), and
  `http.request_body_decoded(req)` (`request_body_bytes`'s family: the body
  with its coding undone). Slice Z3b adds `httpclient`'s `decompress` and
  `compress_body` under this row. Enforcement: review; pinned by
  test_lang_codegen_zlib (188_http_gzip.velo).
- **R250 — the `sodium` module and its surface (gitea #2171, S0,
  docs/sodium-design.md sections 5 and 10, DEC-SODIUM-1..13 ruled by the
  user 2026-12-11).** R9: one lowercase word, the library's own name, as
  `zlib` is (DEC-SODIUM-2 (a)). Types are CapWords and name their purpose
  and half (DEC-SODIUM-3 (a)): `SecretKey`, `BoxSecretKey` /
  `BoxPublicKey`, `SignSecretKey` / `SignPublicKey`, `KxSecretKey` /
  `KxPublicKey`, `XWingSecretKey` / `XWingPublicKey`, `KdfKey`, `Session`
  (`rx`, `tx`), `Encryptor`, `Decryptor`, `Strength` (`INTERACTIVE`,
  `MODERATE`, `SENSITIVE`, libsodium's presets, R4) and `CryptoError`
  (`msg`, `code`, the `err_*` constants, the stdlib's error shape).
  Construction is `@staticmethod` (DEC-SODIUM-4 (a)): `generate`,
  `from_bytes`, `from_seed`; methods `secret_bytes` (the one loud way a
  secret leaves its key), `to_bytes`, `wipe`, `header`, `push`, `pull`,
  `finish`; property `public_key` (R5, a noun). Tasks keep libsodium's
  and PyNaCl's words (R3's borrowed spellings): `encrypt`, `decrypt`,
  `secretbox`, `secretbox_open`, `box`, `box_open`, `seal`, `seal_open`,
  `sign`, `verify`, `generichash`, `needs_rehash` (libsodium's
  `crypto_pwhash_str_needs_rehash`, PHP's `password_needs_rehash`: a
  borrowed predicate, so R5's `is_`/`has_` does not apply); velo's own
  spell words out: `sign_combined`, `open_signed`, `seal_pq`,
  `seal_pq_open` (the post-quantum seal, velo's composition),
  `hash_password`, `verify_password`, `derive_key_from_password`,
  `derive_key`,
  `derive_bytes`, `client_session`, `server_session`, `encryptor`,
  `decryptor`. Keywords (R6): `ad`, `to`, `sender`, `final`, `strength`,
  `max_memory`, `max_ops`, `max_lanes` (zlib's `max_output` family),
  `ops`, `memory`, `key`, `size`, `rekey` (`push`'s, libsodium's
  `TAG_REKEY`, added by S8). No nonce keyword exists (DEC-SODIUM-7
  (a)). Rejected: PyNaCl's `PrivateKey` / `SigningKey` / `VerifyKey`
  (no purpose in the name; kx would need a twin), a provider-neutral
  `crypto` package. A slice that finds a name wrong amends this row
  before landing. Enforcement: review; pinned per slice (S3..S9).
- **R251 — `hashlib`'s BLAKE2b and SHA-2 (gitea #2171, slice S6,
  docs/sodium-design.md section 6, DEC-SODIUM-12 (c)).** Python's names
  and defaults (R3): `blake2b(data, *, digest_size=64, key=b"",
  salt=b"", person=b"")`, `sha256`, `sha512`, and the `_hex` twins
  `blake2b_hex`, `sha256_hex`, `sha512_hex` (the existing `sha1_hex`'s
  pattern, since a velo task answers one type where Python answers an
  object). The streaming form is a `Hasher` made by `blake2b_hasher`,
  `sha256_hasher`, `sha512_hasher` (velo's: a task names what it makes,
  where Python passes the algorithm to `new`), with `update`, `digest` and
  `hexdigest` (Python's methods, kept solid as R3 keeps borrowed
  spellings). `Hasher` is `@nocopy` (velo's `.copy()` is shallow); the
  fork of a common prefix is `.deepcopy()`. These rows
  are the one BLAKE2b implementation; `sodium.generichash` (R250) is their
  thin form. Enforcement: review; pinned in S6.
- **R252 — `secrets`' `token_bytes`, `token_hex`, `compare_digest`
  (gitea #2171, slice S3, docs/sodium-design.md section 6, DEC-SODIUM-11
  (a)).** Python's `secrets` names unchanged (R3):
  `token_bytes(nbytes=32)`, `token_hex(nbytes=32)` (`nbytes` random bytes,
  as hex; Python's keyword), `compare_digest(a, b)` (a constant-time
  `bytes` comparison; unequal lengths answer `False`).
  Enforcement: review; pinned in S3.
- **R249 — `--macro-memory-mb` and the compile-time memory budget (gitea
  #2142)** *(ruled by main, 2026-12-11, following an existing pattern).* The
  CLI option `--macro-memory-mb=N` (an int of MiB, 0 for no limit; its
  environment twin `VELO_MACRO_MEMORY_MB` by the spec's own rule) follows
  `--serve-memory-mb` exactly: a memory option of `velo` takes an int with
  its unit in the name, never a size string. The C names follow theirs:
  `VELO_CONFIG_MACRO_MEMORY_MB` (R22's `VELO_CONFIG_MACRO_FUEL`),
  `velo_lang_macro_set_memory_limit` / `velo_lang_macro_memory_limit`
  (beside `velo_lang_macro_run`), and in `velo/memory_budget.h`
  `velo_memory_budget_thread_swap`, `velo_memory_budget_was_refused` and the
  `velo_memory_budget_malloc` / `_calloc` / `_realloc` / `_free` wrappers
  and `velo_memory_budget_grow`, and the accessor `velo_memory_budget_thread`
  (the module's prefix; the inline wrappers read the thread-local
  `tl_velo_memory_budget_thread`, the `tl_velo_` prefix of the runtime's
  thread-locals, given hidden visibility so the executable exports no
  thread-local a plugin could bind). The profile figure is not a knob-table key (profile P2 has
  none yet): hardened 64 MiB, default 256 MiB, trusted none.
  Enforcement: review; pinned by test_tc_macro_memory_budget and
  system_misc's `macro_memory_*` rows.
- **R253 — the `image` module's AI bundle (gitea #67,
  docs/ai-container-design.md, DEC-AIC-1 (a) .. DEC-AIC-6 ruled by the
  user 2026-12-11).** In `image` (DEC-AIC-6 (a)), beside R246's surface.
  Types (R2 CapWords): `Bundle` (a main image, named layers and the
  file's text as one PNG: the noun of a set of things carried together;
  fields `main`, `layers`, `meta` (R246's field), `provenance` (the C2PA
  word for what the `caBX` store records)), `LayerInfo` and `BundleInfo`
  (`ImageInfo`'s shape: what `bundle_info` reads without decoding;
  `LayerInfo`'s fields `name`, `width`, `height`, `depth`, `channels`,
  `space` (`ImageInfo`'s words) and `format` (the payload's format byte);
  `BundleInfo`'s `main`, `layers`). Tasks (R3): `bundle_info`, `decode_bundle`,
  `load_bundle`, `encode_bundle`, `save_bundle` (R246's verbs with the
  noun `bundle` for `png`: `decode_`/`encode_` for bytes, `load_`/`save_`
  for a path, `<noun>_info` for the header read), `decode_layer` (one
  layer by name: the same verb on the part it answers). Constants (R3
  snake_case, R246's `err_*` / `default_max_*` precedent): `err_no_layer`,
  `default_max_layers`, `default_max_total_pixels`; keywords `max_layers`,
  `max_total_pixels` (R246's `max_pixels` family). The `velo:` metadata
  keys (DEC-AIC-3 (b)) as constants `key_prompt`, `key_negative_prompt`,
  `key_model`, `key_model_hash`, `key_seed`, `key_steps`, `key_cfg_scale`,
  `key_sampler`, `key_scheduler`, `key_denoise`, `key_generator` (`key_`
  + the field the value names, A1111's and diffusers' words:
  `negative_prompt`, `cfg_scale`, `denoise`), and the A1111 helpers
  `a1111_parameters` (A1111's own key and term for its one-line text: the
  tool's name first, as the line it writes) and `parse_a1111` (http's
  `parse_query` / sqlparse's `parse_select` shape: `parse_` + what is
  read). The chunk type `veLY` is a file-format spelling, not a velo name
  (PNG's case bits, docs/ai-container-design.md section 3).
  Enforcement: review; pins land with AIC1 to AIC3.
  with its coding undone). `httpclient`'s keyword-only `decompress=True`
  (on `get`, `request`, `request_bytes` and the session's `client_get`,
  `client_request`, `client_request_bytes`; Python's `zlib.decompress` verb
  as a bool switch, Go's `DisableCompression` inverted to say what it does)
  and `compress_body=False` (on the four request calls; the verb over what
  it compresses, as `compress_response`). Enforcement: review; pinned by
  test_lang_codegen_zlib (188_http_gzip.velo, 189_httpclient_gzip.velo).

- **R254 — `sodium`'s streaming generichash (gitea #2171, DEC-SODIUM-17
  ruled by the user 2026-12-12).** Type `GenericHasher` (R2 CapWords: the
  task's noun `generichash` as one word, libsodium's, + `Hasher`,
  `hashlib`'s streaming noun); task `generichash_hasher` (R3: `hashlib`'s
  `blake2b_hasher` shape, `<digest>_hasher`); methods `update`, `digest`,
  `hexdigest` (Python's, as `hashlib.Hasher`) and `wipe` (R250's). The
  keyword `key` of `generichash` and `generichash_hasher` now takes a
  `SecretKey | None` (R250's word; a bytes key is `hashlib.blake2b`'s).
  Enforcement: review; pinned by test_lang_codegen_sodium
  (195_sodium_hashlib.velo).

- **R257 — the `markdown` module and its surface (gitea #2218, slice 1
  of #1610, ruled by main 2026-12-17).** `markdown` (R3 lowercase module,
  the format's own name, Python-Markdown's and markdown-it's). Tasks (R3):
  `parse(text, *, max_depth, front_matter, file) -> Doc ! MarkdownError`
  (`toml.parse`'s shape: the text, then keyword-only bounds and the file
  name errors carry), `to_html(text, ...) -> str ! MarkdownError` (the one
  call, `to_` + what it answers, as the epic named it; `render` was
  rejected: `html.render` and `toml.render` answer text from a tree, not
  from source), `to_nodes(doc) -> List[html.Html]` (the typed html tree a
  layout embeds; `html_nodes` and `render_doc` rejected as less plain),
  `plain_text(xs)` (a heading or an alt as text; `text_of` rejected).
  Constant `default_max_depth` (R3 snake_case, csv's, zlib's and image's
  `default_max_*` precedent; toml's bare `max_depth` default is the
  outlier) and the keyword `max_depth`. Types (R2 CapWords): `Doc` (its
  fields `blocks` and `front_matter`, the name of the keyword that fills
  it; `front` rejected: it reads as the front of the document), the sums
  `Block` and `Inline` and their variants with CommonMark's own node
  names: `Heading` (`level`, `children`, `line`), `Paragraph`,
  `CodeBlock` (`info`, CommonMark's "info string", and `text`),
  `BlockQuote`, `BulletList` and `OrderedList` (`items`, `tight`, an
  ordered list's `start`; one `List` variant was impossible beside the
  builtin type), `ListItem`, `ThematicBreak`; `Text`, `Code`, `Emph`,
  `Strong`, `Link` and `Image` (`url`, `title`, the image's `alt`),
  `SoftBreak`, `HardBreak`; `MarkdownError` (`msg`, `file`, `line`,
  `col`, rendering `file:line:col: msg` as `TomlError` does). `Text`,
  `Code`, `Link` and `Image` share spellings with `html`'s and `svg`'s
  types on purpose: a module's public names are reached dotted (R18's
  `http` precedent), so `markdown.Text` and `html.Text` never meet at a
  use site. Front matter is TOML between `+++` lines (Hugo's convention).
  Enforcement: review; pinned by test_lang_codegen_markdown
  (197_markdown.velo).
- **R255 — a connection's peer address: `sock_peer`, `http.Request.client`,
  `http.truncate_ip` (gitea #2215, ruled by main 2026-12-17).**
  `sock_peer(s: Socket) -> str` — R3 snake_case on the `sock_*` shelf, a bare
  noun after the prefix naming what it returns, R56's shape: the connected
  peer's numeric IP address text (`"203.0.113.7"`, `"2001:db8::1"` in the RFC
  5952 form, no port, no brackets; an IPv4-mapped peer as IPv4), `""` for a
  socket with no IP peer (AF_UNIX, a listener, a peer already reset away), as
  `sock_port` answers `0` for AF_UNIX; a closed Socket faults as `sock_port`
  does. `sock_port` names the LOCAL port and `sock_peer` the REMOTE address:
  R56 rejected a `local` qualifier only because nothing remote existed yet. A
  `str`, not a struct: the stdlib has no address type and a log needs only
  the text. Considered and rejected: `sock_peer_addr` / `sock_remote_addr`
  (R56 rejected the qualifier; the shelf's members are one word after the
  prefix), a `Socket.peer` method (I3: the I/O family has no methods), and
  carrying the port (`"a:p"` needs parsing and bracket rules for IPv6; a later
  `sock_peer_port` can add it). The runtime seam `velo_ipc_peer_addr` sits
  beside `velo_ipc_local_port` in `include/velo/ipc.h`.
  `Request.client: str = ""` — the last field, with a default, so a
  five-argument `Request(...)` built by hand still compiles; `serve`,
  `serve_tls` and the `serve_ready*` drivers fill it untruncated, the
  handler decides. Rejected: `peer` (the socket's view; a `Request` is the
  server's view of its client) and `remote_addr` (Go's name, where it holds
  the port too; two words for one idea).
  `truncate_ip(addr: str) -> str` — R3, the verb the user's ruling used
  (IPv4 to /24, IPv6 to /48), on `http` beside the field it shortens; junk
  answers `""`. Rejected: `anonymize_ip` (overclaims: a /24 is pseudonymous,
  not anonymous), `mask_ip` (vaguer), `truncate_addr` (an "addr" may carry a
  port). Enforcement: review; pinned by test_ipc and test_lang_codegen_peer
  (197_sock_peer.velo, 198_http_client.velo).
- **R256 — `signals.Signal.USR1` (gitea #2215, ruled by main 2026-12-17).**
  R145's shape: the signal's name without its `SIG` prefix, R4 ALL_CAPS,
  valued at its Linux number (10) on every platform (macOS numbers SIGUSR1
  30; the runtime maps it), so `int(Signal.USR1)` is what a taking channel
  receives. POSIX only: `catch` answers False for it on Windows, which has
  no such signal. C side: `VELO_STOP_SIGNAL_USR1` beside R145's numbers.
  Enforcement: review; pinned by test_stop_signal, `tools/stop_signals.sh`'s
  `stop_usr1_*` rows and the codegen case `sig_catch_answers`.
- **R258 — `http.serve`/`serve_ready`'s `max_conn_requests=`,
  `http.default_max_conn_requests` (ruled by main 2026-12-17).** R210's count
  cap: `max_<what>`, 0 is no cap, a negative value faults. It pairs with
  `max_conns` and says per connection: a bare `max_requests` would read as a
  total for the whole server, the way `max_conns` counts. Default 100,
  Apache's MaxKeepAliveRequests default (nginx's keepalive_requests is 1000):
  it bounds what one kept-alive connection can hold between requests. The
  default constant keeps the keyword's name with no unit suffix, since it is
  a count (as `csv.default_max_fields` and `httpclient.default_max_idle` keep
  theirs). The last response
  says `Connection: close`. Enforcement: review; pinned by
  test_lang_codegen_dos (164_dos_hostile_peers.velo: `http_max_conn_requests`,
  `http_max_conn_requests_negative_fault`).
