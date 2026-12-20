<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# velofmt — the gap log

velofmt (`apps-velo/velofmt.velo`) is the self-hosting rehearsal: a real velo
app shaped like the compiler backend (tree/text/dispatch work), built to find
the language gaps the backend port would hit — early and small. This file is
the running record. Each entry says what was hit, how velofmt worked around
it, and what closing it would take.

## Slice 1 (the lexer + token dump) — 2026-07-24

**G1. RETRACTED (2026-07-24, same day).** Slice 1 was designed around
"`List[Struct]` does not lower natively", taken from `cg_ctype_t`'s doc
comment — which was long stale. Probed: `List[Token]` (struct with str
fields) lowers natively end to end — literal, append, index, index-assign,
`for`-in, `len`, passing to and returning from tasks — with VM/native
parity; the capability landed with the native generic/nested containers
work (8d186f0), and `List[Point]` parity cases already pin the local
shapes. The comment is fixed, and `token_list_roundtrip` now pins the
task-crossing shape slice 2 needs. Slice 1's streaming design stands as
built, but it was a choice, not a necessity. **Slice 2 is NOT blocked.**
*The durable lesson: a gap entry must cite a PROBE, not a comment — stale
prose upstream cost a real design detour here.*

**G2. CLOSED (2026-07-24).** No statement continuation existed: the lexer
emitted NEWLINE on every physical line, so a wrapped call or multi-line
literal was a syntax error (the 41-entry keyword set was 41 `.add` calls).
Closed with Python-style implicit joining, exactly the sketch: the lexer
(BOTH of them — lexer.c and veloscan.velo, kept in lockstep by the parity
gate) tracks bracket depth; inside an unclosed `([{` no NEWLINE is emitted
and continuation-line indentation is free-form (no indent rules, no
INDENT/DEDENT). The parser needed zero changes — it sees one logical line —
and neither backend is touched. Pinned by four lexer unit tests + the
`multiline_literals` parity case + SELF-PINNING: veloscan's own `keywords()`
is now a multiline literal (41 lines → 10), so parity and round-trip
exercise joining on every run. Documented in docs/lang/README.md ("Lines
and layout"). The trailing-comma residue is CLOSED same day: dict/set and
tuple literals turned out to accept one already (including `(5,)` as the
one-element tuple), and the twelve remaining element-list sites (list
literals, call args, params, patterns, type args, meta args) now share the
same in-parser idiom — pinned by `trailing_commas` (parity) +
`test_trailing_commas_accepted` / `test_malformed_commas_rejected`
(parser; bare/doubled/leading commas still reject). Also noted: the
reprinter reconstructs continuation lines from token columns, so a TAB-led
continuation comes back as spaces — correct formatter normalization, but it
means a tab-led continuation can never live in the round-trip corpus (it
would fail the identity gate by design), so that shape stays pinned by the
C-side unit test alone.

**G3. CLOSED (2026-07-24).** Whole-file `read(f)` declined natively — the
gate had no arm for `read` as an expression; nothing in `examples/` ever
read a whole file, so the 54/54 metric never saw it. Closed the backend
way ("add the native capability"): a `read` arm in `native_expr_ok` +
emitter + `velo_cg_read` in cgfile.h (drive to EOF, `take_rest`, one
buffer-aliasing `velo_cgstr` — the VM's exact semantics). Pinned by
`read_whole_file` + `read_stdin_eof`; velofmt now reads stdin byte-exact
(the interim `lines()` rejoin synthesized a trailing newline — fatal for a
formatter's round-trip, so this close was a slice-2 prerequisite).
Residue CLOSED (2026-07-24 gap-cleanup slice): `readline(f)` lowers
natively too — `velo_cg_readline` (need_line drive + take_line, so an
interactive stream is not slurped; newline excluded, "" at EOF), pinned by
`readline_native` (line-by-line, cursor shared with read(), EOF).

**G4. RETRACTED (2026-07-24, same day) — same stale-comment source as G1.**
Probed: `Dict[str,str]` (literal, insert, membership, index, len) lowers
natively (by-pointer dict values landed in 1f8999a). The `Set[str]` keyword
table in slice 1 stands as built — it is the right structure anyway since
the kind names are mechanical — but nothing forced it.

**Bugs in the C side found by slice 1** (fixed + pinned as it landed):
- The fallible-latch entry guard emitted `return 0;` inside a **void** helper
  — an ISO C constraint violation (`-pedantic-errors` rejects it). No parity
  case had a `-> None` helper in a fallible program. Fixed in codegen.c;
  pinned by `void_helper_entry_guard`. The structurally identical protocol-
  dispatch sites (default arm + case arms) were guarded too, defensively:
  only *protocol* void method dispatch remains gate-blocked
  (`call_returns_void` declines protocol receivers; concrete void method
  calls lower since G6 closed), so those guards have no reachable pin until
  that opens.
- `velo_token_kind_name` had no rows for `KW_LAMBDA` / `KW_MATCH` (returned
  `"?"`). Surfaced by the parity dump; fixed in token.c, pinned by
  `test_every_kind_has_a_name`.

**G6. CLOSED (2026-07-24) — and REDIAGNOSED in the process.** The
slice-1.5 entry blamed `self.<field>` assignment; instrumenting the gate
showed that assignment was native all along — the real blocker was the
**void method call**: `c.set7()` on a `-> None` method failed the
value-type gate because `call_returns_void` recognized only plain task
calls. Since a self-mutating `-> None` method is the natural OO shape, the
probes hit the two confounded (an int-returning self-mutating method was
already native). Closed by extending `call_returns_void` to
concrete-receiver method calls (resolve via `expr_struct` + `method_of`,
void iff the method returns None); the emitter needed nothing — the
method-call expression path and the void-helper entry guard were already
correct, and the earlier "defensive" void-dispatch guards are now on a
live path. Pinned by `void_method_call` (void + value-returning mutating
methods side by side; caller-visible mutation through `struct … *self`).
Residue: a PROTOCOL receiver's void method still declines. *(Closed by
gitea #600: `call_returns_void` gained the protocol arm; the guarded void
dispatch is live, pinned by `protocol_void_method_through_field` and
`protocol_void_method_none_receiver_faults`.)*
*Second edition of the probe lesson: a probe isolates only what it varies
— both G6 probes varied mutation AND voidness together, and the wrong one
got the blame. Instrument the gate before writing the diagnosis.*

**G7. CLOSED (2026-07-24).** String-literal `match` patterns had no native
arm (`case "->":` ran on the VM only). Closed exactly per the sketch: a
CT_STRING subject in the match gate + `native_str_pattern_ok`
(literal / or-pattern / wildcard / guard; a CAPTURE is refused for the same
mistyped-local reason as the enum arm) and the emitter pair
`lower_str_pattern_cond` / `lower_str_match_arm` comparing by value via
`velo_cgstr_eq`. Pinned by `match_on_strings` (every arm class, both
backends) and SELF-PINNED: veloscan's `two_char_op` and `one_char_op` are
now `match` statements in the parity corpus — the modern form the dream
study wanted, closing the second half of the "why is this an if-chain"
question (const aggregates closed the first).

**D3b (dream study). CLOSED (2026-07-24): const aggregates.** A
list/set/dict/tuple literal of constant elements is a constant value —
folded per use as the literal (the existing scalar-const model extended, no
backend work), with mutation through the const name rejected pre-fold and
cross-module `from X import CONST` working. veloscan's `KEYWORDS` is now a
module-level multiline `const Set[str]` — the shape all three language
slices (joining, trailing commas, const aggregates) combined to enable, and
it is in the parity corpus, so both lexers pin it on every run. Pinned by
`const_aggregates` (parity) + `test_tc_const_aggregates` (checker,
positive/negative); the old `error_const_container` pin of the rejection is
explicitly REVERSED in place. Cost model documented in the README: a use
constructs a fresh value — bind to a local outside hot loops. Residue: the
`two_char_op`/`OPS` dict-table rewrite still waits on G7 (a per-call const
fold in a hot path would thrash; `match` on strings is the right form).

**G5. CLOSED (2026-07-24).** `velo --quiet-result prog.velo` suppresses
the result print and returns main's result as the process exit status
(int/bool masked to the OS's 0-255; float/None exit 0) — a filter-style
program owns its stdout. All three velofmt harnesses now run under it and
dropped their `sed '$d'` result-line stripping, which is also the pin:
reverting the flag fails every velofmt ctest.

**Friction notes (not gaps):** no argv access (stdin/stdout only — fine for
a formatter, limiting for tools generally).

## Slice 2 (the identity reprinter) — 2026-07-24

velofmt split into three files: `veloscan.velo` (the shared lexer module,
now returning `List[Token]` with the C lexer's list contract — tokens up to
an error, then ERROR, then EOF, with raise/except as lex-internal control
flow), `velodump.velo` (the token dump; the parity gate now runs it), and
`velofmt.velo` (the reprinter: each lexeme placed at its recorded line:col,
gaps filled with newlines and spaces). Round-trip pinned by
`velofmt_roundtrip` (ctest): byte-identity over every cleanly-lexing corpus
file, refusal on the lex-error fixtures. Deliberate normalizations: a
whitespace-only line comes back empty, trailing whitespace is dropped, CRLF
comes back LF, a missing final newline is added, trailing blank lines are
trimmed.

**Bug #3 in the C backend, found by veloscan going native:** a `raise`
inside a **void** task unwound with `return 0;` — the same ISO C violation
class as the entry guard (bug #1) and the dispatch arms, at its third site.
`scan()` was the first void task with raise sites anywhere in the corpus.
Fixed in `lower_native_raise`, pinned by `void_task_raises`.

**G8. CLOSED (2026-07-24) — and the first diagnosis was one level off:**
the CHECKER resolved dotted except types all along (ty_from_annotation);
the failure was the VM COMPILER re-resolving the clause by flat name
(struct_lookup cannot see a module member) — the C backend's gate was
already rtype-based and fine. Closed by reading the checker's recorded
rtype->sdecl in the VM compiler's except arm, flat scan kept as the
checker-less fallback. Pinned by `test_vm_dotted_except_type` (a real
two-module fixture, runs the VM).

**Feature notes:** mutated parameters must be declared `mut`
(`task scan(…, mut toks: List[Token])`) — the checker enforces it and the
native path lowers it (mutation through the by-pointer list is
caller-visible); `from X import` names work where dotted `except` does not.
`tools/count_native.sh` now skips main-less `.velo` files: a module's
nativeness is enforced through every app that imports it.

## Slice 3 (the first formatting rules) — 2026-07-24

The reprinter gains its first deliberate LAYOUT rules, chosen so the
canonical corpus is already conformant (identity stays 65/65): **R1** a run
of blank lines is capped at two (the corpus maximum); **R2** leading blank
lines are dropped. Together with the inherent normalizations (trailing
whitespace, CRLF→LF, whitespace-only lines, exactly one final newline,
trailing blanks) these are now PINNED, not just documented:
`tests/fmt_cases/` holds non-canonical input/expected pairs and
`velofmt_rules` (ctest, tools/velofmt_rules.sh) asserts exact output AND
idempotence on each — the fixtures live outside the parity/roundtrip corpus
on purpose, since they violate the layout the identity gate requires.

**Deliberately deferred:** spacing rules (around operators, after commas)
and indent normalization — the corpus uses intentional alignment (trailing
comments, columnar tables), and a spacing rule would force either
reformatting the whole corpus or a rule the corpus violates. That decision
deserves its own slice with the alignment question answered first.

## Generator tasks (dream-study headline) — SHIPPED 2026-07-24

`task f(...) -> yields T:` with `yield` / `yield from` / bare-return-early —
the dream study's Category-C #1 proposal, shipped with **collecting
semantics**. (Originally a parse-time desugar; since the lazy-generators
epic's slice 1 the parser keeps real `VELO_AST_YIELD` nodes + an
`is_generator` decl marker — the checker types each yield against `T` and
rejects suspension in the body, and each BACKEND collects into a hidden
`velo__gen_acc` — same eager semantics, desugar moved downstream. Only
`yield from` still parse-desugars, to `for it in e: yield it`.) A
generator is native exactly when `List[T]` is. Pinned by `generator_tasks`
(parity: scalar + struct generators, delegation, early return),
parser accept/reject tests, and `examples/generator_tasks.velo` (in every
corpus gate; both lexers gained the two keywords in lockstep). Lazy
streaming on the coroutine runtime remains the recorded upgrade path — the
surface is designed so consumers do not change when it lands.

## @derive[name] (dream-study D1) — SHIPPED 2026-07-24

The last ranked dream item: `@derive[name]` on an enum synthesizes a hidden
`<Enum>___I___name<mod>(v) -> str` task (an if-chain over the members —
native by construction) and the checker rewrites `str(v)` on that enum to
call it, so `str()` / f-strings render MEMBER NAMES. Cross-module uses need
no dotted form: the minted task is DERIVED, so it is flat-reachable from
every module — which is exactly why its name carries the declaring module's
id (without it, two modules each deriving a same-named enum minted one task
and the second one's `str()` rendered the first one's members). Decorators
now parse on enums; the enum derive targets are `name` and `str`, which
share the one synthesized task (everything else rejects with its own
message). Pinned by `derive_enum_name` (parity, incl. an explicit-value
member), `test_vm_derive_enum_name_cross_module` (two-module VM run) and
`test_load_derived_enum_name_is_per_module` (two modules, same enum name).
With this, every dream-study proposal is shipped or deliberately rejected.

## The rewrite: veloscan on the new features — 2026-07-24

veloscan's token kinds are now a real `@derive[name] enum Tok` (the dream
listing's opening line, verbatim): Token.kind: Tok, `str(t.kind)` renders
the dump names, the keyword table is one `match` returning Tok members
(subsuming the KEYWORDS const set), the operator tables return Tok, and the
reprinter compares `Tok.ERROR`. The parity gate proves the rewrite
behavior-neutral: 69/69 with the dump BYTE-IDENTICAL, because
@derive[name]'s output is exactly the strings the old code spelled by hand.
Two features deliberately NOT adopted, with reasons: generators in scan()
(eager collection discards partial tokens on a raise — the slice-2 error
contract needs them) and a method-style Lexer (the proven scan structure
offers nothing to fix). One language refinement fell out: a DERIVED decl is
now flat-reachable from any module (velo_ast_reachable_as — one rule, all
three resolvers), because `str(foreign_enum)` under a `from X import` had
no qualifier import to go dotted through; the reserved-run spelling is the
access control.

## Slice 4 (token-level layout rules) — 2026-07-25

The entry decision (user): **canonical in formatting, conservative in
syntax** — the gofmt/black line. velofmt now OWNS all whitespace between
tokens but never changes the tokens themselves. Two halves:

**The safety net first.** `velofmt_preserve` (ctest, tools/velofmt_preserve.sh)
is the formatter's REAL invariant: for every cleanly-lexing corpus + fmt_cases
file, dump(x) and dump(fmt(x)) must agree on the (KIND, lexeme) sequence —
positions are stripped, since moving tokens around the page is exactly what a
formatter does. Byte-identity (velofmt_roundtrip) is only its degenerate,
no-rules form; preserve is what proves a layout rule reflowed the source
without corrupting a lexeme (eating a space inside a string, dropping a
trailing comma). Built before any rule, teeth-checked by mangling the
reprinter to append a stray char per token (3/3 files flagged NOT-PRESERVED).

**Then the rules,** all reconstructed from token positions so a lexeme is
never touched (the "NEVER inside a string" guard is automatic — a string is
one atomic token): (1) **indent-to-4** — each block level re-emits as four
spaces from the INDENT/DEDENT depth, whatever width the source used; a line
inside an unclosed `( [ {` is a *continuation*, not a block, so its leading
column is preserved (bracket depth tracked like veloscan's). (2) **collapse
interior space-runs** to a single space; adjacent tokens stay adjacent (the
gap is read from source columns, not re-derived). (3) **inline-comment gap**
— a trailing comment gets exactly two spaces before its `#` (black/PEP 8); a
standalone comment keeps its source column. Pinned by `tests/fmt_cases/`
`indent` and `spacing` (rules gate 4/4).

**THE ALIGNMENT COMMIT:** the rules made 38 corpus files non-identity
(collapsed aligned trailing comments and columnar tables), so the corpus was
reformatted through velofmt once. After it, roundtrip is the fixed point
fmt(corpus) == corpus (70/70) and preserve proves the reformat changed only
layout (74/74, tokens invariant); parity (70/70) confirms the C lexer still
agrees token-for-token. Scope of the reformat = exactly the gated corpus
(examples/, tests/lang_cases/, apps-velo/); bench/ .velo are not under a
velofmt gate and were left alone.

**Residue (non-canonical files only):** a standalone comment and a
docstring's interior lines keep their SOURCE indentation, so in a file whose
blocks were mis-indented (e.g. 8-space) the code snaps to 4 while a stray
comment/docstring-body does not. Harmless on the canonical corpus; the real
fix is the slice-7 AST pretty-printer, which knows which block a comment
belongs to. Comma/colon/operator *spacing* stays deferred to slice 7 for the
same reason — a token-level rule cannot tell a slice colon from an annotation
colon, or unary from binary minus.

## Slice 5 (argv + env: the `sys` module) — 2026-07-25

The plan sketched `task main(args: List[str]) -> int`; the user's steer —
"plain import is better, I hate unnecessary argument passing" — is the better
fit, because velo already has the exact pattern: a stdlib module reaching a
host capability through a HOST-symbol `@extern` (`secrets` → OS entropy,
`datetime` → the clock, `regex` → the NFA engine). So a **single `sys`
module** combines both ambient inputs — the program's arguments and its
environment — as `from sys import args, getenv`:

- **`getenv(name: str) -> str`** wraps libc getenv (unset → "", for the
  `@extern` str boundary, which has no null).
- **`args() -> List[str]`** is built VELO-SIDE by looping `_argc`/`_argv`, one
  C call per argument — exactly how `regex.groups` builds its list over
  `_group_count`/`_group`. No list crosses the boundary; only scalars/strings.

The host side is `include/velo/os_env.h` + `src/velo/lib/os_env.c` (a
csprng.c-sized shim: `velo_os_getenv`, `velo_os_argc`, `velo_os_argv`,
`velo_os_set_args`), the three `@extern`-reached symbols force-retained on the
`velo` exe (`--undefined`, like `velo_os_random_u64`). The **program's own**
args are what a caller passes: on the VM path `main.c` hands `sys` everything
after the script (`cli.c`'s new `prog_argv`, which also stops velo-flag
parsing there); a native binary's own driver passes `argc-1`/`argv+1` — both
so `velo prog.velo a b` and `./prog a b` give `["a", "b"]`. The shim defaults
to zero args, so the codegen-parity test driver (which runs binaries with no
args) needs no change: `args()` is `[]` on both sides. Pinned by
`examples/sys.velo` + `lang_example_sys` (NEEDS_FFI): PASS on the VM **and** in
the codegen-parity suite (0 both sides). (The codegen driver stays a non-TU
template — it references the emitted `velo_user_main___I___task_t` — so it is left
un-edited rather than made to depend on `velo_os_set_args`; a real native
binary that wants argv calls `velo_os_set_args` from its own `main`, per
os_env.h.)

**velofmt now takes a file argument** (the slice's headline): `velofmt f`
formats `f` to stdout, `velofmt` with no args still reads stdin — the only
change is `main()`; slice 4's heavily-gated `reprint()` is untouched. The two
input paths are proven equivalent by the roundtrip gate (`velofmt f` ==
`velofmt < f` byte-for-byte over the corpus), which is what pins the argv
plumbing end to end (cli.c → `velo_os_set_args` → `sys.args()` → open/read).

**The libffi coupling (accepted, guarded):** velofmt now imports `sys`
(`@extern`), so running it on the VM needs libffi — the three velofmt gates
that RUN velofmt (roundtrip, rules, preserve) probe once on empty input and
SKIP cleanly on a `-DVELO_EXTERN=OFF` build, the way the codegen-parity suite
skips `@extern` cases (velofmt_parity runs velodump, which imports only
veloscan, so it needs no guard). This is the honest cost of "plain import for
a host capability."

**The slice-5 tail: `-i` in-place rewrite — SHIPPED.** The refactor it used
to need had already happened for its own reason (the LAZY-GEN-RESIDUE
dogfood split the layout walker into the `layout_lines` generator with
`reprint` as its one consumer), so `-i` needed only a DIFFERENT consumer:
`render(toks)` joins the pulled lines into a string instead of printing
them, byte-identical to what `reprint` would have sent to stdout. `-i` (any
position among the arguments, gofmt/clang-format semantics) filters itself
out of the file list in `main()` and, per file, formats first and only
*then* opens the path for writing — `format_file_in_place` never reaches
`write_file` unless `report_lex_error` has already returned `False`, so the
truncating `open(path, "w")` cannot precede a failed parse. That ordering
is the whole of the anti-clobber property: a lex error (or a failed reopen
for writing) leaves the original file **byte-for-byte untouched** and is
reported the same way `format_source`'s stdout path already reports one,
through `print()` (there is no process stderr surface exposed to a velo
program, so every velofmt diagnostic — `cannot open`, `cannot write`, a lex
error, `-i` with no files — goes there). `-i` with zero file arguments is a
dedicated clean refusal (there is no stdin to rewrite in place), rather
than falling through to `open()`'s generic fault.

Four pins in `tools/velofmt_inplace.sh` (a system ctest case,
`velofmt_inplace`, alongside the other velofmt gates): rewrite + idempotence
on a valid non-canonical file; the anti-clobber property on a file that does
not lex (byte-for-byte unchanged via `cmp`, not a `$(...)` string compare —
that would silently strip the trailing newline the byte-exact contract
cares about); the no-file-arguments refusal; and a regression guard that a
plain file argument (no `-i`) still goes to stdout, untouched, exactly as
before this slice. All four were teeth-checked against two planted defects
(`-i` defaulting on; `render` adding a second trailing newline) before this
note was written.

**Known residual gaps, recorded rather than fixed here:**
- **A failed write is now surfaced — FIXED.** `write(f, s)` used to be a
  native-vs-VM divergence: the native backend (`velo_cg_write`,
  `include/velo/lang/cgfile.h`) discarded `velo_lang_file_write_blocking`'s
  status and always reported the full requested length, while the VM's
  `VELO_OP_IO_WRITE` *faults* the task on a write error — so an ENOSPC
  mid-write on the native binary reported success after writing a truncated
  file (real data loss, and `-i` was the first velofmt caller where it could
  bite). `velo_cg_write` now latches `velo__err` (a runtime fault, `write`
  stays `int`-typed) exactly as the VM does, and the same fix threads the
  latch through the `print(…, file=f)` sink (`velo_cg_put`) and the read
  helpers (`velo_cg_read`/`_readline`/`_lines`, the read twin — a directory
  read faulting EISDIR had the identical discard-the-status bug). `write`,
  `read`/`readline`/`lines` and a `print(file=)` are now marked fallible
  (`node_has_fallible` / `native_has_fallible`) so the statement guard
  short-circuits after the fault. Pinned by three Linux-guarded
  codegen-parity cases (`native_write_dev_full_faults`,
  `native_print_file_dev_full_faults`, `native_read_dir_faults`) that run
  both backends and diff.
- **No `rename`-based atomic write.** `write_file` truncates and writes in
  place (`open(path, "w")`); the gofmt-grade "write a temp file, then
  rename over the target" requires a `rename()` the language does not
  expose yet. Given the ordering guarantee above (nothing opens the target
  for writing until formatting has already succeeded), the exposure is a
  process crash or power loss mid-write, not a bad parse — real, but a
  different and much narrower risk than the one this slice closes.
- **No `--` escape.** Like gofmt and clang-format, a file literally named
  `-i` cannot be passed as a file argument; `main()`'s loop treats any `-i`
  word as the flag regardless of position.

**Follow-up: the `main(args)` segfault (dream D9's other half) — CLOSED.**
Probing the dream gaps turned up a live crash: the checker ACCEPTED
`task main(args: List[str])` but no backend fills the entry parameters — the
VM leaves the entry frame's slots unset, so a param read dereferenced garbage
and segfaulted (the C backend emits no arg fields either). Now the shared
checker (`typecheck_impl`, which both backends re-run) rejects a non-empty
`main` signature with a diagnostic that names the supported path: *"the entry
task 'main' takes no parameters; read the command line with `from sys import
args`…"*. So the dream's `main(args)` FORM stays deliberately unsupported (the
`sys` module is the plain-import answer we chose), but it now fails as a clean
compile error on both backends instead of crashing at runtime. Pinned by
`main_takes_params` (`tests/lang_cases/typecheck.velo` + a message-asserting
reject test, teeth-checked against the reverted guard). The entry predicate
`(mod_id 0, top-level, "main")` is a third per-layer copy alongside codegen's
`is_main_task` and the VM's own twin — the entry point has always carried one
per layer.

## Dream D4 (struct field defaults) — SHIPPED 2026-07-25

`struct Window: title: str; width: int = 80; height: int = 24` — a field may
declare a default, so a constructor omits the trailing ones (`Window("editor",
100)` takes height=24). The dream's everyday ergonomics win (`Lexer(src)` vs
`Lexer(src, 0, 1, 0, [0])`), implemented by MIRRORING task parameter defaults:
the default rides on the field node's own `b` slot (already free), exactly as a
param default rides on `param->b`.

Five seams, each the field analogue of the param-default path:
- **Parser** (`parse_struct`): after the field type, `if (accept(ASSIGN))
  field->b = parse_expr()` — the same two lines `parse_param` uses.
- **Checker** — a new `check_field_defaults` (run for EVERY struct in the Pass-2
  loop, method-less ones included) mirrors `check_task`'s param-default block: a
  default must be assignable to its field type, and a default-less field cannot
  follow a defaulted one (so the defaults are a trailing run). It checks the
  default in the STRUCT's module + type-param scope with no fields in scope, and
  `mark_widen`s it — the same recording a param default gets, which is what
  lets the backends lower it. `check_struct_ctor` relaxes its exact-count check
  to the range `[required, nfields]` and loops only the SUPPLIED args (an
  omitted field's type var can't exist — its default is concrete).
- **VM** (`compile_expr` ctor arms, flat + dotted): `MAKE_STRUCT` pops a fixed
  field count, so defaults are pushed at COMPILE time — a supplied arg per
  leading field, then each omitted field's `field->b` compiled in the struct's
  module (the same `cur_mod` switch a param default gets; the dotted twin
  needed it too, or it underflowed the stack).
- **Codegen** (ctor call site): the ctor DEFINITION already takes all fields, so
  the call site appends the omitted fields' `field->b` — lowered in the
  STRUCT's module (`sd->mod_id`), NOT the construction site's. (First cut got
  this wrong: a default that CALLS or NAMES a symbol resolves that name by
  module at lowering time, so `from lib import Widget` with `size: int = base()`
  emitted the IMPORTER's `base` when it declared one — VM said 100, native 999,
  a silent miscompile the reviewer caught. The VM always did the `cur_mod`
  switch; codegen must too.) The **gate** (`native_expr_ok` struct-ctor arm)
  walks ALL fields, gating each omitted default in the same `sd->mod_id`, and
  reaches the decl through the SAME `nominal_decl` the emitter uses so the two
  cannot drift on which module a default belongs to. `struct_fields_native`
  **dropped its old `f->b != NULL -> boxed` clause** — the pre-existing "a field
  default boxes the struct" stance, now that defaults lower natively. Pinned
  cross-module by `struct_field_default_cross_module` (a real sibling `.velo`
  the loader imports; VM==native == 100).

Defaults are RE-EVALUATED per construction (the expr is compiled/emitted at each
site), so a mutable default like `items: List[int] = []` gives each instance a
FRESH list — no Python shared-mutable-default trap. Pinned by
`examples/field_defaults.velo` + `lang_example_field_defaults` (VM +
codegen-parity), the codegen-parity case `struct_field_defaults`, and checker
cases `struct_default_ok` / `struct_default_bad_type` (message-asserted) /
`struct_default_gap`; both halves teeth-checked (revert typecheck.c → the
checker cases fail; revert codegen.c → the native case declines). Verified
across scalar, struct-typed (`Point(9, 9)`), and list defaults.

## Dream D6 + D7 + the veloscan adoption — 2026-07-25

The last two dream items, plus the answer to "why isn't velofmt using the
features?".

**D7 one-line suites — SHIPPED.** `if n < 0: return -1`, `case "->": return
Tok.ARROW`, `while c: i += 1` — a single SIMPLE statement after the `:` on the
header line. One seam: `parse_block` (parser.c) grows an inline branch — when a
statement (not a NEWLINE) follows the colon, the body is that one statement
wrapped in a `VELO_AST_BLOCK`, byte-identical to the indented form, so every
compound header (if/elif/else, while, for, `case`, try/except, …) gets it at
once and no backend, checker, or velofmt rule changes. A nested compound
(`if x: while y: …`) is rejected — a one-line body must be simple, avoiding the
dangling-else ambiguity, as in Python. The lexers already emit no INDENT
mid-line, so this was purely a parser gap. Pinned by `one_line_suites`
(codegen parity), `error_oneline_nested_block` (parser reject), and
`examples/one_liners.velo`.

**D6 char — the honest answer: DON'T make `s[i]` yield char.** The dream's
`c: char = src[i]` is a latent Unicode bug: velo strings are UTF-8 BYTES and
`s[i]` is byte indexing (`ord(s[i])` reads one byte), while a `char` is a code
POINT. They coincide only for ASCII; `"é"[0]` is `0xC3`, a lead byte, not
U+00E9. So velo is in the Rust/Go camp (bytes vs code points are separate),
not Python's (which pays for `s[i]` = code point with a non-UTF-8
representation). The durable design is the two-level split:
- **Byte / ASCII level** — `s[i]` stays a 1-byte str (correct + O(1) for a
  lexer, whose positions are byte offsets). It gains **Python-style
  classification methods**: `s.isdigit()` / `isalpha()` / `isalnum()` /
  `isspace()` (non-empty AND every byte satisfies the class), so
  `src[i].isdigit()` works. These are ordinary str methods (the `str_method_kind`
  table + a native `nat_is*` for the VM and a `velo_cgstr_is*` for the C
  backend, sharing one set of explicit ASCII ranges so the backends agree).
  Method-only, like `upper` — a free `isdigit(s)` is rejected with a "call it on
  a str" hint. Pinned by `str_classification` (codegen parity),
  `error_isdigit_free_call`, and `examples/text_scan.velo`.
- **Code-point level** — `char` from `s.chars() -> List[char]`, plus
  `int(char)` for its code point (so char is NOT inert; `ord(char)` was skipped
  as redundant with `int(char)`). **char-level classification methods now
  SHIPPED too** (`c.isdigit()`/`isalpha()`/`isalnum()`/`isspace()`): the SAME
  four names, `CALL_BUILTIN_*` kinds, and native rows serve both — the native
  dispatches on the receiver's runtime tag (str bytes → `str_all`; char, an
  int-tagged code point → `cp_char_is`, ASCII-guarded so a non-ASCII code point
  is in no class), and the C backend emits `velo_cgchar_*` vs `velo_cgstr_*` by
  the receiver's static type, reusing one set of ASCII ranges so str and char
  can't drift. A new arg-kind `STR_OR_CHAR` admits the receiver; a
  `char_method_kind` table (a strict subset of `str_method_kind`) states char's
  method set, so `'a'.upper()` is rejected ("char has no method"). The gate
  accepts a char receiver for the classification kinds exactly as the emitter
  detects it (rtype == char), so the two agree. Pinned by `char_classification`
  (codegen parity, via `s.chars()` and a char literal) and `error_char_no_upper`.

**veloscan now dogfoods D6 + D7.** The char-class helpers use the methods
(`is_digit` → `c.isdigit()`, `is_ident_start` → `c.isalpha() or c == "_"`,
`is_hex_digit` → `c.isdigit() or (c >= "a" and c <= "f") or …`), and the three
match tables (`kw_kind` / `two_char_op` / `one_char_op`) are one-line `case`
arms. Behavior-neutral: lexer parity holds 73/73 (the rewritten helpers
classify identically; one-liners lex the same). veloscan is byte-level because
that is what an ASCII lexer correctly is.

**Why veloscan still does NOT use generators (`yield`, D5), even though they
shipped.** Its error contract (mirroring the C lexer) is: on a lex error,
return the tokens UP TO the error, then an ERROR token, then EOF. A collecting
generator that `raise`s discards its accumulated items, so the partial-token
requirement is fundamentally incompatible with the collecting-generator
semantics velo has today. Not an oversight — a genuine mismatch, and the reason
the slice-2 rewrite kept the explicit `toks.append(...)` accumulator. Lazy
streaming generators (the recorded upgrade) would change this, but the eager
form cannot carry a partial result across a raise.

**Dream scorecard, closed.** D1–D5, D9 shipped; D4 + D7 shipped this session;
D6 delivered as the byte/code-point split (str classification methods now,
char-level methods deferred, char-typed indexing deliberately declined as a
Unicode bug); D8 (`from_keyword`) deliberately declined (runtime reflection,
anti-static). Every dream item is now shipped or a recorded, reasoned decline.

## `parallel for` (#79, 2026-09-05/06) — no gap, recorded for completeness

Landed well after this log's own dogfooding project closed out, so it is
noted here rather than folded into the scorecard above. The reprinter is
purely token-driven (lexemes + positions + comment trivia, no per-construct
grammar awareness), so the binding prefix, the tail expression, free-variable
capture, and the N-D form are all just more tokens it already lays out
correctly — verified directly (`examples/parallel_for_{min,capture,nd}.velo`
and a combined probe all reprint byte-identical and idempotent) and by the
round-trip gate, which already globs those three examples. See
`docs/parallel-for.md` §12 for the closing verification.
