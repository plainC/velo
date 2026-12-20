<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
**Caching a rendered page.** A rendered page is a `str`, so a `shared
Dict[str, str]` holds it and every handler, on any core, reads it without a
lock or a message. Two patterns, both in `examples/html_cached.velo` (run it
with `velo --cores 4` too: the output is the same):

```python
# render on change: the owner task republishes, a handler only reads
pages["/"] = page(items)                 # in the owner, after each change
response_html(200, pages["/"])           # in the handler

# render on request: key by the inputs, render on a miss, keep the first
key = f"/item/{p.name}:{p.stock}"
if key in cache:
    return response_html(200, cache[key])
return response_html(200, cache.setdefault(key, item_page(p)))
```

(`setdefault` takes a value that is already computed, so test `key in cache`
first or every request renders.) Resolve the item FIRST and answer an unknown one 404 before any insert: a
shared `Dict` never evicts, so key by route and version, never by raw
request text. A cached fragment goes back into a tree through `html.raw(s)`.

The **`path`** module is where the operator overloading above earns its place:
`/` joins, so a program never spells a separator and is therefore portable —
the rules for joining, splitting and detecting a root come from the platform it
runs on. Build a `Path` with `make()` (which normalizes; the struct
constructor stores its argument verbatim), and reach for `str(p)` when handing
one to `open()`.

```python
from path import make, name, parent, suffix

task main() -> int:
    """..."""
    p = make("data") / "reports" / "q3.csv"
    print(name(p), suffix(p), str(parent(p)))
    return len(str(p))
```

Most of it is **lexical** — `make`, `/`, `name`, `parent`, `stem`, `suffix`,
`with_suffix`, `parts` and `is_absolute` never touch the disk, so each is a
total function of its input, and `..` is KEPT (only the filesystem knows
whether collapsing it is right across a symlink). Four operations DO look:
`exists`, `is_file`, `is_dir` and `size`, each one `stat`. To the three
predicates **a missing path is an ANSWER** (`exists(p)` is false). `size(p)`
is `int ! IoError`: a regular file's size, else IoError 1403 (NOT_FOUND) for
a missing path, 1407 (IS_DIR) for a directory, 1400 for anything else, read
with `fs.error_kind`. The directory cursor `dir_request(s)` (`int ! IoError`:
1403, 1406 NOT_DIR, 1402 SANDBOX) and the shell session's `cwd_set(target)`
(`None ! IoError`) fail the same way.
`is_symlink` is the one that does NOT follow a link (`lstat`): it asks about
the entry itself, so a reader confined to one directory can refuse a link
leading out of it.

And "portable" describes the *manipulation*, not the values: `"C:/x"` means
something only on Windows, and comparison follows the platform, so
`make("A") == make("a")` is true there and false elsewhere — which is what
makes a `Path` behave like a filesystem name when used as a dict key. The
module is velo over `str` apart from five `@native` bindings: the platform
predicate — whose answer must come from C, because the emitted program is
compiled later and possibly for a different target — and the four `stat`
queries, which need a syscall velo has no other way to reach.

Some standard modules bind the runtime's *own* C rather than an external
library. `tls` reaches the runtime's TLS shim through a **host-symbol
`@extern`** — one with no `lib=`:

```python
@extern[header="velo/tls.h", name="velo_tls_available"]
task available() -> bool
```

Where a binding names `lib="m"` (an external library the VM `dlopen`s), a host
binding omits `lib=` entirely: the symbol is one already in the running process,
resolved on the VM by `dlopen(NULL)` (exactly how a plugin resolves `velo_*` from
the host) and by the C backend as a plain direct call linked against the same
runtime — which never had a library concept to begin with. So `@extern`'s `lib=`
is *optional*: present it names an external library, absent it means "a symbol
this program is already linked with".

`regex` (`search`/`fullmatch`/`group`/..., over the Thompson/Pike NFA engine the
lexer itself is built on) binds through `@native` rows instead, as `math` does,
so it needs no libffi on the VM:

```python
@native[module="regex", name="run"]
task _run_text(pattern: str, text: str, mode: int, pos: int, max_program: int, max_steps: int) -> str
```

One row runs every match and answers it as text (the spans, no match, a
pattern that does not compile, a spent budget); thin velo tasks turn that into
the typed answer, the same `math.floor` shape. Patterns are best written as raw
strings: `regex.search(r"\d+", s)!`.

Every helper is fallible: `search`/`fullmatch` are `bool ! RegexError`,
`group`/`search_group` `str ! RegexError`, `groups`/`search_groups`
`List[str] ! RegexError`, `search_span(_from)` `Tuple[int, int] ! RegexError`,
`group_count` `int ! RegexError`. A pattern that does not compile is a
`RegexError` naming the rule and the byte offset, and so is a match that spends
its step budget. A pattern built at run time goes through `regex.compile(pattern) ->
Regex ! RegexError`, which checks it once and keeps its limits: the
`RegexError`'s `msg` names the broken rule (`missing ')'`, `unterminated
character class`) and `pos` the byte offset into the pattern. A `Regex` carries
`pattern` and `groups` (its capturing groups, group 0 not counted) and answers
`search(text)`, `search_from(text, pos)` and `fullmatch(text)` with a `Match`
or `None` (each `! RegexError`). `m.group(n)` is `str | None ! RegexError`: `None` for a group that
did not take part in the match, `""` for one that matched empty, and a
`RegexError` (with `pos` -1) for a group number the pattern lacks; `m.span(n)`
is the byte offsets, `(-1, -1)` for a group that did not take part. There is no
anchored `match` method (`match` is a keyword): anchor with `^`.

A pattern from untrusted input is safe to compile: the compiled program holds at
most `max_program` instructions (`regex.compile(p, max_program=n)`; 0, the
default, is 65536, far above a hand-written pattern), and a counted bound that
would pass it is a `RegexError` "pattern too large" at its `{`, judged before
the bound is expanded, so `((a{1000}){1000}){1000}` (10^9 instructions) is
refused without allocating them. Compile work is bounded by the cap too
(quadratic in it for a long alternation); a large bound over a long operand
can be refused below the cap, and `max_program=` raises both limits. The engine is a Pike VM with no backreferences, so a match cannot blow
up exponentially, but its cost is linear in input times program: up to the cap
in thread-steps per input byte. So every match has a step budget,
`max_steps` thread-steps plus 8 per byte of the text (a byte costs every
thread it expands, its epsilon closure included, so the budget bounds what
the pattern costs per byte, not the text's length; `regex.compile(p,
max_steps=n)`; 0, the default, is 2^25, about 0.2 s of a Release build): a
match that would spend more is a
`RegexError` "step budget exhausted (N steps)" (`pos` -1, N the whole
budget: `max_steps` plus 8 a byte of the text)
instead of holding its scheduler thread. A caller that walks one text with
many searches (sed's `s///g`) charges them to ONE budget (`max_steps` plus 64 a byte of the text): `b =
regex.step_budget(text)` (a `StepBudget` with fields `left` and `total`),
passed as `regex.search_span_from(pattern, text, pos, n, budget=b)` to each
search, so the whole line is bounded, not each match.

```python
r = regex.compile(r"(\d+)-(\d+)?")!
match r.search(line)!:
    case None:
        print("no range")
    case m:
        lo: str | None = m.group(1)!
```

`datetime` splits the same way, and more of it is pure velo. Its **calendar
core** — a `DateTime` to the **microsecond** and `fromtimestamp` /
`fromtimestamp_us` / `timestamp` / `timestamp_us` / `isoformat` / `weekday` — is
the civil-from-days algorithm written in velo over integer `//` and `%`, so it is
FFI-free and parity-tested value-for-value (it runs on `-DVELO_EXTERN=OFF` like
`limits`). **Fixed offsets** are pure velo too: `at_offset(seconds, minutes)`
builds an *aware* value that `isoformat`s with a `+HH:MM` suffix, `astimezone`
re-renders the same instant at another offset, and `utcoffset` / `is_aware`
report the zone — all just arithmetic, no database. A value's zone is the
field `zone: Zone`, a sum `Naive | Fixed | Named`: `Fixed(offset_minutes)`
for a fixed offset, `Named(name, abbr, offset_minutes)` for a named zone
(below), so `match dt.zone` tells the three apart.

Two things reach outside, each a **host-symbol `@extern`** (so libffi on the VM,
a direct call on the C backend). **`now()`** binds `velo_clock_realtime_ns` (the
runtime's real-time clock, `velo/timer.h`) for the current UTC instant.
**`monotonic_ns()`** (gitea #413) is the monotonic clock (`velo_clock_now_ns`,
bound `@native` so it needs no libffi): arbitrary origin, never goes backwards,
immune to wall-clock steps and needs no engine init — use it, not `now()`, for
timeouts and deadlines (`http.write_response_tls` does).
**`in_zone(seconds, "America/New_York")`** binds `velo_tz_offset` /
`velo_tz_abbr` (`@native` registry rows, no libffi on the VM), which read the OS **zoneinfo** database (`velo/tz.h`) — so real
DST, historical transitions, and the zone abbreviation (`tzname`) are correct
*per instant*, and far-future dates beyond the transition table fall to the
zone's POSIX-TZ footer rule. Both backends read the same database, so a named
zone is value-for-value parity *and* matches the system `date`. `in_zone`
and `in_zone_us` return `DateTime ! TzError`: a zone the database does not
have fails `TzError(msg, zone)`, `zone` the name asked for. The database is
found in this order:
**`$TZDIR`** (a TZif tree, when set to an existing directory — the glibc/Python
convention), then `/usr/share/zoneinfo`, then — on Windows, which has neither —
the system **ICU** (`icu.dll`, Windows 10 1903+, loaded at run time). Offsets
from ICU are exact; its abbreviations are kept when they are tz-style (`EST`,
`GMT`), otherwise the IANA numeric form is used (`+01` for London's summer,
`+0530` for Kolkata), since ICU has no `BST`/`IST`. With none of the three,
every zone is unknown. The same conversion is a method —
`dt.to_zone("Europe/London")` (`DateTime ! TzError` too) re-renders an
existing value's instant in a named zone (where `dt.astimezone(minutes)`
re-renders at a fixed offset).

**Arithmetic** speaks velo's duration literals, which are whole-millisecond ints
(`1s` == 1000): `dt.add(ms)` / `dt.sub(ms)` shift the instant and `dt.diff(other)`
is the signed millisecond gap. The `+` / `-` operators are sugar for `add` / `sub`
through the `__add__` / `__sub__` [dunders](ref-09-id-object-identity.md#the-arithmetic-dunders--__add__-__sub__-__mul__-__truediv__-__floordiv__-__pow__-__mod__),
so `dt + 90 * 1s` reads naturally (the gap between two DateTimes stays the
explicit `.diff`, since a dunder has one signature). A **named-zone** value carries
its zone, so `+` / `-` *re-resolve* DST for the new instant — adding an hour across
a spring-forward boundary updates EST→EDT and jumps the missing wall hour; a naive
or fixed-offset value has no zone to consult and keeps a frozen offset.

```python
from datetime import in_zone, TzError

task main() -> int ! TzError:
    """..."""
    dt = in_zone(1710052200, "America/New_York")!  # 01:30 EST, -05:00
    later = dt + 3600 * 1s                           # +1h -> 03:30 EDT, -04:00 across DST
    return int(later.tzname() == "EDT")             # 1
```

**A daily wall-clock target**: `zone_named(name) -> Zone !
TzError` resolves an IANA zone once, and **`next_daily(t_us, hour, minute,
zone) -> int`** is the epoch microsecond of the next `hour:minute` on that
zone's wall clock strictly after `t_us`. It is pure (no clock read), so a test
can ask it about any date. Across a DST change it follows zoneinfo's `fold=0`:
a time in the spring-forward gap is read with the offset before the gap
(02:30 in Berlin becomes 03:30 CEST), an ambiguous fall-back time is its first
occurrence. An hour outside 0..23 or a minute outside 0..59 faults.
**`wait_until(t_us)`** parks until the wall clock reads `t_us`, re-reading it
at least every minute, so a clock step or a suspend is noticed within one.
Under virtual time the clock jumps there. A daily job:

```python
import datetime

task daily(z: datetime.Zone) -> None:
    """Runs at 16:15 in `z` every day."""
    mut at = datetime.now().timestamp_us()
    while True:
        at = datetime.next_daily(at, 16, 15, z)
        datetime.wait_until(at)
        print("the daily job")
```

`sort` is the first standard module that is **generic** (the builtin
`sorted(xs, key=f, reverse=r)` covers the same ground, see Lists; importing this
`sorted` shadows it). Its one `sorted[T](xs:
list[T]) -> list[T]` sorts a `list` of any element type that supports `<`/`<=` —
`int`, `float`, or `str` — because a generic body is checked once per
instantiation, so `sorted[int]` and `sorted[str]` each type-check against their
own concrete `T`. It is a **stable merge sort** written in velo (the merge takes
the left run on a tie), and *stable by default* is a semantic promise, not an
accident of the algorithm — it is what lets a sort by one key preserve a prior
ordering on another. Pure velo, so it lowers natively on the C backend — for a
`List[int]`, `List[float]`, `List[str]` and even a `list` of structs alike: the
native list is an int64-slot array, and a by-pointer element (a string, a
struct) stores its pointer in the slot. (Only value *comparison* of such a list
— `in` / `==` — still falls to the VM, since the slots would compare as pointer
identity, not by value.)

```python
from sort import sorted

task main() -> int:
    """..."""
    return sorted([3, 1, 2])[0]   # 1 — sorted() returns a new list; xs is unchanged
```

`argparse` parses a command line, and it looks nothing like Python's because
it cannot: Python's returns a `Namespace` whose attributes appear at run time,
and velo has no boxed value to put behind that. Two consequences follow, and
both are the point rather than a workaround. The options are **declared up
front** as a list handed to `parser` — needing no constructor hook, though the
list is BORROWED rather than copied — and the values come back through **typed getters** whose return type is fixed by
the spec that declared them. Every option NAME is BARE (`"verbose"`, never
`"--verbose"`): `flag`/`opt_int`/`opt_str`/`opt_float` add the dashes
internally, `short` is an OPTIONAL TRAILING parameter, and the getters take
the same bare name back (`get_int("times")`) — a name still spelled with a
leading dash is a run-time `ArgError` the first time it is exercised, a
half-migrated caller's guard rail. `parse` is fallible (`Args ! ArgError`), so a
malformed command line is a value you `match`, and the module **never exits the
process**: `-h`/`--help` is reported by `has_help()` and the text by
`format_help()` (or just the one-line summary, `format_usage()`), leaving both
decisions to `main`. It accepts `--long`,
`--long=value`, `--long value`, `-s`, `-s value`, a bare `-` (a positional, by
the stdin convention), and a bare `--` after which everything is positional. A
repeated option is last-wins, options may follow positionals, and `=` splits a
long option only. What this costs, said plainly: an option name is a
string at the access site, so a typo in `get_int("cont")` FAULTS at run time
rather than failing to compile — closing that needs compile-time iteration over
a struct's fields, which the meta layer cannot yet do.

```python
from argparse import parser, flag, opt_int, parse, format_help, ArgError, Parser
from sys import args

task main() -> int:
    """..."""
    p: Parser = parser("greet", "say hello", [
        flag("verbose", "be loud", "v"),
        opt_int("times", 1, "how many times", "n"),
    ])
    match parse(p, args()):
        case ArgError(m):
            print(format_help(p))
            print("error:", m)
            return 2
        case r:
            if r.has_help():
                print(format_help(p))
                return 0
            return r.get_int("times")   # 1 unless --times was given
```

The **`sqlite3`** module is the first that binds a **third-party, OPTIONAL
system library**, and that changes what a binding has to arrange. velo never
links SQLite: the VM `dlopen`s it through the `lib="sqlite3"` alias (there is no
one portable filename — `libsqlite3.so.0`, `libsqlite3.so`, `libsqlite3.dylib`,
`sqlite3.dll`), and the C backend emits a direct call and leaves the library to
your linker. Ask the program what that linker needs:

```sh
velo --link-libs prog.velo        # -> -lsqlite3
velo --include-flags prog.velo    # -> the -isystem flags, when a header is
                                  #    off the default path (probed on
                                  #    THIS box; sqlite3 needs none)
```

The API is **prepare / bind / step / column / finalize**, which is also the only
API it *could* be: `sqlite3_exec` takes a callback, and ISO C forbids converting
between a function pointer and `void *`, so no boundary type can carry one.
`execute(db, sql)` is prepare+step+finalize and runs **one** statement — unlike
`exec`, anything after the first `;` is ignored.

```python
import sqlite3

task main() -> int:
    """..."""
    db: sqlite3.Db = sqlite3.connect(":memory:")
    sqlite3.execute(db, "CREATE TABLE t(a INTEGER)")
    st: sqlite3.Stmt = sqlite3.prepare(db, "INSERT INTO t VALUES (?)")
    sqlite3.bind_int(st, 1, 42)          # bind params are 1-BASED…
    sqlite3.step(st)
    sqlite3.finalize(st)
    rows: sqlite3.Stmt = sqlite3.prepare(db, "SELECT a FROM t")
    mut v: int = -1
    if sqlite3.step(rows) == int(sqlite3.ResultCode.ROW):
        v = sqlite3.column_int(rows, 0)  # …while column indices are 0-BASED
    sqlite3.finalize(rows)
    sqlite3.close(db)
    return v
```

`ResultCode` and `ColumnType` mirror sqlite3.h's macros, which have no symbol
for `@extern` to bind (the `M_PI` situation) — a C `_Static_assert` per constant
pins them against the real header, so a value that ever drifts fails the build
rather than misreading a result at run time.

**Text binds** with `bind_text(st, i, s)` (gitea #1355): SQLite copies `s`
during the call (`SQLITE_TRANSIENT`), so any str, a temporary included, may be
bound, and a value from a request or a form reaches SQL as data, never as SQL.
`sqlite3_bind_text`'s destructor is a function pointer no `@extern` type
carries, so the call goes through velo's runtime glue
(`velo/lang/sqlite3lang.h`), which finds SQLite at run time and never links it.
The text stops at a NUL byte.

Two limits, neither an oversight. **BLOBs** wait on a `bytes` type; and every
call **blocks the scheduler thread** — `step` on a real file does disk I/O and
will trip the cooperative watchdog. In-memory databases and small queries are
fine; treat a large query as you would any blocking foreign call.

The **`pq`** module (gitea #41) binds **PostgreSQL's libpq** on the same
pattern — `lib="pq"` is the alias (and `-lpq` the flag `--link-libs`
prints), the API is libpq's own synchronous connect / exec /
read-result surface, and `ConnStatus`/`ExecStatus` mirror
`libpq-fe.h`'s POSITIONAL C enums, pinned by `_Static_assert`s
(`tests/unit/test_pq_codes.c`). Values arrive as **text** (libpq's
synchronous results are text-format — parse with `int()`/`float()`);
a SQL `NULL` reads as the empty string, distinguishable via
`is_null` (the `column_text` convention); an out-of-range index also
reads as `""` — bounds-check against `ntuples`/`nfields`. One
difference from the sqlite3 pattern: `libpq-fe.h` is NOT on the
default include path — ask `velo --include-flags prog.velo` (it probes
the box and prints `-isystem/usr/include/postgresql` where that exists)
beside the `--link-libs` `-lpq`. `exec_params`
binds `PQexecParams` through the `List[str]` boundary (T-CAP b) — `$1`,
`$2`, … bind text-format parameters with server-inferred types, the
injection-safe path that needs no hand-escaping; `escape_literal` /
`escape_identifier` carry `free="PQfreemem"` (T-CAP a). The **async
surface** is bound too (PQ-ASYNC): `send_query` dispatches a command
without waiting (a plain binding — the send only queues bytes) and
`get_result` collects the results **one at a time**, so a caller must
loop until it returns a `None` handle and `clear` every non-`None`
one — libpq's own drain contract. `get_result` is the module's one
`runtime="complex"` binding: it waits on the socket, so it runs on the
dedicated extern tier and **parks** the calling task instead of stalling
the thread — which means it needs `--extern-schedulers N` (a compiled
binary reads `VELO_EXTERN_SCHEDULERS`) or the call fails. It is also the
first `runtime="complex"` binding to live in an **imported** stdlib
module, so it is what proves the meta kwarg survives the loader's merge.
A call to it **lowers natively**, the drain loop included:
`call_to_async_ok`'s velo-callee arm admits an `@extern` handle as an
argument and as a result (a raw C-owned pointer, passed as-is on both
backends, so nothing is copied and nothing can diverge), and since
CPLX-LOOP-ROOT the call ROOT — a LET/plain-`=` binding — is admitted
inside a `while`/`for`/`if`/`match`/coop body as well as at a task's
top level and a `with Domain()` body's immediate level (one keying
predicate, `node_has_async_or_call`, routes every such container down
the async lowering path). A call in a nested EXPRESSION position lowers
too: the C backend hoists it to a hidden binding at the statement, along
with whatever the VM evaluates before it (`codegen_park_hoist.c`), and a
ternary or `and`/`or` over one becomes an `if`. A chain's third operand and a
comprehension's element, which have no such statement, decline, as does a
ternary whose parking arms do not each have its type (`None if c else f()`). Still declined, by name: any container
whose own gate refuses — a `return`
inside a resumable loop's body, a dict `for` — which declines as "an
async construct not at a top-level park position", and a container
call root in a task that ALSO opens a `with Domain()` (the WITH owns
the nursery lifecycle, so the task is never an implicit owner — move
the container inside the Domain body). Every other call
**blocks over the network**, worse than sqlite3's disk: for anything
beyond a quick local query, declare your own `runtime="complex"` binding
of the hot call and boot `--extern-schedulers N` — the documented opt-in.

**Dicts (`Dict[K, V]`).** A `{k: v, …}` literal (and empty `{}`) builds a
key→value map; `d[k]` reads (a missing key is a runtime error), `d[k] = v`
inserts or updates, `d[k] += v` updates an existing numeric value, `del d[k]`
removes an entry, and `len(d)` counts entries. Keys follow the same rule as
set elements — `int` / `str` /
`bytes` / `bool` / an `enum` / a `char`, a tuple of those (compared position
by position), or a **struct with both `__eq__` and
`__hash__`** (one shared hashable-key rule; a struct key compares BY VALUE
through its `__eq__`, so two equal-valued instances are one key). A non-`str`
scalar key is stored as its integer value — and since `Dict[bool, V]` and
`Dict[int, V]` are distinct static types, Python's `True`/`1` key collision is
inexpressible. Values are any type.
Entries keep insertion order, and **`for k in d` iterates the keys** (in
insertion order); **`for k, v in d` binds both** — the value comes from the
entry the iteration already stands on (no per-key re-find), and both loop
variables are immutable. The **view methods** return that
order: **`d.keys()` → `List[K]`**, **`d.values()` → `List[V]`**,
**`d.items()` → `List[Tuple[K, V]]`** (a snapshot of the `(key, value)` pairs;
it calls the prelude's private `_dict_items`), and
**`d.get(k, default)` → `V`** (the value at `k`, or `default` on a miss — never a
fault, unlike `d[k]`). **`d.setdefault(k, v)` → `V`** (Python's) stores `v` at
`k` when `k` is absent and returns the value at `k`, so `d.setdefault(w,
0)` then `d[w] += 1` counts without pre-seeding the keys; it writes, so `d`
must be mutable, and `v` is always given (gitea #1056). **`d.pop(k)`** removes
`k` and answers its value (a missing `k` faults as `d[k]` does), **`d.pop(k,
default)`** answers `default` instead of faulting, **`d.popitem()`** removes the
LAST entry in insertion order and answers it as a `(key, value)` tuple (an empty
dict faults), and **`d.clear()`** empties it; all four write, so `d` must be
mutable, and a `shared Dict` has none of them. Dicts are mutable
(invariant key + value types) and
cross a `spawn` boundary by deep copy, like the other containers — except a
STRUCT-keyed dict, which does not cross natively yet (the C backend declines
the crossing; struct *sets* do cross). (`k in d`
tests a key.)
**`d.get(k)`** without a default is **`V | None`**: the value at `k`, or
None on a miss; when V already takes None (an optional, a struct, a sum,
a protocol)
it is V, so a stored None and a missing key read the same and `k in d`
tells them apart (docs/optional-design.md). See `examples/dicts.velo`.

**`del` — removing an entry, an element or a slice (gitea #1022, #1270).** A
statement, not a method. `del d[k]` removes the entry for `k` from a `mut`
Dict, the later entries closing up in insertion order, and a missing key
FAULTS with `key not found`, exactly as the read `d[k]` does (use `k in d`
first when absence is expected). The key must type as the dict's `K`.
`del xs[i]` removes the element at `i` of a `mut` List (a negative `i` counts
from the end; a position that misses faults with `del: the index is out of
range`), and `del xs[a:b]` / `del xs[a:b:k]` removes the selected elements,
the rest keeping their order, with Python's clamping of the bounds; an empty
selection removes nothing, and a step that is zero at run time faults with
`slice step cannot be zero` (a literal zero is a compile error). The List forms
are checker rewrites onto the prelude helpers `_del_index` / `_del_slice`, so
both backends lower them in every block context. The container's root obeys
the container-mutator rules of `s.remove(x)`: a `mut` binding or parameter, a
`mut self` method, never a `const` or a frozen value, and never inside a
read-only dunder. Every other target is a compile error that says what is
supported: `del x` (a name), `del s[x]` (a Set: `s.remove(x)`), `del p.f` (a
field), a slice of a Dict, Set or str, a shared List, and `del a, b` (one del
per entry). Both backends lower the Dict form in every block context; a key
that parks (`del d[await f]`) or carries a `!` runs on the VM.

```velo
mut ages: Dict[str, int] = {"ann": 31, "bob": 40, "cy": 22}
del ages["bob"]
print(ages)            # {"ann": 31, "cy": 22}
del ages["zed"]        # runtime error: key not found
```

**Slice assignment — `xs[a:b] = ys`, `xs[a:b:k] = ys` (gitea #1270).** A
statement on a `mut` List. `ys` must be a List of the same element type (as for
`extend`; an `int` List does not fit a `List[float]`). A step of 1 (or none)
may change the length: the selected run is replaced by `ys`, so `xs[1:3] = [10,
20, 30]` grows, `xs[1:4] = [7]` shrinks, `xs[2:2] = [8, 9]` inserts and
`xs[:2] = []` deletes. The bounds clamp and count from the end as for the read
`xs[a:b]` (a stop before the start inserts at the start). An extended slice
(any other step, backwards included) replaces the selected positions one for
one and needs exactly as many elements as it selects; another length faults
with `attempt to assign sequence of size N to extended slice of size M`, as
Python's ValueError. `ys` is copied first, so `xs[1:3] = xs` reads the old
list; elements held by reference (nested lists, structs) are shared, not
copied. `ys` evaluates first, then the list, the bounds and the step left to
right, as in Python. The statement is a checker rewrite onto the
prelude helper `_set_slice`, so both backends lower it in every block
context (an operand that parks runs on the VM); a fault is named at the
statement. Refused, each by name: an
augmented form (`xs[a:b] += ys`), a str or Tuple target, a `shared` List, a
literal zero step, a non-integer bound, and a store the frozen-value rules
refuse for `extend`.

**Changing a Dict or Set while iterating it faults (gitea #1030).** A loop over
the collection itself (`for k in d`, `for k, v in d`, `for x in s`, and a
comprehension over one) faults with `dictionary changed size during
iteration` (`Set changed size during iteration`) at its next step once an
entry has been added or removed since the loop began, as Python raises: from
the loop body or from
any task it called, since the check runs at each step (a structural version
the collection keeps, bumped by every insert and removal), and at the `for`'s
line, on both backends. A del followed by an insert that keeps the size still
faults. Updating the VALUE of a key already present (`d[k] = v`), or adding an
element the set already holds, is not a change of size and never faults. To
delete as you go, iterate a snapshot: `for k in d.keys()` walks a new
`List[K]`, so a `del` inside it is safe and every key is visited (`d.values()`
is a snapshot too).

```velo
mut ages: Dict[str, int] = {"ann": 31, "bob": 40, "cy": 22}
for k in ages.keys():
    if ages[k] > 30:
        del ages[k]        # fine: keys() is a snapshot
for k in ages:
    ages[k] = ages[k] + 1  # fine: a value update
for k in ages:
    ages["new"] = 0        # runtime error: dictionary changed size during iteration
```

**Shared collections: `shared Dict[K, V]`, `shared Set[T]` and `shared List[T]` (gitea #68).** A
second way for tasks to share data, beside sending messages: a shared
collection is a HANDLE, so copying the binding, passing it to a sync call or
to a spawned child (it crosses by SHARE, as a `Chan` does), all reach the ONE
collection. Readers take no lock and send no message; each operation is
atomic by itself. `shared` is a TYPE QUALIFIER (DEC-68-24): `shared T` is
the shared form of `T`, for a `T` the qualifier admits (`Dict`, `Set` and
`List` for now; `shared int` is a compile error naming them). It
is a distinct type: a `shared Dict[K, V]` is never assignable to a
`Dict[K, V]`, nor the reverse. An empty `{}` in a shared slot is a new empty
one: `d: shared Dict[int, int] = {}`, `s: shared Set[int] = {}`. Where no
annotation names the type, construct it explicitly, `shared Dict[int,
int]()`, and `shared Dict[K, V](d)` copies a `Dict`'s entries into a new
one. `shared` stays an ordinary name everywhere else. The
operations are `Dict`'s and `Set`'s: `d[k]` (a missing key faults `key not
found`), `d.get(k, dflt)`, `d.setdefault(k, v)` (ONE get-or-insert commit:
of many children racing on an absent key exactly one stores its `v`, and
every call returns the value then in place), `k in d`, `len(d)`, `d[k] = v`,
`del d[k]` (a miss faults), `s.add(x)`, `s.remove(x)` (a miss faults, as `Set.remove` does), `x
in s`, `len(s)`. A read COPIES the value out. **`d[k] += v`** (and every
augmented assignment) is ONE atomic read-modify-write: no concurrent update
is lost between its read and its store, so a counter shared by many children
on many cores counts exactly; its right-hand side is evaluated before the
update, and a missing key faults after it. Written as two operations, `d[k] =
d[k] + 1` is accepted with a warning (`two operations on a shared collection;
use += or a transaction`): another task's update between the read and the
write is lost. No operation mutates the binding, so a handle needs no `mut`,
and a spawned child placed on another core keeps the collection remote-safe
(`--why-pinned`). The handle belongs to the task that minted it, like a
`Chan`: a spawned task cannot return one.

For now a shared collection takes int-like, str and bytes keys and set
elements (int, enum, char, bool, str, bytes) and scalar, str and bytes values
(int, float, bool, enum, char, str, bytes); an augmented assignment needs an
int or float value. A str key is compared by its bytes, as a `Dict`'s is:
keys built separately with equal text name one entry. The collection keeps
its own copy of each str key and value it stores, so the string a task
stored may go at once, and a read copies the value out: a later replace,
`del` or park changes nothing a task already read. Everything else is a
compile error saying it is not supported yet: struct keys, struct values,
iterating or printing one, and every other `Dict` method; a
container value is refused outright (every read would copy all of it). Both
backends lower every operation in every block context. **`shared List[T]`**
(S5) takes the same value kinds as elements: `xs: shared List[int] = []` (or
`shared List[int]()`, or `shared List[int](xs)` to copy a plain List's
elements in, in one commit), `xs.append(v)`, `xs.extend(ys)` (a plain `List`
of the element type, appended as one run: one commit, consecutive indices),
`xs.pop()`, `xs[i]`, `xs[i] = v`, `xs[i] += v` (any augmented operator on an
`int` or `float` element: one atomic read-modify-write, as on a shared Dict,
its right-hand side evaluated before the element is read, so an index out of
range faults after it), `len(xs)`, each one snapshot read or one commit; a
negative index counts back from that snapshot's end, and each miss is
`List`'s own fault (`index out of range`, `list index out of range`, `pop():
the list is empty`). Concurrent appends lose no element and never share an
index. `xs.copy()`, `for v in xs`, `v in xs` and `xs[a:b]` each read ONE
snapshot (a plain List copied out of it), so a concurrent commit is seen
whole or not at all (each costs a copy of the List); a loop runs over the
snapshot taken when it starts, so an element appended during the loop, by
its body or another task, lands in `xs` but not in this loop, unlike a plain
List; inside the List's own transaction block each is refused (it reads
every element). Nothing moves elements: `insert`, `remove` and `del xs[i]`
are refused. In `with xs.transaction():` an append (and each element of an
`extend`) is deferred to the commit, where the block's appends land side by
side at the end (it reads nothing, so appending blocks never conflict);
`xs[i]`, `xs[i] = v` and `xs[i] += v` are validated reads and buffered
writes; `pop`, `len` and a negative index are refused there (each reads the
length), a computed negative index faulting. Both backends lower every
operation in every block context.
See
`examples/shared_counter.velo`;
`examples/http_stats.velo` keeps two in the fields of a struct
implementing `http.Handler`, counted into from every connection's handler.

```velo
hits: shared Dict[int, int] = {}
hits[0] = 0
with Domain() as g:
    for w in range(4):
        spawn count(hits, w) inside g     # each child: hits[0] += 1, 1000x
print(hits[0])                            # 4000
```

**The transaction block: `with d.transaction():`.** Several operations on one
shared collection, committed together. The body reads ONE snapshot (and its
own writes), buffers its writes and publishes them atomically at its end. If
a key it read (an absent key included) changed in the meantime, nothing is
written and the body RUNS AGAIN on a fresh snapshot; after one re-run it
holds the collection's commit gate, which holds other committers back, so it
cannot lose twice. A committed block is serializable.

```velo
with accounts.transaction():
    a = accounts.get(src, 0)
    if a >= amount:
        accounts[src] = a - amount
        accounts[dst] = accounts.get(dst, 0) + amount
        moved = True
    else:
        moved = False
print(moved)                  # the committed run's value
```

Because the body may run more than once, the checker keeps it pure apart
from its writes: it may not park or yield (no `time.sleep`, `await`, `recv`,
`select`, coop loop, ...), have a side effect (`print`, file or socket I/O,
any `send`, an `@extern` call, a call through a `mutates` function value, an
operation on a shared collection inside a function it calls), assign or
mutate anything declared before the block, or hold `spawn`, a Domain,
`defer`, `errdefer`, `yield` or another transaction. It touches ONE
collection, the one it opened (a name or a field, `d` or `self.d`), and
`len` is refused in it. `return`, and a `break` / `continue` out of the
body, are refused; a loop inside the body breaks as usual. `fail`, `!` and a
fault ABORT it: nothing it wrote is published and the error or fault goes
on as from any statement. Inside a block `d[k] += 1` is a snapshot read and a
buffered write, and `d[k] = d[k] + 1` raises no warning. A binding first
assigned in the body keeps the committed run's value after it. The block
stands in every block context, a struct method, a generator, a `defer` and
a read-only `__str__` included, on both backends.

**The write-heavy kind: `served Dict[K, V]` (gitea #1189, naming.md R151).**
A `shared Dict` is the READ-heavy kind: a reader takes no lock and sends no
message, and writers commit a new root each, so they collapse as they grow.
A `served Dict` is the WRITE-heavy kind: ONE owner task holds a plain Dict
and applies every op in arrival order, so every op is atomic, ops from one
task apply in its order, and a writer never retries. Measured on the Mac mini
(provisional; docs/owner-dict-design.md §3.4): 2.2-4.4x a `shared Dict` at
write-only mixes and 1.2-1.9x at 50/50, but 5-9x slower at 99% reads, where
a `shared Dict` stays the kind to use. `served` is a contextual qualifier as
`shared` is, and the two exclude each other; it qualifies `Dict` only. The
type is distinct (assignable neither to nor from `Dict` or `shared Dict`),
takes a `shared Dict`'s keys and values, and is built the same ways: `d:
served Dict[str, int] = {}`, `served Dict[K, V]()`, and `served Dict[K,
V](d)` copying a Dict's entries in. The ops are `d[k]` (a miss faults `key
not found`), `d.get(k, dflt)`, `k in d`, `len(d)`, `d[k] = v`, `del d[k]` and
`d[k] op= v`, which the OWNER applies as one op (its read and its write; a
miss, or the operator's own fault, faults at the op). EVERY op is one request
and one reply, so every op PARKS: read-your-writes is free, and an op stands
wherever a task may park, in every block context on both backends, but a
place that cannot wait refuses one as it refuses `recv`: a `defer` or
`errdefer` body, a generator body, a dunder, a shared transaction body. The
handle crosses a spawn by share and dies with its minting task, as a `Chan`
does: it rides no channel and is no spawned task's result. The Dict owns its
entries: an overwrite frees the value it replaces, a delete frees its key and
value, and the table shrinks as it empties, so a Dict overwritten or churned
forever stays the size of its live entries. Iteration, `copy()`, printing one
and `with d.transaction():` are later slices.

**Sets (`Set[T]`).** A `{e, …}` literal (no colons — `:` makes it a dict) builds
a set of unique elements — `int`/`str`/`bytes`/`bool`/`enum`/`char`, or a struct with
both `__eq__` and `__hash__` (deduplicated by value; the same hashable rule
dict keys follow, plus the struct arm); `set()` is the empty set (like `{}`, it needs its element type from context: a bare `x = set()` or an unannotated `return set()` is a compile error, and so is any
unnamed empty container nested in a value it binds or returns: `xs = [set()]`, `return (set(), 1)`,
an unannotated `return {}` / `return []`, gitea #431; the message's hint names the container kind;
a `Set[int]` and a bare `set()` returned from two branches DO join, to `Set[int]`; and ITERATING an unconstrained empty literal is refused the same way, `for v in []`, `[x for x in {}]`, `{k: 1 for k in set()}`, since the loop variable would have no type: name the type first, `xs: List[int] = []`, gitea #797. An empty literal whose type comes from context -- an annotated binding, a typed parameter -- iterates fine, and `print({})` / `print(set())` still print `{}` / `set()`), and a
bare `{}` — normally an empty *dict* — is ALSO an empty set wherever a `Set[T]`
type is expected (`s: Set[int] = {}`, a reassignment, a `return`): the
annotation disambiguates it, the same way `[]` takes its element type from
context (so does a bare `set()`: `s: Set[K] = set()` is a `Set[K]`, struct
elements included). `set(xs)` dedupes a list. `s.add(x)` inserts (a
no-op if present), `s.discard(x)` removes `x` when it is a member (a miss is no
fault, unlike `s.remove(x)`), `s.pop()` removes and answers the LAST element in
insertion order (Python's answers an arbitrary one; ours is deterministic, and
an empty set faults), `s.clear()` empties it (all write, so `s` must be
mutable), `x in s` tests membership, `len(s)` counts, and
**`for e in s` iterates the elements** (insertion order). Sets are
insertion-ordered and mutable (invariant element type), sharing dicts' key
machinery, and cross a `spawn` boundary by deep copy. A
user-defined task named `add`/`set` shadows the builtin. See
`examples/sets.velo`.

**Set algebra (gitea #1064, naming.md R109).** Python's operators and
methods on two Sets of ONE element type, on both backends:

```velo
a: Set[int] = {1, 2, 3, 4}
b: Set[int] = {3, 4, 5}
a | b, a & b, a - b, a ^ b   # {1, 2, 3, 4, 5} {3, 4} {1, 2} {1, 2, 5}: new Sets
mut c: Set[int] = {1, 2}
c |= b                       # in place (also `&=`, `-=`, `^=`): an alias sees it
c.update([7, 7])             # a method also takes a List of the element type
a.union([9]), a.intersection(b), a.difference(b), a.symmetric_difference(b)
a.issubset(c), a.issuperset({1}), a.isdisjoint([8])
```

An operator takes a Set on both sides; the methods `union`, `intersection`,
`difference`, `symmetric_difference`, `update`, `issubset`, `issuperset` and
`isdisjoint` also take a `List` of the element type. Any other iterable is
refused with the comprehension that builds one (`{v for v in r}`), as
`extend` refuses one. A result keeps a deterministic order: `a | b` is a's
members then b's new ones, `&` and `-` keep a's order, `a ^ b` is a's
survivors then b's members a lacked. A struct element's `__eq__` runs as for
`in` (a probe reuses each member's cached hash), and a List argument's items
are each hashed once. `s |= s` and `s &= s` leave `s` as it is; `s -= s` and
`s ^= s` empty it. An in-place form needs a mutable target, as `add` does.
Python's `intersection_update` and kin are not taken (the augmented
operators say them), nor the ordering operators `<= <` on Sets. The right
operand of every form is typed against the left side's type, as an annotated
binding's initialiser is, so `a - {}` is an empty Set (gitea #1092).

**Dict merge (gitea #1064, naming.md R109).** Python 3.9's `|` on two Dicts
of ONE key and value type, and its in-place twins, on both backends:

```velo
a: Dict[str, int] = {"x": 1, "y": 2}
b: Dict[str, int] = {"y": 20, "z": 30}
a | b                         # {"x": 1, "y": 20, "z": 30}: a new Dict
mut c = a | b
c |= {"w": 5}                 # in place: an alias sees it
c.update([("q", 1), ("q", 3)])   # a List of (key, value) tuples, in order
```

The right side wins a key both hold, and the order is the left's keys then
the right's new ones. `|` and `|=` take a Dict on both sides; `update` also
takes a `List[Tuple[K, V]]`, applied in order, so a later pair wins. Any
other source is refused with the comprehension that builds one, and `&`,
`-` and `^` are not Dict operators. A struct key's `__eq__` runs as for `in`
(a probe reuses each key's cached hash), every probe runs before the first
change (a faulting `__eq__` leaves the Dict as it was), and `d |= d` leaves
`d` as it is. An in-place form needs a mutable target, as `d[k] = v` does.
A literal right operand takes the left side's type, so with `d: Dict[str,
Shape]`, `d | {"e": Circle(5)}` merges one variant in (a `Dict[str, Circle]`
variable stays a different type: Dict values are invariant; gitea #1092).
Python's `**kwargs` form of `update` and `dict.fromkeys` are not taken.

**Bulk ops on a shared collection (gitea #1064).** `s |= t`, `s.update(xs)`,
`s -= t`, `s &= t` on a `shared Set` and `d |= o`, `d.update(o)` on a `shared
Dict` take a PLAIN source and change it in ONE commit (no `mut` needed);
inside its block `|=`, `update` and `-=` are buffered; `&=` there and `^=`
are refused. A form reading all of a shared operand (`h.copy()`, `s | t`,
`union`, subset tests, a shared source) reads ONE snapshot per operand (the
same collection on both sides, `s - s`, once) into a PLAIN copy; inside a
block it is refused.

**`x.copy()` — the SHALLOW copy (gitea #808).** Velo aliases everywhere, so a
copy is written where it happens. `x.copy()` makes a NEW top-level object of
the receiver's type whose members are shared with the original, on a
`List`, `Dict`, `Set`, struct, sum, protocol and `Array` (a view is
materialized into a fresh block):

```velo
mut a: List[List[int]] = [[1], [2]]
mut b = a.copy()
b.append([3])        # a is still [[1], [2]]  — the copy is independent at depth 0
b[0].append(7)       # a[0] is [1, 7] too     — the inner list is SHARED
```

A struct's fields are copied by slot, so a nested struct or list field is the
same object in both; a sum or protocol value keeps its variant. A tuple is
immutable (the copy would be the same value) so `t.copy()` is a compile error
pointing at `.deepcopy()`; so is a `str`, number or enum (immutable) and any
handle, channel, file or function (not copyable). `copy` takes no arguments,
the free form `copy(xs)` is refused like `append(xs, 1)`, and **a struct
method or protocol slot named `copy` is refused** — the builtin would
shadow it. A free task named `copy` is untouched. A struct marked
**`@nocopy`** (`zlib.Deflater`, `zlib.Inflater`) has no `.copy()`, nor does
any struct, sum or protocol value that can hold one at any depth (a gzip
reader, a `Box[Deflater]`): two values would share state only one may own.
A List, Dict or Set of them still copies (its elements are shared, not
split), but a struct holding such a List does not: its own fields would
split while the marked values stay shared.

**`x.deepcopy()` — the DEEP copy (gitea #809).** Where `.copy()` shares the
members, `x.deepcopy()` re-mints every mutable member at every depth, on a
`List`, `Dict`, `Set`, tuple, struct, sum, protocol and `Array`:

```velo
mut a: List[List[int]] = [[1], [2]]
mut b = a.deepcopy()
b[0].append(7)       # a[0] is still [1]  — nothing is shared
```

Aliases INSIDE the value are preserved: `[x, x]` copies to a list whose two
elements are ONE new list, a cycle stays a cycle, and two struct fields that
name one `Array` stay one `Array` in the copy. It uses the task-crossing
copier's member rules: a `Chan` and a future are SHARED, a function value is
copied by its capture layout, an `@extern` handle MEMBER is copied as the
pointer (a bare handle has no `.deepcopy()`), and a type that reaches a `File` or `Socket` is a compile error (behind a
protocol value, where the checker cannot see the members, the VM faults at run
time). The native backend declines a List/Dict/Set whose element is itself a
container and the VM answers. `deepcopy` takes no arguments, and a struct
method, protocol slot or function-typed field named `deepcopy` is refused.

**When a struct's own `__hash__` / `__eq__` run (gitea #391).** A set
element or dict key that is a struct with HAND-WRITTEN dunders runs them on
a fixed, capacity-independent schedule — the same on both backends, so a
dunder with a side effect (a `print`) behaves identically
whether the program runs on the VM or as native C:

- **`__hash__` runs exactly once per add, lookup or remove**, on the value
  involved: an element of a `{…}` literal or a comprehension, `s.add(x)`,
  `x in s`, `s.remove(x)`, `d[k] = v`, `d[k]`, `k in d`, `d.get(k, default)`,
  a `{k: v, …}` literal or dict comprehension entry, and each element of
  `set(xs)`. It runs even when the container is empty. `d[k] += v` is a read
  and then a store, so it hashes twice (and compares twice).
- **`__eq__` runs only against stored entries whose hash is EQUAL** to the
  query's, in insertion order, stopping at the first match, and is called as
  `stored.__eq__(query)`. Entries with a different hash are never compared,
  however the table happens to be laid out.
- **Nothing else runs either dunder.** Each entry keeps the hash it was
  stored with, so the container growing, a `remove()` reorganising it, and
  every copy across a task boundary — a spawn argument, an `await` result, a
  channel `send` / `recv` — call neither. Iterating (`for e in s`,
  `for k in d`, `for k, v in d`), `len`, `d.keys()` / `d.values()` and
  printing call neither either (printing calls each element's `__str__`).
- `==` / `!=` / `<` / `>` on two structs call the matching dunder once each,
  as anywhere else. Sets and dicts of structs have no `==` of their own (it
  is a compile error), and there is no set algebra, so neither has a count
  to state.

Both backends run ONE implementation of this schedule (gitea #412): the
probe, add, remove and the hash-carrying copy are shared code
(`include/velo/lang/cgkeyed.h`), an O(1) hashed index on both, so the rule
above holds by construction rather than by two matching copies. A
`@derive[eq, hash]` struct takes the same path (unobservable either way,
since a derived dunder has no side effect). Three struct-set
shapes still run only on the VM (the C backend declines them, named by
`--why-not-native`): `set()` of structs, `for` over a `Set` of
structs, and a struct-keyed dict as a spawn argument or `await` result.

**Iterables.** A `for … in` loop (and a comprehension) iterates a **list** /
**tuple** (elements), a **range** (its values), a **string** (its characters,
each a 1-char string), a **set** (elements), or a **dict** (its keys) — all in
insertion / index order; anything else is a type error. String iteration is
byte-oriented (each character is one byte, like `s[i]` indexing).

**Membership: `x in c` / `x not in c`.** A comparison-level operator yielding a
bool: `sub in s` is a substring test, `x in xs` / `x in aset` an element test,
`k in d` a key test. `not in` is `not (x in c)`. List membership is by value and
supports scalar elements (a list of structs needs their `==`). It works for
every container the C backend represents; on other element types the VM handles
it. (`x in c` replaced the old `contains(s, x)` free function, now removed.)
A tuple literal on the right tests its elements (`x in (1, 2, 3)`, the
elements all one type); `x in range(hi)` / `x in range(lo, hi)` tests
`lo <= x < hi` for an int `x` (a stepped `range` is not accepted). The three
operands evaluate in the order `x`, `lo`, `hi`, each once, as in Python.

**Enums (`enum`).** A named set of int constants forming a distinct type:

```python
enum Direction:
    NORTH        # 0
    EAST         # 1
    SOUTH = 5    # explicit
    WEST         # 6 (auto-increments after an explicit value)
```

`Direction.NORTH` folds to its int at compile time (typed `Direction`), and
values compare with `==` / `!=` and, unless the enum is `@flags`, order by
value with `<` `<=` `>` `>=`, so `sorted`, `sort`, `min` and `max` take them.
An enum is a *distinct* type — not interchangeable with `int` (arithmetic on
it is rejected, and a bare int isn't assignable to an enum slot). The one
sanctioned way out is **`int(v)`**: the member's value, as an ordinary int
(`float(v)` stays rejected — spell it `float(int(v))`). At runtime an enum **is** an int, so it copies freely
(passes/returns, crosses a `spawn` boundary — unlike structs). Members
auto-number from 0, resetting after an explicit `= N`. See `examples/enums.velo`.

**Text.** `str(v)`, an f-string hole `f"{v}"` and `print(v)` render an enum as
Python does, `Direction.SOUTH` (an alias as the first member of its value),
unless the enum declares its own text (a `__str__`, `@derive[name]` or
`@derive[str]`, below); `int(v)` stays the number, and so does
`--print-result`. A `@flags` value no member names renders its single-bit
members, `Perm.READ|WRITE`, and the empty set (with no zero member) as
`Perm(0)`. `for m in Direction` yields the members, typed `Direction`, so
`print(m)` prints `Direction.NORTH`. JSON encoding is unchanged (the member's
name). A format spec applies to that text, as on a str:
`f"{Direction.SOUTH:>16}"` and `format(v, spec)` pad `Direction.SOUTH` (or
the enum's own text).

**`v.name` and `v.value`** read a value's member identifier (`"SOUTH"`; an
alias's first member; a `@flags` union `"READ|WRITE"`, and `""` for a value no
member names) and its value (`int(v)`'s number, or a str enum's declared
string). Both are read-only, and an enum member or method named `name` or
`value` keeps that meaning.

**Value range.** A member's value is any velo `int` — the full signed 64-bit
range, negative included (`= 4294967296`, `= 0xCAFEBABE`, `= -5000000000`; the decimal `-9223372036854775808` is not a valid literal, as for any int) —
on both backends. Natively, an enum with a member past the C `int` range
(C11 enum constants are `int`) is plain `int64_t` storage with `#define`d
`int64_t` member constants, and `@sizeof` of it is 8 (a narrow enum stays 4). An auto-numbered member that
would step past `9223372036854775807` is a parse error asking for an explicit
value. **`@export` restriction:** an exported enum's C mirror is a C `enum`, so
a task that takes or returns an enum with any member outside the 32-bit signed
range is a compile error naming that member, until a wide mirror is designed.

Members may also be **comma-grouped**, several per line (trailing comma
allowed, like every comma list), so a big kind enum reads like data:

```python
@unique
enum Tok:
    EOF, NEWLINE, INDENT, DEDENT, COMMENT
    IDENT, INT, FLOAT, STRING
```

Grouping is layout only — order, and so auto-numbering, is unchanged. Two
members *may* share a value (an explicit `= N` alias); decorating the enum
`@unique` turns any such alias into a compile error naming both members.
`apps-velo/veloscan.velo` is the living example of both.

**Flag enums (`@flags`).** A `@flags` enum is a **bit set**: auto-numbering
becomes powers of two — the first auto member is 1, and each later auto
member takes the next power of two above the highest value so far, so an
explicit `= 0` (an empty `NONE`) or a composite mask (`ALL = 7`) never
collides with what auto-numbering hands out next. Negative member values are
rejected, so a flags enum has **63 usable bits** (bit 0 to bit 62 —
auto-numbering past `1 << 62` is a parse error asking for an explicit value;
`|`, `in` and the bounded `~` work on the full 63-bit mask). Three things become legal, and each **stays in the enum type**:

```python
@flags
enum Perm:
    NONE = 0
    READ, WRITE, EXEC    # 1, 2, 4
    ALL = 7

p: Perm = Perm.READ | Perm.WRITE   # combine (`&`/`^` too)
ok: bool = Perm.READ in p          # membership: (p & f) == f
q: Perm = p & ~Perm.WRITE          # ~ is the BOUNDED complement
```

`~f` is bounded to the members' bit universe (`mask & ~f`, mask = the OR of
every member value), so a complement never carries undefined bits — `~NONE`
is exactly `ALL` above. Shifts and `%` stay rejected (they leave the bit
universe), a plain enum admits none of this, and `int(v)` reads the combined
bits out. `str(v)` under `@derive[name]` (or the declared text under `@derive[str]`) renders an exact member; a
combined value falls back to `""`. See `examples/flags_enum.velo`.

**An enum from an int: `Enum.of(n)`** (gitea #945; `m.Enum.of(n)` across a
module). The way back from `int(v)`, and a call of a task the checker mints, so
both backends lower it as an ordinary `if` chain. A plain enum returns
`Enum ! ValueError`: the member whose value is `n`, else a `ValueError` with
`text = str(n)` and `code = 1603` (an int that names no member is data, never
an invalid enum). A `@flags` enum is as strict: it returns the union of the
members inside `n` (`0` is the empty set) and fails the same way when n is not a
union of members (a bit no member holds, a bit held only inside a larger
member, or a negative n); a caller who wants unknown bits dropped masks the int
first, with the mask `E.all()` gives: **`E.all()`** (`@flags` only) is the value
with every member set, so `int(E.all())` is the mask and
`E.of(n & int(E.all()))` never fails on a stray bit (it still fails on a bit
held only inside a larger member).
`n` must be an `int`; an enum with a member or method named `of` keeps that
meaning.

**Iterating an enum: `for m in E`** visits the members in declaration order,
in a `for`, a comprehension (`[m for m in E]`, the list of them) and as
`len(E)` (how many it visits); `mod.E` works across a module. An alias (a member
whose value an earlier member already has) is visited once, as the earlier
member, and a `@flags` enum visits its single-bit members only, never a
composite such as `RW = R | W` or a zero member (Python's `Flag` iteration
does the same); their OR is `E.all()`'s value. The checker rewrites the
enum's name into the list literal of those members, so both backends iterate
an ordinary list. A local, `const` or task named like the enum keeps its own
meaning in all three positions. Inside a
generator, a yield-bearing `for` over the enum lowers natively: the member
list is evaluated once into the generator's frame and resumed over.

```python
match Perm.of(5):                 # @flags: READ | EXEC; 8 would be a ValueError
    ...
l: Level = Level.of(n) !          # plain: propagate the miss
```

**Methods & polymorphism.** A `struct` body may carry `def` **methods**
alongside its fields — each takes an explicit `self` first parameter (typed to
the owning struct) and its own docstring, e.g. `def area(self) -> int:`. Call
one as `obj.method(args)`. Dispatch is **dynamic**: the method is resolved on
the receiver's runtime struct type (via its type tag), so two structs with the
same method name each run their own — polymorphism by duck typing, no class
hierarchy. The checker verifies the receiver has the method and type-checks the
arguments; each method is compiled into the program's function table keyed by
`(struct, name)`.

**`@property`** above a method that takes only `self` makes it a read-only
**computed field**: `r.area` (no call) runs it, as in Python. Calling it
(`r.area()`), assigning to it, or a field of the same name is an error. To a
protocol it is still a method: it fills a method slot of the same name, which
the protocol's callers call.

```python
struct Rect:
    w: int
    h: int

    @property
    def area(self) -> int:
        return self.w * self.h

print(Rect(2, 3).area)   # 6
```

**`@staticmethod`** above a method with no `self` makes it a task of the type:
call it on the type, `P.make(3)` (`m.P.make(3)` across a module), from anywhere,
the struct's own methods included; calling it on a value is an error. There is
no `@classmethod`, and a generic struct's static method is refused (write a
task), as is one whose name holds `__` or names another member of its struct
(a field, a method, or what `@derive` gives it). It is not yet a `spawn`
target: wrap the call in a task.

A method may be **async** — park on a `time.sleep`, a `recv`, or a call to an async
task — and calling it looks exactly like calling a sync one: `c.tick()` blocks
the caller until the answer is back. On the C backend such a call lowers as
spawn-plus-await (the method becomes a child task; the receiver crosses the
boundary as its `self` argument), with one visible rule: the method's only
admitted use of its receiver — whatever the first parameter is named — is
reading a **scalar / enum / str field** of it, or (since gitea #155) reading
a **by-ref `List` field** in one of a few read-only SHAPES: iterating it
(`for x in self.xs:`, admitted when the loop BODY makes no other mention of
the receiver itself — a sync call that mutates it beside the iteration
declines — AND every use of the loop variable is itself read-only the same
way — a scalar/str element unconditionally, a struct element recursively;
gitea #155's own review fix closed a gap where only the loop variable's
uses were checked, missing a sibling use of the receiver), taking its
`len()`, indexing it (`self.xs[i]`, admitted
for a scalar/str element, or immediately followed by one more scalar/str
field read for a struct element), or forwarding the field itself, bare, to
another read-only callee (below). Any other mention stays on the VM backend:
a write through the receiver (direct, or through a list/dict field, at any
nesting — including `.append()`, an index-write, or reassigning/escaping the
LOOP VARIABLE a `for` extracts from an admitted field), aliasing a by-ref
field to a new name (`xs = self.xs`), a method call on the receiver or on one
of its fields, or the bare receiver escaping (returned, passed, rebound). A
`Dict`/`Set` by-ref field admits only `len()` — its iteration/index shape is
outside what this proof reasons about — and a `Tensor` (`Array`) field admits
neither `len()` nor iteration/index at all: its element access interacts with
view/accel state this proof does not model. The reason is sharing: the VM
runs the blocked call against the caller's receiver in place, while the
native lowering hands the child a snapshot — admitting a writer would
silently lose the write (measured: `v, c.n` answer `42, 42` on the VM and
`42, 41` natively with the fence down). See `examples/async_method.velo`.

The same sharing question decides what such a call may take IN and hand
BACK, and the two halves are one rule read in order. **In:** every argument
must be immutable-shareable — a scalar, an `enum`, a `char`, a `bool` or a
`str` — an `@extern` handle (a raw C-owned pointer both backends pass
unchanged), a **`Chan[T]`** (since gitea #242: a channel's handle is the
IDENTICAL raw pool pointer on both backends, exactly like the `@extern`
handle case — there is only one object, so the two backends can never
disagree about what the callee's `send`/`recv` through it does, whatever
element kind it carries; unlike the immutable-shareable scalars/str, a
channel is genuinely mutable, but that mutation is visible identically on
both sides rather than diverging), or (since gitea #90) a **native struct
the callee only READS**,
judged by the same rule the receiver is: every use of it must be a
`<param>.<field>` read of an immutable field, **or (since gitea #170) a BARE
forward to another PLAIN task** — flat or dotted, never a method or a
protocol dispatch — **whose own corresponding parameter is read-only the
same way**, checked transitively through the whole forwarding chain (a
depth cap plus a cycle guard cover a recursive callee, which terminates
rather than looping). The forwarded-to callee must have a real body (not an
`@extern`/`@native` boundary — trusting an opaque C function with the
pointer is exactly the hazard this rule exists to refuse), must not itself
be async (a park or a spawn one level down already diverges there,
independent of this argument), and the call is placed by the checker's
own binder: a keyword argument reaches its parameter, and an omitted
default is the callee's own expression, which cannot name the caller's
binding. Since gitea #155, `<param>.<field>` also admits a **by-ref `List`
field** used only in the same read-only shapes the receiver's own fields are
(iteration, `len()`, index, or a further bare forward of the field to a
read-only callee's own list parameter) — the identical rule the receiver
paragraph above states in full, applied here to a plain struct ARGUMENT
rather than to `self`. Since gitea #181, a THIRD form of forwarding is also
a read: `<param>` (or `<param>.<field>` when the field is a by-ref `List`,
the same shape the previous sentence names) passed BARE and POSITIONALLY
into a `spawn`'s own argument list, unconditionally — unlike the #170
forward-to-a-plain-callee shape, no proof about what the SPAWNED callee's
body does with it is needed at all, because a spawn's positional
struct/list/set/dict/tuple argument is deep-copied into the child's own
region at the spawn call itself, on both backends, before the child's body
ever runs — the exact severing the VM-vs-native distinction this whole
family exists to bridge needs. (Measured: a `mut` spawn parameter writing
through its struct — a scalar field or a `List` field alike — leaves the
caller's own copy unchanged on the VM and on native alike, and a caller
mutation made AFTER the spawn but before the spawned child's body observes
the argument is likewise invisible to the child on both backends — the
deep copy is taken at the spawn call, not lazily.) A keyword argument
anywhere in that spawn's call still declines by name, same discipline as
the #170 form's own keyword handling, and costless: a spawn's own gate
refuses a keyword argument outright regardless. A callee that writes a
field of it (including `.append()` or an index-write on a by-ref field, or
escaping a `for`'s loop variable), aliases a by-ref field to a new name,
stores it, returns it, forwards it to a PLAIN callee that parks/spawns or
that is a method/protocol dispatch, or forwards it with a keyword argument,
stays on the VM backend, for the receiver's reason exactly: the VM would
share the caller's object and the native lowering would hand the child a
copy. (Forwarding it into a SPAWN'S OWN argument list is the one exception
just named — a spawned METHOD, `spawn obj.run(<param>)`, is unaffected by
that exception either way: spawning a method at all is refused earlier,
independent of this proof.) A `list` / `dict` /
`set` / `Tensor` argument PASSED DIRECTLY (not as a struct's field) also
stays on the VM — the read-only rule cannot help there, because such a bare
value has no name-shaped position to fall into any of the admitted forms
above (those are all keyed on `<param>.<field>` or a forwarded FIELD, never
a bare container parameter of the async callee itself); gitea #175 tracks
extending a read-only proof to a bare container parameter, unbuilt. A
`Chan[T]` argument passed directly is the ONE exception to that (gitea
#242, above) — it needs no read-only proof at all, because it is never
copied on either backend in the first place.
**Out:** the result may be a scalar, an `enum`, a `str`, a fallible
`-> T ! E` whose ok half crosses, an `@extern` handle, or — since gitea #90
— a **native struct**, provided every field of it can be deep-copied (a
`str`, a container of scalars/strs, a `Tensor`, a nested struct that is
itself copyable; a `List` of `List` is not). A struct holding a `Socket` or
`File`, directly or through nested structs, is copied the same way and each
handle the callee owns MOVES to the caller, who then closes it; a handle the
callee borrowed stays the caller's. A generic struct, or a handle inside a
container, declines. A struct
result is deep-copied out of the callee's region into one the caller adopts,
exactly as a `spawn`'s awaited struct result is (an `await` of a handle-holding
struct stays refused: the checker has no move for it). The two halves compose: a
struct result is safe to copy BECAUSE nothing of the caller's got in, so a
callee can only hand back something it built itself — which is also why a
callee that `return`s its own parameter is refused rather than admitted.

A **`protocol`** declares a method-signature contract (an interface):

```python
protocol Shape:
    def area(self) -> int
```

Every slot annotates its return (`-> None` when it returns nothing): a slot
has no body to infer one from, so an unannotated slot is a compile error.
A satisfying method spells the same annotation (an unannotated method does
not satisfy a `-> None` slot).

A slot may be **fallible**, `def price(mut self, symbol: str) -> int ! Down`:
its satisfiers spell the same error union (the same value type and the same
error structs, in any order), and a call through the protocol is a
`T ! E` result like a fallible method's, propagated with `!` or handled by
`match` (`docs/lang/error-model.md`).

Satisfaction is **structural** — a struct satisfies `Shape` simply by having a
matching `area` method (same name, arity, receiver mutability, and
parameter/return types); there is no `implements` clause. Receiver
mutability is part of the signature: a `def area(mut self)` method satisfies
only a slot spelled `mut self`, and a `def area(self)` method only a `self`
slot — so `http.Handler` (`self`, copied into every connection) and
`http.Resource` (`mut self`, its state on one task) have disjoint
satisfiers, and a struct is never a satisfier of a protocol it did not
spell. Since a method that mutates its receiver must be spelled `mut self`
(gitea #802 M3), a `self` slot promises a read-only receiver, and calling a
`mut self` slot through a protocol-typed value needs a `mut` receiver like
any `mut self` call. What a sync call's hidden child may do to a receiver is
still decided by the C backend's receiver proof, not by the spelling. A protocol-typed parameter (`def describe(s: Shape)`)
then accepts *any* satisfying struct, and `s.area()` dispatches on the concrete
type at run time. Passing a struct that lacks the methods is a compile-time
error, and only the protocol's declared methods are callable through a
protocol-typed value. A SUM value converts to a protocol when every one of
its variants satisfies it (`type Item = Gauge | Label`, both with a matching
`render`, passes where a `Widget` is expected); one variant without the
method refuses it. A protocol method is not callable on the sum value
itself — convert it first. Protocols are a checker-level abstraction — erased at
runtime (values are always concrete structs), so they add no dispatch cost. See
`examples/shapes.velo`.

