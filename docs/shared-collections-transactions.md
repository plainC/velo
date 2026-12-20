<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Shared collections: the transaction block (§4)

Part of the shared-collections design (gitea #68). Section numbers run
across the set: §1-§3 [surface](shared-collections-surface.md), §4
[transactions](shared-collections-transactions.md), §5-§6 [keys, values and
the handle](shared-collections-values.md), §7
[runtime](shared-collections-runtime.md), §8 [limbo
runaway](shared-collections-limbo.md); the Current state, the §9 slice plan
and the §10 decisions (DEC-68-*) are in the [core
doc](shared-collections-design.md).

## 4. The transaction block

```python
with counts.transaction():
    a = counts.get(src, 0)
    if a >= amount:
        counts[src] = a - amount
        counts[dst] = counts.get(dst, 0) + amount
        moved = True
    else:
        moved = False
print(moved)
```

### 4.1 Semantics

- The block reads ONE published root (its snapshot). Its writes go to a write
  set, and reads inside it see its own writes. It tracks a read set (key →
  leaf identity, or ABSENT, at read time; DEC-68-18).
- At the block's normal end it COMMITS: it builds the new paths and CASes
  the root. On a failed CAS it REBASES: it re-validates the read set against
  the new root and, if nothing it read changed, rebuilds only the changed
  paths and CASes again. Disjoint keys never re-run the body (§1: 19.4
  failed CAS per commit at S=32, 0.000 re-runs).
- When a key it read did change, the BODY RE-RUNS on the new root. After
  one re-run (H's policy) the next attempt takes the trie's commit GATE
  (§7.1) and runs while other committers are held back, so it commits: a
  block never fails for contention, and there is no user-visible `retries`
  (DEC-68-5). Nothing on this path parks, so the block is not a resume
  point (DEC-68-17).
- Backoff never sits between rebase and CAS (spike: 3.5 vs 10.3 Mtx/s).
- An attempt's allocations come from the trie pool's per-attempt chunk,
  never the task arena. An abandoned attempt resets its chunk; its nodes were
  never published and need no QSBR.
- v1 touches ONE shared collection per block: an operation on another
  shared collection inside the body is refused ("a transaction commits one
  collection's root", DEC-68-10). Nested `transaction()` on the same
  collection is refused too.
- READ-SET COVERAGE (DEC-68-18). The snapshot is the moment the block
  began; another task may commit after it, through a single op (`+=`
  included) or a block. Validation catches that only for what the read set
  holds, so EVERY read the body makes enters it:
  - a present key: (key, leaf identity);
  - an ABSENT key (`k in d` that is `False`, a `d.get(k, dflt)` miss):
    (key, absent), and a commit validates that the
    key is still absent. Without it, a block that checks `k not in d` and
    then inserts commits over another task's insert (a phantom);
  - `len(d)` reads the root record's count. v1 REFUSES `len(d)` inside a
    block ("`len` of a shared collection inside a transaction"), because
    validating the count makes every concurrent insert or delete re-run the
    block, and no spike row measures that cost (DEC-68-18 option (b));
  - iteration inside a block (S4) is a read of a key range; S4 decides
    between validating the range and refusing it, with its own row;
  - a read served from the block's OWN write set records nothing: the
    block wrote that state itself, so it cannot be stale, and recording it
    would make a blind write followed by a read conflict spuriously;
  - an aborting exit (`!`, `fail`, a fault, including `d[k]`'s missing-key
    fault) writes nothing and needs no validation.

  Per operation inside a block:

  | Op | Read set | Write set |
  |---|---|---|
  | `d[k]` hit | (k, leaf) | – |
  | `d[k]` miss | none: the fault aborts the block | – |
  | `d.get(k, dflt)` | hit (k, leaf); miss (k, absent) | – |
  | `k in d` / `x in s` | (k, leaf) or (k, absent) | – |
  | `d[k] = v`, `s.add(x)` | none (blind) | write / insert |
  | `s.remove(x)` | (x, leaf); a miss faults (`Set.remove`'s contract), which aborts the block | remove |
  | `del d[k]` (DEC-68-19) | (k, leaf); a miss faults as `d[k]` does, which aborts the block | delete |
  | `d[k] += 1` | (k, leaf); a miss faults | write |
  | `len(d)`, `len(s)` | refused in v1 (§4.2 rule 7) | – |

  VALIDATION compares against the exact root the CAS expects, and leaf
  identity is ABA-free because an attempt that has reported quiescence
  never validates its old read set: it re-runs (§7.1). With every read
  validated under those two conditions, a committed block is serializable,
  not merely snapshot-isolated: two blocks that each read what the other
  writes cannot both commit on stale values (no write skew).

### 4.2 What the body may do (the checker's rules)

A body may re-run, so it must be pure apart from its write set.

1. **No park, no yield.** The body, and everything it calls, reaches no wait.
   This is the same walker that already enforces "a generator body cannot
   suspend" and "`__str__`/`__eq__`/`__hash__` cannot suspend"
   (`typecheck_defer.c`, `tc_check_generator_waits` / `tc_check_dunder_waits`),
   and "a defer body cannot wait" (`tc_check_defer_waits`), run over the block
   body as a fourth sharer, so a coop loop, `recv`, a bounded `send`, `sleep`,
   `await` and a call through a `parks` function value (R101) are refused. That
   walker's CHECK mode does not report everything a re-run must not repeat
   (print, file I/O, an unbounded `send`), so
   rule 3 is a query of its own. The VM runs the body in its ordinary dispatch,
   which yields only at coop loops, so "no wait reached" is also "no slice
   boundary inside the block" on both backends.
2. **No assignment to a binding declared before the block, and no mutation
   of an object reachable from one.** This is NEW checker work, not M4 as it
   stands: M4's `frozen` is a value fact (rebinding a frozen name is
   allowed, a scalar is never frozen, a `mut` local is free). S3 adds a
   block-scoped origin, so each outer binding's object is frozen inside the
   body through M4's doors (D1-D7, D3/D3f/D4 for a `mut` parameter), plus a
   refusal to REBIND an outer binding, so `total += 1` there is refused with
   "a transaction body may run more than once". A binding first assigned
   inside the block is visible after it and holds the committed run's value
   (`moved` above). DEC-68-4.
3. **No side effects: the TXN-PURE query.** A new mode of the one waits
   walker (`typecheck_defer.c`), transitive through calls like the others,
   whose leaves are: every wait (rule 1); `print` and every file, socket and
   TLS operation, the gen-rule-exempt `sock_write` included; every `send`,
   bounded or not; every `@extern` call; `spawn` and `cancel`; a call
   through a `mutates` function value (R101); and every shared-collection
   operation reached through a CALL. The body's own lexical operations on
   its collection are its write set, while a callee's `d[k] = v` would commit
   outside the transaction and repeat on every re-run. The checker answers
   it, and both backends only see accepted programs. S3 carries one refusal
   case per leaf.
4. **No `spawn`, no Domain, no `defer` / `errdefer`** inside the body (a
   child would outlive an abandoned attempt; a defer registered by an
   attempt that re-runs would need a rule for which run's defers fire, and
   v1 has no use for one).
5. **Escapes.** `!`, `fail` and a fault ABORT: the write set is discarded,
   nothing commits, and the error or fault propagates as it would from any
   statement. `return`, `break` and `continue` out of the body are refused
   in v1 (DEC-68-3), because both readings (abort, as the spike assumed, or
   commit, as Django's `atomic` does) surprise someone. Inside the body, a
   loop's own `break` / `continue` are fine.
6. **Lambdas** may be created in the body. With v1's copy-out reads there
   is no view to capture, and the handle itself is SHARE (§5.3), so
   `capture_plan.c` needs no new arm.
7. **No `len` of the block's collection** (DEC-68-18 (b)): refused with
   "`len` of a shared collection inside a transaction"; S3 carries the
   refusal case. `shared List` follows DEC-68-31.

**DEC-68-31: `shared List` in a transaction block. SETTLED (user
2026-11-13): option 2.** Inside a block, `xs.append(v)` is a DEFERRED
COMMUTATIVE op, like a shared Dict's `+=`: the block records "append v" and
reads nothing (not the tail path, not the last key). At commit the block's
appends take consecutive indices after the then-current last key,
atomically, so concurrent appending blocks never conflict on the tail. The
order of the commits gives the order of the elements, so the result stays
serialisable. The block cannot learn its element's index before the commit.
`xs.pop()` and `len(xs)` stay REFUSED inside a block (rule 7, DEC-68-18
(b)), with a diagnostic that points to doing them outside it. Keyed
`xs[i]` / `xs[i] = v` are ordinary validated reads and buffered writes; a
negative index there reads the length too, so a constant one is refused and
a computed one faults (`a negative index on a shared List inside its
transaction block`). As built (S5 L4): `velo_ptrie_attempt_append` buffers
the append, and the attempt's build places its appends after the last key
of the root it CASes (a rebase decides them again), gate fallback
included. Its pins:
- two blocks appending at once both commit, with no index lost or taken
  twice (a SMALL `tsan_cores` row: #1173);
- an append and then a keyed read of an unrelated index in one block;
- `pop` and `len` in a block are refused.

### 4.3 The shared plans

CLAUDE.md "Adding a Language Construct" asks that a new statement be an
ARM IN THE SHARED PLAN, never a rule restated per backend.
- **exit_plan.c**: the block is a new SCOPE kind with one obligation, ABORT
  (discard the write set, release the attempt chunk, and RELEASE THE COMMIT
  GATE if this attempt holds it, §7.1), owed by every escape
  edge out of the scope. Rule 5 leaves only the fallible edges (`!`, `fail`)
  and the fault edge. The fall-through owes COMMIT. Both obligations are
  plan entries the VM compiler and the two native emitters read; none of
  them knows the rule.
- **exit_plan.c, the RERUN edge**: a failed validation is a back-edge from
  the body's end to its start. Its obligations: reset the body's locals,
  reset the attempt chunk, re-read the root. It is a plan entry the VM and
  both emitters read, never a per-backend loop (rule 4 keeps defers out of
  the body, so the edge owes no defer).
- **fault_plan.c**: every fault position inside the body carries ABORT
  before the existing unwind of the ENCLOSING scopes (their defers, joins).
- **cancel_plan.c**: nothing in the body parks, so there is no cancel point
  inside it; a cancel lands before or after the block. No new arm, but the
  codegen gate's escape walkers name the new scope kind, so a missed entry costs
  a decline.
- **capture_plan.c**: no change (rule 6).
- **The codegen gate** (`native_*_ok`) asks the plan (`cg_gate_plan_exit`) and
  admits the block where the emitter handles it. The fence comes off in the
  same commit as the emitter arm. `--why-not-native` names any residual
  decline.

### 4.4 Every block context, both backends

| Context | Admitted | Note |
|---|---|---|
| task body, nested `if`/`elif`/`else`, `while`, `for` | yes | the base case |
| a coop loop's body | yes | the yield sits between iterations, outside the block |
| a struct method body (`mut self` or not) | yes | `self` is an outer binding: frozen in the body |
| `match` arm, `select` arm body | yes | the arm is the enclosing scope |
| `defer` / `errdefer` body | yes | the block never parks (§7.1), so it is legal on a cancel's cleanup path |
| `with Domain()` body | yes | `native_domain_ok` (`codegen_gate_domain.c`) gains the arm with the Domain emitter (`codegen_async_domain.c`); the VM compiles it anywhere |
| `with <file>` block | yes | the file is an outer binding; `write(f, ..)` in the body is refused by rule 3's query |
| `parallel for` body | yes | the reason the feature exists; the handle crosses E8 by SHARE (`pfor_capture_kind_ok` admits a `shared` Dict/Set capture; `shared_txn_pfor`, `cores_shared_pfor.velo`) |
| generator body | yes | no park either way |
| `__str__` / `__eq__` / `__hash__` | read-only blocks only | dunders are read-only (a write is refused by the existing rule) |
| inside another transaction body | no | DEC-68-10 |

Each "yes" row is a codegen-parity case in S3 (compile and RUN, diffed
against the VM), and the same rows go through parity-asan.

### 4.5 Long bodies (a stated risk)

A body holds its snapshot and reports no quiescence until it ends. That is the
long non-quiescent stretch §8 blames for the reclaim convoy, and under the
commit gate a long body also holds every other committer back. v1 has no length
rule (rule 1 already bounds a body to computation). S3 carries a row: one long
body (10^4 reads) among short ones, measuring the commit gate's hold time, the
others' spin time and spinner CPU, and the limbo peak, on an idle box and with
more schedulers than free cores. A rule (a refusal past a size, or a read-only
body running ungated) is chosen from that row.

**Instrumentation (`bench/bench_ptrie_attempts.c`, `bench_ptrie_attempts_runs`
gates its exit status only).** It drives attempts straight through
`velo/collections/ptrie.h`: W writers (1..8, each on its own scheduler), every
attempt reads `body` keys (1, 64, 10^4) and increments one shared counter, so
a commit landing in between makes that attempt re-run, and a re-run takes the
commit gate. It reports gate holds, mean and max hold ns (begin returned to
commit returned on a gated attempt: an UPPER BOUND on the gate hold, since it
includes the retire and reclaim tail after the gate is released), re-runs per commit and the peak of the
writers' own scheduler limbo. First numbers, a busy box (**load1 10.2 of 32
CPUs, not idle**; idle numbers are the benchmark rung's job), Debug build:
hold mean (upper bound) 0.8-1.1 us at body 1, 11-13 us at 64, 0.72-0.85 ms at 10^4 (max 1.1
to 3.2 ms); re-runs per commit 0.7-0.8 at 2 writers and 0.97-1.0 from 4 (past
2 writers nearly every attempt re-runs once and commits under the gate); limbo
peak 32-134 nodes at body 64 and 10^4, 79-1816 at body 1. The limbo peak is
bound by the grace period (every peer must report quiescence, which a writer
does at a conflict, a gate wait or its own 32-commit boundary), so it follows
the peers' cadence and is load-sensitive: another run at load1 17 saw 32-64.
