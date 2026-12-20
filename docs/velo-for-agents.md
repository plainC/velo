<!-- SPDX-License-Identifier: 0BSD -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Writing a Velo application: a guide for AI agents

Short on purpose. It covers what an application author needs, and sends you to
the compiler, not the docs, for detail. Everything here is shipped and tested;
if something is not listed, ask the compiler (see "Look things up" below).

## Run and inspect

- `velo prog.velo [args]` runs a program (the VM). The exit status is what
  `task main() -> int` returns. A type error is reported with `file:line:col`
  before anything runs.
- `velo --emit-exe prog.velo [-o prog]` builds a native executable with the
  host C compiler; it behaves as `velo prog.velo` does. In CMake,
  `velo_add_executable(prog prog.velo)` from the Velo checkout's
  `cmake/VeloApp.cmake` does the same, and CPack packages it (the
  `CMakeLists.txt` of `velo --new` is set up for both). `velo --emit-c
  prog.velo > prog.c` emits just the C; the library route for a C host is
  `--emit-lib` (docs/lang/README.md in the Velo source tree).
  A program the C backend cannot lower says why with
  `velo --emit-c --why-not-native prog.velo`.
- `velo prog.velo` runs the program: a server or any long-running program
  blocks, so run those with a timeout while you iterate.
- Options come BEFORE the script path; everything after it belongs to your
  program. All options: `velo --help`.

## The language in one screen

Velo is Python-shaped and statically typed. There is no `any` and no implicit
conversion; every parameter is annotated and locals are inferred or annotated.
A local you reassign or change in place (`xs.append(1)`, an item or field
assignment) is declared `mut`.

```python
"""Module docstring: mandatory (a missing one is an error)."""

struct Item:
    name: str
    qty: int

type Shape = Circle | Square          # a sum type; dispatch with match

struct Circle:
    r: int

struct Square:
    s: int

error struct Missing:                 # an error type
    name: str

task area(s: Shape) -> int:
    """Every task has a docstring."""
    match s:
        case Circle(r):
            return 3 * r * r
        case Square(side):
            return side * side
    return 0                          # every path must end in return/fail

task find(items: List[Item], name: str) -> Item ! Missing:
    """`-> T ! E` declares a fallible task."""
    for it in items:
        if it.name == name:
            return it
    fail Missing(name)

task main() -> int:
    """Look up one item and print a shape's area."""
    items: List[Item] = [Item("nut", 4), Item("bolt", 9)]
    print(area(Circle(2)))            # 12
    match find(items, "bolt"):        # handle the error, or write `!` to
        case Missing(n):              # propagate it (the caller must then
            return 1                  # be fallible too)
        case it:
            print(it.qty)             # 9
    return 0
```

Rules that bite:

- Docstrings are always `"""..."""` (a plain string there is a parser
  error). A module needs one; a task without one is a note, an error under
  `--notes-as-errors`.
- Functions are `task`s. `-> None` for a task that only has effects.
- Containers name their element types: `List[int]`, `Dict[str, int]`,
  `Set[str]`, `Tuple[int, str]`; a bare `list` is a type error.
- Errors are values: `fail E(...)`, `x = f() !` to propagate, `match` to
  handle. There is no `try/except`. `defer:` / `errdefer:` clean up.
- Booleans are `True` / `False`. `x is None` tests an optional (`T | None`).
- Tasks share nothing by default; they talk over a channel (below).

## Command line and exit status

```python
"""A demo command line."""

import sys
from argparse import flag, opt_int, parser, parse, ArgError

task main() -> int ! ArgError:
    """Parse --count and --loud."""
    p = parser("demo", "a demo", [opt_int("count", 1, "how many"), flag("loud", "shout")])
    a = parse(p, sys.args()) !
    print(a.get_int("count"))
    return 0
```

`task main(args: List[str]) -> int` also works when you only need the raw list.

## Concurrency: Domain, spawn, Chan

Tasks run inside a `Domain`; a `Chan[T]` is the way they talk. A `Domain`
waits for every task spawned inside it.

```python
"""One producer, one consumer, one channel."""

task producer(ch: Chan[int], n: int) -> None:
    """Send 0..n-1."""
    for i in range(n):
        send(ch, i)

task consumer(ch: Chan[int], n: int) -> int:
    """Sum n received values."""
    mut total: int = 0
    for _ in range(n):
        total += recv(ch)            # parks until a value arrives
    return total

task main() -> int:
    """Run both under one Domain."""
    ch: Chan[int] = Chan()
    with Domain() as d:
        c = spawn consumer(ch, 5) inside d
        spawn producer(ch, 5) inside d
        total: int = await c
    print(total)                      # 10
    return 0
```

A send copies the value, so the receiver cannot be surprised by a later
change. A spawned task whose result you never read, and which can fail, is a
compile error: bind it and `await` it, or write `_ = spawn f() inside d`.

## Standard library

`import <module>` or `from <module> import name`. Common ones: `sys` (args,
getenv), `argparse`, `path`, `fs` (seek, tell, `read_at`/`write_at`), `json`,
`regex`, `datetime`, `math`, `random`, `secrets`, `hashlib`, `base64`,
`subprocess`, `logging`, `http` (server), `httpclient`, `tls`, `websocket`,
`html`, `sqlite3`, `pq` (PostgreSQL), `term`, `tui`. Files: the builtin `open`
(`"r" "w" "a" "x"`, and `"r+" "w+" "x+" "a+"`), `read`, `readline`, `write`,
`close`, `with open(p) ! as f:`.

## Look things up with the compiler, not the docs

Each answer is small and exact and runs nothing of yours.

- `velo --outline <module>`: every declaration's signature and first docstring
  line (try `velo --outline http`); the Velo repository's `docs/api/` holds the
  whole standard-library and C reference, generated from the same sources.
- `velo --slice <module>.<name>`: one declaration and what it uses.
- `velo --facts <module>.<name>`: what the compiler knows (parks, fails, native).
- `velo --uses <module>.<name>` / `--callers` / `--match '<pattern>'`: every
  site that names it, or code by shape. These scan the current directory plus
  the stdlib unless you pass `--in <paths>`.

Working examples (single-file, runnable, each prints a checkable result) are
in `examples/` of the Velo distribution: `errors.velo`, `channels.velo`,
`structs.velo`, `http_hello.velo`, `pattern_matching.velo`.

## Habits that save a round trip

1. Run `velo prog.velo` after every small change; the checker is fast and its
   messages name the fix.
2. Annotate task parameters and returns; let locals infer.
3. Model "one of several shapes" as a sum type and `match` it; never as a
   bag of optional fields.
4. Return errors as `T ! E` and decide at the call site: `!` to pass up,
   `match` to handle.
5. Before using a stdlib call you have not seen, run `--outline` on its module.
