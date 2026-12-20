<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# `logging`: Python's logging, on velo's C log module (gitea #1452)

## Current state (2026-12-05): RULED, L0..L4 built (complete), message cap

Step 1 of #1452 (from #1276, stdlib breadth, 0.1.4). The user ruled DEC-LOG-1..19
all (a), as recommended (2026-11-21). BUILT: L0 (`error` as a name after `.`,
`task`, `def`; `expect_name` in `parser.c`, the two hints, `--uses` reads it);
L1 (the C channel: `velo_log_line_write`, `velo_logging_*` in
`src/velo/utils/logging.c`, `tests/unit/test_logging.c`); L2 (the module:
`src/velo/lang/stdlib/logging.velo`, natives via `logginglang.h`, pins in
`test_lang_codegen_logging`, `logging_stderr.velo`, the example). A
configuration fault is positioned in the module (`<logging>`), as every
stdlib fault is, not at the caller's line (section 6). L3: `Logger.set_level`
/ `Logger.level()` (an exact-name table in the C channel, `root` is the
root's threshold; `velo_logging_{set_level,level,enabled_for}`) and
`basic_config(datefmt=)` (C89 `strftime` conversions only: a Windows CRT
stops on an unknown one); `get_logger("")` is the root, as Python's. Once any
logger has a level of its own, a record of every non-root logger takes the
channel's lock to read the table: the one-atomic-load fast path holds only
while none has. L4: a bare `__name__` folds in the checker's IDENT arm
(`fold_module_name`, `typecheck_expr.c`) to the module's dotted name
(`mod_qualifier`) or `"__main__"`, after a local, const or task of that name;
no backend change. A template or procedural macro reading it is refused when
expanded in another module (DEC-MACRO-5); an item macro's synthesized code
belongs to the decorated declaration's module, so it reads that module's.
An `--emit-lib` / `--emit-module` unit's own `__name__` is its file stem
(DEC-LOG-22 a): the driver stamps `program->unit_name` before the first check.
A record's message is cut past `basic_config(max_message_bytes=)`, 16 KiB by
default (gitea #2021, DEC-DOS-14 (a); no rate limit). NEXT: the
later-by-ruling list (section 10).

**Recommendations, one line each:**
1. Module `logging` (R9, flat by DEC-PKG-9). A Python user's first lines work
   with two spellings changed: `get_logger`/`basic_config` (R3 snake_case),
   and an f-string instead of `%`-args (section 2).
2. `logging.error(...)` does NOT PARSE today: `error` is a keyword (the
   `error struct` marker). Slice L0 lets the parser take `error` as a member
   and a task/method name. Prerequisite; DEC-LOG-2.
3. Levels are Python's `int` constants (`DEBUG` = 10 ... `CRITICAL` = 50).
4. A second CHANNEL in `src/velo/utils/log.c`: its own level, format and
   destination, sharing the C writer's one-line, one-write path. It ignores
   `--log-level`/`--log-file`/`VELO_LOG_*`, which stay the runtime's own
   diagnostics: a native app has no CLI, so a shared setting would make the
   backends disagree (section 4, DEC-LOG-11).
5. Format: Python's `%(key)s` with keys `asctime levelname levelno name
   message`, `-` and width; Python's defaults (`WARNING`, stderr,
   `%(levelname)s:%(name)s:%(message)s`). An unknown key faults at config.
6. Cost when disabled: no timestamp, format or write (one native call). The
   message ARGUMENT is still evaluated, as in Python for an f-string; hot
   paths guard with `is_enabled_for` (Python's `isEnabledFor`). A lazy form
   needs macro work that is not there yet (section 5, DEC-LOG-9).
7. No `exception()`: velo has no "current exception" to attach (R3, as R18
   rejected `loads`/`dumps`); a `match` arm logs what it bound (section 1).
8. Slice 1 has stderr and a file (`filename=`, `filemode=`). Out of scope:
   handler objects, `stream=`, rotation, filters, propagation trees,
   `dictConfig`, call-site fields (`%(lineno)d`, ...).
9. Many tasks on many cores: a record is one buffered line, one stdio call
   under stdio's lock, as the C writer already does; config is published
   under a mutex, the level read atomically; the config belongs to one
   program run. Windows: the same writer (CRLF in one write); no syslog.

**Slices (section 10):** L0 parser (`error` as a name); L1 C channel + unit
tests; L2 the `logging` module, both backends, parity + system rows, docs;
L3 per-logger levels + `datefmt`; L4 module `__name__`. L0..L2 fit 0.1.4.

**Probes** (VM, caged, `build/src/velo` at 93fd5a37; programs under
`/var/tmp/velo-scratch/logging-probe/`): `lg.error(...)`, `def error`,
`task error` are parse errors (`expected an attribute name but got
KW_ERROR`); `debug info warning critical log` as module tasks, a `Logger`
struct with methods, `int` and enum-typed level consts, keyword defaults all
work; `@lg.debug(...)` (a dotted macro) is `unknown attribute '@lg'`, and a
`from lg import debug` macro reaching `lg`'s own helper is "not imported".

## 1. What a Python user types first

```python
import logging
logging.basicConfig(level=logging.INFO,
                    format="%(asctime)s %(levelname)s %(name)s: %(message)s")
log = logging.getLogger(__name__)
log.info("loaded %d rows from %s", n, path)
try:
    load(path)
except OSError:
    log.exception("load failed")
logging.warning("disk almost full")
```

The velo program for the same first hour, under the recommendations:

```python
import logging

task main() -> int:
    """..."""
    logging.basic_config(level=logging.INFO,
                         format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    log = logging.get_logger("app")          # `__name__` from L4
    log.info(f"loaded {n} rows from {path}")
    match load(path):
        case IoError(p, code):
            log.error(f"load failed: {p} ({code})")
        case rows:
            ...
    logging.warning("disk almost full")
    return 0
```

The minimal surface (L2), every name a DEC in section 9:

| Name | Shape | Python |
|---|---|---|
| `NOTSET DEBUG INFO WARNING ERROR CRITICAL` | `int` consts 0/10/20/30/40/50 | same |
| `debug info warning error critical` | `task f(msg: str) -> None`, the root logger | same |
| `log` | `task log(level: int, msg: str) -> None` | same |
| `is_enabled_for` | `task is_enabled_for(level: int) -> bool`, root | `root.isEnabledFor` |
| `Logger` | `struct Logger: name: str` | class `Logger` |
| `Logger` methods | the five, `log`, `is_enabled_for`; L3: `set_level`, `level()` | `setLevel`, `level` |
| `get_logger` | `task get_logger(name: str = "root") -> Logger` | `getLogger` |
| `basic_config` | keyword-only `level format filename filemode force`; L3: `datefmt` | `basicConfig` |

Left out of L2 on purpose: `%`-args (DEC-LOG-10), `exception` (DEC-LOG-8),
`warn`/`fatal` (aliases; `warn` deprecated), `setLevel` (L3, DEC-LOG-16),
`datefmt` (L3), `stream=` and handler objects (DEC-LOG-12), `shutdown` (every
record is flushed, section 7).

## 2. The `error` keyword (blocks `logging.error` today)

`error` is a reserved word (`src/velo/lang/lexer.c:240`) whose one job is the
`error struct Name:` declaration marker
(`src/velo/lang/parser_decl.c:1874-1890`).
The member parse takes only an identifier after `.`
(`src/velo/lang/parser_expr.c:1183-1187`), and a task or method name the
same, so all three of `logging.error(...)`, `log.error(...)` and the module's
own `task error(...)` are parse errors (probed). Python has no `error`
keyword, so this is the first line a Python user's code fails on.

Slice L0 makes `error` a name in three positions: after `.`, after `task`, and
after `def`. `error struct` keeps its meaning, and `error` still opens a
declaration at column 1 (`parser_decl.c:1690`). A bare `error(...)` call in
an expression stays a parse error, so `from logging import error` is refused
with a hint that names the dotted call. The same rule means a module cannot
call its own `task error` bare: only importers reach it, so `logging.velo`'s
tasks share a private helper. Python's own soft keywords (`match`,
`case`) are the precedent for a word that is a keyword in one position and a
name in another.

## 3. The C log module today (what `logging` builds on)

- **Levels** (`include/velo/utils/log.h:59-72`): `DEBUG INFO WARNING ERROR
  CRITICAL FATAL`, ordered 0..5; names `debug`..`fatal`
  (`src/velo/utils/log.c:33-36`). Line prefixes are `DEBUG INFO WARN ERROR
  CRIT FATAL` (`log.h:107-118`), not Python's `WARNING`/`CRITICAL`.
- **Filter** (`log.h:99-104`): `VELO_LOG` compares `g_velo_log_level` BEFORE
  calling `velo_log_output`, so a disabled C call evaluates no argument and
  formats nothing. This is the C macro's laziness; velo has no macro that
  can do the same today (section 5).
- **Writer** (`log.c:78-166`): `[YYYY-MM-DD HH:MM:SS] [LEVEL] [file:line]
  msg`, local time via `localtime_r` (POSIX) or the per-thread `localtime`
  of the Windows CRTs (`log.c:92-106`); the line is built in one buffer
  (stack, heap past 1 KiB) and written in ONE stdio call, then flushed
  (`log.c:109-116`, `165`). `velo_text_puts` keeps it one stdio call
  (`fputs`; one `fwrite` with the Windows CRLF)
  (`src/velo/core/text_out.c:21-48`, `92-98`).
- **State**: two plain globals, `g_velo_log_level = INFO` and
  `g_velo_log_stream = NULL` (`log.c:25-26`). NULL discards. A native
  executable's driver (`tests/system/codegen_driver.c`) sets stderr at the
  warning level, or at `VELO_LOG_LEVEL`, unless something configured logging
  before its `main` runs (#1656).
- **Configuration is the executable's** (CLAUDE.md, "the engine does not
  parse the CLI or own logging policy"): `--log-level`, `--log-file`,
  `--verbose`, `--quiet`, `--syslog` (`include/velo/cli_options.spec:47-58`,
  env `VELO_LOG_LEVEL`/`VELO_LOG_FILE`, spec line 39-40). `main.c:1056-1078`
  bends the level by mode (the default is `warning`): `--verbose` `debug`,
  `--quiet` `warning` over any `--log-level`, `--emit-c` and
  queries `error`. `velo_log_set_destination` opens a file with `"wb"`
  (truncates) and falls back to stdout with a stderr line on failure
  (`log.c:53-76`).
- **Syslog** (`log.c:204-228`, `297-340`): `--syslog` pipes fd 2 to a reader
  thread that
  maps a line to a priority by parsing the C prefix; any other line is
  `LOG_ERR`.

## 4. The mapping: what is C, what is velo

velo has no mutable module-level state (`const` is the only top-level binding;
`docs/classifier-app-design.md:2006`), so the configuration `basic_config`
sets cannot live in `logging.velo`. It lives in C, in the log module, as a
second CHANNEL beside the runtime's diagnostics:

| | Runtime diagnostics (today) | `logging` channel (new) |
|---|---|---|
| Who writes | `VELO_INFO(...)` etc. in C | `logging.velo` through natives |
| Level | `g_velo_log_level`, CLI-set | its own, default `WARNING` (30) |
| Levels | enum 0..5 | Python ints; any int (15 renders `Level 15`) |
| Destination | `g_velo_log_stream`, NULL in a native app | its own, default process stderr |
| Format | fixed, `[time] [LEVEL] [file:line]` | `%(key)s`, set by `basic_config` |
| Set by | `main.c` from the CLI | `basic_config`, both backends alike |
| Writer | one buffer, one write, flush | the SAME helper, factored out of `velo_log_output` |

Velo-side (`logging.velo`): the constants, `Logger`, `get_logger`, the level
tasks (each one native call with the level, the logger name and the message),
`basic_config`'s defaults and keyword checking. C-side: the channel state, the
format parser (once, at config), the record renderer, the shared line writer.

**Why not share the CLI's level (DEC-LOG-11).** (a) A shared level gives
`velo --log-level info prog.velo` INFO records and `./prog` none (no CLI,
NULL stream): the two backends would print different stderr for one program,
the costliest defect class there is (the CLI default became `warning` with
#2118, which narrows the gap but does not close it). (b) `--quiet` and shell runs would change what a program logs
(`main.c:1067`). (c) `--log-level debug` would mix engine chatter into the
user's records. Independent channels keep parity by construction, and a
Python user configures logging the Python way. The runtime's own lines and the
program's records still share fd 2 by default; each line stays whole.

## 5. Formatting, and cost when a level is disabled

**The format language (DEC-LOG-7).** Python's `%`-style: `%(name)s` keys with
an optional `-` (left-justify) and width (`%(levelname)-8s` is common), and
`%%`. Keys in L2: `asctime` (local time, `2026-11-21 16:58:40,123`: Python's
default form, milliseconds after a comma), `levelname` (`DEBUG INFO WARNING
ERROR CRITICAL`, else `Level <n>`), `levelno`, `name`, `message`. An unknown
key or a malformed hole faults at `basic_config` (stricter than Python, which
raises `ValueError` only for a malformed format and reports an unknown key per
record on stderr without stopping). The format is parsed ONCE into a token list;
a record walks it. The
reason for Python's spelling over a brace form: a Python user's format string,
copied from an existing config, must work unchanged; nothing else is gained by
a velo form, and `{}` would read as an f-string hole that is not one.

**Cost.** By design, with the level disabled the C channel does nothing past
one atomic load and compare: no clock read, no format, no write. What remains
is the call itself (one native call) and building the ARGUMENT. In velo the
argument is an f-string, which `logging.debug(f"...")` builds before the call,
exactly as Python does for an f-string (Python is lazy only for `%`-args).
Measured on the VM (Debug build, 2,000,000 iterations, caged; the check is a
velo task standing in for the native one, `return level >= 30`): a loop of
`if enabled(10): n = n + len(f"value {i} of {n}")` took 1.42 s; the same loop
calling `sink(10, f"value {i} of {n}")`, which builds the message and then
checks, took 5.07 s. The message dominates; the check is cheap.

**The guard (recommended).** Python's own hot-path idiom, `if
log.is_enabled_for(logging.DEBUG): log.debug(f"...")`: zero language work, the
same on both backends.

**A lazy form (DEC-LOG-9), not in L2.** Options:
- (a) Eager functions + the guard. Recommended.
- (b) Template macros, `@logging.debug(f"...")`: a hole read once, outside a
  loop, is substituted where it stands, so the f-string would run only when
  enabled (`docs/lang/ref-08-deriveiter-a-derived-traversal.md:177-179`). Blocked twice today (probed): a
  dotted macro invocation is `unknown attribute '@lg'`, and a template's free
  names resolve at the USE site, so the macro cannot reach `logging`'s own
  helpers without the caller importing them (lang/ref-08-deriveiter-a-derived-traversal.md:304-310, the v1
  limit at 599-603). Also a different spelling from Python.
- (c) Lazy parameters as a language feature (a `msg` the callee evaluates
  after its own check, Scala's by-name). General, large (checker, both
  backends, the shared plans).
- (d) A `() -> str` lambda variant (`debug_lazy(lambda: f"...")`). Noisy.

**`%`-args (DEC-LOG-10).** `log.info("x=%s", x)` is refused (too many
positional arguments). Python's lazy `%`-args are a `*args` of mixed types,
which is boxing; a `*args: str` would make the caller convert each value
eagerly, so it saves nothing. Optional: a checker hint for this call shape
that names the f-string.

## 6. Handlers: slice 1 and what is out of scope

**L2:** process stderr (the default) and a file: `basic_config(filename=...,
filemode="a")`, opened by the C channel (`"ab"`, binary like every velo
message stream, `text_out.h:8-13`). Python's default mode is `"a"`; the C
module's `--log-file` uses `"wb"` (truncate, `log.c:66`): the `logging`
channel follows Python.

**`basic_config` semantics (DEC-LOG-6):** Python's: the FIRST call
configures, a later one is a no-op unless `force=True`. Records logged before
any call use the defaults (section 5). Python's module-level functions also
CALL `basicConfig()` when nothing is configured, so a later `basicConfig`
without `force` is silently ignored; DEC-LOG-14 decides whether velo copies
that (recommend not: an unconfigured record does not lock the
configuration). Python's subtlety that a NAMED logger
before any config prints the bare message (its "last resort" handler) is not
copied: unconfigured records always use the default format (DEC-LOG-14).

**A configuration failure (DEC-LOG-13):** a bad format or an unopenable file.
(a) Fault in `basic_config` (`runtime error: logging: <why>`, both backends).
BUILT so, positioned at `<logging>` (the `fault` inside `basic_config`), as
every stdlib fault is: velo has no way yet to blame a fault on the caller's
line, so the caller's `path:line:col` this option first promised is
follow-up work. (b) `-> None ! LoggingError`. (c) The C module's precedent: one
stderr line, keep stderr. Recommend (a): Python's uncaught `ValueError`/
`OSError` ends the program the same way; (b) puts a `!` on every
configuration line for a failure that is almost always a typo.

**Out of scope at first:** handler and formatter objects (`StreamHandler`,
`FileHandler`, `Formatter`, `addHandler`), `stream=`, rotation
(`RotatingFileHandler`), filters, the propagation tree (`a.b` inheriting from
`a`), `dictConfig`/`fileConfig`, `LoggerAdapter`, `QueueHandler`,
`extra=`/`exc_info=`/`stack_info=`, call-site fields (`%(filename)s
%(lineno)d %(funcName)s %(module)s %(pathname)s`, which need the compiler to
pass a source position), `%(process)d %(thread)d`, the `{`/`$` styles, a
syslog priority per level (under `--syslog` a `logging` record lands as
`LOG_ERR`, `log.c:204-228`).

## 7. Task safety, both backends, Windows

- **Many tasks, many cores.** A record is rendered into one buffer and
  written with one stdio call, atomic against every other stdio call on the
  stream (stdio's per-call lock), then flushed: the property the C writer
  already has (`log.c:109-116`), shared, not re-implemented. Two records
  never interleave mid-line; their order across cores is the order they take
  the stream's lock.
- **Configuration under concurrency.** The level is an atomic `int`, read
  relaxed on the fast path (a disabled record touches nothing else). The
  format tokens and the `FILE *` are published under a mutex
  (`velo/core/sync.h`, both platforms); a record renders and writes under
  it, so `force=True`, which swaps the tokens and the `FILE *` under it and
  closes the old file before releasing it, can never close a stream a record
  is writing (or free the tokens it reads).
  L1 pins it with a threaded unit case that `nightly-tsan` runs
  (`tools/tsan_cores.sh`); the
  runtime's own `g_velo_log_level` is a plain global, safe today only because
  the CLI sets it before the engine starts.
- **The time.** `localtime_r` (POSIX), the per-thread `localtime` (Windows),
  as `log.c:92-106`; seconds and milliseconds come from ONE
  `velo_clock_realtime_ns()` read (`include/velo/timer.h:55-64`;
  `velo_clock_now_ns` is a steady counter), so a timestamp never straddles a
  second.
- **Lifetime.** The channel's configuration belongs to one program run: the
  VM entry (`velo_lang_run_vm_prepared`, which `velo_lang_run_vm` and the
  driver both reach) calls `velo_logging_reset` before and after
  each program, closing a `filename=` file, and `velo_log_cleanup` calls it
  too; a native app's ends with the process. Without that, the shell, the
  `--serve` daemon and the in-process test harness
  (`tests/unit/lang_codegen_harness.c` runs every case's VM half in one
  process) would carry one program's `basic_config` into the next.
- **It never parks.** A record is a blocking stdio write on the scheduler's
  thread, like the runtime's own diagnostics; a full stderr pipe stalls that
  thread. It does not go through the task's `stderr()` slot (README "Per-task
  streams and pipes"), so `set_stderr(...)` does not redirect records
  (DEC-LOG-12), as Python's `StreamHandler` binds `sys.stderr` once.
- **Both backends.** The module is velo source plus native rows into ONE C
  core, so the VM and the native app run the same renderer and writer (the
  shared-core posture `emit.velo:3-7` records). `assert_codegen` and
  `parity.sh` compare stdout, exit status and the fault line, never other
  stderr, so they cannot see a record. L2 pins with (0) the harness's stderr
  seam (`assert_codegen_stderr_count` / `codegen_compile_run_capture_stderr`,
  `tests/unit/lang_codegen_harness.c:928-1104`), used or extended, (1) parity
  cases that log to a RELATIVE `filename=` and print
  the file back (no `asctime`, so the text is fixed; relative for wine), and
  (2) `run_tests.py` rows comparing stderr on both backends. The shared core
  makes parity blind to a renderer bug, so the cases assert ABSOLUTE lines.
- **The binding.** `@native` rows (`emit.velo:18`, `native.c:2664-2668`) need
  no libffi, so a `-DVELO_EXTERN=OFF` build keeps `logging` on the VM; a row
  takes one argument kind (`native.c:2655-2668`), so a `(level, name, msg)`
  record needs either a new row shape or `@extern` host symbols as `sys`
  does (`sys.velo:27-37`, which need libffi on the VM). L1 decides by
  measuring; not a public name.
- **Windows.** The same writer (one `fwrite` with CRLF), file I/O on both, no
  syslog. Wine rows use a relative path (CLAUDE.md, Windows).

## 8. The C-side surface (L1)

New in `include/velo/utils/log.h`, runtime layer (`velo_core`), every name a
DEC (DEC-LOG-18):

- `velo_log_line_write(FILE *, const char *)`: the one-buffer, one-write,
  flush helper `velo_log_output` and the channel share.
- `velo_logging_configure(int64_t level, const char *format, const char
  *datefmt, const char *path, const char *mode, int64_t max_message, bool
  force, char *err, size_t errcap)`: `basic_config`; false with the reason
  in `err`, which the module turns into the fault. `max_message` bounds a
  record's message (`VELO_LOGGING_MAX_MESSAGE_DEFAULT`, 16 KiB; 0 none;
  gitea #2021, DEC-DOS-14 (a)).
- `velo_logging_enabled(int64_t level)`: the fast check.
- `velo_logging_record(int64_t level, name, name_len, msg, msg_len)`: render
  and write (spans: a velo `str` is not NUL-terminated).
- `velo_logging_reset(void)`: for tests and teardown (closes a file).

## 9. Decisions (the naming freeze applies: `docs/lang/naming.md`)

**DEC-LOG-1, module name.** (a) `logging` (Python's; R9 lowercase single
word, `naming.md:496`; flat, as DEC-PKG-9 rules a module with no family,
`docs/packages-design.md:432-438`). (b) `log`: reads as the C module and as
`math.log`. **Recommend (a).**

**DEC-LOG-2, the `error` keyword.** (a) L0: `error` is also a NAME after `.`,
`task` and `def` (section 2). (b) Make `error` contextual everywhere (only
before `struct`): wider; 27 lines across 16 files under `src/` and `include/`
name `KW_ERROR` (one in the generated prelude token table), most of them the
error-struct marker `decl->op`. (c) Rename the function (`err`, `log_error`):
breaks the first line a Python user writes. **Recommend
(a)**, raised as R10's second note beside `del` (`naming.md:497-504`).

**DEC-LOG-3, the level functions.** `debug info warning error critical` and
`log(level, msg)`, Python's (R3 borrowed spelling, `naming.md:451-454`).
Omitted: `warn`, `fatal` (aliases; `warn` deprecated), `exception`
(DEC-LOG-8). `log` beside `math.log` is fine: both are reached dotted.
**Recommend as listed.**

**DEC-LOG-4, levels.** (a) `const NOTSET DEBUG INFO WARNING ERROR CRITICAL:
int` = 0/10/20/30/40/50, Python's values; `level: int` everywhere, a custom
level is any int. ALL_CAPS breaks the "velo constants are never shouted"
shelf (`naming.md:1404-1406`); this is a SECOND exception on R83's ground
(`naming.md:3119-3121`: the names ARE a borrowed table, there the RFC opcodes
`websocket.velo:59-63`, here Python's level table), recorded as its own R-row.
(b) `enum Level` with those values: its members are R4 ALL_CAPS with no
exception, but `logging.Level.DEBUG` is not what a Python user types, and the
`const DEBUG: Level = Level.DEBUG` aliases that fix that (probed: works) are
shouted consts again; no custom levels. **Recommend (a).**

**DEC-LOG-5, the logger type and factory.** `Logger` (R2 CapWords, Python's
class name), a value struct with one field, `name: str`; `get_logger(name:
str = "root") -> Logger`. Python's `getLogger` is camelCase, which R3 does not
borrow (velo ships no camelCase name; R125 already re-cased a borrowed name,
Python's `list_iterator` as `ListIter`, `naming.md:3779-3781`); same for
`basicConfig`, `isEnabledFor`, `setLevel`. Option: a checker hint row so
`getLogger` says
`get_logger`. `get_logger("a")` twice gives two equal values, not one shared
object: harmless while a logger carries only its name (L3 keys levels by
name). **Recommend `Logger` + `get_logger`, with the hint.**

**DEC-LOG-6, the config call.** `basic_config(*, level: int = _UNSET, format:
str = "%(levelname)s:%(name)s:%(message)s", filename: str = "", filemode: str =
"a", force: bool = False) -> None`: keyword-only (Python's takes `**kwargs`
only), kwargs keep Python's names (R6, `naming.md:460`; `filemode` solid as
borrowed); first call wins unless `force`. `format` shadows the builtin only
inside the task (probed: works). Three small choices: an omitted `level` (a
private sentinel `_UNSET` = -1) means `WARNING` on a first call and
"unchanged" under `force`, as Python leaves the level alone (the alternative,
`level: int = WARNING`, resets it on every `force`); `filename=""` means
stderr (Python uses `None`); a `filemode` other than `"a"`/`"w"` faults as
DEC-LOG-13. **Recommend as written.**

**DEC-LOG-7, the format language.** (a) Python's `%(key)s` subset (section 5).
(b) A brace form `{levelname}`. (c) Both, `style=`. **Recommend (a)**; a `{`
style later only if asked.

**DEC-LOG-8, exception logging.** (a) No `exception()`: velo errors are
values, there is no current exception and no traceback, so the borrowed name
would carry different semantics (R3's test, the argument R18 made against
`loads`/`dumps`, `naming.md:736-743`); the `match` arm that handles the
error logs what it bound (section 1). (b) A velo-named `error_value(msg, e)`
rendering
`<TypeName>: <__str__>` as the driver renders an escaped error
(`docs/lang/error-model.md:177-180`). **Recommend (a)**; (b) when a program
needs it.

**DEC-LOG-9, laziness.** Section 5, options (a)..(d). **Recommend (a)**, the
eager call plus `is_enabled_for`; a lazy form waits for a measured need and
for the macro gaps (b) needs.

**DEC-LOG-10, `%`-args.** Refused (boxing); optional checker hint. **Recommend
refusing, with the hint.**

**DEC-LOG-11, the CLI.** (a) Independent channel; `--log-level`,
`--log-file`, `--verbose`, `--quiet`, `VELO_LOG_*` stay the runtime's. (b)
Shared level. (c) Independent, plus an env override read by both backends
(a new `VELO_LOGGING_LEVEL`). **Recommend (a)** (section 4); (c) if a program
needs to be turned up without an edit.

**DEC-LOG-12, the destination.** (a) Process stderr (default) or `filename=`;
not the task's `stderr()` slot. (b) The task's slot (follows `set_stderr`,
can park). **Recommend (a)** for L2; `stream=` with a `File` is a later DEC.

**DEC-LOG-13, a configuration failure.** Fault / `! LoggingError` / warn and
fall back (section 6). **Recommend the fault.** (Built at `<logging>`, not
the caller's line: section 6.)

**DEC-LOG-14, unconfigured output.** (a) Python's `basicConfig` defaults for
every record, named loggers included (Python prints a named logger's bare
message before any config), and a record never configures: a later
`basic_config` still takes effect. (b) Copy Python exactly: a module-level
level function configures the root when nothing is, so a later
`basic_config` without `force` is ignored. **Recommend (a)**: the uniform
default, and no configuration locked by an early record.

**DEC-LOG-15, `__name__` (L4).** (a) A bare `__name__` at module scope is the
module's dotted name (`gpu.cuda`), `"__main__"` in the entry module, folded
to a `str` literal by the checker (no backend change; R8 Python dunder
spelling, `naming.md:492-495`). `<task>.__name__` already exists as a task
reflection dunder (`typecheck_expr.c:666-694`); a bare module-scope
`__name__` is a second meaning of the same dunder. (b) No `__name__`: loggers
are named by
literal. **Recommend (a), as L4**; L2 works with literals.

**DEC-LOG-16, per-logger levels (L3).** `Logger.set_level(level: int)` and
`Logger.level() -> int` (R7 pair, `naming.md:473`; Python's `setLevel`),
held in the C channel by exact name, no hierarchy; a record passes when it
clears its logger's level, else the root's. `level()` answers the logger's
OWN level, `NOTSET` when unset, as Python's `Logger.level` attribute; the
resolved one (Python's `getEffectiveLevel`) is a later DEC if needed.
**Recommend, as L3.**

**DEC-LOG-17, `datefmt` (L3).** `basic_config(datefmt=...)`, a `strftime`
pattern (Python's name and meaning). **Recommend, as L3.**

**DEC-LOG-18, the C names** (section 8): `velo_log_line_write` and the
`velo_logging_*` family, `velo_logging_` marking the channel the `logging`
module drives. **Recommend as listed.**

**DEC-LOG-19, the enabled check.** (a) `is_enabled_for(level: int) -> bool`,
module-level (root) and on `Logger` (R3: Python's `isEnabledFor` snake_cased;
an `is_` predicate, R5). (b) The `Logger` method only, as Python. (c)
`is_enabled(level)`. **Recommend (a)**: the module-level form is a velo
addition for the root logger's hot-path guard.

## 10. Slices (one commit each)

- **L0, `error` as a name** (DEC-LOG-2): parser only (`parser_expr.c`, the
  task and method name parse), a hint for a bare `error(` call; parser and
  checker unit tests, a parity case with a struct method `error` called
  dotted; R10 note in naming.md. No backend change.
- **L1, the C channel** (DEC-LOG-11/12/13/18; the lifetime reset): factor
  `velo_log_line_write`
  out of `velo_log_output` (behaviour unchanged), the channel state, the
  format parser, the renderer; `tests/unit/test_log.c` cases for each key,
  width, an unknown key, a file in append mode, `force`, a disabled level
  writing nothing; a threaded case (lines whole).
- **L2, the `logging` module** (DEC-LOG-1, 3..10, 14, 19):
  `src/velo/lang/stdlib/logging.velo` (runtime: the LGPL runtime SPDX header,
  as `emit.velo`),
  the natives on both backends, parity cases over a relative `filename=`
  (`assert_codegen`), `run_tests.py` rows comparing stderr on both backends,
  `examples/logging_basics.velo`; docs: README standard library, naming.md
  R-row, NEWS.
- **L3, per-logger levels and `datefmt`** (DEC-LOG-16/17).
- **L4, `__name__`** (DEC-LOG-15): checker fold, both backends see a literal.
- **Later, by ruling:** a lazy form (DEC-LOG-9), `stream=`, handler objects,
  call-site fields, a `{` style, rotation.
