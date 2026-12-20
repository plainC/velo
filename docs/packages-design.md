<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Packages: a directory is a package (`import gpu.cuda`) (gitea #1430)

## Current state (2026-11-21): P1-P6 DONE (epic complete); DEC-PKG-1..12 RULED AS RECOMMENDED

**Ruled first (DEC-METAL-1 a):** a directory is a package, no marker file;
`cuda` moves to `gpu.cuda`. Epic 0.1.4; Metal (#1429) 0.1.7. Line numbers
below cite the code BEFORE P1 (flat stdlib, importer-relative).

**Recommendations (all ruled as written; section numbers below):**
1. Syntax (section 2): `import gpu.cuda` binds the full path as a qualifier
   (`gpu.cuda.launch()`, Python); `import gpu.cuda as cuda`, `from gpu.cuda
   import f` and `from gpu import cuda` work as in Python; `import gpu` alone is
   an error. DEC-PKG-1, DEC-PKG-5.
2. Use sites (section 3): the loader (and every later parse: macro splice,
   derive grafts) FOLDS `gpu.cuda` into one qualifier IDENT, so the three
   dotted-base resolvers stay unchanged; the checks that compare a qualifier
   with one word (decl clash, double binding, prelude, local shadowing) get a
   HEAD-segment arm, the last through one helper (DEC-PKG-11). Types parse
   `a.b.T`.
3. Resolution (section 4): absolute paths; roots in order: the embedded
   stdlib, then the ENTRY file's directory. No implicit relative import.
   `X.velo` beside `X/` is a load error; a stdlib package reserves its first
   segment. DEC-PKG-2, DEC-PKG-3, DEC-PKG-4.
4. Identity (section 5): the loader gives each file ONE canonical dotted name
   and rewrites every IMPORT's `text` to it (synthesizing the alias where the
   written spelling differs), so "every import of a module spells the same
   name" (`codegen.c:385-397`) holds by construction.
5. Mangling (section 6): a new joint family `___P___` between package
   segments: `velo_user_gpu___P___cuda___M___launch`, the C spelling computed
   once by the loader and returned by `user_name_parts`. DEC-PKG-6; the
   public `--emit-lib` names stay readable, DEC-PKG-12.
6. The cuda transition (section 7): a loader RENAME row `cuda -> gpu.cuda`
   with a deprecation WARNING at the import; removed at 0.2.0. A shim file
   cannot work (no re-export). DEC-PKG-7.
7. Tools (section 8): one stdlib-file lister and `GLOB_RECURSE`; ten flat
   `stdlib/*.velo` globs move to it, then a gate refuses a new one.
8. What moves (section 9): only `cuda` now. naming.md R9 gains a package rule.
   DEC-PKG-8, DEC-PKG-9.
9. Extra search roots (`--import-root`, an env path): later. DEC-PKG-10.

**Slices (section 10), one commit each:** P1 parser + loader + checker + VM
(codegen DECLINES a package qualifier); P2 mangling + codegen (the decline
lifted in the same commit); P3 stdlib packages: embed, lister, globs, gate;
P4 compiler queries; P5 the cuda move + rename row; P6 docs (lang README,
naming.md R9, modules.md, NEWS). P1..P6 fit 0.1.4.

**Landed:** P1: dotted paths in `import`, `from`, types, struct patterns;
the loader's root, rewrite, DEC-PKG-3/5 errors and fold
(`ast_module.c`; also on the json graft and macro reifies); the head
arms and `tc_module_base`. P2: `___P___`, `velo_mangle_module_path` (the
loader sets an IMPORT's `c_path`), `user_name_parts` C vs `_dotted`,
`mod_qualifier_c`, public `--emit-lib` names. Pins: `test_lang_packages.c`,
the `lang_pkgdemo*` rows (parity), the `emit_lib_package_*` arms.
P3: recursive embed (`gpu/cuda.velo` is `gpu.cuda`), the lister
`tools/stdlib_files.sh` and gate `stdlib_lister_only`, DEC-PKG-4 in the
loader. P5: `stdlib/gpu/cuda.velo`, the `cuda` rename row (warns; 0.2.0
removal row). P4: dotted query names. P6: README, naming.md R9, modules.md.
After the epic: package-internal `_mod` modules (gitea #1977 V1, section
11). **NEXT:** Metal (#1429), `gpu.metal`.

**Measured:** nothing (a design note; every claim cites the code).

## 1. Vocabulary

- A **module** is one `.velo` file, as today. "Module" in `docs/modules.md`
  means an ENGINE module (`velo_module_t`, `--emit-module`), a different thing;
  that doc gets one disambiguating paragraph (P6) and otherwise no change.
- A **package** is a directory holding modules. It has no source of its own,
  no declarations and no marker file (the ruling). A package may hold
  packages (`a/b/c.velo` is `a.b.c`).
- A **module path** is the dotted name `gpu.cuda`: every segment an
  identifier (so it never holds the reserved `___`, `include/velo/lang/
  mangle.h:52-54`), lowercase by R9.
- The **canonical name** of a module is its module path from its root (section
  5). The main module has none (it is bare, `codegen.c:433-441`).

## 2. Syntax and what each form binds

The grammar grows one rule: wherever `parse_import` takes a module IDENT
(`parser_decl.c:1285-1291`), it takes `IDENT ('.' IDENT)*`. `n->text` holds the
span from the first segment to the last; the loader canonicalizes it
(whitespace dropped, so `import gpu . cuda` is legal and velofmt prints
`gpu.cuda`). No AST kind is added: an IMPORT keeps `text` (module),
`flag` (dotted form), `a` (alias), `items` (names).

| Form | Binds | Reached as |
|---|---|---|
| `import gpu.cuda` | the qualifier `gpu.cuda` (head `gpu` is a bound local name) | `gpu.cuda.launch()`, `gpu.cuda.Device`, `gpu.cuda.CudaError.X` |
| `import gpu.cuda as cuda` | the qualifier `cuda` | `cuda.launch()` |
| `from gpu.cuda import launch, Device` | flat names, as today | `launch()` |
| `from gpu.cuda import *` | every public name, as today | `launch()` |
| `from gpu import cuda` | the qualifier `cuda` (= `import gpu.cuda as cuda`) | `cuda.launch()` |
| `from gpu import cuda as c` | the qualifier `c` | `c.launch()` |
| `import gpu` | error: "`gpu` is a package; import one of its modules (`import gpu.cuda`)" | - |
| `from gpu import launch` | error: "package `gpu` has no module `launch`" | - |

**DEC-PKG-1: what does `import gpu.cuda` bind?**
- (a) The full path, Python's rule: `gpu.cuda.launch()`. Cost: the use-site
  fold (section 3) and a dotted type parse; a Python reader gets what they
  expect.
- (b) The LAST segment, Go's and Rust's rule: `cuda.launch()`. Cost: parser
  and loader only, since every dotted-base site already matches a one-word
  qualifier; but a Python reader's `gpu.cuda.launch()` is "unknown name `gpu`",
  and two `util` modules of two packages need an `as` each.
- **Recommend (a).** velo reads as Python everywhere else (the dotted-access
  section, `docs/lang/ref-11-where-it-s-going-the-vision-condense.md:42-82`, is Python's model); the short form
  is one word away (`from gpu import cuda`, which is also the migration of
  `import cuda`, section 7).

**DEC-PKG-5: `import gpu` on a package.** (a) An error that lists the
package's modules (the stdlib's are known; a user package's are a directory
listing). (b) Bind `gpu` as an empty qualifier (Python's namespace package);
every use is then an "unknown member" error further away from the cause.
**Recommend (a).** Cost: a directory listing on the error path only.

`from gpu import cuda` is resolved by the LOADER, since only it knows that
`gpu` is a package: it rewrites the node into one dotted IMPORT per item
(`text` = `gpu.cuda`, alias = the item's local name). A `from` naming a package
binds only modules (a package declares nothing), so a mix of a module and a
declaration in one `from` cannot occur.

**Name rules, extended to the HEAD segment.** Today a local variable named
like a qualifier shadows it in its scope and a top-level declaration sharing it
is an error (`lang/ref-11-where-it-s-going-the-vision-condense.md:59-62`); two imports may not bind one local name to
two modules (`lang/ref-11-where-it-s-going-the-vision-condense.md:82`). For a package qualifier the bound local name is
the HEAD `gpu`, and every one of these checks compares a WHOLE qualifier with a
one-word name today, so each needs a head-aware arm (section 3.1):
`import gpu.cuda` and `import gpu.metal` both bind the head `gpu` and do not
conflict; `import gpu.cuda as gpu` beside `import gpu.metal` is a conflict
(`gpu.metal.x` could be member `metal` of the aliased module), and a top-level
`gpu` beside `import gpu.cuda` is an error.

## 3. Use sites: the qualifier fold

A dotted base is matched against ONE word today. The qualifier is read through
`velo_ast_import_qualifier` (`ast.c:2409`, "the ONE copy of that rule") at 8
sites (`grep -n 'velo_ast_import_qualifier(' src/velo/lang/*.c`):
`compiler_emit.c:137` (in `dotted_base_module`, three VM callers),
`codegen.c:931` (in `cg_dotted_base_module`, three callers, one the
`module.Enum.MEMBER` double dot at `codegen.c:1226`),
`typecheck_types_lookup.c:746` (in `module_lookup`, 23 callers across
`typecheck*.c`), `loader.c:553` (prelude shadowing), `:1206` and `:1243` (the
declaration-clash and same-qualifier checks), `prune.c:278`,
`typecheck_derive_json.c:611`. With DEC-PKG-1 (a), `gpu.cuda.launch` parses as
`ATTR(ATTR(IDENT gpu, cuda), launch)`, whose base is not an IDENT.

- **Option F (fold, recommended):** after parsing a file, the loader rewrites
  each `ATTR(... IDENT h ..., s)` chain whose dotted text equals a dotted
  import qualifier of THAT file into one IDENT whose text is the qualifier
  (pointing at the canonical string, section 5), keeping the head's line/col
  and recording the head's length. The longest matching prefix wins. The
  MATCHING sites (the three resolvers and their callers, the double-dot enum
  walk, patterns, prune) stay as they are. The fold has more callers than the
  loader: every parse after the loader, i.e. the macro expander's splice
  (`typecheck_macro*.c`) and the derive grafts that print a qualifier into
  generated SOURCE and re-parse it (`typecheck_derive_json.c:611`,
  `%.*s.JObj`).
- **Option S (per site):** a helper `velo_ast_module_path_of(expr)` called at
  every matching site (the three resolvers plus prune and the derive graft).
  Edits in three layers, each a chance to miss one, the drift
  `velo_ast_import_qualifier` exists to prevent.

### 3.1 The sites the fold does NOT cover: head-segment checks

Every check that compares a qualifier with a ONE-WORD name breaks under a
whole-path qualifier, with either option:
- `loader.c:1206-1229` (a top-level declaration named like a qualifier): must
  test the HEAD `gpu`;
- `loader.c:1232-1258` (one local name bound to two modules): needs a new arm
  refusing a qualifier equal to another qualifier's head (`import gpu.cuda as
  gpu` beside `import gpu.metal`);
- `loader.c:553` `module_binds` (prelude shadowing): the head;
- the local-shadows-qualifier rule: about 17 of the 23 `module_lookup` call
  sites pair it with `sym_find(tc, base->text) == NULL` (e.g.
  `typecheck_expr.c:1888-1891`). On a folded IDENT `sym_find("gpu.cuda")`
  never finds a local `gpu`, and the loader folds before scopes exist, so `gpu
  = obj; gpu.cuda.x` would be folded into the qualifier silently.

**DEC-PKG-11: a local that shadows a package head.**
- (i) ONE checker helper, `tc_module_base(tc, ident)`, replaces every
  `sym_find == NULL && module_lookup >= 0` pair: for a folded IDENT it looks up
  the HEAD (the recorded head length) and makes a local that shadows a package
  head a compile error ("local `gpu` hides the package qualifier
  `gpu.cuda`"), never an unfold. Cost: about 17 mechanical edits in P1, after
  which the pair has one copy (a gain for flat modules too).
- (ii) Forbid any local named like a package head, checked where a local is
  bound. Cost: a smaller P1, but a new rule that flat modules do not have
  (`import math` lets a local `math` shadow).
- **Recommend (i).**

Types: `parser_type.c:211-234` takes `IDENT '.' IDENT`; it takes `IDENT ('.'
IDENT)+` instead, the last segment the type name and the prefix span the
qualifier TYPE in `a`; the loader canonicalizes that qualifier node like an
IMPORT's `text` (whitespace dropped). The `ast` module needs no change: its
`Type.qualifier`
(`stdlib/ast.velo:224-234`) holds one `Type` whose name is the qualifier text,
which is `gpu.cuda` as well as `math`; a macro that reifies `gpu.cuda.Device`
reifies that string.

## 4. Resolution

**Search order.** A module path `p.q.m` is looked up in:
1. the embedded stdlib, by the dotted name (`velo_lang_stdlib_source("p.q.m")`,
   section 8); first, as today (`loader.c:171-186`: a stdlib name means the
   same module in every program);
2. the ENTRY file's directory: `<dir>/p/q/m.velo`.

The first that has it wins; none is "no module `p.q.m`" naming both places
looked in.

**DEC-PKG-2: relative to the entry, or to the importer?** Today's
`resolve_path` resolves against the IMPORTER's directory (`loader.c:145-169`).
- (a) Absolute: always the roots above. Inside `gpu/kernels.velo`, `import
  util` is `<root>/util.velo` and the sibling is `import gpu.util` or `from gpu
  import util`.
- (b) Importer first (Python 2's implicit relative import): `import util` in
  `gpu/kernels.velo` finds `gpu/util.velo`, else the root. One file then has
  two names (`util` from inside, `gpu.util` from outside), which breaks the
  one-name-per-module invariant the mangling rests on (section 5) and makes a
  module path mean different files in different importers, the trap
  `loader.c:182-186` already refused for the stdlib.
- (c) Explicit relative (`from . import util`, Python 3): additive, and can
  follow (a) later without breaking anything.
- **Recommend (a) now, (c) later if asked.** It changes no existing program:
  every user module today lives in the entry's directory (section "Today"), so
  "importer's dir" and "entry's dir" are the same directory for all of them.
  The one visible difference: an entry run from inside a package (`velo
  gpu/kernels.velo`) has root `gpu/`, so its `import gpu.util` is not found
  (Python's `-m` problem); DEC-PKG-10 is the remedy. One more edge: a stdlib
  module (path `<x>`, no directory) importing a non-stdlib name resolves
  against the CWD today (`resolve_path`'s `dir_len` 0); under (a) it is the
  entry's directory. No stdlib module does so.

**DEC-PKG-3: a package and a flat module of the same name in one root**
(`gpu.velo` beside `gpu/`).
- (a) A load error naming both, raised when an import resolves either.
- (b) The package wins (Python's rule); `import gpu` then fails although
  `gpu.velo` is right there.
- (c) Both live: `gpu.velo`'s task `cuda` and module `gpu.cuda` then share
  the spelling `gpu.cuda` at a use site.
- **Recommend (a):** one `stat` per resolution, and it removes the only
  spelling ambiguity the fold could meet.

**DEC-PKG-4: a stdlib package and a user package of the same first segment**
(the stdlib's `gpu/` and the user's `gpu/mykernel.velo`).
- (a) The stdlib package reserves its first segment entirely: `import
  gpu.mykernel` is "standard package `gpu` has no module `mykernel`". The
  existing reservation rule, extended.
- (b) Merge (Python namespace packages): which directory supplied a module is
  then invisible at the import.
- **Recommend (a).** Its cost is the existing one: a new stdlib package name
  breaks a user's same-named package, as a new stdlib module breaks a user's
  same-named module today; NEWS says so when `gpu` lands.

**No marker file**, per the ruling: a directory is a package. A
`gpu/__init__.velo` is an ordinary module named `gpu.__init__` with no special
meaning. A directory whose name is not an identifier (`my-lib/`) is simply
not importable.

**Case.** `import GPU.cuda` on a case-insensitive file system (macOS, Windows)
finds `gpu/cuda.velo`, exactly as a wrong-case flat import of a user module
finds its file today; not changed by this epic, recorded as residue.

## 5. Module identity: one canonical name per file

The loader dedups by resolved path (`loader.c:238` `find_loaded`) and every
later stage names a module by an IMPORT node's `text`: `mod_import_of`
(`codegen.c:398`) takes ANY import of the module "because all of them spell the
same module name"; the checker's `mod_qualifier`
(`typecheck_types_lookup.c:762`) does the same. Two things would break that
with packages: `from gpu import cuda` (text `gpu`, item `cuda`) and the
transition row (text `cuda`, section 7).

**Recommendation:** the loader computes each file's canonical name once (the
stdlib name, or the path below the root with `/` turned into `.` and `.velo`
dropped), keeps it in the file record (owned there, freed by
`velo_lang_loaded_free`, alive as long as the merged PROGRAM that borrows it),
and points every IMPORT's `text` at it after resolution. Because
`velo_ast_import_qualifier` returns `text` when there is no alias
(`ast.c:2409ff`), the rewrite would move the QUALIFIER too (`import cuda` would
bind `gpu.cuda`); so wherever the canonical name differs from what was written,
the loader also synthesizes the alias `imp->a`, an IDENT holding the written
spelling (`from gpu import cuda` already has one). The invariant then holds by
construction, and the sites of section 3 and the mangling below read one
string.

The file record keeps a SECOND spelling beside it: the C spelling
(`gpu___P___cuda`, section 6), so that every C-name consumer reads a ready
identifier and no consumer converts on its own. Both spellings must be
reachable from the IMPORT node (the backends re-check from the PROGRAM alone
and never see the file record): the loader hangs the C spelling on a free
child of the IMPORT, beside `text`.

## 6. C name mangling

A user declaration's C name is `<prefix><mod>___M___<name>`
(`codegen.c:442-454` `user_name_parts`, the joint `VELO_MANGLE_JOINT_MODULE`,
`mangle.h:131`); the checker mints the same qualifier into a monomorphized
clone's name (`typecheck_decl.c:425-436` `mono_base_name`) and into a type's
mangle (`typecheck_decl.c:146` a refinement, `:182` a struct or sum). A `.`
cannot appear in a C identifier, so the qualifier needs a C spelling.

**DEC-PKG-6: the joint between package segments.**
- (a) A new family `VELO_MANGLE_JOINT_PACKAGE` = `___P___`:
  `velo_user_gpu___P___cuda___M___launch`. `P` is free (the markers are M G I
  R S X C, `mangle.h:131-208`); the two properties `mangle.h:80-127` states
  (fenced on both sides; the joint set prefix-free) hold by construction and
  `test_every_family_joint_holds_the_reserved_run`
  (`tests/unit/test_lang_lexer.c:124`) gets one row. A symbol stays
  demanglable: `___P___` is always inside a module qualifier.
- (b) Reuse `___M___`: `velo_user_gpu___M___cuda___M___launch`. Also
  collision-free (a segment is an identifier, which the lexer keeps free of
  `___`, and a package declares nothing), but only together with DEC-PKG-3
  (a), which keeps `gpu.velo` and `gpu/` apart; and a symbol no longer says
  where the module path ends.
- **Recommend (a):** it needs no other ruling and stays demanglable.

**Two spellings, chosen per consumer, converted ONCE.** The loader computes
the C spelling (section 5) with one helper, `velo_mangle_module_path(...)`
(`.` to the joint); no consumer converts. `user_name_parts` (`codegen.c:442`)
returns the C spelling, so its C-name callers stay unchanged; there are 11
callers (`grep -n 'user_name_parts(' src/velo/lang/codegen*.c`), and several
write `mod` straight into a C identifier: `codegen.c:534/568/600` (the three
namers), `codegen_eq.c:794` and `:1069`, `codegen_types.c:966`,
`codegen_export.c:249` and `:969` (the `--emit-lib` mirror and export names),
`:1189`. A sibling accessor returns the DOTTED spelling for the three that
want source or prose: `codegen_export_wrap.c:303` (a string literal),
`codegen.c:1857` (a doc comment), `codegen_export.c:1173` (a diagnostic). The
checker mirrors it: `mod_qualifier` (`typecheck_types_lookup.c:762`) keeps the
dotted spelling for `typecheck_meta_fold.c:482` (an annotation spelled back
into source, which must re-parse) and `typecheck_meta.c:233` (a comparison
with `velo`), and a `mod_qualifier_c` serves `mono_base_name` and the type
mangle (`typecheck_decl.c:146`, `:182`, `:431`). A reviewer checks that no
dotted spelling reaches a C name (a `.` in emitted C is a compile error from
an `--emit-c` that exited 0, the failure mangle.h's history describes).

**DEC-PKG-12: the PUBLIC `--emit-lib` header names of a package module.**
They are readable, not unforgeable: `<stem>_<mod>_<Type>` with single
underscores (`codegen_export.c:249-252`), and the ordinary-namespace guard
(`codegen_export.c:1192ff`) refuses two spellings that meet.
- (a) `<stem>_gpu_cuda_Device`: readable; meets a flat module `gpu_cuda`'s
  `Device`, which the guard refuses (a compile error naming both, never wrong
  C). Cost: one guard pin.
- (b) The mangled C spelling, `<stem>_gpu___P___cuda_Device`: unforgeable, but
  a public header a C programmer types by hand then holds the reserved run.
- **Recommend (a).**

Length: a package qualifier is longer; `user_name_fits` (`codegen.c:591`)
already DECLINES a name past `CG_CNAME_BUF_MAX`, so a deep path costs a
decline, never a truncation. Main stays bare (`codegen.c:433-441`), so a
program with no package import emits byte-identical C.

`@abi[prefix=...]` is unchanged (the unit prefix precedes the qualifier).
`@native[module="..."]` is a free string matched against the registry
(`meta.c:1668-1700`, a 32-byte buffer); a native row of a package module
spells its module however its row says (`"gpu.cuda"` fits); cuda has no
`@native` rows today.

## 7. The cuda transition

Who says `import cuda` today: `examples/cuda_hello.velo:17-18`,
`tests/system/scripts/cuda_compile_error.velo:8-9`, `docs/lang/README.md:
6770-6771` and `docs/cuda-design.md`. Keyed by the module's PATH:
`tools/rewind_baseline.txt:711-712`. Naming only the example's path or the
module in a comment, so needing no edit unless the import's output changes:
`tests/unit/test_cuda_codes.c:14`, `tools/cuda_gate.sh:42,88`,
`tests/system/systest/native.py:1515`. The `lib="cuda"` alias in
`src/velo/core/dynlib.c:222` is a LIBRARY alias, not the module, and does not
change.

**Mechanism.** A shim `stdlib/cuda.velo` saying `from gpu.cuda import *` does
not work: an import validates names against the TARGET file's own declarations
(`loader.c:250` `module_declares`), so `cuda.launch` through a shim is "module
'cuda' has no 'launch'". Re-export would be a language feature of its own.
Instead, a loader RENAME table, one row `{"cuda", "gpu.cuda", "0.2.0"}`, beside
the retired-`nullable` check it generalizes (`loader.c:222`): an import of
`cuda` resolves to `<gpu.cuda>` (same file, same mod_id, same canonical name,
section 5; `import cuda` binds the qualifier `cuda`, so old code compiles
unchanged), and the import raises the existing module-deprecation diagnostic
(`meta.c:766-793`; `diag_module_deprecated` is `static` and
`velo_lang_meta_warn_module_use` fires only for a module carrying
`@deprecated`, so the row needs a public entry point,
`velo_lang_meta_warn_module_renamed`: "module 'cuda' is deprecated: renamed
to gpu.cuda; write `from gpu import cuda`", or `from gpu.cuda import ...` for
a `from cuda import` form), once per import statement as for a `@deprecated`
module (`loader.c:463-476`).

**DEC-PKG-7: how long, and how loud.**
- Duration: (i) until 0.2.0, removed with a release-checklist row; (ii) one
  release (gone in 0.1.5); (iii) indefinitely.
- Class: a WARNING (the `@deprecated` class; `--warnings-as-errors` builds
  fail until migrated) or a NOTE (never fails a build).
- **Recommend (i) + WARNING**, matching every other deprecation; the in-tree
  callers migrate in the move slice, and one system row pins that `import
  cuda` still runs and warns.

## 8. Every tool that names modules

A census that sweeps the stdlib passes each module to the `velo` binary as
the entry `stdlib:<module>.velo` (`rewind_census.sh`, `ast_census.sh`): the
loader loads that embedded module under its synthetic path, so a module and
an internal one that imports it back share one copy. It is a tool-facing
spelling, not a user feature; a real file of that name wins.

| Tool | Today | Change | Slice |
|---|---|---|---|
| Stdlib embed | `cmake/embed_velo.cmake:32` flat `GLOB`, name = `NAME_WE` (`:41`), array `velo_stdlib_src_${name}` (`:70`) | `GLOB_RECURSE`; name = relative path with `/` as `.`; array `velo_stdlib_src_` + the `___P___` spelling (collision-free against a flat `gpu_cuda.velo`) | P3 |
| Stdlib lookup | `velo_lang_stdlib_source(name)`, `velo_lang_stdlib_name(i)` (`include/velo/lang/stdlib.h:40,46`) | none (dotted names are rows); plus "is `gpu` a stdlib package" (a prefix scan) for DEC-PKG-4/5 | P3 |
| Host exports | `cmake/host_exports.cmake:55` flat `GLOB` of the stdlib (the MSVC `.def`) | `GLOB_RECURSE` (a package module's host `@extern`s would silently miss the `.def`) | P3 |
| Censuses, reports, gates | flat `stdlib/*.velo`: `tools/decline_census.sh:196`, `rewind_census.sh:232`, `ast_census.sh:267`, `static_report.sh:127`, `gen_api_doc.sh:75`, `check_spdx.sh:380`, `check_api_documented.sh:92`, `query_gate.sh:148` (`basename` as the module name: wrong for `gpu/cuda.velo`) | ONE lister (`tools/stdlib_files.sh`, new: path and dotted name per line) every script reads; a gate (in `check_cases_registered`'s style) refuses a new `stdlib/*.velo` glob | P3 |
| Baselines | `tools/rewind_baseline.txt` and the decline census rows are keyed by PATH | rows for `cuda.velo` move to `gpu/cuda.velo` in the move slice; no format change | P5 |
| SPDX | `tools/check_spdx.areas:36` `src/velo/lang/stdlib/ runtime` (a prefix) | none | - |
| Ladder globs | `tools/ladder_paths.tsv` rows name `stdlib/http*` etc. | none for P1..P4; a `gpu/` row only if a gate tests it | P5 |
| Compiler queries | `query.c:1090` `session_bind_spec`: the LONGEST dotted prefix naming a module wins, so `gpu.cuda.launch` already tries `gpu.cuda` first; `session_bind` (`query.c:1041`) appends `.velo` to a non-stdlib name | a non-stdlib dotted name maps `.` to `/` under the cwd root; `s->module` is the canonical name; `--uses` sites print paths as today. `item_named` (`query.c:1158`) still splits `Struct.member` from the rest | P4 |
| Query corpus scan | each scanned file is its own entry, root = its directory | a file under a package dir then misses its package's absolute imports (status 3); the scan passes its scan root as an extra root (DEC-PKG-10's mechanism, internal only) | P4 |
| velofmt | token based (`formatlang.c` has no import arm) | none; `a . b` prints `a.b` as for any dotted access | - |
| `ast` module, macros | `Type.qualifier` holds one name (`stdlib/ast.velo:224`) | none; the expander's splice calls the fold (section 3) | P1 |
| Debugger / DAP | frames carry the file path; a stdlib frame's is `<math>` (`loader.c:171-180`) | none: `<gpu.cuda>`; a user package frame's is its real path | - |
| `--emit-module`, `--emit-lib` | the unit is named by the ENTRY's file stem (`docs/modules.md:84-90`); imports are merged, not named | the entry's own names: none (an entry is bare whatever directory it sits in); a package module's MIRROR and export names in the public header: DEC-PKG-12 | P2 |
| `VELO_APPS_VELO_MODULES` | rows `echo/echo.velo` (`src/CMakeLists.txt:872-885`); `vsh.velo` imports siblings | none: siblings sit in the entry's directory, which is the root | - |
| Doxygen | `Doxyfile:40-42` is already `RECURSIVE = YES` | none (page names: residue, section 12) | - |
| `cmake/Velo{Module,Library,EmitLib,EmitModule}.cmake` | `DEPENDS` on the one source + the compiler (`VeloModule.cmake:145`) | none; an imported module (flat or package) is NOT a dependency today either, a pre-existing gap: residue (a `--depfile` would close both) | - |
| `run_tests.py` rows, loader tests | fixtures are flat files (`tests/system/scripts/modscope_mid.velo`, `test_lang_loader.c:30` writes into the cwd) | package fixtures are a SUBDIRECTORY (`tests/system/scripts/pkgdemo/`); the wine run stages from `drive_c` with relative paths, so a row is checked under `--target=windows` once | P1, P2 |
| codegen-parity cases | one file per `@case` | cannot express a second file; package pins are system rows plus `test_lang_loader` units | P1, P2 |

## 9. What moves, and the naming rule

**DEC-PKG-8: which existing modules move.**
- (a) Only `cuda` (to `gpu.cuda`), the ruling's scope.
- (b) Also families: `db.sqlite3`, `db.pq`; `net.http`, `net.httpclient`,
  `net.tls`, `net.websocket`. Each needs its own rename row, migrates the corpus
  (`http` alone is imported by most network examples and apps) and moves
  baseline rows; nothing is gained but tidiness.
- **Recommend (a).** Rows for (b) are cheap to add later through the same
  table if a family grows.

**DEC-PKG-9: the naming.md rule.** Proposed R9 text: "Modules and packages:
lowercase single words, each segment. A NEW stdlib module is flat unless it is
one of a FAMILY of modules sharing a domain and an API shape (`gpu.cuda`,
`gpu.metal`); then it goes in that family's package, and a package is created
when its first family member is (no single-member package for its own sake).
A package holds modules only." Plus the stale stdlib list at `naming.md:261`
re-derived from the lister. Options: this text; or "flat always, packages
only by ruling". **Recommend the text above.** Cost: one naming.md
paragraph; the rule is enforced by review, as R9 is.

**DEC-PKG-10: extra search roots** (`--import-root <dir>`, a `VELO_PATH`
variable). (a) Not in 0.1.4: roots are the stdlib and the entry's directory;
the query scan's extra root stays internal. (b) Now. **Recommend (a)**: no
program needs it yet, and a path list invites the "which root supplied this"
question DEC-PKG-4 avoids. Cost of (b): a CLI option, an env read, and a
root-list order to document and pin.

## 10. Slices (one commit each)

**P1: parser + loader + checker + VM.** Dotted module paths in `import`,
`from ... import`, and types (`parser_decl.c`, `parser_type.c`); the loader's
roots, canonical names, `from pkg import mod` rewrite, DEC-PKG-3/5 errors and
the fold (also called by the macro splice and the derive grafts); the
head-segment arms of section 3.1 (`loader.c:553`, `:1206`, `:1232`, and the
DEC-PKG-11 helper over the ~17 `sym_find` + `module_lookup` pairs); the VM
runs it. Codegen DECLINES a
package qualifier (`CG_DECLINE(..., "a package-qualified declaration")`,
`--why-not-native` names it): the C name would hold a `.`. Pins:
`test_lang_loader` units (resolution order, both errors, the rewrite, the
fold, shadowing by a local `gpu`), system rows on a `pkgdemo/` fixture
(tasks, a struct, an enum double dot, a sum `match`, a generic, a dotted type,
`as`, `from`, a local `gpu` shadowing, `import gpu.cuda as gpu` beside
`import gpu.metal`). Risk: the head-segment arms (four checks, one of them
spread over ~17 sites) and the post-loader parses; P1 is the largest slice.

**P2: mangling + codegen.** `VELO_MANGLE_JOINT_PACKAGE`, the helper, its
callers (section 6: `user_name_parts` returns the C spelling); the P1 decline
removed in this commit (CLAUDE.md: lift the fence with the emitter arm).
Pins: the joint-table row; a system row that `--emit-c`s the fixture and
compiles and runs it against the VM (parity); a two-package fixture with two
`util` modules (collision-free C); an `--emit-lib` of a package module (the
DEC-PKG-12 names and the guard); an import-free program's C byte-identical.

**P3: stdlib packages.** Embed with `GLOB_RECURSE`, host exports, the lister,
every script of section 8 moved to it, the glob gate; a stdlib package's
reservation (DEC-PKG-4). Pinned by a throwaway stdlib package in a unit test
or a tiny real one (none needed if P5 follows at once).

**P4: compiler queries.** `--outline gpu.cuda`, `--slice gpu.cuda.launch`,
`--uses`, `--callers`, the scan root; goldens in `tools/query_gate.sh`.

**P5: the cuda move.** `git mv stdlib/cuda.velo stdlib/gpu/cuda.velo`, the
rename row, the warning, the corpus (example, script, `test_cuda_codes.c`,
`cuda_gate.sh`, `native.py`), the baseline rows, `docs/cuda-design.md`; a row
that `import cuda` still runs and warns. `cuda_gate` is landing-skip
(`tools/ladder_paths.tsv:59`): run it on a CUDA box by hand.

**P6: docs.** `docs/lang/README.md` (the module section, `:6196`): packages,
resolution, the rename; naming.md R9 (DEC-PKG-9); the `docs/modules.md`
vocabulary paragraph; NEWS (each code slice carries its own bullet; P6 adds
none of its own). Then Metal (#1429) names `gpu.metal`.

Order: P1 -> P2 -> (P3, P4 in either order) -> P5 -> P6. P1 is the largest
(about the size of #26's dotted-access slices together); P3 is mostly scripts.

## 11. Package-internal modules (gitea #1977 V1, after the epic)

A module whose LAST segment starts with `_` (`vpk._impl`) is internal to the
package that holds it (`vpk`; the top level for a top-level `_mod`). The
loader refuses, at the import and before loading the file, every importer
that is not a module of that package's subtree in the same root (a standard
`_mod` is the standard library's, a user one the program's): every import
form reaches the check, since `from vpk import _impl` is rewritten to
`import vpk._impl as _impl` first. An importer is named by the path it was
loaded under (`load_ctx_t.pending_name`), the entry by its path under the
query root or its own root. Rulings: DEC-VIS-1 (a), a package exposes the
work through wrappers in its public modules, no re-export; DEC-VIS-2 (a), any
module of the subtree may import it. The `velo --test` runner is exempt, as
for a `_name` (`test_reaches_private`; that predicate's other arm, a module's
own `_test` module, changes nothing here, since that module already sits in
the subtree). The check runs before the file is looked for, so `import
vpk._typo` from outside the package is refused as internal, not as missing.
Under a query's working-directory root an absolute entry is named by its
path under the cwd.
A `_`-led PACKAGE directory is internal the same way: `vpk._impl.x` is
imported under `vpk` only. Of several `_` segments the LAST decides, the
narrowest subtree (`vpk._impl._deep` is internal to `vpk._impl`).
Residue: `import vpk` (a package) from outside still lists the internal
modules among those to import, each of which is then refused.
Pins: `test_internal_module_*` in `tests/unit/test_lang_packages.c`.

## 12. Residue (not this epic)

- Explicit relative imports (`from . import util`), DEC-PKG-2 (c).
- Re-export (`from x import *` making names importable from the re-exporter),
  which would let a rename be a file instead of a loader row.
- Build dependencies on imported modules (`--depfile`), flat or package.
- Case-sensitivity of module paths on case-insensitive file systems.
- Doxygen pages for package modules (`gen_api_doc.sh` maps one file to
  `namespace<name>.html`; a dotted name needs its own page name).
