<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# TPC-C lite in the dream dialect — a comparison study (gitea #68)

TPC-C (TPC Benchmark C, Standard Specification, Revision 5.11, Transaction
Processing Performance Council) reduced to its two write transactions,
New-Order and Payment (the usual 45/43/4/4/4 mix gives them 88%; the spec
fixes minimums and New-Order takes the rest), plus Order-Status as the
read-only one, and restated as velo SHOULD read once shared structs land
(`docs/shared-collections-design.md` DEC-68-21..23). **Not compilable.** Every
divergence from today's velo is tagged `T1..T12` and scored at the end as (a)
exists today and was simply not used, (b) planned (a slice or a DEC names it),
or (c) new, a proposal for the user. #68's slices are written `#68 S4` to keep
them apart from the tags. The method is `docs/velofmt-dream.md`'s; the
companion is `docs/smallbank-dream.md`, whose tags this doc cites as SmallBank
S1..S12.

The point: SmallBank fits one root. TPC-C does not: its unit of atomicity is
the warehouse, and 15% of Payments and 1% of order lines reach a second
warehouse. This doc puts the cases DEC-68-23 does not plan (a two-root
commit) in front of real code, without deciding them.

## Schema and scale

| Table | Per | Spec rows | Lite rows | Lives in |
|---|---|---|---|---|
| warehouse | – | W | W | the `Warehouse` root |
| district | warehouse | 10 | 10 | `w.districts` |
| customer | district | 3000 | 3000 | `w.customers` |
| history | customer | 1 initial, + 1 per Payment | 0 initial | `w.history` (the home warehouse's) |
| order | district | 3000 initial | 0 initial | `w.orders` |
| new-order | district | 900 initial | 0 initial | `w.new_orders` |
| order-line | order | 5..15 (10 on average) | the same | `w.order_lines` |
| stock | warehouse | 100 000 | 10 000 (scaled) | `w.stock` |
| item | – | 100 000 | 10 000 (scaled) | the `Catalog` root, read-mostly |

W, the districts per warehouse and the customers per district are the spec's.
Items and stock are scaled down tenfold so a W=32 sweep fits a desktop; the
initial order, new-order and history populations are dropped (the lite starts
empty), which changes the constants of the consistency conditions below (2100
becomes 0, the initial `W_YTD` stays 300 000.00). The scale-down changes
contention too, not only memory: two orders share a stock item about ten times
as often as at the spec's 100 000 items. Money is integer cents and rates are
basis points, so every condition is exact. NURand, the 1% unused item, the 60%
by-last-name selection and the 85/15 home/remote split are the spec's. Like
most research harnesses (Silo, Tu et al., SOSP 2013) the lite runs with no
keying or think time, which turns TPC-C into a contention benchmark: the mix
is the spec's, the rate is not.

## The dream listing

```python
"""TPC-C lite in the dream dialect: one root per warehouse."""

import random

error struct Rollback:
    why: str

struct Item:
    price: int                                      # cents
    name: str

struct Catalog:                                     # T1: read-mostly, its
    """The item table: written once at load."""     #     own root
    items: Dict[int, Item]

struct District:
    tax: int                                        # basis points
    ytd: int
    next_o_id: int = 1

struct Customer:
    first: str
    last: str
    credit: str                                     # "GC" or "BC"
    discount: int
    balance: int = 0
    ytd_payment: int = 0
    payment_cnt: int = 0
    data: str = ""

struct Stock:
    quantity: int
    ytd: int = 0
    order_cnt: int = 0
    remote_cnt: int = 0

struct Order:
    c_id: int
    ol_cnt: int
    all_local: bool

struct OrderLine:
    item: int
    supply_w: int
    quantity: int
    amount: int

struct History:
    c_w: int
    c_d: int
    c_id: int
    d: int
    amount: int

struct Warehouse:                                   # T1: the unit of
    """One warehouse's rows under one root."""      #     atomicity
    id: int
    tax: int
    ytd: int
    districts: Dict[int, District]                  # T2: struct values
    customers: Dict[Tuple[int, int], Customer]      # T3: (d, c) on the path
    by_last: Dict[Tuple[int, str, int], int]        # (d, last, rank) -> c
    n_last: Dict[Tuple[int, str], int]
    stock: Dict[int, Stock]
    orders: Dict[Tuple[int, int], Order]            # (d, o)
    new_orders: Set[Tuple[int, int]]
    order_lines: Dict[Tuple[int, int, int], OrderLine]  # (d, o, n)
    cust_orders: Set[Tuple[int, int, int]]          # (d, c, o), for T9
    history: List[History]                          # T7

    def by_name(self, d: int, last: str) -> int:    # T10
        """TPC-C 2.5.2.2: the customer at position ceil(n / 2) in first-name
        order among those with this last name."""
        n = self.n_last[(d, last)]
        return self.by_last[(d, last, (n + 1) // 2)]

struct LineIn:
    item: int
    supply_w: int
    quantity: int

task new_order(w: shared Warehouse, cat: shared Catalog, d: int, c: int,
               lines: List[LineIn]) -> int ! Rollback:
    """One order, every line supplied by the home warehouse."""
    with w.transaction():
        o = w.districts[d].next_o_id
        w.districts[d].next_o_id += 1               # T4: a field path; the
        cu = w.customers[(d, c)]                    #     district hotspot
        mut total = 0
        for n in range(len(lines)):
            ln = lines[n]
            if ln.item not in cat.items:            # T5: a second root,
                fail Rollback("unused item")        #     read only
            price = cat.items[ln.item].price
            q = w.stock[ln.item].quantity
            low = q < ln.quantity + 10
            w.stock[ln.item].quantity = (q - ln.quantity + 91 if low
                                         else q - ln.quantity)
            w.stock[ln.item].ytd += ln.quantity     # T6: deltas
            w.stock[ln.item].order_cnt += 1
            amount = ln.quantity * price
            w.order_lines[(d, o, n + 1)] = OrderLine(ln.item, w.id,
                                                     ln.quantity, amount)
            total += amount
        w.orders[(d, o)] = Order(c, len(lines), True)
        w.new_orders.add((d, o))                    # T8
        w.cust_orders.add((d, c, o))
        rate = (10000 + w.tax + w.districts[d].tax) * (10000 - cu.discount)
    return total * rate // 100000000

task payment(w: shared Warehouse, d: int, cd: int, c: int, last: str,
             amount: int) -> int:
    """A home-customer payment, by id or (when last != "") by last name."""
    with w.transaction():
        w.ytd += amount                             # T6: a delta, never
        w.districts[d].ytd += amount                #     read
        cid = w.by_name(cd, last) if last != "" else c
        k = (cd, cid)
        w.customers[k].balance -= amount
        w.customers[k].ytd_payment += amount
        w.customers[k].payment_cnt += 1
        if w.customers[k].credit == "BC":
            old = w.customers[k].data
            pre = f"{cid} {cd} {w.id} {d} {w.id} {amount}"
            w.customers[k].data = f"{pre} {old}"[:500]
        w.history.append(History(w.id, cd, cid, d, amount))  # T7: blind
    return cid

struct Status:
    balance: int
    o: int
    lines: List[OrderLine]

task order_status(w: shared Warehouse, d: int, c: int, last: str) -> Status:
    """Read-only: the customer's balance and latest order."""
    with w.transaction():                           # one snapshot, no CAS
        cid = w.by_name(d, last) if last != "" else c
        bal = w.customers[(d, cid)].balance
        mut o = 0
        for k in w.cust_orders.keys((d, cid, 0), (d, cid + 1, 0),
                                    reverse=True):  # T9: a range, newest
            o = k[2]                                #     first
            break
        mut ls: List[OrderLine] = []
        if o > 0:
            for n in range(w.orders[(d, o)].ol_cnt):
                ls.append(w.order_lines[(d, o, n + 1)])
    return Status(bal, o, ls)

task audit(w: shared Warehouse) -> int:
    """The consistency conditions that hold at every snapshot of one root."""
    with w.transaction():                           # read-only
        mut bad = 0
        mut dsum = 0
        for d in range(1, 11):
            dsum += w.districts[d].ytd
            top = w.districts[d].next_o_id - 1
            mut lines = 0
            mut ol_total = 0
            for o in range(1, top + 1):             # dense: point reads
                if (d, o) not in w.orders or (d, o) not in w.new_orders:
                    bad += 1                        # CC2, CC3, CC5, CC11
                else:
                    ol_total += w.orders[(d, o)].ol_cnt
                    for n in range(w.orders[(d, o)].ol_cnt):
                        if (d, o, n + 1) in w.order_lines:
                            lines += 1
                    if (d, o, w.orders[(d, o)].ol_cnt + 1) in w.order_lines:
                        bad += 1                    # CC6: none extra
            if (d, top + 1) in w.orders or (d, top + 1) in w.new_orders:
                bad += 1                            # CC2: nothing past top
            if lines != ol_total:
                bad += 1                            # CC4, CC6: none missing
        if w.ytd != dsum:
            bad += 1                                # CC1
        for h in w.history:                         # #68 S4 over a list
            dsum -= h.amount
        if dsum != 10 * 3000000:
            bad += 1                                # CC8 + CC9, summed
    return bad
```

The terminal loop is SmallBank's (`docs/smallbank-dream.md`): a seeded
`random.Random` per terminal, a weighted pick over the three transactions
(45:43:4), NURand(1023, 1, 3000) for customers, NURand(255, 0, 999) for the
last-name syllables (it sets the by-last-name hot set) and NURand(8191, 1,
items) for items (`(((r.randint(0, a) | r.randint(x, y)) + C) % (y - x + 1)) +
x`, spelled as today's velo spells it), and ten terminals per warehouse, each
with a fixed home warehouse and a random district per transaction, as the spec
binds them.

## The remote cases (DEC-68-23 does not plan them)

Two shapes leave the home root:
- **Payment, 15%**: the customer belongs to another warehouse (`c_w` ≠ `w`).
  The spec updates the home `W_YTD` and `D_YTD`, the remote customer's
  balance, YTD and count, and inserts history under the home warehouse.
- **New-Order, 1% of order lines**: the line's `supply_w` is another
  warehouse, whose stock row the order decrements (about 9.6% of orders
  have one, `1 - 0.99^10`).

A block commits one root (DEC-68-10; DEC-68-23 keeps it for shared structs:
"a second one" is refused). The honest options, for the user to choose:

**(i) Refuse.** The lite runs with the remote shares at 0 (or W = 1). Every
transaction is one block, every condition holds at every snapshot, and the
number measured is not TPC-C's: it keeps only the single-partition case,
which partitioned engines treat as their fast path (H-Store: Stonebraker et
al., "The End of an Architectural Era", VLDB 2007), and drops the
cross-partition work they are judged by.

**(ii) Split** into one block per root, run in a fixed order, with no
rollback after the first commit (a saga without compensation:
Garcia-Molina and Salem, "Sagas", SIGMOD 1987):

```python
# Payment, remote customer: the customer's root first, then the home root.
with cw.transaction():
    cw.customers[k].balance -= amount               # ...as payment() does
with w.transaction():
    w.ytd += amount
    w.districts[d].ytd += amount
    w.history.append(History(cw.id, cd, cid, d, amount))
```

Payment has no rollback, so the second block always commits (barring a fault:
an allocation failure) and nothing is lost; New-Order decides its only
rollback (the unused item) from the catalog before either block, so a split
New-Order never needs compensating either. What breaks: a reader between the
two commits sees one half. CC1, CC2-6 and CC8-9 stay exact at every snapshot
(each lives in one root); CC10 (a customer's balance against the home
warehouses' history) and the stock totals below hold only at quiescence; and
the run is not serializable as a whole, which the spec requires. The checker
can enforce the shape (two blocks, no fallible exit after the first), but
cannot make it atomic.

**(iii) A multi-root commit**, which DEC-68-23 records as not planned:

```python
with transaction(w, cw):                            # T11: two roots
    w.ytd += amount
    cw.customers[k].balance -= amount
```

Two mechanisms are on record: take both roots' gates in a fixed order
(warehouse id: no deadlock), validate both read sets, CAS both, release; or
MCAS (Harris, Fraser and Pratt, "A Practical Multi-Word Compare-and-Swap
Operation", DISC 2002: a descriptor every reader's root load must check). The
first costs the gate convoy below on two warehouses at once and gives READERS
no common snapshot of the two roots (a read-only block reading two warehouses
could see one CAS and not the other), so the spelling would also need a rule
for multi-root reads; the second taxes every read of every root, the very path
§1's SHIP verdicts rest on. Either way the checker needs the second root named
statically (`transaction(a, b)` with both bound before the block), which
DEC-68-2 settled against for the one-root case only, plus a rule for the two
names ALIASING one root at run time (W = 1, or `c_w == w`).

## The district hotspot: `next_o_id`

Every New-Order in district (w, d) reads `next_o_id` and writes it back.
Under one root per warehouse:
- **Two New-Orders, two districts**: disjoint read sets unless they share a
  stock item (NURand-skewed, and ten times likelier at the lite's 10 000 items
  than the spec's 100 000; such a pair re-runs). The second CAS fails and
  REBASES (§4.1): validation passes, only the changed paths rebuild, the body
  does not re-run. The cost is root-CAS contention, which the 2026-11-08 idle
  S0 run shows collapsing writes as schedulers grow; one root per warehouse
  caps it at the warehouse's ten terminals.
- **Two New-Orders, one district**: the second one's read of `next_o_id` is
  stale, so it RE-RUNS; the re-run takes the warehouse's commit gate
  (DEC-68-17), so it commits.
- **While a gate is held**: a first attempt still reads without waiting, but
  its CAS meets the gated root and is a conflict (`pt_root_gated(expected)`
  in `velo_ptrie_attempt_commit`), so it re-runs and takes a ticket. The
  holder keeps the gate for its whole BODY (begin takes it), so every block
  of the warehouse that reaches its CAS during a gated body joins the
  queue, cold districts and Payments included (single ops outside a block
  wait ungated and take no ticket): under a steady stream the CONVOY is
  close to the steady state, serializing the warehouse. §1's hybrid row
  measured H with a writer task (DEC-68-17 (b)): two 64r1w clients 14 to
  261k tx/s at S=8, short blocks 10.4 to 5.4 Mtx/s. The gate that landed
  (DEC-68-17 (a)) is unmeasured; #68 S3c's fairness row owes its numbers,
  and TPC-C is the shape that reads them: gate hold time and queue length
  against terminals per warehouse.
- **Payment makes it worse unless T6 lands**: `w.ytd += amount` is a snapshot
  read (§2.3), so EVERY two Payments of a warehouse conflict, as do a Payment
  and a New-Order of the same district while the district is one copied struct
  value (each read-modify-writes it, `ytd` and `next_o_id`; T4 is what makes
  the read set field-granular). With T6's delta `+=` the YTD fields stop
  conflicting and the hotspot is `next_o_id` alone, which is TPC-C's own.

Options for `next_o_id` itself, none decided: accept the gate (the district
counter then behaves like the row lock every TPC-C engine takes on it);
assign the order id at commit (the body reads a placeholder the commit
fills in, which every use of `o` as a key would have to tolerate; no design
exists); or a counter per terminal, which the spec forbids (order ids are
dense per district, CC2-3).

## The consistency conditions that apply to the lite

From the spec's §3.3.2 (numbered as in Revision 5.11; recheck the numbers
before a bench row quotes them). The lite has no Delivery, so every order
stays undelivered, and it starts with no orders and no history.

| CC | Condition | Lite form | Exact at |
|---|---|---|---|
| 1 | `W_YTD = sum(D_YTD)` | as written | every snapshot of `w` |
| 2 | `D_NEXT_O_ID - 1 = max(O_ID) = max(NO_O_ID)` | orders and new-orders hold exactly 1..next-1 | every snapshot |
| 3 | `max(NO_O_ID) - min(NO_O_ID) + 1 = count(NEW-ORDER)` | follows from 2 with no Delivery | every snapshot |
| 4 | `sum(O_OL_CNT) = count(ORDER-LINE)` | per district | every snapshot |
| 5 | `O_CARRIER_ID` null iff a NEW-ORDER row exists | every order has its new-order row | every snapshot |
| 6 | `O_OL_CNT` = that order's line count | per order | every snapshot |
| 7 | `OL_DELIVERY_D` null iff `O_CARRIER_ID` null | trivially true (no Delivery) | – |
| 8 | `W_YTD = sum(H_AMOUNT)` over the warehouse's history | plus the initial 300 000.00 | every snapshot (history is the home root's) |
| 9 | `D_YTD = sum(H_AMOUNT)` over the district's history | plus the initial 30 000.00 | every snapshot |
| 10 | `C_BALANCE = sum(delivered OL_AMOUNT) - sum(H_AMOUNT)` | `-sum(H_AMOUNT)` of the customer's payments | every snapshot with remote at 0; quiescence under (ii), and under (iii) with gates; every snapshot under (iii) with MCAS (a check reads every warehouse's history) |
| 11 | `count(ORDER) - count(NEW-ORDER) = 2100` | `= 0` | every snapshot |
| 12 | `C_BALANCE + C_YTD_PAYMENT = sum(delivered OL_AMOUNT)` | `= 0` | every snapshot (one customer row) |

Two more, ours, for the remote lines: per supplying warehouse,
`sum(S_YTD)` equals the quantities of the order lines it supplied, and
`sum(S_ORDER_CNT)` their count; both cross roots, so they are exact only at
quiescence under (ii). The spec's serializability requirement itself (its
isolation tests) is what SmallBank's replay checks; for the lite the same
`tx.seq` replay (SmallBank S5) applies per root.

## What needs iteration (#68 S4) or `shared List` (#68 S5)

| Need | Where | Without it |
|---|---|---|
| the newest order of a customer | Order-Status (T9: a range, newest first) | a derived field `last_o_id` on the customer, written by New-Order; spec-legal as a physical choice |
| a district's orders and new-orders | the audit, CC2-6 and 11 | none needed: order ids are dense, so point reads over `range(1, next_o_id)` check them all (as `audit` does) |
| the by-last-name choice | Payment, Order-Status | none: `by_last`/`n_last` turn it into two point reads, because names never change |
| history | Payment's insert (#68 S5 `append`) | key it by the customer, `(c_w, c_d, c, payment_cnt)` (with remote at 0, `c_w` is the home warehouse and drops out): the count Payment already increments makes the key unique, with no length word to contend on |
| summing history | the audit, CC8-9 (#68 S4 over a list) | CC1 is enough mid-run; CC8-9 at the end over the keyed form |
| Stock-Level, Delivery | out of the lite | Stock-Level needs a range over the last 20 orders (#68 S4); Delivery the minimum new-order per district (an ordered range) |

So the lite needs neither #68 S4 nor S5 if the schema adds one derived field
and keys history by its count. It needs #68 S6 (struct values), composite
keys and DEC-68-21/23 regardless.

## How much runs today

Not written as a program; each piece is a spelling the #68 S3c rows already
run. One `shared Dict[int, int]` per warehouse, every row field a key (`table,
d, id, field` packed into an int, as SmallBank's `c * 2 + table`), with remote
shares at 0 (option (i)); the catalog a second `shared Dict[int, int]` of
prices, read BEFORE the block (correct only because nothing writes it);
history keyed by `(c_d, c, payment_cnt)`; Order-Status through the derived
`last_o_id`; by-last-name through rank keys (the last name as its 0..999
syllable index). What does not fit: `C_DATA` (a `str`) cannot share a
`shared Dict[int, int]`, and a block touches one collection, so it is dropped
or moved to a second dict written by a second block (a split, option (ii), for
one field). The lite then runs and CC1-6 and 8-12 can be checked by point
reads (7 is trivial); it is not a TPC-C run.

## The comparison, scored

Each "today" verdict was probed at `bca00f7d`.

### (a) Exists today, just not used

| Tag | What | The real spelling |
|---|---|---|
| T12 | the unused-item rollback | `fail Rollback("unused item")` inside the block discards its writes (as SmallBank S4) |
| (NURand) | `\|` on ints, a seeded generator | `(5 \| 2) % 4`, `random.seeded(seed)`, `r.randint(lo, hi)` (probed) |
| (C_DATA) | an open-start str slice | `s[:500]` (probed) |
| (the structs) | field defaults | `next_o_id: int = 1` (probed, SmallBank's Knobs) |
| (a list of roots) | a block on a struct reached through a list | bind first: `wh = ws[i]`, then `with wh.d.transaction():` (probed; `ws[i].d` as the block's collection is refused) |
| (audit) | a read-only block over thousands of point reads | #68 S3c's `long_body`: 10^4 reads in one block |

### (b) Planned

| Tag | What | Where |
|---|---|---|
| T1 | `shared Warehouse`, `shared Catalog` (plain structs, qualified where used) | DEC-68-21 and DEC-68-23; the spelling is answered by DEC-68-24 (SmallBank S1) |
| T2 | struct values in a structural field | #68 S6 (struct values, copied whole) under DEC-68-23; the structural-field spelling is SmallBank S2's (c) proposal, and a per-field key class under one root is new runtime work (SmallBank S2) |
| T3, part | composite keys as a derived-dunder struct (`@derive[eq, hash] struct DO: d: int; o: int`) | `Dict` today (probed), `shared Dict` at #68 S2c |
| T7 | `w.history.append(...)` | #68 S5 (`shared List`; `append` reads the count, decided at S5, DEC-68-18) as a structural field, + #68 S6; the field spelling and per-field key class as T2 |
| T8 | a structural `Set` field | DEC-68-23 (any declared collection field), with T3's keys; the field spelling and per-field key class as T2 |
| T10 | `self.by_name(...)` inside the block | SmallBank S4 (c): the same proposal |

### (c) New: proposals, each a user decision

| Tag | Proposal | Cost, and the rule it is vetted against |
|---|---|---|
| T3 | tuple keys of int-like and str parts (`Dict[Tuple[int, int], V]`, `(d, o)`), the int-like prefix on the path in lexicographic order | `Dict` and `Set` refuse a `Tuple` key today (probed: "a dict key must be int, str, ... or a struct with `__eq__` and `__hash__`"). A composite key is a `@derive[eq, hash]` struct today in `Dict` (probed) and with #68 S2c in `shared Dict`, which gives DEC-68-22 (b)'s one-root atomicity. What is new is the `Tuple` spelling (refused as a key today) and a PATH-HELD order over the int-like prefix, which T9's range needs and a hashed key cannot give. `Tuple[...]` is R2's spelling; no new name |
| T4 | field paths into a struct value as key paths (`w.districts[d].next_o_id += 1`), so read and write sets are per field | #68 S6 copies a struct value whole: then a New-Order's read of a district's `tax` conflicts with every Payment's `ytd` write. A structural struct value is DEC-68-21's field-index trie, nested; no new name |
| T5 | a read of a SECOND root inside a block, read-only, validated at commit by that root's identity | today refused (DEC-68-10); the catalog is read before the block instead. Validating a foreign root that the block does not write is not enough for serializability: a read-only block that reads two roots can close a cycle with a one-root writer (the read-only anomaly, Fekete, O'Neil and O'Neil, SIGMOD Record 2004). The case the lite needs, a root nobody writes after load, is safe trivially; anything wider needs a proof and a row |
| T6 | the delta `+=` | SmallBank S6, the same proposal; here it removes the `W_YTD` / `D_YTD` / `S_YTD` conflicts |
| T7, part | a BLIND append (the index never read) rebased at commit like T6 | removes the history length-word hot key; the alternative is the `(d, c, payment_cnt)` key |
| T9 | `s.keys(lo, hi, reverse=True)`: a half-open key range, either direction | extends #68 S4's `keys()`; `reverse` is Python `sorted`'s kwarg (velo's `sorted` has none), R6 (lowercase short kwarg); meaningful only for path-held keys (T3). Alternative under R3: `s.irange(lo, hi, reverse=True)` (Python's sortedcontainers), which keeps `keys()` Python's; a user choice. Order-Status runs it in a READ-ONLY block, where the range needs no validation (SmallBank S7's input to #68 S4) |
| T11 | a multi-root block, `with transaction(a, b):` | not planned (DEC-68-23); options (i)-(iii) above. The spelling is DEC-68-2's rejected (b), R11's free-function family, revived only for two roots |

### Bottom line

TPC-C lite reads cleanly in the dream dialect once shared structs exist,
and the remote work is the whole question. Within one warehouse the dream
needs DEC-68-21/23 with #68 S6 and composite keys; T3 (ordered tuple keys)
and T4 (field-granular struct values) decide whether the conflicts are
TPC-C's own or artefacts of the layout, and T6 (deltas) whether the YTD
fields serialize Payment. Across warehouses the user chooses among refusing
(a clean number that is not TPC-C), splitting (TPC-C's work without its
atomicity) and a multi-root commit (unplanned, and it taxes either the
gates or every read).
