<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Task storage spec (design note)

> Status: **P1 (mechanism + arena) and P1b (growable typed stacks):
> implemented.** A task declares storage in `VELO_TASK_INFO` (`.storage`); the
> runtime provisions a side block on first dispatch, reaches it via a single
> header pointer, caches it in a thread-local at dispatch, and frees it at
> teardown. P1 provisions a **task-lifetime arena** (`velo_task_arena_self()`);
> P1b adds declared **growable typed stacks** (`.storage.stacks` +
> `VELO_TASK_STORE_*`), which grow from the task arena past their declared depth
> instead of erroring. P2 converts the first real consumer — the streaming JSON parser
> (`src/velo/lib/json.c`) declares its `state`/`data` coroutine stacks in the
> spec and grows them from the task arena, dropping its fixed nesting-depth cap.
> References/tests: `tests/integration/test_task_storage.c` (arena),
> `tests/integration/test_task_stacks.c` (stacks), and
> `tests/unit/test_json_parser.c` (deep-nesting growth past
> `VELO_CONFIG_JSON_MAX_DEPTH`). **The arc ends here: the mailbox fold (P3) was
> considered and deliberately declined** (the mailbox is eager + cross-task, a
> poor fit for the lazy single-owner storage block — see "Mailbox fold (P3)"
> below). The messaging tier stays. See [`docs/arena.md`](arena.md) for the
> arena primitive this builds on.

## Problem

Two limits collide:

1. **The scheduler arena is slice-scoped.** `velo_scheduler_arena()` resets every
   slice and is shared across the tasks in that slice, so it can only hold
   scratch that never crosses a yield — and Velo's whole stackless model is about
   state that *does* cross yields. So it has no production consumer (by design;
   see `docs/arena.md`).
2. **Storage today is inherited through header tiers.** A light task is
   `velo_task_header_t` (~136 B); a task that needs a mailbox embeds
   `velo_messaging_task_header_t` (~168 B). Each new per-task capability (a
   persistent arena, growable stacks, …) would be another tier and another fixed
   cost baked into the header — and the fixed embedded stacks (e.g. the JSON
   parser's `state_*`/`data_*` arrays) carry hard depth caps that overflow into
   `VELO_TASK_SET_ERROR`.

What's actually wanted is a **task-lifetime** arena (persists across yields, the
complement to the slice arena) and **growable** stacks, provisioned *à la carte*
without making every task header pay for capabilities it doesn't use.

## Idea

A task already self-describes through `VELO_TASK_INFO` — a `static const`
`velo_task_info_t` per `run_fn`, append-only, already carrying `.flags`,
`.spawns`, `.deps`, `.io`, … (see `include/velo/types.h`). Add an **object
storage spec** to it: the task *declares* the stacks and arena it needs; the
runtime *provisions* them, finds them again deterministically from the spec, and
exposes them to the running `run_fn` through a thread-local for fast access.

```c
VELO_TASK_INFO(0, 1, 0, "json", "Streaming JSON parser",
    .storage = {
        .arena_chunk_size = 4096,                 /* 0 ⇒ no arena */
        .stacks = json_stacks, .stack_count = 2,  /* static const array */
    });
```

This is **composition over inheritance**: capabilities are data in the spec, not
links in a tier chain. (Folding the messaging tier in too was considered and
declined — see "Mailbox fold (P3)"; the mailbox keeps its tier.)

## Model

### 1. The spec (append-only fields on `velo_task_info_t`)

```c
typedef struct {
    const char *name;     /* stack prefix, for the bound macros + debugging */
    uint16_t element_size;/* bytes per slot */
    uint16_t depth;       /* initial slot count (grows if growable) */
    bool growable;        /* overflow grows (via the arena) vs. errors */
} velo_task_stack_spec_t;

typedef struct {
    uint32_t arena_chunk_size;            /* 0 ⇒ no arena */
    const velo_task_stack_spec_t *stacks; /* static const array, or NULL */
    uint8_t stack_count;
    /* (a mailbox_capacity field was considered for the declined P3 fold) */
} velo_task_storage_t;
```

`velo_task_info_t` gains one inlined `velo_task_storage_t storage;` field
(append-only; the variable-length stack array is referenced by pointer+count,
per the existing record convention). The spec is `static const` → **zero
per-instance cost** for the description itself.

### 2. The provisioned block (one runtime allocation per task)

At provisioning the runtime computes a deterministic layout from the spec and
makes **one** allocation: a small fixed head (the `velo_arena_t` control struct
if requested, plus a `{base, top, max}` triplet per stack) followed by the stack
buffers (`Σ depth·element_size`). Offsets are a pure function of the spec, so the
block is fully described by it (which is also exactly what #20 serialization
needs — the spec *is* the layout descriptor). The arena's chunks are separate
mallocs the arena grows on demand; growable stacks grow by allocating a larger
buffer from that arena and re-pointing the triplet.

### 3. Reaching it

The running task reaches its own storage through a thread-local set at dispatch
(below), but the runtime must still find the block from the header — to set that
thread-local at dispatch, and to free the block at teardown. **Decided: a single
`void *storage` pointer on the base header** — 8 B, the only growth
(`VELO_LIMIT_TASK_HEADER_STRUCT_BYTES` rises 136 → 144), holding *all* optional
storage rather than a tier per capability. The considered-and-rejected
alternative was an id-indexed `g_task_storage[task_id]` side table: it grows the
header by zero, but adds an indirection on every
access, a `MAX_TASKS`-sized global array, and a registration dependency (an
unregistered task would have nowhere to hang its storage) — not worth it to save
one pointer.

### 4. Thread-local fast access (the dispatch contract)

The scheduler invokes tasks at one site (`scheduler.c`, `task->run_fn(task)`).
Bracket it:

```c
velo_task_storage_block_t *prev = tl_velo_task_storage; /* save (re-entrancy) */
tl_velo_task_storage = <reach>(task);                   /* NULL if none       */
velo_task_status_t status = task->run_fn(task);
tl_velo_task_storage = prev;                             /* restore            */
```

- The `run_fn` (and the stack macros) read `tl_velo_task_storage` **once** into a
  local at entry — same cost as today's `task` pointer, so no per-push TLS hit.
- **Save/restore, not just clear**, because a `run_fn` can be entered nested:
  `velo_task_request_info` probes a `run_fn` with a *light* header and **no**
  provisioned storage. The probe path sets the thread-local to NULL; the
  `VELO_TASK_INFO`/ENTRY dispatch returns for `INFO` *before* the body touches
  storage (this extends the existing "don't deref the concrete task before the
  ENTRY dispatch" rule to "don't touch tl-storage before dispatch either").
- Per-thread + run-to-yield + work-stealing-rebinds-before-run ⇒ the block is
  single-owner-at-a-time; no new concurrency hazard.

Accessors:

```c
velo_arena_t *velo_task_arena_self(void);   /* tl block's arena, or NULL */
/* typed growable stack ops bind a spec'd stack by its prefix name: */
VELO_TASK_STORE_PUSH(prefix, type, val);    /* casts via element_size    */
VELO_TASK_STORE_POP(prefix, type); ...
```

### 5. Lifecycle

Runtime-managed, like the mailbox tier today (not hand-`fini`'d by the task):

- **Provision** lazily on the `INIT → first run` transition — the scheduler
  queries `velo_task_request_info(task)`, provisions the block, records it
  (header pointer / id table), then dispatches. (Alternative: eagerly at
  `velo_task_register`/`create`; lazy keeps it in the one place that already owns
  dispatch and the thread-local.)
- **Free** at task destroy / `terminate` — release the block and the arena's
  chunks. This is the runtime half of the termination-cleanup invariant (the
  runtime owns what it provisioned), symmetric with how the messaging mailbox is
  freed today.

## Arena + stacks first (the first cut)

Greenfield — no shipped consumer to migrate — so it's the safe place to validate
the whole mechanism end to end:

- `.storage.arena_chunk_size` provisions a **task-lifetime arena**; reach it with
  `velo_task_arena_self()`. Combined with the shipped `velo_arena_mark`/`_rewind`
  this gives the two-tier model: allocate persistent task state once (it survives
  yields because the arena is the *task's*), and bracket per-`run_fn` scratch with
  mark/rewind.
- `.storage.stacks` provisions typed coroutine stacks. With `growable = true`,
  overflow grows the buffer from the arena instead of `VELO_TASK_SET_ERROR` —
  lifting fixed depth caps (the JSON parser's nesting limit is the obvious first
  beneficiary).

**First consumer:** the JSON parser — replace its embedded fixed `state_*`/
`data_*` arrays with spec'd growable stacks, removing the depth cap. A reference
task (à la `test_arena_consumer_reference.c`) demonstrates the bare pattern.

## Exception frame: folded out of the header

The exception frame (`velo_task_error_t`, ~96 B — mostly a 64-byte message
buffer, plus a typed-exception `{payload, tag}`) used to be embedded in every
task header. It is **single-owner +
run-scoped** (written by a running task via `VELO_RAISE_EXCEPTION` /
`VELO_TASK_SET_ERROR`, read right after by the scheduler's FAILURE logging on
the same thread), so it folds out of the header cleanly — halving it (**144 →
64 B base**, 176 → 96 messaging):

- A raise writes the **active frame**, `velo_task_exception_frame()` — the
  running task's retained frame if it declared one, else a **per-thread
  fallback** (also covers a directly-driven task with no scheduler dispatch, so
  a raise always lands somewhere). The scheduler points the active frame at the
  task's frame per dispatch and restores it after (so the FAILURE log still sees
  it); `VELO_RAISE_EXCEPTION`'s `task_hdr` argument is now vestigial.
- Reads go through `velo_task_exception(task)` (retained ?: active) —
  `velo_task_get_error_msg` and the scheduler use it.
- **Opt-in retention:** declare `.storage.exception` to get a frame in the
  storage block that survives the run (post-mortem inspectable — e.g. a
  supervisor reading why a child died). Unlike the mailbox, this is lazy-safe:
  the exception is only needed *during/after* a run, not before first dispatch.
  No current task opts in (every reader is immediate, so the fallback suffices);
  `tests/integration/test_task_storage.c` exercises the opt-in path.

## Mailbox fold (P3): considered and DECLINED

Folding the mailbox into the storage spec (`.storage.mailbox_capacity`, with
`velo_task_mailbox_of` resolving via the block instead of the tier) to retire the
messaging tier was the proposed P3. **After implementing P1/P1b/P2 it was
deliberately declined** — the mailbox does not fit the storage model:

- **The mailbox is eager + cross-task; the storage block is lazy + single-owner.**
  A storage block is provisioned on the task's *first dispatch*
  (`velo_task_storage_ensure`), but `velo_task_send` reaches a target's mailbox
  via `velo_task_mailbox_of(target)` and **rejects the send if it is NULL**
  (`task_pipeline.c`). So a send to a freshly-created task that has not run yet —
  the normal spawn-then-send flow of the nursery/supervisor/shell — would fail.
  The mailbox must exist *before* first run; the arena/stacks need not.
- Making the mailbox eager means provisioning the block at `velo_task_register`
  by probing the `run_fn` for its spec — but the probe runs the `run_fn` in INFO
  state, and **most messaging consumers are hand-written `run_fn`s with no
  ENTRY/INFO guard** (ptrie_writer, lisp_session, regex, json), so probing them
  corrupts memory. Each would first need an INFO guard, or an explicit non-probe
  init that abandons the "automatic from `VELO_TASK_INFO`" model.

Either path touches every messaging consumer + the mailbox-consumer contract +
their tests — the most load-bearing seam in the runtime — to buy a cosmetic "one
uniform header". The **messaging tier is the right tool for an eager, cross-task
mailbox**; the storage spec is the right tool for lazy, single-owner per-task
memory. They are kept separate by design. The arc ends at P2.

## Tradeoffs and open questions

1. **Reach mechanism — DECIDED: header pointer** (+8 B base, simple, robust; see
   §3). The id-side-table alternative was rejected.
2. **Growable-stack pointer stability:** a grow re-points `base/top/max`, so a
   raw pointer *into* a growable stack must not be held across a push (same rule
   as a re-allocating vector). Audit `PEEK_PTR` users (the JSON parser) before
   making its stacks growable.
3. **Lost compile-time stack typing:** the buffer becomes a sized byte region;
   the typed `VELO_TASK_STORE_*` macros restore type at the call site, with a
   debug `assert` that the caller's `sizeof(type)` matches the declared
   `element_size` (a release build trusts the caller).
4. **Provisioning timing:** lazy-at-first-dispatch (recommended) vs. eager at
   register/create.
5. **Mailbox vs. the messaging tier — RESOLVED: keep the tier.** The mailbox
   fold was declined (see "Mailbox fold (P3)"); the messaging tier and the
   storage spec coexist permanently, each the right tool for its lifetime
   (eager/cross-task vs. lazy/single-owner).

## Non-goals

- Not replacing the scheduler arena — it stays for genuinely within-slice,
  cross-task shared scratch.
- Not changing the cooperative scheduling or work-stealing model.
- No cross-task sharing of a task's arena/stacks (single-owner stays invariant).

## Phasing

- **P1 — mechanism + arena:** ✅ **done.** `.storage` spec field; provisioning
  (folded into `VELO_TASK_ENTRY_*` via `velo_task_storage_ensure`, INFO-probe
  safe) + reach (header `void *storage`, 136→144) + tl-cache dispatch bracket;
  `velo_task_arena_self()`; freed by the runtime on the terminal path /
  `velo_task_destroy`. Reference + tests: `tests/integration/test_task_storage.c`.
  Mailbox untouched.
- **P1b — typed growable stacks:** ✅ **done.** `.storage.stacks` spec
  (`velo_task_stack_spec_t`); the block carries `velo_task_stack_t` descriptors +
  inline initial buffers; `VELO_TASK_STORE_PUSH/POP/PEEK/IS_EMPTY/SIZE` (typed,
  value-based — no raw `PEEK_PTR`, sidestepping the grow pointer-stability
  hazard). On overflow `velo_task_stack_grow` doubles the buffer from the task
  arena and re-points base/top/max (no fixed cap). Reference/test:
  `tests/integration/test_task_stacks.c`.
- **P2 — convert the JSON parser:** ✅ **done.** Its `state_*`/`data_*` embedded
  triplet fields are gone; `json.c` declares both stacks in `VELO_TASK_INFO`
  (`VELO_TASK_STORE_*`, self-provisioning since it's not an ENTRY task) and they
  grow from the task arena, so nesting past `VELO_CONFIG_JSON_MAX_DEPTH` no longer
  overflows. The one `PEEK_PTR` was a `data` peek held only across `state`
  mutations (audit §7.2 cleared) and is now a value-copy `PEEK`. Public API
  change: callers no longer supply stack buffers (`velo_task_storage_release`
  re-exposed for hand-driven tasks to reclaim the provisioned stacks). Test:
  `tests/unit/test_json_parser.c` deep-nesting case.
- **P3 — mailbox fold:** ❌ **declined.** Considered after P2 and rejected — the
  eager, cross-task mailbox is a poor fit for the lazy single-owner storage block
  (see "Mailbox fold (P3): considered and DECLINED"). The messaging tier stays.

## Touch points (for implementation)

- `include/velo/types.h` — `velo_task_storage_t` / `velo_task_stack_spec_t`; the
  `.storage` field on `velo_task_info_t`; the provisioned-block struct.
- `include/velo/task.h` — `VELO_TASK_INFO` already splices `.storage` (append-only
  designated initializer); `velo_task_arena_self()` + `VELO_TASK_STORE_*` macros;
  the tl-storage declaration.
- `src/velo/core/scheduler.c` — the dispatch bracket (set/restore
  `tl_velo_task_storage`) and lazy provisioning on the `INIT → first run` edge.
- `src/velo/core/task.c` — provision/free of the block; layout-from-spec.
- `include/velo/limits.h` — base header budget bump if the header-pointer reach is
  chosen.
- `docs/arena.md` — cross-link once a real consumer lands.
