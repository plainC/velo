<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->

# Compiler queries

Read-only commands answer a question about a module so that a reader, person or
agent, need not open the file. Each prints a stable answer: sorted by source
position, with no absolute path, so it can be diffed and cached. None runs
anything from the program; `@` compile-time evaluation behaves as in a check.

| Command | Answers |
|---|---|
| `velo --outline <module>` | Every declaration's signature, first docstring paragraph and source line. No bodies |
| `velo --slice <module>.<name>` | One declaration's source and the signatures of what it uses |
| `velo --facts <module>.<name>` | What the compiler knows about one task or method, one line each; `--from <importer>` judges it in a program that imports its module |
| `velo --uses <module>.<name>` | Every site that names a declaration, across a set of modules |
| `velo --callers <module>.<name>` | The calls and constructions among those sites |
| `velo --match '<pattern>'` | Every site a structural pattern matches |

A `<module>` is a file (`lib.velo`), a stdlib name (`base64`) or a dotted
module path: `gpu.cuda` (a stdlib package) or `pkg.mod`, read as
`pkg/mod.velo` under the working directory, whose absolute imports
(`from pkg import util`) resolve from there (docs/packages-design.md).

A renamed standard module answers under its old name as under the new one and
warns on stderr as an import does: `velo --outline cuda` prints the outline of
`gpu.cuda`. A module or file of the old name as written still wins.

`--json` after any of them prints the same answer as one JSON object; an
outline's JSON carries each whole docstring.

`--limit N` and `--count` shape the answer of the three that scan,
[below](#--limit-and---count).

## Naming a module and a declaration

A module is a `.velo` path or a standard-library name: `http`,
`examples/hello.velo`. A declaration follows it: `http.read_request`,
`src/app.velo.main`, and a method through its struct,
`http.Server.handle`, a `@staticmethod` too. Names come from the source, so a
generic is asked for by its written name.

## Exit status

| Status | Meaning |
|---|---|
| 0 | Answered; the module parses and checks |
| 3 | Answered as far as the module's errors allow. The answer's second line is the first error, `error <line>:<col>: <message>`, with `<file>:` first when an imported module is at fault. A load failure has no position and reads `0:0` |
| 1 | No answer: no such module or name, two queries at once, or a `--from` importer that is no module or does not import the module. One line on stderr, nothing on stdout |

An agent asks most while code is broken, so a broken module still answers:

- **`--outline`** needs only the parse. A top-level declaration that does not
  parse is dropped and parsing resumes at the next one. Its header is still
  listed, marked `does not parse`; a struct's members go with it. A module
  that does not lex outlines up to the line that fails. Inferred returns and
  generated methods need a check, so they are absent from a module that does
  not check.
- **`--slice`** prints the source of any declaration it can find, parsed or
  not. `uses:` says `unavailable: the module has errors`.
- **`--facts`** answers nothing: every fact is a verdict on checked code.

A module with no `main` is checked as a library: a generic task nothing
instantiates is no error there, so `sort` answers. Its body is not checked
either, because only an instantiation checks one. A module with a `main` is
checked as the program it is, except by `--uses` and `--callers`, which ask only
what names mean.

## `--outline`

```
module q_fixture
"""The query fixture."""
from q_lib import Pair, double  # 6
struct Counter  # 40
    """A plain struct with a method."""
    n: int  # 42
    def bump(mut self, by: int) -> int  # 44
        """Adds @p by."""
task inferred(a: int, b: str = "dflt") -> int  # 72 inferred
```

Signatures are the source's own tokens, a multi-line header folded onto one
line. `# N` is the source line. `inferred` marks a return the checker worked
out. `generated` marks a method a macro or `@derive` made, spelled from the
checker's types; it carries its struct's line.

## `--slice`

The declaration's lines verbatim, attributes included, then `uses: <count>` and
one line per used declaration, sorted:

```
q_fixture.Bad: error struct Bad  # 11
q_lib.double: task double(n: int) -> int  # 15
```

The left side feeds back to `--slice`. Uses are the checker's resolved names
(`resolved_decl`, `named_decl`, and a receiver's type for a method call), so a
shadowing local or a same-named struct cannot mislead them, and imports resolve
to their own module. A use is a call, a constructor, a const, or a type named in
an annotation. Builtins are not listed. A field or an enum member says `uses:
not applicable`. A generic reports its instantiations' uses, once each; a
generic nothing instantiates says `unavailable: never instantiated`.

## `--facts`

Each fact is a row of the report of the pass that decides it:

| Fact | Read from |
|---|---|
| `parks` | The cancel plan (`--dump-cancel-plan`) |
| `fails` | The declared or inferred error half of the return type; several errors as `A \| B` |
| `exits` | The exit plan (`--dump-exit-plan`) |
| `mutates` | The `mut` parameters: what the checker lets the task mutate, not a survey of what it does |
| `captures` | The capture plan (`--dump-capture-plan`) |
| `placement` | The placement classification (`--why-pinned`), one entry per spawn |
| `rewrites` | The front end's rewrites of the body: a `str` prefix carried, recursion over a slice read by offset, the self tail calls run as a loop (docs/lang/README.md, "Self tail calls run as a loop") |
| `escapes`, `rewinds` | The scoped-pool predicate (`--why-not-rewind`): refused scopes (`escapes`) and the scopes that get a rewind (`rewinds`; a loop that mints nothing gets none, so is in neither). In a module with no `main` a non-empty verdict starts with `(this module alone; an importer may refuse it)` (`rewinds`) or `... may accept it)` (`escapes`): a task another module calls is no region root in the importing program. A module that has a `main` can be imported too; the label only marks the library case. [`--from`](#judging-in-an-importer) gives the importer's verdict |
| `native` | The C backend's gates (`--why-not-native`) |
| `uses` | The capability classes the task can reach (velo/lang/uses.h): the class of every `@native` row, builtin and `@extern` the reach walk finds from it, the walk `--why-pinned` uses |
| `touches` | What a call can do that a concurrent copy of it could observe or disturb (velo/lang/touches.h), the effect `--why-parallel` reads |

`tools/rewind_census.sh` runs `--why-not-rewind` over the whole corpus and ranks the refusing rules
(`--table`); its baseline is a nightly ratchet (docs/dev/test-gates.md, `rewind_census`).

`native` is `yes`, `declined: <reason> (<gate>)`, or `not decided` when the
program declined elsewhere first. The C backend compiles whole programs, so a
module with no `main` says `not asked`. A generic prints one block per
instantiation, each headed `instance <clone>`; a generic struct's method has
one verdict per template, because a decline record does not name the clone.

`uses` is `none` or a list of `fs`, `net`, `proc`, `clock`, `entropy`, `env`
and `extern`, in that order (docs/testing-dream.md 5.4). Every registry row and
by-name builtin carries its class, and the `native_uses_classified` gate
(test_lang_uses) refuses one with none. The walk follows every callee, a
protocol dispatch to every reachable satisfier and a call through a function
value to every task taken as a value; `sleep`, a `timeout` arm, a `Domain`
deadline and a builtin's `timeout=` read the clock. A handle operation is its
handle's class (a File `fs`, a Socket `net`), so writing a File you were
handed counts, the streams' Files too, and a child process's pipes, which are
Sockets, read as `net`; `print` and `input` are the task's own stdio and count
as nothing. A callee the walk cannot follow makes the answer a lower bound,
`fs (a lower bound: the call at 12:5)`; in a module with no `main` the answer
starts `(this module alone; an importer may widen it)`, since an importer can
hand the task satisfiers and task values this module does not have.

`touches` is `none` or a list of `io`, `chan`, `shared`, `tls`, `extern`,
`clock`, `parks`, `writes` and `dynamic`, in that order, each with the first
site of the task's own code that adds it: `io (print at 14:5)`, or the call
through which the walk reached it, `io (echo at 59:12)`. It is the `uses`
walk with three differences: `print` and `input` are `io` (their order is
what a parallel run would change); a call through a function value, and a
callee the walk cannot follow, is `dynamic` instead of a fan-out or a lower
bound; and a `mut` parameter or `mut self` is `writes`. A native row says
what it touches in its own column (`dynamic` for process state such as the
debugger's tables, and for a row left unfilled, which the
`native_touches_filled` gate refuses). A Chan or a `shared`
collection the code holds counts, as does anything that can park. An empty
set means any number of calls may run at once and each computes what it
would alone (docs/auto-parallel-design.md section 4).

### Judging in an importer

`--from <importer>` answers for the program that `<importer>` is: the
declaration is judged in its merged module graph, where the importer's calls
are visible, so every fact is what that program's build decides.
`<importer>` is named as a query's `<module>` is, and imports the module
directly or through another module. A library task that parks is a region
root on its own, so `rewinds` gives its loop a rewind; called from a program it
is not, and `escapes` refuses the loop:

```
$ velo --facts q_rewind_lib.velo.grow --from q_from_user.velo
module q_rewind_lib from q_from_user
task grow  # 18
...
escapes: 21 for iteration: escape: outer-mutation at grow@23: ...
rewinds: none
native: yes
```

The module line names the importer (`"from"` in the JSON). An importer with a
`main` answers `native` and drops the `(this module alone ...)` labels. One
with no `main` is a library too: the labels name it, `(q_from_mid alone; an
importer may accept it)`. A generic answers for the instances that program
makes. An importer that does not exist, or whose graph does not hold the
module, is a refusal (exit 1). An error anywhere in its program answers exit
3 with `facts: unavailable: the program has errors`, the error line naming the
file at fault unless it is the module asked about. `--from` without `--facts` warns and does nothing.

`@facts[parks=0, native=True, rewinds=True, uses=none]` on a task makes these
rows a contract a C-backend compile checks (velo/lang/facts.h; the meta layer's
reference, `docs/lang/ref-07-the-meta-layer-compile-time.md`).

Facts read the report modes above unchanged. When one of those reports changes
its rows, this one follows.

## `--uses` and `--callers`

```
module u_lib
uses u_lib.helper: 3 sites; scanned 6 files
uses/u_alias.velo:4:31 - import
uses/u_alias.velo:20:11 main call
uses/u_lib.velo:73:12 never unresolved:never-instantiated
```

One site a line, `<file>:<line>:<col> <enclosing> <kind>`, sorted by file and
position. The enclosing declaration feeds back to `--slice`; an import has none
and prints `-`. A kind is `call`, `construct`, `ref`, `type`, `pattern`, `field`,
`member` or `import`. `--callers` keeps `call` and `construct`, and refuses a
declaration that is neither a task, a method nor a struct. A query loads tests
(`@test` tasks and `_test` modules) as well, so a call made only from a test is
a site; a site inside one prints `(test)` after its kind and carries
`"test":true` in `--json`.

The sites are read off the checker's stamps in every program of the module set.
Declarations compare by module identity and source name, so a local spelled like
the task, a same-named task of another module and a same-named method of another
struct are not sites; an alias (`from m import f as g`, `import m as n`) and a
dotted name are. A call written on a type (`P.make(...)`, `Mode.of(n)`,
`Perm.all()`, `Pos.of(v)`, `J.from_json(v)`) is a `ref` of that type at the
callee, as `Mode` of `Mode.SLOW` is, though the checker rewrites the call onto a
minted task; a site inside an enum's minted `.of` / `.all` task is enclosed by
`Mode.of` / `Perm.all`.

A call the checker inserts is a use too, at the comparison it rewrites: `a < b` on
two lists calls `prelude._list_cmp`, so `--uses prelude._list_cmp` lists every
list comparison (and every instance of a generic `<` whose element is a list).
For such a prelude helper every module of the set is scanned, not only those
that spell the name.

**The module set.** A program sees only what it imports, so asking one program
finds only its own uses, and the corpus is several roots: stdlib, `apps-velo`,
`modules`, `examples`, `tests`. A use is found from the module that makes it, so
the query reads the users, not the declaration:

- `--in <a,b>` names the comma-separated files and directories; the default is
  the current directory. A directory is walked for `*.velo`, past hidden
  directories and CMake build trees. Run from the repository root, the default
  is the whole corpus.
- The standard library is added when the declaration is in it: it imports
  nothing else, so it cannot use a file's declaration. The root `stdlib` adds it
  by name.
- The module declaring the name is always in the set.

A relative root keeps its spelling in the answer, so a site names a path `--slice`
accepts from that cwd; an absolute root is stripped, so the answer holds no path
of this machine, and among several it prints as its ordinal and name, `2:app/`.
A directory called `stdlib` is reached as `./stdlib`. The header says what was scanned, `scanned stdlib and 414 files`.
Only modules spelling the name are checked, plus those that can expand a macro
or instantiate a generic of such a module, so a corpus-wide query takes seconds.

**What the checker did not see.** A site it cannot resolve is listed from the
tokens, and its kind says so:

| Kind | Meaning |
|---|---|
| `unresolved:module-has-errors` | The module does not check, and no other program covered it. Status 3, and the answer's second line is the first such error |
| `unresolved:never-instantiated` | The body of a generic nothing instantiates |
| `unresolved:macro-body` | The body of a macro. Its expansions are sites, at the invocation |
| `unresolved:compile-time` | Inside an `@` form with no stamp on that line: a dead `@if` arm, an `@has_field` argument, a decorator |
| `unresolved:multi-program-file` | In a program of a `# @case` file that does not check. Status stays 0 |

A `# @case` file is read as the programs it holds: each block is checked on its
own, with the file's other lines blanked so a site keeps the file's line number,
and a block that checks resolves like any program.

An unresolved line is what grep would have said: the name, spelled, f-strings
included. A module that imports nothing of the declaration's cannot use it, so
its spellings are not listed; a member can arrive on a value, so a member's
spellings after a dot are.

A call through a protocol is a site of the protocol's method, not of the structs
implementing it: dispatch is decided at run time. An implicit dunder (a `==`, an
f-string's `__str__`) has no site.

## `--match`

```
$ velo --match 'with Domain(): await $x' --in examples
pattern with Domain(): await $x
match: 117 sites; scanned stdlib and 236 files
examples/align.velo:41:18 main match | q: Row = await h
```

A pattern is velo source, parsed by the one parser, in the quotation style of a
macro: it reads like the code it finds, and the holes stand where a macro's
parameters would.

| Spelling | Means |
|---|---|
| `$x` | Any expression, type or bound name; the same hole twice must be the same source. At most 32 holes |
| `$_` | Anything, unbound |
| `$...` | The rest of an argument list, last in it, or of a block |
| A block | Somewhere inside: each statement stands for a descendant, in any order, and the last is the site reported. The first descendant to match binds its holes, with no retry |
| What is left out | Not constrained: `return` is any return, `spawn f()` a spawn in any domain, `with Domain():` any domain |

One statement at a time, and no declarations. An expression matches wherever it
stands, not only as a statement.

```
await $f                          every await
with Domain(): await $x           every await inside a Domain
$c.send($...)                     a method named send, any receiver
http.read_request($...)           that task, through any alias
Point.shift($...)                 that method, whatever the receiver is called
$x == $x                          a value compared with itself
for $i in $xs: await $f           a park in a loop
```

Syntax comes from each module's parse, so a site is what the source says: a
generic's body matches once, a macro's body matches as written and its
expansions do not. What a name means comes from the checker's stamps, looked up
by source position, so `helper` matches `h` under `from m import helper as h`,
and `m.helper` means that module's task and not another's. A pattern written
as the source writes it also matches there, alias or not. A name with no stamp (a
local, a builtin, a generic nothing instantiates) matches as spelled.

The module set is `--uses`'s, with the standard library in it unless `--in`
names the roots; `--in a,stdlib` adds it back. A pattern with no name needs no
check, so a corpus takes a fraction of a second, and it answers for a module
that does not check. With a name, only modules spelling all its names are
checked, and a site in a module that does not check says
`unresolved:module-has-errors`, or `unresolved:multi-program-file` for a
program of a `# @case` file that does not check, matched by spelling. A
module that does not parse hides what it dropped: status 3 and its error on the second line, always.
A bad pattern is status 1. Each site carries its source line; `--json` calls it
`source`, and the pattern is the JSON's `module`.

A pattern matches a statement's expression, so `f($x)` also finds the
explicit discard `_ = f(...)`, and `_ = f($x)` finds the bare call too.

## `--limit` and `--count`

A broad scan runs to thousands of lines, and a count answers most of what it is
asked for. Both apply to `--uses`, `--callers` and `--match`, and neither changes
what is scanned, the exit status or the header's total.

```
$ velo --uses u_lib.helper --in uses --count --limit 2
module u_lib
uses u_lib.helper: 19 sites; scanned 10 files
uses/u_alias.velo 4
uses/u_broken.velo 2 (2 unresolved)
... 6 more modules
```

`--count` prints one row per module holding a site, sorted by file, in place of
the sites; a row says how many of its sites the checker did not resolve, when
any. `--limit N` prints the first `N` rows, sites or modules, and a last line
says how many are left; `--limit 0` is the header and the count left. In JSON, `"total"`
counts the sites and `"sites"` holds the rows; with `--count`, `"modules"` holds
`{"file","sites","unresolved"}` rows and `"total_modules"` counts them.

## Pins

`tools/query_gate.sh` runs as two ctest cases. `query_goldens` compares every
row of `tests/query_cases/rows.tsv` with its golden, exit status and bytes, and
again from a second cwd by absolute path. `query_sweep` runs the queries over
every stdlib module and example under the memory cage; a status outside 0, 1 and
3 fails it. `tests/query_cases/match_rows.tsv` holds the `--match` rows, whose
patterns hold spaces.
A row marked `stdlib-lines=off` (a 4th column, the `time.sleep` rows) keeps the
rows of the stdlib modules but not their `line:col`, so a line added above a
call site is no golden churn; a call added, removed or moved to another
declaration, or two calls in different declarations of one module swapping
order, still changes it, and a
fixture row keeps its line.
