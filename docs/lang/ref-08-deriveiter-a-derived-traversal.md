<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
### `@derive[iter]` — a derived traversal

A struct that refers to itself *is* a tree, and `@derive[iter]` makes it
iterable without a hand-written walk:

```python
@derive[iter]
struct Node:
    value: int
    left: Node
    right: Node

# for n in root:            -> visits root, then the left subtree, then the right
#     print(n.value)
```

An **edge** is a field of the struct's own type (`Node` — nullable, so `None`
ends the branch), a field of a **sum type holding it** (below), or a list of
either (`List[Node]`). Everything else is payload.

### `@edges` — which fields are edges

By default **every** edge-typed field is an edge, in declaration order. That is
wrong for a **parent back-pointer**, and silently so:

```python
@derive[iter]
struct Node:
    v: int
    parent: Node      # inferred as an edge — the walk goes UP
    left: Node
    right: Node

# for n in some_left_child:   visits the child, its PARENT, and its SIBLING.
# "Iterate this subtree" quietly became "iterate the whole tree".
```

`@edges` names the edges outright, and the order it names them is the order
they are walked:

```python
@derive[iter]
@edges[left, right]           # parent is payload now
struct Node:
    v: int
    parent: Node
    left: Node
    right: Node
```

It is bare field names, like `@derive`'s targets — not a string. A name that is
not a field, is not an edge-typed field (a `Node`, a sum holding `Node`, or a
List of either), or is repeated, is a compile
error naming it. At most `VELO_LANG_MAX_ITER_EDGES` (32) may be named — a cap on
EDGES, not on fields.

`@edges` describes the type, so it stands on its own: a struct may carry it with
no `@derive[iter]`, in which case nothing consumes it yet — but the names are
still checked, so a typo is reported rather than silently ignored.

**Naming only the back-pointer walks UP**, which is how you get the ancestor
chain out of the same machinery:

```python
@derive[iter]
@edges[parent]
struct Node:
    v: int
    parent: Node
    left: Node

# for n in leaf:   visits leaf, its parent, its grandparent, … to the root.
```

Three modifiers choose the walk — **which nodes**, **in what direction**, and
**in what order**. Each has a default, so `@derive[iter]` alone is a cycle-safe
depth-first preorder:

| Axis | Default | Alternative |
|---|---|---|
| which nodes | `graph` — keeps a visited set | `tree` — no set, faster, does not terminate on a cycle |
| direction | `dfs` — depth first | `bfs` — level order |
| order | `preorder` — a node before what it reaches | `postorder` — a node after it |

Any default may be named explicitly (`@derive[iter, graph, dfs, preorder]` is
the same as `@derive[iter]`). Naming both sides of an axis — `tree, graph`,
`dfs, bfs`, `preorder, postorder` — is an error.

```python
@derive[iter]                    # graph, depth-first, preorder
@derive[iter, postorder]         # a node after everything it reaches
@derive[iter, bfs]               # level order: all of depth 1, then depth 2, …
@derive[iter, bfs, postorder]    # reverse level order: deepest level first
@derive[iter, tree]              # no visited set (acyclic data only)
```

Over `1(2(4, 5), 3(6))` the two directions differ:

| Walk | Visits |
|---|---|
| `@derive[iter]` (depth first) | `1, 2, 4, 5, 3, 6` |
| `@derive[iter, bfs]` (level order) | `1, 2, 3, 4, 5, 6` |

**Graph (the default) is cycle-safe.** It keeps a visited set, so a node reached
by two paths is visited **once** and a **cycle terminates**:

```python
@derive[iter]
struct Node:
    v: int
    next: Node

# a -> b -> c -> a  (a cycle)
# for n in a:  visits a, b, c  — and stops
```

**`tree` opts out of that set.** It is faster and allocates nothing, and on
acyclic data the two agree exactly — but on a cyclic graph a tree walk **does
not terminate**, and a shared node is visited once per path that reaches it. Use
it when the data is known to be a tree.

Postorder is a true DFS finish order: a node comes after everything reachable
from it. With `bfs` it is the reverse level order, which satisfies the same
property by a different route — the deepest level comes out first.

Two more things worth knowing:

- The walk is **iterative** — an explicit stack depth-first, a queue
  breadth-first — never recursion, so the depth of your data does not become
  depth on the call stack.
- Every combination lowers **natively on both backends**. The visited set is
  an ordinary `Set[int]` keyed by [`id()`](ref-09-id-object-identity.md#id--object-identity).

### Edges through a sum type

A tree's children are often a **sum**: an element holds elements, text and
comments. An edge may be a field (or a `List`) of a sum type that has the
decorated struct as one of its variants. The walk visits only the items that
**are** the struct and descends into them; the other variants, and None, are
skipped. The loop variable stays the struct:

```python
type Xml = Element | Text | Comment | Pi

@derive[iter]
struct Element:
    name: str
    ns: str
    attrs: List[Attr]
    children: List[Xml]

# for el in doc:            -> doc, then every element below it, in document
#     print(el.name)           order; text, comments and PIs are skipped
```

The synthesized walk tests each item with the variant pattern
(`case Element as child:`, [ref-06](ref-06-parallel-loops-parallel-for-the-no-c.md#narrowing-a-sum-case-element-as-el)),
which binds the item itself, so the graph walk's visited set keys the node in
the tree and a shared or cyclic node is still visited once. A sum with a
second struct variant is followed only through the decorated struct: an `M`
in `type T = N | M` is skipped with everything under it. `@edges` may name a
sum field like any other edge, and the walk modifiers apply unchanged.

`xml.Element` and `html.Element` derive it, so `for el in doc:` visits every
element of a document in document order. `json` does not: a `JObj` holds its
values through `JEntry`, a struct that is not a variant of `Json`, so a walk
over `Json` would stop at every object. Iterating JSON needs an edge through
a struct hop, which this does not provide.

A struct with no edge-typed field (nothing to traverse), one that already
declares `__iter__`, and — for now — a *generic* struct are each a compile
error naming the reason.

### Macros: user-defined `@` forms

Everything above this line is a **built-in** `@` form: `@if`/`@for` fold at
compile time, `@sizeof`/`@typeof`/`@field` reflect the program, `@derive`
synthesizes methods — but they are all *the compiler's* forms, spelled in C.
A macro is the same mechanism opened up: a task decorated `@macro`, invoked
exactly like any other `@` form (`@name(args)` in expression/statement
position, or a bare `@name` above a `struct` — see [item
macros](#item-macros--the-derive-generalization) below) and **folded away**
before either backend ever runs — no new keyword, no new token. A *template*
macro's parameters and result are ordinary velo types (an `int`, say); a
*procedural* macro's are values of the small curated `ast` type described
below. An unrecognized `@name` still falls through to a visible `@macro` task
of that name (a built-in `@` form always wins, so a macro can never shadow
`@typeof`).

There are two tiers, and they are one mechanism, not two:

#### The template tier — `@quote`

A macro whose body is exactly `return @quote: ...` (a statement quotation) or
`return @quote(...)` (an expression quotation) needs no compile-time
evaluation at all: the expander clones the quotation and splices it in place
of the call.

```python
@macro
task swap(a: int, b: int) -> int:
    """Swap two locals -- a template macro."""
    return @quote:
        tmp = a
        a = b
        b = tmp

@macro
task double_it(x: int) -> int:
    """Double a value -- an expression template."""
    return @quote(x + x)

task main() -> int:
    mut x: int = 1
    mut y: int = 2
    @swap(x, y)                    # statement position: an action, no value
    mut z: int = @double_it(x + y) # expression position: replaced by its value
    return z
```

Inside a quotation, a bare identifier that names one of the macro's own
parameters is a **hole**, filled with the actual argument at each call —
`a`/`b`/`x` above. Every OTHER name the quotation *binds* (a local variable
declaration, a loop variable, an assignment target) is template-local and is
not a hole.

`@splice(name)` is an explicit, equivalent spelling of a hole —
`@quote(@splice(x) + x)` and `@quote(x + x)` mean the same thing for a
parameter `x`; it exists so a hole can be marked unambiguously where a bare
name might otherwise read as template-local. **v1 ships only this form**:
`@splice` may wrap exactly one of the macro's own parameters by name, never a
computed expression (`@splice(a + b)`, or a local the macro's own code
built) — the antiquote-of-a-computed-fragment shape sketched for the
procedural tier was not implemented, and a procedural macro's own code may
not invoke `@`-forms at all (it constructs and returns `ast` values
directly, as `double_expr` below does — no `@quote`/`@splice` involved).

An argument with an effect (it contains a call, a macro invocation, an `await`
or a `spawn`) runs **at most once**. Calls to the pure builtins `len`, `str`,
`abs`, `min`, `max`, `sum`, `round`, `ord`, `chr`, `char`, `format`, `int` and
`float` have no effect, so `@clamp(len(xs), 5)` is fine. Such a call is re-read like
`xs[0]`, so a template may see a later value, as `len` of a channel shows. `len`
and `str` lose that if the program declares a `__len__` or `__str__`, since it
could be what runs, and any builtin does if a local, task or struct shadows its
name. Every method call and user call counts.

A hole read once, outside a loop, is substituted where it stands, so an
unreached read does not run the argument. A statement template that reads the
hole more often than that, or inside a loop, `@for` or lambda, gets the argument
bound to a hygienic local ahead of its statements, so it runs first, even if the
template's reads are never reached and before any argument still substituted.
Where no local can stand in, the expansion is refused: an expression template,
which has no statement ahead of it, a hole the template assigns, and an argument
reading a name the template `@capture`s. A `@typename(x)`-style form reads the
type, so it does not count. A plain name or an effect-free expression like
`x + y` is substituted at every read, which is how `swap` above assigns its
arguments. A procedural macro holds its argument as syntax, so what it repeats
is the macro's own choice.

#### The procedural tier — ordinary compile-time velo

A macro whose body is anything else is the **procedural tier**: ordinary
velo — `match`, `if`, loops, list/dict/set operations, calls to other pure
tasks — run at compile time on a non-parking sub-VM, returning a value that
replaces the call. This is what lets a macro *inspect* its own argument and
choose a different expansion per call site, which a template alone cannot do:

```python
from ast import Expr, Binary, BinOp, Int

@macro
task double_expr(e: Expr) -> Expr:
    """Double `e`: fold a literal via `+`, otherwise multiply by 2."""
    match e:
        case Int(text, pos):
            return Binary(BinOp.ADD, e, e)
        case _:
            return Binary(BinOp.MUL, e, Int("2"))

task main() -> int:
    x: int = 7
    a: int = @double_expr(3)   # sees an Int  -> expands to 3 + 3
    b: int = @double_expr(x)   # sees an Ident -> expands to x * 2
    return a + b
```

See `examples/macro_template.velo` and `examples/macro_procedural.velo` for
runnable, end-to-end versions of both tiers.

A procedural macro's parameter may also be typed `ast.StructDecl` (macro
hardening MHF-S2) — the SAME reflected shape an [item macro](#item-macros--the-derive-generalization)'s
sole parameter gets — rather than `Expr`. The invocation argument in that
slot must NAME a visible struct (a bare identifier, or a dotted
`module.Name`); the checker resolves it at the call site and hands the
macro body the struct's fields to walk, letting an ordinary expression/
statement macro reflect a struct passed BY NAME rather than only the one
struct an item macro's own decorator sits on:

```python
from ast import StructDecl, Expr, Str, ListLit

@macro
task field_names(row: StructDecl) -> Expr:
    """A list literal of row's field names."""
    mut lst: List[Expr] = []
    for f in row.fields:
        lst.append(Str("\"" + f.name + "\""))
    return ListLit(lst)

struct Kayttaja:
    """A user."""
    id: int
    nimi: str

task main():
    for name in @field_names(Kayttaja):
        print(name)   # "id", "nimi"
```

Mixed signatures are ordinary: any parameter may be `Expr` or `StructDecl`,
in any order.

#### The `ast` module — a curated, versioned AST value

A macro never sees the compiler's real (and weekly-changing) AST struct. It
sees `ast`, a small **curated** stdlib module of ordinary velo structs and
sum types: `type Expr = Ident | Int | Float | Str | Bool | NoneLit | Binary |
Unary | Call | Attr | Index | MultiIndex | Propagate | ListLit | TupleLit |
Opaque`, an analogous `Stmt` sum (`Let Assign ExprStmt Return Fail If While
For Block Pass Opaque`), a `Type` leaf (`name`, `args: List[Type]`, and —
gitea #50 TM-S4 — `extents: List[Expr]` for a bracketed SHAPE list like
`Tensor[F32, [2, 3]]`'s own `[2, 3]`, carried faithfully as the extent
expressions it actually is rather than folded into more `Type`s; additive,
defaults to `[]`, so a plain `Type(name, args)` still round-trips exactly
as before), and the `BinOp`/`UnOp` enums. A list
of children (a `Call`'s arguments, a `Block`'s body) is a plain `List[Expr]`/
`List[Stmt]` — an ordinary, for-in-able generic list, walked with a plain
`for` loop like any other velo list (gitea #69 JL-S4; an earlier revision
used a hand-written Nil/Cons chain instead, before the self-recursive
`List[<sum>]` lowering gap it worked around was fixed — see
`docs/json-lowering-design.md`). **`Opaque`** is the stability valve: any
real AST node outside the curated set reflects as an `Opaque` handle a macro
may carry and splice but not inspect (so does an expression nested more than
150 levels deep, below that depth, gitea #637), so a macro survives an internal AST
change that adds a case macros don't yet name. **`MultiIndex(base, indices)`**
is a rank-N subscript `t[i, j]` (gitea #50 TM-S2): `Index` is single-argument
only, and a multi-argument bracket with no keyword argument reflects as
`MultiIndex` instead — this equally covers an explicit generic instantiation
like `f[8, 4]`. The KEYWORD ARGUMENT is the deciding factor, not the shape:
a bracket that has one (`Tensor[F32, [2,3], device=host]`) is still
`Opaque`.
Item macros (below) add `StructDecl`/`TaskDecl`/`Param`/`Field`, each list of
them (`List[Field]`, `List[Param]`, `List[TaskDecl]`) equally plain.

#### Hygiene

A macro's binders can never collide with the caller's names, and this holds
by construction rather than by a diagnostic: every name a quotation (or a
constructed `ast.Let`) *binds* is renamed, once, to a fresh spelling using a
joint (`___X___`) the lexer refuses inside a normal identifier — so the
renamed name is literally unforgeable by any program text. `swap`'s own
`tmp` above can never be the same binding as a caller's `tmp`:

```python
task main() -> int:
    mut tmp: int = 999   # unrelated to swap's own `tmp`
    mut x: int = 1
    mut y: int = 2
    @swap(x, y)
    return tmp            # still 999
```

A **free reference** inside a macro's output — naming a task, struct, const
or builtin rather than a hole or a template-local binder — must resolve to
the *same* thing at the use site that it resolves to where the macro is
defined; the expander refuses (by name) a would-be capture (the use site
already has a local of that name) or a missing import, rather than silently
resolving to the wrong thing. The escape hatch is `@capture(name)` inside a
`@quote`, which marks one identifier as deliberately use-site-resolved (an
anaphoric macro, e.g. one that binds `it`) — explicit, so it reads as a
decision rather than an oversight.

#### Rules the parser enforces — and how a macro's output meets them

A macro's output never passes through the parser the way written source does:
a template's `@quote` is parsed once, in the macro task, *outside* the context
it is later spliced into (so any parser rule that reads context — "inside a
generator", "inside a defer body" — saw nothing); a procedural or item macro's
`ast` value is reified straight into the AST, bypassing the lexer and the
parser altogether. A rule that exists only in the parser is therefore
bypassed by a splice, and three of them were (gitea #727, #730, #718). The
rule is: **every parser rejection that a macro can reach is re-checked on the
expanded body**, by the checker (or, for a literal's text, where the value is
reified), reading the same predicate. The audit (gitea #744) of every
rejection `parser.c` makes. An `Opaque` node was parsed under its own rules and every context-free rule is intact; only the context-dependent ones (inside a generator, inside a defer body) and the nodes a macro *constructs* can be bypassed:

| Rule (parser site) | Re-checked over the expanded body by | Before #744 |
|---|---|---|
| valued `return` in a generator (`parse_return`) | `check_stmt` RETURN arm | #727 |
| `defer` inside a defer body (`parse_stmt`) | `check_stmt` DEFER arm | #730 |
| `reply()` reached through a generator's helper | `tc_check_generator_waits` | #718 |
| `yield` outside a generator; `yield` in a defer body (`parse_yield`) | `check_stmt` YIELD arm | **bypassed**: an item macro that copies a reflected generator body (its yields are `Opaque`) into a sibling built without `is_generator` aborted the VM |
| a generator needs a body; a generator needs `-> yields T` (`parse_fn_tail`) | `check_generator_shape` (`check_task`, `check_method`) | **bypassed**: `TaskDecl(is_generator=True, has_body=False)` hit an internal error |
| a match needs at least one case (`parse_match`) | `check_stmt` MATCH arm | **bypassed**: `Match(subject, [])` was accepted |
| a literal's text is one lexeme: quotes, escapes, one code point per char, an ASCII `\xHH` bytes body, number and duration forms (lexer; `parse_primary`) | `reify_literal_lexeme_ok` re-lexes the text with the real lexer and the parser's own char/bytes validators | **bypassed**: `Str("hello")` printed `ell`, `Str("")` crashed the checker, `Bytes("abc")` ran out of memory, `Char("'ab'")` failed at run time |
| a name is one identifier lexeme, not a keyword (every name slot: a task, parameter, type parameter, local, loop variable and label, keyword argument, attribute, `with` name, pattern, `@` name, type) | `reify_name_ok` scans the text with the lexer's own token rules and keyword table: one `IDENT` spanning all of it (a dotted run where the parser takes one: a type's module, a qualified pattern), never `velo__…`; a name holding the compiler's `___` joint is accepted where the parser's own desugars mint one and an item macro hands it back (a local, loop variable, reference, attribute, type, pattern, loop label, `with` name), and refused in a task's, parameter's, type parameter's, keyword argument's and `@` name, where it would forge a mangled C name | **bypassed** (gitea #2140): `Let("q = 0; int z", ...)` was pasted into the emitted C as written, and a `TaskDecl` named with an `#include` and a constructor built an executable that ran code at start while the VM ran nothing. The C backend keeps a belt: a unit whose names are not C identifiers fails before any C is written |
| docstring is `"""…"""` (`docstring_ok`) | `reify_taskdecl` (a `TaskDecl.doc` must be triple-quoted and one string lexeme); a body-leading `Str` stays an ordinary statement | already covered |
| nesting depth (`VELO_LANG_MAX_NESTING`) | reify's own depth bound (200) and the macro step budget | already covered |
| an assignment target is a simple name; destructuring limits | `check_stmt` ASSIGN arm ("only simple names can be assigned"); the curated `ast` has no destructuring node (a quote that spells one is parsed, with the limits, by the parser) | already covered |
| a block needs an indented body | none needed: an empty `If`/`While` body is accepted and both backends agree | harmless |
| item macro's emitted method vs its struct (dunder signature, duplicate name, `@priority` arguments) | the ordinary declaration checks over the injected `TaskDecl` | already covered |

Rules a macro **cannot** break, because `ast` has no node for the construct
(so nothing is pinned): `parallel for` result binding, `const` locals, struct
`where` clauses, enum and protocol bodies, `import`/`from`, sum-variant
declarations, `select` arm counts, a bare `*` in a parameter list (a `Param`
carries one `keyword_only` flag, never a second separator), a generic task's
`! E` fence, f-string holes, the removed `try`/`raise`, the renamed
`true`/`false` (an `Ident("true")` is just an unbound name), and every rule of
the declaration grammar. A template quote that holds one of them is parsed, by
the parser, inside the macro task, with the construct's own rule intact.

#### Item macros — the `@derive` generalization

A bare `@name`, or `@name[a, b]` with **bracket arguments** for a
**procedural** item macro (macro hardening MHF-S4 — a template item macro's
`@quote` cannot name an argument, so it stays a bare decorator), above a
`struct` is an **item macro**: it receives the struct reflected as an
`ast.StructDecl` (name + fields, *structurally* — this runs before the
checker has even collected task signatures, exactly where `@derive` itself
runs) as its FIRST parameter, then each bracket argument reflected as an
`ast.Expr` — one per remaining parameter, in order — and returns a
`List[TaskDecl]` (v1's curated surface has no general `Decl` sum yet, only
this one concrete element type) that is injected onto the struct, precisely
the mechanism `@derive` uses internally, now available to write in velo
instead of C:

```python
from ast import StructDecl, Param, Type, Return, Attr, Ident, TaskDecl

@macro
task derive_getters(sd: StructDecl) -> List[TaskDecl]:
    """One get_<field>(self) -> <field type> per field."""
    mut out: List[TaskDecl] = []
    for f in sd.fields:
        params: List[Param] = [Param("self", Type(sd.name, []))]
        body: List[Stmt] = [Return(True, Attr(Ident("self"), f.name))]
        m = TaskDecl("get_" + f.name, params, True, f.type_ann, body)
        out.append(m)
    return out

@derive_getters
struct Vec2:
    x: int
    y: int
```

A procedural item macro's further parameters are ordinary `Expr` values bound
from bracket arguments at the invocation (macro hardening MHF-S4; defaults,
keywords and variadics since gitea #145 — see the next section):

```python
from ast import StructDecl, Expr, Param, Type, Return, Binary, Attr, Ident
from ast import TaskDecl, BinOp

@macro
task describe(sd: StructDecl, prefix: Expr) -> List[TaskDecl]:
    """A describe(self) -> str method whose body embeds `prefix` verbatim."""
    params: List[Param] = [Param("self", Type(sd.name, []))]
    body = Binary(BinOp.ADD, prefix, Attr(Ident("self"), "name"))
    m = TaskDecl("describe", params, True, Type("str", []),
                 [Return(True, body)])
    return [m]

@describe["widget: "]
struct Widget:
    name: str
```

#### Bracket and call arguments bind like an ORDINARY CALL

A macro's parameter list is an ordinary task parameter list, and an
invocation binds against it with the ordinary call rule (gitea #145,
`docs/macros-design.md` DEC-MACRO-11) — same order, same diagnostics. So
past the decorated-declaration parameter (item tier), or from the first
parameter (expression/statement tier), a macro may declare **defaults**,
**keyword-bound** parameters, **keyword-only** parameters (after a bare
`*`), and a trailing **variadic** `*rest: Expr` that collects every surplus
positional as a `List[Expr]`:

```python
@macro
task join(sd: StructDecl, sep: Expr = "|", *rest: Expr) -> List[TaskDecl]:
    """Injects tag(self) -> str, joining `rest` onto the name with `sep`."""
    ...

@join                      # sep = the default "|", rest = []
@join["-", "a"]            # sep = "-",  rest = ["a"]
@join["+", "a", "b", "c"]  # sep = "+",  rest = ["a", "b", "c"]
@join[sep="="]             # sep bound BY NAME, rest = []
```

A bare `@name` above a declaration is exactly `@name[]`.

**A DEFAULT IS SURFACE SYNTAX, not a value.** A bracket argument is
unevaluated syntax reflected into an `ast.Expr` and never resolved, so a
default is simply *the tokens an omitting invocation behaves as if it had
written* — reflected through the same path. That is why `sep: Expr = "|"` is
legal even though `"|"` is a `str` and not an `Expr` *value*: such a default
is not type-checked. It also means a `@macro` task called ORDINARILY from
another macro's body must pass such a parameter explicitly; omitting it is a
compile error, because the value an ordinary call would bind is not the one
a macro invocation binds.

A **template** macro (`return @quote…`) takes defaults and keyword arguments
too, but may not be variadic — a quotation fills each hole with one
expression and has no form that splices a list. `**kwargs` is refused at any
tier: there is no curated keyword-dictionary reflection for a macro argument
to land in. A bracket element may not be a function-type literal. Every one
of these, and every arity/keyword mistake, is refused by name.

An item macro composes with a real `@derive` on the same struct (both run,
in a fixed order, in the same pre-Pass-1 band), and a `def ...:` inside a
`@quote:` at item position is the template-tier shorthand for the same thing
— see `examples/macro_item.velo`, which shows both shapes side by side
(and the docstring rough edge the procedural shape has today — see "What v1
does not do" below).

#### Task item macros — a sibling `task`, not a method

A bare `@name` above a `task` is likewise an item macro (gitea #50 TM-S3,
`docs/tensor-macro-design.md` DEC-TM-7), but a PROCEDURAL one only (a
template `@quote: def ...:` cannot decorate a task — its single quoted decl
cannot express "zero or more siblings"). Its first parameter must be typed
`ast.TaskDecl` instead of `ast.StructDecl`: the decorated task, reflected
*structurally* — `name`, `params: List[Param]`, `has_ret`, `ret_type`, and
`body: List[Stmt]` — exactly the same pre-Pass-1, never-a-resolved-type
posture `StructDecl.fields` already has. Its returned `List[TaskDecl]` is
**appended as fresh top-level tasks, never replacing the decorated one** —
the same synthesis band and `program`-append primitive `@grad` (below) uses
for its own `_grad` sibling:

```python
from ast import TaskDecl, Param, Ident, Call, Binary, BinOp, Int, Return

@macro
task inject_double(td: TaskDecl) -> List[TaskDecl]:
    """A <name>_double sibling that calls the original and doubles it."""
    mut args: List[Expr] = []
    for p in td.params:
        args.append(Ident(p.name))
    call = Call(Ident(td.name), args)
    body: List[Stmt] = [Return(True, Binary(BinOp.MUL, call, Int("2")))]
    return [TaskDecl(td.name + "_double", td.params, td.has_ret,
                     td.ret_type, body)]

@inject_double
task foo(x: int) -> int:
    return x + 1

task main() -> int:
    return foo(3) * 10 + foo_double(3)   # 4*10 + 8 = 48
```

`Param.mutable` (a `bool`, additive — every existing `Param(name, type_ann)`
construction still compiles, defaulted to `False`) tells a macro whether a
reflected parameter was declared `mut`, e.g. to decide whether it may
write through an out-parameter the decorated task takes.

A task item macro is refused, by name, above a **generic** task — its own
type parameters have no way to reach the macro's pre-Pass-1 sub-VM. (An
earlier rule also refused a task that carried the builtin `@grad` decorator
alongside another item macro, since the two ran as separate, undesigned-
to-interact synthesis passes; gitea #50 TM-S7/DEC-TM-9 deleted that C
transform and handed `@grad` to an ordinary stdlib item macro, so the
restriction no longer applies — `@grad` composes with another item macro
exactly as any two item macros would.) Idempotence on a re-check of the
same tree needs no separate bookkeeping:
the injected sibling carries the synthesis band's usual `derived` marker
and the triggering decorator is stripped the same way a struct-decorating
item macro's is, under the same `!program->flag` check-once guard the
whole synthesis band shares.

#### Reporting a usage error — `-> Expr ! MacroError`

A procedural macro's return type may optionally be made **fallible**:
`-> Expr ! MacroError`, `-> Stmt ! MacroError`, or (for a procedural item
macro) `-> List[TaskDecl] ! MacroError`. `MacroError(msg: str, pos:
List[SourcePos] = [])` is the *only*
error type a macro may name this way — anything else is refused, by name,
at the signature, before the body is ever run. `fail MacroError("...")`
from inside the body becomes a **named compile error at the invocation**
(never at the macro's own `fail` line), carrying the message verbatim
(truncated with a trailing `...` past roughly 100-128 bytes, a little
less for a longer macro name, so the whole diagnostic always fits). Pass
the offending node's own `pos` (`fail MacroError("need a string", pos)` in a
`case Int(text, pos):` arm) and the error is reported at that node instead
of the invocation:

```python
from ast import Expr, Str, MacroError

@macro
task require_column(name: Expr) -> Expr ! MacroError:
    """The argument must be a string literal."""
    match name:
        case Str(text, pos):
            return name
        case _:
            fail MacroError("bad SQL: no such column")

task main() -> int:
    return @require_column(42)
    # compile error: macro 'require_column': bad SQL: no such column
```

A macro that never reaches its `fail` arm expands exactly as a non-fallible
one would — the fallible signature changes only what happens when the
macro's own code decides to reject the call, never how a successful
expansion runs. Before this, a macro's only rejection path was whatever VM
fault its body happened to trip (an out-of-range index, say), surfacing as
a generic `macro 'm': index out of range` that named the accidental
mechanism rather than the actual problem.

#### What v1 does not do

- **Procedural macro bodies are pure and fuel-bounded.** No `time.sleep`/`await`/
  `spawn`/`with Domain`/`select` (the same non-parking fence the compile-time
  sub-VM already enforces), no `@extern`/`@native`/coroutine-extern call, no
  IO. Every pure builtin, and calls to other tasks (macro or ordinary) that
  are themselves pure, are fine. A macro that runs away is a compile error
  (a fixed step budget), never a hang — there is no wall clock to defeat.
- **A procedural macro's return type must be exactly `Expr` or `Stmt`**
  (optionally made fallible with `! MacroError`, see above) — the two
  curated sums, not a narrower member (`Ident`, `Call`, …) directly. A
  parameter may be `Expr` or `StructDecl` (macro hardening MHF-S2, see
  above) but never `Stmt` (an invocation argument is always an expression),
  and never a `List[Expr]`/variadic parameter — a macro's argument count is
  fixed by its declared parameters, same as any task — though since gitea
  #145 those parameters may be defaulted, keyword-bound or variadic, so the
  earlier design sketch of a `sum_all` folding any number of operands DID
  ship after all, spelled `*xs: Expr` (velo's ordinary variadic) rather than
  as a `List[Expr]` parameter type. A `StructDecl`-slot argument
  must NAME a struct that is visible at the call site (not a generic
  instantiation's element, not a computed expression); a generic struct's
  own (uninstantiated) declaration is admitted.
- **Item macros inject methods onto a `struct` only.** A procedural item
  macro's parameter list must be `StructDecl` first, then zero or more
  `Expr` parameters bound from bracket arguments (`@name[a, b] struct S`,
  macro hardening MHF-S4; defaulted, keyword-bound and variadic since gitea
  #145, DEC-MACRO-11) — a template item macro (`@quote: def ...:`) still
  takes no bracket arguments, since its quote cannot name one. A GENERIC
  struct decorated with a bracket-arg procedural item macro (probed, not
  merely reasoned about) works with no special-case guard needed: it runs
  correctly on the VM, lowers natively, and matches (`tools/parity.sh`,
  `tools/parity-asan.sh` clean) — consistent with MHF-S2's own finding that a
  generic struct's bare declaration is admitted, not refused, for
  `StructDecl` reflection generally. A PROCEDURAL item macro above a
  `task` is supported (gitea #50 TM-S3, see "Task item macros" above) —
  narrower than the struct case: no template tier, and the result is
  always APPENDED as a fresh sibling, never a replacement or an injected
  method. A macro above an `enum`, a macro that *replaces* a top-level
  declaration outright, and a macro that itself defines a `@macro` are
  still out of v1. Pattern-position
  (`case @m(...):`) and type-position (`x: @m(...)`) macros are likewise
  deferred. `$`-sugar for `@splice` is deferred (spell it out); so, for now,
  is a `doc` field on a procedurally-constructed `TaskDecl` — see
  `docs/backlog.md`'s "Dogfood finding, S5".
- **Macros fold away entirely — no backend ever sees one.** A macro's
  *output*, like hand-written code, can still hit an existing native-backend
  gate decline (a boxed shape it produces, say); that is an ordinary, safe
  decline, not a divergence — `--why-not-native` names it at the macro's use
  site.
- **Free-reference hygiene is by detection, not full referential
  transparency.** v1 refuses a would-be capture or a missing import by name;
  it does not (yet) resolve every free name in the macro's own defining
  module regardless of where the macro is invoked.
- **No live-schema validation.** A macro that parses and checks a string at
  compile time (the SQL-macro shape sketched in `docs/macros-design.md`'s
  driving example) can check *syntax* and *structure* against another
  declaration, never against an external system (a database's live schema)
  — that would need a trusted build-time-effect escape from the purity
  boundary above, which v1 does not have.

#### `@elementwise` — a fused elementwise kernel, in the stdlib

`docs/macros-design.md`'s "future tensor-shape macro" is no longer future:
`from elementwise import elementwise` (tensor macro epic TM-S1, gitea #50)
is a stdlib statement macro over the curated `ast` surface, and the first
macro that *rewrites* an argument's tree rather than only matching or
splicing it verbatim. The compiler's own automatic tensor fusion (see
[`Tensor[T, [dims]]`](ref-05-arrayt-dense-numeric-storage-unboxed.md#tensort-dims--the-same-storage-shaped)) already
fuses a chain of `+ - * /`/`relu()`/`exp()`/`log()`/`sigmoid()`/`tanh()` over
named tensors and broadcast scalars into one loop with zero surface — but its
kernel set is closed: no expression shape richer than that chain (a compound
scalar sub-expression, a view, a call, an arbitrary user formula).
`@elementwise` is the escape hatch for exactly that gap. (Division and
tensor-scalar broadcast were part of it until gitea #116, and `exp`/`sigmoid`
until gitea #117; the two examples below now have one-line built-in
spellings — `w = w - lr * g` and `zb.sigmoid()` — and are kept because they
show the macro's own shape: `sigmoid_into` in particular hand-writes the
NAIVE, non-stable `1 / (1 + exp(-z))` rather than the built-in kernel's stable
form, which is a property `@elementwise` cannot see either way.)

```python
from elementwise import elementwise
from math import exp

task sigmoid_into(mut out: Tensor[F32, [1, 3]], z: Tensor[F32, [1, 3]]):
    """out = 1 / (1 + exp(-z)), one fused pass."""
    @elementwise(3, out, [z], [x], 1.0 / (1.0 + exp(0.0 - x)))

task sgd_step(mut w: Tensor[F32, [1, 4]], g: Tensor[F32, [1, 4]], lr: float):
    """w = w - lr * g — a tensor-scalar broadcast, outside the closed set."""
    @elementwise(4, w, [w, g], [wi, gi], wi - lr * gi)
```

`@elementwise(n, out, [inputs...], [names...], body)` takes an `n`-element
flat `reshape[n]()` view of `out` and every input (zero-copy, rank-agnostic
— a `[2, 3]` tensor and a `[6]` tensor reshape to the identical flat view),
and expands to one `for k in range(n): out_flat[k] = body` loop, with every
placeholder `Ident` in `body` structurally rewritten to its matching
input's `k`-th flat read. `n` may be **any int-valued expression** — a
literal (`4`), or a run-time count such as `len(w)` for a rank-1 operand or
`len(t) * len(t[0])` for a rank-2 one (gitea #120, classifier epic slice
C10; a run-time row view's own `len()`, gitea #119, works the same way).
`elementwise` itself never inspects `n`: it rides through verbatim into
`reshape[n]()`/`range(n)`, and the ordinary checker enforces everything —
a literal `n` against a static tensor's shape is a compile-time mismatch
exactly as a hand-written `t.reshape[5]()` would be, and a run-time `n`
(or a static `n` against a dynamically shaped
[`Tensor[T]`](ref-05-arrayt-dense-numeric-storage-unboxed.md#tensort-dims--the-same-storage-shaped)) is `reshape`'s own
pre-existing run-time count agreement — reached once per operand, so two
operands of different actual lengths fault at whichever one's flat view
disagrees with `n` first, with no separate agreement check needed.
`out`/every input must be a plain name; `inputs`/`names` must be
equal-length lists of distinct plain names; `body` may name no unsupported
shape (a lambda, a multi-axis subscript, a keyword-argument call — all
reflect as `Opaque`
and are refused by name). `out` may also appear among `inputs` (the SGD
step above): each element is read from every flat view before `out`'s own
slot is written, so aliasing is correct by construction. The loop stores
only the *final* value of `body` per element, so the [numerical
guard](ref-05-arrayt-dense-numeric-storage-unboxed.md#numerical-guards-trapping-nan-and-inf-at-the-store) — armed —
never observes an intermediate overflow a multi-statement form of the
same computation would have trapped on (`1.0 / (1.0 + exp(500))`'s
`exp(500)` overflows to `+Inf`, but it is never itself stored anywhere the
guard watches, and the final sigmoid value is finite).

Every macro up to here matches or splices its argument verbatim.
`@elementwise` recursively walks `body`'s `ast.Expr` tree and rebuilds it,
substituting each placeholder — the tree-rewrite capability the design
round measured before this macro existed: a procedural macro can `match`
and reconstruct a curated `ast` value with the same constructors it reads,
which is ordinary velo over a sum type, not a new mechanism. The macro's
own fabricated binders (the flat views and the loop variable) are ordinary
`Let`/`For` nodes in its result, so the existing binder-hygiene renames
every occurrence of them — including the ones built deep inside the
recursive rewrite — to the unforgeable `___X___<n>` joint, exactly as it
would for a name built at the top of an ordinary procedural macro's body.
A placeholder that shadows one of the tensor arguments' own names (`w`/`g`
as both the input Idents and the placeholder names) is unambiguous and
correct — substitution matches by name, and "the body is the caller's own
expression" — and two `@elementwise` invocations in one scope get
independent, distinctly renamed binders. A body naming a placeholder that
was never declared in `names` is left untouched by the rewrite and
resolves as an ordinary **unbound name** at the splice site — a compile
error, never a wrong number.

The full design — the census this generalizes, the decisions and their
rejected alternatives, and the slice-by-slice history — is
`docs/macros-design.md`; `@elementwise`'s own design round (including the
measured tree-rewrite capability and the two further gaps it named but did
not need — a multi-axis subscript, and reflecting a task declaration) is
`docs/tensor-macro-design.md`.

#### `@grad` — reverse-mode automatic differentiation, in the stdlib

`from autograd import grad` (tensor macro epic, gitea #50) is a stdlib
**item** macro: a compile-time reverse-mode transform written in ordinary
velo over the curated `ast` module, covering the FULL op set — an `Ident`
alias, `+ - * /` of two tracked names, a tensor<->scalar broadcast in
either order, a rank-1 tensor element read, literals, the three named
kernels `relu()`/`sum()`/`matmul()`/`matmul_accel()`, the four
transcendentals `exp()`/`log()`/`sigmoid()`/`tanh()`, and `transpose()`
(gitea #115, classifier slice C9, widened the set past TM-S6's).
`@grad` was originally a **C builtin** (gitea #49 T7-1,
`synthesize_grad_tasks`, ~1200 lines of `typecheck.c`); the tensor macro
epic re-expressed it as this stdlib macro (TM-S5/S6) and, once oracle-proven
bit-for-bit equivalent to the original (see below), TM-S7 (DEC-TM-9) deleted
the C transform and handed the macro the `@grad` name — the one visible
change at a call site is the now-mandatory import; the synthesized sibling,
the fences, and the numbers are all unchanged. **The op set was widened past
TM-S6's by gitea #115 (classifier slice C9)**: tensor/tensor `/`, a
tensor<->scalar **broadcast** in either operand order (`t OP s` / `s OP t`,
all four operators — the scalar itself is never differentiated, and is
refused by name if it is a value DERIVED from tracked data within the
body (e.g. `n = w.sum(); z = w / n`), since this macro carries no adjoint
for an untracked scalar; a literal, an ordinary scalar parameter, a
body-local bound from a literal, and a body-local plainly aliasing a
parameter are all accepted, since none of the four can ever be
"derived"), the four elementwise transcendentals
`exp()`/`log()`/`sigmoid()`/`tanh()`, and `transpose()`. Every VJP is one of:
`exp`: `dx += dy * y`; `log`: `dx += dy / x`; `sigmoid`: `dx += dy * y * (1
- y)`; `tanh`: `dx += dy * (1 - y * y)` (`y` in each case is that op's own
output, reused from the tape); tensor/tensor `a / b`: `da += dy / b`, `db -=
dy * y / b`; `t + s` / `s + t`: `dt += dy`; `t - s`: `dt += dy`; `s - t`:
`dt -= dy`; `t * s` / `s * t`: `dt += dy * s`; `t / s`: `dt += dy / s`;
`s / t`: `dt -= dy * y / t`; `transpose()`: `dx += transpose(dy)`. See
`docs/tensor-macro-design.md`'s VJP table for the full derivations and the
scalar-tracking rule.

```python
from autograd import grad

@grad
task loss(w: Tensor[F32, [2]]) -> float:
    """L(w) = (w0 - w1)^2."""
    a = w[0]
    b = w[1]
    diff = a - b
    result = diff * diff
    return result
```

decorating `loss` synthesizes `task loss_grad(w, w_grad: Tensor[F32, [2]])
-> float`: an out-parameter, never a `Tuple` element (since a `Tensor` is
refused inside one), which runs the forward statements, a reverse sweep,
writes `dL/dw` element-by-element into the trailing `mut` parameter, and
returns the loss; `loss` itself stays callable, unchanged. The fences: every
differentiated Tensor parameter is float-storage and rank 1 or 2, with each
extent either a **literal** integer of **any size the language admits** or
`_`, a run-time one (gitea #173); a straight-line body of at most 32
instructions; `return <name>` naming a computed scalar.

**Every Tensor parameter is differentiated** (gitea #114), and the sibling
takes **one `<name>_grad` out-parameter per differentiated parameter, in
parameter order**, after the forward parameters. A model with a bias, or an
MLP with two layers, gets every gradient from one call:

```python
from autograd import grad

@grad[constants=[x]]
task loss(x: Tensor[F32, [8, 64]], w: Tensor[F32, [64, 32]],
          b: Tensor[F32, [8, 32]]) -> float:
    """L(x, w, b) = sum(relu(x @ w + b))."""
    h = x.matmul(w)
    z = h + b
    r = z.relu()
    s = r.sum()
    return s

# loss_grad(x, w, b, w_grad, b_grad) -> float
```

`@grad[constants=[…]]` is the **opt-out**: it names the Tensor parameters to
hold CONSTANT — a batch, a target column — which then ride the forward pass
undifferentiated and get no out-parameter. Everything not named is
differentiated. `constants` is an ordinary defaulted macro argument (gitea
#145), so a bare `@grad` IS `@grad[constants=[]]` — one macro, one
transform, the empty default reflected through the same path a supplied list
takes. (It was a second macro, `@grad_const[[x]]`, until the macro system
learned optional arguments; that spelling is gone.) The marking changes
**only** whether the extra out-parameter exists — the other gradients are bit-for-bit identical either
way. A name in the list that is not a parameter, one that names a
non-Tensor parameter, and marking every Tensor parameter constant (nothing
left to differentiate) are each refused by name.

Until #114 the rule was **positional and silent**: the FIRST Tensor
parameter was differentiated and every further one rode as a constant, so a
bias, or an MLP's second layer, had no gradient — the sibling still
compiled, still ran, and still returned the right loss. A missing derivative
is invisible downstream, which is why the default is now "differentiate
everything" and the exception has to be written down. A parameter the body
never reads is legal and its gradient is a written **zero** (the copy-out
runs for every differentiated parameter), not an untouched out-parameter.

The extents used to be capped at `[1, 32]` per axis and 256 elements in
total, and that cap is **gone** (gitea #113): it was never a property of
differentiation but of the emitted PROGRAM, because the reverse sweep's
per-element steps — `relu()`'s masked scatter, `sum()`'s broadcast, and the
copy-out into the out-parameter — were emitted one statement per element.
They are emitted as `for` loops now, one per tensor axis, so the synthesized
sibling's size does not depend on the extents at all: measured, a 16x16 loss
went from 633 KB of generated C to 136 KB, and a 1000x64 weight matrix (250
times as many elements) emits 138 KB in the same 0.10 s. The gradients did
not move — the loop nests visit the elements in exactly the row-major order
the unrolled form did, so every pinned number is unchanged.

**The extents themselves no longer have to be literals** (gitea #173,
DEC-TM-16). A `_` axis — and so a bare `Tensor[F32]`, which is rank 2 with
both extents open — is read at RUN time off the argument it belongs to
(`len(v)` at axis 0, `len(v[0])` at axis 1, the spellings any velo program
already uses), so the classifier's own `logistic_loss(w, b, x, y)` over an
`[n, d]` batch differentiates without padding anything to a fixed width. A
literal extent keeps the literal path, byte for byte. The RANK is still
static, per axis the rule is independent (`Tensor[F32, [_, 3]]` is legal and
allocates its adjoint with one run-time argument), and shape AGREEMENT stays
the language's own rule rather than the macro's: a compile error where both
extents are constants, a positioned run-time fault where either is not.

**A non-differentiable scalar CALL may appear as a body statement too**
(gitea #185, DEC-TM-17), for exactly one admitted set: `len(...)`/
`float(...)`/`int(...)`, nested arbitrarily deep (`float(len(x))`,
`float(int(len(x)))`), where `len`'s own argument is a bare tracked value
(`len(x)`, axis 0) or that value's own row at index 0 (`len(x[0])`, axis
1) — exactly the two shapes the run-time-extent machinery above already
reads. This is what lets section 1.4's own `n = float(len(x))` / `loss =
m / n` compile verbatim: `len(x)` reads a tracked tensor's own SHAPE,
never its data, so there is no gradient contribution the macro could ever
drop by treating the result as a constant (unlike `n = w.sum(); z = w /
n`, which genuinely reads `w`'s data and stays refused — see the
broadcast-scalar rule above). Any other call — a different free function,
a method call, or `float`/`int` wrapping a plain local or parameter
rather than a literal or a further admitted call — stays refused by name,
the same message an ordinary task call gets. `len(<base>[0])` additionally
requires `base` be rank 2 (gitea #186 review finding): a rank-1 base's
`x[0]` is a single element, not a row view, so it is refused by name here
too rather than falling through to the generic checker's own `len()
cannot take float` message.

**A scalar body-local may combine with a bare LITERAL too** (gitea #186,
DEC-TM-18), for `+ - * /` in either order — `m = 0.0 - s`, `2.0 * s`,
`s / 4.0`, `1.0 / s`, and so on. This is what lets section 1.4's own `m =
0.0 - s` (the loss's final negation) compile verbatim: before this, the
Binary classifier admitted "literal `OP` tensor" (a broadcast, above) and
"Ident `OP` Ident" (ordinary scalar arithmetic, when neither operand is a
Tensor) but had no arm for "literal `OP` scalar Ident" at all. The
admitted set and the adjoint code are the SAME as the pre-existing "two
bare Idents" scalar shape — a literal operand just has no name and so
contributes no adjoint of its own (the empty-name convention every
accumulator already treats as a no-op); `*`/`/` read the OTHER operand's
own VALUE for their contribution, so a literal reaches that expression
through the same slot the tensor<->scalar broadcast ops already use for
theirs, rather than a second mechanism.

Two names are refused for the emitted code's sake, since an item macro's
renamer is textual and would rename a call's callee along with the author's
binding: the body may not bind a parameter or local called `range` (the
reverse sweep emits `for ... in range(...)`), nor one called `len` when a
parameter has a run-time extent (that is what reads it). A fully literal
`@grad` emits no `len()`, so there the name is left alone.

Two properties worth knowing if you read the macro's own source
(`src/velo/lang/stdlib/autograd.velo`) rather than just using it: a
`Stmt`/`Expr` value has no single-owner constraint the way a
`velo_ast_node_t*` does, so the forward pass's statements are embedded
verbatim into the sibling with no clone needed; and the macro's own minted
names (the out-parameters, and every internal adjoint local) are checked
explicitly against the decorated task's names before being minted, rather
than relying on the ordinary macro-hygiene pass — an item macro's
introduced locals live in a whole fresh sibling task it constructs itself,
a posture that measured differently from a statement macro's splice-site
locals (`@elementwise`'s `ew_fo`/`ew_k` above).

The full design — the VJP mechanism, the DEC-TM-9 retirement ruling, and
the three-oracle evidence plan that proved the macro against the (now
deleted) C builtin before it was retired (parity, a central-difference
check, and a bit-for-bit cross-check — the one oracle no builtin ever
had) — is `docs/tensor-macro-design.md`.

