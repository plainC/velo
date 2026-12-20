<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
## The meta layer: `@` = compile time

`@` marks **compile-time evaluation**. An `@attribute` is never executed and
never reaches a backend as code; it is interpreted while the program is compiled,
and what it produces is a compile-time effect — a diagnostic, a piece of task
metadata, or (later) generated declarations.

There are **two forms, told apart by the bracket** — the same distinction the
language already draws everywhere else, where `[…]` is the compile-time bracket
(`List[int]`, `Dict[str, int]`) and `(…)` is the call:

| Form | Written | Means |
|---|---|---|
| **decorator** | `@name` / `@name[args]` | *parameterises* the declaration below it (or the module, above its docstring) |
| **invocation** | `@name(args)` | the compiler **runs it where it stands** |

An invocation's *result* depends on where it stands. In a statement position it
is an **action**: it produces an effect and nothing else (`@compile_error`). In
an expression or a type position it is a compile-time **expression**: it produces
a value, and is **replaced by it** (`@typeof`, `@typename`, `@has_field`). And
`@if` is the same idea for a statement — it picks an arm before the program
runs.

### Decorators

```python
@deprecated["use send_v2 instead"]
task send(x: int) -> int:
    """Send a thing."""
    return x

task main() -> int:
    """Entry."""
    return send(1)   # warning: task 'send' is deprecated: use send_v2 instead
```

A whole **module** can be deprecated too. Its decorators go **above the module
docstring** — the docstring is the anchor, and it is what separates "this is
about the module" from "this is about the next declaration":

```python
@deprecated["use geometry2 instead"]
"""Old geometry."""

task area(w: int) -> int:
    """Area of a square."""
    return w * w
```

```python
"""My app."""
from geometry import area     # warning: module 'geometry' is deprecated: use geometry2 instead

task main() -> int:
    """Entry."""
    return area(3) + area(4)  # no further warnings — the fact was stated once
```

A decorator's arguments are a call's arguments: positional, then keyword
(`@extern[header="matrix.h", name="create_matrix"]`). Which keywords an
attribute accepts is the table's business, not the grammar's.

### Actions

An action decorates nothing, so it needs nothing below it. It fires **in source
order, as the compiler reads the file** — which is *before* the type check, so an
`@compile_error` guarding a stub reports itself rather than being buried under
the type errors of the stub it guards:

```python
"""A module that isn't ready yet."""
@compile_note("revisit once the SPSC bus lands")
@compile_warning("this path is unmaintained")
@compile_error("the matrix backend is not implemented on this target")
```

```
velo: matrix.velo:2:1: note: revisit once the SPSC bus lands
velo: matrix.velo:3:1: warning: this path is unmaintained
velo: matrix.velo:4:1: error: the matrix backend is not implemented on this target
```

The message is reported verbatim — the author wrote the diagnostic, so nothing
wraps it. The three severities are the real ones, so `--warnings-as-errors` /
`--notes-as-errors` promote an action's diagnostic like any other. An action in
an **imported** module fires as that module is read, and is attributed to *its*
file, not to the entry one.

### Compile-time expressions: `@typeof`, `@typename`, `@sizeof`, the introspections, `@if`

`@typeof(x)` is the **static type** of `x`, and stands wherever a type does.
`@typename(x)` is that type's **name**, folded to a string literal.
`@has_field(T, "name")` / `@has_method(T, "name")` are **whether the type
declares that member**, folded to a bool. `@field_type(T, "name")` is that
field's **declared type**, and stands wherever a type does. And `@if` / `@elif`
/ `@else` choose an arm **at compile time**:

```python
task main() -> None:
    """Entry."""
    a: int = 20
    mut acc: @typeof(a) = a       # acc is an int

    print(@typename(a))           # folds to the literal "int" — prints: int

    @if @typeof(a) == int:
        acc += 22
    @else:
        acc += "not an int"       # a type error — in an arm that never exists
```

The dead arm is **not type-checked**, which is why it may hold code that is only
valid for another type. And nothing here survives the front end: by the time
either backend runs, the `@if` is gone, the losing arm is gone, and
`@typename(a)` is an ordinary string literal — so the emitted C contains no trace
of any of it.

A condition must be **decidable at compile time**. The exhaustive list:

- a `@typeof(x) == <type>` comparison (`!=` too),
- a `@has_field` / `@has_method` / `@is_function` / `@has_signature`,
- a comparison (`==`, `!=`, `<`, `<=`, `>`, `>=`) between two **constant int
  expressions** — int literals and `@sizeof`, combined with `+`, `-`, `*`,
  `//`, `%` and unary minus. `@compile_assert(1 + 2 == 3, …)` holds, and so do
  `@sizeof(H) == 4 + 4` and `@sizeof(H) * 2 == 16`: a `@sizeof` is a constant
  int like any other, so it may be a whole operand *or* sit inside the
  arithmetic,
- a bool literal,
- `and` / `or` / `not` of any of those (`and`/`or` **short-circuit**: the side
  the other makes irrelevant is never folded, nor even validated, which is what
  lets a `@has_field` guard a `@field_type` that would be an error without it).

Note what is *not* here: a `const` reference does not fold — an identifier is a
runtime expression to this evaluator — and neither does mixed int/float
arithmetic. Anything else is an error, never a silent demotion to a runtime
`if` — the whole contract of `@if` is that the other arm does not exist. The
right-hand side of the comparison may be a type name (`int`, `Point`), a
parameterised type (`List[int]` — and its element type is part of its identity,
so a `List[int]` is not a `List[str]`), or another type-valued expression
(`@typeof`, `@field_type`).

The introspections take a **type** first (a name, or a `@typeof(x)`), then the
member name as a string literal. Only a struct that declares the member answers
true; a type with no members at all — an `int`, a `List[int]`, an enum — is
simply `False`, not an error, which is what lets a generic body ask the question
of every `T`. A field is not a method and a method is not a field.

Both take an optional **third argument** — the type the member must *also*
match, because a name alone is not "the right member". For `@has_field` it is
the field's declared type; for `@has_method` it is the method's **signature**, a
function type with `self` excluded (the shape a call sees). Declared but
different is `False`, the same as absent; the comparison is exact (`int` never
matches `float`, `Box[int]` never matches `Box[str]`), and a generic struct's
members read with *this* instance's arguments, so `Box[int]`'s
`def get(self) -> T` matches `() -> int`. The match sees the method's
**checked** return type — an unannotated method whose return the checker
inferred matches exactly what its call sites see (the fixpoint epic
aligned the two; the match used to read only the written annotation).
**A refinement counts** in every typed meta form: a `Pos` field (`type Pos = int
where ...`) matches `Pos` and not `int`, a `List[Pos]` field does not match
`List[int]`, and `@field_type(S, "v") == int` is `False` for that `Pos` field
(`!= int` is `True`), the same answer `@has_field(S, "v", int)` gives. This is
the meta layer's own comparison; the checker's assignability is unchanged (a
`Pos` still widens to an `int` at an ordinary assignment):

```python
@if @has_field(@typeof(x), "value", int):        # a field of exactly this type
    ...
@if @has_method(@typeof(x), "get", () -> int):   # a method of exactly this shape
    ...
```

`@field_type` is stricter: asking for the type of a field the struct does not
declare **is** an error — no type could stand in that position — so guard it:

```python
@if @has_field(@typeof(x), "value") and @field_type(@typeof(x), "value") == int:
    v: @field_type(@typeof(x), "value") = x.value
```

Compile-time `and` / `or` **short-circuit** like their runtime counterparts: the
side a false `and` (or a true `or`) makes irrelevant is never folded — that is
what makes the guard above actually guard, for the very `T` that has no such
field.

`@compile_assert(cond, "msg")` turns the same condition grammar into a
**contract**: it stands among the declarations, and the program is rejected with
`msg` — verbatim, like `@compile_error` — unless the condition holds. Unlike the
diagnostic actions (which fire as the file is read), an assert's condition needs
the type environment, so it is evaluated by the checker once every declaration
is known; an assert in an **imported** module is carried to that same pass and
holds or fails identically.

```python
struct Rec:
    id: int

@compile_assert(@has_field(Rec, "id"), "Rec must carry an id for the registry")
```

**Specialisation inside generics** is the payoff. A generic body is checked once
per instantiation (front-end monomorphization), so inside a clone `T` *is* a
concrete type and each clone folds its own answer — the losing arm is never
type-checked for that clone:

```python
task label[T](x: T) -> str:
    """Field-directed code per instantiation."""
    @if @has_field(@typeof(x), "name"):
        return x.name             # only in the clones whose T declares it
    @else:
        return "anon"
```

> **Not yet: naming a `dict` type in a condition.** `@typeof(d) == Dict[str, int]`
> does not parse: a subscript takes one index in the expression grammar. Compare
> `@typeof(a) == @typeof(b)` instead.

| Attribute | Form | Effect |
|---|---|---|
| `@deprecated` / `@deprecated["msg"]` | decorator, on a `task` | every **call** to the task raises a warning; the task's `velo_task_info_t` records the deprecation (`stability` + `deprecated_msg`) |
| `@deprecated` / `@deprecated["msg"]` | decorator, on a **module** | every `from <module> import …` raises a warning — **once**, where the dependency is declared; running the module directly warns once; and every task it exports records the deprecation in its `velo_task_info_t` |
| `@export` | decorator, on a top-level `task` | `velo --emit-lib` gives the task a C entry point in the generated header, so a C host can call it as an ordinary function |
| `@abi[prefix="myns"]` | decorator, on a **module** | the C symbol **prefix** every name this compiled unit emits carries, replacing the default `velo_user_` — so two generated units with the same task names link into one binary |
| `@compile_error("msg")` | action | reports `msg` as an **error**, where it stands; the compile stops there |
| `@compile_warning("msg")` | action | reports `msg` as a **warning** |
| `@compile_note("msg")` | action | reports `msg` as a **note** |
| `@typeof(x)` | expression | the static **type** of `x` — in an annotation, or an `@if` condition |
| `@typename(x)` | expression | that type's **name**, as a string literal |
| `@has_field(T, "name" [, type])` | expression | whether the type declares that **field** (optionally of exactly that type), as a bool — in an `@if` condition, or any expression |
| `@has_method(T, "name" [, (params) -> ret])` | expression | whether the type declares that **method** (optionally of exactly that signature, `self` excluded), as a bool — same positions |
| `@field_type(T, "name")` | expression | the declared **type** of that field — in an annotation, or an `@if` comparison |
| `@field(x, "name")` | expression | the **value** of that field of `x` — folds to the member access `x.name` |
| `@fields(T)` | (compile-time operand) | a struct's field **names** — legal *only* as the iterable of an `@for` |
| `@parameter_types(T)` | (compile-time operand) | a function type's **parameter types** — legal *only* as the iterable of an `@for` |
| `@is_function(T)` | expression | whether `T` is a **function type**, as a bool — in an `@if` condition, or any expression |
| `@has_signature(T)` | expression | whether `T` is a function type that carries a **signature** — the guard for `@return_type` / `@parameter_types` |
| `@return_type(T)` | expression | a function type's **return type** — in an annotation, or an `@if` comparison |
| `@sizeof(T)` / `@sizeof(x)` | expression | the **storage size in bytes**, as an int literal — in any expression, or compared in an `@if` / `@compile_assert` |
| `@param("name", default)` | expression | a **compile-time parameter**, set by `velo --param name=value` — the whole value of a main-module const |
| `@compile_assert(cond, "msg")` | action (checked) | rejects the program with `msg` unless the compile-time condition holds; evaluated by the checker, works in imported modules |
| `@if` / `@elif` / `@else` | statement | picks an arm at compile time; the dead arm is neither checked nor emitted |
| `@for f in @fields(T):` | statement | **unrolls** the body once per field at compile time, `f` bound to each field's name as a string literal |
| `@for t in @parameter_types(T):` | statement | **unrolls** the body once per parameter, `t` bound to that parameter's **type** |
| `@property` | decorator, on a struct method | a read-only computed field, read `s.name` without a call |
| `@staticmethod` | decorator, on a struct method | a method with no `self`, called on the type: `P.make(...)` |
| `@derive[str]` | decorator, on a `struct` | synthesizes a `__str__` that renders the struct as `Name(f0, f1, …)` (instead of the opaque `#Name`) |
| `@derive[eq]` | decorator, on a `struct` | synthesizes a structural `__eq__`, making `==` / `!=` compare by value (see the dunder below) |
| `@derive[json]` | decorator, on a `struct`, an `enum` or a sum type | synthesizes `T.from_json(v, strict=False)`, `x.to_json()` and the `json.decode[T]` / `json.encode(v)` front doors (see "`@derive[json]`" below) |
| `@derive[iter]` | decorator, on a `struct` | synthesizes an `__iter__` walking the object graph, so `for n in root` traverses it (`tree` / `graph`, `dfs` / `bfs`, `preorder` / `postorder`) |
| `@edges[a, b]` | decorator, on a `struct` | WHICH self-typed fields are traversal edges, and in what order — without it every one is, which walks a `parent` back-pointer |
| `@unique` | decorator, on an `enum` | no two members may share a value — an explicit `= N` alias (legal without it) becomes a compile error naming both members |
| `@flags` | decorator, on an `enum` | a **bit-set** enum: auto-numbering is powers of two, `\|`/`&`/`^`/`~` stay in the enum type, `f in x` tests membership; negative member values are rejected |
| `@align[N]` | decorator, on a `struct` | the record's **C11 alignment** (`_Alignas(N)`) and the boundary its instances are handed out on; N is a power of two and may only RAISE the struct's natural alignment |
| `@nocopy` | decorator, on a `struct` | its instances own state no second value may share (a `zlib` stream's buffer): `.copy()` of it is a compile error, and so is `.copy()` of any struct, sum or protocol value that holds one (a field, a container element, a variant, an implementor), through a generic too; `.deepcopy()`, a spawn argument and a channel send are the owner's to refuse at run time (zlib faults) |
| `@module_task` | decorator, on a top-level `task` | under `--emit-module`, a further **entry** beside `main`, minted under its own name. It follows `main`'s rules: the same three signatures, the same return rule, never called, spawned or used as a value. Elsewhere it is an ordinary task nothing calls (see `docs/modules.md`) |
| `@test` | decorator, on a top-level `task` | a **test**: `velo --test` runs it as the child of its own isolating `Domain` and reports it; every other load drops it before the checker sees it, so no test reaches a build. A test takes no parameters and returns `None` or `None ! E` (an error it returns is a failure). `@test[deadline=200ms]` bounds its Domain (default 10 s of virtual time; `deadline=None` is none, `0ms` is refused); an overrun fails the test with `the test's deadline <d> expired`. `@test[memory=8MB]` gives its native run a memory budget and `memory_vm=8MB` its VM run one (a size literal of at least `1MB`, or `0`; no budget by default, and `memory=` alone leaves the VM run unbounded, since the two backends count different bytes: `Domain(memory=)`); a run that spends it fails the test with `the test's memory budget <m> is spent` and, in a one-backend run (not `--both`, where the backends cross the budget on different statements), the line of the allocation that crossed it (`(allocation at line N, in the module that allocated)`). It may sit beside the code or in the sibling module `x_test.velo`, which, in a `velo --test` run, may reach `x`'s private names and which no module imports (see `docs/testing-dream.md`) |
| `@facts[parks=0, native=True, rewinds=True, uses=none]` | decorator, on a `task` or method with a body | a **contract** on what the compiler knows about it (`velo --facts`, `docs/compiler-queries.md`): `parks=N` its park points number N, `native=True`/`False` the C backend lowers it or declines it, `rewinds=True`/`False` no loop of it keeps its memory or one does, `uses=` `none`, a capability class (`fs`, `net`, `proc`, `clock`, `entropy`, `env`, `extern`) or a list of them, the classes it may reach, `fails=` `none`, an error type or a list of them, the errors it may fail with (an upper bound on its return's error half; an error is named by its bare name, as `--facts` prints it: `json.JsonError` is `JsonError`). Name at least one. A C-backend compile (`--emit-c`, `--emit-exe`, `--emit-lib`, `--emit-module`) checks every contract of the main module and fails on one that does not hold, naming the fact and what it found; a plain run checks none, and `velo --test` checks those of every module it selects (and its `x_test`), each task's broken contract a failing row `<module>.<task> @facts` beside the tests, which still run; there each module is judged as a build of it would judge it (without its tests, so a contract on an in-file `@test` task is not judged while one in an `x_test` is; a library as if it had a `main`), a module that does not load as a program is one failing row `<module>.@facts` naming the first error, and `--only` and `--list` check none. A unit with no `main` (`--emit-lib`) is judged as this module alone (an importer may hand a task more satisfiers and task values) and its `native=` is not checked, which a note says (its `uses=` and `rewinds=` are judged that way too, a note says each: an importer may hand it more satisfiers and task values, and a task another module calls is no region root there); `native=` is the verdict of an executable build (`velo_lang_codegen_c`), whichever `--emit-*` mode asked, and a `--emit-lib` or `--emit-module` unit that has a `main` is judged by it too |
| `@priority[BAND]` | decorator, on a `task` | the **scheduler band** the task's spawned instances are queued in — `CRITICAL` / `URGENT` / `HIGH` / `UTILITY` / `NORMAL` (the default) / `LOW` / `BACKGROUND` / `DEFERRED` (gitea #31's 8-band ladder; CRITICAL is reserved by convention, DEFERRED is conditions-gated — flip the gate from the language with `velo.core.set_deferred_enabled`) |
| `@positive[param, ...]` | decorator, on a `task` | each named **parameter** takes a value of at least 1: a call passing a *literal* under 1 (an int or a duration, optionally signed) for one is a compile error at the literal, on both backends; a computed argument keeps whatever fault the task itself raises. The stdlib marks its timeout keywords that fault on 0 (`httpclient.get`'s `io_timeout`, `total_timeout`, ...); the names must be parameters of the task |

Rules worth knowing:

- The warning is raised at the **use**, not the declaration — a deprecated task
  nobody calls is silent.
- A call from **inside deprecated code** does not warn — neither from a
  `@deprecated` task, nor from a task of a `@deprecated` module. That is the
  C/C++ rule, and it is what makes a phased removal workable: code on its way out
  may call its deprecated peers without burying the caller who has *not* migrated
  in warnings from the very code being removed.
- A deprecated **module** warns once per import, not once per call: the fact is
  stated where it is *actionable* (the dependency), not N times where it isn't.
  Its tasks still carry the deprecation in their runtime self-description, so
  `proc <id>` in the shell reports them as deprecated.
- `@deprecated` is the **source of truth** for the deprecation. It overrides the
  docstring's Doxygen `@deprecated` tag (still supported) and, unlike the tag,
  also sets the stability level.
- An unknown `@attribute`, a bad argument, a duplicate, or an attribute in a
  position that form does not allow is an **error** — on every backend, since
  the pass runs inside the shared type check. (The one exception: an imported
  module's own attributes are validated by the **loader**, as each file is read
  — the merged program keeps every module's *declarations*, not the modules, so
  the import graph exists only there.)
- **The bracket is the whole distinction**, so writing the wrong one is a clean
  error naming the right one: `@deprecated("…")` says *"`@deprecated` is a
  decorator: write `@deprecated[...]`"*, and `@compile_error[…]` says
  *"`@compile_error` is an action and decorates nothing"*.

The layer lives in `src/velo/lang/meta.c` (`include/velo/lang/meta.h`) and owns
the whole `@` surface: the table of known attributes, their form, their argument
rules, and their meaning. Adding an attribute is a row in that table — the lexer,
parser, and AST already carry an arbitrary `@name[args]` / `@name(args)` (a
`VELO_AST_META` node, in the declaration's `metas` list or, for an action, in the
program's `actions` list), so nothing below the layer needs to know it exists.

### `@sizeof`: storage size at compile time

`@sizeof(T)` is the **storage size in bytes** of a value of type `T`, folded to
an int literal. Its argument is a type or an expression — whichever you wrote:
`@sizeof(Point)` is the struct, `@sizeof(p)` is whatever `p`'s static type is,
`@sizeof(int)` is the builtin.

```python
struct Header:
    kind: Kind        # an enum: 4 bytes
    name: str         # a pointer: 8

@compile_assert(@sizeof(Header) == 16, "Header must stay 16 bytes")

task main() -> int:
    """The size is a literal by the time either backend runs."""
    return @sizeof(int) + @sizeof(Header)     # 8 + 16
```

It answers for a **scalar** (`int` and `char` are 8, `float` is 8, `bool` is 1,
an enum is 4) and for a **struct**, whose record is laid out the way C lays one
out: each field at its own alignment, the whole rounded up to the widest
member's. A field that is a *reference* — a `str`, a `list`, another struct — is
a pointer, and contributes 8; a field-less struct is 1 (the placeholder byte
that gives such a value its identity).

Everything else — a `list`, a `dict`, a `set`, a `str`, a protocol, a sum, a
tuple, a fallible union, a function — is a **compile error**, naming the type:
those are pointers to storage, or by-value runtime aggregates, that this model
does not describe. A wrong number would be worse than no number, since it is
baked in.

An **`@extern` struct** is refused too, at either level — the type itself, or a
field holding one. It *is* a C type, and its header lays it out; what could be
modelled here is the velo mirror of it, which is exactly what differs (the
mirror holds `int`s where the header holds `u32`s, and an opaque handle is
stored by value rather than as a pointer). The number meant there is the C
type's, and that one is not the compiler's to compute.

Because a `@sizeof` folds to an int, it is also a **compile-time condition** when
compared (`==`, `!=`, `<`, `<=`, `>`, `>=`) with another `@sizeof` or with any
**constant int expression** — and it may appear anywhere inside one, so
`@sizeof(H) == 16`, `@sizeof(H) == 8 + 8` and `@sizeof(H) * 2 == 32` are all
layout contracts, and an `@if` can choose an arm by size. Three faults get their
own message rather than the generic one:

- an int literal too large for an `int` is reported as an invalid literal, and
  the caret is on **that literal** — in `@sizeof(H) == 1 + 99999999999999999999`
  the fault is the literal, not the `1` beside it;
- a division by zero anywhere in the expression (`@sizeof(H) == 1 // 0`) says so;
- a `@sizeof` that is an **operand of a non-comparison** —
  `@compile_assert(@sizeof(H) + 1, …)` — is told to compare it, since "must fold
  at compile time" would be misleading advice for an expression that folds
  perfectly well. (One level down, `@sizeof(H) * 2 + 1`, the `@sizeof` is no
  longer a direct operand and the generic message applies.)

**How it can be trusted.** The fold happens in the front end, so both backends
carry the same number and cannot disagree — but that means the number comes from
the compiler's *model* of the C it emits, while the real layout belongs to
whichever C compiler compiles that C. So the model leaves a receipt: for every
**struct** and every **enum** a `@sizeof` answered for, the generated C carries a
`_Static_assert(sizeof(struct velo_user_Header) == 16, …)`. On a target where the
model is wrong, the program **fails to compile**, naming the type, instead of
running with a wrong constant in it.

Those two are receipted because they are the two the compiler *guesses*: a
struct's layout is modelled, and C leaves an **enum's width
implementation-defined** (6.7.2.2p4 — `-fshort-enums`, the arm-none-eabi
default, makes a small one 1 byte, and there the assertion fires rather than
`@sizeof(Color)` quietly answering 4). The remaining scalars need no receipt:
their size is fixed by the type the backend spells, `int64_t` / `double` /
`bool`.

Inside a **generic** body, ask through the value — `@sizeof(v)` — and each clone
folds its own answer, the same way `@typeof(v)` does. (Naming the type parameter
itself, `@sizeof(T)`, does not resolve; nor does `@typeof(v) == T`. That is one
pre-existing limit of the compile-time type position, not a rule of `@sizeof`.)

`@sizeof` describes the language's storage model, which is the C backend's. It
is not a claim about the VM, whose values are boxed. See `examples/sizeof.velo`.

### `@param`: a compile-time parameter, set by `--param`

`@param("name", default)` is a **parameter of the program**: a module-level
const takes its value from the command line, or its default when none is
given.

```python
const N: int = @param("n", 1000)
const LABEL: str = @param("label", "run")
```

```sh
velo --param n=200000 --param 'label=big run' prog.velo
```

The front end folds each one to **one literal** of the const's declared type
before the type check, so both backends get the same code, `--emit-c` bakes the
value into the C, and the compiler queries read an ordinary const. The type is
`int`, `float`, `str` or `bool`; the default, when written, is a literal of it.

A value is never spliced into source. An `int` or `float` value must be exactly
one literal (an optional `-` in front), a `bool` is `True` or `False`, and a
`str` is the text the shell passed, as it is. Anything else (`1000; evil()`, a
trailing space, `2.5` for an `int`) is a compile error naming the parameter.
So is a `--param` the program does not declare (a misspelling cannot leave the
default silently in force), a name given twice, and a parameter with no default
and no `--param`. `@param` stands only as the whole value of a const in the
program's main module: an imported module's constants are its own.
`--param` is never read from the environment.

### `@priority`: which scheduler band a task runs in

The scheduler keeps **one ready queue per band** and always runs the highest
band that has work — strict priority, not a weight or a share. A ready `HIGH`
task runs ahead of every ready `NORMAL` one however long that one has waited,
and `LOW` runs only when nothing above it is ready. (Work-stealing takes from
the lowest band first, so bulk work is what migrates between cores.)

`@priority[BAND]` declares the band a task's spawned instances are queued in:

```python
@priority[LOW]
task bulk() -> int:
    """Background work: spawned first below, and runs last."""
    print("bulk")
    return 1

@priority[HIGH]
task urgent() -> int:
    """Latency-sensitive: spawned second, and runs first."""
    print("urgent")
    return 2

task main() -> int:
    """Prints urgent, then bulk."""
    with Domain() as d:
        a = spawn bulk() inside d
        b = spawn urgent() inside d
        x: int = await a
        y: int = await b
    ...
```

**A child that faults propagates the fault to its `with Domain()` scope.** A
spawned child that faults (an index-out-of-range, a division by zero, an
explicit `fail`) aborts the block at its **join**: the remaining siblings are
cancelled, and the fault is re-raised in the task that opened the Domain — the
same whether the child was `await`ed or only reached through the block's
implicit drain (before 2026-09-06 an un-awaited child's fault was silently
dropped). Because this is a runtime fault, an enclosing *non-fallible* task
still takes it (it is a task-kill that unwinds the scope, not a typed `T ! E`
you must handle); a **typed `fail`** that flows back as a value is unaffected;
and a child ended by `d.cancel()` or a Domain deadline is *cancelled*, not
faulted, so it raises nothing. See `docs/fault-propagation-design.md`.

**The join names the child that failed** (gitea #586). When several children
fault, the scope reports the FIRST to arrive (DEC-447-6), as
`a spawned task failed: <task> (spawned at line <n>): <its own fault text>`,
on both backends: for example `a spawned task failed: divider (spawned at
line 14): division by zero`. The child's text is cut at the carried-text bound
(104 bytes) and the whole message at the 160-byte fault-message bound, each
cut ending in `…`; a child that owns a Domain of its own is named with its
own join's report quoted. The report is made once, at the join: an explicit
`await` of the failed child still prints the child's own fault line first and
then `awaited task failed`.

**`with Domain(isolate=True) as d:` CONTAINS a child's fault instead of
propagating it** (gitea #134, DEC-CF-1..3): the fault is counted (and logged as one WARNING
naming the child and its fault, gitea #590), but never latched and never cancels the siblings, so the block's
implicit join never raises and the healthy children run to completion. This
is a property of the SCOPE that would otherwise catch the fault, not of the
child or the spawn site — a plain, non-isolated Domain nested INSIDE an
isolated one still propagates a grandchild's fault to its own (non-isolated)
owner exactly as above; that owner's own resulting fault is what the outer
isolated scope then contains. An **explicit** `await` of a contained child
that faulted still raises `"awaited task failed"` (DEC-CF-3) — containment
governs only the scope's own implicit reaction, never something the program
asked to observe directly; to observe the fault as a value instead, await
with the fault view, `await h ! TaskFault` (below). `d.cancel()` and a scope deadline are unaffected by
`isolate` either way. `isolate` takes a literal `True`/`False`
(`Domain(50ms, isolate=True)` combines with the deadline); a non-literal is a
type error. See `docs/contained-fault-design.md`.

**`await h ! TaskFault` observes a contained child's fault as a value**
(gitea #1318). It yields the child's result with `TaskFault` added to its
error set (`int` becomes `int ! TaskFault`, `int ! E` becomes
`int ! E | TaskFault`), handled like any fallible result (`match`, `!`):

```python
with Domain(isolate=True) as d:
    h = spawn job(n) inside d
    r = await h ! TaskFault
match r:
    case TaskFault(name, text, code, line, spawn_line):
        print(name, "crashed:", text)
    case v:
        print("ok", v)
```

`TaskFault` is the prelude's `error struct` with the child's task name, its
fault text (cut at the 104-byte carried bound), the runtime error code, the
line its fault is blamed on (0 = none) and the line of its spawn. A future
that carries no detail (a refused spawn) reads as name `""`, line 0 and the
text `awaited task failed`. It has no `__str__` (`str()` renders
`#<TaskFault>`, like the other builtin errors): spell the join's words with an
f-string. A child the Domain's deadline cancelled reads as a `TaskFault` too
(gitea #13 S4): code 6 (`VELO_ERROR_DEADLINE`), the text `the Domain's
deadline expired`, line 0 (nothing it ran faulted) and its name and spawn
line; its defers have run. A plain `await` of it prints that line, then
raises with code 6 and `awaited task failed` at the await, so a task that
awaited an overrun child carries code 6 too: line 0 and the deadline text
are what say the child itself was cut. A child cancelled any other way
(`d.cancel()`, a sibling's fault, its owner's own cancel) is not a fault: the
view still raises, as does `exit()`. The view is accepted only on a future
spawned into `Domain(isolate=True)` (a join with a plain future,
in a list or across branches, is not); otherwise it is the type error
"`await h ! TaskFault` needs h spawned into `Domain(isolate=True)`: in a
plain Domain the child's fault cancels its siblings and the join re-raises
it". A module where another `TaskFault` (declared or imported) shadows the
prelude's cannot use the view: "'TaskFault' here names a declaration other
than the prelude's, which shadows it: rename that one to observe a child's
fault". A `select` arm takes the view too, `case r = await h !
TaskFault:`, binding the same widened union. Both backends run the view as
a binding's whole right side (`r = await h ! TaskFault`) or a select arm
when its union has a C name; elsewhere in an expression, the C backend
declines it by name (`--why-not-native`) and the program runs on the VM.

The bands are `HIGH`, `NORMAL` (the default — a task with no `@priority` is
`NORMAL`) and `LOW`, spelled **bare** here: the decorator annotates a
declaration, and a declaration should not need an import to describe itself. The
same three are also a real enum, `TaskPriority` in the [`velo`
module](ref-11-where-it-s-going-the-vision-condense.md#the-standard-library), for the positions that take a *value*.

**A spawn site can override the declaration** for one child, which is what the
enum is for — the same task is legitimately bulk work in one place and urgent in
another:

```python
from velo.core import TaskPriority

with Domain() as d:
    a = spawn work(x) inside d                              # the declared band
    b = spawn work(y) inside d priority TaskPriority.HIGH   # this child only
```

The clause takes an expression of type `TaskPriority` — a member, or a variable
holding one — and it must be *that* enum, from the `velo.core` module. (Like any
expression at a spawn site, it has to be one the native backend lowers; an
`await` in that position runs on the VM and makes the program decline natively,
saying so.) A plain int is
refused (the bands are a named set, and a number out of range would be silently
clamped), and so is a different enum that merely happens to be spelled
`TaskPriority`, since the member's value is what reaches the scheduler.
`priority` is a **contextual** keyword: it is recognised only in this position,
so it remains an ordinary identifier everywhere else — including as the name of
a variable holding the band this very clause takes.

Precedence is spawn site, then declaration, then `NORMAL`.

**A running task can re-band ITSELF** with `set_priority(band)`, which takes
effect at its next yield or wake — a band is read when a task is *queued*, so
nothing changes mid-slice:

```python
@priority[HIGH]
task serve(ch: Chan[int]) -> int:
    """Urgent while starting up, ordinary once warm."""
    handshake()
    set_priority(TaskPriority.NORMAL)
    v: int = recv ch          # the next park is where the new band takes effect
    return v
```

There is deliberately **no way to set another live task's band** — no
`h.set_priority(...)` on a spawn handle. A task's `priority` shares a 32-bit
word with the scheduler state that the wake path writes from another thread, so
only two moments are safe: before a task is ever queued (the spawn site) and
from inside the task itself. If you need to re-band someone else, send them a
message and let them do it.

`set_priority` is refused in a **generator** body (it runs inside its consumer's
task) and in a **dunder** like `__str__` (it runs as part of whatever task
rendered the value) — neither has a band of its own. That refusal is
*syntactic*, so it reaches one level only: a helper called *from* a generator or
a dunder compiles, and reports a runtime error there instead ("set_priority()
has no task here"). Natively both shapes decline, so no backend disagrees. It is also **declined
natively** in a task that lowers to a plain C function rather than a task
state machine, since there is no task header there to set; the VM can do it
(a helper call is a frame inside the caller's task), so that difference is a
decline rather than an error.

**A band is chosen when a task is QUEUED**, which is what makes the example
above deterministic: neither child runs until `main` parks on its first `await`,
so both are already queued by then and the band — not the spawn order — decides
who goes first. The band is set before the child is ever queued, which is also
the only moment a program can set *another* task's band: `priority` shares a
machine word with task state the runtime writes while the task is live, so a
live task's band is its own business (the runtime itself re-bands a parking
call's caller on its home thread, below).

Both backends apply the band where they create a **velo-task child** — a
`spawn` of a velo task — so a program's *output order* is identical on the VM
and in the emitted C, which is the only way a scheduling band is observable at
all, and how `examples/priority.velo` pins it. (A coroutine `@extern` spawn is
minted by the module machinery and never gets a header here, so `@priority` on
an `@extern` task is refused rather than quietly ignored.)

A plain **call** of a task is not a spawn: it runs in the caller's band on
both backends, whatever the callee's `@priority` says (the VM runs it as
frames of the caller's task; natively the hidden child of a parking call
takes the caller's band). The callee starts in the caller's slice, so
a `DEFERRED` caller that closed the gate itself still runs its callee up to
the callee's first park, as the VM does; the gate holds only what comes
after a park or yield. So a `set_priority` inside the called task
re-bands the caller's task, which keeps the band after the call returns
(natively the caller takes the hidden child's final band as it resumes).

`@priority` on **`main`** is accepted and does nothing: `main` is created by the
host, not spawned, so there is no queuing decision to influence. Both backends
agree about that, which is why it is inert rather than divergent.

### `@align`: a struct's alignment

`@align[N]` on a struct gives its record a **C11 alignment** of N, and hands
every instance out on an N-byte boundary. For a value the hardware cares about
the address of — a cache line, a vector register, a DMA buffer, a tensor row:

```python
@align[64]
struct Row:
    """One row of a matrix, on its own cache line."""
    a: int
    b: int
```

N must be a **power of two** (C11 6.7.5p3), at most 4096, and it may only
**raise** the alignment the struct already has — a struct is aligned to its
widest member, so a weaker request is rejected rather than silently ignored:

```
velo: m.velo:3:1: error: '@align[4]' on 'Row' is weaker than its natural
alignment of 8 (a struct is already aligned to its widest member) — '@align'
can only raise it
```

Because C rounds a type's size up to its alignment, **`@sizeof` sees the
padding**: the `Row` above is 64 bytes, not 16. The two features read one
layout, so they cannot disagree.

Two things carry the alignment into the generated program. The record gets
`_Alignas(N)` on its **first member** — C11 cannot write one on a struct type,
but a struct's alignment is its strictest member's, and member zero is at offset
0 either way, so nothing moves. And every site that mints an instance uses the
arena's **aligned** bump, `velo_arena_alloc_aligned` — the constructor *and* the
deep copy made when a struct crosses a task boundary. That second one is the one
worth stating: without it the alignment would hold for a value built locally and
silently not for one handed to a spawned task.

The arena's default padding is only `_Alignof(max_align_t)` — 16 on Linux
x86-64, **8** on Windows x64 — so over-alignment is not something the ordinary
allocation path could have provided. The aligned bump computes its padding from
the cursor's *address*, so it holds whatever alignment `malloc` happened to give
the chunk.

As with `@sizeof`, the request is granted by the C compiler rather than by this
one, so the emitted C carries the receipt:
`_Static_assert(_Alignof(struct velo_user_Row) == 64, …)`. A target that will
not grant it fails to compile instead of quietly handing out under-aligned
instances. See `examples/align.velo`.

Like `@sizeof`, `@align` is a statement about the language's storage model,
which is the C backend's. On the **VM** it is inert — a value there is a boxed
`velo_lang_value_t`, and no address it hands out is the programmer's to depend
on. What the two backends *do* share is the number: `@sizeof` folds in the front
end, so the padding an `@align` adds is visible identically on both.

### Function types: `@is_function`, `@has_signature`, `@return_type`, `@parameter_types`

A function type is spelled `(int) -> int` and is an ordinary type: a parameter
takes one, `@typeof` yields one for a task named as a value. It is a type
argument like any other: `List[(int) -> int]`, `Dict[str, (int) -> float]`,
`Tuple[(int) -> float, int]` hold function values, and a mismatch message
names the whole spelling on both sides (gitea #644). A parameter position
may be `mut`, `(mut List[int]) -> None` -- the type of a task whose parameter
is `mut` (gitea #802 M4, "Immutability follows the value").

A function type also carries its **effects**, written as words between the
`)` and the `->` (docs/function-effects-design.md): `parks` (a call may
suspend the calling task) and `mutates` (a call may write state the function
captured, which its call site cannot see; a `mut` parameter is already in
the type and is not one). `(int) parks -> int`, `(Rec) mutates -> None`,
`(int) parks mutates -> int`. An unwritten effect means PURE. A pure
function fits an effectful slot and never the reverse: pure <= `parks` <=
`parks mutates`, the positions themselves staying invariant. A lambda's
and a task's effects are INFERRED from the body, never written on a task: a
lambda parks when its body can reach a park (a sleep, a receive, a call to a
task or value that parks), and mutates when it writes through a capture (a
container mutator or a field write on one, a capture passed to a `mut`
parameter, a `mut self` method on a captured receiver, a call to a captured
`mutates` value). So `f: (int) -> int = lambda v: slow(v)` is refused when
`slow` sleeps; write `f: (int) parks -> int`. An implicit dunder (`__str__`
behind `print`) may call neither kind: it cannot suspend, and it is
read-only. The two words
are contextual, so `parks` and `mutates` remain ordinary names everywhere
else, and a diagnostic spells a function type the same way. Two function
values join as `mut` positions do: a ternary takes the union of their
effects, while a name rebound on two paths to values whose effects neither
contain the other's has no single type after the join.

Three introspections read a function type, and a fourth guards them.

```python
task twice(x: int) -> int:
    """..."""
    return x * 2

@if @is_function(@typeof(twice)):                 # a bool, so it stands in an @if
    r: @return_type(@typeof(twice)) = twice(21)   # a type, so it stands in an annotation
```

Every function type a program can spell carries its signature (the opaque
`Func`, which did not, is a reserved name since gitea #621), so
`@is_function` and `@has_signature` agree on every spellable type.

**`@has_signature(T)` is the guard** for the signature-reading operators:

```python
@if @has_signature(@typeof(v)):
    r: @return_type(@typeof(v)) = ... # this arm is reached only when it answers
```

The dead arm is never type-checked, which is what makes the guard mean
something: a `@return_type(int)` inside an arm that folds away is never an
error. Like `@has_field`, a type that could never qualify — an `int`, a struct
— is **false** rather than an error, so a generic can ask about any `T` without
first establishing that it is a function at all.

Note the argument is a TYPE, so it is a type name or a `@typeof(...)`. Naming
the task is also the more portable spelling: a function VALUE lowers natively
for any signature whose parameters, return and captured locals are native
value types (the generated closure is a typed per-signature fat pointer),
including one held in a struct field; a function value held directly inside
a container or a tuple, passed across a spawn / await boundary, or converted
to a wider function type (an `(int) -> int` value into an `(int) -> float`
slot) still stays on the VM today.

The last form reads the parameters, and it is a **sequence** rather than a
single answer — so like `@fields` it is legal only as the iterable of an
`@for`, and the loop variable binds a **type**:

```python
task pack(n: int, label: str, on: bool) -> int:
    """..."""
    return n

mut ints: int = 0
@for t in @parameter_types(@typeof(pack)):
    @if t == int:                    # `t` IS a type — compare or annotate it
        ints = ints + 1              # 1
```

Each iteration substitutes that parameter's spelled type for `t`, so the body
uses it exactly where a hand-written type would go — an `@if` comparison as
above, or an annotation (`acc: t = ...`).

`@parameter_types` reaches every function type whose parameters have an
annotation SPELLING: `(int, str) -> bool` carries its parameter types even
though it names nothing, so a generic handed an annotation-derived type — a
function-typed parameter, a literal signature — still gets every one. A
parameter whose type cannot be spelled (an `Array[F64]`) is a compile error
naming that parameter, not a silent gap.

Parameter *names* have no such property at all — they exist only when the type
came from a declaration, so an annotation-derived type has none — which is why
there is no `@parameter_names`.

### Compile-time reflection: `@fields`, `@for`, `@field`

Where the introspections *ask* about a type's shape, reflection *iterates* it —
so a per-field routine is written **once** and specialised per struct, with no
boxing and no runtime type tags. `@fields(T)` names a struct's fields;
`@for f in @fields(T):` **unrolls** its body once per field (`f` is that field's
name, a string literal, each iteration); and `@field(x, f)` reads a field by a
compile-time name, folding to the ordinary member access `x.<field>`. All three
are expanded away in the front end — no backend ever sees them.

```python
task field_sum[T](x: T) -> int:
    """Sum a struct's int fields, generically."""
    mut s: int = 0
    @for f in @fields(@typeof(x)):               # spell the type @typeof(x) in a generic
        @if @field_type(@typeof(x), f) == int:   # keep only the int fields
            s += @field(x, f)                    # → s += x.<field>
    return s
```

Each instantiation unrolls its own field count and folds its own per-field `@if`
arm — `field_sum[Point]` sums `x` and `y`, a `field_sum` over a one-field struct
sums the one. `examples/compile_reflection.velo` runs it.

### `@derive` — generated methods

**On an enum** a hand-written `def __str__(self) -> str` in the enum body is a
third way to answer that question (it is exclusive with the two derives below).
`str(v)`, an f-string hole and `print(v)` all render through it or through the
derive; an enum with neither renders its default text, `Color.RED` (see
**Enums** below). The same rule holds for an enum NESTED in a printed container
(list, set, dict key or value, tuple) and for an enum field of a `@derive[str]`
struct, generic or not: with a `__str__` returning `"red!"`,
`print([Color.RED])` is `[red!]`.

**A `print` renders its whole line before writing any of it** (both backends),
so a `__str__` that faults makes the `print` write NOTHING: not the arguments
before it, not a newline. The `__str__`'s own side effects (a `print` inside it)
run during the render and so come out BEFORE the line.

There are two derive targets, and both answer the same question — what
does `str(v)` render? `@derive[name]` synthesizes a hidden member-name task, and
the checker rewrites `str(v)` on that enum to call it — so `str(Dir.SOUTH)` is
`"SOUTH"` and f-strings render names. Works across modules (a derived decl is
reachable from any module — its reserved `___` spelling is the access control).

`@derive[str]` is the same machinery with the text you choose — a **str enum**:

```python
@derive[str]
enum Level:
    DEBUG = "debug"
    WARN  = "warning"
    ERROR = "error!"

print(str(Level.WARN))        # warning
print(f"{Level.ERROR}")       # error! — f-strings render it directly
int(Level.WARN)               # 1 — the value is still the ordinal
```

Every member of a str enum declares its string, and a string on a member of an
ordinary enum is an error naming the decorator — one enum is one thing. The two
targets are mutually exclusive, since each would claim the same `str(v)`.

**A str enum is not a `str`.** Its runtime value is the member's ordinal, so it
matches, compares and keys exactly like any other enum and costs nothing extra;
what the decorator buys is rendering. Passing one where a `str` is expected is a
type error, and `c == "red"` compares an enum with a string — write
`str(c) == "red"` when you mean the text. See `examples/str_enum.velo`.

The struct targets below are unchanged.

`@derive[…]` on a struct asks the compiler to **synthesize methods** from the
struct's shape (built on the reflection above), so the boilerplate is written
zero times:

```python
@derive[str, eq]
struct Point:
    x: int
    y: int

# print(Point(3, 4))        -> Point(3, 4)      (str; else the opaque #Point)
# Point(3, 4) == Point(3, 4) -> True            (eq; else identity, so False)
```

- **`@derive[str]`** synthesizes a `__str__` rendering the struct as
  `Name(f0, f1, …)`. Each field renders as `str(field)` would, so any field
  `str()` accepts is accepted (a `char` field renders its character); a
  rank-1 `Array[U8]` field renders as `str(bytes)` does, a verbatim byte copy
  (binary or NUL bytes included) (gitea #596).
- **`@derive[eq]`** synthesizes a structural `__eq__` (field-by-field `==`).
- The three derived dunders (`str`, `eq`, `hash`) run as ONE shared routine
  over the struct's field layout on both backends (`velo/lang/cgstruct.h`):
  the compiled C and the VM compare, hash and render a `@derive`d struct
  through the same code, so they cannot drift.
- **`@derive[iter]`** synthesizes an `__iter__` that **walks the object graph**,
  so `for n in root` traverses the structure itself (see below).

`str` and `eq` are monomorphized — a generic struct gets one of each per
instantiation — and a field the target can't handle (`str` on a container, `eq`
on a value with no equality) is a compile error naming the field. `hash` is
built per use: an instantiation whose field cannot hash (`Box([1, 2])`) has no
`__hash__`, which costs nothing until it is a dict key or set element, where the
error names the field.
`examples/derive.velo` runs them.

### `@derive[json]` — typed JSON decode and encode

`@derive[json]` on a struct, an enum or a sum type (its module must
`import json`) gives it a typed JSON form, both ways, with no `Json` tree
walking by hand:

```python
import json

@derive[json]
struct Event:
    """One event."""
    kind: str
    amount: int
    tags: List[str]
    attrs: Dict[str, float]
    parent: Event          # a struct field: missing or null is None

match json.decode[Event](text):
    case json.JsonError(msg, pos):       # not JSON at all
        print(msg, pos)
    case json.JsonPathError(msg, path):  # JSON, but not an Event
        print(msg)                       # "expected integer, got 1.5 at $.amount"
    case e:
        print(json.encode(e))            # e.to_json(), serialized
```

- `json.decode[T](text, strict=False) -> T ! JsonError | JsonPathError` parses
  and decodes; `T.from_json(v, strict=False) -> T ! JsonPathError` decodes a
  `Json` already parsed; `x.to_json() -> json.Json` and `json.encode(x) -> str`
  (or `json.encode[T](x)`) go back. `json.decode` and `json.encode` are
  expanded at the call: they are direct calls only, never values or imports.
- A field is `int`, `float`, `bool`, `str`, a `@derive[json]` struct, enum or
  sum type (in any module), or a `List[T]` / `Dict[str, T]` of those, nested
  freely, and a field may be any of these `| None`; any other field type is a
  compile error naming the field. An `int` field refuses a
  fraction, an exponent and a value outside the int range; `float` reads any
  number exactly.
- A member the struct does not name is ignored; `strict=True` makes it a
  `JsonPathError` ("unknown key at $.items[2].colour"), at every depth.
- A missing member of a field that declares a default takes that default,
  built only then, as the constructor would build it in the struct's module (a
  task call or a module constant included); a present member, `null`
  included, decodes as below (the rules that follow hold for every field),
  and `strict=True` is unchanged. That includes a struct-, sum- or
  `T | None`-typed field: absent, it takes its default, not None.
- A missing member of a field with no default is an error ("missing key at
  $.amount") and a JSON `null`
  is the kind `null`, except for a struct- or sum-typed field or a `T | None`
  field (`n: int | None`, `tags: List[str] | None`, T one of the field types
  above), whose value may be None: there both decode to None, and None
  encodes as `null`. A plain `int`, `str`, enum, `List` or `Dict` member must be
  present and non-null.
- Every error carries the full path to the failing value (`$.events[3].amount`,
  `$.attrs["a.b"]`). Encoding a nan or an infinity FAULTS: JSON has no spelling
  for them.
- An **enum** is its member's name as a JSON string (`"RED"`), and a str enum
  (`@derive[str, json]`) its declared string, the one `str(v)` renders; any
  other string is an error naming it ("unknown member PINK of Color at
  $.cs[1]"). An alias encodes as the first member with its value. A `@flags`
  enum is refused: a combination of flags has no name.
- A **sum type** `type Shape = Circle | Rect` is its variant's object with a
  tag member `"type"` first, naming the variant:
  `{"type": "Circle", "r": 2.5}`. Every variant must be `@derive[json]`. A
  missing tag, a tag that is not a string and an unknown variant are errors at
  `$.….type`; under `strict=True` the tag is a known member. A sum has no
  methods of its own, but `x.to_json()` works on it all the same, and
  `json.encode[Shape](Circle(1.0))` writes a variant with its tag (plain
  `json.encode(Circle(1.0))` writes the struct, untagged).
- `json.encode` writes the text as pieces joined once, building no `Json`
  tree: on a nested order it is about twice as fast natively as
  `json.serialize(x.to_json())` (bench rows 34 and 35), and its memory is
  linear in the document's size, where `serialize` grows one string and a
  document of a few hundred KB already needs gigabytes. Its text is
  `json.serialize(x.to_json())`'s byte for byte, except that a None struct or
  sum at the top encodes as `null`, as it does as a field, where `to_json()`
  on None faults.
- The generated code is ordinary velo: it lowers natively and boxes nothing.
  Member renaming is not supported yet. `examples/json_orders.velo` is a typed
  JSON web service built on it: an `http` handler decodes the request body
  into a struct and answers with an encoded one.

