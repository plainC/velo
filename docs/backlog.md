<!-- SPDX-License-Identifier: CC-BY-4.0 -->
<!-- Copyright (c) 2026 Jukka-Pekka Iivonen -->
# Backlog — Ideas Salvaged from the Prototype Archive

> **Completed items live in [`backlog-done.md`](backlog-done.md).** This file
> lists only OPEN work, so its length is a real signal. Since the 2026-09-11
> triage every open remainder here is also a gitea issue (noted under its
> header); file a new one when adding a section. An item moves across when
> it is fully done — partially-shipped items (e.g. §47) stay here with what
> remains.

Velo grew out of a series of earlier C prototypes that explored the same
cooperative-runtime ideas. In rough chronological order:

- `../Projects/ideariihi` (June 2020) — the **genesis**: an "idea barn" of
  subprojects (`AI/`, `aiflow/`, `aihio/`, plus unrelated finance/game/NN
  experiments). Its `AI/core/TODO` is the founding vision in one breath — sessions
  started on connect, a Lisp wiring language (`(create-socket in)`,
  `(create-file-log out)`), **IOnodes (socket/file source + sink) joined by
  IOconnections**, an SRMW queue, worker threads. Everything downstream is an
  elaboration of this. Almost all of it is superseded or out of scope; it earns its
  place as the origin, not as a source of un-mined ideas.
- `../old-wondercore`, `../wondercore`, `../old_ctrie` (2020) — the earliest
  *runtime* seeds: a worker/scheduler with a multi-writer/single-reader request
  queue, per-worker payload arenas, an X-macro config table, and named "service"
  actors. Mostly stubs — these are the concepts Velo went on to realise.
- `../async-ai` (2021) — a `genann` neural net wired to an early "threadmill"
  coroutine core.
- `../async-coro` (2021) — the most developed ancestor: a CSP/dataflow coroutine
  **server** with typed IO ports, backpressure, a lock-free fan-in queue, and an
  X-macro OO class system.
- `../older-threadmill` (2021) — an early threadmill with a surprisingly complete
  **Common-Lisp-style interpreter** (cons/car/cdr/eq/intern/packages, per-function
  tests) and a family of region/frame allocators with finalizer callbacks.
- `../old-threadmill` (2021) — a sibling threadmill built around a **versioned
  plugin ABI** (linenoise/lisp/loop/stdio/web plugins, a class registry) and a
  Lisp with a `vector` type and a state-machine reader.
- `../hohto/old` (2022) — a coroutine server whose commands/tasks are
  **dynamically-loaded `.so` plugins** discovered at startup; computed-goto
  coroutines, a fan-in queue, and per-thread trace files.
- `../old-cloud-c` (2022–2023) — the "threadmill" runtime: the direct ancestor of
  Velo's task/mailbox model, organised as composable **features** (coroutine,
  mailbox, exceptions, properties, **poll-based IO multiplexing**, **subtasks
  spawn/join**, **synchros**, ITC), plus an OO type system, generic container
  templates, and http/json/html modules. Most is realised in Velo; a few features
  are not.
- `../old-threadmill2` (2023–2024) — the last threadmill and immediate parent of
  the 2024 trees: tasks as **resources addressed by HTTP-verb "signals"**, with
  offset-addressed CAS-atomic named properties, a runlevel lifecycle, and a
  **graph-to-bytecode** script layer that wires tasks into dataflow pipelines.
- `../cscript` (2024) — a focused tagged-value **type system**: a single
  `tagged_types.h` registry expanded under multiple X-macro contexts to generate
  tag predicates, headers, and sources, with immediate value types (int, enum,
  exception, ref, sentinel) and real per-type tests.
- `../meta-bcode` (2024) — the largest and most complete ancestor: a top-level
  **bytecode-VM toolkit** (scanner, recursive-descent parser, and regex all
  generated from `INSTR(...)` tables) plus `src/cloud_c`, a runtime whose tasks
  are REST-style resources, with a real **plugin** ecosystem (SQLite, OpenSSL,
  linenoise, sockets, a web server), size-classed allocation pools, and a journal.
- `../old/cloudc` (2024) — a sibling tagged-value type system (int/int48/uint48,
  float, char, list, tuple, base_exception) with a tested arena that doubles as a
  coroutine operand/frame stack, inline small-value packing, and a method-object
  "continuation". Heavily overlaps cscript/meta-bcode; enriches existing items.
- `../cloudc/{cloudc,old-cloudc,xxx}` (2024–2025) — the immediate predecessor:
  tagged values, ptrie, streaming JSON, a stop-and-copy GC, a generational bank
  allocator.
- `../Projects/Projects/{III,IV}/metascript`, `../Projects/Projects/Lisp` — three
  generations of a **language that compiles to C**: a `defclass` DSL with statecharts
  (state/event/transition) and interfaces (III), a C-superset transpiler with
  lambda-lifting (IV), and the cleanest demonstration with a flex/bison grammar and
  a working statechart→C codegen that lowers events to tagged-union messages
  (`Lisp`). The compiler ancestor of the planned `domain.velo` — see item 13.
- `../Projects/Projects/OptiPlex/cheerleader` — the fullest *early* (2020) synthesis:
  a code-generated CL-style object system (FSM, GC, **runtime introspection**)
  fused with a **messaging/component** runtime on a **libev** event loop, plus OS
  resources (file/mmap/process/thread/session) as typed objects. The two tracks
  already merged once; see items 11, 12, 13.

The current runtime has already **surpassed** most of what these explored —
incremental GC, real QSBR, a CEK-style continuation machine for Lisp,
linker-enforced layering. This document captures the handful of ideas from the
archive that are *not* yet in Velo and might be worth pursuing, so they survive
once the prototype trees are gone.

Nothing here is urgent. Each item is a candidate to design against Velo's
current layering — not a port. The original prototype code is messy and predates
Velo's conventions; treat it as a sketch of the idea, not a reference
implementation.

## At a glance — importance, size, sequencing

Rough planning numbers, deliberately approximate. **Importance** (1–10) is
strategic value to Velo's direction, not urgency. **Size** is a *very* rough
implementation-effort estimate — net new C plus tests, designed and landed Velo's
way — as a token-of-code proxy: XS ≈ <1k, S ≈ 1–3k, M ≈ 3–8k, L ≈ 8–20k,
XL ≈ 20k+. Treat ±50% as the error bar; these are for ordering, not budgeting.

| # | Item | Imp. | Size | Why that score |
|---|---|---|---|---|
| 16 | Task priorities + cooperative watchdog | 5 | S | **Mostly done** — strict priority bands, per-task `cpu_ns`, and the slice-budget watchdog all shipped. Remaining: auto-quarantine of a repeatedly-overrunning task, a possible future escalation. |
| 17 | Supervision trees | 7 | M | **Done in the language** — the `supervise` stdlib (gitea #74: three strategies, restart types, a sliding intensity window, escalation, trees by composition, a `Control` handle); the C `velo_supervisor` it replaced is deleted. Remaining: the larger vision-level piece (see §17). |
| 3 | SRMW fan-in queue | 6 | M (~5k) | Real missing primitive (many→one); unblocks shared sinks / control queues. One `core` data structure + tests. |
| 8 | Loadable command/task plugins (versioned ABI) | 7 | L (~15k) | **Partial** — the task info-query seam shipped (`VELO_TASK_INFO` + `VELO_TASK_STATUS_INFO` entry case + `velo_task_request_info`, so every task self-describes name/description/own+built versions, zero cost on normal dispatch). Still: the `.so` loader, manifest export, lifecycle hooks, Win/POSIX dlopen shim. |
| 7 | Lisp/value-model additions (vectors, small-strings, packages, enum/exception values) | 6 | M–L (~15k total; pieces are S each) | Supports the language; vectors and inline small-strings are cheap standalone wins. |
| 10 | Bytecode-VM tier (`INSTR` generator) | 5 | L (~20k) | Only once the language grows a compiler; an alternative backend to generate-C. |
| 4 | Dataflow typed-port pipelines + backpressure | 7 | XL (~40k) | Core to `domain.velo` streaming, but a whole subsystem; vision-level. |
| 11 | Resource model (REST verbs + introspection) | 5 | XL (~35k) | Networked/scriptable-Velo vision; big and speculative. |
| 13 | `domain.velo` compiler (metascript architecture) | 8 | XL (~60k+) | **In progress** — lexer→parser→AST + a backend (the canonical bytecode VM `compiler.c`/`vm.c`, §10). Supports typed let/assign/return, lists+`for…in`, calls, `sleep`, `with Domain()`/`spawn`, and now **`if`/`elif`/`else` + `while` + `and`/`or`/`not`** with growable VM stacks — so **`domain.velo` runs Ackermann** (`ack(3,5)` on the VM). Now also a **futures/dataflow slice**: `a = spawn f() inside d` binds the child's result future and `x = await a` parks until it resolves; a **`select:`** over those futures runs the first ready case (with an optional `timeout` arm, on the #15 clock), both on both backends (lowers onto `velo_future_t` / #19; `examples/dataflow.velo` + `examples/select.velo`, parity-locked). And a **static type checker** (`typecheck.c`, a shared pass before both backends → `VELO_ERROR_LANG_TYPE`): typed `let`/params/returns, conditions, operators, and call args over int/float/bool/None/list/future, minimal rules (exact match + `int`→`float` widening; **list element types** tracked; `examples/types.velo`). And **structs** — `struct` decls with typed fields, positional construction `Point(3,4)`, field read/write mutable within a task (`p.x`/`p.x = v`), nominal invariant types, checker-resolved field indices; task-local for now (no crossing a task boundary — CoW deferred), pool-owned like lists (`struct.c`; `examples/structs.velo`). And **strings** (`str`) — immutable pooled values, literals with escapes, `+` concat, `==`, `len` (`string.c`; escape-aware lexer; `examples/strings.velo`), plus **`str`/`int`/`float` conversions** (numeric + string parsing) and **f-string interpolation** `f"…{expr}…"` (any expression in the holes; desugared at parse time to `"…" + str(expr) + "…"`, sub-token-lists owned by the PROGRAM node; both backends share the lowering). Indexing/slicing/ordering deferred. And a **numeric-parity pass** toward Python: a **native C-function registry** (`native.h`/`native.c`) — one `CALL_NATIVE` opcode + a table (`len`/`str`/`int`/`float` folded in, their bespoke opcodes removed; `round`/`abs`/`min`/`max`; adding a builtin is one row — libm started here too (`sin`/`cos`/`sqrt`/`floor`/`…`), and `pi`/`e` were rows as well, but both have since moved out to the `math` standard-library module: the functions bridged to C by `@extern`, the constants as `const` declarations spelled `PI`/`E`); **operators** `**` (right-assoc), `//`, floor-`%`, and bitwise `& | ^ ~ << >>` at Python precedence; and **bool-is-int** (`True + True == 2`, `abs(True)`, while `if`/`and`/`not` stay strict-bool). int64 wraps (no bignum; `examples/math.velo`/`operators.velo`). Then **hex/binary/octal literals** (`0x`/`0b`/`0o`), **mutable growable lists** (`xs[i]=v`, `append`, negative index; element types now invariant; task-local like structs — `examples/mutable_lists.velo`), and **basic string functions + indexing** (`s[i]`, `upper`/`lower`/`strip`/`find`/`contains`/`replace`/`startswith`/`endswith`/`ord`/`chr`; `examples/string_methods.velo`). Four classic **benchmarks written in velo** (bubblesort, mandelbrot, n-queens, binary-trees) run in `bench_lang_eval` and as pinned examples; every feature now has a runnable example (20 in `examples/`). `test_lang_parity.c` pins the VM's golden values. Remaining: cross-task structs/lists + CoW/immutability (4), `shared` containers, string slicing, `Chan[T]` + channel `select` (5), the meta-language (6). Gates 4/7/10/11. |
| 18 | Capability-based task security (object-caps scoped to the supervision tree) | 9 | XL (~30k) | **Vision / not started** — a real authority model for running (incl. third-party/plugin) tasks: unforgeable `velo_cap_t` handles, **no ambient authority**, authority delegated + attenuated + revoked along the nursery/supervisor tree (lifetime = scope), an advisory `requested_caps` manifest reconciled into actual grants. Differentiator over Deno-flags / WASI / seL4: capability lifetime tied to structured concurrency (scope = authority), not blanket isolation. Supersedes the rejected self-declared `permissions` info-field. Gates a *trustworthy* #8; isolation complement via #10/#13. See §18. |
| 19 | Futures / promises (one-shot awaitable value cells) | 6 | S–M (~4k) | ✅ **P1+P2 SHIPPED** — `velo_future_t` write-once cell (`fulfill`/`fail`/`break` + `await`/`get`), awaiters in a per-scheduler registry mirroring the IO-waiter one, woken on the existing parked-task path; multi-waiter + termination-cleanup wired (P1). P2: `velo_future_await_timeout` (paired future-waiter + timer, symmetric cancellation) and **cross-scheduler resolution** — producer on any scheduler; awaiters single-home; the home polls its registry (`velo_scheduler_future_poll`, engine-driven) and a seq_cst park/resolve handshake on atomic `state`/`home_sched` closes the lost-wakeup race (TSan-clean). A toy-compiler test (`test_toy_compiler.c`) demos it as semantic-analysis dataflow over an AST — a step toward #13/#4. Now also the lowering target for **`domain.velo`'s `await`** (#13): a spawn binds a result future the child fulfills and `await` reads. See §19. |
| 20 | Task serialization / deserialization (snapshot, persist, migrate tasks) | 7 | L (~15k) | **Vision / not started** — Velo's **stackless** tasks are uniquely serializable: state is explicit data, the resume point is a small `user_state` int (no C stack to capture). Enables durability, live upgrade, stateful supervisor restart, and cross-scheduler/process/host migration. **Opt-in via a `VELO_TASK_INFO` `.serde` field** (stable type-id + schema-version + serialize/deserialize hooks). Hard part: relocating cross-task / cap references (caps are re-minted, never serialized — #18). See §20. |
| 21 | Task migration (move a serialized task to another running Velo server) | 6 | XL (~30k) | **Vision / not started** — the distributed-runtime payoff of #20: an end-to-end protocol to move a *live* task between two running engines (cross-process, cross-host). Quiesce at a yield boundary → serialize (#20) → ship over `ipc.c`/#12 → admit + place on the target (type registered? schema/ABI compatible?) → **atomic two-phase cutover** (no duplication or loss) → forwarding stubs + location-transparent addressing for references and in-flight messages; caps re-minted by the destination (#18). Realizes the lineage's "cloud" vision. Gated on #20 + #12. See §21. |
| 25 | `@extern` C FFI (Tier 4 of the `@` meta layer) | 7 | L (~16k) | **Phase 1 DONE (2026-07-15)** — opaque handles + blocking extern functions, both backends run it (`cc066b3`/`732d0e4`/`ebca606`/`68b48a0`). Unified `@extern[header=, name=, lib=]`, meaning by decoration site; the C backend `#include`s + calls, the **VM calls C via libffi** through the `velo_dynlib` shim (the sanctioned `void *`-style *static* escape hatch — no box). Remaining: (2) native/transparent structs + an extern-boundary C fixed-width type vocabulary; (3) C coroutines (`coroutine=True`) reusing the module system. Forced the parked `@target` parity question. See §25. |
| 22 | Dynamic scaling — lift the core's fixed-size caps | 8 | M–L (incremental) | **Parked (2026-06-30)** — the high-value no-lock / single-owner wins are done: ✅ per-scheduler registries (`io_waiters`/`timers`/`future_waiters`, growable, no locking, `*_FULL`→OOM); ✅ module/plugin registry (`g_modules`/`g_plugin_handles`/scan names, growable, lockstep, OOM-safe); ✅ regex compiler bytecode + matcher work lists (growable / program-sized, holes refactored to indices); ✅ per-task **mailbox capacity** is a runtime knob (`--mbox-capacity`). Lib already scaled (hashmap rehash, ptrie HAMT); storage-spec lifted JSON depth + task-stack buffers. **Remaining is low-value or lock-bearing** — *low-value single-owner:* nursery `child_ids[64]` / supervisor `child[16]` (fan-out design dims), mailbox *growth policy* (capacity already tunable); *lock-bearing / concurrency project:* `g_velo_task_registry[65536]` (the headline ceiling — segmented radix table + concurrent id allocator, write-side lock), SPSC `bus[64]` (lock-free restructure), `payload[128]` (inline + `_Static_assert`-coupled → out-of-line path), `g_velo_schedulers[64]` + N×N `inbound_buses` (this last has since GRADUATED into the scheduler-scale epic — see `docs/scheduler-scale.md`, the ~3072 target). Resume when a concrete workload needs one lifted; **task registry (5) is the next real target**. See `docs/dynamic-scaling.md`. |
| 26 | Module **namespaces** — per-module name mangling (+ dotted access) | 7 | M (mangle) / L (dotted) | **✅ SHIPPED (2026-07-18).** Per-module name mangling + dotted access, then a run of follow-up slices — enum-match lowering (2c), module function as a value (2d), `import X as Y` (2e) and `from X import y as z` (2f) aliasing, the module-qualified generic suffix (2g), the builtin-name collision (2h, later SUPERSEDED by reserving the builtin type names), dotted protocol/sum types (2i), and dotted struct patterns (2j). A program can now `import math` and keep its own `hypot`; two modules can both export `parse`; `math.pi`/`math.e` are lowercase again. See the per-slice sections below. Follow-ups since: the with-methods generic at a cross-module type argument (2k) and its codegen field-access-on-a-call (wall A) shipped, and the builtin-name ambiguity — flat and local — is resolved by RESERVING the builtin type names (a struct/enum named like a builtin is a type error). The heterogeneous-list-of-sum inference limit is fixed in the CHECKER (an annotated `List[Shape] = [Square(), Circle()]` drives the element type from the sum/protocol annotation instead of joining the variants, which had no common type) — it runs on the VM. New remaining edges: (a) ~~codegen declines a `list[sum]`/`list[protocol]`/`dict[_,sum]` (a sum is a 16-byte `{tag, obj}` that does not fit a 64-bit list slot — a tagged-container representation is its own feature)~~ **✅ SHIPPED as the lowering-gaps epic (LG-S1..S7, 2026-09-07, `docs/lowering-gaps-design.md`): the sum/protocol element rides the slot as an arena-minted immutable `velo_cgproto {tag, obj}` cell (the heterogeneous-tuple precedent, no boxing), across List/Dict-value/tuple/struct-field, iteration, dispatch, and task-boundary crossings (per-element deep copy). Dict-key, Set element, and `select`-capture of a container future stay declined by design;** (b) ~~the drive-from-annotation rule fires only for a sum/protocol element type, so a nullable-STRUCT list with a `None` element (`List[Node] = [Node(1), None]`) is still rejected "no common type" while the sum equivalent (`List[Shape] = [Square(3), None]`) works — the same membership shape (None fits any nullable pointer slot), extendable by adding TY_STRUCT to the drive set (mind the untyped-generic `List[Box]` edge).~~ **✅ SHIPPED (65f0c029): the drive fires for a CONCRETE struct too (`struct_drive_ok`, non-generic or an already-instantiated generic), gated off the untyped-generic edge exactly as flagged (a bare `List[Box]` naming an unapplied generic stays unchanged/rejected). Residue this slice deliberately left, for the next reader rather than re-derived: (i) `check_dict_literal`'s own drive was NOT extended, so `Dict[str, Node] = {"a": Node(1), "b": None}` still rejects "no common type"; (ii) the VM/checker accepts `mut d: Dict[str, Node]; d["a"] = None` but the C backend still DECLINES it natively (index-assign, not the literal) — safe (a decline, not a mislowering), but the obvious next question given `native_sum_dict_none_assign` exists for the sum case; (iii) a struct SET is moot until `__eq__`/`__hash__` land for it. Original notes: velo's symbol space is FLAT: the loader's merge keeps every module's declarations, and both backends emit one C symbol per name and resolve calls by BARE name, so an imported module's names occupy your namespace whether you imported them or not. Visibility (`ecd7462`) made an unimported name unreachable; it did not make it absent. **This has now cost three visible compromises, so it is a real constraint rather than a theoretical one**: a program importing `math` cannot define its own `task hypot`; `math`'s `_floor` cannot be private (only un-imported); and `pi`/`e` had to become `PI`/`E` (`7fbd74d`) because a bare `e` lands in the flat space and `except Err as e` is ordinary velo — Python spells it `math.e` and never collides. **The mangling half is far cheaper than it looks, because the machinery already ships**: front-end monomorphization (§24) ALREADY mints mangled names (`max__int`, `Box__int`) via `velo_ast_own_text`, RETARGETS every call site to them in one post-check rewrite (`tc_call_site_t`/`tc_struct_use_t`), keeps `src_name` so diagnostics show `max[int]` not `max__int`, and exempts them from import scope (`velo_ast_visible_from`'s `mono_clone` arm). The BACKENDS never learned about any of it — codegen emits `velo_user_` + `text`, the VM's `fn_lookup` matches `text`, so a mangled name flows through untouched. `math__sin` is that same trick with a module prefix instead of a type suffix, so the old "would move all five backend lookups" cost is overstated: a rewrite pass makes the mangled name THE name before a backend looks. **The real work is the SOURCE-LEVEL rule, not the symbol.** Mangling alone leaves `from math import hypot` + your own `task hypot` ambiguous (which does a bare `hypot()` mean?) and needs a shadowing rule. DOTTED ACCESS (`import math` → `math.sin(x)`) is what actually removes the ambiguity, and is the bigger change: `math.sin` parses as an ATTR on a VALUE today, `parse_import` accepts only `from X import …`, and module names would have to enter scope as their own kind of thing. Pays back immediately: `math.e` could be lowercase again (Python parity), a module could keep a genuinely private helper, and two modules could both export `parse`. Gates a large stdlib. |
| 27 | **Private declarations** — a leading `_` means module-private (and `static` in C) | 6 | S/M | **✅ SHIPPED (2026-07-18).** A top-level `_name` is module-private: reachable from its own module as always, an error to reach from any other (flat import, dotted access, and `from X import *` all blocked, with a clean "private" message). A private TASK emits `static` in the generated C. See the "#27 private declarations" section below. Original notes: velo had NO privacy marker, so a module could not keep an internal helper: visibility (`ecd7462`) makes an unimported name unreachable, but anyone who NAMES it reaches it. The docs have to admit this in the one place it matters — math's `_floor` exists only to be wrapped by `floor` (C returns a double, velo an int), and README says of it: *"It is not private, though: velo has no privacy marker, so `from math import _floor` still reaches it. The `c_` prefix is a signal, not a fence."* This makes it a fence. **The rule:** a task/struct/const/enum whose name starts with `_` is private to its module — `from math import _floor` is an error, and the module's own code reaches it as always. Python's convention (`_name` = internal), ENFORCED rather than hoped for, which is the same trade `___` took in slice 0 of §26. **The C half is the pleasing part:** a private task emits `static`. That is not decoration — internal linkage keeps the symbol out of the generated program's exports, so it cannot clash with a host's C (this matters for @extern/embedding, where the generated file is linked beside other code) and the compiler is free to inline it. The mechanism already exists: `codegen.c:5259` emits `static ` for `@extern` wrappers today. **Two seams:** the loader's import validation (`loader.c:397`, "module 'X' has no 'Y'" — a private name gets its own message, since "has no" would be a lie) and codegen's task signature emission. **Does NOT replace §26.** The merged program is ONE translation unit, so `static` does not stop module A's `_helper` clashing with module B's — that still needs mangling. Privacy SHRINKS the collision surface and adds internal linkage; it does not namespace anything. Land it after §26's mangling and a private name mangles like any other. **Bikeshed to settle first:** does `_` on a METHOD or a FIELD mean anything (a struct's `_x`)? Start with top-level declarations only; a field's privacy is a different question (velo has no accessors). |
| 28 | **Numeric promotions** — `bool` → `int` → `float`, one-way (the `sqrt(True)` anomaly) | 6 | S | **Not started (2026-07-17).** The checker contradicts the reference. README says **"bool is an int (as in Python)"**, but `kind_assignable` (typecheck.c) widens `TY_INT`→`TY_FLOAT` and NOTHING else — so `x: int = true` and `x: float = true` are both rejected, while Python has bool as a literal SUBCLASS of int and C promotes it. **The native table implemented the DOCUMENTED rule and the checker did not**, which is the whole story: `VELO_NAT_ARG_NUMBER` counts a bool as 0/1, so `sqrt(true)` type-checked for years — off a native row. The moment sqrt became velo code in `math` (`889112c`), it obeyed the checker instead and broke. The narrowing was pinned (`error_math_bool_arg`) and `bool_is_int_5` retargeted onto `abs(true)` to keep testing the native rule — both deliberate, both symptoms. **The fix:** `kind_assignable` accepts `TY_BOOL`→`TY_INT` and `TY_BOOL`→`TY_FLOAT`, transitively bool→int→float, ONE-WAY. `x: bool = 1` stays an error — the reference already promises *"a bool annotation still requires an actual boolean value"*, and that asymmetry is exactly C's promotion direction and Python's subclass direction. **Backward compatible by construction:** widening only ACCEPTS more, so no existing program changes meaning — the 1230-case corpus should be untouched, which is the test. **Flips on landing:** `error_math_bool_arg` becomes an OK case; `bool_is_int_5` can go back to `sqrt(true)`; README's bool-is-int section loses the paragraph explaining why assignment is the exception. The anomaly to kill is not `sqrt(true)` — it is that two tables disagree about what a bool is. |
| 29 | **The standard library proper** — limits · collections audit · regex+r-str · char/utf8 · datetime · random · generic sort | 7 | XL (many S/M slices) | **Not started (2026-07-17).** The land bridge is finished — `math` proved velo can reach C (`@extern`), hold a value (`const`), and wrap C in velo code (`floor`). This is the library that bridge was for. Ordered by what is unblocked, not by size. **`limits`** (min/max per core type) is **✅ SHIPPED** — `stdlib/limits.velo` (`int_max`/`int_min`/`float_max`/`float_min`/`float_epsilon`), pure velo, FFI-free on both backends. It forced open **const-EXPRESSIONS** (`const` was `[-] literal`, but `int_min = -INT_MAX - 1` needs an expression — the magnitude `9223372036854775808` has no literal), now landed: `require_const_expr` gates constant-ness, the value folds in as a cloned subtree, no backend change. **`inf`/`nan` also closed** — `math.inf`/`math.nan` (Python's spelling), built from `float("inf")`/`float("nan")` (const now accepts a type-conversion builtin over constants); strtod crosses both backends with no UB, no libffi. **Collections audit ✅ DONE** (`docs/lang/collections-audit.md`) — the gaps gate on three decisions and three of the top-four are LANGUAGE GRAMMAR not library: free-functions-vs-methods (the flat-namespace shape decision, gates everything), the missing `in`/slicing/`==` OPERATORS (dict has NO membership test at all), and str-is-bytes blocking a class of methods on #4. **regex + r-strings**: velo ALREADY HAS a regex engine in the runtime (`src/velo/lib/regex.c`, Thompson/Pike NFA, `velo_lib`) — so the module is a BINDING, not an implementation. r-str is a lexer rule shaped like the f-string one (own token kind, no escape processing) and should land WITH it, since a regex in a normal string is a backslash war. **`char` + utf8** are the deep ones and are one question, not two (what a string IS: bytes today) — do them together or not at all. **datetime** mostly in velo over `velo_clock_now_ns` (`timer.h`). **random**: TWO generators, and the split is a testing requirement not a nicety — the PRNG must be seedable and REPRODUCIBLE or it cannot be parity-tested (VM and codegen must agree on a value), while a CSPRNG can only be tested for properties. Nothing in core today. **Generic sort**, stable by default, with the meta layer choosing the algorithm — the flagship for Tier 3 (`@fields`/`@for`), and the first thing that makes the meta layer pay for itself rather than demo. Note stability is a SEMANTIC promise: the parity suite pins it, so an unstable algorithm chosen by meta must still be stable-by-default. |

**Note — native-typed C codegen + a question for the bytecode VM.** A **second
`domain.velo` backend**, native **C code generation** (`codegen.c`), is emerging
alongside the VM: a checked program → readable C. Fully
`int`-typed programs already lower to plain C over `int64_t` (a runnable `main`
task + helper functions, no boxed `velo_lang_value_t`, no runtime), and the path
is being generalised to all static types (`float`/`bool`/structs → native C
types, so generated and hand-written C look the same). The enabler: the type
checker computed a `type_t` for every expression **and threw it away**; the C
backend now persists them on request (`velo_lang_typecheck_types` → each node's
`rtype`).

**✅ DONE — the VM de-box epic (the "no-boxing / fully-static" north star) is
complete (2026-07-12).** The bytecode VM was hurt by the same lost type info; it
now consumes the persisted per-expression types and emits **type-specialised,
tag-free** opcodes throughout. Binary/unary operators lower to typed
int/float/str/ref forms (the generic `ADD..GE`/`NEG`/`BITNOT` opcodes and
`vm_binop` are deleted, not just unused); conditions branch on a de-boxed
truthiness (truthiness later removed — misfit #5: conditions are bool); `==`/`!=` on references compare pointers; None is the NULL object
pointer; the value renderer, `str()`, the native builtins, the match-statement
opcodes, and the copy-on-write / spawned-child **deep-copy** all dispatch on the
static type rather than reading `velo_lang_value_t.kind`. So for any
concrete-typed program the VM's value-shape / render / native / deep-copy surface
is **tag-free**. §10 retired the language's last remaining polymorphic
tag-dispatch site, so the VM is now the sole interpreter and there is nothing
left to diverge from.

**Deliberately NOT pursued: dropping the `.kind` field (`sizeof==8`).** Two
`.kind` reads remain, and both are genuine type-erasure / dynamic-dispatch points
whose only closure would grow a **parallel language-side value model that drifts
from the engine** — so they are kept as correct, documented residues, not
outstanding work: (1) the **exception value** at a catch is `struct | string`
because the language faithfully carries the engine's own error model
(`velo_task_error_t` = code + message string; a built-in `xs[9]`/`//0` error
unwinds as its message string) — de-boxing would mean a language exception-object
layer over the engine's error frame; (2) a **generic struct behind a protocol**
(`Box[int]` typed as `Sized`) loses its instantiation at the protocol boundary,
so the deep-copy of its fields falls back to the tag — de-boxing would mean
stamping per-value instantiation metadata onto every struct. Both are commented
at their sites (`EXC_MATCH`/`RAISE`, the deep-copy dispatch) as intentional
engine-aligned residues. The value type stays 16 bytes **by design**: the win of
the epic was removing boxing where it is clean, and the runtime value model is
kept close to the engine rather than grown to chase a `_Static_assert`.

**Suggested sequencing**

1. **Quick wins, low risk** — #6 (CLI validation), #2 (ptrie doc), the cheap slices
   of #7 (vectors, inline small-strings), then #3 (SRMW queue). Days each, mostly
   self-contained, no architectural commitment.
2. **Runtime foundations** — ~~#12 (IO multiplexing)~~ ✅ **done** (the highest-value
   enabler; everything "networked" depended on it); ~~#9 (structured concurrency)~~
   ✅ **done** (blocking spawn/join + cooperative cancellation).
   ~~#1 (arena allocator)~~ ✅ **done (v1)** (per-scheduler scratch bump arena;
   primitive + seam, no live consumer yet), ~~#8 (plugins)~~ ✅ **done** (static
   + dynamic loading; shell dogfooded as a plugin), and ~~#19 (futures/promises)~~
   ✅ **done** (P1+P2) — #19 builds only on the parked-task wakeup path and makes
   #9's results and #13's `await` nicer.
   **Caveat:** the *untrusted* half of #8 (loading third-party `.so` tasks)
   should wait on #18 (capability security) — without an authority model, a
   loaded plugin runs with full ambient authority.
3. **The language track, gated on a `domain.velo` go/no-go** — #13 is the anchor;
   #7 (full value model), #10 (bytecode tier), #4 (dataflow pipelines), and #11
   (resource model) are the pieces that hang off it. Don't start any of these as
   code until the language is greenlit — until then they stay reference (items
   4/10/11/13 already capture the designs).
4. **Security, vision-level** — #18 (capability-based task security). Its
   authority core (P1–P5) builds only on today's nursery/supervisor/messaging, but
   its airtight form (closing the hostile-native-code gap) depends on the #10/#13
   safe-execution tier, so it lands alongside the language track. Precedes the
   untrusted half of #8. #20 (task serialization) co-matures here: its P1
   snapshot/restore of self-contained stackless tasks builds only on today's task
   model + the #8 info-seam and could land early, but its airtight form
   (cross-reference relocation, capability re-minting, live migration) depends on
   #18 and the networked path. #21 (task migration) is the distributed-runtime
   capstone on top of #20 + #12 — its P1 same-host cross-process handoff is a
   tractable proof-of-concept once #20's codec exists, but the cross-host /
   forwarding / whole-subtree form is the furthest-off, most speculative item here.

The through-line (see item 13): items 1–12 are the **runtime track**, item 13 is the
**language track**, and `domain.velo` is where they converge — so the runtime
foundations (tier 2) are also the substrate the language tier eventually lowers onto.

## What was deliberately *not* salvaged

So future readers don't re-litigate this: the following prototype pieces were
reviewed and rejected because Velo already does the same thing better.

| Prototype artifact | Why skipped |
|---|---|
| `xxx/core/features/mm/stop_and_copy.h` (two-space copying GC) | Velo shipped cooperative **incremental GC**; a stop-the-world copier is a step back. |
| `api/threads_set_safe_point.h` + per-thread progress counters | Velo has real **QSBR** (`qsbr.h`) with scheduler participants. |
| `types/any.h`, `exception.h`, `slist`, `tuple`, `array` (tagged values) | Covered by the Lisp **value layer** (`lisp.h`). |
| `cscript/type_system/tag.h` **high-byte** pointer tagging (7-bit tag at bit 56) | Velo's Lisp uses **low-3-bit** tagging (alignment-based, fully portable). The high-byte scheme assumes x86-64 48-bit canonical addresses — breaks on AArch64 top-byte-ignore / pointer auth, 5-level paging, 32-bit. Velo's choice is the more portable one; don't regress. |
| `cscript/type_system/` single-registry multi-context X-macro type generator (`META`/`EXPAND_HEADER`/`EXPAND_SOURCE`) | The cleanest incarnation of the `xxx` "feature/context" idea, but the same verdict applies: Velo favours explicit hand-written value modules + linker-enforced layering over a registry that auto-generates each type's header/source. If that pattern is ever reconsidered, `cscript` (not `xxx`) is the reference. |
| `old-cloudc/json.c`, `types/ptrie.c`, `circular_buffer.c` | Velo's `json.c` / `ptrie.c` / `spsc_queue.c` are more complete (streaming, QSBR-backed). |
| `cloudc/api/helpers.h` `LOCAL_CALL` / `LOCAL_RETURN` (goto-based coroutine recursion) | Velo's `lisp_eval.c` reifies recursion as **continuation frames** on the `ctrl` stack — cleaner and re-entrant. |
| `xxx/` "feature/context" unity-build architecture (`#if CONTEXT == …` multi-pass headers, `check_deps.h`) | Velo's per-target static libraries with `-Werror=missing-prototypes` give **linker-enforced** layering; the context-macro scheme is harder to read and offers nothing extra. |
| `async-coro/server/x_macros/` OO class system (vtables, super-classes, `object_new`, dynamic loading) | Heavy X-macro metaprogramming Velo deliberately avoids; concrete typed structs + `VELO_CONTAINER_OF` cover the polymorphism it needs. |
| `async-coro/include/data-structures/{deque,dynamic_array,circular-*list,skip-list,tree}.h` | Macro-template collections that depend on **Boost.Preprocessor** + the author's `wondermacros`; Velo uses concrete typed structures, no external PP library. |
| `async-coro/{plugins/sha1,include/iso8601.h}`, `async-ai/src/ai/genann/*` | Out of scope — a hash, a date parser, and a vendored third-party neural net; no current Velo need. |
| `async-coro/include/allocator/smart-ptr.h`, `async-ai/threadmill/core/shared_ptr.h` | Covered by `ref.h` (lock-free atomic refcounting). |
| `async-coro/include/tagged.h`, `async-ai/.../threadmill` coroutine core | Tagged values → Lisp value layer; the threadmill coroutine core is superseded by both `async-coro` and Velo's task model. |
| `wondercore/wondercore/{service,session}.h` (named-service actor + session = allocator&stack) | Stubs; realised by Velo's tasks + mailboxes and `lisp_session`. |
| `wondercore/wondercore/allocator.h` (pluggable `malloc`/`malloc0` vtable) | Function-pointer indirection on the allocation hot path; Velo prefers direct `malloc` + QSBR (and the bank arena, item 1). Noted under item 1. |
| `old-wondercore/core/{loop,event-queue}.h` (event-loop / event-queue) | Pure stubs for an event-driven model; Velo committed to work-stealing schedulers instead. |
| `old-wondercore/core/env.h` (typed push/pop operand stack over a `union core_data`) | Covered by Velo's task embedded stacks (`VELO_TASK_STACK_*`) and the Lisp `val`/`ctrl` stacks. |
| `hohto/old/future/srsw_queue.h` (single-reader/single-writer queue) | Velo's `spsc_queue.c` is the same primitive, more complete. (Despite the `future/` path it is not a futures/promises type.) |
| `hohto/old/tracing.h` (per-thread trace file at `/tmp/hohto_tracing_<id>.log`) | Velo's `log` module already does levels + destination routing; per-scheduler trace streams are a minor add-on at most, not a new subsystem. |
| `hohto/old` `class.h` / `_meta` vtable OO + `wondermacros` dynamic arrays | Same verdict as the async-coro class system: Velo uses concrete structs + `VELO_CONTAINER_OF`, no external PP library. |
| `meta-bcode/src/cloud_c/x/expand_contexts.h` + `features/*` context-macro feature system | The most extensive `#if CC_X_EXPAND_CONTEXT == …` build to date (it powers the REST verbs of item 11), but the same verdict as `xxx`/cscript: Velo's linker-enforced layering is the chosen mechanism. Keep the *model*, not this machinery. |
| `meta-bcode` `siphash` + `array/hash.h`, `tree/trie.h`, `stop_and_copy`, `genann` | Velo already has `hashmap.c`, `ptrie.c`, incremental GC, and treats `genann` as out-of-scope third-party — all covered above. |
| `meta-bcode` `api/fluent*.h` (fluent builder API) + `on_err_macros.h` (goto-cleanup error handling) | C API-style choices; Velo has its own `init`/`create`/`destroy` conventions and `VELO_RAISE_EXCEPTION` error model. No need to import a second idiom. |
| `old/cloudc/cloudc/types/{any,class,headered_type,tag}.h` tagged-value/class system + `boost` PP overloads | Same family as cscript (and its high-byte tagging) — covered by the Lisp value layer; only its inline-value packing and arena (items 1, 7) are lifted. |
| `old-cloud-c/c_templates/` generic `dict`/`set`/`circular_buffer`/`iterator` templates + `OOtypes/` X-macro class system | The Boost.PP/wondermacros template-container and OO-inheritance families again; Velo uses concrete typed structures (`hashmap.c`) and `VELO_CONTAINER_OF`. Only its runtime *features* (items 9, 12) are lifted, not the collections/OO machinery. |
| `old-cloud-c` `longjmp`-based fatal exceptions (terminate all threads) | Velo uses `VELO_RAISE_EXCEPTION` + cooperative return codes; a `setjmp`/`longjmp` fatal path doesn't fit the stackless-coroutine model (it would unwind across the scheduler). |
| `old-cloud-c/modules/{http,html,nnet}` | App/protocol-level parsers and the `genann` net — out of core scope; Velo's `json.c` already covers the one parser that belongs in the lib layer. |
| `older-threadmill` `allocator/gc_stop_copy.h`, `smart_ptr_allocator.h`, `old/xxx/` context macros, the CL function set / `minilisp.c` | Stop-and-copy GC → incremental GC; smart-ptr → `ref.h`; context macros → linker-enforced layering; the Lisp itself is superseded by Velo's `lisp_*` — only its **packages** (item 7) and **region/frame allocators** (item 1) are lifted. |
| `old_ctrie/ctrie.h` (2020 HAMT) + `frame_allocator.h` | The direct ancestor of Velo's `ptrie.c`, but buggy/incomplete and pre-COW/QSBR — superseded. Its lineage value (the persistent-hashmap angle) and the frame allocator's generational contract are folded into items 2 and 1; the code itself isn't lifted. |
| `old-threadmill` `typesystem.h`/`classmeta.h`/`registery.c` class system, `libthrm/res_req.h`, `plugins/web`, the Lisp plugin, dup allocators | Class/registry machinery and web/html are the OO-macro + app-level families already rejected; the Lisp is superseded by Velo's. Only its **plugin ABI** (item 8) and **`vector`** observation (item 7) are lifted. |
| `old-threadmill2` signal/property/runlevel macro machinery (Boost.PP + computed-goto), `type_system/.../bv96.h`, `lib/{ga,nnet}`, dup `ctrie`/`json`/`srmw_queue`/`poll`/`gc-stop-copy`/allocators/`shared_ptr` | The *model* (REST signals, atomic properties, runlevels, graph→bytecode) is lifted into items 11 and 4; the macro implementation is the rejected family. `bv96` (96-bit value) is niche; `ga`/`nnet` are app-level; the rest duplicates code already in Velo (`ptrie`, `json`, item 3's queue, item 12's poll, incremental GC, items 1's allocators, `ref.h`). |
| `ideariihi` `AI/core/fsm.h` explicit FSM type, `aiflow` libuv/libpq server, `c_templates/{genann,kann,tiny-dnn}`, `stocks`/`finance`/`tax`/`pygame`/`genes`, `onion`/`sipuli` | The FSM-as-data type is superseded by coroutines (implicit state machines); libuv/libpq is the "buy" path noted under item 12; the rest is third-party NN libs and unrelated finance/game/architecture experiments — out of scope. Only the **founding vision** (items 4, 8, 11, 12) is its lasting contribution. |
| `metascript` (the canonical repo + `III`/`IV`/`Lisp` iterations): codegen-template + Boost.PP machinery, the `.ms` standard library + `ms-2`/`ms-copy`/`cl` generated C runtimes (incl. its own `json`/`avl`/`hashtable`/Lisp), IV's `node/node_modules`, `Stock.lisp` | The *architecture and techniques* (parser→AST→lowering, statecharts-as-coroutines, lambda-lifting) and the **two-track synthesis** are lifted into item 13; the macro/codegen-template implementation is the rejected family, the generated collections/JSON/Lisp duplicate Velo's, and the Node detour is abandoned. |
| `OptiPlex/cheerleader` (2020) X-macro `TYPE(...)` object-system codegen + `indent` template-fill, dup collections (`pool`/`mwsr`/`swsr`/`deque`/`cons`/`array`), GC, region | The early all-in-one synthesis. Its *ideas* — runtime introspection, libev timers/watchers, OS-resource objects, the early two-track merge — are lifted into items 11, 12, 13; the second codegen style and the duplicated collections/GC/region are the rejected/covered families. Its CL `conditions` were a stated goal but never implemented (only a fatal-abort macro). |

## 3. Single-reader / multi-writer fan-in queue

> **gitea #75** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

**Source:** `../async-coro/include/data-structures/srmw_queue.h` (used as the
worker's ready queue; see `NEWS` v0.0.5 / v0.0.7).

A **bounded, allocation-free, lock-free** queue with one reader and many writers
— a primitive Velo does *not* have (its messaging is all SPSC). The whole queue
is two atomics plus a small pointer array:

- a 64-bit `order` word holding the FIFO as a sequence of 4-bit **slot indices**
  (so ≤ 12 in flight), and
- a 32-bit `ownership` word: low 16 bits are a **free-slot bitmask**.

A writer CASes a free slot out of the ownership mask, writes its payload into
that array slot, then CASes the slot index onto the tail of `order`. The reader
CASes the head nibble off `order` and returns the slot's payload, then frees the
slot back to the mask. No locks, no allocation on push/pop.

**Why Velo might want it:** SPSC buses handle point-to-point, but several places
want true **fan-in** — many schedulers submitting to one consumer: a shared log
sink, a command/control queue feeding a single control task, or work submitted
to a specific scheduler from all the others. Today that needs N SPSC buses or a
lock; an SRMW queue is the right shape.

**Caveats if pursued:** the prototype is capped at 12 in-flight (the nibble
packing) and uses loose `volatile` rather than `_Atomic` — reimplement against
Velo's `<stdatomic.h>` discipline and decide whether to generalise the bound
(e.g. a wider order word or a ring of these). Lives in `core`. Pairs well with
the bank allocator (item 1) for the payload backing store.

**Earlier variant to compare:** `wondercore/wondercore/data-structures/queue-mwsr.h`
(2020) is the ancestor and takes a different tack — the queue stores
`(writer_handle, data_handle)` pairs that index into **per-writer payload arenas**
rather than raw pointers, so each writer owns the storage for what it enqueues
(the item-1 arena idea, applied to messaging). It's unfinished and rougher than
the async-coro version, but the handle-indirection decoupling is the design worth
weighing when picking the payload-ownership model.

**If full MPMC is ever needed:** `meta-bcode/src/wip/mwmr_queue.c` is an unfinished
attempt at a multi-writer/multi-reader queue — the generalisation beyond SRMW.
It's WIP, so it's a starting point at most; reach for SRMW first and only go MPMC
if a genuinely many-to-many queue appears.

## 4. Dataflow coroutines with typed IO ports + backpressure (vision)

**Source:** `../async-coro` — `include/coroutine/{controls,input-output}.h`,
`server/co_routine*.{c,h}`, and the `NEWS` log (v0.0.0–v0.0.10) which documents
the model's evolution. The earlier, thinner sketch is
`../cloudc/old-cloudc/api/helpers.h` (`RETURN`/`YIELD`/`RECEIVE`,
`WAIT_FOR_SINK`/`WAIT_FOR_SOURCE`).

`async-coro` is the **realised** version of the "tasks as pipeline nodes" idea —
far beyond the cloudc sketch. Each coroutine has **typed, multi-slot input and
output ports** wired into a graph (`output_connection[i]` → a downstream
coroutine + its input slot). The control set:

- `Coro_yield(slot, value)` / `Coro_return(slot, value)` push a typed value to an
  output port; `coro_pop_input(slot, dest)` pulls one in.
- A per-port **ready mask** (`in_mask`) drives blocking in *both* directions: a
  consumer blocks (`BLOCKING_INPUT`) on an unset input; a producer blocks
  (`BLOCKING_OUTPUT`) when the sink's input slot is still full — i.e. genuine
  **backpressure**. Pushing/popping auto-unblocks the peer.
- `coro_is_input_ready(i)` / `coro_is_output_ready(i)` are non-blocking probes.
- `Coro_raise` carries a structured exception (code + file/line/func + data);
  `Coro_schedule` is a volunteer yield.

A third take on the same model is the (`#if 0`) sketch in
`../cscript/cscript/type_system/tests/test_coroutine.c`: a buffer-copier coroutine
with `source`/`dest` input and output ports, where a single entry function is
**method-dispatched** — `PUT`/`DEL` wire or unwire a port, `EVAL` runs the body,
which `YIELD`s chunks and `RETURN`s — and pulling an unset port returns
`CS_BLOCKED`. The "one coroutine fn, several methods (construct/eval/put/del)
selected by a dispatch word" framing is a useful refinement to weigh.

The idea is as old as the lineage: `ideariihi`'s `AI/core/TODO` (2020) already
names the whole shape — **IOnodes** (socket source, file source, file sink, socket
sink) joined by **IOconnections**, wired from a Lisp script. `old-threadmill2`'s
`filesource`/`filesink` tasks are the same socket/file source-and-sink endpoints,
finally built. Velo would express these as ordinary tasks at the ends of a pipeline.

A fourth, more production-shaped instance is `old-cloud-c`'s **ITC** (inter-task
communication, `features/itc_single_connection_flow/`): a `connection` with typed
`inputs`/`outputs` and an explicit lifecycle — connect, a connection counter for
clean shutdown, and (per its TODO) a `listen` that blocks until connected.
Threadmill used **synchros** (see item 9) to wake the far end without races. It's
the same channel idea as `async-coro`'s ports, with more attention to connection
*lifecycle* — useful when designing how Velo pipelines set up and tear down.

**The clearest pipeline seed — `old-threadmill2`.** Its `script/` shows where this
was all heading: `joo.dot` is a literal **Graphviz graph** —
`source[fn=read] -> nnet[fn=nnet] -> sink[fn=write]` — and `script.h`'s `bcode()`
is a tiny **bytecode that wires tasks into that graph**: `NEW_TASK <name>`,
`START <coro>`, `LOAD <name>`, `CONNECT`. So a declarative dataflow graph compiles
to spawn-and-connect bytecode that instantiates the coroutine tasks and links their
ports. That is essentially `domain.velo`'s pipeline model in miniature, and it ties
this item to the bytecode-VM technique (item 10) and the resource model (item 11):
a graph DSL → task-wiring bytecode → connected coroutine pipeline.

**Status:** vision-level, not near-term. Velo's sanctioned model is mailbox
messaging (`docs/mailbox-consumer.md`). But this typed-port/backpressure graph is
a strong reference for the future `domain.velo` language (`docs/domain.velo`)
when it needs composable streaming pipelines — and if built, it should sit *on
top of* the existing task/mailbox primitives. `async-coro` (not cloudc) is the
canonical reference for the ports; `old-cloud-c`'s ITC for the connection
lifecycle; `old-threadmill2`'s `script/` for the graph-to-bytecode wiring.

## 7. Value-model ideas for the Lisp / domain language

**Source:** `../cscript/cscript/type_system/value_types/{enum,exception}.h`.

Two compact, allocation-free value representations worth keeping for when the
Lisp or `domain.velo` value model grows beyond what `lisp.h` covers today. Both
pack everything into a tagged immediate — no heap, passable straight through the
value stack.

- **Runtime enum-class registry with reflection** (`enum.h`). A `cs_enum` value
  packs `(class_id << 24 | value_id)` into one immediate; classes are registered
  at runtime (`cs_enum_register_class(name, values[], n)`) and support
  bidirectional **name ↔ id** lookup in both directions (class and value). Velo's
  Lisp has interned symbols but no notion of a *named set of named values with
  reflection* — useful for typed keywords/enums in the domain language.
- **Exception as an immediate value** (`exception.h`). An exception is a tagged
  immediate carrying a `kind`; the `system` variant additionally packs `errno`
  into the high bits, and `cs_exception_get_message` routes those to `strerror`.
  Velo's *task-layer* errors are `velo_task_error_t` structs (`VELO_RAISE_*`), and
  the Lisp layer currently signals failures as latching error **codes**, not
  first-class values. If Lisp ever grows raise/catch conditions, an exception
  *value* (kind + embedded errno, zero allocation) is a clean representation that
  composes with the existing tagged-value scheme.
- **Symbol packages / namespaces** (`older-threadmill/threadmill/lisp/`). That
  prototype's Lisp had a Common-Lisp-style **package** type (`{name, symbols}`)
  with `intern` / `find-symbol` / `make-symbol` / `import` — symbols namespaced
  per package. Velo's Lisp interns symbols in a single per-heap chain (`lisp.h`:
  "interned per-heap … permanent interned-symbol chain") with **no namespacing**.
  If `domain.velo` ever needs modules/namespaces, a package layer over the existing
  intern table (a package = a named symbol table; `intern` scoped to a package,
  `import` to alias across) is the well-trodden design — and it was already
  working, with per-function tests, in this 2021 prototype. (`old-threadmill`'s
  Lisp additionally carried a **`vector`** type alongside cons/symbol/string;
  Velo's Lisp has no vector — `grep` finds none in `lisp.h` — so sequences are
  cons-only today. An obvious, cheap add if the language ever wants O(1) indexing.)

A third idea from `old/cloudc` belongs here: **inline small values**. Its
`uint48` packs up to **six bytes inline** in the tagged word — and
`cc_uint48_from_string` stores any string of ≤6 chars directly in the value with
no heap (`kk/uint48.h`). That is small-string optimisation for exactly the case
Velo hits most: short interned symbols and keywords. Velo boxes every string
today; tagging an immediate "inline string ≤ N bytes" (N≈7 with a low-3-bit tag)
would keep most symbols off the heap entirely. The companion enabler is
`platform/aligned_string.h` — a compile-time trick to force `const char*`
*literals* to object alignment so a literal can carry low-bit tags directly;
niche, but the piece you need if built-in symbols are to be aligned static
literals rather than heap copies.

**Status:** reference, not near-term. Adopt the *representation idea*, not the
code (cscript/old-cloudc both use non-portable high-byte tagging — re-encode in
Velo's low-bit `lisp_value_t` immediates, see the `LISP_IMMEDIATE` payload macro).

## 10. Bytecode-VM generator (`INSTR(...)` tables) for the language

> **gitea #76** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

**Source:** `../meta-bcode/{regex,scan,recparse}/*-instrs.h`, `metabc-instr.h`.

meta-bcode's scanner, recursive-descent parser, and regex are all **bytecode
VMs generated from a single instruction table**. Each op is one
`INSTR(lc, UC, locals, operand-fields, decode, body)` row; the file is included
under several contexts to emit the opcode enum, the per-instruction operand
struct, the operand decoder (`UINT8(x)` etc.), and the dispatch-loop body. E.g.
regex's `CHAR`/`JUMP`/`MATCH` ops each declare their operands and their
execution body in one place.

**Why it matters to Velo:** Velo's regex is already a Pike/Thompson NFA *bytecode*
matcher, and the Lisp evaluator is a tree-walking CEK machine. A future
`domain.velo` will want a compiler, and "compile to a bytecode VM" is the obvious
target — at which point an `INSTR`-table generator (define each op's operands +
decode + execute once, generate the enum/decoder/dispatch) keeps the VM
maintainable and the assembler/disassembler in sync for free. Worth keeping as
the **technique** to reach for if/when a bytecode tier is added below the Lisp
front-end (a compiled path alongside, or under, the CEK evaluator).

**Status:** technique + vision; relevant only once the language grows a compiler.

**Update — the `domain.velo` bytecode VM is the canonical backend (VM-1…VM-6
shipped).** `src/velo/lang/{compiler,vm}.c` lower the language to a
`velo_chunk_t` and run it on a stackless operand-stack + call-frame VM. Phases:
scalar core, lists + `for…in`, calls, `sleep` (resumable), `with Domain()`/
`spawn`, then VM-6 made `velo_lang_run_vm` / `velo_lang_run_source_vm` the
canonical entries, closing the language's last remaining polymorphic-generic
tag-dispatch site and completing the de-box effort: `test_lang_parity.c` is now
a VM golden-value regression, the codegen test is checked against the VM
oracle, `bench_lang_eval` is VM-vs-native, and the shared
`velo_lang_eval_diag_t` moved to `value.h`. The VM is the sole interpreter.

**Follow-on optimization — fused `FOR_ITER` + bump-allocated frame locals
(benchmark-motivated). ✅ DONE.** `bench/bench_lang_eval.c` benchmarked the VM
against the harness's since-removed comparison baseline. The original VM **won on straight-line
dispatch (~1.3×)** but **trailed on loop-heavy code (0.72×)**: VM-2 lowered
`for v in xs:` to ~12 primitive opcodes per iteration, so the VM *interpreted*
the loop counter one opcode at a time, and every call `calloc`'d its frame
locals. Two changes closed the gap:

1. **`VELO_OP_FOR_ITER`** — a fused iterator opcode over a stack-resident
   `(list, idx)` pair: one dispatch does bounds-check + advance + push-element
   (else pop the pair + jump past the loop). Replaced the
   `LOAD/LEN/LT/JUMP_IF_FALSE/INDEX/increment` sequence (and retired
   `JUMP_IF_FALSE`, which only the loop used). The iterator lives on the operand
   stack, so `frame_return` rewinds `sp` to the frame's `stack_base` to discard
   it cleanly on a `return` from inside a loop. → loop compute **0.72× → 1.05×**.
2. **Frame locals from a LIFO bump region in `vm_state`** (not `calloc`-per-call).
   Note: *not* the per-scheduler scratch arena (#1) — that is slice-reset and
   would be invalidated when a VM-task sleeps and the slice ends; the resumable
   VM holds frame locals across a `sleep`, so they live in the (sleep-persistent)
   `vm_state` instead. → loop compute **1.05× → 1.21×**.

Net: the VM is now a strict win on compute (straight-line ~1.3×, loop+call
~1.2×) and ~tied on the engine-bound run-rate / spawn-join paths. Re-run
`bench_lang_eval` after further VM changes to guard the crossover.

`vm.c` is exempt from clang-tidy's cognitive-complexity / function-size checks
(`NOLINTBEGIN/END`): the dispatch loop is intentionally one flat switch — that
*is* the fast path — so the readability heuristic is the wrong tool here. The
bug-finding checks (bugprone-* / clang-analyzer-*) still apply.

**Further VM speedups (not yet done), in rough order of payoff:**
- **Accumulator (one-register) machine.** The VM is a pure stack machine today;
  threading a single accumulator register through the dispatch (the top operand
  lives in a local/register instead of being pushed/popped every op) removes a
  large fraction of stack traffic and is typically **~1.3× faster**. The bigger
  rewrite of the two, but the highest-leverage single change.
- **"Poor man's JIT" via superinstructions.** Profile real bytecode (statically
  or with execution counts), find the hottest adjacent opcode pairs/triples, and
  emit fused **superinstructions** for them (e.g. `LOAD;ADD` → `LOAD_ADD`,
  `POP;ADD` → `POP_ADD`, `CONST;ADD` → `ADD_CONST`) — one dispatch instead of
  N, cutting the interpreter's per-op dispatch overhead without a native
  backend. A peephole pass over the chunk after compilation generates them; the
  set can be tuned from `bench_lang_eval` / real programs. Composes with the
  accumulator design. (The `INSTR`-table generator above keeps the
  enum/decoder/dispatch for a growing opcode set in sync as these are added.)
(The `INSTR` pattern is yet another multi-context X-macro scheme — same family as
the `xxx`/cscript ones in the "not salvaged" table — but here it's narrowly
scoped to one VM's opcode set, which is exactly where that pattern pays off.)

## 11. Resource model with REST-style verb dispatch (vision)

**Source:** `../meta-bcode/src/cloud_c/features/{get,put,post,patch,delete,head}.h`
and `types/{entry,property,task}.h`; persistence sketched in
`plugins/core/journal/`.

The `cloud_c` runtime framed a task as an **addressable resource**: a task type
declares which HTTP-style verbs it answers (`CC_TASK_HAS_PUT`, …), and the engine
dispatches an incoming request to the matching verb entry point
(`GET`/`PUT`/`POST`/`PATCH`/`DELETE`/`HEAD`) much like a REST handler, over a store
of entries and properties reached through named endpoints. It's a genuinely
different composition model from both mailbox messaging and the dataflow ports
(item 4): the runtime as a queryable, mutable resource tree with verb semantics —
a natural fit for the "cloud" framing the whole lineage keeps reaching for.

The same request/response shape recurs in `old/cloudc` as a **method-object**:
its `continuation` is `{callback, response, status}` where `cc_eval` invokes the
callback and `cc_continuation_del(self, &response, request)` is the verb-keyed
entry point — i.e. *not* a first-class (call/cc) continuation, but the same
"object answers a request, yields a response + status" dispatch as the REST verbs
here. Two prototypes converging on the model is the signal worth recording.

**Runtime introspection** (`OptiPlex/cheerleader`, 2020). Its object system
generates per-type **method-name and property-name tables**
(`cl_obj_all_method_names[type][]`, `cl_obj_method_ix(self, name)`) so code can look
up a method or property on an object *by name at runtime* — reflection, which pairs
naturally with the offset-addressed properties above: a `GET`/`SET` signal that
carries a property *name* resolves through the introspection table to an offset.
cheerleader also modelled **OS resources as typed objects** — `file`, `mmap`,
`process`, `thread`, `session`, `mainloop` — i.e. the resource tree extends past
in-process state to kernel resources. Velo has none of this reflection today; it is
the piece a scriptable/REST-addressable `domain.velo` would need to expose tasks
generically.

**Fullest realisation — `old-threadmill2` (2024).** Its `tasks/signals.h` +
`tasks/runlevels.h` are the most complete take, and they make the model concrete:
a task receives a **"signal"** whose type *is* an HTTP verb —
`T_GET`/`HEAD`/`POST`/`PUT`/`DELETE`/`CONNECT`/`OPTIONS`/`TRACE`/`PATCH`, plus
`META`/`EMIT`/`*_PROPERTY` — dispatched into the task's coroutine via a
computed-goto `signal_labels[]` table gated by a per-task `signal_mask` of the
verbs it implements. Two details worth stealing regardless of the REST framing:
(1) **offset-addressed properties** — task-local fields are reached by `offsetof`
into the frame, with name→offset reflection (`META`/`NAMED_PROPERTY`) and a
**CAS-atomic** set that returns `SIGNAL_CONFLICT` on contention; and (2) a
**runlevel lifecycle** (`UNINITIALIZED → INIT → RUN → TERMINATE → DESTROY`) with a
terminate phase that drains/finalises properties, blocking cooperatively while it
does. It predates meta-bcode and is built on the same computed-goto + Boost.PP
machinery Velo rejects — so, again: take the model and the property/lifecycle
ideas, leave the macros.

**Status:** vision, for `domain.velo` / a future networked Velo — not near-term,
and explicitly *not* via meta-bcode's implementation, which is built on the
context-macro feature system Velo rejects (see the table). Take the **model**
(resources + verbs + endpoints), leave the machinery. Note that the companion
**journal/WAL** for persisting those resources was only a stub
(`plugins/core/journal/module.h` is a name and nothing more) and the
**priority ready queue** (`plugins/core/ready_queue_priority.h`) was likewise
barely started — both are intent markers, not designs.

## 13. `metascript` — the `domain.velo` compiler ancestor

**Source:** `../Projects/Projects/{III,IV}/metascript`. This is the most directly
relevant prototype in the whole archive to Velo's *stated* future: `docs/domain.velo`
sketches a Python-like async language (`async task`, `spawn … inside Domain()`,
`with Domain() as …`, `time.sleep(50ms)` → "zero-syscall io_uring timeout yield").
`metascript` is two generations of the **compiler technology** that would build it.

- **III — a DSL that generates C.** A `.ms` source declares `defclass "name" :
  "Interface", "Base" { … }` with typed `public`/`static`/`thread_local`
  properties, `method "ret" "name"("args") @ …raw C… @`, `construct`/`finalize`
  blocks, and — the interesting part — **statecharts**: `state`, `event`,
  `transition` as first-class class members (UML-style, with regions, entry/exit
  actions, pre/post-order traversal). The pipeline is **parser (`lex.yy.c`) → AST /
  model → C codegen templates** (`model_*.h`: `SET_VAR`/`APPENDF` emitting `.c`/`.h`
  text), and it is roughly self-hosted — the compiler's own AST types (`class`,
  `state`, `enum`, …) are themselves written in `.ms`. A standard interface library
  ships alongside (`Iallocator`, `Ifinalizable`, `Iduplicatable`, `Iiterable`,
  `Iserializable`, `Ijson`, `Isortable`), with `Ifinalizable`/`Iduplicatable`
  auto-mixed into every class — RAII-style lifecycle protocols.
- **IV — a C-superset transpiler.** Reframed as **extending C itself**: a real C
  grammar (`y.tab.c`/`lex.yy.c`), an AST (`ast.h`, `ast-print`, `ast-name`,
  `ast-is-reducable`) and **meta-extensions** that rewrite the AST down to plain C.
  The worked example is `_Lambda` (`C/extensions/lambda_function.h`): a `TRANSLATE`
  rule does **lambda-lifting** — hoists the lambda body to a fresh top-level
  function and replaces the expression with its name (closure conversion).
- **`Projects/Projects/Lisp` — the cleanest demonstration, and the proof.** A third
  (mis-named) generation with a C-like surface syntax and a real **flex/bison
  grammar** (`meta-script.l`/`.y`): `defclass circle (rotation) { private: int x; }`
  plus statechart blocks — `events { registered "int"; timeout; }`,
  `states { unregistered enter:"…" exit:"…"; }`,
  `transitions { unregistered: registered guard:"…" => normal action:"…"; }`. Its
  `ast-code-gen-fsm.h` makes the lowering concrete and **proves the claim below**: a
  statechart class generates exactly (1) a **state enum** (`…_STATE_<name>`), (2) an
  **event-type enum + tagged-union `struct …_event { type; union {…} data; }`**, and
  (3) a guarded transition dispatch. Its `TODO` lists the next step as an "**event
  queue for async messaging**." That is Velo's task model rediscovered from the
  language side: state enum = coroutine resume points, event tagged-union = a
  **mailbox message**, transitions = the `run_fn` dispatch, event queue = the
  **mailbox**.

**Why it matters to Velo:** `domain.velo` is the *language*; `metascript` is the
proven *implementation strategy* for lowering a high-level language to C — and the
fit is unusually tight. Velo's tasks are **stackless coroutines, i.e. state
machines**, so metascript's `state`/`event`/`transition` model is a natural surface
that lowers directly onto coroutine yield/dispatch; `domain.velo`'s `Domain()`
supervision scope is the structured-concurrency nursery of item 9 at language level;
and a class's `construct`/`finalize` + `Ifinalizable` is exactly the
runlevel/property lifecycle of item 11. The two backend options are already both in
this doc: **generate C** (metascript's path) or **lower to a bytecode VM**
(item 10's `INSTR` generator) — `domain.velo`'s `time.sleep(50ms) → io_uring` line shows
the intended primitive is a Velo task op either way.

**The two-track synthesis.** `Projects/Projects/metascript` is the canonical
standalone repo (III / Lisp are reorganised iterations of it; `ms-2`/`ms-copy` are
successive generations of its generated C runtime). The decisive observation across
all of them: **the metascript track never grew a concurrency runtime** — no
`coroutine`/`task`/`async`/`mailbox` appears in any `.ms` file, and its `TODO` is
entirely structure (hierarchical state machines with regions and auto/self
transitions, an "event queue," a type system, JSON, owned/unowned memory). So the
whole archive ran on **two parallel tracks**: *metascript* built the
structure/statechart/codegen side expecting a runtime underneath, while
*threadmill → cloudc* (items 1–12) built the coroutine/scheduler/mailbox runtime.
`domain.velo` is exactly where they converge — metascript's statechart-plus-event-
queue surface lowering onto Velo's coroutine-plus-mailbox runtime. That convergence
is the through-line of this entire document.

The convergence was, in fact, *attempted once already*: `OptiPlex/cheerleader`
(2020) is the fullest early synthesis — a single codebase that put a CL-flavoured
object system (FSM, GC, runtime **introspection**) next to a **messaging/component**
actor runtime on a **libev** event loop, with OS resources (`file`/`mmap`/`process`/
`thread`/`session`/`mainloop`) as typed objects, all code-generated (an X-macro
`TYPE(...)` spec expanded through template-fill passes and pretty-printed with
`indent` — the *other* codegen style to metascript's parser→AST). Its README even
named Common Lisp **conditions** as a goal (though the actual `conditions.h` only got
as far as a fatal-abort macro — aspiration, not implementation). cheerleader shows
the unified vision predates the split into separate metascript and threadmill trees;
`domain.velo` is the deliberate return to it.

**Status:** vision / reference — the compiler-architecture reference to revisit when
`domain.velo` moves from sketch to implementation. Take the **architecture** (parser
→ AST → lowering, statecharts-as-coroutines, lambda-lifting for closures), not the
code: it leans on the same Boost.PP/codegen-template machinery Velo rejects, and
IV's stray `node/node_modules` is an abandoned JS-tooling detour to ignore.

## 16. Task priorities + cooperative watchdog — the preemption analogue

> **gitea #78** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

> **Status: MOSTLY DONE** — priority bands, per-task `cpu_ns` and the slice-budget watchdog shipped; auto-quarantine of a repeatedly-overrunning task remains (below).
> (P2): each slice's wall time charged to the running task's `cpu_ns` (the #15
> clock), in `ps`/`proc` (header budget bumped 128→136); and a cooperative
> slice-overrun watchdog (P3): a completed slice over
> `VELO_CONFIG_SLICE_BUDGET_NS` bumps the task's saturating `overruns` count and
> logs a warning — detection/observability only, since a stackless coroutine
> cannot be preempted (a never-returning `run_fn` still hangs its core).
> Auto-quarantine of a repeat offender is a possible future escalation. See
> [`docs/scheduling.md`](scheduling.md).

The scheduler is **round-robin only**: an O(1) ready queue with a `quantum` knob but
no preemption, no priorities, and no fairness accounting. A task that never yields
**starves its whole core**, and latency-sensitive work cannot jump ahead of bulk
work. Linux answers this with CFS/EEVDF fairness, `nice`, RT classes, and full
preemption — none of which map directly onto **stackless** coroutines (you cannot
forcibly suspend one mid-C-function).

The realistic, cooperative analogues:
- **Priorities** — a small number of priority bands (multiple ready queues, or
  weighted draw) so latency-sensitive tasks run first; optional aging to avoid
  starvation.
- **Per-task CPU-time accounting** — charge each slice to the running task (needs the
  #15 clock), exposed via `ps`/`proc`.
- **Cooperative watchdog** — detect a task that overruns a slice budget and
  flag/log/quarantine it (you cannot force-kill it, but you can surface the runaway
  and stop scheduling it). Depends on #15 for the timing.

Touches `scheduler` (ready-queue structure) and the engine tick; the priority field
lives in the task header. A measured step short of true preemption, which a stackless
cooperative runtime cannot offer.

## 18. Capability-based task security model — object-capabilities scoped to the supervision tree

> **Status: vision / not started.** This is a *forward-looking* item, not one
> salvaged from the archive. It exists because designing a `permissions` field for
> the task info-query seam (#8) surfaced a category error: a `uint32_t permissions`
> bitset declared inside `VELO_TASK_INFO` is a **self-declaration** — the task
> authors its own grant, so a hostile task just sets every bit. "Enforcing" a
> self-declaration adds the *appearance* of security without the substance. Even
> the existing `io` manifest is a **discipline/lint** check (it catches a task
> waiting on a mode it forgot to declare), not a defence against malicious code.
> Real task security is a subsystem, not a field — this is its design.

**Goal: be better than the best today — on one specific axis.** The reference
points are Deno's permission flags (`--allow-net`/`--allow-read`), the
WASI/component-model capability handles, seL4/Fuchsia unforgeable handles,
Erlang's process isolation, and CHERI hardware capabilities. Each gets something
right; the aim here is *not* to out-isolate seL4 or CHERI (their strength is
verified/hardware *isolation* — a complementary layer §18 explicitly does not
provide), but to beat them all on **authority lifetime**: none ties a
capability's lifetime to *structured concurrency*. Velo can, because it already
has the supervision tree.

**Thesis: object-capability (ocap) security scoped to Velo's supervision tree.**
Combine *no ambient authority* (every authority is an unforgeable, explicitly
passed handle) with structured concurrency, so authority is minted, attenuated,
delegated, and **revoked along nursery/supervisor edges**, with its lifetime tied
to task scope (RAII-for-authority).

Each building block maps onto a seam Velo already has:

- **Unforgeable capabilities** (`velo_cap_t`) — a typed handle (a slot + generation
  scheme into a per-domain capability table, in the spirit of QSBR's per-domain
  epoch counter, though anti-forgery handle generations would be new) that cannot
  be forged from an integer; the generation defeats use-after-revoke. Held in the
  task header, never globally reachable.
- **No ambient authority** — resource APIs (`velo_fs_*`, `velo_net_*`,
  `velo_clock_*`, `velo_env_*`, even sending to another task) take a `velo_cap_t`
  and check it; a resource is *unnameable* except through a held capability.
  Enforced **structurally**: raw syscalls are confined to a new `cap`-gated layer.
  Note this needs a *new* guard — the existing `-Werror=missing-prototypes`
  per-target linkage only fails *upward Velo-symbol* references; it cannot keep
  libc syscalls (`open`/`socket`/…) out of a higher layer, since those symbols
  resolve everywhere. So confinement requires a new lint in the spirit of that
  guard (a banned-direct-libc / wrapper-only-allowlist rule on layers above the
  `cap` gate), not a repurposing of the linkage guard.
- **The supervision tree is the authority graph** — the host grants the *root*
  task its initial capability set once (the only ambient grant, made at the top,
  Deno-flag-like); a parent then delegates an **attenuated subset** to each child
  at spawn (`velo_nursery_spawn_with_caps`). A parent can never grant more than it
  holds (monotone attenuation), so authority only narrows downward and the tree is
  auditable by construction.
- **Manifest ↔ grant reconciliation** — the info-seam's advisory `requested_caps`
  (the demoted permissions field) is the child's *request*; the grantor reconciles
  it against what it is willing and able to delegate and mints exactly that. This
  gives build-time auditability (read the manifests) **and** runtime unforgeable
  enforcement (held handles), and resolves the "self-declaration isn't security"
  problem cleanly: the manifest is *input to* the grant decision, never the
  enforcement.
- **Lifetime = scope (RAII for authority)** — capabilities delegated into a
  nursery are revoked when the scope ends (normal drain, `velo_nursery_cancel`, or
  task terminate) by bumping the table generation, so any lingering handle a child
  (or a captured continuation) still holds goes inert atomically. This joins the
  existing **termination-cleanup invariant** cancel set — the same mechanism that
  already auto-cancels a terminated task's timer/fd registrations.
- **Restart re-mints** — when a supervisor restarts a child, the old instance's
  capabilities are revoked and the fresh instance is minted new handles, so
  authority cannot leak across a restart boundary (mirrors the supervisor's
  reverse-order shutdown + re-create machine).
- **Capability passing over the bus** — capabilities are first-class transferable
  values in mailbox messages (Fuchsia handle-transfer / WASI resource-handle
  style); the bus re-homes the handle into the receiver's domain table. This
  enables least-authority wiring between siblings with no global registry.
- **Audit & introspection** — because the authority graph *is* the supervision
  tree, `ps`/`proc` can surface each task's held capabilities and their provenance
  (who delegated them), backed by a mint/delegate/revoke audit log. (This is where
  the deferred "surface optional info-seam metadata in `proc`" follow-up
  reconnects.)

**Honest threat model — authority is not isolation.** The ocap layer confines
over-reaching or buggy *trusted* tasks (least authority, bounded blast radius) and
gives *semi-trusted* plugins (#8) a minimal, declared authority set. It does
**not**, on its own, contain fully hostile *native* code sharing the address
space: a C `.so` can bypass the capability API with raw syscalls or memory pokes.
Containing hostile code needs an **isolation complement** — seccomp-bpf /
namespaces, an out-of-process plugin host, or a memory-safe execution tier (#10
bytecode VM, or #13 `domain.velo` lowered to a safe target), and it is in that
safe tier that ocap becomes airtight. ocap is the *authority* layer; it composes
with, but does not replace, an *isolation* layer.

**Phasing** (each lands behind tests, Velo's way):

1. **P1 — capability core.** `velo_cap_t` + a per-domain capability table
   (slot + generation, unforgeable), with mint / attenuate / revoke, held in the
   task header. Pure mechanism + tests, no resource wiring. (S–M)
2. **P2 — no-ambient resource gateway.** Route one resource class (filesystem,
   building on the `io.h` fd-readiness boundary) through capabilities; confine the
   raw syscalls to the `cap` layer; check the held capability at the boundary.
   Proves the model end to end on one resource. (M)
3. **P3 — scope integration.** `velo_nursery_spawn_with_caps` (attenuating
   delegation) + revoke-on-scope-end wired into the termination-cleanup invariant
   and supervisor restart. The structured-concurrency differentiator. (M)
4. **P4 — manifest reconciliation.** Wire the info-seam advisory `requested_caps`
   as the grant request; the parent / `.so` loader reconciles it and mints.
   Connects #8. (S–M)
5. **P5 — capability passing** over the message bus + `ps`/`proc` audit
   surfacing. (M)
6. **P6 (stretch) — DIFC labels** on messages/capabilities for data-flow control
   (HiStar/Flume-style non-interference) + the **isolation complement** above. (L+)

**Relationships:** gates a *trustworthy* #8 (loading third-party tasks safely);
the authority graph is the #9 nursery / #17 supervisor tree; #11's resource model
becomes capability-gated; #12's `io` boundary is the gateway precedent; the
hostile-code gap is closed by the #10/#13 safe-execution tier.

## 20. Task serialization / deserialization — snapshot, persist, and migrate live tasks

> **Status: vision / not started.** Forward-looking like #18/#19, with one real
> thread back to the archive: #11's resource model sketched a **journal/WAL** for
> persisting resources (`plugins/core/journal/` — a stub, name only), and
> `old-threadmill2`'s **offset-addressed named properties** are a
> serialization-friendly state representation (walk the property table → bytes).
> Neither was built; this item is the design Velo's own stackless model makes
> unusually tractable.

**The key insight: stackless coroutines are *more* serializable, not less.** A
serialized task is a snapshot of its in-flight state that can be written to bytes
and later restored to a running task — for persistence (a durable task survives a
restart), **migration** (move a task to another scheduler, process, or host), live
upgrade, checkpoint/replay debugging, and fault-tolerant restart that preserves
progress. The usual blocker is the **native call stack**: a thread or stackful
coroutine parked mid-function has live state spread across machine registers and a
C stack you cannot portably capture. Velo has none of that — a parked task's
entire state is **explicit data in the task struct**: the resume point is a small
`user_state` integer (the `switch`-based `VELO_TASK_YIELD_RESUME` dispatch, *not* a
label address), the working state lives in typed embedded stacks
(`*_base`/`*_top`/`*_max`) and named fields, and there is nothing on the C stack
across a yield. That is exactly the state a serializer can walk. **Velo's stackless
choice, made for simplicity, turns out to be the enabler here** — and it is a
concrete second reason not to adopt computed-goto resume (#5): a label address is
neither portable nor serializable, whereas the resume-point *integer* is both.

**What's in a task's state, easy to hard:**

- **Trivially serializable** — the resume-point int, scalar fields, and embedded
  stacks holding plain data (the JSON parser's `state_*` stacks, for instance).
- **Needs a per-type hook** — heap buffers the task `malloc`'d and owns: only the
  concrete task type knows their size and layout, so serialization is **opt-in per
  task type** with a `serialize`/`deserialize` callback pair (the same
  per-concrete-type knowledge `VELO_CONTAINER_OF` already relies on).
- **Needs relocation** — any pointer that isn't self-contained: cross-task
  references (a parked nursery child's `report_to` owner id is already an *id*, the
  right shape; a raw `velo_task_header_t *` is not), pending **mailbox** payloads
  (messaging tier), references into shared structures (`ref.h` handles, ptrie
  roots), and **capabilities** (#18) — a `velo_cap_t` is a slot+generation into a
  domain table and *must not* be serialized as a raw handle; on restore it has to be
  **re-minted/re-granted** by the grantor, exactly mirroring how a supervisor
  re-mints caps across a restart.
- **The `run_fn` itself** — a raw function pointer is not stable across processes or
  builds, so a snapshot stores a **stable task type id**, and restore maps that id
  back to the registered `run_fn` (a type registry, parallel to the #8 plugin
  catalogue).

**The `VELO_TASK_INFO` opt-in.** A task declares serialization support directly in
its info record — the natural home, since the info-seam is the "every task
self-describes" mechanism and is **append-only extensible** (designated
initializers spliced through the macro's trailing `...`, `struct_bytes` the
forward-compat marker, joining the recently added `requested_caps` / `min_velo` /
stability fields). Add an appended field, e.g.:

```c
VELO_TASK_INFO(1, 0, 0, "json.parser", "streaming JSON",
               .serde = &(velo_task_serde_t){
                   .type_id        = VELO_TASK_TYPE_ID("velo.json.parser"),
                   .schema_version = 3,
                   .serialize      = json_serialize,
                   .deserialize    = json_deserialize});
```

A task that does **not** support it simply omits `.serde` (the field stays NULL),
and `velo_task_is_serializable(task)` — queried over the existing
`VELO_TASK_STATUS_INFO` seam — reports false. The record carries:

- a **stable `type_id`** (a compile-time hash of a reverse-DNS-style type name, not
  the function pointer) so a snapshot is self-describing and restore can find the
  right `run_fn`;
- a **`schema_version`** — the on-wire layout version of *this task's* serialized
  state, bumped whenever the struct layout changes. On `deserialize` the runtime
  reconciles the snapshot's `schema_version` against the task type's current one and
  accepts / migrates / rejects — the same version-negotiation spirit as the
  `min_velo` ABI floor and `velo_task_abi_compatible`, applied to task *state*
  instead of the ABI;
- the **`serialize`/`deserialize`** hooks themselves (or they could answer over a
  new `VELO_TASK_STATUS_SERIALIZE` entry case, parallel to the `INFO` case — to be
  decided; the hook-pointer form is simpler to start).

**Why Velo wants it.** It unlocks the durability and mobility every "cloud" framing
in the lineage reached for: persist a long-running task across a restart,
**migrate** a task off a draining scheduler or across a socket to another host (the
networked direction #11/#12 point at), live-upgrade a task type by snapshotting
under the old code and restoring under the new, and turn a supervisor restart (#17)
into a *stateful* restore rather than a cold re-create. It is also the persistence
half of #11's resource model — the journal/WAL stub made real, with offset-addressed
properties one concrete serialization representation.

**Shape if pursued** (`core` framework + per-type hooks):

1. **P1 — self-contained snapshot.** A serializer that walks the base header
   (resume point, scalars) + plain-data embedded stacks into a versioned byte
   buffer, with `type_id` + `schema_version` framing, and restores it onto a fresh
   task of that type. Covers tasks with no heap/pointer state (start with a parser).
   Type-id registry + the `VELO_TASK_INFO` `.serde` field. (M)
2. **P2 — per-type hooks for heap state.** The `serialize`/`deserialize` callbacks
   for tasks owning heap buffers; mailbox-payload snapshotting for the messaging
   tier. (M)
3. **P3 — reference relocation.** A handle/relocation table so cross-task ids, `ref`
   handles, and shared-structure references survive a round-trip; integrate with the
   termination-cleanup invariant for half-restored tasks. (L)
4. **P4 — capabilities + migration.** Re-mint capabilities (#18) on restore rather
   than serialize raw handles; cross-scheduler and cross-process/host migration over
   the bus / a socket. (L)

**Relationships:** extends the #8 info-seam with the `.serde` field and a task-type
registry (the catalogue's serialization-aware sibling); pairs with #18 — caps are
**re-minted, never serialized**; relocates #19 future / #9 nursery cross-task
references by id; is the persistence realisation of #11's journal + offset-addressed
properties; makes #17 supervisor restart *stateful* and #12-style migration
possible; and is a second, independent argument against computed-goto resume (#5),
since only the integer resume-point is serializable. The stackless task model
(CLAUDE.md) is what makes the whole thing tractable.

**Status:** vision-level and large, but the *foundation* (P1 — snapshot/restore of
self-contained stackless tasks) builds only on today's task model and the info-seam,
and could land independently; the airtight form (cross-reference relocation,
capability re-minting, live migration) depends on #18 and the networked path, so it
matures alongside them.

## 21. Task migration — move a serialized task to another running Velo server

> **Status: vision / not started.** Forward-looking, and the furthest-off item
> here. Its archive thread is the **"cloud" through-line itself** — the whole
> lineage reached for distributed servers (`ideariihi`'s founding socket
> source/sink vision, `old-threadmill2`'s tasks-as-addressable-resources, the ITC
> connection lifecycle of #4) — but no prototype ever moved a live task between
> two processes. `old-cloud-c`'s **synchros** ("run this on the task's owner
> scheduler") are the same-process seed of the routing idea; #11's
> resource-addressing is the seed of location-transparent naming. This is the
> design that finally builds it.

**Distinct from #20 — codec vs. protocol.** #20 turns one task's state into bytes
and restores it; that is the *payload*. **#21 is the end-to-end act of moving a
*live, running* task from one engine to another running engine** — a separate
process, possibly on another host — **without ever duplicating it or losing it.**
The serialization codec is necessary but is the easy half; migration is the
*distributed handoff* around it: quiesce, transport, admission, placement,
reference re-binding, atomic cutover, and addressing. It is the layer that turns
Velo from a multi-core runtime into a **distributed** one.

**The handoff, end to end.** Two Velo servers are running and connected (over
`ipc.c`'s length-prefixed AF_UNIX framing same-host, or TCP cross-host once #12's
IO layer carries it). To move task T from source S to destination D:

1. **Quiesce T at a yield boundary.** A stackless task can only be snapshotted
   *between* slices, never mid-`run_fn` — so S marks T *migrating*, stops
   scheduling it, and waits for it to be parked (this is exactly why the stackless
   model makes migration tractable: there is a clean, frequent, well-defined freeze
   point with no native stack in flight).
2. **Serialize** T's state into a wire frame via #20 (`type_id` + `schema_version`
   + body).
3. **Transport** the frame to D over the connection.
4. **Admit + place.** D validates before accepting: is T's `type_id` **registered**
   here? Is the snapshot's `schema_version` / built-against Velo version
   **compatible** (the #20 reconciliation + #8's `min_velo` / `velo_task_abi_compatible`
   ABI floor)? Does policy/capacity accept the task? If so D **places** it on one of
   its schedulers (load-balanced, like work-stealing picks a victim) and
   deserializes T onto a fresh task there.
5. **Atomic two-phase cutover** — the load-bearing distributed-systems problem. T
   must end up running on **exactly one** engine. A commit protocol: S freezes and
   sends; D admits, restores, and **acks "admitted + running"**; only then does S
   **destroy** its copy (commit). On ack-timeout or D-reject, S **resumes** its own
   copy (abort). Neither duplication (running on both) nor loss (running on neither)
   is permitted — a distributed-transaction-flavoured handoff, not a fire-and-forget
   send.
6. **Re-bind references + redirect in-flight messages** — the part that makes the
   *general* case hard (see below).

**The hard problems beyond the codec:**

- **Addressing / location transparency.** A task id today is *scheduler-local* (a
  registry slot). Cross-engine, a task needs a **location-independent address** (an
  engine-qualified id, or a stable name resolved through a directory) so senders
  still reach it after it moves, and so a forwarder knows where "there" is. This is
  #11's resource-addressing applied to live tasks: address by name, not by pointer.
- **Reference re-binding.** T's references to *other* tasks/mailboxes/futures/caps
  don't exist on D. Three escalating answers: (a) migrate only **self-contained**
  tasks first; (b) migrate a whole **scope as a unit** — a nursery (#9) or
  supervisor subtree (#17) moves together, so intra-scope references stay
  intra-scope; (c) leave a **forwarding stub** on S that relays messages to T's new
  home (actor-model location transparency / Erlang-distribution forwarding
  pointers) until senders learn the new address. **Capabilities are never shipped
  as raw handles** — D's grantor **re-mints** them on arrival (#18), exactly as a
  supervisor re-mints across a restart.
- **In-flight messages.** Mail already queued to T on S, and messages sent during
  the cutover window, must be **drained into the snapshot, buffered-and-forwarded,
  or bounced** to the new address — without reordering or loss. The migration
  protocol owns this window.
- **Host-pinned resources.** A task holding an open fd/socket (an `io.h` waiter)
  cannot migrate as-is — the fd is meaningless on D. So *migratable* ⊂
  *serializable*: a task is migratable only if it holds no host-bound resource (or
  can re-acquire it on D). This is a stricter predicate than #20's
  `velo_task_is_serializable` — worth a distinct `migratable` policy bit (the one
  small `VELO_TASK_INFO` angle #21 adds on top of #20's `.serde`).

**Why Velo wants it.** It is the realization of the "cloud" framing every prototype
reached for, and the operational payoffs are concrete: **drain a node for
maintenance** by live-migrating its tasks off before shutdown; **rebalance load**
across hosts; move a task **closer to its data or its socket peer** (locality);
**scale out** by migrating work onto a freshly joined server. Migration is what
makes a fleet of Velo engines behave like one elastic runtime.

**Shape if pursued** (a new distributed layer over `core` + the executable; the
protocol lives near `ipc.c` / the shell client/server split, which already models
two engines talking):

1. **P1 — same-host, self-contained, two-phase.** Migrate a self-contained task
   between two local processes over AF_UNIX: a migration frame (#20 body + framing),
   a type-id registry check on D, placement on a D scheduler, and the
   freeze→send→ack→commit/abort handoff. The proof of exactly-once. (L)
2. **P2 — cross-host.** Carry the same protocol over TCP (needs #12's IO for the
   socket), with version/ABI negotiation at connect. (M)
3. **P3 — location-transparent addressing + forwarding stubs.** Engine-qualified
   addresses + a forwarder on the source so non-self-contained tasks and senders
   survive a move; in-flight-message redirect. (L)
4. **P4 — whole-scope migration + caps.** Move a nursery/supervisor subtree (#9/#17)
   as a unit; re-mint capabilities (#18) on D. (L)
5. **P5 — policy-driven auto-migration.** Drain-on-shutdown, load-rebalance, and
   locality policies decide *when* to migrate, not just *how*. (M)

**Relationships:** the payload codec is #20 (this is its headline use case); the
transport is `ipc.c` + #12, over the same client/server seam #14's shell already
uses; addressing is #11's resource-naming applied to live tasks; the routing idea
descends from `old-cloud-c`'s synchros; whole-subtree moves use the #9 nursery /
#17 supervisor scopes; capabilities are **re-minted on the destination** (#18),
never serialized; and the whole thing is the founding "cloud" vision (items 4, 8,
11, 12) finally made concrete.

**Status:** the most speculative and furthest-off item in this document — a
distributed-systems subsystem, not a runtime feature. But P1 (same-host,
self-contained, exactly-once) is a tractable proof-of-concept the moment #20's
codec exists, and it is the capstone the entire lineage's "cloud" ambition points
at.

## 25. `@extern` — C FFI (Tier 4 of the `@` meta layer)

> **gitea #79** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

> **RESOLVED by gitea #79** (2026-09-24, f0c7d9a9): the last remainder — a bodied `@extern task` — is now a compile error in `check_task`, not a silently inert decorator.

> **Status: Phase 1 SHIPPED 2026-07-15** (opaque handles + blocking foreign
> functions; both backends run it — real parity). Four slices, each reviewed +
> committed: `cc066b3` the attribute surface + the first keyword-key column;
> `732d0e4` the front end accepts `@extern` (both backends refuse); `ebca606`
> the C backend lowers it; `68b48a0` the VM runs it via libffi. Phases 2 (native
> structs) and 3 (`coroutine=True`) below are **not started**. The continuation
> of the `@` meta layer (§23): Tiers 1 (introspection) and 3 (`@fields`/`@for`
> reflection + `@derive`) shipped; this is Tier 4. `@extern` was the **first**
> attribute to consume a keyword argument (the grammar was built ahead of it).

**What it is.** A foreign-function interface: call C from `domain.velo`. One
unified decorator, `@extern[header="…", name="…", lib="…"]`, whose meaning is
**inferred by what it decorates** (no dotted `@extern.struct`/`@extern.func`, no
new `fn` keyword — `task` already *is* the callable keyword). `header=` is the C
header to `#include`, `name=` the C symbol (may differ from the velo name),
`lib=` the shared library.

**The load-bearing decision — both backends *run* an extern program.** Every
other feature is pinned by VM ↔ C-codegen parity, and `@extern` is the first
that strains it: the C backend emits `#include "img.h"` + a direct call, but the
bytecode VM has no C symbol to call. The chosen resolution (the harder one, over
declaring a C-only asymmetry) is that **the VM calls C via libffi at runtime**,
resolving the symbol through the existing cross-platform `velo_dynlib_open(lib)` /
`velo_dynlib_symbol(name)` shim. So both backends genuinely execute the program;
the only divergence is *when* a bad symbol fails (VM: runtime; C: link time). This
is the concrete feature that finally forces the parked `@target` question (§23) —
a genuinely backend-divergent construct.

**Invariant guard — the opaque handle is not boxing.** An opaque handle is the
sanctioned `void *`-style **static** escape hatch CLAUDE.md anticipates:
statically typed as its named extern type, runtime rep a bare pointer riding the
existing struct-pointer value slot (VM value stays 16 B), **no tag / no box**.

### Phase 1 — opaque handles + blocking extern functions

```velo
@extern[header="image_lib.h", name="C_ImageMeta"]
struct ImageMetaHandle                          # opaque: no body

@extern[header="image_lib.h", name="create_meta", lib="libimage.so"]
task create_meta(w: int, h: int) -> ImageMetaHandle
```

- **Grammar** (`meta.c`, `parser.c`): an `@extern` row in `g_attrs` — the first
  keyword-arg consumer (implement the anticipated key-name column: allowed
  `header`/`name`/`lib`, per-site required — a struct rejects `lib`, a C *type*
  is not `dlsym`'d). Positions `META_POS_TASK | META_POS_STRUCT`. A **body-less**
  opaque `struct`, and a **body-less** `task`, each gated to require `@extern`.
- **Checker** (`typecheck.c`): the opaque handle reuses `TY_STRUCT` flagged
  extern-opaque (no new value shape) — passable, storable, `==`/`!=` by identity
  (reuse `EQ_REF`); **forbidden**: field access, `Name(…)` construction,
  `__str__`/`@derive`, deepcopy, `match`. An extern function's boundary types are
  Phase-1-restricted to `int` | opaque-handle | `None` (void return).
- **Guardrail — call-only, not a coroutine.** A plain `@extern task` is a blocking
  `ffi_call` with no task frame / yield point: `spawn`/`await`/message-target are
  rejected. It borrows `task` as "callable," not cooperative semantics.
  (`coroutine=True` in Phase 3 flips this.)
- **Boundary int:** velo `int` → **`int64_t`** / `ffi_type_sint64` (velo int is
  64-bit; zero conversion). Exact widths wait for Phase 2 — a Phase-1 C API must
  accept 64-bit params.
- **VM** (`compiler.c`, `vm.c`): a `VELO_OP_EXTERN_CALL` opcode →
  `velo_dynlib_open(lib)` (cached per lib) → `velo_dynlib_symbol(name)` (cached
  fn ptr) → one `ffi_cif` per fn (`int`→`sint64`, handle→`pointer`) → `ffi_call`
  → marshal the return back. dlopen/dlsym failure raises at runtime.
- **C codegen** (`codegen.c`, gate **and** emitter): a header-collection pass
  emits `#include "<header>"` (dedup) in the prelude; an opaque struct →
  `typedef <c_name> *velo_extern_<Name>;`; an extern call → the direct
  `c_name(args…)`. Gate and emitter get lockstep arms (the §"gate ≠ emitter →
  segfault" rule).
- **Build:** libffi becomes a dependency (option `VELO_EXTERN` gates the feature;
  absent → the checker rejects `@extern` cleanly). Reuse `velo_dynlib` (`-ldl` /
  `LoadLibrary`); note libffi availability on Windows/MSVC.
- **Ownership:** opaque handles are **unmanaged** — the C library owns the memory;
  velo never frees/refcounts. (A future `@extern` destructor hook is out of scope.)
- **Known Phase-1 limitation** (close in the executable slice): an `@extern` on a
  declaration that HAS a body is **inert** — checked/run as an ordinary
  task/struct, the decorator ignored. Harmless while `@extern` is not executable
  (both backends refuse any extern program), but a bodied `@extern` task should
  become an error (a foreign function has no velo body) and a bodied `@extern`
  struct is the Phase-2 native form. Deferred so as not to reorder the
  surface-validation diagnostics (which fire in `velo_lang_meta_check`, after the
  extern checker passes).
- **Pin:** a codegen-parity case that builds a real fixture `.so`, has the VM
  `dlopen` it *and* the generated C link it, and diffs the output — the
  load-bearing proof both backends agree.

### Phase 2 — native / transparent structs

```velo
@extern[header="image_lib.h", name="ImageInfo"]
struct ImageInfo:
    width: u32          # C-compatible low-level storage type (name TBD)
    height: u32
```

Velo emits the **real C layout**, so fields need an **extern-boundary-only** C
fixed-width type vocabulary (legal solely as extern struct-field / extern-fn
param+return types; widen/narrow to velo `int` at the seam — the core language
stays `int`/`float`). **The type names (`i32`/`u32`/…) are deliberately deferred
to Phase 2 design and not final.** Adds libffi aggregate `ffi_type`
(struct-by-value), pointer-to-struct params (`populate_info(info: ImageInfo)`),
and `str` ↔ `char*` marshalling (the `-> str` return).

### Phase 3 — C coroutines (`coroutine=True`)

A cooperative C task, **not** an arbitrary function — you cannot yield out of an
opaque blocking call, so a "C coroutine" is C written against Velo's stackless
task ABI. It **reuses the module system** (the user's choice over a bespoke
contract): the `lib` symbol is resolved as a `velo_module_manifest_t` (via the
dynamic module loader / `velo_module_entry` — the *same* `dlopen` seam as
Phase 1), and `velo_module_spawn` mints it under the caller's nursery, so it is
**spawnable / awaitable / a message target** (flips the Phase-1 guardrail). No
libffi on this path. `coroutine=True` is a bool-valued kwarg (new — keys were
string-valued). The core new machinery is the **typed-arg bridge**: binding typed
velo args + a typed `-> T` return (through the #19 future/`await` path) into the
module factory, which today takes an untyped arg *string*. The VM hosts it inside
a `with Domain()`.

### The recipe (from §23, proven 4× in Tier 1)

Each new compile-time attribute is a `g_attrs` row (`meta.c`) + its meaning in
`typecheck.c` + a misuse matrix in `tests/lang_cases/meta.velo` + a codegen-parity
case — and must answer where it stands, what it folds to, and what the quiet/
abstract-generic pass does (decline, never guess). `@extern` extends the recipe
with its runtime half (libffi + `velo_dynlib`) and the first keyword-arg keys.

## 26. Module namespaces — per-module name mangling (+ dotted access)

> **gitea #80** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

> **Status: ✅ SHIPPED (2026-07-18).** Per-module mangling + dotted access, then
> the follow-up slices 2c–2j (enum-match lowering, function-as-value, both
> aliasing forms, the module-qualified generic suffix, the builtin-name
> collision, dotted protocol/sum types, dotted struct patterns). The flat symbol
> space's three compromises are gone: a program can `import math` and keep its
> own `hypot`, `math`'s helpers can be `_private` (#27), and `math.pi`/`math.e`
> are lowercase again. Per-slice sections + remaining edges are below. The
> original write-up follows for the reasoning.

**What is wrong.** velo's symbol space is **flat**. `merge_program` keeps every
module's declarations (not the modules), and both backends emit one C symbol per
name and resolve a call by **bare name**. Visibility (`ecd7462`) made an
unimported name *unreachable*; it did not make it *absent*. So a carried name
still **occupies** the space:

- a program that imports `math` for anything cannot define its own `task hypot`;
- `math`'s floor/ceil C bindings could not be **private**, only un-imported — velo had no
  privacy marker (they are `_floor`/`_ceil` now, #27);
- `pi`/`e` had to become **`PI`/`E`** (`7fbd74d`). A bare `e` lands in your
  namespace, and `except Err as e` is ordinary velo. Python spells it `math.e`
  and never collides — the lowercase name simply does not transfer to a language
  with no dotted access.

**The mangling half is cheaper than it looks — the machinery already ships.**
Front-end monomorphization (§24) does all of it already, for types:

- it **mints** mangled names (`max__int`, `Box__int`) with `velo_ast_own_text`;
- it **retargets** every call site to them in ONE post-check rewrite pass
  (`tc_call_site_t` / `tc_struct_use_t`), deferred because the clone does not
  exist when the call is checked;
- it keeps **`src_name`** so a diagnostic says `max[int]`, never `max__int`;
- it exempts them from import scope (`velo_ast_visible_from`'s `mono_clone`
  arm — a synthesized name is in no module's source and no import list).

**And the backends never learned any of it.** Codegen emits `velo_user_` +
`text`; the VM's `fn_lookup` matches on `text`. A mangled name flows through
untouched. `math__sin` is that same trick with a module prefix instead of a type
suffix — so the old "would move all five backend lookups" cost is **overstated**:
a rewrite pass makes the mangled name *the* name before a backend ever looks.

**The real work is the SOURCE-LEVEL rule, not the symbol.** Mangling alone still
leaves `from math import hypot` + your own `task hypot` ambiguous — which does a
bare `hypot()` mean? That needs a shadowing rule. **Dotted access** (`import
math` → `math.sin(x)`) is what actually removes the ambiguity, and is the bigger
change: `math.sin` parses as an ATTR on a **value** today, `parse_import` accepts
only `from X import …`, and a module name would have to enter scope as its own
kind of thing (neither a value nor a type).

**Every modern language has this, and the company velo keeps without it is C.**
Rust `std::f64::consts::PI`, Go `math.Pi`, Python `math.pi`, Zig `std.math.pi`,
C++ `std::sin` — all qualify. Nim is the closest precedent AND the sharpest
lesson: its `import` is flat by default too, but `math.sin` is always there as
an escape hatch. velo took the first half without the second.

The argument is in this codebase's own source. C has no namespaces, so velo
hand-mangles EVERY symbol — `velo_lang_native_find`, `velo_ast_visible_from`,
`velo_task_header_init` — namespacing done by hand, in the naming convention,
because the language will not do it. And the C backend already emits a prefix:
every generated symbol is `velo_user_<name>`. Prefix-mangling is not a new idea
here; it is already there, one level too coarse. `velo_user_math__sin` is the
same mechanism with the module included.

**Why it pays.** `math.e` could be lowercase again (Python parity restored); a
module could keep a genuinely private helper; two modules could both export
`parse`. It gates a large standard library — every module added widens the
collision surface, and the workarounds so far have been renames.

**Sequencing.** Mangling first (M, a rewrite-pass change on a proven pattern) is
useful alone: it makes the duplicate-name rule per-module instead of global. But
it is not user-visible without the shadowing rule, so the honest split is
mangling + shadowing as one slice, dotted access as a second.

### Slice 1 — the resolution-site inventory, and what it changes

> Taken 2026-07-17, before writing any code. **The inventory overturned this
> section's own proposal**, so read it before the argument above.

**What breaks the "rewrite pass" plan.** §26 above proposes minting the mangled
name and retargeting references so the mangled name *is* the name before a
backend looks. The inventory says that is the expensive way and a lossy one —
because three things read a decl's `text` and MUST keep seeing the source name:

| # | Site | What a rewrite would do |
|---|---|---|
| 1 | `vm.c:3200` — the entry task is found by `strcmp` against a **C string**; `main.c:478` passes the literal `"main"` (+ 5 more `"main"` literals in codegen) | mangle `main` and the VM finds **no entry point** |
| 2 | `compiler.c:2032` / `codegen.c:6503` — `<task>.__name__` folds the name into a **string the velo program reads**; `tests/lang_cases/parity.velo:1341` asserts on `len(sorter.__name__)` | silently changes a program's **output**, not just its symbols |
| 3 | `typecheck.c:851` — `tn()`, the type renderer, reads `sdecl->text` **directly** and never consults `src_name` | every type-rendered diagnostic and `@typename` prints the mangled name |

§26 claims §24 "keeps `src_name` so a diagnostic says `max[int]`". That holds for
the **sig** path only; the **type** path (`tn`) does not ask. So the rewrite
plan's own precedent is already leakier than advertised.

**The cheaper design: mangle at EMISSION, not in the AST.** `d->text` keeps the
source name, so (1)(2)(3) above need no work at all, there is no rewrite to make
idempotent, and no recording surface to miss a site in. The inventory's two
load-bearing facts:

- **The VM already scopes.** `fn_lookup` (`compiler.c:188`) filters by
  `velo_ast_visible_from(program, cur_mod, decl)`, and the rule (`ast.c:336`) is
  "own module, or something you imported". Two modules declaring `hypot` already
  disambiguate. **The VM likely needs no change.**
- **Codegen does NOT scope.** `find_task_by_name` (`codegen.c:469`),
  `find_struct_by_name` (`:483`), `spawn_target_decl` (`:845`) are pure text
  matches returning the FIRST hit in `items[]`. They are safe today only because
  the loader guarantees the name is unique — the very rule this slice removes.

So the work is: **remove the guarantee, and give codegen the scope it never
needed.** Mangling becomes a property of the emitted symbol
(`velo_user_math___hypot`), not of the tree.

**Decisions taken** (2026-07-17):
- **Only non-main modules mangle** (`mod_id != 0`). Main is the one module
  nobody can import, so it has no one to collide with except imports — which are
  all mangled. It keeps `main` spelled `main`, and a program with **no imports
  emits byte-identical C**, which is what makes "nothing changed" provable.
- **A name you declare and a name you import must not collide — ever.** Not
  "own module wins": there is no precedence, because there is no ambiguity left
  to resolve. `from math import sqrt` + your own `task hypot` is silently yours
  (the motivating case — `hypot` is not in your scope, so nothing collides).
  `from math import hypot` + `task hypot` is an error naming **both** sites. And
  `from math import *` + `task hypot` is an error too — the wildcard is what
  makes it one.

  **The wildcard arm is the sharp end, and it is deliberate.** `from math
  import *` brings 39 names, so it makes all 39 undeclarable — which sounds like
  today's bug wearing a better error message. Two differences make it the right
  call. First, today you cannot fix it AT ALL: even `from math import sqrt`
  refuses your `hypot`. Now the fix is in your hands and the error can say it —
  import explicitly, or rename. Second, the alternative is silent shadowing: your
  `task floor` displaces math's, and NOTHING in the source says so. A wildcard is
  the one import that does not list what it brings, so it is exactly the import
  whose collisions a reader cannot see. Silence is the wrong answer there.

  **`import as` is the escape hatch, and it is why the error is comfortable
  rather than merely strict** (decided 2026-07-17; a later slice). `from math
  import hypot as mhypot` lets you keep BOTH — math's and your own — and says in
  the source which is which. Until it lands, the answer to a collision is rename
  or import explicitly; after it, the answer is a word. Note it is also the
  natural home for the wildcard's escape: nothing aliases a `*`. That is one
  more reason the wildcard's collisions should be loud now rather than resolved
  by a precedence rule we would then have to keep.

  **A LATENT that `import as` must resolve, not just enable — ✅ RESOLVED by
  slice 2g (see below).** A generic struct's C suffix named a struct type
  ARGUMENT by its bare name — `Box[Point]` minted `velo_user_Box___G___Point`
  regardless of which module's `Point`. That was safe only while the collision
  rule (da5d40a) forbade two same-named structs in one scope; `import as` (slice
  2f) broke that assumption by letting two `Point`s coexist, and `import a` +
  `import b` (both with `Point`) already could reach a single module's
  `Box[a.Point]` + `Box[b.Point]` — which then collided on the module-blind
  suffix. Slice 2g carried the module into the suffix (`mangle_ctype_walk`'s
  struct arm now qualifies the argument via `user_name_parts`), so
  `Box[a.Point]` and `Box[b.Point]` are distinct
  (`Box___G___a___M___Point` vs `..._b___M___Point`). It turned out the collision
  was a SILENT broken-C bug for a methodless generic (no checker guard), not the
  clean refusal assumed here.

**Why "always an error" is the CHEAP rule, not the strict one.** `sig_lookup`
(`typecheck.c:2209`) returns the first VISIBLE match in `sigs[]` order. That is
sound today only because the loader's dup reject means at most one can ever
match. Had we picked "own module wins", a wildcard import would make TWO visible
and the winner would be decided by MERGE ORDER — main happens to merge first, so
it would look right while resting on nothing, and every scoped lookup
(`sig_lookup`, `struct_lookup`, `const_lookup`, `enum_lookup`,
`protocol_lookup`, `sum_lookup`) would need an explicit own-module-first pass.
Making a collision an ERROR **preserves the one-visible-match invariant** those
six lookups already assume. The rule is stricter for the user and smaller in the
compiler, and those are the same fact: nothing has to choose.

**A premise that changes with this slice.** `sig_lookup`'s comment justifies
`sig_lookup_any` as being about "the flat SYMBOL space rather than scope —
monomorphization proving a mangled name unique … **since the backends emit one C
symbol per name no matter who may call it**". After this slice that is one symbol
per **(module, name)**, so mono's global uniqueness check is asking a question
whose premise moved. Check whether it now falsely rejects.

### What a spike PROVED (2026-07-17) — read before starting

The design above survived contact; two of its estimates did not. Both were
measured, not reasoned:

**1. The loader half works, and CANNOT ship alone.** Narrowing the dup reject +
the collision rule took ~60 lines and all four cases behaved: own `hypot` beside
`from math import sqrt` **runs** (the motivating case, on the VM); the explicit
double-bind and the wildcard both error with actionable messages; the same-module
dup finally says something true. **But the loader change ALONE creates the exact
divergence this project treats as serious.** Reproduced:

```velo
from math import sqrt
task floor(x: float) -> int: return 42     # math declares floor too
```
> VM: prints 44. **Emitted C: four `velo_user_floor`, `error: redefinition`.**

So the loader rule and the codegen mangling are **ONE atomic commit**. Do not
land the cheap half first.

**2. `mod_id` is not "one more field" for codegen — codegen has NO notion of a
module at all.** Zero references to `mod_id` or `cur_mod` in the whole file, and
**33 top-level decl walks**, each of which must set the current module before
descending, plus `program_is_native`'s gate. A spike that added `cur_mod` +
scoped `find_task_by_name`/`find_struct_by_name` **refused every importing
program** (`math.velo` stopped emitting) precisely because `cur_mod` stayed 0
while emitting an imported module's body.

**So §26's headline claim — that "the old *would move all five backend lookups*
cost is overstated" — is FALSE, and it is false in an instructive way.** The cost
does not vanish; it MOVES. It is not five lookups spread over two backends; it is
codegen learning what a module is, in 33 places.

**And that is the design problem to solve first, not a sweep to grind out.**
Setting `cur_mod` by hand at 33 walks is exactly the shape of #30's root cause —
N places that must agree, with nothing making them. A slice that fixes a
namespace bug by planting a 33-site sweep has not learned #30's lesson; it has
re-filed it. **Find the design where the current module cannot drift** before
writing the sweep. Candidates, unevaluated:
- **thread it as a parameter** rather than as `cg_t` state — an emitter that
  needs it cannot forget it, because it will not compile;
- **derive it from the decl being emitted** via one accessor, so there is no
  state to set (the walks already have `d` in hand);
- **stamp `mod_id` on every node** at merge time, so any node answers for itself
  (costlier, but it removes the question).

The WIP spike (loader + partial codegen, ~232 lines) is parked at
`.git/slice1-wip.patch` — a reference for the shape, **not** a branch to resume:
its `cur_mod`-as-state approach is the one the above argues against.

### Where slice 1 actually stands (2026-07-17)

**Step 1 of 3 is DONE and committed** (`26b8e04`): the module is THREADED
through codegen's gate and emitters as a parameter — ~63 signatures, ~450 call
sites, emitted C byte-identical. Not a `cur_mod` field on `cg_t`, deliberately:
that would be 33 walks that must each remember to set it, which is #30's root
cause with a new hat. As a parameter, an emitter that resolves a name **cannot
compile** without it, and the compiler — not a grep — found all 22 origins.

**Step 2 is a PREREQUISITE nobody had costed, and it is #30 again.** Adding the
module prefix means every emitted user name carries it. But the `velo_user_` /
`velo_new_` / `velo_method_` namespace is **SPELLED AT ~30 SITES**, not owned by
one emitter. `emit_task_cname` is only one of them — `emit_native_signature`
writes `fputs("\nvelo_user_", …)` itself, `emit_struct_cname`,
`emit_ctor_cname`, `emit_render`, `emit_async_type_name`, `emit_native_enum_def`
and ~24 more each spell it. **Prefixing `emit_task_cname` alone changes
nothing** — measured: `math.velo` still emitted byte-identically and the
colliding `velo_user_floor` still would not compile.

That is not a surprise; it is written down. `codegen.c:405` has warned for a
while that there are "two manglers for one concept, disagreeing", and mangle.h
says closing the leak "means codegen owning the namespace for user names rather
than emitting them verbatim (backlog #26)". **That ownership is step 2 — a
#30-shaped refactor, provably byte-identical — and slice 1's behaviour is step
3, a small diff on top of it.**

So the honest sequencing is:
1. ✅ **thread the module** (`26b8e04`) — done, no-op.
2. **own the user-name emission**: ONE helper per family (task / struct / ctor /
   enum / method / async), every site routed through it, output byte-identical.
   Do NOT skip to 3: a prefix added at 30 sites is 30 places that must agree.
3. **the behaviour**: `emit_mod_prefix` in that one helper + the loader rule +
   the two scoped lookups. Small, and reviewable, once 2 exists.

The step-3 WIP (loader rule + scoped `find_task_by_name`/`find_struct_by_name` +
`emit_mod_prefix`, ~222 lines) is parked at `.git/slice1-behaviour-wip.patch`.
The loader half and the lookups are believed right; only the prefix has nowhere
correct to live until step 2 lands.

### Slice 1 SHIPPED — and the two things the inventory missed

Steps 1–3 are done. The behaviour: two modules may declare the same name; a
name you declare AND import is an error naming both sites; `from math import
sqrt` beside your own `task floor` **works**, on both backends. 46/47 examples
byte-identical (`math.velo` legitimately gains prefixes), 84/84, tidy 0.

**The inventory listed three unscoped by-name walks; there were SIX, in three
different disguises.** Reading found none of them; running found all six.

**Disguise 1 — a family that never routed.** The `velo_user_` / `velo_new_` /
`velo_method_` namespace was owned after step 2, but `velo_extwrap_<name>` and
`velo_dispatch_<Protocol>_<m>` are user-derived names too, and each spelled
itself. Two sibling modules each declaring a wrapper-needing `@extern task slen`
(neither importing the other — legal now, rejected before) emitted two
`static velo_extwrap_slen`; two modules each declaring `protocol Shape` emitted
two `velo_dispatch_Shape_area`. The VM ran both; neither compiled. **A marker
probe cannot find this class**: it greps the family it already knows about. The
complete list is `grep -n 'fputs("velo_'` — `velo_user_`, `velo_new_`,
`velo_method_`, `velo_extwrap_`, `velo_dispatch_`.

**Disguise 2 — a USE node where a declaration was meant.** `emit_user_name`
takes the decl "because the module is a property of the declaration, never of
the caller" — but a decl and a use are both `velo_ast_node_t`, so nothing
enforces it. The enum-member emitter passed the ATTR's base, an IDENT at the
READ site, and got the reader's `mod_id`: `Color.GREEN` read from `main` emitted
`velo_user_Color_GREEN` against a definition spelled
`velo_user_colors___Color_GREEN`. **A marker probe cannot find this one either**
— force a qualifier and the use-node gets marked too, looking correctly routed.
Probe the KIND instead (assert TASK/STRUCT/ENUM/PROTOCOL_DECL), and teeth-check
it by planting the bug.

**Disguise 3 — five spellings of "the entry".** `is_main_task` was
`text == "main"`; `program_is_native` open-coded the same memcmp; the call gate
open-coded it again; and two sites asked `find_task_by_name(cg, 0, "main", 4)`,
which is a DIFFERENT question — it asks what `main` MEANS in module 0, so
`from alpha import main` answers with alpha's. Once an imported module could
declare a `main`, they stopped agreeing: the native gate counted an imported
`main` as the entry, the emitter (asking is_main_task) wrote none, `--emit-c`
exited 0, and the host driver failed to LINK. All five now route through
`is_main_task` / `find_main_task` — one predicate, one finder.

The two the inventory missed outright, both found by RUNNING the thing:

- **`is_main_task` (codegen)** was `text == "main"` with no module. Once the
  loader stopped rejecting a second `main`, an imported module's `main` got the
  ENTRY WRAPPER — whose C names the host driver hardcodes and so cannot be
  qualified — and the program emitted two `velo_user_main_task_t`: the VM ran
  the right one, the C would not compile. It also fed `VELO_CG_MAIN_KIND` from
  whichever `main` came last (the loop has no `break`). One predicate, five
  callers, all wrong together.
- **`struct_lookup_any` (the typecheck.c Pass 1 check)**, the task-vs-struct name check, is
  still global: a task in one module and a struct in another still collide,
  though their C symbols now differ. It is CONSERVATIVE (it rejects; it cannot
  miscompile), so it is left as residue — see below, because it is load-bearing
  for a reason that is not obvious. *Update (gitea #80):* SCOPED. The check
  (`struct_clashing_task`) refuses only where some module sees both the task
  and the struct; both backends already resolve each module's bare name to its
  own declaration. The frozen pass's bare-name struct lookups moved to the
  scoped lookup / the variant's stamped decl: a same-named struct in the
  importer had let a frozen-door mutation in the lib through.

**Two behaviour changes that are NOT mere hardening — say so.** The vm.c entry
filter looked like a restatement of an invariant merge order already provided.
It is not: `from alpha import main`, with no local `main`, RAN at f64f2ee and
printed 42. Now both backends refuse it — the entry is the main module's `main`,
or the program has none, which is the same rule that makes the entry's C symbol
unqualified. Codegen refuses with its own diagnostic rather than emitting C with
no entry, because "the VM errors and `--emit-c` exits 0" is the divergence, not
the fix. And a task named `main` in an imported module is now an ordinary,
CALLABLE task (`velo_user_geometry___main`) — the C call gate used to refuse any
call to anything named `main`.

**A bug this slice did NOT cause, and fixed anyway.** The protocol dispatch
table picked cases by method NAME alone, so a struct whose same-named method has
a different type landed in the wrong switch. It reproduces at f64f2ee on a
SINGLE module (`protocol IntShape: def area -> int` beside
`protocol StrShape: def area -> str`): the VM prints 15 and the emitted C fails
to compile. #26 opens a second door to it (two modules may now each declare a
`protocol Shape`), so the fix went in here: `struct_provides_slot` compares the
ctypes, not the name. Left alone, the slice would have turned a program the
loader REJECTED into one that miscompiles.

**And its residue, stated because "fixed the root cause" would be a shade
strong.** The root cause is name-vs-**type**; the fix is name-vs-**CTYPE**, and
`cg_ctype_t` erases which struct — so `take(self, p: Point)` and
`take(self, c: Circle)` are both CT_STRUCT and still collide (one C error, the
same one f64f2ee gives: strictly narrowed, nothing regressed). It fails at the C
compiler, never by dispatching to the wrong method. Closing it properly means
comparing TYPES in the backend, which is the checker's question — the same
"backend re-asking a type question with a coarser tool" as the `mono_clone` and
`struct_lookup_any` residues above, and it wants the same answer they do.

**The mono uniqueness premise moved, and the fix is NOT to relax the check.**
`sig_lookup_any`'s comment justified itself on "the backends emit one C symbol
per name no matter who may call it". That is now one symbol per (module, name),
and the check DOES falsely reject: two modules each with a generic `pick`, both
instantiated at `int`, is refused with "two instantiations that specialize to
the same name ('pick___int')" — even though they would emit
`velo_user_pick___int` and `velo_user_gmod___pick___int`.

**Relaxing it to per-module was MEASURED, and it silently miscompiles.** With
the check made per-module, the program ran and the C compiled — and gmod's own
`use_pick` called MAIN's `pick___int`. Both clones are named `pick___int` in the
AST, `velo_ast_visible_from` exempts every `mono_clone` from import scope, so
codegen's by-name walk cannot tell them apart and takes the first. The first
attempt to prove this passed VACUOUSLY: the fixture called `pick(n, n)`, where
the two clones' answers are identical by construction. **Pin an independent
value.**

So the conservative global check STAYS: it refuses a program it could not
compile correctly. Closing it needs a rule for what a clone's scope IS — "a
clone is visible exactly where its generic is" — which is a real change to the
one copy of the rule (`velo_ast_visible_from`), not a lookup tweak. That is also
why `struct_lookup_any` stays: these are the same question. (Scoped by gitea
#80, see the update above: the clash is "some module sees both".)

### The fixture axis is COLLISION, not type-completeness

`examples/imports/` is the only codegen-parity target that crosses a module
boundary, so it is the only place any of this is checked. It was flat int tasks.
The first fix made it TYPE-COMPLETE (task/const/enum/struct+method/generic) —
and that fixture had **zero teeth**: neuter `user_name_parts` to never qualify,
and all 84 tests still pass, because a module whose every name is unique emits
working C with or without its name in the symbols. Type-completeness is the
axis that catches a name FAMILY being missed (it caught the enum); it is not the
axis the qualifier lives on.

The qualifier is load-bearing only where names COLLIDE. So `geometry` declares
`scale` and `imports.velo` does NOT import it and declares its own — two `scale`
tasks, two C symbols required. Neutered, that fixture now fails with
`error: redefinition of 'velo_user_scale'`, and it fails in the CODEGEN leg
while the VM leg still passes, which is exactly the divergence. The multipliers
differ (`n*2` vs `n*100`) so a wrong resolution changes the ANSWER instead of
staying accidentally equal — the vacuous-fixture lesson, applied.

**Both axes are needed, and they catch different things.** Keep both.

### The joint families are disjoint — ✅ DONE (2026-07-17)

Shipped. `VELO_MANGLE_JOINT_MODULE` / `_GENERIC` / `_INTERNAL` (mangle.h), each
**built from** `VELO_MANGLE_SEP` rather than spelled beside it. One reservation
covers every family — no forbidden-word list to keep in step, which is the whole
point.

**TWO properties, and conflating them shipped a live collision.** This is the
lesson, not the refactor:

1. **Each joint HOLDS the reserved run** — so no source identifier forges one,
   via the rule that already exists. This is the identity, and it holds.
2. **The joint set is PREFIX-FREE** — so a SEQUENCE of joints cannot re-parse.
   This one was missed, and pairwise-distinctness is not it.

The hole: **a joint's right operand is not always a source identifier.** A mono
clone's decl name is MINTED and holds a joint by design. So with MODULE as a
bare `___`, these two mint the same string:

```
module `foo`'s generic `GENERIC`, at int   ->  foo | ___         | GENERIC___GENERIC___int
main's generic `foo`, at `GENERIC__[int]`  ->  foo | ___GENERIC___ | GENERIC___int
```
> `velo_user_foo___GENERIC___GENERIC___int` both times. Every identifier legal,
> none holding the run. `--emit-c` **exited 0**, the VM answered 42, the C would
> not compile.

The reservation protects a joint in ISOLATION and says nothing about a sequence.
So **MODULE is marked too** (`math___MODULE___floor`) and pays for it in width.
A bare `___` cannot be made safe: every joint must hold the run, so every joint
starts with `___`, so a bare one is a prefix of all of them. Readability was the
wrong side of that trade — and the first version of this section claimed the
collision was "held off by the global checks", which was wrong twice over: those
checks run in the CHECKER, before codegen applies a prefix, so they never see it.
It was reachable the day the module prefix landed.

**The spelling decision, and the obvious one is wrong.** `___GENERIC_` is
FORGEABLE in one step: `GENERIC_bar` is a legal identifier (tested), so module
`foo` + task `GENERIC_bar` mints exactly what generic `foo` at `bar` mints.
Closing that needs a second reserved word in a second hand — #30's root cause,
re-filed. The marker goes BETWEEN two joints: costs one `___`, needs no new
rule, and keeps the set prefix-free as long as the markers differ in their first
byte.

**Proof, re-run whenever this is touched:** flip `SEP` to a disjoint `_Q_` and
every family moves together — `velo_user_geometry_Q_larger_Q_GENERIC_Q_int`,
`i_Q_INTERNAL_Q_count`, the lexer's reservation, and the diagnostic. Zero
joint-derived `___` survive the flip. The 18 that remain are
`velo_user_Point___str__` — the METHOD joiner (a single `_`) meeting a dunder,
which mangle.h has always said is not its `___` and is not from here. That the
flip leaves exactly those, and only those, is the cleanest statement of the
boundary this header owns.

**What it cost:** 16/47 examples changed, and the diff is the joint spelling
plus the re-wrapping longer names cause — verified by normalising the joints and
stripping whitespace, which leaves the two outputs IDENTICAL (a check that
demonstrably fires when handed two different programs). No test pinned the old
spelling, so a green suite proved nothing.

**A WIDER JOINT IS A BUFFER CHANGE, and that bit three times.** A family joint
costs ten bytes per operand over the bare separator — twenty for a two-parameter
generic. Every buffer sized against the old three had to be re-derived, and each
one failed SILENTLY:

- `CG_FOR_TEMP_NAME_MAX` was `BASE_MAX + SEP_LEN + ROLE_MAX`. Left alone, a long
  loop variable collapses `start`/`stop`/`step` (they share `st`) onto ONE name.
- `cg_slot_cast`'s two callers hard-coded `char cast[128]`. At thirteen bytes it
  is eight short: the cast lost its ` *)`, ran into the expression after it, and
  `--emit-c` reported success while gcc reported `expected ')'`. **A regression**
  — HEAD emitted valid C for the same program.
- Widening the cast then moved the truncation one frame DOWN, into the 256-byte
  expression buffer that fronts it. `-Wformat-truncation` caught that one.

All three are derived now (`CG_SLOT_CAST_MAX`, `CG_SLOT_EXPR_MAX`), so the fit
is an identity rather than a margin someone once measured. This is #30's own
lesson — *derive every term from the named constant* — arriving for the third
and fourth time, in the file that argues for it.

**Tests.** `test_every_family_joint_holds_the_reserved_run` pins BOTH properties
and fails on a literally-spelled joint AND on a bare MODULE (the first version
asserted distinctness, which the colliding config passed).
`for_temp_names_survive_a_long_base` pins the buffer derivation — it fails with
the old sizing. Loader edge cases: an empty module, a self-import, and a cycle
back into main (the only place `import_from == 0` arises, which is what keeps
the entry's symbol unqualified).
`generic_joint_vs_type_named_generic` documents the adversarial case but has NO
teeth for disjointness — measured; it passes with the families collapsed, and
the comment says so.

### NESTED generics: value-nesting FIXED, field-through-typevar still open

Found by asking "is there a test for nested generics?" — there was not.
`examples/nested_generics.velo` is about nested *builtin containers*
(`List[List[int]]`) and mints no clone at all. A user generic nested inside
itself (`Box[Box[int]]`) was untested, and was broken in more than one way. Both
of the original two PRE-EXIST at `e3c105f`; a THIRD (below) surfaced in review.

**1. VALUE-nesting — FIXED (`7167d2c`).** A struct type argument mangled to its
bare name and dropped its own arguments, so `Box[Box[int]]` and `Box[Box[str]]`
both minted `velo_user_Box___G___Box` (at `e3c105f`, `velo_user_Box___Box`):
`--emit-c` exited 0, the VM answered 42, gcc said `incompatible pointer types`.
`mangle_ctype_parts` resolved the SUBSTITUTION but never recursed into the
resolved type's own arguments. Now `mangle_ctype_walk` (a recursive sink-writer)
and `arg_differs` both recurse the struct arm and both erase the builtin arm —
they answer the same question (what each specialization is CALLED, and how many
there ARE) and must agree at every depth. Pinned by
`nested_generic_specializations_stay_distinct` +
`builtin_element_types_share_one_specialization`.

**2. Two manglers — resolved by the same fix.** The task suffix always recursed
(with a single `_`, so `unwrap[Box[int]]` → `unwrap___G___Box_int`), which is
forgeable (`struct Box_int` collides). It is held shut by the global mono
uniqueness check — see below; that check is LOAD-BEARING, not merely
conservative, and must not be scoped before the nesting joint is a family joint
(fixed by gitea #80: nested arguments now sit behind the generic joint).

**3. FIELD-THROUGH-TYPEVAR — FIXED.** A generic struct whose FIELD is another
generic over the same variable (`struct Wrap[T]: inner: Box[T]`) never
substituted `T` into the field type when lowering `Wrap[int]`, so `Box[T]`
mangled via the `CT_OTHER` "x" fallback to `velo_user_Box___G___x` while callers
passed `velo_user_Box___G___int` — `--emit-c` exited 0, gcc rejected it. Found in
review; pre-existed at `e3c105f`.

The asymmetry was that a generic TASK is front-end monomorphized (cloned with T
substituted, so codegen sees `Box[int]` concretely) while a generic STRUCT is
codegen-monomorphized from one decl, resolving fields at emit time — and
`field_tparam_arg` resolved a field that IS a parameter (`value: T`) but not one
whose type CONTAINS one. The fix mirrors the task path: `struct_inst_subst`
builds `{T → arg}` and sets `g_tsubst` around the struct's definition + ctor
emission, so the inner `T` resolves through `ctype_of_type`/`mangle_ctype_walk`
— the machinery that already consults `g_tsubst` at every level. No new type
allocator, no recursive rebuild.

Fixing it surfaced a PRE-EXISTING over-collection that the substitution then
turned into a SEGFAULT: `Box[Box[T]]` (a field annotation with a live inner `T`)
slipped past the instantiation filters' shallow `elem->kind != VAR` check, got
collected as a bogus specialization, and — once `g_tsubst` bound `T` to a type
containing itself — looped `arg_differs` forever. `type_is_concrete` now rejects
a type variable at ANY depth, in all three collection filters. Pinned by
`generic_struct_field_over_typevar` (the fix), `generic_struct_field_nested_twice`
(the segfault), and `generic_struct_self_referential` (a linked-list `Node[T]`);
teeth-checked by neutering `g_tsubst` (all three fail to compile). Corpus-invisible
— no example has a composite-typevar field.

**2. The TASK suffix DOES recurse — with a single `_`, which is forgeable.**
`unwrap[Box[int]]` mints `unwrap___GENERIC___Box_int`. So the two manglers
disagree about the same type (`Box` vs `Box_int`) — "two manglers for one
concept", which is what mangle.h warns about — and the task one is spellable: a
legal `struct Box_int` makes `idty[Box_int]` and `idty[Box[int]]` want one name.

*Update (gitea #80):* FIXED. The checker's `mangle_type` spells each nested
argument behind `VELO_MANGLE_JOINT_GENERIC` in prefix order, with a digit-only
count token after the variable-arity heads `Tuple` / `Func` / `Chan`, so
`idty[Box[int]]` is `idty___G___Box___G___int` and a `struct Box_int` keeps
`idty___G___Box_int`. The uniqueness check stays global: it is a C-symbol
question, and the clone names now carry their module (#588).

**Before gitea #80, THAT is what the global mono uniqueness check held shut.** It fired:
`generic task 'idty' has two instantiations that specialize to the same name
('idty___GENERIC___Box_int')` — loudly, correctly, before any C is emitted. The
check is not merely the conservative annoyance the residue notes above describe;
it is load-bearing. **Scoping it (below) OPENS this hole.** Fix the nesting
joint first — it wants a family joint like everything else here, not a `_`.

### What the disjoint families UNBLOCK — the next slice

The two conservative residues above (`struct_lookup_any` — scoped by gitea #80,
see above — and the mono uniqueness
check) both reject programs they could compile correctly, and both stay global
for the same reason. **Scoping them was blocked on the families, and is not any
more.** Module `foo` + task `bar` and generic `foo` at type `bar` no longer want
the same symbol, so the latent collision that made scoping unsafe is gone.

What remains, and it is the real work: a clone's SCOPE. Two modules' `pick[int]`
are both named `pick___GENERIC___int` in the AST — distinct SYMBOLS now, but
`velo_ast_visible_from` exempts every `mono_clone` from import scope, so
codegen's by-name walk still cannot tell them apart. The rule that closes it is
"a clone is visible exactly where its GENERIC is" — a change to the one copy of
the rule (`ast.c`), not a lookup tweak, and the thing to design before writing
any code. With that, the mono check goes per-module, `struct_lookup_any` goes
scoped (done by gitea #80 without the clone rule), and #26 stops rejecting
programs it could compile.

*Update (gitea #588):* the two-modules `pick[int]` / `Box[int]` case no longer
needs the scope rule — a clone of a non-main generic is NAMED with its
declaring module's qualifier (`m___M___pick___G___int`, `mono_base_name`), so
the two are distinct names, the GLOBAL check stays as it is, and nothing has to
tell them apart by scope.

*(gitea #80 closed the nesting door below; the check stays global because it
asks about the C symbol space, and codegen's own `mangle_ctype_walk` tokens
are still user-spellable — filed separately.)*

**But the mono check must not simply be scoped — it is holding a second door
shut.** See the nested-generics section above: it is what catches the task
suffix's single-`_` nesting being forgeable (`struct Box_int` vs `Box[int]`).
Scope it before that joint is fixed and a program that is loudly rejected today
becomes one that silently mints one symbol for two instantiations. **Order:
nesting joint, then the clone-scope rule, then scope the checks.**

**The collision rule, corrected (post-ship).** The rule is "**no module may see
two declarations of one name**" — asked over EVERY module, via
`velo_ast_visible_from`. The first implementation anchored it on a module
DECLARING one of the two names, and that left the invariant broken in the case
it existed to protect: `from m1 import pick` + `from m2 import pick` declares
nothing, so nothing anchored the check; two `pick` were visible from main and
the first won by merge order (rejected at `f64f2ee` — a regression, not a gap).
Fixed by scanning all modules for one that sees both. The message names both
imports when neither is the seeing module's own to rename.

**The work list (steps 2–3):**
1. `loader.c:500` — narrow the cross-module dup reject to **same-module**.
2. The collision error: any module that can SEE two declarations of one name is
   rejected (declared-and-imported, or imported from two modules, or `*`). This
   keeps the six scoped lookups' one-visible-match invariant untouched.
3. `codegen.c` — emit `velo_user_<mod>___<name>` for `mod_id != 0`
   (`emit_task_cname` and the struct/enum/method joiners); make the by-name
   lookups scope-aware.
4. `compiler.c`/`vm.c` — verify no change (prove it, do not assume).
5. Re-check mono's uniqueness premise.

**The test.** A program with no imports: **byte-identical C** (the 1230 cases).
An importing program: behaviour identical, C symbols module-prefixed, VM↔C parity
held. Plus the new cases: own `hypot` beside `from math import sqrt` (**works** —
the motivating case), beside `from math import hypot` (**errors**, naming both),
beside `from math import *` (**errors**, and the message must say how to fix it).

### Slice 2b — dotted structs & enums — ✅ SHIPPED (2026-07-17)

`shapes.Point(3, 4)` (dotted ctor), `p: shapes.Point` / `d: shapes.Dir` (dotted
type annotations), `shapes.Dir.NORTH` (dotted enum member — a DOUBLE dot). Every
existing example byte-identical (additive). The map's key finding held: all
backend struct/enum emission resolves off the DECL (module-qualified by
mod_id), so the emission functions did not change — only the RESOLUTION became
module-aware. New helpers mirror the task ones: module_member_struct/_enum
(checker), module_struct_lookup/module_enum_lookup (VM), find_module_task's
struct/enum twins + enum_member_edecl (codegen, the ONE place the enum-member
gate and emitter agree). The parser stores a dotted type's module in the TYPE
node's free `a` slot; `is_struct_ctor`/`call_is_user_task` distinguish a dotted
ctor from a dotted task by the CALL kind (both callees are MODULE_MEMBER ATTRs).

**Fixed a PRE-EXISTING crash it surfaced:** an INFERRED enum local
(`d = Dir.NORTH`, no annotation) segfaulted codegen — `native_local_type` used
struct-only `expr_struct` for the local's decl, so an enum local got NULL and
`emit_enum_cname(NULL)` crashed. Reproduces at HEAD on a FLAT enum local; the
fix is `nominal_decl` (struct OR enum) at the two inferred-local sites.

### Slice 2c — enum `match` patterns lower natively — ✅ SHIPPED (2026-07-17)

An enum `match` pattern now lowers on the C backend, flat AND dotted together —
`case Dir.NORTH:` and `case shapes.Dir.NORTH:`, member literals, or-patterns,
guards, and `_`. This closes the slice-2b follow-up, and it was never a
dotted-only gap: an enum `match` was VM-only *at all* before this (a flat
`case Dir.NORTH:` refused codegen identically), so teaching codegen dotted enum
patterns meant teaching it enum patterns, dotted and flat, at once.

The mechanism: an enum is int-represented, so it reuses the int arm's `==` test
and `emit_int_match_arm`. `native_enum_pattern_ok` gates the arms (wildcard /
enum-member literal via `native_expr_ok` / or-pattern), the MATCH gate adds
`CT_ENUM` to its subject set, and the subject temp is emitted with
`nominal_decl(node->a->rtype)` as its `sdecl` — WITHOUT that the CT_ENUM arm of
`emit_native_type` hands `emit_enum_cname` a NULL and crashes (the same
`NULL`-decl class as the slice-2b inferred-local fix). A dotted enum member in a
pattern needs no new emitter code — `emit_native_expr` already lowers it to the
module-mangled symbol. Pinned by `native_enum_match` (flat, codegen-parity unit
case) and by `examples/imports_dotted/app.velo` (dotted, run + system parity
sweep). **Deliberately still refused (clean, rc=1):** a bare-name CAPTURE against
an enum subject (`case d:`) — `native_local_type` does not scan a match binding,
so the capture local would mistype `int64_t` and lose the enum type; the VM still
runs it. A dotted protocol/sum type, and a dotted GENERIC struct whose name
collides with a builtin, are also follow-ups.

### Slice 2d — module function as a first-class value — ✅ SHIPPED (2026-07-17)

A dotted module function used as a VALUE, not called — `apply(ops.double, 5)`.
It is the value twin of a bare task-as-value (`f = my_task`), one dot deeper.
The checker now types `m.f` as a `TY_FUNC` carrying the module task's signature
(and tags the ATTR `VELO_AST_ATTR_MODULE_MEMBER`, the same tag a dotted CALL's
callee gets — position tells the backend value from call), rejecting a generic
module function exactly as the flat path does. The VM mints a capture-less
closure via `module_fn_lookup` (the same `MAKE_CLOSURE (fn<<8)|0` a bare
task-as-value emits). Codegen resolves the decl through one shared helper,
`module_value_task_decl` (the value twin of `callee_task_decl`), used by the
closure registry, the gate, and the emitter so they cannot drift; only an
`(int)->int` task fits the native closure ABI (any other shape refuses cleanly,
like every function value).

**The load-bearing fix it forced:** the thunk symbol was `velo_cgthunk_<raw
name>`, spelled by `fwrite(t->text)` at the definition AND the use site — but the
thunk BODY already called the module-qualified `emit_user_name`. Two modules'
same-named functions-as-values would both mint `velo_cgthunk_double`, a C
redefinition. Routed BOTH sites through `emit_user_name(cg, "velo_cgthunk_", t)`
(the ONE speller of the user namespace), so the thunk carries the module —
`velo_cgthunk_ops___M___double`. Flat tasks (mod 0) are byte-identical. A second
trap: a DOTTED call's callee is a MODULE_MEMBER ATTR, so `register_closures_walk`
(whose `direct_task_call` only knew flat IDENT callees) walked it and the new
ATTR-value branch mis-registered a CALLED task as a value, minting a spurious
thunk for the `math.sqrt` @extern → `examples/dotted.velo` stopped compiling.
Fixed by routing `direct_task_call` through `callee_task_decl` (flat OR dotted).
Pinned by `test_dotted_import_function_value_runs` (VM, loader) and
`examples/imports_fnvalue/` (two modules each exporting `double` as a value —
the collision teeth — through the system codegen-parity sweep).

### Slice 2e — `import X as Y` module aliasing — ✅ SHIPPED (2026-07-17)

`import geometry as geo`, then `geo.Point(…)` / `geo.scale(…)` / `geo.Dir.EAST`.
The alias is ONLY the source-level qualifier: `imp->text` stays the REAL module
name (the loader's load target AND the mangled prefix), and the alias rides in a
new `imp->a` (an IDENT). So `import geometry as geo` and `from geometry import …`
emit the SAME symbol — `velo_user_geometry___M___scale`, never `geo`.

The rule "which name does a dotted import bind as its qualifier?" is now OWNED in
one place, `velo_ast_import_qualifier` (ast.c) — the alias if present, else the
module name. Every dotted-member lookup matches the base against it, so an alias
resolves everywhere or nowhere: the checker's `module_lookup`, the VM's three
lookups (factored to share `dotted_base_module`), and codegen's `find_module_task`
+ `enum_member_edecl` (factored to share `cg_dotted_base_module`). `mod_import_of`
is untouched — it keys on the module id and reads `imp->text` (the real name) for
the prefix, which aliasing never moves.

**Two ambiguities aliasing makes reachable, both now rejected in the loader** (a
value could otherwise resolve by import order, silently): (A) an alias sharing a
top-level declaration's name — the existing `import X` clash check now compares
the QUALIFIER, not `imp->text`, so `import a as geo` + `task geo` is caught; (B)
two dotted imports binding the SAME qualifier to DIFFERENT modules (`import a as
m` + `import b as m`, or `import a` + `import b as a`). Same qualifier to the
SAME module is a harmless redundant import (allowed). Pinned by
`test_dotted_import_alias_resolves` / `_alias_clashes_with_declaration` /
`_duplicate_alias_is_rejected` (loader) and `examples/imports_alias/` (parity
sweep — proves the symbols carry `geometry`, not `geo`).

### Slice 2f — `from X import y as z` flat name aliasing — ✅ SHIPPED (2026-07-18)

`from geometry import Point as GPoint, scale as triple` — bind a LOCAL name to a
module's decl, so `geometry`'s `Point` coexists with a LOCAL `Point` in one flat
scope. Unlike `import X as Y` (only the qualifier moved), here the local name
DIFFERS from the decl's real name, so every flat-name resolution had to become
alias-aware. The alias is purely a local spelling — the emitted C symbol stays
`velo_user_geometry___M___scale`, never the alias.

The rule "reachable under a LOCAL name" is OWNED in one function,
`velo_ast_reachable_as` (ast.c) — `visible_from` when the query is the decl's
real name, plus the alias case (`from X import <real> as <query>`). It replaced
the `d->text == name && visible_from` pattern at all **12 flat-lookup sites** (6
checker, 3 VM, 3 codegen), so type annotations, calls, ctors, enum members, AND
sum-variant resolution inherit aliasing for free (they route through those
lookups). `velo_ast_visible_from` gained ONE change — its item loop skips ALIASED
items (an aliased item binds the alias, not the real name), so an aliased import
correctly drops out of every real-name question, INCLUDING the loader's real-name
collision check (which keeps working for free). AST: a `from`-item's `text` stays
the real name (which decl), `a` holds the alias IDENT (the local name) — the same
`->a`-holds-the-alias shape `import X as Y` used.

**The alias-collision class the real-name loop can't see** (a local name `z`
naming two DIFFERENT-real-named things): added a loader check — for each aliased
item binding `z` in a module, reject if another decl of the same kind is
`reachable_as(z)` there (a local, an unaliased import, or another alias). Same
alias twice for the SAME decl is redundant (allowed). The dotted-QUALIFIER
collision check (`import X` + a same-named decl) was switched from a real-name
match to `reachable_as` in the same pass, so a flat alias shadowing a module
qualifier (`import geometry` + `from other import Thing as geometry`) is now
rejected too — a review Should-fix, since the unaliased analog already was.

**One correctness trap, handled by a clean restriction:** a sum variant is stored
+ matched by LEXEME against the struct's REAL name (`struct_in_sum`), so a variant
named through an alias would silently never match. Reject an aliased sum variant
at sum-decl check (`type T = P` where `P` is `Point as P`) — "a variant must name
the struct directly" — the same clean refusal a generic/opaque variant gets.

Pinned by six loader tests (`test_from_import_alias_resolves` /
`_hides_real_name` / `_coexists_with_local` / `_clashes_with_local` /
`_duplicate_alias_rejected` / `_alias_sum_variant_rejected`) and
`examples/imports_name_alias/` (parity — geometry's `Point` + a local `Point`,
symbol carries the real name).

### Slice 2g — module-qualified generic-instantiation suffix — ✅ SHIPPED (2026-07-18)

`Box[cartesian.Point]` + `Box[polar.Point]` in one program now compile. The
generic-instantiation SUFFIX (the type-argument part of a specialization's C
name) was module-BLIND — `mangle_ctype_walk` (codegen) emitted `r->sdecl->text`
bare — so two modules' same-named structs as generic args both mangled to
`velo_user_Box___G___Point`. The base struct's own name was already qualified
(via `emit_user_name`); only the suffix arg was bare. Fixed by qualifying the arg
through `user_name_parts` (the one namespace speller), keyed on the arg struct's
module: `Box___G___cartesian___M___Point` vs `..._polar___M___Point`. The joint
families compose cleanly — `___G___` and `___M___` are distinct, `___`-fenced,
and unforgeable (the reservation the epic established), exactly as the mono-name
comment already anticipated.

**This was a SILENT broken-C bug, not the clean refusal the 2f note assumed:** a
METHODLESS generic struct has no front-end clone and no checker uniqueness guard,
so `Box[a.Point]` + `Box[b.Point]` passed the checker AND `--emit-c` (rc=0) but
emitted C that REDEFINED `struct velo_user_Box___G___Point` — a compile failure.
(A generic struct WITH methods is front-end-cloned and the checker's "specialized
name already taken" guard catches it — a clean refusal there.) Pinned by
`examples/imports_generic_arg/` (parity — two modules' `Point`, distinct
suffixes, compiles + runs 30).

**Still deferred (its own slice, entangled):** a generic struct WITH METHODS at a
cross-module type argument. Two pre-existing blockers, both orthogonal to the
suffix: (1) codegen REFUSES a with-methods generic clone at a cross-module struct
("cannot natively compile"); (2) an ALIASED/DOTTED type arg fails the checker
with "unknown type" — the monomorphizer synthesizes the arg annotation as the
struct's REAL name, which does not round-trip through the alias/dotted path (the
[[feedback_expansion_passes]] round-trip class). So the with-methods collision
needs the codegen native support AND the annotation-round-trip fix, not just the
suffix; the checker's `mangle_type` half of the suffix work was reverted as
unreachable until then.

### Slice 2h — builtin-name collision (dotted type resolves the module struct) — ⤴ SUPERSEDED (2026-07-18)

**Superseded by RESERVING the builtin type names (below).** 2h let a module
DECLARE a builtin-named `struct List` and reach it dotted (`coll.List`); the flat
follow-up (`from coll import List`, and a plain local `struct List`) stayed
ambiguous — the annotation resolving to the builtin, the constructor to the
struct. Rather than pick a winner for the flat case, the names are now RESERVED:
a struct/enum/protocol/sum named like a builtin is a type error, so the collision
cannot arise anywhere. 2h's `coll.List`-as-a-type support, its example
(`examples/imports_builtin_name/`), and its `test_dotted_import_builtin_named_type`
were removed. The `qmod < 0` guard on the builtin block STAYS — a dotted name is
never a builtin regardless. Original 2h write-up follows for the record.

A module struct named exactly like a builtin (e.g. `struct List`) was reachable
as a CONSTRUCTOR (`coll.List(9)` via `module_member_struct`) but NOT as a TYPE
ANNOTATION (`p: coll.List` hit the builtin `list` first and errored with the
misleading "a bare 'list' is untyped") — so a value could be constructed whose
type could not be spelled. Resolved by making the annotation path match the
constructor: the direction is DOTTING-IS-DISAMBIGUATION — `coll.List` explicitly
names module `coll`'s struct, never the builtin. `ty_from_annotation_impl` now
guards the whole builtin-name block on `qmod < 0`, so a dotted type (`qmod >= 0`)
falls through to the already-dotted-aware nominal resolution
(`module_member_struct`/`module_member_enum`). A BARE `List[int]` still means the
builtin (guard untouched for `qmod < 0`). Was pinned by
`test_dotted_import_builtin_named_type` (loader) and
`examples/imports_builtin_name/` (parity — `xs: coll.List` beside a builtin
`List[int]`) — both since removed when the names were reserved. The FLAT case
(`from coll import List` shadowing the builtin) was the separate ambiguity that
reservation ultimately closed.

### Slice 2i — dotted protocol & sum types — ✅ SHIPPED (2026-07-18)

`d: shapes.Drawable` (a dotted PROTOCOL) and `s: shapes.Shape` (a dotted SUM)
resolve as type annotations. The protocol/sum lookups in `ty_from_annotation_impl`
were guarded `qmod < 0` (flat only); they now go through new
`module_member_protocol` / `module_member_sum` (mirrors module_member_struct/enum)
when the type is dotted. That is the WHOLE change — the backends already emit
protocol dispatch and sum match off the resolved DECL (module-qualified), the
slice-2 design principle, so a dotted protocol dispatches (VM + C parity) and a
dotted sum type-checks and passes with no backend change. The protocol
dispatch-table names were already module-qualified (the slice-2 dispatch-collision
fix), so cross-module dispatch just works.

**A dotted struct PATTERN** — `case shapes.Square(x):` — is slice 2j (below); the
2i tests/example used the flat-import workaround before it landed. A separate
PRE-EXISTING limit anyone building a `List` of a sum will hit: a
heterogeneous list literal against a sum annotation (`List[Shape] = [Square(5),
Circle(3)]`) is rejected by the single-pass list-literal inference ("no common
type") — the same limitation as the empty-set-literal TODO, identical for a flat
`Shape`, not caused by dotting.

### Slice 2j — dotted struct patterns — ✅ SHIPPED (2026-07-18)

`case shapes.Square(x):` — a dotted struct PATTERN, so a dotted sum's variants
need not be flat-imported to `match` it. A new-construct slice touching every
layer (the CLAUDE.md "all blocks, BOTH backends" discipline):
- **Parser**: `parse_pattern_atom` recognises `IDENT DOT IDENT '('` (a new
  `peek_at` lookahead distinguishes it from `mod.Enum.MEMBER`, whose 4th token is
  `.`, and a flat `E.M`). The module rides in the PATTERN's `a` slot (an IDENT),
  the struct name in `text` — the same shape a dotted type annotation uses.
- **Checker / VM / codegen** resolve the variant by module id when `pat->a` is
  set (`module_member_struct` / `module_struct_lookup` / a new codegen
  `find_module_struct`), by scope otherwise. Codegen's gate and emitter share ONE
  resolver, `pattern_struct_decl` — the emitter dereferences the resolved decl
  (`struct_index`), so a gate that accepted a dotted pattern the emitter resolved
  flat would deref NULL (the segfault class). `collect_pattern_captures` walks
  only `pat->items`, so the new `pat->a` module IDENT is not mistaken for a
  sub-pattern.

Pinned by `test_dotted_import_sum_pattern` (VM) and `examples/imports_sum_pattern/`
(parity — a dotted sum matched with dotted patterns, a guard, and a wildcard,
16). Unknown module / unknown struct in a dotted pattern both give clean errors.

### Slice 2 — dotted access — ✅ SHIPPED (2026-07-17)

`import math` + `math.sqrt(x)` + `math.PI` run on both backends, C compiles,
VM↔C parity; `math.e` is lowercase again. Every existing example is
byte-identical (dotted access is purely additive). It landed as the design below
predicted, with two implementation notes worth keeping:

- **`call_is` requires an IDENT callee.** The gate/emitter ask "is this a
  user-task call?" via `call_is(n, USER_TASK)`, which reads the kind off the
  CALL node's aux AND requires `n->a` be an IDENT. A dotted call's callee is an
  ATTR, so `call_is` said no even though the checker resolved it as a user task.
  Added `call_is_user_task` (flat OR module-member ATTR) and routed every
  callee resolution through `callee_task_decl` (flat OR dotted) — the ONE place
  the gate and emitter agree which task a call names.
- **Gate/emitter drift bit once.** Teaching the gate to accept a module call
  before the emitter resolved it produced a SEGFAULT (`velo_ast_bind_call` with
  a NULL decl — a third `find_task_by_name(n->a->text)` in the emitter's
  arg-binding stage that `n->a->text` = the member name could not resolve). The
  fix is the same `callee_task_decl` unification. Exactly the trap CLAUDE.md's
  "gate and emitter must agree" warns about; the fix is to resolve the callee
  ONE way for both.

Tests: `examples/dotted.velo` (parity, compile+diff, 11) and four loader unit
tests (resolves + value; not flat-visible; decl clash; unknown member).

### Slice 2 — dotted access (`import math` → `math.sqrt(x)`). Inventory + design (2026-07-17)

Two front-end inventories taken before any code. The conclusion: **dotted access
is the enum-member pattern extended to modules.** `Color.RED` recognises the base
as an ENUM NAME (not a value) and resolves the member to a decl; `math.sqrt` does
the same with a MODULE name. The infrastructure is parallel, and slice 1's
mangling makes the backend nearly free.

**Scope of the first cut (decided 2026-07-17):** functions + consts only
(`math.sqrt(x)`, `math.PI`). Structs/ctors/enums via dotted (`shapes.Point(…)`,
`shapes.Dir.NORTH` — a double dot) are a follow-up in this slice. Aliasing
(`import X as Y`, `from X import y as z`) is DEFERRED to its own slice (it carries
the generic-suffix constraint documented under `import as`). A module name that
clashes with a visible DECL is an error (slice-1's no-ambiguity rule); a local of
the same name shadows the qualifier (the ATTR base only resolves as a module when
`sym_find == NULL`, the guard enums/tasks already use).

**Three sharp edges the inventory found:**
1. `velo_ast_visible_from` (ast.c:368) treats an IMPORT with **empty items as
   `import *`** (wildcard, everything flat-visible). A plain `import math` cannot
   be empty-items — that would flat-import everything. It needs a distinguishing
   **flag** (the IMPORT node's unused `flag`), and the wildcard arm must check it:
   a module-import makes NONE of the module's names flat-visible.
2. **No module-name-as-scope concept exists** — a module is only a numeric
   `mod_id` filter; nothing binds a module NAME. `import math` binding `math` as a
   qualifier is genuinely new: a `module_lookup(tc, name)` over the flagged
   IMPORT nodes.
3. **Method calls `math.fn(args)` are caught in `check_call` (typecheck.c:2982)
   BEFORE the ATTR case** — it evaluates the base as a value (→ "unbound name
   'math'"). So the module-call path needs a branch there too, not only in the
   bare-ATTR case (typecheck.c:3996).

**The design, by pass:**
- **Parser** (parser.c:3322 dispatcher): a new `import IDENT NEWLINE` branch →
  `VELO_AST_IMPORT` with `text` = module name, `flag` set (module-import),
  `items` empty. `parse_import` today assumes a leading `from`.
- **Loader**: unchanged for LOADING (it loads a module for any IMPORT node and
  stamps `import_from`). The module-import node rides in `items` like any import.
- **`velo_ast_visible_from`**: the wildcard arm becomes `items.count == 0 &&
  !imp->flag`. A module-import (flag set) falls through to `return false` — its
  members are reached only via `math.x`, never flat.
- **Checker**: `module_lookup(tc, name)` finds a flagged import in `cur_mod`.
  - `check_expr` ATTR case: base is a bare non-local IDENT naming a module →
    resolve `member` among decls with `mod_id == import_from`. A CONST **folds**
    to its value (const_lookup already folds, so the backend never sees the ATTR);
    a task-as-value gets the function-value type. Tag `aux =
    VELO_AST_ATTR_MODULE_MEMBER` (a new −6 sentinel) for the function case.
  - `check_call`: callee is `ATTR(module, fn)` → resolve as a plain call to the
    module's `fn` (args vs params, return type), NOT a method call.
  - A module name equal to a visible decl name → error (the clash rule).
- **Backends** (VM compiler.c + codegen.c): a call whose callee is a
  module-member ATTR resolves the decl by (module name → member) and emits its
  cname. Because slice 1 mangles by module, that IS `velo_user_math___M___sqrt`
  — the SAME symbol `from math import sqrt` produces. Consts never reach the
  backend (folded). So the only backend work is the module-qualified CALL.

**Why it is cheap at the backend:** the resolved decl's cname is what the
declaration already emits (emit_user_name qualifies by `decl->mod_id`). Dotted
access resolves the member to that decl in the FRONT END; the backend emits the
decl's name, exactly as slice 1 resolved a bare imported call.

**The test.** `import math` + `math.sqrt(16.0)` + `math.PI` runs on both
backends and the emitted C compiles, VM↔C parity. `math.e` is lowercase again
(the headline). `import math` beside `task math` errors. A local `math` shadows.
A no-dotted program stays byte-identical.

## 28. Numeric promotions — `bool` → `int` → `float`

> **gitea #81** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

> **Status: not started (raised 2026-07-17).** Small. The value is not the
> feature, it is removing a disagreement between two tables about what a `bool`
> is.

**The contradiction.** The language reference promises:

> **bool is an int** (as in Python): `True`/`False` are `1`/`0` in arithmetic,
> comparison, and bitwise ops.

The checker does not implement that. `kind_assignable` (typecheck.c) is:

```c
return from == TY_INT && to == TY_FLOAT;   /* and nothing else */
```

so today, against the reference:

| | today | |
|---|---|---|
| `x: int = true` | **error: cannot assign bool to 'x' of type int** | but "bool is an int" |
| `x: float = true` | **error** | ″ |
| `x: bool = 1` | error | correct, and should stay |

**Why it surfaced as `sqrt(True)`.** The native registry implemented the
*documented* rule: `VELO_NAT_ARG_NUMBER` counts a bool as 0/1. So `sqrt(true)`
type-checked for years — because `sqrt` was a native ROW, and the row's argument
rule was looser than the language's own. The moment `sqrt` became velo code in
`math` (`889112c`), it obeyed `kind_assignable` instead, and broke. The
narrowing was pinned deliberately (`error_math_bool_arg`), and `bool_is_int_5`
was retargeted onto `abs(true)` to keep testing the native rule — both were the
right calls *given* the anomaly, and both are symptoms of it.

**The fix.** `kind_assignable` accepts `TY_BOOL` → `TY_INT` and `TY_BOOL` →
`TY_FLOAT`; bool → int → float, transitively. **One-way**: `x: bool = 1` stays
an error, because the reference already promises *"a `bool` annotation still
requires an actual boolean value"*. That asymmetry is not a compromise — it is
exactly C's promotion direction and Python's subclass direction. A bool is an
int; an int is not a bool.

**Backward compatible by construction.** Widening only ever ACCEPTS more, so no
existing program can change meaning. The 1230-case corpus staying byte-identical
IS the test — the same shape of claim as §26's mangling slice.

**Flips on landing:** `error_math_bool_arg` becomes an OK case; `bool_is_int_5`
can return to `sqrt(true)`, which is what it was written as; and the reference
loses the paragraph explaining why assignment is the one place bool is not an
int. Check whether any OTHER native row's `ARG_*` rule is looser than
`kind_assignable` while here — the `bool` case is the one that bit, but the
lesson is that two tables were answering the same question differently, and
nothing made them agree.

## 29. The standard library — what to build on the land bridge

> **gitea #82** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

> **Status: roadmap set 2026-07-17.** The bridge (§25 `@extern`) is done and
> `math` proves it. This is the list of what crosses it, ordered by what is
> **unblocked** rather than by size.

**Why it is a backlog item and not a wish list.** Each entry below has a
*prerequisite* that is either already met or named. The order is the dependency
order, not a preference — and two entries are not modules at all but language
work that a module forces into the open.

1. **`limits`** — min/max per core type. **✅ SHIPPED.**
   `src/velo/lang/stdlib/limits.velo` exports `int_max`, `int_min`, `float_max`,
   `float_min`, `float_epsilon` (lowercase, now that dotted access makes
   `limits.int_max` unambiguous). Pure velo, no bridge, no FFI — type-checks and
   lowers identically on both backends, and the cross-module parity is FFI-free
   (the first stdlib parity that runs on a `-DVELO_EXTERN=OFF` build).
   **It surfaced a gap the roadmap had NOT named: `int_min` was unexpressible.**
   Its magnitude `9223372036854775808` is one past `INT64_MAX` and the lexer
   rejects the literal, and `const` took only a `[-] literal` — so `-INT_MAX - 1`
   (the way C's `<limits.h>` writes it) did not parse. **That is closed:** `const`
   now takes a **constant EXPRESSION** (literals · other consts · unary/binary
   operators; `require_const_expr` in typecheck.c rejects a call or any non-const
   node). No backend change — the value is folded in as a cloned subtree and
   lowered by the ordinary emitters, so `int_min` reaches C as
   `(-9223372036854775807 - 1)`, which is `INT64_MIN` with no UB.
   **`inf`/`nan` — the gap `limits` was built to surface — are now closed too:**
   they live in `math` as `math.inf`/`math.nan` (Python's spelling), built from
   `float("inf")`/`float("nan")`. `const` now also accepts a **type-conversion
   builtin over constants** (`call_is_const_conv`, matched by name with a
   `sig_lookup` shadow check), and `strtod` parses "inf"/
   "nan" identically on both backends, so the value crosses with no UB and no
   libffi (only `@extern` *calls* need it — importing `math` for inf/nan does
   not). A conversion-based const folds to its `strtod` rather than a bare
   literal — the value no literal can spell is worth the conversion.
2. **str/list/dict API audit** vs Python — a **gap list before more code**.
   **✅ DONE — see [docs/lang/collections-audit.md](lang/collections-audit.md)**
   (snapshot `b96d2c7`). The audit's finding is that the gaps are not a flat
   checklist: they gate on **three decisions**, and three of the top-four items
   are **language grammar, not library**. (a) Everything is a **free function in
   a flat namespace**, not a method — so every Python method (`s.split()`,
   `d.keys()`) becomes a global name a user task can shadow; the shape decision
   (keep free functions / add `.method()` / namespace as `str.split`) gates
   every "content" gap and must be settled first. (b) Three **operators** are
   missing and no module can add them — `in`/`not in` (none at all; **dict has
   no membership test whatsoever**), slicing `[a:b]`, and `==` on containers
   (`[1,2] == [1,2]` is rejected). (c) A string is **bytes**, so a class of str
   methods (`isdigit`/`title`/`encode`, correct len/index over non-ASCII) is
   **blocked on #4 (char/utf8)**, not cheap. Recommended order lives in the doc;
   the through-line is that the "standard library" is gated first on a few
   operators and one API-shape decision.
3. **regex + r-strings** — velo **already has the engine**
   (`src/velo/lib/regex.c`, Thompson/Pike NFA, in `velo_lib`), so the module is
   a **binding, not an implementation**. The r-string is a lexer rule shaped
   like the f-string one, and **must land WITH regex**: a regex written in a
   normal string is a backslash war, and shipping the module first guarantees a
   corpus of doubly-escaped patterns that the r-string then cannot fix.

   **EXECUTION PLAN (2026-07-18, from exploration — ship r-strings FIRST as its
   own reviewed slice, then the module):**

   *Part 1 — r-strings `r"..."` (small, ~4 changes).* Key insight: keep the
   `r"..."` lexeme intact and have the DECODER auto-detect the `r"` prefix
   (unambiguous — normal starts `"`, f-string `f"`); no flag threading, no
   decode-call-site changes.
   (a) `include/velo/lang/token.h`: add `VELO_TOK_RSTRING` after `VELO_TOK_FSTRING`.
   (b) `src/velo/lang/lexer.c`: a scanner rule beside the f-string one,
   `{VELO_TOK_RSTRING, "r\"([^\"\\\\]|\\\\.)*\"", 0}` — escape-AWARE (so `\"`
   doesn't terminate) but escapes NOT decoded; longest-match beats the `IDENT`
   rule.
   (c) `src/velo/lang/parser.c` (~677, primary switch):
   `case VELO_TOK_RSTRING: kind = VELO_AST_STRING; break;` — an ordinary STRING
   node whose text is the `r"..."` lexeme (docstrings stay `"""` — docstring_ok
   rejects `r"..."`, correct).
   (d) `src/velo/lang/string.c velo_lang_string_unescape`: at the top, if
   `lexeme[0]=='r' && lexeme[1]=='"'`, take a RAW path — strip `r"` prefix + `"`
   suffix, memcpy the body VERBATIM (no escape decoding). The ONLY decode change;
   both backends (compiler.c:400, codegen.c:7092) route through it.
   Semantics = Python's (`r"\d+"`→`\d+`; can't end in an odd run of backslashes →
   the lexer leaves `r"\"` unterminated). Scope to single-quoted (triple-quoted
   raw = follow-up). Tests: a lexer case, parity+codegen `native_rstring`
   (`len(r"\d\w")==4`, `r"\n" != "\n"`).

   *Part 2 — the regex module (larger; a binding).* API: `velo_regex_compile` →
   opaque `velo_regex_t*` → `velo_regex_exec(prog, text, len, &match)` (one-shot,
   `matched` bool + captures) → `velo_regex_destroy`. NO one-call wrapper exists.
   (a) Add `@extern`-able C wrappers to `regex.c`/`.h` (str params, bool/int
   returns — NO opaque handle crosses to velo): `bool velo_regex_search(pat,plen,
   text,tlen)` (compile+exec+destroy internally), optionally `velo_regex_full`
   (anchored) / `velo_regex_find` (offset).
   (b) `src/velo/lang/stdlib/regex.velo` (auto-embedded): `@extern`-bind those
   wrappers (NO `lib=`; a HOST `velo_*` symbol like plugins resolve). Exports
   `search(pattern: str, text: str) -> bool`, etc. Patterns written raw:
   `regex.search(r"\d+", s)`.
   (c) FFI-conditional like `math` (VM needs libffi; codegen emits a direct call;
   `-DVELO_EXTERN=OFF` has no regex on the VM). Tests gated on
   `VELO_LANG_HAVE_FFI`.
   Open question to resolve FIRST: captures/groups need a struct/list across the
   boundary (`velo_regex_match_t` capture array) — DEFER, ship `search`/`test`
   (bool) first. Risks: `@extern` to a HOST `velo_*` symbol (vs external `lib=`)
   — verify resolution works for a stdlib module; and that importing `regex.velo`
   doesn't make `program_is_native` decline the whole program.
4. **`char` + utf8** — the deep pair, and **one question**: what a string *is*
   (bytes today). Together or not at all — a `char` that is a byte is a
   different language from a `char` that is a code point, and picking by
   accident is how a string type gets decided by its first caller.
5. **`datetime`** — mostly velo over `velo_clock_now_ns` (`velo/timer.h`).
6. **`random`** — **two generators, and the split is a testing requirement, not
   a nicety.** The PRNG must be **seedable and reproducible** or it cannot be
   parity-tested (VM and codegen must agree on a *value*); a CSPRNG can only be
   property-tested. Nothing in core today.
7½. **`os` (proposed 2026-07-23)** — env (`getenv`), process (`getpid`), fs
   ops (`remove`/`rename`/`mkdir`/`rmdir`/`chdir`, `stat` via the extern
   struct-by-pointer wrapper — its marshalling is already run-verified).
   Everything binds over `@extern` with zero language work, EXCEPT two named
   prerequisites: (a) **no platform predicate exists** — binding `<unistd.h>`
   breaks MSVC and `@extern` has one header/name spelling; a compile-time
   `platform` const that `@if` folds on is the cheap unlock (and helps every
   portability-sensitive module after); v1 could ship POSIX-only with a clean
   import error instead. (b) **the cooperative runtime excludes blocking
   process waits** — no `system()`; process spawning belongs to the coroutine
   module layer, which is a better shape than Python's anyway.

7. **Generic sort**, **stable by default**, algorithm chosen by the **meta
   layer** — the flagship for Tier 3 (`@fields`/`@for`, §"Velo Meta Roadmap"),
   and the first thing that makes the meta layer *pay* rather than demo.
   Stability is a semantic promise the parity suite pins: a meta-chosen
   algorithm must still be stable by default.

### The API shape — methods + a dunder protocol (decided 2026-07-18)

The audit's finding 1 (everything is a free function in a flat namespace) forced
the shape decision, and it is **methods**, organised in three layers so one rule
classifies every operation:

1. **Dunder protocol** — `__str__`, `__eq__`, `__len__`, `__contains__`,
   `__getitem__`, `__setitem__`, `__iter__`, `__hash__`, `__lt__`, `__add__`, …
   The implementation hooks, implemented by **built-in types *and* user structs**
   (velo already does this for `__str__`/`__eq__`).
2. **Universal surface** — free functions (`len`, `str`, `int`, `float`, `abs`)
   *and* operators (`==`, `in`, `[]`, `for`, `<`, `+`), each **sugar that
   dispatches to a dunder**.
3. **Type-specific methods** — `s.upper()`, `xs.sort()`, `d.keys()`: operations
   with no universal meaning.

**The rule:** does the operation have a cross-type protocol meaning (a dunder)?
→ free function or operator. Is it specific to one type? → method. So a dunder is
*never* a method-only name; it is surfaced universally (`__len__`→`len()`,
`__eq__`→`==`, `__contains__`→`in`). Expanding the dunder API is then a real
payoff, not bookkeeping: adding `__len__`/`__contains__`/`__getitem__`/`__iter__`
lets a **user struct become a first-class container** (`len(x)`, `x in c`,
`c[i]`, `for x in c`), the same way `@derive[eq]` already gives it `==`.

Why methods, and why it is cheap: the receiver's type is **static**, so
`s.upper()` resolves at compile time to exactly the native `upper` does today —
no dynamic dispatch, no vtable, no boxing. And velo **already** parses and
resolves `obj.method()` for structs (`parse_method`, `method_lookup`,
typecheck.c:3473) — extending method resolution so a built-in receiver dispatches
to the native builtins reuses that path.

**Slice order:**

- **S1 ✅ DONE — string methods (proof of shape).** Migrate the 7 unambiguous
  type-specific string builtins to methods: `upper`, `lower`, `strip`, `find`,
  `replace`, `startswith`, `endswith`. Mechanism: in the method-call path, when
  the receiver type is `str`, **rewrite the call into the free-function native
  form the backends already lower** — `s.upper()` → the `BUILTIN_UPPER` node with
  the receiver spliced in as arg0 (the registry arg-counts already count that
  receiver, since the free form was `upper(s)`). No backend change; the
  `__eq__`→method-call rewrite is the precedent. Hard-flip: the free `upper(s)`
  spelling is *removed* (rejected with "call it as s.upper()"), so there is one
  way to spell it and the name leaves the global scope. `len`/`str`/`int`/`float`
  /`ord`/`chr` stay free (protocol / Python keeps them free). Pin with codegen
  parity + a rejection case; the single name→kind map lives in one helper
  (`str_method_kind`) so the two surfaces cannot drift.
- **S2 ✅ DONE** — `in`/`not in` operator, and `contains()` retired.
  A comparison-level binary (bool) for str/list/dict/set: substring / element /
  element / key. `not in` desugars to `not (x in c)`. New `VELO_OP_IN` (VM
  dispatches on the container's runtime kind; list is a scalar value scan) and a
  codegen arm lowering to the typed helper the backend already has
  (`cgstr_contains`, the `list_i64` scan, `cgdict_find >= 0`) — so `in` is native
  for str + Set[int] + Dict[str/int] + List[int/bool]; other element types fall
  to the VM. `velo_lang_string_contains` added for the VM substring test. The
  now-redundant **`contains()` free function is removed** — the free call is a
  type error pointing at `in`, and its uses (tests/examples/bench/docs) migrated.
- **S3 ✅ DONE** — container `==`/`!=` (probe-verified 2026-07-23: list/set/
  dict equality and `!=` run on both backends and lower natively; the ✅ was
  simply never recorded).
- **S4 ✅ DONE** — the container mutators became methods: `xs.append(v)` and
  `s.add(x)` (the only type-specific container free functions; a dict has none).
  Same machinery as S1 (the string-method flip): the method-call path rewrites
  `recv.m(args)` → the free form `m(recv, args)` with `node->flag` set and
  re-checks it — reusing append/add's existing element-type checker branches and
  their BUILTIN_APPEND/SET_ADD lowering, so no backend change. The free
  `append(xs, v)` / `add(s, x)` spelling is retired (a type error naming the
  method); a user `task append`/`add` still shadows, and a flagged rewrite is
  resolved to the builtin before the shadow gate (checker) and with
  `!node->flag` (VM compiler) — the same shadow-hijack fix S1 needed. ~30
  call sites migrated across tests/examples/bench. Follow-on content now that
  the shape is set: dict `.get`/`.keys`/`.values` shipped with S4;
  **`xs.pop()` and `s.remove(x)` SHIPPED 2026-07-23** — the list can finally
  SHRINK (the gap #31's self-hosting notes flagged: the derived traversal
  needed a manual cursor). pop returns the element (a dedicated
  VELO_OP_LIST_POP — the element type is not a native RET kind; codegen reads
  the slot back like an index), faults on empty; remove is order-preserving
  and faults on a missing element (Python's set.remove contract; the runtime
  set REBUILDS its hash index on remove — the probe has no tombstones).
  Method-only spellings, both run-verified in parity incl. the fault paths
  (NOTE the fault must be the LAST observable op in a fault-parity case: the
  native latch runs non-fallible statements after a fault by design).
  **FILED by this slice's review (pre-existing latch-model gap, NOT pop's):**
  a latched empty-container fault hands back a ZERO slot, and a subsequent
  non-fallible statement can deref it — `s: str = xs[0]` on an empty list
  then `print(s)` SEGFAULTS the generated C (the VM faults cleanly);
  `xs.pop()` inherits the identical mechanism. The fix belongs to the latch
  model (skip effectful statements after a fault, or make the slot-read
  helpers yield a safe sentinel the renderer checks), not to any one helper.
  Remaining: list `.sort()` — deliberately NOT shipped small; item 7's
  generic stable sort owns it.
- **S5** — expand the dunder protocol so user structs get `len`/`in`/`[]`/iter.
  **Read protocol SHIPPED 2026-07-18**: a struct that defines `__len__`
  /`__contains__`/`__getitem__` backs the universal `len(x)` / `x in obj` /
  `obj[i]`. Each dispatch rewrites the universal-surface op into an ordinary
  struct method call (`x.__len__()`, `obj.__contains__(x)`, `obj.__getitem__(i)`)
  — the mechanism `__str__`/`__eq__` already use — so **no backend change**; both
  lower it as a method call. Signatures enforced like `__str__`/`__eq__`
  (`__len__` → int, `__contains__` → bool, `__getitem__` → self+index). Deferred:
  **`__iter__`** (the iteration protocol) and **container-of-structs `==`** (the
  VM's value_equal would need to invoke the element's `__eq__`).
  **`__iter__` design (user, 2026-07-18) — AUTO-DERIVED recursive traversal via
  the meta layer, not hand-written:** `@derive[iter]` walks a struct's fields
  (Tier 3 `@fields`/`@for`) to synthesize `__iter__`. **Default: traverse all
  recursive children** (the struct/container-typed fields), **graph preorder**.
  Overridable via meta-declarator args — the **order** (preorder / tree
  postorder / reverse-level-order / BFS) and **which fields are the recursion
  edges**: `@derive[iter(children="left,right")]` (e.g. a binary tree) instead of
  all children. The flagship payoff for the meta layer (see "Velo Meta Roadmap").
  **`@derive[iter]` SHIPPED 2026-07-20 — TREE orders only.** `@derive[iter]` /
  `@derive[iter, preorder]` / `@derive[iter, postorder]` synthesize an
  `__iter__` walking the struct's own-type edges (a nullable `Self` field or a
  `list[Self]`), and `for n in root` / a comprehension dispatch to it through a
  front-end rewrite into `root.__iter__()` — so **no backend change**, both walk
  a plain list. The walk is **iterative over an explicit stack** (a velo list
  cannot shrink, so `sp` is the live depth and a push either reuses a popped
  slot or extends), which keeps a deep graph off the call stack, and it lowers
  **natively on both backends**. A hand-written `__iter__` gets the same
  dispatch (signature enforced: exactly `self`, returns a list).
  **GRAPH (cycle-safe) orders SHIPPED 2026-07-20 — and are now the DEFAULT.**
  `@derive[iter]` / `@derive[iter, postorder]` keep a visited set and so visit a
  shared node ONCE and TERMINATE on a cycle; `@derive[iter, tree]` /
  `@derive[iter, tree, postorder]` are the explicit opt-out (no set, allocation
  free, identical on acyclic data, does not terminate on a cycle). `tree` +
  `graph` together is an error. All four lower NATIVELY on both backends.
  The identity primitive is **`id(x) -> int`** (a new native builtin): a struct
  object's address as an opaque, comparable, hashable token, so the visited set
  is an ordinary already-native `set[int]`. It is deliberately NOT `==` — a
  struct that derives `__eq__` compares structurally, which would conflate two
  distinct-but-equal nodes and silently truncate the walk. `id(None)` is 0.
  Graph preorder marks at POP (one guard site); graph postorder pushes ENTER/
  EXIT frames on a parallel `state` list, so a node is emitted after everything
  it reaches — a true DFS finish order, not a reversed preorder.
  Two gaps shaped the generated code: `{}` parses as an empty DICT and `set()`
  is not lowered natively, so the visited set is seeded `{0}` (the identity None
  yields, which no live node can have) rather than started empty.
  **Deliberately NOT shipped, and why:**
  - ~~BFS / reverse-level-order~~ — **SHIPPED 2026-07-20.** `@derive[iter, bfs]`
    walks by LEVEL and `@derive[iter, bfs, postorder]` reverses it (deepest
    level first, which satisfies "a node after everything below it" by a
    different route than the DFS EXIT frames). `dfs` names the default and
    `dfs, bfs` is a conflict, matching the `tree`/`graph` axis. The synthesis
    shares one body: a queue only GROWS and its cursor is the READ position, so
    a BFS push is a plain append — no slot reuse, no ENTER/EXIT frames — and
    the container/cursor are resolved once per walk (`stack`/`sp` vs
    `queue`/`head`) rather than branched on at every mention. The consequence
    of "no slot reuse" is a different asymptotic from the shape it shares a
    body with: the queue retains every enqueue for the whole walk (a velo list
    cannot shrink), so it is O(edges) where the stack's slot reuse keeps it
    O(max depth). Bounded and correct — each node is expanded once, so total
    enqueues are at most 1 + edges — but worth knowing for a wide graph. Native on both
    backends; the codegen-parity case prints the sequence so a depth-first
    regression is caught rather than a different total.
  - ~~`children="left,right"` edge selection~~ — **SHIPPED 2026-07-20 as
    `@edges[left, right]`**, and it was NOT additive as this entry claimed. A
    `parent` back-pointer is a self-typed field, so inference made it an edge:
    iterating a subtree walked UP to the root and back DOWN into the sibling,
    silently. `@edges` names the edges outright, in the order they are walked,
    and validates each against the struct (unknown field / not a self-edge /
    named twice). Spelled as bare field names rather than a string to re-parse,
    matching `@derive`'s targets. Naming only the back-pointer gives an UPWARD
    walk — the ancestor chain — out of the same machinery, for free.
    Inference remains the default and so remains the trap: a struct with a
    parent pointer and no `@edges` still walks upward. Making that discoverable
    (a note listing the inferred edges) was considered and left out as too
    noisy for the common correct case; the docs call it out instead.
    This was the first part of the redesign in #32 — edges on the type, order
    at the use — to land.
  - **HETEROGENEOUS graphs** (edges to other struct types → `n` is an
    auto-computed sum of reachable types) — a real type-system project
    (reachable-type closure + sum synthesis).
  - **GENERIC structs** are rejected with an explicit error, blocked on a
    PRE-EXISTING gap, not on this feature: a self-referential generic nested in
    a container annotation does not resolve to the monomorphized clone
    (`list[Cell[T]]` in a `Cell[T]` method becomes a list of `Cell[int]` while
    `self` is `Cell___G___int`, and the append is rejected). A hand-written
    `def chain(self) -> list[Cell[T]]` fails identically with no `@derive`
    anywhere. `@derive[str]`/`[eq]` are generic-clean only because their bodies
    never build a container of Self.

**Cross-cutting, and each one bites a stdlib** (all verified against HEAD; none
are the `math` epic's bugs):

- ~~an imported module's **uninstantiated generic** breaks every importer~~ —
  **FIXED (STRUCT half) 2026-09-11**: a methods-bearing generic STRUCT
  imported but never concretely instantiated anywhere in the merged program
  is now dropped, not rejected — see typecheck.c's dead-generic-struct drop
  (gitea #39 follow-up), pinned by codegen.velo's `unused_generic_struct_
  with_methods` / `macro_dead_generic_never_instantiated` and typecheck.
  velo's `method_generic_unused_dropped`. The TASK half still stands
  unchanged: an imported module's uninstantiated generic TASK still breaks
  every importer ("generic task '...' is never called at a concrete
  type..."), narrowed to structs only for now — a generic task has no
  "referenced only as spliced `ast` data, never called" shape motivating
  the same change (see the comment beside the task rule in typecheck.c);
- `program_is_native` gates the **whole merged program**, so one unlowerable
  decl in a library refuses codegen for every importer;
- ~~`emit_extern_includes` writes the header lexeme verbatim with quotes, so an
  `@extern` header can never be angle-included~~ — **FIXED 2026-07-20**: spell
  it `header="<math.h>"` and the generated C angle-includes it (measured: a
  poison `./math.h` with `#error` beside the generated C breaks the quoted
  spelling and not the angled one); any other spelling keeps the verbatim
  quoted include. Pinned by `test_codegen_extern_angle_include`;
- a **`for` loop variable and a later same-named local of a different type**
  collide into ONE C variable, so the emitted C does not compile (`for n in ps`
  binding a `P*`, then `mut n: int = 5`, emits `n = 5` against a `struct P *n`).
  The VM accepts and runs the program, and the codegen GATE accepts it too —
  only the C compiler catches it, so it is a native-lowering hole, not a decline.
  Found 2026-07-20 while writing `examples/derive_iter.velo`; **pre-existing and
  unrelated to `@derive`** (reproduces with no meta layer in sight). It has now
  bitten FOUR times in this one feature's tests and examples, each time worked
  around by renaming a loop variable — which is the argument that closed it.
  **The HOLE is closed 2026-07-20: the gate now DECLINES it.** A decline is a
  contract this backend already has; silently emitting uncompilable C is not, so
  such a program now falls to the VM instead of failing at the C compiler. It is
  not yet LOWERED: representing it needs a C name per (name, ctype) plus per-use
  resolution, which the flat one-declaration-per-name model cannot express —
  that is item #31, where a C AST allocates names rather than emitting them.
  The gate and the emitter share ONE traversal of the binding structure
  (`visit_block_bindings`); expressing it as a second walk was tried and
  under-declined seven shapes — elif chains, try/except, the `with … as` block,
  a plain `name = value`, a comprehension's hoisted variable, a match capture,
  and struct-to-struct (which a `cg_ctype_t` comparison cannot see at all, since
  every struct is CT_STRUCT). The identity compared is what
  `emit_native_type` declares from — the ctype, plus the sdecl for a
  struct/enum — and the question is DIRECTIONAL: can the declaration the FIRST
  binding produces (a PARAM when one matches; the probe is seeded from it, or
  `task f(n: P)` then `mut n: int = 5` is the same hole through the parameter
  door) represent each later binding? A generic struct's instantiation is NOT
  compared: the checker forbids one name holding two instantiations, and a
  pointer compare of the type nodes over-declined `mut b: Box[int] = Box(1)`
  then `b = mk(7)` (annotation node vs call-return node). CT_SUM and
  CT_PROTOCOL — ONE `velo_cgproto` spelling in `emit_native_type` — absorb a
  struct and each other, one-way (a struct-typed declaration cannot store a
  later tagged binding), and absorb no scalar: a sum local re-let at `int` is a
  real collision and declines. A match-pattern CAPTURE coexists with other
  captures but with no other binding kind.
  Measured: all 54 examples still lower natively; a name re-bound at the SAME
  type, a compound assign (`total += v` reads the local, it does not bind it),
  and a sum reassignment (`mut s: Shape = Circle(3)` then `s = Rect(4, 5)` —
  the tagged declaration absorbs any variant) all stay native. Each of those
  three was measured because it over-declined first;
- **`for x in [<comprehension>]`** — iterating an INLINE comprehension —
  declines native (binding it to a variable first lowers fine). Same session,
  also pre-existing and `@derive`-independent;
- ~~a name bound ONLY inside a `with Domain()` block escaped the rebinding
  gate~~ — **FOUND AND FIXED 2026-07-20** (the #33 hole through the Domain
  door, latent until probed). `collect_locals` had no WITH case, so a
  Domain-only name never entered `task_inst_is_native`'s name loop:
  `x: int = await f1` then `x: List[int] = await f2` (both allow-listed forms)
  was accepted natively, and the emitter declared x `int64_t` from its first
  binding — uncompilable C when x was used after the block, and WORSE when it
  was not: a pointer-width `velo_future_get` that silently skipped the list
  deep-copy (a dangling child-pool pointer, and it compiled). Fixed by giving
  `collect_locals` the WITH case (and SELECT: arm captures + arm bodies) —
  pure gain, since the async emitter gathers Domain binds itself
  (`collect_async_locals`) and a sync task cannot contain a WITH. The binding
  visitor also gained the SELECT door: a `case n =` capture is a REAL int
  identity (it is persisted as the CT_INT fallback and the arm stores an int),
  so it coexists with an int binding of one name (pinned native, C output
  matches the VM) and collides with anything else. Pinned by
  `test_codegen_rebinding_in_domain_blocks`; teeth-checked (the test fails on
  the pre-fix gate). **The review of that fix found TWO adjacent select
  holes, both since FIXED (same day):** `native_select_ok` always *claimed*
  "a native-int result" for a case arm but never checked it — a
  `case n = await <List[int] future>` was accepted with the capture declared
  `int64_t` (used as a list: uncompilable C; unused: a raw pointer-width copy
  skipping the list deep-copy) — the gate now requires the case future's
  result ctype to be CT_INT; and `collect_async_locals` did not recurse
  select ARM BODIES, so an arm-body-only local was never declared and the
  emitted C assigned to an undeclared variable — arm-body binds now persist
  like any other function local. Pinned by the parity case
  `select_arm_body_local` (compiles and RUNS the C against the VM) and
  `test_codegen_select_capture_needs_int_future`; both teeth-checked;
- ~~`@derive` synthesis is NOT IDEMPOTENT across two type-checks of one AST~~ —
  **FIXED 2026-07-20.** The injected method survived a first check that failed
  for an UNRELATED reason, and the `method_lookup` guard could not tell "the
  user hand-wrote one" from "we injected one last pass" — so the second check
  of one AST reported `it already declares __iter__ — remove one` instead of
  the real error (it masked a plain `cannot mutate 'u3'` inside
  `assert_codegen`, whose VM-oracle-then-codegen path checks one AST twice —
  legitimately: the entry points are self-sufficient by contract). Now
  `derive_inject` stamps the method with a dedicated `derived` bit on the node
  (`flag` was unavailable — on a TASK_DECL it means async), and the three
  guards succeed idempotently on a DERIVED existing method while still
  rejecting a user-written duplicate; a clone inherits the bit through
  `velo_ast_clone`'s whole-struct copy. Pinned for all three targets by
  `test_tc_derive_recheck_is_idempotent`: a valid program checks clean twice,
  and a failing one reports the SAME real error on both checks (teeth-checked:
  the test fails on the pre-fix code with the fake-blame message);
- ~~a unit test that runs more than 64 VM cases in one process dies with a bare
  `VELO_ERROR_OUT_OF_MEMORY`~~ — **FIXED 2026-07-20.** Scheduler ids were handed
  out by a monotonic counter and never returned, so the space ran out after
  `VELO_CONFIG_MAX_SCHEDULERS` (64) *creates* even though only one scheduler was
  ever live; every `velo_lang_run_vm` creates one, so 65 VM runs in a process
  was enough, and the failure landed on whichever run happened to be 65th with
  no diagnostic. The id space is now a bitmap of ids IN USE, allocated
  lowest-free and **released in `velo_scheduler_destroy`** — only the number
  live *at once* is capped. Exhaustion now reports itself
  (`VELO_ERROR_SCHEDULER_FULL` + a diagnostic) instead of OOM. Reuse is safe:
  `velo_qsbr_online` re-initialises the participant slot and `velo_worker_detach`
  clears the registry slot, and lowest-free keeps a fresh cluster on ids
  0..N-1 for the bus matrix. Pinned by `test_scheduler_ids_are_reclaimed` /
  `_reuses_the_lowest_free` / `_create_refuses_when_all_ids_live`;
- ~~`velo_worker_detach` leaves `tl_velo_this_thread_scheduler_id` naming a
  released id~~ — **FIXED 2026-07-20.** `velo_worker_detach` now restores
  `VELO_SCHEDULER_ID_NONE` (guarded: it unbinds only the thread actually bound
  to the departing scheduler), and every `g_velo_schedulers[tl_id]` site — 9 of them
  across future/io/timer/nursery/supervisor/scheduler/shell_jobs — goes through
  one bounds-and-NULL-checked `velo_scheduler_self()`. So a thread that tears
  its scheduler down can no longer resolve a REUSED id to a live, unrelated
  scheduler and touch its arena, timer heap or ready queue off-thread;
- ~~the engine runner threads never bind themselves to their scheduler~~ —
  **FIXED 2026-07-20.** Every worker thread used to fall back to the default
  `tl_velo_this_thread_scheduler_id` of 0, so on a multi-core cluster **every
  one believed it was scheduler 0** and resolved its arena (single-owner,
  slice-lifetime), its `velo_task_sleep_ms` timer, its `velo_io_wait`
  registration and its nursery/supervisor queueing to scheduler 0 rather than
  its own. `velo_engine_run` now binds the calling thread to
  `engine->root_scheduler` — the one place that fact is known, since the engine's
  root scheduler IS "this thread's core", which fixes every thread entry at once
  rather than asking each to remember. The registry half stays in the cluster's
  setup loop (work-stealing and shutdown walk `g_velo_schedulers[]`, so every core
  must be registered before any core runs), and that loop now calls the new
  `velo_worker_unbind()` afterwards so the setting-up thread stops claiming the
  last scheduler it registered. Pinned by
  `test_each_core_runs_its_own_scheduler`, which runs a probe on every core and
  fails with "core N resolved the wrong scheduler" when the bind is removed.
  **Follow-on:** with nothing relying on it any more, the thread-local default
  is now `VELO_SCHEDULER_ID_NONE` rather than 0 — a thread that has not attached
  resolves to NO scheduler instead of silently aliasing scheduler 0, so the
  missing-initialisation class that hid this bug for the project's whole life
  now fails loudly. That closes the aliasing caveat `velo_scheduler_arena` used
  to document, and one live cross-thread race with it: `velo_future_await`
  compares the future's home against this thread's id, so an UNATTACHED
  resolver thread carrying 0 matched whenever the awaiters' home was scheduler
  0 and took the INLINE `future_wake_awaiters` path from a foreign thread —
  touching another scheduler's single-owner waiter registry instead of going
  through `future_wake_remote`. An unbound thread no longer matches any home;
- VM-compiler diagnostics have **no path** (`velo: 9:33: error`);
- `@compile_assert` **cannot see a `const`** (actions fire before the check).

**Read §26/§27/§28 as part of this item.** The flat symbol space (§26) has
already cost this roadmap three renames; privacy (§27) is what a module needs to
have an inside; promotions (§28) is a contradiction a module walked into.

## 31. Lower to a C AST instead of streaming C text

> **gitea #83** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

**Status 2026-07-20 (later the same day): EXPRESSION-FAMILY PILOT DONE — the
approach HOLDS.** Every kind `emit_native_expr` handled (literals, IDENT,
LAMBDA, CHAIN, BINARY, UNARY, ATTR, CALL, TUPLE/LIST/SET/DICT, INDEX, SLICE)
now lowers to an arena-allocated tree (`cx_node_t`: TEXT / SEQ / IDENT / CSTR /
DELEGATE) built by `lower_native_expr` and serialized by `cx_write` at the
statement boundary; the 721-line streaming switch is DELETED. Generated C was
byte-identical over all 54 examples after EVERY slice (six slices, checked
each), and the full ladder is green. Mechanics that made it safe, for the
statement-family decision:

- **DELEGATE nodes call the existing streaming spelling authorities at write
  time** (`emit_user_name`, `emit_struct_cname`, `emit_native_type`,
  `emit_task_inst_suffix`, …) — the conversion minted ZERO streaming/buffered
  twin pairs (the #30 class). A payload that outlives its building frame is
  arena-copied (the `tsubst_entry sub[]` array; unescaped string bytes before
  their `free`); AST text is borrowed.
- **A temporary CX_LEGACY bridge node** wrapped unconverted kinds and routed
  them to the old switch, which let each slice be byte-checked independently;
  deleted with the last conversion.
- **The arena is `cg_t.cx_arena`** (init/fini bracketing `emit_program` in
  both platform branches) — `velo/arena.h`'s first production consumer, closing
  what item #1 recorded as missing. OOM latches `cg_fail` and builders return a
  shared empty sentinel node, so no NULL-checking discipline is needed.
- Reviewed (full velo-reviewer pass): no Blockers; one Should-fix (two
  streaming wrappers left dead once their arms converted — deleted).

**2026-07-21: the STATEMENT family is converted too** (same discipline, three
byte-checked sub-slices): every sync statement kind — the four ASSIGN target
forms, raise, the compounds (if/while/for's split loop pair, the six-function
match family, try, the with-desugar block), comprehensions, and the
print/render family — lowers through `lower_native_stmt`; the ~850-line
streaming statement layer is deleted. The two statement-specific mechanics:
INDENTATION is captured at build time (`cx_indent` bakes the level into the
tree; the comment delegates, which reach `emit_indent` at write time, restore
`cg->indent` from their build-time `ct`), and `cg->match_seq` is allocated at
BUILD time — build order equals serialize order, so `velo__matchN` numbering
is unchanged. The sub-slice ORDER was load-bearing: leaves first, then every
compound in ONE step, so a converted parent never deferred a legacy child
that could contain a match (which would have renumbered labels).

**2026-07-21, slice 3: the DRIVER/DECLARATION family is converted** (four
byte-checked sub-slices): `lower_native_signature` + `emit_native_task_one`
(each sync C function now builds as ONE cx tree — hoisted-local declarations
plus body — the name-allocation prerequisite), `emit_native_main_task`, the
enum/struct/ctor definitions and protocol dispatch helpers, and the closure
family. Two mechanics worth keeping: each `*_one` emitter WRITES its tree
before restoring `g_tsubst` (type delegates resolve under the active
substitution at write time), and a hoisted-local name is ARENA-COPIED into
its node — so the node never depends on the `local_set_t`'s lifetime, and it
routes through CX_IDENT (a raw-text node loses the C-keyword `_` suffix; a
velo local named `long` broke the parity suite exactly that way, invisible to
the examples corpus). The generic-suffix delegate arena-copies the active
`g_tsubst` at build, same as a call site's.

**2026-07-21, slice 4: the ASYNC run_fn family is converted** (three
byte-checked sub-slices): the task-struct emitter, both spawn emitters,
select, future-fulfill, chan-decode, and the 613-line `emit_native_async_run`
— each run_fn now builds as ONE cx tree. The dual state-number invariant
carries over unchanged: `native_async_state_count` predicts structurally, and
the run's `int state` local (threaded into `lower_native_select`) bumps at
BUILD time in lockstep — build order equals serialize order, the `match_seq`
argument again. The gate/emitter-disagree bail inside a Domain block now
cleans up (flags, locals sets) before returning, since the tree write it
abandons happens at the end of the function.

**2026-07-21, slice 5: the MIGRATION IS COMPLETE.** The program orchestrator's
prelude/includes/fwd-decl fragments and the @extern glue (wrappers +
includes) now build trees; the last streaming wrapper shims are gone. What
remains streaming is the DESIGNED write-time layer only: `cx_write` itself
and the spelling authorities its delegates call (`emit_user_name`,
`emit_native_type`, comment reflow, mangling, `emit_extern_lit`), plus the
clang-format pass. The per-declaration lower-then-write-immediately boundary
is kept deliberately — type delegates resolve under the active `g_tsubst`
window at write time, so a whole-program deferred tree would be wrong.

**2026-07-23, THE PAYOFF LANDED: NAME ALLOCATION.** A sync function body now
declares one C variable per (name, declared identity): a binding REUSES the
newest allocation its declaration can represent (the directional absorb rule
— what keeps every non-rebinding program byte-identical, since a binding
fully re-initializes) or mints `x___R___2` (a new reserved `___R___` joint in
mangle.h, lexer-pinned). Uses resolve to the path-current allocation during
the linear body build, saved/restored/merged around branch arms exactly as
the checker's poison merge — which is what makes resolution well-defined (at
every accepted use, one type). The body BUILDS FIRST and the declarations
build after, from the allocation list — the restructure only the cx tree
allows, and the reason streaming could never do this. The rebinding gate
clause is DELETED for sync bodies; the shapes it declined (linear re-let,
loop-var reuse, branch-local divergence, param rebinding, sum/proto scalar
re-lets, self-referential rebinds — value built BEFORE the bind) now lower
natively, run-verified by six codegen parity cases. Kept declined
(documented residue): a capture mixed with a statement binding; a rebinding
through a comprehension (target-init/iterable interleave); a cross-type
rebind INSIDE a loop body — across the back-edge a top-of-body use reads the
PREVIOUS iteration's binding, which per-iteration path tracking cannot see
(found adversarially in review; the VM independently mishandles that shape —
it re-reads a str pointer as an int — so declining keeps the backends
agreeing); ASYNC bodies (the persisted-struct allocation is its own
follow-up); and a task RETURNING a sum (the pre-existing untagged-return
gate, unrelated to rebinding).

**2026-07-23, the loop back-edge CHECKER hole is CLOSED** (the follow-up the
name-allocation review filed): while/for now merge the body's EXIT state
back into its ENTRY and — only when that merge poisons something — re-check
the body under the merged state, so a top-of-body use of a name rebound
mid-body at another type errors (the same poison rule as branches; the
for-loop header re-defines its var AFTER the merge, since it re-initializes
every iteration). Ordinary loops still check once. With the checker owning
the rule, codegen's stopgap in-loop-rebind decline is DELETED: the accepted
shape (no top-of-body use) now lowers natively, run-verified
(`rebind_loop_no_top_use`), and the divergent shape is rejected before any
backend sees it — the VM's garbage-read on it is gone.

**2026-07-21, the precursor the design probe found: divergent branch
rebinding used to CRASH THE VM.** Probing the rebinding acceptance surface
(hand-run programs before designing — the standing habit) found that
`if c: mut x: int = 1 else: mut x: str = "a"` followed by `print(x)`
SEGFAULTED: the checker's linear walk recorded whichever arm it checked
last, and the VM dereferenced the other arm's value through it. FIXED
(checker-only): mutually-exclusive paths are now snapshot-and-MERGED —
a name two paths leave at structurally different types is POISONED (its
use is a type error naming the rule; a fresh binding un-poisons); branch-
LOCAL divergence and same-type merges stay legal. Applied to if/elif/else,
while, for (the body may run zero times, so exits merge against entry),
match arms, select arms, and try handlers (merged against the body's
exit — a handler runs after a partial body). The comparator is the
monomorphization identity (`inst_type_same`), NOT the argument-blind
`type_same` — a `Box[int]`/`Box[str]` divergence crashes a field read just
like a scalar one. Zero false positives across the whole corpus (88/88,
54/54, byte-identical); teeth-checked (the pinned assertion fails on HEAD).
This settles the contract name allocation builds on: at every accepted USE,
a name has exactly one type.

**Proposed 2026-07-20 (the original case, kept for the record).** `codegen.c`
builds its output by writing
C text directly: **12203 lines, 1130 `fputs`/`fprintf`/`fputc`/`fwrite` calls,
and a gate/emitter split spanning 172 `native_*_ok` call sites against 291
`emit_native_*` references.** The proposal is to lower a checked velo AST into a
**C AST** and serialize that, rather than emitting text as the walk proceeds.

**This is not a tidiness argument — three defect classes in this file are
consequences of streaming, and each has actually bitten:**

- **Gate/emitter drift.** The architecture note in CLAUDE.md warns about it in
  capitals because it is a *segfault*, not a decline: `native_*_ok` decides a
  construct is lowerable and `emit_native_*` walks into it with uninitialised
  state. It happened for `pass`. It is structural — two traversals that must
  agree — and a C AST collapses it: lowering becomes "velo AST → C AST, or
  fail", so **the gate IS the lowering**. One traversal, and the drift is
  unrepresentable rather than merely tested for.
- **Names are emitted, not allocated.** A `for` loop variable and a later local
  of a different type collide into one C variable, and the emitted C does not
  compile (logged in the cross-cutting list above). Both backends accept the
  program; only the C compiler objects. With a C AST carrying scopes,
  allocating a distinct C name is a pass over the tree; today it is an `fputs`
  of the velo identifier at whichever of ~30 sites got there first. This bug bit
  `examples/derive_iter.velo` THREE times while that example was being written —
  each time worked around by renaming a variable.
- **Streaming/buffered twin pairs.** #30 records the shape: `emit_mangle_ctype`
  vs the `fn_sig_mangle`/`struct_suffix_buf` sinks, `emit_struct_suffix` vs
  `struct_suffix_str` — one
  streams unbounded, one truncates into a caller's buffer, and defect v3 was
  exactly them disagreeing. The split exists ONLY because output is streamed.
  Build a tree and serialize once and the pair collapses to one function.

**Design note that matters more than it looks: ARENA-ALLOCATE the C AST.** The
two review Blockers in the `@derive[iter]` work were both ownership defects in
hand-rolled AST construction (a use-after-free, then a leak on an `&&`
short-circuit). A second hand-owned tree doubles that surface in the file where
it has already cost the most. Bump-allocate the C AST and free it wholesale and
the class cannot occur — and it gives `velo/arena.h` the **production consumer**
item #1 still records as missing.

**What this does NOT fix**, and should not be sold as fixing: ctype selection,
monomorphization, and the nativeness *decision* itself are judgement spread
across the walk, not emission. Roughly half of `codegen.c` is unaffected.

**The migration is unusually safe here, because the verification already
exists.** The corpus is byte-identical-checked across 47 examples and
`assert_codegen` compiles and RUNS the generated C against the VM oracle. So:
convert ONE construct family (expressions are the natural first), require
byte-identical output over the corpus, and keep the parity suite green. If it
holds, the approach is proven on a small surface; if it does not, that is
learned cheaply. Do NOT convert the whole file in one step — there would be
nothing to diff against.

### Self-hosting (writing codegen in velo) — a SEPARATE and much larger bet

Raised alongside the above. Worth keeping apart, because the payoff is
different: a velo-written compiler would mostly buy **dogfooding**, not codegen
quality. Writing one real, large program in velo is the fastest way to find the
language's holes — this single session surfaced `list.pop` missing (a list
cannot shrink, which is why the derived traversal needs a manual cursor), no
multi-line call arguments, `set()` not lowering natively, the empty-set-literal
gap (since FIXED 2026-07-20: a `Set[T]` expectation disambiguates `{}` into an
empty set — checker node rewrite, both backends, parity-pinned), and a
comprehension declining as a `for` iterable.

Against it: a bootstrap problem on top of a full port of the AST to sum types,
and a long stall in feature work. And the two changes must not be combined — a
rewrite that changes both the implementation language AND the architecture has
no working reference to diff against, which is precisely what makes the C AST
migration above safe.

**Recommendation: do #31 in C, incrementally; decide self-hosting separately
and later.**

### Evidence from the loop-variable decline (2026-07-20)

Closing the loop-variable hole took FIVE attempts, and each wrong version failed
on a DIFFERENT missing concept. That is what a bug sitting at the intersection
of several implicit ideas looks like, and it is the concrete case for this item.

**The root is an impedance mismatch, not a faulty function.** Codegen models a
function's locals as a flat `name -> one C declaration` map, hoisted C89-style.
velo lets a name hold DIFFERENT types over its lifetime, and its scope is FLAT
while its syntax is nested (a name bound inside a branch is visible
function-wide). Those two models cannot be reconciled by a predicate — which is
why the fix could only ever be a refusal, not a lowering.

| what broke | the concept the code never named |
|---|---|
| comparing `cg_ctype_t` alone | it is an EMISSION CATEGORY, not a C type — every struct is `CT_STRUCT`. The **declared C type** existed only as `emit_native_type`'s behaviour, never as a value |
| hand-writing a second walk | **the binding traversal** existed once, inside a first-match finder — a search, not a structure anything could iterate |
| comparing `inst` by pointer | **no canonical type equality**: the same velo type is a different node depending on provenance (annotation vs call return) |
| treating `+=` as a binding | `VELO_AST_ASSIGN` means BOTH introduce-a-binding and mutate-one, told apart only by `op` |
| treating a sum reassign as a rebinding | `CT_SUM` is a REPRESENTATION, not a type — several velo types map onto it, and assignment CONVERTS rather than requiring identity |

**A C AST makes four of those five explicit rather than implicit:** the declared
type becomes a constructed node instead of an emitter side effect; name
allocation becomes a pass over scopes instead of an `fputs` of the velo name;
and "would these two collide" stops being a predicate that must be got right and
becomes a question the structure answers. That is the same argument as the
gate/emitter drift above, arriving from a second direction.

**The fifth wants fixing regardless of #31:** `cc_type_eq` (structural type
equality) EXISTS — as a `static` in `compiler.c`, the VM backend. The C backend
cannot reach it, which is why the fix fell back to pointer comparison and
over-declined real code. Promote it to a shared seam. This is #30's shape again:
two places must agree and only one has the tool.

## 32. Traversal at the USE site — `preorder(root)`, and `for node, path`

> **gitea #84** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

**Proposed 2026-07-20 (the user's), partly shipped.** The critique that opened
it: **a traversal is a property of the USE, not of the type.** `@derive[iter]`
bakes ONE walk into a struct, but the same tree wants preorder here, reverse
postorder there, and sometimes to walk *upward* — and the caller, not the
declaration, knows which.

The proposal decomposes into four parts with very different costs. Splitting
them is the point; "move it all to the `for`" bundles a shipped fix with a
language feature.

| | belongs to | status |
|---|---|---|
| which fields are **edges** | the **type** — invariant across every walk | ✅ shipped as `@edges` |
| which **order** | the **use** — the whole critique | open, below |
| **direction** (down vs up) | the **type**, as a different edge set | ✅ falls out of `@edges[parent]` |
| **path** / where you came from | needs destructuring first | blocked, below |

### Already done — `@edges`, and upward walks for free

`@edges[left, right]` fixed a live silent bug (a `parent` back-pointer was
inferred as an edge, so iterating a subtree walked the whole tree), and
`@edges[parent]` turned out to give the ancestor chain with no new machinery.
Two of the four asks, delivered by the same small change.

### Open — the ORDER moves to the use site

```python
for n in preorder(root): ...
for n in postorder(root): ...
for n in ancestors(node): ...      # or leave this to @edges[parent]
```

Today the order is spelled on the struct (`@derive[iter, bfs, postorder]`), so
one struct gets one walk. Moving it to the call site is the actual redesign.

**What survives, and it is most of the cost:** the synthesized BODY — correct
iterative walks (never recursion), cycle safety via a `set[int]` keyed on
`id()`, native lowering on both backends, eight shapes with teeth-checked
tests. None of that changes. What moves is only WHERE the knobs are spelled:
instead of baking one configuration into one `__iter__` per struct, the checker
synthesizes per (struct, order) actually used. `@edges` stays on the type
either way, which is why it was worth shipping first.

**Open design questions**, none blocking but all worth settling before code:
- Are `preorder(...)` etc. BUILTINS whose element type is the argument's struct
  (like `id()`, but returning `list[S]`), or does the surface stay `@derive`d
  and only gain a per-call selector? A builtin is the cleaner read and the
  bigger change.
- What happens to `@derive[iter]` — kept as the "one obvious default" spelling,
  or deprecated once the call-site form exists? Shipping both and keeping them
  agreeing is its own cost.
- Does a call-site walk still need `@derive[iter]` present at all, or does
  `@edges` alone make a struct traversable?

### UNBLOCKED — destructuring SHIPPED (misfit #4 slice 4, 2026-08-07)

All three forms now exist: `a, b = t` (a parser desugar to per-position
constant-index reads — both spellings, rhs evaluated once, plain-name
targets only), `for k, v in d` (the value bound from the entry the
iteration already stands on, both backends — no O(n^2) re-find in C),
and `for a, b in xs` over a tuple-element sequence (a checker rewrite
to a minted loop var; a HOMOGENEOUS tuple element lowers natively too —
only a heterogeneous element still declines to the VM).
`d.items()` remains deferred on that heterogeneous list-of-tuple gap.
(`a, b = await f` also declines natively — the desugar's unannotated
LET inherits the pre-existing unannotated-tuple-await decline; not a
destructuring bug.) `for node,
path` is therefore purely a traversal-design question now.

Once it exists, what `path` should BE is still open: the immediate predecessor
("where we came from"), or the full ancestor list. The full list allocates per
node and is `O(depth)` each; the predecessor is one slot and composes with
`@edges[parent]` for the rest. Prefer the predecessor unless the full path is
actually wanted.

**Sequence: destructuring (for dicts) → order at the use site → `path`.**

## 34. Region-slot escape gate: recurse into callee bodies (option A)

> **gitea #85** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

The per-binding region-slot reclaim (option B, shipped 2026-08-02) bounds a
by-ref await/select/recv binding's live regions at one per binding — but only
when the escape gate (`binding_value_escapes`, codegen_gate_escape.c) can prove every
use consumes the value. Its interprocedural arms (`f(nm)` with word-typed
other-params and return, and `print`) are bounded by
`interproc_channels_closed`: they decline whenever the program uses exceptions
OR declares any `@extern` task, because the callee's BODY is never analysed —
a bodied one-hop wrapper around an extern (the stdlib's own shape:
`regex.search` → `_search`) can retain the region pointer past the call, and
both that shape and `print`→`__str__`→extern were demonstrated
heap-use-after-frees against an unbounded gate during review.

**Narrowed once, from a PRESENCE test to a SINK test (2026-08-28, gitea #45
item 1).** `program_declares_pointer_taking_extern` now counts only an extern
with at least one non-scalar parameter: an extern retains a region pointer
only if it is HANDED one, a call site hands it exactly its declared
parameters, and a parameter the boundary classifies as a C scalar
(`velo_lang_extern_scalar_ctype`) crosses by value. It is a whitelist —
`str`, a handle, `Out[T]`, a container, a dotted or generic annotation and an
unannotated parameter all still taint — so `math` (float -> float throughout)
and `secrets` stop disabling the arms while `regex`/`sys`/`datetime`/`pq`/
`sqlite3`, every one of which takes a `str` or a handle, still do. MEASURED
on a bounded await loop consumed only by a word-returning helper: `import
math` alone took it from 2 live regions at any N to N (10 000 live at
N = 10 000; peak RSS 8.4 MB vs 2.2 MB), and the narrowing puts it back at 2.
Teeth: with the predicate forced to `false` — the maximally over-eager
version — a program whose extern genuinely retains (`putenv`) reports an
AddressSanitizer heap-use-after-free at the later `getenv` read, and is clean
with the predicate as shipped.

The remaining bound means any program importing `regex`/`sys`/`datetime`
loses both interprocedural arms wholesale (the len / send / word-field /
None-compare / spawn-deep-copy arms are unaffected). Option A buys that back:
recurse into the callee body — require
`!binding_value_escapes(callee->mod_id, callee->b, param)` for the parameter
receiving nm, with a visited set / depth guard for (mutual) recursion, and the
same treatment for a struct argument's `__str__` under print. The
must-not-reclaim corpus (`region_slot_declines_*` in tests/lang_cases) is the
regression floor any sharper analysis must keep; the extern-reach case is
written so option A must still decline it (the wrapper genuinely calls the
extern).

**Two other reclaim disciplines were evaluated against the same measurements
and NOT built.** A RECYCLING pool (hand a freed region back for the next
crossing instead of destroying it) cannot know a region is un-borrowed any
better than `free` can: `velo_region_t`'s state machine is
BUILDING -> SEALED -> ADOPTED with no borrow count, so recycling would need
the same proof the escape gate already computes — and where that proof
exists the slot already bounds the binding at one region, leaving recycling
nothing to buy. LOOP-BOUNDARY reclaim keyed on scope (free at the loop bottom
the regions an iteration adopted, when every borrowing local is
iteration-scoped) is STRICTLY MORE AGGRESSIVE than the slot, which frees at
the next crossing — i.e. later — so it declines everything the slot declines
except the one narrow shape where the alias is itself loop-body-scoped and
dies at the bottom. It also cannot touch the extern class at all, since a C
callee that retains a pointer retains it past a loop bottom as readily as
past a re-adopt. Narrow win, whole new emission point and proof obligation:
option A dominates it.

**AS LANDED (#85).** `interproc_channels_closed` /
`program_declares_pointer_taking_extern` are gone — deleted, not deprecated,
since after this both interprocedural arms are per-call. `binding_value_
escapes` now threads a `seen[]`/`nseen` visited stack (the same shape
`native_gen_body_ok_r`'s delegation cycle guard uses, capped at the same
class of constant: `VELO_CG_ESCAPE_GATE_MAX_DEPTH` = 32, matching
`VELO_GEN_GATE_MAX_DEPTH`) and a new `callee_param_safe` that recurses into a
callee's own body under the callee's OWN parameter spelling — `f(nm)`'s
parameter name in `f`, not `nm`. Four call shapes now go through it:

- **A plain call** (`call_consumes_binding_safely`): the parameter receiving
  the tracked binding is proven safe by recursing into the callee, rather
  than requiring the whole program's externs closed.
- **`print`'s struct/sum argument** (`print_arg_str_safe`): a `CT_STRUCT`
  argument recurses into its own `__str__` (absent = the opaque form, safe
  unconditionally); a `CT_SUM` (sum) argument recurses into EVERY declared
  variant's `__str__` that has one, mirroring `lower_render`'s own per-variant
  dispatch — "sum dispatch = all impls".
- **A method call whose RECEIVER is the tracked binding**
  (`receiver_call_consumes_binding_safely`, a widening beyond the original
  design note above): a concrete struct method recurses into its one body; a
  PROTOCOL-dispatched receiver recurses into EVERY satisfying implementation
  via `proto_dispatch_impls` (the same membership rule the async dispatch
  switch already uses) — "protocol dispatch = all impls" too, declining if
  any impl escapes or if the impl set is empty/over-cap.
- **Extern-reach and unresolvable callees stay hard escapes**:
  `callee_param_safe` returns `false` (escape) for a body-less decl unless it
  is `@native` (trusted exactly as `program_declares_pointer_taking_extern`
  used to trust it), and for a `NULL` callee — including a method/protocol
  call `callee_task_decl`/`callee_method_decl` cannot resolve to a single
  owner, which is genuinely "unresolvable" only outside the two receiver
  shapes above.
- **A callee already on the visited stack is an escape, not an optimistic
  pass** — unlike the generator gate's cycle rule, a MUST-NOT-ESCAPE analysis
  cannot assume a callee mid-proof is safe; this is what makes a mutually
  recursive pair terminate in O(1) extra frames instead of looping.
- **Hitting the depth cap is a named, LOUD `CG_DECLINE`** (never a silent
  `return false`), verified against a 40-hop forwarding chain: the cap fires
  at hop 32 (`decline: f31@…: region-slot escape recursion exceeds
  VELO_CG_ESCAPE_GATE_MAX_DEPTH`) while the REST of the program still
  natively compiles and runs — the cap declines only that one binding's slot,
  never the whole program (`why_not_native_escape_gate_depth_cap` in
  `tests/system/run_tests.py`, the one row in that family whose `expect_rc`
  is 0).

**The measurement, repeated.** `region_slot_extern_present_unreached`
(`tests/lang_cases/codegen/`) is the #45-item-1 shape with the narrowing
undone on purpose: a pointer-taking `@extern` is declared AND present in the
program, exactly as `math`'s or `regex`'s is, but the tracked binding's own
call graph never reaches it. Before this landed such a program lost the slot
program-wide (the #45 measurement: N live regions at N iterations instead of
2, 8.4 MB peak RSS against 2.2 MB); after, the binding still reclaims — the
companion text pin in `tests/unit/test_lang_codegen_*.c` asserts the
`___I___brgn` field and the `velo_region_destroy` reclaim call are both
present.

**Fence-lift + teeth (ASan), gitea #85.** Forcing the maximally eager gate
(the old `interproc_channels_closed` returning unconditionally `true`) and
sweeping the must-not-reclaim corpus under `tools/parity-asan.sh` reproduces
exactly the two heap-use-after-frees review already knew about
(`region_slot_declines_extern_reach`'s `s`/`keep` wrapper and its `b`/
`Box.__str__`), plus a third this slice ADDED coverage for: a protocol
dispatch with one safe and one escaping implementation
(`region_slot_protocol_dispatch_declines`'s `Safe`/`Leaky` pair). All three
were reproduced for real (not merely argued) with a throwaway `probe.h`/
`probe.c` fixture library (a `putenv`-style raw-pointer store + a read-back
that touches the stashed pointer): under the CORRECT gate all three run
clean (pool fallback, freed only at terminate); with `callee_param_safe`
neutered to `return true` unconditionally, all three report
`AddressSanitizer: heap-use-after-free … in velo_cg_extern_str`, freed by
`velo_region_destroy` at the binding's own re-adopt and read back through the
extern's stashed pointer — the exact mechanism the design predicted. The
admitted (non-extern) new shapes — a two-hop interprocedural chain, a
mutually recursive pair (declines, but must terminate — no infinite
recursion), a `__str__` that only reads word fields, and a protocol dispatch
with every impl safe — were swept the same way and are ASan-clean.

**Deliberately NOT widened, and why it is still sound.** `print_arg_str_safe`
only recurses when the tracked binding's OWN top-level ctype is `CT_STRUCT`
or `CT_SUM` — a container of structs (`print(xs)` where `xs: List[Struct]`)
still falls back to the old blanket rule for that argument position (which,
with `interproc_channels_closed` gone, means it now escapes unconditionally
rather than merely whenever some other extern exists — a narrower ADMIT set
than before for this one shape, never a wrong accept: `binding_value_
escapes`'s "err hard toward declining" posture makes this a safe, if
conservative, regression to close in a follow-up rather than a soundness
gap). A `nm.method(...)` receiver call where `nm` is a plain (non-protocol)
struct pointer, but a BUILTIN string/list/set method rather than a resolvable
user method, likewise still escapes (`callee_method_decl` returns `NULL` for
it, read as "unresolvable callee" — unchanged from before this slice).

> **gitea #86** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

From the async-eu-match review (2026-08-03). `eu_match_capture_ctypes_
consistent` (codegen_gate.c) declines two arms of ONE eu match capturing a
name at different ctypes — but the "one C variable per name" invariant is
per-TASK, not per-match (`match_capture_type` walks the whole body), so
two variants still emit non-compiling C (loud, not a wrong answer):
the same collision across TWO eu matches in one task, and the identical
pre-existing hole in CT_SUM sum matches. The right seam already exists:
`local_decl_represents` (codegen.c ~4033) has a capture arm that blesses
capture-vs-capture UNCONDITIONALLY without comparing ctypes. Teach
`rebind_probe_visit` to compute a capture's ctype (it has the arm node;
`find_pattern_capture(b->a, name, len)` is what `take_match_capture`
uses) and fall through to the existing ctype/sdecl comparison — that
closes all three variants in the one place the rule lives, and the gate
helper can then be DELETED.

**Deleted (gitea #782):** a lazy generator's step struct now keeps one
member per (name, identity), every capture store resolving its own member
(`lower_match_capture_target` / `cg_frame_spelling`), so the generator-body
helper went with the fence it belted (pin `retype_gen_eu_match_captures`).

## 42. A desugared BLOCK beside a park in a Domain body declines — STALE, both halves

> **gitea #87** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

Filed 2026-08-07 while pinning destructuring: a statement-position BLOCK
(the with-file desugar, now also the destructuring desugar) inside a
`with Domain()` body that ALSO parks was said to decline, the fix being
a BLOCK arm in emit_async_branch and the Domain gate.

RE-MEASURED 2026-08-14 (before implementing it) and BOTH HALVES ARE
WRONG. Kept rather than deleted, because the entry was acted on once
and the next reader deserves the disproof rather than the claim:

- The DESTRUCTURING half already lowers. `x, y = mk(5)` beside an
  `await` in a Domain body is PARITY ok, and a teeth-check with both
  candidate files reverted to HEAD still passed — so a later slice had
  fixed it out from under this entry.
- The WITH-FILE half is not a BLOCK gap at all. `native_stmt_ok`
  already recurses into a statement-position BLOCK. What declined was
  the `!` INSIDE it, reproduced with a bare `f: File = open(...) !` in
  a Domain body with no block anywhere, declining identically.

BLOCK arms for both the gate and the emitter were written and built:
they changed the decline MESSAGE and lowered nothing, and were
reverted. SUPERSEDED by the error-escape-join work: `fail` escaping an
open Domain now joins the block, the root-position `!` half shipped with
#42b (see backlog-done.md), and the with-file shape waits on a BURIED-escape
walker arm — its desugared `!` sits inside the with statement, which no
walker arm claims — never on a BLOCK arm.

A BACKLOG ENTRY IS A CLAIM WITH AN EXPIRY DATE, exactly like a code
comment citing another item's limitation — and nothing re-checks it
when the thing it describes is fixed elsewhere. Re-measuring both
halves cost far less than the implementation they would have
justified.

CLOSED 2026-09-26 (gitea #87). Re-measured again before implementing:
the buried-`!` half above was still accurate — the LET-TRYPROP-root arm
(#42b) only ever fired for that exact shape at the level `domain_branch_ok`
/ `emit_async_branch` were CURRENTLY walking, and the with-file desugar
(`parse_with_file`) wraps the LET, its `defer: close(name)`, and the
spliced body in ONE BLOCK before splicing THAT in as a single Domain-body
statement — one level deeper than either walker looked. The fix this
time IS a BLOCK arm, on both sides, but not the one the original 2026-08-07
entry proposed: rather than a bespoke emitter case, each arm simply
recurses the SAME function (`domain_branch_ok`/`emit_async_branch`) on the
nested block, so any statement it hides — the LET's own TRYPROP, a `fail`
or `!` in the spliced body, a nested park loop, a `break`/`continue` — gets
exactly the arm it would get one level up, rather than being read as one
opaque statement whose escape has "no walker arm". Pinned by five
codegen-parity cases (`native_domain_with_file_tryprop_ok`,
`_tryprop_escapes_joins_child`, `_body_escape_closes`, `_in_park_loop`,
`_break_closes`), each folding an fd-count-restored check
(`path.dir_request`, #246's before/after-equality discipline) into its
return value, plus `tools/parity-asan.sh` on the same five.

A review round found the fix's own scope wider than its first comments
claimed, plus a second, genuine emitter-crash regression the review did
not catch and this session's own further probing did:
  - the BLOCK arm is GENERIC recursion, not with-file-specific — it also
    covers `desugar_unpack` (parser.c)'s destructuring assignment when its
    rhs is itself fallible (`a, b = pair() !`), which produces the
    IDENTICAL spliced-BLOCK shape (that desugar's own doc names "the
    with-file discipline" for exactly this reason). Comments corrected;
    pinned by `native_domain_unpack_tryprop_ok`.
  - `async_branch_ok` (the NON-Domain twin, gating a park-bearing `if`
    branch / coop-loop body with no enclosing Domain) got a matching
    BLOCK arm too, for symmetry with `emit_async_branch`'s unconditional
    one — harmless before this (a with-file with no park of its own
    already lowered through the sync fallback), pinned by
    `native_coop_with_file_ok` for that regression coverage.
  - MEASURED, not reasoned: a REAL park (`sleep`/`spawn`+`await`) buried
    inside a with-file's own spliced body — reachable both beside a
    Domain (already true of the FIRST commit above, independent of the
    `async_branch_ok` change) and inside a non-Domain coop loop — made
    `--emit-c` ABORT with `Assertion '!state_drift' failed` in
    `emit_native_async_run`, rather than lowering or declining.
    `native_block_park_count` (the STATEMENT-KIND walker that sizes the
    resumable-state array — unlike `node_count_escape_joins` /
    `node_count_domain_loop_escapes`, which are generic `a`/`b`/`c`/`items`
    recursors with no per-kind dispatch and so already saw through the
    BLOCK) had no BLOCK arm and silently under-counted the hidden park.
    Fixed by giving it the same BLOCK arm as the other three walkers.
    Pinned by `native_coop_with_file_body_park` (the non-Domain shape) and
    `native_domain_with_file_body_park` (the Domain-side twin, which
    aborted on the FIRST commit alone). `tools/parity-asan.sh` clean on
    all four follow-up cases.

## 43. utf8-module — the deferred codepoint-view stdlib module (tag: utf8-module)

DEFERRED by the user (2026-08-07) after the misfit-#6 review: the model
stands (str = UTF-8 bytes, char = code point — velofmt-gaps.md D6,
commit 3a792fe), and the module is the Go-style explicit split's second
half, to be built WHEN A REAL CONSUMER APPEARS (the TCP arc's text
protocols are the likely one). The census's design, so it need not be
re-derived: mostly PURE VELO over the existing seams — utf8.decode(s)
IS s.chars(); utf8.encode(cs) = a join over [str(c) for c in cs]
(linear once `join` exists); utf8.count = len(s.chars()) or a thin
builtin over velo_utf8_count; utf8.valid needs the NON-FAULTING probe
(chars() as `list[char] ! ValueError` provides it via match);
utf8.rune_at/next = thin builtins over velo_utf8_decode (pure-velo
would DUPLICATE the codec — keep the one-decoder discipline, so thin
builtins). Case mapping (upper/title/casefold beyond ASCII) needs
Unicode tables — the real cost, same under every model; source or
generate them only when wanted. Precedents: math.velo (@extern),
limits/sort.velo (pure velo, FFI-free both backends).

## 44. Native lowering of the fallible chars() union (list ok half)

> **gitea #88** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

The runtime-receiver `s.chars() -> list[char] ! ValueError` (misfit-#6
commit B) runs on the VM; the C backend DECLINES it because the eu
machinery admits only scalar/str/struct ok halves (ctype_of_type's
ERRUNION arm; eu_cname_buf's whitelist — which is ALSO the await
gate's admission, so widening the namer must come with an explicit
ok-half restriction on the await/select eu legs or crossing would be
silently admitted without a copy path). Work: the ERRUNION list-ok
admission + a "listc" name token via the shared ct token table + an
EU_FAM_CHARS builtin family with a velo_cgchars_eu wrapper (the
emit_conv_eu_wrapper pattern) + statement-guard integration + parity.
LITERAL receivers stay infallible and native (compile-validated), so
every corpus example lowers today regardless.

## 45. `@derive` ordering: `set[P]` / `dict[P, V]` as a STRUCT FIELD falsely rejects

> **gitea #89** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

> **RESOLVED by gitea #89** (2026-09-24, f10f15c6): `hashable_key_ok` asks `struct_is_hashable`, which also reads the struct's `@derive` mask, so a field check that runs before synthesis agrees with the body check that runs after it.

A struct FIELD of type `set[P]` or `dict[P, int]` where `P` carries
`@derive[eq, hash]` is rejected with "needs both __eq__ and __hash__",
while HAND-WRITTEN dunders in the same position are accepted — the
field-annotation check runs before the derive pass synthesizes the
methods. Pre-existing on the set side; the dict-key unification slice
opened a second door to it (found in that slice's review). Fix: order
the derive synthesis before field-annotation checking, or make the
field check consult the decl's derive metas.

## 47. Sync call to an async task — slice A shipped; the widenings

> **gitea #90** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

The sync-call-to-async ruling (census Tier-1 #2): `v = slow(7)` where
`slow` parks now lowers natively as spawn + immediate await (the
caller becomes an implicit owner — nursery init at entry, drain-join
at body end — or rides the enclosing Domain's nursery). Slice A
fences, each an honest decline the VM runs (widening = follow-ups):
- args: immutable-shareable only (scalars/enum/char/bool/str); a
  mutable by-ref arg would make spawn's deep copy diverge from the
  VM's shared-reference blocked-caller semantics.
  **WIDENED by CPLX-CALLEE-HANDLES to admit an `@extern` HANDLE** (a
  body-less `@extern struct`): it is a raw C-owned pointer passed
  as-is on both backends — the VM hands the boundary the pointer,
  native packs it through the spawn's handle `ARG_COPY_NONE` arm — so
  there is no pointee to copy and the divergence the fence guards
  cannot arise. ~~A NATIVE velo struct still declines~~ — **WIDENED
  AGAIN, gitea #90 part 2 (`3fd914f6`): a NATIVE velo struct argument is
  admitted when the CALLEE provably only READS it** and the struct can
  cross the boundary. The old fixture's claim — "'the body reads only'
  is a whole-program property the gate cannot check at the call site" —
  was false: the callee declaration is resolvable AT the call site and
  the read-only walk is TOTAL over its body, so passing the bare name
  on is itself a mention and declines. ONE predicate,
  `param_is_read_only`, now answers it for the RECEIVER and for any
  struct parameter (the walker `node_uses_recv_beyond_reads` is renamed
  `node_uses_binding_beyond_reads` accordingly). A callee that WRITES a
  field, RETURNS the argument, or whose struct cannot be deep-copied
  keeps declining, each by its own name and each pinned by a MEASURED
  divergence (807 vs 808; 799 vs 9999). A list/set/dict/Tensor argument
  keeps declining STRUCTURALLY — such a value has no fields, so every
  use of it is a bare-name use and the read-only proof cannot apply.
  This is what unblocked `http.serve` with a PARKING `Handler`
  (`native_http_serve_handler_parks`).
- results: non-void scalar/str. **WIDENED the same way**: a handle
  rides the future's raw int64 fulfil and comes back the same
  pointer. The customer is the ordinary stdlib wrapper shape —
  `pq.get_result` binds `PQgetResult` (`runtime="complex"`, handle in
  and handle out) and now lowers from a root position.
  ~~a native struct result declines, named~~ — **WIDENED AGAIN, gitea
  #90 part 1 (`6afa73e4`): a NATIVE velo struct result is admitted when
  it is boundary-copyable.** The admission is
  `struct_decl_crosses_boundary_ok`, the SAME predicate a spawn
  argument and a `domain_await_ok` result are keyed on, so the three
  cannot drift; a struct with a field no `velo_cguser_copy_<T>` can
  deep-copy (a `List` of `List`, a handle field) still declines by
  name. The fence's old argument — "a spawn deep-copies while the VM
  shares" — is only observable if the CALLER can also reach the
  returned object, and the named predicate
  `async_call_inputs_alias_free` (run BEFORE the result fence) proves
  it cannot: nothing of the caller's reaches the callee by reference,
  so the struct a callee hands back is one it built itself. The same
  argument has been carrying the str result all along, and the
  fallible `-> T ! E` struct ok half since gitea #107. Emitter
  UNCHANGED (a CT_STRUCT await result already took
  `emit_await_region_read`'s `{value, region}` arm). See
  `docs/http-server-design.md`'s "gitea #90 part 1" section.
- root positions: a LET / plain-ASSIGN RHS — at the task top level, a
  `with Domain()` body's immediate level, and (**CPLX-LOOP-ROOT,
  SHIPPED**) inside a `while`/`for`/`if`/`match`/coop body, where the
  container's own gate judges the root and ONE keying predicate
  (`node_has_async_or_call`) routes the container down the async
  lowering path at every dispatch/count/gate site — under the old
  syntactic keying such a body gate-admitted but SYNC-lowered into
  calls to symbols that do not exist (the fence-lift probe's measured
  broken-C class). The named customer landed with it: pq's drain loop
  (tests/system/scripts/pq_async_fail.velo) runs whole through
  rt_cases, and the lang_pq_async_declines_natively row retired on
  exactly the flip it pinned. Still declined, named: `return slow(7)`
  (bind-then-return), a nested EXPRESSION call ("the callee has no
  plain symbol"), any container whose OWN gate refuses — a
  `return` inside a resumable loop body, a dict `for` — which falls
  to the final refusal ("an async construct not at a top-level park
  position"), and a container call root in a task that ALSO opens a
  `with Domain()` ("an async-callee call outside the admitted root
  position") — the WITH owns the nursery lifecycle, so such a task is
  never an implicit owner; put the container inside the Domain body
  instead.
- ~~call CHAINS (A→B→C) decline~~ — **WIDENED, and the fence's premise had
  EXPIRED.** It declined an implicit spawn as "the same nested-nursery rule",
  but that capability shipped: #60 slice 3 made owner-ness and child-ness
  INDEPENDENT AXES, and an implicit owner is an owner shape
  (`task_has_async_call_root`). So a spawned child may be one. Measured by
  lifting the fence — a 3-deep chain, a 4-deep chain and a by-ref (str) chain
  all lower, agree with the VM and are ASan-clean; pinned by
  `native_call_chain` / `_deep` / `_byref`, and the row moved out of
  `test_codegen_sync_call_to_async_declines`.
  What still declines is an EXPLICIT `spawn` at a child's top level — a
  different shape, which needs a Domain to name and so cannot occur outside
  one; the arm stays as the defence that says so rather than resting on the
  grammar.
  **The lesson generalises, and this slice paid for it TWICE MORE.** A claim
  that cites another item's limitation is a claim with an EXPIRY DATE, and
  nothing re-checks it when that item ships. Lifting the fence expired two more
  such claims, both of which a review caught as Blockers:
  - a test comment reading "a `-> None` implicit owner is UNREACHABLE this
    slice" — the widening made it reachable, and the shape emitted an
    implicit-end label nothing targeted, i.e. C that does not compile. Fixed
    with a fall-through `goto` rather than by teaching the emission "is there a
    RETURN?", a question three sites would have to answer identically;
  - `task_is_child_shape`'s "it may not spawn of its own (this is what makes
    call CHAINS decline cleanly)", and a "harmless today" note in
    `lower_native_async_spawn_call` justifying a module argument by "an
    admitted spawn target is an owner iff task_has_domain" — no longer true
    once a spawn target can be an owner via `task_has_async_call_root`.

  **And it un-masked a PRE-EXISTING divergence** that the decline had been
  hiding: a CANCELLED owner-child fulfilled a zero result instead of breaking
  its promise, because the guard read `sched_state` AT THE SETTLE while an
  owner-child's cleanup SUSPENDS (it joins its own children) and resumes with
  that state cleared. `d.cancel()` then `await h` returned 0 where the VM fails.
  It diverged for the explicit owner-child shape before this slice too;
  cancellation is now snapshotted at the top of terminate. Pinned by
  `native_cancelled_owner_child_breaks`.

  So: grep the fences AND the "unreachable"/"harmless today" notes when a
  capability lands — and expect a widening to un-mask whatever the decline was
  covering for.
- a TOP-LEVEL call root beside a `with Domain()` declines (the WITH
  owns the nursery lifecycle; calls INSIDE the body work).

## #49 — user tasks shadowing `send`/`recv`/`Chan` miscompile natively (pre-existing)

> **gitea #91** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

`chan_call_named` is a pure name scan: a user task named `send` (taking a
`Chan[int]` + `int`) type-checks and runs on the VM, but the C backend emits
`velo_user_send` AND lowers the call site to `velo_chan_send_raw` — the user
body is silently dropped. Same family for `recv` and `Chan`. Found during the
close(ch) review (whose `close` twin was FIXED there via
`node_is_chan_close`'s `!call_is_user_task` guard — the checker's aux is
authoritative). The one-line family fix: fold the `!call_is_user_task` guard
into `chan_call_named` itself; census its ~20 call sites first (a site may
legitimately want the name-only answer).

## #50 — per-iteration `Chan()` mints inside a loop never lower natively

> **gitea #92** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

`while: ch = Chan(); send(ch, v); close(ch)` declines whole (with or without
the close — the loop-body mint is not an admitted async-loop-body statement).
This is the exact shape the recycle-at-close reclaim targets (the chan-pool
per-iteration growth, gap 1 of docs/channel-lifetime.md): the emission and
census landed with close(ch) and fire on the reachable straight-line shapes,
so when this admission gap closes the loop shape is bounded from day one.
The VM runs the shape today (pooled growth to end of run, the documented
model).

## #53b — a spawned-but-sync task's run_fn INLINES the body instead of calling it

> **gitea #94** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

**SHIPPED (2026-08-17) for non-generic, non-generator TOP-LEVEL tasks** — the
run_fn now emits `velo__t->velo__result = velo_user_<t>(<pool prefix>, params)`
falling through into terminate, with the locals restore narrowed to params
(a restored-but-unused body local is a fatal -Wunused-variable in the parity
compile). Pinned by test_codegen_spawned_sync_body_lowered_once (the body's
literal appears ONCE; teeth: Expected 1 Was 2 at the pre-slice HEAD).
RESIDUE, each keeping the inline walk deliberately: a spawned-but-sync
METHOD (its plain name needs the enclosing struct the run emitter does not
have) and a GENERATOR (its "body" is the yield-collect scaffold). The
third exclusion this list used to carry — "a GENERIC instantiation (the
plain callee name needs the g_tsubst suffix)" — named a shape that cannot
occur: post-#24 monomorphization a generic reaches codegen only as a
concrete clone whose name already carries the suffix, and the whole
task-side per-instantiation family was probed dead and excised
(2026-08-18, the W2/W3 slices; see task_is_native's trail comment). The
text below is the original entry, kept for the call-convention care list.

#53's lowering shipped: a task that is both spawned and called now gets BOTH a
plain `velo_user_<t>` and a `velo_user_<t>_run`, and the call gate reads the
same predicate the emitter does (`task_emits_plain_fn`). What did NOT ship is
the second half of that entry's prescription — "have the trivial one-state child
CALL it". The run_fn still lowers the body itself, so a task in this shape has
its body emitted TWICE in one program, by two different emitters.

That is a new situation: before #53 no task was ever lowered by both the sync
and async emitters in the same program, so the two could not disagree. Now they
can, and the failure mode is a silent one — the spawned form and the called form
of the same task returning different answers. `native_task_both_spawned_and_called`
sums both paths precisely so a divergence fails a test rather than shipping.

THE WORK: in `emit_native_async_run`, when the task has no parks and
`task_emits_plain_fn` is true, emit `velo__t->velo__result = velo_user_<t>(...)`
plus the terminate jump instead of walking the body. The care is in the CALL
CONVENTION, which varies — an arena parameter when the task allocates, the
`velo__err` latch when it is fallible, and by-ref parameters that arrive through
spawn-arg regions. Getting it wrong is uncompilable C, which
`apps_velo_codegen_parity` and the parity suite now catch, so the loop is short.

Value: one lowering instead of two (no drift possible, rather than PINNED), and
less emitted C.

MEASURED, so the size claim is not a guess: admitting the plain form for every
non-async task grew 17 of 145 examples by 10,266 bytes total (chan_domain_match
+1646, chan_forwarder +1620, chan_recv_byref +1338). Those are tasks that are
SPAWNED ONLY — never called — so their plain function is dead code with external
linkage, which the C compiler cannot elide. #53b is what removes it rather than
merely shrinking it: once the run_fn CALLS the plain function, the copy stops
being dead and the second lowering disappears at the same time. Conditioning the
plain arm on "something calls this" would also work and is strictly smaller, but
it adds a third reader of a program-wide axis (see the caution about
program_needs_proto_copy below) to save what #53b removes outright.

A CAUTION FOR WHOEVER TAKES IT, from the review that found the reachability
regression: `program_needs_proto_copy` (codegen.c) is a THIRD reader of the
reachability axis and filters on it while scanning bodies. It had the same hole
at HEAD for never-spawned unreachable tasks, so nothing here made it worse — but
it is the next place that axis can drift, and the run_fn/plain split gives it
one more way to.

## #57 — the C backend's defer-body lowering is under-cooked (two defects)

> **gitea #95** (filed 2026-09-11 backlog triage) — **RESOLVED**: (b)'s
> guard landed; see the note at the start of (b) below for the mechanism,
> and tests/lang_cases/typecheck.velo's `break_in_defer_own_loop_ok` /
> `named_break_in_defer_own_loop_ok` for the cases #57(a)'s fix let get
> promoted to codegen-parity, now exercising it.

**(a) IS FIXED (2026-08-14); (b) IS FIXED (gitea #95).** The cause was as described
below, but the fix is TWO cases, not one, and that is the part worth carrying
forward. `collect_locals` walked every block context it knows — BLOCK, IF,
WHILE, FOR, WITH, MATCH, SELECT — and not `VELO_AST_DEFER`, whose body is a
BLOCK in `b`. Hoisting is the only correct shape (the body re-lowers at every
exit edge, so an in-place declaration would appear once per edge in one C
scope).

**Fixing only the collector is WORSE THAN THE BUG.** `collect_locals` yields the
NAME; `visit_stmt_bindings` yields the TYPE, and it needed the same arm.
Teaching only the first turns a loud failure into a silent one: `native_local_type`
falls back to `CT_INT`, so in a SUSPENDING task a `float` local in a defer body
emitted `int64_t f; f = 1.5;` and printed 1 where the VM printed 1.5 — with
`--emit-c` exiting 0, so the examples-native gate still counted it native. A
backend divergence, which this project treats as its costliest class, in place
of a compile error. Caught by review, reproduced, and pinned.

The sync + binding-statement path survives WITHOUT the type arm, because the #31
name-allocation engine types it at `cg_alloc_bind` time — which is exactly why
the hole is easy to miss. A MATCH CAPTURE never calls `cg_alloc_bind`, so it is
mistyped on every path; an `int` capture then passes anyway, since `CT_INT` is
also what the failing lookup returns.

Pinned by two cases, both teeth-checked against the PARTIAL fix (collector only,
type walk absent) rather than merely against HEAD:
`native_local_declared_in_defer_body` (a `str` local and a `str` match capture —
`str` chosen because an `int` one cannot fail) fails to compile, and
`native_defer_local_in_suspending_task` fails as
`Expected '42\n1.5\n…' Was '42\n1\n…'`.

Audited while there: DEFER was the only block context missing from
`collect_locals`, and the language has no try/except block (`VELO_AST_TRYPROP`
is the postfix `!` expression). `velo_ast_subtree_writes_name` already recurses
unconditionally and needed nothing; `collect_async_locals` delegates here and
inherits both.

Both found reviewing #56's fix, both PRE-EXISTING, and they share a cause: the
sync lowerer walks a `defer:` body without the bookkeeping it applies to an
ordinary block.

**(a) A local declared in a defer body emits UNDECLARED C.** Codegen's
function-scoped local collection does not walk defer bodies, so

```velo
defer:
    mut k: int = 5
```

emits `k = 5;` with no `int64_t k;` anywhere — `gcc -pedantic-errors` rejects
it. This is NOT a decline: `--emit-c` returns 0, so `tools/count_native.sh`
(returncode-only) passes it, and no case in `tests/lang_cases/codegen/` has
a defer body containing a local or a loop. The gap is entirely unpinned. The
loop form is the same bug via the loop variable (`for k in …` inside a defer).

Fix: walk defer bodies in the local collection. Land it WITH a codegen-parity
case, since a type-check-only test proves nothing here — `break_in_defer_own_
loop_ok` in `tests/lang_cases/typecheck.velo` is exactly this shape and is
VM-verified only, which its comment now says.

**RE-CONFIRMED LIVE 2026-08-14** — independently rediscovered while working on
the #68 fault-edge conversion, which is worth recording: nothing about that
conversion touches this, so the two are unrelated causes that happen to meet in
`defer` lowering. Still open, still exactly as described. Fresh repro:

```velo
"""m"""
task main() -> int:
    """A local declared inside a defer body."""
    defer:
        mut k: int = 5
        print(k)
    return 1
```

```
$ velo --emit-c defer_local.velo   # exit 0 — this is the trap
...
    k = 5;                          # and no `int64_t k;` anywhere
$ tools/parity.sh defer_local.velo
defer_local: GENERATED C DID NOT COMPILE
prog.c:37:5: error: 'k' undeclared (first use in this function)
$ echo $?
4
```

Note what the two exit codes say together: `--emit-c` returns **0** while the C
it produced does not compile. That is precisely why `count_native.sh`
(returncode-only) cannot see this class, and why the pin has to be a
codegen-parity case — the one that COMPILES and RUNS the output. Same reason
`apps_velo_codegen_parity` exists alongside `apps_velo_lower_natively`.

**(b) RESOLVED (gitea #95).** The #56 recursion's codegen mirror now has a
C-LOOP-DEPTH-aware guard: `defer_body_break_escapes` (codegen_stmt.c), fed by
a `depth` field on `sync_loop_ctx` (0 for an outermost loop, `parent->depth+1`
for a nested one) and a new `cg_t` field `eu_defer_entry_loop_depth`, set in
`lower_eu_defer_bodies_down_to` to the loop depth as it stood the moment THIS
defer body's re-lowering began — the direct mirror of the VM's
`defer_emit_n_loops` (compiler.c). A break/continue found while re-lowering a
defer body and resolving to a target at or shallower than that floor is
leaving the defer body's own governing scope; `cg_fail`s with the VM's own
wording instead of recursing. **A bare "am I emitting a defer" flag is WRONG**
— it would also reject a `break` targeting a loop the defer body OPENED
ITSELF, which lowers as an ordinary C `break` and reaches the same arm; this
was drafted, measured, and backed out for exactly that reason before the
loop-depth version landed, and the two cases below pin it stays admitted.
Lower urgency than the VM's fix remains true as a historical note — no public
entry point reaches the escaping side (`velo_lang_codegen_c` type-checks
first, unlike `velo_lang_compile_task`) — so that side was verified by hand
in a scratch copy (neutering typecheck.c's `defer_loop_depth` checks) rather
than by an automated pin. **What that verification found is NOT merely a
better message.** For a plain `break`/`continue` directly inside a `defer:`
body, a LATER, unrelated fix (bd66a1a8, "a latched fault JUMPS",
2026-08-14) already added a generic ceiling (`in_eu_defer_body >= 8` in
`lower_eu_defer_bodies_down_to`, for a different recursion) that incidentally
also catches this one before it can run away — so without this fix,
`--emit-c` on the #56 repro (checker neutered) already declined, just with a
confusing "defer bodies nested too deeply" message blaming the wrong line
after 8 pointless re-emissions, not a crash. **But `errdefer: break` finds a
shape the ceiling does not cover at all**: re-lowering an `errdefer`'s body
only happens on the ERROR exit (`error_exit=true`; an ordinary, non-error
edge skips every `errdefer` entry outright), so a `fail` inside the SAME
loop as an `errdefer: break` re-lowers the break WITHOUT recursing into
`lower_eu_defer_bodies_down_to` again at all — nothing trips the ceiling,
`--emit-c` exits 0, and the emitted C breaks out of the loop (discarding the
alloc'd error struct) and falls through to the ok return, as unreachable
dead code right behind it. Native silently returns 99 where the VM — correctly
rejecting the program — never would have: a silent native/VM MISLOWERING on
the checker-less path, this project's costliest defect class, not merely a
diagnostic one. This fix declines it cleanly. The ADMITTED side has a real,
permanent pin: `test_codegen_defer_own_loop_break_ok` /
`_defer_own_loop_named_break_ok` (test_lang_codegen.c), promoting
`break_in_defer_own_loop_ok` / `named_break_in_defer_own_loop_ok`
(tests/lang_cases/typecheck.velo) from VM-only to codegen-parity now that
(a) above lets them compile — unregistered on this backend until now, so
nothing had ever run `defer_body_break_escapes` against a real admitted case
at all. Teeth confirmed by planting the naive flag back in a scratch copy:
both new cases fail with its generic rejection.

## #58 — the native path never validates a Domain NAME (`spawn … inside e`, `e.cancel()`)

> **gitea #96** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

**RESOLVED (2026-08-17)**: the CHECKER now tracks the open-Domain name
stack (tc_t.domains — innermost addressable only, shadowing matching) and
rejects both shapes with the VM's error code and message. What this
DELIVERS is diagnostic agreement and ONE home for the rule: acceptance
already agreed (domain_names_bind_innermost, #60 slice 4c, had made the
native path decline these — the entry below predates that belt), but the
native answer was a blanket decline where the VM named the error. The VM
compiler's and the gate's arms are both defence-in-depth now. Pinned by
test_typecheck_domain_names (spawn-unknown, cancel-unknown, and the
outer-shadowed case). The original entry follows.

Pre-existing, surfaced while reviewing the `d.cancel()` verb. `d` is a
compile-time name rather than a binding, and the rule "it must name the OPEN
Domain" lives in the VM compiler. But `velo_lang_codegen_c` runs
`velo_lang_typecheck_types` and nothing else — the VM compiler never runs on the
`--emit-c` path — so natively:

```velo
with Domain() as d:
    spawn w() inside e     # accepted; spawns into d
    e.cancel()               # accepted; cancels d
```

Both are compile errors on the VM (`spawn refers to an unknown domain`,
`cancel refers to an unknown domain`) and silently accepted natively. Not a
miscompile in the dangerous sense — there is only ever one nursery, so the
emitted code targets the right one — but the two backends disagree on what is
ACCEPTED, which is the one thing the shared checker exists to prevent.

The natural home is the CHECKER, which both backends run: track the open
Domain's name the way the VM compiler does and reject a mismatch there, then the
VM compiler's arms become defence-in-depth for the checker-less path (the same
posture #56 landed for break/continue in a defer body). Doing it in the codegen
gate instead means threading the name through `domain_branch_ok`'s recursion,
which takes a `const cg_t *` and so cannot stash it.

Pinned on the VM side by `error_cancel_unknown_domain` /
`error_spawn_outside_domain`; nothing pins the native side, by construction.

**HALF CLOSED by #60 slice 4c (`ebfc192`)** — the dangerous half, which that
slice also made genuinely dangerous. The paragraph above reasons "not a
miscompile in the dangerous sense — there is only ever one nursery, so the
emitted code targets the right one". Nesting killed that premise: with several
live nurseries, `a.cancel()` from inside `b` emitted
`velo_nursery_cancel(&velo__t->velo__nursery[1])` and cancelled the WRONG scope
while the VM rejected the program outright. Measured as a DIVERGE.

So the gate now does what this entry says is awkward: `domain_names_bind_innermost`
(codegen_gate_spawn.c) DECLINES a `spawn`/`cancel` naming anything but the innermost
open Domain. Threading the name through the recursion turned out not to be
needed — `native_domain_ok` already holds the `with` node, so each scope checks
its own body against its own name and simply does not descend into a nested
`with`, which is what makes "innermost" the rule rather than "any enclosing".

**CLOSED (gitea #96)**: the checker rule landed in full (#58, 2026-08-17) and the one gap left — `spawn`/`cancel` with NO Domain open — now fails in the checker with the VM's message (pins `domain_name_{spawn,cancel}_outside`, accept pin `domain_name_legal_shapes`). The VM compiler's arms and the gate's `domain_names_bind_innermost` are kept as belts (the checker-less compile path / defence in depth). The paragraph below is history.

**What REMAINS is the original preference, and it is now cosmetic rather than a
correctness gap**: the rule still lives in two places (the VM compiler errors,
the native gate declines) instead of once in the CHECKER both backends run.
Moving it there would make the two agree on the DIAGNOSTIC as well as on the
refusal, and would let both backends' arms become defence-in-depth for the
checker-less path. Lower value than it was — nothing is silently mislowered any
more — but the duplication is real and the checker is still the right home.

## #68 — a faulted task must not EVALUATE anything (JUMP SHIPPED; open only as a RE-CHECK obligation)

> **gitea #97** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

**DISPOSITION (2026-08-17, queue check).** The structural fix this entry
argues for SHIPPED: a latched fault JUMPS (`bd66a1a` — async `goto
velo__terminate`, sync return-zero via `lower_native_error_bail`), after the
19 per-site guards landed as defence in depth (`4980939`). The 2x2 that
proves the subsumption is recorded in the fault-edge notes: with the guards
neutered the suite passes under the jump (664/664) and fails without it
(9 FAIL) — so the guards are redundant-but-retained, and the accelerating
per-site census this entry documents is over. The one falsifier the entry
names as "not yet measured" WAS then measured in the jump's fence-lift: a
fault inside a `with Domain()` inside a loop inside a sync-called function is
GATE-DECLINED identically on both builds, so it cannot fire today. **What
keeps this entry open is exactly that re-check obligation**: the day the gate
admits that nesting shape, re-run the falsifier before trusting the jump
there. Nothing else remains.

--- (the entry as it stood before the jump, kept for the search-method lesson) ---

Under the latch model a faulting op does not jump: it sets `*velo__err` and the
statements after it wrap themselves in `if (*velo__err == VELO_SUCCESS)` and
skip. A local whose initialiser was skipped is still NULL — and every expression
evaluated OUTSIDE that per-statement wrap read it anyway. Measured `rc=139`
(SIGSEGV) against the VM's clean `rc=1`, nineteen times.

Nineteen sites are fixed and pinned. **This entry is deliberately NOT closed**,
because the evidence says the class is not exhausted.

**THE DISCOVERY RATE IS RISING, NOT CONVERGING: 2 filed -> 6 -> 11 -> 19**, i.e.
each review pass found MORE than the one before (4, then 6, then 8). A search
that converges says you are near the end; one that accelerates says the SEARCH
METHOD is what improved, not the coverage. The 11->19 jump came from a better
fault recipe, not from looking harder.

**WHY PER-SITE PATCHING CANNOT FINISH.** The obligation attaches to every
evaluation in an emitter that cannot wrap a statement in a C block. That set is
not enumerable by grepping the guard helpers, because the emissions needing it
are exactly the ones that BYPASS the shared statement path — a `spawn`'s
arguments (through five callers), a Domain deadline, a `return` value hoisted
for ordering, a `yield` value, a generator's range bounds, a nested generator's
constructor args. Each bypass is deliberate and locally justified, and each is
invisible to "which construct calls the guard?" That grep was claimed as a
census one pass ago and missed eight.

**AND THE PINS FOR THIS CLASS HAVE THEMSELVES BEEN UNRELIABLE.** One case
written for it was TOOTHLESS: it passed with every guard in the file reverted,
because its `main` had no park, so the sync lowerer handled it and the step fn's
pre-existing entry guard refused entry before any guarded site was reached. When
the pins are wrong in non-obvious ways, per-site confidence is not recoverable
by more effort.

**THE STRUCTURAL FIX — MAKE THE FAULT JUMP — IS MEASURED AND SUBSUMES THIS.**
It is not a new model: the backend ALREADY jumps at a sync function's entry
(`if (*velo__err != VELO_SUCCESS) return 0;`), at every park bail (`goto
velo__terminate`), and on the `!`/`fail` edges. Only the per-statement wrap is a
skip, emitted from essentially ONE site (codegen.c). The cost predicted against
it — "every non-fallible sync function would need a fault exit" — already
exists. The decisive property: a jump puts the guard at the FAULT SOURCE, which
is small and enumerable (the calls that take `velo__err`), instead of at every
CONSUMER, which is what has proven unbounded.

WHAT WOULD SAY THE JUMP IS WRONG, and the one thing not yet measured: jump
targets that cannot be expressed in a NESTED context — a fault inside a
`with Domain()` inside a loop inside a sync-called function. Do the conversion
under the fence-lift protocol: change the one emitter site in a throwaway copy,
run the corpus, and read the diagnostics rather than predict them. Do slot L
first — the park-count assert is Debug-only and the jump rewrites exactly the
emission it guards.

The two guard forms stay meanwhile as DEFENCE IN DEPTH, not as the answer:
`emit_latch_skip_to` where a construct has an end label, `emit_latch_guard_open`
/`_close` where it does not, and the spawn guard inside
`lower_native_async_spawn_call` — the one function all five spawn paths reach,
which is the shape a per-site fix should take when it must be per-site at all.

## #52 — recv-then-resend: UNBOUNDED shipped; the BOUNDED send still declines

> **gitea #93** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

`while i < k: v = recv(ch); send(out, v); i += 1` — the forwarder/broadcaster
shape — runs on the VM but declines natively (while_is_recv_loop's body gate;
the admitted form is the `total += recv(ch)` accumulate loop).

**Slice 3 (match-with-parks) does not reach it either** — that widened
`domain_branch_ok`'s MATCH arm, not the recv loop's body gate.

**Narrowed further by slice 2 (standalone recv).** A single `v = recv(ch)` now
parks anywhere — owner, child, top level — sharing the loop's park emitter
(`emit_async_recv_park`, `cond == NULL`). That still does not reach this item:
the forwarder needs a recv AND a send inside ONE resumable loop body, i.e. a
second park point in a block whose only resume state is the recv. Slices 1 and
2 between them supply both halves of the precedent (a nested send park; a recv
park factored out of the loop), so the remaining work is the loop body's own
gate and the two-park state threading.

**Narrowed by slice 1 (nested sends).** `emit_async_branch` now has a live
send arm, so a send lowers as a statement of an if/else arm, a match arm, a
loop body or a Domain body — bounded (a park, the same emitter the top-level
loop uses) or not. That does NOT reach here: a recv-loop body is gated by
`while_is_recv_loop` and lowered by `emit_async_recv_loop`, its own emitter,
where the recv park is still the loop's only resume state. What slice 1 does
supply is the precedent — a second park point inside one resumable block,
which is exactly what this needs. Pinned as declining in
`test_codegen_nested_send_boundary_declines` (row 1), so an accidental
widening of the gate without the emitter fails loudly. This is the
shape the channel-lifetime doc's 4b broadcast PATTERN needs; the pattern is
documented in that doc (VM-verified, weighted join 60) and graduates to a
wired example when this widens. Note the widening must respect the park
machinery: the recv park is the loop's only resume state today, and a body
send is a second park point in a bounded (Chan(cap)) program.

**WIDENED for the UNBOUNDED send; the bounded one still declines, and the split
was MEASURED rather than chosen.** Lifting the body gate's fence in a throwaway
copy showed the forwarder lowering and agreeing with the VM immediately — an
unbounded send never parks, so the tail lowers it as an ordinary statement and
the emitter needed NOTHING. That is the whole widening: one arm in
`while_is_recv_loop`.

**The bounded twin is where the entry's "two-park state threading" warning
lives, and its failure mode is subtler than expected.** A bounded send IS a park
— a second resume state in a loop body whose only resume state is the recv — and
emitting it anyway does not fail, crash or drop a value: the CORE channel grows
on demand (`velo_chan_send_raw` never blocks), so every value still arrives and
the result is identical. What is silently lost is BACKPRESSURE, which is
observable only in INTERLEAVING. Measured with the fence down and a cap-1
channel with a slow sink: the VM prints `F S F S F S F S`, native `F F F F S S S
S`, same total. **Two earlier parity probes passed against this bug** — a
correct-value test cannot see it, and neither can a bounded program whose sink
drains fast enough to keep the channel from ever filling.

So the remaining work is unchanged in substance but better specified: emit the
SEND PARK in the recv-loop tail (a second resume state), and the pin for it must
observe ORDER, not a value.

Pinned by THREE parity cases and one decline row. `native_recv_forwarder` is the
loop INLINE in a Domain body and `native_recv_forwarder_spawned` is the same
shape in a SPAWNED task — different call sites into `while_is_recv_loop` (the
Domain-body gate vs the async-block one), and only the second is the form this
entry describes. `native_recv_forwarder_byref` plus
`examples/chan_forwarder.velo` sweep the BY-REF element, which takes a different
emitter path (a fresh region deep-copied, detached and adopted by the receiver)
inside a resumable loop, against the recv's own per-binding region reclaim —
first reachable with this widening, and only `codegen_parity_asan` (which globs
examples/) can see a leak there. The bounded twin is the last row of
`test_codegen_nested_send_boundary_declines`.

Teeth checked in BOTH directions: reverting the widening fails the parity cases,
and over-widening the gate to bounded sends fails the declines row.
## #70 — the LOG writes to stdout, so diagnostics land in program output

> **gitea #98** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

**THE STREAM DEFAULT IS FIXED (2026-08-14); the larger logging want below is
NOT.** `--log-file` now defaults to `stderr`, `examples/nqueens.velo` reports
`PARITY ok` on three consecutive runs, and `--log-file stdout` still restores
the old behaviour. Kept as an entry because the second half — an actual logging
subsystem — is untouched, and because the reasoning about what did and did not
gate on this is worth not re-deriving.

`velo_log` shares a stream with the program it is instrumenting. The default is
one table row:

```
X('f', "log-file", log_file, STR, 1, "stdout", true, "Log output target (path/stdout/stderr)")
```

`include/velo/cli_options.spec:37`, applied by `main.c:665`
(`velo_log_set_destination(cli.log_file)`). The library itself is innocent —
`g_velo_log_stream` starts NULL and `velo_log_output` returns early — so this is
purely the executable's choice of default, and every log line a run emits is
interleaved into the program's own stdout.

**MEASURED CONSEQUENCE: a phantom parity DIVERGE.** The cooperative watchdog
(`scheduler.c:604`) warns when a slice overruns its budget, and the VM is slow
enough on `examples/nqueens.velo` to trip it while native is not:

```
$ tools/parity.sh examples/nqueens.velo
nqueens: DIVERGE native='92'(rc=0) vm='[2026-08-14 18:12:13] [WARN] [.../scheduler.c:604]
         watchdog: task 0 (type 86) overran slice: 101 ms > 50 ms budget (overruns=1)
         92'(rc=1... )
```

Both backends computed 92. The difference is a diagnostic, not an answer.
Reproduced on every build tried (HEAD, a neutered scratch build) and at every
memory cap including none, so it is neither a codegen defect nor a
VELO_PARITY_MEM_MB artifact — it is timing-dependent, which is worse than
constant: it is a gate that can go red for a reason unrelated to what it tests.

**NOTHING GATES ON IT TODAY, and that is luck rather than design.** Checked:
`examples_lower_natively` is emission-only; `codegen_parity_asan` runs over
`examples/` but greps for sanitizer findings, not parity; the one parity gate
that COMPARES output, `apps_velo_codegen_parity`, covers `apps-velo/` and its
programs are short enough not to trip the watchdog. `lang_example_nqueens`
(`run_tests.py:893`) matches `^92$` multiline and so survives an extra line. So
there is no test to disable — but any future examples-parity gate inherits a
flake on day one, and `apps_velo_codegen_parity` only stays green while its
programs stay fast.

**THE SMALL FIX, and its whole blast radius.** Diagnostics belong on stderr;
that is the convention this violates, and `parity.sh` already discards stderr
on both sides, so the DIVERGE disappears with no change to the tool:

1. `cli_options.spec:37` — default `"stdout"` -> `"stderr"`.
2. `tests/system/run_tests.py:1201-1202` — the `debug_level` / `warning_level`
   rows assert the stream for a run with NO `--log-file`, i.e. they encode the
   current default; both become `"stderr"`. The four explicit-destination rows
   (`log_file_*`) already pass a target and are unaffected.

That is the entire change. `--log-file stdout` stays available for anyone who
wants the old behaviour.

**THE LARGER WANT, deliberately kept separate.** "A real logging system" —
per-subsystem levels, structured/JSON records, rotation, a non-blocking sink
that a task can write to without touching `fprintf` on a shared FILE* — is a
different piece of work with a different justification, and it should not be the
price of stopping diagnostics from corrupting program output. Note the current
sink is also unsynchronised across schedulers (`fprintf` from several OS threads
onto one stream), which is the real argument for the bigger version; the stream
default is not.

**Teeth.** The one-line fix is pinned by the two `run_tests.py` rows above,
which fail if the default drifts back. The flake itself is pinned by
`tools/parity.sh examples/nqueens.velo` going green — but do NOT make that a
gate without first confirming it is stable on a loaded box, since the whole
point of this entry is that the failure is timing-dependent.

## #71 — should a `defer` run when the task PANICS? (both backends, undecided)

> **gitea #99** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there). The CANCEL half of #99 is settled and shipped by gitea #154 (a cancelled task runs its armed defers; `docs/defer-on-cancel-design.md`); only the PANIC question below is open.

Split out of the #68 fault-edge work rather than decided inside it. Today
neither backend runs defer bodies on a panic exit (an unhandled runtime fault
such as an index-out-of-range), and they AGREE, which is why this is a question
and not a bug:

```velo
task work() -> int:
    ys: List[int] = [1]
    defer:
        print("dfr")
    z: int = ys[9]
    return 5
```

Prints nothing on the VM and nothing natively. A `with <file>`'s auto-close is
a defer, so the same applies to it: a panic leaves the file unclosed.

The C backend briefly *appeared* to run them — the fault edge emitted
`lower_eu_defer_bodies(error_exit=true)` — but the emission was wrapped in the
statement guard and nested inside the edge's own `*velo__err != VELO_SUCCESS`,
so it was unreachable dead code (measured on `examples/write_file.velo`: the
auto-close emitted four times, runnable zero times). It was removed rather than
made live, because making it live is a LANGUAGE decision that must land on both
backends at once, and the C backend is the wrong place to take it unilaterally.

**What deciding it costs.** Running defers on a panic needs the fault latch
saved/cleared/restored around the bodies on the native side (otherwise every
statement in them skips itself), the matching change in the VM's panic unwind,
and a codegen-parity case that PRINTS from a defer on a fault path — which is
the pin neither backend has today. Against: a panic is not an orderly exit, and
running arbitrary user code during one is how a fault becomes a second fault.
For: `with <file>` silently leaking an fd on a panic is a real cost, and the
`errdefer`/`!`/`fail` edges already run defers, so the panic path is the odd
one out.

Note this is NOT the `!`/`fail` path, which does run defers and is pinned.

## #72 — `velo_lang_codegen_c` has two arms; the Windows one cannot discard

> **gitea #100** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).
> **RESOLVED by gitea #233** (2026-09-18): `emit_formatted`/the `clang-format`
> pass is gone from `codegen.c` entirely (a red `ctest` on a clean checkout
> with no `clang-format` installed was the trigger — see that issue), which
> removes BOTH halves below at once — the formatting half had no output left
> to depend on the tool for, and the discard half went away because
> `codegen_emit` is now the single arm the Windows side always was (no
> `open_memstream`, no per-platform `#if`). The "obvious teeth don't hold"
> lesson stays true and is exactly why gitea #233 added
> `tools/check_emit_deterministic.sh` instead: it diffs emitted bytes with
> `clang-format` on PATH against with it scrubbed off, rather than comparing
> across platforms or trusting a formatter to agree with itself.

**MEASURED** (2026-08-15, found while fixing the twin defect in the VM's
renderer — see the commit for `print(…, file=f)` on Windows). **The first
version of this entry blamed the PLATFORM for the whole difference and was
wrong; a review re-measured it. What follows is the corrected split, and the
correction is the useful part.**

`velo_lang_codegen_c` (`src/velo/lang/codegen.c:17280-17352`) ends in an
`#if defined(_WIN32)` split, and the two arms are not equivalent:

- **POSIX** emits into an `open_memstream` buffer, so it can (a) run
  `emit_formatted` over the finished text and (b) **discard everything** when
  the backend fails.
- **Windows** has no memory stream, so `cg.out = out` — it emits straight to
  the caller's stream and gets neither. `emit_formatted` is itself inside the
  same `#if !defined(_WIN32)` (`:17221`), so there the function does not exist.

**TWO SEPARATE DEFECTS THAT LOOK LIKE ONE. Keep them apart:**

1. **The FORMATTING half is NOT platform-conditioned at all — it is
   clang-format-conditioned.** `--emit-c examples/write_file.velo` gives 11063
   bytes under wine and 10707 here, which reads like a platform split. It is
   not: run the LINUX binary with clang-format off `PATH` and it emits **11063
   bytes, byte-identical to the Windows text**. The emitter output is the same
   everywhere; the delta is entirely `emit_formatted`, i.e. whether
   clang-format is installed and WHICH VERSION. So this half is not a
   portability defect and not a parity defect — the Windows text compiles under
   `tools/codegen_parity.cflags` and runs byte-identically to the Linux-native
   run and to `velo --quiet`. It is a full LLVM-default reformat (478 changed
   lines: indent 4 -> 2, braces onto the signature line, rewrapping, include
   sort), not the "comment reflow" a first look suggests.
2. **The DISCARD half IS platform-conditioned, and is the real defect.** A
   `cg_fail` raised inside `emit_program` has, on Windows, already written to
   the caller's stream, so a failing `--emit-c` can leave partial C behind.
   REASONED, not reproduced: an ordinary GATE decline emits 0 bytes on both
   (probed on Linux and under wine), because the gate runs before
   `emit_program`. Reaching it needs an emitter belt-and-braces failure — the
   class the gate exists to make unreachable — so this is latent, not live.

**NO GATE CAN SEE EITHER, which is why it went unnoticed.**
`tools/count_native.sh:35` runs `--emit-c` with `>/dev/null 2>&1` and reads only
the exit status; `tests/unit/CMakeLists.txt` sets `VELO_CC` only under
`if(NOT WIN32)`, so `test_lang_codegen`'s body is compiled out there;
`run_tests.py:1416` returns immediately `if IS_WINDOWS`; the `*_lower_natively`
gates are under `if(UNIX)`. Nothing anywhere compares emitted-C TEXT.

**THE FIX, and why the cheap option is cheaper than it looks only until you
read `emit_formatted`.**

- *Temp file.* Buffer the Windows arm through a real temp file, then format it
  out and delete. NOTE `tmpfile()` is unusable: MSDN puts its file in the ROOT
  directory, which needs elevation — use `GetTempPathA` + `GetTempFileNameA`.
  But `emit_formatted` ITSELF is POSIX-only in three separate ways
  (`mkstemps`, a hardcoded `"/tmp/velo_codegen_XXXXXX.c"` — the very class
  CLAUDE.md flags as broken on Windows — and `system("clang-format -i …")`), so
  this option buys the DISCARD half outright and the formatting half only if
  that function is ported too and clang-format exists on the box. Do not cost
  it as one small change.
- *Sink.* The treatment the VM's renderer just got: a byte sink that is either
  a stream or a growable buffer, so there is ONE emitter path and no `#if`.
  `velo_lang_render_sink_t` (`include/velo/lang/native.h`) is the model and is
  reusable as-is, but codegen writes through **119** `cg->out` call sites — a
  slice of its own, not a rider.

**Teeth, and the obvious ones do not hold.** "Emit on both platforms and diff"
PASSES TODAY on a POSIX box without clang-format, and would FAIL after the fix
if two boxes carry different clang-format versions — it tests the formatter,
not the emitter. Compare the PRE-FORMAT emitter output, or run both sides
through the same formatter. For the discard half, plant a `cg_fail` in an
emitter arm the gate admits and assert `--emit-c` writes ZERO bytes on both
platforms; a decline already does, so the plant is what makes the assertion
mean anything.

## gitea #236 — the C-AST printer does no line wrapping at all

Filed by the review of #233's first commit (2026-09-18); tracked as its own
issue rather than folded into #233 because fixing it is real emitter work,
not a follow-up to the determinism fix.

**THE HONEST SCOPE.** (The author's own hand-off report on #233's first
commit mis-scoped this as "some user docstrings in deeply nested async
state machines" — that framing never made it into any committed doc, only
into the report text, but it was wrong regardless, and this entry is the
correction.) Removing the emitter's `clang-format` pass (#233) means the
raw C-AST printer's text is now, unconditionally, the generated C — and
that printer has NEVER wrapped a long line; clang-format used to do it
silently, on every dev box that had the tool on PATH, which is why nobody
noticed. This is NOT confined to reflowed comments or to deeply-nested
async state machines — **MEASURED** (2026-09-18, on the printer as it
stands after #233): 179 of the 200 `examples/*.velo` programs emit at
least one line over 80 columns, and the dominant shape is an ORDINARY
STATEMENT, not a comment — `examples/print.velo`'s emitted `__str__`
method is a single 441-character line (a `return` built from four nested
`velo_cgstr_concat` calls, one C statement, no line breaks anywhere inside
it). A long user docstring reflowed too aggressively for its final
indentation depth is a real but much smaller contributor — most of the
179 files trip on a plain expression or statement line, exactly like
`print.velo`'s.

**NOT FIXED HERE.** #233's job was determinism (the same bytes on every
box, independent of what is installed) — a raw, wide, unwrapped line is
already those same bytes everywhere, so it is not a determinism bug. It is
a READABILITY regression relative to the clang-format-piped output every
dev box used to see, and fixing it is real work: the printer would need a
column-aware wrapping pass (or per-expression break points threaded through
the C-AST builders — recall `cg->indent`/`cx_indent()`, #233's own fix for
`lower_render`'s indentation, as the shape of what a builder-side fix looks
like), which is out of scope for a determinism fix and belongs in its own
slice. Do not "fix" this by re-adding a formatting pass — that is exactly
the dependency #233 removed.

## #76 — a function VALUE lowers natively only as `(int) -> int`

> **gitea #101** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

**MEASURED 2026-08-16** while writing gitea issue #9's first slice, whose test
case declined for this and not for the reason I first assumed. Recorded because
the limit is invisible from the language: nothing says "function values are
int-only", the program simply declines and the author guesses why.

**IT IS NOT BOXING.** A task-as-value lowers and has parity:

```
f: (int) -> int = twice
f(21)                      -> tools/parity.sh: ok (both '42')
```

The limit is the shape, and it is exactly one:

| signature | native |
|---|---|
| `(int) -> int` | **lowers** |
| `(bool) -> bool`, `(int) -> bool`, `(bool) -> int` | declines |
| `(float) -> float`, `(str) -> int`, `(int) -> str` | declines |

**THE CAUSE IS ONE EMITTED TYPEDEF.** `codegen.c` emits the closure as a fat
pointer with a single signature baked in:

```c
typedef struct velo_cgclosure {
  int64_t (*velo__fn)(velo_arena_t *, void *, int64_t);
  void *velo__env;
} velo_cgclosure;
```

and `codegen_gate.c`'s CALL arm matches it exactly — `n->items.count == 1 &&
ctype_of(arg) == CT_INT`, with int-only captures (the capture loop above it
requires `native_local_type(...) == CT_INT`). So this is a first slice that
admitted one shape, not a representation problem.

**TWO WAYS TO WIDEN IT, and the cheaper one already has precedent here.**

1. *Uniform int64 slots.* Every parameter and the return travel as `int64_t`
   with non-int types punned — which is exactly what `velo_cglist` does for
   floats (`velo_cg_f64_to_slot` / `velo_cg_slot_to_f64`) and what
   `velo/lang/bitlang.h` does at its boundary. `bool` is 0/1, `float`
   bit-puns, `str`/list/struct ride as a pointer in the slot. One closure type
   then covers every TYPE — but still one per ARITY, because a C function
   pointer's parameter count is part of its type, so codegen emits a typedef
   per arity the program uses.
2. *A typedef per distinct signature.* No punning, but more emitted C and a
   naming/dedup scheme for the types.

Prefer 1: it reuses a representation the codebase already depends on, and the
arity set is computable from the program.

**What it touches:** the gate (arity + argument types + captures), the closure
emission, the thunk that wraps a task-as-value, and the call site's casts.

**Teeth it needs.** A parity case per shape, each with an ABSOLUTE assertion
rather than only the cross-backend diff — a bit-pun that reinterprets in the
wrong direction is wrong IDENTICALLY on both backends, so the diff is blind to
it by construction (the lesson gitea #12 slice 3 paid for). Include `float`
(the pun), `str` (a pointer in the slot), a 0-argument and a 2-argument
signature (the arity axis), and a capture of each type.

## Async-method receiver fence: the two natural widenings

> **gitea #102** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

The #46 receiver fence conservatively declines two shapes that are genuinely
safe, and they are the two most natural OO forms after a flat scalar field
(review-recorded so they are rediscovered as a widening, not reported as a
bug): a scalar read THROUGH a struct field (`return self.inner.v + 1` — the
value crosses by copy either way), and a non-escaping by-ref read
(`return len(self.xs)` — the length of the snapshot equals the length of the
shared receiver, since the caller is blocked). Both decline via the by-ref
term of `node_uses_recv_beyond_reads`; widening either means proving the
read's VALUE cannot differ between the shared receiver and the snapshot and
that no alias escapes. The `len()` shape doubles as the fence term's pin
(test_codegen_async_method_receiver_declines' len row), so a widening must
move that row, not delete it.

## gitea #45 item 5 — parking send / backpressure (RESOLVED for the mailbox; the BUS is named follow-up)

**SHIPPED**, and the census that opened it moved most of the scope:

- **The LANGUAGE half needed nothing.** `Chan(cap=N)` already parks a full
  send on BOTH backends — the core's `send_waiter` (`chan.h`), the VM's
  `velo_chan_send_future` park (`vm.c`) and the emitter's
  (`codegen_async.c`) — shipped with the `close(ch)` arc
  (`docs/channel-lifetime.md` 3b). Verified rather than assumed: both
  backends run `chan_bounded.velo` and `chan_owner_backpressure.velo` to
  identical output. **The cap is not a fiction on either backend**, so the
  divergence this slice was told to stop and report on does not exist.
- **The ENGINE half was the real gap**, and it was narrower than the issue
  states. `velo_task_send` refuses a full queue, but the documented callers
  do not spin — they YIELD and re-offer next slice (`chan_host.c`,
  `test_chan_host.c`, `test_ptrie_writer_xthread.c`). So the defect was a
  per-slice POLL, not a burned core: a backpressured producer was dispatched,
  refused, and yielded, once per slice, for as long as the consumer was
  behind.

`velo_task_send_wait` / `_timeout` (`task_pipeline.h`) is the park. Three
decisions are the durable content:

1. **It parks on a FUTURE, so it is not a fourth park registration.** The
   termination-cleanup contract (`task.h`) says the terminate-time cancel set
   and the teardown finalizer set are the SAME THREE; a new per-task park
   registry would have had to become four everywhere. Reaching the park
   through `velo_future_await` means the third registry already owns the task
   reference, the `velo_scheduler_future_cancel` on terminate, the
   `velo_scheduler_future_fini` at teardown and its
   `velo_nursery_teardown_scopes` call. That is PROVEN, not asserted: neuter
   `velo_scheduler_future_cancel` in the terminate path and
   `test_terminate_releases_a_send_wait_parked_producer` fails with "terminate
   left a stale future-waiter registration behind", and
   `test_parked_task_teardown.c`'s new `PARK_SEND` pair reaches the finalizer
   through the new door with `refc_before == 3` — the same premise as
   `PARK_FUTURE`, which is what shows no extra reference was taken.
2. **A CROSS-CORE route is declined a park** and gets the old retry posture
   (`VELO_TASK_STATUS_YIELD`). Not effort — reclamation: the wake cell would
   be published by the producer core and consumed by the target core, and a
   lock-free hand-off of a refcounted cell races `velo_promise_fulfill`
   against `velo_future_release`, with the load-then-acquire window unclosable
   by ordering alone. The answer is a QSBR-deferred future release, which is
   engine work with its own review; written up in `docs/channel-lifetime.md`
   4c, where the routed cross-core send is designed and should absorb it.
3. **TWO wake hooks, and it needs both.** The dispatch loop calls the notify
   after every slice's status switch — a mailbox only ever drains inside its
   owner's `run_fn`, so the end of a slice is the earliest moment a slot can
   free, and placing it after the switch also catches a target that just
   finished and unregistered. But `velo_scheduler_slice` returns before that
   per-task loop once the ready bands are empty, so an IDLE core never runs
   it, and a target can stop being parkable with no slice in sight (a
   work-steal re-homes an INIT-state task; a holder unregisters it). The
   engine's backoff loop therefore calls it too, exactly as it re-drives the
   three sibling park registries. A review found this asymmetry; the fix is a
   belt whose absence is a permanent strand, not a late wake. Cost to a
   program with no congestion: one predicate call per slice and per backoff
   pass, and the table is never allocated. Teeth for each, separately:
   `tools/teeth_run.sh` reverting `scheduler.c` fails two dispatch-driven
   cases on their pass budget (the cases are BOUNDED precisely because a
   missing wake hangs rather than fails) while the engine case still passes;
   planting a neuter of the engine arm fails only
   `test_the_engine_idle_probe_wakes_a_stranded_producer`.

Also here: `velo_task_mailbox_is_full` (mailbox.h) is now the ONE spelling of
full, read by the send, the park, the wake — and by a FOURTH site that was
missing it.

**A PRE-EXISTING DEFECT, found while writing the cross-core test and fixed
here: `velo_scheduler_dispatch_inbound` pushed into the target's mailbox
UNCONDITIONALLY.** `velo_task_send`'s local path refused a full mailbox; the
bus-to-mailbox handoff did not — one queue with two answers, which is exactly
the drift the one-spelling rule exists to prevent, sitting in shipped code.
Past capacity the ring wraps onto live slots, so the overwritten envelopes
LEAK and the same pointer ends up at several logical positions, which
`velo_task_mailbox_drain` then frees more than once. Not theoretical and not
only a small-mailbox artifact: one lane is 64 messages and the default mailbox
is 1024, so sixteen sender cores fill it in a SINGLE tick, and a slow consumer
does it over several. Reproduced under ASan as `attempting double-free` from
`velo_task_mailbox_drain`; the fix is to `break` — the slot stays in the bus,
the lane backs up and `velo_task_send` starts refusing the remote producer,
which is the end-to-end propagation `chan_host.h` already describes. Pinned by
`test_the_drain_respects_the_mailbox_bound` with TWO assertions on purpose: an
occupancy check that fails in a PLAIN build (an overrun leaves `tail - head`
past the ring) and the ASan double-free, since this binary is in the
instrumented tier. Teeth: neutering the new bound fails that case with its own
message in a plain Debug build, and aborts the binary outright under the
neighbouring cases.

Demo (gitea #50's "already answered" double-buffering bullet, which asked for
exactly an example program): `examples/double_buffer.velo`, native + VM, native
count 164 -> 165. Its row pins the INTERLEAVE, not the total — an unbounded
channel gives the same 60 with every `fill` before the first `use`, which is
#52's lesson that correct values cannot see lost backpressure.

Open, deliberately: the cross-core lane park (2 above); making either capacity
configurable (`docs/dynamic-scaling.md` item 7 — this closed the WAITING half
of that policy, not the sizing half).

## Native generator DELEGATION has no recursion cap where the VM has one

> **gitea #103** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

Found beside gitea #45 item 6, at the same emission site (codegen_async.c's
`yield from` delegation-state allocation), and NOT fixed there — it is a
separate defect of the same family.

`yield from cd(n - 1)` at n = 200000 **SEGVs natively** (rc 139, capped and
uncapped alike) where the VM reports `runtime error: generator delegation
nested too deep (max 200)`. So it is two things at once: a **backend
divergence** — the VM refuses a program the native binary crashes on — and a
**crash on resource exhaustion in emitted C**, which is precisely the class
#45 item 6 closed for the arena.

The arena half of that site IS fixed: the delegation-state allocation now goes
through `velo_cgalloc`, so a failed allocation latches OOM instead of reporting
the generator as merely EXHAUSTED (which silently truncated the run and exited
0). What remains is the DEPTH limit — native delegation recurses on the C stack
with no counter, so it overflows the stack before it can ever reach an
allocation failure. The fix is a per-generator depth field checked against the
VM's own `max 200` so the two backends refuse the same programs; the shared
constant belongs beside the VM's, not duplicated.

## #78 — CPU-topology awareness: size by physical cores, pin opt-in — MEASUREMENT FIRST

> **gitea #66** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

Raised by the maintainer during the T6-4/pool-pinning work (2026-09-04).
Velo has NO topology awareness today: scheduler threads are
`pthread_create(..., NULL, ...)` — default attributes, no affinity, and
`num_cores` sizing has no notion of physical vs logical CPUs (the
"affinity" in engine.c is steal-victim stickiness, unrelated). Placement
is entirely the kernel's. Linux's load balancer does spread compute-bound
threads across physical cores before packing SMT siblings, but it is a
heuristic: threads migrate (losing the cache residency velo's
share-nothing per-scheduler arenas/queues are built around), and the
spreading degrades under load — exactly when two SIMD-heavy hyperthread
siblings sharing one core's vector ports roughly halve each other. Distro
OpenBLAS does not help: packaged builds compile with NO_AFFINITY on
purpose (pinning fights other processes/containers) and default the pool
to the LOGICAL count — it makes placement worse, which is half of what
the T6-4 contention finding measured.

THE ITEM IS MEASUREMENT-FIRST — no sizing or pinning code before the
bench exists. The bench: a velo N-scheduler compute-bound workload
(include a SIMD-heavy arm — the tensor kernels are the natural one) run
three ways — default placement, pinned to N distinct PHYSICAL cores,
deliberately pinned to SMT sibling pairs — each idle AND under load,
medians with spread, cgroup-caged per tools/memcap.sh. The sibling arm
quantifies the worst case; the default arm measures how close the kernel
already gets (prediction to falsify: near-parity idle, real gaps under
load). Baseline: AFTER the OPENBLAS_NUM_THREADS pin (DEC-T6-4-2) — the
pin changes what any placement measurement means.

If the numbers argue for building, the shape is constrained in advance:
(1) default `num_cores` sizing by PHYSICAL cores — Linux
/sys/devices/system/cpu/cpu*/topology/, Windows
GetLogicalProcessorInformationEx; hwloc REFUSED (dependency posture);
(2) pinning strictly OPT-IN, derived from sched_getaffinity's current
mask (never pin outside a cgroup cpuset), owned by the EXECUTABLE (CLI
policy), never the engine — the layering rule; Windows >64-CPU processor
groups noted as the portability cliff. A pinning default that fights the
rest of the box is refused in advance; velo-owns-the-box is the only
configuration where a pin-by-default could ever be argued, and that
argument needs its own numbers.

## `select` capturing a container future declines for EVERY element kind — QUEUED after GI residue (2026-09-07)

> **gitea #104** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

Flagged by the LG-S6 review (2026-09-07). `native_select_ok` admits NO container
future capture in a `select` arm — not just a `List[<sum/protocol>]` future but a
future of ANY list/dict/tuple element kind. It is a PRE-EXISTING gap broader than
the lowering-gaps epic (LG-S6 correctly left it declining: the boundary deep-copy
it added is about spawn/await, not select-capture; the design doc's §5 LG-S6
bullet was corrected to say so). A `select` arm capturing `xs = await ch` where
`ch: Chan[List[T]]` declines natively while the VM runs it — a native/VM
capability gap (SAFE: a decline, not a divergence). Fix: teach `native_select_ok`
plus the select-arm capture emitter to admit a container future capture (mirroring
how await/join already lower a container result), reusing LG-S6's per-element
boundary dup wherever a crossing is involved. Pin with a parity case that selects a
container future, green on both backends.

## Macro system epic — CLOSED (S1–S5 shipped, 2026-09-07)

> **gitea #105** (filed 2026-09-11 backlog triage; the open remainder of this section is tracked there).

`docs/macros-design.md` (RULED 2026-09-07, flipped to SHIPPED by S5) is now
fully landed: S1 `ddb6a5e7` (the curated `ast` module + marshaller), S2
`88ca8970` (template/quotation tier, hygienic), S3 `7ad493bd`+`24bdc6a1`
(procedural compile-time-function tier, fuel-bounded, pure), S4 `f3ca587b`
(item/declaration macros, the `@derive` generalization), S5 = this docs +
examples + closer pass. Both backends agree on every shipped shape (12
`macro_*` codegen-parity cases, 17 `error_macro_*` negative cases); three new
`examples/macro_*.velo` programs (template, procedural, item) each lower
natively and pass `tools/parity.sh`. Documented in `docs/lang/README.md`'s
new "Macros: user-defined `@` forms" section.

**Follow-ups this epic deliberately deferred, now their own queue items:**

- **Gitea #39 `query_as` itself is unbuilt, and a DOGFOOD ATTEMPT (a
  separate isolated-clone slice, after S5) found it is NOT buildable
  cleanly on the shipped v1 surface — corrects this entry's own earlier
  optimism** ("field-matching against the target struct via
  `ast.StructDecl` reflection … is now buildable with zero further language
  change" was wrong; see "Dogfood finding, query_as" below for the verified
  gap, the fix it needs, and what the attempt still delivered cleanly: the
  syntactic SELECT/params parser (`src/velo/lang/stdlib/sqlparse.velo`,
  written in ordinary velo, no macro dependency) IS buildable exactly as
  ruled and is the reusable half once the gap below closes.
- **Item macros beyond struct-method-injection.** v1 ships exactly one
  shape: `@name` above a `struct`, one `StructDecl` parameter, `DeclList`
  result, methods only. Deferred, in the order DEC-MACRO-6 named: item
  macros above a `task` or `enum`; a macro that REPLACES a top-level
  declaration outright (not just extends a struct); a macro that itself
  defines a `@macro`; pattern-position (`case @m(...):`) and type-position
  (`x: @m(...)`) macros, each needing its own curated surface
  (`ast`'s `Pattern`/richer `Type` builders) not yet designed.
- **`@splice` of a COMPUTED fragment was never implemented, in either
  tier** (found writing S5's docs; verified against `typecheck.c`'s
  `macro_hole_fill`, whose own error text for this shape says "needs the
  procedural macro tier … not implemented yet"). v1's `@splice` ships only
  as a redundant, explicit spelling of a bare-parameter hole inside a
  `@quote` (`@splice(x)` ≡ `x`); the design's own motivating shape,
  `@quote(@splice(acc) + @splice(e))` for a macro-computed `acc`, is
  unshippable both because a procedural macro's own code may not invoke any
  `@`-form (`error_macro_invokes_macro_rejected`) and because the template
  tier's `@splice` only accepts a parameter name. A procedural macro today
  gets the same effect a different way — construct and return the `ast`
  value directly (`Binary(...)`, as `double_expr`/`derive_getters` do) —
  so nothing is actually unreachable, but the antiquote syntax the design
  sketched for it does not exist. Fixing it is a `typecheck.c` slice, not a
  docs one.
- **The `$`/`${}` antiquote sugar.** DEC-MACRO-2 rejected a new lexer token
  for v1 and left `@splice(...)` as the only spelling, with the sugar as a
  possible follow-up "if verbosity proves real" — it did not come up while
  writing S5's examples, so there is no fresh evidence either way yet.
- **Full referential transparency for a macro's free references.** v1 ships
  DEC-MACRO-5's cheaper half (detect and refuse a would-be capture or a
  missing import); resolving every free name in the macro's OWN defining
  module regardless of the use site needs an `ident_mod`-style per-IDENT
  annotation plus a `mono_clone`-style scope exemption, sketched but not
  built.
- **A `! MacroError` fallible procedural-macro signature is not
  implemented**, though `MacroError` exists in `ast.velo` (S1) — an internal
  fault inside a macro body today surfaces as an ordinary (less specific)
  compile error via the sub-VM's own status rather than a caught
  `MacroError` the macro itself raised. Narrower than DEC-MACRO-3's sketch
  (`sum_all(...) -> Expr ! MacroError`); recorded at S3's own commit.
- **A procedural macro's parameter/return types are narrowed to exactly
  `Expr` or `Stmt`** (the two curated sums), not any narrower curated member
  (`Ident`, `Call`, `Binary`, …) directly — recorded at S3's own commit.
- **`--dump-expanded`** (print the post-expansion program) was in DEC-10's
  proposed-name table as optional S5 scope; nobody has asked for it, so S5
  did not build it. Cheap follow-up if the need shows up (a macro author
  debugging their own expansion).
- **Live-schema DB validation** (SQLx-style `DATABASE_URL` type-checking of
  a `query_as`-style macro's SQL against a real schema) stays explicitly
  out of scope — it needs a trusted build-time-effect escape from the
  purity boundary (DEC-MACRO-7) that has not been designed, let alone
  ruled.
- **Dogfood finding, S5 (real gap, verified — not papered over):** a
  PROCEDURAL item macro's injected method (built as an `ast.TaskDecl` value,
  the `derive_getters` shape) trips the ordinary "method '...' has no
  docstring" NOTE on every compile, visible running
  `examples/macro_item.velo` — and, verified by probing
  `astvalue.c`/`ast.velo` directly, the macro author has **no way to avoid
  it**: `TaskDecl` (S4, `ast.velo`) has
  no `doc` field at all, and `reify_taskdecl` (`astvalue.c`) mints the node
  via `calloc` and never sets `n->doc`, so there is no value to construct
  that reifies with a docstring. A TEMPLATE item macro (`@quote: def ...:
  """doc""" ...`) is NOT affected — verified separately: a docstring written
  as the quoted method's first statement round-trips fine and the note does
  not fire, because that path goes through the ordinary parser/`->doc`
  machinery, not `TaskDecl`. `@derive[str]`'s hardcoded C synthesis avoids
  the note entirely by stamping a canned docstring
  (`synthesize_str_method`, `typecheck.c`,
  `"""Rendered by @derive[str]."""`) — no procedural-item-macro path does
  the same. It's a NOTE, not an error — nothing here fails a ladder or an
  example, and `examples/macro_item.velo` runs and lowers cleanly regardless
  — but the honest fix is a `TaskDecl.doc: str` field (empty string = no
  doc) threaded through `reify_taskdecl`, or `derive_inject` stamping a
  generic "synthesized by @<macro-name>" docstring for any doc-less injected
  method (matching `@derive`'s own posture) — a small, self-contained
  follow-up slice.
- **Dogfood finding, `query_as` (real gap, verified against the compiler —
  not papered over): the shipped v1 macro surface has NO WAY for a macro to
  reflect an arbitrary struct's fields given only that struct's NAME as a
  call argument, which is exactly what `query_as(Kayttaja, sql, id)` needs.**
  Attempted in an isolated clone (branch `db-dogfood`, off `ba11c513`) as
  its own dogfood slice; the SQL-parser half shipped cleanly
  (`src/velo/lang/stdlib/sqlparse.velo` + `examples/sql_parse_demo.velo`,
  parity-clean on both the plain and ASan builds — see that module's own
  header) but `query_as` itself was NOT built, on the user's explicit
  instruction to stop and report a genuine wall rather than contort around
  it. Three independent, each individually confirmed by compiling a
  minimal probe program:
  1. **No reflect-by-name primitive.** `query_as`'s struct-type argument
     (`Kayttaja`) necessarily arrives as a plain `ast.Expr` (an `Ident`) —
     a procedural macro's parameters are `Expr`/`Stmt` only (S3's own
     narrowing, already recorded above). Reflecting ITS fields needs
     `@has_field`/`@field_type`, but those forms resolve their FIRST
     argument as an ordinary TYPE NAME at the macro's own definition-time
     type-check — not a value carried by a variable at macro-EXECUTION
     time. Probe: `@has_field(cls, "id")` where `cls: Expr` is a
     parameter → `error: a procedural macro's own code failed to
     type-check: unknown type 'cls'`. `ast.StructDecl` (the shape that
     DOES carry `name` + `fields: FieldList`) is real and well-designed,
     but it is delivered to an ITEM macro only, automatically, because an
     item macro decorates that exact struct declaration directly — there
     is no analogous "reflect the struct this Expr names" call available
     to a macro invoked in expression position, and no naming-freeze row
     reserves one.
  2. **Item macros can't carry per-invocation config, so they aren't an
     alternate route.** Redesigning `query_as` to decorate the row struct
     directly (`@query_as["SELECT ..."] struct Kayttaja: ...`) would get
     `StructDecl` for free, but item macros are `@name` ONLY — bracket
     arguments are refused by name (DEC-MACRO-6, already shipped as
     `error_macro_item_bracket_args`). Probe confirms the exact message:
     `error: item macro 'query_as' takes no arguments (docs/
     macros-design.md DEC-MACRO-6) — it always receives the decorated
     declaration, never a bracket argument`. So there is no way to attach
     the SQL text (or which of several queries on one struct) at the
     decoration site either. Both of v1's two invocation shapes are
     blocked, for two independent reasons — this is not one gap with two
     symptoms.
  3. **Compounding finding: even past (1), a procedural macro has no way
     to raise a MEANINGFUL custom compile-time diagnostic**, which matters
     because the driving example's whole headline property is a readable
     `SELECTi`/field-mismatch error. `@compile_error` is a top-level
     ACTION only — probe: writing it inside a macro's task body →
     `error: '@compile_error' cannot be used here: it belongs among the
     declarations, where it fires`. `fail`/`! MacroError` cannot be used
     either, because a procedural macro's return type must be exactly
     `Expr`/`Stmt` (finding already recorded above) — no fallible
     signature exists to fail through. The only way left to reject a call
     is to trigger a GENERIC VM runtime fault and let the sub-VM's own
     status surface (correctly stamped at the call site's line, but with a
     message that describes the accidental mechanism, not the real
     problem) — probe: a deliberate string-index-out-of-range inside a
     macro body surfaces at the call site as `error: macro 'strict_lit':
     index out of range`, not anything naming what was actually wrong.
  **The fix each needs** (three independent, closeable in either order):
  (1) a new macro-callable primitive — something like
  `ast.struct_decl_of(e: Expr) -> StructDecl` (or a `MacroError`-fallible
  form once (3) below exists) that looks up the struct a name-`Expr`
  denotes and returns the SAME `StructDecl` shape item macros already get,
  reusable machinery since the reflection logic already exists for that
  path; (2) either let an item macro carry bracket arguments after all, or
  (more consistent with the language's existing meta-attribute forms)
  accept that item macros are not `query_as`'s shape and don't invest
  further here once (1) unblocks the expression-macro route; (3) a real
  `-> Expr ! MacroError` (or `-> T ! E` generally) procedural-macro
  signature, so a macro can `fail MacroError("column 'nmii' has no
  matching field")` and have that EXACT text (not a generic VM fault
  string) surface at the call site — DEC-MACRO-3's own original sketch,
  narrowed away during S3 and not yet revisited. (1) is the one that
  actually blocks `query_as`; (3) is what makes its errors worth having
  once (1) lands.

  **CLOSED (macro hardening MHF-S1-S5, `docs/macro-hardening-design.md`):**
  all three fixes above shipped — (1) as `ast.StructDecl`-typed procedural
  macro parameters (MHF-S2), resolved+reflected by the outer checker; (2)
  item macros stayed the expr-macro's-not-my-shape answer, PLUS bracket
  args for procedural item macros anyway (MHF-S4, completeness); (3) as a
  real `-> Expr ! MacroError` fallible signature (MHF-S1). `@query_as`
  itself then shipped in MHF-S5 as `src/velo/lang/stdlib/queryas.velo` +
  `examples/query_as_demo.velo` — narrower than this entry's own fix
  sketch imagined, though: MHF-S5 found a FOURTH, new gap while building
  the fetch-and-map half of step 5 (no shared binding usable from a
  procedural macro's output, and no curated `Fail` statement — see
  `docs/macro-hardening-design.md`'s "MHF-S5 — as actually shipped"
  section for the full finding), reported per the dogfood policy rather
  than worked around. The shipped `@query_as` performs the compile-time
  SQL+field validation in full (parse, extract, reflect, check — #39's own
  headline property) and returns the validated `pq.exec_params(...)` call
  for the caller to read, rather than a fully row-mapped struct. Pinned:
  `tools/parity.sh`/`tools/parity-asan.sh` on the example (VM==native,
  ASan-clean), `error_query_as_selecti`/`_field_mismatch`/`_param_count`
  (`tests/lang_cases/typecheck.velo`) and `query_as_expands`
  (`tests/lang_cases/codegen/`). The SAME dogfood also surfaced and
  MHF-S5 fixed outright a separate, more severe, unrelated compiler defect
  (an `aux`-field collision that segfaulted the VM compiler and wrongly
  declined native lowering for any procedural macro combining `from ast
  import *` with a call into a struct-method-bearing helper module) — see
  that same design-doc section.
- **Dogfood finding, `query_as` step 5 — CLOSED (macro codegen MC-S2,
  `docs/macro-codegen-design.md`).** Was: a procedural macro's OUTPUT
  (`Expr` or `Stmt`) could not express "compute a value once, read it more
  than once" or "raise the enclosing task's own error type", found while
  building `query_as`'s fetch-and-map body (macro hardening MHF-S5's "as
  actually shipped" section has the historical writeup) — `@query_as`
  shipped narrowed to compile-time validation only, per the entry above.
  MC-S1 corrected the F2 half of the original diagnosis (a procedural
  macro's nested `Block` splice was NEVER a lexical scope on any of the
  three consumers — a `Let` inside it is readable by the macro's own LATER
  statements in the same block; only invisible to the CALLER after the
  invocation, and only because of its unlexable hygienic rename) and added
  the two curated rows the real gap needed: `Stmt.Fail` (reifying to the
  ordinary `VELO_AST_FAIL`, checked/lowered by the EXISTING arms) and
  `Expr.Propagate` (reifying to `VELO_AST_TRYPROP`, same). MC-S2 then
  reshaped `query_as` into a STATEMENT macro (DEC-MC-7, the shipped `->
  Expr` form RETIRED outright per the user's ruling, not kept under a
  second name) taking an added `err: StructDecl` parameter, and used the
  two new rows to GENERATE the full fetch-and-map body in
  `src/velo/lang/stdlib/queryas.velo` — see that module's own header for
  the exact shape and the v1 column-type table (`str`/`int`/`float` and
  `Nullable` of those three; anything else is a named `MacroError`).
  `examples/query_as_demo.velo` is now un-narrowed (no hand-written
  row-mapping code); `tools/parity.sh`/`tools/parity-asan.sh` on it and on
  the `query_as_full_body` codegen-case fixture are the compiled-and-run
  proof, including that `pq.clear` runs on every live-result exit path
  with nothing leaked under ASan. One genuine MC-S2 finding, reported
  rather than worked around: an ORDINARY (non-`@macro`) top-level task
  returning `ast.Expr`/`ast.Stmt`/`ast.StmtList` stays in the merged
  program after macro expansion (only an `@macro`-tagged decl is dropped)
  and so is native-lowering gate-checked like any other declaration, even
  though it is only ever called from the macro's own dropped body at
  compile time — `task_ret_cgproto_crosses_boundary_ok` declines a plain
  sum return once the program also has an unrelated generic instantiation,
  and a fallible sum return (`-> StmtList ! MacroError`) is refused even
  earlier ("the return type is not a native ctype"); `query_as`'s own
  per-column dispatch is therefore built INLINE in the macro's body rather
  than factored into a reusable helper task. A second, narrower finding
  from the same slice: `velo_lang_codegen_c` is documented "self-sufficient
  by contract" (it type-checks its own input), but for the specific shape
  "a generic-with-methods type whose ONLY concrete instantiation in the
  whole program is an unconstructed struct field" it gives a DIFFERENT
  (wrongly negative) native-lowering verdict when that is the FIRST and
  ONLY check ever run on the tree, versus when a separate
  `velo_lang_typecheck_types` pass runs first (as `main.c`'s `lang_front_
  end` always does before calling `velo_lang_codegen_c`) — a checker/
  front-end idempotency gap invisible to the real CLI and to every ctest
  gate that shells out to the built binary (both always check-then-
  codegen), reachable only by a test harness that calls `velo_lang_
  codegen_c` directly on a freshly loaded, never-checked tree;
  `tests/unit/test_lang_codegen_*.c`'s two `query_as_*` tests work around it
  by priming with the same `velo_lang_typecheck_types` call the CLI makes
  (documented at each call site) rather than fixing the underlying gap,
  which is a checker-internals question outside this slice's scope.
- **OPEN follow-up (independent review, macro codegen MC-S2, verified
  reproducible outside the closed entry above): an ORDINARY (non-`@macro`)
  top-level task cannot RETURN a curated `ast.Expr`/`ast.Stmt`/
  `ast.StmtList` sum once the program also has an unrelated generic
  instantiation elsewhere.** Reproduced with a fresh two-line probe added
  to `queryas.velo` (`task _mk_probe(i: int) -> Expr: return Int(str(i))`):
  `decline: _mk_probe@<line>: a sum/protocol return is not
  boundary-copyable (codegen.c:6987)`, in a program that ALSO uses
  `Nullable[T]` (`queryas.velo`'s own `_NullableWitness`) — a minimal
  probe with no other generic in scope lowers fine, which is what let
  this hide until MC-S2. A fallible `-> StmtList ! MacroError` return
  fails even earlier, at `the return type is not a native ctype`. Neither
  is `query_as`'s call to fix: `task_ret_cgproto_crosses_boundary_ok`
  (`codegen_native.c`) and the fallible-sum-return ctype gap would need to admit
  a value that is ONLY EVER constructed at macro-expansion compile time
  and never actually crosses a runtime task boundary — a codegen-internals
  question. Trigger: a future macro whose generated-body construction
  needs factoring into reusable, testable helper tasks (as opposed to one
  large inline dispatch, `query_as`'s own workaround) hits this
  immediately once its caller's program uses any other generic.
  (2026-11-19, #1291 OS-6a: the `nullable` module is deleted, so this
  reproducer no longer exists; re-probe with any other generic
  instantiation before acting.)
- **OPEN follow-up (independent review, macro codegen MC-S2, verified
  reproducible outside the closed entry above): `velo_lang_codegen_c`'s
  documented "self-sufficient by contract" is FALSE for one narrow
  shape.** A standalone driver that loads `query_as_expands` and calls
  `velo_lang_codegen_c` ALONE gets `rc=1306 msg=the C backend cannot
  natively compile this program`; the identical program with a
  `velo_lang_typecheck_types` call FIRST gets `rc=0`. So checking a
  program TWICE (once via `lang_front_end`, once again inside a backend's
  own internal check — what the real CLI and every `tools/` script and
  ctest gate that shells out to the built binary all do, always) gives a
  DIFFERENT, correct verdict from checking it ONCE — for the specific
  shape "a generic-with-methods type whose ONLY concrete instantiation in
  the whole program is an unconstructed struct field"
  (`_NullableWitness`). Invisible to any user-facing path; reachable only
  by a test harness calling `velo_lang_codegen_c` directly on a
  never-checked tree (worked around in `test_lang_codegen.c`'s two
  `query_as_*` tests by priming). Root-causing the actual non-idempotency
  — why a REDUNDANT second check changes the native-lowering verdict for
  this one shape — is a checker/codegen-internals question for whoever
  next touches generic-instantiation collection or the boundary-copyable
  walk; not chased further here. (2026-11-19, #1291 OS-6a: the
  `Nullable` reproducer is gone with its module; the shape needs a new
  probe, a local generic-with-methods whose only instantiation is an
  unconstructed field.)
- **Follow-up (review-caught, macro hardening MHF-S5's compiler fix): `aux`
  still shares one field between an ordinary struct method call's
  declaration-order receiver index and `velo_ast_call_kind_t`.** MHF-S5
  closed every reachable misread with a four-site defense (the callee's
  ATTR name AND the receiver's recorded type, both, before any of
  `compiler.c`/`codegen.c`/`codegen_gate.c`/`fuse_node_ok` trusts a CALL
  node's `aux` as a tensor call kind) rather than touching the WRITE side
  (`typecheck.c`'s `annotate(node, si)`) — the four-site guard is proven
  total (no false admission, no false decline, verified against a struct
  method literally named `slice`/`sum`/`transpose`/`reshape` at the
  colliding index), but the underlying field-sharing is still there for
  the NEXT reader of a CALL node's `aux` to rediscover. The honest
  structural fix is to stop the two meanings sharing one field: offset the
  struct index into a disjoint range (negative, mirroring the existing "aux
  < 0 = protocol receiver, unannotated" convention), or give the
  struct-method annotation its own field. Not designed further here;
  `typecheck.c:9607`'s own comment now names the hazard for whoever adds
  the next `aux`-reading site.
