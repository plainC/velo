<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
## Naming rules (FROZEN — docs/lang/naming.md)

The language's names follow eleven rules, decided and FROZEN 2026-08-18
(the naming epic; a change now needs "absolutely necessary"). The census,
the reasoning, each rule's enforcement and the closed inconsistencies live
in `docs/lang/naming.md`; the rules in brief:

- **Literals**: singleton values are CapWords — `True`, `False`, `None`
  (the lowercase bool spellings are tombstoned with a rename hint, in
  every position).
- **Types**: seven lowercase builtins (`int float bool char str bytes
  range`, `bytes` added by gitea #356, naming.md R65); every other type is
  CapWords — `List[T]`, `Dict[K, V]`, `Set[T]`, `Tuple[...]`, `Chan[T]`,
  `File`, `Socket`, and user types by convention (`Func` is a reserved
  name, not a type: spell the signature, `(int) -> int`). The lowercase
  container annotations are rename errors.
- **Callables and constants**: snake_case; borrowed names keep their
  borrowed spelling (`clz`, `sizeof`, `typeof`), velo-original names
  spell words out (`bit_reverse`).
- **Enum members**: ALL_CAPS. **Modules**: lowercase single words.
- **Attributes**: lowercase; predicates `is_`/`has_`; extractors plural
  iff they yield a list. **Kwargs/modes**: lowercase short words.
- **Setters/getters**: `set_<x>(v)` / bare `<x>()`.
- **Dunders**: Python's spellings only.
- **Keywords**: lowercase; `task` declares a top-level schedulable unit,
  `def` a member — deliberately two words.
- **I/O + concurrency stay free functions** (`open read write close send
  recv connect listen accept sock_*`); methods are for container/str/dict
  operations.

NEW surface must conform BEFORE it ships — the reviewer treats a naming
deviation as a Should-fix with `docs/lang/naming.md` as the citation.

## Lines and layout

Statements are line-oriented, Python-style: one statement per logical line,
blocks by indentation (4 spaces per level; tabs in indentation are an
error). A `#` comment runs to end of line.

**Implicit line joining.** Inside an unclosed `(`, `[`, or `{`, a line
break is *not* a statement boundary: the statement continues on the next
physical line, and the continuation line's leading whitespace is
insignificant (no indent rules apply until the brackets close). So a call
or a collection literal can span lines:

```python
kws: Set[str] = {"task", "async", "struct",
                 "protocol", "def"}
total: int = add3(
    len(kws),
    xs[2],
    d["b"])
```

Comments and blank lines are fine inside the brackets. This is Python's
rule minus backslash continuation (there is none); an unclosed bracket at
end of file is a parse error at the `EOF`.

**Trailing commas.** Every element list accepts one trailing comma before
its closing bracket — collection literals, call arguments, parameter
lists, match patterns, and type arguments alike — so a multiline literal
can end every line with a comma. Exactly one, immediately before the
closer: a bare `[,]`, doubled `[1,,2]`, or leading `[, 1]` comma is still
a parse error. (`(5,)` stays the one-element tuple, as in Python.)

**Nesting depth: at most 256 levels.** Expressions (a bracket, a paren, a
call argument, a unary `-`/`~`/`not`/`await`, the right side of `**`, a
conditional's arm, a lambda body), type annotations, match patterns and
statement blocks share one nesting counter, and a program that nests past
256 levels is a parse error (`nesting too deep: more than 256 levels`).
The enclosing block counts, so an expression inside a task body has 255
levels left. The checker and both backends walk the tree recursively; the
limit (`VELO_LANG_MAX_NESTING`, gitea #611) is what turns a generated
10,000-deep literal into a diagnostic rather than a C stack overflow. An
`elif` ladder nests its else-arms, so each `elif` counts one level too
(gitea #638; `nesting too deep: ... an if/elif ladder counts one level per
elif`, 253 arms at most). A run of postfix trailers (`x.a.a...`, `f()()...`,
`x[0][0]...`) counts the same way (gitea #638; `expression too deep: a run of
postfix trailers ...`). A flat operator chain (`a + b + c + ...`,
`x and y and ...`, and a run of up to 15 comparisons `a < b < c ...`) is NOT nesting and
does not count against the budget: the front end and the VM follow its spine
in a loop, so a chain may have up to **100,000 operators**
(`VELO_LANG_MAX_CHAIN`, gitea #637; it was counted on the 256-level budget by
gitea #624) before a parse error (`expression too deep: an operator chain
...`). The **native backend** still recurses, so a tree deeper than 512
nodes (a chain of about 500 terms) is declined (`--emit-c`: `cannot natively
compile this program`; `--why-not-native` names the rule) and the program runs
on the VM; name the parts (`a = ...; b = ...; a + b`) to keep a long chain
native. A chain of a struct's `__add__` (or another arithmetic dunder) is
limited to 256 operators, since each becomes a nested method call. The limit
bounds the tree, not the run: a 100,000-term `str` concatenation is accepted
but its running intermediates are quadratic in memory, as in a loop
`s = s + x`. An f-string's holes are grouped, so thousands of holes fit.

## The walrus `:=`

`(name := expr)` binds `name` to `expr` and is that value, as in Python:
`if (n := len(xs)) > 10:`, `while (line := readline(f)) != "":`,
`total = (a := f()) + a`. The binding is hoisted: it runs as an ordinary
assignment just before the statement (before every test of a `while`
condition), so it is only the same program when it is the FIRST thing the
statement evaluates. It is refused, with a message naming the part:

- after anything earlier in the statement that can run code or fault (a call,
  an index, an attribute read, a division, an operator on a struct, an
  f-string hole ...): `if g() > (n := f()):` runs `g` first in Python, so
  write the assignment on its own line;
- when the statement already read the name: `y = x + (x := 5)`;
- in a store's target when its value can run code or fault, and in a chained
  or destructuring store's targets when anything in the statement can:
  `xs[(n := f())] = g()` runs `g` first (a plain store's value runs before
  its target, so `xs[i] = (n := f())` is accepted);
- where the part may not run at all: the right of `and` / `or`, a
  conditional's `then` / `else` arms, a lambda body, a comprehension, the
  third operand on of a comparison chain, an `elif` condition, a `case`
  guard, an f-string hole, and a default value;
- in a `while` that has an `else:`.

`if x := e:` needs no parentheses; the target is a plain name, an ordinary
local. The walrus is not an expression kind of its own: the restriction above
is the language, the same on both backends.

## Loop `else:`

A `for` or `while` loop may be followed by an `else:` block, as in Python: it
runs when the loop ends without a `break` of its own (the iterable ran out, or
the condition went false). A `break` of a nested loop, a labeled `break` out of
the loop, a `return` and a fault skip it as they skip the rest of the loop.

```python
mut found = -1
for i in range(len(xs)):
    if xs[i] == k:
        found = i
        break
else:
    print("no match")
```

It is a rewrite, so definite assignment does not see through it: a name set
only inside the loop and the `else:` is not "assigned on every path"; give it
a value first. A `coop for` or `parallel for` takes no `else:`. A loop with
an `else:` that holds a `yield` (a generator) runs on the VM only.

## Labeled loops: `for … as name` / `break name` / `continue name`

A `for` or `while` loop may carry a **label** through an `as` clause, and
`break`/`continue` may then name an *enclosing* loop instead of the
innermost one:

```python
for row in grid as outer:
    for cell in row:
        if cell == target:
            break outer          # leave BOTH loops
        if cell == skip:
            continue outer       # next row, abandoning this cell's row
        visit(cell)
```

The clause sits after the iterable/condition (and after an optional `coop`
marker), before the colon: `for x in xs as name:`, `while cond as name:`.
A bare label follows `break`/`continue` — `break outer` — exactly as
`d.cancel()` names a `with Domain() as d`. A label is **not a value and mints
no binding**: it is a compile-time-only scope name in the ordinary
identifier namespace, the same second sense of `as` that a Domain's name
already uses. See `docs/lang/naming.md` R15.

**Semantics.**

- `break name` exits the named loop and every loop nested inside it, running
  each intervening loop's defers on the way out (innermost first), then the
  named loop's own defers.
- `continue name` skips to the named loop's next iteration. The intervening
  levels are left *break-shaped* (their defers run, they are exited), and
  only the **named** loop continues — a `continue outer` from two levels deep
  ends the inner loops and re-tests `outer`, it does not resume them.
- A **duplicate label among enclosing loops** is a compile error, not
  shadowing: a label with two live meanings in one lexical reach is
  ambiguous (DEC-63-6). Reusing a label in a *sibling* (non-nested) loop is
  fine.
- An unlabeled `break`/`continue`, and a label naming the directly-enclosing
  loop, behave identically to plain Python loops.

**Backends.** Both the VM and the native C backend lower labeled
break/continue, including across nested `with Domain()` joins (the join runs
as the level is unwound). Two shapes decline to native and run VM-only: a
break/continue that **crosses a `coop` loop's boundary**, and a label whose
target is a **generator** loop; the program still runs, just interpreted.
Inside a task that awaits (or a `coop` loop), a labelled jump out of an
inner loop that does not itself wait makes that inner loop lower the
resumable way too (gitea #394); two such inner loops still decline — a `for`
whose iterable has no resumable form (a lazy generator, a list literal or
comprehension), and a loop inside a generator body that the jump leaves for
the yield-bearing loop around it.

## Self tail calls run as a loop

A task whose `return` hands back the result of calling itself, unchanged,
does not grow the call stack: the front end rewrites that call into a loop
before either backend sees the task (gitea #1206). Accumulator walks and
loops written as recursion run at any depth, natively and on the VM:

```velo
task sum_to(n: int, acc: int) -> int:
    """1 + 2 + ... + n, at any n."""
    if n == 0:
        return acc
    return sum_to(n - 1, acc + n)     # a tail call: runs as a loop
```

The task's body becomes `while True:`, and `return sum_to(a, b)` becomes
"evaluate every argument, in the order written as any call does, then rebind
every parameter, then go round again", so `swap(b, a)` reads both before
rebinding either. A keyword argument binds by name and an omitted parameter
takes its default, as in any call. `--facts` lists the rewritten calls
(`rewrites: self tail call at 7:12 run as a loop`), and `--uses` still counts
each as a call.

A call is a tail call only when nothing of this task runs after it:

- the `return`'s value is the bare call (`return f(n - 1) + 1` is not);
- it is reached through `if`/`elif`/`else`, `match` arms and ordinary loop
  bodies, never from inside a `with` (a Domain joins, a file closes, a
  transaction commits after the call), a `select` arm, a `coop` or `parallel`
  loop;
- the call omits no parameter whose default names anything (a default
  resolves in the declaration's scope, and copied into the body a local
  could shadow the name);
- the task has no `defer`/`errdefer` (they would run once per round, in the
  wrong order), no lambda (a capture of a parameter would see the rebound
  value) and no `@` form in its body (it expands later, into anything), is
  not `async`, generic, a generator or the entry, and has no `mut`, `*args`
  or `**kwargs` parameter.

Anything else stays an ordinary call. Struct methods and mutual recursion are
not rewritten yet.

A `str` or `bytes` parameter lives in a local while the loop runs, so a
loop that only appends to it (`return f(n - 1, acc + x)`) builds it in place
instead of keeping a copy per round; diagnostics and the debugger still name
it as the parameter.

What changes is only what recursion depth costs: a fault inside the loop is
reported at the same statement, but the debugger's `backtrace` shows one frame
for the task instead of one per level, and a self call that never ends
(`return loop()`) loops instead of faulting at the VM's call-depth limit.

### Recursion over a slice reads by offset

The list-walk style `f(xs[1:])` copies the rest of the list (or `str`) on
every call. When the task only READS that parameter, the front end gives the
task's body an offset instead (gitea #1210): `len(xs)` reads as the length
from the offset, `xs[k]` as the element `k` past it, and `f(xs[k:], ...)`
moves the offset on by `k` (never past the end, as a slice never is). Nothing
is copied, and a self tail call of the result then runs as a loop like any
other, so `total(xs[1:], acc + xs[0])` walks a million elements in one frame:

```velo
task total(xs: List[int], acc: int) -> int:
    """The sum of xs, plus acc."""
    if len(xs) == 0:
        return acc
    return total(xs[1:], acc + xs[0])
```

The answers and the faults are the slice's: `xs[1]` past the end of the
suffix faults with the same message at the same statement. It applies to one
`List[T]` (not `shared`) or `str` parameter whose every use is `len(xs)`,
`xs[k]` or `xs[k:]` with `k` a non-negative int literal of at most nine
digits, the slice passed back to the same parameter of a self call, or `xs`
itself passed there. Anything else (`xs[-1]`, `xs[i]`, `xs[a:b]`,
`for x in xs`, returning or storing `xs`) leaves the task as written, as
does a self call that does not bind (the checker then reports it as
written). The same task conditions apply as for a self tail call, except
that a `defer`, or a lambda that does not use the parameter, is fine
here; a program with a `len` of its own is left alone. `--facts` says
`recursion over a slice of xs reads it by offset`.

The rewrite reads the caller's list itself where the slice read a copy, so
it also refuses every way that list could change, or be read, after a slice
was made: a use of `xs` inside a `lambda` (the closure could outlive the
call), and, for a `List`, any parameter whose type can hold a `mutates`
function value (directly, in a container, or in a struct or sum field; a
protocol counts), since such a callback can write through the caller's `mut`
binding between rounds. A `mut` parameter already leaves the task alone, and
another task never holds the caller's plain list mutably (a `spawn`
argument and a channel `send` copy it).

### A `str` built after the self call is carried as a prefix

`return p + f(x)` is not a tail call: the concatenation runs after `f`
returns. In a task returning `str`, the front end carries the prefix built
so far instead (gitea #1211), so the call becomes a tail call and runs as a
loop that appends to the prefix: `return str(n % 10) + digits(n // 10)`
builds the same string at any depth, in memory linear in its length. The
prefix `p` is still evaluated before the call's arguments, and a fault in it
is reported at the same statement.

It applies when every self call of the task is either the whole value of a
`return` or the right operand of a `+` that is the whole value of one, and
when every such prefix and every other returned value is plainly a `str`
before any type is known: a string or f-string literal, `str(...)` (when
the program declares no `str` of its own), a call of a task of the same
module declared `-> str`, a `str` parameter or an element of a `List[str]`
parameter the body never rebinds otherwise, a local whose every binding is
one of these (or annotated `str`), and `+`, slices, indexing and
`x if c else y` over them. Anything
else is left as written: a struct prefix with its own `__add__` keeps its
`+`, and a mistyped value is reported as the return it is. Only `str`
qualifies: string concatenation cannot fault, while regrouping an integer
`+` or `*` would overflow at a different partial sum (or not at all), and a
`List` has no `+`. A suffix, `return f(x) + s`, is left as written, since
`s` would then run before the call. A self call inside a `with`, `select`,
`defer` or lambda leaves the task alone; otherwise the task conditions are
the slice rewrite's. `--facts`
says `the str built after the self call is carried as a prefix`.

