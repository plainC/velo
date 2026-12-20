<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# `@export` structured values — design round (gitea #350)

## Current state (2026-10-10): COMPLETE -- S1..S6 shipped; #351 pilot consumes it

Status: gitea #350 epic complete (doc header: "the epic is COMPLETE"). The
doc is the survey + plan; the per-slice "as shipped" sections at the very end
record where the implementation deviated from the earlier text -- they WIN
over sections 0-7 wherever the two disagree.

Landed (short hashes from git log):
- Design + rulings: 2a0b8fca (design round), 92171432 (rulings DEC-X-1/3/8/9)
- S1 str/bytes + caller-owned result arena (closes #200): c94e092a
- S2 non-generic structs + enums via C mirrors:           bf8d73d3
- S3 List[T], hashed identity map:                         0f87405c
- S4 sum types + List[sum], curated `ast` set exports:     bd0235c7
      review fix: 4140da86
- S5 astvalue bridge (shape tables, exportvalue.c,
      velo_astexport_* wrappers):                          26f18f11
      review fix: c4ff2768
- S6 packaging (check_gen_fresh.sh --emit-lib arm, @export README,
      naming rows, NEWS):                                  ee53d36f
- Consumer: #351 first pass written in velo (Opaque census via
  --emit-lib, checked in, C original behind a switch):     55054404
  (see docs/lang/passes.md)
- Earlier base: @export + --emit-lib scalar whitelist (EMB1): e0d90255
- Post-epic (gitea #1051, 2026-11-08): every unit-private helper is
  `<stem>_<tail>` + the internal mangling joint + its operation (naming.md
  R103), so the `<stem>__<op>_<tail>` spellings below are historical.
  The collision guard also spells every ORDINARY-namespace name (exports,
  enum members, sum tag constants, shape tables) and refuses a duplicate by
  name (export_check_ordinary_names), closing the residue noted in S5.

Decisions: user-ruled DEC-X-1 (caller-owned velo_export_arena_t as first
param), DEC-X-3 (independent plain-C mirror, copy-convert), DEC-X-8 (any
boundary-copyable non-generic struct/sum/List; curated ast is the main
target), DEC-X-9 (generic shape-table converter, astvalue.c untouched).
DEC-X-2, 4, 5, 6, 7, 10..15 applied as recommended in section 8.

Open / residue: no open DEC items. Residue lists live inside the individual
"S<n> as shipped" sections (status of each item unverified here; read them).
Versioning when the curated `ast` grows is section 5 (policy, not a slice).

**Next slice reads:** a new boundary type or ABI change: "2. The C ABI per
type", "3. The ownership contract", and the matching "S<n> as shipped"
section(s) at the end. A new exported pass (#351 follow-ups): "4. The
astvalue bridge", "5. Versioning", "S5 as shipped", "S6 as shipped" (the
"#351 owes" list), plus docs/lang/passes.md. Refused-type diagnostics:
"6. Error reporting for refused types". Skip sections 1 and 8 unless
reopening a ruling.


**Status:** RULED (the "Rulings" section at the end); **S1 SHIPPED** (`str`/
`bytes` both ways + the result arena; closes #200), **S2 SHIPPED**
(non-generic structs and enums both ways), **S3 SHIPPED** (`List[T]` both
ways, the hashed identity map), **S4 SHIPPED** (sum types and `List[sum]`
both ways; the curated `ast` set exports) and **S5 SHIPPED** (the astvalue
bridge: generated shape tables, the generic `exportvalue.c` converter, the
`velo_astexport_*` wrappers) and **S6 SHIPPED** (packaging: the freshness
gate's `--emit-lib` arm, the `@export` README, naming, NEWS) — **the epic is
COMPLETE**; see "S1 as shipped" … "S6 as shipped" at the very end for where
each implementation deviated from the text above. The `DEC-X-n` items are
the USER's decisions; every other
paragraph is the survey that motivates a recommendation, or the plan that
follows from it.

**What this is for.** `@export` + `--emit-lib` lets a C host call a velo
task as an ordinary C function. Today that boundary admits only the `@extern`
scalar whitelist (`int`, `float`, `bool`, `None` return). The goal of #350 is
to let the C COMPILER call a velo-written pass synchronously and hand it
structured data — `str`, a non-generic struct, a `List[T]`, a sum type
(`type Expr = A | B`) — with the curated `ast` module's values
(`src/velo/lang/stdlib/ast.velo`) as the target set, so that #351 can write
the first compiler pass in velo, compile it to C, check it in beside
`modules/echo/echo.gen.c`, freshness-gate it and link it into `velo`. #200
(`-> str` ownership) is folded in here and closes with slice S1.

---

## 0. Headline (the recommendation in one page)

1. **Returns come from a CALLER-OWNED result arena**, `velo_export_arena_t`
   (an opaque wrapper over `velo_arena_t`, created/freed/reset by the host
   through three functions in `velo/lang/cgexport.h`). An exported function
   whose signature carries any by-reference type takes that arena as its
   FIRST parameter and deep-copies its return into it. The host frees
   everything at once; there is no per-value free, no "valid until the next
   call" buffer, and no ownership ambiguity for a graph with shared nodes.
2. **Arguments are BORROWED for the call and deep-copied in.** The wrapper
   copies every by-reference argument into the library's own arena (the
   existing `velo_cguser_copy_<S>` / `velo_cgproto_copy` / `velo_cglist_*_dup`
   machinery that already copies spawn arguments), runs the body, copies the
   result OUT into the caller's arena, then rewinds the library arena as it
   does today. Nothing the host passed is retained; nothing the body built
   escapes except through the out-copy. This is E1/EMB4's "copy, never alias"
   principle applied to the reverse bridge.
3. **The C mirror is an INDEPENDENT plain-C spelling**, generated into the
   header from the same struct declaration the unit's internal struct is
   generated from, by the same emitter: `struct <stem>_Leaf { <stem>_str
   name; int64_t value; }`, a sum as `struct <stem>_Node { enum <stem>_Node_tag
   tag; union { struct <stem>_Leaf *Leaf; struct <stem>_Pair *Pair; } as; }`,
   a list as `struct <stem>_List_Leaf { struct <stem>_Leaf **items; int64_t
   len; }`, a string as `velo_export_str_t { const char *bytes; int64_t len; }`
   (NUL-terminated on every output; `len` authoritative on input). The mirror
   never exposes `velo_cgstr`, `velo_list_i64` or `velo_cgproto`, so the
   header stays free of `cgobj.h`/`cgrt.h` (whose latches are `static
   VELO_THREAD_LOCAL` — a host TU including them would get private copies)
   and the internal representation stays free to evolve (the `str` repr is
   explicitly NOT final). The in/out copies ARE the representation
   translation, so the independence costs nothing the ownership rule was not
   already paying.
4. **A sum's tag is its VARIANT ORDER in the `type X = A | B` declaration,
   1-based, with 0 meaning None** — so a zero-initialised value is None and an
   unrelated struct added to the program cannot renumber a host's `switch`.
   The unit translates between that and the internal `struct_index` tag at
   the boundary.
5. **The checker owns the refusals** (`check_export_task`, extended from the
   flat scalar test into a recursive, path-naming `export_type_ok`), and the
   C backend's existing boundary predicate `struct_decl_boundary_copyable`
   is the ONE rule for "can this value be deep-copied across a boundary" —
   the same rule spawn arguments obey. A type the predicate declines is a
   checker error that names the parameter AND the field path.
6. **The astvalue bridge adds no second marshaller.** `astvalue.c` stays the
   only file that knows how a `velo_ast_node_t` maps to the curated structs.
   The C path adds one GENERIC, decl-driven converter between a VM struct
   value and its C mirror (`exportvalue.c`), fed by a shape table the emitter
   generates into the unit beside the mirror — a converter that knows field
   KINDS and OFFSETS, never which fields `Binary` has. VM-side and native-side
   agreement is then a round trip through both, which is also the pin.
7. **Slices, ordered:** S1 `str` both ways + the result arena (closes #200)
   → S2 non-generic structs (incl. nested, cyclic, enum fields) → S3
   `List[T]` → S4 sum types + `List[sum]`, the full curated `ast` set →
   S5 the astvalue bridge → S6 `check_gen_fresh.sh`'s `--emit-lib` arm +
   docs/naming, which is the exact packaging #351 needs.

---

## 1. Survey — how the pieces work today

Everything below was read or probed in the clone at `283ff081`
(`/var/tmp/velo-scratch/lane-350`, Debug build). File:line references are to
that tree.

### 1.1 `--emit-lib` / `@export` today

- **Surface.** `@export` is a `g_attrs` decorator row (`meta.c:345`), task
  position, no arguments; `velo_lang_meta_is_export` is the one presence
  test (`meta.c:1508`). The checker validates the SHAPE in
  `check_export_task` (`typecheck_decl.c:2147`): body-less, generic,
  unannotated return, `*args`/`**kwargs`, and every parameter/return through
  `export_boundary_ok` → `velo_lang_extern_scalar_ctype` (`extern_ffi.c:42`,
  the one copy of "which velo types are C scalars at a boundary", shared with
  `@extern`, the VM marshaller and the native reclaim gate). `str` has its
  own named refusal in both positions ("who owns the bytes is undecided").
  Probed: a `str`, a struct and a `List[int]` parameter each refuse with the
  expected message, exit 1.
- **Gate (C backend).** `export_task_ok` (`codegen_stmt.c:8075`): not an
  imported module's task, not named `init`/`fini`, and `task_emits_plain_fn`
  (sync — an async task lowers to a state machine). Lib mode also refuses a
  `main` and a unit with no `@export` (`codegen_stmt.c:10075-10105`). Note
  the order comment at `:10126`: the export gate runs AFTER the spawn-graph
  build because `task_emits_plain_fn` reads `native_has_chan_cap`.
- **Emission.** `emit_export_surface` (`codegen_stmt.c:8526`) emits the boot
  (`emit_export_boot`, `:8221`), one wrapper per export
  (`emit_export_wrapper`, `:8308`) and the header (`emit_export_header`,
  `:8428`). The header is written by swapping `cg->out` to the header
  stream and reusing `cx_export_cname`/`cx_export_params`, so declaration
  and definition are LITERALLY one spelling. `cx_export_params`'s own
  comment (`:8118-8136`) is load-bearing for this design: parameter types
  are spelled `ct_cname(param_ctype(...))` there while the emitted
  definition spells them through `cx_emit_native_type` — "two spellings of
  one fact, safe ONLY because the export whitelist admits int/float/bool and
  nothing else ... Widening that whitelist means collapsing these to one
  spelling first." S1 does that collapse before anything else.
- **Boot and arena.** The library context is one `static struct velo__lib {
  bool velo__ready; velo_arena_t velo__arena; <pools> }`. `<stem>_init`
  creates the arena (`velo_arena_init(&arena, 0)`), `<stem>_fini` frees pools
  then arena, both idempotent. EVERY wrapper marks the arena on entry and
  rewinds on exit (`velo_arena_mark`/`velo_arena_rewind`, `arena.h:224` —
  stack-discipline savepoints; chunks are kept, no malloc/free) — "safe
  because only C SCALARS cross the boundary". The wrapper binds the
  thread-local error latch (`velo_cgerr_bind`, `cgrt.h:150`) to a per-call
  stack local, calls the plain emitted function with the threaded runtime
  prefix (`cx_export_call_prefix`: arena, files, chans, sockets, err), unbinds,
  reads the fault site through the unit's `static velo_cg_fault_site`, fills
  `velo_export_err_t *velo__eout` (`cgexport.h`), zeroes the return on fault.
- **Not thread-safe, not engine-bound.** Stated in the generated header: one
  context, one arena, one host thread at a time; `init` never calls
  `velo_init`, so a host that already runs an engine is safe. The thread-local
  latch/site slots are per OS thread, which is what makes the single-thread
  rule sufficient.
- **Existing pins.** `tests/integration/test_lang_emit_lib.c` over
  `emit_lib/mathkit.velo` (built in-tree through `velo_add_library()`; the
  only test that compiles emitted C into itself — a header/unit mismatch is a
  BUILD failure); `tests/cmake_lib/{greeter.velo,host.c}` through
  `tools/cmake_lib_gate.sh` (`velo_cmake_library`: configure/build/run a
  stranger's project, the source edge, the compiler edge, failure surfacing);
  `tools/emit_link_gate.sh` (`emit_units_link_together`);
  `test_lang_codegen.c:27131-27250` (`emit_lib_*` cases in
  `tests/lang_cases/codegen.velo:27346+`); `test_lang_typecheck.c:647-700`
  (`export_*` refusal cases); `run_tests.py:7798` (`run_emit_lib_tests`:
  header-file behaviours). The ASan tier (`asan_runtime_tier`) runs the
  integration binaries from `build-asan`, so `test_lang_emit_lib` is already
  LSan/ASan-covered — the ownership pins of this epic land there for free.
- **Packaging precedent for #351.** A unit that `velo` itself links cannot
  be emitted at build time (velo_apps links INTO velo — the bootstrap cycle
  `src/CMakeLists.txt:465` spells out), so it is CHECKED IN and kept fresh by
  `tools/check_gen_fresh.sh` (`echo_module_generated_fresh`), which SCANS
  `modules/` for `*.gen.c`, re-emits each with `--emit-module` and diffs.
  Emission is byte-deterministic by construction (#233). The gate knows only
  `--emit-module` today and has no notion of a second output file (the
  header) — S6 below.

### 1.2 How native codegen represents the four types

Probed with `--emit-c` on a struct + `List[Leaf]` + `List[str]` + sum program
and on a `from ast import *` program (scratch, not committed):

| velo type | C field spelling (`emit_native_type`, `codegen.c:6670`) | storage |
|---|---|---|
| `str`, `bytes` | `velo_cgstr *` | `struct velo_cgstr { const char *velo__bytes; int64_t velo__len; }` (`cgobj.h:403`). A literal points INTO the C string literal; `dup`/`concat`/`slice`/`join` allocate `len+1` and NUL-terminate; `velo_cgstr_wrap` wraps a caller buffer, so NUL termination is NOT an invariant of the type — `len` is. Pointer may be NULL (a None-able str) or `&velo_cg_oom_str` (the post-OOM sentinel). |
| non-generic struct `S` | `struct velo_user_S *` — ALWAYS by pointer, arena-minted (`velo_new_S`), NULL = None | `struct velo_user_S { <field types in declaration order> }`; `@align[N]` rides member 0 as `_Alignas` + a `_Static_assert` receipt (`codegen_stmt.c:6118`). Module-qualified names carry the module joint: `struct velo_user_ast___M___Binary`. `@abi[prefix=]` replaces `velo_user_`. |
| enum `E` | `enum velo_user_E` with members `velo_user_E___S___ADD = 0, ...` | an int-width C enum, member = declaration ordinal |
| `List[T]` (any slot-storable T) | `velo_list_i64 *` | `{ int64_t *velo__items; int64_t velo__len; int64_t velo__cap; }` — ONE storage for every list: an int/bool/enum stores directly, a float bit-punned, a str/struct as `(int64_t)(uintptr_t)ptr`, a sum/protocol/tuple as a pointer to an arena-minted CELL (`ct_slot_cell`, `codegen_ctype.c:578`; `velo_cgproto_cell`/`velo_cgproto_slot_get`). Also the storage of `Set[int]`/`Set[str]`/`Set[S]`. |
| sum `type X = A \| B` (and protocols) | `velo_cgproto` BY VALUE | `{ int32_t velo__tag; void *velo__obj; }` — the tag is `struct_index(cg, sdecl)` (`codegen.c:690`): the struct's declaration-order index among ALL `STRUCT_DECL`s of the merged program, NOT its position in the sum. `VELO_CGPROTO_NONE_TAG (-1)` with `obj == NULL` is None; a `match` arm tests `tag == <index>`. Probed: `Leaf=0, Pair=1, Bag=2` — adding a struct above `Leaf` renumbers every tag. Unit-local and order-sensitive by construction. |
| `Dict[str,V]` / `Dict[int,V]` / `Dict[S,V]` | `velo_cgdict *` / `velo_cgdict_ii *` | out of scope here (DEC-X-13) |
| `Array`/`Tensor`, `Tuple[...]`, `T ! E`, `Chan`, `File`, `Socket`, func values | `velo_cgarray *`, by-value tuple/union typedefs, pool handles | out of scope / refused |

**The deep-copy machinery already exists and is the whole ownership story's
mechanism.** For a spawn argument or an awaited result, the backend emits a
boundary deep copy per struct: `velo_cguser_copy_<S>(arena, src)` — a flat
copy for an isolated struct, a MAP-THREADED `__rec` worker (`velo_cgdict_ii`
src→copy map) for a graph node so a cyclic/shared value copies exactly once
(`codegen_stmt.c:6285-6360`; JL-S3 threads the same map across sum edges via
`velo_cgproto_copy__rec` and across `List[sum]` via
`velo_cglist_proto_dup__rec`, `codegen_stmt.c:7786-7890`; strings via
`velo_cgstr_dup`, scalar lists via `velo_cglist_i64_dup`, str lists via
`velo_cglist_str_dup`, struct lists via a generated
`velo_cguser_copylist_<S>__rec`). What may be copied is decided by
`struct_decl_boundary_copyable` (`codegen.c:9482-9635`): scalar/enum/str
fields, `Array`/`Tensor` fields, struct fields (recursively, cycle-guarded by
a path stack, depth cap `VELO_CG_MAX_STRUCT_COPY_DEPTH 64`), bare sum/protocol
fields, containers of those — and it DECLINES an opaque `@extern` handle, an
uninstantiated generic, a handle-typed field. These functions are `static` in
the unit; the exported wrappers can call them directly.

**Alignment/size pins.** `emit_size_pins` (`codegen_stmt.c:6025`) emits a
`_Static_assert` per struct whose size `@sizeof` folded — the precedent for
pinning a layout claim in the generated C rather than trusting a model.

**Pruning.** The loader's reachability prune (`prune.c`, #166) keeps every
module-0 declaration and whatever they reach, so `from ast import *` emits
only the curated structs the program touches (probed: the `Expr` side only,
no `Let`/`TaskDecl`, in a program that matched on `Binary`). An `@export`
signature naming `TaskDecl` makes the whole `TaskDecl` closure reachable; no
new root rule is needed.

### 1.3 How `astvalue.c` maps nodes to values today

`astvalue.{h,c}` (3227 lines) is "the ONE file that knows both zoos"
(DEC-MACRO-4): the 68-kind `velo_ast_kind_t` and the curated `ast` structs.
Two directions, VM values only:

- **Reflect** (`reflect_expr`/`reflect_stmt`/`reflect_type`/
  `velo_astvalue_reflect_taskdecl`/`_structdecl`): per node kind, a `switch`
  arm mints a `velo_lang_struct` tagged with the curated DECL
  (`mk_struct_value(spool, decls->decl[VELO_ASTVAL_BINARY], 3, out)`) and
  writes fields POSITIONALLY (`*field_of(*out, 0) = velo_lang_int(op); ... 1 =
  lhs; ... 2 = rhs;` — `astvalue.c:1182`). Field index = declaration order in
  `ast.velo`; the only tie between the two is the comment "three places, one
  commit" in `astvalue.h:70`. Enum members are bare ints (token↔ordinal maps,
  `:229-335`). An uncurated kind reflects as `Opaque{handle}` where `handle`
  indexes `ctx->opaque_nodes` — a per-session registry of BORROWED node
  pointers (`velo_astvalue_ctx_t`).
- **Reify** (`reify_expr_impl`/`reify_stmt_impl`/`reify_type`/
  `reify_taskdecl`): the inverse `switch` on `decl_lookup(decls,
  value.as.strct->decl)`, reading fields positionally, minting nodes with
  `calloc`/`aux = -1`/anchor position, interning text with
  `velo_ast_own_text`; `Opaque` reifies to a faithful clone; depth-bounded
  (`VELO_ASTVALUE_REIFY_MAX_DEPTH`); specific refusals go through
  `reify_err_set`.
- **Decls** come from `velo_astvalue_decls_collect(program, &decls)` —
  resolved by NAME from a checked program that imported `ast`; BORROWED
  pointers.
- **Consumers.** The macro system runs a macro body on a sub-VM
  (`velo_lang_macro_run`, `vm.h:200`: synchronous, non-parking, fuelled; the
  run OWNS the pools, so a compound result must be read/reified BEFORE
  `velo_lang_macro_run_free`), and `ast_roundtrip.c` sweeps the corpus
  (`ast_verify_resolved_corpus`, the Opaque census, `tools/ast_census.sh`).

So the VM value and the native struct are BOTH positional images of the same
declaration: `velo_lang_struct.fields[i]` ↔ the i'th member of `struct
velo_user_ast___M___X`. That is what makes a GENERIC, decl-driven converter
possible (§4).

### 1.4 What a C caller has to do today, and would have to do for each value

Today: `init`, call with scalars and a `velo_export_err_t *`, `fini`. For a
structured value the host would have to (a) know the mirror type, (b) obtain
memory for a value it builds, (c) know who frees a value it receives, (d)
know how long a received pointer stays valid, (e) tell a None/absent field
apart, (f) for a sum, know the tag numbering. §2 answers each.

---

## 2. The C ABI per type

All spellings below are the RECOMMENDED ones; DEC-X-2/4/5/6 are the
alternatives.

### 2.1 Common runtime types (`velo/lang/cgexport.h`, header-only, no
thread-locals, no `cgobj.h`)

```c
/* A string crossing the boundary. bytes[0..len) are the UTF-8 bytes.
 * OUTPUT (anything an exported function returns or fills): bytes[len] == '\0'
 *   is guaranteed, and the bytes live in the caller's result arena.
 * INPUT (anything the host passes): len is authoritative; a NUL terminator
 *   is not required and embedded NULs are preserved. bytes may be NULL only
 *   with len == 0. */
typedef struct velo_export_str {
    const char *bytes;
    int64_t len;
} velo_export_str_t;

/* The caller-owned result arena. Opaque; one per host-side lifetime. */
typedef struct velo_export_arena velo_export_arena_t;
velo_export_arena_t *velo_export_arena_new(void);   /* NULL on OOM */
void velo_export_arena_reset(velo_export_arena_t *); /* keep chunks, drop values */
void velo_export_arena_free(velo_export_arena_t *);  /* NULL-safe */
```

The arena type wraps `velo_arena_t` (velo_core, already in every link set).
It is ONE type shared by every generated library (a host linking two velo
libraries hands the same arena to both), so it lives in `cgexport.h` rather
than per-stem. `velo_export_err_t` is unchanged.

### 2.2 Scalars

Unchanged: `int64_t`, `double`, `bool`, `void` return. (`bool` keeps today's
`ct_cname` spelling; the `cx_export_params` two-spelling collapse in S1 does
not change any emitted byte for a scalar-only library — pinned by re-emitting
`mathkit`/`greeter` and diffing.)

### 2.3 `str`

- **Parameter:** `velo_export_str_t s` BY VALUE. The wrapper copies the bytes
  into the library arena as a fresh NUL-terminated `velo_cgstr` (`velo_cgstr_dup`
  over a stack `velo_cgstr` view), so the body never sees host memory and the
  host may free its buffer the moment the call returns.
- **Return:** `velo_export_str_t`, bytes deep-copied into the caller's arena,
  NUL-terminated. On fault: `{"", 0}` pointing at a static empty string, so
  `bytes` is always dereferenceable (the zero value of the type, consistent
  with `velo_cg_oom_str`). An internal NULL str (the backend's None, which
  `velo_cgstr_dup` already treats as None) ALSO crosses as `{"", 0}` — the
  mirror has no separate None state for a string, the same way the language
  has no optional scalar type today.
- **Why not `const char *`:** velo strings carry length and may contain NUL
  (bytes do; `str` is validated UTF-8 but the repr is shared with `bytes`); a
  `(ptr, len)` pair as two parameters is the C idiom but doubles the arity and
  cannot be a struct field. The struct-by-value form is one spelling for
  parameters, returns AND fields.
- **`bytes`:** the same mirror type; the checker admits it on the same terms
  in S1 (the backend representation is identical — `type_is_bytes` is a
  text-semantics predicate, not a representation one).

### 2.4 Non-generic struct `S`

```c
/* <doc comment of the struct> */
struct <stem>_S {
    <field 0 mirror type> <field 0 name>;
    ...
};
```

- Field order = declaration order; names = velo names (a reserved C name (a C keyword, a runtime or C-library name such as `VELO_SUCCESS`, `size_t` or `errno`, or a C-library function the generated C calls bare, such as `free`) gets the same escape `cx_ident` applies internally (`_`, or `___` after a runtime or `_X` prefix: `c_reserved_escape`) — the only case where the
  mirror name differs from the velo name, and the header comments it).
- Field mirror types: `int64_t`, `double`, `bool`, `enum <stem>_E`,
  `velo_export_str_t`, `struct <stem>_T *` (a struct field is a POINTER, as
  internally; NULL = None — the one place None reaches a plain struct),
  `struct <stem>_List_T` (by value, §2.5), `struct <stem>_X` (a sum, by value,
  §2.6).
- `@align[N]` is mirrored (`_Alignas(N)` on member 0, same rule) so a host
  that allocates one gets the alignment the velo type promises.
- **Parameter:** `const struct <stem>_S *p`. The wrapper deep-copies into the
  library arena through a GENERATED converter `static struct velo_user_S *
  <stem>__in_S(velo_arena_t *, const struct <stem>_S *, velo_cgdict_ii *seen)`
  — the same map-threaded shape as `velo_cguser_copy_S__rec`, with the mirror
  on the source side. A NULL argument is None (the body sees NULL exactly as
  it would from a velo caller).
- **Return:** `struct <stem>_S *` allocated in the caller's arena through the
  symmetric `<stem>__out_S`. NULL on fault, and NULL for a velo None.
- Sharing and cycles: the map-threaded copy preserves them in BOTH directions
  (a node reachable twice is copied once, a cycle terminates), so a host that
  builds a DAG gets a DAG back.
- **Imported-module types** (the whole point for `ast`): mirror name
  `<stem>_<module>_<Type>` — `passlib_ast_Binary` — single underscores, no
  mangling joint in the public ABI (DEC-X-4).

### 2.5 `List[T]`

```c
struct <stem>_List_<T> {   /* <T> = the element's mirror name: int, float,
                              bool, str, <S>, <X> ... */
    <elem> *items;         /* int64_t* / double* / bool* / velo_export_str_t* /
                              struct <stem>_S ** / struct <stem>_X * */
    int64_t len;
};
```

A plain array + length (DEC-X-5). Struct elements are an array of POINTERS
(matching the internal pointer slots and preserving element sharing); a str or
sum element is an array of by-value mirrors. For an argument the host may fill
`items` from any memory (a stack array, its own malloc, the result arena) —
the wrapper copies. For a return, `items` and everything it points to live in
the caller's arena. An empty list is `{NULL, 0}`. The per-element-type struct
name is what makes a host's code type-check; the emitter mints one typedef per
distinct element mirror the signatures (transitively) need.

### 2.6 Sum `type X = A | B | ...`

```c
enum <stem>_X_tag {
    <stem>_X_NONE = 0,   /* a None value: as.* is NULL */
    <stem>_X_A = 1,
    <stem>_X_B = 2,
    ...
};
struct <stem>_X {
    enum <stem>_X_tag tag;
    union {
        struct <stem>_A *A;
        struct <stem>_B *B;
        ...
    } as;
};
```

- Tag = 1-based VARIANT ORDER within the sum declaration (DEC-X-6). Internally
  the tag is `struct_index`; the in/out converters translate (`switch` both
  ways, generated). A `_Static_assert` in the unit pins the enum's member
  count against the sum's variant count, and the header is regenerated with
  the unit, so the two cannot drift.
- `tag == 0 ⇔ as.<any> == NULL` — a zero-initialised struct is None, the C
  idiom. The unit's out-converter writes `NONE` for the internal
  `{VELO_CGPROTO_NONE_TAG, NULL}` and for an OOM-latched `{tag, NULL}` (the
  DEC-LG-7 rule: `obj` is the test, never the tag).
- An UNKNOWN tag on input (a host passing a number outside the enum) is a
  named fault (`VELO_ERROR_INVALID_ARGUMENT` with no position) rather than UB:
  the in-converter's `default:` arm latches.
- Parameter: `struct <stem>_X` by value (it is two words). Return: by value;
  on fault `{<stem>_X_NONE, {NULL}}`.
- Protocols: NOT in this epic. A protocol value's variant set is "every struct
  that satisfies it", open-ended and reachability-dependent — there is no
  stable enum to generate. Refused by name (DEC-X-13).

### 2.7 Enums

`enum <stem>_E { <stem>_E_<MEMBER> = <ordinal>, ... }`, mirrored from the
internal `enum velo_user_E` with the same values; an enum field in a mirror
struct has the enum type. Width: both enums are compiled by the same compiler
with the same flags (the host includes the header the unit was compiled
against), and the converters assign through the enum type, so a
`-fshort-enums` host and a non-short unit CANNOT meet. `@flags` enums cross
as the same int ordinal/bit set.

### 2.8 The exported function

```c
/* <docstring> */
<ret mirror> <stem>_<task>(velo_export_arena_t *velo__out,  /* ONLY when the
                                                           signature carries a
                                                           by-ref type */
                            <param mirrors>...,
                            velo_export_err_t *velo__eout);
```

A scalar-only export keeps today's exact signature (no arena parameter) — no
existing host changes. The arena parameter appears exactly when a parameter
or the return is by-reference; passing NULL there is a named fault
(`VELO_ERROR_INVALID_ARGUMENT`), not a crash. The header's preamble states
the ownership contract in prose once, as it states the fault contract today.

### 2.9 Thread and scheduler assumptions

- An exported function remains callable OUTSIDE any engine: `init` creates
  no scheduler, the body runs on the host's thread, the latch and fault-site
  slots are thread-local. Unchanged.
- The library context is still ONE context, one arena: one host thread calls
  exported functions at a time (unchanged). The RESULT arena is the host's,
  so two threads with two result arenas still serialize on the library
  context — the generated header says so.
- **Re-entrancy is refused, not undefined.** A velo body cannot call back into
  C (no callbacks cross), so re-entry can only come from a host calling an
  export from a signal handler or similar; a `velo__busy` flag in the context
  turns that into `VELO_ERROR_INVALID_ARGUMENT` (DEC-X-10).
- Recursion depth: the converters are recursive C (one frame per node along a
  same-type chain) exactly as `velo_cguser_copy_<S>__rec` is — the recorded
  limitation of that machinery applies, bounded for `ast` values by parser
  nesting; stated in the header, not solved here.

### 2.10 Generation — why the mirror cannot drift from the velo type

The mirror struct, the in-converter and the out-converter are three
spellings of ONE walk over the same `STRUCT_DECL`'s `items` in the same
emitter (`field_ctype`/`field_type`/`field_struct` — the functions
`emit_native_struct_def_one` and `emit_native_struct_copy_fields` already
read). Because the unit `#include`s its own header and its converters assign
`velo__o-><field> = <conv>(velo__src-><field>)` by NAME and TYPE, any
disagreement between header and unit is a C compile error in the unit, the
same guarantee the signature already enjoys. The sum tag enum is pinned by
`_Static_assert`. The header is a BUILD PRODUCT regenerated with the unit, so
there is no binary-compatibility promise to keep (§7).

---

## 3. The ownership contract (the text that goes into `cgexport.h`)

1. **Arguments.** Every by-reference argument is BORROWED by the callee for
   the duration of the call and never retained: the wrapper deep-copies it
   into the library's arena before the body runs. The host may free or reuse
   its memory as soon as the call returns. Passing a struct pointer that is
   NULL means None.
2. **Returns.** Every by-reference return is DEEP-COPIED into the
   `velo_export_arena_t` the host passed as the first argument. It stays valid
   until the host calls `velo_export_arena_reset` or `_free` on that arena —
   NOT until the next call. Nothing returned aliases library memory or
   argument memory. Several results may accumulate in one arena.
3. **Faults.** On a fault the by-reference return is the type's zero value
   (`{"", 0}` / NULL / `{NULL, 0}` / `{NONE, {NULL}}`) and NOTHING is left
   allocated in the caller's arena beyond what was there before the call (the
   out-copy runs only on success; an OOM DURING the out-copy is reported as
   the fault with the arena rewound to the pre-call mark).
4. **Library lifetime.** The library arena is marked on entry and rewound on
   exit exactly as today; that remains sound because the out-copy is what
   escapes, and it escapes into the caller's arena.
5. **Undefined** (named in the header): mutating a value through a pointer
   returned by the library (returned structures are logically `const`; the
   header spells struct pointers in returns as non-`const` for host
   convenience, DEC-X-14), using a returned pointer after the arena it lives
   in is reset/freed, calling an export concurrently from two threads, calling
   one with an uninitialised library (named fault, not UB), passing a tag
   outside the enum (named fault, not UB), a `velo_export_str_t` with
   `bytes == NULL && len != 0` (named fault, not UB).

Rejected alternatives: library-owned "valid until the next call" buffer (a
compiler pass holds many results at once, and a graph with shared nodes has
no single buffer); per-value `free` functions (a shared/cyclic graph makes a
deep free walk either leak or double-free without a map — the same reason the
copy is map-threaded); malloc-per-node with host `free()` (fragments the
compiler's hot path and makes `ast` round trips allocation-bound).

---

## 4. The astvalue bridge — one shape description, two readers

**Requirement (#350 item 3):** the compiler needs `velo_ast_node_t` → mirror
(to hand a pass its input) and mirror → `velo_ast_node_t` (to take its
output) "from ONE copy of the shape knowledge, not a second marshaller that
can drift".

**Where the one copy lives: `astvalue.c`, unchanged.** It is already the only
place that knows which `velo_ast_node_t` slots become which `Binary` fields.
Both the VM value and the C mirror are POSITIONAL images of the same
declaration (§1.3), so the C path needs no per-kind knowledge at all — only a
generic VM-value ⇄ mirror converter driven by DATA the emitter already has.

**The mechanism (recommended, DEC-X-9 option B):**

1. The emitter writes a SHAPE TABLE for every exported type into the unit,
   declared `extern` in the header:
   ```c
   typedef struct velo_export_field {
       uint32_t offset;            /* offsetof(mirror, field) */
       uint8_t  kind;              /* INT, FLOAT, BOOL, ENUM, STR, STRUCT_PTR,
                                      LIST, SUM */
       const struct velo_export_shape *sub;  /* element / pointee shape */
       const struct velo_export_sum  *sum;   /* for SUM/LIST-of-SUM */
   } velo_export_field_t;
   typedef struct velo_export_shape {
       const char *velo_name;      /* "ast.Binary" */
       uint32_t size, nfields;
       const velo_export_field_t *fields;
   } velo_export_shape_t;
   typedef struct velo_export_sum {           /* tag <-> variant shape */
       const char *velo_name; uint32_t nvariants;
       const velo_export_shape_t *const *variants;  /* [tag-1] */
   } velo_export_sum_t;
   extern const velo_export_shape_t <stem>_shape_<Type>;
   ```
   Generated from the same `items` walk as the mirror (one more spelling of
   the one walk, pinned by `offsetof`/`sizeof` so a mismatch is a compile
   error).
2. A new, generic `src/velo/lang/exportvalue.c` (velo_lang, NOT emitted C —
   emitted C must never see `velo_lang_value_t`, the no-boxing invariant)
   converts `velo_lang_value_t` (a `velo_lang_struct` tagged with its decl) ⇄
   a mirror value in a `velo_export_arena_t`, walking the shape table and the
   decl's `items` in lockstep: field i of the VM struct ↔ `fields[i]` of the
   shape. It knows kinds, never names. A sum is identified on the VM side by
   `value.as.strct->decl` → variant index via the sum's `velo_export_sum_t`
   (matched by the decl's NAME against `variants[k]->velo_name`, resolved once
   per session into a decl→tag map, exactly as `velo_astvalue_decls_collect`
   resolves names once). `Opaque.handle` passes through as an int; the handle
   registry stays on the C side (`velo_astvalue_ctx_t`), so velo never
   dereferences one.
3. Thin wrappers in `astvalue.h`:
   `velo_astexport_reflect_expr(ctx, decls, pools, node, arena, shape, out)`
   = `velo_astvalue_reflect_expr` + convert; `velo_astexport_reify_expr(ctx,
   decls, program, arena, shape, mirror, at)` = convert + `velo_astvalue_reify_expr`
   (and `_stmt`/`_taskdecl` twins). The VM pools are a per-call scratch the
   wrapper owns and frees.
4. **The agreement pin falls out:** reflect → VM value → mirror → VM value →
   reify must equal reflect → reify, for the whole corpus (an extra leg on
   `ast_roundtrip.c`'s sweep, behind the existing `ast_verify_resolved_corpus`
   case), plus a unit test that compares every field of the mirror against
   the VM value for one node of each curated kind. That is "both a VM-side
   and a native-side check that the values agree" (#350 pins).

**Cost.** One VM-value intermediate per boundary crossing (pool allocations,
freed per call). For a compiler pass over one `TaskDecl` that is in the
hundreds of nodes — negligible against `--emit-c`'s own walks; #351 measures
it. If it ever matters, the recorded optimisation (option A) is to make
`astvalue.c`'s writers generic over a SINK vtable (`set_int(i)`, `set_str(i)`,
`set_child(i)`...) with a VM sink and a mirror sink — a mechanical refactor of
~130 write sites that removes the intermediate without adding shape
knowledge anywhere. It is NOT recommended first: it touches the file whose
stability the macro system depends on, for a cost nobody has measured.

**Rejected:** generating per-kind converters into the emitted unit (emitted C
would include `value.h` — boxing in generated code, refused by the invariant);
a second hand-written C marshaller (the drift the issue names); writing the
bridge in velo (the pass's INPUT is a `velo_ast_node_t`, which velo cannot
see — DEC-MACRO-4 rejected exposing it).

---

## 5. Versioning — when the curated `ast` grows

- **Source-level compatibility only.** The header is regenerated with the unit
  every build; nothing promises a binary ABI across velo versions (the same
  posture the `velo_module_manifest_t` version floor takes for modules). What
  IS promised is that host SOURCE written against the rules below keeps
  compiling.
- **Additive field (the #323 S3 rule: a new field is appended with a
  default).** The mirror grows at the END; a host using DESIGNATED
  initialisers and field names is unaffected; positional initialisers break
  at compile time (the header's preamble says: use designated initialisers).
  The shape table grows with it, so the bridge needs no edit.
- **Additive variant.** The tag enum gains a member at the END (variant order
  is append-only by the same R2/R4/R5 freeze rule); existing tags keep their
  numbers; a host `switch` without `default:` gets `-Wswitch`. `Opaque` stays
  the stability valve for kinds the pass does not know.
- **Removal/retyping** is the "absolutely necessary" bar DEC-MACRO-4 already
  sets for the `ast` module; it breaks the host's compile loudly (a missing
  field name), never silently.
- **Reordering a struct declaration** in the program (which renumbers the
  INTERNAL `struct_index` tag) changes NOTHING in the ABI — that is the whole
  reason the public tag is variant order.
- The checked-in `.gen.c`/`.h` pair (#351) is kept honest by the freshness
  gate (S6), so a host that is `velo` itself always compiles against the
  header its own emitter would produce.

---

## 6. Error reporting for refused types

All in the CHECKER (`check_export_task`), so `velo prog.velo` refuses what
`--emit-lib` would — the shared-checker invariant. `export_boundary_ok`
becomes a recursive `export_type_ok(tc, ty, path, &why)` that returns a
named reason and the FIELD PATH to it:

```
'@export' task 'run': parameter 'bag' cannot cross the C boundary:
  Bag.items is a List[Chan[int]] — a channel is an engine-owned handle
'@export' task 'walk': returns Expr, whose variant Opaque ... (ok) ... whose
  field Call.kwargs ... (ok)   [no message on success]
'@export' task 'f': parameter 'p' is a Printable — a protocol's variant set is
  open; export a sum type instead
'@export' task 'g': returns `int ! ParseError` — a fallible result does not
  cross; return a sum type or an Out-style struct instead
```

Refused, each by name: a generic struct/instantiation, a protocol, `Dict`/
`Set` (DEC-X-13), `Array`/`Tensor`, `Tuple[...]`, a `T ! E` return, func
values, `Chan`/`File`/`Socket`, an opaque `@extern` handle struct, a
refinement type (its invariant would have to be re-checked on input — a
follow-up). (There is no optional SCALAR type in the language today —
`None` is a struct/sum/protocol slot's nullable pointer — so no rule is needed
for one; if such a type lands it brings its own mirror decision.) A struct is
admitted iff every field is admitted (recursively, cycle-guarded on
a path stack, depth-capped like `struct_decl_boundary_copyable`), AND the C
backend's `struct_decl_boundary_copyable` agrees — asserted at `--emit-lib`
time with a `cg_fail` that names the task (never reached on a checked
program; present so a drift between the two predicates is loud, the
`#316` shared-predicate posture).

---

## 7. Slice plan (ordered; each independently landable with its pins)

Estimates are in dispatch slices (one agent dispatch: implement → ladder +
review → commit). "Naming" means the naming.md row(s) the slice adds — the
freeze requires them BEFORE shipping.

| # | Slice | Content | Pins (teeth) | Est. |
|---|---|---|---|---|
| **S1** | **`str` both ways + the result arena** (closes #200) | `velo_export_str_t`, `velo_export_arena_t` + `_create/_reset/_destroy` in `cgexport.h` (the design's `_new/_free` draft renamed to CLAUDE.md's pair in review); the arena first-parameter rule; `cx_export_params`/wrapper type spelling collapsed to ONE function (`cx_export_mirror_type`); str in-copy (`velo_cgstr_dup` from a stack view) and out-copy (NUL-terminated, into the caller's arena); checker admits `str`/`bytes` params and returns; both refusal messages retired; header preamble states §3. | `mathkit.velo` gains `shout(s: str) -> str`, `blen(b: bytes) -> int`; `test_lang_emit_lib.c` asserts bytes, `len`, the NUL, that the input buffer may be freed before reading the result, that two results coexist in one arena, that a fault leaves `{"",0}` and nothing allocated; `greeter.velo`/`host.c` show the arena idiom (and `cmake_lib_gate.sh`'s exact-diff moves with it); `codegen.velo` `emit_lib_*` header-text rows; typecheck rows flip from refusal to acceptance; byte-identical re-emit of a scalar-only library (the collapse changes nothing there); ASan tier covers the integration binary. | 1 |
| **S2** | **Non-generic structs** in and out | Mirror struct emission into the header (`emit_export_mirror_struct`, same walk as `emit_native_struct_def_one`, incl. `_Alignas`); generated `<stem>__in_S`/`__out_S` map-threaded converters; enum mirrors; `export_type_ok` recursive with field paths (§6); `struct_decl_boundary_copyable` cross-check at emit time; imported-module type naming `<stem>_<module>_<Type>`. | `mathkit`: `Point`→`Point` round trip, a nested struct, a self-referential cycle (copied once, cycle preserved), a struct with a str field, enum field; typecheck rows for every §6 refusal class with the path in the message; a `test_lang_codegen.c` row asserting the mirror text; the plain-struct half of `ast` (`Ident`, `Int`, `Param` without `Type`...) compiles as a lib. | 1–2 |
| **S3** | **`List[T]`** | `<stem>_List_<T>` typedefs (int/float/bool/str/struct elems), in/out via `velo_cglist_*_dup`-shaped converters; empty list `{NULL,0}`; element sharing preserved for struct elements. | `mathkit`: `sum(xs: List[int])`, `names(ps: List[Point]) -> List[str]`, `shared(ps: List[Point])` where the same pointer appears twice and comes back as one copy referenced twice; a 10^5-element list in the ASan tier (no quadratic path). | 1 |
| **S4** | **Sum types + `List[sum]`** → the curated `ast` set is exportable | Tag enum (variant order, 0 = None), tagged-union mirror, both converters with tag translation, `_Static_assert` count pin, unknown-tag fault; `List[sum]` elements by value; protocol refusal message. | A `tests/integration/emit_lib/astpass.velo` library: `task count_binary(e: ast.Expr) -> int`, `task negate(e: ast.Expr) -> ast.Expr` (returns a new tree sharing untouched subtrees), `task first_stmt(t: ast.TaskDecl) -> ast.Stmt`; the host builds an `Expr` with designated initialisers, checks the tags, the None case, an out-of-range tag fault; a parity-style agreement pin: `tests/system/run_tests.py` runs the same tasks under the VM via a `main` twin and diffs against the host's printout. | 1–2 |
| **S5** | **The astvalue bridge** | Shape tables (`velo_export_shape_t`/`_field_t`/`_sum_t`, generated, `offsetof`-pinned); `exportvalue.c` generic converter; `velo_astexport_reflect_*`/`reify_*` wrappers; Opaque handle pass-through. | Unit test: for one node of EVERY curated kind, reflect → mirror and compare field-by-field against the VM value (kinds, enum ordinals, str bytes, list lengths, tags); corpus leg on `ast_roundtrip.c` (reflect→mirror→VM→reify equals reflect→reify over every `TaskDecl`); teeth: plant a swapped field in the generated shape table in a scratch copy and watch the corpus leg fail. | 2 |
| **S6** | **Packaging for #351 + docs** | `tools/check_gen_fresh.sh` learns `--emit-lib` units (a sibling `<x>.h` is a SECOND output: re-emit with `--emit-lib-header` to a temp path and diff both; `--fix` writes both) with its selftest row; README "`@export`" section rewritten (what crosses, the arena idiom, the mirror spellings, the versioning rules), `docs/modules.md` checked-in-unit section gains the `--emit-lib` arm, `NEWS.md` prepend, naming.md rows for every public C name family (`velo_export_str_t`, `velo_export_arena_*`, `<stem>_<Type>`, `<stem>_List_<T>`, `<stem>_<X>_tag`/`<stem>_<X>_NONE`, `<stem>_<module>_<Type>`). | `check_gen_fresh_selftest.sh` gains the two-output case and its teeth (a stale header alone must fail); `api_documented` unaffected; docs-only parts ride `--fast`. | 1 |

Total: 7–9 dispatch slices. S1 is independently valuable (it is #200) and
touches nothing structural beyond the type-spelling collapse; S2–S4 each
widen one axis and each lands with its own fixture task in `mathkit`/`astpass`
so the integration binary pins it under ASan; S5 depends on S4 (it needs the
sum mirror) but nothing depends on S5 except #351; S6 can land any time after
S1 (the gate arm needs only a header to exist).

**Review calibration.** S1 and S4 are the risk: S1 writes the contract text
that every later slice inherits (one wrong sentence persists), S4 is where a
tag translation or a None rule can silently mis-lower. Full `velo-reviewer`
passes on both; S2/S3/S5 are logic and get full passes too; S6's script half
gets one pass (durable policy), its prose the lighter call.

### How this unblocks #351

After S4 a pass written in velo can take and return `ast.TaskDecl`/
`ast.Stmt`/`ast.Expr`; after S5 the compiler can hand it a `velo_ast_node_t`
and take one back through `velo_astexport_*` with no pass-specific C; after
S6 the pass's `.velo` sits under `src/velo/lang/passes/`, its `--emit-lib`
output (`<pass>.gen.c` + `<pass>.h`) is checked in beside it, compiled into
`velo_lang`, and `check_gen_fresh.sh` keeps both honest. The C caller in
`typecheck.c`/`codegen.c` is: `velo_export_arena_t *a = velo_export_arena_create();
mirror = velo_astexport_reflect_taskdecl(..., a, &pass_shape_ast_TaskDecl);
out = pass_<task>(a, mirror, &err); node = velo_astexport_reify_...(out);
velo_export_arena_destroy(a);` behind the switch #351 keeps for the C original.
The pilot's own open questions (which pass; the cost measurement) are #351's.

**#351 shipped** (docs/lang/passes.md): the pass is the Opaque census, the
pair lives in `src/velo/lang/passes/`, and every item of the S6 "#351 owes"
list below was paid — the gate's ctest `COMMAND` names the directory, the
`.clang-format-ignore` globs, the tidy target's `*.gen.c` exclusion and the
two diff-tidy pathspecs learned it, and the emit command is the
cd-and-basenames spelling. The caller converts the primary reflect's VM
value with `velo_exportvalue_to_mirror` rather than re-reflecting through
`velo_astexport_reflect_taskdecl`, so the Opaque handles are the ones the
census hook would have seen.

---

## 8. Decisions for the USER — `DEC-X-n`

Each has options, a recommendation and the reason. STATUS: all RULED or
applied as recommended (see the header); the epic shipped.

- **DEC-X-1 — Who owns a by-reference RETURN.**
  (a) a caller-provided `velo_export_arena_t` passed as the first parameter;
  (b) library-owned, valid until the next call on that thread; (c) library
  `malloc`s and the host calls a per-type `<stem>_free_<T>`.
  **Recommend (a).** A compiler pass holds several results at once (b fails
  immediately); a shared/cyclic graph makes (c) either leak or double-free
  without the same src→copy map the copy needs; (a) is velo's own region
  model, one free for everything, and the arena type already exists in
  velo_core. Cost: one extra parameter on by-ref signatures only.

- **DEC-X-2 — How a string is encoded at the boundary.**
  (a) `velo_export_str_t { const char *bytes; int64_t len; }` by value, NUL
  guaranteed on outputs, `len` authoritative on inputs; (b) `const char *`
  NUL-terminated only; (c) two parameters `(const char *, int64_t)`.
  **Recommend (a).** velo strings are length-carrying (and `bytes` may hold
  NUL), (b) cannot represent them; (c) cannot be a struct field or a list
  element, so a second spelling would appear the moment a struct has a `str`
  field. The NUL guarantee on outputs keeps the C idiom usable for free.

- **DEC-X-3 — Is the mirror the internal struct, or an independent plain-C
  spelling?** (a) independent mirror + copy-convert at the boundary (the copy
  is the ownership mechanism anyway); (b) the header re-spells the internal
  layout exactly (`velo_cgstr`-shaped str, `int64_t` slots for lists,
  `{int32,void*}` sums) and the wrapper casts — zero copy.
  **Recommend (a).** (b) freezes the internal representation into a public
  ABI — the `str` repr is recorded as NOT final (a future tagged pointer), list
  slots are `int64_t` bit-puns that are not pointer-sized on a 32-bit target,
  and the sum tag is a unit-local declaration index. The copy is paid under
  DEC-X-1 regardless; (a) merely chooses WHAT it writes.

- **DEC-X-4 — Public C names for mirrors.**
  (a) `<stem>_<Type>` for the unit's own types and `<stem>_<module>_<Type>`
  for an imported module's (`passlib_ast_Binary`), single underscores;
  (b) the internal mangled names (`velo_user_ast___M___Binary`) re-exported;
  (c) keyed on `@abi[prefix=]` instead of the stem.
  **Recommend (a).** It is the axis the export surface already uses
  (`<stem>_<task>`, `<stem>_init`); (b) leaks the `___` joint and the
  `velo_user_` default into host code and collides across two libraries
  exporting the same imported type; (c) makes the mirror names move with a
  knob whose purpose is the unit's INTERNAL linkage, and a scalar-only library
  with `@abi` would then have two prefixes in one header. A later
  `@abi[header=...]`/`name=` keyword can still rename.

- **DEC-X-5 — How a `List[T]` crosses.**
  (a) `struct <stem>_List_<T> { <elem> *items; int64_t len; }` (plain array
  + length; struct elements as a pointer array); (b) an opaque handle with
  `len`/`get`/`append` accessor functions.
  **Recommend (a).** The host is the C compiler: it wants to index, iterate
  and build with designated initialisers, not call accessors; (a) is also what
  the shape table needs for the generic bridge. (b) would be the choice only
  if the representation had to stay hidden, which DEC-X-3(a) already makes
  unnecessary.

- **DEC-X-6 — The sum tag's numbering.**
  (a) 1-based variant order within the `type X = ...` declaration, `0` =
  None; (b) 0-based variant order with a separate `is_none` bool; (c) the
  internal `struct_index`, exposed through the generated enum.
  **Recommend (a).** A zeroed value being None is the C idiom and matches the
  internal `obj == NULL` test; (b) is a second field to keep consistent; (c)
  renumbers every host `switch` when an unrelated struct is added above a
  variant — the exact instability the public enum exists to remove.

- **DEC-X-7 — How an ARGUMENT is held during the call.**
  (a) deep-copied into the library arena (borrowed only for the copy);
  (b) borrowed outright — the body reads host memory through a converted view.
  **Recommend (a).** (b) needs the internal and mirror layouts to coincide
  (DEC-X-3(b)) or a lazily-converting view; (a) is the spawn-argument rule
  ("copy, never alias"), reuses the generated copy functions, and lets the
  host free its buffers on return. The library arena is rewound per call, so
  the copy is reclaimed for free.

- **DEC-X-8 — Scope of admitted types in this epic.**
  (a) the curated `ast` types only (a special case keyed on the module);
  (b) any non-generic struct/sum/list the boundary-copyable predicate admits
  (the `ast` types are then just the fixture).
  **Recommend (b).** The machinery is the same; (a) would add a module check
  that has nothing to do with whether a value can cross, and `mathkit`'s
  small fixtures are how each slice gets a pin that does not need the whole
  `ast` module to be reachable.

- **DEC-X-9 — The astvalue bridge's shape.**
  (a) refactor `astvalue.c`'s writers/readers over a sink vtable with a VM
  sink and a mirror sink (no intermediate value); (b) leave `astvalue.c`
  untouched and add a generic, shape-table-driven VM-value ⇄ mirror converter
  (`exportvalue.c`); (c) emit per-kind converters into the generated unit.
  **Recommend (b).** It keeps the ONE copy of node-shape knowledge where it is
  and adds a converter that knows no kinds; its agreement pin is a round trip
  through both; the intermediate's cost is unmeasured and small for a pass
  over one declaration. (a) is the recorded optimisation if #351's
  measurement says so. (c) puts `velo_lang_value_t` into emitted C — the
  boxing invariant forbids it.

- **DEC-X-10 — Thread/re-entrancy posture.**
  (a) keep the single library context; refuse a re-entrant call with
  `VELO_ERROR_INVALID_ARGUMENT` via a `velo__busy` flag; the result arena is
  the host's and may be per-thread; (b) a per-thread library context now.
  **Recommend (a).** Nothing in #350/#351 needs two threads in one library;
  (b) is the EMB1-recorded follow-up with its own design question and should
  stay one. The flag turns the only UB a single-threaded host can reach into a
  named error.

- **DEC-X-11 — Does S1 ship `str` parameters and returns together?**
  (a) both; (b) returns only (the #200 text).
  **Recommend (a).** The parameter side is the smaller half (a `velo_cgstr_dup`
  over a stack view) and a return-only slice would leave a str-taking pass
  for S2 anyway.

- **DEC-X-12 — Where the arena type and string type live.**
  (a) `velo/lang/cgexport.h` (shared by every generated library, implemented
  as `static inline` over velo_core's `velo_arena_*`); (b) per-stem types
  (`<stem>_arena_t`) in each generated header.
  **Recommend (a).** A host linking two velo libraries (the compiler will,
  once there is more than one pass) must be able to hand one arena to both;
  (b) would make that a cast.

- **DEC-X-13 — Out of scope, by name.** `Dict`/`Set`, `Array`/`Tensor`,
  `Tuple`, protocols, `T ! E` returns, func values, refinement types, optional
  scalars — refused with named diagnostics in this epic, filed as follow-ups
  as each is wanted. **Recommend ruling them OUT** here: none is needed for
  the curated `ast` set or for #351, and each (a protocol's open variant set,
  a dict's two element types, an array's dtype/shape descriptor) is a design
  question of its own.

- **DEC-X-14 — `const` on returned structures.**
  (a) returns spell plain pointers (`struct <stem>_S *`) and the header
  documents "logically const; mutation is undefined"; (b) returns spell
  `const struct <stem>_S *`, which propagates into every field the host reads.
  **Recommend (a).** The host often wants to build its reply from the result
  (reusing subtrees); C's `const` on a deep structure is viral and ends in
  casts. Mutating a result cannot corrupt the library (nothing aliases it),
  so the risk is only the host's own.

- **DEC-X-15 — `Opaque.handle` across the boundary.**
  (a) crosses as the plain `int64_t` it already is; the registry
  (`velo_astvalue_ctx_t`) stays C-side and per bridge session, so velo may
  carry a handle but never dereference one; (b) materialise an Opaque as a
  pointer to the original node.
  **Recommend (a).** It is the existing contract (DEC-MACRO-4's "a macro may
  carry and splice but not inspect"); (b) hands velo a `velo_ast_node_t *`,
  which DEC-MACRO-4 rejected.

---

## 9. Findings worth recording whatever is ruled

- The one line that must change FIRST is `cx_export_params`'s type spelling
  (its own comment says so); the collapse is byte-neutral for scalars and is
  pinned by re-emitting the two existing fixtures.
- The sum tag `struct_index` is unit-local declaration order; any public ABI
  must translate it (§2.6). It is also why two `--emit-lib` units with "the
  same" sum could never share a tag space — a `velo_export_sum_t` per unit is
  the honest shape.
- `velo_cgstr` is NOT NUL-terminated as an invariant (`velo_cgstr_wrap`,
  literal views); the out-copy must add the NUL rather than assume it.
- `velo_cg_oom_str`/`velo_cg_oom_list` sentinels can be a body's return
  value only on an OOM latch, which the wrapper already turns into a fault
  with a zeroed return; the out-copy must run only on success so a sentinel
  never reaches a host.
- An `@export` on an imported module's TASK is still refused; an imported
  module's TYPE in an export signature is admitted and already emits (probed:
  `from ast import *` in lib mode, scalar export, exit 0). Pruning keeps
  exactly the closure the signatures reach.
- `check_gen_fresh.sh` has no `--emit-lib` arm and no two-output notion; #351
  cannot register its unit without S6.

## Rulings (user, 2026-10-03)

- **DEC-X-1** returns: a CALLER-OWNED `velo_export_arena_t` passed as the first parameter of any by-ref signature (option a).
- **DEC-X-3** header: an INDEPENDENT plain-C mirror with copy-convert in/out; the internal representation stays private (option a).
- **DEC-X-8** scope: any boundary-copyable non-generic struct / sum / List, the curated `ast` types as the main target (option b).
- **DEC-X-9** bridge: a generic shape-table converter (`exportvalue.c`); `astvalue.c` untouched and the one copy of node-shape knowledge (option b).
- **DEC-X-2, 4, 5, 6, 7, 10, 11, 12, 13, 14, 15**: as recommended above, applied unless the user overrides one before the slice that first uses it.

## S1 as shipped (2026-10-03) — deviations from the text above

Everything in §2.1, §2.3, §2.8, §2.9 and §3 landed as written, with these
corrections, each learned from the code or a probe:

- **`velo_export_arena_t` is not opaque in the strict sense.** §2.1 called it
  "opaque"; DEC-X-12 asked for `static inline` over `velo_arena_*`, and a
  `static inline` constructor needs the complete type. So the struct is
  COMPLETE in `cgexport.h` with one member, `velo__arena`, reserved-prefixed
  and documented as the generated code's — a host reads results through the
  values it was returned, never through the arena. (The wrapper uses the member
  directly for the pre-copy mark/rewind of rule 3.)
- **The arena trio is `_create` / `_reset` / `_destroy`**, not the `_new` /
  `_free` this document drafted in §2.1: CLAUDE.md's naming policy (`create` =
  allocates and initialises, `destroy` = releases) applies to a public C API,
  and the review caught it before the names froze. §2.1's code block above is
  the draft; cgexport.h and naming.md R67 are the shipped spelling.
- **Two host helpers the design did not list**: `velo_export_str_empty()` (the
  zero value, which the wrapper also returns on every refused path — a compound
  literal was avoided for MSVC C-mode portability) and
  `velo_export_str_from_cstr()` (a borrowing view). `velo_export_str_copy()` is
  the out-copy and is public so a host can put its own strings in an arena.
- **Review findings folded into the contract (rule 5 grew):** a NEGATIVE `len`
  is a named fault (unguarded, the in-copy wrote the terminator at `buf[-1]`
  inside an arena chunk, invisible to ASan); a re-entrant `<stem>_fini` is
  REFUSED (honouring it was an ASan-confirmed use-after-free of the arena the
  running body allocates from); the body runs ONLY if every in-copy succeeded
  (an in-copy OOM latches but returns the empty sentinel, and a body without
  fault edges ran on it — measured); in an infallible unit the latch is bound
  for the in-copies and rebound to NULL before the body, so a body OOM keeps
  the pre-S1 fatal posture instead of running on `velo_cg_oom_*` sentinels.
- **The checker's scalar set is three exact names.** Reusing the `@extern`
  table admitted a user `struct i32:` as a "scalar" (its fixed-width rows are
  not builtins elsewhere), which the collapsed emitter then `cg_fail`ed on —
  the collapse made a pre-existing hole loud, and `export_scalar_ok` now lists
  `int`/`float`/`bool` (+ `None` for returns) itself. A `-> T ! E` return gets
  its own message (DEC-X-13) instead of a spelled `'?'`.
- **A second fixture, `tests/integration/emit_lib/strkit.velo`,** exists for
  one arm: an INFALLIBLE unit's by-reference wrapper (no fault-site table; the
  position-less report), which no other fixture emitted.
- **The wrapper binds a latch whenever the signature is by-reference, not only
  when the body is fallible.** `velo_cgalloc` with NO latch bound reports and
  `_Exit()`s (fatal-by-design for a program); the in-copy allocates, so an
  infallible-but-string-taking export would have killed its host on OOM. With
  the latch bound the OOM is a `VELO_ERROR_OUT_OF_MEMORY` fault on the
  out-parameter. A by-reference-only unit has no fault-site table, so that
  fault reports position-lessly (line 0).
- **Re-entrancy has a real reproduction, not only a signal handler.** §2.9 said
  a velo body "cannot call back into C"; it can, through `@extern`. The pin is
  exactly that: `mathkit.velo`'s `reenter` calls a host hook
  (`tests/integration/emit_lib/mathkit_host.h`) which calls `mathkit_add` from
  inside, and the test asserts the inner call is refused with
  `VELO_ERROR_INVALID_ARGUMENT` and the zero value while the outer call still
  answers.
- **"Byte-identical for a scalar-only library" is a property of the COLLAPSE
  step, not of the final emission.** The `cx_export_params`/`ct_cname` collapse
  into `cx_export_mirror_type` was proven byte-identical on `mathkit` and
  `greeter` (unit AND header, HEAD binary vs collapsed binary) before any
  widening. The shipped scalar-only unit then differs from pre-S1 by the busy
  flag (`velo__lib.velo__busy`, set/cleared in every wrapper) and the header by
  one sentence about re-entrancy; the scalar SIGNATURES are unchanged (pinned
  as text), and no scalar-only header mentions an arena (pinned).
- **The S1 checker refusal is flat, not path-naming.** §6's recursive
  `export_type_ok` with field paths is S2's; S1 names the parameter AND its
  spelled annotation (`parameter 'xs' has type 'List[int]'`, `returns 'Point'`)
  within `VELO_LANG_EVAL_ERROR_MAX` (160 bytes — the first wording overflowed
  it and was cut mid-sentence; the type spelling is capped at 40 bytes with
  `...`).
- **`cmake_lib_gate.sh`'s exact-diff moved by one line** (`greet_name    =
  hello, ada`), as the S1 row predicted; `greeter.velo` gained `greet_name(name:
  str) -> str` and `host.c` shows the arena idiom.
- **Pins beyond the S1 row:** a legal `{NULL, 0}` input is the empty string
  (not a fault); the `-> bytes` return; four emitter neuterings replanted in a
  scratch copy each fail the integration test (aliasing out-copy; no busy
  guard; out-copy on the fault arm; no malformed-string guard), and the checker
  revert to `92171432` fails the typecheck row.

## S2 as shipped (2026-10-03) — deviations from the text above

§2.4, §2.7, §2.10 and §6 landed as written, with these corrections and
additions, each learned from the code, a probe or a review:

- **Enums cross at the TOP LEVEL too, not only as fields.** §2.7 described an
  enum field; the mirror `enum <stem>_E` exists for the field anyway and an
  enum is a C scalar with a name, so `task paint(c: Color) -> Color` is
  admitted (by value, no arena parameter — `export_ct_byref` is false for it).
  What it costs is one guard: an ordinal the declaration does not have is a
  NAMED fault (`VELO_ERROR_INVALID_ARGUMENT`), as an argument (a wrapper guard)
  and as a field (latched inside the in-converter), through a generated
  `<stem>__enum_ok_E(int64_t)` — an `==` chain, not a `switch`, because two
  members of a non-`@unique` enum may share a value and duplicate `case`
  labels do not compile; a `@flags` enum accepts any subset of its bits. This
  is §2.6's "unknown tag on input is a named fault" rule applied one slice
  early, to the type that has the same hazard.
- **The converter signatures carry a status, and the out-converter two
  arenas.** §2.4 drafted `<stem>__in_S(velo_arena_t *, const struct <stem>_S
  *, velo_cgdict_ii *seen)`; shipped is `(…, velo_cgdict_ii *, velo_error_code_t
  *)` — the in-converter must be able to REFUSE (a malformed string field, a bad
  enum ordinal) without an early return that would skip its sibling fields, so
  it latches into the wrapper's status and the wrapper's existing "body only
  if every in-copy succeeded" guard does the rest. The out-converter is
  `(velo_export_arena_t *velo__out, velo_arena_t *velo__arena, const struct
  velo_user_S *, velo_cgdict_ii *, velo_error_code_t *)`: the mirror nodes and
  strings go into the CALLER's arena (`velo_export_str_copy` needs the wrapper
  type), while the src→copy MAP lives in the LIBRARY arena in both directions
  — rewound at the call's end, so an out-copy leaves nothing but the result in
  the caller's arena (rule 2's "several results may accumulate" would
  otherwise accumulate a dead map per call).
- **The out-copy binds its OWN latch.** The body's latch is unbound right
  after the body (S1's "unbind first, it is not hygiene"), and the converter
  allocates through `velo_cgalloc`, whose unbound arm `_Exit()`s. So the
  wrapper binds `&velo__ostatus` around the out-converter and unbinds after;
  a non-success there is one fault — the caller's arena rewound to its
  pre-copy mark, a NULL result, `VELO_ERROR_OUT_OF_MEMORY` position-less —
  for the struct allocations and a string field's `velo_export_str_copy` alike.
- **One map per CALL on the way in, not per argument.** §2.4 described the
  map-threaded copy per value; the wrapper seeds `velo__iseen` once and every
  struct argument of the call shares it, so two parameters naming the same
  host struct are ONE object inside (`same(&p, &p)` is velo's reference
  identity, and it answers true). The pin's teeth: an unrecorded copy made the
  aliasing row fail and the cyclic-argument row recurse off the stack.
- **A converter is emitted only in the DIRECTION(S) its struct is reached in**
  (`export_types_collect` marks IN from parameters and OUT from returns,
  transitively through fields). A return-only struct gets `__out` and no
  `__in`, so S2 adds no unused `static` function of its own — the unit as a
  whole was never free of them (every boundary-copyable struct's
  `velo_cguser_copy_<S>`, and sometimes `velo_new_<S>`, is emitted whether or
  not it is called; pre-existing), which is why velo_add_library adds no
  `-Werror`.
- **A struct converter STOPS on a latched status** (review finding). The
  src→copy map is a `velo_cgdict_ii`: on OOM `velo_cgdict_ii_new` hands back the
  shared sentinel and `_append` skips silently, so a node would never be
  recorded, a back-edge would miss, and a cyclic graph would recurse until the
  host's stack overflowed — the node allocations can keep succeeding while the
  map's arrays cannot grow. Both converters' prologue therefore returns NULL
  the moment `*velo__err != VELO_SUCCESS`; nothing is lost, because the wrapper
  never runs the body or keeps the out-copy on a non-success status. (The
  first draft walked every sibling field after a refusal "so the author sees
  one message"; once the status is latched there is one message either way.)
- **A `bool` struct field is NORMALISED on input** (review finding, see the
  `int64_t` bullet below): the in-converter emits `velo__o->on = velo__src->on
  != 0`, so a host writing `.on = 2` produces a velo `True` rather than a value
  that is neither `True` nor `False` (measured before the fix: `f.on == True`
  and `not f.on` both false, `str(f.on)` "True"). The mirror field carries
  `/* a velo bool: 0 or 1 */`. Pinned by `test_a_bool_field_is_normalised`.
- **The drift guard is a compile error for NAMES, str and struct-pointer
  TYPES; for the scalar and enum types it is `_Static_assert`s** (review
  finding — §2.10's "any disagreement is a compile error" was true of names
  only: an `int64_t`/`double`/enum mismatch between mirror and internal field
  converts silently under `-Wall -Wextra`). The unit now pins, per scalar /
  enum field, `_Generic(((struct <mirror> *)0)->f, <T>: 1, default: 0) &&
  _Generic(((struct <internal> *)0)->f, <T'>: 1, default: 0)`, and per enum
  member `(int64_t)<stem>_E_M == (int64_t)velo_user_E___S___M` — so the
  converters' enum casts are value-preserving by assertion, not by two emitters
  agreeing.
- **The struct crossing is O(n²) in nodes and recursion-bounded** (review
  measurement: `velo_cgdict_ii_find` is a linear scan — a linked chain of 20k
  nodes takes ~0.075 s each way, 100k ~1.8 s; one C frame per node along a
  struct-pointer chain). Both limits are now stated in the generated header's
  mirrors paragraph and in cgexport.h. §7's S3 row requires a 10⁵-element list
  with "no quadratic path", so **a hashed pointer map is an explicit S3
  prerequisite** — the converters' map seam (`velo__seen`) is the one place to
  swap it.
- **The header's contract paragraph was stale** (review finding): it named
  `velo_export_arena_reset/_free` where S1 shipped `_destroy`, and gave only
  the string zero. Fixed; this breaks the str-only HEADER byte-identity with S1
  (the str-only UNIT is still byte-identical, and the signatures are pinned as
  text) — that identity was a slice-internal proof of the type-spelling
  collapse, not a contract.
- **Unpinned: the struct out-copy's OOM arm** (`velo__ostatus != VELO_SUCCESS`
  → caller's arena rewound, NULL, `VELO_ERROR_OUT_OF_MEMORY`), as S1's own OOM
  arms were — the only way to reach it is an arena that cannot grow mid-copy.
  The enum fault value `0` need not be a member of the enum (rule 3 says so).
- **The string FIELD in-copy is a helper, the string PARAMETER in-copy stays
  inline.** `<stem>__in_str(arena, velo_export_str_t, err)` validates and dups a
  field; S1's inline `velo_cgstr velo__v_<p> = {…}; velo_cgstr_dup(…)` for a
  top-level parameter is unchanged, because "str-only signatures byte-identical
  to S1" was a stated requirement of the slice. Two spellings of one copy,
  deliberately, and the field form is the one a future slice should fold the
  parameter form into if the byte-identity pin is ever retired.
- **`@align` reaches the header as `VELO_EXPORT_ALIGNAS(N)`** (cgexport.h:
  `_Alignas` in C, `alignas` in C++), with the `_Static_assert` receipt in the
  UNIT (`_Alignof(struct <stem>_S) == N`), not the header — `_Static_assert` is
  not C++. The header is still not includable from C++ for a reason that
  predates S2: cgexport.h includes `velo/arena.h` → `velo/types.h`, which uses
  `_Atomic`. Recorded, not fixed here.
- **A `bool` struct FIELD mirrors as `int64_t`.** The internal `struct
  velo_user_S` already spells a `bool` field `int64_t`: `field_ctype` routes a
  field annotation through the `@extern` fixed-width table first, and `bool`
  is a row there (`VELO_EXTERN_BOOL`), so it is classified `CT_INT` — a
  pre-existing representation fact, visible in every struct definition. The
  mirror follows `field_ctype` (it is the SAME walk, which is the drift guard),
  so the host sees `int64_t`; a `bool` parameter or return is `bool`. Fixing
  the classification changes every struct's layout and is a slice of its own.
- **The checker's path-naming refusal has a 32-byte path and a 24-byte spelled
  type in BOTH arms**, and each reason is ≤ 34 bytes (`a List (not yet: #350
  S3)`, `a Dict/Set (DEC-X-13)`, …), so a message with ordinary task and
  parameter names fits `VELO_LANG_EVAL_ERROR_MAX` (160) with its reason intact
  (review finding: the top-level arm first kept S1's 40-byte spelling and
  40-byte reasons, and `convert_all(mapping: Dict[str, List[Tuple[int, int]]])`
  cut the reason to `out of scop`; pinned by
  `export_long_annotation_keeps_the_reason`). The TOP-LEVEL shape
  keeps S1's wording (`parameter 'xs' has type 'List[int]', which cannot cross
  the C boundary`) with ` — <reason>` appended; the nested shape is `parameter
  'p': Point.tags is List[str] — a List (not yet: #350 S3)`. The path is
  spelled from the PARAMETER's own type (`Line.a.tags`, not `Point.tags`) —
  the access path from the value the author passed. The refinement test runs
  FIRST, because a refined type keeps its base's kind.
- **Refused by name, beyond §6's list:** a native (transparent) `@extern`
  struct ("an @extern C record" — the C side owns its layout already) beside
  the opaque handle; `char` ("a char (not yet)" — no mirror decision); a
  struct nested more than 64 distinct types deep (the checker's copy of
  `VELO_CG_MAX_STRUCT_COPY_DEPTH`).
- **Two pins the design did not list:** the struct named `i32` from S1's
  shadowing case now carries a `List[int]` field, so its refusal reads
  `i32.xs is List[int]` — only a walk that read `i32` as a STRUCT produces
  that; and `after(NULL)` (a None struct argument) faults INSIDE the body (a
  field read on None) and is reported like any body fault, pinning that a NULL
  argument is None rather than a wrapper refusal.
- **Imported-module naming is pinned through the real loader**: the codegen
  case `emit_lib_emits_imported_struct_exports` does `from ast import Ident`
  and asserts `struct mathkit_ast_Ident` / `mathkit__in_ast_Ident`; the single-
  file `emit_lib_case` helper cannot import, so the row loads the case itself.
- **Public helper names use a DOUBLE underscore** (`<stem>__in_S`,
  `<stem>__out_S`, `<stem>__enum_ok_E`, `<stem>__in_str`) so they cannot
  collide with an export: `<stem>_in_Point` would be the export of a task named
  `in_Point`. naming.md R68.
- **Name collisions a host can still construct:** a main-module struct named
  `<module>_<Type>` mirrors to the same tag as an imported `<module>.<Type>`
  (`ast_Binary` vs `ast.Binary` → `passlib_ast_Binary`) — a C compile error in
  the header, not a silent miscall; left as a known edge rather than mangled,
  since DEC-X-4 chose readable names over unforgeable ones.

## S3 as shipped (2026-10-03) — deviations from the text above

§2.5 (the list mirror) landed as written — `struct <stem>_List_<T> { <elem>
*items; int64_t len; }`, by value, `{NULL, 0}` the empty list, a struct element
an array of pointers — with these corrections and additions, each learned from
the code, a probe or a review:

- **The hashed map came FIRST, as its own step, and was proven behaviour-
  neutral before any list code existed.** `velo_cgptrmap` (cgobj.h: open
  addressing, linear probing, a power-of-two table kept at most half full, a
  Fibonacci hash of the address with the upper bits folded in, `{0}` the empty
  map) replaced the converters' `velo_cgdict_ii`. The whole S2 integration
  suite was green on it before S3's first list line, and the S2 UNITS were
  diffed against a genuine bf8d73d3 emission: the `strkit` and `greeter`
  UNITS byte-identical (every generated HEADER differs by the shared contract
  paragraph's new list sentences — deliberate, as S2's own contract fix was);
  in `mathkit`'s unit **exactly four spellings changed and nothing else** — the
  converter signatures' `velo_cgdict_ii *` → `velo_cgptrmap *`; the prologue's
  three lines `int64_t velo__key = …; int64_t velo__at = velo_cgdict_ii_find(…);
  if (velo__at >= 0) return (T *)(uintptr_t)velo__seen->velo__values[velo__at];`
  → two lines `void *velo__hit = velo_cgptrmap_find(velo__seen, velo__src); if
  (velo__hit != NULL) return (T *)velo__hit;`; the registration
  `velo_cgdict_ii_set(velo__arena, velo__seen, velo__key, (int64_t)(uintptr_t)
  velo__o)` → `velo_cgptrmap_set(velo__arena, velo__seen, velo__src, velo__o)`;
  and the wrapper's two seedings `velo_cgdict_ii *velo__iseen = velo_cgdict_ii_
  new(…)` → `velo_cgptrmap velo__iseen = {(const void **)0, (void **)0, 0, 0};`
  (the map is a by-value stack struct now, passed as `&velo__iseen` /
  `&velo__oseen`, so there is no OOM sentinel to guard against writing into).
  The OOM posture is unchanged: a growth that cannot allocate latches through
  `velo_cgalloc` and records nothing, and the prologue's "stop on a latched
  status" catches the unrecorded node before a back-edge can miss. The map
  keeps living in the LIBRARY arena in both directions (rule 2's "nothing but
  the result" in the caller's arena). The headers also moved, deliberately: the
  mirrors paragraph's and cgexport.h's LIMITS text no longer claims O(n²).
- **Measured: a 10⁵-element `List[Point]` crosses in ~10 ms out and ~7 ms in
  (Debug), ~42 ms / ~19 ms under ASan**, against S2's ~1.8 s each way for a
  10⁵-node struct graph. The integration test prints the two times on every
  run and bounds their sum at 5 s — a return to the quadratic path is seconds
  even unsanitised, the hashed path is milliseconds with ASan, so the bound
  has an order of magnitude of headroom on a loaded box.
- **A list crosses BY VALUE in BOTH positions** (`struct <stem>_List_int xs`
  as a parameter — two words, like `velo_export_str_t` — and as a return);
  §2.5 did not say which. It still counts as BY-REFERENCE for the arena rule
  (`export_ct_byref`): its `items` live in an arena whichever way it goes.
- **`List[str]` and `List[bytes]` are DISTINCT C types**, `<stem>_List_str` and
  `<stem>_List_bytes`, with the same `velo_export_str_t *items` layout — §2.5's
  tail list named `str` only. They are distinct velo types, so the honest
  mirror is two struct tags; a host cannot pass one where the other is
  expected, exactly as velo would not let it.
- **A `bool` ELEMENT is a C `bool`** (`bool *items`), unlike a `bool` struct
  FIELD, which S2 recorded as `int64_t`: the field's category is lost in the
  internal struct's representation (`field_ctype` routes the annotation through
  the `@extern` table), but a list element's type is read off the recorded
  TYPE (`elem->kind == VELO_LT_BOOL`), where the distinction survives. The
  in-converter normalises on the way in regardless (`? 1 : 0`).
- **The list converters take the identity map only for a STRUCT element.**
  Nothing else is identity-mapped, and an unused parameter is a warning in a
  host's `-Wextra` build (the parity cflags make `-Wunused-parameter` non-
  fatal, but a host's need not). So `<stem>__in_list_int(arena, src, err)` has
  three parameters and `<stem>__in_list_Point(arena, src, seen, err)` four;
  the out-converters likewise carry `velo__arena` (the map's arena) only for a
  struct element. The wrapper seeds `velo__iseen` only when some argument is
  a struct or a list of structs, and `velo__oseen` only for such a return.
- **A list-returning wrapper declares its zero FIRST.** `cx_export_zero` has no
  one-expression spelling of `{NULL, 0}` per element type that is portable to
  MSVC C mode (S1 avoided compound literals for the same reason), so the
  wrapper's first statement is `struct <stem>_List_<T> velo__o = {(<elem>
  *)0, 0};` and every refused path returns `velo__o`; the OOM arm re-zeroes
  the two members.
- **The in-converter mints the internal list at its final length and fills it
  slot by slot** (`velo_cglist_i64_blank`, a new cgobj.h constructor: zeroed
  slots, the OOM sentinel on failure, read back through the latched status) —
  no per-element append, no geometric regrowth. The out-converter mints the
  `items` array through `velo_cgalloc` in the CALLER's arena under the
  wrapper's out-copy latch (S2's mechanism), so an OOM there is the same
  position-less fault with the arena rewound. Both loops stop at the first
  latched status; the wrapper never runs the body on, or keeps, a partial list.
- **The `[]` path step.** A refused field inside a list's ELEMENT struct is
  path-named `Bag.items[].tags` (the element step marked), and when the list is
  the parameter itself the path starts at the element struct's own name
  (`parameter 'ps': Point.tags is Set[str]`), since there is no enclosing
  struct to hang `[]` on. A nested `List[List[T]]` is refused by name ("a
  nested List (not yet)" — S3 spells no by-value mirror for an inner list and
  it did not fall out naturally: the inner list would need its own by-value
  element slot and a second converter level), a list of a sum type names S4,
  and any other refused element keeps its own reason (`List[Dict[str, int]]`
  — "a Dict/Set (DEC-X-13)").
- **A list's own IDENTITY is not preserved** — recorded, not solved. The
  mirror is by value, so a velo list reachable twice in a graph crosses out as
  two independent `{items, len}` copies, and two host fields with the same
  `items` pointer cross in as two internal lists. Only STRUCT nodes are
  identity-mapped. Observable in velo only through mutation of one alias
  showing in the other; no fixture depends on it.
- **The element-type pin is one-sided.** For a struct's scalar/enum fields S2
  pins both the mirror's and the unit's field types through `_Generic`; for a
  list only the mirror side is pinned (`_Generic(((struct <stem>_List_float
  *)0)->items, double *: 1, default: 0)`), because the internal side is an
  `int64_t` slot for every element kind by construction — there is no second
  type to drift. A struct-element list's `items` is pinned as `struct <stem>_S
  **`; a drift in the list's FIELD type inside a struct mirror is a compile
  error by itself (a `struct List_int` cannot be passed where `struct
  List_str` is taken, nor assigned from an `out_list_str` return).
- **S2's typecheck rows that pinned a LIST refusal were re-pointed, not
  deleted**: `export_non_scalar_param_is_refused` / `export_list_return_is_
  refused` now use `List[List[int]]` (the one List shape still refused by
  name), and the three field-path rows (`export_struct_set_field_is_refused`,
  formerly `_list_field_`; the nested path; the return path) and the shadowed
  `i32` row use a `Set` field (DEC-X-13) in place of the `List` field, so
  every path-naming assertion they made still holds against a kind that is
  still refused. Five new rows: the positive `export_list_crosses_both_ways`
  (every element kind, all three positions), a list of a sum, the `[]` path,
  the top-level list's element path, and a refused element keeping its reason.
- **Review findings folded in (two Should-fix, four nits):**
  - **The list converters are `<stem>__lin_<T>` / `<stem>__lout_<T>`**, not
    the drafted `__in_list_<T>`: a struct converter is `__in_<tail>` and a tail
    may open with any module name, so `__in_list_Point` collided with the
    converter of a `Point` imported from a module called `list` (reproduced:
    gcc "conflicting types"). The `l` glued to the direction opens with a
    segment no struct helper can. naming.md R69 says so.
  - **A mirror-name collision is REFUSED at emit time**
    (`export_types_check_collisions`): a main-module `struct List_int` beside a
    `List[int]`, a module `List` beside a list, S2's `ast_Binary` beside
    `ast.Binary` — each used to redefine a tag in the header while
    `--emit-lib` exited 0 (reproduced). The closure's tails are spelled once
    and a duplicate is a cg_fail naming the C name and both kinds; pinned by
    `emit_lib_rejects_a_list_mirror_collision`. S2's "left as a known edge"
    note above is therefore superseded.
  - **An impossible `len` is a graceful OOM, never a wrapped allocation**
    (reproduced: `total({xs, 1 << 61})` wrapped `(size_t)n * 8` to 0, the
    allocation succeeded, and the fill wrote past the library's own buffer —
    an ASan SEGV inside the in-converter; on a 32-bit target a VALID
    2^29-element `List[bool]` reaches the same wrap). `velo_cglist_i64_blank`
    refuses an n above `SIZE_MAX / 8` the way velo_cgalloc refuses an arena
    that cannot grow (latched, or fatal with no latch bound), and the
    out-converter guards its `items` request the same way. Pinned in
    `test_an_in_copy_oom_skips_the_body`: `VELO_ERROR_OUT_OF_MEMORY`, the
    arena mark unchanged, the library usable afterwards.
  - The depth bound is stated exactly: a list's LENGTH adds no frame, but a
    chain nested THROUGH a list field costs two frames per level (the struct's
    converter calls the list's, which calls the element's) — cgexport.h, the
    header's mirrors paragraph and this section all say so now.
  - The struct converters' list-field arms `cg_fail` on a checker/emitter
    drift (an element `export_list_elem` cannot spell) instead of reaching
    `cx_export_mirror_tail` with a NULL declaration.
  - Rule 1 now says the wrapper never writes through a list's `items` on
    input (the mirror spells it non-`const` because one mirror serves both
    directions; a host holding `const` data casts).
- **Pins beyond the S3 row:** `List[bool]`, `List[bytes]` and `List[enum]` in
  and out (the row named int/float/bool/str/struct); a None element; a cycle
  through a list back to its owner struct, in and out (`Node.kids`); a list
  field inside a struct, in and out, with an empty velo list returning
  `{NULL, 0}`; the malformed `{items, len}` as an argument, as a FIELD, and a
  malformed string element inside a well-formed list, each with the arena mark
  unchanged; a fault with a list return; the host's `items` arrays freed before
  the results are read (ASan/LSan clean over the whole binary).


## S4 as shipped (2026-10-08) — deviations from the text above

§2.6 landed as written — `enum <stem>_X_tag { <stem>_X_NONE = 0, <stem>_X_A =
1, … }`, `struct <stem>_X { tag; union { struct <stem>_A *A; … } as; }`, the
tag the 1-based variant order translated to and from `struct_index` by a
generated `switch` each way, a `_Static_assert` on the variant count, `tag ==
0 ⇔ as == NULL` on output, the unknown-tag fault, by value in every position,
`List[sum]` as an array of the by-value mirror — with these corrections and
additions, each learned from the code, a probe or a review:

- **The curated `ast` set EXPORTS — the whole closure.** A `--emit-lib` unit
  importing `ast` and naming `Expr`, `Stmt` and `TaskDecl` in its signatures
  emits mirrors for all 23 + 15 variants (`Opaque` is a member of BOTH sums
  and carries each sum's own tag: `astpass_ast_Expr_Opaque = 23`,
  `astpass_ast_Stmt_Opaque = 15`), every `List[SourcePos]` (gitea #358's
  trailing `pos` field), `Type` with its `List[Expr]` extents, and the whole
  compiles under `-Wall -Wextra`. The audit of `ast.velo`'s field shapes:
  `int`/`bool` (S2), `str` (S1), the three enums `BinOp`/`UnOp`/`AssignOp`
  (S2), a struct pointer (`Type`, S2), a sum by value (`Expr`/`Stmt`, S4),
  `List[struct]` (`SourcePos`, `Type`, `KwArg`, `Param`, `Field`, `Meta`, S3)
  and `List[sum]` (`List[Expr]`, `List[Stmt]`, S4). No `List[List[T]]`, no
  Dict/Set, no generic, no `@extern` handle, no protocol — nothing is refused
  by path and nothing was dropped. `MacroError` (an error struct) is not
  reached by any export signature and so is not emitted.
- **A NULL payload under a KNOWN tag crosses IN as None**, not as a fault.
  §2.6 named only the unknown-tag fault; a host writing `{Binary, {NULL}}`
  (say, after clearing a pointer without re-zeroing the tag) gets the same
  reading the OUT side gives an OOM-latched `{tag, NULL}` — `obj` is the test,
  never the tag (DEC-LG-7), applied symmetrically. The alternative (a named
  fault) would make the one representation of "nothing here" that the
  internal value model already uses illegal at the boundary; the header and
  cgexport.h rule 1 say so. Pinned (`hollow` in
  `test_sums_cross_both_ways_and_translate_their_tags`).
- **The out-converter's `default:` latches `VELO_ERROR_INVALID_ARGUMENT`
  rather than returning a silent NONE.** On a checked program a sum value
  holds only its variants, so the arm is unreachable; spelled as a latch so
  that a drift between the checker's variant set and the unit's switch is a
  reported fault, never a value quietly read as None.
- **The in-converter's unknown-tag arm allocates NOTHING** — the `switch`
  precedes every allocation for that value — which is what makes "the
  caller's arena is untouched" true in every position (argument, field, list
  element, nested three deep): the out-copy never runs on a latched status,
  and the library arena is rewound by the wrapper regardless. Pinned at all
  four depths in `test_an_unknown_sum_tag_is_a_named_fault`.
- **The converters are `<stem>__sin_<X>` / `<stem>__sout_<X>`**, on R69's
  glued-letter rule (`__lin_`/`__lout_` for lists): a struct helper opens
  `__in_`/`__out_`/`__enum_ok_` and a tail may open with any module name, so
  the sum family needs a segment no struct helper can produce. naming.md R71.
- **`export_elem_mapped` is the ONE predicate for which lists carry the
  identity map** (a struct OR a sum element — the sum's payload is a struct
  reached through the sum's converter), read by the list converter
  signatures, the struct converters' list arms and the wrapper's map seeding.
  S3 spelled `e.ct == CT_STRUCT` inline at each of those sites; a sum element
  would have drifted one of them.
- **A sum VALUE is not identity-mapped; its PAYLOAD is.** A sum is two words
  by value (like a list mirror), so the map is keyed on the variant struct's
  pointer inside the sum's converter, through the variant's own converter.
  That is what makes a struct reachable through a sum edge and a plain struct
  edge one object, and a cycle closing through a sum field terminate
  (`ring_cells`/`walk` in astpass.velo, both directions).
- **A `List[sum]` slot is re-minted as a `velo_cgproto_cell` on the way in**
  (the internal slot holds a POINTER to an arena cell, never the pair —
  ct_slot_cell) and dereferenced through `velo_cgproto_slot_get` on the way
  out, where a 0 slot (an OOM-latched cell) reads as None. The cell is minted
  in the LIBRARY arena, like every in-copy.
- **The header's shared prose grew ONLY under a sum** (the mirrors paragraph's
  sum sentences and the contract paragraph's sum zero are emitted iff the
  closure reaches a SUM_DECL), so every sum-free unit AND header is
  byte-identical to S3's — mathkit, strkit and greeter re-emitted and diffed
  against a genuine ada6158f emission: identical, unit and header. S2 and S3
  each broke header identity by a shared-paragraph edit; S4 does not.
- **Found live and refused by name: `@abi[prefix=<stem>]` in a `--emit-lib`
  unit.** The first astpass fixture carried `@abi[prefix="astpass"]` to dodge
  a `velo_user_ring` link collision with mathkit, and the unit then failed to
  compile on `conflicting types for astpass_count_binary` (the internal
  symbol and the exported wrapper share one spelling) and `redefinition of
  struct astpass_Cell` (the internal struct and its mirror). The lib-mode gate
  now refuses the shape on the `init`/`fini` precedent; pinned by
  `emit_lib_rejects_abi_prefix_equal_to_stem`. The fixture itself carries no
  `@abi` at all — the checker refuses the attribute in an IMPORTED module, and
  the VM twin imports the fixture — so its `ring` is named `ring_cells`
  instead (two units under one default prefix may not share a task name).
- **The VM/native agreement pin is one oracle with two readers.**
  `astpass_main.velo` imports the fixture by file name, calls the same
  exports under the VM, and prints one line per call; `run_tests.py`
  (`emit_lib_astpass_vm_twin_matches_oracle`) diffs that against
  `astpass.expected`, and the host test builds the same inputs with
  designated initialisers and diffs ITS printout against the same file
  (`test_astpass_printout_matches_the_vm_oracle`, the path handed in as
  `VELO_ASTPASS_EXPECTED`). A tag translation or a None rule mis-lowered on
  the C side shows as the host disagreeing with the VM about a line.
- **RESIDUE, not S4's: `ast.expr_to_source` does not lower natively.** The
  native `match` gate declines a `match` whose arms bind one capture NAME to
  two types (`value`: a `Bool`'s bool and a `Propagate`'s Expr) or name more
  than 16 captures (`eu_match_capture_ctypes_consistent`, codegen_gate_stmt.c
  -- a generator-body belt, retired by gitea #782 when the step struct got a
  member per (name, identity));
  the emitter declares one C local per capture name at match scope, so the
  gate is honest. The fixture therefore carries a small local printer
  (`_src`) in `expr_to_source`'s spelling, with distinct capture names
  (`bop`/`uop`). Lifting the limit is a match-lowering slice (per-arm capture
  scoping), filed as residue; it does not block the ast set's exportability.
- **The checker's variant path step is `<Variant>`**: `Holder.v<Rect>.tags`,
  `Shape<Rect>.tags` when the sum is the parameter (the sum's own name opens
  the path, as a list parameter's element struct does), `Bag.items[]<Rect>
  .tags` through a list — §6 drafted no spelling for the step.
- **Review findings folded in (two Should-fix, six nits):** the wrapper's
  sum out-copy arm reports the LATCHED status, not a literal
  `VELO_ERROR_OUT_OF_MEMORY` — the out-converter's drift `default:` latches
  `VELO_ERROR_INVALID_ARGUMENT`, and that is what the host now sees (the
  struct and list arms keep the literal: only an OOM can latch in them unless
  a sum is reached through a field, which is recorded here as the one
  position where the drift code would still read as OOM — unreachable on a
  checked program); `docs/lang/README.md`'s `@export` section gained the sum
  paragraph and lost its "a sum is S4" refusal example; the NONE wording says
  both halves (a NULL payload is None whatever the tag, AND a NONE tag is
  None whatever the payload — under `NONE` the tag decides); the host test's
  three compound literals became designated-initialiser declarations plus
  assignments; the collision guard now spells a sum's derived `<X>_tag` enum
  too and refuses a variant spelled `NONE` by name (either used to be a C
  error inside the generated header); the `@abi` refusal names the DEFAULT
  prefix as well (a file stemmed `velo_user.velo` is refused with a message
  that no longer blames an attribute the author never wrote); and two more
  typecheck rows pin the variant path through a sum RETURN and a
  `List[Shape]` PARAMETER. Not done: an `Opaque` node through both sums at
  run time (its two tag numbers are pinned; the translation is the same
  generated switch every other variant takes).
- **Pins beyond the S4 row:** the tag values as NUMBERS for both ast sums and
  the local one (an untranslated tag would misread every node, since ast
  declares `SourcePos` and `Type` before `Ident`); a struct in two sums; the
  `_Static_assert` text; a sum-returning FAULT (`nth_arg` out of range: the
  zero `{NONE, {NULL}}`, a positioned report, an untouched arena); a
  zero-initialised sum field read as None; the `negate`/`square`/`echo_expr`
  sharing trio; `Stmt` and `TaskDecl` (a struct pointer, a `List[struct]`, a
  `List[sum]` body) in and out; the codegen row's variants deliberately
  declared after two unrelated structs so struct_index (2, 3) and tag (1, 2)
  never coincide.

## S5 as shipped (2026-10-09) — deviations from the text above

§4 landed as drafted — DEC-X-9 option (b): `astvalue.c` untouched and the
one copy of node-shape knowledge; a GENERIC shape-table converter in a new
`exportvalue.{h,c}` (velo_lang); the emitter writing one table per struct
(`<stem>_shape_<Type>`, `velo_export_shape_t`) and per sum (`<stem>_sum_<X>`,
`velo_export_sum_t`) from the SAME `items` walk as the mirror, every number an
`offsetof`/`sizeof` on the mirror's own member; thin `velo_astexport_reflect_*`
/ `_reify_*` wrappers declared in astvalue.h; `Opaque.handle` as the int it
is — with these corrections and additions, each learned from the code, a
probe or a review:

- **The table carries WIDTHS, not only kinds.** §4's sketch had `offset` and
  `kind`; the shipped `velo_export_field_t` also has `size` (the member's
  `sizeof`) and, for a list, `elem_kind` / `elem_size`, plus a `name` for
  diagnostics. The kind alone cannot say how wide a slot is: a `bool` struct
  FIELD is an `int64_t` (S2's recorded representation fact) while a `bool`
  list ELEMENT is a C `bool`, and an enum is its C enum's width — the reader
  reads "an integer of `size` bytes" and lets the kind decide what the
  integer means. The sum table likewise carries `size`, `tag_offset`,
  `tag_size` and `as_offset`, so the reader never assumes where `tag` and
  `as` sit.
- **Lists are read through ONE shared layout, `velo_export_list_view_t`
  (`{void *items; int64_t len;}`), and every generated `struct
  <stem>_List_<T>` is `_Static_assert`ed against it in the unit** — a layout
  pin, like the sum's variant-count pin, rather than three more offsets per
  list field.
- **A shape meets a declaration by NAME, against a CANDIDATE SET, not a
  program.** §4 said "resolved once per session into a decl→tag map"; the
  shipped `velo_exportvalue_ctx_t` is handed the candidate STRUCT_DECL nodes
  the VM values are tagged with (for the curated set, `velo_astvalue_decls_t`'s
  own array) and resolves a shape's `velo_name` (`ast.Binary`: the part after
  the last dot) to the one candidate with that bare name, cached per ctx.
  The compiler's program need not import `ast` at all for this to work —
  what matters is which decls reflect tagged the values with, and those come
  from the harness the decls were collected from, exactly as the primary
  round trip already works. No match, or two candidates sharing a bare name
  (two modules may each declare a `Range`: the checker allows it, so the set
  a caller hands over must not), is a named refusal, never a guess. A sum's
  variant is found the same way: the value's own decl against the resolved
  variant shapes, in tag order.
- **Both directions are map-threaded** (a small open-addressing map keyed on
  the source node — the VM struct going out, the mirror pointer coming in —
  the compiler-side twin of `velo_cgptrmap`, which lives in cgobj.h and
  cannot be included here: its latches are `static VELO_THREAD_LOCAL` slots
  meant for the generated unit alone), so sharing and cycles cross the
  bridge intact, pinned by a two-cell VM ring that the LIBRARY then walks
  (`astpass_walk` over the bridged mirror: 7 steps, sum 10) and a
  library-built three-cell ring read back as a VM ring. A sum value is never
  mapped; its payload struct is — the generated converters' rule.
- **`StructDecl`/`Field` get a shape table through one more fixture export**
  (`astpass.velo`'s `struct_field_count(s: StructDecl) -> int`): the pair is
  reflect-only (never reified, ast.velo's own doc), so no pass takes or
  returns it and the S4 closure never reached it; the S5 pin wants EVERY
  curated kind, so the fixture names it once. The VM twin's oracle is
  unchanged (nothing calls it there).
- **The wrappers report a conversion refusal through `reify_err`** — the one
  diagnostic channel `velo_astvalue_ctx_t` has, in BOTH directions, under its
  set-once rule, the message opening `bridge:`. A reflect that converted
  nothing has no other place to say why, and adding a field to the ctx would
  have meant touching astvalue.c's `ctx_init`.
- **A None sum mirror reifies to NULL with a message** (`the ast.Expr mirror
  is None (tag 0 or a NULL payload): no node to reify`), rather than handing
  reify a non-struct value it would refuse without saying this; the
  TaskDecl twin says the same for a NULL mirror.
- **The corpus leg lives in ast_roundtrip.c as a third leg behind a `bridge`
  parameter** (`velo_ast_roundtrip_bridge_t { taskdecl_shape }`, three new
  report counters `bridge_ok` / `bridge_mismatch` / `bridge_error`), run only
  off a primary `ok` and comparing the BRIDGED reified tree against the
  PRIMARY reified tree with positions (two trees reified from VM values that
  must be identical have nothing to tolerate). The `velo` binary passes NULL
  (it links no `--emit-lib` library); `tests/integration/test_lang_astexport.c`
  — a new binary beside `test_lang_emit_lib`, linking the same astpass unit —
  sweeps `examples/` + `apps-velo/` through it and asserts `bridge_ok == ok`
  (1697 of 1697 tasks over 207 programs, measured), not a floor a silently
  skipped leg could satisfy. The ASan tier runs it like every integration
  binary.
- **The shape tables' names are PUBLIC objects, so they share C's ordinary
  identifier namespace with the exports** — an `@export` task named
  `shape_Point` beside a struct `Point` would redefine `<stem>_shape_Point`.
  `export_types_check_collisions` refuses both families by name (naming.md
  R72); pinned by `emit_lib_rejects_a_shape_table_collision` /
  `_sum_table_collision`.
- **Byte-identity: scalar-only and str-only units and headers are unchanged;
  every unit whose closure holds a struct, sum or list grows** the tables (and
  the list-layout pins) in the unit and the `extern` block in the header —
  the tables are the slice, so this is the intended change, not a drift.
- **Depth bound:** `VELO_EXPORTVALUE_MAX_DEPTH` (1024 STRUCT nesting levels;
  a sum or a list adds none — a sum's variant is the struct level, a list's
  elements are walked iteratively) beside astvalue's 200-expression reify
  bound, each expression one struct here, so the bridge never refuses what
  reify would accept.
- **Review findings folded in (one Blocker, five Should-fix, seven nits):**
  - **A shape is validated against its declaration when it is resolved**
    (Blocker): field count AND every row's name, row for row. Without it a
    library compiled before a field was added to `ast.velo` — exactly §5's
    additive case, which S6's freshness gate does not yet close — minted a
    VM struct with too few slots and astvalue's positional reads overflowed
    it (ASan-reproduced by the reviewer). Pinned by a one-field `ast.Binary`
    shape and a misnamed one, both refused by message.
  - **An enum ordinal is range-checked through an enum TABLE**
    (`velo_export_enum_t`: the members' values and the `@flags` bit, emitted
    unit-private as `<stem>__enum_<E>` and pointed at by every ENUM row, a
    field or a list element) — the shape-table twin of the unit's
    `__enum_ok_<E>`, so the two readers of one mirror refuse the same
    ordinals; before it a bad `op` silently became `+` through astvalue's
    ordinal-to-token fallback. Checked in BOTH directions.
  - **An unknown sum tag is refused whatever the payload** — the range check
    precedes the NULL-payload None reading, as in the generated in-converter's
    `default:` arm.
  - **The bridge leg silences the census hook** around its own reflect: it
    walks the same task a second time and was tallying every Opaque twice.
    Pinned by equal census totals with and without the bridge.
  - **A mirror is allocated at its own alignment** (`velo_export_shape_t`
    gained `align` = `_Alignof` the mirror; `velo_arena_alloc_aligned`), so a
    `@align[N]` struct's mirror honours its VELO_EXPORT_ALIGNAS(N).
  - **Every converter arm runs under a test**: astpass gained `Scalars` (a
    float field; lists of int / bool / enum / str / bytes / float) with
    `scalar_total` / `scalar_echo`, and a hand-built VM value crosses out —
    read through the mirror's typed members (the one-byte `bool` element, the
    `double`) and by the library — and back, deep-equal.
  - Nits: `check_bridge_leg` sits above `check_one_task`'s own comment; the
    INT / ENUM / BOOL arms are STRICT about the VM kind (a bool where an int
    was declared is a refusal, not a normalisation — the drift class a
    checked program never produces); the depth-bound wording above and in
    exportvalue.h says struct levels only; the layout pin walks `sub` / `sum`
    transitively from the roots and asserts it reached every one of the 48 struct
    tables (45 curated + Scalars, Cell, Stop), not a hard-coded list; naming.md R72 names the two
    ctx-internal typedefs; a `reify_decl_list` that produces other than one
    declaration sets a `bridge:` message. Left as recorded, optional: the
    collision guard does not refuse an ENUM named `shape`/`sum` whose MEMBER
    spells a struct's tail (`<stem>_shape_Point` as an enum constant) — a
    name that already breaks the naming rules, caught by the host's compile.
- **Pins beyond the S5 row:** the malformed-mirror refusals (a tag outside
  the enum, a negative string length, a NULL list with a length, a shape
  naming no candidate, a VM value that is no variant of the sum) each named
  by field path; a known tag over a NULL payload and tag 0 both None; the
  wrappers' Expr / Stmt / TaskDecl round trips with a KwArg, a nested
  If-in-For, two decorators, a `mut` parameter; an Opaque reified through a
  handle the ctx never issued is refused.
- **Teeth, and what the round trip CANNOT see.** Plant 1 (the emitter's rows
  rotated: row `i` describing field `i+1`) in a scratch copy fails all seven
  bridge tests — the per-kind comparator by field path (`ast.Ident.pos: a
  non-list value where a List was declared`) and the corpus leg with 1697
  bridge errors — while the S4 host suite stays 38/38 green, which is why S5
  has pins of its own. Plant 2 (a CONSISTENT swap: `lhs`'s row carrying
  `rhs`'s offset and vice versa) passed every round trip and the corpus leg
  — the same table drives both directions, so a consistent swap writes into
  the wrong slot and reads it back from the same wrong slot — and was caught
  only by the header spot check. Two pins were added for that class, both
  independent of the table's own reading: every table's offsets must
  strictly increase in declaration order (C lays members out in order, so
  ANY permutation of offsets breaks monotonicity;
  `test_shape_tables_are_laid_out_in_declaration_order`, over every shape
  the two sums reach plus the non-variant structs), and the LIBRARY reads a
  bridged mirror by field name at the compiler's offsets
  (`test_the_library_reads_a_bridged_mirror`: a bridged `1 - 2` renders
  `(1 - 2)`, a bridged task's first statement and return type are the
  source's, the library's `negate` result reifies and re-renders equal).
  The codegen text pins catch both plants at emit time for the fixture's
  own fields. Recorded as the limit of the round-trip pin: it proves the two
  readers AGREE, and agreement alone cannot distinguish a mirror from a
  consistently mislabelled one — only a reader that does not use the table
  can.

## S6 as shipped (2026-10-09) — deviations from the text above

The §7 row landed as drafted — `tools/check_gen_fresh.sh` re-emits a library
unit with `--emit-lib --emit-lib-header` to a temp path, diffs BOTH outputs
and `--fix` writes both; `check_gen_fresh_selftest.sh` gained the two-output
cases and their teeth; the README's `@export` section, `docs/modules.md`'s
checked-in-unit section, `NEWS.md` and naming.md were written — with these
decisions, each recorded because the row left it open or because the tree
argued against the row's spelling:

- **The sibling header is `<x>.gen.h`, not the `<x>.h` the row (and §5's last
  bullet, and "How this unblocks #351") spell.** The emitter's default
  `<stem>.h` is right for a host's build directory, where the header is a
  build product nobody formats or commits. A CHECKED-IN header is generated
  text exactly as its unit is, and what keeps a formatter off generated text
  here is `.clang-format-ignore`, whose globs key on the `.gen` infix:
  clang-format honours that file, and `tools/verify.sh`'s format-in-place
  rung and the pre-commit hook's rung 1 act THROUGH clang-format on every
  modified `*.c`/`*.h`, so they skip exactly what it lists and nothing else
  (`.claude/settings.json`'s read-deny is spelled `*.gen.c`/`*.gen.h` for
  the same reason). The review corrected the first draft's claim that those
  rungs key on the infix THEMSELVES — they do not, and the ignore file held
  only `modules/*/*.gen.c`, so a checked-in `<x>.gen.h` would have been
  reformatted exactly as the rationale said a plain `<x>.h` would (measured:
  `clang-format --dry-run` on a `modules/x/x.gen.h` reported violations; the
  `.gen.c` beside it none). `modules/*/*.gen.h` was added to the ignore
  file in this slice, which makes the claim true for `modules/`; a unit
  checked in elsewhere brings its own glob. A plain `<x>.h` matches no glob,
  so it would be reformatted by the first ladder that touched it and then
  fail the freshness gate on the same run with the formatter as the silent
  writer — the trap `.clang-format-ignore`'s own header records reproducing
  twice for the `.gen.c` half. The spelling costs the emitter nothing: the unit
  `#include`s the header by the BASENAME it was emitted under (main.c's
  `path_basename`), so `--emit-lib-header <dir>/<x>.gen.h` is the whole
  change for #351's emit command. naming.md R73 records the file-name rule.
- **How the gate RECOGNISES a library unit: by the sibling, nothing else.**
  The row did not say. The options were a marker in the generated text (the
  unit's own banner does say `A LIBRARY unit (--emit-lib)`), a manifest, or
  the pair on disk; the pair is the least magic — the gate already reads its
  inputs off the directory, and a unit's kind is then a fact about the files
  rather than about a string the emitter might reword. A `.gen.c` with a
  `.gen.h` sibling is re-emitted with `--emit-lib` into a temp DIRECTORY
  under the checked-in basename (so the unit's `#include` line matches —
  measured: identical md5 for a unit emitted beside two different header
  directories); one without is re-emitted with `--emit-module` as before.
  Misreading the kind is loud in both directions, which is what makes the
  rule safe to be this simple: `--emit-lib` refuses a program with a `main`
  and `--emit-module` refuses one without (both probed), so a module beside
  a stray header, or a library whose header was deleted, is a failed emit
  (exit 1 with velo's own diagnostic), never a fresh verdict. A `.gen.h`
  with no `.gen.c` twin is exit 2, the orphan shape of the existing "no
  `.velo`" rule.
- **A LIBRARY UNIT EMBEDS ITS SOURCE PATH AS PASSED — the review's Blocker,
  and the one thing the hand exercise could not see.** An `--emit-lib`
  unit's `velo__sites[]` fault-position table spells the source argument
  verbatim in every row (the reviewer's astpass unit had 100+ rows like
  `{"modules/astpass/astpass.velo", 61, 5}`); a module unit has no such
  table (0 rows in all 15 checked-in units), which is why the module arm
  never showed it. ctest hands the gate `${CMAKE_SOURCE_DIR}/modules`, an
  ABSOLUTE path, so a pair emitted with the relative command the first draft
  documented read as STALE under the gate with the whole sites table as the
  diff (reproduced in the review: `fresh 15 / 16`, rc 1) — and emitting with
  an absolute path instead would bake one clone's path into the file and
  make it stale in every other clone and lane. The hand exercise missed it
  by spelling the path the same way both times; the first selftest missed
  it because its fake `velo` never echoed its source argument. As shipped:
  the gate runs the library emit FROM THE UNIT'S OWN DIRECTORY with bare
  basenames (`cd "$sdir" && "$velo" --emit-lib --emit-lib-header "$hfresh"
  "$sbase"`, the one spelling every clone and every cwd agree on; verified
  byte-identical `.gen.c` and `.gen.h` from two different directories, the
  sites reading `{"astpass.velo", 61, 5}`), absolutises `$velo` and `$tmp`
  first so both survive the `cd`, and prints the fix line in that exact
  `cd <dir> && … <x>.gen.h <x>.velo > …` form, once per unit; the module
  arm is untouched. The fake `velo` now prints `/* <src arg> */` into the
  unit and the committed fixture is written with the basename, so case 7
  (absolute dir) and the new case 13 (the same tree gated through a
  RELATIVE dir from another cwd, and once more with a relative `velo` path)
  fail on any spelling but the basename — both red on the first draft.
  The README, `docs/modules.md` and R73 all spell the `cd`-and-basenames
  emit command.
- **The count stays in UNITS.** `generated units fresh: N / M` and
  `regenerated N / M` count a pair as one unit; the `STALE:` /
  `REGENERATED:` lines name files, so a stale header alone reads as
  `STALE: <x>.gen.h …` under `fresh: 0 / 1`, and `--fix` writes exactly the
  files that differ (a fresh `.gen.c` beside a stale header is left
  byte-identical, pinned).
- **No `--emit-lib` unit is checked in today, so the selftest is the pin.**
  The real-velo path was exercised by hand on an `astpass.velo` pair in a
  scratch directory (fresh 1 / 1; a stale header alone exit 1 naming the
  header with the `--emit-lib` fix line; `--fix` repairing it; a stale unit
  alone; an orphan header exit 2) and the real `modules/` tree still reads
  15 / 15. The selftest's library arm (cases 7–13: a fresh pair 2 / 2 beside
  a module unit; a stale header ALONE exit 1 naming the header and NOT the
  unit, with the fix line spelling the library emit, printed once; a stale
  unit alone; `--fix` on both halves counting one unit; `--fix` on the
  header only leaving the unit's md5 unchanged; an orphan header exit 2; the
  clone-independence case) was proven to have teeth two ways: against the
  pre-S6 script, 8 of the original 29 cases fail (case 8 among them, though
  on its "names the HEADER" assertions — the old script exits 1 on that
  tree for a different reason, re-emitting the library as a module, which
  is why the honest plant is the next one); and against a copy of the new
  script with ONLY the header `judge` call replaced by `:`, exactly the
  header cases fail, the stale-header-alone case reading `generated units
  fresh: 2 / 2`. (A first plant that DELETED
  the call left an empty `if` body — a shell syntax error that failed all 24
  non-usage cases, i.e. the "compile error scored as teeth" trap CLAUDE.md
  names; it was replanted as `:` before being scored.) The fake `velo`'s
  `--emit-lib` arm prints `#include "<header basename>"` first so that a gate
  which re-emitted under any other temp name would see every library unit
  as stale on that line — case 7 is what holds the basename rule.
- **What #351 still owes when it checks the first pair in**, stated here so
  it is not rediscovered (the review added the tidy items): its directory
  joins the gate's ctest `COMMAND` (the scan is per directory handed in —
  `modules/` today); a glob for the pair joins `.clang-format-ignore` (the
  two globs there cover `modules/` only, and "How this unblocks #351" puts
  the pass under `src/velo/lang/passes/`); the full `tidy` target's source
  filter learns the pair (its regex covers all of `src/`, so a unit there is
  otherwise tidy-gated on classes that are normal for emitted C); the two
  diff-scoped tidy pathspec excludes — `tools/verify.sh`'s and
  `.githooks/pre-commit`'s `':!modules/*/*.gen.c'` — learn it too, kept
  IDENTICAL (the hook/ladder twin rule); and the pass's own emit command is
  the `cd`-and-basenames spelling, for the reason the Blocker bullet gives.
  `api_documented` is untouched — it reads `src/velo/lang/stdlib/*.velo`
  and nothing here is a stdlib row.
- **naming.md gained one row, R73 (the FILE names), and no C-name row**:
  every family the §7 row lists — `velo_export_str_t`, `velo_export_arena_*`
  (R67), `<stem>_<Type>` / `<stem>_<module>_<Type>` (R68),
  `<stem>_List_<T>` (R69), `<stem>_<X>_tag` / `<stem>_<X>_NONE` (R71), the
  shape tables (R72) — had already been given its row by the slice that
  minted it, as the freeze requires; R73 cross-references them rather than
  duplicating.
- **The README section was reorganised, not rewritten from nothing.** The
  per-kind prose S1–S4 wrote is pinned text (the header excerpts are what
  `test_lang_codegen`'s `emit_lib_*` rows assert) and stayed; what was added
  is the one-table summary of every mirror spelling with its pass/return/
  fault forms, the arena-per-session idiom (`_reset` between batches), the
  S5 shape-table paragraph, a "Versioning" subsection carrying §5's four
  rules, a "Checking a library in" subsection, and the sibling-packaging
  paragraph's stale "structs and enums" list brought up to lists and sums.
  `NEWS.md` had no S4 or S5 entry, so the one S6 entry covers S4–S6 and
  closes the epic there.
