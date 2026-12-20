<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# SmallBank in the dream dialect — a comparison study (gitea #68)

SmallBank, the benchmark Alomari, Cahill, Fekete and Röhm built to measure
what serializability costs on snapshot-isolation engines ("The Cost of
Serializability on Platforms That Use Snapshot Isolation", ICDE 2008; Cahill,
Röhm and Fekete's "Serializable Isolation for Snapshot Databases", SIGMOD 2008,
runs it), restated as velo SHOULD read once shared structs land
(`docs/shared-collections-design.md` DEC-68-21..23). **Not compilable.** Every
divergence from today's velo is tagged `S1..S12` and scored at the end as
(a) exists today and was simply not used, (b) planned (a slice or a DEC
names it), or (c) new, a proposal for the user. The tags are this doc's;
#68's slices are written `#68 S4` to keep the two apart. The method is
`docs/velofmt-dream.md`'s. Written 2026-11-08, after #68 S3c.

The point: give DEC-68-23's open questions (the spelling of a shared struct,
field views passed to tasks, by-reference vs structural fields) real code to
be judged against, and separate "the language needs X" from "we did not use
X". The six-transaction form is OLTP-Bench's (Difallah, Pavlo, Curino and
Cudré-Mauroux, "OLTP-Bench", VLDB 2013), which adds SendPayment to the
original five.

## The schema and the six transactions

Three tables: Account(name → custid), Savings(custid → balance),
Checking(custid → balance). Balances here are integer cents, so every
invariant below is exact.

| Transaction | Reads | Writes | Rolls back when |
|---|---|---|---|
| Balance(N) | savings[c], checking[c] | – | N unknown |
| DepositChecking(N, V) | checking[c] | checking[c] += V | V < 0, N unknown |
| TransactSavings(N, V) | savings[c] | savings[c] += V | the result < 0, N unknown |
| Amalgamate(N1, N2) | both of c1's balances, checking[c2] | c1's two zeroed, checking[c2] += their sum | a name unknown |
| WriteCheck(N, V) | savings[c], checking[c] | checking[c] -= V, or V + 1 when savings + checking < V | N unknown |
| SendPayment(N1, N2, V) | checking[c1], checking[c2] | checking[c1] -= V, checking[c2] += V | checking[c1] < V, a name unknown |

Every transaction first maps each name to a custid through Account.
**WriteCheck is the pivot**: it reads savings and writes only checking. Under
snapshot isolation a TransactSavings on the same customer can commit
between WriteCheck's snapshot and its commit, and a Balance that saw the
TransactSavings but not the WriteCheck closes a cycle no serial order
explains (Fekete, O'Neil and O'Neil, "A Read-Only Transaction Anomaly Under
Snapshot Isolation", SIGMOD Record 2004, is the shape; Alomari et al. find it
in SmallBank's static dependency graph). Velo's block validates every read
at commit (DEC-68-18), so WriteCheck's read of savings[c] re-runs it instead.

## The dream listing

```python
"""SmallBank in the dream dialect: three tables, one shared root."""

import random
import sort

const OPENING: int = 10000                          # cents, in each table

error struct Rollback:
    why: str

struct Bank:                                        # S1: shared where used
    """Account, Savings and Checking under ONE root: a block over any of
    them commits by one CAS and reads one snapshot."""
    accounts: Dict[str, int]                        # S2: structural fields,
    savings: Dict[int, int]                         #     keyed by field, then
    checking: Dict[int, int]                        #     by the field's key
    net: int = 0                                    # S3: money in minus out

    def custid(self, name: str) -> int ! Rollback:  # S4: a method composes
        """The customer's id; an unknown name rolls back."""  # in the block
        if name not in self.accounts:
            fail Rollback(name)
        return self.accounts[name]

enum Txn:
    BALANCE, DEPOSIT_CHECKING, TRANSACT_SAVINGS
    AMALGAMATE, WRITE_CHECK, SEND_PAYMENT

struct Done:
    """One committed transaction, as the replay checks it."""
    kind: Txn
    seq: int                                        # S5: its commit's place
    a: int                                          #     in the root's order
    b: int
    v: int
    seen: int                                       # the value it read

    def __lt__(self, o: Done) -> bool:
        """Commit order; a read-only block after the commit it saw."""
        return self.seq < o.seq or (self.seq == o.seq and
                                    o.kind == Txn.BALANCE and
                                    self.kind != Txn.BALANCE)

task balance(bank: shared Bank, name: str) -> Done ! Rollback:
    """Read-only: savings plus checking."""
    with bank.transaction() as tx:                  # S5
        c = bank.custid(name)!                      # S4
        total = bank.savings[c] + bank.checking[c]
    return Done(Txn.BALANCE, tx.seq, c, c, 0, total)

task deposit_checking(bank: shared Bank, name: str, v: int) -> Done ! Rollback:
    """Adds v to checking."""
    if v < 0:
        fail Rollback("negative deposit")
    with bank.transaction() as tx:
        c = bank.custid(name)!
        bank.checking[c] += v
        bank.net += v                               # S6: a delta, never read
    return Done(Txn.DEPOSIT_CHECKING, tx.seq, c, c, v, 0)

task transact_savings(bank: shared Bank, name: str, v: int) -> Done ! Rollback:
    """Adds v, either sign, to savings."""
    with bank.transaction() as tx:
        c = bank.custid(name)!
        s = bank.savings[c]
        if s + v < 0:
            fail Rollback("savings would go negative")
        bank.savings[c] = s + v
        bank.net += v
    return Done(Txn.TRANSACT_SAVINGS, tx.seq, c, c, v, s)

task amalgamate(bank: shared Bank, n1: str, n2: str) -> Done ! Rollback:
    """Moves all of n1's money into n2's checking."""
    with bank.transaction() as tx:
        a = bank.custid(n1)!
        b = bank.custid(n2)!
        moved = bank.savings[a] + bank.checking[a]
        bank.savings[a] = 0
        bank.checking[a] = 0
        bank.checking[b] += moved
    return Done(Txn.AMALGAMATE, tx.seq, a, b, 0, moved)

task write_check(bank: shared Bank, name: str, v: int) -> Done ! Rollback:
    """The pivot: reads both balances, writes checking only."""
    with bank.transaction() as tx:
        c = bank.custid(name)!
        total = bank.savings[c] + bank.checking[c]
        debit = v + 1 if total < v else v
        bank.checking[c] -= debit
        bank.net -= debit
    return Done(Txn.WRITE_CHECK, tx.seq, c, c, v, total)

task send_payment(bank: shared Bank, n1: str, n2: str, v: int) -> Done ! Rollback:
    """Moves v between two checking accounts."""
    with bank.transaction() as tx:
        a = bank.custid(n1)!
        b = bank.custid(n2)!
        x = bank.checking[a]
        if x < v:
            fail Rollback("insufficient funds")
        bank.checking[a] = x - v
        bank.checking[b] += v
    return Done(Txn.SEND_PAYMENT, tx.seq, a, b, v, x)

task audit(bank: shared Bank, opening: int, rounds: int) -> int:
    """Mid-run: every snapshot holds exactly the money that came in."""
    mut bad = 0
    coop for r in range(rounds):
        with bank.transaction():                    # read-only: no CAS
            mut held = 0
            for b in bank.savings.values():         # S7: iteration
                held += b
            for b in bank.checking.values():
                held += b
            net = bank.net
        if held != opening + net:
            bad += 1
    return bad

task savings_held(sav: shared Dict[int, int]) -> int:  # S8: a field view
    """The savings table alone, through a view of Bank.savings."""
    with sav.transaction():
        mut t = 0
        for b in sav.values():
            t += b
    return t

struct Knobs:
    customers: int = 10000
    hot: int = 100                                  # the hotspot's size
    hot_pct: int = 90                               # picks that land in it
    mix: List[int] = [15, 15, 15, 15, 15, 25]       # Txn order, percent
    terminals: int = 16
    txs: int = 20000                                # per terminal

task pick(mut r: random.Random, k: Knobs) -> int:
    """A custid: from the hotspot with probability hot_pct."""
    if r.randint(0, 99) < k.hot_pct:
        return r.randint(0, k.hot - 1)
    return r.randint(0, k.customers - 1)

task one(bank: shared Bank, kind: Txn, n1: str, n2: str, v: int) -> Done ! Rollback:
    """Runs one transaction of the mix."""
    match kind:
        case Txn.BALANCE: return balance(bank, n1)  # S9: one-line arms
        case Txn.DEPOSIT_CHECKING: return deposit_checking(bank, n1, v)
        case Txn.TRANSACT_SAVINGS: return transact_savings(bank, n1, v - 250)
        case Txn.AMALGAMATE: return amalgamate(bank, n1, n2)
        case Txn.WRITE_CHECK: return write_check(bank, n1, v)
        case Txn.SEND_PAYMENT: return send_payment(bank, n1, n2, v)

task terminal(bank: shared Bank, k: Knobs, seed: int) -> List[Done]:
    """k.txs transactions of the mix; the committed ones, logged."""
    mut r = random.seeded(seed)
    mut log: List[Done] = []
    coop for t in range(k.txs):
        kind = r.choices(Txn.members(), weights=k.mix)[0]   # S10
        c1 = pick(r, k)
        mut c2 = pick(r, k)
        if c2 == c1:
            c2 = (c1 + 1) % k.customers
        match one(bank, kind, f"c{c1}", f"c{c2}", r.randint(1, 500)):
            case Rollback(why):
                pass
            case d:
                log.append(d)
    return log

task replay(log: List[Done], k: Knobs, bank: shared Bank) -> int:
    """Re-runs the committed transactions serially, in commit order; counts
    every read the commit order does not give (a stale total is a skew)."""
    mut sav: Dict[int, int] = {}
    mut chk: Dict[int, int] = {}
    for c in range(k.customers):
        sav[c] = OPENING
        chk[c] = OPENING
    mut bad = 0
    for d in sort.sorted(log):
        match d.kind:
            case Txn.BALANCE:
                if sav[d.a] + chk[d.a] != d.seen:
                    bad += 1
            case Txn.DEPOSIT_CHECKING:
                chk[d.a] += d.v
            case Txn.TRANSACT_SAVINGS:
                if sav[d.a] != d.seen:
                    bad += 1
                sav[d.a] += d.v
            case Txn.AMALGAMATE:
                if sav[d.a] + chk[d.a] != d.seen:
                    bad += 1
                chk[d.b] += d.seen
                sav[d.a] = 0
                chk[d.a] = 0
            case Txn.WRITE_CHECK:
                total = sav[d.a] + chk[d.a]
                if total != d.seen:
                    bad += 1                        # the skew witness
                chk[d.a] -= d.v + 1 if total < d.v else d.v
            case Txn.SEND_PAYMENT:
                if chk[d.a] != d.seen:
                    bad += 1
                chk[d.a] -= d.v
                chk[d.b] += d.v
    with bank.transaction():                        # a block may not
        mut off = 0                                 # rebind `bad` or `c`
        for cc in range(k.customers):
            if sav[cc] != bank.savings[cc] or chk[cc] != bank.checking[cc]:
                off += 1
    return bad + off

task main() -> int:
    """Loads the bank, runs the mix and an auditor, checks every invariant."""
    k = Knobs()
    bank: shared Bank = Bank()                      # S1: fields start empty
    for c in range(k.customers):
        bank.accounts[f"c{c}"] = c                  # S11: single ops on a
        bank.savings[c] = OPENING                   #      field, one CAS each
        bank.checking[c] = OPENING
    opening = 2 * OPENING * k.customers
    mut log: List[Done] = []
    with Domain() as g:
        fs = [spawn terminal(bank, k, 1 + i) inside g    # S12
              for i in range(k.terminals)]
        a = spawn audit(bank, opening, 1000) inside g
        for f in fs:
            log.extend(await f)                     # S12
        stale = await a
    print(stale, replay(log, k, bank), savings_held(bank.savings) >= 0)
    return 0
```

## The invariants, each exact

1. **Money.** At every snapshot, savings plus checking over all customers is
   `opening + bank.net`. The auditor checks it mid-run from read-only blocks
   (`stale` must be 0), not only at the end: `net` lives under the same root,
   so a snapshot that sees a deposit's balance also sees its `net`.
   Amalgamate and SendPayment move money and leave `net` alone.
2. **No write skew, no read-only anomaly.** `replay` re-runs every committed
   transaction serially in its commit order (`tx.seq`, S5; a read-only
   block after the commit it saw) and checks that every value each one read
   (`seen`) is what the serial state holds at its position. A WriteCheck
   whose savings read went stale (the pivot above) reads a total the commit
   order does not give and is counted; so is the Balance of Fekete's anomaly.
   Then the replayed final state must equal the bank's. The replay checks
   COMMIT-ORDER serializability, stricter than serializability (WriteCheck
   then TransactSavings, with WriteCheck's savings read taken before the
   TransactSavings committed, is serializable as WC;TS but fails here) and
   exactly what validation promises: every read still holds at the commit's
   CAS. Exact over the logged reads, O(n log n).
3. **Rollbacks commit nothing.** A rolled-back transaction is not logged, so
   invariant 2's final-state equality fails if one leaked a write.

Without tag S5 the same check needs no new surface but costs more: give every
balance word its own write count (a per-key version, `Bal(amount, ver)`
under #68 S6, or `amount * 2^20 + ver` packed today), log each transaction's
(key, version) reads and writes, and test Adya's direct serialization graph
for a cycle, as Elle does (Kingsbury and Alvaro, "Elle: Inferring Isolation
Anomalies from Experimental Observations", VLDB 2020). The version stays per
key, so it adds no conflict the transactions do not already have (a SHARED
counter would, and would hide the skew it is meant to find).

Teeth (owed with the bench row): with `pt_attempt_valid` answering true,
invariants 1 and 2 are expected to fail (as #68 S3c's bank phase did: 9827
to 12991 instead of 8000); with only WriteCheck's savings read dropped from
the read set (a test-only switch), invariant 2 alone, which is its point.

## The workload

| Knob | Default here | Source |
|---|---|---|
| customers | 10 000 | ours; the published runs vary the table size |
| hotspot size, hot share | 100 customers, 90% of picks | ours, in the published shape (a small fixed hotspot drawn with high probability); a run sweeps both |
| mix (Balance, DepositChecking, TransactSavings, Amalgamate, WriteCheck, SendPayment) | 15, 15, 15, 15, 15, 25 | OLTP-Bench's default as recalled; check its config before a row quotes it |
| amounts | V in 1..500 cents; TransactSavings V - 250 (either sign) | ours |
| terminals, transactions each | 16, 20 000 | ours; `--cores` swept 1..32 |
| auditor | one, 1000 read-only blocks | ours |

The hot share is the knob that matters: it decides how often two blocks
read what the other writes, and so how often the DEC-68-17 gate engages.

## What validation and the gate do, transaction by transaction

DEC-68-18: every read enters the read set, an absent one as (key, absent);
validation compares each read's value word (absent included) against the
root the CAS expects; a lost
validation re-runs the body, and the re-run takes the commit gate (§7.1).

| Transaction | Read set | Write set | Absent reads | Re-runs when another commit changed | Gate |
|---|---|---|---|---|---|
| Balance | accounts[N], savings[c], checking[c] | – | N unknown: recorded, then the block aborts, so never validated | never: no writes, so the commit publishes nothing (`velo_ptrie_attempt_commit`'s `writes.len == 0` arm) | never: a first attempt snapshots the root without waiting on the gate |
| DepositChecking | accounts[N], checking[c], net (`+=` is a read) | checking[c], net | as Balance | checking[c] or net | after one re-run |
| TransactSavings | accounts[N], savings[c], net | savings[c], net | as Balance | savings[c] or net | after one re-run |
| Amalgamate | accounts × 2, both of a's, checking[b] | the same three | as Balance | any of the three | after one re-run |
| WriteCheck | accounts[N], savings[c], checking[c], net | checking[c], net | as Balance | savings[c] (the skew edge), checking[c] or net | after one re-run |
| SendPayment | accounts × 2, checking[a], checking[b] | the same two | as Balance | either | after one re-run |

Three consequences:
- **Account costs a read-set entry per name and never conflicts**: nothing
  writes it after the load. Absent-read validation (DEC-68-18) has no work in
  SmallBank: every miss rolls back, and an aborting exit validates nothing.
- **`net` makes every money-moving transaction conflict with every other**:
  as written, `bank.net += v` is a snapshot read plus a buffered write
  (§2.3), so DepositChecking, TransactSavings and WriteCheck all re-run
  against each other and the gate serializes them. Tag S6 (a delta write)
  is what removes that, and without it the auditor's `net` costs more than the
  hotspot. Today's version keeps the tally outside the root for that reason.
- **The gate is the root's, so it is the whole bank's.** A hot customer's
  gated re-run holds back every committer of the bank, cold customers
  included. That is DEC-68-23's stated cost ("a struct's fields contend on one
  CAS") made larger by the gate. Splitting the bank (a root per customer
  range) is what a partitioned engine does, but Amalgamate and SendPayment
  then span two roots, which DEC-68-23 does not plan (its options: gates + two
  CASes, or MCAS, neither planned). The bench row reads gate hold time against
  the hot share.

## How much runs today

Today: one `shared Dict[int, int]` holds Savings and Checking under one root,
the table packed into the key (`custid * 2 + table`); a block may touch only
that one collection (DEC-68-10). Probed 2026-11-08 at `bca00f7d` (listing
below): VM, native and `VELO_CORES=8` agree, and invariant 1 holds at the end.

| Dream | Today | Runs |
|---|---|---|
| `shared Bank` with three fields | one `shared Dict[int, int]`, key `c * 2 + table`; bench row `bench/shared_coll/bench_smallbank.velo` (adds a ledger key per customer, checks the invariants exactly, also in `tsan_cores`) | yes |
| `accounts` in the root | names map to custids by arithmetic (`c{c}` is never built); a separate `shared Dict[str, int]` read OUTSIDE the block is correct only because nothing writes Account after the load | yes, weaker |
| `bank.custid(name)!` inside the block | a call reaching a shared op is refused (§4.2 rule 3), so a key helper `key(c, t)` stays pure and the lookups are written inline | yes |
| `net` under the root | `tally[0] += delta` in a second shared Dict after the run, a choice, not a limit: a reserved key in the bank dict (`bank[NET]`) gives the mid-run auditor today, at the conflict cost above | end only |
| `tx.seq` + `replay` | not visible; the version-stamp graph check is possible today with packed versions, but not written | no |
| auditor over `values()` | a loop of point reads over `range(customers)` in one read-only block (#68 S3c's `long_body` runs 10^4 reads over 64 keys in one writing block; 2 × 10^4 distinct keys read-only is not measured) | yes |
| `savings_held(bank.savings)` | the handle itself is passed; there is no struct root to view | n/a |
| `r.choices(..., weights=)` | a `randint(0, 99)` ladder | yes |
| a list of futures, `extend` | each terminal adds into the tally itself | yes |

```python
"""SmallBank on today's velo: Savings and Checking in ONE shared Dict."""

import random

const SAV: int = 0
const CHK: int = 1
const START: int = 10000

error struct Rollback:
    code: int

task key(c: int, table: int) -> int:
    """The composite key (table, custid) packed into one int."""
    return c * 2 + table

task write_check(bank: shared Dict[int, int], c: int, v: int) -> int:
    """Debits checking by v, plus 1 when savings + checking < v."""
    with bank.transaction():
        k = bank[key(c, CHK)]
        mut debit = v
        if bank[key(c, SAV)] + k < v:
            debit = v + 1
        bank[key(c, CHK)] = k - debit
    return -debit

task send_payment(bank: shared Dict[int, int], a: int, b: int,
                  v: int) -> int ! Rollback:
    """Moves v from a's checking to b's; short funds roll back."""
    with bank.transaction():
        x = bank[key(a, CHK)]
        if x < v:
            fail Rollback(3)
        bank[key(a, CHK)] = x - v
        bank[key(b, CHK)] += v
    return 0

# balance, deposit_checking, transact_savings and amalgamate: the dream's
# bodies over `key(c, t)`. terminal: a `randint(0, 99)` ladder over the mix,
# a `match` per fallible call, `tally[0] += delta` and `tally[1] += aborts`
# at its end. main: loads 1000 customers, spawns 16 terminals of 2000
# transactions in a Domain, then prints
# `total == 2 * START * n + tally[0]` (True).
```

## The comparison, scored

Each tag's verdict was probed against the tree at `bca00f7d` where it claims
"today".

### (a) Exists today, just not used

| Tag | What | The real spelling |
|---|---|---|
| S4, part | `!` inside a block aborts it and propagates | `c = lookup(...) !` in a body: the exit plan's TXN_ABORT (`docs/shared-collections-s3.md` S3a) |
| S4, part | `fail` inside a block rolls back | probed: `fail Insufficient(src, amt)` in a body; the write set is discarded |
| S11 | single ops on a collection reached through a struct field | `b.checking[1] = 50`, `with b.checking.transaction():` on `struct Bank: checking: shared Dict[int, int]` (probed, parity ok); a block's collection must be a name or a field of one (`with ws[1].d.transaction():` is refused, bind `wh = ws[1]` first; single ops through `ws[1].d[k]` work) |
| S12, part | a comprehension of spawns, `[spawn w(i) inside g for i in range(n)]` | runs on the VM (probed); the C backend declines it in a Domain body (`codegen_gate_spawn.c`), a native gap outside #68 |
| S9 | one-line `case X: stmt` arms | `case Txn.A: print("a")` (probed: velofmt-dream's D7 has shipped) |
| (Knobs) | struct field defaults, list ones included | `mix: List[int] = [15, 25]`, `Knobs()` (probed) |
| (Done) | ordering a log by a struct's `__lt__` | `sort.sorted(log)` with `def __lt__(self, o: Done) -> bool` (probed) |
| (write_check) | a conditional expression | `debit = v + 1 if total < v else v` |
| (audit) | a read-only block as a consistent snapshot | any block with no write: never CASes, never re-runs, never waits on the gate |

### (b) Planned

| Tag | What | Where |
|---|---|---|
| S1 | `shared Bank` (a plain `struct Bank`, qualified where used) as one shared object | DEC-68-21 (a struct as a trie keyed by field index), DEC-68-23 (the unit of atomicity); **the spelling is DEC-68-23's open question**, proposed in (c) S1 |
| S2 | `Dict` fields of a shared struct are STRUCTURAL: one root, keyed by field then key | DEC-68-23 with DEC-68-22 (b) limited to declared fields. Note for its slice: Bank mixes a hashed `str` field (`accounts`) and path-held `int` fields under ONE root; R1e's keyed tries pick the key class per trie (`velo_ptrie_create_keyed`), so a per-FIELD key class under one root is new runtime work |
| S3 | a scalar field (`net`) under the same root | DEC-68-21 |
| S7 | `for b in bank.savings.values()` | #68 S4 (iteration); inside a block it is #68 S4's range-read decision. Input to it: a READ-ONLY block's range read needs no validation (it publishes nothing), so refusing only in writing blocks is an option |
| S8 | `savings_held(bank.savings)`: a field view passed to a task | **DEC-68-23's open question** ("recommend yes, it retains the struct"); the type it needs is (c) S8 |
| S11 | single ops on a structural field outside a block, one CAS each | DEC-68-21 ("a write copies the node and CASes the root") |

### (c) New: proposals, each a user decision

| Tag | Proposal | Cost, and the rule it is vetted against |
|---|---|---|
| S1 | the spelling of a shared struct (proposed: `shared struct Bank:`). **Answered by DEC-68-24**: `shared` is a type qualifier, so `struct Bank` stays plain and a use is `bank: shared Bank` (N1 built the qualifier for `Dict` and `Set`; a struct row is SS1's) | `error struct` is the precedent (a struct with a marker, `parser_decl.c`'s `VELO_TOK_KW_ERROR`). `shared` is an identifier in the stdlib today (`cuda.velo`'s launch parameter, `http.velo` locals) and in lang cases, so a reserved keyword (R10) would break them; contextual before `struct` (R101's precedent) breaks nothing, which argues for the contextual form. Alternative: a decorator `@shared` (R5, lowercase attribute); against it: `@` is compile-time evaluation, and this changes the value's representation and every operation on it |
| S2 | a structural field is spelled `Dict[K, V]` inside a shared struct, a by-reference one `shared Dict[K, V]`. **Answered by DEC-68-24** (and DEC-68-22): unqualified inside a shared value is structural, `shared` is by reference | DEC-68-23 says a shared-handle field stays by reference; this makes the spelling carry it. The cost: `Dict` means two things depending on the enclosing declaration |
| S4 | a method of a shared struct called inside its own block is part of the block | extends DEC-68-23's planned "TXN-PURE rule, widened" (so partly (b)). Today rule 3 refuses any shared op reached through a call. The runtime already routes such a call into the open attempt (`shared_txn_of`); the checker can prove the root is the block's when the receiver is the block's struct (`self`, or the struct value the block names), which a plain `shared Dict` parameter cannot show |
| S5 | `with s.transaction() as tx:` and `tx.seq`, the commit's position in the root's commit order (a read-only block: its snapshot's, ordered after that commit) | a commit counter in the root NODE, so the one CAS publishes it; one word per commit. §7's "The root record carries the count and a version" is ahead of the code (`struct velo_ptrie` holds no version): S5 would make it true. Names: a type `Transaction` (R2), a field `seq` (R3). Buys the O(n log n) replay instead of a graph check |
| S6 | an additive `+=` / `-=` whose result the body never reads is a DELTA: rebased at commit, not validated | DEC-68-6 keeps `+=` inside a block a snapshot read. A delta changes no observable value (the body never sees the read), so it stays serializable and removes the `net` hotspot (and TPC-C's `W_YTD`). It cannot apply where the update itself can fault on its value (an int `+=` wraps, probed) |
| S8 | a field view's TYPE. As written, `shared Dict[int, int]`: any shared Dict parameter takes it, but then the checker cannot tell that two views share a root, so a block on one view that touches another must be refused even when both are `bank`'s. The alternative is a view type naming its struct (spelling open) | DEC-68-23 decides whether views exist; this is how they type |
| S10 | `r.choices(xs, weights=ws)` and `Txn.members()` | R3 borrows Python's `random.choices` (a list back, `k=` optional), `weights` an R6 lowercase kwarg; `members()` is velo-original beside R102's `E.all()`; the borrowed alternative, iterating the enum (`for t in Txn`), is refused today (probed: "unbound name 'Txn'"). Library work, unrelated to #68 |
| S12 | `List.extend` and a `sum` builtin | neither exists (probed); papercuts outside #68 |

### Bottom line

The dream listing reads like the benchmark's spec, and its delta decomposes
as: the error and abort machinery is already there (a); the shared struct
itself, its structural fields and its iteration are planned (b), with
DEC-68-23's two open questions now concrete; and six proposals bear on #68
itself (c): the spelling, the structural-field spelling, methods composing
inside a block, a field view's type, and a delta `+=` (with `tx.seq` as a
cheaper checker). The delta `+=` is the one with a measurable payoff: without
it a ledger field under the root serializes every money-moving transaction.
Today's single-dict version runs at 8 cores on both backends; it cannot check
the replay or the mid-run audit.
