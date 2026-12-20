<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
#### What may cross the boundary

One rule and six kinds (gitea #350, `docs/export-structured-design.md`). The
rule is the one velo applies at every other boundary — **copy, never alias**:
an argument is borrowed for the call and deep-copied in, so the host may free
it the moment the call returns; a result is deep-copied **into an arena the
host owns**, so it outlives the next call and is released by one
`velo_export_arena_destroy`. The kinds, and the plain-C spelling each takes in
the generated header (`<stem>` is the source file's stem; an imported module's
type is `<stem>_<module>_<Type>`):

| velo type | C spelling in the header | passed as | returned as | None / fault value |
|---|---|---|---|---|
| `int`, `float`, `bool` | `int64_t`, `double`, `bool` (a `bool` STRUCT FIELD: `int64_t`, 0/1) | by value | by value | `0` on a fault |
| `str`, `bytes` | `velo_export_str_t { const char *bytes; int64_t len; }` | by value (`len` authoritative) | by value, NUL-terminated, in the arena | `{"", 0}` |
| enum `E` | `enum <stem>_E { <stem>_E_<MEMBER> = <value>, … }` | by value | by value | `0` |
| non-generic struct `S` | `struct <stem>_S { … }` — velo field names, mirror field types | `const struct <stem>_S *` | `struct <stem>_S *` into the arena | `NULL` |
| `List[T]` | `struct <stem>_List_<T> { <elem> *items; int64_t len; }` | by value (`len` authoritative) | by value, `items` in the arena | `{NULL, 0}` |
| sum `type X = A \| B` | `enum <stem>_X_tag { <stem>_X_NONE = 0, <stem>_X_A = 1, … }` + `struct <stem>_X { tag; union { … } as; }` | by value | by value, payloads in the arena | `{<stem>_X_NONE, {NULL}}` |

A function whose signature carries anything other than a scalar or an enum —
a `str`/`bytes`, a struct, a `List` or a sum, in a parameter or the return —
takes the arena, `velo_export_arena_t *`, as its **first** parameter; a
scalar-only or enum-only signature does not (`enum mathkit_Color
mathkit_paint(enum mathkit_Color c, velo_export_err_t *velo__eout);`), and a
scalar-only one keeps the exact text it had before any of this existed.
Every function takes a trailing `velo_export_err_t *` (below).
Everything else — `Dict`/`Set`, `Array`/`Tensor`, `Tuple`, a protocol, a
function value, a refinement type, a nested `List[List[T]]`, a generic or
`@extern` struct, a `@nocopy` struct or any struct, list or sum holding
one, an engine-owned handle — is refused at compile time by a
diagnostic naming the field path (the end of this section lists them). The
rest of this section walks the kinds in the order they shipped.

**Scalars, by value** — `int`, `float`, `bool`, and `None` as a return: the
`@extern` scalar whitelist, reused. That is not a coincidence of two similar
lists: both ask the same function (`velo_lang_extern_scalar_ctype`), so what the
checker believes about a signature and what the generated header spells cannot
drift. A scalar-only export has exactly the signature shown above.

**Strings, by reference** — `str` and `bytes` (gitea #350 S1, which closed
#200's open ownership question). Both cross as one plain-C mirror,
`velo_export_str_t { const char *bytes; int64_t len; }`, and a function whose
signature carries one takes **a result arena as its first parameter**:

```c
velo_export_str_t mathkit_shout(velo_export_arena_t *velo__out,
                                velo_export_str_t s, velo_export_err_t *velo__eout);
```

The ownership rule is the one velo applies at every other boundary — copy,
never alias:

- **Arguments are borrowed for the call and deep-copied in.** `len` is
  authoritative (no terminator needed; embedded NULs are preserved; `len` must
  be non-negative and `bytes` may be NULL only with `len == 0`). The body never sees your memory, so you may
  free it the moment the call returns.
- **Results are deep-copied into *your* arena**, NUL-terminated, and stay valid
  until you `velo_export_arena_reset` or `velo_export_arena_destroy` that
  arena — not merely until the next call. Several results accumulate in one arena, and
  nothing returned aliases library or argument memory.
- **On a fault the result is the zero value `{"", 0}`** (`bytes` is always
  dereferenceable) and nothing was left in your arena.
- A NULL arena, a malformed string, a call before `init`, or a **re-entrant**
  call (an `@extern` callback calling back into the library while a call is
  running) is `VELO_ERROR_INVALID_ARGUMENT` — a named fault, never undefined
  behaviour; a re-entrant `fini` returns without tearing anything down.

The idiom, in a host:

```c
velo_export_arena_t *arena = velo_export_arena_create();  /* one per lifetime */
velo_export_str_t r =
    mathkit_shout(arena, velo_export_str_from_cstr("hi"), &err);
if (err.code == VELO_SUCCESS) {           /* a by-ref call can always fault */
    printf("%s (%lld bytes)\n", r.bytes, (long long)r.len); /* hi! (3 bytes) */
}
velo_export_arena_destroy(arena);                 /* every result, one release */
```

The full contract — five rules, and the alternatives it rejected — is in
`velo/lang/cgexport.h` (**THE OWNERSHIP CONTRACT**), which every generated
header includes; the design is `docs/export-structured-design.md`, whose
"S*n* as shipped" sections record where each kind below deviated from the plan
and why. One arena is enough for a whole session: `velo_export_arena_reset`
releases every result at once and keeps the arena for the next batch, so a
host that calls in a loop — the compiler running a pass per declaration —
creates one arena, resets it per iteration, and destroys it at the end.

**Structs and enums** (gitea #350 S2). A **non-generic struct** crosses on the
same rules as a string, as a **pointer to a generated C mirror** of its
declaration — `struct <stem>_<Type>` in the header, with the velo field names
and plain-C field types (`int64_t` / `double`, `velo_export_str_t` for a `str`
or `bytes` field, `enum <stem>_<Type>` for an enum field, `struct <stem>_T *`
for a struct field, where **NULL is None**). An **enum** crosses by value as
its mirror `enum <stem>_<Type> { <stem>_<Type>_<MEMBER> = <value>, … }`. An
imported module's type is `<stem>_<module>_<Type>` (`passlib_ast_Binary`), so
no mangling joint reaches a host.

```c
/* A labelled point in a chain: `next` is None at the end, or loops back. */
struct mathkit_Point {
    int64_t x;
    int64_t y;
    velo_export_str_t label;
    enum mathkit_Color color;
    struct mathkit_Point *next; /* NULL = None */
};

struct mathkit_Point *mathkit_shift(velo_export_arena_t *velo__out,
                                    const struct mathkit_Point *p, int64_t dx,
                                    velo_export_err_t *velo__eout);
```

A struct argument is `const struct … *` (borrowed, deep-copied into the
library before the body runs — free yours as soon as the call returns; NULL is
None); a struct result is a plain `struct … *` into **your** arena (logically
`const`; a velo None returns as NULL; a fault returns NULL with nothing left in
the arena). The copy is **map-threaded both ways**: a struct reachable twice —
through two fields, or under two parameters of one call — is one object
inside, a cycle terminates, and the result keeps the body's sharing and cycles
(a ring comes back as a ring). The mirror is generated from the same
declaration as the unit's internal struct and the unit assigns every field
**by name** across the two, so a header that disagreed with its unit would not
compile. Build mirror values with **designated initialisers**: a field added to
the velo struct is appended to the mirror. A string field with `len < 0` or
`bytes == NULL && len != 0`, and an enum ordinal the declaration does not
have (as an argument or a field), are `VELO_ERROR_INVALID_ARGUMENT`. A `bool`
FIELD mirrors as `int64_t` (the unit's own representation of one) and is
normalised on the way in — any non-zero reads as `True`; a `bool` parameter or
return is `bool`. The struct copy is recursive — one C frame per level of
struct **nesting**, so a chain of structs some hundred thousand deep can
overflow the C stack (a recorded limit) — and its identity map is hashed, so a
crossing is linear in nodes.

**Lists** (gitea #350 S3). A `List[T]` crosses on the same rules, **by value**
as a plain array mirror — `struct <stem>_List_<T> { <elem> *items; int64_t
len; }`, one mirror per element kind, `{NULL, 0}` the empty list — as a
parameter, a return and a struct field, for every element kind a struct field
admits: `int`, `float`, `bool`, `str`, `bytes`, an enum, a non-generic struct.
The element type is the element's own mirror (`int64_t`, `double`, `bool`,
`velo_export_str_t`, `enum <stem>_E`, `struct <stem>_S *` — a struct element is
a **pointer**, NULL is None, and two slots naming one struct stay one struct
through the copy, as does a cycle from a list back to its owner).

```c
/* A velo List[Point]: `len` elements at `items`; {NULL, 0} is empty. */
struct mathkit_List_Point {
    struct mathkit_Point **items; /* an element that is NULL is None */
    int64_t len;
};

struct mathkit_List_Point mathkit_make_points(velo_export_arena_t *velo__out,
                                              int64_t n,
                                              velo_export_err_t *velo__eout);
int64_t mathkit_sum_x(velo_export_arena_t *velo__out,
                      struct mathkit_List_Point ps, velo_export_err_t *velo__eout);
```

On input `len` is authoritative and `items` may point at any memory (a stack
array, your own malloc, a result arena) — the elements are copied, never the
array; `len < 0`, or `items == NULL` with `len != 0`, is
`VELO_ERROR_INVALID_ARGUMENT` (as an argument, a field, or a string element's
own `{bytes, len}`), as is an enum ordinal outside the declaration in any slot.
On output `items` and everything it points to live in your arena; a fault
returns `{NULL, 0}` with nothing left in the arena. The list converters walk
the elements **iteratively**, so a list's length never costs C stack (a chain
nested *through* a list field still costs the recursive struct copy two frames
per level) — a 10⁵-element list of structs crosses in ~10 ms each way (~40 ms
under ASan). Two velo types whose mirrors would spell one C name (a `struct
List_int` beside a `List[int]`) are refused at emit time. A
list's own identity is not preserved (it is a by-value mirror; a list reachable
twice is two lists inside), and `List[str]` and `List[bytes]` are distinct C
types (`_List_str` / `_List_bytes`), as they are distinct velo types.

A **sum** `type X = A | B` crosses BY VALUE as a tagged union of pointers to
its variants' mirrors (gitea #350 S4, DEC-X-6):

```c
enum <stem>_X_tag { <stem>_X_NONE = 0, <stem>_X_A = 1, <stem>_X_B = 2 };
struct <stem>_X { enum <stem>_X_tag tag; union { struct <stem>_A *A;
                                                 struct <stem>_B *B; } as; };
```

`tag` is the variant's **1-based order in the declaration** (0 = None), so a
zero-initialised value is None and adding an unrelated struct to the program
cannot renumber a host's `switch`; a NULL `as.*` is None whatever the tag
says, and a tag outside the enum is `VELO_ERROR_INVALID_ARGUMENT`. A
`List[X]` is an array of the by-value mirror (`struct <stem>_List_X { struct
<stem>_X *items; int64_t len; }`), and a sum field is the mirror by value.
The payload struct is identity-mapped like any other, so sharing and cycles
through a sum cross intact. This is what makes the curated `ast` module's
`Expr`/`Stmt`/`TaskDecl` exportable — the target of the whole epic.

**Shape tables** (gitea #350 S5). Beside every struct and sum mirror the
header also declares a public, read-only description of it —
`extern const velo_export_shape_t <stem>_shape_<Type>` and
`extern const velo_export_sum_t <stem>_sum_<X>` — every number in it an
`offsetof`/`sizeof` on the mirror's own members. A host that is **`velo`
itself** reads them: the compiler's generic converter (`velo/lang/
exportvalue.h`, behind the `velo_astexport_reflect_*` / `_reify_*` wrappers
in `astvalue.h`) moves a VM `ast` value into a mirror and back without one
line of pass-specific C, which is how a compiler pass written in velo is
called on a declaration. Any other host may ignore them; they cost it nothing
but a few `const` objects. An `@export` task named `shape_<Type>` or
`sum_<X>` is refused, because the table would share its C name.

Everything else is refused with a diagnostic naming the parameter, **its type
and the reason** — `parameter 'xs' has type 'List[List[int]]', which cannot
cross the C boundary — a nested List (not yet)` — and, for a struct, the
**field path** to the offending field: `parameter 'l': Line.a.tags is
Set[str] — a Dict/Set (DEC-X-13)`; a refused field inside a list's element
marks the element step (`Bag.items[].tags`), and one inside a sum's variant
marks the variant (`Holder.v<Rect>.tags`). The reasons name the ruling that
keeps a kind out (`Dict`/`Set`, `Array`/`Tensor`, `Tuple`, a protocol, a
function value, a refinement type — DEC-X-13; a nested `List[List[T]]`, which
S3 spells no mirror for; a generic struct; an `@extern` struct; a `@nocopy`
struct, which a C host could hold once and pass twice, so two values would
share state only one may own — a struct, list element or sum variant that
holds one is refused through its field path; an engine-owned handle).

Other refusals, each named:

- a **generic** task — each instantiation is a separate C function, so "the
  exported function" names none of them;
- an **asynchronous** task (it spawns, awaits or parks) — it lowers to a task
  state machine a scheduler must drive, not to a plain C function;
- a **body-less** `@extern` / `@native` task — its implementation is already C,
  so a host calls it directly;
- a task reached through an **import** — `@export` works on the file being
  compiled;
- a task named `init` or `fini` — the generated header already declares that
  pair as the library's boot;
- a `*args` / `**kwargs` parameter — a C function has no such thing;
- a task with **no return annotation** — the header is the ABI, so an inferred
  return type would move the host's declaration whenever the body changed;
- a fallible `-> T ! E` return, which falls out of the whitelist rather than
  needing a rule: an error union is not a scalar. (A RUNTIME fault does cross —
  see below.)
- a program with a **`main`**, or with **no `@export` at all**.

A parameter's default value is a velo-side convenience only: a C caller always
passes every parameter.

#### Versioning — when an exported type grows

The header is regenerated with the unit, and what is promised is
**source-level** compatibility: host source written to the four rules below
keeps compiling when the velo side grows. Nothing promises a binary ABI
across velo versions (the posture `velo_module_manifest_t`'s version floor
already takes for modules).

- **Build mirror values with designated initialisers and read fields by
  name.** The mirror follows the velo declaration's field order, so a field
  appended at the END of a velo struct (the rule the curated `ast` module
  already keeps, #323 S3) lands at the end of the mirror and of its shape
  table, and a host doing that is unaffected; a positional initialiser
  breaks at compile time, which is the better of the two ways to find out.
  Inserting a field in the middle moves every later field — append.
- **Add a new sum variant at the END of `type X = …`.** The tag is the
  variant's 1-based position in that list (never the unit's internal index),
  so appending keeps every existing tag's number and a host `switch` keeps
  meaning what it meant — one without a `default:` gets `-Wswitch` for the
  new member, which is the prompt to handle it; inserting a variant
  renumbers every later tag. Reordering unrelated struct declarations in
  the program changes no tag value, name or layout — only the order the
  definitions appear in the header.
- **Removing or retyping a field breaks the host's compile loudly** (a
  missing field name, a mismatched type), never silently; that is the bar
  the curated `ast` module already sets for itself.
- **A host that is `velo` itself is kept honest by the freshness gate**
  (next): it always compiles against the header its own emitter would
  produce today.

#### Checking a library in beside its host

A host's build normally emits at build time (`velo_add_library()` above).
The one host that cannot is **`velo` itself** — a velo-written compiler pass
is linked into the binary that would have to emit it — so such a unit is
**checked in** as the pair `<x>.gen.c` + `<x>.gen.h` beside its `<x>.velo`,
emitted **from the unit's own directory with bare basenames**:

```sh
cd <dir> && velo --emit-lib --emit-lib-header <x>.gen.h <x>.velo > <x>.gen.c
```

The spelling of the source path is not cosmetic: a library unit's fault-site
table embeds the source argument exactly as passed, so a unit emitted with
an absolute path is one clone's artefact and reads as stale in every other —
the basename from `<dir>` is the one spelling every clone agrees on. The
pair is kept fresh by `tools/check_gen_fresh.sh`, which re-emits **both**
files the same way with the just-built `velo` and diffs each (a stale header
alone fails; `--fix` rewrites whichever half drifted). The header is spelled
`<x>.gen.h` rather than the emitter's default `<x>.h` because it is
checked-in generated text exactly as the unit is: clang-format honours
`.clang-format-ignore`, whose globs key on the `.gen` infix, and
`tools/verify.sh`'s and the pre-commit hook's format rungs act through
clang-format — a plain `<x>.h` matches no glob and would be reformatted by
the first ladder that touched it. The emitted unit `#include`s the header by
basename, so the name costs nothing. The mechanism, the gate's two-kinds
rule and the `--emit-module` precedent are in `docs/modules.md`'s "Where the
generated C comes from" section.

#### How a fault reaches the host

An exported call that faults — an index out of range, a zero divisor — must not
take the host process with it. Every exported function therefore takes a
trailing `velo_export_err_t *` out-parameter (`velo/lang/cgexport.h`):

```c
typedef struct velo_export_err {
    velo_error_code_t code;  /* VELO_SUCCESS, or the fault's code */
    const char *path;        /* source file of the fault site, or NULL */
    uint32_t line, col;      /* 1-based; line 0 = no position recorded */
} velo_export_err_t;
```

On return, `code == VELO_SUCCESS` means the call ran and the returned value is
its result. Anything else means it faulted: the return value is that type's zero
and carries no meaning, and `path`/`line`/`col` say where — the same fault-site
table `--emit-c` output reports a runtime error from. A fault the emitter could
not position comes back with `line == 0` rather than a made-up one.

The pointer **may be NULL**, for a call you have established cannot fault; a
fault is then indistinguishable from a zero result.

It is an **out-parameter and not an errno-style latch** because the fault seam
is per-call while its position lives in a thread-local slot: a global would make
two hosts on two threads share one report, and "was that code from *my* call?"
unanswerable.

#### The boot pair, and what it is not

`<stem>_init()` creates the arena and pools the generated code allocates from;
`<stem>_fini()` releases them. Both are **idempotent**, and an exported call
made outside an initialised window returns its zero value with
`VELO_ERROR_INVALID_ARGUMENT` rather than walking an uninitialised arena.

`init` does **not** create or touch a velo engine, so it is safe to call from a
host that already runs one. It does not need to: `@export` requires a task that
lowers to a plain C function, so the host's own thread runs the body — there is
no task header to queue and no tick loop to drive. Exporting an asynchronous
entry point wants the host to own an engine loop, and that is later work.

It is **not thread-safe**: one library context, one arena, one set of pools. One
host thread calls these at a time — and a **re-entrant** call, made while an
exported function of the same library is still running (a velo body can reach C
only through `@extern`, so that means a C callback calling back in), is refused
with `VELO_ERROR_INVALID_ARGUMENT` rather than left undefined: the library
context carries a busy flag.

#### The sibling packaging: `--emit-module`

`@export` + `--emit-lib` is **one** of two ways a velo file leaves the `velo`
binary, and they are told apart by what the host gets. `--emit-lib` gives it a
**C function it calls** — synchronous, over the extern-scalar whitelist plus
`str`/`bytes`, non-generic structs, enums, `List[T]` and sum types through a
caller-owned arena, on the host's own thread. `velo --emit-module` (EMB3) gives it a **task an engine
runs**: the same C `--emit-c` emits, plus a `VELO_MODULE` manifest whose one
factory mints the program's `main`, which the module loader that already exists
registers and `velo_module_make` spawns.

The two are refused together in one file — the export boot owns one arena and
one set of pools for the whole library, while every minted task creates its own
— so pick a mode. There is **no attribute** on the module side: the entry rule
does the work, the module's task is `main`, and its name is the file's stem, so
a module stays an ordinary runnable velo program. The surface, the refusals and
the CMake spellings are in `docs/modules.md`.

#### Scope

All three EMB slices have shipped — the `@export` surface above, the
`velo_add_library()` CMake function that spares a build the hand-rolled
commands, and `--emit-module` + `velo_add_module()`, which is what lets a
velo-written command join the existing C shell's command table. See
`docs/ai-language-design.md`'s EMB track, whose *EMB leftovers* section records
the naming decisions none of the three closed. One of the two has since
shipped — the symbol prefix, as `@abi` below; the generated PATHS are still
fixed, and are the next key on `@abi`'s own keyword surface rather than a new
attribute.

### `@abi[prefix="myns"]` — naming the unit's C symbols

Every C symbol the backend mints out of one of your declarations opens with a
prefix. By default that is `velo_user_`, which is fine for a program and a
problem for a *library* or *module* a host links beside other generated units:
the prefix is the same in all of them, so two units each declaring a top-level
`task helper(...)` both define `velo_user_helper`, and the link fails.

Write `@abi` above the module's docstring — it is a property of the whole
compiled unit, not of any one declaration, so that is the only position it takes:

```velo
@abi[prefix="myns"]
"""A unit whose emitted symbols live in their own C namespace."""

task helper(n: int) -> int:      # emits `myns_helper`
    """A name another unit is free to use too."""
    return n + 1
```

Everything the unit mints from your names moves together: tasks, structs
(`struct myns_Point`), enums, methods (`myns_Point___S___bump`), and the
per-type helpers the emitter generates around them. Three things do **not**
move, each because something outside the unit names it:

- the `<stem>_<task>` `@export` wrappers and their `<stem>_init` / `<stem>_fini`
  boot pair, and `--emit-module`'s `velo_module_<stem>` manifest — these are the
  source FILE's axis, already distinct per unit, and a C host calls them by name;
- the runtime's own `velo_*` / `velo_cg*` namespace, shared by every unit on
  purpose — which is why a prefix beginning `velo` (in any case) is refused;
- the entry pair `velo_user_main___I___task_t` / `velo_user_main___I___run`,
  which have internal linkage and a fixed shape the generated program's host
  driver constructs.

The value must be a C identifier fragment — non-empty, at most 32 bytes, a
LETTER first and letters / digits / `_` after — and may not contain `___`, the
compiler's own minting joint. The leading letter is a reservation rather than a
syntax rule: a prefix opening with `_` would mint `__helper` or `_Xhelper`,
which C gives to the implementation, the same way `velo` belongs to the
runtime. Those are checked when the program is *compiled*,
by either backend: the VM never emits a C name, but it refuses the same
programs, so a prefix mistake is not something you discover only at
`--emit-c`. Write it once per unit, and only in the module being compiled —
`@abi` in an imported module is an error rather than a silent no-op, because the
loader keeps a module's declarations and not the module, so the copy could never
have been read.

### Examples

`examples/` holds one runnable program per feature cluster the language
supports today. Each is pinned as a system test (`tests/system/run_tests.py`,
the `lang_example_*` cases), so a broken example or a silent language
regression fails the build.

| File | Feature | `main()` prints |
|---|---|---|
| `examples/arithmetic.velo` | precedence, parens, `%`, unary `-`, true (float) `/` | `38.5` |
| `examples/booleans.velo` | comparisons, `and`/`or`/`not`, short-circuit | `True` |
| `examples/lists.velo` | list literals, indexing, `len()`, `for`-in | `118` |
| `examples/dicts.velo` | `Dict[K,V]`: `{k:v}` literals, `d[k]` get/set, `len` | `19` |
| `examples/sets.velo` | `Set[T]`: `{e,…}` / `set()`, `add`, `in`, `len` | `14` |
| `examples/generator_tasks.velo` | `-> yields T` generators: yield, yield from, early return | `34` |
| `examples/fallible_generator.velo` | `-> yields T ! E`: lazy pulls, mid-stream failure, delegation, eager bind | `23` |
| `examples/derive_name.velo` | `@derive[name]`: str(enum) renders the member name | `10` |
| `examples/str_enum.velo` | `@derive[str]`: a str enum renders each member's declared text | `debug…3` |
| `examples/const_tables.velo` | const Set/Dict/List tables, multiline + trailing commas | `30` |
| `examples/match_strings.velo` | `match` on str: literals, or-patterns, guards | `14` |
| `examples/enums.velo` | `enum` named int constants, distinct type, `==` | `2` |
| `examples/flags_enum.velo` | `@flags` bit-set enums: `\|`/`&`/`^`, `in`, bounded `~`, `int()` | `37` |
| `examples/nested_generics.velo` | `List[Point]` / `List[List[int]]` / `Dict[str,List[int]]` | `42` |
| `examples/tuples.velo` | `Tuple[...]`: fixed-arity immutable product, iterate/index/len, struct position | `76` |
| `examples/extern_out.velo` | `Out[T]`: `@extern` parameters the C callee **writes through** (`strtol`'s `endptr`, `frexp`'s `exp`) | `273088` |
| `examples/sqlite3.velo` | the `sqlite3` **standard-library** module: an OPTIONAL system library through the `lib="sqlite3"` alias; prepare/bind/step/column | `3060` |
| `examples/range.velo` | `range()`: a lazy integer sequence (huge range, no memory) | `141` |
| `examples/comprehensions.velo` | list/set/dict comprehensions with a filter | `145` |
| `examples/pattern_matching.velo` | `match`/`case`: struct destructure, or-patterns, guards | `236` |
| `examples/generics.velo` | generic `struct Box[T]` / `Pair[K,V]` + generic `task f[T]` | `65` |
| `examples/const_generics.velo` | const generics: `task scale[N: int]`, mixed `rep[T, N: int]`, folded-value canonicalization | `12` `20` `3` `8` |
| `examples/matmul.velo` | symbolic dimensions: `matmul[M, K, N]` over `Tensor[F32, [M, K]]`, the shared `K` unified, every value parameter inferred from the argument shapes | `420` |
| `examples/print.velo` | `print(…)`: render scalars + collections + a struct to stdout | (prints) |
| `examples/default_args.velo` | optional parameters (default values) + keyword arguments | `54` |
| `examples/varargs.velo` | `*args` (extra positionals → list) + `**kwargs` (extra keywords → dict) | `96` |
| `examples/read_input.velo` | cooperative `stdin()` / `open` / `read` / `readline` / `lines` | (reads) |
| `examples/write_file.velo` | fallible `open` (`File ! IoError`, `!` + `match`), `print(x, file=f)`, read back | `3` |
| `examples/echo_server.velo` | FALLIBLE spawned server/client (`!` at the mint, awaited unions matched) | `32` |
| `examples/tcp_echo.velo` | fallible TCP `listen(port)`/`connect(host, port)` (match), echo over 127.0.0.1 | `24` |
| `examples/ws_echo.velo` | a WebSocket echo server (`serve_ready(..., ws=Echo())`, `http.WsHandler`) and a `ws_connect` client, self-contained | `1` |
| `examples/http_counter.velo` | a stateful `http.Resource` on its own task (`serve_resource`), `mount`ed at `/counter` beside a stateless route; the count persists across connections | `1` |
| `examples/closures.velo` | `lambda` + capture-by-value, higher-order `apply`, task-as-value | `42` |
| `examples/channels.velo` | `Chan[T]`: `send`/`recv` between tasks (VM) | `6` |
| `examples/copy_on_write.velo` | compound crosses a `spawn` boundary, copy-on-write (VM) | `7` |
| `examples/task_result.velo` | a spawned task returns a list (copied on escape) (VM) | `60` |
| `examples/mutable_lists.velo` | `xs[i]=v` / `+=` / negative index, `append`, aliasing | `171` |
| `examples/operators.velo` | `**`/`//`/`%`, bitwise, hex/binary/octal literals, bool-as-int | `1286` |
| `examples/string_methods.velo` | `upper`/`find`/`replace`/…, indexing `s[i]`, `ord`/`chr` | `95` |
| `examples/control_flow.velo` | `if`/`elif`/`else`, `while` | `120` |
| `examples/functions.velo` | definitions, calls, nested calls, recursion | `66` |
| `examples/concurrency.velo` | `spawn … inside Domain()` + join, `time.sleep` | `42` |
| `examples/dataflow.velo` | futures: `a = spawn …`, `x = await a` | `60` |
| `examples/select.velo` | `select:` over futures + `timeout` arm | `200` |
| `examples/types.velo` | static type checking; `int`→`float` widening | `18.3333` |
| `examples/structs.velo` | `struct` decl, `Point(3,4)`, field read/write | `21` |
| `examples/shapes.velo` | struct methods (`def`) + dynamic dispatch (polymorphism) | `37` |
| `examples/linked_list.velo` | recursive struct (`next: Node`, nullable), recursion | `60` |
| `examples/reflection.velo` | read a task's `.__name__`/`.__doc__`/`.__flags__` by code name | `31` |
| `examples/errors.velo` | errors as values: `error struct`, `!` propagation, `errdefer`, `match` | `106` |
| `examples/imports/imports.velo` (+ `geometry.velo`) | `from … import` across files | `45` |
| `examples/strings.velo` | strings + escapes, `+`/`==`/`len`, `str/int/float()`, f-strings | `12` |
| `examples/bytes_basics.velo` | the `bytes` type (gitea #356): `b"..."` literal, `+`/`len`, `encode()`/`decode()` with a `match` on the `ValueError` half, `hex()` | `42` |
| `examples/math.velo` | the `math` **standard-library** module (C's `math.h` via `@native`, a velo wrapper over it, and a `const`) + numeric builtins | `11` |
| `examples/random.velo` | the `random` **standard-library** module (SplitMix64 in pure velo — seedable, reproducible, FFI-free) | `40` |
| `examples/regex.velo` | the `regex` **standard-library** module (`search`/`fullmatch` bound to velo's own NFA engine via `@native` rows) | `21` |
| `examples/datetime.velo` | the `datetime` **standard-library** module (`fromtimestamp`/`isoformat`/`timestamp` — pure-velo UTC calendar; `now()` via the host clock) | `2002` |
| `examples/zlib.velo` | the `zlib` **standard-library** module (`compress`/`decompress` one-shots in gzip framing, a streamed `inflater()` fed 16 bytes at a time, `crc32`) | `21` |
| `examples/logging_basics.velo` | the `logging` **standard-library** module (gitea #1452): `basic_config`, `get_logger`, the level calls and an `is_enabled_for` guard; records on stderr | `10` |
| `examples/sort.velo` | the `sort` **standard-library** module (one generic stable `sorted[T]` over a `List[int]`/`List[str]`) | `42` |
| `examples/model_roundtrip.velo` | the `model` **standard-library** module (gitea #121): save a `Classifier` (its vocabulary a real `datasets.Vocab`, gitea #179) to a `.safetensors` file, load it back, compare every weight bit-exact | `0` |
| `examples/datasets_demo.velo` | the `datasets` **standard-library** module (gitea #122): read the vendored SMS sample, tokenize, fit a bag-of-words vocabulary, vectorize, encode labels, cut a seeded train/test split | `0` |
| `examples/classifier_train.velo` | text classifier, the TRAINING half (gitea #109, classifier epic C18): a `@grad`-differentiated logistic regression / one-hidden-layer MLP trained by full-batch gradient descent over the vendored SMS sample at its own run-time shape (gitea #173), exact transcript at a fixed seed (DEC-CLS-6) | `0` |
| `examples/classifier_serve.velo` | text classifier, the SERVING half (gitea #109, classifier epic C19): loads the model the training half wrote (`.safetensors`, or an old `.vtm`) and answers `POST /classify` over HTTPS (TLS terminated in-process, `tls.velo` over OpenSSL) with `{"label":...,"score":...}`; curl-able end to end on both backends (`lang_example_classifier_serve`) | `0` |
| `examples/bubblesort.velo` | in-place sort of a mutable list (`append`, `xs[i]=v`, swaps) | `93` |
| `examples/mandelbrot.velo` | tight `float` loops (the numeric kernel) | `174` |
| `examples/nqueens.velo` | backtracking recursion over a shared mutable board | `92` |
| `examples/binary_trees.velo` | recursion + heavy list allocation | `1023` |
| `examples/ack.velo` | Ackermann — deep recursion + growable VM stacks | `61` |

The last five double as **benchmarks**: `bench/bench_lang_eval` runs bubblesort,
mandelbrot, n-queens, binary-trees, and ackermann on the bytecode VM.

