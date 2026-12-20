<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Collections & String API Audit — velo vs Python

> **Backlog #29 item 2**, refreshed 2026-11-21 (through 0.1.4). The first
> version was a gap list written before the code (snapshot `b96d2c7`,
> 2026-07-18), and nearly all of it has shipped; this file now records what
> exists, what is deliberately absent, and the three decisions the original
> audit said gated everything. Read the names out of `docs/lang/naming.md`
> (the frozen census) and `velo --outline prelude`; the Python-name table is in
> `docs/lang/comparison.md`.

## The three findings, and how they were settled

1. **Free functions vs methods.** Settled for methods: the type-specific
   operations are methods resolved on the receiver's static type (`s.upper()`,
   `xs.append(v)`, `d.get(k)`, `s.add(x)`), and the free-call spelling of a
   method-only name is refused with a hint ("call it as `<recv>.x()`"). The
   free functions that remain are the ones Python also has as functions: `len`,
   `str`, `int`, `float`, `min`, `max`, `sum`, `sorted`, `enumerate`, `zip`,
   `reversed`, `any`, `all`, `divmod`, `abs`, `round`, `ord`, `chr`, `char`, `hash`.
2. **The missing operators.** All shipped: `in` / `not in` on str, bytes, List, Dict and Set,
   slicing `[a:b:c]` on `str` and `List` (negative steps included),
   `==`/`!=` on lists, dicts, sets and tuples, ordering `<` on lists and
   tuples, `+`/`*`/`+=`/`*=` on lists, `*` on `str`, `|`/`&`/`-`/`^` on sets and `|`/`|=`
   on dicts.
3. **A string is bytes.** Unchanged: `len` counts bytes, `s[i]` is a one-byte `str`,
   `s.chars()` yields the code points as `List[char]`, `char(n)` builds one,
   and the case and class methods (`upper`, `isalpha`, ...) are ASCII-only. The
   Unicode-aware methods wait on the utf8 module (backlog #43).

## Current surface

### `str`

| Group | Have |
|---|---|
| literals | `"…"`, `"""…"""`, raw `r"…"`, bytes `b"…"`, f-strings; a single-quoted `'a'` is a `char`; escapes `\n \t \r \\ \" \x \u` |
| conversions | `str(x)`, `int(s)`, `float(s)` (fallible), `int(s, base)`, `char(n)` |
| operators | `s[i]`, `s[a:b:c]`, `+`, `*` (either order), `in`, `==`, `<` and the other orderings, iteration, `len`, `%` formatting |
| search | `find rfind index rindex count startswith endswith` (tuple argument ok), `in` |
| edit | `replace(old, new[, n])`, `strip lstrip rstrip` (optional chars), `removeprefix removesuffix`, `upper lower title capitalize swapcase` |
| split / join | `split(sep[, n])`, `rsplit(sep[, n])`, `partition rpartition splitlines`, `sep.join(List[str])`, `chars()` |
| pad | `zfill ljust rjust center`, `format` |
| classes | `isalpha isdigit isalnum isspace islower isupper` |
| other | `encode` (to `bytes`) |

Not built: `split()` with no separator (a separator is required), `isdecimal`
`isnumeric` `isidentifier` `isascii` `istitle` `casefold` `expandtabs`
`translate` `maketrans`, `join` over a non-`str` list, f-string `!r`/`!s` and
the `,` `+` `%` specs (gitea #219).

### `List[T]`

| Group | Have |
|---|---|
| literals | `[a, b]`, `[]` (element type from the annotation), comprehensions with `if` and several `for` clauses |
| operators | `xs[i]` read/write (negative ok), `xs[a:b:c]` read, `xs[a:b:k] = ys` slice assignment, `del xs[i]`, `del xs[a:b:k]`, `+`, `*`, `+=`, `*=`, `==`, `<`, `in`, iteration, `len` |
| methods | `append extend insert pop pop(i) remove index count sort(key=, reverse=) reverse copy clear` |
| free functions | `sorted(xs, key=, reverse=)`, `reversed`, `enumerate`, `zip`, `min`, `max`, `sum`, `any`, `all` |

Not built: the `list(x)` constructor (use a comprehension), `map`/`filter`.

### `Dict[K, V]`

| Group | Have |
|---|---|
| literals | `{k: v}`, `{}` (types from the annotation), comprehensions |
| operators | `d[k]` (a missing key faults), `d[k] = v`, `in`, `del d[k]`, `==`, `\|`, `\|=`, iteration over keys or `for k, v in d`, `len` |
| methods | `get(k)` (returns `V \| None`), `get(k, default)`, `keys values` (as `List`), `items` (a `List[Tuple[K, V]]`), `pop(k[, default])`, `popitem`, `setdefault`, `update(d)`, `clear`, `copy` |
| keys | `int`/`str`/`bool`/`char`/enum, or a struct with `__eq__` and `__hash__` (the set-element rule, one shared predicate) |

Not built: `dict.fromkeys`, `update(k=v)`, the `dict(...)` constructor.

### `Set[T]`

| Group | Have |
|---|---|
| literals | `{e, …}`, `set()` and `{}` against a `Set` annotation, `set(xs)`, comprehensions |
| operators | `in`, `==`, `\|`, `&`, `-`, `^`, `\|=`, `&=`, iteration, `len` |
| methods | `add discard remove pop clear copy update union intersection difference symmetric_difference issubset issuperset isdisjoint` |

Not built: `<=` / `<` between sets (use `issubset`), `difference_update`,
`intersection_update`.

### `Tuple[T1, …, Tn]`

Index, `len`, `==`, `<`, destructuring (`a, b = t`, star, nested), spread into a
call (`f(*t)`), multiple return values. Not built: `in`, methods.

### Optionals

`T | None` over any of the above: `d.get(k)`, `==` and `in` over containers of
optionals, narrowing by `is None` / `is not None` (docs/optional-design.md).

## What each area still lacks, tagged by what unblocks it

- **[UTF8]** the Unicode-aware str methods (backlog #43).
- **[DECIDED NO]** truthiness (`if xs:`), `__call__`/`__bool__`/`__radd__`,
  inheritance, `try`/`except`: see `naming.md`, `dunder-census.md` and `error-model.md`.
- **[OPEN]** `list()`/`dict()` constructors, `map`/`filter`,
  `dict.fromkeys`, f-string `!r` and the remaining specs (gitea #219), the
  `collections`/`itertools`/`functools` stdlib (gitea #1208, #82, #420).
- **[VM-ONLY, native declines]** a tuple of tuples destructured in one
  assignment, `print(range(n))`, `print(None == None)`; `--emit-c --why-not-native` shows where.

## History

The 2026-07-18 version recommended an order: settle methods-vs-functions,
then `in`, then container `==`, then slicing, then the `[SHAPE]` methods, and
defer every `[UTF8]` method. That order was followed; the only item left from
it is the UTF-8 one above.
