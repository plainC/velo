<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Naming census: the inventories, the convention and the inconsistencies

Moved verbatim out of [naming.md](naming.md), which keeps the ruleset, the rename slices and the rulings and stays the NORMATIVE document. The census was taken on 2026-08-18 from the tables named at the top of naming.md.

## Inventories

**Keywords — 45 live + 4 tombstones.** Live: `and as async await break
cancel case const continue def defer del elif else enum errdefer error fail
False for from if import in inside lambda match None not or pass protocol
return select sleep spawn struct task timeout True type while with yield
yields`
(True/False CapWords since N1 — see R1; the old spellings are now
tombstoned kinds, joining I11's four). TOMBSTONED — still lexed so the parser can say what replaced
them (parser.c:2832–2850, "errors are values"): `try except finally
raise`. Dead keywords occupying the reserved namespace is itself a frozen
decision: they stay, for the diagnostic's sake (I11). `not in` is a
two-word operator; compound spellings ride the two keywords.

**Soft/contextual keywords and conventions (no lexer row).** `Domain`
(CapWords statement-form name), `mut` (Rust-heritage lowercase, 1037
corpus uses), `priority` (spawn clause), `is` (only before `None`: sugar for `==`/`!=`), `coop` (parser lexeme match),
`readable` (select arm, gitea #461 / R85), `parks` / `mutates` (function
type effects, R101), `shared` (the type qualifier, R104), plus the conventions `self`
(the receiver) and `main` (the entry task, keyed on by the checker and
codegen).

**Reserved builtin type names (24, verbatim from is_builtin_type_name).**
`int float bool char None str any range File Socket Func list List dict
Dict set Set tuple Tuple Chan Out Emit Array Tensor`. `Array` (gitea #49 T3)
and `Tensor` (T4) are the two most recent, and they name ONE type: `Tensor` is
CapWords per R2, and `Array[F32, 8]` is its rank-1 spelling, so a rank-1
diagnostic prints `Array` and a higher-rank one prints `Tensor`. Its SEVEN
METHOD names — `reshape transpose slice` (the zero-copy views, T4),
`matmul relu sum` (the compute kernels, T5) and `matmul_accel` (the delegated
matmul, T6-3) — are namespaced by the receiver's type,
reserving nothing in global scope (which is why they are methods and not free
functions, and why there is no `tensor` stdlib MODULE: a module would need
`@native` rows, and `@native` refuses a generic decl, has a scalar-only
arg/ret vocabulary and emits a call with neither the arena a kernel allocates
from nor the error word it faults through). The first six are R3 borrowed
spellings from the numpy/PyTorch vocabulary. `sum` is the one worth
flagging — it is a name a program genuinely wants — and
`tensor_kernel_names_free` pins a program that uses all seven as a struct
field, a top-level task and a local beside a real tensor.

**`matmul_accel`, recorded 2026-09-04 (T6-3, DEC-T6-2(b)).** The seventh and
the first tensor method that is NOT a borrowed spelling — numpy and torch have
no name for this, because they have no bit-exactness contract to opt out of.
It is an ordinary R3 coined name, snake_case, and the qualifier goes after the
noun exactly as `array_nan_count` and `targets_count` put the datum after the
family: `matmul_accel` reads as "matmul, the accelerated one", so the two rows
sort together and a reader meeting one has met the other. **`matmul_accel`,
not the design sketch's `matmul_fast`**, and the reason is that `fast` is the
one property the name cannot promise: T6-4 exists precisely to measure whether
delegation buys anything at velo-sized problems, and the design says T6-3 may
be REVERTED if it does not — a name that its own follow-on measurement can
falsify is the wrong name. `accel` states the MECHANISM (this call may go
through the delegation seam) which is true either way, and it is already this
subsystem's single word everywhere else it appears: `tensoraccel.c`,
`tensoraccel.h`, `velo_tensor_accel_binop`, `velo_tensor_accel_matmul`,
`velo_tensor_accel_arm_name`, the `VELO_TENSOR_ACCEL` build option and the
`VELO_TENSOR_ACCEL_TEST_HOOK` macro. `matmul_approx` was considered and
rejected as the opposite error: with no delegate compiled in the answer is
`matmul`'s EXACTLY, and with one it is a different valid summation order
rather than an approximation. DEC-T6-2(b)'s other candidate — an `accel`
MODULE — is ruled out by this paragraph's own `@native` argument, unchanged. Notes: the FOUR lowercase container
names remain RESERVED (a user struct named `list` is still rejected) but
are no longer legal annotations since N2 — CapWords-only, with a rename
hint;
`Emit` (GI 7a) follows `Out`'s reserved-only pattern below — legal only
as an `@extern` PARAMETER type (a callback slot, docs/gi-binder.md);
anywhere else it errors by name. Reserving it does cost a user struct
the name, which is why the position rule keeps the diagnostic sharp.
`Out` is likewise RESERVED-ONLY outside one position: `Out[T]` is legal
solely as an `@extern` parameter annotation (the callee writes through
it), and anywhere else it errors with that rule rather than "unknown
type";
`any` is RESERVED-ONLY, not a type (`x: any` errors "unknown type" — the
no-boxing invariant's tombstone, never to be revived as `Any`); `Func`
is RESERVED-ONLY on the same precedent since gitea #621 (DEC-567-5): the
opaque function type carried no signature and every call through it was
refused, so `x: Func` now errors "`Func` is reserved, not a type: name the
function's signature, e.g. `(int) -> int`"; `range`
is accepted as an annotation (probed).

**Ambient builtin error structs.** `IoError`, `ValueError`,
`RefineError` and `TimeoutError` (R204) are synthesized on demand and their names are RESERVED (a
user struct of any of them is rejected — the set is `g_ambient_errors` in
typecheck.c). Reserved ON USE: a program that touches neither the fallible
builtins nor a refinement's `.of` may still spell any of them. Their FIELD names are user-visible surface too: `path`,
`code`, `text`, `name`, `waited` (spelled in `case IoError(path, code)`
patterns; `TimeoutError(waited)` alone has no `code`, R204).
Same reservation property as the type-name list; frozen with it.

**Type-scoped constructors.** `of` — `<Refine>.of(v)`, the refinement
constructor (gitea #44), returning `<Refine> ! RefineError`. The one
member a type name carries in expression position besides an enum's
members, and the first name in this namespace: a refinement type has no
other, and `Pos.anything` is an error naming `of`. Lowercase, like every
callable that is not a type.

`of` is also an enum's: `<Enum>.of(n)` (gitea #945) builds the enum value from
an `int`, the inverse of `int(v)`. Same name, same shape (a type-scoped
constructor, fallible as `<Enum> ! ValueError` for every enum, `@flags`
included: it fails when n is not a union of members (a bit no member holds, a
bit held only inside a larger member, or a negative n), never truncates, and the
caller masks first); an enum member or method named `of` wins. Rejected:
`Enum(n)` (a type name called is a struct constructor, which cannot fail; a
plain enum has no infallible reading), a second, truncating name for `@flags`,
`Enum.from_int` (a second spelling of the one constructor name this namespace
has), `int` overloaded to return the enum (the result type would depend on the
target annotation).

`all` is the second type-scoped name, a `@flags` enum's only: `<Enum>.all()`
(R102) is the value with every member set, not a constructor from data, and
infallible. An enum member or method named `all` wins, as with `of`.

`name` and `value` are an enum VALUE's two attributes (user ruling
2026-11-21, DEC-1277-E2): `v.name` is the member's identifier as a `str`,
`v.value` its value (an `int`, a str enum's declared `str`); Python's spellings,
read-only. An enum member or method named `name` or `value` wins, as with `of`.

**Attributes (`g_attrs`, 30 rows).** Decorators (13): `deprecated derive
unique flags priority grad align edges extern native export property
staticmethod` (`property` and `staticmethod`, Python's names, on a struct
method: user rulings 2026-11-21, DEC-1277-C1 and C2; `classmethod` is NOT
taken, C2). Actions (17):
`compile_error compile_warning compile_note compile_assert typeof typename
has_field has_method field_type field fields is_function has_signature
parameter_types return_type sizeof param` (`param`: R126). The statement forms
`@if/@elif/@else/@for` ride the grammar (VELO_TOK_AT + the ordinary
keyword tokens), not the table.

**Attribute kwargs (the key arrays in meta.c).** `extern_keys = {header,
name, lib, module, runtime}`, `extern_bool_keys = {coroutine, borrows}`,
`extern_int_keys = {ticks}` (the language's first INT-valued kwarg kind,
gitea #33 / S5 — shipped conforming, the reason this epic ran first),
`native_keys = {module, name}`.

**Attribute argument vocabularies.** `@extern[runtime=...]`:
`complex noreturn` (R6 lowercase short words; `noreturn` keeps its
borrowed C spelling per R3). `@derive[...]`: `str eq hash iter` +
walk modifiers `tree graph dfs bfs preorder postorder`. `@priority[BAND]`:
`CRITICAL URGENT HIGH UTILITY NORMAL LOW BACKGROUND DEFERRED` — a
DELIBERATE duplicate of the `TaskPriority` member vocabulary (recorded at
meta.c ~1038: a decorator must not require an import); one vocabulary,
two access paths, frozen as such (I12).

**`@grad` (gitea #49 T7-1, joining the inventory at this slice) is
R5-conformant** — lowercase, borrowed ML vocabulary, argless like
`@export`. Its synthesized sibling is a SEPARATE naming decision from the
`___I___`-mangled family every other synthesis in this file uses
(`@derive`'s methods, the refinement `.of` constructor): `<task>_grad` is
PLAIN, because — unlike those internal-only names — it is the whole point
that a training loop calls it directly (docs/tensor-design.md's T7 "surface"
section). A plain synthesized name collides with an ordinary declaration
exactly as a hand-written one would, rather than being mangled out of the
way; typecheck.c's `grad_build_sibling` (now retired, gitea #50 TM-S7,
DEC-TM-9 — the SAME collision is reported by the general item-macro
sibling-name check, `macro_item_find_decl_named`) reported that collision
instead of silently avoiding it. The gradient out-parameter this sibling
gains (`<tparam>_grad`) is plain for the same reason — real, callable-facing
surface, not internal machinery — and checked for the same collision.

**gitea #50 TM-S7 (DEC-TM-9), SHIPPED: `@grad` NAMES THE MACRO NOW, NOT THE
C BUILTIN.** The R5 analysis above (lowercase, argless, borrowed ML
vocabulary) and the plain-sibling-name analysis both still hold to the
letter — nothing about the SURFACE changed, only the IMPLEMENTATION behind
it (`stdlib/autograd.velo`'s `grad` task, a `@macro`, took over the name
the C `g_attrs` row held since T7-1; the row is deleted). A caller now
writes `from autograd import grad` before `@grad` — the one visible surface
change, since a builtin needed no import and a macro always does. R30's
entry (below) is this same rename's own naming record.

**Docstring directives (a SECOND `@` namespace, parsed from docstrings —
compiler.c ~4095).** `@author @license @homepage @deprecated @tag @io`,
with `@io`'s mode vocabulary `read write readwrite`. COLLISION:
`@deprecated` exists in BOTH namespaces with different syntax
(`@deprecated["msg"]` decorator vs an `@deprecated <msg>` docstring line)
— frozen as-is, documented here (I13).

**Global builtin callables (the checker's callee set + module-less
g_natives).** Free functions/constructors: `print len range lines int
float str char ord chr abs min max round hash id open read readline
write close send recv connect listen listen_shared subprocess_socket accept sock_send sock_recv
sock_read sock_write set_priority stdin stdout stderr set_stdin set_stdout
set_stderr pipe pipe_writer fault` + the container constructors through their
type names. `bool` is a type name only: `bool(x)` is an unknown function,
since the language has no truthiness (write the test: `x != 0`,
`len(xs) > 0`). `id(x)` takes a struct value only (not an opaque `@extern`
struct); a scalar, str, container, tuple or `None` is refused.
METHOD-ONLY names (the free-call form is rejected with a "call it
as `<recv>.x()`" hint — typecheck.c ~5479): `add append chars contains
join pop remove discard popitem clear`, the str methods (`upper lower strip lstrip rstrip startswith endswith
replace isalpha isdigit isalnum isspace find rfind count index rindex
removeprefix removesuffix title capitalize swapcase islower isupper ljust
rjust center zfill rsplit partition rpartition`), and the dict methods `keys
values get items`; `d.items()` is `List[Tuple[K, V]]`, a method-only name
onto the prelude's private `_dict_items`.

**Module-scoped natives (g_natives rows carrying a module).** `bits`:
`popcount clz ctz ffs parity bit_reverse bswap32 bswap64 rotl rotr` (+
velo-written `ushr ult ule ugt uge bit_length`); `path`: `exists is_file
is_dir size is_windows is_symlink` (`is_symlink` as pathlib spells
it, recorded 2026-11-20), plus **`dir_request dir_truncated dir_name
dir_is_dir` (backlog #80 slice 80-3, recorded 2026-09-04)** — a `dir_*`
FAMILY PREFIX on the `tasks_*`/`array_*` precedent (noun first, the datum
after), a directory-listing CURSOR reused rather than a fifth stat-family
predicate: `dir_request(path)` walks and latches, the other three read the
latch by index. Extending `path` rather than founding a new module is the
module's own header's prediction, verbatim, from before this slice existed
("directory iteration ... a separate concern" — it named the exact gap this
closes). `dir_name` is the module's first str-RETURNING row, on
`debug.frame_name`'s two-symbol shape; `dir_truncated`, like
`tasks_truncated`, is a bare getter under R7 with no setter, because a
program may read the count but not choose it. `path`'s stdlib-module count
is unaffected (still one of the 16 below); `velo`: `set_deferred_enabled deferred_enabled
set_trap_numeric_enabled trap_numeric_enabled version` (the second pair added
by gitea #50 D1, ruled under R7 — see the rule for why the proposed
`set_trap_numeric` was not taken; `version` added by shell-rewrite slice 2,
lowercase single word under R2, bare and setterless because R7 pairs a getter
with a setter only where one exists and a build's version is a constant. It is
also the FIRST module native returning a `str`, which changes nothing about the
NAME and everything about the row's C side — `include/velo/lang/velolang.h`).
`signals`: `catch_interrupts release_interrupts` (R99, over a `Chan[int]`),
`catch release channel` and the `Signal` enum (R145);
`debug`: `num_schedulers scheduler_ready_count tasks_request tasks_truncated
tasks_id tasks_state tasks_cpu_ns tasks_type tasks_priority tasks_overruns
tasks_capacity tasks_timeout_ms unanswered_shown` (D0 slice 1, the debugger
core's task-enumeration cursor — the largest single module-native family, and
the first that is STATEFUL: `tasks_request` latches an answer and the rest
index it). Two naming decisions worth recording rather than shipping silently.
**The `tasks_` prefix stays even inside a module named `debug`**, because it
namespaces the CURSOR: D0 slice 4 adds a `locals_*` family over a stopped
frame's slots, and an unprefixed `state(i)` would then be ambiguous between the
two. **`tasks_id`, not `task_id`** — a one-letter difference between a family
prefix and a column name is the shape that drifts, so every row in the family
carries the same `tasks_` and the column follows it (`tasks_id` reads "the id
of tasks row i"). R3 snake_case throughout; the three policy readers are bare
getters with no setters under R7, because the numbers are `#define`s in
`include/velo/debug.h` and a program may read them but not choose them.
`tasks_state`, `stop_reason` and `local_kind` answer the `TaskState`,
`StopReason` and `ValueKind` enums (R171).
`regex`'s `search fullmatch group groups search_span search_span_from
group_count bre_to_ere` are MODULE TASKS (stdlib), not methods;
`search_span(pattern, text, n)` is Python's `Match.span(n)` over `re.search`
(R3 borrowed name, `(-1, -1)` for no match), `search_span_from` adds the
`pos` of `Pattern.search(text, pos)` (R3), `group_count` is `Pattern.groups`
as a noun-task, and `bre_to_ere` names a conversion `<from>_to_<to>`.
`compile`, `Regex`, `Match` and `RegexError` are R168.

**Builtin-call kwargs and mode strings.** `Chan(cap=N)`,
`print(x, sep=s, end=e, file=f, flush=True)` (`sep`/`end`/`flush`:
Python's spellings, R3, gitea #1274 / #1055); `open()` modes `"r" "w"
"a" "x"`, the read-write `"r+" "w+" "x+" "a+"` (DEC-FILE-33) and its `perm=`
keyword (DEC-FILE-4/-5, gitea #1358). Small closed
vocabularies, frozen with R6's shape.

**stdlib modules (50, re-derived 2026-12-01 from `tools/stdlib_files.sh`, the
one lister; re-derive it from there, never by hand).** `argparse ast autograd
base64 bits chart color css datasets datetime debug elementwise emit fileutils
fs gpu.cuda gpu.metal gpu.opencl hashlib html htmltemplate http httpclient json
limits logging math model os path pq prelude queryas random regex secrets
signals sim sort sqlite3 sqlparse subprocess sys tensoropt term testing tls tui
velo websocket` — lowercase single words, and one
package (`gpu`, R9's family rule: `gpu.cuda`, then `gpu.metal` and
`gpu.opencl`, R185). `fs`
(DEC-FILE-1, gitea #1356) is an R3 borrow (Rust's `std::fs`), not a coined
abbreviation: every filesystem operation beyond opening a stream, as free
functions over a `File` or a `str` path (R11); its `seek(f, pos)` (absolute,
DEC-FILE-7) and `tell(f)` are the C borrows, and `error_kind(e) -> ErrorKind`
(DEC-FILE-14: R2 type, R4 members `NOT_FOUND PERMISSION EXISTS NOT_DIR IS_DIR
NOT_EMPTY NO_SPACE NOT_SEEKABLE SANDBOX OTHER`, Rust's vocabulary) reads an
`IoError`'s code; `read_at(f, pos, n)` / `write_at(f, pos, data)` are
DEC-FILE-34's (Go's `ReadAt`/`WriteAt`, the File, the position, then the
payload, as `seek(f, pos)`). `stat(p, follow=True) -> Stat` and `stat_file(f)` are R138's,
`list_dir(p) -> List[Entry]` R139's, `make_dir`, `remove_dir`,
`remove_file`, `rename` and `copy_file` R140's, `sync(f)` and
`close_checked(f)` R150's, `remove_tree(p)`, `walk(p)` and `glob(pattern)`
R189's, `lock(f, shared=False)`, `try_lock` and `unlock` R190's,
`map_file(f, writable=False)` and `unmap(f)` R191's, `temp_dir()`,
`make_temp_dir(prefix=)` and `make_temp_file(prefix=)` (with `path`'s
`home()` and `absolute(p)`) R192's, `chmod(p, perm)`, `readlink(p)`,
`disk_free(p)` and `resolve(p)` R193's; `path`'s glob matcher
`fullmatch(pattern, name)` is R194's.
`httpclient` (gitea #160) joins them as R9 is written: one lowercase
word, the client twin of `http`; its consts follow `http`'s lowercase
spelling, e.g. `default_timeout_ms`, `err_timeout`. (`debug` was added by D0 slice 1 and conforms to R9 as
written; it is named for the DEBUGGER CORE rather than for its first consumer
(`ps`), which is the whole point of designing the surface once —
`docs/debugger-core.md` §6.) (`sqlite3` carries a digit, which
R9's "lowercase single words" does not speak to either way; it is the
library's own spelling, and `sqlite` would name a different thing.)
(**`debug`'s D2 REPL rows, recorded 2026-08-30** rather than shipped silently,
because the freeze's rule is that a new name gets its ruling BEFORE it ships and
D2 slice 1 added twenty-six of them (slice 2 three more, below). Three wanted
adjudicating and all three
follow existing precedent in this file: **`break_set` / `break_clear_all`** are
a FAMILY PREFIX in the `tasks_*` sense — the noun first, the verb after — and
not R7 setters, which is fortunate because R7's `set_break` is unspellable here:
`break` is a live velo KEYWORD and so is `continue`, which is why the REPL's
`continue` verb reaches `repl_continue()`. **`local_*`, singular**, where
`include/velo/lang/vmdebug.h` had reserved the room as `locals_*`: the
reservation said D2 decides, and every row takes ONE slot's `(frame, index)` —
`frame_locals(frame)`, which counts them, is the one that stays plural, so the
number agrees with what each row is about. **`attached()` / `stopped()` /
`repl_*`** are bare predicates and verbs under R7 and R3, with `path.exists` and
`velo.deferred_enabled` as the precedent for a bool getter with no setter.
**D2 slice 2's three, recorded 2026-08-30:** `repl_step_into` /
`repl_step_over` / `repl_step_out` extend the `repl_*` family above with the
step KIND as the tail, which is R3's "a borrowed name keeps its borrowed
spelling" applied to the mechanism rather than to the verb — the gdb spellings
`step` / `next` / `finish` are the REPL's surface, and a row named `repl_next`
would tell a reader nothing about which frame depth it admits. Three rows
rather than one taking a kind, so no numeric fork of
`velo_lang_debug_step_kind_t` reaches velo.
**D2 slice 3's six, recorded 2026-08-30:** `frame_name` / `frame_path` /
`frame_line` / `frame_col` join the `frame_locals` family above — noun first,
the datum after, and each takes ONE frame's index, so they read exactly as the
`local_*` and `tasks_*` rows do. **`set_frame(n)` / `frame()` IS an R7
setter/getter pair, and that is a deliberate contrast with `break_set` a few
lines up**: a reader meeting both in one module would otherwise read them as
inconsistent. The difference is that R7's spelling is AVAILABLE here — `frame`
is not a velo keyword, where `break` is — and that the pair is a genuine
settable property of the session (`docs/debugger-repl.md` §1.4 predicted it as
an R7 pair before it existed), where `break_set` INSTALLS one of many
breakpoints rather than setting a property. The REPL verbs `backtrace` (`bt`)
and `frame` (`f`) are gdb's own spellings under R3, like `step` / `next` /
`finish`.
**D2 slice 4's nine, recorded 2026-08-30:** `array_request` /
`array_count` / `array_nan_count` / `array_min` / `array_max` / `array_mean` /
`array_ndim` / `array_dim` / `array_dtype` are one `array_*` FAMILY PREFIX in
the `tasks_*` and `frame_*` sense — noun first, the datum after. **The request
is `array_request`, NOT `array_stats`, and that is the module's own idiom
rather than a preference**: it is the one row with a SIDE EFFECT (it walks the
storage and fills a latch that the other eight then read), which is exactly
what `tasks_request(sid)` is, and a reader who has met one should not have to
learn a second spelling for it. `array_stats` would also have read as a getter
of "the stats" while being the only row that writes. **The C reduction keeps
`_stats`** — `velo_lang_array_stats` in `array.c`, and
`velo_lang_array_stats_t` — because it genuinely computes them and has no
latch: the row is a request, the function is a statistic, and the two names say
which is which. `ndim` / `dim` / `dtype` / `mean` / `nan_count` are R3 borrowed
spellings from numpy and torch, kept as borrowed. Note `ndim` and `dim` sit
side by side with numpy's and torch's respective senses — `ndim` is the RANK
and `dim(axis)` is one axis's EXTENT — which is worth stating because a reader
meeting only one of them could read `dim` as a synonym for the other; the row
takes an axis argument, which is what disambiguates it at every call site.
**D2 slice 5's six, recorded 2026-08-31:** `targets_set` / `targets_default` /
`targets_count` / `targets_id` / `targets_has` are one `targets_*` FAMILY
PREFIX, PLURAL because what they name is a SET — the C surface
(`velo_lang_debug_targets_set`) takes one, and the row installing a single id
does not make the property singular. **`targets_set`, not an R7 `set_targets`**,
and NOT for `break_set`'s reason — the criterion two paragraphs up
(`set_frame`/`frame()` is an R7 pair because the property is settable AND the
spelling is available) actually points the other way here, since `targets_set`
replaces the whole set and `targets` is no keyword (review). The two reasons
that do carry it: **there is no bare `targets()` getter to pair with**, because
a `@native` row cannot return a list — the getter is the `targets_count` /
`targets_id` pair, which an R7 name would leave stranded — and the family prefix
is what keeps five rows readable as one thing, exactly as `tasks_*` does. `targets_id(i)` is `tasks_id`'s
shape exactly — "the id of targets entry i" — and `targets_has(id)` is a bare
predicate under R7, spelled with the family prefix rather than as `is_target`
so that a reader meeting `targets_count` and `targets_has` sees one family and
not two. `targets_default()` names what it RESTORES (the default set) rather
than what it clears, because 0 installed ids MEANS the entry task and a
`targets_clear` would read as "nothing stops". **`debuggee_scheduler()` is the
odd one out and stays that way**: it is not about the target set, it is the
scheduler the DEBUGGEE runs on, and `debuggee` is already this epic's word for
that task (`velo_lang_debug_debuggee_alive`). `scheduler_ready_count(sid)` is
the pre-existing `scheduler_*` row it sits beside, and naming this one
`scheduler_self` would have claimed something false — it answers about the
debuggee's thread, not the caller's.)
Inside: snake_case tasks/consts
(`fromtimestamp`, `int_max`, `pi`, `randbelow`), CapWords structs
(`DateTime`, `Path`, `Random`, `Db`, `Stmt`), ALL_CAPS enum members
(`TaskPriority.CRITICAL…DEFERRED`, `sqlite3.ResultCode.OK…DONE`). Leading `_` = module-private
(ENFORCED privacy, #27): `_search`, `_sign_bit` — a naming convention
that already carries a rule.

**Dunders (live dispatch sites in the checker).** Definable/overridable:
`__str__ __eq__ __hash__ __iter__ __len__ __getitem__ __contains__
__add__ __sub__ __mul__ __truediv__ __floordiv__ __pow__ __mod__ __lt__ __le__`
(`__floordiv__`/`__pow__` via DG2, `__mod__` via DG4 — Python's exact
spellings, per R9). Reflection (read-only
on a task's code name): `__name__ __doc__ __flags__`; a BARE `__name__`
is the module's dotted name or `"__main__"`, Python's (DEC-LOG-15, folded
by the checker). NOT live, by
recorded decision: `__radd__` (no reflected add — `1 + vec` is a type
error) and `__div__` (`__truediv__` carries Python's name). KNOWN DRIFT
inside the compiler's own table: `method_is_dunder` names `__get__
__set__ __in__` (phantoms) while missing the live `__getitem__`
`__contains__` — RESOLVED by N3b (the table now carries exactly the
live dispatch set, pinned in both drift directions).

**Rendering (the SECOND spelling surface).** A bool renders
`True`/`False` (native.c ~410 on the VM, cgobj.h ~885 natively, the VM
string pool, the result printers and the parity driver — all moved in
lockstep by N1) and None renders `None`. Pre-N1 both surfaces were
lowercase; the census caught that renaming the literal without the
rendering would have replaced I1 with a worse split.

**f-strings.** The surface is the `f` prefix alone. **UPDATE (gitea #64
slice 1, R17): a format-spec mini-language now exists** — `{expr:spec}`
— see R17 below for its v1 grammar and the `format` builtin it desugars
to. This note originally read "no format-spec mini-language — nothing to
freeze beyond the prefix letter"; that stood until #64 raised the spec
grammar as new surface, per the freeze's own rule that a new name (here,
a whole mini-language) gets its ruling before it ships.

## The convention the surface already follows

Velo is Python-shaped, and most of the surface obeys five implicit rules:
snake_case for callables and constants (`math.pi` and `limits.int_max`
were DELIBERATE lowercasings, recorded in-source in the #26 epic);
CapWords for declared and stdlib types; lowercase for the C-heritage
scalars; ALL_CAPS for enum members; Python's own spellings for dunders.
The deviations below are the census's yield.

## Inconsistencies found

| # | Finding | Severity |
|---|---|---|
| I1 | **`true`/`false` lowercase vs `None` capitalized** (as found) — two literal casings, mirrored in the rendering surface. RESOLVED by N1: literals AND rendering are `True`/`False` on both backends; the old spellings get a targeted "was renamed" hint. The README's old "booleans are true/false" sentence reversed with it. | the headline — CLOSED |
| I2 | **Dual container spellings** (as found) — `list[int]` and `List[int]` were both accepted (probed; likewise dict/set/tuple), where `Chan`/`File`/`Func` had no lowercase twins. RESOLVED by N2: CapWords-only; the lowercase forms are type errors with a rename hint, and diagnostics render CapWords. | high — CLOSED |
| I3 | **Method-style vs free-function style splits the surface in half** — container/str/dict ops are METHODS (`x.append`, `s.upper`, `d.keys`) while the ENTIRE I/O + concurrency family is FREE functions (`open read write readline close send recv connect listen accept sock_send sock_recv sock_read sock_write`). Within that family only the `sock_*` names carry a prefix (`connect`/`listen`/`accept` are bare). (The first draft mis-stated this as "channel methods" — channels have NO methods; the spelling is `send(ch, v)`.) | high |
| I4 | **`@field` vs `@fields`** — singular extractor vs plural lister; consistent with the one-vs-list rule (`return_type` vs `parameter_types`), now written (R5). | low |
| I5 | **`typeof`/`typename`/`sizeof`** solid words among snake_case attributes — C heritage, now written (R3). | low |
| I6 | **Getter/setter asymmetry across TWO namespaces** — `velo.set_deferred_enabled`/`velo.deferred_enabled` pair cleanly (module tasks); `set_priority` is a GLOBAL builtin with NO getter (probed). The asymmetry may be an artefact of the namespace split. (#50 D1 added `velo.set_trap_numeric_enabled`/`trap_numeric_enabled` to the paired side; the `set_priority` half is unchanged.) | medium |
| I7 | **`bits` mixes C spellings and spelled-out names** — `clz bswap32` beside `bit_reverse bit_length popcount`; resolved by R3's borrowed-names rule. | low |
| I9 | **`task` vs `def`** — DECIDED: kept, documented (R10). | closed |
| I10 | **`yields`** beside `yield` — declaration marker vs statement; intentional, now written (R10). | low |
| I11 | **Four tombstoned keywords** (`try except finally raise`) occupy the namespace for the removal diagnostics' sake — frozen deliberately. | low |
| I12 | **One priority vocabulary, two access paths** (`@priority[HIGH]` and `TaskPriority.HIGH`) — deliberate, recorded in-source, frozen. | low |
| I13 | **`@deprecated` exists in two `@` namespaces** with different syntax (decorator vs docstring directive). Frozen as-is; a rename in either would be worse. | low |
| I14 | **`method_is_dunder` drift** (as found) — three phantom spellings, two live names missing, inside the compiler's own dunder table. RESOLVED by N3b, pinned per direction. | fix — CLOSED |
