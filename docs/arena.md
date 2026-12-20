<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Per-scheduler scratch arena

`velo_arena_t` (`include/velo/arena.h`, `src/velo/core/arena.c`) is a bump
allocator: a chain of `malloc`'d chunks handed out by advancing a cursor. It is
the share-nothing companion to the scheduler — each scheduler owns one, so the
allocation hot path needs **no locking**. This is backlog #1: the primitive,
the per-scheduler seam, and the `mark`/`rewind` `run_fn`-scratch API, with a
[consumer reference](#consumer-reference). The scheduler's own scratch arena has
no production consumer by design; the production consumers are TASK-OWNED
arenas (see [Production consumers](#production-consumers-task-owned-arenas)).

## Lifetime contract (load-bearing)

- **Single owner.** Only the owning scheduler's thread may allocate from its
  arena. Never share an arena across threads.
- **No escape.** Memory the arena returns is valid only until the next
  `velo_arena_reset`, which the engine runs at the per-slice quiescent boundary
  (`scheduler.c`, right after the scheduler reports QSBR-quiescent — the point
  where no task `run_fn` is on the stack). So an allocation is valid only
  *within the current task slice*: **never hold an arena pointer across a yield
  or return to the scheduler** — the same discipline QSBR readers follow. Copy
  anything that must outlive the slice into `malloc`/mailbox storage.

Because allocations never escape the slice or the thread, no deferred
reclamation is needed: `reset` simply **rewinds the cursors and keeps the
chunks**, so a warmed arena does zero `malloc`/`free` in steady state (the whole
point). `velo_arena_fini` frees the chunks when the scheduler is destroyed. This
is why the arena uses **no QSBR** — unlike the ptrie, nothing can be reading an
arena allocation at the reset boundary.

## API

| Function | Purpose |
|---|---|
| `velo_arena_init(a, chunk_size)` | In-place init; no allocation (first chunk is lazy). `chunk_size` 0 ⇒ `VELO_CONFIG_ARENA_CHUNK_SIZE` (64 KiB). |
| `velo_arena_alloc(a, size)` | Checked bump fast path (inline); grows the chain as needed. Aligns to `max_align_t`. |
| `velo_arena_reserve(a, n)` + `velo_arena_alloc_checkless(a, size)` | Reserve `n` contiguous bytes once, then bump with **no** per-allocation check or rounding — the backlog's checkless fast path. Reserve the cumulative total; checkless allocs whose sizes sum to it compose exactly. |
| `velo_arena_mark(a)` + `velo_arena_rewind(a, mark)` | Open a **scratch scope inside one `run_fn`**: `mark` captures the cursor, `rewind` discards everything allocated since (keeping chunks) while allocations *before* the mark survive. Marks nest (rewind in reverse order). |
| `velo_arena_grow_last(a, p, old, new)` | Grow an allocation with no copy left behind, or return NULL so the caller copies. See [Growing an allocation](#growing-an-allocation). |
| `velo_arena_alloc_sensitive(a, size, align)` | An allocation the arena zeroes before it reuses or frees it. See [Sensitive spans](#sensitive-spans). |
| `velo_arena_tail_open`, `_take`, `_at`, `_close` | The arena's one tail: unused bytes at the end of an allocation, handed out in order. See [The open tail](#the-open-tail). |
| `velo_arena_reset(a)` | Rewind to empty, keeping chunks (no `malloc`/`free`). |
| `velo_arena_fini(a)` | Free all chunks. |
| `velo_arena_used(a)` / `velo_arena_capacity(a)` | Stats (bytes handed out / high-water capacity). |

Growth: when the current chunk can't satisfy a request, the allocator advances
to an already-allocated next chunk (reused across resets) or `malloc`s a new
chunk sized `max(chunk_size, request)` and links it at the tail — so an
allocation larger than `chunk_size` gets its own fitting chunk.

## The open tail

`s = s + piece` cannot grow in place with `velo_arena_grow_last`: the new string
needs a new header, which lands after the bytes and stops them being last, and
the realloc shape frees bytes an older string may still hold. Instead an append
leaves slack at the end of its buffer and opens it as the arena's tail
(`velo_cgstr_append`, gitea #418; the VM's pool keeps its own, in
`velo_lang_string_append`).

Soundness needs no knowledge of who holds what. A string is its `len` bytes. An
append writes only past the end of its left operand, and only when that operand
ends exactly at the tail; the tail then moves on, so one string at most can
extend a buffer, and every older string, alias or slice keeps its bytes. The
second of two appends onto one value misses and copies. A first append copies
exactly and an append that finds the tail full doubles, so a string whose tail
is stolen every time (two strings appended in turn) costs what a plain concat
costs.

What an append does change is the byte past an older string's end, so that byte
is not a terminator. Everything reads a string by its length; the few C readers
go through `velo_cgstr_cstr` (or `velo_lang_string_cstr`), which copies when the
byte is not NUL, so a loop handing an old value to C mints a copy per call. When
the string is the newest one its terminator is still there, and handing it to C
closes the tail: C may keep the pointer. A spawn closes the tail first: a str crosses by pointer, and
that one byte is the only thing a reader on another thread could race with.

A rewind or reset over the buffer closes the tail. A rewind short of it keeps
the tail, so a scope rewinding inside an append loop does not cost a copy.

## Growing an allocation

`velo_arena_grow_last` is how a native list body doubles without leaving its
old body in the arena (gitea #502). It has two shapes:

- **Last in its chunk, with room.** The cursor advances; the pointer does not
  change. This covers a body below `chunk_size` while nothing has been
  allocated after it.
- **Sole occupant of an exact-fit chunk.** The chunk's payload is `realloc`'d.
  This covers a body past `chunk_size`, which normally has a chunk of its own
  whatever was allocated since: an allocation of at least `chunk_size` gets an
  exact-fit chunk with no spare bytes for a later small allocation to land in.
  (A larger chunk reused after a rewind can host it with others behind it; that
  case copies.)
  On glibc a large block moves by `mremap`, so the peak carries no transient
  copy either.

The second shape is what pays. A list past `chunk_size` fills its exact-fit
chunk, so room behind it never exists, and growing only the newest allocation
saves almost nothing:

| peak RSS, native | copy always | last allocation only | `velo_arena_grow_last` |
|---|--:|--:|--:|
| one 1M list | 18.0 MB | 17.8 MB | 9.9 MB |
| `l8`: eight 1M lists | 129.9 MB | 129.4 MB | 64.6 MB |
| two 1M lists appended in turn | 33.9 MB | 33.3 MB | 17.8 MB |
| 400k `str(i)` in a list | 21.3 MB | 21.6 MB | 17.0 MB |

**Rules.**

- The move frees the old block, so a caller may use it only where nothing keeps
  a pointer into the allocation across the call, and only for an allocation at
  the default alignment. A list qualifies: emitted readers go through
  `->velo__items` afresh, and the renderer, the one reader that holds a body
  across user code, re-reads it per element.
- An exact-fit chunk's payload is a block of its own and a mark is an offset
  into the chunk, so a move never invalidates a mark, chain link or
  `arena->current`. An ordinary chunk is one block, header and payload: a
  sub-VM (one per VM `__hash__`/`__eq__` call) and a region (one per crossing)
  each make one, and a second `malloc` there is paid on every call. So a body
  that fills an ordinary chunk copies once into its exact-fit chunk, abandoning
  at most that one chunk.
- The growth is an allocation like any other. With a mark taken after the
  allocation, a rewind can discard the grown bytes and poison them under ASan,
  as it would discard a grown copy. That is why a loop that may grow a container
  minted outside it never rewinds (docs/scoped-pools-design.md §3.3).
- A list body below `chunk_size` with allocations behind it (a `List[str]`
  minting its strings) still copies, abandoning at most about one chunk per
  list. A keyed body (`Set`, `Dict`) does not use this: it grows parallel
  columns, so none of them is last.

## Sensitive spans

`velo_arena_alloc_sensitive` hands out bytes the arena must not give back
unwiped: a secret key's (`sodium`, docs/sodium-design.md section 4,
DEC-SODIUM-5). It records the span in the chunk that holds it (the current
chunk, or the chunk behind it), and every path that reclaims
bytes zeroes the spans in them with `velo_secure_zero` (a store the compiler
cannot drop) before anything else happens to them:

- a reset or a rewind, through `chunk_retreat`, the one place a cursor moves
  back: a span past the new cursor is wiped and dropped, a span across it
  (grown after the mark) loses only its tail, and nothing before the cursor
  is touched, so a span the arena keeps stays whole;
- `velo_arena_fini`, before the chunk is freed;
- `velo_arena_grow_last`: an extension in place grows the span with its
  allocation, and a move copies, wipes the old block and frees it (a
  `realloc` would free it unwiped).

The list hangs off the chunk, not the arena, so `velo_arena_adopt` carries a
region's spans with its chunks, and a chunk past the current one is empty and
holds none. An arena nobody marks pays one NULL test per retreat. The rule
is the arena's own: only bytes it reclaims are zeroed, so a value that a
rewind would wrongly reclaim (an escape bug) now reads zeros instead of its
stale bytes, which no sound program can observe. The VM's twin is a marked
`Array` (`velo_lang_array_new_sensitive`), zeroed when its pool frees it. A
task that gives up waiting at a bounded shutdown leaks its arena on
purpose; that memory is not wiped.

## Reaching it

`velo_scheduler_arena()` (`include/velo/scheduler.h`) returns the calling
thread's scheduler's scratch arena — the lock-free seam consumers use
(`velo_scheduler_self()->scratch`). Must be called from
a scheduler thread (a `run_fn` always is).

## `run_fn` scratch scopes (mark / rewind)

The scheduler resets the whole arena once per slice — but a single arena is
shared by *every* task the scheduler runs in that slice, so a task can't safely
`reset` it itself (that would wipe a sibling's allocations). `velo_arena_mark` /
`velo_arena_rewind` give each `run_fn` a private, nesting **stack-discipline
scratch scope** on top of the shared arena:

```c
velo_arena_t *a = velo_scheduler_arena();
velo_arena_mark_t mark = velo_arena_mark(a);   /* save the cursor       */
int *scratch = velo_arena_alloc(a, n * sizeof(int)); /* run-time-sized   */
/* ... use scratch; copy any RESULT into task state ... */
velo_arena_rewind(a, mark);                     /* release the scratch   */
```

`rewind` keeps the chunks (no `malloc`/`free`), discards everything past the
mark, and leaves anything allocated *before* the mark intact — so a `run_fn` can
take dynamically-sized working memory without a fixed cap and clean up after
itself, regardless of the slice-level reset. Same no-escape rule: never let a
mark or an arena pointer straddle a yield / return to the scheduler.

## Consumer reference

The canonical, compiled, sanitiser-clean worked example is
[`tests/integration/test_arena_consumer_reference.c`](../tests/integration/test_arena_consumer_reference.c)
— a task that computes the median of a run-time-sized batch using a sorted
copy as `mark`/`rewind` scratch, copying the result into task state before
rewinding. It is the pattern the future consumers below should copy.

A second, more realistic use is in the futures/dataflow demo
[`tests/integration/test_toy_compiler.c`](../tests/integration/test_toy_compiler.c)
— the semantic-analysis seed for the #13 domain language. Each per-node
analyzer task, at its **terminal reduction** (a single `run_fn` entry, after all
its dependency `await`s have completed), gathers the operands it accumulated
into a run-time-sized scratch vector and folds over it, bracketed by
`mark`/`rewind`. Note the split it illustrates: the dependency types accumulate
across the `await` yields, so they live in **persistent task state** (arena
memory must not straddle a yield); only the single-entry fold uses arena
scratch. That is the rule of thumb for adopting the arena — scratch goes in the
arena, anything that survives a yield does not.

## Benchmark (before / after)

`tests/bench/bench_arena.c` sweeps the allocation profiles the arena would back
— the sizes of the runtime's current `malloc` hot-path records — and contrasts
three strategies for a tight loop of fixed-size records: `malloc`+`free` per
record (**before**), `velo_arena_alloc` (the checked **after**), and
`reserve`-once + `velo_arena_alloc_checkless` (the checkless fast path). It
reports nanoseconds per allocation. A tiny invocation runs under CTest
(`bench_arena_smoke`); run it by hand for real numbers:

```sh
./build/tests/bench/bench_arena 200000 50
```

Indicative run (200000 records × 50 rounds, x86-64 Linux, `-O2`; numbers are
machine-dependent — treat the *ratios*, not the absolutes, as the result):

| profile (record size) | `malloc`+`free` (before) | `velo_arena_alloc` (after) | `reserve`+`checkless` |
|---|--:|--:|--:|
| small (16 B)        | 19.9 ns | 14.6 ns | 10.0 ns |
| lisp-value (64 B)   | 19.5 ns | 15.8 ns | 14.3 ns |
| ptrie-node (48 B)   | 20.8 ns | 17.2 ns | 12.2 ns |
| task-header (136 B) | 23.3 ns | 18.7 ns | 19.2 ns |
| msg-envelope (152 B)| 22.2 ns | 19.2 ns | 20.0 ns |

Reading it: the arena wins most for **small** records — a bump (and especially a
checkless bump, which skips the per-alloc capacity check) is a handful of
instructions where `malloc`/`free` pays allocator bookkeeping every record. The
edge narrows as records grow (136 B / 152 B), where touching the memory
dominates and the allocator overhead is amortised — so the arena pays off
exactly on the small, high-churn, slice-scoped records it is meant for, which is
why the future consumers below are the small-record paths. (This measures the
allocator in isolation; the arena also wins on `free`-side work and
fragmentation that this micro-benchmark does not capture, since `reset` retires
a whole slice's worth at once.)

## Production consumers: task-owned arenas

Two kinds of arena matter here (an `@export` call adds a third, below), and the contract above is about the first:

- **The per-scheduler scratch arena** (`velo_scheduler_arena()`), reset once
  per slice by the engine. It still has no production consumer, by design: the
  runtime's high-churn allocations (message envelopes, ptrie nodes, the lisp
  value heap, task headers, compiled regex) all outlive a slice, and the
  within-`run_fn` paths that would fit (JSON parse stacks, shell tokenising)
  already avoid `malloc` via embedded fixed buffers.
- **A TASK-OWNED arena**: a `velo_arena_t` embedded in one task's own state and
  `velo_arena_init`/`velo_arena_fini`'d with it. The slice-boundary reset never
  touches it, so its allocations live until the task ends (or until the task
  itself rewinds). The `domain.velo` backends are its production consumers:
  the VM's frame-locals arena (`vm.c`, `locals_arena`) and every emitted
  native task's `velo__arena` (the strings, lists and dicts of
  `velo/lang/cgobj.h` are allocated out of it). An `@export` library call
  has a third, caller-supplied arena (`velo_export_arena_t`) for the
  structures it hands back to its host.

**The mark rule for a task-owned arena (amended, gitea #228).** On the
scratch arena a mark must never straddle a yield. On a task-owned arena it
MAY straddle a park, because a park returns from the task's `run_fn` with the
arena untouched, *provided no other allocator can reach that arena while the
task is parked* (the proviso is the caller's to prove; `arena.h` states it). The one
known party that can break it is a generator's consumer, which mints into the
arena the generator's step threads while the generator is suspended at a
`yield` - so a scope containing a `yield` is never marked across it.

**What uses it.** `domain.velo` brackets a loop iteration, and a generator
instance, with `velo_arena_mark` / `velo_arena_rewind` when the compiler proves
nothing minted inside survives it (docs/scoped-pools-design.md; the user-level
rules are in docs/lang/README.md, "When memory is reclaimed"). The C backend
emits the mark and rewind in the generated code (`velo__amarkN`, or a
persisted `velo__scopeN_amark` task field across a park); the VM rewinds at the same
edges (`VELO_OP_SCOPE_MARK` / `_REWIND`) with count marks over its malloc'd
value pools, not the arena. Peak RSS of a 2-million-iteration string-building loop fell from
455 MB to 1.7 MB natively.

**ASan poisoning.** Under AddressSanitizer `velo_arena_rewind` and
`velo_arena_reset` POISON the range they give back (through one
`chunk_retreat`), and every allocation path (`velo_arena_alloc`,
`velo_arena_alloc_aligned`, the checkless path) UNPOISONS what it hands out
(`VELO_ARENA_POISON` / `VELO_ARENA_UNPOISON`, `velo/arena.h`). A read through a
pointer into reclaimed arena memory is therefore a reported use-after-poison,
not a silent read of still-mapped bytes - which is what gives the escape
predicate's ASan corpus teeth on the native side. A pin of that needs the
stale read inside a `noinline` function (GCC at `-O0` can otherwise drop the
check on an inline read that follows a store to the same address).

The other targets that will churn run-time-sized, `run_fn`-local scratch - the
**#13 compiler passes**, **#4 dataflow nodes** and **#3's per-worker queue
payloads** - should adopt the scratch arena via the `mark`/`rewind` pattern
above; the #13/#4 seed, `test_toy_compiler.c`, already wires the pattern in
(see [above](#consumer-reference)).

Deferred follow-ons (still future): compressed 32-bit intra-arena pointers for
ptrie node refs; per-allocation finalizer callbacks; a two-bank `frame_swap`
copy-forward; and size-classed pools.
