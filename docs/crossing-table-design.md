<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# #314 — one description of each boundary crossing (design + S1 as built)

## Census (master 16f952b2)

Crossing EDGES and where each decides today:

| Edge | Gate (admission) | Emitter (mechanism) | Checker |
|---|---|---|---|
| E1 spawn argument | `native_spawn_ok` (codegen_gate_spawn.c) + `spawn_consumes_binding_safely` | `emit_native_spawn_arg` / `byref_copy_kind(copy_str=false)` / `param_arg_copy_kind` (pfor marker) / `param_needs_arg_region` (4 sites) | `mark_moved_spawn_args` (Socket/File MOVE, #110/#262) |
| E2 sync-call-to-async ARG | `async_call_inputs_alias_free` (codegen.c ~3605) | `lower_native_async_spawn_call` | — |
| E3 method RECEIVER | `struct_param_cross_mode` (COPY/BORROW/DECLINE, #292; every struct parameter since #454) — one predicate, gate + emitter | same | — |
| E4 sync-call-to-async RESULT | `async_callee_fences_ok` result arm (struct / errunion / scalar / str only) | `lower_child_future_fulfill` | — |
| E5 `await` result | `domain_await_ok` (struct / cgproto / aligned-copy / 6 container ctypes / tuple) | `emit_native_async_run` ~10409-10439, `task_ret_cgproto_crosses_boundary_ok` | — |
| E6 `select` capture | `native_select_ok` (scalar / enum / str / aligned-copy / cgproto elem / errunion / tuple / struct since #732 — NO container) | select emitter | — |
| E7 channel send / recv elem | `chan_elem_crosses_boundary_ok` (both ends), `byref_copy_kind(copy_str=true)` | send/recv park emitters | `chan_elem_boundary_ok` (typecheck.c ~2931) |
| E8 parallel-for shared buffer | `pfor_spawn` marker in `param_arg_copy_kind` | same | desugar |

Per-TYPE predicates the edges combine (each re-spelled as a disjunction at every edge):
`ct_is_scalar`, `CT_STRING`, `chan_arg_shares_task_boundary`, Socket/File, `struct_is_extern_handle`,
`struct_crosses_boundary_ok` (node) vs `struct_decl_boundary_copyable` / `struct_decl_crosses_boundary_ok` (decl),
`cgproto_type_crosses_boundary_ok` (param annot) vs `cgproto_elem_type_crosses_boundary_ok` (elem type) vs `task_ret_cgproto_crosses_boundary_ok`,
`tup_cname_buf && tuple_crosses_boundary_ok`, `container_crosses_boundary_ok` + the "dict of cgproto" pre-decline (copied at E1 and E5),
`type_crosses_by_aligned_copy`.

Observed asymmetries (cells that differ for the same TYPE across edges; each is either a deliberate lifetime/aliasing reason or drift — the table forces each to state which):
- E4 (sync-call result) admits no sum/protocol, tuple, container, Array; E5 (await) admits all of them. (#948 closed it for sum/protocol, tuple and container: the hidden child's fulfill already keys on the E5 cell. Array remains.)
- E4's Chan and shared-collection cells SHARE (DEC-68-30): the hidden child mints into its caller's channel pool (`task_borrows_caller_chans`), and its fulfill reads the E4 cell where E5 refuses a handle. E5 / E6 still REFUSE them.
- E6 (select) admits no container (a struct since gitea #732); E5 admits both — same child-fulfill path per the comments.
- A File RESULT (E4/E5/E6) MOVES like a Socket since #468 (`velo_lang_file_fulfill_moved` / `_adopt_moved`, both backends); it was a REFUSE cell. A native select capture of either handle adopts like an await. A File or Socket NESTED in a result stays refused (the member column).
- E1/E5 decline dict-of-sum/protocol by a pre-check copied twice; E7 reaches `container_crosses_boundary_ok` instead (does it decline the same shape? — probe).
- E1 keys struct on the ARG node, E7 on the element DECL, E4 on the task-return DECL: three spellings of "struct crosses".
- The "requires" proofs differ by edge: E2/E3 need `param_is_read_only` (VM shares, native copies); E1 needs nothing (both backends snapshot); Socket/File needs checker MOVE on E1, a no-further-spawn proof on E2.

## Proposal

ONE table, `cg_crossing(cg, edge, type, ctx) -> cg_crossing_t`:

```c
typedef struct {
    cg_cross_mode_t mode;     /* SHARE | COPY | BORROW | MOVE | DECLINE */
    arg_copy_kind_t copy;     /* the mechanism when mode == COPY (existing enum) */
    velo_lang_cross_req_t  requires; /* NONE | READ_ONLY | RW_DIRECT | CHECKER_MOVE | NO_FURTHER_SPAWN */
    bool            aliasing_preserved; /* does a shared object stay shared across it */
    const char     *reason;   /* the decline text — one per cell, so --why-not-native and the census name the cell */
} cg_crossing_t;
```

- Rows = type classes (scalar/enum, str, Chan, Socket/File, extern handle, struct, sum/protocol, tuple, List/Set of scalar|str, container of struct, container of sum/protocol, Dict of sum/protocol, Array/Tensor, closure/value-task).
- Columns = edges E1..E8. Every cell explicit; `switch` over both enums with no `default:` (the #312 `-Werror=switch` pattern), so a new type class or edge is a compile error until every cell is filled.
- Every gate arm above becomes `cg_crossing(...)` + checking `requires`; every emitter reads `.copy` from the same call. `byref_copy_kind`'s `copy_str` flag becomes the E1-vs-E7 column difference it already is.
- The recursive shape predicates (`struct_decl_boundary_copyable`, `container_crosses_boundary_ok`, `tuple_crosses_boundary_ok`, ...) stay — they are how a cell answers "does THIS shape copy"; the table owns WHICH one a cell reads and the one spelling of struct/cgproto (decl-keyed; node callers resolve the decl first).

## Slices

1. **S1 table, behaviour-preserving**: introduce the table encoding TODAY's cells exactly (asymmetries become explicit DECLINE cells whose reason names them); migrate E1/E5/E6/E7 gates + `byref_copy_kind`. Proof: emit byte-identical over examples/ + lang_cases corpus, and `tools/decline_census.sh` unchanged except reason text.
2. **S2** migrate E2/E3/E4 (requires-column: READ_ONLY / RW_DIRECT / NO_FURTHER_SPAWN). DONE (gitea #314 S2) — see "S2 as built" below.
3. **S3** checker: `mark_moved_spawn_args` and `chan_elem_boundary_ok` read the MOVE/semantic half (needs the semantic half to live below codegen — see DEC-314-1). DONE as gitea #563 S7 (#344), extended to the VM — see "S3 as built" below.
4. **S4+** widenings: each asymmetry cell the audit calls drift → its own pinned widening (parity + ASan), census-driven.

## Decisions for the user

- DEC-314-1 RULED 2026-09-27: CODEGEN-ONLY FIRST (S1-S2); shared semantic half later (done: S3 as built, gitea #563 S7). Original question — the table is codegen-private (S1-S2), and the checker keeps its two rules but cross-references the cells — OR the semantic half (mode + requires) moves to a shared lang header both the checker and codegen read, codegen adding only the mechanism column.
- DEC-314-2 RULED 2026-09-27: PRESERVE THEN WIDEN (S1 byte-identical; one pinned slice per widening). Original question — S1 keeps behaviour (encodes them as explicit DECLINE cells) and widening comes later, one pinned slice per cell — OR S1 already widens the obvious drift (select struct/container, sync-call result).

## S1 as built (gitea #314 slice 1)

- `src/velo/lang/codegen_cross.c` holds the table: `cg_crossing(cg, edge, cls, ctx)` →
  `cg_crossing_t {mode, copy, req, aliasing_preserved, reason}`; the enums
  (`velo_lang_cross_edge_t` E1..E8, `cg_cross_class_t`, `cg_cross_mode_t`,
  `velo_lang_cross_req_t`) and `cg_cross_classify` are declared in
  `codegen_internal.h`. `cg_crossing` switches over the edge and each edge
  handler over the class, none with a `default:`, so under `-Werror=switch`
  a new edge or class won't compile until every cell is filled.
- Migrated onto it: E1 (`native_spawn_ok`'s argument loop + the spawn-arg copy
  kind), E5 (`domain_await_ok` + the await-result emit arms), E6
  (`native_select_ok`'s capture arm), E7 (`chan_elem_crosses_boundary_ok`,
  `chan_byref_send_ok`, `recv_call_ok`) and E8 (the `pfor_spawn` marker).
  `byref_copy_kind` moved into the table file and is reached only through
  cells; its `copy_str` flag is the E1-vs-E7 column difference.
- E2/E3/E4 (sync-call-to-async argument, receiver, result) are S2 and keep
  their own predicates for now.
- Preserved asymmetries, written as separate cell bodies rather than
  unified (DEC-314-2): E6 declines the container that E5 admits (it admits the
  struct since gitea #732: the select emitter's by-ref capture read was
  already the await's); E1
  SHARES a str that E5/E6/E7 copy (a lifetime difference: the parent
  outlives the joined child); E7 short-circuits an `@extern` handle element
  (shared by value, #720) but asks `struct_decl_boundary_copyable` for a struct,
  not `struct_decl_crosses_boundary_ok` as E1/E5 do; E1's container set excludes `CT_DICT_STRUCT`
  where E7's does not.
- Decline texts that tests or the census match on are kept verbatim (the
  spawn / await / select funnel strings, at the top of `codegen_cross.c`).
- Proof of preservation: `--emit-c` is byte-identical, parent (006bf78c) vs
  S1, for all 222 programs in examples/, apps-velo/, modules/ and bench/ (exit
  status included); the `decline_census` gate is green against
  `docs/reports/declines-baseline.json`; the full `tools/verify.sh` ladder is
  green.

## S2 as built (gitea #314 slice 2)

- Three new edges: `VELO_LANG_CROSS_SYNC_ASYNC_ARG` (E2), `VELO_LANG_CROSS_METHOD_RECEIVER`
  (E3), `VELO_LANG_CROSS_SYNC_ASYNC_RESULT` (E4) — `codegen_cross.c`'s
  `cross_sync_async_arg` / `cross_method_receiver` / `cross_sync_async_result`.
  This is where `velo_lang_cross_req_t` goes from informational (every S1 cell reads
  NONE) to LIVE: a cell may carry `VELO_LANG_CROSS_REQ_READ_ONLY` / `_RW_DIRECT` /
  `_NO_FURTHER_SPAWN` even on an otherwise-admitted answer, and the proof
  itself is checked by ONE new dispatcher, `cg_cross_req_ok` (declared in
  `codegen_internal.h`, defined in `codegen_classify.c` beside the three AST walkers
  it dispatches to — `param_is_read_only`, `param_rw_borrow_ok` (was `node_uses_receiver_beyond_rw` until #967 S1),
  `node_spawns_with_bare_name`). The table file itself performs NO AST walk
  (DEC-314-1's codegen-only scope is about WHERE the semantic half lives,
  not about the table growing walkers of its own).
- E2 (`async_call_inputs_alias_free`'s argument loop): classified from the
  ARGUMENT's ctype/type except SUM_PROTOCOL (classified from the PARAMETER's
  declared type, the same asymmetry E1's own SUM_PROTOCOL cell has). STRUCT
  and SUM_PROTOCOL carry `VELO_LANG_CROSS_REQ_READ_ONLY` even on their DECLINE
  answer (the shape not being boundary-copyable) — the req is checked FIRST
  by the caller regardless of `mode`, preserving the historical order (a
  value failing both proofs reports "beyond field reads", never the shape
  funnel). Socket/File carries `VELO_LANG_CROSS_REQ_NO_FURTHER_SPAWN`. Chan SHARES
  unconditionally — `chan_arg_shares_task_boundary` is now DEAD (its one
  remaining direct reader moved onto the table) and was deleted, along with
  `cgproto_type_crosses_boundary_ok` (E2's sum/protocol shape check used to
  call it; replaced by the identical underlying call E1 already makes,
  `cgproto_elem_type_crosses_boundary_ok`, since the two were provably the
  same function one layer down).
- E3 (`struct_param_cross_mode`): a FIXED cell (CG_CROSS_STRUCT only — a
  receiver's shape proof is a different, un-migrated predicate,
  `struct_crosses_boundary_ok` at `call_to_async_ok_ex`), `mode=BORROW`,
  `req=VELO_LANG_CROSS_REQ_RW_DIRECT`. The PREFERRED `CG_RECV_COPY` tier (read-only)
  is checked by the caller BEFORE ever consulting this edge — not a second
  cell for the same class, since it is the ordinary struct COPY every other
  edge already has.
- E4 (`async_callee_fences_ok`'s result arm): STRUCT/ERRUNION/SCALAR-ENUM-
  STRING admit, everything else declines by the funnel. `CT_VOID` is NOT a
  cell — its admission depends on the caller's own `allow_void` parameter,
  which no cell can carry, so that one check stays inline. No `req` column
  at E4: the alias-freedom proof is already established at E2/E3, before E4
  is ever reached.
  gitea #238 added a SOCKET cell on E4 and E5 alike (`mode=MOVE`, no `req`:
  the child has finished, so nothing on its side can touch the handle), and
  their ERRUNION cells name a `Socket` ok half through `eu_cname_buf_moved`;
  the move itself is `velo_lang_socket_fulfill_moved` / `_adopt_moved`.
  gitea #932 widened E4's STRUCT cell alone to a struct holding a Socket or File
  (`struct_type_moves_handles`), natively a copy with the handles moved through
  `velo/lang/handle_move.h`. The shared cell is unchanged: on the VM E4 is a
  plain call, and E5 still refuses the member. A result that can hold a TlsConn
  crosses E4 as a copy or the pointer, and the callee's sessions and their
  Sockets go with it (`cg_result_keeps_sessions`), as the shared pool has them on
  the VM. A `Socket ! E` with a TlsConn in E declines: its holder has no room.
- Proof of preservation: `--emit-c` byte-identical, parent (S1's final
  commit) vs S2, over the full examples/apps-velo/modules/bench corpus (248
  programs); `decline_census` green; a planted cell (E2's STRUCT req forced
  to `VELO_LANG_CROSS_REQ_NONE`, skipping the read-only proof) fails 23 existing
  `test_lang_codegen` cases, `native_sync_call_struct_arg_writes_declines` (now `borrow_sync_call_struct_arg_writes`, #454)
  among them.

## #329 as built (gitea #314's first widening past S2)

The issue: `write_response_chunked`'s `headers: List[Header]` argument hits
E2's categorical List/Set/Dict decline once gitea #306 made the writer trio
genuinely park, demoting `native_http_chunked_writer_trio` to VM-only.

**First draft REJECTED by measurement, not by inspection.** An unconditional
BORROW for CG_CROSS_CONTAINER (no proof at all — the same mode Socket/File
and the receiver already use, admitting mutation too) looked sound by the
identical "caller suspended for the whole call" argument those two already
rest on. `tools/parity-asan.sh` on a program whose callee `append()`s a
borrowed List found a real heap-use-after-free: `velo_cglist_i64_append`
(`include/velo/lang/cgobj.h`) grows a list's backing array out of whichever
`velo_arena_t` the call site hands it, and every emitted container mutation
inside a task's own body passes that task's OWN arena unconditionally — the
architecture's standing assumption that a container a body touches is
either built there or deep-copied in on entry, so storage and owner always
share one lifetime. A borrowed list breaks it: the hidden spawn+await
child's own `append` grows the CALLER's list into the CHILD's short-lived
arena, freed at that child's terminate the instant the sync call returns,
while the caller's own binding still points at the (now dangling) list.
Making a mutating BORROW safe needs the caller's arena threaded into the
child as a per-parameter reference every container-mutating emission site
would have to read instead of its own — a cross-cutting emitter change, not
a table cell.

**Shipped design**: CG_CROSS_CONTAINER (List/Set/Dict whose value is not a
sum/protocol) admits via COPY, gated on `VELO_LANG_CROSS_REQ_READ_ONLY` — the
IDENTICAL proof and mechanism a struct/sum-protocol argument already stands
on (`param_is_read_only`, `byref_copy_kind`). A read-only use (`for`/
`len`/index, or a bare forward into a further spawn — gitea #181's carve-
out) clears it; a mutating use (`append`, …) does not and declines, by the
same funnel every other unproven by-ref argument uses.

Pins (`tests/lang_cases/codegen/`, `tests/unit/test_lang_codegen_*.c`):
`native_http_chunked_writer_trio` (restored, `assert_codegen_loaded_pure` +
`assert_case_vm_int`), `native_sync_call_container_arg_read_admitted` (6),
`native_sync_call_container_arg_write_declines` (declined then — the ASan-
measured hazard above; since #967 S2 it borrows in the caller's frame as
`borrow_container_arg_write`), `native_sync_call_container_arg_forward_
spawn_admitted` (44 — a further ORDINARY spawn's own argument is always
deep-copied regardless of whether the source is this edge's own COPY or a
local temporary, so no extra proof is needed for this shape), and
`native_expr_stmt_byref_container_arg_admitted` (6, the
EXPR_STMT-discard-root twin, renamed from `native_expr_stmt_byref_mutable_
declines`). `test_codegen_sync_call_to_async_declines`'s List[int]-argument
row graduated out, with a comment pointing at where.

**#175 status.** RESOLVED: a read-only List/Set/Dict argument at the sync-
call-to-async boundary (E2), the shape `write_response_chunked` needed.
REMAINS: a MUTATING List/Set/Dict argument (needs the caller-arena-
threading design sketched above — a genuine follow-up, not a table cell);
`CG_CROSS_DICT_CGPROTO` (a STRUCT-keyed Dict whose value is a sum/protocol —
no per-value dup mechanism exists yet, independent of the read-only question;
a str-/int-keyed one crosses since gitea #564). `CG_CROSS_ARRAY` (Tensor)
takes this cell through its own aligned copy since gitea #175, which also
widened the proof: a read of a Set or Dict, `in`, a slice, a nested path and
the fresh-result builtin calls (`node_uses_binding_beyond_reads`). A tuple is
by-VALUE on every other edge and was never part of #175's premise.

## #454 S1 as built — a borrowed struct's writes land in the caller's arena

Found while probing #454's restrictions: gitea #292's RECEIVER borrow (`CG_RECV_
BORROW`, a direct `self.<field> = …` write) admitted a STR field write, and
the str a parking method mints (`self.tag = s + "!"`) was allocated in the
hidden child's OWN arena — fini'd at the child's terminate, the instant the
sync call returns, while the caller's struct still pointed at it. Parity
printed the right answer (the freed bytes still read back); `tools/parity-
asan.sh` reported a heap-use-after-free. No #292 pin wrote a str.

Fix: the hidden spawn hands the child the CALLER's arena
(`velo__ch->velo__borrow_arena = velo__arena`), and the child's run_fn
aliases `velo__arena` to it when set — every allocation the child makes
lands where a SYNC call's would have, in the arena of the task blocked on
it. Sound for the borrow's own reason (the caller is blocked for the whole
call) plus the hidden child being pinned to the caller's scheduler (#407),
so no two tasks bump that arena at once; an ordinary `spawn` of the same
task leaves the field NULL and keeps its own arena. One named predicate,
`task_borrow_arena_needed` (since #967 S1 `task_borrows_caller_frame`, codegen_borrow.c), drives the three emitter sites
(task-struct member, run_fn alias, hidden-spawn store). This is the
"caller's arena threaded into the child" design #329's own note above asks
for, done for the whole child rather than per parameter.

Pins: `borrow_recv_str_write` (63), `_loop` (32, a caller loop minting a
str per iteration), `_child_loop` (55, a parking loop in the child rewriting
the field each iteration), `_protocol` (6, through #133 protocol dispatch);
all four run under ASan in ctest `codegen_parity_asan` (the new `borrow_`
corpus prefix). Teeth: with the three source files reverted
(`tools/teeth_run.sh`), parity-asan reports a heap-use-after-free on all
four.

## #454 census — what stops a `Client` struct API (master d04d5397)

Probed by hand (`velo --quiet` vs `--emit-c --why-not-native`). Class:
(A) a checker rule both backends share, deliberate; (B) a native DECLINE of
a program the VM runs — a lowering gap; (C) a missing feature.

| # | Restriction | Where | Class | Status |
|---|---|---|---|---|
| 1 | A struct holding a Socket/File/TlsConn crosses a parking call, even read-only (`use(c)`, `c.send(m)`) | E2 STRUCT cell / receiver shape check: "does not cross the spawn boundary" (not boundary-copyable) | B | FIXED S2: BORROW |
| 2 | Passing `c.sock` to `sock_write`/`close` inside the callee | read-only walker: a by-ref FIELD read | B | FIXED S2: `expr_is_handle_field` |
| 3 | A parking method writes a str field of `self` | #292 admitted it but the str died with the child: heap-use-after-free | bug | FIXED S1: caller's arena |
| 4 | A parking task writes through a `mut` struct ARGUMENT | E2 STRUCT: "beyond field reads" (#292's tier was receiver-only) | B | FIXED S2 (scalar/enum/str fields) |
| 5 | A parking method/task mutates a container (field of `self`, or a `mut List` argument: `xs.append`) | E2 CONTAINER / RW walker | B | FIXED #967 S1 for a field of a borrowed struct (the borrow frame, docs/struct-borrow-crossing-design.md); a `mut List` ARGUMENT is #967 S2 |
| 6 | A parking method writes a by-ref field (`self.items = [...]`, `self.inner = …`) | RW walker: "a by-ref field write" | B | FIXED #967 S1 (the borrow frame; a result that may share the stored value declines, H1) |
| 7 | A parking method writes a HANDLE field (`self.sock = connect(...)`: reconnect) | RW walker | B | NEXT (needs the child's socket/file POOL handed down too, or a pool_move to the caller's) |
| 8 | A List parameter forwarded into a struct constructor (`Bag(xs)`) | read-only walker: bare name passed to a ctor | B | NEXT (a carve-out: the built local is itself only read) |
| 9 | A method parameter with a default (`def add(self, k: int = 1)`) | checker (typecheck_decl.c: "not supported for methods", "for now": method dispatch was dynamic) | C | FIXED #2072 (a protocol slot declares no default, DEC-2072-1 (a)) |
| 10 | A parking `connect(..., timeout=)`; DNS is synchronous | runtime: `connect` blocks the scheduler thread | C | NEXT (design below) |
| — | `x = sock_read(s, n) !` / `return sock_read(...) !` (TRYPROP of a parking builtin) | statement gate | B | seen while probing; not #454's — to file |
| — | A sync-call-to-async nested in an expression (`print(wrap(xs))`) | "callee has no plain symbol" | B | known: call roots only |

None of 1-8 is a design rule: each is a program the VM runs that native
declined, so per the feature gate (no VM-only surface) each is a gap to
lower, not a rule to keep. 10 is absent on both backends; 9 is done.

**9, method defaults: DONE (gitea #2072).** A method call binds through
`velo_ast_bind_call` with `self_off=1` on both backends; a protocol slot
declares no default and a call through it passes every argument
(DEC-2072-1 (a)).

**10, parking connect with a deadline (C, ~1 day TCP + ~1-2 days DNS).**
TCP: a non-blocking `connect` (EINPROGRESS / WSAEWOULDBLOCK), park on the
fd's WRITABLE readiness through the scheduler's io registration with the
deadline the existing `timeout=` sugar already threads (the TLS handshake's
raced-deadline shape), then `SO_ERROR`; one C core in `socket.c` that both
the VM op and the native helper call, so parity holds by construction;
Windows through the same WSAPoll seam. DNS: `getaddrinfo` has no
non-blocking form, so either a resolver thread posting a future (the
placement/future machinery exists) or a numeric-address fast path with the
name lookup still synchronous and documented. The deadline then covers
connect, and optionally the lookup.

## #454 S2 as built — a struct parameter borrows

`struct_param_cross_mode` (codegen.c; was `method_receiver_mode`) is now the
mode of ANY struct parameter of a sync-call-to-async callee, not only the
receiver, and both the gate (`async_call_inputs_alias_free`, the receiver
shape check in `call_to_async_ok_ex`) and the emitter (the receiver and the
ordinary-argument loop of `lower_native_async_spawn_call`) read it:

- COPY: read-only and boundary-copyable (unchanged).
- BORROW, read-only, not copyable: E2's STRUCT cell now answers BORROW
  (req READ_ONLY) for a shape that holds a handle, instead of declining.
  The read-only walkers admit `<p>.<handle field>` passed straight to an
  ordinary call whose result cannot carry it back (`expr_is_handle_field`,
  `call_result_is_handle_free`); moving one into a further spawn is refused
  by both walkers as well as the checker, and laundering it into a local
  through an identity call or a constructor is refused by the result check
  (review finding: native SIGSEGV vs a clean VM error). Residue shared with
  gitea #284, not added here: a velo callee handed the handle sees a plain
  Socket parameter and may store it into a struct/list it was also given,
  from which the caller can re-bind and spawn it — #284's
  `node_spawns_with_bare_name` sees only a direct spawn of the bare name
  (reproduces with a bare Socket on S1; to file).
- BORROW, written through: #292's E3 RW tier, now for every struct
  parameter (a `mut a: Acc` argument writing `a.total`/`a.name`). The
  caller's arena is handed down (S1).
- Aliasing: when a decl writes through any struct parameter
  (`decl_has_rw_borrow`), every struct parameter borrows — `two(a, a)` reads
  the write through both names, as on the VM (planting the rule out makes
  native answer 16 vs the VM's 66). A sum/protocol or container argument
  that could reach a struct still crosses by COPY, so beside a written
  borrow it declines (`copied_arg_reaches_struct`); a `List[int]` does not
  reach one and still crosses.

Pins: `borrow_handle_struct_client` (42: a socket-holding struct through a
written-through parking method and a read-only parking task over a real
loopback echo), `borrow_struct_arg_rw` (36), `borrow_struct_arg_alias`
(66), `borrow_struct_arg_rw_contexts` (for/while/if/match: 6),
`borrow_struct_arg_rw_domain` (2), `borrow_rw_beside_scalar_list` (66), and
three declines: `native_sync_call_handle_field_alias_declines` (a handle
field bound to a local), `native_sync_call_handle_field_ident_declines` (one
laundered through an identity call),
`native_sync_call_rw_beside_struct_list_declines` (since #967 S2
`borrow_rw_beside_struct_list`: the list borrows too).
Every `borrow_` case also runs under ASan (ctest `codegen_parity_asan`).

## #454 S3 — a parking method's `List[<struct>]` argument compiles

Found while probing S2's aliasing rule: a parking METHOD taking a
`List[<struct>]` argument (read-only, so admitted by the gate since #329)
emitted C naming `velo_cguser_copylist_<S>__rec`, which nothing defined —
`struct_is_boundary_container_elem` (graph-node-ness) and
`struct_needs_container_copy` (which helpers to emit) walked TASK
signatures only. Both now read one walk,
`program_sig_has_container_of_struct` (codegen_native.c), over tasks and
struct/enum methods. Pins: `borrow_method_list_struct_arg` (6) and
`borrow_method_dict_struct_arg` (121, both dict kinds), also under ASan.
Iterating a `Dict[str, <struct>]` method argument still declines (the
read-only proof does not cover dict iteration), safely.

## S3 as built (gitea #563 S7, #344)

The SEMANTIC half of the table — per (edge, type row) the MODE (SHARE /
COPY / BORROW / MOVE / REFUSE) and the proof it rests on (REQ) — lives below
codegen in `src/velo/lang/crossing.c` (`include/velo/lang/crossing.h`,
naming R89): `velo_lang_crossing(edge, row)`, `velo_lang_cross_row_of(kind)`.
Five readers ask it, where each restated it before:

- the checker: `mark_moved_spawn_args` (typecheck_expr.c) tracks a move
  exactly where E1's cell names `VELO_LANG_CROSS_REQ_CHECKER_MOVE`;
  `chan_elem_boundary_ok` (typecheck_types.c) admits exactly E7's non-REFUSE
  rows (it keeps the array fence, the TlsConn rule, the per-position tuple
  recursion and the diagnostics);
- the VM: `VELO_OP_SPAWN`'s argument snapshot (vm_ops_async.inc) shares,
  copies or moves by E1's cell (E8's for a parallel-for Array buffer), the
  value kind picking only the mechanism arm; `velo_lang_chan_elem_is_byref`
  (moved from chan.h) is "E7's cell COPIES", read by the compiler and the
  VM's channel ops;
- the scoped-pool predicate's copy-class table (`velo_lang_cross_class_of`,
  escape.c): COPIED is a COPY cell (an `@extern` handle stays a mechanism
  override); its two-edge enum became the shared eight-edge one;
- the native table: `cg_crossing_edge` asks the cell first (a REFUSE cell
  declines with the edge's historical funnel text), and every admitted
  answer is realized through `cross_admit` (BORROW / MOVE and the req from
  the cell; a SHARE / COPY cell reads COPY exactly when the mechanism is a
  real deep copy). What stays in codegen_cross.c is the ctype-keyed class
  and its projection (`cg_cross_row`: `CG_CROSS_DICT_CGPROTO` is a
  CONTAINER row, a mechanism gap), the MECHANISM (`byref_copy_kind`) and the
  native capability DECLINEs. Two mechanism overrides are named where they
  sit: an `@extern` handle shares with no proof on E2, a non-copyable struct
  borrows on E2's READ_ONLY proof (gitea #454).

Cells for a class a native edge has no form for still state the semantic
answer (E1's func/range SHARE, E4's Array COPY, E6's struct /
container COPY and Socket MOVE): the native DECLINE there is the capability
column, not the table. `VELO_LANG_CROSS_ROW_OTHER` was coarse (func, future,
range, None, type parameter); FUNC was split out by #567 S4 and the rest by
gitea #714 (below).

Proof: `--emit-c` and `--dump-bytecode` identical (stdout + stderr + exit
status, so every checker diagnostic too) over 5,524 programs (examples,
apps-velo, modules, every extracted lang case) vs 71da158b; the decline
census unchanged. Plant (crossing.c only: E1's Socket/File cell COPY/NONE
instead of MOVE/CHECKER_MOVE, E7's Socket cell COPY instead of REFUSE),
all three readers flip together: the checker accepts
`error_socket_move_use_after_spawn` (the move is no longer tracked) and a
`Chan[Socket]`; the native gate declines `native_file_spawn_move_closes_
at_child_exit` (`codegen_gate_spawn.c:720`, the spawn funnel: native carries
a handle across a spawn only by moving it); the VM runs the same program to
10 instead of 11 (the File is shared, not moved, so the child's exit no
longer closes it).

## G4 as built (gitea #713, #714; #546 G4, DEC-546-2 (a), DEC-546-3 (a))

**The OTHER row is split** (#714, #613). Each member gets the cells the
backends implement:

| row | E1 | E2 | E3 | E4 | E5 / E6 | E7 | E8 | member (E5-E7) |
|---|---|---|---|---|---|---|---|---|
| FUTURE | SHARE | SHARE | REFUSE | REFUSE | REFUSE (checker: at the spawn) | REFUSE | REFUSE | REFUSE |
| RANGE | SHARE | SHARE | REFUSE | REFUSE (native-only) | **SHARE** (was REFUSE: the VM shares; native declines by capability) | REFUSE (no slot packing) | REFUSE | SHARE |
| NONE | SHARE | SHARE | REFUSE | REFUSE (native-only) | **SHARE** (as RANGE) | REFUSE | REFUSE | SHARE |
| TYPEVAR | SHARE | SHARE | REFUSE | REFUSE | SHARE (permissive: each clone is asked again, the #683 posture) | REFUSE (the checker's `Chan[T]` rule) | REFUSE | SHARE |

FUNC (split by #567 S4) and CHAR (its own row since S7) were the other
former members. No backend sees a TYPEVAR (the VM runs resolved types, native
monomorphizes); its row exists for the checker. Native's `CG_CROSS_OTHER`
class (a CT_RANGE, a CT_VOID, a CT_OTHER) is not one semantic row any more:
`cg_crossing_edge` projects it onto the row of its STATIC type (`cg_cross_row`;
a missing or unresolved type is UNRESOLVED), so a range / None result reads a
SHARE cell and declines in the edge's own OTHER arm (a capability decline,
same text), a future reads its REFUSE cell, and a container with no native
ctype reads CONTAINER and declines in the same arm. Every edge's OTHER arm
gives the REFUSE path's text, so no decline text moved.

**The MEMBER column** (#713): `velo_lang_crossing_member(edge, row)`, how a
value crosses as a MEMBER of a value whose own cell on that edge COPIES it
(a struct field, a container element or key, a tuple position, a sum
variant's field). It is the deep copy's behaviour (the VM's
`lang_value_deepcopy`): a compound / str / range / closure is carried, a
scalar / enum / char rides by value, a File / Socket is REFUSED (no nested
move: a Socket that MOVES as a bare result is refused inside one), a Chan /
future is REFUSED on a result or channel copy and SHARED on a spawn-argument
copy, a function value is REFUSED on E7 (DEC-567-4). E2 / E3 / E4 / E8 make
no VM member copy (every member SHAREs). The E7 top-level "not carried yet"
refusals (range, Array, fallible; enum and char SHARE the slot since
#1333) are not member refusals: a
`Chan[M]` whose struct `M` holds an enum and a range runs on both backends.

**One reach walk.** The checker reads both columns through tls_reach (the
#487 walk), with a new leaf, in `tc_type_cross_refused`
(`typecheck_annot.c`): the value's own cell, then (when it COPIES) every
member's member cell, at any depth; a fallible value crosses as its ok half, and the fields of its error half are members. A generic decl met again on the path as a DIFFERENT instance (`inst_type_same`) walks only its type arguments, so `Box[Box[File]]` reaches the File and divergent polymorphic recursion terminates.
First-pass (a generic implementor's instances are the deferred reach question's, `tc_defer_reach`). A
PROTOCOL's implementors are not walked (an open set: one Chan-holding
implementor anywhere would refuse the stdlib's `Chan[Request, Response]`), so
a File / Socket / Chan / future behind a protocol value stays a VM run-time
fault (pinned: `test_vm_protocol_member_refusal_stays_runtime`, not a belt);
a SUM's variants are walked. A function value in a channel element is still
refused through implementors too: `chan_elem_boundary_ok` keeps the #567 S4
`tc_type_reaches_func` walk beside the member walk. Where it is read: E5 at the `await`, E6 at the select
case, E7 in `chan_elem_boundary_ok`. A FUTURE result is refused at the spawn
(`spawn_result_ok`), because the VM faults the child at its finish (1304)
whether or not it is awaited; every other result shape is refused only where
it crosses, since a bare or never-awaited spawn of a File-returning task runs
on both backends.

**Belts.** Native: `cg_crossing_t.refused` marks a REFUSE-cell decline; the
E5 / E6 gates take `CG_CHECKER_BELT` on it, E7's silent predicate asserts.
The VM: a refused member on a path the checker walks (`cow_map_t.refused`,
not behind a protocol value) asserts at a channel copy and at the await /
select adopt of a child result (the child keeps a `refused` holder, harmless
unread); error 1304 asserts. Release keeps every old fault and decline.

Residue: E1's File / Socket member (a struct holding a File as a spawn
argument) is a REFUSE member cell with no checker rule (the VM faults "the
task failed", native declines).
