<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# `domain.velo` vs Python, Go, Erlang

Where the language is today (refreshed 2026-11-21, through 0.1.4) and where it's headed, against three touchstones:
**Python** (the surface-syntax model), **Go** (static typing + lightweight
concurrency), and **Erlang** (share-nothing processes, structured fault handling —
the model Velo's *runtime* is built on).

domain.velo is a Python-shaped, statically-typed surface language that lowers
onto the Velo runtime (a work-stealing, per-core, share-nothing cooperative
scheduler). So it aims for **Python's ergonomics** with **Go/Erlang's
concurrency story** on a **share-nothing** core.

**Status legend (the domain.velo column):**
✅ implemented · 🚧 partial · 📋 planned / on the roadmap · ➖ not planned (a
deliberate non-goal)

---

## Types & syntax

| Feature | domain.velo | Python | Go | Erlang |
|---|---|---|---|---|
| Layout | Python-style indentation | indentation | braces | period/comma, `end` |
| Static typing | ✅ small closed set (`int`/`float`/`bool`/`str`/`None`/`List`/`Dict`/`Set`/`Tuple`/struct/protocol/enum/future, `T \| None` optionals, nested), checked before both backends | ➖ dynamic (optional hints) | ✅ static | ➖ dynamic (optional specs + Dialyzer) |
| Numeric widening | ✅ `int`→`float` | implicit | ➖ explicit | implicit-ish |
| Local type inference | 🚧 `x = e` infers + re-infers; params/fields annotated | N/A | ✅ `:=` | N/A |
| `int`/`float`/`bool`/`str` | ✅ (`int` is 64-bit and wraps on overflow, where Python's is unbounded; `/` is always float, `//` and `%` floor, a float `%` works; `round` rounds half to even like Python; hex/bin/oct int literals; `int(s)`, `int(s, base)` and `float(s)` take no `_` separator, where Python accepts `"1_000"`) | ✅ | ✅ | ✅ (no separate str type) |
| f-strings | ✅ `{x}`, `{x=}`, format specs (`{x:>5}`, `{x:.2f}`, `{x:08b}`, `{x:e}`); not built: `!r`/`!s`, the `,` `+` `%` specs, a nested `{w}` in a spec (gitea #219) | ✅ | ➖ (`fmt`) | ➖ |
| `print(…)` output | ✅ variadic with `sep=`, `end=`, `file=`, `flush=`; renders any value (scalars + collections + structs; a tuple prints as `[1, 2]`, a whole-number float as `72`) | ✅ | ✅ (`fmt`) | ✅ (`IO.puts`/`inspect`) |
| File / stdin input | ✅ `open`/`read`/`readline`/`lines`/`stdin` (cooperative on the VM; POSIX); `input()` returns `str ! EOFError` | ✅ | ✅ | ✅ |
| File output | ✅ `open(p, "w"/"a")` + `print(x, file=f)` + `write(f, s)` raw (cooperative — parks on a full pipe/socket; POSIX) | ✅ | ✅ | ✅ |
| Resource auto-close | ✅ `with open(...) ! as f:` (auto-close on every exit of the block; `!` returns an open error to the caller) | ✅ `with` | ✅ `defer` | ➖ |
| Sockets | ✅ AF_UNIX + TCP (dual-stack IPv6/IPv4) `connect`/`listen`/`accept`/`sock_send`/`sock_recv` (cooperative, framed; `connect` parks, with `timeout=`) + `sock_read`/`sock_write` (cooperative, raw unframed bytes, `! IoError`; both backends, POSIX) + `listen(0)`/`sock_port` (ephemeral ports, gitea #240) | ✅ | ✅ | ✅ (`gen_tcp`) |
| List | ✅ `List[T]`, mutable, fully nested element types; slicing `xs[a:b:c]` and slice assignment `xs[a:b:k] = ys`, `del xs[i]` / `del xs[a:b:k]`, `+`, `*`, `+=`, `==`, `<`, `in`, and the methods `append extend insert pop remove index count sort reverse copy clear` | ✅ `list` | ✅ slices | ✅ lists |
| dict / map | ✅ `Dict[K,V]` (the set-element key rule: int/str/bool/enum/char, a tuple of them, an optional of one, or a struct with `__eq__`+`__hash__`; insertion-ordered, nested values); `in`, `del d[k]`, `==`, `\|` and `\|=` merge, and the methods `get` (one-argument form returns `V \| None`) `keys values items pop popitem setdefault update clear copy` | ✅ | ✅ | ✅ maps |
| tuple | ✅ `Tuple[T1, ..., Tn]` (fixed-arity, immutable, heterogeneous product; `(a, b, c)`; index, `len`, `==`, ordering, destructuring; no `in`; `f(*t)` spreads one) | ✅ | ➖ (multi-return) | ✅ |
| set | ✅ `Set[T]` (int/str/bool/enum/char elems, a tuple of them, an optional of one, or a struct with `__eq__`+`__hash__`); `in`, `==`, `\| & - ^` and `\|=` `&=`, the methods `add discard remove pop clear copy update union intersection difference symmetric_difference issubset issuperset isdisjoint` (no `<=`/`<` on sets) | ✅ | ➖ | ✅ (`sets`) |
| range / lazy sequence | ✅ `range(stop[,stop[,step]])` — lazy, immutable, O(1) `len`/index; `for i in range(9e18)` never materialises | ✅ (lazy) | ➖ (loop) | ✅ (lazy seqs) |
| struct / record | ✅ fields + methods, recursive (nullable); field defaults and keyword construction `P(y=2, x=1)`; `@derive[str, eq]` synthesizes rendering + structural equality (the `@dataclass` role); `__eq__`/`__str__` dunders | class / dataclass | ✅ struct | records / maps |
| enum | ✅ `enum` (int-backed, distinct type; methods in the body, `for m in Color`, `int(c)`, `Color.of(n)` for the inverse). Landing (user rulings 2026-11-21, DEC-1277-E1..E4): `str(c)`/`print(c)` render `Color.GREEN`, `c.name` and `c.value`, ordering by value (`<`, `sorted`, `min`/`max`), iteration yields `Color` members | ✅ | ➖ (iota) | atoms |
| Optional | ✅ `T \| None` (the one spelling; `x is None`, `==`, `in` over containers of optionals, narrowing by a test; arithmetic on an unnarrowed optional is refused) | `Optional[T]` | ➖ (pointers) | ➖ |

## Functions & tasks

| Feature | domain.velo | Python | Go | Erlang |
|---|---|---|---|---|
| Function unit | ✅ `task` / `async task`, typed params + return | `def` | `func` | functions (arity-keyed) |
| Recursion | ✅ (grows VM stacks; runs Ackermann) | ✅ | ✅ | ✅ (TCO) |
| First-class functions / closures | ✅ capture-by-value; task-as-value; typed `(int) -> int` (params inferred; invariant) | ✅ | ✅ | ✅ (`fun`) |
| Lambdas | ✅ `lambda x, y: expr` (single-expression; needs an expected type: `f: (int) -> int = lambda x: x + 1`) | ✅ | ✅ | ✅ |
| Default / keyword args | ✅ optional params (`x=10`) + call-site `name=val` + keyword-only params (bare `*`) + positional-only (`/`) (tasks and methods; fresh-per-call defaults); keyword construction of a struct | ✅ | ➖ | ➖ |
| `*args` / `**kwargs` | ✅ `*args` → list, `**kwargs` → dict (tasks); `f(*t)` at a call spreads a tuple (its length is its type), not a list | ✅ | ✅ (variadic) | ➖ |
| Multiple return values | ✅ `-> Tuple[int, int]`, `return (a, b)` (parenthesised), `a, b = f()` | ✅ (tuple) | ✅ | ✅ (tuple) |
| Destructuring | ✅ `a, b = b, a`, star `a, *rest = xs`, nested `[a, b], c = ...`, `for i, (a, b) in ...`, element targets `xs[0], xs[1] = xs[1], xs[0]`, chained `a = b = 0`; a tuple of tuples (`(a, b), c = t`) runs on the VM and declines natively | ✅ | 🚧 | ✅ (patterns) |
| Walrus | ✅ `(n := e)` | ✅ | ➖ | ➖ |
| Mandatory docstrings | ✅ task **and** module (Doxygen tags → task info) | ➖ (optional) | doc comments (convention) | edoc (optional) |

## Control flow

| Feature | domain.velo | Python | Go | Erlang |
|---|---|---|---|---|
| `if` / `elif` / `else`, `while`, `for … in`, `for`/`while … else` | ✅ | ✅ | ✅ (`for` only) | recursion / guards |
| `break` / `continue` | ✅ (innermost loop; runs intervening `defer`s) | ✅ | ✅ | ➖ (recursion) |
| `and` / `or` / `not`, short-circuit | ✅ bool-only, all→bool (like Go) | ✅ | ✅ (bool-only) | ✅ |
| Chained comparison | ✅ `low < value <= high`, `a == b == c`, `x < y in s` (every comparison operator, as in Python; single-eval, short-circuit) | ✅ | ➖ | ➖ |
| Value-truthiness (`if xs:`, `x or default`) | ➖ (removed — explicit predicates; conditions are bool) | ✅ | ➖ | ✅ |
| Pattern matching | ✅ `match`/`case`: literals, capture, `_`, struct destructure, sequence `[a,b]`, mapping `{k: v}`, or-patterns, guards | ✅ (`match`, 3.10+) | 🚧 type switch | ✅ (core — everywhere) |
| Comprehensions | ✅ list / set / dict, with `if` filter, several `for` clauses and tuple targets (`for k, v in d.items()`); `sum(e for x in xs)` and `"".join(e for x in xs)` take a generator expression, `any`/`all` take a list (a lazy generator there would run on elements Python's never reaches: deliberate) | ✅ | ➖ | ✅ (list comprehensions) |
| Generators | ✅ `-> yields T` with `yield`, lazy under a `for` | ✅ | ➖ | ➖ |

## Objects & polymorphism

| Feature | domain.velo | Python | Go | Erlang |
|---|---|---|---|---|
| Methods | ✅ `def m(self)` on a struct | ✅ | ✅ (receivers) | ➖ (functional) |
| Interfaces | ✅ `protocol` (structural satisfaction) | `Protocol` / ABC | ✅ interface (structural) | behaviours (callback contracts) |
| Dynamic dispatch | ✅ on the runtime type | ✅ | ✅ | pattern-match dispatch |
| Inheritance | ➖ (deliberate — composition + protocols, like Go) | ✅ | ➖ (embedding) | ➖ |
| Generics | ✅ nested containers + user-defined `struct Box[T]` / `Pair[K,V]` and `task f[T]` (type-erased, inferred at use sites) | ✅ (runtime) | ✅ | N/A (dynamic) |

## Error handling

| Feature | domain.velo | Python | Go | Erlang |
|---|---|---|---|---|
| Exceptions | ➖ by design: `try`/`except`/`finally`/`raise` are tombstoned keywords (the checker says what replaced them): expected errors are values, `-> T ! E` with `fail`, postfix `!` and `match`; cleanup is `defer`/`errdefer`; a bug is `fault(msg)` or a failed `assert` (docs/lang/error-model.md) | ✅ | ➖ (error values; `panic`/`recover`) | `try`/`catch` + "let it crash" |
| Typed / matched handlers | ✅ `match` over the `T ! E` result; `case IoError(path, code)` destructures an error struct | ✅ (class) | error wrapping | ✅ (pattern match) |
| Bare re-raise | ✅ postfix `!` returns the error to the caller | ✅ | N/A | N/A |
| Cross-task error propagation | ✅ a child's failure fails its future; `await` propagates the error | ➖ (manual) | ➖ (manual) | ✅ links / monitors |
| A child's crash as a value | ✅ `await h ! TaskFault` in a `Domain(isolate=True)` (crash vs return vs typed error in one `match`) | ➖ (`Future.exception()`) | ➖ (manual) | ✅ monitors (`'DOWN'` reason) |

## Concurrency (the point)

| Feature | domain.velo | Python | Go | Erlang |
|---|---|---|---|---|
| Lightweight tasks | ✅ stackless coroutine tasks, work-stealing, per-core | asyncio / threads (GIL) | ✅ goroutines | ✅ processes |
| Scheduling | ✅ cooperative + priority bands + watchdog (detect-only) | event loop / OS | preemptive | preemptive (reductions) |
| Structured concurrency | ✅ `with Domain()` + `spawn` (nursery: spawn-and-join, cancel) | 🚧 `TaskGroup` (3.11+) | ➖ (manual / errgroup) | 🚧 (supervision, not lexical) |
| Futures / `await` | ✅ `f = spawn …` / `await f` | ✅ async/await | ➖ (channels) | ➖ (messages) |
| `select` | ✅ over futures (+ `timeout` arm) | ➖ | ✅ over channels | `receive` |
| Message passing / channels | ✅ `Chan[T]` (`send`/`recv`, bounded with `Chan(cap=N)`, `close(ch)`) | queues | ✅ channels | ✅ (core: `!` / `receive`) |
| Supervision / fault tolerance | ✅ **fault containment** (`Domain(isolate=True)` contains a child's fault and `await h ! TaskFault` observes it as a value) and **supervision**: the `supervise` stdlib (OTP's three strategies and restart types, a sliding restart window, trees by composition; docs/lang/supervise.md) | ➖ | ➖ | ✅ OTP supervisors |
| Data isolation | ✅ share-nothing; a struct/list crosses a `spawn` boundary copy-on-write (VM) | ➖ (shared, GIL) | ➖ (shared + `sync`) | ✅ (copied messages) |
| Preemption | ➖ cooperative (a runaway task is detected, not preempted) | GIL | ✅ | ✅ |

## Modules & packaging

| Feature | domain.velo | Python | Go | Erlang |
|---|---|---|---|---|
| Modules | ✅ `from foo import …` (file = module) | ✅ | ✅ packages | ✅ |
| Qualified access (`mod.name`) | ✅ `import math` then `math.sqrt(x)` | ✅ | ✅ | ✅ (`mod:fun`) |
| Provenance inheritance | ✅ a task inherits its module's `@author`/`@license`/… | ➖ | ➖ | ➖ |
| Package manager | ➖ | pip | go mod | rebar3 / hex |
| Hot code reload | ➖ | ➖ | ➖ | ✅ (signature feature) |

## Metaprogramming, reflection, tooling

| Feature | domain.velo | Python | Go | Erlang |
|---|---|---|---|---|
| Reflection | ✅ **compile-time** — introspection (`@typeof`/`@typename`/`@has_field`/`@has_method`/`@field_type`) + reflection (`@fields`/`@for`/`@field`), all folded away before a backend runs; plus task `.__name__`/`.__doc__`/`.__flags__` (**runtime `velo --info` is 📋**) | ✅ (rich, runtime) | ✅ (`reflect`) | ✅ (`module_info`) |
| Macros / metaprogramming | ✅ the `@` compile-time meta layer — conditional compilation (`@if`/`@compile_assert`), field-directed generic specialisation, `@for`-over-`@fields` unrolling, and `@derive[str, eq]` method synthesis; all statically typed, zero boxing (a fuller self-hosting meta-language is still a vision) | limited | ➖ (codegen) | parse transforms |
| Backend | ✅ two backends — a stackless **bytecode VM** and a **C code generator** (native, boxing-free), kept in lockstep by one checker + the parity suites | bytecode (CPython) | native | BEAM bytecode |
| Immutability model | ✅ immutable-by-default (`mut` to opt in; per-binding, so a mutating method can still reach an immutable receiver — no alias tracking yet); copy-on-write across a `spawn` boundary (share read-only, copy on mutate, both directions) | ➖ | ➖ | ✅ (immutable core) |

## Python name to velo name

What a Python programmer types in the first hour, and what to type instead.
"Same" means the Python spelling works as written (verified on both
backends). Names are the ones `docs/lang/naming.md` records; a Python
name that was renamed or left out on purpose says why. Rows marked *landing*
are user rulings of 2026-11-21 (DEC-1277-E1..E4 for enums, C1/C2 for
`@property`/`@staticmethod`; gitea #1277) whose slices are in flight, so their
names are not in naming.md yet.

### The first things to know

| Python | velo | Note |
|---|---|---|
| `def f(x):` | `task f(x: int) -> int:` | every parameter is annotated; the module and each task start with a `"""docstring"""` |
| `xs = []; xs.append(1)` | `mut xs: List[int] = []` | bindings are immutable unless `mut`; an empty literal needs its type annotation |

### Builtins

| Python | velo | Note |
|---|---|---|
| `len`, `abs`, `min`, `max`, `sum`, `round`, `hash`, `hex`, `oct`, `bin`, `divmod` | same | `min`/`max` take a list or several arguments, `key=` and `default=`; `sum` takes a List, a Set or a range and a start value; `round(x, nd)` works; `hex(255)` is `0xff` |
| `sorted(xs, key=, reverse=)` | same | a builtin (no import; `from sort import sorted` also exists); takes a List only, so `sorted(d)` is `sorted(d.keys())`; elements need `<` (a struct needs `__lt__`) |
| `enumerate(xs, start)`, `zip(a, b[, c])`, `reversed(xs)` | same | over a `List`; `reversed("ab")` is `reversed("ab".chars())`; lazy under a `for` |
| `any(xs)`, `all(xs)` | same | over a `List[bool]`, so `any([e for x in xs])`; a generator expression is refused on purpose (Python's would stop early, velo's list would not) |
| `chr(955)` | `char(955)` | `chr`/`ord` are the byte pair (0..255, `ord` takes a one-byte `str`); `char(n)` builds a code point (it faults outside the Unicode range), `int(c)` reads one, `str(c)` renders it |
| `int(s)`, `float(s)` | same | fallible (`int ! ValueError`): handle with `!`/`match`; `int(s, 16)` is the base form, also fallible |
| `input()` | `input()` | returns `str ! EOFError` |
| `print(sep=, end=, file=, flush=)` | same | `file=stderr()`; `print(x, file=f)` writes to an open file |
| `open(p)`, `f.read()`, `f.readline()`, `f.write(s)` | `open(p)`, `read(f)`, `readline(f)`, `write(f, s)`, `lines(f)`, `close(f)` | free functions on a `File ! IoError`; `with open(p) ! as f:` closes on exit and `with a ! as x, b ! as y:` takes several |
| `exit(n)` | `exit(n)` | |
| `time.sleep(s)` | `time.sleep(500ms)`, `time.sleep(1s)` | the stdlib `time` module; the argument is a duration (an int of ms), not seconds |
| `list(x)`, `dict()`, `tuple(x)` | a comprehension, `[]`, `{}` with an annotation | `set(xs)` works; no `list()`/`dict()` constructors |
| `map(f, xs)`, `filter(f, xs)` | `[f(x) for x in xs]`, `[x for x in xs if p(x)]` | not supported, use a comprehension |
| `it = iter(xs)`, `next(it)` | `mut it = iter(xs)`, `next(it)` | over a `List`; `next(it)` returns `T ! StopIteration` (match it, or `!`); no `next(it, default)`, no `iter()` of a str or dict yet |
| `bool(x)`, `if xs:`, `x or default` | `len(xs) > 0`, `x != 0`, explicit tests | no truthiness: conditions are `bool` |
| `pow(a, b)`, `a ** b` | `a ** b`; `from math import pow` for floats | an int `**` with a negative exponent faults: use a float base |
| `repr(x)`, `f"{x!r}"`, `type(x)`, `isinstance`, `callable`, `getattr`, `eval`, `dir`, `vars`, `id` | not supported | static typing; `match` over a sum type replaces `isinstance`; `repr`/`!r` is gitea #219 |
| `frozenset`, `bytearray` | not supported | `bytes` literals `b"ab"` exist |
| `assert c, msg` | same | a failed assert faults with `AssertionError: msg` |

### Syntax

| Python | velo | Note |
|---|---|---|
| `try`/`except`/`finally`/`raise` | `T ! E`, `fail`, postfix `!`, `match`, `defer`/`errdefer`, `fault(msg)` | by design (docs/lang/error-model.md) |
| `x is None`, `x is not None` | same | `is` compares only with `None`; the type is `T \| None` |
| `Optional[T]` | `T \| None` | the one spelling |
| `a, b = b, a`, `a, *rest = xs`, `(a, b), c = t`, `a = b = 0`, `(n := e)` | same | `[a, b], c = ...` too; a tuple of tuples declines natively |
| `return a, b` | `return (a, b)` | the parentheses are required; `-> Tuple[int, int]` |
| `xs[1:]`, `xs[::-1]`, `s[a:b]` | same | `xs[a:b:k] = ys` assigns a List slice (a List only; `ys` evaluates first, as every store's value does); a str slice is read only |
| `del xs[i]`, `del xs[a:b:k]`, `del d[k]` | same | `del` removes a List element or slice and a Dict entry (a miss faults); not a name, a Set element or a field |
| `a \| b` on dict and set, `&`, `-`, `^` | same | `\|=` and `&=` too; no `<=` / `<` on sets (use `issubset`) |
| `d.get(k)` | same | returns `V \| None`; `d.get(k, default)` returns `V` |
| `for k, v in d.items():` | same | `d.items()` is a `List[Tuple[K, V]]`; `for k, v in d:` also works |
| `"ab" * 3`, `3 * "ab"` | same | `s *= 2` too |
| `x if c else y`, `1 < x < 3`, `for/while ... else` | same | |
| `lambda x: x + 1` | `f: (int) -> int = lambda x: x + 1` | a lambda needs its expected type; no default parameters in a lambda |
| nested `def`, closures | `lambda` (captures by value) | a nested task is not supported |
| `*args`, `**kwargs`, `f(*t)`, `f(a, /, b)`, `f(*, k)` | same | `f(*t)` spreads a tuple, not a list |
| typed heterogeneous `*args` groups (Python: untyped `*args`) | `task f(*rows: Tuple[str, int, float])`, called `f(("foo", 42, 3.14), ("goo", 12, 2.14))`, `for name, k, x in rows` | tuples for positional groups; a struct-typed `**opts` for named bundles (gitea #48, planned) |
| `yield` in a `def` | `task g() -> yields T:` | |
| `class A(B):`, `__init__`, `__call__`, `__bool__`, `__radd__` | `struct`, a constructor call, `protocol` | no inheritance and no `__init__` (a struct is built by its fields, positionally or by keyword: `P(y=2, x=1)`); `__call__`, `__bool__` and `__radd__` are recorded NOs |
| `@dataclass` | `@derive[str, eq]` | |
| `@property`, `@staticmethod` | landing (user rulings 2026-11-21, C1/C2) | read-only computed fields; `def` with no `self`, called `P.make()`; no `@classmethod`. Today `@` is compile-time meta only |
| `Color.RED.name`, `.value`, `str(c)`, `c < d` | landing (user rulings 2026-11-21, E1-E4) | `str(c)` is `Color.GREEN`, `.name`/`.value` read-only, enums order by value, `for m in Color` yields `Color`. Today: `int(c)`, `Color.of(n)`, `==`, a method in the body, `print(c)` prints the number |
| `Color(2)` | `Color.of(2)` | fallible, `Color ! ValueError` (naming.md, gitea #945) |
| `"{} {}".format(a, b)`, `"%d" % n`, `f"{x:>5}"` | same | `{x!r}`, `{x:,}`, `{x:+}`, `{x:%}` and a nested `{w}` in a spec are not built (gitea #219) |
| `1_000`, `1j`, `"\0"` | not supported | no digit separator, no complex numbers; `\x41` and `é` work |
| `float('nan')`, `x % 2.0` | `float("nan")`, `x % 2.0` | float `%` works (floor modulo) |

### Strings

A `str` is UTF-8 bytes: `len` counts bytes, `s[i]` is a one-byte `str`, `s.chars()`
yields code points (`List[char]`), and the case and class methods are
ASCII-only (`"é".upper()` is unchanged).

| Python | velo | Note |
|---|---|---|
| `upper lower strip lstrip rstrip` (with chars) `find rfind index rindex count replace(old, new, n) startswith endswith (tuple ok) split(sep, n) rsplit(sep, n) partition rpartition splitlines join removeprefix removesuffix zfill ljust rjust center title capitalize swapcase isalpha isdigit isalnum isspace islower isupper format encode` | same | methods; `index`/`rindex`/`join` follow Python (`join` takes a `List[str]` or a generator expression) |
| `s.split()` (no separator) | `s.split(" ")` | a separator is required, and runs of whitespace give empty fields |
| `s.isdecimal`, `isnumeric`, `isidentifier`, `isascii`, `istitle`, `casefold`, `expandtabs`, `translate` | not supported | the Unicode-aware ones wait on the utf8 module (backlog #43) |
| `",".join(xs)` over ints | `",".join([str(x) for x in xs])` | `join` takes `List[str]` only |

### Containers (methods)

| Type | Methods that exist (Python's spelling) | Not supported |
|---|---|---|
| `List[T]` | `append extend insert pop pop(i) remove index count sort(key=, reverse=) reverse copy clear` | `list(x)` |
| `Dict[K, V]` | `get keys values items pop popitem setdefault update(d) clear copy` | `dict.fromkeys`, `update(k=v)` keywords, `dict(...)` |
| `Set[T]` | `add discard remove pop clear copy update union intersection difference symmetric_difference issubset issuperset isdisjoint` | `difference_update`, `intersection_update`, `<=`/`<` |
| `Tuple[...]` | index, `len`, `==`, `<` | `in`, methods |

### Modules

| Python | velo | Note |
|---|---|---|
| `import math`; `math.sqrt` | same | `sqrt cbrt pow hypot exp log log2 log10 sin cos tan atan2 floor ceil fmod ...`, `pi`, `e`, `inf`, `nan`; no `gcd`, `isqrt`, `factorial`, `isclose`, `trunc` yet |
| `random.seed(n)`; `random.choices` | `from random import seeded, choices` | `r = seeded(n)` returns a `Random` struct (declare it `mut`) |
| `sys.argv`, `os.getenv` | `from sys import args, getenv` | `args()` returns `List[str]` |
| `re.search(p, s)` | `from regex import search, fullmatch, group, groups` | module tasks, not `Pattern` methods |
| `json`, `hashlib`, `base64`, `subprocess`, `argparse`, `datetime`, `pathlib` | `json`, `hashlib` (`sha1`), `base64` (`b64encode`, `b64decode`), `subprocess`, `argparse`, `datetime` (`now`, `fromtimestamp`), `path` | the names differ in places: read each module's `velo --outline <module>` |
| `logging.basicConfig`, `getLogger`, `log.info("x=%s", x)` | `logging.basic_config`, `get_logger`, `log.info(f"x={x}")` | levels, `Logger` and the five level calls as in Python; `%(key)s` formats with `asctime levelname levelno name message`; stderr or `filename=`; no handler objects, `exception()` or `%`-args |
| `collections`, `itertools`, `functools`, `os`, `time`, `copy`, `heapq`, `bisect`, `statistics` | not supported | gitea #1208 (deque), #82 (os), #420 (`@cached`) |

### Known differences that are not renames

- Integers are 64-bit and wrap; a shift by 64 or more faults. Python's are unbounded.
- A whole-number float prints without its `.0` (`72`, where Python prints `72.0`); `-0.0` prints `-0`.
- A tuple prints as `[1, 2]`, an empty set as `set()`.
- A fault in an expression statement that is a method call (`xs.sort(...)`) points at the `.` rather than the start of the line.
- Programs the VM accepts but the C backend declines (`--emit-c --why-not-native` shows where): a tuple of tuples destructured in one assignment (`(a, b), c = t`), `print(range(3))`, `print(None == None)`.

---

## Where domain.velo is headed

The gaps above cluster into a few themes, roughly in priority order:

1. **Richer data** — ✅ **done**: `dict`/`map`, `set`, `enum`, nested
   generics (`List[List[int]]`, `List[Point]`, `Dict[str, List[int]]`), and
   **user-defined generics** — generic `struct Box[T]` / `Pair[K, V]` and generic
   `task f[T]`, type-erased with type-variable inference at use sites (checker
   only; no runtime cost).
2. **Language-level messaging** — ✅ **done**: `Chan[T]`
   (`send`/`recv`, bounded with `Chan(cap=N)`, `close(ch)`). **Supervision** is the `supervise` stdlib,
   written in velo on fault containment (`Domain(isolate=True)`, `await h !
   TaskFault`): docs/lang/supervise.md.
3. **Immutability + copy-on-write** — ✅ **done**: immutable by default (`mut`
   opts a binding/param into in-place mutation), and a struct/list/dict/set
   crosses a `spawn` boundary **copy-on-write** in both directions
   (arguments, and results copied on escape). Remaining polish: use immutability
   to skip the copy for provably-unmutated shares, and arena-lifetime escape.
4. **Module ergonomics** — ✅ qualified access (`util.helper`) is done; a package story remains.
5. **Expressiveness** — ✅ **done**: closures/first-class tasks, pattern matching,
   comprehensions.
6. **Reflection & tooling** — `velo --info` (surface the compiled task info at
   runtime); the native **C-codegen** backend beside the VM has shipped.

The deliberate **non-goals** (➖) are as informative as the roadmap: no class
inheritance (composition + `protocol`, like Go), no shared-mutable concurrency
(share-nothing, like Erlang), and — for now — no preemption (cooperative
scheduling with watchdog detection). The bet is Python's feel, Go's static
checking and interfaces, and Erlang's isolation and fault containment (supervision
restarts are planned, gitea #1321), unified on one per-core runtime. The
Erlang/OTP things Velo does not do, and why, are in
[erlang.md](erlang.md).
