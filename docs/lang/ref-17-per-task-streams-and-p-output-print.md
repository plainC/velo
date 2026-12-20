<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
**Output (`print`).** `print(…)` is a variadic builtin that writes its arguments
to stdout — space-separated, followed by a newline — and returns `None`. It
renders **any** value: scalars as their `str()` form (a bare string prints
unquoted; a float uses its shortest round-trip decimal, so `0.1 + 0.2`
prints as `0.30000000000000004`, and an integral float drops the `.0`, so
`1.0` prints as `1`), and compounds recursively, at any depth — `[1, 2, 3]`
for a list/tuple, `{"a": 1, "b": 2}` for a dict, `{10, 20}` (or `set()`) for
a set, `range(0, 5, 1)` for a range, and a struct through its `__str__` (or
the opaque `#<Name>` when it has none); a string or char nested
inside a compound prints as an **escaped, double-quoted velo literal** —
`"`, `\`, a newline, tab and carriage return as `\"`, `\\`, `\n`, `\t`,
`\r`, any other control byte (and DEL) as `\xHH`, the invisible code points
U+0080-U+00A0 (C1 controls, NBSP) as `\xHH` of the code point (gitea #681),
other UTF-8 text as is — so
`print(["a\"b", "x\ny"])` prints `["a\"b", "x\ny"]` (DEC-547-6 (b), gitea
#547 S5). Every escape it writes is a str-literal escape (`\xHH` since gitea
#662), so a printed nested string reads back as its own literal. A top-level string, a `__str__` result and an enum's string form
are the value's own text and are never escaped (`print("a\"b")` prints
`a"b`). Both backends produce the same output through ONE walker
(`velo/lang/render.h`). A whole line is written as
**one** atomic write (a `__str__` that faults mid-line writes nothing), so
`print`s from concurrent tasks never interleave mid-line — on one core, where
tasks are cooperative, and under `--cores N`, where placed children print
from their own threads: both backends render the line into a buffer and
write it with one `fwrite` (stdio's per-call lock makes it atomic; gitea
#447 S1n / #547 S3).
`tests/system/scripts/cores_pfor_print.velo` pins 3200 long lines from 64
placed children intact on both backends. A
cyclic value (a mutable struct/list that reaches itself) renders to a bounded
depth and then prints `...` rather than recursing forever. See
`examples/print.velo`.

**Seeing a line now (`flush=True`).** On a terminal stdout is line-buffered,
but on a pipe or a file it is block-buffered, on both backends: a server that
prints `listening on 8080` and then serves shows nothing to whoever reads its
output until the buffer fills or the program exits. `print(…, flush=True)`
hands the line to the operating system before `print` returns:

```python
print(f"listening on {port}", flush=True)   # a log reader sees it at once
print("warning:", msg, file=stderr())        # stderr is never buffered
```

`flush=` takes any `bool` (`flush=verbose` works) and goes after the values,
beside `sep=`, `end=` and `file=` in any order. Leave it off for bulk output: block buffering
is what keeps a print-heavy program fast. A `File` from `open` or `pipe` is
written through, so there `flush=True` changes nothing; it matters for the
stdout slot and for the `File` that `stdout()` answers.
`examples/http_stats.velo --serve` prints its port this way.

"Stdout" is the default rather than a hard-wired stream: `print` writes to the
task's stdout slot (*Per-task streams and pipes*), and a C host embedding a
velo task can point that slot at a `FILE *`
(`velo_lang_set_print_stream`, `velo/lang/print_stream.h`), which is how a
velo-written shell command's output reaches the dispatcher's `FILE *out` —
including the client/server shell, whose `out` is an in-memory buffer shipped
over a socket (`docs/modules.md`). Nothing changes for a program you run
yourself, and `print(x, file=f)` is never redirected: it names a destination the
program itself chose.

**Operators (Python-like).** Arithmetic `+ - * / % ** //` and bitwise
`& | ^ ~ << >>` at Python precedence (high→low: `**`, unary `- ~`, `* / // %`,
`+ -`, `<< >>`, `&`, `^`, `|`, comparisons, `not`, `and`, `or`). `**` is
right-associative (`2 ** 3 ** 2 == 2 ** 9`) and binds tighter than a leading
unary minus (`-2 ** 2 == -4`). `/` is always float (true division); `//` is
floor division and `%` is floor modulo — both take the **sign of the divisor**
like Python (`-7 // 2 == -4`, `-7 % 3 == 2`, `-7.5 % 2 == 0.5`); `%` is `float`
when either operand is. `int ** int` is integer power
(a negative exponent needs a float base: `2.0 ** -1`); `//`/`**` are `int` when
both operands are `int`, else `float`. The bitwise/shift operators and `~` are
integer-only (a float operand is a type error); shift amounts must be in
`[0, 63]`. Integers are 64-bit and wrap on overflow (no bignum).

**Names.** An identifier is `[A-Za-z_][A-Za-z0-9_]*`, with one restriction: it
may not contain **three** underscores in a row. `__str__`, `_private`,
`trailing__`, `a__b` are all names; `max___int` and `___stop` are not.
(`GENERIC_bar` *is* a name — see the table below for why that matters.)

`___` is the run the compiler reserves for the names it generates, and each
FAMILY of generated name gets its own joint built from it — so the families
cannot collide with each other either:

| Family | Joint | Example |
|---|---|---|
| a module's namespace | `___M___` | `math___M___floor` |
| a monomorphized generic | `___G___` | `max___G___int` |
| a name the compiler invents | `___I___` | `k___I___stop`, a parking task's run function `f___I___run` and task type `f___I___task_t`, a function type's copy worker `velo_cgclosure_copy_<signature>___I___rec`, a tuple shape's equality `velo_cgtup2_i64_str___I___eq`, a generator's state type `velo_gen_g___I___t`, a struct set's helper `velo_cgset_Point___I___add` |
| a rebound local's later allocation | `___R___` | `x___R___2` |
| a member of a type's scope | `___S___` | `Counter___S___bump` |

Reserving the run is what keeps all of them from colliding with yours — every
name the compiler mints holds `___`, and no name you can write does. Because
each joint is *built from* the reserved run rather than spelled beside it, one
reservation covers every family: there is no list of forbidden words to keep in
step. (Marking only the generic family as `___GENERIC_`, with a single trailing
underscore, would not work — `GENERIC_bar` is a name you can write, so module
`foo`'s task `GENERIC_bar` would collide with generic `foo` at type `bar`.)

Three rather than two, because `__` cannot be reserved: a dunder is `__str__`.
Reserving only the *interior* would seem to work and does not — a loop over the
wildcard `_` mints `_` + `__` + `stop`, and `___stop` reads as a leading run of
underscores rather than a joint, so it stays writable. A third underscore has no
such gap: no half can absorb it. It is also the *looser* rule — two underscores
remain yours anywhere, so dunders need no exception at all.

A name may also not begin with **`velo__`**. That is the generated program's own
namespace — `velo__t` is the task pointer, `velo__result` and `velo__header` are
its struct's members — and a velo local is emitted into C verbatim, so writing
one produced a program that ran on the VM and would not compile natively. Worse,
`velo__match0` names a temp in an INNER block, where a forged one shadows
silently and simply returns the wrong answer.

Both rules live in the LEXER, which is why the compiler keeps using these
spellings freely: a generated name is minted internally and never lexed. The
restriction is on what you can *write*, which is the only place a collision
could come from.

A type shape's own C name, an error union's `velo_cgeu_…` or a tuple's
`velo_cgtup…`, embeds your type names behind a length prefix (an error
union's ok half, written last, needs none) rather than a joint (`velo_cgtup2_15_s_velo_user_A_B_17_e_velo_user_C_i64`), so two shapes
cannot spell one name either.

**What these rules do NOT cover.** `___` covers the names the compiler
*suffixes* out of yours — a generic's clone, a generic struct's suffix, a loop's
temps. `velo__` covers the generated task's own names. Neither closes the
emitted C namespace in general, and it is worth knowing where it still leaks —
all of these compile-fail rather than answer wrongly, so they are divergences
between the backends rather than silent bugs, but they are real:

- the runtime's wider `velo_*` namespace — a local named `velo_cgstr` or
  `velo_arena_t` collides with a type the generated C uses;
- the C-keyword escape — velo `switch` emits `switch_`, so a local `switch_`
  collides with it;
- an `@extern[name="…"]` is a C symbol you supply as a STRING, so no naming
  rule touches it — that is the escape hatch working as intended, but it is the
  one place a name of yours reaches the emitted C entirely untouched.

Closing those means the C backend owning the whole namespace for user names
rather than emitting them verbatim, which is a larger change than a lexer rule
(see the backlog).

`--emit-lib`'s public names are readable rather than unforgeable: an enum
member is `<stem>_<E>_<M>`, a sum variant's tag `<stem>_<X>_<V>`, a shape
table `<stem>_shape_<S>`, an export `<stem>_<task>`. So enum `E` with member
`M_N` beside enum `E_M` with member `N`, or an `@export task E_M` beside enum
`E`'s member `M`, would spell one C name; `--emit-lib` refuses such a program,
naming both declarations, instead of writing C that does not compile.

**Number literals.** Hex, binary and octal are written with the usual prefixes —
`0xff`, `0b1010`, `0o17` — and are `int`. A float may use **scientific
notation**: `1.5e3`, `2E2`, `3e+2`, `1e-10`. An exponent makes the literal a
`float` even with no decimal point, as in Python, so `1e10` is a float and not
an int.

**Size literals** (gitea #22) are `int`s of bytes: `0B`, `512B`, `300KB`,
`4MB`, `2GB`, `1TB`, in powers of 1024 (`1KB` is 1024), upper case only, with
no space before the unit (`10 KB` is an int and a name). The unit sits on the
page and the value is an ordinary int in any expression: `const PAGE: int =
4KB`, `n * 1MB`, `Chan(1KB)`. (An enum member's value and a `--param` int
take a plain int literal, not a size.)
`0B1` stays a binary literal and `0x1B` a hex one. Because a size and a
duration are both ints, the checker refuses a size literal where a duration
goes, written directly in that position (`time.sleep(4KB)`, `with
Domain(300KB)`, a `select` timeout, a `timeout=` argument: `time.sleep(takes a
duration, got the size 4KB)`), and `|` directly between a duration literal and
a size literal (`50ms | 300KB` would be a bitwise OR).

**Range.** There is no bignum, so a literal with no value is a **compile error
at the literal** (the same on both backends), never a wrapped or infinite
result. A *decimal* `int` literal above `9223372036854775807` is rejected
(`integer literal 9223372036854775808 is out of range for int (64-bit)`); spell
INT64_MIN `-9223372036854775807 - 1` or `-0x8000000000000000`. A *prefixed*
`0x`/`0b`/`0o` literal is a **bit pattern**: it wraps within 64 bits
(`0xFFFFFFFFFFFFFFFF` is `-1`) and only one wider than 64 bits is an error. A
**duration** literal (`5ms`, `2s`, `7us`, `9ns`) is held as whole milliseconds
in an `int`, so it is rejected when its digits do not fit `int64` or when `s`
scaled by 1000 overflows (`9223372036854775s` is the largest seconds literal;
`ms`/`us`/`ns` accept any digit run that fits `int64`). A `us` or `ns` literal
rounds UP (`500us` is `1ms`), so a positive duration is never 0. A **float** literal that
overflows a double (`1e400`, `-1e400`) is rejected
(`float literal 1e400 is out of range for float (64-bit)`); one that underflows
(`1e-400`) is legal and rounds to `0.0` or a denormal, the same on both
backends. A size literal past `int64` is rejected (`size literal 10000000TB is
out of range for int (64-bit)`; `8191TB` fits). An enum member's value follows
the int rule, reported at its token.

One wrinkle worth knowing, because `e` is *also* the constant: the exponent's
digits are **not optional**. `1e-10` is one literal, but `1e` is two tokens —
the int `1` followed by the name `e` — which is a syntax error where a single
value was meant, exactly as it was before scientific notation existed. `2.0 * e`
is unaffected, and a hex literal's `e` stays a digit (`0x1e` is 30, not a float).

**Comparison chains.** Every comparison operator chains, as in Python:
`a OP1 b OP2 c` means `a OP1 b and b OP2 c`, with `b` evaluated **once**,
operands left to right, and the chain stops at the first false comparison (a
later operand is then not evaluated). The operators are `<`, `<=`, `>`, `>=`,
`==`, `!=`, `in`, `not in`, and `is` / `is not` with `None`, in any mix:
`0 <= i < n` is a bounds check, `1 < 2 == 2` is `True` (not `(1 < 2) == 2`),
`a == b == c` tests all three equal, and `lo < x in allowed` is
`lo < x and x in allowed`. Each comparison is checked exactly as if it were
written alone, so its two operands must suit it: strings, structs with
`__eq__` / `__lt__`, tuples and containers chain like numbers do, and
`2 in xs == True` is `2 in xs and xs == True`, a type error. The result is a
`bool`; a chain holds at most 15 comparisons. `x in range(...)` is the range
test above on its own and as a chain's LAST comparison, `0 < x in range(lo,
hi)` (or `not in`): `lo <= x < hi`, with `lo` and `hi` evaluated once, after
`x`, only when the comparisons before it hold, and a range tail takes two of
the 15 comparisons. In the middle of a chain, or with a step, it is refused
(write `lo <= x < hi`).

**bool is an int** (as in Python): `True`/`False` are `1`/`0` in arithmetic,
comparison, and bitwise ops (`True + True == 2`, `True == 1`, `abs(True) == 1`),
and `bool + int` is `int`. The exception, also Python's: `&`, `|` and `^` of
two bools give a **bool** (`True & False` is `False`, and `b &= c` keeps a
bool `b` a bool), while beside an int they give the int (`True & 3` is `1`);
where an int is wanted, write `int(a & b)`. `~True` is the int `-2`. A `bool` *annotation* — and every boolean
**context** (a condition, an `and`/`or`/`not` operand) — requires an actual
boolean value; see "No truthiness" below.

The rule covers arithmetic and the native builtins' argument slots, **not
assignment**: only `int` widens to `float`, so a `bool` is not assignable to a
`float` (nor to an `int`) parameter. `abs(True)` is fine because `abs` is a
native row, whose argument rule counts a bool as `0`/`1`. An imported
`sqrt(True)` is a type error, because `math` is velo code and its `x: float`
parameter obeys the ordinary assignability rule.

**No truthiness.** A boolean context — an `if`/`while` condition, a
comprehension filter, a match guard, a conditional expression's condition
(below), and every `and`/`or`/`not` operand — requires a **`bool`**; any
other type is a compile error whose message suggests the predicate the value
wants (`len(xs) > 0`, `s != ""`, `x != None`, `n != 0`). `and`/`or` are
short-circuit **boolean** operators returning `bool` (the RHS is skipped when
the LHS decides); `not` negates a bool. The old Python-style value-truthiness
(and the value-returning `x or default` idiom) was removed deliberately:
explicit predicates fit a fully statically typed language, one rule replaces
sixteen per-type rules on two backends, and a default is written out
(`mut v = port` / `if v == 0: v = 8080`).

**Conditional expressions** (gitea #177): `X if C else Y` is a value, unlike
the `if` *statement* — the shape a program like the classifier app's
`label: str = "spam" if score >= 0.5 else "ham"` needs — the fix here is a new
EXPRESSION grammar rule with static arm-joining (below), never a boxed
untyped `any` result. Grammar (Python's precedence):
`or_test ['if' or_test 'else' expr]`, i.e. it binds **looser**
than `or`/`and`/`not` (the condition and the `then` arm are themselves
already-reduced `or`-level expressions) and **tighter** than `lambda`
(`lambda n: n if n > 0 else -n` is one lambda whose body is the whole
conditional — a leading `lambda` is peeled off before this rule is ever
consulted). It is **right-associative**: `a if c1 else b if c2 else d` parses
as `a if c1 else (b if c2 else d)`, so a chain reads the way an `elif` chain
does. Three decisions, recorded as they were made (DEC-TERN-1..3):

- **DEC-TERN-1 (grammar).** The condition is a `bool` — no truthiness, the
  identical rule every other condition-taking form above uses. There is no
  separate "conditional expression" precedence tier reachable from inside a
  comprehension's filter or a `match` guard's own leading `if` — those still
  consume their `if` first (as a fixed keyword of their own grammar) and then
  parse an ordinary expression, which may itself contain a nested conditional
  expression in parens or as the guard's whole condition.
- **DEC-TERN-2 (the comprehension trap).** A comprehension's own
  `for <var> in <iterable> [if <filter>]` clause parses its **iterable**
  through a restricted grammar level (no bare conditional, no `lambda`) —
  Python's `test_nocond`/`or_test` — so that `[x for x in xs if p]`'s trailing
  `if p` is read as the comprehension's filter rather than swallowed into an
  attempted (and then incomplete, missing its `else`) conditional expression
  on `xs`. A comprehension's **element** has no such restriction: `[a if p
  else b for x in xs if q]` is the element being an ordinary conditional
  expression, unrelated to the trap.
- **DEC-TERN-3 (typing).** The two arms are joined with the same `type_join`
  primitive a return's fixpoint and a container literal's element inference
  already use: identical types stay, `int`/`float` widen to `float`, and
  anything else — including a bare `None` arm against a non-`None`-typed
  other arm — is a compile error naming both arms' types, never a box. A
  caller who wants "`T` or nothing" names a sum type that includes `None`
  explicitly, the same as everywhere else in this checker.
  **In an expected-type context** (gitea #672: an annotated local, a
  `return`, a call or `append` argument, a field, an element store) arms
  that do not join on their own are each checked against the expected type
  instead, and the conditional takes it when both fit: `s: Shape = Circle(n)
  if c else Square(n)`, `n: Shape = None if c else Circle(1)`. Arms that
  join keep the join, so no program typed before changes; an arm outside
  the expected type keeps the join's error.

Both backends lower it without boxing: the VM emits the same
condition/`JUMP_IF_FALSE`/then/`JUMP`/else jump shape the `if` *statement*
uses (reusing existing opcodes — no new one), and the C backend emits it as
C's own `?:` when the condition and both arms are already native (declining
by falling through the ordinary recursive native-expression gate otherwise —
notably, an arm containing an `await` or a bare call to an `async` task
always declines, since neither ever lowers through that recursive gate in
the first place; no separate async-awareness was added for this construct).

**f-strings** interpolate: `f"got {n + 1} items"` allows any expression in each
`{…}` hole, and `{{` / `}}` (or `\{` / `\}`) give literal braces. They are pure
syntactic sugar — the parser desugars `f"a{e}b"` to `("a" + str(e) + "b")`, so
holes are ordinary type-checked expressions and both backends share the lowering
(the desugar sub-lexes each hole into a sub-token-list owned by the program
node). A hole tracks its OWN nesting: `f"{ {1: 2} }"` finds the hole's real
closing `}` even though the dict literal inside it has one too, and a `:`
inside a nested `()`/`[]`/`{}` or a quoted string/char literal is never
mistaken for a format spec (below) — `ch == ':'` inside a hole is fine.

**Format specifiers** (gitea #64): a hole may carry a `{expr:spec}` form,
desugaring to `format(expr, "spec")` instead of a bare `str(expr)` — `spec` is
ordinary literal text, lifted verbatim into a new string argument. `format`
is also a plain callable builtin (`format(x, ".2f")` works outside an
f-string too), taking a value (`int`/`float`/`str`, or an enum, which
formats its text as `str(v)` does: `f"{Color.GREEN:>12}"` is
`" Color.GREEN"`) and a spec string and returning `str`. The spec grammar is a subset of Python's own `format_spec`
mini-language (`docs/lang/naming.md`'s R17):

```
[fill]align  align ∈ < > ^     (optional; a fill character may precede it)
0            zero-pad shortcut (sign-aware: '0's between sign and digits)
width        an unsigned integer
.prec        '.' + an unsigned integer (float decimal digits under `f`/`e`;
             SIGNIFICANT digits under `g`/no type char, matching `%g`; str
             truncation length; not allowed for an int type)
type         f (fixed float) | e (scientific float) | g (general float,
             %g-style) | d (decimal int) | x/X (hex int, lower/upper) |
             o (octal int) | b (binary int) | s (str)
```

Examples: `f"{3.14159:.2f}"` → `"3.14"`; `f"{42:>5}"` → `"   42"`;
`f"{7:5d}"` → `"    7"`; `format("hi", ">6")` → `"    hi"`;
`f"{255:x}"` → `"ff"`; `f"{255:08x}"` → `"000000ff"`; `f"{8:b}"` →
`"1000"`; `f"{1000000.0:.2e}"` → `"1.00e+06"`; `f"{42:05d}"` → `"00042"`.
Alignment defaults to right for a number and left for a string when `align`
is omitted; an `int` paired with a float type (`f`/`e`/`g`) coerces to
`float` (matching Python's own carve-out), but every other type-vs-value
mismatch (`d`/`x`/`X`/`o`/`b` on a non-int value — INCLUDING a float, so an
int-radix type never reads a float's bit pattern — a float type on a `str`,
an `s` type on a non-str) is a runtime error — `format` is typed `-> str`
with no error union, so a bad spec faults rather than returning a
recoverable value. **A LITERAL spec is checked at compile time** (gitea
#533, DEC-533-6): an f-string hole's `{x:spec}` and `format(x, "spec")`
with a string literal go through the same legality check the render runs,
against the value's static type, so `f"{n:+q}"` or `format(1.5, "d")` is a
compile error carrying the render's own message; only a spec computed at run
time can still fault. **A float with NO type char AND NO explicit `.prec`
renders exactly like `str(x)`: the SHORTEST decimal that round-trips to the
identical double** (gitea #124 — Python's `repr()` algorithm, not C's old
fixed-6-significant-digit `%g`), so `format(1.0/3.0, "")` is
`"0.3333333333333333"`, matching `str(1.0/3.0)` byte for byte, and
`format(0.0, "")` is still `"0"`, not `"0.0"`. **An EXPLICIT `.prec` with no
type char keeps `%g`'s old meaning (SIGNIFICANT digits), unchanged** —
`format(3.14159, ".3")` is `"3.14"` (3 SIGNIFICANT digits, matching CPython);
write an explicit `f` type for fixed-decimal rendering. **A non-finite
float is spelled `nan`, `inf` or `-inf`** under every type and precision, in
`str(x)`, `print`, an f-string hole and a container's rendering alike, on
every platform: a NaN's sign bit is dropped, as in Python (C's `printf`
spells it `-nan` on glibc and `-nan(ind)` on MSVC). A negative int-radix value renders as `-` + the
radix of its MAGNITUDE (`format(-26, "x")` is `"-1a"`), never the raw
two's-complement bit pattern a bare `%x` would print. **The `0` zero-pad
shortcut is Python's sign-aware zero padding** (gitea #533, DEC-533-8): the
`0`s go between a number's sign and its digits, so `format(-5, "05d")` is
`"-0005"` and `format(-1.5, "08.2f")` is `"-0001.50"` (before 0.1.2 they
were `"000-5"` and `"000-1.50"`). An explicit `0>` fill keeps the plain
right fill (`f"{-7:0>4d}"` is `"00-7"`), and on a str the shortcut is that
plain fill too (there is no sign). A leading `0` and an explicit
`[fill]align` cannot be combined (a clean error if both are written). **Self-documenting `{x=}`** desugars to the hole's
own source text (as written, including any whitespace before the `=`) plus
a literal `=` plus the rendered value: `f"{x=}"` is `"x=" + str(x)` and
`f"{x=:.2f}"` is `"x=" + format(x, ".2f")` — a pure parser-level capture,
no runtime primitive, so `x==y` / `x!=y` / `x<=y` / `x>=y` at the end of a
hole are never mistaken for it. **The result — including a plain `str`
value with no width/precision narrowing it — is capped at 4096 bytes**
(`VELO_LANG_FORMAT_MAX`); a width, precision, or `str` value beyond that is
a runtime error rather than an unbounded allocation, so adding a spec to an
otherwise-fine `f"{s}"` can turn `f"{s:}"` into a fault for a large enough
`s`. **Not yet built** (recorded, not silently missing): `!r`/`!s`
conversion flags (today a clean parse error — `f"{x!r}"` is rejected
rather than silently misparsed as `not r`), `sign`/`#`/`,`/`%`, and a
nested hole inside a spec (`f"{x:{w}}"` is a parse error, not `w`'s value
substituted in). See `docs/string-interpolation.md` for the full design and
slice ladder.

**`str.format()` and `%` over a LITERAL** (gitea #1271): `"{} is {:>5.1f}".format(name, x)` and
`"%s is %5.1f" % (name, x)` are accepted when the format is a plain `"..."` literal, and the
checker rewrites them into the f-string concatenation above (`"" + str(name) + " is " +
format(x, ">5.1f")`), so the holes are checked like any f-string hole and neither backend learns
a new construct. Braces take `{}` / `{N}` positional fields and `{:spec}` / `{N:spec}` (the spec
is the mini-language above); `%` takes `%s %d %i %u %f %x %X %o %e %g` and `%%` with the flags
`-` and `0`, a width and a `.precision` (`%s`: a width right-aligns, `-` left-aligns; `%f`/`%e`/`%g`
take a precision; `%d`/`%x`/`%o` take none). The right side of `%` is a tuple literal, a tuple-typed
name / field / constant-index read (one value per position), or one non-tuple value. Every field
must meet an argument and every argument a field. **Evaluation order**: the concatenation runs
left to right, so an argument used once, in field order, is evaluated once, in the written order;
with every argument pure (a name, literal, field or constant-index read), a repeated or reordered
`{1}{0}{1}` just reads it again, and an argument with side effects under any other shape is a
compile error (bind it to a name first; a reordered or repeated field reads only a name, literal or field of one, since an index read can fault). Python evaluates every argument and then renders; here each hole renders as the concatenation reaches it. So an argument that can run user code (a call other than `len`, a user operator) placed AFTER an argument whose value is not a scalar (a list, dict, struct, ... however it is spelled: a name, a call's result, a literal) is a compile error (`"{} {}".format(xs, xs.pop())`: bind the later argument to a name first), and so is an argument that can only fault (an index read, `/`) after one whose rendering can run a `__str__`. Scalar arguments, scalar arithmetic and comparisons, `len(x)`, and calls before every non-scalar argument stay accepted. The format text is read as written: an escape such as `\x7b` is not a brace, and `%d` of a float is refused (write `int(x)`). Everything else is a compile error with a hint: a
non-literal format (`fmt.format(x)`, `fmt % x`: use an f-string), a raw or triple-quoted literal,
named or attribute fields (`{name}`, `{0.x}`), `!r`/`!s`, a nested `{:{w}}`, `%(name)s`, the `+`,
space and `#` flags, `%c`/`%r`/`%a`, a `*` width, a precision on `%d`, a count mismatch, keyword or
`*` arguments, and `%` over a computed tuple (bind it to a name first).

**Slicing** `s[a:b]` returns a substring and `xs[a:b]` a new list, following
Python: either bound may be omitted (`s[a:]`, `s[:b]`, `s[:]`), a negative bound
counts from the end (`s[-3:]`), and everything **clamps** — an out-of-range or
reversed slice yields an empty result rather than faulting (unlike `s[i]`, which
faults out of range). A string is UTF-8 bytes, so slice offsets are byte offsets
(a slice can split a multi-byte codepoint, like `s[i]`). Only strings and lists
slice — a tuple/range/dict does not, and a slice is a read-only expression, not
an assignment target. **A third `:step` segment** (`s[a:b:c]`, gitea #65 slice
1) walks the range in strides of `c` instead of 1 — `xs[::2]` takes every other
element, and a **negative step reverses the walk** (`xs[::-1]` reverses the
whole list; Python's start/stop defaults flip too, so a bare `[::-1]` means
"from the last element down to the first"). A **literal** zero step
(`xs[::0]`) is a **compile error** ("a slice step may not be zero") — an
improvement on `range()`'s fault-only equivalent, since the compiler can see a
literal; a **dynamic** zero step (a variable that evaluates to 0 at run time)
is a **runtime fault**, matching `range()`'s own zero-step check. Both backends
share one bound-normalisation routine (`velo_lang_slice_bounds`, extended to
the step) plus a shared element-count helper (`velo_lang_slice_count`), so a
slice — stepped or not — is value-for-value identical on the VM and the
compiled C.

