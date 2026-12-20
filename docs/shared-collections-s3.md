<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# The transaction block as built (gitea #68 S3)

The design is `docs/shared-collections-transactions.md` §4 (semantics, the
checker's rules, the shared plans, every block context) and
`docs/shared-collections-runtime.md` §7.1 (commit, the gate). This file records how S3 is built, slice by slice; the design doc
keeps the rules.

## S3a: checker, plans, VM; native declines

**Surface.** `with d.transaction():` parses to `VELO_AST_TRANSACTION` (a = the
collection, b = the body; `parse_transaction` in `parser_stmt.c`). The
collection is a name or a field chain off one (`d`, `self.d`); `d.transaction()`
anywhere else is refused, naming the block form.

**Runtime (`shared_coll.h`).** `velo_lang_shared_txn_begin(s)` /
`_commit(&committed)` / `_abort()` over a ptrie attempt
(`velo_ptrie_attempt_*`, plus `velo_ptrie_attempt_lookup`, the attempt's
presence form). The open transaction is the calling THREAD's: a body never
parks or yields (rule 1), so the thread's transaction is the running task's.
While it is open every operation of `shared_coll.h` on ITS collection is
routed to the attempt (`shared_txn_of`): `d[k]`, `get`, `in` read the
snapshot and record the read (absent included), `d[k] = v`, `add`, `del`,
`remove` buffer, and `d[k] op= v` is a recorded read plus a buffered write
with the single op's arithmetic and faults. So neither backend has an
operation of its own inside a block: the VM's SHARED_* opcodes and native's
`cgshared.h` calls are unchanged, and only begin / commit / abort are new.
A str key or value passed to the attempt is copied and held until the
attempt ends (an attempt borrows its words until commit or abort). A
conflicting commit keeps the record (closed), so the re-run's begin takes the
commit gate (§7.1). An allocation failure inside the body marks the record:
the read answers absent (so `d[k]` faults "key not found", `get` / `in`
answer the default / False) and the commit raises OOM, publishing nothing.

**Checker.** While checking the body (`tc_check_transaction`,
`typecheck_shared.c`, `tc->txn`): an operation on any other shared
collection is refused (DEC-68-10, `tc_shared_txn_op`), `len` is refused
(DEC-68-18), a nested block is refused, and the §2.3 two-operation warning
is not raised. After every body is checked (`tc_check_transactions`,
`typecheck_txn.c`): rule 4 / 5 syntactically (spawn, Domain, defer,
errdefer, yield, return, a break / continue leaving the body); rule 2's
rebinding half against the bindings declared before the block (every
parameter and every name bound by a statement written before it); the
TXN-PURE query (`tc_txn_body_impure`: the waits walker's CHECK mode plus the
`txn_rule` leaves: print, file / socket / TLS calls, every send and reply, an
`@extern` call, a call through a `mutates` function value (and, conservatively,
any function-value call whose possible target has a leaf), and a
shared-collection operation or block reached through a call). The implicit
dunders count as calls: at every node whose type holds a struct (fields,
elements and a protocol's structs included) the query enters that struct's
`__str__`, `__hash__` and `__eq__`, whether or not the node is rendered or
keyed there (conservative: reading a field of a struct whose `__str__`
prints is refused), once per struct per query; the one exemption is the
enclosing method's own `self` read in its body (a read-only block in
`__str__`), so a recursive call into the block's own task is still entered.
Rule 2's mutation half (`tc_txn_body_mutates`,
the read-only walk in lambda mode with the outer bindings as roots; the
block's own index writes and `del` on a shared collection are its write set)
also refuses binding a `mut` local of a by-reference type to anything but a
fresh value (a container literal, a comprehension, a constructor, `.copy()`):
anything else may be an outer object, and writing through the alias would
mutate it. Cases:
`typecheck/shared_txn.velo`.

**Plans.** The cancel plan arms a `TXN_ABORT` chain obligation for the body
(`cp_txn`), so a fault inside it runs the abort before anything armed
outside, and reports the body's fall-through as an escape keyed on the
TRANSACTION. The exit plan turns that fall-through into one `TXN_COMMIT`
obligation (the commit and its re-run edge) and a chain `TXN_ABORT` into the
exit obligation `TXN_ABORT`, the first one a `!` / `fail` out of the body
owes. `velo_lang_cancel_body_has_defer` counts a transaction, so a body
holding one gets a plan (and fault heads). The fault plan's `armed` for a
body statement is the TRANSACTION. No new cancel point (nothing in the body
parks); capture_plan unchanged (rule 6).

**VM.** Three opcodes: `TXN_BEGIN` (pops the handle), `TXN_COMMIT` (pushes
whether it published), `TXN_ABORT`. `cc_shared_txn`: `top: <d>; TXN_BEGIN;
<body>; TXN_COMMIT; JUMP_IF_FALSE_BOOL top`, the commit read off the plan's
fall-through; `emit_exit_obs` emits a `!` / `fail` edge's `TXN_ABORT`; a
fault landing for the `TXN_ABORT` chain obligation is `TXN_ABORT`. A NESTED
run (a generator pull, a dunder's sub-VM) that faults runs its own frames'
fault chains before the outer opcode raises the fault
(`vm_nested_fault_chain`, gitea #1060), so a block open in it is aborted by
its own landing. A block inside a DEFER body heads its own TXN_ABORT too: in
the defer's inline copy at an edge (`cc_shared_txn` re-heads the forced
floor at the block's obligation) and in its landing copy (every obligation
inside a live defer's body gets a landing, `in_defer`). Where a landing's
fault runs no further chain (a cancel's or a cut's landing, DEC-DC-4 (a);
a generator's close landing), the VM aborts the thread's block at that
point (`lang_vm_cchain_run`, `gen_close`), the block's only abort there;
natively `velo_cgshared_txn_end` aborts a block whose body skipped on a
latched fault. Pinned by `shared_txn_in_defer`. (S3a shipped a belt here, an abort in `gen_run` and
`vm_state_fini`; #1060 removed it.)

**Native.** S3b below.

**Pins.** `test_lang_shared_coll` (the phantom at the block's runtime: a body
reads k absent, an outside store of k commits, the commit conflicts and the
body re-runs and sees k; teeth: with the absent-read validation neutered in
`pt_attempt_valid` the run count is 1, not 2; the in-block ops and an abort),
`test_lang_typecheck_shared` (every refusal), `test_lang_codegen_shared`'s
`test_shared_txn_vm` (VM-only output pins of `codegen/56_shared_txn.velo`:
the ops, every block context the VM runs, and `fail`, `!` and a fault in a
body, a generator's and a dunder's block, each followed by a single op and a
block on the same thread; teeth: without the fault landing's TXN_ABORT a
defer armed outside the block loses its write, and likewise a consumer's
defer without `gen_run`'s abort), `test_lang_exit_plan`'s corpus cross-check (the
VM's recorded TXN_COMMIT / TXN_ABORT emission against the plan).

**Residue.** The `parallel for` context waits on the handle's capture (S1
residue: the VM refuses a `parallel for` that captures a handle). The
long-body, fairness, hot-key and concurrency rows are S3c's.

## S3b: native

**Lowering** (`lower_shared_txn`, `codegen_shared.c`; the runtime's
latch wrappers `velo_cgshared_txn_begin` / `_end` in `cgshared.h`):

```c
do {
    velo_cgshared_txn_begin(<d>, velo__err);
    <body>
} while (!velo_cgshared_txn_end(velo__err));   /* the RERUN edge */
```

`_end` commits, or aborts when a fault is latched (a failed begin, or a
body that SKIPPED on a fault: a defer body's statements skip rather than
leave), and answers false only for a lost commit. The C loop captures no
`break` / `continue`: rule 5 refuses one leaving the body. The gate admits
the block where its collection and body are native (`native_stmt_ok`); a
Domain body admits it as a plain statement (`domain_branch_plain_stmt_ok`
declines a `!` / `fail` in it that leaves the Domain, as for any buried
escape).

**The abort.** While its body lowers, the TRANSACTION sits on the defer
stack (`eu_defers`, armed error-only), and `lower_one_defer` lowers an armed
transaction as `velo_lang_shared_txn_abort()`, never its body. So the three
native paths that run what is armed run the abort first, from the plans and
nothing else: a `!` / `fail` out of the body (the exit plan's TXN_ABORT, its
edge's first obligation, `lower_exit_defers_range`), a fault in a sync
function (`lower_fault_defers`, innermost first, so before a defer armed
outside the block), and a fault in an async task (the fault head is the
cancel plan's TXN_ABORT obligation; its chain landing in
`codegen_async_domain.c` is that abort, then the chain goes on).

**A generator's fault return.** A generator step (and an eagerly collected
generator) that faults runs what it armed before it returns, as a sync
function does: every fault edge of a step leaves through
`emit_gen_fault_leave` (`lower_fault_defers`, then the bail), so the
transaction armed on the defer stack is aborted there, before the
consumer's latch guard runs anything the consumer armed (`pull_then_defer`'s
66), the VM's order (`gen_run`'s nested chain). (S3b shipped a belt here, an
abort in `lower_native_error_bail`; #1060 removed it.) A dunder is an
ordinary method natively, whose fault runs its armed abort like any sync
function's.

**Pins.** `test_lang_codegen_shared`'s `test_shared_txn`: the three rows of
`codegen/56_shared_txn.velo` (S3a's VM rows) now compile, RUN and diff
against the VM with absolute output, every §4.4 context the VM runs
included, and a generator collected eagerly as well as one pulled lazily;
each through `tools/parity-asan.sh`. Teeth: with a generator step's fault
running none of its armed obligations, `shared_txn_aborts` fails natively
(the generator's attempt stays open, so the consumer's defer writes into it
and the next begin on that thread finds one open; a Debug build asserts); the
exit plan's corpus cross-check (`test_lang_exit_plan`) holds the native
TXN_COMMIT / TXN_ABORT emission against the plan.

## S3c: the concurrency rows

**Correctness, under 8 schedulers, both backends** (`tools/tsan_cores.sh`,
`tests/system/scripts/cores_shared_txn.velo`, VM `--cores 8` and native
`VELO_CORES=8`, TSan clean). One program, a phase per §9 row, each an exact
invariant only a serializable block keeps: the bank (16 children moving 7
between eight accounts: the sum stays 8000), single ops against blocks (8
children `c[0] += 1` outside any block, 8 running `c[0] += 10` in blocks:
16000), check-then-insert (16 children each trying every key of 200: exactly
200 wins), the write-skew pair (a and b, 30 each, decremented only while
`a + b >= 1`: ends at exactly 0, stronger than §9's `>= 0`), and fairness
plus the long body (a task of 64-read blocks and a task of 10^4-read blocks,
each also incrementing a key the narrow tasks write, among 14 narrow tasks on
keys of their own: 5644, so a wide or long block is validated against the
narrow writers; its 40 and 4 committed blocks are progress checks). Teeth:
with `pt_attempt_valid` answering true every phase breaks (bank 9827-12991,
mixed 7026-9059, inserts 488-921, skew -1, the narrow-and-wide sum below
5644).

**Measurement** (`bench/shared_coll/bench_txn.velo`, run.sh's part `txn`):
the hot-key 8r8w against both owner controls (an owner task running each
block, and the batching owner), and the fairness and long-body shapes with
the wide task's own time per block. The ctest case runs it in the gate
profile (exit status only); the numbers, and so the verdicts §1 left open
for the hot key and §4.5's rule for long bodies, are idle-box work
(`tools/idle_bench.sh`). The gate's hold time, the re-run count and the
limbo peak are not visible to a velo program: a C-level row is the place
for them if the verdict needs them.

## S3d: one hash per attempt operation (#1050)

An attempt's read and write records (`pt_read_t`, `pt_write_t`) keep the
key's path (`pt_model_path`, the trie's hash on a keyed trie), and its
indexes (`pt_index_t`) keep a path per slot. Each public attempt operation
hashes its key once (`velo_ptrie_attempt_remove` too, whose read and write
share it), and that path serves the write index, the read index and the
descent (`pt_descend_at`). The commit's validation and build re-descend from
the records' paths; an index doubling places by the kept paths; a probe
compares paths before it asks the model's `eq`, so a str key is compared
byte-wise only against a key with the same hash. The address index of fresh
blocks uses the address as its path. A keyed inline entry a write pushes
down is still re-hashed: that key is the trie's, not the attempt's (user
ruling).

**Pin.** `test_ptrie_keyed`'s `test_an_attempt_hashes_a_key_once_per_op`
counts the key ops' hash calls: 40 reads (the read index doubles from 16
slots to 128), 40 re-reads, 24 own-write insert-then-read pairs and a
remove hash once each, and the commit (replaces and a remove of present
keys), rebasing over an outside write so that validation runs too, hashes
nothing. Teeth: against the previous `ptrie.c` the 40 reads
alone hashed 214 times; with only validation, or only the build, hashing
again, the commit fails the count (170 or 178 against 130).
