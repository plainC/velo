<!-- SPDX-License-Identifier: GPL-2.0-only -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Shared collections through the language (gitea #1031, #68 S0)

What a velo program gets from `shared Dict` / `shared Set`
(`docs/shared-collections-design.md`): their speed, their memory per key and
the reclaim's effect, measured by velo programs on the VM and natively,
against controls written in velo. `bench/bench_ptrie.c` is the C-level
layout microbench and is not this.

## Running it

```sh
cmake -B build-rel -DCMAKE_BUILD_TYPE=Release -DVELO_BUILD_BENCH=ON
cmake --build build-rel -j8
bench/shared_coll/run.sh                     # the report profile, both backends
bench/shared_coll/run.sh --profile full --trials 3
tools/bench_report.sh                        # runs build-rel/bench/bench_shared_coll too
tools/idle_bench.sh --wait-idle              # step shared_coll: the full profile
```

`run.sh` builds each program natively (`--emit-c`, the codegen driver, the
parity cflags at `-O2`, the runtime archives), runs every row in the memory
cage with `VELO_SCHEDSTATS=1`, and writes `rows.txt`, `raw/` and `report.md`
under `--out` (default `<scratch root>/shared-coll/<UTC stamp>`). The VM rows
run `velo --quiet --cores S`, the native ones `VELO_CORES=S`. Numbers are
trustworthy only from an idle box: the report records the 1-minute load at
the start of every row and at the end.

`VELO_CPU_AFFINITY=compact|spread|<cpu list>` in the environment places the
schedulers of both backends (the VM's `velo` and the native binary read it),
and the report's preamble records it; unset, the OS places the threads run by
run.

The ctest case `bench_shared_coll_runs` runs the `gate` profile against
`build/` and gates its exit status only (a program that stops running, a
missing row, a failed cross-check); it skips 77 without
`-DVELO_BUILD_BENCH=ON`. No timing is ever judged (CLAUDE.md, "the ladder
has no bench rung").

## The programs

| File | What |
|---|---|
| `bench_dict.velo` | int keys: every contender below, and the memory rows |
| `bench_enum.velo` | the same contenders over a 20-member enum, 16 members stored |
| `bench_str.velo` | `bench_dict.velo`'s contenders (no memory rows) over str keys: the rand set's int keys spelled `"key-<k>"`, each task holding its own copies |
| `bench_gc.velo` | readers timing every read while churn tasks rewrite the dict, RSS sampled every 5 ms |
| `bench_txn.velo` | `with d.transaction():` blocks: the hot-key shape against both owner controls, and the fairness and long-body shapes (gitea #68 S3) |
| `bench_smallbank.velo` | SmallBank (the OLTP-Bench mix) in transaction blocks on one `shared Dict`, with exact invariant checks (gitea #68) |
| `bench_common.velo` | arguments, key sets, the latency histogram, the RSS readers |
| `run.sh` / `report.py` | the runner and the tables |

Contenders, all on the same op sequence (`plan` in `bench_dict.velo`):

| Contender | Shape |
|---|---|
| `shared` | W = S tasks, one per scheduler, on one `shared Dict[int, int]` |
| `served` | W tasks on one `served Dict[int, int]` (gitea #1189, `docs/owner-dict-design.md`): the runtime's owner task, one request and reply per op; int keys (`bench_dict.velo`) only |
| `owner` | W tasks `ask`ing an owner task that holds a `Dict[int, int]` behind a `Chan[int, int]`: one round trip per op (S1's acceptance control) |
| `batch` | the same owner, 64 ops per request, a `List[int]` each way (the spikes' batching `L`) |
| `floor` | one task, a local `Dict[int, int]` |
| `floor_shared` | one task, a `shared Dict[int, int]`, no spawn |

Key sets: `seq` (keys 0..n-1, visited in random order), `rand` (scrambled
keys spread over 51 bits, random order), `dense` (keys 0..n-1 visited in
order, the list-like pattern), `enum` (16 stored members, 4 never stored),
`str` (the rand set as strings, `bench_str.velo`; a key is a 5-20 byte
string hashed on every op, and a store copies it into the collection).

Mixes are the read percentage. A read is `d[k]` (half of them), a present
`k in d` and an absent one; a write cycles `d[k] = v` and `d[k] += 1` on the
shared keys, then `del d[k]` and its re-insert on 64 keys the task owns
(enum: replace and `+= 1` only). Every op loop is a `coop for`, so a task
yields every 1024 ops (`VELO_CONFIG_COOP_TICKS`).

## The rows

- **TPUT**: ops over the wall time of the phase (spawn to the last
  result), in the report as Mops/s, best of the trials and the spread.
  `active` counts the schedulers whose slice time (from `VELO_SCHEDSTATS`)
  reached a tenth of the busiest one's: every scheduler shown doing work.
- **LAT**: a second, timed phase brackets every op with a `monotonic_ns()`
  pair (its own cost is the `CLOCK` row) into a histogram per op kind; p50
  and p99. Native reads at 1000 keys cost less than the clock pair, so
  their LAT rows read as the clock's resolution.
- **MEM**: one task builds n keys into a Dict, shared Dict, Set or
  shared Set in a `coop` loop, deletes them, then parks 50 ms; RSS
  (`/proc/self/statm`) after each step and the peak (`VmHWM`), bytes per key
  of the build against the plain collection. Two sizes, 1e6 and 20000
  keys, all four drained. Without /proc (macOS) the RSS columns read `-`.
- **GC** (`bench_gc.velo`): five phases, readers alone, readers + churn
  (replace or del + re-insert), readers alone, churn again, readers alone.
  Per phase: read throughput, read p50/p99, the p99 of a 1024-read block
  (holding the reader's yields and any reclaim its scheduler runs there),
  and RSS at the phase's end. Every task reads the phase off the clock;
  the churners spin on it through phases 0, 2 and 4, so the readers-alone
  phases are alike and compare with each other.
  `yield 0` runs the readers' and churners' loops without a `coop` yield.
  Their schedulers still report quiescent states from inside those loops: a
  churner once per batch of retires (#1049), a reader once per 64 reads
  (#1053), so the churn's limbo is reclaimed while the loops run.

- **TXN** (`bench_txn.velo`, part `txn`): W = S tasks running blocks.
  `hot`: every block reads 8 of 16 hot keys and increments the other 8 (the
  spikes' hot-key 8r8w), against the owner task running each block on its
  `Dict` (one round trip per block) and the batching owner (64 blocks per
  request). `fair`: one task's blocks read 64 keys and write one, among W-1
  tasks running one-read-one-write blocks (the commit gate's fairness);
  `long`: the same with 10^4 reads per wide block (the design's §4.5 row).
  Blocks per second for the whole phase, and the wide task's own time per
  block. Every run checks its counters and exits 1 when a write was lost
  (the hot counters, and the narrow ones under `fair` / `long`; the wide
  task's own count has one writer and only shows it ran).
  What these rows cannot show: how often a body re-ran, how long the gate
  was held, and the limbo peak are not visible to a velo program.

- **SMB** (`bench_smallbank.velo`, part `smallbank`): the `docs/smallbank-dream.md`
  "today" program as a row. T = S terminals run the OLTP-Bench mix (15% each
  of Balance, DepositChecking, TransactSavings, Amalgamate and WriteCheck,
  25% SendPayment) on one `shared Dict[int, int]` with 1000 customers, 90% of the
  picks on the first 10; three keys per customer (savings, checking and a
  ledger of the net money its transactions moved), so every transaction
  commits balances and ledger together. Per type: committed and rolled-back
  transactions over the phase's wall time (k transactions/s), at T = 1, 8, 16.
  The program checks, exactly, at the end (exit 1 on a violation): money
  conservation (the starting total plus the terminals' deposits, savings
  changes and checks written is the final total, and the ledgers sum to the
  same), WriteCheck's rule (inside its block the balances after the write are
  the sum it read minus the debit), and Balance's snapshot (savings + checking is `2 * START` + the
  ledger, the three read in one block). The checks are per customer plus
  totals: a transfer split over two blocks is not caught. DepositChecking
  never rolls back here (its amounts are positive). The `gate` profile runs it small at
  T = 1, 4 and gates on the exit status; `tools/tsan_cores.sh` runs it at 8
  cores under ThreadSanitizer, VM and native. A body's re-runs are not
  visible to a velo program, so there is no re-run column.

What the GC rows can and cannot show: the limbo depth is not visible to a
velo program, so RSS stands in for it. The per-scheduler GC task (#1017,
`velo/collections/ptrie_gc.h`) is not queued by the runtime yet (#1029 (c));
what reclaims today is the scheduler's slice-boundary reclaim and a writer
past `VELO_QSBR_PENDING_HIGH`, which is a compile-time constant, so the
backpressure has no off switch to measure.
