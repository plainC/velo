<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Naming rulings, R100-R199

The numbered per-name rulings R100-R199, moved verbatim out of
[naming.md](naming.md), which keeps the frozen ruleset R1-R99 and the rename slices (the census
inventories are in [naming-inventories.md](naming-inventories.md)), and stays the NORMATIVE document: a
ruling below binds exactly as a rule there does. This file is full: new
rulings are appended to the last `naming-rulings-N.md`
([naming-rulings-2.md](naming-rulings-2.md) today), numbered on from its last
row (`tools/finish_slice.sh prep` prints the next free number across every
naming file).

- **R100 — the `term` and `tui` modules (gitea #267, ruled 2026-11-03).**
  `term` and `tui` are R9 module names: lowercase single words, the words the
  issue uses.
  - **Buffer cells (R7).** `Buffer.put(x, y, sym, st)`, `Buffer.put_str(x, y,
    s, st)` and `Buffer.cell(x, y)`, not `set`/`set_string`/`get`: R7 keeps
    `set_<x>`/`<x>()` for a setter and getter of one property, and these write
    and read a cell by its coordinates. `put` is the write verb `term.put`
    already uses, `put_str` adds the R64-style suffix for what it takes, and
    the reader is a noun, as `Rect.inner` is.
  - **I/O is free functions (R11).** Writing a frame and leaving the modes are
    I/O, so they are module tasks taking the value, as `sqlite3.close(db)`,
    `subprocess.wait(p)` and `cuda.close_device(d)` are:
    `tui.draw(t, frame)` (a Terminal), `tui.draw_screen(s, frame)` (a Screen)
    and `tui.close_terminal(t)`, the pair of `open_terminal` as
    `close_device` is of `open_device`. `Screen.begin()` becomes
    `Screen.frame()`, the name `Terminal.frame()` already has, since there is
    no method `end` left to pair it with. What touches only memory stays a
    method: `frame`, `area`, `handle`, `resize`, and a test screen's `take` and
    `lines`.
  - **Closed sets are enums (R4, CapWords types per R2).** `term.ColorLevel`
    (`NONE BASIC INDEXED TRUECOLOR`: `INDEXED` because `indexed(n)` is this
    module's palette colour, `TRUECOLOR` the word `COLORTERM` carries; a
    member cannot start with the digits of "256"), `term.Mode`,
    `term.Modifier` (text attributes; ratatui's word, R3, as the design
    follows ratatui), `term.KeyModifier` (`SHIFT ALT CTRL`, kept apart from
    `Modifier` so neither can stand for the other), `term.MouseKind`,
    `term.CloseReason`, `tui.Direction`, `tui.Align` (not ratatui's
    `Alignment`: the type takes the name of the `align`/`title_align` fields
    it fills), `tui.Border` and `tui.BorderKind` (the Block field is `kind`;
    ratatui's `BorderType`).
    The sets that combine are `@flags` (`Mode`, `Modifier`, `KeyModifier`,
    `Border`), with `NONE = 0` and, where a whole set is common, a composite
    member: `Border.ALL`, `Mode.ALL` and `Mode.FULL_SCREEN` (raw, the
    alternate screen, the hidden cursor), which replaces the `full_screen`
    const. `Border`, `Mode` are singular like `Perm` and `TaskPriority`.
    `Scrollbar`'s `vertical: bool` becomes `direction: Direction`, so
    orientation has one spelling in the module.
  - **What stayed an int const (R3, snake_case), until R177.** A colour
    (`red`, `default_color`, ...), a key code (`key_up`, ...) and a stdio slot
    (`stdout_slot`) were ints; R177 (gitea #1133) made them the `Color` and
    `KeyCode` sums and the `Slot` enum.
  - **The line editor's additions (gitea #337, 2026-11-05).** `term.is_vt(slot)`
    is an R5 predicate beside `is_tty(slot)`, VT the borrowed word for the
    escapes it asks about; `color_level(slot)` and `events(ch, line)` add a
    defaulted argument rather than a second name, `line` an R6 short word for
    "one line". `Input`'s new methods are `word_left`/`word_right` beside
    `left`/`right`, and `delete_to_end`, `delete_to_start` and
    `delete_word_before` beside `delete`: descriptive, since emacs's names
    (`kill-line`, `unix-line-discard`, `backward-kill-word`) speak of a kill
    ring this has not got. `VELO_HISTFILE` follows
    `VELO_LOG_LEVEL`'s pattern for the shell's environment.
  - **#267's leftovers (2026-11-05).** `Span`/`span` is ratatui's word for a
    run of styled text (R3, as `Modifier` is); `Paragraph.spans` a plural noun
    field (R5); `wrap_spans` is `wrap` for spans. `Clear`/`clear` is ratatui's
    widget, built by a task of its own name as every widget is (it builds a
    widget, it clears nothing itself). `hit_test(areas, x, y)` is the GUI word,
    beside `Rect.contains(x, y)`, which it uses. The shell's `top` keeps
    procps's `-d` (delay, in seconds as procps takes it, `0.5` too) and `-n`
    (frames), and its old positional row count.
  Enforcement: review.
- **R101 — function effects `parks` / `mutates` (gitea #920, ruled
  2026-11-06, DEC-FX-1).** A function type's effects are lowercase words
  between its `)` and its `->`: `(int) parks -> int`, `(Rec) mutates -> None`,
  `(int) parks mutates -> int`. The `yields` precedent (R10: a declaration
  marker spelled as a word in the signature), placed before the arrow so a
  return type named `parks` cannot collide with it. Third-person verbs, as
  `yields` is: the type says what a call DOES. CONTEXTUAL, not keywords: the
  parser reads them only in that position, so `parks` and `mutates` stay
  ordinary names everywhere else and R10's keyword table is untouched. Each
  word at most once; an unwritten effect is pure (DEC-FX-2). No type
  constructor (`Fn[...]` would sit beside the `Func` tombstone) and no task
  spelling: a task's effects are inferred from its body (DEC-FX-7).
  Enforcement: parser (position, repetition), checker (assignability).
- **R102 — `Enum.all()` on a `@flags` enum (ruled by the user 2026-11-06).**
  `E.all()` is the `E` value with every member set, and `int(E.all())` is the
  mask, so a decoder drops unknown bits with `E.of(n & int(E.all()))`. The name
  is Rust bitflags' `all()`; it pairs with `E.of(n)` (#945: a constructor
  spelled as a call on the enum, minted by the checker) and is lowercase like
  `of`. Only a `@flags` enum has it (a plain enum's members are alternatives,
  not bits), and an enum with a member or method named `all` keeps that
  meaning, exactly as `of` does. A composite member such as `Mode.ALL` may
  coincide with it; `all()` needs no such member to exist.
  Enforcement: checker.

- **R103 — the `@export` unit's PRIVATE helper names (gitea #1051, ruled by
  the user 2026-11-08).** Every unit-private (`static`) helper of an
  `--emit-lib` unit is `<stem>_<tail>` + the INTERNAL mangling joint
  (`VELO_MANGLE_JOINT_INTERNAL`, mangle.h) + an operation word: `in` / `out`
  for a struct's or a sum's converters, `enum_ok` for an enum's validator,
  `enum` / `enumvals` for an enum's table and its values, `fields` /
  `variants` for a struct's or a sum's shape-table array; a list's converters
  hang off its mirror name (`<stem>_List_<T>` + joint + `in` / `out`) and the
  shared str in-copy off the stem alone (`<stem>` + joint + `in_str`).
  Replaces R68/R69/R71/R72's `<stem>__<op>_<tail>` family, which was
  `<stem>_` + a velo name starting with `_`: an `@export task _in_Point`
  redefined Point's in-converter, and enum `E`'s validator was enum `ok_E`'s
  table. The joint is the run the lexer reserves, so no export
  (`<stem>_<task>`) can spell a helper, and the tail is unique per mirror
  (`export_types_check_collisions`), so two helpers cannot meet. Not ABI: the
  helpers live in the unit only. A public name can still rebuild the run at
  a `_` boundary out of velo names that start or end with `_` (enum `__I_`
  member `_in_str` spells `<stem>___I___in_str`), so the emitter refuses any
  public name that holds `___`, an export's included
  (`export_check_ordinary_names`); the header therefore keeps no `___` and the
  host never sees a joint. One copy: `cx_export_helper_name` /
  `cx_export_list_helper_name` / `cx_export_in_str_name`
  (codegen_export.c). Enforcement: emitter; pinned by the namekit fixture of
  tests/integration/test_lang_emit_lib.c (every export named after a helper,
  compiled with tools/codegen_parity.cflags) and as TEXT by the
  `test_emit_lib_*` rows.
  The PUBLIC names keep R68/R71/R72's readable spellings (no rename, the
  user's ruling): instead `export_check_ordinary_names` spells every name
  of C's ordinary namespace (`<stem>_<task>`, `<stem>_<E>_<M>`,
  `<stem>_<X>_NONE` / `<stem>_<X>_<V>`, `<stem>_shape_<S>` /
  `<stem>_sum_<X>`) once and refuses a duplicate, naming both velo
  declarations — the enum-member / sum-tag / export / shape-table collisions
  that single-`_` joins allow. A collision with an imported declaration
  names it `module.Name` and is reported at the main module's declaration.
  Enforcement: emitter; pinned by the `emit_lib_rejects_*` rows of
  test_lang_codegen_emit_stdlib.c.
- **R104 — the `shared` type qualifier (gitea #68, DEC-68-24 / DEC-68-29,
  settled by the user 2026-11-08).** `shared T` is the shared form of a
  shareable type: `d: shared Dict[str, int]`, `s: shared Set[int]`. A
  lowercase word before the type, as C's `const` and Rust's `mut` qualify a
  type and as R101's effect words qualify a function type; it replaces the
  `SharedDict` / `SharedSet` / `SharedList` CapWords types (R2) before 0.1.3
  shipped them, so one word covers every shareable T and the TYPE picks the
  protocol (DEC-68-29: the trie for Dict and Set today; a struct, List,
  Tensor / Array and the scalars are planned rows). CONTEXTUAL, not a
  keyword: only `shared` followed by a type name is the qualifier, in a type
  and in an expression, so `shared` stays an ordinary name everywhere else
  (a local, a field, a task, a parameter such as `cuda._launch_kernel`'s
  `shared`) and R10's keyword table is untouched. Construction is target-typed: `{}`
  in a shared slot is a new empty one; `shared Dict[K, V]()` is the explicit
  form where no annotation fixes the type, and `shared Dict[K, V](d)` copies
  Dict `d` in (replacing `SharedDict.of(d)`; Python's `dict(d)` copy
  spelling). `shared T` is a DISTINCT type, assignable neither to nor from
  `T`. The old names are tombstoned with the new spelling. C side unchanged
  (`velo_lang_shared_*`, `cgshared.h`); a generic clone keeps the qualifier
  in its name (`SharedDict` + both arguments), so the names stay injective.
  Enforcement: parser (position, repetition), checker (the qualifier's
  table, assignability, the tombstones).

- **R105 — `List.extend` (requested by the user 2026-11-08; a conformance
  note, no new rule).** `xs.extend(ys)` is R3's borrowed
  case (Python's `list.extend`, unchanged) on R11's container-methods side, the
  shelf `append`/`insert`/`pop` sit on; no new type or module name. The one
  ruling beyond the name: the argument is a `List` of the receiver's element
  type, not any iterable, so the name keeps one meaning on both backends and a
  set, range, dict, str or generator goes through a comprehension
  (`xs.extend([v for v in s])`), which the refusal names. The free spelling
  `extend(xs, ys)` is refused as `append(xs, v)` is. Enforcement: checker.

- **R106 — the `sum` builtin (requested by the user 2026-11-08; a
  conformance note).** `sum(it)` / `sum(it, start)` is
  R3's borrowed case (Python's `sum`, unchanged) and a FREE function, as
  Python's is and as `len`/`min`/`max` are: it reads any of several
  container kinds, so it belongs to no one receiver (R11's method side is a
  container's own mutators and views). `start=` is also accepted
  (2026-11-09): the keyword is Python's own lowercase word (R6), the one
  name `sum` takes, and nothing else is minted; the checker rewrites it to
  the positional argument. It reserves nothing: a local, a task or a struct
  method named `sum` keeps its meaning (`tensor_kernel_names_free` and the
  `sum_user_task_shadows` case pin it), and the Tensor `t.sum()` method is a
  different, receiver-scoped name. Enforcement: checker.

- **R107 — iterating an enum (requested by the user 2026-11-08; a
  conformance note).** `for m in E`, `[m for m in E]` and `len(E)` are
  Python's own spellings of enum iteration, and they mint NO name: the enum's
  type name in iterable position (and as `len`'s argument) is read as the
  list of its members, so no `E.members()` joins `E.of` / `E.all()` in the
  type-scoped namespace (the dream listing's `Txn.members()` is spelled
  `[t for t in Txn]`). `list(E)` is not a spelling: `list` is a reserved,
  non-callable type name (R2). Enforcement: checker.

- **R108 — `random.choices` and its `weights=` / `k=` (ruled by the user
  2026-11-08: the free-function form).** `choices(r, xs, weights=ws, k=1)`
  is R3's borrowed case, Python's `random.choices` with its own `weights` and
  `k` keyword names (R6: lowercase short words, Python's spelling kept,
  including the one-letter `k`), returning a `List` as Python's does. The
  generator is the FIRST positional argument because velo has no generic
  methods yet, and a method of the non-generic `Random` cannot be generic in
  `T`. The method spelling `r.choices(xs, weights=ws, k=1)` is RESERVED for
  when generic methods land: it must take the same parameters in the same
  order after the receiver and call this task, so both spellings stay valid.
  Python's `cum_weights=` is not taken. The private refusal arm
  `_weights_must_be_int_or_float` is named for the message the checker gives
  when a weights `List` of another element type reaches its signature, and
  `_fault_choices` faults with `random.choices: <why>` as the message,
  through `fault(msg)`.
  Enforcement: review; the refusal pinned by
  `error_random_choices_str_weights`.
- **R109 — set and dict bulk operations (gitea #1064 S3, proposed
  2026-11-09 in docs/bulk-ops-dream.md, ruled with its (c) questions).** The
  operators `|`, `&`, `-`, `^` and their augmented forms `|=`, `&=`, `-=`,
  `^=` on `Set` (and `|`, `|=` on `Dict`), and the methods `update`,
  `union`, `intersection`, `difference`, `symmetric_difference`, `issubset`,
  `issuperset`, `isdisjoint`, are R3's borrowed case (Python's `set` and
  `dict` spellings, unchanged) on R11's container-methods side. Python's
  `intersection_update` / `difference_update` /
  `symmetric_difference_update` are not taken (the augmented operators say
  them; the checker uses the three as internal call names a program cannot
  write), nor `dict.fromkeys` (a comprehension, as R107 chose), nor the
  `**kwargs` form of `update` (a typed Dict's keys are not identifiers). An
  operator's operand is the receiver's own kind; a method's may also be a
  `List` of the element type (of `Tuple[K, V]` for a Dict), and nothing
  else, as R105 rules for `extend`. A non-mutating form returns a PLAIN
  value, a `shared` operand included (copied out from one snapshot). On a
  `shared` receiver each mutating form is one commit; the C side's one name
  for update and union (`velo_ptrie_update_from`) is not user-visible. A
  struct method named after one of these is NOT refused (unlike R91's
  `copy`): the names are type-scoped to `Set` / `Dict`, and a user task of
  the same name keeps its meaning. User-struct operator dunders (`__or__`,
  `__and__`, `__xor__`, `__ior__`) are not part of this row; R8 fixes their
  spelling if they come. Landed so far: the plain `Set` and `Dict` halves.
  Enforcement: checker; pinned by `test_set_algebra_rules` and
  `test_dict_merge_rules`.
- **R110 — the shell's colouring modes: `vsh_syntax` + `line_tokens` /
  `Token` / `LineTokens`, `Mode` / `modes` / `mode_for`, `Capture`, `Span` /
  `LineSpans`, `theme`, `capture_letter` (gitea #1100 S1, accepted:
  user ruling 2026-11-10, "accept as proposed").** The module is shell-private, named like its siblings
  (`vsh_editor`, `vsh_top_view`); it is tool code, never a stdlib module,
  because its token stream is the compiler's lexer (velo_lang, GPL tool side),
  which an app may not link (the runtime/tool boundary). `line_tokens(line,
  state)` is the token stream: a `Token`'s `kind` is the lexer's own name
  (`KW_TASK`, `IDENT`, as veloscan and `velo_token_kind_name` spell it, plus
  `SPACE` / `COMMENT` for what the lexer skips), so no enum of kinds is
  mirrored in velo. `Capture`'s members are tree-sitter's capture names in
  R4's ALL_CAPS (`KEYWORD`, `TYPE`, `STRING`, `NUMBER`, `COMMENT`, `FUNCTION`,
  `CONSTANT`, `OPERATOR`, `ATTRIBUTE`, `ERROR`, plus `DEFAULT`), so a theme
  maps one to one. `Mode` is a row (`name`, `patterns`, `tokenize`);
  `mode_for(table, path)` picks one by base name. The editor's setters follow
  R7: `set_syntax(ed, mode)`, `set_color_level(ed, level)`. The C entries
  follow the `velo_<module>_` prefix: `velo_lexer_line_token`,
  `velo_lexer_line_kind_name` (an int code plus a name lookup, because an
  `@extern` with `Out` parameters cannot return a `str` natively). Enforcement:
  review; pinned by `shell_syntax_modes`, `shell_edit_frames` and
  `test_lang_lexer_line`.
- **R111 — `setdefault` on `Dict` and `shared Dict` (gitea #1056, ruled by
  the user 2026-11-12).** `d.setdefault(k, v)` is R3's borrowed case,
  Python's `dict.setdefault` spelling and meaning on R11's container-methods
  side: store `v` at `k` when `k` is absent, return the value at `k`. The
  default is always written (Python's `None` default needs an optional type
  velo does not have). On a `shared Dict` it is one get-or-insert commit, the
  counter idiom's first half (`d.setdefault(w, 0)` then `d[w] += 1`); no
  increment-or-insert method is added. Enforcement: checker; pinned by
  `test_dict_merge_rules` and the shared refusal rows.
- **R112 — `@extern[..., borrows=True]` (gitea #968, ruled by the user
  2026-11-12).** A boolean `@extern` key beside `coroutine` (R6: a lowercase
  short word): the C function keeps no pointer into any of its arguments
  after it returns. It is the argument-side word of the transfer vocabulary
  `free=` opened for results (a result without `free=` is borrowed). It only
  tells the scoped-pool escape walk that a value made in a loop pass and
  handed to the call does not outlive the pass; neither backend lowers the
  call differently. It is an unchecked promise (a wrong one is a
  use-after-free), refused on a struct and on a coroutine extern, and it does
  not relax the mutable-argument refusal (`shared-arg`). `retains=False` was
  rejected: a key whose one useful value is False reads backwards.
  Enforcement: checker (meta.c) for the positions; review for the promise;
  pinned by `test_lang_typecheck_extern_export` and the `esc_*extern*` rows.
- **R113 — the CALL scope (gitea #1160): `VELO_LANG_SCOPE_CALL`,
  `velo_lang_call_scope_escapes`, `velo_lang_call_scope_carries_result`,
  `velo_lang_scope_mints_nothing` with `velo_lang_type_resolve_fn`, the exit
  plan's `call_rewinds` / `call_carries`, and the trace's `call:` rows.** A
  third member of R76's scope kinds: one call of a task, so `call_scope`
  next to the loops' `scope`. `carries_result` uses the word `carry` the
  CARRIED bindings use for the same copy across a rewind. `mints_nothing`
  is the native loop gate's existing word (`scope_node_mints_nothing`), now
  shared. Enforcement: review; pinned by `test_escape_call_scopes`.

- **R114 — `fault(msg)` (gitea #1127, ruled by the user 2026-11-15).** The
  global builtin that faults the running task with `msg` as the fault line's
  message. `fault` is velo's own word for the event (the fault line, the fault
  position, `VELO_LANG_FAULT_*`). `panic` was rejected: Rust's and Go's word
  carries unwinding a velo fault does not do. `abort` was rejected: C's
  `abort` ends the process, a fault ends the task. Enforcement: review;
  pinned by `test_lang_codegen_fault_msg`.
- **R115 — the `prelude` module and its first export `enumerate` (gitea #1267,
  ruled by the user 2026-11-16).** `prelude` (R9; Rust's and Haskell's word)
  is the standard module every module imports implicitly; a module's own
  binding of a name shadows it. Its public names are R3's borrowed case,
  Python's builtin spellings and meanings: `enumerate(xs, start=0)` and
  `reversed(xs)`. A prelude export never spells a checker builtin (`len`,
  `min`, `max`, `sum`, `divmod`, `zip`, `any`, `all`, ...), which it would
  shadow everywhere; shapes Python overloads, and builtins a program that does
  not call them must not compile, stay builtins that the checker rewrites onto
  module-private generic `_` helpers there (`zip` of two or three lists;
  `min`/`max` over one list, with Python's keywords `key=` and `default=`;
  `any(xs)` and `all(xs)` over a `List[bool]`; the methods `d.items()`,
  `s.partition(sep)`, `s.rpartition(sep)`, `s.startswith(t)` / `s.endswith(t)`
  over a tuple of str, `xs.sort(key=f, reverse=r)`, which also takes the
  elements the built-in `sort()` cannot order, and `sorted(xs, key=f,
  reverse=r)`, Python's spelling and the `sort` module's, which an import of
  that module shadows), so `prelude.any` is no export.
  `any` and `all` are callables, not types: `any` stays the reserved-only TYPE
  tombstone in annotation position, and `<Enum>.all()` is type-scoped. No
  `map` or `filter`: the comprehension is the one spelling (user ruling
  2026-11-16). Enforcement: checker (the loader) for the shadowing; test for
  the builtin disjointness; pinned by `test_lang_prelude` and the `prelude_*`
  codegen rows.

- **R116 — json's path accessors (gitea #1126, ruled by the user
  2026-11-15).** `JsonPathError(msg, path)`, a second error struct beside
  `JsonError(msg, pos)` (R18 untouched: a shape error has no byte offset, a
  syntax error no path), and `get`, `get_str`, `get_int`, `get_float`,
  `get_bool`, `get_arr`, `get_obj` (R3; the `get_` prefix is the shelf
  `Args.get_int`/`get_str`/`get_float` established for "read a typed value or
  fail naming where", and `arr`/`obj` are the module's own stems). The path
  grammar is JSONPath's `$`, `.key`, `[i]`, `["key"]`. Enforcement: review;
  pinned by `test_lang_codegen_json_paths`.

- **R117 — `@derive[json]` (gitea #1126, ruled by the user 2026-11-16).** The
  derive target `json` (the module's name: the derive is that module's typed
  form). `T.from_json(v, strict=False)`: a type-scoped constructor like
  `<Enum>.of(n)`, named for its source because it fails with a path, which
  `of` (from an int) never needs; a struct method named `from_json` wins.
  `x.to_json()`, its inverse (Rust's `to_string` / pydantic's `model_dump`
  shape, spelled with the module's noun). `json.decode[T](text, strict=False)`
  and `json.encode(v)` are the module's front doors (Python's `json.dumps` /
  `loads` stay rejected for R18's cause: the result is a static type, not a
  dynamic value); the bracket names the target type. Both are expanded at the call site
  into a task minted per type (a generic task cannot yet be fallible, and an
  uninstantiated generic would stop json.velo checking alone), so they are
  direct calls only. `strict` (R3, a keyword with a
  False default): Python's `json.loads(strict=...)` uses the word for a
  stricter reading too. Enforcement: review; pinned by
  `test_lang_codegen_json_derive` and `test_lang_typecheck_json_derive`.
  The same target decorates an enum (the member's name is its JSON, a str
  enum's declared string) and a sum
  type (`@derive[json] type S = A | B`, the first decorator a `type`
  declaration takes; a tagged object whose tag key is `type`, the word the
  declaration is spelled with); no new name.

- **R118 — `T | None`, the optional type (gitea #1291, ruled by the user
  2026-11-16; docs/optional-design.md).** PEP 604's spelling and the ONE
  spelling: `None | T` is refused ("write `T | None`") and `Optional[T]`
  (R25's reservation) and `Nullable[T]` (R25's retired stdlib generic, user
  ruling 2026-11-19) are refused with "velo spells an optional `T | None`".
  The macro `ast` module reflects it as one additive, defaulted field
  `Type.nullable` (R3 adjective; the README already calls struct slots
  nullable); `or_none` was rejected (it names the spelling, not the
  property). Generated C (lexer-protected `velo_` namespace): the
  by-value record family `velo_cgopt_<token>` (tokens from the shared
  `ct_token_buf` table, beside `velo_cgeu_*` / `velo_cgtup*`) with members
  `velo__present` and `velo__value`, present first so the zero record is
  None; its `str()` helper `velo_cgopt_<token>___I___str` (the `___I___`
  internal joint, like `___I___eq`). A pointer payload's optional (OS-2) is
  the payload's own C type, NULL = None, with two runtime helpers in the
  `velo_cgstr_*` family: `velo_cgstr_opt_eq` (both backends' `==`) and
  `velo_cgstr_or_none` (`str()`); the descriptor flag is `nullable`, the
  `ast.Type` field's word. No new function or method names: there is no `unwrap` / `unwrap_or`
  on the language type; `x if x is not None else d` is the spelling.
  Enforcement: checker (parser) for the spelling; review for the C names;
  pinned by the optional typecheck and codegen cases.
- **R119 — `input(prompt="")` and the ambient `EOFError` (gitea #1273, ruled by
  the user 2026-11-16).** `input` is Python's spelling (R3's borrowed-name
  rule): one line of the task's standard input, `str ! EOFError`, the prompt
  written to stdout first. `EOFError { text: str, code: int }` is the fourth
  ambient builtin error struct (after `IoError`, `ValueError`, `RefineError`;
  `typecheck_annot.c`'s `g_ambient_errors` row), the end of the stream being
  data, not a fault: its text is "EOF when reading a line", its code 1800.
  The prompt is positional only. The
  call is rewritten to a task minted in the language, so neither backend
  learns the name. Enforcement: checker; pinned by the `input_*` codegen and
  typecheck cases.
- **R120 — `assert` (gitea #1275, with `fault(msg)`, R114).** Python's statement
  and spelling (R3's borrowed-name rule), a SOFT keyword like `coop`: no lexer
  token, a statement only where the next token cannot make it a name. The
  fault message is Python's `AssertionError: msg` (bare `AssertionError`
  without one). A failed comparison adds a line per side, `  left:  <a>` and
  `  right: <b>` (gitea #13, DEC-TEST-5): `left`/`right` are the operands'
  positions, not a new name to call. Enforcement: parser (`parse_assert`) and
  checker (`typecheck_assert.c`); pinned by the `assert_*` codegen cases and
  `task_fault_assert_both_sides`.
- **R121 — `exit(code=0)` (gitea #1273, ruled by the user 2026-11-16).**
  Python's spelling (R3). Process-wide from any task, unlike Python's
  thread-local `SystemExit`: the caller unwinds over the fault edge with the
  reserved silent code `VELO_ERROR_LANG_EXIT` (not a new escape kind), then
  the global stop cancels the rest with cleanup. `quit` and `sys.exit` are not
  added. Enforcement: checker (a native row); pinned by the `exit_*` codegen
  and typecheck cases and the `exit_cleanup` system row.
- **R122 — the `html` module (gitea #56, names ruled by the user).** Module
  `html` (R9, Python's module name). The sum `Html = Element | Text | Raw` and
  the struct `Attr` (R2), the bare DOM nouns, reached as `html.Text` when the
  module is imported whole. Free tasks `element`, `text`, `raw`, `render`
  (R3; `render` over `__str__`, because rendering walks a tree and can
  fault). Element methods `attr`, `text`, `add`, each `mut self -> Element` so
  they chain; `add` over `append`, which in velo means a list gains an element
  and returns None. Further methods `raw_attr`, `flag`, `extend` and the two
  shortcuts `cls`/`id` (no method per attribute beyond those); `document`
  for a whole page; one constructor per common tag, named as the tag, with a
  trailing `_` where the tag is taken (`main_`: the entry task; `select_`: a
  keyword; PEP 8's convention). `raw_attr` is the one opt-in for an unsafe
  URL scheme, an `on*` handler, `srcdoc` or `style`, which `attr` refuses.
  `http.response_html` joins the
  `response_<what>` constructor family by the body's kind (R34, R84).
  Enforcement: review; pinned by `test_lang_codegen_html`.
- **R123 — `TaskFault` and `await h ! TaskFault` (gitea #1318, ruled by the
  user 2026-11-19, DEC-FAV-1/2/10/11).** The fault view reuses `!`, the
  error-union separator, so the site reads as the type it yields: `h`'s
  result with `TaskFault` in its error set. No new keyword or token.
  `TaskFault` is a noun like every struct and breaks the `*Error` suffix on
  purpose: a fault is not an error in velo's model (velo's own word for the
  event, R114). It is a prelude `error struct` with fields `name` (the
  child's task name; `task` is a keyword; ruled DEC-FAV-10), `text`, `code`,
  `line`, `spawn_line` (R2 snake_case), and no `__str__` (DEC-FAV-11: it
  renders `#<TaskFault>`, like the other ambient errors). Enforcement:
  parser (the view) and checker; pinned by the `task_fault_*` typecheck and
  codegen cases.
- **R124 — `listen(host, port)`, `listen_shared(host, port)` and `host=` on
  the `http` servers (gitea #1354).** The bind address is the FIRST
  POSITIONAL argument, mirroring `connect(host, port)` (R11's free-function
  I/O family, which takes no kwargs of its own beyond `timeout=`, R52): the
  same two words in the same order on both ends of a connection, and no
  new keyword in the builtin's grammar. `""` means every interface
  (Python's `bind(("", port))`), so `listen(port)` is `listen("", port)`.
  On `http.serve`/`serve_ready`/`serve_tls`/`serve_ready_tls` it is the
  trailing `host: str = ""` parameter, R3 snake_case like `read_timeout`
  and `accept_loops`: the servers' parameters are a policy list callers
  name by keyword, where the builtin's are an address. `host` over
  `bind`/`address`/`interface`: it is the word `connect` already uses for
  the same value. The runtime seam is `velo_ipc_listen_tcp_host` /
  `velo_ipc_listen_tcp_shared_host`, the existing names plus the qualifier
  for what they take. Enforcement: checker (the special form's arity and
  types); pinned by the `listen_host_*` and `serve_ready_host` codegen cases,
  `test_tc_listen_host` and `test_ipc_listen_tcp_host_binds_one_address`.
- **R125 — `iter(xs)`, `next(it)`, `ListIter[T]` and the ambient
  `StopIteration` (gitea #1267, ruled by the user 2026-11-21, DEC-1267-S4 a).**
  `iter` and `next` are Python's spellings and meanings over a list (R3's
  borrowed-name rule). `iter[T](xs: List[T]) -> ListIter[T]` is a public
  prelude task (R115), so a module's own `iter` shadows it; `ListIter` (R2:
  the container's name plus `Iter`, Python's `list_iterator` in velo's
  CamelCase) is the prelude's generic struct it returns, whose method
  `next(mut self) -> T ! StopIteration` advances it. `next(it)` is a checker
  builtin rewritten to `it.next()`, so neither backend learns it and a
  module's own `next` shadows it. Because `next` mutates the iterator,
  Python's `it = iter(xs)` is written `mut it = iter(xs)`.
  `StopIteration { text: str, code: int }` is the fifth ambient builtin error
  struct (after `IoError`, `ValueError`, `RefineError`, `EOFError`;
  `typecheck_annot.c`'s `g_ambient_errors` row), Python's exception name: past
  the last element it is the error half, never a fault, with Python's empty
  message as its text and code 0, and an exhausted iterator stays exhausted,
  as Python's list iterator does. Not added (each a later slice): the
  two-argument `next(it, default)` and `iter()` of a str, dict or set, both
  refused by name. Enforcement: checker; pinned by the `prelude_iter_*`
  codegen cases and `test_tc_prelude_iter_refusals`.
- **R126 — `@param("name", default)` and `velo --param name=value` (gitea #4,
  ruled by the user 2026-11-21, DEC-4-1 a).** A compile-time parameter of the
  program: the attribute is a noun like `@sizeof` (an action in expression
  position, folded to a literal), and the driver flag is the same word, so
  the declaration and the command line name one thing. `name=value` is the
  `KEY=VALUE` spelling of `env` and `make`; the name is an identifier, so the
  first `=` splits it. `--param` is the driver's first REPEATABLE option (the
  spec's `LIST` type, `CLI_LIST_MAX` occurrences) and, like `--serve`, has no
  `VELO_PARAM` environment alias: an inherited one would change what a
  compile bakes in without showing on its command line. Enforcement: the
  `g_attrs` row and param.c; pinned by test_lang_param, test_lang_codegen_param,
  test_cli's `test_param_*` and the `param_cli_*` system rows.
- **R127 — `veloattach`, the velo daemon's small client (gitea #229, ruled by
  the user 2026-11-21, DEC-229-13 b).** A companion program is one lowercase
  word, `velo` and a verb, as the velo-written tools `velofmt` and
  `velodump` are spelled: no hyphen (which reads as a `git`-style subcommand
  velo does not have). The
  verb is the flag it stands in for: `veloattach prog.velo` runs what
  `velo --attach prog.velo` runs. Enforcement: the CMake target name; pinned
  by the `daemon_tiny` and `daemon_tiny_identity` system rows.
- **R128 — the `logging` module (gitea #1452, ruled by the user 2026-11-21,
  DEC-LOG-1..19 all (a), docs/logging-design.md section 9).** Python's names,
  snake_cased by R3: `basic_config` (keyword-only `level format datefmt
  filename filemode force`), `get_logger(name="root")`, `Logger`, `debug info warning
  error critical`, `log(level, msg)` and `is_enabled_for(level)`, the last at
  module level (the root logger) and on `Logger`. A camelCase call
  (`logging.getLogger`) is refused with a hint naming the snake_case name, and
  Python's `%`-args (`log.info("x=%s", x)`) with a hint naming the f-string.
  `Logger.set_level(level)` / `Logger.level()` (R7's setter/getter pair,
  Python's `setLevel` and `level` attribute; DEC-LOG-16) and
  `datefmt` (Python's keyword, DEC-LOG-17) came with L3.
  The levels `NOTSET DEBUG INFO WARNING ERROR CRITICAL` are `int` consts in
  ALL_CAPS: the second exception to "constants are never shouted" on R83's
  ground (a borrowed table: Python's level names, which `%(levelname)s`
  prints). The C side is `velo_log_line_write` and the `velo_logging_*`
  channel family. Enforcement: review and the checker (the two hints);
  pinned by test_logging, test_lang_codegen_logging and
  test_lang_typecheck_logging.

- **R129 — `http.url_decode`/`url_encode`/`parse_query`/`parse_query_all`/
  `query_of` (gitea #1357, ruled by the user 2026-11-26, DEC-1357-1..5 all
  (a)).** R3 snake_case tasks on the `http` shelf (R33). `url_decode` is
  strict (a `+` stays a `+`); `parse_query` and `parse_query_all` read `+` as a
  space, since they parse the urlencoded form. One parser serves a URL query
  and a POSTed form body, so there is no `parse_form` alias. `parse_query`
  keeps the first value of a repeated key, `parse_query_all` every one
  (`Dict[str, List[str]]`); `query_of(req)` reads the query of `req.path`. A
  malformed escape stays as written and none of them fails. Enforcement:
  review; pinned by the `native_http_query_helpers` case in
  test_lang_codegen_sync_calls_http.
- **R130 — `html.parse`, `HtmlError`, `max_depth`, `allow_code` (gitea #56
  P1, ruled by the user 2026-11-27, DEC-HTML-14/15/19/20 (a),
  docs/html-design.md section 4).** `parse` is the module's reader, the
  `json.parse` spelling (R3), returning a fragment's nodes as `List[Html]`.
  `HtmlError { msg, pos }` is `JsonError`'s shape and suffix (R2): `pos` a
  byte offset. The two keyword-only options are R3 snake_case: `max_depth`
  (the nesting bound) and `allow_code` over `trusted`, because it names what
  it lets through rather than promising the input safe. Enforcement: review;
  pinned by the `html_parse_*` cases in test_lang_codegen_html.
- **R131 — `VELO_CONFIG_MACRO_FUEL_PER_BYTE` (gitea #56, DEC-HTML-30 (a),
  ruled by the user 2026-11-27)** *(SHIPPED)*: a `config.h` constant beside
  R22's `VELO_CONFIG_MACRO_FUEL`, same convention (`#ifndef`-guarded,
  documented default 256). NOT user surface: a macro invocation's fuel is
  `VELO_CONFIG_MACRO_FUEL` plus this many steps per byte of the string and
  bytes literals in its input (the invocation's arguments, or the
  declaration an item macro decorates and its bracket arguments), saturating, so a macro that parses
  its literal (an HTML template) scales with it while the fixed base stays
  the runaway guard. Enforcement: review.
- **R132 — `htmltemplate`, `template` (gitea #56 T1, DEC-HTML-2 (a) and
  DEC-HTML-26 (a), ruled by the user 2026-11-27)** *(SHIPPED)*: a stdlib
  module named after Go's `html/template` (R1 lowercase, one word) holding
  one procedural `@macro`, `template`, imported by name (`from
  htmltemplate import template`, `@template(...)`). The hole markers `{}`
  and `{node}` (DEC-HTML-3/4) are template syntax, not names. Enforcement:
  review; pinned by the `html_template_*` cases in test_lang_codegen_html.
- **R133 — `ast.str_value`, `ast.str_literal` (gitea #56 T1, DEC-HTML-31
  (a) and -32 (a), ruled by the user 2026-11-27)** *(SHIPPED)*: the `ast`
  module's reader and writer of a string literal's lexeme: `str_value(lit:
  Str) -> str ! MacroError` decodes `Str.text` as the lexer does,
  `str_literal(text: str) -> Str` builds the quoted, escaped lexeme. R3
  snake_case, `str_` naming the literal kind they serve. Enforcement:
  review.
- **R134 — `html.attr_admits` (gitea #56 T1, DEC-HTML-33 (a), ruled by the
  user 2026-11-27)** *(SHIPPED)*: `attr_admits(tag: str, name: str, attrs:
  List[Attr]) -> bool`, whether `Element.attr` admits a run-time value for
  that attribute, composed from the private predicates `attr`, render and
  parse read, so `@template` refuses at compile time what `attr` faults on. R3 snake_case, verb in the third person like the
  module's predicates. Enforcement: review.
- **R135 — `velo --new <dir>`, `--template`, `--list-templates`, `--force`
  (gitea #816, ruled by the user 2026-11-27, DEC-816-1..3 (a)).** `--new`
  names the act (start an application here) in the one-word style of
  `--serve`, `--attach` and `--check`; `--template` names its one argument
  (default `hello`; the names are `hello`, `cli`, `service`, `pipeline`);
  `--list-templates` prints them and exits;
  `--force` writes into a non-empty directory. None of the four is read from
  the environment (an inherited `VELO_NEW` would write files on every run,
  and `VELO_LIST_TEMPLATES` or `VELO_FORCE` would take every run over), the
  `--serve` rule in `cli_env_exempt`. Enforcement: review; pinned by the
  `system_scaffold` rows.
- **R136 — `velo --emit-exe` and `-o`/`--output` (gitea #1516, ruled by the
  user 2026-11-27, DEC-1516-1 (a) and DEC-1516-4 (a)).** `--emit-exe` pairs
  with `--emit-c`/`--emit-lib`/`--emit-module`: the noun is what comes out.
  `-o`/`--output <path>` is the C compilers' spelling for the file a build
  writes, and the one option besides `--serve` and the repeatable ones that
  no environment variable sets (an inherited `VELO_OUTPUT` would redirect
  every build below it). Enforcement: the CLI spec and `cli_env_exempt`;
  pinned by the `emit_exe` system group.
- **R137 — `VELO_FILE_HELPERS`, `VELO_FILE_NOWAIT` (gitea #1506, DEC-FILE-32
  (a) and DEC-FILE-44 (a), ruled by the user 2026-11-26 and 2026-11-27).**
  Environment settings spelled `VELO_` + the subsystem + what is set, as
  `VELO_LOG_LEVEL` and `VELO_HISTFILE` are: `VELO_FILE_HELPERS` is the
  offload pool's size (a whole number from 1 to 64), and `VELO_FILE_NOWAIT=0`
  turns the Linux cached-read fast path off, so every read at a park site
  goes to a helper. Any other `VELO_FILE_NOWAIT` value leaves it on.
  `VELO_OFFLOAD_TEST_DELAY_MS` is a test seam and is not surface.
  Enforcement: review; pinned by test_offload (the helper bound) and
  test_lang_codegen_file_park (the all-jobs run).
- **R138 — `fs.stat`, `fs.stat_file`, `fs.Stat`, `fs.FileType`, `follow=`
  (gitea #1506 F4a, DEC-FILE-15 and DEC-FILE-46 (b), ruled by the user
  2026-11-26 and 2026-11-27).** `stat` is the universal borrow (R3), and
  `stat_file` names its argument (a File, as `fstat` does in C). `Stat` and
  `FileType` are R2 types; `FileType`'s R4 members are `FILE DIR SYMLINK
  OTHER`, Rust's name, chosen because `Kind` collides with `argparse.Kind`.
  `Stat`'s fields are `kind size modified_ns perm`. The type field is
  `kind`, not `type`, because `type` is a keyword (the sum declaration); the
  field pairs with `error_kind` and with `Entry.kind`. `modified_ns` carries
  its unit in its name (DEC-FILE-16). `follow=` is a keyword with a default
  (R6), so no second name `lstat` is needed. Enforcement: review; pinned by
  test_lang_codegen_file_api (fs_stat_kinds, fs_stat_file_kinds).
- **R139 — `fs.list_dir`, `fs.Entry` (gitea #1506 F4b, DEC-FILE-17 and
  DEC-FILE-46 (b), ruled by the user 2026-11-26 and 2026-11-27).**
  `list_dir` is spelled out rather than borrowed (`listdir`, `readdir`), to
  pair with `make_dir`/`remove_dir`; its answer is sorted by name bytes.
  `Entry` is an R2 type with the fields `name` and `kind`; `kind` is a
  `FileType`, as `Stat.kind` is (R138). Enforcement: review; pinned by
  test_lang_codegen_file_api (fs_list_dir_kinds).

- **R140 — size literals `B KB MB GB TB`, the token kind `SIZE` (gitea #22,
  DEC-MEM-6 (a) and DEC-MEM-13 (a), ruled by the user 2026-11-27).** A
  decimal digit run glued to an upper-case unit is an `int` of bytes in
  powers of 1024 (`300KB` is 307200), the memory convention; no IEC `KiB`
  spellings and no lower case, so `kb`, `mb` and the rest stay ordinary
  names. The lexer's token kind is `SIZE` (veloscan's `Tok.SIZE`), but the
  parser makes an ordinary int node that keeps its lexeme, so the macro
  layer has no new `ast.Expr` variant and an `ast.Int`'s text may read
  `300KB`. The `memory=` keyword on `Domain` is R141. Enforcement: the
  lexer row, the checker's refusal of a size where a duration goes; pinned
  by test_lang_lexer, the typecheck group's `size_literals_*` cases and the
  codegen case `size_literals`.
- **R141 — `Domain(memory=...)`, the fault code `VELO_ERROR_MEMORY_BUDGET`
  (gitea #22, DEC-MEM-5 (a) and DEC-MEM-8 (a), ruled by the user
  2026-11-27).** `memory=` is a contextual keyword of `with Domain(...)`
  beside `isolate=`, recognised only there (so `memory` stays an ordinary
  name), and named for what it bounds, as `isolate=` is. It takes a size
  literal, at least `1MB`, or `0` for unbounded (a size cap, so 0 keeps its
  count meaning, as `max_open=0` does; DEC-TIMEOUT-7 turned only the
  duration `Domain(0ms)` into a fault). The over-budget fault has
  its own code, named after the budget rather than the allocator
  (`VELO_ERROR_OUT_OF_MEMORY` stays the process running out); its wording is
  `the Domain's memory budget (1 MB) is spent`. Enforcement: the parser and
  the checker; pinned by the typecheck group's `domain_memory_*` cases and
  the codegen cases `domain_memory_*`.
- **R142 — `fs.make_dir`, `fs.remove_dir`, `fs.remove_file`, `fs.rename`,
  `fs.copy_file`, `parents=` (gitea #1506 F4c, DEC-FILE-17 and DEC-FILE-18,
  ruled by the user 2026-11-26).** Spelled out verb-noun (R3's spelled-out
  form, not `mkdir`/`rmdir`/`unlink`), so the five pair: `make_dir` and
  `remove_dir`, `remove_file` and `copy_file`; `remove` alone is a
  method-only name. `rename` is the universal borrow. `parents=` is a
  keyword with a default (R6), as `follow=` is (R138); `perm=` is `open`'s
  (F1). Enforcement: review; pinned by test_lang_codegen_file_api
  (fs_mutations).
- **R143 — `debug.tasks_memory_bytes`, `velo_task_report_t.mem_bytes`, the `ps`
  and `top` column `MEM(KB)` (gitea #22, DEC-MEM-12 (a), ruled by the user
  2026-11-27).** The getter is a member of the `tasks_` family beside
  `tasks_cpu_ns` and carries its unit in its name, as that family does; the
  record field is `mem_bytes` beside `cpu_ns`. The value is the bytes the
  task's own chunk events hold on its current Domain budget, 0 under none.
  The column is in KB, as `CPU(ms)` is in ms. Enforcement: review; pinned by
  test_arena (`test_task_memory_bytes_follows_the_charging_task`) and
  test_debug_tasks.
- **R144 — `TaskDecl.type_params` (gitea #1329, DEC-1329-1 (a), ruled by
  the user 2026-11-27).** An R2 lowercase field name on R23's existing `TaskDecl`
  struct (`ast.velo`), an ELEVENTH trailing, additive field in R31's series,
  `List[str]` defaulting to `[]`, so every existing construction still
  compiles unchanged. It names a generic task's `[T, U]` in order: reflect
  reads the names (a bound's or a value parameter's annotation is not
  carried), reify mints a generic task over them, and the `ast` printer
  writes the `[A, B]`. Enforcement: review only, as R31; pinned by
  test_lang_astexport's `test_generic_task_round_trips` and the codegen case
  `macro_generic_sibling`.
- **R145 — `signals.Signal`, `catch`, `release`, `channel` (gitea #1537 S1,
  DEC-OS-2..-5, ruled by the user 2026-11-27).** `Signal` is an R2 CapWords type
  for the signal a program may take, its members R4 ALL_CAPS and spelled as
  the signal without its `SIG` prefix (`INT`, `TERM`), each valued at its
  Linux number on every platform, so `int(sig)` is what a taking channel
  receives (R99's reasoning). `catch(ch, sig)` / `release(ch, sig)` are R99's
  verb pair with the signal named, not a suffix: one pair over every signal,
  Go's `signal.Notify` shape, rather than a `catch_<plural>` family per
  signal; `catch_interrupts` / `release_interrupts` stay as the INT forms.
  `channel(sig)` names what it returns, `interrupts()`'s twin for any signal.
  C side: `velo_stop_signal_listen(chan, signo)` / `_unlisten(chan, signo)`
  and `velo_stop_signal_unlisten_all(chan)` for a channel's teardown.
  Enforcement:
  review; pinned by test_stop_signal, `tools/stop_signals.sh`'s
  `stop_term_*` rows and the codegen case `sig_catch_answers`.
- **R146 — `fs.read_file`, `fs.write_file`, `fs.append_file`, `atomic=`
  (gitea #1506 F5a, DEC-FILE-12 (a) and DEC-FILE-13 (a), ruled by the user
  2026-11-26).** Verb-noun, as R142's mutations are: the noun says what is
  read or written, a whole file, and pairs with `copy_file`/`remove_file`;
  not `read_text`/`write_text` (`str` is bytes, so "text" would mislead).
  `atomic=` is a keyword with a default (R6), `True`, the safe default for
  saving data; `perm=` is `open`'s (F1). Enforcement: review; pinned by
  test_lang_codegen_file_api (fs_whole_file).
- **R147 — `@test` (gitea #13 S1, DEC-TEST-1 (a), ruled by the user
  2026-11-28).** An R5 lowercase decorator on a task, a `g_attrs` row: no
  keyword, so `test` stays a free name. Argless in S1 (`deadline=` came in S4,
  R167; `memory=` and `memory_vm=` came with R172, `runs=` is a later
  slice's R6 keyword). A test takes no parameters and
  returns None or `None ! E`. Enforcement: meta (`g_attrs`), loader (the drop),
  checker (`tc_check_test_task`); pinned by the `test_runner_*` rows of
  tests/system/systest/cli.py.
- **R148 — `velo --test [path...]`, `--only <glob>`, `--list`, `--native`,
  `--both` (gitea #13 S1, DEC-TEST-4 (a), DEC-TEST-18 (a)).** Options, as
  `cli_options.spec` spells them: lowercase words; `--list`'s field is
  `list_tests` so the C side names what it lists. `--json` keeps its meaning
  (one JSON object per answer). The report's states are the words `ok`,
  `fail`, `declined` and `diverged`, and a `--both` JSON object names a
  native-side field `native_<field>`. Enforcement: the CLI table; pinned by
  the `test_runner_*` rows and `emit_exe_test_*`
  (tests/system/systest/emit_exe.py).
- **R149 — `x_test` (gitea #13 S1, DEC-TEST-2 (a)).** The sibling test module
  of `x`: `x_test.velo` beside `x.velo`. The ONE suffix exception to R9's
  single-word module names, because it is never imported: the loader refuses
  an import of any `<name>_test` module except the runner `velo --test`
  writes, and in a `velo --test` run only, `x_test` reaches `x`'s private
  (`_name`) declarations, imported (a wildcard too) or dotted. Enforcement:
  loader and `velo_ast_private_reaches`; pinned by the `test_runner_*` rows.
- **R150 — `fs.sync`, `fs.close_checked` (gitea #1506 F5b, DEC-FILE-11,
  ruled by the user 2026-11-26).** `sync(f)` reads in Rust's `sync_all`
  sense (the bytes reach the disk), not the C borrow `fsync`, and not
  `flush`: writes are unbuffered, so there is nothing to flush.
  `close_checked(f)` names its one difference from the builtin `close`: it
  answers what `close` drops (a latched write error, then `close`'s own
  report), rather than a `checked=True` keyword that would change a
  builtin's result type (R6). Both are free functions over a `File` (R11).
  Enforcement: review; pinned by test_lang_codegen_file_api
  (fs_latch_sync_close_checked).

- **R151 — the `served` type qualifier (gitea #1189, DEC-1189-2..5 (a),
  ruled by the user 2026-11-28).** `served Dict[K, V]` is a Dict held by one
  owner task and reached by messages: every op is one request/reply and
  atomic, and every op PARKS, so it is legal only in parking code (a task
  body, an async method) and refused in a sync function with `recv`'s hint
  (DEC-1189-3). A lowercase adjective before the type, R104's shape: it says
  who holds the data (one task serves every op) as `shared` says many hold
  it, and it stays clear of MM's owner/borrower vocabulary (`owned`), a noun
  as qualifier (`actor`) and #58's serialization (`serial`). CONTEXTUAL, as
  `shared` is: only `served` followed by a type name is the qualifier, so
  `http.serve` and a local named `served` are untouched and R10's keyword
  table is too. A DISTINCT type (DEC-1189-5), assignable neither to nor from
  `Dict` or `shared Dict`, and the two qualifiers exclude each other; the Dict
  op surface and R104's construction (`{}` in a served slot, `served Dict[K,
  V]()`, the copy-in `served Dict[K, V](d)`). A multi-key block is a later
  slice spelled `with d.transaction():` (DEC-1189-4), the shared block's
  word, run by the owner as one message. Enforcement: the parser
  (`at_shared_qualifier`, parser_type.c) and the checker
  (typecheck_served.c); pinned by test_lang_parser and
  test_lang_typecheck_shared (docs/owner-dict-design.md).

- **R152 — `os`, `os.Session`, `current_session`, `new_session(cwd=)`,
  `close_session`, `chdir`, `getcwd` (gitea #1537 S6a-2, DEC-OS-36 (a) and
  DEC-OS-44 (a), ruled by the user 2026-11-27 and 2026-11-28).** `os` is an
  R9 single-word module, the R3 borrow of Python's. `Session` (R2 CapWords)
  names what a shell and the daemon already call a working directory of its
  own; `current_session` and `new_session` are R3 verb-noun / adjective-noun
  free functions (R11), `close_session` the R3 verb-noun that pairs with
  `new_session` as sqlite3's `close` pairs with its `open` (idempotent: a
  Session is an id into a C registry, DEC-OS-44). `chdir` and `getcwd` keep
  the POSIX spellings (R3), as `getenv` does, and act on the current session.
  `cwd=` is a keyword with a default (R6). Enforcement: review; pinned by
  test_lang_codegen_os and the `os_sessions` system group.

- **R153 — `Domain(session=s)` (gitea #1537 S6a-3, DEC-OS-36 (a) and
  DEC-OS-44 (a)).** `session=` is a contextual keyword of `with Domain(...)`
  beside `isolate=` and R141's `memory=`, recognised only there (so `session`
  stays an ordinary name), and named for what it binds, R152's `os.Session`:
  the block and every task spawned into it run under that session. It takes
  an `os.Session` value (any expression, evaluated once before the block, as
  the deadline is); a closed one faults at the open. Enforcement: the checker
  (`Domain's 'session' takes an os.Session`); pinned by test_lang_codegen_os.

- **R154 — the `testing` module and `testing.Recorder[A, R]` (gitea #13 S2,
  DEC-TEST-6 (a), ruled by the user 2026-11-28).** `testing` is an R9 single
  lowercase word (`test` would shadow a common local name and is the
  decorator's word). `Recorder` is an R2 CapWords noun: a generic recording
  fake for one operation taking an `A` and answering an `R`. Its fields are
  plain nouns, the ones `Mock[P]` will carry: `calls` (every argument, in
  call order) and `returns` (the script, one answer per call; a noun here,
  "the returns"); `call(a)` is the verb a fake's method forwards to. A call
  past the script faults `Recorder.call: no scripted return for call <n>`.
  Enforcement: review; pinned by test_lang_codegen_error_name
  (testing_recorder_mailer) and test_lang_codegen_fault_msg.

- **R155 — `testing.Mock[P]` and its members `calls`, `returns`, `order`
  (gitea #13 S2, DEC-TEST-6 (a), DEC-TEST-31 (a), -32 (b), -33 (a), ruled by
  the user 2026-11-28).** An R2 CapWords noun, imported (`from testing import
  Mock`), so no program that does not import `testing` reserves the name: the
  checker writes the fake for P behind testing's marker struct. Its members
  are R154's plain nouns: `calls.<slot>` (a List of the slot's arguments, the
  bare type for one, a Tuple for several, a count for none; an immutable
  container or struct as its deep copy), `returns.<slot>`
  (the script, `T ! E` for a fallible slot), `order` (the slot names in call
  order); each member's fields are named after the slots, so a misspelled
  slot is a compile error. No `on` yet (DEC-TEST-32 (b)). A protocol with a
  `self` slot is refused (DEC-TEST-33 (a)). A diagnostic names the minted
  types as written, with the module where P is not main's: `Mock[Upstream]`,
  `Mock[Upstream].calls`, `Mock[svc.Up]`; so does a print. Enforcement:
  the checker (typecheck_mock.c); pinned by test_lang_typecheck_mocks and
  the testing_mock_* codegen cases.

- **R156 — the `uses:` fact and its capability classes `fs`, `net`, `proc`,
  `clock`, `entropy`, `env`, `extern` (gitea #13 S3, DEC-TEST-15 (a), ruled
  by the user 2026-11-28).** `uses` is the third-person verb beside `--facts`'
  `parks`, `fails` and `mutates`: what the task can reach. Each class is one
  short lowercase word naming the part of the world reached, the spellings of
  docs/testing-dream.md 5.4: `fs` as the stdlib module is named, `net`,
  `proc` (child processes, signals, `exit`), `clock`, `entropy` (the OS
  random source, not `random`, which is the seedable stdlib module), `env`
  (the environment and the arguments) and `extern` (foreign C code, the
  attribute's word); `none` when the task reaches none. Enforcement: the
  registry rows' designated `.uses` (velo/lang/native.h) and the
  `native_uses_classified` gate (test_lang_uses); pinned by the
  `facts_uses_*` query goldens.

- **R157 — `@facts[parks=, native=, rewinds=, uses=, fails=]` (gitea #13 S3,
  DEC-TEST-16 (a), ruled by the user 2026-11-28).** `@facts` is an R5
  lowercase decorator named for what it pins: the `velo --facts` rows. Its
  keys are those rows' names (R6 short lowercase words), each with the value
  its row prints: `parks=` a count, `native=` and `rewinds=` True or False,
  `uses=` R156's classes, `none` or a list (`uses=[fs, net]`), an upper bound;
  `fails=` the error types by bare name, `none`, one or a list, an upper
  bound too (DEC-TEST-44 (a), ruled by the user 2026-12-01).
  A bare name, not a string, as `@priority[HIGH]` takes one. Enforcement: the
  `g_attrs` row and velo_lang_meta_facts (meta.c); pinned by
  test_lang_typecheck_facts and the `facts_contracts` system group.

- **R160 — `subprocess.run`/`call`/`start`'s `cwd=`, `env=`, `clear_env=`,
  `unset_env=` (gitea #1537 S2, DEC-OS-9 (a), DEC-OS-12 (a), DEC-OS-28 (a),
  ruled by the user 2026-11-27).** R6 lowercase keywords with defaults that
  mean "as before", so every existing call keeps its meaning. `cwd` is the
  POSIX and Python name for a child's working directory (R3), `env` Python's
  for its environment; `clear_env` and `unset_env` are R6 verb-noun keywords
  named for what they do to the inherited table (Rust's `env_clear` and
  `env_remove`, in velo's verb-first keyword order, beside R152's `chdir`).
  Enforcement: review; pinned by test_lang_codegen_subprocess
  (124_subprocess_options.velo) and test_subprocess_table.

- **R158 — the `sim` module, `sim.World`, `new_world`, `w.session`,
  `w.effects()`, `w.discard()`, the journal's `Effect = Chdir | Refused`,
  `IoError` 1412 `SIMULATED`, `@extern[contained=True]` (gitea #13 S6.1,
  DEC-TEST-9..12, -22..25 and -36 (a), ruled by the user 2026-11-28 and
  2026-11-29).** `sim` is an R9 single lowercase word, short as `fs` and
  `os`, naming the mode the user asked for (`world` and `dry` were weighed,
  testing-dream.md 13). `World` is an R2 CapWords noun; `new_world` follows
  R152's `new_session` (R3 adjective-noun maker, the spelled-out form 13
  prefers over `sim.world()`). `session` is the field the binding reads, R153's
  `Domain(session=w.session)`. `effects` and `discard` are METHODS, the named
  R11 exception DEC-TEST-25 (a) rules: they read or change the World value the
  test holds, as `xs.append` does, and are no I/O on a stream; a plural noun
  for the list, a verb for the action. `Chdir` and `Refused` are R2 CapWords
  variants of the `Effect` sum (R2), their fields plain nouns (`path`; `what`,
  `detail`). `SIMULATED` is the `fs.ErrorKind` member beside `SANDBOX` (R4
  upper-case enum member), code 1412 after 1411 `FILE_WRITE`. `contained=` is an
  R6 boolean keyword of `@extern` beside `borrows=`, an adjective for what the
  C function's effects are. Enforcement: review; the checker for
  `contained=` (a struct or a coroutine is refused); pinned by test_lang_codegen_sim and
  test_world.

- **R159 — the overlay's journal entries `sim.FileWrite(path, size)`,
  `FileRemove(path)`, `DirMake(path)`, `DirRemove(path)`, `Rename(src, dst)`,
  and `w.read(path)` (gitea #13 S6.2, DEC-TEST-24 (a) and -25 (a), ruled by
  the user 2026-11-28).** The variants are R2 CapWords noun-verb pairs as
  testing-dream.md 13 lists them, in R158's `Effect` sum; their fields are
  plain nouns (`size` the file's size in the World when read; `src`/`dst` as
  `fs.rename` spells its parameters, R142). `read` is a method, R158's named
  R11 exception: it reads the World value's own overlay, `fs.read_file`'s
  verb, a str or an IoError. Enforcement: review; pinned by
  test_lang_codegen_sim and test_world_fs.

- **R161 — the fault code `VELO_ERROR_DEADLINE` and its wording `the
  Domain's deadline expired`, the runtime's `velo_nursery_expire` and
  `velo_task_cancel_code` (gitea #13 S4, DEC-TEST-37 (a), ruled by the user
  2026-11-30).** The code a child the Domain's deadline cancelled fails its future
  with, named after the bound as R141's `VELO_ERROR_MEMORY_BUDGET` is, and
  read as a `TaskFault`'s `code`; the wording repeats the existing `the
  Domain's deadline expired while ...` rows. `velo_nursery_expire` is the
  cancel a deadline makes, beside `velo_nursery_cancel` (the same verb as
  `velo_cgdomain_expire`, which calls it); `velo_task_cancel_code` is the
  reason a cancelled task reads (a noun, as `velo_task_fail_note`'s setter
  names one). Enforcement: review; pinned by test_lang_codegen_error_name
  (125_domain_deadline.velo).
- **R162 — `os.getenv`, `os.environ`, `os.setenv`, `os.unsetenv`, and
  `new_session`'s `env=`, `clear_env=`, `unset_env=` (gitea #1537 S6,
  DEC-OS-1 (a), DEC-OS-13..-15 (a)).** The POSIX and Python spellings (R3),
  as R152's `getcwd`/`chdir` keep theirs, acting on the current session's
  table: `getenv` answers `str | None` (None unset, "" set-and-empty), where
  `sys.getenv` keeps its "" contract; `environ()` is a function, a snapshot,
  not Python's live mapping. `new_session` takes R160's keywords with their
  meaning on a child. Enforcement: review; pinned by test_lang_codegen_os
  (125_os_environment.velo), test_session_env and the `os_sessions` group.
- **R163 — `velo --virtual-time` and `VELO_VIRTUAL_TIME` (gitea #13 S5,
  DEC-TEST-13 (a), DEC-TEST-38..40 (a), ruled by the user 2026-11-30).**
  An option as `cli_options.spec` spells them, the candidate
  testing-dream.md 13 lists; its environment spelling is the spec's derived
  one, which an emitted native binary reads too, the way it reads
  `VELO_CORES`. "virtual time" is the doc's term for the mode, so the C side
  says it too: `velo_clock_set_virtual`, `velo_clock_is_virtual`,
  `velo_clock_virtual_advance_to`, and `velo_clock_host_ns` for the clock
  that is never virtual (the host's, beside the `velo_clock_now_ns` seam). `velo --test`'s summary says `ms virtual`.
  Enforcement: the CLI table; pinned by `emit_exe_virtual_time_*`,
  `emit_exe_test_*virtual_time` and test_timer_sleep.
- **R164 — `base64.Base64Error` and its fields `msg` / `pos` (gitea #1133).**
  The `<Domain>Error` suffix of a checked error struct (`JsonError`,
  `HtmlError`, `SqlParseError`), `Base64` the module's own name in R2
  CapWords. The fields are `JsonError`'s exactly: `msg` names the rule the
  text breaks, `pos` is a 0-based byte offset into it. It replaces
  `b64decode`'s `ValueError(text, 1602)` and the `decode_error_code` const
  that named the code. Enforcement: review; pinned by
  `native_base64_rfc4648`.
- **R165 — `datetime.TzError` and its fields `msg` / `zone` (gitea #1133).**
  The `<Domain>Error` suffix of a checked error struct, `Tz` the prefix the
  module's zone surface already uses (`tzname`, the `tzabbr` field, Python's
  `tzinfo`).
  `zone` is the name asked for, spelled as `in_zone`'s and `to_zone`'s
  parameter; `msg` as in `JsonError`. `in_zone`, `in_zone_us` and
  `DateTime.to_zone` return `DateTime ! TzError`. Enforcement: review;
  pinned by `datetime_zones`, `datetime_to_zone` and their native twins.
- **R166 — `ast.MacroError.pos` (gitea #1133).** The curated `Expr`/`Stmt`
  members' own trailing `pos: List[SourcePos] = []` field, same name, type
  and default: a 0-or-1-element list is the module's optional-struct idiom,
  and a macro passes a reflected node's `pos` straight through. Chosen over
  the `at` the macro-hardening design sketched, which would have been a
  second name for the same thing. Enforcement: review; pinned by
  `error_macro_fail_at_pos` / `error_macro_item_fail_at_pos`.
- **R167 — `@test[deadline=<duration>]` and the failure wording `the test's
  deadline <d> expired` (gitea #13 S4, testing-dream 7 L6 and 8.5).** An R6
  short lowercase keyword repeating `Domain`'s deadline (its first
  argument), as testing-dream 13 lists it; its value is a duration literal,
  the kwarg kind the meta surface calls `duration_keys`. The wording follows
  R161's `the Domain's deadline expired`, naming whose bound it was and its
  spelling as written; the default is 10 s, `None` is none and `0ms` is
  refused (`Domain(0ms)` faults, DEC-TIMEOUT-7 (a)). Enforcement: meta
  (`g_attrs`); pinned by `emit_exe_test_both_deadline`, `emit_exe_test_vm_deadline_json`,
  `emit_exe_test_vm_inner_deadline_await` and
  `test_runner_refuses_a_deadline_that_is_no_duration`.
- **R172 — `@test[memory=<size>, memory_vm=<size>]` and the failure wording
  `the test's memory budget <m> is spent` (gitea #13 S4, DEC-TEST-41 (a),
  DEC-TEST-42 (a), ruled by the user 2026-12-01).** `memory=` repeats
  R141's `Domain(memory=)` keyword and is the native run's budget, the
  backend whose count a budget is written for; `memory_vm=` is the two-word
  R6 key naming the other backend, adjudicated as `emit_cast` was (the
  backend as a suffix). Both take a size literal of at least `1MB`, or `0`
  (unbounded), as Domain's does; there is no default. The wording follows
  R167's and R141's `the Domain's memory budget (<m>) is spent`, naming whose
  budget it was, as written. Enforcement: meta (`g_attrs`), the checker
  (`tc_check_test_task`); pinned by `emit_exe_test_vm_memory`,
  `emit_exe_test_native_memory`, `emit_exe_test_both_memory_json` and
  `emit_exe_test_memory_floor_refused`.
- **R173 — the `velo --test` row `<module>.<task> @facts` (gitea #13 S3,
  DEC-TEST-43 (a), ruled by the user 2026-12-01).** A broken contract is
  reported in the test report's own shape: R148's `<module>.<task>` name
  (`Owner.method` for a method, as `--facts` names it) followed by the
  attribute as written, `@facts`, so the row cannot be mistaken for a test
  of that name; its state is R148's `fail` and its text the compile's
  `@facts[<fact>] does not hold for '<task>': <why>`; a module that does not
  load as a program is the one row `<module>.@facts`. Enforcement: main_test.c (`check_facts`); pinned by
  `emit_exe_test_vm_facts`, `emit_exe_test_both_facts_json` and
  `emit_exe_test_list_no_facts`.
- **R168 — `regex.compile`, `Regex` (`pattern`, `groups`, `search`,
  `search_from`, `fullmatch`), `Match` (`re`, `string`, `pos`, `group`,
  `span`) and `RegexError(msg, pos)` (gitea #1129).** Python's `re`
  spellings (R3): `compile` and `Pattern.pattern`/`.groups`, `Match.re`/
  `.string`/`.pos`/`.group(n)`/`.span(n)`; the type is `Regex`, not Python's
  `Pattern`, after the module. `search_from` is `Pattern.search(text, pos)`
  in the `_from` form `search_span_from` already took (methods take no
  default parameters). No `match` method: `match` is a keyword, and `^`
  anchors. `RegexError` is the `<Domain>Error` suffix with `JsonError`'s
  `msg`/`pos` shape, `pos` the byte offset into the PATTERN, -1 for a group
  number the pattern lacks (DEC-1129-1 (b), ruled by the user: one error
  struct, not JsonPathError's split, not a fault). Enforcement: review; pinned by
  test_lang_codegen_regex_api (126_regex_compile.velo) and test_regex.
- **R169 — `datetime.Zone` and its variants `Naive`, `Fixed(offset_minutes)`,
  `Named(name, abbr, offset_minutes)`; the field `DateTime.zone` (gitea
  #1133, DEC-1133-2 (a)).** R2 CapWords types, one sum in `sim.Effect`'s
  shape. `Naive` is Python's naive/aware word; `Fixed` and `Named`
  say what decides the offset (a number, a zoneinfo name). `offset_minutes`
  is `at_offset`'s parameter, `name` the IANA name `in_zone` was asked for,
  `abbr` what `tzname()` answers. `zone` keeps the field name the old IANA
  string had. It replaces the `offset` sentinel and the `tzabbr`/`zone`
  strings (R165's `tzabbr` is now `Named.abbr`). Enforcement: review; pinned by `native_datetime_zone_sum`.
- **R170 — the `chart` module (gitea #1652 S1; DEC-CHART-1..3 (a), ruled by
  the user 2026-12-01).** Module `chart` (R9: a lowercase single word naming
  the domain, not the output format, since a later slice may rasterize).
  The value `Chart`, its `Series` and the sum `Kind = Line | Bar | Sparkline` (R2, bare nouns
  reached as `chart.Line` as html's are), each kind holding its own option
  (`markers`, `stacked`, `dot`: R5 lowercase nouns, bools without `is_`
  because they are settings, not predicates). The constructors are named as
  the kind, `line`, `bar`, `sparkline` (R3), their options keyword-only
  (R6: `title x_label y_label width height legend`, the `Chart` fields of
  the same names); `render(c) -> str` as html's `render` (R122). `add(name,
  values) -> Chart` chains like `html.Element.add` and over `append` for the
  same reason (velo's `append` returns None). The SVG's theme hooks are CSS
  custom properties `--chart-1`..`--chart-8`, `--chart-fg`, `--chart-axis`,
  `--chart-grid` and the root class `velo-chart`. Enforcement: review;
  pinned by `test_lang_codegen_chart` (132_chart.velo).
- **R171 — `debug.TaskState`, `debug.StopReason`, `debug.ValueKind` and their
  members (gitea #1133, DEC-1133-3 (a)).** R2 CapWords enums with R4
  ALL_CAPS members, each repeating a C enum's values in order (the members
  spelled with explicit values, and `native_debug.c` asserting each C enum's
  last value): `velo_task_report_state_t` (`READY`, `MAILBOX`, `IO`,
  `FUTURE`, `TIMER`, the C names without the prefix),
  `velo_lang_debug_stop_reason_t` (`BREAKPOINT`, `STEP`, `PAUSE`) and
  `velo_lang_value_kind_t` (`NONE`, `INT`, `FLOAT`, `BOOL`, `LIST`,
  `FUTURE`, `STRUCT`, `STR`, `DICT`, `SET`, `CHAN`, `RANGE`, `FILE`,
  `SOCKET`, `FUNC`, `EXTERN`, `ARRAY`, `GEN`: the C names, but `STR` for
  `STRING`, the language's own spelling of the type). These are runtime
  TAGS, not type names: `FUNC` stays although `Func` is a tombstoned type
  name, and `GEN` names the VM's internal generator tag, which a type name
  for generators need not match. `ValueKind` over `LocalKind`: it is the tag
  of a value, which a local holds. The three accessors keep their names and
  return the enum; the int rows are private (`_tasks_state`, `_stop_reason`,
  `_local_kind`). Enforcement: review and the asserts; pinned by the
  `debug_*` codegen cases and `test_shell_ps_velo`.
- **R174 — `velo --facts <module>.<name> --from <importer>` (gitea #1244,
  DEC-1244-1 (a), ruled by the user 2026-12-01).** An option as
  `cli_options.spec` spells them, one short lowercase word, the issue's
  spelling: the program the facts are judged FROM, read as Python's
  `from <module> import` reads, the importer named as any query names a
  module. Not `--in`, which already names a scan's comma-separated roots.
  The answer's module line says it too, `module <m> from <importer>`, and
  the JSON a `"from"` member. Enforcement: the CLI table; pinned by the
  `facts_from_*` query goldens.
- **R175 — `gpu.cuda.CudaSource` (`DRIVER`, `NVRTC`) and the field
  `CudaError.source` (gitea #1133, DEC-1133-6 (a)).** An R2 CapWords enum
  with R4 ALL_CAPS members naming the two libraries whose numbering `code`
  is in: `DRIVER` the CUDA driver API (CUresult, `cu*` calls), `NVRTC`
  NVIDIA's own name for the runtime compiler. `source` says where the code
  came from (as a log record's source does), not `compile`'s `source` text;
  it sits beside `code`, before `message`. velo's own argument checks report
  DRIVER, since their codes are CUresult numbers. Enforcement: review;
  pinned by `cuda_gate.expected` (the GPU gate) and
  `cuda_import_renamed_warns`.
- **R176 — `datasets.Label` (`code`, `name`), the field `Labels.labels` and
  the methods `Labels.code_of(name)` / `Labels.classes()` (gitea #1133,
  DEC-1133-7 (a)).** An R2 CapWords struct, the singular of the existing
  `Labels`; `code` and `name` are the words the old `codes`/`names` lists
  used, in the singular. `Labels.labels` is the one list, a Label per row in
  row order; `label_column` takes it. `code_of` (R3 snake_case, "the code
  of") answers a name's code and fails `DataError` for a name no row has,
  never a -1; `classes` is scikit-learn's word for the distinct labels
  (`LabelEncoder.classes_`), in code order. Typed row decode stays the
  #1126 derive family's. Enforcement: review; pinned by
  `datasets_encode_labels`.
- **R177 — `term.Color` (`Default`, `Indexed(n)`, `Rgb(r, g, b)`),
  `term.KeyCode` (`Char(c)`, `Special(key)`, `FKey(n)`), `term.SpecialKey`,
  `term.Slot` and `term.MouseButton` (gitea #1133, DEC-1133-4 (a)).** R2
  CapWords types; each sum is one in `sim.Effect`'s shape, its variants bare
  nouns reached as `term.Rgb` (as `chart.Line` is). `Default` is the
  terminal's own colour (the SGR word, 39/49, is "default"), `Indexed` the
  palette entry `ColorLevel.INDEXED` and `indexed(n)` already name, `Rgb`
  what `rgb(r, g, b)` built; `indexed`/`rgb` stay as clamping constructors
  (R3, beside `chart.line`). The sixteen named colours (`black` ...
  `bright_white`) become tasks returning `Indexed`: a const cannot hold a
  struct value. `KeyCode` and not the DEC's `Key`, which is the event struct
  `Key(code, mods)`; `Char` holds a `char`; `SpecialKey` is an R4 ALL_CAPS
  enum of the old `key_*` names (`UP` ... `ESC`, `PAGE_UP`); a function key
  is its own variant `FKey(n)`, since an enum member carries no number, and
  not `Fn`, which naming's effects row keeps free for a function-type
  constructor. `Slot` (`STDIN`, `STDOUT`, `STDERR`, values 0..2) replaces
  the `*_slot` consts; `MouseButton` (`NONE`, `LEFT`, `MIDDLE`, `RIGHT`)
  the -1..2 ints. R100's "what stays an int const" no longer holds for any
  of these. Enforcement: review; pinned by the `term_*` codegen cases
  (`test_lang_codegen_term`) and `term_restore`'s `term_keys` row.
- **R178 — `tui.Column` (`width`, `align`), `tui.column(width, align)` and
  `Table.columns`; `int | None` for `hit_test`, `ListView.selected` and
  `Table.selected`; `Table.header: List[Row]` (gitea #1133, DEC-1133-5
  (a)).** `Column` is the R2 CapWords noun for what `widths` and `aligns`
  described in two parallel lists, its fields the singular of those names
  (`width` a `Constraint`, `align` an `Align`, the word the `Align` type
  already takes from its fields); `column` builds one as every tui value has
  its lowercase constructor (R3), `align` defaulting to `LEFT`, which a
  missing `aligns` entry meant. `columns` is the plural field (R5).
  "No selection" and "no hit" are `None` (PEP 604's one optional spelling)
  in place of -1; `header` keeps its name and becomes a list of none or one,
  the ruling's 0-or-1 idiom. Enforcement: review; pinned by the `tui_*`
  codegen cases and the shell's `top` golden.
- **R179 — `subprocess.Exit` (`Exited(code)`, `Signaled(signal)`) and
  `subprocess.ok(c)` (gitea #1133, DEC-1133-8 (a); the name is DEC-OS-11's,
  user 2026-12-01).** R2 CapWords types. `Exit` is what `Completed.status`
  holds, the field keeping its name: one sum, the one os-api S3 grows with
  `TimedOut` and moves `wait`/`call` onto, so there is no `exit` field beside
  it and no `int` kept. The variants are past participles saying how the
  command ended, each one field named for what it carries: `code` (the exit
  code, as `IoError.code`) and `signal` (the signal number, as
  `signals.Signal`'s values; a plain `int`, since a command may die of a
  signal the enum does not name). They are reached as `subprocess.Exited`
  (as `term.Rgb` is). `ok` is a bare predicate (R7's shelf, with
  `path.exists`): "the command exited 0", the common check, as Rust's
  `ExitStatus::success` and Go's `ProcessState.Success`; `is_ok` would read
  as an `@` attribute predicate (R5). `call` and `wait` keep their `int`
  until a sum ok half crosses a sync call into an async task natively
  (SUPERSEDED by R195: they answer `Exit`). Enforcement: review; pinned by `subprocess_signal_death_is_signaled`.
- **R180 — `http.Body` (`Text(text)`, `Bytes(data)`, `Chunks(pieces)`,
  `ChunksBytes(pieces)`, `Pulled(source)`, `PulledBytes(source)`),
  `http.Incomplete(msg)` and `HttpError.pos` (gitea #1133, DEC-1133-9
  (a)).** R2 CapWords types. `Body` is what `Response.body` holds, the field
  keeping its name; each variant names how the body goes on the wire, the
  `Bytes` twins spelled as the module's `_bytes` twins are
  (`response_stream_bytes` builds `ChunksBytes`, `response_source_bytes`
  `PulledBytes`). The fields are the nouns the constructors already took or
  the source protocols already name: `text`, `data` (the `bytes` field's
  word, as `_chunk_frame_bytes(data)`), `pieces` (what the module calls one
  chunk's payload throughout), `source`. `Text` and `Bytes` share their
  names with `html.Text` and `ast.Bytes` (R66); a module's public names are
  reached dotted (R33), and a file importing both bare names one of them by
  module. `Incomplete` is the condition itself, an adjective as the error
  half of `parse_request`'s union reads (`Request ! HttpError |
  Incomplete`); it is not an `*Error` because it is not a failure of the
  request, only too few bytes, and `read_request` never raises it.
  `HttpError.pos`, not the DEC's working name `offset`: a byte offset into
  parsed text is `pos` in `JsonError`, `RegexError`, `HtmlError` and R164's
  `Base64Error`. `EmptySource` is removed: it was the filler of the five
  fields the sum replaces. Enforcement: review; pinned by the http codegen
  cases (`native_http_parse_*`, `native_http_bytes_serialize`).
- **R181 — the placement pin reason `arg-borrow` (gitea #1573, DEC-1573-1
  (b)).** `--why-pinned`'s id for a spawn site that lends a Socket field to
  its child (`spawn f(p.stdout) inside d`). It follows the table's
  `arg-<what the argument is>` shape (`arg-func`, `arg-future`,
  `arg-chan-handle`): the argument is a borrow, which is the word the
  ruling and the docs use for it, and it is kebab-case like every other
  placement id. Enforcement: review; pinned by `test_lang_placement`'s
  `test_spawn_borrow_pins`.
- **R182 — the `color` module: `Color` (`r`, `g`, `b`, `a`), `rgb(r, g, b,
  *, a=255)` and `hex(text)` (gitea #1691, css S1a).** DEC-CSS-27 (a),
  ruled by the user 2026-11-27, rules the module `color`, `color.Color` and
  the later `contrast`/`has_contrast`/`composite`/`simulate`/`delta_e`;
  `color.rgb`, `color.hex` and the field names are vetted HERE, not
  user-ruled. Module `color` (R9, CSS's own spelling over `colour`, as
  ruled). `Color` is the R2 noun the design names (§2.1), its fields the
  CSS channel letters, alpha last and defaulting to 255 (opaque). It
  clashes with `term.Color` by name: `from term import Color` and `from
  color import Color` cannot stand in one file, so import a module.
  `rgb` is `term.rgb`'s word (R177) and CSS's function name, its alpha
  keyword-only (R6). Unlike `term.rgb` it FAULTS outside 0..255 rather
  than clamping: a builder error is the programmer's and faults
  (docs/css-design.md §2.2), and a clamped colour would make a check measure
  something other than what was written. `hex` is CSS's word for the
  notation. DEC-CSS-27's `css.rgb` and `css.hex` will be thin forwarders
  to these two, one spelling per module. A named departure from R43/R44
  (avoid a builtin's name, since `from m import x` shadows it for the whole
  file), taken because `hex` is CSS's own word and `css.hex` is ruled: it
  shadows the builtin `hex()` only
  inside the module, whose body never calls the builtin; `color.hex` and a
  plain `hex(255)` in one program are pinned. A `from color import hex`
  would shadow the builtin in the importing file, so import the module.
  Enforcement: review; pinned by `test_lang_codegen_color`
  (139_color.velo).
- **R183 — the `css` module: its value types, builder and `render` (gitea
  #1691, css S1a; DEC-CSS-1/-2/-27 (a), ruled by the user 2026-11-27).**
  Module `css` (R9). The R2 types are the design's (§2.1): `Stylesheet`
  (`items`, `text`), `Item = Rule | Media`, `Media` (`query`, `rules`),
  `MediaQuery`, `Rule` (`selectors`, `decls`), `Selector` (`parts`,
  `combinators`), `Compound` (`tag`, `ids`, `classes`, `attrs`, `pseudos`,
  `element`), `Combinator`, `AttrSel` (`name`, `value: str | None`, R178's
  optional), `Pseudo` (`name`, `arg`), `Decl` (`prop`, `value`,
  `important`), `Value`, `Keyword` (`name`), `Length` (`n`, `unit`), `Unit`,
  `Percent` (`n`), `Number` (`n`), `Quoted` (`text`), `VarRef` (`name`),
  `Values` (`items`, `comma`). The fields not spelled by the design are
  NEW: `MediaQuery`'s `feature` and `value` (one feature, CSS's own word),
  `AttrSel`/`Pseudo`'s, `Keyword.name`, the `n` of the numeric values (as
  `Length.n` in §2.1), `Quoted.text`, `VarRef.name` and `Values.comma`.
  R4 members, NEW: `Combinator.DESCENDANT`, `CHILD`, `NEXT_SIBLING`,
  `SUBSEQUENT_SIBLING` (the CSS Selectors 4 names of the four combinators);
  `Unit.PX EM REM VH VW VMIN VMAX CH EX` (the CSS units, a length's only).
  The R3 tasks ruled by DEC-CSS-27: `sheet`, `rule`, `decl`, `px`, `rem`,
  `rgb`, `hex`, `ident`, `string`, `render`. NEW, not in the ruling:
  `media(feature, value, rules)` (the at-rule's own word, the builder twin
  of `Media` as `rule` is of `Rule`); `em`, `percent`, `number` (the unit or
  value they build, beside the ruled `px`/`rem`); `var(name)` (CSS's own
  function name for a `VarRef`: `var` is no velo keyword, and `css.var`
  is always dotted); `values(items, *, comma=False)` (the builder of
  `Values`; `comma` R6 keyword-only); and `decl`'s keyword-only
  `important=False` (the `Decl` field, CSS's `!important`). `rgb` and `hex`
  return `color.Color` (R182) and shadow nothing outside the module.
  Deferred to S1, not shipped: `Call`, `LengthPercentage`, `CssError`,
  `Style`, `render_style`, `parse`, `literal`, `color_value`,
  `length_value`. Enforcement: review; pinned by `test_lang_codegen_css`
  (140_css.velo).
- **R184 — the `gpu.metal` module, `MetalError` / `MetalSource` and the
  shim's `velo_metal_*` (gitea #1429, DEC-METAL-1 (a)).** `metal` is R9's
  `gpu` family rule (the vendor API's own lowercase name, beside `gpu.cuda`).
  Its surface takes R90's cuda names (`is_available`, `open_device` /
  `close_device`, `compile` / `unload`, `alloc` / `free_buffer`, `upload` /
  `download`, `args` + `Args.buffer/i32/f32`, `launch`; structs `Device` /
  `Kernel` / `Buffer` / `Args`), with `alloc` / `upload` taking the `Device`
  (a Metal buffer is made on a device; there is no current context);
  `Kernel.max_threads` is Metal's
  `maxTotalThreadsPerThreadgroup` in R3 snake case. `MetalError` (`code`,
  `source`, `message`) and the R2 enum `MetalSource` (`METAL` an NSError from
  the framework, `VELO` the binding's own check) mirror R175's
  `CudaError` / `CudaSource`. The opaque handles are named for what they hold
  (`DeviceHandle`, `KernelHandle`, `BufferHandle`; `Encoder`, Metal's word
  for a dispatch being encoded). C side: `include/velo/metal.h`,
  `velo_metal_<object>_<verb>` with the create / destroy policy
  (`device_create`, `kernel_create`, `buffer_create`, `dispatch_create`),
  `device_count`, `buffer_write` / `buffer_read`, `dispatch_set_<type>` and
  `dispatch_run`. Enforcement: review; pinned by `metal_gate` and
  `lang_example_metal_hello_no_gpu`.
- **R185 — the `gpu.opencl` module (gitea #1698, names vetted by main
  2026-12-01).** Module `gpu.opencl` (R9's `gpu` family, the `gpu.cuda` /
  `gpu.metal` twin). `OpenclError` (`code`, `source`, `message`) and
  `OpenclSource` (`OPENCL`, `VELO`): R2 CapWords spelled `Opencl` by the
  `JsonError` / `HttpError` / `CudaError` precedent, the `MetalError` /
  `MetalSource` shape (`code` is OpenCL's negative cl_int under `OPENCL`,
  velo's own 1/2/3 under `VELO`). `Device` (`ordinal`, `name`, `platform`,
  `id`, `context`, `queue`), `Kernel` (`program`, `handle`, `queue`),
  `Buffer` (`handle`, `count`, `queue`) and `Args` (`kinds`, `ints`,
  `floats`, `buffers`; methods `buffer(b)`, `i32(v)`, `f32(v)`), metal's
  Args exactly. The R3 tasks are cuda's and metal's: `is_available`,
  `open_device(ordinal)`, `close_device`, `compile(d, source, name)`,
  `unload`, `alloc(d, count)`, `free_buffer`, `upload(d, a)`,
  `download(b, out)`, `args`, `launch(k, grid, block, a)`. NEW, with no
  cuda or metal twin: `device_count()`, the number of devices
  `open_device` numbers (GPUs first across platforms, then the rest). The
  opaque `@extern` handle types are public as cuda's are: `PlatformId`,
  `DeviceId`, `ContextHandle`, `QueueHandle`, `ProgramHandle`,
  `KernelHandle`, `MemHandle`, `ContextProps`, `Events`,
  `DeviceList`, `SizeOut`, `NoData`, `ArgBlock`, `Cell`. Enforcement:
  review; pinned by `opencl_gate.expected` (the GPU gate) and
  `lang_example_opencl_hello_no_gpu`.
- **R186 — bytes <-> Array: `to_le_bytes`, `from_le_bytes`, `fs.read_into`,
  and `write(f, b)` (gitea #1709).** `a.to_le_bytes() -> bytes` and
  `Array[fmt].from_le_bytes(b) -> Array[fmt]` are Rust's `to_le_bytes` /
  `from_le_bytes` (R3 borrows; `le` is that family's own word for
  little-endian, kept rather than spelled out). Both are named by their
  receiver, as the tensor kernels are, because they take an Array of ANY
  storage format, which no velo signature can spell. **`from_le_bytes` is
  Array's FIRST static method**: a call on the bracketed type itself
  (`Array[F32].from_le_bytes(b)`). The bracket names the format only, and
  every other static name on `Array` is refused. `fs.read_into(f, pos, a) ->
  int ! IoError` is a velo-original name of the `read_at` / `write_at`
  family (DEC-FILE-34: the File, the position, then the payload), R3
  snake_case; its meaning follows Python's `readinto`, but the spelling is
  not borrowed. Its answer is the bytes stored. It is a
  declared `fs` `@native` row whose call the checker types by the row.
  `write(f, s)` now takes a str or bytes (the DEC-B-7 alternative for the
  write side, where one runtime path serves both). The C side:
  `velo/lang/bytesconv.h` (`velo_bytesconv_*`), cgarray.h's
  `velo_cgarray_to_le_bytes` / `velo_cgarray_from_le_bytes`, and
  `velo_fslang_read_into`. Enforcement: review; pinned by
  `test_lang_codegen_bytesconv` (141_bytesconv.velo) and `test_bytesconv`.
- **R188 — the `safetensors` module: `load`, `save`, `max_header_bytes`,
  `SafetensorsError`, `Safetensors`, the flat kinds and `FlatTensor`
  (gitea #1707, docs/safetensors-design.md).** All NEW; none of these
  names was ruled by the user. `safetensors` follows R9: one lowercase word,
  the format's own name. It is flat because `model.safetensors` cannot sit
  beside `model.velo` (DEC-PKG-3) and a single-member package is refused.
  `load(path)` / `save(path, st)` are `model`'s verbs (R42).
  `max_header_bytes` is `http`'s constant name, applied to this format's
  header bound. `SafetensorsError(msg, pos)` takes the established `*Error`
  suffix, with `JsonError`'s `pos`, a byte offset. `Safetensors` (fields
  `tensors`, `metadata`; methods `matrix`, `vector`) is the Rust crate's
  `SafeTensors` respelled, so that the module uses one capitalization
  (`safetensors` / `Safetensors` / `SafetensorsError`, the `Json`/`Http`
  precedent). The flat kinds `FlatF32` / `FlatF16` / `FlatBF16` /
  `FlatF64` / `FlatI64` (fields `data`, `shape`) and their sum `FlatTensor`
  say "flat" rather than `TensorF32`, which would read as the builtin
  `Tensor[F32]`. The dtype suffix takes R12's spelling. `matrix` / `vector`
  are nouns for what they return (R5). Enforcement: review; pinned by
  `test_lang_codegen_safetensors` (143_safetensors.velo).

- **R189 — `fs.remove_tree`, `fs.walk`, `fs.glob` (gitea #1506 T1,
  DEC-FILE-35..37, ruled by the user 2026-11-26).** `remove_tree(p)` pairs
  with R142's `remove_file` / `remove_dir`: the verb, then what it removes
  (a whole tree), rather than Go's `RemoveAll`, Rust's `remove_dir_all` or
  Python's `rmtree` (a contraction, R3). `walk(p) -> List[Entry]` is
  Python's `os.walk` and Go's `filepath.Walk` verb, eager (DEC-FILE-36),
  reusing R139's `Entry` with `name` relative to `p`. `glob(pattern) ->
  List[str]` is the shell's and Python's word for the pattern expansion.
  Each is a free function over `str` paths (R11) answering `T ! IoError`.
  The lexical matcher DEC-FILE-37 named `path.match` is R194's
  `path.fullmatch`. Enforcement:
  review; pinned by test_lang_codegen_file_api (fs_tree_calls).

- **R190 — `fs.lock`, `fs.try_lock`, `fs.unlock` (gitea #1506 L1,
  DEC-FILE-38 (a), ruled by the user 2026-11-26).** One verb pair and its
  non-waiting twin, with a `shared=False` keyword for the kind rather than
  Rust's five names (`lock_shared`, `try_lock_shared`, ...): section 3's
  keywords over a builder. `try_` is the established prefix for the
  non-blocking form (Rust's `try_lock`, C++'s `try_lock`), answering
  `bool` (taken or not) rather than an IoError for "busy", since a busy
  lock is an expected outcome, not a failure. Free functions over a `File`
  (R11). Enforcement: review; pinned by test_lang_codegen_file_api
  (fs_lock_files).

- **R191 — `fs.map_file`, `fs.unmap` (gitea #1506 M1, DEC-FILE-39 (a),
  ruled by the user 2026-11-26).** A mapping is a property of the File,
  not a value of its own: no `FileMap` type (DEC-FILE-39 (b)) and no
  handle, so two names. `map_file` rather than `map`, which is the
  higher-order verb (`map(fn, xs)`) and would read as one over a File;
  `unmap` is its plain inverse, as `unlock` is `lock`'s. A `writable=False`
  keyword (section 3) rather than a twin. Free functions over a `File`
  (R11). When #123 lands, the zero-copy view is a third name
  (`map_bytes`), not a change to these. Enforcement: review; pinned by
  test_lang_codegen_file_api (fs_map_files).

- **R192 — `fs.temp_dir`, `fs.make_temp_dir`, `fs.make_temp_file`,
  `path.home`, `path.absolute` (gitea #1506 F6a, DEC-FILE-20 and -22,
  ruled by the user 2026-11-26).** `temp_dir` is the noun query (Python's
  `gettempdir` less its `get`, R7); `make_temp_dir` and `make_temp_file`
  pair with `make_dir` (R142) and answer a path, not a File (DEC-FILE-20:
  a path composes with `open`), with a `prefix="velo"` keyword (section 3).
  Not `mkdtemp`/`mkstemp`: the C names, which also differ in what they
  answer. `home` and `absolute` are pathlib's words; `absolute` stays in
  `path` because it is lexical, while the disk-reading `resolve` is `fs`'s
  (DEC-FILE-22). Free functions (R11). Enforcement: review; pinned by
  test_lang_codegen_file_api (fs_temp_calls, path_home_absolute).

- **R193 — `fs.chmod`, `fs.readlink`, `fs.disk_free`, `fs.resolve`
  (gitea #1506 F6b, DEC-FILE-18, -21 and -22, ruled by the user
  2026-11-26).** `chmod(p, perm)` and `readlink(p)` are R3 borrows of
  one-to-one POSIX calls (pathlib spells `readlink` too), not the spelled-out
  `set_perm` (an R7 setter wanting a `perm(p)` getter beside it) or
  `read_link` (#1386's working name); `chmod`'s `perm` is the word `open`,
  `make_dir` and `Stat` already use. `disk_free(p)` names the quantity
  (#1386's working name), not `free_space`. `resolve(p)` is pathlib's word
  for the disk-reading canonical path and lives in `fs`, beside the lexical
  `path.absolute` (DEC-FILE-22), answering a `path.Path` as `absolute`
  does. Free functions over a `str` path (R11). Enforcement: review; pinned
  by test_lang_codegen_file_api (fs_path_queries).

- **R194 — `path.fullmatch(pattern, name)` (gitea #1506, DEC-FILE-50
  (b), ruled by the user 2026-12-02).** The glob matcher DEC-FILE-37 named
  `path.match(name, pattern)`, which cannot be declared: `match` is a hard
  keyword. `fullmatch` is `regex`'s word and argument order (the pattern
  first), with its whole-text meaning: every component of `name` is
  matched, so one predicate vocabulary serves both modules. Not
  `glob_match` (a new word for an old idea) and not `fnmatch` (the C
  borrow). A free function in `path`, since it reads no disk (R11).
  Enforcement: review; pinned by test_lang_codegen_file_api
  (path_fullmatch).

- **R195 — `subprocess.run`/`call`'s `run_timeout=`, `subprocess.TimedOut`,
  and `wait`/`call` answering `Exit` (gitea #1537 S3, DEC-OS-10 (a),
  DEC-OS-11 (a)).** `run_timeout: int = 0` is a keyword in milliseconds
  (0 = none; type and 0 SUPERSEDED by R210: `int | None = None`, 0 and a
  negative value fault), R52's and R60's shape for a declared module parameter named for
  what it bounds (`read_timeout`, `drain_timeout`), here the whole run:
  `timeout` is a hard keyword a velo task cannot declare (R52), and
  `timeout_ms` would put the unit in the name where no other duration keyword
  does. It is on `run` and `call`, not `start`, which returns before the
  command ends. `TimedOut` is the third `Exit` variant (R179), a past
  participle saying how the command ended, with no field (it never ran to a
  status of its own); `Completed.status` and `call`'s answer hold it.
  `wait(p)` and `call(args)` answer `Exit ! IoError`, completing R179's
  move: no `int` is kept. Enforcement: review; pinned by
  test_lang_codegen_subprocess (subprocess_run_timeout_*).

- **R196 — the `xml` module (gitea #297, docs/xml-design.md DEC-XML-1
  (a), DEC-XML-17 (a), ruled by the user 2026-12-02).** One module `xml`
  (R9: the format's and Python's name), one API, not a package. X0
  registers `Xml`, `Element`, `Attr`, `Text`, `Comment`, `Pi`, `XmlError`,
  `parse` (keywords `max_depth`, `comments`, `ignore_space`) and the
  `Element` methods `elements`, `find`, `find_all`, `attribute`,
  `text_content`; X1 the path accessors `get`, `get_all`, `get_str`,
  `get_int`, `get_float`, `get_bool` and `XmlPathError` (json's R116
  family and meaning; `get_all`, DEC-XML-1's name, reads the elements a
  step matches, where json's `get_arr` reads an array); X2 the builder
  tasks `element` (keyword `ns`), `text`, `cdata`, `comment`, `pi`,
  `render` (keywords `indent`, `declaration`, `max_depth`) and the
  `Element` methods `attr`, `declare`, `text`, `add`, `extend` (html's
  R122 builder words; `declare` the Namespaces spec's verb); X3 the pull
  reader (DEC-XML-6 (a)): `reader` (keyword `max_depth`), `feed_reader`
  (keywords `max_depth`, `max_token`, DEC-XML-14's bound), `XmlReader` with
  the methods `next`, `feed`, `finish` (Go's Decoder, StAX and expat's
  words), and the events `Event`, `StartElement`, `EndElement`,
  `NeedInput`, `EndOfInput` (`Text`, `Comment` and `Pi` are the tree's
  own); X4 the streaming writer: `writer` (keywords `indent`,
  `declaration`, `max_depth`, render's) and `XmlWriter` with the methods
  `start`, `declare`, `attr`, `text`, `node`, `end`, `close` (section
  4.2's words; `declare` the builder's; `start` and `attr` take Clark
  names, DEC-XML-17 (a); `close` ends the document and leaves the File
  open, as Go's Encoder.Close does); the rest of DEC-XML-1's list joins
  this row as its slice lands. `Element`, `Text`,
  `Attr` repeat `html`'s nouns inside their own module (R122's
  reasoning); `Pi` is the spec's abbreviation. `find` is
  ElementTree's, `find_all` BeautifulSoup's spelling of ElementTree's
  `findall`, the words split as R3 spells them. `attribute`, not
  ElementTree's `get` (which `xml.get(e, path)` takes with `json`'s
  meaning, R116); `text_content` (the DOM's word), since `text` is the
  builder's verb. A query name is a local name, `{uri}name` or `{}name`
  (Clark notation, DEC-XML-17: methods take no keyword defaults, so no
  `ns=` keyword); for the same reason `attr` takes a namespaced
  attribute as `{uri}prefix:name`. Enforcement: review; pinned by test_lang_codegen_xml.

- **R197 — `model.save` writes `.safetensors`; `model.load` reads both; the
  `.vtm` helpers (gitea #109, classifier port; DEC-CLS-2 amended).** `save`
  and `load` keep their names and signatures; `save` now writes a safetensors
  file and `load` detects the format (the `.vtm` text magic `velo-model-1`
  against a safetensors header). `save_vtm` is the one new public name, kept
  because the lang cases that corrupt a text model must write one (R3's
  `<verb>_<format>`); the readers `_load_vtm` and `_load_safetensors` are
  private, `load` dispatches. Enforcement: review; pinned by the
  `model_*` cases in tests/lang_cases/codegen/13_autograd_models.velo and
  147_model_formats.velo.

- **R198 — `case V as v` binds a sum variant by identity (gitea #1779,
  approved by the user 2026-12-02).** Over a sum subject, `case V as v:`
  names a struct variant `V` of the subject's sum and binds the matched
  object itself under `v` at the type `V`. It reuses the refinement
  pattern's `<Type> as <name>` spelling (and Python's `case ... as name`):
  `as` is the language's one word for "bind what matched", and both forms
  narrow a value to a named type. No new keyword, no `isinstance`-style
  call. Enforcement: review; pinned by test_lang_typecheck_variant_patterns
  and test_lang_codegen_match (match_variant_as_*).

- **R199 — the `svg` module, S1 core (gitea #1923, docs/svg-design.md
  DEC-SVG-1 (a), ruled by the user 2026-12-04).** Module `svg` (R9: the
  format's own name, as `xml`, `css`, `json`). The R2 types of the S1 core:
  `Svg` (the document, the root element's name; fields `width`, `height`,
  `children`, `classes`, `view_box`, `title`, `desc`, `style`, `id`,
  `decorative`, `precision`), `ViewBox` (`x`, `y`, `width`, `height`),
  `Node` (`shape`, `children`, `classes`, `transform`, `dash`, `id`,
  `fill`, `stroke`, `stroke_width`, `opacity`, `fill_opacity`,
  `stroke_opacity`, `linecap`, `linejoin`, `title`), `Shape`, `Group`,
  `Rect`, `Circle`, `Ellipse`, `Line`, `Polyline`, `Polygon`, `Text`,
  `TSpan`, `Chars` (`s`), `Point`, `Paint`, `NoPaint`, `CurrentColor`,
  `Transform`, `Translate`, `Scale`, `Rotate`, `SkewX`, `SkewY`, `Matrix`
  (SVG's element and transform-function names in CapWords; the geometry
  fields are the SVG attributes' own names, R5), and the R4 enums `Anchor`
  (`START MIDDLE END`), `Baseline` (`AUTO ALPHABETIC MIDDLE CENTRAL HANGING
  MATHEMATICAL IDEOGRAPHIC TEXT_TOP TEXT_BOTTOM`: the `dominant-baseline`
  keywords), `LineCap` (`BUTT ROUND SQUARE`), `LineJoin` (`MITER ROUND
  BEVEL`). The R3 tasks: `document` (keywords `title`, `desc`, `view_box`,
  `precision`), `group` (for `g`), `rect` (keywords `rx`, `ry`), `circle`,
  `ellipse`, `line`, `polyline`, `polygon`, `text` (keywords `anchor`,
  `baseline`), `tspan`, `to_xml`, `render` (keywords `indent`,
  `declaration`, xml's). The chaining methods (R122, `mut self`) on `Node`:
  `add`, `extend`, `id`, `cls` (html's), `fill`, `stroke`, `stroke_width`,
  `opacity`, `fill_opacity`, `stroke_opacity`, `linecap`, `linejoin`,
  `dash`, `transform`, `title`, each named as the field it sets or appends
  to; on `Svg` `add`, `extend`, `id`, `cls`. The bare setters depart from
  R7's `set_<x>` as R122's `cls`/`id`/`attr` do (builder methods that chain;
  a field and a method of one name coexist on both backends); `decorative`
  takes no `is_` (R170: a setting, not a predicate). NEW beyond the design's
  list: `Baseline`'s members (the design names the enum only) and `text`'s
  keyword `baseline`.
  S2 (gitea #1924) adds `Path` (`d`), `PathData` (`segs`) with the verbs
  `move_to`, `move_by`, `line_to`, `line_by`, `curve_to`, `curve_by`,
  `quad_to`, `quad_by`, `arc_to`, `arc_by`, `close` (the Rust crate's
  `_to`/`_by`, canvas's words), `Seg`, `MoveTo`, `LineTo`, `CurveTo`,
  `QuadTo`, `ArcTo` (`rx`, `ry`, `rotation`, `large`, `sweep`: SVG's arc
  parameters, the flags without `_arc`/`_flag`), `Close` (each but `Close`
  with `relative`), `Use` (`ref`, `x`, `y`), `Ref` (`id`), `Def`,
  `LinearGradient`, `RadialGradient` (SVG's attribute names as fields, plus
  `stops`, `units`), `Stop` (`offset`, `color`), `ClipPath` (`id`,
  `children`), the R4 enum `GradientUnits` (`BOUNDING_BOX`,
  `USER_SPACE_ON_USE`: SVG's `objectBoundingBox`/`userSpaceOnUse`, the first
  shortened to the CSS box word), `Node.clip` (field and method),
  `Svg.defs`, `Svg.id_prefix` (NEW after the rulings, docs/svg-design.md
  2.4: inline documents share a page's ids), and the tasks `path`,
  `path_data`, `use` (SVG's element names). S3 (gitea #1925) adds
  `to_html` (the R3 task beside `to_xml`, named for the module whose
  `Element` it returns) and `chars` (DEC-SVG-10 (a): the builder of a
  `Chars` run, named for its type as `text` and `tspan` are; the
  homonym of `str.chars()` is module-qualified, `svg.chars(s)`, so the
  two never meet unqualified but under a `from svg import`). The rest
  of DEC-SVG-1's names (`Custom`, `custom`) join this row with S4.
  Enforcement: review; pinned by `test_lang_codegen_svg` (163_svg.velo,
  164_svg_defs.velo, 165_svg_html.velo).

The rulings from R200 on continue in [naming-rulings-2.md](naming-rulings-2.md).
