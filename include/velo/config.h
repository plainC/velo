/**
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 */

/**
 * @file velo_config.h
 * @brief Global configuration engine for hardware abstractions, build-time
 *        variables, and platform flags.
 *
 * @details This header serves as the singular authority for compiling the Velo
 * system against specific target environments. It manages architectural
 * constants (e.g., cache layouts, memory alignments) and environmental toggles
 * without introducing functional codebase dependencies.
 *
 * @note CRITICAL ARCHITECTURAL GUARDRAILS & CHECKPOINT CRITERIA:
 * Before defining a value or introducing an architectural switch here, ensure
 * it adheres to the following "KEEP" criteria to prevent software erosion and
 * preserve platform portability.
 *
 * 1. PLATFORM CONFIGURATION ORIENTATION (Hardware/Environment Only)
 *    - KEEP ONLY macros that dictate targets, architectural features,
 *      performance tunings, or toolchain compatibility overrides.
 *    - EXAMPLES: Hardware bounds (VELO_CACHE_LINE_SIZE), buffer limits,
        build modes (DEBUG/RELEASE), or target definitions.
 *    - FORBIDDEN: High-level application business variables, data structures,
 *      or procedural logic.
 *
 * 2. IDEMPOTENT COMMAND-LINE SPECIFICITY (Build System Precedence)
 *    - ALL macros managing hardware or operational boundaries MUST be wrapped
 *      in safety guards (`#ifndef ... #endif`).
 *    - This ensures the build system (e.g., CMake, Make, compiler flags `-D`)
 *      can explicitly override any internal defaults at compile-time without
 *      modifying the codebase.
 *
 * 3. EXPLICIT COMPILER INTERROGATION (Dynamic Architecture Detection)
 *    - Fallback defaults MUST be derived safely via compiler-predefined
 *      target macros (e.g., `__x86_64__`, `__aarch64__`, `__GNUC__`).
 *    - Avoid blind, unverified literal assumptions. Provide isolated,
 *      progressive fallbacks for known architectures, followed by a sane
 *      catch-all limit.
 *
 * 4. PURE PREPROCESSOR CONSTANTS (Zero System Inclusions)
 *    - KEEP THIS FILE FREE of external system headers, operational types, or
 *      runtime lookups.
 *    - This file must evaluate strictly via the preprocessor step. It must be
 *      safe to include at the absolute top of any file (including macros.h
 *      or types.h) without triggering symbol conflicts.
 */

#ifndef VELO_CONFIG_H
#define VELO_CONFIG_H

/* ========================================================================== */
/* SOFTWARE CONSTANTS                                                         */
/* ========================================================================== */

/**
 * @def VELO_CONFIG_TINY
 * @brief Establishes minimal footprint system with less capabilities.
 *        For instance, exceptions do not have textual error message.
 *        Use for low end embedded systems.
 */
#ifndef VELO_CONFIG_TINY
#define VELO_CONFIG_TINY 0
#endif

/**
 * @def VELO_CONFIG_DEFAULT_LOG_LEVEL
 * @brief Default logging level at startup (0 = DEBUG, 1 = INFO, etc).
 *        Can be overridden via --log-level command-line argument.
 */
#ifndef VELO_CONFIG_DEFAULT_LOG_LEVEL
#define VELO_CONFIG_DEFAULT_LOG_LEVEL "info"
#endif

/**
 * @brief Numeric version components — the single source of truth for the
 *        runtime version.
 *
 * The @ref VELO_VERSION string below and the version types in velo/version.h
 * (the task info-query ABI) are both derived from these, so there is no
 * second copy to keep in sync. Bare integer literals, so config.h stays free of
 * system headers.
 */
#ifndef VELO_VERSION_MAJOR
#define VELO_VERSION_MAJOR 0
#endif
#ifndef VELO_VERSION_MINOR
#define VELO_VERSION_MINOR 1
#endif
#ifndef VELO_VERSION_PATCH
#define VELO_VERSION_PATCH 5
#endif

/* Stringize helpers (kept local — config.h includes no other header). */
#define VELO_VERSION_STR_(x) #x
#define VELO_VERSION_STR(x) VELO_VERSION_STR_(x)
/* General-purpose spelling of the same stringizer, for non-version
 * constants (e.g. the --cores help range deriving from
 * VELO_CONFIG_MAX_SCHEDULERS). */
#define VELO_STRINGIFY(x) VELO_VERSION_STR_(x)

/**
 * @def VELO_VERSION
 * @brief Version string for the Velo runtime, derived from the components
 * above.
 */
#ifndef VELO_VERSION
#define VELO_VERSION                                                           \
    VELO_VERSION_STR(VELO_VERSION_MAJOR)                                       \
    "." VELO_VERSION_STR(VELO_VERSION_MINOR) "." VELO_VERSION_STR(             \
        VELO_VERSION_PATCH)
#endif

/* ========================================================================== */
/* CAPACITY LIMITS                                                            */
/* ========================================================================== */

/** @brief Maximum number of concurrently registered tasks in the global
 *         routing table.  Increase for applications with more live tasks.
 *         It sizes the largest BSS objects in every program: the task
 *         registry, credit, refcount and generation arrays (~21 B per task,
 *         ~1.3 MiB at 65536). Untouched BSS costs only address space, no
 *         RSS; lower it for a target without virtual memory (rebuild the
 *         runtime). */
#ifndef VELO_CONFIG_MAX_TASKS
#define VELO_CONFIG_MAX_TASKS 65536
#endif

/** @brief Maximum number of schedulers (one per OS thread) in the system.
 *         Must fit in the upper-16-bit sched_id field of a compound task ID,
 *         so the hard ceiling is 65535 (and VELO_SCHEDULER_ID_NONE = 0xFFFF
 *         must stay outside the id space). 4096 is the first power of two
 *         >= the ~3072-scheduler shipping target. Its BSS is ~80 B per
 *         scheduler on x86-64 (g_velo_schedulers' and schedstats' pointers,
 *         8 B each, plus a cache-line QSBR participant), ~144 B on ARM;
 *         still well below VELO_CONFIG_MAX_TASKS's. */
#ifndef VELO_CONFIG_MAX_SCHEDULERS
#define VELO_CONFIG_MAX_SCHEDULERS 4096
#endif

/** @brief Work-stealing probe budget per attempt (scheduler-scale S2):
 *         an idle engine probes at most this many peers before falling
 *         into the backoff ladder — the last successful victim first,
 *         then a random-start ring walk of distinct peers. For clusters
 *         of budget+1 schedulers or fewer, every peer is probed each
 *         attempt (the pre-S2 full sweep, reproduced exactly modulo
 *         order); above that, an attempt is O(budget), not O(N). */
#ifndef VELO_CONFIG_STEAL_PROBE_BUDGET
#define VELO_CONFIG_STEAL_PROBE_BUDGET 8u
#endif

/** @brief Number of strict priority bands in each scheduler's ready queue.
 *         A task runs only when no higher band (lower ARRAY INDEX) has ready
 *         work; see @ref velo_task_priority_t — bands are SIGNED, -4..+3,
 *         indexed by band + 4, so index 0 is CRITICAL and NORMAL (= 0) sits
 *         mid-array. FIXED at exactly 1<<3 by the 3-bit field width (types.h
 *         static-asserts ==, not <=): every bit pattern names a band, which
 *         is what let the enqueue clamp go — this is NOT a tuning knob, and
 *         overriding it smaller would index past ready_bands[]
 *         (review-measured). */
#ifndef VELO_CONFIG_PRIORITY_BANDS
#define VELO_CONFIG_PRIORITY_BANDS 8
#endif

/** @brief Cooperative-watchdog slice budget, in nanoseconds. A task whose slice
 *         (one @c run_fn call) runs longer than this is flagged: the scheduler
 *         bumps the task's saturating @c overruns counter and, when another
 *         task was ready on that scheduler, logs a warning
 *         (see @ref velo_task_header_t). Tasks should yield well before this;
 * it catches a slice that hogs its core. Detection only — the runtime cannot
 * preempt a stackless coroutine. Set to 0 to disable the watchdog. Default 50
 * ms. */
#ifndef VELO_CONFIG_SLICE_BUDGET_NS
#define VELO_CONFIG_SLICE_BUDGET_NS 50000000ull
#endif

/** @brief How long a STOPPED engine keeps driving cleanup (the stop drain,
 *         velo_engine_run) beyond the shutdown deadline, in ms: the whole
 *         budget when no deadline is set. Bounds a stop against a cleanup that
 *         never settles (one that yields on, or sleeps); what is still owed
 *         then is released at teardown with a warning. The clock starts
 *         at the drain, not at a cleanup's first park, so a long
 *         straight-line cleanup spends the grace too. Default 1000 ms. */
#ifndef VELO_CONFIG_STOP_DRAIN_GRACE_MS
#define VELO_CONFIG_STOP_DRAIN_GRACE_MS 1000u
#endif

/** @brief A stop signal's whole drain when the run set no shutdown deadline,
 *         in ms: its cleanup-wait budget plus the grace above, so it must
 *         exceed the grace. See velo/stop_signal.h. Default 5000 ms. */
#ifndef VELO_CONFIG_STOP_SIGNAL_DRAIN_MS
#define VELO_CONFIG_STOP_SIGNAL_DRAIN_MS 5000u
#endif

/** @brief How long after the drain's bound a stopped process exits anyway, in
 *         ms: what the teardown gets before it is abandoned too. Default 500
 *         ms. */
#ifndef VELO_CONFIG_STOP_SIGNAL_EXIT_MARGIN_MS
#define VELO_CONFIG_STOP_SIGNAL_EXIT_MARGIN_MS 500u
#endif

/**
 * @def VELO_CONFIG_COOP_TICKS
 * @brief Iterations a cooperative loop (`coop for` / `coop while`) runs in one
 *        slice at most before it voluntarily yields to the scheduler and
 *        resumes at the same iteration — Erlang-reduction-style fairness so a
 *        long loop cannot starve other tasks on its core. It yields sooner
 *        when the slice has run @ref VELO_CONFIG_COOP_BUDGET_NS. Whereas the
 *        watchdog above only DETECTS a hogging slice, a coop loop actually
 *        gives up the CPU. The rule is velo/lang/coop_tick.h. Default 1024. */
#ifndef VELO_CONFIG_COOP_TICKS
#define VELO_CONFIG_COOP_TICKS 1024
#endif

/** @brief How long a slice may run before a cooperative loop yields at its
 *         next back-edge, in nanoseconds, whatever its tick count. A fifth of
 *         @ref VELO_CONFIG_SLICE_BUDGET_NS, so a loop of heavy iterations
 *         yields well before the watchdog would flag it. Default 10 ms. */
#ifndef VELO_CONFIG_COOP_BUDGET_NS
#define VELO_CONFIG_COOP_BUDGET_NS 10000000ull
#endif

/** @brief The sequential work, in nanoseconds, a parallel comprehension must
 *         extrapolate to before velo_par_fill fans it out over the cores
 *         (docs/auto-parallel-design.md section 5.6, DEC-AUTOPAR-7): the
 *         first stride is timed, and a job whose rest is estimated under
 *         this runs on the calling task alone. Default 100 us. */
#ifndef VELO_CONFIG_PAR_THRESHOLD_NS
#define VELO_CONFIG_PAR_THRESHOLD_NS 100000ull
#endif

/** @brief About how often a cooperative loop reads the clock, in nanoseconds:
 *         the back-edge countdown between two reads doubles while it takes
 *         under half this and halves while it takes over twice this. Default
 *         1 ms. */
#ifndef VELO_CONFIG_COOP_CHECK_NS
#define VELO_CONFIG_COOP_CHECK_NS 1000000ull
#endif

/**
 * @def VELO_CONFIG_MACRO_FUEL
 * @brief Per-invocation VM-instruction budget for a `@macro` task's
 *        PROCEDURAL body (docs/macros-design.md, macro system S3,
 *        DEC-MACRO-7 point 1) — one compile-time-function invocation on the
 *        non-parking sub-VM. Decremented unconditionally once per dispatched
 *        instruction (the @ref VELO_CONFIG_COOP_TICKS shape, but a hard cap
 *        rather than a yield point: a macro body has no scheduler to yield
 *        to). Reaching zero fails the invocation with a named compile error
 *        rather than hanging the compiler — a step count is deterministic on
 *        every box, unlike a wall-clock deadline (see CLAUDE.md's
 *        timeout-bounds-time-not-memory lesson, the same argument applied to
 *        compiler determinism). Default 1,000,000 steps. */
#ifndef VELO_CONFIG_MACRO_FUEL
#define VELO_CONFIG_MACRO_FUEL 1000000
#endif

/** @brief Extra steps a macro invocation gets per byte of the string and
 *         bytes literals in its input (the invocation's arguments, or the
 *         declaration an item macro decorates and its bracket arguments),
 *         on top of @ref VELO_CONFIG_MACRO_FUEL, so a macro that parses its
 *         literal (an HTML template: ~100 steps per byte) scales with it
 *         while a macro with no big literal keeps the fixed runaway guard.
 *         The sum saturates. */
#ifndef VELO_CONFIG_MACRO_FUEL_PER_BYTE
#define VELO_CONFIG_MACRO_FUEL_PER_BYTE 256
#endif

/** @brief The bytes one compile-time evaluation (a macro run, with every
 *         sub-VM it starts) may hold at once, in MiB, under the `default`
 *         profile: past it the run fails with a compile error instead of
 *         exhausting the compiler's memory. The user moves it
 *         with `--macro-memory-mb` or `--profile`, never the program. */
#ifndef VELO_CONFIG_MACRO_MEMORY_MB
#define VELO_CONFIG_MACRO_MEMORY_MB 256
#endif

/** @brief @ref VELO_CONFIG_MACRO_MEMORY_MB under the `hardened` profile
 *         (`trusted` has none: it drops the bounds whose only job is
 *         defence). */
#ifndef VELO_CONFIG_MACRO_MEMORY_MB_HARDENED
#define VELO_CONFIG_MACRO_MEMORY_MB_HARDENED 64
#endif

/** @brief Maximum number of tasks a single scheduler can have simultaneously
 *         parked on fd readiness (see @ref VELO_TASK_IO_WAIT). Bounds the
 * per-scheduler IO-waiter registry; raise for IO-heavy servers, lower on
 * constrained targets. A @ref VELO_TASK_IO_WAIT past this raises
 * VELO_ERROR_IO_WAITERS_FULL. */
#ifndef VELO_CONFIG_MAX_IO_WAITERS
#define VELO_CONFIG_MAX_IO_WAITERS 64
#endif

/** @brief Initial size of a scheduler's send-space registry — the wake cells
 *         producers parked by @ref velo_task_send_wait share (one per FULL
 * target, not per producer, so this counts congested CONSUMERS). Not a
 * ceiling: the table doubles beyond it, like the IO one, so exceeding this is
 * never an error — only a genuine OOM is
 * (@c VELO_ERROR_SEND_WAITERS_FULL). Small on purpose — most runs never
 * allocate it at all. */
#ifndef VELO_CONFIG_SEND_WAITERS_SEED
#define VELO_CONFIG_SEND_WAITERS_SEED 8
#endif

/** @brief Maximum number of tasks a single scheduler can have simultaneously
 *         parked on a timer (see @ref velo_task_sleep_ms). Bounds the
 * per-scheduler timer min-heap; raise for timer-heavy workloads, lower on
 * constrained targets. A @ref velo_task_sleep_ms past this raises
 * VELO_ERROR_TIMERS_FULL. */
#ifndef VELO_CONFIG_MAX_TIMERS
#define VELO_CONFIG_MAX_TIMERS 64
#endif

/** @brief Maximum number of tasks a single scheduler can have simultaneously
 *         parked awaiting futures (see @ref velo_future_await). Bounds the
 * per-scheduler future-waiter registry; one entry per outstanding await (so N
 * tasks awaiting one future, or one task awaiting across resumes, each cost a
 * slot). A @ref velo_future_await past this raises
 * VELO_ERROR_FUTURE_AWAITERS_FULL. */
#ifndef VELO_CONFIG_MAX_FUTURE_WAITERS
#define VELO_CONFIG_MAX_FUTURE_WAITERS 64
#endif

/** @brief Initial capacity of a nursery's outstanding-child tracking array.
 *
 * Allocated on the first spawn and DOUBLED beyond this, so a Domain with more
 * concurrent children than this still works; only an allocation failure rejects
 * a @ref VELO_NURSERY_SPAWN. Tune it so a typical Domain never reallocs.
 * Drained completions free slots for reuse.
 *
 * Was `VELO_CONFIG_NURSERY_MAX_CHILDREN`, and was a hard cap, until spawning
 * past it was found to corrupt the heap (see docs/release-0.1.0.md). The name
 * is part of the fix: "MAX" is what everything downstream believed, including
 * the two backends that pre-flighted against it. If you override this with
 * -D, note the spelling changed. */
#ifndef VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP
#define VELO_CONFIG_NURSERY_INITIAL_CHILD_CAP 64
#endif

/** @brief Initial capacity of a nursery's DEFERRED-completion queue.
 *
 * Sized for the case it exists to serve, which is a very different one from the
 * child array above: a completion is deferred only when a SIBLING scope's drain
 * pops it (one task holding nested `with Domain()` scopes), and only for the
 * window between that pop and the owning scope's own join. Typically one or two
 * envelopes, and for the overwhelming majority of tasks — a single scope — the
 * array is never allocated at all. Doubles beyond this like the child array. */
#ifndef VELO_CONFIG_NURSERY_INITIAL_PENDING_CAP
#define VELO_CONFIG_NURSERY_INITIAL_PENDING_CAP 4
#endif

/** @brief Maximum number of modules registered in the global module registry
 *         (see @ref velo_module_register). Bounds the registry array; a
 * registration past this is rejected. Raise for builds that link many modules,
 * lower on constrained targets. */
#ifndef VELO_CONFIG_MAX_MODULES
#define VELO_CONFIG_MAX_MODULES 32
#endif

/** @brief Default payload size (bytes) of a per-scheduler scratch-arena chunk
 *         (see @ref velo_arena_t). The arena grows by chaining chunks of this
 *         size; an allocation larger than this gets its own fitting chunk.
 *         Tune up for workloads with large per-slice scratch, down on
 *         constrained targets. */
#ifndef VELO_CONFIG_ARENA_CHUNK_SIZE
#define VELO_CONFIG_ARENA_CHUNK_SIZE 65536
#endif

/** @brief How many append TAILS an arena and a string pool keep open at once
 *         (see @ref velo_arena_tail_open): so many accumulators appended to
 *         in turn, `a = a + x; b = b + y`, each extend their own buffer. One
 *         more evicts the least recently used tail, whose next append copies.
 *         Not an override knob: it shapes @ref velo_arena_t, which the
 *         prebuilt runtime and an emitted program must agree on. */
#define VELO_CONFIG_APPEND_TAILS 4

/** @brief Default chunk payload for a @ref velo_region_t, in bytes.
 *
 * Much smaller than @ref VELO_CONFIG_ARENA_CHUNK_SIZE, because the two
 * allocators are sized for opposite things. The per-scheduler scratch arena is
 * long-lived and serves every task on a core, so a big chunk amortises well. A
 * REGION holds ONE value crossing a task boundary — often a string or a small
 * struct — and one is created per crossing, so 64 KB was orders of magnitude of
 * waste per await/recv/spawn-arg.
 *
 * Not a cap: the arena sizes an oversized chunk to fit a single large
 * allocation, and chains chunks for a payload of many small ones.
 *
 * WHY 512 AND NOT SMALLER. Smaller is better only for the single-small-value
 * case. A payload of MANY equal-sized allocations wastes the tail of every
 * chunk, and the waste is worst when the item size sits just above half the
 * chunk: two items do not fit, so each burns a whole chunk. 256 was measured
 * and REJECTED for exactly this — a `List[Struct]` of ~160-byte records (20 int
 * fields, the archetypal gather result) cost 32.6 MB against 28.4 MB for the
 * 64 KB default it was meant to improve on. 512 beat the default on every shape
 * measured: single str 11.4 MB vs 56.3, 40-byte-struct list 10.6 vs 17.0,
 * 160-byte-struct list 24.8 vs 28.4.
 *
 * So when tuning: check a MULTI-allocation payload, not just a single value,
 * and be aware of the band just above half this size. Per-chunk overhead is the
 * 32-byte aligned header plus ~16 of glibc, so ~9% at 512: a chunk is one block
 * unless it was made for a request of at least this size (arena.c). */
#ifndef VELO_CONFIG_REGION_CHUNK_SIZE
#define VELO_CONFIG_REGION_CHUNK_SIZE 512
#endif

/** @brief Maximum number of coroutine stacks a task may declare in its storage
 *         spec (@ref velo_task_storage_t). Small fixed cap so the provisioned
 *         storage block's descriptor array is fixed-size; bump deliberately. */
#ifndef VELO_CONFIG_MAX_TASK_STACKS
#define VELO_CONFIG_MAX_TASK_STACKS 4
#endif

/** @brief C stack size, in bytes, of every scheduler thread the runtime
 *         starts, whatever the platform default (512 KiB on macOS, 1 MiB on
 *         Windows) or `ulimit -s` says. Core 0 of a program runs on the
 *         process's main thread instead: on Windows an emitted program links
 *         its main thread at this size (`velo --link-libs`), elsewhere the
 *         main thread has `ulimit -s`. Native code recurses on these stacks,
 *         guarded by velo/stack_floor.h. */
#ifndef VELO_CONFIG_SCHEDULER_STACK_BYTES
#define VELO_CONFIG_SCHEDULER_STACK_BYTES 8388608u /* 8 MiB */
#endif

/**
 * @brief Degraded-mode fallback timeout (ms) for a scheduler's blocking IO
 * poll.
 *
 * Normally the IO poll blocks indefinitely and is broken instantly by the
 * scheduler's wakeup pipe (an fd becoming ready, a cross-core delivery, or
 * shutdown). This bound applies ONLY when that pipe could not be created
 * (@ref velo_scheduler_io_init failed): the poll then re-checks for work and
 * shutdown this often instead of hanging, even when a pending timer would
 * allow a longer wait. It is the worst-case latency of a cross-core enqueue
 * to such a scheduler.
 */
#ifndef VELO_CONFIG_IO_POLL_TIMEOUT_MS
#define VELO_CONFIG_IO_POLL_TIMEOUT_MS 50
#endif

/** @brief Initial capacity (frames) of the streaming JSON parser's state and
 *         data stacks; they grow from the task arena on demand. The nesting
 *         cap is @c VELO_CONFIG_JSON_DEPTH_LIMIT. */
#ifndef VELO_CONFIG_JSON_MAX_DEPTH
#define VELO_CONFIG_JSON_MAX_DEPTH 16
#endif

/** @brief Deepest nesting the streaming JSON parser accepts: one more open
 *         container fails the parse ("Nesting too deep"), so a stream of
 *         opening brackets cannot grow its stacks without bound
 *         (docs/dos-census.md row F7). */
#ifndef VELO_CONFIG_JSON_DEPTH_LIMIT
#define VELO_CONFIG_JSON_DEPTH_LIMIT 1024
#endif

/** @brief Initial instruction capacity of a compiled regex program (or combined
 *         scanner automaton). The compiler's bytecode buffer grows on demand
 *         (doubling) past this, so it is a starting size, not a hard cap —
 *         patterns up to this size compile without reallocating. Also the stack
 *         fast-path size of the non-streaming buffer matcher (see
 *         @ref VELO_CONFIG_REGEX_MAX_THREADS). */
#ifndef VELO_CONFIG_REGEX_MAX_INSTR
#define VELO_CONFIG_REGEX_MAX_INSTR 512
#endif

/** @brief Default cap on a compiled regex program, in instructions: a counted
 *         bound that would pass it is refused ("pattern too large") before it
 *         is expanded, and compile work is bounded by it (quadratic in it for a
 *         long alternation).
 *         `regex.compile(p, max_program=n)` overrides it per pattern. */
#ifndef VELO_CONFIG_REGEX_MAX_PROGRAM
#define VELO_CONFIG_REGEX_MAX_PROGRAM 65536
#endif

/** @brief Default step budget of one `regex` module match, in thread-steps (a
 *         byte costs the Pike VM threads it expands, epsilon closure
 *         included, plus one; each run over the text, one per start a
 *         leftmost search tries, costs the program's size first; every byte
 *         of the text adds @ref VELO_CONFIG_REGEX_STEPS_PER_BYTE): a match
 *         that would spend more is a RegexError instead of holding its
 *         scheduler thread. 2^25 is spent in about 0.2 s by a Release build
 *         on a loaded 32-thread desktop; `regex.compile(p, max_steps=n)`
 *         sets it per pattern. */
#ifndef VELO_CONFIG_REGEX_MAX_STEPS
#define VELO_CONFIG_REGEX_MAX_STEPS 33554432 /* 2^25 */
#endif

/** @brief Thread-steps each byte of the text adds to a `regex` module
 *         match's budget (@ref VELO_CONFIG_REGEX_MAX_STEPS), so a text is
 *         not refused for its length: the budget bounds what a pattern costs
 *         per byte beyond this, not how long the text is. */
#ifndef VELO_CONFIG_REGEX_STEPS_PER_BYTE
#define VELO_CONFIG_REGEX_STEPS_PER_BYTE 8
#endif

/** @brief Thread-steps each byte of a text adds to the budget a CARRIED
 *         `regex.StepBudget` starts with (a caller charging many searches of
 *         one text to it: sed's `s///g`), over
 *         @ref VELO_CONFIG_REGEX_MAX_STEPS. */
#ifndef VELO_CONFIG_REGEX_LINE_STEPS_PER_BYTE
#define VELO_CONFIG_REGEX_LINE_STEPS_PER_BYTE 64
#endif

/** @brief Maximum number of capture groups (including the implicit whole-match
 *         group 0) tracked by the regex matcher coroutine. */
#ifndef VELO_CONFIG_REGEX_MAX_GROUPS
#define VELO_CONFIG_REGEX_MAX_GROUPS 16
#endif

/** @brief Stack fast-path size for the non-streaming buffer matcher's work
 *         lists. With per-instruction thread dedup the live count never exceeds
 *         the program size, so the matcher sizes its lists to the program:
 *         programs up to this many instructions run entirely on the stack
 *         (zero allocation), larger ones heap-allocate. Equal to
 *         @ref VELO_CONFIG_REGEX_MAX_INSTR. (The streaming coroutine's work
 *         lists are caller-owned — see @ref velo_regex_task_init.) */
#ifndef VELO_CONFIG_REGEX_MAX_THREADS
#define VELO_CONFIG_REGEX_MAX_THREADS VELO_CONFIG_REGEX_MAX_INSTR
#endif

/** @brief Maximum number of input bytes the streaming regex matcher coroutine
 *         consumes per scheduler slice before voluntarily yielding, even when
 *         more input is buffered. Bounds how long the task runs at a time so it
 *         stays a cooperative citizen; the matcher resumes where it left off.
 *         The non-streaming @c velo_regex_exec / @c velo_regex_scan are not
 *         tasks and are unaffected. */
#ifndef VELO_CONFIG_REGEX_STEP_BUDGET
#define VELO_CONFIG_REGEX_STEP_BUDGET 256
#endif

/** @brief Thread-steps a `regex` match runs between two yields of its task
 *         where the match is a park site (docs/regex-budget-design.md): the
 *         same steps the match's budget counts (@ref
 *         VELO_CONFIG_REGEX_MAX_STEPS), so a long match lets other tasks run,
 *         and a cancel or a Domain deadline reach it, about every 0.4 ms of a
 *         Release build. */
#ifndef VELO_CONFIG_REGEX_YIELD_STEPS
#define VELO_CONFIG_REGEX_YIELD_STEPS 65536
#endif

/* ========================================================================== */
/* HARDWARE CONSTANTS & MEMORY ALIGNMENT METRICS                              */
/* ========================================================================== */

/**
 * @def VELO_CACHE_LINE_SIZE
 * @brief Establishes target CPU cache-line sizing to avoid false-sharing in
 *        concurrent utilities.
 * @note Overridden automatically by compiler flags (e.g.,
 *       -DVELO_CACHE_LINE_SIZE=256).
 */
#ifndef VELO_CACHE_LINE_SIZE
#if defined(__aarch64__) || defined(__arm__)
/** Target threshold optimized for modern ARM architectures. */
#define VELO_CACHE_LINE_SIZE 128
#elif defined(__x86_64__) || defined(_M_X64)
/** Standard configuration for modern x86/x64 execution pipelines. */
#define VELO_CACHE_LINE_SIZE 64
#else
/** Conservative fallback constraint for unrecognized hardware targets.
 */
#define VELO_CACHE_LINE_SIZE 64
#endif
#endif

/**
 * @brief Structural capacity for cross-core inter-thread communications.
 * @note MUST be a strict power of two to optimize index wrapping operations.
 *
 * This is the capacity of a lock-free, atomic single-producer, single-consumer
 * (SPSC) pipeline.
 * Purpose: It bridges the physical gap between two different CPU cores/OS
 * threads (e.g., an I/O multiplexer thread running epoll and a Worker Thread
 * running a JSON task).
 * Memory Lifecycle: It is a statically matched, fixed-size ring
 * (VELO_CONFIG_BUS_CAPACITY). It must be kept small (typically 8 to 64
 elements) to
 * remain cache-friendly. Backpressure Mechanism: If an I/O thread floods the
 * system faster than the worker thread can drain it, velo_bus_dispatch returns
 * false. This signals the network layer to stop reading from the socket
 * (applying TCP backpressure).


 */
/** @brief Default capacity of each task's private local mailbox ring buffer.
 *         Must be a power of two. This is the default only — the runtime
 *         capacity can be overridden once at startup via
 *         @ref velo_task_mailbox_set_capacity (the executable's
 * `--mbox-capacity`).
 */
#define VELO_CONFIG_MBOX_CAPACITY 1024

#define VELO_CONFIG_BUS_CAPACITY 64 // Must be a power of two

/** @brief Bitmask applied for ultra-fast ring-buffer modulus logic
 *         (VELO_CONFIG_BUS_CAPACITY - 1). */
#define VELO_CONFIG_BUS_MASK (VELO_CONFIG_BUS_CAPACITY - 1)

/**
 * @brief Fixed size boundary for packet payloads.
 * Enforces zero-allocation characteristics inside transit pipelines.
 */
#define VELO_CONFIG_PAYLOAD_MAX                                                \
    128 // Fixed-size payloads prevent fragmentation
        // and malloc

#endif /* VELO_CONFIG_H */
