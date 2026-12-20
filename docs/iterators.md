<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Iteration in velo — the protocol census and the closing plan (gitea #69–#80)

*Design round 2026-09-04 (Fable, in-session), covering gitea #69 (dict),
#70 (set), #71 (str), #72 (file), #73 (range), #74 (list), #75 (tuple),
#76 (generators), #78+#80 (array/tensor, one item since T4 unified them),
and #79 (channels). DEC-ITER-* below await the maintainer's ruling.*

## The census headline: most of this SHIPS TODAY

`iter_elem_type` (`typecheck.c`, the one admission table both backends
inherit through the shared checker) already iterates: **list**, **uniform
tuple**, **range**, **str** (yielding a 1-char `str`), **set**, **dict**
(yielding keys), and **structs with `__iter__`/`@derive[iter]`**.
Heterogeneous tuples refuse with a named message ("its positions have
different types; index them individually"). Multi-target **`for k, v in
d`** ships on both backends, with the complexity argument recorded in the
checker (a desugar to `v = d[k]` would be O(1) on the VM but a linear
find in C — a complexity divergence, so both backends bind from the entry
the iteration stands on). Generators iterate lazily in the for head (the
lazy-generators epic). So of the ten issues, SIX (#69, #70, #71, #73,
#74, #75) are satisfied by shipped behavior modulo CONTRACTS AND PINS,
and the real work is three items: array/tensor (#78/#80 — the named T3
fence, whose own message records the wiring cost), file (#72), and
channel (#79 — where `close(ch)` already exists with endpoint counting,
so termination is buildable).

**Reification — an iterator as a first-class VALUE with a manual
`next()` — is the one genuinely new design axis across the family**, and
it sits directly on backlog #76 (a function value lowers natively only as
`(int)->int`) and the boxing census's CT_FUNC residue. It is DEFERRED as
one recorded decision (DEC-ITER-6) rather than smuggled per-container.

## Contracts to ratify (the cheap, load-bearing half)

- **Dict and set iteration order — RATIFIED (ITER-1, 2026-09-06).** `dict.c`
  stores a compact entries array (`entries[idx]`, appended at insertion) and
  `set.c` an analogous `elems[idx]`; both backends walk it in index order —
  VERIFIED by reading both walkers (VM: `vm.c`'s `VELO_OP_FOR_ITER`/`FOR_VAL`
  index `entries[idx]`/`elems[idx]` directly; native: `codegen.c`'s
  `lower_native_loop_open` emits `for (i = 0; i < ->velo__len; i++)` over the
  same backing array for every dict/set ctype — `CT_DICT_SI`, `CT_DICT_II`,
  `CT_DICT_STRUCT`, `CT_SET_I64`, `CT_SET_STR`, `CT_SET_STRUCT`) and
  empirically, with `tools/parity.sh` over an ADVERSARIAL insertion sequence
  (keys/elements inserted in an order that is neither ascending nor
  descending, so a regression to sorted order OR to the hash index's bucket
  order would diverge): `PARITY ok` on both a str- and an int-keyed dict and
  on a str- and an int-elemented set — see `native_dict_order_adversarial`
  and `native_set_order_adversarial` in `tests/lang_cases/codegen/`,
  pinned in `tests/unit/test_lang_codegen_*.c`. The struct-keyed/struct-element
  ctypes (`CT_DICT_STRUCT`, `CT_SET_STRUCT`) are READ-VERIFIED ONLY above —
  the two new pins cover `CT_DICT_SI`/`CT_DICT_II`/`CT_SET_STR`/`CT_SET_I64`,
  not the struct-keyed forms. Insertion order is the contract.
  - **Pin-methodology finding (teeth-checked in a scratch copy).** Each pin
    needs an ABSOLUTE per-position signal, not just a both-backends stdout
    diff — a diff alone only catches a native/VM DIVERGENCE, and passes
    happily if both backends regress to the SAME wrong order (e.g. both
    switch to sorted). The absolute signal must also be tied to the SAME
    code path the for-loop actually walks: a first draft of the dict pin
    checked `d.keys()[i] == ...`, which STILL PASSED under a for-loop-only
    order regression planted in a scratch copy — `keys()`/`values()` build
    their list through the separate `VELO_OP_DICT_VIEW` / native
    view-method emitter, not the for-loop's own key/value read, so it was
    silently testing a different (correct) code path. The fix, proven by
    re-planting the same regression: a position-weighted checksum
    (`mult *= 7` per step, etc.) computed INSIDE the loop under test —
    this changes under any permutation and is structurally tied to the
    mechanism being pinned. Both the matched-regression scenario (both
    backends reversed identically — caught only by the in-loop checksum,
    not by the transcript diff) and the divergent-regression scenario
    (VM-only reversed — caught by the transcript diff) were planted and
    confirmed to fail with the final pins.
  - **Deletion-semantics census.** `dict` has **no delete operation
    reachable from velo** — confirmed by reading `dict.h`/`dict.c` (the
    comment "No deletions ⇒ no tombstones" at the `find` probe) and
    `typecheck.c` (a `Dict` receiver's only methods are `keys()`/`values()`/
    `get()`; no `pop`/`remove`/`del`). So for dict, insertion order over an
    insert/overwrite-only sequence is the WHOLE contract. Overwriting an
    EXISTING key's value must not move it (also pinned in the adversarial
    case) — a separate property from the no-delete finding, not a
    consequence of it. A future dict delete is a **named future concern**,
    not something this slice's pins can speak to. `set` DOES have
    a delete surface (`.remove()`, `velo_lang_set_remove`): it **compacts**
    via `memmove` rather than tombstoning (there are no tombstones on
    either container's lookup probe), so removing a MIDDLE element shifts
    later elements down by one slot while preserving their RELATIVE
    insertion order — no reordering to sorted/hash order, no gap. Pinned
    for both `Set[str]` and `Set[int]` in `native_set_order_adversarial`.
- **Str yields a 1-char `str` — RATIFIED (ITER-1, 2026-09-06)**, not a
  `char` — shipped behavior (changing it now is a breaking change with no
  payoff; `char` conversion exists for who wants it). "1-char" means one
  BYTE of the string, not a decoded Unicode codepoint (that decoding is
  `.chars()`'s job — VM: `vm.c` copies exactly 1 byte per step; native:
  `codegen.c` emits a call to `velo_cgstr_char` (defined in
  `include/velo/lang/cgobj.h`), which copies exactly 1 byte per step). Pinned
  over a non-ASCII fixture mixing 1-, 2- and 4-byte UTF-8 sequences
  (`"héllo😀"`, 10 bytes, the cp1252 lesson) with `tools/parity.sh`
  (`PARITY ok`, byte-for-byte identical stdout including a lone
  mid-sequence continuation byte) and as `native_str_foreach_nonascii` in
  `tests/lang_cases/codegen/`.
- **Heterogeneous tuples refuse — RATIFIED, already shipped and pinned.**
  Verified by reading (`typecheck.c`'s "is heterogeneous" rejection runs
  inside `velo_lang_typecheck_types`, the ONE checker both `velo_lang_run_vm`
  and `velo_lang_codegen_c` call before any backend-specific work, so a
  rejection there is identical on both backends by construction — no
  per-backend pin can diverge from it) and empirically (`tools/parity.sh`
  on `for v in (1, "a"): ...` reports `EMIT DECLINED` with the exact
  checker message — `parity.sh`'s decline class, exit 3, is normally "the
  backend chose not to lower this, safely"; here the underlying refusal is
  a TYPE ERROR raised by the shared checker before either backend runs, and
  both the VM and `--emit-c` paths print the identical diagnostic and exit
  1). The existing `tuple_hetero_iter` case
  (`tests/lang_cases/typecheck.velo`) + `test_tc_tuple_hetero`
  (`tests/unit/test_lang_typecheck.c`, asserting `VELO_ERROR_LANG_TYPE` and
  the "is heterogeneous" message) already IS this slice's pin — no new
  case was needed. #75 closes as already-answered, with compile-time
  unrolling recorded (not licensed) as the future option.

## The three work items

- **ITER-ARRAY (#78/#80): lift the T3 fence — DONE (ITER-2, 2026-09-06).**
  `for x in <rank-1 Array/Tensor>` iterates on both backends: the checker's
  `iter_elem_type` admits `TY_ARRAY` at `ndim == 1` (via `array_elem_type`,
  the same rule `a[i]` uses) and keeps refusing rank>1 with a narrowed
  message naming the reason (row views, unbuilt — the RECORDED GROWTH
  POINT, not reasoned around). The VM's FOR_ITER container tag gained an
  ARRAY arm (`velo_lang_array_get`, axis-0 `shape[0]` as the bound);
  natively, `coop_for_iter_ctype_ok`'s readers ALL learned the ARRAY arm —
  the coop gate (`for_indexed_resumable_ok`), the coop emitter's two branch
  selections (`emit_coop_cond`, the lazy generator's step-fn emitter — both
  via a new `coop_for_len_field` helper, since an Array's length field is
  `velo__shape[0]`, not `velo__len`), the lazy generator's indexed-for gate
  (`gen_rsite_is_indexed`), `collect_locals`'s synthetic index minting, and
  — folded in as part of this slice, closing PRE-EXISTING duplicates — the
  plain sync `for`-gate AND `native_comprehension_ok`, which each used to
  carry their own independently-spelled copy of the identical ctype set
  (the comprehension one was caught in REVIEW, not by the suite: it
  over-declined `[x for x in <Array>]` while the equivalent `for` statement
  lowered — a comprehension the gate declines still runs correctly on the
  VM, so nothing failed). The element arrives through the per-dtype
  widening accessor (`velo_cgarray_get_f64`/`_i64` natively,
  `velo_lang_array_get` on the VM) rather than as a slot
  (`lower_list_elem_read`'s new ARRAY arm), selected from ONE
  `array_is_float_class` site (also review-found: a first pass had
  `binding_ctype` re-derive the float/int class inline, a second copy on a
  second axis from `array_accessor`'s own — planting `false` there passed
  the whole suite until the fixtures were changed to FRACTIONAL elements,
  since a whole-number fixture cannot tell a truncated-to-int float apart
  from a real one). Iteration over a STRIDED VIEW follows the view's
  logical order via the odometer (`velo_tensor_offset`, folded into the
  accessor's bounds check) — the D2 S4 lesson — and the pin
  (`array_iter_strided_view_odometer`, `tests/lang_cases/codegen/`)
  iterates a `.slice[0, 9, 2]()` view where a flat scan of the backing
  block would read a different (and wrong) sequence; a planted flat-scan
  regression confirmed only that pin catches it, while the plain-array
  pins pass either way (a fresh array is contiguous, so stride and flat
  order coincide there).
- **ITER-FILE (#72): `for line in f` — DONE (ITER-3, 2026-09-06).** The
  census finding: a PARKING SOURCE is not the right frame for this
  container, and nothing was missing. On the VM, `readline()`'s own
  cooperative park (`VELO_TASK_IO_WAIT` via `VELO_OP_IO_READ`) generalises
  to `VELO_OP_FOR_ITER`'s new FILE arm by the SAME WOULDBLOCK/resume shape
  (save `pc`/`sp`/`nframes`, return `VM_OUTCOME_IO_WAIT`, re-run the same
  opcode on resume) — a small, precedented addition, not new territory. On
  native, the finding is the opposite of what the census question
  anticipated: file reads have NEVER been a parking construct there —
  `velo_cg_readline`/`_read`/`_lines` already call
  `velo_lang_file_drive_blocking`, which genuinely blocks the OS thread
  (an old fallback behaviour, kept as-is; see `include/velo/lang/file.h`'s
  header comment). So `for
  line in f`'s native "get next line" step needs no new capability at
  all — it is the exact same blocking call a manual `readline()` loop
  already makes today, in or out of an async body. What DOES need new
  admission is the ordinary construct-widening most of ITER-ARRAY needed:
  the checker (`iter_elem_type` gains a `TY_FILE` arm), the VM
  (`container_tag` + the FOR_ITER arm above), and native's PLAIN sync `for`
  gate/emitter (`native_stmt_ok`'s FOR case gains `it == CT_FILE` as a
  disjunct SEPARATE from `coop_for_iter_ctype_ok` — deliberately not folded
  in, since every other member of that predicate is index/length-driven
  and a File has neither; `lower_native_loop_open` gains a CT_FILE arm
  whose C `for` has no index at all, just `for (; latch &&
  !velo_cg_for_file_done(fv, velo__err);) { var = velo_cg_readline(...); }`
  — the File's OWN read cursor is the loop's persisted state). The coop /
  resumable-body-parks / lazy-generator / comprehension family
  (`coop_for_iter_ctype_ok`'s readers) all DECLINE a File cleanly and by
  construction (CT_FILE was never added there), with a named message for
  `coop for line in f:` specifically; a park-free File-for loop nested
  inside an async task/Domain body DOES lower natively, through the
  existing "ordinary straight-line statement" catch-all those bodies
  already had (untouched by this slice). Two bugs found only by actually
  running the emitted C, both now fixed and pinned:
  - **`binding_ctype`'s independent per-ctype table** (the loop variable's
    C type, looked up by NAME rather than derived from the checker's
    `node->rtype` the way ITER-1 assumed) needed its OWN `CT_FILE` arm —
    without it the loop var was silently declared `int64_t` and the
    emitted C failed to compile (`assignment ... makes integer from
    pointer without a cast`). Exactly the ITER-ARRAY-documented drift
    shape (a second independently-spelled copy of "what does this
    iterable's element type", not the SAME one `iter_elem_type` computes),
    just in a table that predicate-widening doesn't reach because it is
    driven by a full scan (`native_local_type`/`scan_block_for_binding`),
    not by `coop_for_iter_ctype_ok`.
  - **`node_has_fallible` has no call node to see.** A `for line in f`
    faults from a readline() the FOR construct itself calls, never
    spelled in source — the existing by-name rows (`read`/`readline`/
    `lines`) never fire, so a program with no OTHER fallible operation
    would have emitted a function with no `velo__err` parameter for the
    fault to latch into. Needed an explicit `FOR + CT_FILE` row alongside
    them.
  - **Line semantics follow the existing `readline` exactly** — CRLF
    (`\r` is not stripped, only `\n`) and a no-trailing-newline final line
    are pinned as shipped, unchanged. The one place this slice went
    BEYOND "whatever readline does today": `readline()`'s own `""` return
    cannot tell a genuinely blank FINAL line apart from true EOF (both
    `take_line` to `""`), so a `for` loop that used `line == ""` as its
    stop condition would silently drop that line one iteration early — a
    NEW footgun a raw `readline()` caller already has today (undocumented,
    out of THIS slice's scope to fix) but that the `for`-loop must not
    inherit by construction. `velo_lang_file_line_exhausted` (`pos >=
    reader.len && f->done`, checked BEFORE `take_line`, shared by both
    backends' `for`-loop lowering) is the fix — teeth-checked in a scratch
    copy by neutering it to a `done`-only test, which made every
    `iter_file_*` pin report 0 lines read instead of the true count.
  - An IoError mid-iteration FAULTS (DEC-ITER-4), pinned by opening a
    directory as a File (`open(".", "r")` succeeds on POSIX; the first
    `for` pull's internal read then faults EISDIR) — both backends must
    fault, not print a partial line or a wrong count.
  - **A native-only heap-use-after-free, PRE-EXISTING but exposed by this
    slice's own idiom.** `velo_cg_readline` returned an ALIASING
    `velo_cgstr` (`velo_cgstr_lit`) over the File's read buffer; a regular
    file is fully buffered on its first read so the alias never moves, but
    `velo_file_read_step` `realloc`s that buffer on EVERY pull for a
    streaming source (stdin, a pipe) — so `for line in stdin()` (or an
    equivalent hand-written `readline()` loop, already reachable at HEAD)
    dangles every PRIOR line's pointer the moment a later pull grows the
    buffer. The VM never has this hazard (`velo_lang_string_new` copies).
    Found in review (ASan: `heap-use-after-free`; unsanitized: visible
    output corruption), fixed the same way review proposed it —
    `velo_cg_readline` now returns `velo_cgstr_dup`, a fresh copy, not an
    alias. One function, so `read()`/`lines()` need no twin: both already
    drive to full EOF (`need_all`) BEFORE slicing, so their buffer never
    grows again after the slice is taken — only `readline()`'s
    incremental, one-pull-at-a-time shape had the exposure.
  - A park-free File-for loop lowers natively inside `with Domain()`
    alongside `spawn`/`await` (confirmed in review), but each pull still
    goes through `velo_lang_file_drive_blocking` — genuinely blocking the
    OS thread, exactly as a `readline()` in the same position already does
    today. Pre-existing and unrelated to the async machinery itself; this
    slice makes a whole LOOP of such blocking pulls the idiomatic spelling
    where before it was one call at a time.
  - Pins: `iter_file_lines_native`, `iter_file_crlf_native`,
    `iter_file_blank_line_native` (`tests/lang_cases/codegen/` +
    `tests/unit/test_lang_codegen_*.c`), each a native/VM differential
    (`assert_codegen`) plus an absolute `assert_case_vm_int` expectation —
    the dict/set pin-methodology lesson applies here too: a differential
    alone cannot catch a regression IDENTICAL on both backends (e.g. both
    sides adopting the naive `line == ""` sentinel), which is exactly why
    the blank-line case also carries the absolute count.
    `iter_file_read_error_faults_native` needed the same absolute half for
    the same reason and had NEITHER at first — review planted the matched
    regression (both backends silently swallowing the read error) and it
    passed, since a fault turning into an ordinary value on BOTH sides
    still diffs clean. `assert_case_vm_fails` (the fault-shaped twin of
    `assert_case_vm_int`: asserts a non-`VELO_SUCCESS` VM run, since there
    is no return VALUE to check) closes it. `tools/parity.sh`/
    `tools/parity-asan.sh` clean on hand-written fixtures covering the
    same shapes plus an empty file. Closes #72.
- **ITER-CHAN (#79): `for msg in ch` — DONE (ITER-4, 2026-09-06).** Ends at
  closed-and-drained, the Go model (`close` already existed); the VM lowers
  it, the native backend DECLINED it cleanly at first (VM-only for v1 -- the
  census below records why) and LOWERS the plain shape since gitea #732 (see
  "ITER-CHAN native" below); a `coop for` over a channel lowers too (gitea #1800: the same loop plus the per-pass budget yield, resume state at the loop top). `iter_elem_type` gains a `TY_CHAN` arm mirroring
  `recv()`'s own admission exactly (`chan_elem_boundary_ok`, the concrete-
  element requirement): a for-loop pull IS a recv, so the two must agree.
  **The one place this differs from a bare `recv()` on the same state**: a
  `recv()` on a closed, drained channel FAULTS (`VELO_ERROR_CHAN_CLOSED`);
  the for-loop's own done-test treats that state as NORMAL termination — the
  loop simply ends, no fault. A live-but-empty channel still parks exactly
  like a bare `recv()` (same wake future, same cancel-set coverage, same
  Domain-deadline rule), so the ONLY new decision the opcode makes is what
  "no value available" MEANS once the try-recv fails: closed ⇒ done,
  open ⇒ park.
  - **The recv-in-owner census, run BEFORE promising a native arm (as the
    slice brief required): the VM lowers cleanly; native DECLINES, and the
    decline is a NAMED, deliberate one — not a gap nobody noticed.** The
    finding is a BYTECODE-ENCODING constraint on the VM side and a
    LOOP-TERMINATION-SEMANTICS constraint on the native side, and they turned
    out to be two different reasons rather than one:
    - **VM: a channel's element cannot ride `FOR_ITER`.** Every other
      `FOR_ITER` iterable (list/dict/set/string/range/array/file) yields a
      runtime-TAGGED `velo_lang_value_t` needing no extra type information at
      the use site, so `FOR_ITER`'s one `int32_t arg` has room to spare for
      `{iterable-kind, exit-jump}` (`VELO_CONTAINER_ARG`'s existing packing).
      A channel's slot is the one exception: it is stored UNTAGGED (raw
      64-bit bits, packed/unpacked by the channel's STATIC element kind —
      `chan.h`'s whole reason for existing), so unpacking it needs the SAME
      `{element-kind, print_types-offset}` pair `CHAN_SEND`/`CHAN_RECV`
      already bake into their own arg — which is ALSO a full 32 bits. One
      `int32_t` cannot hold both pairs at once, so a channel for-loop cannot
      be one `FOR_ITER`-shaped opcode. The fix is mechanical, not a design
      question: a new opcode, `VELO_OP_CHAN_FOR_NEXT`, carries `recv()`'s own
      `{element-kind, offset}` arg and pushes a BOOL flag (`true` + the value,
      or just `false`) instead of jumping itself; the EXISTING
      `VELO_OP_JUMP_IF_FALSE_BOOL` reads that flag and does the exit — two
      instructions per pull where every other iterable needs one, but no new
      jump-target-carrying opcode and no drift from `recv()`'s own encoding.
      Parking reuses `CHAN_RECV`'s exact mechanism (`vm->recv_future`,
      `VM_OUTCOME_CHAN_RECV`, the `vm_domain_deadline_expired` check) — the
      cancel-set argument below rests on this being the SAME registration a
      bare `recv()` uses, not a parallel one.
    - **ITER-CHAN native (gitea #732) -- the decline below was lifted without
      the threading it feared.** The fork across every recv admission site
      never had to happen: `for x in ch` is not a recv BIND, it is its own
      park loop, so only one site changed shape. `emit_async_chan_for`
      (`codegen_async_loop.c`) is `emit_async_loop`'s plain path with the
      head replaced by `emit_async_recv_park_into` (the loop var as the
      destination, the FOR node as the recv's site); its one new parameter,
      `closed_end`, makes the closed-and-drained arm `goto` the loop's
      `_loop%d_done` instead of faulting (every other caller passes NULL and
      keeps the fault). The readers that treat a recv as a park position got
      a `node_is_chan_for` arm: `node_has_async_impl` (so `loop_lowers_
      resumable` / `classify_async_stmt` send it down the park-loop route),
      `node_recvs_byref_
      chan` and `collect_region_slot_walk` (a by-reference element is adopted
      per iteration, reclaimed at the next re-adopt when the loop var does not
      escape), `native_block_park_count` (+1), `binding_ctype` (the loop var
      is the channel's element) and `native_park_loop_ok` / `native_stmt_ok`
      through `chan_for_ok` (a bare un-rebound NAME of a non-request channel,
      one target, a scalar or boundary-crossing element). The cancel plan
      already listed `PARK_CHAN_FOR` as native: `cp_chan_for` is now a
      native-conformant row. A `coop for` over a channel still declines.
      The text below is the original census, kept as the record of the
      reasoning.
    - **Native (original census, superseded): the shared recv-park machinery is FAULT-terminated by
      construction, and forking that is disproportionate to this slice.**
      Every native recv-park site — a standalone recv (`recv_bind_ok`), a
      `while`'s recv-first loop (`while_is_recv_loop` /
      `emit_async_recv_loop`), reached from the top-level flat dispatch AND
      recursively from Domain/if-nested control flow, PLUS the coop variants
      — funnels through ONE emitter, `emit_async_recv_park`, whose
      closed-and-drained arm hardcodes a FAULT (`emit_fault_bail_goto`),
      matching bare `recv()`'s own contract exactly (by design — see its own
      comment: "same closed-and-drained fault"). A `for` loop needs the
      OPPOSITE outcome there (a clean exit, not a fault), which is a THIRD
      parameter (`recv-in-owner`'s residue predicted a shape like this) that
      would have to thread through every one of those ~8 independent
      gate/dispatch call sites (`stmt_is_recv_bind`, `recv_bind_ok`,
      `while_is_recv_loop`, both coop admission checks, the Domain-nested
      walker, `node_has_async`'s classification) without drifting one of them
      — real design and measurement work, not a one-line change, and
      disproportionate to a single slice. **Declining is airtight, not just
      convenient**: `native_block_ok` (hence `native_stmt_ok`'s `FOR` case)
      is consulted for EVERY task body regardless of whether it is otherwise
      classified as async (`codegen.c`, the unconditional
      `if (ok && !native_block_ok(cg, mod, task->b))` — verified by reading,
      not assumed), so a channel-sourced `for` is refused via the ordinary
      `iter_ok` funnel (`CT_CHAN` is in neither `coop_for_iter_ctype_ok` nor
      the plain gate's admitted set) whether it sits at the top level, nested
      in an `if`/`with Domain()`, or under `coop`. Two NAMED declines were
      added (not left to the generic "iterable has no native form" message,
      which would have been true but uninformative): the plain gate's
      `it == CT_CHAN` arm and `native_coop_for_ok`'s own, each citing this
      argument and gitea #79/DEC-ITER-5 by name — `--why-not-native` prints
      it verbatim rather than a guess.
    - **A channel COMPREHENSION (`[x for x in ch]`) is refused at the
      CHECKER**, not merely left unreached by construction: `iter_elem_type`
      (and `iter_elem_via_dunder`, which forwards to it) gained an
      `allow_chan` parameter — `true` only at the `for`-STATEMENT call site,
      `false` at the comprehension call site — because admitting a channel
      there unconditionally would have let `[x for x in ch]` type-check and
      then either runtime-fault on the VM (a comprehension lowers through
      the ordinary `FOR_ITER`, whose `container_tag()` has no channel arm —
      "unreachable" only because the checker keeps it that way) or diverge
      from the FOR-statement's own semantics: exactly the
      checker-admits/emitter-can't trap this file's own header warns about,
      just one level removed (the checker itself, not a backend gate, would
      have been the one making the promise it could not keep).
  - **Pins are VM-only unit/integration teeth, per the cancellation memory**
    (parity cannot pin parking/termination): `tests/lang_cases/vm.velo` +
    `tests/unit/test_lang_vm.c` — `chan_for_sum_then_close` (a deterministic
    sum, and the loop's normal `VELO_SUCCESS` termination at the drain, not a
    fault), `chan_for_closed_before_any_recv` (closed with nothing ever
    queued — zero iterations), `chan_for_park_until_closed` (the recv-in-
    owner PARK path genuinely exercised: the consumer starts on an EMPTY
    channel and parks BEFORE the producer's first send, unlike a fast-path
    test where every value is already queued), `chan_for_nested_in_range_loop`
    (review-found gap: every OTHER case here nests the channel for-loop
    directly in `main`, so a wrong operand-stack effect on `CHAN_FOR_NEXT`'s
    closed arm — a missing `sp--` — or a wrong `pop_on_break` for this loop
    kind has nothing else on the stack to corrupt and passes silently; this
    case nests it inside an outer `for i in range(...)` across four turns,
    three draining naturally and one exiting via `break`, so either defect
    corrupts the outer loop's own iterator pair on the very next turn —
    replanted and confirmed for both), and the cancellation PAIR
    `chan_for_cancel_stops_iteration` / `chan_for_cancel_control` — identical
    programs but for whether the channel is ever closed before `d.cancel()`
    fires, following the project's own `domain_cancel_stops_children` /
    `domain_cancel_control` shape exactly (the control's "drained" print is
    what makes the cancelled case's silence an assertion, not an absence).
    **What the cancellation pair pins, precisely (review-narrowed):**
    `terminate` stops the iteration — consumer() never reaches its "drained"
    print, and the block's own drain-join does not hang — NOT the specific
    claim that this rides the SAME future-await cancel-set entry a bare
    `recv()` uses. Reviewer-planted: neutering `velo_scheduler_future_cancel`
    alone in `velo_task_apply_signal`'s TERMINATE path leaves this case
    green, because that path ALSO unconditionally re-queues the target task
    — a pre-existing limit this shares with `domain_cancel_stops_children`
    above, not something this slice introduced or could cheaply close. A 5 s
    Domain deadline rides along as a defensive belt (never fires on a working
    build; bounds a regression to seconds instead of the whole binary's
    30-minute ctest ceiling) since a channel park, unlike a `sleep`-based
    fixture, has no other way to unblock itself. `tests/unit/test_lang_codegen_*.c`'s
    `test_codegen_lowers_chan_for_loop` pins the native lowering of both
    the plain and `coop` shapes. A `tools/teeth_run.sh` revert of
    `typecheck.c`/`compiler.c`/`vm.c`/`codegen_gate.c`/`bytecode.h` together
    fails all seven. `tools/parity-asan.sh` over several hand-written channel-
    for probes (plain int, byref `str`, a spawned-producer park, empty-then-
    closed) reports a clean DECLINE (exit 3) on every one — no crash, no
    attempted miscompile — and the ASan-instrumented VM binary runs the same
    probes leak- and UAF-free (the review's own independent ASan/LSan sweep
    ran 22 further probes — struct/tuple/`List[int]` elements, labeled
    multi-level break/continue, `coop for`, a generator body, a struct
    method, Domain/if/while/match-arm/defer nesting, a bounded-Domain
    deadline, a 300-iteration stress — all clean). The comprehension-refusal
    diagnostic is sized to fit `VELO_LANG_EVAL_ERROR_MAX` (160 bytes) WHOLE,
    matching the convention `vm.c`'s CHAN_SEND message states explicitly (a
    first draft shipped one byte over and was caught in review). Closes #79.

## DEC-ITER-* — for the maintainer

**ALL SEVEN RULED (user, 2026-09-04): each item is decided AS ITS STATED
RECOMMENDATION** — insertion order ratified, str's unit ratified, rank-1
array iteration, fault-on-file-error, closed-and-drained channels,
reification deferred as one CT_FUNC-gated item, and the issue disposition
as stated. The option lists below are the argument of record. **ALL FOUR
SLICES (ITER-1 THROUGH ITER-4) ARE COMPLETE (2026-09-06)** — see the
ratified contracts and ITER-ARRAY/ITER-FILE/ITER-CHAN above; the whole
#69–#80 family is closed.

**DEC-ITER-1 — dict/set order.** (a) **Ratify insertion order as the
contract** (verify both backends walk the entries array; pin with the
adversarial sequence). (b) Sorted order — costs a sort, key-type
dependent, refused. (c) Documented-unspecified-but-identical — fragile
under any rehash, refused. **Recommend (a).**

**DEC-ITER-2 — str's unit.** (a) **Ratify the shipped 1-char-str
yield.** (b) Switch to `char` — breaking, no payoff. (c) Add a bytes
mode — deferred to whoever needs it, with the encoding story.
**Recommend (a).**

**DEC-ITER-3 — array/tensor v1 scope.** (a) **Rank-1 only, view-order
correct, per-dtype widening** (above). (b) Rank>1 row views now — mints
a view descriptor per step, wants its own measurement, deferred.
**Recommend (a).**

**DEC-ITER-4 — file error surfacing.** (a) **Fault mid-iteration** (the
#44 precedent; explicit readline is the recovery path). (b) The loop as
a fallible expression (`for! …`) — new grammar for one container,
refused for v1. **Recommend (a).**

**DEC-ITER-5 — channel termination.** (a) **Closed-and-drained ends the
loop** (close exists; endpoint counting already generalizes).
(b) A sentinel value — in-band, refused. **Recommend (a).**

**DEC-ITER-6 — reification.** (a) **Defer the whole family** (iterator
values, manual `next()`, the exhaustion signal) as ONE recorded item
gated on the CT_FUNC de-box (backlog #76); #73/#74/#76's reification
half closes as recorded-not-built, their head-form half being already
shipped. (b) Build a boxed iterator now — refused by the no-boxing
invariant. **Recommend (a).**

**DEC-ITER-7 — issue disposition.** With 1–6 ruled as recommended:
#69/#70/#71/#75 close on the ratification slice's pins; #73/#74 close
with reification recorded; #76 closes the same way; #78/#80 close on
ITER-ARRAY; #72 on ITER-FILE; #79 on ITER-CHAN. **Recommend as stated.**

## The slice ladder

- **ITER-1 (ratification) — DONE (2026-09-06).** The contract pins: dict/set
  order (both-backends stdout diff, adversarial sequence —
  `native_dict_order_adversarial` / `native_set_order_adversarial`), str
  unit (non-ASCII — `native_str_foreach_nonascii`), tuple-refusal message
  pin (already shipped as `tuple_hetero_iter`; no new case needed). This
  doc's contracts ratified above; `docs/lang/README.md` already states all
  three (insertion order for `for k in d`/`for k, v in d`/`for e in s`,
  ~L4052-4076, and "String iteration is byte-oriented" ~L4086) — checked,
  nothing further to fold in there. Closes #69/#70/#71/#75.
- **ITER-2 (array/tensor) — DONE (2026-09-06).** The fence lift with the
  odometer pin — see ITER-ARRAY above for the full account (readers swept,
  pins, teeth). Closes #78/#80.
- **ITER-3 (file) — DONE (2026-09-06).** The parking-source census found
  the opposite of the anticipated risk (native file reads were never a
  parking construct to begin with — see ITER-FILE above for the full
  account); the loop lowers on both backends, gated separately from the
  index/length-driven `coop_for_iter_ctype_ok` family. Closes #72.
- **ITER-4 (channel) — DONE (2026-09-06).** The recv-in-owner census found
  the risk was real but NARROWER than feared: the VM needed a new opcode
  (a bytecode-ENCODING constraint, not a design question), and native
  declines cleanly (a loop-termination-semantics fork disproportionate to
  this slice) rather than needing new emitter machinery of its own — see
  ITER-CHAN above for the full account. Closes #79.

Each Sonnet-sized once ruled; ITER-2 touched the gate/emitter and used
the fence-lift-in-a-throwaway discipline. ITER-3 needed the same
gate/emitter breadth (a NEW ctype threaded through checker + both
backends) but a NARROWER emitter shape than the indexed family (no
index/length at all) — the two independent per-ctype tables it still had
to touch outside that predicate (`binding_ctype`, `node_has_fallible`)
are the residue worth remembering for ITER-4: `coop_for_iter_ctype_ok`
covers its SEVEN readers, not every place a for-loop's element type or
fallibility gets decided. ITER-4 ended up needing neither table — a channel
never reaches `binding_ctype`'s per-name scan or `node_has_fallible`'s
by-name rows, because native declines the whole construct before either
would matter; its own residue is the bytecode-encoding limit (`FOR_ITER`'s
one `int32_t` arg) documented in ITER-CHAN above. The #69–#80 family is now
fully closed.
