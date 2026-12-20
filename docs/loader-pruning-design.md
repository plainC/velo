<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Reachability pruning — an import is a scope, not a dependency

**gitea #166. DEC-LOAD-1.** Landed in one slice.

## The gap

`from X import y` is a **scope** statement: it says which of `X`'s names this
module may spell. The loader's merge (`src/velo/lang/loader.c`,
`merge_program`) keeps every loaded module's **declarations**, not the modules,
and every consumer downstream of it — both backends, `--link-libs`,
`--include-flags` — reads that one flat declaration list. So an import behaved
like a *dependency* statement instead: importing a module compiled all of it.

Measured at HEAD, before this slice:

| program | emitted C | `--link-libs` | note |
|---|---|---|---|
| `examples/http_hello.velo` | 3990 lines, **35 `tls` references** | `-lssl -lcrypto` | plaintext end to end; imports only `http`, which does `from tls import …` |
| `examples/model_roundtrip.velo` | 6928 lines | *(none)* | grew +2218 lines (+48.5 %) when `model` gained `from datasets import` (#179) |
| `examples/classifier_serve.velo` | 20352 lines | `-lopenblas -lssl -lcrypto` | 0.95 s to emit |
| `examples/query_as_demo.velo` | 8219 lines | *(none)* | `import pq` + `queryas` |

Linking OpenSSL into a binary that never calls it is the visible half. The
quieter half is that every unreached declaration is also **gated** — a decline
inside a stdlib task nothing calls would decline the whole program (see
"Over-declines" below for what that actually cost).

## DEC-LOAD-1 — the ruling

> **Prune the merged program to its reachable declarations after the check, and
> hand the pruned unit to the C backend and to every flag that answers a
> question about the emitted C. The CHECKER keeps seeing everything. The VM is
> not pruned.**

Three parts, each load-bearing.

**AFTER THE CHECK, NEVER BEFORE.** Reachability here is computed over the names
the tree mentions, and the front end *rewrites that tree*: `@` meta forms are
folded away (a dead `@if` arm is gone; `@typename` becomes a string literal),
macros are expanded, generics are monomorphized into freshly minted clone
names, `@derive` injects methods, and `const` references are replaced by their
literals. A walk run ahead of all that would miss every name those passes
introduce. Running after them also keeps today's behaviour that **an unreached
declaration with a type error is still an error** — pruning narrows what a
backend is handed, never what the checker compiles.

**THE C SIDE ONLY.** `velo_lang_run_vm` re-checks and compiles the whole
program, and is left alone: the VM's cost of compiling an unreached task is
bytecode nobody dispatches, while the C backend's cost is text in a file and a
symbol on a link line. Pruning one and not the other is safe because pruning
removes *dead code only* — the reachable set contains every declaration the
program can execute, so neither backend's answers can differ. What that *does*
require is that `--link-libs` and `--include-flags` read the **same** set the
emitted C was built from, which they now do, through the same function.

**ROOTS ARE THE MAIN MODULE, WHOLE.** Every declaration of module 0 is a root —
the user's own file is emitted exactly as it always was, unused helpers
included. Only *imported* modules are pruned. (A single-file program is
therefore all roots, and prunes to nothing; see "One free case" below.)

## Where it lives

`src/velo/lang/prune.c` + `include/velo/lang/prune.h` — one pair,
`velo_lang_prune_apply(program, &state)` / `velo_lang_prune_restore(program,
&state)`. Apply narrows the program's **own** `items` list, in place, to the
reachable declarations; restore puts the full list back, carrying over
anything appended while it was narrowed.

**IN PLACE, NOT A COPY, AND THAT COST ONE ROUND OF ASan.** The obvious shape
is a shallow PROGRAM *view* holding the filtered list, and the first version
of this pass was exactly that. It is wrong: a caller that emits from the
pruned list has to re-check it (next section), and a re-check can call
`velo_ast_own`, which reallocs the **PROGRAM's** owned-node pool. A view
carries a *copy* of that pool's header, so the realloc freed the block the
real program still pointed at — `heap-use-after-free` in
`velo_ast_free_expansions`, reported from `velo_lang_loaded_free`, surfacing
as a `test_lang_codegen` SEGFAULT under `ctest -j16` (and passing standalone,
which is how a use-after-free behaves). Swapping one list on the real node
leaves every pool where its owner can see it, and the only mutation is the one
`velo_lang_prune_restore` undoes.

Its three readers:

| reader | why it needs the set |
|---|---|
| `codegen_emit` (`src/velo/lang/codegen.c`) | every gate, every emitter and `--why-not-native` read `cg->prog`, which is the view — so an unreached declaration can neither be emitted nor decline the program |
| `run_link_libs` (`src/velo/main.c`) | the flag answers *what must this program's link line carry*, which is a property of the emitted C |
| `run_include_flags` (`src/velo/main.c`) | the `-isystem` sibling of the same question |

A prune failure in either flag is reported as a failure of the flag, never a
silent fall back to the whole merged program: the fallback would print a
larger, wrong-but-plausible link line, which is the one answer nothing
downstream could detect.

### The scope rule is not copied

The decision "does this name reach that declaration" is
`velo_ast_reachable_as`'s, every time — the one copy of the rule, the same
function the checker and both backends resolve through. The pass holds a name
index over the declarations purely to **narrow the candidates** it asks about;
the rule still decides each one.

The **dotted** half is the exception, and it is not a second opinion but the
other half of the same rule: `import X` binds no flat name, so
`velo_ast_visible_from` answers `false` for every declaration of `X` and a flat
walk can never reach one. The checker (`typecheck.c`'s `module_lookup`) and both
backends each already scan the flagged IMPORT nodes for that; `prune.c` does the
same scan, sharing the piece that can actually drift — which spelling goes
before the dot — through `velo_ast_import_qualifier`.

### IMPORT nodes are always kept

They emit nothing, and they *are* the input to `velo_ast_visible_from`. Dropping
one would silently narrow the scope every later lookup resolves in.

### The pruned unit is checked again — and this one was measured, not reasoned

The checker records **indices relative to the declaration list it saw**. The C
backend's receiver-struct annotation is one: the checker writes a struct index
into a method call's `aux`, and `struct_by_index` reads it back by counting
`STRUCT_DECL`s in `cg->prog->items`. Drop a struct ahead of it and that index
now names a *different* struct. The first version of this pass reused the full
program's recording and emitted a call to `model.Classifier::dim` for
`datasets.Vocab::dim` — twelve `test_lang_codegen` cases red with an
undeclared-function error, plus `system_tests`.

So `codegen_emit` re-checks the narrowed program and emits from **that**
recording. Two properties make it cheap and safe:

- it is **cheap**: the check above it has already monomorphized this tree (the
  PROGRAM's own flag says so) and `@derive`'s injection is idempotent by its
  `derived` bit, so the second pass is a walk, not a rebuild — and a
  single-file program never reaches it at all (see "One free case");
- a **failure there is this pass's own bug**, not the program's — the full
  program just checked clean, so a name that no longer resolves is a
  reachability edge the walk missed. It is reported (naming the unresolved
  name) rather than swallowed. That is why a missed edge surfaces as a loud
  front-end error before a byte of C is written, rather than as an undefined
  symbol at link time; all three teeth below landed in that class.

Renumbering the annotations instead was rejected: it would mutate nodes the
original program still owns (and the VM may still read), and it would be a
second numbering to keep in step with the first.

`velo_lang_prune_restore` still carries appended declarations back into the
full list, even though today's callers re-check an already-monomorphized tree
and append nothing. "Normally nothing is appended" is not a memory-safety
argument; the loop that would otherwise be dead is what makes it one.

### One free case

When nothing is pruned — every declaration is a root, which is exactly a
single-file program — apply swaps nothing and reports `applied == false`, and
the caller uses the program unchanged and never re-checks. That is the path
`tests/unit/test_lang_codegen_*.c` takes ~1750 times, so the unit harness keeps
exactly the cost and exactly the identity it had before this pass existed. A
**nested** apply lands here too — the reachable set is closed under
reachability — which is what makes `--link-libs` running the emitter inside
its own narrowed region a no-op rather than a hazard.

## The edges

Reachability is a **name closure**. From each reached declaration the walk
collects every name-bearing node in its subtree — its `@` decorators included,
since those are held beside `items` rather than in it — and marks every
top-level declaration each name resolves to. The literal kinds (`STRING`,
`FSTRING`, `CHAR`, `INT`, `FLOAT`, `BOOL`, `DURATION`) are excluded; everything
else's `text` is treated as a name.

**That exclusion list is deliberately the small one.** A new node kind whose
text is a name is covered the day it is added; a new *literal* kind merely costs
one over-approximation — a program that keeps a declaration it does not need.
The asymmetry is the whole safety argument: over-reaching emits dead code,
under-reaching emits a call to a symbol that is not there.

| edge kind | how the walk follows it | pinned by |
|---|---|---|
| plain call | the callee's name in the body | `prune_edges.velo` (`reached_plain`) |
| dotted module member (`X.m()`, `X.T`) | the dotted arm — `import X` binds no flat name | `prune_edges.velo` (`reached_dotted`); `examples/dotted.velo`, `http_parse`, `http_response`, `query_as_demo`, `sqlite3`, `imports_protocol_sum` |
| `spawn` target | the target's name at the `spawn` | `prune_edges.velo` (`reached_spawned`) |
| `defer` body | the body is an ordinary subtree | `prune_edges.velo` (`reached_from_defer`) |
| `match` / `select` arm body | ditto | `prune_edges.velo` (`reached_from_match`) |
| live `@if` arm | the dead arm is folded away *before* the walk; the live one is spliced in | `prune_edges.velo` (`reached_in_dead_arm_sibling`, twin `dropped_dead_arm_zzq`) |
| generic clone | the call site names the minted clone after monomorphization | `prune_edges.velo` (`reached_generic`) |
| error struct in a `! E` union | the union's TYPE node names it | `prune_edges.velo` (`ReachedErr`) |
| `__str__` / `__eq__` / `__hash__` | a dunder lives inside its struct's method container, so it rides the struct | `prune_edges.velo` (`ReachedDunder`) |
| `@derive`d methods | injected into the struct before the walk runs | `prune_edges.velo` (`ReachedDerived`) |
| protocol implementation (#133) | the protocol's TYPE in the dispatcher's signature; the implementing struct where it is constructed | `prune_edges.velo` (`ReachedImpl`); `examples/imports_protocol_sum` |
| sum type's variants | the sum's own variant IDENT list | `prune_edges.velo` (`SumVarA`/`SumVarB`) |
| module `const` | the reference before the checker folds it | `prune_edges.velo` (`reached_const`) |
| top-level ACTION (`@compile_assert`) | the PROGRAM's `actions` list is walked as a root set — an action is never in `items`, and a CHECKED action is re-evaluated by every type check, the pruning re-check included, so a declaration only it names (`@sizeof(S)` in an imported module) must survive. The one edge the first cut missed (the #166 review): it pruned the struct and the re-check reported `unknown type` — a newly refused program, degraded safely but wrongly | `prune_lib.velo` (`ReachedOnlyByAssert`, reached by nothing but its own module's assert) |
| `@extern` / `@native` row | the call site's name; an `@extern`'s `lib=`/`header=` ride its metas, a `@native`'s ride its registry row | `--link-libs` / `--include-flags` rows; `examples/sqlite3.velo`, `math.velo` |
| `with` desugar, macro expansion | both are ordinary tree by the time the walk runs | `examples/macro_item.velo`, `macro_procedural.velo`, `write_file.velo` (parity) |
| **function VALUE** | followed like any other name reference — but **not pinnable natively today**: a function value declines (`CT_FUNC` has no native lowering, pre-existing), so a program containing one has no emitted C to assert about | *gap, recorded* |

## Measurements

Emitted C, before → after (`velo --emit-c … | wc -l`):

| program | before | after | |
|---|---|---|---|
| `examples/http_hello.velo` | 3990 (**35 `tls` refs**, `-lssl -lcrypto`) | 3596 (**0 `tls` refs**, no link libs) | −9.9 % |
| `examples/model_roundtrip.velo` | 6928 | 3260 | −52.9 % |
| `examples/classifier_serve.velo` | 20352 | 12189 | −40.1 % |
| `examples/classifier_train.velo` | 18911 | 12118 | −35.9 % |
| `examples/query_as_demo.velo` | 8219 | 1069 | −87.0 % |
| `apps-velo/velofmt.velo` | 6492 | 5576 | −14.1 % |
| `apps-velo/velodump.velo` | 4584 | 4584 | ±0 |
| `modules/dap/dap.velo` | 10682 | 9700 | −9.2 % |
| `modules/echo/echo.velo` | 67 | 67 | ±0 |
| **whole corpus** (`examples/` + `apps-velo/` + `modules/`) | **203787** | **156419** | **−23.2 %** |

Emit wall time, best of three on the 32-thread desktop:

| program | before | after |
|---|---|---|
| `examples/classifier_serve.velo` | 0.95 s | **0.35 s** |
| `examples/classifier_train.velo` | 0.58 s | **0.41 s** |
| `examples/model_roundtrip.velo` | 0.24 s | **0.11 s** |

The re-check of the pruned unit is inside those numbers.

`--link-libs`, before → after:

| program | before | after |
|---|---|---|
| `examples/http_hello.velo` | `-lssl -lcrypto` | *(nothing)* |
| `examples/tls_echo.velo` | `-lssl -lcrypto` | `-lssl -lcrypto` (unchanged — it really does bind TLS) |
| `examples/classifier_serve.velo` | `-lopenblas -lssl -lcrypto` | unchanged (it reaches both) |

## Over-declines: none newly admitted, none newly refused

`tools/count_native.sh` reports **200 / 200** on `examples/` and **2 / 2** on
`apps-velo/` both before and after, so this slice **admitted no program that
previously declined** — the latent over-decline the issue asked about (a
decline inside an unreached stdlib task refusing the whole program) does not
occur in today's corpus, because today's stdlib has no declining task an
example imports without reaching. The mechanism for it is now gone either way:
`--why-not-native` and the native metric are computed over the reachable set,
because the gates only ever see the pruned unit.

Two intermediate states during the slice *did* newly decline, and both were
missed edges, not policy — five examples when the dotted arm was missing, and
`imports_protocol_sum` / `imports_sum_pattern` when the dotted arm did not
handle a qualified TYPE. Both are now edge rows above, and both are what the
`examples_lower_natively` gate is for.

## Pins

| pin | what it asserts | where |
|---|---|---|
| `prune_http_plaintext_emits_no_tls` | a plaintext `http` consumer's emitted C contains no `velo/tls.h`, no `velo_tls_`, no `TlsConn` | `LANG_DIAG_TEST_CASES`, `prune_http_plain.velo` |
| `prune_tls_user_emits_tls` | …and a program that *does* bind TLS still gets both | `LANG_DIAG_TEST_CASES`, `prune_tls_user.velo` |
| `prune_http_plaintext_links_nothing` | `velo --link-libs examples/http_hello.velo` prints **nothing** (exact stdout) | `run_link_libs_tests` |
| `prune_tls_user_still_links_openssl` | `velo --link-libs examples/tls_echo.velo` still prints `-lssl -lcrypto` | `run_link_libs_tests`, skipped on a build with no TLS |
| `lang_prune_reachability_edges` | the edge fixture **runs** — VM here, and natively through the codegen-parity suite, which compiles the emitted C and diffs it against the VM | `LANG_TEST_CASES`, `prune_edges.velo` |
| `prune_drops_unreached_declarations` | the same program's emitted C names every reached symbol and **no** twin: one forbidden pattern, `zzq`, which appears nowhere else in either fixture | `LANG_DIAG_TEST_CASES` |
| `prune_unreached_type_error_still_reported` / `_stops_emit` | a type error in a declaration nothing reaches is still an error, on the run path and the emit path alike | `LANG_DIAG_TEST_CASES`, `prune_badlib*.velo` |
| `examples_lower_natively`, `apps_velo_lower_natively` | 200/200 and 2/2 — no new decline | existing gates |
| `echo_module_generated_fresh` | the checked-in `.gen.c` units match a fresh emit | existing gate; six were regenerated in this commit |

The fixture pair's naming convention is the pin's own teeth: every
never-reached twin in `prune_lib.velo` carries the marker `zzq`, which appears
in neither fixture's prose, so **one** forbidden pattern catches any twin that
leaks through — there is no per-name list to forget to extend.

## Teeth

Each neuter was planted in its own `tools/scratch_copy.sh` copy, built there,
and the copy deleted afterwards. The real tree was never touched.

**A — the pruning itself.** Make every declaration a root (nothing is ever
pruned):

```
$ ./build/src/velo --emit-c examples/http_hello.velo | grep -c tls
35
$ ./build/src/velo --link-libs examples/http_hello.velo
-lssl
-lcrypto
$ ctest -R system_tests
❌ FAIL prune_http_plaintext_links_nothing: rc=0 got=['-lssl', '-lcrypto'] want rc=0 []
❌ FAIL: prune_drops_unreached_declarations
❌ FAIL: prune_http_plaintext_emits_no_tls
```

**B — one edge kind dropped (the dotted-member arm).**

```
$ ./build/src/velo --emit-c tests/system/scripts/prune_edges.velo
velo: …/prune_edges.velo:55:23: error: module 'prune_lib' has no task or struct 'reached_dotted'
$ sh tools/count_native.sh ./build/src/velo examples
native: 195 / 200
DECLINED: dotted.velo http_parse.velo http_response.velo query_as_demo.velo sqlite3.velo
$ ctest -R "system_tests|examples_lower_natively"
	119 - system_tests (Failed)
	120 - examples_lower_natively (Failed)
```

**C — a second edge kind dropped (TYPE annotations stop seeding edges).**

```
$ ./build/src/velo --emit-c tests/system/scripts/prune_edges.velo
velo: …/prune_edges.velo:182:26: error: unknown type 'ReachedProto'
$ sh tools/count_native.sh ./build/src/velo examples
DECLINED: classifier_serve.velo http_hello.velo query_as_demo.velo sqlite3.velo tls_echo.velo
```

All three land as a **front-end error or a decline**, never as an undefined
symbol at link. That is the re-check of the pruned unit doing its job: a missed
edge is caught while it is still a name, which is the loudest and earliest place
it can be caught.

## Fallout

- **Six checked-in generated units were regenerated** in the same commit —
  `modules/cd`, `dap`, `date`, `ls`, `pwd`, `version` (−2873 lines net). That is
  exactly what `echo_module_generated_fresh` exists for: pruning changes
  generated output, so the artefact and its source are brought back into step
  in the commit that changes the emitter. `dbg`, `echo`, `ping`, `ps`, `uptime`
  were byte-identical.
- `src/velo/lang/stdlib/tls.velo`, `http.velo` and `model.velo` carried
  "the cost of importing me, measured" notes written against this gap. They now
  record it as **paid**, with the before/after numbers, rather than as a
  standing tax.

## Residue

- **The VM is not pruned.** It still compiles every merged declaration to
  bytecode. Worth revisiting only with a measurement — the cost is compile time
  for code nobody dispatches, not a wrong answer.
- **The function-VALUE edge has no native pin** (see the edge table). It becomes
  pinnable the day `CT_FUNC` lowers.
- **Over-approximation is by design and unmeasured.** A local variable whose
  name happens to match an imported declaration keeps that declaration alive.
  Nothing today makes that visible; narrowing it would mean resolving names
  rather than collecting them, which is the checker's job and would be a second
  copy of it.
